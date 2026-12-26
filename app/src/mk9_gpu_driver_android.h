// mk9-lauta (2026-12-16): an Android phone's Vulkan driver. The system's, or Mesa's Turnip (the APK carries it:
// app/android/prebuilt, tools/android/build_turnip.sh) on an Adreno, loaded through libadrenotools
// (app/thirdparty/libadrenotools).
// (2026-12-25: the system's first on every Adreno. Turnip was first on those without 64-bit integers in shaders, the
// Adreno 740 among them; another port of this renderer runs at 60 frames per second there on the system's driver, and
// its Turnip made the 6xx hang. Now it is the second way of the start's guard, mk9_start_guard.h, for a phone whose own
// driver fails, and it can be asked for: mk9_gpu_driver = turnip, F2.)
#pragma once

#include <string>

namespace mk9::gpu_driver {

// Whether this phone's GPU is an Adreno (Qualcomm's kernel driver, KGSL, is there).
bool IsAdreno();

// Whether this build has Turnip and the APK brought it.
bool HasTurnip();

// Turnip or the system's driver for this start (mk9_start_guard.h), where mk9_gpu_driver leaves the choice.
void Prefer(bool turnip);
// mk9-lauta (2026-12-26): the phone's Adreno, 740 for example (0: another GPU), before any driver is loaded.
void Found(int model);

// Whether this start asks for Turnip; and whether a driver may be used at all, where the one asked for makes no device
// the renderer can draw with.
bool TurnipFirst();
bool MayUse(bool turnip);

// Makes plume's Vulkan interfaces load Turnip from now on (plume::SetVulkanGetInstanceProcAddr). False, and why, when
// it cannot (not an arm64 build, no Turnip in the APK, libadrenotools refused).
bool LoadTurnip(std::string* why);

// Back to the system's driver for the next interface (Turnip made no device the renderer can draw with).
void UnloadTurnip();

// The driver the renderer runs on: "turnip" or "system".
const char* Current();

}  // namespace mk9::gpu_driver
