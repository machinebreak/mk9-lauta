// mk9-lauta (2026-12-22): how the game ended the last time, where the system keeps it (Android 11 and later: a crash, a
// freeze it ended, the memory running out, the player closing it). A log stops short in all of them alike, and the
// testers' said "it closes" and no more. Each end goes into this start's log ("[exit]"), what Android kept of a crash
// or a freeze (its stacks) into logs/ for "MK9 logs", and a close nobody asked for is told at the game's title, with a
// button that sends the logs (ui/notices.h).

#pragma once

#include <string>

namespace mk9::last_exit {

// Once, at the start: asked on a thread of its own. Nothing on the other systems.
void Start();

// What the player is told of the last end; "" for one they asked for, or none.
std::string Text();

}  // namespace mk9::last_exit
