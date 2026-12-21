// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: any graph of blocks (<gsdf/blocks.h>), built in code, run in signal order with every meeting lined up.
//
// A graph has two fixed ends, `in` (the host's main input) with `in.sidechain` (the host's key) beside it, and `out`.
// Blocks are added by type with an id; wires go from a source (`in`, `in.sidechain`, or a block's id: its output) to
// a sink (`<id>.<port>`, a block's input by name, `<id>` alone being its first input, or `out`). A second wire out of
// one output splits it; wires meeting at one input are summed, in wire order: the first COPIED, the rest added (a
// single wire is a copy, never 0 + x, which would turn -0.0f into +0.0f). Loops are refused.
//
// prepare() orders the blocks (Kahn's algorithm, ties in add order), leaves out every block with no path to `out`,
// and lines up every place two signals meet: each wire into a block is delayed to the latest arrival at that block,
// except into the first input of a type that alignsMainInput (DryWet), which is handed that delay to apply itself
// after its dry fader, as gsdf::FaderDryWetMix does. `in.sidechain` reaches each wire through its own
// gsdf::SidechainKeyDelay (the host key when it covers the slice, else silence; width max(channels, 2)).
//
// process() runs in slices of at most spec.maximumBlockSize, and per slice per block in order: its settings read
// from atomic slots, set(), its inputs gathered, process(io, {key, offline, second}), then the observer (setObserver) told its output. A bypassed block outputs its
// first input delayed by its own latency (and its main-input delay), so nothing downstream moves in time.
//
// The wire refusals come from graphWireProblem and graphBlockIdProblem, which any code that wires blocks calls too: one reason,
// one place. Header-only, no platform headers; a plugin may include it.
#pragma once

#include <gsdf/blocks.h>
#include <gsdf/dsp.h>
#include <gsdf/sidechain_key.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace gsdf {

/** One wire: `from` is "in", "in.sidechain" or a block id; `to` is "<id>.<port>" or "out". */
struct GraphWire {
  std::string from, to;
};

/** A block as the refusal functions see it: its id and its type. */
struct GraphBlockRef {
  std::string id;
  const BlockType* type = nullptr;
};

namespace detail {
namespace blockgraph {

// The fixed ends' names, as a wire names them.
inline const char* inName() { return "in"; }
inline const char* sidechainName() { return "in.sidechain"; }
inline const char* outName() { return "out"; }
// The arrow a refusal draws a wire or a loop with.
inline const char* arrow() { return " \xE2\x86\x92 "; }  // U+2192 RIGHTWARDS ARROW in UTF-8

inline int findBlock(const std::vector<GraphBlockRef>& blocks, const std::string& id) {
  for (size_t i = 0; i < blocks.size(); ++i)
    if (blocks[i].id == id) return (int) i;
  return -1;
}

// `to` as "<id>.<port>" (a bare id is its first input) or "out"; empty when it names no block or port.
inline std::string sinkOf(const std::vector<GraphBlockRef>& blocks, const std::string& to, int* block, int* port) {
  *block = -1;
  *port = -1;
  if (to == outName()) return to;
  const size_t dot = to.find('.');
  const std::string id = to.substr(0, dot);
  const int b = findBlock(blocks, id);
  if (b < 0 || !blocks[(size_t) b].type) return std::string();
  const std::vector<const char*> ports = inputsOf(*blocks[(size_t) b].type);
  int p = 0;
  if (dot != std::string::npos) {
    const std::string name = to.substr(dot + 1);
    p = -1;
    for (size_t i = 0; i < ports.size(); ++i)
      if (name == ports[i]) p = (int) i;
    if (p < 0) return std::string();
  }
  *block = b;
  *port = p;
  return id + "." + ports[(size_t) p];
}

}  // namespace blockgraph
}  // namespace detail

/** Empty when `id` can name a new block among `blocks`; else why not: empty, "in" or "out" (the graph's ends), a dot
 *  in it (a dot separates a block from its port in a wire), or used already. */
inline std::string graphBlockIdProblem(const std::vector<GraphBlockRef>& blocks, const std::string& id) {
  namespace bg = detail::blockgraph;
  if (id.empty()) return "a block needs an id";
  if (id == bg::inName() || id == bg::outName())
    return "a block cannot be called \"" + id + "\": that is the graph's " + (id == bg::inName() ? "input" : "output");
  if (id.find('.') != std::string::npos)
    return "block id \"" + id + "\" has a dot: a dot separates a block from its input";
  if (bg::findBlock(blocks, id) >= 0) return "block id \"" + id + "\" is used already";
  return std::string();
}

/** Empty when the wire `from` -> `to` may join `wires` among `blocks`; else why not, and nothing changes: a wire into
 *  `in`, out of `out`, from or to a block that is not there, into an input the block does not have, the same wire
 *  twice, or a loop (naming its blocks in signal order: "a loop: drive → gain → drive"). `sink`, when given, gets
 *  `to` as it is stored: "<id>.<port>" (a bare id is its first input) or "out". */
inline std::string graphWireProblem(const std::vector<GraphBlockRef>& blocks, const std::vector<GraphWire>& wires,
                                    const std::string& from, const std::string& to, std::string* sink = nullptr) {
  namespace bg = detail::blockgraph;
  if (from == bg::outName()) return "a wire cannot come out of out: it is the graph's output";
  if (to == bg::inName() || to.compare(0, 3, "in.") == 0) return "a wire cannot go into " + to + ": it is the graph's input";
  int src = -1;
  if (from != bg::inName() && from != bg::sidechainName()) {
    if (from.find('.') != std::string::npos)
      return "no source \"" + from + "\": a wire comes from in, in.sidechain or a block";
    src = bg::findBlock(blocks, from);
    if (src < 0) return "no block \"" + from + "\"";
  }
  int dst = -1, port = -1;
  const std::string norm = bg::sinkOf(blocks, to, &dst, &port);
  if (norm.empty()) {
    const std::string id = to.substr(0, to.find('.'));
    const int b = bg::findBlock(blocks, id);
    if (b < 0 || !blocks[(size_t) b].type) return "no block \"" + id + "\"";
    std::string list;
    for (const char* p : inputsOf(*blocks[(size_t) b].type)) list += (list.empty() ? "" : ", ") + std::string(p);
    return "block \"" + id + "\" has no input \"" + to.substr(to.find('.') + 1) + "\" (its inputs: " + list + ")";
  }
  for (const GraphWire& w : wires)
    if (w.from == from && w.to == norm) return "the wire " + from + bg::arrow() + norm + " is there already";
  if (src >= 0 && dst >= 0) {
    // A loop: the new wire's sink already reaches its source. Breadth first from the sink, wires in order, so the
    // loop named is the shortest and always the same.
    std::vector<int> parent(blocks.size(), -2);
    std::vector<int> queue = {dst};
    parent[(size_t) dst] = -1;
    for (size_t q = 0; q < queue.size() && parent[(size_t) src] == -2; ++q)
      for (const GraphWire& w : wires) {
        if (w.from != blocks[(size_t) queue[q]].id) continue;
        const int next = bg::findBlock(blocks, w.to.substr(0, w.to.find('.')));
        if (next < 0 || parent[(size_t) next] != -2) continue;
        parent[(size_t) next] = queue[q];
        queue.push_back(next);
      }
    if (parent[(size_t) src] != -2) {
      std::vector<int> path;
      for (int b = src; b >= 0; b = parent[(size_t) b]) path.insert(path.begin(), b);
      std::string text = "a loop: ";
      for (int b : path) text += blocks[(size_t) b].id + bg::arrow();
      return text + blocks[(size_t) dst].id;
    }
  }
  if (sink) *sink = norm;
  return std::string();
}

/** Told, per slice and per block, what each block that reaches `out` output: the meter of a plugin with a window per
 *  stage. blockOutput() is [audio-thread]: `out` (the block's main output, as wide as the slice's channels) is valid
 *  only during the call, and an observer never allocates, locks or waits. `bypassed`: the block was bypassed, `out`
 *  is its input as delayed to keep it in time. Blocks with no path to `out` are not reported. */
struct BlockGraphObserver {
  virtual ~BlockGraphObserver() = default;
  virtual void blockOutput(int node, const AudioBlock<float>& out, bool bypassed) = 0;
};

/** A graph of blocks. add, connect, disconnect and prepare are main thread and need the audio stopped (process()
 *  plays silence after a change until the next prepare()); setSetting and setBypass are safe from any thread
 *  (atomic slots, read at each slice); process() and reset() are [audio-thread] and never allocate, lock or touch a
 *  file. */
class BlockGraph {
public:
  BlockGraph() = default;
  BlockGraph(const BlockGraph&) = delete;
  BlockGraph& operator=(const BlockGraph&) = delete;

  /** Adds a block of `type` called `id`, its settings starting at `start` (one per row; null: the rows' defaults),
   *  bypassed or not. Its index, or -1 with graphBlockIdProblem's reason in `why`. Allocates. */
  int add(const BlockType& type, std::string id, const float* start, bool bypass = false, std::string* why = nullptr) {
    const std::string problem = graphBlockIdProblem(refs_, id);
    if (!problem.empty()) {
      if (why) *why = problem;
      return -1;
    }
    Node n;
    n.type = &type;
    n.id = id;
    n.rt = type.create();
    const size_t rows = (size_t) std::max(0, type.numSettings);
    n.start.assign(rows, 0.0f);
    for (size_t r = 0; r < rows; ++r)
      n.start[r] = blocks::detail::clampToRow(start ? start[r] : type.settings[r].defaultValue, type.settings[r]);
    n.slots.reset(new std::atomic<float>[rows > 0 ? rows : 1]);
    for (size_t r = 0; r < rows; ++r) n.slots[r].store(n.start[r], std::memory_order_relaxed);
    n.values.assign(rows > 0 ? rows : 1, 0.0f);
    n.bypass.reset(new std::atomic<bool>(bypass));
    nodes_.push_back(std::move(n));
    refs_.push_back(GraphBlockRef{id, &type});
    ready_ = false;
    return (int) nodes_.size() - 1;
  }
  template <class B>
  int add(std::string id, const float* start, bool bypass = false, std::string* why = nullptr) {
    return add(detail::blockTypeOf<B>(), std::move(id), start, bypass, why);
  }

  /** Wires `from` to `to`; "" when done, else graphWireProblem's reason and nothing changed. */
  std::string connect(const std::string& from, const std::string& to) {
    std::string sink;
    const std::string problem = graphWireProblem(refs_, wires_, from, to, &sink);
    if (!problem.empty()) return problem;
    wires_.push_back(GraphWire{from, sink});
    ready_ = false;
    return std::string();
  }

  /** Removes the wire `from` -> `to` (`to` as connect takes it). False when there is none. */
  bool disconnect(const std::string& from, const std::string& to) {
    int b = -1, p = -1;
    const std::string sink = detail::blockgraph::sinkOf(refs_, to, &b, &p);
    for (size_t i = 0; i < wires_.size(); ++i)
      if (wires_[i].from == from && wires_[i].to == sink) {
        wires_.erase(wires_.begin() + (std::ptrdiff_t) i);
        ready_ = false;
        return true;
      }
    return false;
  }

  /** The index of block `id`, or -1. */
  int find(const std::string& id) const { return detail::blockgraph::findBlock(refs_, id); }

  /** Writes setting `row` of block `node`, clamped to the row; the next slice reads it. False for a node or row the
   *  graph does not have. Never allocates. */
  bool setSetting(int node, int row, float value) {
    if (node < 0 || node >= (int) nodes_.size()) return false;
    Node& n = nodes_[(size_t) node];
    if (row < 0 || row >= n.type->numSettings) return false;
    n.slots[(size_t) row].store(blocks::detail::clampToRow(value, n.type->settings[row]), std::memory_order_relaxed);
    return true;
  }
  bool setSetting(const std::string& id, int row, float value) { return setSetting(find(id), row, value); }

  /** Bypasses block `node` (or brings it back) from the next slice. False for a node the graph does not have. */
  bool setBypass(int node, bool bypass) {
    if (node < 0 || node >= (int) nodes_.size()) return false;
    nodes_[(size_t) node].bypass->store(bypass, std::memory_order_relaxed);
    return true;
  }
  bool setBypass(const std::string& id, bool bypass) { return setBypass(find(id), bypass); }

  /** Reports every running block's output at each slice of process() to `o` (null: none). Safe from any thread (an
   *  atomic pointer); the observer must outlive the graph's processing. */
  void setObserver(BlockGraphObserver* o) { observer_.store(o, std::memory_order_relaxed); }

  // ---- Read-backs, for an editor or any code that lists the graph: the blocks in add order, the wires in order. ----
  int numBlocks() const { return (int) nodes_.size(); }
  const std::string& id(int node) const { return nodes_[(size_t) node].id; }
  const BlockType& type(int node) const { return *nodes_[(size_t) node].type; }
  float setting(int node, int row) const { return nodes_[(size_t) node].slots[(size_t) row].load(std::memory_order_relaxed); }
  bool bypassed(int node) const { return nodes_[(size_t) node].bypass->load(std::memory_order_relaxed); }
  const std::vector<GraphWire>& wires() const { return wires_; }
  const std::vector<GraphBlockRef>& blocks() const { return refs_; }
  /** Whether block `node` runs: it has a path to `out`. Known once prepared. */
  bool runs(int node) const { return nodes_[(size_t) node].runs; }
  /** The block at `node` as the struct it was added as (add<B>, or blockTypeOf<B>()), for what it reports beyond the
   *  BlockRuntime members (a counter, a flag). Null when `node` is out of range or holds another type. Read-only: a
   *  setting still goes through setSetting. Reads the instance the audio thread runs, so what it returns is only as
   *  safe to read from another thread as the member read is (an atomic, or a value the audio thread does not write). */
  template <class B>
  const B* blockAs(int node) const {
    if (node < 0 || node >= (int) nodes_.size()) return nullptr;
    const Node& n = nodes_[(size_t) node];
    if (n.type != &detail::blockTypeOf<B>()) return nullptr;
    return &static_cast<const detail::BlockRuntimeOf<B>*>(n.rt.get())->block();
  }

  /** Orders the blocks, lines every meeting up, and prepares every block that reaches `out` at its start settings
   *  (no ramp); the slots keep what setSetting wrote. Allocates every buffer process() uses. */
  void prepare(const ProcessSpec& spec) {
    namespace bg = detail::blockgraph;
    spec_ = spec;
    nch_ = std::max(1, (int) spec.numChannels);
    // The key's width: SidechainKeyDelay's, max(channels, a stereo key).
    keyWidth_ = std::max(nch_, SidechainKeyDelay::kMinKeyChannels);
    maxBlock_ = std::max(1, (int) spec.maximumBlockSize);
    const size_t N = nodes_.size();

    // Where each wire comes from and goes to, as indices: -1 in, -2 in.sidechain, else a block; to -1 is out.
    runs_.clear();
    runs_.resize(wires_.size());
    std::vector<int> dstOf(wires_.size(), -1), portOf(wires_.size(), -1);
    for (size_t w = 0; w < wires_.size(); ++w) {
      const GraphWire& gw = wires_[w];
      runs_[w].src = gw.from == bg::inName() ? kFromIn : gw.from == bg::sidechainName() ? kFromKey : find(gw.from);
      bg::sinkOf(refs_, gw.to, &dstOf[w], &portOf[w]);
    }

    // The blocks with a path to out: back from out along the wires.
    for (Node& n : nodes_) n.runs = false;
    std::vector<int> stack;
    for (size_t w = 0; w < wires_.size(); ++w)
      if (dstOf[w] < 0 && runs_[w].src >= 0) stack.push_back(runs_[w].src);
    while (!stack.empty()) {
      const int b = stack.back();
      stack.pop_back();
      if (nodes_[(size_t) b].runs) continue;
      nodes_[(size_t) b].runs = true;
      for (size_t w = 0; w < wires_.size(); ++w)
        if (dstOf[w] == b && runs_[w].src >= 0) stack.push_back(runs_[w].src);
    }

    // Kahn's algorithm, the lowest add index first among the ready: one order for one graph. connect() refuses
    // loops, so every block is placed.
    std::vector<int> waiting(N, 0);
    for (size_t w = 0; w < wires_.size(); ++w)
      if (dstOf[w] >= 0 && runs_[w].src >= 0) ++waiting[(size_t) dstOf[w]];
    std::vector<char> placed(N, 0);
    order_.clear();
    for (size_t k = 0; k < N; ++k) {
      size_t next = N;
      for (size_t i = 0; i < N; ++i)
        if (!placed[i] && waiting[i] == 0) { next = i; break; }
      if (next == N) break;
      placed[next] = 1;
      if (nodes_[next].runs) order_.push_back((int) next);
      for (size_t w = 0; w < wires_.size(); ++w)
        if (runs_[w].src == (int) next && dstOf[w] >= 0) --waiting[(size_t) dstOf[w]];
    }

    // Each block in order: its ports, the arrival of each wire, the delays that line them up, then the block.
    for (int b : order_) {
      Node& n = nodes_[(size_t) b];
      const std::vector<const char*> names = inputsOf(*n.type);
      n.ports.clear();
      n.ports.resize(names.size());
      n.keyPort = n.secondPort = -1;
      for (size_t p = 0; p < names.size(); ++p) {
        const bool isKey = n.type->keyed && std::strcmp(names[p], "key") == 0;
        if (isKey) n.keyPort = (int) p;
        else if (p > 0 && n.secondPort < 0) n.secondPort = (int) p;
        sizePort(n.ports[p], isKey ? keyWidth_ : nch_);
      }
      // T: the latest arrival at the block; main: the latest at its first input.
      int latest = 0, latestMain = 0;
      for (size_t w = 0; w < wires_.size(); ++w) {
        if (dstOf[w] != b) continue;
        n.ports[(size_t) portOf[w]].wires.push_back((int) w);
        const int at = arrivalOf(runs_[w].src);
        latest = std::max(latest, at);
        if (portOf[w] == 0) latestMain = std::max(latestMain, at);
      }
      const bool aligns = n.type->alignsMainInput;
      for (size_t p = 0; p < n.ports.size(); ++p)
        for (int w : n.ports[p].wires)
          prepareWire(runs_[(size_t) w], (p == 0 && aligns ? latestMain : latest) - arrivalOf(runs_[(size_t) w].src));
      // The block delays its own first input by what it lags the latest: handed to it, after its dry fader.
      n.mainDelay = aligns ? latest - latestMain : 0;
      if (aligns) n.rt->prepareAligned(spec, n.start.data(), n.mainDelay);
      else n.rt->prepare(spec, n.start.data(), 0);
      n.latency = std::max(0, n.rt->latencySamples());
      n.arrival = latest + n.latency;
      // Bypassed, the block still delays by its latency and its own main-input delay: nothing downstream moves.
      n.bypassDelay = n.latency + n.mainDelay;
      n.bypassLine.prepare(nch_, n.bypassDelay);
    }

    // out: every wire into it lined up with the latest; that is the graph's latency (0 with none).
    sizePort(out_, nch_);
    latency_ = 0;
    for (size_t w = 0; w < wires_.size(); ++w)
      if (dstOf[w] < 0) {
        out_.wires.push_back((int) w);
        latency_ = std::max(latency_, arrivalOf(runs_[w].src));
      }
    for (int w : out_.wires) prepareWire(runs_[(size_t) w], latency_ - arrivalOf(runs_[(size_t) w].src));

    ioPtr_.assign((size_t) nch_, nullptr);
    ready_ = true;
  }

  /** What the graph delays its signal by: the latest arrival at `out`. Known once prepared. */
  int latencySamples() const { return latency_; }

  const ProcessSpec& spec() const { return spec_; }

  /** [audio-thread] Runs `io` (at most the prepared channels) through the graph in place, in slices of at most
   *  maximumBlockSize. `hostKey` is the host's sidechain (null: none), `offline` whether this is an offline render.
   *  Silence when the graph changed since its last prepare(). */
  void process(AudioBlock<float>& io, const AudioBlock<float>* hostKey, bool offline) {
    if (!ready_) {
      io.clear();
      return;
    }
    const size_t total = io.getNumSamples();
    const int ioCh = std::min((int) io.getNumChannels(), nch_);
    for (size_t pos = 0; pos < total;) {
      const size_t n = std::min(total - pos, (size_t) maxBlock_);
      for (int c = 0; c < ioCh; ++c) ioPtr_[(size_t) c] = io.getChannelPointer((size_t) c) + pos;
      ioCh_ = ioCh;
      BlockGraphObserver* const obs = observer_.load(std::memory_order_relaxed);
      for (int b : order_) {
        Node& nd = nodes_[(size_t) b];
        const bool bypass = nd.bypass->load(std::memory_order_relaxed);
        if (!bypass) {
          const int rows = nd.type->numSettings;
          for (int r = 0; r < rows; ++r) nd.values[(size_t) r] = nd.slots[(size_t) r].load(std::memory_order_relaxed);
          nd.rt->set(nd.values.data());
        }
        for (Port& p : nd.ports) gather(p, n, pos, hostKey);
        Port& mp = nd.ports[0];
        AudioBlock<float> main(mp.ptr.data(), (size_t) mp.count, n);
        if (bypass) {
          nd.bypassLine.process(main, nd.bypassDelay);
          if (obs) obs->blockOutput(b, main, true);
          continue;
        }
        BlockIo bio{nullptr, offline, nullptr};
        AudioBlock<float> key, second;
        if (nd.keyPort >= 0 && !nd.ports[(size_t) nd.keyPort].wires.empty()) {
          Port& kp = nd.ports[(size_t) nd.keyPort];
          key = AudioBlock<float>(kp.ptr.data(), (size_t) kp.count, n);
          bio.key = &key;
        }
        if (nd.secondPort >= 0) {
          Port& sp = nd.ports[(size_t) nd.secondPort];
          second = AudioBlock<float>(sp.ptr.data(), (size_t) sp.count, n);
          bio.second = &second;
        }
        nd.rt->process(main, bio);
        if (obs) obs->blockOutput(b, main, false);
      }
      gather(out_, n, pos, hostKey);
      for (int c = 0; c < ioCh; ++c) {
        float* d = ioPtr_[(size_t) c];
        if (c < out_.count) std::copy(out_.ptr[(size_t) c], out_.ptr[(size_t) c] + n, d);
        else std::fill(d, d + n, 0.0f);
      }
      pos += n;
    }
  }

  /** [audio-thread] Every running block's history, every wire's delay and every bypass delay cleared. */
  void reset() {
    for (int b : order_) {
      nodes_[(size_t) b].rt->reset();
      nodes_[(size_t) b].bypassLine.reset();
    }
    for (Run& r : runs_) {
      r.line.reset();
      if (r.key) r.key->reset();
    }
  }

private:
  static constexpr int kFromIn = -1, kFromKey = -2;

  struct Port {
    int cap = 0, count = 0;       // channels it holds at most; channels this slice
    std::vector<float> buf;       // cap x maximumBlockSize
    std::vector<float*> ptr;
    std::vector<int> wires;       // into it, in wire order
  };
  struct Node {
    const BlockType* type = nullptr;
    std::string id;
    std::unique_ptr<BlockRuntime> rt;
    std::vector<float> start;                     // where prepare() starts the block
    std::unique_ptr<std::atomic<float>[]> slots;  // what setSetting wrote, read at each slice
    std::vector<float> values;                    // the slots copied out for set(): sized at add, never resized
    std::unique_ptr<std::atomic<bool>> bypass;
    // Known once prepared.
    std::vector<Port> ports;
    int keyPort = -1, secondPort = -1, mainDelay = 0, latency = 0, arrival = 0, bypassDelay = 0;
    bool runs = false;
    IntegerDelayLine bypassLine;
  };
  struct Run {                                  // one wire, prepared
    int src = kFromIn, delay = 0;
    IntegerDelayLine line;                      // a block's or in's signal, delayed
    std::vector<float> buf;                     // channels x maximumBlockSize: the delayed copy
    std::vector<float*> ptr;
    std::unique_ptr<SidechainKeyDelay> key;     // in.sidechain: the host key's copy rule and its delay
  };

  int arrivalOf(int src) const { return src >= 0 ? nodes_[(size_t) src].arrival : 0; }

  void sizePort(Port& p, int cap) {
    p.cap = cap;
    p.count = 0;
    p.wires.clear();
    p.buf.assign((size_t) cap * (size_t) maxBlock_, 0.0f);
    p.ptr.assign((size_t) cap, nullptr);
    for (int c = 0; c < cap; ++c) p.ptr[(size_t) c] = p.buf.data() + (size_t) c * (size_t) maxBlock_;
  }

  // A wire delayed by `delay` samples: the key through its own SidechainKeyDelay, anything else copied into the
  // wire's buffer (as wide as the main bus: in's and every block's output) and delayed there.
  void prepareWire(Run& r, int delay) {
    r.delay = std::max(0, delay);
    if (r.src == kFromKey) {
      r.key.reset(new SidechainKeyDelay());
      r.key->prepare(nch_, maxBlock_, r.delay);
      r.ptr.assign((size_t) keyWidth_, nullptr);
      return;
    }
    r.line.prepare(nch_, r.delay);
    r.buf.assign(r.delay > 0 ? (size_t) nch_ * (size_t) maxBlock_ : 0, 0.0f);
    r.ptr.assign((size_t) nch_, nullptr);
    if (r.delay > 0)
      for (int c = 0; c < nch_; ++c) r.ptr[(size_t) c] = r.buf.data() + (size_t) c * (size_t) maxBlock_;
  }

  // [audio-thread] Wire `w`'s samples for this slice: its channel pointers and how many.
  float* const* fetch(int w, size_t n, size_t pos, const AudioBlock<float>* hostKey, int* count) {
    Run& r = runs_[(size_t) w];
    if (r.src == kFromKey) {
      const AudioBlock<float>& k = r.key->process(hostKey, pos, n);
      *count = (int) k.getNumChannels();
      for (int c = 0; c < *count; ++c) r.ptr[(size_t) c] = k.getChannelPointer((size_t) c);
      return r.ptr.data();
    }
    float* const* src;
    if (r.src == kFromIn) {
      src = ioPtr_.data();
      *count = ioCh_;
    } else {
      Port& p = nodes_[(size_t) r.src].ports[0];
      src = p.ptr.data();
      *count = p.count;
    }
    if (r.delay <= 0) return src;
    for (int c = 0; c < *count; ++c) std::copy(src[c], src[c] + n, r.ptr[(size_t) c]);
    AudioBlock<float> d(r.ptr.data(), (size_t) *count, n);
    r.line.process(d, r.delay);
    return r.ptr.data();
  }

  // [audio-thread] The wires into `p`, in order: each channel copied from the first wire that reaches it, added from
  // the rest. None: silence as wide as the slice (process() hands a keyed block no key at all for an unwired key).
  void gather(Port& p, size_t n, size_t pos, const AudioBlock<float>* hostKey) {
    if (p.wires.empty()) {
      p.count = std::min(ioCh_, p.cap);
      for (int c = 0; c < p.count; ++c) std::fill(p.ptr[(size_t) c], p.ptr[(size_t) c] + n, 0.0f);
      return;
    }
    int filled = 0;
    for (int w : p.wires) {
      int count = 0;
      float* const* s = fetch(w, n, pos, hostKey, &count);
      const int k = std::min(count, p.cap);
      for (int c = 0; c < k; ++c) {
        float* d = p.ptr[(size_t) c];
        const float* x = s[c];
        if (c < filled)
          for (size_t i = 0; i < n; ++i) d[i] += x[i];
        else std::copy(x, x + n, d);
      }
      filled = std::max(filled, k);
    }
    p.count = filled;
  }

  std::vector<Node> nodes_;
  std::vector<GraphBlockRef> refs_;
  std::vector<GraphWire> wires_;
  std::vector<Run> runs_;
  std::vector<int> order_;  // the blocks that run, in signal order
  Port out_;
  std::vector<float*> ioPtr_;
  ProcessSpec spec_;
  // Until prepare(): ProcessSpec's own defaults, the key SidechainKeyDelay's stereo minimum.
  int nch_ = 2, keyWidth_ = SidechainKeyDelay::kMinKeyChannels, maxBlock_ = 128, latency_ = 0, ioCh_ = 0;
  std::atomic<BlockGraphObserver*> observer_{nullptr};
  static_assert(std::atomic<BlockGraphObserver*>::is_always_lock_free, "the observer is read on the audio thread");
  bool ready_ = false;
};

}  // namespace gsdf
