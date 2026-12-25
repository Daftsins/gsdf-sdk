#!/usr/bin/env bash
# tests/test_sdk.sh — the SDK's own checks, fast ones first, then its full suite.
# 1. Fast (seconds, no plugin build): each tests/sdk/*_test.cpp is compiled against
#    framework/sdk and must exit 0. Then tests/windows_build.sh: a plugin cross-compiled for Windows (a minute).
# 2. The SDK's own suite (minutes, a full build): the standalone SDK build (every example and every
#    sdk/tests target) and its ctest, with the flags of the SDK's CI (sdk.yml); -j uses every core.
# The script exits 0 only when the fast checks and every suite step (configure, build, AU install, ctest) pass.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; SDK="$ROOT/framework/sdk"
W="$(mktemp -d "${TMPDIR:-/tmp}/gsdf sdk XXXX")"; trap 'rm -rf "$W"' EXIT
PASS=0; FAIL=0
# The CLAP headers (clap_wrapper.h includes them) and, on macOS, the Objective-C runtime the wrapper's
# window code links against: both named by the compiler and linker errors of preset_codec_test.
LINK=(); [ "$(uname)" = Darwin ] && LINK=(-lobjc -framework Foundation)
for t in "$ROOT"/tests/sdk/*_test.cpp; do
  n="$(basename "$t" .cpp)"
  if ! c++ -std=c++17 -O2 -I"$SDK/include" -I"$SDK/third_party/clap/include" "$t" -o "$W/$n" ${LINK[@]+"${LINK[@]}"} 2>"$W/$n.log"; then
    FAIL=$((FAIL+1)); echo "  FAIL $n (compile)"; head -20 "$W/$n.log"; continue; fi
  if "$W/$n"; then PASS=$((PASS+1)); echo "  ok   $n"; else FAIL=$((FAIL+1)); echo "  FAIL $n"; fi
done
echo "sdk: $PASS passed, $FAIL failed"
FAST=1; { [ "$FAIL" = 0 ] && [ "$PASS" -gt 0 ]; } || FAST=0
# A plugin built for Windows, from here (skipped, in words, without mingw-w64).
bash "$ROOT/tests/windows_build.sh" || FAST=0
# An Audio Unit is found and loaded through the system's registry, never by file, so the hosting,
# instances and hosted-call fuzz tests can only load the AUs the build made once macOS has them
# registered: the SDK's CI (sdk.yml, "Install and register the AUs") installs them before ctest. Here
# only the bundles that were not already installed are copied, and exactly those are removed again.
AU_DIR="$HOME/Library/Audio/Plug-Ins/Components"; AU_MINE=()
remove_aus() {
  [ "${#AU_MINE[@]}" -gt 0 ] || return 0
  for b in "${AU_MINE[@]}"; do rm -rf "$AU_DIR/$b"; done
  killall -9 AudioComponentRegistrar >/dev/null 2>&1; true
}
install_aus() {
  [ "$(uname)" = Darwin ] || return 0
  mkdir -p "$AU_DIR"
  while IFS= read -r c; do
    [ -e "$AU_DIR/$(basename "$c")" ] && continue
    cp -R "$c" "$AU_DIR/" && AU_MINE+=("$(basename "$c")")
  done < <(find "$SDK/build" -maxdepth 1 -name '*.component')
  [ "${#AU_MINE[@]}" -gt 0 ] || { echo "no .component bundle to install: the AU tests would load nothing"; return 1; }
  killall -9 AudioComponentRegistrar >/dev/null 2>&1
  # `auval -l` lists what is registered without opening anything (`-a` opens every AU on the machine,
  # a third party's included, and takes minutes); all the bundles installed here must be in it.
  for _ in 1 2 3 4 5 6 7 8 9 10; do
    listed="$(auval -l 2>/dev/null)"; all=1
    for b in "${AU_MINE[@]}"; do printf '%s' "$listed" | grep -q "/$b/" || all=0; done
    [ "$all" = 1 ] && return 0; sleep 2
  done
  echo "macOS registered none of the installed components (bundle signature or AudioComponents array)"; return 1
}
trap 'remove_aus; rm -rf "$W"' EXIT
STEP=""
if   ! cmake -G Ninja -S "$SDK" -B "$SDK/build" -DCMAKE_BUILD_TYPE=Release; then STEP=configure
elif ! cmake --build "$SDK/build"; then STEP=build
elif ! python3 "$ROOT/tests/checks/check_test_timeouts.py" --build-dir "$SDK/build"; then STEP=timeouts
elif ! install_aus; then STEP=aus
# CI=1 as the SDK CI (sdk.yml, GitHub sets CI=true) ran it: cost bounds are measured and printed, not judged
# (user decision 2026-12-05; this Mac measures 0.78-0.79 for the sdk_tests.cpp phaser bound 0.75).
elif ! CI=1 ctest --test-dir "$SDK/build" -C Release -j "$(sysctl -n hw.ncpu 2>/dev/null || nproc)" --output-on-failure --timeout 600; then STEP=ctest
fi
if [ -z "$STEP" ]; then echo "suite: passed"; else echo "suite: FAILED ($STEP)"; fi
[ "$FAST" = 1 ] && [ -z "$STEP" ]
