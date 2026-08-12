# Changelog

All notable changes to this project are documented here.

The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and
this project uses [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [1.0.0]

First release.

### Added

* `FeatherCanvas`: offscreen `GFXcanvas16` with integer upscaling on transfer
* DMA row streaming driven directly through the SAMD DMAC, double buffered so
  the CPU builds the next row while the current one is still going out
* Dirty-rectangle transfers via `setContentBounds()` and `refreshRect()`, which
  combine the current and previous frame bounds so vacated pixels are repainted
* `fillQuad()`, a convex quad scanline rasteriser with per-edge 16.16 fixed
  point slopes, avoiding division inside the scanline loop
* Blocking fallback paths: direct SERCOM writes when DMA is unavailable, and
  `Adafruit_SPITFT::writePixels()` when no SERCOM is known
* SERCOM validation in `begin()`, which checks the peripheral is an enabled SPI
  master before writing to it, so a wrong board default cannot hang the sketch
  spinning on a DRE flag that never sets
* Examples: `HelloCanvas`, `Benchmark`, `Monogram3D`, `Effects`
* CI compiling all examples for Feather M0, Feather M4 Express and Arduino Zero

### Notes

Measured on a Feather M0 WiFi with a 2.4" TFT FeatherWing at 24 MHz SPI:
35.5 fps for the shaded 3D example, against 5.6 fps for the same renderer using
`Adafruit_SPITFT::writePixels()` directly.

`Adafruit_SPITFT` does ship DMA support, but `USE_SPI_DMA` is only auto-defined
for a fixed list of boards (PyPortal, PyBadge, PyGamer, MONSTER_M4SK, nRF52,
Circuit Playground M0). The Feather M0 is not among them, so that path compiles
out and `writePixels()` degrades to one polled call per pixel.
