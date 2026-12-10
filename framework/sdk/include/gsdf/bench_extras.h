// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: the one hook a private Bench plugs into.
//
// The public Bench shows a chain and its blocks. A private Bench extends it only through this hook: it derives from
// BenchExtras, registers one instance from a static initialiser in its own source file (registerBenchExtras, the
// self-registration pattern of <gsdf/license_slot.h>), and the public Bench gives it an area of its window and tells
// it what is open and selected. The SDK never names a private Bench; with none registered, benchExtras() is null and
// the public Bench shows nothing extra. Header-only, no platform headers.
//
// What it can add, each a virtual that does nothing by default (an extra written before a call existed compiles and
// behaves as it did): an area under the block list (attach, update, detach), whole-window pages beside the map
// (pageNames, attachPage, detachPage), items in the Bench's right-click menus (menuItems, menuChosen), and named
// sections of the file's companion <name>.extras.json (sectionNames, sectionsOpened, sectionText), a call on the audio
// thread before the graph and one after it (beforeGraph, afterGraph, handed a BenchAudio) with wire taps, setting writes
// by block id, and each block's output peak (BenchHost::blockPeak), and boxes of their own on the map (BenchHost::
// setBoxes, boxMoved, boxInputChanged, paintBox): drawn, selected and moved like a block's, never written to the .gsdf.
#pragma once

#include <gsdf/audio.h>
#include <gsdf/chain_file.h>
#include <gsdf/gfx/widgets.h>

#include <atomic>
#include <string>
#include <utility>
#include <vector>

namespace gsdf {

/** What the Bench has open: the .gsdf, its companion .extras.json of the same name, and the block selected (empty:
 *  none). */
struct BenchView {
  std::string chainPath, extrasPath, selectedBlockId;
};

namespace detail {
/** What a BenchAudio reaches through: the Bench's own, behind the hook (an extra never implements it). */
struct BenchAudioSource {
  virtual ~BenchAudioSource() = default;
  virtual const float* tap(int tapId, int channel) const = 0;
  virtual int tapChannels(int tapId) const = 0;
  virtual bool setSetting(const std::string& blockId, int row, float value) const = 0;
};
}  // namespace detail

/** What an extra is handed on the audio thread, once before the graph (BenchExtras::beforeGraph) and once after it
 *  (afterGraph) for each host block. [audio-thread]: valid only during the call; nothing here allocates, locks or
 *  waits, and an extra's own calls must not either. Its buffers are the host block's own, `frames` long.
 *  `sampleRate`, `maxFrames` and `latency` (the playing graph's own, in samples; the host is told this plus the extra's
 *  BenchExtras::outputLatency()) are what the
 *  Bench is prepared at; `maxFrames` is the most `frames` ever is. `input` is the main bus as the host gave it (the
 *  same in both calls: read only); `sidechain` is the Bench's `in.sidechain` input, silence (never null channels)
 *  when the host routes nothing; `output` is the main bus the graph works on in place: in beforeGraph what the graph
 *  is about to hear (written, it changes that), in afterGraph what the host gets (writable: the extra may replace
 *  it). */
struct BenchAudio {
  double sampleRate = 0.0;
  int frames = 0, maxFrames = 0, latency = 0;
  AudioBlock<float> input, sidechain, output;

  /** This block's signal on wire tap `tapId` (BenchHost::addTap), `channel` of tapChannels(tapId), `frames` long;
   *  null for a tap that is not playing (not added, removed, or added too lately for the audio thread to have taken
   *  yet), or a channel it does not have. A tap on a block with no path to `out` is not reported by the graph and
   *  reads silence. Taps are filled while the graph runs: in beforeGraph every tap reads silence of this block but
   *  "in" and "in.sidechain"; in afterGraph all are this block's. */
  const float* tap(int tapId, int channel) const { return source ? source->tap(tapId, channel) : nullptr; }
  /** How many channels tap `tapId` has this block (0 for a tap that is not playing). */
  int tapChannels(int tapId) const { return source ? source->tapChannels(tapId) : 0; }
  /** Writes setting `row` of the block `blockId` of the playing graph (and of the graph crossing over to it), clamped
   *  to the row, heard from the next slice. False for an id or row it does not have. The saved model does not move:
   *  an extra that sweeps a setting puts it back. Pass an id held as a std::string already: building one from a
   *  literal may allocate. */
  bool setSetting(const std::string& blockId, int row, float value) const {
    return source ? source->setSetting(blockId, row, value) : false;
  }

  const detail::BenchAudioSource* source = nullptr;  // the Bench's; null in an extra's own test double
};

/** One box of the extras' own on the map: drawn like a block's (a title row, one input port, one output port, an
 *  outline), selected and moved with the blocks, and never part of the graph, the .gsdf or the map section: the extras
 *  keep its place and its input in their own section. `id` is the extras' own (never the id of a block), `title` is
 *  drawn as given, `inputFrom` is the wire end its input reads ("in", "in.sidechain", or a block's id; empty: none),
 *  `x` and `y` the top-left in map units, `w` and `h` its size (0: one block box wide, and one setting high). */
struct BenchBox {
  std::string id, title, inputFrom;
  float x = 0, y = 0, w = 0, h = 0;
};

/** What the Bench lets its extras do to it, handed over by BenchExtras::connect(). Every call is [main thread]. It is
 *  the window's: it stays valid until the extras' detach() of that window. */
class BenchHost {
public:
  virtual ~BenchHost() = default;
  /** The extras changed something the file holds (a section's text): the session is marked changed exactly as a map
   *  edit marks it, so the host offers to save. */
  virtual void markChanged() = 0;
  /** Shows page `index` of BenchExtras::pageNames() in place of the map (-1: the map). An index out of range is -1. */
  virtual void showPage(int index) = 0;
  /** What is open and selected now. */
  virtual BenchView view() const = 0;
  /** The open graph, read only. */
  virtual const ChainFile& chain() const = 0;
  /** Starts reading the signal at a wire's source end, as the .gsdf writes it: "in", "in.sidechain" or a block's id
   *  (its output). Returns the tap's id for BenchAudio::tap, or -1 for an end the open graph does not have (the reason
   *  is kept for the window's hint line). The audio thread has it from a block or two later. */
  virtual int addTap(const std::string& from) = 0;
  /** Stops tap `tapId`; an id it does not have is ignored. */
  virtual void removeTap(int tapId) = 0;
  /** The output peak of block `id` that the Bench collected on its last window tick (it reads and resets each block's
   *  peak once per tick), linear (0 for none, a block with no path to out, or before the first tick): for pictures. Calling
   *  it twice in a tick gives the same value, and it is the value the theme's block pictures are given. */
  virtual float blockPeak(const std::string& id) = 0;
  /** The boxes the extras have on the map, all of them, replacing the last list (empty: none); a box whose id is in
   *  the last list keeps its selection. A non-empty `inputFrom` is read through a tap the Bench asks for (boxTap). The
   *  extras own the list and keep the places in their own section; the call does not report back through boxMoved or
   *  boxInputChanged. By default it does nothing. */
  virtual void setBoxes(std::vector<BenchBox> boxes) { (void) boxes; }
  /** The id of the tap (BenchAudio::tap) that reads box `id`'s input now, or -1: it has no input, the end it names is
   *  not in the open graph, or there is no such box. The tap follows the box's input as it is changed. */
  virtual int boxTap(const std::string& id) const {
    (void) id;
    return -1;
  }
};

/** What a menu was opened on. `kind` says which of the other members are set: Block `blockId`; Wire `from` and `to`
 *  as the wire's ends are written in the .gsdf; Setting `blockId` and `row`; Box `boxId` is one of the extras' own boxes
 *  (BenchBox). Every kind also has `mapX` and `mapY`: where the menu was opened, in map units. */
struct BenchMenuTarget {
  enum class Kind { Block, Wire, Setting, Map, Box };
  Kind kind = Kind::Map;
  std::string blockId, from, to, boxId;
  int row = -1;
  float mapX = 0, mapY = 0;
};

/** One item an extra adds to a menu. `id` is the extras' own, any value from 0 up; `text` is shown as is. */
struct BenchMenuItem {
  int id = 0;
  std::string text;
  bool enabled = true;
};

/** What a private Bench adds to the public one. Every call is [main thread] unless it says [audio-thread]. */
class BenchExtras {
public:
  virtual ~BenchExtras() = default;
  /** The height, in the editor's units, the extras area would like. */
  virtual float preferredHeight() const = 0;
  /** The area is the extras' to fill until detach(); `view` is what is open now. */
  virtual void attach(gfx::Widget& area, const BenchView& view) = 0;
  /** What is open or selected changed. */
  virtual void update(const BenchView& view) = 0;
  /** The area is going away: let go of it and everything put in it. */
  virtual void detach() = 0;

  /** Called once before the first attach, and again for every new window: `host` is the window's, valid until that
   *  window's detach(). */
  virtual void connect(BenchHost& host) { (void) host; }

  /** The names of the pages the extras add beside the map. With none (the default) the Bench shows no page chooser
   *  and its window is as it is without extras; with some, a chooser row under its header lists "map" (the Bench's
   *  own) first, then these. */
  virtual std::vector<std::string> pageNames() const { return {}; }
  /** Page `index` of pageNames() was chosen: `area` is the whole window under the chooser down to the hint line, the
   *  extras' to fill until detachPage(). The map and the block list are only hidden meanwhile: their view, selection
   *  and undo history are untouched. */
  virtual void attachPage(int index, gfx::Widget& area, const BenchView& view) {
    (void) index; (void) area; (void) view;
  }
  /** Page `index` is going away (another page or the map was chosen, or the window closes): let go of what was put in
   *  the area. */
  virtual void detachPage(int index) { (void) index; }

  /** The items to add after the Bench's own in the menu opened on `target`, none by default. They follow a separator;
   *  the Bench's own items are untouched and in their order. */
  virtual std::vector<BenchMenuItem> menuItems(const BenchMenuTarget& target) {
    (void) target;
    return {};
  }
  /** The item `id` (from menuItems) was chosen in the menu opened on `target`. */
  virtual void menuChosen(int id, const BenchMenuTarget& target) { (void) id; (void) target; }

  /** [main thread] The owner moved box `id` (a drag, or an undo or redo of one) to the top-left `x`, `y` in map units:
   *  keep it. The Bench has already drawn it there. */
  virtual void boxMoved(const std::string& id, float x, float y) { (void) id; (void) x; (void) y; }
  /** [main thread] The owner wired the signal at `from` (a wire's source end as the .gsdf writes it) to box `id`'s
   *  input, or took it away (empty). The Bench has started the tap (BenchHost::boxTap). */
  virtual void boxInputChanged(const std::string& id, const std::string& from) { (void) id; (void) from; }
  /** [main thread] Draw box `id`'s inside: `body` is the area under its title row, in `g`'s coordinates (the box's
   *  own); the box's outline, title and ports are the Bench's. */
  virtual void paintBox(const std::string& id, gfx::Graphics& g, const gfx::Rect& body) {
    (void) id; (void) g; (void) body;
  }

  /** The names of the top-level sections of <name>.extras.json the extras own. "map" is the Bench's own: a claimed
   *  "map" is ignored, with a line on stderr saying so. Every section not claimed is kept byte for byte. */
  virtual std::vector<std::string> sectionNames() const { return {}; }
  /** A file was opened (a chain, a session load, a Save As target switch): each claimed section present in its
   *  companion, as its exact JSON text, in claimed order; none present: an empty list. */
  virtual void sectionsOpened(const std::vector<std::pair<std::string, std::string>>& sections) { (void) sections; }
  /** Asked on Save and Save As for claimed section `name`: its JSON text to write. Empty: the section is left as the
   *  file has it. */
  virtual std::string sectionText(const std::string& name) const {
    (void) name;
    return {};
  }

  /** [main thread, may allocate] The Bench is prepared (the host's activate): the rate, the most frames of a block and
   *  the main bus's channels the audio calls will see, until the next prepareAudio. Size buffers here. */
  virtual void prepareAudio(double sampleRate, int maxFrames, int channels) {
    (void) sampleRate; (void) maxFrames; (void) channels;
  }
  /** [audio-thread] Once for each host block, before the graph. See BenchAudio. Never allocates, locks or waits. */
  virtual void beforeGraph(const BenchAudio& audio) { (void) audio; }
  /** [audio-thread] Once for each host block, after the graph; `audio.output` may be replaced. The Bench's NaN and
   *  limit guard then judges it as it judges the graph's. Never allocates, locks or waits. */
  virtual void afterGraph(BenchAudio& audio) { (void) audio; }
  /** [any thread, lock-free] How many samples afterGraph delays what the host gets, beyond the graph's own latency (an
   *  extra that lines the output up with something later). The Bench tells the host the graph's latency plus this, so the
   *  host's delay compensation stays right; the wrappers announce a change. 0: the output is the graph's in time. */
  virtual int outputLatency() const { return 0; }
};

namespace detail {
inline std::atomic<BenchExtras*>& registeredBenchExtras() {
  static std::atomic<BenchExtras*> extras{nullptr};
  return extras;
}
}  // namespace detail

/** Registers the extras benchExtras() returns. The first registration wins (one atomic compare-exchange); false once
 *  extras are registered. Call it from a static initialiser; the extras must stay alive for the rest of the process. */
inline bool registerBenchExtras(BenchExtras& extras) {
  BenchExtras* expected = nullptr;
  return detail::registeredBenchExtras().compare_exchange_strong(expected, &extras, std::memory_order_acq_rel);
}

/** The registered extras, or null when none are. */
inline BenchExtras* benchExtras() { return detail::registeredBenchExtras().load(std::memory_order_acquire); }

}  // namespace gsdf
