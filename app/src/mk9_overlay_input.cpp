// mk9-lauta: the overlay windows with a controller (mk9_overlay_input.h).

#include "mk9_overlay_input.h"

#include <algorithm>
#include <atomic>
#include <bitset>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <string>

#include "imgui.h"

#include <rex/cvar.h>
#include <rex/input/input_system.h>
#include <rex/logging.h>
#include <rex/ui/virtual_key.h>

#include "mk9_plugins.h"
#include "mk9_script_input.h"
#include "mk9_touch.h"
#include "online/i18n.h"
#include "online/online_ui.h"
#include "renut_engine/gpu/overlay/overlay_ui.h"
#include "ui/mk_style.h"

REXCVAR_DEFINE_BOOL(mk9_menu_player_keys, true, "MK9",
                    "The keys a player fights with (F2 > Controles) drive the menu too, as the buttons they are: moving, "
                    "choosing, going back, and BACK + START to open it");
REXCVAR_DEFINE_BOOL(mk9_menu_two_starts, false, "MK9",
                    "Both players' START at once open the menu, as BACK + START do: for an arcade cabinet, which has no BACK");

namespace mk9::overlay_input {
namespace {

constexpr uint16_t kStart = 0x0010, kBack = 0x0020, kY = 0x8000;
constexpr uint16_t kLB = 0x0100, kRB = 0x0200, kX = 0x4000;  // mk9-lauta (2026-11-18): Practice's recording
std::atomic<bool> g_practice_combos{false};
constexpr uint16_t kDpad = 0x000F;  // mk9-lauta (2026-12-22): a session's quick phrases
std::atomic<bool> g_chat_combos{false};

rex::input::InputSystem* g_input = nullptr;
thread_local bool t_bypass = false;      // this thread's read is the overlay's (OnFrame)
std::atomic<uint32_t> g_open{0};          // bit per Window
std::atomic<bool> g_combo_frame{false};   // this frame's buttons are a combo: not the game's
std::atomic<bool> g_have_pad{false};
std::atomic<uint64_t> g_pad{0};           // buttons, lt << 16, rt << 24, lx << 32, ly << 48
std::atomic<bool> g_close_asked{false};
std::atomic<bool> g_closing{false};
std::atomic<bool> g_from_keys{false};

// The keys an open window's ImGui takes as they are (moving, choosing, leaving): bound to a button too, they would do
// their thing twice.
const std::bitset<256>& WindowsKeys() {
  static const std::bitset<256> keys = [] {
    using rex::ui::VirtualKey;
    std::bitset<256> set;
    for (const VirtualKey key : {VirtualKey::kLeft, VirtualKey::kRight, VirtualKey::kUp, VirtualKey::kDown, VirtualKey::kReturn,
                                 VirtualKey::kSpace, VirtualKey::kEscape, VirtualKey::kTab, VirtualKey::kPrior, VirtualKey::kNext,
                                 VirtualKey::kHome, VirtualKey::kEnd, VirtualKey::kLButton, VirtualKey::kRButton, VirtualKey::kMButton}) {
      set.set(size_t(key));
    }
    return set;
  }();
  return keys;
}

// mk9-lauta (2026-12-24, issue #22): the left stick in an open window as the cross, one direction at a time: ImGui moves
// its selection with the cross alone (with the stick it scrolls), and the directions of the player's keys are a stick's.
// One that was already tilted as the window opened (a fighter walking) counts once it has been let go.
uint16_t StickAsCross(int x, int y, bool open) {
  static uint16_t held = 0;
  static bool was_open = false, waits = false;
  constexpr int kLet = 12000, kPast = 18000;
  const int across = std::abs(x), along = std::abs(y), most = std::max(across, along);
  if (open && !was_open) waits = true;
  was_open = open;
  if (most < kLet) waits = false;
  if (!open || waits || most < (held ? kLet : kPast)) return held = 0;
  // (near a diagonal the direction it had stays)
  const bool vertical = held & 0x0003 ? along * 3 >= across * 2 : held & 0x000C ? along * 2 > across * 3 : along >= across;
  return held = vertical ? (y > 0 ? 0x0001 : 0x0002) : (x < 0 ? 0x0004 : 0x0008);
}

// The input system's active callback: the drivers answer with the player's input only while it says yes.
bool GameMayRead() {
  if (t_bypass) return true;
  return !g_open.load(std::memory_order_relaxed) && !g_combo_frame.load(std::memory_order_relaxed);
}

// The overlay's gamepad (its ImGui's gamepad keys), as the last frame's start read it.
bool ReadPad(renut::gpu::overlay::Pad* out) {
  if (!g_have_pad.load(std::memory_order_relaxed)) return false;
  const uint64_t v = g_pad.load(std::memory_order_relaxed);
  out->buttons = uint16_t(v);
  out->lt = uint8_t(v >> 16);
  out->rt = uint8_t(v >> 24);
  out->lx = int16_t(uint16_t(v >> 32));
  out->ly = int16_t(uint16_t(v >> 48));
  return true;
}

// The window's close (its X, Alt+F4): the confirmation first.
bool CloseFilter() {
  if (g_closing.load(std::memory_order_relaxed)) return true;
  g_close_asked.store(true, std::memory_order_relaxed);
  return false;
}

class ConfirmClose : public renut::gpu::overlay::Dialog {
 public:
  void Draw() override {
    using namespace mk9::ui;
    const bool asked = g_close_asked.load(std::memory_order_relaxed);
    SetOpen(kConfirm, asked);
    if (!asked) {
      shown_ = false;
      return;
    }
    ApplyStyle();
    PadInUse();
    ImGui::GetStyle().FontScaleMain = Units();
    const bool first = !shown_;
    shown_ = true;
    const float button = std::round(U(50.0f)), pad = U(40.0f);
    ImVec2 a, b;
    if (BeginBox("##confirm_close", ImVec2(U(620.0f), std::round(pad * 2.0f + U(86.0f) + button)), true, &a, &b)) {
      const std::string words = Upper(mk9::i18n::T("¿Cerrar el juego?"));
      const float cap = std::round(U(32.0f)), middle = (a.x + b.x) * 0.5f;
      ImDrawList* list = ImGui::GetWindowDrawList();
      Words(list, ImVec2(middle - WordsWidth(words, cap, kInkTitle) * 0.5f, a.y + pad), words, cap, kInkTitle);
      GoldRule(list, ImVec2(a.x + pad, a.y + pad + cap + U(16.0f)), b.x - a.x - pad * 2.0f);
      const float gap = U(14.0f), width = std::floor((b.x - a.x - pad * 2.0f - gap) * 0.5f), y = b.y - pad - button;
      ImGui::SetCursorScreenPos(ImVec2(a.x + pad, y));
      if (Button("##stay", mk9::i18n::T("Seguir jugando"), ImVec2(width, button), ButtonKind::kPrimary)) g_close_asked.store(false);
      if (first) {
        ImGui::SetItemDefaultFocus();
        ImGui::SetNavCursorVisible(PadInUse());
      }
      ImGui::SetCursorScreenPos(ImVec2(b.x - pad - width, y));
      if (Button("##close", mk9::i18n::T("Cerrar el juego"), ImVec2(width, button), ButtonKind::kDanger)) {
        REXLOG_INFO("[overlay] the player closes the game");
        mk9::online_ui::LeaveBeforeClose();  // in a room or a session: the others hear of it now (issue #10)
        mk9::plugins::Shutdown();  // the close hard-exits: the plugins' rex_mod_shutdown now (mk9_plugins.h)
        g_closing.store(true);
        renut::gpu::overlay::CloseNow();
      }
      if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) {
        g_close_asked.store(false);
      }
    }
    EndBox();
  }

 private:
  bool shown_ = false;
};

}  // namespace

void Install(rex::input::InputSystem* input) {
  static std::once_flag once;
  std::call_once(once, [input] {
    g_input = input;
    if (input) input->SetActiveCallback(&GameMayRead);
    renut::gpu::overlay::SetPadReader(&ReadPad);
    renut::gpu::overlay::SetCloseFilter(&CloseFilter);
    static ConfirmClose confirm;
    renut::gpu::overlay::AddDialog(&confirm);
    REXLOG_INFO("[overlay] controllers drive F1 and F2 (Back + Y, Back + Start); the window's close asks first");
  });
}

void OnFrame() {
  mk9::touch::OnFrame();
  if (!g_input) return;
  rex::input::X_INPUT_STATE state{};
  t_bypass = true;
  int starts = 0;  // the players that hold START
  bool have = g_input->GetControllersState(&state, &starts);
  t_bypass = false;
  const auto& pad = state.gamepad;
  uint16_t buttons = have ? uint16_t(pad.buttons) : 0;
  // mk9-lauta (2026-12-15): the touch controls are a synthetic pad, which GetControllersState leaves out: their buttons
  // count here too (the menu button is BACK + START: F2, and the game does not take that START)
  if (const uint16_t touch = mk9::touch::Buttons()) {
    buttons |= touch;
    have = true;
  }
  // mk9-lauta (2026-12-22, tests): the script's "UI:" pad (mk9_script_input.h)
  if (rex::input::X_INPUT_STATE script{}; mk9::script_input::OverlayPad(&script)) {
    buttons |= uint16_t(script.gamepad.buttons);
    state.gamepad.left_trigger = std::max<uint8_t>(uint8_t(pad.left_trigger), uint8_t(script.gamepad.left_trigger));
    state.gamepad.right_trigger = std::max<uint8_t>(uint8_t(pad.right_trigger), uint8_t(script.gamepad.right_trigger));
    have = true;
  }
  // mk9-lauta (2026-12-24, issue #22): the player's keys, the buttons of a cabinet among them. Not while they write. In
  // an open window without X, which is ImGui's own there.
  const auto moved = [](int16_t axis) { return std::abs(int(axis)) > 10000; };
  if (buttons || pad.left_trigger || pad.right_trigger || moved(pad.thumb_lx) || moved(pad.thumb_ly)) {
    g_from_keys.store(false, std::memory_order_relaxed);
  }
  const bool two_starts = REXCVAR_GET(mk9_menu_two_starts);
  if ((REXCVAR_GET(mk9_menu_player_keys) || two_starts) && !renut::gpu::overlay::Typing()) {
    const bool open = AnyOpen();
    rex::input::X_INPUT_STATE typed{};
    int typed_starts = 0;
    t_bypass = true;
    const bool keyboard = g_input->GetKeyboardState(open ? WindowsKeys() : std::bitset<256>(), &typed, &typed_starts);
    t_bypass = false;
    starts += typed_starts;
    if (keyboard && REXCVAR_GET(mk9_menu_player_keys)) {
      const auto& keys = typed.gamepad;
      const uint16_t held = uint16_t(keys.buttons) & (open ? uint16_t(~kX) : uint16_t(0xFFFF));
      if (held || keys.left_trigger || keys.right_trigger || moved(keys.thumb_lx) || moved(keys.thumb_ly)) {
        g_from_keys.store(true, std::memory_order_relaxed);
      }
      buttons |= held;
      state.gamepad.left_trigger = std::max<uint8_t>(uint8_t(pad.left_trigger), uint8_t(keys.left_trigger));
      state.gamepad.right_trigger = std::max<uint8_t>(uint8_t(pad.right_trigger), uint8_t(keys.right_trigger));
      if (moved(keys.thumb_lx)) state.gamepad.thumb_lx = keys.thumb_lx;
      if (moved(keys.thumb_ly)) state.gamepad.thumb_ly = keys.thumb_ly;
      have = true;
    }
  }
  // mk9-lauta (2026-12-24, issue #22): both players' START as BACK + START. One alone is kept from the overlay, so the
  // two buttons go down together there; the game reads neither until both are let go (the last one would pause it). Off
  // by default: a controller that shows up twice (Steam Input, DS4Windows) is two STARTs with every press.
  static bool together = false;
  if (!two_starts || !starts) together = false;
  if (two_starts && !IsOpen(kWizard) && !(buttons & kBack)) {
    if (starts >= 2) {
      together = have = true;
      buttons |= kBack | kStart;
    } else {
      buttons &= uint16_t(~kStart);
    }
  }
  const bool window = AnyOpen();
  if (const uint16_t way = StickAsCross(have ? int(pad.thumb_lx) : 0, have ? int(pad.thumb_ly) : 0, window)) buttons |= way;
  if (window) state.gamepad.thumb_lx = state.gamepad.thumb_ly = 0;
  g_pad.store(uint64_t(buttons) | uint64_t(uint8_t(pad.left_trigger)) << 16 |
                  uint64_t(uint8_t(pad.right_trigger)) << 24 | uint64_t(uint16_t(int16_t(pad.thumb_lx))) << 32 |
                  uint64_t(uint16_t(int16_t(pad.thumb_ly))) << 48,
              std::memory_order_relaxed);
  g_have_pad.store(have, std::memory_order_relaxed);
  const uint16_t practice = g_practice_combos.load(std::memory_order_relaxed) ? uint16_t(kLB | kRB | kX) : 0;
  const uint16_t phrases = g_chat_combos.load(std::memory_order_relaxed) ? kDpad : uint16_t(0);
  g_combo_frame.store(together || (have && (buttons & kBack) && (buttons & (kStart | kY | practice | phrases))), std::memory_order_relaxed);
}

bool FromKeys() { return g_from_keys.load(std::memory_order_relaxed); }

bool AnyOpen() { return g_open.load(std::memory_order_relaxed) != 0; }
bool IsOpen(Window window) { return g_open.load(std::memory_order_relaxed) & (1u << uint32_t(window)); }

void SetOpen(Window window, bool open) {
  const uint32_t bit = 1u << uint32_t(window);
  if (open) {
    g_open.fetch_or(bit, std::memory_order_relaxed);
  } else {
    g_open.fetch_and(~bit, std::memory_order_relaxed);
  }
}

bool ToggleOptionsPressed() {
  return ImGui::IsKeyDown(ImGuiKey_GamepadBack) && ImGui::IsKeyPressed(ImGuiKey_GamepadStart, false);
}

bool ToggleOnlinePressed() {
  return ImGui::IsKeyDown(ImGuiKey_GamepadBack) && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceUp, false);
}

bool PracticeRecordPressed() {
  return ImGui::IsKeyDown(ImGuiKey_GamepadBack) && ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false);
}

bool PracticePlayPressed() {
  return ImGui::IsKeyDown(ImGuiKey_GamepadBack) && ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false);
}

bool PracticeLoopPressed() {
  return ImGui::IsKeyDown(ImGuiKey_GamepadBack) && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false);
}

void SetPracticeCombos(bool on) { g_practice_combos.store(on, std::memory_order_relaxed); }

void SetChatCombos(bool on) { g_chat_combos.store(on, std::memory_order_relaxed); }

int TabStep() {
  if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false)) return -1;
  if (ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false)) return 1;
  return 0;
}

void PageScroll() {
  const bool up = ImGui::IsKeyPressed(ImGuiKey_GamepadL2, true);
  const bool down = ImGui::IsKeyPressed(ImGuiKey_GamepadR2, true);
  if ((!up && !down) || !ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) return;
  const float page = ImGui::GetWindowHeight() * 0.85f;
  ImGui::SetScrollY(std::clamp(ImGui::GetScrollY() + (down ? page : -page), 0.0f, ImGui::GetScrollMaxY()));
}

bool ClosePressed() {
  // (a text field: B leaves the field alone, which ImGui does as the frame begins; WantTextInput still says it was)
  return ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) && !ImGui::IsAnyItemActive() && !ImGui::GetIO().WantTextInput &&
         !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) &&
         ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
}

}  // namespace mk9::overlay_input
