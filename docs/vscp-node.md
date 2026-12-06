# VSCP node

The display is a **Level II VSCP node**, built on the
[vscp-firmware](https://github.com/grodansparadis/vscp-firmware) Level II
code. It has the standard registers, its own user registers, a decision
matrix and an MDF, so VSCP Works and other VSCP tools can find and
configure it.

## GUID

The GUID is made from the ESP32's WiFi MAC address:

```
FF:FF:FF:FF:FF:FF:FF:FE:<six MAC bytes>:00:00
```

for example `FF:FF:FF:FF:FF:FF:FF:FE:CC:50:E3:80:23:B8:00:00`. It is shown
on **Node Information**, can be shown on the display with `{{guid}}`, and
can be changed under **Configuration → Module**. The nickname (used by
Level I tools, the last GUID byte) defaults to `0x20`.

## Registers

The user registers are on page 0. Registers marked *saved* are kept in
flash: they are written one second after the last change.

| Register | Name | Access | Default | Description |
| -------- | ---- | ------ | ------- | ----------- |
| 0 | Zone | rw, saved | 0 | Zone of the display. CLASS1.DISPLAY events must have this zone (or 255). Sent in the button events |
| 1 | Subzone | rw, saved | 0 | Subzone, as the zone |
| 2 | Status | r | | Bit 0 an alarm is shown, bit 1 a message is shown, bit 2 the display is on, bit 3 the backlight is on, bit 7 the display was set up |
| 3 | Control | rw, saved | `0xF8` | Bit 7 display on, bit 6 screens rotate, bit 5 alarms are shown, bit 4 CLASS1.DISPLAY text is shown, bit 3 the buttons send events |
| 4 | Screen | rw | | The screen shown (0 = the first). Write to show another screen |
| 5 | Screens | r | | Number of screens in the layout |
| 6 | Brightness | rw, saved | 255 | Backlight brightness (PWM) |
| 7–9 | Red, green, blue | rw, saved | 255 | Colour of the text (theme *dark*) or the background (theme *LCD*). A screen or alarm `color` overrides it while it is shown |
| 10 | Contrast | rw, saved | 40 | Not used (kept so the registers are the same as the VSCP LCD display's) |
| 11 | Alarms | rw | | Active alarms, one bit per alarm (the first eight). Write any value to acknowledge them all |
| 12 | Button code | rw, saved | 0 | Data byte 4 of the button events, to tell several displays apart |
| `0x20`–`0x5F` | Decision matrix | rw, saved | 0 | 8 rows of 8 bytes, see [below](#decision-matrix) |

The standard VSCP registers (GUID, MDF URL, firmware version, alarm status,
error counter, …) are at the top of the register space as the
[specification](https://docs.vscp.org/spec/latest/#/./vscp_register_abstraction_model)
describes.

### Reading and writing

Over the [link protocol](transports.md#vscp-link-server) (or any transport)
send a CLASS2.PROTOCOL *Read register* (1024, 1) or *Write register*
(1024, 2) with the node's GUID, the register (4 bytes, MSB first) and the
count or the values. The node answers with *Read/Write response*
(1024, 3). For example, read registers 0–5:

```
send 0,1024,1,0,,0,-,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFE,0xCC,0x50,0xE3,0x80,0x23,0xB8,0x00,0x00,0,0,0,0,0,6
retr
352,1024,3,…,FF:FF:…:23:B8:00:00,0,0,0,0,0,0,14,248,0,5
```

(zone 0, subzone 0, status 14, control 0xF8, screen 0, 5 screens), and
show the third screen:

```
send 0,1024,2,0,,0,-,<GUID>,0,0,0,4,2
```

CLASS1.PROTOCOL (Level I) register reads and writes, *Who is there*, *Get
embedded MDF* and the extended page events also work. The easiest way is
VSCP Works, which reads the [MDF](#mdf) and shows the registers with names.

## Decision matrix

The decision matrix runs actions when events arrive. It has 8 rows of 8
bytes at register `0x20` (row *n* at `0x20 + 8 × n`), in the standard
Level I format:

| Byte | Content |
| ---- | ------- |
| 0 | Originating address: the last GUID byte of the sender (used when flag bit 6 is set) |
| 1 | Flags: bit 7 row enabled, bit 6 check the originating address, bit 4 the event's zone (data byte 1) must be the node's zone or 255, bit 3 the same for the subzone (data byte 2), bit 1 class mask bit 8, bit 0 class filter bit 8 |
| 2 | Class mask (bits 0–7) |
| 3 | Class filter (bits 0–7) |
| 4 | Type mask |
| 5 | Type filter |
| 6 | Action |
| 7 | Action parameter |

An event matches when `(class XOR filter) AND mask` and `(type XOR filter)
AND mask` are both 0. A mask of 0 matches anything.

| Action | Name | Parameter |
| ------ | ---- | --------- |
| 0 | No operation | |
| 1 | Next screen | |
| 2 | Previous screen | |
| 3 | Go to screen | Screen, 0 = the first |
| 4 | Display on/off | 0 off, 1 on, 2 toggle |
| 5 | Backlight on/off | 0 off, 1 on, 2 toggle |
| 6 | Brightness | 0–255 |
| 7 | Acknowledge alarms | |
| 8 | Start alarm | Alarm of the layout, 0 = the first |
| 9 | Screen rotation | 0 stop, 1 run, 2 toggle |
| 10 | Clear message | |

### Examples

Next screen when a button in the same zone is pressed (CLASS1.INFORMATION
*Button*, class 20, type 1):

| oaddr | flags | class mask | class filter | type mask | type filter | action | param |
| ----- | ----- | ---------- | ------------ | --------- | ----------- | ------ | ----- |
| 0 | `0x90` | `0xFF` | 20 | `0xFF` | 1 | 1 | 0 |

Turn the display off and on with CLASS1.CONTROL *TurnOff* (30, 6) and
*TurnOn* (30, 5) for its zone:

| oaddr | flags | class mask | class filter | type mask | type filter | action | param |
| ----- | ----- | ---------- | ------------ | --------- | ----------- | ------ | ----- |
| 0 | `0x90` | `0xFF` | 30 | `0xFF` | 6 | 4 | 0 |
| 0 | `0x90` | `0xFF` | 30 | `0xFF` | 5 | 4 | 1 |

## Events the node understands

Besides the events the [layout](templates.md) listens for:

| Event | Class, type | Data | What happens |
| ----- | ----------- | ---- | ------------ |
| Clear display | 102, 1 | index, zone, subzone | The message is removed |
| Position cursor | 102, 2 | index, zone, subzone, row, column | Where *Write display* writes |
| Write display | 102, 3 | index, zone, subzone, characters … | The characters (Latin-1) are written at the cursor and shown as a message |
| Write display buffer | 102, 4 | index, zone, subzone, characters … | Written to a hidden buffer |
| Show display buffer | 102, 5 | index, zone, subzone | The buffer is shown as a message |
| Set display buffer parameter | 102, 6 | parameter (0–15), coding, value … | Sets `{{param.n}}`. The coding byte is a [VSCP data coding](https://docs.vscp.org/spec/latest/#/./vscp_measurements?id=datacoding) (bits 7–5): bits or byte, string, integer, normalized integer or float |
| Show text | 102, 32 | index, zone, subzone, text … | Index 0 starts a text, other indexes add to it (5 characters per event). UTF-8; other bytes are read as Latin-1 |
| Set LED | 102, 48 | index, zone, subzone, state, on time, off time | Backlight: 0 off, 1 on, 2 blink (times in ms, 16 bits MSB first) |
| Set colour | 102, 49 | index, zone, subzone, red, green, blue | Backlight colour |
| Alarm occurred / Alarm reset | 1, 2 / 1, 13 | alarm, zone, subzone | Start and clear the alarms of the default layout |

CLASS1.DISPLAY events must have the node's zone and subzone, or 255. They
are ignored when bit 4 of the control register is off (except *Set display
buffer parameter*, which has no zone).

For example, show "Hej å!" on the display in zone 1, subzone 2:

```
send 0,102,32,0,,0,-,0,1,2,0x48,0x65,0x6A,0x20,0xC3
send 0,102,32,0,,0,-,1,1,2,0xA5,0x21
```

(The `å` is split over the two events; the display joins it.)

## Events the node sends

| Event | Class, type | Data | When |
| ----- | ----------- | ---- | ---- |
| Button | 20, 1 | 2 (released), zone, subzone, 1 click / 2 double click (a click of BOOT is sent as 2), button code | KEY or BOOT is clicked (control bit 3) |
| Node heartbeat | 20, 9 | | Every minute |
| Capabilities | 1024, … | | Every minute |
| Read/write response | 1024, 3 and CLASS1.PROTOCOL | | Answers to register reads and writes |

## MDF

The node's
[module description file](https://docs.vscp.org/spec/latest/#/./vscp_module_description_file)
is `mdf/tds3_0.json` in the repository. Its URL,
`eurosource.se/tds3_0.json`, is in the standard registers, so tools find
it from the node.

[filename](./bottom-copyright.md ':include')
