# Changelog

The GSDF SDK's own versions. What came before 2.0.0 is the Sonore SDK's history,
kept unchanged in [docs/sonore-history.md](docs/sonore-history.md).

## 2.0.0 — 2026-12-04

The first GSDF SDK: the Sonore SDK at upstream commit `530e3662ef20`, made our own.

- **Renamed, a clean break.** `sonore::` → `gsdf::`, `<sonore/...>` → `<gsdf/...>`,
  `SONORE_*` → `GSDF_*`, `sonore_add_plugin` and the other CMake functions →
  `gsdf_*`, `SonoreSDKHelpers.cmake` → `GsdfSDKHelpers.cmake`, the `sonore-sdk`
  lookup server and skill → `gsdf-sdk`, `window.sonore` → `window.gsdf`. Default
  bundle ids are `dev.gsdf.<target>`, LV2 URIs `urn:gsdf:`, and an AU or AAX
  built without its own codes registers as manufacturer `Gsdf`. No compatibility
  names: nothing had been built on the old ones.
- **Sonorie's marketplace licensing removed** (`license.h`, `license_runtime.h`
  and the CLAP wrapper's licence gate). Products bring their own licensing.
- **The CLAP bundle is signed on macOS** like the other bundles (was GSDF patch 0002).
- **`GainT` renders the same at every block size.** A ramp crossing a block edge
  was carried as `start + step * n` but stepped as `g += step` inside the block;
  the two round differently, so a 10 ms ramp rendered up to 1.01e-5 of peak
  differently at 96 kHz depending on the host's buffer size.
