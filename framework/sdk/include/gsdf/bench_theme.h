// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: the one hook that re-dresses the whole Bench (colours, sizes, faces, part painters, settingStyle, stripSwitchesOff).
//
// The Bench draws every colour, size, font and part of its window through one BenchTheme. A private Bench derives from
// it, overrides what it wants (every member is virtual; each default draws what the public Bench has always drawn),
// and registers one instance from a static initialiser in its own source file (registerBenchTheme, the self-
// registration pattern of <gsdf/bench_extras.h>). The SDK never names a private Bench; with none registered,
// benchTheme() is the default, and the Bench is the same pixels it was before the hook existed.
// Header-only, no platform headers.
//
// What a theme supplies: tokens() (colours), metrics() (sizes), fonts() (the four faces), productName(), look() (the
// LookAndFeel the SDK widgets on the Bench take), and the part painters (drawHeader, drawHeaderButton, drawRefusal,
// drawPageChooser, drawSection, drawMapFrame, drawBlock with drawBlockPicture, drawExtrasBox, drawNote, drawWire,
// drawPort, drawHint, drawFrameLine), and two choices: settingStyle() (Stacked, or Filled with drawSetting painting each row)
// and stripSwitchesOff() (a click on a block's title strip switches the block). tokens(), fonts() and the painters are read on every paint, so they take effect
// at once; metrics() is read once per window, when the Bench opens one, and by the map's layout, which reads it as it lays out.
#pragma once

#include <gsdf/gfx/colour.h>
#include <gsdf/gfx/font.h>
#include <gsdf/gfx/font_match.h>
#include <gsdf/gfx/graphics.h>
#include <gsdf/gfx/lookandfeel.h>
#include <gsdf/gfx/plugin_editor.h>
#include <gsdf/gfx/svg.h>
#include <gsdf/gfx/system_font.h>
#include <gsdf/gfx/widgets.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace gsdf {

/** The default theme's sizes, the public Bench's tokens.css (gsdf-style assets/plugin) values, in logical pixels.
 *  The map's own geometry (the layout of boxes, ports and columns) is read from the theme's metrics() in the Bench; these are the default's. */
namespace benchdefaults {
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
// The columns, from gsdf::gfx::GenericEditor's row metrics (plugin_editor.h): kLabelWidth (108) is a box's and a list
// label's width, kPadding (12) the margin.
constexpr float kLabelW = gfx::GenericEditor::kLabelWidth;
constexpr float kPad = gfx::GenericEditor::kPadding;
constexpr float kColStep = kLabelW + 2.0f * kPad;  // 132: the Bench's column, a block's box on the map
constexpr float kBlocksW = kPad + kLabelW + kPad;   // 132: the block list
constexpr float kEndW = kColStep * 0.5f;            // 66: in and out, half a box
constexpr float kColGap = 2.0f * kPad;              // between two columns of the laid-out map
// The window's design size: the block list, the 1px line after it, a map showing in, two boxes and out at 100 %
// (kPad + kEndW + 2 * (kColGap + kColStep) + kColGap + kEndW + kPad = 492), the outer frame's 1px right line; and the
// gsdf-style reference panel's height (plugin.md section 5, "The reference is 420x520").
constexpr float kStartMapW = kPad + kEndW + 2.0f * (kColGap + kColStep) + kColGap + kEndW + kPad;
constexpr float kDesignW = kBlocksW + 1.0f + kStartMapW + 1.0f;  // 626
constexpr float kDesignH = 520.0f;
constexpr float kPopupTag = 7.0f;  // List.css .li-tag: 7px
// The maker's mark (gsdf-style Header.tsx), drawn in currentColor.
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
}  // namespace benchdefaults

/** The Bench's colours. The default maps the tokens the public Bench has not got to what it draws in that place: `face`
 *  and `well` the ground, `off` the rule, the signals the text, the product's variants the product colour (under) and
 *  the ground (ground), the product colour again for a lit cell. A theme sets all of them.
 *  product: the one colour of what is live (hovered, dragged, selected); productUnder: its line under a lit word;
 *  productGround: the ground a lit area sits on; productCell: a lit cell's fill; face: a box's face; well: a bar's
 *  or a field's inside; line: section rules and selections; text: words; dim: secondary words; off: a disabled
 *  control; rule: a disabled one's outline; signalBad / signalGood: a refusal, a success. */
struct BenchTokens {
  gfx::Colour ground, product, productUnder, productGround, productCell, face, well, line, text, dim, off, rule,
      signalBad, signalGood;
};

/** The Bench's sizes in logical pixels (the window is zoomed as one piece). `stripH` is the height of the strip a theme
 *  draws at the top of a block's title row, inside the row (0: none: it is the theme's to use, the layout does not
 *  move); `pictureH` is the height of a picture area added under each block's settings (0: none, and the Bench then
 *  gathers no block peaks). */
struct BenchMetrics {
  float headH = benchdefaults::kHeadH, hintH = benchdefaults::kHintH, secH = benchdefaults::kSecH;
  float rowCtl = benchdefaults::kRowCtl, ctlH = benchdefaults::kCtlH, barH = benchdefaults::kBarH;
  float colStep = benchdefaults::kColStep, gap = benchdefaults::kGap, stackGap = benchdefaults::kStackGap;
  float pad = benchdefaults::kPad, inset = benchdefaults::kInset, mark = benchdefaults::kMark;
  float icon = benchdefaults::kIcon, portW = benchdefaults::kPortW, portH = benchdefaults::kPortH;
  float textMd = benchdefaults::kTextMd, textSm = benchdefaults::kTextSm, textName = benchdefaults::kTextName;
  float designW = benchdefaults::kDesignW, designH = benchdefaults::kDesignH;
  float stripH = 0.0f, pictureH = 0.0f;
  // A block's title row, where the strip is drawn (`stripH` stays the theme's own drawing height inside it): the first
  // setting starts under it and the first port is centred on it. Default: a bar row, so the plain Bench is unchanged.
  float titleH = benchdefaults::kRowCtl;
  // The ground left round the map's body (the section strips, the block list and the map) inside the area under the header
  // or the page chooser: its left, right, top and bottom, as a page pads its own windows. Default 0: edge to edge.
  float bodyPad = 0.0f;
  // How many editor ticks of peaks a picture is given: the editors tick at ~30 Hz (gui.h), so 90 is about three seconds.
  int pictureHistory = 90;
};

/** The four faces: `word` (words), `name` (the product's name), `num` (numbers), `small` (secondary words). */
struct BenchFonts {
  gfx::Font word, name, num, small;
};

/** What a block's picture is drawn from: the block's type and id, its last output peaks (linear, oldest first; a few
 *  seconds of BenchHost::blockPeak), and whether it is silent now. */
struct BenchPicture {
  std::string type, id;
  std::vector<float> peaks;
  bool silent = true;
};

// ── What each part painter is given ──

struct BenchHeaderPart {
  gfx::Rect area;  // the header strip: the panel's width, headH high
  std::string name;
};
struct BenchHeaderButtonPart {
  gfx::Rect area;
  std::string text;
  bool isMenu = false, hovered = false, pressed = false;
  const gfx::Font* font = nullptr;
};
struct BenchRefusalPart {
  gfx::Rect area;
  std::string text;
};
struct BenchChooserCell {
  gfx::Rect area;
  std::string label;
};
struct BenchChooserPart {
  std::vector<BenchChooserCell> cells;  // "map" first, then the extras' pages
  int shown = -1, over = -2;            // the index into cells of the page shown (-1: the map is cell 0)
  const gfx::Font* font = nullptr;
};
struct BenchSectionPart {
  std::string label;
  gfx::Rect area;  // x, y, width the section spans (before its inset), secH high
  // The map section's live reading, as data (the theme words and formats it; the default painter ignores both). Filled
  // for the map section only: -1 / 0 for any other section, with nothing open (blocks) and before the host activated
  // (sampleRate).
  int blocks = -1;          // the open graph's block count (in and out are not blocks)
  double sampleRate = 0.0;  // the rate the host last activated the Bench with, in Hz
};
/** One box on the minimap: a block's, a note's or an extras' box, in the minimap's own coordinates. */
struct BenchMinimapItem {
  gfx::Rect rect;
  bool selected = false;
};
struct BenchMinimapPart {
  gfx::Rect area;                       // the minimap, in its own coordinates (0, 0 at its corner)
  std::vector<BenchMinimapItem> items;  // one per node, note and extras box (none when nothing is open)
  gfx::Rect view;                       // the map's visible part, in the same coordinates (empty: none)
};
struct BenchMapFramePart {
  gfx::Rect panel;           // the whole panel
  gfx::Rect body;            // the body: both columns, from the section labels' top to the map's bottom (bodyPad in)
  float bodyTop = 0.0f;      // where the section labels start
  float bodyBottom = 0.0f;   // the map's bottom: where the hint line's rule goes
  float blocksW = 0.0f;      // the block column's width (its rule is at body.x + blocksW)
  float extrasRuleY = -1.0f; // the rule over the extras area (< 0: none)
  bool chooserRule = false;  // a page chooser row is above the body: its rule
  bool page = false;         // an extras page is shown: only the hint line's rule
  bool empty = false;        // nothing is open: say how to open something
  gfx::Rect emptyArea;       // where that sentence goes
  const gfx::Font* font = nullptr;
};
struct BenchBlockPart {
  enum class Kind { Block, In, Out };
  Kind kind = Kind::Block;
  gfx::Rect area;  // the box, in its own coordinates
  std::string title;
  bool bypassed = false, selected = false, hovered = false;
  gfx::Rect picture;  // the area under the settings the picture takes (h == 0: none)
  BenchPicture pic;
  const gfx::Font* font = nullptr;
  const gfx::Font* small = nullptr;  // the port names' face (the input box)
  float portMain = 0.0f, portSide = 0.0f;  // the input box's two output rows' vertical centres
};
struct BenchExtrasBoxPart {
  gfx::Rect area, body;  // the box; the area under its title row
  std::string title;
  bool selected = false;
  std::function<void()> paintBody;  // the extras' own painting of `body`
  const gfx::Font* font = nullptr;
};
struct BenchNotePart {
  gfx::Rect area, words;
  std::string text;
  bool selected = false, editing = false;
  const gfx::Font* font = nullptr;
};
struct BenchPortPart {
  enum class Role { Tab, Target, Refused };
  Role role = Role::Tab;
  gfx::Point centre;
  bool lit = false;
  float hair = 1.0f;  // one map unit in device pixels
};
struct BenchHintPart {
  gfx::Rect area;
  std::string title, value, text;  // an empty title: the idle sentence
};
/** How a block's setting rows look: `Stacked` (today: the label and the number on one line, the bar under them) or
 *  `Filled` (one bar over the whole row, the label inside it and the number riding the fill's edge; the theme's
 *  drawSetting paints it). */
enum class BenchSettingStyle { Stacked, Filled };
/** One setting row of a `Filled` style, as its painter is given it. The Bench lays the number out (a click on it opens
 *  the text box, so it must know where it is): `number` is where the Bench puts the number's box. */
struct BenchSettingPart {
  gfx::Rect area;           // the whole row, in its own coordinates (the bar's hit area: two row controls high)
  std::string label, text;  // the setting's words and its value as text (with its unit)
  float normalised = 0.0f;  // the value in 0..1 along the bar: the fill's width over the row's
  bool held = false;        // the bar is being dragged
  bool hot = false;         // the pointer is over the bar or the number, or the bar is held
  bool editing = false;     // the number's text box is open (draw no number: the box shows it)
  // The number's place: after the fill's edge plus `gap` when it fits inside the bar, else before the edge less `gap`;
  // its width is the number font's string width of `text`, its height the row's.
  gfx::Rect number;
  const gfx::Font* font = nullptr;     // the words' face
  const gfx::Font* numFont = nullptr;  // the numbers' face
};

class BenchTheme;
/** The LookAndFeel the SDK widgets on the Bench take, built from a theme's tokens and metrics on every draw. */
class BenchLook;

namespace benchdraw {
inline void fill(gfx::Graphics& g, const gfx::Rect& r, gfx::Colour c) {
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
}  // namespace benchdraw

/** The theme. Every member is virtual and its default draws today's Bench; override what you want. */
class BenchTheme {
public:
  virtual ~BenchTheme() = default;

  /** Today's ground, bone ladder and product colour (tokens.css: --color-bg, --ink-text, --ink-dim, --ink-rule,
   *  --ink-line, --color-product). */
  virtual BenchTokens tokens() {
    BenchTokens t;
    t.ground = gfx::Colour::fromRGB(0x000000);   // --color-bg
    t.text = gfx::Colour::fromRGB(0xE8E4DA);     // --ink-text
    t.dim = gfx::Colour::fromRGB(0x8B8983);      // --ink-dim
    t.rule = gfx::Colour::fromRGB(0x5D5B57);     // --ink-rule (disabled only)
    t.line = gfx::Colour::fromRGB(0x383734);     // --ink-line (section rules)
    t.product = gfx::Colour::fromRGB(0x5AB8E8);  // --color-product, GSDF Bench's
    t.productUnder = t.product;
    t.productGround = t.ground;
    t.productCell = t.product;
    t.face = t.ground;
    t.well = t.ground;
    t.off = t.rule;
    t.signalBad = t.text;
    t.signalGood = t.text;
    return t;
  }
  virtual BenchMetrics metrics() { return BenchMetrics(); }
  /** The style's Mluvka and Azeret Mono ship as .woff2, which the SDK's font reader does not read (truetype.h:
   *  TrueType and OpenType), so the default words are the system's interface face and its numbers its mono face. */
  virtual BenchFonts fonts() {
    const BenchMetrics m = metrics();
    BenchFonts f;
    std::shared_ptr<gfx::Typeface> face = gfx::systemTypeface();
    f.word = gfx::Font(face, m.textMd);
    f.small = gfx::Font(face, m.textSm);  // secondary words (port names) at the numbers' size
    const gfx::FontMatch bold = gfx::FontMatcher::shared().match("system-ui, sans-serif", 700);
    f.name = bold.isValid() ? bold.font(m.textName) : gfx::Font(face, m.textName);
    const gfx::FontMatch mono = gfx::FontMatcher::shared().match("SF Mono, Menlo, ui-monospace, monospace", 400);
    f.num = mono.isValid() ? mono.font(m.textSm) : gfx::Font(face, m.textSm);
    return f;
  }
  virtual std::string productName() { return "gsdf bench"; }
  /** Today's look, built from tokens() and metrics() (defined after BenchLook, below). */
  virtual gfx::LookAndFeel& look();

  // ── The parts, each drawn as the public Bench draws it ──

  /** The mark, the name, and a text line under the header. */
  virtual void drawHeader(gfx::Graphics& g, const BenchHeaderPart& p) {
    const BenchTokens t = tokens();
    const BenchMetrics m = metrics();
    if (!markReady_) {
      mark_ = gfx::Drawable::parse(benchdefaults::kMarkSvg);
      markReady_ = true;
    }
    const float markY = std::floor((m.headH - m.mark) * 0.5f);
    mark_.draw(g, gfx::Rect(m.inset, markY, m.mark, m.mark), t.text);
    g.setColour(t.text);
    fonts_().name.drawIn(g, p.name, gfx::Rect(m.inset + m.mark + m.gap, 0.0f, benchdefaults::kLabelW * 2.0f, m.headH),
                         gfx::Justify::Left);
    benchdraw::fill(g, gfx::Rect(0.0f, m.headH - 1.0f, p.area.w, 1.0f), t.text);
  }
  /** The file box (a name with a caret in a 1px box) or the menu icon; hover turns it the product colour. */
  virtual void drawHeaderButton(gfx::Graphics& g, const BenchHeaderButtonPart& p) {
    const BenchTokens t = tokens();
    const BenchMetrics m = metrics();
    const gfx::Rect& r = p.area;
    const gfx::Colour ink = p.hovered || p.pressed ? t.product : t.text;
    if (p.isMenu) {
      benchdraw::icon(g, benchdefaults::kMenuIcon, std::floor(r.centre().x - m.icon * 0.5f),
                      std::floor(r.centre().y - m.icon * 0.5f), ink);
      return;
    }
    benchdraw::outline(g, r, ink);
    g.setColour(ink);
    p.font->drawIn(g, p.text, gfx::Rect(r.x + m.gap, r.y, r.w - 3.0f * m.gap - m.icon, r.h), gfx::Justify::Left);
    benchdraw::icon(g, benchdefaults::kCaretDown, r.right() - m.gap - m.icon, std::floor(r.centre().y - m.icon * 0.5f),
                    ink);
  }
  /** The refusal line: the last refusal, else what the last save said. */
  virtual void drawRefusal(gfx::Graphics& g, const BenchRefusalPart& p) {
    g.setColour(tokens().text);
    fonts_().word.drawIn(g, p.text, p.area, gfx::Justify::Left);
  }
  /** The page chooser row: the product colour for the page shown and the one under the pointer. */
  virtual void drawPageChooser(gfx::Graphics& g, const BenchChooserPart& p) {
    const BenchTokens t = tokens();
    for (size_t i = 0; i < p.cells.size(); ++i) {
      const int index = (int) i - 1;
      g.setColour(index == p.shown || index == p.over ? t.product : t.text);
      p.font->drawIn(g, p.cells[i].label, p.cells[i].area, gfx::Justify::Centred);
    }
  }
  /** A section's label and its rule to the right. */
  virtual void drawSection(gfx::Graphics& g, const BenchSectionPart& p) {
    const BenchTokens t = tokens();
    const BenchMetrics m = metrics();
    g.setColour(t.text);
    const gfx::Rect r(p.area.x + m.inset, p.area.y, p.area.w - 2.0f * m.inset, m.secH);
    fonts_().word.drawIn(g, p.label, r, gfx::Justify::Left);
    const float after = r.x + fonts_().word.stringWidth(p.label) + m.gap;
    benchdraw::fill(g, gfx::Rect(after, std::floor(r.centre().y), std::max(0.0f, r.right() - after), 1.0f), t.line);
  }
  /** The minimap: its ground and outline, each box as a filled rectangle (the product colour when selected), and the
   *  view's outline over them. */
  virtual void drawMinimap(gfx::Graphics& g, const BenchMinimapPart& p) {
    const BenchTokens t = tokens();
    benchdraw::fill(g, p.area, t.ground);
    benchdraw::outline(g, p.area, t.text);
    for (const BenchMinimapItem& it : p.items) benchdraw::fill(g, it.rect, it.selected ? t.product : t.dim);
    if (!p.view.isEmpty()) benchdraw::outline(g, p.view, t.text);
  }
  /** The lines that frame the columns, the empty map's sentence, and the hint line's rule. */
  virtual void drawMapFrame(gfx::Graphics& g, const BenchMapFramePart& p) {
    const BenchTokens t = tokens();
    if (p.chooserRule) benchdraw::fill(g, gfx::Rect(0.0f, p.bodyTop - metrics().bodyPad - 1.0f, p.panel.w, 1.0f), t.line);
    if (!p.page) {
      if (p.empty) {
        g.setColour(t.dim);
        p.font->drawIn(g, "open a .gsdf from the file box, or drag a block in", p.emptyArea, gfx::Justify::Left);
      }
      // The columns, split by a bone line (base.css .cols); a bone line over the extras area.
      benchdraw::fill(g, gfx::Rect(p.body.x + p.blocksW, p.bodyTop, 1.0f, p.bodyBottom - p.bodyTop), t.text);
      if (p.extrasRuleY >= 0.0f) benchdraw::fill(g, gfx::Rect(p.body.x, p.extrasRuleY, p.blocksW, 1.0f), t.text);
    }
    benchdraw::fill(g, gfx::Rect(0.0f, p.bodyBottom, p.panel.w, 1.0f), t.text);
  }
  /** A block's box (or in, out): a small window with its title row, its settings (the widgets, drawn by the Bench),
   *  and, when metrics().pictureH > 0, its picture area. */
  virtual void drawBlock(gfx::Graphics& g, const BenchBlockPart& p) {
    const BenchTokens t = tokens();
    const BenchMetrics m = metrics();
    const gfx::Rect& r = p.area;
    const gfx::Colour ink = p.selected ? t.product : t.text;
    benchdraw::fill(g, r, t.ground);
    benchdraw::outline(g, r, ink);
    g.setColour(p.selected ? t.product : p.bypassed ? t.dim : t.text);
    const float wordW = p.kind == BenchBlockPart::Kind::Block ? r.w - 2.0f * m.gap - m.rowCtl : r.w - 2.0f * m.gap;
    p.font->drawIn(g, p.title, gfx::Rect(m.gap, 0.0f, wordW, m.titleH), gfx::Justify::Left);
    if (p.kind == BenchBlockPart::Kind::In && p.small) {
      // The two outputs' names beside their ports, dim (secondary words).
      g.setColour(t.dim);
      p.small->drawIn(g, "main", gfx::Rect(m.gap, p.portMain - m.rowCtl * 0.5f, r.w - 2.0f * m.gap, m.rowCtl),
                      gfx::Justify::Right);
      p.small->drawIn(g, "sidechain", gfx::Rect(m.gap, p.portSide - m.rowCtl * 0.5f, r.w - 2.0f * m.gap, m.rowCtl),
                      gfx::Justify::Right);
    }
    if (p.picture.h > 0.0f) drawBlockPicture(g, p.picture, p.pic);
  }
  /** What a block's picture shows: nothing by default. */
  virtual void drawBlockPicture(gfx::Graphics& g, const gfx::Rect& area, const BenchPicture& pic) {
    (void) g;
    (void) area;
    (void) pic;
  }
  /** One of the extras' own boxes: the same box, then the extras' body, then the outline and title over it. */
  virtual void drawExtrasBox(gfx::Graphics& g, const BenchExtrasBoxPart& p) {
    const BenchTokens t = tokens();
    const BenchMetrics m = metrics();
    const gfx::Colour ink = p.selected ? t.product : t.text;
    benchdraw::fill(g, p.area, t.ground);
    if (p.paintBody) p.paintBody();
    benchdraw::outline(g, p.area, ink);
    g.setColour(ink);
    p.font->drawIn(g, p.title, gfx::Rect(m.gap, 0.0f, p.area.w - 2.0f * m.gap, m.rowCtl), gfx::Justify::Left);
  }
  /** A sticky note: a 1px dim outline (the product colour selected), a grip square, the owner's words. */
  virtual void drawNote(gfx::Graphics& g, const BenchNotePart& p) {
    const BenchTokens t = tokens();
    const BenchMetrics m = metrics();
    const gfx::Colour ink = p.selected ? t.product : t.dim;
    benchdraw::fill(g, p.area, t.ground);
    benchdraw::outline(g, p.area, ink);
    benchdraw::fill(g, gfx::Rect(p.area.w - m.portW, p.area.h - m.portW, m.portW, m.portW), ink);
    if (p.editing) return;
    g.setColour(t.text);
    p.font->drawWrapped(g, p.text, p.words, gfx::Justify::Left);
  }
  /** A wire from `a` to `b`: control points half the horizontal distance out of each end (the 02 ChainView's rule). */
  virtual void drawWire(gfx::Graphics& g, gfx::Point a, gfx::Point b, bool lit, float width) {
    const BenchTokens t = tokens();
    const float h = std::fabs(b.x - a.x) * 0.5f;
    gfx::Path p;
    p.moveTo(a.x, a.y);
    p.cubicTo(a.x + h, a.y, b.x - h, b.y, b.x, b.y);
    g.setColour(lit ? t.product : t.text);
    g.strokePath(p, gfx::StrokeStyle{width});
  }
  /** A port: its tab (Patch.css: the outlet, --port 6x4), or the target a dragged wire would end on (taking it, or
   *  crossed out when it cannot). */
  virtual void drawPort(gfx::Graphics& g, const BenchPortPart& p) {
    const BenchTokens t = tokens();
    const BenchMetrics m = metrics();
    auto tab = [&](gfx::Colour ink) {
      benchdraw::fill(g, gfx::Rect(p.centre.x - m.portW * 0.5f, p.centre.y - m.portH * 0.5f, m.portW, m.portH), ink);
    };
    if (p.role == BenchPortPart::Role::Tab) {
      tab(p.lit ? t.product : t.text);
      return;
    }
    const gfx::Rect sq(p.centre.x - m.barH * 0.5f, p.centre.y - m.barH * 0.5f, m.barH, m.barH);
    if (p.role == BenchPortPart::Role::Target) {
      tab(t.product);
      benchdraw::outline(g, sq, t.product);
    } else {
      benchdraw::outline(g, sq, t.text);
      g.setColour(t.text);
      g.drawLine(sq.x, sq.y, sq.right(), sq.bottom(), p.hair);
      g.drawLine(sq.x, sq.bottom(), sq.right(), sq.y, p.hair);
    }
  }
  /** The hint line: `name · value  sentence`, or the idle sentence. */
  virtual void drawHint(gfx::Graphics& g, const BenchHintPart& p) {
    const BenchTokens t = tokens();
    const BenchMetrics m = metrics();
    const BenchFonts& f = fonts_();
    const gfx::Rect& foot = p.area;
    if (p.title.empty()) {
      g.setColour(t.dim);
      f.word.drawIn(g, "hover anything to see what it does", foot, gfx::Justify::Left);
      return;
    }
    float x = foot.x;
    g.setColour(t.text);
    f.word.drawIn(g, p.title, gfx::Rect(x, foot.y, foot.w, foot.h), gfx::Justify::Left);
    x += f.word.stringWidth(p.title);
    if (!p.value.empty()) {
      const std::string sep = " \xC2\xB7 ";  // the style's "name · value"
      f.word.drawIn(g, sep, gfx::Rect(x, foot.y, foot.right() - x, foot.h), gfx::Justify::Left);
      x += f.word.stringWidth(sep);
      f.num.drawIn(g, p.value, gfx::Rect(x, foot.y, foot.right() - x, foot.h), gfx::Justify::Left);
      x += f.num.stringWidth(p.value);
    }
    x += 2.0f * m.gap;
    g.setColour(t.dim);
    f.word.drawIn(g, p.text, gfx::Rect(x, foot.y, std::max(0.0f, foot.right() - x), foot.h), gfx::Justify::Left);
  }
  /** How the setting rows look: Stacked (today's) unless a theme says Filled. Read as a block's rows are laid out. */
  virtual BenchSettingStyle settingStyle() { return BenchSettingStyle::Stacked; }
  /** One setting row of the Filled style (never called for Stacked): the bar over the whole row (the fill up to
   *  `normalised`, the product colour while held or hot), the label inside it at the left, and the number at
   *  `p.number` (not while `p.editing`). */
  virtual void drawSetting(gfx::Graphics& g, const BenchSettingPart& p) {
    const BenchTokens t = tokens();
    const BenchMetrics m = metrics();
    const gfx::Colour ink = p.hot ? t.product : t.text;
    const float fillW = std::round(p.area.w * std::max(0.0f, std::min(1.0f, p.normalised)));
    benchdraw::fill(g, gfx::Rect(p.area.x, p.area.y, fillW, p.area.h), t.line);
    benchdraw::outline(g, p.area, ink);
    g.setColour(ink);
    p.font->drawIn(g, p.label, gfx::Rect(p.area.x + m.gap, p.area.y, std::max(0.0f, p.area.w - 2.0f * m.gap), p.area.h),
                   gfx::Justify::Left);
    if (!p.editing) p.numFont->drawIn(g, p.text, p.number, gfx::Justify::Left);
  }
  /** Whether a click on a block's title strip switches the block off and on (a drag on it still moves the block, and
   *  Shift-click only adds to the selection). False: the block keeps its own switch at the right of its title row. With
   *  true the switch is not shown: the strip is the switch. in and out have none. Read as the boxes are built from the
   *  model and on every click. */
  virtual bool stripSwitchesOff() { return false; }
  /** The outer 1px frame on the window's own edges, `unit` thick (the window's zoom, never under a pixel). */
  virtual void drawFrameLine(gfx::Graphics& g, const gfx::Rect& r, float unit) {
    const float th = std::max(1.0f, unit);
    g.setColour(tokens().text);
    g.fillRect(gfx::Rect(r.x, r.y, r.w, th));
    g.fillRect(gfx::Rect(r.x, r.bottom() - th, r.w, th));
    g.fillRect(gfx::Rect(r.x, r.y, th, r.h));
    g.fillRect(gfx::Rect(r.right() - th, r.y, th, r.h));
  }

protected:
  BenchFonts& fonts_() {
    if (!fontsReady_) {
      cached_ = fonts();
      fontsReady_ = true;
    }
    return cached_;
  }

private:
  gfx::Drawable mark_;
  bool markReady_ = false, fontsReady_ = false;
  BenchFonts cached_;
};

/** The GSDF style for the SDK widgets this window uses: square 1px boxes on the ground, the product colour on what
 *  is hovered, dragged or selected, no gradients, radii or rings. */
class BenchLook : public gfx::LookAndFeel {
public:
  explicit BenchLook(BenchTheme& theme) : theme_(theme) {}

  gfx::Colour background() const override { return tok().ground; }
  gfx::Colour panel() const override { return tok().ground; }
  gfx::Colour outline() const override { return tok().text; }
  gfx::Colour text() const override { return tok().text; }
  gfx::Colour dimText() const override { return tok().dim; }
  gfx::Colour accent() const override { return tok().product; }

  // Hover and selection are a colour change of the control's own lines (the style's rule 3): no ring.
  void drawFocusRing(gfx::Graphics&, const gfx::Rect&) const override {}

  void drawLinearBar(gfx::Graphics& g, const gfx::Rect& area, float normalised, bool vertical,
                     const gfx::WidgetState& st) override {
    (void) vertical;
    const BenchTokens t = tok();
    const float barH = theme_.metrics().barH;
    const gfx::Colour ink = !st.enabled ? t.rule : (st.hovered || st.pressed) ? t.product : t.text;
    const gfx::Rect box(area.x, std::floor(area.centre().y - barH * 0.5f), area.w, barH);
    benchdraw::fill(g, box, t.well);
    const float v = std::max(0.0f, std::min(1.0f, normalised));
    if (v > 0.0f) benchdraw::fill(g, gfx::Rect(box.x, box.y, std::max(1.0f, box.w * v), box.h), ink);
    benchdraw::outline(g, box, ink);
  }

  void drawButton(gfx::Graphics& g, const gfx::Rect& area, const std::string& label, const gfx::Font& font,
                  const gfx::WidgetState& st) override {
    const BenchTokens t = tok();
    const bool held = st.enabled && st.pressed;
    const gfx::Colour ink = !st.enabled ? t.rule : held ? t.text : st.hovered ? t.product : t.text;
    benchdraw::fill(g, area, held ? t.text : t.face);
    benchdraw::outline(g, area, ink);
    g.setColour(held ? t.face : ink);
    font.drawIn(g, label, area, gfx::Justify::Centred);
  }

  void drawLabel(gfx::Graphics& g, const gfx::Rect& area, const std::string& label, const gfx::Font& font,
                 gfx::Justify justify, const gfx::WidgetState& st) override {
    if (label.empty()) return;
    const BenchTokens t = tok();
    g.setColour(!st.enabled ? t.rule : st.hovered ? t.product : t.text);
    font.drawIn(g, label, area, justify);
  }

  // gsdf-style List: words with a 7px square tag; the selected row's words and tag turn the product colour.
  void drawListRow(gfx::Graphics& g, const gfx::Rect& row, const std::string& label, const gfx::Font& font,
                   bool selected) override {
    const BenchTokens t = tok();
    const BenchMetrics m = theme_.metrics();
    const gfx::Colour ink = selected ? t.product : t.text;
    const float tag = benchdefaults::kPopupTag;
    const gfx::Rect tg(row.x + m.pad, std::floor(row.centre().y - tag * 0.5f), tag, tag);
    if (selected) benchdraw::fill(g, tg, selected ? t.productCell : ink);
    else benchdraw::outline(g, tg, ink);
    g.setColour(ink);
    font.drawIn(g, label, gfx::Rect(tg.right() + m.gap, row.y, row.w - tg.right() - m.gap, row.h), gfx::Justify::Left);
  }

  void drawScrollBar(gfx::Graphics& g, const gfx::Rect& track, const gfx::Rect& thumb, bool vertical,
                     bool active) override {
    (void) track;
    const BenchTokens t = tok();
    const gfx::Rect th = vertical ? gfx::Rect(thumb.right() - 2.0f, thumb.y, 1.0f, thumb.h)
                                  : gfx::Rect(thumb.x, thumb.bottom() - 2.0f, thumb.w, 1.0f);
    benchdraw::fill(g, th, active ? t.product : t.text);
  }

  void drawPopupBackground(gfx::Graphics& g, const gfx::Rect& area) override {
    const BenchTokens t = tok();
    benchdraw::fill(g, area, t.face);
    benchdraw::outline(g, area, t.text);
  }
  void drawPopupItem(gfx::Graphics& g, const gfx::Rect& row, const gfx::PopupItem& item, const gfx::Font& font,
                     bool highlighted) override {
    const BenchTokens t = tok();
    const gfx::Colour ink = item.isHeader || !item.enabled ? t.dim : highlighted ? t.product : t.text;
    g.setColour(ink);
    font.drawIn(g, item.text, row.reduced(kPopupPadX, 0.0f), gfx::Justify::Left);
  }
  void drawPopupSeparator(gfx::Graphics& g, const gfx::Rect& row) override {
    benchdraw::fill(g, gfx::Rect(kPopupPadX, std::floor(row.centre().y), row.w - 2.0f * kPopupPadX, 1.0f), tok().line);
  }

  void drawTextEditorBackground(gfx::Graphics& g, const gfx::Rect& area, bool focused, bool enabled) override {
    const BenchTokens t = tok();
    benchdraw::fill(g, area, t.well);
    benchdraw::outline(g, area, !enabled ? t.rule : focused ? t.product : t.text);
  }
  void drawTextEditorSelection(gfx::Graphics& g, const gfx::Rect& area) override { benchdraw::fill(g, area, tok().line); }
  void drawTextEditorCaret(gfx::Graphics& g, const gfx::Rect& area) override { benchdraw::fill(g, area, tok().text); }

  void drawTooltip(gfx::Graphics& g, const gfx::Rect& area, const std::string& message,
                   const gfx::Font& font) override {
    const BenchTokens t = tok();
    benchdraw::fill(g, area, t.face);
    benchdraw::outline(g, area, t.text);
    g.setColour(t.text);
    font.drawIn(g, message, area, gfx::Justify::Centred);
  }

private:
  BenchTokens tok() const { return theme_.tokens(); }
  BenchTheme& theme_;
};

inline gfx::LookAndFeel& BenchTheme::look() {
  static BenchLook look(*this);
  return look;
}

namespace detail {
inline std::atomic<BenchTheme*>& registeredBenchTheme() {
  static std::atomic<BenchTheme*> theme{nullptr};
  return theme;
}
}  // namespace detail

/** Registers the theme benchTheme() returns. The first registration wins (one atomic compare-exchange); false once a
 *  theme is registered. Call it from a static initialiser; the theme must stay alive for the rest of the process. */
inline bool registerBenchTheme(BenchTheme& theme) {
  BenchTheme* expected = nullptr;
  return detail::registeredBenchTheme().compare_exchange_strong(expected, &theme, std::memory_order_acq_rel);
}

/** The registered theme, else a function-local default. */
inline BenchTheme& benchTheme() {
  if (BenchTheme* t = detail::registeredBenchTheme().load(std::memory_order_acquire)) return *t;
  static BenchTheme defaultTheme;
  return defaultTheme;
}

}  // namespace gsdf
