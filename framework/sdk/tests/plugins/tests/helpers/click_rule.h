// The click rule shared by the live-change tests (preset_live, tuning): a change made while audio plays must not
// add a step larger than the sound already has. Header-only, no platform headers.
//
// A "step" is |x[i] - x[i-1]|; the rule compares the largest step of a render with the changed value against the
// largest step of the same window in the renders that never had a jump (steady before, steady after), with
// float_rel_eps of slack (tests/thresholds.json).
#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

namespace gsdftest {

using Vec = std::vector<float>;

// A stereo render.
struct StereoOut {
  Vec l, r;
  bool ok = false;
};

inline double maxAbs(const Vec& v) {
  double m = 0;
  for (float s : v) m = std::max(m, (double) std::fabs(s));
  return m;
}

// Largest step whose later sample lies in [from, to) (from >= 1; `to` is clamped to the length).
inline double maxStep(const Vec& v, size_t from, size_t to) {
  double m = 0;
  to = std::min(to, v.size());
  for (size_t i = std::max<size_t>(from, 1); i < to; ++i) m = std::max(m, std::fabs((double) v[i] - (double) v[i - 1]));
  return m;
}
inline double maxStep(const Vec& v) { return maxStep(v, 1, v.size()); }
inline double maxStep(const StereoOut& o) { return std::max(maxStep(o.l), maxStep(o.r)); }
inline double maxStep(const StereoOut& o, size_t from, size_t to) {
  return std::max(maxStep(o.l, from, to), maxStep(o.r, from, to));
}

// Largest |a - b| over both channels, relative to the largest |b| (no free normalisation), over [from, size).
inline double relDiff(const StereoOut& a, const StereoOut& b, size_t from = 0) {
  if (a.l.size() != b.l.size() || a.r.size() != b.r.size()) return 1e9;
  double d = 0, peak = std::max(maxAbs(b.l), maxAbs(b.r));
  for (size_t i = from; i < a.l.size(); ++i)
    d = std::max({d, std::fabs((double) a.l[i] - b.l[i]), std::fabs((double) a.r[i] - b.r[i])});
  return peak == 0.0 ? d : d / peak;
}

inline bool finite(const StereoOut& o) {
  for (float s : o.l) if (!std::isfinite(s)) return false;
  for (float s : o.r) if (!std::isfinite(s)) return false;
  return true;
}

}  // namespace gsdftest
