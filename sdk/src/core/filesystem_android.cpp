/**
 * @file        rex/core/filesystem_android.cpp
 * @brief       Android's content:// files (the system file picker's) as plain file descriptors
 *
 * The player picks the disc image with Android's picker (Storage Access Framework), which hands out a content:// URI,
 * not a path. ContentResolver.openFileDescriptor turns it into a file descriptor the posix layer can read and map
 * like any file (MappedMemory::OpenForAndroidContentUri). The calls go through SDL's JNI environment and activity.
 *
 * @copyright   mk9-lauta, 2026
 * @license     BSD 3-Clause License (as the SDK)
 */

#include <rex/filesystem.h>

#if REX_PLATFORM_ANDROID

#include <jni.h>

#include <string>

#include <SDL3/SDL_system.h>

namespace rex::filesystem {

void AndroidInitialize() {}

void AndroidShutdown() {}

bool IsAndroidContentUri(const std::string_view source) {
  return source.substr(0, 10) == "content://";
}

int OpenAndroidContentFileDescriptor(const std::string_view uri, const char* mode) {
  auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
  auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
  if (!env || !activity) {
    return -1;
  }
  int fd = -1;
  // Every local reference is released here: this may run on a native thread that never returns to Java.
  jclass uri_class = env->FindClass("android/net/Uri");
  jclass activity_class = env->GetObjectClass(activity);
  jstring uri_string = env->NewStringUTF(std::string(uri).c_str());
  jstring mode_string = env->NewStringUTF(mode ? mode : "r");
  jobject uri_object = nullptr;
  jobject resolver = nullptr;
  jclass resolver_class = nullptr;
  jobject pfd = nullptr;
  jclass pfd_class = nullptr;
  if (uri_class && activity_class && uri_string && mode_string) {
    jmethodID parse =
        env->GetStaticMethodID(uri_class, "parse", "(Ljava/lang/String;)Landroid/net/Uri;");
    jmethodID get_resolver =
        env->GetMethodID(activity_class, "getContentResolver", "()Landroid/content/ContentResolver;");
    if (parse && get_resolver) {
      uri_object = env->CallStaticObjectMethod(uri_class, parse, uri_string);
      resolver = env->CallObjectMethod(activity, get_resolver);
    }
    if (!env->ExceptionCheck() && uri_object && resolver) {
      resolver_class = env->GetObjectClass(resolver);
      jmethodID open_fd = env->GetMethodID(
          resolver_class, "openFileDescriptor",
          "(Landroid/net/Uri;Ljava/lang/String;)Landroid/os/ParcelFileDescriptor;");
      if (open_fd) {
        pfd = env->CallObjectMethod(resolver, open_fd, uri_object, mode_string);
      }
    }
    if (!env->ExceptionCheck() && pfd) {
      pfd_class = env->GetObjectClass(pfd);
      // detachFd: the descriptor is ours to close; the ParcelFileDescriptor object no longer owns it.
      jmethodID detach = env->GetMethodID(pfd_class, "detachFd", "()I");
      if (detach) {
        fd = env->CallIntMethod(pfd, detach);
      }
    }
  }
  if (env->ExceptionCheck()) {
    // A missing permission, a file gone, a bad URI: the caller sees -1.
    env->ExceptionClear();
    fd = -1;
  }
  for (jobject ref : {static_cast<jobject>(pfd_class), pfd, static_cast<jobject>(resolver_class), resolver,
                      uri_object, static_cast<jobject>(mode_string), static_cast<jobject>(uri_string),
                      static_cast<jobject>(activity_class), static_cast<jobject>(uri_class), activity}) {
    if (ref) {
      env->DeleteLocalRef(ref);
    }
  }
  return fd;
}

}  // namespace rex::filesystem

#endif  // REX_PLATFORM_ANDROID
