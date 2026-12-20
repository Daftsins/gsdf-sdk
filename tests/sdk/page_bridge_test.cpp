// The page bridge's feeds, state writes and user presets (gui.h, clap_wrapper.h): the parser takes the new messages
// and refuses malformed ones; the generated script defines every new member; and the page's calls drive a real
// PresetManager the way guiOnMessage does, in a fresh temp folder: save as writes one readable file, a second save
// as of the same name is refused with a reason, rename renames the file, delete takes it out of the folder (through
// the store's trash hook), and `__presets` reports each change. Feeds reach the page on its tick, once per new frame.
// A tiny plugin built from <gsdf/plugin.h> and <gsdf/clap_wrapper.h> only (no entry point), as preset_codec_test.cpp.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#define GSDF_NUM_PARAMS 1
#include <gsdf/dsp.h>
#include <gsdf/state_bag.h>
#include <gsdf/user_presets.h>

static std::string g_folder;  // where the DSP's presetOptions says the presets go

struct GsdfDsp {
  std::string note;                 // state the page writes, and the bag holds
  gsdf::PageFeeds feeds;
  int lvl = -1;
  GsdfDsp() { lvl = feeds.add("lvl", 3); }
  void prepare(const gsdf::ProcessSpec&) {}
  template <typename Sample>
  void process(gsdf::AudioBlock<Sample>&, const float*) {}
  static gsdf::PresetOptions presetOptions(const char*, const char*) {
    gsdf::PresetOptions o;
    o.userFolder = g_folder;
    o.readable = true;
    return o;
  }
  const gsdf::PageFeeds& pageFeeds() const { return feeds; }
  void pageState(const char* key, const char* value) {
    if (std::strcmp(key, "note") == 0) note = value;
  }
  void saveState(gsdf::StateBag& bag) const { bag.setString("note", note); }
  void loadState(const gsdf::StateBag& bag) { note = bag.getString("note"); }
};

#include <gsdf/plugin.h>

static const gsdf::ParamInfo kParamTable[GSDF_NUM_PARAMS] = {
    {"gain", "Gain", "dB", -60.0f, 12.0f, 0.0f, 0},
};
static const gsdf::PluginDescriptor kDesc = {
    "dev.gsdf.test.pagebridge", "Page Bridge Test", "Bridge Vendor", "1.0.0", "", "", false, kParamTable, GSDF_NUM_PARAMS,
};

#include <gsdf/clap_wrapper.h>

namespace fs = std::filesystem;
using namespace gsdf;
using namespace gsdf::clapwrap;

static int g_failed = 0;
static void check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "  ok  " : "  FAIL", what);
  if (!ok) ++g_failed;
}
static bool has(const std::string& text, const char* needle) { return text.find(needle) != std::string::npos; }
static std::string slurp(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

static void send(Instance* inst, const char* json) { guiOnMessage(inst, parseBridgeMessage(json)); }

int main() {
  const fs::path root = fs::temp_directory_path() / ("gsdf page bridge test " + std::to_string((long) std::rand()));
  fs::remove_all(root);
  fs::create_directories(root);
  g_folder = (root / "Presets").string();
  setenv("GSDF_PRESET_ROOT", (root / "default").string().c_str(), 1);

  // ---- The parser ----
  {
    BridgeMessage m = parseBridgeMessage("{\"type\":\"feed\",\"name\":\"lvl\",\"on\":1}");
    check(m.kind == BridgeMessage::Kind::Feed && m.name == "lvl" && m.value == 1.0, "feed parses");
    check(parseBridgeMessage("{\"type\":\"feed\",\"on\":1}").kind == BridgeMessage::Kind::None, "feed without a name is refused");
    check(parseBridgeMessage("{\"type\":\"feed\",\"name\":\"\",\"on\":1}").kind == BridgeMessage::Kind::None, "feed with an empty name is refused");
    m = parseBridgeMessage("{\"type\":\"state\",\"key\":\"note\",\"value\":\"hi \\\"there\\\"\"}");
    check(m.kind == BridgeMessage::Kind::SetState && m.name == "note" && m.text == "hi \"there\"", "state parses, value unescaped");
    check(parseBridgeMessage("{\"type\":\"state\",\"key\":\"k\",\"value\":\"\"}").kind == BridgeMessage::Kind::SetState, "an empty value is a value");
    check(parseBridgeMessage("{\"type\":\"state\",\"value\":\"v\"}").kind == BridgeMessage::Kind::None, "state without a key is refused");
    check(parseBridgeMessage("{\"type\":\"state\",\"key\":\"k\"}").kind == BridgeMessage::Kind::None, "state without a value is refused");
    check(parseBridgeMessage("{\"type\":\"state\",\"key\":\"k\",\"value\":5}").kind == BridgeMessage::Kind::None, "a non-string value is refused");
    const std::string longKey(kMaxBridgeKeyBytes + 1, 'k');
    check(parseBridgeMessage("{\"type\":\"state\",\"key\":\"" + longKey + "\",\"value\":\"v\"}").kind == BridgeMessage::Kind::None, "a key over 64 bytes is refused");
    const std::string maxKey(kMaxBridgeKeyBytes, 'k');
    check(parseBridgeMessage("{\"type\":\"state\",\"key\":\"" + maxKey + "\",\"value\":\"v\"}").kind == BridgeMessage::Kind::SetState, "a key of 64 bytes is taken");
    const std::string longValue(kMaxBridgeTextBytes + 1, 'v');
    check(parseBridgeMessage("{\"type\":\"state\",\"key\":\"k\",\"value\":\"" + longValue + "\"}").kind == BridgeMessage::Kind::None, "a value over the cap is refused");
    check(parseBridgeMessage("{\"type\":\"savePreset\"}").kind == BridgeMessage::Kind::SavePreset, "savePreset parses");
    m = parseBridgeMessage("{\"type\":\"savePresetAs\",\"text\":\"Warm\"}");
    check(m.kind == BridgeMessage::Kind::SavePresetAs && m.text == "Warm", "savePresetAs parses");
    check(parseBridgeMessage("{\"type\":\"savePresetAs\"}").kind == BridgeMessage::Kind::None, "savePresetAs without a name is refused");
    m = parseBridgeMessage("{\"type\":\"renamePreset\",\"index\":3,\"text\":\"New\"}");
    check(m.kind == BridgeMessage::Kind::RenamePreset && m.index == 3 && m.text == "New", "renamePreset parses");
    check(parseBridgeMessage("{\"type\":\"renamePreset\",\"text\":\"New\"}").kind == BridgeMessage::Kind::None, "renamePreset without an index is refused");
    check(parseBridgeMessage("{\"type\":\"renamePreset\",\"index\":1}").kind == BridgeMessage::Kind::None, "renamePreset without a name is refused");
    m = parseBridgeMessage("{\"type\":\"deletePreset\",\"index\":2}");
    check(m.kind == BridgeMessage::Kind::DeletePreset && m.index == 2, "deletePreset parses");
    check(parseBridgeMessage("{\"type\":\"deletePreset\"}").kind == BridgeMessage::Kind::None, "deletePreset without an index is refused");
  }

  // ---- The script ----
  {
    const std::string js = bridgeScript(kDesc);
    for (const char* member : {"feeds:[]", "onFeed:function", "feed:function", "setState:function", "presetList:",
                               "currentPreset:", "presetModified:", "onPresets:function", "savePreset:function",
                               "savePresetAs:function", "renamePreset:function", "deletePreset:function",
                               "api.__feeds=", "api.__feed=", "api.__presets="}) {
      const std::string what = std::string("the bridge script defines ") + member;
      check(has(js, member), what.c_str());
    }
  }

  const clap_plugin_t* plugin = factoryCreate(nullptr, nullptr, kDesc.id);
  Instance* inst = self(plugin);

  // ---- Feeds ----
  {
    pageReady(inst);
    std::string tick = uiTickScript(*inst);
    check(has(tick, "window.gsdf.__feeds(['lvl']);"), "the feed names reach the page at ready");
    check(!has(tick, "__feed('lvl'"), "no frame before the page subscribes");
    const float frame[3] = {1.0f, 0.5f, -2.0f};
    inst->dsp.feeds.publish(inst->dsp.lvl, frame);
    send(inst, "{\"type\":\"feed\",\"name\":\"nope\",\"on\":1}");  // not a feed: ignored
    check(!has(uiTickScript(*inst), "__feed("), "an unknown feed name does nothing");
    send(inst, "{\"type\":\"feed\",\"name\":\"lvl\",\"on\":1}");
    tick = uiTickScript(*inst);
    check(has(tick, "window.gsdf.__feed('lvl',[1,0.5,-2]);"), "a subscribed feed's newest frame goes to the page");
    check(!has(uiTickScript(*inst), "__feed("), "the same frame is not sent twice");
    const float next[3] = {3.0f, 3.0f, 3.0f};
    inst->dsp.feeds.publish(inst->dsp.lvl, next);
    check(has(uiTickScript(*inst), "__feed('lvl',[3,3,3]);"), "a new frame is sent");
    send(inst, "{\"type\":\"feed\",\"name\":\"lvl\",\"on\":0}");
    inst->dsp.feeds.publish(inst->dsp.lvl, frame);
    check(!has(uiTickScript(*inst), "__feed("), "an unsubscribed feed is not sent");
    send(inst, "{\"type\":\"feed\",\"name\":\"lvl\",\"on\":1}");
    pageReady(inst);  // a new page forgets the subscription
    check(!has(uiTickScript(*inst), "__feed("), "a new page starts with no subscriptions");
  }

  // ---- State ----
  {
    uiTickScript(*inst);
    inst->uiStateDirty = false;
    inst->stateDirty = false;
    send(inst, "{\"type\":\"state\",\"key\":\"note\",\"value\":\"from the page\"}");
    check(inst->dsp.note == "from the page", "setState reaches the DSP's pageState");
    check(inst->uiStateDirty, "the page will be told the state back");
    const std::string tick = uiTickScript(*inst);
    check(has(tick, "window.gsdf.__state({'note':'from the page'});"), "the state comes back through __state");
    check(!inst->stateDirty, "the host was told the session changed (the flag is cleared once it has been)");
  }

  // ---- User presets ----
  {
    PresetManager& presets = presetsOf(inst);
    std::vector<std::string> trashed;
    presets.store().trashFile = [&](const std::string& path, std::string*) {
      trashed.push_back(path);
      return fs::remove(path);
    };
    pageReady(inst);
    std::string tick = uiTickScript(*inst);
    check(has(tick, "window.gsdf.__presets([],-1,false,'');"), "an empty folder: an empty list at ready");

    inst->dsp.note = "A sound";
    send(inst, "{\"type\":\"savePresetAs\",\"text\":\"Alpha\"}");
    const std::string fileA = (fs::path(g_folder) / "Alpha.gsdfpreset").string();
    check(fs::exists(fileA), "save as writes the file");
    int files = 0;
    for (const auto& e : fs::directory_iterator(g_folder)) files += e.is_regular_file() ? 1 : 0;
    check(files == 1, "exactly one file in the folder");
    const std::string text = slurp(fileA);
    check(!text.empty() && text[0] == '{' && has(text, "\"Alpha\"") && has(text, "A sound"), "the file is readable text with the name and the state");
    tick = uiTickScript(*inst);
    check(has(tick, "__presets([{name:'Alpha',user:true,group:null}],0,false,'');"), "__presets reports the new preset, current, not modified");

    send(inst, "{\"type\":\"savePresetAs\",\"text\":\"Alpha\"}");
    tick = uiTickScript(*inst);
    check(has(tick, "'Alpha',user:true") && has(tick, "already exists"), "a second save as of the same name is refused, with the store's reason");
    files = 0;
    for (const auto& e : fs::directory_iterator(g_folder)) files += e.is_regular_file() ? 1 : 0;
    check(files == 1, "the refused save wrote nothing");
    check(!has(uiTickScript(*inst), "__presets("), "the error is told once");

    send(inst, "{\"type\":\"savePresetAs\",\"text\":\"Beta\"}");
    uiTickScript(*inst);
    // Alpha is no longer the current preset (Beta is), and the new name keeps the list's order (by name), so Beta
    // keeps its index: only the revision tells the page the list changed.
    send(inst, "{\"type\":\"renamePreset\",\"index\":0,\"text\":\"Aardvark\"}");
    check(!fs::exists(fileA) && fs::exists(fs::path(g_folder) / "Aardvark.gsdfpreset"), "rename renames the file");
    tick = uiTickScript(*inst);
    check(has(tick, "name:'Aardvark'") && !has(tick, "name:'Alpha'"), "__presets reports the rename");

    // Edit the sound, then Save over the current preset (Beta): the file holds the new state.
    inst->dsp.note = "Beta's new sound";
    uiTickScript(*inst);
    send(inst, "{\"type\":\"savePreset\"}");
    check(has(slurp((fs::path(g_folder) / "Beta.gsdfpreset").string()), "Beta's new sound"), "save writes over the current preset");
    uiTickScript(*inst);

    // The list is by name: Aardvark, Beta. Load Aardvark (index 0): the DSP takes its state.
    send(inst, "{\"type\":\"preset\",\"index\":0}");
    check(inst->dsp.note == "A sound", "loadPreset of a user preset restores its state");
    check(presets.currentIndex() == 0, "and it is the current preset");

    send(inst, "{\"type\":\"deletePreset\",\"index\":1}");
    check(trashed.size() == 1 && !fs::exists(fs::path(g_folder) / "Beta.gsdfpreset"), "delete takes the file out of the folder, through the trash");
    tick = uiTickScript(*inst);
    check(has(tick, "name:'Aardvark'") && !has(tick, "name:'Beta'"), "__presets reports the delete");

    send(inst, "{\"type\":\"deletePreset\",\"index\":7}");
    check(has(uiTickScript(*inst), "__presets(") , "a delete of a row that is not there answers with an error");
  }

  fs::remove_all(root);
  std::printf(g_failed ? "FAILED: %d\n" : "page_bridge: ok\n", g_failed);
  return g_failed ? 1 : 0;
}
