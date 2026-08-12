// HelloCanvas - the smallest useful FeatherCanvas sketch.
//
// A ball bounces around a static background. Because only the ball moves, the
// sketch declares its bounding box each frame and FeatherCanvas transfers just
// the union of where the ball is and where it was. Everything else stays put
// and costs nothing.
//
// Compare with markAllDirty(), which sends the whole window every frame. On a
// Feather M0 WiFi at 24 MHz SPI this runs at about 615 fps; the same sketch
// sending the full 240x160 window every frame manages 34.

#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include <FeatherCanvas.h>

#define TFT_CS 9
#define TFT_DC 10

#define CW 120
#define CH 80
#define BALL_R 7

Adafruit_ILI9341 tft(TFT_CS, TFT_DC);
FeatherCanvas canvas(CW, CH, 2);   // drawn at 240x160 on screen

float bx = 30, by = 25, vx = 1.35f, vy = 0.95f;

static uint16_t backgroundAt(int y) {
  const uint8_t v = 3 + (8 * y) / CH;
  return ((v >> 1) << 11) | ((v >> 1) << 6) | (v + 8);
}

void setup() {
  Serial.begin(115200);

  tft.begin(24000000);
  tft.setRotation(1);
  tft.fillScreen(ILI9341_BLACK);

  if (!canvas.begin(&tft, 40, 30)) {
    Serial.println(F("canvas allocation failed"));
    while (true) delay(1000);
  }

  // Paint the background once. Dirty-rect updates only repaint where the ball
  // travels, so anywhere it never visits keeps whatever was drawn here.
  for (int y = 0; y < CH; y++)
    canvas.gfx().drawFastHLine(0, y, CW, backgroundAt(y));
  canvas.markAllDirty();
  canvas.push();
}

// Prints from loop() rather than setup() because a native-USB port does not
// enumerate until setup() has returned, so anything printed there is lost.
static void report() {
  static uint32_t frames = 0, last = 0;
  frames++;
  const uint32_t now = millis();
  if (now - last >= 2000) {
    Serial.print(frames * 1000.0f / (now - last));
    Serial.print(F(" fps, transfer "));
    Serial.println(canvas.dmaActive() ? F("DMA") : F("blocking"));
    frames = 0;
    last = now;
  }
}

void loop() {
  bx += vx;
  by += vy;
  if (bx < BALL_R || bx > CW - BALL_R) vx = -vx;
  if (by < BALL_R || by > CH - BALL_R) vy = -vy;

  canvas.setContentBounds(bx - BALL_R - 1, by - BALL_R - 1,
                          bx + BALL_R + 1, by + BALL_R + 1);

  const FCRect r = canvas.refreshRect();
  for (int16_t y = r.y0; y <= r.y1; y++)
    canvas.gfx().drawFastHLine(r.x0, y, r.width(), backgroundAt(y));

  canvas.gfx().fillCircle(bx, by, BALL_R, 0x07FF);
  canvas.gfx().drawCircle(bx, by, BALL_R, 0xFFFF);

  canvas.push();
  report();
}
