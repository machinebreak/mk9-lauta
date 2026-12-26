// mk9-lauta (2026-12-22): the notices out of a fight (notices.h).

#include "ui/notices.h"

#include <algorithm>
#include <mutex>
#include <string>
#include <vector>

#include <fmt/format.h>

#include "imgui.h"

#include "first_run_ui.h"
#include "mk9_last_exit.h"
#include "mk9_overlay_input.h"
#include "mk9_platform.h"
#include "mk9_renderer_start.h"
#include "mk9_start_guard.h"
#include "mk9_touch.h"
#include "mk9_updater.h"
#include "online/fight_state.h"
#include "online/i18n.h"
#include "online/netplay.h"
#include "renut_engine/gpu/overlay/overlay_ui.h"
#include "ui/hub.h"
#include "ui/mk_style.h"

namespace mk9::ui::notices {
namespace {

using i18n::T;

template <typename... Args>
std::string Tf(const char* es, Args&&... args) {
  return fmt::format(fmt::runtime(T(es)), std::forward<Args>(args)...);
}

// The game's title, its main menu, or not even there yet.
bool Quiet() {
  const int state = netplay::GameState();
  return !netplay::Active() && !netplay::SessionGame() && !overlay_input::AnyOpen() && !first_run_ui::Active() &&
         !touch::Editing() &&
         (state <= 0 || state == fight_state::kStateAttract || state == fight_state::kStateMainMenu);
}

struct Choice {
  const char* id;
  const char* label;
  ButtonKind kind;
};

// The buttons in a row from the left. The one pressed (-1: none).
int Buttons(const std::vector<Choice>& choices) {
  const float h = std::round(U(36.0f));
  float total = U(8.0f) * float(choices.size() - 1);
  for (const Choice& c : choices) total += ButtonWidth(c.label, h, c.kind);
  const float squeeze = std::min(1.0f, NoticeWidth() / total);
  int pressed = -1;
  for (int i = 0; i < int(choices.size()); ++i) {
    const Choice& c = choices[size_t(i)];
    if (i) ImGui::SameLine(0, U(8.0f) * squeeze);
    if (Button(c.id, c.label, ImVec2(std::floor(ButtonWidth(c.label, h, c.kind) * squeeze), h), c.kind)) pressed = i;
  }
  return pressed;
}

class Notices : public renut::gpu::overlay::Dialog {
 public:
  void Draw() override {
    ApplyStyle();
    const float dt = std::min(ImGui::GetIO().DeltaTime, 0.05f);
    DrawPreparing(dt);
    shown_ = std::clamp(shown_ + (Quiet() ? dt / 0.25f : -dt / 0.12f), 0.0f, 1.0f);
    if (shown_ <= 0.0f) return;
    ImGui::GetStyle().FontScaleMain = Units();
    DrawUpdate();
    DrawSwapped(dt);
    DrawClosed();
  }

 private:
  // mk9-lauta (2026-12-23): a fight's start that waits for its graphics (netplay::PreparingFight): seconds with the
  // picture still, a phone's first time at each stage. Said once it is long enough to notice.
  void DrawPreparing(float dt) {
    const netplay::Preparing now = netplay::PreparingFight();
    if (now.total) preparing_ = now;
    const bool on = now.total && now.seconds > 0.7f;
    preparing_shown_ = std::clamp(preparing_shown_ + (on ? dt / 0.2f : -dt / 0.15f), 0.0f, 1.0f);
    if (preparing_shown_ <= 0.0f) return;
    ImGui::GetStyle().FontScaleMain = Units();
    ImDrawList* list = ImGui::GetBackgroundDrawList();
    const float size = U(17.0f), height = std::round(U(32.0f)), bar = std::max(2.0f, std::round(U(4.0f)));
    const ImVec2 at = InFrame(0.5f, 0.93f);
    const std::string text = T("Preparando los gráficos (la primera vez en cada escenario)");
    const float half = std::round(TextWidth(Face::kStrong, size, text) * 0.5f), top = std::round(at.y - height - bar);
    DrawLine(list, at.x, top, height, {TextBit(text, Fade(color::kText, preparing_shown_), size, height)}, false, preparing_shown_);
    // the fight starts when they are all made or when it has waited enough, whichever comes first: so does the bar end
    const float made = 1.0f - float(std::min(preparing_.left, preparing_.total)) / float(preparing_.total);
    const float waited = preparing_.limit > 0.0f ? preparing_.seconds / preparing_.limit : 0.0f;
    const float done = std::min(std::max(made, waited), 1.0f);
    const ImVec2 a(std::round(at.x - half), top + height), b(std::round(at.x + half), top + height + bar);
    list->AddRectFilled(a, b, Fade(IM_COL32(48, 24, 18, 230), preparing_shown_));
    list->AddRectFilled(a, ImVec2(std::round(a.x + (b.x - a.x) * done), b.y), Fade(color::kGold, preparing_shown_));
  }

  void DrawUpdate() {
    using updater::Phase;
    const updater::Status s = updater::GetStatus();
    const bool wanted = !s.dismissed && (s.phase == Phase::kAvailable || s.phase == Phase::kDownloading ||
                                         s.phase == Phase::kReady || (s.phase == Phase::kFailed && attempted_));
    if (!wanted) return;
    const float size = U(16.0f), width = NoticeWidth(), row = std::round(U(36.0f));
    const auto lines = [&](const std::string& text) { return Paragraph(nullptr, Face::kRegular, size, ImVec2(), width, 0, text); };
    const auto say = [&](const std::string& text, ImU32 color) {
      const ImVec2 at = ImGui::GetCursorScreenPos();
      const float h = Paragraph(ImGui::GetWindowDrawList(), Face::kRegular, size, at, width, color, text);
      ImGui::Dummy(ImVec2(width, h));
      ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + h + U(10.0f)));
    };
    const std::string title = Tf("Versión {}", s.latest), mine = Tf("tenés la {}", s.current);
    switch (s.phase) {
      case Phase::kAvailable: {
        // (a release with no signed package for this system: it is there to get by hand)
        const float text = s.installable ? 0.0f : lines(s.message) + U(10.0f);
        if (!BeginNotice("##update", title.c_str(), mine.c_str(), text + row, shown_)) return;
        if (!s.installable) say(s.message, color::kMuted);
        std::vector<Choice> choices;
        if (s.installable) choices.push_back({"##now", T("Actualizar ahora"), ButtonKind::kPrimary});
        else choices.push_back({"##page", T("Bajarla de GitHub"), ButtonKind::kPrimary});
        if (!s.notes.empty()) choices.push_back({"##notes", T("Novedades"), ButtonKind::kNormal});
        choices.push_back({"##later", T("Más tarde"), ButtonKind::kQuiet});
        const int pressed = Buttons(choices);
        if (pressed == 0 && s.installable) {
          attempted_ = true;
          updater::Download();
        } else if (pressed == 0) {
          updater::Open(s.page);
        } else if (pressed == int(choices.size()) - 1) {
          updater::Dismiss();
        } else if (pressed > 0) {
          hub::Open(hub::Page::kAbout);
        }
        break;
      }
      case Phase::kDownloading: {
        const std::string done = fmt::format("{:.0f} %", std::clamp(s.progress, 0.0, 1.0) * 100.0);
        if (!BeginNotice("##update", Tf("Bajando la {}", s.latest).c_str(), done.c_str(), U(12.0f), shown_)) return;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        Progress(ImGui::GetWindowDrawList(), at, ImVec2(at.x + width, at.y + std::round(U(10.0f))), float(s.progress));
        break;
      }
      case Phase::kReady: {
        const std::string text = T("Tus partidas, opciones y archivos del juego no se tocan.");
        if (!BeginNotice("##update", Tf("Versión {} lista", s.latest).c_str(), nullptr, lines(text) + U(10.0f) + row, shown_)) return;
        say(text, color::kMuted);
#if defined(__ANDROID__)
        const char* now = T("Instalar ahora");  // Android's installer, then the new one
#else
        const char* now = T("Reiniciar ahora");
#endif
        const int pressed = Buttons({{"##now", now, ButtonKind::kPrimary}, {"##later", T("Más tarde"), ButtonKind::kQuiet}});
        if (pressed == 0) updater::InstallAndRestart();
        if (pressed == 1) updater::Dismiss();
        break;
      }
      default: {
        if (!BeginNotice("##update", title.c_str(), nullptr, lines(s.message) + U(10.0f) + row, shown_)) return;
        say(s.message, color::kBad);
        std::vector<Choice> choices;
        if (!s.page.empty()) choices.push_back({"##page", T("Bajarla de GitHub"), ButtonKind::kPrimary});
        choices.push_back({"##later", T("Más tarde"), ButtonKind::kQuiet});
        const int pressed = Buttons(choices);
        if (pressed == int(choices.size()) - 1) updater::Dismiss();
        else if (pressed == 0) updater::Open(s.page);
        break;
      }
    }
    EndNotice();
  }

  // The graphics API swapped at this start: read once, for as long as it takes, or closed.
  void DrawSwapped(float dt) {
    if (swapped_done_) return;
    const std::string text = renderer_start::SwappedText();
    if (text.empty()) return;
    constexpr float kStays = 24.0f;
    swapped_s_ += dt;
    if (swapped_s_ > kStays) {
      swapped_done_ = true;
      return;
    }
    const float size = U(16.0f), width = NoticeWidth(), h = Paragraph(nullptr, Face::kRegular, size, ImVec2(), width, 0, text);
    const float row = std::round(U(34.0f)), alpha = std::min(shown_, (kStays - swapped_s_) / 0.5f);
    if (!BeginNotice("##swapped", T("API gráfica"), nullptr, h + U(8.0f) + row, alpha)) return;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    Paragraph(ImGui::GetWindowDrawList(), Face::kRegular, size, at, width, color::kText, text);
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + h + U(8.0f)));
    if (Button("##ok", T("Entendido"), ImVec2(ButtonWidth(T("Entendido"), row), row))) swapped_done_ = true;
    EndNotice();
  }

  // The game closed by itself the last time (a phone's: mk9_last_exit.h), with its logs one tap away: until closed.
  void DrawClosed() {
    if (closed_done_) return;
    // (2026-12-25: what the start did about it, where it did something: mk9_start_guard.h)
    const std::string guard = start_guard::Notice(), text = guard.empty() ? last_exit::Text() : guard;
    if (text.empty()) return;
    const float size = U(16.0f), width = NoticeWidth(), h = Paragraph(nullptr, Face::kRegular, size, ImVec2(), width, 0, text);
    const float row = std::round(U(36.0f));
    if (!BeginNotice("##closed", T("El juego se cerró solo"), nullptr, h + U(10.0f) + row, shown_)) return;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    Paragraph(ImGui::GetWindowDrawList(), Face::kRegular, size, at, width, color::kText, text);
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + h + U(10.0f)));
    const int pressed = Buttons({{"##send", T("Mandar los logs"), ButtonKind::kPrimary}, {"##ok", T("Entendido"), ButtonKind::kQuiet}});
#if defined(__ANDROID__)
    if (pressed == 0) platform::ShareLogs();
#endif
    closed_done_ = pressed >= 0;
    EndNotice();
  }

  bool attempted_ = false;  // the download was asked for here: its failure is said here too
  bool swapped_done_ = false, closed_done_ = false;
  float swapped_s_ = 0.0f, shown_ = 0.0f;
  netplay::Preparing preparing_;  // the last one with something to say
  float preparing_shown_ = 0.0f;
};

}  // namespace

void Install() {
  static std::once_flag once;
  std::call_once(once, [] {
    static Notices notices;
    renut::gpu::overlay::AddDialog(&notices);
  });
}

}  // namespace mk9::ui::notices
