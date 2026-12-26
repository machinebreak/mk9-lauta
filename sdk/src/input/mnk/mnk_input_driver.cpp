/**
 * @file        input/mnk/mnk_input_driver.cpp
 * @brief       Keyboard/mouse input driver implementation.
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */
#include <rex/input/mnk/mnk_input_driver.h>

#include <rex/cvar.h>
#include <rex/input/input.h>
#include <rex/logging.h>
#include <rex/ui/keybinds.h>
#include <rex/ui/virtual_key.h>
#include <rex/ui/window.h>

#include <algorithm>
#include <string>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <vector>

REXCVAR_DEFINE_BOOL(mnk_mode, false, "Input", "Enable keyboard/mouse controller emulation");
REXCVAR_DEFINE_BOOL(mnk_mouse, false, "Input",
                    "Use the mouse for the right stick. Off means the right stick comes "
                    "from the keybind_rstick_* keys only");
REXCVAR_DEFINE_DOUBLE(mnk_sensitivity, 1.0, "Input", "Mouse sensitivity for right stick")
    .range(0.01, 10.0);
// mk9-lauta (2026-12-23, issue #38): a pad's stick cannot point both ways, a keyboard's two keys can be down together:
// rolling from back to forward the second is pressed before the first is let go. Both down gave no direction, so
// back, forward + button came out as the button alone.
REXCVAR_DEFINE_STRING(mnk_opposites, "last", "Input",
                      "Two opposite directions held on the keyboard: last (the one pressed last) or neutral (none)")
    .allowed({"last", "neutral"});

REXCVAR_DEFINE_STRING(keybind_a, "Semicolon,Space", "Input/Keybinds/Controller", "A button");
REXCVAR_DEFINE_STRING(keybind_b, "Quote,Backspace", "Input/Keybinds/Controller", "B button");
REXCVAR_DEFINE_STRING(keybind_x, "L", "Input/Keybinds/Controller", "X button");
REXCVAR_DEFINE_STRING(keybind_y, "P", "Input/Keybinds/Controller", "Y button");
REXCVAR_DEFINE_STRING(keybind_left_trigger, "Q,I", "Input/Keybinds/Controller", "Left trigger");
REXCVAR_DEFINE_STRING(keybind_right_trigger, "E,O", "Input/Keybinds/Controller", "Right trigger");
REXCVAR_DEFINE_STRING(keybind_left_shoulder, "1", "Input/Keybinds/Controller", "Left shoulder");
REXCVAR_DEFINE_STRING(keybind_right_shoulder, "3", "Input/Keybinds/Controller", "Right shoulder");
REXCVAR_DEFINE_STRING(keybind_lstick_up, "W", "Input/Keybinds/Controller", "Left stick up");
REXCVAR_DEFINE_STRING(keybind_lstick_down, "S", "Input/Keybinds/Controller", "Left stick down");
REXCVAR_DEFINE_STRING(keybind_lstick_left, "A", "Input/Keybinds/Controller", "Left stick left");
REXCVAR_DEFINE_STRING(keybind_lstick_right, "D", "Input/Keybinds/Controller", "Left stick right");
REXCVAR_DEFINE_STRING(keybind_lstick_press, "F", "Input/Keybinds/Controller", "Left stick press");
REXCVAR_DEFINE_STRING(keybind_rstick_up, "Up", "Input/Keybinds/Controller", "Right stick up");
REXCVAR_DEFINE_STRING(keybind_rstick_down, "Down", "Input/Keybinds/Controller", "Right stick down");
REXCVAR_DEFINE_STRING(keybind_rstick_left, "Left", "Input/Keybinds/Controller", "Right stick left");
REXCVAR_DEFINE_STRING(keybind_rstick_right, "Right", "Input/Keybinds/Controller",
                      "Right stick right");
REXCVAR_DEFINE_STRING(keybind_rstick_press, "K", "Input/Keybinds/Controller", "Right stick press");
REXCVAR_DEFINE_STRING(keybind_dpad_up, "Shift+Up", "Input/Keybinds/Controller", "D-pad up");
REXCVAR_DEFINE_STRING(keybind_dpad_down, "Shift+Down", "Input/Keybinds/Controller", "D-pad down");
REXCVAR_DEFINE_STRING(keybind_dpad_left, "Shift+Left", "Input/Keybinds/Controller", "D-pad left");
REXCVAR_DEFINE_STRING(keybind_dpad_right, "Shift+Right", "Input/Keybinds/Controller",
                      "D-pad right");
REXCVAR_DEFINE_STRING(keybind_back, "Z,Tab", "Input/Keybinds/Controller", "Back button");
REXCVAR_DEFINE_STRING(keybind_start, "X,Return", "Input/Keybinds/Controller", "Start button");
REXCVAR_DEFINE_STRING(keybind_guide, "", "Input/Keybinds/Controller", "Guide button");

// mk9-lauta (2026-11-22, issue #18): a second player on the same keyboard, with keys of their own: a second device
// ("Keyboard 2") the game's device assignment seats on another player. The defaults are the arrows and the numpad,
// away from the first player's letters.
REXCVAR_DEFINE_BOOL(mnk_second_player, false, "Input/Keybinds/Player 2",
                    "A second player on the keyboard: a second device, \"Keyboard 2\", read with the keybind2_* keys");
REXCVAR_DEFINE_STRING(keybind2_a, "Numpad4", "Input/Keybinds/Player 2", "A button");
REXCVAR_DEFINE_STRING(keybind2_b, "Numpad5", "Input/Keybinds/Player 2", "B button");
REXCVAR_DEFINE_STRING(keybind2_x, "Numpad7", "Input/Keybinds/Player 2", "X button");
REXCVAR_DEFINE_STRING(keybind2_y, "Numpad8", "Input/Keybinds/Player 2", "Y button");
REXCVAR_DEFINE_STRING(keybind2_left_trigger, "NumpadPlus", "Input/Keybinds/Player 2", "Left trigger");
REXCVAR_DEFINE_STRING(keybind2_right_trigger, "Numpad6", "Input/Keybinds/Player 2", "Right trigger");
REXCVAR_DEFINE_STRING(keybind2_left_shoulder, "NumpadMinus", "Input/Keybinds/Player 2", "Left shoulder");
REXCVAR_DEFINE_STRING(keybind2_right_shoulder, "Numpad9", "Input/Keybinds/Player 2", "Right shoulder");
REXCVAR_DEFINE_STRING(keybind2_lstick_up, "Up", "Input/Keybinds/Player 2", "Left stick up");
REXCVAR_DEFINE_STRING(keybind2_lstick_down, "Down", "Input/Keybinds/Player 2", "Left stick down");
REXCVAR_DEFINE_STRING(keybind2_lstick_left, "Left", "Input/Keybinds/Player 2", "Left stick left");
REXCVAR_DEFINE_STRING(keybind2_lstick_right, "Right", "Input/Keybinds/Player 2", "Left stick right");
REXCVAR_DEFINE_STRING(keybind2_start, "Numpad0", "Input/Keybinds/Player 2", "Start button");
REXCVAR_DEFINE_STRING(keybind2_back, "NumpadStar", "Input/Keybinds/Player 2", "Back button");

namespace rex::input::mnk {

namespace {

// A single device, so its handle is a constant. mk9-lauta (2026-11-22, issue #18): and the second keyboard player's.
constexpr rex::input::DeviceId kMnkDevice = static_cast<rex::input::DeviceId>(0x4D4E4B00);
constexpr rex::input::DeviceId kMnkDevice2 = static_cast<rex::input::DeviceId>(0x4D4E4B01);

// Bind values are a comma-separated list of alternatives, each optionally
// carrying modifier prefixes: "Q,I" or "Shift+W". "Shift+Up" stays silent
// without Shift, and "Up" stays silent while Shift is held if another bind says
// "Shift+Up": that is what lets the D-pad share the arrow keys.
// mk9-lauta (2026-12-23): any other key plays whatever modifier is held. The
// match was exact for every key, so holding Shift, Ctrl or Alt (a finger resting
// on it, a hotkey of another program) turned the whole keyboard dead, and a
// modifier alone could not be bound.
constexpr uint8_t kModShift = 1u << 0;
constexpr uint8_t kModCtrl = 1u << 1;
constexpr uint8_t kModAlt = 1u << 2;

uint8_t LiveModifiers(const uint64_t (&held)[256]) {
  uint8_t mods = 0;
  if (held[static_cast<uint16_t>(rex::ui::VirtualKey::kShift)])
    mods |= kModShift;
  if (held[static_cast<uint16_t>(rex::ui::VirtualKey::kControl)])
    mods |= kModCtrl;
  if (held[static_cast<uint16_t>(rex::ui::VirtualKey::kMenu)])
    mods |= kModAlt;
  return mods;
}

// Strips leading modifier prefixes off 'token', advancing it to the bare key
// name and returning the mask they require.
uint8_t TakeModifiers(std::string_view& token) {
  uint8_t mods = 0;
  for (;;) {
    size_t plus = token.find('+');
    if (plus == std::string_view::npos || plus == 0) {
      break;
    }
    std::string_view head = token.substr(0, plus);
    uint8_t bit = 0;
    if (head == "Shift") {
      bit = kModShift;
    } else if (head == "Ctrl" || head == "Control") {
      bit = kModCtrl;
    } else if (head == "Alt") {
      bit = kModAlt;
    } else {
      break;
    }
    mods |= bit;
    token.remove_prefix(plus + 1);
  }
  return mods;
}

std::string_view TrimSpaces(std::string_view s) {
  while (!s.empty() && s.front() == ' ') {
    s.remove_prefix(1);
  }
  while (!s.empty() && s.back() == ' ') {
    s.remove_suffix(1);
  }
  return s;
}

// mk9-lauta (2026-12-23): a bind's keys, parsed when its text changes (each frame looked every name up again).
struct BoundKey {
  uint8_t vk = 0;
  uint8_t mods = 0;
};
struct Bind {
  std::string text;
  std::vector<BoundKey> keys;
  // Whether the text was another one.
  bool Update(const std::string& now) {
    if (now == text) return false;
    text = now;
    keys.clear();
    std::string_view rest(text);
    while (!rest.empty()) {
      const size_t comma = rest.find(',');
      std::string_view token = TrimSpaces(rest.substr(0, comma));
      rest = comma == std::string_view::npos ? std::string_view() : rest.substr(comma + 1);
      if (token.empty()) continue;
      const uint8_t mods = TakeModifiers(token);
      const uint16_t vk = static_cast<uint16_t>(rex::ui::ParseVirtualKey(token));
      if (vk && vk < 256) keys.push_back({uint8_t(vk), mods});
    }
    return true;
  }
};

// One player's keys.
struct Binds {
  Bind a, b, x, y, lb, rb, lt, rt, start, back, guide, l3, r3;
  Bind up, down, left, right;                  // the left stick
  Bind dpad_up, dpad_down, dpad_left, dpad_right;
  Bind r_up, r_down, r_left, r_right;          // the right stick
  std::vector<BoundKey> with_modifiers;        // every key bound with one, of any of them

  template <typename Each>
  void ForEach(Each&& each) {
    for (Bind* bind : {&a, &b, &x, &y, &lb, &rb, &lt, &rt, &start, &back, &guide, &l3, &r3, &up, &down, &left, &right,
                       &dpad_up, &dpad_down, &dpad_left, &dpad_right, &r_up, &r_down, &r_left, &r_right}) {
      each(*bind);
    }
  }
  void Changed() {
    with_modifiers.clear();
    ForEach([this](const Bind& bind) {
      for (const BoundKey& key : bind.keys) {
        if (key.mods) with_modifiers.push_back(key);
      }
    });
  }
};

// The keys held, read through one player's binds.
class Reader {
 public:
  Reader(const uint64_t (&held)[256], const Binds& binds)
      : held_(held), binds_(binds), mods_(LiveModifiers(held)), last_wins_(REXCVAR_GET(mnk_opposites) != "neutral") {}

  // 0: up; else its place among the presses (the last one pressed of the bind's keys).
  uint64_t Held(const Bind& bind) const {
    uint64_t newest = 0;
    for (const BoundKey& key : bind.keys) {
      if (!held_[key.vk]) continue;
      if (key.mods ? key.mods != mods_ : mods_ && Claimed(key.vk)) continue;
      newest = std::max(newest, held_[key.vk]);
    }
    return newest;
  }
  uint16_t Button(const Bind& bind, uint16_t bit) const { return Held(bind) ? bit : uint16_t(0); }
  uint8_t Trigger(const Bind& bind) const { return Held(bind) ? 0xFF : 0; }

  // -1, 0 or 1. Both held: the last one pressed, or none (mnk_opposites).
  int Axis(const Bind& negative, const Bind& positive) const {
    const uint64_t n = Held(negative), p = Held(positive);
    if (n && p) return !last_wins_ ? 0 : p > n ? 1 : -1;
    return p ? 1 : n ? -1 : 0;
  }

 private:
  // Another bind has this key with the modifiers held now ("Shift+Up" while Shift is down: not "Up").
  bool Claimed(uint8_t vk) const {
    return std::any_of(binds_.with_modifiers.begin(), binds_.with_modifiers.end(),
                       [&](const BoundKey& key) { return key.vk == vk && key.mods == mods_; });
  }

  const uint64_t (&held_)[256];
  const Binds& binds_;
  uint8_t mods_;
  bool last_wins_;
};

// A stick's position as the pad gives it.
int16_t Tilt(int direction) { return static_cast<int16_t>(direction * INT16_MAX); }

uint64_t NowUs() {
  return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count());
}

std::atomic<bool> mouse_look_active{true};

}  // namespace

void SetMouseLookActive(bool active) {
  mouse_look_active.store(active, std::memory_order_relaxed);
}

bool IsMouseLookActive() {
  return mouse_look_active.load(std::memory_order_relaxed);
}

using rex::ui::VirtualKey;

MnkInputDriver::MnkInputDriver(rex::ui::Window* window, size_t window_z_order)
    : InputDriver(window, window_z_order) {}

MnkInputDriver::~MnkInputDriver() {
  // Detach handled by OnClosing; if window outlives the driver, clean up here.
  DetachFromWindow();
}

X_STATUS MnkInputDriver::Setup() {
  return X_STATUS_SUCCESS;
}

void MnkInputDriver::OnWindowAvailable(rex::ui::Window* window) {
  if (window) {
    {
      std::lock_guard lock(state_mutex_);
      attached_window_ = window;
    }
    window->AddInputListener(this, window_z_order());
    window->AddListener(this);
  }
}

void MnkInputDriver::OnClosing(rex::ui::UIEvent&) {
  DetachFromWindow();
}

void MnkInputDriver::DetachFromWindow() {
  rex::ui::Window* window = attached_window_;
  if (!window) {
    return;
  }
  window->app_context().CallInUIThreadSynchronous([this, window] {
    // Detach first so nothing new is queued, then run out what already was.
    {
      std::lock_guard lock(state_mutex_);
      attached_window_ = nullptr;
    }
    if (mouse_capture_update_queued_.load(std::memory_order_relaxed)) {
      window->app_context().ExecutePendingFunctionsFromUIThread();
    }
    ReleaseMouseCaptureFromUIThread(window);
    window->RemoveInputListener(this);
    window->RemoveListener(this);
  });
}

bool MnkInputDriver::IsEnabled() const {
  return REXCVAR_GET(mnk_mode);
}

// The first player's keys, as the options have them now (with state_mutex_ held).
static const Binds& PlayerBinds() {
  static Binds binds;
  bool changed = false;
  changed |= binds.a.Update(REXCVAR_GET(keybind_a));
  changed |= binds.b.Update(REXCVAR_GET(keybind_b));
  changed |= binds.x.Update(REXCVAR_GET(keybind_x));
  changed |= binds.y.Update(REXCVAR_GET(keybind_y));
  changed |= binds.lb.Update(REXCVAR_GET(keybind_left_shoulder));
  changed |= binds.rb.Update(REXCVAR_GET(keybind_right_shoulder));
  changed |= binds.lt.Update(REXCVAR_GET(keybind_left_trigger));
  changed |= binds.rt.Update(REXCVAR_GET(keybind_right_trigger));
  changed |= binds.start.Update(REXCVAR_GET(keybind_start));
  changed |= binds.back.Update(REXCVAR_GET(keybind_back));
  changed |= binds.guide.Update(REXCVAR_GET(keybind_guide));
  changed |= binds.l3.Update(REXCVAR_GET(keybind_lstick_press));
  changed |= binds.r3.Update(REXCVAR_GET(keybind_rstick_press));
  changed |= binds.up.Update(REXCVAR_GET(keybind_lstick_up));
  changed |= binds.down.Update(REXCVAR_GET(keybind_lstick_down));
  changed |= binds.left.Update(REXCVAR_GET(keybind_lstick_left));
  changed |= binds.right.Update(REXCVAR_GET(keybind_lstick_right));
  changed |= binds.dpad_up.Update(REXCVAR_GET(keybind_dpad_up));
  changed |= binds.dpad_down.Update(REXCVAR_GET(keybind_dpad_down));
  changed |= binds.dpad_left.Update(REXCVAR_GET(keybind_dpad_left));
  changed |= binds.dpad_right.Update(REXCVAR_GET(keybind_dpad_right));
  changed |= binds.r_up.Update(REXCVAR_GET(keybind_rstick_up));
  changed |= binds.r_down.Update(REXCVAR_GET(keybind_rstick_down));
  changed |= binds.r_left.Update(REXCVAR_GET(keybind_rstick_left));
  changed |= binds.r_right.Update(REXCVAR_GET(keybind_rstick_right));
  if (changed) binds.Changed();
  return binds;
}

// The second player's (mnk_second_player), the same way.
static const Binds& SecondPlayerBinds() {
  static Binds binds;
  bool changed = false;
  changed |= binds.a.Update(REXCVAR_GET(keybind2_a));
  changed |= binds.b.Update(REXCVAR_GET(keybind2_b));
  changed |= binds.x.Update(REXCVAR_GET(keybind2_x));
  changed |= binds.y.Update(REXCVAR_GET(keybind2_y));
  changed |= binds.lb.Update(REXCVAR_GET(keybind2_left_shoulder));
  changed |= binds.rb.Update(REXCVAR_GET(keybind2_right_shoulder));
  changed |= binds.lt.Update(REXCVAR_GET(keybind2_left_trigger));
  changed |= binds.rt.Update(REXCVAR_GET(keybind2_right_trigger));
  changed |= binds.start.Update(REXCVAR_GET(keybind2_start));
  changed |= binds.back.Update(REXCVAR_GET(keybind2_back));
  changed |= binds.up.Update(REXCVAR_GET(keybind2_lstick_up));
  changed |= binds.down.Update(REXCVAR_GET(keybind2_lstick_down));
  changed |= binds.left.Update(REXCVAR_GET(keybind2_lstick_left));
  changed |= binds.right.Update(REXCVAR_GET(keybind2_lstick_right));
  if (changed) binds.Changed();
  return binds;
}

void MnkInputDriver::EnumerateDevices(std::vector<DeviceInfo>& out) {
  // Disabled means no device at all, so it never occupies a guest user slot.
  if (!IsEnabled()) {
    return;
  }
  DeviceInfo info;
  info.id = kMnkDevice;
  info.name = "Keyboard and Mouse";
  info.synthetic = true;
  out.push_back(info);
  if (REXCVAR_GET(mnk_second_player)) {
    DeviceInfo second;
    second.id = kMnkDevice2;
    second.name = "Keyboard 2";
    second.synthetic = true;
    out.push_back(second);
  }
}

// The device's handle, when it is one of this driver's (the second only while mnk_second_player is on): its index.
int MnkInputDriver::DeviceIndex(DeviceId id) const {
  if (!IsEnabled()) return -1;
  if (id == kMnkDevice) return 0;
  if (id == kMnkDevice2 && REXCVAR_GET(mnk_second_player)) return 1;
  return -1;
}

X_RESULT MnkInputDriver::GetDeviceCapabilities(DeviceId id, uint32_t flags,
                                               X_INPUT_CAPABILITIES* out_caps) {
  if (DeviceIndex(id) < 0) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }
  if (out_caps) {
    std::memset(out_caps, 0, sizeof(*out_caps));
    out_caps->type = 0x01;
    out_caps->sub_type = 0x01;
    out_caps->flags = 0;
    out_caps->gamepad.buttons = 0xFFFF;
    out_caps->gamepad.left_trigger = 0xFF;
    out_caps->gamepad.right_trigger = 0xFF;
    out_caps->gamepad.thumb_lx = static_cast<int16_t>(0x7FFF);
    out_caps->gamepad.thumb_ly = static_cast<int16_t>(0x7FFF);
    out_caps->gamepad.thumb_rx = static_cast<int16_t>(0x7FFF);
    out_caps->gamepad.thumb_ry = static_cast<int16_t>(0x7FFF);
    out_caps->vibration.left_motor_speed = 0xFFFF;
    out_caps->vibration.right_motor_speed = 0xFFFF;
  }
  return X_ERROR_SUCCESS;
}

void MnkInputDriver::BeginFrame() {
  const bool playing = is_active() && has_focus_;
  std::lock_guard lock(state_mutex_);
  framed_ = true;
  TakeKeysLocked(playing);
}

void MnkInputDriver::TakeKeysLocked(bool playing) {
  auto apply = [this](const ChangeQueue::Change& change) {
    held_[change.control & 0xFF] = change.down ? ++presses_ : 0;
  };
  if (playing) {
    key_changes_.TakeFrame(NowUs(), apply);
  } else {
    key_changes_.TakeAll(apply);  // a menu in front: what is done meanwhile is not the game's, now or later
  }
}

X_RESULT MnkInputDriver::GetDeviceState(DeviceId id, X_INPUT_STATE* out_state) {
  const int device = DeviceIndex(id);
  if (device < 0) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }
  if (device == 1) {
    return GetSecondPlayerState(out_state);
  }

  // Mass Effect test harness (host only): SA2_AUTO_INPUT="T:BTN[:SECONDS];..." scripts the pad
  // from the first poll, ignoring window focus, so unattended runs can get past menus and move.
  // BTN: A B X Y START BACK LB RB LT RT UP DOWN LEFT RIGHT LX+ LX- LY+ LY- RX+ RX- RY+ RY-.
  if (const char* script = std::getenv("SA2_AUTO_INPUT"); script && *script) {
    static const auto start = std::chrono::steady_clock::now();
    const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    uint16_t b = 0; uint8_t lt = 0, rt = 0; int32_t lx = 0, ly = 0, rx = 0, ry = 0;
    std::string_view rest(script);
    while (!rest.empty()) {
      const size_t semi = rest.find(';');
      std::string_view item = rest.substr(0, semi);
      rest = semi == std::string_view::npos ? std::string_view{} : rest.substr(semi + 1);
      const size_t c1 = item.find(':');
      if (c1 == std::string_view::npos) continue;
      const size_t c2 = item.find(':', c1 + 1);
      const double at = std::atof(std::string(item.substr(0, c1)).c_str());
      const std::string btn(item.substr(c1 + 1, c2 == std::string_view::npos ? std::string_view::npos : c2 - c1 - 1));
      const double dur = c2 == std::string_view::npos ? 0.25 : std::atof(std::string(item.substr(c2 + 1)).c_str());
      if (t < at || t >= at + dur) continue;
      if (btn == "A") b |= X_INPUT_GAMEPAD_A; else if (btn == "B") b |= X_INPUT_GAMEPAD_B;
      else if (btn == "X") b |= X_INPUT_GAMEPAD_X; else if (btn == "Y") b |= X_INPUT_GAMEPAD_Y;
      else if (btn == "START") b |= X_INPUT_GAMEPAD_START; else if (btn == "BACK") b |= X_INPUT_GAMEPAD_BACK;
      else if (btn == "LB") b |= X_INPUT_GAMEPAD_LEFT_SHOULDER; else if (btn == "RB") b |= X_INPUT_GAMEPAD_RIGHT_SHOULDER;
      else if (btn == "UP") b |= X_INPUT_GAMEPAD_DPAD_UP; else if (btn == "DOWN") b |= X_INPUT_GAMEPAD_DPAD_DOWN;
      else if (btn == "LEFT") b |= X_INPUT_GAMEPAD_DPAD_LEFT; else if (btn == "RIGHT") b |= X_INPUT_GAMEPAD_DPAD_RIGHT;
      else if (btn == "LT") lt = 0xFF; else if (btn == "RT") rt = 0xFF;
      else if (btn == "LX+") lx = INT16_MAX; else if (btn == "LX-") lx = -INT16_MAX;
      else if (btn == "LY+") ly = INT16_MAX; else if (btn == "LY-") ly = -INT16_MAX;
      else if (btn == "RX+") rx = INT16_MAX; else if (btn == "RX-") rx = -INT16_MAX;
      else if (btn == "RY+") ry = INT16_MAX; else if (btn == "RY-") ry = -INT16_MAX;
    }
    if (out_state) {
      std::memset(out_state, 0, sizeof(*out_state));
      out_state->packet_number = ++packet_number_;
      out_state->gamepad.buttons = b;
      out_state->gamepad.left_trigger = lt;
      out_state->gamepad.right_trigger = rt;
      out_state->gamepad.thumb_lx = int16_t(lx);
      out_state->gamepad.thumb_ly = int16_t(ly);
      out_state->gamepad.thumb_rx = int16_t(rx);
      out_state->gamepad.thumb_ry = int16_t(ry);
    }
    return X_ERROR_SUCCESS;
  }

  // Mouse look is opt in. Without this gate, keyboard input alone would hide
  // and lock the cursor, breaking the ImGui overlays.
  QueueMouseCaptureUpdate(IsEnabled() && REXCVAR_GET(mnk_mouse) && IsMouseLookActive() &&
                          has_focus_ && is_active());

  if (!is_active() || !has_focus_) {
    if (out_state) {
      std::memset(out_state, 0, sizeof(*out_state));
      out_state->packet_number = packet_number_;
    }
    return X_ERROR_SUCCESS;
  }

  std::lock_guard lock(state_mutex_);
  if (!framed_) TakeKeysLocked(true);

  const Binds& binds = PlayerBinds();
  const Reader keys(held_, binds);
  uint16_t buttons = 0;
  buttons |= keys.Button(binds.a, X_INPUT_GAMEPAD_A);
  buttons |= keys.Button(binds.b, X_INPUT_GAMEPAD_B);
  buttons |= keys.Button(binds.x, X_INPUT_GAMEPAD_X);
  buttons |= keys.Button(binds.y, X_INPUT_GAMEPAD_Y);
  buttons |= keys.Button(binds.lb, X_INPUT_GAMEPAD_LEFT_SHOULDER);
  buttons |= keys.Button(binds.rb, X_INPUT_GAMEPAD_RIGHT_SHOULDER);
  buttons |= keys.Button(binds.l3, X_INPUT_GAMEPAD_LEFT_THUMB);
  buttons |= keys.Button(binds.r3, X_INPUT_GAMEPAD_RIGHT_THUMB);
  buttons |= keys.Button(binds.back, X_INPUT_GAMEPAD_BACK);
  buttons |= keys.Button(binds.start, X_INPUT_GAMEPAD_START);
  buttons |= keys.Button(binds.guide, X_INPUT_GAMEPAD_GUIDE);
  const int dpad_x = keys.Axis(binds.dpad_left, binds.dpad_right);
  const int dpad_y = keys.Axis(binds.dpad_down, binds.dpad_up);
  if (dpad_x) buttons |= dpad_x > 0 ? X_INPUT_GAMEPAD_DPAD_RIGHT : X_INPUT_GAMEPAD_DPAD_LEFT;
  if (dpad_y) buttons |= dpad_y > 0 ? X_INPUT_GAMEPAD_DPAD_UP : X_INPUT_GAMEPAD_DPAD_DOWN;

  const uint8_t lt = keys.Trigger(binds.lt);
  const uint8_t rt = keys.Trigger(binds.rt);
  const int32_t lx = Tilt(keys.Axis(binds.left, binds.right));
  const int32_t ly = Tilt(keys.Axis(binds.down, binds.up));
  int32_t rx = Tilt(keys.Axis(binds.r_left, binds.r_right));
  int32_t ry = Tilt(keys.Axis(binds.r_down, binds.r_up));

  if (REXCVAR_GET(mnk_mouse) && IsMouseLookActive()) {
    double sensitivity = REXCVAR_GET(mnk_sensitivity);
    constexpr double kBaseScale = 200.0;
    rx += static_cast<int32_t>(double(mouse_dx_) * sensitivity * kBaseScale);
    ry += static_cast<int32_t>(double(-mouse_dy_) * sensitivity * kBaseScale);
  }
  // Drained unconditionally: deltas keep accumulating in OnMouseMove while the
  // mouse is off, and toggling it on would otherwise dump the whole backlog
  // into one frame as a camera snap.
  mouse_dx_ = 0.0f;
  mouse_dy_ = 0.0f;

  auto clamp16 = [](int32_t v) -> int16_t {
    return static_cast<int16_t>(std::clamp(v, (int32_t)INT16_MIN, (int32_t)INT16_MAX));
  };

  packet_number_++;

  if (out_state) {
    out_state->packet_number = packet_number_;
    out_state->gamepad.buttons = buttons;
    out_state->gamepad.left_trigger = lt;
    out_state->gamepad.right_trigger = rt;
    out_state->gamepad.thumb_lx = clamp16(lx);
    out_state->gamepad.thumb_ly = clamp16(ly);
    out_state->gamepad.thumb_rx = clamp16(rx);
    out_state->gamepad.thumb_ry = clamp16(ry);
  }
  return X_ERROR_SUCCESS;
}

// mk9-lauta (2026-11-22, issue #18): the second keyboard player's pad: the same keyboard read with keybind2_*, no mouse
// and no test script.
X_RESULT MnkInputDriver::GetSecondPlayerState(X_INPUT_STATE* out_state) {
  if (!is_active() || !has_focus_) {
    if (out_state) {
      std::memset(out_state, 0, sizeof(*out_state));
      out_state->packet_number = packet_number2_;
    }
    return X_ERROR_SUCCESS;
  }
  std::lock_guard lock(state_mutex_);
  if (!framed_) TakeKeysLocked(true);
  const Binds& binds = SecondPlayerBinds();
  const Reader keys(held_, binds);
  uint16_t buttons = 0;
  buttons |= keys.Button(binds.a, X_INPUT_GAMEPAD_A);
  buttons |= keys.Button(binds.b, X_INPUT_GAMEPAD_B);
  buttons |= keys.Button(binds.x, X_INPUT_GAMEPAD_X);
  buttons |= keys.Button(binds.y, X_INPUT_GAMEPAD_Y);
  buttons |= keys.Button(binds.lb, X_INPUT_GAMEPAD_LEFT_SHOULDER);
  buttons |= keys.Button(binds.rb, X_INPUT_GAMEPAD_RIGHT_SHOULDER);
  buttons |= keys.Button(binds.back, X_INPUT_GAMEPAD_BACK);
  buttons |= keys.Button(binds.start, X_INPUT_GAMEPAD_START);
  packet_number2_++;
  if (out_state) {
    std::memset(out_state, 0, sizeof(*out_state));
    out_state->packet_number = packet_number2_;
    out_state->gamepad.buttons = buttons;
    out_state->gamepad.left_trigger = keys.Trigger(binds.lt);
    out_state->gamepad.right_trigger = keys.Trigger(binds.rt);
    out_state->gamepad.thumb_lx = Tilt(keys.Axis(binds.left, binds.right));
    out_state->gamepad.thumb_ly = Tilt(keys.Axis(binds.down, binds.up));
  }
  return X_ERROR_SUCCESS;
}

// mk9-lauta (2026-12-24, issue #22): both players' keys as they are now. The game's own reading (held_, its frames) is
// left as it is.
bool MnkInputDriver::GetKeyboardState(const std::bitset<256>& skip, X_INPUT_STATE* out_state, int* starts) {
  if (!IsEnabled() || !is_active() || !has_focus_) return false;
  std::lock_guard lock(state_mutex_);
  uint64_t held[256];
  for (size_t vk = 0; vk < 256; ++vk) held[vk] = key_down_[vk] && !skip[vk] ? 1 : 0;
  std::memset(out_state, 0, sizeof(*out_state));
  uint16_t buttons = 0;
  uint8_t lt = 0, rt = 0;
  int x = 0, y = 0;
  const auto add = [&](const Binds& binds) {
    const Reader keys(held, binds);
    const struct { const Bind& bind; uint16_t bit; } map[] = {
        {binds.a, X_INPUT_GAMEPAD_A}, {binds.b, X_INPUT_GAMEPAD_B}, {binds.x, X_INPUT_GAMEPAD_X},
        {binds.y, X_INPUT_GAMEPAD_Y}, {binds.lb, X_INPUT_GAMEPAD_LEFT_SHOULDER},
        {binds.rb, X_INPUT_GAMEPAD_RIGHT_SHOULDER}, {binds.start, X_INPUT_GAMEPAD_START},
        {binds.back, X_INPUT_GAMEPAD_BACK}, {binds.dpad_up, X_INPUT_GAMEPAD_DPAD_UP},
        {binds.dpad_down, X_INPUT_GAMEPAD_DPAD_DOWN}, {binds.dpad_left, X_INPUT_GAMEPAD_DPAD_LEFT},
        {binds.dpad_right, X_INPUT_GAMEPAD_DPAD_RIGHT}};
    for (const auto& m : map) buttons |= keys.Button(m.bind, m.bit);
    lt |= keys.Trigger(binds.lt);
    rt |= keys.Trigger(binds.rt);
    if (const int to = keys.Axis(binds.left, binds.right)) x = to;
    if (const int to = keys.Axis(binds.down, binds.up)) y = to;
  };
  add(PlayerBinds());
  if (REXCVAR_GET(mnk_second_player)) add(SecondPlayerBinds());
  if (starts) {
    const auto down = [&](const BoundKey& key) { return key_down_[key.vk] != 0; };
    const auto& first = PlayerBinds().start.keys;
    *starts = std::any_of(first.begin(), first.end(), down) ? 1 : 0;
    if (REXCVAR_GET(mnk_second_player)) {
      // (a key both have, written by hand in mk9.toml, is one press)
      const auto& second = SecondPlayerBinds().start.keys;
      *starts += std::any_of(second.begin(), second.end(), [&](const BoundKey& key) {
        return down(key) && std::none_of(first.begin(), first.end(), [&](const BoundKey& other) { return other.vk == key.vk; });
      });
    }
  }
  out_state->gamepad.buttons = buttons;
  out_state->gamepad.left_trigger = lt;
  out_state->gamepad.right_trigger = rt;
  out_state->gamepad.thumb_lx = Tilt(x);
  out_state->gamepad.thumb_ly = Tilt(y);
  return true;
}

X_RESULT MnkInputDriver::SetDeviceVibration(DeviceId id, X_INPUT_VIBRATION* vibration) {
  if (DeviceIndex(id) < 0) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }
  return X_ERROR_SUCCESS;
}

X_RESULT MnkInputDriver::GetDeviceKeystroke(DeviceId id, uint32_t flags,
                                            X_INPUT_KEYSTROKE* out_keystroke) {
  const int device = DeviceIndex(id);
  if (device < 0) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }
  if (device == 1) {
    return X_ERROR_EMPTY;  // the keystrokes are the first device's
  }
  std::lock_guard lock(state_mutex_);
  if (keystroke_queue_.empty()) {
    return X_ERROR_EMPTY;
  }
  if (out_keystroke) {
    *out_keystroke = keystroke_queue_.front();
  }
  keystroke_queue_.pop();
  return X_ERROR_SUCCESS;
}

void MnkInputDriver::EnqueueKeystroke(uint16_t vk_pad, bool down) {
  X_INPUT_KEYSTROKE ks = {};
  ks.virtual_key = vk_pad;
  ks.unicode = 0;
  ks.flags = down ? X_INPUT_KEYSTROKE_KEYDOWN : X_INPUT_KEYSTROKE_KEYUP;
  // InputSystem stamps the guest user this device is assigned to.
  ks.user_index = 0;
  ks.hid_code = 0;
  keystroke_queue_.push(ks);
}

void MnkInputDriver::QueueMouseCaptureUpdate(bool should_capture) {
  mouse_capture_requested_.store(should_capture, std::memory_order_relaxed);
  bool already_queued = false;
  if (!mouse_capture_update_queued_.compare_exchange_strong(already_queued, true)) {
    return;
  }
  // mk9-lauta (2026-12-26): posted with state_mutex_ released. Posting takes SDL's lock of the event watchers, which the
  // window's thread holds while it closes the window (SDL sends SDL_EVENT_QUIT through a watcher), and closing asks for
  // state_mutex_ (OnLostFocus): each could wait for the other forever, and the window never closed.
  rex::ui::WindowedAppContext* context = nullptr;
  {
    std::lock_guard lock(state_mutex_);
    if (attached_window_) context = &attached_window_->app_context();
  }
  if (!context) {
    mouse_capture_update_queued_.store(false, std::memory_order_relaxed);
    return;
  }
  // Deferred, not CallInUIThread: this is the game's thread, and the capture belongs to the window's.
  context->CallInUIThreadDeferred([this] {
    mouse_capture_update_queued_.store(false, std::memory_order_relaxed);
    ApplyMouseCaptureFromUIThread();
  });
}

void MnkInputDriver::ApplyMouseCaptureFromUIThread() {
  rex::ui::Window* window = attached_window_;
  if (!window) {
    return;
  }
  bool should_capture = mouse_capture_requested_.load(std::memory_order_relaxed);
  if (should_capture == mouse_captured_) {
    return;
  }
  if (!should_capture) {
    ReleaseMouseCaptureFromUIThread(window);
    return;
  }
  mouse_captured_ = true;
  precapture_cursor_visibility_ = window->GetCursorVisibility();
  window->SetCursorVisibility(rex::ui::Window::CursorVisibility::kHidden);
  window->CaptureMouse();
  relative_mouse_mode_ = window->SetRelativeMouseMode(true);
  if (!relative_mouse_mode_) {
    REXLOG_WARN("Pointer lock unavailable, mouse look falls back to recentering the cursor");
  }
  // Reset deltas to avoid a spike on capture start
  std::lock_guard lock(state_mutex_);
  mouse_dx_ = 0.0f;
  mouse_dy_ = 0.0f;
}

void MnkInputDriver::ReleaseMouseCaptureFromUIThread(rex::ui::Window* window) {
  if (!mouse_captured_) {
    return;
  }
  mouse_captured_ = false;
  window->SetCursorVisibility(precapture_cursor_visibility_);
  window->SetRelativeMouseMode(false);
  relative_mouse_mode_ = false;
  window->ReleaseMouse();
}

void MnkInputDriver::RecenterCursorFromUIThread(int32_t x, int32_t y) {
  rex::ui::Window* window = attached_window_;
  if (!window) {
    return;
  }
  int32_t width = int32_t(window->GetActualPhysicalWidth());
  int32_t height = int32_t(window->GetActualPhysicalHeight());
  if (width <= 0 || height <= 0) {
    return;
  }
  // Only once the pointer has drifted well off the middle, to keep warps rare.
  if (std::abs(x - width / 2) < width / 4 && std::abs(y - height / 2) < height / 4) {
    return;
  }
  int32_t center_x = 0;
  int32_t center_y = 0;
  if (window->WarpMouseToCenter(center_x, center_y)) {
    prev_mouse_x_ = center_x;
    prev_mouse_y_ = center_y;
  }
}

void MnkInputDriver::SetKeyState(uint16_t vk, bool down) {
  if (vk < 256 && key_down_[vk] != down) {  // (the keyboard's own repeats are not presses)
    key_down_[vk] = down;
    key_changes_.Push(NowUs(), vk, down);
  }
}

void MnkInputDriver::OnKeyDown(rex::ui::KeyEvent& e) {
  if (!IsEnabled() || !has_focus_)
    return;
  std::lock_guard lock(state_mutex_);
  uint16_t vk = static_cast<uint16_t>(e.virtual_key());
  SetKeyState(vk, true);
}

void MnkInputDriver::OnKeyUp(rex::ui::KeyEvent& e) {
  if (!IsEnabled())
    return;
  std::lock_guard lock(state_mutex_);
  uint16_t vk = static_cast<uint16_t>(e.virtual_key());
  SetKeyState(vk, false);
}

void MnkInputDriver::OnMouseDown(rex::ui::MouseEvent& e) {
  if (!IsEnabled() || !has_focus_)
    return;
  std::lock_guard lock(state_mutex_);
  switch (e.button()) {
    case rex::ui::MouseEvent::Button::kLeft:
      SetKeyState(static_cast<uint16_t>(VirtualKey::kLButton), true);
      break;
    case rex::ui::MouseEvent::Button::kRight:
      SetKeyState(static_cast<uint16_t>(VirtualKey::kRButton), true);
      break;
    case rex::ui::MouseEvent::Button::kMiddle:
      SetKeyState(static_cast<uint16_t>(VirtualKey::kMButton), true);
      break;
    default:
      break;
  }
}

void MnkInputDriver::OnMouseUp(rex::ui::MouseEvent& e) {
  if (!IsEnabled())
    return;
  std::lock_guard lock(state_mutex_);
  switch (e.button()) {
    case rex::ui::MouseEvent::Button::kLeft:
      SetKeyState(static_cast<uint16_t>(VirtualKey::kLButton), false);
      break;
    case rex::ui::MouseEvent::Button::kRight:
      SetKeyState(static_cast<uint16_t>(VirtualKey::kRButton), false);
      break;
    case rex::ui::MouseEvent::Button::kMiddle:
      SetKeyState(static_cast<uint16_t>(VirtualKey::kMButton), false);
      break;
    default:
      break;
  }
}

void MnkInputDriver::OnMouseMove(rex::ui::MouseEvent& e) {
  if (!IsEnabled() || !has_focus_)
    return;
  int32_t x = e.x();
  int32_t y = e.y();
  {
    std::lock_guard lock(state_mutex_);
    if (relative_mouse_mode_) {
      // The pointer is locked, so the absolute position no longer moves.
      mouse_dx_ += e.dx();
      mouse_dy_ += e.dy();
    } else {
      mouse_dx_ += float(x - prev_mouse_x_);
      mouse_dy_ += float(y - prev_mouse_y_);
    }
  }
  prev_mouse_x_ = x;
  prev_mouse_y_ = y;
  // Without a pointer lock the cursor still has to be kept off the edges.
  if (mouse_captured_ && !relative_mouse_mode_) {
    RecenterCursorFromUIThread(x, y);
  }
}

void MnkInputDriver::OnLostFocus(rex::ui::UISetupEvent&) {
  has_focus_ = false;
  // Withdraw the request too, or an update queued before the focus loss grabs
  // the cursor straight back.
  mouse_capture_requested_.store(false, std::memory_order_relaxed);
  {
    std::lock_guard lock(state_mutex_);
    std::memset(key_down_, 0, sizeof(key_down_));
    key_changes_.Clear();  // (their releases go to another window)
    std::memset(held_, 0, sizeof(held_));
    mouse_dx_ = 0.0f;
    mouse_dy_ = 0.0f;
  }
  if (attached_window_) {
    ReleaseMouseCaptureFromUIThread(attached_window_);
  }
}

void MnkInputDriver::OnGotFocus(rex::ui::UISetupEvent&) {
  has_focus_ = true;
}

}  // namespace rex::input::mnk
