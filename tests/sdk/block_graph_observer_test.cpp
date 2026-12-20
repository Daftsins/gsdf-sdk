// BlockGraph::setObserver (<gsdf/block_graph.h>): the observer is told every running block's output at every slice,
// in signal order; slice lengths add up to the host block; a gain's reported output is the input times its gain,
// sample for sample; a bypassed block is reported as bypassed; a block with no path to out is not reported.
#include <gsdf/block_graph.h>

#include <cmath>
#include <cstdio>
#include <vector>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

namespace {

struct Call {
  int node;
  size_t samples;
  bool bypassed;
  std::vector<float> ch0;
};

struct Recorder : gsdf::BlockGraphObserver {
  std::vector<Call> calls;
  void blockOutput(int node, const gsdf::AudioBlock<float>& out, bool bypassed) override {
    Call c{node, out.getNumSamples(), bypassed, {}};
    const float* p = out.getChannelPointer(0);
    c.ch0.assign(p, p + out.getNumSamples());
    calls.push_back(std::move(c));
  }
};

constexpr int kMaxBlock = 16, kHostBlock = 37;  // 37 is no multiple of 16: slices cross the host block's edges

// Two gain blocks and a saturator in a row, plus a gain that never reaches out.
struct Rig {
  gsdf::BlockGraph g;
  int ig = -1, it = -1, idead = -1;
  // +6.0206 dB: 20 log10(2), a gain of exactly 2.
  Rig() {
    const float six = (float) (20.0 * std::log10(2.0));
    ig = g.add<gsdf::blocks::Gain>("g", &six);
    it = g.add<gsdf::blocks::TanhSaturator>("t", nullptr);
    idead = g.add<gsdf::blocks::Gain>("dead", nullptr);
    CHECK(g.connect("in", "g").empty());
    CHECK(g.connect("g", "t").empty());
    CHECK(g.connect("t", "out").empty());
    CHECK(g.connect("in", "dead").empty());
    gsdf::ProcessSpec spec;
    spec.sampleRate = 48000.0;
    spec.maximumBlockSize = kMaxBlock;
    spec.numChannels = 2;
    g.prepare(spec);
  }
};

}  // namespace

int main() {
  {
    Rig r;
    Recorder rec;
    r.g.setObserver(&rec);
    std::vector<float> l(kHostBlock), rr(kHostBlock);
    for (int i = 0; i < kHostBlock; ++i) l[(size_t) i] = rr[(size_t) i] = 0.01f * (float) (i + 1);
    const std::vector<float> in = l;
    float* ptrs[2] = {l.data(), rr.data()};
    gsdf::AudioBlock<float> io(ptrs, 2, kHostBlock);
    r.g.process(io, nullptr, false);

    // 37 samples in slices of at most 16: 16, 16, 5; each slice tells g then t, and not "dead".
    CHECK(rec.calls.size() == 6);
    size_t gSamples = 0, tSamples = 0;
    bool order = true, noDead = true, noBypass = true, gEqual2x = true;
    float worst = 0.0f;
    for (size_t i = 0; i < rec.calls.size(); ++i) {
      const Call& c = rec.calls[i];
      if (c.node == r.idead) noDead = false;
      if (c.bypassed) noBypass = false;
      if (c.node != (i % 2 == 0 ? r.ig : r.it)) order = false;
      if (c.node == r.ig) {
        for (size_t k = 0; k < c.ch0.size(); ++k) {
          const float want = 2.0f * in[gSamples + k];
          worst = std::max(worst, std::fabs(c.ch0[k] - want));
          if (std::fabs(c.ch0[k] - want) > 1e-6f) gEqual2x = false;
        }
        gSamples += c.samples;
      } else if (c.node == r.it) {
        tSamples += c.samples;
      }
    }
    CHECK(order);
    CHECK(noDead);
    CHECK(noBypass);
    CHECK(gSamples == (size_t) kHostBlock);
    CHECK(tSamples == (size_t) kHostBlock);
    if (!gEqual2x) std::printf("g output off 2x by %g\n", (double) worst);
    CHECK(gEqual2x);
  }
  {
    // t bypassed: reported, flagged, its output the delayed input (no latency here, so the input as g left it).
    Rig r;
    Recorder rec;
    r.g.setObserver(&rec);
    r.g.setBypass(r.it, true);
    std::vector<float> l(kHostBlock, 0.25f), rr(kHostBlock, 0.25f);
    float* ptrs[2] = {l.data(), rr.data()};
    gsdf::AudioBlock<float> io(ptrs, 2, kHostBlock);
    r.g.process(io, nullptr, false);
    int bypassedCalls = 0, tCalls = 0;
    for (const Call& c : rec.calls)
      if (c.node == r.it) {
        ++tCalls;
        if (c.bypassed) ++bypassedCalls;
      }
    CHECK(tCalls == 3);
    CHECK(bypassedCalls == 3);
  }
  {
    // No observer: nothing is called and nothing breaks; a removed observer is not called again.
    Rig r;
    Recorder rec;
    r.g.setObserver(&rec);
    r.g.setObserver(nullptr);
    std::vector<float> l(kHostBlock, 0.1f), rr(kHostBlock, 0.1f);
    float* ptrs[2] = {l.data(), rr.data()};
    gsdf::AudioBlock<float> io(ptrs, 2, kHostBlock);
    r.g.process(io, nullptr, false);
    CHECK(rec.calls.empty());
  }
  if (failures) return 1;
  std::printf("block_graph_observer: ok\n");
  return 0;
}
