// The SDK DSP classes driven by a row of numbers, shared by the golden check and the dsp_ tests so both
// judge one mapping. Each adapter maps the values of a recorded row (golden.json's schedule: tests/golden/<name>/v<N>)
// to the class's calls and does nothing more. Header-only, no platform headers.
#pragma once

#include <gsdf/ducker.h>
#include <gsdf/shaping.h>
#include <gsdf/tanh_saturator.h>

namespace gsdftest {

// gain/v1: gsdf::Gain, the row is the gain in dB.
struct GainRow {
  void prepare(const gsdf::ProcessSpec& s) { g_.prepare(s); }
  void process(gsdf::AudioBlock<float>& io, const float* p) { g_.setGainDecibels(p[0]); g_.process(io); }
  void reset() { g_.reset(); }
  int latencySamples() const { return 0; }
  gsdf::Gain g_;
};

// gain/v2: a fader whose bottom is silence. -60 dB is the row minimum (examples/trim kParamTable).
struct FaderRow {
  static constexpr float kFloorDb = -60.0f;
  // A target set before prepare() is where the fader starts: prepare() jumps to it.
  void prepare(const gsdf::ProcessSpec& s) { g_.prepare(s); }
  void prepareAt(const gsdf::ProcessSpec& s, float startDb) { g_.setFaderDecibels(startDb, kFloorDb); g_.prepare(s); }
  void process(gsdf::AudioBlock<float>& io, const float* p) { g_.setFaderDecibels(p[0], kFloorDb); g_.process(io); }
  int latencySamples() const { return 0; }
  gsdf::Gain g_;
};

// duck/v1: rows are amount %, attack ms, release ms. prepare() starts at the row defaults (Settings{}).
struct DuckRow {
  void prepare(const gsdf::ProcessSpec& s) { d_.prepare(s, gsdf::SidechainDucker::Settings{}); }
  void prepareAt(const gsdf::ProcessSpec& s, const float* p) { d_.prepare(s, {p[0], p[1], p[2]}); }
  void process(gsdf::AudioBlock<float>& io, const float* p) { d_.set({p[0], p[1], p[2]}); d_.process(io); }
  void process(gsdf::AudioBlock<float>& io, const gsdf::AudioBlock<float>& key, const float* p) {
    d_.set({p[0], p[1], p[2]});
    d_.process(io, key);
  }
  int latencySamples() const { return d_.latencySamples(); }
  gsdf::SidechainDucker d_;
};

// shape/v1: the row is the drive. The quality (live or offline) comes from the spec and setOffline().
struct ShapeRow {
  void prepare(const gsdf::ProcessSpec& s) { sat_.prepare(s); }
  void setOffline(bool offline) { sat_.setOffline(offline); }
  void process(gsdf::AudioBlock<float>& io, const float* p) { sat_.setDrive(p[0]); sat_.process(io); }
  int latencySamples() const { return gsdf::OversampledTanhSaturator::latencySamples(); }
  gsdf::OversampledTanhSaturator sat_;
};

}  // namespace gsdftest
