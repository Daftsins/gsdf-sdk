// Reads tests/thresholds.json with the SDK's JSON reader (gsdf::JsonValue), through accessors that
// refuse a missing name. Why they exist: JsonValue::asNumber silently returns 0 for a missing key,
// and a silent 0 threshold could make a check pass or fail for nothing. So one checked accessor is
// shared, not one copy per test. Shared file: no platform headers.
#pragma once

#include <gsdf/json.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace gsdftest {

inline gsdf::JsonValue loadThresholds(const std::string& path) {
  std::ifstream f(path);
  std::stringstream ss;
  ss << f.rdbuf();
  if (ss.str().empty()) { std::fprintf(stderr, "cannot read thresholds %s\n", path.c_str()); std::exit(2); }
  std::string error;
  gsdf::JsonValue v = gsdf::JsonValue::parse(ss.str(), &error);
  if (!error.empty()) { std::fprintf(stderr, "cannot parse thresholds %s: %s\n", path.c_str(), error.c_str()); std::exit(2); }
  return v;
}

// The list at th[name]["value"]; a lone number is a list of one. A missing name or another kind exits 2.
inline std::vector<double> thresholdList(const gsdf::JsonValue& th, const char* name) {
  const gsdf::JsonValue& v = th[name]["value"];
  std::vector<double> out;
  if (v.isNumber()) out.push_back(v.asNumber());
  else if (v.isArray() && v.size() > 0) {
    for (size_t i = 0; i < v.size(); ++i) {
      if (!v.at(i).isNumber()) { out.clear(); break; }
      out.push_back(v.at(i).asNumber());
    }
  }
  if (out.empty()) { std::fprintf(stderr, "no threshold %s\n", name); std::exit(2); }
  return out;
}

inline double threshold(const gsdf::JsonValue& th, const char* name) { return thresholdList(th, name).at(0); }

}  // namespace gsdftest
