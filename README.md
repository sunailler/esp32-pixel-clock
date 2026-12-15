# ESP32 像素时钟（P2.5 128×64 · 无 OTA · 无 GIF）

基于 **ESP32-D0WD-V3（4MB Flash / 无 PSRAM）** 的 HUB75 点阵时钟，Arduino IDE 路线，已在实物上点亮并稳定运行。

## 显示效果

```
2026-12-15   周一      ((•))
        12:34:56
      天道酬勤
████████████░░░░░░░░░░░░░░░░░░░
```

| 元素 | 位置 | 说明 |
|---|---|---|
| 日期 `2026-12-15` | x=1, y=4 | 浅蓝，跨天重画 |
| 星期 `周一` | x=68, y=0 | 16×16 汉字，橙色，跨天重画 |
| WiFi 图标 | x=110, y=0 | 连上才显示，代码绘制 16×12 |
| 时间 `HH:MM:SS` | x=16, y=16 | 绿色，字号 2 |
| 中文格言 | y=34，16×16 点阵 | 白字居中，最多 8 字（128px） |
| 秒进度条 | y=54，高 8 | 每秒增长一格 |

## 中文格言

- 字库是 **16×16 二值点阵**（GNU Unifont 渲染，本身就是 16×16 设计，比 12×12 清楚得多）
- 当前 71 个字（含 周一～周日）、16 句格言，占 Flash 约 **2.4 KB**，不占 RAM
- 上电随机一句，之后每 **5 分钟**自动换；手机打开配置页点「换一句格言」也能立刻换
- 星期用汉字「周一～周日」，同样走这套 16×16 字库
- 加词只改 `tools/maxims.txt`（一行一句，最多 8 字）；界面要单独显示、格言里没有的字，加到 `tools/extra_chars.txt`，然后跑：

```bash
python3 tools/gen_cn_font.py     # 重新生成 arduino/pixel_clock/cn_font16.h
```

## 关键设计

- **无 OTA**：`Huge APP (3MB No OTA/1MB SPIFFS)` 分区，换固件走 USB
- **无 GIF**：不做逐帧解码，RAM 全留给显存
- **单缓冲 + 差异重绘**：128×64 双缓冲要 128KB 内部 RAM，这块板分不到；改为只重绘变化的字符（带背景色覆盖），既省内存又不闪
- **I2S 时钟 20MHz**：默认 10MHz 时帧率只有 300Hz 左右，半屏会闪
- **先初始化屏再启动 WiFi**：WiFi 占 50–60KB 内部 RAM，顺序反了显存容易分配失败
- **中文字模放 Flash**：`const` 数组由编译器放 flash，运行时只读，512KB 内部 RAM 只留给显存和 WiFi

## 硬件

- ESP32-D0WD-V3 开发板（4MB Flash，无 PSRAM）
- P2.5 128×64 HUB75 模组，**1/32 扫描**（必须接 E）
- 屏独立 5V 2A 以上供电，**与 ESP32 共地**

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

避开：GPIO6–11（SPI Flash）、GPIO34/35（仅输入）、GPIO12/15（启动 strapping）。

## Arduino IDE 设置

| 菜单项 | 取值 |
|---|---|
| 开发板 | ESP32 Dev Module |
| Flash Size | 4MB (32Mb) |
| Partition Scheme | **Huge APP (3MB No OTA/1MB SPIFFS)** |
| PSRAM | Disabled |
| Flash Mode | DIO |
| CPU Frequency | 240MHz |
| Upload Speed | 921600 |

库（库管理器）：

1. `Adafruit GFX Library`（连带 Adafruit BusIO）
2. `ESP32 HUB75 LED MATRIX PANEL DMA Display`（mrcodetastic）

## 文件

| 文件 | 用途 |
|---|---|
| `arduino/pixel_clock/pixel_clock.ino` | 主程序：时钟 + 配网 + 日期/星期/WiFi 图标 + 中文格言 |
| `arduino/pixel_clock/cn_font16.h` | 自动生成的中文字模 + 格言表（别手改） |
| `arduino/hub75_test/hub75_test.ino` | 点屏自检，不连 WiFi，串口打印 `begin()` 与 free heap |
| `tools/maxims.txt` | 格言词库，一行一句 |
| `tools/extra_chars.txt` | 额外字库（周一～周日这类界面专用字） |
| `tools/gen_cn_font.py` | 词库 → 16×16 点阵头文件 |
| `TROUBLESHOOTING.md` | 黑屏 / 闪屏排查清单 |

## 使用

1. 首次上电屏上显示 `WiFi Setup / PixelClock-Setup / 192.168.4.1`
2. 手机连 `PixelClock-Setup`，浏览器打开 `192.168.4.1`
3. 填 2.4G WiFi 名称和密码，保存后自动重启
4. 连上后屏上先显示 3 秒本机 IP，再进入时钟
5. 之后访问 `http://<IP>/` 调亮度（即时生效）、点「换一句格言」，`/status` 看 IP、信号、内存、当前格言

## 可调参数（sketch 顶部）

```cpp
#define COLOR_DEPTH 8                    // 8bit=64KB 显存；失败或紧张降到 6 / 4
#define I2S_CLK HUB75_I2S_CFG::HZ_20M    // 花屏时逐级降到 16M / 15M / 10M
#define MAXIM_PERIOD_MS (5UL*60UL*1000UL) // 格言多久换一句
```

驱动芯片不是通用移位寄存器（FM6126A / ICN2038S）时，打开 `cfg.driver` 那行注释。
