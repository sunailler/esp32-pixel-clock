/**
 * HUB75 点亮自检 - ESP32-D0WD-V3（不连 WiFi，只测屏）
 * 烧录后看串口 115200，再对照屏上画面判断问题在哪。
 */

#include <ESP32-HUB75-MatrixPanel-I2S-DMA.h>

// ==================== 按实际屏改这三行 ====================
#define PANEL_W   128
#define PANEL_H   64
#define CHAIN_LEN 1

// 驱动芯片是 FM6126A / ICN2038S 时取消下一行注释
// #define PANEL_DRIVER_CHIP HUB75_I2S_CFG::FM6126A

// 1/16 扫描屏（32 行高）把 E 改成 -1
#define P_E 18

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
#define P_CLK 14
#define P_LAT 5
#define P_OE  4

MatrixPanel_I2S_DMA *dma = nullptr;
bool inited = false;

void setup() {
  Serial.begin(115200);
  delay(1200);
  Serial.println();
  Serial.println("==== HUB75 自检开始 ====");
  Serial.printf("屏: %dx%d  串联:%d  双缓冲:OFF\n", PANEL_W, PANEL_H, CHAIN_LEN);
  Serial.printf("引脚: R1=%d G1=%d B1=%d R2=%d G2=%d B2=%d A=%d B=%d C=%d D=%d E=%d CLK=%d LAT=%d OE=%d\n",
                P_R1, P_G1, P_B1, P_R2, P_G2, P_B2, P_A, P_B, P_C, P_D, P_E, P_CLK, P_LAT, P_OE);
  Serial.printf("建对象前 free heap = %d 字节\n", ESP.getFreeHeap());

  HUB75_I2S_CFG cfg(PANEL_W, PANEL_H, CHAIN_LEN);
  cfg.gpio.r1  = P_R1;  cfg.gpio.g1  = P_G1;  cfg.gpio.b1 = P_B1;
  cfg.gpio.r2  = P_R2;  cfg.gpio.g2  = P_G2;  cfg.gpio.b2 = P_B2;
  cfg.gpio.a   = P_A;   cfg.gpio.b   = P_B;   cfg.gpio.c  = P_C;
  cfg.gpio.d   = P_D;   cfg.gpio.e   = P_E;
  cfg.gpio.clk = P_CLK; cfg.gpio.lat = P_LAT; cfg.gpio.oe = P_OE;

  cfg.double_buff    = false;
  cfg.latch_blanking = 2;
#ifdef PANEL_DRIVER_CHIP
  cfg.driver = PANEL_DRIVER_CHIP;
  Serial.println("驱动芯片: 已指定");
#else
  Serial.println("驱动芯片: 默认 SHIFTREG（花屏时试 FM6126A）");
#endif

  dma = new MatrixPanel_I2S_DMA(cfg);
  inited = dma->begin();

  Serial.printf("dma->begin() = %d  (1=成功 0=失败)\n", inited);
  Serial.printf("初始化后 free heap = %d 字节\n", ESP.getFreeHeap());

  if (inited) {
    dma->setBrightness8(200);
    Serial.println("自检顺序：红 -> 绿 -> 蓝 -> 白 -> 全屏亮格 -> 文字");
  } else {
    Serial.println("!! 初始化失败，屏不会亮：显存不足或引脚冲突");
  }
}

void solid(uint8_t r, uint8_t g, uint8_t b, const char *name) {
  Serial.printf("显示: %s\n", name);
  dma->fillScreen(dma->color565(r, g, b));
  delay(2000);
}

void loop() {
  if (!inited) {
    delay(1000);
    Serial.printf("[存活检查] free heap = %d\n", ESP.getFreeHeap());
    return;
  }

  solid(255, 0, 0, "全红");
  solid(0, 255, 0, "全绿");
  solid(0, 0, 255, "全蓝");
  solid(255, 255, 255, "全白");

  Serial.println("显示: 逐行扫描格");
  for (int y = 0; y < PANEL_H; y += 4) {
    dma->fillScreen(0);
    dma->drawFastHLine(0, y, PANEL_W, dma->color565(255, 255, 255));
    delay(120);
  }

  Serial.println("显示: 边框+文字");
  dma->fillScreen(0);
  dma->drawRect(0, 0, PANEL_W, PANEL_H, dma->color565(0, 128, 255));
  dma->setTextColor(dma->color565(255, 255, 0));
  dma->setTextSize(2);
  dma->setCursor(8, 20);
  dma->print("ESP32");
  dma->setTextSize(1);
  dma->setCursor(8, 44);
  dma->print("HUB75 OK");
  delay(4000);
}
