/*
  charmap.c - Character sets of character LCDs, UTF-8 to LCD codes

  VSCP LilyGO T-Display S3 demo (vscp-demo-esp32-lilygo-t-display-s3)

  This file is part of the VSCP (https://www.vscp.org)

  The MIT License (MIT)
  Copyright (C) 2026 Ake Hedman, the VSCP project <info@vscp.org>
*/

#include <string.h>
#include <strings.h>

#include "charmap.h"

// ----------------------------------------------------------------------------
//                                   UTF-8
// ----------------------------------------------------------------------------

uint32_t
utf8_next(const char **s)
{
  const uint8_t *p = (const uint8_t *) *s;
  uint32_t cp;
  int n;

  if (0 == p[0]) {
    return 0;
  }
  if (p[0] < 0x80) {
    *s += 1;
    return p[0];
  }
  if (0xC0 == (p[0] & 0xE0)) {
    cp = p[0] & 0x1F;
    n  = 1;
  }
  else if (0xE0 == (p[0] & 0xF0)) {
    cp = p[0] & 0x0F;
    n  = 2;
  }
  else if (0xF0 == (p[0] & 0xF8)) {
    cp = p[0] & 0x07;
    n  = 3;
  }
  else {
    *s += 1;
    return 0xFFFD;
  }
  for (int i = 1; i <= n; i++) {
    if (0x80 != (p[i] & 0xC0)) {
      *s += i; // Stop at the bad byte (also at the terminating zero)
      return 0xFFFD;
    }
    cp = (cp << 6) | (p[i] & 0x3F);
  }
  *s += n + 1;
  return cp;
}

size_t
utf8_put(char *out, size_t size, uint32_t cp)
{
  uint8_t *o = (uint8_t *) out;
  if (cp < 0x80) {
    if (size < 1) {
      return 0;
    }
    o[0] = (uint8_t) cp;
    return 1;
  }
  if (cp < 0x800) {
    if (size < 2) {
      return 0;
    }
    o[0] = 0xC0 | (cp >> 6);
    o[1] = 0x80 | (cp & 0x3F);
    return 2;
  }
  if (cp < 0x10000) {
    if (size < 3) {
      return 0;
    }
    o[0] = 0xE0 | (cp >> 12);
    o[1] = 0x80 | ((cp >> 6) & 0x3F);
    o[2] = 0x80 | (cp & 0x3F);
    return 3;
  }
  if (size < 4) {
    return 0;
  }
  o[0] = 0xF0 | (cp >> 18);
  o[1] = 0x80 | ((cp >> 12) & 0x3F);
  o[2] = 0x80 | ((cp >> 6) & 0x3F);
  o[3] = 0x80 | (cp & 0x3F);
  return 4;
}

size_t
utf8_len(const char *s)
{
  size_t n = 0;
  while (0 != utf8_next(&s)) {
    n++;
  }
  return n;
}

// ----------------------------------------------------------------------------
//                                 ROM codes
// ----------------------------------------------------------------------------

typedef struct {
  uint16_t cp;
  uint8_t code;
} cmap_t;

// HD44780U ROM code A00: characters above 0x7F that have a Unicode match
static const cmap_t s_a00[] = {
  { 0x00A5, 0x5C }, // ¥ (no backslash in A00)
  { 0x2192, 0x7E }, // → (no tilde in A00)
  { 0x2190, 0x7F }, // ←
  { 0x3002, 0xA1 }, // 。
  { 0x00B7, 0xA5 }, // ·
  { 0x30FB, 0xA5 }, // ・
  { 0x00B0, 0xDF }, // °
  { 0x03B1, 0xE0 }, // α
  { 0x00E4, 0xE1 }, // ä
  { 0x00DF, 0xE2 }, // ß
  { 0x03B2, 0xE2 }, // β
  { 0x03B5, 0xE3 }, // ε
  { 0x00B5, 0xE4 }, // µ
  { 0x03BC, 0xE4 }, // μ
  { 0x03C3, 0xE5 }, // σ
  { 0x03C1, 0xE6 }, // ρ
  { 0x221A, 0xE8 }, // √
  { 0x00A2, 0xEC }, // ¢
  { 0x00F1, 0xEE }, // ñ
  { 0x00F6, 0xEF }, // ö
  { 0x03B8, 0xF2 }, // θ
  { 0x221E, 0xF3 }, // ∞
  { 0x03A9, 0xF4 }, // Ω
  { 0x2126, 0xF4 }, // Ω (ohm sign)
  { 0x00FC, 0xF5 }, // ü
  { 0x03A3, 0xF6 }, // Σ
  { 0x03C0, 0xF7 }, // π
  { 0x00F7, 0xFD }, // ÷
  { 0x2588, 0xFF }, // █
};

// CHARSET_TFT: the symbols at codes 0x7F-0x9F (Latin-1 has control codes
// there). Must be the same table as EXTRA in tools/gen_font.py.
static const uint16_t s_tft_extra[33] = {
  0x2588, 0x20AC, 0x2030, 0x2022, 0x2026, 0x2190, 0x2191, 0x2192, 0x2193, 0x2194, 0x2195,
  0x2264, 0x2265, 0x2260, 0x2248, 0x221E, 0x221A, 0x03A9, 0x03C0, 0x0394, 0x2211, 0x2122,
  0x25B2, 0x25BC, 0x25C0, 0x25B6, 0x2591, 0x2592, 0x2593, 0x25CF, 0x25CB, 0x2605, 0x2665,
};

int
charmap_to_lcd(charset_t cs, uint32_t cp)
{
  if (cp < 0x20) {
    return ' ';
  }
  switch (cs) {
    case CHARSET_RAW:
      return (cp < 0x100) ? (int) cp : -1;

    case CHARSET_TFT:
      if ((cp < 0x7F) || ((cp >= 0xA0) && (cp < 0x100))) {
        return (int) cp;
      }
      if (0x2126 == cp) { // Ohm sign: the Greek capital omega
        cp = 0x03A9;
      }
      for (int i = 0; i < 33; i++) {
        if (s_tft_extra[i] == cp) {
          return 0x7F + i;
        }
      }
      return -1;

    case CHARSET_A02:
      // ASCII and the Latin-1 supplement are where ISO 8859-1 has them
      if ((cp < 0x80) || ((cp >= 0xA0) && (cp < 0x100))) {
        return (int) cp;
      }
      if (0x2588 == cp) {
        return 0xFF;
      }
      return -1;

    case CHARSET_A00:
    default:
      if ((cp < 0x7E) && ('\\' != cp)) {
        return (int) cp;
      }
      if ((cp >= 0xFF61) && (cp <= 0xFF9F)) { // Half width katakana (JIS X 0201)
        return (int) (cp - 0xFF61 + 0xA1);
      }
      for (size_t i = 0; i < sizeof(s_a00) / sizeof(s_a00[0]); i++) {
        if (s_a00[i].cp == cp) {
          return s_a00[i].code;
        }
      }
      return -1;
  }
}

uint32_t
charmap_from_lcd(charset_t cs, uint8_t code)
{
  if (code < 0x20) {
    return ' ';
  }
  switch (cs) {
    case CHARSET_TFT:
      return ((code >= 0x7F) && (code < 0xA0)) ? s_tft_extra[code - 0x7F] : code;
    case CHARSET_RAW:
    case CHARSET_A02:
      return code;
    case CHARSET_A00:
    default:
      if ((code < 0x7E) && (0x5C != code)) {
        return code;
      }
      if ((code >= 0xA1) && (code <= 0xDF) && (0xA5 != code)) {
        return 0xFF61 + (code - 0xA1);
      }
      for (size_t i = 0; i < sizeof(s_a00) / sizeof(s_a00[0]); i++) {
        if (s_a00[i].code == code) {
          return s_a00[i].cp;
        }
      }
      return 0x25A1; // □
  }
}

// ----------------------------------------------------------------------------
//                               Built in glyphs
// ----------------------------------------------------------------------------

typedef struct {
  uint16_t cp;
  uint8_t rows[8];
} builtin_glyph_t;

static const builtin_glyph_t s_builtin[] = {
  { '\\', { 0x00, 0x10, 0x08, 0x04, 0x02, 0x01, 0x00, 0x00 } },
  { '~', { 0x00, 0x00, 0x08, 0x15, 0x02, 0x00, 0x00, 0x00 } },
  { 0x00E5, { 0x04, 0x0A, 0x04, 0x0E, 0x01, 0x0F, 0x11, 0x0F } }, // å
  { 0x00C5, { 0x0E, 0x0A, 0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11 } }, // Å
  { 0x00E4, { 0x0A, 0x00, 0x0E, 0x01, 0x0F, 0x11, 0x0F, 0x00 } }, // ä
  { 0x00C4, { 0x0A, 0x00, 0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11 } }, // Ä
  { 0x00F6, { 0x0A, 0x00, 0x0E, 0x11, 0x11, 0x11, 0x0E, 0x00 } }, // ö
  { 0x00D6, { 0x0A, 0x00, 0x0E, 0x11, 0x11, 0x11, 0x11, 0x0E } }, // Ö
  { 0x00DC, { 0x0A, 0x00, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E } }, // Ü
  { 0x00E6, { 0x00, 0x00, 0x1A, 0x05, 0x0F, 0x14, 0x0F, 0x00 } }, // æ
  { 0x00C6, { 0x0F, 0x14, 0x14, 0x1F, 0x14, 0x14, 0x17, 0x00 } }, // Æ
  { 0x00F8, { 0x00, 0x01, 0x0E, 0x13, 0x15, 0x19, 0x0E, 0x10 } }, // ø
  { 0x00D8, { 0x0E, 0x13, 0x13, 0x15, 0x19, 0x19, 0x0E, 0x00 } }, // Ø
  { 0x00E9, { 0x02, 0x04, 0x0E, 0x11, 0x1F, 0x10, 0x0E, 0x00 } }, // é
  { 0x00E8, { 0x08, 0x04, 0x0E, 0x11, 0x1F, 0x10, 0x0E, 0x00 } }, // è
  { 0x20AC, { 0x07, 0x08, 0x1E, 0x08, 0x1E, 0x08, 0x07, 0x00 } }, // €
  { 0x00B0, { 0x0C, 0x12, 0x12, 0x0C, 0x00, 0x00, 0x00, 0x00 } }, // °
  { 0x2191, { 0x04, 0x0E, 0x15, 0x04, 0x04, 0x04, 0x04, 0x00 } }, // ↑
  { 0x2193, { 0x04, 0x04, 0x04, 0x04, 0x15, 0x0E, 0x04, 0x00 } }, // ↓
};

const uint8_t *
charmap_builtin_glyph(uint32_t cp)
{
  for (size_t i = 0; i < sizeof(s_builtin) / sizeof(s_builtin[0]); i++) {
    if (s_builtin[i].cp == cp) {
      return s_builtin[i].rows;
    }
  }
  return NULL;
}

// ----------------------------------------------------------------------------
//                                 Big font
// ----------------------------------------------------------------------------

static const uint8_t s_bigfont[BIGFONT_GLYPHS][8] = {
  { 0x1F, 0x1F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // Top bar
  { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F, 0x1F }, // Bottom bar
  { 0x1F, 0x1F, 0x00, 0x00, 0x00, 0x00, 0x1F, 0x1F }, // Both
  { 0x00, 0x00, 0x0E, 0x0E, 0x0E, 0x00, 0x00, 0x00 }, // Dot
};

const uint8_t *
charmap_bigfont_glyph(bigfont_glyph_t g)
{
  return (g < BIGFONT_GLYPHS) ? s_bigfont[g] : NULL;
}

int
charmap_bigfont_segments(uint32_t cp)
{
  //                                   0     1     2     3     4     5     6     7     8     9
  static const uint8_t digits[10] = { 0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F };
  if ((cp >= '0') && (cp <= '9')) {
    return digits[cp - '0'];
  }
  if ('-' == cp) {
    return 0x40;
  }
  if (' ' == cp) {
    return 0;
  }
  return -1;
}

// ----------------------------------------------------------------------------

charset_t
charmap_from_name(const char *name)
{
  if (NULL != name) {
    if (0 == strcasecmp(name, "A02")) {
      return CHARSET_A02;
    }
    if (0 == strcasecmp(name, "raw")) {
      return CHARSET_RAW;
    }
    if (0 == strcasecmp(name, "A00")) {
      return CHARSET_A00;
    }
  }
  return CHARSET_TFT;
}

const char *
charmap_name(charset_t cs)
{
  switch (cs) {
    case CHARSET_A02:
      return "A02";
    case CHARSET_RAW:
      return "raw";
    case CHARSET_TFT:
      return "TFT";
    default:
      return "A00";
  }
}
