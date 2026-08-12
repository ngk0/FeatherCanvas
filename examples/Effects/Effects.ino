// Effects - full-screen demoscene effects on an ILI9341 FeatherWing.
//
// Renders a 120x80 canvas, pixel-doubled to 240x160 on screen. These effects
// change every pixel every frame, so markAllDirty() is used and the full frame
// ships each time. That transfer is what caps the frame rate, not the effect
// maths.
//
// Every inner loop here is deliberately free of division and floating point.
// The SAMD21 is a 48 MHz Cortex-M0+ with no FPU and no hardware divide, so a
// single divide per pixel across 9,600 pixels would blow the frame budget.
//
// Measured on a Feather M0 WiFi + 2.4" TFT FeatherWing:
//   plasma 28.9 fps | rotozoom 29.1 | starfield 30.6 | metaballs 17.9

#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include <FeatherCanvas.h>
#include <math.h>

#define TFT_CS 9
#define TFT_DC 10

#define CW 120
#define CH 80

Adafruit_ILI9341 tft(TFT_CS, TFT_DC);
FeatherCanvas canvas(CW, CH, 2);

int8_t sinTab[256];
uint16_t palette[256];
uint16_t *buf;

static inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}

// Three phase-shifted cosines give a spectrum that wraps without a seam, so
// scrolling through the palette never flashes.
static void buildPalette(uint8_t mode) {
  for (int i = 0; i < 256; i++) {
    const float a = i * (2.0f * PI / 256.0f);
    uint8_t r, g, b;
    if (mode == 0) {
      r = 128 + 127 * cosf(a); g = 80 + 79 * cosf(a - 2.1f); b = 40 + 39 * cosf(a - 4.2f);
    } else if (mode == 1) {
      r = 128 + 127 * cosf(a); g = 128 + 127 * cosf(a - 2.1f); b = 160 + 95 * cosf(a - 4.2f);
    } else {
      r = 60 + 59 * cosf(a - 4.2f); g = 120 + 119 * cosf(a - 2.1f); b = 160 + 95 * cosf(a);
    }
    palette[i] = rgb565(r, g, b);
  }
}

static void fxPlasma(uint32_t t) {
  const uint8_t t1 = t >> 4, t2 = t >> 5, t3 = t >> 3;
  uint16_t *p = buf;
  for (int y = 0; y < CH; y++) {
    const int sy = sinTab[(uint8_t)(y * 3 + t2)];
    for (int x = 0; x < CW; x++) {
      const int v = sinTab[(uint8_t)(x * 2 + t1)] + sy + sinTab[(uint8_t)((x + y) + t3)];
      *p++ = palette[(uint8_t)((v + 384) >> 1)];
    }
  }
}

// Affine texture sampling stepped incrementally: two adds per pixel, no
// multiply and no divide inside the loop.
static void fxRotozoom(uint32_t t) {
  const float a = t * 0.0012f;
  const float z = 1.6f + 1.2f * sinf(t * 0.0007f);
  const int32_t dudx = cosf(a) * z * 65536.0f;
  const int32_t dvdx = sinf(a) * z * 65536.0f;
  int32_t u0 = (t * 0.05f) * 65536.0f - (dudx * (CW / 2) - dvdx * (CH / 2));
  int32_t v0 = (t * 0.03f) * 65536.0f - (dvdx * (CW / 2) + dudx * (CH / 2));

  uint16_t *p = buf;
  for (int y = 0; y < CH; y++) {
    int32_t u = u0, v = v0;
    for (int x = 0; x < CW; x++) {
      *p++ = palette[(uint8_t)((u >> 16) ^ (v >> 16))];
      u += dudx; v += dvdx;
    }
    u0 -= dvdx; v0 += dudx;
  }
}

static struct { int16_t x, y, z; } stars[96];

static void fxStarfield(uint32_t) {
  memset(buf, 0, (uint32_t)CW * CH * 2);
  for (uint8_t i = 0; i < 96; i++) {
    stars[i].z -= 6;
    if (stars[i].z <= 8) {
      stars[i].x = ((i * 37) % 512) - 256;
      stars[i].y = ((i * 71) % 384) - 192;
      stars[i].z = 512;
    }
    const int sx = CW / 2 + (stars[i].x * 96) / stars[i].z;
    const int sy = CH / 2 + (stars[i].y * 96) / stars[i].z;
    if (sx < 0 || sx >= CW || sy < 0 || sy >= CH) continue;
    const uint8_t br = 255 - (stars[i].z >> 1);
    buf[sy * CW + sx] = rgb565(br, br, 255);
  }
}

// Octagonal distance: max(|dx|,|dy|) blended with Manhattan. Close enough to a
// circle for a field function, and avoids sqrt entirely.
static inline int octDist(int dx, int dy) {
  if (dx < 0) dx = -dx;
  if (dy < 0) dy = -dy;
  const int mx = dx > dy ? dx : dy, mn = dx > dy ? dy : dx;
  return mx + (mn >> 1);
}

static void fxMetaballs(uint32_t t) {
  const uint8_t p1 = t >> 4, p2 = t >> 5, p3 = t >> 6;
  const int bx[3] = {CW / 2 + (sinTab[p1] * 40 >> 7),
                     CW / 2 + (sinTab[(uint8_t)(p2 + 80)] * 44 >> 7),
                     CW / 2 + (sinTab[(uint8_t)(p3 + 160)] * 36 >> 7)};
  const int by[3] = {CH / 2 + (sinTab[(uint8_t)(p2 + 40)] * 28 >> 7),
                     CH / 2 + (sinTab[p3] * 30 >> 7),
                     CH / 2 + (sinTab[(uint8_t)(p1 + 120)] * 26 >> 7)};
  uint16_t *p = buf;
  for (int y = 0; y < CH; y++) {
    for (int x = 0; x < CW; x++) {
      int f = 0;
      for (uint8_t b = 0; b < 3; b++) {
        const int d = octDist(x - bx[b], y - by[b]);
        if (d < 60) f += (60 - d) * 3;
      }
      *p++ = palette[(uint8_t)(f > 255 ? 255 : f)];
    }
  }
}

static const char *FX[4] = {"plasma", "rotozoom", "starfield", "metaballs"};
static uint8_t effect = 0;

void setup() {
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 3000) delay(10);

  tft.begin(24000000);
  tft.setRotation(1);
  tft.fillScreen(ILI9341_BLACK);

  if (!canvas.begin(&tft, 40, 30)) {
    Serial.println(F("FATAL: canvas allocation failed"));
    while (true) delay(1000);
  }
  buf = canvas.buffer();
  for (int i = 0; i < 256; i++) sinTab[i] = 127.0f * sinf(i * (2.0f * PI / 256.0f));
  buildPalette(0);

  Serial.print(F("DMA: "));
  Serial.println(canvas.dmaActive() ? F("active") : F("polled fallback"));
}

void loop() {
  static uint32_t frames = 0, lastReport = 0, lastSwitch = 0;
  const uint32_t ms = millis();

  if (ms - lastSwitch >= 8000) {
    lastSwitch = ms;
    effect = (effect + 1) & 3;
    buildPalette(effect == 2 ? 2 : (effect & 1));
    Serial.print(F("effect -> ")); Serial.println(FX[effect]);
  }

  switch (effect) {
    case 0:  fxPlasma(ms);    break;
    case 1:  fxRotozoom(ms);  break;
    case 2:  fxStarfield(ms); break;
    default: fxMetaballs(ms); break;
  }

  canvas.markAllDirty();   // every pixel changed; no dirty-rect win available
  canvas.push();

  frames++;
  if (ms - lastReport >= 2000) {
    Serial.print(FX[effect]);
    Serial.print(F("  fps ~ "));
    Serial.print((frames * 1000.0f) / (ms - lastReport));
    Serial.print(F("   transfer "));
    Serial.println(canvas.dmaActive() ? F("DMA") : F("blocking"));
    frames = 0;
    lastReport = ms;
  }
}
