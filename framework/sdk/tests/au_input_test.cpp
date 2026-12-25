// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: an Audio Unit hears its input, however the host hands it over.
//
// A host answers the unit's pull in one of two ways: it fills the buffers it
// was given, or it points the list at buffers of its own. The unit took the
// buffers down before it pulled, so with the second kind (REAPER is one) the
// DSP worked on the empty ones and the plugin was silent.
//
// The probe passes half of what comes in. It is registered in this process
// and driven through Apple's own API, as a host drives it.
#define GSDF_BUILD_AU 1
#define GSDF_NUM_PARAMS 1

#include <gsdf/dsp.h>

struct GsdfDsp {
  void prepare(const gsdf::ProcessSpec&) {}
  void process(gsdf::AudioBlock<float>& block, const float*) {
    for (size_t c = 0; c < block.getNumChannels(); ++c)
      for (size_t i = 0; i < block.getNumSamples(); ++i) block.getChannelPointer(c)[i] *= 0.5f;
  }
};

#include <gsdf/plugin.h>

static const gsdf::ParamInfo kParamTable[GSDF_NUM_PARAMS] = {{"p", "P", "", 0.0f, 1.0f, 0.5f, 0}};
static const gsdf::PluginDescriptor kDesc = {
    "dev.gsdf.test.auinput",
    "GSDF AU Input Probe",
    "GSDF",
    "1.0.0",
    "Passes half of what comes in.",
    "https://github.com/Daftsins/gsdf",
    false,
    kParamTable,
    GSDF_NUM_PARAMS,
    nullptr,
    0,
    "utility",
    nullptr,
    nullptr,
    1,
    2,
};

#include <gsdf/clap_wrapper.h>
#include <gsdf/au_wrapper.h>

#include <cstdio>

static int g_checks = 0;
static int g_failures = 0;

static void check(bool ok, const char* what) {
  ++g_checks;
  if (!ok) ++g_failures;
  std::printf("  %-4s %s\n", ok ? "ok" : "FAIL", what);
}

static constexpr UInt32 kFrames = 64;
struct Stereo {
  AudioBufferList list;
  AudioBuffer second;
};

// The host's side of the pull: left is 0.5, right is 0.25.
struct Source {
  bool ownBuffers;
  float own[2][kFrames];
};
static OSStatus answer(void* context, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32, UInt32 frames,
                       AudioBufferList* list) {
  auto* source = static_cast<Source*>(context);
  for (UInt32 c = 0; c < list->mNumberBuffers && c < 2; ++c) {
    float* to = source->ownBuffers ? source->own[c] : (float*) list->mBuffers[c].mData;
    for (UInt32 i = 0; i < frames; ++i) to[i] = c == 0 ? 0.5f : 0.25f;
    list->mBuffers[c].mData = to;
  }
  return noErr;
}

int main() {
  std::printf("── AU, the input a host hands over ──\n");
  AudioComponentDescription description{};
  description.componentType = kAudioUnitType_Effect;
  description.componentSubType = 'gsIn';
  description.componentManufacturer = 'Gsdf';
  AudioComponent component =
      AudioComponentRegister(&description, CFSTR("GSDF: AU Input Probe"), 0x10000, GsdfAUFactory);
  AudioUnit unit = nullptr;
  check(component && AudioComponentInstanceNew(component, &unit) == noErr, "the probe is made by the system");
  if (!unit) return 1;

  Source source{};
  AURenderCallbackStruct callback{answer, &source};
  check(AudioUnitSetProperty(unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &callback,
                             sizeof(callback)) == noErr && AudioUnitInitialize(unit) == noErr,
        "it takes an input and is initialised");

  AudioTimeStamp time{};
  time.mFlags = kAudioTimeStampSampleTimeValid;
  for (const bool ownBuffers : {false, true}) {
    for (const bool ownOutput : {false, true}) {
      source.ownBuffers = ownBuffers;
      float out[2][kFrames] = {};
      Stereo stereo{};
      stereo.list.mNumberBuffers = 2;
      for (UInt32 c = 0; c < 2; ++c) {
        stereo.list.mBuffers[c].mNumberChannels = 1;
        stereo.list.mBuffers[c].mDataByteSize = sizeof(out[c]);
        stereo.list.mBuffers[c].mData = ownOutput ? nullptr : out[c]; // null: the unit answers with its own
      }
      AudioUnitRenderActionFlags flags = 0;
      const OSStatus status = AudioUnitRender(unit, &flags, &time, 0, kFrames, &stereo.list);
      time.mSampleTime += kFrames;
      bool right = status == noErr;
      for (UInt32 c = 0; right && c < 2; ++c) {
        const float* got = (const float*) stereo.list.mBuffers[c].mData;
        right = got && (ownOutput || got == out[c]) && got != source.own[c];
        for (UInt32 i = 0; right && i < kFrames; ++i) right = got[i] == (c == 0 ? 0.25f : 0.125f);
      }
      char line[160];
      std::snprintf(line, sizeof(line), "input %s, output %s: half of it comes out, where it was asked for",
                    ownBuffers ? "in the host's own buffers" : "in the buffers given",
                    ownOutput ? "in the unit's own" : "in the host's");
      check(right, line);
      bool untouched = true;
      for (UInt32 i = 0; ownBuffers && i < kFrames; ++i) untouched = untouched && source.own[0][i] == 0.5f;
      if (ownBuffers) check(untouched, "...and what the host handed over is as it was");
    }
  }

  AudioUnitUninitialize(unit);
  AudioComponentInstanceDispose(unit);
  std::printf("\n%d checks, %d failure(s)\n", g_checks, g_failures);
  if (g_failures == 0) std::printf("GSDF AU INPUT PASSED\n");
  return g_failures == 0 ? 0 : 1;
}
