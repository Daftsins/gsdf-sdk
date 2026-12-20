// paramLockProblem: shipped parameter rows are never removed, reordered, re-ranged, re-curved,
// re-stepped, given a new default or made (non-)automatable; rows may be appended.
#include <gsdf/plugin.h>

#include <cstdio>
#include <cstring>

static int g_fail = 0;
#define CHECK(cond, ...)                                  \
  do {                                                    \
    if (!(cond)) {                                        \
      ++g_fail;                                           \
      std::printf("  check failed: ");                    \
      std::printf(__VA_ARGS__);                           \
      std::printf("\n");                                  \
    }                                                     \
  } while (0)

// The lock must answer with this word and name this row of the lock.
static void expect(const char* what, const char* got, const char* word, int badRow, int wantRow) {
  CHECK(got && std::strstr(got, word), "%s: wanted \"%s\", got \"%s\"", what, word, got ? got : "(none)");
  CHECK(badRow == wantRow, "%s: bad row %d, wanted %d", what, badRow, wantRow);
}

int main() {
  gsdf::ParamInfo gain;
  gain.id = "gain"; gain.label = "Gain"; gain.unit = "dB"; gain.minValue = -60.0f; gain.maxValue = 12.0f;
  gsdf::ParamInfo extra;
  extra.id = "extra"; extra.label = "Extra";
  gsdf::ParamInfo third;
  third.id = "third"; third.label = "Third";

  int bad = 99;
  const gsdf::ParamInfo lock2[] = {gain, extra};
  CHECK(gsdf::paramLockProblem(lock2, 2, lock2, 2, &bad) == nullptr && bad == -1, "identical table honours the lock");
  CHECK(gsdf::paramLockProblem(lock2, 2, lock2, 2) == nullptr, "badRow is optional");

  const gsdf::ParamInfo onlyGain[] = {gain};
  expect("removed", gsdf::paramLockProblem(lock2, 2, onlyGain, 1, &bad), "removed", bad, 1);

  const gsdf::ParamInfo swapped[] = {extra, gain};
  expect("reordered", gsdf::paramLockProblem(lock2, 2, swapped, 2, &bad), "reordered", bad, 0);

  gsdf::ParamInfo narrow = gain;
  narrow.minValue = -48.0f;
  const gsdf::ParamInfo narrowed[] = {narrow};
  expect("re-ranged min", gsdf::paramLockProblem(&narrow, 1, onlyGain, 1, &bad), "re-ranged", bad, 0);
  expect("re-ranged (table side)", gsdf::paramLockProblem(onlyGain, 1, narrowed, 1, &bad), "re-ranged", bad, 0);
  gsdf::ParamInfo wide = gain;
  wide.maxValue = 24.0f;
  const gsdf::ParamInfo widened[] = {extra, wide};
  expect("re-ranged max in row 1", gsdf::paramLockProblem(lock2, 2, widened, 2, &bad), "reordered", bad, 0);
  const gsdf::ParamInfo lockEG[] = {extra, gain};
  expect("re-ranged max in row 1", gsdf::paramLockProblem(lockEG, 2, widened, 2, &bad), "re-ranged", bad, 1);

  // Curve, steps, default and automatable change what a saved value or an automation lane means.
  gsdf::ParamInfo skewed = gain; skewed.skew = 0.5f;
  gsdf::ParamInfo stepped = gain; stepped.stepCount = 4;
  gsdf::ParamInfo moved = gain; moved.defaultValue = -6.0f;
  gsdf::ParamInfo hidden = gain; hidden.automatable = false;
  const gsdf::ParamInfo s1[] = {skewed}, s2[] = {stepped}, s3[] = {moved}, s4[] = {hidden};
  expect("skew", gsdf::paramLockProblem(&gain, 1, s1, 1, &bad), "changed curve (skew)", bad, 0);
  expect("steps", gsdf::paramLockProblem(&gain, 1, s2, 1, &bad), "changed step count", bad, 0);
  expect("default", gsdf::paramLockProblem(&gain, 1, s3, 1, &bad), "changed default", bad, 0);
  expect("automatable", gsdf::paramLockProblem(&gain, 1, s4, 1, &bad), "changed automatable", bad, 0);

  // Appended rows are allowed, also after several.
  const gsdf::ParamInfo appended[] = {gain, extra, third};
  CHECK(gsdf::paramLockProblem(&gain, 1, appended, 3, &bad) == nullptr && bad == -1, "appended rows allowed");
  CHECK(gsdf::paramLockProblem(nullptr, 0, appended, 3, &bad) == nullptr, "empty lock allows anything");
  expect("all removed", gsdf::paramLockProblem(&gain, 1, nullptr, 0, &bad), "removed", bad, 0);

  if (g_fail) std::printf("param_lock_test: %d failed\n", g_fail);
  return g_fail ? 1 : 0;
}
