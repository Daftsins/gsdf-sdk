// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: a file compiled into the binary.
//
// gsdf_embed_files() (cmake/GsdfSDKHelpers.cmake) turns files into a source file that defines, for its NAME,
//
//   const gsdf::EmbeddedFile* NAME(const char* fileName);   // by file name; null when there is none
//
// The bytes are static data of the binary: they live as long as it does, so a Typeface can read them in place
// (gfx::loadTypefaceBytes) and nothing copies them. Header-only, no platform headers.
#pragma once
#include <cstddef>

namespace gsdf {

/** One embedded file: its name without a folder, its bytes, their count. */
struct EmbeddedFile {
  const char* name;
  const unsigned char* data;
  size_t size;
};

}  // namespace gsdf
