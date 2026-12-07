# A tour of the code

For a programmer who knows C but is new to ESP-IDF, the Espressif framework
the firmware is built with. It tells where things are and why they are done
the way they are. Each source file starts with a comment that says what it
does; read this page first, then `firmware/main/main.c`.

## ESP-IDF in five minutes

**Build.** ESP-IDF projects are built with CMake through the `idf.py` tool:

```bash
source ~/.espressif/tools/activate_idf_v6.1.1.sh   # once per shell: the tools
cd firmware
idf.py build                  # compile
idf.py -p /dev/ttyACM0 flash monitor   # flash, then show the log (Ctrl+] quits)
idf.py menuconfig             # the settings (sdkconfig)
```

A project is made of **components**. `firmware/main` is our component; the
others come from ESP-IDF itself (Wi-Fi, HTTP server, drivers …), from the
[component registry](https://components.espressif.com) (listed in
`main/idf_component.yml`, downloaded to `managed_components/`), and from
[vscp-firmware](https://github.com/grodansparadis/vscp-firmware), which
`firmware/CMakeLists.txt` fetches from GitHub. `main/CMakeLists.txt` lists
our source files and the components they need (`REQUIRES`).

**Settings.** `idf.py menuconfig` writes `sdkconfig`. The values become
`CONFIG_...` macros in the code. Our own settings (Wi-Fi provisioning) are
in `main/Kconfig.projbuild`; `sdkconfig.defaults` holds what we changed
from the ESP-IDF defaults.

**No `main()`.** ESP-IDF starts the chip and FreeRTOS, then calls
`app_main()` (in `main.c`) in a task of its own.

**FreeRTOS.** A small real-time operating system. What matters here:

| Thing | Call | What |
| ----- | ---- | ---- |
| Task | `xTaskCreate(fn, "name", stack, arg, priority, NULL)` | A function that runs on its own, like a thread. Never returns (loops), or deletes itself |
| Queue | `xQueueCreate`, `xQueueSend`, `xQueueReceive` | Thread safe FIFO between tasks. `xQueueReceive` waits (sleeps) until something arrives |
| Mutex | `xSemaphoreCreateMutex`, `xSemaphoreTake/Give` | Only one task at a time in a piece of code |
| Delay | `vTaskDelay(pdMS_TO_TICKS(100))` | Sleep; other tasks run |

A task's stack is fixed: too small and the chip restarts with "stack
overflow". Code that runs in an **interrupt** (ISR, names end in `_isr`)
must be short and must not wait; it may only use the `...FromISR`
calls.

**Errors.** Most ESP-IDF calls return `esp_err_t` (`ESP_OK` is 0).
`ESP_ERROR_CHECK(x)` restarts the chip if `x` fails: used only where the
program can not go on. `esp_err_to_name(rv)` gives the text.

**Logging.** `ESP_LOGE/W/I/D(TAG, "fmt", ...)` (error, warning, info,
debug) print to the serial port, with the file's `TAG`.

**NVS.** Non-volatile storage: a key/value store in the `nvs` flash
partition (`partitions.csv`). Settings are kept there:
`nvs_open` → `nvs_get_...` / `nvs_set_...` → `nvs_commit`.

**Events.** ESP-IDF reports Wi-Fi and IP changes as events on the default
event loop. `main.c` registers `event_handler()` for them.

!> Two kinds of "event" in this code: ESP-IDF system events (Wi-Fi up, IP
address) and **VSCP events** (`vscp_event_t`, the messages of the VSCP
protocol). Almost everything below is about VSCP events.

## The parts

```
                ┌──────────── main.c ────────────┐
 network ──►    │ handle_incoming_event()        │──► display.c ──► lcd.c ──► TFT
 transports     │                                │──► node.c (registers, DM)
                │ dispatch_event_to_transports() │◄── node.c (events it sends)
                └───────────────┬────────────────┘
                                ▼
                 one queue per transport ──► its task sends
```

| File | What | Tasks |
| ---- | ---- | ----- |
| `main.c`, `main.h` | Start up, settings (`g_persistent`), Wi-Fi, the event paths in and out | `main` |
| `display.c`, `display.h` | Templates, variables, screens, alarms, messages: what the display shows, as a grid of character cells | `display` |
| `lcd.c`, `lcd.h` | The TFT as a character display: the ST7789 on the i80 bus (esp_lcd), draws the cells that changed in strips with DMA, widgets, screen transitions, backlight PWM (LEDC), the Wi-Fi setup QR code | |
| `tft_font.h`, `font_data.c` | The fonts, 12 sizes (made by `tools/gen_font.py`) | |
| `battery.c`, `battery.h` | Battery voltage (ADC) for `{{battery}}` | |
| `charmap.c` | UTF-8 to the display's character codes (`CHARSET_TFT`), and the character LCD sets | |
| `node.c`, `node.h` | The VSCP node: registers, decision matrix, heartbeats (vscp-firmware) | `vscp-node` |
| `tcpsrv.c`, `tcpsrv_tls.c`, `callbacks-link.c` | VSCP tcp/ip link server (port 9598), optionally TLS | `tcpsrv`, one `link-client` per connection |
| `linkclient.c` | VSCP link client (connects to a VSCP server) | `linkcli` |
| `mqtt.c` | MQTT | `mqtt_tx`, `mqtt_rx` |
| `udpsrv.c`, `multicastsrv.c` | UDP and multicast | `udpsrv_rx/tx`, `multicast_rx/tx` |
| `websocksrv.c`, `vscp-ws1.c`, `vscp-ws2.c`, `vscp-binary.c`, `callbacks-ws*.c`, `keep-alive.c` | Websockets `/ws1`, `/ws2` | `wss_send_event_task` |
| `websrv.c`, `websrv-display.c`, `web/` | Web interface and the display's JSON API | the HTTP server's task |
| `txfilter*.c` | Which events may be sent on UDP, multicast and websockets | |

## The path of a VSCP event

**In.** A transport task receives an event (a line on the link protocol, a
UDP frame, an MQTT message …), makes a `vscp_event_t` and
calls `handle_incoming_event()` in `main.c`. That gives it to:

- `display_feed_event()`: the display task takes a copy from its queue and
  updates variables, alarms and messages, then draws the new frame;
- `node_post_event()`: the node task runs it through vscp-firmware
  (register read/write, who is there, decision matrix …).

**Out.** The node sends events (answers, heartbeats, the buttons) through
the vscp-firmware callback `cb_send_event()` in `node.c`. It gives them to
`dispatch_event_to_transports()`, which puts a copy on the queue of each
enabled transport.

**Memory.** Events are allocated (`vscp_fwhlp_mkEventCopy`) and whoever
takes one from a queue frees it (`vscp_fwhlp_deleteEvent`). A full queue is
not waited on for long: the event is dropped and counted as an overrun, so
a slow client can not stop the node.

## vscp-firmware

The VSCP protocol code is shared by many VSCP devices and lives in the
vscp-firmware repository. It is written as libraries that never touch the
hardware: they call **callbacks** that the device provides. For example
`vscp-firmware-level2.c` calls `cb_send_event`, `cb_read_reg`,
`cb_get_ms` … in `node.c`, and the link protocol parser calls the
`vscp_link_callback_...` functions in `callbacks-link.c`. To find out what
a callback must do, read its declaration in the vscp-firmware header.

The version is fixed by a git tag in `firmware/CMakeLists.txt`
(`VSCP_FIRMWARE_GIT_TAG`, a commit or tag). To work on vscp-firmware at the same time:

```bash
idf.py -DFETCHCONTENT_SOURCE_DIR_VSCP_FIRMWARE=/path/to/vscp-firmware build
```

## Settings

All settings are read from NVS at start up into the struct `g_persistent`
(`main.h`, `initPersistentStorage()` in `main.c`). To add one:

1. a field in `g_persistent` and a `DEFAULT_...` in `main.h`,
2. the default and `NVS_GET_OR_SET_DEFAULT` in `initPersistentStorage()`,
3. a form field and its save code in `websrv.c` (a `config_..._get_handler`
   shows the form, a `do_config_..._get_handler` saves it), and the backup
   and restore code in `websrv.c`.

The display layout (templates) is a JSON document in NVS, and the node's
registers a blob (`node.c`).

## The display

`display.c` knows nothing about pixels: it makes a frame of character
codes (`rows x cols`, codes 8–15 are the eight user glyphs) 25 times a
second and gives it to `lcd.c`, as it would to a character LCD. `lcd.c`
compares the frame with what the TFT shows and draws only the rows that
changed: a strip of 16 lines at a time into a small buffer in internal RAM,
sent with DMA while the next strip is drawn. In each strip the background
is drawn first, then the shapes of the widgets (`lcd_write_shapes()`:
rounded boxes, bars, arcs and charts, anti-aliased with signed distances),
then the characters. A character is a bitmap from `font_data.c` with 16
grey levels, blended onto what is under it in the row's colour.
`display.c` makes the shapes from the widgets of the screen
(`make_shapes()`) and takes the charts' points (`sample_charts()`).

Every strip sent is also copied into a copy of the screen in PSRAM
(`s_fb`). When the screen changes, `display.c` calls `lcd_transition()`
before `lcd_flush()`: the old copy is kept, the new screen is drawn into
the copy without sending it, and `run_transition()` sends frames mixed from
the two (`compose()`, one case per transition) until the time is up. The
mixing works on RGB565 directly: `mix565()` spreads the three channels over
a 32-bit word and mixes them with one multiplication each way.

To change the fonts (another font, other sizes), change and run
`tools/gen_font.py`; the firmware picks the largest size that fits a cell.

## Debugging

- `idf.py monitor` shows the log. More: `esp_log_level_set("TAG",
  ESP_LOG_DEBUG)`, or set the level in menuconfig (Component config → Log).
- A crash prints a backtrace with addresses; `idf.py monitor` turns them
  into file and line when the matching `build/` is there.
- The **Information** page of the web interface shows the free memory,
  counters of every transport.

[filename](./bottom-copyright.md ':include')
