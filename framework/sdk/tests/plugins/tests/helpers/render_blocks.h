// Test helper: drive a module over stereo buffers in blocks, with parameter changes landing on
// exact sample indices whatever the block size. Shared, header-only.
#pragma once

#include <gsdf/plugin.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace gsdftest {

struct ParamStep {
  size_t at;                  // sample index where these values start
  std::vector<float> values;  // the module's kNumParams values
};

inline double dbToLin(double db) { return std::pow(10.0, db / 20.0); }

// The tone: A sin(2 pi f n / rate), stereo identical.
inline std::vector<float> tone(size_t n, double f, double rate, double amp) {
  std::vector<float> x(n);
  for (size_t i = 0; i < n; ++i) x[i] = (float) (amp * std::sin(2.0 * M_PI * f * (double) i / rate));
  return x;
}

// In place. Segments end at block edges and at schedule points; `sched` sorted by `at`, first at 0.
template <class M>
void renderModule(M& m, std::vector<float>& l, std::vector<float>& r, size_t block,
                  const std::vector<ParamStep>& sched) {
  const size_t N = l.size();
  size_t pos = 0, si = 0;
  while (pos < N) {
    while (si + 1 < sched.size() && sched[si + 1].at <= pos) ++si;
    size_t end = std::min(pos + block, N);
    if (si + 1 < sched.size()) end = std::min(end, std::max(sched[si + 1].at, pos + 1));
    float* ch[2] = {l.data() + pos, r.data() + pos};
    gsdf::AudioBlock<float> blk(ch, 2, end - pos);
    m.process(blk, sched[si].values.data());
    pos = end;
  }
}

// As renderModule, for a keyed module: `kl`/`kr` are the key (same length), cut into the same blocks.
template <class M>
void renderModuleKeyed(M& m, std::vector<float>& l, std::vector<float>& r, std::vector<float>& kl,
                       std::vector<float>& kr, size_t block, const std::vector<ParamStep>& sched) {
  const size_t N = l.size();
  size_t pos = 0, si = 0;
  while (pos < N) {
    while (si + 1 < sched.size() && sched[si + 1].at <= pos) ++si;
    size_t end = std::min(pos + block, N);
    if (si + 1 < sched.size()) end = std::min(end, std::max(sched[si + 1].at, pos + 1));
    float* ch[2] = {l.data() + pos, r.data() + pos};
    float* kc[2] = {kl.data() + pos, kr.data() + pos};
    gsdf::AudioBlock<float> blk(ch, 2, end - pos);
    const gsdf::AudioBlock<float> kb(kc, 2, end - pos);
    m.process(blk, kb, sched[si].values.data());
    pos = end;
  }
}

}  // namespace gsdftest
