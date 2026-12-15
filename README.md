# ESP32 像素时钟（P2.5 128×64 · 无 OTA · 无 GIF）

基于 **ESP32-D0WD-V3（4MB Flash / 无 PSRAM）** 的 HUB75 点阵时钟，Arduino IDE 路线，已在实物上点亮并稳定运行。

## 显示效果

```
2026年12月15日 周一
     12:34:56
    冬月初七              阴 -4°
      天道酬勤
```

| 元素 | 位置 | 说明 |
|---|---|---|
| 公历 `2026年12月15日` | x=0, y=0~15 | 数字 8px、`年月日` 走 16×16 汉字，浅蓝，跨天重画 |
| 星期 `周一` | x=96, y=0 | 16×16 汉字，橙色，跨天重画 |
| 时间 `HH:MM:SS` | x=16, y=16 | 绿色，字号 2（96px 宽），整行居中，左右各留 16px |
| 农历 `冬月初七` | y=32，左侧 x=0 起 | 16×16 汉字，浅灰，最多 5 字，一天重画一次 |
| 天气 `阴 -4°` | y=32，右侧 x=88 起 | 天气字青色 + 温度白色 8px，30 分钟刷一次 |
| 中文格言 | y=48，16×16 点阵 | 白字居中，最多 8 字（128px） |

四行各 16px，正好占满 64px。秒进度条已整条去掉（时间本身带秒），空出来的第三行右侧给了天气。

## 中文与农历

- 字库是 **16×16 二值点阵**（GNU Unifont 渲染，本身就是 16×16 设计，比 12×12 清楚得多）
- 字库有两档，`__has_include` 自动挑：
  - `cn_font_full.h`（完整）：GB2312 一级常用汉字 3755 + 常用标点，共 **3775 字**，Flash 约 **125 KB**，随便写格言基本不会缺字
  - `cn_font16.h`（精简，仓库默认）：内置格言 + 界面用字，**92 字**，Flash 约 **3 KB**，编译快、适合先点屏
- 两份都是按码位升序排列，固件里用**二分查找**，取字几十纳秒，不占 RAM
- 完整字库源码 554 KB，仓库里不放；`python3 tools/gen_cn_font.py` 会同时生成两份，下载对应文件丢进 `arduino/pixel_clock/` 重新编译即可切换
- 内置 16 句格言，上电随机一句，之后每 **5 分钟**自动换；网页上点「马上换一句」也能立刻换
- 自己写的格言**在网页里上传**（见下节），不用重新编译
- 星期用汉字「周一～周日」，同样走这套 16×16 字库
- 要改内置词库就改 `tools/maxims.txt`（一行一句，最多 8 字）；界面要单独显示、词库里没有的字加到 `tools/extra_chars.txt`，然后跑：

```bash
python3 tools/gen_cn_font.py     # 重新生成 cn_font16.h（精简）和 cn_font_full.h（完整）
```

## 三种显示模式（手机切换，改完不用重烧）

| 模式 | 屏上内容 | 内容存哪 |
|---|---|---|
| 时钟 | 年月日 + 星期 + 居中大字时间 + 农历 + 天气 + 格言 | NVS / 内置 |
| 滚动字幕 | 手机上随便写一段话，16px 汉字满屏从右往左滚 | NVS（`marq` 键，最多 120 字） |
| 图片 / 二维码 | 手机选图 → 网页用 canvas 压成 128×64 单色 → 上传显示 | LittleFS（`/img0.bin`~`/img7.bin`，每张 1KB，可存 8 张） |

- 图片转换在**手机浏览器里完成**（Floyd–Steinberg 抖动），传给板子的就是 1024 字节原始位图（1bpp，每行 16 字节，高位在左，1=亮），板子只管原样显示，不解析 PNG/JPEG。
- 板子能跑的是**位图**，不是浏览器：128×64 单色屏放不下一个可读的网页，截图只会糊成一片。要长期挂在屏上的，建议做成大字海报 / 二维码 / 招牌图，128×64 这个尺寸最合适。
- 做二维码时把码放大到**至少 2 像素 1 个模块**（也就是整码不超过 32×32 模块，内容短、用短链），太密了手机扫不出来；留 2 个模块的静区就够，白区是亮的、黑模块不亮，极性是对的。
- 三种模式都**断电保留**，开机直接回到上次那个。

## 手机网页（配网 / 调亮度 / 传格言 / 切模式）

页面是手机优先的单列布局：暗色底、卡片分组、按钮 44px 以上、输入框 16px（iOS 不会自动放大），宽度 ≥620px 时居中限宽 560px，平板/电脑看也不散。

| 地址 | 作用 |
|---|---|
| `/` | 状态（IP、信号、亮度、天气、正在显示、格言数量）+ 显示模式 + 格言管理 + 字幕 + 图片 + 网络设置 |
| `/save` | POST 保存 WiFi / 亮度（只改亮度不重启，改 WiFi 才重启） |
| `/maxims` | POST 一行一句保存自定义格言（文本框） |
| `/upload` | POST multipart 上传 `.txt`（UTF-8，一行一句） |
| `/del?i=n` | 删掉第 n 句自定义格言 |
| `/reset` | 清空自定义，只播内置 |
| `/next` | 立刻换一句 |
| `/status` | JSON：ip / rssi / bright / maxim / custom / weather / heap |
| `/mode?m=0\|1\|2` | 切显示模式：0 时钟 / 1 字幕 / 2 图片（`&i=n` 顺带选第 n 张图） |
| `/text` | POST 保存滚动字幕（只留字库里有的字，最多 120 字） |
| `/img` | POST multipart 上传 1024 字节 1bpp 位图，自动挑空槽存下并切到图片模式 |
| `/imgdel?i=n` | 删掉第 n 张图 |

格言规则：

- 最多 **24 句**自定义，一句最多 **8 个汉字**（128px 屏宽 / 16px 字宽）
- 存进 NVS（`cfg` 命名空间的 `maxim` 键），**掉电不丢**，升级固件也不丢
- 自定义的排在前面、内置 16 句接在后面，一起轮播
- 字库里没有的生僻字**自动跳过**，网页顶部会列出跳过了哪些字；超 8 字的部分截掉

## 天气怎么做

- 数据源 **Open-Meteo**（免费、不用注册、不用 API key），HTTPS 直连 `api.open-meteo.com`
- 只取两个字段：`temperature_2m`、`weather_code`，30 分钟刷一次；失败 5 分钟后重试，屏上先显示 `--`
- 城市改坐标就行（`pixel_clock.ino` 顶部）：

```c
#define CITY_LAT "35.07"    // 铜川王益区
#define CITY_LON "109.12"
```

- WMO 天气代码映射成单字：`0/1 晴、2 云、3 阴、45/48 雾、51-67 雨、71-77 雪、80-82 雨、85/86 雪、95+ 雷`
- TLS 握手约 1~2 秒，期间不影响显示（DMA 独立跑）

## 农历怎么做

- 屏上不做天文计算，`tools/gen_lunar_table.py` 预生成 **2023–2045 共 23 年**的小表（`arduino/pixel_clock/lunar_table.h`，**115 字节 Flash**）：每年正月初一的公历日期、闰几月、各月 29/30 天
- 运行期只算「今天距正月初一多少天」再查表，零点几微秒，不占 RAM
- 闰月显示成 `闰六月十五`；表外年份显示 `农历表外`
- 全表 8000 天已跟 Python `lunardate` 逐日比对，0 处不一致
- 换年份范围就改 `tools/gen_lunar_table.py` 顶部 `YEAR_FROM / YEAR_TO`，然后重新生成

```bash
pip install lunardate && python3 tools/gen_lunar_table.py
```

## 关键设计

- **无 OTA**：`Huge APP (3MB No OTA/1MB SPIFFS)` 分区，换固件走 USB
- **无 GIF**：不做逐帧解码，RAM 全留给显存
- **单缓冲 + 差异重绘**：128×64 双缓冲要 128KB 内部 RAM，这块板分不到；改为只重绘变化的字符（带背景色覆盖），既省内存又不闪
- **I2S 时钟 20MHz**：默认 10MHz 时帧率只有 300Hz 左右，半屏会闪
- **先初始化屏再启动 WiFi**：WiFi 占 50–60KB 内部 RAM，顺序反了显存容易分配失败
- **中文字模放 Flash**：`const` 数组由编译器放 flash，运行时只读，512KB 内部 RAM 只留给显存和 WiFi；3775 字占 125KB，3MB APP 分区毫无压力
- **自定义格言用 NVS**：NVS 里只存一行一句的纯文本（几十到几百字节），字模不用重编，改字只调 `gen_cn_font.py`
- **字幕 / 图片走「内容 + 位图」而非渲染网页**：ESP32 不能栅格化 HTML，字幕存 NVS 文本、图片存 LittleFS 的 1024 字节位图，手机浏览器只负责把图压成位图，板子只管逐点输出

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
| `arduino/pixel_clock/pixel_clock.ino` | 主程序：时钟 + 配网 + 公历/农历/星期 + 天气 + 中文格言 + 网页上传格言 + 字幕/图片两种免烧录模式 |
| `arduino/pixel_clock/cn_font16.h` | 自动生成的精简字模（92 字）+ 内置格言（别手改） |
| `arduino/pixel_clock/cn_font_full.h` | 自动生成的完整字模（3775 字，125KB Flash）；源码 554KB 不进仓库，按需生成或下载 |
| `arduino/pixel_clock/lunar_table.h` | 自动生成的农历表（23 年，115 字节） |
| `arduino/hub75_test/hub75_test.ino` | 点屏自检，不连 WiFi，串口打印 `begin()` 与 free heap |
| `tools/maxims.txt` | 格言词库，一行一句 |
| `tools/extra_chars.txt` | 额外字库（周一～周日、年月日、农历月名等界面专用字） |
| `tools/gen_cn_font.py` | GB2312 一级字 + 词库 → 16×16 点阵头文件 |
| `tools/gen_lunar_table.py` | 农历表生成器（需 lunardate） |
| `TROUBLESHOOTING.md` | 黑屏 / 闪屏排查清单 |

## 使用

1. 首次上电屏上显示 `WiFi Setup / PixelClock-Setup / 192.168.4.1`
2. 手机连 `PixelClock-Setup`，浏览器打开 `192.168.4.1`
3. 填 2.4G WiFi 名称和密码，保存后自动重启
4. 连上后屏上先显示 3 秒本机 IP，再进入时钟
5. 之后手机/电脑访问 `http://<IP>/`：看状态、调亮度（即时生效）、在文本框里一行一句写自己的格言（或直接上传 txt 文件）、点「马上换一句」
6. 格言存在板子的 NVS 里，断电、换网都还在；想回到内置 16 句就点「清空自定义」
7. 想换屏上显示什么：点「显示模式」里的**时钟 / 滚动字幕 / 图片**；字幕直接写、图片直接选一张图，点上传就上屏，**全程不用再烧录**

## 可调参数（sketch 顶部）

```cpp
#define COLOR_DEPTH 8                    // 8bit=64KB 显存；失败或紧张降到 6 / 4
#define I2S_CLK HUB75_I2S_CFG::HZ_20M    // 花屏时逐级降到 16M / 15M / 10M
#define MAXIM_PERIOD_MS (5UL*60UL*1000UL) // 格言多久换一句
#define MAX_CUSTOM  24                   // 自定义格言最多存几句（每句 25 字节 RAM）
#define MARQ_BYTES 400                   // 滚动字幕缓冲，120 个汉字
#define IMG_SLOTS  8                     // 存几张图，每张 1KB（LittleFS）
```

驱动芯片不是通用移位寄存器（FM6126A / ICN2038S）时，打开 `cfg.driver` 那行注释。
