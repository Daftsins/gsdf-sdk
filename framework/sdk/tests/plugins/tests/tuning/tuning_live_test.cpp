// A tuning value written to the plugin's tuning file while it renders is heard with no rebuild, and a change
// sounds like a smoothed move, not a click (plan 03-02, REQ-60). GSDF Test goes through the shared in-process CLAP
// host with the dev reader compiled in (tests.cmake defines GSDF_TUNING_FILE).
//
//   tuning_live <thresholds.json> change           expect: every case passes
//   tuning_live <thresholds.json> click_selftest   a planted 1-sample step: must report FAIL ... click (rule 8)
//
// Three renders per case: U "unchanged" (no file), N "new from the start" (the new values in the file before the
// plugin opens), C "changed" (no file, then the new values written at the block that starts at or after 0.5 s).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <gsdf/testing/clap_test_host.h>
#include "../thresholds_read.h"
#include "../helpers/render_blocks.h"
#include "../helpers/duck_burst.h"
#include "../helpers/click_rule.h"
#include "tuning_live_common.h"

using gsdf::testing::ClapTestHost;
using gsdf::testing::ParamEvent;
using gsdftest::StereoOut;
using gsdftest::Vec;

namespace {

int g_fail = 0;
void fail(const std::string& what) {
  ++g_fail;
  if (g_fail <= 30) std::printf("FAIL %s\n", what.c_str());
}

// GSDF Test's rows: 0 gain dB, 1 mix %, 2 drive x, 3 duck % (plugin.cpp kParamTable). Gain 0 and mix 0 are the
// defaults; drive 2 the default; duck 60 is deep enough to hear the times (render/tests.cmake's `moved` case).
constexpr double kParams[4] = {0.0, 0.0, 2.0, 60.0};
// The change: attack 5 -> 20 ms, release 120 -> 400 ms, inside both rows' ranges (plugin.cpp kTuning).
const std::string kNewValues = tuninglive::valuesText(20.0, 400.0);
// REQ-58's budget for a change to be heard is 500 ms; the wait for the reader's word is twice that.
constexpr std::chrono::milliseconds kWaitLoaded{1000};
const double kChangeAtS = 0.5, kRenderS = 1.5;

struct Render {
  StereoOut out;
  size_t at = 0;
  std::string error;
};

// Renders the input (both channels) with the burst key through GSDF Test. `startText`: the file's content before the
// plugin opens (null = no file). `writeText`: written, and waited for, before the block that starts at `at`.
Render render(double rate, uint32_t block, const Vec& x, const Vec& key, const std::string* startText,
              const std::string* writeText) {
  Render res;
  tuninglive::resetFolder();
  if (startText && !tuninglive::writeValues(*startText)) { res.error = "cannot write the tuning file"; return res; }
  res.at = (size_t) std::ceil(kChangeAtS * rate / block) * block;
  ClapTestHost h;
  if (!h.open() || !h.activate(rate, 1, block) || !h.startProcessing()) { res.error = "cannot open the plugin"; return res; }
  Vec bl(block), br(block), kl(block), kr(block), ol(block), orr(block);
  float* in[2] = {bl.data(), br.data()};
  const float* k[2] = {kl.data(), kr.data()};
  float* out[2] = {ol.data(), orr.data()};
  res.out.l.assign(x.size(), 0.0f);
  res.out.r.assign(x.size(), 0.0f);
  ParamEvent first[4];
  for (uint32_t i = 0; i < 4; ++i) first[i] = {0, i, kParams[i]};
  for (size_t pos = 0; pos < x.size(); pos += block) {
    const uint32_t n = (uint32_t) std::min<size_t>(block, x.size() - pos);
    std::copy(x.begin() + (long) pos, x.begin() + (long) (pos + n), bl.begin());
    std::copy(x.begin() + (long) pos, x.begin() + (long) (pos + n), br.begin());
    std::copy(key.begin() + (long) pos, key.begin() + (long) (pos + n), kl.begin());
    std::copy(key.begin() + (long) pos, key.begin() + (long) (pos + n), kr.begin());
    if (writeText && pos == res.at) {
      std::string seen;
      if (!tuninglive::writeValues(*writeText) || !tuninglive::waitLoaded(*writeText, kWaitLoaded, &seen)) {
        res.error = "the reader never said it loaded the new values; its status is: " + (seen.empty() ? "(none)" : seen);
        h.stopProcessing();
        h.close();
        return res;
      }
    }
    if (!h.process(in, out, 2, n, pos == 0 ? first : nullptr, pos == 0 ? 4 : 0, k, 2)) { res.error = "process failed"; return res; }
    std::copy(ol.begin(), ol.begin() + n, res.out.l.begin() + (long) pos);
    std::copy(orr.begin(), orr.begin() + n, res.out.r.begin() + (long) pos);
  }
  h.stopProcessing();
  h.close();
  res.out.ok = true;
  return res;
}

// True when both channels are bit for bit equal over [0, upTo).
bool identicalBefore(const StereoOut& a, const StereoOut& b, size_t upTo) {
  return std::memcmp(a.l.data(), b.l.data(), upTo * sizeof(float)) == 0 &&
         std::memcmp(a.r.data(), b.r.data(), upTo * sizeof(float)) == 0;
}

int changeMode(const gsdf::JsonValue& th, bool selftest) {
  const double eps = gsdftest::threshold(th, "float_rel_eps");
  // 5 time constants of the glide (kTuningSmoothMs, <gsdf/tuning.h>): a one-pole glide is 99 % done there.
  const double windowS = 5.0 * gsdf::kTuningSmoothMs * 0.001;
  const auto rates = gsdftest::thresholdList(th, "rates_hz"), blocks = gsdftest::thresholdList(th, "block_sizes"),
             levels = gsdftest::thresholdList(th, "levels_dbfs");
  int cases = 0;
  for (size_t ri = 0; ri < (selftest ? 1 : rates.size()); ++ri)
    for (size_t bi = 0; bi < (selftest ? 1 : blocks.size()); ++bi)
      for (size_t li = 0; li < (selftest ? 1 : levels.size()); ++li) {
        const double rate = rates[ri], level = levels[li];
        const uint32_t block = (uint32_t) blocks[bi];
        const size_t total = (size_t) std::llround(kRenderS * rate);
        const Vec x = gsdftest::tone(total, gsdftest::threshold(th, "tone_hz"), rate, gsdftest::dbToLin(level));
        const Vec key = gsdftest::burstKey(total, rate, gsdftest::threshold(th, "tone_hz"));
        const std::string t = std::to_string((int) rate) + " Hz, block " + std::to_string(block) + ", " + std::to_string((int) level) + " dBFS";
        const Render U = render(rate, block, x, key, nullptr, nullptr);
        const Render N = render(rate, block, x, key, &kNewValues, nullptr);
        Render C = render(rate, block, x, key, nullptr, &kNewValues);
        if (!U.out.ok || !N.out.ok || !C.out.ok) {
          fail(t + ": " + (!U.out.ok ? U.error : !N.out.ok ? N.error : C.error));
          continue;
        }
        const size_t at = C.at, end = std::min(total, at + (size_t) std::llround(windowS * rate));
        if (selftest) {
          // The shape of an unsmoothed level jump: half the window's peak, from the change frame on.
          double peak = 0;
          for (size_t i = at; i < end; ++i) peak = std::max({peak, (double) std::fabs(C.out.l[i]), (double) std::fabs(C.out.r[i])});
          for (size_t i = at; i < total; ++i) { C.out.l[i] += (float) (0.5 * peak); C.out.r[i] += (float) (0.5 * peak); }
        }
        const double heard = gsdftest::relDiff(C.out, U.out, at);
        const double sc = gsdftest::maxStep(C.out, at, end);
        const double su = gsdftest::maxStep(U.out, at, end), sn = gsdftest::maxStep(N.out, at, end);
        const bool before = identicalBefore(C.out, U.out, at);
        std::printf("%s: heard relDiff=%.3e maxStep C=%.6f U=%.6f N=%.6f\n", t.c_str(), heard, sc, su, sn);
        bool ok = true;
        auto bad = [&](const std::string& why) { ok = false; fail(t + ": " + why); };
        if (!(heard > eps)) bad("not heard: the output after the change differs from the unchanged render by only " + std::to_string(heard));
        if (!(sc <= std::max(su, sn) * (1.0 + eps)))
          bad("click: the largest step in the 50 ms after the change, " + std::to_string(sc) + ", is larger than the unchanged render's " +
              std::to_string(su) + " and the new-from-the-start render's " + std::to_string(sn));
        if (!before) bad("the first 0.5 s differs from the unchanged render: something moved before the write");
        if (!gsdftest::finite(C.out) || !gsdftest::finite(N.out)) bad("a NaN or Inf in a render");
        if (ok) std::printf("ok %s\n", t.c_str());
        ++cases;
      }
  std::printf("%d cases\n", cases);
  return g_fail ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc < 3) { std::fprintf(stderr, "usage: tuning_live thresholds.json change|click_selftest\n"); return 2; }
  const gsdf::JsonValue th = gsdftest::loadThresholds(argv[1]);
  const std::string mode = argv[2];
  int rc;
  if (mode == "change") rc = changeMode(th, false);
  else if (mode == "click_selftest") rc = changeMode(th, true);
  else { std::fprintf(stderr, "unknown mode\n"); return 2; }
  std::printf("%s %s (%d failures)\n", mode.c_str(), rc ? "FAILED" : "PASSED", g_fail);
  return rc;
}
