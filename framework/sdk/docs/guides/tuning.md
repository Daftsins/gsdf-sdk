# Tuning by ear

Some numbers are not in a spec: how long a duck lets go, how much a tilt leans.
You choose them by listening. `<gsdf/tuning.h>` keeps those numbers in one
table of constants: edit a row, rebuild, listen, and repeat until it sounds
right.

## Mark the numbers

One table, one row per number: `{name, value, min, max, unit}`. `value` is what
the plugin plays; `min` and `max` come from the stage's own limits (a block's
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

`tuning_[i]` is the row's `value`, usable in a constant expression; `prepare`
and `advance` do nothing (they keep a plugin's calls in one shape). The binary
holds no path, no reader and no thread.

## Tune by ear

1. Build and load the plugin in your DAW.
2. Change a row's `value` in `kTuning`, staying inside its `min` to `max`.
3. Rebuild, reload, listen. Repeat.

When a value is right, leave a comment on its row saying where it came from:

```cpp
// set by ear, 2026-12-11
{"offset_db", 2.5f, -12.0f, 12.0f, "dB"},
```

SDK 4.0.0 removed the live dev build (`-DGSDF_TUNING=ON`, which read
`tuning/values.json` while the plugin played). A project that still passes
the option builds as before, with a deprecation warning.
