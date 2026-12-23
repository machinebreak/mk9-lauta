// mk9-lauta (2026-12-16): an Android phone's Vulkan driver (mk9_gpu_driver_android.h).

#include "mk9_gpu_driver_android.h"

#if defined(__ANDROID__)

#include <dlfcn.h>
#include <jni.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>

#include <SDL3/SDL_system.h>

#include <plume_render_interface.h>
#include <rex/cvar.h>
#include <rex/logging.h>

#include "mk9_platform.h"

#if defined(MK9_ADRENOTOOLS)
#include <adrenotools/driver.h>
#endif

REXCVAR_DEFINE_STRING(mk9_gpu_driver, "auto", "MK9/Renderer",
                      "Android, an Adreno GPU's Vulkan driver: auto (the system's; Mesa's Turnip, which the game "
                      "brings, where the system's cannot draw this game), system, turnip (from the start)");

namespace mk9::gpu_driver {
namespace {

std::atomic<bool> g_turnip{false};
constexpr int kMaxFailedStarts = 2;

// The app's own folder for the crash guard: Android/data/<package>/files (mk9_platform ExeDir).
std::filesystem::path GuardFile() { return mk9::platform::ExeDir() / "turnip_start.txt"; }

int FailedStarts() {
  std::ifstream in(GuardFile());
  int n = 0;
  in >> n;
  return n;
}

void SetFailedStarts(int n) {
  std::ofstream out(GuardFile(), std::ios::trunc);
  out << n << "\n";
}

// A String getter of the activity's ApplicationInfo or Context (JNI): nativeLibraryDir, the code cache's path.
std::string ActivityPath(bool native_library_dir) {
  auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
  auto activity = env ? static_cast<jobject>(SDL_GetAndroidActivity()) : nullptr;
  if (!activity) return {};
  std::string out;
  jclass context = env->GetObjectClass(activity);
  if (native_library_dir) {
    jmethodID get_info = env->GetMethodID(context, "getApplicationInfo", "()Landroid/content/pm/ApplicationInfo;");
    jobject info = get_info ? env->CallObjectMethod(activity, get_info) : nullptr;
    if (info && !env->ExceptionCheck()) {
      jclass info_class = env->GetObjectClass(info);
      jfieldID field = env->GetFieldID(info_class, "nativeLibraryDir", "Ljava/lang/String;");
      auto dir = field ? static_cast<jstring>(env->GetObjectField(info, field)) : nullptr;
      if (dir) {
        const char* chars = env->GetStringUTFChars(dir, nullptr);
        if (chars) out = chars;
        env->ReleaseStringUTFChars(dir, chars);
        env->DeleteLocalRef(dir);
      }
      env->DeleteLocalRef(info_class);
    }
    if (info) env->DeleteLocalRef(info);
  } else {
    jmethodID get_dir = env->GetMethodID(context, "getCodeCacheDir", "()Ljava/io/File;");
    jobject file = get_dir ? env->CallObjectMethod(activity, get_dir) : nullptr;
    if (file && !env->ExceptionCheck()) {
      jclass file_class = env->GetObjectClass(file);
      jmethodID get_path = env->GetMethodID(file_class, "getAbsolutePath", "()Ljava/lang/String;");
      auto path = get_path ? static_cast<jstring>(env->CallObjectMethod(file, get_path)) : nullptr;
      if (path) {
        const char* chars = env->GetStringUTFChars(path, nullptr);
        if (chars) out = chars;
        env->ReleaseStringUTFChars(path, chars);
        env->DeleteLocalRef(path);
      }
      env->DeleteLocalRef(file_class);
    }
    if (file) env->DeleteLocalRef(file);
  }
  if (env->ExceptionCheck()) env->ExceptionClear();
  env->DeleteLocalRef(context);
  env->DeleteLocalRef(activity);
  return out;
}

}  // namespace

bool IsAdreno() { return access("/dev/kgsl-3d0", F_OK) == 0; }

bool WantTurnip(bool system_complete) {
  const std::string choice = REXCVAR_GET(mk9_gpu_driver);
  if (choice == "system" || !IsAdreno()) return false;
  return choice == "turnip" || !system_complete;
}

bool LoadTurnip(std::string* why) {
#if defined(MK9_ADRENOTOOLS)
  const int failed = FailedStarts();
  if (failed >= kMaxFailedStarts) {
    *why = "it did not reach the game's frames twice in a row before (" + GuardFile().string() +
           ": delete it to try again)";
    return false;
  }
  std::string lib_dir = ActivityPath(true);
  if (lib_dir.empty()) {
    *why = "no native library folder";
    return false;
  }
  if (lib_dir.back() != '/') lib_dir += '/';
  if (access((lib_dir + "libvulkan_freedreno.so").c_str(), R_OK) != 0) {
    *why = "no libvulkan_freedreno.so in " + lib_dir;
    return false;
  }
  std::string tmp_dir = ActivityPath(false);
  if (!tmp_dir.empty() && tmp_dir.back() != '/') tmp_dir += '/';
  dlerror();
  void* handle = adrenotools_open_libvulkan(RTLD_NOW, ADRENOTOOLS_DRIVER_CUSTOM, tmp_dir.empty() ? nullptr : tmp_dir.c_str(),
                                            lib_dir.c_str(), lib_dir.c_str(), "libvulkan_freedreno.so", nullptr,
                                            nullptr);
  if (!handle) {
    const char* error = dlerror();
    *why = std::string("libadrenotools could not open it") + (error ? std::string(": ") + error : std::string());
    return false;
  }
  void* get_instance_proc_addr = dlsym(handle, "vkGetInstanceProcAddr");
  if (!get_instance_proc_addr) {
    *why = "the driver has no vkGetInstanceProcAddr";
    return false;
  }
  // a start that crashes or hangs with it never reaches FramesDone: counted, and after two the system's driver again
  SetFailedStarts(failed + 1);
  plume::SetVulkanGetInstanceProcAddr(get_instance_proc_addr);
  g_turnip.store(true);
  REXLOG_INFO("[gpu] Mesa's Turnip loaded from {} (libadrenotools)", lib_dir);
  return true;
#else
  *why = "this build has no Turnip (arm64 only)";
  return false;
#endif
}

void UnloadTurnip() {
  plume::SetVulkanGetInstanceProcAddr(nullptr);
  g_turnip.store(false);
}

const char* Current() { return g_turnip.load() ? "turnip" : "system"; }

void ResetFailedStarts() {
  std::error_code ec;
  std::filesystem::remove(GuardFile(), ec);
}

void FramesDone() {
  if (g_turnip.load() && FailedStarts() != 0) {
    SetFailedStarts(0);
    REXLOG_INFO("[gpu] Turnip reached the game's frames: kept for the next starts");
  }
}

}  // namespace mk9::gpu_driver

#else

namespace mk9::gpu_driver {
bool IsAdreno() { return false; }
bool WantTurnip(bool) { return false; }
bool LoadTurnip(std::string* why) {
  *why = "Android only";
  return false;
}
void UnloadTurnip() {}
const char* Current() { return "system"; }
void FramesDone() {}
void ResetFailedStarts() {}
}  // namespace mk9::gpu_driver

#endif
