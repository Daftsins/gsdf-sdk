// The licensing slot. One executable; each mode runs in its own process because
// the cache is one per process.
//   license_test free|never_blocks|once|answers|registered|hook_rt|hook_rt_planted
#include <gsdf/license_slot.h>

#ifdef GSDF_TEST_HAVE_RTGUARD
#include <gsdf/testing/rtguard.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <future>
#include <string>
#include <thread>
#include <vector>

using namespace gsdf;

static int g_fail = 0;
#define CHECK(cond, ...)                                          \
  do {                                                            \
    if (!(cond)) {                                                \
      ++g_fail;                                                   \
      std::printf("FAIL line %d  %s  ", __LINE__, #cond);         \
      std::printf(__VA_ARGS__);                                   \
      std::printf("\n");                                          \
    }                                                             \
  } while (0)

// Wait (bounded) for the background answer. The tests wait; the code under test never does.
static bool waitForAnswer() {
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (LicenseCache::get().status() == LicenseStatus::Unknown) {
    if (std::chrono::steady_clock::now() > until) return false;
    std::this_thread::yield();
  }
  return true;
}

// A slot that answers what it is told and records where and how often check() ran. Static: the
// cache keeps using a slot for the rest of the process.
struct RecordingSlot : LicenseSlot {
  LicenseStatus answer = LicenseStatus::Licensed;
  std::string fix;
  std::atomic<int> calls{0};
  std::thread::id ranOn;
  LicenseAnswer check() override {
    ranOn = std::this_thread::get_id();
    ++calls;
    return {answer, fix};
  }
};

// The free licence, seen through a wrapper that only records which thread check() ran on.
struct WatchedFree : LicenseSlot {
  FreeLicense inner;
  std::thread::id ranOn;
  LicenseAnswer check() override {
    ranOn = std::this_thread::get_id();
    return inner.check();
  }
};

// A private implementation registers itself from a static initialiser in its own source file; this
// scratch slot does the same, here. Nothing else in this executable names it.
struct ScratchSlot : LicenseSlot {
  std::thread::id ranOn;
  LicenseAnswer check() override {
    ranOn = std::this_thread::get_id();
    return {LicenseStatus::Demo, "scratch"};
  }
};
static ScratchSlot g_scratch;
static const bool g_scratchRegistered = registerLicenseSlot(g_scratch);

static int modeRegistered() {
  CHECK(g_scratchRegistered, "the static initialiser's registration was refused");
  CHECK(&licenseSlot() == &g_scratch, "licenseSlot() is not the registered slot");
  static RecordingSlot other;
  CHECK(!registerLicenseSlot(other), "a second registration was accepted");
  CHECK(&licenseSlot() == &g_scratch, "a second registration replaced the first");
  LicenseCache::get().startOnce(licenseSlot());  // returns at once
  CHECK(waitForAnswer(), "no answer");
  CHECK(LicenseCache::get().status() == LicenseStatus::Demo, "status");
  CHECK(LicenseCache::get().howToFix() == "scratch", "howToFix");
  CHECK(g_scratch.ranOn != std::this_thread::get_id(), "check() ran on the caller's thread");
  gsdf::AudioBlock<float> empty;
  LicenseCache::get().applyAudioHook(empty);  // no hook: touches nothing, does not wait
  return 0;
}

static int modeFree() {
  static WatchedFree slot;
  LicenseCache::get().startOnce(slot);
  CHECK(waitForAnswer(), "no answer");
  CHECK(LicenseCache::get().status() == LicenseStatus::Licensed, "status");
  CHECK(LicenseCache::get().howToFix().empty(), "howToFix");
  CHECK(slot.ranOn != std::this_thread::get_id(), "check() ran on the caller's thread");
  CHECK(!slot.inner.hasAudioHook(), "the free licence has no audio hook");
  // The hook of a slot without one touches nothing.
  float v[4] = {1, 2, 3, 4};
  float* ch[1] = {v};
  gsdf::AudioBlock<float> io(ch, 1, 4);
  LicenseCache::get().applyAudioHook(io);
  CHECK(v[0] == 1 && v[3] == 4, "the free licence changed the audio");
  return 0;
}

struct BlockingSlot : LicenseSlot {
  std::promise<void> release;
  std::shared_future<void> gate = release.get_future().share();
  std::atomic<bool> entered{false};
  LicenseAnswer check() override {
    entered = true;
    gate.wait();
    return {LicenseStatus::Demo, "buy a licence"};
  }
};

static int modeNeverBlocks() {
  static BlockingSlot slot;
  LicenseCache::get().startOnce(slot);  // returns although check() will block until released
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (!slot.entered && std::chrono::steady_clock::now() < until) std::this_thread::yield();
  CHECK(slot.entered, "check() never started");
  CHECK(LicenseCache::get().status() == LicenseStatus::Unknown, "answered while check() is blocked");
  gsdf::AudioBlock<float> empty;
  LicenseCache::get().applyAudioHook(empty);  // unknown status: touches nothing, does not wait
  slot.release.set_value();
  CHECK(waitForAnswer(), "no answer after release");
  CHECK(LicenseCache::get().status() == LicenseStatus::Demo, "status after release");
  CHECK(LicenseCache::get().howToFix() == "buy a licence", "howToFix after release");
  return 0;
}

static int modeOnce() {
  static RecordingSlot slot;
  std::atomic<int> ready{0};
  std::atomic<bool> go{false};
  std::vector<std::thread> threads;
  for (int i = 0; i < 8; ++i)
    threads.emplace_back([&] {
      ++ready;
      while (!go) std::this_thread::yield();
      LicenseCache::get().startOnce(slot);
    });
  while (ready < 8) std::this_thread::yield();
  go = true;
  for (auto& t : threads) t.join();
  CHECK(waitForAnswer(), "no answer");
  CHECK(slot.calls == 1, "check() ran %d times", slot.calls.load());
  // Later calls, even with another slot, return at once and run nothing.
  static RecordingSlot second;
  LicenseCache::get().startOnce(second);
  CHECK(second.calls == 0, "a later slot was checked");
  return 0;
}

static int answerFor(const char* which) {
  static RecordingSlot slot;
  if (!std::strcmp(which, "demo")) { slot.answer = LicenseStatus::Demo; slot.fix = "Enter a licence key in the plugin's menu."; }
  else if (!std::strcmp(which, "overdue")) { slot.answer = LicenseStatus::CheckInOverdue; slot.fix = "Connect to the internet once to renew."; }
  else if (!std::strcmp(which, "expired")) { slot.answer = LicenseStatus::Expired; slot.fix = "Your licence ended on 1 January; renew it."; }
  else { std::fprintf(stderr, "unknown answer %s\n", which); return 2; }
  LicenseCache::get().startOnce(slot);
  CHECK(waitForAnswer(), "no answer");
  CHECK(LicenseCache::get().status() == slot.answer, "status %d", (int)LicenseCache::get().status());
  CHECK(LicenseCache::get().howToFix() == slot.fix, "howToFix: %s", LicenseCache::get().howToFix().c_str());
  return 0;
}

// The cache is per process, so each answer is checked in a child process of this executable.
static int answersAll(const char* self) {
  int bad = 0;
  for (const char* which : {"demo", "overdue", "expired"}) {
    const std::string cmd = std::string("\"") + self + "\" answers " + which;
    const int r = std::system(cmd.c_str());
    if (r != 0) { std::printf("FAIL answer %s (exit %d)\n", which, r); ++bad; }
  }
  return bad ? 1 : 0;
}

#ifdef GSDF_TEST_HAVE_RTGUARD
// A Demo slot whose hook halves the block (real-time safe), or, planted, also allocates.
struct HookSlot : LicenseSlot {
  bool plant = false;
  LicenseAnswer check() override { return {LicenseStatus::Demo, "demo"}; }
  bool hasAudioHook() const override { return true; }
  void audioHook(gsdf::AudioBlock<float>& io, LicenseStatus s) noexcept override {
    if (s != LicenseStatus::Demo) return;
    if (plant) {
      // Through volatile function pointers so the compiler cannot delete the pair.
      void* (*volatile mallocFn)(size_t) = std::malloc;
      void (*volatile freeFn)(void*) = std::free;
      freeFn(mallocFn(64));
    }
    io.multiplyBy(0.5f);
  }
};

static int hookRun(bool plant) {
  static HookSlot slot;
  slot.plant = plant;
  LicenseCache::get().startOnce(slot);
  CHECK(waitForAnswer(), "no answer");
  const size_t kCh = 2, kN = 64;
  std::vector<float> a(kN), b(kN);
  float* chans[2] = {a.data(), b.data()};
  gsdf::AudioBlock<float> io(chans, kCh, kN);
  gsdf_rt_counts before{}, after{};
  gsdf_rtguard_counts(&before);
  double worst = 0.0;
  for (int block = 0; block < 1000; ++block) {
    for (size_t i = 0; i < kN; ++i) a[i] = b[i] = (float)(((block * 7 + (int)i) % 13) - 6) / 8.0f;
    const std::vector<float> in = a;  // NOT armed: the test's own work may allocate
    gsdf_rtguard_arm();
    LicenseCache::get().applyAudioHook(io);
    gsdf_rtguard_disarm();
    for (size_t i = 0; i < kN; ++i) {
      worst = std::max(worst, (double)std::fabs(a[i] - 0.5f * in[i]));
      worst = std::max(worst, (double)std::fabs(b[i] - 0.5f * in[i]));
    }
  }
  gsdf_rtguard_counts(&after);
  CHECK(worst == 0.0, "output is not the input halved (worst error %g)", worst);
  const long m = after.malloc_calls - before.malloc_calls, f = after.free_calls - before.free_calls,
             l = after.lock_calls - before.lock_calls;
  std::printf("RTGUARD malloc=%ld free=%ld lock=%ld over 1000 blocks\n", m, f, l);
  if (m || f || l) {
    std::printf("RTGUARD VIOLATION: malloc=%ld free=%ld lock=%ld\n", m, f, l);
    return 1;
  }
  return g_fail ? 1 : 0;
}
#endif

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc < 2) { std::fprintf(stderr, "usage: license_test <mode> [arg]\n"); return 2; }
  const std::string mode = argv[1];
  int rc;
  if (mode == "free") { rc = modeFree(); }
  else if (mode == "never_blocks") rc = modeNeverBlocks();
  else if (mode == "once") rc = modeOnce();
  else if (mode == "registered") rc = modeRegistered();
  else if (mode == "answers" && argc > 2) rc = answerFor(argv[2]);
  else if (mode == "answers") rc = answersAll(argv[0]);
#ifdef GSDF_TEST_HAVE_RTGUARD
  else if (mode == "hook_rt") rc = hookRun(false);
  else if (mode == "hook_rt_planted") rc = hookRun(true);
#endif
  else { std::fprintf(stderr, "unknown mode %s\n", mode.c_str()); return 2; }
  if (rc == 0 && g_fail == 0) std::printf("all checks passed\n");
  return rc ? rc : (g_fail ? 1 : 0);
}
