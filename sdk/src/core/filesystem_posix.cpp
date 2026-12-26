/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay & Rien Gupta, 2026 - Adapted for ReXGlue runtime (POSIX + macOS)
 */

#include <rex/platform.h>

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include <iostream>

#include <fcntl.h>
#include <sys/stat.h>
#include <algorithm>
#include <string>
#include <unordered_set>
#include <sys/types.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#if REX_PLATFORM_ANDROID
#include <SDL3/SDL_system.h>
#endif

#include <rex/assert.h>
#include <rex/filesystem.h>
#include <rex/logging.h>
#include <rex/platform/env.h>
#include <rex/string.h>

#include <dirent.h>
#include <ftw.h>
#include <libgen.h>
#include <pwd.h>

// macOS off_t is 64-bit with no *64 large-file variants; Linux keeps the
// explicit *64 forms for legacy 32-bit off_t distributions.
#if defined(__APPLE__) || defined(__SWITCH__)
using rex_off64_t = off_t;
#define rex_fseeko64 fseeko
#define rex_ftello64 ftello
#define rex_ftruncate64 ftruncate
#else
using rex_off64_t = off64_t;
#define rex_fseeko64 fseeko64
#define rex_ftello64 ftello64
#define rex_ftruncate64 ftruncate64
#endif

namespace rex {

std::string path_to_utf8(const std::filesystem::path& path) {
  return path.string();
}

std::u16string path_to_utf16(const std::filesystem::path& path) {
  return rex::string::to_utf16(path.string());
}

std::filesystem::path to_path(const std::string_view source) {
  return source;
}

std::filesystem::path to_path(const std::u16string_view source) {
  return rex::string::to_utf8(source);
}

namespace filesystem {

#if defined(__SWITCH__)
// libnx stores the arguments hbloader passes here. They are not declared in its
// headers, but they are libnx.a symbols. C linkage: the namespace does not matter.
extern "C" int __system_argc;
extern "C" char** __system_argv;
#endif

std::filesystem::path GetExecutablePath() {
#if defined(__APPLE__)
  // Darwin has no /proc; query the executable path via the dyld API. The first
  // call reports the required buffer size.
  uint32_t executable_path_size = 0;
  _NSGetExecutablePath(nullptr, &executable_path_size);
  if (!executable_path_size) {
    return {};
  }

  std::string executable_path(executable_path_size, '\0');
  if (_NSGetExecutablePath(executable_path.data(), &executable_path_size) != 0) {
    return {};
  }

  if (!executable_path.empty() && executable_path.back() == '\0') {
    executable_path.pop_back();
  }

  std::error_code ec;
  std::filesystem::path canonical_path = std::filesystem::weakly_canonical(executable_path, ec);
  return ec ? std::filesystem::path(executable_path) : canonical_path;
#elif defined(__SWITCH__)
  // Horizon has no /proc. The Linux branch would compile anyway and silently return
  // empty. hbloader passes the NRO path as argv[0], for example
  // sdmc:/switch/masseffect-nx/masseffect-nx.nro, and libnx stores it in __system_argv.
  //
  // It is returned without the "sdmc:". libstdc++ does not know newlib's devices:
  // to it, "sdmc:/switch/masseffect-nx" has no root, so it is relative, and
  // std::filesystem::absolute prepends the current directory. The result is
  // "sdmc:/switch/masseffect-nx/sdmc:/switch/masseffect-nx/game_root", stat fails with an error
  // other than "does not exist" and exists() throws filesystem_error. That is how
  // A first boot died, in Runtime::SetupVfs, with nothing in the log.
  // "/switch/..." does have a root, and newlib resolves it on the default device,
  // which is the SD. It is only stripped if that form can be queried.
  if (__system_argc > 0 && __system_argv && __system_argv[0] && __system_argv[0][0]) {
    std::string path = __system_argv[0];
    constexpr std::string_view kSdmc = "sdmc:/";
    if (std::string_view(path).starts_with(kSdmc)) {
      std::string rooted = path.substr(kSdmc.size() - 1);
      struct stat st;
      if (stat(rooted.c_str(), &st) == 0) {
        return std::filesystem::path(rooted);
      }
    }
    return std::filesystem::path(path);
  }
#if defined(REX_SWITCH_FALLBACK_EXE)
  // sa2-nx (2026-10-20, from banjo-nx): an emulator (Ryujinx) starts NROs without argv, so the app would not know its
  // folder (no toml, logs or game_root next to it). The app names its usual place on the SD (the root form, as above),
  // used when it is there. hbloader on a console always passes argv[0].
  {
    struct stat st;
    if (stat(REX_SWITCH_FALLBACK_EXE, &st) == 0) {
      return std::filesystem::path(REX_SWITCH_FALLBACK_EXE);
    }
  }
#endif
  return {};
#elif REX_PLATFORM_ANDROID
  // mk9-lauta (2026-12-15): Android's /proc/self/exe is the system's app_process, and the app's libraries sit in a
  // read-only folder. The app's own folder on the shared storage takes the executable folder's place (settings, logs,
  // caches, the game's data: Android/data/<package>/files, reachable over USB), with a "mk9" executable name in it.
  static const std::filesystem::path path = [] {
    const char* dir = SDL_GetAndroidExternalStoragePath();
    if (!dir || !*dir) {
      dir = SDL_GetAndroidInternalStoragePath();
    }
    return std::filesystem::path(dir && *dir ? dir : "/data/local/tmp") / "mk9";
  }();
  return path;
#else
  char buff[FILENAME_MAX] = "";
  readlink("/proc/self/exe", buff, FILENAME_MAX);
  std::string s(buff);
  return s;
#endif
}

std::filesystem::path GetExecutableFolder() {
  return GetExecutablePath().parent_path();
}

std::filesystem::path GetUserFolder() {
#if defined(__SWITCH__)
  // Horizon has no XDG_DATA_HOME, no HOME and no user database. The branch below
  // would end up in pw->pw_dir with pw NULL and kill the process at startup:
  // rex_app.cpp calls it to decide the data folder. On Switch the data goes next
  // to the NRO, as in the portable PC version.
  auto exe_dir = GetExecutableFolder();
  return exe_dir.empty() ? std::filesystem::path("/switch") : exe_dir;
#elif REX_PLATFORM_ANDROID
  // No HOME nor passwd entry worth using in an app process: the data goes next to the settings (GetExecutablePath).
  return GetExecutableFolder();
#else
  // get preferred data home
  if (auto xdg = rex::platform::env::get("XDG_DATA_HOME")) {
    return std::filesystem::path(*xdg);
  }

  // if XDG_DATA_HOME not set, fallback to HOME directory
  if (auto home = rex::platform::env::get("HOME")) {
    return std::filesystem::path(*home) / ".local" / "share";
  }

  // if HOME not set, fall back to passwd entry
  struct passwd pw1;
  struct passwd* pw;
  char buf[4096];  // could potentionally lower this
  getpwuid_r(getuid(), &pw1, buf, sizeof(buf), &pw);
  assert(&pw1 == pw);  // sanity check
  return std::filesystem::path(pw->pw_dir) / ".local" / "share";
#endif
}

FILE* OpenFile(const std::filesystem::path& path, const std::string_view mode) {
  return fopen(path.c_str(), std::string(mode).c_str());
}

bool Seek(FILE* file, int64_t offset, int origin) {
  return rex_fseeko64(file, rex_off64_t(offset), origin) == 0;
}

int64_t Tell(FILE* file) {
  return int64_t(rex_ftello64(file));
}

bool TruncateStdioFile(FILE* file, uint64_t length) {
  if (fflush(file)) {
    return false;
  }
  int64_t position = Tell(file);
  if (position < 0) {
    return false;
  }
  if (rex_ftruncate64(fileno(file), rex_off64_t(length))) {
    return false;
  }
  if (uint64_t(position) > length) {
    if (!Seek(file, 0, SEEK_END)) {
      return false;
    }
  }
  return true;
}

static int removeCallback(const char* fpath, const struct stat* sb, int typeflag,
                          struct FTW* ftwbuf) {
  int rv = remove(fpath);
  return rv;
}

static uint64_t convertUnixtimeToWinFiletime(time_t unixtime) {
  // Linux uses number of seconds since 1/1/1970, and Windows uses
  // number of nanoseconds since 1/1/1601
  // so we convert linux time to nanoseconds and then add the number of
  // nanoseconds from 1601 to 1970
  // see https://msdn.microsoft.com/en-us/library/ms724228
  uint64_t filetime = filetime = (unixtime * 10000000) + 116444736000000000;
  return filetime;
}

bool CreateEmptyFile(const std::filesystem::path& path) {
  int file = creat(path.c_str(), 0774);
  if (file >= 0) {
    close(file);
    return true;
  }
  return false;
}

class PosixFileHandle : public FileHandle {
 public:
  PosixFileHandle(std::filesystem::path path, int handle)
      : FileHandle(std::move(path)), handle_(handle) {}
  ~PosixFileHandle() override {
    close(handle_);
    handle_ = -1;
  }
  bool Read(size_t file_offset, void* buffer, size_t buffer_length,
            size_t* out_bytes_read) override {
    ssize_t out = pread(handle_, buffer, buffer_length, file_offset);
    if (out < 0) {
      *out_bytes_read = 0;
      return false;
    }
    *out_bytes_read = static_cast<size_t>(out);
    return true;
  }
  bool Write(size_t file_offset, const void* buffer, size_t buffer_length,
             size_t* out_bytes_written) override {
    ssize_t out = pwrite(handle_, buffer, buffer_length, file_offset);
    if (out < 0) {
      *out_bytes_written = 0;
      return false;
    }
    *out_bytes_written = static_cast<size_t>(out);
    return true;
  }
  bool SetLength(size_t length) override { return ftruncate(handle_, length) >= 0 ? true : false; }
  void Flush() override { fsync(handle_); }

 private:
  int handle_ = -1;
};

std::unique_ptr<FileHandle> FileHandle::OpenExisting(const std::filesystem::path& path,
                                                     uint32_t desired_access,
                                                     bool /*allow_share_delete*/) {
  // POSIX allows unlinking/replacing an open file, so there is no share-delete
  // analog to thread through here.
  // O_RDONLY/O_WRONLY/O_RDWR are an enumeration in the O_ACCMODE bits, not
  // independent flags. kGenericExecute grants neither right, matching
  // GENERIC_EXECUTE on the Windows path.
  constexpr uint32_t kReadRights =
      FileAccess::kGenericRead | FileAccess::kGenericAll | FileAccess::kFileReadData;
  constexpr uint32_t kWriteRights = FileAccess::kGenericWrite | FileAccess::kGenericAll |
                                    FileAccess::kFileWriteData | FileAccess::kFileAppendData;

  const bool want_read = (desired_access & kReadRights) != 0;
  const bool want_write = (desired_access & kWriteRights) != 0;

  int open_access = O_RDONLY;
  if (want_read && want_write) {
    open_access = O_RDWR;
  } else if (want_write) {
    open_access = O_WRONLY;
  }

  // No O_APPEND for kFileAppendData: writes go through pwrite with an explicit
  // offset, which O_APPEND would override.
  int handle = open(path.c_str(), open_access);
  if (handle == -1) {
    // TODO(benvanik): pick correct response.
    return nullptr;
  }
  return std::make_unique<PosixFileHandle>(path, handle);
}

bool GetInfo(const std::filesystem::path& path, FileInfo* out_info) {
  struct stat st;
  if (stat(path.c_str(), &st) == 0) {
    if (S_ISDIR(st.st_mode)) {
      out_info->type = FileInfo::Type::kDirectory;
      out_info->total_size = 0;
    } else {
      out_info->type = FileInfo::Type::kFile;
      out_info->total_size = st.st_size;
    }
    out_info->path = path.parent_path();
    out_info->name = path.filename();
    out_info->create_timestamp = convertUnixtimeToWinFiletime(st.st_ctime);
    out_info->access_timestamp = convertUnixtimeToWinFiletime(st.st_atime);
    out_info->write_timestamp = convertUnixtimeToWinFiletime(st.st_mtime);
    return true;
  }
  return false;
}

// mk9-lauta (2026-11-13): a folder's entries in NTFS's order (the names compared by their capitals, then byte by byte):
// what Windows lists on its usual file system, where readdir gives the file system's own order (ext4's, a hash). The
// game enumerates folders (its DLC packages, its saves): in the same order on Linux, its memory is the same as on
// Windows, which an online match between the two needs. On macOS too (APFS lists by a hash of the names).
inline bool NtfsOrder(const std::string& a, const std::string& b) {
  const size_t n = a.size() < b.size() ? a.size() : b.size();
  for (size_t i = 0; i < n; ++i) {
    unsigned char x = static_cast<unsigned char>(a[i]), y = static_cast<unsigned char>(b[i]);
    if (x >= 'a' && x <= 'z') x = static_cast<unsigned char>(x - 32);
    if (y >= 'a' && y <= 'z') y = static_cast<unsigned char>(y - 32);
    if (x != y) return x < y;
  }
  if (a.size() != b.size()) return a.size() < b.size();
  return a < b;  // names only case tells apart (Linux allows both): still one order
}

bool ReadFolder(const std::filesystem::path& path, std::vector<FolderName>* names) {
  names->clear();
  DIR* dir = opendir(path.c_str());
  if (!dir) {
    return false;
  }
#if REX_PLATFORM_ANDROID
  constexpr int kReadings = 6;
#else
  constexpr int kReadings = 1;
#endif
  std::unordered_set<std::string> known;
  for (int reading = 1; reading <= kReadings; ++reading) {
    const size_t before = names->size();
    while (auto* ent = readdir(dir)) {
      if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
        continue;
      }
      if (kReadings == 1 || known.emplace(ent->d_name).second) {
        names->push_back({ent->d_name, ent->d_type});
      }
    }
    if (reading > 1) {
      if (names->size() == before) {
        break;  // nothing new: that is all there is
      }
      REXLOG_WARN("[io] {}: a reading of the folder left out {} of its {} names", path.string(),
                  names->size() - before, names->size());
    }
    if (reading < kReadings) {
      rewinddir(dir);
    }
  }
  closedir(dir);
  return true;
}

std::vector<FileInfo> ListFiles(const std::filesystem::path& path) {
  std::vector<FileInfo> result;

  std::vector<FolderName> names;
  if (!ReadFolder(path, &names)) {
    return result;
  }

  for (const FolderName& entry : names) {
    FileInfo info;

    info.name = entry.name;
    struct stat st {};
    const bool stated = stat((path / info.name).c_str(), &st) == 0;
    info.create_timestamp = convertUnixtimeToWinFiletime(st.st_ctime);
    info.access_timestamp = convertUnixtimeToWinFiletime(st.st_atime);
    info.write_timestamp = convertUnixtimeToWinFiletime(st.st_mtime);
    info.path = path;
    // mk9-lauta (2026-11-13): a file system that does not say (DT_UNKNOWN), or a link to a folder (DT_LNK): stat says
    const bool directory = entry.type == DT_DIR || ((entry.type == DT_UNKNOWN || entry.type == DT_LNK) &&
                                                    stated && S_ISDIR(st.st_mode));
    if (directory) {
      info.type = FileInfo::Type::kDirectory;
      info.total_size = 0;
    } else {
      info.type = FileInfo::Type::kFile;
      info.total_size = st.st_size;
    }
    result.push_back(info);
  }
#if (defined(__linux__) || defined(__APPLE__)) && !defined(__SWITCH__)
  std::sort(result.begin(), result.end(),
            [](const FileInfo& a, const FileInfo& b) { return NtfsOrder(a.name.native(), b.name.native()); });
#endif
  return result;
}

}  // namespace filesystem
}  // namespace rex
