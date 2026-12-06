/*
  node.c - The VSCP node of the T-Display S3 display

  VSCP LilyGO T-Display S3 demo (vscp-demo-esp32-lilygo-t-display-s3)

  The Level II firmware (vscp-firmware) runs in one task, the node task. It
  answers the protocol events (register read/write, who is there, ...),
  sends heartbeats and capabilities and runs the decision matrix. The user
  registers control the display (display.h).

  vscp-firmware is "callback" based: it is a library that never touches the
  hardware. It calls the functions in s_fw_ops (cb_...) when it needs to
  send an event, read a register, know the time and so on. vscp_frmw2_work()
  is called often, with an event or with NULL, to drive it.

  This file is part of the VSCP (https://www.vscp.org)

  The MIT License (MIT)
  Copyright (C) 2026 Ake Hedman, the VSCP project <info@vscp.org>
*/

#include <string.h>
#include <sys/time.h>

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#include <esp_log.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <nvs.h>

#include "vscp-compiler.h"
#include "vscp-projdefs.h"

#include <vscp-class.h>
#include <vscp-firmware-helper.h>
#include <vscp-firmware-level2.h>
#include <vscp-type.h>
#include <vscp.h>

#include "display.h"
#include "main.h"
#include "node.h"

static const char *TAG = "node";

#define QUEUE_SIZE    32
#define TASK_STACK    6144
#define TASK_PRIORITY 5
#define LOOP_MS       10
#define SAVE_DELAY_MS 1000 // Registers are saved this long after the last change

#define NVS_NAMESPACE "node"
#define NVS_KEY_REGS  "regs"
#define REGS_VERSION  1

#define MDF_URL "eurosource.se/tds3_0.json" // At most 32 characters

// Saved registers
typedef struct {
  uint8_t version;
  uint8_t zone;
  uint8_t subzone;
  uint8_t control;
  uint8_t brightness;
  uint8_t red, green, blue;
  uint8_t contrast;
  uint8_t button_code;
  uint8_t user_id[5];
  uint16_t nickname;
  uint8_t dm[NODE_DM_ROWS * NODE_DM_ROW_SIZE];
} node_regs_t;

static node_regs_t s_regs;
static QueueHandle_t s_queue;
static vscp_frmw2_firmware_context_t s_fw;
static bool s_save_pending;
static uint32_t s_save_time;
static volatile bool s_restart;
static volatile uint32_t s_ip;
static volatile int s_button = -1; // Click to report (0 single, 1 double)

static uint32_t
millis(void)
{
  return (uint32_t) (esp_timer_get_time() / 1000);
}

static uint64_t
timestamp_ns(void)
{
  struct timeval tv;
  gettimeofday(&tv, NULL);
  if (tv.tv_sec > 1600000000) { // Set by SNTP
    return (uint64_t) tv.tv_sec * 1000000000ull + (uint64_t) tv.tv_usec * 1000ull;
  }
  return (uint64_t) esp_timer_get_time() * 1000ull;
}

// ----------------------------------------------------------------------------
//                                 Registers
// ----------------------------------------------------------------------------

static void
regs_defaults(void)
{
  memset(&s_regs, 0, sizeof(s_regs));
  s_regs.version    = REGS_VERSION;
  s_regs.zone       = DEFAULT_MODULE_ZONE;
  s_regs.subzone    = DEFAULT_MODULE_SUBZONE;
  s_regs.control    = DISPLAY_CTRL_DEFAULT;
  s_regs.brightness = 255;
  s_regs.red = s_regs.green = s_regs.blue = 255;
  s_regs.contrast                         = 40;
  s_regs.button_code                      = 1;
  s_regs.nickname                         = NODE_DEFAULT_NICKNAME;
}

static void
regs_load(void)
{
  nvs_handle_t h;
  size_t size = sizeof(s_regs);
  if (ESP_OK == nvs_open(NVS_NAMESPACE, NVS_READONLY, &h)) {
    esp_err_t rv = nvs_get_blob(h, NVS_KEY_REGS, &s_regs, &size);
    nvs_close(h);
    if ((ESP_OK == rv) && (sizeof(s_regs) == size) && (REGS_VERSION == s_regs.version)) {
      return;
    }
  }
  ESP_LOGI(TAG, "No saved registers, using the defaults");
  regs_defaults();
}

static void
regs_save(void)
{
  nvs_handle_t h;
  s_save_pending = false;
  if (ESP_OK != nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h)) {
    ESP_LOGE(TAG, "Failed to open NVS");
    return;
  }
  if ((ESP_OK != nvs_set_blob(h, NVS_KEY_REGS, &s_regs, sizeof(s_regs))) || (ESP_OK != nvs_commit(h))) {
    ESP_LOGE(TAG, "Failed to save the registers");
  }
  nvs_close(h);
}

static void
regs_changed(void)
{
  s_save_pending = true;
  s_save_time    = millis();
}

// Give the saved values to the firmware context and the display
static void
regs_apply(void)
{
  s_fw.zone     = s_regs.zone;
  s_fw.subzone  = s_regs.subzone;
  s_fw.nickname = s_regs.nickname;
  memcpy(s_fw.userId, s_regs.user_id, sizeof(s_fw.userId));
  display_set_zone(s_regs.zone, s_regs.subzone);
  display_set_control(s_regs.control);
  display_set_brightness(s_regs.brightness);
  display_set_color(s_regs.red, s_regs.green, s_regs.blue);
  display_set_contrast(s_regs.contrast);
}

// ----------------------------------------------------------------------------
//                                  Events
// ----------------------------------------------------------------------------

static int
send_event(uint16_t vscp_class, uint16_t vscp_type, const uint8_t *pdata, uint8_t size)
{
  vscp_event_t ev;
  memset(&ev, 0, sizeof(ev));
  if (VSCP_ERROR_SUCCESS != vscp_frmw2_setup_event(&s_fw, &ev, size)) {
    return VSCP_ERROR_MEMORY;
  }
  ev.vscp_class = vscp_class;
  ev.vscp_type  = vscp_type;
  memcpy(ev.pdata, pdata, size);
  int rv = s_fw.ops->send_event(&s_fw, &ev);
  free(ev.pdata);
  return rv;
}

// ----------------------------------------------------------------------------
//                         Level II firmware callbacks
// ----------------------------------------------------------------------------

static uint32_t
cb_get_milliseconds(vscp_frmw2_firmware_context_t *pctx)
{
  return millis();
}

static uint64_t
cb_get_timestamp(vscp_frmw2_firmware_context_t *pctx)
{
  return timestamp_ns();
}

static int
cb_send_event(vscp_frmw2_firmware_context_t *pctx, vscp_event_t *pev)
{
  if (NULL == pev) {
    return VSCP_ERROR_INVALID_POINTER;
  }
  return dispatch_event_to_transports(pev); // Copied by each transport
}

static int
cb_dm_action(vscp_frmw2_firmware_context_t *pctx, const vscp_event_t *pev, uint8_t action, const uint8_t *pparam)
{
  const uint8_t param = (NULL != pparam) ? pparam[0] : 0;
  ESP_LOGI(TAG, "Decision matrix action %d (parameter %d)", action, param);

  switch (action) {
    case NODE_ACTION_NOOP:
      break;
    case NODE_ACTION_NEXT_SCREEN:
      display_command(DISPLAY_CMD_NEXT, 0);
      break;
    case NODE_ACTION_PREV_SCREEN:
      display_command(DISPLAY_CMD_PREV, 0);
      break;
    case NODE_ACTION_GOTO_SCREEN:
      display_command(DISPLAY_CMD_GOTO, param);
      break;
    case NODE_ACTION_DISPLAY:
      display_command(DISPLAY_CMD_ON, param);
      break;
    case NODE_ACTION_BACKLIGHT:
      display_command(DISPLAY_CMD_BACKLIGHT, param);
      break;
    case NODE_ACTION_BRIGHTNESS:
      s_regs.brightness = param;
      display_set_brightness(param);
      regs_changed();
      break;
    case NODE_ACTION_ACK_ALARMS:
      display_command(DISPLAY_CMD_ACK_ALARMS, 0);
      break;
    case NODE_ACTION_START_ALARM:
      display_command(DISPLAY_CMD_ALARM, param);
      break;
    case NODE_ACTION_ROTATION:
      display_command(DISPLAY_CMD_ROTATE, param);
      break;
    case NODE_ACTION_CLEAR_MESSAGE:
      display_command(DISPLAY_CMD_CLEAR_MESSAGE, 0);
      break;
    default:
      return VSCP_ERROR_PARAMETER;
  }
  return VSCP_ERROR_SUCCESS;
}

static int
cb_segment_ctrl_heartbeat(vscp_frmw2_firmware_context_t *pctx, uint16_t segcrc, uint32_t time)
{
  return VSCP_ERROR_SUCCESS;
}

static int
cb_report_events_of_interest(vscp_frmw2_firmware_context_t *pctx)
{
  return VSCP_ERROR_SUCCESS; // All events
}

static int
cb_set_event_time(vscp_frmw2_firmware_context_t *pctx, vscp_event_t *pev)
{
  if (NULL == pev) {
    return VSCP_ERROR_INVALID_POINTER;
  }
  pev->head |= VSCP_HEADER16_FRAME_VERSION_UNIX_NS;
  pev->timestamp_ns = timestamp_ns();
  return VSCP_ERROR_SUCCESS;
}

static int
cb_get_ip_addr(vscp_frmw2_firmware_context_t *pctx, uint8_t *ip, uint8_t size)
{
  if ((NULL == ip) || (size < 4)) {
    return VSCP_ERROR_INVALID_POINTER;
  }
  memset(ip, 0, size);
  uint32_t a = s_ip;
  memcpy(ip, &a, 4); // Network byte order
  return a ? VSCP_ERROR_SUCCESS : VSCP_ERROR_ERROR;
}

static int
cb_read_reg(vscp_frmw2_firmware_context_t *pctx, uint16_t page, uint32_t reg, uint8_t *pval)
{
  if (NULL == pval) {
    return VSCP_ERROR_INVALID_POINTER;
  }
  if (0 != page) {
    return VSCP_ERROR_PARAMETER;
  }
  switch (reg) {
    case NODE_REG_ZONE:
      *pval = s_regs.zone;
      break;
    case NODE_REG_SUBZONE:
      *pval = s_regs.subzone;
      break;
    case NODE_REG_STATUS:
      *pval = display_get_status();
      break;
    case NODE_REG_CONTROL:
      *pval = s_regs.control;
      break;
    case NODE_REG_SCREEN:
      *pval = display_get_screen();
      break;
    case NODE_REG_SCREENS:
      *pval = display_get_screen_count();
      break;
    case NODE_REG_BRIGHTNESS:
      *pval = s_regs.brightness;
      break;
    case NODE_REG_RED:
      *pval = s_regs.red;
      break;
    case NODE_REG_GREEN:
      *pval = s_regs.green;
      break;
    case NODE_REG_BLUE:
      *pval = s_regs.blue;
      break;
    case NODE_REG_CONTRAST:
      *pval = s_regs.contrast;
      break;
    case NODE_REG_ALARMS:
      *pval = display_get_alarms();
      break;
    case NODE_REG_BUTTON_CODE:
      *pval = s_regs.button_code;
      break;
    default:
      if ((reg >= NODE_REG_DM_START) && (reg < NODE_REG_DM_START + sizeof(s_regs.dm))) {
        *pval = s_regs.dm[reg - NODE_REG_DM_START];
        break;
      }
      return VSCP_ERROR_PARAMETER;
  }
  return VSCP_ERROR_SUCCESS;
}

static int
cb_write_reg(vscp_frmw2_firmware_context_t *pctx, uint16_t page, uint32_t reg, uint8_t val)
{
  if (0 != page) {
    return VSCP_ERROR_PARAMETER;
  }
  switch (reg) {
    case NODE_REG_ZONE:
      s_regs.zone = pctx->zone = val;
      display_set_zone(s_regs.zone, s_regs.subzone);
      break;
    case NODE_REG_SUBZONE:
      s_regs.subzone = pctx->subzone = val;
      display_set_zone(s_regs.zone, s_regs.subzone);
      break;
    case NODE_REG_CONTROL:
      s_regs.control = val;
      display_set_control(val);
      break;
    case NODE_REG_SCREEN:
      display_command(DISPLAY_CMD_GOTO, val);
      return VSCP_ERROR_SUCCESS; // Not saved
    case NODE_REG_BRIGHTNESS:
      s_regs.brightness = val;
      display_set_brightness(val);
      break;
    case NODE_REG_RED:
    case NODE_REG_GREEN:
    case NODE_REG_BLUE:
      if (NODE_REG_RED == reg) {
        s_regs.red = val;
      }
      else if (NODE_REG_GREEN == reg) {
        s_regs.green = val;
      }
      else {
        s_regs.blue = val;
      }
      display_set_color(s_regs.red, s_regs.green, s_regs.blue);
      break;
    case NODE_REG_CONTRAST:
      s_regs.contrast = val;
      display_set_contrast(val);
      break;
    case NODE_REG_ALARMS:
      display_command(DISPLAY_CMD_ACK_ALARMS, 0);
      return VSCP_ERROR_SUCCESS;
    case NODE_REG_BUTTON_CODE:
      s_regs.button_code = val;
      break;
    case NODE_REG_STATUS:
    case NODE_REG_SCREENS:
      return VSCP_ERROR_PARAMETER; // Read only
    default:
      if ((reg >= NODE_REG_DM_START) && (reg < NODE_REG_DM_START + sizeof(s_regs.dm))) {
        s_regs.dm[reg - NODE_REG_DM_START] = val;
        break;
      }
      return VSCP_ERROR_PARAMETER;
  }
  regs_changed();
  return VSCP_ERROR_SUCCESS;
}

static int
cb_stdreg_change(vscp_frmw2_firmware_context_t *pctx, uint32_t stdreg)
{
  if (VSCP_STD_REGISTER_USER_ID == stdreg) {
    memcpy(s_regs.user_id, pctx->userId, sizeof(s_regs.user_id));
    regs_changed();
  }
  else if ((VSCP_STD_REGISTER_NICKNAME_ID_LSB == stdreg) || (VSCP_STD_REGISTER_NICKNAME_ID_MSB == stdreg)) {
    s_regs.nickname = pctx->nickname;
    regs_changed();
  }
  return VSCP_ERROR_SUCCESS;
}

static int
cb_restore_defaults(vscp_frmw2_firmware_context_t *pctx)
{
  regs_defaults();
  regs_apply();
  regs_changed();
  return VSCP_ERROR_SUCCESS;
}

static void
cb_enter_bootloader(vscp_frmw2_firmware_context_t *pctx)
{
  // Firmware is updated with OTA from the web interface
}

static void
cb_reset(vscp_frmw2_firmware_context_t *pctx)
{
  s_restart = true;
}

static void
cb_feed_watchdog(vscp_frmw2_firmware_context_t *pctx)
{
}

static const vscp_frmw2_ops_t s_fw_ops = {
  .get_milliseconds          = cb_get_milliseconds,
  .get_timestamp             = cb_get_timestamp,
  .send_event                = cb_send_event,
  .dm_action                 = cb_dm_action,
  .segment_ctrl_heartbeat    = cb_segment_ctrl_heartbeat,
  .report_events_of_interest = cb_report_events_of_interest,
  .set_event_time            = cb_set_event_time,
  .get_ip_addr               = cb_get_ip_addr,
  .read_reg                  = cb_read_reg,
  .write_reg                 = cb_write_reg,
  .stdreg_change             = cb_stdreg_change,
  .restore_defaults          = cb_restore_defaults,
  .enter_bootloader          = cb_enter_bootloader,
  .reset                     = cb_reset,
  .feed_watchdog             = cb_feed_watchdog,
};

// ----------------------------------------------------------------------------
//                                    Task
// ----------------------------------------------------------------------------

static void
node_task(void *arg)
{
  uint32_t ip = 0;
  for (;;) {
    // IPv4 address for the capabilities event, MSB first in the first four bytes
    if (ip != s_ip) {
      ip = s_ip;
      memset(s_fw.ipaddr, 0, sizeof(s_fw.ipaddr));
      memcpy(s_fw.ipaddr, &ip, 4);
    }

    vscp_event_t *pev = NULL;
    if (pdTRUE == xQueueReceive(s_queue, &pev, pdMS_TO_TICKS(LOOP_MS))) {
      vscp_frmw2_work(&s_fw, pev);
      vscp_fwhlp_deleteEvent(&pev);
    }
    else {
      vscp_frmw2_work(&s_fw, NULL); // Heartbeat and capabilities
    }

    // Button click: CLASS1.INFORMATION Button
    // https://grodansparadis.github.io/vscp-doc-spec/#/./class1.information?id=type1
    int click = s_button;
    if (click >= 0) {
      s_button = -1;
      if (s_regs.control & DISPLAY_CTRL_BUTTON_EV) {
        uint8_t data[5] = { 2, s_regs.zone, s_regs.subzone, (uint8_t) click, s_regs.button_code };
        send_event(VSCP_CLASS1_INFORMATION, VSCP_TYPE_INFORMATION_BUTTON, data, sizeof(data));
      }
    }

    // Alarm bit 0 in the standard alarm register while an alarm is shown
    if (display_get_alarms()) {
      s_fw.alarm_status |= 0x01;
    }

    if (s_save_pending && ((millis() - s_save_time) >= SAVE_DELAY_MS)) {
      regs_save();
    }

    if (s_restart) {
      if (s_save_pending) {
        regs_save();
      }
      ESP_LOGI(TAG, "Restarting");
      vTaskDelay(pdMS_TO_TICKS(200)); // Let replies go out
      esp_restart();
    }
  }
}

void
node_set_ip(uint32_t addr)
{
  s_ip = addr;
}

void
node_button(int dbl)
{
  display_command(DISPLAY_CMD_BUTTON, dbl);
  s_button = dbl ? 1 : 0;
}

int
node_post_event(vscp_event_t *pev)
{
  if (NULL == pev) {
    return VSCP_ERROR_INVALID_POINTER;
  }
  if ((NULL == s_queue) || (pdTRUE != xQueueSend(s_queue, &pev, 0))) {
    return VSCP_ERROR_FIFO_FULL;
  }
  return VSCP_ERROR_SUCCESS;
}

void
node_start(const uint8_t *guid)
{
  regs_load();

  memset(&s_fw, 0, sizeof(s_fw));
  s_fw.level                      = VSCP_LEVEL2;
  s_fw.state                      = FRMW2_STATE_NONE;
  s_fw.bEnableErrorReporting      = 1;
  s_fw.bInterestedInAllEvents     = 1;
  s_fw.bDmLevel1Rows              = 1; // Level I (8 byte) rows, as in the MDF
  s_fw.interval_heartbeat         = 60000;
  s_fw.interval_caps              = 60000;
  s_fw.pDm                        = s_regs.dm;
  s_fw.nDmRows                    = NODE_DM_ROWS;
  s_fw.sizeDmRow                  = NODE_DM_ROW_SIZE;
  s_fw.regOffsetDm                = NODE_REG_DM_START;
  s_fw.pageDm                     = 0;
  s_fw.high_end_srv_port          = DEFAULT_VSCP_LINK_PORT;
  s_fw.vscp_major_version         = 1;
  s_fw.vscp_minor_version         = 6;
  s_fw.firmware_major_version     = THIS_FIRMWARE_MAJOR_VERSION;
  s_fw.firmware_minor_version     = THIS_FIRMWARE_MINOR_VERSION;
  s_fw.firmware_sub_minor_version = THIS_FIRMWARE_RELEASE_VERSION;
  s_fw.firmware_device_code       = 0x0003;
  memcpy(s_fw.guid, guid, 16);
  strncpy((char *) s_fw.mdfurl, MDF_URL, sizeof(s_fw.mdfurl) - 1);
  strncpy((char *) s_fw.deviceName, THIS_FIRMWARE_DEVICE_NAME, sizeof(s_fw.deviceName) - 1);
  s_fw.ops = &s_fw_ops;

  s_queue = xQueueCreate(QUEUE_SIZE, sizeof(vscp_event_t *));
  if (VSCP_ERROR_SUCCESS != vscp_frmw2_init(&s_fw)) {
    ESP_LOGE(TAG, "Failed to start the VSCP firmware");
  }
  regs_apply(); // After init, which may reset the context values
  xTaskCreate(node_task, "vscp-node", TASK_STACK, NULL, TASK_PRIORITY, NULL);
}
