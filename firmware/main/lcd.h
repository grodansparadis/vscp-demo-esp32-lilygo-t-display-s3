/*
  lcd.h - The TFT display of the LilyGO T-Display S3, as a character display

  VSCP LilyGO T-Display S3 demo (vscp-demo-esp32-lilygo-t-display-s3)

  The board has a 1.9" 170 x 320 colour TFT (ST7789 controller) on an 8-bit
  parallel ("Intel 8080", i80) bus. The rest of the firmware sees it as a
  character display, like the character LCDs of the VSCP LCD display demo:
  a grid of cells (8-40 columns, 1-8 rows), each showing a character code
  of the TFT character set (CHARSET_TFT in charmap.h) or one of eight user
  glyphs (5 x 8 dots, codes 8-15). So the templates, screens, alarms, big
  digits and images of display.c work unchanged.

  The driver draws the characters with anti-aliased fonts (tft_font.h) in
  the largest size that fits a cell. The "backlight colour" of a screen
  (layout, registers 7-9) is the colour of the text (theme "dark") or of the
  background (theme "lcd", like a backlit LCD); its brightness is the
  backlight's brightness (PWM).

  All functions are called from the display task only (not thread safe).

  This file is part of the VSCP (https://www.vscp.org)

  The MIT License (MIT)
  Copyright (C) 2026 Ake Hedman, the VSCP project <info@vscp.org>
*/

#ifndef _VSCP_LCD_H_
#define _VSCP_LCD_H_

#include <stdbool.h>
#include <stdint.h>

#include <esp_err.h>

#define LCD_MAX_COLS   40 // Per row
#define LCD_MAX_ROWS   8  // In all
#define LCD_GLYPHS     8  // User defined characters
#define LCD_GLYPH_BASE 8  // Character code of glyph 0

#define LCD_WIDTH  320 // Pixels, landscape
#define LCD_HEIGHT 170

typedef enum {
  LCD_THEME_DARK = 0, // Text in the colour on black
  LCD_THEME_LCD,      // Dark text on the colour, like a backlit LCD
} lcd_theme_t;

typedef struct {
  uint8_t cols;      // Columns, 8 - 40
  uint8_t rows;      // Rows, 1 - 8
  bool flip;         // Turned 180°: the USB connector on the right (default left)
  lcd_theme_t theme;
  bool dots;         // User glyphs as separate dots (dot matrix look), else solid
  uint8_t max_font;  // Largest font size in pixels to use, 0 = as large as fits
} lcd_config_t;

/*!
  Fill a configuration with the defaults (20 x 6, dark theme).
*/
void
lcd_config_defaults(lcd_config_t *cfg);

/*!
  Start the display with a configuration. Can be called again with a new
  configuration: the hardware is set up once, the grid again.

  @return ESP_OK if the display was set up
*/
esp_err_t
lcd_init(const lcd_config_t *cfg);

/*!
  Release the bus and the pins.
*/
void
lcd_deinit(void);

/*!
  @return true if the display was set up
*/
bool
lcd_ok(void);

/*!
  @return Text describing the display state ("OK, font 24 px", ...)
*/
const char *
lcd_status(void);

/*!
  Give a whole frame. Drawn by lcd_flush().

  @param cells rows * cols character codes, row by row. Codes 8-15 are the
               user defined glyphs 0-7.
*/
void
lcd_write_frame(const uint8_t *cells);

/*!
  Define a user glyph.

  @param idx 0-7
  @param rows 8 bytes, bit 4 is the leftmost dot
*/
void
lcd_define_glyph(uint8_t idx, const uint8_t rows[8]);

/*!
  Show the characters, or only the background. Used to blink.
*/
void
lcd_display_on(bool on);

/*!
  Set the backlight.

  @param on Backlight on
  @param r,g,b Colour. The largest of them is the brightness.
*/
void
lcd_backlight(bool on, uint8_t r, uint8_t g, uint8_t b);

/*!
  Character LCDs have a contrast; a TFT has not. Does nothing.
*/
void
lcd_contrast(uint8_t duty);

/*!
  Draw what changed since the last flush (cells, glyphs, colours) and send
  it to the display.
*/
void
lcd_flush(void);

/*!
  The font in use, for the web view to draw the same.

  @param size Em size in pixels
  @param adv,height Size of the font's cell
  @param ascent Baseline from the top of the font's cell
*/
void
lcd_font_info(int *size, int *adv, int *height, int *ascent);

#define LCD_QR_MAX 57 // Largest QR code (version 10), modules a side

/*!
  Show a QR code at the right of the screen, over the cells (Wi-Fi setup).

  @param modules size * size bytes, row by row, non-zero = dark
  @param size Modules a side, 0 = no QR code
*/
void
lcd_qr(const uint8_t *modules, int size);

/*!
  Draw and send everything again.
*/
void
lcd_refresh(void);

// ----------------------------------------------------------------------------
//                                  Graphics
// ----------------------------------------------------------------------------
//
// Shapes are drawn under the characters, in an area of cells: bars, gauges,
// charts and boxes. Text written over a shape is blended onto it, so a value
// can stand in a gauge or on a bar.

#define LCD_MAX_SHAPES   8   // On the display at a time
#define LCD_CHART_POINTS 128 // Points of a chart
#define LCD_CHART_NONE   255 // A point without a value

typedef enum {
  LCD_SHAPE_RECT = 0, // A box, filled or as a frame
  LCD_SHAPE_BAR,      // A level bar
  LCD_SHAPE_GAUGE,    // A 270° arc
  LCD_SHAPE_CHART,    // A line or area graph
} lcd_shape_type_t;

#define LCD_SHAPE_FILL     0x01 // Rect: filled (else a frame). Chart: area under the line
#define LCD_SHAPE_VERTICAL 0x02 // Bar: fills upwards (else to the right)
#define LCD_SHAPE_VALID    0x04 // Bar, gauge: value is valid (else only the track is drawn)

typedef struct {
  uint8_t type;      // lcd_shape_type_t
  uint8_t flags;     // LCD_SHAPE_...
  uint8_t x, y;      // Top left cell
  uint8_t w, h;      // Cells
  uint8_t r, g, b;   // Colour
  uint8_t radius;    // Rect: corner radius in pixels. Rect frame: also the line width is 2
  uint16_t value;    // Bar, gauge: level 0-1000
  uint8_t span;      // Chart: points over the width (2 - LCD_CHART_POINTS)
  uint8_t npoints;   // Chart: points there are (at most span), the newest last, at the right edge
  uint8_t points[LCD_CHART_POINTS]; // Chart: 0-254 bottom to top, LCD_CHART_NONE = no value
} lcd_shape_t;

/*!
  Set the shapes to draw. Only the rows whose shapes changed are drawn again.

  @param shapes The shapes, drawn in this order
  @param n Number of shapes, 0 - LCD_MAX_SHAPES
*/
void
lcd_write_shapes(const lcd_shape_t *shapes, int n);

#define LCD_ROW_DEFAULT 0xFF000000 // Row colour: the display's text colour

/*!
  Set the text colour of each row.

  @param colours rows values: 0xRRGGBB, or LCD_ROW_DEFAULT
*/
void
lcd_row_colours(const uint32_t *colours);

// ----------------------------------------------------------------------------
//                                Transitions
// ----------------------------------------------------------------------------
//
// The next lcd_flush() can move from what is shown to the new content with
// an animation instead of at once. The driver keeps a copy of the screen in
// PSRAM; without PSRAM the change is at once.

typedef enum {
  LCD_TRANS_NONE = 0, // At once
  LCD_TRANS_FADE,     // Cross-fade
  LCD_TRANS_SLIDE,    // The new screen pushes the old one out, sideways
  LCD_TRANS_SLIDE_UP, // The same, up or down
  LCD_TRANS_COVER,    // The new screen slides in over the old one, which darkens
  LCD_TRANS_WIPE,     // A soft edge sweeps across
  LCD_TRANS_IRIS,     // A circle opens from the middle
  LCD_TRANS_BLINDS,   // Horizontal blinds open one after the other
  LCD_TRANS_DISSOLVE, // Small squares change in a random order
  LCD_TRANS_COUNT
} lcd_trans_t;

/*!
  Animate the next lcd_flush(). It takes ms milliseconds and returns when
  the animation is done.

  @param type The animation
  @param dir 1 forwards (next screen: from the right or the bottom), -1
             backwards
  @param ms Duration, 50 - 3000
*/
void
lcd_transition(lcd_trans_t type, int dir, int ms);

#endif
