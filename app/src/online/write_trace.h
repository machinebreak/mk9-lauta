// MK9 online: who writes a guest page (a diagnostic of the timeline's store cards, snapshot.h). The pages given are
// made read-only in the host; the first write to one faults, a vectored exception handler logs the writing host
// thread and its call stack (offsets in the executable: tools/online/stacks_report.py's symbolizer names them, and
// write_trace lines are what tools/online/write_report.py reads), and the page is writable again until Rearm.
// Windows only.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace mk9::write_trace {

// Watches these guest pages (page numbers: address >> 12). base: the guest window.
void Watch(uint8_t* base, const std::vector<uint32_t>& pages);
// Makes the watched pages read-only again (game thread, a frame's start).
void Rearm();
// Stops watching (everything writable again).
void Stop();

// mk9-lauta (2026-12-15): guest bytes [lo, hi) watched for good: every write into them is logged with its writer (host
// thread, stack) and the word it left; other writes to their pages go on (single-stepped with the page writable). Both
// views of the XEX's memory are watched (0x8xxxxxxx and its 0x9xxxxxxx alias). Windows only.
void WatchRange(uint8_t* base, uint32_t lo, uint32_t hi);
// The watched pages' protection now and the writes caught (a diagnostic line).
std::string RangeState();

}  // namespace mk9::write_trace
