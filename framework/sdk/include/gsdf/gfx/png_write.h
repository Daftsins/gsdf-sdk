// SPDX-License-Identifier: Apache-2.0
//
// A Bitmap written as a PNG: lossless, so a one-pixel line stays one pixel.
//
// ── Why a plugin needs it ───────────────────────────────────────────────────
//
// A plot, a screenshot of a drawn panel, a meter's history: the pictures a
// plugin or its tooling writes out are line art on flat colour. JpegEncoder
// smears a one-pixel line into its neighbours; a PNG keeps every pixel as it
// was drawn. PngDecoder (png.h) already reads the format; this is the other
// direction, and the pair round-trips.
//
// ── What is written ─────────────────────────────────────────────────────────
//
// 8-bit RGBA (colour type 6), not interlaced, one IDAT. A Bitmap is
// premultiplied and PNG stores straight alpha (PNG Third Edition, §6.1), so
// each pixel is divided back out, rounded to nearest; a fully transparent pixel
// is written 0,0,0,0.
//
// Each row takes whichever of the five filters (§9) gives the smallest sum of
// absolute values read as signed bytes, the heuristic the specification itself
// recommends (§12.8).
//
// The filtered rows are compressed as DEFLATE (RFC 1951) inside a zlib wrapper
// (RFC 1950): LZ77 on a hash chain over 3-byte prefixes in the format's 32 KiB
// window, coded with the fixed Huffman codes of §3.2.6. Fixed codes need no
// tree in the stream and no second pass over the data, and on line art -- long
// runs of identical filtered bytes -- they come out a tenth the size of the raw
// pixels or less. What they do not do is match a dynamic-Huffman encoder on
// photographs; a block whose fixed coding comes out larger than storing it is
// stored instead, so noise costs five bytes per 65535, never more.
//
// Header-only and stateless: encodePng touches nothing shared, so any thread
// may call it, but never the audio thread (it allocates and compresses).
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "../path_io.h"
#include "../zip.h"
#include "bitmap.h"

namespace gsdf {
namespace gfx {
namespace pngwrite {

// ── RFC 1951 constants ──────────────────────────────────────────────────────

/** Longest back-reference distance: the window (RFC 1951 §3.2.5). */
constexpr int kWindow = 32768;
/** Shortest and longest match a length code can express (RFC 1951 §3.2.5). */
constexpr int kMinMatch = 3;
constexpr int kMaxMatch = 258;
/** Largest stored block: LEN is 16 bits (RFC 1951 §3.2.4). */
constexpr size_t kMaxStored = 65535;
/** Hash of a 3-byte prefix is this many bits; the table holds one chain head
 *  per value. 15 bits matches the window's 2^15 (zlib's default memLevel 8
 *  gives hash_bits = memLevel + 7 = 15, zlib.h deflateInit2). */
constexpr int kHashBits = 15;
/** How many chain links to follow per position: zlib's max_chain at its default
 *  level 6 (deflate.c configuration_table). A speed bound, not a format rule. */
constexpr int kMaxChain = 128;
/** A match this long is taken without looking further: zlib's nice_length at
 *  level 6 (deflate.c configuration_table). */
constexpr int kNiceMatch = 128;

/** Length codes 257..285: base length and extra bits (RFC 1951 §3.2.5 table). */
constexpr uint16_t kLengthBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                      31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr uint8_t kLengthExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                      2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
/** Distance codes 0..29: base distance and extra bits (RFC 1951 §3.2.5 table). */
constexpr uint16_t kDistBase[30] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,
                                    33,  49,  65,  97,  129, 193,  257,  385,  513,  769,
                                    1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                    6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

/** Bits go into the stream least significant first (RFC 1951 §3.1.1);
 *  Huffman codes are the exception, packed most significant first, which is
 *  the same as writing them bit-reversed. */
class BitWriter {
public:
  explicit BitWriter(std::vector<uint8_t>& out) : out_(out) {}

  /** The low `count` (<= 24) bits of `value`, least significant first. */
  void put(uint32_t value, int count) {
    acc_ |= (uint64_t) (value & ((1u << count) - 1u)) << n_;
    n_ += count;
    while (n_ >= 8) {
      out_.push_back((uint8_t) acc_);
      acc_ >>= 8;
      n_ -= 8;
    }
  }
  /** A Huffman code of `length` bits, first bit of the code first. */
  void putCode(uint32_t code, int length) {
    uint32_t reversed = 0;
    for (int i = 0; i < length; ++i) reversed |= ((code >> i) & 1u) << (length - 1 - i);
    put(reversed, length);
  }
  /** Pads to a byte boundary with zero bits (RFC 1951 §3.2.4). */
  void align() {
    if (n_ > 0) put(0, 8 - n_);
  }
  /** Saved position, for taking a block back. */
  struct Mark {
    size_t size;
    uint64_t acc;
    int n;
  };
  Mark mark() const { return {out_.size(), acc_, n_}; }
  /** Bits written so far, the unflushed ones included. */
  uint64_t bits() const { return (uint64_t) out_.size() * 8 + (uint64_t) n_; }
  void rewind(const Mark& m) {
    out_.resize(m.size);
    acc_ = m.acc;
    n_ = m.n;
  }

private:
  std::vector<uint8_t>& out_;
  uint64_t acc_ = 0;
  int n_ = 0;
};

/** The fixed literal/length code of RFC 1951 §3.2.6. */
inline void putFixedSymbol(BitWriter& w, int symbol) {
  if (symbol <= 143) w.putCode(0x30u + (uint32_t) symbol, 8);              // 0-143: 8 bits, 00110000..
  else if (symbol <= 255) w.putCode(0x190u + (uint32_t) (symbol - 144), 9); // 144-255: 9 bits, 110010000..
  else if (symbol <= 279) w.putCode((uint32_t) (symbol - 256), 7);         // 256-279: 7 bits, 0000000..
  else w.putCode(0xC0u + (uint32_t) (symbol - 280), 8);                    // 280-287: 8 bits, 11000000..
}

/** A match of `length` (3..258) at `distance` (1..32768) in the fixed code. */
inline void putFixedMatch(BitWriter& w, int length, int distance) {
  int lc = 28;
  while (kLengthBase[lc] > length) --lc;
  putFixedSymbol(w, 257 + lc);
  if (kLengthExtra[lc]) w.put((uint32_t) (length - kLengthBase[lc]), kLengthExtra[lc]);
  int dc = 29;
  while (kDistBase[dc] > distance) --dc;
  w.putCode((uint32_t) dc, 5); // distance codes are 5 fixed bits (§3.2.6)
  if (kDistExtra[dc]) w.put((uint32_t) (distance - kDistBase[dc]), kDistExtra[dc]);
}

/** Adler-32 (RFC 1950 §8.2 and its sample code). 5552 is the most bytes that
 *  can be summed before 32 bits overflow (zlib adler32.c, NMAX). */
inline uint32_t adler32(const uint8_t* data, size_t size) {
  constexpr uint32_t kBase = 65521u; // largest prime below 65536 (RFC 1950 §8.2)
  constexpr size_t kNmax = 5552;
  uint32_t a = 1, b = 0;
  while (size > 0) {
    const size_t n = size < kNmax ? size : kNmax;
    for (size_t i = 0; i < n; ++i) {
      a += data[i];
      b += a;
    }
    a %= kBase;
    b %= kBase;
    data += n;
    size -= n;
  }
  return (b << 16) | a;
}

/** zlib stream (RFC 1950) holding `data` as DEFLATE blocks of at most 65535
 *  input bytes, each fixed-Huffman or stored, whichever is smaller. */
inline std::vector<uint8_t> zlibCompress(const uint8_t* data, size_t size) {
  std::vector<uint8_t> out;
  out.reserve(size / 8 + 64);

  // CMF: method 8 (deflate) in the low nibble, CINFO 7 (32 KiB window) in the
  // high (RFC 1950 §2.2). FLG: no preset dictionary, FLEVEL 0, FCHECK chosen so
  // that CMF*256 + FLG is a multiple of 31.
  const uint32_t cmf = 0x78;
  uint32_t flg = 0;
  flg += 31u - ((cmf << 8 | flg) % 31u);
  if (flg == 31u) flg = 0;
  out.push_back((uint8_t) cmf);
  out.push_back((uint8_t) flg);

  BitWriter w(out);
  constexpr int32_t kNone = -1;
  std::vector<int32_t> head((size_t) 1 << kHashBits, kNone); // newest position for each hash
  std::vector<int32_t> prev((size_t) kWindow, kNone);        // older position with the same hash, by pos % window

  auto hashAt = [&](size_t p) {
    const uint32_t v = (uint32_t) data[p] << 16 | (uint32_t) data[p + 1] << 8 | data[p + 2];
    return (v * 2654435761u) >> (32 - kHashBits); // Knuth's multiplicative hash (TAOCP vol. 3, §6.4)
  };
  auto insert = [&](size_t p, size_t limit) {
    if (p + kMinMatch > limit) return;
    const uint32_t h = hashAt(p);
    prev[p % kWindow] = head[h];
    head[h] = (int32_t) p;
  };

  size_t pos = 0;
  do {
    const size_t end = size - pos < kMaxStored ? size : pos + kMaxStored;
    const bool last = end == size;
    const BitWriter::Mark before = w.mark();

    w.put(last ? 1u : 0u, 1); // BFINAL
    w.put(1, 2);              // BTYPE 01: fixed Huffman (§3.2.3)
    const size_t blockStart = pos;
    while (pos < end) {
      int bestLen = 0, bestDist = 0;
      if (pos + kMinMatch <= end) {
        int32_t cand = head[hashAt(pos)];
        int chain = kMaxChain;
        const size_t maxLen = end - pos < (size_t) kMaxMatch ? end - pos : (size_t) kMaxMatch;
        while (cand != kNone && chain-- > 0) {
          const size_t dist = pos - (size_t) cand;
          if (dist > (size_t) kWindow || dist == 0) break;
          size_t len = 0;
          while (len < maxLen && data[(size_t) cand + len] == data[pos + len]) ++len;
          if ((int) len > bestLen) {
            bestLen = (int) len;
            bestDist = (int) dist;
            if (bestLen >= kNiceMatch || (size_t) bestLen == maxLen) break;
          }
          const int32_t next = prev[(size_t) cand % kWindow];
          if (next >= cand) break; // slot was overwritten by a newer position
          cand = next;
        }
      }
      if (bestLen >= kMinMatch) {
        putFixedMatch(w, bestLen, bestDist);
        for (int i = 0; i < bestLen; ++i) insert(pos + (size_t) i, size);
        pos += (size_t) bestLen;
      } else {
        putFixedSymbol(w, data[pos]);
        insert(pos, size);
        ++pos;
      }
    }
    putFixedSymbol(w, 256); // end of block

    // Stored: 3 header bits, pad to a byte, LEN, NLEN, the bytes (§3.2.4).
    const size_t n = end - blockStart;
    const uint64_t fixedBits = w.bits() - ((uint64_t) before.size * 8 + (uint64_t) before.n);
    const uint64_t pad = (8u - (uint64_t) (before.n + 3) % 8u) % 8u;
    const uint64_t storedBits = 3 + pad + 32 + 8 * (uint64_t) n; // header, pad, LEN and NLEN (16 each), data
    if (storedBits < fixedBits) {
      w.rewind(before);
      w.put(last ? 1u : 0u, 1);
      w.put(0, 2); // BTYPE 00: stored
      w.align();
      w.put((uint32_t) n & 0xFFFFu, 16);
      w.put(~(uint32_t) n & 0xFFFFu, 16);
      for (size_t i = 0; i < n; ++i) out.push_back(data[blockStart + i]);
    }
  } while (pos < size);
  w.align();

  const uint32_t sum = adler32(data, size);
  for (int shift = 24; shift >= 0; shift -= 8) out.push_back((uint8_t) (sum >> shift)); // big-endian (RFC 1950 §2.2)
  return out;
}

inline void put32(std::vector<uint8_t>& v, uint32_t x) {
  for (int shift = 24; shift >= 0; shift -= 8) v.push_back((uint8_t) (x >> shift)); // PNG integers are big-endian (§5.1)
}

/** One chunk: length, type, data, CRC-32 over type and data (§5.3). */
inline void putChunk(std::vector<uint8_t>& out, const char type[4], const std::vector<uint8_t>& body) {
  put32(out, (uint32_t) body.size());
  const size_t typeAt = out.size();
  out.insert(out.end(), type, type + 4);
  out.insert(out.end(), body.begin(), body.end());
  put32(out, ZipFile::crc32(out.data() + typeAt, out.size() - typeAt));
}

/** The Paeth predictor (PNG §9.4). */
inline int paeth(int a, int b, int c) {
  const int p = a + b - c;
  const int pa = p > a ? p - a : a - p;
  const int pb = p > b ? p - b : b - p;
  const int pc = p > c ? p - c : c - p;
  if (pa <= pb && pa <= pc) return a;
  return pb <= pc ? b : c;
}

/** Filter `type` (§9.2) of byte `i` of `row`, given the row above (zeros for the
 *  first row) and four bytes per pixel. */
inline uint8_t filtered(int type, const uint8_t* row, const uint8_t* above, size_t i) {
  constexpr size_t kBpp = 4; // RGBA, 8 bits
  const int x = row[i];
  const int a = i >= kBpp ? row[i - kBpp] : 0;
  const int b = above[i];
  const int c = i >= kBpp ? above[i - kBpp] : 0;
  switch (type) {
    case 0: return (uint8_t) x;
    case 1: return (uint8_t) (x - a);
    case 2: return (uint8_t) (x - b);
    case 3: return (uint8_t) (x - ((a + b) >> 1));
    default: return (uint8_t) (x - paeth(a, b, c));
  }
}

} // namespace pngwrite

/**
 * The PNG file for `bitmap`, as bytes: 8-bit RGBA, straight alpha, lossless. An
 * empty bitmap (or one too large for a single stream) gives an empty vector.
 * Allocates and compresses: never on the audio thread.
 */
inline std::vector<uint8_t> encodePng(const Bitmap& bitmap) {
  using namespace pngwrite;
  if (bitmap.isEmpty()) return {};
  const size_t w = (size_t) bitmap.width(), h = (size_t) bitmap.height();
  const size_t rowBytes = w * 4;
  if ((rowBytes + 1) * h >= (size_t) INT32_MAX) return {}; // match positions are 32-bit

  // The one working buffer: every row, its filter byte first.
  std::vector<uint8_t> scan((rowBytes + 1) * h);
  std::vector<uint8_t> rows(rowBytes * 2, 0); // the straight-alpha row and the one above it
  uint8_t* above = rows.data();
  uint8_t* row = rows.data() + rowBytes;
  for (size_t y = 0; y < h; ++y) {
    std::swap(above, row);
    const uint8_t* src = bitmap.data() + y * rowBytes;
    for (size_t x = 0; x < w; ++x) {
      const Colour c = PremulColour{src[x * 4], src[x * 4 + 1], src[x * 4 + 2], src[x * 4 + 3]}.toStraight();
      row[x * 4] = c.r;
      row[x * 4 + 1] = c.g;
      row[x * 4 + 2] = c.b;
      row[x * 4 + 3] = c.a;
    }
    // The filter with the least sum of absolute differences, bytes read as signed (§12.8).
    int best = 0;
    uint64_t bestSum = ~0ull;
    for (int type = 0; type < 5; ++type) {
      uint64_t sum = 0;
      for (size_t i = 0; i < rowBytes; ++i) {
        const int v = (int8_t) filtered(type, row, above, i);
        sum += (uint64_t) (v < 0 ? -v : v);
      }
      if (sum < bestSum) {
        bestSum = sum;
        best = type;
      }
    }
    uint8_t* dst = scan.data() + y * (rowBytes + 1);
    dst[0] = (uint8_t) best;
    for (size_t i = 0; i < rowBytes; ++i) dst[1 + i] = filtered(best, row, above, i);
  }

  std::vector<uint8_t> out = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A}; // the signature (§5.2)
  std::vector<uint8_t> ihdr;
  put32(ihdr, (uint32_t) w);
  put32(ihdr, (uint32_t) h);
  ihdr.push_back(8); // bit depth
  ihdr.push_back(6); // colour type 6: truecolour with alpha (§11.2.2)
  ihdr.push_back(0); // compression method 0: deflate
  ihdr.push_back(0); // filter method 0: adaptive, five types
  ihdr.push_back(0); // interlace method 0: none
  putChunk(out, "IHDR", ihdr);
  putChunk(out, "IDAT", zlibCompress(scan.data(), scan.size()));
  putChunk(out, "IEND", {});
  return out;
}

/** Writes `bitmap` to `path` as a PNG (UTF-8 path); false if it is empty or the
 *  file cannot be written whole. A short write removes the file. */
inline bool writePng(const Bitmap& bitmap, const std::string& path) {
  const std::vector<uint8_t> bytes = encodePng(bitmap);
  if (bytes.empty()) return false;
  std::FILE* f = ::gsdf::pathio::open(path.c_str(), "wb");
  if (!f) return false;
  const bool wrote = std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
  const bool closed = std::fclose(f) == 0;
  if (!wrote || !closed) {
    ::gsdf::pathio::remove(path.c_str());
    return false;
  }
  return true;
}

} // namespace gfx
} // namespace gsdf
