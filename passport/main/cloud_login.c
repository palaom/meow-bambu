/* 手机协助登录：把“输入账号密码”这一步放到手机上，设备只收结果。
 * 端口 80，与配网页 / 向导填码页互斥（同一时间只开一个）。 */
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_http_client.h"
#include "esp_http_server.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "cfg.h"
#include "cloud.h"
#include "cloud_login.h"
#include "bambu.h"
#include "wifi_setup.h"
#include "esp_netif.h"

static const char *TAG = "clogin";
static httpd_handle_t s_srv;
static EventGroupHandle_t s_eg;
#define BIT_DONE BIT0

static char s_acc[80], s_pw[80], s_code[16], s_msg[140];
static volatile bool s_busy;
static int s_res;

bool cloud_login_busy(void) { return s_busy; }

/* 从 application/x-www-form-urlencoded 里取一个字段（就地解码） */
static void field(char *body, const char *key, char *out, size_t n)
{
    out[0] = 0;
    char *p = strstr(body, key);
    if (!p) return;
    p += strlen(key);
    if (*p == '=') p++;
    char *end = strchr(p, '&');
    size_t len = end ? (size_t)(end - p) : strlen(p);
    if (len >= n) len = n - 1;
    size_t o = 0;
    for (size_t i = 0; i < len && o + 1 < n; i++) {
        if (p[i] == '+') { out[o++] = ' '; continue; }
        if (p[i] == '%' && i + 2 < len) {
            char h[3] = { p[i + 1], p[i + 2], 0 };
            out[o++] = (char)strtol(h, NULL, 16);
            i += 2;
            continue;
        }
        out[o++] = p[i];
    }
    out[o] = 0;
}

/* 登录成功页发完后：稍等 → 关热点 + 关登录网页（释放堆和信道）→ 再起云 MQTT。
 * 顺序很关键：热点和 HTTP 服务占着堆/射频时立刻起 TLS，很容易连不上、页面显示离线。 */
static bool sta_has_ip(void)
{
    esp_netif_t *n = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t ip = { 0 };
    if (!n || esp_netif_get_ip_info(n, &ip) != ESP_OK) return false;
    return ip.ip.addr != 0;
}

static void after_login_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(8000));
    cloud_login_stop();
    wifi_ap_lower();
    /* 关热点会切 WiFi 模式，STA 要重新拿 IP；没 IP 就起 MQTT 必失败 */
    for (int i = 0; i < 25 && !sta_has_ip(); i++) vTaskDelay(pdMS_TO_TICKS(500));
    vTaskDelay(pdMS_TO_TICKS(2000));
    ESP_LOGW(TAG, "登录后收尾：热点/网页已关，STA IP=%s 起云 heap=%dK",
             bambu_ip() ? bambu_ip() : "无", (int)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
    cloud_start();
    vTaskDelete(NULL);
}

static void login_task(void *arg)
{
    char old_uid[24]; snprintf(old_uid, sizeof(old_uid), "%s", cfg_get()->cloud_uid);
    s_res = cloud_login(s_acc, s_pw, s_code, s_msg, sizeof(s_msg));
    if (s_res == CLOUD_LOGIN_OK) {
        if (strcmp(old_uid, cfg_get()->cloud_uid)) {   /* 换了账号：旧设备列表作废，强制重新确认 */
            cfg_erase_cloud_dev();
            cloud_dev_clear();
            ESP_LOGW(TAG, "切换云账号 %s -> %s", old_uid, cfg_get()->cloud_uid);
        }
        cloud_stop();          /* 先停旧连接；新连接等热点/网页都关掉再起，省堆也省抢信道 */
    }
    s_busy = false;
    xEventGroupSetBits(s_eg, BIT_DONE);
    vTaskDelete(NULL);
}

/* 一页搞定：手机号 + 验证码两个框；发码在拓竹 App/官网完成（设备端发码被人机验证拦） */
static void form_page(httpd_req_t *r, const char *tip_color, const char *tip)
{
    static char buf[3200];
    snprintf(buf, sizeof(buf),
        "<!doctype html><html><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>拓竹账号</title></head>"
        "<body style=\"font-family:-apple-system,sans-serif;background:#0b0e0f;color:#f2f5f4;padding:18px\">"
        "<h2 style=\"color:#3ddc84;margin:0 0 6px\">拓竹云 · 只读监控</h2>"
        "<p style=\"color:%s;font-size:14px;margin:0 0 14px;line-height:1.5\">%s</p>"
        "<form method=\"post\" action=\"/login\">"
        "<p style=\"font-size:15px;margin:0 0 10px\">账号（手机号/邮箱）<br>"
        "<input name=\"account\" autocomplete=\"username\" value=\"%s\" "
        "style=\"width:100%%;padding:11px;font-size:16px;background:#131a1c;border:1px solid #243033;color:#f2f5f4;border-radius:8px\"></p>"
        "<p style=\"font-size:15px;margin:0 0 10px\">验证码（收到后再填）<br>"
        "<input name=\"code\" inputmode=\"numeric\" maxlength=\"8\" value=\"%s\" "
        "style=\"width:100%%;padding:11px;font-size:16px;letter-spacing:2px;background:#131a1c;border:1px solid #243033;"
        "color:#f2f5f4;border-radius:8px\"></p>"
        "<button type=\"submit\" formaction=\"/code\" formnovalidate "
        "style=\"width:100%%;padding:13px;font-size:16px;background:transparent;color:#3ddc84;"
        "border:1px solid #3ddc84;border-radius:8px\">获取验证码</button>"
        "<button type=\"submit\" style=\"width:100%%;padding:14px;margin-top:10px;font-size:18px;background:#3ddc84;color:#08110c;"
        "border:0;border-radius:8px\">登录</button>"
        "</form>"
        "<p style=\"color:#8c9a9e;font-size:13px;line-height:1.6;margin-top:14px\">"
        "点「获取验证码」会直接发短信；若拓竹要求人机验证，"
        "就改用拓竹 App 用同一号码点获取，再把 6 位码填到上面。<br>"
        "这里只做「手机号 + 验证码」登录，不填密码、密码不落盘。<br>"
        "仅中国区账号（api.bambulab.cn）。</p>"
        "</body></html>",
        tip_color, tip, s_acc, s_code);
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    httpd_resp_send(r, buf, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t h_root(httpd_req_t *r)
{
    form_page(r, "#8c9a9e", "填手机号和验证码后点登录。验证码请先在拓竹 App/官网获取（设备端发码被人机验证拦住）。");
    return ESP_OK;
}

/* 配网页用它判断云登录服务是否已经接管 :80，避免过早跳转又落回配网页 */
static esp_err_t h_ready(httpd_req_t *r)
{
    httpd_resp_set_hdr(r, "X-Cloud", "1");
    httpd_resp_set_hdr(r, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    return httpd_resp_sendstr(r, "ok");
}

static esp_err_t h_login(httpd_req_t *r)
{
    char body[260] = { 0 };
    int len = r->content_len < 255 ? r->content_len : 255;
    if (httpd_req_recv(r, body, len) <= 0) {
        httpd_resp_sendstr(r, "bad request");
        return ESP_FAIL;
    }
    body[len] = 0;
    field(body, "account", s_acc, sizeof(s_acc));
    field(body, "password", s_pw, sizeof(s_pw));
    field(body, "code", s_code, sizeof(s_code));
    if (!s_acc[0] || !s_code[0]) {
        form_page(r, "#e5533d", "手机号和验证码都要填；验证码先在拓竹 App/官网获取。");
        return ESP_OK;
    }
    ESP_LOGW(TAG, "收到账号 %s，开始登录", s_acc);

    if (!s_busy) {
        s_busy = true;
        s_msg[0] = 0;
        xEventGroupClearBits(s_eg, BIT_DONE);
        xTaskCreate(login_task, "clogin", 8192, NULL, 4, NULL);
    }
    xEventGroupWaitBits(s_eg, BIT_DONE, false, true, pdMS_TO_TICKS(30000));

    if (s_res == CLOUD_LOGIN_NEED_CODE) {
        form_page(r, "#3ddc84", "需要验证码：请到拓竹 App/官网获取后填进验证码框再点登录。");
        return ESP_OK;
    }
    if (!s_busy && s_res != CLOUD_LOGIN_OK && s_msg[0]) {   /* 其他失败：也回本页，方便原地改 */
        form_page(r, "#e5533d", s_msg);
        return ESP_OK;
    }

    char buf[1400], box[900];
    bool ok = (s_res == CLOUD_LOGIN_OK);
    if (ok) {
        snprintf(box, sizeof(box),
            "<div style=\"background:#131a1c;border:1px solid #243033;border-radius:10px;padding:14px;margin-top:16px\">"
            "<p style=\"margin:0 0 8px;font-size:16px;color:#3ddc84\">登录好了，直接关掉浏览器即可。</p>"
            "<p style=\"margin:0;font-size:15px;line-height:1.7\">设备热点会在约 10 秒后自动关闭，"
            "手机会自己回到家里的 WiFi；以后要再看，进设备设置页就行。</p>"
            "</div>");
    } else {
        snprintf(box, sizeof(box), "<p><a href=\"/\" style=\"color:#3ddc84\">返回重试</a></p>");
    }
    snprintf(buf, sizeof(buf),
        "<!doctype html><html><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<body style=\"font-family:-apple-system,sans-serif;background:#0b0e0f;color:#f2f5f4;padding:26px\">"
        "<h2 style=\"color:%s\">%s</h2><p style=\"color:#8c9a9e;font-size:15px;line-height:1.6\">%s</p>%s</body></html>",
        ok ? "#3ddc84" : "#e5533d", ok ? "登录成功" : "登录失败", s_msg, box);
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    httpd_resp_send(r, buf, HTTPD_RESP_USE_STRLEN);
    if (ok) xTaskCreate(after_login_task, "clogin2", 4096, NULL, 3, NULL);
    return ESP_OK;
}

/* “获取验证码”：拓竹发码接口带极验（实测 HTTP 418），设备端过不了，只如实告知路径 */
static esp_err_t h_sendcode(httpd_req_t *r)
{
    char body[260] = { 0 };
    int len = r->content_len < 255 ? r->content_len : 255;
    if (httpd_req_recv(r, body, len) <= 0) { httpd_resp_sendstr(r, "bad request"); return ESP_FAIL; }
    body[len] = 0;
    field(body, "account", s_acc, sizeof(s_acc));
    if (!s_acc[0]) { form_page(r, "#e5533d", "先填手机号，再点获取验证码。"); return ESP_OK; }
    char msg[160];
    int st = cloud_sms_code(s_acc, msg, sizeof(msg));
    ESP_LOGW(TAG, "发码 %s -> HTTP %d：%s", s_acc, st, msg);
    form_page(r, st == 200 ? "#3ddc84" : "#e5533d", msg);
    return ESP_OK;
}

bool cloud_login_start(void)
{
    if (s_srv) return true;
    if (!s_eg) s_eg = xEventGroupCreate();
    httpd_config_t hc = HTTPD_DEFAULT_CONFIG();
    hc.max_uri_handlers = 6;
    hc.lru_purge_enable = true;
    hc.stack_size = 6144;
    if (httpd_start(&s_srv, &hc) != ESP_OK) {
        ESP_LOGE(TAG, "httpd 启动失败");
        s_srv = NULL;
        return false;
    }
    httpd_uri_t u1 = { .uri = "/", .method = HTTP_GET, .handler = h_root };
    httpd_uri_t u2 = { .uri = "/login", .method = HTTP_POST, .handler = h_login };
    httpd_uri_t u3 = { .uri = "/code",  .method = HTTP_POST, .handler = h_sendcode };
    httpd_uri_t u4 = { .uri = "/c",     .method = HTTP_GET,  .handler = h_ready };
    httpd_register_uri_handler(s_srv, &u1);
    httpd_register_uri_handler(s_srv, &u2);
    httpd_register_uri_handler(s_srv, &u3);
    httpd_register_uri_handler(s_srv, &u4);
    ESP_LOGW(TAG, "云登录页已开启 :80");
    return true;
}

void cloud_login_stop(void)
{
    if (!s_srv) return;
    httpd_stop(s_srv);
    s_srv = NULL;
    s_acc[0] = s_pw[0] = s_code[0] = 0;
    ESP_LOGI(TAG, "云登录页已关闭");
}
