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
  if (g_told.fetch_add(1, std::memory_order_relaxed) < 40) {
    REXLOG_WARN("[cleanup] {}", fmt::format(text, std::forward<Args>(args)...));
  }
}

}  // namespace

REX_HOOK_RAW(sub_82590460) {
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
