// MK9 online: who writes a guest page (write_trace.h).

#include "online/write_trace.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_set>

#include <fmt/format.h>
#include <rex/logging.h>

#include "online/host_stack.h"

namespace mk9::write_trace {
namespace {

std::mutex g_mutex;
uint8_t* g_base = nullptr;
std::vector<uint32_t> g_pages;
std::vector<uint8_t> g_watched;    // by page: 1 = watched
std::vector<uint8_t> g_disarmed;   // by page: 1 = made writable by a fault, until Rearm
std::unordered_set<uint64_t> g_seen;  // (page, writer) pairs logged
void* g_handler = nullptr;
std::atomic<int> g_logged{0};

#if defined(_WIN32)
LONG CALLBACK OnFault(EXCEPTION_POINTERS* info) {
  const EXCEPTION_RECORD* rec = info->ExceptionRecord;
  if (rec->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || rec->NumberParameters < 2 || rec->ExceptionInformation[0] != 1)
    return EXCEPTION_CONTINUE_SEARCH;  // only writes
  const uint8_t* address = reinterpret_cast<const uint8_t*>(rec->ExceptionInformation[1]);
  if (!g_base || address < g_base || address >= g_base + 0x100000000ull) return EXCEPTION_CONTINUE_SEARCH;
  const uint32_t page = uint32_t((address - g_base) >> 12);
  if (page >= g_watched.size() || !g_watched[page]) return EXCEPTION_CONTINUE_SEARCH;
  std::lock_guard lock(g_mutex);
  DWORD old = 0;
  VirtualProtect(g_base + (uint64_t(page) << 12), 4096, PAGE_READWRITE, &old);
  g_disarmed[page] = 1;
  // the writer: the faulting instruction and the stack above it
  uint64_t stack[16];
  const int depth = host_stack::Capture(stack, 16, 0);
  static const auto* module = reinterpret_cast<const uint8_t*>(GetModuleHandleW(nullptr));
  const uint64_t pc = uint64_t(reinterpret_cast<const uint8_t*>(rec->ExceptionAddress) - module);
  if (g_seen.size() < 4096 && g_seen.insert((uint64_t(page) << 32) ^ pc).second && g_logged.fetch_add(1) < 400) {
    std::string text;
    char buf[24];
    for (int i = 0; i < depth; ++i) {
      std::snprintf(buf, sizeof(buf), " %llx", static_cast<unsigned long long>(stack[i]));
      text += buf;
    }
    REXLOG_WARN("[write_trace] page {:08X} written by host thread {} at {:x}; stack{}", page << 12,
                GetCurrentThreadId(), pc, text);
  }
  return EXCEPTION_CONTINUE_EXECUTION;
}
#endif

// WatchRange's state: the guest range, the host pages that hold it (both views), and per thread the page a write is
// single-stepped over and the guest word it wrote in the range (0: none).
uint32_t g_range_lo = 0, g_range_hi = 0;
uint8_t* g_range_base = nullptr;
uintptr_t g_range_pages[4] = {};
int g_range_page_count = 0;
std::atomic<int> g_range_logged{0};
std::atomic<int> g_range_writes{0};
thread_local uintptr_t t_reprotect = 0;
thread_local uint32_t t_hit = 0;
thread_local uint64_t t_pc = 0;
thread_local std::string t_stack;

#if defined(_WIN32)
LONG CALLBACK OnRangeFault(EXCEPTION_POINTERS* info) {
  const EXCEPTION_RECORD* rec = info->ExceptionRecord;
  if (rec->ExceptionCode == EXCEPTION_SINGLE_STEP && t_reprotect) {
    DWORD old = 0;
    VirtualProtect(reinterpret_cast<void*>(t_reprotect), 4096, PAGE_READONLY, &old);
    t_reprotect = 0;
    if (t_hit) {
      uint32_t word;
      std::memcpy(&word, g_range_base + t_hit, 4);
      word = _byteswap_ulong(word);
      // the first writes (to see the watch works) and any that leaves something else than 0 or 1 (the index's values)
      const int n = g_range_writes.fetch_add(1);
      if ((n < 6 || word > 1 || (n + 1) % 3000 == 0) && g_range_logged.fetch_add(1) < 400) {
        REXLOG_WARN("[write_watch] {:08X} now {:08X} (write {}), by host thread {} at {:x}; stack{}", t_hit, word,
                    n + 1, GetCurrentThreadId(), t_pc, t_stack);
      }
      t_hit = 0;
    }
    info->ContextRecord->EFlags &= ~0x100u;
    return EXCEPTION_CONTINUE_EXECUTION;
  }
  if (rec->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || rec->NumberParameters < 2 || rec->ExceptionInformation[0] != 1)
    return EXCEPTION_CONTINUE_SEARCH;
  const uintptr_t address = uintptr_t(rec->ExceptionInformation[1]);
  const uintptr_t page = address & ~uintptr_t(4095);
  bool ours = false;
  for (int i = 0; i < g_range_page_count; ++i) ours |= g_range_pages[i] == page;
  if (!ours) return EXCEPTION_CONTINUE_SEARCH;
  uint32_t guest = uint32_t(address - uintptr_t(g_range_base));
  if (guest >= 0x90000000u && guest < 0xA0000000u) guest -= 0x10000000u;  // the 4 KB view of the same XEX memory
  if (guest + 4 > g_range_lo && guest < g_range_hi) {
    // the writer, kept until the write is done (the single step's trap tells what it left)
    t_hit = guest & ~3u;
    uint64_t stack[20];
    const int depth = host_stack::Capture(stack, 20, 0);
    static const auto* module = reinterpret_cast<const uint8_t*>(GetModuleHandleW(nullptr));
    t_pc = uint64_t(reinterpret_cast<const uint8_t*>(rec->ExceptionAddress) - module);
    t_stack.clear();
    char buf[24];
    for (int i = 0; i < depth; ++i) {
      std::snprintf(buf, sizeof(buf), " %llx", static_cast<unsigned long long>(stack[i]));
      t_stack += buf;
    }
  }
  DWORD old = 0;
  VirtualProtect(reinterpret_cast<void*>(page), 4096, PAGE_READWRITE, &old);
  t_reprotect = page;
  info->ContextRecord->EFlags |= 0x100u;  // back to read-only after this one instruction
  return EXCEPTION_CONTINUE_EXECUTION;
}
#endif

}  // namespace

void WatchRange(uint8_t* base, uint32_t lo, uint32_t hi) {
#if defined(_WIN32)
  if (g_range_base || hi <= lo) return;
  g_range_base = base;
  g_range_lo = lo;
  g_range_hi = hi;
  for (uint32_t view : {0u, 0x10000000u}) {
    if (lo < 0x80000000u && view) break;  // the alias is only the XEX's
    for (uint32_t a = lo & ~4095u; a < hi && g_range_page_count < 4; a += 4096)
      g_range_pages[g_range_page_count++] = uintptr_t(base) + a + view;
  }
  AddVectoredExceptionHandler(1, OnRangeFault);
  for (int i = 0; i < g_range_page_count; ++i) {
    DWORD old = 0;
    VirtualProtect(reinterpret_cast<void*>(g_range_pages[i]), 4096, PAGE_READONLY, &old);
  }
  REXLOG_INFO("[write_watch] watching {:08X}-{:08X} ({} host pages)", lo, hi, g_range_page_count);
#else
  (void)base;
  (void)lo;
  (void)hi;
#endif
}

std::string RangeState() {
  std::string out;
#if defined(_WIN32)
  for (int i = 0; i < g_range_page_count; ++i) {
    MEMORY_BASIC_INFORMATION mbi{};
    VirtualQuery(reinterpret_cast<void*>(g_range_pages[i]), &mbi, sizeof(mbi));
    out += fmt::format("{}page {:08X} protect {:X}", i ? ", " : "", uint32_t(g_range_pages[i] - uintptr_t(g_range_base)),
                       uint32_t(mbi.Protect));
  }
  out += fmt::format("; {} writes caught", g_range_writes.load());
#endif
  return out;
}

void Watch(uint8_t* base, const std::vector<uint32_t>& pages) {
#if defined(_WIN32)
  std::lock_guard lock(g_mutex);
  g_base = base;
  g_pages = pages;
  g_watched.assign(0x100000, 0);
  g_disarmed.assign(0x100000, 0);
  for (uint32_t page : pages) g_watched[page] = 1;
  if (!g_handler) g_handler = AddVectoredExceptionHandler(1, OnFault);
  for (uint32_t page : pages) {
    DWORD old = 0;
    VirtualProtect(base + (uint64_t(page) << 12), 4096, PAGE_READONLY, &old);
  }
  REXLOG_INFO("[write_trace] watching {} pages", pages.size());
#else
  (void)base;
  (void)pages;
#endif
}

void Rearm() {
#if defined(_WIN32)
  if (!g_base) return;
  for (uint32_t page : g_pages) {
    if (!g_disarmed[page]) continue;
    g_disarmed[page] = 0;
    DWORD old = 0;
    VirtualProtect(g_base + (uint64_t(page) << 12), 4096, PAGE_READONLY, &old);
  }
#endif
}

void Stop() {
#if defined(_WIN32)
  if (!g_base) return;
  for (uint32_t page : g_pages) {
    DWORD old = 0;
    VirtualProtect(g_base + (uint64_t(page) << 12), 4096, PAGE_READWRITE, &old);
  }
  g_pages.clear();
  g_watched.assign(g_watched.size(), 0);
#endif
}

}  // namespace mk9::write_trace
