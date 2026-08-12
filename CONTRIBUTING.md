# Contributing

Thanks for taking a look.

## Reporting a problem

Please include:

* Board and core version, for example Feather M0 with Adafruit SAMD 1.7.17
* Display and driver library
* SPI clock passed to `tft.begin()`
* Whether `dmaActive()` returned true
* Output from the `Benchmark` example if the issue is about speed

A wrong SERCOM is the most common cause of trouble on an untested board. Check
`PERIPH_SPI` in your variant's `variant.h` and pass the matching SERCOM to
`begin()` before filing anything performance related.

## Pull requests

* Keep the public API in `FeatherCanvas.h` stable, or explain why it has to move
* Match the existing style: two-space indent, braces on the same line
* Comment the reasoning, not the mechanics. Explain why a loop avoids division,
  not that it increments a counter
* All four examples must still compile. CI checks Feather M0, Feather M4 Express
  and Arduino Zero

## Performance changes

Numbers must come from hardware, not estimates. Include `Benchmark` output from
before and after, and state the board and SPI clock.

Two constraints are easy to forget and worth restating:

* Cortex-M0+ has no FPU and no hardware divide. A single divide per pixel across
  9,600 pixels costs more than an entire frame budget. Keep division out of
  inner loops, use lookup tables and incremental fixed point
* Transfer usually dominates, not drawing. Before optimising the maths, check
  with `Benchmark` whether you are transfer bound. If you are, sending fewer
  pixels beats computing them faster

## Adding board support

Add the SERCOM and DMAC trigger defaults near the top of `FeatherCanvas.cpp`,
add the board to the CI matrix, and say in the pull request whether you tested
on real hardware or only compiled. Untested board defaults are accepted as long
as they are labelled as such.
