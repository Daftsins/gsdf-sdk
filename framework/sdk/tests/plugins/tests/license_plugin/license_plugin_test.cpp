// The licensing slot inside the real plugin, with a slot that blocks.
//   license_plugin_test
// A private implementation plugs a slot in by registering itself (gsdf::registerLicenseSlot) from a static
// initialiser; this translation unit does the same with a test slot, then includes the plugin's own source. Two instances in one process must
// open, activate and process while check() is still blocked (status Unknown, audio unaffected); after
// the release there has been exactly one check() call, on a thread that is neither this one nor the
// audio thread.
#include <gsdf/license_slot.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {
// The slot's state is global because the plugin takes the registered slot itself (`gsdf::licenseSlot()`).
struct Gate {
  std::mutex m;
  std::condition_variable cv;
  bool released = false;
  std::atomic<int> calls{0};
  std::atomic<bool> inCheck{false};
  std::thread::id checkThread;
} gGate;

void release() {
  { std::lock_guard<std::mutex> lk(gGate.m); gGate.released = true; }
  gGate.cv.notify_all();
}

class TestSlot final : public gsdf::LicenseSlot {
 public:
  gsdf::LicenseAnswer check() override {
    gGate.checkThread = std::this_thread::get_id();
    gGate.calls.fetch_add(1);
    gGate.inCheck = true;
    std::unique_lock<std::mutex> lk(gGate.m);
    gGate.cv.wait(lk, [] { return gGate.released; });  // blocks until the test releases it
    return {gsdf::LicenseStatus::Demo, "test slot"};
  }
};

// Registered before main, as a private implementation does from its own source file; the plugin finds it.
TestSlot gSlot;
const bool gRegistered = gsdf::registerLicenseSlot(gSlot);
}  // namespace

#include "../../test/plugin.cpp"

#include <gsdf/testing/clap_test_host.h>
#include "../thresholds_read.h"
#include "../helpers/render_blocks.h"

using gsdf::testing::ClapTestHost;
using gsdf::testing::ParamEvent;

namespace {
int gFails = 0;
void check(bool ok, const std::string& what) {
  std::printf("  %-4s %s\n", ok ? "ok" : "FAIL", what.c_str());
  if (!ok) ++gFails;
}

bool waitFor(bool (*pred)(), int ms) {
  const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  while (!pred() && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  return pred();
}

// Releases the gate on every way out, so a failing check never leaves the licence thread blocked
// (the cache joins it at exit).
struct ReleaseOnExit {
  ~ReleaseOnExit() { release(); }
};
}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc < 2) { std::fprintf(stderr, "usage: license_plugin_test thresholds.json\n"); return 2; }
  const gsdf::JsonValue th = gsdftest::loadThresholds(argv[1]);
  ReleaseOnExit guard;
  const std::thread::id mainThread = std::this_thread::get_id();
  auto& cache = gsdf::LicenseCache::get();
  check(gRegistered, "the test slot registered itself first");
  const double rate = gsdftest::thresholdList(th, "rates_hz")[0];
  constexpr uint32_t kBlock = 256;

  ClapTestHost a, b;
  check(a.open(), "instance A opens");
  // 5 s: far above a thread start; the check is blocked, not slow.
  check(waitFor([] { return gGate.inCheck.load(); }, 5000), "the background check has started and is blocked");
  check(cache.status() == gsdf::LicenseStatus::Unknown, "status is Unknown while check() is blocked");
  check(b.open(), "instance B opens while check() is blocked");
  check(a.activate(rate, 1, kBlock) && b.activate(rate, 1, kBlock), "both instances activate while check() is blocked");
  check(a.startProcessing() && b.startProcessing(), "both instances start processing");

  // The audio thread: both instances process a tone while the check is blocked. Default parameters
  // (mix 0 %): the output is the input, later by the reported latency.
  const double amp = gsdftest::dbToLin(gsdftest::thresholdList(th, "levels_dbfs")[1]);
  const size_t total = 4096;
  std::vector<float> x = gsdftest::tone(total, gsdftest::threshold(th, "tone_hz"), rate, amp);
  std::vector<float> outA(total), outB(total);
  std::thread::id audioThread;
  bool ran = true;
  std::thread audio([&] {
    audioThread = std::this_thread::get_id();
    for (ClapTestHost* h : {&a, &b}) {
      std::vector<float>& out = h == &a ? outA : outB;
      std::vector<float> inR = x, scratchR(kBlock), il(kBlock), ol(kBlock);
      float* in[2] = {il.data(), il.data()};
      float* o[2] = {ol.data(), scratchR.data()};
      for (size_t pos = 0; pos < total; pos += kBlock) {
        std::copy(x.begin() + (long) pos, x.begin() + (long) (pos + kBlock), il.begin());
        ran = ran && h->process(in, o, 2, kBlock, nullptr, 0);
        std::copy(ol.begin(), ol.end(), out.begin() + (long) pos);
      }
    }
  });
  audio.join();
  check(ran, "both instances processed on the audio thread");
  check(cache.status() == gsdf::LicenseStatus::Unknown, "status is still Unknown after processing: the audio never waited");
  const double eps = gsdftest::threshold(th, "float_rel_eps");
  for (int k = 0; k < 2; ++k) {
    ClapTestHost& h = k ? b : a;
    const std::vector<float>& out = k ? outB : outA;
    const uint32_t lat = h.latency();
    double worst = 0;
    for (size_t i = lat; i < total; ++i) worst = std::max(worst, std::fabs((double) out[i] - (double) x[i - lat]));
    check(lat > 0 && worst <= eps * amp, std::string("audio unaffected on instance ") + (k ? "B" : "A") + " (latency " +
                                             std::to_string(lat) + ", worst difference " + std::to_string(worst) + ")");
  }

  release();
  check(waitFor([] { return gsdf::LicenseCache::get().status() != gsdf::LicenseStatus::Unknown; }, 5000),
        "status becomes known after the release");
  check(cache.status() == gsdf::LicenseStatus::Demo && cache.howToFix() == "test slot", "the slot's answer is the cached one");
  check(gGate.calls.load() == 1, "check() was called once for two instances (calls = " + std::to_string(gGate.calls.load()) + ")");
  check(gGate.checkThread != mainThread && gGate.checkThread != audioThread, "check() ran on neither the main nor the audio thread");
  ClapTestHost c;
  check(c.open(), "a third instance opens after the answer");
  check(gGate.calls.load() == 1, "a later instance does not check again");
  c.close();
  a.close();
  b.close();
  std::printf("%s\n", gFails ? "LICENSE FAILED" : "LICENSE PASSED");
  return gFails ? 1 : 0;
}
