# Changelog

The GSDF SDK's own versions. What came before 2.0.0 is the Sonore SDK's history,
kept unchanged in [docs/sonore-history.md](docs/sonore-history.md).

## 4.4.0 — 2026-12-24

- A plugin builds for Windows with mingw-w64 again. `presets::canonicalFolder` (`user_presets.h`) passed a
  `std::wstring` to `pathio::narrow`, which takes a `const wchar_t*`, so no Windows compiler took the header. And
  `uiautomationcore` and `oleaut32` were linked only with `GSDF_GUI=ON`, though the native window that needs them is in
  a plugin without it too: they are linked for every Windows build now, beside `advapi32`. Test:
  `tests/windows_build.sh`, which `test_sdk.sh` runs: a new plugin's CLAP and VST3 are cross-compiled, export their
  entry points and need only DLLs that Windows has. It says so when mingw-w64 is not installed and it skips.
- On a Mac, a key with Command reaches a text field in a plugin's own window: Cmd-V pastes into the field, not into the
  project behind it. A Mac offers such a key to `performKeyEquivalent:` of the window's views and then to the menu,
  and the view had no such method, so a host's menu took every key it knew. The view answers now, only while it is the
  first responder and a text field in it has the focus; a key the field and what holds it leave, and every key without
  a focused field, goes to the host's menu as before. What an input method is composing is committed first. Test:
  `mac_input_selftest`, "keys with Command".
- A VST3 forgets what sounded when the host stops and starts its processing, as a CLAP and an Audio Unit do:
  `setProcessing(1)` did nothing, so an echo or a reverb from before the stop sounded on, and a bounce could begin with
  it. It calls the DSP's `reset()` now, once, when a block ran since, and never `prepare()`. New plugins and the
  getting-started guide have a `reset()`. Tests: `vst3_dirty_test`, `host_reset_test`.
  A VST3 without one, as earlier templates made it, keeps an echo from before a stop until its author adds
  `void reset()` to `GsdfDsp`: clear delay lines, filters and voices there, and allocate nothing.
- An AUv3 tells its DSP that it renders offline (`ctx.offline`, and `spec.offline` at the next `prepare()`), as every
  other format does; the host's `renderingOffline` was never looked at. A DSP that raises its quality for a bounce now
  does so in an AUv3 too. Test: `host_reset_test`.
- Text cut at the left by its clip is drawn without a pointer sum that leaves its buffer (`gfx/font.h`): a negative
  offset went through `size_t`, the right address and undefined behaviour, which `-fsanitize=pointer-overflow`
  reports. The pixels are the same. Test: `font_clip_test`, built with that check.
- An Audio Unit effect is heard in a host that hands its input over in buffers of its own, as REAPER does. `render`
  (`au_wrapper.h`) pulled the input through the host's output list, so the DSP worked in the old, empty buffers and the
  plugin was silent. It pulls through a list of its own now, as the AUv3 did already. Test: `au_input_test`.
- On Windows a plugin with a licence slot can be closed while its check is still running, as a host does that scans.
  The check's thread is then the last to hold the library, so `LicenseCache`'s destructor ran on it and joined it: a
  thread waiting for itself, which ended the host (pluginval, about once in 70 openings). It lets go of a thread
  whose check is over now, and waits for one only where that can end (`license_slot.h`). Built with mingw-w64, such a
  plugin stays loaded until the process ends. Test: `license_unload`, with checks of 0 to 50 ms. It ran on Windows with
  Microsoft's compiler; the way of mingw-w64 was only built.

## 4.3.0 — 2026-12-21

- `gsdf::BlockGraph::blockAs<B>(node)`: the block a graph runs, as the struct it was added as (`add<B>` or
  `blockTypeOf<B>()`), for what it reports beyond the `BlockRuntime` members (a counter, a flag). Null when the node is
  out of range or holds another type; read-only (a setting still goes through `setSetting`). Before it, a plugin built
  on a graph had no way to reach a block's instance, so it worked out again what the block already knew. Backed by
  `detail::BlockRuntimeOf<B>::block()`. Test: `tests/sdk/block_graph_test.cpp` part 7 (the instance by type, the same
  one each time, the prepared one the graph runs; null for another type and for no such node).
- The realtime test counts only allocations made on the audio thread, so a plugin's own background work (a licence
  check, the tuning file writer) is no longer blamed on it (`tests/rt_safety_test.cpp`).

## 4.2.0 — 2026-12-20

- The tuning panel: in a tuning build of a plugin that names its tuning table, the plugin's own window shows its
  inner workings, so the owner tunes by hand inside the plugin. Release and normal builds are unchanged: a plugin's
  source preprocessed with the OFF settings is identical before and after, but for the SDK's version string.
- On a web page (`GSDF_UI_HTML`, a UI folder, or the generated page) the wrapper appends the panel to the bridge script
  every webview injects before the page (`<gsdf/tuning_panel.h>`, `tuningctl::panelScript`): `tuning_controls.h`
  redefines `bridgeScript` for the wrapper, as it redefines `kDesc`, so every format, the standalone and the LV2 page
  carry it and the page's HTML is not touched. A collapsible overlay in a shadow root, labelled `tuning build`, with a
  slider and a number box per row over the row's range; a move is `gsdf.begin`/`set`/`end` on the row's
  `tune · <name>` parameter, so the host records it as automation and undo and `kept.txt` follows, and a host change
  comes back through `gsdf.on`. No network and no file: script, CSS and drawing are one string.
- Inner readouts (`<gsdf/tuning_readouts.h>`): a table of `gsdf::TuningReadout` rows `{name, min, max, unit}` and a
  member `gsdf::TuningReadouts<N> readouts_{kReadouts}`, written per block with `readouts_.set(i, value)` or
  `readouts_.setDb(i, gain)`. A normal build's `TuningReadoutsConst` is empty and both calls compile to nothing. In a
  tuning build `TuningReadoutsLive` takes slots on the instance's `TuningReadoutBoard` (32 lock-free atomic floats,
  reached through `TuningControlLink::readouts` while the DSP is constructed, as a `Tuning` binds) and `set` is one
  relaxed store: no lock, allocation or system call. The editor's clock sends the names once per page and the values
  when they move; the panel shows each as a number and a line of its last two seconds over a bar of its range.
  Atomics rather than a page feed: a readout is one float, and a feed needs the DSP to own and expose a `PageFeeds`.
- The SDK-drawn editor lists the rows as its `tune` section (they are host parameters in the group `tune`) and, under
  them, the readouts as lines of text (`gfx::EditorHost::tuningReadouts`, a strip in `gfx::NativeEditor`, generic
  editor only: a plugin's own native face fills its window and is left alone).
- The GSDF Test plugin and GSDF Tuning Test show readouts (the output peak; the applied gain and the output peak), and
  new plugins start with one (`effect.cpp.in`: the output peak; `instrument.cpp.in`: the voices sounding). Tests:
  `tests/sdk/tuning_panel_test.cpp` (the panel in the injected page, the readouts from DSP to page and native text,
  200000 writes from another thread allocating nothing, a bridge move setting the tune parameter and a host change
  reaching the page, the panel's own script run in the SDK's JavaScript engine), `tuning_panel_off_test.cpp` and
  `tuning_panel_notable_test.cpp` (no panel and no readouts in a normal build or without `GSDF_TUNING_TABLE`), and the
  plugins project's `tuning_panel_{panel,move,host,readouts}` (no panel marker in the release binary; a panel move
  renders exactly as the release built with that constant and reaches `kept.txt`; readouts match the rendered audio).
  In a tuning build the `realtime` and `rtguard` audits run the GSDF Test plugin's readout writes. Guide:
  `docs/guides/tuning.md`, "The tuning panel".

Migration: none. To add a readout, include `<gsdf/tuning_readouts.h>`, add the table and the member, and call
`readouts_.set` in `process()`.

## 4.1.0 — 2026-12-20

- Tuning controls, "the plugin is the bench": a plugin opts in with one line after its tuning table,
  `#define GSDF_TUNING_TABLE kTuning` (anywhere before `<gsdf/plugin.h>`). Built with the new CMake option
  `GSDF_TUNING_CONTROLS` (default OFF), `gsdf_add_plugin()` (CLAP, VST3, AU, LV2, AUv3, AAX), `gsdf_add_standalone()` and
  `gsdf_add_rt_test()` define `GSDF_TUNING_CONTROLS=1` and `GSDF_TUNING_DIR="<folder of the first source>/tuning"`; the
  build type, optimisation and NDEBUG are untouched, so a Release tuning build plays like the release. OFF defines
  nothing, and a plugin without the line is unaffected in every build.
- In a tuning build each table row is one more host parameter after the plugin's own (ids from `GSDF_NUM_PARAMS` on,
  named `tune · <name>`, group `tune`, the row's unit, min and max, its value as the default, automatable), in every
  format: `<gsdf/tuning_controls.h>` builds one descriptor holding both and redefines `GSDF_NUM_PARAMS` and `kDesc` to it
  before the wrapper's code, so no format sizes or walks parameters by its own count.
- `gsdf::Tuning<N>` is `TuningControl<N>` there: `operator[]` returns the instance's control as the block's parameter
  snapshot had it (the floats the DSP's `p` points into, after its own), through a link the wrapper hands each Tuning
  built in its DSP's constructor (`TuningControlLink`, `TuningLinkScope`). Two loads per read: no lock, allocation,
  atomic or thread-local on the audio thread. Before the first whole set of values, outside an instance or for another
  table it returns the table's value; a normal build's `TuningConst<N>` is unchanged.
- A thread of each instance's own (`tuningctl::KeptTuningWriter`) writes `GSDF_TUNING_DIR/kept.txt` (a temporary and a
  rename) once the values differ from the table and have rested 500 ms (`kKeptSettleMs`, looked at every 100 ms,
  `kKeptPollMs`), and on close: a header line with the plugin, version, date and table, then one row per line in the
  table's own syntax, each float printed as the shortest literal that reads back exactly (`tuningctl::floatLiteral`).
- State and presets cross between the builds: the blob carries its count, so a release loads a tuning build's state
  (extra values ignored) and a tuning build loads a release's (rows at the table's values).
- The GSDF Test plugin opts in. Tests: `tests/sdk/tuning_controls_test.cpp` (the link, the literals, kept.txt's text and
  writer) and the plugins project's `tuning_controls_{params,release,render,kept,state}` (GSDF Tuning Test, built as the
  tuning build in-process against its release and a release with a moved constant loaded as `.clap` files). Guide:
  `docs/guides/tuning.md`.

Migration: none. To use it, add the `GSDF_TUNING_TABLE` line and configure a second build with
`-DGSDF_TUNING_CONTROLS=ON`. A DSP that reads `tuning_[i]` in a constant expression compiles only in a normal build.

## 4.0.0 — 2026-12-20

- The live dev-tuning build is gone: tuning by ear is manual now. A plugin's by-ear numbers stay rows of its
  `kTuning` table (`gsdf::TuningValue`) read through `gsdf::Tuning<N>`, which is always the table's constants
  (`TuningConst<N>`); to try a value, edit its row, rebuild and listen. `TuningLive`, the file reader
  (`readTuningText`), the `status.txt` writer, `kTuningWatchMs`, `kTuningSmoothMs` and the `GSDF_TUNING_FILE` /
  `GSDF_TUNING_SNAPSHOT_HOOK` paths are removed from `<gsdf/tuning.h>`.
- The CMake option `GSDF_TUNING` is removed: `gsdf_add_plugin()` never defines `GSDF_TUNING_FILE`. A project that still
  passes `-DGSDF_TUNING=ON` builds as a normal build, with a deprecation warning. The new-project `.gitignore` no
  longer lists `build-tune/` and `tuning/status.txt`.
- Tests of the live path are removed (`tests/tuning_define.cmake`, the GSDF Test plugin's `tuning_live*`,
  `tuning_bake*` and `no_tuning*` tests, the reader test); `tests/sdk/tuning_test.cpp` checks the constant table.
  The guide `docs/guides/tuning.md` describes the edit, rebuild, listen loop.

Migration: a plugin that declares `gsdf::Tuning<std::size(kTuning)> tuning_{kTuning};` and calls `prepare`, `advance`
and `operator[]` compiles unchanged. Code that named `TuningLive`, `readTuningText`, `kTuningWatchMs` or
`kTuningSmoothMs` must drop it; a `tuning/values.json` file is no longer read, so copy any value you want into the table.

## 3.4.0 — 2026-12-11

- `gsdf::osc::Receiver::listensBeyondThisMachine()`: true when the receiver was opened with `fromNetwork` (bound to
  every address), false when only this machine can reach it or it is not open. A plugin can show it; the SDK's own
  check uses it instead of sending a datagram across the network.
- The SDK's own tests no longer depend on macOS's Local Network permission: a freshly built test program is blocked from
  the local network until someone answers a prompt, so the network-delivery check failed after rebuilds. The bound
  address is checked every run; delivery is checked when the OS allows it and says so when not.
- `tests/test_sdk.sh` no longer reruns failed tests (`--repeat until-pass:2` hid that failure and would hide any other).
  Without it, a second hidden race showed: the ProgressBar check skipped every tick when its writer thread finished
  first; it now ticks once before testing, and `tests/sdk/progress_source_test.cpp` pins that order.

Migration: none.

## 3.3.0 — 2026-12-10

- `<gsdf/tuning.h>`: numbers worth tuning by ear, in one table in `plugin.cpp` (`gsdf::TuningValue`: name, value, min,
  max, unit, one row per line) read through one member, `gsdf::Tuning<N>`. In a release that is `TuningConst<N>`: the
  table's constants, no path, no reader, no thread. In a dev build it is `TuningLive<N>`: the plugin reads
  `<its source folder>/tuning/values.json` at construction (the first block already plays it), looks at it again every
  100 ms (`kTuningWatchMs`: REQ-58's 500 ms budget less a 186 ms host block and a 30 ms glide) on a thread of its own, and
  hands each good set to the audio thread through `gsdf::Handover`. Every value glides there with a 10 ms time constant
  (`kTuningSmoothMs`, the SDK's `ramp_ms`) and lands exactly.
- A broken file, a name that is not in the table, a value that is not a number or outside its min and max is refused with
  its line and name (`readTuningText`); the previous values keep playing. The reader writes `status.txt` beside the file
  (a tag line `gsdf-tuning-reader/1`, then `loaded <FNV-1a hash of the file>`, `refused ...` or `no file ...`) so a tool
  can tell the plugin heard its write.
- `gsdf_add_plugin()` honours the new CMake option `GSDF_TUNING` (default OFF): ON defines `GSDF_TUNING_FILE` for the
  objects of the CLAP, VST3, AU and LV2 formats as the absolute path of `<folder of the first source>/tuning/values.json`
  and says so at configure time. AUv3 and AAX are never dev builds. Test: `tests/tuning_define.cmake`.

Migration: none.

## 3.2.0 — 2026-12-10

- `<gsdf/block_chain.h>` (`gsdf::BlockChain`, `gsdf::LiveChain`) and `<gsdf/chain_file.h>` (`gsdf::ChainFile`,
  `readChain`, `readChainFile`, `chainText`, `writeChainFile`) are back. 3.0.0 took them out as the Bench's own, but
  a plugin whose stage order the user can change runs on `LiveChain` (its click-free crossover and carried-over
  settings) and a private core built on GSDF used them, so they are general SDK parts. Their tests are back with them
  (`tests/sdk/chain_file_test.cpp`, `block_chain_test.cpp`, `live_chain_test.cpp`, `live_chain_settings_test.cpp`), the
  format-1 sample files now beside them in `tests/sdk/fixtures/chain_file/`.
- Their messages no longer name the Bench: "is not in the block list", "is newer than this SDK reads".
- The Bench itself, `gsdf_add_bench()`, `<gsdf/bench_extras.h>` and `<gsdf/bench_theme.h>` stay removed.

Migration: none for 3.1.0 code. A project that used 2.x's chain file or live chain builds again unchanged, except for
code that matched the old "this Bench" message text.

## 3.1.0 — 2026-12-10

- `gsdf_test_timeouts(DURATIONS <json>)` puts a TIMEOUT on every test of the calling directory from how long the test
  was measured to take. The file holds the measurements and the rule (`TIMEOUT` = measured seconds x factor, rounded up
  to the next 10 s), written by `measure_test_durations.py` from ctest's own cost data. A new test needs
  `measure_test_durations.py --build-dir <build> --out <json> --only-missing`, which adds it and moves no existing limit.
  A test with no measurement gets no TIMEOUT and a status line naming it.
- `gsdf_add_plugin(... FIXTURE)` marks a plugin your tests build and never ship. Every other plugin's bundles are written
  to `<build>/gsdf-products-<config>.json` (what `gsdf kit validate` and `gsdf kit install` read), one file per
  configuration.
- The SDK's own hand-set TIMEOUTs (900, 300, 600, 60, 1800 s, none with a source) are replaced by the helper, and the
  generated project's `verify` and `realtime` tests carry a measured TIMEOUT.

Migration: none needed. A test plugin a project builds for its tests should add `FIXTURE`.

## 3.0.0 — 2026-12-10

The public GSDF Bench left GSDF by the owner's decision of 2026-12-10. Tuning a plugin's sound becomes a GSDF workflow
step done with Claude, with a plugin's tuning values as plain constants in `plugin.cpp`; a private bench keeps its own
copy of what it needs. Public headers went, so this is a new major version. Nothing a shipped plugin used is removed.

Removed:

- The GSDF Bench (`sdk/tools/bench`), `gsdf_add_bench()` and its bundles.
- `<gsdf/bench_extras.h>` (`BenchExtras`, `registerBenchExtras`, `outputLatency`) and `<gsdf/bench_theme.h>`
  (`registerBenchTheme`).
- `GSDF_CORE_BENCH_SOURCES`: a core's `gsdf-core.cmake` may still set it; it is ignored.
- `<gsdf/chain_file.h>`: the `.gsdf` chain file and its `.extras.json` companion.
- `<gsdf/block_chain.h>`: `gsdf::BlockChain` and `gsdf::LiveChain`.

Migration: wire stages as a `gsdf::BlockGraph` in code.

Kept: `<gsdf/blocks.h>`, `<gsdf/block_graph.h>` with `registerBlocks`, `blockList` and `BlockGraphObserver`,
`<gsdf/gfx/png_write.h>`, `gsdf_embed_files`, the phaser.

The sound of every plugin is unchanged: every reference recording and render hash matches, none re-recorded.

## 2.8.0 — 2026-12-09

- `<gsdf/gfx/png_write.h>`: `encodePng` and `writePng` write a Bitmap as a lossless PNG (DEFLATE with fixed Huffman
  codes); plots and screenshots keep their 1 px lines, which JPEG smears. The sound of every plugin is unchanged.
- `BenchExtras::outputLatency()`: an extra whose afterGraph delays what the host gets (lining the output up with something
  later) says by how many samples; GSDF Bench tells the host the graph's latency plus that, so delay compensation stays right
  (`BenchAudio::latency` stays the graph's own). Default 0: the Bench's latency is unchanged. Tested in `bench_extras_audio`.

## 2.7.0 — 2026-12-08

What a plugin with a window per stage needs; the sound of an existing plugin is unchanged.

- Page feeds: `gsdf::PageFeeds` (`<gsdf/page_feed.h>`, up to 32 named feeds of up to 1024 floats, a wait-free triple
  buffer per feed) published from `process()` and read on the page with `gsdf.onFeed(name, cb)`, `gsdf.feed(name)` and
  `gsdf.feeds`, at most at the page tick. A DSP offers its feeds with `const gsdf::PageFeeds& pageFeeds() const`.
- State from the page: `gsdf.setState(key, value)` reaches a DSP's `pageState(key, value)` on the main thread, marks the
  session changed and comes back through `onState`.
- User presets from the page: `gsdf.presetList`, `currentPreset`, `presetModified`, `onPresets`, `savePreset`,
  `savePresetAs`, `renamePreset` and `deletePreset`; `loadPreset` takes any index of the combined list.
  CLAP, VST3, AU, AUv3, AAX and the standalone carry them; LV2's interface does not.
- `gsdf::BlockGraphObserver` and `BlockGraph::setObserver` report every running block's output per slice on the audio
  thread, for a meter per stage.
- `gsdf::LiveChain::setSetting` writes a control into the playing chain from the audio thread, a chain swapped in starts
  at the settings the old one had (same block id and type at the same place), and `LiveChain::setObserver` follows
  the chain that plays.
- Loading a preset or a session while playing can be heard as one crossfade between two settled sounds: a DSP that
  declares `void paramsLoading(const float* values)` hears every whole parameter set (a factory or user preset, a
  session, a host's preset change on the main thread, in every format) before the audio thread sees it, and
  `gsdf::LiveChain::install(chain, LiveChain::Handoff::OwnSettings)` crosses over to a chain built at those values
  while the chain going out keeps the state it had. Moved setting by setting, each on its own ramp, a preset passed
  through states neither end has (a drive still high under an output trim already raised). VST3's program change
  inside `process()` writes the values on the audio thread and is not announced.
- `gsdf::LiveChain::setSetting` takes a chain installed and not yet taken first, so a setting written in the same block
  reaches the newest chain.
- Changes to the sound of a move, never of a settled control: `gsdf::FaderDryWetMix` (the `dry_wet` block) delays its
  dry path before the dry fader instead of after it, so both faders move on lined-up signals in the same samples (the
  dry fade used to reach the output the wet latency late, and a 0 -> 100 % move ended up to latency / ramp length of
  the dry level too loud); `gsdf::LiveChain` warms a chain swapped in for twice its latency instead of once (a
  linear-phase chain answers as far past its latency as before it, and the oversampler's first samples in the
  crossover were up to 2 % of the tone off). A mix or chain that does not move renders bit for bit as before.
- GSDF Bench: a theme hook, `<gsdf/bench_theme.h>`. One `BenchTheme` (registered with `registerBenchTheme`, read with
  `benchTheme()`) supplies the Bench's colour tokens, sizes, four fonts, `LookAndFeel` and the painters of each part
  (header, page chooser, sections, map frame, block boxes with an optional live picture, the extras' boxes, notes, wires,
  ports, hint line, outer frame). Every member has a default that draws what the Bench always drew, so with no theme the
  window is the same pixels. The hook also reaches: the map's sizes, read from `metrics()` as the map lays out (the new
  `BenchMetrics::titleH`, a block's title row, is one); block pictures that move with no extra registered, and
  `BenchHost::blockPeak` returning the peak the Bench collected on its tick (one reader, so a picture and an extra see the
  same number); the section reading (`BenchSectionPart::blocks` and `sampleRate`, filled for the map section) and
  `drawMinimap` (`BenchMinimapPart`: the items and the view); the setting rows' style (`settingStyle()`: `Stacked`, today's,
  or `Filled`, one bar over the whole row painted by `drawSetting` with a `BenchSettingPart`, the label inside and the
  number on the fill's edge, the Bench placing the number so a click on it opens the text box); and `stripSwitchesOff()`
  (a click on a block's title strip switches the block off and on as one undo step, a drag on it still moves the block,
  and the block's own switch is not shown). The defaults draw and behave as before. New ctests: `bench_theme_geometry`,
  `bench_theme_peaks`, `bench_theme_peaks_shared`, `bench_rt_pictures`, `bench_theme_reading`, `bench_theme_parts`.
- Files compiled into the binary: `gsdf_embed_files(<out var> NAME <id> FILES ...)` (`cmake/GsdfSDKHelpers.cmake`, usable from a
  private core's `gsdf-core.cmake`) writes `<build>/gsdf-embedded/<NAME>.cpp` at configure time (reconfigures when an input
  changes) holding each file as literal pieces of 3000 bytes and `const gsdf::EmbeddedFile* NAME(const char* fileName)`
  (`<gsdf/embedded_file.h>`); its literal writer is shared with `gsdf_add_ui` (`cmake/GsdfEmbedLiteral.cmake`).
  `gfx::loadTypefaceBytes(bytes, size)` (`<gsdf/gfx/system_font.h>`) makes a shared typeface of such bytes without a
  copy: null for bytes it cannot read and for a font cut short (a table past the end of the bytes). Tested against
  fontTools' instancer at three `wght` weights (`embedded_font`), and with a scratch `BenchTheme` that every token reaches
  the Bench's window (`bench_theme_tokens`).
- GSDF Bench extras, grown (`<gsdf/bench_extras.h>`; every call a virtual that does nothing by default, so an extra
  written before them compiles and behaves as it did): `BenchExtras::connect(BenchHost&)` hands each window a
  `BenchHost` (`markChanged`, `showPage`, `view`, `chain`, `addTap`, `removeTap`, `blockPeak`, `setBoxes`, `boxTap`).
  Pages: `pageNames`, `attachPage`, `detachPage` (with none the window has no page chooser and is as before). Menus:
  `menuItems` and `menuChosen` on a `BenchMenuTarget` (Block, Wire, Setting, Map or Box). Sections of the companion
  `<name>.extras.json`: `sectionNames`, `sectionsOpened`, `sectionText` (every section not claimed stays byte for byte;
  "map" is the Bench's). Audio: `prepareAudio` on the main thread and `beforeGraph` / `afterGraph` on the audio thread,
  handed a `BenchAudio` (rate, frames, latency, input, sidechain, output, `tap`, `tapChannels`, `setSetting` by block
  id); `BenchHost::addTap` reads the signal at a wire's source end and `BenchHost::blockPeak` a block's output peak.
  Boxes: `BenchBox`, `BenchHost::setBoxes`, `boxTap`, `boxMoved`, `boxInputChanged` and `paintBox` put boxes of the
  extras' own on the map, drawn, selected and moved like a block's and never written to the `.gsdf`.
- `gsdf::LiveChain::setSetting` by block id (`setSetting(blockId, row, value)`), beside the one by index, for an extra
  that sweeps a setting of the playing chain.
- New ctests for the above: `bench_theme_tokens`, `embedded_font` and the Bench's page, menu, section, audio, tap and
  box checks, with `bench_render_plain` holding the plain Bench's pixels (no theme, no extras) as they were.
- `gsdf::Phaser` costs less: both channels now run through each stage on one shared design, with only the two state
  values kept per channel, instead of a section per channel with the design copied across every sample. The
  `sdk_tests` claim against the per-channel version measured 0.76 to 0.81 of its time, over its 0.75 bound, and now
  0.60 to 0.65 (Apple clang 21, arm64, Release). The output is the same bit for bit, in float and in double.

## 2.6.0 — 2026-12-06

GSDF Bench's map gains editing comforts; the sound of an unedited file is unchanged.

- GSDF Bench: undo and redo of every change to the map (add, insert, remove, move, wire, unwire, rewire, splice,
  a setting, bypass, tidy): Mod+Z and Mod+Shift+Z, 64 steps, a gesture (a bar drag, several boxes moved, a delete of
  a selection) one step, a fresh history for each file or session opened; the map and the sound step together,
  crossed over like any edit. O, and "tidy" in the right-click menu, lay the boxes out left to right along the
  signal as one step. The map's keys come from one `gsdf::CommandManager` table, and the right-click menu on empty
  map offers tidy, undo, redo, fit all and the minimap.
- GSDF Bench: Shift-click and a Shift-drag selection box add to the selection (a plain drag still pans), Mod+A
  selects every block. Mod+C, Mod+X and Mod+V copy, cut and paste blocks with their settings, bypass and the wires
  among them as format-2 text on the clipboard (a `// gsdf bench:` comment line keeps the boxes' places; the text is
  still a valid `.gsdf`), also from one Bench into another, with fresh ids at the pointer. Mod+D duplicates the
  selection below itself, fed from the same places and silent until it is wired out. Each is one undo step and has a
  right-click item; the block menu's bypass and remove now act on the whole selection.
- GSDF Bench: sticky notes on the map. "add note" in the right-click menu drops a note at the click; a double click
  writes in it over several lines (Escape or a click away keeps the words), its edge moves it, its corner resizes it,
  Delete removes it. Notes are kept in the version's `<name>.extras.json`, in `map.notes` (`id`, `x`, `y`, `w`, `h`,
  `text`; the map stays format 1 and a map without `notes` has none) and in the session; every other section of the
  companion stays byte for byte and Save As carries the notes. Each change is one undo step. The `gsdf-sdk` skill's
  apply step tells Claude to read every `map.notes[].text` and tell the owner each note by its words and what it did
  about it; a note's place and size are layout only and never go into code.
- GSDF Bench: N over the map opens a search box at the pointer. Typing narrows the block types (those whose name or id
  starts with the text first, then those containing it), Return adds the top match there as a drop would (into the
  wire under it), a click on a listed row adds that one, Escape or a click elsewhere closes it; "search blocks..." in
  the empty map's right-click menu opens it at the click. Every command in the map's table now has a right-click item
  (or the block's own switch for bypass) as well as its key, so a host that keeps keys for itself loses nothing; the
  new ctest `bench_commands` reads the table itself and checks each one reaches the same result by menu as by key, so a
  command added without a menu item fails it.

## 2.5.0 — 2026-12-06

Blocks can be wired as any graph, and both test plugins, the `.gsdf` file and GSDF Bench now run on one; every
render is bit for bit as before (render hashes, the Bench's hashes of every format-1 file, reference recordings and
null checks unchanged). The parallel is retired: still there, deprecated, out of the block list.

- `gsdf::BlockGraph` (`<gsdf/block_graph.h>`): any graph of blocks built in code, between fixed ends `in` (with
  `in.sidechain`, the host's key) and `out`. A second wire out of an output splits it; wires meeting at one input are
  summed in wire order (the first copied, the rest added). `prepare` runs the blocks in signal order (ties in add
  order), skips every block with no path to `out`, and lines up every meeting by delaying each wire to the latest
  arrival at its block; the graph's latency is the latest arrival at `out`. Per-block bypass keeps the block's
  latency, so nothing downstream moves. Settings and bypass live in atomic slots; `process` never allocates, locks
  or touches a file.
- `gsdf::graphWireProblem`, `gsdf::graphBlockIdProblem` (`<gsdf/block_graph.h>`): why a wire or a block id is
  refused (a wire into `in` or out of `out`, a block or input that is not there, the same wire twice, a loop named
  block by block in signal order; an id `in`, `out`, with a dot or used already). `BlockGraph` and a file reader
  share them.
- `gsdf::blocks::DryWet` (`<gsdf/blocks.h>`, id `dry_wet`): two inputs, `dry` and `wet`, met on
  `gsdf::FaderDryWetMix`'s equal-power faders; its row is `Parallel`'s, so a parallel converts with its setting
  unchanged. It is fourth in `gsdf::blockList`, before every registered type.
- `gsdf::BlockType` input ports (`inputs`, `numInputs`, after `create`, defaulting to `in` plus `key` when keyed;
  `gsdf::inputsOf`) and `alignsMainInput` (the block delays its first input itself, `BlockRuntime::prepareAligned`).
  `gsdf::blockListProblem` also refuses an input unnamed, with a dot, or twice.
- `gsdf::BlockIo::second`: a two-input block's second input, lined up and writable (default null).
- GSDF Test and GSDF Test Instrument run on `gsdf::BlockGraph` (the instrument's output gain as a one-block graph),
  with every render unchanged.
- `.gsdf` format 2 (`<gsdf/chain_file.h>`, `gsdf::kChainFormat` is 2): a graph, `{"format": 2, "blocks": [{"id",
  "block", "settings", "bypass"}], "wires": [{"from", "to"}]}`. `bypass` is written only when true; a wire goes from
  `in`, `in.sidechain` or a block to `<id>` (its first input), `<id>.<port>` or `out`, and wires keep their order (the
  sum order). `gsdf::ChainFile` is now `blocks` (`gsdf::ChainBlock`: `id`, `block`, `settings`, `bypass`) and `wires`
  (`gsdf::ChainWire`); its `chain` and a block's `wet` are gone. `readChain` refuses every bad wire on its line in
  `graphWireProblem`'s words (an unknown port, into `in`, out of `out`, twice, a missing block, a loop naming its
  blocks) and an id the graph reserves; `chainFileProblem` checks a model the same way; `chainText` writes the fixed
  form. `gsdf::chainFileOf(graph)`: a `BlockGraph` built in code as the file it would be saved as.
- Format 1 is still read and converted by one walk: each block wired from the one before (a keyed block's key from
  `in.sidechain`), a parallel P fed by X becoming X -> its wet chain -> P.wet and X -> P.dry with P a `dry_wet` at
  P's mix. An id the graph cannot hold (`in`, `out`, one with a dot) becomes the first unused `<id>_2`, `<id>_3`...;
  `gsdf::ChainRead::renamed` lists them. A converted file sounds bit for bit as format 1 did and is saved as format 2.
- `gsdf::BlockChain` (`<gsdf/block_chain.h>`) runs a file's graph on a `gsdf::BlockGraph` (blocks in file order,
  wires connected in order); `settings()` returns the graph as a `ChainFile`. `gsdf::LiveChain` is unchanged.
- The parallel retired: `gsdf::blocks::Parallel` is marked `GSDF_DEPRECATED` ("wire a dry_wet block in a
  gsdf::BlockGraph") and is out of `gsdf::blockList` (now gain, tanh_saturator, ducker, dry_wet). Old plugin code
  that wires it still builds.
- GSDF Bench edits graphs: open a format-1 or format-2 file, add a block wired to nothing, insert one after another
  (it takes over every wire the other fed), connect, disconnect (`wireProblem` says why a wire would be refused,
  changing nothing), bypass, remove a block with its wires, move a setting. Every change crosses over in 10 ms with
  nothing on the audio thread's allocator; a refused file or wire names the reason and the old sound plays on. Save
  and Save As write format 2; a session saved by an older Bench (format-1 text) still loads. The window lists the
  blocks in signal order; dragging to reorder is gone.
- `gsdf::gfx::Component::setZoom` / `zoom()` (`<gsdf/gfx/component.h>`): a component draws its contents scaled, its
  bounds still in its parent's units and its local size `bounds / zoom`. Every mapping follows: `localToParent`,
  `parentToLocal`, `localToRoot`, `rootToLocal`, the new `localAreaToParent` / `parentAreaToLocal` /
  `localAreaToRoot` / `rootAreaToLocal`, hit testing, painting (text rasterised at its drawn size), `repaint` and
  cached images, internal and file drops, the input method's caret, popup anchors, native views and GL surfaces,
  toolbars' customise overlay, menus placed on the desktop and accessibility bounds. A root's zoom takes effect once
  it is in a parent. Nothing changes at zoom 1.
- `Component::mouseScroll(e, dx, dy, precise)` and `Component::mouseMagnify(e, factor)`, routed like the wheel
  (`MouseRouter::mouseScroll`, `MouseRouter::mouseMagnify`), and `MouseEvent::commandDown` (Cmd on macOS, Ctrl
  elsewhere) on them. A component that does not take a scroll gets the vertical axis as `mouseWheel` notches exactly
  as before; the trackpad's notch accumulation (`MouseRouter::kPointsPerNotch`, 12 points) moved from the Cocoa peer
  into the router. Peers: Cocoa sends `scrollingDeltaX/Y` with `hasPreciseScrollingDeltas` and `magnifyWithEvent:`;
  Win32 adds `WM_MOUSEHWHEEL`; X11 buttons 6 and 7 as horizontal notches.
- `gsdf::gfx::ZoomFrame` (`<gsdf/gfx/zoom.h>`): a whole editor laid out once at its design size and zoomed to fit
  its window, centred, nothing clipped at any size. The zoom follows the logical window size; host display scale is
  unchanged.
- `gsdf::zoomedEditorLimits(designW, designH, smallestTextPx, minimumTextPx)` (`<gsdf/plugin.h>`): an
  `EditorConstraints` keeping the design's aspect, its minimum the design scaled so the smallest text is never under
  the floor (rounded up), its maximum the 8192 ceiling brought to the aspect.
- `gsdf::gfx::ZoomCanvas` (`<gsdf/gfx/zoom.h>`): a zoomable, pannable view of one content component. Mod+wheel and
  a pinch zoom around the pointer; Mod+= / Mod+- step by 2^(1/4) (four steps double) between 25 % and 400 %, the low
  end reaching down to what fits the content; Mod+0 is 100 %, Mod+1 fits every child; dragging empty space,
  scrolling (both axes, Shift+wheel sideways) and Alt+arrows pan. Controls inside keep working at any zoom.
- GSDF Bench is a node map that zooms with its window: the whole window is a `ZoomFrame` (a corner drag or a host
  resize grows and shrinks everything together, kept in proportion, never under 9 px text), and its body is a
  `ZoomCanvas` map of fixed `in` (ports `main`, `sidechain`) and `out` and a box per block with its label, a bypass
  switch and its settings inside as bars with number boxes. Wires are dragged from an output to an input (a loop or
  a repeat is refused, the reason on the hint line), clicked to select and deleted; blocks are dragged in from the
  list or double clicked in after the selected one, moved by their title, deleted, bypassed with Mod+B. Positions
  and the view are kept in the version's `<name>.extras.json` (a `map` section, every other section kept as
  written; notes of a block the format-1 reader renamed move to its new id) and in the session (`bench.map`); a
  file or session with none is laid out left to right along the signal. The settings column is gone.
- `gsdf::gfx::ComponentDragger` moves a component by the pointer's travel in its parent's units, so a drag inside a
  zoomed component (`Component::setZoom`) follows the pointer; unchanged at zoom 1.

- `gfx::ZoomFrame::Fill` (`<gsdf/gfx/zoom.h>`) and `zoomedEditorLimits(..., keepAspect = false)`
  (`<gsdf/plugin.h>`): an editor that zooms with its window in any shape. The zoom is the tighter axis's; the content
  is the whole window, its logical size told to the editor through `onLayout`, so the extra room on the other axis
  goes to whatever can use it. GSDF Bench uses it and opens at 626 x 520.
- The middle mouse button (`<gsdf/gfx/component.h>`): `Component::middleDown` / `middleDrag` / `middleUp` and
  `MouseRouter::middleDown` / `middleUp`. A press asks the component under the pointer, then each parent, and the
  first that takes it has the gesture until the release; the left button's capture, focus and drags are untouched.
  The Cocoa (`otherMouse*`, button 2), Win32 (`WM_MBUTTON*`) and X11 (`Button2`) peers deliver it.
  `gfx::ZoomCanvas` takes it and pans, over a child too.

## 2.4.0 — 2026-12-05

New features, nothing removed. Every stage that shapes a test plugin's sound is now an SDK block, and GSDF Test's
mix law, dry-path delay compensation and sidechain-key delay left its `plugin.cpp` for plain SDK classes; both test
plugins render bit for bit as before (render hashes in `tests/plugins/tests/render/`, every rate, block size and
quality).

- `gsdf::equalPowerFaderDb` (`<gsdf/fader_mix.h>`): a mix position (0..100 %) as the dB of its dry or wet fader on
  the equal-power law, its points rounded to 0.01 dB and -60 dB as the silent end.
- `gsdf::FaderDryWetMix` (`<gsdf/fader_mix.h>`): a parallel dry/wet mix on two dB faders that start at their curve
  values and ramp 10 ms, the dry path delayed by the wet chain's latency; the caller runs the wet chain between
  `beginWet` and `process`.
- `gsdf::SidechainKeyDelay` (`<gsdf/sidechain_key.h>`): the host's sidechain key (silence when it does not cover the
  block), at least stereo, delayed by the latency upstream of what it keys.
- `gsdf::blocks::Gain`, `TanhSaturator`, `Ducker`, `Parallel` (`<gsdf/blocks.h>`): the sound-shaping blocks, each an
  SDK DSP class plus its setting rows, with the same `prepare`/`set`/`process`/`reset`/`latencySamples` calls.
- `gsdf::blockList`, `gsdf::BlockType`, `gsdf::BlockRuntime`, `gsdf::BlockIo` (`<gsdf/blocks.h>`): the block types by
  id, the four SDK ones then every registered one, each able to make a runtime instance.
- `gsdf::registerBlocks` (`<gsdf/blocks.h>`): adds block types from outside the SDK, from a static initialiser.
- `gsdf::blockListProblem` (`<gsdf/blocks.h>`): the first thing wrong with a block list (an id twice, a setting id
  twice in one block, a bad row), naming the block and the setting.
- `gsdf::readChain`, `gsdf::chainText`, `gsdf::writeChainFile` (`<gsdf/chain_file.h>`): the `.gsdf` chain file,
  read with comments and written back bit-exact (each number the shortest text that reads back as the same float);
  a broken file is refused with its line and what broke, an unknown block by name; a failed write leaves the old
  file whole.
- `gsdf::BlockChain` (`<gsdf/block_chain.h>`): a chain built from a `.gsdf` out of the block list, making the same
  calls in the same order as a `plugin.cpp` wired from the same blocks (bit for bit alike, sidechain key aligned),
  its settings in atomic slots the editor writes.
- `gsdf::LiveChain` (`<gsdf/block_chain.h>`): swaps one running chain for another while playing, the new one warmed
  for its latency and crossed over linearly in 10 ms, nothing allocated on the audio thread.
- `gsdf::BenchExtras`, `gsdf::registerBenchExtras`, `gsdf::benchExtras` (`<gsdf/bench_extras.h>`): the one hook a
  private Bench plugs into; first registration wins, none registered is null.
- `gsdf_add_bench()` (`cmake/GsdfSDKHelpers.cmake`) and GSDF Bench (`tools/bench/plugin.cpp`): the one effect
  plugin, CLAP, VST3 and AU with no standalone, that opens a `.gsdf`, plays it, tunes its settings, moves, adds and
  removes its blocks (each change crossing over in 10 ms, nothing allocated on the audio thread) and saves it or a
  version beside it with its `.extras.json` carried along untouched; with nothing open it passes audio through bit
  for bit. Built once per build, versioned with the SDK, part of no product's release.
- A private core, with nothing named (`cmake/GsdfSDKHelpers.cmake`): the folder `GSDF_CORE_DIR`, or the `path` that
  `gsdf core set` records (`$GSDF_CORE_FILE`, else `~/.claude/gsdf/core.json`, a configure dependency), holds
  `gsdf-core.cmake`, which defines the INTERFACE target `gsdf_core` and may set `GSDF_CORE_BENCH_SOURCES`.
  `gsdf_add_plugin`, `gsdf_add_standalone` and `gsdf_add_rt_test` link `gsdf_core`, so `plugin.cpp` includes the
  core's headers like the SDK's; `gsdf_add_bench` compiles the Bench sources in, whose static initialisers register
  the core's blocks and its one Bench extra. A folder without `gsdf-core.cmake`, or one defining no `gsdf_core`,
  stops the configure naming the file; with no core nothing changes.

## 2.3.0 — 2026-12-05

New features, nothing removed. The DSP the GSDF test plugins play is now part of the SDK, each piece moved
bit-identical from the test plugins' former module and proven by the reference recordings kept in
`tests/plugins/` (every sample within the recorded tolerance at three rates, three levels and three block sizes).

- `gsdf::SidechainDucker` (`<gsdf/ducker.h>`): a sidechain ducker as a class, the louder its key the further
  its signal is pushed down; moved from the test plugins' former module, bit-identical (reference recordings below).
- `gsdf::OversampledTanhSaturator` (`<gsdf/tanh_saturator.h>`): tanh drive between oversamplers, 2x live and 8x
  offline at one fixed latency of 28 samples; moved from the test plugins' former module, bit-identical
  (reference recordings below).
- `gsdf::SawLadderSynth` (`<gsdf/instruments.h>`): a polyphonic saw synth with a ladder filter and an envelope
  per voice, up to 16 voices; moved from the test plugins' former module, bit-identical (reference recordings below).
- `gsdf::PolySampler` (`<gsdf/instruments.h>`): a polyphonic sampler with a built-in tone that loads a file
  without touching the audio thread; moved from the test plugins' former module, bit-identical (reference
  recordings below).
- `gsdf::GainT::setFaderDecibels` (`<gsdf/shaping.h>`): a fader whose bottom is true silence, so at the
  floor the gain is 0 and not 0.001; above the floor it equals `setGainDecibels`; moved from the test plugins'
  former module, bit-identical (reference recordings below).
- `gsdf::musicPresetFolder` (`<gsdf/user_presets.h>`): `<Music>/<Vendor>/<Plugin>/Presets`, the folder a musician looks in
  (`$GSDF_PRESET_ROOT`, else `$HOME/Music`, else `%USERPROFILE%\Music`); empty with no home.
- `gsdf::musicFolderPresets` (`<gsdf/user_presets.h>`): the one call a plugin's `presetOptions` hook returns to keep
  its presets as readable text files in that folder.
- `gsdf::LicenseSlot` (`<gsdf/license_slot.h>`): what a licence implementation provides: a background `check()` and an
  optional real-time-safe audio hook. Optional header; a plugin that never includes it is unchanged.
- `gsdf::FreeLicense` (`<gsdf/license_slot.h>`): the free default, always licensed, no I/O.
- `gsdf::registerLicenseSlot` (`<gsdf/license_slot.h>`): a private implementation takes the slot by registering itself
  from a static initialiser; the first registration wins.
- `gsdf::licenseSlot` (`<gsdf/license_slot.h>`): the registered slot, else one process-wide `FreeLicense`.
- `gsdf::LicenseCache` (`<gsdf/license_slot.h>`): the answer read once per process on a background thread; `status()` is one
  acquire load and `applyAudioHook` allocates and locks nothing.

## 2.2.1 — 2026-12-05

The SDK is generated and checked against itself: the skill and llms files come from the headers, the lookup is held to the CHANGELOG, and the fork's tests, scripts and headers now agree with it.

- `install.sh` no longer copies build output into the installed kit (`sdk/build*`, `sdk/tools`, `node_modules`, `.DS_Store`);
  it copied the suite's full build.
- The lookup (`scripts/mcp-server.mjs`) is checked against the CHANGELOG: `--check` takes every C++ name in
  the bullets since 2.1.0 and fails when `gsdf_declaration` cannot find it (`GSDF_CHANGELOG` points the
  check at another file, for seeing it fail on a planted name). Found by it, fixed in the lookup: it said
  "Nothing public" for `UserPresetStore` (a `'{'` character literal in `user_presets.h` threw its brace
  count off, so the class looked internal), for `ClapTestHost` (`namespace gsdf::testing {` was not read
  as a namespace), and for `OutputGuard` (declared in `detail`; it is now answered, marked internal).
- The skill and the llms files are generated again: `scripts/llms-txt.mjs` writes `skills/gsdf-sdk/SKILL.md`,
  `llms.txt` and `llms-full.txt` ("Use what the SDK already does", the checklist line, the free-function
  lists and the rules that had been added by hand are in its template), each says it is generated, and
  `npm run verify:llms` fails when any differs from the headers. `tests/test_scripts.sh` runs the Unicode
  generators on UCD 15.0.0 and compares the three tables' hashes.
- The check that no upstream name is left in the SDK (`tests/test_core.py`) now reads what git would ship
  (tracked files and new ones git does not ignore) instead of every file on disk, so build output in the
  ignored `sdk/build/` no longer fails it; a planted name in a tracked file still does.
- Tests adapted to the fork (licensing was removed in 2.0.0):
  - `tests/core_crypto_test.cpp`: removed the `<gsdf/license.h>` include, the "exponentModulo agrees
    with license.h's independent BigInt" cross-check and the "signature verified by license.h"
    checks, because licensing is gone from the SDK (2.0.0); every other check is unchanged.
- Fixed: **service discovery heard nothing.** `parseAdvertisement` checked the header with the length
  of Sonore's `SONORE-NSD 1\n` (13) written as a number; the rename made the header `GSDF-NSD 1\n`
  (11), so every advertisement was refused. The length now comes from the header itself
  (`ipcdetail::kAdvertisementHeader`). Found by `system` ("an advertiser is found", "control characters").
- Fixed: **a generated plugin could not find its SDK.** `cmake/templates/CMakeLists.txt.in` asked for
  `find_package(GsdfSDK 1.0)`, and the version file accepts the same major only, so a project from
  `gsdf_new_plugin` was refused by the 2.x SDK it came from. The generator now writes the SDK's own major
  (read from its `version.h`); the install notes in `README.md`, `CMakeLists.txt` and
  `GsdfSDKConfig.cmake.in` say 2.0. Found by `install_consume`.
- Tests adapted to the fork:
  - `tests/install_consume.cmake`: asks for `<major>.0` of the SDK's own version (new `-DSDK_VERSION`,
    from `CMakeLists.txt`) instead of the 1.0 it asked of Sonore's 1.x SDK, because 2.0.0 is a new major.
  - `tests/lv2_host_test.cpp`: the `uiControl` input buffer is zero-initialised. It was connected from the
    first `run()` uninitialised, and the plugin walked stale stack bytes as an atom sequence whenever they
    happened to read as `atom:Sequence` (a bus error in `lv2_showcase` and `lv2_sidechain` under `ctest -j`,
    in `gsdf::lv2::run`). A host owes an input port a valid atom; the test now does. No expected value changed.
  - `tests/plugin_state_test.cpp` ("sorted by name, case-blind, blacklisted last", "categories from each
    format's words", "the format column"): the expected row order now has "GSDF Test Gain" and "GSDF Test
    Stereo" before "Mid Delay", with the category and format columns to match. A consequence of the 2.0.0
    rename: the test plugins were "Sonore Test …", which sorted after "Mid Delay". The sort is unchanged.
- The suite runs with `CI=1` (GSDF's `tests/test_sdk.sh`), as Sonore's CI did, so the relative-cost bounds
  in `sdk_tests.cpp` are printed but not judged. Measured on this Mac (arm64): the shared phaser takes
  0.78-0.79 of the per-channel version's time against a bound of 0.75 (`sdk_tests.cpp:5821`); no bound changed.
- Known on a Mac with the application firewall on (this machine), nothing changed: `sdk_tests`' "...and
  hears the network when the plugin asks to" (`osc::Receiver` opened for the network, a datagram sent to
  the machine's own LAN address, 200 polls 1 ms apart) fails on its first try under `ctest -j` in about
  half the runs and passes on ctest's retry and alone. The firewall vets that datagram in user space
  (`socketfilterfw`); with every core busy it arrived after 0.2-2.3 s in a scratch bench (alone: 4-13 ms).
  No other test shares the socket (ports are picked by the system), so no `RESOURCE_LOCK`; the wait is
  the test's own and stays.
- The AU leg of the suite: `hosting`, `instances` and `fuzz_hosted` load every AU the build made, and
  macOS loads an AU through its registry, not by file. GSDF's `tests/test_sdk.sh` now installs the built
  `.component`s as the SDK's CI does (`sdk.yml`, "Install and register the AUs"), waits for `auval -l` to
  list them, and removes exactly those it installed afterwards.
- The SDK's own tests, scripts, package.json and CI are back from the fork commit (renamed); the
  licensing tests stay out with licensing: `license_test.cpp`, `licence_overlay_test.cpp`.
- Fixed: the vendored minimp3 and stb_vorbis tested the old `SONORE_CODEC_CPP_LINKAGE` name, so
  `audiofile_codecs.h` never switched off their C linkage; they now test `GSDF_CODEC_CPP_LINKAGE`.
- Scripts adapted to GSDF (`scripts/`; GSDF's `tests/test_scripts.sh` runs every `package.json` entry):
  - `reaper-host-test.mjs`: when REAPER (or the built `render_tool.exe`) is not found it prints
    `not run: REAPER not found` and exits **77**, the code automake and CTest (`SKIP_RETURN_CODE`) read as
    "not run". Sonore's exited 0 with "SKIP", which every caller read as a pass. No script calls it; the
    check itself still drives the Windows build only.
  - `sdk-verify.mjs`: the clap-validator and pluginval leg ran on Windows only. It now finds the tools in
    `sdk/tools/` first, then in `plugin-kit/tools/bin/` (where `gsdf kit tools` puts the platform's
    build), and finds the plugin files where the platform's build puts them (`build/` on macOS and Linux,
    `build/Release/` on Windows). The format matrix counts macOS's `.vst3` and `.component`. A missing
    validator still SKIPS loudly.
  - `fetch-doxygen.mjs`: a macOS branch. It downloads the official `Doxygen-1.9.8.dmg` from the release
    the Windows zip comes from, refuses it unless its SHA-256 matches (measured 2026-12-05, written beside
    the constant), mounts it read-only, copies `Doxygen.app`'s `doxygen` to `sdk/tools/doxygen/` and
    detaches. That binary is x86_64 and runs under Rosetta on Apple silicon. `docs.mjs` messages follow.
  - `docs.mjs`: `AREAS` no longer lists the removed `license.h` and `license_runtime.h`; `handover.h` is in
    "System, devices and network" and `testing/clap_test_host.h`, `testing/rtguard.h`,
    `testing/scratch_dir.h` in "Applications" (they carry the testing guide).
  - `sdk-verify.mjs`: the ctest leg runs with `CI=1` (as CI does; `sdk_tests` then prints its relative-cost
    bounds without judging them) and, on macOS, installs the build's `.component` bundles that are not
    already installed, waits until `auval -l` lists them, and removes exactly those after ctest. Without
    that `hosting`, `instances` and `fuzz_hosted` could not load an AU ("could not load GsdfArpAU").
  - `tests/au_shim/CoreAudio/CoreAudio.h`: also declares `kAudioObjectPropertyElementMain` when
    `MAC_OS_VERSION_12_0` is defined, which is when `audio_coreaudio.h` stops defining it from `...Master`.
    On a Mac the system's availability macros are present, so `apple_syntax.cpp` failed to parse.
  - `header-rules.mjs`, `namespace-rules.mjs`, `unclaimed.mjs`: the SDK folder came from
    `new URL("..", import.meta.url).pathname`, which keeps a space percent-encoded (`PLUGIN%20DEV`), so the
    scripts could not open a file in a folder whose path has a space. They use node's `url.fileURLToPath`, as the
    other scripts already did.
  - `feature-map.mjs`, `unclaimed.mjs`: rows for the 2.1.0/2.2.0 public types the maps did not know
    (`IntegerDelayLine`, `QualityPair`, `Handover`, `PresetOptions` with `PresetSound` and
    `PresetStateCodec`); `HasPresetOptions`, `HasOutputLimit` (detectors) and `ParsedState` (plain data)
    are listed as not capabilities, with the reason.
- Fixed: **the API reference was empty in a folder whose path has a space.** `docs/Doxyfile` gave Doxygen
  its input paths unquoted, so Doxygen split `.../PLUGIN DEV/...` into two sources that do not exist,
  processed no file and the check passed names against nothing. The paths are quoted.

## 2.2.0 — 2026-12-04

General pieces that plugins had each carried a copy of, and a stricter audio-thread check. Nothing is
removed, and a plugin that changes nothing builds and sounds exactly as on 2.1.0.

- **A commented-JSON reader that knows its lines (`parseCommentedJson`).** `gsdf::CommentedJson`
  reads JSON with comments and reports a fault with its line and word. `JsonValue::parse` is unchanged
  and still strict.
- **`paramLockProblem`.** Compares a parameter table with a locked one and says in words what moved
  (removed, reordered, re-ranged, changed), with the row.
- **`IntegerDelayLine`.** A whole-sample delay in `dsp.h`, with `tap` and a per-block `process`.
- **`QualityPair<Live, Offline>`.** Two processors of equal latency switched with a fade, in
  `resample.h`. `<gsdf/resample.h>` now compiles on its own (it pulls in `dsp.h`).
- **An output-level limit.** A DSP that defines `float outputLimit() const` has a finite block muted
  when a sample passes it. New `OutputGuard::limitTrips` and `samplesWithin`; NaN and infinity keep
  counting in `trips`. Without the hook nothing changes.
- **`renderVoices(voices, block, midi[, expression])`.** The block form of the voice renderer; both
  forms share one loop.
- **`Handover<T>`.** Lock-free hand-over of a built object from a loader thread to the audio thread
  (`<gsdf/handover.h>`).
- **An in-process CLAP test host.** `gsdf::testing::ClapTestHost` in `<gsdf/testing/clap_test_host.h>`,
  with `gsdf_use_test_host(target)` in CMake.
- **An audio-thread guard on macOS.** `gsdf_add_rt_test` counts malloc, free, lock and file calls as
  well as `operator new`, prints the counts and the first calling frames on a violation, and takes
  `--rates` and `--blocks` for the grid. `gsdf_use_rtguard(target)` is for your own tests. Other
  systems still count `operator new` only. Because the audit is stricter, a plugin that allocates or
  locks on the audio thread, and passed before, can now fail it; the fix is in the plugin.
- **`makeScratchDir(prefix)`.** A new, empty temp folder for a test, claimed so that two copies of
  the same test started in the same second (`ctest -j`, native beside x86_64) never share one
  (`<gsdf/testing/scratch_dir.h>`).

## 2.1.0 — 2026-12-04

Readable presets, in a folder the plugin chooses. Nothing is removed, and a plugin that
changes nothing behaves exactly as in 2.0.0 (same folder, binary files, same blobs).

- **Readable text presets, opt-in through `presetOptions`.** A DSP that declares
  `static gsdf::PresetOptions presetOptions(const char* vendor, const char* plugin)` with
  `readable = true` saves presets as JSON text by parameter id, through a state codec the
  wrapper supplies. Loading a text preset applies it with one rule shared with factory
  presets: a missing id takes its default, an unknown id is ignored, an out-of-range value
  is clamped. Binary presets are still read, side by side with text ones.
- **A plugin-chosen preset folder.** `PresetOptions::userFolder` replaces the default, for
  the store and for the CLAP preset-discovery provider, so a host indexes what the plugin
  writes. A `presetOptions` of any other shape is a compile error, not a silent default.
- **Subfolders are groups** in `UserPresetStore` (`Entry::group`, relative `fileName`,
  `save(..., group)`) and in the preset bar, which lists each group under a header
  ("Drums / Kicks").
- **One blob reader.** Session load and the preset codec's split read the state blob through
  `readStateBlob`; two parsers of one format had drifted before. Refusals and the
  nothing-applied-before-the-whole-blob-parsed ordering are unchanged.

## 2.0.0 — 2026-12-04

The first GSDF SDK: the Sonore SDK at upstream commit `530e3662ef20`, made our own.

- **Renamed, a clean break.** `sonore::` → `gsdf::`, `<sonore/...>` → `<gsdf/...>`,
  `SONORE_*` → `GSDF_*`, `sonore_add_plugin` and the other CMake functions →
  `gsdf_*`, `SonoreSDKHelpers.cmake` → `GsdfSDKHelpers.cmake`, the `sonore-sdk`
  lookup server and skill → `gsdf-sdk`, `window.sonore` → `window.gsdf`. Default
  bundle ids are `dev.gsdf.<target>`, LV2 URIs `urn:gsdf:`, and an AU or AAX
  built without its own codes registers as manufacturer `Gsdf`. No compatibility
  names: nothing had been built on the old ones.
- **Sonorie's marketplace licensing removed** (`license.h`, `license_runtime.h`
  and the CLAP wrapper's licence gate). Products bring their own licensing.
- **The CLAP bundle is signed on macOS** like the other bundles (was GSDF patch 0002).
- **`GainT` renders the same at every block size.** A ramp crossing a block edge
  was carried as `start + step * n` but stepped as `g += step` inside the block;
  the two round differently, so a 10 ms ramp rendered up to 1.01e-5 of peak
  differently at 96 kHz depending on the host's buffer size.
