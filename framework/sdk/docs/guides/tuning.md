# Tuning by ear

Some numbers are not in a spec: how long a duck lets go, how much a tilt leans.
You choose them by listening. `<gsdf/tuning.h>` keeps those numbers in one
table of constants. A tuning build turns each row into a control you move in
your DAW while the plugin plays; the values you keep go back into the table.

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
#define GSDF_TUNING_TABLE kTuning // tuning controls in a tuning build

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

`#define GSDF_TUNING_TABLE kTuning` is the one line that opts in: put it after
the table, anywhere before `#include <gsdf/plugin.h>`. In a normal build it
does nothing: `tuning_[i]` is the row's `value`, usable in a constant
expression, and the plugin is the same as without the line.

## Tune by ear

1. Build the tuning build: the release with the controls added.

   ```sh
   cmake -G Ninja -S . -B build-tune -DCMAKE_BUILD_TYPE=Release -DGSDF_TUNING_CONTROLS=ON
   cmake --build build-tune
   ```

   It is optimised like the release and plays like it: only the controls are
   added.
2. Load it in your DAW. After the plugin's own parameters there is one per
   row, named `tune · offset_db`, with the row's unit and range, starting at
   the row's value. Move them, automate them, save the session: the DSP hears
   each one from the next block, exactly as if it were the table's constant.
3. When it sounds right, look at `tuning/kept.txt` beside `plugin.cpp`. The
   plugin writes it whenever the controls move and then rest for half a second,
   one row per line, in the table's own syntax:

   ```text
   // GSDF Tuned Trim 1.0.0, tuning controls kept 2026-12-20 14:03:05: the rows of kTuning, in its order
       {"offset_db", 2.5f, -12.0f, 12.0f, "dB"},
   ```
4. Say "keep them": Claude copies those rows into `kTuning` (or paste them
   yourself), with a comment saying where they came from. Rebuild the release.

```cpp
// set by ear, 2026-12-11
{"offset_db", 2.5f, -12.0f, 12.0f, "dB"},
```

## The tuning panel

In a tuning build the plugin's own window shows the rows too, so you can tune
inside the plugin while it plays:

- **A web page** (`GSDF_UI_HTML`, a UI folder, or the generated page) gets a
  small panel in its top right corner, laid over the page by the SDK (your
  HTML is not touched). It is labelled `tuning build`; click the label to fold
  it. Each row has a slider and a number box over its range. They move the same
  `tune · <name>` host parameters, so the DAW records the move as automation
  and undo, `kept.txt` keeps it, and automation moves the slider back.
  Double-click a slider for the table's value.
- **The SDK-drawn editor** lists the rows as its `tune` section of sliders.

Release builds have no panel: not hidden, simply not in the binary.

### Readouts: what the DSP is doing

A readout is a live value the panel shows while you listen, such as a gain
reduction or an output peak. Name the readouts in a second table and write them
from `process()`:

```cpp
#include <gsdf/tuning_readouts.h>

// {name, min, max, unit}: the panel draws the value across min..max.
static constexpr gsdf::TuningReadout kReadouts[] = {
    {"out_peak_db", -60.0f, 6.0f, "dB"},
};

// a member of GsdfDsp, next to tuning_:
gsdf::TuningReadouts<std::size(kReadouts)> readouts_{kReadouts};

// at the end of process(), once per block:
readouts_.setDb(0, peak);   // a linear level shown in dB; readouts_.set(0, value) for any number
```

The web panel shows each readout as a number with a small line of its last two
seconds. The SDK-drawn editor shows one line of text per readout under its
rows. `set` is one lock-free store, safe on the audio thread. In a release
build `TuningReadouts` is empty and both calls compile to nothing.

State and presets travel between the two builds: a release loads a session
saved by the tuning build (the extra values are ignored), and the tuning build
loads a release's (the rows start at the table's values).

Without a tuning build you can still edit a row's `value`, rebuild and listen.
