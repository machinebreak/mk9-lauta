// mk9-lauta (2026-12-23): Android's performance hints (mk9_frame_hint.cpp). Nothing on the PC.

#pragma once

#include <string>

namespace mk9::frame_hint {

// The threads a frame goes through, one after the other: the game's own, the one that makes its Direct3D calls and
// the renderer's.
enum class Stage { kGame, kDirect3D, kRender };

#if defined(__ANDROID__)
// Each of the three, once a frame: the caller is that one.
void ThisThread(Stage stage);
// The Direct3D thread, at each of the game's frames (not those a rollback runs again): Android learns how long the
// one of the three that worked the most did, or the GPU, or the whole frame when it comes late.
void Frame();
// The render thread: what the GPU worked for a frame.
void Gpu(double ms);
// The Direct3D thread: what each took of the processor a frame since the last call, and where it ran, for the log.
std::string TakeSummary();
#else
inline void ThisThread(Stage) {}
inline void Frame() {}
inline void Gpu(double) {}
#endif

}  // namespace mk9::frame_hint
