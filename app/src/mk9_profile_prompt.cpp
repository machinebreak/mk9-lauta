// mk9-nx (2026-11-08): a player with no gamer profile that drives a menu (player 2's controller choosing ONE VS ONE in
// the 2 PLAYERS menu, the online session's guest) gets the game's question at once: "continue without saving".
//
// MK9's profile and storage manager keeps its state at 0x83394B28 (1 = nothing going on) and its object at 0x834261C8.
// When a controller whose user is not signed in drives a menu (sub_829D6A40 makes it the active one, and the settings'
// saves do the same), sub_829D62E8(user) asks that user ProfilePromptTitle / ContinueWithoutGamerProfile with the
// buttons SignIntoProfile_option and ContWithOutSaving_option (XenonSaveMsgs, built by sub_82AA4720): state 2, and a
// thread pool task (sub_82AA5850) shows XamShowMessageBoxUI and waits for its overlapped. The manager's tick
// (sub_829D7748, state 2) then reads the button: 0 = sign in (state 3, the sign-in UI); 1 = continue without saving:
// the user's flag at object+3156+56*user = 1 (+3152 = 0), state 1, [0x834261A0] = 0, object+3124 &= ~0x200. The menus
// wait for state 1 meanwhile (native 8246edd0, sub_829D5B70: the dragon spinning in a corner).
//
// On PC only user 0 has a profile (the SDK signs in one), so the second answer is the only one that works, and the
// question is the SDK's ImGui popup: two games in an online session would each see it end at its own time, or never
// (nobody answers a popup on a game in the background). Here the answer is given on the game thread, with no
// dialog, as the tick gives it: the same frame on both machines. The original runs when it would not ask anyway (the
// game's own online or Practice's recorder installed: [0x8342D01C]; [0x83424840] set).

#include <string>
#include <cstdlib>
#include <cstdint>
#include <cstring>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

#include "mk9_profile_prompt.h"
#include "online/netplay.h"

REXCVAR_DEFINE_BOOL(mk9_profile_prompt_auto, true, "MK9",
                    "A player with no gamer profile (every controller but the first, the online guest) continues "
                    "without saving at once instead of getting the game's sign-in question");
// mk9-lauta (2026-11-15): read by mk9_app.h (OnPostInitLogging), which sets the SDK's xam_signin_every_user from it.
REXCVAR_DEFINE_BOOL(mk9_profile_every_controller, true, "MK9",
                    "Every controller plays with this PC's profile: the game asks none to sign in and saves to it "
                    "whichever controller plays (not in an online session's game; false: only the first, as before 1.2)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace {

constexpr uint32_t kState = 0x83394B28;    // the manager's state (1 = idle, 2 = asking)
constexpr uint32_t kObject = 0x834261C8;   // the manager's object
constexpr uint32_t kRequest = 0x834261A0;  // the state a request waits for (cleared when it is reached)
constexpr uint32_t kRecorder = 0x8342D01C;  // the capture interface's object (the game's own online, Practice)
constexpr uint32_t kQuiet = 0x83424840;     // set: no question asked either

uint32_t Ld32(uint8_t* base, uint32_t a) {
  uint32_t v;
  std::memcpy(&v, base + a, 4);
  return __builtin_bswap32(v);
}

// As a guest store: its page's store card marked (rex/system/xmemory.h: the cards are at the guest window's base; the
// rollback's timeline and Renut go by them).
void St32(uint8_t* base, uint32_t a, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(base + a, &v, 4);
  rex::memory::MarkStoreCardsAt(base, a, 4);
}

}  // namespace

namespace {
bool g_answered = false;  // the question was answered here during the call (game thread)
}  // namespace

extern "C" REX_FUNC(__imp__sub_829D62E8);
REX_HOOK_RAW(sub_829D62E8) {
  const uint32_t user = ctx.r3.u32;
  // mk9-lauta (2026-11-18, issue #17): in an online session's game (a player's, a spectator's, a replay's) user 0 too:
  // its profile is not read there (OnFrame below), and a player saving the controller's settings mid-session asked
  // every machine "sign in / continue without saving" in the SDK's popup, each answered at its own time (or never, on
  // a spectator's game): the games went apart and the spectator's ended. Every game answers it alike there.
  const bool session = mk9::netplay::SessionGame();
  if (!REXCVAR_GET(mk9_profile_prompt_auto) || (user == 0 && !session) || user > 3 || Ld32(base, kRecorder) != 0 ||
      Ld32(base, kQuiet) != 0) {
    __imp__sub_829D62E8(ctx, base);
    return;
  }
  St32(base, kObject + 3156 + 56 * user, 1);
  St32(base, kObject + 3152 + 56 * user, 0);
  St32(base, kState, 1);
  St32(base, kRequest, 0);
  St32(base, kObject + 3124, Ld32(base, kObject + 3124) & ~0x200u);
  ctx.r3.u64 = 0;  // state 1: nothing to wait for
  g_answered = true;
  static uint32_t logged = 0;
  if (!(logged & (1u << user))) {
    logged |= 1u << user;
    REXLOG_INFO("[profile] user {} has no gamer profile: continues without saving (no sign-in question)", user);
  }
}

// mk9-lauta (2026-12-09): the settings' save (sub_829D6D38(user, ...): OPCIONES > MANDO's "Guardar configuración")
// queues the save (state 10), and when the user's profile record is empty (a second player: its profile is never
// read) asks the sign-in question (sub_829D62E8) and then, the manager's awaited state still clear, makes it 16: on
// the console the question's answer clears it again a few frames later (the manager's tick, state 2). Answered here
// at once, the 16 came after the answer and stayed: the menu waited with the dragon spinning for good (a player's
// report: the second player's buttons). Answered here, the save's wait goes with the answer, as there; the buttons
// apply, unsaved, as for a player who continues without saving.
// sub_824C0DF0(?, user) (the profile's save: the button setup's) does the same through sub_829D5968(16).
namespace {
void ClearSaveWait(uint8_t* base) {
  if (g_answered && Ld32(base, kRequest) == 16) {
    St32(base, kRequest, 0);
    REXLOG_INFO("[profile] a player with no profile saved its settings: continued without saving (the wait cleared)");
  }
  g_answered = false;
}
}  // namespace

extern "C" REX_FUNC(__imp__sub_829D6D38);
REX_HOOK_RAW(sub_829D6D38) {
  g_answered = false;
  __imp__sub_829D6D38(ctx, base);
  ClearSaveWait(base);
}

extern "C" REX_FUNC(__imp__sub_824C0DF0);
REX_HOOK_RAW(sub_824C0DF0) {
  g_answered = false;
  __imp__sub_824C0DF0(ctx, base);
  ClearSaveWait(base);
}

// mk9-lauta (2026-11-18, issue #14): saving the options (OPCIONES > AUDIO / VIDEO and the like) asked player one to
// sign in or to continue without saving, or (where the SDK's popup does not show) left the menus waiting with the
// dragon spinning in a corner. The save asks sub_824C0730(user): the first word of the player's profile record
// (0x833D1C48 + slot * 4452, the player's MK9PSET as it was read, sub_82522138; slot: the controller's +4,
// sub_829D88B0), and it was 0: the game had never read the profile's save. Its profile manager reads it when it hears
// XN_SYS_SIGNINCHANGED, and the SDK sends that only to the game's first notification listener, at its creation
// (KernelState::RegisterNotifyListener), not to the manager's. Here it goes out once, when the game first reaches its
// main menu: the manager reads MK9PSET (the player's saved options and buttons apply, as on the console) and the
// options save (MK9GSET) without a question. Not in an online session's game, whose profile stays as the session
// needs it on every machine.
REXCVAR_DEFINE_BOOL(mk9_profile_load_at_menu, true, "MK9",
                    "The game reads player one's profile save once it reaches the main menu (the sign-in notification "
                    "its profile manager waits for): saved options apply and the options save without a question")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mk9::profile {

void OnFrame(uint8_t* base) {
  // (diagnostic: the manager's state, its request and its queue, whenever they change)
  if (static const bool trace = std::getenv("MK9_TEST_PROFILE_TRACE") != nullptr; trace) {
    static uint32_t last[4] = {~0u, ~0u, ~0u, ~0u};
    const uint32_t queue = Ld32(base, 0x83426F20);
    const uint32_t now[4] = {Ld32(base, kState), Ld32(base, kRequest), Ld32(base, 0x83426F24),
                             queue ? Ld32(base, queue) : 0};
    if (std::memcmp(now, last, sizeof(now)) != 0) {
      std::memcpy(last, now, sizeof(now));
      std::string items;
      for (uint32_t i = 0; i < now[2] && i < 6 && queue; ++i) {
        items += fmt::format(" [{:X} {:X} {:X} {:X}]", Ld32(base, queue + 16 * i), Ld32(base, queue + 16 * i + 4),
                             Ld32(base, queue + 16 * i + 8), Ld32(base, queue + 16 * i + 12));
      }
      REXLOG_INFO("[profile] manager state {} request {} queue {}:{}", now[0], now[1], now[2], items);
    }
  }
  static bool done = !REXCVAR_GET(mk9_profile_load_at_menu);
  if (done || mk9::netplay::SessionGame() || mk9::netplay::GameState() != 3) return;  // GS_MAINMENU
  done = true;
  (void)base;
  REXLOG_INFO("[profile] the main menu: player one's profile signed in for the game (XN_SYS_SIGNINCHANGED), its "
              "saves read");
  REX_KERNEL_STATE()->BroadcastNotification(0x0000000A, 1);
}

}  // namespace mk9::profile
