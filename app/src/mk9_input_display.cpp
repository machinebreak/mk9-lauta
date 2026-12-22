// mk9-lauta (2026-11-11, PLAN-0.4 H2): the inputs on screen in a fight (mk9_input_display.h).

#include "mk9_input_display.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <mutex>
#include <vector>

#include "imgui.h"

#include <rex/cvar.h>

#include "mk9_overlay_input.h"
#include "mk9_touch.h"
#include "online/fight_state.h"
#include "online/netplay.h"
#include "renut_engine/gpu/overlay/overlay_ui.h"
#include "renut_engine/gpu/sa2_renut_pacing.h"
#include "ui/mk_art.h"
#include "ui/mk_style.h"

REXCVAR_DEFINE_BOOL(mk9_input_display, false, "MK9",
                    "The inputs on screen in a fight (directions and buttons as the game got them, with the frames "
                    "each was held): to practise combos");

namespace mk9::input_display {
namespace {

// a user's XINPUT_STATE as XInputGetState gave it (16 bytes, big-endian: the packet number, then the X_INPUT_GAMEPAD).
// Not the processed block (0x00FF0001, 12 bytes): the game lays its buttons out its own way there (a test fight's
// face buttons came out as trigger values).
constexpr uint32_t kRawState = 0x00FF0002;
constexpr uint32_t kGamepadOffset = 4;
constexpr int kStatePlay = 8;                   // GS_PLAY (fight_state.h State)
constexpr int kModePractice = 2;                // fight_state::Mode
constexpr size_t kRows = 12;

// The buttons shown, in this order (an X_INPUT_GAMEPAD bit, or the triggers past 30 of 255).
enum Button : uint16_t {
  kA = 1 << 0, kB = 1 << 1, kX = 1 << 2, kY = 1 << 3, kLB = 1 << 4, kRB = 1 << 5, kLT = 1 << 6, kRT = 1 << 7,
};

struct Entry {
  uint8_t dir = 5;      // numpad notation from the player's screen: 8 up, 2 down, 4 left, 6 right, 5 none
  uint16_t buttons = 0;
  uint32_t frames = 1;  // held so long (live frames)
};

std::mutex g_mutex;
std::deque<Entry> g_history;  // the newest first
bool g_in_fight = false, g_practice = false;

uint16_t Be16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }

// The pad of a frame as the display shows it.
Entry Read(const uint8_t* pad) {
  const uint16_t bits = Be16(pad);
  const uint8_t lt = pad[2], rt = pad[3];
  const int16_t lx = int16_t(Be16(pad + 4)), ly = int16_t(Be16(pad + 6));
  constexpr int kStick = 16384;  // half way: what the fights take as a direction
  const bool up = (bits & 0x0001) || ly > kStick;
  const bool down = (bits & 0x0002) || ly < -kStick;
  const bool left = (bits & 0x0004) || lx < -kStick;
  const bool right = (bits & 0x0008) || lx > kStick;
  Entry e;
  e.dir = uint8_t(5 + (up ? 3 : 0) - (down ? 3 : 0) - (left ? 1 : 0) + (right ? 1 : 0));
  e.buttons = uint16_t((bits & 0x1000 ? kA : 0) | (bits & 0x2000 ? kB : 0) | (bits & 0x4000 ? kX : 0) |
                       (bits & 0x8000 ? kY : 0) | (bits & 0x0100 ? kLB : 0) | (bits & 0x0200 ? kRB : 0) |
                       (lt > 30 ? kLT : 0) | (rt > 30 ? kRT : 0));
  return e;
}

// A direction (numpad notation) as the game's own arrow, turned; 5: a dot.
void DrawArrow(ImDrawList* list, const ImVec2& c, float s, uint8_t dir, float alpha) {
  if (dir == 5) {
    list->AddCircleFilled(c, s * 0.11f, ui::Fade(IM_COL32(186, 170, 154, 255), alpha));
    return;
  }
  // numpad: 1-3 the bottom row (down), 7-9 the top one (up): -1, 0, 1 with y up
  const float dx = float((dir - 1) % 3) - 1.0f, dy = float((dir - 1) / 3) - 1.0f;
  if (ui::DrawTurned(list, ui::Art::kPadUp, c, ImVec2(s * 0.92f, s), std::atan2(dx, dy), ui::Fade(IM_COL32_WHITE, alpha))) return;
  const float len = std::sqrt(dx * dx + dy * dy);
  const ImVec2 d(dx / len, -dy / len);  // screen: y down
  const ImVec2 n(-d.y, d.x);
  const float r = s * 0.40f;
  const ImU32 color = ui::Fade(ui::color::kGold, alpha);
  const ImVec2 neck(c.x + d.x * r * 0.05f, c.y + d.y * r * 0.05f);
  list->AddLine(ImVec2(c.x - d.x * r, c.y - d.y * r), neck, color, s * 0.16f);
  list->AddTriangleFilled(ImVec2(c.x + d.x * r, c.y + d.y * r), ImVec2(neck.x + n.x * r * 0.62f, neck.y + n.y * r * 0.62f),
                          ImVec2(neck.x - n.x * r * 0.62f, neck.y - n.y * r * 0.62f), color);
}

// A button: a round medal with a gold rim in its Xbox colour (1 to 4), or a small plate (the others). Its width.
float DrawButton(ImDrawList* list, const ImVec2& at, float s, const char* label, ImU32 fill, bool round, float alpha) {
  const float size = std::round(s * (round ? 0.80f : 0.68f)), text = ui::TextWidth(ui::Face::kCondensed, size, label);
  const float w = round ? s : std::round(text + s * 0.50f), t = std::max(1.0f, std::round(s / 18.0f));
  const ImU32 rim = ui::Fade(IM_COL32(226, 182, 104, 255), alpha), dark = ui::Fade(IM_COL32(14, 7, 6, 235), alpha);
  if (round) {
    const ImVec2 c(at.x + s * 0.5f, at.y + s * 0.5f);
    list->AddCircleFilled(c, s * 0.5f, dark);
    list->AddCircleFilled(c, s * 0.5f - t, ui::Fade(ui::Blend(fill, IM_COL32(0, 0, 0, 255), 0.35f), alpha));
    list->AddCircleFilled(ImVec2(c.x, c.y - s * 0.07f), s * 0.36f, ui::Fade(fill, alpha));
    list->AddCircle(c, s * 0.5f - t * 0.5f, rim, 0, t);
  } else {
    const ImVec2 a(at.x, at.y + s * 0.09f), b(at.x + w, at.y + s * 0.91f);
    const ImU32 top = ui::Fade(IM_COL32(84, 72, 64, 245), alpha), low = ui::Fade(IM_COL32(38, 30, 27, 245), alpha);
    list->AddRectFilledMultiColor(a, b, top, top, low, low);
    list->AddRect(a, b, rim, 0, 0, t);
  }
  ui::Text(list, ui::Face::kCondensed, size, ImVec2(at.x + (w - text) * 0.5f, at.y + (s - size * 1.2f) * 0.5f),
           ui::Fade(IM_COL32(255, 248, 236, 255), alpha), label, 0, true);
  return w;
}

// mk9-lauta (2026-12-22): a column at the left with no box: the newest on top, each one dimmer than the one over it. In
// Practice it ends above the game's own list of commands, in a session above the messages, on a phone above the stick.
class InputDisplay : public renut::gpu::overlay::Dialog {
 public:
  void Draw() override {
    if (!REXCVAR_GET(mk9_input_display)) return;
    std::vector<Entry> rows;
    bool practice = false;
    {
      std::lock_guard lock(g_mutex);
      if (!g_in_fight) return;
      rows.assign(g_history.begin(), g_history.end());
      practice = g_practice;
    }
    if (rows.empty() || fight_state::Paused() || overlay_input::AnyOpen()) return;
    using namespace ui;
    ImDrawList* list = ImGui::GetBackgroundDrawList();
    const float row = std::round(U(29.0f)), s = std::round(U(25.0f)), number = U(15.0f), digits = std::round(U(32.0f));
    // below the game's combo counter ("3 GOLPES", top left)
    const ImVec2 top = InFrame(0.010f, 0.320f);
    const float bottom = InFrame(0.0f, touch::Visible() ? (netplay::SessionGame() ? 0.45f : 0.60f) : practice ? 0.575f : netplay::SessionGame() ? 0.70f : 0.82f).y;
    const size_t most = size_t(std::max(1.0f, std::floor((bottom - top.y) / row)));
    if (rows.size() > most) rows.resize(most);
    static const struct {
      uint16_t bit;
      const char* label;
      ImU32 fill;
      bool round;
    } kButtons[] = {
        // MK's own notation with the default buttons (the game's OPCIONES > MANDO; the keyboard follows them): 1 front
        // punch (X), 2 back punch (Y), 3 front kick (A), 4 back kick (B), in those buttons' colours; BL block (RT),
        // TH throw (RB), SS switch stance (LT), TAG (LB)
        {kX, "1", IM_COL32(52, 112, 214, 255), true},   {kY, "2", IM_COL32(214, 164, 22, 255), true},
        {kA, "3", IM_COL32(66, 158, 52, 255), true},    {kB, "4", IM_COL32(206, 48, 36, 255), true},
        {kRT, "BL", 0, false}, {kRB, "TH", 0, false}, {kLT, "SS", 0, false}, {kLB, "TAG", 0, false},
    };
    // one shade under the column, as wide as what it has now
    float widest = 0.0f;
    for (const Entry& e : rows) {
      float width = digits + U(8.0f) + s + U(7.0f);
      for (const auto& b : kButtons) {
        if (e.buttons & b.bit) width += (b.round ? s : std::round(TextWidth(Face::kCondensed, std::round(s * 0.68f), b.label) + s * 0.50f)) + U(4.0f);
      }
      widest = std::max(widest, width);
    }
    widest_ = widest > widest_ ? widest : std::max(widest, widest_ - ImGui::GetIO().DeltaTime * U(60.0f));
    const float side = InFrame(0.0f, 0.0f).x;
    float y = std::round(top.y);
    for (size_t i = 0; i < rows.size(); ++i, y += row) {
      const Entry& e = rows[i];
      const float alpha = i == 0 ? 1.0f : std::max(0.52f, 0.90f - float(i) * 0.05f);
      Shade(list, ImVec2(side, y), ImVec2(top.x + widest_ + U(56.0f), y + row), true, top.x - side + widest_ * 0.80f,
            i == 0 ? 1.0f : std::max(0.45f, 0.88f - float(i) * 0.05f));
      if (i == 0) list->AddRectFilled(ImVec2(side, y), ImVec2(side + std::max(2.0f, U(3.0f)), y + row), color::kEmber);
      char frames[8];
      std::snprintf(frames, sizeof(frames), "%u", std::min<uint32_t>(e.frames, 999));
      const float h = row;
      Text(list, Face::kStrong, number, ImVec2(top.x + digits - TextWidth(Face::kStrong, number, frames), y + (h - number * 1.24f) * 0.5f),
           Fade(color::kMuted, alpha), frames, 0, true);
      float x = std::round(top.x + digits + U(8.0f));
      DrawArrow(list, ImVec2(x + s * 0.5f, y + h * 0.5f), s, e.dir, alpha);
      x += s + U(7.0f);
      for (const auto& b : kButtons) {
        if (!(e.buttons & b.bit)) continue;
        x += DrawButton(list, ImVec2(x, std::round(y + (h - s) * 0.5f)), s, b.label, b.fill, b.round, alpha) + U(4.0f);
      }
    }
  }

 private:
  float widest_ = 0.0f;
};

}  // namespace

void Install() {
  static std::once_flag once;
  std::call_once(once, [] {
    static InputDisplay display;
    renut::gpu::overlay::AddDialog(&display);
  });
}

void NoteBlock(uint8_t* base, uint32_t tag, uint32_t data, uint32_t size, uint32_t user) {
  // exactly 16 bytes: the same tag also hands over a 20-byte block of each user (01010000 ffffffff 7fff7fff...: not a
  // gamepad), which read as one gave every button held every other frame
  if (tag != kRawState || size != kGamepadOffset + 12 || !data || !REXCVAR_GET(mk9_input_display)) return;
  const int shown = netplay::SessionGame() ? std::max(0, netplay::LocalPlayer()) : 0;
  if (int(user) != shown) return;
  if (sa2::renut::FrameHidden()) return;  // a rollback's frame run again: the live one said it already
  const bool fight = fight_state::State(base) == kStatePlay;
  std::lock_guard lock(g_mutex);
  if (!fight) {
    if (g_in_fight) g_history.clear();
    g_in_fight = false;
    return;
  }
  g_in_fight = true;
  g_practice = !netplay::SessionGame() && fight_state::Mode(base) == kModePractice;
  const Entry e = Read(base + data + kGamepadOffset);
  if (!g_history.empty() && g_history.front().dir == e.dir && g_history.front().buttons == e.buttons) {
    ++g_history.front().frames;
    return;
  }
  g_history.push_front(e);
  if (g_history.size() > kRows) g_history.pop_back();
}

}  // namespace mk9::input_display
