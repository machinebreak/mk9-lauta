// mk9-lauta (2026-11-13): the crash log's part that waits for the runtime (mk9_crash_log.cpp).
#pragma once

#include <string>

namespace mk9::crash_log {

// Once the runtime is set up (Mk9App::OnPostSetup). Linux: the last handler in the SDK's fault chain (after its guest
// memory's, which it installs while the runtime is set up): a fault nobody takes is logged with the thread's stack
// (logs/crash_<date>.txt) and ends the process, as Windows' minidump filter does, instead of faulting again forever.
// Windows: nothing (its handlers are in place before main).
void AfterRuntime();

#if defined(_WIN32) || defined(__ANDROID__)
// mk9-lauta (2026-12-11): logs\hang_<date>.dmp, a minidump of every thread while the game goes on (a hang's evidence,
// mk9_hang_watch.cpp). False when it could not be written; path: where (UTF-8).
// mk9-lauta (2026-12-25): on Android logs/hang_<date>.txt, every thread's stack as text (module and offset of each frame,
// for llvm-symbolizer). One in two minutes at most: a freeze is seen by more than one watch.
bool WriteHangDump(std::string* path);
#endif

}  // namespace mk9::crash_log
