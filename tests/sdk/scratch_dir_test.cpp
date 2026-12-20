// SPDX-License-Identifier: Apache-2.0
// makeScratchDir: every call claims a new, empty folder, also from many threads at once.
#include <gsdf/testing/scratch_dir.h>

#include <cstdio>
#include <filesystem>
#include <set>
#include <string>
#include <thread>
#include <vector>

int main(int argc, char** argv) {
  namespace fs = std::filesystem;
  if (argc > 1 && std::string(argv[1]) == "child") {  // make one folder, print it, exit normally
    std::printf("%s\n", gsdf::testing::makeScratchDir("gsdf_scratch_child_").string().c_str());
    return 0;
  }
  {
    std::string cmd = std::string("\"") + argv[0] + "\" child";
    FILE* f = popen(cmd.c_str(), "r");
    char buf[4096] = {0};
    if (!f || !fgets(buf, sizeof buf, f)) { std::printf("FAIL child did not run\n"); return 1; }
    pclose(f);
    std::string made(buf);
    while (!made.empty() && (made.back() == '\n' || made.back() == '\r')) made.pop_back();
    if (made.empty() || fs::exists(made)) { std::printf("FAIL folder left after exit: %s\n", made.c_str()); return 1; }
  }
  int failures = 0;
  constexpr int kThreads = 8, kEach = 50;
  std::vector<std::vector<fs::path>> got(kThreads);
  std::vector<std::thread> ts;
  for (int t = 0; t < kThreads; ++t)
    ts.emplace_back([&, t] {
      for (int i = 0; i < kEach; ++i) got[t].push_back(gsdf::testing::makeScratchDir("gsdf_scratch_test_"));
    });
  for (auto& t : ts) t.join();
  std::set<fs::path> all;
  for (auto& v : got)
    for (auto& p : v) {
      if (!fs::is_directory(p) || !fs::is_empty(p)) { std::printf("FAIL not a new empty folder: %s\n", p.string().c_str()); ++failures; }
      if (p.filename().string().rfind("gsdf_scratch_test_", 0) != 0) { std::printf("FAIL prefix: %s\n", p.string().c_str()); ++failures; }
      all.insert(p);
    }
  if ((int) all.size() != kThreads * kEach) { std::printf("FAIL %zu distinct of %d\n", all.size(), kThreads * kEach); ++failures; }
  // Exit removes every folder made: check it from a child copy of this test.
  if (failures == 0) std::printf("ok\n");
  return failures == 0 ? 0 : 1;
}
