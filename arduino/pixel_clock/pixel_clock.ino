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
 * 功能：NTP 校时 + 点阵 HH:MM:SS + 公历(年月日)/农历/星期/天气/格言
 *       + 手机网页配网/调亮度 + 网页上传自定义格言 + 三种显示模式（时钟 / 滚动字幕 / 图片二维码）
 *       内容全部存板子 Flash，手机改完即时生效，不用重新烧录；无 OTA、无 GIF
 */

#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <time.h>
#include <WiFiClientSecure.h>
#include <LittleFS.h>
#include <ESP32-HUB75-MatrixPanel-I2S-DMA.h>
// 中文字模（两个都由 tools/gen_cn_font.py 生成）：
//   cn_font_full.h 完整字库 3775 字（GB2312 一级常用字），Flash 约 125KB —— 有就用它
//   cn_font16.h    精简字库 92 字（内置格言 + 界面用字），Flash 约 3KB —— 没有完整库时的后备
#if __has_include("cn_font_full.h")
  #include "cn_font_full.h"
  #define FONT_IS_FULL 1
#else
  #include "cn_font16.h"
  #define FONT_IS_FULL 0
#endif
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

// ===== 显示模式：0=时钟 1=滚动字幕 2=图片（都存 NVS，手机上切，不用重烧）=====
#define MODE_CLOCK 0
#define MODE_TEXT  1
#define MODE_IMG   2
uint8_t dispMode = MODE_CLOCK;

#define MARQ_BYTES 400          // 字幕最多 120 个汉字（UTF-8 3 字节）
static char marqText[MARQ_BYTES] = "";
static int  scrollX = PANEL_W;
static uint32_t lastScrollMs = 0;

#define IMG_SLOTS 8             // 最多存 8 张图，每张 1KB
#define IMG_BYTES 1024          // 128*64/8，1bpp，高位在左
static uint8_t imgBuf[IMG_BYTES];
static int8_t  imgIdx = -1;
static bool    imgDirty = true;

// ===================== 配置读写 =====================
void loadCfg() {
  prefs.begin("cfg", true);
  ssid = prefs.getString("ssid", "");
  pass = prefs.getString("pass", "");
  brightness = prefs.getUChar("bright", 60);
  dispMode   = prefs.getUChar("mode", MODE_CLOCK);
  uint8_t ii = prefs.getUChar("img", 255);
  imgIdx     = (ii == 255) ? -1 : (int8_t)ii;
  String mq  = prefs.getString("marq", "");
  prefs.end();

  if (dispMode > MODE_IMG) dispMode = MODE_CLOCK;
  uint16_t n = mq.length();
  if (n > MARQ_BYTES - 1) n = MARQ_BYTES - 1;
  memcpy(marqText, mq.c_str(), n);
  marqText[n] = 0;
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
//  y=16..31  大字时间 HH:MM:SS（字号 2，整行水平居中）
//  y=32..47  左侧农历「冬月初七」+ 右侧天气「晴 6°」
//  y=48..63  中文格言（16x16 点阵，最多 8 字）
#define CLOCK_X   16     // 8 个字符 × 12px = 96px，(128-96)/2 = 16 居中
#define CLOCK_Y   16
#define CHAR_W    12      // 字号 2：6px 字宽 × 2
#define CLOCK_LEN 8

#define DATE_Y    4       // 8px 数字在 16px 行里垂直居中
#define WK_X      96
#define WK_Y      0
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

// ===== 自定义格言（网页上传，存 NVS）=====
#define MAX_CUSTOM  24                       // 最多存 24 句自定义
#define MAXIM_CHARS 8                        // 一句最多 8 个汉字（128px）
#define MAXIM_BYTES (MAXIM_CHARS * 3 + 1)    // UTF-8 一个汉字 3 字节

static char    customLines[MAX_CUSTOM][MAXIM_BYTES];
static uint8_t customCount = 0;
static const char *maximPool[MAX_CUSTOM + CN_MAXIM_COUNT];   // 自定义在前，内置在后
static uint8_t maximTotal = 0;
static String  pageMsg;                  // 网页顶部提示条

// ===== 差异重绘缓存：每个元素只在内容变化时才动 =====
char lastChars[CLOCK_LEN + 1] = {0};
char lastDate[12]             = {0};   // 年月日有效性用 20261215 判
char lastWk[8]                = {0};   // 汉字 UTF-8，一个字 3 字节，留够
char lastLunar[48]            = {0};   // 农历（一天只变一次）
int  lastWxCode               = -99;   // 天气代码缓存，变了才重画
int  lastWxTemp               = -99;   // 温度缓存

void resetClockCache() {
  memset(lastChars, 0, sizeof(lastChars));
  memset(lastDate, 0, sizeof(lastDate));
  memset(lastWk, 0, sizeof(lastWk));
  memset(lastLunar, 0, sizeof(lastLunar));
  lastWxCode = -99;
  lastWxTemp = -99;
  maximDirty = true;      // 格言区也重画
}

// ===== 中文（16x16 点阵，字模在 cn_font16.h）=====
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

// 字模按码位升序，用二分查找（3775 个字，线性扫太慢）
const uint16_t *findGlyph(uint16_t cp) {
  int lo = 0, hi = CN_FONT_COUNT - 1;
  while (lo <= hi) {
    int mid = (lo + hi) >> 1;
    if (CN_FONT[mid].cp == cp) return CN_FONT[mid].rows;
    if (CN_FONT[mid].cp < cp) lo = mid + 1;
    else                      hi = mid - 1;
  }
  return nullptr;          // 字库没有这个字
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

// ===== 模式切换（写 NVS，断电不丢）=====
void setMode(uint8_t m) {
  dispMode = m;
  prefs.begin("cfg", false);
  prefs.putUChar("mode", m);
  prefs.end();
  dma->clearScreen();
  resetClockCache();
  scrollX = PANEL_W;
  lastScrollMs = millis();
  imgDirty = true;
}

// ===== 滚动字幕：满屏 16px 汉字，从右往左滚 =====
void drawMarquee() {
  if (!marqText[0]) return;
  uint32_t now = millis();
  if (now - lastScrollMs < 40) return;      // 25 帧/秒
  lastScrollMs = now;

  int w = cnLen(marqText);
  if (scrollX < -w) scrollX = PANEL_W;      // 滚完一整句后从右边重来
  else              scrollX--;

  dma->fillScreen(0);
  uint16_t c = dma->color565(255, 255, 255);
  const char *p = marqText;
  int x0 = scrollX;
  while (*p) {
    uint16_t cp = utf8Next(&p);
    const uint16_t *g = findGlyph(cp);
    if (g && x0 > -MAXIM_PX && x0 < PANEL_W) {
      for (uint8_t r = 0; r < 16; r++) {
        uint16_t bits = g[r];
        if (!bits) continue;
        for (uint8_t cc = 0; cc < 16; cc++) {
          if (!(bits & (0x8000 >> cc))) continue;
          int x = x0 + cc;
          if (x >= 0 && x < PANEL_W) dma->drawPixel(x, 24 + r, c);   // 垂直居中
        }
      }
    }
    x0 += MAXIM_PX;
  }
}

// ===== 图片 / 二维码：128x64 单色位图，存在 SPIFFS =====
static void imgPath(char *buf, size_t n, int i) { snprintf(buf, n, "/img%d.bin", i); }

bool slotUsed(int i) {
  char path[16];
  imgPath(path, sizeof(path), i);
  return LittleFS.exists(path);
}

bool loadImage(int idx) {
  if (idx < 0) { imgIdx = -1; imgDirty = true; return false; }
  char path[16];
  imgPath(path, sizeof(path), idx);
  File f = LittleFS.open(path, "r");
  bool ok = false;
  if (f) {
    ok = (f.size() == IMG_BYTES) && (f.read(imgBuf, IMG_BYTES) == IMG_BYTES);
    f.close();
  }
  imgIdx = ok ? (int8_t)idx : -1;
  imgDirty = true;
  Serial.printf("[IMG] slot %d -> %s\n", idx, ok ? "ok" : "fail");
  return ok;
}

void drawImage() {
  if (!imgDirty) return;
  imgDirty = false;
  dma->fillScreen(0);
  if (imgIdx < 0) return;
  uint16_t c = dma->color565(255, 255, 255);
  for (int y = 0; y < PANEL_H; y++) {
    const uint8_t *row = imgBuf + y * (PANEL_W / 8);
    for (int b = 0; b < PANEL_W / 8; b++) {
      uint8_t v = row[b];
      if (!v) continue;
      for (int k = 0; k < 8; k++)
        if (v & (0x80 >> k)) dma->drawPixel(b * 8 + k, y, c);
    }
  }
}

// ===== 格言池：自定义 + 内置 =====
void rebuildPool() {
  maximTotal = 0;
  for (uint8_t i = 0; i < customCount && maximTotal < MAX_CUSTOM; i++)
    maximPool[maximTotal++] = customLines[i];
  for (int i = 0; i < CN_MAXIM_COUNT; i++)
    maximPool[maximTotal++] = CN_MAXIMS[i];
  if (maximIdx >= maximTotal) maximIdx = 0;
  maximDirty = true;
}

// 把多行文本解析成格言数组：超 8 字截断、字库没有的字跳过；返回被跳过的字（最多 20 个）
String parseMaxims(const char *txt) {
  String miss;
  uint8_t n = 0;
  const char *p = txt;

  while (*p && n < MAX_CUSTOM) {
    // 跳行首空白
    if (*p == '\r' || *p == '\n' || *p == ' ' || *p == '\t') { p++; continue; }

    char line[MAXIM_BYTES];
    uint8_t ln = 0, cn = 0;

    while (*p && *p != '\n' && *p != '\r') {
      const char *q = p;
      uint16_t cp = utf8Next(&q);
      if (cp == ' ' || cp == '\t') { p = q; continue; }        // 空格不进屏
      if (cn >= MAXIM_CHARS)       { p = q; continue; }        // 超 8 字截断
      if (!findGlyph(cp)) {                                    // 字库没有：跳过并记录
        if (miss.length() < 60) for (const char *r = p; r < q; r++) miss += *r;
        p = q;
        continue;
      }
      uint8_t len = (uint8_t)(q - p);
      if (ln + len >= MAXIM_BYTES) break;
      memcpy(line + ln, p, len);
      ln += len;
      cn++;
      p = q;
    }

    line[ln] = 0;
    if (ln) strcpy(customLines[n++], line);
    while (*p == '\n' || *p == '\r') p++;
  }

  customCount = n;
  return miss;
}

void saveMaxims() {
  String s;
  for (uint8_t i = 0; i < customCount; i++) {
    if (i) s += '\n';
    s += customLines[i];
  }
  prefs.begin("cfg", false);
  prefs.putString("maxim", s);
  prefs.end();
  rebuildPool();
}

void loadMaxims() {
  prefs.begin("cfg", true);
  String s = prefs.getString("maxim", "");
  prefs.end();
  if (s.length()) parseMaxims(s.c_str());
  rebuildPool();
}

// 随机换一句（不会和当前这句重复）
void nextMaxim() {
  if (maximTotal > 1) {
    uint8_t old = maximIdx;
    maximIdx = esp_random() % maximTotal;
    if (maximIdx == old) maximIdx = (maximIdx + 1) % maximTotal;
  }
  maximDirty  = true;
  lastMaximMs = millis();
}

void drawMaxim() {
  if (!maximDirty || maximTotal == 0) return;
  maximDirty = false;
  dma->fillRect(0, MAXIM_Y, PANEL_W, 16, dma->color565(0, 0, 0));   // 先清掉上一句
  const char *s = maximPool[maximIdx];
  drawCnAt(s, (PANEL_W - cnLen(s)) / 2, MAXIM_Y, dma->color565(255, 255, 255));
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

  // 4. 中文格言（换句后才重画）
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
void redirectHome() {
  server.sendHeader("Location", "/");
  server.send(302, "text/plain", "");
}

// 手机优先的页面外壳（暗色、单列、输入框 16px 防 iOS 自动放大）
void pageHead(String &h) {
  h += "<!DOCTYPE html><html lang='zh-CN'><head><meta charset='utf-8'>";
  h += "<meta name='viewport' content='width=device-width,initial-scale=1,maximum-scale=1'>";
  h += "<meta name='theme-color' content='#0e1013'><title>像素时钟</title><style>";
  h += "*{box-sizing:border-box;-webkit-tap-highlight-color:transparent}";
  h += "body{margin:0;padding:16px 14px 30px;background:#0e1013;color:#e7eaf0;"
       "font:16px/1.55 -apple-system,BlinkMacSystemFont,'PingFang SC','Microsoft YaHei',sans-serif}";
  h += "@media(min-width:620px){body{max-width:560px;margin:0 auto}}";
  h += "h1{font-size:19px;margin:0 0 14px;font-weight:600}";
  h += ".card{background:#181b21;border:1px solid #242932;border-radius:14px;padding:14px 15px;margin-bottom:12px}";
  h += ".card h2{font-size:14px;margin:0 0 10px;color:#9aa3b2;font-weight:600;letter-spacing:.5px}";
  h += ".row{display:flex;justify-content:space-between;gap:12px;padding:6px 0;font-size:15px;border-bottom:1px solid #21262e}";
  h += ".row:last-child{border-bottom:0}.k{color:#8b93a1;flex:0 0 auto}.v{text-align:right;word-break:break-all}";
  h += "label{display:block;font-size:13px;color:#8b93a1;margin:12px 0 6px}";
  h += "input[type=text],input[type=password],input[type=number],textarea{width:100%;padding:12px;border-radius:10px;"
       "border:1px solid #2c323c;background:#0e1013;color:#e7eaf0;font-size:16px;font-family:inherit;-webkit-appearance:none}";
  h += "textarea{min-height:164px;line-height:1.7;resize:vertical}";
  h += "input[type=file]{width:100%;padding:11px;border:1px dashed #2c323c;border-radius:10px;background:#0e1013;"
       "color:#9aa3b2;font-size:14px}";
  h += "button,.btn{display:block;width:100%;padding:13px;margin-top:12px;border:0;border-radius:11px;"
       "background:#2f7cf6;color:#fff;font:600 16px/1.2 inherit;text-align:center;text-decoration:none;-webkit-appearance:none}";
  h += ".btn.gray{background:#232831;color:#cfd6e2}.btn.red{background:#2a1c1f;color:#ff9a9a}";
  h += ".chips{display:flex;flex-wrap:wrap;gap:8px;margin:10px 0 2px}";
  h += ".chip{display:flex;align-items:center;gap:9px;background:#0e1013;border:1px solid #2c323c;"
       "border-radius:9px;padding:7px 11px;font-size:15px;text-decoration:none;color:#e7eaf0}";
  h += ".chip.on{background:#2f7cf6;border-color:#2f7cf6;color:#fff}";
  h += ".chip a{color:#ff9a9a;text-decoration:none;line-height:1;font-size:15px}";
  h += ".chip a.v{color:#7fb3ff}";
  h += ".msg{background:#2a2114;border-color:#4d3c1c;color:#ffcf7a;font-size:14px}";
  h += ".hint{font-size:13px;color:#6b7383;margin:10px 0 0;line-height:1.55}";
  h += "</style></head><body>";
}

void handleRoot() {
  String h;
  h.reserve(4200);
  pageHead(h);

  h += "<h1>像素时钟</h1>";

  if (pageMsg.length()) {
    h += "<div class='card msg'>" + pageMsg + "</div>";
    pageMsg = "";
  }

  // ---- 状态 ----
  h += "<div class='card'><h2>运行状态</h2>";
  h += "<div class='row'><span class='k'>IP</span><span class='v'>" + WiFi.localIP().toString() + "</span></div>";
  h += "<div class='row'><span class='k'>信号</span><span class='v'>" + String(WiFi.RSSI()) + " dBm</span></div>";
  h += "<div class='row'><span class='k'>亮度</span><span class='v'>" + String(brightness) + "</span></div>";
  h += "<div class='row'><span class='k'>天气</span><span class='v'>" +
       (wxValid ? String(wmoChar(wxCode)) + " " + String(wxTemp) + "&deg;C" : String("未取到")) + "</span></div>";
  h += "<div class='row'><span class='k'>正在显示</span><span class='v'>" +
       String(maximTotal ? maximPool[maximIdx] : "--") + "</span></div>";
  h += "<div class='row'><span class='k'>可用格言</span><span class='v'>自定义 " +
       String(customCount) + " + 内置 " + String(CN_MAXIM_COUNT) + "</span></div>";
  h += "<div class='row'><span class='k'>显示模式</span><span class='v'>" +
       String(dispMode == MODE_CLOCK ? "时钟" : (dispMode == MODE_TEXT ? "滚动字幕" : "图片")) + "</span></div>";
  h += "</div>";

  // ---- 显示模式 ----
  h += "<div class='card'><h2>显示模式</h2><div class='chips'>";
  h += "<a class='chip" + String(dispMode == MODE_CLOCK ? " on" : "") + "' href='/mode?m=0'>时钟</a>";
  h += "<a class='chip" + String(dispMode == MODE_TEXT ? " on" : "") + "' href='/mode?m=1'>滚动字幕</a>";
  h += "<a class='chip" + String(dispMode == MODE_IMG ? " on" : "") + "' href='/mode?m=2'>图片</a>";
  h += "</div><p class='hint'>三种内容都在这个网页里改，存板子 Flash，改完立刻生效，不用重新烧录。</p></div>";

  // ---- 格言管理 ----
  h += "<div class='card'><h2>我的格言</h2>";
  if (customCount) {
    h += "<div class='chips'>";
    for (uint8_t i = 0; i < customCount; i++) {
      h += "<span class='chip'>" + String(customLines[i]) +
           "<a href='/del?i=" + String(i) + "'>&times;</a></span>";
    }
    h += "</div>";
  } else {
    h += "<p class='hint'>还没上传过，现在只播内置的 " + String(CN_MAXIM_COUNT) + " 句。</p>";
  }

  h += "<form method='POST' action='/maxims'>";
  h += "<label>一句一行，最多 " + String(MAX_CUSTOM) + " 句、每句最多 8 个字</label>";
  h += "<textarea name='m' placeholder='一行一句，比如：\n天道酬勤\n早睡早起\n'>";
  for (uint8_t i = 0; i < customCount; i++) {
    if (i) h += "\n";
    h += customLines[i];
  }
  h += "</textarea>";
  h += "<button type='submit'>保存格言</button></form>";

  h += "<form method='POST' action='/upload' enctype='multipart/form-data'>";
  h += "<label>或者直接传一个 txt 文件（UTF-8，一行一句）</label>";
  h += "<input type='file' name='f' accept='.txt,text/plain'>";
  h += "<button type='submit' class='btn gray'>上传文件</button></form>";

  h += "<a class='btn gray' href='/next'>马上换一句</a>";
  if (customCount) h += "<a class='btn red' href='/reset'>清空自定义，只留内置</a>";
  h += "<p class='hint'>字库是 16&times;16 点阵，当前 " + String(CN_FONT_COUNT) + " 个字；"
       "字库里没有的生僻字会自动跳过，超过 8 个字的部分会被截掉。";
#if !FONT_IS_FULL
  h += "<br>装的是精简字库，只认内置格言那 92 个字。想要随便写，把 cn_font_full.h"
       "（3775 个常用字）放进这个文件夹重新编译即可。";
#endif
  h += "</p>";
  h += "</div>";

  // ---- 滚动字幕 ----
  h += "<div class='card'><h2>滚动字幕</h2>";
  h += "<form method='POST' action='/text'>";
  h += "<label>随便写，从右往左滚（建议 40 字以内，最多 120 字）</label>";
  h += "<textarea name='t' style='min-height:110px'>" + String(marqText) + "</textarea>";
  h += "<button type='submit'>保存并显示</button></form>";
  h += "<p class='hint'>字库里没有的生僻字会自动跳过。</p></div>";

  // ---- 图片 / 二维码 ----
  h += "<div class='card'><h2>图片 / 二维码</h2>";
  h += "<label>选一张图（照片、网页截图、二维码都行），自动压成 128&times;64 黑白</label>";
  h += "<input type='file' id='f' accept='image/*'>";
  h += "<img id='pv' style='display:none;width:128px;height:64px;image-rendering:pixelated;"
       "margin-top:10px;border:1px solid #2c323c;background:#000'>";
  h += "<button type='button' onclick='up()'>上传并显示</button>";
  h += "<div id='st' class='hint'></div>";
  {
    bool any = false;
    for (int i = 0; i < IMG_SLOTS; i++) if (slotUsed(i)) { any = true; break; }
    if (any) {
      h += "<div class='chips'>";
      for (int i = 0; i < IMG_SLOTS; i++) {
        if (!slotUsed(i)) continue;
        h += "<span class='chip'>图 " + String(i + 1) +
             "<a class='v' href='/mode?m=2&i=" + String(i) + "'>看</a>" +
             "<a href='/imgdel?i=" + String(i) + "'>&times;</a></span>";
      }
      h += "</div>";
    } else {
      h += "<p class='hint'>还没有图片。最多存 " + String(IMG_SLOTS) + " 张，每张 1KB。</p>";
    }
  }
  h += "</div>";

  // ---- 网络与显示 ----
  h += "<div class='card'><h2>网络与显示</h2>";
  h += "<form method='POST' action='/save'>";
  h += "<label>WiFi 名称</label><input type='text' name='s' value='" + ssid + "' autocapitalize='off' autocorrect='off'>";
  h += "<label>WiFi 密码</label><input type='password' name='p' placeholder='留空则不改'>";
  h += "<label>亮度 0-255（改完立即生效，不用重启）</label>";
  h += "<input type='number' name='b' min='0' max='255' value='" + String(brightness) + "'>";
  h += "<button type='submit'>保存并应用</button></form>";
  h += "<p class='hint'>只有改 WiFi 名称或密码才会重启；只调亮度即时生效。</p>";
  h += "</div>";

  // 图片 -> 128x64 单色位图（Floyd-Steinberg 抖动），multipart 直传
  h += "<script>";
  h += "async function conv(file){";
  h += "const bmp=await createImageBitmap(file);";
  h += "const c=document.createElement('canvas');c.width=128;c.height=64;";
  h += "const x=c.getContext('2d');x.fillStyle='#000';x.fillRect(0,0,128,64);";
  h += "const s=Math.max(128/bmp.width,64/bmp.height),w=bmp.width*s,hh=bmp.height*s;";
  h += "x.drawImage(bmp,(128-w)/2,(64-hh)/2,w,hh);";
  h += "const d=x.getImageData(0,0,128,64).data,g=new Float32Array(8192);";
  h += "for(let i=0;i<8192;i++)g[i]=d[i*4]*0.299+d[i*4+1]*0.587+d[i*4+2]*0.114;";
  h += "const out=new Uint8Array(1024);";
  h += "for(let y=0;y<64;y++)for(let xx=0;xx<128;xx++){";
  h += "const i=y*128+xx,old=g[i],nv=old>110?255:0;";
  h += "if(nv)out[y*16+(xx>>3)]|=0x80>>(xx&7);";
  h += "const e=old-nv;";
  h += "if(xx+1<128)g[i+1]+=e*7/16;";
  h += "if(y+1<64){if(xx>0)g[i+127]+=e*3/16;g[i+128]+=e*5/16;if(xx+1<128)g[i+129]+=e/16;}";
  h += "}return {out,c};}";
  h += "async function up(){const f=document.getElementById('f').files[0],st=document.getElementById('st');";
  h += "if(!f){st.textContent='先选一张图';return;}";
  h += "st.textContent='正在转换…';";
  h += "const r=await conv(f);const pv=document.getElementById('pv');";
  h += "pv.src=r.c.toDataURL();pv.style.display='block';";
  h += "const fd=new FormData();fd.append('f',new Blob([r.out],{type:'application/octet-stream'}),'img.bin');";
  h += "st.textContent='正在上传…';";
  h += "const res=await fetch('/img',{method:'POST',body:fd});";
  h += "st.textContent=res.ok?'已上传，正在切到图片模式…':'上传失败，重试一次';";
  h += "if(res.ok)setTimeout(()=>location.href='/',900);}";
  h += "</script>";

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
    pageMsg = "WiFi 已保存，正在重启连接";
    server.send(200, "text/html; charset=utf-8",
                "<meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'>"
                "<body style='font:16px/1.6 sans-serif;padding:24px;background:#0e1013;color:#e7eaf0'>"
                "WiFi 已保存，正在重启连接…<br><a style='color:#2f7cf6' href='/'>稍等 10 秒回到这里</a></body>");
    delay(800);
    ESP.restart();
  } else {
    pageMsg = "亮度已改为 " + String(brightness);
    redirectHome();
  }
}

// 文字方式保存格言（textarea 提交）
void handleSaveMaxims() {
  String miss = parseMaxims(server.arg("m").c_str());
  saveMaxims();
  pageMsg = "已保存 " + String(customCount) + " 句自定义格言";
  if (miss.length()) pageMsg += "；字库没有、已跳过：" + miss;
  redirectHome();
}

// 文件方式上传格言（multipart，边收边存，最多 1KB）
static char     upBuf[1024];
static uint16_t upLen = 0;
static bool     upTrunc = false;      // 文件超过 1KB 只读前半段

void handleUploadData() {
  HTTPUpload &up = server.upload();
  if (up.status == UPLOAD_FILE_START) {
    upLen = 0;
    upTrunc = false;
    upBuf[0] = 0;
  } else if (up.status == UPLOAD_FILE_WRITE) {
    if (upLen + up.currentSize < sizeof(upBuf)) {
      memcpy(upBuf + upLen, up.buf, up.currentSize);
      upLen += up.currentSize;
      upBuf[upLen] = 0;
    } else {
      upTrunc = true;
    }
  }
}

void handleUploadDone() {
  String miss = parseMaxims(upBuf);
  saveMaxims();
  pageMsg = "文件已导入 " + String(customCount) + " 句";
  if (upTrunc) pageMsg += "（文件超过 1KB，只读了前面部分）";
  if (miss.length()) pageMsg += "；字库没有、已跳过：" + miss;
  redirectHome();
}

void handleDelMaxim() {
  int i = server.arg("i").toInt();
  if (i >= 0 && i < customCount) {
    for (uint8_t k = i; k + 1 < customCount; k++) strcpy(customLines[k], customLines[k + 1]);
    customCount--;
    saveMaxims();
    pageMsg = "已删除一句";
  }
  redirectHome();
}

void handleResetMaxims() {
  customCount = 0;
  saveMaxims();
  pageMsg = "已清空自定义，只播内置格言";
  redirectHome();
}

void handleNextMaxim() {
  nextMaxim();
  redirectHome();
}

// ===================== 模式 / 字幕 / 图片 =====================
void handleMode() {
  int m = server.arg("m").toInt();
  if (m < 0 || m > MODE_IMG) m = MODE_CLOCK;

  if (m == MODE_IMG) {
    if (server.hasArg("i")) {
      loadImage(server.arg("i").toInt());
    } else if (imgIdx < 0) {
      for (int k = 0; k < IMG_SLOTS; k++) if (slotUsed(k)) { loadImage(k); break; }
    }
  }
  setMode((uint8_t)m);
  pageMsg = (m == MODE_CLOCK) ? "已切到时钟"
          : (m == MODE_TEXT ? "已切到滚动字幕" : "已切到图片模式");
  redirectHome();
}

// 字幕保存：只留字库里有的字，最多 120 个
void handleText() {
  String t = server.arg("t");
  String out;
  const char *p = t.c_str();
  int n = 0;
  while (*p && n < 120) {
    const char *q = p;
    uint16_t cp = utf8Next(&q);
    if (cp == '\n' || cp == '\r') { p = q; continue; }
    if (!findGlyph(cp)) { p = q; continue; }
    for (const char *r = p; r < q; r++) out += *r;
    p = q;
    n++;
  }
  if (out.length() > MARQ_BYTES - 1) out = out.substring(0, MARQ_BYTES - 1);

  prefs.begin("cfg", false);
  prefs.putString("marq", out);
  prefs.end();

  uint16_t len = out.length();
  memcpy(marqText, out.c_str(), len);
  marqText[len] = 0;

  setMode(MODE_TEXT);
  pageMsg = "字幕已保存，共 " + String(n) + " 个字";
  redirectHome();
}

static uint8_t  imgUp[IMG_BYTES];
static uint16_t imgUpLen = 0;

void handleImgData() {
  HTTPUpload &up = server.upload();
  if (up.status == UPLOAD_FILE_START) {
    imgUpLen = 0;
  } else if (up.status == UPLOAD_FILE_WRITE) {
    if (imgUpLen + up.currentSize <= IMG_BYTES) {
      memcpy(imgUp + imgUpLen, up.buf, up.currentSize);
      imgUpLen += up.currentSize;
    }
  }
}

void handleImgDone() {
  if (imgUpLen != IMG_BYTES) {
    pageMsg = "图片数据不完整（收到 " + String(imgUpLen) + " 字节，应为 1024），再试一次";
    redirectHome();
    return;
  }
  int slot = -1;
  for (int i = 0; i < IMG_SLOTS; i++) if (!slotUsed(i)) { slot = i; break; }
  if (slot < 0) slot = (imgIdx >= 0) ? imgIdx : 0;

  char path[16];
  imgPath(path, sizeof(path), slot);
  File f = LittleFS.open(path, "w");
  bool ok = f && (f.write(imgUp, IMG_BYTES) == IMG_BYTES);
  if (f) f.close();
  if (!ok) {
    pageMsg = "写入 Flash 失败（LittleFS 没挂上？）";
    redirectHome();
    return;
  }
  loadImage(slot);
  setMode(MODE_IMG);
  pageMsg = "图片已存到第 " + String(slot + 1) + " 张，已切到图片模式";
  redirectHome();
}

void handleImgDel() {
  int i = server.arg("i").toInt();
  if (i >= 0 && i < IMG_SLOTS) {
    char path[16];
    imgPath(path, sizeof(path), i);
    LittleFS.remove(path);
    if (imgIdx == i) { imgIdx = -1; imgDirty = true; }
    pageMsg = "已删除第 " + String(i + 1) + " 张";
  }
  redirectHome();
}

void handleStatus() {
  String j = "{\"ip\":\"" + WiFi.localIP().toString() + "\",";
  j += "\"rssi\":" + String(WiFi.RSSI()) + ",";
  j += "\"bright\":" + String(brightness) + ",";
  j += "\"maxim\":\"" + String(maximTotal ? maximPool[maximIdx] : "") + "\",";
  j += "\"custom\":" + String(customCount) + ",";
  j += "\"font\":" + String(CN_FONT_COUNT) + ",";
  j += "\"weather\":\"" + String(wxValid ? wmoChar(wxCode) : "--") + " " + String(wxTemp) + "C\",";
  j += "\"heap\":" + String(ESP.getFreeHeap()) + "}";
  server.send(200, "application/json", j);
}

void setupWeb() {
  server.on("/", handleRoot);
  server.on("/save", HTTP_POST, handleSave);
  server.on("/maxims", HTTP_POST, handleSaveMaxims);
  server.on("/upload", HTTP_POST, handleUploadDone, handleUploadData);
  server.on("/del", handleDelMaxim);
  server.on("/reset", handleResetMaxims);
  server.on("/next", handleNextMaxim);
  server.on("/mode", handleMode);
  server.on("/text", HTTP_POST, handleText);
  server.on("/img", HTTP_POST, handleImgDone, handleImgData);
  server.on("/imgdel", handleImgDel);
  server.on("/status", handleStatus);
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
  loadMaxims();
  if (!LittleFS.begin(true)) Serial.println("[FS] LittleFS 挂载失败，图片功能不可用");
  if (imgIdx >= 0) loadImage(imgIdx);
  setupHUB75();

  maximIdx    = maximTotal ? esp_random() % maximTotal : 0;   // 每次上电随机一句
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

  // 字幕 / 图片模式：不依赖网络，自己跑自己的
  if (dispMode == MODE_TEXT) { drawMarquee(); delay(10); return; }
  if (dispMode == MODE_IMG)  { drawImage();   delay(20); return; }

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
