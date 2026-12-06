// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: the .gsdf chain file: a chain of blocks from the block list, as a text file a person can read and diff.
//
//   {
//     "format": 1,
//     "chain": [
//       {"id": "mix", "block": "parallel", "settings": {"mix": 0}, "wet": [
//         {"id": "drive", "block": "tanh_saturator", "settings": {"drive": 2}}]},
//       {"id": "out", "block": "gain", "settings": {"gain": 0}}
//     ]
//   }
//
// The file is the chain only: each block's id (unique in the whole file), its type from the block list
// (<gsdf/blocks.h>), its settings by row id, and for a type that holds one (a parallel) its wet chain, which may hold
// any block, a parallel too. Never controls, an editor or notes. Comments (// and /* */) are accepted when read and
// not kept on save. A missing setting takes its row's default. A broken file is refused with the line of the
// offending value and what is wrong with it.
//
// Written back as plain JSON, 2-space indent, keys in a fixed order, settings in row order, each number the shortest
// text that reads back as the same float, so read -> write -> read is bit-exact. Main thread only: it allocates and
// opens files. Header-only, no platform headers.
#pragma once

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
#include <string>
#include <vector>

namespace gsdf {

/** The newest .gsdf format this SDK reads and the one it writes. */
constexpr int kChainFormat = 1;

/** One block of a chain: its id (unique in the file), its type id, its settings (one per row of its type, in row
 *  order) and, for a type that holds one, its wet chain. */
struct ChainBlock {
  std::string id, block;
  std::vector<float> settings;
  std::vector<ChainBlock> wet;
};

/** A whole .gsdf: its format and its chain, first block first. */
struct ChainFile {
  int format = kChainFormat;
  std::vector<ChainBlock> chain;
};

/** What readChain made of a text: `file` when ok; otherwise the 1-based line of the offending value (0 when the
 *  file could not be read at all) and `error`, "line N: <what is wrong>". */
struct ChainRead {
  bool ok = false;
  int line = 0;
  std::string error;
  ChainFile file;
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

class Reader {
public:
  Reader(const CommentedJson& doc, const std::vector<const BlockType*>& list) : doc_(doc), list_(list) {}

  bool run(ChainFile& out) {
    const JsonValue& root = doc_.root;
    if (!root.isObject()) return fail("", "a .gsdf is one { } holding \"format\" and \"chain\"");
    for (const auto& m : root.members())
      if (m.first != "format" && m.first != "chain")
        return fail(step(m.first), "unknown key \"" + m.first + "\"; a .gsdf holds only \"format\" and \"chain\"");
    if (!root.has("format")) return fail("", "no \"format\"; a .gsdf starts with \"format\": " + std::to_string(kChainFormat));
    const JsonValue& f = root["format"];
    if (!f.isNumber() || f.asNumber() != std::floor(f.asNumber()) || f.asNumber() < 1.0)
      return fail("/format", "\"format\" must be a whole number from 1");
    if (f.asNumber() > (double) kChainFormat)
      return fail("/format", "format " + number((float) f.asNumber()) + " is newer than this Bench reads (" +
                                 std::to_string(kChainFormat) + ")");
    out.format = (int) f.asNumber();
    if (!root.has("chain")) return fail("", "no \"chain\"; a .gsdf holds \"chain\": [ its blocks ]");
    return list(root["chain"], "/chain", "\"chain\"", out.chain);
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

  bool list(const JsonValue& v, const std::string& path, const std::string& what, std::vector<ChainBlock>& out) {
    if (!v.isArray()) return fail(path, what + " must be a [ ] of blocks");
    for (size_t i = 0; i < v.size(); ++i) {
      ChainBlock b;
      if (!block(v.at(i), path + "/" + std::to_string(i), b)) return false;
      out.push_back(std::move(b));
    }
    return true;
  }

  bool block(const JsonValue& v, const std::string& path, ChainBlock& out) {
    if (!v.isObject()) return fail(path, "each block is a { } with \"id\", \"block\" and \"settings\"");
    for (const auto& m : v.members())
      if (m.first != "id" && m.first != "block" && m.first != "settings" && m.first != "wet")
        return fail(path + step(m.first), "unknown key \"" + m.first +
                                              "\"; a block holds only \"id\", \"block\", \"settings\" and \"wet\"");
    const JsonValue& id = v["id"];
    if (!id.isString() || id.asString().empty())
      return fail(v.has("id") ? path + "/id" : path, "each block needs an \"id\", a name in quotes");
    out.id = id.asString();
    auto seen = ids_.find(out.id);
    if (seen != ids_.end())
      return fail(path + "/id", "the id \"" + out.id + "\" is used twice (first on line " +
                                    std::to_string(lineAt(seen->second)) + "); every id in the file is unique");
    ids_[out.id] = path + "/id";
    const JsonValue& type = v["block"];
    if (!type.isString()) return fail(v.has("block") ? path + "/block" : path, "block \"" + out.id +
                                      "\" needs a \"block\", the type's id in quotes");
    out.block = type.asString();
    const BlockType* t = findType(list_, out.block);
    if (!t) return fail(path + "/block", "block \"" + out.block + "\" is not in this Bench's block list");
    out.settings.resize((size_t) t->numSettings);
    for (int r = 0; r < t->numSettings; ++r) out.settings[(size_t) r] = t->settings[r].defaultValue;
    if (v.has("settings")) {
      const JsonValue& s = v["settings"];
      if (!s.isObject()) return fail(path + "/settings", "\"settings\" of \"" + out.id + "\" must be a { } of numbers");
      for (const auto& m : s.members()) {
        const std::string at = path + "/settings" + step(m.first);
        int row = -1;
        for (int r = 0; r < t->numSettings; ++r)
          if (m.first == t->settings[r].id) row = r;
        if (row < 0)
          return fail(at, "\"" + out.block + "\" has no setting \"" + m.first + "\" (block \"" + out.id + "\")");
        if (!m.second.isNumber())
          return fail(at, "setting \"" + m.first + "\" of \"" + out.id + "\" must be a number");
        const ParamInfo& p = t->settings[row];
        const float x = (float) m.second.asNumber();
        if (!(x >= p.minValue && x <= p.maxValue))
          return fail(at, "setting \"" + m.first + "\" of \"" + out.id + "\" is " +
                              number((float) m.second.asNumber()) + ", outside its range " + number(p.minValue) +
                              ".." + number(p.maxValue));
        out.settings[(size_t) row] = x;
      }
    }
    if (v.has("wet")) {
      if (!t->holdsWetChain)
        return fail(path + "/wet", "block \"" + out.id + "\" (" + out.block + ") holds no wet chain; remove \"wet\"");
      if (!list(v["wet"], path + "/wet", "\"wet\" of \"" + out.id + "\"", out.wet)) return false;
    }
    return true;
  }
};

inline void write(std::string& o, const std::vector<ChainBlock>& chain, const std::vector<const BlockType*>& list,
                  int depth) {
  const std::string in(2 * (size_t) depth, ' '), in1(2 * (size_t) (depth + 1), ' '),
      in2(2 * (size_t) (depth + 2), ' ');
  if (chain.empty()) {
    o += "[]";
    return;
  }
  o += "[\n";
  for (size_t i = 0; i < chain.size(); ++i) {
    const ChainBlock& b = chain[i];
    const BlockType* t = findType(list, b.block);
    o += in1 + "{\n";
    o += in2 + "\"id\": " + quoted(b.id) + ",\n";
    o += in2 + "\"block\": " + quoted(b.block) + ",\n";
    o += in2 + "\"settings\": ";
    const int rows = t ? std::min(t->numSettings, (int) b.settings.size()) : 0;
    if (rows == 0) {
      o += "{}";
    } else {
      o += "{\n";
      for (int r = 0; r < rows; ++r) {
        o += in2 + "  " + quoted(t->settings[r].id) + ": " + number(b.settings[(size_t) r]);
        o += r + 1 < rows ? ",\n" : "\n";
      }
      o += in2 + "}";
    }
    if (t && t->holdsWetChain) {
      o += ",\n" + in2 + "\"wet\": ";
      write(o, b.wet, list, depth + 2);
    }
    o += "\n" + in1 + "}";
    o += i + 1 < chain.size() ? ",\n" : "\n";
  }
  o += in + "]";
}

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

/** The chain in `text`, judged against the block types of `list` (blockList()). Refused, with the line of the
 *  offending value: text that is not JSON (the reader's own words), no format, a format newer than kChainFormat, a
 *  block type not in `list` (named), a setting its type lacks (named), a value outside its row's range (setting,
 *  value and range named), an id used twice anywhere in the file (named), a "wet" on a type that holds none, a
 *  chain that is not a [ ], an unknown key. */
inline ChainRead readChain(const std::string& text, const std::vector<const BlockType*>& list) {
  ChainRead r;
  const CommentedJson doc = parseCommentedJson(text);
  if (!doc.ok) {
    r.line = doc.errorLine;
    r.error = doc.error;
    return r;
  }
  detail::chainfile::Reader reader(doc, list);
  if (!reader.run(r.file)) {
    r.line = reader.line;
    r.error = reader.error;
    r.file = ChainFile();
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

/** Empty when `file` is a chain readChain would accept from its text: the current format, every type in `list`,
 *  one setting per row of its type and each inside its row, a wet chain only on a type that holds one, every id
 *  non-empty and used once. Otherwise the first problem, naming the block. */
inline std::string chainFileProblem(const ChainFile& file, const std::vector<const BlockType*>& list) {
  if (file.format != kChainFormat)
    return "format " + std::to_string(file.format) + " is not the format this SDK writes (" +
           std::to_string(kChainFormat) + ")";
  std::vector<std::string> ids;
  struct Walk {
    const std::vector<const BlockType*>& list;
    std::vector<std::string>& ids;
    std::string run(const std::vector<ChainBlock>& chain) {
      for (const ChainBlock& b : chain) {
        if (b.id.empty()) return "a block with no id";
        for (const std::string& s : ids)
          if (s == b.id) return "the id \"" + b.id + "\" is used twice";
        ids.push_back(b.id);
        const BlockType* t = detail::chainfile::findType(list, b.block);
        if (!t) return "block \"" + b.block + "\" is not in this Bench's block list";
        if ((int) b.settings.size() != t->numSettings)
          return "block \"" + b.id + "\" has " + std::to_string(b.settings.size()) + " settings, its type \"" +
                 b.block + "\" has " + std::to_string(t->numSettings);
        for (int r = 0; r < t->numSettings; ++r) {
          const float x = b.settings[(size_t) r];
          if (!(x >= t->settings[r].minValue && x <= t->settings[r].maxValue))
            return "setting \"" + std::string(t->settings[r].id) + "\" of \"" + b.id + "\" is " +
                   detail::chainfile::number(x) + ", outside its range " +
                   detail::chainfile::number(t->settings[r].minValue) + ".." +
                   detail::chainfile::number(t->settings[r].maxValue);
        }
        if (!b.wet.empty() && !t->holdsWetChain) return "block \"" + b.id + "\" (" + b.block + ") holds no wet chain";
        const std::string inner = run(b.wet);
        if (!inner.empty()) return inner;
      }
      return std::string();
    }
  } walk{list, ids};
  return walk.run(file.chain);
}

/** `file` as .gsdf text: plain JSON, 2-space indent, keys in the order format, chain / id, block, settings, wet,
 *  settings in row order, each number the shortest of %.1g..%.9g that reads back as the same float, and a trailing
 *  newline. "wet" is written for a type that holds a wet chain only. Meant for a file chainFileProblem accepts. */
inline std::string chainText(const ChainFile& file, const std::vector<const BlockType*>& list) {
  std::string o = "{\n  \"format\": " + std::to_string(file.format) + ",\n  \"chain\": ";
  detail::chainfile::write(o, file.chain, list, 1);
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
