# Getting started

## What you need

- A [LilyGO T-Display S3](hardware.md) and a USB-C cable (data, not only
  charging)
- A 2.4 GHz WiFi network
- [ESP-IDF](https://docs.espressif.com/projects/esp-idf/) 6, and a phone with
  Espressif's *ESP BLE Prov* app (Android or iOS)

## Build and flash

```bash
cd firmware
idf.py set-target esp32s3
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
```

The board shows up as `/dev/ttyACM0` on Linux (`COM`*n* on Windows,
`/dev/cu.usbmodem…` on macOS): it is the ESP32-S3's own USB port, no driver
is needed. Press `Ctrl-]` to leave the monitor. The
[vscp-firmware](https://github.com/grodansparadis/vscp-firmware) library is
fetched by CMake on the first build.

?> If flashing does not start, hold **BOOT**, press **RST** (on the side)
and let BOOT go: the board waits for the program then. Press RST again
after flashing.

The log shows the display starting:

```
I (1015) display: Layout: 3 variables, 5 screens, 4 images, 1 alarms
I (1136) lcd: TFT OK, 20x6, cell 16x28, font 20 px
```

## Connect to WiFi

On first start the node has no WiFi credentials. The display shows a QR
code and

```
Wi-Fi setup
K7MXQ2PA
```

and the node waits for provisioning over Bluetooth LE. Open the *ESP BLE
Prov* app and scan the QR code on the display (or choose the node, named
`PROV_` and the end of its MAC address, and enter the code). Give the app
your network and password.

Every node has its own code. Write it on a label: you need it again to move
the node to another network (see [Security](security.md#wifi-setup)).

When the node is on the network the display shows its address for a few
seconds (`IP 192.168.1.42`), and then the screens of the layout.

## Open the web interface

Browse to the address. The user name is `vscp` and the password `secret`.

!> Change the password under **Configuration → Web interface** first.

1. **Display** shows the display live, with buttons to change screens, test
   alarms and send a message.
2. **Configuration → Display hardware**: the size of the character grid,
   the theme, and the time zone. **Save and use** starts the display with
   the new settings.
3. **Configuration → Display templates** opens the
   [template editor](editor.md).

## Show something from your system

The built in layout has a clock with the date, a system screen (a chart
of the free memory, a gauge of the Wi-Fi signal and a battery bar), a
climate screen, a door screen and a screen with the node's state (address,
Wi-Fi, battery). The climate screen appears as soon as a temperature
(CLASS1.MEASUREMENT type 6) or humidity (type 35) arrives, on any
transport.

Try it with the [link protocol](transports.md#vscp-link-server) (port 9598):

```bash
telnet 192.168.1.42 9598
user vscp
pass secret
send 0,10,6,0,,0,-,0x88,0x82,0x08,0x66
send 0,1,2,0,,0,-,0,3,4
send 0,1,13,0,,0,-,0,3,4
```

The first event is 21.50 °C (data coding `0x88`: normalized integer,
Celsius, sensor 0; `0x82`: the decimal point two steps left; `0x0866` =
2150). The second starts the alarm (the display blinks red and shows zone
3/4), the third ends it.

To show events from your real devices, enable the transport they use:
[multicast](transports.md#multicast) to hear all VSCP nodes on the network,
[MQTT](transports.md#mqtt) to subscribe to a broker, or the
[link client](transports.md#vscp-link-client) to get them from the VSCP
daemon.

## Troubleshooting

| Problem | Check |
| ------- | ----- |
| No `/dev/ttyACM0` | The cable (some carry only power). `dmesg` shows the board as *USB JTAG/serial debug unit* |
| `Failed to connect` or `Failed SPI operation` when flashing | Hold BOOT and press RST, then flash. Unplug the board for a few seconds (with no battery on it) |
| The display stays dark | The log line `lcd: TFT OK`; the brightness (register 6) and the colour (registers 7–9) must not be 0 |
| Characters show as `?` | The display has no such character: see [Characters](templates.md#characters) |
| A screen never shows | It is *Only with data* and a variable has no fresh value, or it is turned off |
| Time shows `--:--` | The node has no internet time (SNTP) yet |

[filename](./bottom-copyright.md ':include')
