// SPDX-License-Identifier: Apache-2.0
// A module that does what a plugin with a licence does when it is created: it
// starts the one background check. For license_unload_test.cpp.
#include <gsdf/license_slot.h>

#include <chrono>

#if defined(_WIN32)
#define FIXTURE_EXPORT extern "C" __declspec(dllexport)
#else
#define FIXTURE_EXPORT extern "C" __attribute__((visibility("default")))
#endif

namespace {
struct Slow final : gsdf::LicenseSlot {
  int milliseconds = 0;
  std::atomic<int>* answered = nullptr;
  gsdf::LicenseAnswer check() override {
    std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
    answered->fetch_add(1);
    return {gsdf::LicenseStatus::Licensed, "a text long enough that it takes memory of its own"};
  }
};
Slow& slot() {
  static Slow* one = new Slow; // it has to outlive the check
  return *one;
}
} // namespace

/** answered: counted up when a check is over. It belongs to the test, which is
 *  still there when this module is not. */
FIXTURE_EXPORT void gsdf_start_check(int milliseconds, std::atomic<int>* answered) {
  slot().milliseconds = milliseconds;
  slot().answered = answered;
  gsdf::LicenseCache::get().startOnce(slot());
}
