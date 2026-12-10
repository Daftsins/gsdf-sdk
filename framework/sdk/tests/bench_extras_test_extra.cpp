// SPDX-License-Identifier: Apache-2.0
// A scratch extra for the real-time audit of the Bench's extras hook (rt_bench_extras, and bench_rt's "extras" mode):
// on every host block it writes a setting by block id (the first block's row 0, to its default), reads a tap on "in" and
// a tap on that block's output, and replaces the output with the tap's signal. Registered from a static initialiser the
// way a private Bench's extras are, unless GSDF_SCRATCH_EXTRAS_MANUAL is defined (a test that includes this file and
// registers it itself when its mode asks). Not bound to a window it has no taps, and writes setting row 0 of the
// block "probe": the id lookup, the tap reads and the output replacement all still run on every block.
//
// planAllocation() plants the break the audit must catch: a std::string built in afterGraph.
#include <gsdf/bench_extras.h>
#include <gsdf/blocks.h>
#include <gsdf/chain_file.h>

#include <atomic>
#include <cstring>
#include <string>

namespace scratch {

class ScratchBenchExtras final : public gsdf::BenchExtras {
public:
  float preferredHeight() const override { return 0.0f; }
  void attach(gsdf::gfx::Widget&, const gsdf::BenchView&) override {}
  void update(const gsdf::BenchView&) override {}
  void detach() override {}

  /** [main thread, before audio] What it does on every block follows the graph `host` has open: the first block's id
   *  and row 0's default, a tap on "in" and one on that block's output. */
  void bind(gsdf::BenchHost& host) {
    const gsdf::ChainFile& chain = host.chain();
    if (!chain.blocks.empty()) {
      const gsdf::ChainBlock& first = chain.blocks.front();
      blockId_ = first.id;
      for (const gsdf::BlockType* t : gsdf::blockList())
        if (first.block == t->id && t->numSettings > 0) rowDefault_ = t->settings[0].defaultValue;
    }
    inTap_ = host.addTap("in");
    blockTap_ = blockId_.empty() ? -1 : host.addTap(blockId_);
  }

  /** The planted break: afterGraph builds a std::string. */
  void planAllocation(bool on) { plant_ = on; }

  /** How many blocks the audio calls ran for, and how many of them read a tap (the "in" one) and wrote a setting. */
  unsigned long blocks() const { return blocks_.load(); }
  unsigned long tapReads() const { return tapReads_.load(); }
  unsigned long settingWrites() const { return writes_.load(); }

  void prepareAudio(double, int, int) override {}

  void beforeGraph(const gsdf::BenchAudio& a) override {
    // The input is the main bus as the host gave it; reading it costs nothing and proves it is there.
    sink_.store(a.input.getNumChannels() ? a.input.getChannelPointer(0)[0] : 0.0f, std::memory_order_relaxed);
  }

  void afterGraph(gsdf::BenchAudio& a) override {
    blocks_.fetch_add(1, std::memory_order_relaxed);
    if (a.setSetting(blockId_, 0, rowDefault_)) writes_.fetch_add(1, std::memory_order_relaxed);
    const float* in0 = a.tap(inTap_, 0);
    const float* blk0 = a.tap(blockTap_, 0);
    if (in0) tapReads_.fetch_add(1, std::memory_order_relaxed);
    const int ch = (int) a.output.getNumChannels();
    for (int c = 0; c < ch; ++c) {
      // The block's tap where it plays, else the input's: the host gets a tap's signal.
      const float* src = blk0 ? a.tap(blockTap_, c) : a.tap(inTap_, c);
      if (!src) continue;
      std::memcpy(a.output.getChannelPointer((size_t) c), src, (size_t) a.frames * sizeof(float));
    }
    if (plant_) {
      std::string s(100, 'x');  // longer than a small string holds: a heap allocation
      asm volatile("" : : "r"(s.data()) : "memory");  // so the compiler may not drop it
    }
  }

private:
  std::string blockId_ = "probe";
  float rowDefault_ = 0.0f;
  int inTap_ = -1, blockTap_ = -1;
  bool plant_ = false;
  std::atomic<unsigned long> blocks_{0}, tapReads_{0}, writes_{0};
  std::atomic<float> sink_{0.0f};
};

}  // namespace scratch

#ifndef GSDF_SCRATCH_EXTRAS_MANUAL
namespace {
scratch::ScratchBenchExtras g_extras;  // lives for the whole process, as extras must
const bool g_registered = gsdf::registerBenchExtras(g_extras);
}  // namespace
#endif
