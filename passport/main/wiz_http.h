#pragma once
#include <stdbool.h>

/* 打印机向导第 2 步：手机上填写 IP / 序列号 / 访问码（STA 模式，端口 80） */
bool wiz_http_start(void);
void wiz_http_stop(void);
bool wiz_http_has_saved(void);
bool wiz_http_take(void);      /* 一次性取用，防止重复触发 */
bool wiz_http_get(char *host, size_t hn, char *code, size_t cn);
void wiz_http_set_host(const char *h);
void wiz_http_clear(void);
