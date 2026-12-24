// MK9 online: the online's pages (online_ui.h).

#include "online/online_ui.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/logging.h>

#include "first_run_ui.h"
#include "mk9_overlay_input.h"
#include "mk9_platform.h"
#include "mk9_updater.h"
#include "online/avatars.h"
#include "online/discord.h"
#include "online/fight_state.h"
#include "online/flags.h"
#include "online/i18n.h"
#include "online/lobby.h"
#include "online/netplay.h"
#include "online/online_hud.h"
#include "online/online_shared.h"
#include "online/profiles.h"
#include "online/room.h"
#include "online/session.h"
#include "online/stats.h"
#include "options_ui.h"
#include "renut_engine/gpu/overlay/overlay_ui.h"
#include "ui/hub.h"
#include "ui/mk_art.h"
#include "ui/mk_style.h"

REXCVAR_DECLARE(bool, mk9_net_record);  // netplay.cpp: the replays (the Replays page switches it)
REXCVAR_DEFINE_BOOL(mk9_online_show, false, "MK9 Online",
                    "The online screens open at start (the game started again back from a room's session)");
REXCVAR_DEFINE_STRING(mk9_online_test_tab, "", "MK9 Online",
                      "Tests: the online screens open on this page (Sala, Salas, Chat global, Perfil, Replays)");
REXCVAR_DEFINE_STRING(mk9_avatar_test_file, "", "MK9 Online",
                      "Tests: at start, this picture file becomes the player's profile picture (avatars.h UseFile)");
REXCVAR_DEFINE_STRING(mk9_online_test_profile, "", "MK9 Online",
                      "Tests: 8 s after the start, with the lobby's name said, the online window shows this player's "
                      "profile (profiles.h)");
REXCVAR_DEFINE_INT32(mk9_online_test_leave_s, 0, "MK9 Online",
                     "Tests: in a room's session, this player leaves this many seconds after the game's first frame "
                     "(0 = never)");

#if defined(MK9_LAUTA_VERSION)
#define MK9_LAUTA_VERSION_TEXT MK9_LAUTA_VERSION
#else
#define MK9_LAUTA_VERSION_TEXT "0.0.0"
#endif

namespace mk9::online_ui {
namespace {

using namespace mk9::ui;
using hub::Page;
using Clock = std::chrono::steady_clock;

std::string Trim(const char* text) {
  std::string s = text;
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.pop_back();
  size_t i = 0;
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
  return s.substr(i);
}

std::string Clock24(int64_t ms) {
  if (ms <= 0) return "--:--";
  const std::time_t t = std::time_t(ms / 1000);
  const std::tm local = mk9::platform::LocalTime(t);
  return fmt::format("{:02}:{:02}", local.tm_hour, local.tm_min);
}

std::string ErrorText(const std::string& code) {
  if (code == "slow") return T("Más despacio: un mensaje por segundo.");
  if (code == "links") return T("En el chat no se pueden pasar links.");
  if (code == "muted") return T("Estás silenciado por un rato.");
  if (code == "banned") return T("No podés escribir en el chat.");
  if (code == "reserved") return T("Ese nombre está reservado.");
  if (code == "empty") return T("El nombre no puede quedar vacío.");
  return code;
}

// The connection in words (the room's page).
std::string ConnectionText(const netplay::SessionInfo& info) {
  return Tf("{:.0f} ms · variación {:.0f} ms · {:.0f} % perdidos · {}", info.rtt_ms, info.jitter_ms, info.loss_pct,
            T(info.relayed ? "por relay" : "directa"));
}

// How good a round trip to expect is, as the bars show it.
int QualityOf(double ms) { return ms <= 0 ? 0 : ms < 70 ? 4 : ms < 120 ? 3 : ms < 200 ? 2 : 1; }
ImU32 PingColor(int quality) {
  return quality >= 4 ? color::kGood : quality == 3 ? IM_COL32(204, 220, 92, 255) : quality == 2 ? color::kWarn : color::kBad;
}

float Flag(ImDrawList* list, const std::string& country, const ImVec2& pos, float height) {
  if (!flags::DrawAt(list, country, pos, height)) return 0;
  return std::round(height * 40.0f / 30.0f);
}

// The rounded corners the pictures had are the game's square ones here, in a gold line.
void Portrait(ImDrawList* list, const std::string& hash, const std::string& name, const ImVec2& pos, float size,
              float line = 0) {
  const float t = line > 0 ? line : std::max(1.0f, std::round(U(2.0f)));
  list->AddRectFilledMultiColor(pos, ImVec2(pos.x + size, pos.y + size), IM_COL32(62, 18, 12, 255), IM_COL32(62, 18, 12, 255),
                                IM_COL32(24, 8, 6, 255), IM_COL32(24, 8, 6, 255));
  if (hash.empty() || !avatars::Draw(list, hash, pos, size, 0)) {
    std::string initial = "?";  // the name's first letter
    if (!name.empty()) {
      size_t n = 1;
      while (n < name.size() && (uint8_t(name[n]) & 0xC0) == 0x80) ++n;
      initial = Upper(name.substr(0, n));
    }
    const float cap = size * 0.46f;
    Words(list, ImVec2(pos.x + (size - WordsWidth(initial, cap, kInkHeading)) * 0.5f, pos.y + (size - cap) * 0.5f), initial,
          cap, kInkHeading);
  }
  list->AddRect(pos, ImVec2(pos.x + size, pos.y + size), IM_COL32(214, 164, 88, 255), 0, 0, t);
}

struct Message {
  int64_t at = 0;
  std::string name, country, text;
  enum Kind { kOther, kMine, kStaff, kSystem } kind = kOther;
};

class Online : public renut::gpu::overlay::Dialog {
 public:
  // mk9-lauta (2026-12-09): the results reported so far into the record, now (LeaveBeforeClose)
  void TakeResultsNow(const room::State& room) { TakeResults(room); }

  Online() {
    name_ = session::LoadName();
    std::snprintf(name_buf_, sizeof(name_buf_), "%s", name_.c_str());
    flags::Detect();  // this player's country, for the lobby and the rival (a thread: Cloudflare's trace)
    avatars::UseFile(REXCVAR_GET(mk9_avatar_test_file));  // tests (empty: nothing)
    if (!name_.empty() && lobby::Configured()) lobby::Start(name_);
    // with no name yet the menu opens by itself (it has to be chosen to play online), and so it does back from a
    // room's session: the player is in the lobby again
    if (lobby::Configured() && (name_.empty() || REXCVAR_GET(mk9_online_show))) open_at_start_ = true;
  }

  // Each overlay frame, before the menu's: what the online does whatever is open, and what it draws over the game.
  void Draw() override {
    ImGui::GetStyle().FontScaleMain = options_ui::UiScale();
    if (const std::string country = flags::Mine(); !country.empty()) lobby::SetCountry(country);
    room::Pump();
    profiles::Pump();  // mk9-lauta (2026-11-11): others asking for this player's profile, and the answers to this one's
    room_ = room::Snapshot();
    lobby_ = lobby::Snapshot();
    // the first start's steps first (first_run_ui.h): the menu, open by itself for a name, waits for them
    if (first_run_ui::Active()) return;
    if (open_at_start_) {
      open_at_start_ = false;
      const std::string tab = REXCVAR_GET(mk9_online_test_tab);
      hub::Open(tab == "Chat global" ? Page::kChat : tab == "Perfil" ? Page::kProfile : tab == "Replays" ? Page::kReplays
                                                                                                         : Page::kPlay);
    }
    const room::State& room = room_;
    if (room.in_session) {
      const netplay::SessionInfo info = netplay::Info();
      if (const int leave_s = REXCVAR_GET(mk9_online_test_leave_s);
          leave_s > 0 && !leaving_ && Clock::now() - started_ > std::chrono::seconds(leave_s)) {
        Leave();
      }
      if (leaving_) {
        // the goodbye has gone out (the session ended) or the game thread is busy elsewhere: back to the lobby
        if (info.ended || Clock::now() > leave_deadline_) session::Back();
      } else if (info.ended) {
        hub::Close();
        DrawSessionEnd(room, info);
        return;
      }
    }
    online_hud::Draw(room, hub::IsOpen());
    UpdatePresence(room);
    TakeResults(room);
    AskRival(room);
    if (static bool asked = false; !asked && !REXCVAR_GET(mk9_online_test_profile).empty() &&
                                   Clock::now() - started_ > std::chrono::seconds(8)) {
      if (lobby_.link == lobby::Link::kOnline && lobby_.named) {
        asked = true;
        hub::Open(Page::kChat);
        OpenProfile(REXCVAR_GET(mk9_online_test_profile), "");
      }
    }
    if (hub::IsOpen() && hub::Current() == Page::kChat) global_seen_ = LastChat();
  }

  void DrawPage(Page page) {
    if (!lobby::Configured()) {
      Paragraph(ImGui::GetWindowDrawList(), Face::kRegular, U(18), ImGui::GetCursorScreenPos(),
                ImGui::GetContentRegionAvail().x, color::kMuted, T("El online está apagado (mk9_lobby_url vacío)."));
      return;
    }
    if (name_.empty()) {
      DrawFirstName();
      return;
    }
    switch (page) {
      case Page::kPlay: DrawPlay(); break;
      case Page::kRoom: room_.in_session ? DrawSession() : DrawRoom(); break;
      case Page::kChat: DrawGlobalChat(); break;
      case Page::kProfile: DrawProfile(); break;
      case Page::kReplays: DrawReplays(); break;
      default: break;
    }
  }

  bool InRoom() const { return room_.phase != room::Phase::kNone && room_.phase != room::Phase::kSearching; }
  bool InSession() const { return room_.in_session || room_.phase == room::Phase::kWatching; }
  bool Unread() const { return LastChat() != global_seen_ && !lobby_.chat.empty(); }

  // Under the logo: the lobby, and how many are in it.
  void DrawLink(float width) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImDrawList* list = ImGui::GetWindowDrawList();
    const float size = U(16.0f), dot = U(4.5f);
    ImU32 light = color::kFaint;
    std::string text = T("Desconectado");
    switch (lobby_.link) {
      case lobby::Link::kOnline:
        light = color::kGood;
        text = Tf("{} en línea", lobby_.online);
        break;
      case lobby::Link::kConnecting:
        light = color::kWarn;
        text = T("Conectando al lobby...");
        break;
      case lobby::Link::kRetrying:
        light = color::kBad;
        text = T("Sin conexión: reintentando");
        break;
      default: break;
    }
    bool still = lobby_.link == lobby::Link::kOnline;
    if (still && room_.phase == room::Phase::kSearching) {
      still = false;
      light = color::kWarn;
      text = T("Buscando rival...");
    } else if (still && InRoom() && !room_.code.empty()) {
      light = color::kGold;
      text = Tf("En la sala {}", room_.code);
    }
    const float beat = still ? 1.0f : 0.55f + 0.45f * std::sin(float(ImGui::GetTime()) * 5.0f);
    list->AddCircleFilled(ImVec2(at.x + dot, at.y + size * 0.60f), dot * 1.9f, Fade(light, 0.22f * beat));
    list->AddCircleFilled(ImVec2(at.x + dot, at.y + size * 0.60f), dot, Fade(light, beat));
    Text(list, Face::kStrong, size, ImVec2(at.x + dot * 2 + U(9.0f), at.y), color::kMuted, text, width - U(30.0f), true);
  }

  // The player's card at the top right of the menu: the picture, the name, the flag, the record and the fighter they
  // play most, in the ladder's frame. A press goes to the profile.
  bool DrawCard(const ImVec2& size) {
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + size.x, a.y + size.y);
    const bool pressed = ui::Pressable("##card", size);
    const bool lit = ItemLit();
    if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImDrawList* list = ImGui::GetWindowDrawList();
    const stats::Summary own = Totals();
    OrnateFrame(list, a, b);
    const ImVec2 in = FrameInset(), ia(a.x + in.x, a.y + in.y), ib(b.x - in.x, b.y - in.y);
    if (!own.characters.empty()) StandBust(list, own.characters[0].first, ia, ib, {.height = size.y * 0.94f, .rise = true});
    if (lit) list->AddRectFilledMultiColor(ia, ib, IM_COL32(255, 160, 60, 60), IM_COL32(255, 160, 60, 0), IM_COL32(255, 160, 60, 0), IM_COL32(255, 160, 60, 60));
    const std::string me = Me();
    const float picture = std::round(size.y - U(40.0f));
    const ImVec2 p(a.x + U(20.0f), std::round(a.y + (size.y - picture) * 0.5f));
    Portrait(list, avatars::MineHash(), me, p, picture);
    const float x = p.x + picture + U(16.0f), room = b.x - size.y * 1.02f - x;
    const bool tall = size.y > U(110.0f);
    // the name in the game's letters, smaller when it is long
    float cap = U(tall ? 21.0f : 17.0f);
    const float wide = WordsWidth(me, cap, kInkTitle);
    if (wide > room) cap *= std::max(0.62f, room / wide);
    float y = p.y + U(tall ? 1.0f : 0.0f);
    Words(list, ImVec2(x, y), me, cap, kInkTitle);
    y += U(tall ? 33.0f : 26.0f);
    const float line = U(tall ? 16.0f : 14.0f);
    if (const std::string country = flags::Mine(); !country.empty()) {
      const float w = Flag(list, country, ImVec2(x, y + line * 0.12f), line * 0.92f);
      Text(list, Face::kRegular, line, ImVec2(x + w + U(7.0f), y), color::kText, flags::Name(country), room - w - U(7.0f), true);
      y += U(tall ? 24.0f : 20.0f);
    }
    if (own.won + own.lost > 0) {
      float rx = x;
      rx += Text(list, Face::kStrong, line, ImVec2(rx, y), color::kGood, Tf("{} V", own.won), 0, true) + U(7.0f);
      rx += Text(list, Face::kStrong, line, ImVec2(rx, y), color::kBad, Tf("{} D", own.lost), 0, true) + U(7.0f);
      Text(list, Face::kStrong, line, ImVec2(rx, y), color::kGold,
           own.streak >= 2 ? Tf("racha {}", own.streak) : fmt::format("{:.0f} %", 100.0 * own.won / (own.won + own.lost)),
           x + room - rx, true);
    } else {
      Text(list, Face::kRegular, line, ImVec2(x, y), color::kMuted, T("Todavía sin partidas"), room, true);
    }
    return pressed;
  }

  void DrawOver() { DrawProfileView(); }

  // The first start's steps chose it (online_ui.h UseName).
  void UseName(const std::string& name) {
    TakeName(name);
    if (!REXCVAR_GET(mk9_online_show)) {  // the menu would have opened by itself for the name
      open_at_start_ = false;
      hub::Close();
    }
  }

  void Leave() {
    if (leaving_) return;
    leaving_ = true;
    leave_deadline_ = Clock::now() + std::chrono::milliseconds(500);
    room::Leave();
    netplay::Leave();
  }
  bool leaving() const { return leaving_; }

 private:
  std::string Me() const { return lobby_.name.empty() ? name_ : lobby_.name; }

  // The player's own totals, read again every two seconds (the card shows them in every frame).
  const stats::Summary& Totals() {
    if (const auto now = Clock::now(); now - totals_at_ > std::chrono::seconds(2) || totals_at_ == Clock::time_point{}) {
      totals_at_ = now;
      totals_ = stats::Totals();
    }
    return totals_;
  }

  int64_t LastChat() const {
    return lobby_.chat.empty() ? 0 : lobby_.chat.back().at * 1000 + int64_t(lobby_.chat.size() % 1000);
  }

  // --- the name --------------------------------------------------------------------------------------------------------

  void TakeName(const std::string& name) {
    name_ = name;
    std::snprintf(name_buf_, sizeof(name_buf_), "%s", name_.c_str());
    name_note_.clear();
    editing_name_ = false;
    session::SaveName(name_);
    if (lobby::Configured()) lobby::Start(name_);  // connects, or renames
  }

  // The field and its button; true once a name was taken.
  bool NameField(float width) {
    const float height = std::round(U(42.0f)), button = ButtonWidth(T("Guardar"), height, ButtonKind::kPrimary);
    const bool enter = Field("##name", T("Tu nombre"), name_buf_, sizeof(name_buf_), width - button - U(10.0f),
                             ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    ImGui::SameLine();
    const bool save = Button("##save", T("Guardar"), ImVec2(button, ImGui::GetItemRectSize().y), ButtonKind::kPrimary);
    if (!enter && !save) return false;
    const std::string name = Trim(name_buf_);
    if (name.size() < 2) {
      name_note_ = T("El nombre tiene que tener por lo menos 2 letras.");
      return false;
    }
    TakeName(name);
    return true;
  }

  void DrawNameNote() {
    const std::string note = !name_note_.empty() ? name_note_ : !lobby_.name_error.empty() ? ErrorText(lobby_.name_error) : "";
    if (note.empty()) return;
    Line(Face::kStrong, 16, color::kBad, note);
  }

  void DrawFirstName() {
    ImDrawList* list = ImGui::GetWindowDrawList();
    const float w = std::min(ImGui::GetContentRegionAvail().x, U(620.0f));
    ImGui::Dummy(ImVec2(0, U(10.0f)));
    const ImVec2 at = ImGui::GetCursorScreenPos();
    Words(list, at, Upper(T("Elegí tu nombre")), U(26.0f), kInkHeading);
    ImGui::Dummy(ImVec2(w, U(40.0f)));
    Wrapped(T("Es el que ven los demás en las salas y en el chat (de 2 a 20 letras)."), w, color::kMuted);
    NameField(w);
    DrawNameNote();
  }

  // --- small layout helpers -------------------------------------------------------------------------------------------

  // A line of text as an item.
  static void Line(Face face, float units, ImU32 color, const std::string& text) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float size = U(units), width = Text(ImGui::GetWindowDrawList(), face, size, at, color, text,
                                              ImGui::GetContentRegionAvail().x);
    ImGui::Dummy(ImVec2(width, std::round(size * 1.28f)));
  }
  static void Wrapped(const std::string& text, float width, ImU32 color, float units = 17.0f) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float h = Paragraph(ImGui::GetWindowDrawList(), Face::kRegular, U(units), at, width, color, text);
    ImGui::Dummy(ImVec2(width, h));
  }

  // --- the page: play --------------------------------------------------------------------------------------------------

  // A stage's picture that comes out of the dark from the left.
  static void StageFade(ImDrawList* list, const char* stage, const ImVec2& a, const ImVec2& b, ImU32 tint) {
    const int from = list->VtxBuffer.Size;
    if (!DrawStage(list, stage, a, b, tint)) return;
    for (int i = from; i < list->VtxBuffer.Size; ++i) {
      ImDrawVert& v = list->VtxBuffer[i];
      if (v.pos.x < (a.x + b.x) * 0.5f) v.col = Fade(v.col, 0);
    }
  }

  // A big choice: a stage at its right, its name in the game's letters and what it is.
  static bool ModeCard(const char* id, const char* title, const char* text, const char* stage, Art badge, const ImVec2& size,
                       bool main, bool enabled) {
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + size.x, a.y + size.y);
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ui::Pressable(id, size);
    const bool lit = enabled && ItemLit();
    ImGui::EndDisabled();
    if (enabled && ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImDrawList* list = ImGui::GetWindowDrawList();
    const float dim = enabled ? 1.0f : 0.45f;
    const ImVec2 in = main ? FrameInset() : ImVec2(0, 0);
    if (main) OrnateFrame(list, a, b, dim);
    else list->AddRectFilledMultiColor(a, b, IM_COL32(46, 16, 11, 235), IM_COL32(20, 8, 7, 235), IM_COL32(10, 4, 4, 240), IM_COL32(26, 9, 7, 240));
    list->PushClipRect(ImVec2(a.x + in.x, a.y + in.y), ImVec2(b.x - in.x, b.y - in.y), true);
    const float pic = size.y * (main ? 1.75f : 1.5f);
    StageFade(list, stage, ImVec2(b.x - pic * 0.86f, a.y + (size.y - pic) * 0.5f), ImVec2(b.x + pic * 0.14f, a.y + (size.y + pic) * 0.5f),
              Fade(IM_COL32_WHITE, (lit ? 1.0f : 0.85f) * dim));
    if (lit) {
      const ImU32 glow = IM_COL32(228, 92, 22, 150);
      list->AddRectFilledMultiColor(ImVec2(a.x, a.y + size.y * 0.35f), b, Fade(glow, 0), Fade(glow, 0), Fade(glow, 0.35f), glow);
    }
    list->PopClipRect();
    if (!main) list->AddRect(a, b, lit ? color::kGold : IM_COL32(126, 86, 44, 200), 0, 0, std::max(1.0f, std::round(U(1.0f))));
    const bool low = size.y < U(130.0f);  // a phone's
    const float pad = std::round(U(main ? low ? 22.0f : 26.0f : 18.0f));
    float cap = std::round(U(main ? low ? 27.0f : 30.0f : 21.0f));
    const std::string words = Upper(title);
    float x = a.x + pad;
    const float y = a.y + pad;
    if (const Sprite s = Get(badge, cap * 1.7f); s && !main) {
      const float d = cap * 1.55f;
      list->AddImage(s.texture, ImVec2(x - U(4.0f), y - d * 0.18f), ImVec2(x - U(4.0f) + d, y - d * 0.18f + d), ImVec2(0, 0),
                     ImVec2(1, 1), Fade(IM_COL32_WHITE, dim));
      x += d + U(4.0f);
    }
    const float fits = b.x - x - pad;
    if (const float wide = WordsWidth(words, cap, kInkTitle); wide > fits) cap *= fits / wide;
    Ink ink = main ? kInkTitle : lit ? kInkTitle : kInkHeading;
    if (!enabled) ink = kInkFaint;
    Words(list, ImVec2(x, y), words, cap, ink);
    // (a low card: across it, over the picture, before it runs out of the frame)
    const float letters = U(main && !low ? 17.0f : 15.0f), from = y + cap + U(main && !low ? 16.0f : low ? 11.0f : 14.0f), whole = size.x - pad * 2.0f;
    float wide = size.x * (main ? 0.50f : 0.62f);
    if (from + Paragraph(nullptr, Face::kRegular, letters, ImVec2(), wide, 0, text) > b.y - in.y - U(6.0f)) wide = whole;
    Paragraph(list, Face::kRegular, letters, ImVec2(a.x + pad, from), wide, Fade(lit ? color::kText : color::kMuted, dim), text);
    return pressed && enabled;
  }

  void DrawPlay() {
    const bool online = lobby_.link == lobby::Link::kOnline, narrow = hub::Narrow();
    const bool free = online && room_.phase == room::Phase::kNone;
    ImDrawList* list = ImGui::GetWindowDrawList();
    if (lobby_.link == lobby::Link::kRetrying) DrawLinkHelp();
    if (!lobby_.notice.empty()) Wrapped(Tf("Aviso: {}", lobby_.notice), ImGui::GetContentRegionAvail().x, color::kWarn);

    // the quick matches, or the search under way
    const float w = ImGui::GetContentRegionAvail().x, gap = std::round(U(14.0f));
    const float card_h = std::round(std::clamp(ImGui::GetContentRegionAvail().y * 0.25f, U(104.0f), U(176.0f)));
    if (room_.phase == room::Phase::kSearching) {
      const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + card_h);
      ui::OrnateFrame(list, a, b);
      const float medal = card_h * 0.66f;
      Working(list, ImVec2(a.x + card_h * 0.62f, a.y + card_h * 0.5f), medal);
      const float x = a.x + card_h * 1.15f;
      Words(list, ImVec2(x, a.y + card_h * 0.30f), Upper(T("Buscando rival")), U(26.0f), kInkTitle);
      Text(list, Face::kRegular, U(17.0f), ImVec2(x, a.y + card_h * 0.30f + U(42.0f)), color::kText,
           room_.status.empty() ? std::string(T("Te avisamos apenas haya uno.")) : room_.status, b.x - x - U(200.0f));
      const ImVec2 size(ButtonWidth(T("Cancelar"), U(44.0f)), std::round(U(44.0f)));
      ImGui::SetCursorScreenPos(ImVec2(b.x - size.x - U(26.0f), a.y + (card_h - size.y) * 0.5f));
      if (Button("##cancel", T("Cancelar"), size)) room::Leave();
      ImGui::SetCursorScreenPos(a);
      ImGui::Dummy(ImVec2(w, card_h));
    } else {
      const float main = std::round((w - gap * 2.0f) * 0.42f), other = std::round((w - gap * 2.0f - main) * 0.5f);
      if (ModeCard("##quick", T("Partida rápida"), T("1 contra 1 con el rival que mejor ping tenga."), "pit", Art::kBadgeVs,
                   ImVec2(main, card_h), true, free)) {
        QuickMatch();
      }
      ImGui::SameLine(0, gap);
      if (ModeCard("##quick4", T("2 contra 2"), T("Cuatro jugadores online, dos por equipo."), "courtyard", Art::kBadgeTag,
                   ImVec2(other, card_h), false, free)) {
        QuickMatch(4);
      }
      ImGui::SameLine(0, gap);
      if (ModeCard("##koth", T("Rey de la colina"), T("De 3 a 4: el que gana se queda y los demás miran."), "kahnscoliseum",
                   Art::kBadgeCrown, ImVec2(other, card_h), false, free)) {
        QuickKoth();
      }
    }
    ImGui::Dummy(ImVec2(0, U(narrow ? 0.0f : 4.0f)));

    // a room of your own, or one by its code
    {
      const float height = std::round(U(42.0f)), code_w = std::round(U(170.0f));
      const float join_w = ButtonWidth(T("Entrar"), height), create_w = ButtonWidth(T("Crear sala"), height, ButtonKind::kPrimary);
      const ImVec2 a = ImGui::GetCursorScreenPos();
      ImGui::BeginDisabled(!free);
      const float space = ImGui::GetStyle().ItemSpacing.x;
      const bool one_row = !narrow || w > U(860.0f);
      const float right = one_row ? code_w + join_w + space + U(36.0f) : 0.0f;
      const float left = w - right - create_w - space * 2.0f, type_w = std::round(std::min(left * 0.56f, U(300.0f)));
      const float open_w = std::round(std::min(left - type_w, U(230.0f)));
      Selector("##type", {T("1 contra 1"), T("2 contra 2"), T("Rey de la colina")}, &new_type_, ImVec2(type_w, height), true);
      ImGui::SameLine();
      Selector("##open", {T("Pública"), T("Privada")}, &new_private_, ImVec2(open_w, height), true);
      ImGui::SameLine();
      if (Button("##create", T("Crear sala"), ImVec2(create_w, height), ButtonKind::kPrimary, free)) {
        room::CreateRoom(new_private_ == 0, new_type_ == 0 ? 2 : 4, new_type_ == 2);
      }
      if (one_row) ImGui::SetCursorScreenPos(ImVec2(a.x + w - code_w - join_w - space, a.y));
      const bool enter = Field("##code", T("Código"), code_buf_, sizeof(code_buf_), code_w,
                               ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsUppercase, height);
      ImGui::SameLine();
      if ((Button("##join", T("Entrar"), ImVec2(join_w, height), ButtonKind::kNormal, free) || enter) && std::strlen(code_buf_)) {
        room::JoinRoom(code_buf_);
      }
      ImGui::EndDisabled();
      if (!room_.status.empty() && room_.phase == room::Phase::kNone) Line(Face::kStrong, 16, color::kWarn, room_.status);
    }

    DrawRoomList(free);
  }

  void DrawRoomList(bool free) {
    int open = 0, playing = 0;
    for (const lobby::Room& r : lobby_.rooms) {
      if (session::IsBlocked(r.host)) continue;
      ++(r.playing ? playing : open);
    }
    ImGui::Dummy(ImVec2(0, U(2.0f)));
    Heading(T("Salas abiertas"), ImGui::GetContentRegionAvail().x,
            open + playing ? Tf("{} esperando · {} jugando", open, playing).c_str() : "");
    if (!ImGui::BeginChild("##rooms", ImGui::GetContentRegionAvail(), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground)) {
      ImGui::EndChild();
      return;
    }
    overlay_input::PageScroll();
    ImDrawList* list = ImGui::GetWindowDrawList();
    if (!(open + playing)) {
      const ImVec2 at = ImGui::GetCursorScreenPos(), room = ImGui::GetContentRegionAvail();
      const float seal = std::min(room.y * 0.80f, U(210.0f));
      ui::Draw(list, Art::kSeal, ImVec2(at.x + (room.x - seal) * 0.5f, at.y + room.y * 0.08f),
               ImVec2(at.x + (room.x + seal) * 0.5f, at.y + room.y * 0.08f + seal), IM_COL32(255, 255, 255, 58));
      const char* text = lobby_.link == lobby::Link::kOnline
                             ? T("No hay salas ahora. Con Partida rápida, el próximo que busque cae en la tuya.")
                             : T("Las salas aparecen al conectarse al lobby.");
      const float size = U(17.0f), wide = std::min(room.x, TextWidth(Face::kRegular, size, text));
      Text(list, Face::kRegular, size, ImVec2(at.x + (room.x - wide) * 0.5f, at.y + room.y * 0.42f), color::kMuted, text, room.x);
      ImGui::EndChild();
      return;
    }
    const float w = ImGui::GetContentRegionAvail().x, h = std::round(U(56.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, U(4.0f)));
    int n = 0;
    for (const lobby::Room& r : lobby_.rooms) {
      if (session::IsBlocked(r.host)) continue;  // mk9-lauta: a silenced player's room is not offered
      ImGui::PushID(r.code.c_str());
      const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
      ImGui::BeginDisabled(!free);
      const bool pressed = ui::Pressable("##room", ImVec2(w, h));
      const bool lit = free && ItemLit();
      ImGui::EndDisabled();
      if (ImGui::IsItemHovered()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (r.playing) Hint(T("La mirás desde el principio de la sesión, más rápido hasta alcanzar el vivo."));
      }
      RowBack(list, a, b, n++, lit);
      const float middle = (a.y + b.y) * 0.5f;
      float x = a.x + U(16.0f);
      const float flag = U(20.0f);
      x += std::max(Flag(list, r.country, ImVec2(x, middle - flag * 0.5f), flag), U(27.0f)) + U(14.0f);
      // the room's kind from its title's mark (mk9-lauta, 2026-11-17)
      const bool koth = r.title.rfind(room::kKothTitle, 0) == 0, four = r.title.rfind(room::kFourTitle, 0) == 0;
      const float name = U(19.0f), under = U(14.5f), names = w * 0.40f;
      Text(list, Face::kStrong, name, ImVec2(x, middle - name * 1.14f), lit ? IM_COL32_WHITE : color::kText, r.host, names, lit);
      Text(list, Face::kRegular, under, ImVec2(x, middle + under * 0.10f), koth || four ? color::kGold : color::kMuted,
           T(koth ? "Rey de la colina" : four ? "2 contra 2" : "1 contra 1"), names);
      // the round trip to expect, from the two countries (the real one shows in the room)
      const double ms = flags::EstimatedRoundTripMs(flags::Mine(), r.country);
      const float bars = U(18.0f);
      x = a.x + w * 0.52f;
      Signal(list, ImVec2(x, middle - bars * 0.5f), bars, QualityOf(ms));
      if (ms > 0) {
        Text(list, Face::kStrong, U(16.0f), ImVec2(x + SignalWidth(bars) + U(10.0f), middle - U(10.0f)), PingColor(QualityOf(ms)),
             fmt::format("~{:.0f} ms", ms));
      }
      // waiting or playing, and since when
      const int64_t minutes = r.since > 0 ? (int64_t(std::time(nullptr)) * 1000 - r.since) / 60000 : 0;
      x = a.x + w * 0.69f;
      std::string state = T(r.playing ? "Jugando" : "Esperando");
      if (minutes >= 1) state += Tf(" · {} min", minutes);
      list->AddCircleFilled(ImVec2(x, middle), U(4.0f), r.playing ? color::kWarn : color::kGood);
      Text(list, Face::kRegular, U(16.0f), ImVec2(x + U(12.0f), middle - U(10.0f)), color::kMuted, state, w * 0.17f);
      const std::string act = Upper(T(r.playing ? "Mirar" : "Entrar"));
      const float cap = std::round(U(17.0f)), aw = WordsWidth(act, cap, kInkHeading);
      Words(list, ImVec2(b.x - aw - U(24.0f), middle - cap * 0.5f), act, cap, lit ? kInkTitle : r.playing ? kInkFaint : kInkHeading);
      if (pressed) r.playing ? room::Watch(r.code) : room::JoinRoom(r.code);
      ImGui::PopID();
    }
    ImGui::PopStyleVar();
    ImGui::EndChild();
  }

  // A list's row: every other one a little lighter; the light of the selection under the cursor.
  static void RowBack(ImDrawList* list, const ImVec2& a, const ImVec2& b, int n, bool lit) {
    list->AddRectFilled(a, b, n % 2 ? IM_COL32(255, 214, 170, 8) : IM_COL32(255, 214, 170, 15));
    if (!lit) return;
    const ImU32 light = IM_COL32(222, 92, 24, 150);
    list->AddRectFilledMultiColor(a, b, light, Fade(light, 0.12f), Fade(light, 0.12f), light);
    list->AddRectFilled(a, ImVec2(a.x + std::max(2.0f, U(3.0f)), b.y), color::kGold);
  }

  // What a hovered item is, by the mouse (ImGui's tooltip in this look).
  static void Hint(const char* text) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(U(12.0f), U(9.0f)));
    if (ImGui::BeginTooltip()) {
      ImGui::PushTextWrapPos(U(380.0f));
      ImGui::PushStyleColor(ImGuiCol_Text, color::kText);
      ImGui::TextUnformatted(text);
      ImGui::PopStyleColor();
      ImGui::PopTextWrapPos();
      ImGui::EndTooltip();
    }
    ImGui::PopStyleVar();
  }

  // mk9-lauta (2026-11-11): why the lobby cannot be reached, in words, with what to try, and the details to send
  // (players behind some providers could not connect and saw only "reintentando").
  void DrawLinkHelp() {
    if (lobby_.link_error.empty()) return;
    const char* help =
        lobby_.link_error == "dns"
#if defined(_WIN32)
            ? T("Tu conexión no encuentra el servidor del online (falla el DNS). Probá cambiar el DNS de Windows a 1.1.1.1 "
                "y 8.8.8.8, o conectarte con otra red (por ejemplo, los datos del celular).")
#elif defined(__ANDROID__)
            ? T("Tu conexión no encuentra el servidor del online (falla el DNS). Probá con otra red (los datos del celular en "
                "vez del Wi-Fi, o al revés) o, en los Ajustes de Android, buscá DNS privado y poné one.one.one.one.")
#else
            ? T("Tu conexión no encuentra el servidor del online (falla el DNS). Probá cambiar el DNS de tu conexión a "
                "1.1.1.1 y 8.8.8.8 (en la configuración de red del escritorio), o conectarte con otra red (por ejemplo, "
                "los datos del celular).")
#endif
        : lobby_.link_error == "connect" || lobby_.link_error == "timeout"
            ? T("Tu conexión no llega al servidor del online: puede ser un firewall, un antivirus o tu proveedor de "
                "internet. Probá con otra red (por ejemplo, los datos del celular) o una VPN, y contanos qué proveedor "
                "tenés.")
        : lobby_.link_error == "tls"
#if defined(_WIN32)
            ? T("No se pudo verificar la conexión segura con el servidor. Revisá que la fecha y la hora de la PC estén "
                "bien y que Windows esté actualizado (sus certificados). Un antivirus que revisa las conexiones también "
                "puede causarlo.")
#elif defined(__ANDROID__)
            ? T("No se pudo verificar la conexión segura con el servidor. Revisá que la fecha y la hora del celular estén "
                "bien.")
#else
            ? T("No se pudo verificar la conexión segura con el servidor. Revisá que la fecha y la hora de la PC estén "
                "bien y que el sistema esté actualizado (sus certificados: el paquete ca-certificates).")
#endif
        : lobby_.link_error == "http" ? T("El servidor del online respondió con un error: probá de nuevo en un rato.")
                                      : T("No se pudo conectar con el servidor del online.");
    const float w = ImGui::GetContentRegionAvail().x, height = std::round(U(34.0f));
    const float button = ButtonWidth(T("Copiar diagnóstico"), height);
    ImDrawList* list = ImGui::GetWindowDrawList();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float pad = U(14.0f), text_w = w - button - pad * 3.0f;
    const float text_h = Paragraph(nullptr, Face::kRegular, U(15.5f), at, text_w, 0, help);
    const float h = std::max(text_h, height) + pad * 1.4f;
    list->AddRectFilled(at, ImVec2(at.x + w, at.y + h), IM_COL32(120, 20, 12, 110));
    list->AddRectFilled(at, ImVec2(at.x + U(3.0f), at.y + h), color::kBad);
    Paragraph(list, Face::kRegular, U(15.5f), ImVec2(at.x + pad, at.y + (h - text_h) * 0.5f), text_w, color::kText, help);
    ImGui::SetCursorScreenPos(ImVec2(at.x + w - button - pad * 0.7f, at.y + (h - height) * 0.5f));
    if (Button("##diagnosis", T("Copiar diagnóstico"), ImVec2(button, height))) {
      ImGui::SetClipboardText(fmt::format("mk9-lauta {} - lobby {} - {} (WinHTTP {}, HTTP {})", MK9_LAUTA_VERSION_TEXT,
                                          rex::cvar::GetFlagByName("mk9_lobby_url"), lobby_.link_error, lobby_.link_code,
                                          lobby_.link_status)
                                  .c_str());
    }
    ImGui::SetCursorScreenPos(at);
    ImGui::Dummy(ImVec2(w, h));
  }

  // mk9-lauta (2026-11-10): quick match picks, of the rooms waiting, the one with the shortest round trip to expect
  // (then the one waiting longest), leaving out the silenced players'; with none, the lobby's own quick match (it opens
  // a room for the next one who looks).
  // mk9-lauta (2026-11-17): four: the rooms of four alone (two against two), and with none a new public one of four;
  // two: the others (one against one), and with none the lobby's own quick match.
  const lobby::Room* Best(const std::function<bool(const lobby::Room&)>& fits) const {
    const lobby::Room* best = nullptr;
    double best_ms = 0;
    for (const lobby::Room& r : lobby_.rooms) {
      if (r.playing || session::IsBlocked(r.host) || !fits(r)) continue;
      double ms = flags::EstimatedRoundTripMs(flags::Mine(), r.country);
      if (ms <= 0) ms = 200;  // a country not said: as a far one
      if (!best || ms < best_ms - 15 || (std::abs(ms - best_ms) <= 15 && r.since < best->since)) {
        best = &r;
        best_ms = ms;
      }
    }
    return best;
  }
  void QuickMatch(int people = 2) {
    const lobby::Room* best = Best([&](const lobby::Room& r) {
      const bool four = r.title.rfind(room::kFourTitle, 0) == 0;
      return four == (people == 4) && r.title.rfind(room::kKothTitle, 0) != 0;
    });
    if (best) {
      room::JoinRoom(best->code, people);
    } else if (people == 4) {
      room::CreateRoom(true, 4);
    } else {
      room::QuickMatch();
    }
  }
  // mk9-lauta (2026-12-22): King of the Hill too: the waiting room nearest, or a new public one.
  void QuickKoth() {
    const lobby::Room* best = Best([](const lobby::Room& r) { return r.title.rfind(room::kKothTitle, 0) == 0; });
    if (best) room::JoinRoom(best->code);
    else room::CreateRoom(true, 4, true);
  }

  // --- the page: the room ----------------------------------------------------------------------------------------------

  struct Person {
    std::string name, country, picture, fighter;
    int won = -1, lost = -1, streak = 0;
    bool me = false, host = false, ready = false, here = true;
    int players = 1;
  };

  Person Mine() {
    const stats::Summary& own = Totals();
    Person p;
    p.name = room_.me.empty() ? Me() : room_.me;
    p.country = flags::Mine();
    p.picture = avatars::MineHash();
    p.fighter = own.characters.empty() ? std::string() : own.characters[0].first;
    p.won = own.won;
    p.lost = own.lost;
    p.streak = own.streak;
    p.me = true;
    p.host = room_.host;
    p.ready = room_.my_ready;
    p.players = room_.my_players;
    return p;
  }
  Person Rival() {
    Person p;
    p.name = room_.other;
    p.country = room_.other_country;
    p.picture = avatars::ShowOthers() && !session::IsBlocked(room_.other) ? room_.other_avatar : std::string();
    p.won = room_.other_won;
    p.lost = room_.other_lost;
    p.streak = room_.other_streak;
    p.host = !room_.host;
    p.ready = room_.other_ready;
    p.here = !room_.other.empty();
    p.players = room_.other_players;
    p.fighter = FighterOf(room_.other);
    return p;
  }
  // The fighter a player plays most, from their profile (asked once when they come into the room: AskRival).
  std::string FighterOf(const std::string& name) {
    profiles::Card card;
    if (name.empty() || profiles::Get(name, &card) != profiles::Status::kHave || card.characters.empty()) return {};
    return card.characters[0].first;
  }
  void AskRival(const room::State& room) {
    if (room.phase != room::Phase::kTogether || room.in_session || room.other.empty()) return;
    if (asked_rival_ == room.other) return;
    asked_rival_ = room.other;
    profiles::Card card;
    if (profiles::Get(room.other, &card) != profiles::Status::kHave) profiles::Ask(room.other);
  }

  // One side of the room's versus: the ladder's frame, the fighter they play most at the outer side, the picture, the
  // name, the record and whether they are ready.
  void Side(const Person& p, const ImVec2& a, const ImVec2& b, bool right) {
    ImDrawList* list = ImGui::GetWindowDrawList();
    const float h = b.y - a.y, w = b.x - a.x;
    const ImVec2 in = FrameInset(), ia(a.x + in.x, a.y + in.y), ib(b.x - in.x, b.y - in.y);
    if (!p.here) {
      OrnateFrame(list, a, b, 0.42f);
      const float medal = h * 0.42f;
      Working(list, ImVec2((a.x + b.x) * 0.5f, a.y + h * 0.40f), medal);
      const std::string words = Upper(T("Esperando rival"));
      const float cap = U(18.0f);
      Words(list, ImVec2((a.x + b.x - WordsWidth(words, cap, kInkFaint)) * 0.5f, a.y + h * 0.72f), words, cap, kInkFaint);
      return;
    }
    OrnateFrame(list, a, b);
    StandBust(list, p.fighter, ia, ib, {.right = right, .height = h * 0.96f, .rise = true});
    // the texts on the inner side, over a shade
    const float shade = w * 0.58f;
    const ImU32 dark = IM_COL32(8, 3, 3, 170), none = IM_COL32(8, 3, 3, 0);
    if (right) list->AddRectFilledMultiColor(ia, ImVec2(a.x + shade, ib.y), dark, none, none, dark);
    else list->AddRectFilledMultiColor(ImVec2(b.x - shade, ia.y), ib, none, dark, dark, none);
    const bool low = h < U(160.0f);  // a phone's
    const float picture = std::round(std::min(h * (low ? 0.36f : 0.40f), U(92.0f))), pad = U(low ? 17.0f : 24.0f);
    const float edge = U(24.0f), px = right ? a.x + edge : b.x - edge - picture, py = a.y + pad;
    Portrait(list, p.picture, p.name, ImVec2(px, py), picture);
    const float room = w * 0.50f, size = U(16.0f);
    // aligned to the side of the picture
    const auto line = [&](float y, const std::string& text, ImU32 color, Face face = Face::kRegular) {
      const float width = std::min(room, TextWidth(face, size, text));
      Text(list, face, size, ImVec2(right ? px : px + picture - width, y), color, text, room, true);
    };
    float y = py + picture + U(low ? 7.0f : 12.0f);
    const float cap = [&] {
      float c = U(low ? 18.0f : 22.0f);
      const float wide = WordsWidth(p.name, c, kInkTitle);
      return wide > room ? c * std::max(0.6f, room / wide) : c;
    }();
    const float name_w = WordsWidth(p.name, cap, kInkTitle);
    Words(list, ImVec2(right ? px : px + picture - name_w, y), p.name, cap, kInkTitle);
    y += U(low ? 24.0f : 34.0f);
    {
      const std::string country = flags::Name(p.country);
      const float flag = size * 0.92f, fw = flags::Known(p.country) ? std::round(flag * 40.0f / 30.0f) + U(7.0f) : 0.0f;
      const float width = fw + TextWidth(Face::kRegular, size, country);
      const float x = right ? px : px + picture - width;
      Flag(list, p.country, ImVec2(x, y + size * 0.14f), flag);
      Text(list, Face::kRegular, size, ImVec2(x + fw, y), color::kText, country, 0, true);
    }
    y += U(23.0f);
    if (const std::string record = RecordText(p.won, p.lost, p.streak); !record.empty() && y + size < ib.y) {
      line(y, record, color::kGold, Face::kStrong);
    }
    // ready or not, beside the picture on the outer side
    if (room_.phase == room::Phase::kTogether) {
      const float mark = U(26.0f), gap = U(8.0f), words_cap = U(w < U(440.0f) ? 14.5f : 17.0f);
      const std::string words = Upper(T(p.ready ? "Listo" : "Preparándose"));
      const float width = WordsWidth(words, words_cap, kInkGood);
      const float x = right ? px + picture + U(16.0f) : px - U(16.0f) - width - (p.ready ? mark + gap : 0.0f);
      const float cy = py + picture * 0.5f + (low && p.host ? U(9.0f) : 0.0f);  // (the host's word is over it)
      if (p.ready) {
        const ImVec2 m(right ? x : x, cy - mark * 0.5f);
        ui::Draw(list, Art::kCheck, m, ImVec2(m.x + mark, m.y + mark));
      }
      Words(list, ImVec2(x + (p.ready ? mark + gap : 0.0f), cy - words_cap * 0.5f), words, words_cap, p.ready ? kInkGood : kInkFaint);
      if (p.host) {
        const std::string host = T(p.me ? "Host (vos)" : "Host");
        const float hs = U(14.0f), hw = TextWidth(Face::kRegular, hs, host);
        Text(list, Face::kRegular, hs, ImVec2(right ? x : px - U(16.0f) - hw, py + U(1.0f)), color::kMuted, host, 0, true);
      }
    }
    if (p.players == 2) line(ib.y - size * 1.7f, T("Son dos jugadores"), color::kWarn);
    if (!p.me) {
      ImGui::SetCursorScreenPos(a);
      if (ui::Pressable("##rival", ImVec2(w, h))) OpenProfile(p.name, p.country);
      if (ItemLit()) {
        list->AddRect(ia, ib, Fade(color::kGold, 0.8f), 0, 0, U(1.5f));
        if (ImGui::IsItemHovered()) {
          ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
          Hint(T("Ver perfil"));
        }
      }
    }
  }

  // The code with its button, the room's kind and the way out, across the page's top.
  void RoomBar() {
    ImDrawList* list = ImGui::GetWindowDrawList();
    const float w = ImGui::GetContentRegionAvail().x, h = std::round(U(hub::Narrow() ? 36.0f : 40.0f));
    const ImVec2 at = ImGui::GetCursorScreenPos();
    float x = at.x;
    if (!room_.code.empty()) {
      const float cap = std::round(U(22.0f));
      x += Text(list, Face::kRegular, U(16.0f), ImVec2(x, at.y + (h - U(20.0f)) * 0.5f), color::kMuted, T("Código")) + U(12.0f);
      Ink ink = kInkHeading;
      ink.tracking = 0.12f;
      x += Words(list, ImVec2(x, at.y + (h - cap) * 0.5f), room_.code, cap, ink) + U(12.0f);
      const bool copied = ImGui::GetTime() - copied_at_ < 2.0;
      const char* label = T(copied ? "¡Copiado!" : "Copiar");
      const ImVec2 size(ButtonWidth(T("¡Copiado!"), U(32.0f), ButtonKind::kNormal), std::round(U(32.0f)));
      ImGui::SetCursorScreenPos(ImVec2(x, at.y + (h - size.y) * 0.5f));
      if (Button("##copy", label, size)) {
        ImGui::SetClipboardText(room_.code.c_str());
        copied_at_ = ImGui::GetTime();
      }
      x += size.x + U(18.0f);
    }
    const float tag = U(24.0f), ty = at.y + (h - tag) * 0.5f;
    if (room_.host) {  // (its guests are not told which)
      x += Tag(list, ImVec2(x, ty), tag, T(room_.open ? "PÚBLICA" : "PRIVADA"), room_.open ? color::kGood : color::kMuted) + U(8.0f);
    }
    Tag(list, ImVec2(x, ty), tag, T(room_.koth ? "REY DE LA COLINA" : room_.capacity == 4 ? "2 CONTRA 2" : "1 CONTRA 1"),
        color::kGold);
    const float out = ButtonWidth(T("Salir de la sala"), h, ButtonKind::kDanger);
    ImGui::SetCursorScreenPos(ImVec2(at.x + w - out, at.y));
    if (room_.phase != room::Phase::kStarting &&
        Button("##leave", T("Salir de la sala"), ImVec2(out, h), ButtonKind::kDanger)) {
      room::Leave();
    }
    ImGui::SetCursorScreenPos(at);
    ImGui::Dummy(ImVec2(w, h));
  }

  void DrawRoom() {
    ImDrawList* list = ImGui::GetWindowDrawList();
    const bool narrow = hub::Narrow();
    HoldFocus(room_.phase == room::Phase::kTogether);  // a controller comes in at "Estoy listo"
    RoomBar();
    const float w = ImGui::GetContentRegionAvail().x;
    if (room_.capacity == 4) {
      DrawFour(w);
    } else {
      // the two, facing each other
      const float h = std::round(narrow ? U(132.0f) : std::clamp(ImGui::GetContentRegionAvail().y * 0.42f, U(170.0f), U(290.0f)));
      const float middle = std::round(U(narrow ? 84.0f : 132.0f)), side = std::floor((w - middle) * 0.5f);
      const ImVec2 at = ImGui::GetCursorScreenPos();
      const Person left = room_.host ? Mine() : Rival(), right = room_.host ? Rival() : Mine();
      const float cap = std::round(U(narrow ? 34.0f : 52.0f)), vw = WordsWidth("VS", cap, kInkTitle);
      const ImVec2 c(at.x + w * 0.5f, at.y + h * 0.46f);
      ui::Draw(list, Art::kLight, ImVec2(c.x - middle * 1.3f, c.y - h * 0.62f), ImVec2(c.x + middle * 1.3f, c.y + h * 0.62f), IM_COL32(255, 96, 24, 200));
      ImGui::PushID("left");
      Side(left, at, ImVec2(at.x + side, at.y + h), false);
      ImGui::PopID();
      ImGui::PushID("right");
      Side(right, ImVec2(at.x + w - side, at.y), ImVec2(at.x + w, at.y + h), true);
      ImGui::PopID();
      Words(list, ImVec2(c.x - vw * 0.5f, c.y - cap * 0.5f), "VS", cap, kInkTitle);
      if (const double ms = flags::EstimatedRoundTripMs(flags::Mine(), room_.other_country); ms > 0 && !room_.other.empty()) {
        const float bars = U(16.0f), size = U(15.0f);
        const std::string text = fmt::format("~{:.0f} ms", ms);
        const float width = SignalWidth(bars) + U(8.0f) + TextWidth(Face::kStrong, size, text);
        const ImVec2 p(c.x - width * 0.5f, c.y + cap * 0.95f);
        Signal(list, p, bars, QualityOf(ms));
        Text(list, Face::kStrong, size, ImVec2(p.x + SignalWidth(bars) + U(8.0f), p.y - U(1.0f)), PingColor(QualityOf(ms)), text);
      }
      ImGui::SetCursorScreenPos(at);
      ImGui::Dummy(ImVec2(w, h));
    }
    DrawReady(w);
    HoldFocus(false);
    DrawRoomChat(ImGui::GetContentRegionAvail().y);
  }

  // The room's button (ready, or the host's start) and what goes with it.
  void DrawReady(float w) {
    ImDrawList* list = ImGui::GetWindowDrawList();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float h = std::round(U(hub::Narrow() ? 46.0f : 52.0f));
    if (room_.phase == room::Phase::kStarting) {
      Working(list, ImVec2(at.x + h * 0.5f, at.y + h * 0.5f), h);
      Words(list, ImVec2(at.x + h * 1.3f, at.y + (h - U(20.0f)) * 0.5f), Upper(T("Arrancando la pelea")), U(20.0f), kInkGood);
      ImGui::Dummy(ImVec2(w, h));
      return;
    }
    if (room_.phase != room::Phase::kTogether) {
      Text(list, Face::kRegular, U(17.0f), ImVec2(at.x, at.y + U(4.0f)), color::kMuted,
           room_.status.empty() ? std::string(T("Pasale el código a tu rival, o esperá: si la sala es pública, aparece en la lista."))
                                : room_.status, w);
      ImGui::Dummy(ImVec2(w, U(30.0f)));
      return;
    }
    HoldFocus(false);
    const char* ready = T(room_.my_ready ? "Cancelar" : "Estoy listo");
    const float rw = std::max(U(220.0f), ButtonWidth(T("Estoy listo"), h, ButtonKind::kPrimary));
    if (Button("##ready", ready, ImVec2(rw, h), room_.my_ready ? ButtonKind::kNormal : ButtonKind::kPrimary)) {
      room::SetReady(!room_.my_ready);
    }
    float x = at.x + rw + U(14.0f);
    if (room_.capacity == 4 && room_.host) {
      // mk9-lauta (2026-11-17): the host starts it, once everyone in it is ready (two to four people)
      const float sw = ButtonWidth(T("Empezar la pelea"), h, ButtonKind::kPrimary);
      ImGui::SetCursorScreenPos(ImVec2(x, at.y));
      if (Button("##start", T("Empezar la pelea"), ImVec2(sw, h), ButtonKind::kPrimary, room_.can_start)) room::Start();
      x += sw + U(14.0f);
    }
    // two at this PC (two against two with four players: two at each PC); not in King of the Hill
    float right = at.x + w;
    if (!room_.koth) {
      const char* label = T("Somos dos acá");
      const float size = U(16.0f), sw = std::round(TextWidth(Face::kRegular, size, label) + U(70.0f));
      right = at.x + w - sw;
      bool two = room_.my_players == 2;
      ImGui::SetCursorScreenPos(ImVec2(right, at.y + (h - std::round(U(36.0f))) * 0.5f));
      ImGui::BeginDisabled(room_.my_ready);
      if (Switch("##two", &two, ImVec2(sw, std::round(U(36.0f))), true)) room::SetPlayers(two ? 2 : 1);
      if (ImGui::IsItemHovered()) {
        Hint(T("El mando 1 es uno y el mando 2 (o el teclado como jugador 2, en Opciones > Controles) es el otro. Si del "
               "otro lado también son dos, juegan los cuatro en 4 JUGADORES > MODO VERSUS."));
      }
      ImGui::EndDisabled();
      Text(list, Face::kRegular, size, ImVec2(right, at.y + (h - size * 1.25f) * 0.5f), color::kMuted, label);
    } else {
      const char* label = T("Estoy AFK (miro sin pelear)");
      const float size = U(16.0f), sw = std::round(TextWidth(Face::kRegular, size, label) + U(70.0f));
      right = at.x + w - sw;
      AfkSwitch(ImVec2(right, at.y + (h - std::round(U(36.0f))) * 0.5f), sw, label);
    }
    const char* note = room_.capacity == 4
                           ? T(room_.host ? "Cuando estén todos listos, empezá: el juego arranca de nuevo ya conectado."
                                          : "Cuando estén todos listos, el host empieza la pelea.")
                           : T("Cuando los dos estén listos, el juego arranca de nuevo ya conectado.");
    const float size = U(16.0f), space = right - x - U(20.0f);
    if (space > U(120.0f)) {
      const float text_h = Paragraph(nullptr, Face::kRegular, size, at, space, 0, note);
      Paragraph(list, Face::kRegular, size, ImVec2(x, at.y + std::max(0.0f, (h - text_h) * 0.5f)), space, color::kMuted, note);
    }
    ImGui::SetCursorScreenPos(at);
    ImGui::Dummy(ImVec2(w, h));
    // the room's status says here what the cards show ("in the room of..."): only what does not let them fight
    if (room_.content_differs && !room_.content_why.empty()) Wrapped(room_.content_why, w, color::kWarn, 16.0f);
  }

  // mk9-lauta (2026-11-24): King of the Hill's AFK (netplay's mk9_net_afk): watching without fighting, to stream it.
  // Before the session the session's game takes it from here; in it, it counts from the next change of fighters.
  static void AfkSwitch(const ImVec2& at, float width, const char* label) {
    bool afk = rex::cvar::GetFlagByName("mk9_net_afk") == "true";
    ImGui::SetCursorScreenPos(at);
    if (Switch("##afk", &afk, ImVec2(width, std::round(U(36.0f))), true)) rex::cvar::SetFlagByName("mk9_net_afk", afk ? "true" : "false");
    if (ImGui::IsItemHovered()) {
      Hint(T("La fila te saltea hasta que lo saques. Si estás peleando, dejás tu lugar cuando termina esa pelea."));
    }
    const float size = U(16.0f);
    Text(ImGui::GetWindowDrawList(), Face::kRegular, size, ImVec2(at.x, at.y + (std::round(U(36.0f)) - size * 1.25f) * 0.5f),
         color::kMuted, label);
  }

  // The members of a room of four, one a row: everyone in it in its order (the host first) and who is ready, or in King
  // of the Hill's session who fights, who is king and the line.
  void DrawFour(float w) {
    const netplay::SessionInfo info = room_.koth && room_.in_session ? netplay::Info() : netplay::SessionInfo{};
    for (int i = 0; i < 4; ++i) {
      const bool two_columns = w > U(800.0f);
      const float gap = std::round(U(12.0f)), cw = two_columns ? std::floor((w - gap) * 0.5f) : w;
      if (two_columns && i % 2) ImGui::SameLine(0, gap);
      const room::Member* m = i < int(room_.members.size()) ? &room_.members[size_t(i)] : nullptr;
      ImGui::PushID(i);
      MemberRow(m, info, i == 0, ImVec2(cw, std::round(U(two_columns && !hub::Narrow() ? 84.0f : 64.0f))));
      ImGui::PopID();
    }
  }

  void MemberRow(const room::Member* m, const netplay::SessionInfo& info, bool host, const ImVec2& size) {
    ImDrawList* list = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + size.x, a.y + size.y);
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, !m || m->me);
    const bool pressed = ui::Pressable("##member", size);
    ImGui::PopItemFlag();
    const bool lit = m && !m->me && ItemLit();
    if (!m) {
      list->AddRectFilled(a, b, IM_COL32(255, 214, 170, 8));
      list->AddRect(a, b, IM_COL32(126, 86, 44, 90));
      const std::string words = Upper(T("Lugar libre"));
      const float cap = U(15.0f);
      Words(list, ImVec2((a.x + b.x - WordsWidth(words, cap, kInkFaint)) * 0.5f, (a.y + b.y - cap) * 0.5f), words, cap, kInkFaint);
      return;
    }
    list->AddRectFilledMultiColor(a, b, IM_COL32(54, 18, 12, 220), IM_COL32(20, 8, 7, 220), IM_COL32(12, 5, 5, 220),
                                  IM_COL32(34, 11, 8, 220));
    const std::string fighter = m->me ? (Totals().characters.empty() ? std::string() : Totals().characters[0].first)
                                      : FighterOf(m->name);
    StandBust(list, fighter, a, b, {.height = size.y * 1.6f, .sink = size.y * 0.55f, .tint = IM_COL32(255, 255, 255, 180)});
    list->AddRect(a, b, lit ? color::kGold : IM_COL32(150, 104, 54, 190), 0, 0, std::max(1.0f, U(1.0f)));
    const float picture = size.y - U(18.0f), pad = U(9.0f);
    const std::string hash = m->me ? avatars::MineHash()
                                   : avatars::ShowOthers() && !session::IsBlocked(m->name) ? m->avatar : std::string();
    const std::string name = m->me ? (room_.me.empty() ? Me() : room_.me) : m->name;
    Portrait(list, hash, name, ImVec2(a.x + pad, a.y + pad), picture);
    float x = a.x + pad + picture + U(14.0f);
    const float middle = (a.y + b.y) * 0.5f;
    const float cap = U(18.0f), under = U(15.0f), room = b.x - size.y * 1.4f - x;
    Words(list, ImVec2(x, middle - cap * 1.12f), name, cap, kInkHeading);
    float ux = x;
    const std::string country = m->me ? flags::Mine() : m->country;
    if (const float fw = Flag(list, country, ImVec2(ux, middle + under * 0.36f), under * 0.86f); fw > 0) ux += fw + U(8.0f);
    std::string say;
    ImU32 ink = color::kMuted;
    if (info.koth) {
      const int machine = MachineOf(info, m->id);
      const int side = machine < 0 ? -1 : machine == info.koth_seat[0] ? 0 : machine == info.koth_seat[1] ? 1 : -1;
      if (side >= 0) {
        say = Tf("pelea (jugador {})", side + 1);
        ink = color::kGold;
      } else {
        const auto at = std::find(info.koth_line.begin(), info.koth_line.end(), machine);
        say = at == info.koth_line.end() ? std::string("-") : Tf("{}° en la fila", int(at - info.koth_line.begin()) + 1);
      }
      if (machine >= 0 && (info.koth_afk & (1u << machine))) say += " · AFK";
      if (machine >= 0 && machine == info.koth_king) {
        say += Tf(" · rey, {} seguidas", info.koth_streak);
        const float crown = U(34.0f);
        ui::Draw(list, Art::kBadgeKing, ImVec2(b.x - crown - U(10.0f), a.y + U(8.0f)), ImVec2(b.x - U(10.0f), a.y + U(8.0f) + crown));
      }
    } else {
      say = T(m->ready ? "Listo" : "Preparándose");
      ink = m->ready ? color::kGood : color::kFaint;
      if (host) say += std::string(" · ") + T("host");
      if (m->players == 2) say += T(" · son dos jugadores");
    }
    Text(list, Face::kStrong, under, ImVec2(ux, middle + under * 0.24f), ink, say, room, true);
    if (pressed && !m->me) OpenProfile(m->name, m->country);
    if (lit && ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  }

  // The room while its game runs, in the panel at the right (hub.cpp Drawer): who plays, the connection, the chat and
  // the way out.
  void DrawSession() {
    ImDrawList* list = ImGui::GetWindowDrawList();
    const float w = ImGui::GetContentRegionAvail().x;
    if (room_.phase == room::Phase::kWatching) {
      Heading(T(room_.watching ? "Mirando" : "Pidiendo la partida"), w, room_.code.c_str());
      if (room_.watching) {
        for (int i = 0; i < 2; ++i) {
          const std::string& name = i ? room_.p2 : room_.p1;
          const std::string& country = i ? room_.p2_country : room_.p1_country;
          const ImVec2 at = ImGui::GetCursorScreenPos();
          const float size = U(46.0f);
          Portrait(list, avatars::ShowOthers() ? (i ? room_.p2_avatar : room_.p1_avatar) : std::string(), name, at, size);
          Words(list, ImVec2(at.x + size + U(14.0f), at.y + U(3.0f)), name, U(17.0f), kInkHeading);
          Flag(list, country, ImVec2(at.x + size + U(14.0f), at.y + U(29.0f)), U(14.0f));
          ImGui::Dummy(ImVec2(w, size));
        }
      }
      const float h = std::round(U(46.0f));
      if (Button("##unwatch", T("Dejar de mirar"), ImVec2(w, h), ButtonKind::kDanger)) session::Back();
      return;
    }
    const netplay::SessionInfo info = netplay::Info();
    if (room_.capacity == 4) {
      DrawFour(w);
    } else {
      const bool beside = w > U(700.0f);
      int n = 0;
      for (const Person& p : {room_.host ? Mine() : Rival(), room_.host ? Rival() : Mine()}) {
        const float between = std::round(U(12.0f));
        if (beside && n++) ImGui::SameLine(0, between);
        ImGui::PushID(p.name.c_str());
        const ImVec2 a = ImGui::GetCursorScreenPos();
        const ImVec2 size(beside ? std::floor((w - between) * 0.5f) : w, std::round(U(72.0f)));
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav, p.me);  // (one's own does nothing: a controller goes past it)
        const bool pressed = ui::Pressable("##person", size) && !p.me;
        ImGui::PopItemFlag();
        const bool lit = !p.me && ItemLit();
        const ImVec2 b(a.x + size.x, a.y + size.y);
        list->AddRectFilledMultiColor(a, b, IM_COL32(70, 20, 12, 210), IM_COL32(20, 8, 7, 200), IM_COL32(12, 5, 5, 200),
                                      IM_COL32(40, 12, 8, 210));
        StandBust(list, p.fighter, a, b, {.height = size.y * 1.65f, .sink = size.y * 0.6f, .tint = IM_COL32(255, 255, 255, 190)});
        list->AddRect(a, b, lit ? color::kGold : IM_COL32(150, 104, 54, 190), 0, 0, std::max(1.0f, U(1.0f)));
        const float picture = size.y - U(16.0f), x = a.x + picture + U(22.0f);
        Portrait(list, p.picture, p.name, ImVec2(a.x + U(8.0f), a.y + U(8.0f)), picture);
        Words(list, ImVec2(x, a.y + U(14.0f)), p.name, U(18.0f), kInkHeading);
        const float fw = Flag(list, p.country, ImVec2(x, a.y + U(44.0f)), U(14.0f));
        Text(list, Face::kStrong, U(15.0f), ImVec2(x + fw + U(8.0f), a.y + U(41.0f)), color::kGold,
             RecordText(p.won, p.lost, p.streak), size.x * 0.5f, true);
        if (pressed) OpenProfile(p.name, p.country);
        ImGui::PopID();
      }
    }
    // the connection
    if (info.active) {
      const ImVec2 at = ImGui::GetCursorScreenPos();
      const float bars = U(20.0f), size = U(15.5f);
      Signal(list, ImVec2(at.x, at.y + U(3.0f)), bars, Quality(info));
      const float x = at.x + SignalWidth(bars) + U(12.0f);
      Text(list, Face::kStrong, size, ImVec2(x, at.y), color::kText, ConnectionText(info), w - (x - at.x));
      Text(list, Face::kRegular, size * 0.94f, ImVec2(x, at.y + size * 1.35f), color::kMuted,
           info.rollback ? Tf("Pelea con rollback · retraso {}", info.delay) : std::string(T("Menús en lockstep")), w - (x - at.x));
      ImGui::Dummy(ImVec2(w, size * 2.8f));
    }
    // how to go on from here, while the menus are the ones on screen
    std::string help;
    if (info.koth) {
      const bool afk = info.koth_afk & (1u << info.player);
      help = LocalSide(info) < 0 ? T(afk ? "Estás AFK: mirás sin pelear." : "Mirás esta pelea: esperá tu turno en la fila.")
                                 : T("El que pierde va al final de la fila y entra el siguiente.");
    } else if (!info.in_fight) {
      const int people = info.local_players + info.peer_players;
      help = people == 4   ? T("Los cuatro: en el menú principal, RB hasta 4 JUGADORES > MODO VERSUS. En ELIGE TU EQUIPO cada "
                               "uno mueve su mando a un lado y aprieta A; el relevo es con LB.")
             : people == 3 ? T("Los tres: en el menú principal, RB hasta 3 JUGADORES > MODO VERSUS. En ELIGE TU EQUIPO cada "
                               "uno mueve su mando a un lado y aprieta A; el que queda solo elige dos luchadores.")
                           : T("El host lleva los menús hasta VERSUS; el rival entra con START y cada uno elige su luchador.");
    }
    if (!help.empty()) Wrapped(help, w, color::kMuted, 15.5f);
    if (info.koth) {
      const ImVec2 at = ImGui::GetCursorScreenPos();
      AfkSwitch(at, w, T("Estoy AFK (miro sin pelear)"));
      ImGui::SetCursorScreenPos(at);
      ImGui::Dummy(ImVec2(w, std::round(U(36.0f))));
    }
    const float h = std::round(U(46.0f)), gap = ImGui::GetStyle().ItemSpacing.y;
    DrawRoomChat(ImGui::GetContentRegionAvail().y - h - gap);
    if (Button("##end", T("Terminar la sesión"), ImVec2(w, h), ButtonKind::kDanger)) Leave();
  }

  // --- the chats -------------------------------------------------------------------------------------------------------

  struct Chat {
    char text[220] = {};
    size_t lines = 0;
    bool jump = true;
  };

  // The messages and the field below, in `height`. A click on a name opens its menu.
  // names: a controller stops at the names of who wrote (the lobby's chat); in a room they are the cards above it.
  void DrawMessages(const char* id, const std::vector<Message>& messages, Chat& chat, bool enabled, float height, bool names,
                    const char* hint, const std::function<void(const std::string&)>& say) {
    ImGui::PushID(id);
    const float field = std::round(U(18.0f) + U(20.0f) + U(4.0f)), gap = ImGui::GetStyle().ItemSpacing.y;
    ImDrawList* outer = ImGui::GetWindowDrawList();
    const float w = ImGui::GetContentRegionAvail().x, box = std::max(U(hub::Narrow() ? 36.0f : 60.0f), height - field - gap);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    outer->AddRectFilled(at, ImVec2(at.x + w, at.y + box), IM_COL32(4, 2, 2, 130));
    outer->AddRect(at, ImVec2(at.x + w, at.y + box), IM_COL32(126, 86, 44, 90));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(U(16.0f), U(hub::Narrow() ? 7.0f : 12.0f)));
    HoldFocus(true);  // the names: a controller comes in at the field
    ImGui::PushItemFlag(ImGuiItemFlags_NoTabStop, true);
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, !names);
    if (ImGui::BeginChild("##lines", ImVec2(w, box), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened,
                          ImGuiWindowFlags_NoBackground)) {
      overlay_input::PageScroll();  // LT / RT: a page (F2 of the plan)
      ImDrawList* list = ImGui::GetWindowDrawList();
      const float size = U(17.0f), step = std::round(size * 1.28f), small = U(13.5f);
      ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, U(5.0f)));
      int n = 0;
      for (const Message& m : messages) {
        ImGui::PushID(n++);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float width = ImGui::GetContentRegionAvail().x;
        if (m.kind == Message::kSystem) {
          const float text_w = std::min(width, TextWidth(Face::kRegular, size * 0.94f, m.text));
          const float h = Paragraph(list, Face::kRegular, size * 0.94f, ImVec2(p.x + U(14.0f), p.y), width - U(14.0f), color::kFaint, m.text);
          list->AddQuadFilled(ImVec2(p.x + U(4.0f), p.y + step * 0.30f), ImVec2(p.x + U(8.0f), p.y + step * 0.50f),
                              ImVec2(p.x + U(4.0f), p.y + step * 0.70f), ImVec2(p.x, p.y + step * 0.50f), Fade(color::kGoldDim, 0.9f));
          ImGui::Dummy(ImVec2(text_w, h));
          ImGui::PopID();
          continue;
        }
        float x = p.x;
        if (m.at > 0) {
          Text(list, Face::kRegular, small, ImVec2(x, p.y + (size - small) * 0.9f), color::kFaint, Clock24(m.at));
          x += U(46.0f);
        }
        if (const float fw = Flag(list, m.country, ImVec2(x, p.y + size * 0.18f), size * 0.86f); fw > 0) x += fw + U(8.0f);
        if (m.kind == Message::kStaff) x += Tag(list, ImVec2(x, p.y + size * 0.10f), size * 1.05f, "STAFF", color::kGold, true) + U(7.0f);
        const ImU32 ink = m.kind == Message::kMine ? color::kEmber : m.kind == Message::kStaff ? color::kGold : IM_COL32(236, 200, 150, 255);
        const float name = TextWidth(Face::kStrong, size, m.name);
        ImGui::SetCursorScreenPos(ImVec2(x, p.y));
        const bool other = m.kind != Message::kMine && !m.name.empty();
        if (other && ui::Pressable("##name", ImVec2(std::max(1.0f, name), step))) {
          person_ = m.name;
          person_country_ = m.country;
          ImGui::OpenPopup("##person");
        }
        if (other && ItemLit()) {
          list->AddLine(ImVec2(x, p.y + step - 1), ImVec2(x + name, p.y + step - 1), ink);
          if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        }
        if (other) DrawPerson();
        x += Text(list, Face::kStrong, size, ImVec2(x, p.y), ink, m.name) + U(10.0f);
        const float h = Paragraph(list, Face::kRegular, size, ImVec2(x, p.y), p.x + width - x, color::kText, m.text);
        ImGui::SetCursorScreenPos(p);
        ImGui::Dummy(ImVec2(width, h));
        ImGui::PopID();
      }
      ImGui::PopStyleVar();
      // the newest in sight, unless the player went up to read
      if (messages.size() != chat.lines) {
        if (chat.jump || ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - U(40.0f)) ImGui::SetScrollHereY(1.0f);
        chat.lines = messages.size();
        chat.jump = false;
      }
    }
    ImGui::EndChild();
    ImGui::PopItemFlag();
    ImGui::PopItemFlag();
    HoldFocus(false);
    ImGui::PopStyleVar();
    ImGui::BeginDisabled(!enabled);
    const float button = ButtonWidth(T("Enviar"), field);
    const bool enter = Field("##say", hint, chat.text, sizeof(chat.text), w - button - ImGui::GetStyle().ItemSpacing.x,
                             ImGuiInputTextFlags_EnterReturnsTrue);
    if (enter) ImGui::SetKeyboardFocusHere(-1);  // ready for the next one
    ImGui::SameLine();
    const bool send = Button("##send", T("Enviar"), ImVec2(button, ImGui::GetItemRectSize().y), ButtonKind::kNormal, enabled);
    if ((enter || send) && enabled) {
      if (const std::string text = Trim(chat.text); !text.empty()) say(text);
      chat.text[0] = '\0';
    }
    ImGui::EndDisabled();
    ImGui::PopID();
  }

  void DrawPerson() {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(U(10.0f), U(10.0f)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(U(6.0f), U(6.0f)));
    if (ImGui::BeginPopup("##person")) {
      const float h = std::round(U(34.0f)), w = std::round(U(220.0f));
      const ImVec2 at = ImGui::GetCursorScreenPos();
      ImDrawList* list = ImGui::GetWindowDrawList();
      const float fw = Flag(list, person_country_, ImVec2(at.x + U(4.0f), at.y + U(5.0f)), U(14.0f));
      Text(list, Face::kStrong, U(17.0f), ImVec2(at.x + fw + U(12.0f), at.y), color::kGold, person_, w - fw - U(12.0f));
      ImGui::Dummy(ImVec2(w, U(26.0f)));
      if (Button("##profile", T("Ver perfil"), ImVec2(w, h))) {
        OpenProfile(person_, person_country_);
        ImGui::CloseCurrentPopup();
      }
      if (Button("##silence", T("Silenciar"), ImVec2(w, h), ButtonKind::kDanger)) {
        session::SetBlocked(person_, true);
        ImGui::CloseCurrentPopup();
      }
      if (ImGui::IsItemHovered()) Hint(T("No ver sus mensajes, sus salas ni su foto"));
      ImGui::EndPopup();
    }
    ImGui::PopStyleVar(2);
  }

  void DrawRoomChat(float height) {
    std::vector<Message> lines;
    for (const room::Line& l : room_.chat) {
      if (!l.system && l.name != room_.me && session::IsBlocked(l.name)) continue;
      lines.push_back({0, l.name, {}, l.text, l.system ? Message::kSystem : l.name == room_.me ? Message::kMine : Message::kOther});
    }
    const bool can = room_.phase == room::Phase::kTogether;
    DrawMessages("room", lines, room_chat_, can, height, false,
                 can ? T("Escribile a la sala") : T("El chat se abre cuando entra alguien"),
                 [](const std::string& text) { room::Say(text); });
  }

  void DrawGlobalChat() {
    HoldFocus(true);  // a controller comes in at the field (DrawMessages)
    std::vector<Message> lines;
    const std::string me = Me();
    for (const lobby::ChatLine& l : lobby_.chat) {
      if (session::IsBlocked(l.name)) continue;
      const bool system = l.id == 0 && l.name.empty();
      lines.push_back({l.at, l.name, l.country, l.text,
                       system ? Message::kSystem : l.name == me ? Message::kMine : l.staff ? Message::kStaff : Message::kOther});
    }
    // the players silenced on this machine, and taking it back
    const std::vector<std::string> blocked = session::Blocked();
    if (!blocked.empty()) {
      ImDrawList* list = ImGui::GetWindowDrawList();
      const float h = std::round(U(28.0f));
      const ImVec2 at = ImGui::GetCursorScreenPos();
      float x = at.x;
      x += Text(list, Face::kRegular, U(15.0f), ImVec2(x, at.y + U(5.0f)), color::kFaint, T("Silenciados:")) + U(10.0f);
      for (const std::string& name : blocked) {
        const std::string label = name + "  ×";
        const float bw = TextWidth(Face::kStrong, U(15.0f), label) + U(20.0f);
        if (x + bw > at.x + ImGui::GetContentRegionAvail().x) break;
        ImGui::SetCursorScreenPos(ImVec2(x, at.y));
        ImGui::PushID(name.c_str());
        if (ui::Pressable("##unblock", ImVec2(bw, h))) session::SetBlocked(name, false);
        const bool lit = ItemLit();
        if (ImGui::IsItemHovered()) Hint(T("Quitar silencio"));
        ImGui::PopID();
        list->AddRectFilled(ImVec2(x, at.y), ImVec2(x + bw, at.y + h), lit ? IM_COL32(120, 32, 16, 220) : IM_COL32(40, 22, 18, 220));
        Text(list, Face::kStrong, U(15.0f), ImVec2(x + U(10.0f), at.y + U(5.0f)), lit ? color::kText : color::kMuted, label);
        x += bw + U(8.0f);
      }
      ImGui::SetCursorScreenPos(at);
      ImGui::Dummy(ImVec2(ImGui::GetContentRegionAvail().x, h));
    }
    const float error = lobby_.error.empty() ? 0.0f : U(28.0f);
    DrawMessages("global", lines, global_chat_, lobby_.link == lobby::Link::kOnline, ImGui::GetContentRegionAvail().y - error, true,
                 T("Escribile a todos"), [](const std::string& text) { lobby::Chat(text); });
    if (!lobby_.error.empty()) Line(Face::kStrong, 15.5f, color::kBad, ErrorText(lobby_.error));
    hub::Note(lobby_.link == lobby::Link::kOnline ? Tf("{} en línea", lobby_.online).c_str() : "");
  }

  // --- the profiles ----------------------------------------------------------------------------------------------------

  // A number and what it counts, in the game's letters.
  static void Tile(ImDrawList* list, const ImVec2& a, const ImVec2& b, const std::string& value, const char* label, const Ink& ink) {
    list->AddRectFilledMultiColor(a, b, IM_COL32(44, 18, 13, 220), IM_COL32(44, 18, 13, 220), IM_COL32(16, 7, 6, 220),
                                  IM_COL32(16, 7, 6, 220));
    list->AddRect(a, b, IM_COL32(126, 86, 44, 150));
    const float h = b.y - a.y, cap = std::round(h * 0.38f), size = std::round(std::min(U(15.0f), h * 0.22f));
    Words(list, ImVec2((a.x + b.x - WordsWidth(value, cap, ink)) * 0.5f, a.y + h * 0.16f), value, cap, ink);
    Text(list, Face::kRegular, size, ImVec2((a.x + b.x - TextWidth(Face::kRegular, size, label)) * 0.5f, b.y - size * 1.65f),
         color::kMuted, label);
  }

  static void Tiles(int played, int won, int lost, int streak, float height) {
    const int decided = won + lost;
    struct One {
      std::string value;
      const char* label;
      const Ink* ink;
    };
    std::vector<One> tiles = {{std::to_string(played), T("Partidas"), &kInkButton},
                              {std::to_string(won), T("Ganadas"), &kInkGood},
                              {std::to_string(lost), T("Perdidas"), &kInkBad},
                              {decided > 0 ? fmt::format("{:.0f} %", 100.0 * won / decided) : std::string("-"), T("Efectividad"), &kInkHeading}};
    if (streak >= 0) tiles.push_back({std::to_string(streak), T("Racha"), streak >= 2 ? &kInkTitle : &kInkFaint});
    const float w = ImGui::GetContentRegionAvail().x, gap = U(10.0f);
    const float each = std::floor((w - gap * float(tiles.size() - 1)) / float(tiles.size()));
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImDrawList* list = ImGui::GetWindowDrawList();
    for (size_t i = 0; i < tiles.size(); ++i) {
      const float x = at.x + float(i) * (each + gap);
      Tile(list, ImVec2(x, at.y), ImVec2(x + each, at.y + height), tiles[i].value, tiles[i].label, *tiles[i].ink);
    }
    ImGui::Dummy(ImVec2(w, height));
  }

  // The fighters played most: their portraits, how many times and its share.
  static void Fighters(const std::vector<std::pair<std::string, int>>& fighters, float height) {
    const float w = ImGui::GetContentRegionAvail().x, gap = U(10.0f);
    const int count = std::min<int>(int(fighters.size()), w > U(760.0f) ? 5 : 4);
    if (count <= 0) return;
    const int slots = std::max(count, w > U(760.0f) ? 5 : 4);
    const float each = std::floor((w - gap * float(slots - 1)) / float(slots));
    int total = 0;
    for (const auto& [name, times] : fighters) total += times;
    ImDrawList* list = ImGui::GetWindowDrawList();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    for (int i = 0; i < count; ++i) {
      const auto& [name, times] = fighters[size_t(i)];
      const ImVec2 a(at.x + float(i) * (each + gap), at.y), b(a.x + each, a.y + height);
      list->AddRectFilledMultiColor(a, b, IM_COL32(18, 6, 5, 230), IM_COL32(18, 6, 5, 230), IM_COL32(118, 18, 8, 230), IM_COL32(118, 18, 8, 230));
      StandBust(list, name, a, b, {.height = height * 1.04f});
      list->PushClipRect(a, b, true);
      list->AddRectFilledMultiColor(a, ImVec2(a.x + each * 0.72f, b.y), IM_COL32(10, 3, 3, 215), IM_COL32(10, 3, 3, 0), IM_COL32(10, 3, 3, 0), IM_COL32(10, 3, 3, 215));
      list->PopClipRect();
      list->AddRect(a, b, i == 0 ? IM_COL32(222, 170, 88, 255) : IM_COL32(126, 86, 44, 170), 0, 0, std::max(1.0f, U(i == 0 ? 2.0f : 1.0f)));
      const float pad = U(10.0f), cap = std::round(std::min(U(17.0f), height * 0.16f));
      const std::string words = Upper(name);
      float c = cap;
      if (const float wide = WordsWidth(words, c, kInkHeading); wide > each - pad * 2) c *= (each - pad * 2) / wide;
      Words(list, ImVec2(a.x + pad, a.y + pad), words, c, kInkHeading);
      Text(list, Face::kStrong, U(15.0f), ImVec2(a.x + pad, a.y + pad + cap + U(8.0f)), color::kText,
           total > 0 ? Tf("{} · {} %", times, int(100.0 * times / total + 0.5)) : std::to_string(times), each - pad * 2, true);
    }
    ImGui::Dummy(ImVec2(w, height));
  }

  // The latest matches: the result, the two fighters and the rival (own: "Ganaste", else "Ganó"); pressing one opens
  // that rival's profile.
  void Matches(const char* id, const std::vector<profiles::Match>& matches, bool own, float height) {
    // (a phone: no height left for a list of its own, so the last ones go in the page, which scrolls)
    if (height < U(120.0f)) height = float(std::min<size_t>(matches.size(), 12)) * (std::round(U(46.0f)) + U(3.0f));
    if (!ImGui::BeginChild(id, ImVec2(0, height), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground)) {
      ImGui::EndChild();
      return;
    }
    overlay_input::PageScroll();
    ImDrawList* list = ImGui::GetWindowDrawList();
    const float w = ImGui::GetContentRegionAvail().x, h = std::round(U(46.0f)), face = h - U(10.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, U(3.0f)));
    int n = 0;
    for (const profiles::Match& m : matches) {
      const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
      ImGui::PushID(n);
      const bool pressed = ui::Pressable("##match", ImVec2(w, h)) && !m.rival.empty();
      const bool lit = ItemLit() && !m.rival.empty();
      ImGui::PopID();
      if (pressed) OpenProfile(m.rival, m.rival_country);
      if (lit && ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
      ++n;
      if (!ImGui::IsItemVisible()) continue;
      RowBack(list, a, b, n - 1, lit);
      const ImU32 result = m.result > 0 ? color::kGood : m.result < 0 ? color::kBad : color::kFaint;
      list->AddRectFilled(a, ImVec2(a.x + U(3.0f), b.y), result);
      const float middle = (a.y + b.y) * 0.5f, cap = std::round(U(15.0f));
      const std::string words = Upper(T(m.result > 0 ? (own ? "Ganaste" : "Ganó") : m.result < 0 ? (own ? "Perdiste" : "Perdió") : "Sin resultado"));
      Words(list, ImVec2(a.x + U(16.0f), middle - cap * 0.5f), words, cap, m.result > 0 ? kInkGood : m.result < 0 ? kInkBad : kInkFaint);
      float x = a.x + U(130.0f);
      for (int i = 0; i < 2; ++i) {
        const std::string& fighter = i ? m.theirs : m.mine;
        const ImVec2 p(x, a.y + U(5.0f));
        list->AddRectFilledMultiColor(p, ImVec2(p.x + face, p.y + face), IM_COL32(28, 10, 8, 255), IM_COL32(28, 10, 8, 255),
                                      IM_COL32(110, 18, 8, 255), IM_COL32(110, 18, 8, 255));
        DrawFace(list, fighter, p, face);
        list->AddRect(p, ImVec2(p.x + face, p.y + face), IM_COL32(150, 104, 54, 200));
        x += face + U(6.0f);
        if (i == 0) x += Text(list, Face::kRegular, U(13.0f), ImVec2(x + U(2.0f), middle - U(8.0f)), color::kFaint, "vs") + U(10.0f);
      }
      const float names = w * 0.26f;
      Text(list, Face::kRegular, U(16.0f), ImVec2(x + U(10.0f), middle - U(10.0f)), color::kMuted,
           m.mine + " vs " + m.theirs, names);
      x += names + U(26.0f);
      const float fw = Flag(list, m.rival_country, ImVec2(x, middle - U(7.0f)), U(14.0f));
      Text(list, Face::kStrong, U(16.5f), ImVec2(x + (fw > 0 ? fw + U(8.0f) : 0), middle - U(10.5f)), color::kText, m.rival,
           b.x - U(120.0f) - x);
      const std::tm local = mk9::platform::LocalTime(std::time_t(m.at));
      const std::string when = fmt::format("{:02d}/{:02d} {:02d}:{:02d}", local.tm_mday, local.tm_mon + 1, local.tm_hour, local.tm_min);
      const float ws = U(14.5f);
      Text(list, Face::kRegular, ws, ImVec2(b.x - TextWidth(Face::kRegular, ws, when) - U(14.0f), middle - ws * 0.62f), color::kFaint, when);
    }
    ImGui::PopStyleVar();
    ImGui::EndChild();
  }

  void DrawProfile() {
    ImDrawList* list = ImGui::GetWindowDrawList();
    const stats::Summary& own = Totals();
    const std::string me = Me(), mine = avatars::MineHash();
    const float w = ImGui::GetContentRegionAvail().x, h = std::round(U(136.0f));
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
    OrnateFrame(list, a, b);
    const float picture = h - U(40.0f);
    const ImVec2 in = FrameInset();
    if (!own.characters.empty()) {
      StandBust(list, own.characters[0].first, ImVec2(a.x + in.x, a.y + in.y), ImVec2(b.x - in.x, b.y - in.y), {.height = h * 0.94f, .rise = true});
    }
    const ImVec2 p(a.x + U(26.0f), a.y + U(20.0f));
    Portrait(list, mine, me, p, picture);
    const float x = p.x + picture + U(20.0f), room = b.x - h * 1.3f - x;
    if (editing_name_) {
      ImGui::SetCursorScreenPos(ImVec2(x, p.y));
      ImGui::BeginGroup();
      if (NameField(std::min(room, U(420.0f)))) editing_name_ = false;
      DrawNameNote();
      ImGui::EndGroup();
    } else {
      const float cap = U(26.0f);
      const float nw = Words(list, ImVec2(x, p.y + U(2.0f)), me, cap, kInkTitle);
      const ImVec2 size(ButtonWidth(T("Cambiar nombre"), U(30.0f), ButtonKind::kQuiet), std::round(U(30.0f)));
      ImGui::SetCursorScreenPos(ImVec2(x + nw + U(16.0f), p.y));
      if (Button("##rename", T("Cambiar nombre"), size, ButtonKind::kQuiet)) {
        editing_name_ = true;
        std::snprintf(name_buf_, sizeof(name_buf_), "%s", name_.c_str());
      }
      if (const std::string country = flags::Mine(); !country.empty()) {
        const float fw = Flag(list, country, ImVec2(x, p.y + U(42.0f)), U(16.0f));
        Text(list, Face::kRegular, U(17.0f), ImVec2(x + fw + U(8.0f), p.y + U(39.0f)), color::kText, flags::Name(country), 0, true);
      }
      const bool busy = avatars::Busy();
      const float bh = std::round(U(32.0f));
      float bx = x;
      const float by = p.y + picture - bh;
      const std::pair<const char*, void (*)()> actions[] = {{mine.empty() ? "Elegir foto" : "Cambiar foto", [] { avatars::ChooseFile(); }},
                                                            {"Usar la de Discord", [] { avatars::UseDiscord(); }},
                                                            {"Quitar foto", [] { avatars::Remove(); }}};
      for (const auto& [label, act] : actions) {
        if (std::string_view(label) == "Quitar foto" && mine.empty()) continue;
#if defined(__ANDROID__)  // (Discord's app gives the picture's address on a PC only)
        if (std::string_view(label) == "Usar la de Discord") continue;
#endif
        const float bw = ButtonWidth(T(label), bh);
        ImGui::SetCursorScreenPos(ImVec2(bx, by));
        if (Button(label, T(label), ImVec2(bw, bh), ButtonKind::kNormal, !busy)) act();
        bx += bw + U(8.0f);
      }
      if (ImGui::IsMouseHoveringRect(p, ImVec2(p.x + picture, p.y + picture))) {
        Hint(T("Tu foto la ven tus rivales y quienes miran tus partidas. Viaja de tu juego al de ellos una sola vez (unos "
               "pocos KB) y no queda en ningún servidor."));
      }
    }
    ImGui::SetCursorScreenPos(a);
    ImGui::Dummy(ImVec2(w, h));
    if (avatars::Busy()) Line(Face::kStrong, 15.5f, color::kWarn, T("Preparando la foto..."));
    else if (const std::string note = avatars::Note(); !note.empty()) Line(Face::kRegular, 15.5f, color::kMuted, note);
    if (own.played == 0) {
      ImGui::Dummy(ImVec2(0, U(14.0f)));
      Wrapped(T("Todavía no jugaste partidas online. Cuando juegues, acá aparecen tus números, tus luchadores y tus últimas "
                "peleas."), w, color::kMuted);
      return;
    }
    Tiles(own.played, own.won, own.lost, own.streak, std::round(U(80.0f)));
    const float rest = ImGui::GetContentRegionAvail().y, fighters = std::round(std::clamp(rest * 0.30f, U(80.0f), U(132.0f)));
    Fighters(own.characters, fighters);
    Heading(T("Últimas partidas"), w);
    std::vector<profiles::Match> recent;
    if (recent_at_ == Clock::time_point{} || Clock::now() - recent_at_ > std::chrono::seconds(3)) {
      recent_at_ = Clock::now();
      recent_ = stats::Recent(40);
    }
    for (const stats::Match& m : recent_) recent.push_back({m.at, m.rival, m.rival_country, m.mine, m.theirs, m.result});
    Matches("##mine", recent, true, ImGui::GetContentRegionAvail().y);
  }

  // mk9-lauta (2026-11-11): another player's profile (profiles.h), asked for from the chat or the room.
  void OpenProfile(const std::string& name, const std::string& country) {
    viewing_ = name;
    viewing_country_ = country;
    view_opened_ = true;
    profiles::Ask(name);
  }

  // This player's matches against a name, from its own records: played, won, lost.
  static std::tuple<int, int, int> HeadToHead(const std::string& name) {
    auto lower = [](std::string s) {
      for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
      return s;
    };
    const std::string wanted = lower(name);
    int played = 0, won = 0, lost = 0;
    for (const stats::Match& m : stats::Recent(1000)) {
      if (lower(m.rival) != wanted) continue;
      ++played;
      won += m.result > 0;
      lost += m.result < 0;
    }
    return {played, won, lost};
  }

  void DrawProfileView() {
    if (viewing_.empty()) return;
    const ImGuiIO& io = ImGui::GetIO();
    profiles::Card card;
    const profiles::Status status = profiles::Get(viewing_, &card);
    const bool have = status == profiles::Status::kHave;
    // the menu behind, darker; a press outside closes it
    const ImVec2 size(std::min(U(860.0f), io.DisplaySize.x - U(24.0f)), std::min(U(760.0f), io.DisplaySize.y - U(24.0f)));
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    if (view_opened_) ImGui::SetNextWindowFocus();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    const bool shown = ImGui::Begin("##profile_view", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
                                                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                                                   ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);
    bool open = true;
    if (shown) {
      ImDrawList* list = ImGui::GetWindowDrawList();
      list->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(0, 0, 0, 168));
      const ImVec2 a(std::round((io.DisplaySize.x - size.x) * 0.5f), std::round((io.DisplaySize.y - size.y) * 0.5f));
      const ImVec2 b(a.x + size.x, a.y + size.y);
      list->AddRectFilledMultiColor(a, b, IM_COL32(26, 11, 9, 252), IM_COL32(26, 11, 9, 252), IM_COL32(12, 5, 5, 252), IM_COL32(12, 5, 5, 252));
      OrnateFrame(list, a, b, 1.0f, false);
      if (ImGui::IsMouseClicked(0) && !view_opened_ && !ImGui::IsMouseHoveringRect(a, b)) open = false;
      if (overlay_input::ClosePressed() || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) open = false;
      const float pad = U(30.0f);
      ImGui::SetCursorScreenPos(ImVec2(a.x + pad, a.y + pad));
      ImGui::BeginChild("##card", ImVec2(size.x - pad * 2.0f, size.y - pad * 2.0f), ImGuiChildFlags_NavFlattened,
                        ImGuiWindowFlags_NoBackground);
      ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(U(10.0f), U(10.0f)));
      DrawOther(card, status, have, &open);
      ImGui::PopStyleVar();
      ImGui::EndChild();
    }
    ImGui::End();
    view_opened_ = false;
    if (!open) viewing_.clear();
  }

  void DrawOther(const profiles::Card& card, profiles::Status status, bool have, bool* open) {
    const bool blocked = session::IsBlocked(viewing_);
    const float buttons = std::round(U(42.0f)), full = ImGui::GetContentRegionAvail().x;
    // what there is of them, and under it the buttons, always in sight
    ImGui::BeginChild("##about", ImVec2(full, ImGui::GetContentRegionAvail().y - buttons - ImGui::GetStyle().ItemSpacing.y),
                      ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground);
    ImDrawList* list = ImGui::GetWindowDrawList();
    const std::string country = have && !card.country.empty() ? card.country : viewing_country_;
    const float w = ImGui::GetContentRegionAvail().x, picture = std::round(U(104.0f));
    const ImVec2 at = ImGui::GetCursorScreenPos();
    if (have && !card.characters.empty()) {
      StandBust(list, card.characters[0].first, ImVec2(at.x, at.y - U(10.0f)), ImVec2(at.x + w, at.y + picture + U(4.0f)), {.height = picture * 1.1f, .rise = true});
    }
    Portrait(list, have && avatars::ShowOthers() && !blocked ? card.avatar : std::string(), viewing_, at, picture);
    const float x = at.x + picture + U(20.0f);
    Words(list, ImVec2(x, at.y + U(6.0f)), viewing_, U(28.0f), kInkTitle);
    if (!country.empty()) {
      const float fw = Flag(list, country, ImVec2(x, at.y + U(50.0f)), U(16.0f));
      Text(list, Face::kRegular, U(17.0f), ImVec2(x + fw + U(8.0f), at.y + U(47.0f)), color::kText, flags::Name(country));
    }
    if (have && !card.version.empty()) {
      Text(list, Face::kRegular, U(14.0f), ImVec2(x, at.y + U(76.0f)), color::kFaint, "MK9 Online " + card.version);
    }
    ImGui::Dummy(ImVec2(w, picture));
    if (have) {
      if (card.played == 0) {
        Wrapped(T("Todavía no jugó partidas online."), w, color::kMuted);
      } else {
        Tiles(card.played, card.won, card.lost, -1, std::round(U(74.0f)));
      }
    } else if (status == profiles::Status::kNoAnswer) {
      Wrapped(Tf("{} no respondió: puede estar jugando en una sala o tener una versión anterior.", viewing_), w, color::kMuted);
    } else {
      const ImVec2 p = ImGui::GetCursorScreenPos();
      Working(list, ImVec2(p.x + U(24.0f), p.y + U(24.0f)), U(48.0f));
      Text(list, Face::kRegular, U(17.0f), ImVec2(p.x + U(62.0f), p.y + U(13.0f)), color::kMuted, Tf("Pidiendo el perfil a {}...", viewing_));
      ImGui::Dummy(ImVec2(w, U(48.0f)));
    }
    if (const auto [played, won, lost] = HeadToHead(viewing_); played > 0) {
      Line(Face::kStrong, 16.5f, color::kGold, Tf("Jugaron {} partidas: le ganaste {} y perdiste {}.", played, won, lost));
    }
    if (have && !card.characters.empty()) Fighters(card.characters, std::round(U(104.0f)));
    if (have && !card.recent.empty()) {
      Heading(T("Últimas partidas"), w);
      Matches("##theirs", card.recent, false, ImGui::GetContentRegionAvail().y);
    }
    ImGui::EndChild();
    if (Button("##block", T(blocked ? "Quitar silencio" : "Silenciar"),
               ImVec2(ButtonWidth(T("Quitar silencio"), buttons), buttons), blocked ? ButtonKind::kNormal : ButtonKind::kDanger)) {
      session::SetBlocked(viewing_, !blocked);
    }
    if (status == profiles::Status::kNoAnswer) {
      ImGui::SameLine();
      if (Button("##again", T("Preguntar de nuevo"), ImVec2(ButtonWidth(T("Preguntar de nuevo"), buttons), buttons))) profiles::Ask(viewing_);
    }
    const float cw = std::max(U(160.0f), ButtonWidth(T("Cerrar"), buttons));
    ImGui::SameLine(full - cw);
    if (Button("##close", T("Cerrar"), ImVec2(cw, buttons), ButtonKind::kPrimary)) *open = false;
    if (view_opened_) ImGui::SetItemDefaultFocus();
  }

  // --- the page: the replays -------------------------------------------------------------------------------------------

  // mk9-lauta (2026-11-11, PLAN-0.4 F5): the sessions recorded (logs\session_*.mk9net, the newest 10), newest first,
  // with the rival of the matches played in each (the profile's records), and "Ver": the game starts again playing it
  // back (a spectator whose match is the file: the menus fast, the fights at their pace).
  void DrawReplays() {
    ImDrawList* list = ImGui::GetWindowDrawList();
    const float w = ImGui::GetContentRegionAvail().x;
    // off by default (netplay.cpp mk9_net_record); on, at the next session
    bool on = REXCVAR_GET(mk9_net_record);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float h = std::round(U(54.0f));
    if (Switch("##record", &on, ImVec2(w, h))) {
      rex::cvar::SetFlagByName("mk9_net_record", on ? "true" : "false");
      options_ui::SaveToConfig({{"mk9_net_record", on ? "true" : "false"}});
    }
    Text(list, Face::kStrong, U(18.0f), ImVec2(at.x, at.y + U(4.0f)), color::kText, T("Grabar mis sesiones online"));
    Text(list, Face::kRegular, U(15.0f), ImVec2(at.x, at.y + U(30.0f)), color::kMuted,
         T("Guarda los controles de las últimas 10 (3 KB por segundo): no usa internet ni se nota en el juego."), w - U(90.0f));
    ImGui::Dummy(ImVec2(0, U(4.0f)));
    if (Clock::now() - replays_listed_ > std::chrono::seconds(5)) ListReplays();
    Heading(T("Tus sesiones"), w);
    if (replays_.empty()) {
      Wrapped(T("Todavía no hay sesiones grabadas."), w, color::kMuted);
      return;
    }
    if (!ImGui::BeginChild("##replays", ImGui::GetContentRegionAvail(), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground)) {
      ImGui::EndChild();
      return;
    }
    list = ImGui::GetWindowDrawList();
    const float row = std::round(U(50.0f)), width = ImGui::GetContentRegionAvail().x;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, U(4.0f)));
    for (size_t i = 0; i < replays_.size(); ++i) {
      const Replay& r = replays_[i];
      ImGui::PushID(int(i));
      const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + width, a.y + row);
      ImGui::BeginDisabled(!r.watchable);
      const bool pressed = ui::Pressable("##replay", ImVec2(width, row));
      const bool lit = r.watchable && ItemLit();
      ImGui::EndDisabled();
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && !r.watchable) {
        Hint(T("Este replay es de una versión anterior y ésta lo jugaría distinto: no se puede ver. Los de la 1.4.0 en "
               "adelante, sí."));
      }
      RowBack(list, a, b, int(i), lit);
      const float middle = (a.y + b.y) * 0.5f, size = U(17.0f);
      Text(list, Face::kRegular, size, ImVec2(a.x + U(18.0f), middle - size * 0.62f), color::kMuted, r.when);
      Text(list, Face::kStrong, size, ImVec2(a.x + U(150.0f), middle - size * 0.62f), color::kText, r.rival.empty() ? "-" : "vs " + r.rival,
           width - U(300.0f));
      const std::string act = Upper(T(r.watchable ? "Ver" : "Otra versión"));
      const float cap = std::round(U(r.watchable ? 17.0f : 14.0f));
      const Ink& ink = !r.watchable ? kInkFaint : lit ? kInkTitle : kInkHeading;
      Words(list, ImVec2(b.x - WordsWidth(act, cap, ink) - U(24.0f), middle - cap * 0.5f), act, cap, ink);
      if (pressed && r.watchable) session::Replay(r.path);
      ImGui::PopID();
    }
    ImGui::PopStyleVar();
    ImGui::EndChild();
  }

  struct Replay {
    std::string path;    // UTF-8
    std::string when;    // "dd/mm hh:mm"
    std::string rival;   // the rivals of the matches recorded in it, from the profile's records
    int64_t start = 0;   // seconds since 1970 (its name's date)
    bool watchable = true;  // mk9-lauta (2026-11-18): its session protocol plays back here (netplay::CanWatchProtocol)
  };
  void ListReplays() {
    replays_listed_ = Clock::now();
    replays_.clear();
    const std::filesystem::path logs = mk9::platform::ExeDir() / "logs";
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(logs, ec)) {
      const std::string name = entry.path().filename().string();
      int y, mo, d, h, mi, s;
      if (entry.path().extension() != L".mk9net" ||
          std::sscanf(name.c_str(), "session_%4d%2d%2d_%2d%2d%2d", &y, &mo, &d, &h, &mi, &s) != 6) {
        continue;
      }
      Replay r;
      const std::u8string u8 = entry.path().u8string();
      r.path.assign(reinterpret_cast<const char*>(u8.data()), u8.size());
      {
        // its header: "MK9NET1\0", then u32 1 + the session protocol x 256 (netplay.cpp RecordHeader)
        std::ifstream in(entry.path(), std::ios::binary);
        char head[12] = {};
        if (in.read(head, sizeof(head)) && std::memcmp(head, "MK9NET1", 8) == 0) {
          uint32_t version = 0;
          std::memcpy(&version, head + 8, 4);
          r.watchable = netplay::CanWatchProtocol(int(version >> 8));
        }
      }
      r.when = fmt::format("{:02d}/{:02d} {:02d}:{:02d}", d, mo, h, mi);
      std::tm t{};
      t.tm_year = y - 1900;
      t.tm_mon = mo - 1;
      t.tm_mday = d;
      t.tm_hour = h;
      t.tm_min = mi;
      t.tm_sec = s;
      t.tm_isdst = -1;
      r.start = int64_t(std::mktime(&t));
      replays_.push_back(std::move(r));
    }
    // one a session (two games on one PC, a test's, leave both players' files: player 1's kept)
    std::sort(replays_.begin(), replays_.end(), [](const Replay& a, const Replay& b) {
      return a.start != b.start ? a.start > b.start : a.path < b.path;
    });
    replays_.erase(std::unique(replays_.begin(), replays_.end(),
                               [](const Replay& a, const Replay& b) { return a.start == b.start; }),
                   replays_.end());
    // the matches each one holds: those that ended after it began and before the next one began
    const std::vector<stats::Match> matches = stats::Recent(100);
    for (size_t i = 0; i < replays_.size(); ++i) {
      const int64_t until = i == 0 ? INT64_MAX : replays_[i - 1].start;
      for (const stats::Match& m : matches) {
        if (m.at < replays_[i].start || m.at >= until || m.rival.empty()) continue;
        if (replays_[i].rival.find(m.rival) == std::string::npos) {
          replays_[i].rival += (replays_[i].rival.empty() ? "" : ", ") + m.rival;
        }
      }
    }
  }

  // --- what goes on behind the pages -----------------------------------------------------------------------------------

  // mk9-lauta (2026-11-10): what Discord shows of the player (discord.h): the menus, the lobby, a room, a session's
  // menus or a fight (since it began). mk9-lauta (2026-11-11): the offline game too (the main menu, the select, a
  // fight), the rivals' flags, and replays.
  void UpdatePresence(const room::State& room) {
    std::string details, state;
    int64_t since = 0;
    const int game = netplay::GameState();
    auto with_flag = [](const std::string& text, const std::string& country) {
      const std::string flag = discord::FlagEmoji(country);
      return flag.empty() ? text : text + " " + flag;
    };
    const netplay::SessionInfo info = netplay::Info();
    if (info.replay) {
      details = T("Viendo un replay");
    } else if (room.phase == room::Phase::kWatching) {
      details = T("Mirando una partida online");
      if (room.watching) state = with_flag(room.p1, room.p1_country) + " vs " + with_flag(room.p2, room.p2_country);
    } else if (room.in_session) {
      state = with_flag(Tf("vs {}", Other(room)), room.other_country);
      if (info.active && info.rollback) {
        if (!fight_since_) fight_since_ = int64_t(std::time(nullptr));
        details = T("Peleando online");
        since = fight_since_;
      } else {
        fight_since_ = 0;
        details = T(game == fight_state::kStateSelect ? "Online: eligiendo luchador" : "Online: en los menús");
      }
    } else if (room.phase == room::Phase::kHosting || room.phase == room::Phase::kJoining ||
               room.phase == room::Phase::kSearching) {
      details = T("En una sala online");
      state = T("Esperando un rival");
    } else if (room.phase == room::Phase::kTogether || room.phase == room::Phase::kStarting) {
      details = T("En una sala online");
      state = with_flag(Tf("con {}", Other(room)), room.other_country);
    } else if (hub::IsOpen() && hub::Current() != Page::kOptions && lobby_.link == lobby::Link::kOnline) {
      details = T("En el lobby online");
      if (lobby_.online > 1) state = Tf("{} jugadores en línea", lobby_.online);
    } else {
      const bool fighting = game == fight_state::kStatePlay || game == fight_state::kStateLoadingFight;
      if (fighting && !offline_since_) offline_since_ = int64_t(std::time(nullptr));
      if (!fighting) offline_since_ = 0;
      details = T(fighting                                  ? "Peleando (offline)"
                  : game == fight_state::kStateSelect       ? "Eligiendo luchador"
                  : game == fight_state::kStateMainMenu     ? "En el menú principal"
                                                            : "En los menús");
      since = offline_since_;
    }
    discord::SetPresence(details, state, since);
  }

  // The session's matches as they are decided (fight_state.h) into the player's record, with the rival's name and
  // country.
  void TakeResults(const room::State& room) {
    fight_state::Result r;
    while (fight_state::Take(&r)) {
      // (a fight left in the middle: the session may be over already, its room still the one it was)
      if (!room.in_session && !r.quit) continue;
      // mk9-lauta (2026-11-17): a session of three or four machines is the game's two against two, whose sides the
      // players chose in its own team screen: no side of this machine's here (and a tag match counts no result)
      // (King of the Hill: a match this machine fought, its rival the other seat's member of that match)
      const netplay::SessionInfo info = netplay::Info();
      const bool sides = (info.machines == 2 || info.koth) && (r.me == 0 || r.me == 1);
      const int me = sides ? r.me : 0, them = 1 - me;
      if (info.koth && !sides) continue;  // a match it watched
      stats::Match m;
      m.at = int64_t(std::time(nullptr));
      m.rival = Other(room);
      m.rival_country = room.other_country;
      if (info.koth) {
        if (const room::Member* rival = MemberOfMachine(room, info, info.koth_match_seat[them])) {
          m.rival = rival->name;
          m.rival_country = rival->country;
        }
      }
      m.mine = sides ? r.characters[me] : std::string();
      m.theirs = sides ? r.characters[them] : std::string();
      if (sides && !r.tag && r.health[me] >= 0 && r.health[them] >= 0 && r.health[me] != r.health[them]) {
        m.result = r.health[me] > r.health[them] ? 1 : -1;
      }
      stats::Add(m);
      totals_at_ = recent_at_ = Clock::time_point{};  // the card and the page at once
    }
  }

  // The session is over: why, and back to the lobby (by itself after a few seconds).
  void DrawSessionEnd(const room::State& room, const netplay::SessionInfo& info) {
    ApplyStyle();
    PadInUse();
    const bool first = ended_at_ == Clock::time_point{};
    if (first) ended_at_ = Clock::now();
    // (mk9-lauta, 2026-11-17, issue #10: 6 s, and the button in the controller's focus, A goes back at once)
    constexpr int kBackAfterS = 6;
    const int left = kBackAfterS - int(std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - ended_at_).count());
    if (left <= 0) {
      Leave();
      return;
    }
    std::string why;
    if (info.end_reason == netplay::EndReason::kOtherContent) {
      why = mk9::room::WatchModsWhy(info.other_content);
    } else if (info.replay) {
      why = info.end_reason == netplay::EndReason::kOtherVersion
                ? T("Este replay es de otra versión de mk9-lauta: no se puede ver con esta.")
            : info.end_reason == netplay::EndReason::kFailed ? T("No se pudo leer el replay.")
                                                             : T("El replay terminó.");
    } else if (info.watching) {
      if (!room.watch_mods.empty())
        why = mk9::room::WatchModsWhy(room.watch_mods);
      else if (room.watch_full) why = T("La sala ya tiene el máximo de espectadores.");
      else if (info.end_reason == netplay::EndReason::kFailed) why = T("No se pudo traer la partida.");
      else if (info.end_reason == netplay::EndReason::kOtherVersion)
        why = T("La partida se juega con otra versión de mk9-lauta: para mirarla hay que tener la misma (menú > "
                "Acerca de).");
      else why = T("La partida que mirabas terminó.");
    } else switch (info.end_reason) {
      case netplay::EndReason::kLeft: why = T("Saliste de la sesión."); break;
      case netplay::EndReason::kPeerLeft: why = Tf("{} se fue de la sesión.", Other(room)); break;
      case netplay::EndReason::kPeerLost:
        why = Tf("{} dejó de responder: se le cerró o se le congeló el juego, o se le cortó internet.", Other(room));
        break;
      case netplay::EndReason::kDesync: why = T("Las dos partidas dejaron de coincidir (se desincronizaron)."); break;
      case netplay::EndReason::kFailed: why = Tf("No se pudo conectar con {}.", Other(room)); break;
      case netplay::EndReason::kOtherVersion:
        why = Tf("{} tiene otra versión de mk9-lauta: {} (vos: {}).\nPara jugar online tienen que tener la misma: "
                 "actualicen los dos (menú > Acerca de).",
                 Other(room), info.peer_release.empty() ? std::string(T("0.2.0 o anterior")) : info.peer_release,
                 MK9_LAUTA_VERSION_TEXT);
        break;
      default: why = T("La sesión terminó."); break;
    }
    // mk9-lauta (2026-12-09): a 1v1 fight left in the middle (netplay.cpp EndSession, the quitality)
    if (info.quitality > 0) {
      why += std::string("\n") + Tf("¡QUITALITY! {} dejó la pelea: cuenta como ganada para vos.", Other(room));
    }
    if (info.quitality < 0) why += std::string("\n") + T("Dejaste la pelea a la mitad: cuenta como perdida.");
    // mk9-lauta (2026-11-11, A3): a desync during the session left a report (netplay.cpp WriteDesyncReport)
    if (!info.desync_report.empty()) why += std::string("\n") + T("Hubo un desync: el reporte quedó en la carpeta logs.");

    // each of its lines in the middle, broken where the box ends
    const float w = std::min(U(660.0f), ImGui::GetIO().DisplaySize.x - U(30.0f)), pad = U(38.0f), size = U(19.0f), button = std::round(U(48.0f));
    const std::vector<std::string> lines = Lines(Face::kRegular, size, why, w - pad * 2.0f);
    const float line_h = size * 1.42f, text_h = line_h * float(lines.size());
    const float h = std::round(pad + U(34.0f) + U(34.0f) + text_h + U(26.0f) + button + U(34.0f) + pad * 0.7f);
    ImVec2 a, b;
    if (BeginBox("##session_end", ImVec2(w, h), first, &a, &b)) {
      ImDrawList* list = ImGui::GetWindowDrawList();
      const float middle = (a.x + b.x) * 0.5f;
      const std::string words = Upper(info.quitality > 0 ? "QUITALITY" : T("Fin de la sesión"));
      const float cap = std::round(U(32.0f));
      Words(list, ImVec2(middle - WordsWidth(words, cap, kInkTitle) * 0.5f, a.y + pad), words, cap, kInkTitle);
      GoldRule(list, ImVec2(a.x + pad, a.y + pad + cap + U(15.0f)), w - pad * 2.0f);
      float y = a.y + pad + cap + U(34.0f);
      for (const std::string& line : lines) {
        Text(list, Face::kRegular, size, ImVec2(middle - TextWidth(Face::kRegular, size, line) * 0.5f, y), color::kText, line);
        y += line_h;
      }
      y += U(26.0f);
      const char* label = T("Volver al lobby");
      const char* report = T("Abrir el reporte");
      const bool desync = !info.desync_report.empty();
      const float back_w = std::max(ButtonWidth(label, button), U(230.0f)), report_w = desync ? ButtonWidth(report, button) + U(12.0f) : 0.0f;
      ImGui::SetCursorScreenPos(ImVec2(std::round(middle - (back_w + report_w) * 0.5f), y));
      if (Button("##back", label, ImVec2(back_w, button), ButtonKind::kPrimary)) Leave();
      if (first) ImGui::SetItemDefaultFocus();
      if (desync) {
        ImGui::SameLine(0, U(12.0f));
        if (Button("##report", report, ImVec2(report_w - U(12.0f), button))) updater::Open(info.desync_report);
      }
      const std::string soon = Tf("Volvés al lobby en {} s.", left);
      const float small = U(15.0f);
      Text(list, Face::kRegular, small, ImVec2(middle - TextWidth(Face::kRegular, small, soon) * 0.5f, y + button + U(11.0f)), color::kMuted, soon);
    }
    EndBox();
  }

  room::State room_;
  lobby::State lobby_;
  bool open_at_start_ = false, editing_name_ = false, leaving_ = false, view_opened_ = false;
  std::string name_, name_note_;
  std::string person_, person_country_;    // the chat's name clicked (its menu)
  std::string viewing_, viewing_country_;  // mk9-lauta (2026-11-11): the other player whose profile shows ("" none)
  std::string asked_rival_;                // the rival whose profile the room asked for
  int64_t offline_since_ = 0;              // an offline fight began (seconds since 1970; Discord's timer)
  int64_t fight_since_ = 0;                // the session's fight began (seconds since 1970; Discord's timer)
  int64_t global_seen_ = 0;                // the global chat's last line seen
  char name_buf_[24] = {}, code_buf_[12] = {};
  Chat room_chat_, global_chat_;
  int new_type_ = 0, new_private_ = 0;     // the room to create: its kind, and out of the lobby's list or not
  double copied_at_ = -1e9;
  stats::Summary totals_;
  std::vector<stats::Match> recent_;
  std::vector<Replay> replays_;
  Clock::time_point totals_at_{}, recent_at_{}, replays_listed_{}, leave_deadline_{}, ended_at_{};
  const Clock::time_point started_ = Clock::now();
};

Online* g_online = nullptr;

}  // namespace

// --- shared with what is drawn over a fight (online_shared.h) ------------------------------------------------------------

std::string Other(const room::State& room) {
  if (room.capacity == 4 && room.members.size() > 2) {
    std::vector<std::string> names;
    for (const room::Member& m : room.members) {
      if (!m.me && !m.name.empty()) names.push_back(m.name);
    }
    std::string out;
    for (size_t i = 0; i < names.size(); ++i) {
      out += (i == 0 ? std::string() : i + 1 == names.size() ? std::string(T(" y ")) : std::string(", ")) + names[i];
    }
    if (!out.empty()) return out;
  }
  return room.other.empty() ? T("el rival") : room.other;
}

int MachineOf(const netplay::SessionInfo& info, const std::string& id) {
  for (size_t i = 0; i < info.machine_ids.size(); ++i) {
    if (info.machine_ids[i] == id) return int(i);
  }
  return -1;
}

const room::Member* MemberOfMachine(const room::State& room, const netplay::SessionInfo& info, int machine) {
  if (machine < 0 || size_t(machine) >= info.machine_ids.size()) return nullptr;
  for (const room::Member& m : room.members) {
    if (m.id == info.machine_ids[size_t(machine)]) return &m;
  }
  return nullptr;
}

int LocalSide(const netplay::SessionInfo& info) {
  return info.player == info.koth_seat[0] ? 0 : info.player == info.koth_seat[1] ? 1 : -1;
}

int Quality(const netplay::SessionInfo& info) {
  int q = 4;
  if (info.rtt_ms > 120) --q;
  if (info.rtt_ms > 200) --q;
  if (info.rtt_ms > 300) --q;
  if (info.jitter_ms > 20) --q;
  if (info.jitter_ms > 50) --q;
  if (info.loss_pct > 2) --q;
  if (info.loss_pct > 8) --q;
  return std::clamp(q, 1, 4);
}

std::string RecordText(int won, int lost, int streak) {
  if (won < 0 || lost < 0 || won + lost == 0) return std::string();  // not said, or none yet
  std::string text = fmt::format(fmt::runtime(T("{}V {}D")), won, lost);
  if (streak >= 2) text += fmt::format(fmt::runtime(T(" · racha {}")), streak);
  return text;
}

std::string Duration(double seconds) {
  const int64_t t = std::max<int64_t>(0, int64_t(seconds + 0.5));
  if (t >= 3600) return fmt::format("{}:{:02}:{:02}", t / 3600, (t / 60) % 60, t % 60);
  return fmt::format("{}:{:02}", t / 60, t % 60);
}

void LeaveSession() {
  if (g_online) g_online->Leave();
}
bool Leaving() { return g_online && g_online->leaving(); }

// --- online_ui.h -----------------------------------------------------------------------------------------------------------

void Install() {
  static std::once_flag once;
  std::call_once(once, [] {
    static Online online;
    g_online = &online;
    renut::gpu::overlay::AddDialog(&online);
  });
}

void UseName(const std::string& name) {
  if (g_online) g_online->UseName(name);
}

void Show() { hub::Open(Page::kPlay); }

bool InRoom() { return g_online && g_online->InRoom(); }
bool InSession() { return g_online && g_online->InSession(); }
bool UnreadChat() { return g_online && g_online->Unread(); }
std::string ChatKeyName() { return online_hud::ChatKeyName(); }
void DrawPage(hub::Page page) {
  if (g_online) g_online->DrawPage(page);
}
void DrawLink(float width) {
  if (g_online) g_online->DrawLink(width);
}
bool DrawCard(const ImVec2& size) { return g_online && g_online->DrawCard(size); }
void DrawOver() {
  if (g_online) g_online->DrawOver();
}

void LeaveBeforeClose() {
  const room::State room = room::Snapshot();
  if (room.phase == room::Phase::kNone) return;
  REXLOG_INFO("[online] the game closes in room {}{}: the goodbye goes out first", room.code,
              room.in_session ? " (a session)" : "");
  room::Leave();
  if (room.in_session) netplay::Leave();
  std::this_thread::sleep_for(std::chrono::milliseconds(400));  // the lobby's thread sends it
  // mk9-lauta (2026-12-09): a fight left in the middle by closing the game: its loss in the record now (the game
  // thread ended the session meanwhile; the window that would take it closes with the game)
  if (g_online) g_online->TakeResultsNow(room);
}

}  // namespace mk9::online_ui
