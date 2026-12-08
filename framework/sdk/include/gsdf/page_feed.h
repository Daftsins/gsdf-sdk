// SPDX-License-Identifier: Apache-2.0
//
// Named frames of floats from the audio thread to a plugin's page.
//
// A plugin that draws a picture per stage (a level, a curve, a handful of bands) measures it in process() and wants
// the page to have the newest numbers about thirty times a second. PageFeeds is the hand-over: the DSP declares each
// feed by name and size before it plays (add), publishes a frame from process() (publish), and the wrapper reads the
// newest whole frame on the editor's clock (latest) and sends it to the page, where `gsdf.onFeed(name, cb)` hears it.
//
// ── Two threads, no lock ────────────────────────────────────────────────────
//
// Each feed is a triple buffer: three slots, one the writer fills, one the reader holds, and one in the middle that
// carries the newest finished frame from one to the other. publish() fills its slot, then swaps it with the middle
// slot in one atomic exchange; latest() swaps the reader's slot with the middle one when a new frame is waiting.
// Neither thread ever touches the slot the other holds, so a frame is read whole or not at all, and neither waits:
// the writer is never blocked by a slow page, and a page that is slower than the audio simply gets the newest frame
// (latest wins; the older ones are dropped). A serial that counts the frames lets the reader tell a new frame from
// the one it already has.
//
// Header-only, no platform headers; a plugin includes it with <gsdf/dsp.h>.
#pragma once

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>

namespace gsdf {

class PageFeeds {
public:
  /** The most feeds one plugin declares. A six-column product, the most a page lays out at plugin density, with two
   *  rows of windows and two pictures per window is 24 feeds; rounded up to a power of two. */
  static constexpr int kMaxFeeds = 32;
  /** The most floats one frame carries: four times the 256-value spectrum frame the bridge already sends 30 times a
   *  second (`onSpectrum` in gsdf.d.ts), so a feed costs the page's tick no more than four spectra. */
  static constexpr int kMaxFloats = 1024;

  PageFeeds() = default;
  PageFeeds(const PageFeeds&) = delete;
  PageFeeds& operator=(const PageFeeds&) = delete;

  /** [main thread, before the audio runs; allocates] Declares feed `name` of `size` floats; its index, or -1 for an
   *  empty or duplicate name, a name with a character outside [a-z0-9._-] (a name goes into the page's script and a
   *  file-safe key), a size below 1 or above kMaxFloats, or a 33rd feed. */
  int add(const char* name, int size) {
    if (!name || !name[0] || size < 1 || size > kMaxFloats || count_ >= kMaxFeeds) return -1;
    for (const char* p = name; *p; ++p) {
      const char c = *p;
      const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
      if (!ok) return -1;
    }
    if (find(name) >= 0) return -1;
    Feed& f = feeds_[count_];
    f.name = name;
    f.size = size;
    f.slots.reset(new float[(size_t) size * 3u]());
    f.mid.store(kIdle | 1u, std::memory_order_relaxed);  // slot 1 in the middle, nothing waiting
    f.back = 0;
    f.front = 2;
    f.written = 0;
    f.serial[0] = f.serial[1] = f.serial[2] = 0;
    return count_++;
  }

  /** [audio-thread] Publishes `frame` (the feed's `size` floats) as the newest. Wait-free; never allocates. A
   *  non-finite value is stored as 0. An index with no feed does nothing. */
  void publish(int feed, const float* frame) {
    if (feed < 0 || feed >= count_ || !frame) return;
    Feed& f = feeds_[feed];
    float* slot = f.slots.get() + (size_t) f.back * (size_t) f.size;
    for (int i = 0; i < f.size; ++i) slot[i] = std::isfinite(frame[i]) ? frame[i] : 0.0f;
    f.serial[f.back] = ++f.written;
    // The finished slot goes to the middle, marked as waiting; what was there comes back to be filled next.
    f.back = f.mid.exchange(f.back | kFresh, std::memory_order_acq_rel) & kSlot;
  }

  /** [main thread] Copies the newest whole frame into `out` (size(feed) floats) and its serial into `serial` (it
   *  grows by one per published frame, so a reader that sees the same serial has seen this frame). False when the
   *  feed does not exist or nothing was published yet. */
  bool latest(int feed, float* out, uint64_t* serial) const {
    if (feed < 0 || feed >= count_ || !out) return false;
    const Feed& f = feeds_[feed];
    if (f.mid.load(std::memory_order_acquire) & kFresh)
      f.front = f.mid.exchange(f.front | kIdle, std::memory_order_acq_rel) & kSlot;
    if (f.serial[f.front] == 0) return false;
    std::memcpy(out, f.slots.get() + (size_t) f.front * (size_t) f.size, (size_t) f.size * sizeof(float));
    if (serial) *serial = f.serial[f.front];
    return true;
  }

  int count() const { return count_; }
  /** The feed's name; null for an index with no feed. */
  const char* name(int i) const { return i >= 0 && i < count_ ? feeds_[i].name.c_str() : nullptr; }
  /** The floats in one frame of the feed; 0 for an index with no feed. */
  int size(int i) const { return i >= 0 && i < count_ ? feeds_[i].size : 0; }
  /** The index of the feed called `name`, or -1. */
  int find(const char* name) const {
    if (!name) return -1;
    for (int i = 0; i < count_; ++i)
      if (feeds_[i].name == name) return i;
    return -1;
  }

private:
  // The middle word: the slot number in the low two bits, kFresh set when it holds a frame the reader has not taken.
  static constexpr uint32_t kSlot = 3u, kFresh = 4u, kIdle = 0u;

  struct Feed {
    std::string name;
    int size = 0;
    std::unique_ptr<float[]> slots;       // three frames, back to back
    mutable std::atomic<uint32_t> mid{kIdle};  // the middle slot and whether it is fresh (the reader swaps it too)
    uint64_t serial[3] = {0, 0, 0};       // the serial of the frame in each slot, written before the slot is handed on
    uint32_t back = 0;                    // the writer's slot (audio thread only)
    uint64_t written = 0;                 // frames published so far (audio thread only)
    mutable uint32_t front = 2;           // the reader's slot (main thread only)
  };

  static_assert(std::atomic<uint32_t>::is_always_lock_free, "publish() is wait-free only with a lock-free exchange");

  Feed feeds_[kMaxFeeds];
  int count_ = 0;
};

}  // namespace gsdf
