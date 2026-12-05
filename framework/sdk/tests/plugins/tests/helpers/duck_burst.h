// The duck's test stimulus and its derived bounds, shared by golden_duck_v1 and the
// plugin tests, so all of them judge one definition. Header-only.
#pragma once

#include "tests/thresholds_read.h"
#include "tests/helpers/render_blocks.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace gsdftest {

// The key: bursts of tone_hz at 0 dBFS, 50 ms on, 450 ms off. 500 ms is one beat at 120 BPM, the SMF
// default tempo. The first burst starts at 100 ms so there is signal-free time before it to judge.
inline constexpr double kBurstOnS = 0.05, kBurstPeriodS = 0.5, kBurstFirstS = 0.1;
// The duck's follower times, the module's defaults (the SDK ducker's 5 ms / 120 ms).
inline constexpr double kDuckAttackMs = 5.0, kDuckReleaseMs = 120.0;
// The dip is "passed" at -20 dB: 10^(-20/20).
inline constexpr double kDipGain = 0.1;

inline size_t burstSamples(double s, double rate) { return (size_t) std::llround(s * rate); }

// n samples of the train, `tone` Hz, both channels equal; at most `count` bursts.
inline std::vector<float> burstKey(size_t n, double rate, double tone, size_t count = (size_t) -1) {
  std::vector<float> k(n, 0.0f);
  const size_t on = burstSamples(kBurstOnS, rate);
  for (size_t b = 0; b < count; ++b) {
    const size_t at = burstSamples(kBurstFirstS + (double) b * kBurstPeriodS, rate);
    if (at >= n) break;
    for (size_t i = 0; i < on && at + i < n; ++i) k[at + i] = (float) std::sin(2.0 * M_PI * tone * (double) i / rate);
  }
  return k;
}

inline std::vector<size_t> burstOnsets(size_t n, double rate, size_t count = (size_t) -1) {
  std::vector<size_t> o;
  for (size_t b = 0; b < count; ++b) {
    const size_t at = burstSamples(kBurstFirstS + (double) b * kBurstPeriodS, rate);
    if (at >= n) break;
    o.push_back(at);
  }
  return o;
}

// The follower law written out in double, from the SDK's description (EnvFollower: env = r + a(env - r),
// a = exp(-1/(tau sr)), attack while r > env, release otherwise) and the ducker's gain law
// duck = max(0, 1 - amount * env * 4). The amount (0..1) is smoothed as the SDK ducker does, one pole of
// kDuckSmoothMs, from `startAmount` (default: already there). Per-sample duck for the key `k` (one
// channel). An independent reimplementation, not the module's code.
inline constexpr double kDuckSmoothMs = 12.0;  // examples/ducker/plugin.cpp, duckSm.setup(sr, 12)
inline std::vector<double> referenceDuck(const std::vector<float>& k, double rate, double amount,
                                         double attackMs = kDuckAttackMs, double releaseMs = kDuckReleaseMs,
                                         double startAmount = -1.0) {
  const double aA = std::exp(-1.0 / (attackMs * 0.001 * rate)), aR = std::exp(-1.0 / (releaseMs * 0.001 * rate));
  const double aS = std::exp(-1.0 / (kDuckSmoothMs * 0.001 * rate));
  double env = 0, sm = startAmount < 0.0 ? amount : startAmount;
  std::vector<double> d(k.size());
  for (size_t i = 0; i < k.size(); ++i) {
    const double r = std::fabs((double) k[i]);
    const double a = r > env ? aA : aR;
    env = r + a * (env - r);
    sm = amount + aS * (sm - amount);
    d[i] = std::max(0.0, 1.0 - sm * env * 4.0);
  }
  return d;
}

// First index >= from with d <= kDipGain, or d.size().
inline size_t firstDip(const std::vector<double>& d, size_t from) {
  for (size_t i = from; i < d.size(); ++i) if (d[i] <= kDipGain) return i;
  return d.size();
}

// Fewest samples a full-scale constant key needs to take env past (1 - 0.1)/4 at the attack time:
// the earliest any dip can pass -20 dB, since a sine key never exceeds that constant. Counted so that the
// onset sample is sample 1 of the rise. env_n = 1 - a^n.
inline size_t earliestDipSamples(double rate, double attackMs = kDuckAttackMs) {
  const double a = std::exp(-1.0 / (attackMs * 0.001 * rate));
  const double need = (1.0 - kDipGain) / 4.0;
  return (size_t) std::ceil(std::log(1.0 - need) / std::log(a));
}

// Longest the release can take to bring the duck back within tolDb of unity after a key that never
// exceeded full scale: env <= 1 at the burst's end, falls at the release time, and the duck is within
// tolDb when amount(<=1) * env * 4 <= 1 - 10^(-tolDb/20). Seconds from the burst's end.
inline double recoverySeconds(double tolDb, double releaseMs = kDuckReleaseMs) {
  const double envLim = (1.0 - std::pow(10.0, -tolDb / 20.0)) / 4.0;
  return releaseMs * 0.001 * std::log(1.0 / envLim);
}

// What a render shows of the duck. The gain is out/in where the input is not near zero (|in| >= 1 % of
// its peak, so the ratio is not noise), NaN where it is.
inline std::vector<double> gainOf(const std::vector<float>& in, const std::vector<float>& out, double peak) {
  std::vector<double> g(in.size(), std::nan(""));
  for (size_t i = 0; i < in.size(); ++i)
    if (std::fabs((double) in[i]) >= 0.01 * peak) g[i] = (double) out[i] / (double) in[i];
  return g;
}

// First index >= from where the measured gain is <= kDipGain (NaN gaps skipped), or g.size().
inline size_t measuredDip(const std::vector<double>& g, size_t from) {
  for (size_t i = from; i < g.size(); ++i) if (!std::isnan(g[i]) && g[i] <= kDipGain) return i;
  return g.size();
}

}  // namespace gsdftest
