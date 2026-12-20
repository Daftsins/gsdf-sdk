// Readable preset text, and the store's subfolders as groups (user_presets.h).
// Plain main, exit 0 = pass, one line per check, writes only under a fresh temp
// folder it removes. Run by tests/test_sdk.sh.
#include <cfloat>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>

#include <gsdf/user_presets.h>

namespace fs = std::filesystem;
using namespace gsdf;

static int g_failed = 0;
static void check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "  ok  " : "  FAIL", what);
  if (!ok) ++g_failed;
}

static const char* kPluginId = "com.example.texttest";

// A fake 2-parameter state blob: "SNRS" u32 version, float gain, float mix, u32 bag size, bag.
static std::vector<uint8_t> makeBlob(float gain, float mix, const StateBag& bag) {
  std::vector<uint8_t> out = {'S', 'N', 'R', 'S'};
  detail::presets::putU32(out, 1);
  for (float f : {gain, mix}) {
    uint8_t b[4];
    std::memcpy(b, &f, 4);
    out.insert(out.end(), b, b + 4);
  }
  std::vector<uint8_t> bagBytes;
  bag.serialise(bagBytes);
  detail::presets::putU32(out, (uint32_t) bagBytes.size());
  out.insert(out.end(), bagBytes.begin(), bagBytes.end());
  return out;
}

static PresetStateCodec testCodec() {
  PresetStateCodec c;
  c.split = [](const std::vector<uint8_t>& s, PresetSound& out, std::string* why) {
    if (s.size() < 20 || std::memcmp(s.data(), "SNRS", 4) != 0) {
      if (why) *why = "not a state";
      return false;
    }
    float gain, mix;
    std::memcpy(&gain, s.data() + 8, 4);
    std::memcpy(&mix, s.data() + 12, 4);
    out.params = {{"gain", gain}, {"mix", mix}};
    const uint32_t n = detail::presets::getU32(s.data() + 16);
    if (20 + (size_t) n != s.size()) return false;
    return out.bag.deserialise(s.data() + 20, n);
  };
  c.join = [](const PresetSound& in, std::vector<uint8_t>& state, std::string*) {
    float gain = 0, mix = 0;
    for (const auto& p : in.params) {
      if (p.first == "gain") gain = p.second;
      if (p.first == "mix") mix = p.second;
    }
    state = makeBlob(gain, mix, in.bag);
    return true;
  };
  return c;
}

static std::string slurp(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}
static void spit(const std::string& path, const std::string& text) {
  fs::create_directories(fs::path(path).parent_path());
  std::ofstream f(path, std::ios::binary);
  f << text;
}
static bool contains(const std::string& hay, const char* needle) { return hay.find(needle) != std::string::npos; }

static bool refusedWithReason(const UserPresetStore& s, const std::string& file) {
  for (const auto& r : s.refused())
    if (fileName(r.path) == file && !r.reason.empty()) return true;
  return false;
}

static std::string textFile(const char* header, const char* rest = "") {
  return std::string("{\n") + header + ",\n  \"name\": \"X\",\n  \"plugin\": \"" + kPluginId + "\"" + rest + "\n}\n";
}

int main() {
  const fs::path root = fs::temp_directory_path() / ("gsdf_presets_text_" + std::to_string((long) std::rand()) + "_" +
                                                      std::to_string((long long) detail::presets::nowSeconds()));
  fs::remove_all(root);
  fs::create_directories(root);
  const std::string folder = (root / "store").string();

  UserPresetStore store;
  store.setFolder(folder);
  store.setPluginId(kPluginId);
  store.setStateCodec(testCodec());

  // ── a. a store with a codec writes one readable file ──
  StateBag bag;
  bag.setString("some.text.key", "value");
  const std::vector<uint8_t> blob = makeBlob(-7.5f, 40.f, bag);
  std::string saved, why;
  check(store.save("Warm Glue", blob, UserPresetStore::IfExists::Fail, &saved, &why), "a: save with a codec");
  size_t files = 0;
  for (const auto& e : fs::directory_iterator(folder)) { (void) e; ++files; }
  check(files == 1 && fs::exists(fs::path(folder) / "Warm Glue.gsdfpreset"), "a: exactly one file, Warm Glue.gsdfpreset");
  const std::string bytes = slurp(saved);
  check(!bytes.empty() && bytes[0] == '{' && bytes.compare(0, 4, "SNRP") != 0, "a: starts with { and is not SNRP");
  check(contains(bytes, "\"name\": \"Warm Glue\"") && contains(bytes, "\"gain\": -7.5"), "a: readable name and gain");
  size_t i = 0;
  uint32_t cp = 0;
  bool utf8 = true;
  for (; i < bytes.size() && utf8;) {
    const size_t len = detail::presets::utf8Length(bytes, i, &cp);
    if (len == 0) utf8 = false;
    i += len;
  }
  check(utf8, "a: valid UTF-8");
  check(store.entries().size() == 1, "a: entries() lists it");
  PresetFileContents back;
  check(store.read(0, &back, &why) && back.state == blob, "a: read() returns the saved blob byte for byte");

  // ── b. floats round-trip bit-exact ──
  {
    std::vector<float> values = {-60.f, -7.5f, 0.f, 0.1f, 1 / 3.f, 12.f, 1e-7f, FLT_MIN, FLT_MAX, -FLT_MAX};
    std::mt19937 rng(20240607u);  // a fixed seed, so a failure reproduces
    while (values.size() < 1010) {
      const uint32_t bits = rng();
      float f;
      std::memcpy(&f, &bits, 4);
      if (std::isfinite(f)) values.push_back(f);
    }
    PresetSound sound;
    for (size_t k = 0; k < values.size(); ++k) sound.params.emplace_back("p" + std::to_string(k), values[k]);
    PresetMetadata m;
    m.name = "Floats";
    m.pluginId = kPluginId;
    const std::string text = encodePresetText(m, sound);
    PresetMetadata outMeta;
    PresetSound outSound;
    bool ok = decodePresetText((const uint8_t*) text.data(), text.size(), &outMeta, &outSound, &why);
    ok = ok && outSound.params.size() == values.size();
    size_t wrong = 0;
    for (size_t k = 0; ok && k < values.size(); ++k)
      if (!detail::presets::sameBits(outSound.params[k].second, values[k]) || outSound.params[k].first != sound.params[k].first) ++wrong;
    check(ok && wrong == 0, "b: 1010 floats decode to the identical bit pattern, in order");
    check(contains(text, "\"p1\": -7.5,") && contains(text, "\"p3\": 0.1,"), "b: -7.5 is written -7.5 and 0.1f 0.1");
    PresetSound bad;
    bad.params = {{"nan", std::nanf("")}, {"inf", INFINITY}, {"ok", 1.f}};
    const std::string t2 = encodePresetText(m, bad);
    check(!contains(t2, "nan") && !contains(t2, "inf") && contains(t2, "\"ok\": 1"), "b: NaN and Inf are left out");
  }

  // ── c. binary and text side by side ──
  {
    PresetMetadata m;
    m.name = "Old Binary";
    m.pluginId = kPluginId;
    const std::vector<uint8_t> binBlob = makeBlob(3.f, 4.f, StateBag());
    const std::vector<uint8_t> bin = encodePresetFile(m, binBlob);
    spit(folder + "/Old Binary.gsdfpreset", std::string(bin.begin(), bin.end()));
    store.rescan();
    const int at = store.indexOfName("Old Binary");
    PresetFileContents c;
    check(at >= 0 && store.entries().size() == 2 && store.read(at, &c, &why) && c.state == binBlob,
          "c: a binary preset sits beside the text one, listed and read");
    const int t = store.indexOfName("Warm Glue");
    check(t >= 0 && store.read(t, &c, &why) && c.state == blob, "c: the text one still reads");
    UserPresetStore plain;  // no codec: binary as 2.0.0, text refused
    plain.setFolder(folder);
    plain.setPluginId(kPluginId);
    plain.rescan();
    PresetFileContents c2;
    std::string w2;
    check(plain.entries().size() == 2 && plain.read(plain.indexOfName("Old Binary"), &c2, &w2) &&
              !plain.read(plain.indexOfName("Warm Glue"), &c2, &w2) && contains(w2, "only be loaded by its plugin"),
          "c: with no codec text lists but is refused on load, with a reason");
    check(plain.save("Plain", binBlob, UserPresetStore::IfExists::Fail, &saved, &w2) &&
              slurp(saved).compare(0, 4, "SNRP") == 0,
          "c: with no codec the store writes the binary container");
  }

  // ── d. metadata round trip ──
  {
    PresetMetadata d;
    d.author = "A. Person";
    d.comment = "first line\nsecond line";
    d.category = "Bass";
    d.tags = {"warm", "glue", "lofi"};
    check(store.save("Bass: sub / 808?", blob, UserPresetStore::IfExists::Fail, &saved, &why, &d), "d: save with metadata");
    check(fileName(saved) == presetFileStem("Bass: sub / 808?") + ".gsdfpreset", "d: file stem follows presetFileStem");
    const int at = store.indexOfName("Bass: sub / 808?");
    const PresetMetadata& m = at >= 0 ? store.entries()[(size_t) at].metadata : d;
    check(at >= 0 && m.name == "Bass: sub / 808?" && m.author == "A. Person" && m.comment == "first line\nsecond line" &&
              m.category == "Bass" && m.tags == d.tags && m.pluginId == kPluginId && m.created > 0 && m.modified > 0,
          "d: name, author, comment with a line break, category, three tags, ids and times survive");
  }

  // ── e. refusals ──
  {
    spit(folder + "/Newer.gsdfpreset", textFile("  \"gsdfPreset\": 1,\n  \"oldestReader\": 2"));
    spit(folder + "/Array.gsdfpreset", "[1, 2, 3]\n");
    spit(folder + "/Truncated.gsdfpreset", "{\n  \"gsdfPreset\": 1,\n  \"name\": \"Tr");
    spit(folder + "/Words.gsdfpreset", "these are just some plain words\n");
    spit(folder + "/NoVersion.gsdfpreset", "{ \"name\": \"X\" }\n");
    spit(folder + "/Future.gsdfpreset",
         textFile("  \"gsdfPreset\": 1,\n  \"oldestReader\": 1,\n  \"futureThing\": 1", ",\n  \"params\": { \"gain\": 2, \"tone\": 3 }"));
    store.rescan();
    check(refusedWithReason(store, "Newer.gsdfpreset"), "e: oldestReader 2 is refused with a reason");
    check(refusedWithReason(store, "Array.gsdfpreset"), "e: a JSON array is refused with a reason");
    check(refusedWithReason(store, "Truncated.gsdfpreset"), "e: truncated JSON is refused with a reason");
    check(refusedWithReason(store, "Words.gsdfpreset"), "e: plain words are refused with a reason");
    check(refusedWithReason(store, "NoVersion.gsdfpreset"), "e: a missing gsdfPreset is refused with a reason");
    check(!refusedWithReason(store, "Future.gsdfpreset"), "e: an unknown top-level key is fine");
    const std::string future = slurp(folder + "/Future.gsdfpreset");
    PresetMetadata m;
    PresetSound s;
    check(decodePresetText((const uint8_t*) future.data(), future.size(), &m, &s, &why) && s.params.size() == 2 &&
              s.params[1].first == "tone" && s.params[1].second == 3.f,
          "e: an unknown param id is kept in PresetSound.params");
    std::string newer = slurp(folder + "/Newer.gsdfpreset");
    check(!decodePresetText((const uint8_t*) newer.data(), newer.size(), &m, &s, &why) && contains(why, "newer"),
          "e: the newer-format reason says so");
    const std::string bom = "\xEF\xBB\xBF  \n" + future;
    check(decodePresetText((const uint8_t*) bom.data(), bom.size(), &m, &s, &why), "e: a BOM and leading whitespace are skipped");
  }

  // ── g. the bag: text and binary values ──
  {
    StateBag b;
    b.setString("a.text", "he said \"hi\"\n\tdone");
    const uint8_t raw[3] = {0, 1, 2};
    b.setBytes("b.binary", raw, 3);
    b.setString("c.last", "z");
    PresetSound s;
    s.bag = b;
    PresetMetadata m;
    m.name = "Bag";
    m.pluginId = kPluginId;
    const std::string text = encodePresetText(m, s);
    PresetMetadata om;
    PresetSound os;
    const bool ok = decodePresetText((const uint8_t*) text.data(), text.size(), &om, &os, &why);
    std::vector<uint8_t> a, c;
    b.serialise(a);
    os.bag.serialise(c);
    check(ok && a == c, "g: a text value and the 3-byte binary value {0,1,2} round trip exactly, in order");
    check(contains(text, "{ \"base64\": \"AAEC\" }"), "g: the binary value is written as base64");
  }

  // ── f. subfolders are groups; a preset stays in its folder ──
  {
    UserPresetStore g;
    g.setFolder((root / "groups").string());
    g.setPluginId(kPluginId);
    g.setStateCodec(testCodec());
    const auto Fail = UserPresetStore::IfExists::Fail;
    std::string p1, p2, p3, w;
    fs::create_directories(root / "groups" / "Drums" / "Kicks");
    const bool saved1 = g.save("Kick A", blob, Fail, &p1, &w);
    const bool saved2 = g.save("Sub", blob, Fail, &p2, &w, nullptr, "Drums/Kicks");
    const bool saved3 = g.save("Sub", blob, Fail, &p3, &w, nullptr, "Bass");
    check(saved1 && saved2 && saved3, "f: the same name saves in two groups");
    auto order = [&g]() {
      std::string s;
      for (const auto& e : g.entries()) s += "[" + e.group + "|" + e.fileName + "]";
      return s;
    };
    check(g.entries().size() == 3 && g.entries()[0].group.empty() && g.entries()[1].group == "Bass" &&
              g.entries()[2].group == "Drums/Kicks",
          "f: three entries ordered root, Bass, Drums/Kicks");
    check(order() == "[|Kick A.gsdfpreset][Bass|Bass/Sub.gsdfpreset][Drums/Kicks|Drums/Kicks/Sub.gsdfpreset]",
          "f: fileName is the path relative to the folder, '/'-separated");
    check(fs::exists(root / "groups" / "Bass" / "Sub.gsdfpreset"), "f: a group's folder is made on write");
    std::string dup = "x";
    check(!g.save("sub", blob, Fail, &dup, &w, nullptr, "Bass") && w.find("already exists") != std::string::npos,
          "f: a name that exists in the group is refused, ignoring case");

    // A file moved in with the filesystem shows up with its group.
    fs::copy_file(p1, root / "groups" / "Drums" / "Moved.gsdfpreset");
    g.rescan();
    check(g.entries().size() == 4 && g.entries()[2].group == "Drums" && g.entries()[3].group == "Drums/Kicks",
          "f: a file moved into Drums/ shows up after rescan() with group Drums, between Bass and Drums/Kicks");

    // rename, overwrite and duplicate keep the entry's folder.
    int kicks = g.indexOfFileName("Drums/Kicks/Sub.gsdfpreset");
    std::string np;
    const bool renamed = kicks >= 0 && g.rename(kicks, "Sub 2", &np, &w);
    check(renamed && fs::exists(root / "groups" / "Drums" / "Kicks" / "Sub 2.gsdfpreset") &&
              !fs::exists(root / "groups" / "Drums" / "Kicks" / "Sub.gsdfpreset") &&
              !fs::exists(root / "groups" / "Sub 2.gsdfpreset"),
          "f: rename leaves the file in Drums/Kicks/");
    const int renamedAt = g.indexOfFileName("Drums/Kicks/Sub 2.gsdfpreset");
    check(renamedAt >= 0 && g.entries()[(size_t) renamedAt].group == "Drums/Kicks",
          "f: indexOfFileName finds the relative path");
    const int bassAt = g.indexOfFileName("Bass/Sub.gsdfpreset");
    std::string dp;
    check(bassAt >= 0 && g.duplicate(bassAt, &dp, &w) && fs::exists(root / "groups" / "Bass" / "Sub copy.gsdfpreset"),
          "f: duplicate stays in the entry's folder");
    const int bassAt2 = g.indexOfFileName("Bass/Sub.gsdfpreset");
    const std::vector<uint8_t> other = makeBlob(9.f, 9.f, StateBag());
    PresetFileContents oc;
    check(bassAt2 >= 0 && g.overwrite(bassAt2, other, &w) && fs::exists(root / "groups" / "Bass" / "Sub.gsdfpreset") &&
              g.read(g.indexOfFileName("Bass/Sub.gsdfpreset"), &oc, &w) && oc.state == other,
          "f: overwrite stays in the entry's folder");
    check(g.save("Sub", blob, Fail, &p1, &w) && fs::exists(root / "groups" / "Sub.gsdfpreset"),
          "f: the same name saves in the root as well");
    check(g.save("Sub", blob, UserPresetStore::IfExists::KeepBoth, &p1, &w, nullptr, "Bass") &&
              fs::exists(root / "groups" / "Bass" / "Sub (2).gsdfpreset"),
          "f: Keep Both numbers within the group");

    // A symlink back up the tree must not hang the scan or list anything twice.
    const size_t before = g.entries().size();
    std::error_code ec;
    fs::create_directory_symlink("..", root / "groups" / "Drums" / "loop", ec);
    check(!ec, "f: the symlink Drums/loop -> .. could be made");
    g.rescan();
    std::vector<std::string> paths;
    bool twice = false;
    for (const auto& e : g.entries()) {
      const std::string canonical = fs::weakly_canonical(e.path).string();
      for (const auto& q : paths) twice = twice || q == canonical;
      paths.push_back(canonical);
    }
    check(!ec && g.entries().size() == before && !twice, "f: a symlink loop neither hangs the scan nor lists a preset twice");

    // A group that leaves the folder is refused, and nothing is written outside.
    const size_t beforeFiles = std::distance(fs::recursive_directory_iterator(root), fs::recursive_directory_iterator());
    std::string ew;
    const bool escaped = g.save("Evil", blob, UserPresetStore::IfExists::Replace, &p1, &ew, nullptr, "../escape");
    const bool abs = g.save("Evil", blob, UserPresetStore::IfExists::Replace, &p1, &w, nullptr, (root / "elsewhere").string());
    const bool back = g.save("Evil", blob, UserPresetStore::IfExists::Replace, &p1, &w, nullptr, "a\\b");
    const size_t afterFiles = std::distance(fs::recursive_directory_iterator(root), fs::recursive_directory_iterator());
    check(!escaped && !abs && !back && !ew.empty() && !fs::exists(root / "escape") && beforeFiles == afterFiles,
          "f: a group of ../escape, an absolute path or a backslash is refused and nothing is written");
  }


  fs::remove_all(root);
  std::printf("%s\n", g_failed ? "user_presets_text_test: FAILED" : "user_presets_text_test: all passed");
  return g_failed ? 1 : 0;
}
