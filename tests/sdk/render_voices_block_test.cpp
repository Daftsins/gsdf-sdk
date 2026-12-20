// renderVoices over a block and its MIDI must render exactly what the ProcessContext form renders.
#include <gsdf/dsp.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

// A sine voice with a release; pressure scales it, so an expression entry changes the sound.
struct SineVoice {
  void noteOn(int note, float vel) { f_ = 440.0 * std::pow(2.0, (note - 69) / 12.0); v_ = vel; env_ = 1.0f; on_ = true; act_ = true; }
  void noteOff() { on_ = false; }
  bool isActive() const { return act_; }
  void setPressure(float p) { press_ = p; }
  void render(float& l, float& r) {
    const float s = (float) std::sin(ph_) * v_ * env_ * (0.5f + press_);
    ph_ += 2.0 * 3.14159265358979 * f_ / 48000.0;
    if (!on_) { env_ *= 0.999f; if (env_ < 1e-4f) act_ = false; }
    l = s;
    r = 0.5f * s;
  }
  double f_ = 440.0, ph_ = 0.0;
  float v_ = 0.0f, env_ = 0.0f, press_ = 0.0f;
  bool on_ = false, act_ = false;
};
using VM = gsdf::VoiceManager<SineVoice, 8>;

static void fill(gsdf::MidiBuffer& m) {
  m.addEvent(gsdf::MidiMessage::noteOn(0, 60, 100), 0);
  m.addEvent(gsdf::MidiMessage::noteOn(0, 64, 90), 37);
  m.addEvent(gsdf::MidiMessage::noteOff(0, 60), 128);
  m.addEvent(gsdf::MidiMessage::noteOn(0, 67, 80), 200);
  m.addEvent(gsdf::MidiMessage::noteOff(0, 64), 511);
}

// withExpr: the expression goes to both forms; otherwise both get none.
static void compare(size_t channels, bool withExpr) {
  gsdf::MidiBuffer midi, midiOut;
  fill(midi);
  gsdf::NoteExpressionBuffer expr;
  gsdf::NoteExpressionBuffer::Entry e;
  e.key = 60; e.channel = 0; e.expression = gsdf::kExprPressure; e.value = 1.0f; e.samplePosition = 100;
  expr.addEvent(e);

  const size_t n = 512;
  std::vector<float> a0(n, 9.0f), a1(n, 9.0f), b0(n, 9.0f), b1(n, 9.0f);
  float* pa[2] = {a0.data(), a1.data()};
  float* pb[2] = {b0.data(), b1.data()};
  gsdf::AudioBlock<float> A(pa, channels, n), B(pb, channels, n), none;

  VM va, vb;
  gsdf::ProcessContext ctx{A, nullptr, 0, none, midi, midiOut};
  ctx.expression = withExpr ? &expr : nullptr;
  gsdf::renderVoices(va, ctx);
  gsdf::renderVoices(vb, B, midi, withExpr ? &expr : nullptr);
  CHECK(a0 == b0);
  CHECK(a1 == b1);
  float peak = 0.0f;
  for (float v : a0) peak = std::fmax(peak, std::fabs(v));
  CHECK(peak > 0.01f && peak < 9.0f);  // actually rendered, overwrote the 9s
}

int main() {
  compare(2, true);
  compare(1, true);
  compare(2, false);
  compare(1, false);
  {  // the expression entry changes the sound (so the comparison above can see a skipped entry)
    gsdf::MidiBuffer midi;
    fill(midi);
    gsdf::NoteExpressionBuffer expr;
    gsdf::NoteExpressionBuffer::Entry e;
    e.key = 60; e.channel = 0; e.expression = gsdf::kExprPressure; e.value = 1.0f; e.samplePosition = 100;
    expr.addEvent(e);
    std::vector<float> x(512), y(512), x1(512), y1(512);
    float* px[2] = {x.data(), x1.data()};
    float* py[2] = {y.data(), y1.data()};
    gsdf::AudioBlock<float> X(px, 2, 512), Y(py, 2, 512);
    VM v1, v2;
    gsdf::renderVoices(v1, X, midi, &expr);
    gsdf::renderVoices(v2, Y, midi);
    CHECK(x != y);
  }
  std::printf(failures ? "render_voices_block_test: %d failures\n" : "render_voices_block_test ok\n", failures);
  return failures ? 1 : 0;
}
