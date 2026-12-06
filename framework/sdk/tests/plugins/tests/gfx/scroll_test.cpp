// Both wheel axes, precise deltas and a pinch reaching components through a MouseRouter (plan 03-03).
//
//   scroll_test
//
// A horizontal scroll reaches a component that takes mouseScroll, with its modifiers; a component that does not
// take it still gets the notches it always got (a wheel click as one notch, a trackpad's points one notch per
// 12 of travel, the remainder carried); a scroll nothing under the pointer takes bubbles to a parent that does; a
// pinch reaches mouseMagnify with its factor and bubbles the same way. What the peers send cannot run here; the
// router is the one path all of them call.
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include <gsdf/gfx/component.h>

namespace {

namespace gfx = gsdf::gfx;

int g_fail = 0;
void check(bool ok, const std::string& what) {
  std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
  if (!ok) ++g_fail;
}
std::string num(float v) {
  char b[32];
  std::snprintf(b, sizeof b, "%g", v);
  return b;
}

// Takes scroll and pinch; records what arrived.
struct Taker : gfx::Component {
  bool mouseScroll(const gfx::MouseEvent& e, float dx, float dy, bool precise) override {
    scrolls.push_back({dx, dy});
    lastPrecise = precise;
    lastEvent = e;
    return true;
  }
  bool mouseMagnify(const gfx::MouseEvent& e, float factor) override {
    factors.push_back(factor);
    lastEvent = e;
    return true;
  }
  bool mouseWheel(const gfx::MouseEvent&, float delta) override {
    notches.push_back(delta);
    return true;
  }
  std::vector<gfx::Point> scrolls;
  std::vector<float> factors, notches;
  bool lastPrecise = false;
  gfx::MouseEvent lastEvent;
};

// Knows only the old wheel: what every widget written before this is.
struct NotchOnly : gfx::Component {
  bool mouseWheel(const gfx::MouseEvent& e, float delta) override {
    notches.push_back(delta);
    lastEvent = e;
    return true;
  }
  std::vector<float> notches;
  gfx::MouseEvent lastEvent;
};

// Takes nothing at all.
struct Plain : gfx::Component {};

}  // namespace

int main() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  gfx::Component root;
  root.setBounds({0.0f, 0.0f, 300.0f, 100.0f});
  Taker taker;
  taker.setBounds({0.0f, 0.0f, 100.0f, 100.0f});
  NotchOnly old;
  old.setBounds({100.0f, 0.0f, 100.0f, 100.0f});
  Taker parent;
  parent.setBounds({200.0f, 0.0f, 100.0f, 100.0f});
  Plain inside;
  inside.setBounds({10.0f, 10.0f, 50.0f, 50.0f});
  parent.addChild(&inside);
  root.addChild(&taker);
  root.addChild(&old);
  root.addChild(&parent);
  gfx::MouseRouter router(root);

  std::printf("a component that takes the scroll\n");
  router.mouseScroll({50.0f, 50.0f}, 7.5f, 0.0f, true, /*shift*/ false, /*ctrl*/ false, /*alt*/ true,
                     /*command*/ true);
  check(taker.scrolls.size() == 1 && taker.scrolls[0].x == 7.5f && taker.scrolls[0].y == 0.0f,
        "a horizontal precise scroll of 7.5 points arrives as dx 7.5, dy 0");
  check(taker.lastPrecise, "marked precise");
  check(taker.lastEvent.altDown && taker.lastEvent.commandDown && !taker.lastEvent.shiftDown,
        "with its modifiers (alt and command held)");
  check(taker.lastEvent.position.x == 50.0f && taker.lastEvent.position.y == 50.0f, "at the pointer, in its units");
  check(taker.notches.empty(), "and no notch on top of it");
  router.mouseScroll({50.0f, 50.0f}, -1.0f, 0.0f, false);
  check(taker.scrolls.size() == 2 && taker.scrolls[1].x == -1.0f && !taker.lastPrecise,
        "a horizontal wheel click arrives as dx -1, not precise");

  std::printf("a component that only knows the wheel\n");
  router.mouseScroll({150.0f, 50.0f}, 0.0f, 1.0f, false, true, false, false);
  check(old.notches.size() == 1 && old.notches[0] == 1.0f, "a wheel click up is one notch of +1");
  check(old.lastEvent.shiftDown, "with Shift, as before");
  router.mouseScroll({150.0f, 50.0f}, 0.0f, -0.5f, false);
  check(old.notches.size() == 2 && old.notches[1] == -0.5f, "a fine wheel's half notch stays a half notch");
  old.notches.clear();
  // A trackpad: points accumulate, a notch per 12 (the Cocoa peer's rule, now the router's).
  for (int i = 0; i < 5; ++i) router.mouseScroll({150.0f, 50.0f}, 0.0f, 5.0f, true);
  check(old.notches.size() == 2 && old.notches[0] == 1.0f && old.notches[1] == 1.0f,
        "25 points of trackpad travel up are two notches (" + num((float) old.notches.size()) + ")");
  router.mouseScroll({150.0f, 50.0f}, 0.0f, 11.0f, true);
  check(old.notches.size() == 3, "the 1 point left over and 11 more make the third");
  old.notches.clear();
  for (int i = 0; i < 3; ++i) router.mouseScroll({150.0f, 50.0f}, 0.0f, -8.0f, true);
  check(old.notches.size() == 2 && old.notches[0] == -1.0f && old.notches[1] == -1.0f,
        "24 points down are two notches of -1");
  old.notches.clear();
  router.mouseScroll({150.0f, 50.0f}, 40.0f, 0.0f, true);
  router.mouseScroll({150.0f, 50.0f}, 3.0f, 0.0f, false);
  check(old.notches.empty(), "a horizontal scroll is no notch: the wheel was only ever vertical");
  router.mouseWheel({150.0f, 50.0f}, 2.0f);
  check(old.notches.size() == 1 && old.notches[0] == 2.0f, "mouseWheel itself is unchanged");

  std::printf("bubbling\n");
  router.mouseScroll({220.0f, 20.0f}, 0.0f, 3.0f, true);
  check(parent.scrolls.size() == 1 && parent.scrolls[0].y == 3.0f,
        "a scroll over a child that takes nothing reaches its parent");
  router.mouseMagnify({220.0f, 20.0f}, 1.25f, false, false, false, true);
  check(parent.factors.size() == 1 && parent.factors[0] == 1.25f, "and so does a pinch, with its factor 1.25");
  check(parent.lastEvent.commandDown && parent.lastEvent.position.x == 20.0f,
        "with its modifiers, at the pointer in the receiver's units");

  std::printf("the pinch\n");
  router.mouseMagnify({50.0f, 50.0f}, 0.8f);
  check(taker.factors.size() == 1 && taker.factors[0] == 0.8f, "a pinch in reaches mouseMagnify with 0.8");
  old.notches.clear();
  router.mouseMagnify({150.0f, 50.0f}, 1.5f);
  check(old.notches.empty(), "a pinch over a component that takes none is not a wheel");

  std::printf("%s\n", g_fail ? "FAILED" : "all passed");
  return g_fail ? 1 : 0;
}
