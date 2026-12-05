# Presets: where they live, and the fixtures

## Where presets live
GSDF Test saves one readable text file per preset, named after it, in
`~/Music/<Company>/<Plugin>/Presets/` (for the test plugin: `~/Music/Daftsins/GSDF Test/Presets/`).
The Music folder is where a musician looks; the SDK's own default is buried in `~/Library`.
Subfolders show up as groups in the preset bar, and a preset keeps its folder when it is renamed
or overwritten. `GSDF_PRESET_ROOT`, when set, replaces `~/Music` (tests and portable installs).
The one call that does this is `gsdf::musicFolderPresets` (`<gsdf/user_presets.h>`), returned by the
plugin's `presetOptions` hook.

## The file
JSON, one value per parameter id, plain units (dB, percent), written exactly (the plugin id in it is frozen
saved identity):

```json
{
  "gsdfPreset": 1,
  "oldestReader": 1,
  "name": "Warm Glue",
  "plugin": "com.daftsins.gsdfcoretest",
  "params": {
    "gain": -7.5,
    "mix": 25,
    "drive": 6.5,
    "duck": 30
  }
}
```
A parameter the file lacks takes its default; an id the plugin does not know is ignored; a value
outside the range is clamped. A file from a newer format version (`oldestReader` above this
plugin's) is refused, with a reason, and the sound is left as it was.

## Fixtures
- `fixtures/<version>/` holds a preset from that release and `expected.json`, the values it must
  load as. `ctest -R preset_fixtures` loads every folder.
- At every release run `gsdftest_presets save-fixture presets/fixtures/<version>` from the build
  folder. Never edit or regenerate an existing fixture.
- `tests/presets/fixtures/` holds hand-written files (missing, unknown, out of range, newer format,
  not a preset) for `ctest -R preset_edge`.

## Presets from 0.1.0
0.1.0's preset bar wrote binary files to the preset folder of the product it was then named after (a `Test` folder under `~/Library/Audio/Presets/Daftsins/`). They are
not moved for you. Copy them into the new Presets folder and they load as they always did; the
`fixtures/0.1.0` fixture proves it.
