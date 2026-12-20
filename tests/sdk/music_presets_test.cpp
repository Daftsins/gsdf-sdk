// SPDX-License-Identifier: Apache-2.0
// gsdf::musicPresetFolder and gsdf::musicFolderPresets (user_presets.h): where the Music-folder
// presets live. Plain main, exit 0 = pass, one line per check. Run by tests/test_sdk.sh.
#include <cstdio>
#include <cstdlib>
#include <string>

#include <gsdf/user_presets.h>

static int g_failed = 0;
static void check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "  ok  " : "  FAIL", what);
  if (!ok) ++g_failed;
}

static void setEnv(const char* k, const char* v) {
  if (v) setenv(k, v, 1); else unsetenv(k);
}

int main() {
  setEnv("GSDF_PRESET_ROOT", "/r");
  setEnv("HOME", "/h");
  check(gsdf::musicPresetFolder("Daftsins", "GSDF Test") == "/r/Daftsins/GSDF Test/Presets", "root override");

  setEnv("GSDF_PRESET_ROOT", "");
  check(gsdf::musicPresetFolder("Daftsins", "GSDF Test") == "/h/Music/Daftsins/GSDF Test/Presets", "HOME/Music");
  check(gsdf::musicPresetFolder("", "GSDF Test") == "/h/Music/GSDF/GSDF Test/Presets", "empty vendor is GSDF");

  setEnv("HOME", nullptr);
  setEnv("USERPROFILE", "/u");
  check(gsdf::musicPresetFolder("V", "P") == "/u/Music/V/P/Presets", "USERPROFILE/Music");

  setEnv("USERPROFILE", nullptr);
  check(gsdf::musicPresetFolder("V", "P").empty(), "no home gives empty");

  setEnv("GSDF_PRESET_ROOT", "/r");
  const gsdf::PresetOptions o = gsdf::musicFolderPresets("Daftsins", "GSDF Test");
  check(o.readable, "readable");
  check(o.userFolder == "/r/Daftsins/GSDF Test/Presets", "options folder");

  std::printf(g_failed ? "FAILED\n" : "ok\n");
  return g_failed ? 1 : 0;
}
