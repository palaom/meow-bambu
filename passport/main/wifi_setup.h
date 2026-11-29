#pragma once
#include <stdbool.h>

/* 手机协助配网：设备开 SoftAP + 内置 HTTP 表单，手机浏览器填写 SSID/密码 */

bool        wifi_setup_needed(void);   /* 当前没存 WiFi 配置 */
void        wifi_setup_start(void);    /* 起 AP + HTTP（配网页已显示后再调） */
bool        wifi_setup_start_live(void); /* 已联网运行中直接进配网：不重启、不重新 init WiFi */
bool        wifi_ap_raise(void);        /* 向导页额外开热点，手机连上即访问设备页面 */
void        wifi_ap_lower(void);        /* 关掉热点（STA 保持联网），手机自动切回自家 WiFi */
const char *wifi_setup_ap_ssid(void);  /* 热点名，如 MeowBambu-1C88 */
bool        wifi_setup_connected(void);  /* 已拿到 IP，可切到正常界面 */
void        wifi_setup_stop(void);     /* 停配网页，AP 保留 */
const char *wifi_setup_status(void);   /* 一行状态：配网中 / 已保存，正在连接… / 失败 */
