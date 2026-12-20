// The paramsLoading hook (clap_wrapper.h, writeParamSet): a DSP that declares
// `void paramsLoading(const float* values)` hears every whole-set write -- a factory preset by index, a session
// restored, a user preset loaded -- once, with all the values in table order, BEFORE they are written (the
// parameters still hold the old set while it runs), and before the DSP's own loadState. A tiny plugin built from
// <gsdf/plugin.h> and <gsdf/clap_wrapper.h> only (no formats.h, so no entry point). Plain main, exit 0 = pass, one
// line per check, writes only under a fresh temp folder it removes. Run by tests/test_sdk.sh.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#define GSDF_NUM_PARAMS 3
#include <gsdf/dsp.h>
#include <gsdf/presets.h>
#include <gsdf/state_bag.h>

namespace gsdf::clapwrap { struct Instance; }
static gsdf::clapwrap::Instance* g_inst = nullptr;
static float readParam(int i);  // the instance's parameter i, defined after the wrapper

struct GsdfDsp {
  struct Call {
    std::vector<float> values;  // what the hook was handed
    std::vector<float> before;  // the parameters as they were while it ran
    int loadStatesBefore = 0;   // loadState calls made before it
  };
  std::vector<Call> calls;
  int loadStates = 0;
  std::string note;

  void prepare(const gsdf::ProcessSpec&) {}
  template <typename Sample>
  void process(gsdf::AudioBlock<Sample>&, const float*) {}
  void paramsLoading(const float* values) {
    Call c;
    for (int i = 0; i < GSDF_NUM_PARAMS; ++i) {
      c.values.push_back(values[i]);
      c.before.push_back(readParam(i));
    }
    c.loadStatesBefore = loadStates;
    calls.push_back(c);
  }
  void saveState(gsdf::StateBag& bag) const { bag.setString("note", note); }
  void loadState(const gsdf::StateBag& bag) {
    note = bag.getString("note");
    ++loadStates;
  }
};

#include <gsdf/plugin.h>

static const gsdf::ParamInfo kParamTable[GSDF_NUM_PARAMS] = {
    {"gain", "Gain", "dB", -60.0f, 12.0f, 0.0f, 0},
    {"mix", "Mix", "%", 0.0f, 100.0f, 50.0f, 0},
    {"mode", "Mode", "", 0.0f, 3.0f, 1.0f, 4},
};
static constexpr float kLoud[GSDF_NUM_PARAMS] = {6.0f, 100.0f, 3.0f};
static const gsdf::Preset kPresets[] = {{"loud", kLoud, GSDF_NUM_PARAMS}};

static const gsdf::PluginDescriptor kDesc = {
    "dev.gsdf.test.paramsloading", "Params Loading Test", "Test Vendor", "1.0.0", "", "", false,
    kParamTable, GSDF_NUM_PARAMS, kPresets, 1,
};

#include <gsdf/clap_wrapper.h>

using namespace gsdf;
using namespace gsdf::clapwrap;

static float readParam(int i) { return (float) g_inst->params[i]; }

static int g_failed = 0;
static void check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "  ok  " : "  FAIL", what);
  if (!ok) ++g_failed;
}

static bool same(const std::vector<float>& a, const float* b) {
  for (int i = 0; i < GSDF_NUM_PARAMS; ++i)
    if (a[(size_t) i] != b[i]) return false;
  return true;
}

int main() {
  namespace fs = std::filesystem;
  const fs::path root = fs::temp_directory_path() / ("gsdf params loading test " + std::to_string((long) std::rand()));
  fs::remove_all(root);
  fs::create_directories(root);
  setenv("GSDF_PRESET_ROOT", root.string().c_str(), 1);

  const clap_plugin_t* plugin = factoryCreate(nullptr, nullptr, kDesc.id);
  Instance* inst = self(plugin);
  g_inst = inst;
  GsdfDsp& dsp = inst->dsp;
  const float defaults[GSDF_NUM_PARAMS] = {0.0f, 50.0f, 1.0f};

  // 1. A factory preset by index: one call, the preset's values, the parameters still the defaults while it runs.
  for (int i = 0; i < GSDF_NUM_PARAMS; ++i) inst->params[i] = defaults[i];
  dsp.calls.clear();
  check(loadPresetByIndex(inst, 0, false), "factory preset 0 loads");
  check(dsp.calls.size() == 1, "factory preset: the hook is called once");
  check(dsp.calls.size() == 1 && same(dsp.calls[0].values, kLoud), "factory preset: it is handed the preset's values");
  check(dsp.calls.size() == 1 && same(dsp.calls[0].before, defaults), "factory preset: before they are written");
  check(readParam(0) == kLoud[0] && readParam(1) == kLoud[1] && readParam(2) == kLoud[2],
        "factory preset: and then they are written");

  // 2. A session restored (the host's state load): the session's values, before they are written and before the
  // DSP's loadState reads the bag.
  inst->params[0] = -12.0f;
  inst->params[1] = 25.0f;
  inst->params[2] = 2.0f;
  dsp.note = "session";
  std::vector<uint8_t> session;
  check(captureStateBlob(inst, session), "a session is saved");
  const float sessionValues[GSDF_NUM_PARAMS] = {-12.0f, 25.0f, 2.0f};
  check(loadPresetByIndex(inst, 0, false), "back to the factory preset");
  dsp.calls.clear();
  const int loadStatesBefore = dsp.loadStates;
  check(applyOwnState(inst, session, StateScope::Session, nullptr), "the session is restored");
  check(dsp.calls.size() == 1, "session: the hook is called once");
  check(dsp.calls.size() == 1 && same(dsp.calls[0].values, sessionValues), "session: it is handed the session's values");
  check(dsp.calls.size() == 1 && same(dsp.calls[0].before, kLoud), "session: before they are written");
  check(dsp.calls.size() == 1 && dsp.calls[0].loadStatesBefore == loadStatesBefore && dsp.loadStates == loadStatesBefore + 1,
        "session: before the DSP's loadState, which still runs");

  // 3. A user preset saved and loaded back through the preset manager: the same path, one call.
  std::string why;
  check(presetsOf(inst).saveAs("Mine", UserPresetStore::IfExists::Fail, &why), "a user preset is saved");
  check(loadPresetByIndex(inst, 0, false), "back to the factory preset");
  dsp.calls.clear();
  const std::string file = (fs::path(presetsOf(inst).store().folder()) / "Mine.gsdfpreset").string();
  check(presetsOf(inst).loadFile(file, false, &why), "the user preset loads");
  check(dsp.calls.size() == 1 && same(dsp.calls[0].values, sessionValues) && same(dsp.calls[0].before, kLoud),
        "user preset: one call, its values, before they are written");

  plugin->destroy(plugin);
  fs::remove_all(root);
  std::printf("%s\n", g_failed ? "FAILED" : "all passed");
  return g_failed ? 1 : 0;
}
