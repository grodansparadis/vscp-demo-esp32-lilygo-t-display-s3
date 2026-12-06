/*
  battery.h - Battery voltage of the LilyGO T-Display S3

  VSCP LilyGO T-Display S3 demo (vscp-demo-esp32-lilygo-t-display-s3)

  The board charges a single cell LiPo (JST 1.25 mm connector on the back)
  from USB. The cell voltage, halved by a divider, is on GPIO4 (ADC1
  channel 3). Without a battery the charger's output (about 4.2-5 V while
  USB is in) is measured instead.

  This file is part of the VSCP (https://www.vscp.org)

  The MIT License (MIT)
  Copyright (C) 2026 Ake Hedman, the VSCP project <info@vscp.org>
*/

#ifndef _VSCP_BATTERY_H_
#define _VSCP_BATTERY_H_

/*!
  @return The battery voltage in volts, measured at most every two seconds
          (a cached value in between), or a negative value if the ADC could
          not be used. Thread safe.
*/
float
battery_volts(void);

#endif
