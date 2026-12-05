// Shared by the two preset_live executables (plan 04-04): a temp preset folder, the two presets A and B,
// and the preset bar's load. The including .cpp has already included the plugin source (plugins/test/src/plugin.cpp)
// and <gsdf/testing/clap_test_host.h>, so gsdf::clapwrap::self / presetsOf are visible.
#pragma once

#include <gsdf/testing/scratch_dir.h>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <list>
#include <string>

namespace presetlive {

namespace fs = std::filesystem;
using gsdf::testing::ClapTestHost;
using gsdf::testing::ParamEvent;

constexpr uint32_t kParams = 4;  // gain, mix, drive, duck: plugins/test/test.gsdf (its params list order is the identity)
// A = test.gsdf's defaults. B swaps the clean path for the fully driven one and drops the level: the largest jump
// in sound the patch makes without its sidechain (plan 04-04, task 1).
constexpr double kA[kParams] = {0.0, 0.0, 2.0, 0.0};
constexpr double kB[kParams] = {-12.0, 100.0, 20.0, 0.0};
constexpr const char* kNameA = "Live A";
constexpr const char* kNameB = "Live B";

// putenv keeps its pointer, so the strings live until the process ends.
inline void setEnv(const std::string& name, const std::string& value) {
  static std::list<std::string> keep;
  keep.push_back(name + "=" + value);
  putenv(keep.back().data());
}

// HOME points at a fresh temp folder and GSDF_PRESET_ROOT is cleared, before the first preset call.
inline fs::path sandbox(const char* mode) {
  const fs::path home = gsdf::testing::makeScratchDir(std::string("gsdftest_preset_live_") + mode + "_");
  setEnv("HOME", home.string());
  setEnv("USERPROFILE", home.string());
  setEnv("GSDF_PRESET_ROOT", "");
  return home;
}

inline gsdf::PresetManager& presetsOf(ClapTestHost& h) { return gsdf::clapwrap::presetsOf(gsdf::clapwrap::self(h.plugin())); }

// Saves one preset from a host whose values were set to v (through one process call, as automation would).
inline bool savePreset(const char* name, const double* v) {
  ClapTestHost h;
  if (!h.open() || !h.activate(48000.0, 1, 64) || !h.startProcessing()) return false;
  float l[64] = {}, r[64] = {}, ol[64], orr[64];
  float* in[2] = {l, r};
  float* out[2] = {ol, orr};
  ParamEvent ev[kParams];
  for (uint32_t i = 0; i < kParams; ++i) ev[i] = {0, i, v[i]};
  std::string why;
  const bool ok = h.process(in, out, 2, 64, ev, kParams) && presetsOf(h).saveAs(name, gsdf::UserPresetStore::IfExists::Replace, &why);
  if (!ok) std::printf("save of %s failed: %s\n", name, why.c_str());
  h.close();
  return ok;
}

// The index the preset bar's load takes for a saved preset, or -1.
inline int indexOf(ClapTestHost& h, const char* name) {
  gsdf::PresetManager& pm = presetsOf(h);
  pm.rescan();
  const int u = pm.store().indexOfFileName(std::string(name) + ".gsdfpreset");
  return u < 0 ? -1 : (int) pm.numFactory() + u;
}

}  // namespace presetlive
