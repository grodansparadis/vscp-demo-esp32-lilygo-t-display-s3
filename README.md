# vscp-demo-esp32-lilygo-t-display-s3

A [VSCP](https://www.vscp.org) display on a
[LilyGO T-Display S3](https://github.com/Xinyuan-LilyGO/T-Display-S3): an
ESP32-S3 with a 1.9" colour TFT that shows what happens in your VSCP system,
with the data always coming as VSCP events.

**Documentation: <https://grodansparadis.github.io/vscp-demo-esp32-lilygo-t-display-s3/>**

![The display page of the web interface](docs/images/web-display.png)

- **The TFT as a character display**: a grid of 8–40 columns and 1–8 rows
  (20x6 at first), each character in the largest font that fits, in
  colour. Themes *dark* (coloured text) and *LCD* (coloured background).
- **Templates** with mustache markers: `{{temp}}{{temp.unit}}`,
  `{{time|%H:%M}}`, `{{door}}`, `{{event.zone}}`, `{{battery}}` … filled
  from measurements and any part of any event.
- **Rolling text**, big digits, user glyphs, images and animations, a
  colour per screen and per row.
- **Graphics** under the text: bars and gauges for a value, charts of a
  value's history, boxes and frames.
- **Alarms** that blink the display, started and cleared by events.
- **Two buttons**: next and previous screen, acknowledge alarms; they send
  VSCP button events.
- **VSCP node** with a GUID from the MAC address, registers, decision matrix
  and [MDF](mdf/tds3_0.json).
- **Transports**: VSCP tcp/ip link server and client, UDP, multicast, MQTT,
  websockets ws1/ws2, over WiFi.
- **Web interface** with a live view of the display and a **template
  editor** with preview, also usable as a file
  ([tools/template-editor.html](tools/template-editor.html)).
- **Wi-Fi setup** with the *ESP BLE Prov* app: the QR code is on the display.
- **A 3D printed box** for the wall or the desk, slim or with a LiPo cell
  ([docs](https://grodansparadis.github.io/vscp-demo-esp32-lilygo-t-display-s3/#/box)).

It is the same program as
[vscp-demo-esp32-lcd](https://github.com/grodansparadis/vscp-demo-esp32-lcd)
(character LCDs), so a layout made for one works on the other.

## Repository

| Folder | Content |
| ------ | ------- |
| `firmware` | ESP-IDF 6 project (`idf.py set-target esp32s3 build flash monitor`). New to ESP-IDF? Read the [code tour](https://grodansparadis.github.io/vscp-demo-esp32-lilygo-t-display-s3/#/code-tour) |
| `docs` | [Documentation](https://grodansparadis.github.io/vscp-demo-esp32-lilygo-t-display-s3) (docsify) |
| `hardware/box` | The box (FreeCAD script, STEP and STL) |
| `mdf` | Module description file |
| `tools` | Template editor, the font and unit table generators |

## Quick start

```bash
cd firmware
idf.py set-target esp32s3
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
```

Scan the QR code on the display with the *ESP BLE Prov* app to give the
node your Wi-Fi, open the node's address in a browser (`vscp` / `secret`)
and set the grid under **Configuration → Display hardware**. See
[Getting started](docs/getting-started.md).

## License

MIT, see [LICENSE](LICENSE). The documentation is CC BY 4.0. The fonts in
`firmware/main/font_data.c` are made from DejaVu Sans Mono Bold (Bitstream
Vera licence, DejaVu changes public domain).

## Manual as PDF

The whole manual is available as a PDF:
[vscp-demo-esp32-lilygo-t-display-s3.pdf](https://github.com/grodansparadis/vscp-demo-esp32-lilygo-t-display-s3/releases/download/docs-latest/vscp-demo-esp32-lilygo-t-display-s3.pdf) (latest, made from the docs on main).
Every release includes the PDF manual of its own version, made by the
**PDF manual** workflow; see [docs/tools/README.md](docs/tools/README.md).
