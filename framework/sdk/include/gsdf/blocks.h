// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: the block list: every sound-shaping stage a plugin is built from, a DSP class plus its setting rows.
//
// Each block is a struct in gsdf::blocks holding its DSP class and `kSettings`, its rows (gsdf::ParamInfo, the
// same shape as a plugin's parameter table). Every block has the same calls:
//
//   prepare(spec, start)   allocates; starts AT the settings `start` (one value per row), with no ramp
//   set(values)            [audio-thread] the settings the next process() reads, clamped to the rows
//   process(io, blockIo)   [audio-thread] in place; BlockIo carries the aligned key and the offline flag
//   reset()                [audio-thread] history cleared
//   latencySamples()       what the block delays its signal by
//
// A block has named input ports: "in", plus "key" for a keyed block, unless its type names its own (DryWet: "dry",
// "wet"). The first input is the one process() runs on in place; BlockIo carries the key and a second input.
//
// A plugin wires the structs directly; a runtime graph reaches them by id through blockList(), the four SDK types
// and then every type registered from outside the SDK (registerBlocks, from a static initialiser: the
// self-registration pattern of <gsdf/license_slot.h>; nothing in the SDK names a registrant). Blocks are effects
// only: nothing here carries MIDI. Header-only, no platform headers.
#pragma once

#include <gsdf/dsp.h>
#include <gsdf/ducker.h>
#include <gsdf/fader_mix.h>
#include <gsdf/plugin.h>
#include <gsdf/shaping.h>
#include <gsdf/tanh_saturator.h>
#include <gsdf/version.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace gsdf {

/** What a block's process() is told besides its audio: the key, already delayed to line up with the block's
 *  input (null: no key), whether this is an offline render, and the second input of a two-input block (DryWet's wet),
 *  lined up with the first and writable: the block may process it in place (null: none). */
struct BlockIo {
  const AudioBlock<float>* key = nullptr;
  bool offline = false;
  AudioBlock<float>* second = nullptr;
};

namespace blocks {

namespace detail {
inline float clampToRow(float v, const ParamInfo& row) { return std::min(std::max(v, row.minValue), row.maxValue); }
}  // namespace detail

/** Level in dB, ramped 10 ms on a move (gsdf::Gain). Row: the gain/v1 row, -60..12 dB, default 0. */
struct Gain {
  static constexpr const char* kId = "gain";
  static constexpr const char* kLabel = "Gain";
  static constexpr ParamInfo kSettings[] = {{"gain", "Gain", "dB", -60.0f, 12.0f, 0.0f}};
  static constexpr int kNumSettings = 1;
  static constexpr bool kKeyed = false, kHoldsWetChain = false;

  gsdf::Gain dsp;

  void prepare(const ProcessSpec& spec, const float* start) {
    dsp.setGainDecibels(detail::clampToRow(start[0], kSettings[0]));
    dsp.prepare(spec);  // jumps to the gain just set
  }
  void set(const float* v) { dsp.setGainDecibels(detail::clampToRow(v[0], kSettings[0])); }
  void process(AudioBlock<float>& io, const BlockIo&) { dsp.process(io); }
  void reset() { dsp.reset(); }
  int latencySamples() const { return 0; }
};

/** tanh(x * drive), oversampled 2x live and 8x offline at one latency (gsdf::OversampledTanhSaturator). Row: the
 *  shape/v1 row, drive 1..20 x, default 2. The offline flag of BlockIo picks the quality. */
struct TanhSaturator {
  static constexpr const char* kId = "tanh_saturator";
  static constexpr const char* kLabel = "Tanh Saturator";
  static constexpr ParamInfo kSettings[] = {{"drive", "Drive", "x", 1.0f, 20.0f, 2.0f}};
  static constexpr int kNumSettings = 1;
  static constexpr bool kKeyed = false, kHoldsWetChain = false;

  OversampledTanhSaturator dsp;

  void prepare(const ProcessSpec& spec, const float* start) {
    dsp.prepare(spec);
    offline_ = spec.offline;
    dsp.setOffline(offline_);
    dsp.setDrive(detail::clampToRow(start[0], kSettings[0]));  // the first process() lands on it, no sweep
  }
  void set(const float* v) { dsp.setDrive(detail::clampToRow(v[0], kSettings[0])); }
  void process(AudioBlock<float>& io, const BlockIo& b) {
    if (b.offline != offline_) {
      offline_ = b.offline;
      dsp.setOffline(offline_);
    }
    dsp.process(io);
  }
  void reset() { dsp.reset(); }
  int latencySamples() const { return OversampledTanhSaturator::latencySamples(); }

private:
  bool offline_ = false;
};

/** Pushed down by a key (gsdf::SidechainDucker). Rows: the SidechainDucker::Settings doc, amount 0..100 % default
 *  60, attack 0.1..100 ms default 5, release 10..1000 ms default 120. Keyed: BlockIo's key, or a silent one. */
struct Ducker {
  static constexpr const char* kId = "ducker";
  static constexpr const char* kLabel = "Ducker";
  static constexpr ParamInfo kSettings[] = {{"amount", "Amount", "%", 0.0f, 100.0f, 60.0f},
                                            {"attack", "Attack", "ms", 0.1f, 100.0f, 5.0f},
                                            {"release", "Release", "ms", 10.0f, 1000.0f, 120.0f}};
  static constexpr int kNumSettings = 3;
  static constexpr bool kKeyed = true, kHoldsWetChain = false;

  SidechainDucker dsp;

  void prepare(const ProcessSpec& spec, const float* start) { dsp.prepare(spec, settings(start)); }
  void set(const float* v) { dsp.set(settings(v)); }
  void process(AudioBlock<float>& io, const BlockIo& b) {
    if (b.key) dsp.process(io, *b.key);
    else dsp.process(io);
  }
  void reset() { dsp.reset(); }
  int latencySamples() const { return dsp.latencySamples(); }

private:
  static SidechainDucker::Settings settings(const float* v) {
    SidechainDucker::Settings s;
    s.amountPercent = detail::clampToRow(v[0], kSettings[0]);
    s.attackMs = detail::clampToRow(v[1], kSettings[1]);
    s.releaseMs = detail::clampToRow(v[2], kSettings[2]);
    return s;
  }
};

/** RETIRED in 2.5.0, out of blockList(): wire a DryWet in a gsdf::BlockGraph instead (in -> wet blocks -> mix.wet,
 *  in -> mix.dry), which the graph lines up itself. Kept so old
 *  plugin code still builds, and still what it was: the input split into a dry path and a wet chain, met again on
 *  equal-power dB faders with the dry path delayed by the wet chain's latency (gsdf::FaderDryWetMix). Row: GSDF
 *  Test's Mix row, 0..100 %, default 0. With a wet chain: set, beginWet, the wet chain on the block it returns, then
 *  process(io, wet). process(io, blockIo) is the same with an empty wet chain. */
struct GSDF_DEPRECATED("2.5: wire a dry_wet block in a gsdf::BlockGraph") Parallel {
  static constexpr const char* kId = "parallel";
  static constexpr const char* kLabel = "Parallel";
  static constexpr ParamInfo kSettings[] = {{"mix", "Mix", "%", 0.0f, 100.0f, 0.0f}};
  static constexpr int kNumSettings = 1;
  static constexpr bool kKeyed = false, kHoldsWetChain = true;

  FaderDryWetMix dsp;

  /** `wetLatency`: the latency of the wet chain this parallel holds (0 with none). */
  void prepare(const ProcessSpec& spec, const float* start, int wetLatency = 0) {
    dsp.prepare(spec, detail::clampToRow(start[0], kSettings[0]), wetLatency);
    maxBlock_ = std::max(1, (int) spec.maximumBlockSize);
  }
  void set(const float* v) { dsp.setMix(detail::clampToRow(v[0], kSettings[0])); }
  AudioBlock<float>& beginWet(const AudioBlock<float>& in) { return dsp.beginWet(in); }
  void process(AudioBlock<float>& io, AudioBlock<float>& wet) { dsp.process(io, wet); }
  void process(AudioBlock<float>& io, const BlockIo&) {
    const size_t total = io.getNumSamples();
    for (size_t pos = 0; pos < total;) {
      const size_t n = std::min(total - pos, (size_t) maxBlock_);
      AudioBlock<float> piece = io.getSubBlock(pos, n);
      dsp.process(piece, dsp.beginWet(piece));
      pos += n;
    }
  }
  void reset() { dsp.reset(); }
  /** The mix's own: 0. A chain adds its wet chain's latency. */
  int latencySamples() const { return dsp.latencySamples(); }

private:
  int maxBlock_ = 128;  // until prepare(): ProcessSpec's default block
};

/** Two inputs met on equal-power dB faders: Parallel's law (gsdf::FaderDryWetMix) with the wet path wired from
 *  anywhere. Inputs "dry" and "wet"; the row is Parallel's, the same id, range and default, so a parallel becomes a
 *  dry_wet with its setting unchanged. The dry fader runs BEFORE the dry path is delayed (FaderDryWetMix::process),
 *  so the delay that lines the dry input up with the wet one is the block's own: prepare's `dryDelay`, which a graph
 *  hands it (alignsMainInput). process(io, {.., second = &wet}) is FaderDryWetMix::process(io, wet) exactly, in
 *  slices of at most maximumBlockSize; with no second input the wet path is silence. */
struct DryWet {
  static constexpr const char* kId = "dry_wet";
  static constexpr const char* kLabel = "Dry/Wet";
  static constexpr ParamInfo kSettings[] = {{"mix", "Mix", "%", 0.0f, 100.0f, 0.0f}};
  static constexpr int kNumSettings = 1;
  static constexpr bool kKeyed = false, kHoldsWetChain = false;
  static constexpr const char* kInputs[] = {"dry", "wet"};
  static constexpr int kNumInputs = 2;
  static constexpr bool kAlignsMainInput = true;

  FaderDryWetMix dsp;

  /** `dryDelay`: samples the dry input arrives before the wet one, delayed before the dry fader. */
  void prepare(const ProcessSpec& spec, const float* start, int dryDelay = 0) {
    dsp.prepare(spec, detail::clampToRow(start[0], kSettings[0]), dryDelay);
    maxBlock_ = std::max(1, (int) spec.maximumBlockSize);
  }
  void set(const float* v) { dsp.setMix(detail::clampToRow(v[0], kSettings[0])); }
  void process(AudioBlock<float>& io, const BlockIo& b) {
    const size_t total = io.getNumSamples();
    if (b.second && total <= (size_t) maxBlock_) {
      dsp.process(io, *b.second);
      return;
    }
    for (size_t pos = 0; pos < total;) {
      const size_t n = std::min(total - pos, (size_t) maxBlock_);
      AudioBlock<float> piece = io.getSubBlock(pos, n);
      AudioBlock<float>& wet = dsp.beginWet(piece);
      if (b.second) {
        const size_t ch = std::min(wet.getNumChannels(), b.second->getNumChannels());
        for (size_t c = 0; c < wet.getNumChannels(); ++c) {
          float* w = wet.getChannelPointer(c);
          if (c < ch) std::copy(b.second->getChannelPointer(c) + pos, b.second->getChannelPointer(c) + pos + n, w);
          else std::fill(w, w + n, 0.0f);
        }
      } else {
        wet.clear();
      }
      dsp.process(piece, wet);
      pos += n;
    }
  }
  void reset() { dsp.reset(); }
  int latencySamples() const { return dsp.latencySamples(); }

private:
  int maxBlock_ = 128;  // until prepare(): ProcessSpec's default block
};

}  // namespace blocks

class BlockRuntime;

/** One block type of the list: what a chain needs to know and make of it. */
struct BlockType {
  const char* id;               ///< stable, unique in the list: what blockList() and BlockGraph::add name it by
  const char* label;            ///< shown to a person
  const ParamInfo* settings;    ///< the rows, in order
  int numSettings;
  bool keyed;                   ///< reads BlockIo's key
  bool holdsWetChain;           ///< a parallel: beginWet / process(io, wet)
  std::unique_ptr<BlockRuntime> (*create)();  ///< a new instance (main thread: allocates)
  /** The input ports' names, in order (the first is the one process() runs on). Null / 0: {"in"}, plus "key" when
   *  `keyed`. A block reads at most its first input, a second (BlockIo::second) and, keyed, "key". */
  const char* const* inputs = nullptr;
  int numInputs = 0;
  /** The block delays its first input itself, to line it up with the others: a graph prepares it with that delay
   *  (BlockRuntime::prepareAligned) instead of delaying the wire. */
  bool alignsMainInput = false;
};

/** The effective input port names of `t`: its own, or {"in"} plus "key" when keyed. */
inline std::vector<const char*> inputsOf(const BlockType& t) {
  if (t.inputs && t.numInputs > 0) return std::vector<const char*>(t.inputs, t.inputs + t.numInputs);
  std::vector<const char*> v = {"in"};
  if (t.keyed) v.push_back("key");
  return v;
}

/** One block behind a virtual interface, for a chain built at run time. The same calls as the structs. */
class BlockRuntime {
public:
  virtual ~BlockRuntime() = default;
  virtual const BlockType& type() const = 0;
  /** `wetLatency` is the latency of the wet chain for a type that holds one, ignored otherwise. */
  virtual void prepare(const ProcessSpec& spec, const float* start, int wetLatency) = 0;
  virtual void set(const float* values) = 0;
  virtual void process(AudioBlock<float>& io, const BlockIo& b) = 0;
  /** A type that holds a wet chain: the copy of `in` its wet chain runs on. Null for any other type. */
  virtual AudioBlock<float>* beginWet(const AudioBlock<float>& in) { (void) in; return nullptr; }
  /** A type that holds a wet chain: the mix of `io` and its processed `wet`. Nothing for any other type. */
  virtual void process(AudioBlock<float>& io, AudioBlock<float>& wet) { (void) io; (void) wet; }
  virtual void reset() = 0;
  virtual int latencySamples() const = 0;
  /** A type that alignsMainInput: prepared with `mainDelay`, the samples its first input arrives before the latest
   *  of its others, which the block delays itself. Any other type: prepare(spec, start, 0). */
  virtual void prepareAligned(const ProcessSpec& spec, const float* start, int mainDelay) {
    (void) mainDelay;
    prepare(spec, start, 0);
  }
};

namespace detail {

template <class B>
class BlockRuntimeOf final : public BlockRuntime {
public:
  explicit BlockRuntimeOf(const BlockType& t) : type_(t) {}
  const BlockType& type() const override { return type_; }
  void prepare(const ProcessSpec& spec, const float* start, int wetLatency) override {
    if constexpr (B::kHoldsWetChain) b_.prepare(spec, start, wetLatency);
    else { (void) wetLatency; b_.prepare(spec, start); }
  }
  void set(const float* v) override { b_.set(v); }
  void process(AudioBlock<float>& io, const BlockIo& bio) override { b_.process(io, bio); }
  AudioBlock<float>* beginWet(const AudioBlock<float>& in) override {
    if constexpr (B::kHoldsWetChain) return &b_.beginWet(in);
    else { (void) in; return nullptr; }
  }
  void process(AudioBlock<float>& io, AudioBlock<float>& wet) override {
    if constexpr (B::kHoldsWetChain) b_.process(io, wet);
    else { (void) io; (void) wet; }
  }
  void reset() override { b_.reset(); }
  int latencySamples() const override { return b_.latencySamples(); }
  /** The block itself, for what it reports beyond the BlockRuntime members (BlockGraph::blockAs). */
  const B& block() const { return b_; }
  void prepareAligned(const ProcessSpec& spec, const float* start, int mainDelay) override {
    if constexpr (alignsOf<B>()) b_.prepare(spec, start, mainDelay);
    else prepare(spec, start, mainDelay);
  }

  // B::kAlignsMainInput, false for a struct without it.
  template <class T>
  static constexpr auto alignsOf(int) -> decltype(T::kAlignsMainInput, bool()) { return T::kAlignsMainInput; }
  template <class T>
  static constexpr bool alignsOf(long) { return false; }
  template <class T = B>
  static constexpr bool alignsOf() { return alignsOf<T>(0); }

private:
  const BlockType& type_;
  B b_;
};

// B::kInputs and B::kNumInputs, or null / 0 (the default ports) for a struct without them.
template <class B>
constexpr auto inputsOfStruct(int) -> decltype(B::kInputs, (const char* const*) nullptr) { return B::kInputs; }
template <class B>
constexpr const char* const* inputsOfStruct(long) { return nullptr; }
template <class B>
constexpr auto numInputsOfStruct(int) -> decltype(B::kNumInputs, 0) { return B::kNumInputs; }
template <class B>
constexpr int numInputsOfStruct(long) { return 0; }

/** The BlockType of a gsdf::blocks struct (or any struct with the same members; kInputs, kNumInputs and
 *  kAlignsMainInput are optional). */
template <class B>
const BlockType& blockTypeOf() {
  static const BlockType t = {B::kId, B::kLabel, B::kSettings, B::kNumSettings, B::kKeyed, B::kHoldsWetChain,
                              [] { return std::unique_ptr<BlockRuntime>(new BlockRuntimeOf<B>(blockTypeOf<B>())); },
                              inputsOfStruct<B>(0), numInputsOfStruct<B>(0), BlockRuntimeOf<B>::alignsOf()};
  return t;
}

struct BlockRegistry {
  std::mutex lock;  // main thread only: registration at static init, reads when a chain is built
  std::vector<const BlockType*> types;
};
inline BlockRegistry& blockRegistry() {
  static BlockRegistry r;
  return r;
}

}  // namespace detail

/** Adds `n` block types from outside the SDK to blockList(), after the SDK's own. Call it from a static
 *  initialiser in the registrant's own source file; the types must live for the rest of the process. False for
 *  null or n <= 0. Whether the list is good is blockListProblem's to say, not this call's. */
inline bool registerBlocks(const BlockType* types, int n) {
  if (!types || n <= 0) return false;
  detail::BlockRegistry& r = detail::blockRegistry();
  std::lock_guard<std::mutex> g(r.lock);
  for (int i = 0; i < n; ++i) r.types.push_back(&types[i]);
  return true;
}

/** Every block type: gain, tanh_saturator, ducker, dry_wet, then every registered one in registration order (the
 *  retired parallel is not one: a graph wires a dry_wet). Main thread. */
inline std::vector<const BlockType*> blockList() {
  std::vector<const BlockType*> list = {&detail::blockTypeOf<blocks::Gain>(), &detail::blockTypeOf<blocks::TanhSaturator>(),
                                        &detail::blockTypeOf<blocks::Ducker>(), &detail::blockTypeOf<blocks::DryWet>()};
  detail::BlockRegistry& r = detail::blockRegistry();
  std::lock_guard<std::mutex> g(r.lock);
  list.insert(list.end(), r.types.begin(), r.types.end());
  return list;
}

/** Empty when every type of `list` is good; else the first problem, naming the block (and the setting): a null
 *  or nameless type, a block id twice, a setting id twice in one block, a row paramInfoProblem rejects, or an input
 *  port unnamed, with a dot, or twice. */
inline std::string blockListProblem(const std::vector<const BlockType*>& list) {
  for (size_t i = 0; i < list.size(); ++i) {
    const BlockType* t = list[i];
    const std::string at = "block " + std::to_string(i);
    if (!t) return at + ": a null type";
    if (!t->id || !t->id[0]) return at + ": an empty id";
    const std::string name = "block \"" + std::string(t->id) + "\"";
    if (!t->label || !t->label[0]) return name + ": an empty label";
    if (!t->create) return name + ": nothing to create it";
    if (t->numSettings < 0 || (t->numSettings > 0 && !t->settings)) return name + ": settings missing for its count";
    if (t->numInputs < 0 || (t->numInputs > 0 && !t->inputs)) return name + ": inputs missing for their count";
    const std::vector<const char*> ports = inputsOf(*t);
    for (size_t p = 0; p < ports.size(); ++p) {
      // A port is named in a wire as <block>.<port>: never empty, never with a dot of its own.
      if (!ports[p] || !ports[p][0] || std::strchr(ports[p], '.'))
        return name + ": input " + std::to_string(p) + " needs a name without a dot";
      for (size_t q = 0; q < p; ++q)
        if (std::strcmp(ports[q], ports[p]) == 0) return name + ": input \"" + ports[p] + "\" twice";
    }
    for (size_t j = 0; j < i; ++j)
      if (list[j] && list[j]->id && std::strcmp(list[j]->id, t->id) == 0)
        return name + ": its id is used twice (blocks " + std::to_string(j) + " and " + std::to_string(i) + ")";
    for (int s = 0; s < t->numSettings; ++s) {
      const ParamInfo& row = t->settings[s];
      if (const char* why = paramInfoProblem(row))
        return name + " setting " + std::to_string(s) + " \"" + (row.id ? row.id : "") + "\": " + why;
      for (int k = 0; k < s; ++k)
        if (std::strcmp(t->settings[k].id, row.id) == 0)
          return name + ": setting id \"" + std::string(row.id) + "\" twice (settings " + std::to_string(k) + " and " +
                 std::to_string(s) + ")";
    }
  }
  return std::string();
}

}  // namespace gsdf
