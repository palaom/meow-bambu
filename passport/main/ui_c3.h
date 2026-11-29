#pragma once
#include "lvgl.h"
#include "state.h"

#define FW_VER "V1.1"

void ui_init(void);
void ui_setup_show(void);
void ui_setup_leave(void);
void ui_setup_status(const char *t);
void ui_setup_ap(const char *name);
void ui_update(const printer_state_t *st);   /* 300ms 轮询调用 */
void ui_battery(int pct);                    /* 顶栏电量：图标+百分比 */
void ui_show_page(int idx);                  /* 0..UI_PAGES-1 */
int  ui_page(void);
void ui_footer_set(int page, const char *a, const char *b, const char *c); /* 页脚三格文字 */
void ui_temp_select(int sel);   /* 温度页选中：0 无 / 1 喷嘴 / 2 热床 */
void ui_temp_preview(int which, int tgt);   /* 本地预期目标温度，立即显示 */
void ui_menu_select(int idx);
void ui_menu_ensure(void);        /* 设置页菜单态：下划线被意外隐藏时补回来 */   /* 设置页菜单高亮：-1 取消 / 0..4 */

/* ---- 二级页（不进五页轮转） ---- */
#define SUB_NONE   0
#define SUB_AMS    1
#define SUB_WIFI   2
#define SUB_WIZ    3
#define SUB_BRIGHT 4
#define SUB_ABOUT  5
#define SUB_PRINTER 6
#define SUB_CLOUD  7
#define SUB_DEVICE 8
#define SUB_CLOUDCFG 9

void ui_sub_close(void);
int  ui_sub_kind(void);

void ui_open_ams(void);
void ui_open_ams_unit(int unit);   /* 打开指定 AMS（-1 = 外挂） */
int  ui_s3_count(void);
int  ui_s3_unit(int sel);          /* 选中下标（窗口内）-> 绝对 AMS 序号 */
void ui_s3_select(int idx);        /* S3 选台高亮：-1 取消 */

/* 云端设备选择子页 */
void ui_open_devices(void);
void ui_dev_move(int dir);         /* UP/DOWN 换台 */
int  ui_dev_index(void);           /* 当前高亮下标 */
void ui_dev_tick(void);            /* 列表异步到齐后重绘 */
void ui_ams_move(int dir);              /* 切槽 / 切 AMS 单元 */
bool ui_ams_is_ext(void);
void ui_ams_unit(int *unit, int *slot);
bool ui_ams_drying(int *mins);
void ui_ams_note(const char *t);   /* 二级页临时提示（9 秒） */

void ui_open_wifi(void);
void ui_s5_tip(const char *s);
void ui_wifi_status(const char *s);
void ui_open_printer(void);
void ui_open_bright(int pct);
void ui_bright_value(int pct);
void ui_open_about(void);
void ui_splash_show(void);    /* 开机页（关于页版）：整屏顶层覆盖 */
void ui_splash_hide(void);
void ui_open_cloud(void);     /* 拓竹云登录页 */
void ui_open_cloudcfg(void);  /* 云账号设置页 */
void ui_s5_tip_color(int orange);
void ui_cloud_refresh(void);  /* 刷新云页状态行 */

/* 打印机向导：1 步扫描 → 2 步访问码 → 3 步确认 */
void ui_s1_hint(const char *t);
bool ui_s1_hint_on(void);               /* 首页底部提示，传空串隐藏 */
void ui_open_wiz(void);
void ui_wiz_begin_scan(void);
void ui_wiz_scan_done(const char *const *ips, int n);
void ui_wiz_sel_move(int dir);
const char *ui_wiz_ip(void);
int  ui_wiz_count(void);
void ui_wiz_set_sn(const char *sn);
const char *ui_wiz_sn(void);
void ui_wiz_show(int step, const char *status);
#define UI_PAGES 6
