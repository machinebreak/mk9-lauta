#pragma once
// mk9-lauta (2026-12-25): a phone's start, watched.
//
// What a phone's graphics driver does with this renderer is only known by running it, and one that fails ends the game
// without a word: the reports of the first betas were all "it goes black and closes". So the game keeps a page of memory
// shared with a file of its own folder ("start_guard") that says at every moment how far this run got, the graphics
// settings it uses and the pipelines its driver is making. What a process that dies leaves there is read twice:
//   - by StartActivity, the screen below the game's: it says that the game closed by itself and opens it again;
//   - by the next start: after a failure of the graphics it goes on with other settings of the GPU's list (another
//     driver, a more careful way to draw), and stays on the first ones that work.
// The options of F2 > Gráficos come before the driver (2026-12-26, issue #50: an option the phone's GPU could not do closed
// the game on every start, and its menus, where it is taken back, never came): the page keeps the ones this phone has
// drawn with, and a start that fails with others puts those back.
// Nothing here on a PC (mk9_renderer_start.h has the PC's).

#include <cstdint>
#include <string>
#include <vector>

namespace mk9::start_guard {

#if defined(__ANDROID__)
// The start of the process, once its log is open: what the last run left, and this run's settings chosen by it.
void Started();
// Right before the renderer makes its device: those settings, over the player's for this run (not saved).
void BeforeDevice();
// The phone's GPU and its own driver's version, before any device (mk9_hardware.cpp): another driver starts over, and a
// GPU whose driver is known not to draw this renderer starts from the way that does.
void Found(const std::string& gpu, uint32_t driver);
// The device is made. addresses: whether it reads by address.
void DeviceReady(bool addresses);
// A frame went to the screen (the render thread); game: with the game's picture in it.
void Presented(bool game);
// The game's picture, looked at once a second: black or not, with this many draws in the frame.
void Looked(bool black, uint32_t draws);
// Whether to go on looking at it.
bool Looks();
// The process is about to end because it was asked to.
void EndedWell();
// This process is the GPU's test (renut_engine/gpu/render/gpu_self_test.h), which a driver may end as it will: the game's
// starts learn nothing from it, and StartActivity opens it again until it says it has ended (EndedWell).
void Testing();
// From the handler of a fault: the thread that had it.
void Crashed();
// The driver lost the device: the game starts again by itself with other settings.
void DeviceLost();
// No driver of this phone can draw the game with these settings: true, the game starts again with other ones.
bool TryOthers(const std::string& why);
// A pipeline being made, for as long as this lives. allowed: false when the driver died making it before (it is left
// out, and its draws with it).
class Making {
 public:
  explicit Making(uint64_t pipeline);
  ~Making();
  bool allowed() const { return allowed_; }

 private:
  int slot_ = -1;
  bool allowed_ = true;
};
// How many have been begun: a phone that makes a stage's, for seconds without a frame, has not stopped (the watches').
uint32_t PipelinesMade();
// The game has used a processor's core in the last second, or read a good deal of its files: without a frame it is
// loading, which a slow phone may do for a minute as it starts, and not stopped by its driver.
bool Working();
// How much to save of the phone's memory, which ran out before: 0 (nothing), 1, 2.
int MemorySaving();
// Something to tell the player over the game ("" when not).
std::string Notice();
// The ways to use this GPU: mk9_graphics_config's values and their names (options_ui.cpp), and the one in use.
std::vector<std::pair<std::string, std::string>> Ways();
std::string Way();
#else
inline void Started() {}
inline void BeforeDevice() {}
inline void Found(const std::string&, uint32_t) {}
inline void DeviceReady(bool) {}
inline void Presented(bool) {}
inline void Looked(bool, uint32_t) {}
inline bool Looks() { return false; }
inline void EndedWell() {}
inline void Testing() {}
inline void Crashed() {}
inline void DeviceLost() {}
inline bool TryOthers(const std::string&) { return false; }
struct Making {
  explicit Making(uint64_t) {}
  bool allowed() const { return true; }
};
inline uint32_t PipelinesMade() { return 0; }
inline bool Working() { return false; }
inline int MemorySaving() { return 0; }
inline std::string Notice() { return {}; }
inline std::vector<std::pair<std::string, std::string>> Ways() { return {}; }
inline std::string Way() { return {}; }
#endif

}  // namespace mk9::start_guard
