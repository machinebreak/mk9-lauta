// MK9 online: the game's heaps in the rollback (heap_undo.h).

#include "online/heap_undo.h"

#include <atomic>
#include <deque>
#include <mutex>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

#include "renut_engine/gpu/backend/render_thread.h"

namespace rex::memory {
// sdk/src/system/xmemory.cpp
using GuestHeapObserver = bool (*)(uint32_t op, uint32_t address, uint32_t size, uint32_t extra);
void SetGuestHeapObserver(GuestHeapObserver observer) noexcept;
}  // namespace rex::memory

REXCVAR_DEFINE_BOOL(mk9_net_hold_virtual, true, "MK9 Online",
                    "A fight with rollback: virtual memory released in a frame is held until no rollback can undo it, and "
                    "allocated in a frame a rollback undoes is released (false: as before 1.4.7, only logged)");
REXCVAR_DEFINE_BOOL(mk9_net_hold_closes, true, "MK9 Online",
                    "A fight with rollback: a handle closed in a frame is held open until no rollback can undo it "
                    "(false: closed at once, as before 1.4.7)");

namespace mk9::heap_undo {
namespace {

enum Op : uint32_t {
  kPhysicalAlloc = 1,
  kPhysicalFree = 2,
  kSystemAlloc = 3,
  kSystemFree = 4,
  kVirtualAlloc = 5,
  kVirtualFree = 6,
  kHandleClose = 7,  // mk9-lauta (2026-12-11): NtClose (the SDK's xboxkrnl_ob.cpp)
};

struct Record {
  int64_t frame = 0;
  uint32_t op = 0;
  uint32_t address = 0;
  uint32_t size = 0;
  uint32_t extra = 0;  // a virtual allocation's type (| 0x80000000: its pages were committed before); a free's type
};

constexpr uint32_t kDecommit = 0x4000;  // X_MEM_DECOMMIT (NtFreeVirtualMemory's free type; else a release)

std::mutex g_mutex;
std::deque<Record> g_records;  // oldest first
std::atomic<bool> g_active{false};
std::atomic<int64_t> g_frame{0};
thread_local bool g_doing = false;  // this thread frees for real (a held free done, an allocation undone)
std::atomic<bool> g_window{false};
Stats g_stats;

// The free the title asked for, done now (the export's own work: MmFreePhysicalMemory, SystemHeapFree,
// NtFreeVirtualMemory), or an allocation undone.
void FreeNow(const Record& r) {
  auto* memory = REX_KERNEL_MEMORY();
  if (!memory) return;
  g_doing = true;
  if (r.op == kPhysicalAlloc || r.op == kPhysicalFree) {
    if (auto* heap = memory->LookupHeap(r.address)) heap->Release(r.address);
  } else if (r.op == kVirtualFree) {
    if (auto* heap = memory->LookupHeap(r.address)) {
      if (r.extra == kDecommit) {
        const uint32_t page = heap->page_size();
        heap->Decommit(r.address, (r.size + page - 1) / page * page);
      } else {
        heap->Release(r.address);
      }
    }
  } else if (r.op == kHandleClose) {
    if (auto* objects = REX_KERNEL_OBJECTS()) objects->ReleaseHandle(r.address);
  } else if (r.op == kVirtualAlloc) {
    // a new region released; pages committed in a region reserved before, decommitted (pages that were committed
    // already stay: the allocation did not make them)
    if (auto* heap = memory->LookupHeap(r.address)) {
      if (r.extra & rex::memory::kMemoryAllocationReserve) {
        heap->Release(r.address);
      } else if (!(r.extra & 0x80000000u)) {
        heap->Decommit(r.address, r.size);
      }
    }
  } else {
    memory->SystemHeapFree(r.address);
  }
  g_doing = false;
}

bool IsFree(const Record& r) {
  return r.op == kPhysicalFree || r.op == kSystemFree || r.op == kVirtualFree || r.op == kHandleClose;
}

bool Observe(uint32_t op, uint32_t address, uint32_t size, uint32_t extra) {
  if (g_doing || !g_active.load(std::memory_order_acquire) || !address) return false;
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_active.load(std::memory_order_relaxed)) return false;
  const int64_t frame = g_frame.load(std::memory_order_relaxed);
  if (g_window.load(std::memory_order_relaxed) && op != kVirtualAlloc && op != kVirtualFree && op != kHandleClose) {
    if (++g_stats.in_window <= 10) {
      REXLOG_INFO("[heap] frame {}: {} of {:08X} ({} bytes) after the boundary let the other threads go", frame,
                  op == kPhysicalAlloc || op == kSystemAlloc ? "allocation" : "free", address, size);
    }
  }
  switch (op) {
    case kPhysicalAlloc:
    case kSystemAlloc:
      g_records.push_back({frame, op, address, size});
      ++g_stats.allocations;
      return false;
    case kPhysicalFree:
    case kSystemFree:
      g_records.push_back({frame, op, address, 0});
      ++g_stats.frees_held;
      return true;  // held: done once no rollback can reach this frame
    // mk9-lauta (2026-12-11): the virtual ones too (they were only logged: "the timeline keeps the pages' bytes, not
    // the heap's allocation"). A 1 MB block at 42F30000 allocated and freed every few seconds of a fight, from the game
    // thread and the render thread: a release in a frame a rollback undid left the restored game with a block the heap
    // had let go of, handed to the next allocation as well (the render thread's allocator tree broken in
    // sub_82A4F710, reproduced in a pair test); an allocation undone stayed taken, and the next one went elsewhere on
    // that machine alone. Now the same as the physical ones: the free held, the allocation undone by a rollback.
    case kVirtualAlloc: {
      if (!REXCVAR_GET(mk9_net_hold_virtual)) return false;
      g_records.push_back({frame, op, address, size, extra});
      const uint64_t n = ++g_stats.virtual_ops;
      if (n <= 5) {
        REXLOG_INFO("[heap] a fight's frame {} allocated virtual memory at {:08X} ({} bytes): undone if a rollback "
                    "undoes the frame",
                    frame, address, size);
      }
      return false;
    }
    case kVirtualFree: {
      // a decommit (the reservation kept) goes through as before: held, a commit of the same pages soon after would
      // find them still committed (not zeroed) and the late decommit would take them from under it. None in the
      // fights seen: their frees are releases (0x8000).
      if (extra == kDecommit || !REXCVAR_GET(mk9_net_hold_virtual)) {
        if (++g_stats.virtual_ops <= 5) {
          REXLOG_INFO("[heap] a fight's frame {} decommitted virtual memory at {:08X} ({} bytes): done now", frame,
                      address, size);
        }
        return false;
      }
      g_records.push_back({frame, op, address, size, extra});
      ++g_stats.frees_held;
      const uint64_t n = ++g_stats.virtual_ops;
      if (n <= 5) {
        REXLOG_INFO("[heap] a fight's frame {} freed virtual memory at {:08X} ({} bytes, type {:X}): held until no "
                    "rollback can undo the frame",
                    frame, address, size, extra);
      }
      return true;  // held
    }
    // mk9-lauta (2026-12-11): a handle closed in a frame a rollback undoes was closed for good: the restored game used
    // it again (an invalid handle, or, its number given to an object made since, another object's: a wait on the wrong
    // event). Held like a free: the handle stays open until no rollback can come back to its frame.
    case kHandleClose: {
      // extra: the object's type (XObject::Type: 2 event, 3 file, 4 IO completion, 7 mutant, 9 semaphore, 13 timer...)
      static const bool hold = REXCVAR_GET(mk9_net_hold_closes);
      ++g_stats.closes;
      if (g_stats.closes <= 40) {
        REXLOG_INFO("[heap] a fight's frame {} closed handle {:08X} (object type {}){}", frame, address, extra,
                    hold ? ": held until no rollback can undo the frame" : "");
      }
      if (!hold) return false;
      g_records.push_back({frame, op, address, 0, extra});
      ++g_stats.frees_held;
      return true;  // held
    }
    default:
      return false;
  }
}

}  // namespace

void Install() {
  static std::once_flag once;
  std::call_once(once, [] { rex::memory::SetGuestHeapObserver(&Observe); });
}

void Begin() {
  Install();
  std::lock_guard<std::mutex> lock(g_mutex);
  g_records.clear();
  g_frame.store(0, std::memory_order_relaxed);
  g_active.store(true, std::memory_order_release);
}

void SetFrame(int64_t frame) { g_frame.store(frame, std::memory_order_relaxed); }

void SetWindow(bool open) { g_window.store(open, std::memory_order_relaxed); }

void RollBack(int64_t to) {
  std::deque<Record> undone;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    while (!g_records.empty() && g_records.back().frame >= to) {
      undone.push_back(g_records.back());  // newest first
      g_records.pop_back();
    }
  }
  if (undone.empty()) return;
  bool drained = false;
  for (const Record& r : undone) {
    if (IsFree(r)) {
      ++g_stats.forgotten;  // the block (the handle) stays the game's, as it was at frame 'to'
      continue;
    }
    // an allocation the game at frame 'to' never made: the renderer may still have work queued that reads the block
    if (!drained) {
      renut::gpu::render_thread::Drain();
      drained = true;
    }
    FreeNow(r);
    ++g_stats.undone;
  }
  static int logged = 0;
  if (logged++ < 20) {
    REXLOG_INFO("[heap] rollback to frame {}: {} of the game's heap operations undone (allocations freed, held frees "
                "forgotten)",
                to, undone.size());
  }
}

void Confirm(int64_t final_upto) {
  std::deque<Record> due;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    while (!g_records.empty() && g_records.front().frame <= final_upto) {
      if (IsFree(g_records.front())) due.push_back(g_records.front());
      g_records.pop_front();
    }
  }
  for (const Record& r : due) {
    FreeNow(r);
    ++g_stats.freed_late;
  }
}

void End() {
  std::deque<Record> due;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_active.store(false, std::memory_order_release);
    for (const Record& r : g_records) {
      if (IsFree(r)) due.push_back(r);
    }
    g_records.clear();
  }
  for (const Record& r : due) {
    FreeNow(r);
    ++g_stats.freed_late;
  }
}

Stats Totals() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_stats;
}

}  // namespace mk9::heap_undo
