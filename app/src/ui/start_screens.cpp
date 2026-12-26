// mk9-lauta (2026-12-23): a phone's screens before the game (start_screens.h).

#include "ui/start_screens.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include <fmt/format.h>

#include "mk9_brand.h"
#include "online/i18n.h"
#include "ui/mk_style.h"

namespace mk9::ui {
namespace {

using i18n::T;

template <typename... Args>
std::string Tf(const char* es, Args&&... args) {
  return fmt::format(fmt::runtime(T(es)), std::forward<Args>(args)...);
}

// A unit as the menus have it on a phone (options_ui::UiScale), smaller where the page would not fit.
float UnitOn(const ImVec2& size, float density) {
  const float menus = std::clamp(std::max(size.y / 1080.0f, density), 1.0f, std::max(2.5f, size.y / 432.0f));
  return std::min({menus, size.y / 350.0f, size.x / 700.0f});
}

// A round light that dies away to its edge (the menus' glow is a picture of the game's).
void Light(ImDrawList* list, const ImVec2& center, const ImVec2& radius, ImU32 color) {
  constexpr int kEdge = 48;
  const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
  list->PrimReserve(kEdge * 3, kEdge + 1);
  const unsigned int first = list->_VtxCurrentIdx;
  list->PrimWriteVtx(center, uv, color);
  for (int i = 0; i < kEdge; ++i) {
    const float a = float(i) * 6.2831853f / float(kEdge);
    list->PrimWriteVtx(ImVec2(center.x + std::cos(a) * radius.x, center.y + std::sin(a) * radius.y), uv, color & ~IM_COL32_A_MASK);
  }
  for (int i = 0; i < kEdge; ++i) {
    list->PrimWriteIdx(ImDrawIdx(first));
    list->PrimWriteIdx(ImDrawIdx(first + 1 + unsigned(i)));
    list->PrimWriteIdx(ImDrawIdx(first + 1 + unsigned((i + 1) % kEdge)));
  }
}

struct Page {
  ImDrawList* list;
  ImVec2 left;          // under the logo
  float left_width;
  ImVec2 a, b;          // inside the panel, under its title
};

// The logo at the left, the panel with its title at the right; in the middle of a larger screen.
Page Begin(const std::string& title, const StartScreen& screen, bool logo_alone) {
  const ImVec2 size = ImGui::GetIO().DisplaySize;
  ImDrawList* list = ImGui::GetWindowDrawList();
  list->AddRectFilledMultiColor(ImVec2(0, 0), size, IM_COL32(8, 4, 4, 255), IM_COL32(8, 4, 4, 255), IM_COL32(34, 8, 5, 255), IM_COL32(20, 5, 4, 255));
  Light(list, ImVec2(size.x * 0.20f, size.y * 1.02f), ImVec2(size.x * 0.55f, size.y * 0.85f), IM_COL32(150, 30, 10, 105));

  const float pad = std::round(U(20.0f)), clear = U(6.0f);
  ImVec2 a(std::max(pad, screen.cut.x + clear), std::max(pad, screen.cut.y + clear));
  ImVec2 b(size.x - std::max(pad, screen.cut.z + clear), size.y - std::max(pad, screen.cut.w + clear));
  if (const float spare = b.x - a.x - U(980.0f); spare > 0) {
    a.x += std::round(spare * 0.5f);
    b.x -= std::round(spare * 0.5f);
  }
  if (const float spare = b.y - a.y - U(430.0f); spare > 0) {
    a.y += std::round(spare * 0.5f);
    b.y -= std::round(spare * 0.5f);
  }
  Page page;
  page.list = list;
  page.left_width = std::round(std::min((b.x - a.x) * 0.33f, U(300.0f)));
  const float logo = page.left_width, tall = brand::LogoHeight(logo);
  const float logo_y = logo_alone ? std::round((a.y + b.y - tall) * 0.5f) : a.y;
  brand::LogoAt(list, ImVec2(a.x, logo_y), logo);
  page.left = ImVec2(a.x, logo_y + tall);

  const ImVec2 panel(a.x + page.left_width + std::round(U(26.0f)), a.y), in(std::round(U(22.0f)), std::round(U(18.0f)));
  Panel(list, panel, b, false);
  page.a = ImVec2(panel.x + in.x, panel.y + in.y);
  page.b = ImVec2(b.x - in.x, b.y - in.y);
  const std::string words = Upper(title);
  float cap = std::round(U(22.0f));
  if (const float width = WordsWidth(words, cap, kInkTitle), most = page.b.x - page.a.x; width > most) cap = std::floor(cap * most / width);
  Words(list, page.a, words, cap, kInkTitle);
  page.a.y += cap + std::round(U(13.0f));
  GoldRule(list, page.a, page.b.x - page.a.x, 0.7f);
  page.a.y += std::round(U(14.0f));
  return page;
}

// Lines of text at the page's top; what follows goes under them.
void Say(Page& page, std::string_view text, float size, ImU32 color, float gap, Face face = Face::kRegular) {
  page.a.y += Paragraph(page.list, face, U(size), page.a, page.b.x - page.a.x, color, text) + U(gap);
}

enum class Mark { kGood, kWarn, kBad };

// A line of what the phone has: its mark, what it is, how much.
void Has(Page& page, Mark mark, const char* what, const std::string& value) {
  ImDrawList* list = page.list;
  const float size = std::round(U(15.0f)), m = std::round(U(14.0f)), t = std::max(1.5f, U(2.2f));
  const ImVec2 at = page.left;
  const ImU32 color = mark == Mark::kGood ? color::kGood : mark == Mark::kWarn ? color::kWarn : color::kBad;
  const ImVec2 c(at.x, at.y + std::round((size * 1.2f - m) * 0.5f));
  if (mark == Mark::kGood) {
    const ImVec2 tick[] = {ImVec2(c.x + m * 0.06f, c.y + m * 0.54f), ImVec2(c.x + m * 0.38f, c.y + m * 0.86f), ImVec2(c.x + m * 0.96f, c.y + m * 0.16f)};
    list->AddPolyline(tick, 3, color, 0, t);
  } else if (mark == Mark::kWarn) {
    list->AddLine(ImVec2(c.x + m * 0.5f, c.y), ImVec2(c.x + m * 0.5f, c.y + m * 0.62f), color, t * 1.2f);
    list->AddCircleFilled(ImVec2(c.x + m * 0.5f, c.y + m * 0.90f), t * 0.75f, color);
  } else {
    list->AddLine(ImVec2(c.x + m * 0.12f, c.y + m * 0.12f), ImVec2(c.x + m * 0.88f, c.y + m * 0.88f), color, t);
    list->AddLine(ImVec2(c.x + m * 0.88f, c.y + m * 0.12f), ImVec2(c.x + m * 0.12f, c.y + m * 0.88f), color, t);
  }
  const float x = at.x + std::round(U(24.0f));
  const float label = Text(list, Face::kRegular, size, ImVec2(x, at.y), color::kMuted, what) + U(9.0f);
  Text(list, Face::kStrong, size, ImVec2(x + label, at.y), mark == Mark::kGood ? color::kText : color, value, at.x + page.left_width - x - label);
  page.left.y += std::round(U(25.0f));
}

// The phone, under the logo: what a tester's screenshot of this page tells.
void Phone(Page& page, const Installing& s) {
  page.left.y += std::round(U(18.0f));
  const float cap = std::round(U(12.0f));
  const float words = Words(page.list, page.left, Upper(T("Este celular")), cap, kInkHeading) + U(10.0f);
  GoldRule(page.list, ImVec2(page.left.x + words, page.left.y + cap * 0.5f), page.left_width - words, 0.45f);
  page.left.y += cap + std::round(U(13.0f));
  if (s.gpu_cannot || !s.gpu.empty()) Has(page, s.gpu_cannot ? Mark::kBad : Mark::kGood, "GPU", s.gpu.empty() ? T("sin Vulkan") : s.gpu);
  if (s.memory) {
    // as phones are sold: what the system keeps for itself counted in
    const int gigabytes = int((s.memory + (1ull << 30) - 1) >> 30);
    Has(page, gigabytes < 4 ? Mark::kWarn : Mark::kGood, T("Memoria"), gigabytes < 4 ? Tf("{} GB: es poca", gigabytes) : Tf("{} GB", gigabytes));
  }
  if (s.free_known && !s.finished) {
    const uint64_t gigabytes = s.free / 1000000000ull;
    const bool enough = s.running || s.free >= s.needed;
    Has(page, enough ? Mark::kGood : Mark::kBad, T("Espacio libre"),
        enough ? Tf("{} GB", gigabytes) : Tf("{} GB, faltan {}", gigabytes, (s.needed - s.free + 999999999ull) / 1000000000ull));
  }
}

// A step: its number and what it says.
void Step(Page& page, const char* number, const char* text) {
  const float size = 16.5f, side = std::round(U(26.0f)), cap = std::round(U(15.0f));
  const float width = page.b.x - page.a.x - side;
  Words(page.list, ImVec2(page.a.x, page.a.y + U(2.0f)), number, cap, kInkHeading);
  page.a.y += Paragraph(page.list, Face::kRegular, U(size), ImVec2(page.a.x + side, page.a.y), width, color::kText, text) + U(9.0f);
}

// The button at the page's foot, at its left or its right. Where the row begins, and its height.
bool Foot(const Page& page, const char* id, const char* label, ButtonKind kind, bool right) {
  const float h = std::round(U(46.0f));
  const float width = std::round(std::max(ButtonWidth(label, h, kind), U(kind == ButtonKind::kPrimary ? 210.0f : 120.0f)));
  ImGui::SetCursorScreenPos(ImVec2(right ? page.b.x - width : page.a.x, page.b.y - h));
  return Button(id, label, ImVec2(width, h), kind);
}
float FootTop(const Page& page) { return page.b.y - std::round(U(46.0f)); }

// How far it went: the number, the bar, how much of how much.
void Far(Page& page, float progress, bool known, const std::string& amount, const std::string& what) {
  const float cap = std::round(U(38.0f)), width = page.b.x - page.a.x, size = U(14.5f);
  if (known) Words(page.list, page.a, fmt::format("{} %", int(progress * 100.0f)), cap, kInkTitle);
  page.a.y += cap + std::round(U(14.0f));
  Progress(page.list, page.a, ImVec2(page.b.x, page.a.y + std::round(U(18.0f))), progress);
  page.a.y += std::round(U(26.0f));
  const float left = Text(page.list, Face::kStrong, size, page.a, color::kText, amount);
  if (!what.empty()) {
    const float room = width - left - U(18.0f), w = std::min(TextWidth(Face::kRegular, size, what), room);
    Text(page.list, Face::kRegular, size, ImVec2(page.b.x - w, page.a.y), color::kFaint, what, room);
  }
  page.a.y += std::round(U(34.0f));
}

}  // namespace

InstallPress DrawInstalling(const Installing& s, bool ask_first, const StartScreen& screen) {
  const UnitScope units(UnitOn(ImGui::GetIO().DisplaySize, screen.density));
  // Android's back leaves the page; a copy is only stopped by its button (the gesture is easy to make by mistake)
  const bool back = ImGui::IsKeyPressed(ImGuiKey_AppBack, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
  InstallPress press = InstallPress::kNone;
  using Repair = Installing::Repair;
  if (s.running || s.finished) {
    Page page = Begin(s.finished                      ? T("¡Listo!")
                      : s.repair == Repair::kLooks  ? T("Revisando el juego")
                      : s.repair == Repair::kCopies ? T("Reparando el juego")
                                                    : T("Copiando el juego"),
                      screen, false);
    Phone(page, s);
    page.a.y += U(6.0f);
    const float progress = s.finished ? 1.0f : s.total ? float(double(s.done) / double(s.total)) : 0.0f;
    const uint64_t total = (s.total + 500000) / 1000000, done = s.finished ? total : s.done / 1000000;
    Far(page, progress, s.finished || s.total, s.total ? Tf("{} de {} MB", done, total) : s.status, s.finished || !s.total ? "" : s.status);
    if (s.finished) {
      if (s.repair == Repair::kLooks) Say(page, T("Todos los archivos del juego están bien."), 16.0f, color::kText, 6.0f);
      Say(page, T("Arrancando el juego..."), 16.0f, color::kText, 0);
    } else {
      Say(page,
          s.repair == Repair::kLooks    ? T("Se mira cada archivo del juego por dentro, uno por uno. Tarda un minuto o dos.")
          : s.repair == Repair::kCopies ? T("Se copian sólo los archivos que hacían falta. Tus partidas y tus opciones quedan como están.")
                                        : T("Tarda unos minutos y se hace una sola vez. Mientras tanto podés usar otra app."),
          15.5f, color::kMuted, 0);
      if (Foot(page, "##cancel", T("Cancelar"), ButtonKind::kNormal, false)) press = InstallPress::kCancel;
    }
    return press;
  }
  if (ask_first) {
    Page page = Begin(T("Este celular no puede con el juego"), screen, false);
    Phone(page, s);
    Say(page, s.gpu.empty() ? std::string(T("Android no le da Vulkan al juego en este celular, y sin eso no puede dibujar nada."))
                            : Tf("A su GPU ({}) le falta algo que el juego usa para dibujar todo, y sin eso no arranca.", s.gpu),
        16.0f, color::kText, 10.0f);
    Say(page, T("Te lo decimos antes de copiar los 7 GB: así no gastás tiempo ni espacio. En un celular más nuevo, anda."), 16.0f, color::kText, 0);
    if (Foot(page, "##leave", T("Salir"), ButtonKind::kPrimary, true) || back) press = InstallPress::kLeave;
    if (Foot(page, "##anyway", T("Instalarlo igual"), ButtonKind::kQuiet, false)) press = InstallPress::kAnyway;
    return press;
  }
  const bool repair = s.repair != Repair::kNo;
  Page page = Begin(repair ? T("Reparar el juego") : T("Instalar el juego"), screen, false);
  Phone(page, s);
  const bool stopped = !s.status.empty(), little_memory = !repair && s.memory && s.memory <= (3ull << 30);
  if (repair) {
    Say(page, s.wrong, 16.0f, color::kText, 12.0f);
    Step(page, "1", T("Elegí la misma imagen .iso con la que lo instalaste."));
    Step(page, "2", T("Se copian sólo los archivos que hacen falta. Tus partidas y tus opciones quedan como están."));
  } else {
    Step(page, "1", T("Hace falta tu copia de Mortal Kombat Komplete Edition de Xbox 360: la imagen .iso del disco, guardada en el celular."));
    Step(page, "2", T("Se revisa que sea la versión europea y se copian unos 7 GB, una sola vez."));
    Step(page, "3", T("Cuando termina, el juego arranca solo y podés borrar la ISO."));
  }
  if (stopped) {
    // why the last try stopped, over the buttons
    const float size = U(14.5f), width = page.b.x - page.a.x;
    const float height = Paragraph(nullptr, Face::kStrong, size, ImVec2(0, 0), width, 0, s.status);
    const float y = std::max(page.a.y, FootTop(page) - height - U(12.0f));
    Paragraph(page.list, Face::kStrong, size, ImVec2(page.a.x, y), width, color::kWarn, s.status);
  } else if (little_memory) {
    Say(page, T("Con menos de 4 GB de memoria, Android puede cerrar el juego en medio de una pelea."), 14.5f, color::kWarn, 0);
  }
  if (Foot(page, "##choose", T("Elegir la ISO..."), ButtonKind::kPrimary, true)) press = InstallPress::kChoose;
  if (repair) {
    if (Foot(page, "##anyway", T("Jugar igual"), ButtonKind::kQuiet, false)) press = InstallPress::kAnyway;
    if (back) press = InstallPress::kLeave;
  } else if (Foot(page, "##leave", T("Salir"), ButtonKind::kNormal, false) || back) {
    press = InstallPress::kLeave;
  }
  return press;
}

void DrawDownloading(const Downloading& s, const StartScreen& screen) {
  const UnitScope units(UnitOn(ImGui::GetIO().DisplaySize, screen.density));
  Page page = Begin(s.heading, screen, true);
  Say(page, s.text, 16.0f, color::kText, 16.0f);
  Far(page, s.progress, true, s.amount, "");
  Say(page, s.closing, 14.5f, color::kFaint, 0);
}

}  // namespace mk9::ui
