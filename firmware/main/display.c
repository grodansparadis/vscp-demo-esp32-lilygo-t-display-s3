/*
  display.c - The display: templates, screens, alarms and messages

  VSCP LilyGO T-Display S3 demo (vscp-demo-esp32-lilygo-t-display-s3)

  See display.h. All state is kept here and protected by one mutex. The
  display task takes the events from its queue, updates the variables,
  alarms and messages, renders the frame (characters and up to eight user
  glyphs) and gives it to the LCD driver, which sends what changed.

  Template markers (see docs/templates.md for the full list):

    {{name}}               Variable value, formatted with its format
    {{name|%.2f}}          ... with a printf format (one number conversion)
    {{name.unit}}          Unit symbol (from the event or the variable)
    {{name.age}}           Seconds since the last update
    {{name.min}} {{name.max}} {{name.count}} {{name.text}} {{name.data[2]}} ...
    {{time}} {{time|%H:%M}} {{date}} {{ip}} {{guid}} {{name}} {{rssi}} ...
    {{param.3}}            Display parameter (CLASS1.DISPLAY type 6)
    {{event.data[3]}}      Data of the event that started the alarm
    {{img:name}}           Inline image (one row high)

  This file is part of the VSCP (https://www.vscp.org)

  The MIT License (MIT)
  Copyright (C) 2026 Ake Hedman, the VSCP project <info@vscp.org>
*/

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <cJSON.h>
#include <esp_app_desc.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <esp_log.h>
#include <esp_random.h>
#include <esp_spiffs.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <lwip/ip4_addr.h>
#include <nvs.h>

#include <vscp-class.h>
#include <vscp-firmware-helper.h>
#include <vscp-type.h>
#include <vscp.h>

#include "battery.h"
#include "charmap.h"
#include "display.h"
#include "lcd.h"
#include "main.h"
#include "vscp-units-table.h"

static const char *TAG = "display";

extern node_persistent_config_t g_persistent;

// Default layout (main/web/default-layout.json, embedded by CMake)
extern const char default_layout_json_start[] asm("_binary_default_layout_json_start");

#define MAX_VARS      32
#define MAX_SCREENS   24
#define MAX_IMAGES    16
#define MAX_ALARMS    8
#define MAX_PARAMS    16
#define MAX_OVERLAYS  4
#define MAX_WIDGETS   6 // Per screen (at most LCD_MAX_SHAPES)
#define MAX_LEVELS    4 // Colour levels of a bar or gauge
#define MAX_MAP       8
#define MAX_FRAMES    8
#define NAME_LEN      16
#define DATA_MAX      32
#define ROW_TEXT_MAX      256 // Expanded row text (UTF-8 bytes)
#define LINE_CPS      128 // Code points of a row
#define TEMPLATE_MAX  200 // Template of a row
#define MSG_TEXT_MAX  256

#define TICK_MS        40
#define QUEUE_LEN      32
#define TASK_STACK     6144
#define TASK_PRIO      4
#define LCD_RETRY_MS   5000

#define NVS_NAMESPACE  "display"
#define NVS_KEY_HWCFG  "hwcfg"

#define DEFAULT_TZ "CET-1CEST,M3.5.0,M10.5.0/3"

typedef enum { ALIGN_LEFT = 0, ALIGN_CENTER, ALIGN_RIGHT } align_t;
typedef enum { SCROLL_OFF = 0, SCROLL_AUTO, SCROLL_ALWAYS } scroll_t;

typedef enum {
  VK_AUTO = 0, // Measurement value for measurement events, else data[offset]
  VK_MEAS,
  VK_U8,
  VK_I8,
  VK_U16,
  VK_I16,
  VK_U32,
  VK_I32,
  VK_FLOAT,
  VK_DOUBLE,
  VK_TEXT,
  VK_COUNT,
  VK_BIT,
  VK_TYPE,
} var_kind_t;

static const char *const s_kind_names[] = { "auto", "measurement", "uint8", "int8",  "uint16", "int16", "uint32",
                                            "int32", "float",      "double", "text", "count",  "bit",   "type" };

// Event filter. -1 = any
typedef struct {
  int32_t vclass;
  int32_t vtype;
  int16_t index;
  int16_t zone;
  int16_t subzone;
  bool has_guid;
  uint8_t guid[16];
} ev_filter_t;

// An event as the display looks at it: Level I events sent as Level II
// (class 512-1023) have the GUID moved out of the data
typedef struct {
  uint16_t vclass;
  uint16_t vtype;
  uint8_t guid[16];
  uint16_t size;
  uint8_t data[DATA_MAX];
  int16_t index;
  int16_t zone;
  int16_t subzone;
  bool meas;      // A measurement
  bool meas_ok;   // value is valid
  double value;   // Measurement value
  int unit;       // Measurement unit
  char text[64];  // CLASS2.MEASUREMENT_STR text
  int64_t time_ms;
} evsnap_t;

typedef struct {
  double value;
  char text[12];
} map_entry_t;

typedef struct {
  char name[NAME_LEN];
  ev_filter_t f;
  var_kind_t kind;
  uint8_t offset;
  uint8_t bit;
  double scale;
  double add;
  char format[16];
  char unit[12];
  uint32_t stale_s;
  char stale_text[12];
  uint8_t nmap;
  map_entry_t map[MAX_MAP];

  // State
  bool valid;
  double value;
  double min;
  double max;
  char text[64];
  int unit_code;
  uint16_t mtype;
  uint32_t count;
  int64_t last_ms;
  evsnap_t ev;
} var_t;

typedef struct {
  char name[NAME_LEN];
  uint8_t w; // Cells
  uint8_t h;
  uint8_t nframes;
  uint16_t interval; // ms between frames
  uint32_t ch;       // Character it replaces (glyphs), 0 none
  uint8_t *bits;     // [frame][cy][row 0-7][cx], 5 bits each
} image_t;

typedef struct {
  char *text[LCD_MAX_ROWS];
  uint8_t align[LCD_MAX_ROWS];
  uint8_t scroll[LCD_MAX_ROWS];
  uint32_t color[LCD_MAX_ROWS]; // Text colour 0xRRGGBB, or LCD_ROW_DEFAULT
  uint8_t n;
} lines_t;

// Graphics on a screen (lcd.h shapes), in an area of cells
typedef enum { WT_RECT = 0, WT_BAR, WT_GAUGE, WT_CHART } widget_type_t;
static const char *const s_widget_names[] = { "rect", "bar", "gauge", "chart" };

// Screen transitions: lcd_trans_t, then "random"
static const char *const s_trans_names[] = { "none",  "fade",  "slide",  "slide-up", "cover",
                                             "wipe",  "iris",  "blinds", "dissolve", "random" };
#define TRANS_RANDOM LCD_TRANS_COUNT

// Values of the node itself a widget can show instead of a variable
enum { WB_NONE = 0, WB_RSSI, WB_BATTERY, WB_HEAP };
static const char *const s_widget_builtins[] = { "", "rssi", "battery", "heap" };

typedef struct {
  uint8_t type; // widget_type_t
  uint8_t x, y, w, h;
  int8_t var; // Variable, -1 none
  bool has_color;
  uint8_t r, g, b;
  bool fill;      // Rect: filled. Chart: area under the line
  bool vertical;  // Bar: upwards
  uint8_t radius; // Rect
  bool has_min, has_max;
  double min, max;
  uint8_t nlevels;
  struct {
    double from;
    uint8_t r, g, b;
  } levels[MAX_LEVELS];
  // Chart: one point a period, points over the width
  uint32_t period_s;
  uint8_t points;
  float *hist; // points - 1 values (NAN = no value), the newest last
  uint8_t nhist;
  int64_t last_sample;
  uint8_t builtin; // WB_*, when var < 0
} widget_t;

typedef struct {
  uint8_t img;
  int8_t x;
  int8_t y;
} overlay_t;

typedef struct {
  char name[NAME_LEN];
  bool enabled;
  uint16_t duration; // s
  bool big;
  bool require;
  bool has_color;
  uint8_t r, g, b;
  lines_t lines;
  uint8_t noverlays;
  overlay_t ov[MAX_OVERLAYS];
  uint8_t nwidgets;
  widget_t widgets[MAX_WIDGETS];
  uint32_t uses; // Bit per variable the templates and widgets use
  int8_t trans;  // How the screen comes in: lcd_trans_t, TRANS_RANDOM, -1 = the layout's
} screen_t;

typedef struct {
  char name[NAME_LEN];
  ev_filter_t f;
  int32_t clear_class;
  int32_t clear_type;
  lines_t lines;
  bool has_color;
  uint8_t r, g, b;
  uint16_t blink_ms;
  uint8_t blink_mode; // Bit 0 backlight, bit 1 display
  uint32_t timeout_s;
  // State
  bool active;
  int64_t since;
  uint32_t count;
  evsnap_t ev;
} alarm_t;

typedef struct {
  uint16_t scroll_ms;
  uint16_t scroll_delay_ms;
  uint8_t scroll_gap;
  uint16_t message_s;
  char stale_text[12];
  uint8_t trans;     // Screen transition: lcd_trans_t or TRANS_RANDOM
  uint16_t trans_ms; // Its duration
  uint8_t nvars;
  var_t vars[MAX_VARS];
  uint8_t nimages;
  image_t images[MAX_IMAGES];
  uint8_t nscreens;
  screen_t screens[MAX_SCREENS];
  uint8_t nalarms;
  alarm_t alarms[MAX_ALARMS];
} layout_t;

typedef struct {
  lcd_config_t lcd;
  charset_t charset;
  char tz[64];
} hwcfg_t;

typedef enum { MSG_NONE = 0, MSG_CELLS, MSG_TEXT } msg_kind_t;

// Everything below is protected by s_lock
static SemaphoreHandle_t s_lock;
static QueueHandle_t s_queue;
static layout_t *s_layout;
static char *s_layout_src; // JSON the layout was made from
static hwcfg_t s_hw;
static bool s_hw_changed;

static struct {
  uint8_t ctrl;
  uint8_t brightness;
  uint8_t r, g, b; // Default backlight colour
  uint8_t contrast;
  uint8_t zone, subzone;
  bool on_cmd;
  bool bl_cmd;

  display_mode_t mode;
  int screen;
  int64_t screen_since;
  bool screen_changed;

  // Screen transition to play, and the last one played (for the web page)
  bool trans_pending;
  int8_t trans_dir;
  uint8_t trans_last;
  int8_t trans_last_dir;
  uint32_t trans_seq;

  // Message (CLASS1.DISPLAY)
  msg_kind_t msg_kind;
  bool msg_visible;
  int64_t msg_since;
  uint16_t msg_time_s; // 0 = layout default
  uint16_t msg_cells[LCD_MAX_ROWS][LCD_MAX_COLS];
  uint16_t pend_cells[LCD_MAX_ROWS][LCD_MAX_COLS];
  char msg_text[MSG_TEXT_MAX];
  char msg_raw[MSG_TEXT_MAX]; // Bytes of CLASS1.DISPLAY Show text events
  size_t msg_raw_len;
  uint8_t cur_row, cur_col;

  // Set LED (CLASS1.DISPLAY type 48) drives the backlight
  uint8_t led_mode; // 0 off, 1 on, 2 blink
  uint16_t led_on_ms, led_off_ms;
  int64_t led_since;
  // Set colour (CLASS1.DISPLAY type 49)
  bool color_override;
  uint8_t ovr_r, ovr_g, ovr_b;

  struct {
    bool valid;
    double value;
    char text[16];
  } params[MAX_PARAMS];

  bool status_on;
  uint8_t qr[LCD_QR_MAX * LCD_QR_MAX]; // QR code beside the status
  int qr_size;
  bool qr_changed;
  char status[2][LCD_MAX_COLS + 1];

  uint32_t ip;
  uint32_t dropped;

  // Frame
  uint8_t cells[LCD_MAX_ROWS * LCD_MAX_COLS];
  uint32_t rowc[LCD_MAX_ROWS]; // Text colour of the rows
  lcd_shape_t shapes[LCD_MAX_SHAPES];
  uint8_t nshapes;
  uint8_t glyphs[LCD_GLYPHS][8];
  uint8_t nglyphs;
  bool lcd_on;
  bool bl_on;
  uint8_t bl_r, bl_g, bl_b;
} s;

static int64_t
now_ms(void)
{
  return esp_timer_get_time() / 1000;
}

static bool
time_is_set(void)
{
  return time(NULL) > 1600000000;
}

static void
lock(void)
{
  xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void
unlock(void)
{
  xSemaphoreGive(s_lock);
}

// ============================================================================
//                                 Events
// ============================================================================

static bool
is_meas_class(uint16_t c)
{
  return (VSCP_CLASS1_MEASUREMENT == c) || (VSCP_CLASS1_DATA == c) || (VSCP_CLASS1_MEASUREMENT32 == c) ||
         (VSCP_CLASS1_MEASUREMENT64 == c) || (VSCP_CLASS1_MEASUREZONE == c) || (VSCP_CLASS1_SETVALUEZONE == c) ||
         (VSCP_CLASS2_MEASUREMENT_STR == c) || (VSCP_CLASS2_MEASUREMENT_FLOAT == c);
}

static double
read_be(const uint8_t *p, int n, bool sign)
{
  uint64_t v = 0;
  for (int i = 0; i < n; i++) {
    v = (v << 8) | p[i];
  }
  if (sign && (n < 8) && (v & (1ull << (8 * n - 1)))) {
    v |= ~0ull << (8 * n);
  }
  return sign ? (double) (int64_t) v : (double) v;
}

static void
make_snap(evsnap_t *v, const vscp_event_t *pev)
{
  memset(v, 0, sizeof(*v));
  v->vclass          = pev->vscp_class;
  v->vtype           = pev->vscp_type;
  v->time_ms         = now_ms();
  const uint8_t *d   = pev->pdata;
  uint16_t size      = (NULL != d) ? pev->sizeData : 0;
  memcpy(v->guid, pev->GUID, 16);

  // Level I events sent on Level II: the GUID is first in the data
  if ((pev->vscp_class >= 512) && (pev->vscp_class < 1024)) {
    v->vclass -= 512;
    if (size >= 16) {
      memcpy(v->guid, d, 16);
      d += 16;
      size -= 16;
    }
    else {
      size = 0;
    }
  }

  v->size = (size > DATA_MAX) ? DATA_MAX : size;
  if (v->size) {
    memcpy(v->data, d, v->size);
  }

  v->index = v->zone = v->subzone = -1;
  v->meas                         = is_meas_class(v->vclass);
  v->unit                         = 0;

  // The event as a Level I event (the GUID moved out of the data) for the
  // vscp-firmware helpers
  vscp_event_t lev = *pev;
  lev.vscp_class   = v->vclass;
  lev.pdata        = (uint8_t *) d;
  lev.sizeData     = size;

  switch (v->vclass) {
    case VSCP_CLASS1_MEASUREMENT:
    case VSCP_CLASS1_DATA:
      if (size >= 1) {
        v->index = vscp_fwhlp_getMeasurementSensorIndex(&lev);
        v->unit  = VSCP_DATACODING_UNIT(d[0]);
      }
      break;
    case VSCP_CLASS1_MEASUREMENT32:
    case VSCP_CLASS1_MEASUREMENT64:
      break;
    case VSCP_CLASS1_MEASUREZONE:
    case VSCP_CLASS1_SETVALUEZONE:
      // Index, zone, subzone and the data coding byte
      if (size >= 4) {
        v->index   = vscp_fwhlp_getMeasurementSensorIndex(&lev);
        v->zone    = vscp_fwhlp_getMeasurementZone(&lev);
        v->subzone = vscp_fwhlp_getMeasurementSubZone(&lev);
        v->unit    = VSCP_DATACODING_UNIT(d[3]);
      }
      break;
    case VSCP_CLASS2_MEASUREMENT_STR:
    case VSCP_CLASS2_MEASUREMENT_FLOAT:
      if (size >= 4) {
        v->index   = d[0];
        v->zone    = d[1];
        v->subzone = d[2];
        v->unit    = d[3];
      }
      break;
    default:
      // Most CLASS1 events: index, zone, subzone first
      if (size >= 1) {
        v->index = d[0];
      }
      if (size >= 2) {
        v->zone = d[1];
      }
      if (size >= 3) {
        v->subzone = d[2];
      }
      break;
  }

  if (!v->meas) {
    return;
  }

  // Measurement value
  if (VSCP_CLASS1_MEASUREMENT32 == v->vclass) {
    if (size >= 4) {
      uint32_t u = (uint32_t) read_be(d, 4, false);
      float f;
      memcpy(&f, &u, 4);
      v->value   = f;
      v->meas_ok = true;
    }
    return;
  }
  if (VSCP_CLASS2_MEASUREMENT_STR == v->vclass) {
    size_t n = (size > 4) ? (size - 4) : 0;
    if (n >= sizeof(v->text)) {
      n = sizeof(v->text) - 1;
    }
    memcpy(v->text, d + 4, n);
    v->text[n] = '\0';
  }

  double val = 0;
  if ((size > 0) && (0 == vscp_fwhlp_getMeasurementAsDouble(&val, &lev))) {
    v->value   = val;
    v->meas_ok = true;
  }
}

static bool
filter_match(const ev_filter_t *f, const evsnap_t *v)
{
  if ((f->vclass >= 0) && (f->vclass != v->vclass)) {
    return false;
  }
  if ((f->vtype >= 0) && (f->vtype != v->vtype)) {
    return false;
  }
  if ((f->index >= 0) && (f->index != v->index)) {
    return false;
  }
  if ((f->zone >= 0) && (f->zone != v->zone)) {
    return false;
  }
  if ((f->subzone >= 0) && (f->subzone != v->subzone)) {
    return false;
  }
  if (f->has_guid && (0 != memcmp(f->guid, v->guid, 16))) {
    return false;
  }
  return true;
}

static const char *
unit_symbol(uint16_t mtype, int unit)
{
  for (size_t i = 0; i < sizeof(vscp_unit_symbols) / sizeof(vscp_unit_symbols[0]); i++) {
    if ((vscp_unit_symbols[i].type == mtype) && (vscp_unit_symbols[i].unit == unit)) {
      return vscp_unit_symbols[i].symbol;
    }
  }
  return "";
}

static void
var_update(var_t *var, const evsnap_t *v)
{
  double raw   = 0;
  bool ok      = true;
  const int o  = var->offset;
  const int sz = v->size;
  var_kind_t k = var->kind;

  if (VK_AUTO == k) {
    k = v->meas ? VK_MEAS : VK_U8;
  }

  var->text[0] = '\0';
  switch (k) {
    case VK_MEAS:
      ok  = v->meas_ok;
      raw = v->value;
      if (v->text[0]) {
        strlcpy(var->text, v->text, sizeof(var->text));
      }
      var->unit_code = v->unit;
      var->mtype     = v->vtype;
      break;
    case VK_U8:
    case VK_I8:
      ok  = (o + 1 <= sz);
      raw = ok ? read_be(v->data + o, 1, VK_I8 == k) : 0;
      break;
    case VK_U16:
    case VK_I16:
      ok  = (o + 2 <= sz);
      raw = ok ? read_be(v->data + o, 2, VK_I16 == k) : 0;
      break;
    case VK_U32:
    case VK_I32:
      ok  = (o + 4 <= sz);
      raw = ok ? read_be(v->data + o, 4, VK_I32 == k) : 0;
      break;
    case VK_FLOAT:
      ok = (o + 4 <= sz);
      if (ok) {
        uint32_t u = (uint32_t) read_be(v->data + o, 4, false);
        float f;
        memcpy(&f, &u, 4);
        raw = f;
      }
      break;
    case VK_DOUBLE:
      ok = (o + 8 <= sz);
      if (ok) {
        uint64_t u = 0;
        for (int i = 0; i < 8; i++) {
          u = (u << 8) | v->data[o + i];
        }
        double d;
        memcpy(&d, &u, 8);
        raw = d;
      }
      break;
    case VK_TEXT: {
      // Data from the offset as Latin-1 text
      size_t n = 0;
      for (int i = o; (i < sz) && v->data[i]; i++) {
        n += utf8_put(var->text + n, sizeof(var->text) - 1 - n, v->data[i]);
      }
      var->text[n] = '\0';
      raw          = 0;
    } break;
    case VK_COUNT:
      raw = var->count + 1;
      break;
    case VK_BIT:
      ok  = (o + 1 <= sz);
      raw = ok ? ((v->data[o] >> (var->bit & 7)) & 1) : 0;
      break;
    case VK_TYPE:
      raw = v->vtype;
      break;
    default:
      break;
  }

  var->count++;
  var->ev      = *v;
  var->last_ms = v->time_ms;
  if (!ok) {
    return; // Counted, but the value is kept
  }
  double val = (VK_COUNT == k) ? raw : raw * var->scale + var->add;
  if (!var->valid) {
    var->min = var->max = val;
  }
  if (val < var->min) {
    var->min = val;
  }
  if (val > var->max) {
    var->max = val;
  }
  var->value = val;
  var->valid = true;
}

static bool
var_fresh(const var_t *var, int64_t now)
{
  return var->valid && (!var->stale_s || ((now - var->last_ms) <= (int64_t) var->stale_s * 1000));
}

// ============================================================================
//                              Formatting
// ============================================================================

// A printf format with exactly one number conversion: flags, width, precision
// and d i u x X o e E f F g G. Anything else is not used (a template must not
// be able to read memory with %s or %n).
static bool
fmt_number(char *out, size_t size, const char *fmt, double v)
{
  char f[24];
  size_t n         = 0;
  int conversions  = 0;
  char conv        = 0;
  const char *p    = fmt;
  while (*p && (n < sizeof(f) - 3)) {
    if ('%' != *p) {
      f[n++] = *p++;
      continue;
    }
    if ('%' == p[1]) {
      f[n++] = *p++;
      f[n++] = *p++;
      continue;
    }
    if (++conversions > 1) {
      return false;
    }
    f[n++] = *p++;
    while (*p && strchr("-+ 0#", *p) && (n < sizeof(f) - 3)) {
      f[n++] = *p++;
    }
    for (int i = 0; (i < 2) && isdigit((unsigned char) *p) && (n < sizeof(f) - 3); i++) {
      f[n++] = *p++;
    }
    if ('.' == *p) {
      f[n++] = *p++;
      for (int i = 0; (i < 2) && isdigit((unsigned char) *p) && (n < sizeof(f) - 3); i++) {
        f[n++] = *p++;
      }
    }
    if (!*p || !strchr("diuxXoeEfFgG", *p)) {
      return false;
    }
    conv = *p;
    if (strchr("diuxXo", conv)) {
      f[n++] = 'l';
      f[n++] = 'l';
    }
    f[n++] = *p++;
  }
  if (*p || (1 != conversions)) {
    return false;
  }
  f[n] = '\0';
  if (strchr("diuxXo", conv)) {
    snprintf(out, size, f, (long long) llround(v));
  }
  else {
    snprintf(out, size, f, v);
  }
  return true;
}

// Text of CLASS1.DISPLAY Show text events: UTF-8, where a character may be
// split over two events (an incomplete one at the end waits for the next
// event). Bytes that are not UTF-8 are taken as Latin-1.
static void
raw_text_to_utf8(char *out, size_t size, const uint8_t *raw, size_t len)
{
  size_t n = 0;
  size_t i = 0;
  while ((i < len) && (n + 1 < size)) {
    uint8_t b = raw[i];
    int follow = (0xC0 == (b & 0xE0)) ? 1 : (0xE0 == (b & 0xF0)) ? 2 : (0xF0 == (b & 0xF8)) ? 3 : 0;
    if ((b >= 0x80) && (follow > 0)) {
      int k = 1;
      while ((k <= follow) && (i + k < len) && (0x80 == (raw[i + k] & 0xC0))) {
        k++;
      }
      if (k > follow) { // Complete and valid
        if (n + follow + 1 >= size) {
          break;
        }
        memcpy(out + n, raw + i, follow + 1);
        n += follow + 1;
        i += follow + 1;
        continue;
      }
      if (i + k == len) {
        break; // The rest comes in the next event
      }
    }
    if (b < 0x80) {
      out[n++] = (char) b;
    }
    else {
      size_t w = utf8_put(out + n, size - 1 - n, b); // Latin-1
      if (0 == w) {
        break;
      }
      n += w;
    }
    i++;
  }
  out[n] = '\0';
}

// A printf format with one %s (flags -, width, precision)
static bool
fmt_string(char *out, size_t size, const char *fmt, const char *str)
{
  const char *p = strchr(fmt, '%');
  if (NULL == p) {
    return false;
  }
  const char *q = p + 1;
  if ('-' == *q) {
    q++;
  }
  for (int i = 0; (i < 2) && isdigit((unsigned char) *q); i++) {
    q++;
  }
  if ('.' == *q) {
    q++;
    for (int i = 0; (i < 2) && isdigit((unsigned char) *q); i++) {
      q++;
    }
  }
  if (('s' != *q) || strchr(q + 1, '%') || (strchr(fmt, '%') != p)) {
    return false;
  }
  snprintf(out, size, fmt, str);
  return true;
}

static void
put_str(char *out, size_t size, const char *fmt, const char *str)
{
  if ((NULL == fmt) || !*fmt || !fmt_string(out, size, fmt, str)) {
    strlcpy(out, str, size);
  }
}

static void
put_num(char *out, size_t size, const char *fmt, const char *deffmt, double v)
{
  if ((NULL != fmt) && *fmt && fmt_number(out, size, fmt, v)) {
    return;
  }
  if ((NULL != deffmt) && *deffmt && fmt_number(out, size, deffmt, v)) {
    return;
  }
  snprintf(out, size, "%g", v);
}

static void
put_time(char *out, size_t size, const char *fmt, const char *deffmt, time_t t)
{
  if (!time_is_set()) {
    strlcpy(out, "--:--", size);
    return;
  }
  struct tm tm;
  localtime_r(&t, &tm);
  if (0 == strftime(out, size, ((NULL != fmt) && *fmt) ? fmt : deffmt, &tm)) {
    out[0] = '\0';
  }
}

static var_t *
find_var(const char *name, int *pidx)
{
  for (int i = 0; i < s_layout->nvars; i++) {
    if (0 == strcmp(s_layout->vars[i].name, name)) {
      if (pidx) {
        *pidx = i;
      }
      return &s_layout->vars[i];
    }
  }
  return NULL;
}

static int
find_image(const char *name)
{
  for (int i = 0; i < s_layout->nimages; i++) {
    if (0 == strcmp(s_layout->images[i].name, name)) {
      return i;
    }
  }
  return -1;
}

// "data[3]" -> 3, else -1
static int
data_index(const char *field)
{
  if (0 != strncmp(field, "data[", 5)) {
    return -1;
  }
  int i = atoi(field + 5);
  return ((i >= 0) && (i < DATA_MAX)) ? i : -1;
}

// Fields of an event snapshot ({{event.x}} and {{var.x}})
static bool
put_event_field(char *out, size_t size, const evsnap_t *ev, const char *field, const char *fmt)
{
  int di = data_index(field);
  if (di >= 0) {
    if (di < ev->size) {
      put_num(out, size, fmt, "%d", ev->data[di]);
    }
    else {
      out[0] = '\0';
    }
    return true;
  }
  if (0 == strcmp(field, "class")) {
    put_num(out, size, fmt, "%d", ev->vclass);
  }
  else if (0 == strcmp(field, "type")) {
    put_num(out, size, fmt, "%d", ev->vtype);
  }
  else if (0 == strcmp(field, "index")) {
    put_num(out, size, fmt, "%d", ev->index);
  }
  else if (0 == strcmp(field, "zone")) {
    put_num(out, size, fmt, "%d", ev->zone);
  }
  else if (0 == strcmp(field, "subzone")) {
    put_num(out, size, fmt, "%d", ev->subzone);
  }
  else if (0 == strcmp(field, "size")) {
    put_num(out, size, fmt, "%d", ev->size);
  }
  else if (0 == strcmp(field, "guid")) {
    char g[48];
    vscp_fwhlp_writeGuidToString(g, ev->guid);
    put_str(out, size, fmt, g);
  }
  else if (0 == strcmp(field, "nickname")) {
    put_num(out, size, fmt, "%d", ev->guid[15]);
  }
  else if (0 == strcmp(field, "time")) {
    time_t t = time(NULL) - (time_t) ((now_ms() - ev->time_ms) / 1000);
    put_time(out, size, fmt, "%H:%M:%S", t);
  }
  else if (0 == strcmp(field, "age")) {
    put_num(out, size, fmt, "%d", (double) ((now_ms() - ev->time_ms) / 1000));
  }
  else {
    return false;
  }
  return true;
}

static void
format_var(char *out, size_t size, const var_t *var, const char *fmt)
{
  if (!var_fresh(var, now_ms())) {
    strlcpy(out, var->stale_text[0] ? var->stale_text : s_layout->stale_text, size);
    return;
  }
  if (var->nmap) {
    for (int i = 0; i < var->nmap; i++) {
      if (fabs(var->map[i].value - var->value) < 1e-9) {
        put_str(out, size, fmt, var->map[i].text);
        return;
      }
    }
  }
  if (var->text[0] && ((VK_TEXT == var->kind) || ((NULL == fmt) || !*fmt))) {
    put_str(out, size, fmt, var->text);
    return;
  }
  const char *deffmt = var->format[0] ? var->format : NULL;
  if (NULL == deffmt) {
    var_kind_t k = var->kind;
    bool real    = (VK_MEAS == k) || (VK_FLOAT == k) || (VK_DOUBLE == k) || ((VK_AUTO == k) && var->ev.meas) ||
                (var->scale != 1.0) || (floor(var->add) != var->add);
    deffmt = real ? "%.1f" : "%d";
  }
  put_num(out, size, fmt, deffmt, var->value);
}

static void
var_field(char *out, size_t size, const var_t *var, const char *field, const char *fmt)
{
  int64_t now = now_ms();
  if (!*field || (0 == strcmp(field, "value"))) {
    format_var(out, size, var, fmt);
  }
  else if (0 == strcmp(field, "raw")) {
    put_num(out, size, fmt, "%g", var->value);
  }
  else if (0 == strcmp(field, "unit")) {
    put_str(out, size, fmt, var->unit[0] ? var->unit : (var->ev.meas ? unit_symbol(var->mtype, var->unit_code) : ""));
  }
  else if (0 == strcmp(field, "min")) {
    put_num(out, size, fmt, var->format[0] ? var->format : "%.1f", var->min);
  }
  else if (0 == strcmp(field, "max")) {
    put_num(out, size, fmt, var->format[0] ? var->format : "%.1f", var->max);
  }
  else if (0 == strcmp(field, "count")) {
    put_num(out, size, fmt, "%d", var->count);
  }
  else if (0 == strcmp(field, "age")) {
    if (var->count) {
      put_num(out, size, fmt, "%d", (double) ((now - var->last_ms) / 1000));
    }
    else {
      strlcpy(out, s_layout->stale_text, size);
    }
  }
  else if (0 == strcmp(field, "text")) {
    put_str(out, size, fmt, var->text);
  }
  else if (0 == strcmp(field, "name")) {
    put_str(out, size, fmt, var->name);
  }
  else if (0 == strcmp(field, "valid")) {
    put_num(out, size, fmt, "%d", var_fresh(var, now) ? 1 : 0);
  }
  else if (!var->count || !put_event_field(out, size, &var->ev, field, fmt)) {
    out[0] = '\0';
  }
}

// ============================================================================
//                                Templates
// ============================================================================

static const char *
node_ip_str(char *buf, size_t size)
{
  if (!s.ip) {
    strlcpy(buf, "No IP", size);
  }
  else {
    esp_ip4_addr_t a = { .addr = s.ip };
    snprintf(buf, size, IPSTR, IP2STR(&a));
  }
  return buf;
}

static int s_screen_count_enabled(void);

// One marker: key (name, name.field, glyph/img reference) and format
static void
expand_marker(char *out, size_t size, const char *key, const char *fmt, const alarm_t *alarm)
{
  char name[40];
  const char *field = "";
  out[0]            = '\0';

  // Inline image: {{img:name}} -> private use code points, one per cell
  if ((0 == strncmp(key, "img:", 4)) || (0 == strncmp(key, "glyph:", 6)) || (0 == strncmp(key, "icon:", 5))) {
    int img = find_image(strchr(key, ':') + 1);
    if (img >= 0) {
      size_t n = 0;
      for (int cx = 0; cx < s_layout->images[img].w; cx++) {
        n += utf8_put(out + n, size - 1 - n, CHARMAP_PUA_BASE + (img << 4) + cx);
      }
      out[n] = '\0';
    }
    return;
  }

  strlcpy(name, key, sizeof(name));
  char *dot = strchr(name, '.');
  if (dot) {
    *dot  = '\0';
    field = dot + 1;
  }

  int64_t now = now_ms();
  char tmp[48];

  if (0 == strcmp(name, "event") || 0 == strcmp(name, "alarm")) {
    if (NULL == alarm) {
      return;
    }
    if ((0 == strcmp(name, "alarm")) && (!*field || (0 == strcmp(field, "name")))) {
      put_str(out, size, fmt, alarm->name);
    }
    else if (0 == strcmp(field, "count")) {
      put_num(out, size, fmt, "%d", alarm->count);
    }
    else if ((0 == strcmp(field, "value")) || !*field) {
      if (alarm->ev.meas_ok) {
        put_num(out, size, fmt, "%.1f", alarm->ev.value);
      }
    }
    else if (0 == strcmp(field, "unit")) {
      put_str(out, size, fmt, alarm->ev.meas ? unit_symbol(alarm->ev.vtype, alarm->ev.unit) : "");
    }
    else {
      put_event_field(out, size, &alarm->ev, field, fmt);
    }
    return;
  }

  if (0 == strcmp(name, "param")) {
    int i = atoi(field);
    if ((i >= 0) && (i < MAX_PARAMS) && s.params[i].valid) {
      if (s.params[i].text[0]) {
        put_str(out, size, fmt, s.params[i].text);
      }
      else {
        put_num(out, size, fmt, "%g", s.params[i].value);
      }
    }
    return;
  }

  int vi;
  var_t *var = find_var(name, &vi);
  if (NULL != var) {
    var_field(out, size, var, field, fmt);
    return;
  }

  // Built in values
  if (0 == strcmp(name, "time")) {
    put_time(out, size, fmt, "%H:%M:%S", time(NULL));
  }
  else if (0 == strcmp(name, "date")) {
    put_time(out, size, fmt, "%Y-%m-%d", time(NULL));
  }
  else if (0 == strcmp(name, "datetime")) {
    put_time(out, size, fmt, "%Y-%m-%d %H:%M", time(NULL));
  }
  else if (0 == strcmp(name, "ip")) {
    put_str(out, size, fmt, node_ip_str(tmp, sizeof(tmp)));
  }
  else if (0 == strcmp(name, "guid")) {
    vscp_fwhlp_writeGuidToString(tmp, g_persistent.guid);
    put_str(out, size, fmt, tmp);
  }
  else if (0 == strcmp(name, "name")) {
    put_str(out, size, fmt, g_persistent.nodeName);
  }
  else if ((0 == strcmp(name, "rssi")) || (0 == strcmp(name, "ssid"))) {
    wifi_ap_record_t ap;
    if (ESP_OK == esp_wifi_sta_get_ap_info(&ap)) {
      if ('r' == name[0]) {
        put_num(out, size, fmt, "%d", ap.rssi);
      }
      else {
        put_str(out, size, fmt, (const char *) ap.ssid);
      }
    }
  }
  else if (0 == strcmp(name, "uptime")) {
    int64_t sec = now / 1000;
    if ((NULL != fmt) && *fmt) {
      put_num(out, size, fmt, "%d", (double) sec);
    }
    else {
      snprintf(out, size, "%dd %02d:%02d", (int) (sec / 86400), (int) ((sec / 3600) % 24), (int) ((sec / 60) % 60));
    }
  }
  else if (0 == strcmp(name, "battery")) {
    float v = battery_volts();
    if (v >= 0) {
      put_num(out, size, fmt, "%.2f", v);
    }
  }
  else if (0 == strcmp(name, "heap")) {
    put_num(out, size, fmt, "%d", (double) (esp_get_free_heap_size() / 1024));
  }
  else if (0 == strcmp(name, "version")) {
    put_str(out, size, fmt, esp_app_get_description()->version);
  }
  else if (0 == strcmp(name, "zone")) {
    put_num(out, size, fmt, "%d", s.zone);
  }
  else if (0 == strcmp(name, "subzone")) {
    put_num(out, size, fmt, "%d", s.subzone);
  }
  else if (0 == strcmp(name, "screen")) {
    if (0 == strcmp(field, "name")) {
      if ((s.screen >= 0) && (s.screen < s_layout->nscreens)) {
        put_str(out, size, fmt, s_layout->screens[s.screen].name);
      }
    }
    else {
      put_num(out, size, fmt, "%d", s.screen + 1);
    }
  }
  else if (0 == strcmp(name, "screens")) {
    put_num(out, size, fmt, "%d", s_screen_count_enabled());
  }
  else if (0 == strcmp(name, "alarms")) {
    int n = 0;
    for (int i = 0; i < s_layout->nalarms; i++) {
      n += s_layout->alarms[i].active ? 1 : 0;
    }
    put_num(out, size, fmt, "%d", n);
  }
  else {
    // Unknown: shown as it is, so a typo is visible
    snprintf(out, size, "?%s", key);
  }
}

// Expand all markers of a template into out (UTF-8)
static void
expand(char *out, size_t size, const char *tpl, const alarm_t *alarm)
{
  size_t n = 0;
  if (NULL == tpl) {
    out[0] = '\0';
    return;
  }
  while (*tpl && (n < size - 1)) {
    if (('{' == tpl[0]) && ('{' == tpl[1])) {
      const char *end = strstr(tpl + 2, "}}");
      if (NULL == end) {
        break;
      }
      char marker[64];
      size_t len = end - (tpl + 2);
      if (len >= sizeof(marker)) {
        len = sizeof(marker) - 1;
      }
      memcpy(marker, tpl + 2, len);
      marker[len] = '\0';

      // Trim, split at '|'
      char *key = marker;
      while (isspace((unsigned char) *key)) {
        key++;
      }
      char *fmt  = strchr(key, '|');
      if (fmt) {
        *fmt++ = '\0';
      }
      char *e = key + strlen(key);
      while ((e > key) && isspace((unsigned char) e[-1])) {
        *--e = '\0';
      }

      char val[96];
      expand_marker(val, sizeof(val), key, fmt, alarm);
      n += strlcpy(out + n, val, size - n);
      if (n >= size) {
        n = size - 1;
      }
      tpl = end + 2;
    }
    else {
      out[n++] = *tpl++;
    }
  }
  out[n] = '\0';
}

// Bit per variable a template uses
static uint32_t
template_uses(const layout_t *lay, const char *tpl)
{
  uint32_t uses = 0;
  while (tpl && (tpl = strstr(tpl, "{{"))) {
    tpl += 2;
    while (isspace((unsigned char) *tpl)) {
      tpl++;
    }
    for (int i = 0; i < lay->nvars; i++) {
      size_t len = strlen(lay->vars[i].name);
      if ((0 == strncmp(tpl, lay->vars[i].name, len)) && strchr(".|} ", tpl[len])) {
        uses |= 1u << i;
      }
    }
  }
  return uses;
}

// ============================================================================
//                                Rendering
// ============================================================================

static uint8_t
glyph_code(const uint8_t rows[8])
{
  for (int i = 0; i < s.nglyphs; i++) {
    if (0 == memcmp(s.glyphs[i], rows, 8)) {
      return LCD_GLYPH_BASE + i;
    }
  }
  if (s.nglyphs >= LCD_GLYPHS) {
    return '?'; // All eight in use
  }
  memcpy(s.glyphs[s.nglyphs], rows, 8);
  return LCD_GLYPH_BASE + s.nglyphs++;
}

static const uint8_t *
image_cell(const image_t *img, int frame, int cx, int cy)
{
  static uint8_t rows[8];
  for (int r = 0; r < 8; r++) {
    rows[r] = img->bits[(((frame * img->h) + cy) * 8 + r) * img->w + cx];
  }
  return rows;
}

static int
image_frame(const image_t *img, int64_t t)
{
  if ((img->nframes < 2) || !img->interval) {
    return 0;
  }
  return (int) ((t / img->interval) % img->nframes);
}

static uint8_t
cp_to_code(uint32_t cp, int64_t t)
{
  // Inline image cell
  if ((cp >= CHARMAP_PUA_BASE) && (cp < CHARMAP_PUA_BASE + (MAX_IMAGES << 4))) {
    int img = (cp - CHARMAP_PUA_BASE) >> 4;
    int cx  = (cp - CHARMAP_PUA_BASE) & 0x0f;
    if ((img < s_layout->nimages) && (cx < s_layout->images[img].w)) {
      const image_t *im = &s_layout->images[img];
      return glyph_code(image_cell(im, image_frame(im, t), cx, 0));
    }
    return ' ';
  }
  // A glyph of the layout that replaces this character
  for (int i = 0; i < s_layout->nimages; i++) {
    if (s_layout->images[i].ch == cp) {
      const image_t *im = &s_layout->images[i];
      return glyph_code(image_cell(im, image_frame(im, t), 0, 0));
    }
  }
  int code = charmap_to_lcd(s_hw.charset, cp);
  if (code >= 0) {
    return (uint8_t) code;
  }
  const uint8_t *g = charmap_builtin_glyph(cp);
  if (NULL != g) {
    return glyph_code(g);
  }
  return '?';
}

static void
put_cell(int row, int col, uint8_t code)
{
  if ((row >= 0) && (row < s_hw.lcd.rows) && (col >= 0) && (col < s_hw.lcd.cols)) {
    s.cells[row * s_hw.lcd.cols + col] = code;
  }
}

// Render a text row: align it, or scroll it when it is longer than the row
static void
render_row(int row, const char *text, uint8_t align, uint8_t scroll, int64_t t)
{
  static uint32_t cps[LINE_CPS];
  int n = 0;
  const char *p = text;
  uint32_t cp;
  while ((n < LINE_CPS) && (0 != (cp = utf8_next(&p)))) {
    cps[n++] = cp;
  }
  const int cols = s_hw.lcd.cols;

  if ((n > cols) && (SCROLL_OFF != scroll)) {
    scroll = SCROLL_ALWAYS;
  }
  if ((SCROLL_ALWAYS == scroll) && (n > 0)) {
    int period  = n + s_layout->scroll_gap;
    int64_t run = t - s_layout->scroll_delay_ms;
    int offset  = (run > 0) ? (int) ((run / (s_layout->scroll_ms ? s_layout->scroll_ms : 300)) % period) : 0;
    for (int c = 0; c < cols; c++) {
      int i = (offset + c) % period;
      put_cell(row, c, (i < n) ? cp_to_code(cps[i], t) : ' ');
    }
    return;
  }

  int start = 0;
  if (n < cols) {
    if (ALIGN_CENTER == align) {
      start = (cols - n) / 2;
    }
    else if (ALIGN_RIGHT == align) {
      start = cols - n;
    }
  }
  for (int i = 0; (i < n) && (start + i < cols); i++) {
    put_cell(row, start + i, cp_to_code(cps[i], t));
  }
}

// Big font: digits two rows high and three columns wide (seven segments)
static void
render_big(int row, const char *text, uint8_t align, int64_t t)
{
  int fc             = charmap_to_lcd(s_hw.charset, 0x2588); // █
  const uint8_t full = (fc < 0) ? 0xFF : (uint8_t) fc;
  uint8_t top        = glyph_code(charmap_bigfont_glyph(BIGFONT_TOP));
  uint8_t bot        = glyph_code(charmap_bigfont_glyph(BIGFONT_BOTTOM));
  uint8_t both       = glyph_code(charmap_bigfont_glyph(BIGFONT_BOTH));
  uint8_t dot        = glyph_code(charmap_bigfont_glyph(BIGFONT_DOT));

  uint32_t cps[LINE_CPS];
  int n         = 0;
  const char *p = text;
  uint32_t cp;
  while ((n < LINE_CPS) && (0 != (cp = utf8_next(&p)))) {
    cps[n++] = cp;
  }

  // Width first, for the alignment
  int width = 0;
  for (int i = 0; i < n; i++) {
    width += (charmap_bigfont_segments(cps[i]) >= 0) ? 3 : 1;
    if ((i < n - 1) && (charmap_bigfont_segments(cps[i]) >= 0) && (charmap_bigfont_segments(cps[i + 1]) >= 0)) {
      width++; // Gap between two digits
    }
  }
  const int cols = s_hw.lcd.cols;
  int x          = 0;
  if (width < cols) {
    x = (ALIGN_CENTER == align) ? (cols - width) / 2 : (ALIGN_RIGHT == align) ? (cols - width) : 0;
  }

  for (int i = 0; (i < n) && (x < cols); i++) {
    int seg = charmap_bigfont_segments(cps[i]);
    if (seg >= 0) {
      bool a = seg & 0x01, b = seg & 0x02, c = seg & 0x04, d = seg & 0x08, e = seg & 0x10, f = seg & 0x20,
           g = seg & 0x40;
      uint8_t ubar = (a && g) ? both : a ? top : g ? bot : ' ';
      uint8_t lbar = d ? bot : ' ';
      put_cell(row, x, f ? full : ubar);
      put_cell(row, x + 1, ubar);
      put_cell(row, x + 2, b ? full : ubar);
      put_cell(row + 1, x, e ? full : lbar);
      put_cell(row + 1, x + 1, lbar);
      put_cell(row + 1, x + 2, c ? full : lbar);
      x += 3;
      if ((i < n - 1) && (charmap_bigfont_segments(cps[i + 1]) >= 0)) {
        x++;
      }
    }
    else if (':' == cps[i]) {
      put_cell(row, x, dot);
      put_cell(row + 1, x, dot);
      x++;
    }
    else if (('.' == cps[i]) || (',' == cps[i])) {
      put_cell(row + 1, x, dot);
      x++;
    }
    else {
      put_cell(row, x, cp_to_code(cps[i], t)); // Small, in the upper row (units)
      x++;
    }
  }
}

static void
render_lines(const lines_t *lines, bool big, const alarm_t *alarm, int64_t t)
{
  static char text[ROW_TEXT_MAX];
  int row = 0;
  int li  = 0;
  if (big && (s_hw.lcd.rows >= 2) && (lines->n > 0)) {
    expand(text, sizeof(text), lines->text[0], alarm);
    render_big(0, text, lines->align[0], t);
    s.rowc[0] = s.rowc[1] = lines->color[0];
    row                   = 2;
    li                    = 1;
  }
  for (; (row < s_hw.lcd.rows) && (li < lines->n); row++, li++) {
    s.rowc[row] = lines->color[li];
    expand(text, sizeof(text), lines->text[li], alarm);
    render_row(row, text, lines->align[li], lines->scroll[li], t);
  }
}

static int
s_screen_count_enabled(void)
{
  int n = 0;
  for (int i = 0; i < s_layout->nscreens; i++) {
    n += s_layout->screens[i].enabled ? 1 : 0;
  }
  return n;
}

static bool
screen_ready(int i, int64_t now)
{
  const screen_t *sc = &s_layout->screens[i];
  if (!sc->enabled) {
    return false;
  }
  if (!sc->require) {
    return true;
  }
  for (int v = 0; v < s_layout->nvars; v++) {
    if ((sc->uses & (1u << v)) && !var_fresh(&s_layout->vars[v], now)) {
      return false;
    }
  }
  return true;
}

// Next (dir 1) or previous (dir -1) screen that can be shown, -1 if none
static int
screen_step(int from, int dir, int64_t now)
{
  int n = s_layout->nscreens;
  for (int k = 1; k <= n; k++) {
    int i = ((from + dir * k) % n + n) % n;
    if (screen_ready(i, now)) {
      return i;
    }
  }
  return -1;
}

// Show screen i; dir 1 forwards, -1 backwards (for the transition)
static void
goto_screen(int i, int dir)
{
  if (i != s.screen) {
    s.screen_changed = true;
    s.trans_pending  = (s.screen >= 0) && (i >= 0);
    s.trans_dir      = (dir < 0) ? -1 : 1;
  }
  s.screen       = i;
  s.screen_since = now_ms();
}

static void
render_message(int64_t t)
{
  if (MSG_CELLS == s.msg_kind) {
    for (int r = 0; r < s_hw.lcd.rows; r++) {
      for (int c = 0; c < s_hw.lcd.cols; c++) {
        uint16_t cp = s.msg_cells[r][c];
        put_cell(r, c, cp_to_code(cp ? cp : ' ', t));
      }
    }
    return;
  }

  // Text: rows split at '\n'; one long row is wrapped over the rows when it fits
  const int cols = s_hw.lcd.cols;
  const int rows = s_hw.lcd.rows;
  if ((NULL == strchr(s.msg_text, '\n')) && ((int) utf8_len(s.msg_text) > cols) &&
      ((int) utf8_len(s.msg_text) <= cols * rows)) {
    const char *p = s.msg_text;
    for (int r = 0; r < rows; r++) {
      for (int c = 0; c < cols; c++) {
        uint32_t cp = utf8_next(&p);
        if (!cp) {
          return;
        }
        put_cell(r, c, cp_to_code(cp, t));
      }
    }
    return;
  }
  char line[ROW_TEXT_MAX];
  const char *p = s.msg_text;
  for (int r = 0; (r < rows) && *p; r++) {
    const char *nl = strchr(p, '\n');
    size_t len     = nl ? (size_t) (nl - p) : strlen(p);
    if (len >= sizeof(line)) {
      len = sizeof(line) - 1;
    }
    memcpy(line, p, len);
    line[len] = '\0';
    render_row(r, line, ALIGN_LEFT, SCROLL_AUTO, t);
    p += len + (nl ? 1 : 0);
  }
}

static void
render_status(void)
{
  for (int r = 0; (r < 2) && (r < s_hw.lcd.rows); r++) {
    render_row(r, s.status[r], ALIGN_LEFT, SCROLL_OFF, 0);
  }
}

static void
render_fallback(int64_t t)
{
  char text[ROW_TEXT_MAX];
  render_row(0, g_persistent.nodeName, ALIGN_LEFT, SCROLL_AUTO, t);
  if (s_hw.lcd.rows > 1) {
    render_row(1, node_ip_str(text, sizeof(text)), ALIGN_LEFT, SCROLL_OFF, t);
  }
}

static const alarm_t *
active_alarm(void)
{
  for (int i = 0; i < s_layout->nalarms; i++) {
    if (s_layout->alarms[i].active) {
      return &s_layout->alarms[i];
    }
  }
  return NULL;
}

// ----------------------------------------------------------------------------
//                                 Widgets
// ----------------------------------------------------------------------------

// The value of a widget's variable, if it has a fresh one
static bool
widget_value(const widget_t *w, int64_t now, double *v)
{
  if (w->var < 0) {
    switch (w->builtin) {
      case WB_RSSI: {
        wifi_ap_record_t ap;
        if (ESP_OK != esp_wifi_sta_get_ap_info(&ap)) {
          return false;
        }
        *v = ap.rssi;
        return true;
      }
      case WB_BATTERY: {
        float b = battery_volts();
        *v      = b;
        return b >= 0;
      }
      case WB_HEAP:
        *v = esp_get_free_heap_size() / 1024;
        return true;
      default:
        return false;
    }
  }
  const var_t *var = &s_layout->vars[w->var];
  if (!var_fresh(var, now) || isnan(var->value)) {
    return false;
  }
  *v = var->value;
  return true;
}

// Charts take a point every period, whatever screen is shown
static void
sample_charts(int64_t now)
{
  for (int i = 0; i < s_layout->nscreens; i++) {
    screen_t *sc = &s_layout->screens[i];
    for (int k = 0; k < sc->nwidgets; k++) {
      widget_t *w = &sc->widgets[k];
      if ((WT_CHART != w->type) || (w->last_sample && ((now - w->last_sample) < (int64_t) w->period_s * 1000))) {
        continue;
      }
      double v;
      bool ok = widget_value(w, now, &v);
      if (!ok && (0 == w->nhist)) {
        continue; // The chart starts with the first value
      }
      w->last_sample = now;
      int cap        = w->points - 1; // The last point is the live value
      if (cap < 1) {
        continue;
      }
      if (w->nhist >= cap) {
        memmove(w->hist, w->hist + 1, (cap - 1) * sizeof(float));
      }
      else {
        w->nhist++;
      }
      w->hist[w->nhist - 1] = ok ? (float) v : NAN;
    }
  }
}

// The shapes of a screen's widgets. r, g, b: the colour of the screen
static void
make_shapes(const screen_t *sc, int64_t now, uint8_t r, uint8_t g, uint8_t b)
{
  // Default colour of a widget: as the text (the colour at full brightness;
  // in the LCD theme dark, as the text)
  uint8_t max = r > g ? (r > b ? r : b) : (g > b ? g : b);
  if (0 == max) {
    r = g = b = max = 255;
  }
  uint8_t dr = r * 255 / max, dg = g * 255 / max, db = b * 255 / max;
  if (LCD_THEME_LCD == s_hw.lcd.theme) {
    dr /= 8;
    dg /= 8;
    db /= 8;
  }

  for (int i = 0; (i < sc->nwidgets) && (s.nshapes < LCD_MAX_SHAPES); i++) {
    const widget_t *w = &sc->widgets[i];
    if ((w->x >= s_hw.lcd.cols) || (w->y >= s_hw.lcd.rows)) {
      continue;
    }
    lcd_shape_t *sh = &s.shapes[s.nshapes++];
    memset(sh, 0, sizeof(*sh));
    sh->type = w->type; // The same order as lcd_shape_type_t
    sh->x    = w->x;
    sh->y    = w->y;
    sh->w    = (w->x + w->w > s_hw.lcd.cols) ? s_hw.lcd.cols - w->x : w->w;
    sh->h    = (w->y + w->h > s_hw.lcd.rows) ? s_hw.lcd.rows - w->y : w->h;

    double v = 0;
    bool ok  = widget_value(w, now, &v);
    sh->r    = w->has_color ? w->r : dr;
    sh->g    = w->has_color ? w->g : dg;
    sh->b    = w->has_color ? w->b : db;
    for (int k = 0; ok && (k < w->nlevels); k++) {
      if (v >= w->levels[k].from) {
        sh->r = w->levels[k].r;
        sh->g = w->levels[k].g;
        sh->b = w->levels[k].b;
      }
    }

    switch (w->type) {
      case WT_RECT:
        sh->flags  = w->fill ? LCD_SHAPE_FILL : 0;
        sh->radius = w->radius;
        break;

      case WT_BAR:
      case WT_GAUGE: {
        double f = (w->max > w->min) ? (v - w->min) / (w->max - w->min) : 0;
        f        = (f < 0) ? 0 : (f > 1) ? 1 : f;
        sh->value = (uint16_t) (f * 1000 + 0.5);
        sh->flags = (ok ? LCD_SHAPE_VALID : 0) | (w->vertical ? LCD_SHAPE_VERTICAL : 0);
        break;
      }

      case WT_CHART: {
        sh->flags = w->fill ? LCD_SHAPE_FILL : 0;
        sh->span  = w->points;
        // The history and the live value
        static float pts[LCD_CHART_POINTS]; // Only the display task makes shapes
        int n = 0;
        for (int k = 0; k < w->nhist; k++) {
          pts[n++] = w->hist[k];
        }
        if (ok || n) {
          pts[n++] = ok ? (float) v : NAN;
        }
        // The range: fixed, or from the values
        float lo = INFINITY, hi = -INFINITY;
        for (int k = 0; k < n; k++) {
          if (!isnan(pts[k])) {
            lo = fminf(lo, pts[k]);
            hi = fmaxf(hi, pts[k]);
          }
        }
        if (lo > hi) {
          lo = 0;
          hi = 1;
        }
        float pad = (hi - lo) * 0.1f;
        if (pad < 0.5f) {
          pad = 0.5f;
        }
        lo = w->has_min ? (float) w->min : lo - pad;
        hi = w->has_max ? (float) w->max : hi + pad;
        if (!(hi > lo)) {
          hi = lo + 1;
        }
        sh->npoints = n;
        for (int k = 0; k < n; k++) {
          if (isnan(pts[k])) {
            sh->points[k] = LCD_CHART_NONE;
          }
          else {
            float f       = (pts[k] - lo) / (hi - lo);
            f             = (f < 0) ? 0 : (f > 1) ? 1 : f;
            sh->points[k] = (uint8_t) (f * 254 + 0.5f);
          }
        }
        break;
      }

      default:
        break;
    }
  }
}

static uint8_t
scale(uint8_t c)
{
  return (uint8_t) (((uint16_t) c * s.brightness) / 255);
}

// Decide what to show and render it into s.cells / s.glyphs
static void
render_frame(int64_t now)
{
  memset(s.cells, ' ', sizeof(s.cells));
  s.nglyphs = 0;
  s.nshapes = 0;
  for (int i = 0; i < LCD_MAX_ROWS; i++) {
    s.rowc[i] = LCD_ROW_DEFAULT;
  }

  bool blink_bl = true;
  bool blink_on = true;
  uint8_t r = s.r, g = s.g, b = s.b;
  if (s.color_override) {
    r = s.ovr_r;
    g = s.ovr_g;
    b = s.ovr_b;
  }

  const alarm_t *al = (s.ctrl & DISPLAY_CTRL_ALARMS) ? active_alarm() : NULL;

  if (s.status_on) {
    s.mode = DISPLAY_MODE_STATUS;
    render_status();
  }
  else if (NULL != al) {
    s.mode = DISPLAY_MODE_ALARM;
    render_lines(&al->lines, false, al, now - al->since);
    if (al->has_color) {
      r = al->r;
      g = al->g;
      b = al->b;
    }
    if (al->blink_ms) {
      bool phase = 0 == (((now - al->since) / al->blink_ms) & 1);
      if (al->blink_mode & 1) {
        blink_bl = phase;
      }
      if (al->blink_mode & 2) {
        blink_on = phase;
      }
    }
  }
  else if (s.msg_visible) {
    s.mode = DISPLAY_MODE_MESSAGE;
    render_message(now - s.msg_since);
  }
  else {
    s.mode = DISPLAY_MODE_SCREEN;
    if ((s.screen < 0) || (s.screen >= s_layout->nscreens) || !screen_ready(s.screen, now)) {
      int next = screen_step((s.screen < 0) ? -1 : s.screen, 1, now);
      if (next != s.screen) {
        goto_screen(next, 1);
      }
    }
    if (s.screen >= 0) {
      const screen_t *sc = &s_layout->screens[s.screen];
      int64_t t          = now - s.screen_since;
      render_lines(&sc->lines, sc->big, NULL, t);
      for (int i = 0; i < sc->noverlays; i++) {
        const image_t *im = &s_layout->images[sc->ov[i].img];
        int frame         = image_frame(im, t);
        for (int cy = 0; cy < im->h; cy++) {
          for (int cx = 0; cx < im->w; cx++) {
            if ((sc->ov[i].y + cy < s_hw.lcd.rows) && (sc->ov[i].x + cx < s_hw.lcd.cols)) {
              put_cell(sc->ov[i].y + cy, sc->ov[i].x + cx, glyph_code(image_cell(im, frame, cx, cy)));
            }
          }
        }
      }
      if (sc->has_color && !s.color_override) {
        r = sc->r;
        g = sc->g;
        b = sc->b;
      }
      make_shapes(sc, now, r, g, b);
    }
    else {
      render_fallback(now);
    }
  }

  // Set LED (CLASS1.DISPLAY type 48) switches/blinks the backlight
  bool led = true;
  if (0 == s.led_mode) {
    led = false;
  }
  else if (2 == s.led_mode) {
    uint32_t period = (uint32_t) s.led_on_ms + s.led_off_ms;
    led             = (period == 0) || (((now - s.led_since) % period) < s.led_on_ms);
  }

  bool enabled = (s.ctrl & DISPLAY_CTRL_ENABLE) != 0;
  s.lcd_on     = enabled && s.on_cmd && blink_on;
  s.bl_on      = enabled && s.bl_cmd && blink_bl && led;
  s.bl_r       = scale(r);
  s.bl_g       = scale(g);
  s.bl_b       = scale(b);
}

// ============================================================================
//                            Incoming events
// ============================================================================

static bool
zone_match(const evsnap_t *v)
{
  if (v->size < 3) {
    return false;
  }
  return ((255 == v->data[1]) || (s.zone == v->data[1])) && ((255 == v->data[2]) || (s.subzone == v->data[2]));
}

static void
show_message(void)
{
  s.msg_visible = true;
  s.msg_since   = now_ms();
}

static void
msg_put_cell(uint16_t (*cells)[LCD_MAX_COLS], uint8_t ch)
{
  if (s.cur_row >= s_hw.lcd.rows) {
    return;
  }
  cells[s.cur_row][s.cur_col] = ch; // Latin-1
  if (++s.cur_col >= s_hw.lcd.cols) {
    s.cur_col = 0;
    s.cur_row++;
  }
}

// CLASS1.DISPLAY
static void
handle_display_event(const evsnap_t *v)
{
  const uint8_t *d = v->data;

  if (VSCP_TYPE_DISPLAY_SET_DISPLAY_BUFFER_PARAM == v->vtype) { // No zone
    if ((v->size >= 3) && (d[0] < MAX_PARAMS)) {
      int i      = d[0];
      uint8_t ct = (d[1] >> 5) & 0x07;
      int len    = v->size - 1; // Coding byte and the value
      s.params[i].text[0] = '\0';
      switch (ct) {
        case 0: // Bits
        case 1: // Byte
          s.params[i].value = d[2];
          break;
        case 2: { // String
          size_t n = 0;
          for (int k = 2; (k < v->size) && d[k]; k++) {
            n += utf8_put(s.params[i].text + n, sizeof(s.params[i].text) - 1 - n, d[k]);
          }
          s.params[i].text[n] = '\0';
        } break;
        case 3: // Integer
          s.params[i].value = (double) vscp_fwhlp_getDataCodingInteger(d + 1, len);
          break;
        case 4: // Normalized integer
          s.params[i].value = vscp_fwhlp_getDataCodingNormalizedInteger(d + 1, len);
          break;
        case 5: // Float
          s.params[i].value = vscp_fwhlp_getMeasurementAsFloat(d + 1, len);
          break;
        default:
          return;
      }
      s.params[i].valid = true;
    }
    return;
  }

  if (!zone_match(v)) {
    return;
  }

  switch (v->vtype) {
    case VSCP_TYPE_DISPLAY_CLEAR_DISPLAY:
      memset(s.msg_cells, 0, sizeof(s.msg_cells));
      s.msg_text[0] = '\0';
      s.msg_raw_len = 0;
      s.cur_row = s.cur_col = 0;
      s.msg_visible         = false;
      break;

    case VSCP_TYPE_DISPLAY_POSITION_CURSOR:
      if (v->size >= 5) {
        s.cur_row = (d[3] < s_hw.lcd.rows) ? d[3] : (s_hw.lcd.rows - 1);
        s.cur_col = (d[4] < s_hw.lcd.cols) ? d[4] : (s_hw.lcd.cols - 1);
      }
      break;

    case VSCP_TYPE_DISPLAY_WRITE_DISPLAY:
      if (!(s.ctrl & DISPLAY_CTRL_MESSAGES)) {
        break;
      }
      if (MSG_CELLS != s.msg_kind) {
        memset(s.msg_cells, 0, sizeof(s.msg_cells));
        s.msg_kind = MSG_CELLS;
      }
      for (int k = 3; k < v->size; k++) {
        msg_put_cell(s.msg_cells, d[k]);
      }
      show_message();
      break;

    case VSCP_TYPE_DISPLAY_WRITE_DISPLAY_BUFFER:
      for (int k = 3; k < v->size; k++) {
        msg_put_cell(s.pend_cells, d[k]);
      }
      break;

    case VSCP_TYPE_DISPLAY_SHOW_DISPLAY_BUFFER:
      if (!(s.ctrl & DISPLAY_CTRL_MESSAGES)) {
        break;
      }
      memcpy(s.msg_cells, s.pend_cells, sizeof(s.msg_cells));
      memset(s.pend_cells, 0, sizeof(s.pend_cells));
      s.msg_kind = MSG_CELLS;
      show_message();
      break;

    case VSCP_TYPE_DISPLAY_SHOW_TEXT: {
      if (!(s.ctrl & DISPLAY_CTRL_MESSAGES)) {
        break;
      }
      if ((0 == d[0]) || (MSG_TEXT != s.msg_kind)) {
        s.msg_raw_len = 0; // Index 0 starts a new text
      }
      s.msg_kind = MSG_TEXT;
      for (int k = 3; (k < v->size) && d[k] && (s.msg_raw_len < sizeof(s.msg_raw)); k++) {
        s.msg_raw[s.msg_raw_len++] = (char) d[k];
      }
      raw_text_to_utf8(s.msg_text, sizeof(s.msg_text), (const uint8_t *) s.msg_raw, s.msg_raw_len);
      show_message();
    } break;

    case VSCP_TYPE_DISPLAY_SET_LED:
      if (v->size >= 4) {
        s.led_mode   = (d[3] <= 2) ? d[3] : 1;
        s.led_on_ms  = (v->size >= 6) ? ((d[4] << 8) | d[5]) : 500;
        s.led_off_ms = (v->size >= 8) ? ((d[6] << 8) | d[7]) : s.led_on_ms;
        s.led_since  = now_ms();
      }
      break;

    case VSCP_TYPE_DISPLAY_SET_COLOR:
      if (v->size >= 6) {
        s.color_override = true;
        s.ovr_r          = d[3];
        s.ovr_g          = d[4];
        s.ovr_b          = d[5];
      }
      break;

    default:
      break;
  }
}

static void
handle_event(const vscp_event_t *pev)
{
  evsnap_t v;
  make_snap(&v, pev);

  for (int i = 0; i < s_layout->nvars; i++) {
    if (filter_match(&s_layout->vars[i].f, &v)) {
      var_update(&s_layout->vars[i], &v);
    }
  }

  for (int i = 0; i < s_layout->nalarms; i++) {
    alarm_t *al = &s_layout->alarms[i];
    if (filter_match(&al->f, &v)) {
      if (!al->active) {
        ESP_LOGI(TAG, "Alarm '%s' started", al->name);
        al->since = now_ms();
      }
      al->active = true;
      al->count++;
      al->ev = v;
    }
    else if (al->active && (al->clear_class >= 0) && (al->clear_class == v.vclass) &&
             ((al->clear_type < 0) || (al->clear_type == v.vtype))) {
      // The clearing event must come from the same zone/subzone/GUID
      ev_filter_t f = al->f;
      f.vclass      = v.vclass;
      f.vtype       = v.vtype;
      f.index       = -1;
      if (filter_match(&f, &v)) {
        ESP_LOGI(TAG, "Alarm '%s' ended by an event", al->name);
        al->active = false;
      }
    }
  }

  if (VSCP_CLASS1_DISPLAY == v.vclass) {
    handle_display_event(&v);
  }
}

// ============================================================================
//                                 Layout
// ============================================================================

static int
jint(const cJSON *o, const char *key, int def)
{
  const cJSON *j = cJSON_GetObjectItemCaseSensitive(o, key);
  return cJSON_IsNumber(j) ? j->valueint : (cJSON_IsBool(j) ? cJSON_IsTrue(j) : def);
}

static double
jnum(const cJSON *o, const char *key, double def)
{
  const cJSON *j = cJSON_GetObjectItemCaseSensitive(o, key);
  return cJSON_IsNumber(j) ? j->valuedouble : def;
}

static bool
jbool(const cJSON *o, const char *key, bool def)
{
  const cJSON *j = cJSON_GetObjectItemCaseSensitive(o, key);
  if (cJSON_IsBool(j)) {
    return cJSON_IsTrue(j);
  }
  if (cJSON_IsNumber(j)) {
    return 0 != j->valueint;
  }
  return def;
}

static const char *
jstr(const cJSON *o, const char *key, const char *def)
{
  const cJSON *j = cJSON_GetObjectItemCaseSensitive(o, key);
  return (cJSON_IsString(j) && j->valuestring) ? j->valuestring : def;
}

static bool
parse_color(const char *str, uint8_t *r, uint8_t *g, uint8_t *b)
{
  if ((NULL == str) || ('#' != str[0]) || (7 != strlen(str))) {
    return false;
  }
  for (int i = 1; i < 7; i++) {
    if (!isxdigit((unsigned char) str[i])) {
      return false;
    }
  }
  unsigned long v = strtoul(str + 1, NULL, 16);
  *r              = (v >> 16) & 0xff;
  *g              = (v >> 8) & 0xff;
  *b              = v & 0xff;
  return true;
}

#define FAIL(...)                                                                                                      \
  do {                                                                                                                 \
    snprintf(err, errsize, __VA_ARGS__);                                                                               \
    return false;                                                                                                      \
  } while (0)

static bool
check_name(const char *name, const char *what, int i, char *err, size_t errsize)
{
  if ((NULL == name) || !*name || (strlen(name) >= NAME_LEN)) {
    FAIL("%s %d: a name of 1-%d characters is needed", what, i + 1, NAME_LEN - 1);
  }
  for (const char *p = name; *p; p++) {
    if (!isalnum((unsigned char) *p) && ('_' != *p) && ('-' != *p)) {
      FAIL("%s '%s': use letters, digits, '_' and '-' in names", what, name);
    }
  }
  return true;
}

// Screen and alarm names are only shown: any text without control characters
static bool
check_label(const char *name, const char *what, int i, char *err, size_t errsize)
{
  if ((NULL == name) || !*name || (strlen(name) >= NAME_LEN)) {
    FAIL("%s %d: a name of 1-%d characters is needed", what, i + 1, NAME_LEN - 1);
  }
  for (const char *p = name; *p; p++) {
    if ((unsigned char) *p < 0x20) {
      FAIL("%s %d: no control characters in names", what, i + 1);
    }
  }
  return true;
}

static bool
parse_filter(const cJSON *o, ev_filter_t *f, const char *what, const char *name, char *err, size_t errsize)
{
  f->vclass  = jint(o, "class", -1);
  f->vtype   = jint(o, "type", -1);
  f->index   = jint(o, "index", -1);
  f->zone    = jint(o, "zone", -1);
  f->subzone = jint(o, "subzone", -1);
  if ((f->vclass < -1) || (f->vclass > 65535) || (f->vtype < -1) || (f->vtype > 65535) || (f->index < -1) ||
      (f->index > 255) || (f->zone < -1) || (f->zone > 255) || (f->subzone < -1) || (f->subzone > 255)) {
    FAIL("%s '%s': class/type/index/zone/subzone out of range", what, name);
  }
  const char *guid = jstr(o, "guid", "");
  f->has_guid      = false;
  if (*guid && strcmp(guid, "-")) {
    if (!node_guid_parse(f->guid, guid)) {
      FAIL("%s '%s': bad GUID '%s'", what, name, guid);
    }
    f->has_guid = true;
  }
  return true;
}

static bool
parse_lines(const cJSON *arr, lines_t *lines, const char *what, const char *name, char *err, size_t errsize)
{
  memset(lines, 0, sizeof(*lines));
  if (NULL == arr) {
    return true;
  }
  if (!cJSON_IsArray(arr)) {
    FAIL("%s '%s': lines must be an array", what, name);
  }
  const cJSON *l;
  cJSON_ArrayForEach(l, arr)
  {
    if (lines->n >= LCD_MAX_ROWS) {
      FAIL("%s '%s': at most %d lines", what, name, LCD_MAX_ROWS);
    }
    const char *text = NULL;
    const char *al   = "left";
    const char *sc   = "auto";
    const char *col  = "";
    if (cJSON_IsString(l)) {
      text = l->valuestring;
    }
    else if (cJSON_IsObject(l)) {
      text = jstr(l, "text", "");
      al   = jstr(l, "align", "left");
      sc   = jstr(l, "scroll", "auto");
      col  = jstr(l, "color", "");
    }
    else {
      FAIL("%s '%s': a line is a text or an object", what, name);
    }
    if (strlen(text) > TEMPLATE_MAX) {
      FAIL("%s '%s': line %d is longer than %d bytes", what, name, lines->n + 1, TEMPLATE_MAX);
    }
    int i              = lines->n++;
    lines->text[i]     = strdup(text);
    lines->align[i]    = (0 == strcmp(al, "center")) ? ALIGN_CENTER : (0 == strcmp(al, "right")) ? ALIGN_RIGHT : ALIGN_LEFT;
    lines->scroll[i]   = (0 == strcmp(sc, "off")) ? SCROLL_OFF : (0 == strcmp(sc, "always")) ? SCROLL_ALWAYS : SCROLL_AUTO;
    uint8_t cr, cg, cb;
    lines->color[i] = parse_color(col, &cr, &cg, &cb) ? (((uint32_t) cr << 16) | ((uint32_t) cg << 8) | cb) : LCD_ROW_DEFAULT;
    if (NULL == lines->text[i]) {
      FAIL("Out of memory");
    }
  }
  return true;
}

// Rows of a bitmap: strings of '#'/'1' (on) and '.'/'0'/' ' (off)
static bool
parse_bitmap(const cJSON *rows, image_t *im, int frame, char *err, size_t errsize)
{
  if (!cJSON_IsArray(rows) || (cJSON_GetArraySize(rows) != im->h * 8)) {
    FAIL("Image '%s': a frame needs %d rows", im->name, im->h * 8);
  }
  int y = 0;
  const cJSON *r;
  cJSON_ArrayForEach(r, rows)
  {
    if (!cJSON_IsString(r) || ((int) strlen(r->valuestring) != im->w * 5)) {
      FAIL("Image '%s': each row needs %d pixels", im->name, im->w * 5);
    }
    for (int x = 0; x < im->w * 5; x++) {
      char c = r->valuestring[x];
      if (('#' == c) || ('1' == c) || ('X' == c) || ('x' == c)) {
        int cx   = x / 5;
        int cy   = y / 8;
        size_t o = (((frame * im->h) + cy) * 8 + (y % 8)) * im->w + cx;
        im->bits[o] |= 1 << (4 - (x % 5));
      }
    }
    y++;
  }
  return true;
}

static bool
parse_image(const cJSON *o, image_t *im, bool glyph, int i, char *err, size_t errsize)
{
  const char *name = jstr(o, "name", "");
  if (!check_name(name, glyph ? "Glyph" : "Image", i, err, errsize)) {
    return false;
  }
  strlcpy(im->name, name, sizeof(im->name));
  im->w        = glyph ? 1 : jint(o, "w", 1);
  im->h        = glyph ? 1 : jint(o, "h", 1);
  im->interval = jint(o, "interval", 500);
  if ((im->w < 1) || (im->w > 8) || (im->h < 1) || (im->h > LCD_MAX_ROWS) || (im->w * im->h > LCD_GLYPHS)) {
    FAIL("Image '%s': at most 8 cells (w x h)", name);
  }
  const char *ch = jstr(o, "char", "");
  im->ch         = *ch ? utf8_next(&ch) : 0;

  const cJSON *frames = cJSON_GetObjectItemCaseSensitive(o, "frames");
  const cJSON *bits   = cJSON_GetObjectItemCaseSensitive(o, "bits");
  im->nframes         = cJSON_IsArray(frames) ? cJSON_GetArraySize(frames) : 1;
  if ((im->nframes < 1) || (im->nframes > MAX_FRAMES)) {
    FAIL("Image '%s': 1-%d frames", name, MAX_FRAMES);
  }
  im->bits = calloc(im->nframes * im->h * 8 * im->w, 1);
  if (NULL == im->bits) {
    FAIL("Out of memory");
  }
  if (cJSON_IsArray(frames)) {
    int f = 0;
    const cJSON *fr;
    cJSON_ArrayForEach(fr, frames)
    {
      if (!parse_bitmap(fr, im, f++, err, errsize)) {
        return false;
      }
    }
    return true;
  }
  return parse_bitmap(bits, im, 0, err, errsize);
}

static int
name_index(const char *const *names, int n, const char *name, int def);

// A widget of a screen
static bool
parse_widget(const cJSON *o, const layout_t *lay, widget_t *w, const char *screen, int no, char *err, size_t errsize)
{
  memset(w, 0, sizeof(*w));
  w->var        = -1;
  const char *t = jstr(o, "type", "");
  int type      = name_index(s_widget_names, sizeof(s_widget_names) / sizeof(s_widget_names[0]), t, -1);
  if (type < 0) {
    FAIL("Screen '%s', widget %d: type must be rect, bar, gauge or chart", screen, no);
  }
  w->type = type;
  int x = jint(o, "x", 0), y = jint(o, "y", 0), wi = jint(o, "w", 1), h = jint(o, "h", 1);
  if ((x < 0) || (y < 0) || (wi < 1) || (h < 1) || (x + wi > LCD_MAX_COLS) || (y + h > LCD_MAX_ROWS)) {
    FAIL("Screen '%s', widget %d: x, y, w, h must be within %dx%d cells", screen, no, LCD_MAX_COLS, LCD_MAX_ROWS);
  }
  w->x = x;
  w->y = y;
  w->w = wi;
  w->h = h;
  w->has_color = parse_color(jstr(o, "color", ""), &w->r, &w->g, &w->b);
  w->fill      = jbool(o, "fill", WT_RECT == type);
  w->vertical  = (0 == strcmp(jstr(o, "dir", "right"), "up"));
  int rad      = jint(o, "radius", 4);
  w->radius    = (rad < 0) ? 0 : (rad > 40) ? 40 : rad;
  const cJSON *mn = cJSON_GetObjectItemCaseSensitive(o, "min");
  const cJSON *mx = cJSON_GetObjectItemCaseSensitive(o, "max");
  w->has_min      = cJSON_IsNumber(mn);
  w->has_max      = cJSON_IsNumber(mx);
  w->min          = w->has_min ? mn->valuedouble : 0;
  w->max          = w->has_max ? mx->valuedouble : 100;
  if (w->has_min && w->has_max && !(w->max > w->min)) {
    FAIL("Screen '%s', widget %d: max must be more than min", screen, no);
  }
  if (WT_RECT != type) {
    const char *vn = jstr(o, "var", "");
    for (int k = 0; k < lay->nvars; k++) {
      if (0 == strcmp(lay->vars[k].name, vn)) {
        w->var = k;
      }
    }
    if (w->var < 0) {
      w->builtin = name_index(s_widget_builtins, sizeof(s_widget_builtins) / sizeof(s_widget_builtins[0]), vn, 0);
    }
    if ((w->var < 0) && (WB_NONE == w->builtin)) {
      FAIL("Screen '%s', widget %d: no variable '%s'", screen, no, vn);
    }
  }
  const cJSON *lv = cJSON_GetObjectItemCaseSensitive(o, "levels");
  const cJSON *l;
  cJSON_ArrayForEach(l, lv)
  {
    if (w->nlevels >= MAX_LEVELS) {
      FAIL("Screen '%s', widget %d: at most %d levels", screen, no, MAX_LEVELS);
    }
    if (!parse_color(jstr(l, "color", ""), &w->levels[w->nlevels].r, &w->levels[w->nlevels].g,
                     &w->levels[w->nlevels].b)) {
      FAIL("Screen '%s', widget %d: a level needs a colour #rrggbb", screen, no);
    }
    w->levels[w->nlevels].from = jnum(l, "from", 0);
    w->nlevels++;
  }
  if (WT_CHART == type) {
    int period = jint(o, "period", 60);
    int points = jint(o, "points", 60);
    if ((period < 1) || (period > 86400) || (points < 2) || (points > LCD_CHART_POINTS)) {
      FAIL("Screen '%s', widget %d: period 1-86400 s, points 2-%d", screen, no, LCD_CHART_POINTS);
    }
    w->period_s = period;
    w->points   = points;
    w->hist     = heap_caps_calloc(points, sizeof(float), MALLOC_CAP_DEFAULT);
    if (NULL == w->hist) {
      FAIL("Out of memory");
    }
  }
  return true;
}

static void
layout_free(layout_t *lay)
{
  if (NULL == lay) {
    return;
  }
  for (int i = 0; i < lay->nimages; i++) {
    free(lay->images[i].bits);
  }
  for (int i = 0; i < lay->nscreens; i++) {
    for (int k = 0; k < lay->screens[i].lines.n; k++) {
      free(lay->screens[i].lines.text[k]);
    }
    for (int k = 0; k < lay->screens[i].nwidgets; k++) {
      free(lay->screens[i].widgets[k].hist);
    }
  }
  for (int i = 0; i < lay->nalarms; i++) {
    for (int k = 0; k < lay->alarms[i].lines.n; k++) {
      free(lay->alarms[i].lines.text[k]);
    }
  }
  free(lay);
}

static bool
layout_parse_json(const cJSON *root, layout_t *lay, char *err, size_t errsize)
{
  if (!cJSON_IsObject(root)) {
    FAIL("The layout is not a JSON object");
  }

  const cJSON *set     = cJSON_GetObjectItemCaseSensitive(root, "settings");
  lay->scroll_ms       = jint(set, "scrollSpeed", 300);
  lay->scroll_delay_ms = jint(set, "scrollDelay", 1500);
  lay->scroll_gap      = jint(set, "scrollGap", 4);
  lay->message_s       = jint(set, "messageTime", 10);
  strlcpy(lay->stale_text, jstr(set, "staleText", "--"), sizeof(lay->stale_text));
  if ((lay->scroll_ms < 50) || (lay->scroll_ms > 5000)) {
    FAIL("settings.scrollSpeed: 50-5000 ms per step");
  }
  int trans = name_index(s_trans_names, sizeof(s_trans_names) / sizeof(s_trans_names[0]),
                         jstr(set, "transition", "slide"), -1);
  if (trans < 0) {
    FAIL("settings.transition: none, fade, slide, slide-up, cover, wipe, iris, blinds, dissolve or random");
  }
  lay->trans    = trans;
  int trans_ms  = jint(set, "transitionTime", 400);
  if ((trans_ms < 50) || (trans_ms > 3000)) {
    FAIL("settings.transitionTime: 50-3000 ms");
  }
  lay->trans_ms = trans_ms;

  // Variables
  const cJSON *arr = cJSON_GetObjectItemCaseSensitive(root, "vars");
  const cJSON *o;
  cJSON_ArrayForEach(o, arr)
  {
    if (lay->nvars >= MAX_VARS) {
      FAIL("At most %d variables", MAX_VARS);
    }
    var_t *v         = &lay->vars[lay->nvars];
    const char *name = jstr(o, "name", "");
    if (!check_name(name, "Variable", lay->nvars, err, errsize)) {
      return false;
    }
    strlcpy(v->name, name, sizeof(v->name));
    for (int k = 0; k < lay->nvars; k++) {
      if (0 == strcmp(lay->vars[k].name, name)) {
        FAIL("Variable '%s' is defined twice", name);
      }
    }
    static const char *const reserved[] = { "time",   "date",    "datetime", "ip",     "guid",   "name",  "rssi",
                                            "ssid",   "uptime",  "heap",     "battery",     "version", "zone",  "subzone", "screen",
                                            "screens", "alarms", "param",    "event",  "alarm",  "img",   "glyph",
                                            "icon" };
    for (size_t k = 0; k < sizeof(reserved) / sizeof(reserved[0]); k++) {
      if (0 == strcmp(reserved[k], name)) {
        FAIL("Variable '%s': the name is used by a built in marker", name);
      }
    }
    if (!parse_filter(o, &v->f, "Variable", name, err, errsize)) {
      return false;
    }
    const char *kind = jstr(o, "value", "auto");
    v->kind          = VK_AUTO;
    bool found       = false;
    for (size_t k = 0; k < sizeof(s_kind_names) / sizeof(s_kind_names[0]); k++) {
      if (0 == strcmp(kind, s_kind_names[k])) {
        v->kind = (var_kind_t) k;
        found   = true;
      }
    }
    if (!found) {
      FAIL("Variable '%s': unknown value kind '%s'", name, kind);
    }
    int off = jint(o, "offset", 0);
    if ((off < 0) || (off >= DATA_MAX)) {
      FAIL("Variable '%s': offset 0-%d", name, DATA_MAX - 1);
    }
    v->offset  = off;
    v->bit     = jint(o, "bit", 0) & 7;
    v->scale   = jnum(o, "scale", 1.0);
    v->add     = jnum(o, "add", 0.0);
    v->stale_s = jint(o, "stale", 0);
    strlcpy(v->format, jstr(o, "format", ""), sizeof(v->format));
    if (v->format[0]) {
      char tmp[32];
      if (!fmt_number(tmp, sizeof(tmp), v->format, 1.0)) {
        FAIL("Variable '%s': format '%s' must have one number conversion such as %%.1f or %%d", name, v->format);
      }
    }
    strlcpy(v->unit, jstr(o, "unit", ""), sizeof(v->unit));
    strlcpy(v->stale_text, jstr(o, "staleText", ""), sizeof(v->stale_text));
    const cJSON *map = cJSON_GetObjectItemCaseSensitive(o, "map");
    const cJSON *m;
    cJSON_ArrayForEach(m, map)
    {
      // [value, "text"] pairs
      if (v->nmap >= MAX_MAP) {
        FAIL("Variable '%s': at most %d map entries", name, MAX_MAP);
      }
      const cJSON *mv = cJSON_GetArrayItem(m, 0);
      const cJSON *mt = cJSON_GetArrayItem(m, 1);
      if (!cJSON_IsNumber(mv) || !cJSON_IsString(mt)) {
        FAIL("Variable '%s': map entries are [value, \"text\"]", name);
      }
      v->map[v->nmap].value = mv->valuedouble;
      strlcpy(v->map[v->nmap].text, mt->valuestring, sizeof(v->map[0].text));
      v->nmap++;
    }
    lay->nvars++;
  }

  // Glyphs (one cell) and images
  arr = cJSON_GetObjectItemCaseSensitive(root, "glyphs");
  cJSON_ArrayForEach(o, arr)
  {
    if (lay->nimages >= MAX_IMAGES) {
      FAIL("At most %d glyphs and images", MAX_IMAGES);
    }
    if (!parse_image(o, &lay->images[lay->nimages], true, lay->nimages, err, errsize)) {
      lay->nimages++; // Free its bits
      return false;
    }
    lay->nimages++;
  }
  arr = cJSON_GetObjectItemCaseSensitive(root, "images");
  cJSON_ArrayForEach(o, arr)
  {
    if (lay->nimages >= MAX_IMAGES) {
      FAIL("At most %d glyphs and images", MAX_IMAGES);
    }
    if (!parse_image(o, &lay->images[lay->nimages], false, lay->nimages, err, errsize)) {
      lay->nimages++;
      return false;
    }
    lay->nimages++;
  }
  for (int i = 0; i < lay->nimages; i++) {
    for (int k = 0; k < i; k++) {
      if (0 == strcmp(lay->images[i].name, lay->images[k].name)) {
        FAIL("Glyph/image '%s' is defined twice", lay->images[i].name);
      }
    }
  }

  // Screens
  arr = cJSON_GetObjectItemCaseSensitive(root, "screens");
  cJSON_ArrayForEach(o, arr)
  {
    if (lay->nscreens >= MAX_SCREENS) {
      FAIL("At most %d screens", MAX_SCREENS);
    }
    screen_t *sc     = &lay->screens[lay->nscreens++];
    const char *name = jstr(o, "name", "");
    if (!check_label(name, "Screen", lay->nscreens - 1, err, errsize)) {
      return false;
    }
    strlcpy(sc->name, name, sizeof(sc->name));
    sc->enabled  = jbool(o, "enabled", true);
    sc->duration = jint(o, "duration", 5);
    sc->big      = (0 == strcmp(jstr(o, "font", "normal"), "big"));
    sc->require  = jbool(o, "requireData", false);
    sc->has_color = parse_color(jstr(o, "color", ""), &sc->r, &sc->g, &sc->b);
    if ((sc->duration < 1) || (sc->duration > 3600)) {
      FAIL("Screen '%s': duration 1-3600 s", name);
    }
    const char *tr = jstr(o, "transition", "");
    sc->trans      = *tr ? name_index(s_trans_names, sizeof(s_trans_names) / sizeof(s_trans_names[0]), tr, -2) : -1;
    if (-2 == sc->trans) {
      FAIL("Screen '%s': transition '%s' is not known", name, tr);
    }
    if (!parse_lines(cJSON_GetObjectItemCaseSensitive(o, "lines"), &sc->lines, "Screen", name, err, errsize)) {
      return false;
    }
    const cJSON *ovs = cJSON_GetObjectItemCaseSensitive(o, "images");
    const cJSON *ov;
    cJSON_ArrayForEach(ov, ovs)
    {
      if (sc->noverlays >= MAX_OVERLAYS) {
        FAIL("Screen '%s': at most %d images", name, MAX_OVERLAYS);
      }
      int img = -1;
      for (int k = 0; k < lay->nimages; k++) {
        if (0 == strcmp(lay->images[k].name, jstr(ov, "name", ""))) {
          img = k;
        }
      }
      if (img < 0) {
        FAIL("Screen '%s': no image '%s'", name, jstr(ov, "name", ""));
      }
      sc->ov[sc->noverlays].img = img;
      sc->ov[sc->noverlays].x   = jint(ov, "x", 0);
      sc->ov[sc->noverlays].y   = jint(ov, "y", 0);
      sc->noverlays++;
    }
    const cJSON *wds = cJSON_GetObjectItemCaseSensitive(o, "widgets");
    const cJSON *wd;
    cJSON_ArrayForEach(wd, wds)
    {
      if (sc->nwidgets >= MAX_WIDGETS) {
        FAIL("Screen '%s': at most %d widgets", name, MAX_WIDGETS);
      }
      if (!parse_widget(wd, lay, &sc->widgets[sc->nwidgets], name, sc->nwidgets + 1, err, errsize)) {
        return false;
      }
      if (sc->widgets[sc->nwidgets].var >= 0) {
        sc->uses |= 1u << sc->widgets[sc->nwidgets].var;
      }
      sc->nwidgets++;
    }
    for (int k = 0; k < sc->lines.n; k++) {
      sc->uses |= template_uses(lay, sc->lines.text[k]);
    }
  }

  // Alarms
  arr = cJSON_GetObjectItemCaseSensitive(root, "alarms");
  cJSON_ArrayForEach(o, arr)
  {
    if (lay->nalarms >= MAX_ALARMS) {
      FAIL("At most %d alarms", MAX_ALARMS);
    }
    alarm_t *al      = &lay->alarms[lay->nalarms++];
    const char *name = jstr(o, "name", "");
    if (!check_label(name, "Alarm", lay->nalarms - 1, err, errsize)) {
      return false;
    }
    strlcpy(al->name, name, sizeof(al->name));
    if (!parse_filter(o, &al->f, "Alarm", name, err, errsize)) {
      return false;
    }
    al->clear_class = jint(o, "clearClass", -1);
    al->clear_type  = jint(o, "clearType", -1);
    al->blink_ms    = jint(o, "blink", 500);
    const char *bm  = jstr(o, "blinkMode", "backlight");
    al->blink_mode  = (0 == strcmp(bm, "display")) ? 2 : (0 == strcmp(bm, "both")) ? 3 : (0 == strcmp(bm, "none")) ? 0 : 1;
    al->timeout_s   = jint(o, "timeout", 0);
    al->has_color   = parse_color(jstr(o, "color", ""), &al->r, &al->g, &al->b);
    if (al->blink_ms && (al->blink_ms < 100)) {
      FAIL("Alarm '%s': blink 0 (off) or at least 100 ms", name);
    }
    if (!parse_lines(cJSON_GetObjectItemCaseSensitive(o, "lines"), &al->lines, "Alarm", name, err, errsize)) {
      return false;
    }
  }
  return true;
}

static layout_t *
layout_parse(const char *json, char *err, size_t errsize)
{
  layout_t *lay = heap_caps_calloc(1, sizeof(layout_t), MALLOC_CAP_DEFAULT);
  if (NULL == lay) {
    snprintf(err, errsize, "Out of memory");
    return NULL;
  }
  cJSON *root = cJSON_Parse(json);
  if (NULL == root) {
    snprintf(err, errsize, "Not valid JSON (near '%.20s')", cJSON_GetErrorPtr() ? cJSON_GetErrorPtr() : "");
    layout_free(lay);
    return NULL;
  }
  bool ok = layout_parse_json(root, lay, err, errsize);
  cJSON_Delete(root);
  if (!ok) {
    layout_free(lay);
    return NULL;
  }
  return lay;
}

static const char *
widget_var_name(const layout_t *lay, const widget_t *w)
{
  return (w->var >= 0) ? lay->vars[w->var].name : s_widget_builtins[w->builtin];
}

// Keep the values of variables (and alarm states) that are in both layouts
static void
layout_carry_state(layout_t *to, const layout_t *from)
{
  if (NULL == from) {
    return;
  }
  for (int i = 0; i < to->nvars; i++) {
    for (int k = 0; k < from->nvars; k++) {
      if (0 == strcmp(to->vars[i].name, from->vars[k].name)) {
        var_t *t       = &to->vars[i];
        const var_t *f = &from->vars[k];
        t->valid       = f->valid;
        t->value       = f->value;
        t->min         = f->min;
        t->max         = f->max;
        t->unit_code   = f->unit_code;
        t->mtype       = f->mtype;
        t->count       = f->count;
        t->last_ms     = f->last_ms;
        t->ev          = f->ev;
        memcpy(t->text, f->text, sizeof(t->text));
      }
    }
  }
  // Chart history, where a screen of the same name has a chart of the same
  // variable, period and points
  for (int i = 0; i < to->nscreens; i++) {
    for (int k = 0; k < from->nscreens; k++) {
      if (0 != strcmp(to->screens[i].name, from->screens[k].name)) {
        continue;
      }
      for (int a = 0; a < to->screens[i].nwidgets; a++) {
        widget_t *tw = &to->screens[i].widgets[a];
        for (int b = 0; (WT_CHART == tw->type) && (b < from->screens[k].nwidgets); b++) {
          const widget_t *fw = &from->screens[k].widgets[b];
          if ((WT_CHART == fw->type) && (fw->period_s == tw->period_s) && (fw->points == tw->points) &&
              (0 == strcmp(widget_var_name(to, tw), widget_var_name(from, fw)))) {
            memcpy(tw->hist, fw->hist, tw->points * sizeof(float));
            tw->nhist       = fw->nhist;
            tw->last_sample = fw->last_sample;
            break;
          }
        }
      }
    }
  }
}

static bool
mount_storage(void)
{
  static bool mounted;
  if (mounted) {
    return true;
  }
  esp_vfs_spiffs_conf_t conf = {
    .base_path              = DISPLAY_STORAGE_BASE,
    .partition_label        = "storage",
    .max_files              = 4,
    .format_if_mount_failed = true,
  };
  esp_err_t rv = esp_vfs_spiffs_register(&conf);
  if (ESP_OK != rv) {
    ESP_LOGE(TAG, "Failed to mount the storage partition (%s)", esp_err_to_name(rv));
    return false;
  }
  mounted = true;
  return true;
}

static char *
read_file(const char *path, size_t max)
{
  FILE *f = fopen(path, "r");
  if (NULL == f) {
    return NULL;
  }
  struct stat st;
  if ((0 != stat(path, &st)) || (st.st_size <= 0) || ((size_t) st.st_size > max)) {
    fclose(f);
    return NULL;
  }
  char *buf = malloc(st.st_size + 1);
  if (NULL != buf) {
    size_t n = fread(buf, 1, st.st_size, f);
    buf[n]   = '\0';
  }
  fclose(f);
  return buf;
}

static esp_err_t
write_file(const char *path, const char *text)
{
  char tmp[64];
  snprintf(tmp, sizeof(tmp), "%s.new", path);
  FILE *f = fopen(tmp, "w");
  if (NULL == f) {
    return ESP_FAIL;
  }
  size_t len = strlen(text);
  size_t n   = fwrite(text, 1, len, f);
  fclose(f);
  if (n != len) {
    unlink(tmp);
    return ESP_FAIL;
  }
  unlink(path);
  return (0 == rename(tmp, path)) ? ESP_OK : ESP_FAIL;
}

// ============================================================================
//                           Hardware settings
// ============================================================================

static const char *const s_theme_names[] = { "dark", "lcd" };

static int
name_index(const char *const *names, int n, const char *name, int def)
{
  for (int i = 0; i < n; i++) {
    if (0 == strcmp(names[i], name)) {
      return i;
    }
  }
  return def;
}

static void
hwcfg_defaults(hwcfg_t *hw)
{
  memset(hw, 0, sizeof(*hw));
  lcd_config_defaults(&hw->lcd);
  hw->charset = CHARSET_TFT;
  strlcpy(hw->tz, DEFAULT_TZ, sizeof(hw->tz));
}

// The display settings as JSON:
//   {"cols":20,"rows":6,"theme":"dark","flip":false,"dots":true,"maxFont":0,
//    "charset":"TFT","timezone":"CET-1CEST,M3.5.0,M10.5.0/3"}
static cJSON *
hwcfg_to_cjson(const hwcfg_t *hw)
{
  const lcd_config_t *c = &hw->lcd;
  cJSON *root           = cJSON_CreateObject();
  cJSON_AddNumberToObject(root, "cols", c->cols);
  cJSON_AddNumberToObject(root, "rows", c->rows);
  cJSON_AddStringToObject(root, "theme", s_theme_names[c->theme]);
  cJSON_AddBoolToObject(root, "flip", c->flip);
  cJSON_AddBoolToObject(root, "dots", c->dots);
  cJSON_AddNumberToObject(root, "maxFont", c->max_font);
  cJSON_AddStringToObject(root, "charset", charmap_name(hw->charset));
  cJSON_AddStringToObject(root, "timezone", hw->tz);
  return root;
}

static bool
hwcfg_parse(const char *json, hwcfg_t *hw, char *err, size_t errsize)
{
  hwcfg_defaults(hw);
  cJSON *root = cJSON_Parse(json);
  if (!cJSON_IsObject(root)) {
    cJSON_Delete(root);
    FAIL("Not valid JSON");
  }
  lcd_config_t *c = &hw->lcd;
  c->cols         = jint(root, "cols", c->cols);
  c->rows         = jint(root, "rows", c->rows);
  c->theme        = name_index(s_theme_names, 2, jstr(root, "theme", "dark"), LCD_THEME_DARK);
  c->flip         = jbool(root, "flip", c->flip);
  c->dots         = jbool(root, "dots", c->dots);
  c->max_font     = jint(root, "maxFont", 0);
  // The TFT's fonts have the TFT character set only
  hw->charset = CHARSET_TFT;
  strlcpy(hw->tz, jstr(root, "timezone", DEFAULT_TZ), sizeof(hw->tz));
  cJSON_Delete(root);

  if ((c->cols < 8) || (c->cols > LCD_MAX_COLS) || (c->rows < 1) || (c->rows > LCD_MAX_ROWS)) {
    FAIL("Size: 8-%d columns and 1-%d rows", LCD_MAX_COLS, LCD_MAX_ROWS);
  }
  return true;
}

static void
hwcfg_load(void)
{
  nvs_handle_t h;
  hwcfg_defaults(&s_hw);
  if (ESP_OK != nvs_open(NVS_NAMESPACE, NVS_READONLY, &h)) {
    return;
  }
  size_t len = 0;
  if ((ESP_OK == nvs_get_str(h, NVS_KEY_HWCFG, NULL, &len)) && (len > 0) && (len <= DISPLAY_HWCFG_MAX)) {
    char *json = malloc(len);
    if ((NULL != json) && (ESP_OK == nvs_get_str(h, NVS_KEY_HWCFG, json, &len))) {
      char err[96];
      hwcfg_t hw;
      if (hwcfg_parse(json, &hw, err, sizeof(err))) {
        s_hw = hw;
      }
      else {
        ESP_LOGE(TAG, "Saved hardware settings: %s. Using the defaults.", err);
      }
    }
    free(json);
  }
  nvs_close(h);
}

// ============================================================================
//                                  Task
// ============================================================================

static void
apply_tz(void)
{
  setenv("TZ", s_hw.tz, 1);
  tzset();
}

static void
display_task(void *arg)
{
  uint8_t cells[LCD_MAX_ROWS * LCD_MAX_COLS];
  uint8_t glyphs[LCD_GLYPHS][8];
  uint8_t nglyphs;
  int64_t last_retry = 0;

  lcd_init(&s_hw.lcd);

  for (;;) {
    vscp_event_t *pev = NULL;
    if (pdTRUE == xQueueReceive(s_queue, &pev, pdMS_TO_TICKS(TICK_MS))) {
      lock();
      int n = 0;
      do {
        handle_event(pev);
        vscp_fwhlp_deleteEvent(&pev);
      } while ((++n < 16) && (pdTRUE == xQueueReceive(s_queue, &pev, 0)));
      unlock();
    }

    int64_t now = now_ms();
    lock();

    // New hardware settings
    bool reinit = s_hw_changed;
    lcd_config_t lcdcfg = { 0 };
    if (reinit) {
      s_hw_changed = false;
      lcdcfg       = s_hw.lcd;
      apply_tz();
    }

    // Timeouts
    for (int i = 0; i < s_layout->nalarms; i++) {
      alarm_t *al = &s_layout->alarms[i];
      if (al->active && al->timeout_s && ((now - al->since) > (int64_t) al->timeout_s * 1000)) {
        ESP_LOGI(TAG, "Alarm '%s' timed out", al->name);
        al->active = false;
      }
    }
    uint16_t mt = s.msg_time_s ? s.msg_time_s : s_layout->message_s;
    if (s.msg_visible && mt && ((now - s.msg_since) > (int64_t) mt * 1000)) {
      s.msg_visible = false;
      s.msg_time_s  = 0;
    }

    // Screen rotation
    if ((DISPLAY_MODE_SCREEN == s.mode) && (s.ctrl & DISPLAY_CTRL_ROTATE) && (s.screen >= 0) &&
        (s.screen < s_layout->nscreens) &&
        ((now - s.screen_since) >= (int64_t) s_layout->screens[s.screen].duration * 1000)) {
      int next = screen_step(s.screen, 1, now);
      goto_screen((next >= 0) ? next : s.screen, 1);
    }

    sample_charts(now);
    render_frame(now);

    // A new screen comes in with its transition
    lcd_trans_t trans = LCD_TRANS_NONE;
    int trans_dir     = 1;
    int trans_ms      = 0;
    if (s.trans_pending) {
      s.trans_pending = false;
      if ((DISPLAY_MODE_SCREEN == s.mode) && (s.screen >= 0)) {
        int t = s_layout->screens[s.screen].trans;
        if (t < 0) {
          t = s_layout->trans;
        }
        if (TRANS_RANDOM == t) {
          t = 1 + (int) (esp_random() % (LCD_TRANS_COUNT - 1));
        }
        trans     = (lcd_trans_t) t;
        trans_dir = s.trans_dir;
        trans_ms  = s_layout->trans_ms;
        if (LCD_TRANS_NONE != trans) {
          s.trans_last     = trans;
          s.trans_last_dir = trans_dir;
          s.trans_seq++;
        }
      }
    }
    memcpy(cells, s.cells, sizeof(cells));
    static lcd_shape_t shapes[LCD_MAX_SHAPES];
    uint32_t rowc[LCD_MAX_ROWS];
    int nshapes = s.nshapes;
    memcpy(shapes, s.shapes, nshapes * sizeof(lcd_shape_t));
    memcpy(rowc, s.rowc, sizeof(rowc));
    memcpy(glyphs, s.glyphs, sizeof(glyphs));
    nglyphs           = s.nglyphs;
    bool lcd_on       = s.lcd_on;
    bool bl_on        = s.bl_on;
    uint8_t r = s.bl_r, g = s.bl_g, b = s.bl_b;
    uint8_t contrast  = s.contrast;
    static uint8_t qr[LCD_QR_MAX * LCD_QR_MAX];
    int qr_size       = -1; // -1: no change
    if (s.qr_changed) {
      s.qr_changed = false;
      qr_size      = s.qr_size;
      memcpy(qr, s.qr, (size_t) qr_size * qr_size);
    }
    unlock();

    // The LCD is driven outside the lock
    if (reinit) {
      lcd_init(&lcdcfg);
    }
    if (!lcd_ok() && ((now - last_retry) > LCD_RETRY_MS)) {
      last_retry = now;
      lcd_refresh();
    }
    lcd_contrast(contrast);
    for (int i = 0; i < nglyphs; i++) {
      lcd_define_glyph(i, glyphs[i]);
    }
    lcd_write_shapes(shapes, nshapes);
    lcd_row_colours(rowc);
    lcd_write_frame(cells);
    lcd_display_on(lcd_on);
    lcd_backlight(bl_on, r, g, b);
    if (qr_size >= 0) {
      lcd_qr(qr, qr_size);
    }
    if (LCD_TRANS_NONE != trans) {
      lcd_transition(trans, trans_dir, trans_ms); // lcd_flush() animates
    }
    lcd_flush(); // Draws what changed
  }
}

// ============================================================================
//                                   API
// ============================================================================

esp_err_t
display_start(void)
{
  s_lock  = xSemaphoreCreateMutex();
  s_queue = xQueueCreate(QUEUE_LEN, sizeof(vscp_event_t *));
  if ((NULL == s_lock) || (NULL == s_queue)) {
    return ESP_ERR_NO_MEM;
  }

  s.ctrl       = DISPLAY_CTRL_DEFAULT;
  s.brightness = 255;
  s.r = s.g = s.b = 255;
  s.contrast      = 40;
  s.on_cmd        = true;
  s.bl_cmd        = true;
  s.led_mode      = 1;
  s.screen        = -1;
  s.status_on     = true;
  strlcpy(s.status[0], g_persistent.nodeName, sizeof(s.status[0]));
  strlcpy(s.status[1], "Starting...", sizeof(s.status[1]));

  hwcfg_load();
  apply_tz();

  char err[128] = "";
  if (mount_storage()) {
    char *json = read_file(DISPLAY_LAYOUT_PATH, DISPLAY_LAYOUT_MAX);
    if (NULL != json) {
      s_layout = layout_parse(json, err, sizeof(err));
      if (NULL == s_layout) {
        ESP_LOGE(TAG, "Saved layout: %s. Using the built in layout.", err);
        free(json);
      }
      else {
        s_layout_src = json;
      }
    }
  }
  if (NULL == s_layout) {
    s_layout = layout_parse(default_layout_json_start, err, sizeof(err));
    if (NULL == s_layout) {
      ESP_LOGE(TAG, "Built in layout: %s", err);
      s_layout = calloc(1, sizeof(layout_t)); // Empty: name and IP address
      if (NULL == s_layout) {
        return ESP_ERR_NO_MEM;
      }
      s_layout->scroll_ms = 300;
      s_layout->trans_ms  = 400;
      strlcpy(s_layout->stale_text, "--", sizeof(s_layout->stale_text));
    }
  }
  ESP_LOGI(TAG,
           "Layout: %d variables, %d screens, %d images, %d alarms",
           s_layout->nvars,
           s_layout->nscreens,
           s_layout->nimages,
           s_layout->nalarms);

  if (pdPASS != xTaskCreate(display_task, "display", TASK_STACK, NULL, TASK_PRIO, NULL)) {
    return ESP_ERR_NO_MEM;
  }
  return ESP_OK;
}

void
display_feed_event(const vscp_event_t *pev)
{
  if ((NULL == pev) || (NULL == s_queue)) {
    return;
  }
  vscp_event_t *pnew = vscp_fwhlp_mkEventCopy(pev);
  if (NULL == pnew) {
    return;
  }
  if (pdTRUE != xQueueSend(s_queue, &pnew, 0)) {
    vscp_fwhlp_deleteEvent(&pnew);
    s.dropped++;
  }
}

void
display_command(display_cmd_t cmd, int arg)
{
  if (NULL == s_lock) {
    return;
  }
  lock();
  int64_t now = now_ms();
  switch (cmd) {
    case DISPLAY_CMD_NEXT:
    case DISPLAY_CMD_PREV: {
      int dir  = (DISPLAY_CMD_NEXT == cmd) ? 1 : -1;
      int next = screen_step(s.screen, dir, now);
      if (next >= 0) {
        goto_screen(next, dir);
      }
    } break;
    case DISPLAY_CMD_GOTO:
      if ((arg >= 0) && (arg < s_layout->nscreens)) {
        goto_screen(arg, (arg < s.screen) ? -1 : 1);
      }
      break;
    case DISPLAY_CMD_ON:
      s.on_cmd = (2 == arg) ? !s.on_cmd : (0 != arg);
      break;
    case DISPLAY_CMD_BACKLIGHT:
      s.bl_cmd = (2 == arg) ? !s.bl_cmd : (0 != arg);
      break;
    case DISPLAY_CMD_ACK_ALARMS:
      for (int i = 0; i < s_layout->nalarms; i++) {
        s_layout->alarms[i].active = false;
      }
      break;
    case DISPLAY_CMD_ALARM:
      if ((arg >= 0) && (arg < s_layout->nalarms)) {
        alarm_t *al = &s_layout->alarms[arg];
        if (!al->active) {
          al->since = now;
        }
        al->active = true;
        al->count++;
      }
      break;
    case DISPLAY_CMD_ROTATE:
      if ((2 == arg) ? !(s.ctrl & DISPLAY_CTRL_ROTATE) : (0 != arg)) {
        s.ctrl |= DISPLAY_CTRL_ROTATE;
      }
      else {
        s.ctrl &= ~DISPLAY_CTRL_ROTATE;
      }
      break;
    case DISPLAY_CMD_CLEAR_MESSAGE:
      s.msg_visible = false;
      break;
    case DISPLAY_CMD_BUTTON:
      if (active_alarm()) {
        for (int i = 0; i < s_layout->nalarms; i++) {
          s_layout->alarms[i].active = false;
        }
      }
      else if (s.msg_visible) {
        s.msg_visible = false;
      }
      else {
        int next = screen_step(s.screen, arg ? -1 : 1, now);
        if (next >= 0) {
          goto_screen(next, arg ? -1 : 1);
        }
      }
      break;
  }
  unlock();
}

void
display_status(const char *line1, const char *line2)
{
  if (NULL == s_lock) {
    return;
  }
  lock();
  if ((NULL == line1) && (NULL == line2)) {
    s.status_on = false;
    if (s.qr_size) {
      s.qr_size    = 0;
      s.qr_changed = true;
    }
  }
  else {
    strlcpy(s.status[0], line1 ? line1 : "", sizeof(s.status[0]));
    strlcpy(s.status[1], line2 ? line2 : "", sizeof(s.status[1]));
    s.status_on = true;
  }
  unlock();
}

void
display_qr(const uint8_t *modules, int size)
{
  if (NULL == s_lock) {
    return;
  }
  lock();
  if ((NULL != modules) && (size > 0) && (size <= LCD_QR_MAX)) {
    memcpy(s.qr, modules, size * size);
    s.qr_size = size;
  }
  else {
    s.qr_size = 0;
  }
  s.qr_changed = true;
  unlock();
}

void
display_message(const char *text, uint16_t seconds)
{
  if (NULL == s_lock) {
    return;
  }
  lock();
  strlcpy(s.msg_text, text, sizeof(s.msg_text));
  s.msg_raw_len = 0;
  s.msg_kind   = MSG_TEXT;
  s.msg_time_s = seconds;
  show_message();
  unlock();
}

void
display_set_ip(uint32_t addr)
{
  s.ip = addr;
}

void
display_set_control(uint8_t ctrl)
{
  s.ctrl = ctrl;
}

void
display_set_brightness(uint8_t level)
{
  s.brightness = level;
}

void
display_set_color(uint8_t r, uint8_t g, uint8_t b)
{
  s.r              = r;
  s.g              = g;
  s.b              = b;
  s.color_override = false;
}

void
display_set_contrast(uint8_t duty)
{
  s.contrast = duty;
}

void
display_set_zone(uint8_t zone, uint8_t subzone)
{
  s.zone    = zone;
  s.subzone = subzone;
}

uint8_t
display_get_screen(void)
{
  return (s.screen < 0) ? 0 : (uint8_t) s.screen;
}

uint8_t
display_get_screen_count(void)
{
  return (NULL != s_layout) ? s_layout->nscreens : 0;
}

uint8_t
display_get_status(void)
{
  uint8_t st = 0;
  if (DISPLAY_MODE_ALARM == s.mode) {
    st |= 0x01;
  }
  if (s.msg_visible) {
    st |= 0x02;
  }
  if (s.lcd_on) {
    st |= 0x04;
  }
  if (s.bl_on) {
    st |= 0x08;
  }
  if (lcd_ok()) {
    st |= 0x80;
  }
  return st;
}

uint8_t
display_get_alarms(void)
{
  uint8_t bits = 0;
  if (NULL == s_layout) {
    return 0;
  }
  for (int i = 0; (i < s_layout->nalarms) && (i < 8); i++) {
    if (s_layout->alarms[i].active) {
      bits |= 1 << i;
    }
  }
  return bits;
}

static const char *const s_mode_names[] = { "status", "screen", "message", "alarm" };

char *
display_state_json(void)
{
  cJSON *root = cJSON_CreateObject();
  if (NULL == root) {
    return NULL;
  }
  lock();
  const int rows = s_hw.lcd.rows;
  const int cols = s_hw.lcd.cols;
  cJSON_AddNumberToObject(root, "cols", cols);
  cJSON_AddNumberToObject(root, "rows", rows);
  cJSON_AddStringToObject(root, "charset", charmap_name(s_hw.charset));
  // How the TFT draws it (lcd.h): the web view draws the same
  cJSON_AddStringToObject(root, "theme", s_theme_names[s_hw.lcd.theme]);
  cJSON_AddBoolToObject(root, "dots", s_hw.lcd.dots);
  int fsize, fadv, fheight, fascent;
  lcd_font_info(&fsize, &fadv, &fheight, &fascent);
  cJSON *font = cJSON_AddObjectToObject(root, "font");
  cJSON_AddNumberToObject(font, "size", fsize);
  cJSON_AddNumberToObject(font, "adv", fadv);
  cJSON_AddNumberToObject(font, "height", fheight);
  cJSON_AddNumberToObject(font, "ascent", fascent);
  char ipbuf[16];
  snprintf(ipbuf, sizeof(ipbuf), "%u.%u.%u.%u", (unsigned) (s.ip & 0xff), (unsigned) ((s.ip >> 8) & 0xff),
           (unsigned) ((s.ip >> 16) & 0xff), (unsigned) (s.ip >> 24));
  cJSON_AddStringToObject(root, "ip", ipbuf);
  cJSON_AddStringToObject(root, "name", g_persistent.nodeName);

  // The text as the display shows it; user glyph n is U+E000 + n
  cJSON *lines = cJSON_AddArrayToObject(root, "lines");
  for (int r = 0; r < rows; r++) {
    char line[LCD_MAX_COLS * 4 + 1];
    size_t n = 0;
    for (int c = 0; c < cols; c++) {
      uint8_t code = s.cells[r * cols + c];
      uint32_t cp  = ((code >= LCD_GLYPH_BASE) && (code < LCD_GLYPH_BASE + LCD_GLYPHS))
                       ? CHARMAP_PUA_BASE + (code - LCD_GLYPH_BASE)
                       : charmap_from_lcd(s_hw.charset, code);
      n += utf8_put(line + n, sizeof(line) - 1 - n, cp);
    }
    line[n] = '\0';
    cJSON_AddItemToArray(lines, cJSON_CreateString(line));
  }
  cJSON *gl = cJSON_AddArrayToObject(root, "glyphs");
  for (int i = 0; i < s.nglyphs; i++) {
    int rowsv[8];
    for (int k = 0; k < 8; k++) {
      rowsv[k] = s.glyphs[i][k];
    }
    cJSON_AddItemToArray(gl, cJSON_CreateIntArray(rowsv, 8));
  }
  // Text colours of the rows (null: the display's) and the shapes, as lcd.h
  cJSON *rc = cJSON_AddArrayToObject(root, "rowColors");
  for (int r = 0; r < rows; r++) {
    if (LCD_ROW_DEFAULT == s.rowc[r]) {
      cJSON_AddItemToArray(rc, cJSON_CreateNull());
    }
    else {
      char c[8];
      snprintf(c, sizeof(c), "#%06lx", (unsigned long) s.rowc[r]);
      cJSON_AddItemToArray(rc, cJSON_CreateString(c));
    }
  }
  cJSON *shs = cJSON_AddArrayToObject(root, "shapes");
  for (int i = 0; i < s.nshapes; i++) {
    const lcd_shape_t *sh = &s.shapes[i];
    cJSON *o              = cJSON_CreateObject();
    char c[8];
    snprintf(c, sizeof(c), "#%02x%02x%02x", sh->r, sh->g, sh->b);
    cJSON_AddStringToObject(o, "type", s_widget_names[sh->type]);
    cJSON_AddNumberToObject(o, "x", sh->x);
    cJSON_AddNumberToObject(o, "y", sh->y);
    cJSON_AddNumberToObject(o, "w", sh->w);
    cJSON_AddNumberToObject(o, "h", sh->h);
    cJSON_AddStringToObject(o, "color", c);
    cJSON_AddBoolToObject(o, "fill", 0 != (sh->flags & LCD_SHAPE_FILL));
    if (LCD_SHAPE_RECT == sh->type) {
      cJSON_AddNumberToObject(o, "radius", sh->radius);
    }
    if ((LCD_SHAPE_BAR == sh->type) || (LCD_SHAPE_GAUGE == sh->type)) {
      cJSON_AddBoolToObject(o, "up", 0 != (sh->flags & LCD_SHAPE_VERTICAL));
      if (sh->flags & LCD_SHAPE_VALID) {
        cJSON_AddNumberToObject(o, "value", sh->value / 1000.0);
      }
    }
    if (LCD_SHAPE_CHART == sh->type) {
      cJSON_AddNumberToObject(o, "span", sh->span);
      cJSON *pts = cJSON_AddArrayToObject(o, "points");
      for (int k = 0; k < sh->npoints; k++) {
        cJSON_AddItemToArray(pts, (LCD_CHART_NONE == sh->points[k]) ? cJSON_CreateNull()
                                                                     : cJSON_CreateNumber(sh->points[k] / 254.0));
      }
    }
    cJSON_AddItemToArray(shs, o);
  }
  cJSON_AddBoolToObject(root, "on", s.lcd_on);
  cJSON_AddBoolToObject(root, "backlight", s.bl_on);
  char color[8];
  snprintf(color, sizeof(color), "#%02x%02x%02x", s.bl_r, s.bl_g, s.bl_b);
  cJSON_AddStringToObject(root, "color", color);
  cJSON_AddStringToObject(root, "mode", s_mode_names[s.mode]);
  cJSON_AddNumberToObject(root, "screen", s.screen);
  if ((s.screen >= 0) && (s.screen < s_layout->nscreens)) {
    cJSON_AddStringToObject(root, "screenName", s_layout->screens[s.screen].name);
  }
  if (s.trans_seq) {
    cJSON *tr = cJSON_AddObjectToObject(root, "transition");
    cJSON_AddStringToObject(tr, "type", s_trans_names[s.trans_last]);
    cJSON_AddNumberToObject(tr, "dir", s.trans_last_dir);
    cJSON_AddNumberToObject(tr, "ms", s_layout->trans_ms);
    cJSON_AddNumberToObject(tr, "seq", s.trans_seq);
  }
  cJSON *scr = cJSON_AddArrayToObject(root, "screens");
  for (int i = 0; i < s_layout->nscreens; i++) {
    cJSON_AddItemToArray(scr, cJSON_CreateString(s_layout->screens[i].name));
  }
  const alarm_t *al = active_alarm();
  if (al) {
    cJSON_AddStringToObject(root, "alarm", al->name);
  }
  cJSON *als = cJSON_AddArrayToObject(root, "alarms");
  for (int i = 0; i < s_layout->nalarms; i++) {
    cJSON *a = cJSON_CreateObject();
    cJSON_AddStringToObject(a, "name", s_layout->alarms[i].name);
    cJSON_AddBoolToObject(a, "active", s_layout->alarms[i].active);
    cJSON_AddNumberToObject(a, "count", s_layout->alarms[i].count);
    cJSON_AddItemToArray(als, a);
  }
  cJSON_AddBoolToObject(root, "rotate", 0 != (s.ctrl & DISPLAY_CTRL_ROTATE));
  cJSON_AddStringToObject(root, "lcd", lcd_status());
  cJSON_AddNumberToObject(root, "dropped", s.dropped);

  int64_t now = now_ms();
  cJSON *vars = cJSON_AddArrayToObject(root, "vars");
  for (int i = 0; i < s_layout->nvars; i++) {
    const var_t *v = &s_layout->vars[i];
    char val[64], unit[16];
    format_var(val, sizeof(val), v, NULL);
    var_field(unit, sizeof(unit), v, "unit", NULL);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "name", v->name);
    cJSON_AddStringToObject(o, "value", val);
    cJSON_AddStringToObject(o, "unit", unit);
    cJSON_AddBoolToObject(o, "valid", var_fresh(v, now));
    cJSON_AddNumberToObject(o, "count", v->count);
    cJSON_AddNumberToObject(o, "age", v->count ? (double) ((now - v->last_ms) / 1000) : -1);
    cJSON_AddItemToArray(vars, o);
  }
  unlock();

  char *json = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);
  return json;
}

char *
display_layout_json(void)
{
  char *json;
  lock();
  json = strdup((NULL != s_layout_src) ? s_layout_src : default_layout_json_start);
  unlock();
  return json;
}

static esp_err_t
use_layout(const char *json, bool save, char *err, size_t errsize)
{
  layout_t *lay = layout_parse(json, err, errsize);
  if (NULL == lay) {
    return ESP_ERR_INVALID_ARG;
  }
  char *src = save ? strdup(json) : NULL;
  if (save) {
    if (NULL == src) {
      layout_free(lay);
      snprintf(err, errsize, "Out of memory");
      return ESP_ERR_NO_MEM;
    }
    if (!mount_storage() || (ESP_OK != write_file(DISPLAY_LAYOUT_PATH, json))) {
      layout_free(lay);
      free(src);
      snprintf(err, errsize, "Failed to save the layout");
      return ESP_FAIL;
    }
  }
  else {
    unlink(DISPLAY_LAYOUT_PATH);
  }

  lock();
  layout_carry_state(lay, s_layout);
  layout_t *old = s_layout;
  s_layout      = lay;
  free(s_layout_src);
  s_layout_src     = src;
  s.screen         = -1; // Start from the first screen
  s.screen_changed = true;
  unlock();
  layout_free(old);
  ESP_LOGI(TAG,
           "New layout: %d variables, %d screens, %d images, %d alarms",
           lay->nvars,
           lay->nscreens,
           lay->nimages,
           lay->nalarms);
  return ESP_OK;
}

esp_err_t
display_set_layout(const char *json, char *err, size_t errsize)
{
  if ((NULL == json) || (strlen(json) > DISPLAY_LAYOUT_MAX)) {
    snprintf(err, errsize, "The layout is larger than %d bytes", DISPLAY_LAYOUT_MAX);
    return ESP_ERR_INVALID_SIZE;
  }
  return use_layout(json, true, err, errsize);
}

esp_err_t
display_reset_layout(void)
{
  char err[96];
  return use_layout(default_layout_json_start, false, err, sizeof(err));
}

char *
display_hwcfg_json(void)
{
  lock();
  cJSON *root = hwcfg_to_cjson(&s_hw);
  unlock();
  cJSON_AddStringToObject(root, "status", lcd_status());
  char *json = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);
  return json;
}

esp_err_t
display_set_hwcfg(const char *json, char *err, size_t errsize)
{
  hwcfg_t hw;
  if ((NULL == json) || (strlen(json) > DISPLAY_HWCFG_MAX)) {
    snprintf(err, errsize, "Too large");
    return ESP_ERR_INVALID_SIZE;
  }
  if (!hwcfg_parse(json, &hw, err, errsize)) {
    return ESP_ERR_INVALID_ARG;
  }

  // Save the settings in normal form
  cJSON *root = hwcfg_to_cjson(&hw);
  char *norm  = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);
  if (NULL == norm) {
    snprintf(err, errsize, "Out of memory");
    return ESP_ERR_NO_MEM;
  }
  nvs_handle_t h;
  esp_err_t rv = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
  if (ESP_OK == rv) {
    rv = nvs_set_str(h, NVS_KEY_HWCFG, norm);
    if (ESP_OK == rv) {
      rv = nvs_commit(h);
    }
    nvs_close(h);
  }
  free(norm);
  if (ESP_OK != rv) {
    snprintf(err, errsize, "Failed to save (%s)", esp_err_to_name(rv));
    return rv;
  }

  lock();
  s_hw         = hw;
  s_hw_changed = true; // The display task starts the LCD again
  memset(s.msg_cells, 0, sizeof(s.msg_cells));
  memset(s.pend_cells, 0, sizeof(s.pend_cells));
  s.cur_row = s.cur_col = 0;
  unlock();
  return ESP_OK;
}
