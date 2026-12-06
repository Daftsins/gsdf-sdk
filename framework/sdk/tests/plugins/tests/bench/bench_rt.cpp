// GSDF Bench under the audio-thread guard (plan 02-03). An audio thread plays moved.gsdf through the real CLAP
// wrapper continuously, the guard armed only around the [audio-thread] call, while the main thread makes 50 edits
// (open, insert after, connect, disconnect, bypass, add, set, remove) and collects what the audio thread let go. Every rate x block of the grid. The guard
// counts every allocation, free, lock and file call on the audio thread: all must be 0.
//
//   bench_rt <thresholds.json> <fixtures dir>           expect RTGUARD PASSED
//   bench_rt <thresholds.json> <fixtures dir> planted   one openFile ON the audio thread, armed: must report
//                                                       malloc=[1-9]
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

GsdfDsp& dspOf(ClapTestHost& h) { return gsdf::clapwrap::self(h.plugin())->dsp; }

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
  const bool planted = argc > 3 && std::strcmp(argv[3], "planted") == 0;

  const int kEdits = 50;        // as many hand-overs as preset_rt and sampler_file_rt
  const uint64_t kPace = 30;    // audio blocks between two edits, preset_rt's pace
  const double level = gsdftest::thresholdList(th, "levels_dbfs")[1];  // -18 dBFS, the line-up level
  const double toneHz = gsdftest::threshold(th, "tone_hz");
  int runs = 0, edits = 0;
  bool ok = true;
  const gsdf_rt_counts start = snapshot();

  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double blockD : gsdftest::thresholdList(th, "block_sizes")) {
      const uint32_t block = (uint32_t) blockD;
      ClapTestHost h;
      if (!h.open() || !dspOf(h).openFile(moved).empty() || !h.activate(rate, 1, block) || !h.startProcessing()) {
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
            std::this_thread::yield();
          }
        }
      }
      stop.store(true);
      audio.join();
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
  if (!ok || (!planted && edits != runs * kEdits)) {
    std::printf("FAIL the edits did not all happen\n");
    return 1;
  }
  std::printf("RTGUARD PASSED\n");
  return 0;
}
