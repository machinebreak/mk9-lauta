// mk9-lauta (2026-12-23): the release check as an option (mk9_release_check.h).
//
// WHAT THE GAME DOES
//   Standing, walking, crouching: once a frame sub_823D3720 gives each fighter their moves, first the special ones
//   (sub_823D2A60: the fighter's list, +29988, +30188 of them, each with its button at +116, its directions at +120, the
//   frames they may take at +80 and, at +124, whether letting the button go counts), then the attacks. A special move
//   asks its player's object (the fighter's +30264) whether the button was pressed this frame (its table's +28,
//   sub_82A06A80); if not and its +124 allows it, whether it was let go (+44, sub_82A07B38); then for the directions
//   (sub_82A04AB8).
//   In a string or a cancel the fighters' scripts ask (native 824881b8, sub_82A0C9C0: player, button, whether letting go
//   counts, the directions...): the presses of the last frames, then the releases.
//   Nearly every special move of the game has the +124 on, and nothing in its options turns it off.

#include "mk9_release_check.h"

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc.h>

#include "mk9_input_test.h"
#include "online/netplay.h"

namespace mk9::online {
uint64_t CurrentFrame();  // mk9_capture.cpp
}

REXCVAR_DEFINE_BOOL(mk9_release_check, true, "MK9",
                    "The game also tries a special move when its button is let go (its own release check). false: only "
                    "when it is pressed. Online each player's own, when both games have this option");

extern "C" REX_FUNC(__imp__sub_82A0C9C0);
extern "C" REX_FUNC(__imp__sub_823D2A60);
extern "C" REX_FUNC(__imp__sub_82A07B38);

namespace mk9::release_check {
namespace {

// A bit of X_INPUT_GAMEPAD's buttons no controller has (0x0400 is the guide button's).
constexpr uint8_t kOffHigh = 0x08;  // 0x0800, in the first byte of the two
constexpr uint32_t kPads = 0x83426F70, kPadSize = 1540;       // the game's pad objects (sub_829D5230)
constexpr uint32_t kRawPads = 0x8342536C, kRawPadSize = 260;  // each user's XINPUT_STATE as read: packet, then the pad
constexpr uint32_t kPadOfPlayer = 2880, kPlayerOfFighter = 30264;

uint32_t Load32(const uint8_t* base, uint32_t address) {
  const uint8_t* p = base + address;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

// The XInput user whose buttons this player goes by, -1 for none (a computer's fighter).
int UserOf(const uint8_t* base, uint32_t player) {
  if (player < 0x10000 || player >= 0xE0000000u) return -1;
  const uint32_t pad = Load32(base, player + kPadOfPlayer);
  if (pad < kPads || pad >= kPads + 4 * kPadSize || (pad - kPads) % kPadSize) return -1;
  return int((pad - kPads) / kPadSize);
}

bool OffFor(const uint8_t* base, int user) {
  if (user < 0) return false;
  // a session (a spectator and a replay too): what that player's pad says this frame
  if (netplay::SessionGame()) return (base[kRawPads + 4 + uint32_t(user) * kRawPadSize] & kOffHigh) != 0;
  return !On();
}

// The game thread's: the special moves being gone over are of a player without it; what the last one came out by.
bool g_off = false;
bool g_let_go = false;

}  // namespace

bool On() { return REXCVAR_GET(mk9_release_check); }

void Mark(uint8_t* gamepad) {
  if (On()) gamepad[0] &= uint8_t(~kOffHigh);
  else gamepad[0] |= kOffHigh;
}

}  // namespace mk9::release_check

REX_HOOK_RAW(sub_823D2A60) {
  using namespace mk9::release_check;
  const uint32_t fighter = ctx.r3.u32;
  g_off = OffFor(base, UserOf(base, Load32(base, fighter + kPlayerOfFighter)));
  g_let_go = false;
  __imp__sub_823D2A60(ctx, base);
  g_off = false;
  if (ctx.r3.u32 && mk9::input_test::LoggingMoves()) {
    REXLOG_INFO("[moves] frame {}: fighter {:08X} does a special move, its button {}", mk9::online::CurrentFrame(), fighter,
                g_let_go ? "let go" : "pressed");
  }
}

REX_HOOK_RAW(sub_82A07B38) {
  using namespace mk9::release_check;
  if (g_off) {
    ctx.r3.u64 = 0;
    return;
  }
  __imp__sub_82A07B38(ctx, base);
  g_let_go = ctx.r3.u32 != 0;
}

REX_HOOK_RAW(sub_82A0C9C0) {
  using namespace mk9::release_check;
  if (ctx.r5.u32 && OffFor(base, UserOf(base, ctx.r3.u32))) ctx.r5.u64 = 0;
  __imp__sub_82A0C9C0(ctx, base);
}
