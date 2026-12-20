// IntegerDelayLine: a run-time-sized delay line (dsp.h). Moved from the earlier engine's IntegerDelay, so it is
// compared sample for sample with an inline copy of that reference (RefDelay).
#include <gsdf/dsp.h>
#include <algorithm>
#include <cstdio>
#include <random>
#include <vector>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

// The reference, pasted verbatim from the earlier engine's integer_delay.h (renamed).
class RefDelay {
 public:
  void prepare(int channels, int capacitySamples) {
    channels_ = channels;
    capacity_ = std::max(1, capacitySamples);
    ring_.assign((size_t) channels_ * (size_t) capacity_, 0.0f);
    pos_ = 0;
  }
  void write(int ch, float x) { ring_[(size_t) ch * (size_t) capacity_ + (size_t) pos_] = x; }
  void advance() { if (++pos_ == capacity_) pos_ = 0; }
  float tap(int ch, int delay) const {
    int i = pos_ - delay;
    if (i < 0) i += capacity_;
    return ring_[(size_t) ch * (size_t) capacity_ + (size_t) i];
  }
  void process(gsdf::AudioBlock<float>& io, int delay) {
    if (delay <= 0) return;
    delay = std::min(delay, capacity_);
    const size_t n = io.getNumSamples();
    const int nch = std::min((int) io.getNumChannels(), channels_);
    for (size_t i = 0; i < n; ++i) {
      for (int c = 0; c < nch; ++c) {
        float* x = io.getChannelPointer((size_t) c);
        const float y = tap(c, delay);
        write(c, x[i]);
        x[i] = y;
      }
      advance();
    }
  }
 private:
  std::vector<float> ring_;
  int channels_ = 0, capacity_ = 1, pos_ = 0;
};

static std::vector<float> impulseThrough(gsdf::IntegerDelayLine& d, int delay, int len) {
  std::vector<float> x((size_t) len, 0.0f);
  x[0] = 1.0f;
  float* ch[1] = {x.data()};
  gsdf::AudioBlock<float> b(ch, 1, (size_t) len);
  d.process(b, delay);
  return x;
}

int main() {
  const int cap = 100;
  for (int d : {1, 37, cap}) {
    gsdf::IntegerDelayLine line;
    line.prepare(1, cap);
    auto y = impulseThrough(line, d, 300);
    for (int i = 0; i < 300; ++i) CHECK(y[(size_t) i] == (i == d ? 1.0f : 0.0f));
  }
  {  // delay 0 is a no-op and leaves history alone
    gsdf::IntegerDelayLine line;
    line.prepare(1, cap);
    auto y = impulseThrough(line, 0, 50);
    CHECK(y[0] == 1.0f);
    for (int i = 1; i < 50; ++i) CHECK(y[(size_t) i] == 0.0f);
    std::vector<float> z(10, 0.0f);
    float* ch[1] = {z.data()};
    gsdf::AudioBlock<float> b(ch, 1, 10);
    line.process(b, 3);
    for (float v : z) CHECK(v == 0.0f);  // delay 0 stored nothing
  }
  {  // above capacity: clamped to capacity
    gsdf::IntegerDelayLine line;
    line.prepare(1, cap);
    auto y = impulseThrough(line, cap * 5, 300);
    for (int i = 0; i < 300; ++i) CHECK(y[(size_t) i] == (i == cap ? 1.0f : 0.0f));
  }
  {  // channels independent
    gsdf::IntegerDelayLine line;
    line.prepare(2, cap);
    std::vector<float> a(100, 0.0f), b2(100, 0.0f);
    a[0] = 1.0f;
    float* ch[2] = {a.data(), b2.data()};
    gsdf::AudioBlock<float> b(ch, 2, 100);
    line.process(b, 5);
    CHECK(a[5] == 1.0f);
    for (float v : b2) CHECK(v == 0.0f);
  }
  {  // reset clears
    gsdf::IntegerDelayLine line;
    line.prepare(1, cap);
    std::vector<float> a(10, 1.0f);
    float* ch[1] = {a.data()};
    gsdf::AudioBlock<float> b(ch, 1, 10);
    line.process(b, 20);
    line.reset();
    std::vector<float> z(30, 0.0f);
    float* cz[1] = {z.data()};
    gsdf::AudioBlock<float> bz(cz, 1, 30);
    line.process(bz, 20);
    for (float v : z) CHECK(v == 0.0f);
    CHECK(line.capacity() == cap);
    CHECK(line.channels() == 1);
  }
  {  // sample for sample against the reference: noise from a fixed seed, delays 1..64, odd block lengths
    std::mt19937 rng(12345);
    std::uniform_real_distribution<float> u(-1.0f, 1.0f);
    for (int d = 1; d <= 64; ++d) {
      gsdf::IntegerDelayLine line;
      RefDelay ref;
      line.prepare(2, 64);
      ref.prepare(2, 64);
      std::vector<float> a(10000), b2(10000);
      for (auto& v : a) v = u(rng);
      for (auto& v : b2) v = u(rng);
      auto a2 = a, b3 = b2;
      for (size_t at = 0; at < 10000;) {
        const size_t n = std::min<size_t>(10000 - at, 1 + (size_t) (d * 7 % 113));
        float* c1[2] = {a.data() + at, b2.data() + at};
        float* c2[2] = {a2.data() + at, b3.data() + at};
        gsdf::AudioBlock<float> x(c1, 2, n), y(c2, 2, n);
        line.process(x, d);
        ref.process(y, d);
        at += n;
      }
      CHECK(a == a2);
      CHECK(b2 == b3);
    }
  }
  std::printf(failures ? "integer_delay_line_test: %d failures\n" : "integer_delay_line_test ok\n", failures);
  return failures ? 1 : 0;
}
