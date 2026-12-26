// mk9-lauta (2026-11-11, PLAN-0.4 B2): the frames a rollback runs again, without their scene drawn (experiment, off
// unless mk9_hidden_frames_draw = false).
//
// A hidden frame (sa2_renut_pacing.h FrameHidden: a rollback's frame run again, a spectator or a replay catching up)
// still drew its scene: UE3's render thread walked it whole and Renut threw the draws away at the end (online the
// render thread worked 5-6.5 ms a frame against 2.5 offline, baseline-0.3.0.md). FViewport::Draw is sub_828BBEC0: it
// enqueues BeginDrawingCommand (vtable 0x82133B90, its DescribeCommand sub_828A9170 says "BeginDrawingCommand"), calls
// the viewport client's Draw (vtable +12: the scene and the HUD), and enqueues EndDrawingCommand (vtable 0x82133BCC
// here, or 0x82133B9C in sub_828BB750, which it calls: the Present, the Swap hook that counts g_mk9_game_frames).
// UGameEngine's redraws call it (sub_82869CA0, sub_82869E20; sub_82875358 jumps to it). Here a hidden frame does not
// call it: no scene, no HUD, no Present (the frame counters of the Swap do not count it; they skipped hidden frames
// already: CountForDisplay, AfterSwap).
//
// What must stay is what the game's logic does: the primitives' updates are enqueued by their components' ticks, not by
// the draw. What could depend on the draw (a HUD that draws a random number, a skeleton updated only when rendered
// recently) shows in the SyncTest, which compares a frame's first run (drawn) with its runs again (hidden): the
// game's checks, the sync hash and the fighters' whole blocks (fight_state.h SyncTestFighters).
//
// Measured (2026-11-11, SyncTest 4700,12,6, 325 rollbacks of 6 frames each way, [frame]'s hidden share, B1): a frame
// run again took 1.85 ms of game work and 1.39 ms of boundary after it (p99 3.56: the render thread's walk of its
// scene, flushed), 3.24 ms; undrawn 1.76 + 0.44 (p99 0.80), 2.20 ms. The SyncTest: 0 frames differed either way; of
// the fighters' blocks only the actor's +0xac (the time it was last drawn: the first run drew, the run again did not)
// and render feedback the draw already left apart (+0xc8, +0x1b4); drawn, the runs again also had actor words at
// +0x2c0-0x2dc and +0x580-0x59c otherwise (the render thread writing them at its own time), undrawn none. Only for a
// rollback's frames: see Rerun.

#include <atomic>
#include <cstdint>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include "online/hidden_draw.h"
#include "online/netplay.h"
#include "renut_engine/gpu/sa2_renut_pacing.h"

REXCVAR_DEFINE_BOOL(mk9_hidden_frames_draw, false, "MK9 Online",
                    "A rollback's frames run again (a player's, the SyncTest's) still draw their scene (UE3's render "
                    "thread walks it; Renut throws it away). false (the default since mk9-lauta 0.6.0, after a hunt with "
                    "lag and Kratos' SyncTest: 0 frames apart, no broken frame): their 3D scene is left out (PLAN-0.4 "
                    "B2: 3.2 -> 2.2 ms a frame run again; 1.4.2: the rest of the viewport, the HUD, still drawn); a "
                    "spectator's frames always draw");

namespace {

std::atomic<uint64_t> g_skipped{0};

// A rollback's frames run again: a player's (netplay) or the SyncTest's. A spectator or a replay catching up runs
// hidden for many seconds at a time, and what the game does with "last drawn long ago" (a skeleton updated only while
// rendered...) is not what the players' machines did: it keeps drawing.
bool Rerun() {
  if (!sa2::renut::FrameHidden()) return false;
  return !mk9::netplay::SessionGame() || mk9::netplay::LocalPlayer() >= 0;
}

}  // namespace

// mk9-lauta (2026-11-18, 1.4.2): the health bar online. 0.6.0 left a rollback's frames run again without FViewport::Draw
// at all, and with it went the HUD's draw (the viewport client's Draw: the scene, then the HUD), where the fight's HUD
// moves its animations: the health bars' fill, the red of the damage taken draining. A rollback puts the HUD's memory
// back to the frame it goes back to, like the rest, and the frames run again never moved it on: every rollback set the
// bars' animations back by its frames (SyncTest 4400,8,6 in a fight against the CPU, the bars filling at its start: 7
// frames on, 6 back, every 8). Online, after a hit, the bar went back up for a moment, flickered, or took longer to go
// down. Now those frames draw the viewport again, the HUD included, and only the 3D scene is left out:
// BeginRenderingViewFamily (sub_8284E880, the FDrawSceneCommand's maker, vtable 0x8211D330), the render thread's walk
// that 0.6.0 saved.
std::atomic<bool> g_scene_off{false};  // inside a rollback's frame's FViewport::Draw (game thread)

// mk9-lauta (2026-12-23, issue #34): the HUD's portraits and bars flickering online. What the HUD draws goes into sets
// that two lists of the render thread hold (sub_8258A1A0 and sub_8258A1E0, commands made at each flush of a canvas: 66
// places each, at 0x833EDD10 and 0x833EDC08), and the scene's command draws both and empties them once its 3D scene is
// done (sub_8284E450: sub_826009F0, sub_825B2958). Without that command a rollback's frames left their sets there, and
// the next frame shown drew them all: the HUD as many times over as frames had run again (SyncTest 3100,8,6: 182 draws
// where 26 go, each rollback). An opaque pixel does not show it; the portraits' soft edges and the bars' translucent
// background did, darker for one frame. So those frames now empty the lists where their scene's command would have.
// It is also why the lists grew past their end online and broke the memory after them (mk9_cleanup_guard.cpp, 1.4.8).
namespace {

constexpr uint32_t kThreadedRendering = 0x8341C208;  // 0: the render commands run at once, on the caller's thread
constexpr uint32_t kSecondQueueOn = 0x8341C200;      // which of the two queues commands go to
constexpr uint32_t kQueue = 0x8341E4E0, kSecondQueue = 0x8341E4FC;  // FRingBuffer: +8 where it is written, +16 busy
constexpr uint32_t kAddSetVtable = 0x8206B548;  // the command that adds a set to the second list (work: sub_8258A1E0)
constexpr uint32_t kEmptyLists = 0xFFFFFFFF;    // no set: this command empties both

uint32_t Load32(const uint8_t* base, uint32_t a) {
  return __builtin_bswap32(*reinterpret_cast<const uint32_t*>(base + a));
}
void Store32(uint8_t* base, uint32_t a, uint32_t v) { *reinterpret_cast<uint32_t*>(base + a) = __builtin_bswap32(v); }

}  // namespace

extern "C" REX_FUNC(__imp__sub_825B2958);  // empties one of the lists (0, 1), its sets freed
extern "C" REX_FUNC(sub_82360D20);  // FRingBuffer::FAllocationContext(out, queue, bytes): waits for room (mk9_ring_wait.cpp)

static void EmptyLists(PPCContext& ctx, uint8_t* base) {
  ctx.r3.u64 = 0;
  __imp__sub_825B2958(ctx, base);
  ctx.r3.u64 = 1;
  __imp__sub_825B2958(ctx, base);
}

// As the game enqueues any render command (sub_825B2718).
static void EnqueueEmptyLists(PPCContext& ctx, uint8_t* base) {
  if (!Load32(base, kThreadedRendering)) {
    EmptyLists(ctx, base);
    return;
  }
  const uint32_t queue = Load32(base, kSecondQueueOn) ? kSecondQueue : kQueue;
  const uint32_t sp = ctx.r1.u32, out = sp - 64;  // queue, place, size
  ctx.r1.u64 = sp - 128;
  ctx.r3.u64 = out;
  ctx.r4.u64 = queue;
  ctx.r5.u64 = 8;
  sub_82360D20(ctx, base);
  ctx.r1.u64 = sp;
  const uint32_t place = Load32(base, out + 4);
  if (!place) return;
  Store32(base, place + 4, kEmptyLists);
  Store32(base, place, kAddSetVtable);
  std::atomic_thread_fence(std::memory_order_acq_rel);
  Store32(base, queue + 8, Load32(base, queue + 8) + Load32(base, out + 8));
  Store32(base, queue + 16, 0);
}

// (the hook of sub_8258A1E0 is in mk9_cleanup_guard.cpp, which watches the same lists)
bool mk9::hidden_draw::RunEmptyLists(PPCContext& ctx, uint8_t* base) {
  if (Load32(base, ctx.r3.u32 + 4) != kEmptyLists) return false;
  EmptyLists(ctx, base);
  ctx.r3.u64 = 8;  // the command's size
  return true;
}

extern "C" REX_FUNC(__imp__sub_828BBEC0);
REX_HOOK_RAW(sub_828BBEC0) {
  if (!REXCVAR_GET(mk9_hidden_frames_draw) && Rerun()) {
    const uint64_t n = g_skipped.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n == 1 || n % 3600 == 0) {
      REXLOG_INFO("[draw] {} hidden frames drawn without their 3D scene (the HUD's animations go on)", n);
    }
    g_scene_off.store(true, std::memory_order_relaxed);
    __imp__sub_828BBEC0(ctx, base);
    g_scene_off.store(false, std::memory_order_relaxed);
    return;
  }
  __imp__sub_828BBEC0(ctx, base);
}

extern "C" REX_FUNC(__imp__sub_8284E880);
REX_HOOK_RAW(sub_8284E880) {  // BeginRenderingViewFamily(canvas, view family)
  if (g_scene_off.load(std::memory_order_relaxed)) {
    EnqueueEmptyLists(ctx, base);
    return;
  }
  __imp__sub_8284E880(ctx, base);
}
