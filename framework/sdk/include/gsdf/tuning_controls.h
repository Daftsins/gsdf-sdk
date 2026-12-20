// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: tuning controls -- a plugin's tuning table as host parameters, in a tuning build.
//
// Read <gsdf/tuning.h> first: it says what a tuning build is and how a plugin opts in (GSDF_TUNING_TABLE). This file
// has two parts.
//
// 1. kept.txt, for any code (no plugin macros needed): keptTuningText() writes the rows of a table with new values in
//    the table's own C++ row syntax, each value printed so it reads back as the same float; KeptTuningWriter is the
//    thread that writes them to <dir>/kept.txt (a temporary and a rename) whenever they move and then settle.
//
// 2. The wrapper's part, compiled only in a tuning build of a plugin that names its table (GSDF_TUNING_CONTROLS=1,
//    GSDF_TUNING_TABLE, GSDF_NUM_PARAMS, kDesc), and included by clap_wrapper.h before any of its code. It builds ONE
//    descriptor holding the plugin's own parameters and then one per row (id "tune_<name>", label "tune" + a middle
//    dot + name, the row's unit, min, max, and its value as the default, group "tune", automatable, not modulatable),
//    and then redefines the two names every format sizes and walks parameters by:
//        GSDF_NUM_PARAMS  ->  the plugin's own count + the rows
//        kDesc            ->  that descriptor
//    so the CLAP wrapper and every format adapting it (VST3, AU, AUv3, LV2, AAX, the standalone) list, save, restore,
//    automate and hand the DSP the extra values without a line of their own, and no format can be left out. The DSP
//    was compiled above the redefinition: its `p` still has the plugin's own parameters first, in their order, and
//    the rows' values follow them in the same array (that is what the Tuning link points at).
//    It also redefines bridgeScript, the script every webview injects before the plugin's page, to the same script
//    with the tuning panel after it (<gsdf/tuning_panel.h>), so every format's page and the standalone's show the
//    panel, and none can be left out.
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "tuning.h"
#include "user_settings.h"  // detail::writeFileAtomically

namespace gsdf {
namespace tuningctl {

/** How often the kept.txt writer looks at the values: 100 ms, the same order as a host's control refresh (an editor
 *  timer runs at ~33 ms) and far below the time a person takes to stop moving a control and ask for it to be kept. */
constexpr int kKeptPollMs = 100;
/** How long the values must stay unchanged before kept.txt is written: 500 ms. A drag or a host's automation sends a
 *  new value at least every poll while it moves, so one move is one write, after it ends; and half a second is well
 *  inside the time between letting go of a control and saying "keep them". The writer also writes a pending change
 *  when the instance closes. */
constexpr int kKeptSettleMs = 500;

/** `v` as a C++ float literal that reads back (strtof, or the compiler) as exactly `v`: the fewest decimals that do,
 *  e.g. 120.0f, 0.1f, -2.5f; outside [1e-4, 1e7) the fewest significant digits in exponent form (1e-05f). A float
 *  needs at most 9 significant digits to round-trip, so 9 is where the search ends. */
inline std::string floatLiteral(float v) {
  char buf[64];
  if (!(v == v)) return "0.0f";  // a value is clamped before it gets here; a NaN is not a number to keep
  const float mag = v < 0.0f ? -v : v;
  bool found = false;
  // 1e-4 .. 1e7: plain decimals stay short there (at most 4 leading zeros, at most 8 integer digits).
  if (mag == 0.0f || (mag >= 1e-4f && mag < 1e7f)) {
    for (int decimals = 0; decimals <= 20 && !found; ++decimals) {
      std::snprintf(buf, sizeof(buf), "%.*f", decimals, (double) v);
      found = std::strtof(buf, nullptr) == v;
    }
  }
  for (int digits = 1; digits <= 9 && !found; ++digits) {
    std::snprintf(buf, sizeof(buf), "%.*g", digits, (double) v);
    found = std::strtof(buf, nullptr) == v;
  }
  if (!found) std::snprintf(buf, sizeof(buf), "%.9g", (double) v);
  std::string s(buf);
  if (s.find_first_of(".eE") == std::string::npos) s += ".0";
  return s + "f";
}

/** One table row with `value` in its place, in the table's own syntax, indented as a row inside the table:
 *      {"duck_release_ms", 250.0f, 10.0f, 1000.0f, "ms"},                                                          */
inline std::string keptRowText(const TuningValue& row, float value) {
  std::string s = "    {\"";
  s += row.name ? row.name : "";
  s += "\", " + floatLiteral(value) + ", " + floatLiteral(row.min) + ", " + floatLiteral(row.max) + ", \"";
  s += row.unit ? row.unit : "";
  s += "\"},\n";
  return s;
}

/** `when` as local "YYYY-MM-DD HH:MM:SS". */
inline std::string localTimeText(std::time_t when) {
  std::tm tm{};
#if defined(_WIN32)
  localtime_s(&tm, &when);
#else
  localtime_r(&when, &tm);
#endif
  char buf[32];
  std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm);
  return buf;
}

/** The whole of kept.txt: a comment line naming the plugin, its version, the table and the date, then one row per
 *  line, in the table's order, with `values[i]` as row i's value. */
inline std::string keptTuningText(const char* plugin, const char* version, const char* table, const TuningValue* rows,
                                  const float* values, size_t n, std::time_t when) {
  std::string s = "// ";
  s += plugin ? plugin : "";
  if (version && version[0]) s += std::string(" ") + version;
  s += ", tuning controls kept " + localTimeText(when) + ": the rows of ";
  s += table && table[0] ? table : "the tuning table";
  s += ", in its order\n";
  for (size_t i = 0; i < n; ++i) s += keptRowText(rows[i], values[i]);
  return s;
}

/** [main thread] Writes the values of one plugin instance's tuning controls to <dir>/kept.txt from a thread of its
 *  own, never the audio thread: it looks every kKeptPollMs, and writes once the values differ from what it last wrote
 *  and have not moved for kKeptSettleMs; at destruction it writes a change still waiting. Before arm() it writes
 *  nothing (the instance's values are not real yet: a host fills them after construction); from arm() on, what it
 *  compares against is the table, so a session restored with moved controls is written too. */
class KeptTuningWriter {
public:
  /** Fills `out` with the n current values; called on the writer's thread. */
  using Read = std::function<void(float* out)>;

  KeptTuningWriter(std::string dir, std::string plugin, std::string version, std::string table,
                   const TuningValue* rows, size_t n, Read read)
      : dir_(std::move(dir)), plugin_(std::move(plugin)), version_(std::move(version)), table_(std::move(table)),
        rows_(rows), n_(n), read_(std::move(read)), written_(n), seen_(n), now_(n) {
    for (size_t i = 0; i < n_; ++i) written_[i] = seen_[i] = rows_[i].value;
    thread_ = std::thread([this] { run(); });
  }

  ~KeptTuningWriter() {
    {
      std::lock_guard<std::mutex> lock(m_);
      stop_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
    // The last move, if it had not settled yet: closing the plugin is as settled as it gets.
    if (armed_.load(std::memory_order_acquire)) {
      read_(now_.data());
      if (now_ != written_) write(now_);
    }
  }

  /** [any thread, real-time safe] The values are the instance's own from now on. */
  void arm() noexcept { armed_.store(true, std::memory_order_release); }

  /** The file this writer writes. */
  std::string path() const { return dir_ + "/kept.txt"; }

  KeptTuningWriter(const KeptTuningWriter&) = delete;
  KeptTuningWriter& operator=(const KeptTuningWriter&) = delete;

private:
  void run() {
    using Clock = std::chrono::steady_clock;
    Clock::time_point lastMove = Clock::now();
    std::unique_lock<std::mutex> lock(m_);
    while (!stop_) {
      cv_.wait_for(lock, std::chrono::milliseconds(kKeptPollMs), [this] { return stop_; });
      if (stop_ || !armed_.load(std::memory_order_acquire)) continue;
      read_(now_.data());
      const Clock::time_point t = Clock::now();
      if (now_ != seen_) {
        seen_ = now_;
        lastMove = t;
        continue;
      }
      if (seen_ != written_ && t - lastMove >= std::chrono::milliseconds(kKeptSettleMs)) write(seen_);
    }
  }

  void write(const std::vector<float>& values) {
    const std::string text = keptTuningText(plugin_.c_str(), version_.c_str(), table_.c_str(), rows_, values.data(),
                                            n_, std::time(nullptr));
    // Remembered either way: a folder that cannot be written is not retried every poll; the next move tries again.
    written_ = values;
    detail::writeFileAtomically(path(), std::vector<uint8_t>(text.begin(), text.end()));
  }

  std::string dir_, plugin_, version_, table_;
  const TuningValue* rows_;
  size_t n_;
  Read read_;
  std::vector<float> written_, seen_, now_;
  std::mutex m_;
  std::condition_variable cv_;
  bool stop_ = false;
  std::atomic<bool> armed_{false};
  std::thread thread_;  // last: started once everything it reads exists
};

}  // namespace tuningctl
}  // namespace gsdf

// ── 2. The wrapper's part ────────────────────────────────────────────────────
#if defined(GSDF_TUNING_CONTROLS) && GSDF_TUNING_CONTROLS && defined(GSDF_TUNING_TABLE) && \
    defined(GSDF_NUM_PARAMS) && !defined(GSDF_TUNING_CONTROLS_ACTIVE)
#define GSDF_TUNING_CONTROLS_ACTIVE 1

#ifndef GSDF_TUNING_DIR
#error "A tuning build needs GSDF_TUNING_DIR, the folder kept.txt is written to (gsdf_add_plugin defines it)"
#endif

#define GSDF_TUNING_STRINGIZE_(x) #x
#define GSDF_TUNING_STRINGIZE(x) GSDF_TUNING_STRINGIZE_(x)

namespace gsdf {
namespace tuningctl {

/** The plugin's own parameter count, as it defined GSDF_NUM_PARAMS. */
constexpr int kOwnParams = GSDF_NUM_PARAMS;
/** Rows in the plugin's tuning table: one control each. */
constexpr int kRows = (int) (sizeof(GSDF_TUNING_TABLE) / sizeof(GSDF_TUNING_TABLE[0]));
/** Every parameter a host sees: the plugin's own, then the rows. */
constexpr int kAllParams = kOwnParams + kRows;
static_assert(kRows > 0, "GSDF_TUNING_TABLE names an empty table");
static_assert(kAllParams <= kMaxParams, "the plugin's parameters and its tuning rows exceed what state carries");
/** The table's name as the plugin wrote it, for kept.txt's header. */
constexpr const char* kTableName = GSDF_TUNING_STRINGIZE(GSDF_TUNING_TABLE);

/** The descriptor of the tuning build: the plugin's own, with the parameter table extended. Built once, when the
 *  module loads, from the plugin's kDesc (constant-initialized, so already there) and its tuning table. */
struct Controls {
  /** An id ("tune_" + name) and a label ("tune" + a middle dot + name) per row. 128 bytes: a row name is a C
   *  identifier a person typed; a longer one is cut, and a cut that makes two ids equal is what descriptorProblem
   *  (run by the real-time audit) reports as "a duplicate parameter id". */
  static constexpr size_t kTextCap = 128;
  ParamInfo params[kAllParams > 0 ? kAllParams : 1];
  char ids[kRows][kTextCap];
  char labels[kRows][kTextCap];
  PluginDescriptor desc;

  Controls() : desc(::kDesc) {
    for (int i = 0; i < kOwnParams && i < ::kDesc.numParams; ++i) params[i] = ::kDesc.params[i];
    for (int r = 0; r < kRows; ++r) {
      const TuningValue& row = GSDF_TUNING_TABLE[r];
      const char* name = row.name ? row.name : "";
      std::snprintf(ids[r], kTextCap, "tune_%s", name);
      // "\xC2\xB7" is U+00B7 MIDDLE DOT in UTF-8, written as bytes so no compiler's source charset can change it.
      std::snprintf(labels[r], kTextCap, "tune \xC2\xB7 %s", name);
      ParamInfo& p = params[kOwnParams + r];
      p = ParamInfo{};
      p.id = ids[r];
      p.label = labels[r];
      p.unit = row.unit ? row.unit : "";
      p.minValue = row.min;
      p.maxValue = row.max;
      p.defaultValue = row.value;
      p.stepCount = 0;
      p.group = "tune";
      p.automatable = true;
      p.modulatable = false;
      p.modulatablePerNote = false;
    }
    desc.params = params;
    desc.numParams = kAllParams;
  }
  Controls(const Controls&) = delete;
  Controls& operator=(const Controls&) = delete;
};

/** The tuning build's descriptor, in this translation unit (the one that includes the wrapper). */
static const Controls controls;

}  // namespace tuningctl
}  // namespace gsdf

#include "tuning_panel.h"

namespace gsdf {
/** [main-thread] The bridge script with the tuning panel after it: what bridgeScript means from here on. The panel
 *  shows the rows as the host parameters after the plugin's own (<gsdf/tuning_panel.h>). */
inline std::string bridgeScriptWithTuningPanel(const PluginDescriptor& desc, const float* values = nullptr) {
  return bridgeScript(desc, values) +
         tuningctl::panelScript(GSDF_TUNING_TABLE, (size_t) tuningctl::kRows, tuningctl::kOwnParams);
}
}  // namespace gsdf

// From here on, every format reads the tuning build's count and descriptor, and injects the panel with its bridge.
#undef GSDF_NUM_PARAMS
#define GSDF_NUM_PARAMS (::gsdf::tuningctl::kAllParams)
#define kDesc (::gsdf::tuningctl::controls.desc)
#define bridgeScript(...) bridgeScriptWithTuningPanel(__VA_ARGS__)

#endif  // the wrapper's part
