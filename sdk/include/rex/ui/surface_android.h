#pragma once
/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2021 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    mk9-lauta, 2026 - Android surface for the ReXGlue runtime (SDL's ANativeWindow)
 */

#include <rex/ui/surface.h>

struct ANativeWindow;

namespace rex {
namespace ui {

// The activity's window, as SDL hands it out (SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER). SDL owns the reference: the
// window stays valid while SDL's surface exists (it is recreated after the app comes back from the background).
class AndroidNativeWindowSurface final : public Surface {
 public:
  explicit AndroidNativeWindowSurface(ANativeWindow* window) : window_(window) {}
  TypeIndex GetType() const override { return kTypeIndex_AndroidNativeWindow; }
  ANativeWindow* window() const { return window_; }

 protected:
  bool GetSizeImpl(uint32_t& width_out, uint32_t& height_out) const override;

 private:
  ANativeWindow* window_;
};

}  // namespace ui
}  // namespace rex
