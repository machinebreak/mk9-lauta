// mk9-lauta (2026-12-23): the game out of a phone's screen: the home button, another app, a call, the screen off.
//
// It went on there: as much of the processor as in front, and its sound over whatever the player had gone to. Now it
// waits. In a fight the game's own pause menu opens first, as on the console when the controller goes off, and that is
// what the player comes back to.
//
// What others or the player count on does not wait: a room (its code is sent through another app, so its host is out of
// the screen when the rival comes in), an online fight (in silence, drawing one frame a second: sa2_renut_pacing.cpp),
// the installation's copy, the downloads before the game. Android stops the threads of an app a few seconds after it
// leaves the screen, unless a notification says what it goes on with (AwayService.java); another one says who came into
// the room and that the fight starts.
//
// On a PC nothing of this happens (mk9_test_away tests the wait there).
#pragma once

#include <cstdint>
#include <functional>
#include <string>

struct PPCContext;

namespace mk9::background {

// The window's thread, with SDL's events on; again is harmless.
void Install();
// The frame's start (game thread, before anything of it): out of the screen the game stops here until it is back.
void OnFrame(PPCContext& ctx, uint8_t* base);
// The game is out of the screen now (any thread).
bool Away();
// ... and the game stopped, all of its threads.
bool Holding();

// Something that goes on out of the screen, while this lives (any thread): the notification's title, and its text, asked
// about once a second (empty: it is done).
class Work {
 public:
  Work(std::string title, std::function<std::string()> text);
  ~Work();
  Work(const Work&) = delete;
  Work& operator=(const Work&) = delete;
};

// News for the player out of the screen: a notification with a sound (any thread; in the screen, nothing).
void Tell(const std::string& title, const std::string& text);
// The player made or went into a room: the first time, Android asks whether the game may show notifications.
void EnteredRoom();
#if defined(__ANDROID__)
// The game was told to start again (session.cpp; room: for a fight of the room with this code), which ends this
// process. Android does that only with the game in front: a player who left in that very moment is told, and the game
// waits here for them.
[[noreturn]] void StartsAgain(const std::string& room);
#endif

}  // namespace mk9::background
