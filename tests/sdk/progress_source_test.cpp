// A ProgressBar on an atomic source shows where a writer on another thread got to, however the threads were scheduled.
// sdk_tests' check read `while (progress() < 1) tick()`, so when the writer finished all its stores before the loop
// first looked (a busy machine allows it), no tick ran and "0 ticks that moved" failed a correct bar (2026-12-11; a
// blanket ctest retry had hidden it). Here the writer finishes first, every run: one tick must still show the end.
#include <gsdf/gfx/containers.h>
#include <atomic>
#include <cstdio>
#include <thread>

int main() {
  std::atomic<double> shared{0.0};
  gsdf::gfx::ProgressBar bar;
  bar.setSource(shared);
  std::thread writer([&shared] { for (int i = 1; i <= 2000; ++i) shared.store((double) i / 2000.0); });
  writer.join();                       // the order that failed: every store done before the bar is read
  int moved = 0;
  do { if (bar.tick()) ++moved; } while (bar.progress() < 1.0);
  if (bar.progress() != 1.0 || moved < 1) { std::printf("FAIL progress %.2f, %d ticks moved\n", bar.progress(), moved); return 1; }
  if (bar.tick()) { std::printf("FAIL a tick with nothing new still reports a change\n"); return 1; }
  return 0;
}
