// The DSP the GSDF test plugins play, as SDK classes (ducker.h, tanh_saturator.h, instruments.h and
// GainT::setFaderDecibels in shaping.h). Their sound is proven bit-for-bit by the reference recordings
// in tests/plugins/; this checks the contracts a plugin maker relies on. Exit 0 = pass.
#include <gsdf/ducker.h>
#include <gsdf/instruments.h>
#include <gsdf/tanh_saturator.h>

#include <cmath>
#include <cstdio>
#include <vector>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

static gsdf::ProcessSpec spec48() {
  gsdf::ProcessSpec s{};
  s.sampleRate = 48000.0;
  s.maximumBlockSize = 512;
  s.numChannels = 2;
  return s;
}

static std::vector<float> tone(size_t n, float amp) {
  std::vector<float> x(n);
  for (size_t i = 0; i < n; ++i) x[i] = amp * (float) std::sin(2.0 * 3.14159265358979 * 997.0 * (double) i / 48000.0);
  return x;
}

static bool finiteAndLoud(const std::vector<float>& l, const std::vector<float>& r) {
  float pk = 0.0f;
  for (size_t i = 0; i < l.size(); ++i) {
    if (!std::isfinite(l[i]) || !std::isfinite(r[i])) return false;
    pk = std::fmax(pk, std::fmax(std::fabs(l[i]), std::fabs(r[i])));
  }
  return pk > 1e-4f;
}

int main() {
  // The saturator reports 28 samples in both qualities (2x padded up to the 8x).
  CHECK(gsdf::OversampledTanhSaturator::latencySamples() == 28);

  // A ducker at amount 0 with a full-scale key leaves the tone bit-identical.
  {
    gsdf::SidechainDucker d;
    gsdf::SidechainDucker::Settings st;
    st.amountPercent = 0.0f;
    d.prepare(spec48(), st);
    const size_t n = 4800;
    std::vector<float> l = tone(n, 0.5f), r = l;
    const std::vector<float> ref = l;
    std::vector<float> kl(n, 1.0f), kr(n, 1.0f);
    float* ch[2] = {l.data(), r.data()};
    float* kc[2] = {kl.data(), kr.data()};
    gsdf::AudioBlock<float> io(ch, 2, n);
    const gsdf::AudioBlock<float> key(kc, 2, n);
    d.process(io, key);
    bool same = true;
    for (size_t i = 0; i < n; ++i) same = same && l[i] == ref[i] && r[i] == ref[i];
    CHECK(same);
    // And at 100 % the same key does duck (the check above can fail).
    st.amountPercent = 100.0f;
    d.prepare(spec48(), st);
    l = ref; r = ref;
    d.process(io, key);
    float pk = 0.0f;
    for (size_t i = n / 2; i < n; ++i) pk = std::fmax(pk, std::fabs(l[i]));
    CHECK(pk < 0.01f);
  }

  // The fader: the floor is exact silence, above it the same as setGainDecibels, sample for sample.
  {
    const size_t n = 2048;
    gsdf::Gain a;
    a.prepare(spec48());
    a.setFaderDecibels(-60.0f, -60.0f);
    a.reset();
    std::vector<float> x = tone(n, 0.5f), y = x;
    float* c1[1] = {x.data()};
    gsdf::AudioBlock<float> b1(c1, 1, n);
    a.process(b1);
    bool zeros = true;
    for (float v : x) zeros = zeros && v == 0.0f;
    CHECK(zeros);

    gsdf::Gain f, g;
    f.prepare(spec48());
    g.prepare(spec48());
    f.setFaderDecibels(-6.0f, -60.0f);
    g.setGainDecibels(-6.0f);
    std::vector<float> u = tone(n, 0.5f), v = u;
    float* c2[1] = {u.data()};
    float* c3[1] = {v.data()};
    gsdf::AudioBlock<float> b2(c2, 1, n), b3(c3, 1, n);
    f.process(b2);
    g.process(b3);
    bool same = true;
    for (size_t i = 0; i < n; ++i) same = same && u[i] == v[i];
    CHECK(same);
    CHECK(u[n - 1] != y[n - 1]);
  }

  // One note of the synth and one of the sampler: finite and not silent.
  {
    const size_t n = 4800;
    gsdf::MidiBuffer mb;
    mb.addEvent(gsdf::MidiMessage::noteOn(0, 60, 100), 0);
    std::vector<float> l(n, 0.0f), r(n, 0.0f);
    float* ch[2] = {l.data(), r.data()};
    gsdf::AudioBlock<float> out(ch, 2, n);
    gsdf::SawLadderSynth synth;
    synth.prepare(spec48());
    synth.process(out, mb);
    CHECK(finiteAndLoud(l, r));
    CHECK(synth.activeVoices() == 1);

    std::fill(l.begin(), l.end(), 0.0f);
    std::fill(r.begin(), r.end(), 0.0f);
    gsdf::PolySampler sampler;
    sampler.prepare(spec48());
    sampler.process(out, mb);
    CHECK(finiteAndLoud(l, r));
    CHECK(sampler.filePath().empty());
    // A path that is not there: refused, and nothing changed.
    CHECK(!sampler.loadFile("/nonexistent/gsdf/missing.wav"));
    CHECK(sampler.filePath().empty());
  }

  if (failures) { std::printf("%d failed\n", failures); return 1; }
  std::printf("ok\n");
  return 0;
}
