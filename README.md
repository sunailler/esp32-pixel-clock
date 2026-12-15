# ESP32 像素时钟（HUB75 · 4MB · 无 OTA · 无 GIF）

基于 ESP32-D0WD-V3（WROOM-32 / 4MB Flash / 无 PSRAM）的 HUB75 点阵时钟精简工程。

## 特性

- NTP 校时，点阵显示 `HH:MM:SS`
- WiFi 配置存 NVS，掉电不丢
- 连不上自动进入 AP 配网（`PixelClock-Setup`，无密码）
- Web 页面改 SSID / 密码 / 亮度，`/status` 返回 IP、信号、内存
- **无 OTA**：单 factory 分区，不支持在线升级，换固件走 USB 烧录
- **无 GIF**：不做逐帧解码与帧缓存

## 分区（4MB）

| 分区 | 偏移 | 大小 |
|---|---|---|
| nvs | 0x9000 | 20 KB |
| phy_init | 0xE000 | 4 KB |
| factory (app) | 0x10000 | 3.4 MB |
| littlefs | 0x380000 | 512 KB |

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

## 编译烧录

```bash
pio run -t upload
pio run -t uploadfs
pio device monitor
```

## 使用

1. 首次上电显示 `NO WIFI`，手机连 `PixelClock-Setup`
2. 打开 `http://192.168.4.1` 填 WiFi 名/密码，保存后自动重启
3. 连上路由后屏幕走秒；之后可用路由器查到的 IP 访问配置页
4. 忘记密码：`pio run -t erase` 后重烧

## 已知限制

- 无 PSRAM，静态图建议用原始 RGB565（128×64 = 16 KB/张）
- E 引脚仅 1/32 扫描屏（64 行高）需要，1/16 扫描可悬空
- 屏上若用 FM6126A / ICN2038S 芯片，需打开 `cfg.driver`
