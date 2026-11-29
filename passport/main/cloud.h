#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 拓竹云（第一阶段：只读监控，不下发任何控制命令）
 * 流程：手机网页填账号密码 → cloud_login() 存 token/uid 到 NVS → cloud_start() 连云 MQTT
 */

typedef enum {
    CLOUD_LOGIN_OK = 0,
    CLOUD_LOGIN_AUTH,     /* 账号密码不对 */
    CLOUD_LOGIN_NET,      /* 网络/接口不通 */
    CLOUD_LOGIN_FMT,      /* 响应格式不认识 */
    CLOUD_LOGIN_NEED_CODE,/* 账号触发了验证码（loginType=verifyCode） */
} cloud_login_res_t;

int cloud_sms_code(const char *phone, char *msg, size_t n);

cloud_login_res_t cloud_login(const char *account, const char *password, const char *code, char *err, size_t err_n);

void  cloud_start(void);        /* 用已存凭据连云端（只读） */
void  cloud_stop(void);
bool  cloud_online(void);
const char *cloud_status(void); /* 一行状态给 UI */
const char *cloud_ap_hint(void);/* 手机该访问的地址 */

/* 账号下的打印机列表（最多 4 台） */
#define CLOUD_DEV_MAX 4
void        cloud_bind_refresh(void);          /* 重新拉一次 /user/bind */
bool        cloud_bind_failed(void);           /* 最近一次拉列表失败 */
void        cloud_request_all(void);           /* 主动向云发一次 pushall */
int64_t     cloud_last_data(void);             /* 最近一次 report 时间（ms） */
bool        cloud_bind_working(void);          /* 正在拉列表 */
void        cloud_dev_clear(void);            /* 换账号：清空旧设备列表，等重新确认 */
int         cloud_dev_count(void);
const char *cloud_dev_id(int i);
const char *cloud_dev_name(int i);
const char *cloud_dev_model(int i);
int         cloud_dev_current(void);           /* 已存 cloud_dev 在列表中的下标，-1 未选 */
bool        cloud_dev_pick(int i);             /* 选定并订阅，写 NVS */
bool        cloud_dev_pending(void);           /* 已登录但还没确认设备，需要弹选择页 */
void        cloud_dev_skip(void);              /* 用户主动退出选择页：取消本次强制确认 */
