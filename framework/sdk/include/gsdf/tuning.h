// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: numbers worth tuning by ear, in one table of constants.
//
// A plugin keeps the numbers it tunes by ear (a duck's release, a tilt, a drive) in ONE table in plugin.cpp,
// one row per line, and reads them through one member:
//
//     static constexpr gsdf::TuningValue kTuning[] = {
//         {"duck_release_ms", 120.0f, 10.0f, 1000.0f, "ms"},
//         {"tilt", 0.0f, -1.0f, 1.0f, ""},
//     };
//     gsdf::Tuning<std::size(kTuning)> tuning_{kTuning};     // a member of the plugin
//     // prepare():  tuning_.prepare(sampleRate);
//     // per block:  tuning_.advance(numSamples);  then  tuning_[0], tuning_[1] ...
//
// A row is {name, value, min, max, unit}; names are [a-z][a-z0-9_]*. `value` is what the plugin plays.
//
// Tuning is manual: to try a new value, edit its row in the table, rebuild, and listen. operator[] returns the
// table's value in a constant expression; prepare() and advance() do nothing (they stay so a plugin's calls compile
// unchanged). No file, no reader, no thread, no string. `min`, `max` and `unit` document the range worth trying.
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

/** What a plugin declares: gsdf::Tuning<std::size(kTuning)> tuning_{kTuning}; */
template <size_t N>
using Tuning = TuningConst<N>;

}  // namespace gsdf
