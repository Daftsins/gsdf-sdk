// gsdf::Tuning (tuning.h): a plugin's by-ear numbers are the constants of its kTuning table. The type is TuningConst,
// operator[] is a constant expression, it holds only the table's address, and prepare/advance change nothing. A
// GSDF_TUNING_FILE left defined by an old dev build (the live reader was removed in SDK 4.0.0) changes nothing either.
// Plain main, exit 0 = pass. Run by tests/test_sdk.sh.
#include <cstdio>
#include <iterator>
#include <type_traits>

#define GSDF_TUNING_FILE "/nonexistent/tuning/values.json"
#include <gsdf/tuning.h>

static constexpr gsdf::TuningValue kTuning[] = {
    {"drive_db", 6.0f, 0.0f, 24.0f, "dB"},
    {"release_ms", 120.0f, 10.0f, 1000.0f, "ms"},
    {"tilt", 0.0f, -1.0f, 1.0f, ""},
};

static_assert(std::is_same<gsdf::Tuning<std::size(kTuning)>, gsdf::TuningConst<3>>::value, "Tuning is the constant");
static_assert(sizeof(gsdf::Tuning<3>) <= sizeof(const gsdf::TuningValue*), "no state beyond the table");
static constexpr gsdf::Tuning<3> kConst{kTuning};
static_assert(kConst[1] == 120.0f, "operator[] is a constant expression");
static_assert(kConst[0] == 6.0f && kConst[2] == 0.0f, "every row");

static int g_failed = 0;
static void check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "  ok  " : "  FAIL", what);
  if (!ok) ++g_failed;
}

int main() {
  gsdf::Tuning<std::size(kTuning)> t{kTuning};  // as a plugin declares its member
  t.prepare(48000.0);
  t.advance(64);
  check(t[0] == 6.0f && t[1] == 120.0f && t[2] == 0.0f, "values equal the table's after prepare and advance");
  for (int i = 0; i < 100; ++i) t.advance(512);
  check(t[0] == 6.0f && t[1] == 120.0f && t[2] == 0.0f, "advance changes nothing");
  return g_failed ? 1 : 0;
}
