#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "lvgl.h"

/* AI Passport（ESP32-C3）板级支持：ST7789P3 240x320 + 三键 ADC + CW2017 + 背光 */

typedef enum {
    BSP_KEY_UP = 0,
    BSP_KEY_DOWN,
    BSP_KEY_OK,
    BSP_KEY_NONE,
} bsp_key_t;

esp_err_t bsp_c3_init(void);                 /* I2C/LCD/LVGL/背光/按键 一次性初始化 */
void      bsp_c3_backlight(uint8_t pct);      /* 0..100 */
bool      bsp_c3_battery(int *soc, int *mv);  /* 读 CW2017，失败返回 false */
bool      bsp_c3_usb_powered(void);           /* 判为外接 USB 供电（未接电池） */
bool      bsp_c3_soc_estimated(void);         /* SOC 是否由电压估算而来 */
void      bsp_c3_dump_request(void);   /* 调试：整屏经串口 base64 回读 */
void      bsp_c3_key_set_handler(void (*cb)(bsp_key_t key, bool long_press));
