/**
 * @file    gpu/render/bc_to_astc.cpp
 */
#include "renut_engine/gpu/render/bc_to_astc.h"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <iterator>

namespace renut::gpu {

namespace {

// An ASTC block, here always one partition with a weight for each of its 4x4 texels: 11 bits of mode (the levels of the
// weights, one plane of them or two), 2 of partitions, 4 of the endpoints' kind, then the endpoints from bit 17 up and
// the weights from bit 127 down, their bits reversed. The endpoints have as many levels as fit between them, which the
// decoder finds by itself: 256 (whole bytes) under one plane of three or four levels, 192 under eight, 48 under two
// planes of four.
constexpr uint32_t kThreeLevels = 0x051, kFourLevels = 0x042, kEightLevels = 0x053, kTwoPlanes = 0x400;
constexpr uint32_t kRgbaEnds = 12u << 13;  // red 0, red 1, green 0, green 1, blue 0, blue 1, alpha 0, alpha 1
constexpr uint32_t kEndsAt = 17;
constexpr uint32_t kSecondPlaneAt = 62;    // the component of the second plane (3: alpha), under 64 bits of weights

struct Block {
  uint64_t low = 0, high = 0;

  void Put(uint32_t at, uint64_t value) {
    if (at < 64) {
      low |= value << at;
      high |= at ? value >> (64 - at) : 0;
    } else {
      high |= value << (at - 64);
    }
  }
  void PutWeights(uint64_t weights) { high |= __builtin_bitreverse64(weights); }
  void Store(uint8_t *out) const {
    std::memcpy(out, &low, 8);
    std::memcpy(out + 8, &high, 8);
  }
};

// Values of three levels are packed five to eight bits; fewer of them (the end of a list) take the first bits alone.
constexpr uint32_t kTritBits[6] = {0, 2, 4, 5, 7, 8};

constexpr void ReadTrits(uint32_t t, uint32_t (&out)[5]) {
  uint32_t c = 0;
  if (((t >> 2) & 7) == 7) {
    c = ((t >> 5) & 7) << 2 | (t & 3);
    out[4] = out[3] = 2;
  } else {
    c = t & 31;
    if (((t >> 5) & 3) == 3) {
      out[4] = 2;
      out[3] = (t >> 7) & 1;
    } else {
      out[4] = (t >> 7) & 1;
      out[3] = (t >> 5) & 3;
    }
  }
  if ((c & 3) == 3) {
    out[2] = 2;
    out[1] = (c >> 4) & 1;
    out[0] = ((c >> 3) & 1) << 1 | ((c >> 2) & 1 & ~(c >> 3));
  } else if (((c >> 2) & 3) == 3) {
    out[2] = 2;
    out[1] = 2;
    out[0] = c & 3;
  } else {
    out[2] = (c >> 4) & 1;
    out[1] = (c >> 2) & 3;
    out[0] = ((c >> 1) & 1) << 1 | (c & 1 & ~(c >> 1));
  }
}

struct TritTable {
  uint8_t bits[6][243] = {};  // by how many there are and their digits, the first one the lowest

  constexpr TritTable() {
    for (uint32_t n = 1; n <= 5; ++n) {
      for (uint32_t t = 1u << kTritBits[n]; t-- > 0;) {
        uint32_t digits[5] = {}, index = 0;
        ReadTrits(t, digits);
        for (uint32_t i = n; i-- > 0;)
          index = index * 3 + digits[i];
        bits[n][index] = uint8_t(t);
      }
    }
  }
};
constexpr TritTable kTrits;

// 'count' values of 3 << kBits levels as the format lists them: each one's bits, then its share of its five's trits.
template <uint32_t kBits, typename Put>
void WriteTrits(const uint8_t *values, uint32_t count, Put put) {
  constexpr uint32_t kFrom[5] = {0, 2, 4, 5, 7}, kSize[5] = {2, 2, 1, 2, 1};
  uint32_t at = 0;
  for (uint32_t i = 0; i < count; i += 5) {
    const uint32_t n = std::min(5u, count - i);
    uint32_t digits = 0;
    for (uint32_t k = n; k-- > 0;)
      digits = digits * 3 + (values[i + k] >> kBits);
    const uint32_t trits = kTrits.bits[n][digits];
    for (uint32_t k = 0; k < n; ++k) {
      put(at, values[i + k] & ((1u << kBits) - 1));
      put(at + kBits, (trits >> kFrom[k]) & ((1u << kSize[k]) - 1));
      at += kBits + kSize[k];
    }
  }
}

// Endpoints of 3 << kBits levels: what the decoder makes of each, and the nearest to each byte.
template <uint32_t kBits>
struct Levels {
  static constexpr uint32_t kCount = 3u << kBits;
  uint8_t value[kCount] = {};
  uint8_t nearest[256] = {};

  constexpr Levels() {
    static_assert(kBits == 4 || kBits == 6);
    for (uint32_t v = 0; v < kCount; ++v) {
      const uint32_t rest = (v & ((1u << kBits) - 1)) >> 1, repeated = v & 1 ? 0x1FF : 0;
      const uint32_t spread = kBits == 4 ? rest << 6 | rest : rest << 4 | rest >> 4;
      const uint32_t t = ((v >> kBits) * (kBits == 4 ? 22 : 5) + spread) ^ repeated;
      value[v] = uint8_t((repeated & 0x80) | (t >> 2));
    }
    for (uint32_t b = 0; b < 256; ++b) {
      uint32_t best = 256;
      for (uint32_t v = 0; v < kCount; ++v) {
        const uint32_t away = value[v] > b ? value[v] - b : b - value[v];
        if (away < best) {
          best = away;
          nearest[b] = uint8_t(v);
        }
      }
    }
  }
};
constexpr Levels<4> kLevels48;
constexpr Levels<6> kLevels192;

// How far along its two ends each weight is, in 64ths.
constexpr int kFour[4] = {0, 21, 43, 64};
constexpr int kEight[8] = {0, 9, 18, 27, 37, 46, 55, 64};

constexpr int Between(int from, int to, int along) { return (from * (64 - along) + to * along + 32) >> 6; }
constexpr int Square(int v) { return v * v; }

struct Rgb {
  int c[3];
  int Sum() const { return c[0] + c[1] + c[2]; }
  int Error(const Rgb &o) const { return Square(c[0] - o.c[0]) + Square(c[1] - o.c[1]) + Square(c[2] - o.c[2]); }
};

Rgb Widen(uint32_t c565) {
  const int r = int(c565 >> 11) & 31, g = int(c565 >> 5) & 63, b = int(c565) & 31;
  return {{r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2}};
}

Rgb Mix(const Rgb &a, const Rgb &b, int along) {
  return {{Between(a.c[0], b.c[0], along), Between(a.c[1], b.c[1], along), Between(a.c[2], b.c[2], along)}};
}

// A DXT colour block's sixteen 2-bit indices (0 and 1 the ends, 2 a third of the way from 0, 3 two) as places along
// the ends, 0 to 3.
uint32_t Places(uint32_t indices) {
  const uint32_t low = indices & 0x55555555u, high = (indices >> 1) & 0x55555555u;
  return low << 1 | (low ^ high);
}

// (The first end is the one with the smaller sum: the other way round the decoder reads the colours as another kind.)

// Two colours, each with an alpha, and four places between them: whole bytes and the DXT block's own places.
void PutFour(Block &block, const Rgb &from, const Rgb &to, uint32_t alpha_from, uint32_t alpha_to, uint32_t places) {
  const bool turned = to.Sum() < from.Sum();
  const Rgb &a = turned ? to : from, &b = turned ? from : to;
  if (turned)
    std::swap(alpha_from, alpha_to);
  block.Put(0, kFourLevels | kRgbaEnds);
  block.Put(kEndsAt, uint64_t(a.c[0]) | uint64_t(b.c[0]) << 8 | uint64_t(a.c[1]) << 16 | uint64_t(b.c[1]) << 24 |
                         uint64_t(a.c[2]) << 32 | uint64_t(b.c[2]) << 40 | uint64_t(alpha_from) << 48 |
                         uint64_t(alpha_to) << 56);
  block.PutWeights(turned ? ~places : places);
}

// DXT1's three colours, the third halfway.
void PutThree(Block &block, const Rgb &from, const Rgb &to, uint32_t indices) {
  const bool turned = to.Sum() < from.Sum();
  const Rgb &a = turned ? to : from, &b = turned ? from : to;
  block.Put(0, kThreeLevels | kRgbaEnds);
  block.Put(kEndsAt, uint64_t(a.c[0]) | uint64_t(b.c[0]) << 8 | uint64_t(a.c[1]) << 16 | uint64_t(b.c[1]) << 24 |
                         uint64_t(a.c[2]) << 32 | uint64_t(b.c[2]) << 40 | uint64_t(0xFFFF) << 48);
  uint8_t place[16];
  for (uint32_t i = 0; i < 16; ++i) {
    const uint32_t index = (indices >> (2 * i)) & 3;
    const uint32_t along = index == 0 ? 0 : index == 1 ? 2 : 1;
    place[i] = uint8_t(turned ? 2 - along : along);
  }
  uint64_t weights = 0;
  WriteTrits<0>(place, 16, [&](uint32_t at, uint32_t bits) { weights |= uint64_t(bits) << at; });
  block.PutWeights(weights);
}

// Two colours with four places between them, and an alpha apart with its own four: ends of 48 levels.
void PutTwoPlanes(Block &block, Rgb from, Rgb to, uint32_t places, const int (&alpha)[2], const uint8_t (&alpha_place)[16]) {
  uint8_t ends[8];
  Rgb a, b;  // as the decoder will have them
  for (uint32_t c = 0; c < 3; ++c) {
    a.c[c] = kLevels48.value[kLevels48.nearest[from.c[c]]];
    b.c[c] = kLevels48.value[kLevels48.nearest[to.c[c]]];
  }
  if (b.Sum() < a.Sum()) {
    std::swap(from, to);
    places = ~places;
  }
  for (uint32_t c = 0; c < 3; ++c) {
    ends[c * 2] = kLevels48.nearest[from.c[c]];
    ends[c * 2 + 1] = kLevels48.nearest[to.c[c]];
  }
  ends[6] = kLevels48.nearest[alpha[0]];
  ends[7] = kLevels48.nearest[alpha[1]];
  block.Put(0, kFourLevels | kTwoPlanes | kRgbaEnds | uint64_t(3) << kSecondPlaneAt);
  WriteTrits<4>(ends, 8, [&](uint32_t at, uint32_t bits) { block.Put(kEndsAt + at, bits); });
  uint64_t weights = 0;  // the planes' by turns
  for (uint32_t i = 0; i < 16; ++i)
    weights |= uint64_t(((places >> (2 * i)) & 3) | uint32_t(alpha_place[i]) << 2) << (4 * i);
  block.PutWeights(weights);
}

// One colour and an alpha of eight places: ends of 192 levels.
void PutOneColour(Block &block, const Rgb &colour, const int (&alpha)[2], const uint8_t (&alpha_place)[16]) {
  uint8_t ends[8];
  for (uint32_t c = 0; c < 3; ++c)
    ends[c * 2] = ends[c * 2 + 1] = kLevels192.nearest[colour.c[c]];
  ends[6] = kLevels192.nearest[alpha[0]];
  ends[7] = kLevels192.nearest[alpha[1]];
  block.Put(0, kEightLevels | kRgbaEnds);
  WriteTrits<6>(ends, 8, [&](uint32_t at, uint32_t bits) { block.Put(kEndsAt + at, bits); });
  uint64_t weights = 0;
  for (uint32_t i = 0; i < 16; ++i)
    weights |= uint64_t(alpha_place[i]) << (3 * i);
  block.PutWeights(weights);
}

// What an alpha's error counts: a flat part of a picture that is wholly opaque or transparent, and then is not, shows.
constexpr int Weight(int alpha) { return alpha == 0 || alpha == 255 ? 16 : 1; }

// Sixteen alphas between two ends, at 'kCount' places: the nearest of them for each, and the error's squares.
template <uint32_t kCount>
struct AlphaFit {
  int ends[2] = {};
  uint8_t place[16] = {};
  int error = 0;

  // The ends as the block's levels have them.
  void Try(int from, int to, const uint8_t (&alpha)[16]) {
    ends[0] = from;
    ends[1] = to;
    int value[kCount];
    if constexpr (kCount == 8) {
      for (uint32_t p = 0; p < 8; ++p)
        value[p] = Between(kLevels192.value[kLevels192.nearest[from]], kLevels192.value[kLevels192.nearest[to]], kEight[p]);
    } else {
      for (uint32_t p = 0; p < 4; ++p)
        value[p] = Between(kLevels48.value[kLevels48.nearest[from]], kLevels48.value[kLevels48.nearest[to]], kFour[p]);
    }
    error = 0;
    for (uint32_t i = 0; i < 16; ++i) {
      int best = 1 << 30;
      for (uint32_t p = 0; p < kCount; ++p) {
        const int e = Square(value[p] - alpha[i]);
        if (e < best) {
          best = e;
          place[i] = uint8_t(p);
        }
      }
      error += best * Weight(alpha[i]);
    }
  }
};

// Four places: from the block's lowest and highest alpha, then the ends that suit the places those gave.
AlphaFit<4> FitFour(int lowest, int highest, const uint8_t (&alpha)[16]) {
  AlphaFit<4> best;
  best.Try(lowest, highest, alpha);
  for (int turn = 0; turn < 2 && best.error; ++turn) {
    int aa = 0, ab = 0, bb = 0, ax = 0, bx = 0;
    for (uint32_t i = 0; i < 16; ++i) {
      const int b = kFour[best.place[i]], a = 64 - b, w = Weight(alpha[i]);
      aa += a * a * w;
      ab += a * b * w;
      bb += b * b * w;
      ax += a * alpha[i] * w;
      bx += b * alpha[i] * w;
    }
    const int64_t det = int64_t(aa) * bb - int64_t(ab) * ab;
    if (!det)
      break;
    const int64_t from = (int64_t(bb) * ax - int64_t(ab) * bx) * 64 / det;
    const int64_t to = (int64_t(aa) * bx - int64_t(ab) * ax) * 64 / det;
    AlphaFit<4> next;
    next.Try(int(std::clamp<int64_t>(from, 0, 255)), int(std::clamp<int64_t>(to, 0, 255)), alpha);
    if (next.error >= best.error)
      break;
    best = next;
  }
  return best;
}

// DXT1 with its fourth entry, transparent black, somewhere: exact with one colour more; with two or three, the alpha is
// exact and the colours and the black share a line, the best of three.
void PutWithBlack(Block &block, const Rgb &c0, const Rgb &c1, uint32_t indices) {
  const Rgb entries[4] = {c0, c1, Mix(c0, c1, 32), {{0, 0, 0}}};
  int texels[4] = {};
  uint32_t opaque = 0;  // four places: the last for a colour, the first for the black
  int alpha[2] = {0, 255};
  uint8_t alpha_place[16];
  for (uint32_t i = 0; i < 16; ++i) {
    const uint32_t index = (indices >> (2 * i)) & 3;
    ++texels[index];
    alpha_place[i] = index == 3 ? 0 : 3;
    opaque |= uint32_t(alpha_place[i]) << (2 * i);
  }
  const int used = (texels[0] != 0) + (texels[1] != 0) + (texels[2] != 0);
  if (used <= 1 || c0.Error(c1) == 0) {
    PutFour(block, entries[3], texels[1] ? c1 : texels[2] ? entries[2] : c0, 0, 255, opaque);
    return;
  }
  const Rgb lines[3][2] = {{entries[3], c0}, {entries[3], c1}, {c0, c1}};
  int best = 1 << 30;
  uint32_t best_line = 0, best_place[4] = {};
  for (uint32_t l = 0; l < 3; ++l) {
    int error = 0;
    uint32_t place[4] = {};
    for (uint32_t e = 0; e < 4; ++e) {
      if (!texels[e])
        continue;
      int nearest = 1 << 30;
      for (uint32_t p = 0; p < 4; ++p) {
        const int away = entries[e].Error(Mix(lines[l][0], lines[l][1], kFour[p]));
        if (away < nearest) {
          nearest = away;
          place[e] = p;
        }
      }
      error += nearest * texels[e];
    }
    if (error < best) {
      best = error;
      best_line = l;
      std::copy(std::begin(place), std::end(place), best_place);
    }
  }
  uint32_t places = 0;
  for (uint32_t i = 0; i < 16; ++i)
    places |= best_place[(indices >> (2 * i)) & 3] << (2 * i);
  PutTwoPlanes(block, lines[best_line][0], lines[best_line][1], places, alpha, alpha_place);
}

// A DXT3 or DXT5 block: its colour part always has four colours. 'alpha_from' and 'alpha_to': the DXT5 alpha's own ends
// when its eight levels lie evenly between them, or the lowest and the highest alpha.
void PutWithAlpha(Block &block, const uint8_t *colour, const uint8_t (&alpha)[16], int alpha_from, int alpha_to) {
  uint32_t indices;
  std::memcpy(&indices, colour + 4, 4);
  const Rgb c0 = Widen(uint32_t(colour[0]) | uint32_t(colour[1]) << 8), c1 = Widen(uint32_t(colour[2]) | uint32_t(colour[3]) << 8);
  const auto [lowest, highest] = std::minmax_element(std::begin(alpha), std::end(alpha));
  const uint32_t places = Places(indices);
  if (*lowest == *highest) {
    PutFour(block, c0, c1, *lowest, *lowest, places);
    return;
  }

  // One colour for all of it, the mean, when it has only one or what that costs is less than four levels of alpha do.
  int texels[4] = {};
  for (uint32_t i = 0; i < 16; ++i)
    ++texels[(places >> (2 * i)) & 3];
  Rgb entries[4], mean{};
  for (uint32_t p = 0; p < 4; ++p) {
    entries[p] = Mix(c0, c1, kFour[p]);
    for (uint32_t c = 0; c < 3; ++c)
      mean.c[c] += entries[p].c[c] * texels[p];
  }
  for (int &c : mean.c)
    c = (c + 8) >> 4;
  int one_error = 0;
  for (uint32_t p = 0; p < 4; ++p)
    one_error += entries[p].Error(mean) * texels[p];
  AlphaFit<8> eight;
  eight.Try(alpha_from, alpha_to, alpha);
  if (one_error != 0) {
    const AlphaFit<4> four = FitFour(*lowest, *highest, alpha);
    // (what 48 levels take from the colours: some 3 squared for each of 16 texels' three components)
    if (four.error + 48 * 3 < one_error + eight.error) {
      PutTwoPlanes(block, c0, c1, places, four.ends, four.place);
      return;
    }
  }
  PutOneColour(block, mean, eight.ends, eight.place);
}

} // namespace

void AstcFromBC1(const uint8_t *src, uint8_t *dst, uint32_t count) {
  for (uint32_t b = 0; b < count; ++b, src += 8, dst += 16) {
    const uint32_t c0 = uint32_t(src[0]) | uint32_t(src[1]) << 8, c1 = uint32_t(src[2]) | uint32_t(src[3]) << 8;
    uint32_t indices;
    std::memcpy(&indices, src + 4, 4);
    Block block;
    if (c0 > c1)
      PutFour(block, Widen(c0), Widen(c1), 255, 255, Places(indices));
    else if (indices & (indices >> 1) & 0x55555555u)
      PutWithBlack(block, Widen(c0), Widen(c1), indices);
    else
      PutThree(block, Widen(c0), Widen(c1), indices);
    block.Store(dst);
  }
}

void AstcFromBC2(const uint8_t *src, uint8_t *dst, uint32_t count) {
  for (uint32_t b = 0; b < count; ++b, src += 16, dst += 16) {
    uint8_t alpha[16];
    for (uint32_t i = 0; i < 16; ++i)
      alpha[i] = uint8_t(((src[i / 2] >> (4 * (i & 1))) & 15) * 17);
    const auto [lowest, highest] = std::minmax_element(std::begin(alpha), std::end(alpha));
    Block block;
    PutWithAlpha(block, src + 8, alpha, *lowest, *highest);
    block.Store(dst);
  }
}

void AstcFromBC3(const uint8_t *src, uint8_t *dst, uint32_t count) {
  for (uint32_t b = 0; b < count; ++b, src += 16, dst += 16) {
    const int a0 = src[0], a1 = src[1];
    int level[8] = {a0, a1};
    if (a0 > a1) {
      for (int i = 1; i < 7; ++i)
        level[i + 1] = ((7 - i) * a0 + i * a1 + 3) / 7;
    } else {
      for (int i = 1; i < 5; ++i)
        level[i + 1] = ((5 - i) * a0 + i * a1 + 2) / 5;
      level[6] = 0;
      level[7] = 255;
    }
    uint64_t bits = 0;
    std::memcpy(&bits, src + 2, 6);
    uint8_t alpha[16];
    for (uint32_t i = 0; i < 16; ++i)
      alpha[i] = uint8_t(level[(bits >> (3 * i)) & 7]);
    int from = a0, to = a1;
    if (a0 <= a1) {
      const auto [lowest, highest] = std::minmax_element(std::begin(alpha), std::end(alpha));
      from = *lowest;
      to = *highest;
    }
    Block block;
    PutWithAlpha(block, src + 8, alpha, from, to);
    block.Store(dst);
  }
}

} // namespace renut::gpu
