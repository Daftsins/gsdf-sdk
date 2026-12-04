#!/usr/bin/env bash
# sync-sonore.sh <upstream-ref>   — MAINTAINERS ONLY, run inside the GSDF repo.
# Takes the Sonore SDK at an exact upstream commit/tag, keeps what plugins need, applies our
# patches, and records where it came from. Nothing here runs on users' machines: they get the
# result with GSDF. A new upstream version ships only after `tests/test_kit.sh` passes.
set -euo pipefail
REF="${1:?usage: plugin-kit/sync-sonore.sh <upstream commit or tag>}"
UP="${SONORE_UPSTREAM:-https://github.com/SonorieAI/sonore-sdk.git}"
KIT="$(cd "$(dirname "$0")" && pwd)"; DST="$KIT/framework"; TMP="$(mktemp -d)"; trap 'rm -rf "$TMP"' EXIT
git clone --quiet "$UP" "$TMP/up" && git -C "$TMP/up" checkout --quiet "$REF"
SHA="$(git -C "$TMP/up" rev-parse HEAD)"
rm -rf "$DST.new"; mkdir -p "$DST.new/sdk/tests" "$DST.new/scripts" "$DST.new/skills"
# what a plugin build, the MCP server and the skill need — not the SDK's own 7 MB test suite
for p in include cmake third_party examples docs android CMakeLists.txt README.md CHANGELOG.md; do
  cp -R "$TMP/up/sdk/$p" "$DST.new/sdk/"; done
cp "$TMP/up/sdk/tests/rt_safety_test.cpp" "$DST.new/sdk/tests/"          # sonore_add_rt_test needs it
cp "$TMP/up/scripts/mcp-server.mjs" "$DST.new/scripts/"
cp -R "$TMP/up/skills/sonore-sdk" "$DST.new/skills/"
for f in LICENSE NOTICE THIRD_PARTY_NOTICES.md llms.txt llms-full.txt; do cp "$TMP/up/$f" "$DST.new/"; done
for p in "$KIT"/patches/*.patch; do
  [ -e "$p" ] || continue
  git -C "$DST.new" apply --whitespace=nowarn "$p" || { echo "patch no longer applies: $(basename "$p") — rework it against $SHA"; exit 1; }
  echo "applied $(basename "$p")"
done
python3 "$KIT/localize-links.py" "$DST.new" "$SHA"      # help points at the pinned copy, never the live repo
PATCHES=""; for p in "$KIT"/patches/*.patch; do [ -e "$p" ] && PATCHES="$PATCHES $(basename "$p")"; done
printf 'upstream: %s\ncommit: %s\nsynced: %s\npatches:%s\nlinks: localized to this copy (localize-links.py)\n' "$UP" "$SHA" "$(date -u +%Y-%m-%d)" "$PATCHES" > "$DST.new/UPSTREAM"
rm -rf "$DST"; mv "$DST.new" "$DST"
echo "kit framework = upstream $SHA. Now: bash tests/test_kit.sh, then commit."
