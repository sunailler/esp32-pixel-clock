# ESP32 像素时钟（HUB75 · 4MB · 无 OTA · 无 GIF）

基于 ESP32-D0WD-V3（WROOM-32 / 4MB Flash / 无 PSRAM）的 HUB75 点阵时钟精简工程，提供 Arduino IDE 与 PlatformIO 两套入口。

## 特性

- NTP 校时，点阵显示 `HH:MM:SS`
- WiFi 配置存 NVS，掉电不丢
- 连不上自动进入 AP 配网（`PixelClock-Setup`，无密码）
- Web 页面改 SSID / 密码 / 亮度，`/status` 返回 IP、信号、内存
- **无 OTA**：单 app 分区，不支持在线升级，换固件走 USB 烧录
- **无 GIF**：不做逐帧解码与帧缓存

## 引脚

| 信号 | GPIO | 信号 | GPIO |
|---|---|---|---|
| R1 | 25 | R2 | 32 |
| G1 | 26 | G2 | 33 |
| B1 | 27 | B2 | 13 |
| A | 23 | B | 22 |
| C | 21 | D | 19 |
| E | 18 | CLK | 14 |
| LAT | 5 | OE | 4 |

避开：GPIO6–11（接 SPI Flash）、GPIO34/35（仅输入，不能做输出）、GPIO12/15（启动 strapping，本板留空不用）。

剩余空闲：2、12、15、34、35。

## Arduino IDE 用法（推荐）

打开 `arduino/pixel_clock/pixel_clock.ino`，按下面设置，不需要自定义分区表：

| 菜单项 | 取值 |
|---|---|
| 开发板 | ESP32 Dev Module |
| Flash Size | 4MB (32Mb) |
| Partition Scheme | **Huge APP (3MB No OTA/1MB SPIFFS)** |
| PSRAM | Disabled |
| Flash Mode | DIO |
| CPU Frequency | 240MHz |
| Upload Speed | 921600 |

库管理器装两个：

1. `Adafruit GFX Library`（连带 Adafruit BusIO）
2. `ESP32 HUB75 LED MATRIX PANEL DMA Display`（mrcodetastic 版）

`Huge APP` 就是官方内置的「3MB APP / 无 OTA」方案，正好对应本工程；`platformio.ini` 与分区 csv 是 PlatformIO 路线用的，Arduino 下可忽略。

## PlatformIO 用法（可选）

```bash
pio run -t upload
pio device monitor
```

| 分区 | 偏移 | 大小 |
|---|---|---|
| nvs | 0x9000 | 20 KB |
| phy_init | 0xE000 | 4 KB |
| factory (app) | 0x10000 | 3.4 MB |
| littlefs | 0x380000 | 512 KB |

## 使用

1. 首次上电显示 `NO WIFI`，手机连 `PixelClock-Setup`
2. 打开 `http://192.168.4.1` 填 WiFi 名/密码，保存后自动重启
3. 连上路由后屏幕走秒；之后可用路由器查到的 IP 访问配置页
4. 换 WiFi：连上旧网或 AP 模式重新填；实在乱了就重烧固件

## 已知限制

- 无 PSRAM，静态图建议用原始 RGB565（128×64 = 16 KB/张）
- E 引脚仅 1/32 扫描屏（64 行高）需要，1/16 扫描可给 `-1`
- 若反复重启 / 内存不足，把 `cfg.double_buff` 改 `false`
- P2.5 / P3 模组若是 FM6126A / ICN2038S 芯片，打开 `cfg.driver`
