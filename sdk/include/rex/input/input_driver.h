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

#include <bitset>
#include <cstddef>
#include <functional>
#include <vector>

#include <rex/input/device.h>
#include <rex/input/input.h>
#include <rex/kernel.h>
#include <rex/ui/window.h>

namespace rex::ui {
class Window;
}

namespace rex::input {

class InputSystem;

class InputDriver {
 public:
  virtual ~InputDriver() = default;

  virtual X_STATUS Setup() = 0;

  /// Devices this driver has open, in its own arrival order. InputSystem
  /// assigns the cross-driver ordinal, so leave DeviceInfo::ordinal at zero.
  virtual void EnumerateDevices(std::vector<DeviceInfo>& out) = 0;

  virtual X_RESULT GetDeviceState(DeviceId id, X_INPUT_STATE* out_state) = 0;
  // mk9-lauta (2026-12-23): a frame of the game starts (InputSystem::NewFrame): GetDeviceState answers the same until
  // the next one, with the device's changes since the frame before taken in order (change_queue.h). A driver that does
  // not keep them answers as the device is at each read.
  virtual void BeginFrame() {}
  // The device as it is now, whatever the frame has of it (an overlay's reads: they take nothing from the game's).
  virtual X_RESULT GetDeviceLiveState(DeviceId id, X_INPUT_STATE* out_state) { return GetDeviceState(id, out_state); }
  // mk9-lauta (2026-12-24, issue #22): the keyboard's players as one pad, through their keys as they are now, without
  // the keys in 'skip' (virtual-key codes); false: no keyboard plays (InputSystem::GetKeyboardState). 'starts': how many
  // of them hold START, 'skip' or not.
  virtual bool GetKeyboardState(const std::bitset<256>& skip, X_INPUT_STATE* out_state, int* starts) { return false; }
  virtual X_RESULT GetDeviceCapabilities(DeviceId id, uint32_t flags,
                                         X_INPUT_CAPABILITIES* out_caps) = 0;
  virtual X_RESULT SetDeviceVibration(DeviceId id, X_INPUT_VIBRATION* vibration) = 0;
  virtual X_RESULT GetDeviceKeystroke(DeviceId id, uint32_t flags,
                                      X_INPUT_KEYSTROKE* out_keystroke) = 0;

  virtual void OnWindowAvailable(rex::ui::Window* /*window*/) {}
  // sa2-nx: every device after the input system (re)assigned guest players (DeviceInfo::ordinal, 0 = player 1); a
  // driver with per-player settings picks them up here. Called with all drivers' devices.
  virtual void OnDevicesAssigned(const std::vector<DeviceInfo>& /*devices*/) {}

  void set_is_active_callback(std::function<bool()> is_active_callback) {
    is_active_callback_ = is_active_callback;
  }

 protected:
  explicit InputDriver(rex::ui::Window* window, size_t window_z_order)
      : window_(window), window_z_order_(window_z_order) {}

  rex::ui::Window* window() const { return window_; }
  size_t window_z_order() const { return window_z_order_; }

  bool is_active() const { return !is_active_callback_ || is_active_callback_(); }

 private:
  rex::ui::Window* window_;
  size_t window_z_order_;
  std::function<bool()> is_active_callback_ = nullptr;
};

}  // namespace rex::input
