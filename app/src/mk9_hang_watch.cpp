// Hang reports: when the game stops presenting (no Swap, g_mk9_game_frames) for mk9_hang_dump_s seconds, the stacks of
// every registered thread (guest threads, Renut's render and background threads, the deko3d compile worker) are
// appended to logs/rex/rex_crash.log (RexSwitchDumpThreads, sdk/src/core/exception_handler_switch.cpp). Added
// 2026-10-21 for the main-menu freeze in Ryujinx: every guest thread stopped after a START press with no fault and no
// log line saying where. Symbolize the image+0x offsets with the ELF: aarch64-none-elf-addr2line -f -C -e mk9.elf.
// mk9-lauta (2026-11-12): on Windows, with mk9_hang_stacks_s, the same watch hands a stall to the PC stack dumper
// (profiler/sa2_cpu_profile_pc.h, VolcarPilas: every thread's whole stack in logs/pilas_<pid>_N.txt). For the freezes
// no debugger was there to see (a rollback test that stopped presenting).

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/logging/api.h>
#include <rex/platform.h>

#include "mk9_background.h"
#include "mk9_crash_log.h"
#include "mk9_hang_watch.h"
#include "mk9_start_guard.h"
#include "online/netplay.h"
#include "profiler/sa2_cpu_profile_pc.h"

REXCVAR_DEFINE_INT32(mk9_hang_dump_s, 20, "MK9",
                     "Switch: when no frame is presented for this many seconds, write every thread's stack to "
                     "logs/rex/rex_crash.log (again at three times as long in the same stall; at most 4 dumps). "
                     "0 = off")
    .range(0, 3600);

REXCVAR_DEFINE_INT32(mk9_hang_stacks_s, 0, "MK9",
                     "Windows: when no frame is presented for this many seconds, write every thread's stack to "
                     "logs/pilas_<pid>_N.txt (once a stall, at most twice; tests). 0 = off")
    .range(0, 3600);
REXCVAR_DEFINE_INT32(mk9_hang_minidump_s, 20, "MK9",
                     "Windows and Android: when no frame is presented for this many seconds and the game is not waiting "
                     "for another player, a minidump of every thread goes to logs/hang_<date>.dmp (.txt on Android; "
                     "once a stall, at most twice a run): what a frozen game was doing. 0 = off")
    .range(0, 3600);

extern std::atomic<uint64_t> g_mk9_game_frames;  // src/mk9_frame_counter.cpp

#if REX_PLATFORM_SWITCH
extern "C" void RexSwitchDumpThreads(const char* reason);
extern "C" size_t RexGmSvcState(char* out, size_t cap);  // sdk/src/core/guest_memory_switch.cpp
#endif

namespace mk9::hang_watch {

void Start() {
#if defined(_WIN32) || defined(__ANDROID__)
  // mk9-lauta (2026-12-11): the players' freezes ("se queda trabado"): a game that stops presenting with nothing in its
  // log. A stall while the session waits for another machine is the network's or the other game's (netplay.h
  // WaitingForPeer): not this game's hang. (2026-12-25: nor a phone's game out of the screen)
  if (const int32_t limit_s = REXCVAR_GET(mk9_hang_minidump_s); limit_s > 0) {
    new std::thread([limit_s] {
      using clock = std::chrono::steady_clock;
      uint64_t last_frames = g_mk9_game_frames.load(std::memory_order_relaxed);
      uint32_t last_made = 0;  // (2026-12-26) a phone making a stage's pipelines, one by one, is at work
      auto last_change = clock::now();
      int dumps = 0, worked_s = 0;  // (2026-12-26) of a phone's stall: the seconds it was loading, which count little
      bool reported = false;
      while (dumps < 2) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        worked_s += mk9::start_guard::Working();
        const uint64_t frames = g_mk9_game_frames.load(std::memory_order_relaxed);
        const uint32_t made = mk9::start_guard::PipelinesMade();
        const auto now = clock::now();
        if (frames != last_frames || made != last_made || frames == 0 || mk9::netplay::WaitingForPeer() ||
            mk9::background::Away()) {
          last_frames = frames;
          last_made = made;
          last_change = now;
          reported = false;
          worked_s = 0;
          continue;
        }
        const auto stalled_s = std::chrono::duration_cast<std::chrono::seconds>(now - last_change).count();
        if (reported || (stalled_s - worked_s < limit_s && stalled_s < 6 * limit_s)) continue;
        reported = true;
        ++dumps;
        std::string path;
        const bool written = mk9::crash_log::WriteHangDump(&path);
        REXLOG_ERROR("[hang] no frame presented for {} s (frame {}), not waiting for another player: every thread's "
                     "stack in {}",
                     stalled_s, frames, written ? path : std::string("(the minidump could not be written)"));
        rex::FlushLogging();
      }
    });
  }
#endif
#if defined(_WIN32)
  if (const int32_t limit_s = REXCVAR_GET(mk9_hang_stacks_s); limit_s > 0) {
    // Never joined: it lives as long as the process.
    new std::thread([limit_s] {
      using clock = std::chrono::steady_clock;
      uint64_t last_frames = g_mk9_game_frames.load(std::memory_order_relaxed);
      auto last_change = clock::now();
      int dumps = 0;
      bool reported = false;
      while (dumps < 2) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        const uint64_t frames = g_mk9_game_frames.load(std::memory_order_relaxed);
        const auto now = clock::now();
        if (frames != last_frames || frames == 0) {
          last_frames = frames;
          last_change = now;
          reported = false;
          continue;
        }
        const auto stalled_s = std::chrono::duration_cast<std::chrono::seconds>(now - last_change).count();
        if (reported || stalled_s < limit_s) continue;
        char reason[96];
        std::snprintf(reason, sizeof(reason), "no frame presented for %lld s (frame %llu)",
                      static_cast<long long>(stalled_s), static_cast<unsigned long long>(frames));
        nfsmw::perfil_pc::VolcarPilas(reason);
        REXLOG_WARN("[hang] {}: every thread's stack is in logs/pilas_<pid>_N.txt (mk9_hang_stacks_s)", reason);
        rex::FlushLogging();
        reported = true;
        ++dumps;
      }
    });
  }
#endif
#if REX_PLATFORM_SWITCH
  const int32_t limit_s = REXCVAR_GET(mk9_hang_dump_s);
  if (limit_s <= 0) return;
  // Never joined: it lives as long as the process (a joinable std::thread destroyed at exit would terminate).
  new std::thread([limit_s] {
    using clock = std::chrono::steady_clock;
    uint64_t last_frames = g_mk9_game_frames.load(std::memory_order_relaxed);
    auto last_change = clock::now();
    int dumps = 0, dumps_this_stall = 0;
    while (dumps < 4) {
      std::this_thread::sleep_for(std::chrono::seconds(1));
      {
        // mk9-nx (2026-10-25): the guest memory fallback (a chunk mapped page by page after a failed map, the boot
        // hang's cause) reported the first time it runs.
        static bool reported = false;
        char gm[512];
        if (!reported && RexGmSvcState(gm, sizeof(gm)) && (std::strstr(gm, "pagewise") || std::strstr(gm, "unmaps page by page"))) {
          reported = true;
          REXLOG_WARN("[gm] guest memory: {}", gm);
        }
      }
      const uint64_t frames = g_mk9_game_frames.load(std::memory_order_relaxed);
      const auto now = clock::now();
      if (frames != last_frames || frames == 0) {  // nothing before the first frame: startup is not a hang
        last_frames = frames;
        last_change = now;
        dumps_this_stall = 0;
        continue;
      }
      const auto stalled_s = std::chrono::duration_cast<std::chrono::seconds>(now - last_change).count();
      const int64_t due_s = dumps_this_stall == 0 ? limit_s : int64_t(limit_s) * 3;
      if (dumps_this_stall >= 2 || stalled_s < due_s) continue;
      char reason[96];
      std::snprintf(reason, sizeof(reason), "no frame presented for %lld s (frame %llu)",
                    static_cast<long long>(stalled_s), static_cast<unsigned long long>(frames));
      // mk9-nx (2026-10-24): the guest-memory map calls, twice a second apart: a still count with a call in flight is
      // a call stuck in the kernel, a climbing one a fault retrying a map that fails (RexGmFaultIn boot hang).
      for (int i = 0; i < 2; ++i) {
        char gm[256];
        RexGmSvcState(gm, sizeof(gm));
        REXLOG_WARN("[hang] guest memory svc: {}", gm);
        if (i == 0) std::this_thread::sleep_for(std::chrono::seconds(1));
      }
      RexSwitchDumpThreads(reason);
      ++dumps;
      ++dumps_this_stall;
      REXLOG_WARN("[hang] {}: every registered thread's stack is in logs/rex/rex_crash.log (mk9_hang_dump_s)",
                  reason);
      rex::FlushLogging();
    }
  });
#endif
}

}  // namespace mk9::hang_watch
