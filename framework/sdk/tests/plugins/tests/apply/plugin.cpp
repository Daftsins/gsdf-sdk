// SPDX-License-Identifier: Apache-2.0
// GSDF Apply Scratch: a test-only plugin written by following the gsdf-sdk skill's "Tuning in the Bench" steps to
// apply the version tests/apply/version.gsdf (GSDF Test's chain reordered and retuned in the Bench). It is never a
// bundle: tests/apply/tests.cmake builds it only with the render driver, and the null check proves it renders exactly
// like GSDF Bench running version.gsdf.
//
// Applied from version.gsdf (notes: version.extras.json): the gain first, then the parallel with the saturator as its
// wet chain, then the ducker. Mix is the one control and drives the parallel; its default (30 %) is what the version
// wants, so no shipped default moves. Every other setting is fixed at the version's value.
#define GSDF_NUM_PARAMS 1

#include <algorithm>
#include <cmath>
#include <vector>

#include <gsdf/blocks.h>
#include <gsdf/dsp.h>
#include <gsdf/sidechain_key.h>

namespace {

constexpr int kMix = 0;

// The fixed settings, each in its block's row order (gsdf::blocks::* kSettings), from version.gsdf.
constexpr float kOutDb[1] = {-3.0f};                 // version.gsdf "out": gain -3 dB
constexpr float kDrive[1] = {6.0f};                  // version.gsdf "drive": drive 6 x
constexpr float kDuck[3] = {50.0f, 2.0f, 200.0f};    // version.gsdf "duck": amount 50 %, attack 2 ms, release 200 ms

}  // namespace

struct GsdfDsp {
  void prepare(const gsdf::ProcessSpec& spec) {
    nch_ = (int) spec.numChannels;
    maxBlock_ = std::max(1, (int) spec.maximumBlockSize);
    // Every block starts at the settings the control DEFAULTS give, the wet chain first so the parallel knows its
    // latency.
    const float mix[1] = {kDefaults[kMix]};
    out_.prepare(spec, kOutDb);
    drive_.prepare(spec, kDrive);
    mix_.prepare(spec, mix, drive_.latencySamples());
    duck_.prepare(spec, kDuck);
    // The ducker's key, delayed by the latency upstream of it: the gain's (0) and the parallel's (its wet chain's).
    key_.prepare(nch_, maxBlock_, out_.latencySamples() + drive_.latencySamples());
    ioPtr_.assign((size_t) nch_, nullptr);
  }

  void reset() {
    out_.reset();
    mix_.reset();
    drive_.reset();
    duck_.reset();
    key_.reset();
  }

  int latencySamples() const { return out_.latencySamples() + drive_.latencySamples() + duck_.latencySamples(); }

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

    out_.set(kOutDb);
    out_.process(s, gsdf::BlockIo{nullptr, offline});

    // The parallel: its wet chain (the saturator) on a copy of the input, then dry and wet meet on its faders.
    const float mix[1] = {p[kMix]};
    mix_.set(mix);
    gsdf::AudioBlock<float>& wet = mix_.beginWet(s);
    drive_.set(kDrive);
    drive_.process(wet, gsdf::BlockIo{nullptr, offline});
    mix_.process(s, wet);

    // The ducker, keyed by the host's key delayed to line up with its input.
    const gsdf::AudioBlock<float>& k = key_.process(key, keyOff, n);
    duck_.set(kDuck);
    duck_.process(s, gsdf::BlockIo{&k, offline});

    // Anything NaN, Inf or beyond outputLimit() resets every stage, GSDF Test's rule.
    for (size_t c = 0; c < s.getNumChannels(); ++c) {
      const float* d = s.getChannelPointer(c);
      for (size_t i = 0; i < n; ++i)
        if (!(std::fabs(d[i]) <= outputLimit())) {
          reset();
          return;
        }
    }
  }

  gsdf::blocks::Gain out_;
  gsdf::blocks::Parallel mix_;
  gsdf::blocks::TanhSaturator drive_;  // the parallel's wet chain
  gsdf::blocks::Ducker duck_;
  gsdf::SidechainKeyDelay key_;
  std::vector<float*> ioPtr_;
  int nch_ = 2, maxBlock_ = 128;  // until prepare(): ProcessSpec's own defaults
  bool lastOffline_ = false;
};

#include <gsdf/plugin.h>

// id, label, unit, min, max, default, stepCount, group, valueNames, numValueNames, automatable, hidden, readOnly, skew,
// modulatable, modulatablePerNote. The Mix row is the parallel's own row (gsdf::blocks::Parallel::kSettings).
static constexpr gsdf::ParamInfo kParamTable[GSDF_NUM_PARAMS] = {
    {"mix", "Mix", "%", 0.0f, 100.0f, 30.0f, 0, nullptr, nullptr, 0, true, false, false, 1.0f, false, false},
};
static_assert(GsdfDsp::kDefaults[kMix] == kParamTable[kMix].defaultValue,
              "GsdfDsp::kDefaults must be the parameter table's defaults");

static const gsdf::PluginDescriptor kDesc = {
    "com.daftsins.gsdfapplyscratch", "GSDF Apply Scratch", "Daftsins", GSDF_TEST_PLUGINS_VERSION,
    "Test only: GSDF Test's chain applied from a Bench version.",
    "",
    false,  // an effect
    kParamTable, GSDF_NUM_PARAMS,
    nullptr, 0,  // no factory presets
    "utility",
    nullptr, nullptr,  // license, email: none
    1, 2,        // mono and stereo
};

#include <gsdf/formats.h>  // CLAP, for the render driver's test host
