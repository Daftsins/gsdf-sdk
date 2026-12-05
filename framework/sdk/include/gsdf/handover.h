// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: a publish/retire hand-over between a loader thread and the audio thread.
//
// A loader thread builds something heavy (a sample bank, an impulse response, a patch) and the
// audio thread must start using it without allocating, locking or waiting, and the object it
// stops using must be freed somewhere that may free. Handover<T> is that exchange:
//
//     loader:  if (T* stale = h.publish(fresh)) delete stale;   // an older one never taken
//              if (T* done  = h.collect())      delete done;    // the audio thread's old one
//     audio:   if (T* fresh = h.take()) { T* old = current; current = fresh; h.retire(old); }
//
// ── The contract ─────────────────────────────────────────────────────────────
//
// Audio side (take, retire): only lock-free std::atomic<T*> / std::atomic<int> operations. No
// allocation, no lock, no wait, no system call. The class never deletes anything: the caller
// frees, because freeing may be more than `delete` (a plugin may need to stop a worker first).
//
// One pending slot and ONE retire slot. take() returns null while the retire slot is occupied or
// reserved, so a second object is never adopted before the first one's predecessor has gone back
// to the loader: the audio thread never has two objects it could not hand back. A successful
// take() reserves the slot and the audio thread must answer with retire(old), where `old` may be
// null (nothing to give back) and releases the reservation.
//
// Memory order: release on publish and retire, acquire on take and collect, so everything the
// publisher wrote into the object is visible to the thread that takes it.
#pragma once

#include <atomic>

namespace gsdf {

template <class T>
class Handover {
 public:
  static_assert(std::atomic<T*>::is_always_lock_free, "the audio side must never lock");
  static_assert(std::atomic<int>::is_always_lock_free, "the audio side must never lock");

  /** [loader-thread] Hand over the newest object. Returns an older one the audio thread never
   *  took, which the caller frees, or null. */
  T* publish(T* fresh) { return pending_.exchange(fresh, std::memory_order_acq_rel); }

  /** [loader-thread] The object the audio thread retired, or null. The caller frees it. */
  T* collect() {
    if (state_.load(std::memory_order_acquire) != kFull) return nullptr;
    T* old = retired_.exchange(nullptr, std::memory_order_acquire);
    // Free the slot only after the object is out of it: the audio thread cannot reserve it
    // (and so cannot overwrite retired_) before this store.
    state_.store(kEmpty, std::memory_order_release);
    return old;
  }

  /** [loader-thread] Take the pending object back, for teardown. Null when none waits. */
  T* withdraw() { return pending_.exchange(nullptr, std::memory_order_acq_rel); }

  /** [audio-thread] The published object, or null when none waits OR the retire slot is occupied
   *  or reserved. A non-null return reserves the slot: answer it with retire(). */
  T* take() {
    if (pending_.load(std::memory_order_relaxed) == nullptr) return nullptr;
    int expected = kEmpty;
    if (!state_.compare_exchange_strong(expected, kReserved, std::memory_order_acquire,
                                        std::memory_order_relaxed))
      return nullptr;
    T* fresh = pending_.exchange(nullptr, std::memory_order_acquire);
    if (!fresh) state_.store(kEmpty, std::memory_order_release);  // withdrawn or taken meanwhile
    return fresh;
  }

  /** [audio-thread] Fill the slot take() reserved. `old` may be null: that only releases the
   *  reservation. Call it once per successful take(). */
  void retire(T* old) {
    if (!old) {
      state_.store(kEmpty, std::memory_order_release);
      return;
    }
    retired_.store(old, std::memory_order_relaxed);
    state_.store(kFull, std::memory_order_release);
  }

 private:
  static constexpr int kEmpty = 0, kReserved = 1, kFull = 2;
  std::atomic<T*> pending_{nullptr};
  std::atomic<T*> retired_{nullptr};
  std::atomic<int> state_{kEmpty};
};

}  // namespace gsdf
