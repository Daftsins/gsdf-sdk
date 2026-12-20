// The tuning panel through the real CLAP wrapper: the tuning build of tuning_plugin.cpp is compiled into this file
// (so the test reaches the wrapper's page plumbing of the very instance the in-process host runs), against the release
// builds loaded or read as the .clap files a DAW loads. Modes, one per ctest test:
//   panel     the page the tuning build injects carries the panel with both rows; the release's binary carries no
//             panel at all (its marker is not in the file), while this tuning build's does
//   move      a panel move -- the page bridge's begin/set/end on tune · trim_db -- reaches the host as a gesture,
//             changes what the DSP renders to exactly what the release built with that constant renders, and is
//             written to kept.txt
//   host      a change the host makes to tune · bend reaches the page as __update, which the panel follows
//   readouts  the DSP's readouts (the gain it applies, its output peak) reach the page on the editor's tick with
//             the values the rendered audio says they must have, and the native editor's text with them
// Usage: gsdf_tuning_panel_test <mode> <release.clap> <const.clap> <const trim dB>
#include "tuning_plugin.cpp"

#include <gsdf/host.h>
#include <gsdf/testing/clap_test_host.h>
#include <gsdf/tuning_panel.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using gsdf::testing::ClapTestHost;
using gsdf::testing::ParamEvent;

namespace {

int g_fail = 0;
void check(bool ok, const std::string& what) {
  std::printf("  %-4s %s\n", ok ? "ok" : "FAIL", what.c_str());
  if (!ok) ++g_fail;
}
bool has(const std::string& text, const std::string& needle) { return text.find(needle) != std::string::npos; }

constexpr uint32_t kOwn = 1;  // Gain
constexpr uint32_t kTrim = kOwn + 0, kBend = kOwn + 1;
constexpr double kRate = 48000.0;
constexpr uint32_t kBlock = 256, kBlocks = 8, kChannels = 2;

// The test signal of tuning_test.cpp: two sines well inside full scale.
std::vector<float> signal(uint32_t ch) {
  std::vector<float> s(kBlock * kBlocks);
  for (size_t n = 0; n < s.size(); ++n)
    s[n] = 0.5f * (float) std::sin(2.0 * 3.141592653589793 * 440.0 * (double) n / kRate + ch) +
           0.25f * (float) std::sin(2.0 * 3.141592653589793 * 1234.0 * (double) n / kRate);
  return s;
}

bool openActive(ClapTestHost& h) { return h.open() && h.activate(kRate, 1, kBlock) && h.startProcessing(); }

gsdf::clapwrap::Instance* instanceOf(ClapTestHost& h) { return gsdf::clapwrap::self(h.plugin()); }

// Renders the test signal in kBlocks blocks, `events` in the first; the output channel-major, as tuning_test.cpp.
std::vector<float> render(ClapTestHost& h, const std::vector<ParamEvent>& events) {
  std::vector<float> in[kChannels] = {signal(0), signal(1)};
  std::vector<float> out(kBlock * kBlocks * kChannels);
  std::vector<float> o[kChannels] = {std::vector<float>(kBlock), std::vector<float>(kBlock)};
  for (uint32_t b = 0; b < kBlocks; ++b) {
    const float* ip[kChannels] = {in[0].data() + b * kBlock, in[1].data() + b * kBlock};
    float* op[kChannels] = {o[0].data(), o[1].data()};
    h.process(const_cast<float* const*>(ip), op, kChannels, kBlock, b == 0 ? events.data() : nullptr,
              b == 0 ? (uint32_t) events.size() : 0u);
    for (uint32_t c = 0; c < kChannels; ++c)
      std::memcpy(out.data() + (c * kBlocks + b) * kBlock, o[c].data(), kBlock * sizeof(float));
  }
  return out;
}

std::vector<float> renderLoaded(const std::string& path) {
  const auto found = gsdf::host::describeFile(path);
  if (found.empty()) return {};
  auto p = gsdf::host::loadPlugin(found[0]);
  if (!p || !p->prepare(kRate, kBlock, kChannels)) return {};
  std::vector<float> in[kChannels] = {signal(0), signal(1)};
  std::vector<float> out(kBlock * kBlocks * kChannels);
  for (uint32_t b = 0; b < kBlocks; ++b) {
    float* ch[kChannels] = {in[0].data() + b * kBlock, in[1].data() + b * kBlock};
    gsdf::AudioBlock<float> io(ch, kChannels, kBlock);
    p->process(io, nullptr);
    for (uint32_t c = 0; c < kChannels; ++c)
      std::memcpy(out.data() + (c * kBlocks + b) * kBlock, ch[c], kBlock * sizeof(float));
  }
  return out;
}

std::string readFile(const std::filesystem::path& path) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return std::string();
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

// Every file of a .clap (a bundle folder on macOS, one file elsewhere), concatenated.
std::string readAll(const std::filesystem::path& path) {
  if (!std::filesystem::is_directory(path)) return readFile(path);
  std::string all;
  for (const auto& e : std::filesystem::recursive_directory_iterator(path))
    if (e.is_regular_file()) all += readFile(e.path());
  return all;
}

void send(gsdf::clapwrap::Instance* inst, const std::string& json) {
  gsdf::clapwrap::guiOnMessage(inst, gsdf::parseBridgeMessage(json));
}

// ── panel ────────────────────────────────────────────────────────────────────
void testPanel(const std::string& releasePath, const char* self) {
  ClapTestHost h;
  check(h.open(), "the tuning build opens");
  const std::string page = gsdf::clapwrap::bridgeScriptFor(*instanceOf(h));
  check(has(page, gsdf::tuningctl::kPanelMarker), "the page script it injects carries the tuning panel");
  check(has(page, "{i:1,n:'trim_db',min:-24,max:6,def:-6,unit:'dB'}") &&
            has(page, "{i:2,n:'bend',min:-1,max:1,def:0,unit:''}"),
        "with both rows, as the parameters after Gain");
  h.close();
  const std::string release = readAll(releasePath);
  check(!release.empty() && !has(release, gsdf::tuningctl::kPanelMarker),
        "the release binary carries no tuning panel (" + std::to_string(release.size()) + " bytes read)");
  check(has(readAll(self), gsdf::tuningctl::kPanelMarker), "and the same scan finds it in this tuning build's binary");
}

// ── move ─────────────────────────────────────────────────────────────────────
void testMove(const std::string& constPath, float constTrim) {
  const std::filesystem::path kept = std::filesystem::path(GSDF_TUNING_DIR) / "kept.txt";
  std::error_code ec;
  std::filesystem::remove(kept, ec);
  ClapTestHost h;
  check(openActive(h), "the tuning build opens and activates");
  auto* inst = instanceOf(h);
  render(h, {});
  char value[32];
  std::snprintf(value, sizeof(value), "%g", (double) constTrim);
  // What the panel posts for one move (tuning_panel.h: grab, drag, release), through the page bridge.
  send(inst, "{\"type\":\"begin\",\"index\":1}");
  send(inst, std::string("{\"type\":\"set\",\"index\":1,\"value\":") + value + "}");
  send(inst, "{\"type\":\"end\",\"index\":1}");
  check(h.paramValue(kTrim) == (double) constTrim, "the panel's move sets tune · trim_db");
  const std::vector<float> moved = render(h, {});
  const std::vector<float> constOut = renderLoaded(constPath);
  check(!constOut.empty() && moved == constOut,
        "after it the DSP renders exactly what the release built with trim_db " + std::string(value) + " renders");
  std::string text;
  const std::string row = std::string("\"trim_db\", ") + gsdf::tuningctl::floatLiteral(constTrim) + ",";
  // The writer settles for half a second; allow ten times that on a loaded machine.
  for (int i = 0; i < 100 && !has(text, row); ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    text = readFile(kept);
  }
  check(has(text, row), "and kept.txt keeps it (" + row + ")");
  h.close();
}

// ── host ─────────────────────────────────────────────────────────────────────
void testHost() {
  ClapTestHost h;
  check(openActive(h), "the tuning build opens and activates");
  auto* inst = instanceOf(h);
  gsdf::clapwrap::pageReady(inst);
  gsdf::clapwrap::uiTickScript(*inst);  // the page has every value now
  render(h, {{0, kBend, 0.25}});         // the host automates tune · bend
  const std::string tick = gsdf::clapwrap::uiTickScript(*inst);
  check(has(tick, "window.gsdf.__update(2,0.25);"),
        "the host's change to tune · bend reaches the page as __update, which the panel follows (gsdf.on)");
  check(!has(tick, "window.gsdf.__update(1,"), "and nothing else moved");
  h.close();
}

// ── readouts ─────────────────────────────────────────────────────────────────
void testReadouts() {
  ClapTestHost h;
  check(openActive(h), "the tuning build opens and activates");
  auto* inst = instanceOf(h);
  check(inst->tuningReadouts.count == 2, "the DSP's two readouts are on the instance's board");
  gsdf::clapwrap::pageReady(inst);
  const std::string before = gsdf::clapwrap::uiTickScript(*inst);
  check(has(before, "__gsdfTuningPanel.defs([{name:'gain_db',min:-48,max:30,unit:'dB'},"
                    "{name:'out_peak_db',min:-60,max:30,unit:'dB'}]);"),
        "the page is told the readouts' names, ranges and units");
  const std::vector<float> out = render(h, {{0, 0, 3.0}});  // Gain +3 dB, trim at the table's -6
  // The last block's peak, both channels (the readout shows the newest block).
  float peak = 0.0f;
  for (uint32_t c = 0; c < kChannels; ++c)
    for (uint32_t i = 0; i < kBlock; ++i) peak = std::max(peak, std::fabs(out[(c * kBlocks + kBlocks - 1) * kBlock + i]));
  const float gainShown = inst->tuningReadouts.values[0].load();
  const float peakShown = inst->tuningReadouts.values[1].load();
  check(gainShown == -3.0f, "gain_db shows Gain + trim_db, -3 dB (" + std::to_string(gainShown) + ")");
  check(std::fabs(peakShown - gsdf::gainToDbFloor(peak)) < 1e-4f,
        "out_peak_db shows the last block's peak (" + std::to_string(peakShown) + " dB, the audio says " +
            std::to_string(gsdf::gainToDbFloor(peak)) + ")");
  const std::string tick = gsdf::clapwrap::uiTickScript(*inst);
  char call[160];
  char a[40], b[40];
  gsdf::jsNumber(a, sizeof(a), (double) gainShown);
  gsdf::jsNumber(b, sizeof(b), (double) peakShown);
  std::snprintf(call, sizeof(call), "window.__gsdfTuningPanel.values([%s,%s]);", a, b);
  check(has(tick, call), std::string("they reach the page on the editor's tick (") + call + ")");
  const std::string text = gsdf::clapwrap::makeEditorHost(inst).tuningReadouts();
  check(has(text, "gain_db  -3.00 dB") && has(text, "\nout_peak_db  "), "and the native editor's text (\"" + text + "\")");
  h.close();
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 5) {
    std::fprintf(stderr, "usage: %s panel|move|host|readouts <release.clap> <const.clap> <const trim dB>\n", argv[0]);
    return 2;
  }
  const std::string mode = argv[1], releasePath = argv[2], constPath = argv[3];
  const float constTrim = std::strtof(argv[4], nullptr);
  std::printf("tuning panel: %s\n", mode.c_str());
  if (mode == "panel") testPanel(releasePath, argv[0]);
  else if (mode == "move") testMove(constPath, constTrim);
  else if (mode == "host") testHost();
  else if (mode == "readouts") testReadouts();
  else {
    std::fprintf(stderr, "unknown mode %s\n", mode.c_str());
    return 2;
  }
  return g_fail ? 1 : 0;
}
