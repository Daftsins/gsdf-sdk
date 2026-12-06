// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: a chain of blocks built at run time from a .gsdf, and the swap of one running chain for another.
//
// BlockChain runs a ChainFile (<gsdf/chain_file.h>) out of the block list (<gsdf/blocks.h>) and makes the calls a
// plugin.cpp wired from the same blocks makes, in the same order, so the two render bit for bit alike:
//
//   every block   set(its settings), then process(io, {key, offline})
//   a parallel    set(mix), beginWet(io), its wet chain on the block beginWet returned, then process(io, wet)
//   a keyed block the host's key through its own SidechainKeyDelay, delayed by the latency upstream of the block
//                 (the main path before it, plus the wet chain before it when it sits in one)
//
// all in slices of at most spec.maximumBlockSize, as GSDF Test does. Its settings live in atomic slots the editor
// writes (setSetting) and the audio thread reads at each slice.
//
// LiveChain holds the chain that plays and swaps in a new one while playing: the new chain is handed over with
// gsdf::Handover (no allocation, lock or wait on the audio thread), warmed on a copy of the input for its own latency
// so its delay lines hold real signal, then crossed over linearly in 10 ms, the ramp of gsdf::GainT (shaping.h).
// The old chain goes back to the main thread to be freed. Header-only, no platform headers.
#pragma once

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

/** A chain of blocks built from a ChainFile. build(), prepare(), setSetting() and settings() are main thread;
 *  process() and reset() are [audio-thread] and never allocate, lock or touch a file. */
class BlockChain {
public:
  /** A chain running `file`, its blocks made from the types of `list` (blockList()); null with the reason in `why`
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
    c->main_ = makeNodes(file.chain, list);
    return c;
  }

  /** Every block at its file settings (prepare(spec, start), no ramp), the wet chains first so each parallel knows
   *  its wet latency, and one SidechainKeyDelay per keyed block delayed by the latency upstream of it. The slots keep
   *  what setSetting wrote; the next process() moves the blocks there along their own ramps. Allocates. */
  void prepare(const ProcessSpec& spec) {
    spec_ = spec;
    nch_ = std::max(1, (int) spec.numChannels);
    maxBlock_ = std::max(1, (int) spec.maximumBlockSize);
    latency_ = prepareNodes(main_, spec, 0);
    ioPtr_.assign((size_t) nch_, nullptr);
  }

  /** What the chain delays its signal by: the sum along the main path, a parallel counting its wet chain's.
   *  Known once prepared. */
  int latencySamples() const { return latency_; }

  /** Writes setting `row` of the block `blockId` (anywhere in the chain), clamped to the row; the next process()
   *  reads it. False for an id or a row the chain does not have. */
  bool setSetting(const std::string& blockId, int row, float value) {
    Node* n = find(main_, blockId);
    if (!n || row < 0 || row >= n->type->numSettings) return false;
    n->slots[(size_t) row].store(blocks::detail::clampToRow(value, n->type->settings[row]), std::memory_order_relaxed);
    return true;
  }

  /** The chain as a file, each setting as its slot holds it now: what saving the chain writes. */
  ChainFile settings() const {
    ChainFile f;
    f.format = format_;
    f.chain = fileOf(main_);
    return f;
  }

  /** [audio-thread] Runs `io` (at most the prepared channels) through the chain in place, in slices of at most
   *  maximumBlockSize. `hostKey` is the host's sidechain (null: none), `offline` whether this is an offline render. */
  void process(AudioBlock<float>& io, const AudioBlock<float>* hostKey, bool offline) {
    const size_t total = io.getNumSamples();
    const int ioCh = std::min((int) io.getNumChannels(), nch_);
    for (size_t pos = 0; pos < total;) {
      const size_t n = std::min(total - pos, (size_t) maxBlock_);
      for (int c = 0; c < ioCh; ++c) ioPtr_[(size_t) c] = io.getChannelPointer((size_t) c) + pos;
      AudioBlock<float> s(ioPtr_.data(), (size_t) ioCh, n);
      run(main_, s, hostKey, pos, offline);
      pos += n;
    }
  }

  /** [audio-thread] Every block's history and every key delay cleared. */
  void reset() { resetNodes(main_); }

  const ProcessSpec& spec() const { return spec_; }

private:
  struct Node {
    const BlockType* type = nullptr;
    std::string id;
    std::unique_ptr<BlockRuntime> rt;
    std::vector<float> start;                       // the file's settings: where prepare() starts the block
    std::unique_ptr<std::atomic<float>[]> slots;    // what the editor wrote, read at each slice
    std::vector<float> values;                      // the slots copied out for set(): sized here, never resized
    std::unique_ptr<SidechainKeyDelay> key;         // keyed types only
    std::vector<Node> wet;                          // a type that holds a wet chain
  };

  BlockChain() = default;

  static std::vector<Node> makeNodes(const std::vector<ChainBlock>& chain, const std::vector<const BlockType*>& list) {
    std::vector<Node> out;
    out.reserve(chain.size());
    for (const ChainBlock& b : chain) {
      Node n;
      n.type = detail::chainfile::findType(list, b.block);
      n.id = b.id;
      n.rt = n.type->create();
      n.start = b.settings;
      const size_t rows = (size_t) n.type->numSettings;
      n.slots.reset(new std::atomic<float>[rows > 0 ? rows : 1]);
      for (size_t r = 0; r < rows; ++r) n.slots[r].store(b.settings[r], std::memory_order_relaxed);
      n.values.assign(rows > 0 ? rows : 1, 0.0f);
      if (n.type->keyed) n.key.reset(new SidechainKeyDelay());
      n.wet = makeNodes(b.wet, list);
      out.push_back(std::move(n));
    }
    return out;
  }

  // Prepares `nodes` whose input lags the host's by `upstream` samples; returns their latency.
  int prepareNodes(std::vector<Node>& nodes, const ProcessSpec& spec, int upstream) {
    int latency = 0;
    for (Node& n : nodes) {
      int wetLatency = 0;
      if (n.type->holdsWetChain) wetLatency = prepareNodes(n.wet, spec, upstream + latency);
      n.rt->prepare(spec, n.start.data(), wetLatency);
      if (n.key) n.key->prepare(nch_, maxBlock_, upstream + latency);
      latency += n.rt->latencySamples() + wetLatency;
    }
    return latency;
  }

  void run(std::vector<Node>& nodes, AudioBlock<float>& s, const AudioBlock<float>* hostKey, size_t keyOff,
           bool offline) {
    for (Node& n : nodes) {
      const int rows = n.type->numSettings;
      for (int r = 0; r < rows; ++r) n.values[(size_t) r] = n.slots[(size_t) r].load(std::memory_order_relaxed);
      if (n.type->holdsWetChain) {
        n.rt->set(n.values.data());
        AudioBlock<float>* wet = n.rt->beginWet(s);
        run(n.wet, *wet, hostKey, keyOff, offline);
        n.rt->process(s, *wet);
      } else if (n.key) {
        const AudioBlock<float>& k = n.key->process(hostKey, keyOff, s.getNumSamples());
        n.rt->set(n.values.data());
        n.rt->process(s, BlockIo{&k, offline});
      } else {
        n.rt->set(n.values.data());
        n.rt->process(s, BlockIo{nullptr, offline});
      }
    }
  }

  static void resetNodes(std::vector<Node>& nodes) {
    for (Node& n : nodes) {
      n.rt->reset();
      if (n.key) n.key->reset();
      resetNodes(n.wet);
    }
  }

  static Node* find(std::vector<Node>& nodes, const std::string& id) {
    for (Node& n : nodes) {
      if (n.id == id) return &n;
      if (Node* w = find(n.wet, id)) return w;
    }
    return nullptr;
  }

  static std::vector<ChainBlock> fileOf(const std::vector<Node>& nodes) {
    std::vector<ChainBlock> out;
    for (const Node& n : nodes) {
      ChainBlock b;
      b.id = n.id;
      b.block = n.type->id;
      for (int r = 0; r < n.type->numSettings; ++r) b.settings.push_back(n.slots[(size_t) r].load(std::memory_order_relaxed));
      b.wet = fileOf(n.wet);
      out.push_back(std::move(b));
    }
    return out;
  }

  std::vector<Node> main_;
  std::vector<float*> ioPtr_;
  ProcessSpec spec_;
  int format_ = kChainFormat, nch_ = 2, maxBlock_ = 128, latency_ = 0;  // until prepare(): ProcessSpec's defaults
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
