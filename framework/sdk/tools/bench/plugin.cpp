// SPDX-License-Identifier: Apache-2.0
// GSDF Bench: the one effect plugin that opens, plays, edits and saves a .gsdf graph, written as one plugin.cpp on the
// SDK's own blocks (<gsdf/blocks.h>), file (<gsdf/chain_file.h>) and running graph (<gsdf/block_chain.h>).
//
// With nothing open it passes its input through untouched, bit for bit. Open a .gsdf (format 2, or a format-1 chain
// saved before SDK 2.5.0, read as its graph) and it plays the file's graph: every block from the block list, every
// wire, the meetings lined up, the sidechain key wherever it is wired. A setting moved in the window is written to the
// playing graph's slot and heard from the next audio block; a block added, inserted, removed or bypassed, or a wire
// made or taken away, rebuilds the graph on the main thread and hands it to the audio thread (gsdf::LiveChain),
// warmed for its latency and crossed over in 10 ms, with nothing allocated, locked or opened on the audio thread. A
// file or a wire the Bench cannot play is refused with the reader's own words and the old sound plays on. Save writes
// the graph back over the file (always format 2); Save As writes a version beside it. Where each box sits on the map
// and the map's view are not sound: they go in the companion <name>.extras.json, in its "map" section, every other
// section of it kept as it was written (Save As carries the companion along).
//
// The window is a node map that zooms as one piece with its window (gfx::ZoomFrame), the map itself zoomed and panned
// inside it (gfx::ZoomCanvas).
//
// The graph's settings are not host parameters: the Bench has none, so the host keeps no automation lanes for a
// graph that changes shape. The session carries the graph as text (bench.chain), its file (bench.path), the map
// (bench.map) and the state's format (bench.format).
//
// How it is built: gsdf_add_bench() (sdk/cmake/GsdfSDKHelpers.cmake) makes the CLAP, VST3 and AU from this one file,
// once per build, with no standalone. It is versioned with the SDK whose blocks it holds (GSDF_SDK_VERSION_STRING).
#define GSDF_NUM_PARAMS 0

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <gsdf/bench_extras.h>
#include <gsdf/block_chain.h>
#include <gsdf/blocks.h>
#include <gsdf/chain_file.h>
#include <gsdf/dsp.h>
#include <gsdf/file_dialog.h>
#include <gsdf/json.h>
#include <gsdf/number_text.h>
#include <gsdf/path_io.h>
#include <gsdf/state_bag.h>
#include <gsdf/user_settings.h>
#include <gsdf/version.h>
#include <gsdf/gfx/containers.h>
#include <gsdf/gfx/font_match.h>
#include <gsdf/gfx/path.h>
#include <gsdf/gfx/selection.h>
#include <gsdf/gfx/plugin_editor.h>
#include <gsdf/gfx/popup_overlay.h>
#include <gsdf/gfx/svg.h>
#include <gsdf/gfx/system_font.h>
#include <gsdf/gfx/value_box.h>
#include <gsdf/gfx/zoom.h>

namespace bench {

// The session's own keys, frozen from the first build (a saved session carries them).
constexpr const char* kKeyFormat = "bench.format";
constexpr const char* kKeyChain = "bench.chain";
constexpr const char* kKeyPath = "bench.path";
// The map (positions and view) as the companion's "map" section holds it, as JSON; added in SDK 2.5.0, so an older
// session has none and its graph is laid out.
constexpr const char* kKeyMap = "bench.map";
// The newest "map" section format this Bench writes and reads.
constexpr int kMapFormat = 1;
// The newest session format this Bench writes and reads.
constexpr int64_t kStateFormat = 1;

// What the window asks the open and save dialogs for.
inline std::vector<gsdf::FileFilter> chainFilters() { return {{"GSDF chain", "*.gsdf"}}; }

inline std::string folderOf(const std::string& path) {
  const size_t cut = path.find_last_of("/\\");
  return cut == std::string::npos ? std::string() : path.substr(0, cut);
}

inline std::string fileNameOf(const std::string& path) {
  const size_t cut = path.find_last_of("/\\");
  return cut == std::string::npos ? path : path.substr(cut + 1);
}

/** The companion of a chain file: <name>.extras.json beside <name>.gsdf. */
inline std::string extrasPathOf(const std::string& chainPath) {
  if (chainPath.empty()) return std::string();
  static const std::string kExt = ".gsdf";
  std::string stem = chainPath;
  if (stem.size() > kExt.size() && stem.compare(stem.size() - kExt.size(), kExt.size(), kExt) == 0)
    stem.resize(stem.size() - kExt.size());
  return stem + ".extras.json";
}

/** The whole file at `path` as bytes. False when it cannot be opened (it is not there) or read. */
inline bool readBytes(const std::string& path, std::vector<uint8_t>& out) {
  if (gsdf::pathio::isDirectoryAt(path.c_str())) return false;
  std::FILE* f = gsdf::pathio::open(path.c_str(), "rb");
  if (!f) return false;
  out.clear();
  uint8_t chunk[8192];
  size_t got = 0;
  while ((got = std::fread(chunk, 1, sizeof(chunk), f)) > 0) out.insert(out.end(), chunk, chunk + got);
  const bool ok = !std::ferror(f);
  std::fclose(f);
  return ok;
}

inline const gsdf::BlockType* typeOf(const std::vector<const gsdf::BlockType*>& list, const std::string& id) {
  return gsdf::detail::chainfile::findType(list, id);
}

/** Block `id` of `file`, or null. */
inline const gsdf::ChainBlock* findBlock(const gsdf::ChainFile& file, const std::string& id) {
  for (const gsdf::ChainBlock& b : file.blocks)
    if (b.id == id) return &b;
  return nullptr;
}
inline gsdf::ChainBlock* findBlock(gsdf::ChainFile& file, const std::string& id) {
  for (gsdf::ChainBlock& b : file.blocks)
    if (b.id == id) return &b;
  return nullptr;
}

/** The block a wire's `to` goes into ("<id>" or "<id>.<port>"), empty for "out". */
inline std::string blockOfSink(const std::string& to) {
  return to == "out" ? std::string() : to.substr(0, to.find('.'));
}

/** The blocks of `file` in signal order: each after every block wired into it (Kahn's algorithm, ties in file order,
 *  as gsdf::BlockGraph orders them), blocks that reach nothing included. */
inline std::vector<std::string> signalOrder(const gsdf::ChainFile& file) {
  const size_t n = file.blocks.size();
  auto indexOf = [&](const std::string& id) {
    for (size_t i = 0; i < n; ++i)
      if (file.blocks[i].id == id) return (int) i;
    return -1;
  };
  std::vector<int> waiting(n, 0);
  for (const gsdf::ChainWire& w : file.wires) {
    const int from = indexOf(w.from), to = indexOf(blockOfSink(w.to));
    if (from >= 0 && to >= 0) ++waiting[(size_t) to];
  }
  std::vector<char> placed(n, 0);
  std::vector<std::string> order;
  for (size_t k = 0; k < n; ++k) {
    size_t next = n;
    for (size_t i = 0; i < n; ++i)
      if (!placed[i] && waiting[i] == 0) { next = i; break; }
    if (next == n) break;  // a loop: chainFileProblem refuses every file holding one
    placed[next] = 1;
    order.push_back(file.blocks[next].id);
    for (const gsdf::ChainWire& w : file.wires)
      if (w.from == file.blocks[next].id) {
        const int to = indexOf(blockOfSink(w.to));
        if (to >= 0) --waiting[(size_t) to];
      }
  }
  return order;
}

/** A block's id as a person reads it: lowercase, words apart ("tanh_saturator" -> "tanh saturator"). */
inline std::string spoken(const std::string& id) {
  std::string s = id;
  for (char& c : s) {
    if (c == '_') c = ' ';
    else if (c >= 'A' && c <= 'Z') c = (char) (c - 'A' + 'a');
  }
  return s;
}

// ── The map's metrics: one place the layout (GsdfDsp::layOut) and the window both read ──

namespace ui {

namespace gfx = gsdf::gfx;

// tokens.css sizes (gsdf-style assets/plugin), in logical pixels.
constexpr float kHeadH = 32.0f;   // --row-head: the quiet header
constexpr float kHintH = 22.0f;   // --row-hint: the footer hint line
constexpr float kSecH = 22.0f;    // --row-sec: a section label and its rule
constexpr float kRowCtl = 18.0f;  // --row-ctl: a bar row, a list row
constexpr float kCtlH = 20.0f;    // --ctl-h: buttons, the file box
constexpr float kBarH = 12.0f;    // --bar-h: a bar's outlined box
constexpr float kPortW = 6.0f, kPortH = 4.0f;  // --port: a node's port tab, 6x4
constexpr float kInset = 10.0f;   // --space-3: content inset under a section label
constexpr float kGap = 6.0f;      // --space-2: between a label, its bar and its value
constexpr float kStackGap = 4.0f; // --space-1: between rows of a stack
constexpr float kMark = 15.0f;    // Header.css .hd-mark svg: 15px
constexpr float kTextMd = 11.0f, kTextSm = 10.0f, kTextName = 13.0f;  // --text-md, --text-sm, --text-name
constexpr float kIcon = 10.0f;    // --icon: pixel icons are 10 px
// A press that travels no further than the smallest step of the layout (--space-1) is a click; past it, a drag.
constexpr float kDragStart = kStackGap;

// The columns, from gsdf::gfx::GenericEditor's row metrics (plugin_editor.h): kLabelWidth (108) is a box's and a list
// label's width, kPadding (12) the margin.
constexpr float kLabelW = gfx::GenericEditor::kLabelWidth;
constexpr float kPad = gfx::GenericEditor::kPadding;
constexpr float kBlocksW = kPad + kLabelW + kPad;   // 132: the block list
constexpr float kColStep = kLabelW + 2.0f * kPad;   // 132: the Bench's column, a block's box on the map
constexpr float kBoxW = kColStep;                   // a block's box
constexpr float kEndW = kColStep * 0.5f;            // 66: in and out, half a box: one word and its port names
constexpr float kColGap = 2.0f * kPad;              // between two columns of the laid-out map: two kPad gutters

/** A block box's height: its title row, then per setting a label + number line and a bar under it, kStackGap apart,
 *  and kStackGap under the last; never less than a row per input port. */
constexpr float boxHeight(int settings, int inputs) {
  const float h = kRowCtl + (float) settings * (kStackGap + 2.0f * kRowCtl) + (settings > 0 ? kStackGap : 0.0f);
  return h < (float) inputs * kRowCtl ? (float) inputs * kRowCtl : h;
}
/** Where setting `i`'s label line starts in its box. */
constexpr float settingTop(int i) { return kRowCtl + kStackGap + (float) i * (kStackGap + 2.0f * kRowCtl); }
/** The centre of port `i` down a box's edge: one per kRowCtl row, the first on the title row. */
constexpr float portY(int i) { return kRowCtl * 0.5f + (float) i * kRowCtl; }

// The map's design size: GSDF Test's current.gsdf laid out (GsdfDsp::layOut) shows whole at 100 % inside kPad margins
// (ZoomCanvas::kFitMargin). It is six columns, one node each (the longest path from in: in, drive, mix, gain, duck,
// out): in and out kEndW wide, four kBoxW boxes, kColGap between, kPad before the first and after the last; as high as
// its tallest box, the ducker's (three settings), and kPad above and below.
constexpr float kMapW = kPad + kEndW + 4.0f * (kColGap + kBoxW) + kColGap + kEndW + kPad;  // 804
constexpr float kMapH = kPad + boxHeight(3, 2) + kPad;                                   // 166
// How far the map reaches, in map units: the widest window (kEditorSizeCeiling, 8192) at the canvas's least zoom
// (ZoomCanvas::kMinZoom, 1/4) shows 32768 units; boxes are kept between 0 and this.
constexpr float kMapExtent = 8192.0f * 4.0f;
// The minimap in the map's corner: one box wide and half as high (kBoxW x kEndW), the map's own unit.
constexpr float kMiniW = kBoxW, kMiniH = kEndW;

}  // namespace ui

/** A node's place on the map: the top-left of its box, in map units (100 % zoom). */
struct MapPoint {
  float x = 0.0f, y = 0.0f;
};
/** The map's view: its zoom and the map point at the view's top-left. `saved` is false until a view is set or read. */
struct MapView {
  bool saved = false;
  float zoom = 1.0f, x = 0.0f, y = 0.0f;
};

/** A node's box size on the map: in (two outputs), out (one input), or a block of `type`. */
inline MapPoint nodeSize(const gsdf::ChainFile& file, const std::vector<const gsdf::BlockType*>& list,
                         const std::string& id) {
  if (id == "in") return {ui::kEndW, 2.0f * ui::kRowCtl};
  if (id == "out") return {ui::kEndW, ui::kRowCtl};
  const gsdf::ChainBlock* b = findBlock(file, id);
  const gsdf::BlockType* t = b ? typeOf(list, b->block) : nullptr;
  if (!t) return {ui::kBoxW, ui::kRowCtl};
  return {ui::kBoxW, ui::boxHeight(t->numSettings, (int) gsdf::inputsOf(*t).size())};
}

/** The node a wire's end names: "in", "out" or a block id ("in.sidechain" -> "in", "mix.wet" -> "mix"). */
inline std::string nodeOfEnd(const std::string& end) { return end.substr(0, end.find('.')); }

// ── The companion's text, edited in place ───────────────────────────────────
//
// gsdf::JsonValue keeps an object's members in key order, so writing the companion through it would reorder what a
// person or a private Bench wrote. These find a member's text instead, in a document gsdf::parseCommentedJson has
// already read, so every other byte stays as it was.
namespace jsontext {

// Past spaces and // and /* */ comments, as parseCommentedJson skips them.
inline size_t skip(const std::string& t, size_t i) {
  for (;;) {
    while (i < t.size() && (t[i] == ' ' || t[i] == '\t' || t[i] == '\n' || t[i] == '\r')) ++i;
    if (i + 1 < t.size() && t[i] == '/' && t[i + 1] == '/') {
      while (i < t.size() && t[i] != '\n') ++i;
    } else if (i + 1 < t.size() && t[i] == '/' && t[i + 1] == '*') {
      const size_t e = t.find("*/", i + 2);
      i = e == std::string::npos ? t.size() : e + 2;
    } else {
      return i;
    }
  }
}

inline size_t stringEnd(const std::string& t, size_t i) {
  for (++i; i < t.size(); ++i) {
    if (t[i] == '\\') ++i;
    else if (t[i] == '"') return i + 1;
  }
  return t.size();
}

// One past the end of the value that starts at `i`.
inline size_t valueEnd(const std::string& t, size_t i) {
  if (i >= t.size()) return t.size();
  if (t[i] == '"') return stringEnd(t, i);
  if (t[i] == '{' || t[i] == '[') {
    int depth = 0;
    while (i < t.size()) {
      const char c = t[i];
      if (c == '"') {
        i = stringEnd(t, i);
        continue;
      }
      if (c == '/' && i + 1 < t.size() && (t[i + 1] == '/' || t[i + 1] == '*')) {
        i = skip(t, i);
        continue;
      }
      if (c == '{' || c == '[') ++depth;
      else if (c == '}' || c == ']') {
        if (--depth == 0) return i + 1;
      }
      ++i;
    }
    return t.size();
  }
  while (i < t.size() && std::strchr(",}] \t\r\n/", t[i]) == nullptr) ++i;
  return i;
}

struct Member {
  std::string key;
  size_t keyBegin = 0, keyEnd = 0, valueBegin = 0, valueEnd = 0;
};

// The members of the object whose '{' is at `open`, in the order they are written.
inline std::vector<Member> members(const std::string& t, size_t open) {
  std::vector<Member> out;
  if (open >= t.size() || t[open] != '{') return out;
  size_t i = skip(t, open + 1);
  while (i < t.size() && t[i] == '"') {
    Member m;
    m.keyBegin = i;
    m.keyEnd = stringEnd(t, i);
    m.key = gsdf::JsonValue::parse(t.substr(m.keyBegin, m.keyEnd - m.keyBegin)).asString();
    i = skip(t, m.keyEnd);
    if (i >= t.size() || t[i] != ':') break;
    m.valueBegin = skip(t, i + 1);
    m.valueEnd = valueEnd(t, m.valueBegin);
    out.push_back(m);
    i = skip(t, m.valueEnd);
    if (i < t.size() && t[i] == ',') i = skip(t, i + 1);
  }
  return out;
}

inline const Member* find(const std::vector<Member>& ms, const std::string& key) {
  for (const Member& m : ms)
    if (m.key == key) return &m;
  return nullptr;
}

// `value` indented to sit at depth 1 (two spaces) after its first line.
inline std::string indented(const std::string& value) {
  std::string s;
  for (char c : value) {
    s += c;
    if (c == '\n') s += "  ";
  }
  return s;
}

// The top-level member `key` set to `value` (text): replaced where it is, or added after the last member.
inline std::string withMember(const std::string& t, const std::string& key, const std::string& value) {
  const size_t open = skip(t, 0);
  const std::vector<Member> ms = members(t, open);
  const std::string text = indented(value);
  if (const Member* m = find(ms, key)) return t.substr(0, m->valueBegin) + text + t.substr(m->valueEnd);
  const std::string member = gsdf::JsonValue(key).toString() + ": " + text;
  if (ms.empty()) return t.substr(0, open + 1) + "\n  " + member + "\n" + t.substr(skip(t, open + 1));
  const size_t at = ms.back().valueEnd;
  return t.substr(0, at) + ",\n  " + member + t.substr(at);
}

// Each key of the object at notes.blocks that the format-1 reader renamed, moved to its new id (a new id that already
// has a note keeps it, and the old one stays).
inline std::string withRenamedNotes(const std::string& t, const std::map<std::string, std::string>& renamed) {
  if (renamed.empty()) return t;
  const std::vector<Member> top = members(t, skip(t, 0));
  const Member* notes = find(top, "notes");
  if (!notes) return t;
  const Member* blocks = nullptr;
  const std::vector<Member> inNotes = members(t, notes->valueBegin);
  blocks = find(inNotes, "blocks");
  if (!blocks) return t;
  const std::vector<Member> keys = members(t, blocks->valueBegin);
  std::string out = t;
  for (auto it = keys.rbegin(); it != keys.rend(); ++it) {  // from the end, so earlier offsets hold
    const auto to = renamed.find(it->key);
    if (to == renamed.end() || find(keys, to->second)) continue;
    out.replace(it->keyBegin, it->keyEnd - it->keyBegin, gsdf::JsonValue(to->second).toString());
  }
  return out;
}

}  // namespace jsontext

}  // namespace bench

struct GsdfDsp {
  GsdfDsp() : list_(gsdf::blockList()) {}

  // ── Audio ────────────────────────────────────────────────────────────────

  void prepare(const gsdf::ProcessSpec& spec) { live_.prepare(spec); }
  void reset() { live_.reset(); }
  /** The latency of the chain playing (or being faded in); 0 with none. The wrappers announce a change. */
  int latencySamples() const { return live_.latencySamples(); }

  // The host's form (what every format calls when both exist).
  void process(gsdf::ProcessContext& ctx, const float*) {
    lastOffline_ = ctx.offline;
    run(ctx.main, &ctx.sidechain, ctx.offline);
  }
  // The two-block form: its presence makes every format grow the Sidechain input, which a keyed block reads. It
  // runs the same path with the offline flag the context form last saw.
  void process(gsdf::AudioBlock<float>& io, gsdf::AudioBlock<float>& key, const float*) {
    run(io, &key, lastOffline_);
  }

  // +60 dBFS, GSDF Test's limit and its source (tests/plugins/test/plugin.cpp: 48 dB above the hottest legitimate
  // output, engine.h kBlowUpLinear). The SDK's guard silences a finite blow-up beyond this in every format.
  float outputLimit() const { return 1000.0f; }

  /** [audio-thread] True once after each edit: the wrappers have the host's session marked changed. */
  bool consumeStateDirty() { return dirty_.exchange(false, std::memory_order_acq_rel); }

  // ── The session ──────────────────────────────────────────────────────────

  void saveState(gsdf::StateBag& bag) const {
    bag.setInt(bench::kKeyFormat, bench::kStateFormat);
    bag.setString(bench::kKeyChain, open_ ? gsdf::chainText(model_, list_) : std::string());
    bag.setString(bench::kKeyPath, path_);
    bag.setString(bench::kKeyMap, open_ ? mapText() : std::string());
  }

  /** The session's graph, rebuilt and installed (before activate it is adopted with no crossover); a format-1 text
   *  from an older session is read as its graph. A session with no graph returns the Bench to nothing open (the input
   *  untouched); one it cannot read is refused and what plays stays. */
  void loadState(const gsdf::StateBag& bag) {
    const int64_t format = bag.getInt(bench::kKeyFormat, 0);
    if (format > bench::kStateFormat) {
      refuse("the session was saved by a newer Bench (session format " + std::to_string(format) + ", this one reads " +
             std::to_string(bench::kStateFormat) + ")");
      return;
    }
    const std::string text = bag.getString(bench::kKeyChain);
    if (text.empty()) {
      if (open_) live_.install(gsdf::BlockChain::build(passThrough(), list_));
      model_ = gsdf::ChainFile();
      open_ = false;
      path_ = bag.getString(bench::kKeyPath);
      refusal_.clear();
      renamed_.clear();
      positions_.clear();
      view_ = bench::MapView();
      ++serial_;
      ++openings_;
      collect();
      return;
    }
    const gsdf::ChainRead r = gsdf::readChain(text, list_);
    if (!r.ok) {
      refuse("the session's chain: " + r.error);
      return;
    }
    std::string why;
    std::unique_ptr<gsdf::BlockChain> chain = gsdf::BlockChain::build(r.file, list_, &why);
    if (!chain) {
      refuse("the session's chain: " + why);
      return;
    }
    model_ = r.file;
    renamed_ = r.renamed;
    path_ = bag.getString(bench::kKeyPath);
    open_ = true;
    refusal_.clear();
    // The session's map; an older session has none, and its graph is laid out.
    const gsdf::CommentedJson map = gsdf::parseCommentedJson(bag.getString(bench::kKeyMap));
    if (!map.ok || !readMap(map.root)) {
      view_ = bench::MapView();
      layOut();
    }
    live_.install(std::move(chain));
    ++serial_;
    ++openings_;
    collect();
  }

  // ── Main thread: what the window and the tests call ──────────────────────

  /** The file hook (clap_wrapper.h sendFile): purpose "chain" opens `path`; an empty path (cancelled) does nothing. */
  void loadFile(const char* purpose, const char* path) {
    if (!purpose || !path || !path[0] || std::strcmp(purpose, "chain") != 0) return;
    openFile(path);
  }

  /** Opens the .gsdf at `path` (format 2, or format 1 read as its graph) and plays it. Empty when it plays;
   *  otherwise the reader's words, kept for the window, and the model, the graph and the sound are what they were. */
  std::string openFile(const std::string& path) {
    if (path.empty()) return std::string();
    const gsdf::ChainRead r = gsdf::readChainFile(path, list_);
    if (!r.ok) return refuse(bench::fileNameOf(path) + ", " + r.error);
    std::string why;
    std::unique_ptr<gsdf::BlockChain> chain = gsdf::BlockChain::build(r.file, list_, &why);
    if (!chain) return refuse(bench::fileNameOf(path) + ", " + why);
    model_ = r.file;
    renamed_ = r.renamed;
    path_ = path;
    open_ = true;
    refusal_.clear();
    readCompanionMap();
    live_.install(std::move(chain));
    ++serial_;
    ++openings_;
    dirty_.store(true, std::memory_order_release);
    collect();
    return std::string();
  }

  /** Adds a block of `type` at its row defaults, wired to nothing (heard once it is wired). Its id is the type's,
   *  else the type's with _2, _3... the first unused. Its box goes at `at` on the map (null: where the layout puts
   *  it). Returns the id, or empty when the type is not in the list. */
  std::string addBlock(const std::string& type, const bench::MapPoint* at = nullptr) {
    const gsdf::BlockType* t = bench::typeOf(list_, type);
    if (!t) return std::string();
    gsdf::ChainFile next = model_;
    const std::string id = newBlock(next, *t, next.blocks.size());
    if (!commit(next)) return std::string();
    placeNew(id, at);
    return id;
  }

  /** Adds a block of `type` right after block `afterId`: `afterId` -> the new block -> whatever `afterId` fed (each
   *  wire that left `afterId` now leaves the new block, in its place in the wire order). The new block is listed
   *  after `afterId` in the file; its box goes at `place` on the map (null: right of `afterId`'s). Returns its id, or
   *  empty when the type or `afterId` is not there. */
  std::string insertAfter(const std::string& type, const std::string& afterId, const bench::MapPoint* place = nullptr) {
    const gsdf::BlockType* t = bench::typeOf(list_, type);
    if (!t || !bench::findBlock(model_, afterId)) return std::string();
    gsdf::ChainFile next = model_;
    size_t at = 0;
    while (next.blocks[at].id != afterId) ++at;
    const std::string id = newBlock(next, *t, at + 1);
    size_t first = next.wires.size();
    for (size_t i = 0; i < next.wires.size(); ++i)
      if (next.wires[i].from == afterId) {
        next.wires[i].from = id;
        first = std::min(first, i);
      }
    // The new wire takes the place of the first one it replaces: the new block's own input has only this one.
    const std::vector<const char*> ports = gsdf::inputsOf(*t);
    const std::string to = std::strcmp(ports[0], "in") == 0 ? id : id + "." + ports[0];
    next.wires.insert(next.wires.begin() + (long) first, gsdf::ChainWire{afterId, to});
    if (!commit(next)) return std::string();
    placeNew(id, place);
    return id;
  }

  /** A block's main input as a wire's `to` names it: "<id>" for a port named "in", else "<id>.<first port>". */
  std::string mainInput(const std::string& id) const {
    const gsdf::ChainBlock* b = bench::findBlock(model_, id);
    const gsdf::BlockType* t = b ? bench::typeOf(list_, b->block) : nullptr;
    if (!t) return std::string();
    const std::vector<const char*> ports = gsdf::inputsOf(*t);
    return std::strcmp(ports[0], "in") == 0 ? id : id + "." + ports[0];
  }

  /** A new block of `type` put into the signal between `from` and `to`, in one crossover: the wire `from` -> `to`
   *  (when there is one) becomes `from` -> the new block's main input and the new block -> `to`. Its box goes at
   *  `place`. Returns its id, or empty when it cannot (the model and the sound unchanged). */
  std::string insertBetween(const std::string& type, const std::string& from, const std::string& to,
                            const bench::MapPoint* place = nullptr) {
    const gsdf::BlockType* t = bench::typeOf(list_, type);
    if (!t) return std::string();
    gsdf::ChainFile next = model_;
    const std::string id = newBlock(next, *t, next.blocks.size());
    const std::vector<const char*> ports = gsdf::inputsOf(*t);
    const std::string in = std::strcmp(ports[0], "in") == 0 ? id : id + "." + ports[0];
    if (!splice(next, id, in, from, to)) return std::string();
    if (!commit(next)) return std::string();
    placeNew(id, place);
    return id;
  }

  /** Block `id` (already on the map) put into the signal between `from` and `to`, as insertBetween does. False when
   *  it cannot (the model and the sound unchanged). */
  bool spliceBetween(const std::string& id, const std::string& from, const std::string& to) {
    const std::string in = mainInput(id);
    if (in.empty()) return false;
    gsdf::ChainFile next = model_;
    if (!splice(next, id, in, from, to)) return false;
    return commit(next);
  }

  /** The wire `from` -> `oldTo` moved to end at `newTo` (empty: taken away), in one crossover. Empty when it plays;
   *  otherwise why not (the model and the sound unchanged). */
  std::string moveWireEnd(const std::string& from, const std::string& oldTo, const std::string& newTo) {
    gsdf::ChainFile next = model_;
    const long at = wireIndex(next, from, oldTo);
    if (at < 0) return refuse("there is no wire " + from + " \xE2\x86\x92 " + oldTo);
    next.wires.erase(next.wires.begin() + at);
    if (!newTo.empty()) {
      const std::string why = wireProblemIn(next, from, newTo);
      if (!why.empty()) return refuse(why);
      next.wires.insert(next.wires.begin() + at, gsdf::ChainWire{from, newTo});
    }
    return commit(next) ? std::string() : refusal_;
  }

  /** Why `from` -> `to` could not join the graph if the wire `from` -> `oldTo` were moved there (empty: it could). */
  std::string moveProblem(const std::string& from, const std::string& oldTo, const std::string& to) const {
    gsdf::ChainFile next = model_;
    const long at = wireIndex(next, from, oldTo);
    if (at >= 0) next.wires.erase(next.wires.begin() + at);
    return wireProblemIn(next, from, to);
  }

  /** Why the wire `from` -> `to` cannot join the graph (graphWireProblem's words), or empty when it can. Nothing
   *  changes: the window asks while a wire is dragged. */
  std::string wireProblem(const std::string& from, const std::string& to) const {
    return wireProblemIn(model_, from, to);
  }

  /** Wires `from` to `to`, after every wire there is. Empty when it plays; otherwise wireProblem's words, kept for
   *  the window, and the model and the sound are what they were. */
  std::string connect(const std::string& from, const std::string& to) {
    const std::string why = wireProblem(from, to);
    if (!why.empty()) return refuse(why);
    gsdf::ChainFile next = model_;
    next.wires.push_back(gsdf::ChainWire{from, to});
    return commit(next) ? std::string() : refusal_;
  }

  /** Takes the wire `from` -> `to` away (`to` as connect takes it: "<id>" is the block's first input). False when
   *  there is none. */
  bool disconnect(const std::string& from, const std::string& to) {
    const std::vector<gsdf::GraphBlockRef> refs = gsdf::detail::chainfile::refsOf(model_.blocks, list_);
    int b = -1, p = -1;
    const std::string sink = gsdf::detail::blockgraph::sinkOf(refs, to, &b, &p);
    if (sink.empty()) return false;
    gsdf::ChainFile next = model_;
    for (size_t i = 0; i < next.wires.size(); ++i) {
      int wb = -1, wp = -1;
      if (next.wires[i].from == from && gsdf::detail::blockgraph::sinkOf(refs, next.wires[i].to, &wb, &wp) == sink) {
        next.wires.erase(next.wires.begin() + (long) i);
        return commit(next);
      }
    }
    return false;
  }

  /** Bypasses block `id` (or brings it back): it then passes its first input on, delayed by its own latency, so
   *  nothing downstream moves in time. Crossed over like any edit. False when there is no such block or it is
   *  already that way. */
  bool setBypass(const std::string& id, bool on) {
    gsdf::ChainFile next = model_;
    gsdf::ChainBlock* b = bench::findBlock(next, id);
    if (!b || b->bypass == on) return false;
    b->bypass = on;
    return commit(next);
  }

  /** Removes block `id` and every wire into or out of it. */
  bool removeBlock(const std::string& id) {
    gsdf::ChainFile next = model_;
    size_t at = 0;
    while (at < next.blocks.size() && next.blocks[at].id != id) ++at;
    if (at == next.blocks.size()) return false;
    next.blocks.erase(next.blocks.begin() + (long) at);
    std::vector<gsdf::ChainWire> kept;
    for (const gsdf::ChainWire& w : next.wires)
      if (w.from != id && bench::blockOfSink(w.to) != id) kept.push_back(w);
    next.wires = kept;
    if (!commit(next)) return false;
    positions_.erase(id);
    return true;
  }

  /** Setting `row` of block `id`, clamped to its row: into the model and the newest graph's slot, no rebuild, so it is
   *  heard from the next audio block. */
  bool setSetting(const std::string& id, int row, float value) {
    gsdf::ChainBlock* b = bench::findBlock(model_, id);
    const gsdf::BlockType* t = b ? bench::typeOf(list_, b->block) : nullptr;
    if (!t || row < 0 || row >= t->numSettings || !(value == value)) return false;
    const float v = gsdf::blocks::detail::clampToRow(value, t->settings[row]);
    b->settings[(size_t) row] = v;
    if (gsdf::BlockChain* playing = live_.latest()) playing->setSetting(id, row, v);
    dirty_.store(true, std::memory_order_release);
    return true;
  }

  /** Writes the graph over the open file, as format 2, and the map into its companion <name>.extras.json (made when
   *  there is none; its other sections kept as they were written). A companion that does not read as a JSON object is
   *  left untouched and `why` says the map was not saved: false, though the graph was. */
  bool save(std::string* why = nullptr) {
    if (path_.empty()) {
      if (why) *why = "no file to save into yet: use save as";
      return false;
    }
    if (!gsdf::writeChainFile(path_, model_, list_, why)) return false;
    const std::string extras = bench::extrasPathOf(path_);
    const std::string problem = writeCompanion(extras, extras);
    if (problem.empty()) return true;
    if (why) *why = "the chain was saved, but " + problem;
    return false;
  }

  /** Writes the graph to `path` (format 2) and makes it the open file. Its companion <name>.extras.json is the open
   *  file's companion carried over (else the one already beside `path`, else a new one) with the map written into it,
   *  every other section as it was, through a temporary and a rename; one that does not read as a JSON object is
   *  carried byte for byte and `why` says the map was not saved. A folder that is not there is refused and nothing is
   *  written. */
  bool saveAs(const std::string& path, std::string* why = nullptr) {
    if (path.empty()) {
      if (why) *why = "no file named";
      return false;
    }
    const std::string folder = bench::folderOf(path);
    if (!folder.empty() && !gsdf::pathio::isDirectoryAt(folder.c_str())) {
      if (why) *why = "the folder " + folder + " is not there";
      return false;
    }
    if (!gsdf::writeChainFile(path, model_, list_, why)) return false;
    const std::string oldExtras = bench::extrasPathOf(path_), newExtras = bench::extrasPathOf(path);
    std::vector<uint8_t> probe;
    const bool carry = !oldExtras.empty() && oldExtras != newExtras && bench::readBytes(oldExtras, probe);
    path_ = path;
    ++serial_;
    dirty_.store(true, std::memory_order_release);
    const std::string problem = writeCompanion(newExtras, carry ? oldExtras : newExtras);
    if (problem.empty()) return true;
    if (why) *why = "the chain was saved, but " + problem;
    return false;
  }

  // ── The map: where each node's box sits, and the view ────────────────────

  /** The nodes on the map: in, every block in file order, out. */
  std::vector<std::string> mapNodes() const {
    std::vector<std::string> v = {"in"};
    for (const gsdf::ChainBlock& b : model_.blocks) v.push_back(b.id);
    v.push_back("out");
    return v;
  }
  /** Node `id`'s box top-left in map units ((0, 0) when there is no such node). */
  bench::MapPoint nodePosition(const std::string& id) const {
    const auto it = positions_.find(id);
    return it == positions_.end() ? bench::MapPoint() : it->second;
  }
  /** Moves node `id`'s box to (`x`, `y`), held inside the map (0 .. kMapExtent). False for no such node or a point
   *  that is not finite. */
  bool setNodePosition(const std::string& id, float x, float y) {
    if (!hasNode(id) || !std::isfinite(x) || !std::isfinite(y)) return false;
    positions_[id] = held(id, bench::MapPoint{x, y});
    dirty_.store(true, std::memory_order_release);
    return true;
  }
  const bench::MapView& mapView() const { return view_; }
  /** The view the window shows: its zoom and the map point at its top-left. Ignored unless finite and the zoom
   *  positive. Kept with the session and the companion; not an edit, so the host is not told. */
  void setMapView(float zoom, float x, float y) {
    if (!(zoom > 0.0f) || !std::isfinite(zoom) || !std::isfinite(x) || !std::isfinite(y)) return;
    view_.saved = true;
    view_.zoom = zoom;
    view_.x = x;
    view_.y = y;
  }

  /** Every node placed afresh, left to right along the signal: a node's column is the longest path to it, in blocks,
   *  from in (in column 0, out the last); within a column, rows in signal order. A column is as wide as its widest box
   *  and kColGap from the next; a row as high as the column's tallest box, kPad from the next. */
  void layOut() { positions_ = laidOut(); }

  /** The map as the companion's "map" section and the session's bench.map hold it (format 1). */
  std::string mapText() const {
    auto num = [](float v) { return gsdf::detail::chainfile::number(v); };
    std::string s = "{\n  \"format\": " + std::to_string(bench::kMapFormat) + ",\n  \"nodes\": {";
    bool first = true;
    for (const std::string& id : mapNodes()) {
      const bench::MapPoint p = nodePosition(id);
      s += std::string(first ? "" : ",") + "\n    " + gsdf::JsonValue(id).toString() + ": {\"x\": " + num(p.x) +
           ", \"y\": " + num(p.y) + "}";
      first = false;
    }
    s += "\n  }";
    if (view_.saved)
      s += ",\n  \"view\": {\"zoom\": " + num(view_.zoom) + ", \"x\": " + num(view_.x) + ", \"y\": " +
           num(view_.y) + "}";
    return s + "\n}";
  }

  /** Frees every chain the audio thread has let go of. Returns how many. */
  int collect() {
    int freed = 0;
    while (live_.collect() > 0) ++freed;
    return freed;
  }

  bool isOpen() const { return open_; }
  const gsdf::ChainFile& model() const { return model_; }
  /** The blocks in signal order (bench::signalOrder): what the window lists. */
  std::vector<std::string> blocksInSignalOrder() const { return bench::signalOrder(model_); }
  /** The block ids the last format-1 file or session opened had changed (old -> new; empty for format 2). */
  const std::map<std::string, std::string>& renamed() const { return renamed_; }
  const std::string& path() const { return path_; }
  /** The last file or session refused, in the reader's words; empty after one that played. */
  const std::string& refusal() const { return refusal_; }
  /** Moves on every change of what is open or of the chain's shape (not on a setting): the window redraws from it. */
  unsigned serial() const { return serial_; }
  /** Moves each time a file or a session is opened (its map and view come with it): the window shows its view. */
  unsigned openings() const { return openings_; }
  const std::vector<const gsdf::BlockType*>& blockTypes() const { return list_; }
  gsdf::LiveChain& live() { return live_; }

  /** [main-thread] The Bench's window (defined below). */
  std::unique_ptr<gsdf::gfx::AudioProcessorEditor> createEditor(const gsdf::gfx::EditorHost& host);

private:
  void run(gsdf::AudioBlock<float>& io, const gsdf::AudioBlock<float>* key, bool offline) {
    live_.process(io, key, offline);
    // Anything NaN, Inf or beyond outputLimit() clears every block's history, GSDF Test's rule: everything is
    // downstream of the input, so nothing stale can circulate. The SDK's guard then silences the block itself.
    const size_t ch = io.getNumChannels(), n = io.getNumSamples();
    for (size_t c = 0; c < ch; ++c) {
      const float* d = io.getChannelPointer(c);
      for (size_t i = 0; i < n; ++i)
        if (!(std::fabs(d[i]) <= outputLimit())) {
          live_.reset();
          return;
        }
    }
  }

  // The edited copy becomes the model once its graph is built; the graph is installed and crosses over.
  bool commit(const gsdf::ChainFile& next) {
    std::string why;
    std::unique_ptr<gsdf::BlockChain> chain = gsdf::BlockChain::build(next, list_, &why);
    if (!chain) {
      refuse(why);
      return false;
    }
    model_ = next;
    open_ = true;
    refusal_.clear();
    live_.install(std::move(chain));
    ++serial_;
    dirty_.store(true, std::memory_order_release);
    collect();
    return true;
  }

  // A new block of type `t` at its row defaults, listed at `index` of `file`, its id the type's or the first unused
  // <type>_2, _3... Returns the id.
  std::string wireProblemIn(const gsdf::ChainFile& file, const std::string& from, const std::string& to) const {
    const std::vector<gsdf::GraphBlockRef> refs = gsdf::detail::chainfile::refsOf(file.blocks, list_);
    std::vector<gsdf::GraphWire> stored;
    for (const gsdf::ChainWire& w : file.wires) {
      int b = -1, p = -1;
      stored.push_back(gsdf::GraphWire{w.from, gsdf::detail::blockgraph::sinkOf(refs, w.to, &b, &p)});
    }
    return gsdf::graphWireProblem(refs, stored, from, to);
  }

  // The index of the wire `from` -> `to` in `file` (`to` as connect takes it), or -1.
  long wireIndex(const gsdf::ChainFile& file, const std::string& from, const std::string& to) const {
    const std::vector<gsdf::GraphBlockRef> refs = gsdf::detail::chainfile::refsOf(file.blocks, list_);
    int b = -1, p = -1;
    const std::string sink = gsdf::detail::blockgraph::sinkOf(refs, to, &b, &p);
    if (sink.empty()) return -1;
    for (size_t i = 0; i < file.wires.size(); ++i) {
      int wb = -1, wp = -1;
      if (file.wires[i].from == from && gsdf::detail::blockgraph::sinkOf(refs, file.wires[i].to, &wb, &wp) == sink)
        return (long) i;
    }
    return -1;
  }

  // `from` -> `to` in `file` replaced by `from` -> `in` (block `id`'s main input) and `id` -> `to`; when there is no
  // such wire the two are added. False when either would be refused (a loop, a repeat), naming why.
  bool splice(gsdf::ChainFile& file, const std::string& id, const std::string& in, const std::string& from,
              const std::string& to) {
    long at = wireIndex(file, from, to);
    if (at >= 0) file.wires.erase(file.wires.begin() + at);
    for (const auto& w : {std::make_pair(from, in), std::make_pair(id, to)}) {
      const std::string why = wireProblemIn(file, w.first, w.second);
      if (!why.empty()) {
        refuse(why);
        return false;
      }
      file.wires.insert(file.wires.begin() + (at >= 0 ? at++ : (long) file.wires.size()),
                        gsdf::ChainWire{w.first, w.second});
    }
    return true;
  }

  static std::string newBlock(gsdf::ChainFile& file, const gsdf::BlockType& t, size_t index) {
    std::string id = t.id;
    for (int k = 2; bench::findBlock(file, id); ++k) id = std::string(t.id) + "_" + std::to_string(k);
    gsdf::ChainBlock b;
    b.id = id;
    b.block = t.id;
    for (int r = 0; r < t.numSettings; ++r) b.settings.push_back(t.settings[r].defaultValue);
    file.blocks.insert(file.blocks.begin() + (long) std::min(index, file.blocks.size()), std::move(b));
    return id;
  }

  bool hasNode(const std::string& id) const { return id == "in" || id == "out" || bench::findBlock(model_, id); }

  // `p` held so node `id`'s box stays inside the map.
  bench::MapPoint held(const std::string& id, bench::MapPoint p) const {
    const bench::MapPoint size = bench::nodeSize(model_, list_, id);
    p.x = std::max(0.0f, std::min(p.x, bench::ui::kMapExtent - size.x));
    p.y = std::max(0.0f, std::min(p.y, bench::ui::kMapExtent - size.y));
    return p;
  }

  std::map<std::string, bench::MapPoint> laidOut() const {
    namespace ui = bench::ui;
    // Columns: in 0; a block one past the furthest node wired into it (signal order sees every source first); out
    // one past the furthest block.
    std::map<std::string, int> column = {{"in", 0}};
    int last = 0;
    const std::vector<std::string> order = bench::signalOrder(model_);
    std::vector<std::string> placed = {"in"};
    for (const std::string& id : order) {
      int c = 1;
      for (const gsdf::ChainWire& w : model_.wires) {
        if (bench::blockOfSink(w.to) != id) continue;
        const auto from = column.find(bench::nodeOfEnd(w.from));
        if (from != column.end()) c = std::max(c, from->second + 1);
      }
      column[id] = c;
      last = std::max(last, c);
      placed.push_back(id);
    }
    // A block left out of the signal order (only a loop does that, which no graph the Bench holds has) goes in 1.
    for (const gsdf::ChainBlock& b : model_.blocks)
      if (!column.count(b.id)) {
        column[b.id] = 1;
        last = std::max(last, 1);
        placed.push_back(b.id);
      }
    column["out"] = last + 1;
    placed.push_back("out");
    const int columns = last + 2;
    std::vector<float> width((size_t) columns, 0.0f), tallest((size_t) columns, 0.0f);
    for (const std::string& id : placed) {
      const bench::MapPoint size = bench::nodeSize(model_, list_, id);
      const size_t c = (size_t) column[id];
      width[c] = std::max(width[c], size.x);
      tallest[c] = std::max(tallest[c], size.y);
    }
    std::vector<float> x((size_t) columns, ui::kPad);
    for (size_t c = 1; c < (size_t) columns; ++c) x[c] = x[c - 1] + width[c - 1] + ui::kColGap;
    std::vector<int> rows((size_t) columns, 0);
    std::map<std::string, bench::MapPoint> out;
    for (const std::string& id : placed) {
      const size_t c = (size_t) column[id];
      out[id] = bench::MapPoint{x[c], ui::kPad + (float) rows[c]++ * (tallest[c] + ui::kPad)};
    }
    return out;
  }

  // Every node without a place gets one: right of the first node wired into it that has one, else the layout's.
  // Places of nodes that are gone are dropped.
  void placeMissing() {
    for (auto it = positions_.begin(); it != positions_.end();)
      it = hasNode(it->first) ? std::next(it) : positions_.erase(it);
    std::map<std::string, bench::MapPoint> layout;
    for (const std::string& id : mapNodes()) {
      if (positions_.count(id)) continue;
      bool done = false;
      for (const gsdf::ChainWire& w : model_.wires) {
        if (bench::nodeOfEnd(w.to) != id) continue;
        const std::string src = bench::nodeOfEnd(w.from);
        const auto from = positions_.find(src);
        if (from == positions_.end()) continue;
        const bench::MapPoint size = bench::nodeSize(model_, list_, src);
        positions_[id] = held(id, bench::MapPoint{from->second.x + size.x + bench::ui::kColGap, from->second.y});
        done = true;
        break;
      }
      if (done) continue;
      if (layout.empty()) layout = laidOut();
      positions_[id] = layout[id];
    }
  }

  // A new block's place: where the caller put it, else as a node without one.
  void placeNew(const std::string& id, const bench::MapPoint* at) {
    if (at && std::isfinite(at->x) && std::isfinite(at->y)) positions_[id] = held(id, *at);
    placeMissing();
  }

  // A map section (format 1): its positions for the nodes the graph has, its view; nodes it lacks placed. False when it
  // is not one this Bench reads (and nothing changes).
  bool readMap(const gsdf::JsonValue& map) {
    if (!map.isObject() || map["format"].asInt(0) != bench::kMapFormat) return false;
    positions_.clear();
    view_ = bench::MapView();
    for (const auto& m : map["nodes"].members()) {
      const gsdf::JsonValue& p = m.second;
      if (!hasNode(m.first) || !p["x"].isNumber() || !p["y"].isNumber()) continue;
      const float x = p["x"].asFloat(), y = p["y"].asFloat();
      if (std::isfinite(x) && std::isfinite(y)) positions_[m.first] = held(m.first, bench::MapPoint{x, y});
    }
    const gsdf::JsonValue& v = map["view"];
    if (v.isObject()) setMapView(v["zoom"].asFloat(), v["x"].asFloat(), v["y"].asFloat());
    placeMissing();
    return true;
  }

  // The open file's companion's map, else the graph laid out.
  void readCompanionMap() {
    std::vector<uint8_t> bytes;
    view_ = bench::MapView();
    if (bench::readBytes(bench::extrasPathOf(path_), bytes)) {
      const gsdf::CommentedJson doc = gsdf::parseCommentedJson(std::string(bytes.begin(), bytes.end()));
      if (doc.ok && doc.root.isObject() && readMap(doc.root["map"])) return;
    }
    layOut();
  }

  // The companion at `to`, from the text at `from` (the same file, or the companion of the version saved as): its
  // "map" section this map, the notes of blocks the format-1 reader renamed under their new ids, every other byte as
  // it was; a new one holding the map alone when `from` is not there. Empty when written; otherwise why the map was not
  // saved. A `from` that does not read as a JSON object is left untouched (and carried byte for byte to `to`).
  std::string writeCompanion(const std::string& to, const std::string& from) {
    std::vector<uint8_t> bytes;
    std::string text;
    if (bench::readBytes(from, bytes)) {
      text.assign(bytes.begin(), bytes.end());
      const gsdf::CommentedJson doc = gsdf::parseCommentedJson(text);
      if (!doc.ok || !doc.root.isObject()) {
        if (from != to) gsdf::detail::writeFileAtomically(to, bytes);
        return "the map was not saved: " + bench::fileNameOf(from) + " is not a JSON object" +
               (doc.ok ? std::string() : " (" + doc.error + ")");
      }
      text = bench::jsontext::withMember(bench::jsontext::withRenamedNotes(text, renamed_), "map", mapText());
    } else {
      text = "{\n  \"map\": " + bench::jsontext::indented(mapText()) + "\n}\n";
    }
    if (!gsdf::detail::writeFileAtomically(to, std::vector<uint8_t>(text.begin(), text.end())))
      return "the map could not be written to " + bench::fileNameOf(to);
    renamed_.clear();  // their notes are under the new ids now
    return std::string();
  }

  // Nothing open: the input straight to the output, bit for bit (one wire is a copy).
  static gsdf::ChainFile passThrough() {
    gsdf::ChainFile f;
    f.wires.push_back(gsdf::ChainWire{"in", "out"});
    return f;
  }

  std::string refuse(const std::string& why) {
    refusal_ = why;
    ++serial_;
    return refusal_;
  }

  const std::vector<const gsdf::BlockType*> list_;
  gsdf::LiveChain live_;
  gsdf::ChainFile model_;  // main thread: what the window shows and saving writes
  std::map<std::string, std::string> renamed_;
  std::map<std::string, bench::MapPoint> positions_;  // main thread: the map, by node id
  bench::MapView view_;
  std::string path_, refusal_;
  unsigned serial_ = 0, openings_ = 0;
  bool open_ = false;
  bool lastOffline_ = false;
  std::atomic<bool> dirty_{false};
  static_assert(std::atomic<bool>::is_always_lock_free, "consumeStateDirty() runs on the audio thread");
};

// ── The window ───────────────────────────────────────────────────────────────
//
// The GSDF style (.claude/skills/gsdf-style): a patch sheet on black, 1px bone lines, lowercase words, numbers in a
// mono face, the quiet frame (mark, name, file, menu on top; one hint line at the bottom), bars and number boxes,
// the product colour only on what is live (hovered, dragged, selected). Drawn with the SDK's native widgets.

namespace bench {
namespace ui {

namespace gfx = gsdf::gfx;

// tokens.css (gsdf-style assets/plugin): the ground, the bone ladder, and this product's one colour, which passes
// check-colour.mjs (contrast 9.5:1 on black, not a grey, not near bone or a reserved colour).
inline gfx::Colour ground() { return gfx::Colour::fromRGB(0x000000); }   // --color-bg
inline gfx::Colour bone() { return gfx::Colour::fromRGB(0xE8E4DA); }     // --ink-text
inline gfx::Colour dim() { return gfx::Colour::fromRGB(0x8B8983); }      // --ink-dim
inline gfx::Colour rule() { return gfx::Colour::fromRGB(0x5D5B57); }     // --ink-rule (disabled only)
inline gfx::Colour line() { return gfx::Colour::fromRGB(0x383734); }     // --ink-line (section rules)
inline gfx::Colour live() { return gfx::Colour::fromRGB(0x5AB8E8); }     // --color-product, GSDF Bench's

// The window's design size. The metrics before GsdfDsp (bench::ui, above) are tokens.css's and GenericEditor's; the
// whole design is drawn at the window's size by a gfx::ZoomFrame, so these are laid out once.
constexpr float kValueW = kBoxW * 0.5f - kGap;  // 60: a setting's number box, half its box less the gap to its label
constexpr float kRefusalH = kRowCtl;            // one line under the header
constexpr float kBodyTop = kHeadH + kRefusalH;  // the section labels
constexpr float kMapTop = kBodyTop + kSecH;     // the list and the map
// The window takes any shape (gfx::ZoomFrame::Fill): zoomed by its tighter axis, the extra room on the other going to
// the map. Its design size is the size it opens at, nearer square than the map's natural width (kMapW):
// - wide: the block list, the 1px bone line after it, a map showing in, two boxes and out side by side at 100 %
//   (kStartMapW), the outer frame's 1px right line;
// - high: the gsdf-style reference panel's height (plugin.md §5, "The reference is 420x520").
constexpr float kStartMapW = kPad + kEndW + 2.0f * (kColGap + kBoxW) + kColGap + kEndW + kPad;  // 492
constexpr float kDesignW = kBlocksW + 1.0f + kStartMapW + 1.0f;                                // 626
constexpr float kDesignH = 520.0f;
// The smallest text the Bench draws is kTextSm (numbers, port names); nothing is drawn at the style's xs.
constexpr float kSmallestText = kTextSm;
// gsdf-style plugin.md §4, the type scale: "xs 9" is its smallest step, so no text is ever drawn under 9 px.
constexpr float kLegibleText = 9.0f;

// The maker's mark (gsdf-style Header.tsx: the mill), drawn in currentColor.
constexpr const char* kMarkSvg =
    "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"40 30 160 180\" fill=\"currentColor\"><path "
    "fill-rule=\"evenodd\" d=\"M50.45 200V89.18C50.45 79.53 56.85 71.09 66.03 68.41C75.3 65.72 85.22 69.52 90.32 "
    "77.68C92.92 81.3 97.56 82.87 101.82 81.48C106.18 80.18 109.06 76.2 109.06 71.65V55.24C109.06 48.93 112.95 43.18 "
    "118.89 40.96C124.82 38.73 131.59 40.49 135.77 45.22L184.92 101.88C187.88 105.41 189.55 109.77 189.55 "
    "114.31V176.82L143.18 200H50.45ZM125.75 118.85H102.57V130.45H125.75V118.85ZM90.97 142.04H67.79V153.63H90.97V142."
    "04ZM90.97 118.85H67.79V130.45H90.97V118.85ZM125.75 142.04H102.57V153.63H125.75V142.04Z\"/></svg>";

// Pixel icons (gsdf-style icons/pixel-icons.ts), 10 x 10, '#' = ink.
constexpr const char* kCaretDown[10] = {"..........", "..........", "..........", ".########.", "..######..",
                                        "...####...", "....##....", "..........", "..........", ".........."};
constexpr const char* kMenuIcon[10] = {"..........", "..........", "##########", "..........", "..........",
                                       "##########", "..........", "..........", "##########", ".........."};

inline void fillBox(gfx::Graphics& g, const gfx::Rect& r, gfx::Colour c) {
  g.setColour(c);
  g.fillRect(r);
}
// A 1px outline inside `r`, drawn as four filled strips so it lands on whole pixels.
inline void outline(gfx::Graphics& g, const gfx::Rect& r, gfx::Colour c) {
  g.setColour(c);
  g.fillRect(gfx::Rect(r.x, r.y, r.w, 1.0f));
  g.fillRect(gfx::Rect(r.x, r.bottom() - 1.0f, r.w, 1.0f));
  g.fillRect(gfx::Rect(r.x, r.y, 1.0f, r.h));
  g.fillRect(gfx::Rect(r.right() - 1.0f, r.y, 1.0f, r.h));
}
inline void icon(gfx::Graphics& g, const char* const* rows, float x, float y, gfx::Colour c) {
  g.setColour(c);
  for (int r = 0; r < 10; ++r)
    for (int k = 0; k < 10; ++k)
      if (rows[r][k] == '#') g.fillRect(gfx::Rect(x + (float) k, y + (float) r, 1.0f, 1.0f));
}

/** What the footer says for the thing under the pointer: `name · value  sentence`. */
struct Hint {
  std::string title, value, text;
};

/** The GSDF style for the SDK widgets this window uses: square 1px bone boxes on black, the product colour on what
 *  is hovered, dragged or selected, no gradients, radii or rings. */
class Look : public gfx::LookAndFeel {
public:
  gfx::Colour background() const override { return ground(); }
  gfx::Colour panel() const override { return ground(); }
  gfx::Colour outline() const override { return bone(); }
  gfx::Colour text() const override { return bone(); }
  gfx::Colour dimText() const override { return dim(); }
  gfx::Colour accent() const override { return live(); }

  // Hover and selection are a colour change of the control's own lines (the style's rule 3): no ring.
  void drawFocusRing(gfx::Graphics&, const gfx::Rect&) const override {}

  void drawLinearBar(gfx::Graphics& g, const gfx::Rect& area, float normalised, bool vertical,
                     const gfx::WidgetState& st) override {
    (void) vertical;
    const gfx::Colour ink = !st.enabled ? rule() : (st.hovered || st.pressed) ? live() : bone();
    const gfx::Rect box(area.x, std::floor(area.centre().y - kBarH * 0.5f), area.w, kBarH);
    fillBox(g, box, ground());
    const float v = clamp01(normalised);
    if (v > 0.0f) fillBox(g, gfx::Rect(box.x, box.y, std::max(1.0f, box.w * v), box.h), ink);
    ui::outline(g, box, ink);
  }

  void drawButton(gfx::Graphics& g, const gfx::Rect& area, const std::string& label, const gfx::Font& font,
                  const gfx::WidgetState& st) override {
    const bool held = st.enabled && st.pressed;
    const gfx::Colour ink = !st.enabled ? rule() : held ? bone() : st.hovered ? live() : bone();
    fillBox(g, area, held ? bone() : ground());
    ui::outline(g, area, ink);
    g.setColour(held ? ground() : ink);
    font.drawIn(g, label, area, gfx::Justify::Centred);
  }

  void drawLabel(gfx::Graphics& g, const gfx::Rect& area, const std::string& label, const gfx::Font& font,
                 gfx::Justify justify, const gfx::WidgetState& st) override {
    if (label.empty()) return;
    g.setColour(!st.enabled ? rule() : st.hovered ? live() : bone());
    font.drawIn(g, label, area, justify);
  }

  // gsdf-style List: words with a 7px square tag; the selected row's words and tag turn the product colour.
  void drawListRow(gfx::Graphics& g, const gfx::Rect& row, const std::string& label, const gfx::Font& font,
                   bool selected) override {
    const gfx::Colour ink = selected ? live() : bone();
    const float tag = 7.0f;  // List.css .li-tag: 7px
    const gfx::Rect t(row.x + kPad, std::floor(row.centre().y - tag * 0.5f), tag, tag);
    if (selected) fillBox(g, t, ink);
    else ui::outline(g, t, ink);
    g.setColour(ink);
    font.drawIn(g, label, gfx::Rect(t.right() + kGap, row.y, row.w - t.right() - kGap, row.h), gfx::Justify::Left);
  }

  void drawScrollBar(gfx::Graphics& g, const gfx::Rect& track, const gfx::Rect& thumb, bool vertical,
                     bool active) override {
    (void) track;
    const gfx::Rect t = vertical ? gfx::Rect(thumb.right() - 2.0f, thumb.y, 1.0f, thumb.h)
                                 : gfx::Rect(thumb.x, thumb.bottom() - 2.0f, thumb.w, 1.0f);
    fillBox(g, t, active ? live() : bone());
  }

  void drawPopupBackground(gfx::Graphics& g, const gfx::Rect& area) override {
    fillBox(g, area, ground());
    ui::outline(g, area, bone());
  }
  void drawPopupItem(gfx::Graphics& g, const gfx::Rect& row, const gfx::PopupItem& item, const gfx::Font& font,
                     bool highlighted) override {
    const gfx::Colour ink = item.isHeader || !item.enabled ? dim() : highlighted ? live() : bone();
    g.setColour(ink);
    font.drawIn(g, item.text, row.reduced(kPopupPadX, 0.0f), gfx::Justify::Left);
  }
  void drawPopupSeparator(gfx::Graphics& g, const gfx::Rect& row) override {
    fillBox(g, gfx::Rect(kPopupPadX, std::floor(row.centre().y), row.w - 2.0f * kPopupPadX, 1.0f), line());
  }

  void drawTextEditorBackground(gfx::Graphics& g, const gfx::Rect& area, bool focused, bool enabled) override {
    fillBox(g, area, ground());
    ui::outline(g, area, !enabled ? rule() : focused ? live() : bone());
  }
  void drawTextEditorSelection(gfx::Graphics& g, const gfx::Rect& area) override { fillBox(g, area, line()); }
  void drawTextEditorCaret(gfx::Graphics& g, const gfx::Rect& area) override { fillBox(g, area, bone()); }

  void drawTooltip(gfx::Graphics& g, const gfx::Rect& area, const std::string& message,
                   const gfx::Font& font) override {
    fillBox(g, area, ground());
    ui::outline(g, area, bone());
    g.setColour(bone());
    font.drawIn(g, message, area, gfx::Justify::Centred);
  }
};

/** The fonts. The style's Mluvka and Azeret Mono ship as .woff2, which the SDK's font reader does not read
 *  (truetype.h: TrueType and OpenType), so the words are the system's interface face and the numbers its mono face. */
struct Fonts {
  gfx::Font word, name, num, small;
  Fonts() {
    std::shared_ptr<gfx::Typeface> face = gfx::systemTypeface();
    word = gfx::Font(face, kTextMd);
    small = gfx::Font(face, kTextSm);  // secondary words (port names) at the numbers' size
    const gfx::FontMatch bold = gfx::FontMatcher::shared().match("system-ui, sans-serif", 700);
    name = bold.isValid() ? bold.font(kTextName) : gfx::Font(face, kTextName);
    const gfx::FontMatch mono = gfx::FontMatcher::shared().match("SF Mono, Menlo, ui-monospace, monospace", 400);
    num = mono.isValid() ? mono.font(kTextSm) : gfx::Font(face, kTextSm);
  }
};

/** A header control: the open file's name with ▾ in a 1px box, or the ≡ menu. Hover turns it the product colour. */
class HeaderButton : public gfx::Widget {
public:
  enum class Kind { File, Menu };
  explicit HeaderButton(Kind k) : kind_(k) {}
  std::function<void()> onClick;
  void setText(std::string t) {
    text_ = std::move(t);
    repaint();
  }
  const std::string& text() const { return text_; }

  void paint(gfx::Graphics& g) override {
    const gfx::Rect r = localBounds();
    const gfx::Colour ink = hovered_ || pressed_ ? live() : bone();
    if (kind_ == Kind::Menu) {
      icon(g, kMenuIcon, std::floor(r.centre().x - kIcon * 0.5f), std::floor(r.centre().y - kIcon * 0.5f), ink);
      return;
    }
    ui::outline(g, r, ink);
    g.setColour(ink);
    font().drawIn(g, text_, gfx::Rect(r.x + kGap, r.y, r.w - 3.0f * kGap - kIcon, r.h), gfx::Justify::Left);
    icon(g, kCaretDown, r.right() - kGap - kIcon, std::floor(r.centre().y - kIcon * 0.5f), ink);
  }
  void mouseDown(const gfx::MouseEvent&) override {
    pressed_ = true;
    repaint();
  }
  void mouseUp(const gfx::MouseEvent& e) override {
    pressed_ = false;
    repaint();
    if (localBounds().contains(e.position) && onClick) onClick();
  }

private:
  Kind kind_;
  std::string text_;
  bool pressed_ = false;
};

/** A setting's bar: the SDK slider as a bar, telling its row when it is held. */
class Bar : public gfx::Slider {
public:
  Bar() : gfx::Slider(gfx::Slider::Style::LinearBar) {}
  bool hot() const { return hovered_ || held; }
  bool held = false;
  std::function<void()> onHover;  // the row redraws its label and number in the bar's colour
  void mouseEnter(const gfx::MouseEvent& e) override {
    gfx::Slider::mouseEnter(e);
    if (onHover) onHover();
  }
  void mouseExit(const gfx::MouseEvent& e) override {
    gfx::Slider::mouseExit(e);
    if (onHover) onHover();
  }
};

/** A setting's number box: the SDK value box, its text in the product colour while its row is hot. */
class Number : public gfx::ValueBox {
public:
  std::function<bool()> hot;
  void paint(gfx::Graphics& g) override {
    if (isEditing()) return;
    g.setColour(hovered_ || (hot && hot()) ? live() : bone());
    font().drawIn(g, text(), localBounds(), gfx::Justify::Right);
  }
};

// One plain sentence about what a setting does to the sound (the style's hint rule); a registered block's setting
// without one is named by its block.
inline std::string sentence(const std::string& type, const std::string& setting) {
  struct Line {
    const char *type, *setting, *text;
  };
  static const Line kLines[] = {
      {"gain", "gain", "the level of everything through this block"},
      {"tanh_saturator", "drive", "how hard the sound is pushed into the tanh curve"},
      {"ducker", "amount", "how far the sidechain key pushes the sound down"},
      {"ducker", "attack", "how fast the sound goes down when the key comes"},
      {"ducker", "release", "how fast the sound comes back after the key"},
      {"dry_wet", "mix", "how much of the wet input is heard against the dry one"},
  };
  for (const Line& l : kLines)
    if (type == l.type && setting == l.setting) return l.text;
  return spoken(setting) + " of the " + spoken(type) + " block";
}

/** One setting inside a block's box: its label and number box on one line, its bar under them. */
class SettingLine : public gfx::Widget {
public:
  SettingLine(GsdfDsp& dsp, std::string blockId, std::string type, const gsdf::ParamInfo& row, int index, float value,
              const gfx::Font& num)
      : dsp_(dsp), id_(std::move(blockId)), type_(std::move(type)), row_(row), index_(index), value_(value) {
    setInterceptsMouse(false);  // a press between the label and the box selects the box
    bar.setDefaultValue((float) gsdf::toNormalisedValue(row_, row_.defaultValue));
    bar.setValue((float) gsdf::toNormalisedValue(row_, value), false);
    // The wheel is the map's (DeferToScroll: the canvas scrolls): a scroll over a bar pans or, with Mod, zooms, and
    // never moves a setting while the owner is only looking around; a wheel while dragging the bar is still the bar's.
    bar.onDragStart = [this] { bar.held = true; repaint(); };
    bar.onDragEnd = [this] { bar.held = false; repaint(); };
    bar.onHover = [this] { repaint(); };
    bar.onValueChange = [this](float n) { apply((float) gsdf::toPlainValue(row_, n), false); };
    box.setFont(num);
    box.hot = [this] { return bar.hot(); };
    box.setJustify(gfx::Justify::Right);
    box.onTextEntered = [this](const std::string& typed) {
      double v = 0.0;
      const size_t used = gsdf::numtext::parse(typed.c_str(), typed.size(), &v);
      if (used == 0) return false;
      apply((float) v, true);
      return true;
    };
    addChild(&bar);
    addChild(&box);
    showValue();
  }

  const std::string& blockId() const { return id_; }
  int index() const { return index_; }
  float value() const { return value_; }
  const gsdf::ParamInfo& info() const { return row_; }
  std::string valueText() const { return text(value_); }
  Hint hint() const { return Hint{spoken(row_.label), valueText(), sentence(type_, row_.id)}; }

  /** Back to its row's default, heard from the next audio block (the right-click menu's "reset to default"; a double
   *  click on the bar does the same, the SDK slider's own gesture). */
  void resetToDefault() { apply((float) row_.defaultValue, true); }
  bool atDefault() const { return value_ == gsdf::blocks::detail::clampToRow((float) row_.defaultValue, row_); }

  /** The model's value, shown unless the bar is held. */
  void show(float v) {
    if (bar.held || v == value_) return;
    value_ = v;
    bar.setValue((float) gsdf::toNormalisedValue(row_, v), false);
    showValue();
  }

  void resized() override {
    const gfx::Rect r = localBounds();
    box.setBounds({r.w - kValueW, 0.0f, kValueW, kRowCtl});
    bar.setBounds({0.0f, kRowCtl, r.w, kRowCtl});
    showValue();  // the digits follow the bar's width
  }
  void paint(gfx::Graphics& g) override {
    g.setColour(bar.hot() ? live() : bone());
    font().drawIn(g, spoken(row_.label), gfx::Rect(0.0f, 0.0f, localBounds().w - kValueW - kGap, kRowCtl),
                  gfx::Justify::Left);
  }

  Bar bar;
  Number box;

private:
  // Digits enough that one pixel of the bar moves the last one: span / bar width, as a power of ten.
  std::string text(float v) const {
    const float px = std::max(1.0f, bar.bounds().w);
    const double step = ((double) row_.maxValue - (double) row_.minValue) / (double) px;
    const int digits = step > 0.0 ? std::max(0, (int) std::ceil(-std::log10(step))) : 0;
    char fmt[16], buf[48];
    std::snprintf(fmt, sizeof(fmt), "%%.%df", std::min(digits, 6));
    gsdf::numtext::format(buf, sizeof(buf), (double) v, fmt);
    std::string s = buf;
    if (row_.unit && row_.unit[0]) s += std::string(" ") + row_.unit;  // a unit after a space (style rule 4)
    return s;
  }
  void showValue() { box.setText(text(value_)); }
  void apply(float plain, bool moveBar) {
    value_ = gsdf::blocks::detail::clampToRow(plain, row_);
    dsp_.setSetting(id_, index_, value_);
    if (moveBar) bar.setValue((float) gsdf::toNormalisedValue(row_, value_), false);
    showValue();
  }

  GsdfDsp& dsp_;
  std::string id_, type_;
  gsdf::ParamInfo row_;
  int index_;
  float value_;
};

/** A block's bypass switch: a kBarH square, filled in the product colour while the block is in the sound (the style's
 *  live / on state), an outline while it is bypassed. */
class Switch : public gfx::Widget {
public:
  std::function<void()> onClick;
  bool on = true;
  void paint(gfx::Graphics& g) override {
    const gfx::Rect r = localBounds();
    const gfx::Rect sq(std::floor(r.centre().x - kBarH * 0.5f), std::floor(r.centre().y - kBarH * 0.5f), kBarH, kBarH);
    if (on) fillBox(g, sq, live());
    ui::outline(g, sq, on || hovered_ ? live() : bone());
  }
  void mouseUp(const gfx::MouseEvent& e) override {
    if (localBounds().contains(e.position) && onClick) onClick();
  }
};

/** What a block dragged from the list says it is: this, then its type id. */
constexpr const char* kBlockDrag = "block:";

/** What a box on the map is: in (outputs main and sidechain), out (one input), or a block. */
enum class NodeKind { In, Out, Block };

class Map;

/** One node's box on the map: a 1px box, its lowercase name on the title row (a block's bypass switch at its right),
 *  a block's settings inside. The ports and the wires are the map's (they reach outside the box). Presses that are
 *  not on a child go to the map, which selects and moves. */
class NodeBox : public gfx::Widget {
public:
  NodeBox(Map& map, std::string id, NodeKind kind) : map_(map), id_(std::move(id)), kind_(kind) {
    setWantsKeyboardFocus(true);  // the map's keys reach the map from a pressed box
    if (kind_ == NodeKind::Block) {
      bypass.onClick = [this] { switchClicked(); };
      addChild(&bypass);
    }
  }

  const std::string& id() const { return id_; }
  NodeKind kind() const { return kind_; }
  const std::string& type() const { return type_; }

  /** A block's type, bypass and settings, as the model has them now. */
  void setBlock(GsdfDsp& dsp, const gsdf::ChainBlock& b, const gsdf::BlockType& t, const gfx::Font& num) {
    if (type_ != b.block) {
      for (std::unique_ptr<SettingLine>& l : lines) removeChild(l.get());
      lines.clear();
      type_ = b.block;
      typeLabel_ = spoken(t.label);
      for (int i = 0; i < t.numSettings; ++i) {
        lines.emplace_back(new SettingLine(dsp, b.id, t.id, t.settings[i], i, b.settings[(size_t) i], num));
        SettingLine* line = lines.back().get();
        line->bar.onContextMenu = [this, line](const gfx::MouseEvent& e) { settingMenu(*line, e); };
        line->box.onContextMenu = [this, line](const gfx::MouseEvent& e) { settingMenu(*line, e); };
        addChild(line);
        lines.back()->setBounds({kGap, settingTop(i), kBoxW - 2.0f * kGap, 2.0f * kRowCtl});
      }
    }
    for (size_t i = 0; i < lines.size() && i < b.settings.size(); ++i) lines[i]->show(b.settings[i]);
    if (bypass.on == b.bypass) {
      bypass.on = !b.bypass;
      repaint();
    }
  }
  const std::string& typeLabel() const { return typeLabel_; }
  bool bypassed() const { return kind_ == NodeKind::Block && !bypass.on; }

  void setSelected(bool s) {
    if (s == selected_) return;
    selected_ = s;
    repaint();
  }
  bool selected() const { return selected_; }

  /** The title row, in this box's coordinates. */
  gfx::Rect title() const { return gfx::Rect(0.0f, 0.0f, localBounds().w, kRowCtl); }

  void resized() override {
    // kGap clear of the right edge's port reach (a kRowCtl square centred on the tab), so the switch never takes a
    // press meant for the output.
    bypass.setBounds({localBounds().w - kGap - kRowCtl, 0.0f, kRowCtl, kRowCtl});
  }

  // A press on the edge where a port's square reaches inside the box belongs to the map's wiring.
  bool hitTestPoint(gfx::Point p) const override;

  void paint(gfx::Graphics& g) override {
    const gfx::Rect r = localBounds();
    const gfx::Colour ink = selected_ ? live() : bone();
    fillBox(g, r, ground());
    ui::outline(g, r, ink);
    g.setColour(selected_ ? live() : bypassed() ? dim() : bone());
    const float wordW = kind_ == NodeKind::Block ? r.w - 2.0f * kGap - kRowCtl : r.w - 2.0f * kGap;
    font().drawIn(g, kind_ == NodeKind::In ? "in" : kind_ == NodeKind::Out ? "out" : spoken(id_),
                  gfx::Rect(kGap, 0.0f, wordW, kRowCtl), gfx::Justify::Left);
    if (kind_ == NodeKind::In && small_) {
      // The two outputs' names beside their ports, dim (secondary words).
      g.setColour(dim());
      small_->drawIn(g, "main", gfx::Rect(kGap, portY(0) - kRowCtl * 0.5f, r.w - 2.0f * kGap, kRowCtl),
                     gfx::Justify::Right);
      small_->drawIn(g, "sidechain", gfx::Rect(kGap, portY(1) - kRowCtl * 0.5f, r.w - 2.0f * kGap, kRowCtl),
                     gfx::Justify::Right);
    }
  }

  void mouseDown(const gfx::MouseEvent& e) override;
  void mouseDrag(const gfx::MouseEvent& e) override;
  void mouseUp(const gfx::MouseEvent& e) override;
  void contextMenu(const gfx::MouseEvent& e) override;

  void setSmallFont(const gfx::Font* f) { small_ = f; }

  Switch bypass;
  std::vector<std::unique_ptr<SettingLine>> lines;
  gfx::ComponentDragger dragger;

private:
  void switchClicked();
  void settingMenu(SettingLine& line, const gfx::MouseEvent& e);

  Map& map_;
  std::string id_;
  NodeKind kind_;
  std::string type_, typeLabel_;
  bool selected_ = false;
  const gfx::Font* small_ = nullptr;
};

/** The map's content: every node's box as a child, drawn over the wires and the port tabs this paints. It takes a
 *  press only on a port or a wire (empty space falls through to the canvas, which pans), and a block dragged in from
 *  the list. */
class MapContent : public gfx::Widget {
public:
  explicit MapContent(Map& map) : map_(map) { setWantsKeyboardFocus(true); }
  void paint(gfx::Graphics& g) override;
  bool hitTestPoint(gfx::Point p) const override;
  void mouseDown(const gfx::MouseEvent& e) override;
  void mouseDrag(const gfx::MouseEvent& e) override;
  void mouseUp(const gfx::MouseEvent& e) override;
  bool isInterestedInDrag(const gfx::DragSource& s) override {
    return s.description.compare(0, std::strlen(kBlockDrag), kBlockDrag) == 0;
  }
  void itemDropped(const gfx::DragSource& s, gfx::Point position) override;
  void itemDragMove(const gfx::DragSource& s, gfx::Point position) override;
  void itemDragExit(const gfx::DragSource& s) override;
  void contextMenu(const gfx::MouseEvent& e) override;

private:
  Map& map_;
};

/** The overview in the map's corner (M shows or hides it): every node as a small box, the view as a bone frame; a
 *  press or a drag in it moves the view there. */
class Minimap : public gfx::Widget {
public:
  explicit Minimap(Map& map) : map_(map) {}
  void paint(gfx::Graphics& g) override;
  void mouseDown(const gfx::MouseEvent& e) override { jump(e.position); }
  void mouseDrag(const gfx::MouseEvent& e) override { jump(e.position); }

private:
  void jump(gfx::Point p);
  Map& map_;
};

/** The graph as a map (gfx::ZoomCanvas): in, out and a box per block where the model puts them, the wires between
 *  their ports. Wires are dragged from an output to an input; boxes and wires are selected, moved, deleted and
 *  bypassed here; every edit goes to GsdfDsp and the map is then rebuilt from its model. */
class Map : public gfx::ZoomCanvas {
public:
  /** A port: node `node`'s input or output number `index`. */
  struct Port {
    std::string node;
    bool output = false;
    int index = -1;
    bool valid() const { return index >= 0; }
  };

  Map(GsdfDsp& dsp, const Fonts& fonts) : dsp_(dsp), fonts_(fonts), content_(*this) {
    content_.setBounds({0.0f, 0.0f, kMapExtent, kMapExtent});
    setContent(&content_);
    content_.setInterceptsMouse(true);  // on a port or a wire only (MapContent::hitTestPoint)
    addChild(&minimap_);                // over the content: the map's own corner
    selection_.onChange = [this] { selectionChanged(); };
    onViewChanged = [this] {
      if (!fitting_) autoFit_ = false;  // the owner moved the view: it stays where they put it
      const gfx::Point tl = viewToContent({0.0f, 0.0f});
      dsp_.setMapView(zoom(), tl.x, tl.y);
    };
  }

  /** Told after the selection changed (the window updates its extras view). */
  std::function<void()> onSelection;
  /** Told after an edit made here reached the model (the window repaints its refusal line and hint). */
  std::function<void()> onEdited;

  // ── Building from the model ──

  /** The boxes made, updated and dropped to match the model; the selection keeps the ids that survive. */
  void rebuild() {
    const gsdf::ChainFile& file = dsp_.model();
    const std::vector<std::string> ids = dsp_.isOpen() ? dsp_.mapNodes() : std::vector<std::string>();
    for (auto it = nodes_.begin(); it != nodes_.end();) {
      if (std::find(ids.begin(), ids.end(), it->first) == ids.end()) {
        content_.removeChild(it->second.get());
        it = nodes_.erase(it);
      } else {
        ++it;
      }
    }
    for (const std::string& id : ids) {
      const NodeKind kind = id == "in" ? NodeKind::In : id == "out" ? NodeKind::Out : NodeKind::Block;
      std::unique_ptr<NodeBox>& n = nodes_[id];
      if (!n) {
        n.reset(new NodeBox(*this, id, kind));
        n->setSmallFont(&fonts_.small);
        content_.addChild(n.get());
      }
      if (kind == NodeKind::Block) {
        const gsdf::ChainBlock* b = findBlock(file, id);
        const gsdf::BlockType* t = b ? typeOf(dsp_.blockTypes(), b->block) : nullptr;
        if (b && t) n->setBlock(dsp_, *b, *t, fonts_.num);
      }
      const MapPoint p = dsp_.nodePosition(id), size = nodeSize(file, dsp_.blockTypes(), id);
      if (!n->dragger.isDragging()) n->setBounds({p.x, p.y, size.x, size.y});
    }
    std::vector<std::string> kept;
    for (const std::string& key : selection_.items())
      if (isWireKey(key) ? hasWire(key) : nodes_.count(key) > 0) kept.push_back(key);
    selection_.setSelection(kept);
    showSelection();
    content_.repaint();
  }

  /** The saved view, or everything fitted (no closer than 100 %). A fitted view is fitted again whenever the map
   *  changes size (the host sets the window's real size after it opens) until the owner moves it. */
  void restoreView() {
    const MapView& v = dsp_.mapView();
    if (v.saved) {
      autoFit_ = false;
      ZoomCanvas::setZoom(v.zoom, {0.0f, 0.0f});
      const gfx::Point tl = viewToContent({0.0f, 0.0f});
      pan((tl.x - v.x) * zoom(), (tl.y - v.y) * zoom());
      return;
    }
    fitWhole();
    autoFit_ = true;
  }
  void resized() override {
    ZoomCanvas::resized();
    const gfx::Rect r = localBounds();
    minimap_.setBounds({r.w - kPad - kMiniW, r.h - kPad - kMiniH, kMiniW, kMiniH});
    if (autoFit_) fitWhole();
  }

  // ── The minimap ──
  /** Shown or not (M). */
  bool minimapShown() const { return minimap_.isVisible(); }
  void showMinimap(bool on) {
    minimap_.setVisible(on);
    repaint();
  }
  /** What the minimap draws: the map units it spans (every node and the view), and the view's rectangle. */
  gfx::Rect miniSpan() const {
    gfx::Rect a = viewRect();
    for (const auto& n : nodes_) a = a.united(n.second->bounds());
    return a;
  }
  gfx::Rect viewRect() const {
    const gfx::Point tl = viewToContent({0.0f, 0.0f}), br = viewToContent({localBounds().w, localBounds().h});
    return gfx::Rect(tl.x, tl.y, br.x - tl.x, br.y - tl.y);
  }
  /** The view moved so map point `c` is at its centre. */
  void centreOn(gfx::Point c) {
    const gfx::Rect v = viewRect();
    pan((v.centre().x - c.x) * zoom(), (v.centre().y - c.y) * zoom());
  }
  const NodeBox* nodeAt(const std::string& id) const { return nodeOf(id); }

  /** Whether the view still fits itself to the map's size (nobody has moved it since it was fitted). */
  bool autoFits() const { return autoFit_; }

  // ── What the window and the tests reach ──

  NodeBox* node(const std::string& id) {
    const auto it = nodes_.find(id);
    return it == nodes_.end() ? nullptr : it->second.get();
  }
  const std::map<std::string, std::unique_ptr<NodeBox>>& nodes() const { return nodes_; }
  MapContent& mapContent() { return content_; }
  const gfx::SelectedItemSet<std::string>& selection() const { return selection_; }
  static std::string wireKey(const std::string& from, const std::string& to) { return "wire:" + from + ">" + to; }
  static bool isWireKey(const std::string& key) { return key.compare(0, 5, "wire:") == 0; }
  /** The last selected block, or empty (what a double click in the list inserts after). */
  std::string selectedBlock() const {
    for (auto it = selection_.items().rbegin(); it != selection_.items().rend(); ++it)
      if (!isWireKey(*it) && *it != "in" && *it != "out") return *it;
    return std::string();
  }
  void selectOnly(const std::string& key) { selection_.selectOnly(key); }
  void clearSelection() { selection_.deselectAll(); }

  /** Port `p`'s tab centre, in the content's (map) units. */
  gfx::Point portCentre(const Port& p) const {
    const NodeBox* n = nodeOf(p.node);
    if (!n) return {};
    const gfx::Rect b = n->bounds();
    return {p.output ? b.right() + kPortW * 0.5f : b.x - kPortW * 0.5f, b.y + portY(p.index)};
  }
  /** Port `p`'s tab centre in the root's coordinates. */
  gfx::Point portInRoot(const Port& p) const { return content_.localToRoot(portCentre(p)); }
  /** The point `t` (0..1) along the wire `from` -> `to` (as stored), in map units; (0, 0) for no such wire. */
  gfx::Point wirePoint(const std::string& from, const std::string& to, float t) const {
    gfx::Point a, b;
    if (!wireEnds(from, to, a, b)) return {};
    return curvePoint(a, b, t);
  }

  /** A port's name as the graph's text writes it, for connect: in -> "in" / "in.sidechain", a block's output ->
   *  its id; out's input -> "out", a block's input -> its id for a port named "in", else "<id>.<port>". */
  std::string endName(const Port& p) const {
    if (p.node == "in") return p.index == 1 ? "in.sidechain" : "in";
    if (p.node == "out") return "out";
    if (p.output) return p.node;
    const std::vector<std::string> names = inputNames(p.node);
    if (p.index < 0 || (size_t) p.index >= names.size()) return std::string();
    return p.index == 0 && names[0] == "in" ? p.node : p.node + "." + names[(size_t) p.index];
  }

  // ── Input from the content and the boxes ──

  /** The port whose kRowCtl square (--row-ctl, centred on its tab) holds `p` (map units), else none. */
  Port portAt(gfx::Point p) const {
    for (const auto& n : nodes_)
      for (int out = 0; out < 2; ++out) {
        const int count = out ? outputCount(n.first) : (int) inputNames(n.first).size();
        for (int i = 0; i < count; ++i) {
          const Port port{n.first, out == 1, i};
          const gfx::Point c = portCentre(port);
          if (std::fabs(p.x - c.x) <= kRowCtl * 0.5f && std::fabs(p.y - c.y) <= kRowCtl * 0.5f) return port;
        }
      }
    return Port();
  }

  /** The wire within kGap / 2 of `p` (map units), nearest first, as its key; empty when none. The curve is sampled
   *  once per view pixel of its length (its control polygon's, an upper bound). */
  std::string wireAt(gfx::Point p, float reach = kGap * 0.5f) const {
    std::string best;
    float bestD = reach;
    for (const gsdf::ChainWire& w : dsp_.model().wires) {
      gfx::Point a, b;
      if (!wireEnds(w.from, w.to, a, b)) continue;
      const float h = bend(a, b);
      const float len = std::fabs(h) * 2.0f + std::hypot(b.x - a.x - 2.0f * h, b.y - a.y);
      const int n = std::max(2, (int) std::ceil(len * zoom()));
      for (int i = 0; i <= n; ++i) {
        const gfx::Point q = curvePoint(a, b, (float) i / (float) n);
        const float d = std::hypot(q.x - p.x, q.y - p.y);
        if (d <= bestD) {
          bestD = d;
          best = wireKey(w.from, w.to);
        }
      }
    }
    return best;
  }

  void contentPressed(const gfx::MouseEvent& e) {
    const Port port = portAt(e.position);
    if (port.valid()) {
      regrabFrom_.clear();
      regrabTo_.clear();
      if (!port.output) {
        // An input with a wire: the wire is picked up by this end (the last one into it), to be dropped on another
        // input or let go of on empty space, which takes it away (FL Studio's Patcher: drag an input off to break it).
        const gsdf::ChainWire* w = lastWireInto(port);
        if (!w) return;
        regrabFrom_ = w->from;
        regrabTo_ = w->to;
        dragFrom_ = sourcePort(w->from);
      } else {
        dragFrom_ = port;
      }
      dragAt_ = e.position;
      dragTo_ = Port();
      dragProblem_.clear();
      content_.repaint();
      return;
    }
    const std::string w = wireAt(e.position);
    if (w.empty()) return;
    if (e.shiftDown) selection_.toggleSelection(w);
    else selection_.selectOnly(w);
  }
  void contentDragged(const gfx::MouseEvent& e) {
    if (!dragFrom_.valid()) return;
    dragAt_ = e.position;
    const Port to = portAt(e.position);
    dragTo_ = to.valid() && !to.output ? to : Port();
    if (!dragTo_.valid()) dragProblem_.clear();
    else if (regrabbing() && endName(dragTo_) == regrabTo_) dragProblem_.clear();  // back where it was
    else if (regrabbing()) dragProblem_ = dsp_.moveProblem(regrabFrom_, regrabTo_, endName(dragTo_));
    else dragProblem_ = dsp_.wireProblem(endName(dragFrom_), endName(dragTo_));
    content_.repaint();
  }
  /** Whether the wire being dragged is an existing one picked up by its input end. */
  bool regrabbing() const { return !regrabFrom_.empty(); }
  void contentReleased(const gfx::MouseEvent& e) {
    if (!dragFrom_.valid()) return;
    contentDragged(e);
    const Port from = dragFrom_, to = dragTo_;
    const bool takes = to.valid() && dragProblem_.empty();
    const bool refused = to.valid() && !dragProblem_.empty();
    const std::string oldFrom = regrabFrom_, oldTo = regrabTo_;
    dragFrom_ = dragTo_ = Port();
    dragProblem_.clear();
    regrabFrom_.clear();
    regrabTo_.clear();
    content_.repaint();
    if (!oldFrom.empty()) {
      // Picked up: dropped on an input that takes it moves it there; on nothing it is taken away; on an input that
      // refuses it, or back where it was, nothing changes.
      if (refused || (takes && endName(to) == oldTo)) return;
      dsp_.moveWireEnd(oldFrom, oldTo, takes ? endName(to) : std::string());
      edited();
      return;
    }
    if (takes) {
      dsp_.connect(endName(from), endName(to));
      edited();
    }
  }
  /** The wire being dragged: whether there is one, and why its target port refuses it (empty: it takes it). */
  bool wiring() const { return dragFrom_.valid(); }
  const Port& wireTarget() const { return dragTo_; }
  const std::string& wireRefusal() const { return dragProblem_; }

  void dropped(const std::string& description, gfx::Point at) {
    ghost_ = false;
    const std::string type = description.substr(std::strlen(kBlockDrag));
    addAt(type, at);
  }

  /** A block of `type` added with its title row centred on `at` (map units): into the wire under it (insertTarget), or
   *  the first block of all between in and out, else unwired. */
  void addAt(const std::string& type, gfx::Point at) {
    const MapPoint p{at.x - kBoxW * 0.5f, at.y - kRowCtl * 0.5f};
    std::string from, to;
    std::string id;
    if (insertTarget(at, from, to)) id = dsp_.insertBetween(type, from, to, &p);
    if (id.empty()) id = dsp_.addBlock(type, &p);
    if (!id.empty()) selection_.selectOnly(id);
    edited();
  }

  /** Where a block put at `at` (map units) goes into the signal: the wire within reach (kRowCtl / 2) of it, or -- with
   *  no block on the map yet -- between in and out. False: it goes in unwired. */
  bool insertTarget(gfx::Point at, std::string& from, std::string& to) const {
    const std::string w = wireAt(at, kRowCtl * 0.5f);
    if (!w.empty()) {
      const size_t arrow = w.find('>', 5);
      from = w.substr(5, arrow - 5);
      to = w.substr(arrow + 1);
      return true;
    }
    if (dsp_.model().blocks.empty()) {
      from = "in";
      to = "out";
      return true;
    }
    return false;
  }

  /** A block from the list held over the map at `at` (map units): its outline drawn there, the wire it would go into
   *  lit. */
  void dragOver(gfx::Point at) {
    ghost_ = true;
    ghostAt_ = at;
    content_.repaint();
  }
  void dragGone() {
    ghost_ = false;
    content_.repaint();
  }
  bool ghostShown() const { return ghost_; }
  /** The wire a held block would go into, as its key ("wire:from>to"; "wire:in>out" for the first block), or empty. */
  std::string ghostTarget() const {
    std::string from, to;
    return ghost_ && insertTarget(ghostAt_, from, to) ? wireKey(from, to) : std::string();
  }

  /** A double click in the block list: the type inserted after the selected block, a column to its right; with no
   *  block selected, added unwired in the middle of the view. */
  void addFromList(const std::string& type) {
    const std::string after = selectedBlock();
    std::string id;
    if (!after.empty()) {
      const MapPoint a = dsp_.nodePosition(after), size = nodeSize(dsp_.model(), dsp_.blockTypes(), after);
      const MapPoint p{a.x + size.x + kColGap, a.y};
      id = dsp_.insertAfter(type, after, &p);
    } else {
      const gfx::Point c = viewToContent({localBounds().w * 0.5f, localBounds().h * 0.5f});
      const gsdf::BlockType* t = typeOf(dsp_.blockTypes(), type);
      const float h = t ? boxHeight(t->numSettings, (int) gsdf::inputsOf(*t).size()) : kRowCtl;
      const MapPoint p{c.x - kBoxW * 0.5f, c.y - h * 0.5f};
      id = dsp_.addBlock(type, &p);
    }
    if (!id.empty()) selection_.selectOnly(id);
    edited();
  }

  void boxPressed(NodeBox& n, const gfx::MouseEvent& e) {
    collapseOnUp_ = selection_.addToSelectionOnMouseDown(n.id(), e.shiftDown);
    moved_ = false;
    for (const std::string& key : selection_.items())
      if (NodeBox* m = node(key)) m->dragger.startDraggingComponent(m, e);
  }
  void boxDragged(NodeBox& n, const gfx::MouseEvent& e) {
    if (!moved_ && n.dragger.distanceFrom(e) <= kDragStart) return;
    moved_ = true;
    for (const std::string& key : selection_.items())
      if (NodeBox* m = node(key)) m->dragger.dragComponent(m, e, gfx::Rect(0.0f, 0.0f, kMapExtent, kMapExtent));
    spliceKey_ = spliceTarget(n, e);  // lit while held over it
    content_.repaint();               // the wires follow
  }
  void boxReleased(NodeBox& n, const gfx::MouseEvent& e) {
    const std::string splice = moved_ ? spliceTarget(n, e) : std::string();
    for (const std::string& key : selection_.items())
      if (NodeBox* m = node(key)) {
        if (moved_) dsp_.setNodePosition(key, m->bounds().x, m->bounds().y);
        m->dragger.endDrag();
      }
    if (collapseOnUp_) selection_.addToSelectionOnMouseUp(n.id(), e.shiftDown, moved_);
    moved_ = collapseOnUp_ = false;
    spliceKey_.clear();
    if (!splice.empty()) {
      const size_t arrow = splice.find('>', 5);
      dsp_.spliceBetween(n.id(), splice.substr(5, arrow - 5), splice.substr(arrow + 1));
      edited();
    }
    content_.repaint();
  }
  /** The wire an unwired block dragged alone would be spliced into, let go with the pointer at `e` (Blender's and
   *  Unreal's drop-a-node-on-a-wire), as its key, or empty. */
  std::string spliceTarget(const NodeBox& n, const gfx::MouseEvent& e) const {
    if (n.kind() != NodeKind::Block || selection_.items().size() > 1 || hasWires(n.id())) return std::string();
    const gfx::Point at{n.bounds().x + e.position.x, n.bounds().y + e.position.y};
    return wireAt(at, kRowCtl * 0.5f);
  }
  void bypassClicked(NodeBox& n) {
    dsp_.setBypass(n.id(), !n.bypassed());
    edited();
  }

  /** Delete / Backspace: the selected wires, then the selected blocks with their wires (in and out stay). */
  void removeSelected() {
    const std::vector<std::string> keys = selection_.items();
    for (const std::string& key : keys)
      if (isWireKey(key)) {
        const size_t arrow = key.find('>', 5);
        dsp_.disconnect(key.substr(5, arrow - 5), key.substr(arrow + 1));
      }
    for (const std::string& key : keys)
      if (!isWireKey(key) && key != "in" && key != "out") dsp_.removeBlock(key);
    edited();
  }
  /** Mod+B: each selected block's bypass flipped. */
  void flipSelectedBypass() {
    for (const std::string& key : selection_.items())
      if (NodeBox* n = node(key))
        if (n->kind() == NodeKind::Block) dsp_.setBypass(key, !n->bypassed());
    edited();
  }

  // ── The canvas's own input ──

  // A block from the list dropped on empty space: the router offers the drop from the component under the pointer
  // up, and on empty space that is this canvas (the content lets the press through there).
  bool isInterestedInDrag(const gfx::DragSource& s) override { return content_.isInterestedInDrag(s); }
  void itemDropped(const gfx::DragSource& s, gfx::Point position) override {
    dropped(s.description, viewToContent(position));
  }
  void itemDragMove(const gfx::DragSource&, gfx::Point position) override { dragOver(viewToContent(position)); }
  void itemDragExit(const gfx::DragSource&) override { dragGone(); }

  void mouseDown(const gfx::MouseEvent& e) override {
    ZoomCanvas::mouseDown(e);
    emptyDown_ = e.position;
  }
  void mouseUp(const gfx::MouseEvent& e) override {
    ZoomCanvas::mouseUp(e);
    // A click on empty space (not a pan) clears the selection.
    if (std::hypot(e.position.x - emptyDown_.x, e.position.y - emptyDown_.y) <= kDragStart) selection_.deselectAll();
  }

  // ── Right-click menus ──

  /** A setting: back to its default. */
  void settingMenu(SettingLine& line, gfx::Component& on, const gfx::MouseEvent& e) {
    gfx::PopupMenu m;
    m.addItem(1, "reset to default", !line.atDefault());
    menu_.show(on, m, gfx::Rect(e.position.x, e.position.y, 1.0f, 1.0f), [this, &line](int id) {
      if (id != 1) return;
      line.resetToDefault();
      if (onEdited) onEdited();
    });
  }
  /** A block: bypass it or bring it back, remove it; in and out have nothing to change. */
  void boxMenu(NodeBox& n, const gfx::MouseEvent& e) {
    if (n.kind() != NodeKind::Block) return;
    enum { kBypass = 1, kRemove };
    gfx::PopupMenu m;
    m.addItem(kBypass, n.bypassed() ? "put back in the sound" : "bypass");
    m.addItem(kRemove, "remove");
    const std::string id = n.id();
    menu_.show(n, m, gfx::Rect(e.position.x, e.position.y, 1.0f, 1.0f), [this, id](int c) {
      NodeBox* box = node(id);
      if (!box) return;
      if (c == kBypass) dsp_.setBypass(id, !box->bypassed());
      else if (c == kRemove) dsp_.removeBlock(id);
      else return;
      edited();
    });
  }
  /** On a wire: take it away. On empty map: a block of any type added there (into the wire under it, as a drop). */
  void contentMenu(const gfx::MouseEvent& e) {
    const std::string w = wireAt(e.position);
    gfx::PopupMenu m;
    if (!w.empty()) {
      m.addItem(1, "remove wire");
      menu_.show(content_, m, gfx::Rect(e.position.x, e.position.y, 1.0f, 1.0f), [this, w](int c) {
        if (c != 1) return;
        const size_t arrow = w.find('>', 5);
        dsp_.disconnect(w.substr(5, arrow - 5), w.substr(arrow + 1));
        edited();
      });
      return;
    }
    addMenu(content_, e.position, e.position);
  }
  void contextMenu(const gfx::MouseEvent& e) override { addMenu(*this, e.position, viewToContent(e.position)); }

  bool keyPressed(const gfx::KeyPress& key) override {
    // M (no modifier): the minimap shown or hidden (FL Studio's Patcher: M).
    if (!key.ctrlDown && !key.altDown && (key.character == 'm' || key.character == 'M')) {
      showMinimap(!minimapShown());
      return true;
    }
    if (!key.ctrlDown && !key.altDown && (key.is(gfx::KeyPress::Delete) || key.is(gfx::KeyPress::Backspace))) {
      if (selection_.isEmpty()) return false;
      removeSelected();
      return true;
    }
    // Mod (KeyPress::ctrlDown: Cmd on macOS, Ctrl elsewhere) + B.
    if (key.ctrlDown && !key.altDown && (key.character == 'b' || key.character == 'B')) {
      flipSelectedBypass();
      return true;
    }
    return ZoomCanvas::keyPressed(key);
  }

  // ── Drawing (MapContent::paint) ──

  void paintContent(gfx::Graphics& g) {
    const float hair = g.state().transform.scaleFactor();  // one map unit in device pixels: the style's 1px line
    const std::string lit = ghost_ ? ghostTarget() : spliceKey_;
    for (const gsdf::ChainWire& w : dsp_.model().wires) {
      if (w.from == regrabFrom_ && w.to == regrabTo_) continue;  // in the hand, drawn below
      gfx::Point a, b;
      if (!wireEnds(w.from, w.to, a, b)) continue;
      const std::string key = wireKey(w.from, w.to);
      wire(g, a, b, selection_.isSelected(key) || key == lit ? live() : bone(), hair);
    }
    if (ghost_) {
      // The block in the hand: its title row's outline centred on the pointer, dim; the wire it would go into is lit.
      const gfx::Rect box(ghostAt_.x - kBoxW * 0.5f, ghostAt_.y - kRowCtl * 0.5f, kBoxW, kRowCtl);
      ui::outline(g, box, lit.empty() ? dim() : live());
    }
    for (const auto& n : nodes_) {
      const NodeBox& box = *n.second;
      const gfx::Colour ink = box.selected() ? live() : bone();
      for (int i = 0; i < outputCount(n.first); ++i) tab(g, portCentre({n.first, true, i}), ink);
      for (int i = 0; i < (int) inputNames(n.first).size(); ++i) tab(g, portCentre({n.first, false, i}), ink);
    }
    if (!dragFrom_.valid()) return;
    const gfx::Point a = portCentre(dragFrom_);
    wire(g, {a.x + kPortW * 0.5f, a.y}, dragAt_, live(), hair);
    if (!dragTo_.valid()) return;
    // The target port: it takes the wire (the product colour), or it cannot (a bone outline, crossed).
    const gfx::Point c = portCentre(dragTo_);
    const gfx::Rect sq(c.x - kBarH * 0.5f, c.y - kBarH * 0.5f, kBarH, kBarH);
    if (dragProblem_.empty()) {
      tab(g, c, live());
      ui::outline(g, sq, live());
    } else {
      ui::outline(g, sq, bone());
      g.setColour(bone());
      g.drawLine(sq.x, sq.y, sq.right(), sq.bottom(), hair);
      g.drawLine(sq.x, sq.bottom(), sq.right(), sq.y, hair);
    }
  }

  /** What the hint line says for `source` (a component inside the map) at `p` (the map's coordinates). */
  Hint hintFor(gfx::Component* source, gfx::Point p) const {
    if (dragFrom_.valid()) {
      if (!dragProblem_.empty()) return Hint{"can't wire: " + dragProblem_, "", ""};
      if (dragTo_.valid())
        return Hint{"wire", endName(dragFrom_) + " \xE2\x86\x92 " + endName(dragTo_), "let go to wire them"};
      if (regrabbing()) return Hint{"wire", endName(dragFrom_), "let go on an input to move it, anywhere else to take it away"};
      return Hint{"wire", endName(dragFrom_), "let go on an input to wire it"};
    }
    for (gfx::Component* c = source; c && c != this; c = c->parent()) {
      if (const SettingLine* l = dynamic_cast<const SettingLine*>(c)) return l->hint();
      if (c->parent() && dynamic_cast<const Switch*>(c)) {
        const NodeBox* n = dynamic_cast<const NodeBox*>(c->parent());
        if (n)
          return Hint{"bypass", n->bypassed() ? "off" : "on",
                      n->bypassed() ? "click to put " + spoken(n->id()) + " back in the sound"
                                    : "click to take " + spoken(n->id()) + " out of the sound"};
      }
      if (const NodeBox* n = dynamic_cast<const NodeBox*>(c)) {
        if (n->kind() == NodeKind::In) return Hint{"in", "", "the plugin's input: drag from a port to wire it"};
        if (n->kind() == NodeKind::Out) return Hint{"out", "", "the plugin's output: wire into it to hear it"};
        return Hint{spoken(n->id()), n->typeLabel() + (n->bypassed() ? ", bypassed" : ""),
                    "drag the title to move it or onto a wire, delete removes it, mod+b bypasses it"};
      }
    }
    const gfx::Point m = viewToContent(p);
    const Port port = portAt(m);
    if (port.valid())
      return Hint{endName(port), port.output ? "output" : "input",
                  port.output ? "drag from here to an input to wire it"
                              : lastWireInto(port) ? "drag its wire to another input, or off to take it away"
                                                   : "drag an output here to wire it"};
    const std::string w = wireAt(m);
    if (!w.empty()) return Hint{"wire", w.substr(5), "click to select it, delete or right click takes it away"};
    char z[16];
    std::snprintf(z, sizeof(z), "%.0f %%", zoom() * 100.0f);
    return Hint{"map", z, "drag or middle drag to move around, mod+wheel zooms, mod+1 fits, m the minimap, right click adds"};
  }

private:
  const NodeBox* nodeOf(const std::string& id) const {
    const auto it = nodes_.find(id);
    return it == nodes_.end() ? nullptr : it->second.get();
  }
  std::vector<std::string> inputNames(const std::string& id) const {
    if (id == "in") return {};
    if (id == "out") return {"out"};
    const gsdf::ChainBlock* b = findBlock(dsp_.model(), id);
    const gsdf::BlockType* t = b ? typeOf(dsp_.blockTypes(), b->block) : nullptr;
    std::vector<std::string> v;
    if (t)
      for (const char* p : gsdf::inputsOf(*t)) v.push_back(p);
    return v;
  }
  int outputCount(const std::string& id) const { return id == "in" ? 2 : id == "out" ? 0 : 1; }

  // The last wire into input `port`, or null.
  const gsdf::ChainWire* lastWireInto(const Port& port) const {
    const gsdf::ChainWire* found = nullptr;
    for (const gsdf::ChainWire& w : dsp_.model().wires) {
      const Port in = inputPort(w.to);
      if (in.node == port.node && in.index == port.index) found = &w;
    }
    return found;
  }
  // The output a wire's `from` names.
  Port sourcePort(const std::string& from) const { return Port{nodeOfEnd(from), true, from == "in.sidechain" ? 1 : 0}; }
  // The input a wire's `to` names.
  Port inputPort(const std::string& to) const {
    int index = 0;
    const size_t dot = to.find('.');
    if (dot != std::string::npos) {
      const std::vector<std::string> names = inputNames(nodeOfEnd(to));
      const auto at = std::find(names.begin(), names.end(), to.substr(dot + 1));
      index = at == names.end() ? 0 : (int) (at - names.begin());
    }
    return Port{nodeOfEnd(to), false, index};
  }
  bool hasWires(const std::string& id) const {
    for (const gsdf::ChainWire& w : dsp_.model().wires)
      if (nodeOfEnd(w.from) == id || nodeOfEnd(w.to) == id) return true;
    return false;
  }
  // The block list as a menu at `at` in `on`, adding the chosen type with its title on `mapAt` (map units).
  void addMenu(gfx::Component& on, gfx::Point at, gfx::Point mapAt) {
    gfx::PopupMenu m;
    const std::vector<const gsdf::BlockType*>& types = dsp_.blockTypes();
    for (size_t i = 0; i < types.size(); ++i) m.addItem((int) i + 1, "add " + spoken(types[i]->label));
    menu_.show(on, m, gfx::Rect(at.x, at.y, 1.0f, 1.0f), [this, mapAt](int c) {
      const std::vector<const gsdf::BlockType*>& list = dsp_.blockTypes();
      if (c >= 1 && (size_t) c <= list.size()) addAt(list[(size_t) c - 1]->id, mapAt);
    });
  }

  bool hasWire(const std::string& key) const {
    for (const gsdf::ChainWire& w : dsp_.model().wires)
      if (wireKey(w.from, w.to) == key) return true;
    return false;
  }

  // A stored wire's ends, map units: the outer edge of its output's tab and of its input's tab.
  bool wireEnds(const std::string& from, const std::string& to, gfx::Point& a, gfx::Point& b) const {
    const Port src{nodeOfEnd(from), true, from == "in.sidechain" ? 1 : 0};
    int index = 0;
    const size_t dot = to.find('.');
    if (dot != std::string::npos) {
      const std::vector<std::string> names = inputNames(nodeOfEnd(to));
      const auto at = std::find(names.begin(), names.end(), to.substr(dot + 1));
      index = at == names.end() ? 0 : (int) (at - names.begin());
    }
    const Port dst{nodeOfEnd(to), false, index};
    if (!nodeOf(src.node) || !nodeOf(dst.node)) return false;
    const gfx::Point s = portCentre(src), d = portCentre(dst);
    a = {s.x + kPortW * 0.5f, s.y};
    b = {d.x - kPortW * 0.5f, d.y};
    return true;
  }

  // The 02 ChainView's wire rule on its side: the control points half the horizontal distance out of each end.
  static float bend(gfx::Point a, gfx::Point b) { return std::fabs(b.x - a.x) * 0.5f; }
  static gfx::Point curvePoint(gfx::Point a, gfx::Point b, float t) {
    const float h = bend(a, b);
    const gfx::Point c1{a.x + h, a.y}, c2{b.x - h, b.y};
    const float u = 1.0f - t;
    const float k0 = u * u * u, k1 = 3.0f * u * u * t, k2 = 3.0f * u * t * t, k3 = t * t * t;
    return {k0 * a.x + k1 * c1.x + k2 * c2.x + k3 * b.x, k0 * a.y + k1 * c1.y + k2 * c2.y + k3 * b.y};
  }
  static void wire(gfx::Graphics& g, gfx::Point a, gfx::Point b, gfx::Colour c, float width) {
    const float h = bend(a, b);
    gfx::Path p;
    p.moveTo(a.x, a.y);
    p.cubicTo(a.x + h, a.y, b.x - h, b.y, b.x, b.y);
    g.setColour(c);
    g.strokePath(p, gfx::StrokeStyle{width});
  }
  // A port's tab (Patch.css: the outlet, --port 6x4) centred on `c`.
  static void tab(gfx::Graphics& g, gfx::Point c, gfx::Colour ink) {
    fillBox(g, gfx::Rect(c.x - kPortW * 0.5f, c.y - kPortH * 0.5f, kPortW, kPortH), ink);
  }

  void showSelection() {
    for (const auto& n : nodes_) n.second->setSelected(selection_.isSelected(n.first));
  }
  void selectionChanged() {
    showSelection();
    content_.repaint();
    if (onSelection) onSelection();
  }
  void edited() {
    rebuild();
    if (onEdited) onEdited();
  }
  // Every node in view, no closer than 100 %; not the owner's move.
  void fitWhole() {
    fitting_ = true;
    fitAll();
    if (zoom() > 1.0f) ZoomCanvas::setZoom(1.0f, {localBounds().w * 0.5f, localBounds().h * 0.5f});
    fitting_ = false;
  }

  GsdfDsp& dsp_;
  const Fonts& fonts_;
  MapContent content_;
  std::map<std::string, std::unique_ptr<NodeBox>> nodes_;
  gfx::SelectedItemSet<std::string> selection_;
  Port dragFrom_, dragTo_;
  gfx::Point dragAt_, emptyDown_;
  std::string dragProblem_;
  bool collapseOnUp_ = false, moved_ = false;
  bool autoFit_ = false, fitting_ = false;
  std::string regrabFrom_, regrabTo_;  // a wire picked up by its input end, as stored
  std::string spliceKey_;              // the wire a dragged unwired block is over
  bool ghost_ = false;                 // a block from the list held over the map, at ghostAt_
  gfx::Point ghostAt_;
  Minimap minimap_{*this};
  gfx::PopupMenuOverlay menu_;
};

inline bool NodeBox::hitTestPoint(gfx::Point p) const {
  const gfx::Point m = localToParent(p);
  const Map::Port port = map_.portAt(m);
  return !port.valid() || port.node != id_;
}
inline void NodeBox::mouseDown(const gfx::MouseEvent& e) { map_.boxPressed(*this, e); }
inline void NodeBox::mouseDrag(const gfx::MouseEvent& e) { map_.boxDragged(*this, e); }
inline void NodeBox::mouseUp(const gfx::MouseEvent& e) { map_.boxReleased(*this, e); }
inline void NodeBox::switchClicked() { map_.bypassClicked(*this); }
inline void NodeBox::contextMenu(const gfx::MouseEvent& e) { map_.boxMenu(*this, e); }
inline void NodeBox::settingMenu(SettingLine& line, const gfx::MouseEvent& e) {
  gfx::Component* on = e.eventComponent ? e.eventComponent : &line;
  map_.settingMenu(line, *on, e);
}

inline void MapContent::paint(gfx::Graphics& g) { map_.paintContent(g); }
inline bool MapContent::hitTestPoint(gfx::Point p) const {
  return map_.portAt(p).valid() || !map_.wireAt(p).empty();
}
inline void MapContent::mouseDown(const gfx::MouseEvent& e) { map_.contentPressed(e); }
inline void MapContent::mouseDrag(const gfx::MouseEvent& e) { map_.contentDragged(e); }
inline void MapContent::mouseUp(const gfx::MouseEvent& e) { map_.contentReleased(e); }
inline void MapContent::itemDropped(const gfx::DragSource& s, gfx::Point position) {
  map_.dropped(s.description, position);
}
inline void MapContent::itemDragMove(const gfx::DragSource&, gfx::Point position) { map_.dragOver(position); }
inline void MapContent::itemDragExit(const gfx::DragSource&) { map_.dragGone(); }
inline void MapContent::contextMenu(const gfx::MouseEvent& e) { map_.contentMenu(e); }

inline void Minimap::paint(gfx::Graphics& g) {
  const gfx::Rect r = localBounds();
  fillBox(g, r, ground());
  ui::outline(g, r, bone());
  const gfx::Rect span = map_.miniSpan();
  if (!(span.w > 0.0f) || !(span.h > 0.0f)) return;
  const float inner = 2.0f * kStackGap;
  const float k = std::min((r.w - 2.0f * inner) / span.w, (r.h - 2.0f * inner) / span.h);
  const float ox = inner + (r.w - 2.0f * inner - span.w * k) * 0.5f, oy = inner + (r.h - 2.0f * inner - span.h * k) * 0.5f;
  auto mini = [&](const gfx::Rect& m) { return gfx::Rect(ox + (m.x - span.x) * k, oy + (m.y - span.y) * k, m.w * k, m.h * k); };
  for (const auto& n : map_.nodes()) fillBox(g, mini(n.second->bounds()), n.second->selected() ? live() : dim());
  ui::outline(g, mini(map_.viewRect()), bone());
}
inline void Minimap::jump(gfx::Point p) {
  const gfx::Rect r = localBounds();
  const gfx::Rect span = map_.miniSpan();
  if (!(span.w > 0.0f) || !(span.h > 0.0f)) return;
  const float inner = 2.0f * kStackGap;
  const float k = std::min((r.w - 2.0f * inner) / span.w, (r.h - 2.0f * inner) / span.h);
  const float ox = inner + (r.w - 2.0f * inner - span.w * k) * 0.5f, oy = inner + (r.h - 2.0f * inner - span.h * k) * 0.5f;
  map_.centreOn({span.x + (p.x - ox) / k, span.y + (p.y - oy) / k});
  repaint();
}

/** The block list: a double click adds the row's block; a drag past kDragStart carries it to the map
 *  (MouseRouter::startDrag, "block:<type id>"). */
class BlockList : public gfx::ListBox {
public:
  std::function<std::string(int row)> typeOfRow;
  void mouseDown(const gfx::MouseEvent& e) override {
    pressRow_ = rowAt(e.position);
    started_ = false;
    gfx::ListBox::mouseDown(e);
  }
  void mouseDrag(const gfx::MouseEvent& e) override {
    if (started_ || pressRow_ < 0 || !typeOfRow) return;
    if (std::hypot(e.dragDistanceX(), e.dragDistanceY()) <= kDragStart) return;
    if (gfx::MouseRouter* r = gfx::routerFor(this)) {
      r->startDrag(kBlockDrag + typeOfRow(pressRow_), this, e.rootPosition);
      started_ = true;
    }
  }
  void mouseUp(const gfx::MouseEvent&) override {
    if (started_) setSelectedRow(-1, false);  // the product colour goes with the block onto the map
    started_ = false;
    pressRow_ = -1;
  }

private:
  int pressRow_ = -1;
  bool started_ = false;
};

/** The design-sized panel the ZoomFrame zooms: it paints the frame's chrome (the editor's paint function). */
class Panel : public gfx::Widget {
public:
  std::function<void(gfx::Graphics&)> painter;
  void paint(gfx::Graphics& g) override {
    if (painter) painter(g);
  }
};

/** The outer 1px bone frame, on the window's own edges (over the zoomed design, whose edges may fall up to half a unit
 *  inside them): one design unit thick at the window's zoom, never under a pixel. */
class FrameLine : public gfx::Widget {
public:
  float unit = 1.0f;
  FrameLine() { setInterceptsMouse(false); }
  void paint(gfx::Graphics& g) override {
    const gfx::Rect r = localBounds();
    const float t = std::max(1.0f, unit);
    g.setColour(bone());
    g.fillRect(gfx::Rect(r.x, r.y, r.w, t));
    g.fillRect(gfx::Rect(r.x, r.bottom() - t, r.w, t));
    g.fillRect(gfx::Rect(r.x, r.y, t, r.h));
    g.fillRect(gfx::Rect(r.right() - t, r.y, t, r.h));
  }
};

/** The Bench's window, zoomed as one piece (gfx::ZoomFrame): the quiet header (mark, name, the open file with its
 *  menu, the menu), a refusal line, the block list (and under it the extras area a private Bench registered), the map,
 *  the hint line. */
class Editor : public gfx::AudioProcessorEditor, public gfx::MouseListener {
public:
  explicit Editor(GsdfDsp& dsp)
      : dsp_(dsp), extras_(gsdf::benchExtras()), frame_(kDesignW, kDesignH, gfx::ZoomFrame::Fill), map_(dsp, fonts_) {
    setLookAndFeel(&look_);
    setFont(fonts_.word);
    mark_ = gfx::Drawable::parse(kMarkSvg);

    addChild(&frame_);
    addChild(&frameLine_);
    frame_.content().addChild(&panel_);
    frame_.onLayout = [this](float w, float h) { layout(w, h); };
    panel_.painter = [this](gfx::Graphics& g) { paintPanel(g); };

    file_.onClick = [this] { openFileMenu(); };
    menuButton_.onClick = [this] { openMainMenu(); };
    panel_.addChild(&file_);
    panel_.addChild(&menuButton_);

    std::vector<std::string> labels;
    for (const gsdf::BlockType* t : dsp_.blockTypes()) labels.push_back(spoken(t->label));
    blocks_.setItems(labels);
    blocks_.setRowHeight(kRowCtl);
    blocks_.onRowChosen = [this](int row) { addFromList(row); };
    blocks_.typeOfRow = [this](int row) {
      return row >= 0 && (size_t) row < dsp_.blockTypes().size() ? std::string(dsp_.blockTypes()[(size_t) row]->id)
                                                                 : std::string();
    };
    panel_.addChild(&blocks_);

    map_.onSelection = [this] {
      if (extras_ && attached_) extras_->update(view());
      repaint();
    };
    map_.onEdited = [this] {
      seen_ = dsp_.serial();
      panel_.repaint();
    };
    panel_.addChild(&map_);

    hints_ = {
        {&file_, [this](gfx::Point, gfx::Component*) {
           return Hint{"file", dsp_.isOpen() || !dsp_.path().empty() ? fileNameOf(dsp_.path()) : "none",
                       "open a chain, save it, or save a version beside it"};
         }},
        {&menuButton_,
         [](gfx::Point, gfx::Component*) { return Hint{"menu", GSDF_SDK_VERSION_STRING, "the bench and its version"}; }},
        {&blocks_, [this](gfx::Point p, gfx::Component*) {
           const int row = blocks_.rowAt(p);
           if (row < 0) return Hint{"blocks", "", "drag one onto the map, or double click it"};
           const gsdf::BlockType* t = dsp_.blockTypes()[(size_t) row];
           return Hint{spoken(t->label), "",
                       map_.selectedBlock().empty() ? "drag it onto the map, or double click to add it unwired"
                                                    : "drag it onto the map, or double click to add it after " +
                                                          spoken(map_.selectedBlock())};
         }},
        {&map_, [this](gfx::Point p, gfx::Component* source) { return map_.hintFor(source, p); }},
    };
    addMouseListener(this, true);

    if (extras_) panel_.addChild(&extrasArea_);
    layout(kDesignW, kDesignH);

    setSize(kDesignW, kDesignH);
    refresh();
    if (extras_) {
      extras_->attach(extrasArea_, view());
      attached_ = true;
    }
  }

  ~Editor() override {
    removeMouseListener(this);
    if (extras_ && attached_) extras_->detach();
  }

  void editorTick(double) override {
    dsp_.collect();
    if (dsp_.serial() != seen_) refresh();
  }

  void resized() override {
    frame_.setBounds(localBounds());
    frameLine_.setBounds(localBounds());
    frameLine_.unit = frame_.contentZoom();
  }

  bool keyPressed(const gfx::KeyPress& key) override { return map_.keyPressed(key); }

  /** Everything placed for a panel `w` x `h` in design units (the frame's logical size): the header across, the list
   *  at the left, the map taking the rest, the hint line at the bottom. */
  void layout(float w, float h) {
    panelW_ = w;
    panelH_ = h;
    panel_.setBounds({0.0f, 0.0f, w, h});
    const float mapW = w - kBlocksW - 2.0f, mapH = h - kMapTop - kHintH;
    // The left column: the list, and under it the extras area at its preferred height (the list shrinks; it keeps
    // at least one row), a bone line between.
    const float extrasH = extras_ ? std::max(0.0f, std::min(extras_->preferredHeight(), mapH - kRowCtl - 1.0f)) : 0.0f;
    // Each column's content starts a pixel past the bone line on its left, which it would otherwise paint over.
    blocks_.setBounds({1.0f, kMapTop, kBlocksW - 1.0f, extras_ ? mapH - extrasH - 1.0f : mapH});
    if (extras_) extrasArea_.setBounds({1.0f, kMapTop + mapH - extrasH, kBlocksW - 1.0f, extrasH});
    map_.setBounds({kBlocksW + 1.0f, kMapTop, mapW, mapH});
    const float fileW = 180.0f;  // Header.css .hd-preset: max-width 180px, the widest the file box is drawn
    menuButton_.setBounds({w - kGap - kCtlH, std::floor((kHeadH - kCtlH) * 0.5f), kCtlH, kCtlH});
    file_.setBounds({w - kGap - kCtlH - kGap - fileW, std::floor((kHeadH - kCtlH) * 0.5f), fileW, kCtlH});
    panel_.repaint();
  }
  float panelWidth() const { return panelW_; }
  float panelHeight() const { return panelH_; }

  // ── MouseListener: the hint line follows the pointer ──
  void mouseMove(const gfx::MouseEvent& e) override { hintFrom(e); }
  void mouseEnter(const gfx::MouseEvent& e) override { hintFrom(e); }
  void mouseDrag(const gfx::MouseEvent& e) override { hintFrom(e); }
  void mouseExit(const gfx::MouseEvent& e) override {
    if (e.eventComponent == hintSource_) {
      hintSource_ = nullptr;
      hintNow_ = nullptr;
      panel_.repaint();
    }
  }

  // ── What the tests reach ──
  Map& map() { return map_; }
  gfx::ZoomFrame& frame() { return frame_; }
  gfx::ListBox& blockListBox() { return blocks_; }
  HeaderButton& fileBox() { return file_; }
  /** The extras area, or null when no extras are registered. */
  gfx::Widget* extrasArea() { return extras_ ? &extrasArea_ : nullptr; }
  /** The selected block (the last one selected), or empty. */
  std::string selectedId() const { return map_.selectedBlock(); }
  /** What the footer says now: the hint of what is under the pointer, read afresh (a drag moves its value). */
  Hint hint() const { return hintNow_ ? hintNow_() : Hint(); }
  const Fonts& fonts() const { return fonts_; }
  const std::string& status() const { return status_; }

  /** Selects block `id` alone (empty: nothing). */
  void select(const std::string& id) {
    if (id.empty()) map_.clearSelection();
    else map_.selectOnly(id);
  }

private:
  void section(gfx::Graphics& g, const char* label, float x, float y, float w) {
    g.setColour(bone());
    const gfx::Rect r(x + kInset, y, w - 2.0f * kInset, kSecH);
    fonts_.word.drawIn(g, label, r, gfx::Justify::Left);
    const float after = r.x + fonts_.word.stringWidth(label) + kGap;
    fillBox(g, gfx::Rect(after, std::floor(r.centre().y), std::max(0.0f, r.right() - after), 1.0f), line());
  }

  void paintPanel(gfx::Graphics& g) {
    const gfx::Rect r(0.0f, 0.0f, panelW_, panelH_);
    fillBox(g, r, ground());
    // The header: mark, name; then the file and menu (children) on the right; a bone line under it.
    const float markY = std::floor((kHeadH - kMark) * 0.5f);
    mark_.draw(g, gfx::Rect(kInset, markY, kMark, kMark), bone());
    g.setColour(bone());
    fonts_.name.drawIn(g, "gsdf bench", gfx::Rect(kInset + kMark + kGap, 0.0f, kLabelW * 2.0f, kHeadH),
                       gfx::Justify::Left);
    fillBox(g, gfx::Rect(0.0f, kHeadH - 1.0f, r.w, 1.0f), bone());
    // The refusal line: the last refusal, else what the last save said.
    const std::string say = !dsp_.refusal().empty() ? "refused: " + dsp_.refusal() : status_;
    if (!say.empty()) {
      g.setColour(bone());
      fonts_.word.drawIn(g, say, gfx::Rect(kInset, kHeadH, r.w - 2.0f * kInset, kRefusalH), gfx::Justify::Left);
    }
    section(g, "blocks", 0.0f, kBodyTop, kBlocksW);
    section(g, "map", kBlocksW, kBodyTop, r.w - kBlocksW);
    if (!dsp_.isOpen()) {
      g.setColour(dim());
      fonts_.word.drawIn(g, "open a .gsdf from the file box, or drag a block in",
                         gfx::Rect(kBlocksW + kInset, kMapTop, map_.bounds().w - 2.0f * kInset, kRowCtl),
                         gfx::Justify::Left);
    }
    // The columns, split by a bone line (base.css .cols); a bone line over the extras area.
    const float bodyBottom = map_.bounds().bottom();
    fillBox(g, gfx::Rect(kBlocksW, kBodyTop, 1.0f, bodyBottom - kBodyTop), bone());
    if (extras_) fillBox(g, gfx::Rect(0.0f, extrasArea_.bounds().y - 1.0f, kBlocksW, 1.0f), bone());
    // The footer: a bone line, then `name · value  sentence` for what is under the pointer.
    fillBox(g, gfx::Rect(0.0f, bodyBottom, r.w, 1.0f), bone());
    const gfx::Rect foot(kInset, bodyBottom + 1.0f, r.w - 2.0f * kInset, kHintH - 1.0f);
    const Hint h = hint();
    if (h.title.empty()) {
      g.setColour(dim());
      fonts_.word.drawIn(g, "hover anything to see what it does", foot, gfx::Justify::Left);
      return;
    }
    float x = foot.x;
    g.setColour(bone());
    fonts_.word.drawIn(g, h.title, gfx::Rect(x, foot.y, foot.w, foot.h), gfx::Justify::Left);
    x += fonts_.word.stringWidth(h.title);
    if (!h.value.empty()) {
      const std::string sep = " \xC2\xB7 ";  // the style's "name · value"
      fonts_.word.drawIn(g, sep, gfx::Rect(x, foot.y, foot.right() - x, foot.h), gfx::Justify::Left);
      x += fonts_.word.stringWidth(sep);
      fonts_.num.drawIn(g, h.value, gfx::Rect(x, foot.y, foot.right() - x, foot.h), gfx::Justify::Left);
      x += fonts_.num.stringWidth(h.value);
    }
    x += 2.0f * kGap;
    g.setColour(dim());
    fonts_.word.drawIn(g, h.text, gfx::Rect(x, foot.y, std::max(0.0f, foot.right() - x), foot.h),
                       gfx::Justify::Left);
  }

  gsdf::BenchView view() const {
    gsdf::BenchView v;
    v.chainPath = dsp_.path();
    v.extrasPath = extrasPathOf(dsp_.path());
    v.selectedBlockId = map_.selectedBlock();
    return v;
  }

  // What is open changed (or this window just opened): the map from the model, the file box, the view when another
  // file or session came in.
  void refresh() {
    seen_ = dsp_.serial();
    map_.rebuild();
    file_.setText(dsp_.path().empty() ? (dsp_.isOpen() ? "unsaved chain" : "open a chain") : fileNameOf(dsp_.path()));
    if (dsp_.openings() != shownOpenings_ || !shown_) {
      map_.restoreView();
      if (extras_ && attached_ && dsp_.path() != shownPath_) extras_->update(view());
    }
    shown_ = true;
    shownPath_ = dsp_.path();
    shownOpenings_ = dsp_.openings();
    panel_.repaint();
  }

  void hintFrom(const gfx::MouseEvent& e) {
    for (gfx::Component* c = e.eventComponent; c; c = c->parent())
      for (const auto& h : hints_)
        if (h.first == c) {
          const gfx::Point p = c->rootToLocal(e.rootPosition);
          gfx::Component* source = e.eventComponent;
          hintNow_ = [f = h.second, p, source] { return f(p, source); };
          hintSource_ = e.eventComponent;
          panel_.repaint();
          return;
        }
  }

  void addFromList(int row) {
    if (row < 0 || (size_t) row >= dsp_.blockTypes().size()) return;
    map_.addFromList(dsp_.blockTypes()[(size_t) row]->id);
    blocks_.setSelectedRow(-1, false);  // the product colour stays on the selected block alone
  }

  void openFileMenu() {
    enum { kOpen = 1, kSave, kSaveAs };
    gfx::PopupMenu m;
    m.addItem(kOpen, "open\xE2\x80\xA6");
    m.addItem(kSave, "save", dsp_.isOpen() && !dsp_.path().empty());
    m.addItem(kSaveAs, "save as\xE2\x80\xA6", dsp_.isOpen());
    menu_.show(file_, m, file_.localBounds(), [this](int id) {
      const std::string folder = folderOf(dsp_.path());
      std::string why;
      // A save that wrote the chain but not the map says so in its own words.
      auto said = [&](bool ok, const std::string& name) {
        static const std::string kHalf = "the chain was saved";  // GsdfDsp::save / saveAs: the map was not
        return ok ? "saved " + name : why.compare(0, kHalf.size(), kHalf) == 0 ? why : "not saved: " + why;
      };
      if (id == kOpen) {
        const std::string path = gsdf::FileDialog::openFile("open a chain", chainFilters(), folder);
        if (!path.empty()) dsp_.openFile(path);
        status_.clear();
      } else if (id == kSave) {
        status_ = said(dsp_.save(&why), fileNameOf(dsp_.path()));
      } else if (id == kSaveAs) {
        const std::string path =
            gsdf::FileDialog::saveFile("save the chain as", chainFilters(), fileNameOf(dsp_.path()), folder);
        if (!path.empty()) status_ = said(dsp_.saveAs(path, &why), fileNameOf(path));
      }
      refresh();
    });
  }

  void openMainMenu() {
    gfx::PopupMenu m;
    m.addItem(1, std::string("gsdf bench ") + GSDF_SDK_VERSION_STRING, false);
    menu_.show(menuButton_, m, menuButton_.localBounds(), [](int) {});
  }

  GsdfDsp& dsp_;
  gsdf::BenchExtras* extras_;
  // Declared before the widgets, destroyed after them: they draw with it.
  Look look_;
  Fonts fonts_;
  gfx::Drawable mark_;
  gfx::ZoomFrame frame_;
  FrameLine frameLine_;
  Panel panel_;
  HeaderButton file_{HeaderButton::Kind::File}, menuButton_{HeaderButton::Kind::Menu};
  BlockList blocks_;
  Map map_;
  gfx::Widget extrasArea_;
  gfx::PopupMenuOverlay menu_;
  std::vector<std::pair<gfx::Component*, std::function<Hint(gfx::Point, gfx::Component*)>>> hints_;
  gfx::Component* hintSource_ = nullptr;  // the component the pointer is on
  std::function<Hint()> hintNow_;
  std::string status_, shownPath_;
  unsigned shownOpenings_ = 0;
  bool shown_ = false;
  unsigned seen_ = 0;
  bool attached_ = false;
  float panelW_ = kDesignW, panelH_ = kDesignH;
};

}  // namespace ui
}  // namespace bench

inline std::unique_ptr<gsdf::gfx::AudioProcessorEditor> GsdfDsp::createEditor(const gsdf::gfx::EditorHost&) {
  return std::unique_ptr<gsdf::gfx::AudioProcessorEditor>(new bench::ui::Editor(*this));
}

#include <gsdf/plugin.h>

static const gsdf::PluginDescriptor kDesc = [] {
  gsdf::PluginDescriptor d = {
      // The id is the Bench's identity to every host and session: never changed once shipped (frozen saved
      // identity). The version is the SDK's: the Bench is versioned with the SDK whose blocks it holds.
      "com.daftsins.gsdfbench", "GSDF Bench", "Daftsins", GSDF_SDK_VERSION_STRING,
      "Opens, plays, edits and saves a .gsdf chain of the SDK's blocks.",
      "",
      false,          // an effect
      nullptr, 0,     // no parameters: the chain's settings are not host parameters
      nullptr, 0,     // no factory presets
      "utility",      // the category hosts file it under
      nullptr, nullptr,  // license, email: none
      1, 2,           // mono and stereo; every block follows the channel count the host picks
  };
  // The window zooms as one piece in any shape (gfx::ZoomFrame::Fill): never so small that the smallest text the
  // Bench draws (kSmallestText) falls under the style's smallest step (kLegibleText).
  d.editorLimits = gsdf::zoomedEditorLimits((uint32_t) bench::ui::kDesignW, (uint32_t) bench::ui::kDesignH,
                                            bench::ui::kSmallestText, bench::ui::kLegibleText, /*keepAspect=*/false);
  return d;
}();

// The window opens at the design size.
#define GSDF_UI_WIDTH ((uint32_t) bench::ui::kDesignW)
#define GSDF_UI_HEIGHT ((uint32_t) bench::ui::kDesignH)

#include <gsdf/formats.h>  // CLAP, and every format this target is built as
