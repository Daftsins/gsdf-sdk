// SPDX-License-Identifier: Apache-2.0
//
// Zoom: a whole editor scaled to its window, and a zoomable, pannable canvas.
//
// The canvas zooms and pans like a node editor's map.
//
// Both are built on Component::setZoom (component.h): a component whose
// contents are drawn scaled, with every click, repaint and drop mapped through
// the same factor, so nothing inside either of these knows it is zoomed -- a
// slider in a zoomed canvas drags in its own units and lands on the value
// under the pointer.
//
// ── ZoomFrame ───────────────────────────────────────────────────────────────
//
// An editor laid out ONCE at a design size, shown at whatever size the window
// is: a host's size call, a host's scale menu that resizes, the corner grip.
// The zoom follows the LOGICAL window size and nothing else; the display's
// scale (CLAP set_scale, VST3 content scale) stays what it always was -- more
// pixels for the same logical size -- and is not a zoom. Its limits come from
// the design size and the smallest text on it: zoomedEditorLimits in plugin.h.
//
// ── ZoomCanvas ──────────────────────────────────────────────────────────────
//
// A view onto a larger content component: Mod+wheel and a pinch zoom around
// the pointer, Mod+= and Mod+- step in equal steps on a log scale, Mod+0 is
// 100 %, Mod+1 fits every child; dragging empty space, scrolling (two-finger
// and the wheel, both axes) and Alt+arrows pan. Mod is the command modifier,
// Cmd on macOS and Ctrl elsewhere, as a KeyPress's ctrlDown and a
// MouseEvent's commandDown carry it.
#pragma once

#include <algorithm>
#include <cmath>
#include <functional>

#include "component.h"
#include "viewport.h"
#include "widgets.h"

namespace gsdf {
namespace gfx {

/**
 * A whole editor, zoomed with its window.
 *
 * Built with the design width and height and a Mode. The editor adds its
 * controls to content(). On every resize the content's zoom is
 * min(w / designW, h / designH), so the design always fits:
 *
 * - Fit (the default): content() is exactly the design, laid out once, and
 *   centred; nothing is ever clipped, and what is left over on one axis --
 *   under one zoomed unit when the window keeps the design's aspect, which
 *   zoomedEditorLimits makes it do -- is the ground colour.
 * - Fill: content() is the whole window, its logical size the window over the
 *   zoom -- the design on the tight axis and more on the loose one -- and
 *   onLayout is told that size on every resize, so the editor lays out again
 *   and gives the extra room to whatever can use it (a map, a list). Paired
 *   with zoomedEditorLimits(..., keepAspect = false): any window shape.
 */
class ZoomFrame : public Widget {
public:
  enum Mode { Fit, Fill };

  /** A frame for a design `designWidth` by `designHeight` logical units. A
   *  size that is not positive and finite is taken as 1, so the zoom stays
   *  finite. */
  ZoomFrame(float designWidth, float designHeight, Mode mode = Fit)
      : designW_(designWidth > 0.0f && std::isfinite(designWidth) ? designWidth : 1.0f),
        designH_(designHeight > 0.0f && std::isfinite(designHeight) ? designHeight : 1.0f),
        mode_(mode) {
    content_.setBounds({0.0f, 0.0f, designW_, designH_});
    addChild(&content_);
  }

  /** Fill only: the content's logical width and height, after each resize. */
  std::function<void(float width, float height)> onLayout;

  /** What the editor lays its controls out in: designWidth() by
   *  designHeight() in its own units (Fit), or the logical size onLayout
   *  reports (Fill). */
  Component& content() { return content_; }
  /** The design width the frame was built with. */
  float designWidth() const { return designW_; }
  /** The design height the frame was built with. */
  float designHeight() const { return designH_; }
  Mode mode() const { return mode_; }
  /** The zoom the content is drawn at now: 1 at the design size. */
  float contentZoom() const { return content_.zoom(); }
  /** The content's size in its own units: the design (Fit), the window over the zoom (Fill). */
  float logicalWidth() const { return content_.bounds().w / content_.zoom(); }
  float logicalHeight() const { return content_.bounds().h / content_.zoom(); }

  void resized() override {
    const Rect b = localBounds();
    const float z = (std::min)(b.w / designW_, b.h / designH_);
    if (!(z > 0.0f) || !std::isfinite(z)) return;
    if (mode_ == Fill) {
      content_.setBounds({0.0f, 0.0f, b.w, b.h});
      content_.setZoom(z);
      if (onLayout) onLayout(b.w / z, b.h / z);
      return;
    }
    const float w = designW_ * z, h = designH_ * z;
    content_.setBounds({(b.w - w) * 0.5f, (b.h - h) * 0.5f, w, h});
    content_.setZoom(z);
  }

  void paint(Graphics& g) override { g.fillAll(lookAndFeel().background()); }

private:
  float designW_, designH_;
  Mode mode_;
  Component content_;
};

/**
 * A zoomable, pannable view of one content component: a node editor's map.
 *
 * setContent() puts a component in it (not owned); the content keeps its own
 * size and its children keep their own coordinates, and the view is a zoom
 * and a pan over it. The content's own background lets presses through, so a
 * press on empty space pans while a press on one of its children goes to the
 * child -- which keeps working at any zoom.
 *
 * View units are this widget's own; content units the content's.
 * contentToView(p) is zoom * (p + origin), where origin is where the
 * content's (0, 0) sits, in content units, from the view's top-left.
 */
class ZoomCanvas : public Widget {
public:
  /** One zoom step: 2^(1/4). Equal steps on a log scale (REQ-31) are one
   *  constant ratio; four of them double, so the steps from 100 % are 119 %,
   *  141 %, 168 %, 200 % and, down, 84 %, 71 %, 59 %, 50 %. */
  static constexpr float kStep = 1.18920711500272f;  // 2^(1/4), std::exp2(0.25)
  /** The steps either side of 100 % the zoom may go: eight, so 2^(+-8/4). */
  static constexpr int kStepsEachWay = 8;
  /** The most zoomed in: kStep^8 = 2^2 = 400 %. */
  static constexpr float kMaxZoom = 4.0f;
  /** The least, unless the content needs less to be seen whole (minZoom):
   *  kStep^-8 = 2^-2 = 25 %. */
  static constexpr float kMinZoom = 0.25f;
  /** How far Alt+arrow pans, in view units: one GenericEditor::kRowHeight
   *  (34, plugin_editor.h), a row of a generic editor. Not included from
   *  there, which would pull the whole plugin layer into gfx/; the canvas
   *  test asserts the two are equal. */
  static constexpr float kArrowPan = 34.0f;
  /** The margin Mod+1 leaves round what it fits, in view units:
   *  GenericEditor::kPadding (12, plugin_editor.h), the editor's margin;
   *  asserted equal in the canvas test. */
  static constexpr float kFitMargin = 12.0f;

  ZoomCanvas() {
    setWantsKeyboardFocus(true);
    surface_.setInterceptsMouse(false);
    addChild(&surface_);
  }

  /** Show `c` (not owned; null shows nothing). Its background is made to let
   *  presses through (setInterceptsMouse(false)) so empty space pans; its
   *  children are hit as before. The view starts at 100 % with the content's
   *  top-left at the view's. */
  void setContent(Component* c) {
    if (content_ == c) return;
    if (content_ && content_->parent() == &surface_) surface_.removeChild(content_);
    content_ = c;
    if (content_) {
      content_->setInterceptsMouse(false);
      const Rect b = content_->bounds();
      content_->setBounds({0.0f, 0.0f, b.w, b.h});
      surface_.addChild(content_);
    }
    surface_.setZoom(1.0f);
    changed();
  }
  /** The content setContent gave, or null. */
  Component* content() const { return content_; }

  /** View units per content unit: 1 is 100 %. */
  float zoom() const { return surface_.zoom(); }

  /** Where the content's (0, 0) is in the view, in view units. */
  Point contentOrigin() const { return contentToView({0.0f, 0.0f}); }

  /** A point in the view, in the content's units. */
  Point viewToContent(Point v) const {
    const float z = zoom();
    const Point o = offset();
    return {v.x / z - o.x, v.y / z - o.y};
  }
  /** A point in the content, in the view's units. */
  Point contentToView(Point c) const {
    const float z = zoom();
    const Point o = offset();
    return {(c.x + o.x) * z, (c.y + o.y) * z};
  }

  /** The least zoom allowed now: kMinZoom, or less when the content's
   *  children need less to fit the view whole (fitZoom). */
  float minZoom() const {
    const float f = fitZoom(childrenArea());
    return f > 0.0f ? (std::min)(kMinZoom, f) : kMinZoom;
  }

  /** Zoom to `z`, held to minZoom() .. kMaxZoom, keeping the content point
   *  under `anchorInView` where it is. */
  void setZoom(float z, Point anchorInView) {
    if (!(z > 0.0f) || !std::isfinite(z)) return;
    z = (std::max)(minZoom(), (std::min)(kMaxZoom, z));
    const Point under = viewToContent(anchorInView);
    surface_.setZoom(z);
    surface_.setBounds(localBounds());
    // The same content point back under the anchor: anchor / z - origin.
    setOffset({anchorInView.x / z - under.x, anchorInView.y / z - under.y});
  }

  /** `steps` zoom steps (kStep each; negative zooms out, a fraction a part of
   *  one), about `anchorInView`. */
  void step(float steps, Point anchorInView) { setZoom(zoom() * std::exp2(steps * 0.25f), anchorInView); }

  /** Back to 100 %, about the view's centre. */
  void resetZoom() { setZoom(1.0f, centre()); }

  /** Zoom and pan so `contentArea` (content units) fills the view less
   *  kFitMargin on every side, centred; held to kMaxZoom so a small area is
   *  not blown up past it. Nothing for an empty area. */
  void fit(const Rect& contentArea) {
    const float f = fitZoom(contentArea);
    if (!(f > 0.0f)) return;
    const float z = (std::min)(kMaxZoom, f);
    surface_.setZoom(z);
    surface_.setBounds(localBounds());
    const Rect v = localBounds();
    setOffset({v.w * 0.5f / z - (contentArea.x + contentArea.w * 0.5f),
               v.h * 0.5f / z - (contentArea.y + contentArea.h * 0.5f)});
  }

  /** Fit every child of the content (Mod+1): the union of their bounds. */
  void fitAll() { fit(childrenArea()); }

  /** Move the content by (dx, dy) view units: positive moves it right and
   *  down, as a drag to the right and down does. */
  void pan(float dx, float dy) {
    const float z = zoom();
    const Point o = offset();
    setOffset({o.x + dx / z, o.y + dy / z});
  }

  /** Told after the zoom or the pan changed. */
  std::function<void()> onViewChanged;

  // ── Input ──────────────────────────────────────────────────────────────

  /** Yes: the wheel pans this, so a control inside it leaves the wheel to it
   *  (Component::hasScrollableAncestor). */
  bool wouldScroll() const override { return content_ != nullptr; }

  bool mouseScroll(const MouseEvent& e, float dx, float dy, bool precise) override {
    if (!content_) return false;
    if (e.commandDown) {
      // One notch is one step; a trackpad's points are notches at the
      // router's rate (MouseRouter::kPointsPerNotch), so both feel alike.
      const float notches = precise ? dy / MouseRouter::kPointsPerNotch : dy;
      step(notches, e.position);
      return true;
    }
    if (precise) {
      pan(dx, dy);  // a trackpad pans by its points
      return true;
    }
    // A wheel's notch pans as far as a Viewport's (ScrollBar::kWheelStep).
    // Shift turns a vertical wheel sideways, the desktop convention for a
    // mouse with one wheel; the SDK's Viewport has no Shift rule, so this is
    // the canvas's own choice.
    if (e.shiftDown && dx == 0.0f) pan(dy * ScrollBar::kWheelStep, 0.0f);
    else pan(dx * ScrollBar::kWheelStep, dy * ScrollBar::kWheelStep);
    return true;
  }

  bool mouseWheel(const MouseEvent& e, float delta) override {
    // A peer that sends only notches (Android): the vertical scroll above.
    return mouseScroll(e, 0.0f, delta, false);
  }

  bool mouseMagnify(const MouseEvent& e, float factor) override {
    if (!content_) return false;
    setZoom(zoom() * factor, e.position);
    return true;
  }

  void mouseDown(const MouseEvent&) override {
    // Only empty space arrives here: a child of the content takes its own
    // press, and the content and the surface let theirs through.
    panAtDown_ = offset();
    dragging_ = content_ != nullptr;
  }
  void mouseDrag(const MouseEvent& e) override {
    if (!dragging_) return;
    // From where the press began, not the last move, so a long drag does not
    // drift by rounding.
    const float z = zoom();
    setOffset({panAtDown_.x + e.dragDistanceX() / z, panAtDown_.y + e.dragDistanceY() / z});
  }
  void mouseUp(const MouseEvent&) override { dragging_ = false; }

  // The middle button pans from anywhere in the view, over a child too: a
  // press on a node reaches here (MouseRouter::middleDown asks each parent).
  bool middleDown(const MouseEvent& e) override {
    middleLast_ = e.rootPosition;
    return true;
  }
  void middleDrag(const MouseEvent& e) override {
    // Root units to view units: the view may itself sit inside a zoom.
    const Point a = rootToLocal(middleLast_), b = rootToLocal(e.rootPosition);
    middleLast_ = e.rootPosition;
    pan(b.x - a.x, b.y - a.y);
  }

  bool keyPressed(const KeyPress& key) override {
    if (!content_) return false;
    if (key.ctrlDown && !key.altDown) {
      // '+' as well as '=': the same key with Shift on most layouts.
      if (key.character == '=' || key.character == '+') step(1.0f, centre());
      else if (key.character == '-') step(-1.0f, centre());
      else if (key.character == '0') resetZoom();
      else if (key.character == '1') fitAll();
      else return false;
      return true;
    }
    if (key.altDown && !key.ctrlDown) {
      // The VIEW moves the way the arrow points, so the content moves the
      // other way.
      if (key.is(KeyPress::Left)) pan(kArrowPan, 0.0f);
      else if (key.is(KeyPress::Right)) pan(-kArrowPan, 0.0f);
      else if (key.is(KeyPress::Up)) pan(0.0f, kArrowPan);
      else if (key.is(KeyPress::Down)) pan(0.0f, -kArrowPan);
      else return false;
      return true;
    }
    return false;
  }

  void resized() override { surface_.setBounds(localBounds()); }

  void paint(Graphics& g) override { g.fillAll(lookAndFeel().background()); }

private:
  /** The content's origin in the surface, in content units. */
  Point offset() const {
    if (!content_) return {0.0f, 0.0f};
    return {content_->bounds().x, content_->bounds().y};
  }
  void setOffset(Point o) {
    if (content_) {
      const Rect b = content_->bounds();
      content_->setBounds({o.x, o.y, b.w, b.h});
    }
    changed();
  }
  void changed() {
    repaint();
    if (onViewChanged) onViewChanged();
  }
  Point centre() const { return {localBounds().w * 0.5f, localBounds().h * 0.5f}; }

  /** The zoom that shows `area` whole inside the view less the margin; 0
   *  when there is no such zoom (an empty area or view). */
  float fitZoom(const Rect& area) const {
    const Rect v = localBounds();
    const float w = v.w - 2.0f * kFitMargin, h = v.h - 2.0f * kFitMargin;
    if (area.w <= 0.0f || area.h <= 0.0f || w <= 0.0f || h <= 0.0f) return 0.0f;
    return (std::min)(w / area.w, h / area.h);
  }

  /** The union of the content's visible children, in content units. */
  Rect childrenArea() const {
    Rect u;
    bool any = false;
    if (content_)
      for (const Component* c : content_->children()) {
        if (!c->isVisible()) continue;
        u = any ? u.united(c->bounds()) : c->bounds();
        any = true;
      }
    return u;
  }

  /** Holds the content at the zoom; the whole view, letting presses through. */
  Component surface_;
  Component* content_ = nullptr;
  Point panAtDown_;
  bool dragging_ = false;
  Point middleLast_;  // the middle button's last root position
};

}  // namespace gfx
}  // namespace gsdf
