#pragma once
/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2013 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#include <atomic>
#include <bitset>
#include <memory>
#include <vector>

#include <rex/input/device_assignment.h>
#include <rex/input/input.h>
#include <rex/input/input_driver.h>
#include <rex/input/state_merge.h>
#include <rex/system/interfaces/input.h>

namespace rex::ui {
class Window;
}

namespace rex::input {

class InputSystem : public system::IInputSystem {
 public:
  explicit InputSystem(rex::ui::Window* window);
  ~InputSystem() override;

  rex::ui::Window* window() const { return window_; }

  X_STATUS Setup() override;
  void Shutdown() override;

  void AddDriver(std::unique_ptr<InputDriver> driver);
  void AttachWindow(rex::ui::Window* window);
  void SetActiveCallback(std::function<bool()> callback);

  /// Replaces any previous assignment. Call before the guest starts polling.
  void SetDeviceAssignment(std::unique_ptr<DeviceAssignment> assignment);

  X_RESULT GetCapabilities(uint32_t user_index, uint32_t flags, X_INPUT_CAPABILITIES* out_caps);
  X_RESULT GetState(uint32_t user_index, X_INPUT_STATE* out_state);
  // mk9-lauta (2026-12-23): the next GetState is the first of a new frame of the game: the drivers take what their
  // devices did since the frame before then, in order (InputDriver::BeginFrame), and every GetState answers with it
  // until the next call. From the first call on; without one, each read takes what there is, as it always was.
  void NewFrame();
  // Fork addition (mk9-lauta): every real controller's state merged into one (no keyboard or mouse, no scripted
  // input), whichever player it is assigned to, for an overlay's navigation. The drivers answer only while the active
  // callback says yes. False: no controller connected. 'starts': how many of them hold START (issue #22).
  bool GetControllersState(X_INPUT_STATE* out_state, int* starts = nullptr);
  // mk9-lauta (2026-12-24, issue #22): the same with the keys the keyboard's players fight with (keybind_*, keybind2_*),
  // without those in 'skip': the ones the overlay takes by itself. False: no keyboard plays, or the window has no focus.
  // 'starts': how many players hold START on it, whatever 'skip' has.
  bool GetKeyboardState(const std::bitset<256>& skip, X_INPUT_STATE* out_state, int* starts = nullptr);
  X_RESULT SetState(uint32_t user_index, X_INPUT_VIBRATION* vibration);
  X_RESULT GetKeystroke(uint32_t user_index, uint32_t flags, X_INPUT_KEYSTROKE* out_keystroke);

 private:
  /// Re-enumerates every driver and notifies the assignment when the set
  /// changed.
  void RefreshDevices();
  InputDriver* DriverForDevice(DeviceId id);
  const DeviceInfo* DeviceInfoFor(DeviceId id) const;

  rex::ui::Window* window_ = nullptr;

  std::vector<std::unique_ptr<InputDriver>> drivers_;

  std::unique_ptr<DeviceAssignment> assignment_;
  ActiveDeviceTracker active_devices_;

  // Ordered by ordinal. Ordinals are never recycled, so unplugging pad one
  // does not renumber pad two.
  std::vector<DeviceInfo> devices_;
  std::vector<InputDriver*> device_owners_;

  // Fork addition: when the controllers were last enumerated, in steady_clock nanoseconds. RefreshDevices used
  // to be called on every GetState, SetState and GetCapabilities from the game (several per frame),
  // allocating memory and querying every driver each time. See RefreshDevices.
  std::atomic<int64_t> last_refresh_ns_{0};
  std::atomic<bool> new_frame_{false};  // (mk9-lauta) NewFrame
};

/// Create a default InputSystem with SDL + NOP drivers.
/// In tool mode, only the NOP driver is added.
std::unique_ptr<InputSystem> CreateDefaultInputSystem(bool tool_mode);

}  // namespace rex::input
