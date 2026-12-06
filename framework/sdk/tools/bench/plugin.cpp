// SPDX-License-Identifier: Apache-2.0
// GSDF Bench: the one effect plugin that opens, plays, edits and saves a .gsdf chain, written as one plugin.cpp on the
// SDK's own blocks (<gsdf/blocks.h>), chain file (<gsdf/chain_file.h>) and running chain (<gsdf/block_chain.h>).
//
// With nothing open it passes its input through untouched, bit for bit. Open a .gsdf and it plays the file's chain:
// every block from the block list, a parallel's wet chain beside it, the sidechain key delayed to line up with each
// keyed block. A setting moved in the window is written to the playing chain's slot and heard from the next audio
// block; a block moved, added or removed rebuilds the chain on the main thread and hands it to the audio thread
// (gsdf::LiveChain), warmed for its latency and crossed over in 10 ms, with nothing allocated, locked or opened on
// the audio thread. A file the Bench cannot play is refused with the reader's own words and the old chain plays on.
// Save writes the chain back over the file; Save As writes a version beside it and carries the companion
// <name>.extras.json along byte for byte. The Bench never edits that companion.
//
// The chain's settings are not host parameters: the Bench has none, so the host keeps no automation lanes for a
// chain that changes shape. The session carries the chain as text (bench.chain), its file (bench.path) and the
// state's format (bench.format).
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
#include <gsdf/number_text.h>
#include <gsdf/path_io.h>
#include <gsdf/state_bag.h>
#include <gsdf/user_settings.h>
#include <gsdf/version.h>
#include <gsdf/gfx/containers.h>
#include <gsdf/gfx/font_match.h>
#include <gsdf/gfx/plugin_editor.h>
#include <gsdf/gfx/popup_overlay.h>
#include <gsdf/gfx/svg.h>
#include <gsdf/gfx/system_font.h>
#include <gsdf/gfx/value_box.h>

namespace bench {

// The session's own keys, frozen from the first build (a saved session carries them).
constexpr const char* kKeyFormat = "bench.format";
constexpr const char* kKeyChain = "bench.chain";
constexpr const char* kKeyPath = "bench.path";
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

/** Where a block sits: the level holding it, its index there, and the id of the block whose wet chain that level is
 *  (empty: the main chain). */
struct Place {
  std::vector<gsdf::ChainBlock>* level = nullptr;
  size_t index = 0;
  std::string parent;
};

inline bool locate(std::vector<gsdf::ChainBlock>& level, const std::string& id, const std::string& parent,
                   Place& out) {
  for (size_t i = 0; i < level.size(); ++i) {
    if (level[i].id == id) {
      out.level = &level;
      out.index = i;
      out.parent = parent;
      return true;
    }
    if (locate(level[i].wet, id, level[i].id, out)) return true;
  }
  return false;
}

inline gsdf::ChainBlock* findBlock(std::vector<gsdf::ChainBlock>& level, const std::string& id) {
  Place p;
  return locate(level, id, std::string(), p) ? &(*p.level)[p.index] : nullptr;
}

inline bool idUsed(const std::vector<gsdf::ChainBlock>& level, const std::string& id) {
  for (const gsdf::ChainBlock& b : level)
    if (b.id == id || idUsed(b.wet, id)) return true;
  return false;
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
  }

  /** The session's chain, rebuilt and installed (before activate it is adopted with no crossover). A session with no
   *  chain returns the Bench to nothing open; one it cannot read is refused and what plays stays. */
  void loadState(const gsdf::StateBag& bag) {
    const int64_t format = bag.getInt(bench::kKeyFormat, 0);
    if (format > bench::kStateFormat) {
      refuse("the session was saved by a newer Bench (session format " + std::to_string(format) + ", this one reads " +
             std::to_string(bench::kStateFormat) + ")");
      return;
    }
    const std::string text = bag.getString(bench::kKeyChain);
    if (text.empty()) {
      if (open_) live_.install(gsdf::BlockChain::build(gsdf::ChainFile(), list_));
      model_ = gsdf::ChainFile();
      open_ = false;
      path_ = bag.getString(bench::kKeyPath);
      refusal_.clear();
      ++serial_;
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
    path_ = bag.getString(bench::kKeyPath);
    open_ = true;
    refusal_.clear();
    live_.install(std::move(chain));
    ++serial_;
    collect();
  }

  // ── Main thread: what the window and the tests call ──────────────────────

  /** The file hook (clap_wrapper.h sendFile): purpose "chain" opens `path`; an empty path (cancelled) does nothing. */
  void loadFile(const char* purpose, const char* path) {
    if (!purpose || !path || !path[0] || std::strcmp(purpose, "chain") != 0) return;
    openFile(path);
  }

  /** Opens the .gsdf at `path` and plays it. Empty when it plays; otherwise the reader's words, kept for the window,
   *  and the model, the chain and the sound are what they were. */
  std::string openFile(const std::string& path) {
    if (path.empty()) return std::string();
    const gsdf::ChainRead r = gsdf::readChainFile(path, list_);
    if (!r.ok) return refuse(bench::fileNameOf(path) + ", " + r.error);
    std::string why;
    std::unique_ptr<gsdf::BlockChain> chain = gsdf::BlockChain::build(r.file, list_, &why);
    if (!chain) return refuse(bench::fileNameOf(path) + ", " + why);
    model_ = r.file;
    path_ = path;
    open_ = true;
    refusal_.clear();
    live_.install(std::move(chain));
    ++serial_;
    dirty_.store(true, std::memory_order_release);
    collect();
    return std::string();
  }

  /** Adds a block of `type` at `index` of the main chain (`parentId` empty) or of the wet chain of `parentId`, at its
   *  row defaults. Its id is the type's, else the type's with _2, _3... the first unused. Returns the id, or empty
   *  when the type, the parent or the chain is refused. */
  std::string addBlock(const std::string& type, const std::string& parentId, size_t index) {
    const gsdf::BlockType* t = bench::typeOf(list_, type);
    if (!t) return std::string();
    gsdf::ChainFile next = model_;
    std::vector<gsdf::ChainBlock>* level = &next.chain;
    if (!parentId.empty()) {
      gsdf::ChainBlock* parent = bench::findBlock(next.chain, parentId);
      const gsdf::BlockType* pt = parent ? bench::typeOf(list_, parent->block) : nullptr;
      if (!pt || !pt->holdsWetChain) return std::string();
      level = &parent->wet;
    }
    std::string id = t->id;
    for (int k = 2; bench::idUsed(next.chain, id); ++k) id = std::string(t->id) + "_" + std::to_string(k);
    gsdf::ChainBlock b;
    b.id = id;
    b.block = t->id;
    for (int r = 0; r < t->numSettings; ++r) b.settings.push_back(t->settings[r].defaultValue);
    level->insert(level->begin() + (long) std::min(index, level->size()), std::move(b));
    return commit(next) ? id : std::string();
  }

  /** Moves block `id` to `index` of its own level (the main chain or the wet chain holding it). False when there is
   *  no such block or it is already there. */
  bool moveBlock(const std::string& id, size_t index) {
    gsdf::ChainFile next = model_;
    bench::Place at;
    if (!bench::locate(next.chain, id, std::string(), at)) return false;
    const size_t to = std::min(index, at.level->size() - 1);
    if (to == at.index) return false;
    gsdf::ChainBlock b = std::move((*at.level)[at.index]);
    at.level->erase(at.level->begin() + (long) at.index);
    at.level->insert(at.level->begin() + (long) to, std::move(b));
    return commit(next);
  }

  /** Removes block `id`, and the wet chain it holds. */
  bool removeBlock(const std::string& id) {
    gsdf::ChainFile next = model_;
    bench::Place at;
    if (!bench::locate(next.chain, id, std::string(), at)) return false;
    at.level->erase(at.level->begin() + (long) at.index);
    return commit(next);
  }

  /** Setting `row` of block `id`, clamped to its row: into the model and the newest chain's slot, no rebuild, so it is
   *  heard from the next audio block. */
  bool setSetting(const std::string& id, int row, float value) {
    gsdf::ChainBlock* b = bench::findBlock(model_.chain, id);
    const gsdf::BlockType* t = b ? bench::typeOf(list_, b->block) : nullptr;
    if (!t || row < 0 || row >= t->numSettings || !(value == value)) return false;
    const float v = gsdf::blocks::detail::clampToRow(value, t->settings[row]);
    b->settings[(size_t) row] = v;
    if (gsdf::BlockChain* playing = live_.latest()) playing->setSetting(id, row, v);
    dirty_.store(true, std::memory_order_release);
    return true;
  }

  /** Writes the chain over the open file. The companion .extras.json is left alone. */
  bool save(std::string* why = nullptr) {
    if (path_.empty()) {
      if (why) *why = "no file to save into yet: use save as";
      return false;
    }
    return gsdf::writeChainFile(path_, model_, list_, why);
  }

  /** Writes the chain to `path` and makes it the open file. The open file's companion <name>.extras.json, when it
   *  exists, is copied byte for byte to the new one's, through a temporary and a rename. A folder that is not there is
   *  refused and nothing is written. */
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
    std::vector<uint8_t> notes;
    const bool carry = !oldExtras.empty() && oldExtras != newExtras && bench::readBytes(oldExtras, notes);
    path_ = path;
    ++serial_;
    dirty_.store(true, std::memory_order_release);
    if (carry && !gsdf::detail::writeFileAtomically(newExtras, notes)) {
      if (why) *why = "the chain was saved, but its notes could not be copied to " + newExtras;
      return false;
    }
    return true;
  }

  /** Frees every chain the audio thread has let go of. Returns how many. */
  int collect() {
    int freed = 0;
    while (live_.collect() > 0) ++freed;
    return freed;
  }

  bool isOpen() const { return open_; }
  const gsdf::ChainFile& model() const { return model_; }
  const std::string& path() const { return path_; }
  /** The last file or session refused, in the reader's words; empty after one that played. */
  const std::string& refusal() const { return refusal_; }
  /** Moves on every change of what is open or of the chain's shape (not on a setting): the window redraws from it. */
  unsigned serial() const { return serial_; }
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

  // The edited copy becomes the model once its chain is built; the chain is installed and crosses over.
  bool commit(const gsdf::ChainFile& next) {
    std::string why;
    std::unique_ptr<gsdf::BlockChain> chain = gsdf::BlockChain::build(next, list_, &why);
    if (!chain) {
      refuse(why);
      return false;
    }
    model_ = next;
    open_ = true;
    live_.install(std::move(chain));
    ++serial_;
    dirty_.store(true, std::memory_order_release);
    collect();
    return true;
  }

  std::string refuse(const std::string& why) {
    refusal_ = why;
    ++serial_;
    return refusal_;
  }

  const std::vector<const gsdf::BlockType*> list_;
  gsdf::LiveChain live_;
  gsdf::ChainFile model_;  // main thread: what the window shows and saving writes
  std::string path_, refusal_;
  unsigned serial_ = 0;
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

// tokens.css sizes, in logical pixels.
constexpr float kHeadH = 32.0f;   // --row-head: the quiet header
constexpr float kHintH = 22.0f;   // --row-hint: the footer hint line
constexpr float kSecH = 22.0f;    // --row-sec: a section label and its rule
constexpr float kRowCtl = 18.0f;  // --row-ctl: a bar row, a list row
constexpr float kCtlH = 20.0f;    // --ctl-h: buttons, the file box
constexpr float kBarH = 12.0f;    // --bar-h: a bar's outlined box
constexpr float kNodeH = 18.0f;   // --node-h: a patch node
constexpr float kPortW = 6.0f, kPortH = 4.0f;  // --port: a node's outlet tab, 6x4
constexpr float kInset = 10.0f;   // --space-3: content inset under a section label
constexpr float kGap = 6.0f;      // --space-2: between a label, its bar and its value
constexpr float kStackGap = 4.0f; // --space-1: between rows of a stack
constexpr float kMark = 15.0f;    // Header.css .hd-mark svg: 15px
constexpr float kTextMd = 11.0f, kTextSm = 10.0f, kTextName = 13.0f;  // --text-md, --text-sm, --text-name
constexpr float kIcon = 10.0f;    // --icon: pixel icons are 10 px

// The columns and the chain's row pitch, from gsdf::gfx::GenericEditor's row metrics (plugin_editor.h): kLabelWidth
// (108) is a node's and a list label's width, kPadding (12) the margin, kRowHeight (34) the pitch of a chain node
// (a kNodeH node, its outlet and the wire to the next), and a settings row is a GenericEditor row: its starting width
// 360 = kPadding + kLabelWidth + bar + kPadding + kValueWidth + kPadding.
constexpr float kLabelW = gfx::GenericEditor::kLabelWidth;
constexpr float kPad = gfx::GenericEditor::kPadding;
constexpr float kPitch = gfx::GenericEditor::kRowHeight;
constexpr float kValueW = gfx::GenericEditor::kValueWidth;
constexpr float kBlocksW = kPad + kLabelW + kPad;                      // 132: the block list
constexpr float kColStep = kLabelW + 2.0f * kPad;                       // 132: a chain column and its gutter
constexpr float kChainW = kPad + 2.0f * kColStep;                       // 276: the main chain and one wet chain
constexpr float kSettingsW = 360.0f;                                    // GenericEditor's starting width
constexpr int kChainRows = 6;  // GSDF Test's four blocks and two more before the chain scrolls
constexpr float kChainViewH = kPad + kChainRows * kPitch;               // 216
constexpr float kRefusalH = kRowCtl;                                    // one line under the header
constexpr float kBodyH = kSecH + kChainViewH + kPad + kCtlH + kPad;     // 282: section, chain, remove button
constexpr float kWidth = kBlocksW + kChainW + kSettingsW;               // 768
constexpr float kHeight = kHeadH + kRefusalH + kBodyH + kHintH;         // 354
// A press becomes a drag past gsdf::gfx::AnimatedPosition's dragThreshold (animated_position.h, 8 px).
constexpr float kDragStart = 8.0f;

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
  gfx::Font word, name, num;
  Fonts() {
    std::shared_ptr<gfx::Typeface> face = gfx::systemTypeface();
    word = gfx::Font(face, kTextMd);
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

/** One setting of the selected block: its label, a bar for the amount and a number box with the unit. */
class SettingRow : public gfx::Widget {
public:
  SettingRow(GsdfDsp& dsp, std::string blockId, const gsdf::ParamInfo& row, int index, float value,
             const gfx::Font& num)
      : dsp_(dsp), id_(std::move(blockId)), row_(row), index_(index), value_(value) {
    setInterceptsMouse(true);
    bar.setDefaultValue((float) gsdf::toNormalisedValue(row_, row_.defaultValue));
    bar.setValue((float) gsdf::toNormalisedValue(row_, value), false);
    bar.setWheelMode(gfx::WheelMode::Always);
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

  void resized() override {
    const gfx::Rect r = localBounds();
    bar.setBounds({kPad + kLabelW, 0.0f, r.w - 3.0f * kPad - kLabelW - kValueW, r.h});
    box.setBounds({r.w - kPad - kValueW, 0.0f, kValueW, r.h});
    showValue();  // the digits follow the bar's width
  }
  void paint(gfx::Graphics& g) override {
    g.setColour(bar.hot() ? live() : bone());
    font().drawIn(g, spoken(row_.label), gfx::Rect(kPad, 0.0f, kLabelW, localBounds().h), gfx::Justify::Left);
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
  std::string id_;
  gsdf::ParamInfo row_;
  int index_;
  float value_;
};

/** The chain as a patch: a node per block (a 1px bone box, its lowercase name, an outlet tab), a curved wire to the
 *  next, a parallel's wet chain one column to its right on its own wires. Click selects; a drag moves a block within
 *  its own level, the node and the slot it would land in drawn in the product colour. */
class ChainView : public gfx::Widget {
public:
  struct Node {
    std::string id, parent;  // parent: the block whose wet chain holds it; empty on the main chain
    std::string label;       // its spoken id
    std::string typeLabel;   // its type, spoken
    int column = 0, row = 0;
    int levelRow = 0;        // the row of its level's first node
    size_t index = 0, levelSize = 0;
    bool slot = false;       // an empty wet chain's place, which a block can be added into
    bool wet = false;        // holds a wet chain
  };

  std::function<void(const std::string& id, const std::string& parent)> onSelect;
  std::function<void(const std::string& id, size_t index)> onMove;

  void setChain(const gsdf::ChainFile& file, const std::vector<const gsdf::BlockType*>& list) {
    nodes_.clear();
    rows_ = 0;
    lay(file.chain, std::string(), 0, 0, list);
    clampScroll();
    repaint();
  }
  void setSelected(const std::string& id, const std::string& parent) {
    selId_ = id;
    selParent_ = parent;
    repaint();
  }

  /** Node `id`'s box in this view's coordinates (an empty wet slot: `id` empty, `parent` its parallel). */
  gfx::Rect boxOf(const std::string& id, const std::string& parent = std::string()) const {
    for (const Node& n : nodes_)
      if (n.id == id && (!id.empty() || n.parent == parent)) return box(n);
    return gfx::Rect();
  }
  const std::vector<Node>& nodes() const { return nodes_; }
  /** The node under `p` (this view's coordinates), or null. */
  const Node* nodeAt(gfx::Point p) const {
    for (const Node& n : nodes_)
      if (box(n).contains(p)) return &n;
    return nullptr;
  }
  gfx::Point lastPointer() const { return pointer_; }

  void paint(gfx::Graphics& g) override {
    const gfx::Rect all = localBounds();
    fillBox(g, all, ground());
    gfx::Graphics::ScopedState clip(g);
    g.clipTo(all);
    // Wires first, under the nodes.
    for (size_t i = 0; i < nodes_.size(); ++i) {
      const Node& a = nodes_[i];
      if (a.slot) continue;
      for (size_t j = 0; j < nodes_.size(); ++j) {
        const Node& b = nodes_[j];
        if (!b.slot && b.parent == a.parent && b.index == a.index + 1) wire(g, outlet(box(a)), inlet(box(b)), bone());
      }
      if (a.wet) {  // the send to the wet chain's first node and the return from its last
        const gfx::Rect pa = box(a);
        const Node* first = nullptr;
        const Node* last = nullptr;
        for (const Node& w : nodes_)
          if (w.parent == a.id) {
            if (w.index == 0) first = &w;
            if (w.slot || w.index + 1 == w.levelSize) last = &w;
          }
        if (first) {
          const gfx::Rect f = box(*first);
          wire(g, gfx::Point(pa.right(), pa.y + pa.h * 0.5f), gfx::Point(f.x, f.y + f.h * 0.5f),
               first->slot ? dim() : bone());
        }
        if (last && !last->slot) {
          const gfx::Rect l = box(*last);
          wire(g, outlet(l), gfx::Point(pa.right(), pa.bottom() - kPortH), bone());
        }
      }
    }
    for (const Node& n : nodes_) {
      if (dragging_ && n.id == pressId_) continue;  // drawn at the pointer below
      const bool hot = (!n.slot && n.id == selId_ && !selId_.empty()) ||
                       (n.slot && selId_.empty() && n.parent == selParent_ && !selParent_.empty()) ||
                       (n.id == hoverId_ && n.parent == hoverParent_ && !dragging_);
      drawNode(g, n, box(n), hot ? live() : n.slot ? dim() : bone());
    }
    if (dragging_) {
      for (const Node& n : nodes_)
        if (n.id == pressId_) {
          const gfx::Rect home = box(n);
          // The slot it would land in, then the node itself under the pointer.
          const gfx::Rect slot(home.x, rowTop(n.levelRow + (int) target_), home.w, home.h);
          ui::outline(g, slot.reduced(-2.0f), live());
          drawNode(g, n, gfx::Rect(home.x, std::floor(pointer_.y - grab_), home.w, home.h), live());
        }
    }
  }

  void mouseMove(const gfx::MouseEvent& e) override { hover(e.position); }
  void mouseEnter(const gfx::MouseEvent& e) override { hover(e.position); }
  void mouseExit(const gfx::MouseEvent&) override {
    hoverId_.clear();
    hoverParent_.clear();
    repaint();
  }

  void mouseDown(const gfx::MouseEvent& e) override {
    pointer_ = e.position;
    const Node* n = nodeAt(e.position);
    pressId_.clear();
    dragging_ = false;
    if (!n) return;
    if (onSelect) onSelect(n->id, n->parent);
    if (n->slot) return;
    pressId_ = n->id;
    grab_ = e.position.y - box(*n).y;
  }
  void mouseDrag(const gfx::MouseEvent& e) override {
    pointer_ = e.position;
    if (pressId_.empty()) return;
    if (!dragging_ && std::fabs(e.position.y - e.downPosition.y) < kDragStart) return;
    dragging_ = true;
    for (const Node& n : nodes_)
      if (n.id == pressId_) {
        const float rel = (e.position.y + scroll_ - kPad) / kPitch - (float) n.levelRow;
        target_ = (size_t) std::max(0.0f, std::min((float) n.levelSize - 1.0f, std::floor(rel)));
      }
    repaint();
  }
  void mouseUp(const gfx::MouseEvent&) override {
    const std::string id = pressId_;
    const bool moved = dragging_;
    const size_t to = target_;
    pressId_.clear();
    dragging_ = false;
    repaint();
    if (moved && onMove) onMove(id, to);
  }
  bool mouseWheel(const gfx::MouseEvent&, float delta) override {
    if (delta == 0.0f) return false;
    scroll_ -= delta * gfx::ScrollBar::kWheelStep;
    clampScroll();
    repaint();
    return true;
  }

private:
  int lay(const std::vector<gsdf::ChainBlock>& level, const std::string& parent, int column, int firstRow,
          const std::vector<const gsdf::BlockType*>& list) {
    for (size_t i = 0; i < level.size(); ++i) {
      const gsdf::ChainBlock& b = level[i];
      const gsdf::BlockType* t = typeOf(list, b.block);
      Node n;
      n.id = b.id;
      n.parent = parent;
      n.label = spoken(b.id);
      n.typeLabel = t ? spoken(t->label) : spoken(b.block);
      n.column = column;
      n.row = firstRow + (int) i;
      n.levelRow = firstRow;
      n.index = i;
      n.levelSize = level.size();
      n.wet = t && t->holdsWetChain;
      nodes_.push_back(n);
      rows_ = std::max(rows_, n.row + 1);
      if (n.wet) {
        if (b.wet.empty()) {
          Node s;
          s.parent = b.id;
          s.label = "wet: empty";
          s.column = column + 1;
          s.row = s.levelRow = n.row;
          s.slot = true;
          nodes_.push_back(s);
        } else {
          lay(b.wet, b.id, column + 1, n.row, list);
        }
      }
    }
    return (int) level.size();
  }

  float rowTop(int row) const { return kPad + (float) row * kPitch - scroll_; }
  gfx::Rect box(const Node& n) const {
    return gfx::Rect(kPad + (float) n.column * kColStep, rowTop(n.row), kLabelW, kNodeH);
  }
  static gfx::Point outlet(const gfx::Rect& b) { return gfx::Point(b.x + kPortW * 0.5f, b.bottom() + kPortH); }
  static gfx::Point inlet(const gfx::Rect& b) { return gfx::Point(b.x + kPortW * 0.5f, b.y); }

  // A 1px curved wire: a cubic leaving `a` downwards and arriving at `b`, the Patch's wire (gsdf-style Patch.tsx).
  static void wire(gfx::Graphics& g, gfx::Point a, gfx::Point b, gfx::Colour c) {
    gfx::Path p;
    const float bend = std::max(kPad, std::fabs(b.y - a.y) * 0.5f);
    p.moveTo(a.x, a.y);
    if (std::fabs(b.y - a.y) < 1.0f) p.cubicTo(a.x + bend, a.y, b.x - bend, b.y, b.x, b.y);  // across, same row
    else p.cubicTo(a.x, a.y + bend, b.x + (a.x > b.x ? bend : 0.0f), b.y - (a.x > b.x ? 0.0f : bend), b.x, b.y);
    g.setColour(c);
    g.strokePath(p, gfx::StrokeStyle{1.0f});
  }

  void drawNode(gfx::Graphics& g, const Node& n, const gfx::Rect& b, gfx::Colour ink) const {
    fillBox(g, b, ground());
    ui::outline(g, b, ink);
    if (!n.slot) fillBox(g, gfx::Rect(b.x, b.bottom(), kPortW, kPortH), ink);  // Patch.css .pn::after: the outlet
    g.setColour(ink);
    font().drawIn(g, n.label, gfx::Rect(b.x + kGap, b.y, b.w - 2.0f * kGap, b.h), gfx::Justify::Left);
  }

  void hover(gfx::Point p) {
    pointer_ = p;
    const Node* n = nodeAt(p);
    const std::string id = n ? n->id : std::string(), parent = n ? n->parent : std::string();
    if (id == hoverId_ && parent == hoverParent_) return;
    hoverId_ = id;
    hoverParent_ = n ? parent : std::string();
    if (n && !n->slot) hoverParent_ = n->parent;
    repaint();
  }

  void clampScroll() {
    const float most = std::max(0.0f, kPad + (float) rows_ * kPitch - localBounds().h);
    scroll_ = std::max(0.0f, std::min(scroll_, most));
  }

  std::vector<Node> nodes_;
  int rows_ = 0;
  float scroll_ = 0.0f;
  std::string selId_, selParent_, hoverId_, hoverParent_, pressId_;
  bool dragging_ = false;
  size_t target_ = 0;
  float grab_ = 0.0f;
  gfx::Point pointer_;
};

/** The Bench's window: the quiet header (mark, name, the open file with its menu, the menu), a refusal line, three
 *  sections (blocks, chain, settings), the extras area a private Bench registered (none: no area), the hint line. */
class Editor : public gfx::AudioProcessorEditor, public gfx::MouseListener {
public:
  explicit Editor(GsdfDsp& dsp) : dsp_(dsp), extras_(gsdf::benchExtras()) {
    setLookAndFeel(&look_);
    setFont(fonts_.word);
    mark_ = gfx::Drawable::parse(kMarkSvg);

    file_.onClick = [this] { openFileMenu(); };
    menuButton_.onClick = [this] { openMainMenu(); };
    addChild(&file_);
    addChild(&menuButton_);

    std::vector<std::string> labels;
    for (const gsdf::BlockType* t : dsp_.blockTypes()) labels.push_back(spoken(t->label));
    blocks_.setItems(labels);
    blocks_.setRowHeight(kRowCtl);
    blocks_.onRowChosen = [this](int row) { addFromList(row); };
    addChild(&blocks_);

    chain_.onSelect = [this](const std::string& id, const std::string& parent) { select(id, parent); };
    chain_.onMove = [this](const std::string& id, size_t index) {
      dsp_.moveBlock(id, index);
      refresh();
    };
    addChild(&chain_);

    remove_.setLabel("remove");
    remove_.setWantsKeyboardFocus(false);
    remove_.onClick = [this] { removeSelected(); };
    addChild(&remove_);

    hints_ = {
        {&file_, [this](gfx::Point) {
           return Hint{"file", dsp_.isOpen() || !dsp_.path().empty() ? fileNameOf(dsp_.path()) : "none",
                       "open a chain, save it, or save a version beside it"};
         }},
        {&menuButton_, [](gfx::Point) { return Hint{"menu", GSDF_SDK_VERSION_STRING, "the bench and its version"}; }},
        {&blocks_, [this](gfx::Point p) {
           const int row = blocks_.rowAt(p);
           if (row < 0) return Hint{"blocks", "", "double click one to add it after the selected block"};
           const gsdf::BlockType* t = dsp_.blockTypes()[(size_t) row];
           return Hint{spoken(t->label), "", "double click to add it after the selected block"};
         }},
        {&chain_, [this](gfx::Point p) {
           const ChainView::Node* n = chain_.nodeAt(p);
           if (!n) return Hint{"chain", "", "click a block to tune it, drag it to move it"};
           if (n->slot) return Hint{n->label, "", "select it, then double click a block to fill the wet chain"};
           return Hint{n->label, n->typeLabel, "click to tune it, drag it up or down to move it"};
         }},
        {&remove_, [this](gfx::Point) {
           return Hint{"remove", spoken(selId_), "takes the selected block out of the chain"};
         }},
    };
    fixedHints_ = hints_.size();
    addMouseListener(this, true);

    float h = kHeight;
    if (extras_) {
      addChild(&extrasArea_);
      h += extras_->preferredHeight() + kPad;
    }
    setSize(kWidth, h);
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
    const gfx::Rect r = localBounds();
    const float bodyTop = kHeadH + kRefusalH;
    const float fileW = 180.0f;  // Header.css .hd-preset: max-width 180px, the widest the file box is drawn
    menuButton_.setBounds({r.w - kGap - kCtlH, std::floor((kHeadH - kCtlH) * 0.5f), kCtlH, kCtlH});
    file_.setBounds({r.w - kGap - kCtlH - kGap - fileW, std::floor((kHeadH - kCtlH) * 0.5f), fileW, kCtlH});
    const float content = bodyTop + kSecH;
    // Each column's content starts a pixel past the bone line on its left, which it would otherwise paint over.
    blocks_.setBounds({1.0f, content, kBlocksW - 1.0f, kChainViewH});
    chain_.setBounds({kBlocksW + 1.0f, content, kChainW - 1.0f, kChainViewH});
    const float removeW = kLabelW * 0.5f;  // half a node: the one word "remove" and its margins
    remove_.setBounds({kBlocksW + kChainW - kPad - removeW, content + kChainViewH + kPad, removeW, kCtlH});
    layoutSettings();
    if (extras_)
      extrasArea_.setBounds({kBlocksW + kChainW + 1.0f, kHeadH + kRefusalH + kBodyH, kSettingsW - 2.0f,
                             extras_->preferredHeight()});
  }

  void paint(gfx::Graphics& g) override {
    const gfx::Rect r = localBounds();
    fillBox(g, r, ground());
    // The header: mark, name; then the file and menu (children) on the right; a bone line under it.
    const float markY = std::floor((kHeadH - kMark) * 0.5f);
    mark_.draw(g, gfx::Rect(kInset, markY, kMark, kMark), bone());
    g.setColour(bone());
    fonts_.name.drawIn(g, "gsdf bench", gfx::Rect(kInset + kMark + kGap, 0.0f, kLabelW * 2.0f, kHeadH),
                       gfx::Justify::Left);
    fillBox(g, gfx::Rect(0.0f, kHeadH - 1.0f, r.w, 1.0f), bone());
    // The refusal line, empty unless the last file or session was refused.
    if (!dsp_.refusal().empty()) {
      g.setColour(bone());
      fonts_.word.drawIn(g, "refused: " + dsp_.refusal(), gfx::Rect(kInset, kHeadH, r.w - 2.0f * kInset, kRefusalH),
                         gfx::Justify::Left);
    } else if (!status_.empty()) {
      g.setColour(bone());
      fonts_.word.drawIn(g, status_, gfx::Rect(kInset, kHeadH, r.w - 2.0f * kInset, kRefusalH), gfx::Justify::Left);
    }
    const float secY = kHeadH + kRefusalH;
    section(g, "blocks", 0.0f, secY, kBlocksW);
    section(g, "chain", kBlocksW, secY, kChainW);
    section(g, "settings", kBlocksW + kChainW, secY, kSettingsW);
    if (rows_.empty()) {
      g.setColour(dim());
      fonts_.word.drawIn(g, dsp_.isOpen() ? "select a block in the chain" : "open a .gsdf from the file box",
                         gfx::Rect(kBlocksW + kChainW + kPad, secY + kSecH, kSettingsW - 2.0f * kPad, kRowCtl),
                         gfx::Justify::Left);
    }
    // The columns, split by bone lines (base.css .cols).
    const float bodyBottom = r.h - kHintH;
    fillBox(g, gfx::Rect(kBlocksW, secY, 1.0f, bodyBottom - secY), bone());
    fillBox(g, gfx::Rect(kBlocksW + kChainW, secY, 1.0f, bodyBottom - secY), bone());
    if (extras_) {
      const float y = kHeadH + kRefusalH + kBodyH - 1.0f;
      fillBox(g, gfx::Rect(kBlocksW + kChainW, y, kSettingsW, 1.0f), bone());
    }
    // The outer 1px bone frame (gsdf-style: the canvas draws it); the children sit inside it.
    ui::outline(g, r, bone());
    // The footer: a bone line, then `name · value  sentence` for what is under the pointer.
    fillBox(g, gfx::Rect(0.0f, bodyBottom, r.w, 1.0f), bone());
    const gfx::Rect foot(kInset, bodyBottom + 1.0f, r.w - 2.0f * kInset, kHintH - 1.0f);
    const Hint hint_ = hint();
    if (hint_.title.empty()) {
      g.setColour(dim());
      fonts_.word.drawIn(g, "hover anything to see what it does", foot, gfx::Justify::Left);
      return;
    }
    float x = foot.x;
    g.setColour(bone());
    fonts_.word.drawIn(g, hint_.title, gfx::Rect(x, foot.y, foot.w, foot.h), gfx::Justify::Left);
    x += fonts_.word.stringWidth(hint_.title);
    if (!hint_.value.empty()) {
      const std::string sep = " \xC2\xB7 ";  // the style's "name · value"
      fonts_.word.drawIn(g, sep, gfx::Rect(x, foot.y, foot.w, foot.h), gfx::Justify::Left);
      x += fonts_.word.stringWidth(sep);
      fonts_.num.drawIn(g, hint_.value, gfx::Rect(x, foot.y, foot.right() - x, foot.h), gfx::Justify::Left);
      x += fonts_.num.stringWidth(hint_.value);
    }
    x += 2.0f * kGap;
    g.setColour(dim());
    fonts_.word.drawIn(g, hint_.text, gfx::Rect(x, foot.y, std::max(0.0f, foot.right() - x), foot.h),
                       gfx::Justify::Left);
  }

  // ── MouseListener: the hint line follows the pointer ──
  void mouseMove(const gfx::MouseEvent& e) override { hintFrom(e); }
  void mouseEnter(const gfx::MouseEvent& e) override { hintFrom(e); }
  void mouseDrag(const gfx::MouseEvent& e) override { hintFrom(e); }
  void mouseExit(const gfx::MouseEvent& e) override {
    if (e.eventComponent == hintSource_) {
      hintSource_ = hintOwner_ = nullptr;
      hintNow_ = nullptr;
      repaint();
    }
  }

  // ── What the tests reach ──
  ChainView& chainView() { return chain_; }
  gfx::ListBox& blockListBox() { return blocks_; }
  gfx::Button& removeButton() { return remove_; }
  HeaderButton& fileBox() { return file_; }
  SettingRow* settingRow(size_t i) { return i < rows_.size() ? rows_[i].get() : nullptr; }
  size_t settingRows() const { return rows_.size(); }
  /** The extras area, or null when no extras are registered. */
  gfx::Widget* extrasArea() { return extras_ ? &extrasArea_ : nullptr; }
  const std::string& selectedId() const { return selId_; }
  /** What the footer says now: the hint of what is under the pointer, read afresh (a drag moves its value). */
  Hint hint() const { return hintNow_ ? hintNow_() : Hint(); }
  const Fonts& fonts() const { return fonts_; }
  /** Node `id`'s box in this editor's (the root's) coordinates. */
  gfx::Rect nodeInEditor(const std::string& id) const {
    const gfx::Rect b = chain_.boxOf(id);
    return b.translated(chain_.bounds().x, chain_.bounds().y);
  }

  /** Selects block `id` (or, `id` empty, the empty wet chain of `parent`); its settings appear on the right. */
  void select(const std::string& id, const std::string& parent) {
    selId_ = id;
    selParent_ = parent;
    chain_.setSelected(id, parent);
    buildSettings();
    if (extras_ && attached_) extras_->update(view());
    repaint();
  }

private:
  void section(gfx::Graphics& g, const char* label, float x, float y, float w) {
    g.setColour(bone());
    const gfx::Rect r(x + kInset, y, w - 2.0f * kInset, kSecH);
    fonts_.word.drawIn(g, label, r, gfx::Justify::Left);
    const float after = r.x + fonts_.word.stringWidth(label) + kGap;
    fillBox(g, gfx::Rect(after, std::floor(r.centre().y), std::max(0.0f, r.right() - after), 1.0f), line());
  }

  gsdf::BenchView view() const {
    gsdf::BenchView v;
    v.chainPath = dsp_.path();
    v.extrasPath = extrasPathOf(dsp_.path());
    v.selectedBlockId = selId_;
    return v;
  }

  // What is open changed (or this window just opened): the chain, the file box, the selection, the settings.
  void refresh() {
    seen_ = dsp_.serial();
    gsdf::ChainFile file = dsp_.model();
    chain_.setChain(file, dsp_.blockTypes());
    file_.setText(dsp_.path().empty() ? (dsp_.isOpen() ? "unsaved chain" : "open a chain") : fileNameOf(dsp_.path()));
    bench::Place at;
    if (!selId_.empty() && !bench::locate(file.chain, selId_, std::string(), at)) selId_.clear(), selParent_.clear();
    if (selId_.empty() && !selParent_.empty() && !bench::findBlock(file.chain, selParent_)) selParent_.clear();
    if (!selId_.empty()) selParent_ = at.parent;
    chain_.setSelected(selId_, selParent_);
    remove_.setEnabled(!selId_.empty());
    buildSettings();
    if (extras_ && attached_ && view().chainPath != shownPath_) extras_->update(view());
    shownPath_ = dsp_.path();
    repaint();
  }

  void buildSettings() {
    for (std::unique_ptr<SettingRow>& row : rows_) {
      if (hintOwner_ == row.get()) hintOwner_ = nullptr, hintSource_ = nullptr, hintNow_ = nullptr;
      removeChild(row.get());
    }
    rows_.clear();
    hints_.resize(fixedHints_);  // the old rows' hints go with them
    remove_.setEnabled(!selId_.empty());
    gsdf::ChainFile file = dsp_.model();
    const gsdf::ChainBlock* b = selId_.empty() ? nullptr : bench::findBlock(file.chain, selId_);
    const gsdf::BlockType* t = b ? typeOf(dsp_.blockTypes(), b->block) : nullptr;
    if (!t) return;
    for (int i = 0; i < t->numSettings; ++i) {
      rows_.emplace_back(new SettingRow(dsp_, b->id, t->settings[i], i, b->settings[(size_t) i], fonts_.num));
      addChild(rows_.back().get());
      SettingRow* row = rows_.back().get();
      const std::string type = t->id;
      hints_.push_back({row, [row, type](gfx::Point) {
                          return Hint{spoken(row->info().label), row->valueText(), sentence(type, row->info().id)};
                        }});
    }
    layoutSettings();
  }

  void layoutSettings() {
    const float x = kBlocksW + kChainW + 1.0f, y = kHeadH + kRefusalH + kSecH;
    for (size_t i = 0; i < rows_.size(); ++i)
      rows_[i]->setBounds({x, y + (float) i * (kRowCtl + kStackGap), kSettingsW - 2.0f, kRowCtl});
  }

  // One plain sentence about what a setting does to the sound (the style's hint rule); a registered block's setting
  // without one is named by its block.
  static std::string sentence(const std::string& type, const std::string& setting) {
    struct Line {
      const char *type, *setting, *text;
    };
    static const Line kLines[] = {
        {"gain", "gain", "the level of everything through this block"},
        {"tanh_saturator", "drive", "how hard the sound is pushed into the tanh curve"},
        {"ducker", "amount", "how far the sidechain key pushes the sound down"},
        {"ducker", "attack", "how fast the sound goes down when the key comes"},
        {"ducker", "release", "how fast the sound comes back after the key"},
        {"parallel", "mix", "how much of the wet chain is heard against the dry path"},
    };
    for (const Line& l : kLines)
      if (type == l.type && setting == l.setting) return l.text;
    return spoken(setting) + " of the " + spoken(type) + " block";
  }

  void hintFrom(const gfx::MouseEvent& e) {
    for (gfx::Component* c = e.eventComponent; c; c = c->parent())
      for (const auto& h : hints_)
        if (h.first == c) {
          const gfx::Point p = c->rootToLocal(e.rootPosition);
          hintNow_ = [f = h.second, p] { return f(p); };
          hintSource_ = e.eventComponent;
          hintOwner_ = c;
          repaint();
          return;
        }
  }

  void addFromList(int row) {
    if (row < 0 || (size_t) row >= dsp_.blockTypes().size()) return;
    const std::string type = dsp_.blockTypes()[(size_t) row]->id;
    std::string parent;
    size_t index = dsp_.model().chain.size();
    gsdf::ChainFile file = dsp_.model();
    bench::Place at;
    if (!selId_.empty() && bench::locate(file.chain, selId_, std::string(), at)) {
      parent = at.parent;
      index = at.index + 1;
    } else if (selId_.empty() && !selParent_.empty()) {
      parent = selParent_;  // an empty wet chain's place
      index = 0;
    }
    const std::string id = dsp_.addBlock(type, parent, index);
    blocks_.setSelectedRow(-1, false);  // the product colour stays on the selected block alone
    if (!id.empty()) {
      selId_ = id;
      selParent_ = parent;
    }
    refresh();
    if (extras_ && attached_) extras_->update(view());
  }

  void removeSelected() {
    if (selId_.empty()) return;
    const std::string gone = selId_;
    selId_.clear();
    selParent_.clear();
    dsp_.removeBlock(gone);
    refresh();
    if (extras_ && attached_) extras_->update(view());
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
      if (id == kOpen) {
        const std::string path = gsdf::FileDialog::openFile("open a chain", chainFilters(), folder);
        if (!path.empty()) dsp_.openFile(path);
        status_.clear();
      } else if (id == kSave) {
        status_ = dsp_.save(&why) ? "saved " + fileNameOf(dsp_.path()) : "not saved: " + why;
      } else if (id == kSaveAs) {
        const std::string path =
            gsdf::FileDialog::saveFile("save the chain as", chainFilters(), fileNameOf(dsp_.path()), folder);
        if (!path.empty()) status_ = dsp_.saveAs(path, &why) ? "saved " + fileNameOf(path) : "not saved: " + why;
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
  HeaderButton file_{HeaderButton::Kind::File}, menuButton_{HeaderButton::Kind::Menu};
  gfx::ListBox blocks_;
  ChainView chain_;
  gfx::Button remove_;
  gfx::Widget extrasArea_;
  std::vector<std::unique_ptr<SettingRow>> rows_;
  gfx::PopupMenuOverlay menu_;
  std::vector<std::pair<gfx::Component*, std::function<Hint(gfx::Point)>>> hints_;
  size_t fixedHints_ = 0;
  gfx::Component* hintSource_ = nullptr;  // the component the pointer is on
  gfx::Component* hintOwner_ = nullptr;   // the one whose hint the footer shows (it or an ancestor)
  std::function<Hint()> hintNow_;
  std::string selId_, selParent_, status_, shownPath_;
  unsigned seen_ = 0;
  bool attached_ = false;
};

}  // namespace ui
}  // namespace bench

inline std::unique_ptr<gsdf::gfx::AudioProcessorEditor> GsdfDsp::createEditor(const gsdf::gfx::EditorHost&) {
  return std::unique_ptr<gsdf::gfx::AudioProcessorEditor>(new bench::ui::Editor(*this));
}

#include <gsdf/plugin.h>

static const gsdf::PluginDescriptor kDesc = {
    // The id is the Bench's identity to every host and session: never changed once shipped (frozen saved identity).
    // The version is the SDK's: the Bench is versioned with the SDK whose blocks it holds.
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

#include <gsdf/formats.h>  // CLAP, and every format this target is built as
