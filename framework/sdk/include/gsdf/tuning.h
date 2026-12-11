// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: numbers worth tuning by ear, in one table, live in a dev build and a constant in a release.
//
// A plugin keeps the numbers it wants to tune (a duck's release, a tilt, a drive) in ONE table in plugin.cpp,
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
// A row is {name, value, min, max, unit}; names are [a-z][a-z0-9_]*. `value` is what a release plays.
//
// ── The two builds ───────────────────────────────────────────────────────────
//
// Release (GSDF_TUNING_FILE is not defined): gsdf::Tuning<N> IS TuningConst<N>. operator[] returns the table's
// value in a constant expression; prepare() and advance() do nothing. No path, no reader, no thread, no string.
//
// Dev (the CMake option GSDF_TUNING=ON makes gsdf_add_plugin define GSDF_TUNING_FILE as the path of the
// plugin's tuning file): gsdf::Tuning<N> IS TuningLive<N>. It reads that file when the plugin is constructed (the
// first block already plays the file's values), looks at it again every kTuningWatchMs on a thread of its own, and
// hands each good set to the audio thread through gsdf::Handover. A broken file, a name that is not in the table
// or a value outside its [min, max] is REFUSED: the message names the line and the value, goes to stderr and to the
// status file beside the tuning file, and the previous values keep playing. Every value glides to a new one with a
// kTuningSmoothMs time constant, so a change is never a click.
//
// The file is JSON with comments (parseCommentedJson): {"duck_release_ms": 300}. A value the file does not name
// plays its table value.
//
// The status file (status.txt in the tuning file's folder, written atomically when what the reader sees changes):
//     gsdf-tuning-reader/1
//     loaded <hash> <ISO time>
//   or  refused <hash> <ISO time>: <error>; still playing the previous values
//   or  no file <ISO time>: defaults playing
// <hash> is the FNV-1a 64-bit hash of the file's bytes, 16 lowercase hex digits (offset basis 0xcbf29ce484222325,
// prime 0x100000001b3, the published FNV parameters), so a tool that wrote the file can tell the plugin heard it.
//
// ── Threads ──────────────────────────────────────────────────────────────────
//
// [audio-thread]: advance(), operator[]. No allocation, lock, file call or std::string.
// [loader-thread]: the watch thread (file, parse, new/delete of the snapshots).
// [any thread, not while audio runs]: construction, prepare(), destruction.
#pragma once

#include <gsdf/dsp.h>
#include <gsdf/handover.h>
#include <gsdf/json.h>
#include <gsdf/path_io.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

namespace gsdf {

/** How often the dev reader looks at the file, in milliseconds. Derived from REQ-58's 500 ms budget (a change
 *  must be heard within it): 100 ms watch + 186 ms (the largest host block in tests/thresholds.json, 8192 frames,
 *  at its lowest rate, 44.1 kHz) + 30 ms (3 time constants of the glide, 95 %) = 316 ms, which leaves 184 ms
 *  for the write, the read and the parse. */
constexpr int kTuningWatchMs = 100;

/** The glide of every tuning value, in milliseconds (a one-pole time constant). The SDK's click-free control
 *  change length: `ramp_ms` 10 in tests/thresholds.json, the 10 ms ramp of gsdf::GainT (shaping.h). */
constexpr double kTuningSmoothMs = 10.0;

/** One row of a plugin's tuning table. */
struct TuningValue {
  const char* name;  ///< [a-z][a-z0-9_]*; the key in the tuning file
  float value;       ///< what a release plays, and what the dev build plays when the file does not name it
  float min;         ///< the smallest value the file may give
  float max;         ///< the largest value the file may give
  const char* unit;  ///< "ms", "dB", ... or "" : only for messages
};

namespace tuning_detail {

inline std::string number(double v) {
  char b[40];
  std::snprintf(b, sizeof b, "%g", v);
  return b;
}

/** FNV-1a, 64 bit, of `bytes`, as 16 lowercase hex digits. */
inline std::string fnv1a64(const std::string& bytes) {
  std::uint64_t h = 0xcbf29ce484222325ULL;  // FNV-1a 64-bit offset basis (published FNV parameter)
  for (unsigned char c : bytes) {
    h ^= c;
    h *= 0x100000001b3ULL;  // FNV 64-bit prime (published FNV parameter)
  }
  char b[20];
  std::snprintf(b, sizeof b, "%016llx", (unsigned long long) h);
  return b;
}

inline std::string isoNow() {
  const std::time_t t = std::time(nullptr);
  std::tm tmv{};
#if defined(_WIN32)
  gmtime_s(&tmv, &t);
#else
  gmtime_r(&t, &tmv);
#endif
  char b[32];
  std::strftime(b, sizeof b, "%Y-%m-%dT%H:%M:%SZ", &tmv);
  return b;
}

}  // namespace tuning_detail

/** [loader-thread, pure] Read a tuning file's text against a table. `out` holds n floats: the values to keep for
 *  names the text does not mention. On success true, `out` has the file's values. On any problem false,
 *  `*error` = "line N: <name>: <plain words, with the range and unit>" (for a file that is not JSON, the parser's
 *  own "line N: ..."), and `out` is untouched. Of several problems the one on the earliest line is named. */
inline bool readTuningText(const std::string& text, const TuningValue* rows, size_t n, float* out,
                           std::string* error) {
  auto fail = [&](const std::string& msg) {
    if (error) *error = msg;
    return false;
  };
  const CommentedJson j = parseCommentedJson(text);
  if (!j.ok) return fail(j.error);
  if (!j.root.isObject()) return fail("line 1: the file must be one { } with a value per name");

  std::vector<float> v(out, out + n);
  int badLine = 0;
  std::string badMsg;
  auto note = [&](int line, const std::string& msg) {
    if (badLine == 0 || line < badLine) {
      badLine = line;
      badMsg = msg;
    }
  };
  for (const auto& kv : j.root.members()) {
    const std::string& key = kv.first;
    std::string ptr = "/";
    for (char c : key) {  // JSON pointer escapes, as lineOf's keys use them
      if (c == '~') ptr += "~0";
      else if (c == '/') ptr += "~1";
      else ptr += c;
    }
    const auto at = j.lineOf.find(ptr);
    const int line = at == j.lineOf.end() ? 1 : at->second;
    const std::string where = "line " + std::to_string(line) + ": " + key + ": ";
    size_t i = 0;
    while (i < n && key != rows[i].name) ++i;
    if (i == n) {
      std::string names;
      for (size_t r = 0; r < n; ++r) names += (r ? ", " : "") + std::string(rows[r].name);
      note(line, where + "no such tuning value; the names are " + names);
      continue;
    }
    if (!kv.second.isNumber()) {
      note(line, where + "must be a number");
      continue;
    }
    const double d = kv.second.asNumber();
    const std::string unit = rows[i].unit && rows[i].unit[0] ? std::string(" ") + rows[i].unit : "";
    // The range is compared as floats, the type of the rows' ends and of what the plugin plays: a file that names
    // an end as a decimal ("0.1") is that end, though the double 0.1 is below the float 0.1f (0.100000001...).
    if (!std::isfinite(d) || (float) d < rows[i].min || (float) d > rows[i].max) {
      note(line, where + tuning_detail::number(d) + " is outside " + tuning_detail::number(rows[i].min) + " to " +
                     tuning_detail::number(rows[i].max) + unit);
      continue;
    }
    v[i] = (float) d;
  }
  if (badLine) return fail(badMsg);
  for (size_t i = 0; i < n; ++i) out[i] = v[i];
  return true;
}

/** The release form: the table's own values, readable in a constant expression. Holds the table's address and
 *  nothing else. */
template <size_t N>
class TuningConst {
public:
  constexpr explicit TuningConst(const TuningValue (&rows)[N]) : rows_(rows) {}
  /** [audio-thread] Row i's value. */
  constexpr float operator[](size_t i) const { return rows_[i].value; }
  void prepare(double) {}
  void advance(size_t) {}

private:
  const TuningValue* rows_;
};

/** The dev form: the table's values overridden by a tuning file that is watched while the plugin runs. */
template <size_t N>
class TuningLive {
public:
  /** [any thread] Reads `path` once (the first block plays its values), then watches it. A missing file is all
   *  table values. `path` is UTF-8. */
  TuningLive(const TuningValue (&rows)[N], const char* path) : rows_(rows), path_(path ? path : "") {
    const size_t cut = path_.find_last_of("/\\");
    folder_ = cut == std::string::npos ? std::string() : path_.substr(0, cut + 1);
    char tmp[40];
    std::snprintf(tmp, sizeof tmp, ".%llx.tmp", (unsigned long long) (std::uintptr_t) this);
    statusTmp_ = folder_ + "status.txt" + tmp;
    for (size_t i = 0; i < N; ++i) good_[i] = target_[i] = z_[i] = rows_[i].value;
    poll(true);
    for (size_t i = 0; i < N; ++i) z_[i] = target_[i] = good_[i];
    thread_ = std::thread([this] { watch(); });
  }

  TuningLive(const TuningLive&) = delete;
  TuningLive& operator=(const TuningLive&) = delete;

  /** [any thread, audio stopped] Stops the watch, frees every snapshot. */
  ~TuningLive() {
    {
      std::lock_guard<std::mutex> lk(m_);
      stop_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
    delete handover_.withdraw();
    delete handover_.collect();
    delete current_;
  }

  /** [not audio-thread] The glide's rate: time constant kTuningSmoothMs at `rate` Hz. Snaps every value to its
   *  current target. Call it from the plugin's prepare(), before the first advance(). */
  void prepare(double rate) {
    // SmoothT owns the definition of a time constant (and its guard for a nonsense rate); its pole is read back
    // from one step: next(1) from 0 is 1 - a.
    SmoothT<double> s;
    s.setup(rate, kTuningSmoothMs);
    s.snap(0.0);
    pole_ = 1.0 - s.next(1.0);
    for (size_t i = 0; i < N; ++i) z_[i] = target_[i];
  }

  /** [audio-thread] Take a newly published set, if any, and move every value `n` samples toward its target:
   *  z = t + a^n (z - t), the curve n one-pole steps make, so a block of any size glides alike. */
  void advance(size_t n) {
    if (Snapshot* fresh = handover_.take()) {
      for (size_t i = 0; i < N; ++i) target_[i] = fresh->v[i];
      handover_.retire(current_);  // null the first time: it only releases the reservation
      current_ = fresh;
    }
    const double k = std::pow(pole_, (double) n);
    for (size_t i = 0; i < N; ++i) z_[i] = target_[i] + k * (z_[i] - target_[i]);
  }

  /** [audio-thread] Row i's current (smoothed) value. */
  float operator[](size_t i) const { return (float) z_[i]; }

  /** [loader-thread, for tests] What the reader last saw, as the status file's second line (no newline). */
  std::string status() const {
    std::lock_guard<std::mutex> lk(m_);
    return status_;
  }

private:
  struct Snapshot {
    float v[N];
    Snapshot() {
#ifdef GSDF_TUNING_SNAPSHOT_HOOK
      GSDF_TUNING_SNAPSHOT_HOOK(1);
#endif
    }
    ~Snapshot() {
#ifdef GSDF_TUNING_SNAPSHOT_HOOK
      GSDF_TUNING_SNAPSHOT_HOOK(-1);
#endif
    }
  };

  bool readFile(std::string* bytes) const {
    std::FILE* f = pathio::open(path_.c_str(), "rb");
    if (!f) return false;
    char buf[4096];
    size_t got;
    while ((got = std::fread(buf, 1, sizeof buf, f)) > 0) bytes->append(buf, got);
    std::fclose(f);
    return true;
  }

  void writeStatus(const std::string& line) {
    // The file first, then status(): whoever sees status() change finds the file already written.
    writeStatusFile(line);
    std::lock_guard<std::mutex> lk(m_);
    status_ = line;
  }

  void writeStatusFile(const std::string& line) {
    if (folder_.empty()) return;
    std::FILE* f = pathio::open(statusTmp_.c_str(), "wb");
    if (!f) return;  // the folder is not there: the status stays in status()
    const std::string text = std::string("gsdf-tuning-reader/1\n") + line + "\n";
    const bool wrote = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    std::fclose(f);
    const std::string to = folder_ + "status.txt";
    if (!wrote || (pathio::rename(statusTmp_.c_str(), to.c_str()) != 0 &&
                   (pathio::remove(to.c_str()), pathio::rename(statusTmp_.c_str(), to.c_str()) != 0)))
      pathio::remove(statusTmp_.c_str());
  }

  /** [loader-thread] One look at the file. Acts only when its bytes differ from the last look (a time stamp's
   *  resolution is the file system's, 1 s on HFS+ and 2 s on exFAT: a second write inside it would be missed). */
  void poll(bool first) {
    std::string bytes;
    const bool exists = readFile(&bytes);
    if (!first && exists == lastExists_ && bytes == lastBytes_) return;
    lastExists_ = exists;
    lastBytes_ = bytes;
    const std::string when = tuning_detail::isoNow();
    float next[N];
    std::string loadedLine;  // written once the set is published, so whoever reads it knows the next advance() takes it
    if (!exists) {
      for (size_t i = 0; i < N; ++i) next[i] = rows_[i].value;
      writeStatus("no file " + when + ": defaults playing");
    } else {
      for (size_t i = 0; i < N; ++i) next[i] = rows_[i].value;  // a name the file lacks plays its table value
      std::string error;
      const std::string hash = tuning_detail::fnv1a64(bytes);
      if (!readTuningText(bytes, rows_, N, next, &error)) {
        const std::string line = "refused " + hash + " " + when + ": " + error + "; still playing the previous values";
        std::fprintf(stderr, "gsdf tuning: %s: %s\n", path_.c_str(), line.c_str());
        writeStatus(line);
        return;
      }
      loadedLine = "loaded " + hash + " " + when;
    }
    for (size_t i = 0; i < N; ++i) good_[i] = next[i];
    if (first) {  // the constructor sets the audio side's values itself
      if (!loadedLine.empty()) writeStatus(loadedLine);
      return;
    }
    Snapshot* s = new Snapshot();
    for (size_t i = 0; i < N; ++i) s->v[i] = next[i];
    delete handover_.publish(s);  // an older set the audio thread never took
    delete handover_.collect();   // the set the audio thread retired
    if (!loadedLine.empty()) writeStatus(loadedLine);  // after the publish: "loaded" means the next advance() has it
  }

  void watch() {
    std::unique_lock<std::mutex> lk(m_);
    while (!stop_) {
      if (cv_.wait_for(lk, std::chrono::milliseconds(kTuningWatchMs), [this] { return stop_; })) break;
      lk.unlock();
      poll(false);
      lk.lock();
    }
  }

  const TuningValue* rows_;
  std::string path_, folder_, statusTmp_;

  // Loader side.
  float good_[N];  // the last good set; what a refusal keeps
  bool lastExists_ = false;
  std::string lastBytes_;
  Handover<Snapshot> handover_;
  std::thread thread_;
  mutable std::mutex m_;
  std::condition_variable cv_;
  bool stop_ = false;
  std::string status_;

  // Audio side.
  Snapshot* current_ = nullptr;
  float target_[N];
  // Kept in double: a float one-pole stalls one ulp short of its target (the correction rounds back to where it
  // was), so it would never land. The double converges and the float it is read as equals the target exactly.
  double z_[N];
  double pole_ = 0.0;  // 0 until prepare(): no glide
};

#ifdef GSDF_TUNING_FILE
template <size_t N>
class Tuning : public TuningLive<N> {
public:
  /** The dev build: watches the file GSDF_TUNING_FILE names. */
  explicit Tuning(const TuningValue (&rows)[N]) : TuningLive<N>(rows, GSDF_TUNING_FILE) {}
};
#else
template <size_t N>
using Tuning = TuningConst<N>;
#endif

}  // namespace gsdf
