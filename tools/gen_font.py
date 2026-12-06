#!/usr/bin/env python3
"""
gen_font.py - Make the TFT fonts of the firmware (firmware/main/font_data.c)

  python3 tools/gen_font.py [font.ttf]

The display is a grid of character cells (like a character LCD). Each
character code 0x20-0xFF of the display's character set (see charmap.c,
CHARSET_TFT) is drawn from a bitmap font. This script renders the font in
several sizes with anti-aliasing (16 grey levels, 4 bits a pixel) and
writes them as C arrays. The firmware picks the largest size that fits the
cell (tft_font_pick() in lcd.c).

The font is DejaVu Sans Mono Bold (Bitstream Vera licence, free to use and
embed): on Debian/Ubuntu in the package fonts-dejavu-core.

Needs Pillow (python3-pil).
"""

import os
import sys

from PIL import Image, ImageDraw, ImageFont

FONT = "/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf"

# Font sizes in pixels (em). The cell of a size is about 0.6 x 1.17 em.
SIZES = [11, 13, 15, 17, 20, 24, 28, 33, 39, 46, 54, 64]

# Codes 0x7F-0x9F: symbols that Latin-1 does not have. Must be the same
# table as s_tft_extra in firmware/main/charmap.c.
LICENSE = """\
Copyright (c) 2003 by Bitstream, Inc. All Rights Reserved. Bitstream Vera is
a trademark of Bitstream, Inc. DejaVu changes are in public domain.

Permission is hereby granted, free of charge, to any person obtaining a copy
of the fonts accompanying this license ("Fonts") and associated
documentation files (the "Font Software"), to reproduce and distribute the
Font Software, including without limitation the rights to use, copy, merge,
publish, distribute, and/or sell copies of the Font Software, and to permit
persons to whom the Font Software is furnished to do so, subject to the
following conditions:

The above copyright and trademark notices and this permission notice shall
be included in all copies of one or more of the Font Software typefaces.

The Font Software may be modified, altered, or added to, and in particular
the designs of glyphs or characters in the Fonts may be modified and
additional glyphs or characters may be added to the Fonts, only if the fonts
are renamed to names not containing either the words "Bitstream" or the word
"Vera".

This License becomes null and void to the extent applicable to Fonts or Font
Software that has been modified and is distributed under the "Bitstream
Vera" names.

The Font Software may be sold as part of a larger software package but no
copy of one or more of the Font Software typefaces may be sold by itself.

THE FONT SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
OR IMPLIED, INCLUDING BUT NOT LIMITED TO ANY WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT OF COPYRIGHT, PATENT,
TRADEMARK, OR OTHER RIGHT. IN NO EVENT SHALL BITSTREAM OR THE GNOME
FOUNDATION BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, INCLUDING
ANY GENERAL, SPECIAL, INDIRECT, INCIDENTAL, OR CONSEQUENTIAL DAMAGES,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF
THE USE OR INABILITY TO USE THE FONT SOFTWARE OR FROM OTHER DEALINGS IN THE
FONT SOFTWARE.

Except as contained in this notice, the names of Gnome, the Gnome
Foundation, and Bitstream Inc., shall not be used in advertising or
otherwise to promote the sale, use or other dealings in this Font Software
without prior written authorization from the Gnome Foundation or Bitstream
Inc., respectively. For further information, contact: fonts at gnome dot
org.
"""

EXTRA = "█€‰•…←↑→↓↔↕≤≥≠≈∞√ΩπΔ∑™▲▼◀▶░▒▓●○★♥"
assert len(EXTRA) == 33


def code_to_char(code):
    if 0x20 <= code <= 0x7E or 0xA0 <= code <= 0xFF:
        return chr(code)
    if 0x7F <= code <= 0x9F:
        return EXTRA[code - 0x7F]
    return None


def render(font_path, size):
    font = ImageFont.truetype(font_path, size)
    ascent, descent = font.getmetrics()
    adv = round(font.getlength("M"))
    height = ascent + descent
    glyphs = []
    for code in range(0x20, 0x100):
        ch = code_to_char(code)
        # Draw on a canvas larger than the cell: some glyphs reach outside
        pad = size
        img = Image.new("L", (adv + 2 * pad, height + 2 * pad), 0)
        ImageDraw.Draw(img).text((pad, pad), ch, font=font, fill=255)
        bbox = img.getbbox()
        if bbox is None:
            glyphs.append((0, 0, 0, 0, b""))
            continue
        x0, y0, x1, y1 = bbox
        # Clip to the cell
        x0, y0 = max(x0, pad), max(y0, pad)
        x1, y1 = min(x1, pad + adv), min(y1, pad + height)
        w, h = x1 - x0, y1 - y0
        if w <= 0 or h <= 0:
            glyphs.append((0, 0, 0, 0, b""))
            continue
        px = img.crop((x0, y0, x1, y1)).load()
        data = bytearray()
        nib = []
        for y in range(h):
            for x in range(w):
                nib.append((px[x, y] + 8) * 15 // 255 if px[x, y] else 0)
        if len(nib) % 2:
            nib.append(0)
        for i in range(0, len(nib), 2):
            data.append((nib[i] << 4) | nib[i + 1])
        glyphs.append((x0 - pad, y0 - pad, w, h, bytes(data)))
    return adv, height, ascent, glyphs


def main():
    font_path = sys.argv[1] if len(sys.argv) > 1 else FONT
    here = os.path.dirname(os.path.abspath(__file__))
    out = os.path.join(here, "..", "firmware", "main", "font_data.c")
    lines = [
        "/*",
        "  font_data.c - Bitmap fonts of the TFT display, made by tools/gen_font.py",
        "",
        "  Do not edit: change and run tools/gen_font.py instead.",
        "",
        "  Font: %s (%d sizes)" % (os.path.basename(font_path), len(SIZES)),
        "  The bitmaps are made from the DejaVu fonts (https://dejavu-fonts.github.io),",
        "  under this licence:",
        "",
    ] + ["  " + l if l else "" for l in LICENSE.splitlines()] + [
        "*/",
        "",
        '#include "tft_font.h"',
        "",
    ]
    fonts = []
    total = 0
    for size in SIZES:
        adv, height, ascent, glyphs = render(font_path, size)
        blob = bytearray()
        index = []
        for (x, y, w, h, data) in glyphs:
            index.append((len(blob), x, y, w, h))
            blob += data
        total += len(blob) + 8 * len(index)
        name = "s_f%d" % size
        lines.append("static const uint8_t %s_bits[%d] = {" % (name, max(1, len(blob))))
        for i in range(0, len(blob), 24):
            lines.append("  " + ",".join("0x%02x" % b for b in blob[i:i + 24]) + ",")
        lines.append("};")
        lines.append("static const tft_glyph_t %s_glyphs[%d] = {" % (name, len(index)))
        for (off, x, y, w, h) in index:
            lines.append("  { %d, %d, %d, %d, %d }," % (off, x, y, w, h))
        lines.append("};")
        lines.append("")
        fonts.append((size, adv, height, ascent, name))
    lines.append("const tft_font_t g_tft_fonts[TFT_FONT_COUNT] = {")
    for (size, adv, height, ascent, name) in fonts:
        lines.append("  { %d, %d, %d, %d, %s_glyphs, %s_bits }," % (size, adv, height, ascent, name, name))
    lines.append("};")
    lines.append("")
    open(out, "w").write("\n".join(lines))

    hdr = os.path.join(here, "..", "firmware", "main", "tft_font.h")
    src = open(hdr).read()
    import re
    src2 = re.sub(r"#define TFT_FONT_COUNT \d+", "#define TFT_FONT_COUNT %d" % len(SIZES), src)
    if src2 != src:
        open(hdr, "w").write(src2)
    print("%s: %d sizes, %d kB" % (out, len(SIZES), total // 1024))
    for (size, adv, height, ascent, name) in fonts:
        print("  %2d px: cell %d x %d" % (size, adv, height))


if __name__ == "__main__":
    main()
