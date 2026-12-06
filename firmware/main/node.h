/*
  node.h - The VSCP node of the T-Display S3 display

  VSCP LilyGO T-Display S3 demo (vscp-demo-esp32-lilygo-t-display-s3)

  A Level II node (vscp-firmware, vscp-firmware-level2.c) with the standard
  registers, user registers for the display, a decision matrix and an MDF
  (mdf/vscp-demo-esp32-lilygo-t-display-s3.json). It runs in its own task; the transports
  give it the events they receive (handle_incoming_event in main.c) and the
  events it sends go to all transports (dispatch_event_to_transports).

  This file is part of the VSCP (https://www.vscp.org)

  The MIT License (MIT)
  Copyright (C) 2026 Ake Hedman, the VSCP project <info@vscp.org>
*/

#ifndef _VSCP_NODE_H_
#define _VSCP_NODE_H_

#include <stdint.h>

#include <vscp.h>

// ---------------------------------------------------------------------------
//                          User registers (page 0)
// ---------------------------------------------------------------------------
// [P] = saved

#define NODE_REG_ZONE          0  // Zone [P]
#define NODE_REG_SUBZONE       1  // Subzone [P]
#define NODE_REG_STATUS        2  // Status (read only), see display_get_status()
#define NODE_REG_CONTROL       3  // Control [P], DISPLAY_CTRL_* bits
#define NODE_REG_SCREEN        4  // Screen shown (0 = first). Write to change screen
#define NODE_REG_SCREENS       5  // Number of screens (read only)
#define NODE_REG_BRIGHTNESS    6  // Backlight brightness 0-255 [P]
#define NODE_REG_RED           7  // Backlight colour, red [P]
#define NODE_REG_GREEN         8  // Backlight colour, green [P]
#define NODE_REG_BLUE          9  // Backlight colour, blue [P]
#define NODE_REG_CONTRAST      10 // Contrast PWM duty 0-255 [P] (contrast pin only)
#define NODE_REG_ALARMS        11 // Active alarms, bit per alarm. Write: acknowledge all
#define NODE_REG_BUTTON_CODE   12 // Code (byte 4) of the button events [P]
#define NODE_REG_DM_START      0x20 // Decision matrix, 8 rows of 8 bytes [P]

#define NODE_DM_ROWS     8
#define NODE_DM_ROW_SIZE 8

// Decision matrix actions
#define NODE_ACTION_NOOP          0
#define NODE_ACTION_NEXT_SCREEN   1
#define NODE_ACTION_PREV_SCREEN   2
#define NODE_ACTION_GOTO_SCREEN   3  // Parameter: screen (0 = first)
#define NODE_ACTION_DISPLAY       4  // Parameter: 0 off, 1 on, 2 toggle
#define NODE_ACTION_BACKLIGHT     5  // Parameter: 0 off, 1 on, 2 toggle
#define NODE_ACTION_BRIGHTNESS    6  // Parameter: brightness
#define NODE_ACTION_ACK_ALARMS    7
#define NODE_ACTION_START_ALARM   8  // Parameter: alarm (0 = first)
#define NODE_ACTION_ROTATION      9  // Parameter: 0 stop, 1 run, 2 toggle
#define NODE_ACTION_CLEAR_MESSAGE 10

#define NODE_DEFAULT_NICKNAME 0x20

/*!
  Load the saved registers and start the node task.

  @param guid GUID of the node (16 bytes)
*/
void
node_start(const uint8_t *guid);

/*!
  Give an event received by a transport to the node.

  @param pev Event (allocated). On success the node owns and deletes it; on
             an error the caller still owns it.
  @return VSCP_ERROR_SUCCESS or VSCP_ERROR_FIFO_FULL
*/
int
node_post_event(vscp_event_t *pev);

/*!
  Set the IPv4 address (network byte order) for the capabilities event.
*/
void
node_set_ip(uint32_t addr);

/*!
  The button was clicked (sends CLASS1.INFORMATION Button and tells the
  display).

  @param dbl 1 for a double click
*/
void
node_button(int dbl);

#endif
