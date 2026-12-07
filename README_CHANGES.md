# Changes in vscp-demo-esp32-lilygo-t-display-s3

Every change that goes into a release is listed here, newest release first.
Add each change under **Unreleased** when it is made.

## v0.0.4 - 2026-12-07

- Screen transitions: a new screen comes in with an animation (`slide`,
  `slide-up`, `cover`, `fade`, `wipe`, `iris`, `blinds`, `dissolve` or
  `random`), set for all screens (`settings.transition`,
  `settings.transitionTime`) or per screen (`transition`). The next screen
  comes from the right, the previous one from the left. Drawn at 85-135
  frames a second from a copy of the screen in PSRAM. The built in layout
  shows several of them.
- The web display page and the template editor's preview play the same
  transitions; the editor can set them and has a **Cycle** preview. The
  state API has the last `transition`.

## v0.0.3 - 2026-12-07

- The System screen of the built in layout charts the Wi-Fi signal
  instead of the free memory (which hardly changes).

## v0.0.2 - 2026-12-07

- Graphics: screens can have up to six widgets under the text: a bar or a
  270° gauge for a variable (colour levels by value), a chart of a
  variable's history (one point a period, kept whatever screen is shown),
  and boxes (filled with round corners, or frames). Drawn anti-aliased by
  the TFT driver; text over them is blended onto them.
- A text colour per row (`"color"` in a line).
- The built in layout uses them: the climate screen has a temperature bar
  and chart and a humidity gauge.
- A widget can also show the node's own Wi-Fi signal, battery voltage or
  free memory (`"var": "rssi"`, `"battery"`, `"heap"`). The built in layout
  has a new System screen with them, so a new board shows the graphics
  before any events arrive.
- The web display page, the state API (`rowColors`, `shapes`) and the
  template editor (widgets, row colours, preview) follow.

## v0.0.1 - 2026-12-06

- First version, made from
  [vscp-demo-esp32-lcd](https://github.com/grodansparadis/vscp-demo-esp32-lcd)
  0.0.2 (without CAN4VSCP and the LCD board) for the LilyGO T-Display S3:
  - The 170 x 320 TFT (ST7789, i80 bus) as a character display: a grid of
    8–40 columns and 1–8 rows, anti-aliased fonts in 12 sizes
    (`tools/gen_font.py`), the screen colour as text or background colour
    (themes *dark* and *LCD*), brightness by PWM. Only the rows that change
    are drawn.
  - Character set `TFT`: ASCII, Latin-1 and 33 symbols.
  - The Wi-Fi setup QR code on the display.
  - The two buttons: KEY (next screen, acknowledge) and BOOT (previous).
  - `{{battery}}`: the battery voltage.
  - Web pages and template editor draw the display as the TFT does.
  - ESP32-S3: 16 MB flash, PSRAM, the console on the chip's USB.
  - A 3D printed box (`hardware/box`), slim or with a LiPo cell, and a
    desk stand.
