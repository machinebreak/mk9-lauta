// mk9-lauta: the overlay windows (F1, F2) with a controller, and what the game gets while one is open.
//
// The controllers' state is read once a game frame, at the frame's start (the gamepad read's hook, before the game
// reads its pads), past the input system's active callback, and handed to the overlay's ImGui as gamepad keys:
// A chooses, B goes back (and closes the window when nothing is active), the d-pad or the left stick move, LB / RB
// change tabs. Back + Start opens or closes the options (F2), Back + Y the online screens (F1). While an overlay window
// is open the game gets no input (the input system's active callback says no: neutral pads, also in an online
// session), so navigating a window never moves the fighter; the frames of those combos are kept from the game too.
// The window's close (its X, Alt+F4) asks first.

#pragma once

#include <cstdint>

namespace rex::input {
class InputSystem;
}

namespace mk9::overlay_input {

// Once, after the SDK's setup (Mk9App::OnPostSetup): the active callback, the overlay's gamepad and its close.
void Install(rex::input::InputSystem* input);

// The frame's start (game thread, before the game reads its pads): the controllers' state for the overlay.
void OnFrame();
// mk9-lauta (2026-12-24, issue #22): the keys a player fights with drive the windows too, as the controller's buttons
// they are (mk9_menu_player_keys): whether the last thing the overlay's gamepad did came from them.
bool FromKeys();

// The overlay's windows (UI thread, each overlay frame): open or not.
enum Window { kOptions = 0, kOnline = 1, kConfirm = 2, kWizard = 3 };  // kWizard: first_run_ui.h
void SetOpen(Window window, bool open);
// mk9-lauta (2026-11-11): some overlay window is open (any thread).
bool AnyOpen();
// One of them.
bool IsOpen(Window window);

// The combos, as the overlay's ImGui sees the controller (UI thread, inside a dialog's Draw).
bool ToggleOptionsPressed();  // Back + Start, or both players' START (mk9_menu_two_starts)
bool ToggleOnlinePressed();   // Back + Y
// mk9-lauta (2026-11-18): the opponent's recording in Practice (mk9_practice_record.h): Back + LB, Back + RB, Back + X.
bool PracticeRecordPressed();
bool PracticePlayPressed();
bool PracticeLoopPressed();
// A Practice fight's frame (game thread): those combos' frames are kept from the game too (RB and LB are its throw and
// its tag).
void SetPracticeCombos(bool on);
// mk9-lauta (2026-12-22): a session's quick phrases (online_hud.h): BACK with the d-pad is the overlay's, not the fight's.
void SetChatCombos(bool on);
// LB / RB in a window: -1, +1 or 0.
int TabStep();
// B with nothing active in a focused window: close it.
bool ClosePressed();
// mk9-lauta (2026-11-11, F2): right after a scrolling region begins (a child window, a table with ScrollY, a window),
// LT / RT scroll it a page up / down (held: again and again), while its window has the focus.
void PageScroll();

}  // namespace mk9::overlay_input
