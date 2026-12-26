// mk9-lauta (2026-12-16): an Android phone's Vulkan driver (mk9_gpu_driver_android.h).

#include "mk9_gpu_driver_android.h"

#if defined(__ANDROID__)

#include <dlfcn.h>
#include <jni.h>
#include <sys/system_properties.h>
#include <unistd.h>

#include <atomic>
#include <cstdlib>

#include <SDL3/SDL_system.h>

#include <plume_render_interface.h>
#include <rex/cvar.h>
#include <rex/logging.h>

#if defined(MK9_ADRENOTOOLS)
#include <adrenotools/driver.h>
#endif

REXCVAR_DEFINE_STRING(mk9_gpu_driver, "auto", "MK9/Renderer",
                      "Android, an Adreno GPU's Vulkan driver: auto (mk9_graphics_config's: the system's, and Mesa's "
                      "Turnip, which the game brings, where that one fails), system or turnip (always)");

namespace mk9::gpu_driver {
namespace {

std::atomic<bool> g_turnip{false};
bool g_prefer_turnip = false;
int g_model = 0;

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

bool HasTurnip() {
#if defined(MK9_ADRENOTOOLS)
  static const bool has = [] {
    const std::string lib_dir = ActivityPath(true);
    return !lib_dir.empty() && access((lib_dir + "/libvulkan_freedreno.so").c_str(), R_OK) == 0;
  }();
  return has;
#else
  return false;
#endif
}

void Found(int model) { g_model = model; }

void Prefer(bool turnip) { g_prefer_turnip = turnip; }

bool TurnipFirst() {
  const std::string choice = REXCVAR_GET(mk9_gpu_driver);
  return MayUse(true) && (choice == "turnip" || g_prefer_turnip);
}

bool MayUse(bool turnip) { return !turnip || (IsAdreno() && HasTurnip() && REXCVAR_GET(mk9_gpu_driver) != "system"); }

bool LoadTurnip(std::string* why) {
#if defined(MK9_ADRENOTOOLS)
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
  // mk9-lauta (2026-12-25): another port of this renderer measured Turnip's hangs on an Adreno 6xx: 9 runs of 14 without
  // this, none of 6 with it (Mesa reads it as the driver starts; a player's own TU_DEBUG stays)
  setenv("TU_DEBUG", "push_consts_per_stage", 0);
  // mk9-lauta (2026-12-26): an Adreno 740 has a setting for the compressed images that all the drivers of a phone must
  // share (Mesa's freedreno_dev_info.h, enable_tp_ubwc_flag_hint). Samsung's and Xiaomi's systems have it on, the others
  // mostly off, which is Mesa's: there, whole frames came out black or in blocks in other ports of this renderer.
  if (g_model == 740) {
    for (const char* name : {"ro.build.version.oneui", "ro.mi.os.version.name", "ro.miui.ui.version.name"}) {
      char value[PROP_VALUE_MAX] = "";
      if (__system_property_get(name, value) <= 0) continue;
      setenv("FD_DEV_FEATURES", "enable_tp_ubwc_flag_hint=1", 0);
      REXLOG_INFO("[gpu] Turnip: the compressed images' hint on, as this phone's system has it ({} {})", name, value);
      break;
    }
  }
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

}  // namespace mk9::gpu_driver

#else

namespace mk9::gpu_driver {
bool IsAdreno() { return false; }
bool HasTurnip() { return false; }
void Found(int) {}
void Prefer(bool) {}
bool TurnipFirst() { return false; }
bool MayUse(bool turnip) { return !turnip; }
bool LoadTurnip(std::string* why) {
  *why = "Android only";
  return false;
}
void UnloadTurnip() {}
const char* Current() { return "system"; }
}  // namespace mk9::gpu_driver

#endif
