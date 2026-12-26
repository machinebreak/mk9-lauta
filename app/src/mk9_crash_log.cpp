// Fatal host exceptions/signals that the SDK does not report, logged with the module and offset so the crash can be
// symbolized afterwards. Windows: sa2-nx's vectored handler (app/src/sa2_crash_log.cpp there), and (mk9-nx online,
// 2026-11-09) a last-chance filter: an exception nothing else handled writes a minidump into logs (every thread's
// stack, ~1 MB: the players send it with their log; open it with the build's mk9.pdb). Linux: a signal handler.

#if defined(_WIN32)

#include <windows.h>

#include <dbghelp.h>

#include "mk9_crash_log.h"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <string>
#include <typeinfo>

#include <rex/logging.h>
#include <rex/logging/api.h>

namespace {

LONG CALLBACK LogFatalException(EXCEPTION_POINTERS* info) {
  const DWORD code = info->ExceptionRecord->ExceptionCode;
  switch (code) {
    case EXCEPTION_ILLEGAL_INSTRUCTION:
    case EXCEPTION_PRIV_INSTRUCTION:
    case EXCEPTION_INT_DIVIDE_BY_ZERO:
    case EXCEPTION_STACK_OVERFLOW:
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
    case STATUS_STACK_BUFFER_OVERRUN:
      break;
    default:
      return EXCEPTION_CONTINUE_SEARCH;
  }
  const auto pc = reinterpret_cast<uintptr_t>(info->ExceptionRecord->ExceptionAddress);
  HMODULE module = nullptr;
  char path[MAX_PATH] = "?";
  if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         reinterpret_cast<LPCSTR>(pc), &module) && module) {
    GetModuleFileNameA(module, path, MAX_PATH);
  }
  const char* name = std::strrchr(path, '\\');
  REXLOG_CRITICAL("[crash] host exception {:08X} at {:016X} ({}+0x{:X}) on thread {}", uint32_t(code), pc,
                  name ? name + 1 : path, pc - reinterpret_cast<uintptr_t>(module), GetCurrentThreadId());
  rex::FlushLogging();
  return EXCEPTION_CONTINUE_SEARCH;
}

// Installed before main, first in the chain; it only logs and never handles.
const PVOID g_handler = AddVectoredExceptionHandler(1, LogFatalException);

// logs\crash_<date>.dmp: every thread's stack (info: the exception's, or none for an abort or a terminate). False
// when it could not be written. narrow: its path in UTF-8.
bool WriteDump(EXCEPTION_POINTERS* info, char (&narrow)[MAX_PATH * 3], const wchar_t* prefix = L"crash") {
  wchar_t exe[MAX_PATH] = {};
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  if (wchar_t* slash = wcsrchr(exe, L'\\')) slash[1] = 0;
  SYSTEMTIME t;
  GetLocalTime(&t);
  wchar_t path[MAX_PATH] = {};
  swprintf_s(path, L"%slogs\\%s_%04u%02u%02u_%02u%02u%02u.dmp", exe, prefix, t.wYear, t.wMonth, t.wDay, t.wHour,
             t.wMinute, t.wSecond);
  bool written = false;
  if (HMODULE dbghelp = LoadLibraryW(L"dbghelp.dll")) {
    using Write = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);
    const auto write = reinterpret_cast<Write>(GetProcAddress(dbghelp, "MiniDumpWriteDump"));
    const HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (write && file != INVALID_HANDLE_VALUE) {
      MINIDUMP_EXCEPTION_INFORMATION exception{GetCurrentThreadId(), info, FALSE};
      written = write(GetCurrentProcess(), GetCurrentProcessId(), file,
                      MINIDUMP_TYPE(MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory |
                                    MiniDumpScanMemory),
                      info ? &exception : nullptr, nullptr, nullptr) != FALSE;
    }
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
  }
  narrow[0] = 0;
  WideCharToMultiByte(CP_UTF8, 0, path, -1, narrow, sizeof(narrow), nullptr, nullptr);
  return written;
}

// mk9-lauta (2026-12-11): the ends no exception handler sees. An uncaught C++ exception (std::terminate), abort(), a
// CRT function's invalid parameter and a pure virtual call end the process through __fastfail, which runs no handler:
// the game vanished with nothing in its log (a player's log that just stops). Each now writes what it was (the
// exception's text), a minidump with every thread's stack, and flushes the log first.
void FatalEnd(const char* what) {
  static volatile LONG once = 0;
  if (InterlockedExchange(&once, 1) != 0) return;
  char dump[MAX_PATH * 3];
  const bool written = WriteDump(nullptr, dump);
  REXLOG_CRITICAL("[crash] {} on thread {}; minidump {}", what, GetCurrentThreadId(), written ? dump : "not written");
  rex::FlushLogging();
}

void OnTerminate() {
  std::string what = "std::terminate";
  if (std::exception_ptr e = std::current_exception()) {
    try {
      std::rethrow_exception(e);
    } catch (const std::exception& ex) {
      what = std::string("an uncaught C++ exception (") + typeid(ex).name() + "): " + ex.what();
    } catch (...) {
      what = "an uncaught C++ exception of an unknown type";
    }
  }
  FatalEnd(what.c_str());
  std::abort();
}

void OnAbort(int) { FatalEnd("abort()"); }

void OnInvalidParameter(const wchar_t* expression, const wchar_t* function, const wchar_t* file, unsigned line,
                        uintptr_t) {
  char text[512];
  std::snprintf(text, sizeof(text), "a C runtime function's invalid parameter (%ls in %ls, %ls:%u)",
                expression ? expression : L"?", function ? function : L"?", file ? file : L"?", line);
  FatalEnd(text);
  std::abort();
}

void OnPureCall() {
  FatalEnd("a pure virtual function call");
  std::abort();
}

const bool g_fatal_ends = [] {
  std::set_terminate(OnTerminate);
  signal(SIGABRT, OnAbort);
  _set_invalid_parameter_handler(OnInvalidParameter);
  _set_purecall_handler(OnPureCall);
  return true;
}();

// mk9-lauta (2026-12-11): a C++ exception's type and text (MSVC's 0xE06D7363: [1] the object, [2] its ThrowInfo, [3]
// the image those RVAs count from): the first catchable type is the object's own; a std::exception among them gives
// what(). Into out ("" when it is not one, or cannot be read).
struct CxxTypeDescriptor {
  const void* vftable;
  void* spare;
  char name[1];
};
struct CxxCatchableType {
  unsigned properties;
  int type;
  int mdisp, pdisp, vdisp;
  int size;
  int copy;
};
struct CxxThrowInfo {
  unsigned attributes;
  int unwind;
  int forward_compat;
  int catchable_types;
};

void CxxExceptionText(const EXCEPTION_RECORD* r, char* out, size_t size) {
  out[0] = 0;
  if (r->ExceptionCode != 0xE06D7363 || r->NumberParameters < 4) return;
  __try {
    const uintptr_t object = r->ExceptionInformation[1];
    const auto* info = reinterpret_cast<const CxxThrowInfo*>(r->ExceptionInformation[2]);
    const uintptr_t image = r->ExceptionInformation[3];
    if (!object || !info || !image) return;
    const int* types = reinterpret_cast<const int*>(image + uint32_t(info->catchable_types));
    const int count = types[0];
    const char* own = "?";
    const char* what = nullptr;
    for (int i = 0; i < count && i < 16; ++i) {
      const auto* type = reinterpret_cast<const CxxCatchableType*>(image + uint32_t(types[1 + i]));
      const auto* descriptor = reinterpret_cast<const CxxTypeDescriptor*>(image + uint32_t(type->type));
      if (i == 0) own = descriptor->name;
      if (std::strcmp(descriptor->name, ".?AVexception@std@@") == 0) {
        what = reinterpret_cast<const std::exception*>(object + type->mdisp)->what();
      }
    }
    std::snprintf(out, size, "C++ exception %s%s%s", own, what ? ": " : "", what ? what : "");
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    std::snprintf(out, size, "C++ exception (unreadable)");
  }
}

// The last chance: an exception no vectored handler or __except took (the SDK's guest memory faults never get here).
// dbghelp is loaded only then, so a game that never crashes never loads it.
LONG WINAPI WriteMinidump(EXCEPTION_POINTERS* info) {
  static volatile LONG once = 0;
  if (InterlockedExchange(&once, 1) != 0) return EXCEPTION_CONTINUE_SEARCH;
  char narrow[MAX_PATH * 3] = {};
  const bool written = WriteDump(info, narrow);
  const auto pc = reinterpret_cast<uintptr_t>(info->ExceptionRecord->ExceptionAddress);
  HMODULE module = nullptr;
  GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCSTR>(pc), &module);
  char name[MAX_PATH] = "?";
  if (module) GetModuleFileNameA(module, name, MAX_PATH);
  const char* short_name = std::strrchr(name, '\\');
  char cxx[512];
  CxxExceptionText(info->ExceptionRecord, cxx, sizeof(cxx));
  REXLOG_CRITICAL("[crash] unhandled exception {:08X}{}{}{} at {:016X} ({}+0x{:X}) on thread {}; minidump {}",
                  uint32_t(info->ExceptionRecord->ExceptionCode), cxx[0] ? " (" : "", cxx, cxx[0] ? ")" : "", pc,
                  short_name ? short_name + 1 : name, module ? pc - reinterpret_cast<uintptr_t>(module) : pc,
                  GetCurrentThreadId(), written ? narrow : "not written");
  rex::FlushLogging();
  return EXCEPTION_CONTINUE_SEARCH;  // then Windows ends the process as before
}
const LPTOP_LEVEL_EXCEPTION_FILTER g_last_chance = SetUnhandledExceptionFilter(WriteMinidump);

// Tests only: MK9_TEST_CRASH=<seconds> crashes the game on purpose that long after start, on a thread of its own (the
// minidump and its log line can be checked).
// MK9_TEST_CRASH_KIND (2026-12-11): "throw" an uncaught C++ exception, "abort" abort(); else the fault.
DWORD WINAPI CrashLater(LPVOID seconds) {
  Sleep(DWORD(reinterpret_cast<uintptr_t>(seconds)) * 1000);
  char kind[16] = {};
  GetEnvironmentVariableA("MK9_TEST_CRASH_KIND", kind, sizeof(kind));
  if (std::strcmp(kind, "throw") == 0) throw std::runtime_error("MK9_TEST_CRASH_KIND=throw");
  if (std::strcmp(kind, "abort") == 0) std::abort();
  *static_cast<volatile int*>(nullptr) = 1;
  return 0;
}
const bool g_test_crash = [] {
  char value[16] = {};
  if (GetEnvironmentVariableA("MK9_TEST_CRASH", value, sizeof(value)) == 0) return false;
  const uintptr_t seconds = uintptr_t(std::strtoul(value, nullptr, 10));
  if (HANDLE thread = CreateThread(nullptr, 0, CrashLater, reinterpret_cast<LPVOID>(seconds), 0, nullptr)) {
    CloseHandle(thread);
  }
  return true;
}();

}  // namespace

namespace mk9::crash_log {

// mk9-lauta (2026-12-11): a hang's minidump (mk9_hang_watch.cpp): every thread's stack, the game going on.
bool WriteHangDump(std::string* path) {
  char narrow[MAX_PATH * 3];
  const bool written = WriteDump(nullptr, narrow, L"hang");
  if (path) *path = narrow;
  return written;
}

}  // namespace mk9::crash_log

#endif

// Linux: logs fatal host signals that the SDK does not report (illegal instruction from a __builtin_trap in the
// generated code, divide by zero, ...) with the executable offset, so the crash can be symbolized afterwards:
// llvm-symbolizer --obj=mk9 0x<offset> (or addr2line -e mk9 -f -C 0x<offset>). SIGSEGV/SIGBUS are left alone: the
// SDK handles those itself (guest memory, MMIO) and reports the unhandled ones. The Linux counterpart of sa2-nx's
// Windows vectored handler (app/src/sa2_crash_log.cpp there).

#if defined(__linux__) || defined(__APPLE__)

#include <dlfcn.h>
#include "mk9_backtrace.h"  // execinfo.h, or its Android stand-in
#include <fcntl.h>
#include <signal.h>
#if defined(__APPLE__)
#include <sys/ucontext.h>
#else
#include <ucontext.h>
#endif
#if defined(__ANDROID__)
#include <dirent.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#endif
#include <unistd.h>

#include <pthread.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <rex/exception_handler.h>
#include <rex/logging.h>

#if defined(__APPLE__)
// macOS has no gettid(): the thread's system-wide id, as the log shows Linux's
static int gettid() {
  uint64_t id = 0;
  pthread_threadid_np(nullptr, &id);
  return int(id);
}
#endif
#include <rex/logging/api.h>

#include "mk9_crash_log.h"
#include "mk9_platform.h"
#include "mk9_start_guard.h"
#include "renut_engine/gpu/guest/guarded_read.h"

namespace {

struct sigaction g_previous[32];

char g_logs[1024] = "";  // <the game's folder>/logs, ready before any fault (AfterRuntime)

// write() of a formatted line from a stack buffer (no allocation, no stdio stream).
void Line(int fd, const char* format, ...) {
  char text[512];
  va_list args;
  va_start(args, format);
  const int n = std::vsnprintf(text, sizeof(text), format, args);
  va_end(args);
  if (n > 0) {
    ssize_t ignored = write(fd, text, size_t(std::min(n, int(sizeof(text)) - 1)));
    (void)ignored;
  }
}

// mk9-lauta (2026-11-16): logs/crash_<date>.txt: what happened and where, then this thread's stack (module and offset
// of each frame, for llvm-symbolizer). path: where it went ("" when it could not be written: before AfterRuntime, a
// full disk).
void WriteReport(const char* what, uintptr_t pc, const char* name, uintptr_t offset, uintptr_t fault,
                 char (&path)[1200]) {
  path[0] = 0;
  if (!g_logs[0]) return;
  char thread[32] = "?";
  pthread_getname_np(pthread_self(), thread, sizeof(thread));
  const std::time_t now = std::time(nullptr);
  std::tm t{};
  localtime_r(&now, &t);
  std::snprintf(path, sizeof(path), "%s/crash_%04d%02d%02d_%02d%02d%02d.txt", g_logs, t.tm_year + 1900, t.tm_mon + 1,
                t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
  const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
  if (fd < 0) {
    path[0] = 0;
    return;
  }
  Line(fd, "mk9-lauta %s: %s at %016lx (%s+0x%lx), fault address %016lx, thread %d (%s)\n", MK9_LAUTA_VERSION, what,
       (unsigned long)pc, name, (unsigned long)offset, (unsigned long)fault, int(gettid()), thread);
  void* frames[64];
  const int count = backtrace(frames, 64);
  for (int i = 0; i < count; ++i) {
    Dl_info f{};
    if (dladdr(frames[i], &f) && f.dli_fname) {
      const char* module = std::strrchr(f.dli_fname, '/') ? std::strrchr(f.dli_fname, '/') + 1 : f.dli_fname;
      Line(fd, "#%02d %s+0x%lx %s\n", i, module, (unsigned long)(uintptr_t(frames[i]) - uintptr_t(f.dli_fbase)),
           f.dli_sname ? f.dli_sname : "");
    } else {
      Line(fd, "#%02d %p\n", i, frames[i]);
    }
  }
  close(fd);
}

void LogFatalSignal(int sig, siginfo_t* info, void* context) {
  mk9::start_guard::Crashed();  // mk9-lauta (2026-12-25)
  uintptr_t pc = 0;
#if defined(__APPLE__) && defined(__aarch64__)
  // macOS: the thread state behind uc_mcontext (a pointer there)
  pc = static_cast<uintptr_t>(static_cast<ucontext_t*>(context)->uc_mcontext->__ss.__pc);
#elif defined(__x86_64__)
  pc = static_cast<uintptr_t>(static_cast<ucontext_t*>(context)->uc_mcontext.gregs[REG_RIP]);
#elif defined(__aarch64__)
  pc = static_cast<uintptr_t>(static_cast<ucontext_t*>(context)->uc_mcontext.pc);
#endif
  Dl_info dl{};
  const char* name = "?";
  uintptr_t base = 0;
  if (dladdr(reinterpret_cast<void*>(pc), &dl) && dl.dli_fname) {
    name = std::strrchr(dl.dli_fname, '/') ? std::strrchr(dl.dli_fname, '/') + 1 : dl.dli_fname;
    base = reinterpret_cast<uintptr_t>(dl.dli_fbase);
  }
  // mk9-lauta (2026-11-16): the stack too (an abort's pc is in libc: who called abort is in the stack), as a fault's
  char path[1200];
  WriteReport(strsignal(sig), pc, name, pc - base, reinterpret_cast<uintptr_t>(info->si_addr), path);
  REXLOG_CRITICAL("[crash] host signal {} ({}) at {:016X} ({}+0x{:X}), fault address {:016X}, thread {}; stack in {}",
                  sig, strsignal(sig), pc, name, pc - base, reinterpret_cast<uintptr_t>(info->si_addr), gettid(),
                  path[0] ? path : "not written");
  rex::FlushLogging();
  // Hand over to whatever was installed before (or the default action: core dump / exit).
  sigaction(sig, &g_previous[sig], nullptr);
  raise(sig);
}

// mk9-lauta (2026-12-11): an uncaught C++ exception's text in the log before the abort (whose signal the handler above
// reports with the stack).
void OnTerminate() {
  if (std::exception_ptr e = std::current_exception()) {
    try {
      std::rethrow_exception(e);
    } catch (const std::exception& ex) {
      REXLOG_CRITICAL("[crash] an uncaught C++ exception: {}", ex.what());
    } catch (...) {
      REXLOG_CRITICAL("[crash] an uncaught C++ exception of an unknown type");
    }
  } else {
    REXLOG_CRITICAL("[crash] std::terminate");
  }
  rex::FlushLogging();
  std::abort();
}

bool Install() {
  std::set_terminate(OnTerminate);
  for (int sig : {SIGILL, SIGFPE, SIGTRAP, SIGABRT}) {
    struct sigaction sa {};
    sa.sa_sigaction = LogFatalSignal;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    sigaction(sig, &sa, &g_previous[sig]);
  }
  return true;
}

// Installed before main; it only logs, then re-raises with the previous action.
const bool g_installed = Install();

// mk9-lauta (2026-11-13): the last chance in the SDK's fault chain. On Linux the SDK's handler of SIGSEGV and SIGILL
// (rex::arch::ExceptionHandler, which takes them over from the handlers above when the runtime is set up) asks its
// handlers in turn and, when none takes the fault, returns to the instruction, which faults again: the game hangs at
// 100 % of a core with nothing in its log. Last in that chain, this one writes the fault and the thread's stack (module
// and offset of each frame) to logs/crash_<date>.txt (Windows' minidump's place) and the log, then gives the signal its
// default action, so the fault, met again at the return, ends the process. A guarded read's fault (renut's
// guarded_read.h) is left to its own handler, before this one in the chain.

bool LastChance(rex::arch::Exception* ex, void*) {
  using Code = rex::arch::Exception::Code;
  if (ex->code() != Code::kAccessViolation && ex->code() != Code::kIllegalInstruction) return false;
  if (renut::gpu::detail::t_guarded_read) return false;
  const int sig = ex->code() == Code::kAccessViolation ? SIGSEGV : SIGILL;
  static thread_local bool t_reporting = false;
  static std::atomic<int> state{0};  // 0: no fault yet, 1: a thread reports one, 2: reported
  if (t_reporting) {  // a fault while this thread reported one: the process ends at once
    signal(sig, SIG_DFL);
    return true;
  }
  t_reporting = true;
  mk9::start_guard::Crashed();  // mk9-lauta (2026-12-25)
  int none = 0;
  if (!state.compare_exchange_strong(none, 1)) {
    // another thread's fault is being reported: this one waits for it (2 s at most) before it ends the process
    for (int i = 0; i < 200 && state.load() == 1; ++i) {
      timespec pause{0, 10 * 1000 * 1000};
      nanosleep(&pause, nullptr);
    }
  } else {
    const uintptr_t pc = uintptr_t(ex->pc());
    Dl_info dl{};
    const char* name = "?";
    uintptr_t base = 0;
    if (dladdr(reinterpret_cast<void*>(pc), &dl) && dl.dli_fname) {
      name = std::strrchr(dl.dli_fname, '/') ? std::strrchr(dl.dli_fname, '/') + 1 : dl.dli_fname;
      base = reinterpret_cast<uintptr_t>(dl.dli_fbase);
    }
    char thread[32] = "?";
    pthread_getname_np(pthread_self(), thread, sizeof(thread));
    char path[1200];
    WriteReport(sig == SIGSEGV ? "access violation" : "illegal instruction", pc, name, pc - base,
                uintptr_t(ex->fault_address()), path);
    // the log last: a lock the fault left held stops it, not the report above
    REXLOG_CRITICAL("[crash] unhandled {} at {:016X} ({}+0x{:X}), fault address {:016X}, thread {} ({}); stack in {}",
                    sig == SIGSEGV ? "access violation" : "illegal instruction", pc, name, pc - base,
                    ex->fault_address(), gettid(), thread, path[0] ? path : "not written");
    rex::FlushLogging();
    state.store(2);
  }
  signal(sig, SIG_DFL);
  return true;  // the instruction runs again: its fault now ends the process (the default action, a core dump)
}

#if defined(__ANDROID__)
// mk9-lauta (2026-12-25): what every thread of a frozen game is doing (WriteHangDump). Each one is asked by a signal and
// notes its own stack following the frame pointers, which arm64 keeps in the system's libraries and the drivers too, with
// nothing but system calls: it may be holding any lock. What cannot be read ends the walk instead of faulting.
constexpr int kAsked = 32;

struct Asked {
  std::atomic<int> thread{0};  // the one asked; 0 once it has answered
  int count = 0;
  uintptr_t pc[kAsked];
};
Asked g_asked;

bool ReadFrame(uintptr_t at, uintptr_t (&frame)[2]) {
  iovec here{frame, sizeof(frame)}, there{reinterpret_cast<void*>(at), sizeof(frame)};
  return syscall(__NR_process_vm_readv, getpid(), &here, 1, &there, 1, 0) == ssize_t(sizeof(frame));
}

void Answer(int, siginfo_t*, void* context) {
  const int before = errno;
  if (g_asked.thread.load(std::memory_order_acquire) == gettid()) {
    const auto& machine = static_cast<ucontext_t*>(context)->uc_mcontext;
    // a return address may carry its signature in the bits no address uses (pointer authentication)
    constexpr uintptr_t kAddress = (uintptr_t(1) << 48) - 1;
#if defined(__aarch64__)
    const uintptr_t pc = machine.pc, link = machine.regs[30] & kAddress;
    uintptr_t fp = machine.regs[29];
#else
    const uintptr_t pc = uintptr_t(machine.gregs[REG_RIP]), link = 0;
    uintptr_t fp = uintptr_t(machine.gregs[REG_RBP]);
#endif
    int n = 0;
    g_asked.pc[n++] = pc;
    if (link) g_asked.pc[n++] = link;  // a system call's stub keeps no frame: its caller is only here
    for (uintptr_t frame[2]; n < kAsked && fp && !(fp & 7) && ReadFrame(fp, frame); fp = frame[0]) {
      const uintptr_t back = frame[1] & kAddress;
      if (!back) break;
      if (back != link || n > 2) g_asked.pc[n++] = back;
      if (frame[0] <= fp) break;
    }
    g_asked.count = n;
    g_asked.thread.store(0, std::memory_order_release);
  }
  errno = before;
}

// The first line of a file of /proc.
std::string ProcLine(const char* format, int thread) {
  char name[64], text[256];
  std::snprintf(name, sizeof(name), format, thread);
  const int fd = open(name, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return "?";
  const ssize_t n = read(fd, text, sizeof(text));
  close(fd);
  const std::string_view all(text, n > 0 ? size_t(n) : 0);
  return std::string(all.substr(0, all.find('\n')));
}

void WriteStacks(int fd) {
  const int signal_number = SIGRTMAX - 1;  // (the SDK's own start at SIGRTMIN)
  struct sigaction action {};
  action.sa_sigaction = Answer;
  action.sa_flags = SA_SIGINFO | SA_RESTART | SA_ONSTACK;
  sigemptyset(&action.sa_mask);
  if (sigaction(signal_number, &action, nullptr) != 0) return;
  std::vector<int> threads;
  if (DIR* folder = opendir("/proc/self/task")) {
    while (const dirent* entry = readdir(folder)) {
      if (const int thread = std::atoi(entry->d_name); thread > 0) threads.push_back(thread);
    }
    closedir(folder);
  }
  std::sort(threads.begin(), threads.end());
  for (const int thread : threads) {
    // its state is the letter after the name: R running, S waiting, D inside the kernel (a driver's call)
    const std::string stat = ProcLine("/proc/self/task/%d/stat", thread);
    const size_t after = stat.rfind(')');
    Line(fd, "\n%s, thread %d, %c\n", ProcLine("/proc/self/task/%d/comm", thread).c_str(), thread,
         after != std::string::npos && after + 2 < stat.size() ? stat[after + 2] : '?');
    if (thread == gettid()) {
      Line(fd, "(this one asks)\n");
      continue;
    }
    g_asked.count = 0;
    g_asked.thread.store(thread, std::memory_order_release);
    bool answered = syscall(__NR_tgkill, getpid(), thread, signal_number) == 0;
    for (int i = 0; answered && i < 200 && g_asked.thread.load(std::memory_order_acquire); ++i) {
      timespec pause{0, 500 * 1000};
      nanosleep(&pause, nullptr);
    }
    answered &= g_asked.thread.exchange(0) == 0;
    if (!answered) {
      Line(fd, "no answer; in the kernel at %s\n", ProcLine("/proc/self/task/%d/wchan", thread).c_str());
      continue;
    }
    for (int i = 0; i < g_asked.count; ++i) {
      Dl_info f{};
      const uintptr_t pc = g_asked.pc[i];
      if (dladdr(reinterpret_cast<void*>(pc), &f) && f.dli_fname) {
        const char* module = std::strrchr(f.dli_fname, '/') ? std::strrchr(f.dli_fname, '/') + 1 : f.dli_fname;
        Line(fd, "#%02d %s+0x%lx %s\n", i, module, (unsigned long)(pc - uintptr_t(f.dli_fbase)),
             f.dli_sname ? f.dli_sname : "");
      } else {
        Line(fd, "#%02d %016lx\n", i, (unsigned long)pc);
      }
    }
  }
}
#endif  // __ANDROID__

}  // namespace

namespace mk9::crash_log {

#if defined(__ANDROID__)
bool WriteHangDump(std::string* path) {
  static std::mutex mutex;
  std::lock_guard lock(mutex);
  static std::time_t last = 0;
  const std::time_t now = std::time(nullptr);
  if (last && now - last < 120) return false;
  last = now;
  std::tm t{};
  localtime_r(&now, &t);
  char name[64];
  std::snprintf(name, sizeof(name), "hang_%04d%02d%02d_%02d%02d%02d.txt", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday,
                t.tm_hour, t.tm_min, t.tm_sec);
  const std::string file = (mk9::platform::ExeDir() / "logs" / name).string();
  const int fd = open(file.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
  if (fd < 0) return false;
  Line(fd, "mk9-lauta %s android %d: no frame came; every thread, and what it was doing\n", MK9_LAUTA_VERSION,
       int(MK9_ANDROID_BUILD));
  WriteStacks(fd);
  close(fd);
  if (path) *path = file;
  return true;
}
#endif

void AfterRuntime() {
  static std::once_flag once;
  std::call_once(once, [] {
    void* warm[1];
    backtrace(warm, 1);  // libgcc's unwinder loaded now, not inside a fault
    std::snprintf(g_logs, sizeof(g_logs), "%s", (mk9::platform::ExeDir() / "logs").c_str());
    renut::gpu::detail::InstallGuardedReadHandler();
    rex::arch::ExceptionHandler::Install(&LastChance, nullptr);
  });
}

}  // namespace mk9::crash_log

#endif

#if !defined(__linux__) && !defined(__APPLE__)  // Windows (its handlers are in place before main), the Switch
#include "mk9_crash_log.h"
namespace mk9::crash_log {
void AfterRuntime() {}
}  // namespace mk9::crash_log
#endif

