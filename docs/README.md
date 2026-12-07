# VSCP LilyGO T-Display S3 demo

**vscp-demo-esp32-lilygo-t-display-s3** turns a
[LilyGO T-Display S3](https://github.com/Xinyuan-LilyGO/T-Display-S3), an
ESP32-S3 board with a 1.9" colour display, into a VSCP display. Other
devices send VSCP events (a temperature, a door that opens, an alarm) and
the display shows them, the way you describe in a template.

The data always comes over VSCP. The display does a lot with it: screens
that change by themselves, rolling text, a clock with big digits, small
pictures and animations, colours per screen, and an alarm screen that
blinks. It is the same program as the
[VSCP LCD display](https://grodansparadis.github.io/vscp-demo-esp32-lcd/)
for character LCDs, so a layout made for one works on the other.

![The display page of the web interface](images/web-display.png)

## What it does

- **A character display in colour**: the 320 x 170 pixel TFT is divided in
  a grid of 8–40 columns and 1–8 rows (20x6 at first). Each cell shows a
  character in the largest font that fits, so 16x2 gives very big text and
  40x8 a lot of it. See [Hardware](hardware.md).
- **Templates**: each screen has up to eight rows of text with
  [mustache markers](templates.md#markers): `{{temp}}{{temp.unit}}`,
  `{{time|%H:%M}}`, `{{door}}`, `{{ip}}`, `{{battery}}` … Markers are
  filled from the events that arrive.
- **Variables** take their value from matching events: any measurement (with
  its unit), or any part of any event: a data byte, a 16-bit number, a bit,
  the event type mapped to a text ("Open"/"Closed").
- **Rolling text** for rows longer than the display, **big digits** two
  rows high, **user glyphs** (your own 5x8 pictures), **images** of up to
  eight cells and **animations**.
- **Graphics**: [bars, gauges, charts](templates.md#widgets) of a
  variable's history, and boxes, under the text; a colour per row.
- **Colours**: each screen, row and alarm has its colour (the text, or the
  background in the *LCD* theme); brightness by PWM.
- **Alarms**: an event (for example CLASS1.ALARM *Alarm occurred*) starts an
  alarm screen with the event's details; the display blinks until a clear
  event, a time out, a button or an acknowledge.
- **CLASS1.DISPLAY** events: show a text, write characters, set the
  backlight and colour, set template parameters.
- **Two buttons**: next and previous screen, acknowledge alarms. They send
  CLASS1.INFORMATION *Button* events.
- **A VSCP node** with a GUID made from the MAC address, registers, a
  decision matrix and an [MDF](vscp-node.md#mdf).
- **Transports**: VSCP tcp/ip link server and client, UDP, multicast,
  MQTT and websockets (ws1/ws2), all over WiFi.
- **Web interface**: a live view of the display, control, settings and a
  [template editor](editor.md) with a preview. The editor also works as a
  file on your computer.
- **Wi-Fi setup** with a phone app: the QR code is shown on the display.
- **A 3D printed [box](box.md)** for the wall or the desk, slim or with
  room for a LiPo cell.

## How it works

```
 sensors, controllers,            ┌────────────── ESP32-S3 ──────────────┐
 VSCP daemon, MQTT …              │                                      │
   ──── events ────►  transports ─┼─► variables ─► template ─► TFT       │
   (link, UDP, multicast,         │        alarms ─┘    ▲                │
    MQTT, websockets)             │   registers, DM ────┘   web view     │
   ◄─── button events ────────────┼─ buttons                             │
                                  └──────────────────────────────────────┘
```

1. An event arrives on any transport.
2. Every [variable](templates.md#variables) whose filter matches the event
   takes the value it is set up to take. [Alarms](templates.md#alarms) whose
   filter matches start (or clear).
3. The display task makes the screen 25 times a second: it fills in the
   markers, scrolls long rows, animates the images and blinks alarms.
   Only the rows that change are drawn and sent to the TFT.
4. The [decision matrix](vscp-node.md#decision-matrix) can change screens,
   turn the display on and off and so on, on any event.

## Limits

| Item | Limit |
| ---- | ----- |
| Display | 8–40 columns, 1–8 rows |
| Screens | 24, each up to 8 rows |
| Variables | 32 |
| Alarms | 8 |
| Glyphs and images | 16 (an image is up to 8 cells) |
| User glyphs on the display at a time | 8 |
| Layout | 24 kB of JSON |
| Map entries per variable, frames per image, images per screen | 8, 8, 4 |

## Where to go next

- [Getting started](getting-started.md): build, flash, WiFi, first screen
- [Hardware](hardware.md): the board, pins, buttons, battery
- [The box](box.md): print and assemble
- [Templates](templates.md): the layout reference
- [VSCP node](vscp-node.md): registers, decision matrix and events

[filename](./bottom-copyright.md ':include')
