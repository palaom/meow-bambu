/* 喵喵拓竹伴侣 — AI Passport (ESP32-C3) 首版
 * 目标：上电 → 240x320 五屏面板 → WiFi/MQTT 直连打印机 → 三键翻页与轻控制
 */
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_attr.h"
#include "esp_system.h"
#include "nvs_flash.h"

#include "cfg.h"
#include "bambu.h"
#include "bsp_c3.h"
#include "ui_c3.h"
#include "driver/usb_serial_jtag.h"
#include "wifi_setup.h"
#include "wiz_http.h"
#include "cloud.h"
#include "cloud_login.h"
#include "lwip/sockets.h"
#include "lwip/inet.h"
#include "esp_system.h"
#include "driver/gpio.h"

static const char *TAG = "app";
/* ---- 按键/页面面包屑：软重启后不打日志也能知道最后做了什么 ---- */

static bool     s_re_wifi;       /* WiFi 重连后待恢复云 MQTT */
static uint32_t s_re_at;
static uint32_t s_wifi_arm;

static QueueHandle_t s_keyq;
static uint8_t s_bright = 100;
static bool s_cloud_wait;   /* 进云页时云还没在线，等它连上才自动回首页 */

static void cloud_page_task(void *arg)   /* AP 起热点会阻塞数百 ms，放后台做 */
{
    bool ap = wifi_ap_raise();
    ESP_LOGW(TAG, "云页：热点 %s（%s）", wifi_setup_ap_ssid(), ap ? "已开" : "开失败");
    cloud_login_start();
    vTaskDelete(NULL);
}

static void key_cb(bsp_key_t k, bool lp)
{
    uint32_t e = ((uint32_t)k << 1) | (lp ? 1 : 0);
    xQueueSend(s_keyq, &e, 0);
}

static bool s_setup_mode;
static volatile bool s_wiz_probing;   /* 正在读 SN，防重复建任务 */

static void cloud_page_task(void *arg);
static int s_menu = -1;
static uint32_t s_wifi_note_at;
#define BC_N 32
typedef struct { uint32_t ms; int16_t heap_k, lv_k; int8_t tag, key, lp, pg, sub, menu; } bc_t;
RTC_NOINIT_ATTR static uint32_t bc_magic;
RTC_NOINIT_ATTR static uint32_t bc_head;
RTC_NOINIT_ATTR static bc_t bc_ring[BC_N];

static void bc_add(int8_t tag, int key, int lp)
{
    lv_mem_monitor_t mon; lv_mem_monitor(&mon);
    bc_t *e = &bc_ring[bc_head % BC_N];
    e->ms = esp_timer_get_time() / 1000;
    e->heap_k = (int16_t)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
    e->lv_k = (int16_t)(mon.free_size / 1024);
    e->tag = tag; e->key = (int8_t)key; e->lp = (int8_t)lp;
    e->pg = (int8_t)ui_page(); e->sub = (int8_t)ui_sub_kind(); e->menu = (int8_t)s_menu;
    bc_head = (bc_head + 1) % BC_N;
}

static void bc_dump(void)
{
    if (bc_magic != 0xB0C0DE01) return;
    ESP_LOGW(TAG, "== 上次运行面包屑（尾部 12 条）==");
    for (int i = 0; i < 12; i++) {
        bc_t *e = &bc_ring[(bc_head + BC_N - 12 + i) % BC_N];
        if (!e->ms || e->ms > 3600000) continue;
        ESP_LOGW(TAG, "%c ms=%u key=%d lp=%d pg=%d sub=%d menu=%d heap=%dk lv=%dk",
                 e->tag, e->ms, e->key, e->lp, e->pg, e->sub, e->menu, e->heap_k, e->lv_k);
    }
}
static int  s_s3_sel = -1;   /* S3 选台高亮：-1 未进入选择 */
static int  s_dev_from_set = -1; /* 设备页从设置第几行进来的：1 打印机 / 2 拓竹云 */
static bool s_lamp_on;
static int  s_wiz_step;
static bool s_wiz_reuse_code;
static int  s_dry_unit = -1;   /* 待确认烘干的 AMS 单元 */
static uint32_t s_dry_at;

static void set_bright(int v)
{
    if (v < 10) v = 10;
    if (v > 100) v = 100;
    s_bright = (uint8_t)v;
    bsp_c3_backlight(s_bright);
    ui_bright_value(v);
    ESP_LOGI(TAG, "亮度 %d%%", v);
}


static void wiz_goto(int step, const char *msg)
{
    s_wiz_step = step;
    ui_wiz_show(step, msg);
}

/* 扫本网段（约 10 秒），结果回 UI */
static void wiz_scan_task(void *arg)
{
    static char ips[5][20];
    int n = bambu_scan_lan(ips + 1, 4);          /* 0 号留给当前已配打印机 */
    const char *cur = cfg_get()->host;
    int have = 0;
    if (cur[0]) { snprintf(ips[0], sizeof(ips[0]), "%s", cur); have = 1; }
    for (int i = 1; i <= n; i++)
        if (have == 0 || strcmp(ips[i], ips[0])) {
            if (have == 0) { snprintf(ips[0], sizeof(ips[0]), "%s", ips[i]); have = 1; }
            else { snprintf(ips[have], sizeof(ips[have]), "%s", ips[i]); have++; }
        }
    const char *ptrs[4] = { ips[0], ips[1], ips[2], ips[3] };
    ui_wiz_scan_done(ptrs, have);
    vTaskDelete(NULL);
}

/* 用访问码连上去读 SN，读到就进第 3 步 */
static void wiz_probe_task(void *arg)
{
    s_wiz_probing = true;
    char host[20], code[12], sn[24] = { 0 };
    snprintf(host, sizeof(host), "%s", (const char *)arg);
    if (s_wiz_reuse_code) snprintf(code, sizeof(code), "%s", cfg_get()->code);
    else if (!wiz_http_get(host, sizeof(host), code, sizeof(code))) { s_wiz_probing = false; vTaskDelete(NULL); return; }
    s_wiz_reuse_code = false;
    ui_wiz_show(1, "正在读取序列号…");
    bool ok = bambu_probe_sn(host, code, sn, sizeof(sn), 12000);
    if (ok) {
        ui_wiz_set_sn(sn);
        wiz_goto(2, "序列号已自动识别，按 OK 保存");
    } else {
        wiz_goto(1, "没读到序列号：检查访问码，或打印机是否仅局域网模式");
    }
    s_wiz_probing = false;
    vTaskDelete(NULL);
}

static void handle_sub_key(bsp_key_t k, bool lp)
{
    int kind = ui_sub_kind();
    switch (kind) {
    case SUB_AMS: {     /* 短按：看下一台；长按：返回 */
        if (k == BSP_KEY_UP)   { ui_ams_move(-1); return; }
        if (k == BSP_KEY_DOWN) { ui_ams_move(1); return; }
        if (k == BSP_KEY_OK)   { ui_sub_close(); return; }   /* 短按/长按都返回 */
        return;
    }
    case SUB_WIFI:
        if (k != BSP_KEY_OK) return;
        if (lp) {                                     /* 长按：直接进配网，不再重启 */
            ESP_LOGW(TAG, "长按 OK 重置网络，直接进配网");
            ui_wifi_status("正在进入配网…");
            ui_sub_close();
            if (wifi_setup_start_live()) {
                s_setup_mode = true;
                ui_setup_show();
                ui_setup_ap(wifi_setup_ap_ssid());
                ESP_LOGW(TAG, "运行中进配网（未重启）");
            } else {                                   /* 兜底：起不来才重启 */
                cfg_set_setup_flag(true);
                vTaskDelay(pdMS_TO_TICKS(300));
                esp_restart();
            }
            return;
        }
        ui_sub_close();                               /* 短按：返回设置页 */
        ui_show_page(5); s_menu = 0; ui_menu_select(0);
        return;
    case SUB_BRIGHT:
        if (k == BSP_KEY_UP)        { set_bright(s_bright - 10); return; }
        if (k == BSP_KEY_DOWN)      { set_bright(s_bright + 10); return; }
        if (k == BSP_KEY_OK)        { ui_sub_close(); return; }   /* 短按返回；长按保存，亮度已实时生效 */
        return;
    case SUB_PRINTER:
        if (k != BSP_KEY_OK) return;
        if (lp) {                                     /* 长按：打开设备选择 */
            s_dev_from_set = 1;
            ui_open_devices();
            cloud_bind_refresh();
            return;
        }
        ui_sub_close();                               /* 短按：返回设置页 */
        ui_show_page(5); s_menu = 1; ui_menu_select(1);
        return;
    case SUB_ABOUT:
        if (k == BSP_KEY_OK) { ui_sub_close(); return; }   /* 短按/长按都返回 */
        return;
    case SUB_CLOUD:
        if (k != BSP_KEY_OK) return;
        if (lp) { ui_cloud_refresh(); return; }      /* 长按：刷新状态 */
        cloud_login_stop(); ui_sub_close();          /* 短按：退出登录页 */
        return;
    case SUB_CLOUDCFG:
        if (k != BSP_KEY_OK) return;
        if (lp) {                                     /* 长按：进登录页（NVS 先不动） */
            ESP_LOGW(TAG, "进入登录页（保留当前凭据，登录成功后再替换）");
            s_cloud_wait = !cloud_online();   /* 已在线时不要触发“连上就自动回首页” */
            ui_open_cloud();
            xTaskCreate(cloud_page_task, "cloudup", 10240, NULL, 3, NULL);
            return;
        }
        ui_sub_close();                               /* 短按：返回设置页 */
        ui_show_page(5); s_menu = 2; ui_menu_select(2);
        return;
    case SUB_DEVICE:
        if (k == BSP_KEY_UP)   { ui_dev_move(-1); return; }
        if (k == BSP_KEY_DOWN) { ui_dev_move(1);  return; }
        if (k != BSP_KEY_OK) return;
        if (lp) {                                     /* 长按：确认当前设备 */
            if (cloud_dev_count() == 0) { cloud_bind_refresh(); return; }
            if (cloud_dev_pick(ui_dev_index())) {
                ESP_LOGW(TAG, "设备已确认 -> %s", cloud_dev_name(ui_dev_index()));
                ui_sub_close();
                int m = s_dev_from_set; s_dev_from_set = -1;
                if (m >= 0) { ui_show_page(5); s_menu = m; ui_menu_select(m); }
                else ui_show_page(0);
            }
            return;
        }
        /* 短按：退回进入前的页面（打印机 / 云账号 / 首页） */
        cloud_dev_skip();
        ui_sub_close();
        { int m = s_dev_from_set; s_dev_from_set = -1;
          if (m == 1) ui_open_printer();
          else if (m == 2) ui_open_cloudcfg();
          else ui_show_page(0); }
        return;
    case SUB_WIZ:
        if (lp && k == BSP_KEY_OK) {
            ESP_LOGW(TAG, "长按 OK 退出向导");
            wiz_http_stop();
            ui_sub_close();
            if (cfg_get()->host[0] && cfg_get()->serial[0]) bambu_apply_config();
            return;
        }
        if (s_wiz_step == 0) {
            if (ui_wiz_count() == 0) {                       /* 没找到：OK 重扫，UP 退出 */
                if (k == BSP_KEY_OK) {
                    ui_wiz_begin_scan();
                    xTaskCreate(wiz_scan_task, "wizscan", 4096, NULL, 3, NULL);
                } else if (k == BSP_KEY_UP) {
                    wiz_http_stop();
                    ui_sub_close();
                }
                return;
            }
            if (k == BSP_KEY_UP)   { ui_wiz_sel_move(-1); return; }
            if (k == BSP_KEY_DOWN) { ui_wiz_sel_move(1); return; }
            if (k == BSP_KEY_OK) {
                const cfg_t *c = cfg_get();
                if (c->host[0] && c->code[0] && !strcmp(ui_wiz_ip(), c->host)) {
                    /* 同一台、访问码已存：不必再让手机填，直接读 SN 确认 */
                    static char host2[20];
                    snprintf(host2, sizeof(host2), "%s", c->host);
                    s_wiz_reuse_code = true;
                    ui_wiz_show(1, "使用已保存的访问码，读取序列号…");
                    xTaskCreate(wiz_probe_task, "wizprobe", 6144, host2, 3, NULL);
                    return;
                }
                wiz_http_clear();
                wiz_http_set_host(ui_wiz_ip());
                wifi_ap_raise();          /* 额外开热点：手机连上就能打开页面 */
                wiz_http_start();
                wiz_goto(1, "");
            }
            return;
        }
        if (s_wiz_step == 1) {
            if (k == BSP_KEY_UP) { wiz_http_stop(); wiz_goto(0, ""); return; }
            if (k == BSP_KEY_OK) {
                if (s_wiz_probing) return;
                static char host[20];
                snprintf(host, sizeof(host), "%s", ui_wiz_ip());
                xTaskCreate(wiz_probe_task, "wizprobe", 6144, host, 3, NULL);
            }
            return;
        }
        /* 第 3 步：确认保存 */
        if (k == BSP_KEY_UP) { wiz_goto(1, ""); return; }
        if (k == BSP_KEY_OK) {
            char host[20], code[12];
            if (!wiz_http_get(host, sizeof(host), code, sizeof(code)) || !ui_wiz_sn()[0]) return;
            bool ok = cfg_save(host, ui_wiz_sn(), code);
            if (ok) ui_s1_hint("");
            ESP_LOGW(TAG, "向导保存 %s %s -> %s", host, ui_wiz_sn(), ok ? "成功" : "失败");
            wiz_http_stop();
            vTaskDelay(pdMS_TO_TICKS(400));
            esp_restart();
        }
        return;
    default:
        return;
    }
}

static void handle_key(bsp_key_t k, bool lp)
{
    int pg = ui_page();
    if (s_setup_mode) {
        if (k == BSP_KEY_OK && !lp) {          /* 短按：退出配网回设置页（从设置页进来的场景） */
            if (cfg_get()->ssid[0]) {
                ESP_LOGW(TAG, "配网页短按 OK -> 回设置");
                wifi_setup_stop();
                s_setup_mode = false;
                ui_setup_leave();
                wifi_ap_lower();
                ui_show_page(5); s_menu = 0; ui_menu_select(0);
            }
            return;
        }
        if (lp && k == BSP_KEY_OK) esp_restart();
        return;
    }
    if (ui_sub_kind() != SUB_NONE) { handle_sub_key(k, lp); return; }

    if (lp) {                       /* 长按 OK 回首页；首页长按 OK 进设置；设置页长按 UP 配网 */
        if (k == BSP_KEY_OK) {
            if (pg == 0) {          /* 已在首页：长按 OK 直接进设置菜单 */
                s_menu = 0;
                ui_show_page(5);
                ui_menu_select(0);
                ESP_LOGW(TAG, "首页长按 OK -> 设置");
                return;
            }
            if (pg == 5 && s_menu >= 0) goto settings_long;   /* 设置页长按交给 case 5 进入 */
            s_menu = -1; ui_menu_select(-1);
            s_s3_sel = -1; ui_s3_select(-1);
            ui_show_page(0);
        }
        return;
    }

settings_long:


    if (pg == 5 && s_menu >= 0) {    /* 设置菜单里 UP/DOWN 选条目 */
        if (k == BSP_KEY_UP)   { s_menu = (s_menu + 4) % 5; ui_menu_select(s_menu); return; }
        if (k == BSP_KEY_DOWN) { s_menu = (s_menu + 1) % 5; ui_menu_select(s_menu); return; }
    }

    if ((k == BSP_KEY_UP || k == BSP_KEY_DOWN) && pg == 2 && s_s3_sel >= 0) {
        int n = ui_s3_count();
        s_s3_sel = (s_s3_sel + (k == BSP_KEY_UP ? n - 1 : 1)) % (n > 0 ? n : 1);
        ui_s3_select(s_s3_sel);
        return;
    }

    /* 云模式只读：首页 OK 进运行详情，温度页 OK 无动作 */
    if (cfg_get()->cloud_mode && k == BSP_KEY_OK && pg == 0) {
        ui_show_page(4);
        return;
    }

    if (k == BSP_KEY_UP || k == BSP_KEY_DOWN) {
        s_s3_sel = -1; ui_s3_select(-1);
        if (s_menu >= 0) { s_menu = -1; ui_menu_select(-1); }
        ui_show_page(pg + (k == BSP_KEY_UP ? -1 : 1));
        if (ui_page() == 5) {                 /* 翻页进设置：直接选中第一行，别让菜单“没选中” */
            s_menu = 0; ui_menu_select(0);
        }
        return;
    }

    switch (pg) {
    case 0: {                       /* 打印页：暂停 / 继续 / 腔灯 */
        printer_state_t st; bambu_state_get(&st);
        if (!st.valid) { ESP_LOGW(TAG, "未连打印机，OK 刷新"); bambu_reconnect(); break; }
        if (!strcmp(st.gcode_state, "RUNNING")) ESP_LOGI(TAG, "暂停 -> %d", bambu_cmd_pause());
        else if (!strcmp(st.gcode_state, "PAUSE")) ESP_LOGI(TAG, "继续 -> %d", bambu_cmd_resume());
        else if (st.cap_lamp) {
            s_lamp_on = !s_lamp_on;
            ESP_LOGI(TAG, "腔灯 %s -> %d", s_lamp_on ? "开" : "关", bambu_cmd_led(s_lamp_on));
        } else {
            ESP_LOGI(TAG, "刷新状态");
            bambu_request_pushall();
        }
        break;
    }
    case 1:                         /* 温度页：喷嘴 -> 热床 -> 取消 */
        bambu_request_pushall();            /* 只读：OK 重新拉一次全量 */
        break;
    case 2:                         /* 耗材页：OK 直接进第一台 AMS，不再要求按两次 */
        {
            printer_state_t st; bambu_state_get(&st);
            ESP_LOGW(TAG, "OK 耗材页 rows=%d sel=%d ams_cnt=%d", ui_s3_count(), s_s3_sel, st.ams_cnt);
            int unit = (s_s3_sel >= 0) ? ui_s3_unit(s_s3_sel) : 0;
            s_s3_sel = -1;
            ui_s3_select(-1);
            ui_open_ams_unit(st.ams_cnt > 0 ? unit : -1);   /* 纯云模式没有 host，不再拦 */
            ESP_LOGW(TAG, "OK 耗材页 -> sub=%d", (int)ui_sub_kind());
        }
        break;
    case 3: {                       /* 告警页：刷新 / 离线重连 */
        printer_state_t st; bambu_state_get(&st);
        if (st.valid) { ESP_LOGI(TAG, "刷新告警"); bambu_request_pushall(); }
        else { ESP_LOGW(TAG, "重连打印机"); bambu_reconnect(); }
        break;
    }
    case 4: {                       /* 详情页：只读，OK 重新拉一次全量状态 */
        bambu_request_pushall();
        break;
    }
    case 5: {                       /* 设置页：短按进选中项；拓竹云行长按直进登录页 */
        if (s_menu < 0) { s_menu = 0; ui_menu_select(0); break; }
        if (lp) {
            if (s_menu == 2) {                      /* 拓竹云：长按 = 换账号登录 */
                ESP_LOGW(TAG, "设置页长按 -> 云登录页");
                s_cloud_wait = !cloud_online();
                ui_open_cloud();
                xTaskCreate(cloud_page_task, "cloudup", 10240, NULL, 3, NULL);
            } else {                                /* 其它行：长按回首页 */
                s_menu = -1; ui_menu_select(-1);
                ui_show_page(0);
            }
            break;
        }
        switch (s_menu) {
        case 0: ui_open_wifi(); break;
        case 1: ui_open_printer(); break;
        case 2: ui_open_cloudcfg(); break;
        case 3: ui_open_bright(s_bright); break;
        default: ui_open_about(); break;
        }
        break;
    }
    default:
        break;
    }
}

static uint32_t s_dump_at = 24000;   /* 自检回读：临时置 26000 可抓屏 */

/* 开机页结束：一律落到首页（配网模式下保留配网页） */
static void splash_end(void)
{
    ui_splash_hide();
    if (s_setup_mode) return;
    /* 未登录时开机已打开云登录页：不能被 3 秒启动页顺手关掉 */
    if (ui_sub_kind() == SUB_CLOUD && s_cloud_wait) return;
    if (ui_sub_kind() == SUB_CLOUD) cloud_login_stop();
    if (ui_sub_kind() != SUB_NONE) ui_sub_close();
    ui_show_page(0);
}

void app_main(void)
{
    /* 背光(GPIO21)先按死：LCD 初始化前 GRAM 是随机内容，别让它亮出来 */
    gpio_reset_pin(21);
    gpio_set_direction(21, GPIO_MODE_OUTPUT);
    gpio_set_level(21, 0);

    ESP_LOGI(TAG, "boot: meow-bambu companion (C3)");
    cfg_init();

    s_keyq = xQueueCreate(8, sizeof(uint32_t));
    if (bsp_c3_init() != ESP_OK) {
        ESP_LOGE(TAG, "bsp init failed");
        vTaskDelay(pdMS_TO_TICKS(3000));
        esp_restart();
    }
    ui_init();
    { int soc0 = -1, mv0 = -1; if (bsp_c3_battery(&soc0, &mv0)) ui_battery(soc0); }
    bsp_c3_key_set_handler(key_cb);

    bool setup = cfg_get_setup_flag() || wifi_setup_needed();
    cfg_set_setup_flag(false);

    printer_state_t st; memset(&st, 0, sizeof(st));
    ui_update(&st);

    ui_s1_hint(cfg_cloud_ready() ? "" : "未登录 · 设置→拓竹云");
    if (setup) {
        s_setup_mode = true;
        ui_setup_show();
        wifi_setup_start();
        ui_setup_ap(wifi_setup_ap_ssid());
        ESP_LOGW(TAG, "配置模式：手机连 %s 打开 http://192.168.4.1", wifi_setup_ap_ssid());
    } else {
        bambu_start();                                 /* 起 WiFi 与状态互斥量 */
        if (cfg_cloud_ready()) {
            cloud_start();                             /* 只走云：只读监控 */
        } else {                                       /* 未登录：自动进登录页 */
            s_cloud_wait = true;
            wifi_ap_raise();                    /* 先定下带后缀的 AP 名，再画云页 */
            ui_open_cloud();
            xTaskCreate(cloud_page_task, "cloudup", 10240, NULL, 3, NULL);
        }
    }
    ui_splash_show();                              /* 开机页：关于页版 V1.1，3 秒或任意键进入 */
    static bool splash = true;
    static uint32_t splash_at;
    splash_at = esp_timer_get_time() / 1000;

    ESP_LOGW(TAG, "reset=%d", (int)esp_reset_reason());
    if (bc_magic == 0xB0C0DE01) bc_dump();
    memset(bc_ring, 0, sizeof(bc_ring)); bc_head = 0; bc_magic = 0xB0C0DE01;

    ESP_LOGI(TAG, "started, heap=%d largest=%d", heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));

    uint32_t last_ui = 0, last_log = 0;
    while (1) {
        lv_timer_handler();

        uint32_t e;
        while (xQueueReceive(s_keyq, &e, 0) == pdTRUE) {
            bc_add('P', (int)(e >> 1), (int)(e & 1));
            if (splash) {                          /* 开机页：任意键直接进首页 */
                splash = false;
                splash_end();
                ESP_LOGW(TAG, "开机页按键 -> 首页");
                bc_add('S', (int)(e >> 1), e & 1);
                continue;
            }
            handle_key((bsp_key_t)(e >> 1), e & 1);
            bc_add('S', (int)(e >> 1), e & 1);
        }
        if (splash && esp_timer_get_time() / 1000 - splash_at >= 3000) {
            splash = false;
            splash_end();
            ESP_LOGW(TAG, "开机页 3 秒到 -> 首页");
        }
        if (ui_page() == 5 && s_menu >= 0) ui_menu_ensure();
        /* 云登录后偶发一直连不上：看门狗 30 秒重建客户端（重启能好说明是客户端卡死不是凭据问题） */
        {
            static uint32_t s_down_at;
            uint32_t now_ms = esp_timer_get_time() / 1000;
            if (cfg_cloud_ready() && !cloud_online()) {
                if (!s_down_at) s_down_at = now_ms;
                else if (now_ms - s_down_at > 30000 &&
                         heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > 40 * 1024) {
                    ESP_LOGW(TAG, "云 30 秒未上线，重建 MQTT 客户端");
                    cloud_stop(); cloud_start(); s_down_at = now_ms;
                }
            } else {
                s_down_at = 0;
            }
        }
        if (ui_page() == 0 && cfg_cloud_ready() && ui_s1_hint_on()) ui_s1_hint("");   /* 登录成功后把“未登录”提示收掉 */
        /* 热点只在设置/云页需要时开：登录完关掉，手机自动回自家 WiFi */
        {
            static bool s_ap_auto; static uint32_t s_ap_off_at;
            int pg = ui_page();
            bool need_ap = (pg == 5) || (pg == 6 && !cfg_cloud_ready());
            if (need_ap && !s_ap_auto && !s_setup_mode) {
                s_ap_auto = wifi_ap_raise(); s_ap_off_at = 0;
            } else if (!need_ap && s_ap_auto && cfg_cloud_ready()) {
                /* 只有“云已经登录好了”才收热点；还等着登录时热点必须一直开着，
                 * 否则手机点“继续设置拓竹云”根本连不上 192.168.4.1 */
                uint32_t t = esp_timer_get_time() / 1000;
                if (!s_ap_off_at) {
                    s_ap_off_at = t + 8000;
                    ESP_LOGW(TAG, "云已登录，离开设置页：热点 8 秒后关");
                } else if (t >= s_ap_off_at) {
                    wifi_ap_lower(); s_ap_auto = false; s_ap_off_at = 0;
                }
            }
        }
        if (s_wifi_arm && esp_timer_get_time() / 1000 - s_wifi_arm > 3000) {
            s_wifi_arm = 0; ui_wifi_status("短按 OK 重置网络");
        }
        /* 回到设置页时补画下划线 */

        if (!s_setup_mode && ui_sub_kind() == SUB_NONE && cloud_dev_pending()) {
            s_dev_from_set = -1;
            ui_open_devices();                         /* 首次绑定后强制确认设备 */
        }
        if (ui_sub_kind() == SUB_DEVICE) {
            ui_dev_tick();                             /* 列表异步到齐后重绘 */
            static uint32_t last_dev_try;
            uint32_t tnow = esp_timer_get_time() / 1000;
            if (cloud_dev_count() == 0 && tnow - last_dev_try > 5000) {
                last_dev_try = tnow;
                cloud_bind_refresh();                  /* 拉取失败就自动再拉 */
            }
        }

        if (s_setup_mode && wifi_setup_connected()) {   /* 配网成功：不重启，直接切正常界面 */
            s_setup_mode = false;
            wifi_setup_stop();
            ui_setup_leave();
            bambu_resume_after_setup();   /* 不能再来一遍 esp_wifi_init，否则 ESP_ERROR_CHECK 直接 panic */
            ui_s1_hint(cfg_cloud_ready() ? "" : "未登录 · 设置→拓竹云");
            if (cfg_cloud_ready()) {
                wifi_ap_lower();                /* 重新配网成功后热点没用了，收掉 */
                cloud_start();
            } else {                                /* 首次联网：直接进登录页，不用自己找设置 */
                s_cloud_wait = true;
                wifi_ap_raise();                    /* 先把热点拉起来，手机才连得上登录页 */
                ui_open_cloud();
                bool up = false;
                for (int i = 0; i < 3 && !up; i++)
                    up = (xTaskCreate(cloud_page_task, "cloudup", 10240, NULL, 3, NULL) == pdPASS);
                ESP_LOGW(TAG, "未登录拓竹云：自动进登录页（热点=%s 任务=%s 堆=%dK）",
                         wifi_setup_ap_ssid(), up ? "起" : "失败",
                         (int)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
            }
            ESP_LOGW(TAG, "配网完成，进入正常模式（未重启）");
        }
        /* 云端连上就自动收起云页回首页，手机端也不用再手动退 */
        static bool s_cloud_back;
        if (ui_sub_kind() == SUB_CLOUD && s_cloud_wait && cloud_online()) {
            if (!s_cloud_back) {
                s_cloud_back = true;
                cloud_login_stop();
                ui_sub_close();
                ui_show_page(0);
                ESP_LOGW(TAG, "云已连上，自动回首页");
            }
        } else if (ui_sub_kind() != SUB_CLOUD) { s_cloud_back = false; s_cloud_wait = false; }

        if (ui_sub_kind() == SUB_WIZ && s_wiz_step == 1 && !s_wiz_probing && wiz_http_take()) {
            wiz_http_stop();
            static char host[20];
            snprintf(host, sizeof(host), "%s", ui_wiz_ip());
            ESP_LOGW(TAG, "手机已提交访问码，开始读 SN");
            xTaskCreate(wiz_probe_task, "wizprobe", 6144, host, 3, NULL);
        }

        uint32_t now = esp_timer_get_time() / 1000;
        {   /* 云模式：40 秒没收到 report 就主动 pushall，避免一直“离线” */
            static uint32_t last_req;
            if (cloud_online() && cfg_get()->cloud_dev[0]
                && now - (uint32_t)cloud_last_data() > 40000 && now - last_req > 15000) {
                last_req = now;
                cloud_request_all();
                ESP_LOGW(TAG, "云端 %us 无数据，主动 pushall", (unsigned)((now - (uint32_t)cloud_last_data()) / 1000));
            }
        }
        if (s_re_wifi && now >= s_re_at) {          /* WiFi 重连完成后再起云，避免双 TLS 抢堆 */
            if (bambu_wifi_ok()) { cloud_start(); s_re_wifi = false; s_wifi_note_at = 0; }
            else s_re_at = now + 2000;
        }
        if (ui_sub_kind() == SUB_WIFI && (!s_wifi_note_at || now >= s_wifi_note_at)) {  /* 页面实时状态 */
            static uint32_t last_wf; if (now - last_wf > 1000) {
                last_wf = now;
                ui_wifi_status(!bambu_wifi_ok() ? "网络未连接 · 按 OK 重试"
                              : (cloud_online() ? "已连接 · 云在线" : "WiFi 已连 · 云恢复中"));
            }
        }
        if (s_dry_unit >= 0 && now - s_dry_at > 6000) {   /* 6 秒没进入烘干就如实说 */
            printer_state_t t2; bambu_state_get(&t2);
            if (t2.ams_cnt > s_dry_unit && t2.ams[s_dry_unit].dry_time > 0)
                ui_ams_note("● 静止烘干已启动 45℃ · 6h");
            else
                { char b[40]; int e = bambu_last_err();
                    if (e > 0) snprintf(b, sizeof(b), "未启动 err=%d", e);
                    else snprintf(b, sizeof(b), "未启动 无回执");
                    ui_ams_note(b); }
            s_dry_unit = -1;
        }
        if (s_dump_at && now >= s_dump_at) {
            s_dump_at = 0;
            if (s_setup_mode || ui_sub_kind() != SUB_NONE) {
                bsp_c3_dump_request();
            } else {
                for (int p = 0; p < UI_PAGES; p++) {
                    if (p == 1) { ui_show_page(1); vTaskDelay(pdMS_TO_TICKS(400));
                                  bsp_c3_dump_request(); vTaskDelay(pdMS_TO_TICKS(600));
                                  continue; }
                    ui_show_page(p);
                    vTaskDelay(pdMS_TO_TICKS(400));
                    bsp_c3_dump_request();
                    vTaskDelay(pdMS_TO_TICKS(600));
                }
                ui_show_page(5); s_menu = 2; ui_menu_select(2);
                vTaskDelay(pdMS_TO_TICKS(600)); bsp_c3_dump_request(); vTaskDelay(pdMS_TO_TICKS(600));
            }
            ESP_LOGI(TAG, "dump done");
        }
        if (s_setup_mode) {
            if (now - last_ui >= 1000) {
                last_ui = now;
                ui_setup_status(wifi_setup_status());
            }
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
        }
        if (now - last_ui >= 300) {
            last_ui = now;
            bambu_state_get(&st);
            ui_update(&st);
            if (ui_sub_kind() == SUB_CLOUD) ui_cloud_refresh();
        }
        if (now - last_log >= 10000) {
            last_log = now;
            int soc = -1, mv = -1;
            bsp_c3_battery(&soc, &mv);
            ui_battery(soc);
            ESP_LOGI(TAG, "heap=%d largest=%d wifi=%d batt=%d%% %dmV usb=%d",
                     heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                     heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), bambu_wifi_ok(),
                     soc, mv, (int)bsp_c3_usb_powered());
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}
