// REQ-23: the plugin's two-block process(io, key, params) is a real path, not a stub (plan 03-03).
//   plugin_two_block_test thresholds.json
// The SDK's wrappers call the context form process(ctx, params) whenever it exists, so a host never
// reaches the two-block form; it is there so every format grows the Sidechain port. This test calls
// both on the plugin's own glue (the plugin source is included, as license_plugin_test.cpp does) and
// requires the same bits, live and offline, with a loud key (so a form that ignored its key differs).
#include "../../test/plugin.cpp"

#include "../thresholds_read.h"
#include "../helpers/duck_burst.h"

#include <algorithm>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace {
int gFails = 0;
void check(bool ok, const std::string& what) {
  if (ok) return;
  if (++gFails <= 30) std::printf("FAIL %s\n", what.c_str());
}
using Vec = std::vector<float>;

// The two forms of the glue over the same signal. `viaKey`: after the first block (which carries
// the offline flag through the context form) every block goes through the two-block form.
Vec render(double rate, size_t block, bool offline, bool viaKey, const Vec& x, const Vec& key, const float* p) {
  auto dsp = std::make_unique<GsdfDsp>();
  gsdf::ProcessSpec spec;
  spec.sampleRate = rate;
  spec.maximumBlockSize = (uint32_t) block;
  spec.numChannels = 2;
  spec.offline = offline;
  dsp->prepare(spec);
  Vec l = x, r = x;
  for (size_t pos = 0, n; pos < x.size(); pos += n) {
    n = std::min(block, x.size() - pos);
    float* ch[2] = {l.data() + pos, r.data() + pos};
    const float* kc[2] = {key.data() + pos, key.data() + pos};
    gsdf::AudioBlock<float> main(ch, 2, n);
    gsdf::AudioBlock<float> kb(const_cast<float* const*>(kc), 2, n);
    if (viaKey && pos > 0) {
      dsp->process(main, kb, p);
    } else {
      gsdf::MidiBuffer midi, midiOut;
      gsdf::ProcessContext ctx{main, nullptr, 0, kb, midi, midiOut};
      ctx.offline = offline;
      dsp->process(ctx, p);
    }
  }
  l.insert(l.end(), r.begin(), r.end());
  return l;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) { std::fprintf(stderr, "usage: plugin_two_block_test thresholds.json\n"); return 2; }
  const gsdf::JsonValue th = gsdftest::loadThresholds(argv[1]);
  const float p[4] = {0.0f, 0.0f, 2.0f, 100.0f};  // gain, mix, drive, duck 100 %
  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double bd : gsdftest::thresholdList(th, "block_sizes"))
      for (double lv : gsdftest::thresholdList(th, "levels_dbfs")) {
        const size_t block = (size_t) bd, n = (size_t) (0.4 * rate);
        const Vec x = gsdftest::tone(n, gsdftest::threshold(th, "tone_hz"), rate, gsdftest::dbToLin(lv));
        const Vec key = gsdftest::burstKey(n, rate, gsdftest::threshold(th, "tone_hz"), 1);
        const Vec zeros(n, 0.0f);
        const std::string t = std::to_string((int) rate) + "/" + std::to_string((int) bd) + "/" + std::to_string((int) lv);
        for (bool offline : {false, true}) {
          const Vec a = render(rate, block, offline, false, x, key, p);
          const Vec b = render(rate, block, offline, true, x, key, p);
          check(a == b, t + (offline ? " offline" : " live") + ": the two-block form differs from the context form");
          check(a != render(rate, block, offline, false, x, zeros, p), t + ": a loud key must change the sound (the check can fail)");
        }
      }
  std::printf("two_block %s (%d failures)\n", gFails ? "FAILED" : "PASSED", gFails);
  return gFails ? 1 : 0;
}
