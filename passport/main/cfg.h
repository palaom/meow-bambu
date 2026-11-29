/* 运行时配置（NVS 持久化）+ 机型识别：
 * - 旧固件把打印机 IP/序列号/访问码写死在 secrets.h，这里改成可现场录入
 * - NVS 里没有记录时回落到 secrets.h 的默认值（保持老机器开箱即用）
 * - 机型名靠序列号前 3 位（社区公认映射），认不出就给「通用」
 */
#pragma once
#include <stdbool.h>

typedef struct {
    char ssid[33];     /* 2.4G 网络名（本机仅支持 2.4G） */
    char pass[65];
    char host[20];     /* 打印机 IP 或主机名 */
    char serial[20];   /* 序列号，前 3 位即机型码 */
    char code[12];     /* 8 位访问码 */

    /* ---- 拓竹云（只读监控，第一阶段不发控制命令） ---- */
    unsigned char cloud_mode;  /* 0 = 局域网（IP+访问码） / 1 = 云端（账号） */
    char cloud_uid[20];        /* 数字用户 ID，云 MQTT 用户名 = u_<uid> */
    char cloud_tok[1120];      /* accessToken（JWT），云 MQTT 密码 */
    char cloud_dev[24];        /* 云端 DEVICE_ID（即打印机序列号） */
} cfg_t;

void cfg_init(void);                  /* 初始化 NVS 并读取（幂等） */
const cfg_t *cfg_get(void);
bool cfg_is_provisioned(void);        /* true = WiFi + 打印机三项都录入过（NVS 有记录） */
bool cfg_has_defaults(void);          /* true = secrets.h 里的回退配置可用 */
bool cfg_save(const char *host, const char *serial, const char *code);
bool cfg_save_wifi(const char *ssid, const char *pass);

/* ---- 拓竹云 ---- */
bool cfg_save_cloud(const char *uid, const char *token);   /* 存凭据并切到云模式 */
void cfg_clear_cloud(void);                                /* 清凭据，回局域网模式 */
void cfg_erase_cloud_dev(void);                            /* 换账号：只清已选设备 */
bool cfg_set_cloud_dev(const char *dev);                   /* 记下第一台云设备 */
bool cfg_cloud_ready(void);                                /* 有 uid + token */

/* 下次启动强制进配网页（设置页长按 UP 触发） */
void cfg_set_setup_flag(bool on);
bool cfg_get_setup_flag(void);

const char *cfg_model_from_sn(const char *sn);   /* 只按 SN 前缀推机型，用于向导预览 */
const char *cfg_model_name(void);     /* "P2S" / "X1C" / "通用" … */
int  cfg_nozzle_max(void);            /* 机型喷嘴上限，仅用于温度按键夹取 */
