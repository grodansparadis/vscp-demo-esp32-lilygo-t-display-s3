/*
  display.h - The display: templates, screens, alarms and messages

  VSCP LilyGO T-Display S3 demo (vscp-demo-esp32-lilygo-t-display-s3)

  Everything the display shows comes from VSCP events:

  - Variables pick values out of events (measurements, data bytes, text,
    counts) and keep the latest value, its unit, age, min and max.
  - Screens are templates, one per row, with mustache markers such as
    {{temp}}{{temp.unit}} or {{time|%H:%M}}. They are shown in turn, each for
    its time. Long rows scroll. Screens can be in a big font (two rows high
    digits) and have images (user glyphs) and a backlight colour.
  - Alarms are started by an event (e.g. CLASS1.ALARM Alarm occurred), show
    their own template, blink the display/backlight and end with an event,
    a timeout, the button or an acknowledge.
  - Text sent with CLASS1.DISPLAY events (Write display, Show text, ...) is
    shown as a message for a while.

  The hardware settings are kept in NVS, the layout (variables, screens,
  glyphs, images, alarms) as JSON in the storage file system.

  This file is part of the VSCP (https://www.vscp.org)

  The MIT License (MIT)
  Copyright (C) 2026 Ake Hedman, the VSCP project <info@vscp.org>
*/

#ifndef _VSCP_DISPLAY_H_
#define _VSCP_DISPLAY_H_

#include <stdbool.h>
#include <stdint.h>

#include <esp_err.h>

#include <vscp.h>

#define DISPLAY_LAYOUT_MAX    (24 * 1024) // Largest layout JSON
#define DISPLAY_HWCFG_MAX     2048        // Largest hardware JSON
#define DISPLAY_LAYOUT_PATH   "/storage/layout.json"
#define DISPLAY_STORAGE_BASE  "/storage"

// Control bits (register 3)
#define DISPLAY_CTRL_ENABLE     0x80 // Display on
#define DISPLAY_CTRL_ROTATE     0x40 // Screens change by themselves
#define DISPLAY_CTRL_ALARMS     0x20 // Alarms are shown
#define DISPLAY_CTRL_MESSAGES   0x10 // CLASS1.DISPLAY text is shown
#define DISPLAY_CTRL_BUTTON_EV  0x08 // The button sends CLASS1.INFORMATION Button events
#define DISPLAY_CTRL_DEFAULT    (DISPLAY_CTRL_ENABLE | DISPLAY_CTRL_ROTATE | DISPLAY_CTRL_ALARMS | DISPLAY_CTRL_MESSAGES | DISPLAY_CTRL_BUTTON_EV)

// What is on the display
typedef enum {
  DISPLAY_MODE_STATUS = 0, // System status (start up, Wi-Fi setup)
  DISPLAY_MODE_SCREEN,     // A screen of the layout
  DISPLAY_MODE_MESSAGE,    // Text from CLASS1.DISPLAY events
  DISPLAY_MODE_ALARM,      // An alarm
} display_mode_t;

// Commands (web interface, decision matrix, button)
typedef enum {
  DISPLAY_CMD_NEXT = 0,      // Next screen
  DISPLAY_CMD_PREV,          // Previous screen
  DISPLAY_CMD_GOTO,          // Screen arg (0 = first)
  DISPLAY_CMD_ON,            // arg 0 off, 1 on, 2 toggle
  DISPLAY_CMD_BACKLIGHT,     // arg 0 off, 1 on, 2 toggle
  DISPLAY_CMD_ACK_ALARMS,    // Acknowledge (end) all active alarms
  DISPLAY_CMD_ALARM,         // Start alarm arg (test)
  DISPLAY_CMD_ROTATE,        // arg 0 stop, 1 run, 2 toggle
  DISPLAY_CMD_CLEAR_MESSAGE, // Remove the message
  DISPLAY_CMD_BUTTON,        // The button was clicked (arg 1 = double click)
} display_cmd_t;

/*!
  Load the settings and the layout, start the LCD and the display task.
*/
esp_err_t
display_start(void);

/*!
  Give an event to the display. A copy is made; the caller keeps the event.
  Called from the transport tasks.
*/
void
display_feed_event(const vscp_event_t *pev);

/*!
  Run a command. Thread safe.
*/
void
display_command(display_cmd_t cmd, int arg);

/*!
  Show a system status (two lines) until display_status(NULL, NULL).
*/
void
display_status(const char *line1, const char *line2);

/*!
  Show a QR code beside the status (Wi-Fi setup) until display_status(NULL,
  NULL) or display_qr(NULL, 0).

  @param modules size * size bytes, row by row, non-zero = dark (copied)
  @param size Modules a side
*/
void
display_qr(const uint8_t *modules, int size);

/*!
  Set the IPv4 address (network byte order) for the {{ip}} marker.
*/
void
display_set_ip(uint32_t addr);

// ---------------------------------------------------------------------------
//                     Settings kept in the node registers
// ---------------------------------------------------------------------------

void
display_set_control(uint8_t ctrl);
void
display_set_brightness(uint8_t level);
void
display_set_color(uint8_t r, uint8_t g, uint8_t b);
void
display_set_contrast(uint8_t duty);
void
display_set_zone(uint8_t zone, uint8_t subzone);

uint8_t
display_get_screen(void);
uint8_t
display_get_screen_count(void);
/*!
  @return Bit 0 alarm active, bit 1 message shown, bit 2 display on,
          bit 3 backlight on, bit 7 the LCD answers
*/
uint8_t
display_get_status(void);
/*!
  @return Bit per active alarm (first eight alarms)
*/
uint8_t
display_get_alarms(void);

// ---------------------------------------------------------------------------
//                              Web interface
// ---------------------------------------------------------------------------

/*!
  @return JSON with what the display shows now (text, glyphs, backlight),
          the mode and the variables. Caller frees.
*/
char *
display_state_json(void);

/*!
  @return The layout JSON (as saved, or the default). Caller frees.
*/
char *
display_layout_json(void);

/*!
  Check and use a new layout and save it.

  @param json Layout JSON
  @param err Receives an error text
  @return ESP_OK, or ESP_ERR_INVALID_ARG with the problem in err
*/
esp_err_t
display_set_layout(const char *json, char *err, size_t errsize);

/*!
  Go back to the built in layout.
*/
esp_err_t
display_reset_layout(void);

/*!
  @return The hardware settings as JSON. Caller frees.
*/
char *
display_hwcfg_json(void);

/*!
  Check, use and save new hardware settings.
*/
esp_err_t
display_set_hwcfg(const char *json, char *err, size_t errsize);

/*!
  Show a test message (web interface).
*/
void
display_message(const char *text, uint16_t seconds);

#endif
