#!/usr/bin/env bash
# tests/test_kit.sh — the plugin kit builds a real plugin on this machine: every format, the
# self-checks, an offline render, and the licensing guard. Slow (a full C++ build); run after
# every SDK change and before a release. Validators run when they are installed.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; SDK="$ROOT/framework/sdk"
W="$(mktemp -d "${TMPDIR:-/tmp}/gsdf kit XXXX")"; trap 'rm -rf "$W"' EXIT     # a space in the path, on purpose
PASS=0; FAIL=0; ok(){ PASS=$((PASS+1)); echo "  ok   $1"; }; bad(){ FAIL=$((FAIL+1)); echo "  FAIL $1"; }
cmake -DNAME="Kit Check" -DVENDOR="GSDF" -DID=dev.gsdf.kitcheck -DAU_SUBTYPE=Kchk -DAU_MANUFACTURER=Gsdf \
      -DDIR="$W/KitCheck" -DSDK="$SDK" -P "$SDK/cmake/gsdf_new_plugin.cmake" >"$W/gen.log" 2>&1 && ok "generate a project" || { bad "generate"; tail -20 "$W/gen.log"; exit 1; }
cd "$W/KitCheck"
cmake -B build -DCMAKE_BUILD_TYPE=Release >"$W/cfg.log" 2>&1 && ok "configure" || { bad "configure"; tail -30 "$W/cfg.log"; exit 1; }
cmake --build build --config Release -j 8 >"$W/build.log" 2>&1 && ok "build every format" || { bad "build"; grep -m 20 -i "error" "$W/build.log"; exit 1; }
for ext in clap vst3 component; do
  [ -n "$(find build -maxdepth 3 -name "*.$ext" -print -quit)" ] && ok "bundle .$ext" || { [ "$ext" = component ] && [ "$(uname)" != Darwin ] || bad "bundle .$ext"; }
done
ctest --test-dir build -C Release --output-on-failure >"$W/ctest.log" 2>&1 && ok "ctest (verify + realtime allocation audit)" || { bad "ctest"; tail -30 "$W/ctest.log"; }
python3 "$ROOT/tests/checks/check_test_timeouts.py" --build-dir build >"$W/timeouts.log" 2>&1 && ok "every test has a TIMEOUT" || { bad "every test has a TIMEOUT"; tail -10 "$W/timeouts.log"; }
# The guard runs inside the realtime binary and ctest only sees its exit code: run it directly and read
# its verdict, else this test would pass whether or not the guard ran.
if [ "$(uname)" = Darwin ]; then
  RT="$(find build -maxdepth 4 -type f -perm -u+x -name 'KitCheckRt' | head -1)"
  if [ -n "$RT" ] && "$RT" >"$W/rt.log" 2>&1 && grep -q '^RTGUARD PASSED' "$W/rt.log"; then
    ok "realtime guard: no malloc, free, lock or file call on the audio thread"
  else
    bad "realtime guard: no malloc, free, lock or file call on the audio thread"; tail -30 "$W/rt.log" 2>/dev/null
  fi
fi
APP="$(find build -maxdepth 4 -type f -perm -u+x -name 'KitCheckApp*' | head -1)"; [ -z "$APP" ] && APP="$(find build -path '*KitCheckApp.app/Contents/MacOS/*' -type f | head -1)"
if [ -n "$APP" ]; then "$APP" --render "$W/out.wav" 2 >/dev/null 2>&1 && [ -s "$W/out.wav" ] && ok "offline render" || bad "offline render"; else bad "standalone app not found"; fi
# the validators GSDF installs live in its own folder, not on PATH: ask gsdf where (a check
# that silently skipped them is how an unsigned CLAP bundle got through).
tool(){ command -v "$1" 2>/dev/null || python3 "$ROOT/bin/gsdf" kit status | sed -n "s/^$1 *//p" | grep '^/' ; }
CV="$(tool clap-validator)"; PV="$(tool pluginval)"
if [ -n "$CV" ]; then "$CV" validate "$(find build -name '*.clap' | head -1)" >"$W/cv.log" 2>&1 && ok "clap-validator" || { bad "clap-validator"; tail -15 "$W/cv.log"; }; else bad "clap-validator not installed (gsdf kit tools)"; fi
if [ -n "$PV" ]; then "$PV" --strictness-level 10 --validate "$(find build -name '*.vst3' | head -1)" >"$W/pv.log" 2>&1 && ok "pluginval 10" || { bad "pluginval"; tail -15 "$W/pv.log"; }; else bad "pluginval not installed (gsdf kit tools)"; fi
if [ "$(uname)" = Darwin ]; then
  for ext in clap vst3 component; do B="$(find build -name "*.$ext" -maxdepth 4 | head -1)"
    codesign --verify "$B" >/dev/null 2>&1 && ok "bundle .$ext is signed" || bad "bundle .$ext is not signed"; done
fi
if [ "$(uname)" = Darwin ]; then
  C="$(find build -name '*.component' | head -1)"; mkdir -p ~/Library/Audio/Plug-Ins/Components; cp -R "$C" ~/Library/Audio/Plug-Ins/Components/
  killall -9 AudioComponentRegistrar >/dev/null 2>&1; auval -v aufx Kchk Gsdf >"$W/auval.log" 2>&1 && ok "auval" || { bad "auval"; tail -15 "$W/auval.log"; }
  rm -rf ~/Library/Audio/Plug-Ins/Components/"$(basename "$C")"
fi
[ ! -e "$SDK/include/gsdf/license.h" ] && [ ! -e "$SDK/include/gsdf/license_runtime.h" ] && ! grep -rq "LICENSED_BUILD" "$SDK/include" \
  && ok "no marketplace licensing in the SDK" || bad "marketplace licensing code is back in the SDK"
echo "kit: $PASS passed, $FAIL failed"; [ "$FAIL" = 0 ]
