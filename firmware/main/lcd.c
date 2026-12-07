/*
  lcd.c - The TFT display of the LilyGO T-Display S3, as a character display

  VSCP LilyGO T-Display S3 demo (vscp-demo-esp32-lilygo-t-display-s3)

  See lcd.h. How it works:

  - The ST7789 is driven with Espressif's esp_lcd component: an i80 bus
    (the ESP32-S3's LCD_CAM peripheral sends the bytes with DMA), a "panel
    IO" on it (command/data) and the ST7789 panel driver (init, window,
    pixels).
  - The driver keeps what each cell shows and, on lcd_flush(), draws the
    rows that changed in strips of STRIP_LINES lines into one of two small
    DMA buffers in internal RAM, and sends them. While one strip is being
    sent the next is drawn.
  - Shapes are drawn first, then the characters, whose 16 grey levels are
    blended onto what is under them.
  - A copy of the screen is kept in PSRAM (s_fb). For a transition the new
    screen is drawn into it without sending, and each frame of the
    animation is mixed from the old copy and the new one.

  Pins (fixed on the board): D0-D7 GPIO39-42, 45-48, WR GPIO8, RD GPIO9
  (held high: never read), DC GPIO7, CS GPIO6, RST GPIO5, backlight GPIO38,
  power of the display and the battery input GPIO15 (high = on).

  This file is part of the VSCP (https://www.vscp.org)

  The MIT License (MIT)
  Copyright (C) 2026 Ake Hedman, the VSCP project <info@vscp.org>
*/

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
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
#include <esp_timer.h>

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

// Colours (RGB565)
static uint8_t s_r = 255, s_g = 255, s_b = 255; // Colour at full brightness
static uint16_t s_fg, s_bg;
static int s_duty = -1; // Backlight duty set

// Shapes under the characters, and the text colour of each row
static lcd_shape_t s_shapes[LCD_MAX_SHAPES];
static int s_nshapes;
static uint32_t s_rowc[LCD_MAX_ROWS] = { [0 ... LCD_MAX_ROWS - 1] = LCD_ROW_DEFAULT };

// QR code (Wi-Fi setup) at the right of the screen
static uint8_t s_qr[LCD_QR_MAX * LCD_QR_MAX];
static int s_qr_size;          // Modules a side, 0 = none
static int s_qr_px;            // Pixels a module
static int s_qr_x, s_qr_y;     // Top left of the white square (quiet zone included)
static int s_qr_w;             // Its size

// Copy of the screen (PSRAM), and of the old screen during a transition
#define FB_PIXELS (LCD_WIDTH * LCD_HEIGHT)
static uint16_t *s_fb, *s_old;
static bool s_fb_ok; // s_fb has the whole screen
static lcd_trans_t s_trans; // To do on the next flush
static int s_trans_dir = 1, s_trans_ms = 400;

// ----------------------------------------------------------------------------

static uint16_t
rgb565(int r, int g, int b)
{
  return (uint16_t) (((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

// Mix colour c over d, a = 0 (d) - 255 (c)
static inline uint16_t
blend(uint16_t d, uint16_t c, int a)
{
  if (a >= 255) {
    return c;
  }
  int dr = d >> 11, dg = (d >> 5) & 0x3f, db = d & 0x1f;
  int cr = c >> 11, cg = (c >> 5) & 0x3f, cb = c & 0x1f;
  dr += ((cr - dr) * a) / 255;
  dg += ((cg - dg) * a) / 255;
  db += ((cb - db) * a) / 255;
  return (uint16_t) ((dr << 11) | (dg << 5) | db);
}

// Text colour of a row
static uint16_t
row_fg(int row)
{
  uint32_t c = s_rowc[row];
  if (LCD_ROW_DEFAULT == c) {
    return s_fg;
  }
  return rgb565((c >> 16) & 0xff, (c >> 8) & 0xff, c & 0xff);
}

// Text and background colour from the theme and the colour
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

  // The copy of the screen, for transitions (they are left out without it)
  s_fb  = heap_caps_calloc(FB_PIXELS, sizeof(uint16_t), MALLOC_CAP_SPIRAM);
  s_old = heap_caps_malloc(FB_PIXELS * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
  if ((NULL == s_fb) || (NULL == s_old)) {
    ESP_LOGW(TAG, "No PSRAM for transitions");
    heap_caps_free(s_fb);
    heap_caps_free(s_old);
    s_fb  = NULL;
    s_old = NULL;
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
  uint16_t fg  = row_fg(row);

  // The strip has the background and the shapes already: the character is
  // drawn over them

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
            p[x] = fg;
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
        p[x] = blend(p[x], fg, a * 17); // 16 grey levels, onto what is there
      }
    }
  }
}

// ----------------------------------------------------------------------------
//                                  Shapes
// ----------------------------------------------------------------------------

static inline float
clamp01(float v)
{
  return (v < 0.0f) ? 0.0f : (v > 1.0f) ? 1.0f : v;
}

static inline void
put_px(uint16_t *p, uint16_t c, float cov)
{
  if (cov > 0.004f) {
    *p = blend(*p, c, (int) (cov * 255.0f + 0.5f));
  }
}

// Signed distance from the pixel centre (px, py) to a rounded rectangle
// with centre (cx, cy), half sizes hw, hh and corner radius r
static float
sd_rrect(float px, float py, float cx, float cy, float hw, float hh, float r)
{
  float qx = fabsf(px - cx) - (hw - r);
  float qy = fabsf(py - cy) - (hh - r);
  float ox = fmaxf(qx, 0.0f), oy = fmaxf(qy, 0.0f);
  return sqrtf(ox * ox + oy * oy) + fminf(fmaxf(qx, qy), 0.0f) - r;
}

// A rounded rectangle (x0, y0)-(x1, y1) in pixels, only left of clip_x (bars)
static void
fill_rrect(uint16_t *strip, int sy, int ey, float x0, float y0, float x1, float y1, float r, float clip_x, uint16_t c,
           float stroke)
{
  float cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, hw = (x1 - x0) / 2, hh = (y1 - y0) / 2;
  if (r > hw) {
    r = hw;
  }
  if (r > hh) {
    r = hh;
  }
  int ya = (int) y0, yb = (int) ceilf(y1);
  for (int y = (ya > sy) ? ya : sy; (y < yb) && (y < ey); y++) {
    uint16_t *p = strip + (y - sy) * LCD_WIDTH;
    for (int x = (int) x0; (x < (int) ceilf(x1)) && (x < LCD_WIDTH); x++) {
      float d   = sd_rrect(x + 0.5f, y + 0.5f, cx, cy, hw, hh, r);
      float cov = clamp01(0.5f - d);
      if (stroke > 0) {
        cov -= clamp01(0.5f - (d + stroke));
      }
      cov *= clamp01(clip_x - x); // The end of a bar, with a soft edge
      put_px(&p[x], c, cov);
    }
  }
}

// Track colour of bars and gauges: the colour, dimmed towards the background
static uint16_t
dim(uint16_t c, int a)
{
  return blend(s_bg, c, a);
}

static void
draw_bar(uint16_t *strip, int sy, int ey, const lcd_shape_t *sh, int px0, int py0, int pw, int ph, uint16_t c)
{
  const float m = 2.0f; // Margin to the cell edges
  float x0 = px0 + m, y0 = py0 + m, x1 = px0 + pw - m, y1 = py0 + ph - m;
  float thick = (sh->flags & LCD_SHAPE_VERTICAL) ? (x1 - x0) : (y1 - y0);
  float r     = fminf(thick / 2, 6.0f);
  fill_rrect(strip, sy, ey, x0, y0, x1, y1, r, LCD_WIDTH, dim(c, 60), 0);
  if (!(sh->flags & LCD_SHAPE_VALID)) {
    return;
  }
  float v = sh->value / 1000.0f;
  if (sh->flags & LCD_SHAPE_VERTICAL) {
    // Upwards: the part below the level
    float top = y1 - (y1 - y0) * v;
    int from  = (int) top;
    if (from < sy) {
      from = sy;
    }
    // Draw it in the lines from the level down, with a soft top edge
    for (int y = from; (y < ey) && (y < (int) ceilf(y1)); y++) {
      float k     = clamp01(y + 1 - top);
      uint16_t *p = strip + (y - sy) * LCD_WIDTH;
      for (int x = (int) x0; x < (int) ceilf(x1); x++) {
        float d = sd_rrect(x + 0.5f, y + 0.5f, (x0 + x1) / 2, (y0 + y1) / 2, (x1 - x0) / 2, (y1 - y0) / 2, r);
        put_px(&p[x], c, clamp01(0.5f - d) * k);
      }
    }
  }
  else {
    fill_rrect(strip, sy, ey, x0, y0, x1, y1, r, x0 + (x1 - x0) * v, c, 0);
  }
}

// A 270° arc, open at the bottom
static void
draw_gauge(uint16_t *strip, int sy, int ey, const lcd_shape_t *sh, int px0, int py0, int pw, int ph, uint16_t c)
{
  const float A0 = -2.35619f, A1 = 2.35619f; // -135° to 135°, 0 at the top, clockwise
  float rad      = fminf(pw, ph) / 2.0f - 1.0f;
  float t        = fmaxf(3.0f, rad * 0.2f); // Ring width
  float rm       = rad - t / 2;             // Middle of the ring
  float cx       = px0 + pw / 2.0f;
  float cy       = py0 + ph / 2.0f + rad * 0.08f; // A little down: the opening is at the bottom
  bool valid     = (sh->flags & LCD_SHAPE_VALID) != 0;
  float av       = A0 + (A1 - A0) * (sh->value / 1000.0f);
  uint16_t track = dim(c, 60);
  // The ends of the arcs, for the round caps
  float e0x = cx + rm * sinf(A0), e0y = cy - rm * cosf(A0);
  float e1x = cx + rm * sinf(A1), e1y = cy - rm * cosf(A1);
  float evx = cx + rm * sinf(av), evy = cy - rm * cosf(av);

  int ya = (int) (cy - rad - 1), yb = (int) ceilf(cy + rad + 1);
  for (int y = (ya > sy) ? ya : sy; (y < yb) && (y < ey); y++) {
    if ((y < py0) || (y >= py0 + ph)) {
      continue;
    }
    uint16_t *p = strip + (y - sy) * LCD_WIDTH;
    float dy    = y + 0.5f - cy;
    for (int x = px0; x < px0 + pw; x++) {
      float dx   = x + 0.5f - cx;
      float d    = sqrtf(dx * dx + dy * dy);
      float ring = clamp01(0.5f - (fabsf(d - rm) - t / 2));
      float ang  = atan2f(dx, -dy);
      float in0  = clamp01((ang - A0) * d + 0.5f);
      float cap0 = clamp01(0.5f - (hypotf(x + 0.5f - e0x, y + 0.5f - e0y) - t / 2));
      float tr   = fmaxf(ring * in0 * clamp01((A1 - ang) * d + 0.5f), fmaxf(cap0, clamp01(0.5f - (hypotf(x + 0.5f - e1x, y + 0.5f - e1y) - t / 2))));
      if (tr <= 0.0f) {
        continue;
      }
      put_px(&p[x], track, tr);
      if (valid) {
        float capv = clamp01(0.5f - (hypotf(x + 0.5f - evx, y + 0.5f - evy) - t / 2));
        put_px(&p[x], c, fmaxf(ring * in0 * clamp01((av - ang) * d + 0.5f), fmaxf(cap0, capv)));
      }
    }
  }
}

// Height (pixels from the top) of a chart at column i of n columns, or -1
static float
chart_y(const lcd_shape_t *sh, int i, int ncols, float top, float height)
{
  if ((sh->npoints < 1) || (i < 0) || (i >= ncols)) {
    return -1;
  }
  // The newest point at the right edge, span points over the width
  int span  = (sh->span < 2) ? 2 : sh->span;
  float pos = (float) i * (span - 1) / (ncols > 1 ? ncols - 1 : 1);
  pos -= span - sh->npoints; // Points not yet there are at the left
  if (pos < 0) {
    return -1;
  }
  int j   = (int) pos;
  float f = pos - j;
  int a   = sh->points[j];
  int b   = (j + 1 < sh->npoints) ? sh->points[j + 1] : a;
  float v;
  if ((LCD_CHART_NONE == a) || (LCD_CHART_NONE == b)) {
    int k = (f < 0.5f) ? a : b;
    if (LCD_CHART_NONE == k) {
      return -1;
    }
    v = k;
  }
  else {
    v = a + (b - a) * f;
  }
  return top + height - v * height / 254.0f;
}

static void
draw_chart(uint16_t *strip, int sy, int ey, const lcd_shape_t *sh, int px0, int py0, int pw, int ph, uint16_t c)
{
  const float lw = 1.2f; // Half the line width
  float top      = py0 + 3.0f;
  float height   = ph - 7.0f;
  int x0         = px0 + 1;
  int ncols      = pw - 2;
  uint16_t grid  = dim(c, 45);
  uint16_t area  = dim(c, 80);

  for (int i = 0; i < ncols; i++) {
    int x   = x0 + i;
    float y = chart_y(sh, i, ncols, top, height);
    // Line segment of this column: half way to the neighbours
    float yl = chart_y(sh, i - 1, ncols, top, height);
    float yr = chart_y(sh, i + 1, ncols, top, height);
    float lo = y, hi = y;
    if (y >= 0) {
      if (yl >= 0) {
        lo = fminf(lo, (y + yl) / 2);
        hi = fmaxf(hi, (y + yl) / 2);
      }
      if (yr >= 0) {
        lo = fminf(lo, (y + yr) / 2);
        hi = fmaxf(hi, (y + yr) / 2);
      }
    }
    for (int py = (sy > py0) ? sy : py0; (py < ey) && (py < py0 + ph); py++) {
      uint16_t *p = strip + (py - sy) * LCD_WIDTH + x;
      float fy    = py + 0.5f;
      // Grid: dotted lines at a quarter, half and three quarters
      for (int q = 1; q < 4; q++) {
        if (((int) (top + height * q / 4) == py) && (0 == (x & 3))) {
          *p = grid;
        }
      }
      if (y < 0) {
        continue;
      }
      if ((sh->flags & LCD_SHAPE_FILL) && (fy > y) && (fy <= top + height + 1)) {
        *p = blend(*p, area, 200);
      }
      // Distance to the segment, for a soft line
      float d = (fy < lo) ? lo - fy : (fy > hi) ? fy - hi : 0.0f;
      put_px(p, c, clamp01(lw + 0.5f - d));
    }
  }
}

// Draw the shapes that have lines in sy..ey-1
static void
draw_shapes(uint16_t *strip, int sy, int ey)
{
  for (int i = 0; i < s_nshapes; i++) {
    const lcd_shape_t *sh = &s_shapes[i];
    int px0               = s_x0 + sh->x * s_cell_w;
    int py0               = s_y0 + sh->y * s_cell_h;
    int pw                = sh->w * s_cell_w;
    int ph                = sh->h * s_cell_h;
    if ((py0 >= ey) || (py0 + ph <= sy) || (pw < 4) || (ph < 4)) {
      continue;
    }
    uint16_t c = rgb565(sh->r, sh->g, sh->b);
    switch (sh->type) {
      case LCD_SHAPE_RECT:
        fill_rrect(strip, sy, ey, px0, py0, px0 + pw, py0 + ph, sh->radius, LCD_WIDTH, c,
                   (sh->flags & LCD_SHAPE_FILL) ? 0.0f : 2.0f);
        break;
      case LCD_SHAPE_BAR:
        draw_bar(strip, sy, ey, sh, px0, py0, pw, ph, c);
        break;
      case LCD_SHAPE_GAUGE:
        draw_gauge(strip, sy, ey, sh, px0, py0, pw, ph, c);
        break;
      case LCD_SHAPE_CHART:
        draw_chart(strip, sy, ey, sh, px0, py0, pw, ph, c);
        break;
      default:
        break;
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

// Draw lines y0..y1-1 of the screen, keep them in the copy, and send them
// (if send)
static void
send_lines(int y0, int y1, bool send)
{
  static int k;
  for (int sy = y0; sy < y1; sy += STRIP_LINES) {
    int ey = (sy + STRIP_LINES < y1) ? sy + STRIP_LINES : y1;
    xSemaphoreTake(s_free, portMAX_DELAY); // A buffer that is not being sent
    uint16_t *strip = s_strip[k];
    k               = !k;

    // Background, the shapes, then the cells that have lines in the strip
    for (int i = 0; i < (ey - sy) * LCD_WIDTH; i++) {
      strip[i] = s_bg;
    }
    if (s_on) {
      draw_shapes(strip, sy, ey);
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
    if (NULL != s_fb) {
      memcpy(s_fb + sy * LCD_WIDTH, strip, (ey - sy) * LCD_WIDTH * sizeof(uint16_t));
    }
    if (send) {
      esp_lcd_panel_draw_bitmap(s_panel, 0, sy, LCD_WIDTH, ey, strip);
    }
    else {
      xSemaphoreGive(s_free);
    }
  }
}

// ----------------------------------------------------------------------------
//                                Transitions
// ----------------------------------------------------------------------------

// Mix two RGB565 colours, a = 0 (c0) - 32 (c1). The three channels are
// spread over 32 bits with room between them, so they are mixed at once.
static inline uint16_t
mix565(uint16_t c0, uint16_t c1, uint32_t a)
{
  uint32_t x = (c0 | ((uint32_t) c0 << 16)) & 0x07E0F81F;
  uint32_t y = (c1 | ((uint32_t) c1 << 16)) & 0x07E0F81F;
  uint32_t r = ((x * (32 - a) + y * a) >> 5) & 0x07E0F81F;
  return (uint16_t) (r | (r >> 16));
}

// 0-1 to 0-32
static inline uint32_t
a32(float v)
{
  return (v <= 0.0f) ? 0 : (v >= 1.0f) ? 32 : (uint32_t) (v * 32.0f + 0.5f);
}

// Ease in and out (cubic)
static float
ease(float p)
{
  if (p < 0.5f) {
    return 4.0f * p * p * p;
  }
  float q = -2.0f * p + 2.0f;
  return 1.0f - q * q * q / 2.0f;
}

// Lines sy..ey-1 of a frame of the transition at e (0 old - 1 new)
static void
compose(uint16_t *strip, int sy, int ey, lcd_trans_t type, int dir, float e)
{
  const int W = LCD_WIDTH, H = LCD_HEIGHT;
  for (int y = sy; y < ey; y++) {
    uint16_t *d       = strip + (y - sy) * W;
    const uint16_t *o = s_old + y * W;
    const uint16_t *n = s_fb + y * W;
    switch (type) {
      case LCD_TRANS_FADE: {
        uint32_t a = a32(e);
        for (int x = 0; x < W; x++) {
          d[x] = mix565(o[x], n[x], a);
        }
      } break;
      case LCD_TRANS_SLIDE: {
        int off = (int) (e * W + 0.5f);
        if (dir > 0) { // Old out to the left, new in from the right
          memcpy(d, o + off, (W - off) * sizeof(uint16_t));
          memcpy(d + W - off, n, off * sizeof(uint16_t));
        }
        else {
          memcpy(d, n + W - off, off * sizeof(uint16_t));
          memcpy(d + off, o, (W - off) * sizeof(uint16_t));
        }
      } break;
      case LCD_TRANS_SLIDE_UP: {
        int off = (int) (e * H + 0.5f);
        const uint16_t *src;
        if (dir > 0) { // Old out at the top, new in from the bottom
          src = (y < H - off) ? s_old + (y + off) * W : s_fb + (y - (H - off)) * W;
        }
        else {
          src = (y < off) ? s_fb + (y + H - off) * W : s_old + (y - off) * W;
        }
        memcpy(d, src, W * sizeof(uint16_t));
      } break;
      case LCD_TRANS_COVER: {
        int off    = (int) (e * W + 0.5f);
        uint32_t k = a32(e * 0.7f); // The old screen darkens under the new one
        int x0     = (dir > 0) ? 0 : off;
        for (int x = 0; x < W - off; x++) {
          d[x0 + x] = mix565(o[x0 + x], 0, k);
        }
        if (dir > 0) {
          memcpy(d + W - off, n, off * sizeof(uint16_t));
        }
        else {
          memcpy(d, n + W - off, off * sizeof(uint16_t));
        }
      } break;
      case LCD_TRANS_WIPE: {
        // New up to the soft edge, old after it: only the edge is mixed
        const int soft = 48;
        int edge       = (int) (e * (W + soft));
        for (int x = 0; x < W; x++) {
          int lx = (dir > 0) ? x : W - 1 - x;
          int v  = edge - lx; // > soft: new, <= 0: old
          d[x]   = (v >= soft) ? n[x] : (v <= 0) ? o[x] : mix565(o[x], n[x], (uint32_t) (v * 32 / soft));
        }
      } break;
      case LCD_TRANS_IRIS: {
        // New inside the circle, old outside, mixed in a ring at its edge.
        // Per line: the span inside the ring is copied, the ring is mixed.
        const float soft = 10.0f;
        float rmax       = sqrtf((float) (W * W + H * H)) / 2.0f;
        float r          = e * (rmax + soft);
        float dy         = y - H / 2 + 0.5f;
        float ri         = r - soft; // Inside: all new
        int xi = 0, xo = 0;          // Half widths of the inner and the outer circle
        if (ri > fabsf(dy)) {
          xi = (int) sqrtf(ri * ri - dy * dy);
        }
        if (r > fabsf(dy)) {
          xo = (int) sqrtf(r * r - dy * dy) + 1;
        }
        for (int x = 0; x < W; x++) {
          int ax = abs(x - W / 2);
          if (ax < xi) {
            d[x] = n[x];
          }
          else if (ax >= xo) {
            d[x] = o[x];
          }
          else {
            float dx = x - W / 2 + 0.5f;
            d[x]     = mix565(o[x], n[x], a32((r - sqrtf(dx * dx + dy * dy)) / soft));
          }
        }
      } break;
      case LCD_TRANS_BLINDS: {
        const int nb = 10, bh = (H + nb - 1) / nb;
        int band     = y / bh;
        int ly       = (dir > 0) ? y % bh : bh - 1 - y % bh;
        int k        = (dir > 0) ? band : nb - 1 - band;
        // Each blind starts a little after the one before it
        float be = e * 1.6f - 0.6f * k / (nb - 1);
        uint32_t a = a32((be * (bh + 4) - ly) / 4.0f);
        if ((0 == a) || (32 == a)) {
          memcpy(d, a ? n : o, W * sizeof(uint16_t));
          break;
        }
        for (int x = 0; x < W; x++) {
          d[x] = mix565(o[x], n[x], a);
        }
      } break;
      case LCD_TRANS_DISSOLVE: {
        // Squares of 4 x 4 pixels, each with its own moment (a hash of its
        // place), fading in quickly
        uint32_t by = (uint32_t) y >> 2;
        int now     = (int) (e * 1.25f * 1024.0f); // 0-1280, the moments are 0-1023
        for (int x = 0; x < W; x += 4) {
          uint32_t h = ((uint32_t) (x >> 2) * 73856093u) ^ (by * 19349663u);
          h          = (h ^ (h >> 13)) * 0x5bd1e995u;
          int v      = (now - (int) ((h >> 22) & 0x3ff)) / 8; // 0-32 over 256 steps
          int m      = (W - x < 4) ? W - x : 4;
          if (v <= 0) {
            memcpy(d + x, o + x, m * sizeof(uint16_t));
          }
          else if (v >= 32) {
            memcpy(d + x, n + x, m * sizeof(uint16_t));
          }
          else {
            for (int i = 0; i < m; i++) {
              d[x + i] = mix565(o[x + i], n[x + i], (uint32_t) v);
            }
          }
        }
      } break;
      default:
        memcpy(d, n, W * sizeof(uint16_t));
        break;
    }
  }
}

// Send lines from the copy of the screen
static void
send_fb(void)
{
  static int k;
  for (int sy = 0; sy < LCD_HEIGHT; sy += STRIP_LINES) {
    int ey = (sy + STRIP_LINES < LCD_HEIGHT) ? sy + STRIP_LINES : LCD_HEIGHT;
    xSemaphoreTake(s_free, portMAX_DELAY);
    uint16_t *strip = s_strip[k];
    k               = !k;
    memcpy(strip, s_fb + sy * LCD_WIDTH, (ey - sy) * LCD_WIDTH * sizeof(uint16_t));
    esp_lcd_panel_draw_bitmap(s_panel, 0, sy, LCD_WIDTH, ey, strip);
  }
}

// Draw the new screen into the copy, then animate from the old one to it
static void
run_transition(lcd_trans_t type, int dir, int ms)
{
  memcpy(s_old, s_fb, FB_PIXELS * sizeof(uint16_t));
  send_lines(0, LCD_HEIGHT, false);

  static int k;
  int frames = 0;
  int64_t t0 = esp_timer_get_time();
  for (;; frames++) {
    float p = (float) (esp_timer_get_time() - t0) / (ms * 1000.0f);
    if (p >= 1.0f) {
      break;
    }
    float e = ease(p);
    for (int sy = 0; sy < LCD_HEIGHT; sy += STRIP_LINES) {
      int ey = (sy + STRIP_LINES < LCD_HEIGHT) ? sy + STRIP_LINES : LCD_HEIGHT;
      xSemaphoreTake(s_free, portMAX_DELAY);
      uint16_t *strip = s_strip[k];
      k               = !k;
      compose(strip, sy, ey, type, dir, e);
      esp_lcd_panel_draw_bitmap(s_panel, 0, sy, LCD_WIDTH, ey, strip);
    }
  }
  send_fb(); // Exactly the new screen
  ESP_LOGD(TAG, "Transition %d: %d frames in %d ms", type, frames, ms);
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
  lcd_trans_t trans = s_trans;
  s_trans           = LCD_TRANS_NONE;
  if ((LCD_TRANS_NONE != trans) && (NULL != s_old) && s_fb_ok && s_on) {
    s_all_dirty = false;
    memset(s_dirty, 0, sizeof(s_dirty));
    run_transition(trans, s_trans_dir, s_trans_ms);
    return;
  }
  if (s_all_dirty) {
    s_all_dirty = false;
    memset(s_dirty, 0, sizeof(s_dirty));
    send_lines(0, LCD_HEIGHT, true);
    s_fb_ok = (NULL != s_fb);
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
    send_lines(s_y0 + r * s_cell_h, s_y0 + (e + 1) * s_cell_h, true);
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

// Mark the rows a shape covers to be drawn again
static void
dirty_shape(const lcd_shape_t *sh)
{
  for (int r = sh->y; (r < sh->y + sh->h) && (r < s_cfg.rows); r++) {
    s_dirty[r] = true;
  }
}

void
lcd_write_shapes(const lcd_shape_t *shapes, int n)
{
  if (n > LCD_MAX_SHAPES) {
    n = LCD_MAX_SHAPES;
  }
  if (n < 0) {
    n = 0;
  }
  for (int i = 0; (i < n) || (i < s_nshapes); i++) {
    bool same = (i < n) && (i < s_nshapes) && (0 == memcmp(&shapes[i], &s_shapes[i], sizeof(lcd_shape_t)));
    if (same) {
      continue;
    }
    if (i < s_nshapes) {
      dirty_shape(&s_shapes[i]); // Where it was
    }
    if (i < n) {
      dirty_shape(&shapes[i]); // Where it is now
    }
  }
  memcpy(s_shapes, shapes, n * sizeof(lcd_shape_t));
  s_nshapes = n;
}

void
lcd_row_colours(const uint32_t *colours)
{
  for (int r = 0; r < s_cfg.rows; r++) {
    if (colours[r] != s_rowc[r]) {
      s_rowc[r]  = colours[r];
      s_dirty[r] = true;
    }
  }
}

void
lcd_transition(lcd_trans_t type, int dir, int ms)
{
  if ((type <= LCD_TRANS_NONE) || (type >= LCD_TRANS_COUNT)) {
    s_trans = LCD_TRANS_NONE;
    return;
  }
  s_trans     = type;
  s_trans_dir = (dir < 0) ? -1 : 1;
  s_trans_ms  = (ms < 50) ? 50 : (ms > 3000) ? 3000 : ms;
}
