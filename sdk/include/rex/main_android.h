/**
 * @file        rex/main_android.h
 * @brief       Android start-up for the ReXGlue runtime (what Xenia's main_android.h gave its posix layer)
 *
 * @copyright   mk9-lauta, 2026
 * @license     BSD 3-Clause License (as the SDK)
 */

#pragma once

#include <cstdint>

#include <rex/platform.h>

#if REX_PLATFORM_ANDROID

namespace rex {

/// The device's Android API level (android_get_device_api_level(), read once).
int32_t GetAndroidApiLevel();

/// Once, at the very start of the app (before the memory system): loads the platform functions the posix layer takes
/// from libandroid and libc (ASharedMemory_create, pthread_getname_np) and readies the content:// helpers. Called by
/// the SDL entry point (windowed_app_main_sdl.cpp) on Android.
void InitializeAndroidApp();
void ShutdownAndroidApp();

}  // namespace rex

#endif  // REX_PLATFORM_ANDROID
