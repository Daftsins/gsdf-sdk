// gsdf::PageFeeds (<gsdf/page_feed.h>): every refusal of add(); a writer thread publishing frames of 1024 floats, frame
// k filled with the value k, while the main thread reads: every frame read is whole, serials only grow, and the last
// read after the writer stops is the last frame published.
#include <gsdf/page_feed.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <limits>
#include <thread>
#include <vector>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

int main() {
  using gsdf::PageFeeds;
  {
    PageFeeds f;
    CHECK(f.add("level", 1) == 0);
    CHECK(f.add("", 4) == -1);                              // empty name
    CHECK(f.add(nullptr, 4) == -1);
    CHECK(f.add("level", 4) == -1);                         // duplicate
    CHECK(f.add("Level", 4) == -1);                         // capital
    CHECK(f.add("a b", 4) == -1);                           // space
    CHECK(f.add("a/b", 4) == -1);
    CHECK(f.add("caf\xC3\xA9", 4) == -1);                   // non-ASCII
    CHECK(f.add("ok.name_1-x", 4) == 1);                    // the allowed set
    CHECK(f.add("zero", 0) == -1);
    CHECK(f.add("neg", -3) == -1);
    CHECK(f.add("big", PageFeeds::kMaxFloats + 1) == -1);
    CHECK(f.add("max", PageFeeds::kMaxFloats) == 2);
    for (int i = 3; i < PageFeeds::kMaxFeeds; ++i) CHECK(f.add(("f" + std::to_string(i)).c_str(), 2) == i);
    CHECK(f.add("one-too-many", 2) == -1);                  // the 33rd
    CHECK(f.count() == PageFeeds::kMaxFeeds);
    CHECK(f.find("max") == 2 && f.find("nope") == -1);
    CHECK(std::string(f.name(1)) == "ok.name_1-x" && f.size(2) == PageFeeds::kMaxFloats);
  }
  {
    // Nothing published: nothing to read. Non-finite values read as 0. A frame read again keeps its serial.
    PageFeeds f;
    f.add("a", 3);
    float out[3];
    uint64_t serial = 0;
    CHECK(!f.latest(0, out, &serial));
    CHECK(!f.latest(5, out, &serial));
    const float inf = std::numeric_limits<float>::infinity(), nan = std::numeric_limits<float>::quiet_NaN();
    const float frame[3] = {inf, nan, 2.5f};
    f.publish(0, frame);
    CHECK(f.latest(0, out, &serial));
    CHECK(out[0] == 0.0f && out[1] == 0.0f && out[2] == 2.5f && serial == 1);
    uint64_t again = 0;
    CHECK(f.latest(0, out, &again) && again == 1 && out[2] == 2.5f);
  }
  {
    constexpr int kSize = 1024;
    constexpr int kFrames = 200000;
    PageFeeds f;
    const int feed = f.add("torn", kSize);
    std::atomic<bool> done{false};
    std::thread writer([&] {
      std::vector<float> frame((size_t) kSize);
      for (int k = 0; k < kFrames; ++k) {
        for (float& v : frame) v = (float) k;
        f.publish(feed, frame.data());
      }
      done.store(true, std::memory_order_release);
    });
    std::vector<float> out((size_t) kSize);
    uint64_t last = 0, serial = 0;
    long reads = 0, torn = 0, backwards = 0;
    bool finished = false;
    while (!finished) {
      finished = done.load(std::memory_order_acquire);  // read before the last look, so the last look sees the end
      if (!f.latest(feed, out.data(), &serial)) continue;
      ++reads;
      for (int i = 1; i < kSize; ++i)
        if (out[(size_t) i] != out[0]) { ++torn; break; }
      if (serial < last) ++backwards;
      // Frame k is the (k + 1)-th published: its value is its serial minus one.
      if (out[0] != (float) (serial - 1)) ++torn;
      last = serial;
    }
    writer.join();
    CHECK(f.latest(feed, out.data(), &serial));
    if (torn) std::printf("torn frames: %ld of %ld reads\n", torn, reads);
    CHECK(torn == 0);
    CHECK(backwards == 0);
    CHECK(reads > 0);
    CHECK(serial == (uint64_t) kFrames && out[0] == (float) (kFrames - 1));
  }
  if (failures) return 1;
  std::printf("page_feed: ok\n");
  return 0;
}
