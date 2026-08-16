# FeatherCanvas

[![Compile Examples](https://github.com/ngk0/FeatherCanvas/actions/workflows/compile-examples.yml/badge.svg)](https://github.com/ngk0/FeatherCanvas/actions/workflows/compile-examples.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![Arduino](https://img.shields.io/badge/platform-SAMD21%20%7C%20SAMD51-teal.svg)](#hardware)

Fast offscreen rendering for ILI9341-class SPI displays on SAMD21 and SAMD51
boards, for cases where a full framebuffer does not fit in RAM.

A 320x240 display at 16 bits per pixel needs 153,600 bytes. A SAMD21 has 32,768
bytes of SRAM in total. FeatherCanvas renders into a smaller offscreen canvas,
scales it up by an integer factor when sending, and streams it to the panel over
DMA while the CPU builds the next row. A 120x80 canvas costs 19,200 bytes and
covers 240x160 of the screen at 2x.

Measured on an Adafruit Feather M0 WiFi driving a 2.4" TFT FeatherWing at 24 MHz
SPI: **35 fps** for a rotating shaded 3D model, **29 fps** for full-screen
per-pixel effects.

## Why this exists

`Adafruit_SPITFT` already supports DMA, but it is opt-in and only switched on
automatically for a specific list of boards:

```c
#if defined(ADAFRUIT_PYPORTAL) || defined(ADAFRUIT_PYPORTAL_M4_TITANO) ||
    defined(ADAFRUIT_PYBADGE_M4_EXPRESS) ||
    defined(ADAFRUIT_PYGAMER_M4_EXPRESS) ||
    defined(ADAFRUIT_MONSTER_M4SK_EXPRESS) || defined(NRF52_SERIES) ||
    defined(ADAFRUIT_CIRCUITPLAYGROUND_M0)
#define USE_SPI_DMA
#else
                        // #define USE_SPI_DMA   (commented out)
#endif
```

The Feather M0 is not on that list, so `USE_SPI_DMA` stays undefined and the
DMA path compiles out. `writePixels()` then degrades to one polled call per
pixel, measured at 3.8 us per pixel where the 24 MHz bus needs only 0.67 us.

You can define `USE_SPI_DMA` yourself and rebuild, but that is a global change
to a shared library. FeatherCanvas drives the DMAC directly instead, and adds
the scaling, dirty-rectangle and rasterising work on top.

## Hardware

Developed and measured on:

* Adafruit Feather M0 WiFi (SAMD21G18, 48 MHz, 32 KB SRAM)
* Adafruit 2.4" TFT FeatherWing (ILI9341, 320x240, hardware SPI)

It should work with any `Adafruit_SPITFT` subclass on hardware SPI. Other SAMD
boards need the correct SERCOM passed to `begin()`; see Porting below. Only the
Feather M0 mapping is hardware-tested.

## Install

Clone into your Arduino libraries folder:

```
git clone https://github.com/ngk0/FeatherCanvas.git
```

Requires `Adafruit_GFX`, `Adafruit_ILI9341` (or another `Adafruit_SPITFT`
driver), and `Adafruit_ZeroDMA`.

## Quick start

```cpp
#include <Adafruit_ILI9341.h>
#include <FeatherCanvas.h>

Adafruit_ILI9341 tft(9, 10);
FeatherCanvas canvas(120, 80, 2);   // 120x80 buffer, drawn at 240x160

void setup() {
  tft.begin(24000000);
  tft.setRotation(1);
  canvas.begin(&tft, 40, 30);       // window origin on screen
}

void loop() {
  canvas.gfx().fillScreen(0);
  canvas.gfx().drawCircle(60, 40, 20, 0xFFFF);
  canvas.markAllDirty();
  canvas.push();
}
```

`canvas.gfx()` is a plain `GFXcanvas16`, so the whole Adafruit_GFX API is
available: text, fonts, shapes, bitmaps.

## Dirty rectangles

If the background is static and only part of the frame moves, declare where the
moving content is. FeatherCanvas combines that with the previous frame's bounds
and transfers only the union, so the area the content just vacated gets
repainted and nothing else is sent.

```cpp
canvas.setContentBounds(x0, y0, x1, y1);
FCRect r = canvas.refreshRect();          // union with the previous frame

for (int16_t y = r.y0; y <= r.y1; y++)    // restore background across r
  canvas.gfx().drawFastHLine(r.x0, y, r.width(), backgroundAt(y));

drawTheThing();
canvas.push();
```

On the Monogram3D example this cut bytes per frame from 76,800 to about 39,000
and took the frame rate from 26.9 to 31.4 fps.

For full-screen content where every pixel changes, call `markAllDirty()` and
skip the rest. There is no win available in that case.

## API

| Method | Purpose |
| --- | --- |
| `FeatherCanvas(w, h, scale)` | Canvas size in pixels, integer upscale factor |
| `begin(tft, originX, originY, sercom, trigger)` | Allocate buffers, claim a DMA channel |
| `gfx()` | The underlying `GFXcanvas16` |
| `buffer()` | Raw RGB565 buffer for direct pixel writes |
| `setContentBounds(x0, y0, x1, y1)` | Declare this frame's moving content |
| `refreshRect()` | Region to repaint and transfer |
| `markAllDirty()` | Transfer the whole canvas |
| `push()` | Scale and stream to the panel, returns bytes sent |
| `fillQuad(px, py, color)` | Scanline-fill a convex quad |
| `fillSpan(x, y, w, color)` | Fill a horizontal run, clipped |
| `fillRect(x, y, w, h, color)` | Fill a rectangle, clipped |
| `dmaActive()` | False if DMA could not be claimed |

`begin()` returns false only if memory allocation failed. If a DMA channel is
unavailable it still returns true and falls back to blocking transfers, so check
`dmaActive()` separately.

## fillQuad

`Adafruit_GFX::fillTriangle` needs two calls to fill a quad, re-walking the
shared diagonal and bounds-checking every pixel. `fillQuad` does it in one pass,
writing straight into the buffer, with each edge's slope precomputed as 16.16
fixed point so no division happens per scanline. That matters because Cortex-M0+
has no hardware divide. On the Monogram3D example this cut render time from 18.4
to 12.9 ms.

Edge spans are inclusive at both ends. For adjacent coplanar faces slight
overdraw is invisible, whereas half-open spans leave hairline seams.

The quad must be convex, and the four points must be given in order around the
perimeter. Winding direction does not matter.

## fillSpan and fillRect

Use these for backdrops and large flat areas rather than
`gfx().drawFastHLine()` or `gfx().fillRect()`.

Both end up writing the same buffer. The difference is how they get there:
Adafruit_GFX dispatches a virtual `writePixel()` per pixel, which on a 48 MHz
Cortex-M0+ costs **244 ns/px**. `fillSpan()` writes the buffer directly, pairing
pixels into 32-bit stores where alignment allows, at **106 ns/px** -- a **2.3x**
difference, measured by the `Benchmark` example.

The same paired-store fill backs `fillQuad()`, which is why a quad now costs
579 us against 1075 us in 1.0.0.

Reach for `buffer()` instead when you are writing a computed pattern rather than
a flat colour; these two only help when the colour is constant across the run.

## Measured performance

Rotating 3D monogram, 120x80 canvas at 2x, Feather M0 WiFi at 48 MHz:

| Version | Render | Push | FPS |
| --- | --- | --- | --- |
| `writePixels()` | 31.0 ms | 145.7 ms | 5.6 |
| Direct SERCOM writes, backface culling | 19.4 | 40.8 | 16.6 |
| Dirty rectangles | 18.4 | 18.8 | 26.9 |
| `fillQuad` rasteriser | 12.9 | 18.7 | 31.4 |
| DMA row streaming | 12.9 | 14.9 | 35.5 |

Full-screen per-pixel effects, same hardware:

| Effect | FPS | Limited by |
| --- | --- | --- |
| plasma | 28.9 | transfer |
| rotozoom | 29.1 | transfer |
| starfield | 30.6 | transfer |
| metaballs | 17.9 | render |

Transfer runs at 0.38 us per byte against a 0.33 us bus limit at 24 MHz. The
remainder is per-row DMA job setup.

Dirty rectangles in practice: the `HelloCanvas` example moves a 16 pixel ball
over a static background at 615 fps. The identical sketch sending the whole
240x160 window every frame manages 34.

All numbers on this page were captured from a Feather M0 WiFi over serial, not
estimated.

### Measure it on your own board

Do not take the numbers above on faith. The `Benchmark` example reports what
your hardware actually does:

```
===== FeatherCanvas benchmark =====
canvas      : 120x80 at 2x
buffer      : 19200 bytes
transfer    : DMA

--- full window push ---
  per frame : 29.14 ms
  bytes     : 76800
  per byte  : 0.38 us
  ceiling   : 34.32 fps

--- dirty rect push (quarter area) ---
  per frame : 2.66 ms
  bytes     : 6401
  ceiling   : 376.27 fps

--- rasteriser, 500 quads ---
  fillQuad       : 579.39 us/quad
  2x fillTriangle: 1669.70 us/quad
  speedup        : 2.88x

--- span fill, 2000 full-width rows ---
  fillSpan      : 12.67 us/row  (105.58 ns/px)
  drawFastHLine : 29.24 us/row  (243.69 ns/px)
  speedup       : 2.31x
```

The gap between 34 fps for a full window and 376 fps for a quarter of it is the
whole argument for dirty rectangles. Transfer dominates, so the cheapest pixel
is one you do not send.

### Where the time actually goes

Worth stating plainly, because it is easy to optimise the wrong thing: on this
part, a flat fill costs about 100 ns/px while a single software `sqrtf` plus a
handful of float multiplies costs several microseconds. The SAMD21 has no FPU,
so every float operation is a library call.

A per-row `sqrtf` over an 80 row canvas can therefore outweigh filling every
pixel on it. When a drawing loop is slower than expected, count the float
operations per row before assuming the fill is at fault -- and prefer boot-time
tables for anything whose value depends only on the row index.

## What this does not do

Rendering cannot overlap with transferring. That needs two canvases, which at
120x80 is 38,400 bytes and does not fit in a SAMD21's 32 KB. Only row
construction is hidden behind DMA. On a SAMD51 with more SRAM you could hold two
canvases and go further.

Only one instance can hold a DMA channel at a time. `Adafruit_ZeroDMA`'s
completion callback carries no user pointer, so the busy flag is file-static. A
second instance still works and falls back to blocking transfers.

There is no tear synchronisation. The ILI9341's TE pin is not wired on most
FeatherWings.

Integer scaling only. Nearest-neighbour, no interpolation.

## Porting

`begin()` needs the SERCOM your display's SPI uses, to write its data register
directly. Defaults are compiled in for `ARDUINO_SAMD_ZERO` boards (SERCOM4,
which covers the Feather M0 and Arduino Zero) and the Feather M4 Express
(SERCOM1). For anything else, pass it explicitly:

```cpp
canvas.begin(&tft, 40, 30, SERCOM4, SERCOM4_DMAC_ID_TX);
```

Check your variant's `variant.h` for `PERIPH_SPI`. Be aware that the Adafruit
SAMD core builds many of its SAMD21 boards with `build.board=SAMD_ZERO`, so
`ARDUINO_SAMD_ZERO` alone does not guarantee SPI is on SERCOM4.

`begin()` checks that the chosen SERCOM is an enabled SPI master before writing
to it, because a wrong guess would otherwise spin forever on a DRE flag that
never sets. If that check fails, or no SERCOM is given and no default matches,
FeatherCanvas falls back to `Adafruit_SPITFT::writePixels()`, which is portable
but roughly four times slower. Call `dmaActive()` to see which path you got.

## Examples

| Example | Shows |
| --- | --- |
| `HelloCanvas` | Smallest useful sketch. A bouncing ball with dirty-rect updates. |
| `Benchmark` | Measures transfer throughput and fill rate on your own board. |
| `Monogram3D` | Dirty rectangles, `fillQuad`, backface culling, depth sorting. |
| `Effects` | Full-screen plasma, rotozoomer, starfield and metaballs. |

## Contributing

Issues and pull requests are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md).

Every example is compiled in CI against the Feather M0, Feather M4 Express and
Arduino Zero. Performance claims should be backed by `Benchmark` output from
real hardware, with the board and SPI clock stated.

## Licence

MIT. See [LICENSE](LICENSE).
