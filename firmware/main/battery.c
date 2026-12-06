/*
  battery.c - Battery voltage of the LilyGO T-Display S3

  VSCP LilyGO T-Display S3 demo (vscp-demo-esp32-lilygo-t-display-s3)

  See battery.h. Uses the ADC "oneshot" driver and the chip's factory
  calibration (curve fitting), which turns the raw reading into millivolts.

  This file is part of the VSCP (https://www.vscp.org)

  The MIT License (MIT)
  Copyright (C) 2026 Ake Hedman, the VSCP project <info@vscp.org>
*/

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <esp_adc/adc_cali.h>
#include <esp_adc/adc_cali_scheme.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_log.h>
#include <esp_timer.h>

#include "battery.h"

static const char *TAG = "battery";

#define BAT_CHANNEL ADC_CHANNEL_3 // GPIO4
#define BAT_DIVIDER 2.0f          // 100k/100k on the board
#define BAT_SAMPLES 16            // Averaged
#define BAT_CACHE_US (2 * 1000 * 1000)

static SemaphoreHandle_t s_lock;
static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t s_cali;
static bool s_failed;
static float s_volts = -1;
static int64_t s_when;

static bool
battery_init(void)
{
  adc_oneshot_unit_init_cfg_t ucfg = { .unit_id = ADC_UNIT_1 };
  if (ESP_OK != adc_oneshot_new_unit(&ucfg, &s_adc)) {
    return false;
  }
  adc_oneshot_chan_cfg_t ccfg = { .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT };
  if (ESP_OK != adc_oneshot_config_channel(s_adc, BAT_CHANNEL, &ccfg)) {
    return false;
  }
  adc_cali_curve_fitting_config_t cal = {
    .unit_id  = ADC_UNIT_1,
    .chan     = BAT_CHANNEL,
    .atten    = ADC_ATTEN_DB_12,
    .bitwidth = ADC_BITWIDTH_DEFAULT,
  };
  if (ESP_OK != adc_cali_create_scheme_curve_fitting(&cal, &s_cali)) {
    ESP_LOGW(TAG, "No ADC calibration: the battery voltage is less exact");
    s_cali = NULL;
  }
  return true;
}

float
battery_volts(void)
{
  if (NULL == s_lock) {
    // First call: made from the display task at start up, so no race here
    s_lock = xSemaphoreCreateMutex();
  }
  xSemaphoreTake(s_lock, portMAX_DELAY);
  int64_t now = esp_timer_get_time();
  if (!s_failed && ((s_volts < 0) || ((now - s_when) > BAT_CACHE_US))) {
    if ((NULL == s_adc) && !battery_init()) {
      ESP_LOGE(TAG, "The ADC could not be set up");
      s_failed = true;
    }
    else {
      int sum = 0, n = 0;
      for (int i = 0; i < BAT_SAMPLES; i++) {
        int raw, mv;
        if (ESP_OK != adc_oneshot_read(s_adc, BAT_CHANNEL, &raw)) {
          continue;
        }
        if ((NULL == s_cali) || (ESP_OK != adc_cali_raw_to_voltage(s_cali, raw, &mv))) {
          mv = raw * 3100 / 4095; // Rough, without calibration
        }
        sum += mv;
        n++;
      }
      if (n) {
        s_volts = BAT_DIVIDER * sum / n / 1000.0f;
        s_when  = now;
      }
    }
  }
  float v = s_volts;
  xSemaphoreGive(s_lock);
  return v;
}
