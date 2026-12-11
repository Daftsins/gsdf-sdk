// Shared by the two tuning_live executables (plan 03-02): GSDF Test's tuning file as the dev reader sees it, written
// and confirmed the way a tuning tool does (temp file + rename, then wait for status.txt to name the file's hash).
// The including .cpp has GSDF_TUNING_FILE defined by tests.cmake (its own folder in the build tree: the real source
// folder's file is never touched by a test).
#pragma once

#include <gsdf/tuning.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>

#ifndef GSDF_TUNING_FILE
#error "tests.cmake defines GSDF_TUNING_FILE for the tuning_live executables"
#endif

namespace tuninglive {

namespace fs = std::filesystem;

inline fs::path file() { return fs::path(GSDF_TUNING_FILE); }
inline fs::path folder() { return file().parent_path(); }

// An empty folder: no tuning file, no status, as a fresh plugin finds it.
inline void resetFolder() {
  std::error_code ec;
  fs::remove_all(folder(), ec);
  fs::create_directories(folder(), ec);
}

// Replaces the tuning file in one step (temp file, then rename), as a tool that must not leave half a file does.
inline bool writeValues(const std::string& text) {
  const fs::path tmp = file().string() + ".tmp";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    f << text;
    if (!f.good()) return false;
  }
  std::error_code ec;
  fs::rename(tmp, file(), ec);
  return !ec;
}

inline std::string hashOf(const std::string& text) { return gsdf::tuning_detail::fnv1a64(text); }

// status.txt's second line ("" before the reader wrote one).
inline std::string statusLine() {
  std::ifstream f(folder() / "status.txt");
  std::string magic, line;
  std::getline(f, magic);
  std::getline(f, line);
  return line;
}

// Waits, wall clock, until the reader says `loaded <hash of text>`. Fills `seen` with the last status line.
inline bool waitLoaded(const std::string& text, std::chrono::milliseconds limit, std::string* seen) {
  const std::string want = "loaded " + hashOf(text) + " ";
  const auto t0 = std::chrono::steady_clock::now();
  for (;;) {
    *seen = statusLine();
    if (seen->compare(0, want.size(), want) == 0) return true;
    if (std::chrono::steady_clock::now() - t0 > limit) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}

// The values the tests move to, as the file a tool writes. The first set is the plan's change; the rows are
// plugin.cpp's kTuning names.
inline std::string valuesText(double attackMs, double releaseMs) {
  char b[128];
  std::snprintf(b, sizeof b, "{\"duck_attack_ms\": %g, \"duck_release_ms\": %g}", attackMs, releaseMs);
  return b;
}

}  // namespace tuninglive
