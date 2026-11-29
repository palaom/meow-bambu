/* 拓竹云接入：HTTPS 登录 + 云 MQTT 只读订阅。
 * 认证：用户名 u_<uid>，密码 accessToken；订阅 device/+/report，不发 request。 */
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_http_client.h"
#include "mqtt_client.h"
#include "esp_wifi.h"
#include "cfg.h"
#include "bambu.h"
#include "cloud.h"
#include "json_lite.h"

static const char *TAG = "cloud";

#define API_BASE "https://api.bambulab.cn"
#define MQTT_URI "mqtts://cn.mqtt.bambulab.com:8883"

static esp_mqtt_client_handle_t s_cli;
static volatile bool s_online;
static char s_status[48] = "云 未登录";
static char s_resp[6144];          /* 登录/偏好接口响应（静态，避免碎片） */
static char s_uname[24];

const char *cloud_status(void) { return s_status; }
bool cloud_online(void) { return s_online; }
const char *cloud_ap_hint(void) { return "http://192.168.4.1"; }

/* ---------------- HTTP ---------------- */
static void json_escape(char *dst, size_t n, const char *src)
{
    size_t o = 0;
    for (const char *p = src; *p && o + 2 < n; p++) {
        if (*p == '"' || *p == '\\') dst[o++] = '\\';
        dst[o++] = *p;
    }
    dst[o] = 0;
}

static int http_once(const char *url, const char *body, const char *bearer)
{
    esp_http_client_config_t c = { 0 };
    c.url = url;
    c.timeout_ms = 20000;
    c.buffer_size = 4096;
    c.buffer_size_tx = 1024;
    esp_http_client_handle_t h = esp_http_client_init(&c);
    if (!h) return -1;

    esp_http_client_set_header(h, "Content-Type", "application/json");
    esp_http_client_set_header(h, "Accept", "application/json");
    esp_http_client_set_header(h, "X-BBL-Client-Type", "slicer");
    esp_http_client_set_header(h, "X-BBL-Client-Name", "BambuStudio");
    esp_http_client_set_header(h, "X-BBL-Client-Version", "01.09.00.00");
    if (bearer && bearer[0]) {
        static char a[1160];
        snprintf(a, sizeof(a), "Bearer %s", bearer);
        esp_http_client_set_header(h, "Authorization", a);
    }

    int blen = body ? (int)strlen(body) : 0;
    esp_http_client_set_method(h, blen ? HTTP_METHOD_POST : HTTP_METHOD_GET);  /* 不设就是 GET，登录端点只收 POST 会 404 */
    if (esp_http_client_open(h, blen) != ESP_OK) {
        esp_http_client_cleanup(h);
        return -1;
    }
    if (blen) esp_http_client_write(h, body, blen);
    esp_http_client_fetch_headers(h);

    int total = 0, r;
    while (total < (int)sizeof(s_resp) - 1) {
        r = esp_http_client_read(h, s_resp + total, sizeof(s_resp) - 1 - total);
        if (r <= 0) break;
        total += r;
    }
    s_resp[total] = 0;
    int st = esp_http_client_get_status_code(h);
    esp_http_client_close(h);
    esp_http_client_cleanup(h);
    ESP_LOGI(TAG, "%s -> HTTP %d，%d 字节", url, st, total);
    return st;
}

static const char *jstr(const jnode *o, const char *k)
{
    const jnode *n = jget(o, k);
    return (n && n->type == JSTR && n->s) ? n->s : NULL;
}

/* 代发短信验证码：成功 200；被极验拦时 418 且响应里带 captchaId */
int cloud_sms_code(const char *phone, char *msg, size_t n)
{
    static char body[160];
    snprintf(body, sizeof(body), "{\"phone\":\"%s\"}", phone);
    int st = http_once(API_BASE "/v1/user-service/user/sendsmscode", body, NULL);
    if (st == 200) {
        snprintf(msg, n, "验证码已发送，请查收短信");
    } else if (st == 418 || strstr(s_resp, "captcha")) {
        snprintf(msg, n, "拓竹要求人机验证：请打开拓竹 App 用同一号码点「获取验证码」，再回本页填码");
    } else {
        snprintf(msg, n, "发码失败（HTTP %d），请改用拓竹 App 获取", st);
    }
    return st;
}

/* ---------------- 登录 ---------------- */
cloud_login_res_t cloud_login(const char *account, const char *password, const char *code, char *err, size_t err_n)
{
    static char body[320];
    char a[80], p[80], c[16];
    json_escape(a, sizeof(a), account);
    json_escape(p, sizeof(p), password);
    if (code && code[0]) {
        json_escape(c, sizeof(c), code);      /* 密码或验证码二选一，不要同时带 */
        snprintf(body, sizeof(body), "{\"account\":\"%s\",\"code\":\"%s\"}", a, c);
    } else {
        snprintf(body, sizeof(body), "{\"account\":\"%s\",\"password\":\"%s\"}", a, p);
    }

    snprintf(s_status, sizeof(s_status), "云 登录中…");
    int st = http_once(API_BASE "/v1/user-service/user/login", body, NULL);
    if (st <= 0) { snprintf(err, err_n, "网络不通：拿不到登录响应"); return CLOUD_LOGIN_NET; }

    jnode *j = jparse(s_resp, strlen(s_resp));
    if (!j) { snprintf(err, err_n, "响应不是 JSON（HTTP %d）", st); return CLOUD_LOGIN_FMT; }

    const char *tok = jstr(j, "accessToken");
    if (!tok || !tok[0]) {
        const char *lt = jstr(j, "loginType");
        if (lt && strstr(lt, "verifyCode")) {
            snprintf(err, err_n, "需要验证码：把手机/邮箱收到的 6 位码填进上方输入框再提交");
            jfree(j);
            return CLOUD_LOGIN_NEED_CODE;
        }
        const char *m = jstr(j, "error") ? jstr(j, "error") : jstr(j, "message");
        if (m && strstr(m, "Incorrect account or password"))
            snprintf(err, err_n, "账号或密码不对：核对手机号/邮箱每一位，以及密码（HTTP %d）", st);
        else
            snprintf(err, err_n, "%s（HTTP %d）", m ? m : "账号或密码不对", st);
        jfree(j);
        return CLOUD_LOGIN_AUTH;
    }
    static char token[1120];
    snprintf(token, sizeof(token), "%s", tok);

    /* uid：先在登录响应里找，找不到再查 preference */
    char uid[24] = { 0 };
    const jnode *u = jget(j, "uid");
    if (u && u->type == JNUM) snprintf(uid, sizeof(uid), "%.0f", u->num);
    else if (u && u->type == JSTR && u->s) snprintf(uid, sizeof(uid), "%s", u->s);
    jfree(j);

    if (!uid[0]) {
        st = http_once(API_BASE "/v1/design-user-service/my/preference", NULL, token);
        jnode *p2 = jparse(s_resp, strlen(s_resp));
        if (p2) {
            const jnode *uu = jget(p2, "uid");
            if (!uu || uu->type != JNUM) {
                const jnode *user = jget(p2, "user");
                if (user) uu = jget(user, "uid");
            }
            if (uu && uu->type == JNUM) snprintf(uid, sizeof(uid), "%.0f", uu->num);
            else if (uu && uu->type == JSTR && uu->s) snprintf(uid, sizeof(uid), "%s", uu->s);
            jfree(p2);
        }
    }
    if (!uid[0]) { snprintf(err, err_n, "拿到 token 但读不到用户 ID"); return CLOUD_LOGIN_FMT; }

    if (!cfg_save_cloud(uid, token)) {
        snprintf(err, err_n, "凭据写入 NVS 失败（token %d 字节）", (int)strlen(token));
        return CLOUD_LOGIN_FMT;
    }
    snprintf(err, err_n, "已登录 uid=%s", uid);
    ESP_LOGI(TAG, "登录成功 uid=%s token=%d 字节", uid, (int)strlen(token));
    return CLOUD_LOGIN_OK;
}

/* ---------------- 云 MQTT ---------------- */
static void bind_task(void *arg);

/* 账号下的打印机列表（bind 响应） */
static char s_did[CLOUD_DEV_MAX][24];
static char s_dname[CLOUD_DEV_MAX][40];
static char s_dmod[CLOUD_DEV_MAX][16];
static int  s_dcnt;
static volatile bool s_pending;      /* 还没确认用哪台 */
static volatile bool s_bind_busy;    /* 只允许一个拉列表任务（并发 TLS 会把堆打穿） */
static volatile bool s_bind_err;     /* 最近一次拉列表失败 */
static volatile bool s_skip;         /* 用户主动退出选择页：本轮不再自动弹 */
static volatile int64_t s_last_data; /* 最近一次收到 report 的时间（ms） */

void cloud_request_all(void)
{
    if (!s_cli) return;
    const char *id = cfg_get()->cloud_dev[0] ? cfg_get()->cloud_dev : "";
    if (!id[0]) return;
    char tp[48];
    static int seq;
    snprintf(tp, sizeof(tp), "device/%s/request", id);
    char q[96];
    snprintf(q, sizeof(q), "{\"pushing\":{\"sequence_id\":\"%d\",\"command\":\"pushall\",\"version\":1,\"push_target\":1}}", seq++);
    esp_mqtt_client_publish(s_cli, tp, q, 0, 1, 0);
}

int64_t cloud_last_data(void) { return s_last_data; }

static void sub_dev(const char *id)
{
    if (!s_cli || !id || !id[0]) return;
    char tp[48];
    snprintf(tp, sizeof(tp), "device/%s/report", id);
    esp_mqtt_client_subscribe(s_cli, tp, 0);
    snprintf(tp, sizeof(tp), "device/%s/request", id);
    static int seq;
    char q[96];
    snprintf(q, sizeof(q), "{\"pushing\":{\"sequence_id\":\"%d\",\"command\":\"pushall\",\"version\":1,\"push_target\":1}}", seq++);
    int mid = esp_mqtt_client_publish(s_cli, tp, q, 0, 1, 0);
    ESP_LOGW(TAG, "云端 pushall -> %s（mid=%d）", tp, mid);
}

int cloud_dev_count(void) { return s_dcnt; }
const char *cloud_dev_id(int i)    { return (i >= 0 && i < s_dcnt) ? s_did[i] : ""; }
const char *cloud_dev_name(int i)  { return (i >= 0 && i < s_dcnt) ? s_dname[i] : ""; }
const char *cloud_dev_model(int i) { return (i >= 0 && i < s_dcnt) ? s_dmod[i] : ""; }
bool cloud_dev_pending(void) { return s_pending; }
void cloud_dev_skip(void) { s_pending = false; s_skip = true; }   /* 用户选择先不确认：本次不再自动弹页 */

int cloud_dev_current(void)
{
    const cfg_t *c = cfg_get();
    if (!c->cloud_dev[0]) return -1;
    for (int i = 0; i < s_dcnt; i++)
        if (!strcmp(s_did[i], c->cloud_dev)) return i;
    return -1;
}

bool cloud_dev_pick(int i)
{
    if (i < 0 || i >= s_dcnt) return false;
    if (!s_cli) return false;
    cfg_set_cloud_dev(s_did[i]);
    s_pending = false;
    bambu_set_model(s_dmod[i][0] ? s_dmod[i] : "通用");
    sub_dev(s_did[i]);
    ESP_LOGW(TAG, "选定设备 %s（%s）", s_dname[i], s_did[i]);
    return true;
}

void cloud_dev_clear(void)
{
    s_dcnt = 0; s_pending = true;
    memset(s_did, 0, sizeof(s_did)); memset(s_dname, 0, sizeof(s_dname)); memset(s_dmod, 0, sizeof(s_dmod));
    ESP_LOGW(TAG, "云设备列表已清空，等待重新确认");
}

void cloud_bind_refresh(void)
{
    if (!s_cli || !cfg_cloud_ready()) return;
    if (s_bind_busy) return;
    s_bind_busy = true;
    s_bind_err = false;
    if (xTaskCreate(bind_task, "cloudbind2", 7168, NULL, 3, NULL) != pdPASS) {
        s_bind_busy = false;
        s_bind_err = true;
    }
}

static void on_ev(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    esp_mqtt_event_handle_t e = (esp_mqtt_event_handle_t)data;
    switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED:
        s_online = true;
        bambu_set_online(true);
        snprintf(s_status, sizeof(s_status), "云 已连接");
        esp_mqtt_client_subscribe(s_cli, "device/+/report", 1);
        const char *cd = cfg_get()->cloud_dev;
        if (cd[0]) {                       /* bind 期间客户端会重启，重连后必须补订精确主题 */
            char tp[48];
            snprintf(tp, sizeof(tp), "device/%s/report", cd);
            esp_mqtt_client_subscribe(s_cli, tp, 1);
        }
        if (!s_bind_busy) { s_bind_busy = true; s_bind_err = false; xTaskCreate(bind_task, "cloudbind", 7168, NULL, 3, NULL); }
        ESP_LOGW(TAG, "云 MQTT 已连接，订阅 device/+/report");
        break;
    case MQTT_EVENT_SUBSCRIBED:
        ESP_LOGW(TAG, "云 MQTT 订阅成功 msg_id=%d", e->msg_id);
        break;
    case MQTT_EVENT_DISCONNECTED:
        s_online = false;
        bambu_set_online(false);
        snprintf(s_status, sizeof(s_status), "云 断线重连中");
        ESP_LOGW(TAG, "云 MQTT 断开");
        break;
    case MQTT_EVENT_DATA: {
        if (!e->topic || e->data_len <= 0) break;
        if (e->topic_len < 9) break;
        /* topic: device/<DEV>/report */
        const char *dev = e->topic + 7;
        const char *slash = strchr(dev, '/');
        int dl = slash ? (int)(slash - dev) : 0;
        if (dl <= 0 || dl > 20) break;
        char id[24];
        memcpy(id, dev, dl);
        id[dl] = 0;
        if (!cfg_get()->cloud_dev[0]) break;           /* 还没确认设备：先不取数 */
        if (strcmp(id, cfg_get()->cloud_dev)) break;   /* 只渲染当前这台 */
        s_last_data = (int64_t)(esp_timer_get_time() / 1000);
        bambu_ingest(e->data, e->data_len);
        if (e->data_len > 200) {          /* 只有整包才有意义，{} 心跳跳过 */
            printer_state_t st; bambu_state_get(&st);
            ESP_LOGW(TAG, "云端状态：%s %d%% 层%d/%d 喷嘴%.0f/%.0f 热床%.0f/%.0f 剩余%dmin",
                     st.gcode_state, st.mc_percent, st.layer, st.total_layer,
                     st.nozzle, st.nozzle_tgt, st.bed, st.bed_tgt, st.mc_remaining);
        }
        break;
    }
    default: break;
    }
}

static void bind_task(void *arg)
{
    int st = -1;
    for (int a = 0; a < 4; a++) {            /* 刚连上 MQTT 时 TLS 还在抢资源，HTTP 常 -1，重试几次 */
        if (a) vTaskDelay(pdMS_TO_TICKS(3000));
        st = http_once(API_BASE "/v1/iot-service/api/user/bind", NULL, cfg_get()->cloud_tok);
        ESP_LOGW(TAG, "bind 列表 HTTP %d（第 %d 次），%d 字节", st, a + 1, (int)strlen(s_resp));
        if (st > 0) break;
    }
    if (st != 200) {                     /* 堆不够开 TLS：停云腾出内存再试一次 */
        ESP_LOGW(TAG, "bind 失败，停云腾内存后重试");
        cloud_stop();
        vTaskDelay(pdMS_TO_TICKS(800));
        st = http_once(API_BASE "/v1/iot-service/api/user/bind", NULL, cfg_get()->cloud_tok);
        ESP_LOGW(TAG, "bind 列表（停机重试）HTTP %d", st);
        cloud_start();
    }
    s_bind_err = (st != 200);
    if (st == 200) {
        jnode *j = jparse(s_resp, strlen(s_resp));
        if (j) {
            const jnode *arr = jget(j, "devices");
            if (arr && arr->type == JARR) {
                int i = 0;
                for (const jnode *d = arr->child; d && i < CLOUD_DEV_MAX; d = d->next, i++) {
                    const char *id = jstr(d, "dev_id");
                    const char *nm = jstr(d, "name");
                    const char *pn = jstr(d, "dev_product_name");
                    snprintf(s_did[i], sizeof(s_did[i]), "%s", id ? id : "");
                    snprintf(s_dname[i], sizeof(s_dname[i]), "%s", nm ? nm : "");
                    snprintf(s_dmod[i], sizeof(s_dmod[i]), "%s", pn ? pn : "");
                    ESP_LOGW(TAG, "云端设备[%d] %s  %s  机型=%s", i, s_did[i], s_dname[i], s_dmod[i]);
                }
                s_dcnt = i;
                const cfg_t *c = cfg_get();
                if (!c->cloud_dev[0] && !s_skip && s_dcnt == 1) {   /* 只有一台：自动选中并订阅 */
                    cfg_set_cloud_dev(s_did[0]);
                    sub_dev(s_did[0]);
                    ESP_LOGW(TAG, "账号下只有 1 台，自动选中 %s", s_did[0]);
                } else if (!c->cloud_dev[0] && !s_skip) {  /* 多台：等用户在面板确认 */
                    s_pending = true;
                    ESP_LOGW(TAG, "共 %d 台，等你确认用哪台", s_dcnt);
                } else {
                    sub_dev(c->cloud_dev);
                    int cur = cloud_dev_current();
                    if (cur >= 0 && s_dmod[cur][0]) bambu_set_model(s_dmod[cur]);
                }
            } else {
                ESP_LOGW(TAG, "bind 响应片段：%.120s", s_resp);
            }
            jfree(j);
        }
    }
    s_bind_busy = false;
    vTaskDelete(NULL);
}

bool cloud_bind_failed(void) { return s_bind_err; }
bool cloud_bind_working(void) { return s_bind_busy; }

void cloud_start(void)
{
    if (s_cli) return;
    const cfg_t *c = cfg_get();
    if (!c->cloud_uid[0] || !c->cloud_tok[0]) {
        snprintf(s_status, sizeof(s_status), "云 未登录");
        return;
    }
    snprintf(s_uname, sizeof(s_uname), "u_%s", c->cloud_uid);

    static char cid[32];
    uint8_t mac[6] = { 0 };
    esp_wifi_get_mac(WIFI_IF_STA, mac);
    snprintf(cid, sizeof(cid), "p2s-panel-%02x%02x%02x", mac[3], mac[4], mac[5]);

    esp_mqtt_client_config_t mc = { 0 };
    mc.broker.address.uri = MQTT_URI;
    mc.credentials.username = s_uname;
    mc.credentials.authentication.password = c->cloud_tok;
    mc.credentials.client_id = cid;
    mc.session.keepalive = 60;
    mc.session.protocol_ver = MQTT_PROTOCOL_V_3_1_1;
    mc.network.timeout_ms = 20000;
    mc.network.reconnect_timeout_ms = 5000;
    mc.buffer.size = 24576;      /* report 整包约 15KB */
    mc.buffer.out_size = 1024;
    mc.broker.verification.skip_cert_common_name_check = true;

    s_cli = esp_mqtt_client_init(&mc);
    esp_mqtt_client_register_event(s_cli, ESP_EVENT_ANY_ID, on_ev, NULL);
    esp_mqtt_client_start(s_cli);
    snprintf(s_status, sizeof(s_status), "云 连接中…");
    ESP_LOGW(TAG, "云 MQTT 启动：%s（只读）", MQTT_URI);
}

void cloud_stop(void)
{
    if (!s_cli) return;
    esp_mqtt_client_stop(s_cli);
    esp_mqtt_client_destroy(s_cli);
    s_cli = NULL;
    s_online = false;
    snprintf(s_status, sizeof(s_status), "云 已停止");
}
