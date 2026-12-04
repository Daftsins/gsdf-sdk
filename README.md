# GSDF plugin kit

Everything a GSDF plugin project builds on, shipped with GSDF so it never depends on an outside
website or a company's plans.

- `framework/` — **the GSDF SDK**, our own plugin framework: the SDK files plugins need
  (`sdk/`), its lookup server (`scripts/mcp-server.mjs`) and its agent skill (`skills/gsdf-sdk`).
  It is derived from the [Sonore SDK](https://github.com/SonorieAI/sonore-sdk) by Sonorie,
  Apache-2.0 (`framework/LICENSE`, `framework/NOTICE`, `framework/THIRD_PARTY_NOTICES.md`), and
  is not an official Sonore distribution. `framework/ORIGIN` records the upstream commit it was
  taken at; its version is in `sdk/include/gsdf/version.h` and its changes in `sdk/CHANGELOG.md`.
- **Changing the SDK** (maintainers): edit `framework/` directly, starting from a check that
  fails (`tests/sdk/*_test.cpp`, run by `bash tests/test_sdk.sh`), bump the version and add a
  CHANGELOG entry; `bash tests/test_kit.sh` must pass on macOS before it ships in a GSDF release.
  There is no upstream syncing: a Sonorie change we want is brought over by hand and named in the
  CHANGELOG.

Users never run anything here directly: `gsdf kit` does it (`status`, `new`, `link`, `tools`,
`validate`, `install`). Validators are downloaded at install into `tools/` (pinned versions in
`bin/gsdf`); pluginval is GPL-3.0 and used only as a test tool, never linked into a plugin.
