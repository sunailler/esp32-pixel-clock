/**
 * 像素时钟 - ESP32-D0WD-V3 (4MB Flash, 无 PSRAM) - Arduino IDE 版
 *
 * 开发板设置（Tools 菜单）：
 *   开发板        : ESP32 Dev Module
 *   Flash Size    : 4MB (32Mb)
 *   Partition     : Huge APP (3MB No OTA/1MB SPIFFS)   <-- 无 OTA 方案，直接用
 *   PSRAM         : Disabled
 *   Flash Mode    : DIO（QIO 起不来就改 DIO，稳定优先）
 *   CPU Frequency : 240MHz
 *   Upload Speed  : 921600
 *
 * 需要安装的库（库管理器搜索安装）：
 *   1. Adafruit GFX Library（会连带装 Adafruit BusIO）
 *   2. ESP32 HUB75 LED MATRIX PANEL DMA Display（作者 mrcodetastic）
 *
 * 功能：NTP 校时 + 点阵 HH:MM:SS + 公历(年月日)/农历/星期/天气/格言 + Web 配网/调亮度，无 OTA、无 GIF
 */

#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <time.h>
#include <WiFiClientSecure.h>
#include <ESP32-HUB75-MatrixPanel-I2S-DMA.h>
#include "cn_font16.h"      // 16x16 中文字模 + 格言表，由 tools/gen_cn_font.py 生成
#include "lunar_table.h"    // 农历小表（2023-2045，115 字节），由 tools/gen_lunar_table.py 生成

// ===================== 屏参 =====================
#define PANEL_W   128     // P2.5 128x64：1/32 扫描
#define PANEL_H   64
#define CHAIN_LEN 1       // 横向串联数量

// 色深决定显存：128x64 时 8bit=64KB，6bit=48KB，4bit=32KB
// begin() 失败或 free heap 不足就依次降到 6、4
#define COLOR_DEPTH 8

// I2S 刷新时钟：越高刷新越快、越不容易闪；太高（配长排线）会花屏
// 可选 HZ_8M / HZ_10M / HZ_15M / HZ_16M / HZ_20M（必须带类名前缀）
#define I2S_CLK HUB75_I2S_CFG::HZ_20M

// ===================== 时间 =====================
#define TZ_OFFSET (8 * 3600)
#define NTP1 "ntp.aliyun.com"
#define NTP2 "ntp.tencent.com"

// ===================== HUB75 引脚（按本板可用引脚分配）=====================
// 本板无 GPIO16/17；空闲脚只有 2 / 5 / 12 / 14 / 15 / 34 / 35
// 禁用：GPIO6-11(Flash) / GPIO34,35(仅输入不能做输出) / GPIO12,15(strapping，尽量不用)
#define P_R1  25
#define P_G1  26
#define P_B1  27
#define P_R2  32
#define P_G2  33
#define P_B2  13
#define P_A   23
#define P_B   22
#define P_C   21
#define P_D   19
#define P_E   18          // 1/32 扫描屏需要；1/16 扫描屏可给 -1
#define P_CLK 14
#define P_LAT 5
#define P_OE  4

Preferences prefs;
WebServer server(80);
MatrixPanel_I2S_DMA *dma = nullptr;

String ssid, pass;
uint8_t brightness = 60;

// ===================== 配置读写 =====================
void loadCfg() {
  prefs.begin("cfg", true);
  ssid = prefs.getString("ssid", "");
  pass = prefs.getString("pass", "");
  brightness = prefs.getUChar("bright", 60);
  prefs.end();
}

void saveCfg(const String &s, const String &p, uint8_t b) {
  prefs.begin("cfg", false);
  prefs.putString("ssid", s);
  prefs.putString("pass", p);
  prefs.putUChar("bright", b);
  prefs.end();
}

// ===================== 显示 =====================
// AP 配网模式：把 SSID 和 IP 直接打在屏上，不用记地址
void showApInfo() {
  dma->clearScreen();
  dma->setTextColor(dma->color565(0, 160, 255));
  dma->setTextSize(1);
  dma->setCursor(2, 4);
  dma->print("WiFi Setup");

  dma->setTextColor(dma->color565(255, 255, 255));
  dma->setCursor(2, 20);
  dma->print("PixelClock-Setup");

  dma->setTextColor(dma->color565(0, 255, 0));
  dma->setCursor(2, 40);
  dma->print("192.168.4.1");
}

// 已配过 WiFi 但连不上时显示
void showNoWifi() {
  dma->clearScreen();
  dma->setTextColor(dma->color565(255, 0, 0));
  dma->setTextSize(2);
  dma->setCursor(4, 8);
  dma->print("NO WIFI");
  dma->setTextColor(dma->color565(255, 255, 0));
  dma->setTextSize(1);
  dma->setCursor(4, 36);
  dma->print(ssid.substring(0, 18));
  dma->setCursor(4, 50);
  dma->print("retrying...");
}

// 开机先显示 3 秒本机 IP，方便以后找配置页
void showIp() {
  dma->clearScreen();
  dma->setTextColor(dma->color565(0, 160, 255));
  dma->setTextSize(1);
  dma->setCursor(2, 12);
  dma->print("IP address:");
  dma->setTextColor(dma->color565(255, 255, 255));
  dma->setTextSize(2);
  dma->setCursor(2, 30);
  dma->print(WiFi.localIP().toString());
}

// ===== 界面布局（128x64，四行 16px 正好占满）=====
//  y=0..15   公历「2026年12月15日」+ 星期「周一」
//  y=16..31  大字时间 HH:MM:SS（字号 2，水平居中）+ WiFi 图标
//  y=32..47  左侧农历「冬月初七」+ 右侧天气「晴 6°」
//  y=48..63  中文格言（16x16 点阵，最多 8 字）
#define CLOCK_X   16     // 8 个字符 × 12px = 96px，(128-96)/2 = 16 居中
#define CLOCK_Y   16
#define CHAR_W    12      // 字号 2：6px 字宽 × 2
#define CLOCK_LEN 8

#define DATE_Y    4       // 8px 数字在 16px 行里垂直居中
#define WK_X      96
#define WK_Y      0
#define ICON_X    112
#define ICON_Y    18
#define LUNAR_Y   32
#define LUNAR_W   86      // 农历最多 5 个字（80px），留到 x=85
#define WEATHER_X 88      // 天气：左边天气字 16px，右边温度右对齐到 127
#define TEMP_RIGHT 127

// ===== 天气（Open-Meteo，免 key；铜川王益区坐标，换城市只改这两行）=====
#define CITY_LAT "35.07"
#define CITY_LON "109.12"
#define WEATHER_PERIOD_MS (30UL * 60UL * 1000UL)   // 30 分钟刷一次
#define WEATHER_RETRY_MS  (5UL * 60UL * 1000UL)    // 失败 5 分钟后再试
#define MAXIM_Y   48      // 中文格言顶线
#define MAXIM_PX  16      // 每个汉字 16x16

// 格言多久换一句
#define MAXIM_PERIOD_MS (5UL * 60UL * 1000UL)

// ===== 中文格言状态（字模在 cn_font16.h）=====
const char *const WEEKDAY_CN[7] = {"周日", "周一", "周二", "周三", "周四", "周五", "周六"};

uint8_t  maximIdx    = 0;
bool     maximDirty  = true;
uint32_t lastMaximMs = 0;

// ===== 差异重绘缓存：每个元素只在内容变化时才动 =====
char lastChars[CLOCK_LEN + 1] = {0};
char lastDate[12]             = {0};   // 年月日有效性用 20261215 判
char lastWk[8]                = {0};   // 汉字 UTF-8，一个字 3 字节，留够
char lastLunar[48]            = {0};   // 农历（一天只变一次）
int  lastWxCode               = -99;   // 天气代码缓存，变了才重画
int  lastWxTemp               = -99;   // 温度缓存
int8_t lastWifi               = -1;   // -1 未画过, 0 断开, 1 已连

void resetClockCache() {
  memset(lastChars, 0, sizeof(lastChars));
  memset(lastDate, 0, sizeof(lastDate));
  memset(lastWk, 0, sizeof(lastWk));
  memset(lastLunar, 0, sizeof(lastLunar));
  lastWxCode = -99;
  lastWxTemp = -99;
  lastWifi  = -1;
  maximDirty = true;      // 格言区也重画
}

// ===== 中文格言（16x16 点阵，字模在 cn_font16.h）=====
// 从 UTF-8 串里取一个码位
uint16_t utf8Next(const char **p) {
  const unsigned char *s = (const unsigned char *)*p;
  uint16_t cp;
  uint8_t  n;
  if (s[0] < 0x80)                { cp = s[0]; n = 1; }
  else if ((s[0] & 0xE0) == 0xC0) { cp = ((s[0] & 0x1F) << 6) | (s[1] & 0x3F); n = 2; }
  else if ((s[0] & 0xF0) == 0xE0) { cp = ((s[0] & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F); n = 3; }
  else                            { cp = '?'; n = 1; }
  *p += n;
  return cp;
}

const uint16_t *findGlyph(uint16_t cp) {
  for (int i = 0; i < CN_FONT_COUNT; i++) {
    if (CN_FONT[i].cp == cp) return CN_FONT[i].rows;
  }
  return nullptr;          // 字库没有这个字，跳过不画
}

// 一句中文占多少像素（每个字 16px）
int cnLen(const char *utf8) {
  int n = 0;
  const char *p = utf8;
  while (*p && n < 16) { utf8Next(&p); n++; }
  return n * MAXIM_PX;
}

// 在指定左上角画一句中文，最多 8 个字
void drawCnAt(const char *utf8, int x0, int y, uint16_t color) {
  const char *p = utf8;
  int i = 0;
  while (*p && i < 8) {
    uint16_t cp = utf8Next(&p);
    const uint16_t *g = findGlyph(cp);
    if (g) {
      for (uint8_t r = 0; r < 16; r++) {
        uint16_t bits = g[r];
        if (!bits) continue;
        for (uint8_t c = 0; c < 16; c++) {
          if (bits & (0x8000 >> c)) dma->drawPixel(x0 + i * MAXIM_PX + c, y + r, color);
        }
      }
    }
    i++;                       // 缺字也占一格，句子里不会错位
  }
}

// 随机换一句（不会和当前这句重复）
void nextMaxim() {
  if (CN_MAXIM_COUNT > 1) {
    maximIdx = (maximIdx + 1 + esp_random() % (CN_MAXIM_COUNT - 1)) % CN_MAXIM_COUNT;
  }
  maximDirty  = true;
  lastMaximMs = millis();
}

void drawMaxim() {
  if (!maximDirty) return;
  maximDirty = false;
  dma->fillRect(0, MAXIM_Y, PANEL_W, 16, dma->color565(0, 0, 0));   // 先清掉上一句
  const char *s = CN_MAXIMS[maximIdx];
  drawCnAt(s, (PANEL_W - cnLen(s)) / 2, MAXIM_Y, dma->color565(255, 255, 255));
}

// WiFi 图标：中间一个点 + 三段弧，16x12；只在连接状态变化时重画
void drawWifiIcon(int x, int y, bool on) {
  int8_t st = on ? 1 : 0;
  if (st == lastWifi) return;
  lastWifi = st;

  dma->fillRect(x, y, 16, 12, dma->color565(0, 0, 0));
  if (!on) return;

  uint16_t c = dma->color565(0, 200, 255);
  dma->fillRect(x + 7, y + 9, 2, 2, c);           // 圆点
  for (int r = 4; r <= 10; r += 3) {              // 三段弧
    for (int deg = 45; deg <= 135; deg += 5) {
      float rad = deg * PI / 180.0f;
      int px = x + 8 - (int)(cosf(rad) * r);
      int py = y + 11 - (int)(sinf(rad) * r);
      dma->drawPixel(px, py, c);
    }
  }
}

// ===== 公历 -> 农历（查 lunar_table.h 的小表；表外年份返回 false）=====
bool isLeapYearInt(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

// 相对 2024-01-01 的天数
int32_t daysFrom2024(int y, int m, int d) {
  static const uint16_t cum[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
  int32_t n = d - 1 + cum[m - 1];
  if (m > 2 && isLeapYearInt(y)) n++;
  for (int yy = 2024; yy < y; yy++) n += isLeapYearInt(yy) ? 366 : 365;
  return n;
}

bool solarToLunar(const struct tm &t, uint8_t &lmonth, uint8_t &lday, bool &isleap) {
  int year = t.tm_year + 1900;
  int idx  = year - LUNAR_FIRST;
  if (idx < 0 || idx >= LUNAR_COUNT) return false;

  int32_t today = daysFrom2024(year, t.tm_mon + 1, t.tm_mday);
  int32_t days  = today - LUNAR[idx].startDay;
  if (days < 0) {                        // 还没到春节，算上一年的腊月
    if (--idx < 0) return false;
    days = today - LUNAR[idx].startDay;
  }

  uint8_t  leapM = LUNAR[idx].leapMonth;
  uint16_t mask  = LUNAR[idx].longMask;
  uint8_t  m     = 1;                    // 当前月号
  bool     curLp = false;                // 当前这一槽是不是闰月

  for (uint8_t slot = 0; slot < 13; slot++) {
    if (!curLp && m > 12) break;
    uint8_t len = (mask & (1 << slot)) ? 30 : 29;
    if (days < len) {                    // 落在本月
      lmonth = m;
      lday   = (uint8_t)days + 1;
      isleap = curLp;
      return true;
    }
    days -= len;
    if (curLp)              { curLp = false; m++; }        // 闰月之后月份 +1
    else if (leapM && m == leapM) { curLp = true; }        // 同月号的闰月插在后面
    else                    { m++; }
  }
  return false;
}

// 农历：「冬月初七」/「闰六月十五」，最多 5 字（80px），一天只重画一次
void drawLunarLine(const struct tm &t) {
  uint8_t lm = 0, ld = 0;
  bool leap = false;
  char buf[24];

  if (solarToLunar(t, lm, ld, leap)) {
    snprintf(buf, sizeof(buf), "%s%s%s", leap ? "闰" : "",
             LUNAR_MONTH[lm - 1], LUNAR_DAY[ld - 1]);
  } else {
    snprintf(buf, sizeof(buf), "农历表外");
  }

  if (strcmp(buf, lastLunar) == 0) return;
  dma->fillRect(0, LUNAR_Y, LUNAR_W, 16, dma->color565(0, 0, 0));
  drawCnAt(buf, 0, LUNAR_Y, dma->color565(200, 200, 200));
  strcpy(lastLunar, buf);
}

void drawDateLine(const struct tm &t) {
  char y4[5], m2[3], d2[3], key[12];
  snprintf(y4, sizeof(y4), "%04d", t.tm_year + 1900);
  snprintf(m2, sizeof(m2), "%02d", t.tm_mon + 1);
  snprintf(d2, sizeof(d2), "%02d", t.tm_mday);
  snprintf(key, sizeof(key), "%s%s%s", y4, m2, d2);

  uint16_t cc = dma->color565(120, 200, 255);
  uint16_t bg = dma->color565(0, 0, 0);

  if (strcmp(key, lastDate) != 0) {            // 只在跨天时重画
    dma->fillRect(0, 0, 96, 16, bg);
    dma->setTextSize(1);
    dma->setTextColor(cc, bg);
    dma->setCursor(0, DATE_Y);  dma->print(y4);      // 2026  0..23
    drawCnAt("年", 24, 0, cc);                       // 年    24..39
    dma->setCursor(40, DATE_Y); dma->print(m2);      // 12    40..51
    drawCnAt("月", 52, 0, cc);                       // 月    52..67
    dma->setCursor(68, DATE_Y); dma->print(d2);      // 15    68..79
    drawCnAt("日", 80, 0, cc);                       // 日    80..95
    strcpy(lastDate, key);
  }

  // 星期：16x16 汉字（周一～周日），也是跨天才重画
  const char *wk = WEEKDAY_CN[t.tm_wday % 7];
  if (strcmp(wk, lastWk) != 0) {
    dma->fillRect(WK_X, WK_Y, 2 * MAXIM_PX, 16, bg);
    drawCnAt(wk, WK_X, WK_Y, dma->color565(255, 180, 0));
    strcpy(lastWk, wk);
  }
}

// ===== 天气：Open-Meteo 免 key，30 分钟一次 =====
int  wxCode = -1;        // WMO 天气代码
int  wxTemp = 0;         // 摄氏度
bool wxValid = false;

// WMO 代码 -> 单个汉字（字库里有 晴云阴雾雨雪雷）
const char *wmoChar(int c) {
  if (c == 0 || c == 1)          return "晴";
  if (c == 2)                    return "云";
  if (c == 3)                    return "阴";
  if (c == 45 || c == 48)        return "雾";
  if (c >= 51 && c <= 67)        return "雨";
  if (c >= 71 && c <= 77)        return "雪";
  if (c >= 80 && c <= 82)        return "雨";
  if (c >= 85 && c <= 86)        return "雪";
  if (c >= 95)                   return "雷";
  return "云";
}

// 右对齐画温度 + 手绘一个小圆圈当「°」
void drawTempAt(int right, int y, int temp, uint16_t color) {
  char t[8];
  snprintf(t, sizeof(t), "%d", temp);
  int w = strlen(t) * 6;
  int x = right - 4 - w;
  dma->setTextSize(1);
  dma->setTextColor(color, dma->color565(0, 0, 0));
  dma->setCursor(x, y);
  dma->print(t);
  int dx = right - 3, dy = y + 1;              // 3x3 空心圈
  dma->drawPixel(dx, dy, color);     dma->drawPixel(dx + 1, dy, color);     dma->drawPixel(dx + 2, dy, color);
  dma->drawPixel(dx, dy + 1, color); dma->drawPixel(dx + 2, dy + 1, color);
  dma->drawPixel(dx, dy + 2, color); dma->drawPixel(dx + 1, dy + 2, color); dma->drawPixel(dx + 2, dy + 2, color);
}

void drawWeather() {
  if (wxCode == lastWxCode && wxTemp == lastWxTemp) return;
  lastWxCode = wxCode;
  lastWxTemp = wxTemp;

  dma->fillRect(WEATHER_X, LUNAR_Y, PANEL_W - WEATHER_X, 16, dma->color565(0, 0, 0));

  if (!wxValid) {                              // 还没取到：右侧显示 --
    dma->setTextSize(1);
    dma->setTextColor(dma->color565(80, 80, 80), dma->color565(0, 0, 0));
    dma->setCursor(TEMP_RIGHT - 10, LUNAR_Y + 4);
    dma->print("--");
    return;
  }
  drawCnAt(wmoChar(wxCode), WEATHER_X, LUNAR_Y, dma->color565(0, 200, 255));
  drawTempAt(TEMP_RIGHT, LUNAR_Y + 4, wxTemp, dma->color565(255, 255, 255));
}

// 从 JSON 里抠数字：先定位 key，再往后找第一个数字/负号
float pickNum(const String &s, const char *key, bool &ok) {
  int i = s.indexOf(key);
  if (i < 0) { ok = false; return 0; }
  i += strlen(key);
  while (i < (int)s.length() && !(s[i] == '-' || (s[i] >= '0' && s[i] <= '9'))) i++;
  int start = i;
  if (i < (int)s.length() && s[i] == '-') i++;
  while (i < (int)s.length() && ((s[i] >= '0' && s[i] <= '9') || s[i] == '.')) i++;
  ok = i > start;
  return ok ? s.substring(start, i).toFloat() : 0;
}

bool fetchWeather() {
  WiFiClientSecure cli;
  cli.setInsecure();                 // 只为取天气，不做证书校验
  cli.setTimeout(6000);
  if (!cli.connect("api.open-meteo.com", 443)) {
    Serial.println("[WX] TLS 连接失败");
    return false;
  }

  String req = String("GET /v1/forecast?latitude=") + CITY_LAT + "&longitude=" + CITY_LON +
               "&current=temperature_2m,weather_code&timezone=Asia%2FShanghai HTTP/1.1\r\n" +
               "Host: api.open-meteo.com\r\nConnection: close\r\n\r\n";
  cli.print(req);

  String body;
  body.reserve(2048);
  uint32_t t0 = millis();
  while (millis() - t0 < 8000) {
    while (cli.available()) {
      body += (char)cli.read();
      if (body.length() > 2500) break;
    }
    if (!cli.connected() && !cli.available()) break;
    delay(2);
  }
  cli.stop();

  int ci = body.indexOf("\"current\":{");
  if (ci < 0) {
    Serial.printf("[WX] 返回异常，长度 %d\n", body.length());
    return false;
  }
  String cur = body.substring(ci);

  bool ok1 = false, ok2 = false;
  float tmp  = pickNum(cur, "\"temperature_2m\":", ok1);
  float code = pickNum(cur, "\"weather_code\":", ok2);
  if (!ok1 || !ok2) {
    Serial.println("[WX] 解析失败");
    return false;
  }
  wxTemp  = (int)roundf(tmp);
  wxCode  = (int)code;
  wxValid = true;
  Serial.printf("[WX] %s %d°C (code %d)\n", wmoChar(wxCode), wxTemp, wxCode);
  return true;
}

void drawClock() {
  time_t now = time(nullptr);
  struct tm t;
  localtime_r(&now, &t);

  // 1. 大字时间：只覆盖变化的那几位
  char buf[CLOCK_LEN + 1];
  strftime(buf, sizeof(buf), "%H:%M:%S", &t);
  dma->setTextSize(2);
  dma->setTextColor(dma->color565(0, 255, 0), dma->color565(0, 0, 0));
  for (uint8_t i = 0; i < CLOCK_LEN; i++) {
    if (buf[i] == lastChars[i]) continue;
    dma->setCursor(CLOCK_X + i * CHAR_W, CLOCK_Y);
    dma->print(buf[i]);
    lastChars[i] = buf[i];
  }

  // 2. 公历年月日 + 星期（跨天才重画）
  drawDateLine(t);

  // 3. 农历（一天只变一次）
  drawLunarLine(t);

  // 3.5 天气（取到新数据才重画）
  drawWeather();

  // 4. WiFi 图标（状态变化才重画）
  drawWifiIcon(ICON_X, ICON_Y, WiFi.status() == WL_CONNECTED);

  // 5. 中文格言（换句后才重画）
  drawMaxim();
}

void setupHUB75() {
  HUB75_I2S_CFG cfg(PANEL_W, PANEL_H, CHAIN_LEN);
  cfg.gpio.r1  = P_R1;  cfg.gpio.g1  = P_G1;  cfg.gpio.b1 = P_B1;
  cfg.gpio.r2  = P_R2;  cfg.gpio.g2  = P_G2;  cfg.gpio.b2 = P_B2;
  cfg.gpio.a   = P_A;   cfg.gpio.b   = P_B;   cfg.gpio.c  = P_C;
  cfg.gpio.d   = P_D;   cfg.gpio.e   = P_E;
  cfg.gpio.clk = P_CLK; cfg.gpio.lat = P_LAT; cfg.gpio.oe = P_OE;

  cfg.double_buff    = false;  // 双缓冲吃双倍内部 RAM，经典 ESP32 先关掉
  cfg.clkphase       = true;   // 少数模组需要改 false
  cfg.i2sspeed       = I2S_CLK;   // 默认只有 10M，半屏闪烁时往上提
  cfg.setPixelColorDepthBits(COLOR_DEPTH);
  // latch_blanking 保持默认（0 = 按时钟自动算），手动设小了会花屏
  // cfg.driver = HUB75_I2S_CFG::FM6126A;

  dma = new MatrixPanel_I2S_DMA(cfg);
  if (!dma->begin()) {
    // 屏不会亮，串口能直接看到原因（多为显存不足或引脚被占）
    Serial.println("[HUB75] begin() 失败：显存不足或引脚冲突");
  } else {
    Serial.printf("[HUB75] 初始化成功，free heap = %d\n", ESP.getFreeHeap());
  }
  dma->setBrightness8(brightness);
  dma->clearScreen();
}

// ===================== Web =====================
void handleRoot() {
  String h;
  h.reserve(1200);
  h += "<!DOCTYPE html><html><head><meta charset='utf-8'>";
  h += "<meta name='viewport' content='width=device-width,initial-scale=1'>";
  h += "<title>像素时钟</title></head>";
  h += "<body style='font-family:sans-serif;padding:16px;max-width:420px'>";
  h += "<h3>像素时钟设置</h3>";
  h += "<form method='POST' action='/save'>";
  h += "WiFi 名称<br><input name='s' style='width:100%' value='" + ssid + "'><br><br>";
  h += "WiFi 密码<br><input name='p' type='password' style='width:100%' placeholder='留空则不改'><br><br>";
  h += "亮度 0-255<br><input name='b' type='number' min='0' max='255' value='" + String(brightness) + "'><br><br>";
  h += "<button type='submit' style='padding:8px 16px'>保存</button>";
  h += "</form>";
  h += "<p style='margin-top:20px'>当前天气：" +
       (wxValid ? String(wmoChar(wxCode)) + " " + String(wxTemp) + "&deg;C" : String("未取到")) + "</p>";
  h += "<p>当前格言：" + String(CN_MAXIMS[maximIdx]) + "</p>";
  h += "<p><a href='/next' style='display:inline-block;padding:8px 16px;background:#eee;color:#000;text-decoration:none'>换一句格言</a></p>";
  h += "</body></html>";
  server.send(200, "text/html; charset=utf-8", h);
}

void handleSave() {
  String s = server.arg("s");
  String p = server.arg("p");
  int b = server.arg("b").toInt();
  if (b < 0)   b = 0;
  if (b > 255) b = 255;

  // 只有 WiFi 信息变了才需要重启，改亮度直接生效
  bool credChanged = (s != ssid) || (p.length() && p != pass);

  saveCfg(s, p.length() ? p : pass, (uint8_t)b);
  ssid       = s;
  if (p.length()) pass = p;
  brightness = (uint8_t)b;
  dma->setBrightness8(brightness);

  if (credChanged) {
    server.send(200, "text/plain; charset=utf-8", "WiFi 已保存，正在重启连接");
    delay(600);
    ESP.restart();
  } else {
    server.send(200, "text/plain; charset=utf-8", "亮度已更新，无需重启");
  }
}

void handleStatus() {
  String j = "{\"ip\":\"" + WiFi.localIP().toString() + "\",";
  j += "\"rssi\":" + String(WiFi.RSSI()) + ",";
  j += "\"bright\":" + String(brightness) + ",";
  j += "\"maxim\":\"" + String(CN_MAXIMS[maximIdx]) + "\",";
  j += "\"weather\":\"" + String(wxValid ? wmoChar(wxCode) : "--") + " " + String(wxTemp) + "C\",";
  j += "\"heap\":" + String(ESP.getFreeHeap()) + "}";
  server.send(200, "application/json", j);
}

void setupWeb() {
  server.on("/", handleRoot);
  server.on("/save", HTTP_POST, handleSave);
  server.on("/status", handleStatus);
  server.on("/next", []() {          // 手机点一下换一句
    nextMaxim();
    server.sendHeader("Location", "/");
    server.send(302, "text/plain", "");
  });
  server.begin();
}

// ===================== WiFi =====================
bool wifiConnect(uint8_t tries) {
  if (!ssid.length()) return false;
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid.c_str(), pass.c_str());
  for (uint8_t i = 0; i < tries && WiFi.status() != WL_CONNECTED; i++) {
    delay(500);
  }
  return WiFi.status() == WL_CONNECTED;
}

// ===================== 入口 =====================
void setup() {
  Serial.begin(115200);
  loadCfg();
  setupHUB75();

  maximIdx    = esp_random() % CN_MAXIM_COUNT;   // 每次上电随机一句
  lastMaximMs = millis();

  if (!wifiConnect(30)) {
    // 没有配置，或配置了但连不上：进 AP 配网模式，屏上直接把地址打出来
    Serial.println("WiFi 未连接，进入 AP 配网");
    WiFi.mode(WIFI_AP);
    WiFi.softAP("PixelClock-Setup");
    showApInfo();
    Serial.printf("AP SSID = PixelClock-Setup, 打开 http://%s\n",
                  WiFi.softAPIP().toString().c_str());
    setupWeb();
    return;
  }

  Serial.print("IP: ");
  Serial.println(WiFi.localIP());
  showIp();          // 屏上显示 3 秒 IP，方便回头找配置页
  delay(3000);
  dma->clearScreen();
  resetClockCache(); // 从 IP 画面切回时钟，下一帧全画
  configTime(TZ_OFFSET, 0, NTP1, NTP2);
  setupWeb();
}

void loop() {
  server.handleClient();

  static uint8_t  lastSec   = 255;
  static uint32_t lastRetry = 0;
  static uint32_t lastWxMs  = 0;
  static uint32_t wxWaitMs  = 0;

  // 每 5 分钟换一句格言
  if (millis() - lastMaximMs > MAXIM_PERIOD_MS) nextMaxim();

  if (WiFi.status() == WL_CONNECTED) {
    time_t now = time(nullptr);
    if (now > 1600000000) {          // 时间已同步
      // 天气：先取一次，之后每 30 分钟刷；失败按 5 分钟退避重试
      uint32_t wait = wxValid ? WEATHER_PERIOD_MS : WEATHER_RETRY_MS;
      if (lastWxMs == 0 || millis() - lastWxMs > wait) {
        if (millis() - wxWaitMs > 5000) {        // 最快 5 秒一次，别把自己卡死
          wxWaitMs = millis();
          lastWxMs = millis();
          fetchWeather();
        }
      }
      struct tm t;
      localtime_r(&now, &t);
      if (t.tm_sec != lastSec) {
        lastSec = t.tm_sec;
        drawClock();
      }
    }
  } else if (millis() - lastRetry > 10000) {
    lastRetry = millis();
    if (wifiConnect(4)) {
      dma->clearScreen();
      resetClockCache();
      configTime(TZ_OFFSET, 0, NTP1, NTP2);
    } else {
      showNoWifi();
      lastSec = 255;
    }
  }

  delay(20);
}
