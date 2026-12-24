// mk9-lauta (2026-12-22): the overlay's screens (F1, F2, the notices, Practice's panels) drawn to a PNG without the
// game, to look at them while they are designed: the game's own UI code (app/src/ui, online, options) built with its
// Dear ImGui, over a picture of the game, with a software rasterizer and mocks of what the screens ask for (mocks.cpp).
//
//   powershell -File tools\ui_preview\build.ps1
//   out\ui_preview\ui_preview.exe <scene> <out.png> [--size 1920x1080] [--scale 1] [--back picture.png] [--frames 24]
//                                 [--pace 16] [--game assets\game_root] [--lang 5|1|9] [--list]
//                                 [--press DOWN,RIGHT,A] [--walk 600] [--set option=value]
// --pace: milliseconds a frame, for what is timed by the clock (a message coming in, a button held).
// --press: a controller's buttons pressed one after the other once the scene settled, and where the focus went.
// --walk: that many random presses of its d-pad; the picture outlines every control the focus reached.
// --set: one of the game's options, before the scene (--set mk9_options_tab=Interfaz).
//
// The art is read from the player's game files, as in the game: nothing of it is in the repository.

#include "mocks.h"
#include "renut_engine/gpu/overlay/overlay_ui.h"
#include "preview.h"

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <thread>
#include <unordered_map>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"

#include "ui/mk_art.h"
#include "ui/mk_style.h"

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#include "../../sdk/thirdparty/stb/stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../../app/thirdparty/stb/stb_image_write.h"

namespace preview {
Options g_options;
ImFont* g_title_font = nullptr;
ImFont* g_strong_font = nullptr;
std::map<std::string, Scene>& Scenes() {
  static std::map<std::string, Scene> scenes;
  return scenes;
}
std::vector<renut::gpu::overlay::Dialog*>& Dialogs() {
  static std::vector<renut::gpu::overlay::Dialog*> dialogs;
  return dialogs;
}
}  // namespace preview

namespace {

struct Texture {
  int w = 0, h = 0;
  std::vector<uint8_t> rgba;
};
std::unordered_map<ImTextureID, Texture> g_textures;
ImTextureID g_next_texture = 1;

void TakeTextures() {
  for (ImTextureData* t : ImGui::GetPlatformIO().Textures) {
    if (t->Status == ImTextureStatus_WantCreate || t->Status == ImTextureStatus_WantUpdates) {
      if (t->Status == ImTextureStatus_WantCreate) t->SetTexID(g_next_texture++);
      Texture& out = g_textures[t->GetTexID()];
      out.w = t->Width;
      out.h = t->Height;
      out.rgba.resize(size_t(t->Width) * size_t(t->Height) * 4);
      const auto* px = static_cast<const uint8_t*>(t->GetPixels());
      for (size_t i = 0; i < size_t(t->Width) * size_t(t->Height); ++i) {
        if (t->Format == ImTextureFormat_RGBA32) {
          std::memcpy(&out.rgba[i * 4], &px[i * 4], 4);
        } else {
          out.rgba[i * 4] = out.rgba[i * 4 + 1] = out.rgba[i * 4 + 2] = 255;
          out.rgba[i * 4 + 3] = px[i];
        }
      }
      t->SetStatus(ImTextureStatus_OK);
    } else if (t->Status == ImTextureStatus_WantDestroy) {
      g_textures.erase(t->GetTexID());
      t->SetTexID(ImTextureID_Invalid);
      t->SetStatus(ImTextureStatus_Destroyed);
    }
  }
}

struct Canvas {
  int w, h;
  std::vector<float> rgb;  // linear blending in the display's own values, as the overlay's pipeline does
};

void Triangle(Canvas& c, const ImDrawVert& v0, const ImDrawVert& v1, const ImDrawVert& v2, const Texture* tex,
              const ImVec4& clip) {
  const float area = (v1.pos.x - v0.pos.x) * (v2.pos.y - v0.pos.y) - (v2.pos.x - v0.pos.x) * (v1.pos.y - v0.pos.y);
  if (area == 0) return;
  const int x0 = std::max({0, int(std::floor(std::min({v0.pos.x, v1.pos.x, v2.pos.x}))), int(clip.x)});
  const int y0 = std::max({0, int(std::floor(std::min({v0.pos.y, v1.pos.y, v2.pos.y}))), int(clip.y)});
  const int x1 = std::min({c.w - 1, int(std::ceil(std::max({v0.pos.x, v1.pos.x, v2.pos.x}))), int(clip.z) - 1});
  const int y1 = std::min({c.h - 1, int(std::ceil(std::max({v0.pos.y, v1.pos.y, v2.pos.y}))), int(clip.w) - 1});
  const float inv = 1.0f / area;
  const auto top_left = [](const ImVec2& a, const ImVec2& b) { return (a.y == b.y && b.x < a.x) || b.y > a.y; };
  const bool flip = area < 0;
  const ImDrawVert *a = &v0, *b = flip ? &v2 : &v1, *d = flip ? &v1 : &v2;
  const float ia = flip ? -inv : inv;
  const bool t0 = top_left(b->pos, d->pos), t1 = top_left(d->pos, a->pos), t2 = top_left(a->pos, b->pos);
  for (int y = y0; y <= y1; ++y) {
    for (int x = x0; x <= x1; ++x) {
      const float px = float(x) + 0.5f, py = float(y) + 0.5f;
      const float w0 = ((d->pos.x - b->pos.x) * (py - b->pos.y) - (d->pos.y - b->pos.y) * (px - b->pos.x)) * ia;
      const float w1 = ((a->pos.x - d->pos.x) * (py - d->pos.y) - (a->pos.y - d->pos.y) * (px - d->pos.x)) * ia;
      const float w2 = 1.0f - w0 - w1;
      if (w0 < 0 || w1 < 0 || w2 < 0) continue;
      if ((w0 == 0 && t0) || (w1 == 0 && t1) || (w2 == 0 && t2)) continue;  // an edge two triangles share: once
      float col[4];
      for (int k = 0; k < 4; ++k) {
        const int shift = k * 8;
        col[k] = (float((a->col >> shift) & 255) * w0 + float((b->col >> shift) & 255) * w1 +
                  float((d->col >> shift) & 255) * w2) / 255.0f;
      }
      if (tex && tex->w) {
        const float u = (a->uv.x * w0 + b->uv.x * w1 + d->uv.x * w2) * float(tex->w) - 0.5f;
        const float v = (a->uv.y * w0 + b->uv.y * w1 + d->uv.y * w2) * float(tex->h) - 0.5f;
        const int iu = int(std::floor(u)), iv = int(std::floor(v));
        const float fu = u - float(iu), fv = v - float(iv);
        float s[4] = {};
        for (int k = 0; k < 4; ++k) {
          const int tx = std::clamp(iu + (k & 1), 0, tex->w - 1), ty = std::clamp(iv + (k >> 1), 0, tex->h - 1);
          const float w = ((k & 1) ? fu : 1 - fu) * ((k >> 1) ? fv : 1 - fv);
          const uint8_t* p = &tex->rgba[(size_t(ty) * size_t(tex->w) + size_t(tx)) * 4];
          for (int m = 0; m < 4; ++m) s[m] += float(p[m]) * w / 255.0f;
        }
        for (int k = 0; k < 4; ++k) col[k] *= s[k];
      }
      float* o = &c.rgb[(size_t(y) * size_t(c.w) + size_t(x)) * 3];
      for (int k = 0; k < 3; ++k) o[k] = o[k] * (1 - col[3]) + col[k] * col[3];
    }
  }
}

void Render(Canvas& c, const ImDrawData* data) {
  for (const ImDrawList* list : data->CmdLists) {
    for (const ImDrawCmd& cmd : list->CmdBuffer) {
      if (cmd.UserCallback) continue;
      const auto it = g_textures.find(cmd.GetTexID());
      const Texture* tex = it == g_textures.end() ? nullptr : &it->second;
      for (unsigned i = 0; i + 2 < cmd.ElemCount; i += 3) {
        const auto v = [&](unsigned k) -> const ImDrawVert& {
          return list->VtxBuffer[int(list->IdxBuffer[int(cmd.IdxOffset + i + k)] + cmd.VtxOffset)];
        };
        Triangle(c, v(0), v(1), v(2), tex, cmd.ClipRect);
      }
    }
  }
}

// The controller's focus: the control's place on the screen (empty with none).
ImRect Focus() {
  const ImGuiContext& g = *GImGui;
  if (!g.NavWindow || !g.NavId || !g.NavCursorVisible) return ImRect();
  return ImGui::WindowRectRelToAbs(g.NavWindow, g.NavWindow->NavRectRel[g.NavLayer]);
}

ImGuiKey PadKey(const std::string& name) {
  static const std::unordered_map<std::string, ImGuiKey> keys = {
      {"UP", ImGuiKey_GamepadDpadUp},     {"DOWN", ImGuiKey_GamepadDpadDown}, {"LEFT", ImGuiKey_GamepadDpadLeft},
      {"RIGHT", ImGuiKey_GamepadDpadRight}, {"A", ImGuiKey_GamepadFaceDown},  {"B", ImGuiKey_GamepadFaceRight},
      {"X", ImGuiKey_GamepadFaceLeft},    {"Y", ImGuiKey_GamepadFaceUp},      {"LB", ImGuiKey_GamepadL1},
      {"RB", ImGuiKey_GamepadR1},         {"LT", ImGuiKey_GamepadL2},         {"RT", ImGuiKey_GamepadR2}};
  const auto it = keys.find(name);
  return it == keys.end() ? ImGuiKey_None : it->second;
}

ImFont* AddFont(const char* file) {
  const std::string path = std::string("app/thirdparty/barlow/") + file;
  ImFontConfig config;
  ImFont* font = ImGui::GetIO().Fonts->AddFontFromFileTTF(path.c_str(), 18.0f, &config);
  ImFontConfig merge;
  merge.MergeMode = true;
  ImGui::GetIO().Fonts->AddFontFromFileTTF("C:/Windows/Fonts/segoeui.ttf", 20.0f, &merge);
  return font;
}

// An assertion of Dear ImGui's: in which scene and window, before it ends.
void OnAbort(int) {
  const ImGuiWindow* w = GImGui ? GImGui->CurrentWindow : nullptr;
  std::fprintf(stderr, "in scene %s, frame %d, window %s", preview::g_options.scene.c_str(), GImGui ? GImGui->FrameCount : 0,
               w ? w->Name : "-");
  if (w) {
    std::fprintf(stderr, ": cursor (%.1f, %.1f), its items end at (%.1f, %.1f), last item (%.1f, %.1f)-(%.1f, %.1f)", w->DC.CursorPos.x,
                 w->DC.CursorPos.y, w->DC.CursorMaxPos.x, w->DC.CursorMaxPos.y, GImGui->LastItemData.Rect.Min.x,
                 GImGui->LastItemData.Rect.Min.y, GImGui->LastItemData.Rect.Max.x, GImGui->LastItemData.Rect.Max.y);
  }
  std::fprintf(stderr, "\n");
  std::fflush(stderr);
}

}  // namespace

int main(int argc, char** argv) {
  std::signal(SIGABRT, OnAbort);
  using preview::g_options;
  std::vector<std::string> plain;
  std::string back, press;
  std::vector<std::pair<std::string, std::string>> settings;
  int walk = 0;
  g_options.game_root = "assets/game_root";
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    const auto next = [&] { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
    if (a == "--size") std::sscanf(next().c_str(), "%dx%d", &g_options.width, &g_options.height);
    else if (a == "--scale") g_options.scale = std::strtof(next().c_str(), nullptr);
    else if (a == "--back") back = next();
    else if (a == "--frames") g_options.frames = std::atoi(next().c_str());
    else if (a == "--pace") g_options.pace_ms = std::atoi(next().c_str());
    else if (a == "--game") g_options.game_root = next();
    else if (a == "--lang") g_options.language = next();
    else if (a == "--press") press = next();
    else if (a == "--walk") walk = std::atoi(next().c_str());
    else if (a == "--set") {
      const std::string option = next();
      const size_t equals = option.find('=');
      if (equals != std::string::npos) settings.emplace_back(option.substr(0, equals), option.substr(equals + 1));
    }
    else if (a == "--list") {
      for (const auto& [name, scene] : preview::Scenes()) std::printf("%s\n", name.c_str());
      return 0;
    } else plain.push_back(a);
  }
  if (plain.size() < 2) {
    std::fprintf(stderr, "ui_preview <scene> <out.png> [--size WxH] [--scale S] [--back picture.png] [--list]\n");
    return 2;
  }
  mk9::ui::Start(g_options.game_root);
  while (!mk9::ui::Loaded()) std::this_thread::sleep_for(std::chrono::milliseconds(5));

  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
  io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
  GImGui->ConfigNavWindowingWithGamepad = false;  // as overlay_ui.cpp
  GImGui->ConfigNavWindowingKeyNext = GImGui->ConfigNavWindowingKeyPrev = 0;
  io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures;
  io.FontDefault = AddFont("Barlow-Regular.ttf");
  preview::g_strong_font = AddFont("Barlow-SemiBold.ttf");
  preview::g_title_font = AddFont("BarlowCondensed-Bold.ttf");
  ImGui::StyleColorsDark();
  {
    ImGuiStyle& style = ImGui::GetStyle();  // the overlay's own (overlay_ui.cpp Start)
    style.WindowPadding = ImVec2(14.0f, 12.0f);
    style.FramePadding = ImVec2(8.0f, 5.0f);
    style.ItemSpacing = ImVec2(8.0f, 7.0f);
  }
  for (const auto& [option, value] : settings) preview::Set(option.c_str(), value.c_str());
  Canvas canvas;
  int failed = 0;
  // several scenes at once: "kit,rooms" to out_kit.png, out_rooms.png
  std::vector<std::string> names;
  for (size_t at = 0; at <= plain[0].size();) {
    const size_t end = std::min(plain[0].find(',', at), plain[0].size());
    names.push_back(plain[0].substr(at, end - at));
    at = end + 1;
  }
  int bw = 0, bh = 0, bn = 0;
  unsigned char* bp = back.empty() ? nullptr : stbi_load(back.c_str(), &bw, &bh, &bn, 3);
  for (const std::string& name : names) {
    const auto scene = preview::Scenes().find(name);
    if (scene == preview::Scenes().end()) {
      std::fprintf(stderr, "no scene %s (--list)\n", name.c_str());
      ++failed;
      continue;
    }
    g_options.scene = name;
    const auto draw = [&](int frames) {
      for (int frame = 0; frame < frames; ++frame) {
        io.DisplaySize = ImVec2(float(g_options.width), float(g_options.height));
        io.DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        scene->second();
        ImGui::Render();
        TakeTextures();
        if (g_options.pace_ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(g_options.pace_ms));
      }
    };
    const auto tap = [&](ImGuiKey key) {
      io.AddKeyEvent(key, true);
      draw(3);
      io.AddKeyEvent(key, false);
      draw(4);
    };
    draw(g_options.frames);
    for (size_t at = 0; !press.empty() && at <= press.size();) {
      const size_t end = std::min(press.find(',', at), press.size());
      const std::string key = press.substr(at, end - at);
      at = end + 1;
      tap(PadKey(key));
      const ImRect r = Focus();
      std::printf("  %-6s -> (%.0f, %.0f) %.0fx%.0f in %s%s\n", key.c_str(), r.Min.x, r.Min.y, r.GetWidth(), r.GetHeight(),
                  GImGui->NavWindow ? GImGui->NavWindow->Name : "-",
                  !GImGui->NavCursorVisible ? " (the focus does not show)" : !GImGui->NavId ? " (nothing in focus)" : "");
    }
    std::vector<ImRect> reached;
    uint32_t seed = 12345;
    for (int step = 0; step < walk; ++step) {
      seed ^= seed << 13;
      seed ^= seed >> 17;
      seed ^= seed << 5;
      static const char* const kWays[] = {"UP", "DOWN", "LEFT", "RIGHT"};
      tap(PadKey(kWays[seed % 4]));
      const ImRect r = Focus();
      if (r.GetWidth() <= 0) continue;
      if (std::none_of(reached.begin(), reached.end(), [&](const ImRect& o) {
            return std::abs(o.Min.x - r.Min.x) < 2 && std::abs(o.Min.y - r.Min.y) < 2 && std::abs(o.Max.x - r.Max.x) < 2;
          })) {
        reached.push_back(r);
      }
    }
    if (walk) std::printf("  %d controls reached\n", int(reached.size()));
    canvas.w = g_options.width;
    canvas.h = g_options.height;
    canvas.rgb.assign(size_t(canvas.w) * size_t(canvas.h) * 3, 0.12f);
    if (bp) {
      // the picture where the game's frame goes in a window of this shape, black around it
      float x0 = 0, y0 = 0, x1 = float(canvas.w), y1 = float(canvas.h);
      renut::gpu::overlay::FramePointToOutput(0, 0, &x0, &y0);
      renut::gpu::overlay::FramePointToOutput(1, 1, &x1, &y1);
      for (int y = 0; y < canvas.h; ++y) {
        for (int x = 0; x < canvas.w; ++x) {
          const float u = (float(x) + 0.5f - x0) / (x1 - x0), v = (float(y) + 0.5f - y0) / (y1 - y0);
          if (u < 0 || u > 1 || v < 0 || v > 1) {
            std::fill_n(&canvas.rgb[(size_t(y) * size_t(canvas.w) + size_t(x)) * 3], 3, 0.0f);
            continue;
          }
          const float fx = u * float(bw) - 0.5f, fy = v * float(bh) - 0.5f;
          const int ix = int(std::floor(fx)), iy = int(std::floor(fy));
          const float ax = fx - float(ix), ay = fy - float(iy);
          for (int k = 0; k < 3; ++k) {
            float sum = 0;
            for (int m = 0; m < 4; ++m) {
              const int sx = std::clamp(ix + (m & 1), 0, bw - 1), sy = std::clamp(iy + (m >> 1), 0, bh - 1);
              sum += float(bp[(sy * bw + sx) * 3 + k]) * ((m & 1) ? ax : 1 - ax) * ((m >> 1) ? ay : 1 - ay);
            }
            canvas.rgb[(size_t(y) * size_t(canvas.w) + size_t(x)) * 3 + size_t(k)] = sum / 255.0f;
          }
        }
      }
    }
    Render(canvas, ImGui::GetDrawData());
    for (const ImRect& r : reached) {
      const auto dot = [&](int x, int y) {
        if (x < 0 || y < 0 || x >= canvas.w || y >= canvas.h) return;
        float* o = &canvas.rgb[(size_t(y) * size_t(canvas.w) + size_t(x)) * 3];
        o[0] = 0.1f, o[1] = 1.0f, o[2] = 0.4f;
      };
      for (int k = 0; k < 2; ++k) {
        for (int x = int(r.Min.x); x < int(r.Max.x); ++x) dot(x, int(r.Min.y) + k), dot(x, int(r.Max.y) - 1 - k);
        for (int y = int(r.Min.y); y < int(r.Max.y); ++y) dot(int(r.Min.x) + k, y), dot(int(r.Max.x) - 1 - k, y);
      }
    }
    std::vector<uint8_t> out(canvas.rgb.size());
    for (size_t i = 0; i < out.size(); ++i) out[i] = uint8_t(std::clamp(canvas.rgb[i], 0.0f, 1.0f) * 255.0f + 0.5f);
    std::string file = plain[1];
    if (names.size() > 1) file.insert(file.rfind('.'), "_" + name);
    if (!stbi_write_png(file.c_str(), canvas.w, canvas.h, 3, out.data(), canvas.w * 3)) ++failed;
    std::printf("%s\n", file.c_str());
  }
  return failed ? 1 : 0;
}
