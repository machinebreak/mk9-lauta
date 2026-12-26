// mk9-lauta (2026-12-22): the overlay in the game's style (mk_style.h).

#include "ui/mk_style.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>

#include "imgui_internal.h"

#include "mk9_overlay_input.h"
#include "mk9_platform.h"
#include "mk9_touch.h"
#include "options_ui.h"
#include "renut_engine/gpu/overlay/overlay_ui.h"

namespace mk9::ui {

namespace {
float g_units = 0.0f;  // a UnitScope's (0: the menus' size)
}

float Units() { return g_units > 0.0f ? g_units : options_ui::UiScale(); }
UnitScope::UnitScope(float units) : before_(g_units) { g_units = units; }
UnitScope::~UnitScope() { g_units = before_; }

ImU32 Fade(ImU32 color, float alpha) {
  const float a = float((color >> IM_COL32_A_SHIFT) & 0xFF) * std::clamp(alpha, 0.0f, 1.0f);
  return (color & ~IM_COL32_A_MASK) | (ImU32(a + 0.5f) << IM_COL32_A_SHIFT);
}

Ink Fade(Ink ink, float alpha) {
  ink.top = Fade(ink.top, alpha);
  ink.bottom = Fade(ink.bottom, alpha);
  ink.outline = Fade(ink.outline, alpha);
  ink.shadow = Fade(ink.shadow, alpha);
  return ink;
}

ImU32 Blend(ImU32 a, ImU32 b, float t) {
  t = std::clamp(t, 0.0f, 1.0f);
  ImU32 out = 0;
  for (const int shift : {IM_COL32_R_SHIFT, IM_COL32_G_SHIFT, IM_COL32_B_SHIFT, IM_COL32_A_SHIFT}) {
    const float x = float((a >> shift) & 0xFF), y = float((b >> shift) & 0xFF);
    out |= ImU32(x + (y - x) * t + 0.5f) << shift;
  }
  return out;
}

//                       top                              bottom                          outline                      width
const Ink kInkTitle{IM_COL32(255, 255, 255, 255), IM_COL32(244, 203, 52, 255), IM_COL32(140, 20, 16, 255), 4.0f};
const Ink kInkItem{IM_COL32(44, 12, 9, 255), IM_COL32(150, 34, 18, 255), IM_COL32(142, 112, 56, 255), 2.0f};
const Ink kInkItemHot{IM_COL32(74, 20, 13, 255), IM_COL32(196, 52, 26, 255), IM_COL32(214, 168, 84, 255), 2.0f};
const Ink kInkItemChosen{IM_COL32(98, 26, 16, 255), IM_COL32(246, 62, 30, 255), IM_COL32(255, 206, 104, 255), 2.0f};
const Ink kInkHeading{IM_COL32(255, 243, 206, 255), IM_COL32(236, 172, 62, 255), IM_COL32(78, 16, 10, 255), 2.0f};
const Ink kInkButton{IM_COL32(255, 247, 228, 255), IM_COL32(246, 202, 134, 255), IM_COL32(58, 12, 8, 255), 2.0f};
const Ink kInkPrompt{IM_COL32(255, 224, 176, 255), IM_COL32(242, 140, 92, 255), IM_COL32(96, 16, 12, 255), 2.0f};
const Ink kInkGood{IM_COL32(222, 255, 190, 255), IM_COL32(104, 196, 60, 255), IM_COL32(18, 52, 12, 255), 2.0f};
const Ink kInkBad{IM_COL32(255, 206, 190, 255), IM_COL32(232, 62, 40, 255), IM_COL32(66, 8, 6, 255), 2.0f};
const Ink kInkFaint{IM_COL32(190, 172, 152, 255), IM_COL32(140, 116, 92, 255), IM_COL32(26, 10, 8, 255), 2.0f};

// --- text -------------------------------------------------------------------------------------------------------------

namespace {

ImFont *g_strong = nullptr, *g_condensed = nullptr;  // UseFonts

ImFont* FontOf(Face face) {
  ImFont* font = face == Face::kStrong      ? (g_strong ? g_strong : renut::gpu::overlay::StrongFont())
                 : face == Face::kCondensed ? (g_condensed ? g_condensed : renut::gpu::overlay::TitleFont())
                                            : ImGui::GetIO().FontDefault;
  return font ? font : ImGui::GetFont();
}

// The overlay's title font for capitals of a height (Barlow Condensed's are 0.7 of its size).
constexpr float kCondensedCapital = 0.70f;

}  // namespace

void UseFonts(ImFont* strong, ImFont* condensed) {
  g_strong = strong;
  g_condensed = condensed;
}

std::string Upper(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (size_t i = 0; i < text.size(); ++i) {
    const uint8_t c = uint8_t(text[i]);
    if (c >= 'a' && c <= 'z') {
      out.push_back(char(c - 'a' + 'A'));
    } else if (c == 0xC3 && i + 1 < text.size()) {  // U+00C0 to U+00FF: the lower ones 0x20 past their capitals
      const uint8_t d = uint8_t(text[++i]);
      out.push_back(char(c));
      out.push_back(char(d >= 0xA0 && d != 0xB7 && d != 0xBF ? d - 0x20 : d));
    } else {
      out.push_back(char(c));
    }
  }
  return out;
}

float WordsWidth(std::string_view text, float cap, const Ink& ink) {
  if (CanLetter(text)) return LetterWidth(text, cap, ink);
  return TextWidth(Face::kCondensed, cap / kCondensedCapital, text);
}

float Words(ImDrawList* list, const ImVec2& pos, std::string_view text, float cap, const Ink& ink) {
  if (CanLetter(text)) return Letter(list, pos, text, cap, ink);
  ImFont* font = FontOf(Face::kCondensed);
  const float size = cap / kCondensedCapital;
  const ImVec2 at(pos.x, pos.y - (size - cap) * 0.62f);  // the capitals' top at pos.y
  const char* begin = text.data();
  const char* end = begin + text.size();
  const float d = std::max(1.0f, ink.drop * cap), o = std::max(1.0f, cap / 26.0f) * (ink.width > 3.0f ? 1.6f : 1.0f);
  if (ink.shadow & IM_COL32_A_MASK) list->AddText(font, size, ImVec2(at.x + d, at.y + d), ink.shadow, begin, end);
  if (ink.outline) {
    for (int i = 0; i < 8; ++i) {
      const float a = float(i) * 0.7853982f;
      list->AddText(font, size, ImVec2(at.x + std::cos(a) * o, at.y + std::sin(a) * o), ink.outline, begin, end);
    }
  }
  const int from = list->VtxBuffer.Size;
  list->AddText(font, size, at, IM_COL32_WHITE, begin, end);
  ImGui::ShadeVertsLinearColorGradientKeepAlpha(list, from, list->VtxBuffer.Size, ImVec2(0, pos.y),
                                                ImVec2(0, pos.y + cap), ink.top, ink.bottom);
  return font->CalcTextSizeA(size, FLT_MAX, 0, begin, end).x;
}

float TextWidth(Face face, float size, std::string_view text) {
  return FontOf(face)->CalcTextSizeA(size, FLT_MAX, 0, text.data(), text.data() + text.size()).x;
}

float Text(ImDrawList* list, Face face, float size, const ImVec2& pos, ImU32 color, std::string_view text, float fit,
           bool shadow) {
  ImFont* font = FontOf(face);
  std::string cut;
  float width = TextWidth(face, size, text);
  if (fit > 0 && width > fit) {
    const float dots = TextWidth(face, size, "…");
    size_t n = text.size();
    while (n > 0) {
      do --n;
      while (n > 0 && (uint8_t(text[n]) & 0xC0) == 0x80);  // a whole letter at a time
      if (TextWidth(face, size, text.substr(0, n)) + dots <= fit) break;
    }
    cut = std::string(text.substr(0, n)) + "…";
    text = cut;
    width = TextWidth(face, size, text);
  }
  const ImVec2 at(std::round(pos.x), std::round(pos.y));
  if (shadow) {
    const float d = std::max(1.0f, std::round(size / 15.0f));
    const ImU32 dark = Fade(IM_COL32(0, 0, 0, 210), float((color >> IM_COL32_A_SHIFT) & 0xFF) / 255.0f);
    list->AddText(font, size, ImVec2(at.x + d, at.y + d), dark, text.data(), text.data() + text.size());
  }
  list->AddText(font, size, at, color, text.data(), text.data() + text.size());
  return width;
}

float Paragraph(ImDrawList* list, Face face, float size, const ImVec2& pos, float width, ImU32 color,
                std::string_view text) {
  ImFont* font = FontOf(face);
  const float height = font->CalcTextSizeA(size, FLT_MAX, width, text.data(), text.data() + text.size()).y;
  if (list) {
    list->AddText(font, size, ImVec2(std::round(pos.x), std::round(pos.y)), color, text.data(),
                  text.data() + text.size(), width);
  }
  return height;
}

std::vector<std::string> Lines(Face face, float size, std::string_view text, float width) {
  std::vector<std::string> lines;
  while (true) {
    const size_t end = std::min(text.find('\n'), text.size());
    std::string line;
    for (size_t at = 0; at <= end;) {
      const size_t space = std::min(text.substr(0, end).find(' ', at), end);
      const std::string word(text.substr(at, space - at)), longer = line.empty() ? word : line + " " + word;
      if (!line.empty() && TextWidth(face, size, longer) > width) {
        lines.push_back(line);
        line = word;
      } else {
        line = longer;
      }
      at = space + 1;
    }
    lines.push_back(line);
    if (end >= text.size()) return lines;
    text.remove_prefix(end + 1);
  }
}

void ApplyStyle() {
  ImGuiStyle& style = ImGui::GetStyle();
  style.WindowRounding = style.ChildRounding = style.PopupRounding = 0.0f;
  style.FrameRounding = style.GrabRounding = style.TabRounding = 0.0f;
  style.ScrollbarRounding = 2.0f;
  style.WindowBorderSize = 1.0f;
  style.PopupBorderSize = 1.0f;
  style.FrameBorderSize = 1.0f;
  ImVec4* c = style.Colors;
  const auto v = [](ImU32 color) { return ImGui::ColorConvertU32ToFloat4(color); };
  c[ImGuiCol_Text] = v(color::kText);
  c[ImGuiCol_TextDisabled] = v(color::kFaint);
  c[ImGuiCol_WindowBg] = v(IM_COL32(13, 8, 7, 245));
  c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
  c[ImGuiCol_PopupBg] = v(IM_COL32(20, 10, 8, 250));
  c[ImGuiCol_Border] = v(IM_COL32(122, 84, 42, 150));
  c[ImGuiCol_FrameBg] = v(IM_COL32(30, 16, 13, 235));
  c[ImGuiCol_FrameBgHovered] = v(IM_COL32(56, 24, 16, 240));
  c[ImGuiCol_FrameBgActive] = v(IM_COL32(72, 28, 16, 245));
  c[ImGuiCol_Button] = v(IM_COL32(72, 18, 11, 240));
  c[ImGuiCol_ButtonHovered] = v(IM_COL32(150, 48, 18, 255));
  c[ImGuiCol_ButtonActive] = v(IM_COL32(196, 78, 24, 255));
  c[ImGuiCol_Header] = v(IM_COL32(112, 30, 14, 210));
  c[ImGuiCol_HeaderHovered] = v(IM_COL32(164, 58, 18, 230));
  c[ImGuiCol_HeaderActive] = v(IM_COL32(196, 78, 24, 245));
  c[ImGuiCol_CheckMark] = v(color::kGold);
  c[ImGuiCol_SliderGrab] = v(color::kGold);
  c[ImGuiCol_SliderGrabActive] = v(IM_COL32(255, 224, 150, 255));
  c[ImGuiCol_ScrollbarBg] = v(IM_COL32(0, 0, 0, 70));
  c[ImGuiCol_ScrollbarGrab] = v(IM_COL32(110, 74, 38, 220));
  c[ImGuiCol_ScrollbarGrabHovered] = v(IM_COL32(158, 110, 54, 255));
  c[ImGuiCol_ScrollbarGrabActive] = v(color::kGold);
  c[ImGuiCol_Separator] = v(IM_COL32(122, 84, 42, 110));
  c[ImGuiCol_TextSelectedBg] = v(IM_COL32(200, 104, 30, 130));
  c[ImGuiCol_NavCursor] = ImVec4(0, 0, 0, 0);  // each control here draws its own (ItemLit)
  c[ImGuiCol_TableHeaderBg] = v(IM_COL32(48, 14, 10, 235));
  c[ImGuiCol_TableRowBgAlt] = v(IM_COL32(255, 220, 180, 9));
  c[ImGuiCol_TableBorderLight] = v(IM_COL32(122, 84, 42, 60));
  c[ImGuiCol_TableBorderStrong] = v(IM_COL32(122, 84, 42, 120));
  c[ImGuiCol_InputTextCursor] = v(color::kGold);
}

// --- frames -----------------------------------------------------------------------------------------------------------

namespace {

void Across(ImDrawList* list, const ImVec2& a, const ImVec2& b, ImU32 left, ImU32 right) {
  list->AddRectFilledMultiColor(a, b, left, right, right, left);
}
void Down(ImDrawList* list, const ImVec2& a, const ImVec2& b, ImU32 top, ImU32 bottom) {
  list->AddRectFilledMultiColor(a, b, top, top, bottom, bottom);
}

float Pixel() { return std::max(1.0f, std::round(Units())); }

}  // namespace

void OrnateFrame(ImDrawList* list, const ImVec2& a, const ImVec2& b, float alpha, bool filled) {
  const float c = std::round(U(26.0f));
  const Sprite s = Get(Art::kFrame, 420.0f * c / 32.0f);
  const ImU32 tint = IM_COL32(255, 255, 255, int(255 * std::clamp(alpha, 0.0f, 1.0f)));
  if (!s) {
    if (filled) Down(list, a, b, Fade(IM_COL32(10, 4, 4, 240), alpha), Fade(IM_COL32(86, 12, 6, 240), alpha));
    list->AddRect(a, b, Fade(color::kGoldDim, alpha), 0, 0, Pixel() * 2.0f);
    return;
  }
  // the art's own cuts (420 x 252): 32 at each corner, with its key; between them the frame's lines alone (25 across, 22
  // down), over the inside, which goes from line to line; the right side's where the half sun does not cover it, for both
  const float ex = std::round(c * 25.0f / 32.0f), ey = std::round(c * 22.0f / 32.0f);
  const auto u = [](float x) { return x / 420.0f; };
  const auto v = [](float y) { return y / 252.0f; };
  const auto piece = [&](float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1) {
    list->AddImage(s.texture, ImVec2(x0, y0), ImVec2(x1, y1), ImVec2(u(u0), v(v0)), ImVec2(u(u1), v(v1)), tint);
  };
  if (filled) {
    piece(a.x + ex, a.y + ey, b.x - ex, b.y - ey, 25, 22, 395, 230);
    piece(a.x, a.y, a.x + c, a.y + c, 0, 0, 32, 32);
    piece(b.x - c, a.y, b.x, a.y + c, 388, 0, 420, 32);
    piece(a.x, b.y - c, a.x + c, b.y, 0, 220, 32, 252);
    piece(b.x - c, b.y - c, b.x, b.y, 388, 220, 420, 252);
  } else {
    // over an inside of the caller's own: the corners without theirs, and the bottom line's light dying away upward
    Down(list, ImVec2(a.x + ex, b.y - ey - U(46.0f)), ImVec2(b.x - ex, b.y - ey), IM_COL32(150, 34, 4, 0), Fade(IM_COL32(150, 34, 4, 150), alpha));
    piece(a.x, a.y, a.x + c, a.y + ey, 0, 0, 32, 22);
    piece(a.x, a.y + ey, a.x + ex, a.y + c, 0, 22, 25, 32);
    piece(b.x - c, a.y, b.x, a.y + ey, 388, 0, 420, 22);
    piece(b.x - ex, a.y + ey, b.x, a.y + c, 395, 22, 420, 32);
    piece(a.x, b.y - ey, a.x + c, b.y, 0, 230, 32, 252);
    piece(a.x, b.y - c, a.x + ex, b.y - ey, 0, 220, 25, 230);
    piece(b.x - c, b.y - ey, b.x, b.y, 388, 230, 420, 252);
    piece(b.x - ex, b.y - c, b.x, b.y - ey, 395, 220, 420, 230);
  }
  piece(a.x + c, a.y, b.x - c, a.y + ey, 60, 0, 360, 22);
  piece(a.x + c, b.y - ey, b.x - c, b.y, 60, 230, 360, 252);
  // (the left corners' line is 1.8 of the art's pixels further in than the right ones')
  const float in = std::round(c * 1.8f / 32.0f);
  piece(a.x + in, a.y + c, a.x + ex + in, b.y - c, 420, 36, 395, 62);
  piece(b.x - ex, a.y + c, b.x, b.y - c, 395, 36, 420, 62);
  // their lower ends take the bottom's light, little by little
  const float low = std::min(c * 44.0f / 32.0f, (b.y - a.y) * 0.5f - c);
  if (low <= 0.0f) return;
  const int from = list->VtxBuffer.Size;
  piece(a.x + in, b.y - c - low, a.x + ex + in, b.y - c, 420, 176, 395, 220);
  piece(b.x - ex, b.y - c - low, b.x, b.y - c, 395, 176, 420, 220);
  for (int i = from; i < list->VtxBuffer.Size; ++i) {
    ImDrawVert& v = list->VtxBuffer[i];
    if (v.pos.y < b.y - c - 0.5f) v.col = Fade(v.col, 0);
  }
}

ImVec2 FrameInset() { return ImVec2(std::round(U(19.0f)), std::round(U(16.0f))); }

void GoldRule(ImDrawList* list, const ImVec2& a, float width, float alpha) {
  const float t = Pixel(), half = width * 0.5f;
  const ImU32 none = Fade(color::kGold, 0), gold = Fade(IM_COL32(222, 170, 88, 255), alpha);
  Across(list, a, ImVec2(a.x + half * 0.5f, a.y + t), none, gold);
  list->AddRectFilled(ImVec2(a.x + half * 0.5f, a.y), ImVec2(a.x + width - half * 0.5f, a.y + t), gold);
  Across(list, ImVec2(a.x + width - half * 0.5f, a.y), ImVec2(a.x + width, a.y + t), gold, none);
}

void Panel(ImDrawList* list, const ImVec2& a, const ImVec2& b, bool corners) {
  Down(list, a, b, IM_COL32(24, 12, 10, 222), IM_COL32(9, 4, 4, 232));
  const float t = Pixel();
  const ImU32 side = IM_COL32(140, 98, 50, 70), none = IM_COL32(140, 98, 50, 0);
  Down(list, a, ImVec2(a.x + t, b.y), side, none);
  Down(list, ImVec2(b.x - t, a.y), b, side, none);
  list->AddRectFilled(a, ImVec2(b.x, a.y + t), IM_COL32(196, 146, 76, 190));
  if (!corners) return;
  const float k = std::round(U(20.0f)), out = std::round(U(4.0f));
  const Sprite key = Get(Art::kKey, k);
  if (!key) return;
  const ImU32 tint = IM_COL32(255, 255, 255, 235);
  list->AddImage(key.texture, ImVec2(a.x - out, a.y - out), ImVec2(a.x - out + k, a.y - out + k), ImVec2(0, 0),
                 ImVec2(1, 1), tint);
  list->AddImage(key.texture, ImVec2(b.x + out - k, a.y - out), ImVec2(b.x + out, a.y - out + k), ImVec2(1, 0),
                 ImVec2(0, 1), tint);
}

float Heading(const char* text, float width, const char* note) {
  const float cap = std::round(U(17.0f)), height = std::round(U(34.0f));
  const ImVec2 at = ImGui::GetCursorScreenPos();
  ImDrawList* list = ImGui::GetWindowDrawList();
  float x = at.x + Words(list, ImVec2(at.x, at.y + U(6.0f)), Upper(text), cap, kInkHeading) + U(12.0f);
  if (note && *note) {
    const float size = U(15.0f);
    x += Text(list, Face::kRegular, size, ImVec2(x, at.y + U(6.0f) + cap - size * 0.80f), color::kFaint, note) + U(12.0f);
  }
  if (x < at.x + width) {
    const ImU32 gold = IM_COL32(196, 146, 76, 150);
    Across(list, ImVec2(x, at.y + U(6.0f) + cap * 0.55f), ImVec2(at.x + width, at.y + U(6.0f) + cap * 0.55f + Pixel()),
           gold, Fade(gold, 0));
  }
  ImGui::Dummy(ImVec2(width, height));
  return height;
}

// --- controls ---------------------------------------------------------------------------------------------------------

namespace {

bool g_pad_in_use = false;

// The selection's light behind a control: the game's message boxes and options light what is under the cursor so.
void Lit(ImDrawList* list, const ImVec2& a, const ImVec2& b, float strength, bool crescents) {
  const float t = Pixel(), middle = (a.x + b.x) * 0.5f;
  const ImU32 edge = Fade(IM_COL32(110, 26, 8, 255), 0.85f * strength), core = Fade(IM_COL32(226, 98, 24, 255), strength);
  Across(list, a, ImVec2(middle, b.y), edge, core);
  Across(list, ImVec2(middle, a.y), b, core, edge);
  const ImU32 line = Fade(IM_COL32(255, 206, 128, 255), strength), none = Fade(line, 0.15f);
  for (const float y : {a.y, b.y - t}) {
    Across(list, ImVec2(a.x, y), ImVec2(middle, y + t), none, line);
    Across(list, ImVec2(middle, y), ImVec2(b.x, y + t), line, none);
  }
  if (!crescents) return;
  const float h = (b.y - a.y) * 1.06f, w = h * 0.5f, lift = (h - (b.y - a.y)) * 0.5f;
  if (const Sprite s = Get(Art::kCrescent, w)) {
    const ImU32 tint = Fade(IM_COL32_WHITE, strength);
    list->AddImage(s.texture, ImVec2(a.x - w * 0.45f, a.y - lift), ImVec2(a.x + w * 0.55f, b.y + lift), ImVec2(0, 0),
                   ImVec2(1, 1), tint);
    list->AddImage(s.texture, ImVec2(b.x - w * 0.55f, a.y - lift), ImVec2(b.x + w * 0.45f, b.y + lift), ImVec2(1, 0),
                   ImVec2(0, 1), tint);
  }
}

// How lit an item is now, 0 to 1, easing over a tenth of a second (kept by the item's id).
float Glow(ImGuiID id, bool lit) {
  ImGuiStorage* storage = ImGui::GetStateStorage();
  float* value = storage->GetFloatRef(id ^ 0x5A5A17u, lit ? 1.0f : 0.0f);
  const float step = std::min(ImGui::GetIO().DeltaTime, 0.1f) / 0.11f;
  *value = std::clamp(*value + (lit ? step : -step), 0.0f, 1.0f);
  return *value;
}

}  // namespace

namespace {
bool g_focus_next = false, g_focus_held = false;

// After a control: the focus a page asked for its first one (FocusNext).
void TakeFocus() {
  if (!g_focus_next || g_focus_held || (GImGui->LastItemData.ItemFlags & (ImGuiItemFlags_Disabled | ImGuiItemFlags_NoNav))) return;
  g_focus_next = false;
  ImGui::FocusItem();
}
}  // namespace

bool NavInUse() { return GImGui->NavCursorVisible; }
void FocusNext(bool on) { g_focus_next = on; }
bool FocusWaits() { return g_focus_next; }
void HoldFocus(bool on) { g_focus_held = on; }

bool NothingAtLeft() {
  const ImGuiContext& g = *GImGui;
  return g.NavMoveSubmitted && g.NavMoveDir == ImGuiDir_Left && !(g.NavMoveFlags & ImGuiNavMoveFlags_IsTabbing) &&
         !g.NavMoveResultLocal.ID && !g.NavMoveResultLocalVisible.ID && !g.NavMoveResultOther.ID;
}

bool Pressable(const char* id, const ImVec2& size) {
  const bool pressed = ImGui::InvisibleButton(id, size, ImGuiButtonFlags_EnableNav);
  TakeFocus();
  return pressed;
}

bool ItemLit() {
  return ImGui::IsItemHovered() || (ImGui::IsItemFocused() && GImGui->NavCursorVisible);
}

float ButtonWidth(const char* label, float height, ButtonKind kind) {
  const float cap = std::round(height * 0.36f);
  return std::round(WordsWidth(Upper(label), cap, kInkButton) + height * (kind == ButtonKind::kQuiet ? 0.5f : 1.1f));
}

bool Button(const char* id, const char* label, const ImVec2& size, ButtonKind kind, bool enabled) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  if (!enabled) ImGui::BeginDisabled();
  const bool pressed = Pressable(id, size);
  const bool lit = enabled && ItemLit(), held = ImGui::IsItemActive();
  if (enabled && ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  if (!enabled) ImGui::EndDisabled();
  const float glow = Glow(ImGui::GetItemID(), lit), alpha = (enabled ? 1.0f : 0.42f) * ImGui::GetStyle().Alpha;
  ImDrawList* list = ImGui::GetWindowDrawList();
  const ImVec2 end(at.x + size.x, at.y + size.y);
  const float t = Pixel();
  if (kind != ButtonKind::kQuiet) {
    const bool primary = kind == ButtonKind::kPrimary;
    Down(list, at, end, Fade(primary ? IM_COL32(150, 30, 14, 250) : IM_COL32(44, 22, 18, 240), alpha),
         Fade(primary ? IM_COL32(74, 12, 7, 250) : IM_COL32(22, 10, 8, 240), alpha));
    if (glow > 0) Lit(list, at, end, glow * alpha * (held ? 1.0f : 0.92f), true);
    const ImU32 border = Blend(primary ? IM_COL32(214, 158, 78, 255) : IM_COL32(112, 78, 42, 210), color::kGold, glow);
    list->AddRect(at, end, Fade(border, alpha), 0, 0, primary ? t * 1.5f : t);
  }
  const std::string words = Upper(label);
  float cap = std::round(size.y * 0.36f);
  float width = WordsWidth(words, cap, kInkButton);
  if (width > size.x - size.y * 0.5f) {  // a long word in a narrow button: smaller
    cap *= std::max(0.6f, (size.x - size.y * 0.5f) / width);
    width = WordsWidth(words, cap, kInkButton);
  }
  // (red letters on the selection's light do not read)
  Ink ink = kind == ButtonKind::kDanger && glow < 0.5f ? kInkBad : kind == ButtonKind::kQuiet ? kInkFaint : kInkButton;
  if (kind == ButtonKind::kQuiet && glow > 0) ink = kInkHeading;
  if (alpha < 1.0f) ink = Fade(ink, alpha);
  Words(list, ImVec2(std::round(at.x + (size.x - width) * 0.5f), std::round(at.y + (size.y - cap) * 0.5f)), words, cap,
        ink);
  return pressed && enabled;
}

bool MenuItem(const char* id, const char* label, bool chosen, float width, float height, bool dot) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const bool pressed = Pressable(id, ImVec2(width, height));
  const bool lit = ItemLit();
  if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  const float glow = Glow(ImGui::GetItemID(), lit || chosen);
  ImDrawList* list = ImGui::GetWindowDrawList();
  const std::string words = Upper(label);
  const float cap = std::round(height * 0.47f);
  const float y = std::round(at.y + (height - cap) * 0.5f), middle = y + cap * 0.5f;
  const float left = at.x + height * 0.86f;
  if (chosen || glow > 0) {
    const float a = chosen ? 1.0f : glow * 0.45f;
    // the light, from under the selector out past the word, and the selector: the diamond between its two chevrons
    Draw(list, Art::kStreak, ImVec2(at.x - height * 0.9f, middle - height * 0.46f),
         ImVec2(at.x + width * 1.25f, middle + height * 0.46f), Fade(IM_COL32_WHITE, a));
  }
  if (chosen) {
    const float beat = 0.86f + 0.14f * std::sin(float(ImGui::GetTime()) * 3.4f);
    const float size = height * 0.62f;
    const ImVec2 center(at.x + height * 0.30f, middle);
    const ImU32 tint = Fade(IM_COL32_WHITE, beat);
    if (!DrawTurned(list, Art::kDiamond, center, ImVec2(size, size), 0, tint)) {
      const float r = size * 0.24f;
      list->AddQuadFilled(ImVec2(center.x, center.y - r), ImVec2(center.x + r, center.y), ImVec2(center.x, center.y + r),
                          ImVec2(center.x - r, center.y), color::kGold);
    }
    const float chevron = height * 0.36f, away = height * (0.35f + 0.03f * beat);
    DrawTurned(list, Art::kChevron, ImVec2(center.x, center.y - away), ImVec2(chevron, chevron), 0, tint);
    DrawTurned(list, Art::kChevron, ImVec2(center.x, center.y + away), ImVec2(chevron, chevron), 3.1415927f, tint);
  }
  const Ink& ink = chosen ? kInkItemChosen : lit ? kInkItemHot : kInkItem;
  const float end = left + Words(list, ImVec2(left, y), words, cap, ink);
  if (dot) {
    const float beat = 0.6f + 0.4f * std::sin(float(ImGui::GetTime()) * 4.0f);
    list->AddCircleFilled(ImVec2(end + height * 0.24f, y + cap * 0.18f), height * 0.075f,
                          Fade(color::kEmber, 0.55f + 0.45f * beat));
  }
  return pressed;
}

bool Tabs(const char* id, const std::vector<std::string>& labels, int* current, float width) {
  ImGui::PushID(id);
  const float height = std::round(U(40.0f)), cap = std::round(U(15.0f));
  float total = 0;
  std::vector<float> widths;
  for (const std::string& label : labels) {
    widths.push_back(WordsWidth(Upper(label), cap, kInkFaint) + U(30.0f));
    total += widths.back();
  }
  const float squeeze = total > width ? width / total : 1.0f;  // narrow: the words closer, then smaller
  bool changed = false;
  const ImVec2 at = ImGui::GetCursorScreenPos();
  ImDrawList* list = ImGui::GetWindowDrawList();
  list->AddRectFilled(ImVec2(at.x, at.y + height - Pixel()), ImVec2(at.x + width, at.y + height),
                      IM_COL32(140, 98, 50, 90));
  float x = at.x;
  for (int i = 0; i < int(labels.size()); ++i) {
    const float w = widths[size_t(i)] * squeeze;
    ImGui::SetCursorScreenPos(ImVec2(x, at.y));
    ImGui::PushID(i);
    if (Pressable("##tab", ImVec2(w, height)) && *current != i) {
      *current = i;
      changed = true;
    }
    const bool chosen = *current == i, lit = ItemLit();
    if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    const float glow = Glow(ImGui::GetItemID(), chosen || lit);
    ImGui::PopID();
    if (chosen) {
      const ImU32 light = IM_COL32(232, 104, 28, 120);
      Down(list, ImVec2(x, at.y + height * 0.35f), ImVec2(x + w, at.y + height), Fade(light, 0), light);
      list->AddRectFilled(ImVec2(x, at.y + height - Pixel() * 3.0f), ImVec2(x + w, at.y + height), color::kGold);
    } else if (glow > 0) {
      list->AddRectFilled(ImVec2(x, at.y + height - Pixel() * 2.0f), ImVec2(x + w, at.y + height),
                          Fade(color::kGoldDim, glow));
    }
    const std::string words = Upper(labels[size_t(i)]);
    const Ink& ink = chosen ? kInkHeading : lit ? kInkButton : kInkFaint;
    const float room = w - U(12.0f);
    float c = cap, text = WordsWidth(words, c, ink);
    if (text > room) {
      c *= room / text;
      text = room;
    }
    Words(list, ImVec2(std::round(x + (w - text) * 0.5f), std::round(at.y + (height - c) * 0.46f)), words, c, ink);
    x += w;
  }
  ImGui::SetCursorScreenPos(at);
  ImGui::Dummy(ImVec2(width, height));
  ImGui::PopID();
  return changed;
}

namespace {

// Left (-1) or right (+1) pressed while the last item has the focus: its own keys then, not the navigation's (but the
// ones it has no use for: left, right).
int Sideways(bool left = true, bool right = true) {
  if (!ImGui::IsItemFocused() || !GImGui->NavCursorVisible) return 0;
  const ImGuiID id = ImGui::GetItemID();
  int step = 0;
  for (const auto& [key, way] : {std::pair{ImGuiKey_LeftArrow, -1}, {ImGuiKey_RightArrow, 1},
                                 {ImGuiKey_GamepadDpadLeft, -1}, {ImGuiKey_GamepadDpadRight, 1},
                                 {ImGuiKey_GamepadLStickLeft, -1}, {ImGuiKey_GamepadLStickRight, 1}}) {
    if (!(way < 0 ? left : right)) continue;
    ImGui::SetKeyOwner(key, id);
    if (ImGui::IsKeyPressed(key, ImGuiInputFlags_Repeat, id)) step = way;
  }
  return step;
}

}  // namespace

bool Selector(const char* id, const std::vector<std::string>& values, int* current, const ImVec2& size, bool ends) {
  const ImVec2 at = ImGui::GetCursorScreenPos(), end(at.x + size.x, at.y + size.y);
  const bool pressed = Pressable(id, size);
  const bool lit = ItemLit();
  if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  const int count = int(values.size());
  int step = Sideways(!ends || *current > 0, !ends || *current < count - 1);
  const float third = size.x / 3.0f, mouse = ImGui::GetIO().MousePos.x;
  if (pressed) step = !g_pad_in_use && mouse < at.x + third ? -1 : 1;
  bool changed = false;
  if (step && count > 1) {
    *current = (std::clamp(*current, 0, count - 1) + step + count) % count;
    changed = true;
  }
  ImDrawList* list = ImGui::GetWindowDrawList();
  const float glow = Glow(ImGui::GetItemID(), lit);
  Down(list, at, end, IM_COL32(34, 17, 14, 235), IM_COL32(18, 8, 7, 235));
  if (glow > 0) Lit(list, at, end, glow * 0.85f, false);
  list->AddRect(at, end, Blend(IM_COL32(104, 72, 38, 190), color::kGold, glow), 0, 0, Pixel());
  // the arrows
  const float h = size.y * 0.42f, w = h * 2.0f * 0.9f, pad = size.y * 0.24f, y = at.y + (size.y - h) * 0.5f;
  const ImU32 left = Fade(IM_COL32_WHITE, mouse < at.x + third && ImGui::IsItemHovered() ? 1.0f : 0.55f + 0.35f * glow);
  const ImU32 right = Fade(IM_COL32_WHITE, mouse >= at.x + third && ImGui::IsItemHovered() ? 1.0f : 0.55f + 0.35f * glow);
  if (const Sprite s = Get(Art::kArrow, w)) {
    list->AddImage(s.texture, ImVec2(at.x + pad, y), ImVec2(at.x + pad + w, y + h), ImVec2(0, 0), ImVec2(1, 1), left);
    list->AddImage(s.texture, ImVec2(end.x - pad - w, y), ImVec2(end.x - pad, y + h), ImVec2(1, 0), ImVec2(0, 1), right);
  } else {
    const float r = size.y * 0.16f, cy = at.y + size.y * 0.5f;
    list->AddTriangleFilled(ImVec2(at.x + pad, cy), ImVec2(at.x + pad + r * 1.4f, cy - r), ImVec2(at.x + pad + r * 1.4f, cy + r), Fade(color::kGold, 0.8f));
    list->AddTriangleFilled(ImVec2(end.x - pad, cy), ImVec2(end.x - pad - r * 1.4f, cy + r), ImVec2(end.x - pad - r * 1.4f, cy - r), Fade(color::kGold, 0.8f));
  }
  if (*current >= 0 && *current < count) {
    const float text_size = std::round(size.y * 0.46f), room = size.x - (pad + w) * 2.0f - pad;
    const std::string& value = values[size_t(*current)];
    const float width = std::min(room, TextWidth(Face::kStrong, text_size, value));
    Text(list, Face::kStrong, text_size,
         ImVec2(at.x + (size.x - width) * 0.5f, at.y + (size.y - text_size * 1.2f) * 0.5f),
         Blend(color::kText, IM_COL32_WHITE, glow), value, room, glow > 0.5f);
  }
  return changed;
}

bool Switch(const char* id, bool* on, const ImVec2& size, bool ends) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  bool changed = Pressable(id, size);
  if (const int step = Sideways(!ends || *on, !ends || !*on); step && (step > 0) != *on) changed = true;
  if (changed) *on = !*on;
  const bool lit = ItemLit();
  if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  const float glow = Glow(ImGui::GetItemID(), lit), set = Glow(ImGui::GetItemID() ^ 0x77u, *on);
  // the track at the right end of the item, whatever its width
  ImDrawList* list = ImGui::GetWindowDrawList();
  const float h = std::round(size.y * 0.62f), w = std::round(h * 2.1f);
  const ImVec2 a(at.x + size.x - w, std::round(at.y + (size.y - h) * 0.5f)), b(a.x + w, a.y + h);
  Down(list, a, b, Blend(IM_COL32(30, 18, 16, 240), IM_COL32(204, 88, 24, 255), set),
       Blend(IM_COL32(16, 9, 8, 240), IM_COL32(126, 32, 12, 255), set));
  list->AddRect(a, b, Blend(Blend(IM_COL32(104, 72, 38, 200), IM_COL32(222, 168, 84, 255), set), color::kGold, glow), 0,
                0, Pixel());
  const float k = h - Pixel() * 6.0f, x = a.x + Pixel() * 3.0f + (w - k - Pixel() * 6.0f) * set;
  const ImVec2 k0(x, a.y + Pixel() * 3.0f), k1(x + k, k0.y + k);
  Down(list, k0, k1, Blend(IM_COL32(136, 118, 100, 255), IM_COL32(255, 238, 190, 255), set),
       Blend(IM_COL32(92, 78, 66, 255), IM_COL32(232, 176, 84, 255), set));
  return changed;
}

bool Slider(const char* id, int* value, int lo, int hi, int step, const ImVec2& size, bool* done) {
  const ImVec2 at = ImGui::GetCursorScreenPos(), end(at.x + size.x, at.y + size.y);
  const bool pressed = Pressable(id, size);
  const bool lit = ItemLit(), held = ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left);
  if (ImGui::IsItemHovered() || held) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  const int before = *value;
  static int from = 0;  // what it was when it was taken
  // mk9-lauta (2026-12-26): a finger moves it once it goes sideways, or takes it to where it tapped: up and down it is
  // the page that moves, whose sliders changed under the thumb
  static bool moves = true;
  const ImGuiIO& io = ImGui::GetIO();
  const bool finger = io.MouseSource == ImGuiMouseSource_TouchScreen;
  if (ImGui::IsItemActivated()) {
    from = before;
    moves = !finger;
  }
  if (held && std::fabs(io.MousePos.x - io.MouseClickedPos[0].x) > renut::gpu::overlay::FingerSlop() * 0.6f) moves = true;
  if (held && moves) renut::gpu::overlay::KeepDrag();
  // the value's room at the right, as wide as the widest, and the track in the rest
  const float text_size = std::round(size.y * 0.46f), room = TextWidth(Face::kStrong, text_size, "100 %");
  const float h = std::round(size.y * 0.62f), k = std::round(h * 0.62f);  // the knob
  const float x0 = at.x + k * 0.5f, x1 = end.x - room - size.y * 0.40f - k * 0.5f;
  if ((held && moves) || (pressed && finger)) {
    const float t = std::clamp((io.MousePos.x - x0) / std::max(1.0f, x1 - x0), 0.0f, 1.0f);
    *value = std::min(hi, lo + int(std::lround(t * float(hi - lo) / float(step))) * step);
  }
  const int way = Sideways();
  if (way) *value = std::clamp((way > 0 ? *value / step + 1 : (*value + step - 1) / step - 1) * step, lo, hi);
  if (done) *done = (ImGui::IsItemDeactivated() && *value != from) || (way && *value != before);

  ImDrawList* list = ImGui::GetWindowDrawList();
  const float glow = Glow(ImGui::GetItemID(), lit || held), middle = std::round(at.y + size.y * 0.5f);
  const float x = std::round(x0 + (x1 - x0) * std::clamp(float(*value - lo) / float(hi - lo), 0.0f, 1.0f));
  const float thick = std::max(2.0f, std::round(size.y * 0.09f));  // half of the track's
  const ImVec2 a(x0 - k * 0.5f, middle - thick), b(x1 + k * 0.5f, middle + thick);
  Down(list, a, b, IM_COL32(30, 18, 16, 240), IM_COL32(16, 9, 8, 240));
  Down(list, a, ImVec2(x, b.y), IM_COL32(204, 88, 24, 255), IM_COL32(126, 32, 12, 255));
  list->AddRect(a, b, Blend(IM_COL32(104, 72, 38, 200), color::kGold, glow), 0, 0, Pixel());
  const ImVec2 k0(x - std::round(k * 0.5f), std::round(middle - h * 0.5f)), k1(k0.x + k, k0.y + h);
  Down(list, k0, k1, IM_COL32(255, 238, 190, 255), IM_COL32(232, 176, 84, 255));
  list->AddRect(k0, k1, Blend(IM_COL32(92, 56, 22, 255), IM_COL32_WHITE, glow), 0, 0, Pixel());
  const std::string words = std::to_string(*value) + " %";
  Text(list, Face::kStrong, text_size,
       ImVec2(end.x - TextWidth(Face::kStrong, text_size, words), at.y + (size.y - text_size * 1.2f) * 0.5f),
       Blend(color::kText, IM_COL32_WHITE, glow), words);
  return *value != before;
}

bool Field(const char* id, const char* hint, char* buffer, size_t size, float width, ImGuiInputTextFlags flags, float height) {
  ImGui::SetNextItemWidth(width);
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                      ImVec2(U(12.0f), height > 0 ? std::max(0.0f, (height - ImGui::GetFontSize()) * 0.5f) : U(10.0f)));
  const bool done = ImGui::InputTextWithHint(id, hint, buffer, size, flags);
  ImGui::PopStyleVar();
  TakeFocus();
  if (ItemLit() || ImGui::IsItemActive()) {
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    ImGui::GetWindowDrawList()->AddRect(a, b, ImGui::IsItemActive() ? color::kGold : color::kGoldDim, 0, 0, Pixel());
  }
  return done;
}

// --- small pieces -------------------------------------------------------------------------------------------------------

float SignalWidth(float height) { return std::round(height * 0.24f) * 4 + std::round(height * 0.13f) * 3; }

void Signal(ImDrawList* list, const ImVec2& pos, float height, int quality) {
  const float bar = std::round(height * 0.24f), gap = std::round(height * 0.13f);
  const ImU32 on = quality >= 4 ? color::kGood : quality == 3 ? IM_COL32(204, 220, 92, 255)
                   : quality == 2 ? color::kWarn : color::kBad;
  for (int i = 0; i < 4; ++i) {
    const float h = std::round(height * (0.34f + 0.66f * float(i + 1) / 4.0f)), x = pos.x + float(i) * (bar + gap);
    list->AddRectFilled(ImVec2(x, pos.y + height - h), ImVec2(x + bar, pos.y + height),
                        i < quality ? on : IM_COL32(120, 100, 88, 90));
  }
}

float TagWidth(float height, std::string_view text) {
  return std::round(TextWidth(Face::kCondensed, height * 0.72f, text) + height * 0.7f);
}

float Tag(ImDrawList* list, const ImVec2& pos, float height, std::string_view text, ImU32 color, bool filled) {
  const float size = height * 0.72f, w = TagWidth(height, text);
  const ImVec2 end(pos.x + w, pos.y + height);
  list->AddRectFilled(pos, end, Fade(color, filled ? 0.92f : 0.14f));
  list->AddRect(pos, end, Fade(color, 0.7f), 0, 0, Pixel());
  Text(list, Face::kCondensed, size, ImVec2(pos.x + height * 0.35f, pos.y + (height - size * 1.2f) * 0.5f),
       filled ? IM_COL32(20, 8, 6, 255) : color, text);
  return w;
}

bool PadInUse() {
  // the last of the two that did something, once a frame
  static int frame = -1;
  if (frame != ImGui::GetFrameCount()) {
    frame = ImGui::GetFrameCount();
    for (int key = ImGuiKey_GamepadStart; key <= ImGuiKey_GamepadRStickDown; ++key) {
      if (ImGui::IsKeyPressed(ImGuiKey(key), false)) g_pad_in_use = !overlay_input::FromKeys();  // (a key is a key: issue #22)
    }
    const ImGuiIO& io = ImGui::GetIO();
    if (io.MouseDelta.x * io.MouseDelta.x + io.MouseDelta.y * io.MouseDelta.y > 9.0f || ImGui::IsMouseClicked(0) ||
        io.MouseWheel != 0) {
      g_pad_in_use = false;
    }
    for (int key = ImGuiKey_Tab; key < ImGuiKey_GamepadStart; ++key) {
      if (ImGui::IsKeyPressed(ImGuiKey(key), false)) g_pad_in_use = false;
    }
  }
  return g_pad_in_use;
}

float KeyCap(ImDrawList* list, const ImVec2& pos, float height, const char* key, float alpha) {
  const float size = height * 0.58f, text = TextWidth(Face::kStrong, size, key), w = std::round(std::max(height, text + height * 0.55f));
  if (!list) return w;
  const ImVec2 a(pos.x, pos.y + height * 0.06f), b(pos.x + w, pos.y + height * 0.94f);
  Down(list, a, b, Fade(IM_COL32(74, 62, 54, 255), alpha), Fade(IM_COL32(38, 30, 26, 255), alpha));
  list->AddRect(a, b, Fade(IM_COL32(176, 146, 104, 230), alpha), 0, 0, Pixel());
  Text(list, Face::kStrong, size, ImVec2(pos.x + (w - text) * 0.5f, pos.y + (height - size * 1.2f) * 0.5f), Fade(color::kText, alpha), key);
  return w;
}

float PadButton(ImDrawList* list, const ImVec2& pos, float height, Art pad, float alpha) {
  const Sprite button = Get(pad, height);
  if (!button) return 0.0f;
  const float w = std::round(height * button.size.x / button.size.y);
  if (list) list->AddImage(button.texture, pos, ImVec2(pos.x + w, pos.y + height), ImVec2(0, 0), ImVec2(1, 1), Fade(IM_COL32_WHITE, alpha));
  return w;
}

float Prompt(ImDrawList* list, const ImVec2& pos, float height, std::initializer_list<Art> pads, const char* key,
             const char* label, float alpha) {
  float x = pos.x;
  if (PadInUse() && pads.size() && Get(*pads.begin(), height)) {
    for (const Art pad : pads) {
      if (x > pos.x) x += std::round(height * 0.08f);
      x += PadButton(list, ImVec2(x, pos.y), height, pad, alpha);
    }
  } else if (key && *key) {
    x += KeyCap(list, pos, height, key, alpha);
  } else {
    return 0;
  }
  const float cap = std::round(height * 0.42f);
  x += std::round(height * 0.30f);
  x += list ? Words(list, ImVec2(x, std::round(pos.y + (height - cap) * 0.5f)), label, cap, alpha < 1.0f ? Fade(kInkPrompt, alpha) : kInkPrompt)
            : WordsWidth(label, cap, kInkPrompt);
  return x - pos.x;
}

void Working(ImDrawList* list, const ImVec2& center, float size) {
  const float turn = float(ImGui::GetTime()) * 3.2f;
  const ImVec2 whole(size, size);
  if (!DrawTurned(list, Art::kRing, center, whole, 0)) {
    const float r = size * 0.42f;
    list->PathArcTo(center, r, turn, turn + 4.2f, 24);
    list->PathStroke(color::kGold, 0, std::max(2.0f, size * 0.08f));
    return;
  }
  DrawTurned(list, Art::kMedal, center, ImVec2(size * 0.74f, size * 0.74f), 0);
  DrawTurned(list, Art::kComet, center, whole, turn);
}

void Progress(ImDrawList* list, const ImVec2& a, const ImVec2& b, float done) {
  const float h = b.y - a.y, lean = h * 0.7f, t = Pixel();
  const auto bar = [&](float x0, float x1, ImU32 top, ImU32 bottom) {
    if (x1 - x0 < lean) return;
    const ImVec2 points[] = {ImVec2(x0, a.y), ImVec2(x1, a.y), ImVec2(x1 - lean, b.y), ImVec2(x0, b.y)};
    const int from = list->VtxBuffer.Size;
    list->AddConvexPolyFilled(points, 4, IM_COL32_WHITE);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(list, from, list->VtxBuffer.Size, ImVec2(0, a.y), ImVec2(0, b.y), top, bottom);
  };
  bar(a.x, b.x, IM_COL32(26, 14, 11, 255), IM_COL32(48, 24, 18, 255));
  const float end = a.x + lean + (b.x - a.x - lean) * std::clamp(done, 0.0f, 1.0f);
  bar(a.x, end, IM_COL32(255, 186, 84, 255), IM_COL32(204, 70, 20, 255));
  const ImVec2 edge[] = {ImVec2(a.x, a.y), ImVec2(b.x, a.y), ImVec2(b.x - lean, b.y), ImVec2(a.x, b.y)};
  list->AddPolyline(edge, 4, IM_COL32(168, 122, 62, 220), ImDrawFlags_Closed, t);
}

// --- windows --------------------------------------------------------------------------------------------------------------

void Backdrop(ImDrawList* list, const ImVec2& size, bool blood) {
  list->AddRectFilled(ImVec2(0, 0), size, IM_COL32(6, 3, 3, 198));
  // (the game's own menu is at the left: under this one's it would read through it)
  const ImU32 dark = IM_COL32(5, 2, 2, 250), none = IM_COL32(5, 2, 2, 0);
  list->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(size.x * 0.26f, size.y), dark, dark, dark, dark);
  list->AddRectFilledMultiColor(ImVec2(size.x * 0.26f, 0), ImVec2(size.x * 0.70f, size.y), dark, none, none, dark);
  list->AddRectFilledMultiColor(ImVec2(size.x * 0.26f, 0), ImVec2(size.x, size.y * 0.24f), dark, dark, none, none);
  Draw(list, Art::kGlow, ImVec2(-size.x * 0.25f, size.y * 0.30f), ImVec2(size.x * 0.95f, size.y * 1.75f), IM_COL32(255, 255, 255, 64));
  if (!blood) return;
  const float splash = U(430.0f);
  Draw(list, Art::kBlood, ImVec2(-splash * 0.30f, -splash * 0.36f), ImVec2(splash * 0.70f, splash * 0.64f), IM_COL32(255, 255, 255, 120));
}

namespace {
void FadeTree(ImGuiWindow* window, float alpha) {
  for (ImDrawVert& v : window->DrawList->VtxBuffer) v.col = Fade(v.col, alpha);
  for (ImGuiWindow* child : window->DC.ChildWindows) FadeTree(child, alpha);
}
}  // namespace

void FadeWindow(float alpha) {
  if (alpha < 1.0f) FadeTree(ImGui::GetCurrentWindow(), alpha);
}

bool BeginBox(const char* id, const ImVec2& size, bool focus, ImVec2* a, ImVec2* b) {
  const ImGuiIO& io = ImGui::GetIO();
  const ImVec2 box(std::min(size.x, io.DisplaySize.x - U(24.0f)), std::min(size.y, io.DisplaySize.y - U(16.0f)));
  *a = ImVec2(std::round((io.DisplaySize.x - box.x) * 0.5f), std::round((io.DisplaySize.y - box.y) * 0.44f));
  *b = ImVec2(a->x + box.x, a->y + box.y);
  ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
  ImGui::SetNextWindowSize(io.DisplaySize, ImGuiCond_Always);
  if (focus) ImGui::SetNextWindowFocus();
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  const bool shown = ImGui::Begin(id, nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                                   ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar(2);
  if (!shown) return false;
  ImDrawList* list = ImGui::GetWindowDrawList();
  list->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(4, 2, 2, 150));
  // (a light behind it: the red glow's own picture ends in a black square)
  const float out = box.x * 0.5f;
  Draw(list, Art::kLight, ImVec2(a->x - out, a->y - box.y * 0.8f), ImVec2(b->x + out, b->y + box.y * 0.8f), IM_COL32(255, 84, 24, 90));
  OrnateFrame(list, *a, *b);
  return true;
}

namespace {
// What was drawn by hand last leaves the cursor where no item is: ImGui wants one before a window ends.
void Settle() {
  ImGui::SetCursorScreenPos(ImGui::GetWindowPos());
  ImGui::Dummy(ImVec2(1, 1));
}
}  // namespace

void EndBox() {
  Settle();
  ImGui::End();
}

bool NarrowScreen(const ImVec2& size) { return size.x < U(1120.0f) || size.y < U(600.0f); }

void ScreenEdges([[maybe_unused]] const ImVec2& size, [[maybe_unused]] float* left, [[maybe_unused]] float* right) {
#if defined(__ANDROID__)
  for (const platform::ScreenRect& r : platform::Cutouts()) {
    if (float(r.right) < size.x * 0.25f) *left = std::max(*left, float(r.right) + U(4.0f));
    else if (float(r.left) > size.x * 0.75f) *right = std::max(*right, size.x - float(r.left) + U(4.0f));
  }
#endif
}

void CardPlace(const ImVec2& size, ImVec2* a, ImVec2* b) {
  const float side = std::round(std::clamp(size.x * 0.032f, U(26.0f), U(64.0f)));
  const float span = std::min(size.x - side * 2.0f, U(1720.0f)), right = std::round((size.x + span) * 0.5f);
  const bool tall = size.y >= U(880.0f);
  const float nav = std::round(std::clamp(span * 0.19f, U(232.0f), U(326.0f)));  // (the menu's pages, at the left)
  const float width = std::round(std::min(U(tall ? 452.0f : 372.0f), (span - nav - U(36.0f)) * 0.46f));
  const float height = std::round(U(tall ? 128.0f : 98.0f));
  const float top = std::round(U(tall ? 176.0f : 134.0f)) - height - std::round(U(tall ? 22.0f : 16.0f));
  *a = ImVec2(right - width, top);
  *b = ImVec2(right, top + height);
}

namespace {
// The notices' column this frame, and the last frame one was in it.
int g_notice_frame = -1, g_notice_up = -10;
float g_notice_y = 0.0f;
ImVec2 g_notice_a, g_notice_b;
float g_notice_alpha = 1.0f;

float NoticeOuter() {
  const ImVec2 size = ImGui::GetIO().DisplaySize;
  if (touch::Visible()) return std::min(U(420.0f), size.x * 0.42f);  // clear of the game's list at the left
  ImVec2 a, b;
  CardPlace(size, &a, &b);
  return std::max(b.x - a.x, std::min(U(420.0f), size.x * 0.5f));
}
}  // namespace

float NoticePadding() { return std::round(U(18.0f)); }
float NoticeWidth() { return NoticeOuter() - NoticePadding() * 2.0f; }
float NoticeTitle() { return std::round(U(36.0f)); }

void NoticesFrom(float y) {
  g_notice_frame = ImGui::GetFrameCount();
  g_notice_y = y;
}

bool NoticeUp() { return ImGui::GetFrameCount() - g_notice_up <= 1; }

bool BeginNotice(const char* id, const char* title, const char* note, float height, float alpha) {
  if (alpha <= 0.0f) return false;
  const ImVec2 size = ImGui::GetIO().DisplaySize;
  const bool touch = touch::Visible();
  ImVec2 card_a, card_b;
  CardPlace(size, &card_a, &card_b);
  if (g_notice_frame != ImGui::GetFrameCount()) NoticesFrom(touch ? std::round(U(8.0f)) : card_a.y);
  const float width = NoticeOuter(), pad = NoticePadding(), whole = std::round(height + NoticeTitle() + pad * 1.7f);
  // (a phone: at the card's place, clear of the pause button)
  const float right = touch ? std::min(InFrame(1, 0).x - U(8.0f), size.x - size.y * 0.13f) : card_b.x;
  g_notice_a = ImVec2(std::round(right - width), std::round(g_notice_y));
  g_notice_b = ImVec2(g_notice_a.x + width, g_notice_a.y + whole);
  g_notice_y = g_notice_b.y + std::round(U(12.0f));
  g_notice_up = ImGui::GetFrameCount();
  g_notice_alpha = alpha;
  ImGui::SetNextWindowPos(g_notice_a, ImGuiCond_Always);
  ImGui::SetNextWindowSize(ImVec2(width, whole), ImGuiCond_Always);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad * 0.7f));
  const bool shown = ImGui::Begin(id, nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                                   ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollWithMouse |
                                                   ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
  ImGui::PopStyleVar(2);
  if (!shown) {
    ImGui::End();
    return false;
  }
  ImDrawList* list = ImGui::GetWindowDrawList();
  list->PushClipRectFullScreen();
  Panel(list, g_notice_a, g_notice_b);
  list->PopClipRect();
  const float cap = std::round(U(18.0f)), y = g_notice_a.y + pad * 0.85f;
  const float used = Words(list, ImVec2(g_notice_a.x + pad, y), Upper(title), cap, kInkHeading);
  if (note && *note) {
    const float small = U(14.5f), room = width - pad * 2.0f - used - U(12.0f), wide = std::min(room, TextWidth(Face::kRegular, small, note));
    Text(list, Face::kRegular, small, ImVec2(g_notice_b.x - pad - wide, y + cap - small * 0.94f), color::kMuted, note, room);
  }
  ImGui::SetCursorScreenPos(ImVec2(g_notice_a.x + pad, g_notice_a.y + pad * 0.7f + NoticeTitle()));
  return true;
}

void EndNotice() {
  Settle();
  FadeWindow(g_notice_alpha);
  ImGui::End();
}

// --- over a fight -------------------------------------------------------------------------------------------------------

ImVec2 InFrame(float u, float v) {
  const ImVec2 size = ImGui::GetIO().DisplaySize;
  float x = 0, y = 0;
  if (!renut::gpu::overlay::FramePointToOutput(u, v, &x, &y)) return ImVec2(u * size.x, v * size.y);
  // a 16:10 window shows the frame without its two edges (backend/present.cpp FitFrame): what hangs from one of them
  // keeps its distance to the window's
  const auto keep = [](float at, float share, float whole) {
    return share <= 0.1f ? std::max(at, share * whole) : share >= 0.9f ? std::min(at, share * whole) : at;
  };
  return ImVec2(keep(x, u, size.x), keep(y, v, size.y));
}

namespace {
constexpr ImU32 kShade = IM_COL32(6, 3, 3, 178);
}

void Strip(ImDrawList* list, const ImVec2& a, const ImVec2& b, float alpha) {
  const float fade = std::min((b.x - a.x) * 0.30f, U(70.0f));
  const ImU32 dark = Fade(kShade, alpha), none = Fade(dark, 0);
  Across(list, a, ImVec2(a.x + fade, b.y), none, dark);
  list->AddRectFilled(ImVec2(a.x + fade, a.y), ImVec2(b.x - fade, b.y), dark);
  Across(list, ImVec2(b.x - fade, a.y), b, dark, none);
}

void Shade(ImDrawList* list, const ImVec2& a, const ImVec2& b, bool from_left, float whole, float alpha) {
  const ImU32 dark = Fade(kShade, alpha), none = Fade(dark, 0);
  whole = std::clamp(whole, 0.0f, b.x - a.x);
  if (from_left) {
    list->AddRectFilled(a, ImVec2(a.x + whole, b.y), dark);
    Across(list, ImVec2(a.x + whole, a.y), b, dark, none);
  } else {
    Across(list, a, ImVec2(b.x - whole, b.y), none, dark);
    list->AddRectFilled(ImVec2(b.x - whole, a.y), b, dark);
  }
}

Bit TextBit(std::string_view text, ImU32 color, float size, float height, Face face) {
  return {TextWidth(face, size, text), [=, line = std::string(text)](ImDrawList* list, float x, float y) {
            Text(list, face, size, ImVec2(x, y + (height - size * 1.24f) * 0.5f), color, line, 0, true);
          }};
}

Bit WordsBit(std::string_view text, const Ink& ink, float cap, float height) {
  return {WordsWidth(text, cap, ink), [=, line = std::string(text)](ImDrawList* list, float x, float y) {
            Words(list, ImVec2(x, y + std::round((height - cap) * 0.5f)), line, cap, ink);
          }};
}

Bit PromptBit(std::initializer_list<Art> pads, const char* key, const char* label, float size, float height, float alpha) {
  const float width = Prompt(nullptr, ImVec2(), size, pads, key, label);
  const std::vector<Art> held(pads);
  return {width, [=, key = std::string(key), label = std::string(label)](ImDrawList* list, float x, float y) {
            const ImVec2 at(x, y + std::round((height - size) * 0.5f));
            if (held.size() >= 2) Prompt(list, at, size, {held[0], held[1]}, key.c_str(), label.c_str(), alpha);
            else if (held.size() == 1) Prompt(list, at, size, {held[0]}, key.c_str(), label.c_str(), alpha);
            else Prompt(list, at, size, {}, key.c_str(), label.c_str(), alpha);
          }};
}

void DrawLine(ImDrawList* list, float x, float y, float height, const std::vector<Bit>& bits, bool right, float alpha,
              float gap) {
  if (bits.empty()) return;
  if (gap <= 0.0f) gap = U(11.0f);
  const float pad = U(26.0f);
  float width = gap * float(bits.size() - 1);
  for (const Bit& b : bits) width += b.width;
  float at = std::round(right ? x - width - pad * 0.4f : x - width * 0.5f);
  Strip(list, ImVec2(at - pad, y), ImVec2(at + width + pad, y + height), alpha);
  for (const Bit& b : bits) {
    b.draw(list, at, y);
    at += b.width + gap;
  }
}

}  // namespace mk9::ui
