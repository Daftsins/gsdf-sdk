// Tuning controls (tuning.h, tuning_controls.h), the parts that need no plugin: in a tuning build gsdf::Tuning is
// TuningControl; one built while a TuningLinkScope for its table is open reads the link's live values (the table's
// until there are any), one built outside it or for another table reads the table; floatLiteral prints a float as a
// C++ literal that reads back as the same float; keptTuningText writes rows in the table's own syntax; and
// KeptTuningWriter writes kept.txt only once armed, only after a change has settled, and on close.
// Plain main, exit 0 = pass. Run by tests/test_sdk.sh.
#define GSDF_TUNING_CONTROLS 1
#include <gsdf/tuning.h>
#include <gsdf/tuning_controls.h>
#include <gsdf/testing/scratch_dir.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

static constexpr gsdf::TuningValue kTuning[] = {
    {"drive_db", 6.0f, 0.0f, 24.0f, "dB"},
    {"release_ms", 120.0f, 10.0f, 1000.0f, "ms"},
    {"tilt", 0.0f, -1.0f, 1.0f, ""},
};
static constexpr gsdf::TuningValue kOther[] = {
    {"other", 1.0f, 0.0f, 2.0f, ""},
};

static_assert(std::is_same<gsdf::Tuning<3>, gsdf::TuningControl<3>>::value, "a tuning build's Tuning is the control");

static int g_failed = 0;
static void check(bool ok, const std::string& what) {
  std::printf("%s %s\n", ok ? "  ok  " : "  FAIL", what.c_str());
  if (!ok) ++g_failed;
}

// One kept.txt row back into its fields: {"name", 1.5f, 0.0f, 2.0f, "unit"},
struct Row {
  std::string name, unit;
  float value = 0, min = 0, max = 0;
};
static bool parseRow(const std::string& line, Row& r) {
  const size_t q1 = line.find('"'), q2 = line.find('"', q1 + 1);
  if (q1 == std::string::npos || q2 == std::string::npos || line.find('{') > q1) return false;
  r.name = line.substr(q1 + 1, q2 - q1 - 1);
  const char* p = line.c_str() + q2 + 1;
  float* fields[3] = {&r.value, &r.min, &r.max};
  for (float* f : fields) {
    p = std::strchr(p, ',');
    if (!p) return false;
    char* end = nullptr;
    *f = std::strtof(p + 1, &end);
    if (end == p + 1 || *end != 'f') return false;  // a float literal: digits, then f
    p = end;
  }
  const size_t u1 = line.find('"', (size_t) (p - line.c_str())), u2 = line.find('"', u1 + 1);
  if (u1 == std::string::npos || u2 == std::string::npos) return false;
  r.unit = line.substr(u1 + 1, u2 - u1 - 1);
  return line.compare(u2 + 1, 3, "},") == 0 || line.compare(u2 + 1, 2, "},") == 0;
}
static std::vector<std::string> lines(const std::string& text) {
  std::vector<std::string> out;
  std::istringstream in(text);
  for (std::string l; std::getline(in, l);) out.push_back(l);
  return out;
}
static std::string readFile(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return std::string();
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

int main() {
  // ── The link ────────────────────────────────────────────────────────────
  {
    gsdf::Tuning<std::size(kTuning)> loose{kTuning};
    check(!loose.linked() && loose[0] == 6.0f && loose[1] == 120.0f && loose[2] == 0.0f,
          "built outside any scope: the table's values");

    gsdf::TuningControlLink link{kTuning, nullptr};
    gsdf::TuningLinkScope scope{link};
    gsdf::Tuning<std::size(kTuning)> bound{kTuning};
    gsdf::Tuning<std::size(kOther)> other{kOther};
    gsdf::TuningLinkScopeEnd end{scope};
    gsdf::Tuning<std::size(kTuning)> after{kTuning};
    check(bound.linked(), "built inside the scope, from the scope's table: linked");
    check(!other.linked() && other[0] == 1.0f, "built inside the scope from another table: the table's values");
    check(!after.linked(), "built after the scope ended: not linked");
    check(bound[0] == 6.0f && bound[1] == 120.0f && bound[2] == 0.0f, "linked, before any values: the table's values");
    float live[3] = {9.5f, 250.0f, -0.25f};
    link.values = live;
    bound.advance(64);
    check(bound[0] == 9.5f && bound[1] == 250.0f && bound[2] == -0.25f, "linked, with values: the live values");
    live[1] = 33.0f;
    check(bound[1] == 33.0f, "a new value is read at once");
    check(after[1] == 120.0f, "an unlinked Tuning still reads the table");
  }
  {
    // A scope that is never ended explicitly (a DSP constructor that threw) ends with its destructor.
    gsdf::TuningControlLink link{kTuning, nullptr};
    { gsdf::TuningLinkScope scope{link}; }
    gsdf::Tuning<std::size(kTuning)> t{kTuning};
    check(!t.linked(), "a scope destroyed without end() leaves nothing bound");
  }

  // ── floatLiteral ─────────────────────────────────────────────────────────
  check(gsdf::tuningctl::floatLiteral(120.0f) == "120.0f", "120 prints as 120.0f");
  check(gsdf::tuningctl::floatLiteral(0.1f) == "0.1f", "0.1f prints as 0.1f");
  check(gsdf::tuningctl::floatLiteral(-2.5f) == "-2.5f", "-2.5 prints as -2.5f");
  check(gsdf::tuningctl::floatLiteral(0.0f) == "0.0f", "0 prints as 0.0f");
  {
    // Every float that is a tuning value (finite) reads back as itself: a spread over the whole bit range.
    uint32_t bits = 0x12345678u, bad = 0, tried = 0;
    for (int i = 0; i < 200000; ++i) {
      bits = bits * 1664525u + 1013904223u;  // Numerical Recipes' LCG: any spread of bit patterns will do
      float v;
      std::memcpy(&v, &bits, sizeof(v));
      if (!(v == v) || v - v != 0.0f) continue;  // NaN, infinity
      ++tried;
      const std::string s = gsdf::tuningctl::floatLiteral(v);
      char* end = nullptr;
      const float back = std::strtof(s.c_str(), &end);
      if (back != v || *end != 'f' || end[1] != '\0') ++bad;
    }
    check(bad == 0 && tried > 100000, "floatLiteral round-trips " + std::to_string(tried) + " floats (" +
                                          std::to_string(bad) + " did not)");
  }

  // ── keptTuningText ───────────────────────────────────────────────────────
  {
    const float values[3] = {7.25f, 0.1f, -1.0f};
    const std::string text =
        gsdf::tuningctl::keptTuningText("GSDF Thing", "1.2.3", "kTuning", kTuning, values, 3, (std::time_t) 0);
    const auto ls = lines(text);
    check(ls.size() == 4 && ls[0].rfind("// GSDF Thing 1.2.3, tuning controls kept ", 0) == 0 &&
              ls[0].find("kTuning") != std::string::npos,
          "a header line with the plugin, version, date and table, then one line per row");
    bool rowsOk = ls.size() == 4;
    for (size_t i = 0; rowsOk && i < 3; ++i) {
      Row r;
      rowsOk = parseRow(ls[i + 1], r) && r.name == kTuning[i].name && r.value == values[i] &&
               r.min == kTuning[i].min && r.max == kTuning[i].max && r.unit == kTuning[i].unit &&
               ls[i + 1].rfind("    {\"", 0) == 0;
    }
    check(rowsOk, "each row is {\"name\", value, min, max, \"unit\"}, and parses back to the same floats");
  }

  // ── KeptTuningWriter ─────────────────────────────────────────────────────
  {
    const std::string dir = (gsdf::testing::makeScratchDir("gsdf_kept_") / "tuning").string();
    std::atomic<float> controls[3];
    for (int i = 0; i < 3; ++i) controls[i] = kTuning[i].value;
    auto read = [&controls](float* out) {
      for (int i = 0; i < 3; ++i) out[i] = controls[i].load();
    };
    const std::string path = dir + "/kept.txt";
    // Settle + two polls: the longest a settled change may take to reach the file, with room for a busy machine.
    const auto settled = std::chrono::milliseconds(gsdf::tuningctl::kKeptSettleMs + 2 * gsdf::tuningctl::kKeptPollMs);
    auto waitForFile = [&](float expect, int row) {
      // Up to 10x the settle time before giving up: a loaded CI machine, never a pass by luck.
      for (int i = 0; i < 100; ++i) {
        Row r;
        const auto ls = lines(readFile(path));
        if ((int) ls.size() > row + 1 && parseRow(ls[row + 1], r) && r.value == expect) return true;
        std::this_thread::sleep_for(settled / 10);
      }
      return false;
    };
    {
      gsdf::tuningctl::KeptTuningWriter w(dir, "GSDF Thing", "1.2.3", "kTuning", kTuning, 3, read);
      controls[1] = 300.0f;
      std::this_thread::sleep_for(settled * 2);
      check(readFile(path).empty(), "not armed: nothing is written, whatever the values");
      controls[1] = 120.0f;
      w.arm();
      std::this_thread::sleep_for(settled * 2);
      check(readFile(path).empty(), "armed, values equal to the table: nothing is written");
      controls[1] = 450.5f;
      check(waitForFile(450.5f, 1), "a moved control is written to kept.txt once it settles");
      controls[2] = 0.75f;
      // Destroyed before it settles: the destructor writes it.
    }
    check(waitForFile(0.75f, 2), "a change still settling when the writer closes is written on close");
    const auto ls = lines(readFile(path));
    Row r;
    check(ls.size() == 4 && parseRow(ls[2], r) && r.value == 450.5f, "the other rows keep their kept values");
  }

  return g_failed ? 1 : 0;
}
