# The web editor

A plugin's face as an HTML page, shown in the operating system's webview and
wired to the plugin through `window.gsdf`. A browser preview that provides
the same bridge shows the page exactly as a DAW will.

## Supplying the page

Before the last include, define `GSDF_UI_HTML` as the whole HTML document,
and `GSDF_UI_WIDTH` and `GSDF_UI_HEIGHT` as its size (700 by 420 when left
out). A plugin with a page opens it in the webview, as long as
`PluginDescriptor::editor` is left at `gsdf::EditorKind::Auto`.

```cpp
// test-run
#define GSDF_NUM_PARAMS 2
#include <gsdf/dsp.h>

struct GsdfDsp {
  gsdf::Smooth driveSm;

  void prepare(const gsdf::ProcessSpec& spec) {
    driveSm.setup((float) spec.sampleRate, 12.0f);
    driveSm.snap(1.0f);
  }

  void process(gsdf::AudioBlock<float>& io, const float* p) {
    const float out = gsdf::dbToGain(p[1]);
    for (size_t i = 0; i < io.getNumSamples(); ++i) {
      const float drive = driveSm.next(p[0]);
      for (size_t c = 0; c < io.getNumChannels(); ++c) {
        float& x = io.getChannelPointer(c)[i];
        x = std::tanh(x * drive) * out;
      }
    }
  }
};

#include <gsdf/plugin.h>

static const gsdf::ParamInfo kParamTable[GSDF_NUM_PARAMS] = {
    {"drive", "Drive", "x", 1.0f, 20.0f, 2.0f},
    {"output", "Output", "dB", -24.0f, 12.0f, 0.0f},
};

static const gsdf::PluginDescriptor kDesc = {
    "com.mycompany.webdrive", "Web Drive", "My Company", "1.0.0",
    "A drive with a page for a face.", "",
    false, kParamTable, GSDF_NUM_PARAMS,
};

#define GSDF_UI_WIDTH 420
#define GSDF_UI_HEIGHT 160
#define GSDF_UI_HTML R"HTML(<!doctype html><html><head><meta charset="utf-8">
<style>body{margin:0;padding:16px;font:13px system-ui,sans-serif;background:#16181c;color:#e6e6e6}
label{display:flex;gap:12px;align-items:center;margin:8px 0}input{flex:1}</style></head>
<body><div id="rows"></div><script>
window.addEventListener('gsdf:ready', function () {
  var rows = document.getElementById('rows');
  gsdf.params.forEach(function (p, i) {
    var label = document.createElement('label');
    var name = document.createElement('span'); name.textContent = p.label;
    var input = document.createElement('input');
    input.type = 'range'; input.min = 0; input.max = 1; input.step = 0.001;
    var text = document.createElement('span');
    var show = function (v) {
      input.value = gsdf.toNormalised(i, v);
      text.textContent = gsdf.format(i, v); // the host's own text
    };
    // A drag is one gesture: one automation pass, one undo step in the host.
    input.addEventListener('pointerdown', function () { gsdf.begin(i); });
    input.addEventListener('input', function () {
      gsdf.set(i, gsdf.fromNormalised(i, Number(input.value)));
      text.textContent = gsdf.format(i);
    });
    input.addEventListener('change', function () { gsdf.end(i); });
    label.appendChild(name); label.appendChild(input); label.appendChild(text);
    rows.appendChild(label);
    show(p.value);
    // Every change, from this page or from the host's automation.
    gsdf.on(function (values, index, value) { if (index === i) show(value); });
  });
});
</script></body></html>)HTML"

#include <gsdf/formats.h>
```

The page starts work on the `gsdf:ready` event, which fires once the bridge
exists. A knob turned on the page sends the same parameter and gesture events a
host's own control does, so the host records it as automation. Values reach the
audio thread through a lock-free queue.

## What the page gets

| Member | |
| --- | --- |
| `gsdf.name`, `gsdf.vendor`, `gsdf.params` | identity, and every parameter in the plugin's order: `id`, `label`, `unit`, `min`, `max`, `default`, `step`, `skew`, `readOnly`, `value`, `names`, `options` (a stepped control's positions; null for a continuous one), `curve` (`'log'` or `'linear'`), `group` |
| `get(p)`, `set(p, v)` | plain values; a parameter is named by index, id, label or the object itself |
| `begin(p)`, `end(p)` | a gesture around a drag |
| `on(cb)` | `cb(values, index, value)` on any change |
| `format(p, v)`, `toNormalised(p, v)`, `fromNormalised(p, n)` | the host's text, and its automation curve |
| `onLevel(cb)`, `onVU(cb)` | meters, up to about thirty times a second while the level moves (not a clock) |
| `onGR(cb)`, `gr` | gain reduction in positive dB, from a DSP that declares `float gainReduction() const`; 0 from one that does not |
| `onSpectrum(cb, {input})`, `spectrumFrame`, `sampleRate` | the output's spectrum, and the input's when `input` is true: `cb(out, input, sampleRate)`, 256 dBFS values each (`input` is null unless asked for) on a fixed log grid from 20 Hz to 20 kHz, up to about thirty times a second; see *A spectrum on the page* below |
| `noteOn(note, velocity)`, `noteOff(note)`, `onNotes(cb)` | on-screen keyboards for an instrument |
| `presets`, `loadPreset(i)` | factory presets by name, applied in the plugin |
| `chooseFile(purpose)`, `onFile(cb)` | a native file dialog; the path also reaches the DSP's `loadFile(purpose, path)` |
| `state`, `onState(cb)` | the plugin's state beyond its parameters, as strings |
| `contextMenu(p, x, y)` | the HOST's menu for a control: MIDI learn, automation |
| `captureKeys(on)` | take the keyboard for something that reads keys and is not a text field; a focused text field takes it by itself |

In an Audio Unit, `chooseFile` and `contextMenu` do nothing: no dialog opens,
`onFile` is never called, and AU gives a plugin no way to ask its host for a
menu. CLAP and VST3 do both.

The complete list, with types, is `gsdf/gsdf.d.ts`, installed with the
headers: reference it from TypeScript and the compiler checks the page against
it. `npm run verify:bridge-types` checks that file against the bridge `gui.h`
generates, member for member.

## A spectrum on the page

The plugin measures its spectrum only after the page asks. The first
`gsdf.onSpectrum(cb)` turns on the output's feed (`gsdf::SpectrumFeed` in
`spectrum_feed.h`), and `{input: true}` turns on the input's as well. A page
that never calls it costs the audio thread nothing.

Each frame has 256 values in dBFS. Point `i` is at
`20 * 1000^(i / 255)` Hz, from 20 Hz to 20 kHz. A full-scale sine that sits on a
bin reads 0 dBFS, and silence reads -140. The rule is fixed: the mono average
of the channels, a Blackman window about 170 ms long at every rate (8192
samples at 44.1 or 48 kHz), and each point shows the loudest bin inside its
band. A browser preview that measures by the same rule shows an analyzer
exactly as a DAW will.

```js
const c = document.querySelector('canvas'), g = c.getContext('2d');
gsdf.onSpectrum((out) => {
  g.clearRect(0, 0, c.width, c.height);
  g.beginPath();
  out.forEach((db, i) => {
    const x = i / 255 * c.width;
    const y = (12 - Math.max(-96, Math.min(12, db))) / 108 * c.height;
    i ? g.lineTo(x, y) : g.moveTo(x, y);
  });
  g.stroke();
});
```

The frames arrive only when the spectrum changes, so do not use them as a
clock. `gsdf.spectrumFrame` holds the newest frame as `{out, in, sr}`. LV2 does not feed a
spectrum yet, because its interface is a separate module that sees only ports.

## Feeds: numbers from the audio thread

A picture per stage (a level, a curve, a few bands) needs the newest numbers from `process()` on the page.
`gsdf::PageFeeds` (`page_feed.h`, included by `dsp.h`) is the hand-over. The DSP declares each feed by name and
size before it plays, publishes a frame from `process()`, and exposes the set with a const member:

```cpp
struct GsdfDsp {
  gsdf::PageFeeds feeds;
  int level = feeds.add("stage.level", 2);   // [a-z0-9._-], 1..1024 floats
  const gsdf::PageFeeds& pageFeeds() const { return feeds; }
  // in process():  const float frame[2] = {peak, rms};  feeds.publish(level, frame);
};
```

`publish` is wait-free and never allocates. Each feed is a triple buffer, so the page always reads a whole frame
and a slow page costs the audio nothing: the newest frame wins and the older ones are dropped. On the page:

```js
gsdf.onFeed('stage.level', (frame) => draw(frame[0], frame[1]));
```

The plugin sends a frame at most once per page tick (about 30 times a second) and only when a new one was
published; `gsdf.feeds` lists the names, `gsdf.feed(name)` is the last frame or null. The limits are 32 feeds
(a six-column product with two rows of windows and two pictures per window is 24) and 1024 floats a frame (four
times the 256-value spectrum frame). A feed nobody subscribed to costs the page nothing. A graph of blocks reports
each block's output to a `gsdf::BlockGraphObserver` (`BlockGraph::setObserver`, or the same on a `BlockChain` and a
`LiveChain`): measure there, publish a frame per stage, and the page has a window per stage.

## State from the page

`gsdf.setState(key, value)` writes one key of the plugin's own state. A DSP that declares
`void pageState(const char* key, const char* value)` receives it on the main thread (hand anything the audio
thread reads over safely, as `loadFile` does). The session is then marked changed, as a loaded file marks it, and
the new state comes back through `onState`, which is whatever `saveState` writes. The key is at most 64 bytes
and the value at most 4096 (the same bound as the bridge's other free text); a DSP without `pageState` ignores the
call.

## A folder beside the page

A page can bring files: ES modules, a 3D library and its models, textures,
HDRIs, fonts, wasm. Put them in a folder next to the page and compile the
folder into the plugin. Every backend serves it at the page's own address, so
the page loads its files by relative URL, as it would from a web server:

```cmake
gsdf_add_plugin(Orbit SOURCES plugin.cpp
  CLAP Orbit VST3 OrbitVST3
  UI_DIR ui UI_ENTRY index.html)
gsdf_add_standalone(OrbitApp SOURCES plugin.cpp UI_DIR ui UI_ENTRY index.html)
```

With `UI_ENTRY` the page itself comes from the folder, so the source needs no
`GSDF_UI_HTML`; the entry has to sit at the top of the folder. For a target
made by one of the single-format helpers, call `gsdf_add_ui(<target> DIR ui
ENTRY index.html)`. The folder is read at build time, so an edited file is
rebuilt in; a new file is picked up on the next configure, which the build
starts by itself.

```html
<script type="importmap">
  { "imports": { "three": "./vendor/three.module.js" } }
</script>
<script type="module">
  import * as THREE from "three";
  const bytes = await (await fetch("models/knob.glb")).arrayBuffer();
  addEventListener("gsdf:ready", () => { /* build the scene, bind gsdf.on */ });
</script>
```

A module runs before `gsdf:ready` fires, so a module can listen for it.
What the folder holds is answered from memory with its MIME type (a module as
JavaScript, wasm as `application/wasm`); anything else under the page's
address is a 404. Nothing comes from the network: a page still cannot navigate
away, and a CDN address does not resolve inside a plugin. Hidden files
(`.DS_Store`) stay out. The folder ends up in the binary: about 1.3 MB of
three.js and an HDRI embeds in two seconds and compiles in one.

WebGL works in every webview, on the GPU (Direct3D on Windows, Metal on
macOS). Draw when something changed, or at most 30 frames a second while an
animation runs, and stop while `document.hidden` is true: an editor left open
in a DAW otherwise keeps a GPU busy all session. The first frame compiles the
scene's shaders, which on Direct3D takes a second or two for a lit scene;
WebView2 keeps them for the next open. A page should still work if
`getContext("webgl2")` returns null.

## Per platform

- **Windows**: Edge WebView2. Its SDK (BSD-3-Clause) is fetched from nuget.org
  when CMake configures, and linked statically. `GSDF_WEBVIEW2_DIR` (a CMake
  or environment variable) keeps the download where it survives the build, and
  `-DGSDF_GUI=OFF` leaves the webview out. On a machine without the Edge
  runtime, a CLAP or VST3 opens the native editor instead.
- **Linux**: GTK3 and WebKitGTK, loaded at run time, newest WebKit first. The
  plugin loads on distributions with either version, and builds with no GTK
  development packages installed.
- **macOS**: WKWebView, driven through the Objective-C runtime, so a project
  stays plain C++.

On Windows the page is served from memory at an address of the plugin's own,
`https://<plugin id>-<hash>.gsdf.invalid/editor.html`, which never leaves the
process. It reloads like any page, and `localStorage` and IndexedDB work: kept
per plugin (shared by its instances, not by other plugins) and across sessions.
On Linux and macOS a page with a folder is served the same way, under
`gsdf-ui://<plugin id>-<hash>/editor.html`, and on Android under
`https://appassets.gsdf.local/`. A page without a folder is loaded there as a
string, with no address of its own, so a page that has to run on every
platform should not depend on `localStorage` or on reloading itself.

Either way, keep anything the session must restore in a parameter or in the
plugin's own state (what its `saveState` writes; the page reads it as
`gsdf.state` and cannot write it), not in the page's storage: a project moved
to another machine does not carry that.

Only embedded windows are supported: the page lives inside the host's plugin
window, never in a floating one.
