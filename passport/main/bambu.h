#pragma once
#include <stdbool.h>
#include "state.h"

/* 云链路没有本地 MQTT 事件，用它同步「在线」标志给 UI */
void bambu_set_online(bool on);
void bambu_set_model(const char *m);   /* 云模式没有本地 SN，用云端 dev_product_name 回填机型 */

/* 把一帧 device/<DEV>/report JSON 合并进全局状态（局域网/云共用） */
void bambu_ingest(const char *data, int len);

/* 启动 WiFi + MQTT 接入（非阻塞，内部自建任务与重连） */
void bambu_start(void);
void bambu_resume_after_setup(void);  /* 配网已连好 WiFi：只建状态，不重开 WiFi */

/* 主动请求一次全量状态（pushall） */
void bambu_request_pushall(void);

/* 下发控制指令（成功返回 true）
 *   pause / resume / stop：{"print":{...}}
 *   led：腔体灯开合 {"system":{"command":"ledctrl",...}} */
bool bambu_cmd_pause(void);
bool bambu_cmd_resume(void);
bool bambu_cmd_stop(void);
bool bambu_cmd_led(bool on);
bool bambu_cmd_gcode(const char *gcode);         /* gcode_line：M104/M140 */
bool bambu_cmd_get_version(void);               /* 零副作用，用于验证开发者模式 */
bool bambu_cmd_dry(int ams_id, bool start, int temp_c, int hours, bool rotate, const char *filament);
int  bambu_last_err(void);
void bambu_clear_err(void);
bool bambu_dry_ack(void);

/* 强制重连 MQTT */
void bambu_reconnect(void);

/* 当前 STA IP（未连返回 ""）与 RSSI */
const char *bambu_ip(void);
int bambu_rssi(void);

/* WiFi 是否已拿到 IP */
bool bambu_wifi_ok(void);

/* ---- 配网（引导页用） ---- */
typedef struct { char ssid[33]; int rssi; unsigned char auth; } bambu_ap_t;
int  bambu_wifi_scan(bambu_ap_t *out, int max);     /* 返回数量，-1 失败；按信号强弱排 */
void bambu_wifi_connect_ap(const char *ssid, const char *pass);  /* 换网并重连 */
const char *bambu_wifi_ssid(void);                  /* 当前已连 SSID，未连返回 "" */

/* 配置变更后重建 MQTT（换打印机/换访问码） */
void bambu_apply_config(void);

/* 局域网发现 / SN 自动识别 */
int  bambu_scan_lan(char ips[][20], int max);
bool bambu_probe_sn(const char *host, const char *code, char *sn, size_t sn_n, int timeout_ms);

