// GSDF Bench's window, driven by the mouse and the keys with no window around it (plans 02-03, 03-04): the editor
// is a widget, so a MouseRouter delivers presses, drags, scrolls and keys, and a Bitmap takes its picture.
//
//   bench_editor_test <fixtures dir> <GSDF Test's current.gsdf> <screenshot prefix>
//
// GSDF Test's current.gsdf (copied to a scratch folder, no companion: laid out) is opened, and the window is set to
// four sizes: the smallest the limits allow (a window zoom of 0.9), the design size (1), 2.5 times it, and the
// largest. At each, in a fresh window: nothing clipped (every widget inside the window, the outer bone frame on all
// four edges of the picture, every box inside the map's view), then each map action through the mouse and the keys,
// checked in the model:
//   drive's output dragged to gain's input        a wire drive -> gain; drive still feeds mix.wet (a split)
//   the in.sidechain -> duck.key wire clicked     selected; Delete takes it away
//   in.sidechain dragged to duck.key (unwired)    wired again
//   duck's output dragged to drive's input        a loop: refused by the window, the hint names the loop, the model,
//                                                 its refusal line and its serial untouched
//   drive dragged to mix.wet again                a repeat: refused the same way
//   gain's title clicked, Backspace               gain and its wires gone
//   drive's switch clicked; duck selected, Mod+B  both bypassed in the model
//   gain dragged from the list onto the map       a box whose title centre is at the drop point (within 1 view px)
//   drive selected, tanh saturator double clicked drive -> the new block -> mix.wet, a column right of drive
//   duck's title dragged                          its box moves by the drag / the total zoom
//   Mod+1                                          every box inside the view
//   Mod+wheel                                      the map point under the pointer stays under it
//   the new saturator's bar dragged to a quarter  the setting in the model and the playing graph's slot
// And, at the design size, undo and redo through the window (printed "undo and redo through the window"): drive's title
// dragged then Mod+Z and Mod+Shift+Z; its first bar dragged through 20 moves is one step, Mod+Z puts the setting back;
// gain deleted with Backspace and brought back with Mod+Z, wires and box; O tidies (no overlap) and Mod+Z puts the old
// places back; a right click on empty map offers tidy and undo, and undo chosen from it by the keyboard undoes; with
// nothing to undo Mod+Z is not consumed.
// And selecting and copying (printed "selecting and copying"), two Benches sharing one in-memory clipboard (the owner's
// is never touched): Shift-click and a Shift-drag box add to the selection (a plain drag still pans), Mod+A selects every
// block, Mod+C in one and Mod+V over the other's map brings the blocks with their settings and wire at the pointer (the
// view's centre with the pointer off the map), Mod+X and Mod+Z, Mod+D copies fed from the same places, the right-click
// items (paste at the click, select all, copy, cut, duplicate, remove on the whole selection) and the hints.
// And sticky notes (printed "sticky notes", at the design size and at 2.5x): a right click on empty map and "add note"
// chosen by the keyboard puts a note's top-left at the click; a double click and two typed lines, then a click away,
// leave the text (with its line break) in the model; typed n, o and m go into the text (no tidy, no minimap toggle);
// the note's edge band dragged moves it by the drag / the zoom; its grip dragged grows it by that, and stops at the
// smallest size; Delete removes it and Mod+Z brings it back.
// Writes <prefix>_min.ppm, <prefix>_100.ppm (device scale 2) and <prefix>_max.ppm (its top-left 1600 x 1000 at device
// scale 1), current.gsdf open and drive selected, and <prefix>_100_hint.ppm with the pointer on drive's bar.
// A registered extra gets an area under the block list (the window's size unchanged), is attached with the open
// file, told of a new selection and detached when the window goes.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <typeinfo>
#include <vector>

#include "../../../../tools/bench/plugin.cpp"

#include <gsdf/gfx/bitmap.h>
#include <gsdf/testing/scratch_dir.h>

namespace {

namespace fs = std::filesystem;
namespace gfx = gsdf::gfx;
using bench::ui::Editor;
using bench::ui::Map;

int g_fail = 0;
void check(bool ok, const std::string& what) {
  std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
  if (!ok) ++g_fail;
}

std::string wires(const gsdf::ChainFile& file) {
  std::string s;
  for (const gsdf::ChainWire& w : file.wires) s += (s.empty() ? "" : ", ") + w.from + ">" + w.to;
  return s;
}
bool hasWire(const gsdf::ChainFile& file, const std::string& from, const std::string& to) {
  for (const gsdf::ChainWire& w : file.wires)
    if (w.from == from && w.to == to) return true;
  return false;
}
std::string ids(const gsdf::ChainFile& file) {
  std::string s;
  for (const gsdf::ChainBlock& b : file.blocks) s += (s.empty() ? "" : ", ") + b.id;
  return s;
}
std::string pt(gfx::Point p) {
  char b[64];
  std::snprintf(b, sizeof(b), "(%.4f, %.4f)", p.x, p.y);
  return b;
}

void click(gfx::MouseRouter& r, gfx::Point p, int count = 1, bool shift = false) {
  r.mouseMove(p, shift);
  r.mouseDown(p, count, shift);
  r.mouseUp(p, shift);
}
// A press at `a`, a move a few pixels on (past kDragStart at any zoom), a move to `b`; `between` runs there, before
// the release.
template <typename Fn>
void drag(gfx::MouseRouter& r, gfx::Point a, gfx::Point b, Fn between) {
  r.mouseMove(a);
  r.mouseDown(a);
  r.mouseMove({a.x + (b.x - a.x) * 0.5f, a.y + (b.y - a.y) * 0.5f});
  r.mouseMove(b);
  between();
  r.mouseUp(b);
}
void drag(gfx::MouseRouter& r, gfx::Point a, gfx::Point b) {
  drag(r, a, b, [] {});
}
void key(gfx::MouseRouter& r, int code, uint32_t ch = 0, bool mod = false) {
  gfx::KeyPress k;
  k.keyCode = code;
  k.character = ch;
  k.ctrlDown = mod;
  r.keyPressed(k);
}

// The editor's picture: `scale` device pixels per unit, at most `maxW` x `maxH` of it from the top-left.
gfx::Bitmap picture(gfx::Component& editor, float scale, int maxW = 1 << 30, int maxH = 1 << 30) {
  const int w = std::min(maxW, (int) std::lround(editor.bounds().w * scale));
  const int h = std::min(maxH, (int) std::lround(editor.bounds().h * scale));
  gfx::Bitmap bmp(w, h);
  gfx::Graphics g(bmp);
  g.addTransform(gfx::Transform::scaling(scale, scale));
  editor.paintTree(g);
  return bmp;
}
bool writePpm(const gfx::Bitmap& bmp, const std::string& path) {
  std::FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return false;
  std::fprintf(f, "P6\n%d %d\n255\n", bmp.width(), bmp.height());
  std::vector<unsigned char> row((size_t) bmp.width() * 3u);
  for (int y = 0; y < bmp.height(); ++y) {
    for (int x = 0; x < bmp.width(); ++x) {
      const gfx::PremulColour p = bmp.pixelAt(x, y);
      row[(size_t) x * 3u] = p.r;
      row[(size_t) x * 3u + 1u] = p.g;
      row[(size_t) x * 3u + 2u] = p.b;
    }
    std::fwrite(row.data(), 1, row.size(), f);
  }
  return std::fclose(f) == 0;
}

// --ink-text #E8E4DA, within 2 of each channel (an edge pixel is fully covered: no blend with the ground).
bool isBone(const gfx::PremulColour& p) {
  return std::abs((int) p.r - 0xE8) <= 2 && std::abs((int) p.g - 0xE4) <= 2 && std::abs((int) p.b - 0xDA) <= 2;
}

// Every showing component's drawn rectangle inside the window, the map's content (a whole map wide, seen through
// the view) excepted; the first one outside named.
std::string firstClipped(gfx::Component& c, const gfx::Component* skip, const gfx::Rect& window) {
  if (!c.isVisible()) return std::string();
  if (&c != skip) {
    const gfx::Rect r = c.localAreaToRoot(c.localBounds());
    const float tol = 1e-3f;
    if (r.x < window.x - tol || r.y < window.y - tol || r.right() > window.right() + tol ||
        r.bottom() > window.bottom() + tol)
      return typeid(c).name() + std::string(" at ") + pt({r.x, r.y}) + " size " + pt({r.w, r.h});
  }
  for (gfx::Component* k : c.children()) {
    const std::string s = firstClipped(*k, skip, window);
    if (!s.empty()) return s;
  }
  return std::string();
}

bool insideOf(const gfx::Rect& inner, const gfx::Rect& outer) {
  const float tol = 1e-3f;
  return inner.x >= outer.x - tol && inner.y >= outer.y - tol && inner.right() <= outer.right() + tol &&
         inner.bottom() <= outer.bottom() + tol;
}
gfx::Rect rootRect(const gfx::Component& c) { return c.localAreaToRoot(c.localBounds()); }

// A point on the wire from -> to that no box and no port's square covers, in the root's coordinates (wires run under
// the boxes, so their middle may be hidden).
gfx::Point clickableWirePoint(Map& map, const std::string& from, const std::string& to) {
  for (int i = 1; i < 100; ++i) {
    const gfx::Point p = map.wirePoint(from, to, (float) i / 100.0f);
    bool covered = map.portAt(p).valid();
    for (const auto& n : map.nodes()) covered = covered || n.second->bounds().reduced(-1.0f).contains(p);
    if (!covered) return map.mapContent().localToRoot(p);
  }
  return {};
}

gfx::Point titleOf(Map& map, const std::string& id) {
  bench::ui::NodeBox* n = map.node(id);
  // On the title row, past the input port's reach, short of the switch.
  return n ? n->localToRoot({bench::ui::kRowCtl * 2.0f, bench::ui::kRowCtl * 0.5f}) : gfx::Point();
}
gfx::Point titleCentreOf(Map& map, const std::string& id) {
  bench::ui::NodeBox* n = map.node(id);
  return n ? n->localToRoot({n->localBounds().w * 0.5f, bench::ui::kRowCtl * 0.5f}) : gfx::Point();
}
gfx::Point out(Map& map, const std::string& node, int i = 0) { return map.portInRoot({node, true, i}); }
gfx::Point in(Map& map, const std::string& node, int i = 0) { return map.portInRoot({node, false, i}); }

int rowOf(const GsdfDsp& dsp, const char* type) {
  for (size_t i = 0; i < dsp.blockTypes().size(); ++i)
    if (std::strcmp(dsp.blockTypes()[i]->id, type) == 0) return (int) i;
  return -1;
}
gfx::Point listRow(gfx::ListBox& list, int row) {
  return list.localToRoot(gfx::Point(40.0f, ((float) row + 0.5f) * list.rowHeight()));
}

struct Size {
  const char* name;
  uint32_t w, h;
};

// One fresh window at `size`, every map action at it.
void runAt(const Size& size, const std::string& current) {
  std::printf("window %s: %u x %u\n", size.name, size.w, size.h);
  gfx::EditorHost host;
  GsdfDsp dsp;
  check(dsp.openFile(current).empty(), "current.gsdf opens");
  std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
  Editor& ed = *static_cast<Editor*>(made.get());
  ed.setBounds({0.0f, 0.0f, (float) size.w, (float) size.h});
  gfx::MouseRouter router(ed);
  Map& map = ed.map();
  const float fz = ed.frame().contentZoom();
  std::printf("  window zoom %.4f, map zoom %.4f\n", fz, map.zoom());
  {
    bool whole = true;
    for (const auto& n : map.nodes()) whole = whole && insideOf(rootRect(*n.second), rootRect(map));
    // GSDF Test's laid-out graph is kMapW x kMapH at 100 % (bench_test); a map that holds that is at 100 %.
    const bool room = map.localBounds().w >= bench::ui::kMapW && map.localBounds().h >= bench::ui::kMapH;
    check(whole && map.zoom() <= 1.0f && (!room || map.zoom() == 1.0f) && map.autoFits(),
          "opened with no saved view at this size, the map shows GSDF Test's whole graph, at 100 % when it has room");
  }

  // Nothing clipped.
  const gfx::Rect window(0.0f, 0.0f, (float) size.w, (float) size.h);
  const std::string clipped = firstClipped(ed, &map.mapContent(), window);
  check(clipped.empty(), "every widget is inside the window" + (clipped.empty() ? "" : ": " + clipped));
  bool boxesIn = true;
  for (const auto& n : map.nodes()) boxesIn = boxesIn && insideOf(rootRect(*n.second), rootRect(map));
  check(boxesIn && map.nodes().size() == 6, "in, the four boxes and out are all inside the map's view");
  {
    const gfx::Bitmap bmp = picture(ed, 1.0f);
    bool frame = bmp.width() == (int) size.w && bmp.height() == (int) size.h;
    for (int x = 0; x < bmp.width() && frame; ++x) frame = isBone(bmp.pixelAt(x, 0)) && isBone(bmp.pixelAt(x, bmp.height() - 1));
    for (int y = 0; y < bmp.height() && frame; ++y) frame = isBone(bmp.pixelAt(0, y)) && isBone(bmp.pixelAt(bmp.width() - 1, y));
    check(frame, "the outer bone frame is on all four edges of the picture");
  }

  // A split: drive's output to gain's input.
  drag(router, out(map, "drive"), in(map, "gain"));
  check(hasWire(dsp.model(), "drive", "gain") && hasWire(dsp.model(), "drive", "mix.wet"),
        "drive -> gain wired, drive still feeds mix.wet: " + wires(dsp.model()));

  // The key wire: clicked, deleted, wired again.
  click(router, clickableWirePoint(map, "in.sidechain", "duck.key"));
  check(map.selection().isSelected(Map::wireKey("in.sidechain", "duck.key")), "clicking the key wire selects it");
  key(router, gfx::KeyPress::Delete);
  check(!hasWire(dsp.model(), "in.sidechain", "duck.key"), "Delete takes the key wire away: " + wires(dsp.model()));
  drag(router, out(map, "in", 1), in(map, "duck", 1));
  check(hasWire(dsp.model(), "in.sidechain", "duck.key"), "in.sidechain dragged to duck.key wires it");

  // A loop and a repeat: refused by the window, before the model is asked.
  const std::string before = wires(dsp.model());
  const unsigned serial = dsp.serial();
  std::string said;
  drag(router, out(map, "duck"), in(map, "drive"), [&] { said = ed.hint().title; });
  check(wires(dsp.model()) == before && dsp.serial() == serial && dsp.refusal().empty(),
        "a loop drag leaves the model, its serial and its refusal line as they were");
  check(said.find("can't wire: a loop") != std::string::npos && said.find("drive") != std::string::npos,
        "the hint names the loop: " + said);
  drag(router, out(map, "drive"), in(map, "mix", 1), [&] { said = ed.hint().title; });
  check(wires(dsp.model()) == before && dsp.serial() == serial && dsp.refusal().empty(),
        "a repeated wire is refused, the model as it was");
  check(said.find("is there already") != std::string::npos, "the hint says why: " + said);

  // gain selected and deleted with Backspace.
  click(router, titleOf(map, "gain"));
  check(ed.selectedId() == "gain", "clicking gain's title selects it");
  key(router, gfx::KeyPress::Backspace);
  check(!bench::findBlock(dsp.model(), "gain") && wires(dsp.model()).find("gain") == std::string::npos &&
            !map.node("gain"),
        "Backspace takes gain and its wires away: " + ids(dsp.model()) + "; " + wires(dsp.model()));

  // Bypass: drive's switch; duck with Mod+B.
  click(router, map.node("drive")->bypass.localToRoot(map.node("drive")->bypass.localBounds().centre()));
  check(bench::findBlock(dsp.model(), "drive")->bypass, "drive's switch bypasses it in the model");
  click(router, titleOf(map, "duck"));
  key(router, gfx::KeyPress::None, 'b', true);
  check(bench::findBlock(dsp.model(), "duck")->bypass, "Mod+B with duck selected bypasses it in the model");

  // gain dragged in from the list, dropped on empty space below drive.
  gfx::ListBox& list = ed.blockListBox();
  const gfx::Point drop = map.mapContent().localToRoot({200.0f, 120.0f});
  check(map.hitTest(map.rootToLocal(drop)) == &map, "the drop point is empty space");
  drag(router, listRow(list, rowOf(dsp, "gain")), drop);
  check(bench::findBlock(dsp.model(), "gain") && map.node("gain"), "the drop adds gain: " + ids(dsp.model()));
  if (map.node("gain")) {
    const gfx::Point c = titleCentreOf(map, "gain");
    const float off = std::hypot(c.x - drop.x, c.y - drop.y) / (fz * map.zoom());
    check(off <= 1.0f, "its title's centre is at the drop point: " + pt(c) + " for " + pt(drop));
  }
  check(list.selectedRow() == -1, "the list keeps no selection after the drag");

  // drive selected, tanh saturator double clicked: inserted after drive, a column to its right.
  click(router, titleOf(map, "drive"));
  const gfx::Point tanhRow = listRow(list, rowOf(dsp, "tanh_saturator"));
  click(router, tanhRow, 1);
  click(router, tanhRow, 2);
  check(hasWire(dsp.model(), "drive", "tanh_saturator") && hasWire(dsp.model(), "tanh_saturator", "mix.wet") &&
            !hasWire(dsp.model(), "drive", "mix.wet"),
        "a double click inserts it: drive -> tanh_saturator -> mix.wet: " + wires(dsp.model()));
  check(dsp.nodePosition("tanh_saturator").x ==
                dsp.nodePosition("drive").x + bench::ui::kBoxW + bench::ui::kColGap &&
            dsp.nodePosition("tanh_saturator").y == dsp.nodePosition("drive").y,
        "placed one column right of drive");
  check(ed.selectedId() == "tanh_saturator", "the new block is selected");

  // duck's title dragged: its box moves by the drag over the total zoom.
  const bench::MapPoint was = dsp.nodePosition("duck");
  const gfx::Point grab = titleOf(map, "duck");
  const gfx::Point by{37.0f, 23.0f};
  drag(router, grab, {grab.x + by.x, grab.y + by.y});
  const float z = fz * map.zoom();
  const bench::MapPoint now = dsp.nodePosition("duck");
  check(std::fabs(now.x - was.x - by.x / z) < 1e-3f && std::fabs(now.y - was.y - by.y / z) < 1e-3f,
        "duck moved by the drag / zoom: " + pt({now.x - was.x, now.y - was.y}) + " for " + pt({by.x / z, by.y / z}));

  // Mod+1: everything in view.
  key(router, gfx::KeyPress::None, '1', true);
  boxesIn = true;
  for (const auto& n : map.nodes()) boxesIn = boxesIn && insideOf(rootRect(*n.second), rootRect(map));
  check(boxesIn, "Mod+1 fits every box in the view");

  // Mod+wheel about the pointer.
  const gfx::Point p = map.localToRoot({map.localBounds().w * 0.3f, map.localBounds().h * 0.6f});
  const gfx::Point under = map.viewToContent(map.rootToLocal(p));
  const float zoomWas = map.zoom();
  router.mouseScroll(p, 0.0f, 1.0f, false, false, false, false, true);
  const gfx::Point after = map.viewToContent(map.rootToLocal(p));
  check(map.zoom() != zoomWas && std::hypot(after.x - under.x, after.y - under.y) < 1e-3f,
        "Mod+wheel zooms and keeps the map point under the pointer: " + pt(under) + " then " + pt(after));
  {
    // A scroll over a bar is the map's: it pans, and the setting stays where it was.
    bench::ui::SettingLine* line = map.node("drive")->lines[0].get();
    const gfx::Point onBar = line->bar.localToRoot(line->bar.localBounds().centre());
    const float before = bench::findBlock(dsp.model(), "drive")->settings[0];
    const gfx::Point at = map.viewToContent(map.rootToLocal(onBar));
    router.mouseScroll(onBar, 0.0f, 1.0f, false);
    const gfx::Point moved = map.viewToContent(map.rootToLocal(onBar));
    check(bench::findBlock(dsp.model(), "drive")->settings[0] == before && (moved.x != at.x || moved.y != at.y),
          "a wheel over a bar pans the map and leaves the setting alone");
  }

  // A setting's bar (the new saturator's drive, the box on top), dragged to a quarter, in the model and the playing
  // graph.
  key(router, gfx::KeyPress::None, '1', true);
  bench::ui::SettingLine* line = map.node("tanh_saturator")->lines[0].get();
  const gfx::Rect bar = line->bar.bounds();
  const gfx::Point a = line->localToRoot({bar.x + bar.w * 0.5f, bar.centre().y});
  const gfx::Point b = line->localToRoot({bar.x + bar.w * 0.25f, bar.centre().y});
  router.mouseMove(a);
  router.mouseDown(a);
  router.mouseMove(b);
  router.mouseUp(b);
  const float model = bench::findBlock(dsp.model(), "tanh_saturator")->settings[0];
  const float slot = bench::findBlock(dsp.live().latest()->settings(), "tanh_saturator")->settings[0];
  const float want = (float) gsdf::toPlainValue(line->info(), 0.25);
  check(std::fabs(model - want) <= (line->info().maxValue - line->info().minValue) / bar.w && model == slot,
        "the saturator's drive bar dragged to a quarter sets " + std::to_string(model) + " (wanted " + std::to_string(want) +
            "), the playing graph's slot too");
  check(ed.hint().title == "drive" && ed.hint().value == line->valueText(),
        "the hint line names the bar and its value: " + ed.hint().title + " · " + ed.hint().value);
  router.mouseMove(out(map, "in", 1));
  check(ed.hint().title == "in.sidechain", "hovering a port names it: " + ed.hint().title + " · " + ed.hint().value);
}

void phaseShots(const std::string& current, const std::string& prefix);  // below: it needs the menu and key helpers

void shots(const std::string& current, const std::string& prefix, const Size& min, const Size& max) {
  std::printf("the screenshots: current.gsdf open, drive selected\n");
  gfx::EditorHost host;
  for (const Size& s : {min, Size{"100", (uint32_t) bench::ui::kDesignW, (uint32_t) bench::ui::kDesignH}, max}) {
    GsdfDsp dsp;
    dsp.openFile(current);
    std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
    Editor& ed = *static_cast<Editor*>(made.get());
    ed.setBounds({0.0f, 0.0f, (float) s.w, (float) s.h});
    gfx::MouseRouter router(ed);
    click(router, titleOf(ed.map(), "drive"));
    router.mouseMove({1.0f, 1.0f});  // the pointer off the map: the hint line at rest
    const bool big = std::string(s.name) == "max";
    // The largest window's top-left 1600 x 1000 at device scale 1 (the file stays small); the others at device
    // scale 2, the gsdf-style checklist's screenshot scale.
    const gfx::Bitmap bmp = big ? picture(ed, 1.0f, 1600, 1000) : picture(ed, 2.0f);
    const std::string path = prefix + "_" + s.name + ".ppm";
    check(ed.selectedId() == "drive" && writePpm(bmp, path), "wrote " + path);
    if (std::string(s.name) == "100") {
      bench::ui::SettingLine* line = ed.map().node("drive")->lines[0].get();
      router.mouseMove(line->bar.localToRoot(line->bar.localBounds().centre()));
      const std::string hp = prefix + "_100_hint.ppm";
      check(ed.hint().title == "drive" && writePpm(picture(ed, 2.0f), hp),
            "wrote " + hp + ", the hint: " + ed.hint().title + " · " + ed.hint().value + "  " + ed.hint().text);
      phaseShots(current, prefix);
    }
  }
}

// What the owner asked for on 2026-12-06, at the design size: a wire picked up by its input end and moved or let go
// of; a block held over the map drawn there and dropped into the wire under it; the first block wired between in and
// out; an unwired box dragged onto a wire spliced in; a setting reset to its default; the middle button panning over
// a box; the minimap shown with M and moving the view.
void handling(const std::string& current) {
  std::printf("handling: wires by their input end, drops into wires, the first block, reset, middle pan, minimap\n");
  gfx::EditorHost host;
  {
    GsdfDsp dsp;
    check(dsp.openFile(current).empty(), "current.gsdf opens");
    std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
    Editor& ed = *static_cast<Editor*>(made.get());
    ed.setBounds({0.0f, 0.0f, bench::ui::kDesignW, bench::ui::kDesignH});
    gfx::MouseRouter router(ed);
    Map& map = ed.map();
    const std::string keyIn = std::string("duck") + ".key";

    // The key wire picked up at the ducker's key input and let go of on empty space: taken away.
    check(hasWire(dsp.model(), "in.sidechain", keyIn), "the key wire is there to start with");
    const gfx::Point empty = map.localToRoot({4.0f, 4.0f});
    bool lifted = false;
    drag(router, in(map, "duck", 1), empty, [&] { lifted = map.regrabbing() && map.wiring(); });
    check(lifted, "pressing the key input picks its wire up");
    check(!hasWire(dsp.model(), "in.sidechain", keyIn), "let go of on empty space, it is gone: " + wires(dsp.model()));

    // Wired again, then picked up at the key input and dropped on gain's input: moved there.
    drag(router, out(map, "in", 1), in(map, "duck", 1));
    drag(router, in(map, "duck", 1), in(map, "gain"));
    check(hasWire(dsp.model(), "in.sidechain", "gain") && !hasWire(dsp.model(), "in.sidechain", keyIn),
          "dropped on gain's input, the wire moved there: " + wires(dsp.model()));
    // Picked up and dropped back where it was: nothing changes.
    const unsigned serial = dsp.serial();
    drag(router, in(map, "gain"), in(map, "gain"));
    check(dsp.serial() == serial, "picked up and put back, nothing changes");
    drag(router, in(map, "gain"), in(map, "duck", 1));  // back to the key for what follows
    check(hasWire(dsp.model(), "in.sidechain", keyIn), "and back to the key: " + wires(dsp.model()));

    // A saturator from the list held over the gain -> duck wire: drawn there, the wire lit; dropped: inserted.
    gfx::ListBox& list = ed.blockListBox();
    // The wire's middle: between two neighbouring boxes all of it is inside their ports' reach, which a drop does not
    // mind (the nearest wire is taken).
    const gfx::Point onWire = map.mapContent().localToRoot(map.wirePoint("gain", "duck", 0.5f));
    bool ghost = false;
    std::string lit;
    drag(router, listRow(list, rowOf(dsp, "tanh_saturator")), onWire, [&] {
      ghost = map.ghostShown();
      lit = map.ghostTarget();
    });
    check(ghost && lit == Map::wireKey("gain", "duck"), "held over the wire it is drawn there, the wire lit: " + lit);
    check(!map.ghostShown(), "and the outline goes when it is dropped");
    check(hasWire(dsp.model(), "gain", "tanh_saturator") && hasWire(dsp.model(), "tanh_saturator", "duck") &&
              !hasWire(dsp.model(), "gain", "duck"),
          "dropped on the wire, it goes into the signal: gain -> tanh_saturator -> duck: " + wires(dsp.model()));

    // A gain dropped on empty space comes in unwired; its title dragged onto drive -> mix.wet splices it in.
    const gfx::Point space = map.localToRoot({map.localBounds().w * 0.5f, map.localBounds().h - 6.0f});
    drag(router, listRow(list, rowOf(dsp, "gain")), space);
    check(map.node("gain_2") && wires(dsp.model()).find("gain_2") == std::string::npos,
          "dropped on empty space it is unwired: " + ids(dsp.model()) + "; " + wires(dsp.model()));
    if (map.node("gain_2")) {
      const gfx::Point target = map.mapContent().localToRoot(map.wirePoint("drive", "mix.wet", 0.5f));
      drag(router, titleOf(map, "gain_2"), target);
      check(hasWire(dsp.model(), "drive", "gain_2") && hasWire(dsp.model(), "gain_2", "mix.wet") &&
                !hasWire(dsp.model(), "drive", "mix.wet"),
            "an unwired box dragged onto a wire is spliced into it: " + wires(dsp.model()));
    }

    // drive's first setting moved, then reset to its default.
    bench::ui::SettingLine* line = map.node("drive")->lines[0].get();
    const gfx::Rect bar = line->bar.localAreaToRoot(line->bar.localBounds());
    drag(router, {bar.x + bar.w * 0.5f, bar.centre().y}, {bar.x + bar.w * 0.9f, bar.centre().y});
    check(!line->atDefault(), "drive's first setting moved off its default");
    check(static_cast<bool>(line->bar.onContextMenu), "a right click on the bar has a menu");
    line->resetToDefault();
    check(line->atDefault() && bench::findBlock(dsp.model(), "drive")->settings[0] == (float) line->info().defaultValue,
          "reset to default puts the model back at " + std::to_string(line->info().defaultValue));

    // The middle button over a box: the map pans, the box neither moves nor is selected.
    map.clearSelection();
    const gfx::Point grip = titleOf(map, "drive");
    const gfx::Point at0 = map.viewToContent({0.0f, 0.0f});
    const bench::MapPoint pos0 = dsp.nodePosition("drive");
    router.middleDown(grip);
    router.mouseMove({grip.x + 60.0f, grip.y + 25.0f});
    router.middleUp({grip.x + 60.0f, grip.y + 25.0f});
    const gfx::Point at1 = map.viewToContent({0.0f, 0.0f});
    check((at1.x != at0.x || at1.y != at0.y) && dsp.nodePosition("drive").x == pos0.x &&
              dsp.nodePosition("drive").y == pos0.y && map.selection().isEmpty(),
          "a middle drag over drive pans the map, drive stays put and unselected");

    // The minimap: M shows and hides it; a press in its middle centres the view on the middle of what it spans.
    router.setFocus(&map);
    const bool was = map.minimapShown();
    key(router, gfx::KeyPress::None, 'm');
    check(map.minimapShown() != was, "M shows or hides the minimap");
    if (!map.minimapShown()) key(router, gfx::KeyPress::None, 'm');
    map.pan(400.0f, 0.0f);  // the view well off the graph
    gfx::Component* mini = nullptr;
    for (gfx::Component* c : map.children())
      if (dynamic_cast<bench::ui::Minimap*>(c)) mini = c;
    check(mini && insideOf(rootRect(*mini), rootRect(map)), "the minimap sits inside the map");
    if (mini) {
      const gfx::Rect span = map.miniSpan();
      click(router, mini->localToRoot(mini->localBounds().centre()));
      const gfx::Point c = map.viewRect().centre();
      check(std::fabs(c.x - span.centre().x) < 1.0f && std::fabs(c.y - span.centre().y) < 1.0f,
            "a press in the minimap's middle centres the view on what it spans: " + pt(c) + " for " +
                pt(span.centre()));
    }
  }
  {
    // Nothing open: the first block dragged in goes between in and out.
    GsdfDsp dsp;
    std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
    Editor& ed = *static_cast<Editor*>(made.get());
    ed.setBounds({0.0f, 0.0f, bench::ui::kDesignW, bench::ui::kDesignH});
    gfx::MouseRouter router(ed);
    Map& map = ed.map();
    const gfx::Point drop = map.localToRoot({map.localBounds().w * 0.5f, map.localBounds().h - 30.0f});
    drag(router, listRow(ed.blockListBox(), rowOf(dsp, "gain")), drop);
    check(hasWire(dsp.model(), "in", "gain") && hasWire(dsp.model(), "gain", "out") &&
              !hasWire(dsp.model(), "in", "out"),
          "the first block in is wired in -> gain -> out: " + wires(dsp.model()));
  }
}

// A key through the router; whether anything took it.
bool press(gfx::MouseRouter& r, int code, uint32_t ch = 0, bool mod = false, bool shift = false) {
  gfx::KeyPress k;
  k.keyCode = code;
  k.character = ch;
  k.ctrlDown = mod;
  k.shiftDown = shift;
  return r.keyPressed(k);
}

// The popup overlay showing under `c`, or null.
gfx::PopupMenuOverlay* openMenu(gfx::Component& c) {
  if (auto* m = dynamic_cast<gfx::PopupMenuOverlay*>(&c))
    if (m->isOpen()) return m;
  for (gfx::Component* k : c.children())
    if (gfx::PopupMenuOverlay* m = openMenu(*k)) return m;
  return nullptr;
}

bool sameBox(const GsdfDsp& d, const Map& map, const std::string& id) {
  const bench::ui::NodeBox* n = map.nodeAt(id);
  const bench::MapPoint p = d.nodePosition(id);
  return n && n->bounds().x == p.x && n->bounds().y == p.y;
}

// Undo and redo through the window: GSDF Test's current.gsdf at the design size, a fresh history.
void undoRedo(const std::string& current) {
  std::printf("undo and redo through the window\n");
  gfx::EditorHost host;
  GsdfDsp dsp;
  check(dsp.openFile(current).empty(), "current.gsdf opens");
  std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
  Editor& ed = *static_cast<Editor*>(made.get());
  ed.setBounds({0.0f, 0.0f, bench::ui::kDesignW, bench::ui::kDesignH});
  gfx::MouseRouter router(ed);
  Map& map = ed.map();
  router.setFocus(&map);

  check(!press(router, gfx::KeyPress::None, 'z', true) && !press(router, gfx::KeyPress::None, 'z', true, true),
        "with nothing to undo or redo, Mod+Z and Mod+Shift+Z are not consumed");

  // A box dragged, undone, redone.
  const bench::MapPoint was = dsp.nodePosition("drive");
  const gfx::Point grab = titleOf(map, "drive");
  drag(router, grab, {grab.x + 37.0f, grab.y + 23.0f});
  const bench::MapPoint moved = dsp.nodePosition("drive");
  check(moved.x != was.x && moved.y != was.y && dsp.undoSteps() == 1 && dsp.undoLabel() == "move",
        "drive dragged: one step, named move (" + std::to_string(dsp.undoSteps()) + ", " + dsp.undoLabel() + ")");
  check(press(router, gfx::KeyPress::None, 'z', true), "Mod+Z is taken");
  check(dsp.nodePosition("drive").x == was.x && dsp.nodePosition("drive").y == was.y && sameBox(dsp, map, "drive"),
        "Mod+Z puts drive back, model and box");
  check(press(router, gfx::KeyPress::None, 'z', true, true), "Mod+Shift+Z is taken");
  check(dsp.nodePosition("drive").x == moved.x && dsp.nodePosition("drive").y == moved.y && sameBox(dsp, map, "drive"),
        "Mod+Shift+Z moves drive again");
  press(router, gfx::KeyPress::None, 'z', true);

  // A bar dragged through 20 moves: one step; one Mod+Z puts the setting back.
  bench::ui::SettingLine* line = map.node("drive")->lines[0].get();
  const float value = bench::findBlock(dsp.model(), "drive")->settings[0];
  const size_t steps = dsp.undoSteps();
  const gfx::Rect bar = line->bar.localAreaToRoot(line->bar.localBounds());
  router.mouseMove({bar.x + bar.w * 0.5f, bar.centre().y});
  router.mouseDown({bar.x + bar.w * 0.5f, bar.centre().y});
  for (int i = 1; i <= 20; ++i) router.mouseMove({bar.x + bar.w * (0.5f + 0.02f * (float) i), bar.centre().y});
  router.mouseUp({bar.x + bar.w * 0.9f, bar.centre().y});
  check(bench::findBlock(dsp.model(), "drive")->settings[0] != value, "the bar drag moved the setting");
  check(dsp.undoSteps() == steps + 1 && dsp.undoLabel() == "setting",
        "the bar's 20 moves are one step: " + std::to_string(dsp.undoSteps() - steps));
  press(router, gfx::KeyPress::None, 'z', true);
  check(bench::findBlock(dsp.model(), "drive")->settings[0] == value && line->value() == value,
        "one Mod+Z puts the setting back, in the model and on the bar");

  // gain deleted, brought back.
  const std::string wiresWas = wires(dsp.model()), idsWas = ids(dsp.model());
  click(router, titleOf(map, "gain"));
  router.setFocus(&map);
  press(router, gfx::KeyPress::Backspace);
  check(!bench::findBlock(dsp.model(), "gain") && !map.node("gain"), "Backspace removes gain");
  press(router, gfx::KeyPress::None, 'z', true);
  check(wires(dsp.model()) == wiresWas && ids(dsp.model()) == idsWas && map.node("gain") && sameBox(dsp, map, "gain"),
        "Mod+Z brings gain back with its wires, and its box is on the map: " + wires(dsp.model()));

  // O tidies; Mod+Z puts the places back.
  map.clearSelection();
  const gfx::Point duck = titleOf(map, "duck");
  drag(router, duck, {duck.x - 150.0f, duck.y + 90.0f});
  std::map<std::string, bench::MapPoint> old;
  for (const std::string& id : dsp.mapNodes()) old[id] = dsp.nodePosition(id);
  check(press(router, gfx::KeyPress::None, 'o'), "O is taken");
  bool apart = true, changed = false;
  const std::vector<std::string> nodes = dsp.mapNodes();
  for (size_t i = 0; i < nodes.size(); ++i) {
    const bench::MapPoint p = dsp.nodePosition(nodes[i]), ps = bench::nodeSize(dsp.model(), dsp.blockTypes(), nodes[i]);
    changed = changed || p.x != old[nodes[i]].x || p.y != old[nodes[i]].y;
    for (size_t k = i + 1; k < nodes.size(); ++k) {
      const bench::MapPoint q = dsp.nodePosition(nodes[k]), qs = bench::nodeSize(dsp.model(), dsp.blockTypes(), nodes[k]);
      apart = apart && !(p.x < q.x + qs.x && q.x < p.x + ps.x && p.y < q.y + qs.y && q.y < p.y + ps.y);
    }
  }
  check(apart && changed && dsp.undoLabel() == "tidy", "O tidied: no two boxes overlap, the places changed, one step");
  press(router, gfx::KeyPress::None, 'z', true);
  bool back = true;
  for (const std::string& id : nodes)
    back = back && dsp.nodePosition(id).x == old[id].x && dsp.nodePosition(id).y == old[id].y && sameBox(dsp, map, id);
  check(back, "Mod+Z after O puts every box back");

  // The right-click menu: tidy and undo, undo chosen by the keyboard.
  const bench::MapPoint before = dsp.nodePosition("duck");
  drag(router, titleOf(map, "duck"), {titleOf(map, "duck").x + 60.0f, titleOf(map, "duck").y - 20.0f});
  const bench::MapPoint after = dsp.nodePosition("duck");
  check(after.x != before.x, "duck dragged again");
  router.mouseDown(map.localToRoot({4.0f, 4.0f}), 1, false, false, false, true);
  gfx::PopupMenuOverlay* menu = openMenu(ed);
  check(menu != nullptr, "a right click on empty map shows a menu");
  if (menu) {
    bool tidy = false, undo = false;
    for (int i = 0; i < menu->menu().numItems(); ++i) {
      tidy = tidy || menu->menu().itemAt(i).text == "tidy";
      undo = undo || menu->menu().itemAt(i).text == "undo move";
    }
    check(tidy && undo, "the menu has tidy and undo move");
    for (int i = 0; i < 100 && menu->highlighted() < 0; ++i) press(router, gfx::KeyPress::Down);
    for (int i = 0; i < 100 && menu->highlighted() >= 0 &&
                    menu->menu().itemAt(menu->highlighted()).text.rfind("undo", 0) != 0;
         ++i)
      press(router, gfx::KeyPress::Down);
    check(menu->highlighted() >= 0 && menu->menu().itemAt(menu->highlighted()).text == "undo move",
          "Down reaches undo move");
    press(router, gfx::KeyPress::Return);
    check(dsp.nodePosition("duck").x == before.x && dsp.nodePosition("duck").y == before.y && sameBox(dsp, map, "duck") &&
              !openMenu(ed),
          "choosing undo from the menu by the keyboard undoes the move, and the menu closes");
  }
}

// ── Selecting many, copy, cut, paste and duplicate (plan 04-02) ────────────────────────────────────────────────

// An in-memory clipboard shared by the editors that are given it: no test touches the owner's.
struct FakeClip {
  std::string text;
  int sets = 0, gets = 0;
  void install(Map& m) {
    m.clipSet = [this](const std::string& t) {
      text = t;
      ++sets;
      return true;
    };
    m.clipGet = [this](std::string* out) {
      ++gets;
      *out = text;
      return !text.empty();
    };
  }
};

// A drag with Shift held all the way, from `a` to `b`.
void shiftDrag(gfx::MouseRouter& r, gfx::Point a, gfx::Point b) {
  r.mouseMove(a, true);
  r.mouseDown(a, 1, true);
  r.mouseMove({a.x + (b.x - a.x) * 0.5f, a.y + (b.y - a.y) * 0.5f}, true);
  r.mouseMove(b, true);
  r.mouseUp(b, true);
}

bool selectedIs(const Map& map, std::vector<std::string> want) {
  std::vector<std::string> have = map.selection().items();
  std::sort(have.begin(), have.end());
  std::sort(want.begin(), want.end());
  return have == want;
}
std::string selectionText(const Map& map) {
  std::string s;
  for (const std::string& k : map.selection().items()) s += (s.empty() ? "" : ", ") + k;
  return s.empty() ? "nothing" : s;
}

// The item `text` of the open menu chosen by the keyboard; false when the menu or the item is not there.
bool chooseItem(gfx::MouseRouter& router, gfx::Component& ed, const std::string& text) {
  gfx::PopupMenuOverlay* menu = openMenu(ed);
  if (!menu) return false;
  for (int i = 0; i < 100 && menu->highlighted() < 0; ++i) press(router, gfx::KeyPress::Down);
  for (int i = 0; i < 100 && menu->highlighted() >= 0 && menu->menu().itemAt(menu->highlighted()).text != text; ++i)
    press(router, gfx::KeyPress::Down);
  if (menu->highlighted() < 0 || menu->menu().itemAt(menu->highlighted()).text != text) return false;
  press(router, gfx::KeyPress::Return);
  return true;
}
std::vector<std::string> menuTexts(gfx::Component& ed) {
  std::vector<std::string> v;
  if (gfx::PopupMenuOverlay* menu = openMenu(ed))
    for (int i = 0; i < menu->menu().numItems(); ++i) v.push_back(menu->menu().itemAt(i).text);
  return v;
}
bool has(const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); }

// ── Sticky notes (plan 04-03) ──────────────────────────────────────────────────────────────────────────────────

// A window of `size` with current.gsdf open and the map zoomed out to 35 %, so there is empty map right of the graph
// for a note; every note action through the mouse and the keys.
void stickyNotes(const Size& size, const std::string& current) {
  std::printf("sticky notes: window %s\n", size.name);
  namespace ui = bench::ui;
  gfx::EditorHost host;
  GsdfDsp dsp;
  check(dsp.openFile(current).empty(), "current.gsdf opens");
  dsp.setMapView(0.35f, 0.0f, 0.0f);  // the saved view the editor opens with: 35 % (total zoom is not 1 at 2.5x either), from the map's origin (room right of the graph)
  std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
  Editor& ed = *static_cast<Editor*>(made.get());
  ed.setBounds({0.0f, 0.0f, (float) size.w, (float) size.h});
  gfx::MouseRouter router(ed);
  Map& map = ed.map();
  router.setFocus(&map);
  const float z = ed.frame().contentZoom() * map.zoom();
  check(std::fabs(map.zoom() - 0.35f) < 1e-4f, "the map opens at the saved 35 % zoom (" + std::to_string(map.zoom()) + ")");

  // Add: a right click on empty map, "add note" chosen by the keyboard.
  const gfx::Point click1{ui::kMapW + 80.0f, 40.0f};  // map units: right of the laid-out graph
  const gfx::Point rootAt = map.mapContent().localToRoot(click1);
  check(map.hitTest(map.rootToLocal(rootAt)) == &map, "the click is on empty map");
  router.mouseMove(rootAt);
  router.mouseDown(rootAt, 1, false, false, false, true);
  check(has(menuTexts(ed), "add note"), "the empty map's menu offers add note");
  check(chooseItem(router, ed, "add note"), "add note is chosen by the keyboard");
  check(dsp.notes().size() == 1 && dsp.undoLabel() == "add note", "one note added, one step named add note");
  if (dsp.notes().size() != 1) return;
  const std::string id = dsp.notes()[0].id;
  check(std::fabs(dsp.notes()[0].x - click1.x) < 1e-3f && std::fabs(dsp.notes()[0].y - click1.y) < 1e-3f,
        "the note's top-left is at the click: " + pt({dsp.notes()[0].x, dsp.notes()[0].y}) + " for " + pt(click1));
  bench::ui::NoteBox* box = map.noteBox(id);
  check(box != nullptr && box->bounds().x == dsp.notes()[0].x && box->bounds().w == ui::kNoteNewW &&
            box->bounds().h == ui::noteNewH(),
        "its box is on the map, the size of a one-setting block");
  check(map.selection().isSelected(Map::noteKey(id)), "the new note is selected");
  if (!box) return;
  {
    const gfx::Point inside = box->localToRoot({box->localBounds().w * 0.5f, box->localBounds().h * 0.5f});
    const bench::ui::Hint h = map.hintFor(box, map.rootToLocal(inside));
    check(h.title == "note" && h.text.find("double click to write") == 0, "the hint over a note says how to write in it");
  }

  // Write: a double click, two lines, a click away.
  auto centre = [&] { return box->localToRoot({box->localBounds().w * 0.5f, box->localBounds().h * 0.5f}); };
  const gfx::Point away = map.mapContent().localToRoot({ui::kMapW + 80.0f, 300.0f});  // empty map, clear of the note
  click(router, centre(), 2);
  check(box->editing(), "a double click opens the note for writing");
  for (char c : std::string("ab")) key(router, gfx::KeyPress::None, (uint32_t) c);
  key(router, gfx::KeyPress::Return);
  for (char c : std::string("cd")) key(router, gfx::KeyPress::None, (uint32_t) c);
  check(dsp.notes()[0].text.empty(), "nothing is committed while the focus is in the note");
  click(router, away);
  check(!box->editing() && dsp.notes()[0].text == "ab\ncd",
        "a click away commits the two lines: \"" + dsp.notes()[0].text + "\"");
  check(dsp.undoLabel() == "note text" && dsp.undoSteps() == 2, "the words are one step, named note text");

  // Typed n, o, m are words, not commands.
  const bool mini = map.minimapShown();
  const size_t steps = dsp.undoSteps();
  click(router, centre(), 2);
  for (char c : std::string("nom")) key(router, gfx::KeyPress::None, (uint32_t) c);
  check(map.minimapShown() == mini && !openMenu(ed), "n, o, m while writing: no minimap toggle and nothing opens");
  click(router, away);
  check(dsp.notes()[0].text == "ab\ncdnom" && dsp.undoSteps() == steps + 1 && dsp.undoLabel() == "note text",
        "n, o, m went into the text and tidy did not run: \"" + dsp.notes()[0].text + "\"");
  // Escape commits and leaves writing.
  click(router, centre(), 2);
  key(router, gfx::KeyPress::None, (uint32_t) 'x');
  key(router, gfx::KeyPress::Escape);
  check(!box->editing() && dsp.notes()[0].text == "ab\ncdnomx", "Escape commits the words and leaves writing");

  // Move: the edge band dragged by the drag over the zoom.
  const bench::Note was = dsp.notes()[0];
  const gfx::Point band = box->localToRoot({ui::kGap * 0.5f, box->localBounds().h * 0.5f});
  check(map.hitTest(map.rootToLocal(band)) == box, "the edge band is the note's, not the field's");
  const gfx::Point by{36.0f, 18.0f};
  drag(router, band, {band.x + by.x, band.y + by.y});
  const bench::Note moved = dsp.notes()[0];
  check(std::fabs(moved.x - was.x - by.x / z) < 1e-3f && std::fabs(moved.y - was.y - by.y / z) < 1e-3f &&
            moved.w == was.w && moved.h == was.h && dsp.undoLabel() == "move note",
        "the note moved by the drag / zoom: " + pt({moved.x - was.x, moved.y - was.y}) + " for " + pt({by.x / z, by.y / z}));

  // Resize: the grip dragged; then past the smallest size.
  const gfx::Point grip = box->localToRoot({box->localBounds().w - ui::kRowCtl * 0.5f, box->localBounds().h - ui::kRowCtl * 0.5f});
  const gfx::Point grow{30.0f, 21.0f};
  drag(router, grip, {grip.x + grow.x, grip.y + grow.y});
  const bench::Note grown = dsp.notes()[0];
  check(std::fabs(grown.w - moved.w - grow.x / z) < 1e-3f && std::fabs(grown.h - moved.h - grow.y / z) < 1e-3f &&
            grown.x == moved.x && grown.y == moved.y && dsp.undoLabel() == "resize note",
        "the grip grew the note by the drag / zoom: " + pt({grown.w - moved.w, grown.h - moved.h}) + " for " +
            pt({grow.x / z, grow.y / z}));
  const gfx::Point grip2 = box->localToRoot({box->localBounds().w - ui::kRowCtl * 0.5f, box->localBounds().h - ui::kRowCtl * 0.5f});
  drag(router, grip2, {grip2.x - 2000.0f, grip2.y - 2000.0f});
  check(dsp.notes()[0].w == ui::kNoteMinW && dsp.notes()[0].h == ui::kNoteMinH &&
            box->bounds().w == ui::kNoteMinW && box->bounds().h == ui::kNoteMinH,
        "pulled past the smallest size it stops there: " + pt({dsp.notes()[0].w, dsp.notes()[0].h}));
  // At the smallest size, a box asking for smaller with a new place only moves the note: the step says so.
  const bench::Note least = dsp.notes()[0];
  dsp.setNoteBounds(id, least.x + 8.0f, least.y + 8.0f, least.w - 10.0f, least.h - 10.0f);
  check(dsp.notes()[0].w == least.w && dsp.notes()[0].h == least.h && dsp.undoLabel() == "move note",
        "past the smallest size only the place changed, so the step is \"move note\": \"" + dsp.undoLabel() + "\"");

  // Delete and Mod+Z.
  const std::string keep = dsp.notes()[0].text;
  const bench::Note before = dsp.notes()[0];
  click(router, centre());
  check(map.selection().isSelected(Map::noteKey(id)), "a click selects the note");
  press(router, gfx::KeyPress::Delete);
  check(dsp.notes().empty() && !map.noteBox(id) && dsp.undoLabel() == "remove note",
        "Delete removes the note, one step named remove note");
  router.setFocus(&map);
  press(router, gfx::KeyPress::None, 'z', true);
  check(dsp.notes().size() == 1 && dsp.notes()[0].text == keep && dsp.notes()[0].x == before.x &&
            dsp.notes()[0].w == before.w && map.noteBox(id) && map.noteBox(id)->bounds().x == before.x,
        "Mod+Z brings the note back, words, place and size");
  // A right-click on the note: edit text and remove.
  bench::ui::NoteBox* back = map.noteBox(id);
  if (back) {
    router.mouseDown(back->localToRoot({back->localBounds().w * 0.5f, back->localBounds().h * 0.5f}), 1, false, false,
                     false, true);
    check(has(menuTexts(ed), "edit text") && has(menuTexts(ed), "remove"), "a note's own menu has edit text and remove");
    check(chooseItem(router, ed, "edit text") && back->editing(), "edit text opens the note for writing");
    click(router, away);
  }
}

// ── The block search and every command by mouse (plan 04-04) ───────────────────────────────────────────────────

std::vector<std::string> blockIds(const gsdf::ChainFile& file) {
  std::vector<std::string> v;
  for (const gsdf::ChainBlock& b : file.blocks) v.push_back(b.id);
  return v;
}
// The id in `now` that is not in `was`, or empty.
std::string newBlock(const std::vector<std::string>& was, const std::vector<std::string>& now) {
  for (const std::string& id : now)
    if (!has(was, id)) return id;
  return std::string();
}
void typeText(gfx::MouseRouter& r, const std::string& text) {
  for (char c : text) key(r, gfx::KeyPress::None, (uint32_t) c);
}
// A right click at the root point `p`.
void rightClick(gfx::MouseRouter& r, gfx::Point p) {
  r.mouseMove(p);
  r.mouseDown(p, 1, false, false, false, true);
}

// GSDF Test's current.gsdf at the design size with the map at 35 % (room right of the graph): the right-click menu's
// block list, N, the search box and its keys.
void searchAndPicker(const std::string& current) {
  std::printf("search and picker\n");
  namespace ui = bench::ui;
  gfx::EditorHost host;
  GsdfDsp dsp;
  check(dsp.openFile(current).empty(), "current.gsdf opens");
  dsp.setMapView(0.35f, 0.0f, 0.0f);  // as the sticky notes section: room right of the graph
  std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
  Editor& ed = *static_cast<Editor*>(made.get());
  ed.setBounds({0.0f, 0.0f, ui::kDesignW, ui::kDesignH});
  gfx::MouseRouter router(ed);
  Map& map = ed.map();
  router.setFocus(&map);
  const float z = ed.frame().contentZoom() * map.zoom();
  auto titleCentre = [&](const std::string& id) {
    const ui::NodeBox* b = map.nodeAt(id);
    return b ? gfx::Point{b->bounds().x + ui::kBoxW * 0.5f, b->bounds().y + ui::kRowCtl * 0.5f} : gfx::Point{-1e9f, -1e9f};
  };
  auto near = [&](gfx::Point a, gfx::Point b) { return std::fabs(a.x - b.x) * z < 1.0f && std::fabs(a.y - b.y) * z < 1.0f; };

  // The menu: one add per block type, search blocks and tidy; add ducker chosen by the keyboard lands at the click.
  const gfx::Point click1{ui::kMapW + 80.0f, 40.0f};  // map units
  rightClick(router, map.mapContent().localToRoot(click1));
  const std::vector<std::string> items = menuTexts(ed);
  bool every = !dsp.blockTypes().empty();
  std::string missing;
  for (const gsdf::BlockType* t : dsp.blockTypes())
    if (!has(items, "add " + bench::spoken(t->label))) {
      every = false;
      missing += " " + bench::spoken(t->label);
    }
  check(every, "the menu has one add <label> per block type (" + std::to_string(dsp.blockTypes().size()) + ")" +
                   (missing.empty() ? "" : ", missing" + missing));
  check(has(items, "search blocks\xE2\x80\xA6") && has(items, "tidy"), "and search blocks\xE2\x80\xA6 and tidy");
  std::vector<std::string> was = blockIds(dsp.model());
  check(chooseItem(router, ed, "add ducker"), "add ducker chosen by the keyboard");
  std::string id = newBlock(was, blockIds(dsp.model()));
  const gsdf::ChainBlock* made1 = id.empty() ? nullptr : bench::findBlock(dsp.model(), id);
  check(made1 && made1->block == "ducker" && map.nodeAt(id), "a ducker (" + id + ") is on the map");
  check(!id.empty() && near(titleCentre(id), click1),
        "its title centre is at the click, within 1 view px: " + pt(titleCentre(id)) + " for " + pt(click1));
  router.setFocus(&map);
  press(router, gfx::KeyPress::None, 'z', true);
  check(blockIds(dsp.model()) == was, "Mod+Z takes it away");

  // N with the pointer over empty map: the box at the pointer, inside the map.
  const gfx::Point at{ui::kMapW + 120.0f, 120.0f};  // map units, empty
  const gfx::Point rootPointer = map.mapContent().localToRoot(at);
  router.mouseMove(rootPointer);
  check(press(router, gfx::KeyPress::None, 'n') && map.searchOpen(), "N opens the search box");
  const gfx::Point pv = map.rootToLocal(rootPointer);
  const gfx::Rect sb = map.searchBox().bounds();
  const float wantX = std::max(0.0f, std::min(pv.x, map.localBounds().w - ui::kBoxW));
  const float wantY = std::max(0.0f, std::min(pv.y, map.localBounds().h - ui::kRowCtl));
  check(insideOf(sb, map.localBounds()) && std::fabs(sb.x - wantX) < 1e-3f && std::fabs(sb.y - wantY) < 1e-3f &&
            sb.w == ui::kBoxW,
        "the box is inside the map, kBoxW wide, at the pointer: " + pt({sb.x, sb.y}) + " for " + pt({wantX, wantY}));
  check(map.searchMatches().size() == dsp.blockTypes().size(), "empty text lists every type");
  typeText(router, "duc");
  check(map.searchText() == "duc" && !map.searchMatches().empty() && map.searchMatches().front() == "ducker",
        "typing d, u, c makes ducker the top match (" + std::to_string(map.searchMatches().size()) + " match)");
  check(!map.searchBox().rows().empty() && map.searchBox().rows()[0].label == "ducker", "and the first row shows ducker");
  was = blockIds(dsp.model());
  key(router, gfx::KeyPress::Return);
  id = newBlock(was, blockIds(dsp.model()));
  check(!id.empty() && bench::findBlock(dsp.model(), id)->block == "ducker" && !map.searchOpen(),
        "Return adds a ducker (" + id + ") and closes the box");
  check(!id.empty() && near(titleCentre(id), at),
        "at the pointer, within 1 view px: " + pt(titleCentre(id)) + " for " + pt(at));
  press(router, gfx::KeyPress::None, 'z', true);
  check(blockIds(dsp.model()) == was, "one Mod+Z removes it");

  // A prefix match comes before a containing one, in block-list order.
  {
    const std::vector<std::string> m = map.matchBlocks("d");
    bool order = !m.empty();
    size_t firstContains = m.size();
    for (size_t i = 0; i < m.size(); ++i) {
      const gsdf::BlockType* t = bench::typeOf(dsp.blockTypes(), m[i]);
      const bool starts = bench::spoken(t->label).find('d') == 0 || bench::spoken(t->id).find('d') == 0;
      if (!starts && firstContains == m.size()) firstContains = i;
      if (starts && firstContains != m.size()) order = false;
    }
    check(order && m.size() > 1 && firstContains > 0, "d lists the types starting with d before those containing it (" +
                                                        std::to_string(firstContains) + " of " + std::to_string(m.size()) + ")");
    check(map.matchBlocks("DUC") == map.matchBlocks("duc") && map.matchBlocks("zzzz").empty(),
          "matching ignores case, and a nonsense text matches nothing");
  }

  // Return adds the TOP of several matches, not the last: with just d typed, the block list's first d-type.
  {
    const std::vector<std::string> m = map.matchBlocks("d");
    router.mouseMove(rootPointer);
    press(router, gfx::KeyPress::None, 'n');
    typeText(router, "d");
    key(router, gfx::KeyPress::Return);
    id = newBlock(was, blockIds(dsp.model()));
    const gsdf::ChainBlock* b = id.empty() ? nullptr : bench::findBlock(dsp.model(), id);
    check(m.size() > 1 && b && b->block == m.front() && b->block != m.back(),
          "d matches " + std::to_string(m.size()) + " types and Return adds the top one (" + (m.empty() ? "" : m.front()) + "), got " +
              (b ? b->block : std::string("nothing")));
    press(router, gfx::KeyPress::None, 'z', true);
  }

  // N then o: a letter in the field, no tidy; Escape closes with nothing added.
  const std::string before = gsdf::chainText(dsp.model(), dsp.blockTypes()) + dsp.mapText(false);
  const size_t steps = dsp.undoSteps();
  router.mouseMove(rootPointer);
  press(router, gfx::KeyPress::None, 'n');
  typeText(router, "o");
  check(map.searchOpen() && map.searchText() == "o" && dsp.undoSteps() == steps &&
            gsdf::chainText(dsp.model(), dsp.blockTypes()) + dsp.mapText(false) == before,
        "N, then o: the box holds \"o\" and the map is not tidied");
  key(router, gfx::KeyPress::Escape);
  check(!map.searchOpen() && dsp.undoSteps() == steps && blockIds(dsp.model()) == was, "Escape closes it with nothing added");
  {
    // The keys are the map's once more: a box dragged out of place, O puts it back in line (a step named tidy).
    const gfx::Point g = titleOf(map, "duck");
    drag(router, g, {g.x - 150.0f, g.y + 90.0f});
    router.setFocus(&map);
    check(press(router, gfx::KeyPress::None, 'o') && dsp.undoLabel() == "tidy", "and O tidies again: the keys are the map's once more");
    press(router, gfx::KeyPress::None, 'z', true);
    press(router, gfx::KeyPress::None, 'z', true);
  }

  // N, zzz, Return: nothing added, the box stays open.
  router.mouseMove(rootPointer);
  press(router, gfx::KeyPress::None, 'n');
  typeText(router, "zzz");
  const size_t steps2 = dsp.undoSteps();
  key(router, gfx::KeyPress::Return);
  check(map.searchOpen() && map.searchMatches().empty() && blockIds(dsp.model()) == was && dsp.undoSteps() == steps2,
        "zzz then Return: no match, nothing added, the box stays open");
  key(router, gfx::KeyPress::Escape);

  // A click on a listed row adds that one; a click elsewhere closes.
  router.mouseMove(rootPointer);
  press(router, gfx::KeyPress::None, 'n');
  typeText(router, "duc");
  if (!map.searchBox().rows().empty()) {
    const gfx::Point row = map.searchBox().localToRoot({40.0f, ui::kRowCtl * 1.5f});
    click(router, row);
    id = newBlock(was, blockIds(dsp.model()));
    check(!id.empty() && bench::findBlock(dsp.model(), id)->block == "ducker" && !map.searchOpen() && near(titleCentre(id), at),
          "a click on the listed ducker adds it at the pointer and closes the box");
    press(router, gfx::KeyPress::None, 'z', true);
  } else {
    check(false, "the box lists a row to click");
  }
  router.mouseMove(rootPointer);
  press(router, gfx::KeyPress::None, 'n');
  click(router, map.mapContent().localToRoot({ui::kMapW + 80.0f, 300.0f}));  // empty map, inside the window
  check(!map.searchOpen() && blockIds(dsp.model()) == was, "a click elsewhere closes the box with nothing added");

  // search blocks... from the menu opens it at the click.
  rightClick(router, map.mapContent().localToRoot(click1));
  check(chooseItem(router, ed, "search blocks\xE2\x80\xA6") && map.searchOpen(), "search blocks\xE2\x80\xA6 from the menu opens the box");
  const gfx::Point clickView = map.contentToView(click1);
  const gfx::Rect sb2 = map.searchBox().bounds();
  check(std::fabs(sb2.x - clickView.x) < 1e-3f && std::fabs(sb2.y - clickView.y) < 1e-3f && insideOf(sb2, map.localBounds()),
        "at the click: " + pt({sb2.x, sb2.y}) + " for " + pt(clickView));
  typeText(router, "duc");
  key(router, gfx::KeyPress::Return);
  id = newBlock(was, blockIds(dsp.model()));
  check(!id.empty() && near(titleCentre(id), click1), "and Return adds the ducker at the click");
}

// ── bench_commands: every command in the table by mouse, doing what its key does ──

enum class Where { EmptyMap, Block };
enum class Via { Key, Menu, Switch };

// Everything a command can move, as one string: the graph and the map's places, the selection, the clipboard, the notes,
// the minimap, the view, the search box.
std::string stateOf(GsdfDsp& dsp, Map& map, const FakeClip& clip) {
  std::string s = gsdf::chainText(dsp.model(), dsp.blockTypes());
  s.push_back('\0');
  s += dsp.mapText(false);
  std::vector<std::string> sel = map.selection().items();
  std::sort(sel.begin(), sel.end());
  s += "|sel:";
  for (const std::string& k : sel) s += k + ",";
  const gfx::Point tl = map.viewToContent({0.0f, 0.0f});
  char b[160];
  std::snprintf(b, sizeof(b), "|mini:%d|view:%.4f %.4f %.4f", map.minimapShown() ? 1 : 0, map.zoom(), tl.x, tl.y);
  s += b;
  const gfx::Rect r = map.searchBox().bounds();
  std::snprintf(b, sizeof(b), "|search:%d %.4f %.4f %.4f %.4f ", map.searchOpen() ? 1 : 0, r.x, r.y, r.w, r.h);
  s += b + map.searchText();
  s += "|clip:" + clip.text;
  for (const bench::Note& n : dsp.notes()) {
    std::snprintf(b, sizeof(b), "|note:%.4f %.4f %.4f %.4f ", n.x, n.y, n.w, n.h);
    s += b + n.text;
  }
  return s;
}

struct CommandRun {
  std::string before, after, item, problem;
};

// A fresh window; command `id` set up so it can run, then run by `via`. A command with no setup here fails the test: a
// command added to the table must bring its own.
CommandRun runCommand(const std::string& current, int id, Via via) {
  namespace ui = bench::ui;
  CommandRun run;
  gfx::EditorHost host;
  GsdfDsp dsp;
  if (!dsp.openFile(current).empty()) {
    run.problem = "current.gsdf did not open";
    return run;
  }
  dsp.setMapView(0.35f, 0.0f, 0.0f);  // room right of the graph for a click on empty map
  std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
  Editor& ed = *static_cast<Editor*>(made.get());
  ed.setBounds({0.0f, 0.0f, ui::kDesignW, ui::kDesignH});
  FakeClip clip;
  Map& map = ed.map();
  clip.install(map);
  gfx::MouseRouter router(ed);
  router.setFocus(&map);
  const gfx::Point P = map.mapContent().localToRoot({ui::kMapW + 80.0f, 40.0f});  // empty map

  Where where = Where::EmptyMap;
  std::string target = "drive";  // the block a Block command's menu opens on
  switch (id) {
    case Map::kUndo: {
      const gfx::Point g = titleOf(map, "drive");
      drag(router, g, {g.x + 37.0f, g.y + 23.0f});  // a move to undo
      break;
    }
    case Map::kRedo: {
      const gfx::Point g = titleOf(map, "drive");
      drag(router, g, {g.x + 37.0f, g.y + 23.0f});
      router.setFocus(&map);
      press(router, gfx::KeyPress::None, 'z', true);  // undone: something to redo
      break;
    }
    case Map::kTidy: {
      const gfx::Point g = titleOf(map, "duck");
      drag(router, g, {g.x - 150.0f, g.y + 90.0f});  // out of its place
      break;
    }
    case Map::kMinimap: break;
    case Map::kRemove:
    case Map::kBypass:
    case Map::kCopy:
      click(router, titleOf(map, "drive"));
      where = Where::Block;
      break;
    case Map::kFitAll:
      drag(router, P, {P.x + 30.0f, P.y + 20.0f});  // the view moved off the fit
      break;
    case Map::kSelectAll:
      map.clearSelection();
      break;
    case Map::kCut:
      click(router, titleOf(map, "mix"));
      click(router, titleOf(map, "gain"), 1, true);
      target = "gain";
      where = Where::Block;
      break;
    case Map::kPaste: clip.text = dsp.copyText({"drive", "gain"}); break;
    case Map::kDuplicate:
      click(router, titleOf(map, "duck"));
      target = "duck";
      where = Where::Block;
      break;
    case Map::kAddNote: break;
    case Map::kSearch: break;
    default:
      run.problem = "no setup for this command in bench_commands: add one to runCommand's switch";
      return run;
  }
  router.setFocus(&map);
  run.before = stateOf(dsp, map, clip);

  if (via == Via::Switch) {
    ui::NodeBox* n = map.node(target);
    if (!n) {
      run.problem = "no block to click the switch of";
      return run;
    }
    click(router, n->bypass.localToRoot(n->bypass.localBounds().centre()));
    run.item = "the block's switch";
  } else if (via == Via::Menu) {
    const gfx::Point at = where == Where::Block ? titleOf(map, target) : P;
    rightClick(router, at);
    gfx::PopupMenuOverlay* menu = openMenu(ed);
    if (!menu) {
      run.problem = "no menu opened";
      return run;
    }
    for (int i = 0; i < menu->menu().numItems(); ++i)
      if (menu->menu().itemAt(i).id == Map::menuItemOf(id)) {
        run.item = menu->menu().itemAt(i).text;
        if (!menu->menu().itemAt(i).enabled) run.problem = "its menu item \"" + run.item + "\" is greyed out";
      }
    if (run.item.empty()) {
      run.problem = std::string("no item in the ") + (where == Where::Block ? "block's" : "empty map's") + " menu";
      press(router, gfx::KeyPress::Escape);
      return run;
    }
    if (!run.problem.empty()) return run;
    if (!chooseItem(router, ed, run.item)) {
      run.problem = "the item \"" + run.item + "\" could not be chosen by the keyboard";
      return run;
    }
  } else {
    if (where == Where::EmptyMap) router.mouseMove(P);  // the pointer where the click would be
    const std::vector<gsdf::Shortcut> keys = map.commands().shortcutsFor(id);
    if (keys.empty()) {
      map.invokeCommand(id);  // no key: the command invoked by id, as the menu does
    } else {
      gfx::KeyPress k;
      k.keyCode = keys[0].keyCode;
      k.character = keys[0].character;
      k.ctrlDown = keys[0].ctrl;
      k.shiftDown = keys[0].shift;
      k.altDown = keys[0].alt;
      router.keyPressed(k);
    }
  }
  run.after = stateOf(dsp, map, clip);
  return run;
}

int commandsMode(const std::string& current) {
  std::printf("every command in the map's table by mouse, doing what its key does\n");
  std::vector<int> ids;
  {
    gfx::EditorHost host;
    GsdfDsp dsp;
    dsp.openFile(current);
    std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
    ids = static_cast<Editor*>(made.get())->map().commands().commandIds();
  }
  check(ids.size() >= 14, "the table holds " + std::to_string(ids.size()) + " commands");
  gsdf::CommandManager table;
  for (int id : ids) {
    gfx::EditorHost host;
    GsdfDsp dsp;
    dsp.openFile(current);
    std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
    Map& m = static_cast<Editor*>(made.get())->map();
    const std::string name = m.commands().commandInfo(id)->name;
    std::string keys;
    for (const gsdf::Shortcut& s : m.commands().shortcutsFor(id)) keys += (keys.empty() ? "" : " / ") + s.describe();
    const std::string tag = "command " + std::to_string(id) + " " + name;

    const CommandRun key = runCommand(current, id, Via::Key);
    if (!key.problem.empty()) {
      check(false, tag + ": " + key.problem);
      continue;
    }
    check(key.after != key.before, tag + ": its key changes something (state moved)");
    const CommandRun menu = runCommand(current, id, Via::Menu);
    if (!menu.problem.empty()) {
      check(false, tag + ": " + menu.problem);
      continue;
    }
    std::printf("command %d %s: menu %s, same as %s\n", id, name.c_str(), menu.item.c_str(),
                keys.empty() ? "invoking it by id (it has no key)" : keys.c_str());
    check(menu.after == key.after, tag + ": the menu item gives what the key gives" +
                                       (menu.after == key.after ? "" : "\n    key:  " + key.after + "\n    menu: " + menu.after));
    if (id == Map::kBypass) {
      const CommandRun sw = runCommand(current, id, Via::Switch);
      check(sw.problem.empty() && sw.after.substr(0, sw.after.find("|sel:")) == key.after.substr(0, key.after.find("|sel:")),
            tag + ": the block's switch gives the same graph as the key" + (sw.problem.empty() ? "" : ": " + sw.problem));
    }
  }
  std::printf("%s (%d failed)\n", g_fail == 0 ? "BENCH COMMANDS PASSED" : "BENCH COMMANDS FAILED", g_fail);
  return g_fail == 0 ? 0 : 1;
}

// The pictures of this phase's screens at the design size, device scale 2 (the style checklist's scale): the empty map's
// menu, the search box with "duc" typed, a Shift-drag box half drawn over two blocks, a two-line note next to drive.
void phaseShots(const std::string& current, const std::string& prefix) {
  namespace ui = bench::ui;
  auto fresh = [&](GsdfDsp& dsp, gfx::EditorHost& host, std::unique_ptr<gfx::AudioProcessorEditor>& made) {
    dsp.openFile(current);
    made = dsp.createEditor(host);
    Editor& ed = *static_cast<Editor*>(made.get());
    ed.setBounds({0.0f, 0.0f, ui::kDesignW, ui::kDesignH});
    return &ed;
  };
  auto write = [&](Editor& ed, const char* name) {
    const std::string path = prefix + "_" + name + ".ppm";
    check(writePpm(picture(ed, 2.0f), path), "wrote " + path);
  };
  {  // the menu
    gfx::EditorHost host;
    GsdfDsp dsp;
    std::unique_ptr<gfx::AudioProcessorEditor> made;
    Editor& ed = *fresh(dsp, host, made);
    gfx::MouseRouter router(ed);
    router.setFocus(&ed.map());
    rightClick(router, ed.map().localToRoot({24.0f, 24.0f}));
    check(openMenu(ed) != nullptr, "the empty map's menu is open for its picture");
    write(ed, "menu");
  }
  {  // the search box
    gfx::EditorHost host;
    GsdfDsp dsp;
    std::unique_ptr<gfx::AudioProcessorEditor> made;
    Editor& ed = *fresh(dsp, host, made);
    gfx::MouseRouter router(ed);
    router.setFocus(&ed.map());
    router.mouseMove(ed.map().localToRoot({24.0f, 24.0f}));
    press(router, gfx::KeyPress::None, 'n');
    typeText(router, "duc");
    check(ed.map().searchOpen() && ed.map().searchText() == "duc", "the search box holds duc for its picture");
    write(ed, "search");
  }
  {  // the selection box, half drawn over mix and duck
    gfx::EditorHost host;
    GsdfDsp dsp;
    std::unique_ptr<gfx::AudioProcessorEditor> made;
    Editor& ed = *fresh(dsp, host, made);
    Map& map = ed.map();
    gfx::MouseRouter router(ed);
    const bench::MapPoint mixAt = dsp.nodePosition("mix"), duckAt = dsp.nodePosition("duck");
    const bench::MapPoint duckSize = bench::nodeSize(dsp.model(), dsp.blockTypes(), "duck");
    const gfx::Point from = map.mapContent().localToRoot({mixAt.x - ui::kColGap * 0.5f, ui::kPad * 0.5f});
    const gfx::Point to = map.mapContent().localToRoot({duckAt.x + duckSize.x * 0.5f, duckAt.y + duckSize.y + ui::kPad * 0.5f});
    router.mouseMove(from, true);
    router.mouseDown(from, 1, true);
    router.mouseMove({from.x + (to.x - from.x) * 0.5f, from.y + (to.y - from.y) * 0.5f}, true);
    router.mouseMove(to, true);  // the button is still down: the box is drawn
    write(ed, "select");
    router.mouseUp(to, true);
  }
  {  // a two-line note beside drive, selected
    gfx::EditorHost host;
    GsdfDsp dsp;
    std::unique_ptr<gfx::AudioProcessorEditor> made;
    Editor& ed = *fresh(dsp, host, made);
    Map& map = ed.map();
    gfx::MouseRouter router(ed);
    router.setFocus(&map);
    const bench::MapPoint d = dsp.nodePosition("drive"), size = bench::nodeSize(dsp.model(), dsp.blockTypes(), "drive");
    rightClick(router, map.mapContent().localToRoot({d.x, d.y + size.y + ui::kPad}));
    chooseItem(router, ed, "add note");
    if (dsp.notes().size() == 1) {
      ui::NoteBox* box = map.noteBox(dsp.notes()[0].id);
      click(router, box->localToRoot(box->localBounds().centre()), 2);
      typeText(router, "the dry path");
      key(router, gfx::KeyPress::Return);
      typeText(router, "stays quiet");
      click(router, box->localToRoot({ui::kGap * 0.5f, box->localBounds().h * 0.5f}));  // the edge band: selects, leaves writing
      check(box->selected() && !box->editing() && dsp.notes()[0].text == "the dry path\nstays quiet",
            "the note holds two lines and is selected for its picture: \"" + dsp.notes()[0].text + "\"");
    } else {
      check(false, "a note was added for its picture");
    }
    write(ed, "note");
  }
}

void selectingAndCopying(const std::string& current) {
  std::printf("selecting and copying\n");
  gfx::EditorHost host;
  FakeClip clip;
  GsdfDsp dsp1, dsp2;
  check(dsp1.openFile(current).empty() && dsp2.openFile(current).empty(), "current.gsdf opens in two Benches");
  check(dsp1.setSetting("mix", 0, 35.0f) && dsp1.setSetting("gain", 0, -4.0f), "editor 1's mix and gain are retuned");
  std::unique_ptr<gfx::AudioProcessorEditor> made1 = dsp1.createEditor(host), made2 = dsp2.createEditor(host);
  Editor& ed1 = *static_cast<Editor*>(made1.get());
  Editor& ed2 = *static_cast<Editor*>(made2.get());
  ed1.setBounds({0.0f, 0.0f, bench::ui::kDesignW, bench::ui::kDesignH});
  ed2.setBounds({0.0f, 0.0f, bench::ui::kDesignW, bench::ui::kDesignH});
  // The fakes go in before any key or menu: the default clipboard (the owner's) is never reached.
  Map& map1 = ed1.map();
  Map& map2 = ed2.map();
  clip.install(map1);
  clip.install(map2);
  gfx::MouseRouter r1(ed1), r2(ed2);
  r1.setFocus(&map1);
  r2.setFocus(&map2);

  // Shift-click adds; a Shift-drag box adds what it touches.
  click(r1, titleOf(map1, "drive"));
  click(r1, titleOf(map1, "gain"), 1, true);
  check(selectedIs(map1, {"drive", "gain"}), "click drive, Shift-click gain: both selected: " + selectionText(map1));
  const float gap = bench::ui::kColGap, pad = bench::ui::kPad;
  const bench::MapPoint mixAt = dsp1.nodePosition("mix"), duckAt = dsp1.nodePosition("duck");
  const bench::MapPoint duckSize = bench::nodeSize(dsp1.model(), dsp1.blockTypes(), "duck");
  float lowest = 0.0f;
  for (const char* id : {"mix", "duck"})
    lowest = std::max(lowest, dsp1.nodePosition(id).y + bench::nodeSize(dsp1.model(), dsp1.blockTypes(), id).y);
  // From the empty gutter left of mix, above the top row, to the gutter right of duck, below mix and duck.
  const gfx::Point from = map1.mapContent().localToRoot({mixAt.x - gap * 0.5f, pad * 0.5f});
  const gfx::Point to = map1.mapContent().localToRoot({duckAt.x + duckSize.x + gap * 0.5f, lowest + pad * 0.5f});
  check(map1.hitTest(map1.rootToLocal(from)) == &map1 && map1.hitTest(map1.rootToLocal(to)) == &map1,
        "the box's corners are on empty map");
  const gfx::Point panBefore = map1.viewToContent({0.0f, 0.0f});
  shiftDrag(r1, from, to);
  check(selectedIs(map1, {"drive", "gain", "mix", "duck"}),
        "a Shift-drag box over mix and duck makes all four selected: " + selectionText(map1));
  const gfx::Point panAfter = map1.viewToContent({0.0f, 0.0f});
  check(panBefore.x == panAfter.x && panBefore.y == panAfter.y, "the Shift-drag selected and did not pan");
  drag(r1, from, {from.x + 30.0f, from.y});
  const gfx::Point panned = map1.viewToContent({0.0f, 0.0f});
  check(panned.x != panAfter.x, "a plain drag on the same empty map still pans");

  // Mod+A.
  map1.clearSelection();
  check(press(r1, gfx::KeyPress::None, 'a', true), "Mod+A is taken");
  check(selectedIs(map1, {"mix", "drive", "gain", "duck"}), "Mod+A selects every block, not in or out: " + selectionText(map1));

  // Copy from editor 1, paste into editor 2 at its pointer.
  click(r1, titleOf(map1, "mix"));
  click(r1, titleOf(map1, "gain"), 1, true);
  check(press(r1, gfx::KeyPress::None, 'c', true) && clip.sets == 1 && clip.text.rfind(bench::kClipTag, 0) == 0,
        "Mod+C puts Copy's text on the clipboard");
  const size_t steps1 = dsp1.undoSteps();
  check(dsp1.undoSteps() == steps1 && selectedIs(map1, {"mix", "gain"}), "copy changed nothing");
  const gfx::Point over = map2.localToRoot({map2.localBounds().w * 0.4f, map2.localBounds().h * 0.6f});
  r2.mouseMove(over);
  const size_t steps2 = dsp2.undoSteps();
  check(press(r2, gfx::KeyPress::None, 'v', true), "Mod+V is taken");
  const gsdf::ChainBlock* pm = bench::findBlock(dsp2.model(), "mix_2");
  const gsdf::ChainBlock* pg = bench::findBlock(dsp2.model(), "gain_2");
  check(pm && pg && pm->settings[0] == 35.0f && pg->settings[0] == -4.0f,
        "editor 2 has mix_2 and gain_2 with editor 1's settings: " + ids(dsp2.model()));
  check(hasWire(dsp2.model(), "mix_2", "gain_2"), "and the wire between them: " + wires(dsp2.model()));
  check(selectedIs(map2, {"mix_2", "gain_2"}) && dsp2.undoSteps() == steps2 + 1,
        "the pasted blocks are selected, one step: " + selectionText(map2));
  if (pm && pg && map2.node("mix_2")) {
    const gfx::Point want = map2.viewToContent(map2.rootToLocal(over));
    const bench::MapPoint a = dsp2.nodePosition("mix_2"), b = dsp2.nodePosition("gain_2");
    const bench::MapPoint o1 = dsp1.nodePosition("mix"), o2 = dsp1.nodePosition("gain");
    check(std::fabs(std::min(a.x, b.x) - want.x) < 1e-3f && std::fabs(std::min(a.y, b.y) - want.y) < 1e-3f &&
              std::fabs((b.x - a.x) - (o2.x - o1.x)) < 1e-3f && std::fabs((b.y - a.y) - (o2.y - o1.y)) < 1e-3f,
          "the group's top-left is at the pointer, its boxes as far apart as in editor 1: " + pt({a.x, a.y}) + " " + pt({b.x, b.y}));
  }
  check(dsp1.undoSteps() == steps1, "editor 1 is untouched by the paste");
  // With the pointer off the map the paste goes to the view's centre.
  r2.mouseMove({1.0f, 1.0f});
  press(r2, gfx::KeyPress::None, 'v', true);
  const gfx::Point centre = map2.viewToContent({map2.localBounds().w * 0.5f, map2.localBounds().h * 0.5f});
  if (const gsdf::ChainBlock* third = bench::findBlock(dsp2.model(), "mix_3")) {
    (void) third;
    const bench::MapPoint a = dsp2.nodePosition("mix_3"), b = dsp2.nodePosition("gain_3");
    check(std::fabs(std::min(a.x, b.x) - centre.x) < 1e-3f && std::fabs(std::min(a.y, b.y) - centre.y) < 1e-3f,
          "a paste with the pointer off the map goes to the view's centre: " + pt({a.x, a.y}) + " for " + pt(centre));
  } else {
    check(false, "a second paste made mix_3: " + ids(dsp2.model()));
  }

  // Mod+X takes the selection away; Mod+Z brings it back.
  const std::string idsWas = ids(dsp1.model()), wiresWas = wires(dsp1.model());
  const int setsBefore = clip.sets;
  check(press(r1, gfx::KeyPress::None, 'x', true), "Mod+X is taken");
  check(!bench::findBlock(dsp1.model(), "mix") && !bench::findBlock(dsp1.model(), "gain") && !map1.node("mix") &&
            !map1.node("gain") && clip.sets == setsBefore + 1,
        "Mod+X removes mix and gain and fills the clipboard: " + ids(dsp1.model()));
  check(press(r1, gfx::KeyPress::None, 'z', true) && ids(dsp1.model()) == idsWas && wires(dsp1.model()) == wiresWas &&
            map1.node("mix") && map1.node("gain"),
        "Mod+Z brings them back with their wires: " + wires(dsp1.model()));

  // Mod+D: copies fed from the same places.
  click(r1, titleOf(map1, "mix"));
  click(r1, titleOf(map1, "gain"), 1, true);
  check(press(r1, gfx::KeyPress::None, 'd', true), "Mod+D is taken");
  check(hasWire(dsp1.model(), "in", "mix_2.dry") && hasWire(dsp1.model(), "drive", "mix_2.wet") &&
            hasWire(dsp1.model(), "mix_2", "gain_2"),
        "mix_2 is fed from in and drive, and gain_2 from mix_2: " + wires(dsp1.model()));
  bool leaves = false;
  for (const gsdf::ChainWire& w : dsp1.model().wires) leaves = leaves || w.from == "gain_2" || (w.from == "mix_2" && w.to != "gain_2");
  check(!leaves && selectedIs(map1, {"mix_2", "gain_2"}), "nothing leaves the copies; they are selected: " + selectionText(map1));
  press(r1, gfx::KeyPress::None, 'z', true);
  check(!map1.node("mix_2") && ids(dsp1.model()) == idsWas, "Mod+Z removes the copies");

  // The right-click items.
  r1.mouseDown(map1.localToRoot({4.0f, 4.0f}), 1, false, false, false, true);
  std::vector<std::string> items = menuTexts(ed1);
  check(has(items, "paste") && has(items, "select all"), "the empty-map menu has paste and select all");
  check(chooseItem(r1, ed1, "select all") && selectedIs(map1, {"mix", "drive", "gain", "duck"}),
        "choosing select all selects every block: " + selectionText(map1));
  const gfx::Point clickAt = map1.localToRoot({map1.localBounds().w * 0.6f, map1.localBounds().h - 8.0f});
  const std::string idsBeforePaste = ids(dsp1.model());
  r1.mouseDown(clickAt, 1, false, false, false, true);
  check(chooseItem(r1, ed1, "paste"), "paste is in the menu and chosen");
  if (const gsdf::ChainBlock* pasted = bench::findBlock(dsp1.model(), "mix_2")) {
    (void) pasted;
    const gfx::Point want = map1.viewToContent(map1.rootToLocal(clickAt));
    const bench::MapPoint a = dsp1.nodePosition("mix_2"), b = dsp1.nodePosition("gain_2");
    check(std::fabs(std::min(a.x, b.x) - want.x) < 1e-3f && std::fabs(std::min(a.y, b.y) - want.y) < 1e-3f,
          "the menu's paste lands at the click, not the pointer: " + pt({a.x, a.y}) + " for " + pt(want));
  } else {
    check(false, "the menu's paste made mix_2: " + idsBeforePaste + " -> " + ids(dsp1.model()));
  }
  press(r1, gfx::KeyPress::None, 'z', true);
  click(r1, titleOf(map1, "mix"));
  click(r1, titleOf(map1, "gain"), 1, true);
  const gfx::Point onDuck = titleOf(map1, "duck");
  r1.mouseDown(onDuck, 1, false, false, false, true);
  check(selectedIs(map1, {"duck"}), "a right click on a block that is not selected selects it alone: " + selectionText(map1));
  items = menuTexts(ed1);
  check(has(items, "copy") && has(items, "cut") && has(items, "duplicate") && has(items, "remove") && has(items, "bypass"),
        "the block menu has bypass, copy, cut, duplicate and remove");
  check(chooseItem(r1, ed1, "duplicate") && bench::findBlock(dsp1.model(), "duck_2") && selectedIs(map1, {"duck_2"}),
        "choosing duplicate copies duck: " + ids(dsp1.model()));
  press(r1, gfx::KeyPress::None, 'z', true);
  click(r1, titleOf(map1, "mix"));
  click(r1, titleOf(map1, "gain"), 1, true);
  r1.mouseDown(titleOf(map1, "gain"), 1, false, false, false, true);
  check(selectedIs(map1, {"mix", "gain"}) && chooseItem(r1, ed1, "remove") && !bench::findBlock(dsp1.model(), "mix") &&
            !bench::findBlock(dsp1.model(), "gain"),
        "a right click on a selected block keeps the selection, and remove takes the whole selection: " + ids(dsp1.model()));
  press(r1, gfx::KeyPress::None, 'z', true);

  // The hints, and that each fits the footer at the design width (the smallest window shows the design at 0.9).
  const float room = bench::ui::kDesignW - 2.0f * bench::ui::kInset;
  auto widthOf = [&](const bench::ui::Hint& h) {
    return ed1.fonts().word.stringWidth(h.title) + ed1.fonts().word.stringWidth(" \xC2\xB7 ") + ed1.fonts().num.stringWidth(h.value) +
           2.0f * bench::ui::kGap + ed1.fonts().word.stringWidth(h.text);
  };
  auto fits = [&](const bench::ui::Hint& h) { return widthOf(h) <= room; };
  r1.mouseMove(map1.localToRoot({4.0f, 4.0f}));
  check(ed1.hint().text.find("shift drag selects") != std::string::npos && fits(ed1.hint()),
        "the empty-map hint says shift drag selects, and fits (" + std::to_string(widthOf(ed1.hint())) + " of " + std::to_string(room) + "): " + ed1.hint().text);
  r1.mouseMove(titleOf(map1, "duck"));
  check(ed1.hint().text.find("mod+c copies, mod+d duplicates") != std::string::npos && fits(ed1.hint()),
        "the block hint says mod+c copies, mod+d duplicates, and fits (" + std::to_string(widthOf(ed1.hint())) + " of " + std::to_string(room) + "): " + ed1.hint().text);
  // The owner's clipboard: every copy and paste above went through the fakes.
  check(clip.sets >= 2 && clip.gets >= 2, "the fake clipboard served " + std::to_string(clip.sets) + " copies and " +
                                               std::to_string(clip.gets) + " pastes");
}

struct TestExtras : gsdf::BenchExtras {
  float preferredHeight() const override { return 60.0f; }  // any height: the list makes room for it
  void attach(gfx::Widget& area, const gsdf::BenchView& view) override {
    ++attached;
    path = view.chainPath;
    extras = view.extrasPath;
    where = &area;
  }
  void update(const gsdf::BenchView& view) override {
    ++updates;
    selected = view.selectedBlockId;
  }
  void detach() override { ++detached; }
  int attached = 0, updates = 0, detached = 0;
  std::string path, extras, selected;
  gfx::Widget* where = nullptr;
};

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc < 4) {
    std::fprintf(stderr, "usage: bench_editor_test <fixtures dir> <GSDF Test's current.gsdf> <screenshot prefix>\n");
    return 2;
  }
  // A copy with no companion beside it, so it is laid out and nothing is ever written next to the real one.
  const fs::path dir = gsdf::testing::makeScratchDir("gsdf_bench_editor_");
  const std::string current = (dir / "current.gsdf").string();
  fs::copy_file(argv[2], current);
  const std::string prefix = argv[3];
  if (argc >= 5 && std::string(argv[4]) == "commands") return commandsMode(current);  // the ctest bench_commands

  const gsdf::EditorConstraints& limits = kDesc.editorLimits;
  const uint32_t W = (uint32_t) bench::ui::kDesignW, H = (uint32_t) bench::ui::kDesignH;
  auto sized = [&](const char* name, uint32_t w, uint32_t h) {
    gsdf::applyEditorConstraints(limits, W, H, &w, &h);
    return Size{name, w, h};
  };
  const Size min = sized("min", limits.minWidth, limits.minHeight);
  const Size max = sized("max", limits.maxWidth, limits.maxHeight);
  // Any shape: the design, the smallest and largest, 2.5x, and a wide and a tall window.
  const Size sizes[] = {min,
                        sized("100", W, H),
                        sized("2.5x", (uint32_t) std::lround(W * 2.5), (uint32_t) std::lround(H * 2.5)),
                        sized("wide", W * 3, H),
                        sized("tall", W, H * 2),
                        max};
  check(limits.aspectRatio == 0.0f, "the window keeps no aspect: any shape");
  check(std::fabs((float) min.w / bench::ui::kDesignW - 0.9f) < 1e-2f,
        "the smallest window is the design at 0.9: " + std::to_string(min.w) + " x " + std::to_string(min.h));
  for (const Size& s : sizes) runAt(s, current);
  handling(current);
  undoRedo(current);
  selectingAndCopying(current);
  stickyNotes(sized("100", W, H), current);
  stickyNotes(sized("2.5x", (uint32_t) std::lround(W * 2.5), (uint32_t) std::lround(H * 2.5)), current);
  searchAndPicker(current);
  shots(current, prefix, min, max);

  std::printf("a registered extra\n");
  {
    static TestExtras extras;  // registered for the rest of the process, as a private Bench's would be
    check(gsdf::registerBenchExtras(extras), "the test's extras register");
    GsdfDsp dsp;
    dsp.openFile(current);
    {
      gfx::EditorHost host;
      std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
      Editor& ed = *static_cast<Editor*>(made.get());
      gfx::MouseRouter router(ed);
      gfx::Widget* area = ed.extrasArea();
      check(area != nullptr && extras.where == area && area->bounds().h == extras.preferredHeight() &&
                ed.bounds().w == bench::ui::kDesignW && ed.bounds().h == bench::ui::kDesignH,
            "an area of its preferred height, the window still the design size");
      check(area && area->bounds().y >= ed.blockListBox().bounds().bottom() &&
                area->bounds().bottom() <= ed.map().bounds().bottom(),
            "the area sits under the block list, inside the body");
      check(extras.attached == 1 && extras.path == current && extras.extras == bench::extrasPathOf(current),
            "attach once, with the open file and its companion: " + extras.path);
      click(router, titleOf(ed.map(), "gain"));
      check(extras.updates > 0 && extras.selected == "gain", "update with the new selection: " + extras.selected);
      check(extras.detached == 0, "not detached while the window is open");
    }
    check(extras.detached == 1, "detached when the window goes");
  }

  std::printf("%s (%d failed)\n", g_fail == 0 ? "BENCH EDITOR PASSED" : "BENCH EDITOR FAILED", g_fail);
  return g_fail == 0 ? 0 : 1;
}
