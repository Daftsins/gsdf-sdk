// LiveChain (<gsdf/block_chain.h>): with no chain the input passes untouched, bit for bit; a chain installed before
// prepare renders bit for bit as BlockChain alone; a chain swapped in while playing stays inside the step bound the
// crossover's own algebra gives, and a hard cut at the same sample breaks it; the latency follows the new chain; every
// chain let go is freed. The audio-thread allocation guard run is plan 02-03's.
#include <gsdf/block_chain.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

namespace {

// The grid, tests/plugins/tests/thresholds.json: rates_hz, block_sizes, tone_hz, levels_dbfs (-18, EBU R68 line-up),
// float_rel_eps (float32 epsilon x ~10 operations per sample, rounded outward).
constexpr double kRates[] = {44100.0, 48000.0, 96000.0};
constexpr int kBlocks[] = {1, 37, 8192};
constexpr double kToneHz = 997.0, kLevelDb = -18.0, kFloatRelEps = 1e-5;
// The key: bursts of tone_hz at 0 dBFS, 50 ms on every 500 ms from 100 ms (tests/plugins/tests/helpers/duck_burst.h).
constexpr double kBurstOnS = 0.05, kBurstPeriodS = 0.5, kBurstFirstS = 0.1;
// Long enough for two bursts and their 120 ms release.
constexpr double kSeconds = 0.8;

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
// The same with the gain moved to the front, at -12 dB, and the mix all wet: in -> gain, then the split, the mix
// and the ducker. All wet, its output is the oversampler's, whose linear-phase response reaches as far past its
// 28-sample latency as before it: a chain swapped in to it is only whole once warmed for twice that.
const char* kGainFirst =
    "{\"format\": 2, \"blocks\": [\n"
    "  {\"id\": \"gain\", \"block\": \"gain\", \"settings\": {\"gain\": -12}},\n"
    "  {\"id\": \"mix\", \"block\": \"dry_wet\", \"settings\": {\"mix\": 100}},\n"
    "  {\"id\": \"drive\", \"block\": \"tanh_saturator\", \"settings\": {\"drive\": 2}},\n"
    "  {\"id\": \"duck\", \"block\": \"ducker\", \"settings\": {\"amount\": 0, \"attack\": 5, \"release\": 120}}\n"
    "], \"wires\": [\n"
    "  {\"from\": \"in\", \"to\": \"gain\"}, {\"from\": \"gain\", \"to\": \"drive\"},\n"
    "  {\"from\": \"gain\", \"to\": \"mix.dry\"}, {\"from\": \"drive\", \"to\": \"mix.wet\"},\n"
    "  {\"from\": \"mix\", \"to\": \"duck\"}, {\"from\": \"in.sidechain\", \"to\": \"duck.key\"},\n"
    "  {\"from\": \"duck\", \"to\": \"out\"}\n"
    "]}\n";
// A graph with no latency.
const char* kGainOnly =
    "{\"format\": 2, \"blocks\": [{\"id\": \"g\", \"block\": \"gain\", \"settings\": {\"gain\": -6}}],"
    " \"wires\": [{\"from\": \"in\", \"to\": \"g\"}, {\"from\": \"g\", \"to\": \"out\"}]}";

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
    // The right channel inverted and 6 dB down, so a swapped channel shows; a sine, so neither channel starts on a
    // step that would hide the one the swap is judged by.
    s.r[i] = (float) (-0.5 * amp * std::sin(twoPi * kToneHz * (double) i / rate));
  }
  const size_t on = (size_t) std::llround(kBurstOnS * rate);
  for (int b = 0;; ++b) {
    const size_t at = (size_t) std::llround((kBurstFirstS + b * kBurstPeriodS) * rate);
    if (at >= n) break;
    for (size_t i = 0; i < on && at + i < n; ++i) s.key[at + i] = (float) std::sin(twoPi * kToneHz * (double) i / rate);
  }
  return s;
}

// Renders `st` through `proc(io, key, blockIndex)` in host blocks of `block`; returns the left channel then the right.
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

bool sameBits(const std::vector<float>& a, const std::vector<float>& b) {
  return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
}

// One channel's largest sample-to-sample step and peak over [0, n).
double largestStep(const float* x, size_t n) {
  double m = 0.0;
  for (size_t i = 1; i < n; ++i) m = std::max(m, std::fabs((double) x[i] - (double) x[i - 1]));
  return m;
}
double peak(const float* x, size_t n) {
  double m = 0.0;
  for (size_t i = 0; i < n; ++i) m = std::max(m, std::fabs((double) x[i]));
  return m;
}
double mean(const float* x, size_t n) {
  double s = 0.0;
  for (size_t i = 0; i < n; ++i) s += x[i];
  return s / (double) n;
}

}  // namespace

int main() {
  const std::vector<const gsdf::BlockType*> list = gsdf::blockList();
  const gsdf::ChainRead fileA = gsdf::readChain(kTestChain, list), fileB = gsdf::readChain(kGainFirst, list),
                        fileC = gsdf::readChain(kGainOnly, list);
  CHECK(fileA.ok && fileB.ok && fileC.ok);
  if (!fileA.ok || !fileB.ok || !fileC.ok) return 1;

  // No chain: the input untouched, bit for bit.
  for (double rate : kRates)
    for (int block : kBlocks) {
      const Stimulus st = stimulus(rate);
      gsdf::LiveChain live;
      live.prepare(specOf(rate, block, false));
      CHECK(live.latencySamples() == 0);
      const std::vector<float> out = render(st, block, true, [&](gsdf::AudioBlock<float>& io,
                                                                 const gsdf::AudioBlock<float>* k, size_t) {
        live.process(io, k, false);
      });
      std::vector<float> in(st.l);
      in.insert(in.end(), st.r.begin(), st.r.end());
      if (!sameBits(out, in)) std::printf("FAIL no chain at %g Hz, block %d: the input changed\n", rate, block), ++failures;
    }

  // Installed before prepare: bit for bit BlockChain alone, at moved settings with the key.
  int exact = 0;
  for (double rate : kRates)
    for (int block : kBlocks)
      for (bool offline : {false, true}) {
        const Stimulus st = stimulus(rate);
        const gsdf::ProcessSpec spec = specOf(rate, block, offline);
        auto moveSettings = [](gsdf::BlockChain& c) {
          c.setSetting("mix", 0, 50.0f);
          c.setSetting("drive", 0, 10.0f);
          c.setSetting("gain", 0, -12.0f);
          c.setSetting("duck", 0, 60.0f);
        };
        std::unique_ptr<gsdf::BlockChain> alone = gsdf::BlockChain::build(fileA.file, list);
        alone->prepare(spec);
        moveSettings(*alone);
        gsdf::LiveChain live;
        live.install(gsdf::BlockChain::build(fileA.file, list));
        CHECK(live.latest() != nullptr);
        moveSettings(*live.latest());
        live.prepare(spec);
        CHECK(live.latencySamples() == alone->latencySamples());
        const std::vector<float> a = render(st, block, true, [&](gsdf::AudioBlock<float>& io,
                                                                 const gsdf::AudioBlock<float>* k, size_t) {
          alone->process(io, k, offline);
        });
        const std::vector<float> b = render(st, block, true, [&](gsdf::AudioBlock<float>& io,
                                                                 const gsdf::AudioBlock<float>* k, size_t) {
          live.process(io, k, offline);
        });
        if (!sameBits(a, b))
          std::printf("FAIL installed before prepare at %g Hz, block %d, %s: not BlockChain's render\n", rate, block,
                      offline ? "offline" : "live"), ++failures;
        else ++exact;
      }
  std::printf("  installed before prepare: %d of 18 renders bit for bit BlockChain's\n", exact);

  // Installed while playing: GSDF Test's chain -> the same with the gain moved to the front, at -12 dB; and from no
  // chain (the dry input) to GSDF Test's. y = (1-g) a + g b, so each step is a weighted step of a or b plus (b - a)/N,
  // and |b - a| is at most the two peaks: the largest step is at most max(step of a, step of b) + (peak a + peak b)/N.
  // The crossover changes y from the hard cut at its start only over its N samples, each by at most |b - a|, so the
  // means of the two differ by at most (peak a + peak b) N / length: the crossover adds no DC.
  for (double rate : kRates) {
    const int block = 37;
    const Stimulus st = stimulus(rate);
    const size_t len = st.l.size();
    const gsdf::ProcessSpec spec = specOf(rate, block, false);
    const long n = std::max(1L, std::lround(rate * 0.010));  // 10 ms, gsdf::GainT's ramp (shaping.h)
    for (int fromDry = 0; fromDry < 2; ++fromDry) {
      const gsdf::ChainFile& to = fromDry ? fileA.file : fileB.file;
      // Steady a (the old chain, or the dry input) and steady b, each alone from the start.
      std::vector<float> a;
      if (fromDry) {
        a = st.l;
        a.insert(a.end(), st.r.begin(), st.r.end());
      } else {
        std::unique_ptr<gsdf::BlockChain> c = gsdf::BlockChain::build(fileA.file, list);
        c->prepare(spec);
        a = render(st, block, false, [&](gsdf::AudioBlock<float>& io, const gsdf::AudioBlock<float>* k, size_t) {
          c->process(io, k, false);
        });
      }
      std::unique_ptr<gsdf::BlockChain> cb = gsdf::BlockChain::build(to, list);
      cb->prepare(spec);
      const int warm = 2 * cb->latencySamples();  // LiveChain warms a new chain for twice its latency
      const std::vector<float> b = render(st, block, false, [&](gsdf::AudioBlock<float>& io,
                                                                const gsdf::AudioBlock<float>* k, size_t) {
        cb->process(io, k, false);
      });
      // The host block before which the swap is installed: the one whose crossover starts where a is largest, from
      // 0.2 s on (past the start), so the hard cut there is the hardest test of the bound.
      size_t at = 0;
      double best = -1.0;
      for (size_t j = (size_t) (0.2 * rate) / block; (j + 1) * (size_t) block + (size_t) warm + (size_t) n < len / 2 &&
                                                     j < (size_t) (0.4 * rate) / block; ++j) {
        const double v = std::fabs(a[j * (size_t) block + (size_t) warm]);
        if (v > best) { best = v; at = j; }
      }
      const size_t cut = at * (size_t) block + (size_t) warm;  // where the crossover starts
      gsdf::LiveChain live;
      if (!fromDry) live.install(gsdf::BlockChain::build(fileA.file, list));
      live.prepare(spec);
      int latencyBefore = -1, latencyAfter = -1;
      const std::vector<float> y = render(st, block, false, [&](gsdf::AudioBlock<float>& io,
                                                                const gsdf::AudioBlock<float>* k, size_t j) {
        if (j == at) {
          latencyBefore = live.latencySamples();
          live.install(gsdf::BlockChain::build(to, list));
        }
        live.process(io, k, false);
        if (j == at) latencyAfter = live.latencySamples();
        live.collect();
      });
      CHECK(latencyBefore == (fromDry ? 0 : 28) && latencyAfter == cb->latencySamples());
      for (int ch = 0; ch < 2; ++ch) {
        const float* ya = a.data() + ch * len;
        const float* yb = b.data() + ch * len;
        const float* yy = y.data() + ch * len;
        std::vector<float> hard(ya, ya + cut);
        hard.insert(hard.end(), yb + cut, yb + len);
        bool finite = true;
        for (size_t i = 0; i < len; ++i) finite = finite && std::isfinite(yy[i]);
        CHECK(finite);
        const double pa = peak(ya, len), pb = peak(yb, len);
        const double bound = (std::max(largestStep(ya, len), largestStep(yb, len)) + (pa + pb) / (double) n) *
                             (1.0 + kFloatRelEps);
        const double step = largestStep(yy, len), hardStep = largestStep(hard.data(), len);
        const double dc = std::fabs(mean(yy, len) - mean(hard.data(), len));
        const double dcBound = (pa + pb) * (double) n / (double) len * (1.0 + kFloatRelEps);
        std::printf("  %g Hz %s, ch %d: largest step %.6g, bound %.6g (margin %.6g); hard cut %.6g; DC %.3g of %.3g\n",
                    rate, fromDry ? "dry -> test" : "test -> gain first", ch, step, bound, bound - step, hardStep, dc,
                    dcBound);
        if (!(step <= bound)) std::printf("FAIL the swap stepped %.9g, over the bound %.9g\n", step, bound), ++failures;
        if (!(hardStep > bound))
          std::printf("FAIL the hard cut stepped %.9g, inside the bound %.9g: the bound proves nothing\n", hardStep,
                      bound), ++failures;
        if (!(dc <= dcBound)) std::printf("FAIL the swap added DC %.9g, over %.9g\n", dc, dcBound), ++failures;
        // Warmed: within the crossover every sample lies between a and b (a weighted mean of the two, to float
        // rounding), which a new chain heard cold, its delay lines still zeros, does not.
        size_t outside = 0;
        for (size_t i = cut; i < cut + (size_t) n; ++i) {
          const double lo = std::min(ya[i], yb[i]), hi = std::max(ya[i], yb[i]);
          const double tol = (std::fabs((double) ya[i]) + std::fabs((double) yb[i])) * kFloatRelEps;
          if (yy[i] < lo - tol || yy[i] > hi + tol) ++outside;
        }
        if (outside) std::printf("FAIL %zu crossover samples outside the two chains' outputs\n", outside), ++failures;
        // And it is the crossover's own law, y = (1-g) a + g b with g = (k+1)/N, over exactly N = 10 ms.
        size_t offLaw = 0;
        for (size_t k = 0; k < (size_t) n; ++k) {
          const size_t i = cut + k;
          const double g = (double) (k + 1) / (double) n;
          const double want = (1.0 - g) * ya[i] + g * yb[i];
          const double tol = (std::fabs((double) ya[i]) + std::fabs((double) yb[i])) * kFloatRelEps;
          if (std::fabs(yy[i] - want) > tol) ++offLaw;
        }
        if (offLaw) std::printf("FAIL %zu crossover samples off the 10 ms linear law\n", offLaw), ++failures;
        // Before the crossover the old one plays alone, bit for bit; after it, the new one alone.
        CHECK(std::memcmp(yy, ya, cut * sizeof(float)) == 0);
        CHECK(std::memcmp(yy + cut + n, yb + cut + n, (len - cut - (size_t) n) * sizeof(float)) == 0);
      }
    }
  }

  // The latency follows the new chain: 28 with GSDF Test's, 0 once a chain with none is taken.
  {
    gsdf::LiveChain live;
    live.install(gsdf::BlockChain::build(fileA.file, list));
    live.prepare(specOf(48000.0, 37, false));
    CHECK(live.latencySamples() == 28);
    const Stimulus st = stimulus(48000.0);
    render(st, 37, false, [&](gsdf::AudioBlock<float>& io, const gsdf::AudioBlock<float>* k, size_t j) {
      if (j == 10) live.install(gsdf::BlockChain::build(fileC.file, list));
      live.process(io, k, false);
      if (j == 10) CHECK(live.latencySamples() == 0);
    });
  }

  // Every chain let go is freed: count them.
  {
    gsdf::LiveChain live;
    const Stimulus st = stimulus(48000.0);
    live.install(gsdf::BlockChain::build(fileA.file, list));  // 1, replaced before prepare: freed
    live.install(gsdf::BlockChain::build(fileB.file, list));  // 2, adopted at prepare
    CHECK(live.freedCount() == 1);
    live.prepare(specOf(48000.0, 37, false));
    gsdf::BlockChain* fourth = nullptr;
    gsdf::BlockChain* fifth = nullptr;
    int collected = 0;
    render(st, 37, false, [&](gsdf::AudioBlock<float>& io, const gsdf::AudioBlock<float>* k, size_t j) {
      if (j == 5) {
        live.install(gsdf::BlockChain::build(fileC.file, list));  // 3, never taken: freed when 4 replaces it
        live.install(gsdf::BlockChain::build(fileA.file, list));  // 4, taken: 2 retired
        fourth = live.latest();
      }
      if (j == 6) {
        live.install(gsdf::BlockChain::build(fileB.file, list));  // 5, waits while 4 crosses over, then 4 retired
        fifth = live.latest();
      }
      live.process(io, k, false);
      collected += live.collect();
    });
    CHECK(fourth != nullptr && fifth != nullptr && live.latest() == fifth);
    std::printf("  chains: 5 installed, %d freed (%d collected from the audio thread), 1 playing\n", live.freedCount(),
                collected);
    CHECK(collected == 2);
    CHECK(live.freedCount() == 4);
  }

  // setSetting by block id: "gain" is the third block of fileA and the first of fileB, so during the crossover the same
  // id is node 2 in the chain going out and node 0 in the one coming in; the id form writes the right block in both.
  {
    const double rate = 48000.0;
    const int block = 37;
    const Stimulus st = stimulus(rate);
    gsdf::LiveChain live;
    live.install(gsdf::BlockChain::build(fileA.file, list));
    live.prepare(specOf(rate, block, false));
    const std::string gainId = "gain", missing = "nothing";
    bool checked = false, wrote = false, wroteMissing = true, wroteRow = true;
    render(st, block, true, [&](gsdf::AudioBlock<float>& io, const gsdf::AudioBlock<float>* k, size_t j) {
      if (j == 3) live.install(gsdf::BlockChain::build(fileB.file, list));
      if (j == 4) {  // the new chain was taken by the last block: warming for twice its latency, then 10 ms
        const gsdf::BlockChain* outgoing = live.playing();
        const gsdf::BlockChain* incoming = live.latest();  // read before the chains can be retired
        wrote = live.setSetting(gainId, 0, -3.0f);
        wroteMissing = live.setSetting(missing, 0, -3.0f);
        wroteRow = live.setSetting(gainId, 99, -3.0f);
        if (outgoing && incoming && outgoing != incoming) {
          const gsdf::BlockGraph &a = outgoing->graph(), &b = incoming->graph();
          checked = true;
          CHECK(a.find("gain") == 2 && b.find("gain") == 0);  // the premise: the block moved
          CHECK(a.setting(a.find("gain"), 0) == -3.0f);
          CHECK(b.setting(b.find("gain"), 0) == -3.0f);
          CHECK(a.setting(0, 0) == 0.0f);  // fileA's mix and fileB's drive, the blocks at the other's index: untouched
          CHECK(b.setting(2, 0) == 2.0f);
        }
      }
      live.process(io, k, false);
      live.collect();
    });
    CHECK(checked);
    CHECK(wrote && !wroteMissing && !wroteRow);
  }

  if (failures) {
    std::printf("live_chain: %d FAILED\n", failures);
    return 1;
  }
  std::printf("live_chain: all passed\n");
  return 0;
}
