# GSDF plugin kit

Everything a GSDF plugin project builds on, shipped with GSDF so it never depends on an outside
website or a company's plans.

- `framework/` — a **modified copy of the [Sonore SDK](https://github.com/SonorieAI/sonore-sdk)**
  by Sonorie, Apache-2.0 (see `framework/LICENSE`, `framework/NOTICE`,
  `framework/THIRD_PARTY_NOTICES.md`). This is not an official Sonore distribution. It holds the
  SDK files plugins need, its MCP server and its agent skill. The exact upstream commit and the
  patches applied are in `framework/UPSTREAM`.
- `patches/` — our changes, each a reviewable diff, re-applied on every sync:
  - `0001-no-sonorie-marketplace-licensing.patch` — Sonorie's marketplace licensing can't be switched
    on in a kit build (products use their own licensing).
- `sync-sonore.sh <ref>` — maintainers: take an upstream version on purpose, re-apply the patches,
  then `bash tests/test_kit.sh` must pass on macOS before it ships in a GSDF release.

Users never run anything here directly: `gsdf kit` does it (`status`, `new`, `link`, `tools`,
`validate`, `install`). Validators are downloaded at install into `tools/` (pinned versions in
`bin/gsdf`); pluginval is GPL-3.0 and used only as a test tool, never linked into a plugin.
