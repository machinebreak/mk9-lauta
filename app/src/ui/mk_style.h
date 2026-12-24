// mk9-lauta (2026-12-22): the overlay in the game's style (F1, F2, the notices): its colours, its lettering's inks and
// the widgets drawn with its art (mk_art.h). Sizes are in units: one pixel at 1080 lines, times the menus' size (F2,
// options_ui::UiScale). UI thread, inside an overlay frame.

#pragma once

#include <functional>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

#include "imgui.h"

#include "ui/mk_art.h"

namespace mk9::ui {

float Units();                // pixels a unit
inline float U(float units) { return units * Units(); }
// While one lives a unit is this many pixels (a piece drawn to the game's frame instead of the menus' size).
class UnitScope {
 public:
  explicit UnitScope(float units);
  ~UnitScope();
  UnitScope(const UnitScope&) = delete;
  UnitScope& operator=(const UnitScope&) = delete;

 private:
  float before_;
};

namespace color {
constexpr ImU32 kText = IM_COL32(241, 233, 221, 255);
constexpr ImU32 kMuted = IM_COL32(186, 170, 154, 255);
constexpr ImU32 kFaint = IM_COL32(134, 118, 106, 255);
constexpr ImU32 kGold = IM_COL32(244, 199, 108, 255);
constexpr ImU32 kGoldDim = IM_COL32(158, 113, 54, 255);
constexpr ImU32 kEmber = IM_COL32(240, 122, 44, 255);   // the selection's orange
constexpr ImU32 kBlood = IM_COL32(150, 24, 12, 255);
constexpr ImU32 kGood = IM_COL32(136, 214, 92, 255);    // the life bars' green
constexpr ImU32 kWarn = IM_COL32(246, 186, 72, 255);
constexpr ImU32 kBad = IM_COL32(240, 92, 72, 255);
constexpr ImU32 kPanel = IM_COL32(14, 8, 7, 216);
constexpr ImU32 kPanelDeep = IM_COL32(8, 4, 4, 236);
}  // namespace color
ImU32 Fade(ImU32 color, float alpha);
Ink Fade(Ink ink, float alpha);
ImU32 Blend(ImU32 a, ImU32 b, float t);

// The inks of the game's menus: a screen's title (white to yellow in a red line), a menu item at rest, under the
// cursor and chosen (dark red in a gold line, its light behind it), a panel's heading, a button's words, a prompt's.
extern const Ink kInkTitle, kInkItem, kInkItemHot, kInkItemChosen, kInkHeading, kInkButton, kInkPrompt, kInkGood,
    kInkBad, kInkFaint;

// Upper case, the accented letters too (UTF-8).
std::string Upper(std::string_view text);
// A line of the game's lettering (as given: Upper first for the menus' look), or of the overlay's title font where the
// game's lacks a letter or has not been read. cap: the capitals' height in pixels.
float WordsWidth(std::string_view text, float cap, const Ink& ink);
float Words(ImDrawList* list, const ImVec2& pos, std::string_view text, float cap, const Ink& ink);

// Plain text of the overlay's fonts, one line. size in pixels. fit: cut with an ellipsis at this width (0: whole).
enum class Face { kRegular, kStrong, kCondensed };
float TextWidth(Face face, float size, std::string_view text);
float Text(ImDrawList* list, Face face, float size, const ImVec2& pos, ImU32 color, std::string_view text,
           float fit = 0.0f, bool shadow = false);
// Several lines in a width, drawn or only measured (list null): their height.
float Paragraph(ImDrawList* list, Face face, float size, const ImVec2& pos, float width, ImU32 color,
                std::string_view text);

// The lines a text breaks into in a width (its own line ends kept).
std::vector<std::string> Lines(Face face, float size, std::string_view text, float width);

// The ImGui style everything here is drawn over (inputs, popups, tables, scrollbars).
void ApplyStyle();
// The bold and the title font of a window with an ImGui context of its own, before the overlay's (mk9_small_window.h);
// null: the overlay's again.
void UseFonts(ImFont* strong, ImFont* condensed);

// --- frames -----------------------------------------------------------------------------------------------------------

// The ladder's gold frame around a box (keys at the corners, black to red inside).
void OrnateFrame(ImDrawList* list, const ImVec2& a, const ImVec2& b, float alpha = 1.0f, bool filled = true);
// How far in from its edges the frame's inside begins.
ImVec2 FrameInset();
// A panel: dark, a thin gold line above that fades at the ends, keys at the upper corners.
void Panel(ImDrawList* list, const ImVec2& a, const ImVec2& b, bool corners = true);
// A section's heading with a gold line after it to `width`. Its height.
float Heading(const char* text, float width, const char* note = nullptr);
void GoldRule(ImDrawList* list, const ImVec2& a, float width, float alpha = 1.0f);

// --- controls (ImGui items: the mouse, a finger, the keyboard and the controller) ---------------------------------------

enum class ButtonKind { kNormal, kPrimary, kDanger, kQuiet };
bool Button(const char* id, const char* label, const ImVec2& size, ButtonKind kind = ButtonKind::kNormal,
            bool enabled = true);
// The width a button needs for its label.
float ButtonWidth(const char* label, float height, ButtonKind kind = ButtonKind::kNormal);
// The side menu's item: the game's lettering, the diamond and the light when chosen; dot: a mark at its end.
bool MenuItem(const char* id, const char* label, bool chosen, float width, float height, bool dot = false);
// Tabs in a row; the chosen one's index in *current. True when it changed.
bool Tabs(const char* id, const std::vector<std::string>& labels, int* current, float width);
// The options' rows: a value between two arrows (left / right change it, a press goes to the next). True: changed.
// ends: at the first and the last value left and right go on to the control beside it (controls in a row) instead of
// around.
bool Selector(const char* id, const std::vector<std::string>& values, int* current, const ImVec2& size, bool ends = false);
bool Switch(const char* id, bool* on, const ImVec2& size, bool ends = false);
// A percentage between lo and hi, in steps: a track with its knob, dragged or pressed anywhere, and the value at its
// right (left / right change it too). True when it changed; *done: when it was let go, or changed by a button.
bool Slider(const char* id, int* value, int lo, int hi, int step, const ImVec2& size, bool* done);
// A text field of the overlay's style (height 0: its own, 38 units).
bool Field(const char* id, const char* hint, char* buffer, size_t size, float width, ImGuiInputTextFlags flags = 0,
           float height = 0);

// The last item is under the mouse or has the controller's focus.
bool ItemLit();
// An invisible button the arrows and the d-pad reach too: ImGui's own is the mouse's alone unless it is told. The
// menus' controls are made of it. True when pressed.
bool Pressable(const char* id, const ImVec2& size);
// The arrows or a controller move a focus that shows (not the mouse).
bool NavInUse();
// The focus goes to the next control drawn: a page just entered. Held: not to these (a list before the page's own
// control).
void FocusNext(bool on = true);
bool FocusWaits();  // asked, and no control has taken it yet
void HoldFocus(bool on);
// The arrows or the d-pad asked for something at the left of the focus and this frame drew nothing there (at the
// window's end, before ImGui::End).
bool NothingAtLeft();

// --- small pieces -------------------------------------------------------------------------------------------------------

// Four bars, 1 to 4 lit (0: none known).
void Signal(ImDrawList* list, const ImVec2& pos, float height, int quality);
float SignalWidth(float height);
// A label in a small box ("2 CONTRA 2"). Its width.
float Tag(ImDrawList* list, const ImVec2& pos, float height, std::string_view text, ImU32 color, bool filled = false);
float TagWidth(float height, std::string_view text);
// A prompt: a controller's button (or a key when the last thing used was the keyboard) and what it does. Its width;
// list null: only measured. pads: the buttons pressed together.
float Prompt(ImDrawList* list, const ImVec2& pos, float height, std::initializer_list<Art> pads, const char* key,
             const char* label, float alpha = 1.0f);
inline float Prompt(ImDrawList* list, const ImVec2& pos, float height, Art pad, const char* key, const char* label) {
  return Prompt(list, pos, height, {pad}, key, label);
}
// A keyboard's key as a prompt shows it, and a controller's button (0 with no art of it). Their width; list null: only
// measured.
float KeyCap(ImDrawList* list, const ImVec2& pos, float height, const char* key, float alpha = 1.0f);
float PadButton(ImDrawList* list, const ImVec2& pos, float height, Art pad, float alpha = 1.0f);
// The last input came from a controller (the prompts show its buttons).
bool PadInUse();
// The dragon medal with its comet, turning ("working on it").
void Working(ImDrawList* list, const ImVec2& center, float size);

// How far something has gone (0-1), as the game's bars: slanted at its end.
void Progress(ImDrawList* list, const ImVec2& a, const ImVec2& b, float done);

// --- windows ----------------------------------------------------------------------------------------------------------------

// The game behind a whole-screen menu, darkened: nearly out at the left, under the pages; a glow from below and blood
// in the corner, as in the game's own menus.
void Backdrop(ImDrawList* list, const ImVec2& size, bool blood);
// Everything the current window and its children drew so far, faded as one.
void FadeWindow(float alpha);

// A box of the game's frame in the middle of the screen, over everything, for a question or an end: the rest darkened
// and out of the mouse's reach. Its corners (the content goes FrameInset() in and then some). End after, always.
bool BeginBox(const char* id, const ImVec2& size, bool focus, ImVec2* a, ImVec2* b);
void EndBox();

// A notice out of a fight (a new version, a graphics API swapped): a panel at the right of the screen, under the
// player's card of the game's menu, one under another; between the touch controls at the top on a phone. Its title in
// the game's lettering (note: small beside it), and the cursor where its content goes. End after when it returned true.
bool BeginNotice(const char* id, const char* title, const char* note, float height, float alpha = 1.0f);
void EndNotice();
// Its content's width and the padding around it; the height its title takes.
float NoticeWidth();
float NoticeTitle();
float NoticePadding();
// Where this frame's notices begin (what is above them says so before they are drawn); and whether one is up.
void NoticesFrom(float y);
bool NoticeUp();
// The place of the menu's player card, on a screen of this size (the game's own menu shows it there too): min, max.
void CardPlace(const ImVec2& size, ImVec2* a, ImVec2* b);
// A phone or a small window: the narrow layouts.
bool NarrowScreen(const ImVec2& size);
// mk9-lauta (2026-12-23): how far from the screen's left and right edges to begin: what is given, or more where a phone's
// camera is.
void ScreenEdges(const ImVec2& size, float* left, float* right);

// --- over a fight ---------------------------------------------------------------------------------------------------------

// A point of the game's frame in the window (0-1 across and down); of the whole window before the first present. Near an
// edge (a tenth) it stays inside the window, as far from its edge as from the frame's.
ImVec2 InFrame(float u, float v);
// A dark strip that fades at both ends, under a line over the game.
void Strip(ImDrawList* list, const ImVec2& a, const ImVec2& b, float alpha = 1.0f);
// A shade under a line at the screen's side: whole from that side to `whole` pixels in, then it dies away.
void Shade(ImDrawList* list, const ImVec2& a, const ImVec2& b, bool from_left, float whole, float alpha = 1.0f);

// A line over the game made of pieces: each one's width and what draws it at a place (the line's left and top).
struct Bit {
  float width;
  std::function<void(ImDrawList*, float x, float y)> draw;
};
Bit TextBit(std::string_view text, ImU32 color, float size, float height, Face face = Face::kStrong);
Bit WordsBit(std::string_view text, const Ink& ink, float cap, float height);
Bit PromptBit(std::initializer_list<Art> pads, const char* key, const char* label, float size, float height, float alpha = 1.0f);
// The line on its strip, centered at x (or ending there: right).
void DrawLine(ImDrawList* list, float x, float y, float height, const std::vector<Bit>& bits, bool right = false,
              float alpha = 1.0f, float gap = 0.0f);

}  // namespace mk9::ui
