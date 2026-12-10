// GSDF Bench under the audio-thread guard (plan 02-03). An audio thread plays moved.gsdf through the real CLAP
// wrapper continuously, the guard armed only around the [audio-thread] call, while the main thread makes 50 edits
// (open, insert after, connect, disconnect, bypass, add, set, remove) and collects what the audio thread let go. Every rate x block of the grid. The guard
// counts every allocation, free, lock and file call on the audio thread: all must be 0.
//
//   bench_rt <thresholds.json> <fixtures dir>           expect RTGUARD PASSED
//   bench_rt <thresholds.json> <fixtures dir> planted   one openFile ON the audio thread, armed: must report
//                                                       malloc=[1-9]
//   bench_rt <thresholds.json> <fixtures dir> extras    the same run with a scratch extra registered
//                                                       (sdk/tests/bench_extras_test_extra.cpp): on every block it
//                                                       writes a setting by id, reads a tap on "in" and one on the
//                                                       first block, and replaces the output; over the grid's rates
//                                                       and block sizes plus 1, 37 and 512 (REQ-08's host buffer)
//   bench_rt <thresholds.json> <fixtures dir> extras_planted  the same extra building a std::string in afterGraph on
//                                                       every block: must report malloc=[1-9]
//   bench_rt <thresholds.json> <fixtures dir> pictures  the same run with a scratch theme whose blocks have pictures
//                                                       (pictureH > 0) and NO extra: the peak table is built and
//                                                       filled on the audio thread; rates and block sizes as extras
//   bench_rt <thresholds.json> <fixtures dir> pictures_planted  the same with a std::vector push in the graph's report
//                                                       of each block's output (the audio side of the peak path):
//                                                       must report malloc=[1-9]
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "../../../../tools/bench/plugin.cpp"

#define GSDF_SCRATCH_EXTRAS_MANUAL  // registered below, in the modes that ask for it
#include "../../../bench_extras_test_extra.cpp"

#include <algorithm>
#include <gsdf/bench_theme.h>
#include <gsdf/testing/clap_test_host.h>
#include <gsdf/testing/rtguard.h>
#include "tests/thresholds_read.h"

namespace {
using gsdf::testing::ClapTestHost;

gsdf_rt_counts snapshot() {
  gsdf_rt_counts c;
  gsdf_rtguard_counts(&c);
  return c;
}

// A theme with a picture under each block and nothing else (it draws nothing here).
struct PictureTheme final : gsdf::BenchTheme {
  gsdf::BenchMetrics metrics() override {
    gsdf::BenchMetrics m;
    m.pictureH = 24.0f;
    return m;
  }
};

// The break: a graph observer that grows a std::vector in its report of every block's output, on the audio thread.
struct PlantedObserver final : gsdf::BlockGraphObserver {
  void blockOutput(int, const gsdf::AudioBlock<float>&, bool) override {
    sink.push_back(1.0f);  // a heap allocation as the vector grows
    asm volatile("" : : "r"(sink.data()) : "memory");
  }
  std::vector<float> sink;
};

GsdfDsp& dspOf(ClapTestHost& h) { return gsdf::clapwrap::self(h.plugin())->dsp; }

// The window's side of BenchHost, for the scratch extra to bind to a Bench that has no window here.
struct DspHost final : gsdf::BenchHost {
  explicit DspHost(GsdfDsp& d) : dsp(d) {}
  void markChanged() override { dsp.markChanged(); }
  void showPage(int) override {}
  gsdf::BenchView view() const override { return {}; }
  const gsdf::ChainFile& chain() const override { return dsp.model(); }
  int addTap(const std::string& from) override { return dsp.addTap(from); }
  void removeTap(int id) override { dsp.removeTap(id); }
  float blockPeak(const std::string& id) override { return dsp.blockPeak(id); }
  GsdfDsp& dsp;
};

// Edit `i` of the 50, in turns of ten on moved.gsdf's or test_chain.gsdf's graph (the same ids: tanh_saturator,
// parallel, gain, ducker): an open, an insert after, a disconnect, a connect, a bypass, an add, a wire from it, a
// setting, a remove, the bypass taken off. Every one changes the graph (or the file), so each crosses over or reaches
// the playing graph's slots.
bool editNumber(GsdfDsp& d, int i, const std::string& moved, const std::string& testChain) {
  switch (i % 10) {
    case 0: return d.openFile((i / 10) % 2 ? testChain : moved).empty();
    case 1: return d.insertAfter("gain", "tanh_saturator") == "gain_2";
    case 2: return d.disconnect("parallel", "gain");
    case 3: return d.connect("parallel", "ducker").empty();
    case 4: return d.setBypass("tanh_saturator", true);
    case 5: return d.addBlock("gain") == "gain_3";
    case 6: return d.connect("gain_3", "out").empty();
    case 7: return d.setSetting("gain", 0, bench::findBlock(d.model(), "gain")->settings[0] * 0.5f);
    case 8: return d.removeBlock("gain_2");
    default: return d.setBypass("tanh_saturator", false);
  }
}
}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc < 3) {
    std::fprintf(stderr, "usage: bench_rt <thresholds.json> <fixtures dir> [planted]\n");
    return 2;
  }
  const gsdf::JsonValue th = gsdftest::loadThresholds(argv[1]);
  const std::string moved = (std::filesystem::path(argv[2]) / "moved.gsdf").string();
  const std::string testChain = (std::filesystem::path(argv[2]) / "test_chain.gsdf").string();
  const std::string mode = argc > 3 ? argv[3] : "";
  const bool extrasMode = mode == "extras" || mode == "extras_planted";
  const bool planted = mode == "planted" || mode == "extras_planted";  // the break: no edits, just the audio running
  const bool picturesMode = mode == "pictures" || mode == "pictures_planted";
  PictureTheme theme;
  PlantedObserver planter;
  if (picturesMode && !gsdf::registerBenchTheme(theme)) {  // before any Bench is made: it is read when one is
    std::printf("FAIL the theme did not register\n");
    return 1;
  }
  scratch::ScratchBenchExtras extra;
  if (extrasMode) {
    extra.planAllocation(mode == "extras_planted");
    if (!gsdf::registerBenchExtras(extra)) {  // before any Bench is made: it is read when one is
      std::printf("FAIL the extras did not register\n");
      return 1;
    }
  }

  const int kEdits = 50;        // as many hand-overs as preset_rt and sampler_file_rt
  const uint64_t kPace = 30;    // audio blocks between two edits, preset_rt's pace
  const double level = gsdftest::thresholdList(th, "levels_dbfs")[1];  // -18 dBFS, the line-up level
  const double toneHz = gsdftest::threshold(th, "tone_hz");
  int runs = 0, edits = 0;
  double peakSum = 0.0;  // the pictures mode: every peak the tick read
  bool ok = true;
  const gsdf_rt_counts start = snapshot();

  // The grid's block sizes; the extras run adds 1, 37 and 512 (512: REQ-08's named host buffer) to them.
  std::vector<double> blockSizes = gsdftest::thresholdList(th, "block_sizes");
  if (extrasMode || picturesMode)
    for (double b : {1.0, 37.0, 512.0})
      if (std::find(blockSizes.begin(), blockSizes.end(), b) == blockSizes.end()) blockSizes.push_back(b);
  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double blockD : blockSizes) {
      const uint32_t block = (uint32_t) blockD;
      ClapTestHost h;
      const bool opened = h.open() && dspOf(h).openFile(moved).empty();
      DspHost host(dspOf(h));
      if (mode == "pictures_planted") dspOf(h).live().setObserver(&planter);  // replaces the Bench's own report
      if (opened && extrasMode) extra.bind(host);  // taps on "in" and moved.gsdf's first block, before activate
      if (!opened || !h.activate(rate, 1, block) || !h.startProcessing()) {
        std::printf("FAIL cannot open the Bench with moved.gsdf\n");
        return 1;
      }
      GsdfDsp& d = dspOf(h);
      std::atomic<bool> stop{false};
      std::atomic<uint64_t> blocks{0};
      std::thread audio([&] {
        std::vector<float> l(block), r(block), ol(block), orr(block), k(block);
        float* in[2] = {l.data(), r.data()};
        float* out[2] = {ol.data(), orr.data()};
        const float* key[2] = {k.data(), k.data()};
        for (uint32_t i = 0; i < block; ++i)
          l[i] = r[i] = k[i] = (float) (std::pow(10.0, level / 20.0) * std::sin(2.0 * M_PI * toneHz * (double) i / rate));
        uint64_t n = 0;
        while (!stop.load()) {
          gsdf_rtguard_arm();
          h.process(in, out, 2, block, nullptr, 0, key, 2);
          // The planted break: a file opened on the audio thread (it reads the file and builds a chain).
          if (planted && n == 5) d.openFile(testChain);
          gsdf_rtguard_disarm();
          blocks.store(++n);
          std::this_thread::sleep_for(std::chrono::milliseconds(1));  // near the main thread's pace (preset_rt)
        }
      });

      const auto t0 = std::chrono::steady_clock::now();
      auto timedOut = [&] { return std::chrono::steady_clock::now() - t0 > std::chrono::seconds(120); };
      if (planted) {
        while (blocks.load() < kPace && !timedOut()) std::this_thread::yield();
      } else {
        for (int i = 0; i < kEdits && !timedOut(); ++i) {
          if (!editNumber(d, i, moved, testChain)) {
            std::printf("FAIL edit %d refused (%s)\n", i, d.refusal().c_str());
            ok = false;
            break;
          }
          ++edits;
          const uint64_t base = blocks.load();
          while (blocks.load() < base + kPace && !timedOut()) {
            d.collect();
            if (picturesMode) {  // the editor's tick: the one reader of the peaks
              d.gatherPeaks();
              for (const gsdf::ChainBlock& b : d.model().blocks) peakSum += d.blockPeak(b.id);
            }
            std::this_thread::yield();
          }
        }
      }
      stop.store(true);
      audio.join();
      if (mode == "pictures_planted") d.live().setObserver(nullptr);
      d.collect();
      h.stopProcessing();
      h.close();
      ++runs;
    }

  const gsdf_rt_counts end = snapshot();
  const long mal = end.malloc_calls - start.malloc_calls, fr = end.free_calls - start.free_calls,
             lk = end.lock_calls - start.lock_calls, fl = end.file_calls - start.file_calls;
  std::printf("RTGUARD malloc=%ld free=%ld lock=%ld file=%ld  (%d rate x block runs, %d edits)\n", mal, fr, lk, fl, runs,
              edits);
  if (mal || fr || lk || fl) {
    std::printf("RTGUARD VIOLATION: malloc=%ld free=%ld lock=%ld file=%ld\n", mal, fr, lk, fl);
    return 1;
  }
  if (extrasMode) {
    // The audio calls really ran, with taps playing and settings written: a run that did none proves nothing.
    std::printf("extras: %lu blocks, %lu tap reads, %lu setting writes\n", extra.blocks(), extra.tapReads(),
                extra.settingWrites());
    if (extra.blocks() == 0 || extra.tapReads() == 0 || extra.settingWrites() == 0) {
      std::printf("FAIL the extra's audio calls did not all happen\n");
      return 1;
    }
  }
  if (picturesMode) {
    // The peaks really were gathered with no extra: a run that read none proves nothing.
    std::printf("pictures: peaks read %g\n", peakSum);
    if (!(peakSum > 0.0)) {
      std::printf("FAIL no block peak was gathered\n");
      return 1;
    }
  }
  if (!ok || (!planted && edits != runs * kEdits)) {
    std::printf("FAIL the edits did not all happen\n");
    return 1;
  }
  std::printf("RTGUARD PASSED\n");
  return 0;
}
