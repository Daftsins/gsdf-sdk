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
// gsdf::Handover (no allocation, lock or wait on the audio thread), warmed on a copy of the input for twice its own
// latency so its delay lines and filters hold real signal, then crossed over linearly in 10 ms, the ramp of
// gsdf::GainT (shaping.h).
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

  /** Writes setting `row` of block `node` (its index in file order), clamped to the row. [audio-thread] safe: atomic
   *  slots, no allocation. False for a node or row the graph does not have. */
  bool setSetting(int node, int row, float value) { return graph_.setSetting(node, row, value); }

  /** Reports each block's output per slice to `o` (null: none); see BlockGraphObserver. Any thread. */
  void setObserver(BlockGraphObserver* o) { graph_.setObserver(o); }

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
  friend class LiveChain;
  BlockChain() = default;

  BlockGraph graph_;
  int format_ = kChainFormat;
  bool ownSettings_ = false;  // LiveChain::Handoff::OwnSettings: set by install() before the chain is published
};

/** The chain that plays, and a new one swapped in while playing with a 10 ms crossover. prepare(), install(),
 *  collect() and latest() are main thread; process(), latencySamples() and reset() are [audio-thread] and never
 *  allocate, lock or wait. */
class LiveChain {
public:
  /** How a chain handed to install() starts once the audio thread takes it while playing. */
  enum class Handoff {
    /** The playing chain's settings are carried into it (same block id and type at the same index) and setSetting
     *  goes on reaching both while they cross over: a new wiring of the same sound, automation not lost at the
     *  swap. */
    CarrySettings,
    /** It keeps the settings it was built with, and while it is warmed and crossed over setSetting reaches it
     *  alone, so the chain going out plays on in the state it had. For a state jump -- a preset or a session loaded
     *  while playing: heard as one 10 ms crossover between two settled sounds. Moved setting by setting instead,
     *  each along its own ramp, the sound passes through states neither end has (a drive still high under an
     *  output trim already raised), louder or harsher than both. */
    OwnSettings,
  };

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
    if (current_) {
      current_->prepare(spec);
      current_->setObserver(observer_.load(std::memory_order_relaxed));
    }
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
   *  it is prepared at the stored spec here and published, the next process() or setSetting() taking it. A chain
   *  published earlier and never taken is freed. `how`: see Handoff. Null is ignored. */
  void install(std::unique_ptr<BlockChain> chain, Handoff how = Handoff::CarrySettings) {
    if (!chain) return;
    chain->ownSettings_ = how == Handoff::OwnSettings;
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
   *  first: run on a copy of the input, unheard, for twice its own latency, then crossed over linearly in 10 ms with
   *  weights that sum to 1 (both chains hear the same input, so their outputs are correlated and keep their level);
   *  the old chain (or the dry input) plays alone until the crossover starts, and is retired at its end. */
  void process(AudioBlock<float>& io, const AudioBlock<float>* hostKey, bool offline) {
    adopt();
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
        if (old) old->setObserver(nullptr);
        current_->setObserver(observer_.load(std::memory_order_relaxed));
        handover_.retire(old);
      }
      pos += n;
    }
  }

  /** [audio-thread] Writes setting `row` of block `node` into the playing chain and the one being faded in (whichever
   *  exist; the one faded in alone when it was installed with Handoff::OwnSettings), clamped to the row; the next
   *  slice reads it. A chain installed and not yet taken is taken first, so a setting written in the same block as
   *  an install reaches the newest chain. False when no chain written to has the node and row. Never allocates. */
  bool setSetting(int node, int row, float value) {
    adopt();
    bool done = false;
    if (current_ && !(incoming_ && incoming_->ownSettings_)) done = current_->setSetting(node, row, value) || done;
    if (incoming_) done = incoming_->setSetting(node, row, value) || done;
    return done;
  }

  /** [audio-thread] As setSetting(node, ...), the block named by `blockId`: resolved in each chain it writes through
   *  that chain's own graph (BlockGraph::find compares ids in place), so a block that moved to another index in a
   *  newer chain is still the one written, in both chains of a crossover. False when no chain written to has the id
   *  and row. Never allocates (pass an id that already exists as a string: a literal builds one). */
  bool setSetting(const std::string& blockId, int row, float value) {
    adopt();
    bool done = false;
    if (current_ && !(incoming_ && incoming_->ownSettings_)) done = current_->setSetting(blockId, row, value) || done;
    if (incoming_) done = incoming_->setSetting(blockId, row, value) || done;
    return done;
  }

  /** [audio-thread] The chain playing now (the one an observer is being told about), or null with none. Only valid
   *  during the call it is read in: a later install may retire it. For an observer that maps a node index to a
   *  block id. */
  const BlockChain* playing() const { return current_; }

  /** Main thread or before prepare(): the observer every chain that plays is reported to, so it always sees the chain
   *  the listener hears last (current_, and each chain as it becomes current_). Null: none. The observer must outlive
   *  the chains' processing. */
  void setObserver(BlockGraphObserver* o) {
    observer_.store(o, std::memory_order_relaxed);
    if (current_) current_->setObserver(o);
  }

  /** [audio-thread] The latency of the chain being faded in or playing; 0 with none. */
  int latencySamples() const { return latency_.load(std::memory_order_relaxed); }

  /** [audio-thread] Every chain this plays cleared of its history. */
  void reset() {
    if (current_) current_->reset();
    if (incoming_) incoming_->reset();
  }

private:
  // [audio-thread] The chain install() published becomes the incoming one, unless a crossover is under way (it
  // waits for that one to end) or the chain retired last has not been collected yet (Handover::take). Carried
  // settings: see Handoff.
  void adopt() {
    if (incoming_) return;
    BlockChain* fresh = handover_.take();
    if (!fresh) return;
    if (current_ && !fresh->ownSettings_) carrySettings(*current_, *fresh);  // automation is not lost at the swap
    incoming_ = fresh;
    progress_ = 0;
    // Warmed for twice its latency: a linear-phase chain (the SDK's oversamplers and delays) answers as far past
    // its latency as before it, so after only its latency the older half of that answer is still missing from its
    // output (a 28-sample oversampler swapped in was 2 % of the tone off for its first samples). After twice it,
    // every sample it puts out is the one it would put out had it always played.
    warm_ = 2 * fresh->latencySamples();
    latency_.store(fresh->latencySamples(), std::memory_order_relaxed);
  }

  void free(BlockChain* c) {
    if (!c) return;
    if (c == latest_) latest_ = nullptr;
    delete c;
    ++freed_;
  }

  // [audio-thread] Into `to`, every setting slot of `from`, for each node index where both have the same block id and
  // type (ids compared in place, no allocation): the playing chain's settings, automation included, become the new
  // chain's start.
  static void carrySettings(const BlockChain& from, BlockChain& to) {
    const BlockGraph& a = from.graph();
    const BlockGraph& b = to.graph();
    const int n = std::min(a.numBlocks(), b.numBlocks());
    for (int i = 0; i < n; ++i) {
      if (&a.type(i) != &b.type(i) || a.id(i) != b.id(i)) continue;
      for (int r = 0; r < a.type(i).numSettings; ++r) to.setSetting(i, r, a.setting(i, r));
    }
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
  std::atomic<BlockGraphObserver*> observer_{nullptr};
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
