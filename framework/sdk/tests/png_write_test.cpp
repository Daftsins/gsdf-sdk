// SPDX-License-Identifier: Apache-2.0
// The PNG writer: every image encodes, decodes through PngDecoder to the same
// pixels, and (on macOS) is read again by the system's own decoder, so the
// writer is not only agreeing with the SDK's reader about the SDK's own
// reading of the format.
#include <gsdf/gfx/png.h>
#include <gsdf/gfx/png_write.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace gsdf::gfx;

static int failures = 0;
#define CHECK(cond, ...)                                              \
  do {                                                                \
    if (!(cond)) {                                                    \
      ++failures;                                                     \
      std::printf("FAIL %s:%d: %s -- ", __FILE__, __LINE__, #cond);   \
      std::printf(__VA_ARGS__);                                       \
      std::printf("\n");                                              \
    }                                                                 \
  } while (0)

/** What the decoder should hand back for `b`: each pixel taken to straight
 *  alpha and premultiplied again, since that is the path the file takes. */
static Bitmap expected(const Bitmap& b) {
  Bitmap e(b.width(), b.height());
  for (size_t i = 0; i < b.sizeInBytes(); i += 4) {
    const Colour s = PremulColour(b.data()[i], b.data()[i + 1], b.data()[i + 2], b.data()[i + 3]).toStraight();
    const PremulColour p = PremulColour::from(s);
    e.data()[i] = p.r;
    e.data()[i + 1] = p.g;
    e.data()[i + 2] = p.b;
    e.data()[i + 3] = p.a;
  }
  return e;
}

static std::vector<uint8_t> roundTrip(const char* name, const Bitmap& b) {
  const std::vector<uint8_t> png = encodePng(b);
  CHECK(!png.empty(), "%s: nothing written", name);
  const PngImage back = PngDecoder::decode(png.data(), png.size());
  CHECK(back.ok(), "%s: decoder said '%s'", name, back.error.c_str());
  if (back.ok()) {
    CHECK(back.bitmap.width() == b.width() && back.bitmap.height() == b.height(), "%s: size", name);
    const Bitmap e = expected(b);
    size_t wrong = 0;
    if (back.bitmap.sizeInBytes() != e.sizeInBytes()) wrong = 1;
    else
      for (size_t i = 0; i < e.sizeInBytes(); ++i) wrong += back.bitmap.data()[i] != e.data()[i];
    CHECK(wrong == 0, "%s: %zu bytes differ", name, wrong);
  }
  std::printf("%-14s %5dx%-5d raw %9zu png %8zu\n", name, b.width(), b.height(), b.sizeInBytes(), png.size());
  return png;
}

static void setOpaque(Bitmap& b, int x, int y, int r, int g, int bl) {
  if (x < 0 || y < 0 || x >= b.width() || y >= b.height()) return;
  uint8_t* p = b.data() + b.offsetOf(x, y);
  p[0] = (uint8_t) r;
  p[1] = (uint8_t) g;
  p[2] = (uint8_t) bl;
  p[3] = 255;
}

/** Antialiased one-pixel curve: the two rows either side of the line share its
 *  intensity, which is what a plot's curve looks like. */
static void curve(Bitmap& b, double phase, double amp, int r, int g, int bl) {
  for (int x = 0; x < b.width(); ++x) {
    const double y = b.height() / 2.0 + amp * std::sin(x * 0.02 + phase);
    const int y0 = (int) std::floor(y);
    const double f = y - y0;
    setOpaque(b, x, y0, (int) (r * (1 - f)), (int) (g * (1 - f)), (int) (bl * (1 - f)));
    setOpaque(b, x, y0 + 1, (int) (r * f), (int) (g * f), (int) (bl * f));
  }
}

static Bitmap plotImage() {
  Bitmap b(1600, 1000);
  for (size_t i = 3; i < b.sizeInBytes(); i += 4) b.data()[i] = 255; // opaque black
  for (int x = 0; x < b.width(); x += 100)
    for (int y = 0; y < b.height(); ++y) setOpaque(b, x, y, 60, 60, 60);
  for (int y = 0; y < b.height(); y += 100)
    for (int x = 0; x < b.width(); ++x) setOpaque(b, x, y, 60, 60, 60);
  curve(b, 0.0, 300, 255, 200, 40);
  curve(b, 1.0, 200, 60, 200, 255);
  curve(b, 2.0, 100, 255, 90, 90);
  // Filled text-like strokes: short bars in rows of "glyphs".
  for (int row = 0; row < 6; ++row)
    for (int glyph = 0; glyph < 40; ++glyph)
      for (int bar = 0; bar < 3; ++bar)
        for (int y = 0; y < 12; ++y)
          for (int x = 0; x < 2; ++x) setOpaque(b, 20 + glyph * 9 + bar * 3 + x, 20 + row * 16 + y, 230, 230, 230);
  return b;
}

int main() {
  // 1x1 and odd sizes.
  {
    Bitmap one(1, 1);
    one.data()[0] = 200; one.data()[1] = 100; one.data()[2] = 50; one.data()[3] = 255;
    roundTrip("1x1", one);
    Bitmap odd(3, 5);
    for (size_t i = 0; i < odd.sizeInBytes(); i += 4) {
      odd.data()[i] = (uint8_t) (i * 7); odd.data()[i + 1] = (uint8_t) (i * 3); odd.data()[i + 2] = (uint8_t) i; odd.data()[i + 3] = 255;
    }
    roundTrip("3x5", odd);
  }

  // The plot: round trip, size, and the system's own reader.
  {
    const Bitmap plot = plotImage();
    const std::vector<uint8_t> png = roundTrip("plot", plot);
    // Measured at 1600x1000: 115044 bytes against 6400000 raw (about 1/56); the bound is a tenth of the raw size.
    CHECK(png.size() * 10 < plot.sizeInBytes(), "plot png is %zu of %zu raw", png.size(), plot.sizeInBytes());
    CHECK(writePng(plot, "png_write_plot.png"), "writePng");
    const PngImage file = [&] {
      std::vector<uint8_t> bytes;
      std::FILE* f = std::fopen("png_write_plot.png", "rb");
      if (f) {
        uint8_t buf[4096];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) bytes.insert(bytes.end(), buf, buf + n);
        std::fclose(f);
      }
      return PngDecoder::decode(bytes.data(), bytes.size());
    }();
    CHECK(file.ok() && file.bitmap.width() == 1600, "file written by writePng reads back");
    CHECK(!writePng(Bitmap(), "png_write_empty.png"), "an empty bitmap is not a file");
#ifdef __APPLE__
    // macOS's ImageIO, a reader that shares no code with ours.
    std::FILE* p = popen("sips -g pixelWidth -g pixelHeight png_write_plot.png 2>&1", "r");
    std::string text;
    if (p) {
      char line[256];
      while (std::fgets(line, sizeof line, p)) text += line;
      pclose(p);
    }
    CHECK(text.find("pixelWidth: 1600") != std::string::npos, "sips said: %s", text.c_str());
    CHECK(text.find("pixelHeight: 1000") != std::string::npos, "sips said: %s", text.c_str());
#endif
  }

  // Seeded noise: incompressible, so every block takes the stored path.
  {
    Bitmap noise(300, 200);
    uint32_t s = 12345u; // xorshift32 (Marsaglia 2003), seeded
    for (size_t i = 0; i < noise.sizeInBytes(); ++i) {
      s ^= s << 13; s ^= s >> 17; s ^= s << 5;
      noise.data()[i] = (uint8_t) (s >> 8);
    }
    for (size_t i = 0; i < noise.sizeInBytes(); i += 4) { // premultiplied: no channel above alpha
      noise.data()[i + 3] = 255;
    }
    const std::vector<uint8_t> png = roundTrip("noise", noise);
    // Stored blocks add 5 bytes per 65535 plus the filter bytes, wrapper and chunks (~100 bytes).
    CHECK(png.size() < noise.sizeInBytes() + noise.height() + 200, "noise grew to %zu", png.size());
  }

  // A half-transparent gradient: straight alpha divides out and multiplies back.
  {
    Bitmap g(256, 64);
    for (int y = 0; y < g.height(); ++y)
      for (int x = 0; x < g.width(); ++x) {
        const PremulColour p = PremulColour::from(Colour((uint8_t) x, (uint8_t) (255 - x), (uint8_t) (y * 4), (uint8_t) (x / 2 + y)));
        uint8_t* d = g.data() + g.offsetOf(x, y);
        d[0] = p.r; d[1] = p.g; d[2] = p.b; d[3] = p.a;
      }
    roundTrip("gradient", g);
    Bitmap clear(40, 40); // fully transparent: written 0,0,0,0
    const std::vector<uint8_t> png = roundTrip("transparent", clear);
    (void) png;
  }

  // One colour everywhere: matches run across rows.
  {
    Bitmap flat(500, 400);
    flat.clear(Colour((uint8_t) 10, (uint8_t) 120, (uint8_t) 200, (uint8_t) 255));
    const std::vector<uint8_t> png = roundTrip("flat", flat);
    // Measured 5998 bytes of 800000 raw: matches cap at 258 bytes, so about 13 bits per 258; bound rounded outward.
    CHECK(png.size() < 8000, "flat image is %zu bytes", png.size());
  }

  std::printf(failures ? "png_write: %d failure(s)\n" : "png_write: all passed\n", failures);
  return failures ? 1 : 0;
}
