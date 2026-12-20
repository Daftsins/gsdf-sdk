// BlockChain (<gsdf/block_chain.h>): GSDF Test's graph built from .gsdf text renders bit for bit as the same four
// gsdf::blocks structs wired by hand the way tests/plugins/test/plugin.cpp wires them, at every rate and block size of
// the thresholds grid, live and offline, with a burst key and with none, at the defaults and at moved settings; its
// latency is 28; a setSetting between two blocks changes the next block's first sample and nothing before.
#include <gsdf/block_chain.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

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

// ---- GSDF Test, wired by hand: tests/plugins/test/plugin.cpp's GsdfDsp, its four controls as Targets. ----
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
  void run(gsdf::AudioBlock<float>& io, const gsdf::AudioBlock<float>* key, const float* p, bool offline) {
    const size_t total = io.getNumSamples();
    const int ioCh = std::min((int) io.getNumChannels(), nch_);
    for (size_t pos = 0; pos < total;) {
      const size_t n = std::min(total - pos, (size_t) maxBlock_);
      for (int c = 0; c < ioCh; ++c) ioPtr_[(size_t) c] = io.getChannelPointer((size_t) c) + pos;
      gsdf::AudioBlock<float> s(ioPtr_.data(), (size_t) ioCh, n);
      runSlice(s, key, pos, p, offline);
      pos += n;
    }
  }
  void runSlice(gsdf::AudioBlock<float>& s, const gsdf::AudioBlock<float>* key, size_t keyOff, const float* p,
                bool offline) {
    const size_t n = s.getNumSamples();
    const Targets t = targetsFrom(p);
    mix_.set(t.mix);
    gsdf::AudioBlock<float>& wet = mix_.beginWet(s);
    drive_.set(t.drive);
    drive_.process(wet, gsdf::BlockIo{nullptr, offline});
    mix_.process(s, wet);
    out_.set(t.outDb);
    out_.process(s, gsdf::BlockIo{nullptr, offline});
    const gsdf::AudioBlock<float>& k = key_.process(key, keyOff, n);
    duck_.set(t.duck);
    duck_.process(s, gsdf::BlockIo{&k, offline});
  }
  gsdf::blocks::Parallel mix_;
  gsdf::blocks::TanhSaturator drive_;
  gsdf::blocks::Gain out_;
  gsdf::blocks::Ducker duck_;
  gsdf::SidechainKeyDelay key_;
  std::vector<float*> ioPtr_;
  int nch_ = 2, maxBlock_ = 128;
};

// GSDF Test as a .gsdf: its graph (tests/plugins/test/plugin.cpp) at its control defaults, the ducker's fixed attack
// and release.
const char* kTestChain =
    "{\"format\": 2, \"blocks\": [\n"
    "  {\"id\": \"mix\", \"block\": \"dry_wet\", \"settings\": {\"mix\": 0}},\n"
    "  {\"id\": \"drive\", \"block\": \"tanh_saturator\", \"settings\": {\"drive\": 2}},\n"
    "  {\"id\": \"gain\", \"block\": \"gain\", \"settings\": {\"gain\": 0}},\n"
    "  {\"id\": \"duck\", \"block\": \"ducker\", \"settings\": {\"amount\": 0, \"attack\": 5, \"release\": 120}}\n"
    "], \"wires\": [\n"
    "  {\"from\": \"in\", \"to\": \"drive\"}, {\"from\": \"in\", \"to\": \"mix.dry\"},\n"
    "  {\"from\": \"drive\", \"to\": \"mix.wet\"}, {\"from\": \"mix\", \"to\": \"gain\"},\n"
    "  {\"from\": \"gain\", \"to\": \"duck\"}, {\"from\": \"in.sidechain\", \"to\": \"duck.key\"},\n"
    "  {\"from\": \"duck\", \"to\": \"out\"}\n"
    "]}\n";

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
    gsdf::AudioBlock<float> io(ch, 2, m);
    float* kc[2] = {const_cast<float*>(st.key.data()) + pos, const_cast<float*>(st.key.data()) + pos};
    gsdf::AudioBlock<float> key(kc, 2, m);
    proc(io, withKey ? &key : nullptr, pos / (size_t) block);
  }
  l.insert(l.end(), r.begin(), r.end());
  return l;
}

gsdf::ProcessSpec specOf(double rate, int maxBlock, bool offline) {
  gsdf::ProcessSpec spec;
  spec.sampleRate = rate;
  spec.maximumBlockSize = (uint32_t) maxBlock;
  spec.numChannels = 2;
  spec.offline = offline;
  return spec;
}

}  // namespace

int main() {
  const std::vector<const gsdf::BlockType*> list = gsdf::blockList();
  const gsdf::ChainRead file = gsdf::readChain(kTestChain, list);
  if (!file.ok) std::printf("FAIL the test chain: %s\n", file.error.c_str());
  CHECK(file.ok);
  if (!file.ok) return 1;

  // The moved settings: mix 50, drive 10, gain -12, amount 60 (GSDF Test's rows: gain, mix, drive, duck).
  const float moved[4] = {-12.0f, 50.0f, 10.0f, 60.0f};
  int cases = 0;
  for (double rate : kRates) {
    const Stimulus st = stimulus(rate);
    for (int block : kBlocks)
      for (int over = 0; over < (block == 8192 ? 2 : 1); ++over) {
        // As the host promises, and once a host block over its promise of 37 (both sides slice it).
        const int maxBlock = over ? 37 : block;
        for (bool offline : {false, true})
          for (bool withKey : {true, false})
            for (int set = 0; set < 2; ++set) {
              const float* p = set == 0 ? kDefaults : moved;
              const gsdf::ProcessSpec spec = specOf(rate, maxBlock, offline);
              HandWired hand;
              hand.prepare(spec);
              std::string why;
              std::unique_ptr<gsdf::BlockChain> chain = gsdf::BlockChain::build(file.file, list, &why);
              CHECK(chain != nullptr);
              if (!chain) return 1;
              chain->prepare(spec);
              CHECK(chain->latencySamples() == kTestLatency && hand.latencySamples() == kTestLatency);
              const Targets t = targetsFrom(p);
              chain->setSetting("mix", 0, t.mix[0]);
              chain->setSetting("drive", 0, t.drive[0]);
              chain->setSetting("gain", 0, t.outDb[0]);
              chain->setSetting("duck", 0, t.duck[0]);
              const std::vector<float> a = render(st, block, withKey, [&](gsdf::AudioBlock<float>& io,
                                                                          const gsdf::AudioBlock<float>* k, size_t) {
                hand.run(io, k, p, offline);
              });
              const std::vector<float> b = render(st, block, withKey, [&](gsdf::AudioBlock<float>& io,
                                                                          const gsdf::AudioBlock<float>* k, size_t) {
                chain->process(io, k, offline);
              });
              ++cases;
              size_t first = a.size();
              for (size_t i = 0; i < a.size(); ++i)
                if (std::memcmp(&a[i], &b[i], sizeof(float)) != 0) { first = i; break; }
              if (first != a.size())
                std::printf("FAIL %g Hz, block %d (max %d), %s, %s, %s: sample %zu differs, hand %.9g chain %.9g\n",
                            rate, block, maxBlock, offline ? "offline" : "live", withKey ? "burst key" : "no key",
                            set ? "moved" : "defaults", first, a[first], b[first]), ++failures;
            }
      }
  }
  std::printf("  %d renders compared bit for bit\n", cases);

  // The key path is live: at the moved settings a burst key changes the output (the ducker at 60 %).
  {
    const double rate = 48000.0;
    const Stimulus st = stimulus(rate);
    auto run = [&](bool withKey) {
      std::unique_ptr<gsdf::BlockChain> chain = gsdf::BlockChain::build(file.file, list);
      chain->prepare(specOf(rate, 37, false));
      chain->setSetting("duck", 0, 60.0f);
      return render(st, 37, withKey, [&](gsdf::AudioBlock<float>& io, const gsdf::AudioBlock<float>* k, size_t) {
        chain->process(io, k, false);
      });
    };
    CHECK(run(true) != run(false));
  }

  // A setSetting on the gain between two blocks changes the next block's first sample and nothing before it.
  {
    const double rate = 48000.0;
    const int block = 37;
    const size_t at = 10;  // the block before which the gain moves: past the 28-sample latency, where there is signal
    const Stimulus st = stimulus(rate);
    auto run = [&](bool move) {
      std::unique_ptr<gsdf::BlockChain> chain = gsdf::BlockChain::build(file.file, list);
      chain->prepare(specOf(rate, block, false));
      return render(st, block, false, [&](gsdf::AudioBlock<float>& io, const gsdf::AudioBlock<float>* k, size_t i) {
        if (move && i == at) CHECK(chain->setSetting("gain", 0, -12.0f));
        chain->process(io, k, false);
      });
    };
    const std::vector<float> still = run(false), movedGain = run(true);
    const size_t edge = at * (size_t) block;
    bool before = true;
    for (size_t i = 0; i < edge; ++i) before = before && std::memcmp(&still[i], &movedGain[i], sizeof(float)) == 0;
    CHECK(before);
    if (still[edge] == movedGain[edge])
      std::printf("FAIL the gain moved before sample %zu did not change it (%.9g)\n", edge, still[edge]), ++failures;
    std::printf("  gain moved before sample %zu: %.9g -> %.9g\n", edge, still[edge], movedGain[edge]);
    // Read back: the slot holds the clamped value, and an unknown id or row is refused.
    std::unique_ptr<gsdf::BlockChain> chain = gsdf::BlockChain::build(file.file, list);
    CHECK(chain->setSetting("gain", 0, 40.0f));
    CHECK(chain->settings().blocks[2].settings[0] == 12.0f);
    CHECK(!chain->setSetting("nowhere", 0, 1.0f) && !chain->setSetting("gain", 1, 1.0f));
    CHECK(chain->settings().blocks[1].settings[0] == 2.0f);
    // The rest of the read-back is the file: every block, its bypass, every wire as chainText writes it.
    gsdf::ChainFile back = chain->settings();
    back.blocks[2].settings[0] = 0.0f;
    CHECK(gsdf::chainText(back, list) == gsdf::chainText(file.file, list));
  }

  // A file the chain cannot run is refused with the reason.
  {
    gsdf::ChainFile bad = file.file;
    bad.blocks[1].block = "reverb";
    std::string why;
    CHECK(gsdf::BlockChain::build(bad, list, &why) == nullptr && why.find("\"reverb\"") != std::string::npos);
  }

  if (failures) {
    std::printf("block_chain: %d FAILED\n", failures);
    return 1;
  }
  std::printf("block_chain: all passed\n");
  return 0;
}
