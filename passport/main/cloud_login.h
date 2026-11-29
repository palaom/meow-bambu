#pragma once
#include <stdbool.h>

/* 手机网页登录拓竹账号：设备侧起 HTTP 服务（端口 80），
 * 手机连设备热点后打开 192.168.4.1 填账号密码。 */
bool cloud_login_start(void);
void cloud_login_stop(void);
bool cloud_login_busy(void);
