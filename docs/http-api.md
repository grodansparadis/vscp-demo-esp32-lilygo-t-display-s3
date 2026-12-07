# HTTP API

The display has a small JSON API, used by its own pages and the editor, and
usable from scripts. All requests need basic authentication with the web
interface user. `POST` requests must have `Content-Type: application/json`
(so another web site can't make your browser change the display). The API
answers CORS requests, so pages from other places (like the editor as a
file) can use it.

| Request | Does |
| ------- | ---- |
| `GET /api/display/state` | What the display shows now |
| `GET /api/display/layout` | The layout |
| `GET /api/display/default` | The built in layout |
| `GET /api/display/hw` | The hardware settings |
| `POST /api/display/layout` | Check, save and use a new layout |
| `POST /api/display/reset` | Go back to the built in layout |
| `POST /api/display/hw` | Save and use new hardware settings |
| `POST /api/display/cmd` | A command, see below |

`POST` requests answer `{"ok":true}` or `{"ok":false,"error":"…"}`.

## State

```json
{
  "cols": 16, "rows": 2, "charset": "TFT", "theme": "dark", "dots": true,
  "font": {"size": 33, "adv": 20, "height": 39, "ascent": 31},
  "ip": "192.168.1.42", "name": "Kitchen",
  "lines": ["    ALARM     ", " Zone 3/4 16:31 "],
  "glyphs": [[4, 14, 14, 14, 31, 0, 4, 0]],
  "rowColors": [null, "#40c0ff"],
  "shapes": [{"type": "bar", "x": 0, "y": 1, "w": 12, "h": 1, "color": "#ffb030", "fill": false, "up": false, "value": 0.54}],
  "on": true, "backlight": false, "color": "#ff0000",
  "mode": "alarm", "screen": 1, "screenName": "Date",
  "transition": {"type": "slide", "dir": 1, "ms": 400, "seq": 12},
  "screens": ["Clock", "Date", "Climate", "Door", "Node"],
  "alarm": "Alarm", "alarms": [{"name": "Alarm", "active": true, "count": 1}],
  "rotate": true, "lcd": "OK, 16x2, cell 20x85, font 33 px", "dropped": 0,
  "vars": [{"name": "temp", "value": "21.5", "unit": "°C", "valid": true, "count": 3, "age": 12}]
}
```

`lines` is the text as the display shows it; user glyph *n* is the
character U+E000 + *n*, and `glyphs` has its eight pixel rows (5 bits
each). `mode` is `screen`, `alarm`, `message` or `status` (start up and WiFi setup).
`backlight` follows the blinking. `rowColors` has the text colour of each
row (`null`: the screen's) and `shapes` the widgets as drawn: `type`, the
cells `x`, `y`, `w`, `h`, `color`, and for a bar or gauge its `value` (0–1,
absent without a value), for a chart its `span` and `points` (0–1 from the
bottom, `null` for no value), for a rect `fill` and `radius`. `font` is the font the TFT uses: its em
size, the size of its cell and the baseline, so a page can draw the same.
`transition` is the last [screen transition](templates.md#transitions) the
display played (absent before the first): its `type` (`random` already
chosen), `dir` (1 next, -1 previous), `ms`, and `seq`, which counts them,
so a page can see that a new one started.

## Commands

```bash
curl -u vscp:secret -H 'Content-Type: application/json' \
     -d '{"cmd":"message","text":"Dinner is ready\nCome down!","time":30}' \
     http://192.168.1.42/api/display/cmd
```

| `cmd` | `arg` | Does |
| ----- | ----- | ---- |
| `next`, `prev` | | Next or previous screen |
| `goto` | screen (0 = first) | Show a screen |
| `on`, `backlight` | 0 off, 1 on, 2 toggle | Display or backlight |
| `rotate` | 0 stop, 1 run, 2 toggle | Screen rotation |
| `alarm` | alarm (0 = first) | Start an alarm (test) |
| `ack` | | Acknowledge all alarms |
| `message` | | Show `text` (`\n` for a new row) for `time` seconds |
| `clear` | | Remove the message |

## Hardware settings

```json
{
  "cols": 20, "rows": 6, "theme": "dark", "flip": false, "dots": true, "maxFont": 0,
  "charset": "TFT", "timezone": "CET-1CEST,M3.5.0,M10.5.0/3",
  "status": "OK, 20x6, cell 16x28, font 20 px"
}
```

`cols` 8–40, `rows` 1–8. `theme`: `dark` or `lcd`. `flip`: turned 180°
(USB on the right). `dots`: user glyphs as separate dots. `maxFont`: the
largest font size in pixels, 0 for as large as fits. `charset` is always
`TFT`; `status` is only in the answer.

[filename](./bottom-copyright.md ':include')
