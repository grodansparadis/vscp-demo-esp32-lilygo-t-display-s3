/*
  charmap.h - Character sets of character LCDs, UTF-8 to LCD codes

  VSCP LilyGO T-Display S3 demo (vscp-demo-esp32-lilygo-t-display-s3)

  The TFT display of this board draws its characters from its own fonts
  (CHARSET_TFT, tft_font.h); the character LCD sets are kept so a layout
  made for one of the VSCP LCD displays can be tried here as it would look.

  Character LCDs have a fixed character ROM. The HD44780U comes with ROM code
  A00 (English/Japanese) or A02 (English/European); Winstar WS0010 OLEDs have
  four font tables selected by software. Templates are written in UTF-8 and
  each character is mapped to the ROM code that shows it. Characters the ROM
  does not have are drawn with a user glyph (CGRAM), from the template's own
  glyphs or the built in ones (å Å Ä Ö Ü æ Æ ø Ø é € \ ~).

  This file is part of the VSCP (https://www.vscp.org)

  The MIT License (MIT)
  Copyright (C) 2026 Ake Hedman, the VSCP project <info@vscp.org>
*/

#ifndef _VSCP_CHARMAP_H_
#define _VSCP_CHARMAP_H_

#include <stddef.h>
#include <stdint.h>

typedef enum {
  CHARSET_A00 = 0, // HD44780U A00, WS0010 font table 0 (English/Japanese)
  CHARSET_A02,     // HD44780U A02, WS0010 Western European tables (Latin-1 like)
  CHARSET_RAW,     // Code points below 256 are sent as they are
  CHARSET_TFT,     // The TFT's fonts (tft_font.h): ASCII, symbols at 0x7F-0x9F, Latin-1
} charset_t;

// First private use code point. Templates use U+E000.. internally for inline
// images; the web mirror shows user glyph n as U+E000 + n.
#define CHARMAP_PUA_BASE 0xE000u

/*!
  Decode one UTF-8 character.

  @param s String; advanced past the character
  @return Code point, 0 at the end of the string. Bad sequences give U+FFFD.
*/
uint32_t
utf8_next(const char **s);

/*!
  Encode a code point as UTF-8.

  @return Number of bytes written (0 if it does not fit)
*/
size_t
utf8_put(char *out, size_t size, uint32_t cp);

/*!
  @return Number of characters (code points) in a UTF-8 string
*/
size_t
utf8_len(const char *s);

/*!
  Map a code point to an LCD ROM code.

  @return The code, or -1 if the ROM does not have the character
*/
int
charmap_to_lcd(charset_t cs, uint32_t cp);

/*!
  Map an LCD ROM code (not a user glyph) to the code point it shows.
*/
uint32_t
charmap_from_lcd(charset_t cs, uint8_t code);

/*!
  Built in glyph for a character the ROM may not have.

  @return 8 rows (bit 4 leftmost pixel) or NULL
*/
const uint8_t *
charmap_builtin_glyph(uint32_t cp);

// Glyphs of the big digit font (two rows high, three columns wide)
typedef enum {
  BIGFONT_TOP = 0, // Bar at the top of the cell
  BIGFONT_BOTTOM,  // Bar at the bottom
  BIGFONT_BOTH,    // Bars at the top and the bottom
  BIGFONT_DOT,     // Dot in the middle (colon, decimal point)
  BIGFONT_GLYPHS
} bigfont_glyph_t;

const uint8_t *
charmap_bigfont_glyph(bigfont_glyph_t g);

/*!
  Seven segment pattern of a digit (bit 0 = a ... bit 6 = g), -1 for
  characters the big font does not have.
*/
int
charmap_bigfont_segments(uint32_t cp);

/*!
  @return Charset from its name ("A00", "A02", "raw", "TFT"); TFT if unknown
*/
charset_t
charmap_from_name(const char *name);

const char *
charmap_name(charset_t cs);

#endif
