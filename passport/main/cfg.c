/* 运行时配置：NVS 读写 + 序列号前缀→机型名 */
#include <string.h>
#include <string.h>
#include "nvs.h"
#include "nvs_flash.h"
#include "esp_log.h"
#include "cfg.h"
#include "secrets.h"

static const char *TAG = "cfg";
static cfg_t s_cfg;
static bool  s_loaded;
static bool  s_prov;
static bool  s_fb;      /* secrets.h 回退是否可用 */

/* 序列号前 3 位 → 机型（社区维护的映射表，见 OpenBambuAPI / openspoolman）
 * 认不出的新型号一律走「通用」，能力靠报文探测 */
static const struct { const char *pfx; const char *name; int nozzle; } k_models[] = {
    { "22E", "P2S",     320 },
    { "01P", "P1S",     300 },
    { "01S", "P1P",     300 },
    { "00M", "X1C",     300 },
    { "00W", "X1",      300 },
    { "03W", "X1E",     300 },
    { "039", "A1",      300 },
    { "030", "A1 mini", 300 },
    { "093", "H2S",     350 },
    { "094", "H2D",     350 },
    { "239", "H2D Pro", 350 },
    { "109", "H2C",     350 },
};

static const char *lookup_name(const char *serial)
{
    if (!serial || strlen(serial) < 3) return "通用";
    for (size_t i = 0; i < sizeof(k_models) / sizeof(k_models[0]); i++) {
        if (!strncmp(serial, k_models[i].pfx, 3)) return k_models[i].name;
    }
    return "通用";
}

static int lookup_nozzle(const char *serial)
{
    if (!serial || strlen(serial) < 3) return 300;
    for (size_t i = 0; i < sizeof(k_models) / sizeof(k_models[0]); i++) {
        if (!strncmp(serial, k_models[i].pfx, 3)) return k_models[i].nozzle;
    }
    return 300;
}

/* NVS 字符串：先取长度再取内容 */
static bool nvs_read_str(nvs_handle_t h, const char *key, char *dst, size_t cap)
{
    size_t len = 0;
    if (nvs_get_str(h, key, NULL, &len) != ESP_OK || len == 0 || len > cap) return false;
    return nvs_get_str(h, key, dst, &len) == ESP_OK;
}

void cfg_init(void)
{
    if (s_loaded) return;
    s_loaded = true;

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    /* 默认值：编译期 secrets.h，老机器不重新录入也能直接跑 */
    snprintf(s_cfg.ssid,   sizeof(s_cfg.ssid),   "%s", WIFI_SSID);
    snprintf(s_cfg.pass,   sizeof(s_cfg.pass),   "%s", WIFI_PASS);
    snprintf(s_cfg.host,   sizeof(s_cfg.host),   "%s", PRINTER_HOST);
    snprintf(s_cfg.serial, sizeof(s_cfg.serial), "%s", PRINTER_SERIAL);
    snprintf(s_cfg.code,   sizeof(s_cfg.code),   "%s", PRINTER_CODE);

    nvs_handle_t h;
    if (nvs_open("panelcfg", NVS_READONLY, &h) == ESP_OK) {
        char b[128];
        bool ok = true;
        ok &= nvs_read_str(h, "ssid", s_cfg.ssid, sizeof(s_cfg.ssid));
        ok &= nvs_read_str(h, "pass", b, sizeof(b)) ? (strcpy(s_cfg.pass, b), true) : false;
        ok &= nvs_read_str(h, "host",   s_cfg.host,   sizeof(s_cfg.host));
        ok &= nvs_read_str(h, "serial", s_cfg.serial, sizeof(s_cfg.serial));
        ok &= nvs_read_str(h, "code",   s_cfg.code,   sizeof(s_cfg.code));
        /* 云凭据单独读，不影响 s_prov（老设备没有这些键也正常） */
        nvs_read_str(h, "c_uid", s_cfg.cloud_uid, sizeof(s_cfg.cloud_uid));
        nvs_read_str(h, "c_tok", s_cfg.cloud_tok, sizeof(s_cfg.cloud_tok));
        nvs_read_str(h, "c_dev", s_cfg.cloud_dev, sizeof(s_cfg.cloud_dev));
        unsigned char cm = 0;
        if (nvs_get_u8(h, "c_mode", &cm) == ESP_OK) s_cfg.cloud_mode = cm;
        nvs_close(h);
        s_prov = ok;
    }
    /* 编译期回退是否可用：secrets.h 里 SSID/打印机三项齐全就不算「首次安装」 */
    s_fb = s_cfg.ssid[0] && s_cfg.host[0] && s_cfg.serial[0] && s_cfg.code[0];
    ESP_LOGI(TAG, "配置 %s：WiFi=%s 打印机=%s · %s · 机型=%s", s_prov ? "来自 NVS" : "来自 secrets.h",
             s_cfg.ssid, s_cfg.host, s_cfg.serial, lookup_name(s_cfg.serial));
}

bool cfg_save_cloud(const char *uid, const char *token)
{
    if (!uid || !token || !uid[0] || !token[0]) return false;
    nvs_handle_t h;
    if (nvs_open("panelcfg", NVS_READWRITE, &h) != ESP_OK) return false;
    bool ok = nvs_set_str(h, "c_uid", uid) == ESP_OK;
    ok = ok && nvs_set_str(h, "c_tok", token) == ESP_OK;
    ok = ok && nvs_set_u8(h, "c_mode", 1) == ESP_OK;
    if (ok) ok = nvs_commit(h) == ESP_OK;
    nvs_close(h);
    if (!ok) { ESP_LOGE(TAG, "云凭据写入失败（token 长度 %d）", (int)strlen(token)); return false; }
    snprintf(s_cfg.cloud_uid, sizeof(s_cfg.cloud_uid), "%s", uid);
    snprintf(s_cfg.cloud_tok, sizeof(s_cfg.cloud_tok), "%s", token);
    s_cfg.cloud_mode = 1;
    ESP_LOGI(TAG, "云凭据已保存：uid=%s token=%d 字节", uid, (int)strlen(token));
    return true;
}

void cfg_erase_cloud_dev(void)
{
    nvs_handle_t h;
    if (nvs_open("panelcfg", NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_key(h, "c_dev");
        nvs_set_u8(h, "c_mode", 0);
        nvs_commit(h);
        nvs_close(h);
    }
    s_cfg.cloud_dev[0] = 0;
}

void cfg_clear_cloud(void)
{
    nvs_handle_t h;
    if (nvs_open("panelcfg", NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_key(h, "c_uid");
        nvs_erase_key(h, "c_tok");
        nvs_erase_key(h, "c_dev");
        nvs_set_u8(h, "c_mode", 0);
        nvs_commit(h);
        nvs_close(h);
    }
    s_cfg.cloud_mode = 0;
    s_cfg.cloud_uid[0] = 0;
    s_cfg.cloud_tok[0] = 0;
    s_cfg.cloud_dev[0] = 0;
    ESP_LOGW(TAG, "云凭据已清除");
}

bool cfg_set_cloud_dev(const char *dev)
{
    if (!dev || !dev[0]) return false;
    nvs_handle_t h;
    if (nvs_open("panelcfg", NVS_READWRITE, &h) != ESP_OK) return false;
    bool ok = nvs_set_str(h, "c_dev", dev) == ESP_OK;
    if (ok) ok = nvs_commit(h) == ESP_OK;
    nvs_close(h);
    if (ok) snprintf(s_cfg.cloud_dev, sizeof(s_cfg.cloud_dev), "%s", dev);
    return ok;
}

bool cfg_cloud_ready(void)
{
    if (!s_loaded) cfg_init();
    return s_cfg.cloud_uid[0] && s_cfg.cloud_tok[0];
}

const cfg_t *cfg_get(void)
{
    if (!s_loaded) cfg_init();
    return &s_cfg;
}

bool cfg_has_defaults(void)
{
    if (!s_loaded) cfg_init();
    return s_fb;
}

bool cfg_is_provisioned(void)
{
    if (!s_loaded) cfg_init();
    return s_prov;
}

void cfg_set_setup_flag(bool on)
{
    nvs_handle_t h;
    if (nvs_open("panelcfg", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "setup", on ? 1 : 0);
    nvs_commit(h);
    nvs_close(h);
}

bool cfg_get_setup_flag(void)
{
    nvs_handle_t h; uint8_t v = 0;
    if (nvs_open("panelcfg", NVS_READONLY, &h) != ESP_OK) return false;
    nvs_get_u8(h, "setup", &v);
    nvs_close(h);
    return v == 1;
}

bool cfg_save_wifi(const char *ssid, const char *pass)
{
    if (!ssid || !ssid[0] || !pass) return false;
    nvs_handle_t h;
    if (nvs_open("panelcfg", NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t e = nvs_set_str(h, "ssid", ssid);
    if (e == ESP_OK) e = nvs_set_str(h, "pass", pass);
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
    if (e != ESP_OK) { ESP_LOGE(TAG, "WiFi 写入失败 %s", esp_err_to_name(e)); return false; }
    snprintf(s_cfg.ssid, sizeof(s_cfg.ssid), "%s", ssid);
    snprintf(s_cfg.pass, sizeof(s_cfg.pass), "%s", pass);
    /* 只有打印机三项也齐了才算配好 */
    s_prov = s_prov || (s_cfg.host[0] && s_cfg.serial[0] && s_cfg.code[0]);
    ESP_LOGI(TAG, "WiFi 已保存：%s", ssid);
    return true;
}

bool cfg_save(const char *host, const char *serial, const char *code)
{
    if (!host || !serial || !code || !host[0] || !serial[0] || !code[0]) return false;

    nvs_handle_t h;
    if (nvs_open("panelcfg", NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGE(TAG, "NVS 打不开，配置未保存");
        return false;
    }
    esp_err_t e = nvs_set_str(h, "host", host);
    if (e == ESP_OK) e = nvs_set_str(h, "serial", serial);
    if (e == ESP_OK) e = nvs_set_str(h, "code", code);
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);

    if (e != ESP_OK) {
        ESP_LOGE(TAG, "NVS 写入失败 %s", esp_err_to_name(e));
        return false;
    }
    snprintf(s_cfg.host,   sizeof(s_cfg.host),   "%s", host);
    snprintf(s_cfg.serial, sizeof(s_cfg.serial), "%s", serial);
    snprintf(s_cfg.code,   sizeof(s_cfg.code),   "%s", code);
    s_prov = s_cfg.ssid[0] && host[0] && serial[0] && code[0];
    ESP_LOGI(TAG, "配置已保存：%s · %s · 机型=%s", s_cfg.host, s_cfg.serial, lookup_name(s_cfg.serial));
    return true;
}

const char *cfg_model_from_sn(const char *sn) { return lookup_name(sn); }

const char *cfg_model_name(void)
{
    if (!s_loaded) cfg_init();
    return lookup_name(s_cfg.serial);
}

int cfg_nozzle_max(void)
{
    if (!s_loaded) cfg_init();
    return lookup_nozzle(s_cfg.serial);
}
