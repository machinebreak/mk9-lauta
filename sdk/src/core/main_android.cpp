/**
 * @file        rex/core/main_android.cpp
 * @brief       Android start-up for the ReXGlue runtime (rex/main_android.h)
 *
 * @copyright   mk9-lauta, 2026
 * @license     BSD 3-Clause License (as the SDK)
 */

#include <rex/main_android.h>

#if REX_PLATFORM_ANDROID

#include <android/api-level.h>
#include <android/log.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <thread>

#include <rex/filesystem.h>
#include <rex/memory/utils.h>
#include <rex/thread.h>

namespace rex {

int32_t GetAndroidApiLevel() {
  static const int32_t level = android_get_device_api_level();
  return level;
}

namespace {
std::atomic<bool> g_initialized{false};

// stdout and stderr go nowhere in an Android app. Libraries that print there (plume's Vulkan errors, SDL, early SDK
// messages) are sent to logcat instead, line by line, under the tag "mk9" (adb logcat -s mk9).
void RedirectStdioToLogcat() {
  static int pipe_fds[2] = {-1, -1};
  if (pipe(pipe_fds) != 0) {
    return;
  }
  setvbuf(stdout, nullptr, _IOLBF, 0);
  setvbuf(stderr, nullptr, _IONBF, 0);
  dup2(pipe_fds[1], STDOUT_FILENO);
  dup2(pipe_fds[1], STDERR_FILENO);
  std::thread([] {
    char buffer[1024];
    size_t used = 0;
    for (;;) {
      const ssize_t got = read(pipe_fds[0], buffer + used, sizeof(buffer) - 1 - used);
      if (got <= 0) {
        break;
      }
      used += size_t(got);
      size_t start = 0;
      for (size_t i = 0; i < used; ++i) {
        if (buffer[i] == '\n') {
          buffer[i] = 0;
          __android_log_write(ANDROID_LOG_INFO, "mk9", buffer + start);
          start = i + 1;
        }
      }
      if (start == 0 && used == sizeof(buffer) - 1) {
        buffer[used] = 0;  // a line longer than the buffer: out in pieces
        __android_log_write(ANDROID_LOG_INFO, "mk9", buffer);
        used = 0;
      } else if (start) {
        used -= start;
        memmove(buffer, buffer + start, used);
      }
    }
  }).detach();
}
}  // namespace

void InitializeAndroidApp() {
  if (g_initialized.exchange(true)) {
    return;
  }
  RedirectStdioToLogcat();
  // The memory system creates the guest's physical memory with ASharedMemory_create (API 26+), which this loads.
  memory::AndroidInitialize();
  thread::AndroidInitialize();
  filesystem::AndroidInitialize();
}

void ShutdownAndroidApp() {
  if (!g_initialized.exchange(false)) {
    return;
  }
  filesystem::AndroidShutdown();
  thread::AndroidShutdown();
  memory::AndroidShutdown();
}

}  // namespace rex

#endif  // REX_PLATFORM_ANDROID
