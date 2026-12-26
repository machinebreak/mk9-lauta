// mk9-lauta (2026-12-15): the on-screen touch controls (mk9_touch.h).

#include "mk9_touch.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>

#include <SDL3/SDL.h>

#include <rex/cvar.h>
#include <rex/input/change_queue.h>
#include <rex/input/input_driver.h>
#include <rex/input/input_system.h>
#include <rex/logging.h>

#include "imgui.h"
#include "imgui_internal.h"  // ImGui::RegisterUserTexture
#include "mk9_overlay_input.h"
#include "mk9_platform.h"
#include "online/fight_state.h"
#include "online/i18n.h"
#include "online/netplay.h"
#include "renut_engine/gpu/overlay/overlay_ui.h"
#include "ui/mk_style.h"

#if defined(__ANDROID__)
#include <jni.h>
#endif

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "../../sdk/thirdparty/stb/stb_image.h"

REXCVAR_DEFINE_STRING(mk9_touch_controls, "auto", "MK9",
                      "The on-screen touch controls: auto (on a phone or tablet, while no controller is connected), "
                      "on, off");
REXCVAR_DEFINE_INT32(mk9_touch_opacity, 80, "MK9", "The touch controls' opacity, 10-100 %");
REXCVAR_DEFINE_INT32(mk9_touch_scale, 100, "MK9", "The touch controls' size, 50-200 %");
REXCVAR_DEFINE_BOOL(mk9_touch_vibration, true, "MK9", "A short vibration when a touch control is pressed");
REXCVAR_DEFINE_BOOL(mk9_touch_labels, true, "MK9",
                    "The touch controls' names under them: the pad's (A, B, X, Y...), which the game's menus use, and in a "
                    "fight what each does too");

namespace mk9::touch {
namespace {

using namespace rex;  // X_RESULT and its values
using rex::input::DeviceId;
using rex::input::DeviceInfo;
using i18n::T;

constexpr DeviceId kTouchDevice = static_cast<DeviceId>(0x54434831);  // "TCH1"

const unsigned char kAtlasPng[] = {
#embed "touch/touch_controls.png"
};
constexpr int kCell = 256;  // the atlas: 8 cells a row (tools/android/make_touch_assets.py, its CONTROLS order)
constexpr int kAtlasColumns = 8;

// --- what the pad sends (written by the fingers on the UI thread, read by the input system's thread) -----------------
std::atomic<uint32_t> g_buttons{0};   // XINPUT_GAMEPAD buttons
std::atomic<uint32_t> g_triggers{0};  // lt | rt << 8
std::atomic<uint32_t> g_stick{0};     // uint16 lx | uint16 ly << 16
std::atomic<bool> g_shown{false};     // drawn now (the fingers count only then)
// mk9-lauta (2026-12-23): the same as the game's frames take it: each press and release in the order the fingers did
// them, none lost to a frame that took long (rex/input/change_queue.h).
struct TouchPad {
  uint16_t buttons = 0;
  bool lt = false, rt = false;
  int x = 0, y = 0;  // the stick: -1, 0, 1 (up is 1)
};
constexpr uint16_t kStickLeft = 16, kStickRight = 17, kStickDown = 18, kStickUp = 19, kLeftTrigger = 20,
                   kRightTrigger = 21;  // the queue's controls; 0-15, the buttons by bit
std::mutex g_changes_mutex;
rex::input::ChangeQueue g_changes;
TouchPad g_noted;  // as the fingers have it now

void NoteChanges(const TouchPad& now) {
  std::lock_guard lock(g_changes_mutex);
  const uint64_t at_us = SDL_GetTicksNS() / 1000;
  const auto note = [&](uint16_t control, bool before, bool after) {
    if (before != after) g_changes.Push(at_us, control, after);
  };
  for (uint16_t bit = 0; bit < 16; ++bit) note(bit, (g_noted.buttons >> bit) & 1, (now.buttons >> bit) & 1);
  // (the way let go before the way taken: a finger crossing the stick is one of each)
  for (const bool pressed : {false, true}) {
    const auto way = [&](uint16_t control, bool before, bool after) {
      if (after == pressed) note(control, before, after);
    };
    way(kStickLeft, g_noted.x < 0, now.x < 0);
    way(kStickRight, g_noted.x > 0, now.x > 0);
    way(kStickDown, g_noted.y < 0, now.y < 0);
    way(kStickUp, g_noted.y > 0, now.y > 0);
  }
  note(kLeftTrigger, g_noted.lt, now.lt);
  note(kRightTrigger, g_noted.rt, now.rt);
  g_noted = now;
}

void ApplyChange(TouchPad& pad, const rex::input::ChangeQueue::Change& c) {
  const auto way = [&](int& axis, int side) {
    if (c.down) axis = side;
    else if (axis == side) axis = 0;
  };
  if (c.control < 16) pad.buttons = uint16_t(c.down ? pad.buttons | 1u << c.control : pad.buttons & ~(1u << c.control));
  if (c.control == kStickLeft) way(pad.x, -1);
  if (c.control == kStickRight) way(pad.x, 1);
  if (c.control == kStickDown) way(pad.y, -1);
  if (c.control == kStickUp) way(pad.y, 1);
  if (c.control == kLeftTrigger) pad.lt = c.down;
  if (c.control == kRightTrigger) pad.rt = c.down;
}
// auto: who played last, a controller or a finger (SDL ticks). A connected controller alone hides nothing: phones and
// the emulator list devices that SDL takes for pads (the emulator's keyboard is one); one being used does.
std::atomic<uint64_t> g_last_pad_input{0};
std::atomic<uint64_t> g_last_touch{1};

enum Kind : uint8_t { kButton, kStick };

struct Control {
  const char* id;           // the atlas cell's name
  int cell;                 // its index in the atlas (pressed: cell + 1)
  Kind kind;
  float x;                  // the centre: distance from the left edge (from_right: from the right edge), in units
  bool from_right;          //   of the screen's height / 1080
  float y;                  // from the top, same unit
  float size;               // diameter, same unit
  uint16_t buttons;         // XINPUT_GAMEPAD bits it presses
  bool lt, rt;              // the triggers it presses fully
  const char* name;         // in Spanish (T() translates)
  bool labelled;            // its name under it
  const char* pad;          // what the game's own menus call it (mk9-lauta, 2026-12-26: Label)
};

// The default layout (docs/android/plan.md 8.1). Units: the screen's height is 1080.
constexpr uint16_t kA = 0x1000, kB = 0x2000, kX = 0x4000, kY = 0x8000, kLB = 0x0100, kRB = 0x0200, kStart = 0x0010,
                   kBack = 0x0020;
constexpr Control kControls[] = {
    {"stick", 22, kStick, 250, false, 820, 330, 0, false, false, "Palanca", false, ""},
    {"fp", 0, kButton, 430, true, 600, 150, kX, false, false, "Golpe adelante", true, "X"},
    {"bp", 2, kButton, 250, true, 500, 150, kY, false, false, "Golpe atrás", true, "Y"},
    {"fk", 4, kButton, 430, true, 840, 150, kA, false, false, "Patada adelante", true, "A"},
    {"bk", 6, kButton, 250, true, 740, 150, kB, false, false, "Patada atrás", true, "B"},
    {"block", 8, kButton, 100, true, 620, 130, 0, false, true, "Bloqueo", true, "RT"},
    {"throw", 10, kButton, 100, true, 410, 110, kRB, false, false, "Agarre", true, "RB"},
    {"flip", 12, kButton, 250, true, 300, 100, 0, true, false, "Postura", true, "LT"},
    {"xray", 14, kButton, 430, true, 380, 110, 0, true, true, "X-Ray", true, "LT+RT"},
    {"tag", 16, kButton, 100, true, 840, 100, kLB, false, false, "Pareja", true, "LB"},
    {"pause", 18, kButton, 70, true, 90, 90, kStart, false, false, "Pausa", false, "START"},
    {"menu", 20, kButton, 70, false, 90, 90, kBack | kStart, false, false, "Menú", false, ""},
    // mk9-lauta (2026-12-22): a message to the room without opening the menu: only in a session (OfferChat)
    {"chat", 33, kButton, 70, false, 205, 90, 0, false, false, "Chat", false, ""},
};
constexpr int kControlCount = int(std::size(kControls));
static_assert(kControlCount <= 16, "g_latch_until holds 16 controls");
constexpr int kStickBaseCell = 32;
constexpr int kStickKnobCell = 22;
constexpr int kChat = kControlCount - 1, kMenu = kControlCount - 2;
static_assert(kControls[kMenu].buttons == (kBack | kStart) && kControls[kChat].cell == 33, "the last two are the overlay's");
std::atomic<bool> g_menu_held{false};  // the menu's button: the overlay's alone (Buttons), never the game's
std::atomic<bool> g_chat_offered{false}, g_chat_touched{false};

// A control placed on the screen (pixels).
struct Placed {
  float cx, cy, radius;
};

// A tap shorter than a game frame would fall between two reads of the pad: each press lasts at least this long, and
// (mk9-lauta, 2026-12-23) until a whole frame has read it: a slow phone's, or one that loads something, takes longer and
// lost the tap.
constexpr uint64_t kMinPressMs = 60;
std::array<std::atomic<uint64_t>, 16> g_latch_until{};  // per control (kControls' order): SDL ticks
std::atomic<uint32_t> g_frame{1};                       // OnFrame (past the 0 below: no press at the start)
std::array<std::atomic<uint32_t>, 16> g_latch_frame{};  // per control: the last frame its press counts for
// the stick's last direction (never the centre) and the last frame it counts for: a flick, as a tap
std::atomic<uint32_t> g_stick_flick{0}, g_stick_frame{0};

bool FrameLeft(const std::atomic<uint32_t>& last) {
  return int32_t(last.load(std::memory_order_relaxed) - g_frame.load(std::memory_order_relaxed)) >= 0;
}

bool Latched(int control, uint64_t now) {
  return g_latch_until[size_t(control)].load(std::memory_order_relaxed) > now || FrameLeft(g_latch_frame[size_t(control)]);
}

// --- the screen's layout and the fingers (UI thread only) ------------------------------------------------------------
float g_width = 0, g_height = 0;  // the overlay's display, pixels
std::array<Placed, kControlCount> g_placed{};
std::array<int, kControlCount> g_pressed_by{};  // fingers on each control
float g_stick_dx = 0, g_stick_dy = 0;           // the knob's offset (-1..1), snapped to the 8 directions

struct Finger {
  int control = -1;  // the control it holds (kStick's index for the stick)
  float start_x = 0, start_y = 0;  // the editor: where the drag began, and the control's offset then
  float start_dx = 0, start_dy = 0;
};
std::unordered_map<SDL_FingerID, Finger> g_fingers;

// mk9-lauta (2026-12-16): the layout editor (StartEditing, F2 > Controles > Mover los botones): each control's offset
// from its default place, in the layout's unit (the screen's height / 1080), and its size (percent of the default,
// on top of mk9_touch_scale), kept in touch_layout.txt in the app's folder ("<id> <dx> <dy> <size>" a line). While
// editing, a finger moves the control it lands on and presses nothing; the last one touched gets its size in the bar.
std::atomic<bool> g_editing{false};
std::function<void()> g_edited;  // what follows the editor's Guardar (UI thread)
std::array<float, kControlCount> g_offset_x{}, g_offset_y{};
// mk9-lauta (2026-12-23): a phone's camera hides what is under it (with one in a corner, the menu's button or the pause):
// the controls the player did not move go in as far as the most covered of their group needs. Same unit as the offsets.
std::array<float, kControlCount> g_clear_x{};
std::array<int, kControlCount> g_size_percent = [] {
  std::array<int, kControlCount> sizes{};
  sizes.fill(100);
  return sizes;
}();
int g_selected = -1;  // the last one touched in the editor: its bar has its size
bool g_layout_loaded = false;

std::filesystem::path LayoutFile() { return mk9::platform::ExeDir() / "touch_layout.txt"; }

void LoadLayout() {
  g_layout_loaded = true;
  std::ifstream in(LayoutFile());
  for (std::string line; std::getline(in, line);) {
    std::istringstream fields(line);
    std::string id;
    float dx = 0, dy = 0;
    int size = 100;
    if (!(fields >> id >> dx >> dy)) continue;
    fields >> size;  // absent: the default size
    for (int i = 0; i < kControlCount; ++i) {
      if (id == kControls[i].id && std::isfinite(dx) && std::isfinite(dy)) {
        g_offset_x[size_t(i)] = std::clamp(dx, -2400.0f, 2400.0f);
        g_offset_y[size_t(i)] = std::clamp(dy, -1080.0f, 1080.0f);
        g_size_percent[size_t(i)] = std::clamp(size, 50, 200);
      }
    }
  }
}

void SaveLayout() {
  std::ofstream out(LayoutFile(), std::ios::trunc);
  for (int i = 0; i < kControlCount; ++i) {
    if (g_offset_x[size_t(i)] != 0 || g_offset_y[size_t(i)] != 0 || g_size_percent[size_t(i)] != 100)
      out << kControls[i].id << ' ' << g_offset_x[size_t(i)] << ' ' << g_offset_y[size_t(i)] << ' '
          << g_size_percent[size_t(i)] << '\n';
  }
}

// The layout's unit in pixels: the screen's height / 1080. mk9-lauta (2026-12-23): on a tablet, or a foldable's inner
// screen, that made them twice a phone's (0.38 dp there) and out of the thumbs' reach: no larger than this.
float LayoutUnit() {
#if defined(__ANDROID__)
  return std::min(g_height / 1080.0f, renut::gpu::overlay::DpiScale() * 0.46f);
#else
  return g_height / 1080.0f;
#endif
}

float TouchScale() { return std::clamp(REXCVAR_GET(mk9_touch_scale), 50, 200) / 100.0f; }

float LabelSize() { return std::max(12.0f, LayoutUnit() * TouchScale() * 26.0f); }

float Radius(int control) {
  return kControls[control].size * LayoutUnit() * TouchScale() / 2.0f * float(g_size_percent[size_t(control)]) / 100.0f;
}

// Its default place: from its side, and from the bottom (from the top the ones up there): the thumbs are at the corners.
ImVec2 DefaultCentre(int control) {
  const Control& c = kControls[control];
  const float u = LayoutUnit();
  return ImVec2(c.from_right ? g_width - c.x * u : c.x * u, c.y < 250 ? c.y * u : g_height - (1080 - c.y) * u);
}

bool Moved(int control) { return g_offset_x[size_t(control)] != 0 || g_offset_y[size_t(control)] != 0; }

void ClearOfCamera([[maybe_unused]] float h) {
  g_clear_x.fill(0);
#if defined(__ANDROID__)
  const auto& cutouts = mk9::platform::Cutouts();
  if (cutouts.empty()) return;
  // the stick, the menu's and the chat's, the pause, and the fight's buttons, which keep their places among them
  const auto group = [](int i) { return kControls[i].kind == kStick ? 0 : !kControls[i].from_right ? 1 : kControls[i].buttons == kStart ? 2 : 3; };
  float in[4] = {};
  const float gap = 6.0f * h;
  for (int i = 0; i < kControlCount; ++i) {
    if (Moved(i)) continue;
    const float r = Radius(i);
    const ImVec2 at = DefaultCentre(i);
    for (const mk9::platform::ScreenRect& cut : cutouts) {
      const float dx = std::max({float(cut.left) - at.x, 0.0f, at.x - float(cut.right)});
      const float dy = std::max({float(cut.top) - at.y, 0.0f, at.y - float(cut.bottom)});
      if (std::hypot(dx, dy) >= r * 0.8f) continue;  // (its rim at the most)
      const float need = kControls[i].from_right ? at.x + r + gap - float(cut.left) : float(cut.right) + gap - (at.x - r);
      if (need < g_width * 0.15f) in[group(i)] = std::max(in[group(i)], need);  // (one at a side, not across the screen)
    }
  }
  for (int i = 0; i < kControlCount; ++i) {
    if (!Moved(i)) g_clear_x[size_t(i)] = (kControls[i].from_right ? -in[group(i)] : in[group(i)]) / h;
  }
#endif
}

void Place() {
  if (!g_layout_loaded) LoadLayout();
  const float h = g_height / 1080.0f;  // the offsets' unit
  ClearOfCamera(h);
  for (int i = 0; i < kControlCount; ++i) {
    const float r = Radius(i);
    const ImVec2 at = DefaultCentre(i);
    // the player's offset (the editor), the control kept whole on the screen
    const float cx = at.x + (g_offset_x[size_t(i)] + g_clear_x[size_t(i)]) * h;
    const float cy = at.y + g_offset_y[size_t(i)] * h;
    g_placed[i] = {std::clamp(cx, r, std::max(r, g_width - r)), std::clamp(cy, r, std::max(r, g_height - r)), r};
  }
}

// The chat's only where there is someone to write to; in the editor, to be moved as the others.
bool There(int control) {
  return control != kChat || g_chat_offered.load(std::memory_order_relaxed) || g_editing.load(std::memory_order_relaxed);
}

int StickIndex() {
  for (int i = 0; i < kControlCount; ++i)
    if (kControls[i].kind == kStick) return i;
  return -1;
}

// The control under a point: the closest whose circle (a little generous) holds it.
int Hit(float x, float y) {
  int best = -1;
  float best_d = 1e9f;
  for (int i = 0; i < kControlCount; ++i) {
    if (!There(i)) continue;
    const Placed& p = g_placed[i];
    const float d = std::hypot(x - p.cx, y - p.cy);
    const float reach = kControls[i].kind == kStick ? p.radius * 1.25f : p.radius * 1.12f;
    if (d <= reach && d / reach < best_d) {
      best_d = d / reach;
      best = i;
    }
  }
  return best;
}

void Vibrate() {
#if defined(__ANDROID__)
  if (!REXCVAR_GET(mk9_touch_vibration)) return;
  // The device's vibrator, a predefined tick (API 29: VibrationEffect.EFFECT_TICK), set up once.
  static jobject vibrator = nullptr;
  static jobject effect = nullptr;
  static jmethodID vibrate = nullptr;
  static bool tried = false;
  auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
  if (!env) return;
  if (!tried) {
    tried = true;
    auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!activity) return;
    jclass context = env->FindClass("android/content/Context");
    jmethodID get_service = env->GetMethodID(context, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;");
    jstring name = env->NewStringUTF("vibrator");
    jobject service = env->CallObjectMethod(activity, get_service, name);
    jclass effect_class = env->FindClass("android/os/VibrationEffect");
    jmethodID predefined = effect_class ? env->GetStaticMethodID(effect_class, "createPredefined",
                                                                  "(I)Landroid/os/VibrationEffect;")
                                        : nullptr;
    jobject tick = predefined ? env->CallStaticObjectMethod(effect_class, predefined, jint(2)) : nullptr;
    jclass vibrator_class = env->FindClass("android/os/Vibrator");
    vibrate = vibrator_class ? env->GetMethodID(vibrator_class, "vibrate", "(Landroid/os/VibrationEffect;)V") : nullptr;
    if (env->ExceptionCheck()) {
      env->ExceptionClear();
    } else if (service && tick && vibrate) {
      vibrator = env->NewGlobalRef(service);
      effect = env->NewGlobalRef(tick);
    }
    for (jobject ref : {static_cast<jobject>(context), static_cast<jobject>(name), service,
                        static_cast<jobject>(effect_class), tick, static_cast<jobject>(vibrator_class), activity}) {
      if (ref) env->DeleteLocalRef(ref);
    }
  }
  if (vibrator && effect && vibrate) {
    env->CallVoidMethod(vibrator, vibrate, effect);
    if (env->ExceptionCheck()) env->ExceptionClear();
  }
#endif
}

// The pad's state from the fingers (after any change).
void Publish() {
  uint32_t buttons = 0;
  bool lt = false, rt = false;
  for (int i = 0; i < kControlCount; ++i) {
    if (g_pressed_by[i] <= 0 || kControls[i].kind != kButton || i == kMenu) continue;
    buttons |= kControls[i].buttons;
    lt |= kControls[i].lt;
    rt |= kControls[i].rt;
  }
  g_menu_held.store(g_pressed_by[kMenu] > 0, std::memory_order_relaxed);
  g_buttons.store(buttons, std::memory_order_relaxed);
  g_triggers.store((lt ? 0xFFu : 0u) | (rt ? 0xFF00u : 0u), std::memory_order_relaxed);
  const auto axis = [](float v) { return uint16_t(int16_t(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f))); };
  // XInput's y goes up; the screen's down
  const uint32_t stick = uint32_t(axis(g_stick_dx)) | uint32_t(axis(-g_stick_dy)) << 16;
  if (stick && stick != g_stick.load(std::memory_order_relaxed)) {
    g_stick_flick.store(stick, std::memory_order_relaxed);
    g_stick_frame.store(g_frame.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
  }
  g_stick.store(stick, std::memory_order_relaxed);
  NoteChanges({uint16_t(buttons), lt, rt, int(g_stick_dx), int(-g_stick_dy)});
}

// The stick's direction from a finger: 8 ways (a fighting game's inputs are digital), with a dead centre.
void StickFrom(float x, float y) {
  const Placed& p = g_placed[StickIndex()];
  const float dx = (x - p.cx) / p.radius, dy = (y - p.cy) / p.radius;
  if (std::hypot(dx, dy) < 0.22f) {
    g_stick_dx = g_stick_dy = 0;
    return;
  }
  const float angle = std::atan2(dy, dx);
  constexpr float kPi = 3.14159265358979f;
  const int sector = int(std::lround(angle / (kPi / 4.0f))) & 7;  // 0 = right, 2 = down, 4 = left, 6 = up
  static const float kDir[8][2] = {{1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}, {1, -1}};
  g_stick_dx = kDir[sector][0];
  g_stick_dy = kDir[sector][1];
}

void Press(int control, bool down) {
  if (control < 0) return;
  g_pressed_by[control] = std::max(0, g_pressed_by[control] + (down ? 1 : -1));
  if (down && kControls[control].kind == kButton) {
    g_latch_until[size_t(control)].store(SDL_GetTicks() + kMinPressMs, std::memory_order_relaxed);
    g_latch_frame[size_t(control)].store(g_frame.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    if (control == kChat) g_chat_touched.store(true, std::memory_order_relaxed);
    Vibrate();
  }
}

// The overlay's finger handler (the event filter's thread, the UI thread): true takes the finger.
bool OnFinger(const SDL_Event& event) {
  if (event.type == SDL_EVENT_FINGER_DOWN) g_last_touch.store(SDL_GetTicks(), std::memory_order_relaxed);
  if (!g_shown.load(std::memory_order_relaxed) || g_width <= 0) return false;
  const SDL_FingerID id = event.tfinger.fingerID;
  const float x = event.tfinger.x * g_width, y = event.tfinger.y * g_height;
  const int stick = StickIndex();
  if (g_editing.load(std::memory_order_relaxed)) {
    // the editor: a finger drags the control it lands on (the others go to the editor's bar, ImGui's)
    const float h = g_height / 1080.0f;
    switch (event.type) {
      case SDL_EVENT_FINGER_DOWN: {
        const int hit = Hit(x, y);
        if (hit < 0) return false;
        g_offset_x[size_t(hit)] += std::exchange(g_clear_x[size_t(hit)], 0.0f);  // (from where it is: it is the player's now)
        g_fingers[id] = Finger{hit, x, y, g_offset_x[size_t(hit)], g_offset_y[size_t(hit)]};
        g_selected = hit;
        return true;
      }
      case SDL_EVENT_FINGER_MOTION: {
        auto it = g_fingers.find(id);
        if (it == g_fingers.end()) return false;
        const Finger& f = it->second;
        g_offset_x[size_t(f.control)] = f.start_dx + (x - f.start_x) / h;
        g_offset_y[size_t(f.control)] = f.start_dy + (y - f.start_y) / h;
        return true;
      }
      case SDL_EVENT_FINGER_UP:
      case SDL_EVENT_FINGER_CANCELED: {
        auto it = g_fingers.find(id);
        if (it == g_fingers.end()) return false;
        g_fingers.erase(it);
        SaveLayout();
        return true;
      }
      default:
        return false;
    }
  }
  switch (event.type) {
    case SDL_EVENT_FINGER_DOWN: {
      const int hit = Hit(x, y);
      if (hit < 0) return false;  // not a control: the overlay's (a tap on its windows)
      g_fingers[id].control = hit;
      Press(hit, true);
      if (hit == stick) StickFrom(x, y);
      Publish();
      return true;
    }
    case SDL_EVENT_FINGER_MOTION: {
      auto it = g_fingers.find(id);
      if (it == g_fingers.end()) return false;
      Finger& f = it->second;
      if (f.control == stick) {
        StickFrom(x, y);  // the stick keeps the finger wherever it goes
      } else {
        // a finger sliding onto another button presses that one instead
        const int hit = Hit(x, y);
        if (hit >= 0 && hit != f.control && hit != stick) {
          Press(f.control, false);
          f.control = hit;
          Press(hit, true);
        }
      }
      Publish();
      return true;
    }
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED: {
      auto it = g_fingers.find(id);
      if (it == g_fingers.end()) return false;
      if (it->second.control == stick) g_stick_dx = g_stick_dy = 0;
      Press(it->second.control, false);
      g_fingers.erase(it);
      Publish();
      return true;
    }
    default:
      return false;
  }
}

void ReleaseAll() {
  g_fingers.clear();
  g_pressed_by.fill(0);
  g_stick_dx = g_stick_dy = 0;
  Publish();
}

// --- drawing ---------------------------------------------------------------------------------------------------------
ImTextureData* g_atlas = nullptr;
bool g_atlas_failed = false;

ImTextureData* Atlas() {
  if (g_atlas || g_atlas_failed) return g_atlas;
  int w = 0, h = 0, channels = 0;
  unsigned char* rgba = stbi_load_from_memory(kAtlasPng, int(sizeof(kAtlasPng)), &w, &h, &channels, 4);
  if (!rgba) {
    g_atlas_failed = true;
    REXLOG_WARN("[touch] the controls' picture did not decode");
    return nullptr;
  }
  auto* texture = IM_NEW(ImTextureData)();
  texture->Create(ImTextureFormat_RGBA32, w, h);
  std::memcpy(texture->GetPixels(), rgba, size_t(w) * size_t(h) * 4);
  stbi_image_free(rgba);
  texture->UseColors = true;
  texture->SetStatus(ImTextureStatus_WantCreate);
  ImGui::RegisterUserTexture(texture);
  g_atlas = texture;
  return texture;
}

void CellUv(int cell, ImVec2& uv0, ImVec2& uv1) {
  const float aw = float(kAtlasColumns * kCell), ah = float(g_atlas ? g_atlas->Height : kCell * 5);
  const float x = float((cell % kAtlasColumns) * kCell), y = float((cell / kAtlasColumns) * kCell);
  uv0 = ImVec2(x / aw, y / ah);
  uv1 = ImVec2((x + kCell) / aw, (y + kCell) / ah);
}

void DrawCell(ImDrawList* list, int cell, float cx, float cy, float radius, ImU32 tint) {
  ImVec2 uv0, uv1;
  CellUv(cell, uv0, uv1);
  list->AddImage(g_atlas->GetTexRef(), ImVec2(cx - radius, cy - radius), ImVec2(cx + radius, cy + radius), uv0, uv1,
                 tint);
}

// Whether the player plays with a finger: the setting, a controller.
bool FingerPlays() {
  const std::string mode = REXCVAR_GET(mk9_touch_controls);
  if (mode == "off" || mode == "on") return mode == "on";
#if defined(__ANDROID__)
  // auto: a phone, unless a controller was used after the last touch
  return g_last_touch.load(std::memory_order_relaxed) >= g_last_pad_input.load(std::memory_order_relaxed);
#else
  return false;
#endif
}

// Whether the controls show now: not under an overlay window (it takes the finger as a mouse).
bool ShouldShow() {
  if (g_editing.load(std::memory_order_relaxed)) return true;  // the editor shows them whatever the rest says
  return !mk9::overlay_input::AnyOpen() && FingerPlays();
}

}  // namespace

bool Visible() { return ShouldShow(); }
bool Playing() { return FingerPlays(); }

void ClearBand(float top, float bottom, float* left, float* right) {
  if (!g_shown.load(std::memory_order_relaxed)) return;
  const float gap = 12.0f * LayoutUnit(), under = REXCVAR_GET(mk9_touch_labels) ? LabelSize() + 4.0f : 0.0f;
  for (int i = 0; i < kControlCount; ++i) {
    if (!There(i)) continue;
    const Placed& p = g_placed[i];
    if (p.cy - p.radius > bottom || p.cy + p.radius + (kControls[i].labelled ? under : 0.0f) < top) continue;
    if (p.cx < g_width * 0.5f) *left = std::max(*left, p.cx + p.radius + gap);
    else *right = std::min(*right, p.cx - p.radius - gap);
  }
}

void OfferChat(bool offered) {
  if (!offered) g_chat_touched.store(false, std::memory_order_relaxed);
  g_chat_offered.store(offered, std::memory_order_relaxed);
}
bool TakeChat() { return g_chat_touched.exchange(false, std::memory_order_relaxed); }

void StartEditing(std::function<void()> done) {
  g_edited = std::move(done);
  ReleaseAll();
  g_selected = -1;
  g_editing.store(true, std::memory_order_relaxed);
}

bool Editing() { return g_editing.load(std::memory_order_relaxed); }

void OnFrame() { g_frame.fetch_add(1, std::memory_order_relaxed); }

uint16_t Buttons() {
  if (!g_shown.load(std::memory_order_relaxed)) return 0;  // hidden: no finger is on them
  uint32_t buttons = g_buttons.load(std::memory_order_relaxed);
  if (g_menu_held.load(std::memory_order_relaxed)) buttons |= kControls[kMenu].buttons;
  const uint64_t now = SDL_GetTicks();
  for (int i = 0; i < kControlCount; ++i) {
    if (kControls[i].kind == kButton && Latched(i, now)) buttons |= kControls[i].buttons;
  }
  return uint16_t(buttons);
}

namespace {

// A controller's button or a stick pushed past its dead zone: a controller is being played (auto mode).
bool SDLCALL WatchPads(void*, SDL_Event* event) {
  bool used = false;
  if (event->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
    // (2026-12-23) not BACK alone: Android's own back key comes as one from some keyboards, and hid the controls
    used = event->gbutton.button != SDL_GAMEPAD_BUTTON_BACK;
  } else if (event->type == SDL_EVENT_GAMEPAD_AXIS_MOTION) {
    used = std::abs(int(event->gaxis.value)) > 16000;
  }
  if (used) g_last_pad_input.store(SDL_GetTicks() + 1, std::memory_order_relaxed);
  return true;
}

// The editor's bar, top centre: what to do, the size of the last control touched, back to the defaults, done.
void DrawEditorBar() {
  using namespace ui;
  ApplyStyle();
  ImGui::GetStyle().FontScaleMain = Units();
  const ImVec2 screen = ImGui::GetIO().DisplaySize;
  const float pad = std::round(U(14.0f)), row = std::round(U(38.0f)), cap = std::round(U(17.0f)), gap = std::round(U(8.0f));
  const ImVec2 size(std::round(std::min(U(560.0f), screen.x * 0.8f)), pad * 2.0f + cap + gap * 1.4f + row);
  const ImVec2 at(std::round((screen.x - size.x) * 0.5f), std::round(U(8.0f)));
  ImGui::SetNextWindowPos(at, ImGuiCond_Always);
  ImGui::SetNextWindowSize(size, ImGuiCond_Always);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
  ImGui::Begin("##touch_editor", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                              ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoFocusOnAppearing);
  ImGui::PopStyleVar(2);
  ImDrawList* list = ImGui::GetWindowDrawList();
  list->PushClipRectFullScreen();
  Panel(list, at, ImVec2(at.x + size.x, at.y + size.y));
  list->PopClipRect();
  const float inside = size.x - pad * 2.0f, fine = U(14.5f);
  const std::string title = Upper(T("Mover los botones"));
  const float used = Words(list, ImVec2(at.x + pad, at.y + pad), title, cap, kInkHeading) + U(14.0f);
  Text(list, Face::kRegular, fine, ImVec2(at.x + pad + used, at.y + pad + cap - fine * 0.94f), color::kMuted,
       T("Arrastrá cada botón a donde te quede cómodo."), inside - used);

  const float y = at.y + pad + cap + gap * 1.4f, reset = ButtonWidth(T("Restablecer"), row), save = ButtonWidth(T("Guardar"), row);
  const float left = inside - reset - save - gap * 2.0f;  // for the size
  if (g_selected >= 0 && g_selected < kControlCount) {
    static const std::vector<std::string> kSizes = [] {
      std::vector<std::string> sizes;
      for (int percent = 50; percent <= 200; percent += 10) sizes.push_back(std::to_string(percent) + " %");
      return sizes;
    }();
    int& percent = g_size_percent[size_t(g_selected)];
    int index = std::clamp((percent - 50 + 5) / 10, 0, int(kSizes.size()) - 1);
    const float selector = std::min(U(170.0f), left * 0.56f);
    Text(list, Face::kStrong, U(16.0f), ImVec2(at.x + pad, y + row * 0.5f - U(16.0f) * 0.62f), color::kGold,
         T(kControls[g_selected].name), left - selector - gap);
    ImGui::SetCursorScreenPos(ImVec2(at.x + pad + left - selector, y));
    if (Selector("##size", kSizes, &index, ImVec2(selector, row))) {
      percent = 50 + index * 10;
      SaveLayout();
    }
  } else {
    Text(list, Face::kRegular, fine, ImVec2(at.x + pad, y + row * 0.5f - fine * 0.62f), color::kFaint,
         T("Tocá un botón para cambiar su tamaño."), left);
  }
  ImGui::SetCursorScreenPos(ImVec2(at.x + pad + left + gap, y));
  if (Button("##reset", T("Restablecer"), ImVec2(reset, row))) {
    g_offset_x.fill(0);
    g_offset_y.fill(0);
    g_size_percent.fill(100);
    std::error_code ec;
    std::filesystem::remove(LayoutFile(), ec);
  }
  ImGui::SetCursorScreenPos(ImVec2(at.x + pad + left + gap * 2.0f + reset, y));
  if (Button("##save", T("Guardar"), ImVec2(save, row), ButtonKind::kPrimary)) {
    SaveLayout();
    g_fingers.clear();
    g_editing.store(false, std::memory_order_relaxed);
    REXLOG_INFO("[touch] the layout edited ({})", LayoutFile().string());
    if (g_edited) std::exchange(g_edited, {})();
  }
  ImGui::End();
}

// mk9-lauta (2026-12-26): what is under a control. The game's menus, its move lists and its mini-games name the pad's
// buttons ("A Select", "B Back"), and nothing on the screen said which of these is A: out of a fight each has its letter,
// in the pad's colours; in one, the letter and what it does there.
bool InFight() {
  const int state = netplay::GameState();
  return (state == fight_state::kStateLoadingFight || state == fight_state::kStatePlay || state == fight_state::kStateFinish) &&
         !fight_state::Paused();
}

ImU32 PadColor(const Control& c, int alpha) {
  switch (c.buttons) {
    case kA: return IM_COL32(126, 205, 84, alpha);
    case kB: return IM_COL32(238, 86, 70, alpha);
    case kX: return IM_COL32(92, 160, 245, alpha);
    case kY: return IM_COL32(250, 200, 60, alpha);
    default: return IM_COL32(225, 225, 225, alpha);
  }
}

void Label(ImDrawList* list, ImFont* font, const Control& c, const Placed& p, bool fight, int alpha) {
  if (!font || !*c.pad || (fight && !c.labelled)) return;
  // the pad's button as the game's own icons show it: a dark disc, longer for LT and the like, its letter in its colour
  const float size = LabelSize() * (fight ? 1.0f : 1.6f), height = size * 1.2f, gap = size * 0.25f;
  const ImVec2 pad = font->CalcTextSizeA(size, FLT_MAX, 0, c.pad);
  const float disc = std::max(height, pad.x + size * 0.6f);
  const char* name = fight ? T(c.name) : "";
  const float width = disc + (fight ? gap + font->CalcTextSizeA(size, FLT_MAX, 0, name).x : 0.0f);
  const float x = std::clamp(p.cx - width / 2, 0.0f, std::max(0.0f, g_width - width));
  // (out of a fight on the control's own rim: what a menu has below it stays clear)
  const float y = fight ? p.cy + p.radius + 3 : p.cy + std::max(p.radius * 0.95f - height / 2, p.radius * 0.62f);
  const float line = y + (height - pad.y) / 2;
  const ImU32 color = PadColor(c, alpha);
  list->AddRectFilled(ImVec2(x, y), ImVec2(x + disc, y + height), IM_COL32(14, 12, 12, alpha * 4 / 5), height / 2);
  list->AddRect(ImVec2(x, y), ImVec2(x + disc, y + height), PadColor(c, alpha * 3 / 5), height / 2, 0, std::max(1.0f, size * 0.06f));
  list->AddText(font, size, ImVec2(x + (disc - pad.x) / 2, line), color, c.pad);
  if (fight) {
    list->AddText(font, size, ImVec2(x + disc + gap + 2, line + 2), IM_COL32(0, 0, 0, alpha * 3 / 4), name);
    list->AddText(font, size, ImVec2(x + disc + gap, line), IM_COL32(236, 214, 160, alpha), name);
  }
}

class TouchDialog final : public renut::gpu::overlay::Dialog {
 public:
  void Draw() override {
    const ImGuiIO& io = ImGui::GetIO();
    g_width = io.DisplaySize.x;
    g_height = io.DisplaySize.y;
    const bool show = ShouldShow();
    if (!show) {
      if (g_shown.exchange(false)) ReleaseAll();
      return;
    }
    g_shown.store(true, std::memory_order_relaxed);
    if (!Atlas()) return;
    Place();
    const bool editing = g_editing.load(std::memory_order_relaxed);
    if (editing) DrawEditorBar();
    const int alpha = std::clamp(REXCVAR_GET(mk9_touch_opacity), 10, 100) * 255 / 100;
    const ImU32 tint = IM_COL32(255, 255, 255, alpha);
    ImDrawList* list = ImGui::GetBackgroundDrawList();
    ImFont* font = renut::gpu::overlay::TitleFont();
    const bool fight = editing || InFight();
    for (int i = 0; i < kControlCount; ++i) {
      if (!There(i)) continue;
      const Control& c = kControls[i];
      const Placed& p = g_placed[i];
      const bool pressed = g_pressed_by[i] > 0;
      if (c.kind == kStick) {
        DrawCell(list, kStickBaseCell, p.cx, p.cy, p.radius, tint);
        const float reach = p.radius * 0.42f;
        DrawCell(list, kStickKnobCell + (g_stick_dx || g_stick_dy ? 1 : 0), p.cx + g_stick_dx * reach,
                 p.cy + g_stick_dy * reach, p.radius * 0.45f, tint);
        continue;
      }
      DrawCell(list, c.cell + (pressed ? 1 : 0), p.cx, p.cy, p.radius * (pressed ? 1.06f : 1.0f), tint);
      if (editing) {
        const bool selected = i == g_selected;
        list->AddCircle(ImVec2(p.cx, p.cy), p.radius + 4,
                        selected ? IM_COL32(255, 240, 160, 255) : IM_COL32(240, 190, 60, 200), 48,
                        selected ? 5.0f : 3.0f);
      }
      if (REXCVAR_GET(mk9_touch_labels)) Label(list, font, c, p, fight, alpha);
    }
  }
};

TouchDialog g_dialog;

// --- the synthetic pad ------------------------------------------------------------------------------------------------
class TouchInputDriver final : public rex::input::InputDriver {
 public:
  TouchInputDriver() : InputDriver(nullptr, 0) {}

  X_STATUS Setup() override { return X_STATUS_SUCCESS; }

  void EnumerateDevices(std::vector<DeviceInfo>& out) override {
    DeviceInfo info;
    info.id = kTouchDevice;
    info.name = "Touch";
    info.synthetic = true;  // seated on player 1 (mk9_controls.cpp)
    out.push_back(info);
  }

  // mk9-lauta (2026-12-23): the game's frame starts: the fingers' changes it takes
  void BeginFrame() override {
    std::lock_guard lock(g_changes_mutex);
    framed_ = true;
    g_changes.TakeFrame(SDL_GetTicksNS() / 1000, [this](const auto& change) { ApplyChange(pad_, change); });
    if (g_changes.empty()) pad_ = g_noted;
  }

  X_RESULT GetDeviceState(DeviceId id, rex::input::X_INPUT_STATE* out_state) override {
    if (id != kTouchDevice) return X_ERROR_DEVICE_NOT_CONNECTED;
    if (!out_state) return X_ERROR_SUCCESS;
    TouchPad pad;
    bool framed = false;
    {
      std::lock_guard lock(g_changes_mutex);
      pad = pad_;
      framed = framed_;
    }
    if (framed) {
      const auto tilt = [](int way) { return uint16_t(int16_t(way * 32767)); };
      return Answer(pad.buttons, (pad.lt ? 0xFFu : 0u) | (pad.rt ? 0xFF00u : 0u),
                    uint32_t(tilt(pad.x)) | uint32_t(tilt(pad.y)) << 16, out_state);
    }
    uint32_t buttons = g_buttons.load(std::memory_order_relaxed);
    uint32_t triggers = g_triggers.load(std::memory_order_relaxed);
    // presses shorter than kMinPressMs still count until it is up (a quick tap reaches the game)
    const uint64_t now = SDL_GetTicks();
    for (int i = 0; i < kControlCount; ++i) {
      if (kControls[i].kind != kButton || i == kMenu || !Latched(i, now)) continue;
      buttons |= kControls[i].buttons;
      triggers |= (kControls[i].lt ? 0xFFu : 0u) | (kControls[i].rt ? 0xFF00u : 0u);
    }
    uint32_t stick = g_stick.load(std::memory_order_relaxed);
    if (!stick && FrameLeft(g_stick_frame)) stick = g_stick_flick.load(std::memory_order_relaxed);
    return Answer(buttons, triggers, stick, out_state);
  }

  X_RESULT Answer(uint32_t buttons, uint32_t triggers, uint32_t stick, rex::input::X_INPUT_STATE* out_state) {
    const uint64_t key = uint64_t(buttons) | uint64_t(triggers) << 16 | uint64_t(stick) << 32;
    if (key != last_key_) {
      ++packet_;
      last_key_ = key;
    }
    std::memset(out_state, 0, sizeof(*out_state));
    out_state->packet_number = packet_;
    out_state->gamepad.buttons = uint16_t(buttons);
    out_state->gamepad.left_trigger = uint8_t(triggers & 0xFF);
    out_state->gamepad.right_trigger = uint8_t(triggers >> 8);
    out_state->gamepad.thumb_lx = int16_t(uint16_t(stick & 0xFFFF));
    out_state->gamepad.thumb_ly = int16_t(uint16_t(stick >> 16));
    return X_ERROR_SUCCESS;
  }

  X_RESULT GetDeviceCapabilities(DeviceId id, uint32_t, rex::input::X_INPUT_CAPABILITIES* out_caps) override {
    if (id != kTouchDevice) return X_ERROR_DEVICE_NOT_CONNECTED;
    if (out_caps) {
      std::memset(out_caps, 0, sizeof(*out_caps));
      out_caps->type = 0x01;      // XINPUT_DEVTYPE_GAMEPAD
      out_caps->sub_type = 0x01;  // XINPUT_DEVSUBTYPE_GAMEPAD
      out_caps->gamepad.buttons = 0xFFFF;
      out_caps->gamepad.left_trigger = 0xFF;
      out_caps->gamepad.right_trigger = 0xFF;
      out_caps->gamepad.thumb_lx = static_cast<int16_t>(0x7FFF);
      out_caps->gamepad.thumb_ly = static_cast<int16_t>(0x7FFF);
    }
    return X_ERROR_SUCCESS;
  }

  X_RESULT SetDeviceVibration(DeviceId id, rex::input::X_INPUT_VIBRATION*) override {
    return id == kTouchDevice ? X_ERROR_SUCCESS : X_ERROR_DEVICE_NOT_CONNECTED;
  }

  X_RESULT GetDeviceKeystroke(DeviceId id, uint32_t, rex::input::X_INPUT_KEYSTROKE*) override {
    return id == kTouchDevice ? X_ERROR_EMPTY : X_ERROR_DEVICE_NOT_CONNECTED;
  }

 private:
  uint32_t packet_ = 1;
  uint64_t last_key_ = 0;
  TouchPad pad_;         // this frame's (with g_changes_mutex held)
  bool framed_ = false;
};

}  // namespace

std::unique_ptr<rex::input::InputDriver> CreateDriver() {
  if (std::string(REXCVAR_GET(mk9_touch_controls)) == "off") return nullptr;
#if !defined(__ANDROID__)
  if (std::string(REXCVAR_GET(mk9_touch_controls)) != "on") return nullptr;  // a PC: only when asked
#endif
  return std::make_unique<TouchInputDriver>();
}

void Install() {
  static bool installed = false;
  if (installed) return;
  installed = true;
#if !defined(__ANDROID__)
  // a PC: nothing changes unless asked (its touch screen stays its mouse)
  if (std::string(REXCVAR_GET(mk9_touch_controls)) != "on") return;
#endif
  renut::gpu::overlay::SetFingerHandler(&OnFinger);
  SDL_AddEventWatch(WatchPads, nullptr);
  renut::gpu::overlay::AddDialog(&g_dialog);
  REXLOG_INFO("[touch] on-screen controls ready ({})", std::string(REXCVAR_GET(mk9_touch_controls)));
}

}  // namespace mk9::touch
