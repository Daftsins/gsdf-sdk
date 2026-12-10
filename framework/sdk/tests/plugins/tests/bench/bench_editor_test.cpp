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
#include <map>
#include <string>
#include <typeinfo>
#include <vector>

#include "../../../../tools/bench/plugin.cpp"

#include <gsdf/embedded_file.h>
#include <gsdf/gfx/bitmap.h>
#include <gsdf/testing/scratch_dir.h>

// Defined by the file gsdf_embed_files wrote for this test (tests.cmake): GsdfTextVar.ttf, by file name.
const gsdf::EmbeddedFile* gsdf_bench_test_fonts(const char* fileName);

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
  return n ? n->localToRoot({bench::ui::geo().rowCtl * 2.0f, bench::ui::geo().titleH * 0.5f}) : gfx::Point();
}
gfx::Point titleCentreOf(Map& map, const std::string& id) {
  bench::ui::NodeBox* n = map.node(id);
  return n ? n->localToRoot({n->localBounds().w * 0.5f, bench::ui::geo().titleH * 0.5f}) : gfx::Point();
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
    const bool room = map.localBounds().w >= bench::ui::geo().mapW && map.localBounds().h >= bench::ui::geo().mapH;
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
                dsp.nodePosition("drive").x + bench::ui::geo().boxW + bench::ui::geo().colGap &&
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
  const gfx::Point click1{ui::geo().mapW + 80.0f, 40.0f};  // map units: right of the laid-out graph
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
  check(box != nullptr && box->bounds().x == dsp.notes()[0].x && box->bounds().w == ui::geo().noteNewW &&
            box->bounds().h == ui::geo().noteNewH(),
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
  const gfx::Point away = map.mapContent().localToRoot({ui::geo().mapW + 80.0f, 300.0f});  // empty map, clear of the note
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
  const gfx::Point band = box->localToRoot({ui::geo().gap * 0.5f, box->localBounds().h * 0.5f});
  check(map.hitTest(map.rootToLocal(band)) == box, "the edge band is the note's, not the field's");
  const gfx::Point by{36.0f, 18.0f};
  drag(router, band, {band.x + by.x, band.y + by.y});
  const bench::Note moved = dsp.notes()[0];
  check(std::fabs(moved.x - was.x - by.x / z) < 1e-3f && std::fabs(moved.y - was.y - by.y / z) < 1e-3f &&
            moved.w == was.w && moved.h == was.h && dsp.undoLabel() == "move note",
        "the note moved by the drag / zoom: " + pt({moved.x - was.x, moved.y - was.y}) + " for " + pt({by.x / z, by.y / z}));

  // Resize: the grip dragged; then past the smallest size.
  const gfx::Point grip = box->localToRoot({box->localBounds().w - ui::geo().rowCtl * 0.5f, box->localBounds().h - ui::geo().rowCtl * 0.5f});
  const gfx::Point grow{30.0f, 21.0f};
  drag(router, grip, {grip.x + grow.x, grip.y + grow.y});
  const bench::Note grown = dsp.notes()[0];
  check(std::fabs(grown.w - moved.w - grow.x / z) < 1e-3f && std::fabs(grown.h - moved.h - grow.y / z) < 1e-3f &&
            grown.x == moved.x && grown.y == moved.y && dsp.undoLabel() == "resize note",
        "the grip grew the note by the drag / zoom: " + pt({grown.w - moved.w, grown.h - moved.h}) + " for " +
            pt({grow.x / z, grow.y / z}));
  const gfx::Point grip2 = box->localToRoot({box->localBounds().w - ui::geo().rowCtl * 0.5f, box->localBounds().h - ui::geo().rowCtl * 0.5f});
  drag(router, grip2, {grip2.x - 2000.0f, grip2.y - 2000.0f});
  check(dsp.notes()[0].w == ui::geo().noteMinW && dsp.notes()[0].h == ui::geo().noteMinH &&
            box->bounds().w == ui::geo().noteMinW && box->bounds().h == ui::geo().noteMinH,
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
    return b ? gfx::Point{b->bounds().x + ui::geo().boxW * 0.5f, b->bounds().y + ui::geo().titleH * 0.5f} : gfx::Point{-1e9f, -1e9f};
  };
  auto near = [&](gfx::Point a, gfx::Point b) { return std::fabs(a.x - b.x) * z < 1.0f && std::fabs(a.y - b.y) * z < 1.0f; };

  // The menu: one add per block type, search blocks and tidy; add ducker chosen by the keyboard lands at the click.
  const gfx::Point click1{ui::geo().mapW + 80.0f, 40.0f};  // map units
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
  const gfx::Point at{ui::geo().mapW + 120.0f, 120.0f};  // map units, empty
  const gfx::Point rootPointer = map.mapContent().localToRoot(at);
  router.mouseMove(rootPointer);
  check(press(router, gfx::KeyPress::None, 'n') && map.searchOpen(), "N opens the search box");
  const gfx::Point pv = map.rootToLocal(rootPointer);
  const gfx::Rect sb = map.searchBox().bounds();
  const float wantX = std::max(0.0f, std::min(pv.x, map.localBounds().w - ui::geo().boxW));
  const float wantY = std::max(0.0f, std::min(pv.y, map.localBounds().h - ui::geo().rowCtl));
  check(insideOf(sb, map.localBounds()) && std::fabs(sb.x - wantX) < 1e-3f && std::fabs(sb.y - wantY) < 1e-3f &&
            sb.w == ui::geo().boxW,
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
    const gfx::Point row = map.searchBox().localToRoot({40.0f, ui::geo().rowCtl * 1.5f});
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
  click(router, map.mapContent().localToRoot({ui::geo().mapW + 80.0f, 300.0f}));  // empty map, inside the window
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
  const gfx::Point P = map.mapContent().localToRoot({ui::geo().mapW + 80.0f, 40.0f});  // empty map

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
    const gfx::Point from = map.mapContent().localToRoot({mixAt.x - ui::geo().colGap * 0.5f, ui::geo().pad * 0.5f});
    const gfx::Point to = map.mapContent().localToRoot({duckAt.x + duckSize.x * 0.5f, duckAt.y + duckSize.y + ui::geo().pad * 0.5f});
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
    rightClick(router, map.mapContent().localToRoot({d.x, d.y + size.y + ui::geo().pad}));
    chooseItem(router, ed, "add note");
    if (dsp.notes().size() == 1) {
      ui::NoteBox* box = map.noteBox(dsp.notes()[0].id);
      click(router, box->localToRoot(box->localBounds().centre()), 2);
      typeText(router, "the dry path");
      key(router, gfx::KeyPress::Return);
      typeText(router, "stays quiet");
      click(router, box->localToRoot({ui::geo().gap * 0.5f, box->localBounds().h * 0.5f}));  // the edge band: selects, leaves writing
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
  const float gap = bench::ui::geo().colGap, pad = bench::ui::geo().pad;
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
           2.0f * bench::ui::geo().gap + ed1.fonts().word.stringWidth(h.text);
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

// The plain Bench's window, captured before the extras hook grew pages, menus and sections: fixtures/render_plain.ppm
// is SDK 2.6.0's Bench window (tools/bench/plugin.cpp unchanged since commit 5ad39c4) and is never regenerated.
// No extras are registered in this process (the registered extra below comes after this mode returns), GSDF Test's
// current.gsdf is a scratch copy with no companion (laid out), the Editor is at its design size at device scale 1 with
// nothing selected and no pointer (an empty hint). The picture uses the platform's interface face, so the ctest is
// APPLE only. `--write <file>` writes the PPM; otherwise it is compared with the fixture byte for byte, and on a
// difference <prefix>_got.ppm is written, the count of differing pixels and the first one are printed, and it fails.
bool readPpm(const std::string& path, int& w, int& h, std::vector<unsigned char>& rgb) {
  std::FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return false;
  int maxv = 0;
  const bool ok = std::fscanf(f, "P6 %d %d %d", &w, &h, &maxv) == 3 && maxv == 255 && std::fgetc(f) != EOF;
  if (ok) {
    rgb.resize((size_t) w * (size_t) h * 3u);
    if (std::fread(rgb.data(), 1, rgb.size(), f) != rgb.size()) rgb.clear();
  }
  std::fclose(f);
  return ok && !rgb.empty();
}

int renderPlainMode(const std::string& current, const std::string& fixturesDir, const std::string& prefix,
                    const char* writeTo) {
  gfx::EditorHost host;
  GsdfDsp dsp;
  check(dsp.openFile(current).empty(), "current.gsdf opens");
  std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
  Editor& ed = *static_cast<Editor*>(made.get());
  ed.setBounds({0.0f, 0.0f, bench::ui::kDesignW, bench::ui::kDesignH});
  const gfx::Bitmap bmp = picture(ed, 1.0f);
  if (writeTo) {
    check(writePpm(bmp, writeTo), std::string("wrote ") + writeTo);
    return g_fail == 0 ? 0 : 1;
  }
  int w = 0, h = 0;
  std::vector<unsigned char> want;
  const std::string fixture = fixturesDir + "/render_plain.ppm";
  if (!readPpm(fixture, w, h, want)) {
    check(false, "the fixture reads: " + fixture);
    return 1;
  }
  long differ = 0;
  std::string first;
  if (w != bmp.width() || h != bmp.height()) {
    differ = -1;
    first = "size " + std::to_string(bmp.width()) + " x " + std::to_string(bmp.height()) + " for " + std::to_string(w) +
            " x " + std::to_string(h);
  } else {
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x) {
        const gfx::PremulColour p = bmp.pixelAt(x, y);
        const unsigned char* q = &want[((size_t) y * (size_t) w + (size_t) x) * 3u];
        if (p.r == q[0] && p.g == q[1] && p.b == q[2]) continue;
        if (differ++ == 0) {
          char b[128];
          std::snprintf(b, sizeof(b), "(%d, %d) is #%02X%02X%02X, the fixture #%02X%02X%02X", x, y, p.r, p.g, p.b, q[0],
                        q[1], q[2]);
          first = b;
        }
      }
  }
  if (differ != 0) {
    writePpm(bmp, prefix + "_got.ppm");
    std::printf("  pixels differing: %ld; first: %s\n  got picture: %s_got.ppm\n", differ, first.c_str(), prefix.c_str());
  }
  check(differ == 0, "the plain Bench's window is the fixture, byte for byte");
  return g_fail == 0 ? 0 : 1;
}

// ── The extras hook: pages and menu items (one scratch extra per process: the first registration wins) ──────────────

// A scratch extra with generic names: two pages when `paged`, one menu item when `items`, everything it is told noted.
struct ScratchExtras : gsdf::BenchExtras {
  bool paged = false, items = false;
  float preferredHeight() const override { return 60.0f; }
  void attach(gfx::Widget&, const gsdf::BenchView&) override { ++attached; }
  void update(const gsdf::BenchView&) override {}
  void detach() override { ++detached; }
  void connect(gsdf::BenchHost& h) override {
    host = &h;
    ++connects;
  }
  std::vector<std::string> pageNames() const override {
    return paged ? std::vector<std::string>{"page a", "page b"} : std::vector<std::string>{};
  }
  void attachPage(int index, gfx::Widget& area, const gsdf::BenchView&) override {
    pageAttached.push_back(index);
    pageArea = &area;
  }
  void detachPage(int index) override { pageDetached.push_back(index); }
  std::vector<gsdf::BenchMenuItem> menuItems(const gsdf::BenchMenuTarget&) override {
    return items ? std::vector<gsdf::BenchMenuItem>{{7, "scratch item", true}} : std::vector<gsdf::BenchMenuItem>{};
  }
  void menuChosen(int id, const gsdf::BenchMenuTarget& t) override {
    chosen.push_back(id);
    target = t;
  }
  void boxMoved(const std::string& id, float x, float y) override { moved.push_back({id, {x, y}}); }
  void boxInputChanged(const std::string& id, const std::string& from) override { inputs.push_back(id + "<-" + from); }
  void paintBox(const std::string& id, gfx::Graphics&, const gfx::Rect& body) override {
    painted.push_back(id);
    lastBody = body;
  }
  gsdf::BenchHost* host = nullptr;
  int attached = 0, detached = 0, connects = 0;
  std::vector<int> pageAttached, pageDetached, chosen;
  std::vector<std::pair<std::string, gfx::Point>> moved;  // boxMoved, in the order told
  std::vector<std::string> inputs, painted;               // boxInputChanged as "id<-from"; the boxes painted
  gfx::Rect lastBody;
  gfx::Widget* pageArea = nullptr;
  gsdf::BenchMenuTarget target;
};
ScratchExtras& scratchExtras() {
  static ScratchExtras extras;
  static const bool registered = gsdf::registerBenchExtras(extras);
  check(registered, "the scratch extra registers");
  return extras;
}

bool sameRect(const gfx::Rect& a, const gfx::Rect& b) {
  return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
}

// bench_extras_pages: the chooser, the page's area, and the map left as it was.
int extrasPagesMode(const std::string& current) {
  namespace ui = bench::ui;
  std::printf("extras pages\n");
  ScratchExtras& ex = scratchExtras();
  gfx::EditorHost host;
  const float W = ui::kDesignW, H = ui::kDesignH;

  // No pages: no chooser, the window laid out as it is with no extras at all (the strip under the list at its height).
  {
    ex.paged = false;
    GsdfDsp dsp;
    dsp.openFile(current);
    std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
    Editor& ed = *static_cast<Editor*>(made.get());
    const float mapH = H - ui::kMapTop - ui::kHintH;
    check(!ed.pageChooser().isVisible() && ed.pageChooser().bounds().h == 0.0f, "no pages, no chooser row");
    check(sameRect(ed.map().bounds(), {ui::kBlocksW + 1.0f, ui::kMapTop, W - ui::kBlocksW - 2.0f, mapH}),
          "no pages: the map is where it is with no extras");
    check(sameRect(ed.blockListBox().bounds(), {1.0f, ui::kMapTop, ui::kBlocksW - 1.0f, mapH - 60.0f - 1.0f}) &&
              sameRect(ed.extrasArea()->bounds(), {1.0f, ui::kMapTop + mapH - 60.0f, ui::kBlocksW - 1.0f, 60.0f}),
          "no pages: the list and the strip under it are where they are with no extras");
    check(ex.connects == 1 && ex.host != nullptr, "connect was called once, before the first attach");
  }

  // Two pages.
  ex.paged = true;
  GsdfDsp dsp;
  dsp.openFile(current);
  std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
  Editor& ed = *static_cast<Editor*>(made.get());
  gfx::MouseRouter router(ed);
  Map& map = ed.map();
  check(ex.connects == 2 && ex.host != nullptr, "connect again for the new window");
  gfx::Widget& chooser = ed.pageChooser();
  check(chooser.isVisible() && chooser.bounds().y == ui::kBodyTop && chooser.bounds().h == ui::geo().rowCtl &&
            chooser.bounds().w == W,
        "the chooser row is under the header, a control row high");
  check(map.bounds().y == ui::kMapTop + ui::geo().rowCtl && ed.blockListBox().bounds().y == ui::kMapTop + ui::geo().rowCtl,
        "the list and the map are a control row lower");
  const float cellY = chooser.bounds().centre().y;
  auto cellAt = [&](int i) {  // the centre of choice i (-1 the map) in the root's coordinates
    const gfx::Rect c = ed.pageChooser().cell(i);
    return chooser.localToRoot({c.centre().x, cellY - chooser.bounds().y});
  };
  check(ed.pageChooser().cell(-1).x < ed.pageChooser().cell(0).x && ed.pageChooser().cell(0).x < ed.pageChooser().cell(1).x,
        "the chooser lists map, page a, page b in that order");

  // The map's view, a two-block selection and two undoable edits, then page a and back.
  click(router, titleOf(map, "drive"));
  click(router, titleOf(map, "gain"), 1, true);
  check(selectedIs(map, {"drive", "gain"}), "drive and gain are selected: " + selectionText(map));
  check(dsp.setNodePosition("mix", 300.0f, 100.0f) && dsp.setNodePosition("duck", 320.0f, 200.0f), "two edits");
  dsp.setMapView(1.5f, 10.0f, -20.0f);  // the view moved away from the one it opened with
  map.restoreView();
  const bench::MapPoint duckAfter = dsp.nodePosition("duck");
  const float zoom = map.zoom();
  const gfx::Point origin = map.viewToContent({0.0f, 0.0f});
  const std::string selection = selectionText(map);
  ed.editorTick(0.0);
  const std::string undoLabel = dsp.undoLabel();

  click(router, cellAt(0));
  const gfx::Rect area = ed.pageArea().bounds();
  check(ed.page() == 0 && ex.pageAttached == std::vector<int>{0} && ex.pageArea == &ed.pageArea(), "page a attached");
  check(area.x == 0.0f && area.w == W && area.y == ui::kBodyTop + ui::geo().rowCtl && area.bottom() == H - ui::kHintH,
        "the page has the whole area under the chooser down to the hint line");
  check(ed.pageArea().isVisible() && !map.isVisible() && !ed.blockListBox().isVisible(), "the map and list are hidden");
  click(router, cellAt(1));
  check(ed.page() == 1 && ex.pageDetached == std::vector<int>{0} && ex.pageAttached == std::vector<int>{0, 1},
        "page b replaces page a: a detached, b attached");
  click(router, cellAt(-1));
  check(ed.page() == -1 && ex.pageDetached == std::vector<int>{0, 1} && map.isVisible() && ed.blockListBox().isVisible() &&
            !ed.pageArea().isVisible(),
        "map brings the map and the list back");
  check(map.zoom() == zoom && map.viewToContent({0.0f, 0.0f}).x == origin.x && map.viewToContent({0.0f, 0.0f}).y == origin.y,
        "zoom, x and y are as they were");
  check(selectionText(map) == selection && dsp.canUndo() && dsp.undoLabel() == undoLabel,
        "the selection and the undo history are as they were: " + selectionText(map));
  press(router, gfx::KeyPress::None, 'z', true);
  const bench::MapPoint duckUndone = dsp.nodePosition("duck");
  check(duckUndone.x != duckAfter.x || duckUndone.y != duckAfter.y, "one Mod+Z undoes the last edit");
  check(dsp.nodePosition("mix").x == 300.0f && dsp.nodePosition("mix").y == 100.0f, "and only the last");

  // The host asks for a page, and a page's keys are not the map's.
  ex.host->showPage(1);
  check(ed.page() == 1, "the host's showPage shows the page");
  const std::string beforeKeys = ids(dsp.model());
  press(router, gfx::KeyPress::Backspace);
  check(ids(dsp.model()) == beforeKeys, "with a page shown, the map's keys do nothing");
  ex.host->showPage(-1);
  check(ed.page() == -1, "showPage(-1) brings the map back");
  return g_fail == 0 ? 0 : 1;
}

// bench_extras_boxes: the extras' own boxes on the map, drawn, selected, moved and fed like blocks, never in the graph.
int extrasBoxesMode(const std::string& current) {
  namespace ui = bench::ui;
  std::printf("extras boxes\n");
  ScratchExtras& ex = scratchExtras();
  ex.items = true;
  gfx::EditorHost host;
  GsdfDsp dsp;
  dsp.openFile(current);
  std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
  Editor& ed = *static_cast<Editor*>(made.get());
  ed.setBounds({0.0f, 0.0f, ui::kDesignW, ui::kDesignH});
  gfx::MouseRouter router(ed);
  Map& map = ed.map();
  router.setFocus(&map);
  const std::string graphBefore = gsdf::chainText(dsp.model(), dsp.blockTypes());

  // Two boxes right of every node, one above the other.
  float right = 0.0f, top = 1e9f;
  for (const auto& n : map.nodes()) {
    right = std::max(right, n.second->bounds().right());
    top = std::min(top, n.second->bounds().y);
  }
  gsdf::BenchBox a, b;
  a.id = "probe a";
  a.title = "probe a";
  a.x = right + ui::geo().colGap;
  a.y = top;
  b = a;
  b.id = "probe b";
  b.title = "probe b";
  b.y = top + ui::geo().boxHeight(1, 1) + ui::geo().pad;
  b.w = ui::geo().boxW + 20.0f;  // its own size
  b.h = 2.0f * ui::geo().rowCtl;
  ex.host->setBoxes({a, b});
  press(router, gfx::KeyPress::None, '1', true);  // fit all: the boxes are in view
  ed.editorTick(0.0);

  ui::ExtraBox* ba = map.extraBox("probe a");
  ui::ExtraBox* bb = map.extraBox("probe b");
  check(ba && bb, "a box on the map for each the extras gave");
  if (!ba || !bb) return 1;
  check(sameRect(ba->bounds(), {a.x, a.y, ui::geo().boxW, ui::geo().boxHeight(1, 1)}), "a box with no size is one block box wide, one setting high");
  check(sameRect(bb->bounds(), {b.x, b.y, ui::geo().boxW + 20.0f, 2.0f * ui::geo().rowCtl}), "a box with a size has it");
  check(ba->title() == "probe a", "the title is the extras'");
  check(gsdf::chainText(dsp.model(), dsp.blockTypes()) == graphBefore,
        "the boxes are not in the graph");
  check(map.node("probe a") == nullptr, "and not nodes of the map");

  // Drawn: the extras are asked to paint the area under the title row; the outline is bone.
  ex.painted.clear();
  gfx::Bitmap bmp = picture(ed, 2.0f);
  check(std::find(ex.painted.begin(), ex.painted.end(), "probe a") != ex.painted.end() &&
            sameRect(ex.lastBody, {0.0f, ui::geo().rowCtl, ex.lastBody.w, ex.lastBody.h}),
        "paintBox is called with the area under the title row");
  const gfx::Point corner = ba->localToRoot({0.0f, 0.0f});
  const gfx::Point mid = ba->localToRoot({ba->localBounds().w * 0.5f, 0.0f});  // the top edge's middle
  // The outline is one map unit wide at a zoom that is not a whole number of pixels, so its pixel is a blend: any pixel
  // within two of the top edge's middle brighter than a quarter of the bone's red (#E8, so 0x3A) is the outline, the
  // ground being dark.
  bool edge = false;
  for (int d = -2; d <= 2; ++d) edge = edge || bmp.pixelAt((int) std::lround(mid.x * 2.0f), (int) std::lround(mid.y * 2.0f) + d).r > 0xE8 / 4;
  check(edge, "the box has a bone outline, as a block has");
  (void) corner;

  // Selected and moved.
  const gfx::Point grab = ba->localToRoot({ui::geo().rowCtl * 2.0f, ui::geo().titleH * 0.5f});
  click(router, grab);
  check(selectedIs(map, {"box:probe a"}) && ba->selected(), "a click selects the box: " + selectionText(map));
  check(map.selectedBlock().empty(), "a box is not a selected block");
  click(router, titleOf(map, "gain"), 1, true);
  check(selectedIs(map, {"box:probe a", "gain"}), "and it joins a selection with a block: " + selectionText(map));
  click(router, grab);
  ex.moved.clear();
  const float zoom = map.zoom() * ed.frame().contentZoom();
  const size_t steps = dsp.undoSteps();
  const gfx::Rect was = ba->bounds();
  const float dx = 41.0f, dy = 23.0f;
  drag(router, grab, {grab.x + dx, grab.y + dy});
  check(std::fabs(ba->bounds().x - (was.x + dx / zoom)) < 0.5f && std::fabs(ba->bounds().y - (was.y + dy / zoom)) < 0.5f,
        "a drag moves the box by the drag over the zoom");
  check(ex.moved.size() == 1 && ex.moved[0].first == "probe a" && ex.moved[0].second.x == dsp.boxes()[0].x &&
            ex.moved[0].second.y == dsp.boxes()[0].y && dsp.boxes()[0].x == ba->bounds().x,
        "the extra is told the new place once");
  check(dsp.undoSteps() == steps + 1 && dsp.undoLabel() == "move box", "the move is one undo step: " + dsp.undoLabel());
  press(router, gfx::KeyPress::None, 'z', true);
  check(sameRect(ba->bounds(), was) && ex.moved.size() == 2 && ex.moved[1].second.x == was.x && ex.moved[1].second.y == was.y,
        "Mod+Z puts the box back and the extra is told");
  press(router, gfx::KeyPress::None, 'z', true, true);
  check(std::fabs(ba->bounds().x - (was.x + dx / zoom)) < 0.5f, "Mod+Shift+Z moves it again");

  // Fed from drive's output by a port drag.
  const gfx::Point portIn = map.portInRoot(Map::boxPort("probe a", false));
  const gfx::Point portOut = map.portInRoot(Map::boxPort("probe a", true));
  gfx::Bitmap before = picture(ed, 2.0f);
  ex.inputs.clear();
  drag(router, out(map, "drive"), portIn);
  check(ex.inputs == std::vector<std::string>{"probe a<-drive"} && dsp.boxes()[0].inputFrom == "drive",
        "drive's output dragged onto the box's input feeds it, the extra told");
  check(ex.host->boxTap("probe a") >= 0 && ex.host->boxTap("probe b") < 0, "the Bench has tapped it for the extra");
  check(gsdf::chainText(dsp.model(), dsp.blockTypes()) == graphBefore, "and the graph has no new wire");
  gfx::Bitmap after = picture(ed, 2.0f);
  const gfx::Point from = map.portInRoot({"drive", true, 0});
  const gfx::Point m{(from.x + portIn.x) * 0.5f, (from.y + portIn.y) * 0.5f};  // a cubic with its handles half the way out
  bool cable = false;                                                          // passes through the middle of its ends
  for (int dy2 = -3; dy2 <= 3; ++dy2)
    for (int dx2 = -3; dx2 <= 3; ++dx2) {
      const int px = (int) std::lround(m.x * 2.0f) + dx2, py = (int) std::lround(m.y * 2.0f) + dy2;
      const gfx::PremulColour p = before.pixelAt(px, py), q = after.pixelAt(px, py);
      cable = cable || p.r != q.r || p.g != q.g || p.b != q.b;
    }
  check(cable, "a cable is drawn from drive's output to the box");

  // A box's output makes no wire into the graph.
  drag(router, portOut, in(map, "gain"));
  check(gsdf::chainText(dsp.model(), dsp.blockTypes()) == graphBefore, "a drag from a box's output makes no wire");
  check(ex.inputs.size() == 1, "and tells the extra nothing");
  // The right-click menu, where the box is now.
  const gfx::Point grabNow = ba->localToRoot({ui::geo().rowCtl * 2.0f, ui::geo().titleH * 0.5f});
  rightClick(router, grabNow);
  check(has(menuTexts(ed), "take its input away") && has(menuTexts(ed), "scratch item"),
        "a box's menu has taking its input away, and the extra's item");
  check(chooseItem(router, ed, "scratch item") && ex.target.kind == gsdf::BenchMenuTarget::Kind::Box && ex.target.boxId == "probe a",
        "the extra's item is told Kind::Box and the box's id");

  // Delete with a box and a block selected removes only the block.
  click(router, grabNow);
  click(router, titleOf(map, "gain"), 1, true);
  press(router, gfx::KeyPress::Delete);
  check(!bench::findBlock(dsp.model(), "gain") && map.extraBox("probe a") && dsp.boxes().size() == 2,
        "Delete on a selection with a box removes the block only");
  click(router, grabNow);
  const std::string text = gsdf::chainText(dsp.model(), dsp.blockTypes());
  press(router, gfx::KeyPress::Delete);
  check(gsdf::chainText(dsp.model(), dsp.blockTypes()) == text && map.extraBox("probe a") && dsp.boxes().size() == 2,
        "Delete on a box alone changes nothing");
  // Tidy leaves the boxes where they are.
  const gfx::Rect placed = map.extraBox("probe b")->bounds();
  press(router, gfx::KeyPress::None, 'o');
  check(sameRect(map.extraBox("probe b")->bounds(), placed), "tidy does not move a box");
  // The window closing lets the boxes go.
  ex.items = false;
  made.reset();
  check(dsp.boxes().empty(), "the boxes are dropped with the window");
  return g_fail == 0 ? 0 : 1;
}

// The texts of the open menu, a separator written "-".
std::vector<std::string> menuShape(gfx::Component& ed) {
  std::vector<std::string> v;
  if (gfx::PopupMenuOverlay* menu = openMenu(ed))
    for (int i = 0; i < menu->menu().numItems(); ++i)
      v.push_back(menu->menu().itemAt(i).isSeparator ? "-" : menu->menu().itemAt(i).text);
  return v;
}

// bench_extras_menus: the Bench's own items first and unchanged, then the extra's, told what was clicked.
int extrasMenusMode(const std::string& current) {
  namespace ui = bench::ui;
  std::printf("extras menus\n");
  ScratchExtras& ex = scratchExtras();
  using Kind = gsdf::BenchMenuTarget::Kind;
  gfx::EditorHost host;
  GsdfDsp dsp;
  dsp.openFile(current);
  std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
  Editor& ed = *static_cast<Editor*>(made.get());
  gfx::MouseRouter router(ed);
  Map& map = ed.map();

  struct Where {
    const char* name;
    Kind kind;
    gfx::Point at;
  };
  ui::SettingLine* line = map.node("drive")->lines[0].get();
  const gfx::Point emptyAt = map.localToRoot({4.0f, 4.0f});
  check(map.hitTest(map.rootToLocal(emptyAt)) == &map, "the empty-map point is empty");
  const Where wheres[] = {
      {"block", Kind::Block, titleOf(map, "drive")},
      {"wire", Kind::Wire, clickableWirePoint(map, "in.sidechain", "duck.key")},
      {"setting", Kind::Setting, line->bar.localToRoot(line->bar.localBounds().centre())},
      {"map", Kind::Map, emptyAt},
  };
  for (const Where& w : wheres) {
    ex.items = false;
    rightClick(router, w.at);
    const std::vector<std::string> own = menuShape(ed);
    press(router, gfx::KeyPress::Escape);
    check(!own.empty() && !openMenu(ed), std::string(w.name) + ": the Bench's own menu has items: " + std::to_string(own.size()));

    ex.items = true;
    ex.chosen.clear();
    rightClick(router, w.at);
    const std::vector<std::string> now = menuShape(ed);
    std::vector<std::string> want = own;
    want.push_back("-");
    want.push_back("scratch item");
    check(now == want, std::string(w.name) + ": the Bench's items as they were, a separator, then the extra's (" +
                           std::to_string(now.size()) + " rows for " + std::to_string(want.size()) + ")");
    check(chooseItem(router, ed, "scratch item") && ex.chosen == std::vector<int>{7},
          std::string(w.name) + ": the extra's item is chosen and told its own id");
    check(ex.target.kind == w.kind, std::string(w.name) + ": told the kind of target");
    if (w.kind == Kind::Block) check(ex.target.blockId == "drive", "the block is drive: " + ex.target.blockId);
    if (w.kind == Kind::Wire)
      check(ex.target.from == "in.sidechain" && ex.target.to == "duck.key", "the wire is in.sidechain -> duck.key");
    if (w.kind == Kind::Setting)
      check(ex.target.blockId == "drive" && ex.target.row == 0, "the setting is drive's row 0");
    {  // Every menu is told where on the map it was opened: the click, in map units.
      const gfx::Point p = map.viewToContent(map.rootToLocal(w.at));
      check(std::fabs(ex.target.mapX - p.x) <= 1.0f && std::fabs(ex.target.mapY - p.y) <= 1.0f,
            std::string(w.name) + ": the map point is the click's, within one unit: " + pt({ex.target.mapX, ex.target.mapY}) +
                " for " + pt(p));
    }
  }
  // The Bench's own item still does its own work beside the extra's.
  ex.items = true;
  rightClick(router, wheres[1].at);
  check(chooseItem(router, ed, "remove wire") && !hasWire(dsp.model(), "in.sidechain", "duck.key"),
        "the Bench's own \"remove wire\" still removes the wire");
  ex.items = false;
  return g_fail == 0 ? 0 : 1;
}

// bench_theme_hook: a theme registered through <gsdf/bench_theme.h> (made-up colours): the default is
// today's tokens until one registers, the first registration wins, and the registered theme's metrics, tokens and block
// picture reach the window: boxes are pictureH taller and the picture painter is called with the block's id and a
// history of peaks. The whole-window proof that every token reaches the picture is plan 06's.
struct ScratchTheme : gsdf::BenchTheme {
  gsdf::BenchTokens tokens() override {
    gsdf::BenchTokens t = gsdf::BenchTheme::tokens();
    t.text = gfx::Colour::fromRGB(0x112233);  // made up
    return t;
  }
  gsdf::BenchMetrics metrics() override {
    gsdf::BenchMetrics m;
    m.pictureH = 24.0f;
    return m;
  }
  void drawBlockPicture(gfx::Graphics&, const gfx::Rect& area, const gsdf::BenchPicture& pic) override {
    ++pictures;
    last = pic;
    lastArea = area;
  }
  int pictures = 0;
  gsdf::BenchPicture last;
  gfx::Rect lastArea;
};

int themeHookMode(const std::string& current) {
  std::printf("theme hook\n");
  namespace ui = bench::ui;
  const gsdf::BenchTokens def = gsdf::benchTheme().tokens();
  check(def.text == gfx::Colour::fromRGB(0xE8E4DA) && def.ground == gfx::Colour::fromRGB(0x000000) &&
            def.product == gfx::Colour::fromRGB(0x5AB8E8),
        "with no theme the tokens are today's");
  check(gsdf::benchTheme().metrics().pictureH == 0.0f && gsdf::benchTheme().metrics().stripH == 0.0f,
        "with no theme there is no strip and no picture");
  static ScratchTheme scratch;
  static ScratchTheme second;
  check(gsdf::registerBenchTheme(scratch), "the first registration is taken");
  check(!gsdf::registerBenchTheme(second), "the second is refused");
  check(&gsdf::benchTheme() == &scratch, "benchTheme() is the registered one");
  check(ui::bone() == gfx::Colour::fromRGB(0x112233), "the Bench's text colour is the theme's token");
  gfx::EditorHost host;
  GsdfDsp dsp;
  dsp.openFile(current);
  std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
  Editor& ed = *static_cast<Editor*>(made.get());
  ed.setBounds({0.0f, 0.0f, ui::kDesignW, ui::kDesignH});
  ed.editorTick(0.0);
  ed.editorTick(0.0);
  const ui::NodeBox* drive = ed.map().node("drive");
  check(drive != nullptr, "a block box");
  if (!drive) return 1;
  check(std::fabs(drive->bounds().h - (ui::geo().boxHeight(1, 1) + 24.0f)) < 0.01f, "a block box is pictureH taller");
  (void) picture(ed, 1.0f);
  check(scratch.pictures > 0, "the theme's picture painter is called");
  check(!scratch.last.id.empty() && !scratch.last.type.empty() && scratch.last.peaks.size() >= 2,
        "with the block's id and type and the peaks it was given each tick");
  check(scratch.lastArea.h == 24.0f, "in an area pictureH high");
  return g_fail == 0 ? 0 : 1;
}


// ── bench_theme_geometry: the map's sizes come from the registered theme's metrics (plan 01-12) ──────────────────────
//
// A scratch theme (made-up colours) whose sizes differ from every default the map's geometry touches. The values are
// test inputs, not tuned numbers: any values that differ from benchdefaults would do. current.gsdf is laid out and shown
// in the window; the boxes, rows, ports, minimap and column spacing are those of the theme, in the widgets' bounds, in a
// press on a setting's bar, and in the pixels of a box's outline.
struct GeometryTheme : gsdf::BenchTheme {
  gsdf::BenchTokens tokens() override {
    gsdf::BenchTokens t = gsdf::BenchTheme::tokens();
    t.ground = gfx::Colour::fromRGB(0x102A43);  // made up
    t.text = gfx::Colour::fromRGB(0xF4F1FF);    // made up
    return t;
  }
  gsdf::BenchMetrics metrics() override {
    gsdf::BenchMetrics m;
    m.colStep = 120.0f;
    m.gap = 5.0f;
    m.pad = 9.0f;
    m.rowCtl = 16.0f;
    m.titleH = 22.0f;
    m.stackGap = 3.0f;
    m.pictureH = 30.0f;
    return m;
  }
};

int themeGeometryMode(const std::string& current) {
  std::printf("theme geometry\n");
  namespace ui = bench::ui;
  static GeometryTheme theme;
  check(gsdf::registerBenchTheme(theme), "the scratch theme registers");
  const gsdf::BenchMetrics m = theme.metrics();
  const float pictureH = m.pictureH;
  auto near = [](float a, float b) { return std::fabs(a - b) < 0.01f; };
  gfx::EditorHost host;
  GsdfDsp dsp;
  check(dsp.openFile(current).empty(), "current.gsdf opens");
  std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
  Editor& ed = *static_cast<Editor*>(made.get());
  ed.setBounds({0.0f, 0.0f, ui::kDesignW, ui::kDesignH});
  ed.editorTick(0.0);
  ed.editorTick(0.0);
  gfx::MouseRouter router(ed);
  Map& map = ed.map();
  router.setFocus(&map);
  const ui::Geo geo = ui::geo();
  check(near(geo.colStep, 120.0f) && near(geo.titleH, 22.0f), "geo() reads the registered theme's metrics");

  // The boxes: colStep wide; titleH + settings * (stackGap + 2 rowCtl) + stackGap + pictureH high; in and out half a box.
  auto boxH = [&](int settings) { return m.titleH + (float) settings * (m.stackGap + 2.0f * m.rowCtl) + m.stackGap + pictureH; };
  const ui::NodeBox* drive = map.node("drive");
  const ui::NodeBox* duck = map.node("duck");
  const ui::NodeBox* in = map.node("in");
  check(drive && duck && in, "the boxes are there");
  if (!drive || !duck || !in) return 1;
  check(near(drive->bounds().w, 120.0f) && near(drive->bounds().h, boxH(1)),
        "a one-setting box is colStep wide and titleH + 1 row + stackGap + pictureH high: " + pt({drive->bounds().w, drive->bounds().h}));
  check(near(duck->bounds().w, 120.0f) && near(duck->bounds().h, boxH(3)),
        "a three-setting box is the theme's height: " + pt({duck->bounds().w, duck->bounds().h}));
  check(near(in->bounds().w, 60.0f), "in is colStep / 2 wide: " + std::to_string(in->bounds().w));
  // The title row and the setting rows.
  check(near(drive->title().h, m.titleH), "the title row is titleH high");
  for (int i = 0; i < 3; ++i) {
    const gfx::Rect r = duck->lines[(size_t) i]->bounds();
    check(near(r.y, m.titleH + m.stackGap + (float) i * (m.stackGap + 2.0f * m.rowCtl)) && near(r.h, 2.0f * m.rowCtl) &&
              near(r.x, m.gap) && near(r.w, m.colStep - 2.0f * m.gap),
          "setting " + std::to_string(i) + "'s row starts at titleH + stackGap + i * (stackGap + 2 rowCtl): " + pt({r.x, r.y}));
  }
  // The ports: the first centred on the title row, then one per rowCtl under it.
  const gfx::Point p0 = map.portCentre({"duck", false, 0}), p1 = map.portCentre({"duck", false, 1});
  const gfx::Point q0 = map.portCentre({"in", true, 0}), q1 = map.portCentre({"in", true, 1});
  check(near(p0.y - duck->bounds().y, m.titleH * 0.5f), "port 0 is centred on the title row: " + std::to_string(p0.y - duck->bounds().y));
  check(near(p1.y - duck->bounds().y, m.titleH + 0.5f * m.rowCtl), "port 1 is a half row under it: " + std::to_string(p1.y - duck->bounds().y));
  check(near(q1.y - q0.y, m.titleH * 0.5f + 0.5f * m.rowCtl),
        "in's second output is under its first by half a title row and half a row");
  check(near(p0.x - duck->bounds().x, -m.portW * 0.5f), "an input port sits on the box's left edge");

  // A press on a setting's bar at its theme position moves that setting, and only that one.
  {
    const std::vector<float> before = bench::findBlock(dsp.model(), "duck")->settings;
    ui::SettingLine* line = map.node("duck")->lines[2].get();
    const gfx::Rect bar = line->bar.bounds();
    const gfx::Point a = line->localToRoot({bar.x + bar.w * 0.5f, bar.centre().y});
    const gfx::Point b = line->localToRoot({bar.x + bar.w * 0.9f, bar.centre().y});
    router.mouseMove(a);
    router.mouseDown(a);
    router.mouseMove(b);
    router.mouseUp(b);
    const std::vector<float> after = bench::findBlock(dsp.model(), "duck")->settings;
    check(after[2] != before[2] && after[0] == before[0] && after[1] == before[1],
          "a drag on the third setting's bar moves that setting and no other");
  }

  // The minimap: colStep x colStep / 2.
  if (!map.minimapShown()) {
    router.setFocus(&map);
    key(router, gfx::KeyPress::None, 'm');
  }
  gfx::Component* mini = nullptr;
  for (gfx::Component* c : map.children())
    if (dynamic_cast<ui::Minimap*>(c)) mini = c;
  check(mini && near(mini->bounds().w, 120.0f) && near(mini->bounds().h, 60.0f), "the minimap is colStep x colStep / 2");

  // The pixels: a box's outline stands where the theme's box ends.
  {
    ed.editorTick(0.0);
    const gfx::Bitmap bmp = picture(ed, 1.0f);
    const gfx::Rect r = rootRect(*map.node("drive"));
    const float y = r.bottom() - 0.5f * pictureH;  // in the picture area (nothing drawn there by default), clear of ports
    // The outline (the theme's text colour, 0xF4F1FF) is a bright line on the theme's dark ground (0x102A43), at a
    // fractional place and spread over two pixels when the map is zoomed (a 1 px line at a zoom z covers z of a pixel):
    // the first pixel a quarter of the way to the line's colour is the edge.
    int first = -1;
    for (int x = (int) std::floor(r.right()) - 2; x <= (int) std::floor(r.right()) + 3 && first < 0; ++x)
      if (bmp.pixelAt(x, (int) y).r > 0x10 + (0xF4 - 0x10) / 4) first = x;
    check(first >= (int) std::floor(r.right()) - 1 && first <= (int) std::floor(r.right()) + 1,
          "the box's outline is drawn where the theme's box ends: " + std::to_string(first) + " for " + std::to_string(r.right()));
  }

  // The layout: columns colStep + 2 pad apart.
  dsp.layOut();
  const float step = dsp.nodePosition("mix").x - dsp.nodePosition("drive").x;
  check(near(step, m.colStep + 2.0f * m.pad), "layOut places columns colStep + 2 pad apart: " + std::to_string(step));
  return g_fail == 0 ? 0 : 1;
}


// ── bench_theme_tokens: a scratch theme, and every token it sets seen in the window's pixels (plan 01-06) ──────────
//
// A theme of fourteen made-up colours (none a 2.6.0 colour, each 32 or more apart from every other in some channel, so
// a blend of two cannot pass for a third), a strip and a picture height, the SDK's variable test font compiled in as
// its faces, and the name "scratch bench". current.gsdf is drawn at device scale 1 in the states that show each token:
// a selected block, a hovered bar, a bypassed block, a held bar, the page chooser, a note, the refusal line and a save
// status. Every token must be there as exact pixels, and not one pixel of any picture may be a 2.6.0 colour.
//
// The default painters draw ground, text, dim, line, product and well; the scratch theme's own painters draw the rest
// where the hook gives them the state: the strip (productCell selected, off bypassed, rule otherwise), the picture
// area (face), the chooser's lit cell (productGround, with productUnder under its word) and the refusal line
// (signalBad for "refused: ...", signalGood for a save status).

struct TokenSet {
  const char* name;
  uint32_t rgb;
};
// Made up for this test: no 2.6.0 colour (the six below), pairwise 32 or more apart in some channel (checked below).
const TokenSet kScratchTokens[] = {
    {"ground", 0x102A43},       {"product", 0xFF7A00}, {"productUnder", 0x00C2A8}, {"productGround", 0x5B2A86},
    {"productCell", 0xD1E231},  {"face", 0x2E4F2E},    {"well", 0x7A1F3D},         {"line", 0x3F7CAC},
    {"text", 0xF4F1FF},         {"dim", 0xA9B4C2},     {"off", 0x6B5B3E},          {"rule", 0xB05A5A},
    {"signalBad", 0xFF2D55},    {"signalGood", 0x32D74B}};
// The six colours of 2.6.0 (plugin.cpp's token comment: --color-bg, --ink-text, --ink-dim, --ink-rule, --ink-line,
// --color-product).
const uint32_t kOld[] = {0x000000, 0xE8E4DA, 0x8B8983, 0x5D5B57, 0x383734, 0x5AB8E8};

gfx::Colour tokenColour(const char* name) {
  for (const TokenSet& t : kScratchTokens)
    if (std::strcmp(t.name, name) == 0) return gfx::Colour::fromRGB(t.rgb);
  return gfx::Colour();
}

struct TokenTheme : gsdf::BenchTheme {
  gsdf::BenchTokens tokens() override {
    gsdf::BenchTokens t;
    t.ground = tokenColour("ground");
    t.product = tokenColour("product");
    t.productUnder = tokenColour("productUnder");
    t.productGround = tokenColour("productGround");
    t.productCell = tokenColour("productCell");
    t.face = tokenColour("face");
    t.well = tokenColour("well");
    t.line = tokenColour("line");
    t.text = tokenColour("text");
    t.dim = tokenColour("dim");
    t.off = tokenColour("off");
    t.rule = tokenColour("rule");
    t.signalBad = tokenColour("signalBad");
    t.signalGood = tokenColour("signalGood");
    return t;
  }
  gsdf::BenchMetrics metrics() override {
    gsdf::BenchMetrics m;
    m.stripH = 6.0f;
    m.pictureH = 16.0f;
    return m;
  }
  std::string productName() override { return "scratch bench"; }
  // The compiled-in font, as both faces: the words at wght 400, the name and the numbers at 700.
  gsdf::BenchFonts fonts() override {
    const gsdf::EmbeddedFile* file = gsdf_bench_test_fonts("GsdfTextVar.ttf");
    static const std::shared_ptr<gfx::Typeface> face = file ? gfx::loadTypefaceBytes(file->data, file->size) : nullptr;
    const gsdf::BenchMetrics m = metrics();
    gsdf::BenchFonts f;
    f.word = gfx::Font(face, m.textMd).withVariation("wght", 400.0f);
    f.small = gfx::Font(face, m.textSm).withVariation("wght", 400.0f);
    f.name = gfx::Font(face, m.textName).withVariation("wght", 700.0f);
    f.num = gfx::Font(face, m.textSm).withVariation("wght", 700.0f);
    return f;
  }
  void drawBlock(gfx::Graphics& g, const gsdf::BenchBlockPart& p) override {
    gsdf::BenchTheme::drawBlock(g, p);
    if (p.kind != gsdf::BenchBlockPart::Kind::Block) return;
    const gsdf::BenchTokens t = tokens();
    // The strip at the top of the title row, inside the outline.
    gsdf::benchdraw::fill(g, gfx::Rect(1.0f, 1.0f, p.area.w - 2.0f, metrics().stripH),
                          p.bypassed ? t.off : p.selected ? t.productCell : t.rule);
  }
  void drawBlockPicture(gfx::Graphics& g, const gfx::Rect& area, const gsdf::BenchPicture&) override {
    gsdf::benchdraw::fill(g, area.reduced(1.0f), tokens().face);
  }
  void drawRefusal(gfx::Graphics& g, const gsdf::BenchRefusalPart& p) override {
    const gsdf::BenchTokens t = tokens();
    const gfx::Colour signal = p.text.compare(0, 8, "refused:") == 0 ? t.signalBad : t.signalGood;
    // The words and a 1px line under them: the font's light strokes never cover a whole pixel at 11 px, and a line does.
    g.setColour(signal);
    fonts_().word.drawIn(g, p.text, p.area, gfx::Justify::Left);
    gsdf::benchdraw::fill(g, gfx::Rect(p.area.x, p.area.bottom() - 1.0f, p.area.w, 1.0f), signal);
  }
  void drawPageChooser(gfx::Graphics& g, const gsdf::BenchChooserPart& p) override {
    const gsdf::BenchTokens t = tokens();
    for (size_t i = 0; i < p.cells.size(); ++i) {
      const int index = (int) i - 1;
      const bool lit = index == p.shown || index == p.over;
      if (lit) {
        gsdf::benchdraw::fill(g, p.cells[i].area, t.productGround);
        gsdf::benchdraw::fill(g, gfx::Rect(p.cells[i].area.x, p.cells[i].area.bottom() - 2.0f, p.cells[i].area.w, 1.0f),
                              t.productUnder);
      }
      g.setColour(lit ? t.product : t.text);
      p.font->drawIn(g, p.cells[i].label, p.cells[i].area, gfx::Justify::Centred);
    }
  }
};

// One page, one box: what an extra of a private Bench brings, so the chooser and an extras' box are in the render.
struct TokenExtras : gsdf::BenchExtras {
  float preferredHeight() const override { return 40.0f; }
  void attach(gfx::Widget&, const gsdf::BenchView&) override {}
  void update(const gsdf::BenchView&) override {}
  void detach() override {}
  void connect(gsdf::BenchHost& h) override { host = &h; }
  std::vector<std::string> pageNames() const override { return {"scratch page"}; }
  gsdf::BenchHost* host = nullptr;
};

// The pixels of every picture taken: how many of each exact colour, and the first 2.6.0 pixel found.
struct Seen {
  std::map<uint32_t, long> count;
  std::string oldFound;
  void add(const gfx::Bitmap& bmp, const std::string& state) {
    for (int y = 0; y < bmp.height(); ++y)
      for (int x = 0; x < bmp.width(); ++x) {
        const gfx::PremulColour p = bmp.pixelAt(x, y);
        if (p.a != 255) continue;
        const uint32_t rgb = ((uint32_t) p.r << 16) | ((uint32_t) p.g << 8) | p.b;
        ++count[rgb];
        for (uint32_t old : kOld)
          if (rgb == old && oldFound.empty()) {
            char b[96];
            std::snprintf(b, sizeof(b), "#%06X at (%d, %d) in the state \"%s\"", rgb, x, y, state.c_str());
            oldFound = b;
          }
      }
  }
};

int themeTokensMode(const std::string& current) {
  namespace ui = bench::ui;
  std::printf("theme tokens\n");
  // The scratch colours: none a 2.6.0 colour, each 32 or more from every other in some channel.
  for (size_t i = 0; i < std::size(kScratchTokens); ++i) {
    for (uint32_t old : kOld)
      if (kScratchTokens[i].rgb == old) check(false, std::string(kScratchTokens[i].name) + " is a 2.6.0 colour");
    for (size_t j = i + 1; j < std::size(kScratchTokens); ++j) {
      const uint32_t a = kScratchTokens[i].rgb, b = kScratchTokens[j].rgb;
      int far = 0;
      for (int shift : {16, 8, 0}) far = std::max(far, std::abs((int) ((a >> shift) & 0xFF) - (int) ((b >> shift) & 0xFF)));
      if (far < 32) check(false, std::string(kScratchTokens[i].name) + " and " + kScratchTokens[j].name + " are too close");
    }
  }
  static TokenTheme theme;
  static TokenExtras extras;
  check(gsdf::registerBenchTheme(theme) && gsdf::registerBenchExtras(extras), "the scratch theme and extra register");
  check(theme.fonts().word.isValid() && theme.fonts().name.isValid(), "the compiled-in font is the theme's faces");

  Seen seen;
  gfx::EditorHost host;
  {
    GsdfDsp dsp;
    check(dsp.openFile(current).empty(), "current.gsdf opens");
    std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
    Editor& ed = *static_cast<Editor*>(made.get());
    ed.setBounds({0.0f, 0.0f, ui::kDesignW, ui::kDesignH});
    gfx::MouseRouter router(ed);
    Map& map = ed.map();
    router.setFocus(&map);
    // The extras' box, in view.
    gsdf::BenchBox box;
    box.id = "scratch box";
    box.title = "scratch box";
    float right = 0.0f, top = 1e9f;
    for (const auto& n : map.nodes()) {
      right = std::max(right, n.second->bounds().right());
      top = std::min(top, n.second->bounds().y);
    }
    box.x = right + ui::geo().colGap;
    box.y = top;
    check(extras.host != nullptr, "the extra was connected to the window");
    if (extras.host) extras.host->setBoxes({box});
    press(router, gfx::KeyPress::None, '1', true);  // fit all
    ed.editorTick(0.0);
    ed.editorTick(0.0);
    check(map.extraBox("scratch box") != nullptr, "the extras' box is on the map");
    check(ed.pageChooser().isVisible(), "the page chooser is showing");
    check(std::fabs(map.node("drive")->bounds().h - (ui::geo().boxHeight(1, 1) + 16.0f)) < 0.01f,
          "a block box is the theme's pictureH taller");

    // A selected block, the pointer off everything.
    click(router, titleOf(map, "drive"));
    router.mouseMove({1.0f, 1.0f});
    const gfx::Bitmap selected = picture(ed, 1.0f);
    seen.add(selected, "a selected block");

    // The header's name: the scratch name in the embedded face, as a separate render of that text draws it.
    {
      const gsdf::BenchMetrics m = theme.metrics();
      const gsdf::BenchFonts f = theme.fonts();
      const float x0 = m.inset + m.mark + m.gap, w = f.name.stringWidth("scratch bench");
      const gfx::Rect area(x0, 0.0f, ui::kLabelW * 2.0f, m.headH);  // where drawHeader puts it
      gfx::Bitmap ref(selected.width(), selected.height());
      {
        gfx::Graphics g(ref);
        gsdf::benchdraw::fill(g, gfx::Rect(0.0f, 0.0f, (float) ref.width(), (float) ref.height()), tokenColour("ground"));
        g.setColour(tokenColour("text"));
        f.name.drawIn(g, "scratch bench", area, gfx::Justify::Left);
      }
      // The same text in the system's face, to show the comparison can tell the faces apart.
      gfx::Bitmap sys(selected.width(), selected.height());
      {
        gfx::Graphics g(sys);
        gsdf::benchdraw::fill(g, gfx::Rect(0.0f, 0.0f, (float) sys.width(), (float) sys.height()), tokenColour("ground"));
        g.setColour(tokenColour("text"));
        gfx::Font(gfx::systemTypeface(), m.textName).drawIn(g, "scratch bench", area, gfx::Justify::Left);
      }
      const gfx::Colour gnd = tokenColour("ground");
      long same = 0, differsFromSystem = 0, inked = 0;
      const int x1 = (int) std::ceil(x0 + w) + 1;
      // Under the window's own 1px frame (row 0) and above the header's rule (its last row).
      for (int y = 1; y < (int) m.headH - 1; ++y)
        for (int x = (int) x0; x < x1 && x < selected.width(); ++x) {
          const gfx::PremulColour a = selected.pixelAt(x, y), b = ref.pixelAt(x, y), c = sys.pixelAt(x, y);
          if (a.r == b.r && a.g == b.g && a.b == b.b) ++same;
          if (!(a.r == c.r && a.g == c.g && a.b == c.b)) ++differsFromSystem;
          if (b.r != gnd.r || b.g != gnd.g || b.b != gnd.b) ++inked;
        }
      const long total = (long) ((int) m.headH - 2) * (x1 - (int) x0);
      check(w > 20.0f && inked > 20, "the name has ink in the embedded face");
      check(same == total, "the header's name is the embedded face's render: " + std::to_string(same) + " of " +
                               std::to_string(total) + " pixels equal");
      check(differsFromSystem > 20, "and it is not the system face's: " + std::to_string(differsFromSystem) + " pixels differ");
    }

    // A hovered bar.
    {
      ui::SettingLine* line = map.node("gain")->lines[0].get();
      router.mouseMove(line->bar.localToRoot(line->bar.localBounds().centre()));
      seen.add(picture(ed, 1.0f), "a hovered bar");
      // A held bar: pressed, not let go.
      const gfx::Point at = line->bar.localToRoot(line->bar.localBounds().centre());
      router.mouseDown(at);
      seen.add(picture(ed, 1.0f), "a held bar");
      router.mouseUp(at);
      router.mouseMove({1.0f, 1.0f});
    }
    // A bypassed block.
    click(router, titleOf(map, "duck"));
    press(router, gfx::KeyPress::None, 'b', true);
    seen.add(picture(ed, 1.0f), "a bypassed block");
    // The page chooser with the pointer on its map cell.
    {
      const gfx::Rect c = ed.pageChooser().cell(-1);
      router.mouseMove(ed.pageChooser().localToRoot(c.centre()));
      seen.add(picture(ed, 1.0f), "the page chooser");
      router.mouseMove({1.0f, 1.0f});
    }
    // The refusal line: a loop the model refuses.
    check(!dsp.connect("duck", "drive").empty(), "the model refuses a loop");
    ed.editorTick(0.0);
    check(!dsp.refusal().empty(), "its refusal line is set: " + dsp.refusal());
    seen.add(picture(ed, 1.0f), "the refusal line");
  }

  // A note, in a window zoomed out so there is room: added from the right-click menu, written in, clicked away from.
  {
    GsdfDsp dsp;
    dsp.openFile(current);
    dsp.setMapView(0.35f, 0.0f, 0.0f);
    std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
    Editor& ed = *static_cast<Editor*>(made.get());
    ed.setBounds({0.0f, 0.0f, ui::kDesignW, ui::kDesignH});
    gfx::MouseRouter router(ed);
    Map& map = ed.map();
    router.setFocus(&map);
    const gfx::Point rootAt = map.mapContent().localToRoot({ui::geo().mapW + 80.0f, 40.0f});
    router.mouseMove(rootAt);
    router.mouseDown(rootAt, 1, false, false, false, true);
    check(chooseItem(router, ed, "add note") && dsp.notes().size() == 1, "a note is added");
    if (dsp.notes().size() == 1) {
      bench::ui::NoteBox* nb = map.noteBox(dsp.notes()[0].id);
      if (nb) {
        const gfx::Point centre = nb->localToRoot(nb->localBounds().centre());
        click(router, centre, 2);
        for (char c : std::string("ab")) key(router, gfx::KeyPress::None, (uint32_t) c);
        click(router, map.mapContent().localToRoot({ui::geo().mapW + 80.0f, 300.0f}));
        check(dsp.notes()[0].text == "ab", "the note says ab");
      }
    }
    router.mouseMove({1.0f, 1.0f});
    seen.add(picture(ed, 1.0f), "a note");
  }

  // A save status: "save" chosen from the file box.
  {
    GsdfDsp dsp;
    dsp.openFile(current);
    std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
    Editor& ed = *static_cast<Editor*>(made.get());
    ed.setBounds({0.0f, 0.0f, ui::kDesignW, ui::kDesignH});
    gfx::MouseRouter router(ed);
    click(router, ed.fileBox().localToRoot(ed.fileBox().localBounds().centre()));
    check(chooseItem(router, ed, "save"), "save is chosen from the file box");
    ed.editorTick(0.0);
    check(ed.status().compare(0, 5, "saved") == 0, "the status says: " + ed.status());
    router.mouseMove({1.0f, 1.0f});
    seen.add(picture(ed, 1.0f), "a save status");
  }

  // Every token is there as exact pixels; no 2.6.0 colour is left.
  for (const TokenSet& t : kScratchTokens) {
    const auto it = seen.count.find(t.rgb);
    check(it != seen.count.end() && it->second > 0,
          std::string("token ") + t.name + " is in the render as exact pixels (" +
              std::to_string(it == seen.count.end() ? 0L : it->second) + ")");
  }
  check(seen.oldFound.empty(), "no pixel is a 2.6.0 colour" + (seen.oldFound.empty() ? "" : ": " + seen.oldFound));
  return g_fail == 0 ? 0 : 1;
}


// ── bench_theme_peaks / bench_theme_peaks_shared: a theme with pictures and no extra (plan 01-13) ─────────────────────
//
// A scratch theme (made-up colours) with pictureH > 0 and, in the shared mode, an extra that reads BenchHost::blockPeak on
// every tick. A 440 Hz sine at -6 dBFS runs through current.gsdf for one second of editor ticks (the editors tick at
// ~30 Hz, gui.h): every block's picture history must hold a peak; after a second of silence the latest is 0 and the picture
// is silent. In the shared mode the extra's reading and the picture's latest value are the same on every tick.
struct PeaksTheme : gsdf::BenchTheme {
  gsdf::BenchTokens tokens() override {
    gsdf::BenchTokens t = gsdf::BenchTheme::tokens();
    t.ground = gfx::Colour::fromRGB(0x102A43);  // made up
    return t;
  }
  gsdf::BenchMetrics metrics() override {
    gsdf::BenchMetrics m;
    m.pictureH = 24.0f;
    return m;
  }
  void drawBlockPicture(gfx::Graphics&, const gfx::Rect&, const gsdf::BenchPicture& pic) override { last[pic.id] = pic; }
  std::map<std::string, gsdf::BenchPicture> last;
};

// An extra with no area of its own that keeps the host it is connected to, to read the peaks as an extra does.
struct PeakReaderExtras : gsdf::BenchExtras {
  float preferredHeight() const override { return 0.0f; }
  void attach(gfx::Widget&, const gsdf::BenchView&) override {}
  void update(const gsdf::BenchView&) override {}
  void detach() override {}
  void connect(gsdf::BenchHost& h) override { host = &h; }
  gsdf::BenchHost* host = nullptr;
};

int themePeaksMode(const std::string& current, bool shared) {
  std::printf("theme peaks%s\n", shared ? " (shared with an extra)" : "");
  namespace ui = bench::ui;
  static PeaksTheme theme;
  static PeakReaderExtras extra;
  check(gsdf::registerBenchTheme(theme), "the scratch theme registers");
  if (shared) check(gsdf::registerBenchExtras(extra), "the scratch extra registers");
  else check(gsdf::benchExtras() == nullptr, "no extra is registered");
  gfx::EditorHost host;
  GsdfDsp dsp;
  check(dsp.openFile(current).empty(), "current.gsdf opens");
  gsdf::ProcessSpec spec;
  spec.sampleRate = 48000.0;
  spec.maximumBlockSize = 512;
  spec.numChannels = 2;
  dsp.prepare(spec);
  std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
  Editor& ed = *static_cast<Editor*>(made.get());
  ed.setBounds({0.0f, 0.0f, ui::kDesignW, ui::kDesignH});
  if (shared) check(extra.host != nullptr, "the extra is connected to the window's host");

  // 1 s = 30 ticks of 1600 frames (rate / tick rate), run as blocks of at most 512.
  const int kTicks = 30, kFrames = 1600, kBlock = 512;
  const double kLevel = std::pow(10.0, -6.0 / 20.0);  // -6 dBFS
  long phase = 0;
  int tickMismatch = 0, bothZero = 0;
  auto runTick = [&](bool sound) {
    for (int done = 0; done < kFrames; done += kBlock) {
      const int n = std::min(kBlock, kFrames - done);
      std::vector<float> l((size_t) n, 0.0f), r((size_t) n, 0.0f), k((size_t) n, 0.0f);
      if (sound)
        for (int i = 0; i < n; ++i) {
          l[(size_t) i] = r[(size_t) i] = k[(size_t) i] = (float) (kLevel * std::sin(2.0 * M_PI * 440.0 * (double) (phase + i) / 48000.0));
        }
      phase += n;
      float* io[2] = {l.data(), r.data()};
      float* key[2] = {k.data(), k.data()};
      gsdf::AudioBlock<float> main(io, 2, (size_t) n), side(key, 2, (size_t) n);
      dsp.process(main, side, nullptr);
    }
    ed.editorTick(0.0);
    if (shared && extra.host)
      for (const auto& n : ed.map().nodes()) {
        if (n.second->kind() != ui::NodeKind::Block || n.second->peaks.empty()) continue;
        const float seen = extra.host->blockPeak(n.first);
        if (seen != n.second->peaks.back()) ++tickMismatch;
        if (seen > 0.0f) ++bothZero;  // here: counts the non-zero readings
      }
  };
  for (int t = 0; t < kTicks; ++t) runTick(true);
  int blocks = 0, withPeak = 0;
  for (const auto& n : ed.map().nodes()) {
    if (n.second->kind() != ui::NodeKind::Block) continue;
    ++blocks;
    for (float v : n.second->peaks)
      if (v > 0.0f) {
        ++withPeak;
        break;
      }
  }
  check(blocks > 0 && withPeak == blocks, "every block's picture history holds a non-zero peak after 1 s of sound: " +
                                              std::to_string(withPeak) + " of " + std::to_string(blocks));
  for (int t = 0; t < kTicks; ++t) runTick(false);
  int stillLit = 0;
  for (const auto& n : ed.map().nodes()) {
    if (n.second->kind() != ui::NodeKind::Block) continue;
    if (n.second->peaks.empty() || n.second->peaks.back() != 0.0f) ++stillLit;
  }
  check(stillLit == 0, "after 1 s of silence every block's latest peak is 0: " + std::to_string(stillLit) + " still lit");
  (void) picture(ed, 1.0f);
  int notSilent = 0;
  for (const auto& p : theme.last)
    if (!p.second.silent) ++notSilent;
  check(!theme.last.empty() && notSilent == 0, "after 1 s of silence every painted picture is silent: " + std::to_string(notSilent));
  if (shared) {
    check(tickMismatch == 0, "the extra's reading is the picture's latest value on every tick: " + std::to_string(tickMismatch) + " differ");
    check(bothZero > 0, "the readings were non-zero while sound played: " + std::to_string(bothZero));
  }
  return g_fail == 0 ? 0 : 1;
}


// ── bench_theme_reading: the map section's reading and the minimap, through the theme (plan 01-13) ───────────────────
//
// A scratch theme (made-up colours) that overrides drawSection and drawMinimap and records what it is handed. The map's
// section is handed the open graph's block count and the rate the host activated with (data: the theme words them); any
// other section gets -1 / 0. The minimap is painted by the theme alone: a theme that fills its area with one colour and
// draws no outline leaves that colour on the minimap's edge, where the default outlines in the text colour.
struct ReadingTheme : gsdf::BenchTheme {
  gsdf::BenchTokens tokens() override {
    gsdf::BenchTokens t = gsdf::BenchTheme::tokens();
    t.text = gfx::Colour::fromRGB(0xF4F1FF);  // made up
    return t;
  }
  void drawSection(gfx::Graphics& g, const gsdf::BenchSectionPart& p) override {
    sections[p.label] = p;
    gsdf::BenchTheme::drawSection(g, p);
  }
  void drawMinimap(gfx::Graphics& g, const gsdf::BenchMinimapPart& p) override {
    ++minimaps;
    mini = p;
    gsdf::benchdraw::fill(g, p.area, gfx::Colour::fromRGB(0x2468AC));  // made up: and no outline
  }
  std::map<std::string, gsdf::BenchSectionPart> sections;
  gsdf::BenchMinimapPart mini;
  int minimaps = 0;
};

int themeReadingMode(const std::string& current) {
  std::printf("theme reading\n");
  namespace ui = bench::ui;
  static ReadingTheme theme;
  check(gsdf::registerBenchTheme(theme), "the scratch theme registers");
  gfx::EditorHost host;
  GsdfDsp dsp;
  check(dsp.openFile(current).empty(), "current.gsdf opens");
  gsdf::ProcessSpec spec;
  spec.sampleRate = 48000.0;
  spec.maximumBlockSize = 512;
  spec.numChannels = 2;
  dsp.prepare(spec);
  std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
  Editor& ed = *static_cast<Editor*>(made.get());
  ed.setBounds({0.0f, 0.0f, ui::kDesignW, ui::kDesignH});
  ed.editorTick(0.0);
  Map& map = ed.map();
  gfx::MouseRouter router(ed);
  router.setFocus(&map);
  if (!map.minimapShown()) key(router, gfx::KeyPress::None, 'm');
  check(map.minimapShown(), "the minimap is shown");
  const int blocks = (int) dsp.model().blocks.size();

  gfx::Bitmap bmp = picture(ed, 1.0f);
  const gsdf::BenchSectionPart mapSec = theme.sections["map"], listSec = theme.sections["blocks"];
  check(mapSec.blocks == blocks && blocks > 0, "the map section is handed the open graph's block count: " + std::to_string(mapSec.blocks) + " for " + std::to_string(blocks));
  check(mapSec.sampleRate == 48000.0, "and the rate the host activated with: " + std::to_string(mapSec.sampleRate));
  check(listSec.blocks == -1 && listSec.sampleRate == 0.0, "another section's part has -1 and 0");

  // Re-activated at 96 kHz: the next tick and paint carry it.
  spec.sampleRate = 96000.0;
  dsp.prepare(spec);
  ed.editorTick(0.0);
  (void) picture(ed, 1.0f);
  check(theme.sections["map"].sampleRate == 96000.0, "re-activated at 96 kHz, the next paint carries 96000: " + std::to_string(theme.sections["map"].sampleRate));

  // A block added: one more.
  check(!dsp.addBlock("gain").empty(), "a block is added");
  ed.editorTick(0.0);
  (void) picture(ed, 1.0f);
  check(theme.sections["map"].blocks == blocks + 1, "adding a block raises the count by one: " + std::to_string(theme.sections["map"].blocks));

  // The minimap: one item per node, note and extras box, the selected one flagged, the view inside it.
  ed.select("drive");
  ed.editorTick(0.0);
  bmp = picture(ed, 1.0f);
  const size_t expected = map.nodes().size() + map.noteBoxes().size() + map.extraBoxesAll().size();
  check(theme.minimaps > 0 && theme.mini.items.size() == expected,
        "drawMinimap is handed one item per node, note and extras box: " + std::to_string(theme.mini.items.size()) + " for " + std::to_string(expected));
  size_t at = 0, driveAt = 0;
  for (const auto& n : map.nodes()) {
    if (n.first == "drive") driveAt = at;
    ++at;
  }
  int selectedItems = 0;
  bool inside = true;
  for (const gsdf::BenchMinimapItem& it : theme.mini.items) {
    if (it.selected) ++selectedItems;
    inside = inside && it.rect.x >= -0.01f && it.rect.y >= -0.01f && it.rect.right() <= theme.mini.area.w + 0.01f &&
             it.rect.bottom() <= theme.mini.area.h + 0.01f;
  }
  check(selectedItems == 1 && driveAt < theme.mini.items.size() && theme.mini.items[driveAt].selected,
        "exactly the selected block's item is flagged selected");
  check(inside, "every item's rect is in the minimap's own coordinates");
  check(!theme.mini.view.isEmpty() && theme.mini.view.w <= theme.mini.area.w * 4.0f, "the view rect comes with it");
  check(theme.mini.area.x == 0.0f && theme.mini.area.y == 0.0f, "the area is the minimap's own: 0, 0 at its corner");

  // The Bench draws nothing of its own over the theme's painting: the edge pixels are the theme's fill.
  gfx::Component* mini = nullptr;
  for (gfx::Component* c : map.children())
    if (dynamic_cast<ui::Minimap*>(c)) mini = c;
  check(mini != nullptr, "the minimap widget is found");
  if (mini) {
    const gfx::Rect r = rootRect(*mini);
    const int xs[] = {(int) std::ceil(r.x), (int) std::floor(r.right()) - 1};
    const int ys[] = {(int) std::ceil(r.y), (int) std::floor(r.bottom()) - 1};
    int edgeOk = 0, edgeTotal = 0;
    for (int x : xs)
      for (int y : ys) {
        ++edgeTotal;
        const auto px = bmp.pixelAt(x, y);
        if (px.r == 0x24 && px.g == 0x68 && px.b == 0xAC) ++edgeOk;
      }
    check(edgeOk == edgeTotal, "the minimap's four corner pixels are the theme's fill, no outline over it: " + std::to_string(edgeOk) + " of " + std::to_string(edgeTotal));
  }
  return g_fail == 0 ? 0 : 1;
}


// ── bench_theme_parts: the Filled setting rows and the strip that switches a block (plan 01-14) ───────────────────────
//
// A scratch theme (made-up colours) that makes the rows Filled, makes the title strip the block's switch, and records what
// drawSetting is handed. The bar's hit area is the whole row, a drag is one undo step, a double click resets, a click on
// the number the Bench placed opens the text box (a value typed and Enter is one step; Escape leaves the value alone). A
// plain click on a block's title row bypasses it as one step, a drag moves it, a Shift-click only selects.
struct PartsTheme : gsdf::BenchTheme {
  gsdf::BenchTokens tokens() override {
    gsdf::BenchTokens t = gsdf::BenchTheme::tokens();
    t.text = gfx::Colour::fromRGB(0xF4F1FF);  // made up
    return t;
  }
  gsdf::BenchSettingStyle settingStyle() override { return gsdf::BenchSettingStyle::Filled; }
  bool stripSwitchesOff() override { return strip; }
  void drawSetting(gfx::Graphics& g, const gsdf::BenchSettingPart& p) override {
    calls.push_back(p);
    gsdf::BenchTheme::drawSetting(g, p);
  }
  std::vector<gsdf::BenchSettingPart> calls;
  bool strip = true;  // the theme's choice, turned off at the end to see the block's own switch come back
};

int themePartsMode(const std::string& current) {
  std::printf("theme parts\n");
  namespace ui = bench::ui;
  static PartsTheme theme;
  check(gsdf::registerBenchTheme(theme), "the scratch theme registers");
  gfx::EditorHost host;
  GsdfDsp dsp;
  check(dsp.openFile(current).empty(), "current.gsdf opens");
  std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
  Editor& ed = *static_cast<Editor*>(made.get());
  ed.setBounds({0.0f, 0.0f, ui::kDesignW, ui::kDesignH});
  ed.editorTick(0.0);
  ed.editorTick(0.0);
  gfx::MouseRouter router(ed);
  Map& map = ed.map();
  router.setFocus(&map);
  auto near = [](float a, float b) { return std::fabs(a - b) < 0.01f; };
  const float rowCtl = ui::geo().rowCtl;
  auto valueOf = [&](const char* id, int i) { return bench::findBlock(dsp.model(), id)->settings[(size_t) i]; };

  // The rows are drawn by the theme, once per setting, with what the row shows.
  theme.calls.clear();
  (void) picture(ed, 1.0f);
  size_t settings = 0;
  for (const auto& n : map.nodes()) settings += n.second->lines.size();
  check(settings > 0 && theme.calls.size() >= settings,
        "drawSetting is called for every setting row: " + std::to_string(theme.calls.size()) + " for " + std::to_string(settings));
  ui::NodeBox* duck = map.node("duck");
  check(duck && duck->lines.size() >= 3, "duck has its settings");
  if (!duck || duck->lines.size() < 3) return 1;
  ui::SettingLine* line = duck->lines[0].get();
  const std::string label = bench::spoken(line->info().label);
  const gsdf::BenchSettingPart* seen = nullptr;
  for (const gsdf::BenchSettingPart& c : theme.calls)
    if (c.label == label && c.text == line->valueText()) seen = &c;
  check(seen != nullptr, "duck's first row is handed its label and its value text: " + label + " " + line->valueText());
  if (!seen) return 1;
  const float norm = (float) gsdf::toNormalisedValue(line->info(), valueOf("duck", 0));
  check(near(seen->normalised, norm) && !seen->held && !seen->hot, "the normalised value, not held, not hot: " + std::to_string(seen->normalised));
  check(near(seen->area.h, 2.0f * rowCtl) && near(seen->area.w, line->bounds().w), "the part's area is the whole row");

  // The bar's hit area is the whole row.
  const gfx::Rect bar = line->bar.bounds();
  check(near(bar.x, 0.0f) && near(bar.y, 0.0f) && near(bar.h, 2.0f * rowCtl) && near(bar.w, line->bounds().w),
        "the bar is the whole row: " + pt({bar.w, bar.h}));

  // The number: where the Bench puts it (after the edge plus gap when it fits, else before the edge less gap).
  const gfx::Rect num = line->box.bounds();
  const float tw = line->box.font().stringWidth(line->box.text());
  const float edge = bar.w * norm, gap = ui::geo().gap;
  const float want = edge + gap + tw <= bar.w ? edge + gap : edge - gap - tw;
  check(near(num.x, want) && near(num.w, tw) && near(num.h, 2.0f * rowCtl),
        "the number is at the fill's edge: x " + std::to_string(num.x) + " for " + std::to_string(want) + ", w " + std::to_string(num.w));
  theme.calls.clear();
  (void) picture(ed, 1.0f);
  const gsdf::BenchSettingPart* again = nullptr;
  for (const gsdf::BenchSettingPart& c : theme.calls)
    if (c.label == label && c.text == line->valueText()) again = &c;
  check(again && near(again->number.x, num.x) && near(again->number.w, num.w) && near(again->number.h, num.h),
        "the part carries the same number rect the box has");

  // A press away from the number, on the bar's top half (a Stacked row's label line): the bar's, a drag is one step.
  auto freeX = [&](float lo, float hi) {  // an x on the bar clear of the number, near lo..hi of its width
    for (float f = lo; f <= hi; f += 0.05f) {
      const float x = bar.w * f;
      if (x < num.x - 2.0f || x > num.right() + 2.0f) return x;
    }
    return bar.w * lo;
  };
  const float x0 = freeX(0.05f, 0.95f);
  const gfx::Point a = line->localToRoot({x0, rowCtl * 0.5f});
  const gfx::Point b = line->localToRoot({x0 + (x0 > bar.w * 0.5f ? -0.2f : 0.2f) * bar.w, rowCtl * 0.5f});
  const float before = valueOf("duck", 0);
  const size_t stepsBefore = dsp.undoSteps();
  const std::string labelBefore = dsp.canUndo() ? dsp.undoLabel() : std::string();
  router.mouseMove(a);
  (void) picture(ed, 1.0f);
  bool hotSeen = false;
  for (auto it = theme.calls.rbegin(); it != theme.calls.rend() && !hotSeen; ++it)
    if (it->label == label && it->text == line->valueText()) hotSeen = it->hot;
  check(hotSeen, "over the bar the part is hot");
  theme.calls.clear();
  router.mouseDown(a);
  router.mouseMove({(a.x + b.x) * 0.5f, a.y});
  router.mouseMove(b);
  (void) picture(ed, 1.0f);
  bool heldSeen = false;
  for (const gsdf::BenchSettingPart& c : theme.calls) heldSeen = heldSeen || (c.label == label && c.held);
  router.mouseUp(b);
  const float moved = valueOf("duck", 0);
  check(moved != before, "a drag on the bar's top half moves the value: " + std::to_string(before) + " to " + std::to_string(moved));
  check(heldSeen, "the part is held while the bar is dragged");
  check(dsp.undoSteps() == stepsBefore + 1 && dsp.undoLabel() == "setting", "the drag is one undo step");
  dsp.undo();
  check(valueOf("duck", 0) == before && dsp.undoSteps() == stepsBefore, "one undo takes it back");
  ed.editorTick(0.0);

  // A double click on the bar resets it to its default.
  {
    const float def = (float) line->info().defaultValue;
    router.mouseMove(a);
    router.mouseDown(a, 1);
    router.mouseMove(b);
    router.mouseUp(b);
    check(valueOf("duck", 0) != def, "(moved off the default first)");
    click(router, line->localToRoot({freeX(0.05f, 0.95f), rowCtl * 0.5f}), 2);
    check(near(valueOf("duck", 0), def), "a double click resets to the default: " + std::to_string(valueOf("duck", 0)));
  }
  ed.editorTick(0.0);

  // A click on the number opens the text box; a value and Enter sets it as one step.
  {
    const float target = (float) gsdf::toPlainValue(line->info(), 0.25);
    const size_t steps = dsp.undoSteps();
    const gfx::Rect n = line->box.bounds();
    click(router, line->localToRoot({n.centre().x, n.centre().y}));
    check(line->box.isEditing(), "a click on the number opens the text box");
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.4f", target);
    typeText(router, buf);
    key(router, gfx::KeyPress::Return);
    check(!line->box.isEditing(), "Return closes the box");
    check(std::fabs(valueOf("duck", 0) - target) < 0.001f * (float) (line->info().maxValue - line->info().minValue) + 1e-4f,
          "the typed value is set: " + std::to_string(valueOf("duck", 0)) + " for " + buf);
    check(dsp.undoSteps() == steps + 1, "typing a value is one undo step");
    (void) picture(ed, 1.0f);  // the paint after the box closed puts the number back
    const gfx::Rect m = line->box.bounds();
    const float e2 = line->bar.bounds().w * (float) gsdf::toNormalisedValue(line->info(), valueOf("duck", 0));
    check(near(m.w, line->box.font().stringWidth(line->box.text())) && (near(m.x, e2 + gap) || m.x < e2),
          "the number goes back to the fill's edge after the box closes: " + pt({m.x, m.w}));

    // Escape leaves it.
    const float keep = valueOf("duck", 0);
    const size_t steps2 = dsp.undoSteps();
    click(router, line->localToRoot({m.centre().x, m.centre().y}));
    check(line->box.isEditing(), "the number opens again");
    typeText(router, "9");
    key(router, gfx::KeyPress::Escape);
    check(!line->box.isEditing() && valueOf("duck", 0) == keep && dsp.undoSteps() == steps2, "Escape leaves the value and the history alone");
    (void) picture(ed, 1.0f);
    check(near(line->box.bounds().x, m.x) && near(line->box.bounds().w, m.w), "and the number is where it was: " + pt({line->box.bounds().x, line->box.bounds().w}));
  }
  ed.editorTick(0.0);

  // The strip: no switch shown; a plain click on the title row switches the block off, one step; again puts it back.
  bool anySwitch = false;
  for (const auto& n : map.nodes()) anySwitch = anySwitch || (n.second->kind() == ui::NodeKind::Block && n.second->bypass.isVisible());
  check(!anySwitch, "no block shows a switch");
  auto bypassed = [&](const char* id) { return bench::findBlock(dsp.model(), id)->bypass; };
  {
    const size_t steps = dsp.undoSteps();
    check(!bypassed("drive"), "(drive is in the sound)");
    click(router, titleOf(map, "drive"));
    ed.editorTick(0.0);
    check(bypassed("drive"), "a click on the title row bypasses the block");
    check(dsp.undoSteps() == steps + 1 && dsp.undoLabel() == "bypass", "as one undo step: " + dsp.undoLabel());
    check(selectionText(map) == "drive", "and selects it: " + selectionText(map));
    dsp.undo();
    ed.editorTick(0.0);
    check(!bypassed("drive") && dsp.undoSteps() == steps, "undo brings it back");
    click(router, titleOf(map, "drive"));
    click(router, titleOf(map, "drive"));
    ed.editorTick(0.0);
    check(!bypassed("drive"), "a second click puts it back");
    // A drag on the strip moves the block and does not bypass it.
    const bench::MapPoint was = dsp.nodePosition("drive");
    const gfx::Point g = titleOf(map, "drive");
    drag(router, g, {g.x + 37.0f, g.y + 23.0f});
    ed.editorTick(0.0);
    const bench::MapPoint now = dsp.nodePosition("drive");
    check((now.x != was.x || now.y != was.y) && !bypassed("drive"), "a drag on the strip moves the block and does not bypass it");
    // Shift-click adds to the selection and does not bypass.
    click(router, titleOf(map, "gain"), 1, true);
    ed.editorTick(0.0);
    check(!bypassed("gain") && !bypassed("drive"), "Shift-click does not bypass");
    // in and out have no switch: a click on them bypasses nothing.
    click(router, map.node("in")->localToRoot({rowCtl * 0.5f, ui::geo().titleH * 0.5f}));
    check(!bypassed("drive") && !bypassed("gain") && !bypassed("duck"), "a click on in bypasses nothing");
  }

  // The theme's choice off: the block's own switch is back, and a click on its title row does not bypass.
  theme.strip = false;
  map.rebuild();  // the boxes are built from the model again: the switch is shown or hidden as they are
  ed.editorTick(0.0);
  bool allSwitches = true;
  for (const auto& n : map.nodes())
    if (n.second->kind() == ui::NodeKind::Block) allSwitches = allSwitches && n.second->bypass.isVisible();
  check(allSwitches, "with the choice off every block shows its switch again");
  click(router, titleOf(map, "gain"));
  ed.editorTick(0.0);
  check(!bypassed("gain"), "and a click on the title row does not bypass");
  return g_fail == 0 ? 0 : 1;
}

}  // namespace

int report(int rc, const char* name) {
  std::printf("%s %s (%d failed)\n", name, rc == 0 ? "PASSED" : "FAILED", g_fail);
  return rc;
}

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
  if (argc >= 5 && std::string(argv[4]) == "extras_pages") return report(extrasPagesMode(current), "BENCH EXTRAS PAGES");
  if (argc >= 5 && std::string(argv[4]) == "extras_boxes") return report(extrasBoxesMode(current), "BENCH EXTRAS BOXES");
  if (argc >= 5 && std::string(argv[4]) == "theme_hook") return report(themeHookMode(current), "BENCH THEME HOOK");
  if (argc >= 5 && std::string(argv[4]) == "theme_geometry") return report(themeGeometryMode(current), "BENCH THEME GEOMETRY");
  if (argc >= 5 && std::string(argv[4]) == "theme_peaks")
    return report(themePeaksMode(current, argc >= 6 && std::string(argv[5]) == "shared"), "BENCH THEME PEAKS");
  if (argc >= 5 && std::string(argv[4]) == "theme_reading") return report(themeReadingMode(current), "BENCH THEME READING");
  if (argc >= 5 && std::string(argv[4]) == "theme_parts") return report(themePartsMode(current), "BENCH THEME PARTS");
  if (argc >= 5 && std::string(argv[4]) == "theme_tokens") return report(themeTokensMode(current), "BENCH THEME TOKENS");
  if (argc >= 5 && std::string(argv[4]) == "extras_menus") return report(extrasMenusMode(current), "BENCH EXTRAS MENUS");
  if (argc >= 5 && std::string(argv[4]) == "render_plain")  // the ctest bench_render_plain
    return renderPlainMode(current, argv[1], prefix, argc >= 7 && std::string(argv[5]) == "--write" ? argv[6] : nullptr);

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
