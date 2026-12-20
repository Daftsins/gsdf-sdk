// SPDX-License-Identifier: Apache-2.0
// GSDF Test: a dry/wet saturator with a sidechain ducker, written as one plugin.cpp: a graph of the SDK's blocks
// (<gsdf/blocks.h>: DryWet, TanhSaturator, Gain, Ducker) run by gsdf::BlockGraph (<gsdf/block_graph.h>).
//
// The graph:   in -> drive -> mix.wet      in -> mix.dry      mix -> gain -> duck -> out      in.sidechain -> duck.key
//
// The input splits into the dry input of the mix and the oversampled saturator, whose output is the mix's wet input;
// the two meet on the mix's equal-power faders (Mix), then the output gain, and a ducker listens to the sidechain and
// pushes the finished sound down. The saturator adds 28 samples of latency: the graph hands the mix that delay for its
// dry input (applied before the dry fader) and delays the key by the same 28 to meet the ducker's input, so everything
// lines up.
//
// Tuning: the ducker's attack and release are the two rows of kTuning (<gsdf/tuning.h>), constants tuned by ear:
// edit a row, rebuild, listen -- or build with -DGSDF_TUNING_CONTROLS=ON, move them as host parameters, and copy the
// rows from test/tuning/kept.txt. A tuning build's window also shows the output's peak, a readout (kReadouts,
// <gsdf/tuning_readouts.h>).
//
// How it is built: tests/plugins/test/CMakeLists.txt makes the CLAP, VST3, AU and the standalone app from this one
// file (gsdf_add_plugin, gsdf_add_standalone), and a real-time audit target (gsdf_add_rt_test).
#define GSDF_NUM_PARAMS 4

#include <algorithm>
#include <cmath>
#include <iterator>
#include <vector>

#include <gsdf/block_graph.h>
#include <gsdf/dsp.h>
#include <gsdf/license_slot.h>
#include <gsdf/state_bag.h>
#include <gsdf/tuning.h>
#include <gsdf/tuning_readouts.h>
#include <gsdf/user_presets.h>

namespace {

// The rows of the first release's parameter table. POSITIONAL: a row's index is the parameter's identity in every
// saved session and preset, so rows are only ever appended (frozen saved identity).
constexpr int kGain = 0, kMix = 1, kDrive = 2, kDuck = 3;

// What is tuned by ear. Values: the first release's patch, 5 ms dip and 120 ms return (frozen
// saved sound: the reference recordings hold them). Ranges: gsdf::blocks::Ducker's own attack and release rows.
static constexpr gsdf::TuningValue kTuning[] = {
    {"duck_attack_ms", 5.0f, 0.1f, 100.0f, "ms"},
    {"duck_release_ms", 120.0f, 10.0f, 1000.0f, "ms"},
};
constexpr int kTuneDuckAttack = 0, kTuneDuckRelease = 1;
#define GSDF_TUNING_TABLE kTuning  // a tuning build (-DGSDF_TUNING_CONTROLS=ON) shows each row as a host parameter

// What a tuning build's window shows while the rows are tuned. Range: -60 dB to the +12 dB the Gain control reaches.
static constexpr gsdf::TuningReadout kReadouts[] = {
    {"out_peak_db", -60.0f, 12.0f, "dB"},
};
constexpr int kReadOutPeak = 0;

// What the four controls set on the blocks, each as the block's settings in its row order (gsdf::blocks::*
// kSettings); every block clamps them to its own rows. Mix runs the mix's faders along equalPowerFaderDb.
struct Targets {
  float mix[1], outDb[1], drive[1], duck[3];
};

Targets targetsFrom(const float* p, float duckAttackMs, float duckReleaseMs) {
  Targets t;
  t.mix[0] = p[kMix];
  t.outDb[0] = p[kGain];
  t.drive[0] = p[kDrive];
  t.duck[0] = p[kDuck];
  t.duck[1] = duckAttackMs;
  t.duck[2] = duckReleaseMs;
  return t;
}

}  // namespace

struct GsdfDsp {
  GsdfDsp() {
    // Read once per process on a background thread; this call never waits. A private implementation takes the
    // slot by registering itself (gsdf::registerLicenseSlot); with none, the free slot answers Licensed.
    gsdf::LicenseCache::get().startOnce(gsdf::licenseSlot());
    // The blocks start where the control DEFAULTS put them, not where the current values are (prepare starts every
    // block at the settings it was added with).
    const Targets t = targetsFrom(kDefaults, kTuning[kTuneDuckAttack].value, kTuning[kTuneDuckRelease].value);
    mix_ = graph_.add<gsdf::blocks::DryWet>("mix", t.mix);
    drive_ = graph_.add<gsdf::blocks::TanhSaturator>("drive", t.drive);
    gain_ = graph_.add<gsdf::blocks::Gain>("gain", t.outDb);
    duck_ = graph_.add<gsdf::blocks::Ducker>("duck", t.duck);
    graph_.connect("in", "drive");
    graph_.connect("in", "mix.dry");
    graph_.connect("drive", "mix.wet");
    graph_.connect("mix", "gain");
    graph_.connect("gain", "duck");
    graph_.connect("in.sidechain", "duck.key");
    graph_.connect("duck", "out");
  }

  // Presets as readable text files in <Music>/<Vendor>/<Plugin>/Presets.
  static gsdf::PresetOptions presetOptions(const char* vendor, const char* plugin) {
    return gsdf::musicFolderPresets(vendor, plugin);
  }

  void prepare(const gsdf::ProcessSpec& spec) {
    nch_ = (int) spec.numChannels;
    tuning_.prepare(spec.sampleRate);
    graph_.prepare(spec);
  }

  void reset() { graph_.reset(); }

  int latencySamples() const { return graph_.latencySamples(); }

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
    // The four controls' targets, once per host block; the graph reads them at each slice of at most
    // maximumBlockSize.
    tuning_.advance(io.getNumSamples());
    const Targets t = targetsFrom(p, tuning_[kTuneDuckAttack], tuning_[kTuneDuckRelease]);
    graph_.setSetting(mix_, 0, t.mix[0]);
    graph_.setSetting(drive_, 0, t.drive[0]);
    graph_.setSetting(gain_, 0, t.outDb[0]);
    for (int r = 0; r < 3; ++r) graph_.setSetting(duck_, r, t.duck[r]);
    graph_.process(io, key, offline);

    // Anything NaN, Inf or beyond outputLimit() resets every stage and delay line: everything is downstream of the
    // input, so nothing stale can circulate. The SDK's guard then silences the block itself.
    const size_t n = io.getNumSamples();
    const size_t ch = std::min(io.getNumChannels(), (size_t) nch_);
    bool bad = false;
    float peak = 0.0f;
    for (size_t c = 0; c < ch && !bad; ++c) {
      const float* d = io.getChannelPointer(c);
      for (size_t i = 0; i < n; ++i) {
        const float a = std::fabs(d[i]);
        if (!(a <= outputLimit())) { bad = true; break; }
        peak = a > peak ? a : peak;
      }
    }
    if (bad) reset();
    readouts_.setDb(kReadOutPeak, peak);  // the tuning build's window shows it; a release compiles it to nothing
  }

  // The graph and its blocks, each index named as the block's id: mix, drive (the mix's wet input), gain, duck.
  gsdf::BlockGraph graph_;
  gsdf::Tuning<std::size(kTuning)> tuning_{kTuning};  // the ducker times, the table's constants
  gsdf::TuningReadouts<std::size(kReadouts)> readouts_{kReadouts};  // the output's peak, in a tuning build
  int mix_ = -1, drive_ = -1, gain_ = -1, duck_ = -1;
  int nch_ = 2;  // until prepare(): ProcessSpec's own default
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
