# Templates

Everything the display shows is described by one JSON document, the
**layout**. It has five parts:

| Part | What it is |
| ---- | ---------- |
| `settings` | Scroll speed, message time, the text for "no value", the screen transition |
| `vars` | [Variables](#variables): values taken from events |
| `glyphs`, `images` | [Glyphs and images](#glyphs-and-images): your own 5x8 pixel characters, pictures and animations |
| `screens` | [Screens](#screens): what is shown, in turn |
| `alarms` | [Alarms](#alarms): screens that take over when an event arrives |

Make and change the layout in the [template editor](editor.md). It checks
the layout, shows a live preview and saves it on the node. The layout is
kept in the node's flash (`/storage/layout.json`) and survives restarts and
firmware upgrades. **Built in layout** in the editor, or `POST
/api/display/reset`, goes back to the layout the firmware comes with.

A small example:

```json
{
  "vars": [
    { "name": "temp", "class": 10, "type": 6, "format": "%.1f", "stale": 900 }
  ],
  "screens": [
    { "name": "Clock", "duration": 6, "font": "big",
      "lines": [ { "text": "{{time|%H:%M}}", "align": "center" } ] },
    { "name": "Outside", "duration": 5, "requireData": true,
      "lines": [ "Outside", { "text": "{{temp}}{{temp.unit}}", "align": "right" } ] }
  ],
  "alarms": [
    { "name": "Alarm", "class": 1, "type": 2, "clearClass": 1, "clearType": 13,
      "color": "#ff0000", "blink": 500,
      "lines": [ { "text": "ALARM", "align": "center" },
                 { "text": "Zone {{event.zone}} {{event.time|%H:%M}}", "align": "center" } ] }
  ]
}
```

On a 16x2 grid this shows a big clock for 6 s, then

```
Outside
          21.5°C
```

for 5 s (only once a temperature has arrived), and so on. A CLASS1.ALARM
*Alarm occurred* event replaces the screens with the alarm screen and blinks
the display (in red) until *Alarm reset* arrives.

## Markers

A row of a screen is a template: text with **markers** in double braces.

```
{{name}}            the value
{{name|format}}     the value with a format
{{name.field}}      another part of it
```

### Formats

Numbers use a printf format with **one** conversion: `d i u x X o e E f F g
G`, with flags `- + space 0 #`, a width and a precision, and any text
around it. Texts use `%s`. Times use [strftime](#time-formats).

| Marker | Shows |
| ------ | ----- |
| `{{temp}}` | `21.5` (the variable's own format, default `%.1f` for measurements, `%d` for integers) |
| `{{temp\|%.2f}}` | `21.50` |
| `{{temp\|%5.1f}}` | ` 21.5` (width 5) |
| `{{temp\|T=%.0f%%}}` | `T=22%` (`%%` is a %) |
| `{{count\|%04d}}` | `0042` |
| `{{level\|%x}}` | `ff` |
| `{{name\|%-10s}}` | the name, padded to 10 characters |

A format the node can't use safely (two conversions, `%n`, `%s` for a
number …) is ignored, and the default is used.

### Variable markers

| Marker | Shows |
| ------ | ----- |
| `{{v}}`, `{{v.value}}` | The value. For a [map](#value-to-text) the text. The stale text when there is no value or it is too old |
| `{{v.unit}}` | The unit: the variable's `unit`, or the unit symbol of the measurement (`°C`, `%`, `Pa`, `W`, `kWh` …) |
| `{{v.raw}}` | The value without format or map |
| `{{v.min}}`, `{{v.max}}` | Lowest and highest value since the start (or the layout was saved) |
| `{{v.count}}` | Number of matching events |
| `{{v.age}}` | Seconds since the last event |
| `{{v.text}}` | The text of a text value or a CLASS2.MEASUREMENT_STR event |
| `{{v.valid}}` | `1` if there is a fresh value, else `0` |
| `{{v.name}}` | The variable's name |
| `{{v.class}}`, `{{v.type}}`, `{{v.index}}`, `{{v.zone}}`, `{{v.subzone}}` | From the last event |
| `{{v.guid}}`, `{{v.nickname}}` | The sender of the last event, and the last byte of its GUID |
| `{{v.data[3]}}`, `{{v.size}}` | Data byte 3 of the last event, the number of data bytes |
| `{{v.time}}`, `{{v.time\|%H:%M}}` | When the last event came |

### Built in markers

| Marker | Shows |
| ------ | ----- |
| `{{time}}`, `{{time\|%H:%M}}` | Local time, default `%H:%M:%S`. `--:--` until the clock is set (SNTP) |
| `{{date}}`, `{{date\|%a %d %b}}` | Date, default `%Y-%m-%d` |
| `{{datetime}}` | `%Y-%m-%d %H:%M` |
| `{{ip}}` | The node's IP address |
| `{{name}}` | The node name (Configuration → Module) |
| `{{guid}}` | The node's GUID |
| `{{ssid}}`, `{{rssi}}` | WiFi network and signal (dBm) |
| `{{uptime}}` | Time since start: `1d 02:03`, or seconds with a format |
| `{{heap}}` | Free memory, kB |
| `{{battery}}` | Battery voltage, `4.12` (see [Battery](hardware.md#battery)) |
| `{{version}}` | Firmware version |
| `{{zone}}`, `{{subzone}}` | The node's zone and subzone registers |
| `{{screen}}`, `{{screens}}`, `{{screen.name}}` | Number (1 = first) and name of the screen shown, number of screens |
| `{{alarms}}` | Number of active alarms |
| `{{param.3}}` | Display parameter 3 (0–15), set with CLASS1.DISPLAY *Set display buffer parameter* |
| `{{img:heart}}` | An image or glyph in the text (`glyph:` and `icon:` work too) |

In [alarms](#alarms) there are also:

| Marker | Shows |
| ------ | ----- |
| `{{event.class}}`, `{{event.type}}`, `{{event.index}}`, `{{event.zone}}`, `{{event.subzone}}` | Of the event that started the alarm |
| `{{event.data[0]}}`, `{{event.size}}`, `{{event.guid}}`, `{{event.nickname}}` | Its data and sender |
| `{{event.value}}`, `{{event.unit}}` | Its measurement value and unit (when it is a measurement) |
| `{{event.time\|%H:%M}}` | When it came |
| `{{alarm.name}}`, `{{alarm.count}}` | The alarm's name, and how many times it has started |

### Time formats

`%H` hour 00–23, `%I` 01–12, `%M` minute, `%S` second, `%p` AM/PM, `%Y`
year, `%y` two digits, `%m` month, `%d` day, `%e` day without zero, `%a`
`Mon`, `%A` `Monday`, `%b` `Jan`, `%B` `January`, `%j` day of the year, `%F`
`2026-12-05`, `%T` `09:07:03`, `%R` `09:07`. The time zone is set under
**Configuration → Display hardware** (POSIX TZ, for example
`CET-1CEST,M3.5.0,M10.5.0/3`).

## Variables

A variable listens for events and keeps a value from the last one that
matches.

```json
{ "name": "temp", "class": 10, "type": 6, "index": 0, "zone": 1, "subzone": 2,
  "guid": "FF:FF:FF:FF:FF:FF:FF:FE:00:00:00:00:00:00:00:17",
  "value": "measurement", "format": "%.1f", "unit": "", "stale": 900, "staleText": "--" }
```

### Which events

All filter fields are optional; a missing field matches anything.

| Key | Matches |
| --- | ------- |
| `class` | The VSCP class (Level I classes also when they come as Level II, class + 512) |
| `type` | The VSCP type |
| `index` | The sensor index of a measurement, or data byte 0 of other events |
| `zone`, `subzone` | Of the event: data bytes 1 and 2 of most CLASS1 events, the zone fields of MEASUREZONE and CLASS2.MEASUREMENT_STR/FLOAT |
| `guid` | The sender's GUID, 16 bytes `XX:XX:…` |

For CLASS1.MEASUREMENT the index is the sensor index (bits 0–2 of data
byte 0) and the unit is bits 3–4.

### Which value

`value` says what to take from the event. `offset` is the first data byte
(0 = the first), multi-byte numbers are MSB first.

| `value` | Takes |
| ------- | ----- |
| `auto` (default) | The measurement value for measurement classes, else the byte at `offset` |
| `measurement` | The value of a measurement event in any coding: CLASS1.MEASUREMENT (10), DATA (15), MEASUREMENT64 (60), MEASUREZONE (65), MEASUREMENT32 (70), SETVALUEZONE (85), CLASS2.MEASUREMENT_STR (1040), CLASS2.MEASUREMENT_FLOAT (1060). The unit comes along |
| `uint8`, `int8`, `uint16`, `int16`, `uint32`, `int32` | An integer at `offset` |
| `float`, `double` | An IEEE 754 number at `offset` |
| `text` | The bytes from `offset` as text (Latin-1) |
| `bit` | Bit `bit` (0–7) of the byte at `offset`: 0 or 1 |
| `type` | The event type: for example CLASS1.INFORMATION *Opened* (7) / *Closed* (8) |
| `count` | The number of matching events |

The value shown is `value × scale + add` (`scale` 1 and `add` 0 if not
given), except for `count`.

### Value to text

`map` turns values into texts:

```json
{ "name": "door", "class": 20, "zone": 1, "value": "type",
  "map": [[7, "Open"], [8, "Closed"], [3, "Open"], [4, "Closed"]] }
```

`{{door}}` then shows `Open` or `Closed`. A value that is not in the map is
shown as a number.

### Old values

`stale` is the number of seconds a value is good for. After that, and before
the first event, `{{v}}` shows `staleText` (or the layout's
`settings.staleText`, default `--`) and `{{v.valid}}` is 0. Without
`stale` a value never gets old.

### Examples

| Show | Variable |
| ---- | -------- |
| Temperature from any sensor | `{"name":"t","class":10,"type":6}` |
| Temperature from sensor 2 of one node | `{"name":"t2","class":10,"type":6,"index":2,"guid":"…"}` |
| Humidity, no decimals | `{"name":"rh","class":10,"type":35,"format":"%.0f"}` |
| Power from CLASS2.MEASUREMENT_STR, zone 1 | `{"name":"p","class":1040,"type":14,"zone":1}` |
| A 16-bit counter in data bytes 3–4 | `{"name":"cnt","class":20,"type":24,"value":"uint16","offset":3}` |
| A tank level byte in %, 0–200 → 0–100 | `{"name":"lvl","class":15,"value":"uint8","offset":1,"scale":0.5}` |
| Last button pressed in zone 3 | `{"name":"btn","class":20,"type":1,"zone":3,"value":"uint8","offset":4}` |
| Number of alarms seen | `{"name":"n","class":1,"type":2,"value":"count"}` |

## Screens

```json
{ "name": "Climate", "enabled": true, "duration": 5, "font": "normal",
  "requireData": true, "color": "#40a0ff",
  "lines": [ "{{img:thermo}} {{temp}}{{temp.unit}}",
             { "text": "Humidity {{hum}}%", "align": "right", "scroll": "auto" } ],
  "images": [ { "name": "heart", "x": 15, "y": 1 } ] }
```

| Key | Meaning |
| --- | ------- |
| `name` | Shown in the web interface and with `{{screen.name}}` |
| `enabled` | `false` skips the screen |
| `duration` | Seconds before the next screen (default 5) |
| `font` | `big`: the first line is drawn with digits two rows high (`0–9 : . - ` and space). The other lines go below it |
| `requireData` | Skip the screen while a variable it uses has no fresh value |
| `color` | Colour while the screen is shown, `#rrggbb`: the text (theme *dark*) or the background (theme *LCD*) |
| `lines` | Up to 8 rows: a text, or `{ "text", "align": "left"\|"center"\|"right", "scroll": "auto"\|"always"\|"off", "color": "#rrggbb" }`. `color` is the colour of the row's text (else the screen's) |
| `images` | Up to 4 images placed on cells (`x` column, `y` row, from 0) |
| `widgets` | Up to 6 [widgets](#widgets): bars, gauges, charts and boxes |
| `transition` | How the screen comes in, see [Transitions](#transitions) (else the one in `settings`) |

Screens change by themselves (rotation), with the button, from the
[decision matrix](vscp-node.md#decision-matrix), from register 4 and from
the web interface. Rotation is turned off with bit 6 of the control
register.

### Rolling text

A row longer than the display **rolls** to the left (`scroll: auto`, the
default). `always` rolls also a short text; `off` cuts it. The settings
`scrollSpeed` (ms per step, default 300), `scrollDelay` (ms before the text
starts to move, 1500) and `scrollGap` (spaces between the end and the
start, 4) are in `settings`.

### Transitions

A new screen comes in with an animation instead of at once. Set it for all
screens with `settings.transition`, and for one screen with its own
`transition`:

| `transition` | The new screen … |
| ------------ | ---------------- |
| `slide` | pushes the old one out to the side (the default) |
| `slide-up` | pushes the old one out at the top (or the bottom) |
| `cover` | slides in over the old one, which darkens |
| `fade` | fades in, the old one out |
| `wipe` | is uncovered by a soft edge that sweeps across |
| `iris` | opens in a circle from the middle |
| `blinds` | opens in ten horizontal blinds, one after the other |
| `dissolve` | comes in square by square, in a random order |
| `random` | one of the above, a new one each time |
| `none` | is there at once |

`settings.transitionTime` is how long it takes: 50–3000 ms, default 400.
The direction follows the change: the **next** screen (rotation, KEY) comes
from the right (or the bottom), the **previous** one (double click, BOOT)
from the left (or the top). Alarms and messages come at once.

The animations are drawn at 85–135 frames a second, in a copy of the screen
in the board's PSRAM. The web display page and the editor's preview play the
same animation.

## Widgets

Widgets are graphics under the text of a screen: a **bar** or a **gauge**
that shows a variable's value, a **chart** of its history, or a **box**.
Each takes an area of cells, so it moves with the grid when you change the
display's size. Text written over a widget stands on it, so a value can be
in a gauge or a label on a box.

![Bar, chart and gauge](images/web-display.png ':size=480')

```json
"widgets": [
  { "type": "bar", "var": "temp", "x": 0, "y": 1, "w": 12, "h": 1, "min": 0, "max": 40,
    "levels": [ { "from": -100, "color": "#40a0ff" }, { "from": 15, "color": "#ffb030" },
                { "from": 26, "color": "#ff4830" } ] },
  { "type": "chart", "var": "temp", "x": 0, "y": 2, "w": 13, "h": 4, "period": 60, "points": 60, "fill": true },
  { "type": "gauge", "var": "hum", "x": 13, "y": 0, "w": 7, "h": 4, "color": "#40c0ff" }
]
```

| Key | Widgets | |
| --- | ------- | - |
| `type` | | `bar`, `gauge`, `chart` or `rect` |
| `x`, `y`, `w`, `h` | all | The area: top left cell (from 0) and the size in cells |
| `var` | bar, gauge, chart | The [variable](#variables) it shows, or a value of the node itself: `rssi` (Wi-Fi signal, dBm), `battery` (volts) or `heap` (free memory, kB) |
| `color` | all | `#rrggbb`. Default: the screen's text colour |
| `min`, `max` | bar, gauge, chart | The range. Bar and gauge: 0–100 by default. Chart: from the values shown, if not given |
| `levels` | bar, gauge | `[{ "from": 25, "color": "#ff4040" }, …]`: from this value up, this colour (up to 4, the last that matches is used) |
| `dir` | bar | `right` (default) or `up` |
| `period`, `points` | chart | One point every `period` seconds (default 60), `points` over the width (2–128, default 60) |
| `fill` | chart, rect | Chart: the area under the line is coloured. Rect: filled (default) or a frame |
| `radius` | rect | Corner radius in pixels (default 4) |

- A **bar** has a dim track and a coloured part for the value. A **gauge**
  is a 270° arc, open at the bottom; put the value as text in the middle.
- Without a fresh value (see [Old values](#old-values)) a bar or gauge shows
  only its track.
- A **chart** keeps its points whatever screen is shown: with the default
  60 points of 60 s it shows the last hour, the newest value at the right.
  It starts with the first value of its variable, and a period without a
  value leaves a gap. The history is kept when you save a layout that has
  the same chart (same screen name, variable, period and points), and lost
  when the node restarts.
- A **rect** is a box behind text (a filled panel with round corners) or a
  frame around it (`"fill": false`).
- Widgets are drawn in their order, the text over them.

## Glyphs and images

The display has room for **eight** characters of your own (5x8 dots each,
drawn over the whole cell, so the dots of glyphs side by side meet, as in
images and big digits). As on a character LCD, they are used for:

- the [big font](#screens) (four glyphs),
- your glyphs and images.

They are given out per screen, as needed. If a screen needs more than eight
different ones, the extra show as `?`; the editor warns about this.

```json
"glyphs": [
  { "name": "bell",
    "bits": ["..#..", ".###.", ".###.", ".###.", "#####", ".....", "..#..", "....."] }
],
"images": [
  { "name": "heart", "w": 1, "h": 1, "interval": 600,
    "frames": [
      [".....", ".#.#.", "#####", "#####", ".###.", "..#..", ".....", "....."],
      [".....", ".....", ".#.#.", ".###.", "..#..", ".....", ".....", "....."] ] }
]
```

- A **glyph** is one cell. `char` (optional) makes it replace a character
  everywhere, for example a nicer `°`.
- An **image** is `w` × `h` cells (at most 8 cells), with `bits` or
  `frames`: each frame has `h × 8` rows of `w × 5` pixels, `#` (or `1`, `X`)
  for on. With more than one frame the image is animated, one frame every
  `interval` ms.
- Use them in a row with `{{img:name}}` (one row high), or place them on
  cells with the screen's `images`.

## Alarms

An alarm is a screen that takes over when an event arrives.

```json
{ "name": "Freezer", "class": 1, "type": 2, "zone": 4,
  "clearClass": 1, "clearType": 13,
  "color": "#ff0000", "blink": 500, "blinkMode": "backlight", "timeout": 600,
  "lines": [ { "text": "{{img:bell}} FREEZER {{img:bell}}", "align": "center" },
             { "text": "Alarm {{event.data[0]}} at {{event.time|%H:%M}}", "align": "center" } ] }
```

| Key | Meaning |
| --- | ------- |
| `class`, `type`, `index`, `zone`, `subzone`, `guid` | The event that starts it ([same filter](#which-events) as variables) |
| `clearClass`, `clearType` | An event that ends it. It must also match the alarm's `zone`, `subzone` and `guid` (when they are set) |
| `timeout` | Seconds before it ends by itself (0 = never) |
| `blink` | Blink period in ms (0 = no blinking) |
| `blinkMode` | `backlight` (default: the whole display), `display` (the text), `both`, `none` |
| `color` | Colour of the alarm screen |
| `lines` | As for a screen, with the `{{event.…}}` and `{{alarm.…}}` markers |

An alarm also ends when the button is clicked, when the alarms register
(11) is written, with the decision matrix action *Acknowledge alarms*, and
from the web interface. When more than one alarm is active, the first one
in the list is shown.

An alarm starts on every event that matches. To alarm on a value (a
freezer that gets too warm), let the sensor or the
[VSCP daemon](https://github.com/grodansparadis/vscp) send CLASS1.ALARM when
the limit is passed. Alarms are not shown when bit 5 of the control register is off.

## Messages

Text sent with CLASS1.DISPLAY (*Show text*, *Write display* …) or from the
web interface is shown over the screens for `settings.messageTime` seconds
(default 10, 0 = until it is removed). A new row starts at `\n`; a text
without one that fits on the display is wrapped over the rows, a longer row
rolls. See
[Events the node understands](vscp-node.md#events-the-node-understands).

## Settings

```json
"settings": { "scrollSpeed": 300, "scrollDelay": 1500, "scrollGap": 4,
              "messageTime": 10, "staleText": "--",
              "transition": "slide", "transitionTime": 400 }
```

See [Rolling text](#rolling-text), [Messages](#messages),
[Old values](#old-values) and [Transitions](#transitions).

## Names

Variable, glyph and image names: 1–15 letters, digits, `_` and `-`. A
variable can't have the name of a built in marker (`time`, `ip`, `name`,
`event` …). Screen and alarm names can be any text up to 15 bytes.

## Characters

Texts are UTF-8. The display's fonts have:

| Characters | |
| ---------- | - |
| ASCII | `A–Z a–z 0–9` and `! " # $ % & ' ( ) * + , - . / : ; < = > ? @ [ \ ] ^ _ { \| } ~` and the back quote |
| Latin-1 | `¡ ¢ £ ¤ ¥ ¦ § ¨ © ª « ¬ ® ¯ ° ± ² ³ ´ µ ¶ · ¸ ¹ º » ¼ ½ ¾ ¿`, `À–ÿ` (`å ä ö é ñ ß æ ø …`) |
| Symbols | `€ ‰ • … ← ↑ → ↓ ↔ ↕ ≤ ≥ ≠ ≈ ∞ √ Ω π Δ ∑ ™ ▲ ▼ ◀ ▶ █ ░ ▒ ▓ ● ○ ★ ♥` |

A character that is not there is drawn with a [glyph](#glyphs-and-images)
of the layout that replaces it (`"char"`), otherwise as `?`. The ohm sign
(U+2126) is shown as Ω.

!> The layouts of the [VSCP LCD display](https://grodansparadis.github.io/vscp-demo-esp32-lcd/)
work here unchanged; characters that the LCD drew with built in glyphs
(`å ä ö é €` …) are in the fonts here, so they use no glyph.

[filename](./bottom-copyright.md ':include')
