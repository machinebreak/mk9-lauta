// The overlay's screens drawn without the game (tools/ui_preview): each scene is a state of the real screens' code with
// made up players, rooms and matches. See preview.cpp.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

struct ImFont;
namespace renut::gpu::overlay {
class Dialog;
}

namespace preview {

// Set by the command line, read by the mocks.
struct Options {
  std::string scene;
  float scale = 1.0f;        // options_ui::UiScale
  int width = 1920, height = 1080;
  int frames = 24;           // drawn before the picture (the animations settle)
  int pace_ms = 0;           // slept after each one
  std::string game_root;
  std::string language = "5";  // the game's code: 5 Spanish, 1 English, 9 Portuguese
};
extern Options g_options;
extern ImFont* g_title_font;
extern ImFont* g_strong_font;

// The screens installed (renut::gpu::overlay::AddDialog), in their order.
std::vector<renut::gpu::overlay::Dialog*>& Dialogs();

using Scene = std::function<void()>;  // one overlay frame
std::map<std::string, Scene>& Scenes();
struct Add {
  Add(const char* name, Scene scene) { Scenes()[name] = std::move(scene); }
};

}  // namespace preview
