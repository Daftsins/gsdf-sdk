# Getting started

From nothing to your own plugin in a DAW (a digital audio workstation, such as
REAPER, Ableton Live or Logic Pro). You write one C++ file, and the SDK builds
it as a CLAP and a VST3 plugin, an Audio Unit on macOS, an LV2 plugin and a
standalone app, and as an AAX for Pro Tools when you give the build Avid's AAX
SDK ([Platforms and formats](platforms-and-formats.md) says how). Step 5 sets
up a coding agent to write the next one with you.

## What you need

- **CMake** 3.21 or newer.
- **A C++17 compiler**: Visual Studio 2022 or newer on Windows, Xcode or its
  command line tools on macOS, GCC on Linux.
- **The SDK.** It comes with GSDF (`gsdf kit path` prints its `sdk/` folder).
  Run every command below from the folder above it:

```
cd "$(gsdf kit path)/.."
```

## 1. Generate a project

```
cmake -DNAME="My Filter" -DVENDOR="My Company" -P sdk/cmake/gsdf_new_plugin.cmake
```

This creates a folder, `MyFilter/`, holding the whole plugin in
`src/plugin.cpp`, plus a `CMakeLists.txt`, a README and a `.gitignore`. It never
writes into a folder that already has anything in it.

| Option | What it does |
| --- | --- |
| `-DTYPE=instrument` | starts an eight-voice synth instead of a filter |
| `-DID=com.mycompany.myplugin` | sets the plugin's id (see below) |
| `-DAU_SUBTYPE=`, `-DAU_MANUFACTURER=` | set the Audio Unit's four-character codes, which the AAX uses too |

**Choose the id now.** The generator prints the plugin's id, here
`com.mycompany.myfilter`. It is how every host and every saved session
recognises the plugin, so changing it later orphans every session that used it.
If the derived id is not the one to keep, generate again with `-DID=`.

The Audio Unit's codes are derived too: the manufacturer code from the vendor,
shared by all your plugins, and the subtype from the id, so each plugin has its
own. Set them yourself to keep the codes of an Audio Unit you have already
shipped.

## 2. Build it, and let it check itself

```
cmake -S MyFilter -B MyFilter/build
cmake --build MyFilter/build --config Release
ctest --test-dir MyFilter/build -C Release
```

The first command configures the project, the second builds every format, and
the third runs the two checks the project comes with:

- `MyFilterApp --verify` renders the plugin offline, with no audio device and
  no window, and fails on silence, NaN (a sample that is not a number) or a
  malformed descriptor.
- The real-time audit, in a project generated from a source checkout like this
  one, fails if anything allocates memory on the audio thread, at any sample
  rate and block size it tries.

## 3. The plugin, all of it

A plugin is one file in four parts:

1. `GsdfDsp`, a struct that processes the audio. `prepare()` runs before
   audio starts, and `process()` runs for every block of samples.
2. The parameter table, `kParamTable`: one row per control.
3. The descriptor, `kDesc`: the plugin's id, name, vendor and version.
4. `#include <gsdf/formats.h>` at the end, which makes the file every plugin
   format at once.

This is the effect the generator writes, with its values filled in:

```cpp
// test-run
#define GSDF_NUM_PARAMS 2
#include <gsdf/dsp.h>

struct GsdfDsp {
  gsdf::SVF filter[2]; // one per channel: a filter is its state
  gsdf::Smooth cutoffSm, gainSm;
  bool fresh = true;

  // Called before audio starts and whenever the rate or block size changes.
  // It may also run on the audio thread, so it allocates nothing.
  void prepare(const gsdf::ProcessSpec& spec) {
    for (auto& f : filter) {
      f.setSampleRate((float) spec.sampleRate);
      f.reset();
    }
    cutoffSm.setup((float) spec.sampleRate, 20.0f);
    gainSm.setup((float) spec.sampleRate, 20.0f);
    fresh = true;
  }

  // A host's "start over", on the audio thread: forget what sounds, allocate nothing.
  void reset() {
    for (auto& f : filter) f.reset();
    fresh = true;
  }

  // The audio thread: no allocation, no locks, no files.
  void process(gsdf::AudioBlock<float>& io, const float* p) {
    const float gain = gsdf::dbToGain(p[1]);
    if (fresh) { // the first block starts AT the settings, not gliding in
      cutoffSm.snap(p[0]);
      gainSm.snap(gain);
      fresh = false;
    }
    const size_t channels = io.getNumChannels() < 2 ? io.getNumChannels() : 2;
    for (size_t i = 0; i < io.getNumSamples(); ++i) {
      // Every control that reaches a coefficient or a gain is smoothed, or
      // automation zippers.
      const float hz = cutoffSm.next(p[0]), g = gainSm.next(gain);
      for (size_t c = 0; c < channels; ++c) {
        float& x = io.getChannelPointer(c)[i];
        filter[c].set(hz, 0.707f);
        filter[c].process(x);
        x = filter[c].lp * g;
      }
    }
  }
};

#include <gsdf/plugin.h>

// POSITIONAL: a parameter's index is its identity in every saved session.
// Once this ships, only ever append rows.
static const gsdf::ParamInfo kParamTable[GSDF_NUM_PARAMS] = {
    // id, name, unit, min, max, default -- then the knob's skew, which puts
    // 1 kHz at the middle of its travel instead of five per cent along.
    {"cutoff", "Cutoff", "Hz", 20.0f, 20000.0f, 1000.0f, 0, nullptr, nullptr, 0, true, false, false,
     gsdf::skewForCentre(20.0f, 20000.0f, 1000.0f)},
    {"gain", "Gain", "dB", -24.0f, 24.0f, 0.0f},
};

static const gsdf::PluginDescriptor kDesc = {
    "com.mycompany.myfilter", "My Filter", "My Company", "0.1.0",
    "An effect.",
    "",
    false, // an effect
    kParamTable, GSDF_NUM_PARAMS,
    nullptr, 0, // no factory presets
    "filter",   // the category hosts file it under
};

#include <gsdf/formats.h> // CLAP, and every format this target is built as
```

A few rules hold for every plugin:

- The names are fixed: the DSP is `GsdfDsp`, the descriptor `kDesc`, and
  `GSDF_NUM_PARAMS` is the number of rows in the parameter table.
- `p[i]` in `process()` is parameter `i`'s plain value, in its own units (hertz,
  decibels), held still for the whole block.
- A parameter's position in the table is its identity in saved sessions. Once
  the plugin ships, add new parameters at the end only.
- `process()` runs on the audio thread: no allocation, no locks, no files.
- The same file becomes every format. `formats.h` always includes the CLAP
  wrapper, and the VST3, AU, LV2, AAX or standalone wrapper when the CMake target
  asks for it (`gsdf_add_plugin` and `gsdf_add_standalone` in the generated
  `CMakeLists.txt`).

## 4. Into a DAW

The build puts the outputs in `MyFilter/build/Release` (in `MyFilter/build`
with a single-configuration generator such as Ninja). Copy each one to where
hosts look for it:

| Output | Copy it to |
| --- | --- |
| `MyFilter.clap` | Windows `C:\Program Files\Common Files\CLAP` (or, per user, `C:\Users\<you>\AppData\Local\Programs\Common\CLAP`); macOS `~/Library/Audio/Plug-Ins/CLAP`; Linux `~/.clap` |
| `vst3/MyFilterVST3.vst3`, a folder (on macOS, `MyFilterVST3.vst3` itself) | Windows `C:\Program Files\Common Files\VST3` (or `C:\Users\<you>\AppData\Local\Programs\Common\VST3`); macOS `~/Library/Audio/Plug-Ins/VST3`; Linux `~/.vst3` |
| `MyFilterAU.component` (macOS) | `~/Library/Audio/Plug-Ins/Components` |
| `MyFilterLV2.lv2` (a folder) | Windows `C:\Users\<you>\AppData\Roaming\LV2`; macOS `~/Library/Audio/Plug-Ins/LV2`; Linux `~/.lv2` |
| `aax/MyFilterAAX.aaxplugin`, a folder (on macOS, `MyFilterAAX.aaxplugin`), only when the build was given Avid's AAX SDK | Windows `C:\Program Files\Common Files\Avid\Audio\Plug-Ins`; macOS `/Library/Application Support/Avid/Audio/Plug-Ins`. A developer build of Pro Tools loads it as built, a retail one only once it is signed |

Then rescan plugins in the DAW. A plugin with no editor of its own opens the
native editor: one control per parameter, drawn by the SDK. To run the plugin
without a DAW, start `MyFilterApp`; `MyFilterApp --help` lists what it can do.

## 5. Write the next one with a coding agent

Coding agents write good C++, but against a library they have not seen they
invent: a class that sounds right and does not exist, or a real class given
another library's method. The SDK ships two things that stop that, for Claude
Code, Codex, Cursor, Antigravity and any other agent that reads skills or
speaks MCP:

- **The skill** goes into the agent's own context: the shape of a plugin, the
  rules that cannot be guessed from the API, and how to work here. Look a name
  up before writing it, start from a generated project, and do not call a
  plugin done until its checks pass.
- **The MCP server** gives the agent tools to look the API up instead of
  guessing: `gsdf_search` (does this name exist, and where),
  `gsdf_declaration` (its real declaration and comment), `gsdf_header`,
  `gsdf_headers`, `gsdf_example` (a complete working plugin) and
  `gsdf_rules`. It runs from your SDK checkout, only ever reads it, and has
  no dependencies.

Both need Node.js, which the server runs on. GSDF sets them up for Claude
Code: `gsdf kit link`, run in a project, adds the server and the skill.

Another agent takes the same server: add this to its MCP configuration, with the
full path that `gsdf kit path` prints in place of `/path/to/sdk` (JSON does not
expand `$HOME`), and copy the kit's `skills/gsdf-sdk` folder into the agent's
skills folder.

```json
{
  "mcpServers": {
    "gsdf-sdk": {
      "command": "node",
      "args": ["/path/to/sdk/../scripts/mcp-server.mjs"]
    }
  }
}
```

### Try it

Open `MyFilter/` in the agent and ask for something real:

> Add a Mix parameter that blends the filtered signal with the dry input, then
> build the plugin and run ctest.

With the skill and the server in place, the agent should look names up before
it writes them (you will see it call `gsdf_search` or `gsdf_declaration`),
and build and run the checks before it calls the plugin done. If it does
neither, check that `gsdf-sdk` is in its list of MCP servers.

## Where next

- [Parameters and state](parameters-and-state.md): ranges, steps, groups, and
  what a session saves.
- [The native editor](native-editor.md) or [the web editor](web-editor.md): a
  face of its own.
- [Testing your plugin](testing.md): the validators a host vendor runs first.
- [Platforms and formats](platforms-and-formats.md): what runs where.
- [Writing plugins with a coding agent](../../README.md#writing-plugins-with-a-coding-agent),
  in the README: `llms.txt`, and what each MCP tool answers.
