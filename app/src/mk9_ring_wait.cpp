// mk9-lauta (2026-12-25): the game's thread waiting for room in the ring of rendering commands (FRingBuffer, 0x8341E4E0
// and 0x8341E4FC; its FAllocationContext is sub_82360D20). It waits by asking again and again without a pause: on the
// console nothing else wanted that core. The character select's commands fill the ring, and the game's thread then spent
// 13 of each 16.7 ms there: on a phone one of its two or four fast cores at full speed for nothing, which is heat, and
// time the rendering threads do not get. Here it sleeps between one look and the next.
//
// Android only. (2026-12-26: a plain hook. It was the linker's --wrap of the original's own name, for its 218 callers were
// direct calls; naming it in app/CMakeLists.txt made tools/direct_calls.py turn them into calls of the name a hook takes,
// at the next generation of the code, and nobody came here any more: hence the line in the log.)

#if defined(__ANDROID__)

#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

REXCVAR_DEFINE_INT32(mk9_ring_wait_us, 200, "MK9",
                     "Android: how long the game's thread sleeps, in microseconds, between two looks for room in the "
                     "ring of rendering commands; 0 = it asks without a pause, as on the console")
    .range(0, 2000);

namespace {

uint32_t Load(const uint8_t* base, uint32_t address) {
  return __builtin_bswap32(__atomic_load_n(reinterpret_cast<const uint32_t*>(base + address), __ATOMIC_ACQUIRE));
}

// Whether the original would find room for that many bytes at once. (An empty ring always has it: the original starts it
// over from its beginning when the end is too near, and nobody is left to make more room.)
bool HasRoom(const uint8_t* base, uint32_t ring, uint32_t bytes) {
  const uint32_t start = Load(base, ring), end = Load(base, ring + 4), align = Load(base, ring + 24);
  const uint32_t write = Load(base, ring + 8), read = Load(base, ring + 20);
  const uint32_t size = (align + bytes - 1) & ~(align - 1);
  if (read == write) return true;
  if (read > write) return write + size < read;
  if (write + size <= end) return true;
  return read != start && start + size < read;  // from the beginning again
}

}  // namespace

extern "C" REX_FUNC(__imp__sub_82360D20);
REX_HOOK_RAW(sub_82360D20) {  // (its own place, the ring, bytes)
  const uint32_t ring = ctx.r4.u32, bytes = ctx.r5.u32;
  if (const int us = REXCVAR_GET(mk9_ring_wait_us); us > 0) {
    for (int look = 0; !HasRoom(base, ring, bytes); ++look) {
      if (look < 64) continue;
      static bool said = false;  // (the game's thread alone comes here)
      if (!said) {
        said = true;
        REXLOG_INFO("[ring] the game's thread sleeps while the rendering commands' ring has no room");
      }
      std::this_thread::sleep_for(std::chrono::microseconds(us));
    }
  }
  __imp__sub_82360D20(ctx, base);
}

#endif  // __ANDROID__
