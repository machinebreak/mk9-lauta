/**
 * @file    gpu/backend/native_window.cpp
 */
#include "renut_engine/gpu/backend/native_window.h"

#include "renut_engine/gpu/log.h"

#if defined(_WIN32)
#include <windows.h>
#elif defined(__SWITCH__)
#include <switch.h>
#elif defined(__ANDROID__)
#include <android/native_window.h>
#include <dlfcn.h>

#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_video.h>
#elif defined(__APPLE__)

#include <objc/message.h>
#include <objc/runtime.h>
#include <SDL3/SDL_metal.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_video.h>
#else
#include <cstdlib>

#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_video.h>
#endif

namespace renut::gpu {

#if defined(_WIN32)

namespace {

// The process's visible top-level window, preferring SDL's window class (the
// SDK creates one window, through SDL).
BOOL CALLBACK FindGameWindow(HWND hwnd, LPARAM param) {
  DWORD pid = 0;
  GetWindowThreadProcessId(hwnd, &pid);
  if (pid != GetCurrentProcessId() || !IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER))
    return TRUE;
  auto *found = reinterpret_cast<HWND *>(param);
  wchar_t class_name[32] = {};
  GetClassNameW(hwnd, class_name, 32);
  if (wcscmp(class_name, L"SDL_app") == 0) {
    *found = hwnd;
    return FALSE;
  }
  if (!*found)
    *found = hwnd;
  return TRUE;
}

HWND FindGameHwnd() {
  HWND hwnd = nullptr;
  EnumWindows(FindGameWindow, reinterpret_cast<LPARAM>(&hwnd));
  return hwnd;
}

} // namespace

bool GetNativeRenderWindow(plume::RenderWindow &out) {
  out = static_cast<plume::RenderWindow>(FindGameHwnd());
  if (!out) {
    RGPU_ERROR("No game window yet");
    return false;
  }
  return true;
}

bool GetRenderWindowPixelSize(uint32_t &width, uint32_t &height) {
  const HWND hwnd = FindGameHwnd();
  RECT rect{};
  if (!hwnd || !GetClientRect(hwnd, &rect))
    return false;
  width = uint32_t(rect.right - rect.left);
  height = uint32_t(rect.bottom - rect.top);
  return true;
}

#elif defined(__SWITCH__)

// banjo-nx: the Switch has one window, libnx's default NWindow, which plume's VK_NN_vi_surface takes.
bool GetNativeRenderWindow(plume::RenderWindow &out) {
  out = nwindowGetDefault();
  if (!out) {
    RGPU_ERROR("No default NWindow");
    return false;
  }
  return true;
}

bool GetRenderWindowPixelSize(uint32_t &width, uint32_t &height) {
  NWindow *window = nwindowGetDefault();
  u32 w = 0, h = 0;
  if (!window || R_FAILED(nwindowGetDimensions(window, &w, &h)) || !w || !h)
    return false;
  width = w;
  height = h;
  return true;
}

#elif defined(__ANDROID__)

// mk9-lauta (2026-12-15): Android has one window, the activity's; plume's VK_KHR_android_surface takes its
// ANativeWindow, which SDL hands out while the app is in the foreground (none in the background).
namespace {

SDL_Window *FindGameSdlWindow() {
  int count = 0;
  SDL_Window **windows = SDL_GetWindows(&count);
  SDL_Window *sdl_window = (windows && count > 0) ? windows[0] : nullptr;
  SDL_free(windows);
  return sdl_window;
}

// mk9-lauta (2026-12-16): a new window asks the display for 60 Hz (the game's rate): a 90 or 120 Hz screen otherwise
// refreshes at its own rate for nothing, and paces 60 frames unevenly on some phones. ANativeWindow_setFrameRate is
// Android 11's (API 30): looked up, nothing on older ones.
void PreferGameRefreshRate(ANativeWindow *window) {
  static ANativeWindow *last = nullptr;
  if (window == last)
    return;
  last = window;  // (none while the app is in the background: one made after may be at the same address)
  if (!window)
    return;
  using SetFrameRate = int32_t (*)(ANativeWindow *, float, int8_t);
  static void *const android = dlopen("libandroid.so", RTLD_NOW);
  static const auto set_frame_rate =
      reinterpret_cast<SetFrameRate>(android ? dlsym(android, "ANativeWindow_setFrameRate") : nullptr);
  if (!set_frame_rate) {
    RGPU_INFO("Display: the system cannot be asked for 60 Hz (ANativeWindow_setFrameRate is Android 11's)");
    return;
  }
  constexpr int8_t kFixedSource = 1;  // ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_FIXED_SOURCE: content at a fixed rate
  const int32_t result = set_frame_rate(window, 60.0f, kFixedSource);
  RGPU_INFO("Display: 60 Hz asked for the game's window ({})", result == 0 ? "accepted" : "refused");
}

ANativeWindow *FindNativeWindow() {
  SDL_Window *sdl_window = FindGameSdlWindow();
  if (!sdl_window)
    return nullptr;
  auto *window = static_cast<ANativeWindow *>(SDL_GetPointerProperty(
      SDL_GetWindowProperties(sdl_window), SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, nullptr));
  PreferGameRefreshRate(window);
  return window;
}

} // namespace

plume::RenderWindow CurrentAndroidWindow() { return FindNativeWindow(); }

bool GetNativeRenderWindow(plume::RenderWindow &out) {
  out = FindNativeWindow();
  if (!out) {
    RGPU_ERROR("No Android window for the Vulkan surface (the app is not in the foreground)");
    return false;
  }
  return true;
}

bool GetRenderWindowPixelSize(uint32_t &width, uint32_t &height) {
  ANativeWindow *window = FindNativeWindow();
  if (!window)
    return false;
  const int32_t w = ANativeWindow_getWidth(window), h = ANativeWindow_getHeight(window);
  if (w <= 0 || h <= 0)
    return false;
  width = uint32_t(w);
  height = uint32_t(h);
  return true;
}

#elif defined(__APPLE__)

namespace {

// The app owns one window.
SDL_Window *FindGameSdlWindow() {
  int count = 0;
  SDL_Window **windows = SDL_GetWindows(&count);
  SDL_Window *sdl_window = (windows && count > 0) ? windows[0] : nullptr;
  SDL_free(windows);
  return sdl_window;
}

} // namespace

// macOS: plume's Vulkan surface (MoltenVK's VK_EXT_metal_surface) is made on a CAMetalLayer: SDL's Metal view of the
// game window gives it; the NSWindow is for the swapchain's size.
bool GetNativeRenderWindow(plume::RenderWindow &out) {
  SDL_Window *sdl_window = FindGameSdlWindow();
  if (!sdl_window) {
    RGPU_ERROR("No SDL window for the Vulkan surface");
    return false;
  }
  static SDL_MetalView view = nullptr;
  if (!view)
    view = SDL_Metal_CreateView(sdl_window);
  out.window = SDL_GetPointerProperty(SDL_GetWindowProperties(sdl_window), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER,
                                      nullptr);
  out.view = view ? SDL_Metal_GetLayer(view) : nullptr;
  if (!out.window || !out.view) {
    RGPU_ERROR("SDL window has no Cocoa window or Metal layer ({})", SDL_GetError());
    return false;
  }
  return true;
}

bool GetRenderWindowPixelSize(uint32_t &width, uint32_t &height) {
  SDL_Window *sdl_window = FindGameSdlWindow();
  int w = 0, h = 0;
  if (!sdl_window || !SDL_GetWindowSizeInPixels(sdl_window, &w, &h))
    return false;
  width = uint32_t(w);
  height = uint32_t(h);
  return true;
}

bool RenderLayerDrawableSize(uint32_t &width, uint32_t &height) {
  plume::RenderWindow window;
  if (!GetNativeRenderWindow(window) || !window.view)
    return false;
  // -[CAMetalLayer drawableSize]: a CGSize, returned in registers on arm64 (no objc_msgSend_stret there).
  struct Size {
    double width, height;
  };
  static SEL selector = sel_registerName("drawableSize");
  const Size size = reinterpret_cast<Size (*)(void *, SEL)>(objc_msgSend)(window.view, selector);
  width = uint32_t(size.width);
  height = uint32_t(size.height);
  return true;
}

bool SetRenderLayerDrawableSize(uint32_t width, uint32_t height) {
  plume::RenderWindow window;
  if (!GetNativeRenderWindow(window) || !window.view || !width || !height)
    return false;
  struct Size {
    double width, height;
  };
  static SEL selector = sel_registerName("setDrawableSize:");
  reinterpret_cast<void (*)(void *, SEL, Size)>(objc_msgSend)(window.view, selector, Size{double(width), double(height)});
  return true;
}

bool RenderWindowHidden() {
  SDL_Window *sdl_window = FindGameSdlWindow();
  if (!sdl_window)
    return false;
  return (SDL_GetWindowFlags(sdl_window) & (SDL_WINDOW_OCCLUDED | SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)) != 0;
}

#else

namespace {

// Runs before main, so before the SDK initialises SDL. plume builds its Vulkan
// surface with VK_KHR_xlib_surface, which needs the X11 video driver (XWayland
// on Wayland sessions). An explicit user setting is left alone.
[[maybe_unused]] const bool kPreferX11 = [] {
  setenv("SDL_VIDEO_DRIVER", "x11", 0);
  return true;
}();

// The app owns one window.
SDL_Window *FindGameSdlWindow() {
  int count = 0;
  SDL_Window **windows = SDL_GetWindows(&count);
  SDL_Window *sdl_window = (windows && count > 0) ? windows[0] : nullptr;
  SDL_free(windows);
  return sdl_window;
}

} // namespace

bool GetNativeRenderWindow(plume::RenderWindow &out) {
  SDL_Window *sdl_window = FindGameSdlWindow();
  if (!sdl_window) {
    RGPU_ERROR("No SDL window for the Vulkan surface");
    return false;
  }

  const SDL_PropertiesID props = SDL_GetWindowProperties(sdl_window);
  out.display = static_cast<Display *>(
      SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr));
  out.window = static_cast<Window>(
      SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
  if (!out.display || !out.window) {
    RGPU_ERROR("SDL window has no X11 handles (video driver '{}'); the Vulkan "
               "surface needs SDL_VIDEO_DRIVER=x11",
               SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "none");
    return false;
  }
  return true;
}

bool GetRenderWindowPixelSize(uint32_t &width, uint32_t &height) {
  SDL_Window *sdl_window = FindGameSdlWindow();
  int w = 0, h = 0;
  if (!sdl_window || !SDL_GetWindowSizeInPixels(sdl_window, &w, &h))
    return false;
  width = uint32_t(w);
  height = uint32_t(h);
  return true;
}

#endif

} // namespace renut::gpu
