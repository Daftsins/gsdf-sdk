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
// Writes <prefix>_min.ppm, <prefix>_100.ppm (device scale 2) and <prefix>_max.ppm (its top-left 1600 x 1000 at device
// scale 1), current.gsdf open and drive selected, and <prefix>_100_hint.ppm with the pointer on drive's bar.
// A registered extra gets an area under the block list (the window's size unchanged), is attached with the open
// file, told of a new selection and detached when the window goes.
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
