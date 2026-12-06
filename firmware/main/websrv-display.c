/*
  websrv-display.c - Web pages and JSON API of the display

  VSCP LilyGO T-Display S3 demo (vscp-demo-esp32-lilygo-t-display-s3)

  Pages
    /display      Live view of the display, screen and alarm control, variables
    /cfgdisplay   Display hardware (interface, size, pins, backlight, charset)
    /editor       Template editor (also works as a local file, tools/)

  API (basic authentication with the web interface user)
    GET  /api/display/state     What the display shows, variables, alarms
    GET  /api/display/layout    Layout JSON (variables, screens, glyphs, alarms)
    GET  /api/display/default   The built in layout
    GET  /api/display/hw        Hardware settings
    POST /api/display/layout    New layout (saved)
    POST /api/display/reset     Go back to the built in layout
    POST /api/display/hw        New hardware settings (saved)
    POST /api/display/cmd       {"cmd":"next"|"prev"|"goto"|"on"|"backlight"|"ack"|
                                 "alarm"|"rotate"|"clear"|"message", "arg":n,
                                 "text":"...", "time":s}

  POST requests must be sent as application/json: an HTML form on another
  site can not do that, so a browser that remembers the password can not be
  made to change the display (CSRF). The API answers CORS requests so the
  editor can be used from a file on the computer.

  This file is part of the VSCP (https://www.vscp.org)

  The MIT License (MIT)
  Copyright (C) 2026 Ake Hedman, the VSCP project <info@vscp.org>
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cJSON.h>
#include <esp_app_desc.h>
#include <esp_http_server.h>
#include <esp_log.h>

#include "display.h"
#include "main.h"
#include "websrv-display.h"
#include "websrv.h"

static const char *TAG = "websrv-disp";

extern node_persistent_config_t g_persistent;

// Embedded by CMake (main/web)
extern const char display_body_html_start[] asm("_binary_display_body_html_start");
extern const char cfgdisplay_body_html_start[] asm("_binary_cfgdisplay_body_html_start");
extern const char editor_html_start[] asm("_binary_editor_html_start");
extern const char default_layout_json_start[] asm("_binary_default_layout_json_start");

#define PAGE_BUFSIZE 8192 // The page start template (style) is about 6 kB

static void
cors_headers(httpd_req_t *req)
{
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  httpd_resp_set_hdr(req, "Access-Control-Allow-Headers", "Authorization, Content-Type");
  httpd_resp_set_hdr(req, "Access-Control-Allow-Methods", "GET, POST, OPTIONS");
}

// A page in the web interface frame with an embedded body
static esp_err_t
send_page(httpd_req_t *req, const char *title, const char *body, bool config_back)
{
  char *buf = calloc(PAGE_BUFSIZE, 1);
  if (NULL == buf) {
    return ESP_ERR_NO_MEM;
  }
  const esp_app_desc_t *app = esp_app_get_description();
  httpd_resp_set_type(req, "text/html");
  snprintf(buf, PAGE_BUFSIZE, WEBPAGE_START_TEMPLATE, g_persistent.nodeName, title);
  httpd_resp_send_chunk(req, buf, HTTPD_RESP_USE_STRLEN);
  httpd_resp_send_chunk(req, body, HTTPD_RESP_USE_STRLEN);
  snprintf(buf,
           PAGE_BUFSIZE,
           config_back ? WEBPAGE_CONFIG_END_TEMPLATE : WEBPAGE_END_TEMPLATE,
           web_ui_version(app),
           g_persistent.nodeName);
  httpd_resp_send_chunk(req, buf, HTTPD_RESP_USE_STRLEN);
  httpd_resp_send_chunk(req, NULL, 0);
  free(buf);
  return ESP_OK;
}

// Path of the URI without the query
static bool
uri_is(httpd_req_t *req, const char *path)
{
  size_t len = strlen(path);
  return (0 == strncmp(req->uri, path, len)) &&
         (('\0' == req->uri[len]) || ('?' == req->uri[len]) || (0 == strcmp(req->uri + len, ".html")));
}

esp_err_t
websrv_display_get_handler(httpd_req_t *req)
{
  if (uri_is(req, "/display")) {
    return send_page(req, "Display", display_body_html_start, false);
  }
  if (uri_is(req, "/cfgdisplay")) {
    return send_page(req, "Display hardware", cfgdisplay_body_html_start, true);
  }
  if (uri_is(req, "/editor")) {
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_sendstr(req, editor_html_start);
  }
  if (0 != strncmp(req->uri, "/api/display/", 13)) {
    return ESP_ERR_NOT_FOUND;
  }

  cors_headers(req);
  if (uri_is(req, "/api/display/state")) {
    return web_send_json(req, display_state_json());
  }
  if (uri_is(req, "/api/display/layout")) {
    return web_send_json(req, display_layout_json());
  }
  if (uri_is(req, "/api/display/default")) {
    return web_send_json(req, strdup(default_layout_json_start));
  }
  if (uri_is(req, "/api/display/hw")) {
    return web_send_json(req, display_hwcfg_json());
  }
  httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "No such display API");
  return ESP_OK;
}

static esp_err_t
do_cmd(httpd_req_t *req, const char *body)
{
  cJSON *root = cJSON_Parse(body);
  if (!cJSON_IsObject(root)) {
    cJSON_Delete(root);
    return web_send_result(req, "Not valid JSON");
  }
  const cJSON *jc = cJSON_GetObjectItemCaseSensitive(root, "cmd");
  const cJSON *ja = cJSON_GetObjectItemCaseSensitive(root, "arg");
  const char *cmd = cJSON_IsString(jc) ? jc->valuestring : "";
  int arg         = cJSON_IsNumber(ja) ? ja->valueint : 0;
  const char *err = NULL;

  static const struct {
    const char *name;
    display_cmd_t cmd;
  } cmds[] = {
    { "next", DISPLAY_CMD_NEXT },        { "prev", DISPLAY_CMD_PREV },       { "goto", DISPLAY_CMD_GOTO },
    { "on", DISPLAY_CMD_ON },            { "backlight", DISPLAY_CMD_BACKLIGHT },
    { "ack", DISPLAY_CMD_ACK_ALARMS },   { "alarm", DISPLAY_CMD_ALARM },     { "rotate", DISPLAY_CMD_ROTATE },
    { "clear", DISPLAY_CMD_CLEAR_MESSAGE },
  };

  if (0 == strcmp(cmd, "message")) {
    const cJSON *jt = cJSON_GetObjectItemCaseSensitive(root, "text");
    const cJSON *js = cJSON_GetObjectItemCaseSensitive(root, "time");
    if (cJSON_IsString(jt)) {
      display_message(jt->valuestring, cJSON_IsNumber(js) ? js->valueint : 10);
    }
    else {
      err = "A message needs a text";
    }
  }
  else {
    err = "Unknown command";
    for (size_t i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
      if (0 == strcmp(cmd, cmds[i].name)) {
        display_command(cmds[i].cmd, arg);
        err = NULL;
        break;
      }
    }
  }
  cJSON_Delete(root);
  return web_send_result(req, err);
}

static esp_err_t
api_post_handler(httpd_req_t *req)
{
  cors_headers(req);
  if (!web_authorized(req)) {
    return ESP_OK;
  }

  // Only JSON (see the top of the file)
  char ctype[48] = "";
  if ((ESP_OK != httpd_req_get_hdr_value_str(req, "Content-Type", ctype, sizeof(ctype))) ||
      (0 != strncasecmp(ctype, "application/json", 16))) {
    return web_send_result(req, "Send the request as application/json");
  }

  if (uri_is(req, "/api/display/reset")) {
    return web_send_result(req, (ESP_OK == display_reset_layout()) ? NULL : "Failed");
  }

  const char *rerr = NULL;
  size_t max       = uri_is(req, "/api/display/layout") ? DISPLAY_LAYOUT_MAX : DISPLAY_HWCFG_MAX;
  char *body       = web_recv_body(req, max, &rerr);
  if (NULL == body) {
    return web_send_result(req, rerr);
  }

  char err[160] = "";
  esp_err_t rv;
  if (uri_is(req, "/api/display/layout")) {
    rv = display_set_layout(body, err, sizeof(err));
    free(body);
    return web_send_result(req, (ESP_OK == rv) ? NULL : err);
  }
  if (uri_is(req, "/api/display/hw")) {
    rv = display_set_hwcfg(body, err, sizeof(err));
    free(body);
    return web_send_result(req, (ESP_OK == rv) ? NULL : err);
  }
  if (uri_is(req, "/api/display/cmd")) {
    rv = do_cmd(req, body);
    free(body);
    return rv;
  }
  free(body);
  ESP_LOGD(TAG, "Unknown API %s", req->uri);
  httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "No such display API");
  return ESP_OK;
}

// CORS pre-flight (sent by browsers without credentials)
static esp_err_t
api_options_handler(httpd_req_t *req)
{
  cors_headers(req);
  httpd_resp_set_hdr(req, "Access-Control-Max-Age", "600");
  httpd_resp_set_status(req, "204 No Content");
  return httpd_resp_send(req, NULL, 0);
}

void
websrv_display_register(httpd_handle_t srv)
{
  static const httpd_uri_t post    = { .uri = "/api/display/*", .method = HTTP_POST, .handler = api_post_handler };
  static const httpd_uri_t options = { .uri     = "/api/display/*",
                                       .method  = HTTP_OPTIONS,
                                       .handler = api_options_handler };
  httpd_register_uri_handler(srv, &post);
  httpd_register_uri_handler(srv, &options);
}
