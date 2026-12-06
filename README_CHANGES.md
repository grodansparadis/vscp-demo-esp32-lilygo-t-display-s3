# Changes in vscp-demo-esp32-lilygo-t-display-s3

Every change that goes into a release is listed here, newest release first.
Add each change under **Unreleased** when it is made.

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
