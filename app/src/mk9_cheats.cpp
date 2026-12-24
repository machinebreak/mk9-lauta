// mk9-lauta (2026-12-24, issue #23): the cheats (mk9_cheats.h).
//
// Where the game keeps things (default.xex of the Komplete Edition):
//   0x833D1C48 + 4452 * controller   the player's saved progress (MK9PSET): +0 not 0 once it is loaded, +4 its name,
//                                    +324 the coins (sub_82540C50 reads them, sub_82540A68 adds, sub_82540B28 spends),
//                                    +344 the Krypt's 500 items, a bit each (sub_82540098 asks for one, and with them
//                                    the game knows which costumes, second fatalities and kodes are the player's)
//   sub_82521EB0(0, player)          saves it (what the Krypt calls after a purchase)
//   0x833C6C54                       the match's info: +16 its flags, where 0x8000 is a round with no time limit (put
//                                    by sub_823807F0 when the option is 0), +32976 the seconds left; +0xE1C player 1's
//                                    super meter (1 full: its block, +520, and +3092 there, sub_823BFB50), +0xDF4 its
//                                    fighter's object and +0xE00 the partner's in a tag match, whose +0x78C0 is the
//                                    health (1 full)

#include "mk9_cheats.h"

#include <atomic>
#include <cstring>
#include <filesystem>
#include <system_error>

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

#include "mk9_guest_call.h"
#include "online/fight_state.h"
#include "online/netplay.h"

REXCVAR_DEFINE_BOOL(mk9_cheat_coins, false, "MK9", "Cheat, offline only: 999,999 coins for the Krypt, always");
REXCVAR_DEFINE_BOOL(mk9_cheat_time, false, "MK9", "Cheat, offline only: the rounds have no time limit");
REXCVAR_DEFINE_BOOL(mk9_cheat_health, false, "MK9", "Cheat, offline only: player 1 loses no health");
REXCVAR_DEFINE_BOOL(mk9_cheat_meter, false, "MK9", "Cheat, offline only: player 1's super meter is always full");
REXCVAR_DEFINE_BOOL(mk9_cheat_krypt, false, "MK9", "(tests) as the menu's button: everything in the Krypt bought");

namespace mk9::cheats {
namespace {

constexpr uint32_t kProgress = 0x833D1C48, kProgressSize = 4452, kSlots = 4;
constexpr uint32_t kCoins = 324, kItems = 344, kItemCount = 500;
constexpr uint32_t kCoinsHeld = 999999;
constexpr uint32_t kSaveProgress = 0x82521EB0;
constexpr uint32_t kManagerState = 0x83394B28;  // the saves' manager: 1 idle (mk9_profile_prompt.cpp)

constexpr uint32_t kInfo = 0x833C6C54, kFlags = kInfo + 16, kSeconds = kInfo + 32976;
constexpr uint32_t kNoTimeLimit = 0x8000;
constexpr uint32_t kMeter = kInfo + 0xE1C, kFighter = kInfo + 0xDF4, kPartner = kInfo + 0xE00, kHealth = 0x78C0;
constexpr uint32_t kOne = 0x3F800000;  // 1.0f

std::atomic<bool> g_asked{false}, g_unlocked{false};  // the whole Krypt: asked for, and bought
bool g_time_ours = false;  // the round's flag is this file's (game thread)

uint32_t Ld32(const uint8_t* base, uint32_t a) {
  uint32_t v;
  std::memcpy(&v, base + a, 4);
  return __builtin_bswap32(v);
}
void St32(uint8_t* base, uint32_t a, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(base + a, &v, 4);
  rex::memory::MarkStoreCardsAt(base, a, 4);
}
float LdFloat(const uint8_t* base, uint32_t a) {
  const uint32_t v = Ld32(base, a);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}

bool Loaded(const uint8_t* base, uint32_t record) {
  return Ld32(base, record) != 0 && Ld32(base, record + 4) == 0x4D4B3950;  // "MK9P"
}

// Before the first cheat that stays in the player's progress: its save copied beside it, once.
void KeepProgress() {
  namespace fs = std::filesystem;
  static bool done = false;
  if (done) return;
  done = true;
  std::error_code ec;
  const fs::path root = REX_KERNEL_STATE()->emulator()->user_data_root(), kept = root / "antes_de_los_trucos";
  if (root.empty() || fs::exists(kept, ec)) return;
  for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
    const fs::path save = it->path() / "575207FD" / "00000001" / "MK9PSET" / "MK9PSET";
    std::error_code one;
    if (!fs::is_regular_file(save, one)) continue;
    fs::create_directories(kept / it->path().filename(), one);
    fs::copy_file(save, kept / it->path().filename() / "MK9PSET", one);
    REXLOG_INFO("[cheats] the progress before them kept in {}{}", rex::path_to_utf8(kept), one ? ": " + one.message() : "");
  }
}

void Progress(const PPCContext& ctx, uint8_t* base) {
  const bool coins = REXCVAR_GET(mk9_cheat_coins);
  static bool asked = false;
  if (REXCVAR_GET(mk9_cheat_krypt) && !asked) asked = true, UnlockKrypt();
  static bool save = false;
  bool any = false, all = true;
  for (uint32_t slot = 0; slot < kSlots; ++slot) {
    const uint32_t record = kProgress + slot * kProgressSize;
    if (!Loaded(base, record)) continue;
    any = true;
    if (coins && Ld32(base, record + kCoins) < kCoinsHeld) {
      KeepProgress();
      St32(base, record + kCoins, kCoinsHeld);
    }
    for (uint32_t i = 0; i < kItemCount && all; ++i) all = (base[record + kItems + i / 8] >> (i % 8) & 1) != 0;
  }
  if (!any) return;
  if (g_asked.exchange(false) && !all) {
    KeepProgress();
    for (uint32_t slot = 0; slot < kSlots; ++slot) {
      const uint32_t record = kProgress + slot * kProgressSize;
      if (!Loaded(base, record)) continue;
      for (uint32_t i = 0; i < kItemCount; ++i) base[record + kItems + i / 8] |= uint8_t(1u << (i % 8));
      rex::memory::MarkStoreCardsAt(base, record + kItems, (kItemCount + 7) / 8);
    }
    REXLOG_INFO("[cheats] everything in the Krypt bought");
    all = save = true;
  }
  g_unlocked = all;
  if (save && fight_state::State(base) == fight_state::kStateMainMenu && Ld32(base, kManagerState) == 1) {
    save = false;
    guest_call::Caller call(ctx, base);
    call.Call(kSaveProgress, {0, 0});
    REXLOG_INFO("[cheats] the progress saved");
  }
}

void Fight(uint8_t* base) {
  const bool playing = fight_state::State(base) == fight_state::kStatePlay;
  const bool time = REXCVAR_GET(mk9_cheat_time);
  if (playing && time && Ld32(base, kSeconds) != 0) {  // (0: the game's own round with no limit)
    if (const uint32_t flags = Ld32(base, kFlags); !(flags & kNoTimeLimit)) St32(base, kFlags, flags | kNoTimeLimit);
    g_time_ours = true;
  } else if (g_time_ours) {
    g_time_ours = false;
    St32(base, kFlags, Ld32(base, kFlags) & ~kNoTimeLimit);
  }
  if (!playing) return;
  if (REXCVAR_GET(mk9_cheat_meter) && LdFloat(base, kMeter) < 1.0f) St32(base, kMeter, kOne);
  if (REXCVAR_GET(mk9_cheat_health) && fight_state::Health(base, 0) >= 0.0f) {
    for (const uint32_t at : {kFighter, kPartner}) {
      const uint32_t object = Ld32(base, at);
      if (object < 0x40000000u || object >= 0xA0000000u) continue;
      auto* heap = rex::system::kernel_memory()->LookupHeap(object + kHealth);
      if (!heap || heap->QueryRangeAccess(object + kHealth, object + kHealth + 3) != rex::memory::PageAccess::kReadWrite) continue;
      const float health = LdFloat(base, object + kHealth);
      if (health > 0.0f && health < 1.0f) St32(base, object + kHealth, kOne);
    }
  }
}

}  // namespace

void OnFrame(const PPCContext& ctx, uint8_t* base) {
  if (netplay::SessionGame()) return;
  Progress(ctx, base);
  Fight(base);
}

void UnlockKrypt() { g_asked = true; }

Krypt KryptState() { return g_unlocked ? Krypt::kUnlocked : g_asked ? Krypt::kAsked : Krypt::kLocked; }

}  // namespace mk9::cheats
