// mk9-lauta (2026-12-16): a diagnostic of the fighters' state hash between a PC and an Android phone (netplay.cpp
// CompareFighters): a fighter's +0x7B08, a float, differed by 1/16 for a few hundred frames in their sessions (lockstep
// too; never between two PCs). Its only writer, sub_823C1898(fighter, r4, r5), stores what sub_82A24070 gives it.
// mk9_trace_7b08 logs each of those writes, with the frame and the inputs, to compare both machines' logs line by line.
// Off, the hook only calls the game's function.

#include <cstdint>
#include <cstring>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

#include "online/netplay.h"

REXCVAR_DEFINE_BOOL(mk9_trace_7b08, false, "MK9",
                    "Diagnostic: logs each write of a fighter's +0x7B08 (sub_823C1898) with its frame and inputs");

namespace {

uint8_t* At(uint8_t* base, uint32_t a) { return base + a + (a >= 0xE0000000u ? 0x1000u : 0u); }

uint32_t Ld32(uint8_t* base, uint32_t a) {
  uint32_t v;
  std::memcpy(&v, At(base, a), 4);
  return __builtin_bswap32(v);
}

float AsFloat(uint32_t bits) {
  float f;
  std::memcpy(&f, &bits, 4);
  return f;
}

}  // namespace

extern "C" REX_FUNC(__imp__sub_823C1898);

REX_HOOK_RAW(sub_823C1898) {
  static const bool trace = REXCVAR_GET(mk9_trace_7b08);
  if (!trace) {
    __imp__sub_823C1898(ctx, base);
    return;
  }
  // the first write: the guest's 64 KB heap mapped (both machines' maps side by side show where they part)
  static bool dumped = false;
  if (!dumped) {
    dumped = true;
    if (auto* heap = REX_KERNEL_MEMORY()->LookupHeap(0x40000000u)) heap->DumpMap();
  }
  const uint32_t fighter = ctx.r3.u32, r4 = ctx.r4.u32, r5 = ctx.r5.u32;
  const uint32_t before = Ld32(base, fighter + 0x7B08);
  uint32_t epoch = 0;
  bool again = false;
  const int64_t frame = mk9::netplay::FrameRunning(&epoch, &again);
  __imp__sub_823C1898(ctx, base);
  const uint32_t after = Ld32(base, fighter + 0x7B08);
  REXLOG_INFO("[7b08] epoch {} frame {}{} fighter {:08X} r4 {:08X} r5 {:08X}: {:08X} ({}) -> {:08X} ({}), returned {:08X}",
              epoch, frame, again ? " (again)" : "", fighter, r4, r5, before, AsFloat(before), after, AsFloat(after),
              ctx.r3.u32);
}
