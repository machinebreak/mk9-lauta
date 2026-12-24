// mk9-lauta (2026-12-09): the game's deferred deletions, checked before they run (cvar mk9_cleanup_guard).
//
// WHAT THE GAME DOES
//   sub_82590460, on UE3's rendering thread at a Swap (the D3D swap callback sub_82BE5E48 calls it): of two lists of
//   objects whose deletion waits until nothing references them (TArrays of 12 bytes, {data, count, capacity}, at
//   0x833EE230 and 0x833EE23C; sub_825AFD70 puts an object still referenced in one), it takes the one the index at
//   0x833EDE88 (0 or 1) does not point at; for each object, newest first, it sleeps (sub_8255D030, the float at
//   0x8206B2B0 seconds) while the object's reference count (+4) is not 0, then calls its vtable[0] (the deleting
//   destructor) with 1. The list's count back to 0, the index to 1 - index.
//
// WHY THE CHECK
//   Three online crashes of players in 1.4.4 (two minidumps, one log) are this function: twice its first read, the
//   list's count, at an address made of an index that was not 0 or 1 (0x029CA640 and the like: the word overwritten),
//   and once a deleting destructor at address 0 (an object whose memory was already freed and cleared). The writer
//   is not found yet (no rollback was undone in the fight of the third). Here the same work, with the index, the
//   list and each object checked first: what is not there is said in the log (to find the writer) and left alone,
//   and the game goes on instead of closing. With nothing wrong it does exactly what the original does.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

#include "online/hidden_draw.h"
#include "online/write_trace.h"

// mk9-lauta (2026-12-15): who writes the lists' index (write_trace.h WatchRange), from the first deferred deletion on
REXCVAR_DEFINE_STRING(mk9_write_watch, "", "MK9",
                      "Tests (Windows): guest bytes LO-HI (hex) whose every write is logged with its writer, from the "
                      "game's first deferred deletion on (\"833EDE70-833EDE8C\": the deletion lists' index)");
REXCVAR_DEFINE_BOOL(mk9_cleanup_guard, true, "MK9",
                    "The game's deferred deletions (sub_82590460) check their list and objects first: a broken one is "
                    "logged and skipped instead of crashing the game")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

extern "C" REX_FUNC(__imp__sub_82590460);

namespace {

constexpr uint32_t kIndex = 0x833EDE88;       // which list new deletions go to (0 or 1)
constexpr uint32_t kLists = 0x833EE230;       // list 1 at +0, list 0 at +12 (the function takes 0x833EE23C - 12 i)
constexpr uint32_t kSleepSeconds = 0x8206B2B0;  // a float
constexpr uint32_t kSleep = 0x8255D030;
constexpr uint32_t kMaxCount = 1u << 16;
constexpr int kMaxWaitSeconds = 10;

uint8_t* At(uint8_t* base, uint32_t a) { return base + a + (a >= 0xE0000000u ? 0x1000u : 0u); }

uint32_t Ld32(uint8_t* base, uint32_t a) {
  uint32_t v;
  std::memcpy(&v, At(base, a), 4);
  return __builtin_bswap32(v);
}

void St32(uint8_t* base, uint32_t a, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(At(base, a), &v, 4);
  rex::memory::MarkStoreCardsAt(base, a, 4);
}

// Guest memory that is there to read (a committed page), as a fault would tell.
bool Readable(uint32_t a, uint32_t size) {
  if (!a || a + size < a) return false;
  auto* memory = REX_KERNEL_MEMORY();
  auto* heap = memory ? memory->LookupHeap(a) : nullptr;
  if (!heap) return false;
  return heap->QueryRangeAccess(a, a + size - 1) != rex::memory::PageAccess::kNoAccess;
}

// A guest function called from the host (r3, r4 its arguments, f1 its float), below the caller's stack pointer.
void CallGuest(PPCContext& ctx, uint8_t* base, uint32_t fn, uint32_t r3, uint32_t r4, double f1) {
  const uint64_t r1 = ctx.r1.u64, lr = ctx.lr;
  ctx.r1.u64 = (ctx.r1.u32 - 0x200) & ~0xFu;
  ctx.r3.u64 = r3;
  ctx.r4.u64 = r4;
  ctx.f1.f64 = f1;
  rex::runtime::ResolveIndirectFunction(fn)(ctx, base);
  ctx.r1.u64 = r1;
  ctx.lr = lr;
}

std::atomic<uint32_t> g_told{0};
template <typename... Args>
void Tell(fmt::format_string<Args...> text, Args&&... args) {
  if (g_told.fetch_add(1, std::memory_order_relaxed) < 80) {
    REXLOG_WARN("[cleanup] {}", fmt::format(text, std::forward<Args>(args)...));
  }
}

}  // namespace

REX_HOOK_RAW(sub_82590460) {
  if (static bool armed = false; !armed) {
    armed = true;
    const std::string range = REXCVAR_GET(mk9_write_watch);
    if (const size_t dash = range.find('-'); dash != std::string::npos) {
      mk9::write_trace::WatchRange(base, uint32_t(std::stoul(range.substr(0, dash), nullptr, 16)),
                                   uint32_t(std::stoul(range.substr(dash + 1), nullptr, 16)));
    }
  }
  static const bool guard = REXCVAR_GET(mk9_cleanup_guard);
  if (!guard) {
    __imp__sub_82590460(ctx, base);
    return;
  }
  uint32_t index = Ld32(base, kIndex);
  if (index > 1) {
    // the words around it, to tell the writer by what it wrote
    std::string around;
    for (uint32_t a = kIndex - 0x18; a <= kIndex + 0x18; a += 4) around += fmt::format(" {:08X}", Ld32(base, a));
    Tell("the lists' index at {:08X} was {:08X} (0 or 1 expected): list 0 taken; the words from {:08X}:{}", kIndex,
         index, kIndex - 0x18, around);
    if (!REXCVAR_GET(mk9_write_watch).empty()) Tell("the write watch: {}", mk9::write_trace::RangeState());
    // mk9-lauta (2026-12-15): the words before it too, and (once) what in guest memory points into these globals: an
    // array whose data is here would write its elements over them
    if (static bool scanned = false; !scanned) {
      scanned = true;
      std::string before;
      for (uint32_t a = kIndex - 0x88; a < kIndex - 0x18; a += 4) before += fmt::format(" {:08X}", Ld32(base, a));
      Tell("the words from {:08X}:{}", kIndex - 0x88, before);
      int hits = 0;
      for (uint32_t chunk = 0x40000000u; chunk < 0xA0000000u && hits < 24; chunk += 0x10000u) {
        if (!Readable(chunk, 0x10000u)) continue;
        for (uint32_t a = chunk; a < chunk + 0x10000u && hits < 24; a += 4) {
          const uint32_t w = Ld32(base, a);
          if (w >= kIndex - 0x88 && w <= kIndex) {
            Tell("{:08X} holds {:08X}, then {:08X} {:08X} {:08X}", a, w, Ld32(base, a + 4), Ld32(base, a + 8),
                 Ld32(base, a + 12));
            ++hits;
          }
        }
      }
    }
    index = 0;
    St32(base, kIndex, index);
  }
  const uint32_t list = kLists + 12 - 12 * index;
  const uint32_t data = Ld32(base, list), count = Ld32(base, list + 4), capacity = Ld32(base, list + 8);
  bool usable = count <= capacity && count <= kMaxCount && (count == 0 || Readable(data, 4 * count));
  if (!usable) {
    Tell("the list at {:08X} is broken (data {:08X}, count {}, capacity {}): its objects left alone", list, data,
         count, capacity);
  }
  uint32_t sleep_bits = Ld32(base, kSleepSeconds);
  float sleep_seconds;
  std::memcpy(&sleep_seconds, &sleep_bits, 4);
  static std::atomic<uint64_t> calls{0}, with_objects{0};
  const uint64_t call = calls.fetch_add(1, std::memory_order_relaxed);
  if (call == 0) REXLOG_INFO("[cleanup] the game's deferred deletions run checked (mk9_cleanup_guard)");
  if (usable && count > 0 && with_objects.fetch_add(1, std::memory_order_relaxed) == 0) {
    REXLOG_INFO("[cleanup] the first deferred deletion: {} objects (call {})", count, call + 1);
  }
  for (uint32_t n = usable ? count : 0; n-- > 0;) {
    const uint32_t object = Ld32(base, data + 4 * n);
    if (!Readable(object, 8)) {
      Tell("object {} of the list at {:08X} is at {:08X}, where nothing is: left alone", n, list, object);
      continue;
    }
    // while something still references it (the original waits as long as it takes)
    const auto since = std::chrono::steady_clock::now();
    bool waited_out = false;
    while (Ld32(base, object + 4) != 0) {
      if (std::chrono::steady_clock::now() - since > std::chrono::seconds(kMaxWaitSeconds)) {
        waited_out = true;
        break;
      }
      CallGuest(ctx, base, kSleep, ctx.r3.u32, ctx.r4.u32, double(sleep_seconds));
    }
    if (waited_out) {
      Tell("object {:08X} still referenced ({}) after {} s: left alone", object, Ld32(base, object + 4),
           kMaxWaitSeconds);
      continue;
    }
    const uint32_t vtable = Ld32(base, object);
    const uint32_t destroy = Readable(vtable, 4) ? Ld32(base, vtable) : 0;
    // (an address no function has resolves to the SDK's trap, the one that closes the game: 0's)
    static PPCFunc* const trap = rex::runtime::ResolveIndirectFunction(0);
    if (!destroy || rex::runtime::ResolveIndirectFunction(destroy) == trap) {
      Tell("object {:08X} has no destructor (vtable {:08X}, [0] {:08X}): its memory was freed already; left alone",
           object, vtable, destroy);
      continue;
    }
    CallGuest(ctx, base, destroy, object, 1, ctx.f1.f64);
  }
  St32(base, list + 4, 0);
  const uint32_t now = Ld32(base, kIndex);
  St32(base, kIndex, now > 1 ? 1 : 1 - now);
}

// mk9-lauta (2026-12-10): the game's fatal errors (UE3's appErrorf, sub_82774210(device, text, ...)) said in the log:
// on the console it stops there; here the game thread waits for good and the window just freezes (a costume's
// ladder in the arcade, a Steam Deck player's report), with nothing in the log to say why.
extern "C" REX_FUNC(__imp__sub_82774210);
REX_HOOK_RAW(sub_82774210) {
  std::string text;
  for (uint32_t a = ctx.r4.u32; a && Readable(a, 1) && text.size() < 400; ++a) {
    const char c = char(*At(base, a));
    if (!c) break;
    text += (c >= 32 && c < 127) ? c : '?';
  }
  // the guest's calls that led here: the back chain of its stack frames (0(r1)) and each frame's saved link (-8)
  std::string chain = fmt::format(" {:08X}", uint32_t(ctx.lr));
  uint32_t frame = ctx.r1.u32;
  for (int depth = 0; depth < 16 && Readable(frame, 4); ++depth) {
    const uint32_t next = Ld32(base, frame);
    if (!next || next <= frame || !Readable(next - 8, 4)) break;
    chain += fmt::format(" {:08X}", Ld32(base, next - 8));
    frame = next;
  }
  REXLOG_ERROR("[game] fatal error: {} (called from{})", text, chain);
  rex::FlushLogging();
  __imp__sub_82774210(ctx, base);
}

// mk9-lauta (2026-12-10): the arcade ladder's body renders (the fighters on the tower). Its script's native
// (sub_824A2E70) duplicates the fighter's template for the slot (sub_82781940(template, name): the template, then its
// +168 and +172, through StaticDuplicateObject, whose class is the source's +48). With a PS Vita costume (Rain's MK3,
// Skarlet's three: costumes the console's game never had) the template it finds is an empty object, class 0: "Empty
// class for object BodyRenderBackLeft", a fatal error, and the game froze for good after choosing the difficulty (a
// Steam Deck player's report, reproduced on Windows). An empty template is left alone here: no copy (0, as a template
// not found), and the ladder goes on without that picture.
extern "C" REX_FUNC(__imp__sub_82781940);
REX_HOOK_RAW(sub_82781940) {
  const uint32_t source = ctx.r3.u32;
  auto usable = [&](uint32_t object) { return object && Readable(object, 52) && Ld32(base, object + 48) != 0; };
  const bool ok = usable(source) && Readable(source, 176) && usable(Ld32(base, source + 168)) &&
                  usable(Ld32(base, source + 172));
  if (!ok) {
    Tell("a body render's template at {:08X} is empty (class {:08X}): not copied (a costume the ladder has no picture "
         "for)",
         source, source && Readable(source, 52) ? Ld32(base, source + 48) : 0);
    ctx.r3.u64 = 0;
    return;
  }
  __imp__sub_82781940(ctx, base);
}

// mk9-lauta (2026-12-15): the render thread's two static arrays of the game ticks' batches (0x833EDD10, its count at
// 0x833EDE9C; 0x833EDC08, its count at 0x833EDEA0). A tick's batch reaches them through a render command
// (sub_8258A1A0, sub_8258A1E0: array[count++] = batch, no bound); the render thread's frame end goes through them
// (sub_826009F0) and frees them (sub_825B2958). A PC against a slower machine (an Android phone) rolled back often,
// and the first array grew past its end over the deletion lists' index (0x833EDE88) and the globals after it: the
// write watch caught sub_8258A1A0 writing there (mk9_write_watch). Each tick adds one, empty or not; the frame end
// empties them only when one has objects (sub_826009F0 returns early otherwise), so they grow about one a frame between
// emptyings, and a rollback's ticks run again add theirs too: 64 places (0x833EDC08 + 64 * 4 is the first array's
// current batch) were passed, the singletons after the array (0x833EDE40...) and then the deletion lists' index
// overwritten with batches (the QUITALITY crashes in sub_82590460 and around it). Now an array about to be full is
// emptied first, by the function that empties it at a frame end (sub_825B2958, on this same render thread): its
// objects are deleted, or put in the deferred deletion lists while referenced, a few commands earlier than the frame
// end would have.
// (2026-12-23, issue #34: they are the sets of what the HUD drew, and what empties them is the scene's command, which a
// rollback's frames run again had not had since 1.4.2: now those empty them too (online/hidden_draw.cpp). This stays
// for whatever else could fill them.)
REXCVAR_DEFINE_BOOL(mk9_batch_watch, false, "MK9",
                    "Tests: log how many game ticks' batches wait in the render thread's two arrays (sub_8258A1A0)");
REXCVAR_DEFINE_BOOL(mk9_batch_flush, true, "MK9",
                    "The render thread's arrays of the game ticks' cleanup batches are emptied before they fill up "
                    "(64 places; false: as the game, which writes past them when rollbacks make them grow)");
extern "C" REX_FUNC(__imp__sub_8258A1A0);
extern "C" REX_FUNC(__imp__sub_8258A1E0);
extern "C" REX_FUNC(__imp__sub_826009F0);

namespace {
constexpr uint32_t kBatchPlaces = 64;
constexpr uint32_t kBatchFlushAt = 56;  // emptied once this many wait (a few places to spare)
std::atomic<uint32_t> g_batch_max[2] = {0, 0};
std::atomic<uint32_t> g_batch_flushes[2] = {0, 0};

// The array about to be full: emptied as at a frame end (sub_825B2958(which)), before this batch goes in.
void FlushBatchesIfFull(PPCContext& ctx, uint8_t* base, int which) {
  static const bool flush = REXCVAR_GET(mk9_batch_flush);
  if (!flush) return;
  const uint32_t count = Ld32(base, which ? 0x833EDEA0u : 0x833EDE9Cu);
  if (count < kBatchFlushAt) return;
  const uint32_t r3 = ctx.r3.u32;
  CallGuest(ctx, base, 0x825B2958u, uint32_t(which), 0, 0.0);
  ctx.r3.u64 = r3;
  const uint32_t n = g_batch_flushes[which].fetch_add(1) + 1;
  if (n <= 5 || n % 100 == 0) {
    REXLOG_INFO("[batches] array {} had {} of its {} places taken: emptied before the next one ({} times so far)",
                which, count, kBatchPlaces, n);
  }
}
std::atomic<uint32_t> g_batch_told{0};

void NoteBatch(uint8_t* base, int which, uint32_t batch) {
  const uint32_t array = which ? 0x833EDC08u : 0x833EDD10u;
  const uint32_t count = Ld32(base, which ? 0x833EDEA0u : 0x833EDE9Cu);
  uint32_t seen = g_batch_max[which].load();
  while (count > seen && !g_batch_max[which].compare_exchange_weak(seen, count)) {
  }
  bool duplicate = false;
  for (uint32_t i = 0; i < count && i < 256; ++i) duplicate |= Ld32(base, array + 4 * i) == batch;
  if ((count >= 48 || duplicate) && g_batch_told.fetch_add(1) < 60) {
    REXLOG_WARN("[batches] array {} has {} waiting, batch {:08X} added{}", which, count, batch,
                duplicate ? " AGAIN (it is already there)" : "");
  }
}
}  // namespace

REX_HOOK_RAW(sub_8258A1A0) {
  static const bool watch = REXCVAR_GET(mk9_batch_watch);
  if (watch) NoteBatch(base, 0, Ld32(base, ctx.r3.u32 + 4));
  FlushBatchesIfFull(ctx, base, 0);
  __imp__sub_8258A1A0(ctx, base);
}

REX_HOOK_RAW(sub_8258A1E0) {
  if (mk9::hidden_draw::RunEmptyLists(ctx, base)) return;  // (issue #34)
  static const bool watch = REXCVAR_GET(mk9_batch_watch);
  if (watch) NoteBatch(base, 1, Ld32(base, ctx.r3.u32 + 4));
  FlushBatchesIfFull(ctx, base, 1);
  __imp__sub_8258A1E0(ctx, base);
}

// mk9-lauta (2026-12-23, issue #45): a bone asked of a component without a mesh (jobs.toml: sub_8290B228's climb to the
// first ancestor whose matrix is made). With a mesh the root's always is; without one the climb stayed at the root for
// ever, and the game with it: Reptile in his MK3 costume, who takes off a mask that was not found (its name was wrong,
// mk9_vita_costumes.cpp), froze the game each time he won.
bool Mk9BoneWithoutMesh(PPCRegister& r10, PPCRegister& r31) {
  if (r10.u32 != 0) return false;
  static std::atomic<uint64_t> times{0};
  const uint64_t n = times.fetch_add(1, std::memory_order_relaxed);
  if ((n & (n - 1)) == 0) {  // 1, 2, 4, 8, ...: rare in the log
    REXLOG_WARN("[bones] a bone of a component without a mesh (its pose at {:08X}; {} so far): the game goes on without "
                "that piece", r31.u32, n + 1);
  }
  return true;
}

REX_HOOK_RAW(sub_826009F0) {
  static const bool watch = REXCVAR_GET(mk9_batch_watch);
  if (watch) {
    const int which = ctx.r3.u32 ? 1 : 0;
    const uint32_t count = Ld32(base, which ? 0x833EDEA0u : 0x833EDE9Cu);
    static std::atomic<uint64_t> calls{0};
    const uint64_t call = calls.fetch_add(1);
    if ((count >= 16 || call % 600 == 0) && g_batch_told.fetch_add(1) < 60) {
      REXLOG_INFO("[batches] frame end {}: array {} with {} (most so far {} and {})", call, which, count,
                  g_batch_max[0].load(), g_batch_max[1].load());
    }
  }
  __imp__sub_826009F0(ctx, base);
}
