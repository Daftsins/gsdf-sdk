// The presetOptions hook and the state codec in the CLAP wrapper (clap_wrapper.h): readable presets
// by parameter id, in the folder the plugin names. A tiny plugin built from <gsdf/plugin.h> and
// <gsdf/clap_wrapper.h> only (no formats.h, so no entry point). Plain main, exit 0 = pass, one line
// per check, writes only under a fresh temp folder it removes. Run by tests/test_sdk.sh, which also
// compiles preset_codec_nohook_test.cpp: this file again, with the hook left out.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#define GSDF_NUM_PARAMS 3
#include <gsdf/dsp.h>
#include <gsdf/state_bag.h>
#include <gsdf/user_presets.h>

static std::string g_folder;  // where the hook says the presets go

struct GsdfDsp {
  std::string note;  // the DSP's own state, in the bag
  void prepare(const gsdf::ProcessSpec&) {}
  template <typename Sample>
  void process(gsdf::AudioBlock<Sample>&, const float*) {}
#ifndef GSDF_TEST_NO_PRESET_OPTIONS
  static gsdf::PresetOptions presetOptions(const char* vendor, const char* plugin) {
    // The wrapper hands over the descriptor's vendor and name.
    if (std::strcmp(vendor, "Codec Vendor") != 0 || std::strcmp(plugin, "Codec Test") != 0) return {};
    gsdf::PresetOptions o;
    o.userFolder = g_folder;
    o.readable = true;
    return o;
  }
#endif
  void saveState(gsdf::StateBag& bag) const { bag.setString("note", note); }
  void loadState(const gsdf::StateBag& bag) { note = bag.getString("note"); }
};

#include <gsdf/plugin.h>

static const gsdf::ParamInfo kParamTable[GSDF_NUM_PARAMS] = {
    {"gain", "Gain", "dB", -60.0f, 12.0f, 0.0f, 0},
    {"mix", "Mix", "%", 0.0f, 100.0f, 50.0f, 0},
    {"mode", "Mode", "", 0.0f, 3.0f, 1.0f, 4},  // four positions, 0..3: stepCount counts positions
};

static const gsdf::PluginDescriptor kDesc = {
    "dev.gsdf.test.codec", "Codec Test", "Codec Vendor", "1.0.0", "", "", false, kParamTable, GSDF_NUM_PARAMS,
};

#include <gsdf/clap_wrapper.h>
#include <gsdf/gfx/preset_bar.h>

namespace fs = std::filesystem;
using namespace gsdf;
using namespace gsdf::clapwrap;

static int g_failed = 0;
static void check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "  ok  " : "  FAIL", what);
  if (!ok) ++g_failed;
}

static std::string slurp(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}
static void spit(const std::string& path, const std::string& text) {
  fs::create_directories(fs::path(path).parent_path());
  std::ofstream(path, std::ios::binary) << text;
}

static std::string textPreset(const char* name, const char* paramsBody) {
  return std::string("{\"gsdfPreset\": 1, \"name\": \"") + name + "\", \"plugin\": \"dev.gsdf.test.codec\", \"params\": {" +
         paramsBody + "}, \"state\": {}}";
}

static void setParams(Instance* inst, float gain, float mix, float mode) {
  inst->params[0] = gain;
  inst->params[1] = mix;
  inst->params[2] = mode;
}

static bool loadText(Instance* inst, const std::string& file, std::string* why = nullptr) {
  return presetsOf(inst).loadFile(file, false, why);
}

int main() {
  const fs::path root = fs::temp_directory_path() / ("gsdf codec test " + std::to_string((long) std::rand()));
  fs::remove_all(root);
  fs::create_directories(root);
  g_folder = (root / "mine" / "Presets").string();
  // The no-hook build writes to the SDK's default folder, which GSDF_PRESET_ROOT moves under the temp one.
  setenv("GSDF_PRESET_ROOT", (root / "default").string().c_str(), 1);

  const clap_plugin_t* plugin = factoryCreate(nullptr, nullptr, kDesc.id);
  Instance* inst = self(plugin);
  const std::string defaultFolder = defaultUserPresetFolder("Codec Vendor", "Codec Test");

#ifndef GSDF_TEST_NO_PRESET_OPTIONS
  // 1. The hook's folder is the one the identity and the CLAP provider use.
  check(presetIdentity().userFolder == g_folder, "presetIdentity().userFolder is the hook's folder");
  check(existingUserPresetFolder().empty(), "no folder yet: the provider offers none");
  fs::create_directories(g_folder);
  check(existingUserPresetFolder() == g_folder, "existingUserPresetFolder() is the hook's folder once it exists");
  check(presetsOf(inst).store().folder() == g_folder, "the store works in the hook's folder");
  check(presetsOf(inst).store().stateCodec().valid(), "a readable plugin's store has the codec");

  // 2. Saved as text, params listed in table order with exact values.
  setParams(inst, -12.5f, 33.0f, 2.0f);
  inst->dsp.note = "hello";
  std::string why;
  check(presetsOf(inst).saveAs("A", UserPresetStore::IfExists::Fail, &why), "saveAs(\"A\") succeeds");
  const std::string fileA = (fs::path(g_folder) / "A.gsdfpreset").string();
  const std::string textA = slurp(fileA);
  check(!textA.empty() && textA[0] == '{' && textA.compare(0, 4, "SNRP") != 0, "the file is text, not the container");
  PresetMetadata meta;
  PresetSound sound;
  check(decodePresetText((const uint8_t*) textA.data(), textA.size(), &meta, &sound, &why), "the text decodes");
  check(sound.params.size() == 3 && sound.params[0].first == "gain" && sound.params[1].first == "mix" &&
            sound.params[2].first == "mode",
        "params are gain, mix, mode in table order");
  check(sound.params.size() == 3 && sound.params[0].second == -12.5f && sound.params[1].second == 33.0f &&
            sound.params[2].second == 2.0f,
        "with the exact values");
  check(sound.bag.getString("note") == "hello", "the DSP's own state is in the file");

  // The same file loads back into a different sound.
  setParams(inst, 0.0f, 0.0f, 0.0f);
  inst->dsp.note = "other";
  check(loadText(inst, fileA, &why), "the saved text loads");
  check((float) inst->params[0] == -12.5f && (float) inst->params[1] == 33.0f && (float) inst->params[2] == 2.0f &&
            inst->dsp.note == "hello",
        "and restores every value and the DSP's state");

  // 3. Missing, unknown, out of range.
  setParams(inst, 5.0f, 80.0f, 3.0f);
  const std::string fileB = (fs::path(g_folder) / "B.gsdfpreset").string();
  spit(fileB, textPreset("B", "\"gain\": -12"));
  check(loadText(inst, fileB, &why), "a file with only gain loads");
  check((float) inst->params[0] == -12.0f && (float) inst->params[1] == 50.0f && (float) inst->params[2] == 1.0f,
        "gain -12; mix and mode take their defaults (50, 1)");
  setParams(inst, 5.0f, 80.0f, 3.0f);
  spit(fileB, textPreset("B", "\"gain\": -12, \"tone\": 3"));
  check(loadText(inst, fileB, &why), "an unknown id does not refuse the load");
  check((float) inst->params[0] == -12.0f && (float) inst->params[1] == 50.0f && (float) inst->params[2] == 1.0f,
        "and changes nothing: the same result");
  spit(fileB, textPreset("B", "\"gain\": 99, \"mix\": -5, \"mode\": 7"));
  check(loadText(inst, fileB, &why), "out of range values load");
  check((float) inst->params[0] == 12.0f && (float) inst->params[1] == 0.0f && (float) inst->params[2] == 3.0f,
        "clamped to the range (12, 0, 3)");
  spit(fileB, textPreset("B", "\"mode\": 1.4"));
  check(loadText(inst, fileB, &why) && (float) inst->params[2] == 1.0f, "a stepped value lands on its step");
  inst->dsp.note = "left over";
  spit(fileB, textPreset("B", "\"gain\": 1"));
  check(loadText(inst, fileB, &why) && inst->dsp.note.empty(), "no state in the file: the DSP's state returns to its default");

  // The clamp is in join itself, not only in the load that follows: the blob's own bytes hold the
  // clamped value (the reader clamps again, so only the raw bytes show that join did).
  {
    PresetSound wild;
    wild.params = {{"gain", 99.0f}, {"mix", -5.0f}, {"mode", 7.0f}, {"tone", 3.0f}};
    std::vector<uint8_t> raw;
    float rawValues[3] = {0, 0, 0};
    const bool joined = presetStateCodec().join(wild, raw, &why);
    if (joined && raw.size() >= 12 + sizeof(rawValues)) std::memcpy(rawValues, raw.data() + 12, sizeof(rawValues));
    check(joined && rawValues[0] == 12.0f && rawValues[1] == 0.0f && rawValues[2] == 3.0f,
          "join writes the clamped values into the blob (12, 0, 3)");
  }

  // 4. Blob -> split -> join is the identity on values and bag; a v1 blob still loads.
  setParams(inst, -7.25f, 12.5f, 3.0f);
  inst->dsp.note = "round trip";
  std::vector<uint8_t> blob, blob2;
  check(captureStateBlob(inst, blob), "captureStateBlob");
  const PresetStateCodec codec = presetStateCodec();
  PresetSound split;
  check(codec.split(blob, split, &why) && codec.join(split, blob2, &why), "split then join");
  ParsedState a, b;
  size_t pa = 0, pb = 0;
  auto reader = [](const std::vector<uint8_t>& v, size_t& pos) {
    return [&v, &pos](void* data, size_t size) -> size_t {
      const size_t take = size < v.size() - pos ? size : v.size() - pos;
      if (take) std::memcpy(data, v.data() + pos, take);
      pos += take;
      return take;
    };
  };
  check(readStateBlob(reader(blob, pa), a) && readStateBlob(reader(blob2, pb), b), "both blobs read");
  bool same = true;
  for (int i = 0; i < GSDF_NUM_PARAMS; ++i) same = same && a.values[i] == b.values[i];
  std::vector<uint8_t> bagA, bagB;
  a.bag.serialise(bagA);
  b.bag.serialise(bagB);
  check(same && bagA == bagB && b.haveBag, "the values and the bag are the original's");

  // A v1 blob: header (version 1), three values, nothing else.
  std::vector<uint8_t> v1 = {'S', 'N', 'R', 'S'};
  auto putU32 = [&](uint32_t x) {
    uint8_t t[4];
    std::memcpy(t, &x, 4);
    v1.insert(v1.end(), t, t + 4);
  };
  putU32(1);
  putU32(3);
  for (float f : {-3.0f, 25.0f, 2.0f}) {
    uint8_t t[4];
    std::memcpy(t, &f, 4);
    v1.insert(v1.end(), t, t + 4);
  }
  setParams(inst, 0.0f, 0.0f, 0.0f);
  check(applyOwnState(inst, v1, StateScope::Session, &why), "a v1 blob loads");
  check((float) inst->params[0] == -3.0f && (float) inst->params[1] == 25.0f && (float) inst->params[2] == 2.0f,
        "with its values");
  std::vector<uint8_t> cut(blob.begin(), blob.begin() + 14);
  setParams(inst, 1.0f, 2.0f, 3.0f);
  check(!applyOwnState(inst, cut, StateScope::Session, &why) && (float) inst->params[0] == 1.0f,
        "a truncated blob is refused with nothing applied");

  // The preset bar: a header per subfolder, its presets beneath, entries keeping their user index.
  {
    fs::remove_all(g_folder);
    fs::create_directories(g_folder);
    const std::string root1 = (fs::path(g_folder) / "Root One.gsdfpreset").string();
    spit(root1, textPreset("Root One", "\"gain\": 1"));
    spit((fs::path(g_folder) / "Drums" / "Kicks" / "Deep.gsdfpreset").string(), textPreset("Deep", "\"gain\": -20"));
    spit((fs::path(g_folder) / "Drums" / "Kicks" / "Tight.gsdfpreset").string(), textPreset("Tight", "\"gain\": -10"));
    spit((fs::path(g_folder) / "Bass" / "Sub.gsdfpreset").string(), textPreset("Sub", "\"gain\": -30"));
    PresetManager& manager = presetsOf(inst);
    manager.rescan();
    gfx::PresetBar bar(&manager);
    const gfx::PopupMenu menu = bar.buildMenu();
    std::vector<std::string> rows;  // headers as "[text]", items as text
    for (int i = 0; i < menu.numItems(); ++i) {
      const gfx::PopupItem& it = menu.itemAt(i);
      if (it.isHeader) rows.push_back("[" + it.text + "]");
      else if (!it.isSeparator && it.id >= gfx::PresetBar::kUserBase && it.id < gfx::PresetBar::kUserBase + 1000)
        rows.push_back(it.text);
    }
    const std::vector<std::string> want = {"[User]", "Root One", "[Bass]", "Sub", "[Drums / Kicks]", "Deep", "Tight"};
    std::string got;
    for (const std::string& r : rows) got += r + " | ";
    check(rows.size() >= want.size() && std::equal(want.begin(), want.end(), rows.begin() + (rows.size() - want.size())),
          ("the menu lists the root, then a header per subfolder with its presets: " + got).c_str());
    // Each item loads the file it names (the id is the entry's index, whatever is drawn above it).
    int tightId = 0, subId = 0;
    for (int i = 0; i < menu.numItems(); ++i) {
      if (menu.itemAt(i).text == "Tight") tightId = menu.itemAt(i).id;
      if (menu.itemAt(i).text == "Sub") subId = menu.itemAt(i).id;
    }
    check(tightId && bar.perform(tightId) && (float) inst->params[0] == -10.0f, "picking Tight under Drums / Kicks loads Tight");
    check(subId && bar.perform(subId) && (float) inst->params[0] == -30.0f, "picking Sub under Bass loads Sub");
    // Previous and next walk the same combined order as the entries.
    check(manager.loadNext(&why) && manager.store().entries()[(size_t) manager.itemAt(manager.currentIndex()).userIndex].metadata.name == "Deep",
          "next from Sub (last of Bass) is the first of Drums / Kicks");
    check(manager.loadPrevious(&why) && (float) inst->params[0] == -30.0f, "previous goes back to Sub");
    // Save As saves to the root, even with a grouped preset selected.
    check(manager.saveAs("From Bar", UserPresetStore::IfExists::Fail, &why) &&
              fs::exists(fs::path(g_folder) / "From Bar.gsdfpreset"),
          "Save As writes to the root folder");
  }
#else
  // 5. A DSP without the hook is what it was in 2.0.0.
  check(presetIdentity().userFolder.empty(), "no hook: presetIdentity().userFolder is empty");
  check(presetOptionsOf().userFolder.empty() && !presetOptionsOf().readable, "no hook: default options");
  check(!presetsOf(inst).store().stateCodec().valid(), "no hook: the store has no codec");
  check(presetsOf(inst).store().folder() == defaultFolder, "no hook: the SDK's default folder");
  check(existingUserPresetFolder().empty(), "no hook: no default folder yet");
  std::string why;
  setParams(inst, -6.0f, 20.0f, 2.0f);
  check(presetsOf(inst).saveAs("Plain", UserPresetStore::IfExists::Fail, &why), "saveAs works");
  const std::string path = (fs::path(defaultFolder) / "Plain.gsdfpreset").string();
  const std::string bytes = slurp(path);
  check(bytes.size() > 4 && bytes.compare(0, 4, "SNRP") == 0, "no hook: the file is the binary container (SNRP)");
  check(existingUserPresetFolder() == defaultFolder, "no hook: the provider offers the default folder once it exists");
#endif

  plugin->destroy(plugin);
  fs::remove_all(root);
  std::printf("%s\n", g_failed ? "FAILED" : "all passed");
  return g_failed ? 1 : 0;
}
