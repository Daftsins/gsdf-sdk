// gsdf::gfx::ZoomCanvas (plan 03-03): zooms around the pointer in equal log steps, fits any content, pans by drag,
// scroll and keys, and the controls inside it keep working at any zoom.
//
//   canvas_test
//
// Driven through a MouseRouter with the canvas inside a root at an offset, so every position is a root position as
// a peer would hand it. Where a content point is drawn is computed by hand from the canvas's position, its zoom and
// the content's origin, never through the mappings under test.
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include <gsdf/gfx/plugin_editor.h>
#include <gsdf/gfx/zoom.h>

namespace {

namespace gfx = gsdf::gfx;

// The canvas's pan and margin are the generic editor's row and padding; zoom.h cannot include plugin_editor.h.
static_assert(gfx::ZoomCanvas::kArrowPan == gfx::GenericEditor::kRowHeight, "Alt+arrow pans one editor row");
static_assert(gfx::ZoomCanvas::kFitMargin == gfx::GenericEditor::kPadding, "the fit margin is the editor's");

int g_fail = 0;
void check(bool ok, const std::string& what) {
  std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
  if (!ok) ++g_fail;
}
std::string pt(gfx::Point p) {
  char b[64];
  std::snprintf(b, sizeof b, "(%.5f, %.5f)", p.x, p.y);
  return b;
}
std::string num(float v) {
  char b[32];
  std::snprintf(b, sizeof b, "%.6g", v);
  return b;
}
bool near(gfx::Point a, gfx::Point b, float tol = 1e-4f) {
  return std::fabs(a.x - b.x) <= tol && std::fabs(a.y - b.y) <= tol;
}

gfx::KeyPress modKey(uint32_t c) {
  gfx::KeyPress k;
  k.character = c;
  k.ctrlDown = true;  // Cmd on macOS arrives as ctrlDown (KeyPress)
  return k;
}
gfx::KeyPress altArrow(int code) {
  gfx::KeyPress k;
  k.keyCode = code;
  k.altDown = true;
  return k;
}

// A node: a box that takes its own presses.
struct Node : gfx::Component {
  void mouseDown(const gfx::MouseEvent&) override { ++presses; }
  int presses = 0;
};

// The canvas in a root, at an offset; a content big enough for a line of `nodes` boxes 80 x 40, 120 apart.
struct Scene {
  gfx::Component root;
  gfx::ZoomCanvas canvas;
  gfx::Component content;
  std::vector<std::unique_ptr<Node>> nodes;
  std::unique_ptr<gfx::MouseRouter> router;
  static constexpr float kCanvasX = 50.0f, kCanvasY = 40.0f;

  explicit Scene(int count) {
    root.setBounds({0.0f, 0.0f, 900.0f, 700.0f});
    canvas.setBounds({kCanvasX, kCanvasY, 800.0f, 600.0f});
    root.addChild(&canvas);
    content.setBounds({0.0f, 0.0f, 120.0f * (float) count + 800.0f, 400.0f});
    for (int i = 0; i < count; ++i) {
      nodes.push_back(std::make_unique<Node>());
      nodes.back()->setBounds({100.0f + 120.0f * (float) i, 150.0f, 80.0f, 40.0f});
      content.addChild(nodes.back().get());
    }
    canvas.setContent(&content);
    router = std::make_unique<gfx::MouseRouter>(root);
  }

  // Where a content point is drawn in the root, by hand: canvas position + zoom * (point + content origin).
  gfx::Point drawn(gfx::Point c) const {
    const float z = canvas.zoom();
    const gfx::Rect o = content.bounds();  // the content's origin, in content units, inside the view
    return {kCanvasX + z * (c.x + o.x), kCanvasY + z * (c.y + o.y)};
  }
  // The content point drawn at a root point, by hand: the inverse of drawn().
  gfx::Point under(gfx::Point r) const {
    const float z = canvas.zoom();
    const gfx::Rect o = content.bounds();
    return {(r.x - kCanvasX) / z - o.x, (r.y - kCanvasY) / z - o.y};
  }
};

void zoomAroundPointer() {
  std::printf("Mod+wheel zooms around the pointer\n");
  Scene s(3);
  const gfx::Point at[5] = {{60.0f, 50.0f}, {450.0f, 340.0f}, {845.0f, 635.0f}, {123.4f, 600.7f}, {700.25f, 77.5f}};
  for (int i = 0; i < 5; ++i) {
    const gfx::Point c = s.under(at[i]);
    const float before = s.canvas.zoom();
    s.router->mouseScroll(at[i], 0.0f, i % 2 ? -1.0f : 1.0f, false, false, false, false, /*command*/ true);
    const float after = s.canvas.zoom();
    check(std::fabs(after / before - (i % 2 ? 1.0f / gfx::ZoomCanvas::kStep : gfx::ZoomCanvas::kStep)) < 1e-5f,
          "one notch is one step: " + num(before) + " -> " + num(after));
    check(near(s.drawn(c), at[i]),
          "the content point " + pt(c) + " stays under the pointer " + pt(at[i]) + " (now " + pt(s.drawn(c)) + ")");
    check(near(s.content.localToRoot(c), at[i]), "and the content's own mapping agrees");
  }
  // A pinch, around the pointer too.
  const gfx::Point p(300.0f, 200.0f);
  const gfx::Point c = s.under(p);
  s.router->mouseMagnify(p, 1.3f);
  check(near(s.drawn(c), p), "a pinch keeps the point under the pointer");
  // Precise Mod+scroll: 12 points are one step.
  const float z0 = s.canvas.zoom();
  s.router->mouseScroll(p, 0.0f, gfx::MouseRouter::kPointsPerNotch, true, false, false, false, true);
  check(std::fabs(s.canvas.zoom() / z0 - gfx::ZoomCanvas::kStep) < 1e-5f, "12 trackpad points with Mod are one step");
}

void steps() {
  std::printf("steps\n");
  Scene s(3);
  s.router->setFocus(&s.canvas);
  s.router->keyPressed(modKey('='));
  check(std::fabs(s.canvas.zoom() - gfx::ZoomCanvas::kStep) < 1e-6f, "Mod+= is one step: " + num(s.canvas.zoom()));
  s.router->keyPressed(modKey('0'));
  check(s.canvas.zoom() == 1.0f, "Mod+0 is 100 %");
  for (int i = 0; i < 4; ++i) s.router->keyPressed(modKey('='));
  check(std::fabs(s.canvas.zoom() - 2.0f) < 1e-5f, "4 x Mod+= doubles: " + num(s.canvas.zoom()));
  for (int i = 0; i < 4; ++i) s.router->keyPressed(modKey('-'));
  check(std::fabs(s.canvas.zoom() - 1.0f) < 1e-5f, "4 x Mod+- halves it back: " + num(s.canvas.zoom()));
  for (int i = 0; i < 20; ++i) s.router->keyPressed(modKey('='));
  check(s.canvas.zoom() == gfx::ZoomCanvas::kMaxZoom, "held at 400 %");
  for (int i = 0; i < 40; ++i) s.router->keyPressed(modKey('-'));
  check(s.canvas.zoom() == gfx::ZoomCanvas::kMinZoom, "held at 25 % for content that fits at 25 %");
  s.router->keyPressed(modKey('0'));
  check(s.canvas.zoom() == 1.0f, "Mod+0 back to 100 %");
}

void fits(int count) {
  std::printf("Mod+1 fits a line of %d nodes\n", count);
  Scene s(count);
  s.router->setFocus(&s.canvas);
  s.router->keyPressed(modKey('1'));
  const gfx::Rect view(Scene::kCanvasX, Scene::kCanvasY, 800.0f, 600.0f);
  int inside = 0;
  for (const auto& n : s.nodes) {
    const gfx::Point a = s.drawn({n->bounds().x, n->bounds().y});
    const gfx::Point b = s.drawn({n->bounds().x + n->bounds().w, n->bounds().y + n->bounds().h});
    if (a.x >= view.x && a.y >= view.y && b.x <= view.x + view.w && b.y <= view.y + view.h) ++inside;
  }
  check(inside == count, std::to_string(inside) + " of " + std::to_string(count) + " nodes wholly inside the view at " +
                             num(s.canvas.zoom() * 100.0f) + " %");
  if (count >= 400) {
    check(s.canvas.zoom() < gfx::ZoomCanvas::kMinZoom, "below 25 %: the range reaches down to the fit");
    // Zooming out from there stays at the fit, not back up to 25 %.
    const float fitZ = s.canvas.zoom();
    s.router->keyPressed(modKey('-'));
    check(s.canvas.zoom() == fitZ, "Mod+- at the fit stays at the fit");
  }
  // The middle node is reachable at the fit: a click at its drawn centre lands on it.
  Node& mid = *s.nodes[(size_t) count / 2];
  const gfx::Point centre = s.drawn({mid.bounds().x + 40.0f, mid.bounds().y + 20.0f});
  s.router->mouseDown(centre);
  s.router->mouseUp(centre);
  check(mid.presses == 1, "a click at the middle node's drawn centre " + pt(centre) + " lands on it");
}

void panning() {
  std::printf("panning\n");
  Scene s(3);
  // Empty space: content point (20, 20) is in no node.
  const gfx::Point from = s.drawn({20.0f, 20.0f});
  const gfx::Point origin0 = s.drawn({0.0f, 0.0f});
  s.router->mouseMove(from);
  s.router->mouseDown(from);
  s.router->mouseMove({from.x + 37.5f, from.y - 12.25f});
  s.router->mouseMove({from.x + 75.0f, from.y - 24.5f});
  s.router->mouseUp({from.x + 75.0f, from.y - 24.5f});
  const gfx::Point origin1 = s.drawn({0.0f, 0.0f});
  check(near({origin1.x - origin0.x, origin1.y - origin0.y}, {75.0f, -24.5f}),
        "a drag on empty space pans by the drag (75, -24.5): moved " +
            pt({origin1.x - origin0.x, origin1.y - origin0.y}));
  check(s.router->focused() == &s.canvas, "and the press gave the canvas the keyboard");

  Node& n = *s.nodes[0];
  const gfx::Point onNode = s.drawn({n.bounds().x + 10.0f, n.bounds().y + 10.0f});
  s.router->mouseDown(onNode);
  s.router->mouseMove({onNode.x + 50.0f, onNode.y + 50.0f});
  s.router->mouseUp({onNode.x + 50.0f, onNode.y + 50.0f});
  check(n.presses == 1, "a press on a node goes to the node");
  check(near(s.drawn({0.0f, 0.0f}), origin1), "and its drag does not pan");

  // Alt+arrows: the view moves the arrow's way, one editor row.
  s.router->setFocus(&s.canvas);
  gfx::Point before = s.drawn({0.0f, 0.0f});
  s.router->keyPressed(altArrow(gfx::KeyPress::Right));
  gfx::Point after = s.drawn({0.0f, 0.0f});
  check(near({after.x - before.x, after.y - before.y}, {-34.0f, 0.0f}),
        "Alt+Right pans 34: the content moved " + pt({after.x - before.x, after.y - before.y}));
  s.router->keyPressed(modKey('='));  // and at another zoom it is still 34 view units
  before = s.drawn({0.0f, 0.0f});
  s.router->keyPressed(altArrow(gfx::KeyPress::Down));
  after = s.drawn({0.0f, 0.0f});
  check(near({after.x - before.x, after.y - before.y}, {0.0f, -34.0f}), "Alt+Down pans 34 at 119 % too");

  // Scrolling: a trackpad by its points, both axes; a wheel notch as far as a Viewport's; Shift turns it sideways.
  const gfx::Point p(400.0f, 300.0f);
  before = s.drawn({0.0f, 0.0f});
  s.router->mouseScroll(p, 6.5f, -3.25f, true);
  after = s.drawn({0.0f, 0.0f});
  check(near({after.x - before.x, after.y - before.y}, {6.5f, -3.25f}), "two-finger scroll pans by its points");
  before = after;
  s.router->mouseScroll(p, 0.0f, 1.0f, false);
  after = s.drawn({0.0f, 0.0f});
  check(near({after.x - before.x, after.y - before.y}, {0.0f, gfx::ScrollBar::kWheelStep}),
        "a wheel notch up pans the content down one Viewport step");
  before = after;
  s.router->mouseScroll(p, 0.0f, -1.0f, false, /*shift*/ true);
  after = s.drawn({0.0f, 0.0f});
  check(near({after.x - before.x, after.y - before.y}, {-gfx::ScrollBar::kWheelStep, 0.0f}),
        "Shift+wheel pans sideways");
  before = after;
  s.router->mouseScroll(p, 1.0f, 0.0f, false);
  after = s.drawn({0.0f, 0.0f});
  check(near({after.x - before.x, after.y - before.y}, {gfx::ScrollBar::kWheelStep, 0.0f}),
        "a horizontal wheel notch pans sideways");
}

void sliderInside(float zoom) {
  std::printf("a slider inside the canvas at %g\n", zoom);
  Scene s(1);
  gfx::Slider slider(gfx::Slider::Style::LinearBar);
  slider.setBounds({300.0f, 60.0f, 200.0f, 24.0f});
  s.content.addChild(&slider);
  // About the slider's centre (content (400, 72), at the view's (400, 72) before any pan), so it stays in view.
  s.canvas.setZoom(zoom, {400.0f, 72.0f});
  check(std::fabs(s.canvas.zoom() - zoom) < 1e-6f, "the canvas is at " + num(s.canvas.zoom()));
  // A bar's value is the position across it (widgets.h valueFromPosition): 0.3 of the way is 0.3.
  const gfx::Point at30 = s.drawn({300.0f + 0.3f * 200.0f, 72.0f});
  const gfx::Point at70 = s.drawn({300.0f + 0.7f * 200.0f, 72.0f});
  const gfx::Point origin = s.drawn({0.0f, 0.0f});
  s.router->mouseMove(at30);
  s.router->mouseDown(at30);
  check(std::fabs(slider.value() - 0.3f) < 1e-4f, "a press 0.3 across its drawn width sets 0.3: " + num(slider.value()));
  s.router->mouseMove(at70);
  check(std::fabs(slider.value() - 0.7f) < 1e-4f, "dragging to 0.7 across sets 0.7: " + num(slider.value()));
  s.router->mouseUp(at70);
  check(near(s.drawn({0.0f, 0.0f}), origin), "and the canvas did not pan");
}

}  // namespace

// The middle button pans from anywhere, a node included, and the node never hears of it.
void middlePan() {
  std::printf("middle button\n");
  for (int onNode = 0; onNode < 2; ++onNode) {
    Scene s(3);
    s.router->keyPressed(modKey('='));  // at 119 %, so view units and content units differ
    Node& n = *s.nodes[1];
    const gfx::Point from = onNode ? s.drawn({n.bounds().x + 10.0f, n.bounds().y + 10.0f}) : s.drawn({20.0f, 20.0f});
    const gfx::Point origin0 = s.drawn({0.0f, 0.0f});
    s.router->middleDown(from);
    s.router->mouseMove({from.x + 30.0f, from.y + 10.0f});
    s.router->mouseMove({from.x - 41.5f, from.y + 22.75f});
    s.router->middleUp({from.x - 41.5f, from.y + 22.75f});
    const gfx::Point origin1 = s.drawn({0.0f, 0.0f});
    const char* where = onNode ? "on a node" : "on empty space";
    check(near({origin1.x - origin0.x, origin1.y - origin0.y}, {-41.5f, 22.75f}),
          std::string("a middle drag ") + where + " pans by the drag (-41.5, 22.75): moved " +
              pt({origin1.x - origin0.x, origin1.y - origin0.y}));
    check(n.presses == 0, std::string("and the node got no press (") + where + ")");
    check(s.router->middleCaptured() == nullptr, "the gesture is over after the release");
    s.router->mouseMove({from.x, from.y});
    check(near(s.drawn({0.0f, 0.0f}), origin1), "a plain move after it does not pan");
  }
}

int main() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  zoomAroundPointer();
  steps();
  fits(3);
  fits(40);
  fits(400);
  panning();
  middlePan();
  sliderInside(0.5f);
  sliderInside(3.0f);
  std::printf("%s\n", g_fail ? "FAILED" : "all passed");
  return g_fail ? 1 : 0;
}
