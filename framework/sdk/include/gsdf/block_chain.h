// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: a graph of blocks built at run time from a .gsdf, and the swap of one running graph for another.
//
// BlockChain runs a ChainFile (<gsdf/chain_file.h>) out of the block list (<gsdf/blocks.h>) on a gsdf::BlockGraph
// (<gsdf/block_graph.h>): each block added with its settings and bypass, in file order, then each wire connected in
// order (the order wires meeting at one input are summed in). So a plugin.cpp that builds the same graph in code
// renders bit for bit alike, and a format-1 file, read as its graph, sounds as it always did. Its settings live in
// the graph's atomic slots, which the editor writes (setSetting) and the audio thread reads at each slice.
//
// LiveChain holds the chain that plays and swaps in a new one while playing: the new chain is handed over with
// gsdf::Handover (no allocation, lock or wait on the audio thread), warmed on a copy of the input for its own latency
// so its delay lines hold real signal, then crossed over linearly in 10 ms, the ramp of gsdf::GainT (shaping.h).
// The old chain goes back to the main thread to be freed. Header-only, no platform headers.
#pragma once

#include <gsdf/block_graph.h>
#include <gsdf/blocks.h>
#include <gsdf/chain_file.h>
#include <gsdf/handover.h>
#include <gsdf/sidechain_key.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace gsdf {

/** A graph of blocks built from a ChainFile. build(), prepare(), setSetting() and settings() are main thread;
 *  process() and reset() are [audio-thread] and never allocate, lock or touch a file. */
class BlockChain {
public:
  /** A graph running `file`, its blocks made from the types of `list` (blockList()); null with the reason in `why`
   *  for a file chainFileProblem refuses. Allocates the blocks; prepare() before process(). */
  static std::unique_ptr<BlockChain> build(const ChainFile& file, const std::vector<const BlockType*>& list,
                                           std::string* why = nullptr) {
    const std::string problem = chainFileProblem(file, list);
    if (!problem.empty()) {
      if (why) *why = problem;
      return nullptr;
    }
    std::unique_ptr<BlockChain> c(new BlockChain());
    c->format_ = file.format;
    for (const ChainBlock& b : file.blocks) {
      std::string refused;
      if (c->graph_.add(*detail::chainfile::findType(list, b.block), b.id, b.settings.data(), b.bypass, &refused) < 0) {
        if (why) *why = refused;  // chainFileProblem refuses every id add() does: never reached
        return nullptr;
      }
    }
    for (const ChainWire& w : file.wires) {
      const std::string refused = c->graph_.connect(w.from, w.to);
      if (!refused.empty()) {  // as above: chainFileProblem asked graphWireProblem first
        if (why) *why = refused;
        return nullptr;
      }
    }
    return c;
  }

  /** The graph prepared (BlockGraph::prepare): ordered, every meeting lined up, every block at its file settings
   *  with no ramp. The slots keep what setSetting wrote; the next process() moves the blocks there along their own
   *  ramps. Allocates. */
  void prepare(const ProcessSpec& spec) { graph_.prepare(spec); }

  /** What the graph delays its signal by: the latest arrival at `out`. Known once prepared. */
  int latencySamples() const { return graph_.latencySamples(); }

  /** Writes setting `row` of the block `blockId`, clamped to the row; the next process() reads it. False for an id or
   *  a row the graph does not have. */
  bool setSetting(const std::string& blockId, int row, float value) { return graph_.setSetting(blockId, row, value); }

  /** The graph as a file, each setting as its slot holds it now, each wire's `to` as chainText writes it: what
   *  saving the graph writes. */
  ChainFile settings() const {
    ChainFile f = chainFileOf(graph_);
    f.format = format_;
    return f;
  }

  /** [audio-thread] Runs `io` (at most the prepared channels) through the graph in place, in slices of at most
   *  maximumBlockSize. `hostKey` is the host's sidechain (null: none), `offline` whether this is an offline render. */
  void process(AudioBlock<float>& io, const AudioBlock<float>* hostKey, bool offline) {
    graph_.process(io, hostKey, offline);
  }

  /** [audio-thread] Every block's history and every wire's delay cleared. */
  void reset() { graph_.reset(); }

  const ProcessSpec& spec() const { return graph_.spec(); }

  /** The graph it runs, for reading back (ids, wires, which blocks run). */
  const BlockGraph& graph() const { return graph_; }

private:
  BlockChain() = default;

  BlockGraph graph_;
  int format_ = kChainFormat;
};

/** The chain that plays, and a new one swapped in while playing with a 10 ms crossover. prepare(), install(),
 *  collect() and latest() are main thread; process(), latencySamples() and reset() are [audio-thread] and never
 *  allocate, lock or wait. */
class LiveChain {
public:
  LiveChain() = default;
  LiveChain(const LiveChain&) = delete;
  LiveChain& operator=(const LiveChain&) = delete;
  ~LiveChain() {
    // The audio thread has stopped: every chain this holds, wherever it is, is freed here.
    free(handover_.withdraw());
    free(handover_.collect());
    free(incoming_);
    free(current_);
  }

  /** The host never runs process() during prepare(), so a chain installed since the last prepare() is adopted at
   *  once with no crossover, and a crossover under way finishes at once. The playing chain is prepared at `spec`, and
   *  the crossover's buffer sized for it. Allocates. */
  void prepare(const ProcessSpec& spec) {
    spec_ = spec;
    nch_ = std::max(1, (int) spec.numChannels);
    maxBlock_ = std::max(1, (int) spec.maximumBlockSize);
    // 10 ms, gsdf::GainT's ramp (shaping.h), at least one sample.
    fadeLength_ = std::max(1L, std::lround(spec.sampleRate * 0.010));
    free(handover_.collect());
    if (incoming_) {  // a crossover under way: it ends now, the old chain goes
      free(current_);
      current_ = incoming_;
      incoming_ = nullptr;
      handover_.retire(nullptr);  // releases take()'s reservation; nothing to give back
    }
    if (BlockChain* pending = handover_.withdraw()) {
      free(current_);
      current_ = pending;
    }
    if (waiting_) {
      free(current_);
      current_ = waiting_.release();
    }
    if (current_) current_->prepare(spec);
    copy_.assign((size_t) nch_ * (size_t) maxBlock_, 0.0f);
    copyPtr_.assign((size_t) nch_, nullptr);
    for (int c = 0; c < nch_; ++c) copyPtr_[(size_t) c] = copy_.data() + (size_t) c * (size_t) maxBlock_;
    ioPtr_.assign((size_t) nch_, nullptr);
    // The key is at most as wide as SidechainKeyDelay keeps it: max(channels, a stereo key).
    keyPtr_.assign((size_t) std::max(nch_, SidechainKeyDelay::kMinKeyChannels), nullptr);
    progress_ = 0;
    latency_.store(current_ ? current_->latencySamples() : 0, std::memory_order_relaxed);
    prepared_ = true;
  }

  /** Hands `chain` to the audio thread. Before the first prepare() it waits for it (and is prepared then); after,
   *  it is prepared at the stored spec here and published, the next process() taking it. A chain published earlier
   *  and never taken is freed. Null is ignored. */
  void install(std::unique_ptr<BlockChain> chain) {
    if (!chain) return;
    latest_ = chain.get();
    if (!prepared_) {
      free(waiting_.release());
      waiting_ = std::move(chain);
      return;
    }
    chain->prepare(spec_);
    free(handover_.publish(chain.release()));
  }

  /** Frees what the audio thread has finished with. Returns how many chains it freed. */
  int collect() {
    BlockChain* done = handover_.collect();
    free(done);
    return done ? 1 : 0;
  }

  /** The newest chain installed (null with none): where the editor's setSetting goes. It lives until a later
   *  install replaces it and the audio thread lets it go. */
  BlockChain* latest() const { return latest_; }

  /** How many chains this has freed so far (collect, a stale install, prepare). Main thread. */
  int freedCount() const { return freed_; }

  /** [audio-thread] The playing chain, or the input untouched when there is none. A newly installed chain is taken
   *  first: run on a copy of the input, unheard, for its own latency, then crossed over linearly in 10 ms with
   *  weights that sum to 1 (both chains hear the same input, so their outputs are correlated and keep their level);
   *  the old chain (or the dry input) plays alone until the crossover starts, and is retired at its end. */
  void process(AudioBlock<float>& io, const AudioBlock<float>* hostKey, bool offline) {
    if (!incoming_) {
      if (BlockChain* fresh = handover_.take()) {
        incoming_ = fresh;
        progress_ = 0;
        warm_ = fresh->latencySamples();
        latency_.store(warm_, std::memory_order_relaxed);
      }
    }
    if (!incoming_) {
      if (current_) current_->process(io, hostKey, offline);
      return;
    }
    const size_t total = io.getNumSamples();
    const int ioCh = std::min((int) io.getNumChannels(), nch_);
    for (size_t pos = 0; pos < total;) {
      const size_t n = std::min(total - pos, (size_t) maxBlock_);
      for (int c = 0; c < ioCh; ++c) ioPtr_[(size_t) c] = io.getChannelPointer((size_t) c) + pos;
      AudioBlock<float> s(ioPtr_.data(), (size_t) ioCh, n);
      if (!incoming_) {  // the crossover ended in an earlier slice of this block
        if (current_) current_->process(s, keySlice(hostKey, pos, n), offline);
        pos += n;
        continue;
      }
      for (int c = 0; c < ioCh; ++c) std::copy(s.getChannelPointer((size_t) c), s.getChannelPointer((size_t) c) + n,
                                               copyPtr_[(size_t) c]);
      AudioBlock<float> b(copyPtr_.data(), (size_t) ioCh, n);
      const AudioBlock<float>* k = keySlice(hostKey, pos, n);
      if (current_) current_->process(s, k, offline);
      incoming_->process(b, k, offline);
      const long long fadeStart = warm_, fadeEnd = (long long) warm_ + fadeLength_;
      for (int c = 0; c < ioCh; ++c) {
        float* y = s.getChannelPointer((size_t) c);
        const float* bb = b.getChannelPointer((size_t) c);
        for (size_t i = 0; i < n; ++i) {
          const long long at = progress_ + (long long) i;
          if (at < fadeStart) continue;  // warming: the old one alone
          if (at >= fadeEnd) {
            y[i] = bb[i];
            continue;
          }
          // y = (1 - g) a + g b, g = (k + 1) / N for the k-th sample of the crossover: the last one is all b.
          const float g = (float) (at - fadeStart + 1) / (float) fadeLength_;
          y[i] = (1.0f - g) * y[i] + g * bb[i];
        }
      }
      progress_ += (long long) n;
      if (progress_ >= fadeEnd) {
        BlockChain* old = current_;
        current_ = incoming_;
        incoming_ = nullptr;
        handover_.retire(old);
      }
      pos += n;
    }
  }

  /** [audio-thread] The latency of the chain being faded in or playing; 0 with none. */
  int latencySamples() const { return latency_.load(std::memory_order_relaxed); }

  /** [audio-thread] Every chain this plays cleared of its history. */
  void reset() {
    if (current_) current_->reset();
    if (incoming_) incoming_->reset();
  }

private:
  void free(BlockChain* c) {
    if (!c) return;
    if (c == latest_) latest_ = nullptr;
    delete c;
    ++freed_;
  }

  // The host key's samples [pos, pos + n), or null when it does not cover them (SidechainKeyDelay then keys silence,
  // as it does for a key too short).
  const AudioBlock<float>* keySlice(const AudioBlock<float>* hostKey, size_t pos, size_t n) {
    if (!hostKey || hostKey->getNumSamples() < pos + n) return nullptr;
    const size_t kc = std::min(hostKey->getNumChannels(), keyPtr_.size());
    for (size_t c = 0; c < kc; ++c) keyPtr_[c] = const_cast<float*>(hostKey->getChannelPointer(c)) + pos;
    keyBlock_ = AudioBlock<float>(keyPtr_.data(), kc, n);
    return &keyBlock_;
  }

  Handover<BlockChain> handover_;
  std::unique_ptr<BlockChain> waiting_;  // installed before the first prepare()
  BlockChain* latest_ = nullptr;
  BlockChain* current_ = nullptr;   // playing (audio thread's, or the main thread's while not playing)
  BlockChain* incoming_ = nullptr;  // being warmed or faded in
  std::atomic<int> latency_{0};
  static_assert(std::atomic<int>::is_always_lock_free, "latencySamples() is read on the audio thread");
  std::vector<float> copy_;
  std::vector<float*> copyPtr_, ioPtr_, keyPtr_;
  AudioBlock<float> keyBlock_;
  ProcessSpec spec_;
  long long progress_ = 0;
  long fadeLength_ = 480;  // until prepare(): 10 ms at ProcessSpec's default 48 kHz
  int warm_ = 0, nch_ = 2, maxBlock_ = 128, freed_ = 0;  // until prepare(): ProcessSpec's own defaults
  bool prepared_ = false;
};

}  // namespace gsdf
