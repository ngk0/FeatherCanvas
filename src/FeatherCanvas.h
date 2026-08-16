/*!
 * @file FeatherCanvas.h
 *
 * Fast offscreen rendering for ILI9341-class SPI displays on SAMD21/SAMD51.
 *
 * Renders into a small offscreen canvas, scales it up by an integer factor,
 * and streams it to the panel over DMA while the CPU builds the next row.
 * Intended for MCUs where a full framebuffer will not fit: a 320x240 16bpp
 * buffer is 153,600 bytes and a SAMD21 has 32,768 bytes of SRAM total.
 *
 * MIT licensed. Copyright (c) 2026 Nate Kocher.
 */

#ifndef FEATHERCANVAS_H
#define FEATHERCANVAS_H

#include <Arduino.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SPITFT.h>

#if defined(ARDUINO_ARCH_SAMD)
#include <Adafruit_ZeroDMA.h>
#define FEATHERCANVAS_DMA_CAPABLE 1
#else
#define FEATHERCANVAS_DMA_CAPABLE 0
#endif

/*! A rectangle in canvas coordinates, inclusive on all edges. */
struct FCRect {
  int16_t x0, y0, x1, y1;
  bool valid() const { return x1 >= x0 && y1 >= y0; }
  int16_t width() const { return x1 - x0 + 1; }
  int16_t height() const { return y1 - y0 + 1; }
};

/*!
 * @brief Scaled, DMA-streamed offscreen canvas.
 *
 * Typical frame:
 * @code
 *   canvas.setContentBounds(x0, y0, x1, y1);   // where this frame draws
 *   FCRect r = canvas.refreshRect();           // union with last frame
 *   // repaint the background across r, then draw the content
 *   canvas.push();
 * @endcode
 *
 * For full-screen content that changes every pixel, call markAllDirty()
 * instead of setContentBounds().
 */
class FeatherCanvas {
public:
  /*!
   * @param w      Canvas width in pixels (before scaling).
   * @param h      Canvas height in pixels (before scaling).
   * @param scale  Integer upscale factor applied when pushing. 1 = native.
   */
  FeatherCanvas(uint16_t w, uint16_t h, uint8_t scale = 2);
  ~FeatherCanvas();

  /*!
   * @brief Allocate buffers and claim a DMA channel.
   *
   * @param tft      Target display. Must already be begin()-ed.
   * @param originX  Left edge of the on-screen window, in display pixels.
   * @param originY  Top edge of the on-screen window, in display pixels.
   * @param sercom   SERCOM the display's SPI uses. Defaults to the board's
   *                 primary SPI sercom; see the porting notes in README.
   * @param dmaTrigger  DMAC trigger id for that SERCOM's SPI TX.
   * @return false if allocation failed. Rendering still works without DMA,
   *         falling back to a polled transfer, so check dmaActive().
   */
  bool begin(Adafruit_SPITFT *tft, int16_t originX, int16_t originY,
             Sercom *sercom = nullptr, uint8_t dmaTrigger = 0);

  /*! @brief Full Adafruit_GFX drawing surface. */
  GFXcanvas16 &gfx() { return *_canvas; }

  /*! @brief Raw RGB565 pixel buffer, row-major, width() pixels per row. */
  uint16_t *buffer() { return _buf; }

  uint16_t width() const { return _w; }
  uint16_t height() const { return _h; }
  uint8_t scale() const { return _scale; }
  bool dmaActive() const { return _dmaReady; }

  /*!
   * @brief Declare the bounding box of this frame's moving content.
   *
   * Coordinates are clamped to the canvas. Combined with the previous frame's
   * bounds by refreshRect(), so the area the content just vacated is repainted.
   */
  void setContentBounds(int16_t x0, int16_t y0, int16_t x1, int16_t y1);

  /*! @brief Mark the whole canvas for transfer. Use for full-screen effects. */
  void markAllDirty();

  /*!
   * @brief Region that must be repainted and will be transferred.
   *
   * The union of this frame's content bounds and the previous frame's, so the
   * pixels the content moved away from are restored.
   */
  FCRect refreshRect() const { return _refresh; }

  /*!
   * @brief Scale and stream the refresh region to the display.
   * @return Bytes written to the panel, useful for throughput measurement.
   */
  uint32_t push();

  /*!
   * @brief Scanline-fill a convex quadrilateral.
   *
   * Faster than two Adafruit_GFX fillTriangle() calls: one pass, no re-walking
   * of the shared diagonal, per-edge slopes precomputed as 16.16 fixed point so
   * no division happens per scanline. That matters on Cortex-M0+, which has no
   * hardware divide.
   *
   * Edge spans are inclusive at both ends. For adjacent coplanar faces slight
   * overdraw is invisible, whereas half-open spans leave hairline seams.
   *
   * @param px  Four x coordinates, in order around the perimeter.
   * @param py  Four y coordinates.
   * @param color RGB565.
   */
  void fillQuad(const int16_t *px, const int16_t *py, uint16_t color);

  /*!
   * @brief Fill a horizontal run of pixels. Clipped to the canvas.
   *
   * Prefer this to gfx().drawFastHLine() for backdrops and large flat areas.
   * Adafruit_GFX reaches the same buffer through a virtual writePixel() per
   * pixel; this writes it directly, in 32-bit pairs where alignment allows. See
   * the Benchmark example for the measured difference on your own hardware.
   *
   * @param x  Leftmost pixel.
   * @param y  Row.
   * @param w  Run length in pixels. Non-positive is a no-op.
   * @param color RGB565.
   */
  void fillSpan(int16_t x, int16_t y, int16_t w, uint16_t color);

  /*!
   * @brief Fill a rectangle. Clipped to the canvas.
   *
   * Row-at-a-time fillSpan(). Same reasoning as above versus
   * gfx().fillRect().
   */
  void fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color);

private:
  void buildRow(int16_t y, int16_t x0, int16_t w, uint8_t *dst);
  void blockingWrite(const uint8_t *p, uint32_t n);

  uint16_t _w, _h;
  uint8_t _scale;
  GFXcanvas16 *_canvas = nullptr;
  uint16_t *_buf = nullptr;
  Adafruit_SPITFT *_tft = nullptr;
  int16_t _ox = 0, _oy = 0;

  uint8_t *_row[2] = {nullptr, nullptr};
  uint32_t _rowCap = 0;

  FCRect _content = {0, 0, -1, -1};
  FCRect _prev = {0, 0, -1, -1};
  FCRect _refresh = {0, 0, -1, -1};

  bool _dmaReady = false;
  Sercom *_sercom = nullptr;
#if FEATHERCANVAS_DMA_CAPABLE
  Adafruit_ZeroDMA _dma;
  DmacDescriptor *_desc = nullptr;
#endif
};

#endif // FEATHERCANVAS_H
