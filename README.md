# GSDF SDK

The plugin framework [GSDF](https://github.com/Daftsins/gsdf) projects build on: one
`src/plugin.cpp` builds CLAP, VST3, AU and a standalone app, with a large DSP library and a WebView
or native UI. GSDF clones this repo at the version it pins (`SDK_REF` in the GSDF repo); plugin
projects find it with `gsdf kit path`.

- `framework/sdk/` — the SDK: headers (`include/gsdf/`), CMake helpers, examples, docs, its tests.
  Its version is in `include/gsdf/version.h`, its changes in `CHANGELOG.md`.
- `framework/scripts/mcp-server.mjs` — the lookup server `gsdf kit link` wires into a plugin
  project, so Claude checks real SDK names instead of guessing; `framework/skills/gsdf-sdk/` — the
  skill that goes with it; `framework/llms.txt`, `llms-full.txt` — the same facts as text.
- `tests/` — the repo-level checks: `test_sdk.sh` (fast header tests in `tests/sdk/`, then the full
  SDK build and ctest), `test_kit.sh` (generates a real plugin and builds every format, render,
  validators), `test_scripts.sh` (every framework script), `checks/` (the tools the plugin tests
  call).
- `tools/` (not tracked) — the validators `gsdf kit tools` downloads, pinned in GSDF's `bin/gsdf`.
  pluginval is GPL-3.0 and only ever run as a test tool, never linked into a plugin.

**Changing the SDK:** start from a check that fails (`tests/sdk/*_test.cpp`), fix it in the SDK,
bump the version and add a CHANGELOG entry; `bash tests/test_sdk.sh` and `bash tests/test_kit.sh`
pass on macOS before a release is tagged (`vX.Y.Z`), then GSDF's `SDK_REF` moves to it.

**Before the first commit in a clone:** `sh hooks/install.sh`. From then on a commit that holds a private name, in a
file, a file's name or the message, is stopped. The names are in `~/.config/gsdf/denylist.txt`, one on each line; without
that list no commit goes through. GSDF's `SELF-HOSTING.md` says more.

Derived from the [Sonore SDK](https://github.com/SonorieAI/sonore-sdk) by Sonorie, Apache-2.0
(`framework/LICENSE`, `framework/NOTICE`, `framework/THIRD_PARTY_NOTICES.md`); not an official
Sonore distribution. `framework/ORIGIN` records the upstream commit it was taken at (Sonore's tip;
it has had no commits since, checked 2026-12-20). Owned outright: a Sonorie change worth having is
brought over by hand and named in the CHANGELOG.
