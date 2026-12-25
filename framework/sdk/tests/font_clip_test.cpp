// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: text cut by its clip shows the same pixels as the whole text there, and draws them inside the buffers.
//
// A line of text is laid into one buffer the size of what the clip shows. A glyph the clip cuts at the left starts
// before that buffer does, and its row was reached by adding a negative number, as a size_t, to a pointer: the right
// address on every machine, and undefined behaviour. This target is built with -fsanitize=pointer-overflow where the
// compiler has it (CMakeLists.txt), so any such sum stops the program.
#include <gsdf/embedded_file.h>
#include <gsdf/gfx/bitmap.h>
#include <gsdf/gfx/font.h>
#include <gsdf/gfx/graphics.h>

#include <cstdio>

// Defined by the file gsdf_embed_files wrote (CMakeLists.txt).
const gsdf::EmbeddedFile* gsdf_test_fonts(const char* fileName);

using namespace gsdf::gfx;

int main() {
  const auto* file = gsdf_test_fonts("GsdfTextVar.ttf");
  const auto face = file ? loadTypefaceBytes(file->data, file->size) : nullptr;
  if (!face) {
    std::printf("FAIL: the test font does not load\n");
    return 1;
  }
  const Font font(face, 24.0f);
  constexpr int kW = 120, kH = 48;
  auto drawn = [&](const PixelRect& clip) {
    Bitmap picture(kW, kH);
    Graphics g(picture);
    g.clipTo(clip);
    g.setColour(Colour(255, 255, 255, 255));
    font.draw(g, "WAgoHi", 4.3f, 32.6f);
    return picture;
  };
  const Bitmap whole = drawn(PixelRect(0, 0, kW, kH));
  int ink = 0, wrong = 0, clips = 0;
  for (int y = 0; y < kH; ++y)
    for (int x = 0; x < kW; ++x) ink += whole.pixelAt(x, y).a != 0;
  // Every left edge and every top edge, so each glyph is cut at each of its columns and rows.
  auto compare = [&](const PixelRect& clip) {
    const Bitmap part = drawn(clip);
    ++clips;
    for (int y = 0; y < kH; ++y)
      for (int x = 0; x < kW; ++x) {
        const bool inside = x >= clip.x && x < clip.right() && y >= clip.y && y < clip.bottom();
        const PremulColour want = inside ? whole.pixelAt(x, y) : PremulColour(), got = part.pixelAt(x, y);
        wrong += want.r != got.r || want.g != got.g || want.b != got.b || want.a != got.a;
      }
  };
  for (int left = 0; left < kW; ++left) compare(PixelRect(left, 0, 9, kH));
  for (int top = 0; top < kH; ++top) compare(PixelRect(0, top, kW, 5));
  std::printf("%d clips of a text of %d pixels, %d pixels unlike the whole text\n", clips, ink, wrong);
  if (ink < 200 || wrong != 0) {
    std::printf("FONT CLIP TEST FAILED\n");
    return 1;
  }
  std::printf("FONT CLIP TEST PASSED\n");
  return 0;
}
