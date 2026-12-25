// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: the licensing slot: where a plugin asks "may this run in full?" without ever making the audio
// thread (or the editor) wait for the answer.
//
// The answer is read ONCE per process, on a background thread, and cached. status() is a single
// atomic load; applyAudioHook() is lock-free and allocation-free. The only implementation in the
// SDK is FreeLicense: it always says Licensed and does no I/O, no network, nothing else.
// A private implementation lives outside the SDK and plugs into the same slot by registering itself
// (registerLicenseSlot) from a static initialiser in its own source file; nothing in the SDK names it.
// A plugin that never includes this header is untouched.
//
// Header-only.
#pragma once

#include <gsdf/audio.h>

#include <atomic>
#include <string>
#include <thread>

#if defined(_WIN32) && !defined(_MSC_VER)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace gsdf {

enum class LicenseStatus : int { Unknown = 0, Licensed, Demo, CheckInOverdue, Expired };

struct LicenseAnswer {
  LicenseStatus status = LicenseStatus::Unknown;
  std::string howToFix;  ///< what the user should do about it; empty = nothing to say
};

/// What a licence implementation provides.
class LicenseSlot {
public:
  virtual ~LicenseSlot() = default;

  /// Background thread ONLY, once per process. May block or do I/O (in a private layer).
  virtual LicenseAnswer check() = 0;

  /// True when this slot wants to touch the audio (for example a demo's periodic silence).
  virtual bool hasAudioHook() const { return false; }

  /// AUDIO THREAD. Called with the cached status once it is known. CONTRACT: real-time safe, so no
  /// allocation, lock, file or network call, and nothing that can wait.
  virtual void audioHook(AudioBlock<float>& /*io*/, LicenseStatus /*status*/) noexcept {}
};

/// The free default: every plugin built from this repository is licensed. No I/O, no network.
class FreeLicense final : public LicenseSlot {
public:
  LicenseAnswer check() override { return {LicenseStatus::Licensed, std::string()}; }
};

/// Registers the slot licenseSlot() returns. The first registration wins (one atomic compare-exchange);
/// false once a slot is registered. Call it from a static initialiser, before a plugin is created.
/// The slot must stay alive for the rest of the process.
namespace detail {
inline std::atomic<LicenseSlot*>& registeredLicenseSlot() {
  static std::atomic<LicenseSlot*> slot{nullptr};
  return slot;
}
}  // namespace detail

inline bool registerLicenseSlot(LicenseSlot& slot) {
  LicenseSlot* expected = nullptr;
  return detail::registeredLicenseSlot().compare_exchange_strong(expected, &slot, std::memory_order_acq_rel);
}

/// The registered slot, else one process-wide FreeLicense.
inline LicenseSlot& licenseSlot() {
  if (LicenseSlot* s = detail::registeredLicenseSlot().load(std::memory_order_acquire)) return *s;
  static FreeLicense free;
  return free;
}

/// One per process. The slot passed to startOnce() must stay alive for the rest of the process (a
/// static or a leaked object): the audio hook keeps using it.
///
/// A private slot's check() must bound its own waiting (a timeout on any network call): on a Mac and
/// on Linux the destructor joins the thread, so unloading the plugin library waits for check() to
/// return. On Windows it is the other way round: the library stays until check() has returned (built
/// with another compiler than Microsoft's: until the process ends), and whoever unloaded it goes on.
class LicenseCache {
public:
  static LicenseCache& get() {
    static LicenseCache cache;  // destroyed at library unload / process exit: see the destructor
    return cache;
  }

  /// The first call stores the slot and starts the one background check; every later call returns
  /// at once. Never waits for the answer. Lock-free: one atomic compare-exchange decides.
  void startOnce(LicenseSlot& slot) {
    bool expected = false;
    if (!started_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) return;
    slot_.store(&slot, std::memory_order_release);
#if defined(_WIN32) && !defined(_MSC_VER)
    // Microsoft's runtime has every thread hold the library its code is in. Others don't, and
    // nothing could be waited for in the destructor (see there): so the library stays.
    HMODULE here = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                       reinterpret_cast<LPCWSTR>(&licenseSlot), &here);
#endif
    thread_ = std::thread([this, &slot] {
      LicenseAnswer a = slot.check();
      howToFix_ = std::move(a.howToFix);  // written before the release store below, read after the acquire
      status_.store((int)a.status, std::memory_order_release);
      over_.store(true, std::memory_order_release);
    });
  }

  /// Audio-thread safe: one acquire load. Unknown until the check has answered.
  LicenseStatus status() const noexcept { return (LicenseStatus)status_.load(std::memory_order_acquire); }

  /// Valid once status() is not Unknown; never changes after that.
  const std::string& howToFix() const { return howToFix_; }

  /// Audio-thread safe: if a slot with a hook is stored and the answer is known, run the hook;
  /// otherwise touch nothing.
  void applyAudioHook(AudioBlock<float>& io) noexcept {
    LicenseSlot* slot = slot_.load(std::memory_order_acquire);
    if (!slot || !slot->hasAudioHook()) return;
    const LicenseStatus s = status();
    if (s == LicenseStatus::Unknown) return;
    slot->audioHook(io, s);
  }

  LicenseCache(const LicenseCache&) = delete;
  LicenseCache& operator=(const LicenseCache&) = delete;

  ~LicenseCache() {
    if (!thread_.joinable()) return;
#if defined(_WIN32)
    // The check's thread holds the plugin's library until it is over. A host that closes the plugin
    // sooner -- one that scans does -- leaves that thread as the last to let go of it, and then this
    // runs ON it: joining would be waiting for itself, which ends the host. Or the thread let go
    // first and is on its way out: that way needs the lock Windows holds while it unloads a library,
    // which is now, so joining would never return. In both cases the check is over and the thread
    // is in Windows' own code, so nothing is left to wait for.
    if (thread_.get_id() == std::this_thread::get_id() || over_.load(std::memory_order_acquire)) {
      thread_.detach();
      return;
    }
#endif
    thread_.join();
  }

private:
  LicenseCache() = default;

  std::atomic<bool> started_{false};
  std::atomic<bool> over_{false};  // the check has answered, and its thread touches nothing here any more
  std::atomic<LicenseSlot*> slot_{nullptr};
  std::atomic<int> status_{(int)LicenseStatus::Unknown};
  // The audio thread must never wait on this: a lock-free atomic is what status() relies on.
  static_assert(std::atomic<int>::is_always_lock_free, "status() must be lock-free to be audio-thread safe");
  static_assert(std::atomic<LicenseSlot*>::is_always_lock_free, "the slot pointer must be lock-free");
  std::string howToFix_;
  std::thread thread_;
};

}  // namespace gsdf
