// GSDF Bench's window, driven by the mouse with no window around it (plan 02-03): the editor is a widget, so a
// MouseRouter delivers presses and drags and a Bitmap takes its picture.
//
//   bench_editor_test <fixtures dir> <screenshot prefix>
//
// With test_chain.gsdf open: dragging the ducker above the gain reorders the model; a double click on "gain" in the
// block list adds gain_2 after the selected block; remove takes it out; a drag on a setting's bar reaches the playing
// chain. With no extras registered the window has no extras area; a registered one is attached with the open file,
// told of a new selection, and detached when the window goes. Writes <prefix>.ppm (test_chain open, the parallel
// selected) and <prefix>_hint.ppm (the same with the pointer on the mix bar and its hint showing), each at device
// scale 2, and <prefix>_refused.ppm (the ducker selected, a refused file named on the refusal line).
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "../../../../tools/bench/plugin.cpp"

#include <gsdf/gfx/bitmap.h>

namespace {

namespace fs = std::filesystem;
namespace gfx = gsdf::gfx;
using bench::ui::Editor;

int g_fail = 0;
void check(bool ok, const std::string& what) {
  std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
  if (!ok) ++g_fail;
}

std::vector<std::string> ids(const std::vector<gsdf::ChainBlock>& chain) {
  std::vector<std::string> v;
  for (const gsdf::ChainBlock& b : chain) v.push_back(b.id);
  return v;
}
std::string joined(const std::vector<std::string>& v) {
  std::string s;
  for (const std::string& x : v) s += (s.empty() ? "" : ", ") + x;
  return s;
}

gfx::Point centreInRoot(const gfx::Component& c) {
  return c.localToRoot(gfx::Point(c.bounds().w * 0.5f, c.bounds().h * 0.5f));
}

void click(gfx::MouseRouter& r, gfx::Point p, int count = 1) {
  r.mouseMove(p);
  r.mouseDown(p, count);
  r.mouseUp(p);
}

// The editor at device scale 2 (the gsdf-style checklist's screenshot scale), as binary PPM.
bool writeShot(gfx::Component& editor, const std::string& path) {
  constexpr float kScale = 2.0f;  // checklist-plugin.md: screenshots at device scale 2
  const int w = (int) std::lround(editor.bounds().w * kScale), h = (int) std::lround(editor.bounds().h * kScale);
  gfx::Bitmap bmp(w, h);
  gfx::Graphics g(bmp);
  g.addTransform(gfx::Transform::scaling(kScale, kScale));
  editor.paintTree(g);
  std::FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return false;
  std::fprintf(f, "P6\n%d %d\n255\n", w, h);
  std::vector<unsigned char> row((size_t) w * 3u);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const gfx::PremulColour p = bmp.pixelAt(x, y);
      row[(size_t) x * 3u] = p.r;
      row[(size_t) x * 3u + 1u] = p.g;
      row[(size_t) x * 3u + 2u] = p.b;
    }
    std::fwrite(row.data(), 1, row.size(), f);
  }
  return std::fclose(f) == 0;
}

struct TestExtras : gsdf::BenchExtras {
  float preferredHeight() const override { return 60.0f; }  // any height: the window must make room for it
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
  if (argc < 3) {
    std::fprintf(stderr, "usage: bench_editor_test <fixtures dir> <screenshot prefix>\n");
    return 2;
  }
  const std::string chainPath = (fs::path(argv[1]) / "test_chain.gsdf").string();
  const std::string shot = argv[2];
  gfx::EditorHost host;  // the Bench has no parameters: nothing to bind

  std::printf("the window, no extras registered\n");
  {
    GsdfDsp dsp;
    check(dsp.openFile(chainPath).empty(), "test_chain.gsdf opens");
    std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
    Editor& ed = *static_cast<Editor*>(made.get());
    gfx::MouseRouter router(ed);
    check(ed.extrasArea() == nullptr && ed.bounds().w == bench::ui::kWidth && ed.bounds().h == bench::ui::kHeight,
          "no extras area, and the window at its own size (" + std::to_string((int) ed.bounds().w) + " x " +
              std::to_string((int) ed.bounds().h) + ")");
    check(ed.fonts().word.isValid(), "a typeface for the words was found (text is drawn)");

    // Drag the ducker above the gain.
    const gfx::Rect duck = ed.nodeInEditor("ducker"), gain = ed.nodeInEditor("gain");
    const gfx::Point from = duck.centre(), to(duck.centre().x, gain.y + 2.0f);
    router.mouseMove(from);
    router.mouseDown(from);
    router.mouseMove(gfx::Point(from.x, from.y - 12.0f));
    router.mouseMove(to);
    router.mouseUp(to);
    check(joined(ids(dsp.model().chain)) == "parallel, ducker, gain",
          "dragging the ducker above the gain reorders the model: " + joined(ids(dsp.model().chain)));
    check(ed.selectedId() == "ducker", "and the dragged block is the one selected");

    // Double click "gain" in the block list: added after the selected block, at its level.
    gfx::ListBox& list = ed.blockListBox();
    int gainRow = -1;
    for (size_t i = 0; i < dsp.blockTypes().size(); ++i)
      if (std::strcmp(dsp.blockTypes()[i]->id, "gain") == 0) gainRow = (int) i;
    const gfx::Point row = list.localToRoot(gfx::Point(40.0f, ((float) gainRow + 0.5f) * list.rowHeight()));
    click(router, row, 1);
    click(router, row, 2);
    check(joined(ids(dsp.model().chain)) == "parallel, ducker, gain_2, gain",
          "a double click on gain adds gain_2 after the selection: " + joined(ids(dsp.model().chain)));
    check(ed.selectedId() == "gain_2" && list.selectedRow() == -1,
          "the new block is selected, and the list keeps no selection of its own");

    // Remove it.
    click(router, centreInRoot(ed.removeButton()));
    check(joined(ids(dsp.model().chain)) == "parallel, ducker, gain", "remove takes gain_2 out: " +
                                                                         joined(ids(dsp.model().chain)));

    // A drag on the gain's bar reaches the playing chain.
    click(router, ed.nodeInEditor("gain").centre());
    check(ed.selectedId() == "gain" && ed.settingRows() == 1, "clicking the gain selects it and shows its one setting");
    if (bench::ui::SettingRow* s = ed.settingRow(0)) {
      const gfx::Rect bar = s->bar.bounds();
      const gfx::Point a = s->localToRoot(gfx::Point(bar.x + bar.w * 0.5f, bar.centre().y));
      const gfx::Point b = s->localToRoot(gfx::Point(bar.x + bar.w * 0.25f, bar.centre().y));
      router.mouseMove(a);
      router.mouseDown(a);
      router.mouseMove(b);
      router.mouseUp(b);
      const float model = bench::findBlock(const_cast<std::vector<gsdf::ChainBlock>&>(dsp.model().chain), "gain")
                              ->settings[0];
      const gsdf::ChainFile playing = dsp.live().latest()->settings();
      const float slot = bench::findBlock(const_cast<std::vector<gsdf::ChainBlock>&>(playing.chain), "gain")
                             ->settings[0];
      const float want = (float) gsdf::toPlainValue(s->info(), 0.25);
      char msg[200];
      std::snprintf(msg, sizeof(msg), "dragging the bar to a quarter sets the gain to %.3f dB, in the model and the "
                                      "playing chain's slot (%.3f, %.3f)", want, model, slot);
      check(std::fabs(model - want) < 0.75f && model == slot && model < -30.0f, msg);
      check(ed.hint().title == "gain" && ed.hint().value == s->valueText(),
            "the hint line names the bar and the value it was dragged to: " + ed.hint().title + " · " +
                ed.hint().value);
    } else {
      check(false, "the gain's setting row exists");
    }
    router.mouseMove(centreInRoot(ed.removeButton()));
    check(ed.hint().title == "remove", "hovering remove puts its hint in the footer");
  }

  std::printf("the screenshot: test_chain open, the parallel selected\n");
  {
    GsdfDsp dsp;
    dsp.openFile(chainPath);
    std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
    Editor& ed = *static_cast<Editor*>(made.get());
    gfx::MouseRouter router(ed);
    ed.select("parallel", "");
    check(writeShot(ed, shot + ".ppm"), "wrote " + shot + ".ppm");
    if (bench::ui::SettingRow* s = ed.settingRow(0)) router.mouseMove(centreInRoot(s->bar));
    check(ed.hint().title == "mix", "the pointer on the mix bar shows its hint: " + ed.hint().title + " · " +
                                       ed.hint().value + "  " + ed.hint().text);
    check(writeShot(ed, shot + "_hint.ppm"), "wrote " + shot + "_hint.ppm");
    // The busiest settings (the ducker's three rows) and a refused file named on the refusal line.
    const std::string why = dsp.openFile((fs::path(argv[1]) / "unknown_block.gsdf").string());
    ed.editorTick(0.0);
    ed.select("ducker", "");
    check(!why.empty() && ed.settingRows() == 3 && writeShot(ed, shot + "_refused.ppm"),
          "wrote " + shot + "_refused.ppm, the ducker's three settings and the refusal: " + why);
  }

  std::printf("a registered extra\n");
  {
    static TestExtras extras;  // registered for the rest of the process, as a private Bench's would be
    check(gsdf::registerBenchExtras(extras), "the test's extras register");
    GsdfDsp dsp;
    dsp.openFile(chainPath);
    {
      std::unique_ptr<gfx::AudioProcessorEditor> made = dsp.createEditor(host);
      Editor& ed = *static_cast<Editor*>(made.get());
      gfx::MouseRouter router(ed);
      check(ed.extrasArea() != nullptr && extras.where == ed.extrasArea() &&
                ed.bounds().h == bench::ui::kHeight + extras.preferredHeight() + bench::ui::kPad,
            "the window makes an area of its preferred height for it");
      check(extras.attached == 1 && extras.path == chainPath &&
                extras.extras == bench::extrasPathOf(chainPath),
            "attach once, with the open file and its companion: " + extras.path);
      click(router, ed.nodeInEditor("gain").centre());
      check(extras.updates > 0 && extras.selected == "gain", "update with the new selection: " + extras.selected);
      check(extras.detached == 0, "not detached while the window is open");
    }
    check(extras.detached == 1, "detached when the window goes");
  }

  std::printf("%s (%d failed)\n", g_fail == 0 ? "BENCH EDITOR PASSED" : "BENCH EDITOR FAILED", g_fail);
  return g_fail == 0 ? 0 : 1;
}
