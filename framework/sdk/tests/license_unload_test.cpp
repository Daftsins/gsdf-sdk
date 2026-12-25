// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: a plugin may be unloaded while its licence is still being checked.
//
// A host that scans does just that: it opens a plugin, reads what it is and
// closes it, all before a check has answered. On Windows the check's thread
// holds the library until it is over, so the library's statics are destroyed
// ON that thread, and LicenseCache joined it: a thread that waits for itself,
// and the host was ended. Seen in pluginval, about once in 70 openings.
//
//   license_unload_test FIXTURE     the module of license_unload_fixture.cpp
#include <atomic>
#include <chrono>
#include <cstdio>
#include <initializer_list>
#include <thread>

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

using Start = void (*)(int, std::atomic<int>*);

#if defined(_WIN32)
static void* openModule(const char* path) { return (void*) LoadLibraryA(path); }
static Start startOf(void* module) {
  return reinterpret_cast<Start>(reinterpret_cast<void*>(GetProcAddress((HMODULE) module, "gsdf_start_check")));
}
static bool closeModule(void* module) { return FreeLibrary((HMODULE) module) != 0; }
// Opened again too soon it would be the same one, whose one check is over. The path as Windows writes it
// (CTest gives one with /), or it would look gone when it is there
static bool isGone(const char* path) {
  char full[MAX_PATH];
  const DWORD n = GetFullPathNameA(path, MAX_PATH, full, nullptr);
  return n > 0 && n < MAX_PATH && GetModuleHandleA(full) == nullptr;
}
#else
static void* openModule(const char* path) { return dlopen(path, RTLD_NOW | RTLD_LOCAL); }
static Start startOf(void* module) { return reinterpret_cast<Start>(dlsym(module, "gsdf_start_check")); }
static bool closeModule(void* module) { return dlclose(module) == 0; }
static bool isGone(const char*) { return true; } // dlclose has waited for the check
#endif

#if defined(_WIN32) && !defined(_MSC_VER)
// Without Microsoft's runtime the library stays until the process ends (license_slot.h). So there is one check,
// it answers although the plugin was closed, and the process ends as it should.
static int stays(const char* path) {
  static std::atomic<int> answered{0};
  void* module = openModule(path);
  const Start start = module ? startOf(module) : nullptr;
  if (!start) return 1;
  start(50, &answered);
  bool right = closeModule(module);
  for (int waited = 0; answered.load() == 0 && waited < 5000; ++waited)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  right = right && answered.load() == 1 && !isGone(path);
  std::printf("  %-4s closed during its check, and it stays\n", right ? "ok" : "FAIL");
  if (right) std::printf("GSDF LICENSE UNLOAD PASSED\n");
  return right ? 0 : 1;
}
#endif

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  std::setvbuf(stdout, nullptr, _IONBF, 0); // what was said is there also when the process is ended
  std::printf("── a licence check, and the plugin is unloaded meanwhile ──\n");
#if defined(_WIN32) && !defined(_MSC_VER)
  return stays(argv[1]);
#endif
  static std::atomic<int> answered{0};
  int failures = 0, started = 0;
  // Over before it is closed, over at about the same time, and long after
  for (const int milliseconds : {0, 1, 5, 50}) {
    const int times = milliseconds == 50 ? 5 : 40;
    bool right = true;
    for (int i = 0; i < times; ++i) {
      void* module = openModule(argv[1]);
      const Start start = module ? startOf(module) : nullptr;
      if (!start) {
        std::printf("  FAIL the fixture does not load\n");
        return 1;
      }
#if defined(_WIN32)
      right = right && !isGone(argv[1]); // or the look below says nothing
#endif
      start(milliseconds, &answered);
      ++started;
      if (i % 2) std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
      right = closeModule(module) && right;
      // Every check gets its answer, whoever is gone: it was not cut off either
      for (int waited = 0; (answered.load() < started || !isGone(argv[1])) && waited < 5000; ++waited)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      right = right && answered.load() == started && isGone(argv[1]);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50)); // the last thread's way out
    if (!right) ++failures;
    std::printf("  %-4s a check of %d ms, opened and closed %d times\n", right ? "ok" : "FAIL", milliseconds, times);
  }
  if (failures == 0) std::printf("GSDF LICENSE UNLOAD PASSED\n");
  return failures == 0 ? 0 : 1;
}
