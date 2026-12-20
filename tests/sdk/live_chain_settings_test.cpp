// LiveChain::setSetting and the carry at a swap (<gsdf/block_chain.h>): a setting written from the processing loop
// reaches the playing chain; a chain swapped in starts at the settings the old one had (same block id and type at the
// same index), so automation is not lost at the swap; an observer set on the LiveChain hears the chain that plays.
// A chain installed with Handoff::OwnSettings (a state jump) keeps its own settings, and while it crosses over the
// chain going out keeps the state it had: every sample of the crossover is (1 - g) old + g new, the linear 10 ms
// crossover between two settled levels, even with the new value written from the processing loop in that block.
#include <gsdf/block_chain.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

namespace {

// a then b, and b then a: the same two blocks added in the same order, wired in two orders.
gsdf::ChainFile fileOf(bool aFirst, float dbA = 0.0f) {
  gsdf::ChainFile f;
  f.blocks.push_back({"a", "gain", {dbA}, false});
  f.blocks.push_back({"b", "gain", {0.0f}, false});
  if (aFirst) f.wires = {{"in", "a"}, {"a", "b"}, {"b", "out"}};
  else f.wires = {{"in", "b"}, {"b", "a"}, {"a", "out"}};
  return f;
}

struct Counter : gsdf::BlockGraphObserver {
  int a = 0, b = 0;
  void blockOutput(int node, const gsdf::AudioBlock<float>&, bool) override { (node == 0 ? a : b)++; }
};

constexpr int kBlock = 480;  // 10 ms at 48 kHz: LiveChain's own fade

// Runs one block of 0.5 DC through `live`; the last sample of channel 0 (every sample in `all`, when given).
float runBlock(gsdf::LiveChain& live, bool setA = false, float dbA = 0.0f, std::vector<float>* all = nullptr) {
  std::vector<float> l(kBlock, 0.5f), r(kBlock, 0.5f);
  float* p[2] = {l.data(), r.data()};
  gsdf::AudioBlock<float> io(p, 2, kBlock);
  if (setA) live.setSetting(0, 0, dbA);
  live.process(io, nullptr, false);
  if (all) *all = l;
  return l.back();
}

}  // namespace

int main() {
  const std::vector<const gsdf::BlockType*> list = gsdf::blockList();
  gsdf::ProcessSpec spec;
  spec.sampleRate = 48000.0;
  spec.maximumBlockSize = kBlock;
  spec.numChannels = 2;
  const float want = 0.5f * (float) std::pow(10.0, -12.0 / 20.0);

  gsdf::LiveChain live;
  Counter counter;
  live.setObserver(&counter);
  std::string why;
  live.install(gsdf::BlockChain::build(fileOf(true), list, &why));
  live.prepare(spec);

  // Automation from the processing loop: a goes to -12 dB; after its 10 ms ramp the level is 0.5 * 10^(-12/20).
  runBlock(live, true, -12.0f);
  float y = runBlock(live);
  CHECK(std::fabs(y - want) < 1e-6f);
  CHECK(counter.a > 0 && counter.b > 0);  // the observer hears the playing chain

  // A node or row the chain does not have.
  CHECK(!live.setSetting(5, 0, 0.0f));
  CHECK(!live.setSetting(0, 3, 0.0f));

  // Swap in the other order; a carries -12 over, so the level holds (the row default would read 0.5).
  live.install(gsdf::BlockChain::build(fileOf(false), list, &why));
  runBlock(live);  // takes it, crossover starts
  runBlock(live);  // crossover done (480 samples after the first slice)
  y = runBlock(live);
  if (std::fabs(y - want) >= 1e-6f) std::printf("level after swap %g, wanted %g\n", (double) y, (double) want);
  CHECK(std::fabs(y - want) < 1e-6f);

  // The observer now hears the new chain: counts keep growing after the swap.
  const int before = counter.a;
  runBlock(live);
  CHECK(counter.a > before);

  // setSetting reaches the chain that now plays.
  runBlock(live, true, 0.0f);
  y = runBlock(live);
  CHECK(std::fabs(y - 0.5f) < 1e-6f);

  // A state jump: a playing at 0 dB, a chain built with a at -12 installed with OwnSettings, and -12 written from the
  // processing loop in the same block (a host's new parameter values arriving with it). The setting reaches the new
  // chain only (taken first, as it waits), the old one plays on at 0 dB: sample k of the 480-sample crossover is
  // (1 - g) 0.5 + g want, g = (k + 1) / 480, exactly the crossover's own arithmetic. Carried or written to both, the
  // old chain would ramp down with it and the crossover would sit below that line.
  // The same with nothing written in that block (the new values not there yet): the new chain is not handed the
  // old one's 0 dB, it keeps its own -12.
  for (const bool writeInBlock : {true, false}) {
    gsdf::LiveChain jump;
    jump.install(gsdf::BlockChain::build(fileOf(true), list, &why));
    jump.prepare(spec);
    runBlock(jump);
    jump.install(gsdf::BlockChain::build(fileOf(true, -12.0f), list, &why), gsdf::LiveChain::Handoff::OwnSettings);
    std::vector<float> fade;
    runBlock(jump, writeInBlock, -12.0f, &fade);
    double worst = 0.0;
    for (int k = 0; k < kBlock; ++k) {
      const float g = (float) (k + 1) / (float) kBlock;
      const float expect = (1.0f - g) * 0.5f + g * want;
      worst = std::max(worst, (double) std::fabs(fade[(size_t) k] - expect));
    }
    if (worst >= 1e-6)
      std::printf("state jump crossover (written in its block: %d) %.3e off the line between the two levels\n",
                  (int) writeInBlock, worst);
    CHECK(worst < 1e-6);
    // After it, the new chain's own level, and setSetting reaches it as the playing chain.
    CHECK(std::fabs(runBlock(jump) - want) < 1e-6f);
    runBlock(jump, true, 0.0f);
    CHECK(std::fabs(runBlock(jump) - 0.5f) < 1e-6f);
  }

  if (failures) return 1;
  std::printf("live_chain_settings: ok\n");
  return 0;
}
