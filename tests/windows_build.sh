#!/usr/bin/env bash
# tests/windows_build.sh — a new plugin builds for Windows on this machine, with mingw-w64.
# It makes a plugin with gsdf_new_plugin.cmake, builds its CLAP and VST3 with GSDF_GUI=OFF (no WebView2
# download), and reads both files: each exports its entry point and needs only DLLs that Windows has.
# Nothing is run: that needs Windows. Without mingw-w64 it says so and exits 0.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; SDK="$ROOT/framework/sdk"
CXX=x86_64-w64-mingw32-g++; OBJDUMP=x86_64-w64-mingw32-objdump
for tool in "$CXX" "$OBJDUMP"; do
  command -v "$tool" >/dev/null 2>&1 || { echo "windows: skipped, $tool is not installed (brew install mingw-w64)"; exit 0; }
done
# The build must be the SDK alone: a private core registered on this machine stays out of it.
export GSDF_CORE_FILE=/nonexistent/core.json
W="$(mktemp -d "${TMPDIR:-/tmp}/gsdf windows XXXX")"; trap 'rm -rf "$W"' EXIT     # a space in the path, on purpose
PASS=0; FAIL=0; ok(){ PASS=$((PASS+1)); echo "  ok   $1"; }; bad(){ FAIL=$((FAIL+1)); echo "  FAIL $1"; }

cat >"$W/mingw.cmake" <<TOOLCHAIN
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR AMD64)
set(CMAKE_CXX_COMPILER $CXX)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
TOOLCHAIN

# The DLLs a plugin may need: parts of Windows itself. A compiler's own (libstdc++-6, libgcc_s_seh-1,
# libwinpthread-1) are on no user's machine, and a plugin that needs one doesn't load there.
# api-ms-win-crt-* is the Universal C Runtime, part of Windows since 10
# (learn.microsoft.com/cpp/windows/universal-crt-deployment); the rest are the system libraries of the Win32 API.
windows_has() {
  case "$(printf '%s' "$1" | tr '[:upper:]' '[:lower:]')" in
    api-ms-win-crt-*.dll|kernel32.dll|user32.dll|gdi32.dll|advapi32.dll|shell32.dll|ole32.dll|oleaut32.dll) return 0;;
    imm32.dll|uiautomationcore.dll|comdlg32.dll|dwmapi.dll|winmm.dll|ws2_32.dll|msvcrt.dll|ucrtbase.dll) return 0;;
  esac
  return 1
}

cmake -DNAME="Windows Check" -DVENDOR="GSDF" -DID=dev.gsdf.windowscheck -DAU_SUBTYPE=Wchk -DAU_MANUFACTURER=Gsdf \
      -DDIR="$W/WindowsCheck" -DSDK="$SDK" -P "$SDK/cmake/gsdf_new_plugin.cmake" >"$W/gen.log" 2>&1 \
  && ok "generate a project" || { bad "generate"; tail -20 "$W/gen.log"; exit 1; }
cmake -S "$W/WindowsCheck" -B "$W/build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE="$W/mingw.cmake" \
      -DGSDF_GUI=OFF -DCMAKE_MODULE_LINKER_FLAGS=-static -DCMAKE_SHARED_LINKER_FLAGS=-static >"$W/cfg.log" 2>&1 \
  && ok "configure for Windows" || { bad "configure for Windows"; tail -30 "$W/cfg.log"; exit 1; }

# <target> <the file it makes> <the function a host looks up>
check_format() {
  if ! cmake --build "$W/build" --target "$1" -j 8 >"$W/$1.log" 2>&1; then
    bad "$1 builds"; grep -m 20 -iE "error|undefined reference" "$W/$1.log" || tail -20 "$W/$1.log"; return
  fi
  ok "$1 builds"
  local file; file="$(find "$W/build" -type f -name "$2" | head -1)"
  [ -n "$file" ] || { bad "$2 is there"; return; }
  if ! "$OBJDUMP" -p "$file" >"$W/$1.dump" 2>&1; then bad "$2 is a Windows file"; head -3 "$W/$1.dump"; return; fi
  # The export table's name list, not the whole dump: the name must be exported, not merely present.
  sed -n '/\[Ordinal\/Name Pointer\] Table/,/^$/p' "$W/$1.dump" | grep -qw "$3" \
    && ok "$2 exports $3" || bad "$2 does not export $3"
  local dlls foreign=""; dlls="$(sed -n 's/^[[:space:]]*DLL Name: *//p' "$W/$1.dump" | tr -d '\r' | sort -u)"
  [ -n "$dlls" ] || { bad "$2: no DLL read (every plugin needs KERNEL32)"; return; }
  while IFS= read -r dll; do windows_has "$dll" || foreign="$foreign $dll"; done <<<"$dlls"
  [ -z "$foreign" ] && ok "$2 needs only what Windows has" || bad "$2 needs what Windows hasn't got:$foreign"
}
check_format WindowsCheck WindowsCheck.clap clap_entry
check_format WindowsCheckVST3 WindowsCheckVST3.vst3 GetPluginFactory
echo "windows: $PASS passed, $FAIL failed"; [ "$FAIL" = 0 ]
