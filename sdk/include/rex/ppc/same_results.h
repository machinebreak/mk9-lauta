/**
 * @file        ppc/same_results.h
 * @brief       The recompiled code's operations that C++ or the SIMD library leave different on AArch64 and x86-64
 *
 * Included last by intrinsics.h, so the generated code sees it. mk9-lauta (2026-12-23): online, a phone and a PC compute
 * the same fight, each on its own, and compare it: every instruction has to leave the same bits on both. What x86-64
 * gives is the reference (the published PC versions), and nothing here changes it: only AArch64's side is written again.
 * tools/android/fp_check runs every distinct instruction of the game on both and tells what is left apart.
 */

#pragma once

#include <climits>
#include <cstdint>

#include <simde/x86/sse.h>
#include <simde/x86/sse2.h>

#if defined(__aarch64__) || defined(_M_ARM64)
#include <arm_neon.h>
#endif

namespace rex::ppc {

#if defined(__aarch64__) || defined(_M_ARM64)

/// fnmadd, fnmsub (REX_NEGATE_RESULT below): the result negated after its rounding, so an exact zero gives -0. LLVM
/// matches -fma(a, b, c) with AArch64's FNMADD and FMSUB, which negate the operands instead and give +0 there: the sine
/// of 0 came out -0 on a PC and +0 on a phone. The empty asm keeps the negation an instruction of its own.
[[gnu::always_inline]] inline double NegateResult(double v) noexcept {
  __asm__("" : "+w"(v));
  return -v;
}

/// cvtsd2si and cvttsd2si, for fctid and fctidz: to the nearest with ties to even (the thread's rounding mode), where
/// the library rounds ties away from zero; and 2^63 itself gives INT64_MIN, as anything out of range on x86.
[[gnu::always_inline]] inline int64_t ConvertToInt64(simde__m128d a) noexcept {
  const double v = __builtin_rint(simde_mm_cvtsd_f64(a));
  return v < 0x1p63 ? vcvtd_s64_f64(v) : INT64_MIN;
}
[[gnu::always_inline]] inline int64_t TruncateToInt64(simde__m128d a) noexcept {
  const double v = simde_mm_cvtsd_f64(a);
  return v < 0x1p63 ? vcvtd_s64_f64(v) : INT64_MIN;
}

/// maxps and minps, for vmaxfp and vminfp (vector code: denormals flushed): x86 reads a denormal operand as a zero of
/// its sign and gives that zero back; the comparison and the selection here give the operand as it was.
[[gnu::always_inline]] inline simde__m128 FlushOperand(uint32x4_t bits) noexcept {
  const uint32x4_t number = vtstq_u32(bits, vdupq_n_u32(0x7F800000u));
  return simde__m128_from_neon_f32(
      vreinterpretq_f32_u32(vandq_u32(bits, vorrq_u32(number, vdupq_n_u32(0x80000000u)))));
}
[[gnu::always_inline]] inline simde__m128 MaxOperand(simde__m128 a, simde__m128 b) noexcept {
  const float32x4_t x = simde__m128_to_neon_f32(a), y = simde__m128_to_neon_f32(b);
  return FlushOperand(vbslq_u32(vcgtq_f32(x, y), vreinterpretq_u32_f32(x), vreinterpretq_u32_f32(y)));
}
[[gnu::always_inline]] inline simde__m128 MinOperand(simde__m128 a, simde__m128 b) noexcept {
  const float32x4_t x = simde__m128_to_neon_f32(a), y = simde__m128_to_neon_f32(b);
  return FlushOperand(vbslq_u32(vcltq_f32(x, y), vreinterpretq_u32_f32(x), vreinterpretq_u32_f32(y)));
}

#endif  // AArch64

}  // namespace rex::ppc

#if defined(__aarch64__) || defined(_M_ARM64)
#define REX_NEGATE_RESULT(x) (::rex::ppc::NegateResult(x))
// The generated code calls these by the library's names.
#undef simde_mm_cvtsd_si64
#undef simde_mm_cvttsd_si64
#undef simde_mm_max_ps
#undef simde_mm_min_ps
#define simde_mm_cvtsd_si64(a) (::rex::ppc::ConvertToInt64(a))
#define simde_mm_cvttsd_si64(a) (::rex::ppc::TruncateToInt64(a))
#define simde_mm_max_ps(a, b) (::rex::ppc::MaxOperand((a), (b)))
#define simde_mm_min_ps(a, b) (::rex::ppc::MinOperand((a), (b)))
#else
#define REX_NEGATE_RESULT(x) (-(x))
#endif
