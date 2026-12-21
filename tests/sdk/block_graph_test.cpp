// BlockGraph (<gsdf/block_graph.h>), proven against hand wiring sample for sample (memcmp) at every rate and block size
// of the thresholds grid, live and offline, with a burst key and with none:
//   1. GSDF Test's graph against the hand-wired GSDF Test in this file, at the defaults and moved settings; latency 28
//   3. scratch graphs against a hand-written oracle each: a split summed at out, a key from a block's output, a dry/wet
//      whose wet arrives first, a bypassed saturator, two wires into one input; and a single wire is a copy (-0.0f)
//   4. every refusal, its exact text, the graph unchanged after it
//   5. a block with no path to out never runs; no wire into out is silence at latency 0
//   6. process() allocates nothing (a counting global operator new)
//   7. blockAs<B>(node): the instance the graph runs, by type; null for another type or no such node
#include <gsdf/block_graph.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <vector>

// ---- 6. Every allocation counted while `g_counting` is set (around BlockGraph::process only). ----
static std::atomic<bool> g_counting{false};
static std::atomic<long> g_allocs{0};
void* operator new(std::size_t n) {
  if (g_counting.load(std::memory_order_relaxed)) g_allocs.fetch_add(1, std::memory_order_relaxed);
  if (void* p = std::malloc(n ? n : 1)) return p;
  throw std::bad_alloc();
}
void* operator new[](std::size_t n) { return operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

namespace {

// The grid, tests/plugins/tests/thresholds.json: rates_hz, block_sizes, tone_hz, levels_dbfs (-18, EBU R68 line-up).
constexpr double kRates[] = {44100.0, 48000.0, 96000.0};
constexpr int kBlocks[] = {1, 37, 8192};
constexpr double kToneHz = 997.0, kLevelDb = -18.0;
// The key: bursts of tone_hz at 0 dBFS, 50 ms on every 500 ms from 100 ms (tests/plugins/tests/helpers/duck_burst.h).
constexpr double kBurstOnS = 0.05, kBurstPeriodS = 0.5, kBurstFirstS = 0.1;
// Long enough for two bursts and their 120 ms release.
constexpr double kSeconds = 0.8;
// The saturator's fixed latency (OversampledTanhSaturator::latencySamples(), the 02-01 render hashes).
constexpr int kTestLatency = 28;

using Block = gsdf::AudioBlock<float>;

// ---- GSDF Test, wired by hand: the oracle of part 1, tests/plugins/test/plugin.cpp as it was. ----
constexpr int kGain = 0, kMix = 1, kDrive = 2, kDuck = 3;
constexpr float kDuckAttackMs = 5.0f, kDuckReleaseMs = 120.0f;
struct Targets {
  float mix[1], outDb[1], drive[1], duck[3];
};
Targets targetsFrom(const float* p) {
  Targets t;
  t.mix[0] = p[kMix];
  t.outDb[0] = p[kGain];
  t.drive[0] = p[kDrive];
  t.duck[0] = p[kDuck];
  t.duck[1] = kDuckAttackMs;
  t.duck[2] = kDuckReleaseMs;
  return t;
}
constexpr float kDefaults[4] = {0.0f, 0.0f, 2.0f, 0.0f};

struct HandWired {
  void prepare(const gsdf::ProcessSpec& spec) {
    nch_ = (int) spec.numChannels;
    maxBlock_ = std::max(1, (int) spec.maximumBlockSize);
    const Targets t = targetsFrom(kDefaults);
    drive_.prepare(spec, t.drive);
    mix_.prepare(spec, t.mix, drive_.latencySamples());
    out_.prepare(spec, t.outDb);
    duck_.prepare(spec, t.duck);
    key_.prepare(nch_, maxBlock_, drive_.latencySamples());
    ioPtr_.assign((size_t) nch_, nullptr);
  }
  int latencySamples() const { return drive_.latencySamples(); }
  void run(Block& io, const Block* key, const float* p, bool offline) {
    const size_t total = io.getNumSamples();
    const int ioCh = std::min((int) io.getNumChannels(), nch_);
    for (size_t pos = 0; pos < total;) {
      const size_t n = std::min(total - pos, (size_t) maxBlock_);
      for (int c = 0; c < ioCh; ++c) ioPtr_[(size_t) c] = io.getChannelPointer((size_t) c) + pos;
      Block s(ioPtr_.data(), (size_t) ioCh, n);
      const Targets t = targetsFrom(p);
      mix_.set(t.mix);
      Block& wet = mix_.beginWet(s);
      drive_.set(t.drive);
      drive_.process(wet, gsdf::BlockIo{nullptr, offline});
      mix_.process(s, wet);
      out_.set(t.outDb);
      out_.process(s, gsdf::BlockIo{nullptr, offline});
      const Block& k = key_.process(key, pos, n);
      duck_.set(t.duck);
      duck_.process(s, gsdf::BlockIo{&k, offline});
      pos += n;
    }
  }
  gsdf::blocks::Parallel mix_;
  gsdf::blocks::TanhSaturator drive_;
  gsdf::blocks::Gain out_;
  gsdf::blocks::Ducker duck_;
  gsdf::SidechainKeyDelay key_;
  std::vector<float*> ioPtr_;
  int nch_ = 2, maxBlock_ = 128;
};

// GSDF Test as a graph: in -> drive; in -> mix.dry; drive -> mix.wet; mix -> gain; gain -> duck;
// in.sidechain -> duck.key; duck -> out.
struct TestGraph {
  gsdf::BlockGraph g;
  int mix, drive, gain, duck;
  TestGraph() {
    const Targets t = targetsFrom(kDefaults);
    mix = g.add<gsdf::blocks::DryWet>("mix", t.mix);
    drive = g.add<gsdf::blocks::TanhSaturator>("drive", t.drive);
    gain = g.add<gsdf::blocks::Gain>("gain", t.outDb);
    duck = g.add<gsdf::blocks::Ducker>("duck", t.duck);
    for (const char* w : {"in>drive", "in>mix.dry", "drive>mix.wet", "mix>gain", "gain>duck", "in.sidechain>duck.key",
                          "duck>out"}) {
      const std::string s(w);
      const std::string why = g.connect(s.substr(0, s.find('>')), s.substr(s.find('>') + 1));
      if (!why.empty()) std::printf("FAIL GSDF Test's wire %s: %s\n", w, why.c_str()), ++failures;
    }
  }
  void set(const float* p) {
    const Targets t = targetsFrom(p);
    g.setSetting(mix, 0, t.mix[0]);
    g.setSetting(drive, 0, t.drive[0]);
    g.setSetting(gain, 0, t.outDb[0]);
    for (int r = 0; r < 3; ++r) g.setSetting(duck, r, t.duck[r]);
  }
};

std::string connectAll(gsdf::BlockGraph& g, std::initializer_list<const char*> wires) {
  for (const char* w : wires) {
    const std::string s(w);
    const std::string why = g.connect(s.substr(0, s.find('>')), s.substr(s.find('>') + 1));
    if (!why.empty()) return std::string(w) + ": " + why;
  }
  return std::string();
}

struct Stimulus {
  std::vector<float> l, r, key;
};
Stimulus stimulus(double rate) {
  Stimulus s;
  const size_t n = (size_t) std::llround(kSeconds * rate);
  const double amp = std::pow(10.0, kLevelDb / 20.0);
  s.l.resize(n);
  s.r.resize(n);
  s.key.assign(n, 0.0f);
  const double twoPi = 2.0 * std::acos(-1.0);
  for (size_t i = 0; i < n; ++i) {
    s.l[i] = (float) (amp * std::sin(twoPi * kToneHz * (double) i / rate));
    // The right channel a quarter cycle on, so a swapped channel shows.
    s.r[i] = (float) (amp * std::cos(twoPi * kToneHz * (double) i / rate));
  }
  const size_t on = (size_t) std::llround(kBurstOnS * rate);
  for (int b = 0;; ++b) {
    const size_t at = (size_t) std::llround((kBurstFirstS + b * kBurstPeriodS) * rate);
    if (at >= n) break;
    for (size_t i = 0; i < on && at + i < n; ++i) s.key[at + i] = (float) std::sin(twoPi * kToneHz * (double) i / rate);
  }
  return s;
}

// Renders `st` through `proc(io, key)` in host blocks of `block`; returns both channels end to end.
template <class Proc>
std::vector<float> render(const Stimulus& st, int block, bool withKey, Proc proc) {
  std::vector<float> l(st.l), r(st.r);
  const size_t n = l.size();
  for (size_t pos = 0; pos < n; pos += (size_t) block) {
    const size_t m = std::min((size_t) block, n - pos);
    float* ch[2] = {l.data() + pos, r.data() + pos};
    Block io(ch, 2, m);
    float* kc[2] = {const_cast<float*>(st.key.data()) + pos, const_cast<float*>(st.key.data()) + pos};
    Block key(kc, 2, m);
    proc(io, withKey ? &key : nullptr);
  }
  l.insert(l.end(), r.begin(), r.end());
  return l;
}

// The graph's process, its allocations counted (6).
void graphProcess(gsdf::BlockGraph& g, Block& io, const Block* key, bool offline) {
  g_counting.store(true);
  g.process(io, key, offline);
  g_counting.store(false);
}

gsdf::ProcessSpec specOf(double rate, int maxBlock, bool offline) {
  gsdf::ProcessSpec spec;
  spec.sampleRate = rate;
  spec.maximumBlockSize = (uint32_t) maxBlock;
  spec.numChannels = 2;
  spec.offline = offline;
  return spec;
}

struct Case {
  double rate;
  int block, maxBlock;
  bool offline, withKey;
};
std::string describe(const Case& c) {
  char b[160];
  std::snprintf(b, sizeof b, "%g Hz, block %d (max %d), %s, %s", c.rate, c.block, c.maxBlock,
                c.offline ? "offline" : "live", c.withKey ? "burst key" : "no key");
  return b;
}

// Every case of the grid: rates x blocks (and once a host block over its promise of 37) x live/offline x key/none.
template <class Fn>
void forGrid(Fn fn) {
  for (double rate : kRates) {
    const Stimulus st = stimulus(rate);
    for (int block : kBlocks)
      for (int over = 0; over < (block == 8192 ? 2 : 1); ++over)
        for (bool offline : {false, true})
          for (bool withKey : {true, false}) fn(st, Case{rate, block, over ? 37 : block, offline, withKey});
  }
}

int g_cases = 0;
void same(const std::string& what, const Case& c, const std::vector<float>& a, const std::vector<float>& b) {
  ++g_cases;
  size_t first = a.size();
  for (size_t i = 0; i < a.size(); ++i)
    if (std::memcmp(&a[i], &b[i], sizeof(float)) != 0) { first = i; break; }
  if (a.size() != b.size() || first != a.size())
    std::printf("FAIL %s, %s: sample %zu differs, oracle %.9g graph %.9g\n", what.c_str(), describe(c).c_str(), first,
                first < a.size() ? a[first] : 0.0, first < b.size() ? b[first] : 0.0), ++failures;
}

// ---- 3. The scratch graphs' oracles: each slices at maximumBlockSize as the graph does. ----
struct Buf {  // a stereo scratch of maximumBlockSize
  std::vector<float> d;
  float* p[2];
  int max = 0;
  void prepare(int maxBlock) {
    max = maxBlock;
    d.assign((size_t) maxBlock * 2, 0.0f);
    p[0] = d.data();
    p[1] = d.data() + maxBlock;
  }
  Block of(size_t n) { return Block(p, 2, n); }
  void copyFrom(const Block& s) {
    for (size_t c = 0; c < 2; ++c) std::copy(s.getChannelPointer(c), s.getChannelPointer(c) + s.getNumSamples(), p[c]);
  }
};
template <class Slice>
void sliced(Block& io, int maxBlock, Slice slice) {
  for (size_t pos = 0; pos < io.getNumSamples();) {
    const size_t n = std::min(io.getNumSamples() - pos, (size_t) maxBlock);
    Block s = io.getSubBlock(pos, n);
    slice(s, pos, n);
    pos += n;
  }
}
void addInto(Block& d, const Block& x) {
  for (size_t c = 0; c < 2; ++c)
    for (size_t i = 0; i < d.getNumSamples(); ++i) d.getChannelPointer(c)[i] += x.getChannelPointer(c)[i];
}

const float kDrive6[1] = {6.0f}, kGainM6[1] = {-6.0f}, kMix50[1] = {50.0f}, kDuck60[3] = {60.0f, 5.0f, 120.0f};

// a) A split summed at out with two latencies: in -> drive -> out, in -> gain -> out. Oracle: drive + gain delayed 28.
struct SplitOracle {
  gsdf::blocks::TanhSaturator drive;
  gsdf::blocks::Gain gain;
  gsdf::IntegerDelayLine line;
  Buf a, b;
  int max = 1;
  void prepare(const gsdf::ProcessSpec& s) {
    max = (int) s.maximumBlockSize;
    drive.prepare(s, kDrive6);
    gain.prepare(s, kGainM6);
    line.prepare(2, kTestLatency);
    a.prepare(max);
    b.prepare(max);
  }
  void run(Block& io, const Block*, bool offline) {
    sliced(io, max, [&](Block& s, size_t, size_t n) {
      drive.set(kDrive6);
      a.copyFrom(s);
      Block x = a.of(n);
      drive.process(x, {nullptr, offline});
      gain.set(kGainM6);
      b.copyFrom(s);
      Block y = b.of(n);
      gain.process(y, {nullptr, offline});
      line.process(y, kTestLatency);
      for (size_t c = 0; c < 2; ++c) std::copy(x.getChannelPointer(c), x.getChannelPointer(c) + n, s.getChannelPointer(c));
      addInto(s, y);
    });
  }
};
void splitGraph(gsdf::BlockGraph& g) {
  g.add<gsdf::blocks::TanhSaturator>("drive", kDrive6);
  g.add<gsdf::blocks::Gain>("gain", kGainM6);
  const std::string why = connectAll(g, {"in>drive", "in>gain", "drive>out", "gain>out"});
  if (!why.empty()) std::printf("FAIL split: %s\n", why.c_str()), ++failures;
}

// b) A ducker keyed from a block's output: in -> duck, in -> drive -> duck.key. The key arrives 28 late: the main
//    input is delayed 28 to meet it.
struct KeyFromBlockOracle {
  gsdf::blocks::TanhSaturator drive;
  gsdf::blocks::Ducker duck;
  gsdf::IntegerDelayLine line;
  Buf k, m;
  int max = 1;
  void prepare(const gsdf::ProcessSpec& s) {
    max = (int) s.maximumBlockSize;
    duck.prepare(s, kDuck60);
    drive.prepare(s, kDrive6);
    line.prepare(2, kTestLatency);
    k.prepare(max);
    m.prepare(max);
  }
  void run(Block& io, const Block*, bool offline) {
    sliced(io, max, [&](Block& s, size_t, size_t n) {
      duck.set(kDuck60);
      drive.set(kDrive6);
      k.copyFrom(s);
      Block key = k.of(n);
      drive.process(key, {nullptr, offline});
      m.copyFrom(s);
      Block x = m.of(n);
      line.process(x, kTestLatency);
      duck.process(x, {&key, offline});
      for (size_t c = 0; c < 2; ++c) std::copy(x.getChannelPointer(c), x.getChannelPointer(c) + n, s.getChannelPointer(c));
    });
  }
};
void keyFromBlockGraph(gsdf::BlockGraph& g) {
  g.add<gsdf::blocks::Ducker>("duck", kDuck60);
  g.add<gsdf::blocks::TanhSaturator>("drive", kDrive6);
  const std::string why = connectAll(g, {"in>duck", "in>drive", "drive>duck.key", "duck>out"});
  if (!why.empty()) std::printf("FAIL key from a block: %s\n", why.c_str()), ++failures;
}

// c) A dry/wet whose WET arrives first: in -> drive -> mix.dry, in -> mix.wet. The graph delays the wet wire 28; the
//    block's own dry delay is 0.
struct WetFirstOracle {
  gsdf::blocks::TanhSaturator drive;
  gsdf::FaderDryWetMix mix;
  gsdf::IntegerDelayLine line;
  Buf d, w;
  int max = 1;
  void prepare(const gsdf::ProcessSpec& s) {
    max = (int) s.maximumBlockSize;
    mix.prepare(s, kMix50[0], 0);
    drive.prepare(s, kDrive6);
    line.prepare(2, kTestLatency);
    d.prepare(max);
    w.prepare(max);
  }
  void run(Block& io, const Block*, bool offline) {
    sliced(io, max, [&](Block& s, size_t, size_t n) {
      mix.setMix(kMix50[0]);
      drive.set(kDrive6);
      d.copyFrom(s);
      Block dry = d.of(n);
      drive.process(dry, {nullptr, offline});
      w.copyFrom(s);
      Block wet = w.of(n);
      line.process(wet, kTestLatency);
      mix.process(dry, wet);
      for (size_t c = 0; c < 2; ++c) std::copy(dry.getChannelPointer(c), dry.getChannelPointer(c) + n, s.getChannelPointer(c));
    });
  }
};
void wetFirstGraph(gsdf::BlockGraph& g) {
  g.add<gsdf::blocks::DryWet>("mix", kMix50);
  g.add<gsdf::blocks::TanhSaturator>("drive", kDrive6);
  const std::string why = connectAll(g, {"in>drive", "drive>mix.dry", "in>mix.wet", "mix>out"});
  if (!why.empty()) std::printf("FAIL wet first: %s\n", why.c_str()), ++failures;
}

// d) A bypassed saturator: in -> drive (bypassed) -> gain -> out. Oracle: the input delayed 28, then the gain.
struct BypassOracle {
  gsdf::blocks::Gain gain;
  gsdf::IntegerDelayLine line;
  int max = 1;
  void prepare(const gsdf::ProcessSpec& s) {
    max = (int) s.maximumBlockSize;
    gain.prepare(s, kGainM6);
    line.prepare(2, kTestLatency);
  }
  void run(Block& io, const Block*, bool offline) {
    sliced(io, max, [&](Block& s, size_t, size_t) {
      gain.set(kGainM6);
      line.process(s, kTestLatency);
      gain.process(s, {nullptr, offline});
    });
  }
};
void bypassGraph(gsdf::BlockGraph& g) {
  g.add<gsdf::blocks::TanhSaturator>("drive", kDrive6, true);
  g.add<gsdf::blocks::Gain>("gain", kGainM6);
  const std::string why = connectAll(g, {"in>drive", "drive>gain", "gain>out"});
  if (!why.empty()) std::printf("FAIL bypass: %s\n", why.c_str()), ++failures;
}

// e) Two wires into one input: in -> gain.in and in -> drive -> gain.in. Oracle: the input delayed 28 (the first wire,
//    copied) plus the saturator (added), then the gain.
struct TwoWiresOracle {
  gsdf::blocks::TanhSaturator drive;
  gsdf::blocks::Gain gain;
  gsdf::IntegerDelayLine line;
  Buf a, b;
  int max = 1;
  void prepare(const gsdf::ProcessSpec& s) {
    max = (int) s.maximumBlockSize;
    drive.prepare(s, kDrive6);
    gain.prepare(s, kGainM6);
    line.prepare(2, kTestLatency);
    a.prepare(max);
    b.prepare(max);
  }
  void run(Block& io, const Block*, bool offline) {
    sliced(io, max, [&](Block& s, size_t, size_t n) {
      drive.set(kDrive6);
      a.copyFrom(s);
      Block x = a.of(n);
      drive.process(x, {nullptr, offline});
      gain.set(kGainM6);
      b.copyFrom(s);
      Block y = b.of(n);
      line.process(y, kTestLatency);
      addInto(y, x);
      gain.process(y, {nullptr, offline});
      for (size_t c = 0; c < 2; ++c) std::copy(y.getChannelPointer(c), y.getChannelPointer(c) + n, s.getChannelPointer(c));
    });
  }
};
void twoWiresGraph(gsdf::BlockGraph& g) {
  g.add<gsdf::blocks::TanhSaturator>("drive", kDrive6);
  g.add<gsdf::blocks::Gain>("gain", kGainM6);
  const std::string why = connectAll(g, {"in>drive", "in>gain.in", "drive>gain.in", "gain>out"});
  if (!why.empty()) std::printf("FAIL two wires: %s\n", why.c_str()), ++failures;
}

template <class Oracle>
void scratch(const char* name, void (*build)(gsdf::BlockGraph&), int latency) {
  forGrid([&](const Stimulus& st, const Case& c) {
    const gsdf::ProcessSpec spec = specOf(c.rate, c.maxBlock, c.offline);
    Oracle o;
    o.prepare(spec);
    gsdf::BlockGraph g;
    build(g);
    g.prepare(spec);
    if (g.latencySamples() != latency)
      std::printf("FAIL %s: latency %d, wanted %d\n", name, g.latencySamples(), latency), ++failures;
    const std::vector<float> a = render(st, c.block, c.withKey, [&](Block& io, const Block* k) { o.run(io, k, c.offline); });
    const std::vector<float> b = render(st, c.block, c.withKey, [&](Block& io, const Block* k) {
      graphProcess(g, io, k, c.offline);
    });
    same(name, c, a, b);
  });
}

// ---- 5. A block type that counts its process() calls, registered from a static initialiser. ----
std::atomic<long> g_counterCalls{0};
struct Counter {
  static constexpr const char* kId = "test_counter";
  static constexpr const char* kLabel = "Test Counter";
  static constexpr gsdf::ParamInfo kSettings[] = {{"level", "Level", "dB", -60.0f, 12.0f, 0.0f}};
  static constexpr int kNumSettings = 1;
  static constexpr bool kKeyed = false, kHoldsWetChain = false;
  void prepare(const gsdf::ProcessSpec&, const float*) {}
  void set(const float*) {}
  void process(Block& io, const gsdf::BlockIo&) {
    g_counterCalls.fetch_add(1);
    io.multiplyBy(2.0f);
  }
  void reset() {}
  int latencySamples() const { return 0; }
};
const gsdf::BlockType kCounterType[] = {gsdf::detail::blockTypeOf<Counter>()};
const bool kCounterRegistered = gsdf::registerBlocks(kCounterType, 1);

}  // namespace

int main() {
  // ---- 1. GSDF Test's graph against the hand wiring. ----
  const float moved[4] = {-12.0f, 50.0f, 10.0f, 60.0f};  // gain, mix, drive, duck: the moved settings
  forGrid([&](const Stimulus& st, const Case& c) {
    for (int set = 0; set < 2; ++set) {
      const float* p = set == 0 ? kDefaults : moved;
      const gsdf::ProcessSpec spec = specOf(c.rate, c.maxBlock, c.offline);
      HandWired hand;
      hand.prepare(spec);
      TestGraph tg;
      tg.g.prepare(spec);
      if (tg.g.latencySamples() != kTestLatency || hand.latencySamples() != kTestLatency)
        std::printf("FAIL GSDF Test's graph: latency %d, wanted %d\n", tg.g.latencySamples(), kTestLatency), ++failures;
      const std::vector<float> a = render(st, c.block, c.withKey, [&](Block& io, const Block* k) {
        hand.run(io, k, p, c.offline);
      });
      const std::vector<float> b = render(st, c.block, c.withKey, [&](Block& io, const Block* k) {
        tg.set(p);
        graphProcess(tg.g, io, k, c.offline);
      });
      same(set ? "GSDF Test, moved" : "GSDF Test, defaults", c, a, b);
    }
  });
  std::printf("  1. GSDF Test: %d renders bit for bit\n", g_cases);

  // ---- 3. Scratch graphs against their oracles. ----
  {
    const int before = g_cases;
    scratch<SplitOracle>("split summed at out", &splitGraph, kTestLatency);
    scratch<KeyFromBlockOracle>("ducker keyed from a block", &keyFromBlockGraph, kTestLatency);
    scratch<WetFirstOracle>("dry/wet, wet first", &wetFirstGraph, kTestLatency);
    scratch<BypassOracle>("bypassed saturator", &bypassGraph, kTestLatency);
    scratch<TwoWiresOracle>("two wires into one input", &twoWiresGraph, kTestLatency);
    std::printf("  3. scratch graphs: %d renders bit for bit\n", g_cases - before);

    // A single wire is a copy: -0.0f goes in -> gain (0 dB) -> out and comes out -0.0f, not 0 + -0 = +0.
    gsdf::BlockGraph g;
    g.add<gsdf::blocks::Gain>("gain", nullptr);
    CHECK(connectAll(g, {"in>gain", "gain>out"}).empty());
    g.prepare(specOf(48000.0, 37, false));
    std::vector<float> l(64, -0.0f), r(64, -0.0f);
    float* ch[2] = {l.data(), r.data()};
    Block io(ch, 2, l.size());
    graphProcess(g, io, nullptr, false);
    bool negZero = true;
    for (float v : l) negZero = negZero && std::signbit(v) && v == 0.0f;
    if (!negZero) std::printf("FAIL a single wire is not a copy: -0.0f came out as %g (sign %d)\n", l[0], (int) std::signbit(l[0])), ++failures;
  }

  // ---- 4. Refusals: the exact text, and the graph unchanged after each. ----
  {
    gsdf::BlockGraph g;
    g.add<gsdf::blocks::TanhSaturator>("drive", kDrive6);
    g.add<gsdf::blocks::Gain>("gain", kGainM6);
    g.add<gsdf::blocks::Ducker>("duck", kDuck60);
    CHECK(connectAll(g, {"in>drive", "drive>gain", "gain>duck", "in.sidechain>duck.key", "duck>out"}).empty());
    const Stimulus st = stimulus(48000.0);
    auto renderNow = [&] {
      g.prepare(specOf(48000.0, 37, false));
      return render(st, 37, true, [&](Block& io, const Block* k) { graphProcess(g, io, k, false); });
    };
    const std::vector<float> before = renderNow();
    const std::vector<gsdf::GraphWire> wires = g.wires();
    struct Refusal {
      const char *from, *to, *why;
    };
    const Refusal wiresRefused[] = {
        {"duck", "drive", "a loop: drive \xE2\x86\x92 gain \xE2\x86\x92 duck \xE2\x86\x92 drive"},
        {"gain", "drive.in", "a loop: drive \xE2\x86\x92 gain \xE2\x86\x92 drive"},
        {"drive", "drive", "a loop: drive \xE2\x86\x92 drive"},
        {"drive", "in", "a wire cannot go into in: it is the graph's input"},
        {"drive", "in.sidechain", "a wire cannot go into in.sidechain: it is the graph's input"},
        {"out", "gain", "a wire cannot come out of out: it is the graph's output"},
        {"in", "drive", "the wire in \xE2\x86\x92 drive.in is there already"},
        {"duck", "out", "the wire duck \xE2\x86\x92 out is there already"},
        {"in", "duck.side", "block \"duck\" has no input \"side\" (its inputs: in, key)"},
        {"in", "drive.key", "block \"drive\" has no input \"key\" (its inputs: in)"},
        {"nowhere", "out", "no block \"nowhere\""},
        {"in", "nowhere.in", "no block \"nowhere\""},
        {"drive.out", "out", "no source \"drive.out\": a wire comes from in, in.sidechain or a block"},
    };
    for (const Refusal& r : wiresRefused) {
      const std::string why = g.connect(r.from, r.to);
      if (why != r.why) std::printf("FAIL connect %s, %s: \"%s\", wanted \"%s\"\n", r.from, r.to, why.c_str(), r.why), ++failures;
      else std::printf("  refused %s -> %s: %s\n", r.from, r.to, why.c_str());
    }
    const char* idsRefused[][2] = {
        {"in", "a block cannot be called \"in\": that is the graph's input"},
        {"out", "a block cannot be called \"out\": that is the graph's output"},
        {"a.b", "block id \"a.b\" has a dot: a dot separates a block from its input"},
        {"gain", "block id \"gain\" is used already"},
        {"", "a block needs an id"},
    };
    for (auto& r : idsRefused) {
      std::string why;
      const int n = g.add<gsdf::blocks::Gain>(r[0], nullptr, false, &why);
      if (n != -1 || why != r[1]) std::printf("FAIL add \"%s\": %d \"%s\", wanted \"%s\"\n", r[0], n, why.c_str(), r[1]), ++failures;
      else std::printf("  refused id \"%s\": %s\n", r[0], why.c_str());
    }
    CHECK(g.numBlocks() == 3);
    bool wiresSame = g.wires().size() == wires.size();
    for (size_t i = 0; wiresSame && i < wires.size(); ++i)
      wiresSame = g.wires()[i].from == wires[i].from && g.wires()[i].to == wires[i].to;
    CHECK(wiresSame);
    const std::vector<float> after = renderNow();
    CHECK(before.size() == after.size() && std::memcmp(before.data(), after.data(), before.size() * sizeof(float)) == 0);
    // A wire that is refused nothing, then disconnect and connect again: the same render.
    CHECK(g.disconnect("gain", "duck") && !g.disconnect("gain", "duck") && g.connect("gain", "duck").empty());
    const std::vector<float> rewired = renderNow();
    CHECK(std::memcmp(before.data(), rewired.data(), before.size() * sizeof(float)) == 0);
    // Read-backs: ids, settings, bypass.
    CHECK(g.id(1) == "gain" && g.setting(1, 0) == -6.0f && !g.bypassed(0));
    CHECK(g.setSetting("gain", 0, 40.0f) && g.setting(1, 0) == 12.0f && !g.setSetting("gain", 1, 0.0f));
    CHECK(g.setBypass("drive", true) && g.bypassed(0) && !g.setBypass("nowhere", true));
  }

  // ---- 5. A block with no path to out never runs; no wire into out is silence at latency 0. ----
  {
    CHECK(kCounterRegistered);
    const gsdf::BlockType* counter = nullptr;
    for (const gsdf::BlockType* t : gsdf::blockList())
      if (std::strcmp(t->id, "test_counter") == 0) counter = t;
    CHECK(counter != nullptr);
    const Stimulus st = stimulus(48000.0);
    gsdf::BlockGraph plain, dangling;
    plain.add<gsdf::blocks::Gain>("gain", kGainM6);
    CHECK(connectAll(plain, {"in>gain", "gain>out"}).empty());
    dangling.add<gsdf::blocks::Gain>("gain", kGainM6);
    const int c = counter ? dangling.add(*counter, "count", nullptr) : -1;
    CHECK(connectAll(dangling, {"in>gain", "gain>out", "in>count", "gain>count"}).empty());
    plain.prepare(specOf(48000.0, 37, false));
    dangling.prepare(specOf(48000.0, 37, false));
    g_counterCalls = 0;
    const std::vector<float> a = render(st, 37, false, [&](Block& io, const Block* k) { graphProcess(plain, io, k, false); });
    const std::vector<float> b = render(st, 37, false, [&](Block& io, const Block* k) { graphProcess(dangling, io, k, false); });
    CHECK(c >= 0 && !dangling.runs(c) && dangling.runs(0));
    if (g_counterCalls != 0) std::printf("FAIL a block with no path to out ran %ld times\n", g_counterCalls.load()), ++failures;
    CHECK(std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0);
    // The counter does run once it reaches out: the count is live.
    CHECK(dangling.connect("count", "out").empty());
    dangling.prepare(specOf(48000.0, 37, false));
    render(st, 37, false, [&](Block& io, const Block* k) { graphProcess(dangling, io, k, false); });
    CHECK(g_counterCalls > 0 && dangling.runs(c));

    gsdf::BlockGraph silent;
    silent.add<gsdf::blocks::TanhSaturator>("drive", kDrive6);
    CHECK(connectAll(silent, {"in>drive"}).empty());
    silent.prepare(specOf(48000.0, 37, false));
    CHECK(silent.latencySamples() == 0 && !silent.runs(0));
    const std::vector<float> s = render(st, 37, true, [&](Block& io, const Block* k) { graphProcess(silent, io, k, false); });
    bool zero = true;
    for (float v : s) zero = zero && v == 0.0f;
    CHECK(zero);
  }

  // ---- 7. blockAs: the running instance as its own struct, or null for another type or a missing node. ----
  {
    gsdf::BlockGraph g;
    const int d = g.add<gsdf::blocks::TanhSaturator>("drive", kDrive6);
    const int o = g.add<gsdf::blocks::Gain>("gain", kGainM6);
    CHECK(connectAll(g, {"in>drive", "drive>gain", "gain>out"}).empty());
    g.prepare(specOf(48000.0, 37, false));
    const gsdf::blocks::TanhSaturator* sat = g.blockAs<gsdf::blocks::TanhSaturator>(d);
    CHECK(sat != nullptr && g.blockAs<gsdf::blocks::TanhSaturator>(d) == sat);  // one instance, the same each time
    CHECK(sat != nullptr && sat->latencySamples() == g.latencySamples());      // the prepared one the graph runs
    CHECK(g.blockAs<gsdf::blocks::Gain>(o) != nullptr);
    CHECK(g.blockAs<gsdf::blocks::Gain>(d) == nullptr);  // another type
    CHECK(g.blockAs<gsdf::blocks::TanhSaturator>(-1) == nullptr && g.blockAs<gsdf::blocks::TanhSaturator>(2) == nullptr);
    std::printf("  7. blockAs: the instance by type, null for another type or no node\n");
  }

  // ---- 6. No allocation in process: every render above ran with the counter on. ----
  if (g_allocs != 0) std::printf("FAIL process() allocated %ld times\n", g_allocs.load()), ++failures;
  else std::printf("  6. process() allocated 0 times over %d graph renders\n", g_cases);

  if (failures) {
    std::printf("block_graph: %d FAILED\n", failures);
    return 1;
  }
  std::printf("block_graph: all passed\n");
  return 0;
}
