/*!
 * @file FeatherCanvas.cpp
 *
 * MIT licensed. Copyright (c) 2026 Nate Kocher.
 */

#include "FeatherCanvas.h"
#include <string.h>

// Fill a run of pixels, pairing them into 32-bit stores where alignment allows.
//
// The buffer is RGB565, so a naive fill issues one halfword store per pixel.
// Pairing halves the store count for the bulk of any run longer than a couple
// of pixels. The lead-in test costs one AND and one branch, and a row's parity
// is fixed by the stride, so it resolves the same way for the whole run.
static inline void fcRunFill(uint16_t *p, int32_t n, uint16_t color) {
  if (n <= 0) return;
  if (((uintptr_t)p & 2) != 0) {         // odd address: one pixel to align
    *p++ = color;
    if (--n == 0) return;
  }
  uint32_t *q = (uint32_t *)p;
  const uint32_t c2 = ((uint32_t)color << 16) | color;
  for (int32_t i = n >> 1; i > 0; i--) *q++ = c2;
  if (n & 1) *(uint16_t *)q = color;
}

#if FEATHERCANVAS_DMA_CAPABLE
// Adafruit_ZeroDMA's callback carries no user pointer, so completion state is
// file-static. Consequence: only one FeatherCanvas may hold a DMA channel at a
// time. A second instance still works, falling back to blocking transfers.
static volatile bool fcDmaBusy = false;
static FeatherCanvas *fcDmaOwner = nullptr;
static void fcDmaDone(Adafruit_ZeroDMA *d) {
  (void)d;
  fcDmaBusy = false;
}
#endif

// Default SPI sercom per board.
//
// Note the Adafruit SAMD core builds the Feather M0 with build.board=SAMD_ZERO,
// so the define to test is ARDUINO_SAMD_ZERO. There is no
// ARDUINO_SAMD_FEATHER_M0. Most SAMD21 boards using this define put SPI on
// SERCOM4, but not all of them do, so begin() sanity-checks that the sercom is
// actually an enabled SPI master before writing to it.
//
// Only the Feather M0 mapping is hardware-tested. Pass sercom/dmaTrigger to
// begin() explicitly on anything else.
#if defined(ARDUINO_SAMD_ZERO) || defined(ARDUINO_SAMD_FEATHER_M0)
#define FC_DEF_SERCOM SERCOM4
#define FC_DEF_TRIGGER SERCOM4_DMAC_ID_TX
#elif defined(ADAFRUIT_FEATHER_M4_EXPRESS)
#define FC_DEF_SERCOM SERCOM1
#define FC_DEF_TRIGGER SERCOM1_DMAC_ID_TX
#endif

FeatherCanvas::FeatherCanvas(uint16_t w, uint16_t h, uint8_t scale)
    : _w(w), _h(h), _scale(scale < 1 ? 1 : scale) {}

FeatherCanvas::~FeatherCanvas() {
  delete _canvas;
  free(_row[0]);
  free(_row[1]);
}

bool FeatherCanvas::begin(Adafruit_SPITFT *tft, int16_t originX, int16_t originY,
                          Sercom *sercom, uint8_t dmaTrigger) {
  _tft = tft;
  _ox = originX;
  _oy = originY;

  _canvas = new GFXcanvas16(_w, _h);
  if (!_canvas || !_canvas->getBuffer()) return false;
  _buf = _canvas->getBuffer();

  // One canvas row, scaled horizontally and duplicated vertically, so a whole
  // scaled scanline group ships as a single transfer.
  _rowCap = (uint32_t)_w * _scale * _scale * 2;
  _row[0] = (uint8_t *)malloc(_rowCap);
  _row[1] = (uint8_t *)malloc(_rowCap);
  if (!_row[0] || !_row[1]) return false;

#ifdef FC_DEF_SERCOM
  _sercom = sercom ? sercom : FC_DEF_SERCOM;
  const uint8_t trig = dmaTrigger ? dmaTrigger : FC_DEF_TRIGGER;
#else
  _sercom = sercom;
  const uint8_t trig = dmaTrigger;
#endif

  // Guard against a wrong guess. Writing to a disabled sercom would spin on a
  // DRE flag that never sets, hanging the sketch. If it is not an enabled SPI
  // master, drop to the portable path instead.
  if (_sercom) {
    const bool enabled = _sercom->SPI.CTRLA.bit.ENABLE;
    const bool master = _sercom->SPI.CTRLA.bit.MODE == 0x3;
    if (!enabled || !master) _sercom = nullptr;
  }

#if FEATHERCANVAS_DMA_CAPABLE
  // Adafruit_SPITFT does ship a DMA path, but USE_SPI_DMA is only auto-defined
  // for a fixed list of boards (PyPortal, PyBadge, PyGamer, MONSTER_M4SK,
  // nRF52, Circuit Playground M0). The Feather M0 is not among them, so that
  // path compiles out. Drive the DMAC ourselves instead.
  if (_sercom && trig && fcDmaOwner == nullptr) {
    if (_dma.allocate() == DMA_STATUS_OK) {
      _dma.setTrigger(trig);
      _dma.setAction(DMA_TRIGGER_ACTON_BEAT);
      _desc = _dma.addDescriptor(_row[0], (void *)(&_sercom->SPI.DATA.reg),
                                 _rowCap, DMA_BEAT_SIZE_BYTE,
                                 true,    // walk the source buffer
                                 false);  // hold the destination register
      if (_desc) {
        _dma.setCallback(fcDmaDone);
        _dmaReady = true;
        fcDmaOwner = this;
      }
    }
  }
#endif

  markAllDirty();
  return true;
}

void FeatherCanvas::setContentBounds(int16_t x0, int16_t y0, int16_t x1, int16_t y1) {
  if (x0 < 0) x0 = 0;
  if (y0 < 0) y0 = 0;
  if (x1 > (int16_t)_w - 1) x1 = _w - 1;
  if (y1 > (int16_t)_h - 1) y1 = _h - 1;
  _content = {x0, y0, x1, y1};

  // Union with the previous frame so the vacated area is repainted and resent.
  if (!_prev.valid()) {
    _refresh = _content;
  } else if (!_content.valid()) {
    _refresh = _prev;
  } else {
    _refresh = {(int16_t)min(_content.x0, _prev.x0), (int16_t)min(_content.y0, _prev.y0),
                (int16_t)max(_content.x1, _prev.x1), (int16_t)max(_content.y1, _prev.y1)};
  }
}

void FeatherCanvas::markAllDirty() {
  _content = {0, 0, (int16_t)(_w - 1), (int16_t)(_h - 1)};
  _prev = _content;
  _refresh = _content;
}

void FeatherCanvas::blockingWrite(const uint8_t *p, uint32_t n) {
#if defined(ARDUINO_ARCH_SAMD)
  if (_sercom) {
    // Transmit-only: wait on DRE and never read the RX register back. Arduino's
    // SPI.transfer() waits on RXC and reads every byte, roughly doubling the
    // per-byte cost for data we discard.
    volatile uint8_t *flag = (volatile uint8_t *)&_sercom->SPI.INTFLAG.reg;
    while (n--) {
      while (!(*flag & SERCOM_SPI_INTFLAG_DRE)) {}
      _sercom->SPI.DATA.reg = *p++;
    }
    while (*flag & SERCOM_SPI_INTFLAG_RXC) { (void)_sercom->SPI.DATA.reg; }
    return;
  }
#endif
  // Portable path. Data is already in display byte order, hence bigEndian=true.
  _tft->writePixels((uint16_t *)p, n / 2, true, true);
}

void FeatherCanvas::buildRow(int16_t y, int16_t x0, int16_t w, uint8_t *dst) {
  const uint16_t *src = _buf + (uint32_t)y * _w + x0;
  uint8_t *d = dst;
  for (int16_t x = 0; x < w; x++) {
    const uint16_t c = *src++;
    const uint8_t hi = c >> 8, lo = c & 0xFF;
    for (uint8_t s = 0; s < _scale; s++) { *d++ = hi; *d++ = lo; }
  }
  const uint32_t lineBytes = (uint32_t)w * _scale * 2;
  for (uint8_t s = 1; s < _scale; s++) memcpy(dst + s * lineBytes, dst, lineBytes);
}

uint32_t FeatherCanvas::push() {
  const FCRect r = _refresh;
  if (!r.valid() || !_tft) { _prev = _content; return 0; }

  const int16_t w = r.width(), h = r.height();
  const uint32_t rowBytes = (uint32_t)w * _scale * _scale * 2;

  _tft->startWrite();
  _tft->setAddrWindow(_ox + r.x0 * _scale, _oy + r.y0 * _scale, w * _scale, h * _scale);

  uint8_t cur = 0;
  buildRow(r.y0, r.x0, w, _row[0]);
  for (int16_t y = r.y0; y <= r.y1; y++) {
#if FEATHERCANVAS_DMA_CAPABLE
    if (_dmaReady) {
      fcDmaBusy = true;
      _dma.changeDescriptor(_desc, _row[cur], NULL, rowBytes);
      _dma.startJob();
      // Build the next row while this one is still going out.
      if (y < r.y1) buildRow(y + 1, r.x0, w, _row[cur ^ 1]);
      while (fcDmaBusy) {}
      cur ^= 1;
      continue;
    }
#endif
    blockingWrite(_row[cur], rowBytes);
    if (y < r.y1) buildRow(y + 1, r.x0, w, _row[cur]);
  }

#if defined(ARDUINO_ARCH_SAMD)
  // DMA reports done while the final beat is still shifting out; dropping CS
  // now would truncate it.
  if (_sercom) while (!(_sercom->SPI.INTFLAG.reg & SERCOM_SPI_INTFLAG_TXC)) {}
#endif
  _tft->endWrite();

  _prev = _content;
  return rowBytes * (uint32_t)h;
}

void FeatherCanvas::fillQuad(const int16_t *px, const int16_t *py, uint16_t color) {
  int16_t ymin = py[0], ymax = py[0];
  for (uint8_t i = 1; i < 4; i++) {
    if (py[i] < ymin) ymin = py[i];
    if (py[i] > ymax) ymax = py[i];
  }
  int16_t y0c = ymin < 0 ? 0 : ymin;
  int16_t y1c = ymax > (int16_t)_h - 1 ? _h - 1 : ymax;
  if (y0c > y1c) return;

  int32_t slope[4];
  int16_t ea[4], eb[4], ax[4];
  uint8_t n = 0;
  for (uint8_t i = 0; i < 4; i++) {
    const uint8_t j = (i + 1) & 3;
    if (py[i] == py[j]) continue;  // horizontal: neighbouring edges cover it
    if (py[i] < py[j]) {
      ea[n] = py[i]; eb[n] = py[j]; ax[n] = px[i];
      slope[n] = (((int32_t)(px[j] - px[i])) << 16) / (py[j] - py[i]);
    } else {
      ea[n] = py[j]; eb[n] = py[i]; ax[n] = px[j];
      slope[n] = (((int32_t)(px[i] - px[j])) << 16) / (py[i] - py[j]);
    }
    n++;
  }
  if (n < 2) return;

  for (int16_t y = y0c; y <= y1c; y++) {
    int32_t xa = 32767, xb = -32768;
    for (uint8_t k = 0; k < n; k++) {
      if (y < ea[k] || y > eb[k]) continue;
      const int32_t xi = ax[k] + (((int32_t)(y - ea[k]) * slope[k]) >> 16);
      if (xi < xa) xa = xi;
      if (xi > xb) xb = xi;
    }
    if (xb < xa) continue;
    if (xa < 0) xa = 0;
    if (xb > (int32_t)_w - 1) xb = _w - 1;
    fcRunFill(_buf + (uint32_t)y * _w + xa, xb - xa + 1, color);
  }
}

void FeatherCanvas::fillSpan(int16_t x, int16_t y, int16_t w, uint16_t color) {
  if (w <= 0 || y < 0 || y >= (int16_t)_h) return;
  int32_t xa = x, xb = (int32_t)x + w - 1;
  if (xa < 0) xa = 0;
  if (xb > (int32_t)_w - 1) xb = (int32_t)_w - 1;
  if (xb < xa) return;
  fcRunFill(_buf + (uint32_t)y * _w + xa, xb - xa + 1, color);
}

void FeatherCanvas::fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) {
  if (w <= 0 || h <= 0) return;
  int32_t ya = y, yb = (int32_t)y + h - 1;
  if (ya < 0) ya = 0;
  if (yb > (int32_t)_h - 1) yb = (int32_t)_h - 1;
  for (int32_t yy = ya; yy <= yb; yy++) fillSpan(x, (int16_t)yy, w, color);
}
