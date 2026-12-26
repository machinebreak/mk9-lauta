// mk9-lauta (2026-11-13): mk9_platform.h on Windows and on Linux.

#include "mk9_platform.h"

#include <rex/filesystem.h>

#include <cstdlib>
#include <system_error>

#if defined(_WIN32)
#include <windows.h>
#include <shellapi.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <fstream>
#include <initializer_list>
#include <iterator>
#include <string_view>

extern char** environ;
#endif

#if defined(__APPLE__)
#include <crt_externs.h>
#include <mach-o/dyld.h>
#endif
#if defined(__ANDROID__)
#include <jni.h>

#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_system.h>
#include <SDL3/SDL_timer.h>

#include <rex/cvar.h>
#include <rex/logging.h>

#include <rex/string/utf8.h>
#endif

namespace mk9::platform {

#if defined(_WIN32)

std::filesystem::path ExePath() {
  wchar_t exe[MAX_PATH] = {};
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  return std::filesystem::path(exe);
}

std::FILE* OpenFile(const std::filesystem::path& path, const char* mode) {
  const std::wstring wide_mode(mode, mode + std::char_traits<char>::length(mode));
  return _wfopen(path.c_str(), wide_mode.c_str());
}

bool ReplaceFile(const std::filesystem::path& from, const std::filesystem::path& to) {
  return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

std::vector<std::string> OwnArguments() {
  std::vector<std::string> out;
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  for (int i = 1; argv && i < argc; ++i) {
    const std::wstring w = argv[i];
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
    out.push_back(std::move(s));
  }
  if (argv) LocalFree(argv);
  return out;
}

namespace {
std::wstring Wide(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
  std::wstring w(size_t(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
  return w;
}

// One argument as CommandLineToArgvW reads it back (quotes, and the backslashes before them).
std::wstring Quote(const std::wstring& arg) {
  if (!arg.empty() && arg.find_first_of(L" \t\"") == std::wstring::npos) return arg;
  std::wstring out = L"\"";
  size_t slashes = 0;
  for (wchar_t c : arg) {
    if (c == L'\\') {
      ++slashes;
      continue;
    }
    out.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
    slashes = 0;
    out += c;
  }
  out.append(slashes * 2, L'\\');
  return out + L"\"";
}
}  // namespace

bool StartDetached(const std::filesystem::path& exe, const std::vector<std::string>& args,
                   const std::filesystem::path& dir) {
  std::wstring line = Quote(exe.wstring());
  for (const std::string& a : args) line += L" " + Quote(Wide(a));
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) {
    return false;
  }
  AllowSetForegroundWindow(pi.dwProcessId);  // mk9-lauta (2026-11-23): the game started again may come to the front
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return true;
}

std::filesystem::path LaunchPath() { return ExePath(); }

#else  // Linux

#if defined(__ANDROID__)
// mk9-lauta (2026-12-15): Android's /proc/self/exe is the system's app_process. The app's folder stands in for the
// executable's (rex::filesystem::GetExecutablePath: Android/data/<package>/files/mk9), asked for when first needed:
// SDL's JNI is not ready yet while the library loads (no static evaluation as below).
std::filesystem::path ExePath() { return rex::filesystem::GetExecutablePath(); }
#elif defined(__APPLE__)
// macOS: dyld's path of the executable, resolved once (as Linux's, before the updater can rename it).
std::filesystem::path ExePath() {
  static const std::filesystem::path path = [] {
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buf(size, '\0');
    if (_NSGetExecutablePath(buf.data(), &size) != 0) return std::filesystem::path();
    std::error_code ec;
    std::filesystem::path p = std::filesystem::canonical(buf.c_str(), ec);
    return ec ? std::filesystem::path(buf.c_str()) : p;
  }();
  return path;
}
const bool kExePathRead = !ExePath().empty();
#else
// Read once (at the latest before main, below): /proc/self/exe follows the running file, which the updater renames to
// mk9.old before the game starts again; the new program would not be found by it then.
std::filesystem::path ExePath() {
  static const std::filesystem::path path = [] {
    std::error_code ec;
    std::filesystem::path p = std::filesystem::read_symlink("/proc/self/exe", ec);
    return ec ? std::filesystem::path() : p;
  }();
  return path;
}
const bool kExePathRead = !ExePath().empty();
#endif

std::FILE* OpenFile(const std::filesystem::path& path, const char* mode) { return std::fopen(path.c_str(), mode); }

bool ReplaceFile(const std::filesystem::path& from, const std::filesystem::path& to) {
  return std::rename(from.c_str(), to.c_str()) == 0;
}

#if defined(__ANDROID__)
// mk9-lauta (2026-12-15): Android starts the app's processes itself: a game's arguments come in the activity's intent
// (GameActivity.getArguments), and a start again goes through it (GameActivity.restartWith: RestartActivity ends this
// process and starts the game with the new ones). Java strings are UTF-16: the names may have any character.
namespace {

struct Jni {
  JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
  jobject activity = env ? static_cast<jobject>(SDL_GetAndroidActivity()) : nullptr;
  jclass type = activity ? env->GetObjectClass(activity) : nullptr;
  ~Jni() {
    if (type) env->DeleteLocalRef(type);
    if (activity) env->DeleteLocalRef(activity);
  }
  bool Failed() {
    if (!env->ExceptionCheck()) return false;
    env->ExceptionClear();
    return true;
  }
};

}  // namespace

std::vector<char> PackagedFile(const char* name) {
  size_t size = 0;
  void* data = SDL_LoadFile(name, &size);  // a name with no folder: the APK's assets
  if (!data) return {};
  const char* bytes = static_cast<const char*>(data);
  std::vector<char> out(bytes, bytes + size);
  SDL_free(data);
  return out;
}

std::vector<std::string> OwnArguments() {
  std::vector<std::string> out;
  Jni jni;
  if (!jni.type) return out;
  jmethodID get = jni.env->GetMethodID(jni.type, "getArguments", "()[Ljava/lang/String;");
  auto args = get ? static_cast<jobjectArray>(jni.env->CallObjectMethod(jni.activity, get)) : nullptr;
  if (jni.Failed() || !args) return out;
  const jsize n = jni.env->GetArrayLength(args);
  for (jsize i = 0; i < n; ++i) {
    auto s = static_cast<jstring>(jni.env->GetObjectArrayElement(args, i));
    if (!s) continue;
    const jchar* chars = jni.env->GetStringChars(s, nullptr);
    if (chars) {
      out.push_back(rex::string::to_utf8(
          std::u16string_view(reinterpret_cast<const char16_t*>(chars), size_t(jni.env->GetStringLength(s)))));
      jni.env->ReleaseStringChars(s, chars);
      // (asked for once: the game started again from its own menus keeps what the player has changed since)
      if (out.back().rfind("--mk9_reset_graphics", 0) == 0) out.pop_back();
    }
    jni.env->DeleteLocalRef(s);
  }
  jni.env->DeleteLocalRef(args);
  return out;
}

namespace {
// GameActivity's method 'name' with these texts (four at most).
bool CallActivity(const char* name, std::initializer_list<std::string_view> texts = {}) {
  Jni jni;
  if (!jni.type || texts.size() > 4) return false;
  std::string signature = "(";
  for (size_t i = 0; i < texts.size(); ++i) signature += "Ljava/lang/String;";
  jmethodID method = jni.env->GetMethodID(jni.type, name, (signature + ")Z").c_str());
  if (jni.Failed() || !method) return false;
  jvalue args[4] = {};
  size_t n = 0;
  for (const std::string_view text : texts) {
    const std::u16string w = rex::string::to_utf16(text);
    args[n++].l = jni.env->NewString(reinterpret_cast<const jchar*>(w.data()), jsize(w.size()));
  }
  const bool ok = jni.env->CallBooleanMethodA(jni.activity, method, args) && !jni.Failed();
  for (size_t i = 0; i < n; ++i) {
    if (args[i].l) jni.env->DeleteLocalRef(args[i].l);
  }
  return ok;
}
}  // namespace

bool InstallPackage(const std::filesystem::path& apk) { return CallActivity("installUpdate", {apk.string()}); }

bool ShareLogs() { return CallActivity("shareLogs"); }

namespace {
// GameActivity's method 'name' that takes nothing and gives a string.
std::string ActivityText(const char* name) {
  Jni jni;
  if (!jni.type) return {};
  jmethodID method = jni.env->GetMethodID(jni.type, name, "()Ljava/lang/String;");
  if (jni.Failed() || !method) return {};
  auto text = static_cast<jstring>(jni.env->CallObjectMethod(jni.activity, method));
  if (jni.Failed() || !text) return {};
  std::string out;
  if (const char* chars = jni.env->GetStringUTFChars(text, nullptr)) {
    out = chars;
    jni.env->ReleaseStringUTFChars(text, chars);
  }
  jni.env->DeleteLocalRef(text);
  return out;
}
}  // namespace

std::string ThermalState() { return ActivityText("thermalState"); }

std::string NetworkType() { return ActivityText("networkType"); }

std::string LastExits() { return ActivityText("lastExits"); }

std::string LastExitKind() { return ActivityText("lastExitKind"); }

std::string PickedBefore() { return ActivityText("pickedBefore"); }

bool OpenUrl(const std::string& url) { return CallActivity("openUrl", {url}); }

bool KeepRunning(const std::string& channel, const std::string& title, const std::string& text, int minutes) {
  return CallActivity("keepRunning", {channel, title, text, std::to_string(minutes)});
}

bool StopRunning() { return CallActivity("stopRunning"); }

bool Notify(const std::string& channel, const std::string& title, const std::string& text) {
  return CallActivity("tell", {channel, title, text});
}

bool AskToNotify() { return CallActivity("askToNotify"); }

bool RestartWaits() { return CallActivity("restartWaits"); }

const std::vector<ScreenRect>& Cutouts() {
  static std::vector<ScreenRect> cutouts;
  static uint64_t next = 0;
  const uint64_t now = SDL_GetTicks();
  if (now < next) return cutouts;
  next = now + 1000;
  Jni jni;
  if (!jni.type) return cutouts;
  jmethodID method = jni.env->GetMethodID(jni.type, "cutouts", "()[I");
  auto array = method ? static_cast<jintArray>(jni.env->CallObjectMethod(jni.activity, method)) : nullptr;
  if (jni.Failed() || !array) return cutouts;
  std::vector<jint> v(size_t(jni.env->GetArrayLength(array)));
  jni.env->GetIntArrayRegion(array, 0, jsize(v.size()), v.data());
  jni.env->DeleteLocalRef(array);
  std::vector<ScreenRect> read;
  for (size_t i = 0; i + 3 < v.size(); i += 4) read.push_back({v[i], v[i + 1], v[i + 2], v[i + 3]});
  if (read != cutouts) {
    cutouts = std::move(read);
    for (const ScreenRect& r : cutouts) {
      REXLOG_INFO("[platform] the camera takes {},{} to {},{} of the screen", r.left, r.top, r.right, r.bottom);
    }
  }
  return cutouts;
}

void PictureShown(bool shown) {
  static std::atomic<bool> is{false};
  if (is.exchange(shown) != shown) CallActivity(shown ? "pictureShown" : "pictureGone");
}

bool HasKeyboard() {
  static bool has = false;
  static uint64_t next = 0;
  if (const uint64_t now = SDL_GetTicks(); now >= next) {
    next = now + 1000;
    has = CallActivity("hasKeyboard") && rex::cvar::GetFlagByName("mk9_test_no_controllers") != "true";
  }
  return has;
}

namespace {
// GameActivity's restartWith or startAgain: the game's process ends and another one starts with these arguments.
bool Restart(const char* method, const std::vector<std::string>& args) {
  Jni jni;
  if (!jni.type) return false;
  jmethodID restart = jni.env->GetMethodID(jni.type, method, "([Ljava/lang/String;)Z");
  jclass string_type = jni.env->FindClass("java/lang/String");
  if (jni.Failed() || !restart || !string_type) return false;
  jobjectArray array = jni.env->NewObjectArray(jsize(args.size()), string_type, nullptr);
  for (size_t i = 0; array && i < args.size(); ++i) {
    const std::u16string text = rex::string::to_utf16(args[i]);
    jstring s = jni.env->NewString(reinterpret_cast<const jchar*>(text.data()), jsize(text.size()));
    jni.env->SetObjectArrayElement(array, jsize(i), s);
    if (s) jni.env->DeleteLocalRef(s);
  }
  const bool ok = array && jni.env->CallBooleanMethod(jni.activity, restart, array) && !jni.Failed();
  if (array) jni.env->DeleteLocalRef(array);
  jni.env->DeleteLocalRef(string_type);
  return ok;
}
}  // namespace

bool StartDetached(const std::filesystem::path&, const std::vector<std::string>& args, const std::filesystem::path&) {
  return Restart("restartWith", args);
}

bool StartAgain(const std::vector<std::string>& args) { return Restart("startAgain", args); }
#else
#if defined(__APPLE__)
std::vector<std::string> OwnArguments() {
  // macOS: no /proc; dyld keeps the process's argv
  std::vector<std::string> out;
  const int argc = *_NSGetArgc();
  char** argv = *_NSGetArgv();
  for (int i = 1; i < argc; ++i) out.emplace_back(argv[i]);
  return out;
}
#else
std::vector<std::string> OwnArguments() {
  // /proc/self/cmdline: the arguments as the process got them, each ended by a NUL
  std::ifstream in("/proc/self/cmdline", std::ios::binary);
  const std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  std::vector<std::string> out;
  size_t start = 0;
  bool first = true;
  while (start < all.size()) {
    size_t end = all.find('\0', start);
    if (end == std::string::npos) end = all.size();
    if (!first) out.push_back(all.substr(start, end - start));
    first = false;
    start = end + 1;
  }
  return out;
}
#endif

namespace {
// A pipe whose two ends close when a new program starts. Not every macOS the game runs on has pipe2: there the flag is
// set right after.
bool MakeClosingPipe(int (&ends)[2]) {
#if defined(__APPLE__)
  if (pipe(ends) != 0) return false;
  for (const int end : ends) fcntl(end, F_SETFD, FD_CLOEXEC);
  return true;
#else
  return pipe2(ends, O_CLOEXEC) == 0;
#endif
}
}  // namespace

bool StartDetached(const std::filesystem::path& exe, const std::vector<std::string>& args,
                   const std::filesystem::path& dir) {
  // everything the child needs, made before fork (after it, only async-signal-safe calls)
  std::vector<std::string> owned;
  owned.push_back(exe.string());
  owned.insert(owned.end(), args.begin(), args.end());
  std::vector<char*> argv;
  for (std::string& a : owned) argv.push_back(a.data());
  argv.push_back(nullptr);
  const std::string where = dir.string();
  // a pipe that closes when the new program starts (O_CLOEXEC): EOF says it started, an errno says it did not
  int report[2];
  if (!MakeClosingPipe(report)) return false;
  const long max_fd = sysconf(_SC_OPEN_MAX) > 0 ? sysconf(_SC_OPEN_MAX) : 1024;
  // a grandchild: the child forks it and exits at once, so the new game is nobody's to wait for (init adopts it)
  // and it keeps running when this one ends
  const pid_t child = fork();
  if (child < 0) {
    close(report[0]);
    close(report[1]);
    return false;
  }
  if (child == 0) {
    close(report[0]);
    setsid();
    const pid_t grandchild = fork();
    if (grandchild != 0) _exit(grandchild < 0 ? 1 : 0);
    int error = 0;
    if (!where.empty() && chdir(where.c_str()) != 0) {
      error = errno;
    } else {
      // none of this game's descriptors (its sockets above all: a UDP port kept would stay taken) go to the new
      // one: every one from 3 on closes when it starts
      for (long fd = 3; fd < max_fd; ++fd) {
        if (fd != report[1]) fcntl(int(fd), F_SETFD, FD_CLOEXEC);
      }
      signal(SIGPIPE, SIG_DFL);
      execve(argv[0], argv.data(), environ);
      error = errno;
    }
    (void)!write(report[1], &error, sizeof(error));
    _exit(127);
  }
  close(report[1]);
  int status = 0;
  waitpid(child, &status, 0);
  int error = 0;
  ssize_t n;
  do {
    n = read(report[0], &error, sizeof(error));
  } while (n < 0 && errno == EINTR);
  close(report[0]);
  return WIFEXITED(status) && WEXITSTATUS(status) == 0 && n == 0;
}
#endif

std::filesystem::path LaunchPath() {
  // an AppImage runs from a mount that goes away with it: a new game must start from the AppImage's own file
  if (const char* appimage = std::getenv("APPIMAGE"); appimage && *appimage) return appimage;
  return ExePath();
}

#endif

std::filesystem::path ExeDir() { return ExePath().parent_path(); }

namespace {
std::string g_portable_note;
}

std::filesystem::path EnvPath(const char* name) {
#if defined(_WIN32)
  const std::wstring wide(name, name + std::char_traits<char>::length(name));
  const DWORD size = GetEnvironmentVariableW(wide.c_str(), nullptr, 0);
  if (size <= 1) return {};
  std::wstring value(size, L'\0');
  value.resize(GetEnvironmentVariableW(wide.c_str(), value.data(), size));
  return std::filesystem::path(value);
#else
  const char* value = std::getenv(name);
  return value ? std::filesystem::path(value) : std::filesystem::path();
#endif
}

bool ByLauncher() {
  static const bool by_launcher = EnvPath("RECOMPLAUNCHER") == std::filesystem::path("1");
  return by_launcher;
}

void ApplyPortable(std::filesystem::path& user_data_root, std::filesystem::path& cache_root, bool cache_given) {
  std::error_code ec;
  const std::filesystem::path dir = ExeDir();
  const bool marked = std::filesystem::is_regular_file(dir / "portable.txt", ec);
  std::filesystem::path given = EnvPath("RECOMPLAUNCHER_DATA");
  if (given.empty() && std::filesystem::is_directory(dir / "recompdata" / "user_data", ec)) given = dir / "recompdata";
  if (!marked && given.empty()) return;
  const std::filesystem::path portable = (given.empty() ? dir : given) / "user_data";
  // the progress so far: the usual folder's, or the portable mode's when a launcher took that one over
  const std::filesystem::path usual =
      !given.empty() && marked && std::filesystem::is_directory(dir / "user_data", ec) ? dir / "user_data" : user_data_root;
  const bool first = !std::filesystem::exists(portable, ec);
  std::filesystem::create_directories(portable, ec);
  size_t copied = 0;
  if (first && !usual.empty() && std::filesystem::is_directory(usual, ec)) {
    // the progress so far goes along (a copy: the usual folder stays as it was); the cache is made again
    for (const auto& entry : std::filesystem::directory_iterator(usual, ec)) {
      if (entry.path().filename() == "cache") continue;
      std::error_code each;
      std::filesystem::copy(entry.path(), portable / entry.path().filename(),
                            std::filesystem::copy_options::recursive | std::filesystem::copy_options::skip_existing,
                            each);
      if (!each) ++copied;
    }
  }
  user_data_root = portable;
  if (!cache_given) cache_root = given.empty() ? portable / "cache" : given / "cache";  // (it backs up no cache there)
  const std::u8string where = portable.u8string();
  std::string made;
  if (first) {
    made = copied ? " (made now, " + std::to_string(copied) + " item(s) copied from the usual folder)" : " (made now)";
  }
  g_portable_note = std::string(given.empty() ? "portable mode (portable.txt)" : "RecompLauncher's folder") +
                    ": the player's data in " +
                    std::string(reinterpret_cast<const char*>(where.data()), where.size()) + made;
}

const std::string& PortableNote() { return g_portable_note; }

}  // namespace mk9::platform
