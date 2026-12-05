// Golden files, shared by the golden check (tests/golden/golden.cpp) and any test that plays a module's
// golden schedule and input through something else (the plugin tests). Header-only.
// Files are raw little-endian float32, interleaved stereo.
#pragma once

#include "tests/thresholds_read.h"
#include "tests/helpers/render_blocks.h"

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace gsdftest {
namespace fs = std::filesystem;

struct Spec {
  int latency = 0;
  std::vector<std::string> qualities;  // empty: one unnamed quality
  std::vector<std::pair<double, std::vector<float>>> schedule;
};

inline std::string readText(const fs::path& p) {
  std::ifstream f(p);
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

inline bool parseSpec(const fs::path& p, Spec& s) {
  const std::string t = readText(p);
  if (t.empty()) return false;
  size_t k = t.find("\"latency\"");
  if (k == std::string::npos) return false;
  s.latency = (int) std::strtol(t.c_str() + t.find(':', k) + 1, nullptr, 10);
  size_t q = t.find("\"qualities\"");
  if (q != std::string::npos) {
    size_t a = t.find('[', q), b = t.find(']', a);
    for (size_t i = a; i < b;) {
      size_t o = t.find('"', i);
      if (o == std::string::npos || o > b) break;
      size_t c = t.find('"', o + 1);
      s.qualities.push_back(t.substr(o + 1, c - o - 1));
      i = c + 1;
    }
  }
  size_t sc = t.find("\"schedule\"");
  if (sc == std::string::npos) return false;
  int depth = 0;
  std::vector<double> nums;  // depth 2: time; depth 3: values
  double time = 0;
  std::vector<float> vals;
  for (const char* c = t.c_str() + t.find('[', sc); *c;) {
    if (*c == '[') { ++depth; ++c; continue; }
    if (*c == ']') {
      if (depth == 3) s.schedule.push_back({time, vals}), vals.clear();
      if (--depth == 0) break;
      ++c;
      continue;
    }
    if (*c == '-' || (*c >= '0' && *c <= '9')) {
      char* e;
      const double v = std::strtod(c, &e);
      if (depth == 2) time = v; else if (depth == 3) vals.push_back((float) v);
      c = e;
      continue;
    }
    ++c;
  }
  return !s.schedule.empty();
}

// Render length 0.25 s: the shortest window level_tol_db in tests/thresholds.json is derived for.
inline constexpr double kRenderSeconds = 0.25;
// Exponential sine sweep 20 Hz -> 20 kHz (Farina; rule P1's swept sine): the audible band.
inline constexpr double kSweepLo = 20.0, kSweepHi = 20000.0;

inline std::string fileName(const std::string& quality, double rate, double level) {
  return (quality.empty() ? "" : quality + "_") + std::to_string((int) rate) + "_" + std::to_string((int) level) +
         ".f32";
}

inline bool readF32(const fs::path& p, std::vector<float>& v) {
  std::ifstream f(p, std::ios::binary);
  if (!f) return false;
  f.seekg(0, std::ios::end);
  const auto bytes = (size_t) f.tellg();
  f.seekg(0);
  v.resize(bytes / sizeof(float));
  f.read((char*) v.data(), (std::streamsize) (v.size() * sizeof(float)));
  return (bool) f;
}


// Interleaved-free stereo input of one golden render. Left: sweep. Right: tone_hz (AES17). Both at peak
// `levelDb`.
inline void goldenInput(const gsdf::JsonValue& th, double rate, double levelDb, std::vector<float>& l, std::vector<float>& r) {
  const size_t N = (size_t) std::llround(kRenderSeconds * rate);
  const double A = dbToLin(levelDb), T = (double) N / rate;
  const double lr = std::log(kSweepHi / kSweepLo), tone = gsdftest::threshold(th, "tone_hz");
  l.assign(N, 0.0f);
  r.assign(N, 0.0f);
  for (size_t i = 0; i < N; ++i) {
    const double t = (double) i / rate;
    l[i] = (float) (A * std::sin(2.0 * M_PI * kSweepLo * T / lr * (std::exp(t / T * lr) - 1.0)));
    r[i] = (float) (A * std::sin(2.0 * M_PI * tone * t));
  }
}

}  // namespace gsdftest
