// MK9 online: where the game's thread makes a NaN (a diagnostic of the play between PCs and phones). An operation
// with no answer (0 x infinity, infinity - infinity, 0 / 0, the root of a negative number) gives a NaN with the sign
// set on x86 and clear on ARM: the only difference left between both for the recompiled game's arithmetic
// (tools/android/fp_check). It matters only if the fight makes one and keeps it where both machines compare, so this
// tells every place that does: the processor traps the operation, a vectored exception handler notes the instruction
// and its call stack (offsets in the executable: tools/online/stacks_report.py's symbolizer names them) and lets it
// run. That part is Windows only. And everywhere: any NaN in what the two machines compare (the fighters' hashed state,
// the game's own checks). Off unless mk9_nan_trace.

#pragma once

#include <cstdint>

struct PPCContext;

namespace mk9::nan_trace {

// Game thread, a frame's start: this thread's operations with no answer trap from here on.
void OnFrame(PPCContext& ctx, uint8_t* base);

// Game thread: big-endian words both machines compare: of a player's block of `kind` from `offset` on
// (fight_state.cpp's kHashed), or the value of a check of the game's (kind 9, its tag as the offset).
void OnCompared(uint32_t player, uint32_t kind, uint32_t offset, const uint8_t* bytes, uint32_t size);

}  // namespace mk9::nan_trace
