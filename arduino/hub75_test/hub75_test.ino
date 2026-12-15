/**
 * HUB75 点亮自检（P2.5 128x64 1/32 扫描） - ESP32-D0WD-V3
 * 烧录后开串口 115200，先看 dma->begin() 返回值。
 */

#include <ESP32-HUB75-MatrixPanel-I2S-DMA.h>

// ============ 1. 屏参 ============
#define PANEL_W 128
#define PANEL_H 64
#define P_E     18          // 1/32 扫描必须接 E，不接会全黑或只亮一半
#define CHAIN_LEN 1

// 显存：8bit=64KB，6bit=48KB，4bit=32KB。begin() 失败就依次往下调
#define COLOR_DEPTH 8

// 刷新时钟：HZ_8M / HZ_10M / HZ_15M / HZ_16M / HZ_20M（必须带类名前缀）
#define I2S_CLK HUB75_I2S_CFG::HZ_20M

// ============ 2. 驱动芯片：P2.5 多为 FM6126A 或 ICN2038S ============
// #define PANEL_DRIVER_CHIP HUB75_I2S_CFG::FM6126A
// #define PANEL_DRIVER_CHIP HUB75_I2S_CFG::ICN2038S

// ============ 3. 时钟相位：少数模组需要反过来 ============
#define CLK_PHASE true

// ============ 4. 引脚：S3 的接法不能照搬 ============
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
  delay(1500);
  Serial.println();
  Serial.println("==== HUB75 自检 P2.5 128x64 ====");
  Serial.printf("屏参: %d x %d, 串联 %d, E=%d\n", PANEL_W, PANEL_H, CHAIN_LEN, P_E);
  Serial.printf("预计单缓冲显存 %d KB\n", (PANEL_W * PANEL_H / 2) * COLOR_DEPTH * 2 / 1024);
  Serial.printf("接线: R1=%d G1=%d B1=%d R2=%d G2=%d B2=%d\n", P_R1, P_G1, P_B1, P_R2, P_G2, P_B2);
  Serial.printf("      A=%d B=%d C=%d D=%d E=%d CLK=%d LAT=%d OE=%d\n",
                P_A, P_B, P_C, P_D, P_E, P_CLK, P_LAT, P_OE);
  Serial.printf("建对象前 free heap = %d\n", ESP.getFreeHeap());

  HUB75_I2S_CFG cfg(PANEL_W, PANEL_H, CHAIN_LEN);
  cfg.gpio.r1  = P_R1;  cfg.gpio.g1  = P_G1;  cfg.gpio.b1 = P_B1;
  cfg.gpio.r2  = P_R2;  cfg.gpio.g2  = P_G2;  cfg.gpio.b2 = P_B2;
  cfg.gpio.a   = P_A;   cfg.gpio.b   = P_B;   cfg.gpio.c  = P_C;
  cfg.gpio.d   = P_D;   cfg.gpio.e   = P_E;
  cfg.gpio.clk = P_CLK; cfg.gpio.lat = P_LAT; cfg.gpio.oe = P_OE;

  cfg.double_buff = false;      // 经典 ESP32 内存紧，先单缓冲
  cfg.clkphase    = CLK_PHASE;
  cfg.i2sspeed    = I2S_CLK;    // 默认 10M，闪就往上升
  cfg.setPixelColorDepthBits(COLOR_DEPTH);

#ifdef PANEL_DRIVER_CHIP
  cfg.driver = PANEL_DRIVER_CHIP;
  Serial.println("驱动芯片: 已手动指定");
#else
  Serial.println("驱动芯片: 默认 SHIFTREG");
#endif

  dma = new MatrixPanel_I2S_DMA(cfg);
  inited = dma->begin();

  Serial.printf(">>> dma->begin() = %d   (1=成功 0=失败)\n", inited);
  Serial.printf(">>> 初始化后 free heap = %d\n", ESP.getFreeHeap());

  if (inited) {
    dma->setBrightness8(255);
    Serial.println("自检顺序: 红 -> 绿 -> 蓝 -> 白 -> 逐行白线 -> 边框+文字");
  } else {
    Serial.println("!! 初始化失败：内存不足或引脚冲突，屏不会亮");
  }
}

void solid(uint8_t r, uint8_t g, uint8_t b, const char *name) {
  Serial.printf("显示: %s\n", name);
  dma->fillScreen(dma->color565(r, g, b));
  delay(2000);
}

void loop() {
  if (!inited) {
    delay(1500);
    Serial.printf("[存活] free heap = %d\n", ESP.getFreeHeap());
    return;
  }

  solid(255, 0, 0, "全红");
  solid(0, 255, 0, "全绿");
  solid(0, 0, 255, "全蓝");
  solid(255, 255, 255, "全白");

  Serial.println("显示: 逐行白线");
  for (int y = 0; y < PANEL_H; y += 2) {
    dma->fillScreen(0);
    dma->drawFastHLine(0, y, PANEL_W, dma->color565(255, 255, 255));
    delay(100);
  }

  Serial.println("显示: 边框+文字");
  dma->fillScreen(0);
  dma->drawRect(0, 0, PANEL_W, PANEL_H, dma->color565(0, 128, 255));
  dma->setTextColor(dma->color565(255, 255, 0));
  dma->setTextSize(1);
  dma->setCursor(2, 4);
  dma->print("HUB75");
  dma->setCursor(2, 16);
  dma->print("OK");
  delay(4000);
}
