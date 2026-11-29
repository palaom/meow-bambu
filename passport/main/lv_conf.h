/* LVGL 8.4 最小配置：只为 P2S 看板服务 */
#ifndef LV_CONF_H
#define LV_CONF_H

#define LV_COLOR_DEPTH          16
#define LV_COLOR_16_SWAP        1

/* 六页界面对象量大，改用 PSRAM 堆（8MB 富余），避开内部 RAM 48KB 静态池 */
#define LV_MEM_CUSTOM           0
/* NV */
/* NV */
/* NV */
#define LV_MEM_SIZE             (50U * 1024U)

#define LV_TICK_CUSTOM          1
#define LV_TICK_CUSTOM_INCLUDE  "esp_timer.h"
#define LV_TICK_CUSTOM_SYS_TIME_EXPR (esp_timer_get_time() / 1000)

#define LV_DISP_DEF_REFR_PERIOD 20
#define LV_INDEV_DEF_READ_PERIOD 15

#define LV_USE_LOG              0
#define LV_USE_ASSERT_NULL      0
#define LV_USE_ASSERT_MALLOC    0
#define LV_USE_PERF_MONITOR     0
#define LV_USE_MEM_MONITOR      0

#define LV_FONT_MONTSERRAT_14   1
#define LV_FONT_MONTSERRAT_22   1
#define LV_FONT_MONTSERRAT_28   1
#define LV_FONT_MONTSERRAT_34   1
#define LV_FONT_DEFAULT         &lv_font_montserrat_14
/* 压缩字库：363 字子集用压缩格式才塞得进 0x177000 分区 */
#define LV_USE_FONT_COMPRESSED  1

#define LV_USE_THEME_DEFAULT    1
#define LV_THEME_DEFAULT_DARK   1
#define LV_THEME_DEFAULT_GROW   0

#endif /* LV_CONF_H */
