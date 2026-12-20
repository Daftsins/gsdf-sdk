#!/usr/bin/env bash
# tests/test_scripts.sh — every script the SDK carries (framework/package.json), run on this
# machine with node built-ins only, as Sonore's root runs them (from framework).
#   2. npm run docs:fetch: the pinned Doxygen, into sdk/tools/doxygen (gitignored).
#   3. every package.json script, in order, with `npm run -s`; exit 0 is ok, except
#        mcp          a stdio server: fed one JSON-RPC initialize, must answer it on stdout
#        verify       the same file as verify:sdk (sdk-verify.mjs), run once
#        verify:reaper exit 77 with "not run: REAPER not found" is "not run"; any other non-zero fails
#        llms         WRITES llms.txt, llms-full.txt and the skill from the headers (they are generated)
#        verify:llms  fails when any of those three differs from what the headers generate
#   (GSDF_TEST_SCRIPTS_ONLY=unicode runs only leg 4, for iterating on it)
#   4. unicode: scripts/unicode/regen.py, run on Unicode 15.0.0's own files, rewrites bidi.h, text_shaper.h
#      and line_break.h byte for byte (the tables are generated; this proves the generators still make them)
# Exits 0 only when nothing failed. Prints "scripts: N passed, N failed, N not run (reaper)".
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; FW="$ROOT/framework"
W="$(mktemp -d "${TMPDIR:-/tmp}/gsdf scripts XXXX")"; trap 'rm -rf "$W"' EXIT
PASS=0; FAIL=0; NOTRUN=0
ok()  { PASS=$((PASS+1)); echo "  ok   $1"; }
bad() { FAIL=$((FAIL+1)); echo "  FAIL $1"; [ -f "$W/log" ] && tail -25 "$W/log"; }

ONLY="${GSDF_TEST_SCRIPTS_ONLY:-}"
if [ -n "$ONLY" ] && [ "$ONLY" != unicode ]; then echo "GSDF_TEST_SCRIPTS_ONLY: only 'unicode' is known"; exit 2; fi
cd "$FW" || exit 1
if [ "$ONLY" = unicode ]; then :; elif npm run -s docs:fetch >"$W/log" 2>&1; then ok "docs:fetch"; else bad "docs:fetch"; fi

NAMES="$(node -e 'for (const k of Object.keys(JSON.parse(require("fs").readFileSync("package.json","utf8")).scripts)) console.log(k)')"
[ -z "$ONLY" ] || NAMES=""   # only the unicode leg
SDKVERIFY=""
while IFS= read -r name; do
  [ -n "$name" ] || continue
  case "$name" in
    docs:fetch) continue ;;                                  # step 2
    verify) [ -n "$SDKVERIFY" ] || continue; ;;              # the same file as verify:sdk
  esac
  case "$name" in
    verify:sdk) SDKVERIFY=1 ;;
  esac
  case "$name" in
    mcp)
      printf '%s\n' '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2024-11-05","capabilities":{},"clientInfo":{"name":"test_scripts","version":"0"}}}' \
        | npm run -s mcp >"$W/log" 2>&1
      if grep -q '"result"' "$W/log" && grep -q '"id":1' "$W/log"; then ok "mcp (answered initialize)"; else bad "mcp"; fi ;;
    verify:reaper)
      npm run -s verify:reaper >"$W/log" 2>&1; rc=$?
      if [ "$rc" = 77 ] && grep -q '^not run: REAPER not found' "$W/log"; then
        NOTRUN=$((NOTRUN+1)); echo "  --   verify:reaper: not run: REAPER not found (exit 77)"
      else bad "verify:reaper (exit $rc)"; fi ;;
    *)
      if npm run -s "$name" >"$W/log" 2>&1; then ok "$name"; else bad "$name"; fi ;;
  esac
done <<< "$NAMES"

# 4. the Unicode generators. UCD 15.0.0 is the version of Python 3.12's unicodedata and of the tables
# (scripts/unicode/README.md); uv gives a throwaway 3.12 with fontTools, nothing is installed.
UCD="${XDG_CACHE_HOME:-$HOME/.cache}/gsdf/ucd-15.0.0"; GFX="$FW/sdk/include/gsdf/gfx"
UCDURL="https://www.unicode.org/Public/15.0.0/ucd"; : >"$W/log"
mkdir -p "$UCD/emoji" "$W/uni"
for f in ArabicShaping BidiBrackets BidiMirroring Scripts IndicSyllabicCategory IndicPositionalCategory Blocks \
         DerivedCoreProperties LineBreak EastAsianWidth emoji/emoji-data; do
  [ -s "$UCD/$f.txt" ] || curl -fsSL "$UCDURL/$f.txt" -o "$UCD/$f.txt" >>"$W/log" 2>&1 || echo "download of $f.txt failed" >>"$W/log"
done
# fontTools names each script from its own Unicode data, which moves with its release: 4.61 has 17.0's 175
# scripts, 4.69 has 18.0's 178 (Pcun, Jurc, Seal) and shifts every index in text_shaper.h's script table. The
# committed table is 4.61's (measured: 4.61.0 to 4.63.0 give it byte for byte), so that is the pin.
PYU=(uv run --python 3.12 --with fonttools==4.61.1 python)
if [ -n "$(find "$UCD" -name '*.txt' -size 0 2>/dev/null)" ] || [ ! -s "$UCD/emoji/emoji-data.txt" ]; then
  echo "the UCD files are missing in $UCD" >>"$W/log"; bad "unicode (no UCD 15.0.0 files)"
elif [ "$("${PYU[@]}" -c 'import unicodedata; print(unicodedata.unidata_version)' 2>>"$W/log")" != "15.0.0" ]; then
  echo "unicodedata.unidata_version is not 15.0.0: the tables are Unicode 15.0.0's" >>"$W/log"; bad "unicode (Python is not Unicode 15.0.0)"
else
  HDRS="bidi.h text_shaper.h line_break.h"
  for h in $HDRS; do cp "$GFX/$h" "$W/uni/$h"; done
  before="$(cd "$GFX" && shasum -a 256 $HDRS)"
  ( cd "$FW" && "${PYU[@]}" scripts/unicode/regen.py "$UCD" ) >>"$W/log" 2>&1
  after="$(cd "$GFX" && shasum -a 256 $HDRS)"
  if [ "$before" = "$after" ]; then ok "unicode (bidi.h, text_shaper.h, line_break.h regenerate byte for byte from UCD 15.0.0)"
  else
    for h in $HDRS; do git diff --no-index -- "$W/uni/$h" "$GFX/$h" | head -40; cp "$W/uni/$h" "$GFX/$h"; done >"$W/log" 2>&1
    bad "unicode (regenerated tables differ; saved copies restored)"
  fi
fi
echo "scripts: $PASS passed, $FAIL failed, $NOTRUN not run (reaper)"
[ "$FAIL" = 0 ] && [ "$PASS" -gt 0 ]
