/**
 * 像素时钟 - ESP32-D0WD-V3 (4MB Flash, 无 PSRAM) - Arduino IDE 版
 *
 * 开发板设置（Tools 菜单）：
 *   开发板        : ESP32 Dev Module
 *   Flash Size    : 4MB (32Mb)
 *   Partition     : Huge APP (3MB No OTA/1MB SPIFFS)   <-- 无 OTA，直接用
 *   PSRAM         : Disabled
 *   Flash Mode    : DIO
 *   CPU Frequency : 240MHz
 *   Upload Speed  : 921600
 *
 * 需要安装的库（库管理器搜索安装）：
 *   1. Adafruit GFX Library（会连带装 Adafruit BusIO）
 *   2. ESP32 HUB75 LED MATRIX PANEL DMA Display（作者 mrcodetastic）
 */

#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <time.h>
#include <ESP32-HUB75-MatrixPanel-I2S-DMA.h>

// ===================== 屏参 =====================
#define PANEL_W   128     // P3 64x32 就改 64 / 32
#define PANEL_H   64
#define CHAIN_LEN 1

// ===================== 时间 =====================
#define TZ_OFFSET (8 * 3600)
#define NTP1 "ntp.aliyun.com"
#define NTP2 "ntp.tencent.com"

// ===================== HUB75 引脚（按本板可用引脚分配）=====================
// 本板无 GPIO16/17；空闲脚只有 2 / 5 / 12 / 14 / 15 / 34 / 35
// 禁用：GPIO6-11(Flash) / GPIO34,35(仅输入) / GPIO12,15(strapping)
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

void showNoWifi() {
  dma->clearScreen();
  dma->setTextColor(dma->color565(255, 0, 0));
  dma->setTextSize(1);
  dma->setCursor(4, 28);
  dma->print("NO WIFI");
}

void drawClock() {
  time_t now = time(nullptr);
  struct tm t;
  localtime_r(&now, &t);
  char buf[12];
  strftime(buf, sizeof(buf), "%H:%M:%S", &t);

  dma->clearScreen();
  dma->setTextColor(dma->color565(0, 255, 0));
  dma->setTextSize(2);
  dma->setCursor(8, 24);
  dma->print(buf);
}

void setupHUB75() {
  HUB75_I2S_CFG cfg(PANEL_W, PANEL_H, CHAIN_LEN);
  cfg.gpio.r1  = P_R1;  cfg.gpio.g1  = P_G1;  cfg.gpio.b1 = P_B1;
  cfg.gpio.r2  = P_R2;  cfg.gpio.g2  = P_G2;  cfg.gpio.b2 = P_B2;
  cfg.gpio.a   = P_A;   cfg.gpio.b   = P_B;   cfg.gpio.c  = P_C;
  cfg.gpio.d   = P_D;   cfg.gpio.e   = P_E;
  cfg.gpio.clk = P_CLK; cfg.gpio.lat = P_LAT; cfg.gpio.oe = P_OE;

  cfg.double_buff    = true;   // 内存不够/反复重启就改 false
  cfg.latch_blanking = 2;
  // cfg.driver = HUB75_I2S_CFG::FM6126A;

  dma = new MatrixPanel_I2S_DMA(cfg);
  dma->begin();
  dma->setBrightness8(brightness);
  dma->clearScreen();
}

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
  h += "<button type='submit' style='padding:8px 16px'>保存并重启</button>";
  h += "</form></body></html>";
  server.send(200, "text/html; charset=utf-8", h);
}

void handleSave() {
  String s = server.arg("s");
  String p = server.arg("p");
  int b = server.arg("b").toInt();
  if (b < 0)   b = 0;
  if (b > 255) b = 255;

  saveCfg(s, p.length() ? p : pass, (uint8_t)b);
  server.send(200, "text/plain; charset=utf-8", "已保存，正在重启");
  delay(600);
  ESP.restart();
}

void handleStatus() {
  String j = "{\"ip\":\"" + WiFi.localIP().toString() + "\",";
  j += "\"rssi\":" + String(WiFi.RSSI()) + ",";
  j += "\"bright\":" + String(brightness) + ",";
  j += "\"heap\":" + String(ESP.getFreeHeap()) + "}";
  server.send(200, "application/json", j);
}

void setupWeb() {
  server.on("/", handleRoot);
  server.on("/save", HTTP_POST, handleSave);
  server.on("/status", handleStatus);
  server.begin();
}

bool wifiConnect(uint8_t tries) {
  if (!ssid.length()) return false;
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid.c_str(), pass.c_str());
  for (uint8_t i = 0; i < tries && WiFi.status() != WL_CONNECTED; i++) {
    delay(500);
  }
  return WiFi.status() == WL_CONNECTED;
}

void setup() {
  Serial.begin(115200);
  loadCfg();
  setupHUB75();

  if (!wifiConnect(30)) {
    Serial.println("WiFi 未连接，进入 AP 配网");
    showNoWifi();
    WiFi.mode(WIFI_AP);
    WiFi.softAP("PixelClock-Setup");
    setupWeb();
    return;
  }

  Serial.print("IP: ");
  Serial.println(WiFi.localIP());
  configTime(TZ_OFFSET, 0, NTP1, NTP2);
  setupWeb();
}

void loop() {
  server.handleClient();

  static uint8_t  lastSec   = 255;
  static uint32_t lastRetry = 0;

  if (WiFi.status() == WL_CONNECTED) {
    time_t now = time(nullptr);
    if (now > 1600000000) {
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
      configTime(TZ_OFFSET, 0, NTP1, NTP2);
    } else {
      showNoWifi();
      lastSec = 255;
    }
  }

  delay(20);
}
