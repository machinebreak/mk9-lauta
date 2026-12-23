// mk9-lauta (2026-11-11): the release's logo and social networks (mk9_brand.h).

#include "mk9_brand.h"

#include "imgui_internal.h"  // ImGui::RegisterUserTexture

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <iterator>
#include <mutex>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/logging.h>

#include "first_run_ui.h"
#include "mk9_kratos.h"
#include "mk9_overlay_input.h"
#include "mk9_touch.h"
#include "mk9_updater.h"
#include "options_ui.h"
#include "online/fight_state.h"
#include "online/i18n.h"
#include "online/netplay.h"
#include "online/online_ui.h"
#include "renut_engine/gpu/overlay/overlay_ui.h"
#include "ui/hub.h"
#include "ui/mk_art.h"
#include "ui/mk_style.h"

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "../../sdk/thirdparty/stb/stb_image.h"

REXCVAR_DEFINE_BOOL(mk9_brand_menu, true, "MK9",
                    "The game's main menu shows MK9 By Lauta and Lauta's social networks at the bottom right "
                    "(mk9_brand.h)");
REXCVAR_DEFINE_BOOL(mk9_menu_card, true, "MK9",
                    "The game's main menu shows the player's card (picture, flag, name, record) and how many are online "
                    "at the top right (mk9_brand.h)");

namespace mk9::brand {
namespace {

using i18n::T;

const unsigned char kLogo1024[] = {
#embed "brand/logo_1024.png"
};
const unsigned char kLogo640[] = {
#embed "brand/logo_640.png"
};
const unsigned char kLogo400[] = {
#embed "brand/logo_400.png"
};
const unsigned char kLogo240[] = {
#embed "brand/logo_240.png"
};
const unsigned char kIcons[] = {
#embed "brand/social_icons.png"
};

constexpr float kLogoAspect = 388.0f / 1024.0f;  // height / width (logo_1024.png)
constexpr int kIconRows[] = {128, 64, 32};       // social_icons.png: a row of each size, in this order, with a cell
                                                 // for each icon in Social's order

const Link kLinks[kSocialCount] = {
    {Social::kDiscord, "Discord", "Unirme al Discord", "https://discord.gg/7hbqkDmKHA", IM_COL32(88, 101, 242, 255)},
    {Social::kWhatsApp, "WhatsApp", "Canal de WhatsApp", "https://whatsapp.com/channel/0029VbDpnc1545uwf4F6ju0Z",
     IM_COL32(37, 211, 102, 255)},
    {Social::kInstagram, "Instagram", "Seguirme en Instagram", "https://www.instagram.com/lautatwt/",
     IM_COL32(225, 48, 108, 255)},
    {Social::kKick, "Kick", "Seguirme en Kick", "https://kick.com/lautatech", IM_COL32(83, 252, 24, 255)},
    {Social::kYouTube, "YouTube", "Seguirme en YouTube", "https://www.youtube.com/@LautaTWT?sub_confirmation=1",
     IM_COL32(255, 0, 51, 255)},
    {Social::kX, "X", "Seguirme en Twitter", "https://x.com/LautaTWT", IM_COL32(231, 231, 234, 255)},
    // mk9-lauta (2026-11-16): Apóyame. Mercado Pago's blue and Ko-fi's orange (Simple Icons), Patreon's coral (its black
    // would not show on the dark windows), the heart in the logo's red. Apóyame shows Ko-fi only (2026-11-17): Mercado
    // Pago stays here for its icon, with no alias; Patreon's link is kept, not shown.
    {Social::kMercadoPago, "Mercado Pago", "", "", IM_COL32(0, 177, 234, 255)},  // (2026-11-17: no alias, not shown)
    {Social::kKofi, "Ko-fi", "Donar en Ko-fi", "https://ko-fi.com/lautatwt", IM_COL32(255, 100, 51, 255)},
    {Social::kPatreon, "Patreon", "Sumarme al Patreon", "https://www.patreon.com/lautatwt", IM_COL32(255, 66, 77, 255)},
    {Social::kHeart, "Apóyame", "Apoyar", "", IM_COL32(229, 57, 80, 255)},
};

// An embedded picture as a texture of the current ImGui context (the overlay's), decoded at its first use there.
struct Picture {
  const unsigned char* png;
  size_t size;
  int width = 0, height = 0;
  ImTextureData* texture = nullptr;
  bool failed = false;
};

Picture g_logos[] = {{kLogo240, sizeof(kLogo240)},
                     {kLogo400, sizeof(kLogo400)},
                     {kLogo640, sizeof(kLogo640)},
                     {kLogo1024, sizeof(kLogo1024)}};
constexpr int kLogoWidths[] = {240, 400, 640, 1024};
Picture g_icons{kIcons, sizeof(kIcons)};

ImTextureData* Texture(Picture& p) {
  if (p.texture || p.failed) return p.texture;
  int w = 0, h = 0, channels = 0;
  unsigned char* rgba = stbi_load_from_memory(p.png, int(p.size), &w, &h, &channels, 4);
  if (!rgba) {
    p.failed = true;
    REXLOG_WARN("[brand] a picture did not decode ({} bytes)", p.size);
    return nullptr;
  }
  auto* texture = IM_NEW(ImTextureData)();
  texture->Create(ImTextureFormat_RGBA32, w, h);
  std::memcpy(texture->GetPixels(), rgba, size_t(w) * size_t(h) * 4);
  stbi_image_free(rgba);
  texture->UseColors = true;
  texture->SetStatus(ImTextureStatus_WantCreate);
  ImGui::RegisterUserTexture(texture);
  p.width = w;
  p.height = h;
  p.texture = texture;
  return texture;
}

// The logo picture for a width: the narrowest one at least that wide (else the widest).
Picture& LogoFor(float width) {
  for (int i = 0; i < 4; ++i) {
    if (float(kLogoWidths[i]) >= width) return g_logos[i];
  }
  return g_logos[3];
}

// A color with the style's alpha (a fading window) on top of its own.
ImU32 Faded(ImU32 color) {
  const float alpha = ImGui::GetStyle().Alpha;
  if (alpha >= 1.0f) return color;
  const ImU32 a = ImU32(float((color >> IM_COL32_A_SHIFT) & 0xFF) * alpha);
  return (color & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
}

ImU32 Mix(ImU32 a, ImU32 b, float t) {
  auto channel = [&](int shift) {
    const float x = float((a >> shift) & 0xFF), y = float((b >> shift) & 0xFF);
    return ImU32(x + (y - x) * t + 0.5f) << shift;
  };
  return channel(IM_COL32_R_SHIFT) | channel(IM_COL32_G_SHIFT) | channel(IM_COL32_B_SHIFT) | channel(IM_COL32_A_SHIFT);
}

}  // namespace

const Link& LinkOf(Social social) { return kLinks[int(social)]; }

float LogoHeight(float width) { return width * kLogoAspect; }

void Forget() {
  const auto forget = [](Picture& p) {
    if (!p.texture) return;
    ImGui::UnregisterUserTexture(p.texture);
    IM_DELETE(p.texture);
    p.texture = nullptr;
  };
  for (Picture& logo : g_logos) forget(logo);
  forget(g_icons);
}

void LogoAt(ImDrawList* list, const ImVec2& pos, float width, ImU32 tint) {
  Picture& picture = LogoFor(width);
  ImTextureData* texture = Texture(picture);
  if (!texture || !list) return;
  list->AddImage(texture->GetTexRef(), pos, ImVec2(pos.x + width, pos.y + LogoHeight(width)), ImVec2(0, 0),
                 ImVec2(1, 1), Faded(tint));
}

void Logo(float width, bool center) {
  if (center) {
    const float avail = ImGui::GetContentRegionAvail().x;
    if (avail > width) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (avail - width) * 0.5f);
  }
  const ImVec2 at = ImGui::GetCursorScreenPos();
  LogoAt(ImGui::GetWindowDrawList(), at, width);
  ImGui::Dummy(ImVec2(width, LogoHeight(width)));
}

void IconAt(ImDrawList* list, Social social, const ImVec2& pos, float size, ImU32 color) {
  ImTextureData* texture = Texture(g_icons);
  if (!texture || !list) return;
  int row = 0, y = 0;
  for (int i = 2; i >= 0; --i) {  // the smallest row at least `size` px (else the biggest)
    if (float(kIconRows[i]) >= size) {
      row = i;
      break;
    }
  }
  for (int i = 0; i < row; ++i) y += kIconRows[i];
  const int cell = kIconRows[row];
  const float w = float(texture->Width), h = float(texture->Height);
  const ImVec2 uv0(float(int(social) * cell) / w, float(y) / h);
  const ImVec2 uv1(float((int(social) + 1) * cell) / w, float(y + cell) / h);
  list->AddImage(texture->GetTexRef(), pos, ImVec2(pos.x + size, pos.y + size), uv0, uv1, Faded(color));
}

bool SocialButton(Social social, const ImVec2& size, bool solid, const char* label) {
  const Link& link = LinkOf(social);
  const char* text = label ? label : T(link.label);
  ImGui::PushID(int(social));
  ImGui::PushID(text);
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const bool pressed = ui::Pressable("##social", size);
  const bool hovered = ImGui::IsItemHovered() || ImGui::IsItemFocused();
  const bool held = ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left);
  if (ImGui::IsItemHovered()) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (!*text) ImGui::SetTooltip("%s", T(link.label));  // the icon alone: what it is
    else if (*link.url) ImGui::SetTooltip("%s", link.url);
    else if (link.copy) ImGui::SetTooltip("%s", T("Copiar el alias de Mercado Pago"));
  }
  // mk9-lauta (2026-11-17): a button that copies (Mercado Pago's alias) says so for two seconds instead of its words
  static double copied_at[kSocialCount] = {-1e9, -1e9, -1e9, -1e9, -1e9, -1e9, -1e9, -1e9, -1e9, -1e9};
  if (pressed && link.copy) {
    ImGui::SetClipboardText(link.copy);
    copied_at[int(social)] = ImGui::GetTime();
    REXLOG_INFO("[brand] {}'s alias copied", link.name);
  }
  const bool copied = link.copy && ImGui::GetTime() - copied_at[int(social)] < 2.0;
  ImDrawList* list = ImGui::GetWindowDrawList();
  const ImVec2 end(at.x + size.x, at.y + size.y);
  const ImU32 black = IM_COL32(0, 0, 0, 255);
  ImU32 top, bottom, border, icon;
  ui::Ink ink = ui::kInkButton;
  if (solid) {
    const ImU32 fill = held ? Mix(link.color, black, 0.45f) : hovered ? Mix(link.color, black, 0.12f) : Mix(link.color, black, 0.30f);
    top = fill;
    bottom = Mix(fill, black, 0.42f);
    border = Mix(link.color, IM_COL32_WHITE, hovered ? 0.55f : 0.20f);
    icon = IM_COL32_WHITE;
    ink.outline = Mix(link.color, black, 0.80f);
    ink.top = IM_COL32_WHITE;
    ink.bottom = IM_COL32(244, 236, 226, 255);
  } else {
    const float lit = held ? 0.34f : hovered ? 0.20f : 0.0f;
    top = Mix(IM_COL32(44, 22, 18, 240), link.color, lit);
    bottom = Mix(IM_COL32(22, 10, 8, 240), link.color, lit * 0.6f);
    border = hovered ? link.color : IM_COL32(112, 78, 42, 210);
    icon = link.color;
  }
  list->AddRectFilledMultiColor(at, end, Faded(top), Faded(top), Faded(bottom), Faded(bottom));
  list->AddRect(at, end, Faded(border), 0.0f, 0, std::max(1.0f, std::round(size.y / 40.0f)));
  const float icon_size = std::round(size.y * 0.50f);
  const std::string words = ui::Upper(copied ? T("¡Copiado!") : text);
  if (words.empty()) {  // the icon alone, in the middle
    IconAt(list, social, ImVec2(std::round(at.x + (size.x - icon_size) * 0.5f), std::round(at.y + (size.y - icon_size) * 0.5f)), icon_size, icon);
  } else {
    // the icon and the words, centered as one
    const float gap = std::round(size.y * 0.24f), room = size.x - size.y * 0.5f - icon_size - gap;
    float cap = std::round(size.y * 0.35f), width = ui::WordsWidth(words, cap, ink);
    if (width > room) {
      cap *= std::max(0.62f, room / width);
      width = std::min(room, ui::WordsWidth(words, cap, ink));
    }
    const float x = std::round(at.x + (size.x - icon_size - gap - width) * 0.5f);
    IconAt(list, social, ImVec2(x, std::round(at.y + (size.y - icon_size) * 0.5f)), icon_size, icon);
    ui::Words(list, ImVec2(x + icon_size + gap, std::round(at.y + (size.y - cap) * 0.5f)), words, cap,
              ImGui::GetStyle().Alpha < 1.0f ? ui::Fade(ink, ImGui::GetStyle().Alpha) : ink);
  }
  if (pressed && *link.url) {
    REXLOG_INFO("[brand] {} opened", link.name);
    updater::Open(link.url);
  }
  ImGui::PopID();
  ImGui::PopID();
  return pressed;
}

void SocialButtons(float width, int columns, float height) {
  const float gap = ImGui::GetStyle().ItemSpacing.x;
  const float left = ImGui::GetCursorPosX();
  SocialButton(Social::kDiscord, ImVec2(width, height), true, T("Unirme a la comunidad de Discord"));
  const Social others[] = {Social::kWhatsApp, Social::kInstagram, Social::kKick, Social::kYouTube, Social::kX};
  const int count = int(std::size(others));
  columns = std::max(1, columns);
  const float w = std::floor((width - gap * float(columns - 1)) / float(columns));
  for (int i = 0; i < count; ++i) {
    const int column = i % columns;
    if (column == 0) {
      // the last row, if shorter, centered
      const int in_row = std::min(columns, count - i);
      ImGui::SetCursorPosX(left + (width - (float(in_row) * w + gap * float(in_row - 1))) * 0.5f);
    } else {
      ImGui::SameLine(0, gap);
    }
    SocialButton(others[i], ImVec2(w, height));
  }
}

void SupportPanel(float width) {
  using ui::U;
  ImDrawList* list = ImGui::GetWindowDrawList();
  // what a donation keeps going and the way to give, in the game's frame, the heart at its left
  {
    const float pad = std::round(U(34.0f)), heart = std::round(U(92.0f)), size = U(18.0f), button_h = std::round(U(50.0f));
    const char* why = T("MK9 Online by Lauta es gratis y lo hago en mi tiempo libre. Con tu donación ayudás a mantener "
                        "el servidor del online activo y las actualizaciones constantes.");
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const float left = pad + heart + U(26.0f), room = width - left - pad;
    const float text_h = ui::Paragraph(nullptr, ui::Face::kRegular, size, ImVec2(), room, 0, why);
    const float h = std::round(std::max(pad * 2.0f + heart, pad * 2.0f + text_h + U(20.0f) + button_h));
    const ImVec2 b(a.x + width, a.y + h);
    ui::OrnateFrame(list, a, b);
    const float beat = 1.0f + 0.03f * std::sin(float(ImGui::GetTime()) * 3.0f), size_h = heart * beat;
    const ImVec2 c(a.x + pad + heart * 0.5f, (a.y + b.y) * 0.5f);
    ui::Draw(list, ui::Art::kLight, ImVec2(c.x - heart * 1.15f, c.y - heart * 0.95f), ImVec2(c.x + heart * 1.15f, c.y + heart * 0.95f), IM_COL32(255, 70, 40, 170));
    IconAt(list, Social::kHeart, ImVec2(c.x - size_h * 0.5f, c.y - size_h * 0.5f), size_h, LinkOf(Social::kHeart).color);
    const float y = a.y + (h - text_h - U(20.0f) - button_h) * 0.5f;
    ui::Paragraph(list, ui::Face::kRegular, size, ImVec2(a.x + left, y), room, ui::color::kText, why);
    // mk9-lauta (2026-11-17): Ko-fi alone for now (Mercado Pago's alias and Patreon off: the user's call; their links
    // stay in kLinks), and who it is for beside it
    const float button_w = std::min(room, std::round(U(250.0f)));
    ImGui::SetCursorScreenPos(ImVec2(a.x + left, y + text_h + U(20.0f)));
    SocialButton(Social::kKofi, ImVec2(button_w, button_h), true);
    const float small = U(16.0f);
    if (room > button_w + U(140.0f)) {
      ui::Text(list, ui::Face::kRegular, small, ImVec2(a.x + left + button_w + U(16.0f), y + text_h + U(20.0f) + (button_h - small * 1.24f) * 0.5f),
               ui::color::kMuted, T("Desde cualquier país"));
    }
    ImGui::SetCursorScreenPos(ImVec2(a.x, b.y + U(14.0f)));
  }
  ui::Heading(T("Mis redes"), width);
  {
    const char* follow = T("¿No podés donar? También me ayudás un montón siguiéndome en todas mis redes y compartiendo "
                           "el proyecto:");
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float h = ui::Paragraph(list, ui::Face::kRegular, U(17.0f), at, width, ui::color::kMuted, follow);
    ImGui::Dummy(ImVec2(width, h + U(4.0f)));
  }
  SocialButtons(width, 3, std::round(U(42.0f)));
}

namespace {

// The game's main menu is on a page with its prompts at the bottom right (OnMenuText).
std::atomic<bool> g_prompts_right{false};

// The game's main menu, out of its art's way: the player's card at the top right, where the menu of F1 has it too, how
// many are online under it and the ways in; at the bottom right the logo and the networks' icons. (At 1280x720 the
// game's items are at the left, its item's description at 490-790 across 612 and its prompts at the bottom left.)
class MenuCorner : public renut::gpu::overlay::Dialog {
 public:
  void Draw() override {
    const bool menu = !netplay::SessionGame() && netplay::GameState() == fight_state::kStateMainMenu &&
                      !overlay_input::AnyOpen() && !first_run_ui::Active() && !touch::Editing();
    const float dt = std::min(ImGui::GetIO().DeltaTime, 0.1f);
    alpha_ = menu ? std::min(1.0f, alpha_ + dt / 0.35f) : std::max(0.0f, alpha_ - dt / 0.12f);
    if (alpha_ <= 0.0f) return;
    ui::ApplyStyle();
    ui::PadInUse();
    if (REXCVAR_GET(mk9_menu_card)) Card();
    const float step = dt / 0.18f;
    networks_ = std::clamp(networks_ + (g_prompts_right.load(std::memory_order_relaxed) ? -step : step), 0.0f, 1.0f);
    if (REXCVAR_GET(mk9_brand_menu) && networks_ > 0.0f) Networks();
    Fetching();
  }

 private:
  static constexpr ImGuiWindowFlags kFlags =
      ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings |
      ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav |
      ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollWithMouse;

  // mk9-lauta (2026-11-16): the mouse's (or a finger's) alone: a controller's A is the game's own menu's (one test saw
  // F2 > Apóyame open with no click)
  bool Begin(const char* id, const ImVec2& a, const ImVec2& b) {
    ImGui::SetNextWindowPos(a, ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(b.x - a.x, b.y - a.y), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    const bool shown = ImGui::Begin(id, nullptr, kFlags);
    ImGui::PopStyleVar(2);
    if (shown) ImGui::GetWindowDrawList()->PushClipRectFullScreen();
    return shown;
  }
  void End(bool shown, float alpha) {
    if (shown) {
      ImGui::SetCursorScreenPos(ImGui::GetWindowPos());
      ImGui::Dummy(ImVec2(1, 1));  // (an item after the last thing drawn by hand: ImGui asks for one)
      ImGui::GetWindowDrawList()->PopClipRect();
      ui::FadeWindow(alpha);
    }
    ImGui::End();
  }

  void Card() {
    using ui::U;
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    const bool touch = touch::Visible();
    if (touch && ui::NoticeUp()) return;  // a phone: the notice takes the room
    const ImVec2 top = ui::InFrame(0, 0), bottom = ui::InFrame(1, 1);
    // a phone or a small window: to the frame's size, clear of the pause button above
    const bool own = touch || ui::NarrowScreen(screen);
    const ui::UnitScope units(own ? (bottom.y - top.y) / 1080.0f * (touch ? 1.45f : 1.2f) : ui::Units());
    ImVec2 a, b;
    ui::CardPlace(screen, &a, &b);
    if (own) {
      const ImVec2 size(std::round(U(400.0f)), std::round(U(112.0f)));
      b = ImVec2(std::min(bottom.x - U(18.0f), screen.x - (touch ? screen.y * 0.13f : 0.0f)), top.y + U(16.0f) + size.y);
      a = ImVec2(b.x - size.x, b.y - size.y);
    }
    const float row = std::round(U(30.0f)), under = std::round(U(8.0f));
    const bool shown = Begin("##menu_card", a, ImVec2(b.x, b.y + under + row));
    if (shown) {
      ImDrawList* list = ImGui::GetWindowDrawList();
      ImGui::SetCursorScreenPos(a);
      if (online_ui::DrawCard(ImVec2(b.x - a.x, b.y - a.y))) ui::hub::Open(ui::hub::Page::kProfile);
      const float y = b.y + under;
      ui::Shade(list, ImVec2(a.x - U(60.0f), y), ImVec2(b.x, y + row), false, b.x - a.x - U(10.0f), 0.86f);
      ImGui::SetCursorScreenPos(ImVec2(a.x + U(12.0f), y + (row - U(20.0f)) * 0.5f));
      online_ui::DrawLink(b.x - a.x);
      if (!touch) {  // (a phone: the game's ONLINE item and the touch menu button)
        const float key = std::round(U(25.0f)), gap = U(18.0f);
        const auto prompts = [&](ImDrawList* on, float x) {
          x += ui::Prompt(on, ImVec2(x, y + (row - key) * 0.5f), key, {ui::Art::kPadBack, ui::Art::kPadY}, "F1", T("Online")) + gap;
          x += ui::Prompt(on, ImVec2(x, y + (row - key) * 0.5f), key, {ui::Art::kPadBack, ui::Art::kPadStart}, "F2", T("Opciones"));
          return x;
        };
        const float width = prompts(nullptr, 0.0f);
        prompts(list, b.x - U(12.0f) - width);
      }
    }
    End(shown, alpha_);
    if (!touch) ui::NoticesFrom(b.y + under + row + U(14.0f));
  }

  static constexpr Social kNetworks[] = {Social::kDiscord, Social::kWhatsApp, Social::kInstagram,
                                         Social::kKick,    Social::kYouTube,  Social::kX};
  // The row's measures at the present unit: its buttons' height, the gap, "Apoyar"'s and the logo's width, the whole.
  struct Row {
    float h, gap, support, logo, width;
  };
  static Row Measure() {
    using ui::U;
    Row row{std::round(U(40.0f)), std::round(U(7.0f)), 0.0f, std::round(U(132.0f)), 0.0f};
    row.support = std::round(row.h * 1.5f + ui::WordsWidth(ui::Upper(T("Apoyar")), std::round(row.h * 0.35f), ui::kInkButton));
    row.width = row.support + (row.gap + row.h) * float(std::size(kNetworks)) + U(16.0f) + row.logo;
    return row;
  }

  void Networks() {
    using ui::U;
    const ImVec2 top = ui::InFrame(0, 0), bottom = ui::InFrame(1, 1);
    const float frame = (bottom.y - top.y) / 1080.0f;
    if (frame * 1080.0f < 300.0f) return;
    const bool touch = touch::Visible();
    // (a phone: larger, for a finger; a tablet's no larger than a phone's)
    float unit = touch ? std::min(frame * 1.7f, renut::gpu::overlay::DpiScale() * 0.72f) : std::max(frame, 0.86f);
    float free = bottom.x;  // its right end
    if (touch) {
      // clear of the controls, which a tablet has over the picture's corners, and of the game's prompts at the left:
      // smaller where that is not enough
      const ui::UnitScope units(unit);
      const Row row = Measure();
      const float low = bottom.y - U(24.0f);
      float from = ui::InFrame(0.27f, 1).x, to = bottom.x - U(18.0f);
      touch::ClearBand(low - LogoHeight(row.logo), low, &from, &to);
      free = to;
      if (row.width > to - from) unit *= std::max((to - from) / row.width, 0.5f);
    }
    const ui::UnitScope units(unit);
    const Row row = Measure();
    ImVec2 card_a, card_b;
    ui::CardPlace(ImGui::GetIO().DisplaySize, &card_a, &card_b);
    const float h = row.h, gap = row.gap, support = row.support, logo = row.logo, logo_h = LogoHeight(logo);
    const float right = touch ? free : ui::NarrowScreen(ImGui::GetIO().DisplaySize) ? bottom.x - U(18.0f) : std::min(card_b.x, bottom.x - U(18.0f));
    const float low = bottom.y - std::round(U(24.0f));
    const ImVec2 a(std::round(right - row.width), std::round(low - logo_h)), b(right, low);
    networks_top_ = a.y - U(8.0f);
    const bool shown = Begin("##menu_networks", a, b);
    if (shown) {
      ImDrawList* list = ImGui::GetWindowDrawList();
      const float edge = touch && free < bottom.x - U(18.0f) - 1.0f ? right + U(5.0f) : bottom.x;  // (beside a control: short of it)
      ui::Shade(list, ImVec2(a.x - U(110.0f), a.y - U(8.0f)), ImVec2(edge, b.y + U(8.0f)), false, edge - a.x - U(10.0f), 0.72f);
      float x = a.x;
      const float y = std::round((a.y + b.y - h) * 0.5f);
      ImGui::SetCursorScreenPos(ImVec2(x, y));
      if (SocialButton(Social::kHeart, ImVec2(support, h), false, T("Apoyar"))) {
        REXLOG_INFO("[brand] the main menu's Apoyar: its page");
        options_ui::OpenSupport();
      }
      x += support;
      for (const Social social : kNetworks) {
        x += gap;
        ImGui::SetCursorScreenPos(ImVec2(x, y));
        SocialButton(social, ImVec2(h, h), false, "");
        x += h;
      }
      LogoAt(list, ImVec2(x + U(16.0f), a.y), logo);
    }
    End(shown, alpha_ * networks_);
  }

  // mk9-lauta (2026-11-12): Kratos on his way (mk9_kratos.h): a line over the networks, and his restart once he is here.
  void Fetching() {
    using ui::U;
    const kratos::Fetch fetch = kratos::FetchStatus();
    if (!fetch.downloading && !fetch.ready) return;
    const float size = U(16.0f), h = std::round(U(34.0f)), pad = U(12.0f);
    const std::string line = fetch.ready ? std::string(T("Kratos listo: aparece la próxima vez que abras el juego"))
                                         : fmt::format(fmt::runtime(T("Descargando a Kratos… {}%")),
                                                       int(std::clamp(fetch.progress, 0.0f, 1.0f) * 100.0f));
    const float text = ui::TextWidth(ui::Face::kStrong, size, line);
    const float button = fetch.ready ? ui::ButtonWidth(T("Reiniciar ahora"), h) + pad : 0.0f;
    ImVec2 end = ui::InFrame(1, 0.905f);
    ImVec2 card_a, card_b;
    ui::CardPlace(ImGui::GetIO().DisplaySize, &card_a, &card_b);
    float left = 0.0f, right = std::min(card_b.x, end.x - U(18.0f));
    if (touch::Visible()) {  // a phone: over its larger row and clear of the controls
      end.y = std::min(end.y, networks_top_ - U(6.0f));
      touch::ClearBand(end.y - h, end.y, &left, &right);
      end.x = std::min(end.x, right + U(4.0f));
    }
    const ImVec2 b(right, std::round(end.y)), a(std::round(right - text - button), b.y - h);
    const bool shown = Begin("##menu_fetch", a, b);
    if (shown) {
      ImDrawList* list = ImGui::GetWindowDrawList();
      ui::Shade(list, ImVec2(a.x - U(70.0f), a.y), ImVec2(end.x, b.y), false, end.x - a.x, 0.86f);
      ui::Text(list, ui::Face::kStrong, size, ImVec2(a.x, a.y + (h - size * 1.24f) * 0.5f), fetch.ready ? ui::color::kGood : ui::color::kText, line);
      if (fetch.ready) {  // he comes with a restart: one click
        ImGui::SetCursorScreenPos(ImVec2(b.x - button + pad, a.y));
        if (ui::Button("##restart", T("Reiniciar ahora"), ImVec2(button - pad, h))) updater::Restart();
      }
    }
    End(shown, alpha_);
  }

  float alpha_ = 0.0f, networks_ = 1.0f;
  float networks_top_ = FLT_MAX;  // the row's, as last drawn
};

}  // namespace

void OnMenuText(std::string_view key) {
  constexpr std::string_view kDescription = "Desc";
  if (key.size() <= kDescription.size() || key.substr(key.size() - kDescription.size()) != kDescription) return;
  key.remove_suffix(kDescription.size());
  // the pages with the items and the prompts at the left: 1-4 PLAYERS and their lists (Kombat, Training, Versus)
  static constexpr std::string_view kLeft[] = {
      "Fight", "Story", "ChallengeTower", "Training", "XboxLIVE", "XboxLIVE2Player", "Online", "Online2Player", "Extras",
      "Options", "Ladder", "TagLadder", "TeamLadder", "SlotMachine", "TestYourMight", "TestYourSight", "TestYourStrike",
      "Tutorial", "FatalityTraining", "PracticeMode", "TagPractice", "Versus2Mode", "Versus3Mode", "Versus4Mode",
      "VersusOneOnOne", "VersusTwoOnTwo"};
  const bool right = std::find(std::begin(kLeft), std::end(kLeft), key) == std::end(kLeft);
  if (g_prompts_right.exchange(right, std::memory_order_relaxed) != right) {
    REXLOG_INFO("[brand] the game's menu is on {}: {}", right ? "Extras or Options" : "its first pages", key);
  }
}

void Install() {
  static std::once_flag once;
  std::call_once(once, [] {
    static MenuCorner corner;
    renut::gpu::overlay::AddDialog(&corner);
  });
}

}  // namespace mk9::brand
