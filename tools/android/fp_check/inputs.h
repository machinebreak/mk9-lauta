// The made-up numbers of fp_check and fn_check: the same on every machine.
//
// The input classes (what a register may hold), each one with everything of the ones before it:
//   0 normal   finite numbers a game has: zeros, small integers, 1/2^n, random mantissas of moderate exponents
//   1 extreme  the largest and smallest normal numbers, halfway cases of the rounding to single, 2^31 and 2^63 borders
//   2 denormal numbers under the smallest normal one
//   3 infinite the two infinities
//   4 nan      NaN of both signs, quiet and signalling
//   5 bits     anything
#pragma once

#include <bit>
#include <cstdint>

struct Rng {
  uint64_t s;
  uint64_t next() {
    s ^= s >> 12;
    s ^= s << 25;
    s ^= s >> 27;
    return s * 0x2545F4914F6CDD1Dull;
  }
  uint32_t below(uint32_t n) { return uint32_t((next() >> 32) * n >> 32); }
};

inline uint32_t RandomSingle(Rng& r, int cls) {
  const uint32_t sign = uint32_t(r.next() >> 63) << 31;
  const uint32_t mantissa = uint32_t(r.next() >> 41);
  int kind = int(r.below(uint32_t(cls) + 1));
  if (kind == 0 || r.below(3) == 0) {
    switch (r.below(8)) {
      case 0: return sign;                                                              // 0
      case 1: return std::bit_cast<uint32_t>(float(int(r.below(257)) - 128));           // small integers
      case 2: return sign | (uint32_t(127 - int(r.below(12))) << 23);                   // 1, 1/2, 1/4...
      case 3: return sign | 0x3F800000u;                                                // 1
      case 4: return sign | (uint32_t(120 + r.below(16)) << 23) | (mantissa & 0x7FF000);  // few mantissa bits
      default: return sign | (uint32_t(107 + r.below(40)) << 23) | mantissa;            // 2^-20 .. 2^20
    }
  }
  switch (kind) {
    case 1: {
      static const uint32_t edge[] = {0x7F7FFFFF, 0x00800000, 0x00800001, 0x4F000000, 0x4EFFFFFF, 0x4F800000, 0x4F7FFFFF,
                                      0x5F000000, 0x5EFFFFFF, 0x5F800000, 0x3F7FFFFF, 0x3F800001, 0x3F000000, 0x4B000000,
                                      0x4B7FFFFF, 0x4AFFFFFF, 0x20000000, 0x1FFFFFFF, 0x7E800000, 0x43000000, 0xC3000000};
      if (r.below(2)) return sign ^ edge[r.below(sizeof(edge) / 4)];
      return sign | (uint32_t(1 + r.below(254)) << 23) | mantissa;                      // any normal exponent
    }
    case 2: return sign | (r.below(2) ? mantissa : 1u + r.below(3));
    case 3: return sign | 0x7F800000u;
    case 4: return sign | 0x7F800000u | (r.below(2) ? 0x400000u : 0u) | (r.below(2) ? 0u : (mantissa & 0x3FFFFF)) | 1u * (r.below(2));
    default: return uint32_t(r.next() >> 32);
  }
}

inline uint64_t RandomDouble(Rng& r, int cls) {
  // most registers hold a single's value; the rest, doubles of their own
  if (r.below(4)) {
    const uint32_t bits = RandomSingle(r, cls);
    const uint32_t exponent = (bits >> 23) & 0xFF;
    const uint64_t sign = uint64_t(bits >> 31) << 63;
    const uint64_t fraction = uint64_t(bits & 0x7FFFFF) << 29;
    if (exponent == 0xFF) return sign | 0x7FF0000000000000ull | fraction;
    if (exponent) return sign | (uint64_t(exponent + 896) << 52) | fraction;
    if (!(bits & 0x7FFFFF)) return sign;
    return sign | std::bit_cast<uint64_t>(double(bits & 0x7FFFFF) * 0x1p-149);
  }
  const uint64_t sign = r.next() & 0x8000000000000000ull;
  const uint64_t mantissa = r.next() >> 12;
  switch (r.below(uint32_t(cls) + 1)) {
    case 0: return sign | (uint64_t(1003 + r.below(40)) << 52) | mantissa;
    case 1: {
      static const uint64_t edge[] = {0x41DFFFFFFFC00000ull, 0x41E0000000000000ull, 0x41DFFFFFFFE00000ull, 0x43E0000000000000ull,
                                      0x43DFFFFFFFFFFFFFull, 0x47EFFFFFE0000000ull, 0x47EFFFFFEFFFFFFFull, 0x47EFFFFFF0000000ull,
                                      0x3810000000000000ull, 0x380FFFFFFFFFFFFFull, 0x380FFFFFE0000000ull, 0x380FFFFFF0000000ull,
                                      0x36A0000000000000ull, 0x3690000000000000ull, 0x3690000000000001ull, 0x7FEFFFFFFFFFFFFFull,
                                      0x0010000000000000ull, 0x3FF0000010000000ull, 0x3FF0000010000001ull, 0x3FF0000030000000ull};
      if (r.below(2)) return sign ^ edge[r.below(sizeof(edge) / 8)];
      return sign | (uint64_t(1 + r.below(2046)) << 52) | mantissa;
    }
    case 2:
      if (r.below(3) == 0) return sign | mantissa;                                      // a denormal double
      return sign | (uint64_t(873 + r.below(24)) << 52) | mantissa;                     // a denormal single's range
    case 3: return sign | 0x7FF0000000000000ull;
    case 4: return sign | 0x7FF0000000000000ull | (r.below(2) ? 0x8000000000000ull : 0) | (mantissa >> 1) | 1;
    default: return r.next();
  }
}

inline uint64_t Seed(int op, int cls, int input) {
  uint64_t h = 0x9E3779B97F4A7C15ull * uint64_t(op + 1) ^ (uint64_t(cls) << 56) ^ (uint64_t(input) << 20) ^ 0x5851F42D4C957F2Dull;
  h ^= h >> 31;
  h *= 0xBF58476D1CE4E5B9ull;
  h ^= h >> 27;
  return h | 1;
}
