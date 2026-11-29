/* 添加打印机：手机只填「访问码」，IP 由设备扫描得到，序列号由设备自己读出来 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "esp_log.h"
#include "esp_http_server.h"
#include "cfg.h"
#include "wiz_http.h"

static const char *TAG = "wiz";
static httpd_handle_t s_srv;
static bool s_saved;
static char s_host[20];       /* 扫描选中的 IP，表单预填 */
static char s_pend_host[20];  /* 手机提交的结果 */
static char s_pend_code[12];

static void urldecode(char *s)
{
    char *o = s;
    for (char *i = s; *i; i++) {
        if (*i == '+') { *o++ = ' '; }
        else if (*i == '%' && i[1] && i[2]) {
            char h[3] = { i[1], i[2], 0 };
            *o++ = (char)strtol(h, NULL, 16);
            i += 2;
        } else *o++ = *i;
    }
    *o = 0;
}

static bool field(const char *body, const char *key, char *out, size_t cap)
{
    char pat[24];
    snprintf(pat, sizeof(pat), "%s=", key);
    const char *p = strstr(body, pat);
    if (!p) return false;
    p += strlen(pat);
    const char *e = strchr(p, '&');
    size_t n = e ? (size_t)(e - p) : strlen(p);
    if (n >= cap) n = cap - 1;
    memcpy(out, p, n);
    out[n] = 0;
    urldecode(out);
    return out[0] != 0;
}

static esp_err_t h_root(httpd_req_t *r)
{
    char buf[2600];
    snprintf(buf, sizeof(buf),
        "<!doctype html><html><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>添加打印机</title></head>"
        "<body style=\"font-family:-apple-system,sans-serif;background:#0b0e0f;color:#f2f5f4;padding:18px\">"
        "<h2 style=\"color:#3ddc84;margin:0 0 6px\">喵喵拓竹伴侣</b></h2>"
        "<p style=\"color:#8c9a9e;margin:0 0 14px\">IP 已自动找到，只需填访问码</p>"
        "<form method=\"post\" action=\"/save\">"
        "<p>打印机 IP<br><input name=\"host\" value=\"%s\" style=\"width:100%%;padding:10px;font-size:16px;"
        "background:#131a1c;border:1px solid #243033;color:#f2f5f4;border-radius:8px\"></p>"
        "<p>访问码（8 位，打印机屏幕 → 设置 → 局域网模式）<br>"
        "<input name=\"code\" value=\"\" autofocus style=\"width:100%%;padding:10px;font-size:16px;"
        "background:#131a1c;border:1px solid #243033;color:#f2f5f4;border-radius:8px\"></p>"
        "<p style=\"color:#8c9a9e;font-size:13px\">序列号由设备自动读取，不用填。"
        "手机需与打印机在同一 WiFi（2.4G 与 5G 之间常被路由器隔离）。</p>"
        "<button type=\"submit\" style=\"width:100%%;padding:14px;font-size:18px;background:#3ddc84;"
        "color:#08110c;border:0;border-radius:8px\">提交</button>"
        "</form></body></html>", s_host[0] ? s_host : "");
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    httpd_resp_send(r, buf, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t h_save(httpd_req_t *r)
{
    char body[512] = { 0 };
    int len = httpd_req_recv(r, body, sizeof(body) - 1);
    if (len <= 0) return ESP_FAIL;
    char host[20] = { 0 }, code[12] = { 0 };
    field(body, "host", host, sizeof(host));
    field(body, "code", code, sizeof(code));
    if (!host[0]) snprintf(host, sizeof(host), "%s", s_host);

    bool ok = host[0] && strlen(code) >= 6;
    if (ok) {
        snprintf(s_pend_host, sizeof(s_pend_host), "%s", host);
        snprintf(s_pend_code, sizeof(s_pend_code), "%s", code);
        s_saved = true;
    }
    ESP_LOGW(TAG, "手机提交 %s / 码长度 %d -> %s", host, (int)strlen(code), ok ? "已接收" : "无效");
    char buf[640];
    snprintf(buf, sizeof(buf),
        "<!doctype html><html><head><meta charset=\"utf-8\"></head>"
        "<body style=\"font-family:-apple-system,sans-serif;background:#0b0e0f;color:#f2f5f4;padding:24px\">"
        "<h2 style=\"color:%s\">%s</h2><p style=\"color:#8c9a9e\">%s</p></body></html>",
        ok ? "#3ddc84" : "#e5533d", ok ? "已收到" : "访问码太短",
        ok ? "设备正在读取序列号，看屏幕下一步" : "访问码是 8 位字符，请重新打开页面填写");
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    httpd_resp_send(r, buf, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

void wiz_http_set_host(const char *h)
{
    snprintf(s_host, sizeof(s_host), "%s", h ? h : "");
}

bool wiz_http_start(void)
{
    if (s_srv) return true;
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.max_uri_handlers = 4;
    if (httpd_start(&s_srv, &cfg) != ESP_OK) {
        ESP_LOGE(TAG, "httpd 启动失败");
        s_srv = NULL;
        return false;
    }
    httpd_uri_t u1 = { .uri = "/", .method = HTTP_GET, .handler = h_root };
    httpd_uri_t u2 = { .uri = "/save", .method = HTTP_POST, .handler = h_save };
    httpd_register_uri_handler(s_srv, &u1);
    httpd_register_uri_handler(s_srv, &u2);
    ESP_LOGI(TAG, "录入页已开启 :80");
    return true;
}

void wiz_http_stop(void)
{
    if (!s_srv) return;
    httpd_stop(s_srv);
    s_srv = NULL;
}

bool wiz_http_has_saved(void) { return s_saved; }

/* 取用一次提交结果：只清“已保存”标志，保留 host/code 供第 3 步保存
   避免主循环每帧重复触发探测任务（曾因此堆耗尽崩溃） */
bool wiz_http_take(void)
{
    bool r = s_saved;
    s_saved = false;
    return r;
}

bool wiz_http_get(char *host, size_t hn, char *code, size_t cn)
{
    if (!s_pend_host[0]) return false;   /* 看内容而不是标志：第 3 步保存时标志已被取用 */
    snprintf(host, hn, "%s", s_pend_host);
    snprintf(code, cn, "%s", s_pend_code);
    return true;
}

void wiz_http_clear(void) { s_saved = false; s_pend_host[0] = 0; s_pend_code[0] = 0; }
