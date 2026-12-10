// PolySampler's file hand-over under the audio-thread guard (plan 03-02, REQ-26). An audio thread renders the
// sampler with notes while the main thread alternates loadFile between two WAVs 50 times, for 9 rate x
// block runs. The guard (<gsdf/testing/rtguard.h>) counts every allocation, free, lock and file call on
// the audio thread: all must be 0. Every load must also be HEARD: the two files differ in level (and pitch),
// and the first whole phrase played after each load carries the new file's level.
//
//   sampler_file_rt <thresholds.json>             expect RTGUARD PASSED
//   sampler_file_rt <thresholds.json> planted     a bank deleted on the audio thread: must report free=[1-9]
#include <gsdf/testing/scratch_dir.h>
#include <gsdf/wav.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gsdf/instruments.h>
#include "tests/thresholds_read.h"
#include <gsdf/testing/rtguard.h>

namespace {
namespace fs = std::filesystem;
using gsdf::PolySampler;

gsdf_rt_counts snapshot() {
  gsdf_rt_counts c;
  gsdf_rtguard_counts(&c);
  return c;
}

// A mono sine, 1 s at 44.1 kHz (the example's demo rate).
std::string writeSine(const fs::path& dir, const std::string& name, double hz, double amp) {
  const uint32_t fileRate = 44100;
  std::vector<float> x(fileRate);
  for (size_t i = 0; i < x.size(); ++i) x[i] = (float) (amp * std::sin(2.0 * M_PI * hz * (double) i / fileRate));
  const std::string path = (dir / name).string();
  gsdf::writeWav(path.c_str(), x.data(), x.size(), 1, fileRate);
  return path;
}
}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc < 2) { std::fprintf(stderr, "usage: sampler_file_rt thresholds.json [planted]\n"); return 2; }
  const gsdf::JsonValue th = gsdftest::loadThresholds(argv[1]);
  const bool planted = argc > 2 && std::strcmp(argv[2], "planted") == 0;

  const fs::path dir = gsdf::testing::makeScratchDir(planted ? "gsdftest_sampler_file_rt_p_" : "gsdftest_sampler_file_rt_");
  fs::create_directories(dir);
  // Two files that differ in level 2:1 and pitch an octave: a phrase's peak says which one played.
  const double ampLoud = 0.5, ampQuiet = 0.25;
  const std::string files[2] = {writeSine(dir, "loud.wav", 441.0, ampLoud), writeSine(dir, "quiet.wav", 220.5, ampQuiet)};
  const double midLevel = 0.5 * (ampLoud + ampQuiet);  // a peak above this is the loud file

  const int kLoads = 50;
  const int kRingSize = 4096;  // phrases the audio thread may get ahead of the main thread's read
  int runs = 0, loadsHeard = 0;
  bool ok = true;
  const gsdf_rt_counts start = snapshot();

  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double blockD : gsdftest::thresholdList(th, "block_sizes")) {
      const size_t block = (size_t) blockD;
      auto m = std::make_unique<PolySampler>();
      gsdf::ProcessSpec spec;
      spec.sampleRate = rate;
      spec.maximumBlockSize = 8192;  // the largest block in thresholds.json block_sizes
      spec.numChannels = 2;
      m->prepare(spec);  // at the sampler's own default Settings

      std::atomic<bool> stop{false};
      std::atomic<uint64_t> phrases{0};
      // The phrase the main thread will read next. The audio thread never runs kRingSize phrases past it, so the
      // slot being read is never overwritten: the pace comes from the data, not from a timer (a timed sleep here
      // stretched up to 20x on a busy Mac and let a run hit its 120 s limit).
      std::atomic<uint64_t> reading{0};
      std::vector<std::atomic<float>> peaks(kRingSize);
      for (auto& v : peaks) v.store(0.0f);

      // A phrase: 0.1 s of a held middle C (note-on in its first block, all-sound-off in its last sample) and at
      // least one block, so a block of 8192 is one phrase. All sound off, not note-off: no release tail runs on
      // into the next phrase and adds to its peak. The peak skips the phrase's first 5 ms: 2 ms of steal fade
      // (VoiceManager::setSampleRate) plus margin.
      const size_t skip = (size_t) std::ceil(0.005 * rate);
      const size_t phraseBlocks = std::max<size_t>(1, (size_t) std::ceil(0.1 * rate / (double) block));
      std::thread audio([&] {
        std::vector<float> l(block), r(block);
        float* ch[2] = {l.data(), r.data()};
        gsdf::MidiBuffer on, off, none;
        on.addEvent(gsdf::MidiMessage::noteOn(0, 60, 127), 0);
        off.addEvent(gsdf::MidiMessage::controlChange(0, 120, 0), (int) block - 1);
        if (phraseBlocks == 1) on.addEvent(gsdf::MidiMessage::controlChange(0, 120, 0), (int) block - 1);
        uint64_t k = 0;
        while (!stop.load()) {
          if (k >= reading.load() + (uint64_t) kRingSize) { std::this_thread::yield(); continue; }
          float peak = 0;
          // The planted break: a bank-like object made off the guard and deleted on it, as a handover that
          // freed the old bank on the audio thread would.
          std::vector<float>* volatile junk = planted ? new std::vector<float>(16) : nullptr;
          for (size_t b = 0; b < phraseBlocks; ++b) {
            gsdf::AudioBlock<float> blk(ch, 2, block);
            const gsdf::MidiBuffer& notes = b == 0 ? on : (b + 1 == phraseBlocks ? off : none);
            gsdf_rtguard_arm();
            m->process(blk, notes);
            if (planted && b == 0) delete junk;
            gsdf_rtguard_disarm();
            for (size_t i = 0; i < block; ++i)
              if (b * block + i >= skip) peak = std::max(peak, std::fabs(l[i]));
          }
          peaks[k % kRingSize].store(peak);
          ++k;
          phrases.store(k);
        }
      });

      const auto t0 = std::chrono::steady_clock::now();
      auto timedOut = [&] { return std::chrono::steady_clock::now() - t0 > std::chrono::seconds(120); };
      for (int i = 0; i < kLoads && !timedOut(); ++i) {
        if (!m->loadFile(files[i % 2].c_str())) { std::printf("FAIL loadFile refused %s\n", files[i % 2].c_str()); ok = false; break; }
        // Read after the load returns: it is published by then, and reading the count before it let the audio
        // thread finish phrases of the old file while the file was being read.
        const uint64_t base = phrases.load();
        reading.store(base + 1);
        // The phrase after the one that was running at the load is wholly the new file (takePending runs at the
        // top of the next block, before that phrase's note-on).
        while (phrases.load() < base + 2 && !timedOut()) std::this_thread::yield();
        const double peak = peaks[(base + 1) % kRingSize].load();
        const bool loud = peak > midLevel;
        if (loud == (i % 2 == 0)) ++loadsHeard;
        else { std::printf("FAIL load %d at %.0f Hz block %zu: phrase peak %.4f is not file %d's level\n", i, rate, block, peak, i % 2); ok = false; }
      }
      stop.store(true);
      audio.join();
      ++runs;
    }

  const gsdf_rt_counts end = snapshot();
  const long mal = end.malloc_calls - start.malloc_calls, fr = end.free_calls - start.free_calls,
             lk = end.lock_calls - start.lock_calls, fl = end.file_calls - start.file_calls;
  std::printf("RTGUARD malloc=%ld free=%ld lock=%ld file=%ld  (%d rate x block runs, %d of %d loads heard)\n", mal, fr, lk, fl, runs,
              loadsHeard, runs * kLoads);
  std::error_code ec;
  fs::remove_all(dir, ec);
  if (mal || fr || lk || fl) {
    std::printf("RTGUARD VIOLATION: malloc=%ld free=%ld lock=%ld file=%ld\n", mal, fr, lk, fl);
    return 1;
  }
  if (!ok || loadsHeard != runs * kLoads) { std::printf("FAIL not every load was heard\n"); return 1; }
  std::printf("RTGUARD PASSED\n");
  return 0;
}
