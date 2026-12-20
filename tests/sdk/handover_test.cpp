// gsdf::Handover (handover.h): a loader thread publishes 10 000 heap objects while an audio-thread
// stand-in takes and retires them, some at once, some 1 to 3 iterations later (a fade). Every object
// must be freed exactly once, ids must arrive in increasing order, a held reservation must refuse a
// second take, and the audio loop must allocate nothing. Plain main, exit 0 = pass. Run by
// tests/test_sdk.sh; run by hand under -fsanitize=thread too.
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <thread>
#include <vector>

#include <gsdf/handover.h>

// Counts operator new on the one thread that arms it (thread_local flag): the audio loop.
static thread_local bool t_armed = false;
static std::atomic<long> g_audioAllocs{0};
void* operator new(std::size_t n) {
  if (t_armed) g_audioAllocs.fetch_add(1, std::memory_order_relaxed);
  if (void* p = std::malloc(n ? n : 1)) return p;
  throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

static int g_failed = 0;
static void check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "  ok  " : "  FAIL", what);
  if (!ok) ++g_failed;
}

static constexpr int kObjects = 10000;  // the plan's load: enough turns for every interleaving to show
static std::atomic<int> g_live{0};
static std::atomic<int> g_freed[kObjects + 1];  // per id: times freed

struct Obj {
  int id;
  explicit Obj(int i) : id(i) { g_live.fetch_add(1); }
};
static void release(Obj* o) {
  if (!o) return;
  g_freed[o->id].fetch_add(1);
  g_live.fetch_sub(1);
  delete o;
}

int main() {
  for (auto& f : g_freed) f.store(0);
  gsdf::Handover<Obj> h;
  std::atomic<bool> loaderDone{false}, stop{false};

  // Audio side results.
  bool increasing = true;
  long refusedWhileHeld = 0, takenWhileHeld = 0, takes = 0;
  std::vector<Obj*> leftovers;  // what the audio thread still holds at the end (reserved up front)
  leftovers.reserve(16);

  std::thread audio([&] {
    t_armed = true;
    Obj* current = nullptr;
    int outstanding = 0;     // takes not yet answered by retire
    Obj* owed = nullptr;     // the old object to retire when the fade ends
    int wait = 0;
    int lastId = 0;
    unsigned spin = 0;
    while (!stop.load(std::memory_order_acquire)) {
      if (outstanding) {
        // A reservation is held: take() must refuse.
        if (h.take()) ++takenWhileHeld; else ++refusedWhileHeld;
        if (--wait <= 0) {
          h.retire(owed);
          owed = nullptr;
          outstanding = 0;
        }
      } else if (Obj* fresh = h.take()) {
        ++takes;
        if (fresh->id <= lastId) increasing = false;
        lastId = fresh->id;
        owed = current;
        current = fresh;
        outstanding = 1;
        wait = (int)(spin++ % 4);  // 0 = retire at once, 1..3 = after a fade
        if (wait == 0) {
          h.retire(owed);
          owed = nullptr;
          outstanding = 0;
        }
      }
    }
    if (outstanding) leftovers.push_back(owed);
    leftovers.push_back(current);
    t_armed = false;
  });

  std::thread loader([&] {
    for (int i = 1; i <= kObjects; ++i) {
      release(h.publish(new Obj(i)));
      release(h.collect());
      if (i % 7 == 0) std::this_thread::yield();
    }
    loaderDone.store(true);
  });

  loader.join();
  // Let the audio thread take what is left of the last publications, then stop it.
  for (int spins = 0; spins < 2000; ++spins) std::this_thread::yield();
  stop.store(true, std::memory_order_release);
  audio.join();

  release(h.withdraw());
  release(h.collect());
  for (Obj* o : leftovers) release(o);

  int doubleFreed = 0, never = 0;
  for (int i = 1; i <= kObjects; ++i) {
    if (g_freed[i].load() > 1) ++doubleFreed;
    if (g_freed[i].load() == 0) ++never;
  }
  std::printf("  takes=%ld refusedWhileHeld=%ld\n", takes, refusedWhileHeld);
  check(takes > 0, "the audio thread took objects");
  check(g_live.load() == 0, "every object was freed (live counter 0)");
  check(doubleFreed == 0 && never == 0, "no id freed twice, none leaked");
  check(increasing, "the audio thread saw ids in increasing order");
  check(takenWhileHeld == 0 && refusedWhileHeld > 0, "take() returned null while a reservation was held");
  check(g_audioAllocs.load() == 0, "the audio-side loop allocated nothing");
  std::printf("handover: %s\n", g_failed ? "FAIL" : "ok");
  return g_failed ? 1 : 0;
}
