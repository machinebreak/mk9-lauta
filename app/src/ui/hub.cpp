// mk9-lauta (2026-12-22): the overlay's menu (hub.h).

#include "ui/hub.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <string>
#include <vector>

#include <fmt/format.h>
#include <rex/logging.h>

#include "imgui_internal.h"

#include "first_run_ui.h"
#include "mk9_brand.h"
#include "mk9_overlay_input.h"
#include "mk9_touch.h"
#include "mk9_updater.h"
#include "online/i18n.h"
#include "online/online_ui.h"
#include "options_ui.h"
#include "renut_engine/gpu/overlay/overlay_ui.h"
#include "ui/mk_art.h"
#include "ui/mk_style.h"

namespace mk9::ui::hub {
namespace {

using i18n::T;

std::atomic<int> g_open_page{-1};   // Open's, for the next frame
std::atomic<bool> g_close{false};
std::atomic<bool> g_is_open{false};
std::atomic<int> g_page{0};
bool g_narrow = false;
std::string g_note;

struct Item {
  Page page;
  const char* label;  // the menu's
  const char* title;  // the page's
};
constexpr Item kItems[] = {
    {Page::kPlay, "Jugar online", "Jugar online"}, {Page::kRoom, "Sala", "Sala"},
    {Page::kChat, "Chat", "Chat global"},          {Page::kProfile, "Perfil", "Tu perfil"},
    {Page::kReplays, "Replays", "Replays"},        {Page::kOptions, "Opciones", "Opciones"},
};
constexpr Item kSmall[] = {
    {Page::kSupport, "Apoyar", "Apoyá el proyecto"},
    {Page::kAbout, "Acerca de", "Acerca de"},
};

const char* TitleOf(Page page) {
  for (const Item& item : kItems) {
    if (item.page == page) return item.title;
  }
  for (const Item& item : kSmall) {
    if (item.page == page) return item.title;
  }
  return "";
}

class Hub : public renut::gpu::overlay::Dialog {
 public:
  void Draw() override {
    if (first_run_ui::Active()) {  // its steps first
      g_open_page = -1;
      return;
    }
    ApplyStyle();
    PadInUse();
    Keys();
    const float dt = std::min(ImGui::GetIO().DeltaTime, 0.05f);
    shown_ = std::clamp(shown_ + (open_ ? dt / 0.14f : -dt / 0.10f), 0.0f, 1.0f);
    // the game gets no buttons while it is open: the options' bit for its page, the online's for the others
    overlay_input::SetOpen(overlay_input::kOptions, open_ && page_ == Page::kOptions);
    overlay_input::SetOpen(overlay_input::kOnline, open_ && page_ != Page::kOptions);
    g_is_open.store(open_, std::memory_order_relaxed);
    g_page.store(int(page_), std::memory_order_relaxed);
    ImGuiIO& io = ImGui::GetIO();
    if (open_) io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    else io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
    if (shown_ <= 0.0f) return;
    ImGui::GetStyle().FontScaleMain = Units();
    DrawWindow();
  }

 private:
  std::vector<Item> Pages() const {
    std::vector<Item> pages;
    for (const Item& item : kItems) {
      if (item.page == Page::kRoom && !online_ui::InRoom()) continue;
      if (item.page == Page::kReplays && online_ui::InSession()) continue;
      if (item.page == Page::kPlay && online_ui::InSession()) continue;
      pages.push_back(item);
    }
    return pages;
  }

  void Go(Page page) {
    if (page_ != page) {
      page_ = page;
      slide_ = 0;
      g_note.clear();
      options_ui::StopCapture();
    }
  }

  void Show(Page page) {
    if (page == Page::kPlay && online_ui::InRoom()) page = Page::kRoom;  // the online's page while in a room
    Go(page);
    if (!open_) fresh_ = true;
    else if (PadInUse() || NavInUse()) enter_ = true;  // (the arrows too, once they are in use)
    open_ = true;
    focus_ = true;
  }

  void Hide() {
    open_ = false;
    options_ui::StopCapture();
  }

  void Keys() {
    if (overlay_input::IsOpen(overlay_input::kConfirm)) return;  // closing the game is asked over it: its keys
    const bool typing = ImGui::GetIO().WantTextInput;
    if (ImGui::IsKeyPressed(ImGuiKey_F1, false) || overlay_input::ToggleOnlinePressed()) {
      if (open_ && page_ != Page::kOptions && page_ != Page::kAbout && page_ != Page::kSupport) Hide();
      else Show(Page::kPlay);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_F2, false) || overlay_input::ToggleOptionsPressed()) {
      if (open_ && page_ == Page::kOptions) Hide();
      else Show(touch::Visible() && online_ui::InRoom() ? Page::kRoom : Page::kOptions);  // (a phone's one menu button)
    }
    if (const int page = g_open_page.exchange(-1); page >= 0) Show(Page(page));
    if (g_close.exchange(false)) Hide();
    if (!open_) return;
    if (!typing && !options_ui::Capturing() && ImGui::IsKeyPressed(ImGuiKey_Escape, false) &&
        !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
      Hide();
    }
    // a page that is no longer there (the room left)
    const std::vector<Item> pages = Pages();
    const auto here = [&](Page page) {
      return page == Page::kAbout || page == Page::kSupport ||
             std::any_of(pages.begin(), pages.end(), [&](const Item& i) { return i.page == page; });
    };
    if (const bool in_room = online_ui::InRoom(); in_room != was_in_room_) {
      was_in_room_ = in_room;
      if (in_room && page_ == Page::kPlay) Go(Page::kRoom);
      if (!in_room && page_ == Page::kRoom) Go(Page::kPlay);
    }
    if (!here(page_)) Go(online_ui::InRoom() ? Page::kRoom : Page::kPlay);
  }

  void DrawWindow() {
    const ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
    ImGui::SetNextWindowSize(io.DisplaySize, ImGuiCond_Always);
    if (focus_) {
      ImGui::SetNextWindowFocus();
      focus_ = false;
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus |
                             ImGuiWindowFlags_NoScrollWithMouse;
    if (!open_) flags |= ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav;
    if (ImGui::Begin("##hub", nullptr, flags)) {
      ImGui::PopStyleVar(2);
      if (open_ && overlay_input::ClosePressed()) Hide();
      if (open_ && !options_ui::Capturing()) {
        if (const int step = overlay_input::TabStep()) Step(step);
      }
      if (fresh_) {
        in_column_ = false;
        if (PadInUse() || overlay_input::FromKeys()) ImGui::SetNavCursorVisible(true);  // A chooses at once
      }
      g_narrow = NarrowScreen(io.DisplaySize);
      slide_ = std::min(1.0f, slide_ + std::min(io.DeltaTime, 0.05f) / 0.16f);
      if (page_ == Page::kRoom && online_ui::InSession() && !g_narrow) {
        Drawer(io.DisplaySize);
      } else {
        Backdrop(ImGui::GetWindowDrawList(), io.DisplaySize, !g_narrow);
        if (g_narrow) Small(io.DisplaySize);
        else Whole(io.DisplaySize);
      }
      fresh_ = false;
      // opening and closing: everything drawn here fades as one
      FadeWindow(shown_ * shown_ * (3.0f - 2.0f * shown_));
      // left from the page's edge: back to the column, at the page's item
      if (open_ && !in_column_ && NothingAtLeft() && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) follow_ = true;
    } else {
      ImGui::PopStyleVar(2);
    }
    ImGui::End();
    online_ui::DrawOver();  // another player's profile, over the menu
  }

  void Step(int step) {
    const std::vector<Item> pages = Pages();
    int current = 0;
    for (int i = 0; i < int(pages.size()); ++i) {
      if (pages[size_t(i)].page == page_) current = i;
    }
    const int count = int(pages.size());
    Go(pages[size_t((current + step + count) % count)].page);
    // the focus goes with it: the column's stays in the column, the page's to the new page's first control
    (in_column_ ? follow_ : enter_) = true;
    ImGui::SetNavCursorVisible(true);
  }

  // The focus is on one of the column's items: right goes into the page (ImGui's own search asks for a control at the
  // same height).
  static bool RightPressed() {
    return ImGui::IsKeyPressed(ImGuiKey_RightArrow, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, false) ||
           ImGui::IsKeyPressed(ImGuiKey_GamepadLStickRight, false);
  }

  void Whole(const ImVec2& size) {
    const float side = std::round(std::clamp(size.x * 0.032f, U(26.0f), U(64.0f)));
    const float span = std::min(size.x - side * 2.0f, U(1720.0f)), left = std::round((size.x - span) * 0.5f);
    const bool tall = size.y >= U(880.0f);
    const float nav = std::round(std::clamp(span * 0.19f, U(232.0f), U(326.0f)));
    const float top = std::round(tall ? U(176.0f) : U(134.0f)), foot = std::round(U(56.0f));
    const ImVec2 page(left + nav + std::round(U(36.0f)), top);
    const ImVec2 page_end(left + span, size.y - foot - std::round(U(10.0f)));
    ImDrawList* list = ImGui::GetWindowDrawList();

    // the logo, and under it the lobby
    const float logo = nav * (tall ? 0.80f : 0.66f);
    brand::LogoAt(list, ImVec2(left + U(6.0f), std::round(U(tall ? 26.0f : 16.0f))), logo);
    ImGui::SetCursorScreenPos(ImVec2(left + U(10.0f), std::round(U(tall ? 30.0f : 18.0f) + brand::LogoHeight(logo))));
    online_ui::DrawLink(nav);

    // the pages
    const std::vector<Item> pages = Pages();
    const float room = page_end.y - top - U(tall ? 150.0f : 112.0f);
    const float height = std::round(std::min(U(58.0f), room / float(std::max<size_t>(6, pages.size()))));
    ImGui::SetCursorScreenPos(ImVec2(left, top));
    // (not one with the page for the arrows: up and down stay in the column or in the page, left and right cross)
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);  // the column as a whole is nothing to stop at
    ImGui::BeginChild("##pages", ImVec2(nav + U(30.0f), page_end.y - top), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, false);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::PushClipRect(ImVec2(0, 0), ImVec2(page.x - U(8.0f), size.y), false);  // the light reaches past the column
    // the focus just opened, or back from the page: on the page's own item
    const bool in_column = ImGui::IsWindowFocused() && NavInUse();
    if (fresh_) follow_ = true;
    in_column_ = in_column;
    const auto item_focus = [&](const Item& item, bool pressed) {
      if (pressed) Go(item.page);
      if (NavInUse() && (pressed || (ImGui::IsItemFocused() && RightPressed()))) enter_ = true;
    };
    for (const Item& item : pages) {
      const bool dot = item.page == Page::kRoom ? page_ != Page::kRoom : item.page == Page::kChat && online_ui::UnreadChat();
      FocusNext(follow_ && page_ == item.page);
      item_focus(item, MenuItem(item.label, T(item.label), page_ == item.page, nav, height, dot));
    }
    // the small ones at the foot
    const float small = std::round(U(36.0f));
    ImGui::SetCursorScreenPos(ImVec2(left + height * 0.62f, page_end.y - small * 3.0f));
    ImGui::BeginGroup();
    // a newer release waits: in sight on every page (the game's menu says it too, ui/notices.h)
    if (const updater::Status st = updater::GetStatus();
        page_ != Page::kAbout && (st.phase == updater::Phase::kAvailable || st.phase == updater::Phase::kReady)) {
      const std::string label = fmt::format(fmt::runtime(T("Versión {}")), st.latest);
      ImGui::SetCursorScreenPos(ImVec2(left + height * 0.86f, page_end.y - small * 4.3f));
      if (Button("##newer", label.c_str(), ImVec2(ButtonWidth(label.c_str(), small), small))) Go(Page::kAbout);
      const ImVec2 corner(ImGui::GetItemRectMax().x, ImGui::GetItemRectMin().y);
      list->AddCircleFilled(corner, U(5.0f), color::kEmber);
      ImGui::SetCursorScreenPos(ImVec2(left + height * 0.62f, page_end.y - small * 3.0f));
    }
    for (const Item& item : kSmall) {
      FocusNext(follow_ && page_ == item.page);
      item_focus(item, Button(item.label, T(item.label), ImVec2(ButtonWidth(T(item.label), small, ButtonKind::kQuiet), small),
                              ButtonKind::kQuiet));
    }
    FocusNext(false);
    follow_ = false;
    if (Button("##close", T("Volver al juego"), ImVec2(ButtonWidth(T("Volver al juego"), small, ButtonKind::kQuiet), small),
               ButtonKind::kQuiet)) {
      Hide();
    }
    ImGui::EndGroup();
    ImGui::PopClipRect();
    ImGui::PopStyleVar();
    ImGui::PopItemFlag();
    ImGui::EndChild();
    ImGui::PopItemFlag();

    // the page's title and the player's card
    ImVec2 card, card_end;
    CardPlace(size, &card, &card_end);
    const float card_w = card_end.x - card.x, card_h = card_end.y - card.y;
    const float cap = std::round(U(tall ? 36.0f : 28.0f)), title_y = top - U(tall ? 30.0f : 22.0f) - cap;
    const float width = Words(list, ImVec2(page.x, title_y), Upper(T(TitleOf(page_))), cap, kInkTitle);
    if (!g_note.empty()) {
      const float text = U(17.0f);
      Text(list, Face::kRegular, text, ImVec2(page.x + width + U(16.0f), title_y + cap - text * 0.92f), color::kMuted,
           g_note, page_end.x - card_w - U(24.0f) - page.x - width - U(16.0f), true);
    }
    ImGui::SetCursorScreenPos(card);
    if (online_ui::DrawCard(ImVec2(card_w, card_h))) Go(Page::kProfile);

    // the page: it comes in from the right
    const float off = (1.0f - slide_) * (1.0f - slide_) * U(26.0f);
    Panel(list, page, page_end);
    ImGui::SetCursorScreenPos(ImVec2(page.x + off, page.y));
    DrawPage(ImVec2(page_end.x - page.x, page_end.y - page.y), ImVec2(U(26.0f), U(22.0f)));

    // the prompts (mk9-lauta 2026-12-27: none for a finger, which has neither a key nor a button to press: issue #50)
    const float key = std::round(U(28.0f)), y = std::round(size.y - foot + (foot - key) * 0.5f - U(4.0f));
    float x = page.x;
    const bool finger = touch::Playing();
    if (!finger) {
      x += Prompt(list, ImVec2(x, y), key, Art::kPadA, "Enter", T("Elegir")) + U(26.0f);
      x += Prompt(list, ImVec2(x, y), key, Art::kPadB, "Esc", T("Volver al juego")) + U(26.0f);
    }
    if (!finger && PadInUse()) {
      if (const Sprite lb = Get(Art::kPadLB, key)) {
        const float w = key * lb.size.x / lb.size.y;
        list->AddImage(lb.texture, ImVec2(x, y), ImVec2(x + w, y + key));
        x += w + U(4.0f);
      }
      Prompt(list, ImVec2(x, y), key, Art::kPadRB, "", T("Sección"));
    }
    const std::string version = "MK9 Online by Lauta  " + updater::GetStatus().current;
    const float vs = U(15.0f);
    Text(list, Face::kRegular, vs, ImVec2(page_end.x - TextWidth(Face::kRegular, vs, version), y + (key - vs) * 0.5f),
         color::kFaint, version);
  }

  // In a session, the room in a panel at the right: the fight stays in sight at its side.
  void Drawer(const ImVec2& size) {
    ImDrawList* list = ImGui::GetWindowDrawList();
    const float width = std::round(U(500.0f)), slide = (1.0f - shown_) * (1.0f - shown_) * U(60.0f);
    const ImVec2 a(std::round(size.x - width + slide), 0), b(size.x + slide, size.y);
    list->AddRectFilledMultiColor(ImVec2(a.x - U(120.0f), 0), ImVec2(a.x, size.y), IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 170),
                                  IM_COL32(0, 0, 0, 170), IM_COL32(0, 0, 0, 0));
    list->AddRectFilledMultiColor(a, b, IM_COL32(22, 11, 9, 236), IM_COL32(22, 11, 9, 236), IM_COL32(9, 4, 4, 246),
                                  IM_COL32(9, 4, 4, 246));
    ui::Draw(list, Art::kDragon, ImVec2(b.x - U(130.0f), b.y - U(520.0f)), ImVec2(b.x, b.y), IM_COL32(255, 255, 255, 46));
    list->AddRectFilledMultiColor(a, ImVec2(a.x + std::max(1.0f, U(2.0f)), b.y), color::kGold, color::kGold,
                                  Fade(color::kGold, 0.1f), Fade(color::kGold, 0.1f));
    const float pad = std::round(U(22.0f));
    const std::vector<Item> pages = Pages();
    std::vector<std::string> labels;
    int current = 0;
    for (const Item& item : pages) {
      if (item.page == page_) current = int(labels.size());
      labels.push_back(T(item.label));
    }
    if (fresh_ && PadInUse()) enter_ = true;  // (its pages are LB and RB's)
    in_column_ = follow_ = false;
    // mk9-lauta (2026-12-27): a tablet's: a cross to touch, as a phone's, and no key at the foot
    const bool finger = touch::Playing();
    const float cross = finger ? std::round(U(50.0f)) : 0.0f;
    ImGui::SetCursorScreenPos(ImVec2(a.x + pad, a.y + std::round(U(14.0f))));
    int chosen = current;
    if (Tabs("##pages", labels, &chosen, width - pad * 2.0f - cross) && chosen != current) Go(pages[size_t(chosen)].page);
    if (finger) Cross(ImVec2(a.x + width - cross - U(8.0f), a.y + std::round(U(8.0f))), ImVec2(cross, cross));
    const float top = std::round(U(62.0f)), foot = std::round(U(finger ? 14.0f : 46.0f));
    ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + top));
    DrawPage(ImVec2(width, size.y - top - foot), ImVec2(pad, U(6.0f)));
    if (finger) return;
    const float key = std::round(U(26.0f)), y = size.y - foot + (foot - key) * 0.4f;
    const float x = a.x + pad + Prompt(list, ImVec2(a.x + pad, y), key, Art::kPadB, "F1", T("Volver a la pelea")) + U(22.0f);
    if (!online_ui::ChatKeyName().empty() && !PadInUse()) {
      Prompt(list, ImVec2(x, y), key, Art::kPadA, online_ui::ChatKeyName().c_str(), T("Escribir sin abrir esto"));
    }
  }

  // A cross that closes it.
  void Cross(const ImVec2& pos, const ImVec2& size) {
    ImGui::SetCursorScreenPos(pos);
    if (Pressable("##close", size)) Hide();
    const ImVec2 c(pos.x + size.x * 0.5f, pos.y + size.y * 0.5f);
    const float r = U(9.0f), t = std::max(1.5f, U(2.0f));
    const ImU32 ink = ItemLit() ? color::kGold : color::kMuted;
    ImDrawList* list = ImGui::GetWindowDrawList();
    list->AddLine(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), ink, t);
    list->AddLine(ImVec2(c.x + r, c.y - r), ImVec2(c.x - r, c.y + r), ink, t);
  }

  // A phone or a small window: the pages in a row, the page under them to the edges.
  void Small(const ImVec2& size) {
    float side = std::round(U(14.0f)), end = side;
    ScreenEdges(size, &side, &end);
    const float bar = std::round(U(50.0f));
    ImDrawList* list = ImGui::GetWindowDrawList();
    const std::vector<Item> pages = Pages();
    std::vector<std::string> labels;
    int current = -1;
    for (const Item& item : pages) {
      if (item.page == page_) current = int(labels.size());
      labels.push_back(T(item.page == Page::kPlay ? "Jugar" : item.label));
    }
    for (const Item& item : kSmall) {
      if (item.page == page_) current = int(labels.size());
      labels.push_back(T(item.label));
    }
    if (fresh_ && PadInUse()) enter_ = true;
    in_column_ = follow_ = false;
    const float close = bar;
    ImGui::SetCursorScreenPos(ImVec2(side, std::round(U(6.0f))));
    int chosen = current;
    if (Tabs("##pages", labels, &chosen, size.x - side - end - close - U(8.0f)) && chosen != current) {
      Go(chosen < int(pages.size()) ? pages[size_t(chosen)].page : kSmall[size_t(chosen) - pages.size()].page);
    }
    Cross(ImVec2(size.x - end - close, std::round(U(4.0f))), ImVec2(close, close - U(8.0f)));
    const ImVec2 at(side, bar + U(6.0f));
    const ImVec2 page(size.x - side - end, size.y - at.y - U(10.0f));
    Panel(list, at, ImVec2(at.x + page.x, at.y + page.y), false);
    ImGui::SetCursorScreenPos(at);
    DrawPage(page, ImVec2(U(16.0f), U(12.0f)));
  }

  void DrawPage(const ImVec2& size, const ImVec2& padding) {
    FocusNext(enter_);
    enter_ = false;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, padding);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(U(10.0f), U(g_narrow ? 7.0f : 10.0f)));
    ImGui::PushID(int(page_));
    if (ImGui::BeginChild("##page", size, ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened,
                          ImGuiWindowFlags_NoBackground)) {
      overlay_input::PageScroll();  // LT / RT: a page
      if (page_ == Page::kOptions || page_ == Page::kAbout || page_ == Page::kSupport) options_ui::DrawPage(page_);
      else online_ui::DrawPage(page_);
    }
    ImGui::EndChild();
    if (FocusWaits()) follow_ = true;  // a page with nothing to choose: the focus on its item in the column
    FocusNext(false);
    ImGui::PopID();
    ImGui::PopStyleVar(2);
  }

  // a controller's (or the arrows') focus: it goes into the page, or to the column's item of the page; it was in the column
  bool enter_ = false, follow_ = false, in_column_ = false;
  bool open_ = false, focus_ = false, fresh_ = false, was_in_room_ = false;
  float shown_ = 0, slide_ = 1;
  Page page_ = Page::kPlay;
};

}  // namespace

void Install() {
  static std::once_flag once;
  std::call_once(once, [] {
    static Hub hub;
    renut::gpu::overlay::AddDialog(&hub);
  });
}

void Open(Page page) { g_open_page.store(int(page)); }
void Close() { g_close.store(true); }
bool IsOpen() { return g_is_open.load(std::memory_order_relaxed); }
Page Current() { return Page(g_page.load(std::memory_order_relaxed)); }
bool Narrow() { return g_narrow; }
void Note(const char* text) { g_note = text ? text : ""; }

}  // namespace mk9::ui::hub
