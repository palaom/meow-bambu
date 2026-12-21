> Language: [English](README.md) · [中文](README.ch.md)

# MeowBambu · Bambu Printer Companion

A read-only Bambu printer cloud dashboard running on the **FoloToy AI Passport (ESP32-C3 / 8MB Flash / 240×320 portrait screen / three buttons)**.

No flashing to the printer, no changes to it: after logging into your Bambu account, it reads printer status, AMS filament and temperature through the cloud MQTT, viewable directly on the handheld card.

![Filament page](passport/docs/c3_v11r33.png)

## Features

- **Print status**: idle / printing / done, progress ring, remaining time, layer count, current task.
- **Four temperatures**: nozzle, bed, chamber, hotend; shown according to model capability. On the P1S, chamber temperature / dedicated hotend sensor show `--` when unavailable.
- **AMS filament**: generated according to the number of AMS units actually reported in the cloud; supports AMS, AMS Lite, AMS 2 Pro, AMS HT. Shows slot remaining, minimum remaining, humidity, chamber temperature and drying state.
- **Real model**: the model is inferred from the low 4 bits of `info` using the same rules as BambuStudio; an AMS 2 Pro is no longer mislabeled as Gen1.
- **Alerts page**: HMS error codes, print errors, network isolation notice.
- **Provisioning / cloud login**: the phone joins the device hotspot to open the provisioning page and enter the 2.4G Wi‑Fi; after the first provisioning it goes straight to the Bambu cloud login page. Account and password are stored only in the device NVS.
- **Three buttons**: UP / DOWN to turn pages, OK to enter detail or refresh; on the filament page, OK jumps straight to the first AMS.
- **Offline recovery**: after the cloud MQTT reconnects, it re-subscribes to the exact device topics, avoiding the "logged in but always offline" state.

## Directory

```
.
├── passport/                 ESP-IDF v6.1 project (target esp32c3)
│   ├── main/                 Source: UI, BSP, cloud MQTT, provisioning, cloud login
│   ├── docs/                 Real-device screenshots and UI records
│   ├── partitions.csv        nvs + phy + factory
│   └── sdkconfig.defaults    Reproducible default configuration
├── 固件发布/                 0x0 full flash package and update notes
├── 宣传物料/                 Usage guide, posters and screenshots
├── 文档/                     Porting and design notes
└── tools/                    Font generation, full-screen serial screenshots
```

`passport/build/`, `passport/managed_components/` and `passport/sdkconfig` are local build artifacts and are not committed. On the first build, the ESP-IDF Component Manager automatically pulls LVGL 8.4 and espressif/mqtt.

## Build

Requires ESP-IDF **v6.1** (target `esp32c3`).

```bash
git clone https://gitee.com/palaom/meow-bambu.git MeowBambu
cd MeowBambu/passport

# 1. Prepare local credentials (not committed)
cp main/secrets.example.h main/secrets.h
# You can leave it blank: the first boot enters the provisioning wizard;
# there is no need to compile Wi‑Fi / printer info into the firmware.

# 2. Build
. $HOME/esp/esp-idf/export.sh
idf.py set-target esp32c3
idf.py build
```

After changing Chinese copy, regenerate the font before building:

```bash
../tools/gen_fonts_passport.sh
idf.py build
```

## Flash

App-only update (keeps Wi‑Fi / cloud account / NVS):

```bash
esptool --chip esp32c3 -p /dev/cu.usbmodemXXXX -b 460800 \
  write_flash 0x10000 passport/build/passport_panel.bin
```

Full flash (clears NVS; re-provision after flashing):

```bash
esptool --chip esp32c3 -p /dev/cu.usbmodemXXXX -b 460800 \
  write_flash 0x0 固件发布/MeowBambu_V1.1_public_0x0.bin
```

Current public full package:

- `MeowBambu_V1.1_public_0x0.bin`
- 1,935,024 bytes
- SHA-256: `1db978d576e4fe40f2be270ce5c5a0d2d21c2e80107ab6e7c9d68cfb1587f477`
- Built with a blank `secrets.example.h`; contains no author Wi‑Fi, printer or LAN identifiers; provision yourself after flashing.

## Security Notes

- `passport/main/secrets.h` exists only locally and is listed in `.gitignore`; the repository only ships the `secrets.example.h` template.
- The public firmware in the repository was built with a blank configuration; the author's LAN and printer identifiers have been removed. Provision yourself after flashing.
- The Bambu account and password are only used to obtain a cloud token; the token and Wi‑Fi credentials are saved in the device NVS and are not written into the code.
- This project is a third-party read-only dashboard, not affiliated with Bambu Lab or FoloToy. Cloud interfaces may change with official upgrades; flash at your own risk.

## License

MIT, see [LICENSE](LICENSE).
