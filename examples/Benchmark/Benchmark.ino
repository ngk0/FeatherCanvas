// Benchmark - measure FeatherCanvas on your own hardware.
//
// The numbers in the README were taken on a Feather M0 WiFi driving a 2.4" TFT
// FeatherWing at 24 MHz SPI. Run this to see what your board and panel actually
// do, rather than trusting figures from someone else's bench.
//
// Reports transfer throughput with and without DMA, the cost of a full-window
// push versus a dirty-rectangle push, and the fill rate of fillQuad against
// Adafruit_GFX's fillTriangle.
//
// Results print to serial at 115200 baud.

#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include <FeatherCanvas.h>

#define TFT_CS 9
#define TFT_DC 10

#define CW 120
#define CH 80
#define ITERS 60

Adafruit_ILI9341 tft(TFT_CS, TFT_DC);
FeatherCanvas canvas(CW, CH, 2);

static void banner(const char *s) {
  Serial.println();
  Serial.print(F("--- ")); Serial.print(s); Serial.println(F(" ---"));
}

static void fillPattern() {
  uint16_t *b = canvas.buffer();
  for (int y = 0; y < CH; y++)
    for (int x = 0; x < CW; x++)
      b[y * CW + x] = ((x * 2) << 11) | ((y * 3) << 5) | (x ^ y);
}

static void runBenchmark() {
  Serial.println();
  Serial.println(F("===== FeatherCanvas benchmark ====="));
  Serial.print(F("canvas      : ")); Serial.print(CW); Serial.print('x'); Serial.print(CH);
  Serial.print(F(" at ")); Serial.print(canvas.scale()); Serial.println(F("x"));
  Serial.print(F("buffer      : ")); Serial.print((long)CW * CH * 2); Serial.println(F(" bytes"));
  Serial.print(F("transfer    : "));
  Serial.println(canvas.dmaActive() ? F("DMA") : F("blocking (no DMA channel)"));

  fillPattern();

  // ---- full-window transfer ----
  banner("full window push");
  uint32_t bytes = 0;
  uint32_t t = micros();
  for (int i = 0; i < ITERS; i++) {
    canvas.markAllDirty();
    bytes += canvas.push();
  }
  uint32_t el = micros() - t;
  Serial.print(F("  per frame : ")); Serial.print(el / (float)ITERS / 1000.0f); Serial.println(F(" ms"));
  Serial.print(F("  bytes     : ")); Serial.println(bytes / ITERS);
  Serial.print(F("  per byte  : ")); Serial.print(el / (float)bytes); Serial.println(F(" us"));
  Serial.print(F("  ceiling   : ")); Serial.print(1000000.0f * ITERS / el); Serial.println(F(" fps"));

  // ---- dirty-rectangle transfer, quarter of the canvas ----
  banner("dirty rect push (quarter area)");
  bytes = 0;
  t = micros();
  for (int i = 0; i < ITERS; i++) {
    canvas.setContentBounds(CW / 4, CH / 4, CW / 2, CH / 2);
    bytes += canvas.push();
  }
  el = micros() - t;
  Serial.print(F("  per frame : ")); Serial.print(el / (float)ITERS / 1000.0f); Serial.println(F(" ms"));
  Serial.print(F("  bytes     : ")); Serial.println(bytes / ITERS);
  Serial.print(F("  ceiling   : ")); Serial.print(1000000.0f * ITERS / el); Serial.println(F(" fps"));

  // ---- rasteriser ----
  banner("rasteriser, 500 quads");
  const int16_t qx[4] = {10, 100, 92, 18};
  const int16_t qy[4] = {12, 20, 68, 60};

  t = micros();
  for (int i = 0; i < 500; i++) canvas.fillQuad(qx, qy, i & 0xFFFF);
  const uint32_t elQuad = micros() - t;

  t = micros();
  for (int i = 0; i < 500; i++) {
    canvas.gfx().fillTriangle(qx[0], qy[0], qx[1], qy[1], qx[2], qy[2], i & 0xFFFF);
    canvas.gfx().fillTriangle(qx[0], qy[0], qx[2], qy[2], qx[3], qy[3], i & 0xFFFF);
  }
  const uint32_t elTri = micros() - t;

  Serial.print(F("  fillQuad      : ")); Serial.print(elQuad / 500.0f); Serial.println(F(" us/quad"));
  Serial.print(F("  2x fillTriangle: ")); Serial.print(elTri / 500.0f); Serial.println(F(" us/quad"));
  Serial.print(F("  speedup       : ")); Serial.print(elTri / (float)elQuad); Serial.println(F("x"));

  // ---- span fill ----
  //
  // Both routines end up writing the same buffer. The difference is purely how
  // they get there: Adafruit_GFX dispatches a virtual writePixel() per pixel,
  // fillSpan() stores directly, in 32-bit pairs.
  banner("span fill, 2000 full-width rows");
  const int SPANS = 2000;

  t = micros();
  for (int i = 0; i < SPANS; i++) canvas.fillSpan(0, i % CH, CW, i & 0xFFFF);
  const uint32_t elSpan = micros() - t;

  t = micros();
  for (int i = 0; i < SPANS; i++) canvas.gfx().drawFastHLine(0, i % CH, CW, i & 0xFFFF);
  const uint32_t elHLine = micros() - t;

  Serial.print(F("  fillSpan      : ")); Serial.print(elSpan / (float)SPANS);
  Serial.print(F(" us/row  (")); Serial.print(elSpan * 1000.0f / (SPANS * (float)CW));
  Serial.println(F(" ns/px)"));
  Serial.print(F("  drawFastHLine : ")); Serial.print(elHLine / (float)SPANS);
  Serial.print(F(" us/row  (")); Serial.print(elHLine * 1000.0f / (SPANS * (float)CW));
  Serial.println(F(" ns/px)"));
  Serial.print(F("  speedup       : ")); Serial.print(elHLine / (float)elSpan); Serial.println(F("x"));

  Serial.println();
  Serial.println(F("done"));
}

void setup() {
  Serial.begin(115200);
  const uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 4000) delay(10);

  tft.begin(24000000);
  tft.setRotation(1);
  tft.fillScreen(ILI9341_BLACK);

  if (!canvas.begin(&tft, 40, 30)) {
    Serial.println(F("canvas allocation failed"));
    while (true) delay(1000);
  }
}

void loop() {
  // Repeated rather than run once from setup(): on native-USB boards the port
  // does not enumerate until after setup() has finished, so a single run would
  // scroll past before any monitor could attach.
  runBenchmark();
  delay(12000);
}
