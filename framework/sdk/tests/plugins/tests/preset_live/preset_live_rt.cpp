// Preset loads under the audio-thread guard (plan 04-04, REQ-31). An audio thread runs the plugin's process
// continuously, the guard armed only around the [audio-thread] call, while the main thread alternates the preset
// bar's load(A) / load(B). Every rate x block run. The guard counts every allocation, free, lock and file call on
// the audio thread: all must be 0. After the audio thread stops, paramValue is the last-loaded preset's values.
//
//   preset_live_rt <thresholds.json>           expect RTGUARD PASSED
//   preset_live_rt <thresholds.json> planted   one load(B) ON the audio thread, armed: must report malloc=[1-9]
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "../../test/plugin.cpp"

#include <gsdf/testing/clap_test_host.h>
#include "../thresholds_read.h"
#include <gsdf/testing/rtguard.h>
#include "preset_live_common.h"

using namespace presetlive;

namespace {
gsdf_rt_counts snapshot() {
  gsdf_rt_counts c;
  gsdf_rtguard_counts(&c);
  return c;
}
}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc < 2) { std::fprintf(stderr, "usage: preset_live_rt thresholds.json [planted]\n"); return 2; }
  const gsdf::JsonValue th = gsdftest::loadThresholds(argv[1]);
  const bool planted = argc > 2 && std::strcmp(argv[2], "planted") == 0;
  sandbox(planted ? "rt_planted" : "rt");
  if (!savePreset(kNameA, kA) || !savePreset(kNameB, kB)) { std::printf("FAIL cannot save presets A and B\n"); return 1; }

  const int kLoads = 50;           // as many hand-overs as sampler_file_rt (plan 03-02)
  const uint64_t kPace = 30;       // audio blocks between two loads (plan 04-04: "about every 30 blocks")
  const double level = gsdftest::thresholdList(th, "levels_dbfs")[1];  // -18 dBFS, the line-up level
  int runs = 0, loads = 0;
  bool ok = true;
  const gsdf_rt_counts start = snapshot();

  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double blockD : gsdftest::thresholdList(th, "block_sizes")) {
      const uint32_t block = (uint32_t) blockD;
      ClapTestHost h;
      if (!h.open() || !h.activate(rate, 1, block) || !h.startProcessing()) { std::printf("FAIL cannot open the plugin\n"); return 1; }
      const int index[2] = {indexOf(h, kNameA), indexOf(h, kNameB)};
      if (index[0] < 0 || index[1] < 0) { std::printf("FAIL presets not listed\n"); return 1; }
      gsdf::PresetManager& pm = presetsOf(h);

      std::atomic<bool> stop{false};
      std::atomic<uint64_t> blocks{0};
      std::thread audio([&] {
        std::vector<float> l(block), r(block), ol(block), orr(block);
        float* in[2] = {l.data(), r.data()};
        float* out[2] = {ol.data(), orr.data()};
        for (uint32_t i = 0; i < block; ++i)
          l[i] = r[i] = (float) (std::pow(10.0, level / 20.0) * std::sin(2.0 * M_PI * gsdftest::threshold(th, "tone_hz") * (double) i / rate));
        uint64_t k = 0;
        while (!stop.load()) {
          gsdf_rtguard_arm();
          h.process(in, out, 2, block, nullptr, 0);
          // The planted break: the preset bar's load, made on the audio thread (it reads a file and builds a bag).
          if (planted && k == 5) pm.load(index[1], nullptr);
          gsdf_rtguard_disarm();
          blocks.store(++k);
          // No timed sleep: the main thread counts blocks, not time, so the audio thread runs free like a host's
          // (a 1 ms sleep here stretched up to 20x on a busy Mac and let a run hit its 120 s limit).
        }
      });

      const auto t0 = std::chrono::steady_clock::now();
      auto timedOut = [&] { return std::chrono::steady_clock::now() - t0 > std::chrono::seconds(120); };
      int last = -1;
      if (planted) {
        while (blocks.load() < kPace && !timedOut()) std::this_thread::yield();
      } else {
        for (int i = 0; i < kLoads && !timedOut(); ++i) {
          std::string why;
          if (!pm.load(index[i % 2], &why)) { std::printf("FAIL load %d refused: %s\n", i, why.c_str()); ok = false; break; }
          last = i % 2;
          ++loads;
          const uint64_t base = blocks.load();
          while (blocks.load() < base + kPace && !timedOut()) std::this_thread::yield();
        }
      }
      stop.store(true);
      audio.join();
      if (last >= 0) {
        const double* want = last == 0 ? kA : kB;
        for (uint32_t i = 0; i < kParams; ++i)
          if (h.paramValue(i) != want[i]) { std::printf("FAIL %.0f Hz block %u: param %u is %g, the last preset has %g\n", rate, block, i, h.paramValue(i), want[i]); ok = false; }
      }
      h.stopProcessing();
      h.close();
      ++runs;
    }

  const gsdf_rt_counts end = snapshot();
  const long mal = end.malloc_calls - start.malloc_calls, fr = end.free_calls - start.free_calls,
             lk = end.lock_calls - start.lock_calls, fl = end.file_calls - start.file_calls;
  std::printf("RTGUARD malloc=%ld free=%ld lock=%ld file=%ld  (%d rate x block runs, %d loads, last-loaded values read back)\n", mal, fr, lk, fl,
              runs, loads);
  if (mal || fr || lk || fl) {
    std::printf("RTGUARD VIOLATION: malloc=%ld free=%ld lock=%ld file=%ld\n", mal, fr, lk, fl);
    return 1;
  }
  if (!ok || (!planted && loads != runs * kLoads)) { std::printf("FAIL loads did not all happen or reach the plugin\n"); return 1; }
  std::printf("RTGUARD PASSED\n");
  return 0;
}
