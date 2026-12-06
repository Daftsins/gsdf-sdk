// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: the .gsdf file: a graph of blocks from the block list, as a text file a person can read and diff.
//
//   {
//     "format": 2,
//     "blocks": [
//       {"id": "drive", "block": "tanh_saturator", "settings": {"drive": 2}},
//       {"id": "mix", "block": "dry_wet", "settings": {"mix": 0}},
//       {"id": "gain", "block": "gain", "settings": {"gain": 0}, "bypass": true},
//       {"id": "duck", "block": "ducker", "settings": {"amount": 0, "attack": 5, "release": 120}}
//     ],
//     "wires": [
//       {"from": "in", "to": "drive"},
//       {"from": "drive", "to": "mix.wet"},
//       {"from": "in", "to": "mix.dry"},
//       {"from": "mix", "to": "gain"},
//       {"from": "gain", "to": "duck"},
//       {"from": "in.sidechain", "to": "duck.key"},
//       {"from": "duck", "to": "out"}
//     ]
//   }
//
// The file is the graph only (gsdf::BlockGraph, <gsdf/block_graph.h>): each block's id (unique, never "in" or "out",
// no dot), its type from the block list (<gsdf/blocks.h>), its settings by row id, and "bypass": true when it is
// bypassed (absent: false); then the wires in order, which is the order they are summed in where they meet. A wire
// comes from "in", "in.sidechain" or a block's id (its output) and goes to "<id>" (the block's first input),
// "<id>.<port>" or "out". Never controls, an editor or notes. Comments (// and /* */) are accepted when read and not
// kept on save. A missing setting takes its row's default. A broken file is refused with the line of the offending
// value and what is wrong with it; a refused wire in the words of graphWireProblem, the one place they are made.
//
// Format 1 (every file saved before SDK 2.5.0) held a chain: "chain": [blocks], a "parallel" holding a "wet" chain.
// It is still read, and turned into the same graph by one walk: each block wired from the one before it (the first
// from `in`), a keyed block's key wired from `in.sidechain`, the last wired to `out`; a parallel P fed by X becomes
// X -> its wet chain -> P.wet and X -> P.dry, P a dry_wet with P's mix (an empty wet chain: X -> P.wet). Blocks are
// listed in walk order, a wet chain's blocks before their dry_wet. An id the graph cannot hold ("in", "out", or one
// with a dot) becomes the first unused of <id>_2, <id>_3... (a dot made a _ first); ChainRead::renamed says which.
// It sounds bit for bit as format 1 did and is written back as format 2.
//
// Written back as plain JSON, 2-space indent, keys in a fixed order, settings in row order, each number the shortest
// text that reads back as the same float, so read -> write -> read is bit-exact. Main thread only: it allocates and
// opens files. Header-only, no platform headers.
#pragma once

#include <gsdf/block_graph.h>
#include <gsdf/blocks.h>
#include <gsdf/json.h>
#include <gsdf/number_text.h>
#include <gsdf/path_io.h>
#include <gsdf/user_settings.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace gsdf {

/** The newest .gsdf format this SDK reads and the one it writes. */
constexpr int kChainFormat = 2;

/** One block of a graph: its id (unique in the file), its type id, its settings (one per row of its type, in row
 *  order) and whether it is bypassed. */
struct ChainBlock {
  std::string id, block;
  std::vector<float> settings;
  bool bypass = false;
};

/** One wire: `from` is "in", "in.sidechain" or a block id; `to` "<id>", "<id>.<port>" or "out", as written. */
struct ChainWire {
  std::string from, to;
};

/** A whole .gsdf: its format, its blocks in file order and its wires in order (the sum order). */
struct ChainFile {
  int format = kChainFormat;
  std::vector<ChainBlock> blocks;
  std::vector<ChainWire> wires;
};

/** What readChain made of a text: `file` when ok; otherwise the 1-based line of the offending value (0 when the
 *  file could not be read at all) and `error`, "line N: <what is wrong>". A format-1 text comes back as its format-2
 *  graph, with `renamed` holding each block id the conversion changed (old -> new). */
struct ChainRead {
  bool ok = false;
  int line = 0;
  std::string error;
  ChainFile file;
  std::map<std::string, std::string> renamed;
};

namespace detail {
namespace chainfile {

inline const BlockType* findType(const std::vector<const BlockType*>& list, const std::string& id) {
  for (const BlockType* t : list)
    if (t && t->id && id == t->id) return t;
  return nullptr;
}

// A whole number as an integer, as JsonValue writes one (json.h writeNumber), so 120 is "120" and not %.2g's
// "1.2e+02"; any other value as the shortest of %.1g..%.9g that reads back as the same float: 9 significant digits
// always round-trip a binary32 (IEEE 754-2008 5.12.2), so the loop always ends.
inline std::string number(float v) {
  constexpr int kFloatRoundTripDigits = 9;  // IEEE 754-2008 5.12.2: binary32 needs 9 significant decimal digits
  // Below 2^24 every whole float is exact as an integer and the integer text is never longer than its %g form.
  constexpr float kWholeLimit = 16777216.0f;  // 2^24, binary32's 24-bit significand (IEEE 754-2008 3.6)
  char buf[48];
  if (v == std::floor(v) && std::fabs(v) < kWholeLimit && !(v == 0.0f && std::signbit(v))) {
    std::snprintf(buf, sizeof(buf), "%lld", (long long) v);
    return buf;
  }
  for (int digits = 1; digits <= kFloatRoundTripDigits; ++digits) {
    char fmt[8];
    std::snprintf(fmt, sizeof(fmt), "%%.%dg", digits);
    numtext::format(buf, sizeof(buf), (double) v, fmt);
    double back = 0.0;
    const size_t len = std::strlen(buf);
    if (numtext::parse(buf, len, &back) == len && (float) back == v) break;
  }
  return buf;
}

inline std::string quoted(const std::string& s) { return JsonValue(s).toString(); }

// A key as one step of a JSON pointer (RFC 6901: ~ as ~0, / as ~1), the form CommentedJson::lineOf is keyed by.
inline std::string step(const std::string& key) {
  std::string r = "/";
  for (char c : key) {
    if (c == '~') r += "~0";
    else if (c == '/') r += "~1";
    else r += c;
  }
  return r;
}

// Format 1's parallel: the type a format-1 file names, which becomes a dry_wet (whose row is the parallel's).
inline const char* v1ParallelName() { return "parallel"; }
inline const char* dryWetName() { return blocks::DryWet::kId; }

// `to` in the form the writer writes it: "<id>" for a port named "in", "<id>.<port>" for any other, "out". A `to`
// naming no block or port is left as it is (chainFileProblem refuses it).
inline std::string canonicalTo(const std::vector<GraphBlockRef>& refs, const std::string& to) {
  int b = -1, p = -1;
  const std::string sink = detail::blockgraph::sinkOf(refs, to, &b, &p);
  if (sink.empty() || b < 0) return sink.empty() ? to : sink;
  const std::vector<const char*> ports = inputsOf(*refs[(size_t) b].type);
  if (std::strcmp(ports[(size_t) p], "in") == 0) return refs[(size_t) b].id;
  return sink;
}

inline std::vector<GraphBlockRef> refsOf(const std::vector<ChainBlock>& blocks,
                                         const std::vector<const BlockType*>& list) {
  std::vector<GraphBlockRef> refs;
  refs.reserve(blocks.size());
  for (const ChainBlock& b : blocks) refs.push_back(GraphBlockRef{b.id, findType(list, b.block)});
  return refs;
}

// A format-1 block as read, before the conversion.
struct V1Block {
  std::string id, block;
  std::vector<float> settings;
  std::vector<V1Block> wet;
};

class Reader {
public:
  Reader(const CommentedJson& doc, const std::vector<const BlockType*>& list) : doc_(doc), list_(list) {}

  bool run(ChainFile& out, std::map<std::string, std::string>& renamed) {
    const JsonValue& root = doc_.root;
    if (!root.isObject())
      return fail("", "a .gsdf is one { } holding \"format\", \"blocks\" and \"wires\"");
    if (!root.has("format")) return fail("", "no \"format\"; a .gsdf starts with \"format\": " + std::to_string(kChainFormat));
    const JsonValue& f = root["format"];
    if (!f.isNumber() || f.asNumber() != std::floor(f.asNumber()) || f.asNumber() < 1.0)
      return fail("/format", "\"format\" must be a whole number from 1");
    if (f.asNumber() > (double) kChainFormat)
      return fail("/format", "format " + number((float) f.asNumber()) + " is newer than this Bench reads (" +
                                 std::to_string(kChainFormat) + ")");
    if (f.asNumber() == 1.0) return runV1(out, renamed);
    for (const auto& m : root.members())
      if (m.first != "format" && m.first != "blocks" && m.first != "wires")
        return fail(step(m.first), "unknown key \"" + m.first + "\"; a .gsdf holds only \"format\", \"blocks\" and \"wires\"");
    out.format = kChainFormat;
    if (!root.has("blocks")) return fail("", "no \"blocks\"; a .gsdf holds \"blocks\": [ its blocks ]");
    if (!root.has("wires")) return fail("", "no \"wires\"; a .gsdf holds \"wires\": [ its wires ]");
    const JsonValue& bs = root["blocks"];
    if (!bs.isArray()) return fail("/blocks", "\"blocks\" must be a [ ] of blocks");
    for (size_t i = 0; i < bs.size(); ++i) {
      ChainBlock b;
      if (!block(bs.at(i), "/blocks/" + std::to_string(i), b)) return false;
      out.blocks.push_back(std::move(b));
    }
    const std::vector<GraphBlockRef> refs = refsOf(out.blocks, list_);
    const JsonValue& ws = root["wires"];
    if (!ws.isArray()) return fail("/wires", "\"wires\" must be a [ ] of wires");
    std::vector<GraphWire> stored;
    for (size_t i = 0; i < ws.size(); ++i) {
      const std::string path = "/wires/" + std::to_string(i);
      const JsonValue& w = ws.at(i);
      if (!w.isObject()) return fail(path, "each wire is a { } with \"from\" and \"to\"");
      for (const auto& m : w.members())
        if (m.first != "from" && m.first != "to")
          return fail(path + step(m.first), "unknown key \"" + m.first + "\"; a wire holds only \"from\" and \"to\"");
      if (!w["from"].isString()) return fail(w.has("from") ? path + "/from" : path, "each wire needs a \"from\" in quotes");
      if (!w["to"].isString()) return fail(w.has("to") ? path + "/to" : path, "each wire needs a \"to\" in quotes");
      ChainWire cw{w["from"].asString(), w["to"].asString()};
      std::string sink;
      const std::string why = graphWireProblem(refs, stored, cw.from, cw.to, &sink);
      if (!why.empty()) return fail(path, why);
      stored.push_back(GraphWire{cw.from, sink});
      out.wires.push_back(std::move(cw));
    }
    return true;
  }

  int line = 0;
  std::string error;

private:
  const CommentedJson& doc_;
  const std::vector<const BlockType*>& list_;
  std::map<std::string, std::string> ids_;  // id -> its path, for the second use

  int lineAt(const std::string& path) const {
    auto it = doc_.lineOf.find(path);
    return it == doc_.lineOf.end() ? 1 : it->second;
  }
  bool fail(const std::string& path, const std::string& words) {
    line = lineAt(path);
    error = "line " + std::to_string(line) + ": " + words;
    return false;
  }

  // The id at `path`/id: present, a string, not used before (anywhere in the file).
  bool id(const JsonValue& v, const std::string& path, std::string& out) {
    const JsonValue& id = v["id"];
    if (!id.isString() || id.asString().empty())
      return fail(v.has("id") ? path + "/id" : path, "each block needs an \"id\", a name in quotes");
    out = id.asString();
    auto seen = ids_.find(out);
    if (seen != ids_.end())
      return fail(path + "/id", "the id \"" + out + "\" is used twice (first on line " +
                                    std::to_string(lineAt(seen->second)) + "); every id in the file is unique");
    ids_[out] = path + "/id";
    return true;
  }

  // The settings of block `blockId` of type `t` at `path`, each row its default unless the file names it.
  bool settings(const JsonValue& v, const std::string& path, const BlockType& t, const std::string& typeName,
                const std::string& blockId, std::vector<float>& out) {
    out.resize((size_t) t.numSettings);
    for (int r = 0; r < t.numSettings; ++r) out[(size_t) r] = t.settings[r].defaultValue;
    if (!v.has("settings")) return true;
    const JsonValue& s = v["settings"];
    if (!s.isObject()) return fail(path + "/settings", "\"settings\" of \"" + blockId + "\" must be a { } of numbers");
    for (const auto& m : s.members()) {
      const std::string at = path + "/settings" + step(m.first);
      int row = -1;
      for (int r = 0; r < t.numSettings; ++r)
        if (m.first == t.settings[r].id) row = r;
      if (row < 0) return fail(at, "\"" + typeName + "\" has no setting \"" + m.first + "\" (block \"" + blockId + "\")");
      if (!m.second.isNumber()) return fail(at, "setting \"" + m.first + "\" of \"" + blockId + "\" must be a number");
      const ParamInfo& p = t.settings[row];
      const float x = (float) m.second.asNumber();
      if (!(x >= p.minValue && x <= p.maxValue))
        return fail(at, "setting \"" + m.first + "\" of \"" + blockId + "\" is " + number((float) m.second.asNumber()) +
                            ", outside its range " + number(p.minValue) + ".." + number(p.maxValue));
      out[(size_t) row] = x;
    }
    return true;
  }

  bool block(const JsonValue& v, const std::string& path, ChainBlock& out) {
    if (!v.isObject()) return fail(path, "each block is a { } with \"id\", \"block\" and \"settings\"");
    for (const auto& m : v.members())
      if (m.first != "id" && m.first != "block" && m.first != "settings" && m.first != "bypass")
        return fail(path + step(m.first), "unknown key \"" + m.first +
                                              "\"; a block holds only \"id\", \"block\", \"settings\" and \"bypass\"");
    if (!id(v, path, out.id)) return false;
    const std::string reserved = graphBlockIdProblem({}, out.id);
    if (!reserved.empty()) return fail(path + "/id", reserved);
    const JsonValue& type = v["block"];
    if (!type.isString()) return fail(v.has("block") ? path + "/block" : path, "block \"" + out.id +
                                      "\" needs a \"block\", the type's id in quotes");
    out.block = type.asString();
    const BlockType* t = findType(list_, out.block);
    if (!t) return fail(path + "/block", "block \"" + out.block + "\" is not in this Bench's block list");
    if (!settings(v, path, *t, out.block, out.id, out.settings)) return false;
    if (v.has("bypass")) {
      if (!v["bypass"].isBool()) return fail(path + "/bypass", "\"bypass\" of \"" + out.id + "\" must be true or false");
      out.bypass = v["bypass"].asBool();
    }
    return true;
  }

  // ---- Format 1: the chain read as it always was, then the one walk that makes it a graph. ----

  bool runV1(ChainFile& out, std::map<std::string, std::string>& renamed) {
    const JsonValue& root = doc_.root;
    for (const auto& m : root.members())
      if (m.first != "format" && m.first != "chain")
        return fail(step(m.first), "unknown key \"" + m.first + "\"; a format 1 .gsdf holds only \"format\" and \"chain\"");
    if (!root.has("chain")) return fail("", "no \"chain\"; a format 1 .gsdf holds \"chain\": [ its blocks ]");
    std::vector<V1Block> chain;
    if (!listV1(root["chain"], "/chain", "\"chain\"", chain)) return false;
    const BlockType* dryWet = findType(list_, dryWetName());
    if (!dryWet && usesParallel(chain))
      return fail("", "block \"" + std::string(dryWetName()) + "\" is not in this Bench's block list; a format 1 "
                      "parallel becomes one");
    Convert c{list_, out, renamed, {}};
    for (const auto& kv : ids_) c.used.insert(kv.first);
    out.format = kChainFormat;
    const std::string last = c.walk(chain, "in");
    out.wires.push_back(ChainWire{last, "out"});
    return true;
  }

  static bool usesParallel(const std::vector<V1Block>& chain) {
    for (const V1Block& b : chain)
      if (b.block == v1ParallelName() || usesParallel(b.wet)) return true;
    return false;
  }

  bool listV1(const JsonValue& v, const std::string& path, const std::string& what, std::vector<V1Block>& out) {
    if (!v.isArray()) return fail(path, what + " must be a [ ] of blocks");
    for (size_t i = 0; i < v.size(); ++i) {
      V1Block b;
      if (!blockV1(v.at(i), path + "/" + std::to_string(i), b)) return false;
      out.push_back(std::move(b));
    }
    return true;
  }

  bool blockV1(const JsonValue& v, const std::string& path, V1Block& out) {
    if (!v.isObject()) return fail(path, "each block is a { } with \"id\", \"block\" and \"settings\"");
    for (const auto& m : v.members())
      if (m.first != "id" && m.first != "block" && m.first != "settings" && m.first != "wet")
        return fail(path + step(m.first), "unknown key \"" + m.first +
                                              "\"; a block holds only \"id\", \"block\", \"settings\" and \"wet\"");
    if (!id(v, path, out.id)) return false;
    const JsonValue& type = v["block"];
    if (!type.isString()) return fail(v.has("block") ? path + "/block" : path, "block \"" + out.id +
                                      "\" needs a \"block\", the type's id in quotes");
    out.block = type.asString();
    const bool parallel = out.block == v1ParallelName();
    // A format-1 parallel's row is the dry_wet's (blocks.h: the same id, range and default).
    const BlockType* t = parallel ? &detail::blockTypeOf<blocks::DryWet>() : findType(list_, out.block);
    if (!t) return fail(path + "/block", "block \"" + out.block + "\" is not in this Bench's block list");
    if (!settings(v, path, *t, out.block, out.id, out.settings)) return false;
    if (v.has("wet")) {
      if (!parallel)
        return fail(path + "/wet", "block \"" + out.id + "\" (" + out.block + ") holds no wet chain; remove \"wet\"");
      if (!listV1(v["wet"], path + "/wet", "\"wet\" of \"" + out.id + "\"", out.wet)) return false;
    }
    return true;
  }

  struct Convert {
    const std::vector<const BlockType*>& list;
    ChainFile& out;
    std::map<std::string, std::string>& renamed;
    std::set<std::string> used;  // every id of the file and every new one

    // The id the graph holds `id` as: itself, or (for "in", "out" or one with a dot) the first unused <id>_2, ...
    std::string rename(const std::string& id) {
      if (graphBlockIdProblem({}, id).empty()) return id;
      std::string base = id;
      for (char& ch : base)
        if (ch == '.') ch = '_';
      std::string next;
      for (int k = 2;; ++k) {
        next = base + "_" + std::to_string(k);
        if (!used.count(next)) break;
      }
      used.insert(next);
      renamed[id] = next;
      return next;
    }

    // Each block of `chain` fed by `src` in turn; returns what the last one was (or `src` for an empty chain).
    std::string walk(const std::vector<V1Block>& chain, std::string src) {
      for (const V1Block& b : chain) {
        if (b.block == v1ParallelName()) {
          const std::string wetEnd = walk(b.wet, src);
          const std::string id = rename(b.id);
          out.blocks.push_back(ChainBlock{id, dryWetName(), b.settings, false});
          out.wires.push_back(ChainWire{wetEnd, id + ".wet"});
          out.wires.push_back(ChainWire{src, id + ".dry"});
          src = id;
          continue;
        }
        const BlockType* t = findType(list, b.block);
        const std::string id = rename(b.id);
        out.blocks.push_back(ChainBlock{id, b.block, b.settings, false});
        const std::vector<const char*> ports = inputsOf(*t);
        out.wires.push_back(ChainWire{src, std::strcmp(ports[0], "in") == 0 ? id : id + "." + ports[0]});
        if (t->keyed)
          for (const char* p : ports)
            if (std::strcmp(p, "key") == 0) out.wires.push_back(ChainWire{"in.sidechain", id + ".key"});
        src = id;
      }
      return src;
    }
  };
};

inline bool readText(const std::string& path, std::string& out, std::string& why) {
  if (pathio::isDirectoryAt(path.c_str())) {
    why = "it is a folder, not a file";
    return false;
  }
  std::FILE* f = pathio::open(path.c_str(), "rb");
  if (!f) {
    why = "the file could not be opened";
    return false;
  }
  char chunk[8192];
  size_t got = 0;
  bool ok = true;
  out.clear();
  while ((got = std::fread(chunk, 1, sizeof(chunk), f)) > 0) {
    out.append(chunk, got);
    // A chain file is small by construction: the same cap as a settings file (user_settings.h).
    if (out.size() > kMaxUserSettingsBytes) {
      why = "the file is larger than any chain";
      ok = false;
      break;
    }
  }
  if (ok && std::ferror(f)) {
    why = "the file could not be read";
    ok = false;
  }
  std::fclose(f);
  return ok;
}

}  // namespace chainfile
}  // namespace detail

/** The graph in `text`, judged against the block types of `list` (blockList()). Refused, with the line of the
 *  offending value: text that is not JSON (the reader's own words), no format or a bad one, a format newer than
 *  kChainFormat, an unknown key, a block type not in `list` (named), a setting its type lacks (named), a value
 *  outside its row's range (setting, value and range named), an id used twice (named), an id the graph reserves
 *  ("in", "out", one with a dot), a "bypass" that is not true or false; and any wire graphWireProblem refuses, in its
 *  words: an unknown port, a wire into `in` or out of `out`, a wire twice, a wire naming a missing block, a loop
 *  naming its blocks. A format-1 text is read as it always was and converted (see the top of this file). */
inline ChainRead readChain(const std::string& text, const std::vector<const BlockType*>& list) {
  ChainRead r;
  const CommentedJson doc = parseCommentedJson(text);
  if (!doc.ok) {
    r.line = doc.errorLine;
    r.error = doc.error;
    return r;
  }
  detail::chainfile::Reader reader(doc, list);
  if (!reader.run(r.file, r.renamed)) {
    r.line = reader.line;
    r.error = reader.error;
    r.file = ChainFile();
    r.renamed.clear();
    return r;
  }
  r.ok = true;
  return r;
}

/** readChain on the file at `path` (UTF-8). A file that cannot be read is refused with line 0. */
inline ChainRead readChainFile(const std::string& path, const std::vector<const BlockType*>& list) {
  std::string text, why;
  if (!detail::chainfile::readText(path, text, why)) {
    ChainRead r;
    r.error = "line 0: " + why;
    return r;
  }
  return readChain(text, list);
}

/** Empty when `file` is a graph readChain would accept from its text: the current format, every type in `list`, one
 *  setting per row of its type and each inside its row, every id non-empty, used once and not one the graph
 *  reserves, every wire one graphWireProblem accepts in order. Otherwise the first problem, naming the block or in
 *  graphWireProblem's words. */
inline std::string chainFileProblem(const ChainFile& file, const std::vector<const BlockType*>& list) {
  if (file.format != kChainFormat)
    return "format " + std::to_string(file.format) + " is not the format this SDK writes (" +
           std::to_string(kChainFormat) + ")";
  std::vector<GraphBlockRef> refs;
  for (const ChainBlock& b : file.blocks) {
    if (b.id.empty()) return "a block with no id";
    for (const GraphBlockRef& s : refs)
      if (s.id == b.id) return "the id \"" + b.id + "\" is used twice";
    const std::string reserved = graphBlockIdProblem({}, b.id);
    if (!reserved.empty()) return reserved;
    const BlockType* t = detail::chainfile::findType(list, b.block);
    if (!t) return "block \"" + b.block + "\" is not in this Bench's block list";
    if ((int) b.settings.size() != t->numSettings)
      return "block \"" + b.id + "\" has " + std::to_string(b.settings.size()) + " settings, its type \"" + b.block +
             "\" has " + std::to_string(t->numSettings);
    for (int r = 0; r < t->numSettings; ++r) {
      const float x = b.settings[(size_t) r];
      if (!(x >= t->settings[r].minValue && x <= t->settings[r].maxValue))
        return "setting \"" + std::string(t->settings[r].id) + "\" of \"" + b.id + "\" is " +
               detail::chainfile::number(x) + ", outside its range " +
               detail::chainfile::number(t->settings[r].minValue) + ".." +
               detail::chainfile::number(t->settings[r].maxValue);
    }
    refs.push_back(GraphBlockRef{b.id, t});
  }
  std::vector<GraphWire> stored;
  for (const ChainWire& w : file.wires) {
    std::string sink;
    const std::string why = graphWireProblem(refs, stored, w.from, w.to, &sink);
    if (!why.empty()) return why;
    stored.push_back(GraphWire{w.from, sink});
  }
  return std::string();
}

/** The graph `g` as a file: its blocks in add order, each setting as its slot holds it now, its bypasses, its wires
 *  in order with each `to` as chainText writes it. What a graph built in code would be saved as. */
inline ChainFile chainFileOf(const BlockGraph& g) {
  ChainFile f;
  for (int i = 0; i < g.numBlocks(); ++i) {
    ChainBlock b;
    b.id = g.id(i);
    b.block = g.type(i).id;
    for (int r = 0; r < g.type(i).numSettings; ++r) b.settings.push_back(g.setting(i, r));
    b.bypass = g.bypassed(i);
    f.blocks.push_back(std::move(b));
  }
  for (const GraphWire& w : g.wires()) f.wires.push_back(ChainWire{w.from, detail::chainfile::canonicalTo(g.blocks(), w.to)});
  return f;
}

/** `file` as .gsdf text: plain JSON, 2-space indent, keys in the order format, blocks, wires / id, block, settings,
 *  bypass (written only when true), settings in row order, each number the shortest of %.1g..%.9g that reads back as
 *  the same float, one wire per line as {"from", "to"} with `to` as "<id>" for a port named "in", "<id>.<port>" for
 *  any other, or "out"; and a trailing newline. Meant for a file chainFileProblem accepts. */
inline std::string chainText(const ChainFile& file, const std::vector<const BlockType*>& list) {
  namespace cf = detail::chainfile;
  std::string o = "{\n  \"format\": " + std::to_string(file.format) + ",\n  \"blocks\": ";
  if (file.blocks.empty()) {
    o += "[]";
  } else {
    o += "[\n";
    for (size_t i = 0; i < file.blocks.size(); ++i) {
      const ChainBlock& b = file.blocks[i];
      const BlockType* t = cf::findType(list, b.block);
      o += "    {\n";
      o += "      \"id\": " + cf::quoted(b.id) + ",\n";
      o += "      \"block\": " + cf::quoted(b.block) + ",\n";
      o += "      \"settings\": ";
      const int rows = t ? std::min(t->numSettings, (int) b.settings.size()) : 0;
      if (rows == 0) {
        o += "{}";
      } else {
        o += "{\n";
        for (int r = 0; r < rows; ++r) {
          o += "        " + cf::quoted(t->settings[r].id) + ": " + cf::number(b.settings[(size_t) r]);
          o += r + 1 < rows ? ",\n" : "\n";
        }
        o += "      }";
      }
      if (b.bypass) o += ",\n      \"bypass\": true";
      o += "\n    }";
      o += i + 1 < file.blocks.size() ? ",\n" : "\n";
    }
    o += "  ]";
  }
  o += ",\n  \"wires\": ";
  if (file.wires.empty()) {
    o += "[]";
  } else {
    const std::vector<GraphBlockRef> refs = cf::refsOf(file.blocks, list);
    o += "[\n";
    for (size_t i = 0; i < file.wires.size(); ++i) {
      const ChainWire& w = file.wires[i];
      o += "    {\"from\": " + cf::quoted(w.from) + ", \"to\": " + cf::quoted(cf::canonicalTo(refs, w.to)) + "}";
      o += i + 1 < file.wires.size() ? ",\n" : "\n";
    }
    o += "  ]";
  }
  o += "\n}\n";
  return o;
}

/** Writes `file` to `path` (UTF-8) as chainText, atomically (detail::writeFileAtomically: a temporary and a rename,
 *  so a failed write leaves the old file whole). False with the reason in `why` for a file chainFileProblem refuses
 *  or a write that fails. */
inline bool writeChainFile(const std::string& path, const ChainFile& file, const std::vector<const BlockType*>& list,
                           std::string* why = nullptr) {
  const std::string problem = chainFileProblem(file, list);
  if (!problem.empty()) {
    if (why) *why = problem;
    return false;
  }
  const std::string text = chainText(file, list);
  if (!detail::writeFileAtomically(path, std::vector<uint8_t>(text.begin(), text.end()))) {
    if (why) *why = "the file could not be written";
    return false;
  }
  return true;
}

}  // namespace gsdf
