// mk9-lauta (2026-12-23): the game's general allocator, watched (tests only: cvar mk9_heap_check, off).
//
// Players' crashes while the Krypt loads (issue #19) are the allocator's own free lists holding what a live object has
// in its first word (a class's vtable, the start of a sound's name): a block that was in use and free at once. Either
// something gave it back twice or the allocator handed it out twice. Neither closes the game where it happens, so this
// says it there: every block's last event (given out or given back, by which thread, called from where) is kept, and
// a block given back when it was not out, or given out when it already was, is written in the log with both events.
//
//   mk9_heap_check=1   the watch
//   mk9_heap_check=2   also: a block given back is filled with DD, and what is written in it before it is given out
//                      again is said (the game's own reads of freed memory then see DD: for finding things only)
//
// The allocator (0x829AE668 takes a block, 0x829AF0E0 gives one back; UE3's GMalloc and every "new" end there): blocks
// of up to 2 KB from lock-free lists by size (0x82A49558 pops one) refilled under a lock (0x82AC3548), larger ones of up
// to 256 KB from 0x82A500A8, the rest from the system. The game's own code has other heaps of the same classes, which it
// empties whole: only the general one is watched.

#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc.h>
#include <rex/system/xmemory.h>

#include "online/host_stack.h"

REXCVAR_DEFINE_INT32(mk9_heap_check, 0, "MK9",
                     "Tests: the game's allocator watched: a block given back twice or handed out twice is logged with "
                     "who did it (2: writes into freed blocks too)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

extern "C" REX_FUNC(__imp__sub_82AC3548);  // (heap, size, align): a block of up to 2 KB
extern "C" REX_FUNC(__imp__sub_82A500A8);  // (heap, size, align): one of up to 256 KB
extern "C" REX_FUNC(__imp__sub_82AC3E70);  // (heap, block, page): a small one given back
extern "C" REX_FUNC(__imp__sub_82A4FE30);  // (heap, block, page): a larger one

namespace {

constexpr int kDepth = 14;  // the host's calls: the game's functions are the program's (offsets from its start)
struct Event {
  uint32_t block = 0, size = 0, thread = 0;
  uint32_t calls[kDepth] = {};
};
constexpr uint32_t kEvents = 1u << 21;  // the last two million (~120 MB)
constexpr uint32_t kOut = 0x80000000u;

std::unique_ptr<Event[]> g_events;
std::atomic<uint32_t> g_next{1};
std::atomic<std::atomic<uint32_t>*> g_pages[1u << 16];  // by address >> 16: one word per 8 bytes
std::atomic<uint32_t> g_told{0};
std::atomic<uint64_t> g_given{0}, g_back{0};

int Level() {
  static const int level = [] {
    const int v = REXCVAR_GET(mk9_heap_check);
    if (v > 0) {
      g_events = std::make_unique<Event[]>(kEvents);
      REXLOG_INFO("[heap] the game's allocator is watched (level {})", v);
    }
    return v;
  }();
  return level;
}

uint32_t Ld32(uint8_t* base, uint32_t a) {
  uint32_t v;
  std::memcpy(&v, rex::memory::GuestPtr(base, a), 4);
  return __builtin_bswap32(v);
}

std::atomic<uint32_t>& Word(uint32_t block) {
  std::atomic<std::atomic<uint32_t>*>& page = g_pages[block >> 16];
  std::atomic<uint32_t>* words = page.load(std::memory_order_acquire);
  if (!words) {
    auto fresh = std::make_unique<std::atomic<uint32_t>[]>(1u << 13);
    if (page.compare_exchange_strong(words, fresh.get(), std::memory_order_acq_rel)) words = fresh.release();
  }
  return words[(block & 0xFFFFu) >> 3];
}

uint32_t Note(PPCContext& ctx, uint8_t* base, uint32_t block, uint32_t size) {
  const uint32_t n = g_next.fetch_add(1, std::memory_order_relaxed) & (kEvents - 1);
  Event& e = g_events[n];
  e.block = block;
  e.size = size;
  e.thread = Ld32(base, Ld32(base, ctx.r13.u32 + 256) + 332);
  uint64_t calls[kDepth];
  const int depth = mk9::host_stack::Capture(calls, kDepth, 1);
  for (int d = 0; d < kDepth; ++d) e.calls[d] = d < depth && calls[d] != ~0ull ? uint32_t(calls[d]) : 0;
  return n;
}

std::string Say(uint32_t n, uint32_t block) {
  const Event& e = g_events[n];
  if (e.block != block) return "an event no longer kept";
  std::string text = fmt::format("{} bytes, thread {}, from", e.size, e.thread);
  for (const uint32_t c : e.calls) {
    if (c) text += fmt::format(" {:08X}", c);
  }
  return text;
}

bool Tell() { return g_told.fetch_add(1, std::memory_order_relaxed) < 60; }

// A block of the general heap given out (after the game's function, which left it in r3).
void GivenOut(PPCContext& ctx, uint8_t* base, uint32_t size, bool small) {
  const uint32_t block = ctx.r3.u32;
  if (!block) return;
  const uint32_t n = Note(ctx, base, block, size);
  const uint32_t before = Word(block).exchange(kOut | n, std::memory_order_acq_rel);
  if ((before & kOut) && Tell()) {
    REXLOG_ERROR("[heap] {:08X} HANDED OUT TWICE: now {}; it was out already: {}", block, Say(n, block),
                 Say(before & ~kOut, block));
  } else if (small && Level() >= 2 && before && !(before & kOut) && g_events[before].block == block) {
    // what was written after it was given back (its first word is the free list's link; the larger blocks are not
    // looked at: the allocator keeps its own tree of free ones in them)
    const uint32_t was = g_events[before].size < size ? g_events[before].size : size;
    for (uint32_t i = 8; i + 4 <= was && i < 256; i += 4) {
      const uint32_t w = Ld32(base, block + i), from = block + i;
      // (a page of blocks all given back can be cut again for another size: its new links are in the middle of the old
      // blocks, each to the next one of the page, 0 in the last)
      const bool link = !w || (w > from ? w - from : from - w) < 0x4000u;
      if (w != 0xDDDDDDDDu && !link) {
        if (Tell()) {
          REXLOG_WARN("[heap] {:08X}+{} is {:08X}, written after it was given back: {}; now {}", block, i, w,
                      Say(before, block), Say(n, block));
        }
        break;
      }
    }
  }
  if (const uint64_t c = g_given.fetch_add(1, std::memory_order_relaxed) + 1; (c & (c - 1)) == 0 && c >= 65536) {
    REXLOG_INFO("[heap] {} blocks given out so far, {} given back", c, g_back.load(std::memory_order_relaxed));
  }
}

// A block about to be given back: before the release itself, since another thread can be given it right after.
void GivenBack(PPCContext& ctx, uint8_t* base, uint32_t block) {
  if (!block) return;
  std::atomic<uint32_t>& word = Word(block);
  const uint32_t seen = word.load(std::memory_order_acquire);
  const uint32_t size = (seen & kOut) && g_events[seen & ~kOut].block == block ? g_events[seen & ~kOut].size : 0;
  const uint32_t n = Note(ctx, base, block, size);
  const uint32_t before = word.exchange(n, std::memory_order_acq_rel);
  if (before && !(before & kOut) && Tell()) {
    REXLOG_ERROR("[heap] {:08X} GIVEN BACK TWICE: now {}; it was back already: {}", block, Say(n, block),
                 Say(before, block));
  } else if (Level() >= 2 && size) {
    std::memset(rex::memory::GuestPtr(base, block), 0xDD, size);
    rex::memory::MarkStoreCardsAt(base, block, size);
  }
  g_back.fetch_add(1, std::memory_order_relaxed);
}

// The general heap's two parts (the game's own code makes other heaps of these classes, emptied whole).
constexpr uint32_t kSmall = 0x83423C20, kMedium = 0x83423BE0;

}  // namespace

REX_HOOK_RAW(sub_82AC3548) {
  const bool watched = Level() > 0 && ctx.r3.u32 == kSmall;
  const uint32_t size = ctx.r4.u32;
  __imp__sub_82AC3548(ctx, base);
  if (watched) GivenOut(ctx, base, size, true);
}

REX_HOOK_RAW(sub_82A500A8) {
  const bool watched = Level() > 0 && ctx.r3.u32 == kMedium;
  const uint32_t size = ctx.r4.u32;
  __imp__sub_82A500A8(ctx, base);
  if (watched) GivenOut(ctx, base, size, false);
}

REX_HOOK_RAW(sub_82AC3E70) {
  if (Level() > 0 && ctx.r3.u32 == kSmall) GivenBack(ctx, base, ctx.r4.u32);
  __imp__sub_82AC3E70(ctx, base);
}

REX_HOOK_RAW(sub_82A4FE30) {
  if (Level() > 0 && ctx.r3.u32 == kMedium) GivenBack(ctx, base, ctx.r4.u32);
  __imp__sub_82A4FE30(ctx, base);
}
