/* AI Passport C3 BSP：ST7789P3(240x320, SPI2 80MHz, 无 MISO) + 三键 ADC 电阻梯 + 背光 LEDC + CW2017
 * 引脚按 FoloToy AI Passport 官方 BSP：
 *   LCD CS=1 SCLK=8 MOSI=9 DC=20  BL=21 (无 reset，走软复位)
 *   按键 UP/DOWN/OK 共用 GPIO0（ADC1_CH0，外置 10k 上拉，0/1k/2.2k 下拉）
 *   I2C SDA=10 SCL=7，ES8311 0x18 / CW2017 0x63
 */
#include <string.h>
#include "esp_log.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "driver/spi_master.h"
#include "driver/ledc.h"
#include "driver/i2c_master.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "bsp_c3.h"

static const char *TAG = "bsp_c3";

#define LCD_H_RES 240
#define LCD_V_RES 320
#define LCD_CS    1
#define LCD_SCLK  8
#define LCD_MOSI  9
#define LCD_DC    20
#define LCD_BL    21

static esp_lcd_panel_handle_t s_panel;
static esp_lcd_panel_io_handle_t s_io;
static lv_disp_draw_buf_t s_drawbuf;
static lv_disp_drv_t s_dispdrv;
static lv_color_t *s_buf1;

static adc_oneshot_unit_handle_t s_adc;
static i2c_master_bus_handle_t s_i2c;
static i2c_master_dev_handle_t s_gauge;
static esp_timer_handle_t s_key_tmr, s_tick_tmr;
static void (*s_key_cb)(bsp_key_t, bool);

/* ---------------- 背光 ---------------- */
void bsp_c3_backlight(uint8_t pct)
{
    if (pct > 100) pct = 100;
    uint32_t duty = (1023 * pct) / 100;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

/* ---------------- LCD + LVGL ---------------- */
static bool s_lv_on;    /* LVGL 显示驱动是否已注册：填黑/自检期间不能回调它 */

static bool on_color_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *ed, void *ctx)
{
    if (!s_lv_on) return false;          /* 初始化阶段整屏填黑也会走这里，直接跳过 */
    lv_disp_flush_ready(&s_dispdrv);
    return false;
}

static bool s_dump;
static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void dump_b64(const uint8_t *p, int n)
{
    for (int i = 0; i < n; i += 3) {
        int a = p[i], b = i + 1 < n ? p[i + 1] : 0, c = i + 2 < n ? p[i + 2] : 0;
        putchar(B64[a >> 2]);
        putchar(B64[((a & 3) << 4) | (b >> 4)]);
        putchar(i + 1 < n ? B64[((b & 15) << 2) | (c >> 6)] : '=');
        putchar(i + 2 < n ? B64[c & 63] : '=');
    }
}

/* 整屏回读：把每次 flush 的区域以 base64 打到串口，主机侧拼成 PNG 用于自检 */
void bsp_c3_dump_request(void)
{
    esp_log_level_set("*", ESP_LOG_NONE);   /* 别让日志插进 base64 流 */
    s_dump = false;                          /* 先空刷一遍，把残留脏区消化掉 */
    lv_obj_invalidate(lv_scr_act());
    lv_refr_now(NULL);
    s_dump = true;                           /* 第二遍才回读，只取同一遍的 8 条 */
    lv_obj_invalidate(lv_scr_act());
    lv_refr_now(NULL);
    s_dump = false;
    esp_log_level_set("*", ESP_LOG_INFO);
}

static void lv_flush_cb(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *px)
{
    int x1 = area->x1, y1 = area->y1, x2 = area->x2 + 1, y2 = area->y2 + 1;
    if (s_dump && x1 == 0 && x2 == 240) {   /* 只回读整幅横条，避免小块覆盖整帧 */
        int wpx = x2 - x1, rows = y2 - y1, bytes = wpx * rows * 2;
        printf("BD %d %d %d ", y1, wpx, rows);
        dump_b64((const uint8_t *)px, bytes);
        printf("\n");
    }
    esp_lcd_panel_draw_bitmap(s_panel, x1, y1, x2, y2, px);
    /* 异步：完成回调里 flush_ready */
}

/* ---------------- 三键 ADC ---------------- */
#define MV_UP_MAX     150
#define MV_DOWN_MAX   447
#define MV_OK_MAX     2500   /* 按住时接触电阻变大、电压会往上跑，上限放宽避免被判成“松开” */
#define T_CONFIRM     40    /* ms 稳定才算按下 */
#define T_HOLD        300   /* ms 稳定才算松开：OK 键按住时电压会抖，太短会把长按切成多次短按 */
#define T_LONG        800   /* ms 长按：OK 键按得稍久就误判成“长按回首页”，拉长到 0.8s */

static bsp_key_t s_locked = BSP_KEY_NONE, s_cand = BSP_KEY_NONE;
static int64_t s_cand_since, s_press_since;
static bool s_long_fired;
static int64_t s_cooldown;          /* 长按触发后的静默期：防抖成多次长按来回切页 */

static int read_mv(void)
{
    int raw = 0;
    if (adc_oneshot_read(s_adc, ADC_CHANNEL_0, &raw) != ESP_OK) return 3300;
    return raw * 3300 / 4095;
}

static bsp_key_t key_of(int mv)
{
    if (mv < MV_UP_MAX) return BSP_KEY_UP;
    if (mv < MV_DOWN_MAX) return BSP_KEY_DOWN;
    if (mv < MV_OK_MAX) return BSP_KEY_OK;
    return BSP_KEY_NONE;
}

static void key_poll(void *arg)
{
    int64_t now = esp_timer_get_time() / 1000;
    if (now < s_cooldown) {         /* 长按刚触发：等手松开，别让抖动再触发一次 */
        if (key_of(read_mv()) == BSP_KEY_NONE) { s_locked = BSP_KEY_NONE; s_cand = BSP_KEY_NONE; }
        return;
    }
    int mv = read_mv();
    bsp_key_t raw = key_of(mv);

    if (raw != s_cand) {
        ESP_LOGI(TAG, "raw %d -> key %d (mv=%d)", (int)s_cand, (int)raw, mv);
        s_cand = raw; s_cand_since = now;
    }

    if (s_locked == BSP_KEY_NONE) {
        if (s_cand != BSP_KEY_NONE && now - s_cand_since >= T_CONFIRM) {
            s_locked = s_cand;
            s_press_since = now;
            s_long_fired = false;
            ESP_LOGI(TAG, "key %d down", s_locked);
        }
    } else {
        if (!s_long_fired && now - s_press_since >= T_LONG) {
            s_long_fired = true;
            ESP_LOGW(TAG, "LONG key %d (mv=%d hold=%lldms)", (int)s_locked, mv, now - s_press_since);
            s_cooldown = now + 450;    /* 长按后短暂静默：防抖动重复触发，又别让进入页面后按键像卡住 */
            if (s_key_cb) s_key_cb(s_locked, true);
        }
        if (s_cand == BSP_KEY_NONE && now - s_cand_since >= T_HOLD) {
            bsp_key_t k = s_locked;
            s_locked = BSP_KEY_NONE;
            if (!s_long_fired && s_key_cb) s_key_cb(k, false);
        }
    }
}

void bsp_c3_key_set_handler(void (*cb)(bsp_key_t, bool)) { s_key_cb = cb; }

/* ---------------- CW2017 ----------------
 * 时序照 ESPHome cw2017 实现：
 *  profile 写 0x10 起 80 字节 + 0x0B 置 0x80 标志 → 重启 0xF0/0x30/0x00 生效
 *  SOC 读 0x04（整数百分比，单字节）；VCELL 读 0x02 两字节，14bit，312.5uV/LSB
 */
#define CW_REG_VERSION  0x00
#define CW_REG_VCELL    0x02
#define CW_REG_SOC      0x04
#define CW_REG_MODE     0x08
#define CW_REG_SOC_ALERT 0x0B
#define CW_REG_BATINFO  0x10

/* 4.2V 单节锂电参考 profile（来自 ESPHome 示例；换电池型号可替换此表） */
static const uint8_t k_cw2017_profile[80] = {
    0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xAA, 0xBF, 0xB5, 0xB4, 0xA4, 0x9C, 0xEB, 0xE2,
    0xDF, 0xE5, 0xCA, 0xA0, 0x8A, 0x62, 0x53, 0x48, 0x40, 0x3A, 0x32, 0xB1, 0xAE, 0xDA, 0xB5, 0xFF,
    0xFF, 0xFF, 0xE8, 0xDB, 0xD9, 0xD6, 0xD4, 0xD2, 0xD0, 0xCB, 0xC3, 0xBC, 0x9E, 0x87, 0x7B, 0x71,
    0x72, 0x7C, 0x8C, 0xA3, 0xB7, 0xC8, 0xA5, 0x4F, 0x00, 0x00, 0xAB, 0x02, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x64, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x23,
};

static bool cw_w(uint8_t reg, uint8_t v)
{
    if (!s_gauge) return false;
    uint8_t b[2] = { reg, v };
    return i2c_master_transmit(s_gauge, b, 2, 100) == ESP_OK;
}

static bool cw_wb(uint8_t reg, const uint8_t *d, int n)
{
    if (!s_gauge) return false;
    uint8_t b[81];
    b[0] = reg;
    memcpy(b + 1, d, n);
    return i2c_master_transmit(s_gauge, b, n + 1, 100) == ESP_OK;
}

static bool cw_r(uint8_t reg, uint8_t *d, int n)
{
    if (!s_gauge) return false;
    return i2c_master_transmit_receive(s_gauge, &reg, 1, d, n, 100) == ESP_OK;
}

static int s_last_soc = -1, s_last_mv = -1, s_last_usb = 0;
static bool s_soc_est;              /* 本次 SOC 是否由电压估算 */

/* 锂电 3.3~4.2V 放电曲线（线性插值），仅用于芯片 SOC 异常时兜底 */
static int soc_from_mv(int mv)
{
    static const int v[] = { 3300, 3400, 3500, 3600, 3700, 3800, 3900, 4000, 4100, 4200 };
    static const int p[] = {    0,    5,   12,   25,   40,   55,   68,   80,   90,  100 };
    if (mv <= v[0]) return 0;
    if (mv >= v[9]) return 100;
    for (int i = 1; i < 10; i++) {
        if (mv <= v[i]) {
            return p[i - 1] + (mv - v[i - 1]) * (p[i] - p[i - 1]) / (v[i] - v[i - 1]);
        }
    }
    return 100;
}

/* 读一次电量计；读失败沿用上次有效值，避免界面闪 -- */
bool bsp_c3_battery(int *soc, int *mv)
{
    if (!s_gauge) return false;
    uint8_t s = 0, vb[2] = {0};
    bool fresh = false;
    if (cw_r(CW_REG_SOC, &s, 1) && s <= 100 && cw_r(CW_REG_VCELL, vb, 2)) {
        int raw = ((vb[0] << 8) | vb[1]) & 0x3FFF;
        if (raw) {
            s_last_soc = s;
            s_last_mv  = (int)(raw * 0.3125f);
            s_last_usb = (s_last_mv > 4400);   /* >4.4V 只可能是 USB 轨 */
            s_soc_est = false;
            if (!s_last_usb && s == 0 && s_last_mv >= 3500) {
                s_last_soc = soc_from_mv(s_last_mv);   /* 芯片给 0% 但电压正常：按电压估 */
                s_soc_est = true;
            }
            fresh = true;
        }
    }
    if (soc) *soc = s_last_soc;
    if (mv)  *mv  = s_last_mv;
    (void)fresh;
    return s_last_soc >= 0 && !s_last_usb;
}

bool bsp_c3_usb_powered(void) { return s_last_usb; }
bool bsp_c3_soc_estimated(void) { return s_soc_est; }

/* ---------------- 初始化 ---------------- */
static void tick_cb(void *arg) { lv_tick_inc(2); }

esp_err_t bsp_c3_init(void)
{
    /* I2C（只给电量计；音频 v1 不启用） */
    i2c_master_bus_config_t icfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = 10,
        .scl_io_num = 7,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    if (i2c_new_master_bus(&icfg, &s_i2c) == ESP_OK) {
        i2c_device_config_t dcfg = {.dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = 0x63, .scl_speed_hz = 100000};
        ESP_LOGI(TAG, "CW2017 probe=%d", i2c_master_probe(s_i2c, 0x63, 100));
        if (i2c_master_bus_add_device(s_i2c, &dcfg, &s_gauge) == ESP_OK) {
            uint8_t ver = 0, alert = 0;
            cw_r(CW_REG_VERSION, &ver, 1);
            cw_r(CW_REG_SOC_ALERT, &alert, 1);
            if (!(alert & 0x80)) {                  /* 没写过 profile 就补上 */
                bool ok = cw_wb(CW_REG_BATINFO, k_cw2017_profile, 80) && cw_w(0x0B, 0x80);
                ESP_LOGI(TAG, "profile upload %s", ok ? "ok" : "failed");
            }
            cw_w(CW_REG_MODE, 0xF0); vTaskDelay(pdMS_TO_TICKS(20));
            cw_w(CW_REG_MODE, 0x30); vTaskDelay(pdMS_TO_TICKS(20));
            cw_w(CW_REG_MODE, 0x00); vTaskDelay(pdMS_TO_TICKS(80));
            int soc = 0, mv = 0;
            bool ok = false;
            for (int i = 0; i < 10 && !ok; i++) {          /* 重启后算法要几秒才出数 */
                vTaskDelay(pdMS_TO_TICKS(250));
                ok = bsp_c3_battery(&soc, &mv);
                if (ok) break;
                uint8_t vraw[2] = {0}, sraw = 0;
                cw_r(CW_REG_VCELL, vraw, 2);
                cw_r(CW_REG_SOC, &sraw, 1);
                ESP_LOGW(TAG, "gauge try%d vcell=%02x%02x soc_raw=%u", i, vraw[0], vraw[1], sraw);
            }
            ESP_LOGI(TAG, "gauge ver=0x%02x alert=0x%02x ok=%d soc=%d%% %dmV", ver, alert, ok, soc, mv);
        }
        if (s_gauge == NULL) {
            ESP_LOGW(TAG, "CW2017 add device failed");
        }
    } else {
        ESP_LOGW(TAG, "i2c bus failed");
        s_i2c = NULL;
    }

    /* 背光 PWM */
    ledc_timer_config_t tcfg = {
        .speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_0, .freq_hz = 5000, .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&tcfg), TAG, "ledc timer");
    ledc_channel_config_t ccfg = {
        .gpio_num = LCD_BL, .speed_mode = LEDC_LOW_SPEED_MODE, .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0, .duty = 0, .hpoint = 0,
    };
    ESP_RETURN_ON_ERROR(ledc_channel_config(&ccfg), TAG, "ledc ch");

    /* SPI2 + ST7789P3 */
    spi_bus_config_t bus = {
        .mosi_io_num = LCD_MOSI, .miso_io_num = -1, .sclk_io_num = LCD_SCLK,
        .quadwp_io_num = -1, .quadhd_io_num = -1,
        .max_transfer_sz = LCD_H_RES * 40 * 2,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO), TAG, "spi bus");

    esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num = LCD_CS, .dc_gpio_num = LCD_DC, .spi_mode = 0,
        .pclk_hz = 40 * 1000 * 1000, .trans_queue_depth = 10,
        .on_color_trans_done = on_color_done,
        .lcd_cmd_bits = 8, .lcd_param_bits = 8,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_cfg, &s_io), TAG, "panel io");

    esp_lcd_panel_dev_config_t pcfg = {
        .reset_gpio_num = -1,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_st7789(s_io, &pcfg, &s_panel), TAG, "panel st7789");
    esp_lcd_panel_reset(s_panel);
    esp_lcd_panel_init(s_panel);
    esp_lcd_panel_invert_color(s_panel, true);
    esp_lcd_panel_set_gap(s_panel, 0, 0);
    esp_lcd_panel_disp_on_off(s_panel, true);

    /* 上电时 GRAM 是随机内容：先整屏写黑，再开背光，避免开机瞬间的马赛克 */
    {
        size_t one = LCD_H_RES * 40 * sizeof(lv_color_t);
        uint8_t *blk = heap_caps_malloc(one, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        if (blk) {
            memset(blk, 0, one);
            for (int y = 0; y < LCD_V_RES; y += 40) {
                int y2 = y + 40 > LCD_V_RES ? LCD_V_RES : y + 40;
                esp_lcd_panel_draw_bitmap(s_panel, 0, y, LCD_H_RES, y2, blk);
            }
            free(blk);
        }
    }

    /* LVGL */
    lv_init();
    s_buf1 = heap_caps_malloc(LCD_H_RES * 40 * sizeof(lv_color_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!s_buf1) {
        ESP_LOGE(TAG, "draw buffer alloc failed");
        return ESP_ERR_NO_MEM;
    }
    lv_disp_draw_buf_init(&s_drawbuf, s_buf1, NULL, LCD_H_RES * 40);
    lv_disp_drv_init(&s_dispdrv);
    s_dispdrv.hor_res = LCD_H_RES;
    s_dispdrv.ver_res = LCD_V_RES;
    s_dispdrv.flush_cb = lv_flush_cb;
    s_dispdrv.draw_buf = &s_drawbuf;
    lv_disp_drv_register(&s_dispdrv);
    s_lv_on = true;

    /* tick 2ms */
    esp_timer_create_args_t targs = {.callback = tick_cb, .name = "lv_tick"};
    esp_timer_create(&targs, &s_tick_tmr);
    esp_timer_start_periodic(s_tick_tmr, 2000);

    /* 按键 ADC */
    adc_oneshot_unit_init_cfg_t ucfg = {.unit_id = ADC_UNIT_1, .clk_src = ADC_DIGI_CLK_SRC_DEFAULT};
    ESP_RETURN_ON_ERROR(adc_oneshot_new_unit(&ucfg, &s_adc), TAG, "adc unit");
    adc_oneshot_chan_cfg_t cch = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    ESP_RETURN_ON_ERROR(adc_oneshot_config_channel(s_adc, ADC_CHANNEL_0, &cch), TAG, "adc ch");
    esp_timer_create_args_t kargs = {.callback = key_poll, .name = "key_poll"};
    esp_timer_create(&kargs, &s_key_tmr);
    esp_timer_start_periodic(s_key_tmr, 20000);

    bsp_c3_backlight(100);
    ESP_LOGI(TAG, "init ok, free heap=%d largest=%d", heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    return ESP_OK;
}
