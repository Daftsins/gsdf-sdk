// SPDX-License-Identifier: Apache-2.0
// GSDF Apply Scratch: a test-only plugin written by following the gsdf-sdk skill's "Tuning in the Bench" steps to
// apply the version tests/apply/version.gsdf (a graph tuned in the Bench). It is never a bundle: tests/apply/
// tests.cmake builds it only with the render driver, and the null check proves it renders exactly like GSDF Bench
// running version.gsdf.
//
// Applied from version.gsdf (notes: version.extras.json), its blocks, wires (in its order) and bypass:
//
//   in -> pre (bypassed) -> drive -> mix.wet      pre -> mix.dry      mix -> duck -> out      in.sidechain -> duck.key
//   pre -> tone -> out
//
// Mix is the one control and drives the mix; its default (30 %) is what the version wants, so no shipped default
// moves. Every other setting is fixed at the version's value.
#define GSDF_NUM_PARAMS 1

#include <algorithm>
#include <cmath>
#include <vector>

#include <gsdf/block_graph.h>
#include <gsdf/dsp.h>

namespace {

constexpr int kMix = 0;

// The fixed settings, each in its block's row order (gsdf::blocks::* kSettings), from version.gsdf.
constexpr float kPreDb[1] = {-2.0f};                 // version.gsdf "pre": gain -2 dB, bypassed
constexpr float kDrive[1] = {6.0f};                  // version.gsdf "drive": drive 6 x
constexpr float kDuck[3] = {50.0f, 2.0f, 200.0f};    // version.gsdf "duck": amount 50 %, attack 2 ms, release 200 ms
constexpr float kToneDb[1] = {-12.0f};               // version.gsdf "tone": gain -12 dB
constexpr bool kPreBypassed = true;                  // version.gsdf "pre": "bypass": true

}  // namespace

struct GsdfDsp {
  GsdfDsp() {
    // Every block starts at the settings the control DEFAULTS give; the ids are version.gsdf's.
    const float mix[1] = {kDefaults[kMix]};
    graph_.add<gsdf::blocks::Gain>("pre", kPreDb, kPreBypassed);
    graph_.add<gsdf::blocks::TanhSaturator>("drive", kDrive);
    mix_ = graph_.add<gsdf::blocks::DryWet>("mix", mix);
    graph_.add<gsdf::blocks::Ducker>("duck", kDuck);
    graph_.add<gsdf::blocks::Gain>("tone", kToneDb);
    // version.gsdf's wires, in its order (the order is the sum order: duck, then tone, at out).
    graph_.connect("in", "pre");
    graph_.connect("pre", "drive");
    graph_.connect("drive", "mix.wet");
    graph_.connect("pre", "mix.dry");
    graph_.connect("mix", "duck");
    graph_.connect("in.sidechain", "duck.key");
    graph_.connect("pre", "tone");
    graph_.connect("duck", "out");
    graph_.connect("tone", "out");
  }

  void prepare(const gsdf::ProcessSpec& spec) {
    nch_ = (int) spec.numChannels;
    graph_.prepare(spec);
  }

  void reset() { graph_.reset(); }

  int latencySamples() const { return graph_.latencySamples(); }

  void process(gsdf::ProcessContext& ctx, const float* p) {
    lastOffline_ = ctx.offline;
    run(ctx.main, &ctx.sidechain, p, ctx.offline);
  }
  // The two-block form: its presence makes every format grow the Sidechain input the ducker reads.
  void process(gsdf::AudioBlock<float>& io, gsdf::AudioBlock<float>& key, const float* p) {
    run(io, &key, p, lastOffline_);
  }

  // +60 dBFS, GSDF Test's limit and its source (tests/plugins/test/plugin.cpp: 48 dB above the hottest legitimate
  // output, engine.h kBlowUpLinear).
  float outputLimit() const { return 1000.0f; }

  // The control default, the table's own column below (checked by a static_assert there).
  static constexpr float kDefaults[GSDF_NUM_PARAMS] = {30.0f};

private:
  void run(gsdf::AudioBlock<float>& io, const gsdf::AudioBlock<float>* key, const float* p, bool offline) {
    // The control into its block's settings, once per host block; the graph reads it at each slice.
    graph_.setSetting(mix_, 0, p[kMix]);
    graph_.process(io, key, offline);

    // Anything NaN, Inf or beyond outputLimit() resets every block and delay line, GSDF Test's rule.
    const size_t n = io.getNumSamples();
    const size_t ch = std::min(io.getNumChannels(), (size_t) nch_);
    for (size_t c = 0; c < ch; ++c) {
      const float* d = io.getChannelPointer(c);
      for (size_t i = 0; i < n; ++i)
        if (!(std::fabs(d[i]) <= outputLimit())) {
          graph_.reset();
          return;
        }
    }
  }

  gsdf::BlockGraph graph_;
  int mix_ = -1;  // the mix's index in graph_, named as its id
  int nch_ = 2;   // until prepare(): ProcessSpec's own default
  bool lastOffline_ = false;
};

#include <gsdf/plugin.h>

// id, label, unit, min, max, default, stepCount, group, valueNames, numValueNames, automatable, hidden, readOnly, skew,
// modulatable, modulatablePerNote. The Mix row is the dry_wet's own row (gsdf::blocks::DryWet::kSettings).
static constexpr gsdf::ParamInfo kParamTable[GSDF_NUM_PARAMS] = {
    {"mix", "Mix", "%", 0.0f, 100.0f, 30.0f, 0, nullptr, nullptr, 0, true, false, false, 1.0f, false, false},
};
static_assert(GsdfDsp::kDefaults[kMix] == kParamTable[kMix].defaultValue,
              "GsdfDsp::kDefaults must be the parameter table's defaults");

static const gsdf::PluginDescriptor kDesc = {
    "com.daftsins.gsdfapplyscratch", "GSDF Apply Scratch", "Daftsins", GSDF_TEST_PLUGINS_VERSION,
    "Test only: a Bench version's graph applied by the skill's steps.",
    "",
    false,  // an effect
    kParamTable, GSDF_NUM_PARAMS,
    nullptr, 0,  // no factory presets
    "utility",
    nullptr, nullptr,  // license, email: none
    1, 2,        // mono and stereo
};

#include <gsdf/formats.h>  // CLAP, for the render driver's test host
