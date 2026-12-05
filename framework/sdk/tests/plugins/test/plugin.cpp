// SPDX-License-Identifier: Apache-2.0
// GSDF Test: a dry/wet saturator with a sidechain ducker, written as one plugin.cpp that calls the SDK's DSP
// directly (gsdf::Gain, OversampledTanhSaturator, SidechainDucker, IntegerDelayLine).
//
// Signal flow: the input goes to a dry gain and, as a copy, through the oversampled saturator to a wet gain;
// the two meet in the output gain, and a ducker listens to the sidechain and pushes the finished sound down.
// Mix runs the dry and wet gains along an equal-power law. The saturator adds 28 samples of latency, so the dry
// path and the sidechain key are delayed by the same 28 samples to line up with it.
//
// How it is built: tests/plugins/test/CMakeLists.txt makes the CLAP, VST3, AU and the standalone app from this one
// file (gsdf_add_plugin, gsdf_add_standalone), and a real-time audit target (gsdf_add_rt_test).
#define GSDF_NUM_PARAMS 4

#include <algorithm>
#include <cmath>
#include <vector>

#include <gsdf/dsp.h>
#include <gsdf/ducker.h>
#include <gsdf/license_slot.h>
#include <gsdf/shaping.h>
#include <gsdf/state_bag.h>
#include <gsdf/tanh_saturator.h>
#include <gsdf/user_presets.h>

namespace {

// The rows of the first release's parameter table. POSITIONAL: a row's index is the parameter's identity in every
// saved session and preset, so rows are only ever appended (frozen saved identity).
constexpr int kGain = 0, kMix = 1, kDrive = 2, kDuck = 3;

// The range of the gain stages' own parameter (gain/v1 and gain/v2 rows, "Gain", -60..12 dB): a driven target is
// clamped to the target's row, as the patch engine did.
constexpr float kGainMinDb = -60.0f, kGainMaxDb = 12.0f;
// The saturator's drive row (shape/v1, "Drive", 1..20 x) and the ducker's amount row (duck/v1, "Amount", 0..100 %).
constexpr float kDriveMin = 1.0f, kDriveMax = 20.0f;
constexpr float kAmountMin = 0.0f, kAmountMax = 100.0f;
// The ducker's attack and release, fixed by the first release's patch (test.gsdf `tuned`): a quick 5 ms dip and a
// 120 ms return.
constexpr float kDuckAttackMs = 5.0f, kDuckReleaseMs = 120.0f;

// Mix 0..100 % runs the dry and wet gains in dB along an equal-power law: 20*log10 of cos and sin (pi/2 * mix),
// rounded to 0.01 dB (test.gsdf). -60 is the silent end of the faders.
struct CurvePoint { double x, y; };
constexpr CurvePoint kDryCurve[] = {{0, 0}, {25, -0.69}, {50, -3.01}, {75, -8.34}, {100, -60}};
constexpr CurvePoint kWetCurve[] = {{0, -60}, {25, -8.34}, {50, -3.01}, {75, -0.69}, {100, 0}};

// A control through a curve between its points, interpolated in double, cast to float and clamped to the target's
// range. Beyond the first or last point the curve holds its end value.
template <size_t N>
float throughCurve(float control, const CurvePoint (&pts)[N], float lo, float hi) {
  const double x = control;
  double v;
  if (x <= pts[0].x) v = pts[0].y;
  else if (x >= pts[N - 1].x) v = pts[N - 1].y;
  else {
    size_t k = 1;
    while (pts[k].x < x) ++k;
    const double t = (x - pts[k - 1].x) / (pts[k].x - pts[k - 1].x);
    v = pts[k - 1].y + t * (pts[k].y - pts[k - 1].y);
  }
  return std::min(std::max((float) v, lo), hi);
}

float clampTo(float v, float lo, float hi) { return std::min(std::max(v, lo), hi); }

// What the four controls set on the stages.
struct Targets {
  float dryDb, wetDb, outDb, drive, duckPercent;
};

Targets targetsFrom(const float* p) {
  Targets t;
  t.outDb = clampTo(p[kGain], kGainMinDb, kGainMaxDb);
  t.dryDb = throughCurve(p[kMix], kDryCurve, kGainMinDb, kGainMaxDb);
  t.wetDb = throughCurve(p[kMix], kWetCurve, kGainMinDb, kGainMaxDb);
  t.drive = clampTo(p[kDrive], kDriveMin, kDriveMax);
  t.duckPercent = clampTo(p[kDuck], kAmountMin, kAmountMax);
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
    keyW_ = std::max(nch_, kKeyChannels);
    maxBlock_ = std::max(1, (int) spec.maximumBlockSize);
    offline_ = spec.offline;
    // The stages start where the control DEFAULTS put them, not where the current values are.
    float defaults[GSDF_NUM_PARAMS] = {};
    for (int i = 0; i < GSDF_NUM_PARAMS; ++i) defaults[i] = kDefaults[i];
    const Targets t = targetsFrom(defaults);
    // A fader that starts at its target jumps there, with no 10 ms ramp from unity (a wet gain starting at silence
    // would otherwise be heard for those 10 ms).
    dry_.prepare(spec);
    dry_.setFaderDecibels(t.dryDb, kGainMinDb);
    dry_.reset();
    wet_.prepare(spec);
    wet_.setFaderDecibels(t.wetDb, kGainMinDb);
    wet_.reset();
    out_.prepare(spec);
    sat_.prepare(spec);
    sat_.setOffline(offline_);
    duck_.prepare(spec, {t.duckPercent, kDuckAttackMs, kDuckReleaseMs});
    dryDelay_.prepare(nch_, gsdf::OversampledTanhSaturator::latencySamples());
    keyDelay_.prepare(keyW_, gsdf::OversampledTanhSaturator::latencySamples());
    wetBuf_.assign((size_t) nch_ * (size_t) maxBlock_, 0.0f);
    keyBuf_.assign((size_t) keyW_ * (size_t) maxBlock_, 0.0f);
    ioPtr_.assign((size_t) nch_, nullptr);
    wetPtr_.assign((size_t) nch_, nullptr);
    keyPtr_.assign((size_t) keyW_, nullptr);
    for (int c = 0; c < nch_; ++c) wetPtr_[(size_t) c] = wetBuf_.data() + (size_t) c * (size_t) maxBlock_;
    for (int c = 0; c < keyW_; ++c) keyPtr_[(size_t) c] = keyBuf_.data() + (size_t) c * (size_t) maxBlock_;
  }

  void reset() {
    dry_.reset();
    wet_.reset();
    out_.reset();
    sat_.reset();
    duck_.reset();
    dryDelay_.reset();
    keyDelay_.reset();
  }

  int latencySamples() const { return gsdf::OversampledTanhSaturator::latencySamples(); }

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
  // The key is at most this wide (the engine's kKeyChannels: a stereo key; a wider main bus widens it).
  static constexpr int kKeyChannels = 2;

  void run(gsdf::AudioBlock<float>& io, const gsdf::AudioBlock<float>* key, const float* p, bool offline) {
    const size_t total = io.getNumSamples();
    const int ioCh = std::min((int) io.getNumChannels(), nch_);
    if (offline != offline_) {
      offline_ = offline;
      sat_.setOffline(offline);
    }
    for (size_t pos = 0; pos < total;) {
      const size_t n = std::min(total - pos, (size_t) maxBlock_);
      for (int c = 0; c < ioCh; ++c) ioPtr_[(size_t) c] = io.getChannelPointer((size_t) c) + pos;
      gsdf::AudioBlock<float> s(ioPtr_.data(), (size_t) ioCh, n);
      runSlice(s, key, pos, p);
      pos += n;
    }
  }

  void runSlice(gsdf::AudioBlock<float>& s, const gsdf::AudioBlock<float>* key, size_t keyOff, const float* p) {
    const size_t n = s.getNumSamples();
    const size_t ch = s.getNumChannels();
    const Targets t = targetsFrom(p);

    // The wet path: a copy of the input, saturated, then its gain.
    for (size_t c = 0; c < ch; ++c) std::copy(s.getChannelPointer(c), s.getChannelPointer(c) + n, wetPtr_[c]);
    gsdf::AudioBlock<float> wet(wetPtr_.data(), ch, n);
    sat_.setDrive(t.drive);
    sat_.process(wet);
    wet_.setFaderDecibels(t.wetDb, kGainMinDb);
    wet_.process(wet);

    // The dry path: its gain, then the saturator's latency so it lines up with the wet path.
    dry_.setFaderDecibels(t.dryDb, kGainMinDb);
    dry_.process(s);
    dryDelay_.process(s, gsdf::OversampledTanhSaturator::latencySamples());

    // The two meet: 0 + dry + wet, in that order.
    for (size_t c = 0; c < ch; ++c) {
      float* d = s.getChannelPointer(c);
      const float* w = wet.getChannelPointer(c);
      for (size_t i = 0; i < n; ++i) d[i] = 0.0f + d[i] + w[i];
    }
    out_.setGainDecibels(t.outDb);
    out_.process(s);

    // The ducker's key: the host's when it covers the block, else silence, delayed like the dry path. A key is as
    // wide as its own channels (at most keyW_); silence is keyW_ wide.
    size_t kc = 0;
    if (key && key->getNumSamples() >= keyOff + n) kc = std::min(key->getNumChannels(), (size_t) keyW_);
    const size_t kw = kc > 0 ? kc : (size_t) keyW_;
    for (size_t c = 0; c < kw; ++c) {
      float* d = keyPtr_[c];
      if (c < kc) std::copy(key->getChannelPointer(c) + keyOff, key->getChannelPointer(c) + keyOff + n, d);
      else std::fill(d, d + n, 0.0f);
    }
    gsdf::AudioBlock<float> k(keyPtr_.data(), kw, n);
    keyDelay_.process(k, gsdf::OversampledTanhSaturator::latencySamples());
    duck_.set({t.duckPercent, kDuckAttackMs, kDuckReleaseMs});
    duck_.process(s, k);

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

  gsdf::Gain dry_, wet_, out_;
  gsdf::OversampledTanhSaturator sat_;
  gsdf::SidechainDucker duck_;
  gsdf::IntegerDelayLine dryDelay_, keyDelay_;
  std::vector<float> wetBuf_, keyBuf_;
  std::vector<float*> ioPtr_, wetPtr_, keyPtr_;
  int nch_ = 2, keyW_ = 2, maxBlock_ = 128;
  bool offline_ = false, lastOffline_ = false;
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
