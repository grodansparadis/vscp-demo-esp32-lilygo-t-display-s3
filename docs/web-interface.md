# Web interface

The node has a web server on port 80. Open the node's address in a browser.
The default user name is `vscp` and the password `secret`.

![The Display page](images/web-display.png ':size=600')

## Main menu

| Button | Page | What it does |
| ------ | ---- | ------------ |
| Display | `/display` | The display, live: what it shows, with the backlight colour and blinking. Buttons for next/previous screen, rotation, display and backlight on/off, a list of screens, the alarms (with a *test* link each), a message to show, and the variables with their values and age |
| Configuration | `/config` | All settings, see below |
| Node Information | `/info` | System, firmware, GUID, WiFi and connection information, and the node's WiFi setup code |
| Live Logs | `/logs` | The node's log, updated live |
| Firmware Upgrade | `/upgrade` | Upload a new firmware file |
| Restart | `/reset` | Restart the node |

## Configuration

| Page | Settings |
| ---- | -------- |
| Module | Node name, GUID, zone, subzone, security key and encryption level (UDP and multicast) |
| Display hardware | The character grid (columns and rows), the largest font, the theme (dark or LCD), glyphs as dots, turned 180°, the time zone. Shows the grid and font in use. See [Hardware](hardware.md#the-display) |
| Display templates | The [template editor](editor.md) |
| WiFi | Primary and secondary network, static IP |
| Web interface | Port, user name and password |
| VSCP Link Srv | The [link protocol server](transports.md#vscp-link-server): enable, user, password, TLS |
| VSCP Link Client | [Connect to a VSCP server](transports.md#vscp-link-client) |
| MQTT | [Broker, topics](transports.md#mqtt), format, TLS |
| Multicast | [VSCP multicast](transports.md#multicast) |
| UDP | [VSCP UDP](transports.md#udp) |
| Outgoing event filters | Allowlists for UDP, multicast, WS1 and WS2 |
| Websockets | [ws1/ws2](transports.md#websockets) |
| Logging | Log level and where logs go |
| Backup / Restore | Save or load the settings as a JSON file |
| Set factory defaults | Erase the settings |

The display settings and the layout are saved in their own places and are
kept by **Set factory defaults**. Download the layout in the editor to keep
a copy.

[filename](./bottom-copyright.md ':include')
