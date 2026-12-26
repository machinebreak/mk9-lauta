/**
 * @file    gpu/overlay/overlay_ui.cpp
 */
#include "renut_engine/gpu/overlay/overlay_ui.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"  // mk9-lauta: a finger's scroll (the hovered window), the text field's place

#include "renut_engine/gpu/backend/backend.h"
#include "renut_engine/gpu/log.h"
#include "renut_engine/gpu/backend/native_window.h"
#include "renut_engine/gpu/backend/video.h"

#include "renut_engine/gpu/backend/output_turn.h"  // mk9-lauta (2026-12-25)
#include "host_shaders/overlay_ps.spirv.h"
#include "host_shaders/overlay_vs.spirv.h"
#if defined(PLUME_DEKO3D)  // banjo-nx (2026-10-17): the deko3d back end's
#include "host_shaders/overlay_ps.deko3d.h"
#include "host_shaders/overlay_vs.deko3d.h"
#endif
#if defined(_WIN32)
#include "host_shaders/overlay_ps.dxil.h"
#include "host_shaders/overlay_vs.dxil.h"
// mk9-lauta (2026-11-16): Direct3D 11's (FXC: const BYTE arrays, windows.h's type)
typedef unsigned char BYTE;
#include "host_shaders/overlay_ps.dxbc.h"
#include "host_shaders/overlay_vs.dxbc.h"

#include <windows.h>
#include <windowsx.h>
#elif (defined(__linux__) || defined(__APPLE__)) && !defined(__SWITCH__)
#include <string>

#include <unistd.h>

#include <SDL3/SDL.h>
#endif

namespace renut::gpu::overlay {

namespace {

std::mutex g_dialogs_mutex;
std::vector<Dialog *> g_dialogs;

ImGuiContext *g_context = nullptr;

ImFont *g_title_font = nullptr;
ImFont *g_strong_font = nullptr;

#if defined(_WIN32) || ((defined(__linux__) || defined(__APPLE__)) && !defined(__SWITCH__))
// mk9-lauta (2026-11-11, F1): the screens' fonts (app/thirdparty/barlow, SIL OFL 1.1; ~320 KB)
const unsigned char kBarlowRegular[] = {
#embed "../../../../thirdparty/barlow/Barlow-Regular.ttf"
};
const unsigned char kBarlowSemiBold[] = {
#embed "../../../../thirdparty/barlow/Barlow-SemiBold.ttf"
};
const unsigned char kBarlowCondensedBold[] = {
#embed "../../../../thirdparty/barlow/BarlowCondensed-Bold.ttf"
};
#endif

#if defined(_WIN32)
// One of the fonts above, at the screens' 18 pixels, and Segoe UI merged after it (its glyphs where it has none).
ImFont *AddEmbeddedFont(ImGuiIO &io, const unsigned char *data, size_t size, const char *name, bool segoe) {
  ImFontConfig config;
  config.FontDataOwnedByAtlas = false;  // static: the atlas must not free it
  std::snprintf(config.Name, sizeof(config.Name), "%s", name);
  ImFont *font = io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char *>(data), int(size), 18.0f, &config);
  if (font && segoe) {
    ImFontConfig merge;
    merge.MergeMode = true;
    std::snprintf(merge.Name, sizeof(merge.Name), "Segoe UI after %s", name);
    // 20: its letters as big as Barlow's at 18 (a pixel size is ascent + descent: Segoe UI's line is taller for its
    // letters, 1.33 em against 1.2)
    io.Fonts->AddFontFromFileTTF("C:/Windows/Fonts/segoeui.ttf", 20.0f, &merge);
  }
  return font;
}
#elif (defined(__linux__) || defined(__APPLE__)) && !defined(__SWITCH__)
// The distribution's font for what Barlow lacks (a player's name in another alphabet), as Segoe UI on Windows: DejaVu
// Sans or Noto Sans where they usually are (Debian and Ubuntu, Arch and SteamOS, Fedora), at the size that makes its
// letters as big as Barlow's at 18. Null: none (Barlow alone).
struct FallbackFont {
  const char *path = nullptr;
  float size = 18.0f;
};
FallbackFont FindFallbackFont() {
  static const FallbackFont kFonts[] = {
      {"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", 18.0f},
      {"/usr/share/fonts/TTF/DejaVuSans.ttf", 18.0f},
      {"/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf", 18.0f},
      {"/usr/share/fonts/dejavu/DejaVuSans.ttf", 18.0f},
      {"/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf", 20.0f},
      {"/usr/share/fonts/noto/NotoSans-Regular.ttf", 20.0f},
      {"/usr/share/fonts/google-noto/NotoSans-Regular.ttf", 20.0f},
  };
  for (const FallbackFont &font : kFonts) {
    if (access(font.path, R_OK) == 0)
      return font;
  }
  return {};
}

ImFont *AddEmbeddedFont(ImGuiIO &io, const unsigned char *data, size_t size, const char *name,
                        const FallbackFont &fallback) {
  ImFontConfig config;
  config.FontDataOwnedByAtlas = false;  // static: the atlas must not free it
  std::snprintf(config.Name, sizeof(config.Name), "%s", name);
  ImFont *font = io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char *>(data), int(size), 18.0f, &config);
  if (font && fallback.path) {
    ImFontConfig merge;
    merge.MergeMode = true;
    std::snprintf(merge.Name, sizeof(merge.Name), "system font after %s", name);
    io.Fonts->AddFontFromFileTTF(fallback.path, fallback.size, &merge);
  }
  return font;
}
#endif

// Makes the overlay's context current for a scope and puts the previous one
// back. The overlay's ImGui copy has only this context; the scope keeps it
// correct should anything else in the executable make another.
class ContextScope {
public:
  ContextScope() : previous_(ImGui::GetCurrentContext()) { ImGui::SetCurrentContext(g_context); }
  ~ContextScope() { ImGui::SetCurrentContext(previous_); }

private:
  ImGuiContext *previous_;
};

// A built frame, in display pixels.
struct Command {
  ImVec4 clip;
  ImTextureID texture = ImTextureID_Invalid;
  uint32_t index_offset = 0;
  uint32_t index_count = 0;
  uint32_t vertex_offset = 0;
};
struct Frame {
  float width = 0.0f;
  float height = 0.0f;
  std::vector<ImDrawVert> vertices;
  std::vector<ImDrawIdx> indices;
  std::vector<Command> commands;
  uint64_t serial = 0;  // mk9-lauta (2026-12-22): the same while the builds draw the same (HasNews)
};

// Whether two builds draw the same picture.
bool SamePicture(const Frame &a, const Frame &b) {
  const auto same = [](const auto &x, const auto &y) {
    return x.size() == y.size() && (x.empty() || std::memcmp(x.data(), y.data(), x.size() * sizeof(x[0])) == 0);
  };
  return a.width == b.width && a.height == b.height &&
         std::equal(a.commands.begin(), a.commands.end(), b.commands.begin(), b.commands.end(),
                    [](const Command &x, const Command &y) {
                      return x.texture == y.texture && x.index_offset == y.index_offset &&
                             x.index_count == y.index_count && x.vertex_offset == y.vertex_offset &&
                             x.clip.x == y.clip.x && x.clip.y == y.clip.y && x.clip.z == y.clip.z && x.clip.w == y.clip.w;
                    }) &&
         same(a.vertices, b.vertices) && same(a.indices, b.indices);
}
// What ImGui asked of its textures (font atlas pages) since the renderer last
// looked: the whole texture again for a creation or an update.
struct TextureRequest {
  ImTextureID id = ImTextureID_Invalid;
  bool destroy = false;
  uint32_t width = 0;
  uint32_t height = 0;
  std::vector<uint8_t> rgba;
};

// The latest frame and the texture requests not yet applied; both the window
// thread (building) and the presenting thread (drawing) take it.
std::mutex g_frame_mutex;
Frame g_frame;
uint64_t g_drawn_serial = 0;  // the frame the last present drew
std::vector<TextureRequest> g_texture_requests;
ImTextureID g_next_texture = 1;
std::chrono::steady_clock::time_point g_last_build;

// Honours the build's texture requests (window thread, g_frame_mutex held):
// the pixels are copied for the renderer, so ImGui may consider them done.
void TakeTextureRequests(ImDrawData *data) {
  if (!data->Textures)
    return;
  for (ImTextureData *texture : *data->Textures) {
    switch (texture->Status) {
    case ImTextureStatus_WantCreate:
    case ImTextureStatus_WantUpdates: {
      if (texture->Status == ImTextureStatus_WantCreate)
        texture->SetTexID(g_next_texture++);
      TextureRequest request;
      request.id = texture->GetTexID();
      request.width = uint32_t(texture->Width);
      request.height = uint32_t(texture->Height);
      const size_t texels = size_t(request.width) * request.height;
      request.rgba.resize(texels * 4);
      const auto *pixels = static_cast<const uint8_t *>(texture->GetPixels());
      if (texture->Format == ImTextureFormat_RGBA32) {
        std::memcpy(request.rgba.data(), pixels, texels * 4);
      } else {  // Alpha8: white with the coverage as alpha
        for (size_t i = 0; i < texels; ++i) {
          request.rgba[i * 4 + 0] = request.rgba[i * 4 + 1] = request.rgba[i * 4 + 2] = 0xFF;
          request.rgba[i * 4 + 3] = pixels[i];
        }
      }
      g_texture_requests.push_back(std::move(request));
      texture->SetStatus(ImTextureStatus_OK);
      break;
    }
    case ImTextureStatus_WantDestroy: {
      TextureRequest request;
      request.id = texture->GetTexID();
      request.destroy = true;
      g_texture_requests.push_back(std::move(request));
      texture->SetTexID(ImTextureID_Invalid);
      texture->SetStatus(ImTextureStatus_Destroyed);
      break;
    }
    default:
      break;
    }
  }
}

// The window input queued since the last build, into the overlay's ImGui.
void ApplyQueuedInput(ImGuiIO &io);

// mk9-nx online (2026-11-08): a text field of the overlay has the keyboard (the online lobby's chat, a name): the
// window's key presses and characters go to it only, not on to the game (its releases still go, so no key stays down).
std::atomic<bool> g_wants_keyboard{false};
// mk9-lauta (2026-12-22): where that field is (its text line, in the window's pixels), and one the player left by putting
// the phone's keyboard away. UI thread.
ImGuiPlatformImeData g_text_field;
bool g_leave_text_field = false;

// mk9-lauta: the controller for the overlay's navigation, and the window's close.
std::atomic<PadReader> g_pad_reader{nullptr};
std::atomic<CloseFilter> g_close_filter{nullptr};
std::atomic<bool> g_close_now{false};

// The controller's state as ImGui's gamepad keys.
void ApplyPad(ImGuiIO &io) {
  const PadReader reader = g_pad_reader.load(std::memory_order_acquire);
  if (!reader)
    return;
  Pad pad;
  const bool have = reader(&pad);
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
  if (have)
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
  else
    io.BackendFlags &= ~ImGuiBackendFlags_HasGamepad;
  if (!have)
    pad = Pad{};
  const struct { uint16_t bit; ImGuiKey key; } buttons[] = {
      {0x0001, ImGuiKey_GamepadDpadUp},    {0x0002, ImGuiKey_GamepadDpadDown},
      {0x0004, ImGuiKey_GamepadDpadLeft},  {0x0008, ImGuiKey_GamepadDpadRight},
      {0x0010, ImGuiKey_GamepadStart},     {0x0020, ImGuiKey_GamepadBack},
      {0x0040, ImGuiKey_GamepadL3},        {0x0080, ImGuiKey_GamepadR3},
      {0x0100, ImGuiKey_GamepadL1},        {0x0200, ImGuiKey_GamepadR1},
      {0x1000, ImGuiKey_GamepadFaceDown},  {0x2000, ImGuiKey_GamepadFaceRight},
      {0x4000, ImGuiKey_GamepadFaceLeft},  {0x8000, ImGuiKey_GamepadFaceUp},
  };
  for (const auto &b : buttons)
    io.AddKeyEvent(b.key, (pad.buttons & b.bit) != 0);
  io.AddKeyAnalogEvent(ImGuiKey_GamepadL2, pad.lt > 30, pad.lt / 255.0f);
  io.AddKeyAnalogEvent(ImGuiKey_GamepadR2, pad.rt > 30, pad.rt / 255.0f);
  // the left stick, past a dead zone
  auto axis = [&](ImGuiKey key, float v) {
    const float dead = 0.30f;
    const float a = v > dead ? (v - dead) / (1.0f - dead) : 0.0f;
    io.AddKeyAnalogEvent(key, a > 0.10f, a);
  };
  const float lx = pad.lx / 32767.0f, ly = pad.ly / 32767.0f;
  axis(ImGuiKey_GamepadLStickLeft, -lx);
  axis(ImGuiKey_GamepadLStickRight, lx);
  axis(ImGuiKey_GamepadLStickUp, ly);
  axis(ImGuiKey_GamepadLStickDown, -ly);
}

bool g_drag_kept = false;  // KeepDrag, in the last frame

#if defined(__ANDROID__)
// mk9-lauta (2026-12-26): a finger's scroll, as every phone's lists: whatever is under the finger, once it goes up or
// down; let go while it moves, the list goes on and slows down. (2026-12-15: ImGui scrolls only with a wheel or its thin
// scrollbar; that first one stayed still when the finger came down on a button, and the right half of the options is
// buttons: where the thumb is.)
void ScrollByFinger(ImGuiIO &io) {
  static ImGuiID window = 0;    // the one that scrolls
  static bool dragging = false;
  static float speed = 0.0f;    // pixels a second, down the list
  ImGuiContext &g = *GImGui;
  const bool kept = std::exchange(g_drag_kept, false);
  if (io.MouseSource != ImGuiMouseSource_TouchScreen) {
    speed = 0.0f;
    dragging = false;
    return;
  }
  if (ImGui::IsMouseClicked(0)) {  // (a touch stops a list on its way)
    speed = 0.0f;
    dragging = false;
    ImGuiWindow *w = g.HoveredWindow;
    while (w && !(w->ScrollMax.y > 0.0f) && w->ParentWindow)
      w = w->ParentWindow;  // a child that does not scroll: the window around it
    window = w && w->ScrollMax.y > 0.0f ? w->ID : 0;
  }
  ImGuiWindow *const w = window ? ImGui::FindWindowByID(window) : nullptr;
  if (!w || !w->WasActive) {
    window = 0;
    return;
  }
  const bool down = ImGui::IsMouseDown(0);
  if (down && !dragging && !kept && g.ActiveId != ImGui::GetWindowScrollbarID(w, ImGuiAxis_Y)) {
    const float dx = io.MousePos.x - io.MouseClickedPos[0].x, dy = io.MousePos.y - io.MouseClickedPos[0].y;
    if (std::fabs(dy) > FingerSlop() && std::fabs(dy) > std::fabs(dx)) {
      dragging = true;
      // the button under the finger takes no press; a text field being written in stays so
      if (g.ActiveId && g.ActiveId != g.InputTextState.ID)
        ImGui::ClearActiveID();
      g.MovingWindow = nullptr;
    }
  }
  if (down && dragging) {
    speed += (-io.MouseDelta.y / io.DeltaTime - speed) * std::min(1.0f, io.DeltaTime * 25.0f);
    ImGui::SetScrollY(w, ImClamp(w->Scroll.y - io.MouseDelta.y, 0.0f, w->ScrollMax.y));
  } else if (!down) {
    dragging = false;
    if (std::fabs(speed) < io.DisplaySize.y * 0.04f) {
      speed = 0.0f;
      return;
    }
    const float to = w->Scroll.y + speed * io.DeltaTime;
    ImGui::SetScrollY(w, ImClamp(to, 0.0f, w->ScrollMax.y));
    speed = to < 0.0f || to > w->ScrollMax.y ? 0.0f : speed * std::exp(-io.DeltaTime * 4.0f);
  }
}
#endif

// One overlay frame: the dialogs' widgets, turned into the frame the renderer
// draws. On the UI thread.
void BuildFrame(float width, float height) {
  if (!g_context)
    return;
  ContextScope scope;
  ImGuiIO &io = ImGui::GetIO();
  const auto now = std::chrono::steady_clock::now();
  io.DisplaySize = ImVec2(std::max(width, 1.0f), std::max(height, 1.0f));
  io.DeltaTime = std::max(std::chrono::duration<float>(now - g_last_build).count(), 1.0e-4f);
  g_last_build = now;
  ApplyQueuedInput(io);
  ApplyPad(io);

  ImGui::NewFrame();
  if (g_leave_text_field) {
    ImGui::ClearActiveID();
    g_leave_text_field = false;
  }
#if defined(__ANDROID__)
  ScrollByFinger(io);
#endif
  {
    std::lock_guard lock(g_dialogs_mutex);
    for (Dialog *dialog : g_dialogs)
      dialog->Draw();
  }
  ImGui::Render();
  g_wants_keyboard.store(io.WantTextInput, std::memory_order_relaxed);
  g_text_field = GImGui->PlatformImeData;
  ImDrawData *data = ImGui::GetDrawData();

  std::lock_guard lock(g_frame_mutex);
  // Texture ids first: the commands name their textures by them.
  TakeTextureRequests(data);
  Frame frame;
  frame.width = io.DisplaySize.x;
  frame.height = io.DisplaySize.y;
  for (int n = 0; n < data->CmdListsCount; ++n) {
    const ImDrawList *list = data->CmdLists[n];
    const uint32_t vertex_base = uint32_t(frame.vertices.size());
    const uint32_t index_base = uint32_t(frame.indices.size());
    frame.vertices.insert(frame.vertices.end(), list->VtxBuffer.begin(), list->VtxBuffer.end());
    frame.indices.insert(frame.indices.end(), list->IdxBuffer.begin(), list->IdxBuffer.end());
    for (const ImDrawCmd &draw : list->CmdBuffer) {
      if (draw.UserCallback || !draw.ElemCount)
        continue;
      Command command;
      command.clip = ImVec4(draw.ClipRect.x - data->DisplayPos.x, draw.ClipRect.y - data->DisplayPos.y,
                            draw.ClipRect.z - data->DisplayPos.x, draw.ClipRect.w - data->DisplayPos.y);
      command.texture = draw.GetTexID();
      command.index_offset = index_base + draw.IdxOffset;
      command.index_count = draw.ElemCount;
      command.vertex_offset = vertex_base + draw.VtxOffset;
      frame.commands.push_back(command);
    }
  }
  frame.serial = SamePicture(frame, g_frame) ? g_frame.serial : g_frame.serial + 1;
  g_frame = std::move(frame);
}

// --- Window input and the build pump (Windows) ------------------------------

#if defined(_WIN32)

HWND g_window = nullptr;
WNDPROC g_original_proc = nullptr;
UIThreadRunner g_run_on_ui;
std::atomic<bool> g_build_pending{false};
std::atomic<bool> g_stop{true};
std::thread g_pump;

// A window message the overlay's ImGui takes, as it arrived, with the modifier
// keys as they were then. The window procedure queues them rather than touch
// ImGui: the window's thread need not be the UI thread.
struct InputMessage {
  UINT msg;
  WPARAM wparam;
  LPARAM lparam;
  bool ctrl, shift, alt;
};
// Enough for seconds of mouse movement; past it, while no build runs, input
// is dropped.
constexpr size_t kMaxQueuedInput = 4096;
std::mutex g_input_mutex;
std::vector<InputMessage> g_input;

ImGuiKey KeyFromVirtualKey(WPARAM vk) {
  if (vk >= 'A' && vk <= 'Z')
    return ImGuiKey(ImGuiKey_A + (vk - 'A'));
  if (vk >= '0' && vk <= '9')
    return ImGuiKey(ImGuiKey_0 + (vk - '0'));
  if (vk >= VK_F1 && vk <= VK_F12)
    return ImGuiKey(ImGuiKey_F1 + (vk - VK_F1));
  switch (vk) {
  case VK_TAB: return ImGuiKey_Tab;
  case VK_LEFT: return ImGuiKey_LeftArrow;
  case VK_RIGHT: return ImGuiKey_RightArrow;
  case VK_UP: return ImGuiKey_UpArrow;
  case VK_DOWN: return ImGuiKey_DownArrow;
  case VK_PRIOR: return ImGuiKey_PageUp;
  case VK_NEXT: return ImGuiKey_PageDown;
  case VK_HOME: return ImGuiKey_Home;
  case VK_END: return ImGuiKey_End;
  case VK_INSERT: return ImGuiKey_Insert;
  case VK_DELETE: return ImGuiKey_Delete;
  case VK_BACK: return ImGuiKey_Backspace;
  case VK_SPACE: return ImGuiKey_Space;
  case VK_RETURN: return ImGuiKey_Enter;
  case VK_ESCAPE: return ImGuiKey_Escape;
  default: return ImGuiKey_None;
  }
}

bool IsInputMessage(UINT msg) {
  switch (msg) {
  case WM_MOUSEMOVE:
  case WM_LBUTTONDOWN:
  case WM_LBUTTONUP:
  case WM_RBUTTONDOWN:
  case WM_RBUTTONUP:
  case WM_MBUTTONDOWN:
  case WM_MBUTTONUP:
  case WM_MOUSEWHEEL:
  case WM_MOUSEHWHEEL:
  case WM_KEYDOWN:
  case WM_KEYUP:
  case WM_SYSKEYDOWN:
  case WM_SYSKEYUP:
  case WM_CHAR:
  case WM_SETFOCUS:
  case WM_KILLFOCUS:
    return true;
  default:
    return false;
  }
}

void ApplyInput(ImGuiIO &io, const InputMessage &m) {
  switch (m.msg) {
  case WM_MOUSEMOVE:
    io.AddMousePosEvent(float(GET_X_LPARAM(m.lparam)), float(GET_Y_LPARAM(m.lparam)));
    break;
  case WM_LBUTTONDOWN:
  case WM_LBUTTONUP:
    io.AddMouseButtonEvent(0, m.msg == WM_LBUTTONDOWN);
    break;
  case WM_RBUTTONDOWN:
  case WM_RBUTTONUP:
    io.AddMouseButtonEvent(1, m.msg == WM_RBUTTONDOWN);
    break;
  case WM_MBUTTONDOWN:
  case WM_MBUTTONUP:
    io.AddMouseButtonEvent(2, m.msg == WM_MBUTTONDOWN);
    break;
  case WM_MOUSEWHEEL:
    io.AddMouseWheelEvent(0.0f, float(GET_WHEEL_DELTA_WPARAM(m.wparam)) / float(WHEEL_DELTA));
    break;
  case WM_MOUSEHWHEEL:
    io.AddMouseWheelEvent(-float(GET_WHEEL_DELTA_WPARAM(m.wparam)) / float(WHEEL_DELTA), 0.0f);
    break;
  case WM_KEYDOWN:
  case WM_KEYUP:
  case WM_SYSKEYDOWN:
  case WM_SYSKEYUP: {
    const bool down = m.msg == WM_KEYDOWN || m.msg == WM_SYSKEYDOWN;
    io.AddKeyEvent(ImGuiMod_Ctrl, m.ctrl);
    io.AddKeyEvent(ImGuiMod_Shift, m.shift);
    io.AddKeyEvent(ImGuiMod_Alt, m.alt);
    const ImGuiKey key = KeyFromVirtualKey(m.wparam);
    if (key != ImGuiKey_None)
      io.AddKeyEvent(key, down);
    break;
  }
  case WM_CHAR:
    if (m.wparam > 0 && m.wparam < 0x10000)
      io.AddInputCharacterUTF16(static_cast<unsigned short>(m.wparam));
    break;
  case WM_SETFOCUS:
  case WM_KILLFOCUS:
    io.AddFocusEvent(m.msg == WM_SETFOCUS);
    break;
  default:
    break;
  }
}

// Sees the game window's messages first: the overlay's input is queued for
// the next build, then everything goes on to the SDK.
LRESULT CALLBACK OverlayWindowProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
  if (msg == WM_SYSCHAR && wparam == VK_RETURN)
    return 0;  // Alt+Enter switches full screen (the options, options_ui.cpp): no menu beep
  if (IsInputMessage(msg)) {
    const InputMessage m{msg, wparam, lparam, GetKeyState(VK_CONTROL) < 0,
                         GetKeyState(VK_SHIFT) < 0, GetKeyState(VK_MENU) < 0};
    std::lock_guard lock(g_input_mutex);
    if (g_input.size() < kMaxQueuedInput)
      g_input.push_back(m);
  }
  if ((msg == WM_KEYDOWN || msg == WM_CHAR) && g_wants_keyboard.load(std::memory_order_relaxed))
    return 0;  // typed into the overlay
  // mk9-lauta: the window's close asks first (the filter's dialog), unless CloseNow sent it
  if (msg == WM_CLOSE && !g_close_now.load(std::memory_order_relaxed)) {
    if (const CloseFilter filter = g_close_filter.load(std::memory_order_acquire); filter && !filter())
      return 0;
  }
  return CallWindowProcW(g_original_proc, hwnd, msg, wparam, lparam);
}

void ApplyQueuedInput(ImGuiIO &io) {
  std::vector<InputMessage> input;
  {
    std::lock_guard lock(g_input_mutex);
    input.swap(g_input);
  }
  for (const InputMessage &m : input)
    ApplyInput(io, m);
}

// The pump's call, on the UI thread.
void BuildOnUIThread() {
  RECT rect{};
  GetClientRect(g_window, &rect);
  // mk9-nx online (2026-11-08): a minimized window has no client area; its overlay is laid out as the window was (or
  // at 1280x720), so what the dialogs place by the display's size stays in place (and test captures show it)
  static float last_w = 1280.0f, last_h = 720.0f;
  float w = float(rect.right - rect.left), h = float(rect.bottom - rect.top);
  if (w >= 2.0f && h >= 2.0f) {
    last_w = w;
    last_h = h;
  } else {
    w = last_w;
    h = last_h;
  }
  BuildFrame(w, h);
  g_build_pending.store(false, std::memory_order_release);
}

#elif (defined(__linux__) || defined(__APPLE__)) && !defined(__SWITCH__)

// --- Window input and the build pump (Linux) --------------------------------
// mk9-lauta (2026-11-13): the SDK's window is SDL's here. An SDL event filter sees its events before the SDK does
// (SDL_PushEvent asks the filter first, on the thread that pumps the window system's events): the overlay's input is
// queued for the next build, and a key typed into the overlay or a close the player has not confirmed is taken out,
// as Windows' window procedure does. The build runs on the UI thread (SDL's main thread here) every 16 ms.

UIThreadRunner g_run_on_ui;
std::atomic<bool> g_build_pending{false};
std::atomic<bool> g_stop{true};
std::thread g_pump;
SDL_EventFilter g_previous_filter = nullptr;
// mk9-lauta (2026-12-15, Android): the on-screen controls' finger handler (SetFingerHandler) and the one finger that is
// the overlay's mouse (SDL's touch-to-mouse is off where a handler is set: the controls' fingers must not click).
std::atomic<FingerHandler> g_finger_handler{nullptr};
SDL_FingerID g_mouse_finger = 0;
bool g_mouse_finger_down = false;
void *g_previous_userdata = nullptr;
std::atomic<SDL_WindowID> g_window_id{0};   // the game's window (0: not known yet, every window's events taken)
std::atomic<SDL_Window *> g_sdl_window{nullptr};
std::atomic<float> g_pixel_density{1.0f};   // window points to pixels (the overlay works in pixels, as on Windows)
bool g_text_input_ours = false;             // UI thread: SDL's text input switched on for the overlay's text field
thread_local bool t_close_refused = false;  // the close just refused: SDL's quit that follows it goes too

// An SDL event the overlay's ImGui takes, copied as it arrived.
struct InputEvent {
  uint32_t type = 0;
  float x = 0.0f, y = 0.0f;  // the mouse (window points), the wheel's amounts
  uint8_t button = 0;
  bool touch = false;  // mk9-lauta (2026-12-15): a finger's (ImGui's touch screen source: its click a frame later)
  SDL_Keycode key = 0;
  SDL_Keymod mod = 0;
  std::string text;
};
constexpr size_t kMaxQueuedInput = 4096;
std::mutex g_input_mutex;
std::vector<InputEvent> g_input;

// The game's window (SDL's first: the SDK has one), found on the UI thread.
SDL_Window *GameWindow() {
  SDL_Window *window = g_sdl_window.load(std::memory_order_acquire);
  if (window)
    return window;
  int count = 0;
  SDL_Window **windows = SDL_GetWindows(&count);
  window = windows && count > 0 ? windows[0] : nullptr;
  SDL_free(windows);
  if (window) {
    g_window_id.store(SDL_GetWindowID(window), std::memory_order_release);
    g_sdl_window.store(window, std::memory_order_release);
  }
  return window;
}

ImGuiKey KeyFromKeycode(SDL_Keycode key) {
  if (key >= SDLK_A && key <= SDLK_Z)
    return ImGuiKey(ImGuiKey_A + int(key - SDLK_A));
  if (key >= SDLK_0 && key <= SDLK_9)
    return ImGuiKey(ImGuiKey_0 + int(key - SDLK_0));
  if (key >= SDLK_F1 && key <= SDLK_F12)
    return ImGuiKey(ImGuiKey_F1 + int(key - SDLK_F1));
  switch (key) {
  case SDLK_TAB: return ImGuiKey_Tab;
  case SDLK_LEFT: return ImGuiKey_LeftArrow;
  case SDLK_RIGHT: return ImGuiKey_RightArrow;
  case SDLK_UP: return ImGuiKey_UpArrow;
  case SDLK_DOWN: return ImGuiKey_DownArrow;
  case SDLK_PAGEUP: return ImGuiKey_PageUp;
  case SDLK_PAGEDOWN: return ImGuiKey_PageDown;
  case SDLK_HOME: return ImGuiKey_Home;
  case SDLK_END: return ImGuiKey_End;
  case SDLK_INSERT: return ImGuiKey_Insert;
  case SDLK_DELETE: return ImGuiKey_Delete;
  case SDLK_BACKSPACE: return ImGuiKey_Backspace;
  case SDLK_SPACE: return ImGuiKey_Space;
  case SDLK_RETURN:
  case SDLK_KP_ENTER: return ImGuiKey_Enter;
  case SDLK_AC_BACK:  // mk9-lauta (2026-12-22): Android's back button closes the menu, as Esc
  case SDLK_ESCAPE: return ImGuiKey_Escape;
  default: return ImGuiKey_None;
  }
}

bool OurWindow(SDL_WindowID id) {
  const SDL_WindowID ours = g_window_id.load(std::memory_order_acquire);
  return !ours || id == ours;
}

void Queue(InputEvent &&e) {
  std::lock_guard lock(g_input_mutex);
  if (g_input.size() < kMaxQueuedInput)
    g_input.push_back(std::move(e));
}

// Sees every SDL event first: true lets it on to the SDK.
bool SDLCALL OverlayEventFilter(void *, SDL_Event *event) {
  bool keep = true;
  const bool typing = g_wants_keyboard.load(std::memory_order_relaxed);
  switch (event->type) {
  case SDL_EVENT_FINGER_DOWN:
  case SDL_EVENT_FINGER_MOTION:
  case SDL_EVENT_FINGER_UP:
  case SDL_EVENT_FINGER_CANCELED:
    if (const FingerHandler handler = g_finger_handler.load(std::memory_order_acquire)) {
      if (handler(*event)) {
        keep = false;  // an on-screen control's finger
        break;
      }
      // the overlay's mouse: the first finger that no control took (window points, as the mouse's events)
      int w = 0, h = 0;
      SDL_Window *window = SDL_GetWindowFromID(event->tfinger.windowID);
      if (!window || !SDL_GetWindowSize(window, &w, &h))
        break;
      const SDL_FingerID id = event->tfinger.fingerID;
      if (event->type == SDL_EVENT_FINGER_DOWN && !g_mouse_finger_down) {
        g_mouse_finger = id;
        g_mouse_finger_down = true;
      } else if (!g_mouse_finger_down || id != g_mouse_finger) {
        break;
      }
      InputEvent move;
      move.type = SDL_EVENT_MOUSE_MOTION;
      move.x = event->tfinger.x * float(w);
      move.y = event->tfinger.y * float(h);
      move.touch = true;
      Queue(std::move(move));
      if (event->type != SDL_EVENT_FINGER_MOTION) {
        InputEvent button;
        button.type = event->type == SDL_EVENT_FINGER_DOWN ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
        button.button = SDL_BUTTON_LEFT;
        button.touch = true;
        Queue(std::move(button));
        if (event->type != SDL_EVENT_FINGER_DOWN)
          g_mouse_finger_down = false;
      }
    }
    break;
  case SDL_EVENT_MOUSE_MOTION:
    if (OurWindow(event->motion.windowID)) {
      InputEvent e;
      e.type = event->type;
      e.x = event->motion.x;
      e.y = event->motion.y;
      Queue(std::move(e));
    }
    break;
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
  case SDL_EVENT_MOUSE_BUTTON_UP:
    if (OurWindow(event->button.windowID)) {
      InputEvent e;
      e.type = event->type;
      e.button = event->button.button;
      Queue(std::move(e));
    }
    break;
  case SDL_EVENT_MOUSE_WHEEL:
    if (OurWindow(event->wheel.windowID)) {
      InputEvent e;
      e.type = event->type;
      const float flip = event->wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1.0f : 1.0f;
      e.x = event->wheel.x * flip;
      e.y = event->wheel.y * flip;
      Queue(std::move(e));
    }
    break;
  case SDL_EVENT_KEY_DOWN:
  case SDL_EVENT_KEY_UP:
    if (OurWindow(event->key.windowID)) {
      InputEvent e;
      e.type = event->type;
      e.key = event->key.key;
      e.mod = event->key.mod;
      Queue(std::move(e));
      if (event->type == SDL_EVENT_KEY_DOWN && typing)
        keep = false;  // typed into the overlay (its releases still go on, so no key stays down)
    }
    break;
  case SDL_EVENT_TEXT_INPUT:
    if (OurWindow(event->text.windowID)) {
      InputEvent e;
      e.type = event->type;
      e.text = event->text.text ? event->text.text : "";
      Queue(std::move(e));
      if (typing)
        keep = false;
    }
    break;
  case SDL_EVENT_WINDOW_FOCUS_GAINED:
  case SDL_EVENT_WINDOW_FOCUS_LOST:
    if (OurWindow(event->window.windowID)) {
      InputEvent e;
      e.type = event->type;
      Queue(std::move(e));
    }
    break;
  case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
    // mk9-lauta: the window's close asks first (the filter's dialog), unless CloseNow sent it
    if (OurWindow(event->window.windowID) && !g_close_now.load(std::memory_order_relaxed)) {
      if (const CloseFilter filter = g_close_filter.load(std::memory_order_acquire); filter && !filter()) {
        keep = false;
        t_close_refused = true;  // SDL sends its quit right after this (the last window's close)
        return false;
      }
    }
    break;
  case SDL_EVENT_QUIT:
    // the quit SDL adds to a close just refused goes with it; any other (a signal: the session ending) goes on
    if (t_close_refused) {
      t_close_refused = false;
      return false;
    }
    break;
  default:
    break;
  }
  if (event->type != SDL_EVENT_QUIT)
    t_close_refused = false;
  if (keep && g_previous_filter)
    keep = g_previous_filter(g_previous_userdata, event);
  return keep;
}

void ApplyQueuedInput(ImGuiIO &io) {
  std::vector<InputEvent> input;
  {
    std::lock_guard lock(g_input_mutex);
    input.swap(g_input);
  }
#if defined(__ANDROID__)
  // mk9-lauta (2026-12-15): a quick finger tap (its down and up between two frames) keeps the button down for this
  // frame and lets it go at the next: with both at once the tabs took no click
  {
    bool down = false;
    for (size_t i = 0; i < input.size(); ++i) {
      if (input[i].type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
        down = true;
      } else if (input[i].type == SDL_EVENT_MOUSE_BUTTON_UP && down) {
        std::lock_guard lock(g_input_mutex);
        g_input.insert(g_input.begin(), std::make_move_iterator(input.begin() + std::ptrdiff_t(i)),
                       std::make_move_iterator(input.end()));
        input.resize(i);
        break;
      }
    }
  }
#endif
  const float density = g_pixel_density.load(std::memory_order_relaxed);
  for (const InputEvent &e : input) {
    switch (e.type) {
    case SDL_EVENT_MOUSE_MOTION:
      // mk9-lauta (2026-12-15): a finger: ImGui gives the item under it a frame to be hovered before the click
      io.AddMouseSourceEvent(e.touch ? ImGuiMouseSource_TouchScreen : ImGuiMouseSource_Mouse);
      io.AddMousePosEvent(e.x * density, e.y * density);
      break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: {
      const int button = e.button == SDL_BUTTON_LEFT ? 0 : e.button == SDL_BUTTON_RIGHT ? 1
                         : e.button == SDL_BUTTON_MIDDLE ? 2 : -1;
      if (button >= 0)
        io.AddMouseButtonEvent(button, e.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
      break;
    }
    case SDL_EVENT_MOUSE_WHEEL:
      io.AddMouseWheelEvent(-e.x, e.y);
      break;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP: {
      io.AddKeyEvent(ImGuiMod_Ctrl, (e.mod & SDL_KMOD_CTRL) != 0);
      io.AddKeyEvent(ImGuiMod_Shift, (e.mod & SDL_KMOD_SHIFT) != 0);
      io.AddKeyEvent(ImGuiMod_Alt, (e.mod & SDL_KMOD_ALT) != 0);
      const ImGuiKey key = KeyFromKeycode(e.key);
      if (key != ImGuiKey_None)
        io.AddKeyEvent(key, e.type == SDL_EVENT_KEY_DOWN);
      break;
    }
    case SDL_EVENT_TEXT_INPUT:
      io.AddInputCharactersUTF8(e.text.c_str());
      break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
    case SDL_EVENT_WINDOW_FOCUS_LOST:
      io.AddFocusEvent(e.type == SDL_EVENT_WINDOW_FOCUS_GAINED);
      break;
    default:
      break;
    }
  }
}

// The pump's call, on the UI thread (SDL's main thread).
void BuildOnUIThread() {
  SDL_Window *window = GameWindow();
  // a minimized window: laid out as the window was (or at 1280x720), as on Windows
  static float last_w = 1280.0f, last_h = 720.0f;
  float w = last_w, h = last_h;
  int pw = 0, ph = 0;
  if (window && !(SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) && SDL_GetWindowSizeInPixels(window, &pw, &ph) &&
      pw >= 2 && ph >= 2) {
    last_w = w = float(pw);
    last_h = h = float(ph);
  }
  if (window) {
    const float density = SDL_GetWindowPixelDensity(window);
    g_pixel_density.store(density > 0.0f ? density : 1.0f, std::memory_order_relaxed);
  }
  BuildFrame(w, h);
  // the overlay's text field: SDL gives typed characters (text input events) only while its text input is on
  const bool typing = g_wants_keyboard.load(std::memory_order_relaxed);
  if (window && typing && !g_text_input_ours && !SDL_TextInputActive(window)) {
    // (Android moves the game up when its keyboard would cover this: the line and, below it, the rest of the field)
    const SDL_Rect area{int(g_text_field.InputPos.x), int(g_text_field.InputPos.y), 1,
                        int(g_text_field.InputLineHeight * 1.75f)};
    SDL_SetTextInputArea(window, &area, 0);
    g_text_input_ours = SDL_StartTextInput(window);
  } else if (window && !typing && g_text_input_ours) {
    SDL_StopTextInput(window);
    g_text_input_ours = false;
#if defined(__ANDROID__)
  } else if (window && g_text_input_ours && !SDL_TextInputActive(window)) {
    // the back key put the keyboard away (SDL stopped the text input itself): the field goes with it, and a touch on it
    // brings both back
    g_text_input_ours = false;
    g_leave_text_field = true;
#endif
  }
  g_build_pending.store(false, std::memory_order_release);
}

#else

void ApplyQueuedInput(ImGuiIO &) {}

#endif

// --- Rendering (the presenting thread, State().mutex held) ------------------

struct OverlayTexture {
  std::unique_ptr<plume::RenderTexture> texture;
  std::unique_ptr<plume::RenderTextureView> view;
  uint32_t slot = kInvalidDescriptor;
};
std::unordered_map<ImTextureID, OverlayTexture> g_textures;
std::unique_ptr<plume::RenderShader> g_vs;
std::unique_ptr<plume::RenderShader> g_ps;
std::unique_ptr<plume::RenderPipeline> g_pipeline;
bool g_pipeline_failed = false;

const plume::RenderInputSlot kVertexSlot(0, sizeof(ImDrawVert),
                                         plume::RenderInputSlotClassification::PER_VERTEX_DATA);

void ReleaseTexture(OverlayTexture &t) {
  // Frames in flight may still sample it: retire rather than free.
  if (t.slot != kInvalidDescriptor)
    Video::FreeTextureSlotLocked(t.slot);
  Video::RetireLocked(std::move(t.view));
  Video::RetireLocked(std::move(t.texture));
  t.slot = kInvalidDescriptor;
}

void ApplyTextureRequests() {
  plume::RenderDevice *device = Video::Device();
  for (TextureRequest &request : g_texture_requests) {
    auto it = g_textures.find(request.id);
    if (it != g_textures.end()) {
      ReleaseTexture(it->second);
      g_textures.erase(it);
    }
    if (request.destroy || !request.width || !request.height)
      continue;
    OverlayTexture t;
    t.texture = device->createTexture(plume::RenderTextureDesc::Texture2D(
        request.width, request.height, 1, plume::RenderFormat::R8G8B8A8_UNORM));
    if (!t.texture)
      continue;
    t.texture->setName("renut overlay texture");
    t.view = t.texture->createTextureView(
        plume::RenderTextureViewDesc::Texture2D(plume::RenderFormat::R8G8B8A8_UNORM));
    t.slot = t.view ? Video::AllocateTextureSlotLocked() : kInvalidDescriptor;
    if (t.slot == kInvalidDescriptor ||
        !Video::UploadRGBA8Locked(t.texture.get(), request.width, request.height,
                                  request.rgba.data())) {
      ReleaseTexture(t);
      continue;
    }
    Video::SetTextureSlotLocked(t.slot, t.texture.get(), t.view.get());
    g_textures.emplace(request.id, std::move(t));
  }
  g_texture_requests.clear();
}

bool EnsurePipeline() {
  if (g_pipeline || g_pipeline_failed)
    return g_pipeline != nullptr;
  plume::RenderDevice *device = Video::Device();
  g_vs = CreateHostShader(device, RENUT_HOST_SHADER(overlay_vs), "overlay_vs");
  g_ps = CreateHostShader(device, RENUT_HOST_SHADER(overlay_ps), "overlay_ps", true);
  if (g_vs && g_ps) {
    const plume::RenderInputElement elements[] = {
        plume::RenderInputElement("POSITION", 0, 0, plume::RenderFormat::R32G32_FLOAT, 0,
                                  offsetof(ImDrawVert, pos)),
        plume::RenderInputElement("TEXCOORD", 0, 1, plume::RenderFormat::R32G32_FLOAT, 0,
                                  offsetof(ImDrawVert, uv)),
        plume::RenderInputElement("COLOR", 0, 2, plume::RenderFormat::R8G8B8A8_UNORM, 0,
                                  offsetof(ImDrawVert, col)),
    };
    plume::RenderGraphicsPipelineDesc desc;
    desc.pipelineLayout = State().utility_layout.get();
    desc.vertexShader = g_vs.get();
    desc.pixelShader = g_ps.get();
    desc.primitiveTopology = plume::RenderPrimitiveTopology::TRIANGLE_LIST;
    desc.cullMode = plume::RenderCullMode::NONE;
    desc.renderTargetCount = 1;
    desc.renderTargetFormat[0] = kSwapChainFormat;
    desc.renderTargetBlend[0] = plume::RenderBlendDesc::AlphaBlend();
    desc.depthTargetFormat = plume::RenderFormat::UNKNOWN;
    desc.inputSlots = &kVertexSlot;
    desc.inputSlotsCount = 1;
    desc.inputElements = elements;
    desc.inputElementsCount = 3;
    g_pipeline = device->createGraphicsPipeline(desc);
  }
  if (!g_pipeline) {
    RGPU_ERROR("Overlay pipeline creation failed");
    g_pipeline_failed = true;
  }
  return g_pipeline != nullptr;
}

} // namespace

ImFont *TitleFont() { return g_title_font; }

ImFont *StrongFont() { return g_strong_font; }

const unsigned char *EmbeddedFont(int which, size_t *size) {
#if defined(_WIN32) || ((defined(__linux__) || defined(__APPLE__)) && !defined(__SWITCH__))
  switch (which) {
  case 0: *size = sizeof(kBarlowRegular); return kBarlowRegular;
  case 1: *size = sizeof(kBarlowSemiBold); return kBarlowSemiBold;
  case 2: *size = sizeof(kBarlowCondensedBold); return kBarlowCondensedBold;
  default: break;
  }
#endif
  *size = 0;
  return nullptr;
}

float DpiScale() {
#if defined(_WIN32)
  if (g_window) {
    if (const UINT dpi = GetDpiForWindow(g_window); dpi >= 96)
      return float(dpi) / 96.0f;
  }
#elif (defined(__linux__) || defined(__APPLE__)) && !defined(__SWITCH__)
  if (SDL_Window *window = g_sdl_window.load(std::memory_order_acquire)) {
    if (const float scale = SDL_GetWindowDisplayScale(window); scale >= 1.0f)
      return scale;
  }
#endif
  return 1.0f;
}

bool Typing() { return g_wants_keyboard.load(std::memory_order_relaxed); }

void SetPadReader(PadReader reader) { g_pad_reader.store(reader, std::memory_order_release); }

void SetCloseFilter(CloseFilter filter) { g_close_filter.store(filter, std::memory_order_release); }

void CloseNow() {
#if defined(_WIN32)
  g_close_now.store(true, std::memory_order_relaxed);
  if (g_window)
    PostMessageW(g_window, WM_CLOSE, 0, 0);
#elif (defined(__linux__) || defined(__APPLE__)) && !defined(__SWITCH__)
  // as the window's X does: SDL's close request, then its quit (the last window)
  g_close_now.store(true, std::memory_order_relaxed);
  SDL_Event close{};
  close.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
  close.window.windowID = g_window_id.load(std::memory_order_acquire);
  SDL_PushEvent(&close);
  SDL_Event quit{};
  quit.type = SDL_EVENT_QUIT;
  SDL_PushEvent(&quit);
#endif
}

void AddDialog(Dialog *dialog) {
  std::lock_guard lock(g_dialogs_mutex);
  if (dialog && std::find(g_dialogs.begin(), g_dialogs.end(), dialog) == g_dialogs.end())
    g_dialogs.push_back(dialog);
}

void RemoveDialog(Dialog *dialog) {
  std::lock_guard lock(g_dialogs_mutex);
  std::erase(g_dialogs, dialog);
}

bool Start(UIThreadRunner run_on_ui_thread) {
#if defined(_WIN32) || ((defined(__linux__) || defined(__APPLE__)) && !defined(__SWITCH__))
  if (g_context)
    return true;
#if defined(_WIN32)
  plume::RenderWindow window{};
  if (!run_on_ui_thread || !GetNativeRenderWindow(window))
    return false;
  g_window = static_cast<HWND>(window);
#else
  if (!run_on_ui_thread)
    return false;
#endif
  g_run_on_ui = std::move(run_on_ui_thread);

  // CreateContext leaves any context that was current current.
  g_context = ImGui::CreateContext();
  {
    ContextScope scope;
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.BackendPlatformName = "renut";
    io.BackendRendererName = "renut";
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures;
    // mk9-lauta (2026-12-22): no list of windows to go through (Ctrl+Tab, the controller's X held): they are not that kind
    GImGui->ConfigNavWindowingWithGamepad = false;
    GImGui->ConfigNavWindowingKeyNext = GImGui->ConfigNavWindowingKeyPrev = 0;
#if (defined(__linux__) || defined(__APPLE__)) && !defined(__SWITCH__)
    // mk9-lauta (2026-11-17): the system's clipboard through SDL's (Dear ImGui's own on Linux is a buffer of its own:
    // "Copiar código" and Apóyame's Mercado Pago alias never left the overlay). The build runs on SDL's main thread.
    ImGuiPlatformIO &platform = ImGui::GetPlatformIO();
    platform.Platform_SetClipboardTextFn = [](ImGuiContext *, const char *text) { SDL_SetClipboardText(text); };
    platform.Platform_GetClipboardTextFn = [](ImGuiContext *) -> const char * {
      static std::string held;  // valid until the next call, as Dear ImGui asks
      char *text = SDL_GetClipboardText();
      held = text ? text : "";
      SDL_free(text);
      return held.c_str();
    };
#endif
    ImGui::StyleColorsDark();
    {
      // mk9-nx online (2026-11-08): the online screens' look: near-black panels, a dark red for what can be pressed and
      // a gold for what is chosen, rounded corners
      ImGuiStyle &style = ImGui::GetStyle();
      style.WindowRounding = 8.0f;
      style.ChildRounding = 6.0f;
      style.FrameRounding = 5.0f;
      style.PopupRounding = 6.0f;
      style.TabRounding = 5.0f;
      style.GrabRounding = 4.0f;
      style.ScrollbarRounding = 6.0f;
      style.WindowPadding = ImVec2(14.0f, 12.0f);
      style.FramePadding = ImVec2(8.0f, 5.0f);
      style.ItemSpacing = ImVec2(8.0f, 7.0f);
      style.WindowBorderSize = 1.0f;
      ImVec4 *c = style.Colors;
      const ImVec4 red(0.55f, 0.08f, 0.07f, 1.0f), red_hover(0.72f, 0.12f, 0.10f, 1.0f), red_active(0.85f, 0.18f, 0.12f, 1.0f);
      const ImVec4 gold(0.95f, 0.72f, 0.25f, 1.0f);
      // opaque (F1, 2026-11-11): the game's logos and texts showed through the lists
      c[ImGuiCol_WindowBg] = ImVec4(0.06f, 0.05f, 0.05f, 1.0f);
      c[ImGuiCol_ChildBg] = ImVec4(0.09f, 0.07f, 0.07f, 1.0f);
      c[ImGuiCol_PopupBg] = ImVec4(0.08f, 0.06f, 0.06f, 0.97f);
      c[ImGuiCol_Border] = ImVec4(0.45f, 0.30f, 0.12f, 0.55f);
      c[ImGuiCol_TitleBg] = ImVec4(0.22f, 0.04f, 0.04f, 1.0f);
      c[ImGuiCol_TitleBgActive] = ImVec4(0.38f, 0.06f, 0.05f, 1.0f);
      c[ImGuiCol_TitleBgCollapsed] = ImVec4(0.15f, 0.03f, 0.03f, 0.9f);
      c[ImGuiCol_FrameBg] = ImVec4(0.16f, 0.11f, 0.10f, 1.0f);
      c[ImGuiCol_FrameBgHovered] = ImVec4(0.26f, 0.15f, 0.12f, 1.0f);
      c[ImGuiCol_FrameBgActive] = ImVec4(0.34f, 0.18f, 0.12f, 1.0f);
      c[ImGuiCol_Button] = red;
      c[ImGuiCol_ButtonHovered] = red_hover;
      c[ImGuiCol_ButtonActive] = red_active;
      c[ImGuiCol_Header] = ImVec4(0.40f, 0.10f, 0.08f, 0.85f);
      c[ImGuiCol_HeaderHovered] = red_hover;
      c[ImGuiCol_HeaderActive] = red_active;
      c[ImGuiCol_Tab] = ImVec4(0.24f, 0.06f, 0.05f, 1.0f);
      c[ImGuiCol_TabHovered] = red_hover;
      c[ImGuiCol_TabSelected] = red;
      c[ImGuiCol_TabSelectedOverline] = gold;
      c[ImGuiCol_CheckMark] = gold;
      c[ImGuiCol_SliderGrab] = gold;
      c[ImGuiCol_SliderGrabActive] = ImVec4(1.0f, 0.82f, 0.40f, 1.0f);
      c[ImGuiCol_Separator] = ImVec4(0.45f, 0.30f, 0.12f, 0.45f);
      c[ImGuiCol_TableHeaderBg] = ImVec4(0.22f, 0.07f, 0.06f, 1.0f);
      c[ImGuiCol_TableRowBgAlt] = ImVec4(1.0f, 0.9f, 0.8f, 0.04f);
      c[ImGuiCol_TextSelectedBg] = ImVec4(0.75f, 0.45f, 0.10f, 0.45f);
      c[ImGuiCol_NavCursor] = gold;
      // mk9-lauta (2026-11-11, F1): the rest of the palette, so nothing is left in ImGui's blue
      c[ImGuiCol_ScrollbarBg] = ImVec4(0.05f, 0.04f, 0.04f, 0.60f);
      c[ImGuiCol_ScrollbarGrab] = ImVec4(0.36f, 0.12f, 0.09f, 1.0f);
      c[ImGuiCol_ScrollbarGrabHovered] = red_hover;
      c[ImGuiCol_ScrollbarGrabActive] = red_active;
      c[ImGuiCol_ResizeGrip] = ImVec4(0.95f, 0.72f, 0.25f, 0.20f);
      c[ImGuiCol_ResizeGripHovered] = ImVec4(0.95f, 0.72f, 0.25f, 0.60f);
      c[ImGuiCol_ResizeGripActive] = gold;
      c[ImGuiCol_SeparatorHovered] = ImVec4(0.95f, 0.72f, 0.25f, 0.70f);
      c[ImGuiCol_SeparatorActive] = gold;
      c[ImGuiCol_TabDimmed] = ImVec4(0.16f, 0.05f, 0.04f, 1.0f);
      c[ImGuiCol_TabDimmedSelected] = ImVec4(0.32f, 0.07f, 0.06f, 1.0f);
      c[ImGuiCol_TabDimmedSelectedOverline] = ImVec4(0.95f, 0.72f, 0.25f, 0.50f);
      c[ImGuiCol_PlotLines] = gold;
      c[ImGuiCol_PlotHistogram] = gold;
      c[ImGuiCol_PlotHistogramHovered] = ImVec4(1.0f, 0.82f, 0.40f, 1.0f);
      c[ImGuiCol_TextLink] = gold;
      c[ImGuiCol_DragDropTarget] = gold;
      c[ImGuiCol_NavWindowingHighlight] = ImVec4(0.95f, 0.72f, 0.25f, 0.70f);
      c[ImGuiCol_ModalWindowDimBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.55f);
      c[ImGuiCol_MenuBarBg] = ImVec4(0.12f, 0.06f, 0.05f, 1.0f);
      c[ImGuiCol_TableBorderStrong] = ImVec4(0.45f, 0.30f, 0.12f, 0.55f);
      c[ImGuiCol_TableBorderLight] = ImVec4(0.45f, 0.30f, 0.12f, 0.25f);
    }
    // mk9-lauta (2026-11-11, F1): the game's own fonts, inside the executable: Barlow for the text (the default),
    // Barlow SemiBold for what stands out, Barlow Condensed Bold for the titles (app/thirdparty/barlow, SIL OFL 1.1).
    // The same on every computer: before them the screens took Windows' Segoe UI, and where it is missing (Wine, the
    // Steam Deck) ImGui's own font, ASCII only, drew no accents. Segoe UI, where it is, comes after each for the glyphs
    // Barlow lacks (a player's name in another alphabet).
#if defined(_WIN32)
    const bool segoe = GetFileAttributesW(L"C:/Windows/Fonts/segoeui.ttf") != INVALID_FILE_ATTRIBUTES;
    io.FontDefault = AddEmbeddedFont(io, kBarlowRegular, sizeof(kBarlowRegular), "Barlow", segoe);
    g_strong_font = AddEmbeddedFont(io, kBarlowSemiBold, sizeof(kBarlowSemiBold), "Barlow SemiBold", segoe);
    g_title_font =
        AddEmbeddedFont(io, kBarlowCondensedBold, sizeof(kBarlowCondensedBold), "Barlow Condensed Bold", segoe);
#else
    const FallbackFont fallback = FindFallbackFont();
    io.FontDefault = AddEmbeddedFont(io, kBarlowRegular, sizeof(kBarlowRegular), "Barlow", fallback);
    g_strong_font = AddEmbeddedFont(io, kBarlowSemiBold, sizeof(kBarlowSemiBold), "Barlow SemiBold", fallback);
    g_title_font =
        AddEmbeddedFont(io, kBarlowCondensedBold, sizeof(kBarlowCondensedBold), "Barlow Condensed Bold", fallback);
    RGPU_INFO("Overlay fonts: Barlow{}{}", fallback.path ? ", then " : "", fallback.path ? fallback.path : "");
#endif
  }
  g_last_build = std::chrono::steady_clock::now();

#if defined(_WIN32)
  g_original_proc = reinterpret_cast<WNDPROC>(
      SetWindowLongPtrW(g_window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(OverlayWindowProc)));
#else
  SDL_GetEventFilter(&g_previous_filter, &g_previous_userdata);
  SDL_SetEventFilter(OverlayEventFilter, nullptr);
#endif

  // A frame every 16 ms, on the UI thread; one queued at a time.
  g_stop.store(false, std::memory_order_release);
  g_pump = std::thread([] {
    while (!g_stop.load(std::memory_order_acquire)) {
      if (!g_build_pending.exchange(true, std::memory_order_acq_rel))
        g_run_on_ui([] { BuildOnUIThread(); });
      std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
  });
  return true;
#else
  (void)run_on_ui_thread;
  return false;
#endif
}

void Stop() {
#if defined(_WIN32)
  g_stop.store(true, std::memory_order_release);
  if (g_pump.joinable())
    g_pump.join();
  if (g_window && g_original_proc &&
      GetWindowLongPtrW(g_window, GWLP_WNDPROC) == reinterpret_cast<LONG_PTR>(OverlayWindowProc)) {
    SetWindowLongPtrW(g_window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_original_proc));
  }
#elif (defined(__linux__) || defined(__APPLE__)) && !defined(__SWITCH__)
  g_stop.store(true, std::memory_order_release);
  if (g_pump.joinable())
    g_pump.join();
  SDL_EventFilter filter = nullptr;
  void *userdata = nullptr;
  if (SDL_GetEventFilter(&filter, &userdata) && filter == OverlayEventFilter)
    SDL_SetEventFilter(g_previous_filter, g_previous_userdata);
#endif
}

float FingerSlop() { return std::max(12.0f, ImGui::GetIO().DisplaySize.y * 0.018f); }
void KeepDrag() { g_drag_kept = true; }

void SetFingerHandler(FingerHandler handler) {
#if (defined(__linux__) || defined(__APPLE__)) && !defined(__SWITCH__)
  // the fingers are the handler's and the overlay's own mouse from now: SDL's touch-to-mouse would click under them
  SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, handler ? "0" : "1");
  g_finger_handler.store(handler, std::memory_order_release);
#else
  (void)handler;  // Windows: the window procedure has no fingers to share (touch on a PC is its mouse)
#endif
}

bool HasNews() {
  std::lock_guard lock(g_frame_mutex);
  return g_frame.serial != g_drawn_serial || !g_texture_requests.empty();
}

bool HasPicture() {
  std::lock_guard lock(g_frame_mutex);
  return !g_frame.commands.empty();
}

void DrawLocked(plume::RenderCommandList *cmd, uint32_t width, uint32_t height, uint32_t turn) {
  std::lock_guard lock(g_frame_mutex);
  g_drawn_serial = g_frame.serial;
  if (!g_texture_requests.empty())
    ApplyTextureRequests();
  const Frame &frame = g_frame;
  if (frame.commands.empty() || frame.width <= 0.0f || frame.height <= 0.0f || !EnsurePipeline())
    return;

  UploadRing &uploads = Video::UploadsLocked();
  UploadAllocation vertices;
  if (TurnSwaps(turn)) {
    vertices = uploads.Allocate(sizeof(ImDrawVert) * frame.vertices.size(), 16);
    if (vertices) {
      auto *out = static_cast<ImDrawVert *>(vertices.cpu);
      for (const ImDrawVert &v : frame.vertices)
        *out++ = ImDrawVert{ImVec2(v.pos.y, v.pos.x), v.uv, v.col};
    }
  } else {
    vertices = uploads.Upload(frame.vertices.data(), sizeof(ImDrawVert) * frame.vertices.size(), 16);
  }
  const UploadAllocation indices =
      uploads.Upload(frame.indices.data(), sizeof(ImDrawIdx) * frame.indices.size(), 16);
  if (!vertices || !indices)
    return;

  cmd->setViewports(TurnViewport(turn, width, height, plume::RenderViewport(0.0f, 0.0f, float(width), float(height))));
  cmd->setGraphicsPipelineLayout(State().utility_layout.get());
  cmd->setPipeline(g_pipeline.get());
  Video::BindUtilityTablesLocked(cmd);
  const plume::RenderVertexBufferView vertex_view(vertices.ref, vertices.size);
  cmd->setVertexBuffers(0, &vertex_view, 1, &kVertexSlot);
  const plume::RenderIndexBufferView index_view(
      indices.ref, indices.size,
      sizeof(ImDrawIdx) == 2 ? plume::RenderFormat::R16_UINT : plume::RenderFormat::R32_UINT);
  cmd->setIndexBuffer(&index_view);

  // Display pixels to clip space (y down), and to back buffer pixels for the
  // clip rectangles when the two differ in size.
  UtilityPush push{};
  push.scale[0] = 2.0f / frame.width;
  push.scale[1] = -2.0f / frame.height;
  push.translate[0] = -1.0f;
  push.translate[1] = 1.0f;
  TurnScale(turn, push.scale, push.translate);
  push.sampler_index = kLinearClampSamplerSlot;
  const float to_x = float(width) / frame.width;
  const float to_y = float(height) / frame.height;
  for (const Command &command : frame.commands) {
    auto it = g_textures.find(command.texture);
    if (it == g_textures.end())
      continue;
    const int32_t left = std::clamp(int32_t(command.clip.x * to_x), 0, int32_t(width));
    const int32_t top = std::clamp(int32_t(command.clip.y * to_y), 0, int32_t(height));
    const int32_t right = std::clamp(int32_t(command.clip.z * to_x + 0.5f), 0, int32_t(width));
    const int32_t bottom = std::clamp(int32_t(command.clip.w * to_y + 0.5f), 0, int32_t(height));
    if (right <= left || bottom <= top)
      continue;
    cmd->setScissors(TurnRect(turn, width, height, plume::RenderRect(left, top, right, bottom)));
    push.texture_index = it->second.slot;
    Video::PushUtilityLocked(cmd, push);
    cmd->drawIndexedInstanced(command.index_count, 1, command.index_offset,
                              int32_t(command.vertex_offset), 0);
  }
  cmd->setScissors(TurnRect(turn, width, height, plume::RenderRect(0, 0, int32_t(width), int32_t(height))));
}

} // namespace renut::gpu::overlay
