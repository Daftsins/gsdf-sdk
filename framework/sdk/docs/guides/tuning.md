# Tuning by ear

Some numbers are not in a spec: how long a duck lets go, how much a tilt leans.
You choose them by listening. `<gsdf/tuning.h>` lets you mark those numbers in
one table, move them while the plugin plays in your DAW, and then write the
chosen values into the source as plain constants.

## Mark the numbers

One table, one row per number: `{name, value, min, max, unit}`. `value` is what
the release plays; `min` and `max` come from the stage's own limits (a block's
setting row, a parameter's range). Names are `[a-z][a-z0-9_]*`.

```cpp
// test-compile
#define GSDF_NUM_PARAMS 1

#include <gsdf/dsp.h>
#include <gsdf/tuning.h>

#include <iterator>

// The one number worth tuning by ear: an offset added to the Gain knob.
static constexpr gsdf::TuningValue kTuning[] = {
    {"offset_db", 0.0f, -12.0f, 12.0f, "dB"},
};

struct GsdfDsp {
  gsdf::Smooth gainSm;
  gsdf::Tuning<std::size(kTuning)> tuning_{kTuning};

  void prepare(const gsdf::ProcessSpec& spec) {
    tuning_.prepare(spec.sampleRate); // [any thread, not while audio runs]
    gainSm.setup((float) spec.sampleRate, 10.0f);
    gainSm.snap(1.0f);
  }

  template <typename Sample>
  void process(gsdf::AudioBlock<Sample>& io, const float* p) {
    tuning_.advance(io.getNumSamples()); // once, at the top of every block
    const float gainTarget = gsdf::dbToGain(p[0] + tuning_[0]);
    const size_t n = io.getNumSamples();
    for (size_t i = 0; i < n; ++i) {
      const Sample g = (Sample) gainSm.next(gainTarget);
      for (size_t c = 0; c < io.getNumChannels(); ++c) io.getChannelPointer(c)[i] *= g;
    }
  }
};

#include <gsdf/plugin.h>

static const gsdf::ParamInfo kParamTable[GSDF_NUM_PARAMS] = {
    {"gain", "Gain", "dB", -60.0f, 12.0f, 0.0f, 0},
};

static const gsdf::PluginDescriptor kDesc = {
    "dev.gsdf.example.tuned_trim",
    "GSDF Tuned Trim",
    "GSDF",
    "1.0.0",
    "A gain with one number tuned by ear.",
    "https://github.com/Daftsins/gsdf",
    false, // effect
    kParamTable,
    GSDF_NUM_PARAMS,
    nullptr, // no factory presets
    0,
    "utility",
    nullptr,
    nullptr,
    1,
    2,
};

#include <gsdf/formats.h>
```

`tuning_.prepare(sampleRate)` goes in `prepare`, `tuning_.advance(n)` at the top
of `process`, and `tuning_[i]` reads row `i`. Nothing else changes in the DSP.

## The dev build and the release

Two builds of the same source:

- **Release** (the default): `gsdf::Tuning` is a constant. `tuning_[i]` is the
  row's `value`, usable in a constant expression; `prepare` and `advance` do
  nothing. The binary holds no path, no reader and no thread.
- **Dev** (`-DGSDF_TUNING=ON`): `gsdf_add_plugin` compiles in the path of
  `<folder of the plugin's first source>/tuning/values.json`, and the plugin
  reads it when it is constructed and again every 100 ms. A value the file names
  replaces the row's `value`; one it does not name plays the table's. Every value
  glides to a new one over about 10 ms, so a change never clicks.

The file is JSON with comments: `{"offset_db": 3.5}`. A file that is broken, a
name that is not in the table, or a value outside its `min` to `max` is refused:
the message names the line and the value, and the previous values keep playing.
The plugin writes what it did to `status.txt` beside the file, with the
reader's tag on its first line, then `loaded <hash> <time>`, `refused ...` or
`no file ...`. The hash is the FNV-1a 64-bit hash of the file's bytes, so
whatever wrote the file can tell the plugin heard it.

A dev build is never shipped. GSDF's checks fail a release that holds the
reader's tag or the file's name.

## Use it in a DAW

Load the CLAP or the VST3. An Audio Unit in Logic runs in a sandbox that may not
let the plugin read a file in your project folder; the status line then never
says `loaded`.

## Write the chosen values in

When the values are right, write them into the table as constants, each with the
comment that says where they came from:

```cpp
// set by ear, 2026-12-11, tuning session 03
{"offset_db", 2.5f, -12.0f, 12.0f, "dB"},
```

`gsdf tune bake` does this in a GSDF project, then `gsdf rebuild` installs the
release, which is again a constant that reads nothing.
