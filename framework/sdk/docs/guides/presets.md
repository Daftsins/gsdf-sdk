# Presets

Two kinds: factory presets compiled into the plugin, and the user's own, saved
as files in a folder every DAW the plugin is loaded into can see.

## Factory presets

A `gsdf::Preset` is a name and one value per parameter, in the table's order.
The descriptor points at an array of them. They ship inside the binary, so they
cannot go missing or drift from the parameters they were written for; a preset
whose value count does not match the table is refused rather than half applied.

```cpp
// test-run
#define GSDF_NUM_PARAMS 2
#include <gsdf/dsp.h>

struct GsdfDsp {
  gsdf::Smooth driveSm, outSm;

  void prepare(const gsdf::ProcessSpec& spec) {
    driveSm.setup((float) spec.sampleRate, 12.0f);
    outSm.setup((float) spec.sampleRate, 12.0f);
    driveSm.snap(1.0f);
    outSm.snap(1.0f);
  }

  void process(gsdf::AudioBlock<float>& io, const float* p) {
    const float out = gsdf::dbToGain(p[1]);
    for (size_t i = 0; i < io.getNumSamples(); ++i) {
      const float drive = driveSm.next(p[0]), g = outSm.next(out);
      for (size_t c = 0; c < io.getNumChannels(); ++c) {
        float& x = io.getChannelPointer(c)[i];
        x = std::tanh(x * drive) * g;
      }
    }
  }
};

#include <gsdf/plugin.h>
#include <gsdf/presets.h>

static const gsdf::ParamInfo kParamTable[GSDF_NUM_PARAMS] = {
    {"drive", "Drive", "x", 1.0f, 20.0f, 2.0f},
    {"output", "Output", "dB", -24.0f, 12.0f, 0.0f},
};

// One value per parameter, in the table's order: drive, output.
static const float kWarm[GSDF_NUM_PARAMS] = {2.5f, 0.0f};
static const float kCrunch[GSDF_NUM_PARAMS] = {8.0f, -3.0f};
static const float kDestroy[GSDF_NUM_PARAMS] = {18.0f, -6.0f};

static const gsdf::Preset kPresets[] = {
    {"Warm", kWarm, GSDF_NUM_PARAMS},
    {"Crunch", kCrunch, GSDF_NUM_PARAMS},
    {"Destroy", kDestroy, GSDF_NUM_PARAMS},
};

static const gsdf::PluginDescriptor kDesc = {
    "com.mycompany.presetdrive", "Preset Drive", "My Company", "1.0.0",
    "A drive with three starting points.", "",
    false, kParamTable, GSDF_NUM_PARAMS,
    kPresets, (int) (sizeof(kPresets) / sizeof(kPresets[0])),
};

#include <gsdf/formats.h>
```

Each format lists them where its hosts look:

- **CLAP**, through preset discovery: written out as preset files in the OS's
  cache folder, or declared inside the plugin when that folder cannot be
  written.
- **VST3**, as a program list.
- **Audio Units**, as factory presets.
- **LV2**, as `pset:Preset` entries in the bundle's `presets.ttl`.

A web page sees them as `gsdf.presets` and loads one with
`gsdf.loadPreset(i)`.

## The user's presets

A plugin built with the SDK gets the user's own presets with nothing to write:
the native editor's preset bar saves and browses them, and CLAP hosts find the
folder through preset discovery. (A web page reaches them through the bridge: see "From the page" below.)

A user preset is a file holding the plugin's whole state: the same bytes a host
saves in a session. So a sampler's preset names its sample, and the audio file
stays where it is. The state sits inside a small versioned container with a
name, author, comment, category, tags and a checksum.

Each plugin has one folder:

| | |
| --- | --- |
| Windows | `Documents\<Vendor>\<Plugin>\Presets` |
| macOS | `~/Library/Audio/Presets/<Vendor>/<Plugin>` |
| Linux | `$XDG_DATA_HOME/<Vendor>/<Plugin>/presets` (`~/.local/share` when unset) |

The environment variable `GSDF_PRESET_ROOT` moves every plugin's folder under
one root (`<root>/<Vendor>/<Plugin>/Presets`), which is what tests and validators
use.

Each plugin instance has a `gsdf::PresetManager` that puts factory and user
presets in one list. It knows previous and next, the preset the user is on
(saved with the session, so a project reopens on it), and whether the sound has
changed since it was loaded. The generic native editor shows it as a
`gsdf::gfx::PresetBar` along its top; an editor of your own adds the bar
itself ([the native editor](native-editor.md) shows how).

A preset loads through the same path a host's session restore takes. So a
parameter added in a later version reads as its default from an old preset,
exactly as it does from an old session.

## A preset change heard as one crossfade

A loaded preset reaches the audio thread as a whole new set of values in one
block. A DSP that ramps each control to its new value on its own ramp plays
the states in between, which neither preset has: a drive still high under an
output trim already raised is louder and harsher than both. To be heard going
from one settled sound to the other instead, the DSP declares

```cpp
void paramsLoading(const float* values);  // [main-thread], all GSDF_NUM_PARAMS values, in table order
```

It is called for every whole set (a factory or user preset, a session, a
host's preset change on the main thread, in every format) before the audio
thread sees the values, and before the DSP's `loadState`. A plugin that runs a
`gsdf::LiveChain` builds a chain at those values there and installs it with
`LiveChain::Handoff::OwnSettings`: the chain going out keeps the state it had
while the new one is crossed over to in 10 ms. In `process()` it then writes
into the chain only the controls that moved since its last block, so the new
values arriving do not move the sound playing out. VST3's program change
inside `process()` arrives on the audio thread and is not announced.

Deleting a preset moves the file to the Recycle Bin or Trash where the platform
has one, and says so when it cannot. Saving writes a temporary file and renames
it, so a crash mid-save leaves the old preset intact.

## From the page

A web page lists, loads and edits the user's presets through the bridge, the same list the native preset bar
shows (factory presets first, then the user's own by name):

```js
gsdf.onPresets((list, current, modified, error) => {
  // list: [{name, user, group}], current: index in list or -1, modified: the sound moved since it was loaded
  // error: why the last call was refused, "" when fine
});
gsdf.loadPreset(i);          // any index of the list
gsdf.savePreset();           // over the current preset, when it is the user's own
gsdf.savePresetAs('Warm');   // a new preset; a name already taken is refused, not overwritten
gsdf.renamePreset(i, 'Warmer');
gsdf.deletePreset(i);        // the user's own only; to the trash
```

Every call is a request: the answer is the next `onPresets`, which also reports what the host did on its own
(a preset chosen in its browser, a project reopened). `gsdf.presetList`, `gsdf.currentPreset` and
`gsdf.presetModified` hold the latest. The files are the ones the native bar writes, in the plugin's preset
folder. The LV2 interface does not carry these calls.

## Reading the folder yourself

`gsdf::UserPresetStore` is the folder on its own, for a tool or a browser of
your own: list, save, rename, delete, import and export.

```cpp
// test-run
#include <gsdf/user_presets.h>

#include <cstdio>

int main() {
  gsdf::UserPresetStore store;
  store.setFolder(gsdf::defaultUserPresetFolder("My Company", "Preset Drive"));
  store.setPluginId("com.mycompany.presetdrive"); // another plugin's files are refused
  store.rescan();
  std::printf("%s\n", store.folder().c_str());
  for (const gsdf::UserPresetStore::Entry& e : store.entries())
    std::printf("  %s (%s)\n", e.metadata.name.c_str(), e.metadata.author.c_str());
  for (const gsdf::UserPresetStore::Refusal& r : store.refused())
    std::printf("  refused %s: %s\n", r.path.c_str(), r.reason.c_str());
  return 0;
}
```
