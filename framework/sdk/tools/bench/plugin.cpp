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
// inside it (gfx::ZoomCanvas). Every change to the map can be undone (Mod+Z) and redone (Mod+Shift+Z), 64 steps of
// gsdf::UndoHistory, a gesture one step and a fresh history for each file or session opened; O (and "tidy" in the
// right-click menu) lays the boxes out left to right along the signal as one step. The map's keys come from one
// gsdf::CommandManager table. Shift-click and a Shift-drag box add to the selection and Mod+A selects every block;
// Mod+C, Mod+X and Mod+V copy, cut and paste blocks (settings, bypass, the wires among them, their places in a leading
// comment) as format-2 text on the clipboard, into this Bench or another, with fresh ids; Mod+D duplicates the selection
// below itself, fed from the same places and silent until wired out. Each is one undo step and has a right-click item.
// N over the map (or "search blocks..." in the empty map's menu) opens a search box at the pointer: typing narrows the
// block types (those starting with the text first, then those containing it), Return adds the top match there as a drop
// would, Escape closes. Every command in the table has a right-click item (or the block's switch) as well as its key, so
// a host that keeps keys for itself loses nothing; the ctest bench_commands reads the table and checks each one.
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
#include <gsdf/commands.h>
#include <gsdf/dsp.h>
#include <gsdf/file_dialog.h>
#include <gsdf/json.h>
#include <gsdf/number_text.h>
#include <gsdf/path_io.h>
#include <gsdf/state_bag.h>
#include <gsdf/undo.h>
#include <gsdf/user_settings.h>
#include <gsdf/version.h>
#include <gsdf/gfx/clipboard.h>
#include <gsdf/gfx/containers.h>
#include <gsdf/gfx/font_match.h>
#include <gsdf/gfx/path.h>
#include <gsdf/gfx/selection.h>
#include <gsdf/gfx/plugin_editor.h>
#include <gsdf/gfx/popup_overlay.h>
#include <gsdf/gfx/svg.h>
#include <gsdf/gfx/system_font.h>
#include <gsdf/gfx/text_area.h>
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
// The first line of what Copy puts on the clipboard: a .gsdf comment (readChain skips it) holding each copied box's
// place relative to the selection's top-left, as {"<id>": [dx, dy], ...}. Paste reads it back; text with none is laid out.
constexpr const char* kClipTag = "// gsdf bench: ";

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
// A sticky note's smallest size: one box wide, and 2 * kRowCtl high -- a row's worth of grip beside the corner plus one
// line of text under it.
constexpr float kNoteMinW = kBoxW, kNoteMinH = 2.0f * kRowCtl;
// A new note is the size of a one-setting block's box (its title row, one setting and the gap under it).
constexpr float kNoteNewW = kBoxW;
constexpr float noteNewH() { return boxHeight(1, 1); }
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
/** A sticky note on the map: its words, and its box (top-left and size) in map units. Its id is `note`, else the first
 *  unused `note_2`, `note_3`... */
struct Note {
  std::string id, text;
  float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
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
      notes_.clear();
      view_ = bench::MapView();
      history_.reset(snapshot());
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
    notes_.clear();
    const gsdf::CommentedJson map = gsdf::parseCommentedJson(bag.getString(bench::kKeyMap));
    if (!map.ok || !readMap(map.root)) {
      view_ = bench::MapView();
      layOut();
    }
    live_.install(std::move(chain));
    history_.reset(snapshot());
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
    history_.reset(snapshot());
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
    StepScope step(*this, "add " + bench::spoken(t->label));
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
    StepScope step(*this, "insert " + bench::spoken(t->label));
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
    StepScope step(*this, "insert " + bench::spoken(t->label));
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
    StepScope step(*this, "wire");
    gsdf::ChainFile next = model_;
    if (!splice(next, id, in, from, to)) return false;
    return commit(next);
  }

  /** The wire `from` -> `oldTo` moved to end at `newTo` (empty: taken away), in one crossover. Empty when it plays;
   *  otherwise why not (the model and the sound unchanged). */
  std::string moveWireEnd(const std::string& from, const std::string& oldTo, const std::string& newTo) {
    StepScope step(*this, "rewire");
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
    StepScope step(*this, "wire");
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
    StepScope step(*this, "unwire");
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
    StepScope step(*this, "bypass");
    gsdf::ChainFile next = model_;
    gsdf::ChainBlock* b = bench::findBlock(next, id);
    if (!b || b->bypass == on) return false;
    b->bypass = on;
    return commit(next);
  }

  /** Removes block `id` and every wire into or out of it. */
  bool removeBlock(const std::string& id) {
    StepScope step(*this, "remove");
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

  // ── Copy, cut, paste and duplicate: each one undo step, one ChainFile edit through commit ──

  /** The blocks among `ids` (in and out and unknown ids skipped) and the wires whose two ends are both among them, as
   *  .gsdf text (chainText) under one comment line holding each box's place relative to the group's top-left (kClipTag).
   *  Empty when no block is left. */
  std::string copyText(const std::vector<std::string>& ids) const {
    gsdf::ChainFile sub;
    std::vector<std::string> kept;
    for (const gsdf::ChainBlock& b : model_.blocks)
      if (std::find(ids.begin(), ids.end(), b.id) != ids.end()) {
        sub.blocks.push_back(b);
        kept.push_back(b.id);
      }
    if (kept.empty()) return std::string();
    auto among = [&](const std::string& id) { return std::find(kept.begin(), kept.end(), id) != kept.end(); };
    for (const gsdf::ChainWire& w : model_.wires)
      if (among(bench::nodeOfEnd(w.from)) && among(bench::blockOfSink(w.to))) sub.wires.push_back(w);
    const bench::MapPoint corner = topLeftOf(kept);
    std::string places;
    for (const std::string& id : kept) {
      const bench::MapPoint p = nodePosition(id);
      places += std::string(places.empty() ? "" : ", ") + gsdf::detail::chainfile::quoted(id) + ": [" +
                gsdf::detail::chainfile::number(p.x - corner.x) + ", " + gsdf::detail::chainfile::number(p.y - corner.y) + "]";
    }
    return std::string(bench::kClipTag) + "{" + places + "}\n" + gsdf::chainText(sub, list_);
  }

  /** Pastes the blocks `text` holds (a .gsdf, with or without Copy's comment) with fresh ids, the wires among them
   *  renamed to match (wires to or from in and out are dropped); their boxes keep the places the comment gives, the
   *  group's top-left at `at`, else they are laid out from `at`. Returns the new ids. Text that is not blocks changes
   *  nothing and gives no ids: `why` (when given) is "can't paste: " and the reader's words, kept for the window too. */
  std::vector<std::string> paste(const std::string& text, bench::MapPoint at, std::string* why = nullptr) {
    if (why) why->clear();
    auto fail = [&](const std::string& words) {
      const std::string s = "can't paste: " + words;
      refuse(s);
      if (why) *why = s;
      return std::vector<std::string>();
    };
    if (text.find_first_not_of(" \t\r\n") == std::string::npos) return fail("there is no text");
    const gsdf::ChainRead r = gsdf::readChain(text, list_);
    if (!r.ok) return fail(r.error);
    if (r.file.blocks.empty()) return fail("there are no blocks in it");
    if (!std::isfinite(at.x) || !std::isfinite(at.y)) at = bench::MapPoint();
    StepScope step(*this, "paste");
    gsdf::ChainFile next = model_;
    std::map<std::string, std::string> fresh;  // the text's block id -> its id here
    std::vector<std::string> made;
    for (const gsdf::ChainBlock& b : r.file.blocks) {
      gsdf::ChainBlock c = b;
      c.id = freshId(next, b.id);
      fresh[b.id] = c.id;
      made.push_back(c.id);
      next.blocks.push_back(std::move(c));
    }
    std::vector<gsdf::ChainWire> inner;
    for (const gsdf::ChainWire& w : r.file.wires)
      if (fresh.count(bench::nodeOfEnd(w.from)) && fresh.count(bench::blockOfSink(w.to)))
        inner.push_back(gsdf::ChainWire{renamedEnd(w.from, fresh), renamedEnd(w.to, fresh)});
    next.wires.insert(next.wires.end(), inner.begin(), inner.end());
    if (!commit(next)) {
      if (why) *why = "can't paste: " + refusal_;
      return std::vector<std::string>();
    }
    std::map<std::string, bench::MapPoint> offset = placesIn(text);
    bool every = !offset.empty();
    for (const gsdf::ChainBlock& b : r.file.blocks) every = every && offset.count(b.id);
    if (every) {
      for (const gsdf::ChainBlock& b : r.file.blocks) {
        const bench::MapPoint d = offset[b.id];
        positions_[fresh[b.id]] = held(fresh[b.id], bench::MapPoint{at.x + d.x, at.y + d.y});
      }
    } else {
      // No places given: the pasted blocks alone laid out as columns, their top-left at `at`.
      gsdf::ChainFile group;
      for (const gsdf::ChainBlock& b : next.blocks)
        if (std::find(made.begin(), made.end(), b.id) != made.end()) group.blocks.push_back(b);
      group.wires = inner;
      const std::map<std::string, bench::MapPoint> laid = laidOutOf(group);
      float x = 1e30f, y = 1e30f;
      for (const std::string& id : made) x = std::min(x, laid.at(id).x), y = std::min(y, laid.at(id).y);
      for (const std::string& id : made)
        positions_[id] = held(id, bench::MapPoint{at.x + laid.at(id).x - x, at.y + laid.at(id).y - y});
    }
    placeMissing();
    return made;
  }

  /** Copies of the blocks among `ids` (in and out skipped), below the originals' bounding box, kPad under it: with the
   *  wires among the originals and every wire coming into an original from outside them (the same source, the same
   *  port). A wire from an original to outside is not copied, so the copies add no sound until they are wired out.
   *  Returns the new ids. */
  std::vector<std::string> duplicate(const std::vector<std::string>& ids) {
    std::vector<std::string> chosen;
    for (const gsdf::ChainBlock& b : model_.blocks)
      if (std::find(ids.begin(), ids.end(), b.id) != ids.end()) chosen.push_back(b.id);
    if (chosen.empty()) return chosen;
    StepScope step(*this, "duplicate");
    gsdf::ChainFile next = model_;
    std::map<std::string, std::string> fresh;
    std::vector<std::string> made;
    for (const std::string& id : chosen) {
      gsdf::ChainBlock c = *bench::findBlock(model_, id);
      c.id = freshId(next, id);
      fresh[id] = c.id;
      made.push_back(c.id);
      next.blocks.push_back(std::move(c));
    }
    for (const gsdf::ChainWire& w : model_.wires)
      if (fresh.count(bench::blockOfSink(w.to)))
        next.wires.push_back(gsdf::ChainWire{renamedEnd(w.from, fresh), renamedEnd(w.to, fresh)});
    if (!commit(next)) return std::vector<std::string>();
    // Below the originals' bounding box: each copy at its original's place, moved down by the box's height and kPad.
    float top = 1e30f, bottom = -1e30f;
    for (const std::string& id : chosen) {
      top = std::min(top, nodePosition(id).y);
      bottom = std::max(bottom, nodePosition(id).y + bench::nodeSize(model_, list_, id).y);
    }
    for (const std::string& id : chosen) {
      const bench::MapPoint p = nodePosition(id);
      positions_[fresh[id]] = held(fresh[id], bench::MapPoint{p.x, p.y + (bottom - top) + bench::ui::kPad});
    }
    placeMissing();
    return made;
  }

  /** Copies the blocks among `ids` to `text` (copyText) and removes them with their wires, as one step. Returns the ids
   *  removed (none, and `text` empty, when no block is among them). */
  std::vector<std::string> cut(const std::vector<std::string>& ids, std::string* text) {
    const std::string copied = copyText(ids);
    if (text) *text = copied;
    std::vector<std::string> gone;
    if (copied.empty()) return gone;
    StepScope step(*this, "cut");
    gsdf::ChainFile next = model_;
    for (size_t i = 0; i < next.blocks.size();) {
      if (std::find(ids.begin(), ids.end(), next.blocks[i].id) == ids.end()) {
        ++i;
        continue;
      }
      gone.push_back(next.blocks[i].id);
      next.blocks.erase(next.blocks.begin() + (long) i);
    }
    auto goneId = [&](const std::string& id) { return std::find(gone.begin(), gone.end(), id) != gone.end(); };
    std::vector<gsdf::ChainWire> kept;
    for (const gsdf::ChainWire& w : next.wires)
      if (!goneId(bench::nodeOfEnd(w.from)) && !goneId(bench::blockOfSink(w.to))) kept.push_back(w);
    next.wires = kept;
    if (!commit(next)) return std::vector<std::string>();
    for (const std::string& id : gone) positions_.erase(id);
    return gone;
  }

  /** Setting `row` of block `id`, clamped to its row: into the model and the newest graph's slot, no rebuild, so it is
   *  heard from the next audio block. */
  bool setSetting(const std::string& id, int row, float value) {
    StepScope step(*this, "setting");  // part of the open step when a bar's drag holds one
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
    StepScope step(*this, "move");
    positions_[id] = held(id, bench::MapPoint{x, y});
    dirty_.store(true, std::memory_order_release);
    return true;
  }
  // ── Sticky notes ─────────────────────────────────────────────────────────

  const std::vector<bench::Note>& notes() const { return notes_; }
  /** Adds an empty note of the new-note size with its top-left at `at` (held inside the map) as one step. Its id is
   *  `note`, else the first unused `note_2`, `note_3`... Returns the id; empty when `at` is not finite or nothing is
   *  open. */
  std::string addNote(bench::MapPoint at) {
    if (!open_ || !std::isfinite(at.x) || !std::isfinite(at.y)) return std::string();
    StepScope step(*this, "add note");
    bench::Note n;
    n.id = "note";
    for (int k = 2; findNote(n.id) >= 0; ++k) n.id = "note_" + std::to_string(k);
    n.w = bench::ui::kNoteNewW;
    n.h = bench::ui::noteNewH();
    notes_.push_back(n);
    heldNote(notes_.back(), at.x, at.y, n.w, n.h);
    dirty_.store(true, std::memory_order_release);
    return n.id;
  }
  /** Sets note `id`'s words as one step ("note text"). False for no such note. */
  bool setNoteText(const std::string& id, const std::string& text) {
    const long i = findNote(id);
    if (i < 0) return false;
    StepScope step(*this, "note text");
    notes_[(size_t) i].text = text;
    dirty_.store(true, std::memory_order_release);
    return true;
  }
  /** Moves and sizes note `id`: the size is at least the smallest, the box held inside the map. One step, "resize
   *  note" when the size changes, else "move note". False for no such note or a number that is not finite. */
  bool setNoteBounds(const std::string& id, float x, float y, float w, float h) {
    const long i = findNote(id);
    if (i < 0 || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(w) || !std::isfinite(h)) return false;
    bench::Note& n = notes_[(size_t) i];
    // Named by the size the note will have, not the size asked for: past a limit only the place may change.
    bench::Note held = n;
    heldNote(held, x, y, w, h);
    StepScope step(*this, held.w != n.w || held.h != n.h ? "resize note" : "move note");
    n = held;
    dirty_.store(true, std::memory_order_release);
    return true;
  }
  /** Removes note `id` as one step ("remove note"). False for no such note. */
  bool removeNote(const std::string& id) {
    const long i = findNote(id);
    if (i < 0) return false;
    StepScope step(*this, "remove note");
    notes_.erase(notes_.begin() + i);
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

  // ── Undo and redo ────────────────────────────────────────────────────────

  /** Opens a step: the edits until the matching endStep() are one undo step named `label`. Steps nest by depth; only
   *  the outermost takes the snapshot (the chain's text, a NUL byte, the map without its view) and names the step. */
  void beginStep(const std::string& label) {
    if (stepDepth_++ == 0) {
      stepBefore_ = snapshot();
      stepLabel_ = label;
    }
  }
  /** Closes a step. The one that brings the depth back to 0 pushes the snapshot taken at its beginning when the
   *  snapshot now differs, so a refused edit or a move to the same place leaves no step. */
  void endStep() {
    if (stepDepth_ == 0 || --stepDepth_ != 0) return;
    if (snapshot() != stepBefore_) history_.push(stepBefore_, stepLabel_);
    stepBefore_.clear();
  }
  /** Steps back one edit: the map and the sound together, crossed over like any edit. False (and nothing changes)
   *  with nothing to undo, while a step is open, or when the older graph cannot be built. */
  bool undo() {
    if (stepDepth_ > 0 || !history_.canUndo()) return false;
    const std::string now = snapshot();  // what redo returns to
    if (!restore(history_.peekUndo())) return false;
    history_.undo(now);
    return true;
  }
  /** Steps forward again, as undo() steps back. */
  bool redo() {
    if (stepDepth_ > 0 || !history_.canRedo()) return false;
    const std::string now = snapshot();  // what undo returns to
    if (!restore(history_.peekRedo())) return false;
    history_.redo(now);
    return true;
  }
  bool canUndo() const { return history_.canUndo(); }
  bool canRedo() const { return history_.canRedo(); }
  std::string undoLabel() const { return history_.undoLabel(); }
  std::string redoLabel() const { return history_.redoLabel(); }
  /** How many edits can be undone now. */
  size_t undoSteps() const { return history_.position(); }

  /** Every node placed afresh as layOut() does, as one undo step named "tidy". The view stays where it is. */
  void tidy() {
    if (!open_) return;
    StepScope step(*this, "tidy");
    positions_ = laidOut();
    dirty_.store(true, std::memory_order_release);
  }

  /** A step open for the scope of a block: beginStep now, endStep at the end. */
  struct StepScope {
    StepScope(GsdfDsp& d, const std::string& label) : dsp(d) { dsp.beginStep(label); }
    ~StepScope() { dsp.endStep(); }
    StepScope(const StepScope&) = delete;
    StepScope& operator=(const StepScope&) = delete;
    GsdfDsp& dsp;
  };

  /** The map as the companion's "map" section and the session's bench.map hold it (format 1). */
  std::string mapText(bool withView = true) const {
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
    if (!notes_.empty()) {
      s += ",\n  \"notes\": [";
      for (size_t i = 0; i < notes_.size(); ++i) {
        const bench::Note& n = notes_[i];
        s += std::string(i ? "," : "") + "\n    {\"id\": " + gsdf::JsonValue(n.id).toString() + ", \"x\": " +
             num(n.x) + ", \"y\": " + num(n.y) + ", \"w\": " + num(n.w) + ", \"h\": " + num(n.h) +
             ", \"text\": " + gsdf::JsonValue(n.text).toString() + "}";
      }
      s += "\n  ]";
    }
    if (withView && view_.saved)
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

  long findNote(const std::string& id) const {
    for (size_t i = 0; i < notes_.size(); ++i)
      if (notes_[i].id == id) return (long) i;
    return -1;
  }

  // Note `n` set to the box (x, y, w, h): at least the smallest size and at most the map, held inside the map.
  static void heldNote(bench::Note& n, float x, float y, float w, float h) {
    namespace ui = bench::ui;
    n.w = std::max(ui::kNoteMinW, std::min(w, ui::kMapExtent));
    n.h = std::max(ui::kNoteMinH, std::min(h, ui::kMapExtent));
    n.x = std::max(0.0f, std::min(x, ui::kMapExtent - n.w));
    n.y = std::max(0.0f, std::min(y, ui::kMapExtent - n.h));
  }

  // `want` for a block pasted or copied into `file`: itself when no block there has it (and it is not in or out), else
  // its name without a trailing _<number> with _2, _3... the first unused.
  static std::string freshId(const gsdf::ChainFile& file, const std::string& want) {
    auto free = [&](const std::string& id) { return id != "in" && id != "out" && !bench::findBlock(file, id); };
    if (free(want)) return want;
    std::string base = want;
    const size_t us = base.rfind('_');
    if (us != std::string::npos && us > 0 && us + 1 < base.size() &&
        base.find_first_not_of("0123456789", us + 1) == std::string::npos)
      base.resize(us);
    for (int k = 2;; ++k)
      if (free(base + "_" + std::to_string(k))) return base + "_" + std::to_string(k);
  }

  // A wire's end with its node renamed through `fresh` (the port after the dot kept); an end naming no key of it as it was.
  static std::string renamedEnd(const std::string& end, const std::map<std::string, std::string>& fresh) {
    const std::string node = bench::nodeOfEnd(end);
    const auto it = fresh.find(node);
    return it == fresh.end() ? end : it->second + end.substr(node.size());
  }

  // The top-left of the boxes of `ids`.
  bench::MapPoint topLeftOf(const std::vector<std::string>& ids) const {
    bench::MapPoint c{1e30f, 1e30f};
    for (const std::string& id : ids) c.x = std::min(c.x, nodePosition(id).x), c.y = std::min(c.y, nodePosition(id).y);
    return c;
  }

  // Copy's comment line in `text`: each block's place relative to the group's top-left; empty when there is none.
  static std::map<std::string, bench::MapPoint> placesIn(const std::string& text) {
    std::map<std::string, bench::MapPoint> out;
    const size_t tagLen = std::strlen(bench::kClipTag);
    for (size_t at = 0; at < text.size();) {
      size_t end = text.find('\n', at);
      if (end == std::string::npos) end = text.size();
      const size_t first = text.find_first_not_of(" \t", at);
      if (first != std::string::npos && first < end && text.compare(first, tagLen, bench::kClipTag) == 0) {
        const gsdf::CommentedJson j = gsdf::parseCommentedJson(text.substr(first + tagLen, end - first - tagLen));
        if (!j.ok || !j.root.isObject()) return out;
        for (const auto& m : j.root.members()) {
          const gsdf::JsonValue& v = m.second;
          if (!v.isArray() || v.size() != 2 || !v.at(0).isNumber() || !v.at(1).isNumber()) continue;
          const float dx = v.at(0).asFloat(), dy = v.at(1).asFloat();
          if (std::isfinite(dx) && std::isfinite(dy)) out[m.first] = bench::MapPoint{dx, dy};
        }
        return out;
      }
      at = end + 1;
    }
    return out;
  }

  std::map<std::string, bench::MapPoint> laidOut() const { return laidOutOf(model_); }

  // The same for any graph `file`: where its nodes go.
  std::map<std::string, bench::MapPoint> laidOutOf(const gsdf::ChainFile& file) const {
    namespace ui = bench::ui;
    // Columns: in 0; a block one past the furthest node wired into it (signal order sees every source first); out
    // one past the furthest block.
    std::map<std::string, int> column = {{"in", 0}};
    int last = 0;
    const std::vector<std::string> order = bench::signalOrder(file);
    std::vector<std::string> placed = {"in"};
    for (const std::string& id : order) {
      int c = 1;
      for (const gsdf::ChainWire& w : file.wires) {
        if (bench::blockOfSink(w.to) != id) continue;
        const auto from = column.find(bench::nodeOfEnd(w.from));
        if (from != column.end()) c = std::max(c, from->second + 1);
      }
      column[id] = c;
      last = std::max(last, c);
      placed.push_back(id);
    }
    // A block left out of the signal order (only a loop does that, which no graph the Bench holds has) goes in 1.
    for (const gsdf::ChainBlock& b : file.blocks)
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
      const bench::MapPoint size = bench::nodeSize(file, list_, id);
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
    view_ = bench::MapView();
    readPositions(map);
    readNotes(map);
    const gsdf::JsonValue& v = map["view"];
    if (v.isObject()) setMapView(v["zoom"].asFloat(), v["x"].asFloat(), v["y"].asFloat());
    return true;
  }

 // The notes of a map section: an entry that is not an object with a string text and finite numbers, or whose id is
  // taken, is skipped. A map with no "notes" has none.
  void readNotes(const gsdf::JsonValue& map) {
    notes_.clear();
    const gsdf::JsonValue& list = map["notes"];
    if (!list.isArray()) return;
    for (size_t i = 0; i < list.size(); ++i) {
      const gsdf::JsonValue& e = list.at(i);
      if (!e.isObject() || !e["text"].isString() || !e["id"].isString() || !e["x"].isNumber() ||
          !e["y"].isNumber() || !e["w"].isNumber() || !e["h"].isNumber())
        continue;
      bench::Note n;
      n.id = e["id"].asString();
      n.text = e["text"].asString();
      const float x = e["x"].asFloat(), y = e["y"].asFloat(), w = e["w"].asFloat(), h = e["h"].asFloat();
      if (n.id.empty() || findNote(n.id) >= 0 || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(w) ||
          !std::isfinite(h))
        continue;
      heldNote(n, x, y, w, h);
      notes_.push_back(n);
    }
  }

  // The positions of a map section's "nodes" for the nodes the graph has; nodes it lacks placed.
  void readPositions(const gsdf::JsonValue& map) {
    positions_.clear();
    for (const auto& m : map["nodes"].members()) {
      const gsdf::JsonValue& p = m.second;
      if (!hasNode(m.first) || !p["x"].isNumber() || !p["y"].isNumber()) continue;
      const float x = p["x"].asFloat(), y = p["y"].asFloat();
      if (std::isfinite(x) && std::isfinite(y)) positions_[m.first] = held(m.first, bench::MapPoint{x, y});
    }
    placeMissing();
  }

  // What an undo step holds: the chain's text, a NUL byte, the map without its view (the view is not an edit).
  std::string snapshot() const {
    std::string s = gsdf::chainText(model_, list_);
    s.push_back('\0');
    return s + mapText(false);
  }

  // Puts a snapshot back as commit installs an edit: the graph built and crossed over, the positions set, the view and
  // openings_ left alone. False (nothing changed) when its chain does not read or build.
  bool restore(const std::string& snap) {
    const size_t cut = snap.find('\0');
    if (cut == std::string::npos) return false;
    const gsdf::ChainRead r = gsdf::readChain(snap.substr(0, cut), list_);
    if (!r.ok) return false;
    std::string why;
    std::unique_ptr<gsdf::BlockChain> chain = gsdf::BlockChain::build(r.file, list_, &why);
    if (!chain) return false;
    model_ = r.file;
    open_ = true;
    refusal_.clear();
    const gsdf::CommentedJson map = gsdf::parseCommentedJson(snap.substr(cut + 1));
    if (map.ok) {
      readPositions(map.root);
      readNotes(map.root);
    } else {
      placeMissing();
      notes_.clear();
    }
    live_.install(std::move(chain));
    ++serial_;
    dirty_.store(true, std::memory_order_release);
    collect();
    return true;
  }

  // The open file's companion's map, else the graph laid out.
  void readCompanionMap() {
    std::vector<uint8_t> bytes;
    view_ = bench::MapView();
    notes_.clear();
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
  std::vector<bench::Note> notes_;                    // main thread: the owner's sticky notes, in the order made
  bench::MapView view_;
  gsdf::UndoHistory history_;  // main thread: 64 steps (UndoHistory's default)
  unsigned stepDepth_ = 0;
  std::string stepBefore_, stepLabel_;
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
    // A drag is one undo step: opened at the press, closed at the let-go, every move between is part of it.
    bar.onDragStart = [this] { bar.held = true; dsp_.beginStep("setting"); repaint(); };
    bar.onDragEnd = [this] { dsp_.endStep(); bar.held = false; repaint(); };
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
class NoteBox;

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

/** A sticky note's words while they are written: several lines over the note's inside (gfx::TextArea, where Return is a
 *  new line). The note's bottom-right grip square is not this field's: a press there is the note's. */
class NoteText : public gfx::TextArea {
public:
  bool hitTestPoint(gfx::Point p) const override {
    const gfx::Point q = localToParent(p);
    const gfx::Rect box = parent() ? parent()->localBounds() : gfx::Rect();
    return !(q.x >= box.w - kRowCtl && q.y >= box.h - kRowCtl);
  }
};

/** One sticky note on the map: a 1px dim outline (the product colour when selected), the owner's words as typed in the
 *  word font, a kPortW-square grip in the bottom-right corner. A press anywhere but the grip selects and moves it, the
 *  grip resizes it, a double click writes in it (the words are a NoteText over its inside until the focus leaves). */
class NoteBox : public gfx::Widget {
public:
  NoteBox(Map& map, std::string id) : map_(map), id_(std::move(id)) {
    setWantsKeyboardFocus(true);  // the map's keys reach the map from a pressed note
    area.setVisible(false);
    area.onFocusLost = [this](const std::string& t) { editEnded(t); };
    addChild(&area);
  }

  const std::string& id() const { return id_; }
  const std::string& text() const { return text_; }
  /** The words as the model has them; left alone while they are being written. */
  void setText(const std::string& t) {
    if (editing_ || t == text_) return;
    text_ = t;
    repaint();
  }
  bool editing() const { return editing_; }
  bool resizing() const { return resizing_; }

  void setSelected(bool s) {
    if (s == selected_) return;
    selected_ = s;
    repaint();
  }
  bool selected() const { return selected_; }

  /** The grip: a kRowCtl square on the corner (--row-ctl, as the ports' reach), in this note's coordinates. */
  gfx::Rect gripReach() const {
    const gfx::Rect r = localBounds();
    return gfx::Rect(r.w - kRowCtl, r.h - kRowCtl, kRowCtl, kRowCtl);
  }
  /** The words' box: the field's inside (kGap in from the edge; the field keeps its own padding), so the words do not
   *  move when the field opens. */
  gfx::Rect wordsBox() const {
    return localBounds().reduced(kGap).reduced(gfx::TextArea::kPadding, 4.0f);  // TextArea::innerBounds: 4 top and bottom
  }

  /** Opens the words for writing: the field over the inside, focused, the caret after the text. */
  void beginEdit() {
    if (editing_) return;
    editing_ = true;
    area.setText(text_);
    area.setVisible(true);
    if (gfx::MouseRouter* r = gfx::routerFor(&area)) r->setFocus(&area);
    repaint();
  }

  void resized() override { area.setBounds(localBounds().reduced(kGap)); }
  bool hitTestPoint(gfx::Point p) const override;
  bool keyPressed(const gfx::KeyPress& key) override {
    if (!editing_ || !key.is(gfx::KeyPress::Escape)) return false;
    // The focus to the note itself: the field loses it, which commits the words and closes the field.
    if (gfx::MouseRouter* r = gfx::routerFor(this)) r->setFocus(this);
    return true;
  }

  void paint(gfx::Graphics& g) override {
    const gfx::Rect r = localBounds();
    const gfx::Colour ink = selected_ ? live() : dim();
    fillBox(g, r, ground());
    ui::outline(g, r, ink);
    fillBox(g, gfx::Rect(r.w - kPortW, r.h - kPortW, kPortW, kPortW), ink);
    if (editing_) return;
    g.setColour(bone());
    font().drawWrapped(g, text_, wordsBox(), gfx::Justify::Left);
  }

  void mouseDown(const gfx::MouseEvent& e) override;
  void mouseDrag(const gfx::MouseEvent& e) override;
  void mouseUp(const gfx::MouseEvent& e) override;
  void contextMenu(const gfx::MouseEvent& e) override;

  NoteText area;
  gfx::ComponentDragger dragger;

private:
  void editEnded(const std::string& text);

  Map& map_;
  std::string id_, text_;
  bool selected_ = false, editing_ = false, resizing_ = false;
  gfx::Rect startBounds_;
  gfx::Point startRoot_;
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

/** The search field: a one-line gfx::TextEditor drawn with a bone outline whether it has the focus or not (the product
 *  colour is for the top match, not the caret's field). */
class SearchField : public gfx::TextEditor {
public:
  void paint(gfx::Graphics& g) override {
    gfx::TextEditor::paint(g);
    ui::outline(g, localBounds(), bone());
  }
};

/** The block search (N, or "search blocks…" in the map's menu): the field one kRowCtl row high and kBoxW wide, the
 *  matches under it one kRowCtl row each, the top one in the product colour. The Map decides which matches there are
 *  and how many fit; this draws them and tells which was picked. A child of the Map, in view coordinates. */
class SearchBox : public gfx::Widget {
public:
  /** One listed match: the block type's id and the words shown. */
  struct Row {
    std::string type, label;
  };

  SearchBox(const gfx::Font& font) : font_(font) {
    setWantsKeyboardFocus(true);  // a press on a row takes the focus from the field: it must not close the box first
    setVisible(false);
    addChild(&field);
  }

  SearchField field;
  /** A listed row was pressed, or Return was pressed over the top one. */
  std::function<void(const std::string& type)> onPick;
  /** Escape was pressed. */
  std::function<void()> onEscape;

  /** The rows listed under the field (as many as fit; the Map cut the list). */
  void setRows(std::vector<Row> rows) {
    rows_ = std::move(rows);
    repaint();
  }
  const std::vector<Row>& rows() const { return rows_; }
  /** Whether `c` is this box or inside it (the field, or the box itself holding the focus after a row's press). */
  bool owns(const gfx::Component* c) const {
    for (; c; c = c->parent())
      if (c == this) return true;
    return false;
  }

  void resized() override { field.setBounds({0.0f, 0.0f, localBounds().w, kRowCtl}); }
  bool hitTestPoint(gfx::Point p) const override { return localBounds().contains(p); }
  bool keyPressed(const gfx::KeyPress& key) override {
    // The field takes every letter first; Escape is the one key it leaves for whatever contains it.
    if (!key.is(gfx::KeyPress::Escape)) return false;
    if (onEscape) onEscape();
    return true;
  }
  void mouseDown(const gfx::MouseEvent& e) override {
    const int row = (int) std::floor((e.position.y - kRowCtl) / kRowCtl);
    if (e.position.y >= kRowCtl && row >= 0 && (size_t) row < rows_.size() && onPick) onPick(rows_[(size_t) row].type);
  }
  void paint(gfx::Graphics& g) override {
    const gfx::Rect r = localBounds();
    fillBox(g, r, ground());
    ui::outline(g, r, bone());
    for (size_t i = 0; i < rows_.size(); ++i) {
      g.setColour(i == 0 ? live() : bone());
      font_.drawIn(g, rows_[i].label, gfx::Rect(kGap, kRowCtl * (float) (i + 1), r.w - 2.0f * kGap, kRowCtl),
                   gfx::Justify::Left);
    }
  }

private:
  const gfx::Font& font_;
  std::vector<Row> rows_;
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

  Map(GsdfDsp& dsp, const Fonts& fonts) : dsp_(dsp), fonts_(fonts), content_(*this), search_(fonts.word) {
    content_.setBounds({0.0f, 0.0f, kMapExtent, kMapExtent});
    setContent(&content_);
    content_.setInterceptsMouse(true);  // on a port or a wire only (MapContent::hitTestPoint)
    addChild(&minimap_);                // over the content: the map's own corner
    addChild(&lasso_);                  // the selection box, over everything, never taking the mouse
    addChild(&search_);                 // the block search, over the selection box; hidden until N
    search_.field.onTextChange = [this](const std::string&) { searchChanged(); };
    search_.field.onReturn = [this](const std::string&) { searchReturned(); };
    search_.field.onFocusLost = [this](const std::string&) { searchFocusLost(); };
    search_.onPick = [this](const std::string& type) { searchPicked(type); };
    search_.onEscape = [this] { closeSearch(); };
    lasso_.onLassoChanged = [this](const gfx::Rect& area, bool) { lassoChanged(area); };
    clipSet = [](const std::string& text) { return gfx::Clipboard::setText(text); };
    clipGet = [](std::string* text) { return gfx::Clipboard::getText(text); };
    selection_.onChange = [this] { selectionChanged(); };
    registerCommands();
    onViewChanged = [this] {
      if (!fitting_) autoFit_ = false;  // the owner moved the view: it stays where they put it
      const gfx::Point tl = viewToContent({0.0f, 0.0f});
      dsp_.setMapView(zoom(), tl.x, tl.y);
    };
  }

  /** The map's commands, by id. The ids are never renumbered and later plans append to the end: a saved mapping
   *  names a command by its id (gsdf::CommandInfo::id). */
  enum Cmd {
    kUndo = 1, kRedo = 2, kTidy = 3, kMinimap = 4, kRemove = 5, kBypass = 6, kFitAll = 7,
    kSelectAll = 8, kCopy = 9, kCut = 10, kPaste = 11, kDuplicate = 12, kAddNote = 13, kSearch = 14
  };
  /** The map's keys and what they run: the one table the keyboard and the right-click menu both go through. */
  gsdf::CommandManager& commands() { return commands_; }
  /** A command run by id as a menu item runs it: its enabled state read afresh, then invoked. False: it cannot run now. */
  bool invokeCommand(int id) {
    enableCommands();
    return commands_.invoke(id);
  }
  /** The id of the menu item that runs command `cmd` (the block types are items 1..N): what a test looks for in an open
   *  menu to prove a command has a mouse way. */
  static constexpr int menuItemOf(int cmd) { return kCommandItem + cmd; }

  /** The clipboard the copy, cut and paste commands use: the system's by default; a test installs an in-memory pair so
   *  it never touches the owner's. */
  std::function<bool(const std::string&)> clipSet;
  std::function<bool(std::string*)> clipGet;

  /** The pointer is at `rootPos` (the window's coordinates): where a key's paste goes while it is over the map. */
  void pointerMoved(gfx::Point rootPos) {
    pointer_ = rootPos;
    const gfx::Point p = rootToLocal(rootPos);
    pointerOver_ = localBounds().contains(p);
  }

  // ── The block search (N) ──

  bool searchOpen() const { return searchOpen_; }
  SearchBox& searchBox() { return search_; }
  /** The typed text, and the ids of every block type it matches (the top one first), not cut to what fits. */
  std::string searchText() const { return search_.field.getText(); }
  const std::vector<std::string>& searchMatches() const { return searchMatches_; }
  /** Where the block goes, map units. */
  gfx::Point searchAt() const { return searchAt_; }

  /** The block types matching `text`, case-insensitively, on the spoken label or the id: those starting with it first,
   *  then those containing it, each group in block-list order. Empty text matches every type. */
  std::vector<std::string> matchBlocks(const std::string& text) const {
    const std::string want = spoken(text);  // lowercase, "_" as a space: "Tanh_Sat" finds "tanh saturator"
    std::vector<std::string> starts, contains;
    for (const gsdf::BlockType* t : dsp_.blockTypes()) {
      const std::string names[] = {spoken(t->label), spoken(t->id)};
      bool first = false, any = false;
      for (const std::string& n : names) {
        const size_t at = n.find(want);
        any = any || at != std::string::npos;
        first = first || at == 0;
      }
      if (first) starts.push_back(t->id);
      else if (any) contains.push_back(t->id);
    }
    starts.insert(starts.end(), contains.begin(), contains.end());
    return starts;
  }

  /** The search box opened with its field's top-left at `viewAt` (view units, moved to stay inside the map); a block
   *  chosen goes at `viewAt` too, as a drop there would. */
  void openSearch(gfx::Point viewAt) {
    if (!dsp_.isOpen()) return;
    searchAt_ = viewToContent(viewAt);
    searchView_ = viewAt;
    searchOpen_ = true;
    search_.field.setText("");
    searchChanged();
    search_.setVisible(true);
    if (gfx::MouseRouter* r = gfx::routerFor(this)) r->setFocus(&search_.field);
  }
  void closeSearch() {
    if (!searchOpen_) return;
    searchOpen_ = false;
    search_.setVisible(false);
    // The keys go back to the map; the field losing the focus finds the box already closed.
    if (gfx::MouseRouter* r = gfx::routerFor(this))
      if (search_.owns(r->focused())) r->setFocus(this);
    repaint();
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
    // The notes: a box each, under the node boxes (a new one goes to the back of the content's children).
    const std::vector<Note>& notes = dsp_.isOpen() ? dsp_.notes() : noNotes();
    for (auto it = noteBoxes_.begin(); it != noteBoxes_.end();) {
      const bool there = std::any_of(notes.begin(), notes.end(), [&](const Note& n) { return n.id == it->first; });
      if (there) {
        ++it;
      } else {
        content_.removeChild(it->second.get());
        it = noteBoxes_.erase(it);
      }
    }
    for (const Note& note : notes) {
      std::unique_ptr<NoteBox>& b = noteBoxes_[note.id];
      if (!b) {
        b.reset(new NoteBox(*this, note.id));
        content_.addChild(b.get());
        content_.moveChildToBack(b.get());
      }
      b->setText(note.text);
      if (!b->dragger.isDragging() && !b->resizing()) b->setBounds({note.x, note.y, note.w, note.h});
    }
    std::vector<std::string> kept;
    for (const std::string& key : selection_.items())
      if (isWireKey(key) ? hasWire(key) : isNoteKey(key) ? noteBoxes_.count(noteIdOf(key)) > 0 : nodes_.count(key) > 0)
        kept.push_back(key);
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
    for (const auto& n : noteBoxes_) a = a.united(n.second->bounds());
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
  NoteBox* noteBox(const std::string& id) {
    const auto it = noteBoxes_.find(id);
    return it == noteBoxes_.end() ? nullptr : it->second.get();
  }
  const std::map<std::string, std::unique_ptr<NoteBox>>& noteBoxes() const { return noteBoxes_; }
  /** A note's selection key: "note:<id>". */
  static std::string noteKey(const std::string& id) { return "note:" + id; }
  static bool isNoteKey(const std::string& key) { return key.compare(0, 5, "note:") == 0; }
  static std::string noteIdOf(const std::string& key) { return key.substr(5); }
  MapContent& mapContent() { return content_; }
  const gfx::SelectedItemSet<std::string>& selection() const { return selection_; }
  static std::string wireKey(const std::string& from, const std::string& to) { return "wire:" + from + ">" + to; }
  static bool isWireKey(const std::string& key) { return key.compare(0, 5, "wire:") == 0; }
  /** The last selected block, or empty (what a double click in the list inserts after). */
  std::string selectedBlock() const {
    for (auto it = selection_.items().rbegin(); it != selection_.items().rend(); ++it)
      if (!isWireKey(*it) && !isNoteKey(*it) && *it != "in" && *it != "out") return *it;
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

  void boxPressed(NodeBox& n, const gfx::MouseEvent& e) { pressed(n.id(), e); }
  void boxDragged(NodeBox& n, const gfx::MouseEvent& e) {
    if (!dragMoved(n.dragger, e)) return;
    spliceKey_ = spliceTarget(n, e);  // lit while held over it
    content_.repaint();               // the wires follow
  }
  void boxReleased(NodeBox& n, const gfx::MouseEvent& e) { moveEnded(n.id(), &n, e); }
  // A note is pressed, dragged and let go as a box is: they move together, past kDragStart.
  void notePressed(NoteBox& n, const gfx::MouseEvent& e) { pressed(noteKey(n.id()), e); }
  void noteDragged(NoteBox& n, const gfx::MouseEvent& e) {
    if (dragMoved(n.dragger, e)) content_.repaint();
  }
  void noteReleased(NoteBox& n, const gfx::MouseEvent& e) { moveEnded(noteKey(n.id()), nullptr, e); }
  /** The grip pressed: the note alone is selected (kept when it already is). */
  void noteGripPressed(NoteBox& n) {
    if (!selection_.isSelected(noteKey(n.id()))) selection_.selectOnly(noteKey(n.id()));
  }
  /** The grip let go: the note's size (and place) into the model, one step. */
  void noteResized(NoteBox& n) {
    const gfx::Rect b = n.bounds();
    dsp_.setNoteBounds(n.id(), b.x, b.y, b.w, b.h);
    edited();
  }
  /** A note's words written (its field lost the focus): into the model, one step. */
  void noteWritten(const std::string& id, const std::string& text) {
    dsp_.setNoteText(id, text);
    edited();
  }
  /** Adds a note with its top-left at `at` (map units) and selects it. */
  void addNoteAt(gfx::Point at) {
    const std::string id = dsp_.addNote(MapPoint{at.x, at.y});
    if (!id.empty()) selection_.selectOnly(noteKey(id));
    edited();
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
    const bool onlyNotes = std::all_of(keys.begin(), keys.end(), [](const std::string& k) { return isNoteKey(k); });
    GsdfDsp::StepScope step(dsp_, onlyNotes ? "remove note" : "remove");
    for (const std::string& key : keys)
      if (isNoteKey(key)) dsp_.removeNote(noteIdOf(key));
    for (const std::string& key : keys)
      if (isWireKey(key)) {
        const size_t arrow = key.find('>', 5);
        dsp_.disconnect(key.substr(5, arrow - 5), key.substr(arrow + 1));
      }
    for (const std::string& key : keys)
      if (!isWireKey(key) && !isNoteKey(key) && key != "in" && key != "out") dsp_.removeBlock(key);
    edited();
  }
  /** Mod+B: each selected block's bypass flipped. */
  void flipSelectedBypass() {
    GsdfDsp::StepScope step(dsp_, "bypass");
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

  // Shift and a drag on empty space draws a selection box instead of panning; what it touches joins the selection.
  void mouseDown(const gfx::MouseEvent& e) override {
    emptyDown_ = e.position;
    if (e.shiftDown) {
      lassoBase_ = selection_.items();
      lasso_.beginLasso(e.position, true);
      return;
    }
    ZoomCanvas::mouseDown(e);
  }
  void mouseDrag(const gfx::MouseEvent& e) override {
    if (lasso_.isActive()) lasso_.dragLasso(e.position);
    else ZoomCanvas::mouseDrag(e);
  }
  void mouseUp(const gfx::MouseEvent& e) override {
    if (lasso_.isActive()) {
      lasso_.endLasso();
      return;
    }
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
  /** A block (selected alone first when it is not selected already): bypass, copy, cut, duplicate and remove act on the
   *  whole selection, through the commands the keys run; in and out have nothing to change. */
  void boxMenu(NodeBox& n, const gfx::MouseEvent& e) {
    if (n.kind() != NodeKind::Block) return;
    if (!selection_.isSelected(n.id())) selection_.selectOnly(n.id());
    enableCommands();
    gfx::PopupMenu m;
    m.addItem(kCommandItem + kBypass, n.bypassed() ? "put back in the sound" : "bypass");
    m.addItem(kCommandItem + kCopy, "copy");
    m.addItem(kCommandItem + kCut, "cut");
    m.addItem(kCommandItem + kDuplicate, "duplicate");
    m.addSeparator();
    m.addItem(kCommandItem + kRemove, "remove");
    menu_.show(n, m, gfx::Rect(e.position.x, e.position.y, 1.0f, 1.0f), [this](int c) {
      if (c <= kCommandItem) return;
      enableCommands();
      commands_.invoke(c - kCommandItem);
    });
  }
  /** A note (selected alone first when it is not selected already): write in it, or remove it with the selection. */
  void noteMenu(NoteBox& n, const gfx::MouseEvent& e) {
    if (!selection_.isSelected(noteKey(n.id()))) selection_.selectOnly(noteKey(n.id()));
    enableCommands();
    gfx::PopupMenu m;
    m.addItem(1, "edit text");
    m.addSeparator();
    m.addItem(kCommandItem + kRemove, "remove");
    const std::string id = n.id();
    menu_.show(n, m, gfx::Rect(e.position.x, e.position.y, 1.0f, 1.0f), [this, id](int c) {
      if (c == 1) {
        if (NoteBox* b = noteBox(id)) b->beginEdit();
      } else if (c > kCommandItem) {
        enableCommands();
        commands_.invoke(c - kCommandItem);
      }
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
    // The command table first (a disabled command leaves its key to whatever comes next), then the canvas's own zoom
    // keys (= - 0).
    enableCommands();
    if (commands_.keyPressed(key)) return true;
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
      if (c == &search_) return Hint{"search", "", "type to find a block, return adds it, escape closes"};
      if (const SettingLine* l = dynamic_cast<const SettingLine*>(c)) return l->hint();
      if (c->parent() && dynamic_cast<const Switch*>(c)) {
        const NodeBox* n = dynamic_cast<const NodeBox*>(c->parent());
        if (n)
          return Hint{"bypass", n->bypassed() ? "off" : "on",
                      n->bypassed() ? "click to put " + spoken(n->id()) + " back in the sound"
                                    : "click to take " + spoken(n->id()) + " out of the sound"};
      }
      if (const NoteBox* note = dynamic_cast<const NoteBox*>(c)) {
        const std::string& t = note->text();
        return Hint{"note", t.substr(0, t.find('\n')),
                    "double click to write, drag to move, the corner resizes, delete removes"};
      }
      if (const NodeBox* n = dynamic_cast<const NodeBox*>(c)) {
        if (n->kind() == NodeKind::In) return Hint{"in", "", "the plugin's input: drag from a port to wire it"};
        if (n->kind() == NodeKind::Out) return Hint{"out", "", "the plugin's output: wire into it to hear it"};
        return Hint{spoken(n->id()), n->typeLabel() + (n->bypassed() ? ", bypassed" : ""),
                    "drag the title to move it or onto a wire, delete removes it, mod+b bypasses it, mod+c copies, mod+d duplicates"};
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
    return Hint{"map", z,
                "drag pans, shift drag selects, mod+wheel zooms, mod+1 fits, m the minimap, o tidies, n searches, "
                "right click adds"};
  }

private:
  static const std::vector<Note>& noDefaultNotes() {
    static const std::vector<Note> none;
    return none;
  }
  static const std::vector<Note>& noNotes() { return noDefaultNotes(); }

  // What moves with a selected key: a node's box or a note's, and the dragger that holds its start.
  struct Mover {
    gfx::Component* component = nullptr;
    gfx::ComponentDragger* dragger = nullptr;
  };
  Mover mover(const std::string& key) {
    if (isNoteKey(key)) {
      NoteBox* b = noteBox(noteIdOf(key));
      return b ? Mover{(gfx::Component*) b, &b->dragger} : Mover();
    }
    NodeBox* n = node(key);
    return n ? Mover{n, &n->dragger} : Mover();
  }
  // A box or a note pressed: it joins or becomes the selection, and everything selected is held to move together.
  void pressed(const std::string& key, const gfx::MouseEvent& e) {
    collapseOnUp_ = selection_.addToSelectionOnMouseDown(key, e.shiftDown);
    moved_ = false;
    for (const std::string& k : selection_.items()) {
      const Mover m = mover(k);
      if (m.component) m.dragger->startDraggingComponent(m.component, e);
    }
  }
  // The selection dragged with the pointer, once it is past kDragStart from `lead`'s press. False while it is not.
  bool dragMoved(gfx::ComponentDragger& lead, const gfx::MouseEvent& e) {
    if (!moved_ && lead.distanceFrom(e) <= kDragStart) return false;
    moved_ = true;
    for (const std::string& k : selection_.items()) {
      const Mover m = mover(k);
      if (m.component) m.dragger->dragComponent(m.component, e, gfx::Rect(0.0f, 0.0f, kMapExtent, kMapExtent));
    }
    return true;
  }
  // The press of `leadKey` let go. `lead` (a node box, else null) may splice into a wire. The boxes and notes moved and
  // a splice after them are one gesture, one undo step ("move note" when only notes moved).
  void moveEnded(const std::string& leadKey, NodeBox* lead, const gfx::MouseEvent& e) {
    const std::string splice = moved_ && lead ? spliceTarget(*lead, e) : std::string();
    const std::vector<std::string> keys = selection_.items();
    const bool onlyNotes = std::all_of(keys.begin(), keys.end(), [](const std::string& k) { return isNoteKey(k); });
    dsp_.beginStep(onlyNotes ? "move note" : "move");
    for (const std::string& key : keys) {
      const Mover m = mover(key);
      if (!m.component) continue;
      if (moved_) {
        const gfx::Rect b = m.component->bounds();
        if (isNoteKey(key)) dsp_.setNoteBounds(noteIdOf(key), b.x, b.y, b.w, b.h);
        else dsp_.setNodePosition(key, b.x, b.y);
      }
      m.dragger->endDrag();
    }
    if (collapseOnUp_) selection_.addToSelectionOnMouseUp(leadKey, e.shiftDown, moved_);
    moved_ = collapseOnUp_ = false;
    spliceKey_.clear();
    if (lead && !splice.empty()) {
      const size_t arrow = splice.find('>', 5);
      dsp_.spliceBetween(lead->id(), splice.substr(5, arrow - 5), splice.substr(arrow + 1));
    }
    dsp_.endStep();
    if (!splice.empty()) edited();
    content_.repaint();
  }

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
  // The empty map's menu at `at` in `on`: mapMenu(), its choice made with the title of an added block on `mapAt`.
  void addMenu(gfx::Component& on, gfx::Point at, gfx::Point mapAt) {
    menu_.show(on, mapMenu(), gfx::Rect(at.x, at.y, 1.0f, 1.0f), [this, mapAt](int c) { mapMenuChosen(c, mapAt); });
  }

  // The matches for the typed text, listed as many as fit under the field inside the map, the box kept inside it.
  void searchChanged() {
    searchMatches_ = matchBlocks(search_.field.getText());
    const gfx::Rect r = localBounds();
    const float x = std::max(0.0f, std::min(searchView_.x, r.w - kBoxW));
    const float y = std::max(0.0f, std::min(searchView_.y, r.h - kRowCtl));
    const int fit = std::max(0, (int) std::floor((r.h - y - kRowCtl) / kRowCtl));
    std::vector<SearchBox::Row> rows;
    for (size_t i = 0; i < searchMatches_.size() && (int) i < fit; ++i) {
      const gsdf::BlockType* t = typeOf(dsp_.blockTypes(), searchMatches_[i]);
      rows.push_back({searchMatches_[i], t ? spoken(t->label) : searchMatches_[i]});
    }
    search_.setRows(rows);
    search_.setBounds({x, y, kBoxW, kRowCtl * (float) (1 + rows.size())});
    repaint();
  }
  // Return: the top match is added where the box was opened and the box closes; with no match nothing happens.
  void searchReturned() {
    if (searchMatches_.empty()) return;
    searchPicked(searchMatches_.front());
  }
  void searchPicked(const std::string& type) {
    const gfx::Point at = searchAt_;
    closeSearch();
    addAt(type, at);
  }
  // The field lost the focus: to the box itself (a row was pressed, which picks it) it stays open, anywhere else it closes.
  void searchFocusLost() {
    if (!searchOpen_) return;
    if (gfx::MouseRouter* r = gfx::routerFor(this))
      if (search_.owns(r->focused())) return;
    closeSearch();
  }

  // The table's commands (see Cmd), each run by a key or an item of the menu.
  void registerCommands() {
    using gsdf::Shortcut;
    // Mod is KeyPress::ctrlDown: Cmd on macOS, Ctrl elsewhere.
    commands_.registerCommand({kUndo, "undo", "edit"}, {Shortcut::fromCharacter('z')});
    commands_.registerCommand({kRedo, "redo", "edit"}, {Shortcut::fromCharacter('z', true, true)});
    commands_.registerCommand({kTidy, "tidy", "edit"}, {Shortcut::fromCharacter('o', false)});
    // M: the minimap shown or hidden (FL Studio's Patcher: M).
    commands_.registerCommand({kMinimap, "minimap", "view"}, {Shortcut::fromCharacter('m', false)});
    commands_.registerCommand({kRemove, "remove", "edit"},
                              {Shortcut::fromKeyCode(gfx::KeyPress::Delete), Shortcut::fromKeyCode(gfx::KeyPress::Backspace)});
    commands_.registerCommand({kBypass, "bypass", "edit"}, {Shortcut::fromCharacter('b')});
    commands_.registerCommand({kFitAll, "fit all", "view"}, {Shortcut::fromCharacter('1')});
    commands_.registerCommand({kSelectAll, "select all", "edit"}, {Shortcut::fromCharacter('a')});
    commands_.registerCommand({kCopy, "copy", "edit"}, {Shortcut::fromCharacter('c')});
    commands_.registerCommand({kCut, "cut", "edit"}, {Shortcut::fromCharacter('x')});
    commands_.registerCommand({kPaste, "paste", "edit"}, {Shortcut::fromCharacter('v')});
    commands_.registerCommand({kDuplicate, "duplicate", "edit"}, {Shortcut::fromCharacter('d')});
    // A sticky note at the pointer: no key (the owner's REQ-43 names none), the menu's item.
    commands_.registerCommand({kAddNote, "add note", "edit"}, {});
    // N: the block search at the pointer (FL Studio's Patcher has none; N is the node editors' add key).
    commands_.registerCommand({kSearch, "search blocks", "edit"}, {Shortcut::fromCharacter('n', false)});
    commands_.onInvoke = [this](int id) { run(id); };
  }
  // What each command does; the edits end in edited(), as every edit made here does.
  void run(int id) {
    switch (id) {
      case kUndo: if (dsp_.undo()) edited(); break;
      case kRedo: if (dsp_.redo()) edited(); break;
      case kTidy: dsp_.tidy(); edited(); break;
      case kMinimap: showMinimap(!minimapShown()); break;
      case kRemove: removeSelected(); break;
      case kBypass: flipSelectedBypass(); break;
      case kFitAll: fitAll(); break;
      case kSelectAll: selectAllBlocks(); break;
      case kCopy: copySelected(); break;
      case kCut: cutSelected(); break;
      case kPaste: pasteAt(anchor()); break;
      case kDuplicate: duplicateSelected(); break;
      case kAddNote: addNoteAt(anchor()); break;
      case kSearch: openSearch(viewAnchor()); break;
      default: break;
    }
  }
  // Which commands can run now: undo and redo with history, tidy with a graph open, remove and bypass with a selection.
  void enableCommands() {
    commands_.setEnabled(kUndo, dsp_.canUndo());
    commands_.setEnabled(kRedo, dsp_.canRedo());
    commands_.setEnabled(kTidy, dsp_.isOpen());
    commands_.setEnabled(kAddNote, dsp_.isOpen());
    commands_.setEnabled(kSearch, dsp_.isOpen());
    commands_.setEnabled(kRemove, !selection_.isEmpty());
    commands_.setEnabled(kBypass, !selection_.isEmpty());
    commands_.setEnabled(kSelectAll, !dsp_.model().blocks.empty());
    const bool blocks = !selectedBlocks().empty();
    commands_.setEnabled(kCopy, blocks);
    commands_.setEnabled(kCut, blocks);
    commands_.setEnabled(kDuplicate, blocks);
    commands_.setEnabled(kPaste, true);  // whatever the clipboard holds is read when it is pressed, and refused if not blocks
  }

  // The selected blocks (not wires, not in or out), in selection order.
  std::vector<std::string> selectedBlocks() const {
    std::vector<std::string> v;
    for (const std::string& key : selection_.items())
      if (!isWireKey(key) && !isNoteKey(key) && key != "in" && key != "out") v.push_back(key);
    return v;
  }
  // Where a key's paste goes (map units): the pointer when it is over the map, else the view's centre.
  gfx::Point anchor() const { return viewToContent(viewAnchor()); }
  // ... in view units.
  gfx::Point viewAnchor() const {
    return pointerOver_ ? rootToLocal(pointer_) : gfx::Point{localBounds().w * 0.5f, localBounds().h * 0.5f};
  }
  void selectAllBlocks() {
    std::vector<std::string> all;
    for (const gsdf::ChainBlock& b : dsp_.model().blocks) all.push_back(b.id);
    selection_.setSelection(all);
  }
  void copySelected() {
    const std::string text = dsp_.copyText(selectedBlocks());
    if (!text.empty() && clipSet) clipSet(text);
  }
  void cutSelected() {
    std::string text;
    const std::vector<std::string> gone = dsp_.cut(selectedBlocks(), &text);
    if (gone.empty()) return;
    if (clipSet) clipSet(text);
    edited();
  }
  // The clipboard's blocks pasted with their top-left at `at` (map units); they become the selection.
  void pasteAt(gfx::Point at) {
    std::string text;
    if (!clipGet || !clipGet(&text)) text.clear();
    const std::vector<std::string> made = dsp_.paste(text, MapPoint{at.x, at.y});
    if (!made.empty()) selection_.setSelection(made);
    edited();
  }
  void duplicateSelected() {
    const std::vector<std::string> made = dsp_.duplicate(selectedBlocks());
    if (made.empty()) return;
    selection_.setSelection(made);
    edited();
  }
  // The selection box over `area` (view units): what it began with, and every node box it touches.
  void lassoChanged(const gfx::Rect& area) {
    const gfx::Point a = viewToContent({area.x, area.y}), b = viewToContent({area.right(), area.bottom()});
    const gfx::Rect box(a.x, a.y, b.x - a.x, b.y - a.y);
    std::vector<std::string> now = lassoBase_;
    for (const auto& n : nodes_)
      if (!box.intersection(n.second->bounds()).isEmpty() && std::find(now.begin(), now.end(), n.first) == now.end())
        now.push_back(n.first);
    for (const auto& n : noteBoxes_)
      if (!box.intersection(n.second->bounds()).isEmpty() && std::find(now.begin(), now.end(), noteKey(n.first)) == now.end())
        now.push_back(noteKey(n.first));
    selection_.setSelection(now);
  }

  /** The empty map's menu: add any block, then tidy, fit all and the minimap, then undo and redo (each naming its
   *  step, greyed when there is none). Block types are items 1..N, commands 1000 + Cmd: the block list has far
   *  fewer than 1000 types, so the ranges cannot meet. */
  gfx::PopupMenu mapMenu() const {
    gfx::PopupMenu m;
    const std::vector<const gsdf::BlockType*>& types = dsp_.blockTypes();
    for (size_t i = 0; i < types.size(); ++i) m.addItem((int) i + 1, "add " + spoken(types[i]->label));
    m.addItem(kCommandItem + kSearch, "search blocks\xE2\x80\xA6", dsp_.isOpen());
    m.addSeparator();
    m.addItem(kCommandItem + kTidy, "tidy", dsp_.isOpen());
    m.addItem(kCommandItem + kFitAll, "fit all");
    m.addItem(kCommandItem + kMinimap, minimapShown() ? "hide minimap" : "show minimap");
    m.addSeparator();
    m.addItem(kCommandItem + kAddNote, "add note", dsp_.isOpen());
    m.addItem(kCommandItem + kPaste, "paste");
    m.addItem(kCommandItem + kSelectAll, "select all", !dsp_.model().blocks.empty());
    m.addSeparator();
    m.addItem(kCommandItem + kUndo, dsp_.canUndo() ? "undo " + dsp_.undoLabel() : "undo", dsp_.canUndo());
    m.addItem(kCommandItem + kRedo, dsp_.canRedo() ? "redo " + dsp_.redoLabel() : "redo", dsp_.canRedo());
    return m;
  }
  /** `item` of mapMenu() chosen: a block type adds it on `mapAt` (map units), a command runs. */
  void mapMenuChosen(int item, gfx::Point mapAt) {
    const std::vector<const gsdf::BlockType*>& list = dsp_.blockTypes();
    if (item >= 1 && (size_t) item <= list.size()) {
      addAt(list[(size_t) item - 1]->id, mapAt);
    } else if (item == kCommandItem + kPaste) {
      pasteAt(mapAt);  // at the click, not the pointer
    } else if (item == kCommandItem + kAddNote) {
      addNoteAt(mapAt);  // its top-left at the click
    } else if (item == kCommandItem + kSearch) {
      openSearch(contentToView(mapAt));  // at the click
    } else if (item > kCommandItem) {
      enableCommands();
      commands_.invoke(item - kCommandItem);
    }
  }
  static constexpr int kCommandItem = 1000;  // the first item id of a command (the block types are 1..N)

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
    for (const auto& n : noteBoxes_) n.second->setSelected(selection_.isSelected(noteKey(n.first)));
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
  SearchBox search_;
  bool searchOpen_ = false;
  gfx::Point searchView_, searchAt_;   // where the box was opened: view units, and map units for the block
  std::vector<std::string> searchMatches_;
  std::map<std::string, std::unique_ptr<NodeBox>> nodes_;
  std::map<std::string, std::unique_ptr<NoteBox>> noteBoxes_;  // by note id, under the node boxes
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
  gsdf::CommandManager commands_;
  gfx::LassoComponent lasso_;
  std::vector<std::string> lassoBase_;  // the selection when the box began
  gfx::Point pointer_;                  // the pointer, in the window's coordinates
  bool pointerOver_ = false;            // ... and whether it is over this map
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

inline bool NoteBox::hitTestPoint(gfx::Point p) const {
  // A press where a node's port reaches over the note belongs to the wiring, as it does over a box.
  return !map_.portAt(localToParent(p)).valid();
}
inline void NoteBox::mouseDown(const gfx::MouseEvent& e) {
  if (gripReach().contains(e.position)) {
    resizing_ = true;
    startBounds_ = bounds();
    startRoot_ = e.rootPosition;
    map_.noteGripPressed(*this);
    return;
  }
  map_.notePressed(*this, e);
  if (e.clickCount >= 2) beginEdit();
}
inline void NoteBox::mouseDrag(const gfx::MouseEvent& e) {
  if (!resizing_) {
    map_.noteDragged(*this, e);
    return;
  }
  // The pointer's travel in the map's units (the parent's, which carry the zoom), as ComponentDragger measures it.
  const gfx::Point from = parent()->rootToLocal(startRoot_), to = parent()->rootToLocal(e.rootPosition);
  setBounds({startBounds_.x, startBounds_.y, std::max(ui::kNoteMinW, startBounds_.w + to.x - from.x),
             std::max(ui::kNoteMinH, startBounds_.h + to.y - from.y)});
}
inline void NoteBox::mouseUp(const gfx::MouseEvent& e) {
  if (!resizing_) {
    map_.noteReleased(*this, e);
    return;
  }
  resizing_ = false;
  map_.noteResized(*this);
}
inline void NoteBox::contextMenu(const gfx::MouseEvent& e) { map_.noteMenu(*this, e); }
inline void NoteBox::editEnded(const std::string& text) {
  editing_ = false;
  area.setVisible(false);
  repaint();
  map_.noteWritten(id_, text);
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
  for (const auto& n : map_.noteBoxes()) fillBox(g, mini(n.second->bounds()), n.second->selected() ? live() : dim());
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
  void mouseMove(const gfx::MouseEvent& e) override { map_.pointerMoved(e.rootPosition); hintFrom(e); }
  void mouseEnter(const gfx::MouseEvent& e) override { map_.pointerMoved(e.rootPosition); hintFrom(e); }
  void mouseDrag(const gfx::MouseEvent& e) override { map_.pointerMoved(e.rootPosition); hintFrom(e); }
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
