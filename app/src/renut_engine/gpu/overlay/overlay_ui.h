/**
 * @file    gpu/overlay/overlay_ui.h
 * @brief   reNut's own overlay: an ImGui context of its own, fed from the game
 *          window's messages, built on the window's thread and drawn by the
 *          renderer into each presented frame.
 *
 * The overlay has a Dear ImGui of its own, compiled into the executable
 * (gpu.cmake): the SDK's copy in rexruntime has one current context, which
 * the SDK switches to its own from any thread. The frame is built on the
 * SDK's UI thread (a call the overlay's pump queues there 60 times a second);
 * the window's input is queued as it arrives and applied by the next build.
 * What a build produces is copied out, and Present draws the latest copy, so
 * neither thread waits for the other.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

#include <plume_render_interface.h>

struct ImFont;
union SDL_Event;

namespace renut::gpu::overlay {

// mk9-lauta (2026-11-11, F1): the screens' fonts, inside the executable (app/thirdparty/barlow): the default is
// Barlow Regular; these are Barlow Condensed Bold for titles and Barlow SemiBold for what stands out. nullptr before
// Start (ImGui::PushFont(nullptr, size) keeps the current font).
ImFont *TitleFont();
ImFont *StrongFont();
// mk9-lauta (2026-11-11, E6): the game window's scale in Windows' display settings (its DPI / 96: 1.25 at 125 %, 1.5
// at 150 %); 1 before Start or where Windows does not say.
float DpiScale();

// mk9-lauta (2026-11-13): the screens' Barlow fonts as embedded (0 regular, 1 semibold, 2 condensed bold), for what
// draws before the overlay exists (the Linux first start's installer). Null on the Switch.
const unsigned char *EmbeddedFont(int which, size_t *size);

// An overlay window. Draw builds its widgets, on the UI thread with the
// overlay's context current, once per overlay frame.
class Dialog {
public:
  virtual ~Dialog() = default;
  virtual void Draw() = 0;
};

// Any thread.
void AddDialog(Dialog *dialog);
void RemoveDialog(Dialog *dialog);

// Runs a function on the SDK's UI thread, later (WindowedAppContext::
// CallInUIThreadDeferred).
using UIThreadRunner = std::function<void(std::function<void()>)>;

// Once the window exists: takes the window's input and starts building frames
// through 'run_on_ui_thread'. Without a window it does nothing and returns false.
bool Start(UIThreadRunner run_on_ui_thread);
void Stop();

// Present, State().mutex held, the back buffer's framebuffer set: draws the
// latest overlay frame over it.
// turn: output_turn.h; width and height are the picture's as it is seen.
// mk9-lauta (2026-12-26): whether it has something on the screen.
bool HasPicture();
void DrawLocked(plume::RenderCommandList *cmd, uint32_t width, uint32_t height, uint32_t turn = 0);

// mk9-lauta (2026-12-22): whether the overlay's latest frame is not the one the last present drew (any thread): the
// game stopped (an online fight waiting for the other player) and a window opened, a countdown going down.
bool HasNews();

// mk9-lauta: a controller for the overlay's ImGui (gamepad navigation). The
// reader runs on the UI thread at each build; false: no controller.
struct Pad {
  uint16_t buttons = 0;  // XINPUT_GAMEPAD's
  uint8_t lt = 0, rt = 0;
  int16_t lx = 0, ly = 0;
};
using PadReader = bool (*)(Pad *out);
void SetPadReader(PadReader reader);
// mk9-lauta (2026-12-24): a text field of the overlay has the keyboard (any thread).
bool Typing();

// mk9-lauta: the window's close (its X, Alt+F4) goes through 'filter' (UI
// thread): true lets it close; false keeps the window (the caller asks the
// player first, and CloseNow closes it past the filter).
using CloseFilter = bool (*)();
void SetCloseFilter(CloseFilter filter);
void CloseNow();

// mk9-lauta (2026-11-10): where a point of the game's frame (u, v: 0-1 across and down the whole frame) lands in the
// window's pixels (the overlay's coordinates), as the last present placed the frame; false before the first one.
bool FramePointToOutput(float u, float v, float *x, float *y);
// The frame's height in the window's pixels (the scale of what is drawn over it); 0 before the first present.
float FrameHeightInOutput();
// mk9-lauta (2026-12-15, Android): the fingers' events go to this handler first (the event filter's thread, the UI
// thread): true takes the finger (an on-screen control, mk9_touch.cpp); its events then go to no one else. A finger
// the handler leaves is the overlay's mouse (its windows are touched as clicked): SDL's own touch-to-mouse is off there.
using FingerHandler = bool (*)(const SDL_Event &event);
void SetFingerHandler(FingerHandler handler);

// mk9-lauta (2026-12-26): a finger that moves up or down over a window scrolls it, on a button too (which then takes no
// press). FingerSlop: how far it goes before that, in pixels (less is a tap). KeepDrag: the widget being drawn moves with
// the finger itself (a slider), the window does not; said in each frame it does. The UI thread, inside a dialog's Draw.
float FingerSlop();
void KeepDrag();

} // namespace renut::gpu::overlay
