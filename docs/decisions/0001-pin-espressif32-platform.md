# 0001 – Pin the PlatformIO `espressif32` platform version

## Context

`platformio.ini` used an unpinned `platform = espressif32`, so every fresh checkout
(and every CI release build) picked up the newest platform. In late 2026 the registry
moved from 7.x (Arduino core 2.0.17 / ESP-IDF 4.4) to 8.x (core 3.3 / IDF 5.5) and
9.x (core 4.0). NeoPixelBus 2.8.x still includes the legacy `driver/rmt.h` and calls
`gpio_hal_iomux_func_sel`, both removed in those IDF versions:

- `espressif32@9.0.0` – `esp32dev` fails (`driver/rmt.h: No such file or directory`)
- `espressif32@8.0.0` – `esp32dev` builds, `esp32s3` fails (`gpio_hal_iomux_func_sel`)

The v1.0.9 release (July 2026) was built with 7.0.1, which is what shipped boards run.

## Options

1. **Pin `espressif32@7.0.1`** – reproducible, matches released firmware, no code changes.
   Con: stays on Arduino core 2.0.17 until NeoPixelBus (or its replacement) supports IDF 5.5+.
2. Upgrade to 8.x/9.x and switch LED driver (e.g. NeoPixelBus RMT5 method or another
   library) – future-proof, but a hardware-facing change needing bench testing on both
   ESP32 and ESP32-S3.
3. Leave unpinned and hope the lock resolves itself – CI releases break unpredictably.

## Decision

Option 1. Pin `platform = espressif32@7.0.1` in `[common]`.

## Consequences

- Local and CI builds are reproducible and match the known-good release toolchain.
- Moving to a newer core is now an explicit, reviewable change (bump the pin and fix the
  LED driver in the same PR).
