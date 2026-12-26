// mk9-lauta (2026-12-23): a phone's screens before the game: the installer (mk9_installer.cpp) and what downloads at the
// start (mk9_fetch_window.cpp), in the menus' style. They are drawn in the small window (mk9_small_window.h), before the
// overlay is there and the game's art read: the style's own shapes, Barlow and the release's logo.

#pragma once

#include <cstdint>
#include <string>

#include "imgui.h"

namespace mk9::ui {

// The screen they are drawn on: its density (1: 160 dots an inch) and what its cutout takes of each edge, in pixels
// (x left, y top, z right, w bottom).
struct StartScreen {
  float density = 1.0f;
  ImVec4 cut{0, 0, 0, 0};
};

struct Installing {
  // the phone, looked at before anything is copied
  std::string gpu;           // its name; empty: Vulkan gave none
  bool gpu_cannot = false;   // it lacks what the renderer cannot do without (mk9_hardware.h)
  uint64_t memory = 0;       // bytes; 0: not known
  uint64_t free = 0, needed = 0;
  bool free_known = false;
  // the copy
  bool running = false, finished = false;
  uint64_t done = 0, total = 0;  // bytes; total 0: the image is being read
  std::string status;            // the file being copied, or why it stopped
  // mk9-lauta (2026-12-26): the game is there already, and what is looked at is whether it is whole (mk9_installer.h
  // Repair): asks for the image, which has what is missing; or each file is being looked at, or copied
  enum class Repair { kNo, kAsks, kLooks, kCopies } repair = Repair::kNo;
  std::string wrong;  // what is missing or damaged, as a sentence
};
enum class InstallPress { kNone, kChoose, kLeave, kCancel, kAnyway };
// The installer. ask_first: the phone cannot run the game, and the player has not said to install it anyway. (kAnyway of
// a repair: to play with the files there are.)
InstallPress DrawInstalling(const Installing& s, bool ask_first, const StartScreen& screen);

// A download the start waits for.
struct Downloading {
  std::string heading, text;
  std::string amount;   // "41 de 96 MB"
  std::string closing;  // what closing the game now does
  float progress = 0.0f;
};
void DrawDownloading(const Downloading& s, const StartScreen& screen);

}  // namespace mk9::ui
