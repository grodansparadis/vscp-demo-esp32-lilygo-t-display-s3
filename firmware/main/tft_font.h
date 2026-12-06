/*
  tft_font.h - Bitmap fonts of the TFT display

  VSCP LilyGO T-Display S3 demo (vscp-demo-esp32-lilygo-t-display-s3)

  The fonts are made by tools/gen_font.py (font_data.c). Each font has the
  character codes 0x20-0xFF of the display's character set (CHARSET_TFT in
  charmap.h): ASCII, symbols at 0x7F-0x9F and Latin-1. A glyph is stored
  cropped to its ink, 4 bits a pixel (0 = background, 15 = full colour),
  two pixels a byte, the left pixel in the high nibble, rows one after the
  other without padding.

  This file is part of the VSCP (https://www.vscp.org)

  The MIT License (MIT)
  Copyright (C) 2026 Ake Hedman, the VSCP project <info@vscp.org>
*/

#ifndef _VSCP_TFT_FONT_H_
#define _VSCP_TFT_FONT_H_

#include <stdint.h>

#define TFT_FONT_COUNT 12
#define TFT_FONT_FIRST 0x20 // First character code in a font

typedef struct {
  uint32_t offset; // Into the font's bits
  int8_t x, y;     // Top left of the ink in the cell
  uint8_t w, h;    // Size of the ink, 0 = blank
} tft_glyph_t;

typedef struct {
  uint8_t size;   // Em size in pixels
  uint8_t adv;    // Cell width
  uint8_t height; // Cell height
  uint8_t ascent; // Baseline from the top of the cell
  const tft_glyph_t *glyphs; // Codes 0x20-0xFF
  const uint8_t *bits;
} tft_font_t;

// Smallest first
extern const tft_font_t g_tft_fonts[TFT_FONT_COUNT];

#endif
