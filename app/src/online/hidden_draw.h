// mk9-lauta (2026-12-23, issue #34): a rollback's frames run again leave their 3D scene out (hidden_draw.cpp), and with it
// the command that draws and empties the render thread's two lists of what the HUD drew. A command of theirs, in the
// same place, empties them.

#pragma once

#include <cstdint>

struct PPCContext;

namespace mk9::hidden_draw {

// The render thread, at a command that adds to the second list (sub_8258A1E0, r3: the command): if it is the one a
// rollback's frame put there, both lists are emptied, r3 is its size, and true: it is done.
bool RunEmptyLists(PPCContext& ctx, uint8_t* base);

}  // namespace mk9::hidden_draw
