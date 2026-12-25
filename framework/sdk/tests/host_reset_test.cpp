// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: a host's "start over", in every format, with a reset() and without.
//
// Built twice: GSDF_TEST_RESET=1 gives the probe a reset(), 0 leaves it out.
//   - with it: CLAP's reset(), an AU's and an AUv3's Reset and VST3's stop and
//     start call it once, and prepare() not at all;
//   - without it: CLAP, AU and AUv3 prepare again in place, with what the host
//     has said about offline rendering since; VST3 calls neither;
//   - LV2 has no reset. Its switch into and out of freewheeling prepares in
//     place either way, spec.offline being what changed.
//
// The probe halves its input and adds the last sample of the block before: an
// echo that never dies.
#if defined(__APPLE__)
#define GSDF_BUILD_AU 1
#define GSDF_BUILD_AUV3 1
#endif
#define GSDF_BUILD_VST3 1
#define GSDF_BUILD_LV2 1
#define GSDF_NUM_PARAMS 1

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <gsdf/dsp.h>

static int g_prepares = 0, g_resets = 0;
static bool g_specOffline = false, g_blockOffline = false; // what the last prepare() and block were told

struct GsdfDsp {
  float memory[2] = {};
  void prepare(const gsdf::ProcessSpec& spec) {
    memory[0] = memory[1] = 0.0f;
    g_specOffline = spec.offline;
    ++g_prepares;
  }
#if GSDF_TEST_RESET
  void reset() {
    memory[0] = memory[1] = 0.0f;
    ++g_resets;
  }
#endif
  void process(gsdf::ProcessContext& ctx, const float*) {
    g_blockOffline = ctx.offline;
    for (size_t c = 0; c < ctx.main.getNumChannels() && c < 2; ++c) {
      float* x = ctx.main.getChannelPointer(c);
      const float last = x[ctx.getNumSamples() - 1];
      for (size_t i = 0; i < ctx.getNumSamples(); ++i) x[i] = 0.5f * x[i] + memory[c];
      if (last != 0.0f) memory[c] = last;
    }
  }
};

#include <gsdf/plugin.h>

static const gsdf::ParamInfo kParamTable[GSDF_NUM_PARAMS] = {{"x", "X", "", 0.0f, 1.0f, 0.0f, 0}};
static gsdf::PluginDescriptor makeDesc() {
  gsdf::PluginDescriptor d;
  d.id = "dev.gsdf.test.hostreset";
  d.name = "GSDF Host Reset Probe";
  d.description = "An echo that never dies.";
  d.url = "https://github.com/Daftsins/gsdf";
  d.params = kParamTable;
  d.numParams = GSDF_NUM_PARAMS;
  return d;
}
static const gsdf::PluginDescriptor kDesc = makeDesc();

#include <gsdf/clap_wrapper.h>
#include <gsdf/vst3_wrapper.h>
#include <gsdf/lv2_wrapper.h>
#if defined(__APPLE__)
#include <gsdf/au_wrapper.h>
#include <gsdf/auv3_wrapper.h>
#endif

static int g_checks = 0;
static int g_failures = 0;

static void check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) ++g_failures;
  std::printf("  %-4s %s\n", ok ? "ok" : "FAIL", what.c_str());
}

static constexpr bool kHasReset = GSDF_TEST_RESET != 0;
static constexpr uint32_t kFrames = 64;

/** One format, driven as its host drives it. Every buffer the host's own. */
struct Host {
  std::string name;
  float in[2][kFrames]{}, out[2][kFrames]{};
  virtual ~Host() = default;
  virtual void block() = 0;
  virtual void startOver() = 0;
  virtual void offline(bool on) = 0;

  /** A block of a constant; true when every sample that comes out is `want`. */
  bool plays(float level, float want) {
    for (auto& channel : in)
      for (float& x : channel) x = level;
    block();
    for (const auto& channel : out)
      for (const float x : channel)
        if (x != want) return false;
    return true;
  }
};

/** A start over in a format whose reset must clear the DSP: CLAP, AU, AUv3. */
static void testHost(Host& host) {
  const std::string at = host.name + ": ";
  check(host.plays(1.0f, 0.5f) && host.plays(0.0f, 1.0f), at + "the probe echoes, so an echo left over would be heard");
  int prepares = g_prepares, resets = g_resets;
  host.startOver();
  check(g_resets == resets + (kHasReset ? 1 : 0) && g_prepares == prepares + (kHasReset ? 0 : 1),
        at + (kHasReset ? "a reset calls reset() once and prepare() not at all" : "a reset prepares once, in place"));
  check(host.plays(0.0f, 0.0f), at + "and the echo from before is gone");

  // Told of a bounce after the activation, with no block in between.
  host.offline(true);
  prepares = g_prepares;
  resets = g_resets;
  host.startOver();
  check(kHasReset ? g_resets == resets + 1 && g_prepares == prepares : g_prepares == prepares + 1 && g_specOffline,
        at + (kHasReset ? "a reset before a bounce is a reset() too"
                        : "a reset before a bounce prepares with spec.offline"));
  check(host.plays(0.5f, 0.25f) && g_blockOffline, at + "the bounce's blocks are told so (ctx.offline)");
  host.offline(false);
  check(host.plays(0.0f, 0.5f) && !g_blockOffline, at + "and those after it that it is over");
}

// ── CLAP ─────────────────────────────────────────────────────────────────────

static const void* hostExtension(const clap_host_t*, const char*) { return nullptr; }
static void hostRequest(const clap_host_t*) {}
static const clap_host_t kClapHost = {CLAP_VERSION_INIT, nullptr, "dev.gsdf.host-reset-test", "GSDF", "", "1.0",
                                      hostExtension,     hostRequest, hostRequest, hostRequest};
static uint32_t noEvents(const clap_input_events_t*) { return 0; }
static const clap_event_header_t* noEvent(const clap_input_events_t*, uint32_t) { return nullptr; }
static bool dropEvent(const clap_output_events_t*, const clap_event_header_t*) { return true; }

struct ClapHost : Host {
  const clap_plugin_t* plugin = nullptr;
  ClapHost() {
    name = "CLAP";
    clap_entry.init("");
    const auto* factory = static_cast<const clap_plugin_factory_t*>(clap_entry.get_factory(CLAP_PLUGIN_FACTORY_ID));
    plugin = factory->create_plugin(factory, &kClapHost, factory->get_plugin_descriptor(factory, 0)->id);
    plugin->init(plugin);
    plugin->activate(plugin, 48000.0, 1, kFrames);
    plugin->start_processing(plugin);
  }
  ~ClapHost() override {
    plugin->stop_processing(plugin);
    plugin->deactivate(plugin);
    plugin->destroy(plugin);
  }
  void block() override {
    const clap_input_events_t inEvents{nullptr, noEvents, noEvent};
    const clap_output_events_t outEvents{nullptr, dropEvent};
    float* ins[2] = {in[0], in[1]};
    float* outs[2] = {out[0], out[1]};
    clap_audio_buffer_t inBus{}, outBus{};
    inBus.data32 = ins;
    outBus.data32 = outs;
    inBus.channel_count = outBus.channel_count = 2;
    clap_process_t p{};
    p.steady_time = -1;
    p.frames_count = kFrames;
    p.audio_inputs = &inBus;
    p.audio_outputs = &outBus;
    p.audio_inputs_count = p.audio_outputs_count = 1;
    p.in_events = &inEvents;
    p.out_events = &outEvents;
    plugin->process(plugin, &p);
  }
  void startOver() override { plugin->reset(plugin); }
  void offline(bool on) override {
    const auto* render = static_cast<const clap_plugin_render_t*>(plugin->get_extension(plugin, CLAP_EXT_RENDER));
    render->set(plugin, on ? CLAP_RENDER_OFFLINE : CLAP_RENDER_REALTIME);
  }
};

// ── VST3 ─────────────────────────────────────────────────────────────────────

struct Vst3Host : Host {
  Steinberg_Vst_IComponent* component = nullptr;
  Steinberg_Vst_IAudioProcessor* proc = nullptr;
  Vst3Host() {
    name = "VST3";
    Steinberg_IPluginFactory* factory = GetPluginFactory();
    Steinberg_PClassInfo info{};
    for (Steinberg_int32 i = 0; i < factory->lpVtbl->countClasses(factory); ++i)
      if (factory->lpVtbl->getClassInfo(factory, i, &info) == Steinberg_kResultOk &&
          std::strcmp(info.category, "Audio Module Class") == 0)
        break;
    factory->lpVtbl->createInstance(factory, (Steinberg_FIDString) info.cid,
                                    (Steinberg_FIDString) Steinberg_Vst_IComponent_iid, (void**) &component);
    component->lpVtbl->initialize(component, nullptr);
    component->lpVtbl->queryInterface(component, Steinberg_Vst_IAudioProcessor_iid, (void**) &proc);
    activate(false);
  }
  ~Vst3Host() override {
    proc->lpVtbl->setProcessing(proc, 0);
    component->lpVtbl->setActive(component, 0);
    proc->lpVtbl->release(proc);
    component->lpVtbl->terminate(component);
    component->lpVtbl->release(component);
  }
  void activate(bool isOffline) {
    Steinberg_Vst_ProcessSetup setup{};
    setup.processMode = isOffline ? Steinberg_Vst_ProcessModes_kOffline : Steinberg_Vst_ProcessModes_kRealtime;
    setup.symbolicSampleSize = Steinberg_Vst_SymbolicSampleSizes_kSample32;
    setup.maxSamplesPerBlock = (Steinberg_int32) kFrames;
    setup.sampleRate = 48000.0;
    proc->lpVtbl->setupProcessing(proc, &setup);
    component->lpVtbl->setActive(component, 1);
    proc->lpVtbl->setProcessing(proc, 1);
  }
  void block() override {
    float* ins[2] = {in[0], in[1]};
    float* outs[2] = {out[0], out[1]};
    Steinberg_Vst_AudioBusBuffers inBus{}, outBus{};
    inBus.numChannels = outBus.numChannels = 2;
    inBus.Steinberg_Vst_AudioBusBuffers_channelBuffers32 = ins;
    outBus.Steinberg_Vst_AudioBusBuffers_channelBuffers32 = outs;
    Steinberg_Vst_ProcessData data{};
    data.symbolicSampleSize = Steinberg_Vst_SymbolicSampleSizes_kSample32;
    data.numSamples = (Steinberg_int32) kFrames;
    data.numInputs = data.numOutputs = 1;
    data.inputs = &inBus;
    data.outputs = &outBus;
    proc->lpVtbl->process(proc, &data);
  }
  void startOver() override {
    proc->lpVtbl->setProcessing(proc, 0);
    proc->lpVtbl->setProcessing(proc, 1);
  }
  void offline(bool on) override { // only while inactive, says the format
    proc->lpVtbl->setProcessing(proc, 0);
    component->lpVtbl->setActive(component, 0);
    activate(on);
  }
};

static void testVst3() {
  Vst3Host host;
  auto& bypass = gsdf::vst3::ownerOfComponent(host.component)->shared.bypass;
  check(g_resets == 0, "VST3: a start right after the activation resets nothing");
  check(host.plays(1.0f, 0.5f) && host.plays(0.0f, 1.0f), "VST3: the probe echoes");
  const int prepares = g_prepares;
  bypass.mix = 0.5f; // as if a crossfade were in flight
  host.proc->lpVtbl->setProcessing(host.proc, 0);
  check(g_resets == 0 && g_prepares == prepares, "VST3: a stop alone calls neither");
  host.proc->lpVtbl->setProcessing(host.proc, 1);
  host.proc->lpVtbl->setProcessing(host.proc, 1);
  check(g_resets == (kHasReset ? 1 : 0) && g_prepares == prepares,
        kHasReset ? "VST3: a stop and a start call reset() once and prepare() not at all"
                  : "VST3: a stop and a start call neither, and prepare() least of all");
  check(bypass.mix == (kHasReset ? 0.0f : 0.5f),
        kHasReset ? "VST3: and the bypass is where it was going" : "VST3: and leave the bypass alone");
  bypass.mix = 0.0f;
  check(host.plays(0.0f, kHasReset ? 0.0f : 1.0f),
        kHasReset ? "VST3: the echo from before the stop is gone" : "VST3: so the echo from before the stop is still there");
  host.offline(true);
  check(g_specOffline && host.plays(0.5f, 0.25f) && g_blockOffline, "VST3: a bounce is prepared and played as one");
}

// ── LV2: no reset, but a switch into and out of freewheeling ─────────────────

static std::vector<std::string> g_uris;
static LV2_URID mapUri(LV2_URID_Map_Handle, const char* uri) {
  for (size_t i = 0; i < g_uris.size(); ++i)
    if (g_uris[i] == uri) return (LV2_URID) (i + 1);
  g_uris.emplace_back(uri);
  return (LV2_URID) g_uris.size();
}

static void testLv2() {
  using namespace gsdf::lv2;
  std::printf("LV2\n");
  LV2_URID_Map map{nullptr, mapUri};
  const LV2_Feature mapFeature{LV2_URID__map, &map};
  const LV2_Feature* const features[] = {&mapFeature, nullptr};
  const LV2_Descriptor* d = descriptor();
  LV2_Handle handle = d->instantiate(d, 48000.0, ".", features);
  std::vector<std::vector<uint8_t>> ports((size_t) totalPorts(), std::vector<uint8_t>(1 << 14, 0));
  for (size_t p = 0; p < ports.size(); ++p) d->connect_port(handle, (uint32_t) p, ports[p].data());
  *(float*) ports[(size_t) portEnabled()].data() = 1.0f;
  float& freewheel = *(float*) ports[(size_t) portFreeWheel()].data();
  d->activate(handle);
  auto plays = [&](float level, float want) {
    for (int c = 0; c < 2; ++c) {
      float* in = (float*) ports[(size_t) (portAudioInL() + c)].data();
      for (uint32_t i = 0; i < kFrames; ++i) in[i] = level;
    }
    d->run(handle, kFrames);
    for (int c = 0; c < 2; ++c) {
      const float* out = (const float*) ports[(size_t) (portAudioOutL() + c)].data();
      for (uint32_t i = 0; i < kFrames; ++i)
        if (out[i] != want) return false;
    }
    return true;
  };
  const int prepares = g_prepares, resets = g_resets;
  check(plays(1.0f, 0.5f) && plays(0.0f, 1.0f) && g_prepares == prepares, "LV2: the probe echoes");
  freewheel = 1.0f;
  check(plays(0.5f, 0.25f) && g_prepares == prepares + 1 && g_specOffline && g_blockOffline,
        "LV2: into a bounce the DSP is prepared in place, with spec.offline, and plays that very block");
  freewheel = 0.0f;
  check(plays(0.5f, 0.25f) && g_prepares == prepares + 2 && !g_specOffline && !g_blockOffline,
        "LV2: and out of it again");
  check(g_resets == resets, "LV2: reset() is not called");
  d->deactivate(handle);
  d->cleanup(handle);
}

// ── AU ───────────────────────────────────────────────────────────────────────

#if defined(__APPLE__)
struct AuHost : Host {
  AudioUnit unit = nullptr;
  AudioTimeStamp time{};
  static OSStatus give(void* self, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32, UInt32 frames,
                       AudioBufferList* list) {
    for (UInt32 c = 0; c < list->mNumberBuffers && c < 2; ++c)
      std::memcpy(list->mBuffers[c].mData, static_cast<AuHost*>(self)->in[c], frames * sizeof(float));
    return noErr;
  }
  AuHost() {
    name = "AU";
    AudioComponentDescription description{};
    description.componentType = kAudioUnitType_Effect;
    description.componentSubType = 'gsRt';
    description.componentManufacturer = 'Gsdf';
    AudioComponent component =
        AudioComponentRegister(&description, CFSTR("GSDF: Host Reset Probe"), 0x10000, GsdfAUFactory);
    AudioComponentInstanceNew(component, &unit);
    AURenderCallbackStruct callback{give, this};
    AudioUnitSetProperty(unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &callback,
                         sizeof(callback));
    AudioUnitInitialize(unit);
    time.mFlags = kAudioTimeStampSampleTimeValid;
  }
  ~AuHost() override {
    AudioUnitUninitialize(unit);
    AudioComponentInstanceDispose(unit);
  }
  void block() override {
    struct {
      AudioBufferList list;
      AudioBuffer second;
    } buffers{};
    buffers.list.mNumberBuffers = 2;
    for (int c = 0; c < 2; ++c) {
      buffers.list.mBuffers[c].mNumberChannels = 1;
      buffers.list.mBuffers[c].mDataByteSize = sizeof(out[c]);
      buffers.list.mBuffers[c].mData = out[c];
    }
    AudioUnitRenderActionFlags flags = 0;
    AudioUnitRender(unit, &flags, &time, 0, kFrames, &buffers.list);
    time.mSampleTime += kFrames;
  }
  void startOver() override { AudioUnitReset(unit, kAudioUnitScope_Global, 0); }
  void offline(bool on) override {
    const UInt32 value = on ? 1 : 0;
    AudioUnitSetProperty(unit, kAudioUnitProperty_OfflineRender, kAudioUnitScope_Global, 0, &value, sizeof(value));
  }
};

// ── AUv3 ─────────────────────────────────────────────────────────────────────

struct AuV3Host : Host {
  id unit = nil;
  void* renderBlock = nullptr;
  double sampleTime = 0.0;
  using Pull = int32_t (*)(void*, AudioUnitRenderActionFlags*, const AudioTimeStamp*, uint32_t, long, AudioBufferList*);
  gsdf::detail::BlockLiteral<AuV3Host*, Pull> pull{};

  template <typename Result, typename... Arguments>
  static Result send(id target, const char* selector, Arguments... arguments) {
    return reinterpret_cast<Result (*)(id, SEL, Arguments...)>(objc_msgSend)(target, sel_registerName(selector),
                                                                             arguments...);
  }
  template <typename Result, typename... Arguments>
  static Result call(void* block, Arguments... arguments) {
    struct Header {
      void* isa;
      int flags, reserved;
      void* invoke;
    };
    return reinterpret_cast<Result (*)(void*, Arguments...)>(static_cast<Header*>(block)->invoke)(block, arguments...);
  }
  static int32_t give(void* block, AudioUnitRenderActionFlags*, const AudioTimeStamp*, uint32_t frames, long,
                      AudioBufferList* list) {
    AuV3Host* host = gsdf::detail::blockCapture<AuV3Host*, Pull>(block);
    for (UInt32 c = 0; c < list->mNumberBuffers && c < 2; ++c)
      std::memcpy(list->mBuffers[c].mData, host->in[c], frames * sizeof(float));
    return 0;
  }
  AuV3Host() {
    name = "AUv3";
    AudioComponentDescription description{};
    description.componentType = kAudioUnitType_Effect;
    description.componentSubType = 'gsR3';
    description.componentManufacturer = 'Gsdf';
    unit = gsdf::auv3::createUnit(description, nullptr);
    send<void>(unit, "setMaximumFramesToRender:", (uint32_t) kFrames);
    id error = nil;
    if (send<BOOL>(unit, "allocateRenderResourcesAndReturnError:", &error) == NO) return;
    renderBlock = send<void*>(unit, "renderBlock");
    gsdf::detail::makeGlobalBlock(pull, &give, this);
  }
  ~AuV3Host() override {
    send<void>(unit, "deallocateRenderResources");
    send<void>(unit, "release");
  }
  void block() override {
    if (!renderBlock) return;
    struct {
      AudioBufferList list;
      AudioBuffer second;
    } buffers{};
    buffers.list.mNumberBuffers = 2;
    buffers.list.mBuffers[0] = {1, sizeof(out[0]), out[0]};
    buffers.list.mBuffers[1] = {1, sizeof(out[1]), out[1]};
    AudioTimeStamp time{};
    time.mSampleTime = sampleTime;
    time.mFlags = kAudioTimeStampSampleTimeValid;
    AudioUnitRenderActionFlags flags = 0;
    call<int32_t>(renderBlock, &flags, (const AudioTimeStamp*) &time, (uint32_t) kFrames, (long) 0, &buffers.list,
                  (void*) &pull);
    sampleTime += kFrames;
  }
  void startOver() override { send<void>(unit, "reset"); }
  void offline(bool on) override { send<void>(unit, "setRenderingOffline:", (BOOL) on); }
};
#endif

int main() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  std::printf("── A host's start over, for a DSP %s reset() ──\n", kHasReset ? "with a" : "with no");
  testVst3(); // first: it counts from none
  {
    ClapHost host;
    testHost(host);
  }
  testLv2();
#if defined(__APPLE__)
  {
    AuHost host;
    testHost(host);
  }
  {
    AuV3Host host;
    testHost(host);
  }
#endif
  std::printf("\n%d checks, %d failure(s)\n", g_checks, g_failures);
  if (g_failures == 0) std::printf("GSDF HOST RESET PASSED\n");
  return g_failures == 0 ? 0 : 1;
}
