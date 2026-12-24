/**
 * @file    gpu/backend/native_window.h
 * @brief   The game window, found from the platform rather than the SDK.
 */
#pragma once

#include <cstdint>

#include <plume_render_interface.h>

namespace renut::gpu {

// Windows: the HWND of this process's game window (the SDK's SDL window).
// Linux: the Xlib display + window of the SDL window (plume's Linux Vulkan
// surface is Xlib, so SDL is pinned to its X11 driver).
bool GetNativeRenderWindow(plume::RenderWindow &out);

// The game window's client area, in pixels.
bool GetRenderWindowPixelSize(uint32_t &width, uint32_t &height);
#if defined(__APPLE__)
// macOS (2026-12-21): the game window shows nothing now (in another Space, minimized, hidden). macOS then gives its
// Metal layer no drawables, so a frame that waits for one hangs the GPU until the system kills it.
bool RenderWindowHidden();
// The size of the drawables the game window's CAMetalLayer gives now (its drawableSize), in pixels.
bool RenderLayerDrawableSize(uint32_t &width, uint32_t &height);
// Sets it. MoltenVK 1.4.1 (MVKSwapchain::initCAMetalLayer) leaves it 1x1 when a swapchain is made again at the same
// size while the old one has presents in flight (its flush of them, done after it set the new size): each swapchain
// build sets it back to the swapchain's size (BuildSwapChainTargets).
bool SetRenderLayerDrawableSize(uint32_t width, uint32_t height);
#endif

#if defined(__ANDROID__)
// mk9-lauta (2026-12-15): the activity's window now, without logging: null while the app is in the background (Android
// destroys the window then and makes a new one when it comes back; the swapchain must follow it).
plume::RenderWindow CurrentAndroidWindow();
#endif

} // namespace renut::gpu
