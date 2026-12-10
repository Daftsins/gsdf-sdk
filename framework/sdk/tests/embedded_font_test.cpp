// SPDX-License-Identifier: Apache-2.0
// A font compiled into the binary: gsdf_embed_files() puts GsdfTextVar.ttf in this program, gfx::loadTypefaceBytes
// reads it where it is (no copy), Font::withVariation moves it along 'wght', and broken bytes give a null typeface.
//
// The font is tests/data/svgtext/GsdfTextVar.ttf (Apache-2.0, drawn by make_svgtext.py: one axis, wght 100-900).
// The oracle for the advances is fontTools' instancer, which shares no code with the SDK: a static instance of the font
// at each weight, its hmtx advances in design units (unitsPerEm 1000). fontTools here is 4.69.1 in a throwaway venv
// (the machine's own is broken):
//
//   python3 -m venv "$(mktemp -d)/ft" && "$D/ft/bin/pip" install fonttools
//   for w in 300 400 700: instancer.instantiateVariableFont(TTFont('GsdfTextVar.ttf'), {'wght': w})
//     then hmtx[cmap[ord(c)]][0] for c in "AMWiHog"
//
//   300  A=355 M=355 W=395 i=395 H=395 o=395 g=315
//   400  A=380 M=380 W=420 i=420 H=420 o=420 g=340
//   700  A=506 M=506 W=546 i=546 H=546 o=546 g=466
//
// With one argument, that file is read in place of the embedded bytes: the check's own check, run once with the HVAR
// table's first byte changed in a scratch copy, where the advance checks must fail.
#include <gsdf/embedded_file.h>
#include <gsdf/gfx/font.h>
#include <gsdf/gfx/system_font.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

// Defined by the file gsdf_embed_files wrote (sdk/CMakeLists.txt).
const gsdf::EmbeddedFile* gsdf_test_fonts(const char* fileName);

namespace {

int g_failures = 0;

void check(bool ok, const std::string& what) {
  std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
  if (!ok) ++g_failures;
}

struct Expect {
  char ch;
  int w300, w400, w700;  // hmtx advances of the static instances, design units
};
const Expect kOracle[] = {{'A', 355, 380, 506}, {'M', 355, 380, 506}, {'W', 395, 420, 546}, {'i', 395, 420, 546},
                          {'H', 395, 420, 546}, {'o', 395, 420, 546}, {'g', 315, 340, 466}};

// Float rounding of one design unit: advances are summed in float at an em of 1000 px, so they are exact to far less.
constexpr float kTolerance = 0.01f;

void checkAdvances(const std::shared_ptr<gsdf::gfx::Typeface>& face) {
  using namespace gsdf::gfx;
  const float em = (float) face->unitsPerEm();  // an em of unitsPerEm pixels: one pixel is one design unit
  check(face->unitsPerEm() == 1000, "unitsPerEm is 1000");
  const Font base(face, em);
  for (int weight : {300, 400, 700}) {
    const Font f = base.withVariation("wght", (float) weight);
    for (const Expect& e : kOracle) {
      const int want = weight == 300 ? e.w300 : weight == 400 ? e.w400 : e.w700;
      const float got = f.stringWidth(std::string(1, e.ch));
      check(std::fabs(got - (float) want) <= kTolerance,
            "wght " + std::to_string(weight) + " advance of '" + e.ch + "' is " + std::to_string(want) + " (got " +
                std::to_string(got) + ")");
    }
  }
}

}  // namespace

int main(int argc, char** argv) {
  using namespace gsdf::gfx;
  const gsdf::EmbeddedFile* file = gsdf_test_fonts("GsdfTextVar.ttf");
  check(file != nullptr && file->size > 1000, "GsdfTextVar.ttf is in the binary");
  check(gsdf_test_fonts("NoSuchFile.ttf") == nullptr, "a name that was not embedded gives null");
  check(gsdf_test_fonts(nullptr) == nullptr, "a null name gives null");
  if (!file) return 1;

  std::vector<uint8_t> scratch;  // the file given on the command line, when there is one
  const uint8_t* bytes = file->data;
  size_t size = file->size;
  if (argc > 1) {
    scratch = readFileBytes(argv[1]);
    check(!scratch.empty(), std::string("read ") + argv[1]);
    bytes = scratch.data();
    size = scratch.size();
  }

  const auto face = loadTypefaceBytes(bytes, size);
  check(face != nullptr && face->isValid(), "the embedded bytes load");
  if (!face) return 1;
  if (argc == 1) {
    // No copy: the typeface reads the very bytes that are compiled in.
    const uint8_t* head = nullptr;
    uint32_t headLen = 0;
    check(face->table(Typeface::tagOf("head"), &head, &headLen) && head >= file->data &&
              head + headLen <= file->data + file->size,
          "the typeface reads the compiled-in bytes in place (its head table is inside them)");
  }

  check(face->isVariable(), "the face is variable");
  const auto& axes = face->variationAxes();
  check(axes.size() == 1 && axes[0].tag == Typeface::tagOf("wght"), "one axis, wght");
  if (axes.size() == 1) {
    check(axes[0].minimum == 100.0f && axes[0].maximum == 900.0f && axes[0].defaultValue == 400.0f,
          "wght runs 100 to 900, default 400");
  }
  checkAdvances(face);

  // Broken bytes give null and no crash (the sanitisers and the guard run this too).
  const uint8_t* good = file->data;
  const size_t n = file->size;
  check(loadTypefaceBytes(good, n / 2) == nullptr, "the file cut at half gives null");
  // Tags overwritten: the file's leading sfnt tag (the first four bytes), and the 'head' table's record in the
  // directory (a table every reader needs). One overwriting an optional table's record (the first record here is HVAR)
  // leaves a font that loads without that table, and is not asked to give null.
  std::vector<uint8_t> tagged(good, good + n);
  std::memcpy(tagged.data(), "XXXX", 4);
  check(loadTypefaceBytes(tagged.data(), tagged.size()) == nullptr, "the first tag (the sfnt version) overwritten gives null");
  tagged.assign(good, good + n);
  const uint32_t headTag = Typeface::tagOf("head");
  bool overwrote = false;
  for (size_t rec = 12; rec + 16 <= n && rec < 12 + 16u * (((size_t) good[4] << 8) | good[5]); rec += 16) {
    const uint32_t tag = ((uint32_t) tagged[rec] << 24) | ((uint32_t) tagged[rec + 1] << 16) |
                         ((uint32_t) tagged[rec + 2] << 8) | tagged[rec + 3];
    if (tag == headTag) {
      std::memcpy(tagged.data() + rec, "XXXX", 4);
      overwrote = true;
    }
  }
  check(overwrote && loadTypefaceBytes(tagged.data(), tagged.size()) == nullptr,
        "the 'head' table's tag overwritten gives null");
  check(loadTypefaceBytes(good, 0) == nullptr, "zero bytes give null");
  check(loadTypefaceBytes(nullptr, 100) == nullptr, "a null pointer gives null");
  std::mt19937 rng(20261208);  // a fixed seed: the same 12 bytes every run
  std::vector<uint8_t> noise(12);
  for (uint8_t& b : noise) b = (uint8_t) (rng() & 0xFF);
  check(loadTypefaceBytes(noise.data(), noise.size()) == nullptr, "12 random bytes give null");

  std::printf(g_failures == 0 ? "EMBEDDED FONT TESTS PASSED\n" : "EMBEDDED FONT TESTS FAILED (%d)\n", g_failures);
  return g_failures == 0 ? 0 : 1;
}
