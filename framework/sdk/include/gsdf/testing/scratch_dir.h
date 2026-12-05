// SPDX-License-Identifier: Apache-2.0
// A scratch folder for a test that no other process can be handed, even when two copies of the
// same test start in the same second (ctest -j runs a native and an x86_64 copy side by side).
// A name built from the clock alone is shared by both copies, and the first to finish removes the
// folder under the other. Here the folder is claimed with create_directory, which succeeds for
// exactly one caller, under a name that also carries the process id and a random part. Every
// folder made here is removed when the process exits normally, so runs leave nothing behind.
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace gsdf::testing {

namespace detail {
struct ScratchRegistry {
  std::mutex m;
  std::vector<std::filesystem::path> made;
};
inline ScratchRegistry& scratchRegistry() {
  static ScratchRegistry r;  // constructed before the atexit below is registered, so it outlives it
  return r;
}
inline void removeScratchDirs() {
  auto& r = scratchRegistry();
  std::lock_guard<std::mutex> lock(r.m);
  for (auto& p : r.made) {
    std::error_code ec;
    std::filesystem::remove_all(p, ec);
  }
  r.made.clear();
}
inline void rememberScratchDir(const std::filesystem::path& p) {
  auto& r = scratchRegistry();
  std::lock_guard<std::mutex> lock(r.m);
  if (r.made.empty()) {
    static const bool once = (std::atexit(removeScratchDirs), true);
    (void) once;
  }
  r.made.push_back(p);
}
}  // namespace detail

// Creates and returns a new, empty folder under the system temp folder whose name starts with
// `prefix`. Throws std::runtime_error if none could be claimed. Removed at normal process exit.
inline std::filesystem::path makeScratchDir(const std::string& prefix) {
  namespace fs = std::filesystem;
#if defined(_WIN32)
  const long pid = (long) _getpid();
#else
  const long pid = (long) getpid();
#endif
  static std::atomic<unsigned> counter{0};
  std::random_device rd;
  const fs::path base = fs::temp_directory_path();
  for (int attempt = 0; attempt < 100; ++attempt) {
    const std::uint64_t r = ((std::uint64_t) rd() << 32) ^ rd() ^ counter.fetch_add(1);
    const fs::path p = base / (prefix + std::to_string(pid) + "_" + std::to_string(r));
    std::error_code ec;
    if (fs::create_directory(p, ec)) {  // true only for the one caller that created it
      detail::rememberScratchDir(p);
      return p;
    }
  }
  throw std::runtime_error("makeScratchDir: could not claim a folder for " + prefix);
}

}  // namespace gsdf::testing
