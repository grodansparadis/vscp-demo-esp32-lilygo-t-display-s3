/*
  websrv-display.h - Web pages and JSON API of the display

  VSCP LilyGO T-Display S3 demo (vscp-demo-esp32-lilygo-t-display-s3)

  This file is part of the VSCP (https://www.vscp.org)

  The MIT License (MIT)
  Copyright (C) 2026 Ake Hedman, the VSCP project <info@vscp.org>
*/

#ifndef _VSCP_WEBSRV_DISPLAY_H_
#define _VSCP_WEBSRV_DISPLAY_H_

#include <esp_http_server.h>

/*!
  GET pages and API of the display. Called by the default GET handler after
  the user is authenticated.

  @return ESP_ERR_NOT_FOUND if the URI is not one of the display's
*/
esp_err_t
websrv_display_get_handler(httpd_req_t *req);

/*!
  Register the POST and OPTIONS (CORS) handlers of the API.
*/
void
websrv_display_register(httpd_handle_t srv);

#endif
