// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: numbers worth tuning by ear, in one table of constants -- and, in a tuning build, one control per row.
//
// A plugin keeps the numbers it tunes by ear (a duck's release, a tilt, a drive) in ONE table in plugin.cpp,
// one row per line, and reads them through one member:
//
//     static constexpr gsdf::TuningValue kTuning[] = {
//         {"duck_release_ms", 120.0f, 10.0f, 1000.0f, "ms"},
//         {"tilt", 0.0f, -1.0f, 1.0f, ""},
//     };
//     #define GSDF_TUNING_TABLE kTuning     // opt in to tuning controls (anywhere before <gsdf/plugin.h>)
//     gsdf::Tuning<std::size(kTuning)> tuning_{kTuning};     // a member of the plugin
//     // prepare():  tuning_.prepare(sampleRate);
//     // per block:  tuning_.advance(numSamples);  then  tuning_[0], tuning_[1] ...
//
// A row is {name, value, min, max, unit}; names are [a-z][a-z0-9_]*. `value` is what the plugin plays.
//
// A normal build (release, debug, anything without GSDF_TUNING_CONTROLS): operator[] returns the table's value in a
// constant expression; prepare() and advance() do nothing (they stay so a plugin's calls compile unchanged). No file,
// no reader, no thread, no string. `min`, `max` and `unit` document the range worth trying. GSDF_TUNING_TABLE changes
// nothing here: the plugin is the same, byte for byte, as one without the line.
//
// A tuning build (cmake -DGSDF_TUNING_CONTROLS=ON: gsdf_add_plugin defines GSDF_TUNING_CONTROLS=1 and GSDF_TUNING_DIR,
// optimised like the release, with NDEBUG as the build type says) of a plugin that names its table with
// GSDF_TUNING_TABLE: "the plugin is the bench".
//   - Every row is one more host parameter, after the plugin's own (ids GSDF_NUM_PARAMS, GSDF_NUM_PARAMS + 1, ...),
//     named "tune", a middle dot and the row's name, with the row's unit, min, max and its value as the default, in
//     every format (<gsdf/tuning_controls.h> gives the wrappers one descriptor and one count that hold both).
//   - operator[] returns that control's value for THIS instance, as the block's parameters had it when the block
//     began: the wrapper hands each Tuning built inside its DSP a link to the instance's own block snapshot (the same
//     floats the DSP's `p` points into), so a read is two loads -- no lock, no allocation, no atomic, no thread-local
//     on the audio thread. Before the instance's first set of values exists (and in a Tuning built outside a plugin
//     instance, or for another table) it returns the table's value. The DSP code does not change.
//   - Off the audio thread, a thread of the instance's own writes the current values to GSDF_TUNING_DIR/kept.txt
//     whenever they move and then settle: one row per line in the table's own syntax, ready to paste into kTuning.
//   - The plugin's window shows the rows too (the tuning panel, <gsdf/tuning_panel.h>): on a web page a small panel
//     the wrapper lays over it, one slider and number per row driving these same host parameters; in the SDK-drawn
//     editor the "tune" section of rows. Both list the DSP's inner readouts (<gsdf/tuning_readouts.h>).
// State saved by a tuning build loads in a normal build (the extra values are ignored) and the other way round (the
// missing ones play the table's values): the state blob already carries its count, and the loader shares only what
// both sides have.
//
// [audio-thread]: operator[], advance(). [any thread]: construction, prepare().
#pragma once

#include <cstddef>

namespace gsdf {

/** One row of a plugin's tuning table. */
struct TuningValue {
  const char* name;  ///< [a-z][a-z0-9_]*
  float value;       ///< what the plugin plays
  float min;         ///< the smallest value worth trying
  float max;         ///< the largest value worth trying
  const char* unit;  ///< "ms", "dB", ... or ""
};

/** The table's own values, readable in a constant expression. Holds the table's address and nothing else. */
template <size_t N>
class TuningConst {
public:
  constexpr explicit TuningConst(const TuningValue (&rows)[N]) : rows_(rows) {}
  /** [audio-thread] Row i's value. */
  constexpr float operator[](size_t i) const { return rows_[i].value; }
  /** Does nothing: kept so a plugin's prepare() call compiles unchanged. */
  void prepare(double) {}
  /** Does nothing: kept so a plugin's per-block call compiles unchanged. */
  void advance(size_t) {}

private:
  const TuningValue* rows_;
};

#if defined(GSDF_TUNING_CONTROLS) && GSDF_TUNING_CONTROLS

struct TuningReadoutBoard;  // <gsdf/tuning_readouts.h>: the instance's readouts, shown in its tuning panel

/** [tuning build] Where one plugin instance keeps the live values of its tuning table's rows. The wrapper owns it;
 *  every Tuning built from `rows` inside that instance's DSP holds its address. */
struct TuningControlLink {
  const TuningValue* rows = nullptr;  ///< the table this instance shows as controls (GSDF_TUNING_TABLE)
  /** The rows' values at the start of the block in hand, one float per row, or null until the instance has its
   *  first whole set (then the table's values play). Points into the wrapper's block snapshot; written on the main
   *  thread before processing starts, read on the audio thread. */
  const float* values = nullptr;
  /** Where the instance's readouts go (<gsdf/tuning_readouts.h>): every gsdf::TuningReadouts built while the link's
   *  scope is open takes its slots there. Null: readouts built inside this instance show nowhere. */
  TuningReadoutBoard* readouts = nullptr;
};

namespace detail {
/** The link a Tuning constructed on this thread right now binds to: set by the wrapper around the construction of
 *  its DSP, on the thread that constructs it (never the audio thread). A pointer with no destructor, so a host
 *  thread that outlives the plugin's module runs no code of ours at its exit. */
inline const TuningControlLink*& tuningLinkInConstruction() {
  static thread_local const TuningControlLink* link = nullptr;
  return link;
}
}  // namespace detail

/** [tuning build] While one of these lives, a Tuning built on this thread from `link.rows` binds to `link`. The
 *  wrapper declares one as the member just before its DSP and ends it with end() right after (TuningLinkScopeEnd);
 *  the destructor also ends it, so a DSP constructor that throws leaves nothing bound. */
class TuningLinkScope {
public:
  explicit TuningLinkScope(const TuningControlLink& link)
      : link_(&link), previous_(detail::tuningLinkInConstruction()) {
    detail::tuningLinkInConstruction() = link_;
  }
  ~TuningLinkScope() { end(); }
  void end() {
    if (detail::tuningLinkInConstruction() == link_) detail::tuningLinkInConstruction() = previous_;
  }
  TuningLinkScope(const TuningLinkScope&) = delete;
  TuningLinkScope& operator=(const TuningLinkScope&) = delete;

private:
  const TuningControlLink* link_;
  const TuningControlLink* previous_;
};

/** [tuning build] Ends a TuningLinkScope when it is constructed: the member just after the DSP. */
struct TuningLinkScopeEnd {
  explicit TuningLinkScopeEnd(TuningLinkScope& scope) { scope.end(); }
};

/** [tuning build] The table's values, live: each row reads the instance's control for it (see the header). */
template <size_t N>
class TuningControl {
public:
  explicit TuningControl(const TuningValue (&rows)[N]) : rows_(rows) {
    const TuningControlLink* link = detail::tuningLinkInConstruction();
    if (link && link->rows == rows_) link_ = link;
  }
  /** [audio-thread] Row i's value: the instance's control at the start of this block, or the table's value. */
  float operator[](size_t i) const {
    const float* live = link_ ? link_->values : nullptr;
    return live ? live[i] : rows_[i].value;
  }
  /** Does nothing: kept so a plugin's prepare() call compiles unchanged. */
  void prepare(double) {}
  /** Does nothing: the wrapper refreshes the values before every block. */
  void advance(size_t) {}
  /** Whether this Tuning reads an instance's controls (false: the table's constants). */
  bool linked() const { return link_ != nullptr; }

private:
  const TuningValue* rows_;
  const TuningControlLink* link_ = nullptr;
};

/** What a plugin declares: gsdf::Tuning<std::size(kTuning)> tuning_{kTuning}; */
template <size_t N>
using Tuning = TuningControl<N>;

#else

/** What a plugin declares: gsdf::Tuning<std::size(kTuning)> tuning_{kTuning}; */
template <size_t N>
using Tuning = TuningConst<N>;

#endif

}  // namespace gsdf
