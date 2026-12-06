#pragma once

#define WS154_EPD_PWR 6 /* active-low AO3401 panel supply switch */
#define WS154_EPD_BUSY 8
#define WS154_EPD_RST 9
#define WS154_EPD_DC 10
#define WS154_EPD_CS 11
#define WS154_EPD_CLK 12
#define WS154_EPD_MOSI 13

#define WS154_BTN_BOOT 0 /* RTC-capable: ext0 deep-sleep wake */
#define WS154_BTN_PWR 18

#define WS154_BATTERY_LATCH 17 /* HIGH keeps the battery connected */

#define WS154_CODEC_RAIL 42 /* active low: LOW powers the ES8311 and the RTC's I2C pull-ups */
#define WS154_AMP_ENABLE 46

#define WS154_I2S_MCLK 14
#define WS154_I2S_BCLK 15
#define WS154_I2S_LRCLK 38
#define WS154_I2S_DOUT 45

#define WS154_I2C_SDA 47 /* shared by the ES8311 codec and the PCF85063 RTC */
#define WS154_I2C_SCL 48

#define WS154_USB_DM 19
#define WS154_USB_DP 20

#define WS154_SD_CLK 39
#define WS154_SD_CMD 41
#define WS154_SD_D0 40
