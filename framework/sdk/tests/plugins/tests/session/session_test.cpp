// Sessions that always reopen (REQ-08, rule P5): round trip, fixtures from every released version, and
// the parameter lock. Real plugin source through the shared in-process CLAP host.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

// The plugin's source is included into this translation unit (not linked beside it) so the SDK's own
// gsdf::clapwrap::kStateVersion is the constant the saved blob is judged against, not a copy.
#include "../../test/plugin.cpp"


#include <gsdf/testing/clap_test_host.h>

using gsdf::testing::ClapTestHost;
using gsdf::testing::ParamEvent;
namespace fs = std::filesystem;

namespace {

int g_fail = 0;
void check(bool ok, const std::string& what) {
  std::printf("  %-4s %s\n", ok ? "ok" : "FAIL", what.c_str());
  if (!ok) ++g_fail;
}

std::string readText(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

std::vector<uint8_t> readBytes(const fs::path& p) {
  const std::string s = readText(p);
  return std::vector<uint8_t>(s.begin(), s.end());
}

// Pairs `"key": number` found in a flat JSON object, e.g. {"gain": -7.5}.
std::vector<std::pair<std::string, double>> readPairs(const std::string& t) {
  std::vector<std::pair<std::string, double>> v;
  for (size_t i = 0; (i = t.find('"', i)) != std::string::npos;) {
    const size_t e = t.find('"', i + 1);
    if (e == std::string::npos) break;
    const size_t c = t.find_first_not_of(" \t\r\n", e + 1);
    if (c != std::string::npos && t[c] == ':') {
      char* end = nullptr;
      const double d = std::strtod(t.c_str() + c + 1, &end);
      if (end != t.c_str() + c + 1) v.emplace_back(t.substr(i + 1, e - i - 1), d);
    }
    i = e + 1;
  }
  return v;
}

// Lock rows from `[{"id":"gain","min":-60,"max":12[,"skew":..,"steps":..,"default":..,"automatable":0|1]}, ...]`;
// a missing field means the gsdf::ParamInfo default. Strings own the ids.
struct Lock {
  std::vector<std::string> ids;
  std::vector<gsdf::ParamInfo> rows;
};
Lock readLock(const std::string& t) {
  Lock l;
  const gsdf::JsonValue root = gsdf::JsonValue::parse(t);
  for (size_t i = 0; i < root.size(); ++i) {
    const gsdf::JsonValue& o = root.at(i);
    l.ids.push_back(o["id"].asString());
    gsdf::ParamInfo row;
    row.minValue = (float)o["min"].asNumber();
    row.maxValue = (float)o["max"].asNumber();
    if (o.has("skew")) row.skew = (float)o["skew"].asNumber();
    if (o.has("steps")) row.stepCount = (int)o["steps"].asNumber();
    if (o.has("default")) row.defaultValue = (float)o["default"].asNumber();
    if (o.has("automatable")) row.automatable = o["automatable"].isBool() ? o["automatable"].asBool() : o["automatable"].asNumber() != 0.0;
    l.rows.push_back(row);
  }
  for (size_t j = 0; j < l.rows.size(); ++j) {
    l.rows[j].id = l.ids[j].c_str();
    l.rows[j].label = l.rows[j].id;
  }
  return l;
}

// The SDK's lock check, worded as "<what moved>: <id>".
std::string lockProblem(const gsdf::ParamInfo* locked, size_t n, const gsdf::ParamInfo* params, size_t m) {
  int bad = -1;
  const char* why = gsdf::paramLockProblem(locked, (int)n, params, (int)m, &bad);
  return why ? std::string(why) + ": " + locked[bad].id : std::string();
}

bool openHost(ClapTestHost& h) { return h.open() && h.activate(48000.0, 1, 64) && h.startProcessing(); }

// Sets parameter 0 through a process call, as a host's automation would.
bool setGain(ClapTestHost& h, double db) {
  float l[64] = {}, r[64] = {}, ol[64], orr[64];
  float* in[2] = {l, r};
  float* out[2] = {ol, orr};
  const ParamEvent ev{0, 0, db};
  return h.process(in, out, 2, 64, &ev, 1);
}

bool contains(const std::vector<uint8_t>& b, const char* s) {
  return std::search(b.begin(), b.end(), s, s + std::strlen(s)) != b.end();
}

int roundtrip() {
  // both ends of the range, the default, and two in between; each exactly representable in float32
  const double values[] = {-60.0, -7.5, 0.0, 3.25, 12.0};
  for (double v : values) {
    ClapTestHost a;
    std::vector<uint8_t> blob;
    const bool saved = openHost(a) && setGain(a, v) && a.saveState(blob);
    a.close();
    check(saved, "gain " + std::to_string(v) + ": set and saved");
    if (!saved) continue;
    ClapTestHost b;
    const bool loaded = openHost(b) && b.loadState(blob);
    const double got = loaded ? b.paramValue(0) : 1e9;
    b.close();
    check(loaded && got == v, "gain " + std::to_string(v) + " reads back exactly (got " + std::to_string(got) + ")");
    uint32_t ver = 0;
    if (blob.size() >= 8) std::memcpy(&ver, blob.data() + 4, 4);
    check(blob.size() >= 4 && std::memcmp(blob.data(), "SNRS", 4) == 0, "blob starts with SNRS");
    check(ver == gsdf::clapwrap::kStateVersion,
          "SDK format version " + std::to_string(ver) + " equals kStateVersion " + std::to_string(gsdf::clapwrap::kStateVersion));
    check(contains(blob, "gsdfcore.format"), "blob carries the format key (frozen saved identity)");
    // Format 2: every stage is saved with the version of what built it (dry, drive, wet, out, duck).
    for (const char* id : {"gsdfcore.node.dry", "gsdfcore.node.drive", "gsdfcore.node.wet", "gsdfcore.node.out", "gsdfcore.node.duck"})
      check(contains(blob, id), std::string("blob carries ") + id);
    check(contains(blob, "gain/v2") && contains(blob, "shape/v1") && contains(blob, "gain/v1"),
          "blob carries the module versions");
  }
  return g_fail ? 1 : 0;
}

int fixtures(const fs::path& dir) {
  int n = 0;
  for (const auto& e : fs::directory_iterator(dir)) {
    if (!e.is_directory()) continue;
    ++n;
    const auto blob = readBytes(e.path() / "state.bin");
    const auto expected = readPairs(readText(e.path() / "expected.json"));
    check(!blob.empty() && !expected.empty(), e.path().filename().string() + ": state.bin and expected.json present");
    ClapTestHost h;
    const bool loaded = openHost(h) && h.loadState(blob);
    check(loaded, e.path().filename().string() + ": state loads");
    const gsdf::PluginDescriptor* d = gsdf_test_descriptor();
    for (const auto& kv : expected) {
      int idx = -1;
      for (int i = 0; i < d->numParams; ++i) if (kv.first == d->params[i].id) idx = i;
      const double got = idx >= 0 ? h.paramValue((uint32_t)idx) : 1e9;
      check(idx >= 0 && got == kv.second, e.path().filename().string() + ": " + kv.first + " = " + std::to_string(kv.second) +
                                              " (got " + std::to_string(got) + ")");
    }
    h.close();
  }
  check(n > 0, "at least one fixture folder under " + dir.string());
  return g_fail ? 1 : 0;
}

int lockFile(const fs::path& file) {
  const Lock l = readLock(readText(file));
  check(!l.rows.empty(), "lock file has rows");
  const gsdf::PluginDescriptor* d = gsdf_test_descriptor();
  const std::string p = lockProblem(l.rows.data(), l.rows.size(), d->params, (size_t)d->numParams);
  check(p.empty(), p.empty() ? "every shipped parameter is where the lock says" : p);
  return g_fail ? 1 : 0;
}

int lockSelftest(const fs::path& realLock) {
  const gsdf::ParamInfo gain = {"gain", "Gain", "dB", -60.0f, 12.0f, 0.0f, 0};
  const gsdf::ParamInfo extra = {"extra", "Extra", "", 0.0f, 1.0f, 0.0f, 0};
  const gsdf::ParamInfo lg = gain, le = extra, lgBad = {"gain", "Gain", "dB", -48.0f, 12.0f, 0.0f, 0};
  const gsdf::ParamInfo onlyGain[] = {gain};
  const gsdf::ParamInfo swapped[] = {extra, gain};
  const gsdf::ParamInfo removedLock[] = {lg, le};
  const gsdf::ParamInfo reorderedLock[] = {lg, le};
  const gsdf::ParamInfo rerangedLock[] = {lgBad};
  auto has = [](const std::string& s, const char* w) { return s.find(w) != std::string::npos; };
  std::string p = lockProblem(removedLock, 2, onlyGain, 1);
  check(has(p, "removed"), "lock [gain, extra] against table {gain}: " + p);
  p = lockProblem(reorderedLock, 2, swapped, 2);
  check(has(p, "reordered"), "lock [gain, extra] against table {extra, gain}: " + p);
  p = lockProblem(rerangedLock, 1, onlyGain, 1);
  check(has(p, "re-ranged"), "lock gain -48..12 against table gain -60..12: " + p);
  // Curve, steps, default and automatable change what a saved value or an automation lane means:
  // VST3/AU store automation normalised, so a re-skewed or re-stepped row moves every lane.
  {
    gsdf::ParamInfo skewed = gain; skewed.skew = 0.5f;
    gsdf::ParamInfo stepped = gain; stepped.stepCount = 4;
    gsdf::ParamInfo moved = gain; moved.defaultValue = -6.0f;
    gsdf::ParamInfo hidden = gain; hidden.automatable = false;
    for (auto* t : {&skewed, &stepped, &moved, &hidden}) {
      p = lockProblem(&lg, 1, t, 1);
      check(has(p, "changed"), "lock gain against a gain row with a changed curve/steps/default/automation: " + p);
    }
  }
  const Lock real = readLock(readText(realLock));
  const gsdf::ParamInfo appended[] = {gain, extra};
  p = lockProblem(real.rows.data(), real.rows.size(), appended, 2);
  check(real.rows.size() == 1 && p.empty(), "the real lock plus an appended parameter is accepted");
  return g_fail ? 1 : 0;
}

int saveFixture(const fs::path& dir) {
  fs::create_directories(dir);
  ClapTestHost h;
  std::vector<uint8_t> blob;
  const bool ok = openHost(h) && setGain(h, -7.5) && h.saveState(blob);
  h.close();
  if (!ok) { std::fprintf(stderr, "cannot save the fixture state\n"); return 1; }
  std::ofstream(dir / "state.bin", std::ios::binary).write((const char*)blob.data(), (std::streamsize)blob.size());
  std::ofstream(dir / "expected.json") << "{ \"gain\": -7.5 }\n";
  std::printf("wrote %s (%zu bytes)\n", (dir / "state.bin").string().c_str(), blob.size());
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  const std::string cmd = argc > 1 ? argv[1] : "";
  int rc;
  if (cmd == "roundtrip") rc = roundtrip();
  else if (cmd == "fixtures" && argc > 2) rc = fixtures(argv[2]);
  else if (cmd == "lock" && argc > 2) rc = lockFile(argv[2]);
  else if (cmd == "lock-selftest" && argc > 2) rc = lockSelftest(argv[2]);
  else if (cmd == "save-fixture" && argc > 2) return saveFixture(argv[2]);
  else { std::fprintf(stderr, "usage: session roundtrip | fixtures <dir> | lock <file> | lock-selftest <file> | save-fixture <dir>\n"); return 2; }
  std::printf("%s\n", rc ? "SESSION FAILED" : "SESSION PASSED");
  return rc;
}
