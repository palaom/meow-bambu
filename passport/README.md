# 喵喵拓竹伴侣 · AI Passport (ESP32-C3) 首版

240×320 竖屏三键面板：直连拓竹打印机（局域网 MQTT over TLS），显示打印状态、温度、耗材、告警，
支持翻页、暂停/恢复、喷嘴 ±5℃、背光三档。

## 硬件口径（FoloToy AI Passport）
| 项 | 值 |
|---|---|
| MCU | ESP32-C3，160MHz，400KB SRAM，无 PSRAM，8MB Flash |
| 屏 | ST7789P3 240×320 RGB565，SPI2，CS=1 SCLK=8 MOSI=9 DC=20，无 MISO/复位脚 |
| 背光 | GPIO21，LEDC 5kHz/10bit，高电平亮 |
| 按键 | UP/DOWN/OK 共用 GPIO0（ADC1_CH0，外置 10k 上拉，0/1k/2.2k 下拉） |
| 电量计 | CW2017 @0x63（I2C SDA=10 SCL=7） |
| 控制台 | USB Serial/JTAG（**不能用 UART0**，GPIO20/21 已被屏占用） |

## 目录
```
passport/
├── main/
│   ├── main.c        # 主循环：LVGL tick、按键队列、300ms 状态刷新
│   ├── bsp_c3.c/h    # 屏/背光/三键 ADC/CW2017/串口整帧回读
│   ├── ui_c3.c/h     # 五屏大字 UI（12/16/24/40 四档字库）
│   ├── cfg.c/h bambu.c/h json_lite.c/h state.h   # 复用早期版本的数据层
│   ├── secrets.h     # WiFi / 打印机 IP / 序列号 / 访问码 / MAC
│   └── fonts/        # ui_font_12/16/24/40.c（子集压缩字库）
├── partitions.csv    # nvs 24K + phy + factory 0x10000..0x7F0000
└── sdkconfig.defaults
```

## 构建与烧录（ESP-IDF v6.1）
```bash
. ~/esp/esp-idf/export.sh
cd passport
idf.py set-target esp32c3
idf.py build
idf.py -p /dev/cu.usbmodem141201 flash
```
> `sdkconfig` 里必须保持 `CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y`；
> 改字库文案后跑 `./tools/gen_fonts_passport.sh`（npx lv_font_conv@1.5.2，子集自动扫字符串）。

## 几个必须知道的坑
1. **LVGL 在这个组件下走 Kconfig**（`CONFIG_LV_CONF_SKIP=y`），`lv_conf.h` 不生效。
   必须用 `CONFIG_LV_COLOR_16_SWAP=y`（否则颜色通道错乱）+ `CONFIG_LV_USE_FONT_COMPRESSED=y`
   （否则压缩字库整屏文字不显示）。
2. **控制台默认是 UART0 = GPIO20/21**，和 LCD DC/背光同脚，屏会完全点不亮。
3. **MQTT client_id 不能写死**，同网多块面板会互相踢线；已改成按 MAC 派生。
4. 打印机空闲会进 Wi-Fi 省电、可能不回 ARP；可开 `USE_STATIC_ARP` + `PRINTER_MAC`。

## 调试：整屏串口回读
`main.c` 里把 `s_dump_at` 置为 30000，上电 30s 后自动把五屏以 base64 整幅打到 USB 串口，
主机侧：
```bash
python3 tools/c3_shot.py --sec 48 -o design/c3_页
```
（会得到 `c3_页1..5.png`；串口打开会复位板子，属正常）

## 当前状态
- ✅ 屏、背光、三键 ADC 解码、五屏 UI、字库、亮度三档、串口回读
- ✅ 数据层首次启动实测连上 P2S 并收到整帧（100%、41℃/35℃、槽 75/51/10）
- ⚠️ 当前 C3 → 打印机 TCP 不通（网关/DNS 通，Mac 直连 8883 + TLS1.3 正常）：
  疑似 AP 客户端隔离或打印机侧 ARP 限制，已加静态 ARP 与唯一 client_id 仍未解
- ✅ 手机协助配网：设置页长按 UP 进配网，屏上出二维码；手机连 `MeowBambu-XXXX`
  打开 `http://192.168.4.1`，表单（SSID/密码/保存）在前、可用网络列表在后，
  点网络名自动填 SSID；提交后设备切 STA 连接，成功写 NVS 并重启回首页
- ✅ 扫描接口独立任务执行（httpd 内阻塞会卡死），返回耗时约 3s
- ✅ 配网页与保存页均声明 `charset=utf-8`（否则手机按 Big5 解码出现"繁体字"）
- ✅ CW2017 按 ESPHome 时序修好：profile 写 0x10 起 80 字节 + 0x0B 置 0x80，
  重启序列 0xF0/0x30/0x00；SOC 读 0x04、VCELL 读 0x02（14bit，312.5uV/LSB）
- ⚠️ 实测电池 4.18V 时芯片报 SOC 0%（示例 profile 与 520mAh 电芯不匹配），
  现用电压曲线兜底并显示为 `~98%`；拿到原厂 profile 后替换 `k_cw2017_profile`
- ⚠️ 按键尚无真人按压验证
- ⚠️ C3 → 打印机 TCP 仍不通：实测 Mac→打印机通、Mac→板子丢包且 ARP incomplete，
  实测为 **2.4G ↔ 5G 跨频段不转发**（同 SSID 双频，Mac 在 5G ch161、板子在 2.4G ch5，
  Mac→板子 ARP incomplete，板子写死静态 ARP 也没用）。小米家用固件无「AP 隔离」开关，
  最终解法：把打印机切到 2.4G，板子侧 `8883` 立即通、MQTT 订阅成功、数据实时。
  固件在 S4 保留「网络隔离」提示（网关通、打印机不通时显示）

## 按键表（三键，页脚实时显示每个键会做什么）

| 操作 | 作用 |
|---|---|
| 短按 UP / DOWN | 翻页（1↔5 循环）；温度编辑态变 −5℃ / +5℃；S3 选台态换 AMS；设置菜单里换条目；AMS 详情里换槽 |
| 长按 OK | 任意页回首页 / 退出二级页 / 退出温度编辑态 |
| 长按 UP（仅设置页、未进菜单时） | 进入配网（SoftAP + 网页） |
| 短按 OK · 打印页 | 打印中 → 暂停；已暂停 → 继续；空闲且有腔灯 → 开/关腔灯；其余 → 重拉全量状态 |
| 短按 OK · 温度页 | 循环选择 喷嘴 → 热床 → 取消；**选中后 UP/DOWN 直接±5℃**，改完 20 秒无操作自动退出，再按 OK 也能换项 |
| 短按 OK · 耗材页 | 先进入选台态（绿框，UP/DOWN 选 AMS 设备），再按 OK 进该设备的详情；无 AMS 直接进外挂耗材页 |
| 短按 OK · 告警页 | 在线 → 刷新；离线 → 重连 MQTT |
| 短按 OK · 设置页 | 未进菜单时进菜单；已进菜单时打开选中项；页脚 `OK 菜单` |

页脚文案与实现一一对应，不再出现「提示有功能、按键没反应」。

## 设置菜单与二级页

设置页（S5）是 5 行菜单：WiFi / 打印机 / 添加打印机 / 亮度 / 关于。OK 进入菜单选择态（绿框跟随），UP/DOWN 换行，再按 OK 打开对应二级页。

- **WiFi 信息**：网络、RSSI、设备 IP、打印机 IP、机型；`OK 重连` 直接重连 MQTT。换网络仍走长按 UP 配网。
- **打印机**（信息页）：IP / SN / 机型 / 状态，`OK 重连` 重连 MQTT。
- **打印机适配向导（3 步）**：① 进页即扫本网段 8883，列表选中目标（已配的那台排第一；网关 .1/.254 已排除）→ ② 手机连同一 WiFi，打开 `http://<设备IP>` **只填 8 位访问码**（IP 已预填）→ ③ 设备自己用该访问码连上去读 SN，显示 IP/SN/机型后 `OK 保存` 重启。若选的正是当前已配那台，直接复用已存访问码读 SN，**跳过手机页**。
- 结论：**IP 可自动扫出、SN 可自动读出，只有访问码必须人工录一次**（访问码无法用三键输入）。
- **屏幕亮度**：大号百分比，UP 调暗 / DOWN 调亮（10%~100%，步进 10），OK 返回，值存 NVS。
- **关于**：喵喵拓竹伴侣 / v0.3 / 老猫出品 / AI Passport · ESP32-C3。

**耗材页（S3）= AMS 设备列表**：一台 AMS 一张卡，只放设备级信息——名称（AMS 2 Pro / AMS HT）、**整体余量（各槽均值，按均值上色）**、`N 槽 · 最低 X%`、是否烘干中、`湿度 X% · 舱内 XX℃`。不再逐槽色块、不画进度条。无 AMS 的机型这一页显示「外挂耗材」单卡（材料、余量、槽温）。OK 进选台态，选设备后才看细节。

**AMS 详情页**（S3 选台后 OK 进入）：按设备分页（标题 `AMS 2 Pro 1/2`），每槽颜色块 + 材料 + 余量百分比；底部「未烘干 / 烘干中剩 N 小时 · 舱温 · 湿度」；槽数 ≤2 时补「烘干设定 55℃ · 6 小时，按 OK 开始/停止」。`OK 烘干` 下发 `bambu_cmd_dry(id, !drying, 55, 6)`；6 秒内打印机没进入烘干状态，页面直接提示「打印机未响应烘干，请在机身屏确认」，不再假装成功。

## 排版约定

- 数字与单位按 **baseline** 对齐（`ui_font_40.base_line - ui_font_24.base_line`），不是中线对齐
- 左右边距统一 16px（盒子 8..232，文字 16..216），S3 百分比、S4 文本、S5 数值都已按此收齐
- 温度页辅助文案（目标 / 腔温）16px，最小字号仅提示行保留 12px
