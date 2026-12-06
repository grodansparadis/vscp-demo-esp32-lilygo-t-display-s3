/*
  lcd.c - The TFT display of the LilyGO T-Display S3, as a character display

  VSCP LilyGO T-Display S3 demo (vscp-demo-esp32-lilygo-t-display-s3)

  See lcd.h. How it works:

  - The ST7789 is driven with Espressif's esp_lcd component: an i80 bus
    (the ESP32-S3's LCD_CAM peripheral sends the bytes with DMA), a "panel
    IO" on it (command/data) and the ST7789 panel driver (init, window,
    pixels).
  - There is no frame buffer. The driver keeps what each cell shows and,
    on lcd_flush(), draws the rows that changed in strips of STRIP_LINES
    lines into one of two small DMA buffers in internal RAM, and sends them.
    While one strip is being sent the next is drawn.
  - The 16 grey levels of the fonts are blended between background and text
    colour once (a 16 colour palette) when a colour changes.

  Pins (fixed on the board): D0-D7 GPIO39-42, 45-48, WR GPIO8, RD GPIO9
  (held high: never read), DC GPIO7, CS GPIO6, RST GPIO5, backlight GPIO38,
  power of the display and the battery input GPIO15 (high = on).

  This file is part of the VSCP (https://www.vscp.org)

  The MIT License (MIT)
  Copyright (C) 2026 Ake Hedman, the VSCP project <info@vscp.org>
*/

#include <stdio.h>
#include <string.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <driver/gpio.h>
#include <driver/ledc.h>
#include <esp_heap_caps.h>
#include <esp_lcd_io_i80.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_st7789.h>
#include <esp_log.h>

#include "lcd.h"
#include "tft_font.h"

static const char *TAG = "lcd";

// Pins of the T-Display S3
#define PIN_D0       39
#define PIN_D1       40
#define PIN_D2       41
#define PIN_D3       42
#define PIN_D4       45
#define PIN_D5       46
#define PIN_D6       47
#define PIN_D7       48
#define PIN_WR       8
#define PIN_RD       9
#define PIN_DC       7
#define PIN_CS       6
#define PIN_RST      5
#define PIN_BL       38
#define PIN_POWER_ON 15

#define PCLK_HZ      (16 * 1000 * 1000) // Higher gives a disturbed picture on some boards
#define PANEL_GAP_Y  35                 // The 170 pixels are in the middle of the controller's 240

#define STRIP_LINES  16 // Lines drawn and sent at a time
#define STRIP_PIXELS (LCD_WIDTH * STRIP_LINES)

// Backlight PWM
#define LEDC_MODE    LEDC_LOW_SPEED_MODE
#define LEDC_TIMER   LEDC_TIMER_1
#define LEDC_CH      LEDC_CHANNEL_1
#define LEDC_BITS    LEDC_TIMER_10_BIT
#define LEDC_MAX     1023

static lcd_config_t s_cfg;
static bool s_hw_ok;      // Bus and panel set up
static char s_status[48]; // For lcd_status()

static esp_lcd_panel_io_handle_t s_io;
static esp_lcd_panel_handle_t s_panel;
static uint16_t *s_strip[2];   // DMA buffers
static SemaphoreHandle_t s_free; // Counts the strip buffers not being sent

// Grid
static const tft_font_t *s_font;
static int s_cell_w, s_cell_h; // Pixels
static int s_x0, s_y0;         // Top left of the grid
static int s_fx, s_fy;         // Font cell in the grid cell

// What is shown, and what changed
static uint8_t s_cells[LCD_MAX_ROWS * LCD_MAX_COLS];
static uint8_t s_glyphs[LCD_GLYPHS][8];
static bool s_dirty[LCD_MAX_ROWS];
static bool s_all_dirty;
static bool s_on = true;

// Colours (RGB565) and the font palette
static uint8_t s_r = 255, s_g = 255, s_b = 255; // Colour at full brightness
static uint16_t s_fg, s_bg;
static uint16_t s_pal[16];
static int s_duty = -1; // Backlight duty set

// QR code (Wi-Fi setup) at the right of the screen
static uint8_t s_qr[LCD_QR_MAX * LCD_QR_MAX];
static int s_qr_size;          // Modules a side, 0 = none
static int s_qr_px;            // Pixels a module
static int s_qr_x, s_qr_y;     // Top left of the white square (quiet zone included)
static int s_qr_w;             // Its size

// ----------------------------------------------------------------------------

static uint16_t
rgb565(int r, int g, int b)
{
  return (uint16_t) (((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

// Text and background colour from the theme and the colour, and the palette
static void
make_colours(void)
{
  if (LCD_THEME_LCD == s_cfg.theme) {
    s_bg = rgb565(s_r, s_g, s_b);
    s_fg = rgb565(s_r / 8, s_g / 8, s_b / 8);
  }
  else {
    s_bg = 0;
    s_fg = rgb565(s_r, s_g, s_b);
  }
  int fr = (s_fg >> 11) & 0x1f, fg = (s_fg >> 5) & 0x3f, fb = s_fg & 0x1f;
  int br = (s_bg >> 11) & 0x1f, bg = (s_bg >> 5) & 0x3f, bb = s_bg & 0x1f;
  for (int a = 0; a < 16; a++) {
    int r   = br + (fr - br) * a / 15;
    int g   = bg + (fg - bg) * a / 15;
    int b   = bb + (fb - bb) * a / 15;
    s_pal[a] = (uint16_t) ((r << 11) | (g << 5) | b);
  }
}

// The largest font that fits the cell (at most max_font)
static void
make_grid(void)
{
  s_cell_w = LCD_WIDTH / s_cfg.cols;
  s_cell_h = LCD_HEIGHT / s_cfg.rows;
  s_x0     = (LCD_WIDTH - s_cell_w * s_cfg.cols) / 2;
  s_y0     = (LCD_HEIGHT - s_cell_h * s_cfg.rows) / 2;
  s_font   = &g_tft_fonts[0];
  for (int i = 0; i < TFT_FONT_COUNT; i++) {
    const tft_font_t *f = &g_tft_fonts[i];
    if ((f->adv <= s_cell_w) && (f->height <= s_cell_h) && ((0 == s_cfg.max_font) || (f->size <= s_cfg.max_font))) {
      s_font = f;
    }
  }
  s_fx = (s_cell_w - s_font->adv) / 2;
  s_fy = (s_cell_h - s_font->height) / 2;
  snprintf(s_status,
           sizeof(s_status),
           "OK, %dx%d, cell %dx%d, font %d px",
           s_cfg.cols,
           s_cfg.rows,
           s_cell_w,
           s_cell_h,
           s_font->size);
}

// Called from the DMA interrupt when a strip has been sent
static bool
on_trans_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *edata, void *ctx)
{
  BaseType_t woken = pdFALSE;
  xSemaphoreGiveFromISR(s_free, &woken);
  return pdTRUE == woken;
}

static void
backlight_duty(int duty)
{
  if (duty != s_duty) {
    s_duty = duty;
    ledc_set_duty(LEDC_MODE, LEDC_CH, duty);
    ledc_update_duty(LEDC_MODE, LEDC_CH);
  }
}

static esp_err_t
hw_init(void)
{
  esp_err_t rv;

  // Power for the display (and the battery measurement), RD not used
  gpio_config_t io = {
    .pin_bit_mask = (1ULL << PIN_POWER_ON) | (1ULL << PIN_RD),
    .mode         = GPIO_MODE_OUTPUT,
  };
  gpio_config(&io);
  gpio_set_level(PIN_POWER_ON, 1);
  gpio_set_level(PIN_RD, 1);

  // Backlight, off until the first frame is drawn
  ledc_timer_config_t tcfg = {
    .speed_mode      = LEDC_MODE,
    .duty_resolution = LEDC_BITS,
    .timer_num       = LEDC_TIMER,
    .freq_hz         = 5000,
    .clk_cfg         = LEDC_AUTO_CLK,
  };
  ledc_timer_config(&tcfg);
  ledc_channel_config_t ccfg = {
    .gpio_num   = PIN_BL,
    .speed_mode = LEDC_MODE,
    .channel    = LEDC_CH,
    .timer_sel  = LEDC_TIMER,
    .duty       = 0,
  };
  ledc_channel_config(&ccfg);
  s_duty = 0;

  esp_lcd_i80_bus_handle_t bus = NULL;
  esp_lcd_i80_bus_config_t bus_cfg = {
    .dc_gpio_num        = PIN_DC,
    .wr_gpio_num        = PIN_WR,
    .clk_src            = LCD_CLK_SRC_DEFAULT,
    .data_gpio_nums     = { PIN_D0, PIN_D1, PIN_D2, PIN_D3, PIN_D4, PIN_D5, PIN_D6, PIN_D7 },
    .bus_width          = 8,
    .max_transfer_bytes = STRIP_PIXELS * sizeof(uint16_t),
    .dma_burst_size     = 64,
  };
  rv = esp_lcd_new_i80_bus(&bus_cfg, &bus);
  if (ESP_OK != rv) {
    ESP_LOGE(TAG, "i80 bus: %s", esp_err_to_name(rv));
    return rv;
  }

  s_free = xSemaphoreCreateCounting(2, 2);
  esp_lcd_panel_io_i80_config_t io_cfg = {
    .cs_gpio_num         = PIN_CS,
    .pclk_hz             = PCLK_HZ,
    .trans_queue_depth   = 4,
    .on_color_trans_done = on_trans_done,
    .lcd_cmd_bits        = 8,
    .lcd_param_bits      = 8,
    .dc_levels           = { .dc_idle_level = 0, .dc_cmd_level = 0, .dc_dummy_level = 0, .dc_data_level = 1 },
    .flags               = { .swap_color_bytes = 1 }, // The ST7789 wants the high byte first
  };
  rv = esp_lcd_new_panel_io_i80(bus, &io_cfg, &s_io);
  if (ESP_OK != rv) {
    ESP_LOGE(TAG, "Panel IO: %s", esp_err_to_name(rv));
    return rv;
  }

  esp_lcd_panel_dev_config_t panel_cfg = {
    .reset_gpio_num = PIN_RST,
    .rgb_ele_order  = LCD_RGB_ELEMENT_ORDER_RGB,
    .bits_per_pixel = 16,
  };
  rv = esp_lcd_new_panel_st7789(s_io, &panel_cfg, &s_panel);
  if (ESP_OK != rv) {
    ESP_LOGE(TAG, "ST7789: %s", esp_err_to_name(rv));
    return rv;
  }
  esp_lcd_panel_reset(s_panel);
  esp_lcd_panel_init(s_panel);
  esp_lcd_panel_invert_color(s_panel, true); // This panel shows inverted colours otherwise

  // Panel settings recommended by LilyGO for the newer displays of the board
  static const struct {
    uint8_t cmd;
    uint8_t len;
    uint8_t data[14];
  } init_cmds[] = {
    { 0xB2, 5, { 0x0B, 0x0B, 0x00, 0x33, 0x33 } },
    { 0xB7, 1, { 0x75 } },
    { 0xBB, 1, { 0x28 } },
    { 0xC0, 1, { 0x2C } },
    { 0xC2, 1, { 0x01 } },
    { 0xC3, 1, { 0x1F } },
    { 0xC6, 1, { 0x13 } },
    { 0xD0, 1, { 0xA7 } },
    { 0xD0, 2, { 0xA4, 0xA1 } },
    { 0xD6, 1, { 0xA1 } },
    { 0xE0, 14, { 0xF0, 0x05, 0x0A, 0x06, 0x06, 0x03, 0x2B, 0x32, 0x43, 0x36, 0x11, 0x10, 0x2B, 0x32 } },
    { 0xE1, 14, { 0xF0, 0x08, 0x0C, 0x0B, 0x09, 0x24, 0x2B, 0x22, 0x43, 0x38, 0x15, 0x16, 0x2F, 0x37 } },
  };
  for (size_t i = 0; i < sizeof(init_cmds) / sizeof(init_cmds[0]); i++) {
    esp_lcd_panel_io_tx_param(s_io, init_cmds[i].cmd, init_cmds[i].data, init_cmds[i].len);
  }

  s_strip[0] = esp_lcd_i80_alloc_draw_buffer(s_io, STRIP_PIXELS * sizeof(uint16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
  s_strip[1] = esp_lcd_i80_alloc_draw_buffer(s_io, STRIP_PIXELS * sizeof(uint16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
  if ((NULL == s_strip[0]) || (NULL == s_strip[1])) {
    ESP_LOGE(TAG, "No memory for the draw buffers");
    return ESP_ERR_NO_MEM;
  }
  return ESP_OK;
}

// Landscape; turned 180° with flip
static void
set_orientation(void)
{
  esp_lcd_panel_swap_xy(s_panel, true);
  if (s_cfg.flip) {
    esp_lcd_panel_mirror(s_panel, true, false); // USB on the right
  }
  else {
    esp_lcd_panel_mirror(s_panel, false, true); // USB on the left
  }
  esp_lcd_panel_set_gap(s_panel, 0, PANEL_GAP_Y);
}

// ----------------------------------------------------------------------------
//                                  Drawing
// ----------------------------------------------------------------------------

// Draw lines y0..y1-1 of cell (row, col) into a strip that starts at line sy
static void
draw_cell(uint16_t *strip, int sy, int y0, int y1, int row, int col)
{
  const int cx = s_x0 + col * s_cell_w;
  const int cy = s_y0 + row * s_cell_h;
  uint8_t code = s_on ? s_cells[row * s_cfg.cols + col] : ' ';

  for (int y = y0; y < y1; y++) {
    uint16_t *p = strip + (y - sy) * LCD_WIDTH + cx;
    for (int x = 0; x < s_cell_w; x++) {
      p[x] = s_bg;
    }
  }

  // The full block (code 0x7F, █) is drawn as a glyph with all dots set,
  // as on a character LCD, so it matches the bars of the big digits
  static const uint8_t s_full[8] = { 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F };

  if (((code >= LCD_GLYPH_BASE) && (code < LCD_GLYPH_BASE + LCD_GLYPHS)) || (0x7F == code)) {
    // User glyph: 5 x 8 dots over the whole cell, so the dots of glyphs side
    // by side (big digits, images) meet
    const uint8_t *g = (0x7F == code) ? s_full : s_glyphs[code - LCD_GLYPH_BASE];
    bool gap         = s_cfg.dots && (s_cell_w >= 15) && (s_cell_h >= 24);
    for (int y = y0; y < y1; y++) {
      int ly  = y - cy;
      int dy  = ly * 8 / s_cell_h;
      uint8_t bits = g[dy];
      if (0 == bits) {
        continue;
      }
      if (gap && ((ly + 1) * 8 / s_cell_h != dy)) {
        continue; // Last line of a dot row
      }
      uint16_t *p = strip + (y - sy) * LCD_WIDTH + cx;
      for (int x = 0; x < s_cell_w; x++) {
        int dx = x * 5 / s_cell_w;
        if ((bits >> (4 - dx)) & 1) {
          if (!(gap && ((x + 1) * 5 / s_cell_w != dx))) {
            p[x] = s_fg;
          }
        }
      }
    }
    return;
  }

  if (code < TFT_FONT_FIRST) {
    return;
  }
  const tft_glyph_t *gl = &s_font->glyphs[code - TFT_FONT_FIRST];
  if (0 == gl->w) {
    return;
  }
  const uint8_t *bits = s_font->bits + gl->offset;
  const int gx0       = cx + s_fx + gl->x;
  const int gy0       = cy + s_fy + gl->y;
  for (int y = y0; y < y1; y++) {
    int gy = y - gy0;
    if ((gy < 0) || (gy >= gl->h)) {
      continue;
    }
    uint16_t *p = strip + (y - sy) * LCD_WIDTH;
    int idx     = gy * gl->w;
    for (int gx = 0; gx < gl->w; gx++, idx++) {
      int x = gx0 + gx;
      if ((x < cx) || (x >= cx + s_cell_w)) {
        continue;
      }
      uint8_t b = bits[idx >> 1];
      uint8_t a = (idx & 1) ? (b & 0x0f) : (b >> 4);
      if (a) {
        p[x] = s_pal[a];
      }
    }
  }
}

// Draw lines sy..ey-1 of the QR code: black modules on white, with a quiet
// zone of two modules
static void
draw_qr(uint16_t *strip, int sy, int ey)
{
  for (int y = sy; y < ey; y++) {
    int ly = y - s_qr_y;
    if ((ly < 0) || (ly >= s_qr_w)) {
      continue;
    }
    uint16_t *p = strip + (y - sy) * LCD_WIDTH + s_qr_x;
    int my      = ly / s_qr_px - 2;
    for (int lx = 0; lx < s_qr_w; lx++) {
      int mx    = lx / s_qr_px - 2;
      bool dark = (mx >= 0) && (my >= 0) && (mx < s_qr_size) && (my < s_qr_size) && s_qr[my * s_qr_size + mx];
      p[lx]     = dark ? 0x0000 : 0xFFFF;
    }
  }
}

// Draw and send lines y0..y1-1 of the screen
static void
send_lines(int y0, int y1)
{
  static int k;
  for (int sy = y0; sy < y1; sy += STRIP_LINES) {
    int ey = (sy + STRIP_LINES < y1) ? sy + STRIP_LINES : y1;
    xSemaphoreTake(s_free, portMAX_DELAY); // A buffer that is not being sent
    uint16_t *strip = s_strip[k];
    k               = !k;

    // Background, then the cells that have lines in the strip
    for (int i = 0; i < (ey - sy) * LCD_WIDTH; i++) {
      strip[i] = s_bg;
    }
    int r0 = (sy - s_y0) / s_cell_h;
    int r1 = (ey - 1 - s_y0) / s_cell_h;
    for (int row = (r0 < 0) ? 0 : r0; (row <= r1) && (row < s_cfg.rows); row++) {
      int cy0 = s_y0 + row * s_cell_h;
      int a   = (sy > cy0) ? sy : cy0;
      int b   = (ey < cy0 + s_cell_h) ? ey : cy0 + s_cell_h;
      if (a >= b) {
        continue;
      }
      for (int col = 0; col < s_cfg.cols; col++) {
        draw_cell(strip, sy, a, b, row, col);
      }
    }
    if (s_qr_size) {
      draw_qr(strip, sy, ey);
    }
    esp_lcd_panel_draw_bitmap(s_panel, 0, sy, LCD_WIDTH, ey, strip);
  }
}

// ----------------------------------------------------------------------------
//                                    API
// ----------------------------------------------------------------------------

void
lcd_config_defaults(lcd_config_t *cfg)
{
  memset(cfg, 0, sizeof(*cfg));
  cfg->cols     = 20;
  cfg->rows     = 6;
  cfg->flip     = false;
  cfg->theme    = LCD_THEME_DARK;
  cfg->dots     = true;
  cfg->max_font = 0;
}

esp_err_t
lcd_init(const lcd_config_t *cfg)
{
  if ((cfg->cols < 1) || (cfg->cols > LCD_MAX_COLS) || (cfg->rows < 1) || (cfg->rows > LCD_MAX_ROWS)) {
    return ESP_ERR_INVALID_ARG;
  }
  s_cfg = *cfg;
  if (!s_hw_ok) {
    if (ESP_OK != hw_init()) {
      snprintf(s_status, sizeof(s_status), "The display could not be started");
      return ESP_FAIL;
    }
    s_hw_ok = true;
  }
  set_orientation();
  make_grid();
  make_colours();
  memset(s_cells, ' ', sizeof(s_cells));
  esp_lcd_panel_disp_on_off(s_panel, true);
  s_all_dirty = true;
  ESP_LOGI(TAG, "TFT %s", s_status);
  return ESP_OK;
}

void
lcd_deinit(void)
{
  // The display stays set up: it is on the board and nothing else uses the pins
}

bool
lcd_ok(void)
{
  return s_hw_ok;
}

const char *
lcd_status(void)
{
  return s_hw_ok ? s_status : "Not started";
}

void
lcd_write_frame(const uint8_t *cells)
{
  for (int r = 0; r < s_cfg.rows; r++) {
    const uint8_t *src = cells + r * s_cfg.cols;
    uint8_t *dst       = s_cells + r * s_cfg.cols;
    if (0 != memcmp(src, dst, s_cfg.cols)) {
      memcpy(dst, src, s_cfg.cols);
      s_dirty[r] = true;
    }
  }
}

void
lcd_define_glyph(uint8_t idx, const uint8_t rows[8])
{
  if ((idx >= LCD_GLYPHS) || (0 == memcmp(s_glyphs[idx], rows, 8))) {
    return;
  }
  memcpy(s_glyphs[idx], rows, 8);
  // The rows that show the glyph now are drawn again (the rows that will
  // show it are marked by lcd_write_frame)
  for (int r = 0; r < s_cfg.rows; r++) {
    if (NULL != memchr(s_cells + r * s_cfg.cols, LCD_GLYPH_BASE + idx, s_cfg.cols)) {
      s_dirty[r] = true;
    }
  }
}

void
lcd_display_on(bool on)
{
  if (on != s_on) {
    s_on        = on;
    s_all_dirty = true;
  }
}

void
lcd_backlight(bool on, uint8_t r, uint8_t g, uint8_t b)
{
  if (!s_hw_ok) {
    return;
  }
  uint8_t max = r;
  if (g > max) {
    max = g;
  }
  if (b > max) {
    max = b;
  }
  // The colour at full brightness; the brightness is the backlight's
  if (max > 0) {
    uint8_t nr = (uint8_t) (r * 255 / max), ng = (uint8_t) (g * 255 / max), nb = (uint8_t) (b * 255 / max);
    if ((nr != s_r) || (ng != s_g) || (nb != s_b)) {
      s_r = nr;
      s_g = ng;
      s_b = nb;
      make_colours();
      s_all_dirty = true;
    }
  }
  // Brightness to duty: squared, so the steps look even to the eye
  int duty = on ? (max * max * LEDC_MAX) / (255 * 255) : 0;
  if (on && (max > 0) && (duty < 8)) {
    duty = 8;
  }
  backlight_duty(duty);
}

void
lcd_contrast(uint8_t duty)
{
  (void) duty;
}

void
lcd_flush(void)
{
  if (!s_hw_ok) {
    return;
  }
  if (s_all_dirty) {
    s_all_dirty = false;
    memset(s_dirty, 0, sizeof(s_dirty));
    send_lines(0, LCD_HEIGHT);
    return;
  }
  // Rows that changed, neighbours sent together
  for (int r = 0; r < s_cfg.rows; r++) {
    if (!s_dirty[r]) {
      continue;
    }
    int e = r;
    while ((e + 1 < s_cfg.rows) && s_dirty[e + 1]) {
      e++;
    }
    for (int i = r; i <= e; i++) {
      s_dirty[i] = false;
    }
    send_lines(s_y0 + r * s_cell_h, s_y0 + (e + 1) * s_cell_h);
    r = e;
  }
}

void
lcd_qr(const uint8_t *modules, int size)
{
  if ((NULL == modules) || (size <= 0) || (size > LCD_QR_MAX)) {
    if (s_qr_size) {
      s_qr_size   = 0;
      s_all_dirty = true;
    }
    return;
  }
  if ((size == s_qr_size) && (0 == memcmp(s_qr, modules, size * size))) {
    return;
  }
  memcpy(s_qr, modules, size * size);
  s_qr_size = size;
  // As large as fits the height, at the right edge
  s_qr_px = LCD_HEIGHT / (size + 4);
  if (s_qr_px < 1) {
    s_qr_px = 1;
  }
  s_qr_w      = (size + 4) * s_qr_px;
  s_qr_x      = LCD_WIDTH - s_qr_w;
  s_qr_y      = (LCD_HEIGHT - s_qr_w) / 2;
  s_all_dirty = true;
}

void
lcd_font_info(int *size, int *adv, int *height, int *ascent)
{
  const tft_font_t *f = (NULL != s_font) ? s_font : &g_tft_fonts[0];
  *size               = f->size;
  *adv                = f->adv;
  *height             = f->height;
  *ascent             = f->ascent;
}

void
lcd_refresh(void)
{
  s_all_dirty = true;
}
