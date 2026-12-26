/**
 * mk9-lauta (2026-12-25): the picture turned for a phone's screen. The panel is made upright and the game is wide. With a
 * swapchain as wide as the window, Android turns each image by itself, on most phones with the GPU: one more pass over the
 * whole screen, every frame. A swapchain with the panel's own shape is shown as it is (plume SetVulkanSwapChainOutput), and
 * what is drawn to it is turned here: the picture, the overlay and the SDK's dialogs.
 *
 * turn: quarter turns, clockwise. A PC's is always 0, and nothing changes.
 */
#pragma once

#include <cstdint>
#include <utility>

#include <plume_render_interface.h>

namespace renut::gpu {

// The turned picture's vertices (VideoState::present_turned_pipeline), as the overlay's.
struct TurnedVertex {
  float x, y, u, v;
  uint32_t color;
};

// Whether a vertex's x and y change places (before TurnScale's numbers).
constexpr bool TurnSwaps(uint32_t turn) { return (turn & 1) != 0; }

// Positions become clip space as position * scale + translate, y up.
inline void TurnScale(uint32_t turn, float (&scale)[2], float (&translate)[2]) {
  const float sx = scale[0], sy = scale[1], tx = translate[0], ty = translate[1];
  switch (turn & 3) {
  case 1: scale[0] = sy, scale[1] = -sx, translate[0] = ty, translate[1] = -tx; break;    // (x, y) -> (y, -x)
  case 2: scale[0] = -sx, scale[1] = -sy, translate[0] = -tx, translate[1] = -ty; break;  // (-x, -y)
  case 3: scale[0] = -sy, scale[1] = sx, translate[0] = -ty, translate[1] = tx; break;    // (-y, x)
  default: break;
  }
}

// A rectangle of the picture (width x height as it is seen) in the turned image.
template <typename T> void TurnBox(uint32_t turn, T width, T height, T &left, T &top, T &right, T &bottom) {
  const T l = left, t = top, r = right, b = bottom;
  switch (turn & 3) {
  case 1: left = height - b, top = l, right = height - t, bottom = r; break;
  case 2: left = width - r, top = height - b, right = width - l, bottom = height - t; break;
  case 3: left = t, top = width - r, right = b, bottom = width - l; break;
  default: break;
  }
}

inline plume::RenderRect TurnRect(uint32_t turn, uint32_t width, uint32_t height, plume::RenderRect r) {
  TurnBox(turn, int32_t(width), int32_t(height), r.left, r.top, r.right, r.bottom);
  return r;
}

inline plume::RenderViewport TurnViewport(uint32_t turn, uint32_t width, uint32_t height, const plume::RenderViewport &v) {
  float l = v.x, t = v.y, r = v.x + v.width, b = v.y + v.height;
  TurnBox(turn, float(width), float(height), l, t, r, b);
  return plume::RenderViewport(l, t, r - l, b - t);
}

} // namespace renut::gpu
