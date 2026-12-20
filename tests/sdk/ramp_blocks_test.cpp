// A ramped processor must render the same samples whatever the host's block size: a session
// bounced at one buffer size and played at another may not differ. GainT once stepped its ramp
// with `g += step` inside a block but stored `start + step * n` at the block's end, and the two
// round differently (1.01e-5 of peak at 96 kHz, blocks 37 and 64 against 1 and 8192).
#include <gsdf/dsp.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

template <typename T>
static std::vector<T> render(double rate, size_t block, T fromGain, T toGain) {
  const size_t len = 4096, nch = 2;
  std::vector<T> l(len), r(len);
  for (size_t i = 0; i < len; ++i) {
    l[i] = (T) std::sin(0.01 * (double) i);
    r[i] = (T) std::cos(0.013 * (double) i);
  }
  gsdf::GainT<T> g;
  g.setGainLinear(fromGain);
  gsdf::ProcessSpec spec{};
  spec.sampleRate = rate;
  spec.maximumBlockSize = (unsigned) block;
  spec.numChannels = (unsigned) nch;
  g.prepare(spec);
  g.setGainLinear(toGain);
  for (size_t at = 0; at < len; at += block) {
    const size_t n = at + block <= len ? block : len - at;
    T* ch[2] = {l.data() + at, r.data() + at};
    gsdf::AudioBlock<T> b(ch, nch, n);
    g.process(b);
  }
  std::vector<T> out(l);
  out.insert(out.end(), r.begin(), r.end());
  return out;
}

template <typename T>
static int check(const char* type) {
  int bad = 0;
  const double rates[] = {44100.0, 48000.0, 96000.0};
  const size_t blocks[] = {1, 37, 64, 512};
  const T gains[][2] = {{T(1), T(0.1)}, {T(0.25), T(1.7)}, {T(1), T(0)}};
  for (double rate : rates)
    for (auto& gp : gains) {
      const auto ref = render<T>(rate, 8192, gp[0], gp[1]);
      for (size_t bs : blocks) {
        const auto got = render<T>(rate, bs, gp[0], gp[1]);
        if (std::memcmp(ref.data(), got.data(), ref.size() * sizeof(T)) != 0) {
          size_t i = 0;
          while (ref[i] == got[i]) ++i;
          std::printf("FAIL GainT<%s> %.0f Hz gain %g->%g: block %zu differs from block 8192 at sample %zu (%.9g vs %.9g)\n",
                      type, rate, (double) gp[0], (double) gp[1], bs, i, (double) got[i], (double) ref[i]);
          ++bad;
        }
      }
    }
  return bad;
}

int main() {
  const int bad = check<float>("float") + check<double>("double");
  std::printf(bad ? "ramp_blocks: %d case(s) depend on block size\n" : "ramp_blocks: every block size renders the same\n", bad);
  return bad ? 1 : 0;
}
