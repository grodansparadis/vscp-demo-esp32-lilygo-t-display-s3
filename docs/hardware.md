# Hardware

The firmware runs on the **LilyGO T-Display S3**, a ready board with
everything on it: no soldering and no wiring.

| | |
| - | - |
| Chip | ESP32-S3R8: two cores at 240 MHz, Wi-Fi, Bluetooth LE, 8 MB PSRAM |
| Flash | 16 MB |
| Display | 1.9" IPS TFT, 170 x 320 pixels, ST7789 controller on an 8-bit parallel bus |
| Buttons | Two beside the USB connector (BOOT and KEY), reset on the side |
| USB | USB-C, the ESP32-S3's own USB: flashing and the log, no driver needed |
| Battery | Connector for a single cell LiPo (JST 1.25 mm), charged from USB |
| Size | 62 x 26 x 10 mm |

Buy the version **without** touch (the touch version also works, the touch
is not used) and **without** soldered pin headers if you want it in the
[box](box.md).

?> LilyGO's page for the board, with the schematic and 3D models:
<https://github.com/Xinyuan-LilyGO/T-Display-S3>.

## The display

The TFT is used as a character display: its 320 x 170 pixels (landscape)
are divided in a grid of cells, and each cell shows one character, like a
character LCD. Set the grid under **Configuration → Display hardware** in the web
interface:

| Setting | Default | |
| ------- | ------- | - |
| Size | 20x6 | 8–40 columns, 1–8 rows |
| Largest font | as large as fits | Smaller text, with room around it |
| Theme | Dark | *Dark*: the text in the colour on black. *LCD*: dark text on the colour, like a backlit LCD |
| Glyphs and big digits as dots | on | The user glyphs (5 x 8) as separate dots, or solid |
| Turned | off | Turned 180°: the USB connector on the right instead of the left |

Each character is drawn with an anti-aliased font (DejaVu Sans Mono Bold) in
the largest of twelve sizes, 11–64 pixels, that fits the cell:

| Grid | Cell (pixels) | Font |
| ---- | ------------- | ---- |
| 10x3 | 32 x 56 | 46 px |
| 16x2 | 20 x 85 | 33 px |
| 16x4 | 20 x 42 | 33 px |
| 20x4 | 16 x 42 | 24 px |
| 20x6 | 16 x 28 | 20 px |
| 26x7 | 12 x 24 | 20 px |
| 32x8 | 10 x 21 | 17 px |
| 40x8 | 8 x 21 | 13 px |

The **colour** of a screen or an alarm ("backlight colour" in the layout,
registers 7–9) colours the text (or the background in the *LCD* theme). The
**brightness** (register 6) dims the display's backlight. The **contrast**
register has no use on a TFT.

The characters a template can use are ASCII, Latin-1 (`å ä ö ü é ñ ß ° µ ±
² ½ …`) and some symbols: `€ ‰ • … ← ↑ → ↓ ↔ ↕ ≤ ≥ ≠ ≈ ∞ √ Ω π Δ ∑ ™ ▲ ▼
◀ ▶ █ ░ ▒ ▓ ● ○ ★ ♥`. Others are drawn with a glyph of the layout if it has
one, else as `?`. See [Characters](templates.md#characters).

## Buttons

| Button | GPIO | Click | Double click |
| ------ | ---- | ----- | ------------ |
| KEY | 14 | Acknowledges the alarms, or removes a message, or shows the next screen | The previous screen |
| BOOT | 0 | As a double click of KEY: the previous screen (an alarm or message first) | |

Each click sends a CLASS1.INFORMATION *Button* event (if register 3 bit 3
is set), so the buttons can control other things too. Held while the board
is reset, BOOT starts the ESP32-S3's boot loader (only needed if a program
on the board stops USB from working).

## Battery

A single cell LiPo (3.7 V) on the battery connector powers the board
without USB; USB charges it. LilyGO advises a cell of about 50 x 18 x 7 mm,
which fits the [box with a battery](box.md).

The voltage is shown by the marker `{{battery}}` (volts, `{{battery|%.1f}}`
for one decimal). As a guide: 4.2 V full, 3.7 V half, 3.3 V empty. Without
a battery the marker shows the charger's voltage (about 4.2–5 V) while USB
is in.

!> The display takes most of the current. On a battery, turn the brightness
down (register 6) or the display off at night with the decision matrix.

## Pins

All on the board; for reference:

| GPIO | Use |
| ---- | --- |
| 39, 40, 41, 42, 45, 46, 47, 48 | Display data D0–D7 |
| 8 | Display WR |
| 9 | Display RD (held high) |
| 7 | Display DC |
| 6 | Display CS |
| 5 | Display reset |
| 38 | Display backlight (PWM) |
| 15 | Power of the display and the battery measurement (held high) |
| 4 | Battery voltage (through a 1:2 divider) |
| 0 | BOOT button |
| 14 | KEY button |
| 1, 2, 3, 10–13, 16–18, 21, 43, 44 | Free, on the pin headers |

[filename](./bottom-copyright.md ':include')
