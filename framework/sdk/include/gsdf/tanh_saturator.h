// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: an oversampled tanh saturator with a cheap live quality and a heavier offline quality,
// both at one fixed latency.
//
// tanh(x * drive) between an up- and a down-sampler: 2x while playing, 8x for a bounce, built on
// QualityPair (resample.h) so the plugin reports one latency whichever is running.
#pragma once

#include <gsdf/dsp.h>
#include <gsdf/resample.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace gsdf {
namespace detail {

/** One channel's oversampler per channel; `ctl` is the smoothed drive of each sample. */
template <class Os>
class TanhOsProcessor {
public:
  static constexpr int latencySamples() { return Os::latencySamples(); }
  void prepare(int channels) {
    os_.assign((size_t) channels, Os());
    reset();
  }
  void reset() { for (auto& o : os_) o.reset(); }
  void processChannel(float* io, const float* ctl, int n, int ch) {
    Os& o = os_[(size_t) ch];
    for (int i = 0; i < n; ++i) {
      const float d = ctl[i];
      io[i] = o.process(io[i], [d](float x) { return std::tanh(x * d); });
    }
  }

private:
  std::vector<Os> os_;
};

/** Live: 2x, the saturator example's factor (examples/saturator/plugin.cpp, osL/osR), latency 16. */
using TanhLiveProcessor = TanhOsProcessor<Oversampler2x>;
/** Offline: 8x, the SDK's factor for a hard nonlinearity (OversampledDiodeClipper defaults to 8x,
 *  clipper.h), latency 28. */
using TanhOfflineProcessor = TanhOsProcessor<Oversampler8x>;

}  // namespace detail

/** tanh(x * drive), oversampled. Drive is 1..20 x, default 2 (examples/saturator/plugin.cpp,
 *  kParamTable). prepare() allocates; everything else is [audio-thread]. */
class OversampledTanhSaturator {
public:
  /** Sizes the buffers for spec.numChannels and spec.maximumBlockSize. Not for the audio thread. */
  void prepare(const ProcessSpec& spec) {
    nch_ = (int) spec.numChannels;
    maxBlock_ = (int) spec.maximumBlockSize;
    // 12 ms: driveSm.setup(sr, 12.0f) in the saturator example's prepare().
    driveSm_.setup((float) spec.sampleRate, 12.0f);
    drive_.assign((size_t) maxBlock_, 1.0f);
    ptrs_.assign((size_t) nch_, nullptr);
    pair_.prepare(spec);
    primed_ = false;
  }

  void reset() {
    pair_.reset();
    primed_ = false;
  }

  /** Live (false) or offline bounce (true). */
  void setOffline(bool offline) { pair_.setOffline(offline); }

  /** The drive, 1..20 x, read by the next process(). */
  void setDrive(float drive) { driveTarget_ = drive; }

  /** 28 in both qualities: the 8x oversampler's, with the 2x one padded up to it. */
  static constexpr int latencySamples() { return Pair::latencySamples(); }

  void process(AudioBlock<float>& io) {
    const float p = driveTarget_;
    const int nch = std::min((int) io.getNumChannels(), nch_);
    const int total = (int) io.getNumSamples();
    // The first drive after prepare/reset lands at once, as a setting, not a sweep.
    if (!primed_) { driveSm_.snap(p); primed_ = true; }
    for (int off = 0; off < total; off += maxBlock_) {
      const int m = std::min(maxBlock_, total - off);
      for (int i = 0; i < m; ++i) drive_[(size_t) i] = driveSm_.next(p);
      for (int c = 0; c < nch; ++c) ptrs_[(size_t) c] = io.getChannelPointer((size_t) c) + off;
      AudioBlock<float> piece(ptrs_.data(), (size_t) nch, (size_t) m);
      pair_.process(piece, drive_.data());
    }
  }

private:
  using Pair = QualityPair<detail::TanhLiveProcessor, detail::TanhOfflineProcessor>;
  Pair pair_;
  Smooth driveSm_;
  std::vector<float> drive_;
  std::vector<float*> ptrs_;
  float driveTarget_ = 2.0f;  // the example's default drive
  int nch_ = 2, maxBlock_ = 128;
  bool primed_ = false;
};

}  // namespace gsdf
