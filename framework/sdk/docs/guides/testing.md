# Testing your plugin

From a unit test of one filter to a DAW driving the built binary.

## What a generated project already runs

`ctest` in a project from `gsdf_new_plugin.cmake` runs:

- **`MyFilterApp --verify`**: the standalone build renders the plugin offline,
  with no audio device and no window. It fails on a NaN or an infinity, on
  silence where there should be sound, on a render that blows up, and on a
  malformed descriptor. An effect is also fed a file it writes itself; an
  instrument must sound on a held note and fall silent after its release.
- **The real-time audit** (`gsdf_add_rt_test`, with a source checkout of the
  SDK): your plugin's source, compiled into a program that counts every memory
  allocation made on the audio thread, across sample rates and block sizes. It
  counts allocations only; locks are not measured.

`MyFilterApp --render out.wav 2` writes two seconds of the plugin to a WAV, for
listening or for a comparison of your own.

## Unit tests

`gsdf/unit_test.h` is a small test framework, in the shape that code ported
from another framework often expects:

- a `gsdf::UnitTest` per area, with `beginTest` and the `expect` family
  inside its `runTest()`;
- a static instance of it, which registers itself;
- a `gsdf::UnitTestRunner` that runs them all.

Each test gets a reproducible random generator (`getRandom()`), and the runner
logs the seed so a failure can be replayed.

```cpp
// test-run
#include <gsdf/dsp.h>
#include <gsdf/unit_test.h>

#include <algorithm>
#include <cmath>

struct LowpassTests : gsdf::UnitTest {
  LowpassTests() : UnitTest("Lowpass", "dsp") {}

  void runTest() override {
    beginTest("DC passes");
    gsdf::SVF f;
    f.setSampleRate(48000.0f);
    f.set(1000.0f, 0.707f);
    for (int i = 0; i < 48000; ++i) f.process(1.0f);
    expectWithinAbsoluteError(f.lp, 1.0f, 1e-3f);

    beginTest("Nyquist does not");
    f.reset();
    float peak = 0.0f;
    for (int i = 0; i < 48000; ++i) {
      f.process(i % 2 ? -1.0f : 1.0f);
      if (i >= 4800) peak = (std::max)(peak, std::fabs(f.lp)); // after the transient
    }
    expectLessThan(peak, 0.01f, "Nyquist leaks through the lowpass");
  }
};
static LowpassTests lowpassTests;

int main() {
  gsdf::UnitTestRunner runner;
  runner.runAllTests();
  return runner.getTotalFailures() == 0 ? 0 : 1;
}
```

Register it like any program: `add_executable`, `target_link_libraries(... gsdf_sdk)`,
`add_test`. Check against a number you can defend (the standard, the paper, the
analytic result), not against what the code printed last time.

## Time limits

A test that hangs should stop at a few times its own run, not at an hour.
`gsdf_test_timeouts(DURATIONS <json>)` sets a TIMEOUT on every test of the
directory it is called in (call it last, after every `add_test`). The JSON is
the measured seconds of each test plus one rule: TIMEOUT is the measured
seconds times a factor (5, with the measurements that justify it written in the
file), rounded up to the next 10 s. To add a test, build it, run ctest once,
then run `measure_test_durations.py --build-dir <build> --out <json>
--only-missing`: the new test is measured and no other limit moves. A test with
no measurement gets no TIMEOUT, and a check that lists the build's tests
(`ctest --show-only=json-v1`) can name it.

A plugin your tests build and never ship (a fixture for a host test) takes
`FIXTURE` in `gsdf_add_plugin`: `gsdf kit validate` and `gsdf kit install` read
`<build>/gsdf-products-<config>.json`, which lists the bundles of every other
plugin and leaves that one out.

## The format owners' validators

What a host vendor or a store runs first:

- **clap-validator** (github.com/free-audio/clap-validator):
  `clap-validator validate MyFilter.clap`.
- **pluginval** (github.com/Tracktion/pluginval):
  `pluginval --strictness-level 10 --validate vst3/MyFilterVST3.vst3` (on macOS
  the bundle is `MyFilterVST3.vst3`, with no `vst3/` folder). The SDK's examples
  pass at strictness 10, editor tests included on Windows.
- **auval** on macOS, for the Audio Unit: `auval -v aufx <subtype> <manufacturer>`
  (`aumu` for an instrument) after copying the `.component` into
  `~/Library/Audio/Plug-Ins/Components`.

On Windows, clap-validator's preset-discovery checks fail on the default preset
folder: it refuses a preset location that does not begin with `/`, and a
drive-letter path never does. Run it with `GSDF_PRESET_ROOT` set to a folder
spelled `//?/C:/...`. Windows opens that like any other path, and the validator
accepts it.

## A real DAW

`npm run verify:reaper` hands the CLAP, VST3 and LV2 builds of the SDK's
examples to REAPER (the trim has no LV2 build) and checks what REAPER made of
them: the scan, offline renders against the SDK's own host, automation, a
session saved and reopened, latency compensation, and editors opening and
closing. It is the check to run after changing anything in a process path,
state, parameters, presets or latency in the SDK itself.

- It runs on Windows only; anywhere else it skips.
- Run it from the repository root, with REAPER installed (`GSDF_REAPER`
  points at it outside the default folder) and a Release build in
  `sdk/build/Release` (`--build <dir>` names another).
- It runs REAPER with a profile of its own and never touches yours.
- `--only`, `--skip-editor` and `--rates` narrow it.

## The SDK's own tests

For a change to the SDK itself, each area has a standalone test program,
`sdk/tests/<area>_test.cpp`. Each one has:

- a main function, and a `check(bool, const char*)` helper printing
  `  ok   message` or `  FAIL message`;
- real numbers rather than "it compiles": round trips, published test vectors,
  reference outputs;
- a last line, `<AREA> TESTS PASSED` or `FAILED`, and a non-zero exit on any
  failure.

Parsers of untrusted input also get a fuzzer, `sdk/tests/fuzz_<area>.cpp`, run
under AddressSanitizer. `npm run verify:sdk` builds and runs all of it, with the
validators and the browser build; `npm run verify:sanitize` runs the slow
sanitizer legs. CONTRIBUTING.md at the repository root has the rules.
