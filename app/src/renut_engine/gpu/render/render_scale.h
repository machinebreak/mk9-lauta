/**
 * @file    gpu/render/render_scale.h
 * @brief   Render resolution: host pixels per guest pixel.
 */
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace renut::gpu {

// Host pixels per guest pixel of a render target, and of what resolves from
// it, as one of a fixed set of ratios: the render resolutions
// (renut_resolution: 1x, 480p, 1080p, 1440p, 4K) and the targets that render
// finer than the rest (graphics_options.h: shadow maps at 4x, ambient
// occlusion at twice the resolution: 4/3, 6x). Code 0 is 1x, the scale of all
// content that is not rendered (guest textures). Shaders get the code in the
// descriptor index (kResolutionScaleShift) and have the same factors
// (renutTextureScale in shader_common.h).
// mk9-lauta (2026-12-25): a phone draws at 360p and 540p, never at 4K: there
// codes 4 and 6 are a half and three quarters, not 3 and 6, in the shaders too
// (spirv_adapt.h, SpirvTarget::small_scales).
struct RenderScale {
  static constexpr uint32_t kCount = 8;
  static constexpr uint32_t kNumerators[2][kCount] = {{1, 2, 3, 2, 3, 4, 6, 4}, {1, 2, 3, 2, 1, 4, 3, 4}};
  static constexpr uint32_t kDenominators[2][kCount] = {{1, 3, 2, 1, 1, 1, 1, 3}, {1, 3, 2, 1, 2, 1, 4, 3}};
#if defined(__ANDROID__)
  static constexpr bool kSmallDefault = true;
#else
  static constexpr bool kSmallDefault = false;
#endif
  static inline bool with_small = kSmallDefault;  // renut_small_scales: set before anything is drawn

  uint32_t code = 0;

  uint32_t Numerator() const { return kNumerators[with_small][code]; }
  uint32_t Denominator() const { return kDenominators[with_small][code]; }
  float Factor() const { return float(Numerator()) / float(Denominator()); }
  bool operator==(const RenderScale &) const = default;

  // A guest pixel edge in host pixels, to the nearest: rects that share an
  // edge in guest pixels share it in host pixels.
  int32_t Coord(int32_t guest) const {
    return int32_t(std::lround(double(guest) * Numerator() / Denominator()));
  }

  // A guest size in host pixels, 1 at least.
  uint32_t Size(uint32_t guest) const {
    return std::max<uint32_t>(uint32_t(Coord(int32_t(guest))), 1u);
  }

  // The scale of ratio numerator / denominator, if it is one of them.
  static bool FromRatio(uint32_t numerator, uint32_t denominator, RenderScale &out) {
    for (uint32_t c = 0; c < kCount; ++c) {
      if (uint64_t(numerator) * kDenominators[with_small][c] == uint64_t(kNumerators[with_small][c]) * denominator) {
        out.code = c;
        return true;
      }
    }
    return false;
  }

  // This scale times 'multiplier', or this one when that is not among them.
  RenderScale Times(uint32_t multiplier) const {
    RenderScale out = *this;
    FromRatio(Numerator() * multiplier, Denominator(), out);
    return out;
  }
};

} // namespace renut::gpu
