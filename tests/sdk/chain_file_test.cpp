// The .gsdf file (<gsdf/chain_file.h>), format 2: three graphs read -> write -> read bit-exact, comments gone after
// the write; every refusal on its own planted text with its exact line and words (the wire refusals in
// graphWireProblem's words); format 1 converted: the old GSDF Test current.gsdf to exactly its format-2 text with
// `out` renamed, nested.gsdf to a graph that writes and reads back equal, ids the graph cannot hold renamed; a failed
// write leaves the old file byte-identical.
#include <gsdf/chain_file.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

namespace {

bool has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

bool sameFile(const gsdf::ChainFile& a, const gsdf::ChainFile& b) {
  if (a.format != b.format || a.blocks.size() != b.blocks.size() || a.wires.size() != b.wires.size()) return false;
  for (size_t i = 0; i < a.blocks.size(); ++i) {
    const gsdf::ChainBlock &x = a.blocks[i], &y = b.blocks[i];
    if (x.id != y.id || x.block != y.block || x.bypass != y.bypass || x.settings.size() != y.settings.size()) return false;
    // Bit for bit, not ==: a -0 for a 0 or a value one ulp away is a different file.
    if (!x.settings.empty() && std::memcmp(x.settings.data(), y.settings.data(), x.settings.size() * sizeof(float)) != 0)
      return false;
  }
  for (size_t i = 0; i < a.wires.size(); ++i)
    if (a.wires[i].from != b.wires[i].from || a.wires[i].to != b.wires[i].to) return false;
  return true;
}

std::string readAll(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  std::stringstream s;
  s << f.rdbuf();
  return s.str();
}

std::string dirOf(const std::string& file) {
  const size_t slash = file.find_last_of('/');
  return slash == std::string::npos ? std::string(".") : file.substr(0, slash);
}

const std::string kFormat1 =
    dirOf(__FILE__) + "/fixtures/chain_file/format1/";

// read -> write -> read: equal graphs, every value bit for bit, the written text free of comments and read back to
// the same text again.
void roundTrip(const char* name, const std::string& text, const std::vector<const gsdf::BlockType*>& list) {
  const gsdf::ChainRead first = gsdf::readChain(text, list);
  if (!first.ok) std::printf("FAIL %s: %s\n", name, first.error.c_str());
  CHECK(first.ok);
  const std::string written = gsdf::chainText(first.file, list);
  const gsdf::ChainRead second = gsdf::readChain(written, list);
  if (!second.ok) std::printf("FAIL %s written back: %s\n%s", name, second.error.c_str(), written.c_str());
  CHECK(second.ok);
  CHECK(second.file.format == 2 && second.renamed.empty());
  CHECK(gsdf::chainFileProblem(second.file, list).empty());
  CHECK(!has(written, "//") && !has(written, "/*"));
  CHECK(gsdf::chainText(second.file, list) == written);
  // Written as it was read: the second read is the first, block for block and wire for wire once both are written.
  const gsdf::ChainRead third = gsdf::readChain(gsdf::chainText(second.file, list), list);
  CHECK(third.ok && sameFile(second.file, third.file));
  CHECK(!written.empty() && written.back() == '\n');
  std::printf("  %s round trip:\n%s", name, written.c_str());
}

// A planted text is refused with exactly `error` ("line N: <words>").
void refused(const char* name, const std::string& text, const std::string& error,
             const std::vector<const gsdf::BlockType*>& list) {
  const gsdf::ChainRead r = gsdf::readChain(text, list);
  const int line = std::atoi(error.c_str() + 5);  // "line N: ..."
  const bool ok = !r.ok && r.error == error && r.line == line && r.file.blocks.empty() && r.file.wires.empty();
  if (!ok) std::printf("FAIL planted %s: wanted \"%s\", got ok=%d line %d \"%s\"\n", name, error.c_str(), (int) r.ok,
                       r.line, r.error.c_str()), ++failures;
  else std::printf("  planted %s: %s\n", name, r.error.c_str());
}

// A format-2 text of three blocks drive -> gain -> duck (keyed), with `extraWire` (a whole {...} line) added last.
std::string graphWith(const std::string& extraWire) {
  return "{\"format\": 2,\n"                                                                     // 1
         " \"blocks\": [\n"                                                                      // 2
         "  {\"id\": \"drive\", \"block\": \"tanh_saturator\"},\n"                               // 3
         "  {\"id\": \"gain\", \"block\": \"gain\"},\n"                                          // 4
         "  {\"id\": \"duck\", \"block\": \"ducker\"}],\n"                                       // 5
         " \"wires\": [\n"                                                                       // 6
         "  {\"from\": \"in\", \"to\": \"drive\"},\n"                                            // 7
         "  {\"from\": \"drive\", \"to\": \"gain\"},\n"                                          // 8
         "  {\"from\": \"gain\", \"to\": \"duck\"},\n"                                           // 9
         "  {\"from\": \"duck\", \"to\": \"out\"},\n"                                            // 10
         "  " + extraWire + "]}\n";                                                              // 11
}

// The arrow graphWireProblem draws a wire or a loop with.
const std::string kArrow = " \xE2\x86\x92 ";

}  // namespace

int main() {
  const std::vector<const gsdf::BlockType*> list = gsdf::blockList();

  // ---- Three format-2 graphs, read -> write -> read. ----
  // GSDF Test's graph at its control defaults (tests/plugins/test/plugin.cpp), with comments.
  const std::string test =
      "// GSDF Test, as a graph\n"
      "{\n"
      "  \"format\": 2,\n"
      "  \"blocks\": [\n"
      "    {\"id\": \"mix\", \"block\": \"dry_wet\", \"settings\": {\"mix\": 0}},  /* the dry/wet */\n"
      "    {\"id\": \"drive\", \"block\": \"tanh_saturator\", \"settings\": {\"drive\": 2}},\n"
      "    {\"id\": \"gain\", \"block\": \"gain\", \"settings\": {\"gain\": 0}},\n"
      "    {\"id\": \"duck\", \"block\": \"ducker\", \"settings\": {\"amount\": 0, \"attack\": 5, \"release\": 120}}\n"
      "  ],\n"
      "  \"wires\": [\n"
      "    {\"from\": \"in\", \"to\": \"drive\"}, {\"from\": \"in\", \"to\": \"mix.dry\"},\n"
      "    {\"from\": \"drive\", \"to\": \"mix.wet\"}, {\"from\": \"mix\", \"to\": \"gain\"},\n"
      "    {\"from\": \"gain\", \"to\": \"duck\"}, {\"from\": \"in.sidechain\", \"to\": \"duck.key\"},\n"
      "    {\"from\": \"duck\", \"to\": \"out\"}\n"
      "  ]\n"
      "}\n";
  roundTrip("GSDF Test", test, list);
  {
    const gsdf::ChainRead r = gsdf::readChain(test, list);
    CHECK(r.ok && r.file.blocks.size() == 4 && r.file.wires.size() == 7);
    if (r.ok && r.file.blocks.size() == 4 && r.file.wires.size() == 7) {
      CHECK(r.file.blocks[3].settings == std::vector<float>({0.0f, 5.0f, 120.0f}) && !r.file.blocks[3].bypass);
      CHECK(r.file.wires[5].from == "in.sidechain" && r.file.wires[5].to == "duck.key");
    }
  }

  // An awkward one: values with no short decimal, a split summed at out, two wires into one input, a missing
  // setting (its row's default), a bypassed block, a bypass written false, keys in another order, an empty settings.
  const std::string awkward =
      "{\"wires\": [\n"
      "  {\"to\": \"a\", \"from\": \"in\"},\n"
      "  {\"from\": \"in\", \"to\": \"sat.in\"},\n"
      "  {\"from\": \"a\", \"to\": \"sat\"},\n"
      "  {\"from\": \"sat\", \"to\": \"m.wet\"}, {\"from\": \"a\", \"to\": \"m\"},\n"
      "  {\"from\": \"m\", \"to\": \"out\"}, {\"from\": \"last\", \"to\": \"out\"}, {\"from\": \"sat\", \"to\": \"last\"},\n"
      "  {\"from\": \"m\", \"to\": \"inner\"}, {\"from\": \"sat\", \"to\": \"inner.key\"}, {\"from\": \"inner\", \"to\": \"out\"}\n"
      "], \"blocks\": [\n"
      "  {\"block\": \"gain\", \"id\": \"a\", \"settings\": {\"gain\": 0.1}, \"bypass\": false},\n"
      "  {\"id\": \"m\", \"block\": \"dry_wet\", \"settings\": {\"mix\": 99.99999}},\n"
      "  {\"id\": \"sat\", \"block\": \"tanh_saturator\", \"settings\": {\"drive\": 1.001}, \"bypass\": true},\n"
      "  {\"id\": \"inner\", \"block\": \"ducker\", \"settings\": {\"release\": 999.99994}},\n"
      "  {\"id\": \"last\", \"block\": \"gain\", \"settings\": {}, \"bypass\": true}\n"
      "], \"format\": 2}\n";
  roundTrip("awkward", awkward, list);
  {
    const gsdf::ChainRead r = gsdf::readChain(awkward, list);
    CHECK(r.ok);
    if (r.ok) {
      const float a = 0.1f, m = 99.99999f;
      CHECK(std::memcmp(&r.file.blocks[0].settings[0], &a, sizeof a) == 0);
      CHECK(std::memcmp(&r.file.blocks[1].settings[0], &m, sizeof m) == 0);
      // The missing ducker settings take the rows' defaults (amount 60, attack 5); an empty one too (gain 0).
      CHECK(r.file.blocks[3].settings[0] == 60.0f && r.file.blocks[3].settings[1] == 5.0f);
      CHECK(r.file.blocks[4].settings[0] == 0.0f);
      CHECK(!r.file.blocks[0].bypass && r.file.blocks[2].bypass && r.file.blocks[4].bypass);
      // Wires kept in order and as written; written back as <id> for "in", <id>.<port> for any other port.
      CHECK(r.file.wires[1].to == "sat.in" && r.file.wires[4].to == "m");
      const std::string text = gsdf::chainText(r.file, list);
      CHECK(has(text, "{\"from\": \"in\", \"to\": \"sat\"}") && has(text, "{\"from\": \"a\", \"to\": \"m.dry\"}"));
      CHECK(!has(text, "\"bypass\": false"));
    }
  }

  // Nothing at all: no blocks, no wires (silence), and a bare in -> out.
  roundTrip("empty", "{\"format\": 2, \"blocks\": [], \"wires\": []}", list);
  roundTrip("in to out", "{\"format\": 2, \"blocks\": [], \"wires\": [{\"from\": \"in\", \"to\": \"out\"}]}", list);

  // Every float the shortest-text writer could meet near the awkward ones survives too: a sweep of neighbours.
  {
    gsdf::ChainFile f;
    int bad = 0;
    for (float start : {0.1f, 1.0e-3f, 99.99999f, 19.999998f}) {
      float v = start;
      for (int k = 0; k < 2000; ++k) {
        f.blocks.assign(1, gsdf::ChainBlock{"g", "dry_wet", {v}, false});
        const gsdf::ChainRead r = gsdf::readChain(gsdf::chainText(f, list), list);
        if (!r.ok || std::memcmp(&r.file.blocks[0].settings[0], &v, sizeof v) != 0) ++bad;
        v = std::nextafter(v, 200.0f);
        if (v > 100.0f) break;
      }
    }
    if (bad) std::printf("FAIL %d neighbouring floats did not survive the round trip\n", bad);
    CHECK(bad == 0);
  }

  // ---- Each refusal on its own planted text: the exact line and words. ----
  refused("bad JSON", "{\n  \"format\": 2,\n  \"blocks\": [,]\n}\n",
          "line 3: expected a value here (a number, text in quotes, true, false, [ or {), found \",\"", list);
  refused("not an object", "[]\n", "line 1: a .gsdf is one { } holding \"format\", \"blocks\" and \"wires\"", list);
  refused("no format", "{\n  \"blocks\": [], \"wires\": []\n}\n", "line 1: no \"format\"; a .gsdf starts with \"format\": 2",
          list);
  refused("bad format", "{\"blocks\": [], \"wires\": [],\n \"format\": 1.5}\n",
          "line 2: \"format\" must be a whole number from 1", list);
  refused("newer format", "{\n  \"blocks\": [],\n  \"format\": 3\n}\n",
          "line 3: format 3 is newer than this SDK reads (2)", list);
  refused("unknown top key", "{\"format\": 2,\n \"controls\": [],\n \"blocks\": [], \"wires\": []}\n",
          "line 2: unknown key \"controls\"; a .gsdf holds only \"format\", \"blocks\" and \"wires\"", list);
  refused("a format-1 chain in format 2", "{\"format\": 2,\n \"chain\": []}\n",
          "line 2: unknown key \"chain\"; a .gsdf holds only \"format\", \"blocks\" and \"wires\"", list);
  refused("no wires", "{\"format\": 2, \"blocks\": []}\n", "line 1: no \"wires\"; a .gsdf holds \"wires\": [ its wires ]",
          list);
  refused("unknown block key", "{\"format\": 2, \"wires\": [], \"blocks\": [\n  {\"id\": \"g\", \"block\": \"gain\",\n"
          "   \"wet\": []}]}\n",
          "line 3: unknown key \"wet\"; a block holds only \"id\", \"block\", \"settings\" and \"bypass\"", list);
  refused("unknown wire key", "{\"format\": 2, \"blocks\": [], \"wires\": [\n  {\"from\": \"in\", \"to\": \"out\",\n"
          "   \"gain\": 1}]}\n", "line 3: unknown key \"gain\"; a wire holds only \"from\" and \"to\"", list);
  refused("block id twice", "{\"format\": 2, \"wires\": [], \"blocks\": [\n  {\"id\": \"g\", \"block\": \"gain\"},\n"
          "  {\"id\": \"g\", \"block\": \"gain\"}]}\n",
          "line 3: the id \"g\" is used twice (first on line 2); every id in the file is unique", list);
  refused("unknown block", "{\"format\": 2, \"wires\": [], \"blocks\": [\n  {\"id\": \"x\", \"block\": \"gain\"},\n"
          "  {\"id\": \"y\", \"block\": \"reverb\"}\n]}\n", "line 3: block \"reverb\" is not in the block list",
          list);
  refused("the retired parallel in format 2", "{\"format\": 2, \"wires\": [], \"blocks\": [\n"
          "  {\"id\": \"p\", \"block\": \"parallel\"}]}\n", "line 2: block \"parallel\" is not in the block list",
          list);
  refused("setting its type lacks", "{\"format\": 2, \"wires\": [], \"blocks\": [\n  {\"id\": \"g\", \"block\": \"gain\",\n"
          "   \"settings\": {\n     \"drive\": 3}}]}\n", "line 4: \"gain\" has no setting \"drive\" (block \"g\")", list);
  refused("value outside its range", "{\"format\": 2, \"wires\": [], \"blocks\": [\n"
          "  {\"id\": \"s\", \"block\": \"tanh_saturator\",\n   \"settings\": {\"drive\": 25}}]}\n",
          "line 3: setting \"drive\" of \"s\" is 25, outside its range 1..20", list);
  refused("setting not a number", "{\"format\": 2, \"wires\": [], \"blocks\": [\n"
          "  {\"id\": \"s\", \"block\": \"tanh_saturator\", \"settings\": {\"drive\": \"hot\"}}]}\n",
          "line 2: setting \"drive\" of \"s\" must be a number", list);
  refused("bypass not true or false", "{\"format\": 2, \"wires\": [], \"blocks\": [\n"
          "  {\"id\": \"g\", \"block\": \"gain\",\n   \"bypass\": 1}]}\n",
          "line 3: \"bypass\" of \"g\" must be true or false", list);
  refused("a block called in", "{\"format\": 2, \"wires\": [], \"blocks\": [\n  {\"id\": \"in\", \"block\": \"gain\"}]}\n",
          "line 2: a block cannot be called \"in\": that is the graph's input", list);
  refused("a block called out", "{\"format\": 2, \"wires\": [], \"blocks\": [\n\n  {\"id\": \"out\", \"block\": \"gain\"}]}\n",
          "line 3: a block cannot be called \"out\": that is the graph's output", list);
  refused("a block id with a dot", "{\"format\": 2, \"wires\": [], \"blocks\": [\n  {\"id\": \"a.b\", \"block\": \"gain\"}]}\n",
          "line 2: block id \"a.b\" has a dot: a dot separates a block from its input", list);
  refused("an unknown port", graphWith("{\"from\": \"in\", \"to\": \"duck.side\"}"),
          "line 11: block \"duck\" has no input \"side\" (its inputs: in, key)", list);
  refused("a wire into in", graphWith("{\"from\": \"drive\", \"to\": \"in\"}"),
          "line 11: a wire cannot go into in: it is the graph's input", list);
  refused("a wire into in.sidechain", graphWith("{\"from\": \"drive\", \"to\": \"in.sidechain\"}"),
          "line 11: a wire cannot go into in.sidechain: it is the graph's input", list);
  refused("a wire out of out", graphWith("{\"from\": \"out\", \"to\": \"gain\"}"),
          "line 11: a wire cannot come out of out: it is the graph's output", list);
  refused("a wire twice", graphWith("{\"from\": \"drive\", \"to\": \"gain.in\"}"),
          "line 11: the wire drive" + kArrow + "gain.in is there already", list);
  refused("a wire from a missing block", graphWith("{\"from\": \"nowhere\", \"to\": \"out\"}"),
          "line 11: no block \"nowhere\"", list);
  refused("a wire to a missing block", graphWith("{\"from\": \"in\", \"to\": \"nowhere.in\"}"),
          "line 11: no block \"nowhere\"", list);
  refused("a loop", graphWith("{\"from\": \"duck\", \"to\": \"drive\"}"),
          "line 11: a loop: drive" + kArrow + "gain" + kArrow + "duck" + kArrow + "drive", list);
  refused("a block wired to itself", graphWith("{\"from\": \"gain\", \"to\": \"gain\"}"),
          "line 11: a loop: gain" + kArrow + "gain", list);
  refused("a wire with no to", graphWith("{\"from\": \"in\"}"), "line 11: each wire needs a \"to\" in quotes", list);
  // The graph the wire refusals are planted in is itself good.
  CHECK(gsdf::readChain(graphWith("{\"from\": \"in.sidechain\", \"to\": \"duck.key\"}"), list).ok);

  // The same checks on a model: chainFileProblem says what the reader would.
  {
    gsdf::ChainRead r = gsdf::readChain(graphWith("{\"from\": \"in.sidechain\", \"to\": \"duck.key\"}"), list);
    CHECK(r.ok && gsdf::chainFileProblem(r.file, list).empty());
    gsdf::ChainFile loop = r.file;
    loop.wires.push_back(gsdf::ChainWire{"duck", "drive"});
    CHECK(gsdf::chainFileProblem(loop, list) == "a loop: drive" + kArrow + "gain" + kArrow + "duck" + kArrow + "drive");
    gsdf::ChainFile reserved = r.file;
    reserved.blocks[1].id = "out";
    CHECK(gsdf::chainFileProblem(reserved, list) == "a block cannot be called \"out\": that is the graph's output");
    gsdf::ChainFile older = r.file;
    older.format = 1;
    CHECK(has(gsdf::chainFileProblem(older, list), "not the format this SDK writes (2)"));
  }

  // ---- Format 1: converted by the one walk. ----
  // The old GSDF Test current.gsdf: `out` is a name the graph keeps for itself, so it becomes out_2.
  {
    const gsdf::ChainRead r = gsdf::readChain(readAll(kFormat1 + "test_current.gsdf"), list);
    if (!r.ok) std::printf("FAIL test_current.gsdf: %s\n", r.error.c_str());
    const std::string want =
        "{\n"
        "  \"format\": 2,\n"
        "  \"blocks\": [\n"
        "    {\n"
        "      \"id\": \"drive\",\n"
        "      \"block\": \"tanh_saturator\",\n"
        "      \"settings\": {\n"
        "        \"drive\": 2\n"
        "      }\n"
        "    },\n"
        "    {\n"
        "      \"id\": \"mix\",\n"
        "      \"block\": \"dry_wet\",\n"
        "      \"settings\": {\n"
        "        \"mix\": 0\n"
        "      }\n"
        "    },\n"
        "    {\n"
        "      \"id\": \"out_2\",\n"
        "      \"block\": \"gain\",\n"
        "      \"settings\": {\n"
        "        \"gain\": 0\n"
        "      }\n"
        "    },\n"
        "    {\n"
        "      \"id\": \"duck\",\n"
        "      \"block\": \"ducker\",\n"
        "      \"settings\": {\n"
        "        \"amount\": 0,\n"
        "        \"attack\": 5,\n"
        "        \"release\": 120\n"
        "      }\n"
        "    }\n"
        "  ],\n"
        "  \"wires\": [\n"
        "    {\"from\": \"in\", \"to\": \"drive\"},\n"
        "    {\"from\": \"drive\", \"to\": \"mix.wet\"},\n"
        "    {\"from\": \"in\", \"to\": \"mix.dry\"},\n"
        "    {\"from\": \"mix\", \"to\": \"out_2\"},\n"
        "    {\"from\": \"out_2\", \"to\": \"duck\"},\n"
        "    {\"from\": \"in.sidechain\", \"to\": \"duck.key\"},\n"
        "    {\"from\": \"duck\", \"to\": \"out\"}\n"
        "  ]\n"
        "}\n";
    const std::string got = r.ok ? gsdf::chainText(r.file, list) : std::string();
    if (got != want) std::printf("FAIL test_current.gsdf converted to:\n%s\nwanted:\n%s", got.c_str(), want.c_str()), ++failures;
    CHECK(r.ok && r.file.format == 2 && r.renamed.size() == 1 && r.renamed.count("out") &&
          r.renamed.at("out") == "out_2");
    CHECK(r.ok && gsdf::chainFileProblem(r.file, list).empty());
  }
  // nested.gsdf, every shape format 1 holds: converts, writes as format 2, reads back equal.
  {
    const gsdf::ChainRead r = gsdf::readChain(readAll(kFormat1 + "nested.gsdf"), list);
    if (!r.ok) std::printf("FAIL nested.gsdf: %s\n", r.error.c_str());
    CHECK(r.ok && r.renamed.empty() && r.file.blocks.size() == 7 && r.file.wires.size() == 12);
    const std::string text = r.ok ? gsdf::chainText(r.file, list) : std::string();
    const gsdf::ChainRead back = gsdf::readChain(text, list);
    CHECK(back.ok && has(text, "\"format\": 2") && !has(text, "\"chain\"") && !has(text, "parallel"));
    CHECK(back.ok && sameFile(r.file, back.file) && gsdf::chainText(back.file, list) == text);
    // A wet chain's blocks before their dry_wet, in the walk's order.
    std::string order;
    for (const gsdf::ChainBlock& b : r.file.blocks) order += (order.empty() ? "" : " ") + b.id;
    CHECK(order == "hot inner_duck deep_gain deep outer trim duck");
    std::printf("  nested.gsdf converted:\n%s", text.c_str());
  }
  // Every format-1 fixture converts and its text reads back as the same graph.
  for (const char* name : {"test_current", "instrument_current", "apply_version", "nested"}) {
    const gsdf::ChainRead r = gsdf::readChain(readAll(kFormat1 + name + ".gsdf"), list);
    const gsdf::ChainRead back = gsdf::readChain(r.ok ? gsdf::chainText(r.file, list) : std::string(), list);
    if (!(r.ok && back.ok && sameFile(r.file, back.file))) std::printf("FAIL format1/%s.gsdf: %s\n", name, r.error.c_str()), ++failures;
  }
  // Ids the graph cannot hold become the first unused <id>_2, <id>_3... (a dot made a _ first); an empty wet chain
  // is X -> P.wet and X -> P.dry.
  {
    const std::string text =
        "{\"format\": 1, \"chain\": [\n"
        "  {\"id\": \"in\", \"block\": \"gain\"},\n"
        "  {\"id\": \"out\", \"block\": \"gain\"},\n"
        "  {\"id\": \"out_2\", \"block\": \"gain\"},\n"
        "  {\"id\": \"a.b\", \"block\": \"parallel\", \"settings\": {\"mix\": 25}, \"wet\": []}\n"
        "]}\n";
    const gsdf::ChainRead r = gsdf::readChain(text, list);
    CHECK(r.ok);
    std::string order, wires;
    for (const gsdf::ChainBlock& b : r.file.blocks) order += (order.empty() ? "" : " ") + b.id;
    for (const gsdf::ChainWire& w : r.file.wires) wires += (wires.empty() ? "" : ", ") + w.from + ">" + w.to;
    std::printf("  renamed: %s; wires %s\n", order.c_str(), wires.c_str());
    CHECK(order == "in_2 out_3 out_2 a_b_2");
    CHECK(wires == "in>in_2, in_2>out_3, out_3>out_2, out_2>a_b_2.wet, out_2>a_b_2.dry, a_b_2>out");
    CHECK(r.renamed.size() == 3 && r.renamed.at("in") == "in_2" && r.renamed.at("out") == "out_3" &&
          r.renamed.at("a.b") == "a_b_2");
    CHECK(r.ok && r.file.blocks[3].block == "dry_wet" && r.file.blocks[3].settings[0] == 25.0f);
  }
  // An empty format-1 chain is the input untouched: in -> out.
  {
    const gsdf::ChainRead r = gsdf::readChain("{\"format\": 1, \"chain\": []}", list);
    CHECK(r.ok && r.file.blocks.empty() && r.file.wires.size() == 1 && r.file.wires[0].from == "in" &&
          r.file.wires[0].to == "out");
  }
  // Format 1's own refusals stay: a wet chain on a gain, an unknown key, an id twice across a wet chain.
  refused("format 1, wet on a block that holds none", "{\"format\": 1, \"chain\": [\n  {\"id\": \"g\", \"block\": \"gain\",\n"
          "   \"wet\": []}]}\n", "line 3: block \"g\" (gain) holds no wet chain; remove \"wet\"", list);
  refused("format 1, unknown top key", "{\"format\": 1,\n \"blocks\": [],\n \"chain\": []}\n",
          "line 2: unknown key \"blocks\"; a format 1 .gsdf holds only \"format\" and \"chain\"", list);
  refused("format 1, id used twice", "{\"format\": 1, \"chain\": [\n  {\"id\": \"p\", \"block\": \"parallel\", \"wet\": [\n"
          "    {\"id\": \"g\", \"block\": \"gain\"}]},\n  {\"id\": \"g\", \"block\": \"gain\"}]}\n",
          "line 4: the id \"g\" is used twice (first on line 3); every id in the file is unique", list);
  refused("format 1, unknown block", "{\"format\": 1, \"chain\": [\n  {\"id\": \"m\", \"block\": \"nosuchblock\"}]}\n",
          "line 2: block \"nosuchblock\" is not in the block list", list);

  // ---- A write that fails leaves the old file byte-identical. ----
  const char* tmp = std::getenv("TMPDIR");
  std::string dirTemplate = std::string(tmp && tmp[0] ? tmp : "/tmp") + "/gsdf_chain_file_XXXXXX";
  const char* dir = mkdtemp(&dirTemplate[0]);
  CHECK(dir != nullptr);
  if (dir) {
    const std::string old = std::string(dir) + "/old.gsdf";
    const gsdf::ChainRead r = gsdf::readChain(test, list);
    std::string why;
    CHECK(gsdf::writeChainFile(old, r.file, list, &why));
    const std::string before = readAll(old);
    CHECK(before == gsdf::chainText(r.file, list));
    const gsdf::ChainRead back = gsdf::readChainFile(old, list);
    CHECK(back.ok && gsdf::chainText(back.file, list) == before);

    // Onto a path that is a folder: refused, the folder still a folder, the old file untouched.
    const std::string folder = std::string(dir) + "/folder.gsdf";
    CHECK(mkdir(folder.c_str(), 0755) == 0);
    gsdf::ChainRead other = gsdf::readChain(awkward, list);
    why.clear();
    const bool wrote = gsdf::writeChainFile(folder, other.file, list, &why);
    std::printf("  write onto a folder: %s (%s)\n", wrote ? "written" : "refused", why.c_str());
    CHECK(!wrote);
    struct stat st {};
    CHECK(stat(folder.c_str(), &st) == 0 && S_ISDIR(st.st_mode));
    // Under the old file as if it were a folder: refused, the old file byte-identical.
    why.clear();
    CHECK(!gsdf::writeChainFile(old + "/inside.gsdf", other.file, list, &why));
    CHECK(readAll(old) == before);
    // Reading a folder is refused with line 0.
    const gsdf::ChainRead fromFolder = gsdf::readChainFile(folder, list);
    std::printf("  read a folder: %s\n", fromFolder.error.c_str());
    CHECK(!fromFolder.ok && fromFolder.line == 0 && has(fromFolder.error, "folder"));
    // A graph the format cannot hold is refused before anything is written: a value out of range, a loop.
    gsdf::ChainFile broken = r.file;
    broken.blocks[2].settings[0] = 40.0f;  // gain row tops out at 12 dB
    why.clear();
    CHECK(!gsdf::writeChainFile(old, broken, list, &why) && has(why, "outside its range"));
    gsdf::ChainFile looped = r.file;
    looped.wires.push_back(gsdf::ChainWire{"duck", "mix.wet"});
    why.clear();
    CHECK(!gsdf::writeChainFile(old, looped, list, &why) && has(why, "a loop"));
    CHECK(readAll(old) == before);
    std::remove(old.c_str());
    rmdir(folder.c_str());
    rmdir(dir);
  }

  if (failures) {
    std::printf("chain_file: %d FAILED\n", failures);
    return 1;
  }
  std::printf("chain_file: all passed\n");
  return 0;
}
