> 语言：[中文](README.ch.md) · [English](README.md)

# 喵喵拓竹伴侣 · MeowBambu

一个运行在 **FoloToy AI Passport（ESP32-C3 / 8MB Flash / 240×320 竖屏 / 三键）** 上的拓竹打印机云端只读看板。

不刷机、不改打印机，登录拓竹账号后通过云端 MQTT 读取打印机状态、AMS 耗材和温度，在随身卡片上直接查看。

![耗材页](passport/docs/c3_v11r33.png)

## 功能

- **打印状态**：空闲 / 打印中 / 完成、进度环、剩余时间、层数、当前任务。
- **四路温度**：喷嘴、热床、腔体、热端；按机型能力显示，P1S 无腔温/独立热端传感器时显示 `--`。
- **AMS 耗材**：按云端实际上报的台数生成，支持 AMS、AMS Lite、AMS 2 Pro、AMS HT；显示槽位余料、最低余料、湿度、腔温、烘干状态。
- **真实型号**：按 BambuStudio 同款规则取 `info` 最低 4 位判断型号，不再把 AMS 2 Pro 误标成 Gen1。
- **告警页**：HMS 错误码、打印错误、网络隔离提示。
- **配网 / 云登录**：手机连设备热点打开配网页，填写 2.4G WiFi；首次配网后自动进入拓竹云登录页，账号密码只保存在设备 NVS。
- **三键操作**：UP / DOWN 翻页，OK 进入详情或刷新；耗材页 OK 一键进第一台 AMS。
- **离线恢复**：云端 MQTT 重连后自动补订精确设备主题，避免“账号已登录但一直离线”。

## 目录

```
.
├── passport/                 ESP-IDF v6.1 工程（target esp32c3）
│   ├── main/                 源码：UI、BSP、云端 MQTT、配网、云登录
│   ├── docs/                 真机截图与 UI 记录
│   ├── partitions.csv        nvs + phy + factory
│   └── sdkconfig.defaults    可复现的默认配置
├── 固件发布/                 0x0 整片刷机包与更新说明
├── 宣传物料/                 玩法说明、宣传海报与截图
├── 文档/                     移植与方案记录
└── tools/                   字库生成、串口整屏截图
```

`passport/build/`、`passport/managed_components/` 和 `passport/sdkconfig` 是本地构建产物，不提交；首次构建时 ESP-IDF Component Manager 会自动拉取 LVGL 8.4 和 espressif/mqtt。

## 构建

需要 ESP-IDF **v6.1**（target `esp32c3`）。

```bash
git clone https://gitee.com/palaom/meow-bambu.git MeowBambu
cd MeowBambu/passport

# 1. 准备本地凭据（不提交）
cp main/secrets.example.h main/secrets.h
# 可直接留空：首次开机进配网向导，不需要把 WiFi/打印机信息编译进固件

# 2. 构建
. $HOME/esp/esp-idf/export.sh
idf.py set-target esp32c3
idf.py build
```

改了中文文案后，先重新生成字库再构建：

```bash
../tools/gen_fonts_passport.sh
idf.py build
```

## 刷机

只更新应用（保留 WiFi / 云账号 / NVS）：

```bash
esptool --chip esp32c3 -p /dev/cu.usbmodemXXXX -b 460800 \
  write_flash 0x10000 passport/build/passport_panel.bin
```

整片刷写（会清空 NVS，刷完重新配网）：

```bash
esptool --chip esp32c3 -p /dev/cu.usbmodemXXXX -b 460800 \
  write_flash 0x0 固件发布/MeowBambu_V1.1_public_0x0.bin
```

当前公共整片包：

- `MeowBambu_V1.1_public_0x0.bin`
- 1,935,024 字节
- SHA-256：`1db978d576e4fe40f2be270ce5c5a0d2d21c2e80107ab6e7c9d68cfb1587f477`
- 使用空白 `secrets.example.h` 构建，不含作者 WiFi、打印机或局域网标识；刷完需重新配网

## 安全说明

- `passport/main/secrets.h` 只存在本地，已加入 `.gitignore`；仓库里只有 `secrets.example.h` 模板。
- 仓库内公共固件使用空白配置构建，已移除作者本机的局域网与打印机标识；刷入后需自行配网。
- 拓竹账号密码只用于换取云端 token，token 与 WiFi 凭据保存在设备 NVS，不写入代码。
- 本项目是第三方只读看板，不隶属于 Bambu Lab 或 FoloToy；云端接口可能随官方升级变化，刷机风险自负。

## License

MIT，见 [LICENSE](LICENSE)。
