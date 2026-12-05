// Presets as readable files in the Music folder (REQ-28), exact values back (REQ-29), and presets from
// every version (REQ-30). The real plugin source goes through the shared in-process CLAP host.
//
// Nothing here touches the real Music folder: every mode first points HOME (and clears
// GSDF_PRESET_ROOT) at a fresh temp folder, before the first preset call.
#include <gsdf/testing/scratch_dir.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <list>
#include <sstream>
#include <string>
#include <vector>

// Included, not linked beside, so the SDK's own wrapper code is the code under test.
#include "../../test/plugin.cpp"

#include <gsdf/json.h>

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

// putenv keeps the pointer it is given, so the strings live until the process ends. "NAME=" is how an
// unset variable is written on every platform putenv exists on: the SDK reads an empty value as unset.
void setEnv(const std::string& name, const std::string& value) {
  static std::list<std::string> keep;
  keep.push_back(name + "=" + value);
  putenv(keep.back().data());
}

// A fresh, empty folder of its own (removed at exit); HOME points at it, GSDF_PRESET_ROOT is cleared.
fs::path sandbox(const char* mode) {
  const fs::path home = gsdf::testing::makeScratchDir(std::string("gsdftest_presets_") + mode + "_");
  setEnv("HOME", home.string());
  setEnv("USERPROFILE", home.string());
  setEnv("GSDF_PRESET_ROOT", "");
  return home;
}

bool openHost(ClapTestHost& h) { return h.open() && h.activate(48000.0, 1, 64) && h.startProcessing(); }

gsdf::PresetManager& presetsOf(ClapTestHost& h) { return gsdf::clapwrap::presetsOf(gsdf::clapwrap::self(h.plugin())); }

// Sets every parameter through one process call, as a host's automation would. `v` is in id order.
bool setAll(ClapTestHost& h, const double* v, uint32_t n) {
  float l[64] = {}, r[64] = {}, ol[64], orr[64];
  float* in[2] = {l, r};
  float* out[2] = {ol, orr};
  std::vector<ParamEvent> ev;
  for (uint32_t i = 0; i < n; ++i) ev.push_back({0, i, v[i]});
  return h.process(in, out, 2, 64, ev.data(), (uint32_t)ev.size());
}

constexpr uint32_t kParams = 4;  // gain, mix, drive, duck: plugins/test/test.gsdf

// isUtf8Text refuses control bytes but tab, and a text file has line breaks: those two become spaces first.
bool utf8(std::string s) {
  std::replace(s.begin(), s.end(), '\n', ' ');
  std::replace(s.begin(), s.end(), '\r', ' ');
  return gsdf::StateBag::isUtf8Text((const uint8_t*)s.data(), s.size());
}

std::vector<fs::path> filesIn(const fs::path& dir) {
  std::vector<fs::path> v;
  if (!fs::exists(dir)) return v;
  for (const auto& e : fs::recursive_directory_iterator(dir))
    if (e.is_regular_file()) v.push_back(e.path());
  return v;
}

fs::path storeFolder(const fs::path& home) { return home / "Music" / "Daftsins" / "GSDF Test" / "Presets"; }

// `name` is saved from a host whose values were set to v; returns the file written.
fs::path saveWith(const fs::path& folder, const std::string& name, const double* v) {
  ClapTestHost h;
  std::string why;
  const bool ok = openHost(h) && setAll(h, v, kParams) &&
                  presetsOf(h).saveAs(name, gsdf::UserPresetStore::IfExists::Replace, &why);
  h.close();
  if (!ok) {
    std::printf("  save failed: %s\n", why.c_str());
    return {};
  }
  return folder / (name + ".gsdfpreset");
}

int folderMode() {
  const fs::path home = sandbox("folder");
  const fs::path folder = storeFolder(home);
  {
    ClapTestHost h;
    check(openHost(h), "the plugin opens");
    check(presetsOf(h).store().folder() == folder.string(),
          "the store folder is <home>/Music/Daftsins/GSDF Test/Presets (got " + presetsOf(h).store().folder() + ")");
    std::string why;
    const bool saved = presetsOf(h).saveAs("Warm Glue", gsdf::UserPresetStore::IfExists::Fail, &why);
    check(saved, "Save As \"Warm Glue\" succeeds " + why);
    h.close();
  }
  const auto files = filesIn(home);
  check(files.size() == 1, "exactly one new file under home (found " + std::to_string(files.size()) + ")");
  check(files.size() == 1 && files[0] == folder / "Warm Glue.gsdfpreset", "it is Presets/Warm Glue.gsdfpreset");
  check(!fs::exists(home / "Library"), "nothing is written under <home>/Library");

  // GSDF_PRESET_ROOT replaces <home>/Music.
  const fs::path root = home / "elsewhere";
  setEnv("GSDF_PRESET_ROOT", root.string());
  ClapTestHost h;
  check(openHost(h), "the plugin opens again");
  check(presetsOf(h).store().folder() == (root / "Daftsins" / "GSDF Test" / "Presets").string(),
        "with GSDF_PRESET_ROOT the folder is <root>/Daftsins/GSDF Test/Presets (got " + presetsOf(h).store().folder() + ")");
  h.close();
  return g_fail ? 1 : 0;
}

int textMode() {
  const fs::path home = sandbox("text");
  const double v[kParams] = {-7.5, 25, 6.5, 30};
  const fs::path file = saveWith(storeFolder(home), "Warm Glue", v);
  check(!file.empty() && fs::exists(file), "the preset file exists");
  const std::string text = readText(file);
  check(utf8(text), "the file is valid UTF-8");
  check(text.compare(0, 4, "SNRP") != 0 && !text.empty() && text[0] == '{', "it is text, not the SNRP container");
  std::string err;
  const gsdf::JsonValue j = gsdf::JsonValue::parse(text, &err);
  check(j.isObject(), "it parses as JSON " + err);
  check(j["name"].asString() == "Warm Glue", "name is Warm Glue");
  // The plugin id and the state keys below are frozen saved identity: what a preset from the first release holds.
  check(j["plugin"].asString() == "com.daftsins.gsdfcoretest", "plugin is com.daftsins.gsdfcoretest");
  const gsdf::JsonValue& params = j["params"];
  check(params.size() == kParams, "params holds exactly four values");
  // JsonValue sorts keys, so the file order is read from the text itself.
  const size_t pBegin = text.find("\"params\""), pEnd = text.find("\"state\"");
  size_t at[kParams];
  const char* ids[kParams] = {"gain", "mix", "drive", "duck"};
  bool ordered = pBegin != std::string::npos && pEnd != std::string::npos;
  for (uint32_t i = 0; i < kParams && ordered; ++i) {
    at[i] = text.find(std::string("\"") + ids[i] + "\"", pBegin);
    ordered = at[i] != std::string::npos && at[i] < pEnd && (i == 0 || at[i] > at[i - 1]);
  }
  check(ordered, "params are gain, mix, drive, duck in that order");
  for (uint32_t i = 0; i < kParams; ++i)
    check(params[ids[i]].isNumber() && params[ids[i]].asNumber() == v[i], std::string(ids[i]) + " is " + std::to_string(v[i]));
  const gsdf::JsonValue& state = j["state"];
  check(state.has("gsdfcore.format"), "state holds gsdfcore.format");
  // every stage key the first release saved (frozen saved identity): dry, drive, wet, out and duck
  for (const char* n : {"dry", "drive", "wet", "out", "duck"})
    check(state.has(std::string("gsdfcore.node.") + n), std::string("state holds gsdfcore.node.") + n);
  size_t nodeKeys = 0;
  for (const auto& m : state.members()) nodeKeys += m.first.rfind("gsdfcore.node.", 0) == 0;
  check(nodeKeys == 5, "state holds five gsdfcore.node.* keys (found " + std::to_string(nodeKeys) + ")");
  return g_fail ? 1 : 0;
}

int groupsMode() {
  const fs::path home = sandbox("groups");
  const fs::path folder = storeFolder(home);
  const double v[kParams] = {-7.5, 25, 6.5, 30};
  const fs::path file = saveWith(folder, "Sub Kick", v);
  check(!file.empty() && fs::exists(file), "the preset is saved");
  fs::create_directories(folder / "Drums" / "Kicks");
  std::error_code ec;
  fs::rename(file, folder / "Drums" / "Kicks" / "Sub Kick.gsdfpreset", ec);
  check(!ec, "the file is moved into Drums/Kicks/ with the filesystem");

  ClapTestHost a;
  check(openHost(a), "the plugin opens");
  gsdf::PresetManager& pm = presetsOf(a);
  pm.rescan();
  const auto& entries = pm.store().entries();
  check(entries.size() == 1 && entries[0].group == "Drums/Kicks", "it is listed with group Drums/Kicks");
  const int index = pm.numFactory() + 0;
  std::string why;
  check(entries.size() == 1 && pm.load(index, &why), "it loads " + why);
  check(pm.selection().fileName == "Drums/Kicks/Sub Kick.gsdfpreset",
        "the selection's fileName is the relative path (got " + pm.selection().fileName + ")");
  check(a.paramValue(0) == -7.5 && a.paramValue(2) == 6.5, "the values arrived");
  std::vector<uint8_t> blob;
  check(a.saveState(blob), "a session is saved while on it");
  a.close();

  ClapTestHost b;
  check(openHost(b) && b.loadState(blob), "the session reopens");
  gsdf::PresetManager& pb = presetsOf(b);
  check(pb.selection().fileName == "Drums/Kicks/Sub Kick.gsdfpreset", "the same preset is selected after reopening");
  check(pb.currentIndex() >= 0 && pb.currentName() == "Sub Kick", "and it is found in the list");
  b.close();
  return g_fail ? 1 : 0;
}

// REQ-29. Every format runs this same code: the preset bar of the VST3 and the AU is
// gsdf::clapwrap::presetsOf(&shared) (vst3_wrapper.h:2553, au_wrapper.h:1247, the editor's host.presets in
// clap_wrapper.h), a session restore is clapwrap::loadStateBody (vst3_wrapper.h:782, au_wrapper.h:762), and a CLAP
// host's browser calls clap_plugin_preset_load::from_location. What this shell test cannot show is a real
// VST3, AU or standalone build loading the file; that is an agent check.
const clap_plugin_preset_load_t* presetLoadExt(ClapTestHost& h) {
  return static_cast<const clap_plugin_preset_load_t*>(h.plugin()->get_extension(h.plugin(), CLAP_EXT_PRESET_LOAD));
}
bool loadFromLocation(ClapTestHost& h, const fs::path& path) {
  const auto* ext = presetLoadExt(h);
  const std::string p = path.string();
  return ext && ext->from_location(h.plugin(), CLAP_PRESET_DISCOVERY_LOCATION_FILE, p.c_str(), nullptr);
}

// Where the "params" and "state" of a saved file begin: everything before is metadata with timestamps.
std::string soundPart(const std::string& text) {
  const size_t at = text.find("\"params\"");
  return at == std::string::npos ? std::string() : text.substr(at);
}

int roundtripMode() {
  sandbox("roundtrip");
  const gsdf::PluginDescriptor* d = gsdf_test_descriptor();
  struct Set { const char* name; double v[kParams]; };
  std::vector<Set> sets(4);
  sets[0].name = "All Min"; sets[1].name = "All Max"; sets[2].name = "All Default"; sets[3].name = "In Between";
  const double between[kParams] = {-7.3, 33.3, 7.77, 41.1};  // non-dyadic decimals
  for (uint32_t i = 0; i < kParams; ++i) {
    sets[0].v[i] = d->params[i].minValue;
    sets[1].v[i] = d->params[i].maxValue;
    sets[2].v[i] = d->params[i].defaultValue;
    sets[3].v[i] = (double)(float)between[i];  // the float nearest the decimal
  }
  for (const Set& set : sets) {
    const std::string tag = std::string(set.name) + ": ";
    // Written by one instance...
    ClapTestHost a;
    std::string why;
    check(openHost(a) && setAll(a, set.v, kParams), tag + "values set as host automation");
    bool sourceExact = true;
    for (uint32_t i = 0; i < kParams; ++i) sourceExact = sourceExact && a.paramValue(i) == set.v[i];
    check(sourceExact, tag + "the source instance holds exactly the values set");
    check(presetsOf(a).saveAs(set.name, gsdf::UserPresetStore::IfExists::Replace, &why), tag + "saved " + why);
    const fs::path file = fs::path(presetsOf(a).store().folder()) / (std::string(set.name) + ".gsdfpreset");
    a.close();
    check(fs::exists(file), tag + "the file exists");

    // ...loaded by a NEW instance, by the preset bar's call.
    {
      ClapTestHost b;
      check(openHost(b), tag + "a new instance opens");
      gsdf::PresetManager& pm = presetsOf(b);
      pm.rescan();  // the bar lists the folder when it opens; the store has not scanned until something asks
      const int u = pm.store().indexOfFileName(std::string(set.name) + ".gsdfpreset");
      check(u >= 0 && pm.load(pm.numFactory() + u, &why), tag + "(a) the preset bar's load " + why);
      bool exact = true;
      for (uint32_t i = 0; i < kParams; ++i) exact = exact && b.paramValue(i) == set.v[i];
      check(exact, tag + "(a) every value equals the one set, no tolerance");
      b.close();
    }
    // ...and by a host's browser.
    {
      ClapTestHost c;
      check(openHost(c), tag + "another new instance opens");
      check(loadFromLocation(c, file), tag + "(b) from_location loads it");
      bool exact = true;
      for (uint32_t i = 0; i < kParams; ++i) {
        const double got = c.paramValue(i);
        exact = exact && got == set.v[i];
        if (got != set.v[i]) std::printf("       %s: got %.9g, set %.9g\n", d->params[i].id, got, set.v[i]);
      }
      check(exact, tag + "(b) every value equals the one set, no tolerance");
      c.close();
    }
  }
  // Determinism: two fresh instances given the same values write the same params and state.
  std::string text[2];
  for (int k = 0; k < 2; ++k) {
    const fs::path home = sandbox("determinism");
    text[k] = soundPart(readText(saveWith(storeFolder(home), "Same", sets[3].v)));
  }
  check(!text[0].empty() && text[0] == text[1], "two instances with the same values write byte-identical params and state");
  return g_fail ? 1 : 0;
}

// Expected values of a fixture: { "gain": -7.5, ... } by parameter id.
std::vector<std::pair<std::string, double>> readExpected(const fs::path& p) {
  std::vector<std::pair<std::string, double>> v;
  const gsdf::JsonValue j = gsdf::JsonValue::parse(readText(p));
  for (const auto& m : j.members()) v.emplace_back(m.first, m.second.asNumber(1e9));
  return v;
}

int indexOfParam(const std::string& id) {
  const gsdf::PluginDescriptor* d = gsdf_test_descriptor();
  for (int i = 0; i < d->numParams; ++i) if (id == d->params[i].id) return i;
  return -1;
}

bool valuesMatch(ClapTestHost& h, const std::vector<std::pair<std::string, double>>& want, const std::string& tag) {
  bool all = true;
  for (const auto& kv : want) {
    const int idx = indexOfParam(kv.first);
    const double got = idx >= 0 ? h.paramValue((uint32_t)idx) : 1e9;
    const bool ok = got == kv.second;
    all = all && ok;
    check(ok, tag + kv.first + " is " + std::to_string(kv.second) + " (got " + std::to_string(got) + ")");
  }
  return all;
}

// Every folder under `dir` holds presets from one release and their expected values.
int fixturesMode(const fs::path& dir) {
  sandbox("fixtures");
  int folders = 0;
  for (const auto& e : fs::directory_iterator(dir)) {
    if (!e.is_directory()) continue;
    ++folders;
    const std::string tag = e.path().filename().string() + ": ";
    const auto want = readExpected(e.path() / "expected.json");
    check(!want.empty(), tag + "expected.json has values");
    int presets = 0;
    for (const auto& f : fs::directory_iterator(e.path())) {
      if (f.path().extension() != ".gsdfpreset") continue;
      ++presets;
      ClapTestHost h;
      check(openHost(h) && loadFromLocation(h, f.path()), tag + f.path().filename().string() + " loads");
      valuesMatch(h, want, tag);
      h.close();
    }
    check(presets > 0, tag + "has at least one preset");
  }
  check(folders > 0, "at least one fixture folder exists");
  return g_fail ? 1 : 0;
}

int edgeMode(const fs::path& dir) {
  const fs::path home = sandbox("edge");
  const gsdf::PluginDescriptor* d = gsdf_test_descriptor();
  auto defaults = [&](std::vector<std::pair<std::string, double>> v) {  // fill the rest with defaults
    for (int i = 0; i < d->numParams; ++i) {
      bool has = false;
      for (auto& kv : v) has = has || kv.first == d->params[i].id;
      if (!has) v.emplace_back(d->params[i].id, d->params[i].defaultValue);
    }
    return v;
  };
  struct Case { const char* file; std::vector<std::pair<std::string, double>> want; };
  const Case cases[] = {
      {"missing_params", defaults({{"gain", -12}})},
      {"unknown_params", defaults({{"gain", 3}})},
      {"out_of_range", defaults({{"gain", 12}, {"drive", 1}})},
  };
  for (const Case& c : cases) {
    ClapTestHost h;
    const fs::path f = dir / (std::string(c.file) + ".gsdfpreset");
    check(openHost(h) && loadFromLocation(h, f), std::string(c.file) + ": loads and reports success");
    valuesMatch(h, c.want, std::string(c.file) + ": ");
    h.close();
  }
  {
    // A newer format is refused with a reason, and the values stay as they were.
    ClapTestHost h;
    const double before[kParams] = {5, 10, 4, 20};
    check(openHost(h) && setAll(h, before, kParams), "newer_format: values set first");
    std::string why;
    const bool ok = presetsOf(h).loadFile((dir / "newer_format.gsdfpreset").string(), false, &why);
    check(!ok && !why.empty(), "newer_format: refused with a reason (\"" + why + "\")");
    check(!loadFromLocation(h, dir / "newer_format.gsdfpreset"), "newer_format: the host's load route refuses too");
    bool same = true;
    for (uint32_t i = 0; i < kParams; ++i) same = same && h.paramValue(i) == before[i];
    check(same, "newer_format: values are unchanged");
    h.close();
  }
  {
    ClapTestHost h;
    const fs::path folder = storeFolder(home);
    fs::create_directories(folder);
    fs::copy_file(dir / "not_a_preset.gsdfpreset", folder / "not_a_preset.gsdfpreset");
    check(openHost(h), "not_a_preset: the plugin opens");
    gsdf::PresetManager& pm = presetsOf(h);
    pm.rescan();
    std::string why;
    check(!presetsOf(h).loadFile((folder / "not_a_preset.gsdfpreset").string(), false, &why) && !why.empty(),
          "not_a_preset: refused with a reason");
    bool listed = false;
    for (const auto& r : pm.store().refused()) listed = listed || fs::path(r.path).filename() == "not_a_preset.gsdfpreset";
    check(listed, "not_a_preset: listed under store().refused()");
    check(pm.store().entries().empty(), "not_a_preset: not listed as a preset");
    h.close();
  }
  return g_fail ? 1 : 0;
}

// make-legacy <session state.bin> <out dir> <version>: wraps a saved session blob, unchanged, in the SDK's
// binary preset container, which is what the generic preset bar of that release wrote. Created and modified
// are 0 so the bytes can be reproduced.
int makeLegacy(const fs::path& stateFile, const fs::path& outDir, const std::string& version) {
  const std::string raw = readText(stateFile);
  if (raw.empty()) { std::fprintf(stderr, "cannot read %s\n", stateFile.string().c_str()); return 1; }
  gsdf::PresetMetadata m;
  m.name = "Fixture " + version;
  m.pluginId = "com.daftsins.gsdfcoretest";  // frozen saved identity
  m.pluginVersion = version;
  m.created = 0;
  m.modified = 0;
  const std::vector<uint8_t> bytes = gsdf::encodePresetFile(m, std::vector<uint8_t>(raw.begin(), raw.end()));
  fs::create_directories(outDir);
  const fs::path out = outDir / (m.name + ".gsdfpreset");
  std::ofstream(out, std::ios::binary).write((const char*)bytes.data(), (std::streamsize)bytes.size());
  std::printf("wrote %s (%zu bytes)\n", out.string().c_str(), bytes.size());
  return 0;
}

// save-fixture <dir>: at a release, a text preset from this build with every parameter off its default (each
// exactly representable in float32) and its expected.json.
int saveFixture(const fs::path& dir) {
  const fs::path home = sandbox("savefixture");
  const double v[kParams] = {-7.5, 25, 6.5, 30};
  const std::string name = std::string("Fixture ") + kDesc.version;
  const fs::path file = saveWith(storeFolder(home), name, v);
  if (file.empty()) return 1;
  fs::create_directories(dir);
  fs::copy_file(file, dir / file.filename(), fs::copy_options::overwrite_existing);
  std::ofstream(dir / "expected.json") << "{ \"gain\": -7.5, \"mix\": 25, \"drive\": 6.5, \"duck\": 30 }\n";
  std::printf("wrote %s\n", (dir / file.filename()).string().c_str());
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  const std::string cmd = argc > 1 ? argv[1] : "";
  int rc;
  if (cmd == "folder") rc = folderMode();
  else if (cmd == "text") rc = textMode();
  else if (cmd == "groups") rc = groupsMode();
  else if (cmd == "roundtrip") rc = roundtripMode();
  else if (cmd == "fixtures" && argc > 2) rc = fixturesMode(argv[2]);
  else if (cmd == "edge" && argc > 2) rc = edgeMode(argv[2]);
  else if (cmd == "make-legacy" && argc > 4) return makeLegacy(argv[2], argv[3], argv[4]);
  else if (cmd == "save-fixture" && argc > 2) return saveFixture(argv[2]);
  else { std::fprintf(stderr, "usage: presets folder | text | groups | roundtrip | fixtures <dir> | edge <dir> | make-legacy <state.bin> <dir> <version> | save-fixture <dir>\n"); return 2; }
  std::printf("%s\n", rc ? "PRESETS FAILED" : "PRESETS PASSED");
  return rc;
}
