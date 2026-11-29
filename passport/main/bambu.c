/* WiFi + MQTT 数据层：
 * - 只走局域网（开发者模式），订阅 device/<SN>/report，TLS 不校验证书（打印机自签）
 * - 报文是增量推送，用递归深合并（对象合并、数组整块替换）维护一份 cJSON 快照
 * - 合并后抽取字段填 printer_state_t，UI 主循环轮询读取
 */
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/event_groups.h"

#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "nvs_flash.h"
#include "lwip/sockets.h"
#include "lwip/inet.h"
#include <fcntl.h>
#include <errno.h>
#include <sys/select.h>
#include "mqtt_client.h"
#include "lwip/etharp.h"
#include "lwip/ip_addr.h"
#include "json_lite.h"

#include "bambu.h"
#include "lwip/sockets.h"
#include "lwip/inet.h"
#include <sys/socket.h>
#include <fcntl.h>
#include "unistd.h"
#include "secrets.h"
#include "cfg.h"
#include "cloud.h"

static const char *TAG = "bambu";

#define WIFI_BIT BIT0

static EventGroupHandle_t s_evt;
static esp_mqtt_client_handle_t s_mqtt;
static SemaphoreHandle_t s_mtx;
static jnode *s_root;
static int s_bad;
static int s_last_err = -1;    /* 最近一条烘干回执的 err_code，-1 表示未收到 */
static bool s_dry_ack;         /* 是否已收到 ams_filament_drying 的回执（区别于普通状态帧） */
static printer_state_t s_st;
static void mqtt_start(void);
static volatile bool s_wifi_ok, s_online, s_dirty;
static char s_ssid_now[33];
static char s_model_last[12];   /* 云模式没有本地 SN，机型靠绑定列表回填，不能被局部帧清掉 */

/* ---------- 状态访问 ---------- */
void bambu_state_lock(void) { xSemaphoreTake(s_mtx, portMAX_DELAY); }
void bambu_state_unlock(void) { xSemaphoreGive(s_mtx); }

void bambu_set_online(bool on) { s_online = on; }

void bambu_set_model(const char *m)
{
    if (!m || !m[0]) return;
    bambu_state_lock();
    snprintf(s_st.model, sizeof(s_st.model), "%s", m);
    snprintf(s_model_last, sizeof(s_model_last), "%s", m);
    bambu_state_unlock();
    ESP_LOGW("bambu", "机型回填：%s", m);
}

void bambu_state_get(printer_state_t *out)
{
    bambu_state_lock();
    *out = s_st;
    out->connected = s_online;
    bambu_state_unlock();
}

bool bambu_wifi_ok(void) { return s_wifi_ok; }

/* ---------- 取值小工具 ---------- */
static int jint(const jnode *o, const char *k, int def)
{
    const jnode *v = jget(o, k);
    if (!v) return def;
    if (v->type == JNUM) return (int)v->num;
    if (v->type == JSTR && v->s && v->s[0]) return atoi(v->s);
    return def;
}

static float jflt(const jnode *o, const char *k, float def)
{
    const jnode *v = jget(o, k);
    if (!v) return def;
    if (v->type == JNUM) return (float)v->num;
    if (v->type == JSTR && v->s && v->s[0]) return (float)atof(v->s);
    return def;
}

/* 温度字段归一化：不同机型/固件有直传、0.001℃、目标+读数打包三种格式 */
static float temp_norm(float v)
{
    if (v < 0) return v;
    if (v <= 400) return v;                       /* 直传 ℃ */
    if (v < 400000) {
        float t = v / 1000.0f;                    /* 毫度：144181 -> 144.181 */
        return (t <= 400) ? t : -1;
    }
    int hi = ((int)v) >> 16, lo = ((int)v) & 0xFFFF;   /* 高 16 位目标，低 16 位读数 */
    if (hi <= 400 && lo <= 400) return (float)lo;
    return -1;
}

static void jcopy(char *dst, size_t n, const jnode *o, const char *k)
{
    const jnode *v = jget(o, k);
    const char *s = (v && v->type == JSTR) ? v->s : NULL;
    if (!s) { dst[0] = 0; return; }
    strncpy(dst, s, n - 1);
    dst[n - 1] = 0;
}

/* 只保留 S1 用得到的键，避免把整棵报文常驻内存 */
static const char *const k_keep[] = {
    "gcode_state", "mc_percent", "mc_remaining_time",
    "layer_num", "total_layer_num", "stg_cur", "subtask_name",
    "nozzle_temper", "nozzle_target_temper", "bed_temper", "bed_target_temper",
    "nozzle_diameter", "wifi_signal", "print_speed", "spd_mag", "spd_lvl",
    "cooling_fan_speed", "heatbreak_fan_speed", "big_fan1_speed", "big_fan2_speed",
    "ams", "hms", "print_error", NULL
};

static float s_chamber = -1;
/* 能力探测结果：不同机型字段/模块不一样，UI 据此显隐而不是摆假按钮 */
static bool s_cap_lamp = false;     /* lights_report 里出现 chamber_light */
static int  s_nozzle_cnt = 1;       /* device.nozzle.info 数组长度 */
static float s_hotend_last = -1;    /* 热端温度：从全量报文里留底，小报文不清 */
static char  s_ntype_last[24];      /* 喷嘴型号，如 HH05 / stainless */


static void extract(void)
{
    printer_state_t st;
    memset(&st, 0, sizeof(st));
    st.mc_percent = -1;
    st.mc_remaining = -1;
    st.nozzle = st.bed = -1;
    st.nozzle_tgt = st.bed_tgt = -1;
    st.tray_now = 255;
    st.stg_cur = -1;
    st.chamber = s_chamber;
    st.speed_pct = -1;

    const jnode *p = s_root;
    if (!p) { s_st = st; return; }

    jcopy(st.gcode_state, sizeof(st.gcode_state), p, "gcode_state");
    jcopy(st.subtask, sizeof(st.subtask), p, "subtask_name");
    st.mc_percent   = jint(p, "mc_percent", -1);
    st.mc_remaining = jint(p, "mc_remaining_time", -1);
    st.layer       = jint(p, "layer_num", 0);
    st.total_layer = jint(p, "total_layer_num", 0);
    st.stg_cur     = jint(p, "stg_cur", -1);
    st.nozzle      = jflt(p, "nozzle_temper", -1);
    st.nozzle_tgt  = jflt(p, "nozzle_target_temper", -1);
    st.bed         = jflt(p, "bed_temper", -1);
    st.bed_tgt     = jflt(p, "bed_target_temper", -1);
    st.print_error = jint(p, "print_error", 0);
    st.wifi_signal = jint(p, "wifi_signal", 0);
    st.print_speed = jint(p, "print_speed", -1);
    st.speed_pct   = jint(p, "spd_mag", -1);
    if (st.speed_pct < 0) {
        /* spd_mag 缺失时按档位换算：1 静音 50 / 2 标准 100 / 3 运动 124 / 4 狂暴 166 */
        switch (jint(p, "spd_lvl", 0)) {
        case 1: st.speed_pct = 50;  break;
        case 2: st.speed_pct = 100; break;
        case 3: st.speed_pct = 124; break;
        case 4: st.speed_pct = 166; break;
        default: break;
        }
    }
    st.fan_cool    = jint(p, "cooling_fan_speed", -1);
    st.fan_heat    = jint(p, "heatbreak_fan_speed", -1);
    st.fan_big1    = jint(p, "big_fan1_speed", -1);
    st.fan_big2    = jint(p, "big_fan2_speed", -1);
    st.nozzle_dia  = jflt(p, "nozzle_diameter", -1);
    /* 热端温度 / 喷嘴型号：s_root 只留白名单字段，这里用 ingest 时的留底 */
    st.hotend = s_hotend_last;
    snprintf(st.nozzle_type, sizeof(st.nozzle_type), "%s", s_ntype_last);
    st.mat_min = st.mat_max = 0; st.dry_temp = st.dry_hours = 0;

    /* 首条 HMS：hms 是对象数组，元素里 code 形如 0500_0500_0001_0007 */
    const jnode *hms = jget(p, "hms");
    if (hms) {
        const jnode *e = (hms->type == JARR) ? hms->child : hms;
        for (const jnode *n = e; n; n = n->next) {
            const jnode *code = jget(n, "code");
            if (code && code->s && code->s[0]) {
                if (!st.hms_code[0]) snprintf(st.hms_code, sizeof(st.hms_code), "%s", code->s);
                if (st.hms_cnt < 99) st.hms_cnt++;
            }
        }
    }

    const jnode *ams = jget(p, "ams");
    if (ams) {
        st.tray_now = jint(ams, "tray_now", 255);
        const jnode *units = jget(ams, "ams");
        int ui = 0;
        for (const jnode *u = units ? units->child : NULL; u && ui < AMS_MAX; u = u->next, ui++) {
            if (u->type != JOBJ) { ui--; continue; }
            ams_unit_t *au = &st.ams[ui];
            au->id = jint(u, "id", 0);
            jcopy(au->info, sizeof(au->info), u, "info");
            au->humidity_raw = jint(u, "humidity_raw", -1);
            au->humidity     = jint(u, "humidity", 0);
            au->temp         = jflt(u, "temp", -1);
            au->dry_time     = jint(u, "dry_time", -1);

            int ti = 0;
            const jnode *trays = jget(u, "tray");
            for (const jnode *t = trays ? trays->child : NULL; t && ti < AMS_SLOT_MAX; t = t->next) {
                if (t->type != JOBJ) continue;
                ams_slot_t *as = &au->slot[ti];
                as->remain = jint(t, "remain", -1);
                as->temp   = jflt(t, "tray_temp", -1);
                jcopy(as->type, sizeof(as->type), t, "tray_type");
                jcopy(as->color, sizeof(as->color), t, "tray_color");
                /* Bambu 云端可能给 RRGGBBAA(8位) 或 RRGGBB+A(7位)，统一只取前 6 位 */
                if (strlen(as->color) >= 7) as->color[6] = 0;
                as->exist = (as->type[0] && strcmp(as->type, "NONE") != 0);
                if (as->exist && st.mat_min == 0) {
                    st.mat_min = jint(t, "nozzle_temp_min", 0);
                    st.mat_max = jint(t, "nozzle_temp_max", 0);
                    st.dry_temp = jint(t, "drying_temp", 0);
                    st.dry_hours = jint(t, "drying_time", 0);
                }
                ti++;
            }
            au->slot_cnt = ti;
        }
        st.ams_cnt = (ui > 0) ? ui : 0;
    }

    /* 外挂耗材 vt_tray（无 AMS 机型的主要耗材来源） */
    {
        const jnode *vt = jget(p, "vt_tray");
        st.ext_exist = false;
        if (vt) {
            jcopy(st.ext_type, sizeof(st.ext_type), vt, "tray_type");
            jcopy(st.ext_color, sizeof(st.ext_color), vt, "tray_color");
            if (strlen(st.ext_color) >= 7) st.ext_color[6] = 0;
            if (strlen(st.ext_color) == 8) st.ext_color[6] = 0;
            st.ext_remain = jint(vt, "remain", -1);
            st.ext_temp   = jflt(vt, "tray_temp", -1);
            st.ext_exist  = (st.ext_type[0] && strcmp(st.ext_type, "NONE") != 0);
        }
    }

    /* 机型名与能力标记：云模式没有本地 SN，已回填的机型不能被每帧覆盖回“通用” */
    if (!st.model[0] || !strcmp(st.model, "通用")) {
        const char *m = s_model_last[0] ? s_model_last : cfg_model_name();
        snprintf(st.model, sizeof(st.model), "%s", m);
    }
    st.cap_lamp = s_cap_lamp;
    st.cap_chamber = (st.chamber >= 0);
    st.nozzle_cnt = s_nozzle_cnt;
    for (int u = 0; u < st.ams_cnt; u++) {
        int n = st.ams[u].slot_cnt;
        st.ams_kind[u] = (n == 0) ? 0 : (n == 1) ? 3 : (st.ams[u].humidity_raw >= 0) ? 2 : 1;
    }

    st.valid = true;
    s_st = st;
    s_dirty = true;

    /* 打印中 tray_now 会变化：打日志用于核对 HT 槽位编码（累积 4+1 的假设） */
    static int last_tray = 255;
    if (st.tray_now != last_tray) {
        last_tray = st.tray_now;
        ESP_LOGI(TAG, "tray_now=%d（255=空闲）", st.tray_now);
    }
}

/* ---------- MQTT ---------- */
static void request_pushall_raw(void)
{
    if (!s_mqtt) return;
    char topic[96];
    snprintf(topic, sizeof(topic), "device/%s/request", cfg_get()->serial);
    const char *payload =
        "{\"pushing\":{\"sequence_id\":\"0\",\"command\":\"pushall\"}}";
    esp_mqtt_client_publish(s_mqtt, topic, payload, 0, 0, 0);
}

void bambu_request_pushall(void)
{
    if (cfg_get()->cloud_mode && cloud_online()) { cloud_request_all(); return; }   /* 云端只读：向云发 pushall */
    request_pushall_raw();
}

/* ---------- 控制指令下发 ---------- */
static int s_seq = 1;

/* sequence_id 必须全局单调递增且不回头：打印机按它做重放校验，
   重复/回退会被判 "mqtt message verify failed"（err_code 84033543）。
   这里落盘到 NVS，重启后接着上次的号继续发。 */
static void seq_load(void)
{
    nvs_handle_t h;
    if (nvs_open("bseq", NVS_READWRITE, &h) == ESP_OK) {
        int32_t v = 0;
        if (nvs_get_i32(h, "n", &v) == ESP_OK && v > 0) s_seq = v;
        nvs_close(h);
    }
}
static int next_seq(void)
{
    nvs_handle_t h;
    s_seq++;
    if (nvs_open("bseq", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "n", s_seq);
        nvs_commit(h);
        nvs_close(h);
    }
    return s_seq;
}

static bool publish_payload(const char *payload)
{
    if (!s_mqtt) {
        ESP_LOGW(TAG, "指令未发：MQTT 未初始化");
        return false;
    }
    char topic[96];
    snprintf(topic, sizeof(topic), "device/%s/request", cfg_get()->serial);
    int id = esp_mqtt_client_publish(s_mqtt, topic, payload, 0, 0, 0);
    ESP_LOGI(TAG, "下发 -> %s | ret=%d", payload, id);
    return id >= 0;
}

static bool cmd_print(const char *cmd)
{
    char buf[128];
    snprintf(buf, sizeof(buf),
             "{\"print\":{\"sequence_id\":\"%d\",\"command\":\"%s\"}}", next_seq(), cmd);
    return publish_payload(buf);
}

bool bambu_cmd_pause(void)  { return cmd_print("pause"); }
bool bambu_cmd_resume(void) { return cmd_print("resume"); }
bool bambu_cmd_stop(void)   { return cmd_print("stop"); }

bool bambu_cmd_led(bool on)
{
    char buf[224];
    snprintf(buf, sizeof(buf),
             "{\"system\":{\"sequence_id\":\"%d\",\"command\":\"ledctrl\","
             "\"led_node\":\"chamber_light\",\"led_mode\":\"%s\","
             "\"led_on_time\":500,\"led_off_time\":500,\"loop_times\":0,"
             "\"interval_time\":1000}}",
             next_seq(), on ? "on" : "off");
    return publish_payload(buf);
}

bool bambu_cmd_gcode(const char *gcode)
{
    char buf[192], esc[96];
    int j = 0;
    for (const char *p = gcode; *p && j < (int)sizeof(esc) - 3; p++) {
        if (*p == '\n') { esc[j++] = '\\'; esc[j++] = 'n'; }
        else if (*p == '"' || *p == '\\') { esc[j++] = '\\'; esc[j++] = *p; }
        else esc[j++] = *p;
    }
    esc[j] = 0;
    snprintf(buf, sizeof(buf),
             "{\"print\":{\"sequence_id\":\"%d\",\"command\":\"gcode_line\",\"param\":\"%s\"}}",
             next_seq(), esc);
    return publish_payload(buf);
}

bool bambu_cmd_get_version(void)
{
    char buf[128];
    snprintf(buf, sizeof(buf),
             "{\"print\":{\"sequence_id\":\"%d\",\"command\":\"get_version\"}}", next_seq());
    return publish_payload(buf);
}

/* AMS 烘干：mode 0=停，1=按时长烘干。close_power_conflict 必须 true，
   否则固件会静默忽略整条指令（社区实测）。 */
int bambu_last_err(void) { return s_last_err; }
void bambu_clear_err(void) { s_last_err = -1; s_dry_ack = false; }
bool bambu_dry_ack(void) { return s_dry_ack; }

bool bambu_cmd_dry(int ams_id, bool start, int temp_c, int hours, bool rotate, const char *filament)
{
    char buf[384];
    snprintf(buf, sizeof(buf),
             "{\"print\":{\"sequence_id\":\"%d\",\"command\":\"ams_filament_drying\","
             "\"ams_id\":%d,\"mode\":%d,\"temp\":%d,\"duration\":%d,\"humidity\":0,"
             "\"rotate_tray\":%s,\"filament\":\"%s\",\"cooling_temp\":%d,"
             "\"close_power_conflict\":true}}",
             next_seq(), ams_id, start ? 1 : 0, start ? temp_c : 0, start ? hours : 0,
             rotate ? "true" : "false",
             (start && filament) ? filament : "",
             start ? (temp_c < 45 ? 45 : temp_c) : 45);
    return publish_payload(buf);
}


/* ---------- 局域网发现：扫本机 /24 的 8883 ---------- */
int bambu_scan_lan(char ips[][20], int max)
{
    const char *me = bambu_ip();
    int a = 0, b = 0, c = 0, d = 0;
    if (!me[0] || sscanf(me, "%d.%d.%d.%d", &a, &b, &c, &d) != 4) return 0;
    char base[16];
    snprintf(base, sizeof(base), "%d.%d.%d.", a, b, c);
    int found = 0;
    const int B = 8;
    for (int start = 1; start <= 254 && found < max; start += B) {
        int fd[B]; char ipx[B][20]; int n = 0;
        for (int k = 0; k < B && start + k <= 254; k++) {
            int i = start + k;
            if (i == d || i == 1 || i == 254) continue;   /* 跳过自己与网关 */
            snprintf(ipx[n], sizeof(ipx[n]), "%s%d", base, i);
            fd[n] = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (fd[n] < 0) continue;
            fcntl(fd[n], F_SETFL, O_NONBLOCK);
            struct sockaddr_in sa = {0};
            sa.sin_family = AF_INET; sa.sin_port = htons(8883);
            inet_aton(ipx[n], &sa.sin_addr);
            connect(fd[n], (struct sockaddr *)&sa, sizeof(sa));
            n++;
        }
        fd_set wf, ef; FD_ZERO(&wf); FD_ZERO(&ef); int mx = -1;
        for (int k = 0; k < n; k++) {
            FD_SET(fd[k], &wf); FD_SET(fd[k], &ef);
            if (fd[k] > mx) mx = fd[k];
        }
        struct timeval tv = { .tv_sec = 0, .tv_usec = 350000 };
        select(mx + 1, NULL, &wf, &ef, &tv);
        for (int k = 0; k < n; k++) {
            int err = -1, elen = sizeof(err);
            bool ok = FD_ISSET(fd[k], &wf) && !FD_ISSET(fd[k], &ef);
            if (ok && getsockopt(fd[k], SOL_SOCKET, SO_ERROR, &err, (void *)&elen) == 0
                && err == 0 && found < max)
                snprintf(ips[found++], 20, "%s", ipx[k]);
            close(fd[k]);
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    ESP_LOGW(TAG, "扫描完成，8883 开放主机 %d 台", found);
    return found;
}

/* ---------- 用访问码连上去，从通配订阅里读真实 SN ---------- */
static esp_mqtt_client_handle_t s_probe;
static char s_psn[24];
static volatile int s_pst;          /* 0 未开始 1 搜索中 2 成功 3 失败 */

static void probe_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    esp_mqtt_event_handle_t e = (esp_mqtt_event_handle_t)data;
    if ((esp_mqtt_event_id_t)id == MQTT_EVENT_CONNECTED) {
        esp_mqtt_client_subscribe(s_probe, "device/+/report", 0);
        ESP_LOGW(TAG, "探针已连上，订阅通配 topic");
    } else if ((esp_mqtt_event_id_t)id == MQTT_EVENT_DATA && e->topic_len > 0) {
        const char *p = e->topic;
        int n = e->topic_len;
        const char *pre = strstr(p, "device/");
        if (pre && pre - p < n) {
            const char *s0 = pre + 7;
            const char *s1 = memchr(s0, '/', n - (s0 - p));
            if (s1 && s1 > s0 && s1 - s0 < 20) {
                memcpy(s_psn, s0, s1 - s0); s_psn[s1 - s0] = 0;
                if (strstr(s_psn, "report")) { s_psn[0] = 0; return; }
                s_pst = 2;
            }
        }
    }
}

bool bambu_probe_sn(const char *host, const char *code, char *sn, size_t sn_n, int timeout_ms)
{
    if (!host[0] || !code[0]) return false;
    s_psn[0] = 0; s_pst = 1;
    if (s_mqtt) { esp_mqtt_client_stop(s_mqtt); esp_mqtt_client_destroy(s_mqtt); s_mqtt = NULL; }
    static char uri[64];
    snprintf(uri, sizeof(uri), "mqtts://%s:8883", host);
    esp_mqtt_client_config_t mc = { 0 };
    mc.broker.address.uri = uri;
    mc.credentials.username = "bblp";
    mc.credentials.authentication.password = code;
    static char pcid[32];
    uint8_t mac[6] = {0};
    esp_wifi_get_mac(WIFI_IF_STA, mac);
    snprintf(pcid, sizeof(pcid), "p2s-probe-%02x%02x%02x", mac[3], mac[4], mac[5]);
    mc.credentials.client_id = pcid;
    mc.session.keepalive = 30;
    mc.network.timeout_ms = 8000;
    mc.session.protocol_ver = MQTT_PROTOCOL_V_3_1_1;
    mc.buffer.size = 16384;
    mc.buffer.out_size = 1024;
    mc.broker.verification.skip_cert_common_name_check = true;

    s_probe = esp_mqtt_client_init(&mc);
    esp_mqtt_client_register_event(s_probe, ESP_EVENT_ANY_ID, probe_event, NULL);
    esp_mqtt_client_start(s_probe);

    int waited = 0;
    while (s_pst == 1 && waited < timeout_ms) { vTaskDelay(pdMS_TO_TICKS(100)); waited += 100; }
    bool ok = (s_pst == 2);
    esp_mqtt_client_stop(s_probe);
    esp_mqtt_client_destroy(s_probe);
    s_probe = NULL;
    if (ok) { snprintf(sn, sn_n, "%s", s_psn); }
    ESP_LOGW(TAG, "探针结果 %s SN=%s", ok ? "成功" : "失败", ok ? s_psn : "-");
    return ok;
}

void bambu_apply_config(void)
{
    ESP_LOGI(TAG, "应用新配置 %s · %s", cfg_get()->host, cfg_get()->serial);
    if (s_mqtt) {
        esp_mqtt_client_stop(s_mqtt);
        esp_mqtt_client_destroy(s_mqtt);
        s_mqtt = NULL;
    }
    bambu_state_lock();
    s_online = false;
    if (s_root) { jfree(s_root); s_root = NULL; }
    memset(&s_st, 0, sizeof(s_st));
    s_st.tray_now = 255;
    s_st.mc_percent = -1;
    s_st.mc_remaining = -1;
    s_st.stg_cur = -1;
    s_chamber = -1;
    s_cap_lamp = false;
    s_nozzle_cnt = 1;
    bambu_state_unlock();
    if (s_wifi_ok && cfg_get()->host[0]) mqtt_start();   /* 没绑打印机就别建空 IP 的客户端 */
}

void bambu_reconnect(void)
{
    if (s_mqtt) esp_mqtt_client_reconnect(s_mqtt);
    ESP_LOGI(TAG, "手动重连 MQTT");
}

/* 把一帧 report 合并进全局状态：局域网与云端共用 */
void bambu_ingest(const char *data, int len)
{

    if (len <= 0 || len > 24 * 1024) return;
    /* 只留指令回执：get_version 回包 / 非空 hms / 灯状态，避免 pushall 刷屏 */
    if (strstr(data, "\"get_version\"") || strstr(data, "\"hms\":[{\"")
        || strstr(data, "chamber_light"))
        ESP_LOGI(TAG, "RX %.400s", data);
    /* 调试：把含 err_code 的片段打出来，定位固件拒绝原因 */
    /* 只记录烘干命令的回执；普通状态帧里的 err_code:0 会误判成功 */
    if (strstr(data, "err_code") && strstr(data, "ams_filament_drying")) {
        char *q = strstr(data, "err_code");
        char *d = strchr(q, ':');
        if (d) { s_last_err = atoi(d + 1); s_dry_ack = true; }
        if (s_last_err) ESP_LOGW(TAG, "烘干回执被拒 err=%d", s_last_err);
    }
    jnode *msg = jparse(data, len);
    if (!msg) {
        if (s_bad++ < 3) ESP_LOGW(TAG, "报文解析失败（%d 字节）", len);
        return;
    }
    jnode *p = jget(msg, "print");
    if (p && p->type == JOBJ) {
        bambu_state_lock();
        if (!s_root) s_root = jparse("{}", 2);
        jmove_into(s_root, p, k_keep);
        /* 腔温在 device.ctc.info.temp，单独取（不在白名单里，避免常驻大对象） */
        const jnode *dev = jget(p, "device");
        const jnode *ctc = dev ? jget(dev, "ctc") : NULL;
        const jnode *info = ctc ? jget(ctc, "info") : NULL;
        float t = info ? temp_norm(jflt(info, "temp", -1)) : -1;
        if (t >= 0) s_chamber = t;

        /* 热端温度 / 喷嘴型号留底（device 段不进 s_root，只能在这里取） */
        {
            const jnode *ex = dev ? jget(dev, "extruder") : NULL;
            const jnode *ei = ex ? jget(ex, "info") : NULL;
            const jnode *e0 = (ei && ei->type == JARR) ? ei->child : NULL;
            if (e0) { float ht = temp_norm(jflt(e0, "temp", -1)); if (ht >= 0) s_hotend_last = ht; }
            const jnode *nt = jget(p, "nozzle_type");
            if (nt && nt->s && nt->s[0])
                snprintf(s_ntype_last, sizeof(s_ntype_last), "%s", nt->s);
            const jnode *nz = dev ? jget(dev, "nozzle") : NULL;
            const jnode *nzi = nz ? jget(nz, "info") : NULL;
            const jnode *nz0 = (nzi && nzi->type == JARR) ? nzi->child : NULL;
            if (nz0 && !s_ntype_last[0]) jcopy(s_ntype_last, sizeof(s_ntype_last), nz0, "type");
        }

        /* 双喷嘴机型（H2D/H2C）：device.nozzle.info 是数组，长度=喷嘴数 */
        const jnode *noz = dev ? jget(dev, "nozzle") : NULL;
        const jnode *ni = noz ? jget(noz, "info") : NULL;
        if (ni && ni->type == JARR) {
            int c = 0;
            for (const jnode *n = ni->child; n; n = n->next) c++;
            if (c > 0) s_nozzle_cnt = c;
        }

        /* 腔灯：只有带腔灯的机型才在 lights_report 里出现 chamber_light */
        const jnode *lr = jget(p, "lights_report");
        if (lr && lr->type == JARR) {
            for (const jnode *n = lr->child; n; n = n->next) {
                const jnode *node = jget(n, "node");
                if (node && node->s && !strcmp(node->s, "chamber_light")) s_cap_lamp = true;
            }
        }
        extract();
        static int s_ok = 0;
        if (s_ok++ < 4) {
            ESP_LOGI(TAG, "数据到达 %d 字节 | 状态=%s 进度=%d%% 剩余=%dmin 层=%d/%d "
                     "槽=%d AMS台数=%d 喷=%.0f/%.0f 床=%.0f 腔=%.0f",
                     len, s_st.gcode_state, s_st.mc_percent, s_st.mc_remaining,
                     s_st.layer, s_st.total_layer, s_st.tray_now, s_st.ams_cnt,
                     s_st.nozzle, s_st.nozzle_tgt, s_st.bed, s_st.chamber);
        }
        bambu_state_unlock();
    }
    jfree(msg);
    return;
}

static void mqtt_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    esp_mqtt_event_handle_t e = (esp_mqtt_event_handle_t)data;
    switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED: {
        s_online = true;
        char topic[96];
        snprintf(topic, sizeof(topic), "device/%s/report", cfg_get()->serial);
        esp_mqtt_client_subscribe(s_mqtt, topic, 0);
        ESP_LOGI(TAG, "MQTT 已连接，订阅 %s", topic);
        request_pushall_raw();
        break;
    }
    case MQTT_EVENT_DISCONNECTED:
        s_online = false;
        ESP_LOGW(TAG, "MQTT 断开，等待重连");
        break;
    case MQTT_EVENT_DATA:
        bambu_ingest(e->data, e->data_len);
        break;
    default: break;
    }
}

static void mqtt_start(void)
{
    if (s_mqtt || !cfg_get()->host[0]) return;   /* 没有打印机 IP 就别建空地址客户端 */
    static char uri[64];
    snprintf(uri, sizeof(uri), "mqtts://%s:8883", cfg_get()->host);

    esp_mqtt_client_config_t cfg = { 0 };
    cfg.broker.address.uri = uri;
    cfg.credentials.username = "bblp";
    cfg.credentials.authentication.password = cfg_get()->code;
    static char cid[32];
    uint8_t mac[6] = {0};
    esp_wifi_get_mac(WIFI_IF_STA, mac);              /* 多台面板同网时避免互相踢线 */
    snprintf(cid, sizeof(cid), "p2s-panel-%02x%02x%02x", mac[3], mac[4], mac[5]);
    cfg.credentials.client_id = cid;
    cfg.session.keepalive = 60;
    cfg.network.timeout_ms = 20000;
    cfg.network.reconnect_timeout_ms = 5000;
    cfg.session.protocol_ver = MQTT_PROTOCOL_V_3_1_1;
    /* pushall 整包约 15KB，esp-mqtt 默认 1024 会截断，必须放大接收缓冲 */
    cfg.buffer.size = 24576;
    cfg.buffer.out_size = 2048;
    /* 不提供 CA —— esp-tls 在无 cacert / 无 bundle 时不做链校验，正好接受自签证书 */
    cfg.broker.verification.skip_cert_common_name_check = true;

    s_mqtt = esp_mqtt_client_init(&cfg);
    esp_mqtt_client_register_event(s_mqtt, ESP_EVENT_ANY_ID, mqtt_event, NULL);
    esp_mqtt_client_start(s_mqtt);
}

/* ---------- 配网：扫描 + 换网 ---------- */
const char *bambu_wifi_ssid(void) { return s_ssid_now; }

int bambu_wifi_scan(bambu_ap_t *out, int max)
{
    if (!out || max <= 0) return -1;
    wifi_scan_config_t sc = { 0 };
    sc.show_hidden = false;
    /* 连着 AP 时扫描偶尔返回 WIFI_STATE（上一次扫描还没退完），重试一次 */
    esp_err_t e = esp_wifi_scan_start(&sc, true);
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "扫描首次失败 %s，重试", esp_err_to_name(e));
        esp_wifi_scan_stop();
        vTaskDelay(pdMS_TO_TICKS(250));
        e = esp_wifi_scan_start(&sc, true);
    }
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "扫描失败 %s", esp_err_to_name(e));
        return -1;
    }

    uint16_t num = 0;
    esp_wifi_scan_get_ap_num(&num);
    if (num > 32) num = 32;
    static wifi_ap_record_t rec[32];
    if (num == 0 || esp_wifi_scan_get_ap_records(&num, rec) != ESP_OK) return 0;

    int n = 0;
    for (int i = 0; i < num && n < max; i++) {
        if (!rec[i].ssid[0]) continue;
        /* 同名 AP 只留信号最强的一条 */
        int dup = -1;
        for (int k = 0; k < n; k++) if (!strcmp(out[k].ssid, (char *)rec[i].ssid)) { dup = k; break; }
        if (dup >= 0) {
            if (rec[i].rssi > out[dup].rssi) out[dup].rssi = rec[i].rssi;
            continue;
        }
        snprintf(out[n].ssid, sizeof(out[n].ssid), "%s", (char *)rec[i].ssid);
        out[n].rssi = rec[i].rssi;
        out[n].auth = (unsigned char)rec[i].authmode;
        n++;
    }
    /* 信号强的排前面（冒泡，n 很小） */
    for (int i = 0; i < n; i++)
        for (int k = i + 1; k < n; k++)
            if (out[k].rssi > out[i].rssi) { bambu_ap_t t = out[i]; out[i] = out[k]; out[k] = t; }
    ESP_LOGI(TAG, "扫描到 %d 个 2.4G 网络", n);
    return n;
}

void bambu_wifi_connect_ap(const char *ssid, const char *pass)
{
    if (!ssid || !ssid[0]) return;
    wifi_config_t wc = { 0 };
    strncpy((char *)wc.sta.ssid, ssid, sizeof(wc.sta.ssid) - 1);
    strncpy((char *)wc.sta.password, pass ? pass : "", sizeof(wc.sta.password) - 1);
    wc.sta.threshold.authmode = WIFI_AUTH_OPEN;   /* 由 AP 实际加密方式决定 */
    ESP_LOGW(TAG, "切换 WiFi -> %s", ssid);
    s_wifi_ok = false;
    esp_wifi_disconnect();
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    esp_wifi_connect();
}

/* ---------- WiFi ---------- */
static char s_ip[20] = "";
const char *bambu_ip(void) { return s_ip; }

int bambu_rssi(void)
{
    wifi_ap_record_t ap = { 0 };
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) return ap.rssi;
    return 0;
}

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_wifi_ok = false;
        s_online = false;
        static int n;
        if (++n <= 3 || (n % 20) == 0) ESP_LOGW(TAG, "WiFi 断开（第 %d 次），重连", n);
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = (ip_event_got_ip_t *)data;
        ESP_LOGI(TAG, "WiFi 已连上，IP " IPSTR, IP2STR(&e->ip_info.ip));
        snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&e->ip_info.ip));
        snprintf(s_ssid_now, sizeof(s_ssid_now), "%s", cfg_get()->ssid);
        s_wifi_ok = true;
        {
            wifi_ap_record_t ap = { 0 };
            if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
                ESP_LOGI(TAG, "接入点 BSSID=%02x:%02x:%02x:%02x:%02x:%02x 信道=%d RSSI=%d",
                         ap.bssid[0], ap.bssid[1], ap.bssid[2], ap.bssid[3], ap.bssid[4], ap.bssid[5],
                         ap.primary, ap.rssi);
            }
        }
        if (cfg_get()->host[0] && !cfg_cloud_ready()) mqtt_start();   /* 云模式/未绑定不建局域网客户端 */
    }
}

/* 配网成功后接管：WiFi 已经由配网模块连好，这里只建互斥量/状态，绝不重复 esp_wifi_init */
void bambu_resume_after_setup(void)
{
    if (!s_mtx) s_mtx = xSemaphoreCreateMutex();
    if (!s_evt) s_evt = xEventGroupCreate();
    memset(&s_st, 0, sizeof(s_st));
    s_st.mc_percent = -1;
    s_st.mc_remaining = -1;
    s_st.tray_now = 255;
    s_st.stg_cur = -1;

    wifi_ap_record_t ap = { 0 };
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        s_wifi_ok = true;
        snprintf(s_ssid_now, sizeof(s_ssid_now), "%s", (const char *)ap.ssid);
    }
    esp_netif_t *nif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (nif) {
        esp_netif_ip_info_t ip = { 0 };
        if (esp_netif_get_ip_info(nif, &ip) == ESP_OK && ip.ip.addr)
            snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&ip.ip));
    }
    ESP_LOGW(TAG, "配网后接管：WiFi=%d IP=%s，跳过一次 init", s_wifi_ok, s_ip);
}

void bambu_start(void)
{
    /* 这两个组件 DEBUG 级会每帧刷屏，USB 串口日志是阻塞写，直接把界面拖卡 */
    esp_log_level_set("esp-tls", ESP_LOG_WARN);
    esp_log_level_set("mqtt_client", ESP_LOG_WARN);
    seq_load();     /* 接着上次的 sequence_id 继续，避免被打印机判为重放 */
    s_mtx = xSemaphoreCreateMutex();
    s_evt = xEventGroupCreate();
    memset(&s_st, 0, sizeof(s_st));
    s_st.mc_percent = -1;
    s_st.mc_remaining = -1;
    s_st.tray_now = 255;
    s_st.stg_cur = -1;

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_t *sta = esp_netif_create_default_wifi_sta();
    (void)sta;   /* 仅静态 IP 模式用 */
#if USE_STATIC_IP
    {
        esp_netif_dhcpc_stop(sta);
        esp_netif_ip_info_t ip = {0};
        ip.ip.addr = ipaddr_addr(STATIC_IP);
        ip.gw.addr = ipaddr_addr(STATIC_GW);
        ip.netmask.addr = ipaddr_addr("255.255.255.0");
        esp_netif_set_ip_info(sta, &ip);
        ESP_LOGW(TAG, "静态 IP %s", STATIC_IP);
    }
#endif

    wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&ic));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                        wifi_event, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                        wifi_event, NULL, NULL));

    wifi_config_t wc = { 0 };
    strncpy((char *)wc.sta.ssid, cfg_get()->ssid, sizeof(wc.sta.ssid) - 1);
    strncpy((char *)wc.sta.password, cfg_get()->pass, sizeof(wc.sta.password) - 1);
    wc.sta.threshold.authmode = WIFI_AUTH_WPA_WPA2_PSK;

    {   /* 配网切过来时热点还在：保持 APSTA，别把手机正在看的登录页一起关掉 */
        wifi_mode_t m0 = WIFI_MODE_NULL;
        esp_wifi_get_mode(&m0);
        if (m0 == WIFI_MODE_APSTA) ESP_LOGW(TAG, "配网模式转正常：保持 APSTA");
        else ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    }
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_ps(WIFI_PS_NONE);   /* 省电模式会让 TLS 握手偶发 select 超时 */

    /* 打印机空闲会进 Wi-Fi 省电、不回 ARP 广播；静态 ARP 让它可被直接寻址 */
#if USE_STATIC_ARP && defined(PRINTER_MAC)
    {
        ip4_addr_t pip;
        struct eth_addr pmac;
        unsigned m[6];
        if (ip4addr_aton(cfg_get()->host, &pip) &&
            sscanf(PRINTER_MAC, "%x:%x:%x:%x:%x:%x", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) == 6) {
            for (int i = 0; i < 6; i++) pmac.addr[i] = (uint8_t)m[i];
            etharp_add_static_entry(&pip, &pmac);
            ESP_LOGI(TAG, "静态 ARP %s -> %s", cfg_get()->host, PRINTER_MAC);
        }
    }
#endif
    ESP_LOGI(TAG, "WiFi 开始连接 SSID=%s", cfg_get()->ssid);
}
