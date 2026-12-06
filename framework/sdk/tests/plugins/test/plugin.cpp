// SPDX-License-Identifier: Apache-2.0
// GSDF Test: a dry/wet saturator with a sidechain ducker, written as one plugin.cpp wired from the SDK's blocks
// (<gsdf/blocks.h>: Parallel, TanhSaturator, Gain, Ducker) and its key delay (gsdf::SidechainKeyDelay).
//
// Signal flow: a parallel splits the input into a dry path and a wet chain, the oversampled saturator; the two meet
// on the parallel's equal-power faders (Mix), then the output gain, and a ducker listens to the sidechain and pushes
// the finished sound down. The saturator adds 28 samples of latency: the parallel delays its dry path by its wet
// chain's latency, and the key is delayed by the latency upstream of the ducker, so everything lines up.
//
// How it is built: tests/plugins/test/CMakeLists.txt makes the CLAP, VST3, AU and the standalone app from this one
// file (gsdf_add_plugin, gsdf_add_standalone), and a real-time audit target (gsdf_add_rt_test).
#define GSDF_NUM_PARAMS 4

#include <algorithm>
#include <cmath>
#include <vector>

#include <gsdf/blocks.h>
#include <gsdf/dsp.h>
#include <gsdf/license_slot.h>
#include <gsdf/sidechain_key.h>
#include <gsdf/state_bag.h>
#include <gsdf/user_presets.h>

namespace {

// The rows of the first release's parameter table. POSITIONAL: a row's index is the parameter's identity in every
// saved session and preset, so rows are only ever appended (frozen saved identity).
constexpr int kGain = 0, kMix = 1, kDrive = 2, kDuck = 3;

// The ducker's attack and release, fixed by the first release's patch (test.gsdf `tuned`): a quick 5 ms dip and a
// 120 ms return.
constexpr float kDuckAttackMs = 5.0f, kDuckReleaseMs = 120.0f;

// What the four controls set on the blocks, each as the block's settings in its row order (gsdf::blocks::*
// kSettings); every block clamps them to its own rows. Mix runs the parallel's faders along equalPowerFaderDb.
struct Targets {
  float mix[1], outDb[1], drive[1], duck[3];
};

Targets targetsFrom(const float* p) {
  Targets t;
  t.mix[0] = p[kMix];
  t.outDb[0] = p[kGain];
  t.drive[0] = p[kDrive];
  t.duck[0] = p[kDuck];
  t.duck[1] = kDuckAttackMs;
  t.duck[2] = kDuckReleaseMs;
  return t;
}

}  // namespace

struct GsdfDsp {
  GsdfDsp() {
    // Read once per process on a background thread; this call never waits. A private implementation takes the
    // slot by registering itself (gsdf::registerLicenseSlot); with none, the free slot answers Licensed.
    gsdf::LicenseCache::get().startOnce(gsdf::licenseSlot());
  }

  // Presets as readable text files in <Music>/<Vendor>/<Plugin>/Presets.
  static gsdf::PresetOptions presetOptions(const char* vendor, const char* plugin) {
    return gsdf::musicFolderPresets(vendor, plugin);
  }

  void prepare(const gsdf::ProcessSpec& spec) {
    nch_ = (int) spec.numChannels;
    maxBlock_ = std::max(1, (int) spec.maximumBlockSize);
    // The blocks start where the control DEFAULTS put them, not where the current values are.
    const Targets t = targetsFrom(kDefaults);
    drive_.prepare(spec, t.drive);
    mix_.prepare(spec, t.mix, drive_.latencySamples());
    out_.prepare(spec, t.outDb);
    duck_.prepare(spec, t.duck);
    // The ducker's key, delayed by the latency upstream of the ducker: the parallel's, which is its wet chain's.
    key_.prepare(nch_, maxBlock_, drive_.latencySamples());
    ioPtr_.assign((size_t) nch_, nullptr);
  }

  void reset() {
    mix_.reset();
    drive_.reset();
    out_.reset();
    duck_.reset();
    key_.reset();
  }

  int latencySamples() const { return drive_.latencySamples(); }

  // The plugin's own state beyond its parameters: the format and what built each stage, as the first release saved
  // them (frozen saved identity: what an old loader reads). Nothing is read back; the values live in the SDK blob.
  void saveState(gsdf::StateBag& bag) const {
    bag.setInt("gsdfcore.format", 2);
    bag.setString("gsdfcore.node.dry", "gain/v2");
    bag.setString("gsdfcore.node.drive", "shape/v1");
    bag.setString("gsdfcore.node.wet", "gain/v2");
    bag.setString("gsdfcore.node.out", "gain/v1");
    bag.setString("gsdfcore.node.duck", "duck/v1");
  }
  void loadState(const gsdf::StateBag&) {}

  // The host's form (what every format calls when both exist).
  void process(gsdf::ProcessContext& ctx, const float* p) {
    lastOffline_ = ctx.offline;
    run(ctx.main, &ctx.sidechain, p, ctx.offline);
    gsdf::LicenseCache::get().applyAudioHook(ctx.main);
  }
  // The two-block form: its presence makes every format grow the Sidechain input. It runs the same path with the
  // offline flag the context form last saw.
  void process(gsdf::AudioBlock<float>& io, gsdf::AudioBlock<float>& key, const float* p) {
    run(io, &key, p, lastOffline_);
    gsdf::LicenseCache::get().applyAudioHook(io);
  }

  // +60 dBFS: 48 dB above the hottest legitimate output (0 dBFS through the +12 dB gain), the engine's limit
  // (engine.h kBlowUpLinear). The SDK's guard silences a finite blow-up beyond this in every format.
  float outputLimit() const { return 1000.0f; }

  // The control defaults, the table's own column below (checked by a static_assert there).
  static constexpr float kDefaults[GSDF_NUM_PARAMS] = {0.0f, 0.0f, 2.0f, 0.0f};

private:
  void run(gsdf::AudioBlock<float>& io, const gsdf::AudioBlock<float>* key, const float* p, bool offline) {
    const size_t total = io.getNumSamples();
    const int ioCh = std::min((int) io.getNumChannels(), nch_);
    for (size_t pos = 0; pos < total;) {
      const size_t n = std::min(total - pos, (size_t) maxBlock_);
      for (int c = 0; c < ioCh; ++c) ioPtr_[(size_t) c] = io.getChannelPointer((size_t) c) + pos;
      gsdf::AudioBlock<float> s(ioPtr_.data(), (size_t) ioCh, n);
      runSlice(s, key, pos, p, offline);
      pos += n;
    }
  }

  void runSlice(gsdf::AudioBlock<float>& s, const gsdf::AudioBlock<float>* key, size_t keyOff, const float* p,
                bool offline) {
    const size_t n = s.getNumSamples();
    const size_t ch = s.getNumChannels();
    const Targets t = targetsFrom(p);

    // The parallel: its wet chain (the saturator) on a copy of the input, then dry and wet meet on its faders.
    mix_.set(t.mix);
    gsdf::AudioBlock<float>& wet = mix_.beginWet(s);
    drive_.set(t.drive);
    drive_.process(wet, gsdf::BlockIo{nullptr, offline});
    mix_.process(s, wet);

    out_.set(t.outDb);
    out_.process(s, gsdf::BlockIo{nullptr, offline});

    // The ducker, keyed by the host's key delayed to line up with its input.
    const gsdf::AudioBlock<float>& k = key_.process(key, keyOff, n);
    duck_.set(t.duck);
    duck_.process(s, gsdf::BlockIo{&k, offline});

    // Anything NaN, Inf or beyond outputLimit() resets every stage and delay line: everything is downstream of the
    // input, so nothing stale can circulate. The SDK's guard then silences the block itself.
    bool bad = false;
    for (size_t c = 0; c < ch && !bad; ++c) {
      const float* d = s.getChannelPointer(c);
      for (size_t i = 0; i < n; ++i)
        if (!(std::fabs(d[i]) <= outputLimit())) { bad = true; break; }
    }
    if (bad) reset();
  }

  gsdf::blocks::Parallel mix_;
  gsdf::blocks::TanhSaturator drive_;  // the parallel's wet chain
  gsdf::blocks::Gain out_;
  gsdf::blocks::Ducker duck_;
  gsdf::SidechainKeyDelay key_;
  std::vector<float*> ioPtr_;
  int nch_ = 2, maxBlock_ = 128;  // until prepare(): ProcessSpec's own defaults
  bool lastOffline_ = false;
};

#include <gsdf/plugin.h>

// POSITIONAL: the first release's rows (frozen saved identity), field for field: id, label, unit, min, max, default,
// stepCount, group, valueNames, numValueNames, automatable, hidden, readOnly, skew, modulatable, modulatablePerNote.
static constexpr gsdf::ParamInfo kParamTable[GSDF_NUM_PARAMS] = {
    {"gain", "Gain", "dB", -60.0f, 12.0f, 0.0f, 0, nullptr, nullptr, 0, true, false, false, 1.0f, false, false},
    {"mix", "Mix", "%", 0.0f, 100.0f, 0.0f, 0, nullptr, nullptr, 0, true, false, false, 1.0f, false, false},
    {"drive", "Drive", "x", 1.0f, 20.0f, 2.0f, 0, nullptr, nullptr, 0, true, false, false, 1.0f, false, false},
    {"duck", "Duck", "%", 0.0f, 100.0f, 0.0f, 0, nullptr, nullptr, 0, true, false, false, 1.0f, false, false},
};

// GsdfDsp starts its stages from the control defaults it holds (kDefaults); they must be this table's.
static_assert(GsdfDsp::kDefaults[kGain] == kParamTable[kGain].defaultValue && GsdfDsp::kDefaults[kMix] == kParamTable[kMix].defaultValue &&
                  GsdfDsp::kDefaults[kDrive] == kParamTable[kDrive].defaultValue &&
                  GsdfDsp::kDefaults[kDuck] == kParamTable[kDuck].defaultValue,
              "GsdfDsp::kDefaults must be the parameter table's defaults");

static const gsdf::PluginDescriptor kDesc = {
    // The id is this plugin's identity to every host and session: never changed once shipped (frozen saved
    // identity). The version is the project's, never typed here.
    "com.daftsins.gsdfcoretest", "GSDF Test", "Daftsins", GSDF_TEST_PLUGINS_VERSION,
    "Test plugin: a dry/wet saturator with a sidechain ducker.",
    "",
    false,  // an effect
    kParamTable, GSDF_NUM_PARAMS,
    nullptr, 0,  // no factory presets
    "utility",   // the category hosts file it under
    nullptr, nullptr,  // license, email: none
    1, 2,        // mono and stereo; the DSP follows the channel count the host picks
};

#include <gsdf/formats.h>  // CLAP, and every format this target is built as
