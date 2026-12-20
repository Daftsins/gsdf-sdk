// The tuning panel (tuning_panel.h, tuning_readouts.h, tuning_controls.h, clap_wrapper.h), through the real CLAP
// wrapper's page and editor plumbing with a tiny plugin (no entry point, as page_bridge_test.cpp), in a tuning build:
//   - the bridge script every format injects carries the panel after the bridge, with the tuning rows as the host
//     parameters after the plugin's own;
//   - the DSP's TuningReadouts take slots on the instance's board when built inside it; a value written as on the
//     audio thread reaches the page on the editor's tick (names once per page, values when they move) and the native
//     editor's text; the write is a lock-free store that allocates nothing, from another thread while the UI reads;
//   - a panel move ("set" through the page bridge) sets the tune parameter and queues it for the host, and a host
//     change goes to the page as the bridge's __update;
//   - the panel's own script, run in the SDK's JavaScript engine against a stand-in for window.gsdf: a move is
//     begin / set / end on the row's parameter, clamped to the row; a host change moves the panel's value; the tick's
//     readout calls fill the panel's readouts.
// tuning_panel_off_test.cpp builds the same plugin as a normal build and tuning_panel_notable_test.cpp as a tuning
// build without GSDF_TUNING_TABLE: no panel, no readouts, nothing sent. Plain main, exit 0 = pass. Run by
// tests/test_sdk.sh.
#if !defined(GSDF_TEST_PANEL_OFF)
#define GSDF_TUNING_CONTROLS 1
// Never written: kept.txt is armed only once the instance has a whole set of values (activation), and this test
// never activates. A folder that does not exist, so even a write by mistake leaves nothing behind.
#define GSDF_TUNING_DIR "/nonexistent/gsdf-tuning-panel-test"
#endif

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <new>
#include <string>
#include <thread>
#include <type_traits>

// Allocations made on the thread that counts them (the readout writer below); every other thread is free to allocate.
static thread_local bool t_counting = false;
static std::atomic<int> g_countedAllocs{0};
void* operator new(std::size_t n) {
  if (t_counting) g_countedAllocs.fetch_add(1, std::memory_order_relaxed);
  if (void* p = std::malloc(n ? n : 1)) return p;
  throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

#define GSDF_NUM_PARAMS 1
#include <gsdf/dsp.h>
#include <gsdf/tuning.h>
#include <gsdf/tuning_readouts.h>

static constexpr gsdf::TuningValue kTuning[] = {
    {"drive_db", 6.0f, 0.0f, 24.0f, "dB"},
    {"release_ms", 120.0f, 10.0f, 1000.0f, "ms"},
};
#if !defined(GSDF_TEST_PANEL_NO_TABLE)
#define GSDF_TUNING_TABLE kTuning
#endif
static constexpr gsdf::TuningReadout kReadouts[] = {
    {"out_db", -60.0f, 6.0f, "dB"},
    {"gr_db", 0.0f, 24.0f, "dB"},
};

struct GsdfDsp {
  gsdf::Tuning<std::size(kTuning)> tuning_{kTuning};
  gsdf::TuningReadouts<std::size(kReadouts)> readouts_{kReadouts};
  void prepare(const gsdf::ProcessSpec&) {}
  template <typename Sample>
  void process(gsdf::AudioBlock<Sample>&, const float*) {}
};

#include <gsdf/plugin.h>

static const gsdf::ParamInfo kParamTable[GSDF_NUM_PARAMS] = {
    {"gain", "Gain", "dB", -60.0f, 12.0f, 0.0f, 0},
};
static const gsdf::PluginDescriptor kDesc = {
    "dev.gsdf.test.tuningpanel", "Tuning Panel Test", "GSDF", "1.0.0", "", "", false, kParamTable, GSDF_NUM_PARAMS,
};

#include <gsdf/clap_wrapper.h>
#include <gsdf/javascript.h>
#if defined(GSDF_TUNING_CONTROLS_ACTIVE)
#include <gsdf/tuning_panel.h>
#endif

using namespace gsdf;
using namespace gsdf::clapwrap;

static int g_failed = 0;
static void check(bool ok, const std::string& what) {
  std::printf("%s %s\n", ok ? "  ok  " : "  FAIL", what.c_str());
  if (!ok) ++g_failed;
}
static bool has(const std::string& text, const std::string& needle) { return text.find(needle) != std::string::npos; }
static void send(Instance* inst, const std::string& json) { guiOnMessage(inst, parseBridgeMessage(json)); }
// The one call in a tick script that starts with `prefix`, through its closing "]);" (empty when there is none).
static std::string callIn(const std::string& tick, const std::string& prefix) {
  const size_t a = tick.find(prefix);
  if (a == std::string::npos) return std::string();
  const size_t b = tick.find("]);", a);
  return b == std::string::npos ? std::string() : tick.substr(a, b + 3 - a);
}

// Whether EditorHost has the tuning build's readout hook.
template <typename T, typename = void>
struct HasReadoutHook : std::false_type {};
template <typename T>
struct HasReadoutHook<T, std::void_t<decltype(std::declval<T&>().tuningReadouts)>> : std::true_type {};

static const char* kPanelId = "gsdf-tuning-panel";  // tuning_panel.h kPanelMarker, spelled out for the builds without it

#if defined(GSDF_TUNING_CONTROLS_ACTIVE)
// The stand-in for window.gsdf: get, set, begin, end and on as the bridge has them (gui.h), recording each call;
// __update as the bridge's (a host change: the value, then every on() callback with (values, index, value)).
static const char* kStandIn =
    "var window={};window.top=window;var calls=[],cbs=[],vals={0:0,1:7.5,2:120};"
    "window.gsdf={get:function(i){return vals[i];},"
    "set:function(i,v){calls.push('set:'+i+':'+v);vals[i]=v;for(var k=0;k<cbs.length;k++)cbs[k]({},i,v);},"
    "begin:function(i){calls.push('begin:'+i);},end:function(i){calls.push('end:'+i);},"
    "on:function(cb){cbs.push(cb);},"
    "__update:function(i,v){vals[i]=v;for(var k=0;k<cbs.length;k++)cbs[k]({},i,v);}};";

static std::string jsText(JavascriptEngine& js, const std::string& expr) {
  JavascriptEngine::Result r;
  const JsVar v = js.evaluate(expr, &r);
  return r.failed() ? "error: " + r.getDescription() : v.toString();
}

static void testPanelScript(Instance* inst) {
  const std::string panel = tuningctl::panelScript(kTuning, std::size(kTuning), tuningctl::kOwnParams);
  JavascriptEngine js;
  JavascriptEngine::Result r = js.execute(kStandIn);
  check(r.wasOk(), "the stand-in bridge runs (" + r.getDescription() + ")");
  r = js.execute(panel);
  check(r.wasOk(), "the panel's script runs in the SDK's JavaScript engine (" + r.getDescription() + ")");
  check(jsText(js, "typeof window.__gsdfTuningPanel") == "object", "it publishes window.__gsdfTuningPanel");
  check(jsText(js, "JSON.stringify(window.__gsdfTuningPanel.state.values)") == "[7.5,120]",
        "it starts from the bridge's current values of the tune parameters (" +
            jsText(js, "JSON.stringify(window.__gsdfTuningPanel.state.values)") + ")");

  js.execute("calls=[];window.__gsdfTuningPanel.type(0,9.25);");
  check(jsText(js, "calls.join(' ')") == "begin:1 set:1:9.25 end:1",
        "typing a value: begin, set and end on tune parameter 1, as one gesture (" + jsText(js, "calls.join(' ')") + ")");
  js.execute("calls=[];var P=window.__gsdfTuningPanel;P.grab(1);P.drag(1,300);P.drag(1,5000);P.release(1);");
  check(jsText(js, "calls.join(' ')") == "begin:2 set:2:300 set:2:1000 end:2",
        "a drag: one begin, a set per move clamped to the row's range, one end (" + jsText(js, "calls.join(' ')") + ")");
  js.execute("calls=[];P.drag(0,3);P.release(0);");
  check(jsText(js, "calls.join(' ')") == "set:1:3", "a move with no gesture open (a key on the slider) sets, ends nothing");

  // A host change, as the wrapper's tick sends it.
  inst->params[1] = 17.0f;
  const std::string tick = uiTickScript(*inst);
  check(has(tick, "window.gsdf.__update(1,17);"), "the tick tells the page about the host's change to tune · drive_db");
  js.execute(tick.substr(tick.find("window.gsdf.__update(1,17);"), std::strlen("window.gsdf.__update(1,17);")));
  check(jsText(js, "P.state.values[0]") == "17", "the host's change moves the panel's value (" +
                                                     jsText(js, "P.state.values[0]") + ")");

  // Readouts, as the wrapper's tick sends them.
  inst->dsp.readouts_.set(0, -12.5f);
  inst->dsp.readouts_.set(1, 3.0f);
  pageReady(inst);
  const std::string withDefs = uiTickScript(*inst);
  const std::string defs = callIn(withDefs, "if(window.__gsdfTuningPanel)window.__gsdfTuningPanel.defs(");
  const std::string values = callIn(withDefs, "if(window.__gsdfTuningPanel)window.__gsdfTuningPanel.values(");
  check(!defs.empty() && !values.empty(), "the tick names the readouts to the panel, then sends their values");
  r = js.execute(defs + values);
  check(r.wasOk(), "the readout calls run (" + r.getDescription() + ")");
  check(jsText(js, "P.state.readouts.length+':'+P.state.readouts[0].name+':'+P.state.readouts[1].unit") == "2:out_db:dB",
        "the panel has both readouts, named, with their units");
  check(jsText(js, "JSON.stringify(P.state.readoutValues)") == "[-12.5,3]", "and their values (" +
                                                                                jsText(js, "JSON.stringify(P.state.readoutValues)") + ")");
  inst->dsp.readouts_.set(0, -6.0f);
  const std::string next = uiTickScript(*inst);
  js.execute(callIn(next, "if(window.__gsdfTuningPanel)window.__gsdfTuningPanel.values("));
  check(jsText(js, "P.state.readoutValues[0]+':'+P.state.history[0].length") == "-6:2",
        "a new value moves the readout and grows its line (" + jsText(js, "P.state.readoutValues[0]+':'+P.state.history[0].length") + ")");
}
#endif

int main() {
  const clap_plugin_t* plugin = factoryCreate(nullptr, nullptr, kDesc.id);
  Instance* inst = self(plugin);
  const std::string bridge = bridgeScriptFor(*inst);
  const std::string tick0 = uiTickScript(*inst);

#if defined(GSDF_TUNING_CONTROLS_ACTIVE)
  std::printf("tuning build of a plugin with GSDF_TUNING_TABLE\n");
  // ---- The panel in the page ----
  check(has(bridge, kPanelId), "the bridge script every format injects carries the tuning panel");
  check(bridge.find("window.gsdf=api;") < bridge.find(kPanelId), "after the bridge, so window.gsdf is there for it");
  check(has(bridge, "{i:1,n:'drive_db',min:0,max:24,def:6,unit:'dB'}") &&
            has(bridge, "{i:2,n:'release_ms',min:10,max:1000,def:120,unit:'ms'}"),
        "with each row as the host parameter after the plugin's own, its range, value and unit");
  check(has(bridgeScript(kDesc), kPanelId), "bridgeScript itself carries it in the wrapper (the standalone and LV2 pages)");
  check(!has(tuningctl::panelScript(kTuning, 2, 1), "http") && !has(tuningctl::panelScript(kTuning, 2, 1), "src="),
        "the panel loads nothing: no address, no src");

  // ---- Readouts: the board ----
  check(inst->dsp.readouts_.linked() && inst->tuningReadouts.count == 2 && inst->tuningReadouts.rows[0] == &kReadouts[0],
        "the DSP's readouts took two slots on the instance's board, in table order");
  {
    gsdf::TuningReadouts<std::size(kReadouts)> outside{kReadouts};
    check(!outside.linked(), "readouts built outside an instance have no slots");
    outside.set(0, 1.0f);  // does nothing, safely
  }
  check(std::isnan(inst->tuningReadouts.values[0].load()), "a readout not written yet is NaN");
  check(has(tick0, "__gsdfTuningPanel.values([null,null]);"), "unwritten readouts reach the page as null");
  inst->dsp.readouts_.setDb(1, 0.5f);
  check(std::fabs(inst->tuningReadouts.values[1].load() - 20.0f * std::log10(0.5f)) < 1e-4f,
        "setDb shows a gain of 0.5 as -6.02 dB");
  inst->dsp.readouts_.setDb(1, 0.0f);
  check(inst->tuningReadouts.values[1].load() == -100.0f, "and silence as the -100 dB floor");
  inst->dsp.readouts_.set(5, 1.0f);  // past the table: ignored

  // ---- Readouts: to the page and the native editor ----
  inst->dsp.readouts_.set(0, -3.25f);
  inst->dsp.readouts_.set(1, 4.0f);
  std::string tick = uiTickScript(*inst);
  check(!has(tick, "__gsdfTuningPanel.defs("), "the names are not sent twice to one page");
  check(has(tick, "if(window.__gsdfTuningPanel)window.__gsdfTuningPanel.values([-3.25,4]);"),
        "a moved value reaches the page on the next tick");
  check(!has(uiTickScript(*inst), "__gsdfTuningPanel"), "an unchanged set of values is not sent again");
  pageReady(inst);
  tick = uiTickScript(*inst);
  check(has(tick, "__gsdfTuningPanel.defs([{name:'out_db',min:-60,max:6,unit:'dB'},{name:'gr_db',min:0,max:24,unit:'dB'}]);") &&
            has(tick, "__gsdfTuningPanel.values([-3.25,4]);"),
        "a new page is told the names, then the values");
  const gfx::EditorHost host = makeEditorHost(inst);
  check((bool) host.tuningReadouts, "the native editor's host has the readout text");
  const std::string text = host.tuningReadouts ? host.tuningReadouts() : std::string();
  check(text == "out_db  -3.25 dB\ngr_db  4.00 dB", "one line per readout: name, value, unit (\"" + text + "\")");
  {
    gfx::detail::TuningReadoutStrip strip;
    strip.setText(text);
    check(strip.preferredHeight() == gfx::GenericEditor::kPadding * 1.5f + gfx::detail::TuningReadoutStrip::kLineHeight * 3.0f,
          "the native strip is a label line and one line per readout tall");
  }

  // ---- Readouts: the write is real-time safe ----
  {
    std::atomic<bool> go{true};
    std::thread writer([&] {
      t_counting = true;
      for (int k = 0; k < 200000 && go.load(std::memory_order_relaxed); ++k) {
        inst->dsp.readouts_.set(0, (float) (k % 100) - 50.0f);
        inst->dsp.readouts_.setDb(1, (float) (k % 1000) * 1e-3f);
      }
      t_counting = false;
    });
    bool allFinite = true;
    for (int k = 0; k < 2000; ++k) {  // the editor's clock, reading while the audio thread writes
      const float v = inst->tuningReadouts.values[0].load(std::memory_order_relaxed);
      allFinite = allFinite && std::isfinite(v) && v >= -50.0f && v <= 49.0f;
      (void) tuningctl::readoutValuesScript(inst->tuningReadouts);
    }
    writer.join();
    check(g_countedAllocs.load() == 0, "200000 readout writes allocated nothing (" + std::to_string(g_countedAllocs.load()) + ")");
    check(allFinite, "every value read while they were written is one that was written, whole");
  }

  // ---- A panel move through the page bridge, and a host change back ----
  uiTickScript(*inst);
  UiEventQueue::Event e;
  while (inst->uiEvents.pop(&e)) {}
  send(inst, "{\"type\":\"begin\",\"index\":1}");
  send(inst, "{\"type\":\"set\",\"index\":1,\"value\":12.5}");
  send(inst, "{\"type\":\"end\",\"index\":1}");
  check(inst->params[1] == 12.5f, "a panel move sets the tune parameter (" + std::to_string((float) inst->params[1]) + ")");
  {
    using K = UiEventQueue::Event::Kind;
    UiEventQueue::Event q[4];
    int n = 0;
    while (n < 4 && inst->uiEvents.pop(&q[n])) ++n;
    check(n == 3 && q[0].kind == K::GestureBegin && q[0].index == 1 && q[1].kind == K::ParamSet && q[1].index == 1 &&
              q[1].value == 12.5f && q[2].kind == K::GestureEnd && q[2].index == 1,
          "begin, set and end are queued for the audio thread and the host, as any page control's");
  }
  send(inst, "{\"type\":\"set\",\"index\":2,\"value\":99999}");
  check(inst->params[2] == 1000.0f, "a move past the row's range lands at its end");
  check(!has(uiTickScript(*inst), "__update(1,"), "the page is not echoed its own move");
  inst->params[2] = 250.0f;  // as the audio thread writes a host's change
  check(has(uiTickScript(*inst), "window.gsdf.__update(2,250);"), "a host change to tune · release_ms reaches the page");

  testPanelScript(inst);
#else
#if defined(GSDF_TUNING_CONTROLS)
  std::printf("tuning build of a plugin without GSDF_TUNING_TABLE\n");
#else
  std::printf("normal build\n");
#endif
  check(!has(bridge, kPanelId) && !has(bridge, "__gsdfTuningPanel"), "the bridge script has no tuning panel");
  check(!has(tick0, "__gsdfTuningPanel"), "the tick sends no readouts");
  inst->dsp.readouts_.set(0, -3.0f);
  inst->dsp.readouts_.setDb(1, 0.5f);
  check(!has(uiTickScript(*inst), "__gsdfTuningPanel"), "a readout written goes nowhere");
  check(kDesc.numParams == 1, "the host sees the plugin's own parameter only");
#if !defined(GSDF_TUNING_CONTROLS)
  static_assert(std::is_empty<gsdf::TuningReadouts<2>>::value, "a normal build's readouts hold nothing");
  static_assert(!HasReadoutHook<gfx::EditorHost>::value, "a normal build's editor host has no readout hook");
#else
  check(!inst->dsp.readouts_.linked(), "the readouts have no slots");
#endif
#endif

  pluginDestroy(plugin);
  std::printf(g_failed ? "FAILED: %d\n" : "tuning_panel: ok\n", g_failed);
  return g_failed ? 1 : 0;
}
