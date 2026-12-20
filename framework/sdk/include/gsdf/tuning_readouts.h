// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: inner readouts -- named live values from the DSP, shown in a tuning build's panel.
//
// Tuning by ear goes faster when you can see what the DSP is doing while you listen: how far a ducker pulls down,
// where an envelope sits, how hot the output runs. A plugin names those values in one table, next to its tuning
// table, and writes them from process():
//
//     #include <gsdf/tuning_readouts.h>
//     static constexpr gsdf::TuningReadout kReadouts[] = {
//         {"out_peak_db", -60.0f, 6.0f, "dB"},       // {name, min, max, unit}: the panel's bar spans min..max
//     };
//     gsdf::TuningReadouts<std::size(kReadouts)> readouts_{kReadouts};   // a member of the DSP
//     // per block, on the audio thread:   readouts_.set(0, value);   or   readouts_.setDb(0, linearPeak);
//
// Names are [a-z][a-z0-9_]* like a tuning row's.
//
// A normal build (anything without GSDF_TUNING_CONTROLS): TuningReadouts is TuningReadoutsConst, an empty class whose
// set() and setDb() are empty inline functions: the call compiles to nothing (setDb's decibel conversion included),
// and nothing is stored, read or sent.
//
// A tuning build (-DGSDF_TUNING_CONTROLS=ON) of a plugin that names its tuning table (GSDF_TUNING_TABLE,
// <gsdf/tuning.h>): TuningReadouts is TuningReadoutsLive. Built inside the plugin instance's DSP (the wrapper opens
// its tuning link's scope exactly while the DSP is constructed, as for gsdf::Tuning), it takes one slot per row on the
// instance's TuningReadoutBoard; set() is one relaxed atomic store of a float into its slot -- no lock, no allocation,
// no system call, wait-free (the board static_asserts the store is lock-free). The wrapper reads the slots on the
// editor's clock (~30 Hz) and shows each one in the tuning panel (<gsdf/tuning_panel.h>): a number and a moving line
// on a web page, a line of text in the SDK-drawn editor. Built anywhere else (outside an instance, a plugin without
// GSDF_TUNING_TABLE, a board already full) it has no slots and set() does nothing.
//
// Why atomics and not a page feed (<gsdf/page_feed.h>): a readout is one float, which an atomic carries whole, so the
// feed's triple buffer and serials buy nothing; a feed also needs the DSP to own a PageFeeds, expose pageFeeds() and
// allocate at add(), and it would share the 32 feed names with the plugin's own page.
//
// [audio-thread]: set(), setDb(). [main thread, before audio runs]: construction.
#pragma once

#include <cstddef>

#include "tuning.h"

#if defined(GSDF_TUNING_CONTROLS) && GSDF_TUNING_CONTROLS
#include <atomic>
#include <limits>

#include "dsp.h"  // gainToDbFloor
#endif

namespace gsdf {

/** One readout: a live value the DSP shows in a tuning build. */
struct TuningReadout {
  const char* name;  ///< [a-z][a-z0-9_]*
  float min;         ///< the low end of the panel's bar
  float max;         ///< the high end of the panel's bar
  const char* unit;  ///< "dB", "ms", ... or ""
};

/** A normal build's readouts: nothing stored, nothing shown; every call compiles to nothing. */
template <size_t N>
class TuningReadoutsConst {
public:
  constexpr explicit TuningReadoutsConst(const TuningReadout (&)[N]) {}
  /** [audio-thread] Does nothing in a normal build. */
  void set(size_t, float) {}
  /** [audio-thread] Does nothing in a normal build (the decibels are never computed). */
  void setDb(size_t, float) {}
};

#if defined(GSDF_TUNING_CONTROLS) && GSDF_TUNING_CONTROLS

/** [tuning build] One plugin instance's readouts: a slot per readout row, filled from the audio thread and read on
 *  the editor's clock. The wrapper owns it; every TuningReadoutsLive built inside the instance's DSP takes slots. */
struct TuningReadoutBoard {
  /** The most readouts one instance shows: 32, the most named live values a plugin hands its page
   *  (PageFeeds::kMaxFeeds, <gsdf/page_feed.h>), and about what a compact panel lists in a plugin window. */
  static constexpr int kMax = 32;
  static_assert(std::atomic<float>::is_always_lock_free, "a readout store is real-time safe only if lock-free");

  /** The row each slot shows (null past count). Written while the DSP is constructed, then only read. */
  const TuningReadout* rows[kMax] = {};
  /** Each slot's newest value; NaN until the DSP first writes it. Written on the audio thread, read on the main. */
  std::atomic<float> values[kMax];
  /** Slots taken. */
  int count = 0;

  TuningReadoutBoard() {
    for (auto& v : values) v.store(std::numeric_limits<float>::quiet_NaN(), std::memory_order_relaxed);
  }
  TuningReadoutBoard(const TuningReadoutBoard&) = delete;
  TuningReadoutBoard& operator=(const TuningReadoutBoard&) = delete;

  /** [main thread, while the DSP is constructed] Takes `n` slots for `table`'s rows; the first slot's index, or -1
   *  when they do not all fit (then none is taken, and those readouts show nowhere). */
  int claim(const TuningReadout* table, size_t n) {
    if (!table || n == 0 || n > (size_t) (kMax - count)) return -1;
    const int first = count;
    for (size_t i = 0; i < n; ++i) rows[first + (int) i] = &table[i];
    count += (int) n;
    return first;
  }
};

/** [tuning build] Readouts that reach the instance's tuning panel (see the header). */
template <size_t N>
class TuningReadoutsLive {
public:
  explicit TuningReadoutsLive(const TuningReadout (&rows)[N]) {
    const TuningControlLink* link = detail::tuningLinkInConstruction();
    if (link && link->readouts) {
      const int first = link->readouts->claim(rows, N);
      if (first >= 0) slots_ = link->readouts->values + first;
    }
  }
  /** [audio-thread] Readout i shows `value` from the panel's next tick. One relaxed atomic store; an index past the
   *  table does nothing. A NaN shows as no value. */
  void set(size_t i, float value) {
    if (slots_ && i < N) slots_[i].store(value, std::memory_order_relaxed);
  }
  /** [audio-thread] Readout i shows the linear gain `gain` in decibels, floored at -100 dB (gainToDbFloor, dsp.h):
   *  for a level, a peak or a gain reduction measured as a gain. */
  void setDb(size_t i, float gain) {
    if (slots_ && i < N) slots_[i].store(gainToDbFloor(gain), std::memory_order_relaxed);
  }
  /** Whether these readouts have slots on an instance's board (false: set() does nothing). */
  bool linked() const { return slots_ != nullptr; }

private:
  std::atomic<float>* slots_ = nullptr;
};

/** What a plugin declares: gsdf::TuningReadouts<std::size(kReadouts)> readouts_{kReadouts}; */
template <size_t N>
using TuningReadouts = TuningReadoutsLive<N>;

#else

/** What a plugin declares: gsdf::TuningReadouts<std::size(kReadouts)> readouts_{kReadouts}; */
template <size_t N>
using TuningReadouts = TuningReadoutsConst<N>;

#endif

}  // namespace gsdf
