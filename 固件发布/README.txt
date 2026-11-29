喵喵拓竹伴侣 · AI Passport (ESP32-C3) 固件

MeowBambu_V1.1_public_0x0.bin   最新公共版：关于页 V1.1；喷嘴完整显示；AMS 标题按 info 最低位标型号；修复云重连丢订阅导致的“离线”；待机温度恢复；AMS 颜色按 6 位 RGB 显示；AMS 详情一键进入；修复进详情 LVGL 内存耗尽死机；云页不重叠；配网自动跳云登录

这是 0x0 整片镜像，含 bootloader + 分区表 + 应用。
公共版使用空白 secrets.example.h 构建，不含作者 WiFi、打印机或局域网标识；刷完会清空 NVS，进入配网向导。

刷法：
  esptool --chip esp32c3 -p /dev/cu.usbmodemXXXX -b 460800 \
    write_flash 0x0 MeowBambu_V1.1_public_0x0.bin

历史版本 V1.0 / V0.9 / V0.3 与作者本机 V1.1 包仅在本地保留，不随公共仓库发布。
