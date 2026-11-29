/* 打印机状态快照：由 MQTT 报文合并后填充，UI 只读取这份结构 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define AMS_MAX     4
#define AMS_SLOT_MAX 4

typedef struct {
    bool  exist;
    char  type[20];      /* "PLA" / "PETG" / "PLA-CF" ... */
    char  color[8];      /* "00AE42" */
    int   remain;        /* 0-100，-1 未知 */
    float temp;          /* 槽内温度，-1 未知 */
} ams_slot_t;

typedef struct {
    int   id;            /* 0 / 128(HT) */
    char  info[16];      /* AMS 型号标识，如 10001003 / 10002003 / 11002103 */
    int   slot_cnt;      /* tray 数组长度 */
    int   humidity_raw;  /* 百分比，-1 未知 */
    int   humidity;      /* 1-5 级，越大越干，0 未知 */
    float temp;
    int   dry_time;      /* 干燥剩余分钟，0=未在烘干 */
    ams_slot_t slot[AMS_SLOT_MAX];
} ams_unit_t;

typedef struct {
    bool  connected;     /* MQTT 已连上 */
    bool  valid;         /* 收到过至少一帧 */
    char  gcode_state[12]; /* IDLE/PREPARE/RUNNING/PAUSE/FINISH/FAILED */
    int   mc_percent;    /* -1 未知 */
    int   mc_remaining;  /* 分钟，-1 未知 */
    int   layer, total_layer;
    int   stg_cur;       /* -1 = 无阶段 */
    char  subtask[48];
    float nozzle, nozzle_tgt;
    float bed, bed_tgt;
    float chamber;       /* print.device.ctc.info.temp */
    int   tray_now;      /* 255 = 无在用槽 */
    int   print_error;   /* 原始 print_error 码，0 = 无 */
    char  hms_code[24];  /* 首条 HMS 码，如 "0500_0500_0001_0007" */
    int   ams_cnt;
    ams_unit_t ams[AMS_MAX];
    /* 外挂耗材（vt_tray）：无 AMS 的机型靠它显示颜色/余量 */
    bool  ext_exist;
    char  ext_type[20];
    char  ext_color[8];
    int   ext_remain;    /* -1 未知 */
    float ext_temp;

    /* ---- 机型与能力（由序列号前缀 + 报文探测得到，UI 据此显隐） ---- */
    char  model[12];      /* "P2S" / "X1C" / "A1" / "通用" */
    bool  cap_lamp;       /* lights_report 里出现 chamber_light 才有腔灯 */
    bool  cap_chamber;    /* print.device.ctc 存在才有腔温 */
    int   nozzle_cnt;     /* 1 或 2（H2D/H2C 双喷嘴） */
    int   ams_kind[AMS_MAX]; /* 0 未知 / 1 AMS lite / 2 AMS 2 Pro / 3 AMS HT */
    bool  lan_isolated;   /* 网关可达但打印机不可达：疑似路由器 AP 隔离 */

    /* ---- 只读细节（云端 report 里都有，用来把信息摊开） ---- */
    int   wifi_signal;    /* dBm，0 未知 */
    int   print_speed;    /* 瞬时打印速度 mm/s，-1 未知 */
    int   speed_pct;      /* 速度档位百分比（spd_mag），-1 未知 */
    int   fan_cool;       /* 模型冷却风扇 % */
    int   fan_heat;       /* 热端风扇 % */
    int   fan_big1;       /* 腔体风扇 1 % */
    int   fan_big2;       /* 腔体风扇 2 % */
    float nozzle_dia;     /* mm，-1 未知 */
    int   hms_cnt;        /* 活动 HMS 条数 */
    float hotend;         /* 热端（挤出机块）温度 */
    char  nozzle_type[24]; /* HH05 / stainless / hardened_steel */
    int   mat_min, mat_max;  /* 在用耗材推荐喷嘴温度区间 */
    int   dry_temp, dry_hours; /* 该料推荐烘干设定 */
} printer_state_t;

/* 全局状态访问（线程安全，MQTT 任务写、UI 读） */
void bambu_state_lock(void);
void bambu_state_unlock(void);
void bambu_state_get(printer_state_t *out);
