// Component::setZoom (plan 03-03): a component draws its contents scaled and every mapping follows, so a click,
// a repaint, a drop and the pixels all land where the component is drawn.
//
//   zoom_test
//
// Two trees: a zoom of 0.5 inside one of 2.5 (1.25 overall, through two levels), and one zoom of 1.37. In each,
// a probe component is clicked at its drawn centre through a MouseRouter (it must get the press, at its own centre
// within 1e-4), clicked 1 px outside each drawn edge (it must not), rendered into a Bitmap (its 1-unit frame on
// the scaled device pixels), repainted (the root's damage is the scaled rectangle) and dropped on (files and an
// internal drag, at the local point). Then text: 10 px under a zoom of 2 is as tall as 20 px unzoomed, +-1 px.
// Where each expected number comes from is computed BY HAND from the bounds and zooms, never through the mappings
// under test.
//
// Then the whole-editor zoom: gsdf::gfx::ZoomFrame and gsdf::zoomedEditorLimits. For 20 sizes from the smallest to
// the largest applyEditorConstraints gives (both ends and odd sizes among them), for two designs, the content is
// drawn inside the window on all four edges and a click at each corner control's drawn centre hits it; at the
// smallest size the smallest text is at least the minimum. The CLAP wrapper, compiled in from the small plugin
// below and driven through gsdf::testing::ClapTestHost, gives the same sizes from adjust_size and asks for the
// aspect in its resize hints; VST3's checkSizeConstraint and onSize call gsdf::clapwrap::clampEditorSize, which is
// checked directly. A size saved in the session (state v5) comes back unchanged.
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

// A plugin with nothing but a zoomed editor's limits: what the wrapper checks need.
#define GSDF_NUM_PARAMS 1
// The test design, 700 x 440 logical units: GSDF_UI_WIDTH/HEIGHT are the natural size the wrapper reports.
#define GSDF_UI_WIDTH 700
#define GSDF_UI_HEIGHT 440
#include <gsdf/dsp.h>

struct GsdfDsp {
  void prepare(const gsdf::ProcessSpec&) {}
  void process(gsdf::AudioBlock<float>&, const float*) {}
};

#include <gsdf/plugin.h>

// Test inputs, not a product's: the smallest text on the test design is 11 px, the floor 9 px.
constexpr float kTestSmallestTextPx = 11.0f;
constexpr float kTestMinimumTextPx = 9.0f;

static const gsdf::ParamInfo kParamTable[GSDF_NUM_PARAMS] = {
    {"gain", "Gain", "dB", -24.0f, 12.0f, 0.0f, 0},
};

static const gsdf::PluginDescriptor kDesc = [] {
  gsdf::PluginDescriptor d = {
      "dev.gsdf.test.zoomlimits", "GSDF Zoom Limits Test", "GSDF", "1.0.0", "A zoomed editor's limits.",
      "https://gsdf.dev", false, kParamTable, GSDF_NUM_PARAMS, nullptr, 0, "utility",
  };
  d.editorLimits = gsdf::zoomedEditorLimits(GSDF_UI_WIDTH, GSDF_UI_HEIGHT, kTestSmallestTextPx, kTestMinimumTextPx);
  return d;
}();

#include <gsdf/formats.h>

#include <gsdf/gfx/bitmap.h>
#include <gsdf/gfx/component.h>
#include <gsdf/gfx/font.h>
#include <gsdf/gfx/system_font.h>
#include <gsdf/gfx/zoom.h>
#include <gsdf/testing/clap_test_host.h>

namespace {

namespace gfx = gsdf::gfx;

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
std::string rc(const gfx::Rect& r) {
  char b[96];
  std::snprintf(b, sizeof b, "(%.4f, %.4f, %.4f, %.4f)", r.x, r.y, r.w, r.h);
  return b;
}
bool near(float a, float b, float tol = 1e-4f) { return std::fabs(a - b) <= tol; }
bool near(gfx::Point a, gfx::Point b) { return near(a.x, b.x) && near(a.y, b.y); }
bool near(const gfx::Rect& a, const gfx::Rect& b) {
  return near(a.x, b.x) && near(a.y, b.y) && near(a.w, b.w) && near(a.h, b.h);
}

const gfx::Colour kFrame(255, 0, 0), kFill(0, 0, 255), kGround(255, 255, 255);

// What a test needs to know about where events landed: the press, the file drop and the item drop.
struct Probe : gfx::Component {
  void paint(gfx::Graphics& g) override {
    // A 1-unit frame: red all over, blue inside one unit from every edge.
    const gfx::Rect b = localBounds();
    g.fillAll(kFrame);
    g.setColour(kFill);
    g.fillRect({1.0f, 1.0f, b.w - 2.0f, b.h - 2.0f});
  }
  void mouseDown(const gfx::MouseEvent& e) override {
    ++presses;
    pressedAt = e.position;
  }
  bool isInterestedInFileDrag(const std::vector<std::string>&) override { return true; }
  void filesDropped(const std::vector<std::string>&, gfx::Point p) override {
    ++fileDrops;
    fileAt = p;
  }
  bool isInterestedInDrag(const gfx::DragSource&) override { return true; }
  void itemDropped(const gfx::DragSource&, gfx::Point p) override {
    ++itemDrops;
    itemAt = p;
  }
  int presses = 0, fileDrops = 0, itemDrops = 0;
  gfx::Point pressedAt, fileAt, itemAt;
};

// A plain panel that paints the ground, so the pixels outside a probe are known.
struct Ground : gfx::Component {
  void paint(gfx::Graphics& g) override { g.fillAll(kGround); }
};

// Starts an internal drag on its first drag move: the source of the item-drop check.
struct DragSourceBox : gfx::Component {
  void mouseDrag(const gfx::MouseEvent& e) override {
    if (gfx::MouseRouter* r = gfx::routerFor(this))
      if (!r->isDragging()) r->startDrag("item", this, e.rootPosition);
  }
};

// One level of the chain from the root down: where a component sits in its parent and its zoom.
struct Level {
  gfx::Rect bounds;
  float zoom;
};

// Where a local rectangle of the LAST level is drawn in the root, by hand: each level from the bottom up scales by
// its own zoom and adds its position.
gfx::Rect drawnByHand(const std::vector<Level>& chain, gfx::Rect r) {
  for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
    r = {it->bounds.x + r.x * it->zoom, it->bounds.y + r.y * it->zoom, r.w * it->zoom, r.h * it->zoom};
  }
  return r;
}

bool isColour(gfx::PremulColour p, gfx::Colour c) { return p.r == c.r && p.g == c.g && p.b == c.b && p.a == 255; }

void zoomedTree(const char* name, const std::vector<Level>& chain) {
  std::printf("%s\n", name);
  Ground root;
  root.setBounds({0.0f, 0.0f, 400.0f, 400.0f});
  // Every level a Ground (so the pixels around the probe are the ground), the last one the probe.
  std::vector<std::unique_ptr<gfx::Component>> levels;
  gfx::Component* parent = &root;
  for (size_t i = 0; i < chain.size(); ++i) {
    std::unique_ptr<gfx::Component> c;
    if (i + 1 == chain.size()) c = std::make_unique<Probe>();
    else c = std::make_unique<Ground>();
    c->setBounds(chain[i].bounds);
    c->setZoom(chain[i].zoom);
    parent->addChild(c.get());
    parent = c.get();
    levels.push_back(std::move(c));
  }
  Probe& probe = *static_cast<Probe*>(parent);
  // A drag source in the root's corner, outside every zoomed level.
  DragSourceBox source;
  source.setBounds({0.0f, 0.0f, 6.0f, 6.0f});
  root.addChild(&source);

  const gfx::Rect local = probe.localBounds();
  const gfx::Rect expectLocal(0.0f, 0.0f, chain.back().bounds.w / chain.back().zoom,
                              chain.back().bounds.h / chain.back().zoom);
  check(near(local, expectLocal), "the probe's local size is its bounds over its zoom: " + rc(local));
  const gfx::Rect drawn = drawnByHand(chain, local);
  const gfx::Point centreLocal(local.w * 0.5f, local.h * 0.5f);
  const gfx::Point centreDrawn(drawn.x + drawn.w * 0.5f, drawn.y + drawn.h * 0.5f);

  gfx::MouseRouter router(root);
  router.mouseMove(centreDrawn);
  router.mouseDown(centreDrawn);
  router.mouseUp(centreDrawn);
  check(probe.presses == 1, "a click at the drawn centre " + pt(centreDrawn) + " lands on the probe");
  check(near(probe.pressedAt, centreLocal),
        "at the probe's own centre " + pt(centreLocal) + " (got " + pt(probe.pressedAt) + ")");

  const gfx::Point outside[4] = {{drawn.x - 1.0f, centreDrawn.y},
                                 {drawn.x + drawn.w + 1.0f, centreDrawn.y},
                                 {centreDrawn.x, drawn.y - 1.0f},
                                 {centreDrawn.x, drawn.y + drawn.h + 1.0f}};
  const char* edge[4] = {"left", "right", "top", "bottom"};
  for (int i = 0; i < 4; ++i) {
    const int before = probe.presses;
    router.mouseDown(outside[i]);
    router.mouseUp(outside[i]);
    check(probe.presses == before, std::string("a click 1 px outside the drawn ") + edge[i] + " edge " +
                                       pt(outside[i]) + " misses it");
  }

  // Pixels: the frame is the scaled device pixels. The geometry is chosen so the drawn edges fall on whole
  // pixels and the frame is wider than one, so the first and last pixel inside each edge are wholly frame.
  gfx::Bitmap bmp(400, 400);
  {
    gfx::Graphics g(bmp);
    root.paintTree(g);
  }
  const int x0 = (int) std::lround(drawn.x), x1 = (int) std::lround(drawn.x + drawn.w);
  const int y0 = (int) std::lround(drawn.y), y1 = (int) std::lround(drawn.y + drawn.h);
  const int cy = (int) centreDrawn.y, cx = (int) centreDrawn.x;
  check(near(drawn.x, (float) x0, 1e-3f) && near(drawn.x + drawn.w, (float) x1, 1e-3f), "test geometry on whole pixels");
  check(isColour(bmp.pixelAt(x0, cy), kFrame) && isColour(bmp.pixelAt(x1 - 1, cy), kFrame) &&
            isColour(bmp.pixelAt(cx, y0), kFrame) && isColour(bmp.pixelAt(cx, y1 - 1), kFrame),
        "the frame is on the first and last device pixel inside each drawn edge [" + std::to_string(x0) + ", " +
            std::to_string(x1) + ") x [" + std::to_string(y0) + ", " + std::to_string(y1) + ")");
  check(isColour(bmp.pixelAt(x0 - 1, cy), kGround) && isColour(bmp.pixelAt(x1, cy), kGround) &&
            isColour(bmp.pixelAt(cx, y0 - 1), kGround) && isColour(bmp.pixelAt(cx, y1), kGround),
        "and nothing is drawn one device pixel outside");
  check(isColour(bmp.pixelAt(cx, cy), kFill), "the inside is the fill");

  root.clearDamage();
  probe.repaint();
  check(near(root.damageBounds(), drawn), "repaint() marks the drawn rectangle " + rc(drawn) + " (got " +
                                              rc(root.damageBounds()) + ")");
  root.clearDamage();
  const gfx::Rect part(2.0f, 3.0f, 5.0f, 4.0f);
  probe.repaint(part);
  check(near(root.damageBounds(), drawnByHand(chain, part)),
        "repaint(area) marks the area as drawn " + rc(drawnByHand(chain, part)));

  const gfx::Point dropLocal(local.w * 0.25f, local.h * 0.75f);
  const gfx::Rect dropDrawn = drawnByHand(chain, {dropLocal.x, dropLocal.y, 0.0f, 0.0f});
  const gfx::Point dropAt(dropDrawn.x, dropDrawn.y);
  check(router.filesDropped({"/tmp/a.wav"}, dropAt) && probe.fileDrops == 1, "a file drop at " + pt(dropAt) +
                                                                                 " lands on the probe");
  check(near(probe.fileAt, dropLocal), "at the local point " + pt(dropLocal) + " (got " + pt(probe.fileAt) + ")");

  router.mouseMove({3.0f, 3.0f});
  router.mouseDown({3.0f, 3.0f});
  router.mouseMove({4.0f, 4.0f});
  router.mouseMove(dropAt);
  router.mouseUp(dropAt);
  check(probe.itemDrops == 1, "an internal drag dropped at " + pt(dropAt) + " lands on the probe");
  check(near(probe.itemAt, dropLocal), "at the local point (got " + pt(probe.itemAt) + ")");
  check(near(probe.localToRoot(dropLocal), dropAt) && near(probe.rootToLocal(dropAt), dropLocal),
        "localToRoot and rootToLocal agree with the drawing");
}

// Text drawn black on the ground, at `px` high.
struct Words : gfx::Component {
  gfx::Font font;
  void paint(gfx::Graphics& g) override {
    g.fillAll(kGround);
    g.setColour(gfx::Colour(0, 0, 0));
    font.draw(g, "HIH", 4.0f, font.ascent() + 2.0f);
  }
};

// Rows with any ink, top to bottom: the glyphs' drawn height.
int inkHeight(const gfx::Bitmap& bmp) {
  int top = -1, bottom = -1;
  for (int y = 0; y < bmp.height(); ++y)
    for (int x = 0; x < bmp.width(); ++x)
      if (bmp.pixelAt(x, y).r < 128) {
        if (top < 0) top = y;
        bottom = y;
        break;
      }
  return top < 0 ? 0 : bottom - top + 1;
}

void text() {
  std::printf("text under a zoom is rasterised at its drawn size\n");
  std::shared_ptr<gfx::Typeface> face = gfx::systemTypeface();
  check(face && face->isValid(), "a system typeface");
  if (!face || !face->isValid()) return;

  Ground plainRoot;
  plainRoot.setBounds({0.0f, 0.0f, 200.0f, 60.0f});
  Words plain;
  plain.font = gfx::Font(face, 20.0f);
  plain.setBounds({0.0f, 0.0f, 200.0f, 60.0f});
  plainRoot.addChild(&plain);

  Ground zoomRoot;
  zoomRoot.setBounds({0.0f, 0.0f, 200.0f, 60.0f});
  gfx::Component zoomed;
  zoomed.setBounds({0.0f, 0.0f, 200.0f, 60.0f});
  zoomed.setZoom(2.0f);
  zoomRoot.addChild(&zoomed);
  Words small;
  small.font = gfx::Font(face, 10.0f);
  small.setBounds({0.0f, 0.0f, 100.0f, 30.0f});
  zoomed.addChild(&small);

  gfx::Bitmap a(200, 60), b(200, 60);
  {
    gfx::Graphics g(a);
    plainRoot.paintTree(g);
  }
  {
    gfx::Graphics g(b);
    zoomRoot.paintTree(g);
  }
  const int ha = inkHeight(a), hb = inkHeight(b);
  check(ha > 10, "20 px text has ink (" + std::to_string(ha) + " rows)");
  check(std::abs(ha - hb) <= 1, "10 px text under a zoom of 2 is " + std::to_string(hb) + " rows high, 20 px text " +
                                    std::to_string(ha) + " (+-1)");
}

// ── The whole-editor zoom ──────────────────────────────────────────────────

// A control in a corner of the design: counts its presses.
struct Corner : gfx::Component {
  void mouseDown(const gfx::MouseEvent&) override { ++presses; }
  int presses = 0;
};

void frameAtEverySize(const char* name, uint32_t designW, uint32_t designH, float smallestText, float minimumText) {
  std::printf("%s: a %ux%u design, smallest text %g px, floor %g px\n", name, designW, designH, smallestText,
              minimumText);
  const gsdf::EditorConstraints limits = gsdf::zoomedEditorLimits(designW, designH, smallestText, minimumText);
  check(std::fabs(limits.aspectRatio - (float) designW / (float) designH) < 1e-6f, "the aspect is the design's");
  check(limits.resizableHorizontally && limits.resizableVertically, "resizable both ways");

  uint32_t minW = 0, minH = 0, maxW = 100000, maxH = 100000;
  gsdf::applyEditorConstraints(limits, designW, designH, &minW, &minH);
  gsdf::applyEditorConstraints(limits, designW, designH, &maxW, &maxH);
  std::printf("  sizes %ux%u .. %ux%u\n", minW, minH, maxW, maxH);

  gfx::Component root;
  gfx::ZoomFrame frame((float) designW, (float) designH);
  root.addChild(&frame);
  // A 24-unit control in each corner of the design.
  constexpr float kCorner = 24.0f;
  Corner corners[4];
  const gfx::Point at[4] = {{0.0f, 0.0f},
                            {(float) designW - kCorner, 0.0f},
                            {0.0f, (float) designH - kCorner},
                            {(float) designW - kCorner, (float) designH - kCorner}};
  for (int i = 0; i < 4; ++i) {
    corners[i].setBounds({at[i].x, at[i].y, kCorner, kCorner});
    frame.content().addChild(&corners[i]);
  }
  gfx::MouseRouter router(root);

  // 20 widths from the smallest to the largest, the steps odd so odd sizes are among them; each through
  // applyEditorConstraints as a host's request would be, the height asked for one off the aspect.
  constexpr int kSizes = 20;
  int clipped = 0, missed = 0, wrongShape = 0;
  std::string firstClip;
  for (int i = 0; i < kSizes; ++i) {
    uint32_t w = minW + (uint32_t) (((uint64_t) (maxW - minW) * (uint64_t) i) / (kSizes - 1));
    if (i > 0 && i < kSizes - 1) w |= 1u;  // odd
    uint32_t h = (uint32_t) ((double) w / limits.aspectRatio) + 1u;
    gsdf::applyEditorConstraints(limits, designW, designH, &w, &h);
    root.setBounds({0.0f, 0.0f, (float) w, (float) h});
    frame.setBounds({0.0f, 0.0f, (float) w, (float) h});
    const gfx::Rect c = frame.content().bounds();
    const float z = frame.content().zoom();
    // The content's drawn rectangle by hand: its bounds in the frame (the frame is at the root's origin).
    const float slack = 1e-3f * (float) (w > h ? w : h) / 1000.0f + 1e-4f;  // float rounding at this size
    const bool inside = c.x >= -slack && c.y >= -slack && c.x + c.w <= (float) w + slack &&
                        c.y + c.h <= (float) h + slack;
    if (!inside) {
      ++clipped;
      if (firstClip.empty()) {
        char b[200];
        std::snprintf(b, sizeof b, "%ux%u: content (%.4f, %.4f, %.4f, %.4f), past the %s edge", w, h, c.x, c.y,
                      c.w, c.h, c.y + c.h > (float) h + slack ? "bottom" : (c.x + c.w > (float) w + slack ? "right" : "top/left"));
        firstClip = b;
      }
    }
    // Under one zoomed unit to spare on the loose axis.
    if ((float) w - c.w > z + slack || (float) h - c.h > z + slack) ++wrongShape;
    for (int k = 0; k < 4; ++k) {
      const gfx::Point centre(c.x + z * (at[k].x + kCorner * 0.5f), c.y + z * (at[k].y + kCorner * 0.5f));
      const int before = corners[k].presses;
      router.mouseDown(centre);
      router.mouseUp(centre);
      if (corners[k].presses != before + 1) ++missed;
    }
    if (i == 0) {
      check(z * smallestText >= minimumText - 1e-4f,
            "at the smallest size the smallest text is " + std::to_string(z * smallestText) + " px, at least " +
                std::to_string(minimumText));
    }
  }
  check(clipped == 0, "at all " + std::to_string(kSizes) + " sizes the content is inside the window on every edge" +
                          (firstClip.empty() ? std::string() : " (first clipped: " + firstClip + ")"));
  check(wrongShape == 0, "and fills it to within one zoomed unit");
  check(missed == 0, "a click at each corner control's drawn centre hits it, at every size (" +
                         std::to_string(missed) + " missed)");
}

// A Fill frame: any window shape, the zoom min(w / designW, h / designH), and the content the WHOLE window, its
// logical size the window over the zoom -- the design on the tight axis, more on the loose one -- told to the editor
// through onLayout so it lays out again. A control kept in each corner of the logical size is hit at every shape.
void fillAtEveryShape(const char* name, uint32_t designW, uint32_t designH, float smallestText, float minimumText) {
  std::printf("%s: a %ux%u fill design, smallest text %g px, floor %g px\n", name, designW, designH, smallestText,
              minimumText);
  const gsdf::EditorConstraints limits =
      gsdf::zoomedEditorLimits(designW, designH, smallestText, minimumText, /*keepAspect=*/false);
  check(limits.aspectRatio == 0.0f, "a fill design keeps no aspect");
  check(limits.resizableHorizontally && limits.resizableVertically, "resizable both ways");
  uint32_t minW = 0, minH = 0, maxW = 100000, maxH = 100000;
  gsdf::applyEditorConstraints(limits, designW, designH, &minW, &minH);
  gsdf::applyEditorConstraints(limits, designW, designH, &maxW, &maxH);
  std::printf("  sizes %ux%u .. %ux%u\n", minW, minH, maxW, maxH);
  check(maxW == gsdf::kEditorSizeCeiling && maxH == gsdf::kEditorSizeCeiling, "the largest is the ceiling both ways");

  gfx::Component root;
  gfx::ZoomFrame frame((float) designW, (float) designH, gfx::ZoomFrame::Fill);
  root.addChild(&frame);
  constexpr float kCorner = 24.0f;
  Corner corners[4];
  for (Corner& c : corners) frame.content().addChild(&c);
  float laidW = 0.0f, laidH = 0.0f;
  frame.onLayout = [&](float w, float h) {
    laidW = w;
    laidH = h;
    corners[0].setBounds({0.0f, 0.0f, kCorner, kCorner});
    corners[1].setBounds({w - kCorner, 0.0f, kCorner, kCorner});
    corners[2].setBounds({0.0f, h - kCorner, kCorner, kCorner});
    corners[3].setBounds({w - kCorner, h - kCorner, kCorner, kCorner});
  };
  gfx::MouseRouter router(root);
  // Wide, tall, square, the smallest and the largest, and odd sizes between.
  const uint32_t asks[][2] = {{1, 1},       {minW, minH},  {minW, 4000}, {4000, minH}, {designW, designH},
                              {1201, 641},  {641, 1201},   {999, 999},   {3333, 1111}, {100000, 100000}};
  int notWhole = 0, wrongZoom = 0, smaller = 0, missed = 0, unlaid = 0;
  for (const auto& a : asks) {
    uint32_t w = a[0], h = a[1];
    gsdf::applyEditorConstraints(limits, designW, designH, &w, &h);
    root.setBounds({0.0f, 0.0f, (float) w, (float) h});
    frame.setBounds({0.0f, 0.0f, (float) w, (float) h});
    const gfx::Rect c = frame.content().bounds();
    const float z = frame.content().zoom();
    const float slack = 1e-3f * (float) (w > h ? w : h) / 1000.0f + 1e-4f;
    if (std::fabs(c.x) > slack || std::fabs(c.y) > slack || std::fabs(c.w - (float) w) > slack ||
        std::fabs(c.h - (float) h) > slack)
      ++notWhole;
    const float want = std::fmin((float) w / (float) designW, (float) h / (float) designH);
    if (std::fabs(z - want) > 1e-5f * want) ++wrongZoom;
    const float lw = c.w / z, lh = c.h / z;
    if (lw < (float) designW - 1e-3f || lh < (float) designH - 1e-3f) ++smaller;
    if (std::fabs(laidW - lw) > 1e-3f || std::fabs(laidH - lh) > 1e-3f) ++unlaid;
    const gfx::Point centres[4] = {{kCorner * 0.5f, kCorner * 0.5f},
                                   {lw - kCorner * 0.5f, kCorner * 0.5f},
                                   {kCorner * 0.5f, lh - kCorner * 0.5f},
                                   {lw - kCorner * 0.5f, lh - kCorner * 0.5f}};
    for (int k = 0; k < 4; ++k) {
      const gfx::Point p(c.x + z * centres[k].x, c.y + z * centres[k].y);
      const int before = corners[k].presses;
      router.mouseDown(p);
      router.mouseUp(p);
      if (corners[k].presses != before + 1) ++missed;
    }
    if (a[0] == 1) check(z * smallestText >= minimumText - 1e-4f, "at the smallest size the smallest text is " +
                                                                       std::to_string(z * smallestText) + " px");
  }
  check(notWhole == 0, "the content is the whole window at every shape");
  check(wrongZoom == 0, "the zoom is min(w / designW, h / designH)");
  check(smaller == 0, "its logical size is never under the design on either axis");
  check(unlaid == 0, "onLayout is told the logical size each time");
  check(missed == 0, "a click at each corner control kept at the logical corners hits it (" +
                         std::to_string(missed) + " missed)");
}

void wrappersAgree() {
  std::printf("the wrappers give the same sizes\n");
  const gsdf::EditorConstraints& limits = kDesc.editorLimits;
  gsdf::testing::ClapTestHost host;
  check(host.open(), "the test plugin opens in the CLAP test host");
  const clap_plugin_t* plugin = host.plugin();
  if (!plugin) return;
  const auto* gui = (const clap_plugin_gui_t*) plugin->get_extension(plugin, CLAP_EXT_GUI);
  check(gui != nullptr, "it has the gui extension");
  if (!gui) return;
  clap_gui_resize_hints_t hints{};
  check(gui->get_resize_hints(plugin, &hints) && hints.can_resize_horizontally && hints.can_resize_vertically &&
            hints.preserve_aspect_ratio,
        "resize hints: both ways, aspect kept");
  check(std::fabs((float) hints.aspect_ratio_width / (float) hints.aspect_ratio_height - limits.aspectRatio) < 1e-3f,
        "at the design's aspect, " + std::to_string(hints.aspect_ratio_width) + ":" +
            std::to_string(hints.aspect_ratio_height));
  const uint32_t asks[][2] = {{1, 1}, {300, 200}, {573, 360}, {700, 440}, {701, 441}, {999, 333}, {1234, 999},
                              {4097, 2049}, {8191, 8191}, {20000, 9000}};
  int clapOff = 0, sharedOff = 0;
  for (const auto& a : asks) {
    uint32_t ew = a[0], eh = a[1];
    gsdf::applyEditorConstraints(limits, GSDF_UI_WIDTH, GSDF_UI_HEIGHT, &ew, &eh);
    uint32_t cw = a[0], ch = a[1];
    gui->adjust_size(plugin, &cw, &ch);
    if (cw != ew || ch != eh) {
      ++clapOff;
      std::printf("    adjust_size %ux%u -> %ux%u, applyEditorConstraints %ux%u\n", a[0], a[1], cw, ch, ew, eh);
    }
    uint32_t vw = a[0], vh = a[1];
    gsdf::clapwrap::clampEditorSize(&vw, &vh);  // VST3's viewCheckSizeConstraint and viewOnSize call this
    if (vw != ew || vh != eh) ++sharedOff;
  }
  check(clapOff == 0, "CLAP adjust_size gives applyEditorConstraints' size for every request");
  check(sharedOff == 0, "clampEditorSize, VST3's checkSizeConstraint and onSize, does too");

  // The session: a size that obeys the aspect, saved in state v5 and loaded back, is unchanged.
  uint32_t sw = 1001, sh = 1;
  gsdf::applyEditorConstraints(limits, GSDF_UI_WIDTH, GSDF_UI_HEIGHT, &sw, &sh);
  gsdf::clapwrap::Instance* inst = gsdf::clapwrap::self(plugin);
  inst->guiWidth = sw;
  inst->guiHeight = sh;
  std::vector<uint8_t> state;
  check(host.saveState(state), "the state saves");
  gsdf::testing::ClapTestHost other;
  check(other.open() && other.loadState(state), "and loads into a second instance");
  gsdf::clapwrap::Instance* back = other.plugin() ? gsdf::clapwrap::self(other.plugin()) : nullptr;
  check(back && back->guiWidth == sw && back->guiHeight == sh,
        "the saved editor size " + std::to_string(sw) + "x" + std::to_string(sh) + " comes back " +
            (back ? std::to_string(back->guiWidth) + "x" + std::to_string(back->guiHeight) : std::string("(none)")));
  other.close();
  host.close();
}

}  // namespace

int main() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  // 0.5 inside 2.5: 1.25 px per probe unit. Root position 10 + 2.5 * 8 + 1.25 * 16 = 50, size 40 * 1.25 = 50.
  zoomedTree("a zoom of 0.5 inside one of 2.5",
             {{{10.0f, 10.0f, 300.0f, 300.0f}, 2.5f}, {{8.0f, 8.0f, 100.0f, 100.0f}, 0.5f},
              {{16.0f, 8.0f, 40.0f, 32.0f}, 1.0f}});
  // 1.37 alone: 10 + 1.37 * 100 = 147, size 100 * 1.37 = 137.
  zoomedTree("a zoom of 1.37", {{{10.0f, 10.0f, 380.0f, 380.0f}, 1.37f}, {{100.0f, 100.0f, 100.0f, 100.0f}, 1.0f}});
  // The probe zoomed itself: its own paint and its own clicks go through its zoom.
  zoomedTree("the probe zoomed itself, 1.37", {{{147.0f, 13.0f, 137.0f, 137.0f}, 1.37f}});
  text();
  frameAtEverySize("the test plugin's design", GSDF_UI_WIDTH, GSDF_UI_HEIGHT, kTestSmallestTextPx,
                   kTestMinimumTextPx);
  // An odd design whose floor is above its smallest text: the minimum is bigger than the design.
  frameAtEverySize("an odd design", 613, 397, 10.0f, 12.0f);
  fillAtEveryShape("a fill design", 626, 520, 10.0f, 9.0f);
  fillAtEveryShape("an odd fill design", 613, 397, 10.0f, 12.0f);
  wrappersAgree();
  std::printf("%s\n", g_fail ? "FAILED" : "all passed");
  return g_fail ? 1 : 0;
}
