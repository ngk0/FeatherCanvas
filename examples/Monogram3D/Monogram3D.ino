// Monogram3D - rotating extruded 3D monogram, demonstrating dirty-rect updates.
//
// Unlike the Effects sketch, the background here is static and only the logo
// moves. Declaring the logo's bounding box each frame lets FeatherCanvas send
// just the union of where it is and where it was, roughly halving the bytes
// pushed and nearly doubling the frame rate.
//
// Each letter stroke is a quad extruded into a prism. Every frame the 8 verts
// per prism are rotated, perspective-projected, backface-culled, depth sorted
// and painted far-to-near.
//
// Measured on a Feather M0 WiFi + 2.4" TFT FeatherWing: ~35 fps.

#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include <FeatherCanvas.h>
#include <math.h>

#define TFT_CS 9
#define TFT_DC 10

#define CW 120
#define CH 80
#define DEPTH 8.0f
#define FOCAL 260.0f
#define SCALE 0.95f

// Light direction, pre-normalised
#define LX 0.40f
#define LY 0.50f
#define LZ 0.77f

Adafruit_ILI9341 tft(TFT_CS, TFT_DC);
FeatherCanvas canvas(CW, CH, 2);

struct Stroke { float x[4], y[4]; uint8_t r, g, b; };

// Letterforms in model space: x spans -47..48, y spans -30..30.
static const Stroke STROKES[] = {
  {{-47, -39, -39, -47}, {-30, -30,  30,  30},  40, 220, 255},  // N left post
  {{-19, -11, -11, -19}, {-30, -30,  30,  30},  40, 220, 255},  // N right post
  {{-47, -39, -11, -19}, { 30,  30, -30, -30},  40, 220, 255},  // N diagonal
  {{  7,  16,  16,   7}, {-30, -30,  30,  30}, 255,  60, 180},  // K spine
  {{ 16,  39,  48,  16}, {  6,  30,  30,  -3}, 255,  60, 180},  // K upper arm
  {{ 16,  39,  48,  16}, { -6, -30, -30,   3}, 255,  60, 180},  // K lower arm
};
#define NSTROKE (sizeof(STROKES) / sizeof(STROKES[0]))
static Stroke S[NSTROKE];

// Side faces are ordered so their normals point outward given a CCW base quad.
// The obvious {0,1,5,4} ordering yields inward normals and breaks culling.
static const uint8_t FACES[6][4] = {
  {0, 1, 2, 3}, {7, 6, 5, 4}, {0, 4, 5, 1}, {1, 5, 6, 2}, {2, 6, 7, 3}, {3, 7, 4, 0},
};

struct Face { int16_t px[4], py[4]; float z; uint16_t color; };

static inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}

// The hand-authored quads are not consistently wound (the N diagonal and K
// upper arm come out clockwise), which would break backface culling. Normalise
// once at boot so every face normal genuinely points outward.
static void normaliseWinding() {
  for (uint8_t i = 0; i < NSTROKE; i++) {
    S[i] = STROKES[i];
    float a = 0;
    for (uint8_t j = 0; j < 4; j++) {
      const uint8_t k = (j + 1) & 3;
      a += S[i].x[j] * S[i].y[k] - S[i].x[k] * S[i].y[j];
    }
    if (a < 0) {
      float tx = S[i].x[1], ty = S[i].y[1];
      S[i].x[1] = S[i].x[3]; S[i].y[1] = S[i].y[3];
      S[i].x[3] = tx;        S[i].y[3] = ty;
    }
  }
}

static inline uint16_t backdropAt(int y) {
  const uint8_t v = 4 + (uint8_t)((10 * y) / CH);
  return rgb565(v >> 1, v >> 1, v + 10);
}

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
  normaliseWinding();

  Serial.print(F("DMA: "));
  Serial.println(canvas.dmaActive() ? F("active") : F("polled fallback"));

  // Lay the full backdrop down once; dirty-rect updates only repaint where the
  // logo has travelled, so the gradient would otherwise never appear elsewhere.
  for (int y = 0; y < CH; y++) canvas.gfx().drawFastHLine(0, y, CW, backdropAt(y));
  canvas.markAllDirty();
  canvas.push();
}

void loop() {
  static uint32_t frames = 0, lastReport = 0;
  static Face faces[NSTROKE * 6];

  const uint32_t ms = millis();
  const float ay = ms * 0.0018f;
  const float ax = 0.28f * sinf(ms * 0.00055f);
  const float cy = cosf(ay), sy = sinf(ay), cx = cosf(ax), sx = sinf(ax);

  int nf = 0;
  int16_t bx0 = CW, by0 = CH, bx1 = -1, by1 = -1;

  for (uint8_t s = 0; s < NSTROKE; s++) {
    float vx[8], vy[8], vz[8];
    int16_t spx[8], spy[8];
    for (uint8_t i = 0; i < 8; i++) {
      const float x = S[s].x[i & 3], y = S[s].y[i & 3];
      const float z = (i < 4) ? DEPTH : -DEPTH;
      const float x1 =  x * cy + z * sy;
      const float z1 = -x * sy + z * cy;
      const float y1 =  y * cx - z1 * sx;
      const float z2 =  y * sx + z1 * cx;
      vx[i] = x1; vy[i] = y1; vz[i] = z2;

      const float f = FOCAL / (FOCAL + z2);
      spx[i] = CW / 2 + x1 * f * SCALE;
      spy[i] = CH / 2 - y1 * f * SCALE;
      if (spx[i] < bx0) bx0 = spx[i];
      if (spx[i] > bx1) bx1 = spx[i];
      if (spy[i] < by0) by0 = spy[i];
      if (spy[i] > by1) by1 = spy[i];
    }

    for (uint8_t k = 0; k < 6; k++) {
      const uint8_t *q = FACES[k];
      const float ux = vx[q[1]] - vx[q[0]], uy = vy[q[1]] - vy[q[0]], uz = vz[q[1]] - vz[q[0]];
      const float wx = vx[q[2]] - vx[q[0]], wy = vy[q[2]] - vy[q[0]], wz = vz[q[2]] - vz[q[0]];
      const float nx = uy * wz - uz * wy;
      const float ny = uz * wx - ux * wz;
      const float nz = ux * wy - uy * wx;

      // Camera sits at z = -FOCAL looking toward +z, so larger z is further
      // away and a face is visible when its outward normal has nz < 0.
      if (nz >= 0.0f) continue;

      float sh = 0.30f;
      const float len = sqrtf(nx * nx + ny * ny + nz * nz);
      if (len > 0.0001f) {
        float d = (nx * LX + ny * LY + nz * LZ) / len;
        if (d < 0) d = -d;
        sh = 0.30f + 0.70f * d;
      }

      Face &fc = faces[nf++];
      for (uint8_t j = 0; j < 4; j++) { fc.px[j] = spx[q[j]]; fc.py[j] = spy[q[j]]; }
      fc.z = (vz[q[0]] + vz[q[1]] + vz[q[2]] + vz[q[3]]) * 0.25f;
      fc.color = rgb565(S[s].r * sh, S[s].g * sh, S[s].b * sh);
    }
  }

  // Painter's algorithm: larger z is further, so paint those first.
  for (int i = 1; i < nf; i++) {
    Face key = faces[i];
    int j = i - 1;
    while (j >= 0 && faces[j].z < key.z) { faces[j + 1] = faces[j]; j--; }
    faces[j + 1] = key;
  }

  // Pad by a pixel to cover integer truncation at the silhouette.
  canvas.setContentBounds(bx0 - 1, by0 - 1, bx1 + 1, by1 + 1);
  const FCRect r = canvas.refreshRect();
  for (int16_t y = r.y0; y <= r.y1; y++)
    canvas.gfx().drawFastHLine(r.x0, y, r.width(), backdropAt(y));

  for (int i = 0; i < nf; i++) canvas.fillQuad(faces[i].px, faces[i].py, faces[i].color);
  canvas.push();

  frames++;
  if (ms - lastReport >= 2000) {
    Serial.print(F("fps ~ "));
    Serial.print((frames * 1000.0f) / (ms - lastReport));
    Serial.print(F("   faces ")); Serial.print(nf);
    Serial.print(F("/")); Serial.print((int)(NSTROKE * 6));
    // Repeated here rather than only in setup(): a native-USB port does not
    // enumerate until setup() has returned, so that line is easily missed.
    Serial.print(F("   transfer "));
    Serial.println(canvas.dmaActive() ? F("DMA") : F("blocking"));
    frames = 0;
    lastReport = ms;
  }
}
