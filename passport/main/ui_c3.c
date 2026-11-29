/* 240x320 竖屏签到面板（五屏大字版）
 * 布局规则：顶栏 44px / 内容 52..266 / 底栏 274..306 三键
 * 字号：主数字 40 / 次级 24 / 正文 16 / 辅助 12（下限）
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "esp_wifi.h"
#include "cfg.h"
#include "bambu.h"
#include "bsp_c3.h"
#include "ui_c3.h"
#include "wifi_setup.h"
#include "cloud.h"

LV_FONT_DECLARE(ui_font_14);
LV_FONT_DECLARE(ui_font_18);
LV_FONT_DECLARE(ui_font_20);
LV_FONT_DECLARE(ui_font_16);
LV_FONT_DECLARE(ui_font_24);
LV_FONT_DECLARE(ui_font_28);
LV_FONT_DECLARE(ui_font_30);
LV_FONT_DECLARE(ui_font_40);

static const char *TAG = "ui";

#ifndef DEBUG_TEST
#define DEBUG_TEST 0
#endif

#define C_BG      lv_color_hex(0x0B0E0F)
#define C_CARD    lv_color_hex(0x131A1C)
#define C_TEXT    lv_color_hex(0xF2F5F4)
#define C_DIM     lv_color_hex(0x8C9A9E)
#define C_GREEN   lv_color_hex(0x3DDC84)
#define C_TEAL    lv_color_hex(0x4FD1C5)
#define C_ORANGE  lv_color_hex(0xF5A623)
#define C_RED     lv_color_hex(0xE5533D)
#define C_LINE    lv_color_hex(0x243033)
#define C_BLUE    lv_color_hex(0x2FA3F7)
#define C_BLUE2   lv_color_hex(0x5EBEFF)
#define C_CY      lv_color_hex(0x4FD6C9)
#define C_VI      lv_color_hex(0xB79CF2)
#define C_AMB     lv_color_hex(0xF0B25C)

static lv_obj_t *s_pages[UI_PAGES];
static lv_obj_t *s_ft[UI_PAGES][3];
static const char *s_ft_def[UI_PAGES][3] = {
    { "上页", "下页", "OK 详情" },
    { "上页", "下页", "OK 刷新" },
    { "上页", "下页", "OK 进入" },
    { "上页", "下页", "OK 刷新" },
    { "上页", "下页", "OK 刷新" },
    { "上页", "下页", "OK 菜单" },
};
static lv_obj_t *s_setup, *s_setup_ap, *s_setup_st;
static int s_cur;

static lv_color_t state_color(const printer_state_t *st);   /* 供打印机子页提前引用 */

/* 动态文本 */
static lv_obj_t *s1_title, *s1_arc, *s1_pct, *s1_rest, *s1_nz, *s1_bd, *s1_meta, *s1_hint, *s1_model;
static bool s1_hint_on;
static lv_obj_t *s2_v[4], *s2_tg[2];      /* 2x2 温度格：数值 / 目标（仅喷嘴、热床有） */
static lv_obj_t *s2_row[4][2];            /* 下方四条：左标签 / 右数值 */
static lv_obj_t *s3_box[4], *s3_name[4], *s3_pct[4], *s3_l2[4], *s3_l3[4], *s3_hl, *s3_list;
static lv_obj_t *dev_hl, *dev_rows[CLOUD_DEV_MAX];
static int s_dev_state_shown;
static int s_dev_i, s_dev_shown;
static int s3_sel = -1;
static int s3_rows;
static int s3_win;
static lv_obj_t *s4_head, *s4_sub, *s4_code, *s4_desc;
static lv_obj_t *s5_val[6], *s5_batt, *s5_hl, *s5_tip;
static int s_menu_ui = -1;
static lv_obj_t *bat_fill[8], *bat_txt[8];
static int bat_n;
static lv_obj_t *s2_rbox[4];

/* AMS 型号取 info 的最低 4 位（与 BambuStudio 一致）：
   1=AMS，2=AMS Lite，3=AMS 2 Pro，4=AMS HT，5=AMS Lite，6/7=AMS。
   例：0x10001003 最低位 3 -> AMS 2 Pro；0x10002004 最低位 4 -> AMS HT。
   不再比较整串，避免把 2 Pro 误判成 Gen1。 */
static const char *ams_model_name(const ams_unit_t *u, bool full)
{
    unsigned long c = (u && u->info[0]) ? strtoul(u->info, NULL, 16) : 0;
    switch (c & 0x0F) {
    case 1:  return full ? "AMS" : "AMS";
    case 2:  return full ? "AMS Lite" : "Lite";
    case 3:  return full ? "AMS 2 Pro" : "2Pro";
    case 4:  return full ? "AMS HT" : "HT";
    case 5:  return full ? "AMS Lite" : "Lite";
    case 6:
    case 7:  return full ? "AMS" : "AMS";
    default: return (u && u->id == 128) ? (full ? "AMS HT" : "HT") : "AMS";
    }
}

static lv_obj_t *page_new(void)
{
    lv_obj_t *p = lv_obj_create(lv_scr_act());
    lv_obj_remove_style_all(p);
    lv_obj_set_size(p, 240, 320);
    lv_obj_set_style_bg_color(p, C_BG, 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    return p;
}

static lv_obj_t *txt(lv_obj_t *par, const char *t, int x, int y, int w, int h,
                     const lv_font_t *f, lv_color_t c, lv_text_align_t a)
{
    lv_obj_t *l = lv_label_create(par);
    if (!l) return NULL;
    lv_label_set_text(l, t);
    lv_obj_set_pos(l, x, y);
    lv_obj_set_size(l, w, h);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, c, 0);
    lv_obj_set_style_text_align(l, a, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
    return l;
}

static lv_obj_t *box(lv_obj_t *par, int x, int y, int w, int h, lv_color_t bd, int r)
{
    lv_obj_t *o = lv_obj_create(par);
    if (!o) return NULL;
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, C_CARD, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(o, bd, 0);
    lv_obj_set_style_border_width(o, 1, 0);
    lv_obj_set_style_radius(o, r, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static void header(lv_obj_t *p, lv_obj_t **title, const char *t, int idx)
{
    *title = txt(p, t, 8, 3, 82, 26, &ui_font_20, C_TEXT, LV_TEXT_ALIGN_LEFT);
    if (bat_n < 8) {   /* 电量靠右：电池图标 + 百分比，整组右对齐到 x=232 */
        int bi = bat_n++;
        lv_obj_t *bo = lv_obj_create(p);
        lv_obj_remove_style_all(bo);
        lv_obj_set_pos(bo, 177, 8);             /* 外框 8–18，与百分比字形上下边对齐 */
        lv_obj_set_size(bo, 18, 10);
        lv_obj_set_style_border_color(bo, C_DIM, 0);
        lv_obj_set_style_border_width(bo, 1, 0);
        lv_obj_set_style_radius(bo, 2, 0);
        lv_obj_set_style_bg_opa(bo, LV_OPA_TRANSP, 0);
        lv_obj_clear_flag(bo, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_t *cap = lv_obj_create(p);   /* 电池正极小凸头 */
        lv_obj_remove_style_all(cap);
        lv_obj_set_pos(cap, 195, 11);
        lv_obj_set_size(cap, 2, 4);
        lv_obj_set_style_bg_color(cap, C_DIM, 0);
        lv_obj_set_style_bg_opa(cap, LV_OPA_COVER, 0);
        bat_fill[bi] = lv_obj_create(p);
        lv_obj_remove_style_all(bat_fill[bi]);
        lv_obj_set_pos(bat_fill[bi], 179, 10);  /* 填充 10–16，居中在外框内 */
        lv_obj_set_size(bat_fill[bi], 0, 6);
        lv_obj_set_style_bg_color(bat_fill[bi], C_GREEN, 0);
        lv_obj_set_style_bg_opa(bat_fill[bi], LV_OPA_COVER, 0);
        lv_obj_set_style_radius(bat_fill[bi], 1, 0);
        bat_txt[bi] = txt(p, "--%", 199, 6, 33, 20, &ui_font_14, C_TEXT, LV_TEXT_ALIGN_RIGHT);
    }
    char buf[12];
    snprintf(buf, sizeof(buf), "%d / 5", idx + 1);
    txt(p, buf, 85, 6, 70, 20, &ui_font_16, C_DIM, LV_TEXT_ALIGN_CENTER);   /* 屏幕水平正中，中心线 y=16 */
    lv_obj_t *ln = lv_obj_create(p);
    lv_obj_remove_style_all(ln);
    lv_obj_set_pos(ln, 0, 34);
    lv_obj_set_size(ln, 240, 1);
    lv_obj_set_style_bg_color(ln, C_LINE, 0);
    lv_obj_set_style_bg_opa(ln, LV_OPA_COVER, 0);
}

static void footer(lv_obj_t *p, int idx, const char *a, const char *b, const char *c)
{
    const char *t[3] = {a, b, c};
    for (int i = 0; i < 3; i++) {
        int x = 6 + i * 78;
        box(p, x, 276, 72, 30, C_LINE, 6);
        s_ft[idx][i] = txt(p, t[i], x, 282, 72, 19, &ui_font_14, C_TEXT, LV_TEXT_ALIGN_CENTER);
    }
}

/* ---------------- S1 打印状态（环形进度） ---------------- */
static void build_s1(void)
{
    lv_obj_t *p = s_pages[0] = page_new();
    header(p, &s1_title, "空闲", 0);

    s1_arc = lv_arc_create(p);
    lv_obj_remove_style_all(s1_arc);
    lv_obj_set_pos(s1_arc, 64, 42);
    lv_obj_set_size(s1_arc, 112, 112);
    lv_arc_set_bg_angles(s1_arc, 0, 360);
    lv_arc_set_angles(s1_arc, 0, 0);
    lv_arc_set_range(s1_arc, 0, 100);
    lv_obj_remove_style(s1_arc, NULL, LV_PART_KNOB);
    lv_obj_clear_flag(s1_arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(s1_arc, 12, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s1_arc, 12, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s1_arc, C_LINE, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s1_arc, C_BLUE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s1_arc, LV_OPA_TRANSP, LV_PART_MAIN);

    s1_pct  = txt(p, "0%", 64, 80, 112, 42, &ui_font_30, C_BLUE2, LV_TEXT_ALIGN_CENTER);
    s1_rest = txt(p, "剩余 --", 0, 156, 240, 24, &ui_font_18, C_TEXT, LV_TEXT_ALIGN_CENTER);

    box(p, 8, 182, 108, 50, C_LINE, 8);
    txt(p, "喷嘴", 16, 185, 60, 20, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
    s1_nz = txt(p, "--", 16, 201, 92, 32, &ui_font_28, C_GREEN, LV_TEXT_ALIGN_LEFT);
    box(p, 124, 182, 108, 50, C_LINE, 8);
    txt(p, "热床", 132, 185, 60, 20, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
    s1_bd = txt(p, "--", 132, 201, 92, 32, &ui_font_28, C_TEXT, LV_TEXT_ALIGN_LEFT);

    s1_meta = txt(p, "层 --/--", 12, 234, 216, 18, &ui_font_16, C_TEAL, LV_TEXT_ALIGN_LEFT);
    s1_model = txt(p, "", 12, 252, 216, 20, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
    s1_hint = txt(p, "", 4, 252, 232, 20, &ui_font_14, C_ORANGE, LV_TEXT_ALIGN_CENTER);
    lv_obj_add_flag(s1_hint, LV_OBJ_FLAG_HIDDEN);
    footer(p, 0, "上页", "下页", "OK 详情");
}

/* ---------------- S2 温度（2x2 格子 + 下方条目） ---------------- */
static void build_s2(void)
{
    lv_obj_t *p = s_pages[1] = page_new();
    lv_obj_t *tt;
    header(p, &tt, "温度", 1);

    static const char *nm[4] = { "喷嘴", "热床", "腔体", "热端" };
    for (int i = 0; i < 4; i++) {
        int x = 8 + (i % 2) * 116, y = 42 + (i / 2) * 72;
        box(p, x, y, 108, 68, C_LINE, 8);
        txt(p, nm[i], x + 8, y + 1, 80, 22, &ui_font_16, C_DIM, LV_TEXT_ALIGN_LEFT);
        s2_v[i] = txt(p, "--", x + 8, y + 16, 92, 34, &ui_font_30,
                      i == 0 ? C_GREEN : (i == 2 ? C_CY : (i == 3 ? C_AMB : C_TEXT)), LV_TEXT_ALIGN_LEFT);
        if (i < 2) s2_tg[i] = txt(p, "目标 --°C", x + 8, y + 47, 92, 18, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
    }

    for (int i = 0; i < 4; i++) {
        int y = 183 + i * 21;                 /* 四行压到 264 内，和底部按键留 11px */
        lv_obj_t *bx = box(p, 8, y, 224, 19, C_LINE, 6);
        lv_obj_set_style_bg_color(bx, lv_color_hex(0x141A1C), 0);
        s2_rbox[i] = bx;
        s2_row[i][0] = txt(p, "", 12, y + 1, 76, 18, &ui_font_14, C_CY, LV_TEXT_ALIGN_LEFT);
        s2_row[i][1] = txt(p, "", 88, y + 1, 136, 18, &ui_font_14, C_TEXT, LV_TEXT_ALIGN_RIGHT);
        lv_obj_add_flag(bx, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s2_row[i][0], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s2_row[i][1], LV_OBJ_FLAG_HIDDEN);
    }
    footer(p, 1, "上页", "下页", "OK 刷新");
}

/* ---------------- S3 耗材：AMS 设备列表 ---------------- */
static void build_s3(void)
{
    lv_obj_t *p = s_pages[2] = page_new();
    lv_obj_t *tt;
    header(p, &tt, "耗材", 2);

    /* 卡片放进可滚动容器：3 台以内一屏，4 台起自动滚到选中项 */
    s3_list = p;                       /* 不用滚动容器：3 卡窗口 + 手动位移 */

    for (int i = 0; i < 3; i++) {
        int y = 40 + i * 76;
        s3_box[i] = box(s3_list, 8, y, 224, 72, C_LINE, 10);
        s3_name[i] = txt(s3_box[i], "--", 8, 2, 132, 28, &ui_font_20, C_TEXT, LV_TEXT_ALIGN_LEFT);
        s3_pct[i]  = txt(s3_box[i], "--", 142, 2, 66, 28, &ui_font_24, C_GREEN, LV_TEXT_ALIGN_RIGHT);
        s3_l2[i]   = txt(s3_box[i], "", 8, 30, 208, 16, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
        s3_l3[i]   = txt(s3_box[i], "", 8, 48, 208, 16, &ui_font_14, C_TEAL, LV_TEXT_ALIGN_LEFT);
        lv_obj_add_flag(s3_box[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s3_name[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s3_pct[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s3_l2[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s3_l3[i], LV_OBJ_FLAG_HIDDEN);
    }
    s3_hl = lv_obj_create(p);
    lv_obj_remove_style_all(s3_hl);
    lv_obj_set_size(s3_hl, 224, 72);
    lv_obj_set_style_border_color(s3_hl, C_GREEN, 0);
    lv_obj_set_style_border_width(s3_hl, 2, 0);
    lv_obj_set_style_radius(s3_hl, 10, 0);
    lv_obj_set_style_bg_opa(s3_hl, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(s3_hl, LV_OBJ_FLAG_HIDDEN);
    footer(p, 2, "上页", "下页", "OK 进入");
}

/* ---------------- S4 告警 ---------------- */
static void build_s4(void)
{
    lv_obj_t *p = s_pages[3] = page_new();
    lv_obj_t *tt;
    header(p, &tt, "告警", 3);
    box(p, 8, 42, 224, 92, C_LINE, 8);
    s4_head = txt(p, "当前无活动告警", 16, 52, 208, 32, &ui_font_20, C_TEXT, LV_TEXT_ALIGN_LEFT);
    s4_sub  = txt(p, "门磁 / 断料 正常", 16, 90, 200, 26, &ui_font_16, C_DIM, LV_TEXT_ALIGN_LEFT);

    box(p, 8, 140, 224, 126, C_LINE, 8);
    txt(p, "最近提示", 16, 150, 200, 26, &ui_font_16, C_DIM, LV_TEXT_ALIGN_LEFT);
    s4_code = txt(p, "--", 16, 180, 200, 32, &ui_font_18, C_ORANGE, LV_TEXT_ALIGN_LEFT);
    s4_desc = txt(p, "无", 16, 216, 200, 46, &ui_font_16, C_TEXT, LV_TEXT_ALIGN_LEFT);
    footer(p, 3, "上页", "下页", "OK 刷新");
}

/* ---------------- S6 运行详情（只读，信息摊开） ---------------- */
static lv_obj_t *s6_t[8];

static void build_s6(void)
{
    lv_obj_t *p = s_pages[4] = page_new();
    lv_obj_t *tt;
    header(p, &tt, "运行详情", 4);
    static const char *k[8] = { "速度", "信号", "冷却", "热端", "腔1/腔2", "喷嘴", "层数", "通道" };
    for (int i = 0; i < 8; i++) {
        int y = 42 + i * 28;
        txt(p, k[i], 12, y + 1, 80, 24, &ui_font_16, C_DIM, LV_TEXT_ALIGN_LEFT);
        s6_t[i] = txt(p, "--", 92, y, 136, 26, &ui_font_18, C_TEXT, LV_TEXT_ALIGN_RIGHT);
    }
    footer(p, 4, "上页", "下页", "OK 刷新");
}

/* ---------------- S5 设置（菜单） ---------------- */
static void build_s5(void)
{
    lv_obj_t *p = s_pages[5] = page_new();
    lv_obj_t *tt;
    header(p, &tt, "设置", 4);

    s5_hl = lv_obj_create(p);                 /* 选中标记：一条绿色下划线 */
    lv_obj_remove_style_all(s5_hl);
    lv_obj_set_pos(s5_hl, 12, 65);
    lv_obj_set_size(s5_hl, 216, 3);
    lv_obj_set_style_bg_color(s5_hl, C_GREEN, 0);
    lv_obj_set_style_bg_opa(s5_hl, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s5_hl, 1, 0);
    lv_obj_add_flag(s5_hl, LV_OBJ_FLAG_HIDDEN);

    static const char *n[5] = { "WiFi", "打印机", "拓竹云", "亮度", "关于" };
    for (int i = 0; i < 5; i++) {
        int y = 42 + i * 36;
        box(p, 8, y, 224, 33, C_LINE, 8);
        txt(p, n[i], 16, y + 3, 110, 24, &ui_font_16, C_TEXT, LV_TEXT_ALIGN_LEFT);
        s5_val[i] = txt(p, "--", 120, y + 3, 96, 24, &ui_font_16, C_TEAL, LV_TEXT_ALIGN_RIGHT);
    }
    txt(p, "电量", 16, 226, 60, 20, &ui_font_16, C_DIM, LV_TEXT_ALIGN_LEFT);
    s5_batt = txt(p, "--", 76, 226, 140, 20, &ui_font_16, C_GREEN, LV_TEXT_ALIGN_RIGHT);
    s5_tip = txt(p, "短按进入 WiFi", 12, 250, 216, 17, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
    footer(p, 5, "上页", "下页", "OK 菜单");   /* 设置页是第 6 页，索引必须是 5 */
    lv_obj_move_foreground(s5_hl);             /* 高亮框必须在卡片之上，否则被盖住看不见 */
}

/* ---------------- S0 配网页（手机协助） ---------------- */
static void build_setup(void)
{
    s_setup = page_new();
    txt(s_setup, "连接 WiFi", 12, 4, 216, 26, &ui_font_20, C_TEXT, LV_TEXT_ALIGN_LEFT);
    lv_obj_t *ln = lv_obj_create(s_setup);
    lv_obj_remove_style_all(ln);
    lv_obj_set_pos(ln, 0, 34);
    lv_obj_set_size(ln, 240, 1);
    lv_obj_set_style_bg_color(ln, C_LINE, 0);
    lv_obj_set_style_bg_opa(ln, LV_OPA_COVER, 0);

    txt(s_setup, "① 手机连这个热点", 12, 54, 216, 20, &ui_font_16, C_DIM, LV_TEXT_ALIGN_LEFT);
    s_setup_ap = txt(s_setup, "MeowBambu-XXXX", 12, 76, 216, 26, &ui_font_24, C_TEAL, LV_TEXT_ALIGN_LEFT);
    txt(s_setup, "② 浏览器打开", 12, 112, 216, 20, &ui_font_16, C_DIM, LV_TEXT_ALIGN_LEFT);
    txt(s_setup, "192.168.4.1", 12, 132, 216, 26, &ui_font_24, C_GREEN, LV_TEXT_ALIGN_LEFT);

    lv_obj_t *qr = lv_qrcode_create(s_setup, 108, C_TEXT, C_BG);
    lv_obj_set_pos(qr, 66, 156);
    lv_qrcode_update(qr, "http://192.168.4.1", strlen("http://192.168.4.1"));

    s_setup_st = txt(s_setup, "配网中", 12, 272, 216, 20, &ui_font_14, C_ORANGE, LV_TEXT_ALIGN_LEFT);
    txt(s_setup, "短按 OK 返回设置 · 长按重启", 12, 292, 216, 18, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
}

void ui_setup_show(void)
{
    lv_obj_add_flag(s_pages[s_cur], LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_setup, LV_OBJ_FLAG_HIDDEN);
}

void ui_setup_leave(void)          /* 配网完成：回到正常页面，热点与 AP 不动 */
{
    lv_obj_add_flag(s_setup, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_pages[s_cur], LV_OBJ_FLAG_HIDDEN);
}

void ui_setup_status(const char *t)
{
    if (t && t[0]) lv_label_set_text(s_setup_st, t);
}

void ui_setup_ap(const char *name)
{
    if (name && name[0]) lv_label_set_text(s_setup_ap, name);
}


/* ================= 二级页（不进五页轮转） ================= */
static lv_obj_t *s_sub, *sb_f[3];
static int s_subk;
static int s_ams_unit, s_ams_slot;
static bool s_ams_ext;
static lv_obj_t *ams_sw[4], *ams_ty[4], *ams_rm[4], *ams_tp[4], *ams_no[4], *ams_hl, *ams_info;
static lv_obj_t *ams_ring[4], *ams_chip[4], *ams_cht[4];
static char s_ams_note[48];
static uint32_t s_ams_note_until;
static lv_obj_t *br_pct;
static int s5_bright_pct = 100;
static lv_obj_t *wz_status;
static lv_obj_t *s_cloud_st;

void ui_cloud_refresh(void)
{
    if (s_cloud_st) lv_label_set_text(s_cloud_st, cloud_status());
}


static lv_obj_t *sub_begin(const char *title)
{
    if (!s_sub) s_sub = page_new();
    else lv_obj_clean(s_sub);
    lv_obj_add_flag(s_pages[s_cur], LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_sub, LV_OBJ_FLAG_HIDDEN);
    txt(s_sub, title, 12, 8, 216, 32, &ui_font_24, C_TEXT, LV_TEXT_ALIGN_LEFT);
    lv_obj_t *ln = lv_obj_create(s_sub);
    lv_obj_remove_style_all(ln);
    lv_obj_set_pos(ln, 0, 46);
    lv_obj_set_size(ln, 240, 1);
    lv_obj_set_style_bg_color(ln, C_LINE, 0);
    lv_obj_set_style_bg_opa(ln, LV_OPA_COVER, 0);
    for (int i = 0; i < 4; i++) ams_sw[i] = ams_ty[i] = ams_rm[i] = ams_tp[i] = ams_no[i] = NULL;
    ams_hl = NULL; ams_info = NULL; br_pct = NULL; wz_status = NULL; s_cloud_st = NULL;
    return s_sub;
}

static void sub_footer(const char *a, const char *b, const char *c)
{
    const char *t[3] = { a, b, c };
    for (int i = 0; i < 3; i++) {
        sb_f[i] = NULL;
        if (!t[i] || !t[i][0] || (t[i][0] == '-' && t[i][1] == '-')) continue;
        int x = 6 + i * 78;
        box(s_sub, x, 276, 72, 30, C_LINE, 6);
        sb_f[i] = txt(s_sub, t[i], x, 282, 72, 19, &ui_font_14, C_TEXT, LV_TEXT_ALIGN_CENTER);
    }
}

/* 统一子页提示：动作行固定 y=224，返回行固定 y=246 */
static void sub_hint(const char *act)
{
    txt(s_sub, act, 12, 224, 216, 18, &ui_font_14, C_ORANGE, LV_TEXT_ALIGN_LEFT);
    txt(s_sub, "短按 OK 返回", 12, 246, 216, 18, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
}

void ui_sub_close(void)
{
    if (!s_sub) return;
    lv_obj_add_flag(s_sub, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_pages[s_cur], LV_OBJ_FLAG_HIDDEN);
    s_subk = SUB_NONE;
    int keep = s_menu_ui;                     /* 从设置菜单进来的：关掉子页要把下划线放回原位 */
    ui_menu_select(-1);
    for (int i = 0; i < 3; i++) lv_label_set_text(s_ft[s_cur][i], s_ft_def[s_cur][i]);
    if (keep >= 0) ui_menu_select(keep);
}

int ui_sub_kind(void) { return s_subk; }
bool ui_ams_is_ext(void) { return s_ams_ext; }

void ui_ams_note(const char *t)
{
    snprintf(s_ams_note, sizeof(s_ams_note), "%s", t ? t : "");
    s_ams_note_until = (uint32_t)(lv_tick_get() + 9000);
    /* 立即上屏：不等下一次 ams_update，否则要翻页才看得到 */
    if (ams_info && s_ams_note[0]) {
        lv_label_set_text(ams_info, s_ams_note);
        lv_obj_set_style_text_color(ams_info, C_ORANGE, 0);
    }
}

void ui_ams_unit(int *unit, int *slot) { if (unit) *unit = s_ams_unit; if (slot) *slot = s_ams_slot; }

bool ui_ams_drying(int *mins)
{
    printer_state_t st; bambu_state_get(&st);
    if (s_ams_ext || s_ams_unit >= st.ams_cnt) return false;
    if (mins) *mins = st.ams[s_ams_unit].dry_time;
    return st.ams[s_ams_unit].dry_time > 0;
}

static lv_color_t shade_rgb(uint32_t rgb, float f)
{
    return lv_color_make((uint8_t)(((rgb >> 16) & 0xFF) * f),
                         (uint8_t)(((rgb >> 8) & 0xFF) * f),
                         (uint8_t)((rgb & 0xFF) * f));
}

/* 余量色：>=50% 绿；以下按 HSV 从绿过渡到红 */
static lv_color_t remain_color(int pct)
{
    if (pct >= 50) return lv_color_hex(0x2EBE5A);
    if (pct <= 0)  return lv_color_hex(0xE0453E);
    float h = 140.0f * (float)pct / 50.0f;
    float s = 0.80f, v = 0.92f;
    int i = (int)(h / 60.0f);
    float f = h / 60.0f - i;
    float p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
    float r, g, bl;
    switch (i % 6) {
    case 0: r = v; g = t; bl = p; break;
    case 1: r = q; g = v; bl = p; break;
    case 2: r = p; g = v; bl = t; break;
    case 3: r = p; g = q; bl = v; break;
    case 4: r = t; g = p; bl = v; break;
    default: r = v; g = p; bl = q; break;
    }
    return lv_color_make((uint8_t)(r * 255), (uint8_t)(g * 255), (uint8_t)(bl * 255));
}

static void ring_set(lv_obj_t *o, bool has, lv_color_t c)
{
    if (!o) return;
    lv_obj_set_style_border_color(o, has ? c : lv_color_hex(0x4E565A), 0);
}

static void chip_set(lv_obj_t *chip, lv_obj_t *lab, const char *name, uint32_t rgb, bool has)
{
    if (!chip) return;
    if (lab) lv_label_set_text(lab, name);
    if (!has) {
        lv_obj_set_style_bg_color(chip, lv_color_hex(0x1B2023), 0);
        lv_obj_set_style_border_color(chip, lv_color_hex(0x3A4245), 0);
        return;
    }
    /* 浅色料用更暗的底，保证白字对比 */
    float r = ((rgb >> 16) & 0xFF) / 255.0f, g = ((rgb >> 8) & 0xFF) / 255.0f, b = (rgb & 0xFF) / 255.0f;
    float lum = 0.299f * r + 0.587f * g + 0.114f * b;
    float k = lum > 0.62f ? 0.34f : 0.72f;
    lv_obj_set_style_bg_color(chip, shade_rgb(rgb, k), 0);
    lv_obj_set_style_border_color(chip, shade_rgb(rgb, 0.9f), 0);
}

static void ams_update(void)
{
    printer_state_t st; bambu_state_get(&st);
    char b[48];

    for (int i = 0; i < 4; i++) {
        if (!ams_chip[i]) continue;
        if (ams_no[i]) {
            if (s_ams_ext) lv_label_set_text(ams_no[i], "E");
            else { snprintf(b, sizeof(b), "T%d", i + 1); lv_label_set_text(ams_no[i], b); }
        }
        const char *ty; const char *col; int rm; float tp; bool has;
        if (s_ams_ext) {
            has = st.ext_exist;
            ty = has && st.ext_type[0] ? st.ext_type : "未挂料";
            col = st.ext_color; rm = st.ext_remain; tp = st.ext_temp;
        } else {
            const ams_unit_t *u = &st.ams[s_ams_unit];
            const ams_slot_t *as = &u->slot[i];
            has = as->exist;
            ty = has ? as->type : "未装料";
            col = as->color; rm = as->remain; tp = as->temp;
        }
        uint32_t rgb = (has && col && strlen(col) >= 6) ? (uint32_t)strtoul(col, NULL, 16) : 0x555555;
        ring_set(ams_ring[i], has, lv_color_hex(rgb));
        chip_set(ams_chip[i], ams_cht[i], ty, rgb, has);

        if (has && rm >= 0) {
            snprintf(b, sizeof(b), "%d%%", rm);
            lv_label_set_text(ams_rm[i], b);
            lv_obj_set_style_text_color(ams_rm[i], remain_color(rm), 0);
        } else {
            lv_label_set_text(ams_rm[i], has ? "--" : "");
        }
        if (has && tp >= 0) snprintf(b, sizeof(b), "%.1f°C", tp); else b[0] = 0;
        lv_label_set_text(ams_tp[i], b);
    }

    if (ams_info) {
        char ib[96];
        if (s_ams_ext) {
            snprintf(ib, sizeof(ib), "外挂耗材 · 云端只读");
        } else {
            const ams_unit_t *u = &st.ams[s_ams_unit];
            if (u->dry_time > 0)
                snprintf(ib, sizeof(ib), "%s · RH %d%% · 烘干中 剩 %d 小时",
                         ams_model_name(u, true), u->humidity_raw, (u->dry_time + 59) / 60);
            else
                snprintf(ib, sizeof(ib), "%s · RH %d%% · 未烘干 · %.0f°C",
                         ams_model_name(u, true), u->humidity_raw, u->temp);
        }
        lv_label_set_text(ams_info, ib);
    }
}

static void ams_build(void)
{
    printer_state_t st; bambu_state_get(&st);
    char b[96];
    s_ams_ext = (st.ams_cnt <= 0) || (s_ams_unit >= st.ams_cnt);

    if (s_ams_ext) sub_begin("外挂耗材");
    else {
        const ams_unit_t *u0 = &st.ams[s_ams_unit];
        snprintf(b, sizeof(b), "AMS %d/%d · %s", s_ams_unit + 1, st.ams_cnt,
                 ams_model_name(u0, false));
        sub_begin(b);
    }

    int rows = 4;
    if (!s_ams_ext) {
        int n = st.ams[s_ams_unit].slot_cnt;
        if (n >= 1 && n <= 4) rows = n;
    }
    for (int i = 0; i < 4; i++) {
        if (i >= rows) { ams_no[i] = ams_ring[i] = ams_chip[i] = ams_cht[i] = ams_tp[i] = ams_rm[i] = ams_ty[i] = NULL; continue; }
        int y = 50 + i * 48;          /* 统一顶部对齐：单槽也放第一行 */
        box(s_sub, 8, y, 224, 42, C_LINE, 8);
        ams_no[i] = txt(s_sub, "", 14, y + 13, 16, 16, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);

        ams_ring[i] = lv_obj_create(s_sub);
        lv_obj_remove_style_all(ams_ring[i]);
        lv_obj_set_pos(ams_ring[i], 32, y + 12);
        lv_obj_set_size(ams_ring[i], 18, 18);
        lv_obj_set_style_bg_opa(ams_ring[i], LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(ams_ring[i], 3, 0);
        lv_obj_set_style_border_color(ams_ring[i], lv_color_hex(0x4E565A), 0);
        lv_obj_set_style_radius(ams_ring[i], 9, 0);

        ams_chip[i] = lv_obj_create(s_sub);
        lv_obj_remove_style_all(ams_chip[i]);
        lv_obj_set_pos(ams_chip[i], 56, y + 11);
        lv_obj_set_size(ams_chip[i], 52, 20);
        lv_obj_set_style_bg_color(ams_chip[i], lv_color_hex(0x1B2023), 0);
        lv_obj_set_style_bg_opa(ams_chip[i], LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(ams_chip[i], 1, 0);
        lv_obj_set_style_border_color(ams_chip[i], lv_color_hex(0x3A4245), 0);
        lv_obj_set_style_radius(ams_chip[i], 3, 0);
        ams_cht[i] = txt(ams_chip[i], "--", 0, 1, 52, 18, &ui_font_14, lv_color_hex(0xFFFFFF), LV_TEXT_ALIGN_CENTER);

        ams_tp[i] = txt(s_sub, "", 150, y + 5, 74, 16, &ui_font_14, C_DIM, LV_TEXT_ALIGN_RIGHT);
        ams_rm[i] = txt(s_sub, "--", 176, y + 20, 48, 20, &ui_font_16, C_GREEN, LV_TEXT_ALIGN_RIGHT);
        ams_ty[i] = NULL;
    }

    ams_info = txt(s_sub, "", 12, 246, 216, 18, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
    sub_footer("上一台", "下一台", "OK 返回");   /* 上下换台，OK 返回 */
    ams_update();
}

bool ui_s1_hint_on(void) { return s1_hint_on; }

void ui_s1_hint(const char *t)
{
    if (!s1_hint) return;
    if (t && t[0]) {
        s1_hint_on = true;
        lv_label_set_text(s1_hint, t);
        lv_obj_clear_flag(s1_hint, LV_OBJ_FLAG_HIDDEN);
        if (s1_model) lv_obj_add_flag(s1_model, LV_OBJ_FLAG_HIDDEN);
    } else {
        s1_hint_on = false;
        lv_label_set_text(s1_hint, "");
        lv_obj_add_flag(s1_hint, LV_OBJ_FLAG_HIDDEN);
        if (s1_model) lv_obj_clear_flag(s1_model, LV_OBJ_FLAG_HIDDEN);
    }
}

int  ui_s3_count(void) { return s3_rows; }

int  ui_s3_unit(int sel)
{
    if (sel < 0) return -1;
    int u = s3_win + sel;
    return (u < s3_rows) ? u : (s3_rows > 0 ? s3_rows - 1 : -1);
}

void ui_s3_select(int idx)
{
    s3_sel = idx;
    if (idx < 0) { lv_obj_add_flag(s3_hl, LV_OBJ_FLAG_HIDDEN); ui_footer_set(2, "上页", "下页", ui_s3_count() > 0 ? "OK 进入" : "--"); return; }
    if (idx >= s3_rows) idx = 0;
    if (idx < s3_win) s3_win = idx;
    if (idx > s3_win + 2) s3_win = idx - 2;
    printer_state_t cs; bambu_state_get(&cs);
    ui_update(&cs);                       /* 重排窗口内容/高亮 */
    return;
    ui_footer_set(2, "上一台", "下一台", "OK 进入");
}

void ui_open_ams_unit(int unit)
{
    printer_state_t st; bambu_state_get(&st);
    ui_s3_select(-1);
    s_subk = SUB_AMS;
    s_ams_unit = 0;
    s_ams_slot = 0;
    if (unit < 0 || st.ams_cnt <= 0) s_ams_ext = true;
    else {
        if (unit >= st.ams_cnt) unit = st.ams_cnt - 1;
        s_ams_ext = false;
        s_ams_unit = unit;
    }
    ams_build();
}

void ui_open_ams(void)
{
    ui_open_ams_unit(0);
}

void ui_ams_move(int dir)
{
    printer_state_t st; bambu_state_get(&st);
    int n = st.ams_cnt + (st.ext_exist ? 1 : 0);
    if (n <= 0) return;
    int cur = s_ams_ext ? st.ams_cnt : s_ams_unit;
    cur = (cur + dir + n) % n;
    if (cur >= st.ams_cnt) { s_ams_ext = true; s_ams_unit = st.ams_cnt; }
    else { s_ams_ext = false; s_ams_unit = cur; }
    ams_build();
}

void ui_open_printer(void)
{
    printer_state_t st; bambu_state_get(&st);
    sub_begin("打印机");
    char b[96];
    const cfg_t *c = cfg_get();
    snprintf(b, sizeof(b), "IP  %s", c->host);
    txt(s_sub, b, 12, 56, 216, 22, &ui_font_16, C_TEXT, LV_TEXT_ALIGN_LEFT);
    snprintf(b, sizeof(b), "SN  %s", c->serial);
    txt(s_sub, b, 12, 84, 216, 22, &ui_font_16, C_TEXT, LV_TEXT_ALIGN_LEFT);
    snprintf(b, sizeof(b), "机型 %s", (st.model[0] && strcmp(st.model, "通用")) ? st.model : cfg_model_name());
    txt(s_sub, b, 12, 112, 216, 22, &ui_font_16, C_TEAL, LV_TEXT_ALIGN_LEFT);
    const char *ss = st.connected ? "同步中" : "离线";
    if (st.valid) {
        if (!strcmp(st.gcode_state, "RUNNING")) ss = "打印中";
        else if (!strcmp(st.gcode_state, "PAUSE")) ss = "已暂停";
        else if (!strcmp(st.gcode_state, "FINISH")) ss = "已完成";
        else if (!strcmp(st.gcode_state, "PREPARE")) ss = "准备中";
        else ss = "空闲";
    }
    snprintf(b, sizeof(b), "状态 %s", ss);
    txt(s_sub, b, 12, 140, 216, 22, &ui_font_16, state_color(&st), LV_TEXT_ALIGN_LEFT);
    sub_hint("长按 OK 选择打印机");
    sub_footer("--", "--", "OK 返回");
    s_subk = SUB_PRINTER;
}

static lv_obj_t *s_wifi_st;

void ui_wifi_status(const char *s)
{
    if (s_wifi_st) lv_label_set_text(s_wifi_st, s);
}

void ui_s5_tip(const char *s)
{
    if (s5_tip) lv_label_set_text(s5_tip, s);
}

void ui_open_wifi(void)
{
    s_subk = SUB_WIFI;
    char b[64];
    sub_begin("WiFi 信息");
    const cfg_t *c = cfg_get();
    txt(s_sub, "网络", 12, 54, 70, 24, &ui_font_16, C_DIM, LV_TEXT_ALIGN_LEFT);
    txt(s_sub, c->ssid, 76, 54, 156, 24, &ui_font_16, C_TEAL, LV_TEXT_ALIGN_RIGHT);
    snprintf(b, sizeof(b), "%d dBm", bambu_rssi());
    txt(s_sub, "信号", 12, 84, 70, 24, &ui_font_16, C_DIM, LV_TEXT_ALIGN_LEFT);
    txt(s_sub, b, 76, 84, 156, 24, &ui_font_16, C_TEXT, LV_TEXT_ALIGN_RIGHT);
    const char *ip = bambu_ip();
    txt(s_sub, "设备 IP", 12, 114, 80, 24, &ui_font_16, C_DIM, LV_TEXT_ALIGN_LEFT);
    txt(s_sub, ip[0] ? ip : "--", 90, 114, 142, 24, &ui_font_16, C_TEXT, LV_TEXT_ALIGN_RIGHT);
    txt(s_sub, "打印机", 12, 144, 80, 24, &ui_font_16, C_DIM, LV_TEXT_ALIGN_LEFT);
    txt(s_sub, c->host, 90, 144, 142, 24, &ui_font_16, C_TEXT, LV_TEXT_ALIGN_RIGHT);
    txt(s_sub, "机型", 12, 174, 80, 24, &ui_font_16, C_DIM, LV_TEXT_ALIGN_LEFT);
    { printer_state_t st0; bambu_state_get(&st0);
      txt(s_sub, (st0.model[0] && strcmp(st0.model, "通用")) ? st0.model : cfg_model_name(),
          90, 174, 142, 24, &ui_font_16, C_TEXT, LV_TEXT_ALIGN_RIGHT); }
    s_wifi_st = txt(s_sub, "--", 12, 200, 216, 18, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
    sub_hint("长按 OK 重置网络");
    sub_footer("--", "--", "OK 返回");
}

void ui_bright_value(int pct)
{
    s5_bright_pct = pct;
    if (br_pct) {
        char b[12]; snprintf(b, sizeof(b), "%d%%", pct);
        lv_label_set_text(br_pct, b);
    }
}

void ui_open_bright(int pct)
{
    s_subk = SUB_BRIGHT;
    sub_begin("屏幕亮度");
    br_pct = txt(s_sub, "--", 0, 70, 240, 80, &ui_font_40, C_GREEN, LV_TEXT_ALIGN_CENTER);
    txt(s_sub, "UP 调暗 / DOWN 调亮", 12, 170, 216, 24, &ui_font_16, C_DIM, LV_TEXT_ALIGN_CENTER);
    txt(s_sub, "最低 10%，最高 100%", 12, 198, 216, 20, &ui_font_14, C_DIM, LV_TEXT_ALIGN_CENTER);
    sub_hint("调好后按 OK 返回");
    sub_footer("调暗", "调亮", "OK 返回");
    ui_bright_value(pct);
}

/* ---------------- 云端设备选择子页 ---------------- */
static void dev_hl_place(void)
{
    if (!dev_hl) return;
    lv_obj_set_pos(dev_hl, 8, 54 + s_dev_i * 52);
}

void ui_open_devices(void)
{
    s_subk = SUB_DEVICE;
    sub_begin("选择打印机");

    int n = cloud_dev_count();
    s_dev_shown = n;
    int cur = cloud_dev_current();
    s_dev_i = (cur >= 0) ? cur : 0;

    for (int i = 0; i < CLOUD_DEV_MAX; i++) dev_rows[i] = NULL;

    for (int i = 0; i < n && i < CLOUD_DEV_MAX; i++) {
        int y = 54 + i * 52;
        dev_rows[i] = box(s_sub, 8, y, 224, 46, C_LINE, 8);
        const char *nm = cloud_dev_name(i);
        const char *md = cloud_dev_model(i);
        const char *id = cloud_dev_id(i);
        txt(s_sub, nm[0] ? nm : id, 16, y + 4, 176, 24, &ui_font_16,
            (i == cur) ? C_GREEN : C_TEXT, LV_TEXT_ALIGN_LEFT);
        txt(s_sub, md[0] ? md : "拓竹打印机", 16, y + 26, 176, 18, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
        if (i == cur) txt(s_sub, "当前", 176, y + 4, 40, 20, &ui_font_14, C_GREEN, LV_TEXT_ALIGN_RIGHT);
    }
    if (n == 0) {
        bool bad = cloud_bind_failed() && !cloud_bind_working();
        s_dev_state_shown = bad ? 1 : 0;
        txt(s_sub, bad ? "拉取失败 · 长按 OK 重试" : "正在拉取账号下的打印机…",
            12, 116, 216, 24, &ui_font_16, C_ORANGE, LV_TEXT_ALIGN_CENTER);
        txt(s_sub, bad ? "检查网络后长按 OK 重试 / 短按返回" : "请稍候 · 短按 OK 返回",
            12, 140, 216, 18, &ui_font_14, C_DIM, LV_TEXT_ALIGN_CENTER);
    }

    dev_hl = lv_obj_create(s_sub);
    if (!dev_hl) return;
    lv_obj_remove_style_all(dev_hl);
    lv_obj_set_size(dev_hl, 224, 46);
    lv_obj_set_style_border_color(dev_hl, C_GREEN, 0);
    lv_obj_set_style_border_width(dev_hl, 2, 0);
    lv_obj_set_style_radius(dev_hl, 8, 0);
    lv_obj_set_style_bg_opa(dev_hl, LV_OPA_TRANSP, 0);
    if (n == 0) lv_obj_add_flag(dev_hl, LV_OBJ_FLAG_HIDDEN);
    else dev_hl_place();

    sub_footer("短按 返回", n ? "上下选" : "--", n ? "长按 确认" : "长按 重试");
}

void ui_dev_move(int dir)
{
    int n = cloud_dev_count();
    if (n <= 0) return;
    s_dev_i = (s_dev_i + dir + n) % n;
    dev_hl_place();
}

int ui_dev_index(void) { return s_dev_i; }

void ui_dev_tick(void)
{
    if (s_subk != SUB_DEVICE) return;
    if (cloud_dev_count() != s_dev_shown) { ui_open_devices(); return; }
    if (cloud_dev_count() == 0) {
        int stt = (cloud_bind_failed() && !cloud_bind_working()) ? 1 : 0;
        if (stt != s_dev_state_shown) ui_open_devices();
    }
}

void ui_open_cloud(void)
{
    s_subk = SUB_CLOUD;
    sub_begin("拓竹云 · 只读");
    s_cloud_st = txt(s_sub, cloud_status(), 12, 50, 216, 22, &ui_font_16,
                     cloud_online() ? C_GREEN : C_ORANGE, LV_TEXT_ALIGN_LEFT);
    txt(s_sub, "① 手机连热点", 12, 78, 216, 18, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
    txt(s_sub, wifi_setup_ap_ssid(), 12, 97, 216, 22, &ui_font_16, C_TEXT, LV_TEXT_ALIGN_LEFT);
    txt(s_sub, "② 浏览器打开", 12, 122, 216, 18, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
    txt(s_sub, "192.168.4.1", 12, 140, 216, 28, &ui_font_24, C_GREEN, LV_TEXT_ALIGN_LEFT);
    const char *ip = bambu_ip();
    if (ip[0]) {   /* 配网完成后手机已被切回家里的 WiFi：同一网段直接访问面板 IP */
        txt(s_sub, "已连同一 WiFi：", 12, 170, 100, 18, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
        txt(s_sub, ip, 116, 170, 112, 18, &ui_font_14, C_GREEN, LV_TEXT_ALIGN_LEFT);
    }
    txt(s_sub, "手机号 + 验证码 · 只读同步", 12, 196, 216, 18, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
    sub_hint("长按 OK 刷新状态");
    sub_footer("短按 退出", "--", "长按 刷新");
}

void ui_s5_tip_color(int orange)
{
    if (s5_tip) lv_obj_set_style_text_color(s5_tip, orange ? C_ORANGE : C_DIM, 0);
}

void ui_open_cloudcfg(void)
{
    s_subk = SUB_CLOUDCFG;
    char b[64];
    sub_begin("云账号");
    const cfg_t *c = cfg_get();
    txt(s_sub, "账号", 12, 54, 76, 24, &ui_font_16, C_DIM, LV_TEXT_ALIGN_LEFT);
    if (c->cloud_uid[0]) {
        const char *u = c->cloud_uid; int n = (int)strlen(u);
        snprintf(b, sizeof(b), "已登录 · …%s", n > 4 ? u + n - 4 : u);
    } else snprintf(b, sizeof(b), "未登录");
    txt(s_sub, b, 96, 54, 136, 24, &ui_font_14, c->cloud_uid[0] ? C_GREEN : C_ORANGE, LV_TEXT_ALIGN_RIGHT);
    txt(s_sub, "打印机", 12, 88, 76, 24, &ui_font_16, C_DIM, LV_TEXT_ALIGN_LEFT);
    int cur = cloud_dev_current();
    txt(s_sub, (cur >= 0 && cloud_dev_name(cur)[0]) ? cloud_dev_name(cur) : "--",
        90, 88, 142, 24, &ui_font_16, C_TEAL, LV_TEXT_ALIGN_RIGHT);
    txt(s_sub, "账号设备", 12, 122, 96, 24, &ui_font_16, C_DIM, LV_TEXT_ALIGN_LEFT);
    snprintf(b, sizeof(b), "%d 台", cloud_dev_count());
    txt(s_sub, b, 120, 122, 112, 24, &ui_font_16, C_TEAL, LV_TEXT_ALIGN_RIGHT);
    txt(s_sub, "凭据保留，登录成功才替换", 12, 186, 216, 18, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
    sub_hint("长按 OK 换账号登录");
    sub_footer("--", "--", "OK 返回");
}


/* ---------------- 开机页：关于页版，3 秒或任意键进入 ---------------------------- */
static lv_obj_t *s_splash;

void ui_splash_show(void)
{
    ui_splash_hide();
    lv_obj_t *p = lv_obj_create(lv_layer_top());
    if (!p) return;
    lv_obj_remove_style_all(p);
    lv_obj_set_pos(p, 0, 0);
    lv_obj_set_size(p, 240, 320);
    lv_obj_set_style_bg_color(p, C_BG, 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);

    txt(p, "喵喵拓竹伴侣", 12, 92, 216, 36, &ui_font_30, C_TEXT, LV_TEXT_ALIGN_CENTER);
    txt(p, FW_VER, 12, 138, 216, 30, &ui_font_28, C_GREEN, LV_TEXT_ALIGN_CENTER);

    lv_obj_t *ln = lv_obj_create(p);
    lv_obj_remove_style_all(ln);
    lv_obj_set_pos(ln, 76, 180);
    lv_obj_set_size(ln, 88, 2);
    lv_obj_set_style_bg_color(ln, C_LINE, 0);
    lv_obj_set_style_bg_opa(ln, LV_OPA_COVER, 0);

    txt(p, "AI Passport · ESP32-C3", 12, 192, 216, 20, &ui_font_14, C_DIM, LV_TEXT_ALIGN_CENTER);
    txt(p, "老猫出品", 12, 214, 216, 20, &ui_font_14, C_DIM, LV_TEXT_ALIGN_CENTER);
    txt(p, "按任意键进入", 12, 268, 216, 20, &ui_font_14, C_ORANGE, LV_TEXT_ALIGN_CENTER);
    s_splash = p;
}

void ui_splash_hide(void)
{
    if (s_splash) { lv_obj_del(s_splash); s_splash = NULL; }
}

void ui_open_about(void)
{
    s_subk = SUB_ABOUT;
    sub_begin("关于");
    txt(s_sub, "喵喵拓竹伴侣", 12, 66, 216, 30, &ui_font_24, C_TEXT, LV_TEXT_ALIGN_CENTER);
    txt(s_sub, FW_VER, 12, 100, 216, 24, &ui_font_16, C_GREEN, LV_TEXT_ALIGN_CENTER);
    txt(s_sub, "老猫出品", 12, 130, 216, 24, &ui_font_16, C_DIM, LV_TEXT_ALIGN_CENTER);
    txt(s_sub, "AI Passport · ESP32-C3", 12, 176, 216, 20, &ui_font_14, C_DIM, LV_TEXT_ALIGN_CENTER);
    txt(s_sub, "C3 · 240x320 · 三键", 12, 194, 216, 20, &ui_font_14, C_DIM, LV_TEXT_ALIGN_CENTER);
    txt(s_sub, "按 OK 返回", 12, 224, 216, 18, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
    sub_footer("--", "--", "OK 返回");
}


/* ================= 打印机添加向导 ================= */
static lv_obj_t *wz_opt[5], *wz_hl2;

/* ---------------- 打印机适配向导（3 步：扫描 → 访问码 → 确认） ---------------- */
static char w_ip[4][20];
static int  w_cnt, w_sel;
static bool w_scanning;
static char w_sn[24];

void ui_wiz_begin_scan(void)
{
    w_cnt = 0; w_sel = 0; w_scanning = true; w_sn[0] = 0;
    ui_wiz_show(0, "");
}

void ui_wiz_scan_done(const char *const *ips, int n)
{
    w_cnt = n > 4 ? 4 : n;
    w_sel = 0;
    for (int i = 0; i < w_cnt; i++) snprintf(w_ip[i], sizeof(w_ip[i]), "%s", ips[i]);
    w_scanning = false;
    ui_wiz_show(0, "");
}

void ui_wiz_sel_move(int d)
{
    if (!w_cnt) return;
    w_sel = (w_sel + d + w_cnt) % w_cnt;
    ui_wiz_show(0, "");
}

const char *ui_wiz_ip(void) { return w_cnt ? w_ip[w_sel] : ""; }
int ui_wiz_count(void) { return w_cnt; }
void ui_wiz_set_sn(const char *sn) { snprintf(w_sn, sizeof(w_sn), "%s", sn ? sn : ""); }
const char *ui_wiz_sn(void) { return w_sn; }

void ui_open_wiz(void)
{
    s_subk = SUB_WIZ;
    w_cnt = 0; w_sel = 0; w_scanning = true; w_sn[0] = 0;
    ui_wiz_show(0, "");
}

void ui_wiz_show(int step, const char *status)
{
    char b[96];
    wz_opt[0] = wz_opt[1] = wz_opt[2] = wz_opt[3] = wz_opt[4] = NULL;
    wz_hl2 = NULL;

    if (step == 0) {
        sub_begin("添加打印机 1/3");
        if (w_scanning) {
            txt(s_sub, "正在搜索同一网段…", 12, 70, 216, 26, &ui_font_16, C_TEXT, LV_TEXT_ALIGN_LEFT);
            txt(s_sub, "过 8883 端口找拓竹打印机，约 10 秒", 12, 100, 216, 40, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
            sub_footer("UP 退出", "--", "OK 重扫");
        } else if (w_cnt == 0) {
            txt(s_sub, "没找到打印机", 12, 70, 216, 26, &ui_font_16, C_ORANGE, LV_TEXT_ALIGN_LEFT);
            txt(s_sub, "请确认打印机已开机、联网，\n且与面板在同一网段", 12, 100, 216, 60, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
            sub_footer("--", "--", "OK 重扫");
        } else {
            txt(s_sub, "找到这些拓竹设备", 12, 50, 216, 22, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
            for (int i = 0; i < w_cnt; i++) {
                int y = 74 + i * 44;
                box(s_sub, 8, y, 224, 38, C_LINE, 6);
                wz_opt[i] = txt(s_sub, w_ip[i], 16, y + 8, 208, 26, &ui_font_24, C_TEXT, LV_TEXT_ALIGN_LEFT);
            }
            wz_hl2 = lv_obj_create(s_sub);
            lv_obj_remove_style_all(wz_hl2);
            lv_obj_set_size(wz_hl2, 224, 40);
            lv_obj_set_style_border_color(wz_hl2, C_GREEN, 0);
            lv_obj_set_style_border_width(wz_hl2, 2, 0);
            lv_obj_set_style_radius(wz_hl2, 6, 0);
            lv_obj_set_style_bg_opa(wz_hl2, LV_OPA_TRANSP, 0);
            lv_obj_set_pos(wz_hl2, 8, 74 + w_sel * 44);
            txt(s_sub, "选中后按 OK 录入访问码", 12, 236, 216, 20, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
            sub_footer("上选", "下选", "OK 下一步");
        }
    } else if (step == 1) {
        sub_begin("添加打印机 2/3");
        txt(s_sub, "目标打印机", 12, 50, 216, 18, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
        txt(s_sub, w_ip[w_sel], 12, 66, 216, 28, &ui_font_24, C_TEAL, LV_TEXT_ALIGN_LEFT);
        txt(s_sub, "手机连热点后打开", 12, 96, 216, 18, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
        txt(s_sub, "http://192.168.4.1", 12, 112, 216, 22, &ui_font_16, C_GREEN, LV_TEXT_ALIGN_LEFT);
        snprintf(b, sizeof(b), "热点 %s", wifi_setup_ap_ssid());
        txt(s_sub, b, 12, 134, 216, 18, &ui_font_14, C_TEXT, LV_TEXT_ALIGN_LEFT);
        lv_obj_t *qr = lv_qrcode_create(s_sub, 88, C_TEXT, C_BG);
        lv_obj_set_pos(qr, 8, 158);
        lv_qrcode_update(qr, "http://192.168.4.1", strlen("http://192.168.4.1"));
        txt(s_sub, "只填访问码", 104, 158, 128, 22, &ui_font_16, C_TEXT, LV_TEXT_ALIGN_LEFT);
        txt(s_sub, "共 8 位", 104, 180, 128, 22, &ui_font_16, C_ORANGE, LV_TEXT_ALIGN_LEFT);
        txt(s_sub, "打印机屏幕", 104, 204, 128, 18, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
        txt(s_sub, "设置 → 局域网", 104, 222, 128, 18, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
        wz_status = txt(s_sub, "填完自动读序列号", 12, 254, 216, 18, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
        sub_footer("上一步", "--", "OK 刷新");
    } else {
        sub_begin("添加打印机 3/3");
        txt(s_sub, "确认信息", 12, 50, 216, 20, &ui_font_14, C_DIM, LV_TEXT_ALIGN_LEFT);
        snprintf(b, sizeof(b), "IP  %s", w_ip[w_sel]);
        txt(s_sub, b, 12, 74, 216, 22, &ui_font_16, C_TEXT, LV_TEXT_ALIGN_LEFT);
        snprintf(b, sizeof(b), "SN  %s", w_sn);
        txt(s_sub, b, 12, 100, 216, 22, &ui_font_16, C_TEXT, LV_TEXT_ALIGN_LEFT);
        snprintf(b, sizeof(b), "机型 %s", cfg_model_from_sn(w_sn));
        txt(s_sub, b, 12, 126, 216, 22, &ui_font_16, C_TEAL, LV_TEXT_ALIGN_LEFT);
        wz_status = txt(s_sub, status && status[0] ? status : "序列号已自动识别，按 OK 保存",
                        12, 166, 216, 60, &ui_font_14, C_GREEN, LV_TEXT_ALIGN_LEFT);
        sub_footer("上一步", "--", "OK 保存");
    }
}

void ui_init(void)
{
    build_setup();
    build_s1();
    build_s2();
    build_s3();
    build_s4();
    build_s6();
    build_s5();
    lv_obj_add_flag(s_setup, LV_OBJ_FLAG_HIDDEN);
    for (int i = 1; i < UI_PAGES; i++) lv_obj_add_flag(s_pages[i], LV_OBJ_FLAG_HIDDEN);
    s_cur = 0;
#if DEBUG_TEST
    {   /* 色块 + 默认字体自检 */
        lv_obj_t *t = lv_obj_create(s_pages[0]);
        lv_obj_remove_style_all(t);
        lv_obj_set_size(t, 240, 320);
        lv_obj_set_pos(t, 0, 0);
        const uint32_t cols[4] = {0xFF0000, 0x00FF00, 0x0000FF, 0xFFFFFF};
        for (int i = 0; i < 4; i++) {
            lv_obj_t *r = lv_obj_create(t);
            lv_obj_remove_style_all(r);
            lv_obj_set_pos(r, i * 40, 60);
            lv_obj_set_size(r, 36, 36);
            lv_obj_set_style_bg_color(r, lv_color_hex(cols[i]), 0);
            lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
        }
        lv_obj_t *l = lv_label_create(t);
        lv_label_set_text(l, "HELLO 123");
        lv_obj_set_pos(l, 10, 120);
        lv_obj_set_style_text_color(l, lv_color_hex(0xFFFFFF), 0);
        lv_obj_t *l2 = lv_label_create(t);
        lv_label_set_text(l2, "中文测试");
        lv_obj_set_pos(l2, 10, 150);
        lv_obj_set_style_text_font(l2, &ui_font_16, 0);
        lv_obj_set_style_text_color(l2, lv_color_hex(0xFFFFFF), 0);
    }
#endif
    ESP_LOGI(TAG, "ui built");
}

void ui_show_page(int idx)
{
    if (idx < 0) idx = UI_PAGES - 1;
    if (idx >= UI_PAGES) idx = 0;
    if (idx == s_cur) return;
    for (int i = 0; i < 3; i++) lv_label_set_text(s_ft[idx][i], s_ft_def[idx][i]);
    lv_obj_add_flag(s_pages[s_cur], LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_pages[idx], LV_OBJ_FLAG_HIDDEN);
    s_cur = idx;
}

int ui_page(void) { return s_cur; }

void ui_footer_set(int page, const char *a, const char *b, const char *c)
{
    if (page < 0 || page >= UI_PAGES || !s_ft[page][0]) return;
    const char *t[3] = { a, b, c };
    for (int i = 0; i < 3; i++) if (t[i]) lv_label_set_text(s_ft[page][i], t[i]);
}

void ui_menu_ensure(void)
{
    if (!s5_hl || s_menu_ui < 0) return;
    if (!lv_obj_has_flag(s5_hl, LV_OBJ_FLAG_HIDDEN)) return;
    ui_menu_select(s_menu_ui);
}

void ui_menu_select(int idx)
{
    s_menu_ui = idx;
    if (!s5_hl) return;
    if (idx < 0) {
        lv_obj_add_flag(s5_hl, LV_OBJ_FLAG_HIDDEN);
        ui_footer_set(5, "上页", "下页", "OK 菜单");
        return;
    }
    if (idx > 4) idx = 0;
    lv_obj_set_pos(s5_hl, 12, 65 + idx * 36);   /* 文字正下方，留 10px 到底边 */
    lv_obj_clear_flag(s5_hl, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s5_hl);
    ui_footer_set(5, "上一条", "下一条", "OK 进入");
    switch (idx) {
    case 0: ui_s5_tip("短按进入 WiFi · 长按回首页"); break;
    case 1: ui_s5_tip("短按进入打印机 · 长按回首页"); break;
    case 2: ui_s5_tip("短按看云账号 · 长按登录"); break;
    case 3: ui_s5_tip("短按进入亮度 · 长按回首页"); break;
    default: ui_s5_tip("短按进入关于 · 长按回首页"); break;
    }
    ui_s5_tip_color(1);
}

/* stg_cur 阶段 -> 中文（拓竹/Orca 的 stage 编号） */
static const char *stage_name(int s)
{
    switch (s) {
    case 1:  return "调平中";
    case 2:  return "预热中";
    case 3:  return "回零中";
    case 4:  return "换料中";
    case 5:  return "等待中";
    case 6:  return "用户暂停";
    case 7:  return "断料暂停";
    case 8:  return "堆料暂停";
    case 9:  return "炒面暂停";
    case 10: return "AMS掉线";
    case 11: return "堵头暂停";
    case 12: return "挤出校准";
    case 13: return "扫描热床";
    case 14: return "首层检测";
    case 15: return "识别热床";
    case 16: return "激光校准";
    case 17: return "回零中";
    case 18: return "清洁喷嘴";
    case 19: return "检查喷嘴";
    case 20: return "冷却中";
    case 29: return "冷却中";
    case 30: return "换料中";
    default: return NULL;
    }
}

/* 打印状态配色：深底上用高明度色，保证对比度（均 ≥ 4.5:1）
   绿=正常打印  琥珀=加热  蓝=机械动作  紫=换料  黄=人为暂停
   橙红系=异常暂停（断料/堆料/炒面/AMS/堵头）  青=完成  红=失败
   返回 0 = 该阶段未定义颜色，由调用方按 gcode_state 兜底 */
static uint32_t stage_rgb(int s)
{
    switch (s) {
    case 0:  return 0x4ADE80;                 /* 正常打印（stg_cur 常为 0） */
    case 2:  return 0xFFC46B;                 /* 预热/热床加热 */
    case 4:
    case 30: return 0xC4A5FF;                 /* 换料 */
    case 20:
    case 29: return 0x8FB8FF;                 /* 冷却 */
    case 6:  return 0xFFD166;                 /* 用户暂停 */
    case 7:  return 0xFFA24D;                 /* 断料 */
    case 8:  return 0xFF8A5C;                 /* 堆料 */
    case 9:  return 0xFF6B81;                 /* 炒面 */
    case 10: return 0xE879F9;                 /* AMS 掉线 */
    case 11: return 0xFF5C5C;                 /* 堵头 */
    case 1: case 3: case 5: case 12: case 13: case 14:
    case 15: case 16: case 17: case 18: case 19:
        return 0x7DD3FC;                      /* 调平/回零/校准/检测 */
    default: return 0;                        /* 未定义阶段 */
    }
}

static lv_color_t state_color(const printer_state_t *st)
{
    if (!st->valid) return lv_color_hex(0x8C9A9E);
    const char *g = st->gcode_state;

    if (!strcmp(g, "FAILED")) return lv_color_hex(0xFF6B6B);
    if (!strcmp(g, "FINISH")) return lv_color_hex(0x5EEAD4);
    if (!strcmp(g, "PAUSE")) {
        uint32_t c = stage_rgb(st->stg_cur);
        if (c) return lv_color_hex(c);
        return st->print_error ? lv_color_hex(0xFF7A6B) : lv_color_hex(0xFFD166);
    }
    if (!strcmp(g, "PREPARE") || !strcmp(g, "RUNNING")) {
        uint32_t c = stage_rgb(st->stg_cur);
        if (c) return lv_color_hex(c);
        /* 阶段未知/未定义：打印中兜底绿，准备中兜底天蓝，绝不落灰 */
        return !strcmp(g, "RUNNING") ? lv_color_hex(0x4ADE80) : lv_color_hex(0x7DD3FC);
    }
    return lv_color_hex(0x8C9A9E);            /* 空闲 */
}

/* 标题：状态 + 具体阶段（实时） */
static const char *state_name(const printer_state_t *st)
{
    if (!st->valid) return "离线";
    const char *g = st->gcode_state;

    if (!strcmp(g, "FAILED")) return "打印失败";
    if (!strcmp(g, "FINISH")) return "已完成";

    if (!strcmp(g, "PAUSE")) {
        const char *sn = stage_name(st->stg_cur);
        if (sn) return sn;
        return st->print_error ? "异常暂停" : "已暂停";
    }
    if (!strcmp(g, "PREPARE")) {
        if (st->stg_cur == 2 && st->bed_tgt > st->bed + 2.5f) return "热床加热";
        const char *sn = stage_name(st->stg_cur);
        return sn ? sn : "准备中";
    }
    if (!strcmp(g, "RUNNING")) {
        const char *sn = stage_name(st->stg_cur);
        if (sn) return sn;
        return "打印中";
    }
    return "空闲";
}

static void s2_row_set(int i, const char *lab, const char *val)
{
    if (i < 0 || i > 3) return;
    lv_obj_clear_flag(s2_rbox[i], LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s2_row[i][0], LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s2_row[i][1], LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(s2_row[i][0], lab);
    lv_label_set_text(s2_row[i][1], val);
}

static void s2_row_hide(int i)
{
    if (i < 0 || i > 3) return;
    lv_obj_add_flag(s2_rbox[i], LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s2_row[i][0], LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s2_row[i][1], LV_OBJ_FLAG_HIDDEN);
}

void ui_battery(int pct)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    lv_color_t c = (pct <= 15) ? C_RED : (pct <= 35 ? C_ORANGE : C_GREEN);
    for (int i = 0; i < bat_n; i++) {
        if (!bat_fill[i] || !bat_txt[i]) continue;
        lv_obj_set_width(bat_fill[i], pct * 14 / 100 + (pct ? 1 : 0));
        lv_obj_set_style_bg_color(bat_fill[i], c, 0);
        char t[16];
        snprintf(t, sizeof(t), "%d%%", pct);
        lv_label_set_text(bat_txt[i], t);
        lv_obj_set_style_text_color(bat_txt[i], c, 0);
    }
}

void ui_update(const printer_state_t *st)
{
    char b[72];

    lv_label_set_text(s1_title, state_name(st));
    lv_obj_set_style_text_color(s1_title, state_color(st), 0);

    int pct = st->mc_percent >= 0 ? st->mc_percent : 0;
    if (pct > 100) pct = 100;
    lv_arc_set_angles(s1_arc, 0, (int16_t)(pct * 360 / 100));
    snprintf(b, sizeof(b), "%d%%", pct);
    lv_label_set_text(s1_pct, b);

    if (st->mc_remaining > 0) {
        snprintf(b, sizeof(b), "剩余 %dh%02d", st->mc_remaining / 60, st->mc_remaining % 60);
    } else if (!st->valid)            snprintf(b, sizeof(b), "离线");
    else if (!strcmp(st->gcode_state, "FINISH")) snprintf(b, sizeof(b), "已结束");
    else if (!strcmp(st->gcode_state, "FAILED")) snprintf(b, sizeof(b), "已失败");
    else if (!strcmp(st->gcode_state, "RUNNING")) snprintf(b, sizeof(b), "剩余 --");
    else snprintf(b, sizeof(b), "待机");
    lv_label_set_text(s1_rest, b);

    if (st->nozzle >= 0) snprintf(b, sizeof(b), "%.0f°", st->nozzle); else snprintf(b, sizeof(b), "--");
    lv_label_set_text(s1_nz, b);
    if (st->bed >= 0) snprintf(b, sizeof(b), "%.0f°", st->bed); else snprintf(b, sizeof(b), "--");
    lv_label_set_text(s1_bd, b);

    if (st->total_layer > 0) {
        if (st->speed_pct >= 0)        snprintf(b, sizeof(b), "层 %d/%d · 速度 %d%%", st->layer, st->total_layer, st->speed_pct);
        else if (st->print_speed > 0)  snprintf(b, sizeof(b), "层 %d/%d · %dmm/s", st->layer, st->total_layer, st->print_speed);
        else                           snprintf(b, sizeof(b), "层 %d/%d · 速度 --", st->layer, st->total_layer);
    } else {
        if (st->speed_pct >= 0)        snprintf(b, sizeof(b), "空闲 · 速度 %d%%", st->speed_pct);
        else if (st->print_speed > 0)  snprintf(b, sizeof(b), "空闲 · %dmm/s", st->print_speed);
        else                           snprintf(b, sizeof(b), "空闲 · 速度 --");
    }
    lv_label_set_text(s1_meta, b);

    {   /* 打印模型名（subtask / gcode），不是打印机机型 */
        char job[48];
        const char *src = st->subtask;
        const char *base = src;
        const char *sl = strrchr(src, '/');
        if (sl && sl[1]) base = sl + 1;
        snprintf(job, sizeof(job), "%s", base);
        char *dot = strrchr(job, '.');
        if (dot) *dot = 0;
        if (!job[0]) snprintf(b, sizeof(b), "任务 --");
        else {
            /* 216px 宽、14px 字：约 15 个全角字，超出截断加 .. */
            int n = 0; char *cut = NULL;
            for (char *q = job; *q; q++) {
                if ((*q & 0xC0) != 0x80 && ++n > 15) { cut = q; break; }
            }
            if (cut) { *cut = 0; strncat(job, "..", sizeof(job) - strlen(job) - 1); }
            snprintf(b, sizeof(b), "任务 %s", job);
        }
        lv_label_set_text(s1_model, b);
        if (s1_hint_on) lv_obj_add_flag(s1_model, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_clear_flag(s1_model, LV_OBJ_FLAG_HIDDEN);
    }

    /* 温度页：2x2 格子 */
    if (st->nozzle >= 0) snprintf(b, sizeof(b), "%.0f°", st->nozzle); else snprintf(b, sizeof(b), "--");
    lv_label_set_text(s2_v[0], b);
    if (st->bed >= 0) snprintf(b, sizeof(b), "%.0f°", st->bed); else snprintf(b, sizeof(b), "--");
    lv_label_set_text(s2_v[1], b);
    if (st->cap_chamber) snprintf(b, sizeof(b), "%.0f°", st->chamber); else snprintf(b, sizeof(b), "--");
    lv_label_set_text(s2_v[2], b);
    if (st->hotend >= 0) snprintf(b, sizeof(b), "%.0f°", st->hotend); else snprintf(b, sizeof(b), "--");
    lv_label_set_text(s2_v[3], b);

    if (st->nozzle_tgt >= 0) snprintf(b, sizeof(b), "目标 %.0f°C", st->nozzle_tgt); else snprintf(b, sizeof(b), "目标 --");
    lv_label_set_text(s2_tg[0], b);
    if (st->bed_tgt >= 0) snprintf(b, sizeof(b), "目标 %.0f°C", st->bed_tgt); else snprintf(b, sizeof(b), "目标 --");
    lv_label_set_text(s2_tg[1], b);

    /* 下方条目：按实际读到的 AMS 动态生成，不写死型号 */
    {
        int r = 0;
        if (st->ams_cnt <= 2) {                 /* 条目多时优先保 AMS，规格让位 */
            const char *nt = st->nozzle_type;
            if (!strncmp(nt, "stainless", 9)) nt = "SUS";
            else if (!strncmp(nt, "hardened_steel", 14)) nt = "HS";
            else if (!strncmp(nt, "tungsten_carbide", 16)) nt = "TC";
            else if (strlen(nt) > 10) nt = "other";
            snprintf(b, sizeof(b), "%.2fmm · %s", st->nozzle_dia >= 0 ? st->nozzle_dia : 0.4,
                     nt[0] ? nt : "--");
            s2_row_set(r++, "喷嘴规格", b);
        }
        for (int i = 0; i < st->ams_cnt && r < 4; i++) {
            const ams_unit_t *u = &st->ams[i];
            char lab[24];
            snprintf(lab, sizeof(lab), "AMS%d·%s", i + 1, ams_model_name(u, false));
            if (u->temp >= 0) {
                char hv[16] = "--";
                if (u->humidity_raw >= 0) snprintf(hv, sizeof(hv), "%d%%", u->humidity_raw);
                snprintf(b, sizeof(b), "%.1f°C  RH %s", u->temp, hv);
            } else snprintf(b, sizeof(b), "已识别 · 等待温度");
            s2_row_set(r++, lab, b);
        }
        if (st->ams_cnt < 4 && r < 4) {
            if (st->mat_min && st->mat_max)
                snprintf(b, sizeof(b), "%d–%d℃ / %d℃", st->mat_min, st->mat_max,
                         st->dry_temp ? st->dry_temp : 55);
            else snprintf(b, sizeof(b), "--");
            s2_row_set(r++, "材料/烘干", b);
        }
        for (; r < 4; r++) s2_row_hide(r);
    }

    {   /* S3 = AMS 设备列表：整体用量 / 烘干状态 / 温湿度 */
        int cnt = st->ams_cnt > 0 ? st->ams_cnt : 1;      /* 无 AMS 也占一行（外挂） */
        if (cnt > 4) cnt = 4;
        s3_rows = cnt;
        if (s3_win > cnt - 3) s3_win = cnt - 3;
        if (s3_win < 0) s3_win = 0;
        for (int i = 0; i < 3; i++) {
            int dev = s3_win + i;                          /* 窗口：第 dev 台放进第 i 张卡 */
            if (dev >= cnt) {
                lv_obj_add_flag(s3_box[i], LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(s3_name[i], LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(s3_pct[i], LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(s3_l2[i], LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(s3_l3[i], LV_OBJ_FLAG_HIDDEN);
                continue;
            }
            lv_obj_clear_flag(s3_box[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s3_name[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s3_pct[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s3_l2[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s3_l3[i], LV_OBJ_FLAG_HIDDEN);
            int y = 40 + i * 76;

            if (st->ams_cnt <= 0) {                       /* 无 AMS：外挂耗材 */
                lv_label_set_text(s3_name[i], "外挂耗材");
                if (st->ext_exist) {
                    snprintf(b, sizeof(b), st->ext_remain >= 0 ? "%d%%" : "--", st->ext_remain);
                    lv_label_set_text(s3_pct[i], b);
                    lv_obj_set_style_text_color(s3_pct[i], st->ext_remain >= 0 && st->ext_remain < 20 ? C_RED : C_GREEN, 0);
                    snprintf(b, sizeof(b), "%s · %s", st->ext_type, "机身外挂架");
                    lv_label_set_text(s3_l2[i], b);
                    snprintf(b, sizeof(b), st->ext_temp >= 0 ? "槽温 %.0f℃" : "", st->ext_temp);
                    lv_label_set_text(s3_l3[i], b);
                } else {
                    lv_label_set_text(s3_pct[i], "--");
                    lv_label_set_text(s3_l2[i], "未检测到外挂耗材");
                    lv_label_set_text(s3_l3[i], "");
                }
                continue;
            }

            const ams_unit_t *u = &st->ams[dev];
            snprintf(b, sizeof(b), "AMS%d · %s", dev + 1, ams_model_name(u, false));
            lv_label_set_text(s3_name[i], b);
            int sum = 0, n = 0, lo = 101;
            for (int k = 0; k < u->slot_cnt && k < AMS_SLOT_MAX; k++) {
                int r = u->slot[k].remain;
                if (r >= 0) { sum += r; n++; if (r < lo) lo = r; }
            }
            int avg = n ? sum / n : -1;
            if (avg >= 0) { snprintf(b, sizeof(b), "%d%%", avg); lv_label_set_text(s3_pct[i], b); }
            else lv_label_set_text(s3_pct[i], "--");
            lv_obj_set_style_text_color(s3_pct[i], avg < 0 ? C_DIM : (avg < 20 ? C_RED : (avg < 50 ? C_ORANGE : C_GREEN)), 0);
            snprintf(b, sizeof(b), "%d槽 · 低%d%% · %s",
                     u->slot_cnt, lo == 101 ? 0 : lo, u->dry_time > 0 ? "烘干" : "待烘");
            lv_label_set_text(s3_l2[i], b);
            if (u->dry_time > 0) lv_obj_set_style_text_color(s3_l2[i], C_ORANGE, 0);
            else lv_obj_set_style_text_color(s3_l2[i], C_DIM, 0);
            snprintf(b, sizeof(b), "RH %d%% · 腔温 %.0f℃", u->humidity_raw, u->temp);
            lv_label_set_text(s3_l3[i], b);
            (void)y;
        }
        if (s3_sel >= s3_rows) s3_sel = s3_rows - 1;
        if (s3_sel >= 0) {
            int hy = 40 + (s3_sel - s3_win) * 76;
            lv_obj_set_pos(s3_hl, 8, hy);
            lv_obj_clear_flag(s3_hl, LV_OBJ_FLAG_HIDDEN);
            lv_obj_scroll_to_view(s3_hl, LV_ANIM_OFF);
        }
    }

    if (s3_sel >= 0) ui_footer_set(2, "上一台", "下一台", "OK 进入");
    else ui_footer_set(2, "上页", "下页", st->ams_cnt > 0 ? "OK 进入" : "--");

    if (st->hms_code[0] || st->print_error) {
        lv_label_set_text(s4_head, "有活动告警");
        lv_obj_set_style_text_color(s4_head, C_RED, 0);
        lv_label_set_text(s4_code, st->hms_code[0] ? st->hms_code : "--");
        snprintf(b, sizeof(b), "错误码 %d", st->print_error);
        lv_label_set_text(s4_desc, b);
        lv_label_set_text(s4_sub, "请到打印机屏幕确认");
    } else {
        lv_label_set_text(s4_head, "当前无活动告警");
        lv_obj_set_style_text_color(s4_head, C_TEXT, 0);
        lv_label_set_text(s4_sub, "门磁 / 断料 正常");
        lv_label_set_text(s4_code, st->hms_code[0] ? st->hms_code : "--");
        lv_label_set_text(s4_desc, "无");
    }
    /* 网关通但打印机不通：路由器可能开了客户端隔离 */
    if (st->lan_isolated && st->print_error == 0) {
        lv_label_set_text(s4_sub, "疑似网络隔离 请查路由器");
        lv_obj_set_style_text_color(s4_sub, C_ORANGE, 0);
    } else {
        lv_obj_set_style_text_color(s4_sub, C_DIM, 0);
    }

    const cfg_t *c = cfg_get();
    snprintf(b, sizeof(b), "%s", c->ssid);
    lv_label_set_text(s5_val[0], b);
    /* 机型：优先云端回填 / 其次按云端 SN 推（开机立即可见，不必等 bind）/ 最后本地 SN */
    const char *mn = (st->model[0] && strcmp(st->model, "通用")) ? st->model : NULL;
    if (!mn && c->cloud_dev[0]) { const char *t = cfg_model_from_sn(c->cloud_dev); if (strcmp(t, "通用")) mn = t; }
    if (!mn) mn = cfg_model_name();
    snprintf(b, sizeof(b), "%s", mn);
    lv_label_set_text(s5_val[1], b);
    lv_label_set_text(s5_val[2], cloud_online() ? "已连接" : (cfg_cloud_ready() ? "已登录" : "未登录"));
    if (cfg_cloud_ready() && s1_hint_on) ui_s1_hint("");   /* 登录成功后首页提示要自己消失 */
    snprintf(b, sizeof(b), "%d%%", s5_bright_pct);
    lv_label_set_text(s5_val[3], b);
    lv_label_set_text(s5_val[4], FW_VER);

    /* ---- 运行详情（只读字段） ---- */
    if (s6_t[0]) {
        char v[48];
        if (st->speed_pct >= 0) snprintf(v, sizeof(v), "%d%%", st->speed_pct);
        else if (st->print_speed > 0) snprintf(v, sizeof(v), "%dmm/s", st->print_speed);
        else snprintf(v, sizeof(v), "--");
        lv_label_set_text(s6_t[0], v);
        if (st->wifi_signal) snprintf(v, sizeof(v), "%d dBm", st->wifi_signal);
        else snprintf(v, sizeof(v), "--");
        lv_label_set_text(s6_t[1], v);
        if (st->fan_cool >= 0) snprintf(v, sizeof(v), "%d%%", st->fan_cool);
        else snprintf(v, sizeof(v), "--");
        lv_label_set_text(s6_t[2], v);
        if (st->fan_heat >= 0) snprintf(v, sizeof(v), "%d%%", st->fan_heat);
        else snprintf(v, sizeof(v), "--");
        lv_label_set_text(s6_t[3], v);
        snprintf(v, sizeof(v), "%d / %d%%", st->fan_big1 < 0 ? 0 : st->fan_big1,
                 st->fan_big2 < 0 ? 0 : st->fan_big2);
        lv_label_set_text(s6_t[4], v);
        if (st->nozzle_dia > 0) snprintf(v, sizeof(v), "%.2f mm", st->nozzle_dia);
        else snprintf(v, sizeof(v), "--");
        lv_label_set_text(s6_t[5], v);
        if (st->total_layer > 0) snprintf(v, sizeof(v), "%d / %d", st->layer, st->total_layer);
        else snprintf(v, sizeof(v), "--");
        lv_label_set_text(s6_t[6], v);
        lv_label_set_text(s6_t[7], cfg_get()->cloud_mode ? "云端 · 只读" : (st->connected ? "局域网" : "离线"));
    }

    /* 云模式：没有任何控制能力，页脚如实写“只读” */
    {
        static bool ro_done;
        if (cfg_get()->cloud_mode && !ro_done) {
            ro_done = true;
        }
    }

    int soc = -1, mv = -1;
    if (bsp_c3_battery(&soc, &mv)) {
        if (bsp_c3_soc_estimated())
            snprintf(b, sizeof(b), "~%d%%  %dmV", soc, mv);
        else
            snprintf(b, sizeof(b), "%d%%  %dmV", soc, mv);
    } else {
        snprintf(b, sizeof(b), "%s", bsp_c3_usb_powered() ? "USB 供电（未接电池）" : "--");
    }
    lv_label_set_text(s5_batt, b);
}
