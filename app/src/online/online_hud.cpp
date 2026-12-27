// MK9 online: what the online draws over the game (online_hud.h).

#include "online/online_hud.h"

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <deque>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/logging.h>

#include "mk9_controls.h"
#include "mk9_overlay_input.h"
#include "mk9_touch.h"
#include "online/avatars.h"
#include "online/fight_state.h"
#include "online/flags.h"
#include "online/i18n.h"
#include "online/notify.h"
#include "online/online_shared.h"
#include "online/session.h"
#include "online/stats.h"
#include "options_ui.h"
#include "renut_engine/gpu/overlay/overlay_ui.h"
#include "ui/mk_art.h"
#include "ui/mk_style.h"

REXCVAR_DEFINE_STRING(mk9_online_badge, "full", "MK9 Online",
                      "The connection's strip in a session: full (the rival, the bars, the round trip and the delay), "
                      "bars (the bars alone) or off (nothing but its warnings)")
    .allowed({"full", "bars", "off"});
REXCVAR_DEFINE_BOOL(mk9_plates_names, true, "MK9 Online",
                    "Online fights: each player's name and flag under their health bar, and in the character select");
REXCVAR_DEFINE_BOOL(mk9_plates_avatars, true, "MK9 Online",
                    "Online fights: the players' profile pictures beside their names (mk9_plates_names)");
REXCVAR_DEFINE_BOOL(mk9_plates_record, true, "MK9 Online",
                    "Online fights: each player's online wins and losses and winning streak beside the name "
                    "(mk9_plates_names)");
REXCVAR_DEFINE_STRING(mk9_plates_test, "", "MK9 Online",
                      "Tests: the fights' name plates in any fight, as 'name,country,picture hash;name,country,hash'");
// mk9-lauta (2026-12-22): the messages over the game, the key that answers and the notices (F2 > Interfaz)
REXCVAR_DEFINE_STRING(mk9_chat_fight, "all", "MK9 Online",
                      "The room's messages over the game as they come: all (in the fights too), menus (never in a fight) "
                      "or off")
    .allowed({"all", "menus", "off"});
REXCVAR_DEFINE_STRING(mk9_chat_key, "T", "MK9 Online",
                      "The key that opens the field to write to the room without leaving the game (a letter, a digit or "
                      "F3 to F12; empty: none). It does nothing while it is one of the fighter's keys");
REXCVAR_DEFINE_BOOL(mk9_chat_phrases, true, "MK9 Online",
                    "In a session, BACK with the d-pad says one of four quick phrases to the room");
REXCVAR_DEFINE_BOOL(mk9_notice_focus, true, "MK9 Online",
                    "A session's notice that the game's window has not the keyboard (for a few seconds each time)");
REXCVAR_DEFINE_BOOL(mk9_notice_room, true, "MK9 Online",
                    "The room's news over the game (who comes in, who leaves), with its messages");
REXCVAR_DEFINE_STRING(mk9_chat_test, "", "MK9 Online",
                      "Tests: messages shown over any fight as if they had come, 'name: text;name: text'");

namespace mk9::online_hud {
namespace {

using namespace mk9::ui;
using namespace mk9::online_ui;
using Clock = std::chrono::steady_clock;

// Everything here floats: no window of its own keeps the mouse or the controller.
constexpr ImGuiWindowFlags kFloating = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
                                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
                                       ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoBringToFrontOnFocus;

float SecondsSince(Clock::time_point t) { return std::chrono::duration<float>(Clock::now() - t).count(); }

// A match's end: FINISH HIM, the fatality, the winner's pose (in lockstep: out of the fight's rollback, info.in_fight).
bool Ending(const netplay::SessionInfo& info) { return info.active && info.game_state == fight_state::kStateFinish; }
// The fight on the screen, from the fighters' entrances to its very end.
bool Fighting(const netplay::SessionInfo& info) { return info.in_fight || Ending(info); }
// Its scenes, which are left clean: the entrances (until the first round starts) and the match's end.
bool Scene(const netplay::SessionInfo& info) { return Ending(info) || (info.in_fight && !fight_state::RoundStarted()); }

// What was drawn on `list` since its vertex `from`, faded.
void FadeSince(ImDrawList* list, int from, float alpha) {
  for (int i = from; alpha < 1.0f && i < list->VtxBuffer.Size; ++i) list->VtxBuffer[i].col = Fade(list->VtxBuffer[i].col, alpha);
}
// How much of something is seen, a frame after `*shown`: it comes in over a third of a second.
float ComeIn(float* shown) { return *shown = std::min(1.0f, *shown + ImGui::GetIO().DeltaTime / 0.33f); }

// --- the key that writes ------------------------------------------------------------------------------------------------

std::string KeyText() {
  std::string key = REXCVAR_GET(mk9_chat_key);
  while (!key.empty() && key.back() == ' ') key.pop_back();
  for (char& c : key) c = char(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c);
  return key;
}

ImGuiKey KeyOf(const std::string& key) {
  if (key.size() == 1 && key[0] >= 'A' && key[0] <= 'Z') return ImGuiKey(ImGuiKey_A + (key[0] - 'A'));
  if (key.size() == 1 && key[0] >= '0' && key[0] <= '9') return ImGuiKey(ImGuiKey_0 + (key[0] - '0'));
  if (key.size() >= 2 && key[0] == 'F') {
    const int n = std::atoi(key.c_str() + 1);
    if (n >= 3 && n <= 12) return ImGuiKey(ImGuiKey_F1 + n - 1);
  }
  return ImGuiKey_None;
}

// One of the fighter's keys now (the keyboard plays): the chat does not take it from the fight.
bool KeyTaken(const std::string& key) {
  if (rex::cvar::GetFlagByName("mnk_mode") != "true") return false;
  const auto holds = [&](const std::vector<controls::Action>& actions) {
    for (const controls::Action& a : actions) {
      const std::string bind = rex::cvar::GetFlagByName(a.cvar);
      for (size_t at = 0; at <= bind.size();) {
        const size_t end = std::min(bind.find(',', at), bind.size());
        std::string token = bind.substr(at, end - at);
        at = end + 1;
        token.erase(std::remove(token.begin(), token.end(), ' '), token.end());
        for (char& c : token) c = char(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c);
        if (token == key) return true;
      }
    }
    return false;
  };
  return holds(controls::Actions()) ||
         (rex::cvar::GetFlagByName("mnk_second_player") == "true" && holds(controls::SecondPlayerActions()));
}

// --- the messages as they come --------------------------------------------------------------------------------------------

constexpr struct {
  ImGuiKey key;
  Art art;
  const char* text;
} kPhrases[] = {{ImGuiKey_GamepadDpadUp, Art::kPadUp, "¡Buena pelea!"},
                {ImGuiKey_GamepadDpadRight, Art::kPadRight, "¿Otra?"},
                {ImGuiKey_GamepadDpadDown, Art::kPadDown, "Un segundo"},
                {ImGuiKey_GamepadDpadLeft, Art::kPadLeft, "Me tengo que ir"}};

struct Said {
  std::string name, text;
  bool system = false, mine = false;
  Clock::time_point at;
};

class Feed {
 public:
  // The room's lines since the last frame, and the field to answer.
  void Draw(const room::State& room, const netplay::SessionInfo& info, bool menu_open) {
    Take(room, menu_open);
    const bool can = room.phase == room::Phase::kTogether && !menu_open;
    if (!can) writing_ = false;
    const bool fight = room.in_session && Fighting(info);
    const std::string mode = REXCVAR_GET(mk9_chat_fight);
    const bool shown = mode == "all" || (mode == "menus" && !fight);
    if (can) Keys();
    if (menu_open) return;
    // over a fight, at the left above the super meter; else at the top right, clear of the game's own menus
    const bool left = room.in_session || !REXCVAR_GET(mk9_chat_test).empty();
    Lines(left, shown);
    if (writing_) Field(left);
    if (room.in_session && REXCVAR_GET(mk9_chat_phrases)) Phrases(room);
  }

  // The field to write opens (the key, or the touch button).
  void Open() {
    writing_ = focus_ = true;
    text_[0] = '\0';
    ImGui::GetIO().InputQueueCharacters.resize(0);  // the key's own letter does not go into the field
  }

  void Test(const std::string& spec) {
    if (tested_) return;
    tested_ = true;
    for (size_t at = 0; at < spec.size();) {
      const size_t end = std::min(spec.find(';', at), spec.size());
      const std::string part = spec.substr(at, end - at);
      at = end + 1;
      const size_t colon = part.find(": ");
      Said s;
      s.system = colon == std::string::npos;
      s.name = s.system ? std::string() : part.substr(0, colon);
      s.text = s.system ? part : part.substr(colon + 2);
      s.at = Clock::now() + std::chrono::hours(1);  // they stay
      lines_.push_back(std::move(s));
    }
  }

 private:
  static constexpr size_t kMost = 5;

  static float Stays(const Said& s) { return s.system ? 4.5f : 7.0f + 0.05f * float(std::min<size_t>(s.text.size(), 120)); }

  void Take(const room::State& room, bool menu_open) {
    if (room.code != code_) {  // another room: what it had already said is not news
      code_ = room.code;
      seen_ = room.chat.size();
      if (REXCVAR_GET(mk9_chat_test).empty()) lines_.clear();
    }
    if (room.chat.size() < seen_) seen_ = room.chat.size();
    for (; seen_ < room.chat.size(); ++seen_) {
      const room::Line& l = room.chat[seen_];
      if (menu_open) continue;  // read there
      if (l.system ? !REXCVAR_GET(mk9_notice_room) : l.name != room.me && session::IsBlocked(l.name)) continue;
      lines_.push_back({l.name, l.text, l.system, !l.system && l.name == room.me, Clock::now()});
      if (lines_.size() > 24) lines_.pop_front();
    }
    if (menu_open && REXCVAR_GET(mk9_chat_test).empty()) lines_.clear();
  }

  void Keys() {
    if (writing_ || ImGui::GetIO().WantTextInput) return;
    const std::string key = KeyText();
    const ImGuiKey code = KeyOf(key);
    if (code == ImGuiKey_None || !ImGui::IsKeyPressed(code, false) || KeyTaken(key)) return;
    Open();
  }

  // Where the lines go: over a fight they end at the left, above the super meter (on a phone, above the stick), and the
  // field is under them; out of it, and on a phone while it is written (its keyboard takes the screen's lower half),
  // they go down from the top, the field first.
  struct Place {
    ImVec2 at;  // the block's left, and its bottom (up) or its top
    float width;
    bool up, right;  // right: the lines' far side at the right end
  };
  Place Where(bool fight) const {
    const float width = std::min(U(480.0f), ImGui::GetIO().DisplaySize.x * 0.36f);
    const bool touch = touch::Visible();
    if (writing_ && touch) {
      const ImVec2 middle = InFrame(0.5f, 0.150f);
      const float wide = std::min(U(560.0f), ImGui::GetIO().DisplaySize.x * 0.6f);
      return {ImVec2(std::round(middle.x - wide * 0.5f), middle.y), wide, false, false};
    }
    if (fight) return {InFrame(0.022f, touch ? 0.585f : 0.835f), width, true, false};
    const ImVec2 at = InFrame(0.985f, touch ? 0.150f : 0.05f);
    return {ImVec2(at.x - width, at.y), width, false, true};
  }
  static float FieldHeight() { return std::round(U(40.0f)); }
  static float PhrasesHeight() { return touch::Visible() ? std::round(U(40.0f)) : 0.0f; }  // (a finger's, under the field)

  void Lines(bool left, bool shown) {
    // the newest below; while the player writes, the last ones stay whatever their age
    std::vector<std::pair<const Said*, float>> now;
    for (auto it = lines_.rbegin(); it != lines_.rend() && now.size() < kMost; ++it) {
      const float age = SecondsSince(it->at), stays = Stays(*it);
      float alpha = std::clamp((stays - age) / 0.5f, 0.0f, 1.0f) * std::clamp(age / 0.12f + 0.2f, 0.0f, 1.0f);
      if (age < 0) alpha = 1.0f;
      if (writing_) alpha = 1.0f;
      if (alpha > 0) now.push_back({&*it, alpha});
    }
    if (now.empty() || (!shown && !writing_)) return;
    const Place place = Where(left);
    const ImVec2 corner = place.at;
    const float width = place.width;
    ImDrawList* list = ImGui::GetBackgroundDrawList();
    const float size = U(18.0f), gap = U(5.0f), pad = U(12.0f);
    float y = corner.y;
    if (writing_) y += place.up ? -(FieldHeight() + U(8.0f)) : FieldHeight() + PhrasesHeight() + U(8.0f);
    if (writing_ && !place.up && now.size() > 2) now.resize(2);  // (what a phone's keyboard leaves)
    if (!place.up && !writing_) std::reverse(now.begin(), now.end());  // downward from the top
    for (const auto& [s, alpha] : now) {
      const float name = s->system ? 0.0f : TextWidth(Face::kStrong, size, s->name) + U(9.0f);
      const Face face = Face::kStrong;
      const float body = std::min(TextWidth(face, size, s->text), width - pad * 2 - name);
      const float h = Paragraph(nullptr, face, size, ImVec2(), width - pad * 2 - name, 0, s->text) + U(6.0f);
      const float top = place.up ? y - h : y, wide = pad * 2 + name + body;
      const float x = place.right ? corner.x + width - wide : corner.x;
      // a shade behind that dies away toward the middle of the screen
      const ImU32 dark = Fade(IM_COL32(6, 3, 3, 172), alpha), none = Fade(dark, 0);
      if (!place.right) list->AddRectFilledMultiColor(ImVec2(x, top), ImVec2(x + wide * 1.25f, top + h), dark, none, none, dark);
      else list->AddRectFilledMultiColor(ImVec2(x - wide * 0.25f, top), ImVec2(x + wide, top + h), none, dark, dark, none);
      const ImU32 edge = Fade(s->system ? color::kGoldDim : s->mine ? color::kEmber : color::kGold, alpha);
      const float ex = place.right ? x + wide - std::max(2.0f, U(3.0f)) : x;
      list->AddRectFilled(ImVec2(ex, top), ImVec2(ex + std::max(2.0f, U(3.0f)), top + h), edge);
      const ImVec2 at(x + pad, top + U(2.0f));
      const float d = std::max(1.0f, std::round(size / 15.0f));
      if (!s->system) Text(list, Face::kStrong, size, at, Fade(s->mine ? color::kEmber : color::kGold, alpha), s->name, 0, true);
      const ImVec2 text(at.x + name, at.y);
      Paragraph(list, face, size, ImVec2(text.x + d, text.y + d), width - pad * 2 - name, Fade(IM_COL32(0, 0, 0, 210), alpha), s->text);
      Paragraph(list, face, size, text, width - pad * 2 - name, Fade(s->system ? color::kMuted : color::kText, alpha), s->text);
      y = place.up ? top - gap : top + h + gap;
    }
    // the first time someone writes, how to answer
    if (!writing_ && !answered_ && !now.empty() && !touch::Visible()) {
      const std::string key = KeyText();
      const bool from_other = std::any_of(now.begin(), now.end(), [](const auto& n) { return !n.first->system && !n.first->mine; });
      if (from_other && KeyOf(key) != ImGuiKey_None && !KeyTaken(key)) {
        Text(list, Face::kRegular, U(14.0f), ImVec2(corner.x + pad, place.up ? corner.y + U(3.0f) : y),
             Fade(color::kMuted, now.front().second), Tf("{} para responder", key), 0, true);
      }
    }
  }

  // The field to write: Enter sends, Esc leaves it. The keyboard is the field's meanwhile (the overlay keeps the keys
  // from the game); the controllers play on.
  void Field(bool left) {
    const Place place = Where(left);
    const ImVec2 corner = place.at;
    const float width = place.width, h = FieldHeight(), phrases = place.up ? 0.0f : PhrasesHeight();
    ImGui::SetNextWindowPos(ImVec2(corner.x, place.up ? corner.y - h : corner.y), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(width, h + phrases), ImGuiCond_Always);
    if (focus_) ImGui::SetNextWindowFocus();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1, 1));
    const bool shown = ImGui::Begin("##say", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
                                                          ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                                          ImGuiWindowFlags_NoNav);
    ImGui::PopStyleVar(3);
    if (shown) {
      ImGui::GetStyle().FontScaleMain = Units();
      ImDrawList* list = ImGui::GetWindowDrawList();
      const ImVec2 a = ImGui::GetWindowPos(), b(a.x + width, a.y + h);
      list->AddRectFilled(a, b, IM_COL32(12, 6, 5, 232));
      list->AddRect(a, b, color::kGoldDim);
      list->AddRectFilled(a, ImVec2(a.x + std::max(2.0f, U(3.0f)), b.y), color::kEmber);
      const float size = U(15.0f);
      const std::string to = T("Sala");
      const float label = Text(list, Face::kStrong, size, ImVec2(a.x + U(13.0f), a.y + (h - size * 1.25f) * 0.5f), color::kEmber, to);
      ImGui::SetCursorScreenPos(ImVec2(a.x + U(13.0f) + label + U(4.0f), a.y));
      ImGui::SetNextItemWidth(b.x - ImGui::GetCursorScreenPos().x - U(4.0f));
      ImGui::PushStyleColor(ImGuiCol_FrameBg, 0);
      ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, 0);
      ImGui::PushStyleColor(ImGuiCol_FrameBgActive, 0);
      ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
      ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(U(8.0f), (h - ImGui::GetFontSize()) * 0.5f));
      if (focus_) ImGui::SetKeyboardFocusHere();
      const bool enter = ImGui::InputTextWithHint("##text", T(phrases > 0 ? "Escribile a la sala" : "Enter manda, Esc cancela"), text_, sizeof(text_),
                                                  ImGuiInputTextFlags_EnterReturnsTrue);
      const bool active = ImGui::IsItemActive();
      ImGui::PopStyleVar(2);
      ImGui::PopStyleColor(3);
      // a phone: the phrases, one touch each (the field has let go of the keyboard by the time the finger is up)
      bool touched = false;
      if (phrases > 0) {
        const float gap = std::round(U(6.0f)), wide = std::floor((width - gap * 3.0f) / 4.0f);
        for (int i = 0; i < 4; ++i) {
          ImGui::PushID(i);
          ImGui::SetCursorScreenPos(ImVec2(a.x + (wide + gap) * float(i), b.y + gap));
          if (Button("##phrase", T(kPhrases[i].text), ImVec2(wide, phrases - gap))) {
            room::Say(T(kPhrases[i].text));
            answered_ = true;
            writing_ = false;
          }
          touched |= ImGui::IsItemActive() || ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
          ImGui::PopID();
        }
        touched = touched && (ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsMouseReleased(ImGuiMouseButton_Left));
      }
      if (enter) {
        std::string text = text_;
        while (!text.empty() && text.back() == ' ') text.pop_back();
        while (!text.empty() && text.front() == ' ') text.erase(text.begin());
        if (!text.empty()) room::Say(text);
        answered_ = true;
        writing_ = false;
      } else if (!focus_ && !active && !touched) {
        writing_ = false;  // Esc, or a press elsewhere
      }
      if (active) focus_ = false;
    }
    ImGui::End();
  }

  // BACK with the d-pad: a phrase at once, for who plays with a controller. BACK held shows them.
  void Phrases(const room::State& room) {
    const bool held = room.phase == room::Phase::kTogether && ImGui::IsKeyDown(ImGuiKey_GamepadBack);
    if (!held) {
      held_since_ = {};
      return;
    }
    if (held_since_ == Clock::time_point{}) held_since_ = Clock::now();
    for (const auto& p : kPhrases) {
      if (!ImGui::IsKeyPressed(p.key, false) || SecondsSince(said_at_) < 1.2f) continue;  // the lobby's own pace
      said_at_ = Clock::now();
      answered_ = true;
      room::Say(T(p.text));
    }
    if (SecondsSince(held_since_) < 0.30f) return;
    ImDrawList* list = ImGui::GetBackgroundDrawList();
    const float icon = std::round(U(26.0f)), row = icon + U(8.0f), size = U(17.0f);
    const ImVec2 corner = InFrame(0.022f, 0.835f);
    float y = corner.y - row * 4.0f - U(10.0f);
    for (const auto& p : kPhrases) {
      const float wide = icon + U(28.0f) + TextWidth(Face::kStrong, size, T(p.text));
      Shade(list, ImVec2(corner.x, y - U(2.0f)), ImVec2(corner.x + wide + U(60.0f), y + icon + U(2.0f)), true, wide * 0.8f);
      list->AddRectFilled(ImVec2(corner.x, y - U(2.0f)), ImVec2(corner.x + std::max(2.0f, U(3.0f)), y + icon + U(2.0f)), color::kGoldDim);
      ui::Draw(list, p.art, ImVec2(corner.x + U(8.0f), y), ImVec2(corner.x + U(8.0f) + icon, y + icon));
      Text(list, Face::kStrong, size, ImVec2(corner.x + icon + U(20.0f), y + (icon - size * 1.25f) * 0.5f), color::kText, T(p.text), 0, true);
      y += row;
    }
  }

  std::string code_;
  size_t seen_ = 0;
  std::deque<Said> lines_;
  bool writing_ = false, focus_ = false, answered_ = false, tested_ = false;
  char text_[220] = {};
  Clock::time_point held_since_{}, said_at_{};
};
Feed g_feed;

// --- the connection -------------------------------------------------------------------------------------------------------

Bit Flag(const std::string& country, float height) {
  const float h = std::round(height * 0.52f);
  return {std::round(h * 40.0f / 30.0f), [=](ImDrawList* list, float x, float y) {
            flags::DrawAt(list, country, ImVec2(x, y + std::round((height - h) * 0.5f)), h);
          }};
}
Bit Bars(const netplay::SessionInfo& info, float height) {
  const float h = std::round(height * 0.56f);
  const int quality = Quality(info);
  return {SignalWidth(h), [=](ImDrawList* list, float x, float y) {
            Signal(list, ImVec2(x, y + std::round((height - h) * 0.5f)), h, quality);
          }};
}

// The connection's strip: in a fight at the bottom, between the two super meters; in the menus at the top right.
void Badge(const room::State& room, const netplay::SessionInfo& info) {
  // mk9-lauta (2026-11-11, PLAN-0.4 F4): the player's choice: the whole strip, the bars alone, or only its warnings.
  // mk9-lauta (2026-12-22): for the whole session, not the fights alone; and over its scenes, the warnings alone
  static float shown = 0.0f;
  const bool fight = Fighting(info), scene = Scene(info);
  const std::string mode = scene ? std::string("off") : REXCVAR_GET(mk9_online_badge);
  if (scene) shown = 0.0f;
  const bool unstable = info.loss_pct >= 3 || info.jitter_ms >= 30;
  const bool slow_menus = !fight && info.delay >= 8;
  ImDrawList* list = ImGui::GetBackgroundDrawList();
  const float h = std::round(U(26.0f)), size = U(15.5f);
  const ImVec2 at = fight ? InFrame(0.5f, 0.988f) : InFrame(0.99f, 0.022f);
  float y = fight ? at.y - h : at.y;
  const auto row = [&](const std::vector<Bit>& bits) {
    // mk9-lauta (2026-12-27): on a tablet the pause button is in that corner
    float left = 0.0f, x = at.x;
    if (!fight) touch::ClearBand(y, y + h, &left, &x);
    DrawLine(list, x, y, h, bits, !fight);
    y += fight ? -(h + U(2.0f)) : h + U(2.0f);
  };
  if (!info.active) {
    row({TextBit(Tf("Conectando con {}...", Other(room)), color::kWarn, size, h)});
    return;
  }
  std::vector<Bit> bits;
  if (mode == "full") {
    // (mk9-lauta, 2026-11-17: King of the Hill: the rival in the fight now, or this player's place in line)
    std::string who = Other(room), country = room.other_country;
    const int side = info.koth ? LocalSide(info) : 0;
    if (info.koth && side >= 0) {
      if (const room::Member* rival = MemberOfMachine(room, info, info.koth_seat[1 - side])) {
        who = rival->name;
        country = rival->country;
      }
    }
    if (side >= 0) {
      if (flags::Known(country)) bits.push_back(Flag(country, h));
      bits.push_back(TextBit(who, color::kText, size, h));
    } else {
      const auto line = std::find(info.koth_line.begin(), info.koth_line.end(), info.player);
      bits.push_back(TextBit(Tf("Mirando · {}° en la fila", int(line - info.koth_line.begin()) + 1), color::kGold, size, h));
    }
  }
  if (mode != "off") bits.push_back(Bars(info, h));
  if (mode == "full") {
    bits.push_back(TextBit(fmt::format("{:.0f} ms", info.rtt_ms), color::kText, size, h));
    if (info.rollback && info.speculating) bits.push_back(TextBit(Tf("retraso {}", info.delay), color::kMuted, size, h, Face::kRegular));
    if (info.relayed) bits.push_back(TextBit("relay", color::kMuted, size, h, Face::kRegular));
    if (room.host && room.watchers > 0) bits.push_back(TextBit(Tf("{} mirando", room.watchers), color::kMuted, size, h, Face::kRegular));
  }
  if (!bits.empty()) {
    const int from = list->VtxBuffer.Size;
    row(bits);
    FadeSince(list, from, ComeIn(&shown));
  }
  if (unstable) {
    row({TextBit(Tf("Conexión inestable · {:.0f} % perdidos, variación {:.0f} ms", info.loss_pct, info.jitter_ms), color::kWarn, size, h)});
  }
  // mk9-lauta (2026-11-11, PLAN-0.4 C4): the menus wait the round trip's frames for the other's buttons: with a long one
  // they answer late, which is not the game hanging
  if (slow_menus) row({TextBit(T("Conexión lenta: los menús responden con retraso"), color::kWarn, size, h)});
  if (info.waiting) row({TextBit(Tf("Esperando a {}... {:.0f} s", Other(room), info.waiting_s), color::kWarn, size, h)});
  // mk9-lauta (2026-11-10): the two games apart (the session goes on): each player sees a different fight, so they know
  // it and can send their logs (logs/session_*.mk9net)
  if (info.desynced) row({TextBit(T("Las dos partidas dejaron de coincidir: mandá logs\\session_*.mk9net"), color::kBad, size, h)});
}

// A spectator's time left to reach the live match, from how fast its distance went down in the last 20 s (0: not known
// yet, or not going down).
double CatchUpEta(double behind_s) {
  static std::deque<std::pair<Clock::time_point, double>> samples;
  const auto now = Clock::now();
  if (samples.empty() || now - samples.back().first >= std::chrono::seconds(1)) samples.emplace_back(now, behind_s);
  while (samples.size() > 2 && now - samples.front().first > std::chrono::seconds(20)) samples.pop_front();
  const double span = std::chrono::duration<double>(now - samples.front().first).count();
  if (span < 8.0) return 0.0;
  const double gained = (samples.front().second - behind_s) / span;  // match seconds a second
  return gained > 0.05 ? behind_s / gained : 0.0;
}

// mk9-lauta (2026-11-10): a spectator's strip: who plays, how far behind the match, catching up. mk9-lauta (2026-12-22):
// hidden (mk9_online_badge) and over the fight's scenes, only what the player has to know.
void WatchBadge(const room::State& room, const netplay::SessionInfo& info) {
  const bool quiet = Scene(info) || REXCVAR_GET(mk9_online_badge) == "off";
  ImDrawList* list = ImGui::GetBackgroundDrawList();
  const bool fight = Fighting(info);
  const float h = std::round(U(26.0f)), size = U(15.5f);
  const ImVec2 at = fight ? InFrame(0.5f, 0.988f) : InFrame(0.99f, 0.022f);
  float y = fight ? at.y - h : at.y;
  const auto row = [&](const std::vector<Bit>& bits) {
    // mk9-lauta (2026-12-27): on a tablet the pause button is in that corner
    float left = 0.0f, x = at.x;
    if (!fight) touch::ClearBand(y, y + h, &left, &x);
    DrawLine(list, x, y, h, bits, !fight);
    y += fight ? -(h + U(2.0f)) : h + U(2.0f);
  };
  if (info.replay) {  // a replay: no room, no live match
    if (info.catching_up || !quiet) row({TextBit(T(info.catching_up ? "Replay · adelantando los menús" : "Replay"), color::kGold, size, h)});
    if (info.watch_diffs > 0) row({TextBit(T("La repetición se desvió de la partida."), color::kBad, size, h)});
    return;
  }
  std::vector<Bit> bits = {TextBit(T("Mirando"), color::kGold, size, h)};
  if (flags::Known(room.p1_country)) bits.push_back(Flag(room.p1_country, h));
  bits.push_back(TextBit(room.p1.empty() ? "-" : room.p1, color::kText, size, h));
  bits.push_back(TextBit("vs", color::kMuted, size, h, Face::kRegular));
  if (flags::Known(room.p2_country)) bits.push_back(Flag(room.p2_country, h));
  bits.push_back(TextBit(room.p2.empty() ? "-" : room.p2, color::kText, size, h));
  if (info.active && info.behind_s >= 1.0 && info.behind_s < 20.0) {
    bits.push_back(TextBit(Tf("{:.0f} s detrás del vivo", info.behind_s), color::kMuted, size, h, Face::kRegular));
  }
  if (!info.active || !quiet) row(bits);
  if (!info.active) {
    row({TextBit(T("Pidiendo la partida al host..."), color::kWarn, size, h)});
  } else if (info.behind_s >= 20.0) {
    // mk9-lauta (2026-11-11): far behind (a long session watched from its start): how much match is left to reach and,
    // once it is seen going down, about how long that takes
    const double eta = CatchUpEta(info.behind_s);
    row({TextBit(eta > 0 ? Tf("Alcanzando el vivo: faltan {} de partida (unos {})", Duration(info.behind_s), Duration(eta))
                       : Tf("Alcanzando el vivo: faltan {} de partida", Duration(info.behind_s)),
               color::kWarn, size, h)});
  }
  if (info.watch_diffs > 0) row({TextBit(T("La repetición se desvió de la partida."), color::kBad, size, h)});
}

// --- the notices ------------------------------------------------------------------------------------------------------------

// mk9-lauta (2026-12-09, issue #31): the session's game and the keyboard. The game started again for the session can
// open in front of the others and still not be the window Windows gives the keyboard to (the controllers play on
// anyway: hid_background_input): it asks to be once its players are joined, and says so while it is not.
// mk9-lauta (2026-12-22): one short line at the bottom, for a few seconds each time the keyboard goes away, and only to
// who plays with it (a streamer with another window in front read it all night over the fight's clock); F2 > Interfaz
// turns it off.
void NotInFront(const netplay::SessionInfo& info) {
  static bool asked = false, said = false;
  static Clock::time_point since{};
  // (not in test runs, whose windows stay minimized and out of the way)
  static const bool tests = rex::cvar::GetFlagByName("window_start_minimized") == "true";
  if (!info.active || tests) return;
  if (!asked) {
    asked = true;
    notify::BringToFront();
  }
  if (notify::InFront()) {
    since = {};
    said = false;
    return;
  }
  if (since == Clock::time_point{}) since = Clock::now();
  const float age = SecondsSince(since) - 2.0f;
  if (said || age < 0 || !REXCVAR_GET(mk9_notice_focus)) return;
  if (PadInUse() || rex::cvar::GetFlagByName("mnk_mode") != "true") return;  // the controllers play on anyway
  constexpr float kStays = 6.0f;
  if (age > kStays) {
    said = true;
    return;
  }
  const float alpha = std::min(1.0f, age / 0.2f) * std::clamp((kStays - age) / 0.6f, 0.0f, 1.0f);
  ImDrawList* list = ImGui::GetBackgroundDrawList();
  const std::string text = T("El teclado está en otra ventana: hacé clic en el juego");
  const float size = U(15.5f), h = std::round(U(26.0f)), w = TextWidth(Face::kStrong, size, text);
  const ImVec2 at = InFrame(0.5f, Fighting(info) ? 0.945f : 0.985f);
  Strip(list, ImVec2(at.x - w * 0.5f - U(50.0f), at.y - h), ImVec2(at.x + w * 0.5f + U(50.0f), at.y), alpha);
  Text(list, Face::kStrong, size, ImVec2(at.x - w * 0.5f, at.y - h + (h - size * 1.24f) * 0.5f), Fade(color::kWarn, alpha), text, 0, true);
}

// mk9-lauta (2026-11-11, PLAN-0.4 C5): 10 s without a word from the other player: a warning in the middle of the screen
// with the seconds left before the session ends (the strip's "waiting for" said it from the start).
void PeerSilent(const room::State& room, const netplay::SessionInfo& info) {
  constexpr double kWarnAfter = 10.0;
  static bool told = false;
  if (info.silent_s < kWarnAfter || info.timeout_s <= kWarnAfter) {
    told = false;
    return;
  }
  if (!told) {
    told = true;
    REXLOG_WARN("[online] {:.0f} s without a word from {}: the warning is up (the session ends at {:.0f} s)",
                info.silent_s, Other(room), info.timeout_s);
  }
  const ImGuiIO& io = ImGui::GetIO();
  const float w = std::min(U(560.0f), io.DisplaySize.x - U(30.0f)), h = std::round(U(208.0f)), pad = U(30.0f);
  const ImVec2 a(std::round((io.DisplaySize.x - w) * 0.5f), std::round(io.DisplaySize.y * 0.40f - h * 0.5f)), b(a.x + w, a.y + h);
  ImGui::SetNextWindowPos(a, ImGuiCond_Always);
  ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_Always);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
  const bool shown = ImGui::Begin("##peer_silent", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                                                                ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground |
                                                                ImGuiWindowFlags_NoFocusOnAppearing);
  ImGui::PopStyleVar();
  if (shown) {
    ImDrawList* list = ImGui::GetWindowDrawList();
    OrnateFrame(list, a, b, 0.94f);
    const std::string title = Tf("Sin noticias de {}", Other(room));
    float cap = U(24.0f);
    if (const float wide = WordsWidth(title, cap, kInkTitle); wide > w - pad * 2) cap *= (w - pad * 2) / wide;
    ui::Words(list, ImVec2((a.x + b.x - WordsWidth(title, cap, kInkTitle)) * 0.5f, a.y + pad), title, cap, kInkTitle);
    const int left = std::max(0, int(info.timeout_s - info.silent_s + 0.5));
    const std::string text = Tf("Puede ser su conexión o la tuya. Si no vuelve, la sesión termina en {} s.", left);
    const float size = U(17.0f), text_w = std::min(w - pad * 2, TextWidth(Face::kRegular, size, text));
    Text(list, Face::kRegular, size, ImVec2((a.x + b.x - text_w) * 0.5f, a.y + pad + U(46.0f)), color::kText, text, w - pad * 2);
    // mk9-lauta (2026-11-17, issue #10): no need to wait for the end: out now (the room's goodbye goes through the
    // lobby, and the game starts again even while this one waits for the others' inputs)
    if (PadInUse() && !touch::Visible()) {
      // a controller's buttons are the fight's, still being pressed as it stops: none of them leaves by itself, the menu does
      const float height = std::round(U(32.0f)), gap = U(12.0f), y = b.y - pad - height;
      const float pads = PadButton(nullptr, ImVec2(), height, Art::kPadBack) + PadButton(nullptr, ImVec2(), height, Art::kPadY);
      const std::string words = pads > 0 ? T("Abrir el menú para salir") : fmt::format("Back + Y: {}", T("Abrir el menú para salir"));
      float x = std::round((a.x + b.x - pads - gap - TextWidth(Face::kStrong, size, words)) * 0.5f);
      x += PadButton(list, ImVec2(x, y), height, Art::kPadBack);
      x += PadButton(list, ImVec2(x, y), height, Art::kPadY) + gap;
      Text(list, Face::kStrong, size, ImVec2(x, y + (height - size * 1.24f) * 0.5f), color::kText, words);
    } else {
      const ImVec2 size_b(std::max(U(220.0f), ButtonWidth(T("Salir ahora"), U(44.0f))), std::round(U(44.0f)));
      ImGui::SetCursorScreenPos(ImVec2((a.x + b.x - size_b.x) * 0.5f, b.y - pad - size_b.y + U(6.0f)));
      if (Button("##out", T("Salir ahora"), size_b, ButtonKind::kDanger)) LeaveSession();
    }
  }
  ImGui::End();
}

// --- the plates -------------------------------------------------------------------------------------------------------------

// mk9-lauta (2026-11-10): in a session's fight, each player's name and flag under their health bar (player 1, the
// room's host, on the left), as the game's own online showed its gamertags; and in the character select, over each
// side's fighter name (where the frame has it at 1280x720: 195 and 1085, the names' banners at 578). Drawn over the
// frame where the last present put it (any window shape), at its scale; behind the online windows.
// mk9-lauta (2026-11-11): the picture too (mk9_plates_avatars), and clear of the bar: at 1080 lines the bar's frame
// ends at 97 and the plate starts at 107, from the portrait's edge inward (x 215 and 1705), the picture on the outer
// side. Its pieces are a few quads; the picture is a texture made before the fight (avatars.h).
void Plates(const room::State& room) {
  static float shown = 0.0f;
  const float before = std::exchange(shown, 0.0f);
  struct Plate {
    std::string name, country, picture;
    std::string record;  // mk9-lauta (2026-11-17): the online record and streak ("" none)
  };
  Plate plates[2];
  bool select = false;
  if (const std::string test = REXCVAR_GET(mk9_plates_test); !test.empty()) {
    const int state = netplay::GameState();
    if (state != fight_state::kStatePlay && state != fight_state::kStateSelect) return;
    select = state == fight_state::kStateSelect;
    size_t at = 0;
    for (Plate& p : plates) {
      if (at > test.size()) break;
      const size_t end = std::min(test.find(';', at), test.size());
      const std::string part = test.substr(at, end - at);
      at = end + 1;
      const size_t c1 = part.find(','), c2 = c1 == std::string::npos ? c1 : part.find(',', c1 + 1);
      const size_t c3 = c2 == std::string::npos ? c2 : part.find(',', c2 + 1);
      p.name = part.substr(0, c1);
      if (c1 != std::string::npos) p.country = part.substr(c1 + 1, c2 == std::string::npos ? c2 : c2 - c1 - 1);
      if (c2 != std::string::npos) p.picture = part.substr(c2 + 1, c3 == std::string::npos ? c3 : c3 - c2 - 1);
      if (p.picture == "me") p.picture = avatars::MineHash();  // this player's own, as it is now
      // (mk9-lauta, 2026-11-17) a fourth field: the record, "won-lost-streak"
      if (c3 != std::string::npos) {
        int won = -1, lost = -1, streak = 0;
        if (std::sscanf(part.c_str() + c3 + 1, "%d-%d-%d", &won, &lost, &streak) >= 2) p.record = RecordText(won, lost, streak);
      }
    }
  } else {
    if (!room.in_session) return;
    const netplay::SessionInfo info = netplay::Info();
    if (!info.active) return;
    // mk9-lauta (2026-11-17): three or four machines play the game's two against two, whose sides the players chose in
    // its own team screen: no plates (whose they would be is not known here). King of the Hill: its two seats'
    if (info.machines > 2 && !info.koth) return;
    select = !info.fight_on && info.game_state == fight_state::kStateSelect;
    // (not over the fighters' entrances: they come in with the bars they go under)
    if (!select && !(info.fight_on && fight_state::RoundStarted())) return;
    const std::string mine = avatars::MineHash();
    if (info.koth) {
      for (int side = 0; side < 2; ++side) {
        const room::Member* m = MemberOfMachine(room, info, info.koth_seat[side]);
        if (!m) continue;
        if (m->me) {
          const stats::Summary own = stats::Totals();
          plates[side] = {room.me, flags::Mine(), mine, RecordText(own.won, own.lost, own.streak)};
        } else {
          plates[side] = {m->name, m->country, m->avatar, RecordText(m->won, m->lost, m->streak)};
        }
      }
    } else if (room.phase == room::Phase::kWatching) {
      plates[0] = {room.p1, room.p1_country, room.p1_avatar, {}};
      plates[1] = {room.p2, room.p2_country, room.p2_avatar, {}};
    } else {
      const stats::Summary own = stats::Totals();
      const Plate me{room.me, flags::Mine(), mine, RecordText(own.won, own.lost, own.streak)};
      const Plate other{room.other, room.other_country, room.other_avatar,
                        RecordText(room.other_won, room.other_lost, room.other_streak)};
      plates[0] = room.host ? me : other;
      plates[1] = room.host ? other : me;
    }
    // the others' pictures as the player chose (F2 > Online), never a silenced player's
    for (Plate& p : plates) {
      if (p.picture != mine && (!avatars::ShowOthers() || session::IsBlocked(p.name))) p.picture.clear();
    }
  }
  if (!REXCVAR_GET(mk9_plates_names)) return;
  if (!REXCVAR_GET(mk9_plates_avatars)) {
    for (Plate& p : plates) p.picture.clear();
  }
  if (!REXCVAR_GET(mk9_plates_record)) {
    for (Plate& p : plates) p.record.clear();
  }
  const float u1 = select ? 0.152f : 0.1120f, u2 = select ? 0.848f : 0.8880f, v = select ? 0.752f : 0.0990f;
  float frame_h = renut::gpu::overlay::FrameHeightInOutput();
  if (frame_h <= 0) frame_h = ImGui::GetIO().DisplaySize.y;  // nothing presented yet: the frame over the whole overlay
  if (frame_h <= 0) return;
  const ImVec2 left = InFrame(u1, v), right = InFrame(u2, v);
  ImDrawList* list = ImGui::GetBackgroundDrawList();
  const float h = std::round(frame_h * (select ? 0.042f : 0.039f));  // the picture's side: the plate's height
  shown = before;
  const int from = list->VtxBuffer.Size;
  DrawPlate(list, plates[0].name, plates[0].country, plates[0].picture, plates[0].record, left.x, left.y, h, false);
  DrawPlate(list, plates[1].name, plates[1].country, plates[1].picture, plates[1].record, right.x, right.y, h, true);
  FadeSince(list, from, ComeIn(&shown));
}

}  // namespace

// The picture (none, or not decoded yet: the strip alone) at the outer side, then the flag, the name and the record
// over a strip that dies away toward the middle, on a gold line.
float DrawPlate(ImDrawList* list, const std::string& name, const std::string& country, const std::string& picture,
                const std::string& record, float x, float y, float h, bool right) {
  if (name.empty() || !list) return 0.0f;
  const float strip = std::round(h * 0.78f), size = std::round(strip * 0.62f), inner = std::round(strip * 0.30f);
  const float flag_h = std::round(strip * 0.52f), flag_w = std::round(flag_h * 40.0f / 30.0f);
  const float line = std::max(1.0f, std::round(h / 26.0f)), record_size = std::round(size * 0.84f);
  const float name_w = TextWidth(Face::kStrong, size, name);
  const float record_w = record.empty() ? 0.0f : TextWidth(Face::kStrong, record_size, record) + inner * 1.5f;
  const bool has_flag = flags::Known(country);
  const float text_w = name_w + record_w + (has_flag ? flag_w + inner : 0.0f);
  float used = 0;
  const auto side = [&](float from, float width) { return right ? from - width : from; };  // a box `width` wide from there
  if (!picture.empty()) {
    const float px = side(x, h);
    if (avatars::Draw(list, picture, ImVec2(px, y), h, 0)) {
      list->AddRect(ImVec2(px, y), ImVec2(px + h, y + h), IM_COL32(222, 170, 88, 235), 0, 0, line * 1.5f);
      used = h;
    }
  }
  // the strip: dark at the picture, nothing at its far end
  const float pad = std::round(strip * 0.40f), width = text_w + pad * 2.0f + strip * 1.2f;
  const float start = right ? x - used : x + used, py = std::round(y + (h - strip) * 0.5f);
  const ImU32 gold = IM_COL32(222, 170, 88, 200), gone = IM_COL32(222, 170, 88, 0);
  const ImVec2 a(side(start, width), py), b(a.x + width, py + strip);
  Shade(list, a, b, !right, text_w + pad, 1.0f);
  if (right) list->AddRectFilledMultiColor(ImVec2(a.x, b.y - line), b, gone, gold, gold, gone);
  else list->AddRectFilledMultiColor(ImVec2(a.x, b.y - line), b, gold, gone, gone, gold);
  // from the outer side inward: the flag, the name, the record
  float at = right ? start - pad : start + pad;
  const auto place = [&](float w) {
    const float px = side(at, w);
    at += right ? -(w + inner) : w + inner;
    return std::round(px);
  };
  if (has_flag) flags::DrawAt(list, country, ImVec2(place(flag_w), std::round(py + (strip - flag_h) * 0.5f)), flag_h);
  Text(list, Face::kStrong, size, ImVec2(place(name_w), py + (strip - size * 1.24f) * 0.5f), IM_COL32(255, 240, 212, 255), name, 0, true);
  if (!record.empty()) {
    at += right ? -inner * 0.5f : inner * 0.5f;
    Text(list, Face::kStrong, record_size, ImVec2(place(record_w - inner * 1.5f), py + (strip - record_size * 1.24f) * 0.5f),
         IM_COL32(236, 190, 104, 255), record, 0, true);
  }
  return used + width;
}

const char* ChatKeyName() {
  static std::string name;
  name = KeyText();
  if (KeyOf(name) == ImGuiKey_None || KeyTaken(name)) name.clear();
  return name.c_str();
}

void Draw(const room::State& room, bool menu_open) {
  ApplyStyle();
  PadInUse();
  Plates(room);
  const netplay::SessionInfo info = room.in_session ? netplay::Info() : netplay::SessionInfo{};
  if (const std::string test = REXCVAR_GET(mk9_chat_test); !test.empty()) g_feed.Test(test);
  if (room.in_session && !info.ended && !menu_open) {
    if (info.watching) {
      WatchBadge(room, info);
    } else {
      PeerSilent(room, info);
      Badge(room, info);
      NotInFront(info);
    }
  }
  overlay_input::SetChatCombos(room.in_session && !info.watching && REXCVAR_GET(mk9_chat_phrases));
  // on a phone, the touch controls' own button writes
  touch::OfferChat(room.in_session && !info.watching && !info.ended && !menu_open && room.phase == room::Phase::kTogether);
  if (touch::TakeChat()) g_feed.Open();
  g_feed.Draw(room, info, menu_open);
}

}  // namespace mk9::online_hud
