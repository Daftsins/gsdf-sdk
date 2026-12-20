// QualityPair (resample.h): live and offline quality at equal reported latency. Toy processors are pure
// delays of their own latency (3 and 11 samples). This file includes resample.h before dsp.h;
// quality_pair_reverse_test.cpp compiles it again with dsp.h first, so both include orders are checked.
#ifdef QUALITY_PAIR_REVERSE
#include <gsdf/dsp.h>
#include <gsdf/resample.h>
#else
#include <gsdf/resample.h>
#include <gsdf/dsp.h>
#endif
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <vector>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

static long g_news = 0;
static bool g_count = false;
void* operator new(std::size_t n) { if (g_count) ++g_news; if (void* p = std::malloc(n)) return p; throw std::bad_alloc(); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

template <int L>
struct Delayer {
  static constexpr int latencySamples() { return L; }
  void prepare(int channels) { nch_ = channels; hist_.assign((size_t) channels * L, 0.0f); }
  void reset() { std::fill(hist_.begin(), hist_.end(), 0.0f); pos_ = 0; }
  void processChannel(float* io, const float*, int n, int ch) {
    // Each channel keeps its own position: pos_ advances once per channel call, so use per-channel state.
    float* h = &hist_[(size_t) ch * L];
    int& p = posCh_[ch];
    for (int i = 0; i < n; ++i) { const float y = h[p]; h[p] = io[i]; io[i] = y; if (++p == L) p = 0; }
  }
  std::vector<float> hist_;
  int nch_ = 0, pos_ = 0, posCh_[2] = {0, 0};
};
// reset() must also clear the per-channel positions.
template <int L>
struct Toy : Delayer<L> {
  void reset() { Delayer<L>::reset(); this->posCh_[0] = this->posCh_[1] = 0; }
};

using Pair = gsdf::QualityPair<Toy<3>, Toy<11>>;

static gsdf::ProcessSpec spec(bool offline) {
  gsdf::ProcessSpec s{};
  s.sampleRate = 48000.0;
  s.maximumBlockSize = 64;
  s.numChannels = 1;
  s.offline = offline;
  return s;
}

static std::vector<float> run(Pair& p, const std::vector<float>& in, size_t block, int switchAt = -1,
                              bool toOffline = false) {
  std::vector<float> x = in;
  for (size_t at = 0; at < x.size(); at += block) {
    const size_t n = std::min(block, x.size() - at);
    if (switchAt >= 0 && (int) at == switchAt) p.setOffline(toOffline);
    float* ch[1] = {x.data() + at};
    gsdf::AudioBlock<float> b(ch, 1, n);
    p.process(b);
  }
  return x;
}

int main() {
  CHECK(Pair::latencySamples() == 11);
  for (bool off : {false, true}) {
    Pair p;
    p.prepare(spec(off));
    CHECK(p.offline() == off);
    std::vector<float> in(200, 0.0f);
    in[0] = 1.0f;
    auto y = run(p, in, 64);
    for (int i = 0; i < 200; ++i) CHECK(y[(size_t) i] == (i == 11 ? 1.0f : 0.0f));
  }
  {  // switch mid-signal: no jump
    std::vector<float> in(4000);
    float maxIn = 0.0f;
    for (size_t i = 0; i < in.size(); ++i) {
      in[i] = 0.5f * (float) std::sin(0.05 * (double) i) + 0.3f * (float) std::sin(0.31 * (double) i);
      if (i) maxIn = std::max(maxIn, std::fabs(in[i] - in[i - 1]));
    }
    for (bool to : {true, false}) {
      Pair p;
      p.prepare(spec(!to));
      auto y = run(p, in, 64, 1024, to);
      CHECK(p.offline() == to);
      float maxStep = 0.0f;
      for (size_t i = 100; i < y.size(); ++i) maxStep = std::max(maxStep, std::fabs(y[i] - y[i - 1]));
      CHECK(maxStep <= maxIn * 1.0001f);  // both paths carry the same delayed signal: the fade adds nothing
      // and the output equals the plain delayed input throughout
      for (size_t i = 100; i < y.size(); ++i) CHECK(std::fabs(y[i] - in[i - 11]) < 1e-5f);
    }
  }
  {  // a second switch during a fade is held until the fade ends (fade = 480 samples)
    Pair p;
    p.prepare(spec(false));
    std::vector<float> x(64, 0.25f);
    auto blk = [&](void) { float* ch[1] = {x.data()}; gsdf::AudioBlock<float> b(ch, 1, 64); p.process(b); };
    blk();
    p.setOffline(true);
    blk();  // fade starts, offline_ now true
    CHECK(p.offline() == true);
    p.setOffline(false);
    blk();  // still fading (128 of 480)
    CHECK(p.offline() == true);
    for (int i = 0; i < 8; ++i) blk();  // fade ends after 480 samples
    blk();  // the held request applies at the start of this block
    CHECK(p.offline() == false);
  }
  {  // process allocates nothing, including through a switch
    Pair p;
    p.prepare(spec(false));
    std::vector<float> x(64, 0.1f);
    float* ch[1] = {x.data()};
    gsdf::AudioBlock<float> b(ch, 1, 64);
    g_news = 0;
    g_count = true;
    for (int i = 0; i < 40; ++i) {
      if (i % 12 == 5) p.setOffline(!p.offline());
      p.process(b);
    }
    g_count = false;
    CHECK(g_news == 0);
  }
  std::printf(failures ? "quality_pair_test: %d failures\n" : "quality_pair_test ok\n", failures);
  return failures ? 1 : 0;
}
