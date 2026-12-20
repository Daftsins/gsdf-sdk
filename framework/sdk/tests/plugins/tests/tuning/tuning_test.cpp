// Tuning controls, through the real CLAP wrapper: the tuning build of tuning_plugin.cpp is compiled into this test
// (the in-process host, gsdf::testing::ClapTestHost) and the release builds are loaded as the .clap files a DAW loads
// (gsdf::host). Modes, one per ctest test:
//   params   the tuning build lists its own parameter, then one per table row (ids, names, units, ranges, defaults)
//   release  the release build lists exactly its own parameter
//   render   moving a row's control changes what the DSP hears, and sounds exactly like the release built with that
//            value as the constant; untouched, the tuning build sounds exactly like the release
//   kept     a moved control reaches GSDF_TUNING_DIR/kept.txt, whose rows parse back to the table with the new value
//   state    state saved by the tuning build loads in the release and the other way round
// Usage: gsdf_tuning_test <mode> <release.clap> <const.clap> <const trim dB>
#include <gsdf/host.h>
#include <gsdf/testing/clap_test_host.h>

#include <clap/clap.h>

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

// The plugin's rows, as tuning_plugin.cpp declares them (the test checks the plugin against this copy).
struct ExpectedRow {
  const char* name;
  float value, min, max;
  const char* unit;
};
const ExpectedRow kRows[] = {{"trim_db", -6.0f, -24.0f, 6.0f, "dB"}, {"bend", 0.0f, -1.0f, 1.0f, ""}};
constexpr uint32_t kOwn = 1;  // Gain
constexpr uint32_t kTrim = kOwn + 0, kBend = kOwn + 1;

constexpr double kRate = 48000.0;
constexpr uint32_t kBlock = 256, kBlocks = 8, kChannels = 2;

// The test signal, the same for every render: two sines well inside full scale.
std::vector<float> signal(uint32_t ch) {
  std::vector<float> s(kBlock * kBlocks);
  for (size_t n = 0; n < s.size(); ++n)
    s[n] = 0.5f * (float) std::sin(2.0 * 3.141592653589793 * 440.0 * (double) n / kRate + ch) +
           0.25f * (float) std::sin(2.0 * 3.141592653589793 * 1234.0 * (double) n / kRate);
  return s;
}

const clap_plugin_params_t* paramsExt(const clap_plugin_t* p) {
  return p ? static_cast<const clap_plugin_params_t*>(p->get_extension(p, CLAP_EXT_PARAMS)) : nullptr;
}

bool openActive(ClapTestHost& h) {
  return h.open() && h.activate(kRate, 1, kBlock) && h.startProcessing();
}

// Renders the test signal through the in-process tuning build, `events` in the first block.
std::vector<float> renderTuning(ClapTestHost& h, const std::vector<ParamEvent>& events) {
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

std::unique_ptr<gsdf::host::HostedPlugin> loadClap(const std::string& path) {
  const auto found = gsdf::host::describeFile(path);
  if (found.empty()) return nullptr;
  return gsdf::host::loadPlugin(found[0]);
}

// Renders the test signal through a loaded .clap, in the same blocks.
std::vector<float> renderLoaded(gsdf::host::HostedPlugin& p) {
  std::vector<float> in[kChannels] = {signal(0), signal(1)};
  std::vector<float> out(kBlock * kBlocks * kChannels);
  if (!p.prepare(kRate, kBlock, kChannels)) return {};
  for (uint32_t b = 0; b < kBlocks; ++b) {
    float* ch[kChannels] = {in[0].data() + b * kBlock, in[1].data() + b * kBlock};
    gsdf::AudioBlock<float> io(ch, kChannels, kBlock);
    p.process(io, nullptr);
    for (uint32_t c = 0; c < kChannels; ++c)
      std::memcpy(out.data() + (c * kBlocks + b) * kBlock, ch[c], kBlock * sizeof(float));
  }
  return out;
}

int indexNamed(const gsdf::host::HostedPlugin& p, const char* name) {
  for (int i = 0; i < p.numParameters(); ++i)
    if (p.parameter(i).name == name) return i;
  return -1;
}

std::string readFile(const std::filesystem::path& path) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return std::string();
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

// ── params ───────────────────────────────────────────────────────────────────
void testParams() {
  ClapTestHost h;
  check(h.open(), "the tuning build opens");
  const auto* ext = paramsExt(h.plugin());
  check(ext != nullptr, "it has the params extension");
  if (!ext) return;
  // The plugin's own Gain, the two rows, and the host bypass every effect has.
  const uint32_t count = ext->count(h.plugin());
  check(count == kOwn + 2 + 1, "it lists its own parameter, one per row and the bypass (" + std::to_string(count) +
                                   ")");
  clap_param_info_t info{};
  check(ext->get_info(h.plugin(), 0, &info) && info.id == 0 && std::strcmp(info.name, "Gain") == 0,
        "index 0 is still its own Gain, id 0");
  for (uint32_t r = 0; r < 2; ++r) {
    const uint32_t index = kOwn + r;
    const bool got = ext->get_info(h.plugin(), index, &info);
    const std::string want = std::string("tune \xC2\xB7 ") + kRows[r].name;
    check(got && info.id == index, "row " + std::to_string(r) + " has the id after the plugin's own (" +
                                       std::to_string(info.id) + ")");
    check(got && want == info.name, "row " + std::to_string(r) + " is named \"" + want + "\" (\"" + info.name + "\")");
    check(got && info.min_value == kRows[r].min && info.max_value == kRows[r].max &&
              info.default_value == kRows[r].value,
          std::string("row ") + kRows[r].name + ": min, max and default are the row's min, max and value");
    check(got && (info.flags & CLAP_PARAM_IS_AUTOMATABLE) != 0 && std::strcmp(info.module, "tune") == 0,
          std::string("row ") + kRows[r].name + " is automatable, in the group \"tune\"");
    double v = 0.0;
    check(ext->get_value(h.plugin(), index, &v) && v == kRows[r].value,
          std::string("row ") + kRows[r].name + " starts at the table's value");
    char text[128] = {};
    check(ext->value_to_text(h.plugin(), index, kRows[r].value, text, sizeof(text)) &&
              (kRows[r].unit[0] == '\0' || std::strstr(text, kRows[r].unit) != nullptr),
          std::string("row ") + kRows[r].name + " prints with its unit (\"" + text + "\")");
  }
  h.close();
}

// ── release ──────────────────────────────────────────────────────────────────
void testRelease(const std::string& releasePath) {
  auto p = loadClap(releasePath);
  check(p != nullptr, "the release build loads from " + releasePath);
  if (!p) return;
  bool anyTune = false;
  for (int i = 0; i < p->numParameters(); ++i) anyTune = anyTune || p->parameter(i).name.rfind("tune", 0) == 0;
  // Its own Gain and the bypass, nothing else.
  check(p->numParameters() == (int) kOwn + 1 && indexNamed(*p, "Gain") == 0 && !anyTune,
        "the release lists exactly its own parameter and the bypass (" + std::to_string(p->numParameters()) + ")");
}

// ── render ───────────────────────────────────────────────────────────────────
void testRender(const std::string& releasePath, const std::string& constPath, float constTrim) {
  std::vector<float> untouched, moved;
  {
    ClapTestHost h;
    check(openActive(h), "the tuning build opens and activates");
    untouched = renderTuning(h, {});
    h.close();
  }
  {
    ClapTestHost h;
    openActive(h);
    moved = renderTuning(h, {{0, kTrim, (double) constTrim}});
    check(h.paramValue(kTrim) == (double) constTrim, "the trim control holds the value it was moved to");
    h.close();
  }
  check(untouched.size() == moved.size() && untouched != moved, "moving trim_db changes what the DSP hears");

  auto release = loadClap(releasePath);
  auto constant = loadClap(constPath);
  check(release && constant, "the release and the const build load");
  if (!release || !constant) return;
  const std::vector<float> releaseOut = renderLoaded(*release);
  const std::vector<float> constOut = renderLoaded(*constant);
  check(!constOut.empty() && moved == constOut,
        "the tuning build with trim_db at " + std::to_string(constTrim) +
            " sounds exactly like the release built with that constant");
  check(!releaseOut.empty() && untouched == releaseOut,
        "the tuning build left at the table's values sounds exactly like the release");

  // The second row reaches the DSP too.
  ClapTestHost h;
  openActive(h);
  const std::vector<float> bent = renderTuning(h, {{0, kBend, 0.5}});
  h.close();
  check(bent != untouched, "moving bend changes what the DSP hears");
}

// ── kept ─────────────────────────────────────────────────────────────────────
// One kept.txt row: {"name", 1.5f, 0.0f, 2.0f, "unit"},
bool parseRow(const std::string& line, std::string& name, float f[3], std::string& unit) {
  const size_t q1 = line.find('"'), q2 = line.find('"', q1 + 1);
  if (q1 == std::string::npos || q2 == std::string::npos) return false;
  name = line.substr(q1 + 1, q2 - q1 - 1);
  const char* p = line.c_str() + q2 + 1;
  for (int k = 0; k < 3; ++k) {
    p = std::strchr(p, ',');
    if (!p) return false;
    char* end = nullptr;
    f[k] = std::strtof(p + 1, &end);
    if (end == p + 1 || *end != 'f') return false;
    p = end;
  }
  const size_t u1 = line.find('"', (size_t) (p - line.c_str())), u2 = line.find('"', u1 + 1);
  if (u1 == std::string::npos || u2 == std::string::npos) return false;
  unit = line.substr(u1 + 1, u2 - u1 - 1);
  return line.compare(u2 + 1, 2, "},") == 0;
}

void testKept() {
  const std::filesystem::path kept = std::filesystem::path(GSDF_TUNING_DIR) / "kept.txt";
  std::error_code ec;
  std::filesystem::remove(kept, ec);
  const float trim = -9.5f;
  ClapTestHost h;
  check(openActive(h), "the tuning build opens and activates");
  renderTuning(h, {});
  // The writer settles for half a second; allow ten times that on a loaded machine.
  std::this_thread::sleep_for(std::chrono::milliseconds(1000));
  check(!std::filesystem::exists(kept), "no kept.txt while every control is at the table's value");
  renderTuning(h, {{0, kTrim, (double) trim}});
  std::string text;
  bool found = false;
  for (int i = 0; i < 100 && !found; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    text = readFile(kept);
    found = text.find("\"trim_db\", -9.5f,") != std::string::npos;
  }
  check(found, "the moved control reaches " + kept.string() + " while the plugin runs");
  std::istringstream in(text);
  std::string line;
  std::getline(in, line);
  check(line.rfind("// GSDF Tuning Test 1.0.0, tuning controls kept ", 0) == 0 && line.find("kTuning") != std::string::npos,
        "its first line names the plugin, its version, the date and the table (\"" + line + "\")");
  for (int r = 0; r < 2; ++r) {
    std::string name, unit;
    float f[3] = {};
    const bool ok = (bool) std::getline(in, line) && parseRow(line, name, f, unit);
    const float want = r == 0 ? trim : kRows[r].value;
    check(ok && name == kRows[r].name && f[0] == want && f[1] == kRows[r].min && f[2] == kRows[r].max &&
              unit == kRows[r].unit,
          "row " + std::to_string(r) + " parses back as the table's row with the control's value (\"" + line + "\")");
  }
  h.close();
}

// ── state ────────────────────────────────────────────────────────────────────
void testState(const std::string& releasePath) {
  std::vector<uint8_t> fromTuning;
  {
    ClapTestHost h;
    openActive(h);
    renderTuning(h, {{0, 0, -3.0}, {0, kTrim, -12.0}, {0, kBend, 0.5}});
    check(h.saveState(fromTuning) && !fromTuning.empty(), "the tuning build saves its state");
    h.close();
  }
  {
    ClapTestHost h;
    h.open();
    check(h.loadState(fromTuning) && h.paramValue(0) == -3.0 && h.paramValue(kTrim) == -12.0 &&
              h.paramValue(kBend) == 0.5,
          "the tuning build restores its own state, rows included");
    h.close();
  }

  auto release = loadClap(releasePath);
  check(release != nullptr, "the release loads");
  if (!release) return;
  const int gain = indexNamed(*release, "Gain");
  check(release->loadState(fromTuning.data(), fromTuning.size()) && gain >= 0 &&
            release->parameterValue(gain) == -3.0,
        "the release loads the tuning build's state without error: Gain is -3, the rows' values are ignored");
  release->setParameterValue(gain, 4.5);
  renderLoaded(*release);  // the queued change reaches the plugin in a block
  std::vector<uint8_t> fromRelease;
  check(release->saveState(fromRelease) && !fromRelease.empty() && release->parameterValue(gain) == 4.5,
        "the release saves its state with Gain at 4.5");
  release.reset();

  ClapTestHost h;
  // Moved first, so the load has to put them back rather than find them there.
  openActive(h);
  renderTuning(h, {{0, kTrim, 3.0}, {0, kBend, -1.0}});
  check(h.loadState(fromRelease) && h.paramValue(0) == 4.5, "the tuning build loads the release's state: Gain is 4.5");
  check(h.paramValue(kTrim) == kRows[0].value && h.paramValue(kBend) == kRows[1].value,
        "the rows the release never saved go to the table's values");
  h.close();
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 5) {
    std::fprintf(stderr, "usage: %s params|release|render|kept|state <release.clap> <const.clap> <const trim dB>\n",
                 argv[0]);
    return 2;
  }
  const std::string mode = argv[1], releasePath = argv[2], constPath = argv[3];
  const float constTrim = std::strtof(argv[4], nullptr);
  std::printf("tuning controls: %s\n", mode.c_str());
  if (mode == "params") testParams();
  else if (mode == "release") testRelease(releasePath);
  else if (mode == "render") testRender(releasePath, constPath, constTrim);
  else if (mode == "kept") testKept();
  else if (mode == "state") testState(releasePath);
  else {
    std::fprintf(stderr, "unknown mode %s\n", mode.c_str());
    return 2;
  }
  return g_fail ? 1 : 0;
}
