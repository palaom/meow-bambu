/* 手机协助配网（SoftAP + HTTP）
 * 手机连设备热点 → 浏览器打开 http://192.168.4.1 → 选网络、填密码 → 设备切 STA 连接 → 成功后自动重启
 * 只写 WiFi（ssid/pass），打印机参数仍从 NVS / secrets.h 取
 */
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "esp_mac.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_http_server.h"
#include "lwip/sockets.h"
#include "lwip/inet.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "cfg.h"
#include "wifi_setup.h"

static const char *TAG = "wsetup";

static char s_ap_ssid[24] = "MeowBambu";
static char s_status[48] = "配网中";
static volatile bool s_submitted;
static volatile bool s_connected;   /* 已拿到 IP：不重启，交给主循环接着走 */
static char s_ssid[33], s_pass[65];
static EventGroupHandle_t s_eg;
#define BIT_GOT_IP BIT0

static httpd_handle_t s_http;
static esp_netif_t *s_ap_netif;
static bool s_dns_on;

/* 扫描：不在 httpd 任务里阻塞，交给独立任务 + 事件位 */
static SemaphoreHandle_t s_scan_req, s_scan_done;
static volatile int s_scan_state;          /* 0 空闲 / 1 扫描中 / 2 已就绪 */
static char s_scan_json[1600] = "[]";

static void dns_start(void);

bool wifi_setup_needed(void) { return cfg_get()->ssid[0] == 0; }

/* 已连上 WiFi 时，向导第 2 步额外开一个开放热点：
   手机连热点即可打开设备页面，绕开 2.4G/5G 之间的路由器隔离 */
bool wifi_ap_raise(void)
{
    uint8_t mac[6] = { 0 };
    esp_wifi_get_mac(WIFI_IF_STA, mac);
    snprintf(s_ap_ssid, sizeof(s_ap_ssid), "MeowBambu-%02X%02X", mac[4], mac[5]);

    wifi_mode_t m = WIFI_MODE_NULL;
    esp_wifi_get_mode(&m);
    if (m != WIFI_MODE_APSTA && esp_wifi_set_mode(WIFI_MODE_APSTA) != ESP_OK) {
        ESP_LOGW(TAG, "切 APSTA 失败");
        return false;
    }
    /* AP 网口在 wifi_setup_start() 已建好，这里只能复用：重复创建会 assert 重启 */
    if (!s_ap_netif) s_ap_netif = esp_netif_create_default_wifi_ap();
    esp_netif_t *apn = s_ap_netif;

    uint8_t ch = 1;
    wifi_second_chan_t sc = WIFI_SECOND_CHAN_NONE;
    if (esp_wifi_get_channel(&ch, &sc) != ESP_OK) ch = 1;
    wifi_config_t ap = { 0 };
    strncpy((char *)ap.ap.ssid, s_ap_ssid, sizeof(ap.ap.ssid) - 1);
    ap.ap.ssid_len = strlen(s_ap_ssid);
    ap.ap.channel = ch;                  /* 与 STA 同信道，手机贴相近一点更稳 */
    ap.ap.max_connection = 2;
    ap.ap.authmode = WIFI_AUTH_OPEN;
    if (esp_wifi_set_config(WIFI_IF_AP, &ap) != ESP_OK) return false;
    if (apn) esp_netif_dhcps_start(apn);
    dns_start();
    ESP_LOGW(TAG, "向导热点 %s（信道 %d）http://192.168.4.1", s_ap_ssid, ch);
    return true;
}
const char *wifi_setup_ap_ssid(void) { return s_ap_ssid; }
void wifi_ap_lower(void)
{
    wifi_mode_t m = WIFI_MODE_NULL;
    esp_wifi_get_mode(&m);
    if (m == WIFI_MODE_APSTA || m == WIFI_MODE_AP) {
        esp_wifi_set_mode(WIFI_MODE_STA);
        ESP_LOGW(TAG, "热点已关闭，手机应自动回自家 WiFi");
    }
}

bool wifi_setup_connected(void) { return s_connected; }
void wifi_setup_stop(void) { if (s_http) { httpd_stop(s_http); s_http = NULL; } }   /* 关配网页，AP 保留 */
const char *wifi_setup_status(void) { return (const char *)s_status; }

/* ---------------- Captive portal ----------------
 * 手机连上热点后，系统会先探 captive.apple.com / connectivitycheck.gstatic.com。
 * 这里跑一个最小 DNS：任何域名都回 192.168.4.1；HTTP 未知路径统一 302 回配网页。
 * 效果：连上热点后浏览器自动弹出配网页，不用手动输 IP。 */
static void dns_task(void *arg)
{
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) { ESP_LOGW(TAG, "dns socket fail"); vTaskDelete(NULL); return; }
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET;
    a.sin_port = htons(53);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) < 0) {
        ESP_LOGW(TAG, "dns bind fail");
        close(fd);
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGW(TAG, "captive DNS on :53");
    uint8_t q[512], r[512];
    while (1) {
        struct sockaddr_in from;
        socklen_t fl = sizeof(from);
        int n = recvfrom(fd, q, sizeof(q), 0, (struct sockaddr *)&from, &fl);
        if (n < 12 || (q[2] & 0x80)) continue;          /* 只处理查询 */
        int qe = 12;
        while (qe < n && q[qe]) qe++;
        qe += 5;                                        /* 0 结尾 + qtype(2) + qclass(2) */
        if (qe > n) continue;
        int L = 0;
        memcpy(r, q, 12);
        r[2] = 0x81; r[3] = 0x80;                       /* 标准响应，RD+RA */
        r[4] = 0; r[5] = 1;                             /* QDCOUNT=1 */
        r[6] = 0; r[7] = 1;                             /* ANCOUNT=1 */
        r[8] = r[9] = r[10] = r[11] = 0;
        L = 12;
        memcpy(r + L, q + 12, qe - 12); L = qe;
        r[L++] = 0xC0; r[L++] = 0x0C;                   /* 指针指向原问题名 */
        r[L++] = 0; r[L++] = 1;                         /* A */
        r[L++] = 0; r[L++] = 1;                         /* IN */
        r[L++] = 0; r[L++] = 0; r[L++] = 0; r[L++] = 60;
        r[L++] = 0; r[L++] = 4;
        r[L++] = 192; r[L++] = 168; r[L++] = 4; r[L++] = 1;
        sendto(fd, r, L, 0, (struct sockaddr *)&from, fl);
    }
}

static void dns_start(void)
{
    if (s_dns_on) return;
    s_dns_on = true;
    xTaskCreate(dns_task, "dns53", 3072, NULL, 3, NULL);
}

static esp_err_t h_404(httpd_req_t *r, httpd_err_code_t e)
{
    (void)e;
    httpd_resp_set_status(r, "302 Found");
    httpd_resp_set_hdr(r, "Location", "http://192.168.4.1/");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    return httpd_resp_send(r, NULL, 0);
}

/* ---------------- 页面 ---------------- */
static const char PAGE[] =
"<!doctype html><html><head><meta charset=utf-8>"
"<meta name=viewport content='width=device-width,initial-scale=1'>"
"<title>喵喵拓竹伴侣 · 配网</title><style>"
"body{background:#0b0e0f;color:#f2f5f4;font-family:-apple-system,sans-serif;margin:0;padding:18px}"
"h2{font-size:20px;margin:0 0 4px}p{color:#8c9a9e;font-size:13px;margin:6px 0 18px}"
"label{font-size:13px;color:#8c9a9e;display:block;margin:14px 0 6px}"
"input{width:100%;box-sizing:border-box;background:#131a1c;border:1px solid #243033;color:#f2f5f4;"
"font-size:16px;padding:12px;border-radius:8px}"
"button{width:100%;margin-top:20px;background:#3ddc84;border:0;color:#08120c;font-size:17px;"
"font-weight:600;padding:14px;border-radius:8px}"
".list div{background:#131a1c;border:1px solid #243033;border-radius:8px;padding:12px;margin:8px 0;"
"font-size:15px}"
".muted{color:#4fd1c5}</style></head><body>"
"<h2>连接 WiFi</h2><p>给「喵喵拓竹伴侣」配 2.4G 网络（打印机也必须在这个网上）</p>"
"<form method=POST action=/save>"
"<label>WiFi 名称 (SSID)</label><input name=ssid id=ssid maxlength=32 required>"
"<label>密码</label><input name=pass id=pass type=password maxlength=64>"
"<button type=submit>保存并连接</button></form>"
"<label style='margin-top:26px'>可用网络（点一下自动填入上面的 SSID）</label>"
"<div class=list id=list>正在自动扫描附近 WiFi…</div>"
"<button style='background:#243033;color:#4fd1c5' onclick='scan()'>重新扫描</button>"
"<script>async function scan(){const L=document.getElementById('list');L.innerHTML='扫描中…';"
"try{const c=new AbortController();const tm=setTimeout(()=>c.abort(),12000);"
"const r=await fetch('/scan?t='+Date.now(),{signal:c.signal,cache:'no-store'});clearTimeout(tm);"
"if(!r.ok)throw 0;const j=await r.json();if(!Array.isArray(j)||!j.length){L.innerHTML='没扫到，手动输入名称即可';return;}"
"L.innerHTML='';for(const a of j){const d=document.createElement('div');d.textContent=a.s+' ';"
"const sp=document.createElement('span');sp.className='muted';sp.textContent=a.r+'dBm';d.appendChild(sp);"
"d.onclick=()=>{document.getElementById('ssid').value=a.s;};L.appendChild(d);}"
"}catch(e){L.innerHTML='扫描失败或超时，手动输入名称即可';}}"
"window.addEventListener('load',scan);</script>"
"</body></html>";

/* url-decode：把 %XX 与 + 还原 */
static void urldecode(char *s)
{
    char *o = s;
    for (; *s; s++) {
        if (*s == '+') *o++ = ' ';
        else if (*s == '%' && s[1] && s[2]) {
            int hi = s[1], lo = s[2];
            hi = (hi >= '0' && hi <= '9') ? hi - '0' : (hi | 0x20) - 'a' + 10;
            lo = (lo >= '0' && lo <= '9') ? lo - '0' : (lo | 0x20) - 'a' + 10;
            if (hi >= 0 && hi < 16 && lo >= 0 && lo < 16) { *o++ = (char)((hi << 4) | lo); s += 2; }
            else *o++ = *s;
        } else *o++ = *s;
    }
    *o = 0;
}

static esp_err_t h_root(httpd_req_t *r)
{
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    return httpd_resp_send(r, PAGE, sizeof(PAGE) - 1);
}

/* 扫描执行任务：非阻塞启动 + 等 SCAN_DONE 事件位，超时 8s 兜底 */
static void scan_task(void *arg)
{
    wifi_scan_config_t sc = { 0 };
    while (1) {
        xSemaphoreTake(s_scan_req, portMAX_DELAY);
        xSemaphoreTake(s_scan_done, 0);                 /* 清掉残留 */
        esp_err_t e = esp_wifi_scan_start(&sc, false);
        ESP_LOGI(TAG, "scan start=%d", e);
        if (e == ESP_OK) {
            if (xSemaphoreTake(s_scan_done, pdMS_TO_TICKS(8000)) != pdTRUE)
                ESP_LOGW(TAG, "scan done timeout");
        }
        uint16_t n = 0;
        esp_wifi_scan_get_ap_num(&n);
        ESP_LOGI(TAG, "scan ap_num=%u", n);
        if (n > 16) n = 16;
        wifi_ap_record_t *rec = calloc(n ? n : 1, sizeof(*rec));
        int off = 0;
        s_scan_json[off++] = '[';
        if (rec && n) {
            esp_wifi_scan_get_ap_records(&n, rec);
            for (int i = 0; i < n && off < (int)sizeof(s_scan_json) - 100; i++) {
                char nm[40]; int so = 0;
                nm[so++] = '"';
                for (unsigned char *c = rec[i].ssid; *c && so < 34; c++)
                    nm[so++] = (*c == '"' || *c == '\\') ? '_' : (char)*c;
                nm[so++] = '"';
                nm[so] = 0;                                  /* 必须补结束符 */
                off += snprintf(s_scan_json + off, sizeof(s_scan_json) - off,
                                "%s{\"s\":%s,\"r\":%d}", i ? "," : "", nm, rec[i].rssi);
            }
        }
        if (rec) free(rec);
        s_scan_json[off++] = ']';
        s_scan_json[off] = 0;
        s_scan_state = 2;
    }
}

static esp_err_t h_scan(httpd_req_t *r)
{
    if (s_scan_state == 2) s_scan_state = 0;            /* 上一轮结果已发过 */
    if (s_scan_state == 0) { s_scan_state = 1; xSemaphoreGive(s_scan_req); }
    for (int i = 0; i < 90 && s_scan_state != 2; i++) vTaskDelay(pdMS_TO_TICKS(100));
    httpd_resp_set_type(r, "application/json");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    esp_err_t e = httpd_resp_send(r, s_scan_json, strlen(s_scan_json));
    s_scan_state = 0;
    return e;
}

static esp_err_t h_save(httpd_req_t *r)
{
    char body[200] = {0};
    int len = r->content_len < 199 ? r->content_len : 199;
    if (httpd_req_recv(r, body, len) <= 0) {
        httpd_resp_set_status(r, "400");
        return httpd_resp_sendstr(r, "bad");
    }
    body[len] = 0;
    char *sp = strstr(body, "ssid="), *pp = strstr(body, "pass=");
    if (sp) {
        sp += 5;
        char *amp = strchr(sp, '&'); if (amp) *amp = 0;
        urldecode(sp);
        strncpy(s_ssid, sp, sizeof(s_ssid) - 1);
    }
    if (pp) {
        pp += 5;
        char *amp = strchr(pp, '&'); if (amp) *amp = 0;
        urldecode(pp);
        strncpy(s_pass, pp, sizeof(s_pass) - 1);
    }
    if (!s_ssid[0]) {
        httpd_resp_set_status(r, "400");
        return httpd_resp_sendstr(r, "no ssid");
    }
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    if (cfg_cloud_ready()) {
        httpd_resp_sendstr(r, "<!doctype html><html><head><meta charset=utf-8>"
                               "<meta name=viewport content='width=device-width,initial-scale=1'>"
                               "<title>已保存</title></head>"
                               "<body style='background:#0b0e0f;color:#3ddc84;font-family:-apple-system,sans-serif;"
                               "padding:40px;font-size:18px'>已保存，正在连接…<br>"
                               "<span style='color:#8c9a9e;font-size:14px'>成功后设备会自动重启，"
                               "屏上会亮回首页</span></body></html>");
    } else {
        /* 首次配网 / 云未登录：页面自动轮询云登录服务，一就绪立刻跳转，不用手动点 */
        httpd_resp_sendstr(r, "<!doctype html><html><head><meta charset=utf-8>"
                               "<meta name=viewport content='width=device-width,initial-scale=1'>"
                               "<title>已保存</title></head>"
                               "<body style='background:#0b0e0f;color:#3ddc84;font-family:-apple-system,sans-serif;"
                               "padding:36px;font-size:18px'>WiFi 已保存，正在连接…"
                               "<p style='color:#8c9a9e;font-size:14px;line-height:1.7;margin-top:10px'>"
                               "连接成功后会自动打开拓竹云登录页，请保持连着 MeowBambu 热点，不要关这一页。</p>"
                               "<p style='color:#8c9a9e;font-size:13px;margin-top:22px'>若 20 秒仍未跳转，"
                               "<a href='http://192.168.4.1/' style='color:#3ddc84'>点这里重试</a></p>"
                               "<script>function waitCloud(){fetch('/c?t='+Date.now(),{cache:'no-store'})"
                               ".then(function(r){if(r.headers.get('X-Cloud')==='1'){location.replace('http://192.168.4.1/');}"
                               "else{setTimeout(waitCloud,800);}}).catch(function(){setTimeout(waitCloud,800);});}"
                               "setTimeout(waitCloud,2500);</script>"
                               "</body></html>");
    }
    s_submitted = true;
    return ESP_OK;
}

/* ---------------- STA 连接 ---------------- */
static void on_scan_done(void *a, esp_event_base_t b, int32_t id, void *d)
{
    if (b == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) xSemaphoreGive(s_scan_done);
}

static void on_ip(void *a, esp_event_base_t b, int32_t id, void *d)
{
    if (b == IP_EVENT && id == IP_EVENT_STA_GOT_IP) xEventGroupSetBits(s_eg, BIT_GOT_IP);
}

static void connect_task(void *arg)
{
    for (;;) {
        while (!s_submitted) vTaskDelay(pdMS_TO_TICKS(200));   /* 等手机表单提交 */
        s_submitted = false;
        snprintf((char *)s_status, sizeof(s_status), "已保存，正在连接…");
        ESP_LOGI(TAG, "收到配网：ssid=%s", s_ssid);
        vTaskDelay(pdMS_TO_TICKS(1200));   /* 先让 HTTP 响应发完 */
        xEventGroupClearBits(s_eg, BIT_GOT_IP);

        /* 关键：保持 APSTA，只把 STA 切到新网络，热点不断 → 手机不用切网 */
        wifi_config_t wc = { 0 };
        strncpy((char *)wc.sta.ssid, s_ssid, sizeof(wc.sta.ssid) - 1);
        strncpy((char *)wc.sta.password, s_pass, sizeof(wc.sta.password) - 1);
        wc.sta.threshold.authmode = WIFI_AUTH_WPA_WPA2_PSK;
        esp_wifi_disconnect();
        esp_wifi_set_config(WIFI_IF_STA, &wc);
        esp_wifi_connect();

        if (xEventGroupWaitBits(s_eg, BIT_GOT_IP, true, true, pdMS_TO_TICKS(25000)) & BIT_GOT_IP) {
            cfg_save_wifi(s_ssid, s_pass);
            snprintf((char *)s_status, sizeof(s_status), "连接成功，进入下一步");
            ESP_LOGI(TAG, "已连上 %s，不重启，AP 保持", s_ssid);
            s_connected = true;
            vTaskDelete(NULL);
        }
        snprintf((char *)s_status, sizeof(s_status), "连接失败：确认 2.4G 与密码");
        ESP_LOGW(TAG, "connect %s failed", s_ssid);
    }
}

/* 运行中直接进配网：WiFi 已经 init 过，绝不能再 esp_wifi_init()（会 ESP_ERROR_CHECK panic），
 * 只补 AP 配置 + DHCP + HTTP 页面，STA 与云端连接都不动。 */
bool wifi_setup_start_live(void)
{
    uint8_t mac[6] = {0};
    esp_wifi_get_mac(WIFI_IF_STA, mac);
    if (!mac[0] && !mac[1]) esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(s_ap_ssid, sizeof(s_ap_ssid), "MeowBambu-%02X%02X", mac[4], mac[5]);

    if (!s_eg) s_eg = xEventGroupCreate();
    if (!s_scan_req)  s_scan_req  = xSemaphoreCreateBinary();
    if (!s_scan_done) s_scan_done = xSemaphoreCreateBinary();
    static bool s_ev_reg, s_tasks;
    if (!s_ev_reg) {
        s_ev_reg = true;
        esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip, NULL, NULL);
        esp_event_handler_instance_register(WIFI_EVENT, WIFI_EVENT_SCAN_DONE, on_scan_done, NULL, NULL);
    }
    if (!s_tasks) {
        s_tasks = true;
        xTaskCreate(scan_task, "wscan", 4096, NULL, 4, NULL);
        xTaskCreate(connect_task, "wconn", 4096, NULL, 5, NULL);
    }

    if (!s_ap_netif) s_ap_netif = esp_netif_create_default_wifi_ap();
    wifi_config_t ap = { 0 };
    strncpy((char *)ap.ap.ssid, s_ap_ssid, sizeof(ap.ap.ssid) - 1);
    ap.ap.ssid_len = strlen(s_ap_ssid);
    uint8_t ch = 1; wifi_second_chan_t sc = WIFI_SECOND_CHAN_NONE;
    esp_wifi_get_channel(&ch, &sc);
    ap.ap.channel = ch;            /* 跟 STA 同信道，手机连上后不会被信道切换踢掉 */
    ap.ap.max_connection = 2;
    ap.ap.authmode = WIFI_AUTH_OPEN;
    if (esp_wifi_set_mode(WIFI_MODE_APSTA) != ESP_OK) return false;
    if (esp_wifi_set_config(WIFI_IF_AP, &ap) != ESP_OK) return false;
    esp_wifi_start();
    if (s_ap_netif) esp_netif_dhcps_start(s_ap_netif);

    s_submitted = false;
    s_connected = false;
    snprintf((char *)s_status, sizeof(s_status), "等待手机连热点配网");

    if (!s_http) {
        httpd_config_t hc = HTTPD_DEFAULT_CONFIG();
        hc.max_uri_handlers = 8;
        hc.lru_purge_enable = true;
        if (httpd_start(&s_http, &hc) == ESP_OK) {
            httpd_uri_t u_root = { .uri = "/", .method = HTTP_GET, .handler = h_root };
            httpd_uri_t u_scan = { .uri = "/scan", .method = HTTP_GET, .handler = h_scan };
            httpd_uri_t u_save = { .uri = "/save", .method = HTTP_POST, .handler = h_save };
            httpd_register_uri_handler(s_http, &u_root);
            httpd_register_uri_handler(s_http, &u_scan);
            httpd_register_uri_handler(s_http, &u_save);
            httpd_register_err_handler(s_http, HTTPD_404_NOT_FOUND, h_404);
            dns_start();
        }
    }
    ESP_LOGW(TAG, "运行中进配网：热点 %s 信道 %d（不重启）", s_ap_ssid, ch);
    return true;
}

void wifi_setup_start(void)
{
    uint8_t mac[6] = {0};
    esp_wifi_get_mac(WIFI_IF_STA, mac);           /* 未 init 时可能全 0，用 efuse 兜底 */
    if (!mac[0] && !mac[1]) esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(s_ap_ssid, sizeof(s_ap_ssid), "MeowBambu-%02X%02X", mac[4], mac[5]);
    s_eg = xEventGroupCreate();

    esp_netif_init();
    esp_event_loop_create_default();
    s_ap_netif = esp_netif_create_default_wifi_ap();
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&ic));
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip, NULL, NULL);
    esp_event_handler_instance_register(WIFI_EVENT, WIFI_EVENT_SCAN_DONE, on_scan_done, NULL, NULL);
    s_scan_req  = xSemaphoreCreateBinary();
    s_scan_done = xSemaphoreCreateBinary();
    xTaskCreate(scan_task, "wscan", 4096, NULL, 4, NULL);

    wifi_config_t ap = { 0 };
    strncpy((char *)ap.ap.ssid, s_ap_ssid, sizeof(ap.ap.ssid) - 1);
    ap.ap.ssid_len = strlen(s_ap_ssid);
    ap.ap.channel = 1;
    ap.ap.max_connection = 2;
    ap.ap.authmode = WIFI_AUTH_OPEN;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_LOGI(TAG, "SoftAP %s  http://192.168.4.1", s_ap_ssid);

    httpd_config_t hc = HTTPD_DEFAULT_CONFIG();
    hc.max_uri_handlers = 8;
    hc.lru_purge_enable = true;
    if (httpd_start(&s_http, &hc) == ESP_OK) {
        httpd_uri_t u_root = { .uri = "/", .method = HTTP_GET, .handler = h_root };
        httpd_uri_t u_scan = { .uri = "/scan", .method = HTTP_GET, .handler = h_scan };
        httpd_uri_t u_save = { .uri = "/save", .method = HTTP_POST, .handler = h_save };
        httpd_register_uri_handler(s_http, &u_root);
        httpd_register_uri_handler(s_http, &u_scan);
        httpd_register_uri_handler(s_http, &u_save);
        httpd_register_err_handler(s_http, HTTPD_404_NOT_FOUND, h_404);
        dns_start();
    } else {
        ESP_LOGE(TAG, "httpd start failed");
    }

    xTaskCreate(connect_task, "wconn", 4096, NULL, 5, NULL);
}
