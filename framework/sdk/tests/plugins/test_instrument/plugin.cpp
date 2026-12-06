// SPDX-License-Identifier: Apache-2.0
// GSDF Test Instrument: a saw synth and a sampler layered, written as one plugin.cpp that calls the SDK's DSP
// directly (gsdf::SawLadderSynth, gsdf::PolySampler, gsdf::Gain), then its output gain block (gsdf::blocks::Gain) run
// as a one-block graph, in -> gain -> out (gsdf::BlockGraph, <gsdf/block_graph.h>).
//
// Two players share the keyboard: a saw synth through a ladder filter, and a sampler that plays a built-in tone (or a
// sample file handed to it) across the keys. Each goes through its own level, and both meet in the output gain. The
// Blend knob moves between them: 0 % is all synth, 100 % all sampler. Each sounds 8 notes at once. The voices are
// not blocks (blocks are effects only); what follows them is.
//
// This plugin never includes <gsdf/license_slot.h>: it shows that a plugin which never names the licensing slot is
// untouched by it.
//
// How it is built: tests/plugins/test_instrument/CMakeLists.txt makes the CLAP, VST3, AU (an `aumu` instrument) and
// the standalone app from this one file, and a real-time audit target. GSDF_TEST_DSP_ONLY leaves out the format
// wrappers, for a test that drives GsdfDsp directly.
#define GSDF_NUM_PARAMS 6

#include <algorithm>
#include <atomic>
#include <cmath>
#include <string>

#include <gsdf/block_graph.h>
#include <gsdf/dsp.h>
#include <gsdf/fader_mix.h>
#include <gsdf/instruments.h>
#include <gsdf/shaping.h>
#include <gsdf/state_bag.h>
#include <gsdf/user_presets.h>

namespace {

// The rows of the first release's parameter table. POSITIONAL: a row's index is the parameter's identity in every
// saved session and preset, so rows are only ever appended (frozen saved identity).
constexpr int kGain = 0, kBlend = 1, kAttack = 2, kRelease = 3, kCutoff = 4, kBendRange = 5;

// The ranges of the targets the controls drive: a driven value is clamped to its target's own row, as the patch
// engine did. The levels' silent end: -60 dB, the bottom of the gain stages' rows (gain/v1, gain/v2: -60..12 dB).
// Synth and sampler (the Settings docs of <gsdf/instruments.h>): attack 0.001..2 s, release 0.01..4 s, bend range
// 1..24 st; the synth's cutoff 80..16000 Hz.
constexpr float kGainMinDb = -60.0f;
constexpr float kAttackMin = 0.001f, kAttackMax = 2.0f;
constexpr float kReleaseMin = 0.01f, kReleaseMax = 4.0f;
constexpr float kCutoffMin = 80.0f, kCutoffMax = 16000.0f;
constexpr float kBendMin = 1.0f, kBendMax = 24.0f;
// Notes at once per player, fixed by the first release's patch (test_instrument.gsdf `tuned`): 8.
constexpr float kVoices = 8.0f;

float clampTo(float v, float lo, float hi) { return std::min(std::max(v, lo), hi); }

// What the six controls set on the players and levels. Blend 0..100 % runs the synth and sampler levels in dB along
// the equal-power law of GSDF Test's Mix (gsdf::equalPowerFaderDb): the synth takes the dry curve, the sampler the
// wet one. The output gain is its block's settings (gsdf::blocks::Gain, which clamps them to its row).
struct Targets {
  float synthDb, samplerDb, outDb[1], attack, release, cutoff, bend;
};

Targets targetsFrom(const float* p) {
  Targets t;
  t.outDb[0] = p[kGain];
  t.synthDb = gsdf::equalPowerFaderDb(p[kBlend], false);
  t.samplerDb = gsdf::equalPowerFaderDb(p[kBlend], true);
  t.attack = clampTo(p[kAttack], kAttackMin, kAttackMax);
  t.release = clampTo(p[kRelease], kReleaseMin, kReleaseMax);
  t.cutoff = clampTo(p[kCutoff], kCutoffMin, kCutoffMax);
  t.bend = clampTo(p[kBendRange], kBendMin, kBendMax);
  return t;
}

}  // namespace

struct GsdfDsp {
  GsdfDsp() {
    // What follows the voices: the output gain, starting where the control DEFAULT puts it.
    gain_ = effects_.add<gsdf::blocks::Gain>("gain", targetsFrom(kDefaults).outDb);
    effects_.connect("in", "gain");
    effects_.connect("gain", "out");
  }

  // Presets as readable text files in <Music>/<Vendor>/<Plugin>/Presets.
  static gsdf::PresetOptions presetOptions(const char* vendor, const char* plugin) {
    return gsdf::musicFolderPresets(vendor, plugin);
  }

  // The control defaults, the table's own column below (checked by a static_assert there).
  static constexpr float kDefaults[GSDF_NUM_PARAMS] = {0.0f, 0.0f, 0.01f, 0.3f, 4000.0f, 2.0f};

  void prepare(const gsdf::ProcessSpec& spec) {
    nch_ = (int) spec.numChannels;
    maxBlock_ = std::max(1, (int) spec.maximumBlockSize);
    // The stages start where the control DEFAULTS put them, not where the current values are. The settings the
    // controls do not drive stay at the players' own defaults (SawLadderSynth::Settings, PolySampler::Settings):
    // synth decay 0.15 s, sustain 0.75, resonance 0.2, level -12 dB; sampler tune 0, level 0 dB.
    const Targets t = targetsFrom(kDefaults);
    synth_.prepare(spec, synthSettings(t));
    keys_.prepare(spec, samplerSettings(t));
    // A fader that starts at its target jumps there, with no 10 ms ramp from unity.
    synthLevel_.prepare(spec);
    synthLevel_.setFaderDecibels(t.synthDb, kGainMinDb);
    synthLevel_.reset();
    keysLevel_.prepare(spec);
    keysLevel_.setFaderDecibels(t.samplerDb, kGainMinDb);
    keysLevel_.reset();
    effects_.prepare(spec);
    keysBuf_.assign((size_t) nch_ * (size_t) maxBlock_, 0.0f);
    keysPtr_.assign((size_t) nch_, nullptr);
    for (int c = 0; c < nch_; ++c) keysPtr_[(size_t) c] = keysBuf_.data() + (size_t) c * (size_t) maxBlock_;
  }

  void reset() {
    synth_.reset();
    keys_.reset();
    synthLevel_.reset();
    keysLevel_.reset();
    effects_.reset();
  }

  int latencySamples() const { return 0; }

  // [main thread] The file hook of the wrappers (a page's chooseFile, the editor's drop zone). The purpose is the id
  // of the stage that reads the file: "keys" feeds the sampler. An empty path is a cancelled dialog.
  void loadFile(const char* purpose, const char* path) {
    if (!purpose || !path || !path[0] || std::string(purpose) != "keys") return;
    if (keys_.loadFile(path)) stateDirty_.store(true, std::memory_order_release);
  }
  bool consumeStateDirty() { return stateDirty_.exchange(false, std::memory_order_acq_rel); }

  // The plugin's own state beyond its parameters: the format, what built each stage, and the sample file, as the
  // first release saved them (frozen saved identity: what an old loader reads).
  void saveState(gsdf::StateBag& bag) const {
    bag.setInt("gsdfcore.format", 2);
    bag.setString("gsdfcore.node.synth", "synth/v1");
    bag.setString("gsdfcore.node.keys", "sampler/v1");
    bag.setString("gsdfcore.node.synthlvl", "gain/v2");
    bag.setString("gsdfcore.node.keyslvl", "gain/v2");
    bag.setString("gsdfcore.node.out", "gain/v1");
    const std::string file = keys_.filePath();
    if (!file.empty()) bag.setString("gsdfcore.file.keys", file);
  }
  // [main thread] A saved file that loads is played; none, or a file gone from this machine, returns to the built-in
  // tone.
  void loadState(const gsdf::StateBag& bag) {
    const std::string file = bag.getString("gsdfcore.file.keys", "");
    if (file.empty() || !keys_.loadFile(file.c_str())) keys_.clearFile();
  }

  void process(gsdf::ProcessContext& ctx, const float* p) {
    processVoices(ctx, p);
    processEffects(ctx.main, p, ctx.offline);

    // Anything NaN, Inf or beyond outputLimit() resets every stage: everything is downstream of the players, so
    // nothing stale can circulate. The SDK's guard then silences the block itself.
    gsdf::AudioBlock<float>& io = ctx.main;
    const size_t n = io.getNumSamples();
    const size_t ch = std::min(io.getNumChannels(), (size_t) nch_);
    bool bad = false;
    for (size_t c = 0; c < ch && !bad; ++c) {
      const float* d = io.getChannelPointer(c);
      for (size_t i = 0; i < n; ++i)
        if (!(std::fabs(d[i]) <= outputLimit())) { bad = true; break; }
    }
    if (bad) reset();
  }

  // +60 dBFS: 48 dB above the hottest legitimate output (0 dBFS through the +12 dB gain), the engine's limit
  // (engine.h kBlowUpLinear). The SDK's guard silences a finite blow-up beyond this in every format.
  float outputLimit() const { return 1000.0f; }

  // The players, each through its level, meeting in the output block: 0 + synth + keys. Public so the null check
  // (tests/render/render_plugin.cpp, GSDF_RENDER_VOICES) can render the voices alone and feed their sum to GSDF Bench
  // running tuning/current.gsdf, the effects that follow them.
  void processVoices(gsdf::ProcessContext& ctx, const float* p) {
    gsdf::AudioBlock<float>& io = ctx.main;
    const size_t n = io.getNumSamples();
    const size_t ch = std::min(io.getNumChannels(), (size_t) nch_);
    const Targets t = targetsFrom(p);

    // The sampler plays into its own buffer, the synth straight into the output block.
    gsdf::AudioBlock<float> keysBlock(keysPtr_.data(), ch, n);
    gsdf::AudioBlock<float> synthBlock(io);
    synth_.set(synthSettings(t));
    synth_.process(synthBlock, ctx.midi);
    keys_.set(samplerSettings(t));
    keys_.process(keysBlock, ctx.midi);

    synthLevel_.setFaderDecibels(t.synthDb, kGainMinDb);
    synthLevel_.process(synthBlock);
    keysLevel_.setFaderDecibels(t.samplerDb, kGainMinDb);
    keysLevel_.process(keysBlock);

    // The two meet: 0 + synth + keys, in that order.
    for (size_t c = 0; c < ch; ++c) {
      float* d = io.getChannelPointer(c);
      const float* k = keysBlock.getChannelPointer(c);
      for (size_t i = 0; i < n; ++i) d[i] = 0.0f + d[i] + k[i];
    }
  }

private:
  // What follows the voices: the output gain block, its target once per host block.
  void processEffects(gsdf::AudioBlock<float>& io, const float* p, bool offline) {
    const Targets t = targetsFrom(p);
    effects_.setSetting(gain_, 0, t.outDb[0]);
    effects_.process(io, nullptr, offline);
  }

  static gsdf::SawLadderSynth::Settings synthSettings(const Targets& t) {
    gsdf::SawLadderSynth::Settings s;  // decay, sustain, resonance and level stay at the player's own defaults
    s.voices = kVoices;
    s.attack = t.attack;
    s.release = t.release;
    s.cutoffHz = t.cutoff;
    s.bendRange = t.bend;
    return s;
  }
  static gsdf::PolySampler::Settings samplerSettings(const Targets& t) {
    gsdf::PolySampler::Settings s;  // tune and level stay at the player's own defaults
    s.voices = kVoices;
    s.attack = t.attack;
    s.release = t.release;
    s.bendRange = t.bend;
    return s;
  }

  gsdf::SawLadderSynth synth_;
  gsdf::PolySampler keys_;
  gsdf::Gain synthLevel_, keysLevel_;
  gsdf::BlockGraph effects_;
  int gain_ = -1;  // the output gain's index in effects_, named as its id
  std::vector<float> keysBuf_;
  std::vector<float*> keysPtr_;
  std::atomic<bool> stateDirty_{false};
  int nch_ = 2, maxBlock_ = 128;
};

#include <gsdf/plugin.h>

// POSITIONAL: the first release's rows (frozen saved identity), field for field: id, label, unit, min, max, default,
// stepCount, group, valueNames, numValueNames, automatable, hidden, readOnly, skew, modulatable, modulatablePerNote.
// The cutoff's skew puts 1 kHz at the middle of the knob: ln(0.5) / ln((1000-80)/(16000-80)) = 0.243.
static constexpr gsdf::ParamInfo kParamTable[GSDF_NUM_PARAMS] = {
    {"gain", "Gain", "dB", -60.0f, 12.0f, 0.0f, 0, nullptr, nullptr, 0, true, false, false, 1.0f, false, false},
    {"blend", "Blend", "%", 0.0f, 100.0f, 0.0f, 0, nullptr, nullptr, 0, true, false, false, 1.0f, false, false},
    {"attack", "Attack", "s", 0.001f, 2.0f, 0.01f, 0, nullptr, nullptr, 0, true, false, false, 1.0f, false, false},
    {"release", "Release", "s", 0.01f, 4.0f, 0.3f, 0, nullptr, nullptr, 0, true, false, false, 1.0f, false, false},
    {"cutoff", "Cutoff", "Hz", 80.0f, 16000.0f, 4000.0f, 0, nullptr, nullptr, 0, true, false, false, 0.243f, false, false},
    {"bendrange", "Bend Range", "st", 1.0f, 24.0f, 2.0f, 0, nullptr, nullptr, 0, true, false, false, 1.0f, false, false},
};

// GsdfDsp starts its stages from the control defaults it holds (kDefaults); they must be this table's.
static_assert(GsdfDsp::kDefaults[kGain] == kParamTable[kGain].defaultValue && GsdfDsp::kDefaults[kBlend] == kParamTable[kBlend].defaultValue &&
                  GsdfDsp::kDefaults[kAttack] == kParamTable[kAttack].defaultValue &&
                  GsdfDsp::kDefaults[kRelease] == kParamTable[kRelease].defaultValue &&
                  GsdfDsp::kDefaults[kCutoff] == kParamTable[kCutoff].defaultValue &&
                  GsdfDsp::kDefaults[kBendRange] == kParamTable[kBendRange].defaultValue,
              "GsdfDsp::kDefaults must be the parameter table's defaults");

static const gsdf::PluginDescriptor kDesc = {
    // The id is this plugin's identity to every host and session: never changed once shipped (frozen saved
    // identity). The version is the project's, never typed here.
    "com.daftsins.gsdfcoretest.instrument", "GSDF Test Instrument", "Daftsins", GSDF_TEST_PLUGINS_VERSION,
    "Test instrument: a synth and a sampler layered.",
    "",
    true,  // an instrument: it plays notes
    kParamTable, GSDF_NUM_PARAMS,
    nullptr, 0,  // no factory presets
    "synth",     // the category hosts file it under
    nullptr, nullptr,  // license, email: none
    2, 2,        // fixed stereo: the voices already fold to mono for a host that insists
};

#if !defined(GSDF_TEST_DSP_ONLY)
#include <gsdf/formats.h>  // CLAP, and every format this target is built as
#endif
