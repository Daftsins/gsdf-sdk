// GSDF Test's tuning values under the audio-thread guard (plan 03-02, REQ-60). An audio thread runs the plugin's
// process continuously at real-time pace, the guard armed only around the [audio-thread] call, while the main
// thread writes 20 alternating sets to the tuning file (the ducker rows' own ends) and waits for each `loaded <hash>`.
// Every rate x block run. The guard counts every allocation, free, lock and file call on the audio thread: all 0.
//
//   tuning_live_rt <thresholds.json>           expect RTGUARD PASSED
//   tuning_live_rt <thresholds.json> planted   one fopen/fread of the tuning file ON the audio thread, armed:
//                                              must report file=[1-9]
#include <dlfcn.h>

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
#include <gsdf/testing/rtguard.h>
#include "../thresholds_read.h"
#include "../helpers/duck_burst.h"
#include "tuning_live_common.h"

using gsdf::testing::ClapTestHost;
using gsdf::testing::ParamEvent;

namespace {

gsdf_rt_counts snapshot() {
  gsdf_rt_counts c;
  gsdf_rtguard_counts(&c);
  return c;
}

constexpr int kSets = 20;  // changes per run (plan 03-02)
// The rows' own ends (plugin.cpp kTuning): the fast set and the slow set, written alternately.
const std::string kSet[2] = {tuninglive::valuesText(0.1, 10.0), tuninglive::valuesText(100.0, 1000.0)};
// The sets the heard check holds for a second: the last two, one of each.
constexpr int kHoldFrom = kSets - 2;
// Three 0.5 s cycles of the key's burst period (duck_burst.h kBurstPeriodS): the cycle the change lands in, one whole
// cycle that follows, and a cycle of margin for the audio thread to record it before the run stops.
const double kHoldS = 1.5;
constexpr std::chrono::milliseconds kWaitLoaded{1000};  // twice REQ-58's 500 ms

// One 0.5 s cycle of the key: the mean |out| between 0.25 s and 0.45 s of it, 100 to 300 ms after the burst ends
// (burst 0.1 s to 0.15 s, duck_burst.h). A 10 ms release is back to unity there (mean about the input's); a
// 1000 ms release with a 100 ms attack still holds the duck at about 0.5 (env 0.25 x exp(-0.1 .. -0.3) x 4 x 0.6
// of duck amount: gain 0.4 to 0.6), so the means differ by a factor of about 2; the check asks for 1.25, half way
// between "the same" (1) and what the arithmetic gives.
const double kWinFromS = 0.25, kWinToS = 0.45;
constexpr double kHeardRatio = 1.25;

struct Cycle {
  int set;      // the set held for the whole cycle, or -2
  double mean;  // mean |out| of the window
};

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc < 2) { std::fprintf(stderr, "usage: tuning_live_rt thresholds.json [planted]\n"); return 2; }
  const gsdf::JsonValue th = gsdftest::loadThresholds(argv[1]);
  const bool planted = argc > 2 && std::strcmp(argv[2], "planted") == 0;
  const double level = gsdftest::thresholdList(th, "levels_dbfs")[1];  // -18 dBFS, the line-up level
  const double toneHz = gsdftest::threshold(th, "tone_hz");
  int runs = 0, changes = 0, heardRuns = 0;
  bool ok = true;
  const gsdf_rt_counts start = snapshot();

  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double blockD : gsdftest::thresholdList(th, "block_sizes")) {
      const uint32_t block = (uint32_t) blockD;
      tuninglive::resetFolder();
      ClapTestHost h;
      if (!h.open() || !h.activate(rate, 1, block) || !h.startProcessing()) { std::printf("FAIL cannot open the plugin\n"); return 1; }
      if (planted) tuninglive::writeValues(kSet[0]);  // a file for the audio thread to read

      // The input tone and the key's burst train, one second each, looped (a whole number of 0.5 s cycles).
      const size_t loopLen = (size_t) std::llround(rate);
      const size_t cycleLen = loopLen / 2;
      const std::vector<float> tone = gsdftest::tone(loopLen, toneHz, rate, gsdftest::dbToLin(level));
      const std::vector<float> key = gsdftest::burstKey(loopLen, rate, toneHz);
      const size_t winFrom = (size_t) std::llround(kWinFromS * rate), winTo = (size_t) std::llround(kWinToS * rate);

      std::atomic<bool> stop{false};
      std::atomic<uint64_t> blocks{0};
      std::atomic<int> setNow{-1};
      std::vector<Cycle> cycles;
      cycles.reserve(4096);  // before the audio thread starts: the audio thread only writes into it
      std::thread audio([&] {
        std::vector<float> l(block), r(block), kl(block), kr(block), ol(block), orr(block);
        float* in[2] = {l.data(), r.data()};
        const float* k[2] = {kl.data(), kr.data()};
        float* out[2] = {ol.data(), orr.data()};
        ParamEvent first[4];
        const double params[4] = {0.0, 0.0, 2.0, 60.0};  // gain, mix, drive, duck: as tuning_live_test
        for (uint32_t i = 0; i < 4; ++i) first[i] = {0, i, params[i]};
        uint64_t sample = 0, k_ = 0;
        double sum = 0;
        int setAtStart = -1;
        const auto t0 = std::chrono::steady_clock::now();
        while (!stop.load()) {
          // Real-time pace: a block is processed once the wall clock has reached its start.
          const double due = (double) sample / rate;
          const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
          if (now < due) { std::this_thread::sleep_for(std::chrono::microseconds(200)); continue; }
          for (uint32_t i = 0; i < block; ++i) {
            const size_t at = (size_t) ((sample + i) % loopLen);
            l[i] = r[i] = tone[at];
            kl[i] = kr[i] = key[at];
          }
          gsdf_rtguard_arm();
          h.process(in, out, 2, block, k_ == 0 ? first : nullptr, k_ == 0 ? 4 : 0, k, 2);
          // The planted break: a file read made on the audio thread (the tuning file, as a reader would).
          if (planted && k_ == 5) {
            if (std::FILE* f = std::fopen(GSDF_TUNING_FILE, "rb")) {
              char buf[16];
              std::fread(buf, 1, sizeof buf, f);
              std::fclose(f);
            }
          }
          gsdf_rtguard_disarm();
          for (uint32_t i = 0; i < block; ++i) {
            const size_t phase = (size_t) ((sample + i) % cycleLen);
            if (phase == 0) { sum = 0; setAtStart = setNow.load(); }
            if (phase >= winFrom && phase < winTo) sum += std::fabs((double) ol[i]);
            if (phase == cycleLen - 1 && cycles.size() < cycles.capacity()) {
              const int now2 = setNow.load();
              cycles.push_back({now2 == setAtStart ? now2 : -2, sum / (double) (winTo - winFrom)});
            }
          }
          sample += block;
          blocks.store(++k_);
        }
      });

      const auto t0 = std::chrono::steady_clock::now();
      auto timedOut = [&] { return std::chrono::steady_clock::now() - t0 > std::chrono::seconds(120); };
      auto waitBlocks = [&](uint64_t n) {
        const uint64_t base = blocks.load();
        while (blocks.load() < base + n && !timedOut()) std::this_thread::yield();
      };
      if (planted) {
        while (blocks.load() < 30 && !timedOut()) std::this_thread::yield();
      } else {
        waitBlocks(3);  // the audio thread is running on the defaults
        for (int i = 0; i < kSets && !timedOut(); ++i) {
          const std::string& text = kSet[i % 2];
          std::string seen;
          if (!tuninglive::writeValues(text) || !tuninglive::waitLoaded(text, kWaitLoaded, &seen)) {
            std::printf("FAIL %.0f Hz block %u: set %d was never loaded; the reader's status is: %s\n", rate, block, i, seen.empty() ? "(none)" : seen.c_str());
            ok = false;
            break;
          }
          ++changes;
          waitBlocks(2);  // the audio thread has taken the set (the next advance), and played a block with it
          setNow.store(i);
          if (i >= kHoldFrom) std::this_thread::sleep_for(std::chrono::duration<double>(kHoldS));
        }
      }
      stop.store(true);
      audio.join();
      h.stopProcessing();
      h.close();
      ++runs;

      if (!planted) {
        // Heard: the last whole cycle of the fast set against the last whole cycle of the slow set.
        double fast = -1, slow = -1;
        for (const Cycle& c : cycles) {
          if (c.set == kHoldFrom) fast = c.mean;
          if (c.set == kHoldFrom + 1) slow = c.mean;
        }
        const bool heard = fast > 0 && slow >= 0 && fast > kHeardRatio * slow;
        std::printf("%.0f Hz block %u: window mean fast %.5f slow %.5f\n", rate, block, fast, slow);
        if (heard) ++heardRuns;
        else { std::printf("FAIL %.0f Hz block %u: the changes were not heard (fast %.5f, slow %.5f)\n", rate, block, fast, slow); ok = false; }
      }
    }

  const gsdf_rt_counts end = snapshot();
  const long mal = end.malloc_calls - start.malloc_calls, fr = end.free_calls - start.free_calls,
             lk = end.lock_calls - start.lock_calls, fl = end.file_calls - start.file_calls;
  std::printf("RTGUARD malloc=%ld free=%ld lock=%ld file=%ld  (%d rate x block runs, %d changes loaded, %d runs heard)\n", mal, fr, lk, fl, runs,
              changes, heardRuns);
  if (mal || fr || lk || fl) {
    std::printf("RTGUARD VIOLATION: malloc=%ld free=%ld lock=%ld file=%ld\n", mal, fr, lk, fl);
    void* pcs[24];
    const int n = gsdf_rtguard_first(pcs, 24);
    for (int i = 0; i < n; ++i) {
      Dl_info info{};
      if (dladdr(pcs[i], &info))
        std::printf("  #%d %p %s (%s)\n", i, pcs[i], info.dli_sname ? info.dli_sname : "?", info.dli_fname ? info.dli_fname : "?");
    }
    return 1;
  }
  if (!ok || (!planted && (changes != runs * kSets || heardRuns != runs))) { std::printf("FAIL the changes did not all load and sound\n"); return 1; }
  std::printf("RTGUARD PASSED\n");
  return 0;
}
