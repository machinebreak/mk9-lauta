// mk9-lauta (2026-12-16): an Android phone's Vulkan driver. The system's, or Mesa's Turnip (the APK carries it:
// app/android/prebuilt, tools/android/build_turnip.sh) on an Adreno 6xx/7xx whose own driver cannot draw this game, or
// has no 64-bit integers in shaders (the 6xx ones of 2019-2021: docs/android/gpus.md), loaded through
// libadrenotools (app/thirdparty/libadrenotools). mk9_gpu_driver chooses: "auto" (that), "system", "turnip" (an
// Adreno: Turnip from the start). A start with Turnip that twice did not reach 120 frames (a crash, a hang) makes the
// next ones keep to the system's driver.
#pragma once

#include <string>

namespace mk9::gpu_driver {

// Whether this phone's GPU is an Adreno (Qualcomm's kernel driver, KGSL, is there).
bool IsAdreno();

// Whether to try Turnip now: system_complete, the system's driver has all the renderer uses.
bool WantTurnip(bool system_complete);

// Makes plume's Vulkan interfaces load Turnip from now on (plume::SetVulkanGetInstanceProcAddr). False, and why, when
// it cannot (not an arm64 build, no Turnip in the APK, two failed starts with it, libadrenotools refused).
bool LoadTurnip(std::string* why);

// Back to the system's driver for the next interface (Turnip made no device the renderer can draw with).
void UnloadTurnip();

// The driver the renderer runs on: "turnip" or "system".
const char* Current();

// The start reached 120 frames (mk9_renderer_start.cpp FramesDone): a start with Turnip counts as good.
void FramesDone();

// The player chose the driver again (F2): Turnip gets its two tries back, even after two starts that did not get there.
void ResetFailedStarts();

}  // namespace mk9::gpu_driver
