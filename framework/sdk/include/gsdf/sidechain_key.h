// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: a sidechain key, delayed to line up with the signal it keys.
//
// A ducker after a stage with latency hears its key early by that latency: this delays the host's key by the
// same amount. The host's key is used when it covers the block, as wide as its own channels (at most the width);
// otherwise silence the full width goes through the delay, so the history stays continuous.
// Header-only, no platform headers.
#pragma once

#include <gsdf/dsp.h>

#include <algorithm>
#include <cstddef>
#include <vector>

namespace gsdf {

/** The host's sidechain key, delayed. prepare() allocates; process() and reset() are [audio-thread]. */
class SidechainKeyDelay {
public:
  /** A stereo key: the widest a key is when the main bus is mono or stereo. */
  static constexpr int kMinKeyChannels = 2;

  /** Width max(mainChannels, 2): a stereo key, a wider main bus widens it. Blocks of at most `maxBlock`
   *  samples, delayed by `delay` samples (the latency upstream of what the key drives). */
  void prepare(int mainChannels, int maxBlock, int delay) {
    width_ = std::max(mainChannels, kMinKeyChannels);
    maxBlock_ = std::max(1, maxBlock);
    delay_ = std::max(0, delay);
    buf_.assign((size_t) width_ * (size_t) maxBlock_, 0.0f);
    ptrs_.assign((size_t) width_, nullptr);
    for (int c = 0; c < width_; ++c) ptrs_[(size_t) c] = buf_.data() + (size_t) c * (size_t) maxBlock_;
    line_.prepare(width_, delay_);
  }

  /** Samples [offset, offset + n) of the host's key (n at most maxBlock), delayed. The host's key when it covers
   *  offset + n, as wide as its own channels (at most the width); otherwise silence the full width. Valid until
   *  the next process(). */
  const AudioBlock<float>& process(const AudioBlock<float>* hostKey, size_t offset, size_t n) {
    n = std::min(n, (size_t) maxBlock_);
    size_t kc = 0;
    if (hostKey && hostKey->getNumSamples() >= offset + n) kc = std::min(hostKey->getNumChannels(), (size_t) width_);
    const size_t kw = kc > 0 ? kc : (size_t) width_;
    for (size_t c = 0; c < kw; ++c) {
      float* d = ptrs_[c];
      if (c < kc) std::copy(hostKey->getChannelPointer(c) + offset, hostKey->getChannelPointer(c) + offset + n, d);
      else std::fill(d, d + n, 0.0f);
    }
    block_ = AudioBlock<float>(ptrs_.data(), kw, n);
    line_.process(block_, delay_);
    return block_;
  }

  /** The delay's history empties. */
  void reset() { line_.reset(); }

  int width() const { return width_; }
  int delaySamples() const { return delay_; }

private:
  IntegerDelayLine line_;
  std::vector<float> buf_;
  std::vector<float*> ptrs_;
  AudioBlock<float> block_;
  int width_ = kMinKeyChannels, maxBlock_ = 128, delay_ = 0;  // until prepare(): ProcessSpec's default block
};

}  // namespace gsdf
