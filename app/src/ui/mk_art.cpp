// mk9-lauta (2026-12-22): the game's own look for the overlay (mk_art.h).

#include "ui/mk_art.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <exception>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include <rex/logging.h>

#include "imgui_internal.h"  // ImGui::RegisterUserTexture

#include "mk9_package.h"

namespace mk9::ui {
namespace {

using package::Blocks;
using package::Package;
using package::Picture;

// --- pictures and their smaller levels --------------------------------------------------------------------------------

// Half as big, each texel the average of its four, weighted by their alpha (a transparent texel's colour is not seen).
Picture Half(const Picture& p) {
  Picture out;
  out.width = std::max(1, p.width / 2);
  out.height = std::max(1, p.height / 2);
  out.rgba.assign(size_t(out.width) * size_t(out.height) * 4, 0);
  for (int y = 0; y < out.height; ++y) {
    for (int x = 0; x < out.width; ++x) {
      uint32_t sum[3] = {}, alpha = 0;
      for (int k = 0; k < 4; ++k) {
        const int sx = std::min(p.width - 1, x * 2 + (k & 1)), sy = std::min(p.height - 1, y * 2 + (k >> 1));
        const uint8_t* t = &p.rgba[(size_t(sy) * size_t(p.width) + size_t(sx)) * 4];
        for (int c = 0; c < 3; ++c) sum[c] += uint32_t(t[c]) * t[3];
        alpha += t[3];
      }
      uint8_t* o = &out.rgba[(size_t(y) * size_t(out.width) + size_t(x)) * 4];
      for (int c = 0; c < 3; ++c) o[c] = alpha ? uint8_t(sum[c] / alpha) : uint8_t(0);
      o[3] = uint8_t((alpha + 2) / 4);
    }
  }
  return out;
}

struct Level {
  Picture picture;                   // until its texture is made
  ImTextureData* texture = nullptr;  // the overlay's
  int width = 0, height = 0;
};

struct Piece {
  Blocks blocks;              // as its package has it, until it is first drawn (Unpack)
  std::vector<Level> levels;  // the biggest first
  explicit operator bool() const { return blocks.ok() || !levels.empty(); }
  int width() const { return levels.empty() ? blocks.width : levels[0].width; }
  int height() const { return levels.empty() ? blocks.height : levels[0].height; }
};

Piece MakePiece(Picture&& picture, int smallest = 48) {
  Piece piece;
  if (!picture.ok()) return piece;
  while (true) {
    Level level;
    level.width = picture.width;
    level.height = picture.height;
    const bool more = std::max(picture.width, picture.height) / 2 >= smallest && piece.levels.size() < 3;
    Picture next;
    if (more) next = Half(picture);
    level.picture = std::move(picture);
    piece.levels.push_back(std::move(level));
    if (!more) break;
    picture = std::move(next);
  }
  return piece;
}

void Unpack(Piece& piece) {
  if (!piece.levels.empty() || !piece.blocks.ok()) return;
  piece = MakePiece(package::Decode(std::exchange(piece.blocks, {})));
}

// What a piece keeps in memory (its textures are the GPU's).
size_t Kept(const Piece& piece) {
  size_t bytes = piece.blocks.data.size();
  for (const Level& level : piece.levels) bytes += level.picture.rgba.size();
  return bytes;
}

Picture Crop(const Picture& p, int x, int y, int w, int h) {
  if (!p.ok() || w <= 0 || h <= 0 || x < 0 || y < 0 || x + w > p.width || y + h > p.height) return {};
  Picture out;
  out.width = w;
  out.height = h;
  out.rgba.resize(size_t(w) * size_t(h) * 4);
  for (int r = 0; r < h; ++r) {
    std::memcpy(&out.rgba[size_t(r) * size_t(w) * 4], &p.rgba[(size_t(y + r) * size_t(p.width) + size_t(x)) * 4],
                size_t(w) * 4);
  }
  return out;
}

// A level's texture in the overlay, made at its first use (UI thread).
ImTextureData* Texture(Level& level) {
  if (level.texture || !level.picture.ok()) return level.texture;
  auto* texture = IM_NEW(ImTextureData)();
  texture->Create(ImTextureFormat_RGBA32, level.width, level.height);
  std::memcpy(texture->GetPixels(), level.picture.rgba.data(), level.picture.rgba.size());
  texture->UseColors = true;
  texture->SetStatus(ImTextureStatus_WantCreate);
  ImGui::RegisterUserTexture(texture);
  level.texture = texture;
  level.picture = {};
  return texture;
}

// The smallest level at least as wide as asked (else the biggest).
Level* PickLevel(Piece& piece, float width) {
  Unpack(piece);
  if (piece.levels.empty()) return nullptr;
  Level* best = &piece.levels[0];
  for (Level& level : piece.levels) {
    if (float(level.width) >= width) best = &level;
  }
  return best;
}

// --- what is read, and from where -------------------------------------------------------------------------------------

struct Source {
  Art art;
  const char* package;
  const char* texture;
  int x = 0, y = 0, w = 0, h = 0;  // w 0: the whole texture
};

constexpr Source kSources[] = {
    {Art::kFrame, "ui_ps_ladder", "ui_ps_ladder_I30", 2, 2, 420, 252},
    {Art::kTopEdge, "ui_ps_ladder", "ui_ps_ladder_I7E"},
    {Art::kSun, "ui_ps_ladder", "ui_ps_ladder_I7B"},
    {Art::kKey, "ui_ps_ladder", "ui_ps_ladder_I81"},
    {Art::kGlow, "ui_ps_ladder", "ui_ps_ladder_I1"},
    {Art::kSeal, "ui_ps_ladder", "ui_ps_ladder_I1B"},
    {Art::kCrest, "ui_ps_ladder", "ui_ps_ladder_I25"},
    {Art::kDragon, "ui_ps_ladder", "ui_ps_ladder_I8A"},
    {Art::kFlare, "ui_ps_ladder", "ui_ps_ladder_I9A"},
    {Art::kDiamond, "ui_s_mainmenu", "ui_s_mainmenu_I1D0"},
    {Art::kChevron, "ui_s_mainmenu", "ui_s_mainmenu_I1D3"},
    {Art::kArrow, "ui_s_mainmenu", "ui_s_mainmenu_I1EC"},
    {Art::kCrescent, "ui_s_mainmenu", "ui_s_mainmenu_I1E9"},
    {Art::kStreak, "ui_s_mainmenu", "ui_s_mainmenu_I1BF"},
    {Art::kBlood, "ui_s_mainmenu", "ui_s_mainmenu_I12B"},
    {Art::kBloodDrops, "ui_s_mainmenu", "ui_s_mainmenu_I169"},
    {Art::kKeyLine, "ui_i_tower_hud", "ui_i_tower_hud_I60"},
    {Art::kBanner, "ui_i_tower_hud", "ui_i_tower_hud_I63"},
    {Art::kLight, "ui_i_tower_hud", "ui_i_tower_hud_I7A"},
    {Art::kBadgeReady, "ui_o_lan_chatroom", "ui_o_lan_chatroom_I4C"},
    {Art::kBadgeBusy, "ui_o_lan_chatroom", "ui_o_lan_chatroom_I58"},
    {Art::kBadgeVs, "ui_o_lan_chatroom", "ui_o_lan_chatroom_I5B"},
    {Art::kBadgeTag, "ui_o_lan_chatroom", "ui_o_lan_chatroom_I5E"},
    {Art::kBadgeCrown, "ui_o_lan_chatroom", "ui_o_lan_chatroom_I61"},
    {Art::kBadgeKing, "ui_o_lan_chatroom", "ui_o_lan_chatroom_I52"},
    {Art::kCheck, "ui_o_lan_chatroom", "ui_o_lan_chatroom_I25"},
    {Art::kRing, "ui_o_connecting", "ui_o_connecting_I10"},
    {Art::kMedal, "ui_o_connecting", "ui_o_connecting_I13"},
    {Art::kComet, "ui_o_connecting", "ui_o_connecting_I16"},
    {Art::kPadA, "ui_c_buttonLib", "Select", 1, 1, 30, 30},
    {Art::kPadStart, "ui_c_buttonLib", "Select", 34, 1, 31, 30},
    {Art::kPadLB, "ui_c_buttonLib", "Select", 0, 37, 33, 26},
    {Art::kPadBack, "ui_c_buttonLib", "Select", 34, 35, 31, 29},
    {Art::kPadRT, "ui_c_buttonLib", "Select", 37, 66, 26, 35},
    {Art::kPadRB, "ui_c_buttonLib", "Rthumb_LR", 34, 3, 33, 26},
    {Art::kPadLS, "ui_c_buttonLib", "Rthumb_LR", 70, 1, 29, 31},
    {Art::kPadX, "ui_c_buttonLib", "Rthumb_LR", 0, 34, 32, 32},
    {Art::kPadLT, "ui_c_buttonLib", "Rthumb_LR", 3, 66, 26, 35},
    {Art::kPadY, "ui_c_buttonLib", "RUp", 34, 1, 32, 31},
    {Art::kPadB, "ui_c_buttonLib", "RUp", 34, 68, 32, 32},
    {Art::kPadLeft, "ui_c_buttonLib", "RUp", 0, 0, 32, 31},
    {Art::kPadUp, "ui_c_buttonLib", "RUp", 0, 32, 31, 34},
    {Art::kPadRight, "ui_c_buttonLib", "RUp", 33, 34, 34, 32},
    {Art::kPadDown, "ui_c_buttonLib", "RUp", 68, 32, 31, 34},
    {Art::kRecordFrame, "ui_i_recorder", "ui_i_recorder_I4", 0, 0, 256, 40},
    {Art::kRecordDot, "ui_i_recorder", "ui_i_recorder_I11"},
    {Art::kPlayMark, "ui_i_recorder", "ui_i_recorder_IA"},
};

struct Portrait {
  Piece piece;
  ImVec2 bust0{0, 0}, bust1{1, 1};  // what is drawn of it
  ImVec2 face0{0, 0}, face1{1, 1};  // the head, a square
  float aspect = 1.0f;              // the bust's width over its height
  bool cut_left = false, cut_right = false, cut_top = false;  // the art itself ends there (a shoulder, the horns)
};

// --- the font ---------------------------------------------------------------------------------------------------------

constexpr float kCapital = 63.5f;               // a capital's height in the atlas
constexpr float kAdvance = 89.6f / 20480.0f;    // atlas pixels a font unit (1/20 of 1/1024 of an em)
constexpr int kAtlasW = 1024, kAtlasH = 512;    // one layer of the biggest level
constexpr int kSheetH = 2048;                   // the three layers' three levels (Region)

struct Glyph {
  float l = 0, t = 0, r = 0, b = 0;  // its place in the atlas, with 6 pixels around it
  float ox = 0, oy = 0;              // the pen and the baseline there
  float advance = 0;                 // atlas pixels
  bool drawn = false;                // the space has none
};
struct Font {
  std::unordered_map<uint32_t, Glyph> glyphs;
  std::unordered_map<uint32_t, float> kerning;  // left << 16 | right: atlas pixels
  Piece sheet;                                  // white, the letter in the alpha: the letters, thin and thick outlines
};

struct Store {
  std::array<Piece, size_t(Art::kCount)> pieces;
  std::map<std::string, Portrait> portraits;
  std::map<std::string, Piece, std::less<>> stages;
  Font font;
};
Store g_store;
std::atomic<bool> g_loaded{false};

// Where a layer (0 the letters, 1 the thin outline, 2 the thick one) of a level sits in the sheet: x, y, and its size
// against the biggest.
void Region(int layer, int level, float& x, float& y, float& scale) {
  scale = 1.0f / float(1 << level);
  if (level == 0) {
    x = 0;
    y = float(layer * kAtlasH);
  } else if (level == 1) {
    x = layer == 1 ? 512.0f : 0.0f;
    y = layer == 2 ? 1792.0f : 1536.0f;
  } else {
    x = layer == 1 ? 768.0f : 512.0f;
    y = layer == 2 ? 1920.0f : 1792.0f;
  }
}

// The alpha grown by `radius` pixels, its edge soft.
std::vector<uint8_t> Grow(const std::vector<uint8_t>& a, int w, int h, float radius) {
  const int reach = int(std::ceil(radius)) + 1;
  struct Step {
    int dx, dy;
    int weight;  // of 256
  };
  std::vector<Step> steps;
  for (int dy = -reach; dy <= reach; ++dy) {
    for (int dx = -reach; dx <= reach; ++dx) {
      const float d = std::sqrt(float(dx * dx + dy * dy));
      const float weight = std::clamp(radius + 0.5f - d, 0.0f, 1.0f);
      if (weight > 0) steps.push_back({dx, dy, int(weight * 256.0f)});
    }
  }
  // the farthest first and at full weight: most texels inside stop at the first steps
  std::sort(steps.begin(), steps.end(), [](const Step& x, const Step& y) { return x.weight > y.weight; });
  std::vector<uint8_t> out(a.size(), 0);
  // rows with nothing near them are skipped
  std::vector<uint8_t> row_has(size_t(h), 0);
  for (int y = 0; y < h; ++y) {
    const uint8_t* row = &a[size_t(y) * size_t(w)];
    for (int x = 0; x < w && !row_has[size_t(y)]; ++x) row_has[size_t(y)] = row[x] != 0;
  }
  for (int y = 0; y < h; ++y) {
    bool near_ink = false;
    for (int r = std::max(0, y - reach); r <= std::min(h - 1, y + reach) && !near_ink; ++r) near_ink = row_has[size_t(r)];
    if (!near_ink) continue;
    for (int x = 0; x < w; ++x) {
      int best = 0;
      for (const Step& s : steps) {
        const int sx = x + s.dx, sy = y + s.dy;
        if (sx < 0 || sy < 0 || sx >= w || sy >= h) continue;
        const int v = int(a[size_t(sy) * size_t(w) + size_t(sx)]) * s.weight >> 8;
        if (v > best) {
          best = v;
          if (best >= 254) break;
        }
      }
      out[size_t(y) * size_t(w) + size_t(x)] = uint8_t(best);
    }
  }
  return out;
}

// The movie's tables (SWF 8 as Scaleform's exporter leaves it): DefineFont3 (75) without its shapes: the letters'
// codes, advances and kerning; the exporter's texture table (1002): each letter's place in the font's picture.
struct Reader {
  const std::vector<uint8_t>& b;
  size_t p = 0;
  bool ok = true;
  bool Need(size_t n) { return ok = ok && p + n <= b.size(); }
  uint8_t U8() { return Need(1) ? b[p++] : uint8_t(0); }
  uint16_t U16() {
    if (!Need(2)) return 0;
    const uint16_t v = uint16_t(b[p] | b[p + 1] << 8);
    p += 2;
    return v;
  }
  int16_t S16() { return int16_t(U16()); }
  uint32_t U32() {
    const uint32_t lo = U16();
    return lo | uint32_t(U16()) << 16;
  }
  float F32() {
    const uint32_t v = U32();
    float f;
    std::memcpy(&f, &v, 4);
    return f;
  }
  std::string Text(size_t n) {
    if (!Need(n)) return {};
    std::string s(reinterpret_cast<const char*>(&b[p]), n);
    p += n;
    while (!s.empty() && s.back() == '\0') s.pop_back();
    return s;
  }
};

bool ReadFont(const std::vector<uint8_t>& movie, const std::string& picture, Font& font) {
  if (movie.size() < 16 || std::memcmp(movie.data(), "GFX", 3) != 0) return false;
  struct Definition {
    std::vector<uint16_t> codes;
    std::vector<int16_t> advances;
    std::vector<std::array<int, 3>> kerning;
  };
  std::map<uint16_t, Definition> definitions;
  struct Place {
    float v[6];
  };
  std::vector<Place> places;
  std::map<uint16_t, std::vector<std::pair<uint16_t, uint16_t>>> maps;  // font: its letter, its place

  size_t p = 8 + (5 + 4 * size_t(movie[8] >> 3) + 7) / 8 + 4;  // the movie's frame, its rate and its count
  while (p + 2 <= movie.size()) {
    Reader r{movie, p};
    const uint16_t head = r.U16();
    const uint32_t code = head >> 6;
    size_t length = head & 63;
    if (length == 63) length = r.U32();
    const size_t body = r.p;
    if (!r.ok || body + length > movie.size() || code == 0) break;
    if (code == 75) {
      const uint16_t id = r.U16();
      const uint8_t flags = r.U8();
      r.U8();  // the language
      r.Text(r.U8());
      const uint16_t count = r.U16();
      r.U16();                     // the shapes' offsets: none left, one empty
      const uint16_t skip = r.U16();  // the code table's offset from the first one
      if (skip >= 4) r.p += skip - 4;
      Definition d;
      for (int i = 0; i < count; ++i) d.codes.push_back(r.U16());
      if (flags & 0x80) {
        r.S16();
        r.S16();
        r.S16();
        for (int i = 0; i < count; ++i) d.advances.push_back(r.S16());
        for (int i = 0; i < count && r.Need(1); ++i) r.p += (5 + 4 * size_t(movie[r.p] >> 3) + 7) / 8;  // the bounds
        const uint16_t pairs = r.U16();
        for (int i = 0; i < pairs; ++i) {
          const int a = r.U16(), b = r.U16(), k = r.S16();
          d.kerning.push_back({a, b, k});
        }
      }
      if (r.ok && r.p <= body + length) definitions[id] = std::move(d);
    } else if (code == 1002) {
      r.U16();
      r.U16();
      r.U16();
      const std::string name = r.Text(r.U8());
      const float w = r.U16(), h = r.U16();
      r.U8();   // the padding (6)
      r.U16();  // the nominal size
      const uint16_t count = r.U16();
      const bool ours = name == picture;
      for (int i = 0; i < count; ++i) {
        Place place;
        for (float& v : place.v) v = r.F32();
        if (!ours) continue;
        for (int k = 0; k < 6; ++k) place.v[k] *= (k & 1) ? h : w;
        places.push_back(place);
      }
      const uint16_t fonts = r.U16();
      for (int f = 0; f < fonts; ++f) {
        const uint16_t id = r.U16(), n = r.U16();
        for (int i = 0; i < n; ++i) {
          const uint16_t glyph = r.U16(), place = r.U16();
          if (ours) maps[id].push_back({glyph, place});
        }
      }
      if (!r.ok) return false;
    }
    p = body + length;
  }
  if (maps.empty()) return false;
  const auto& [id, map] = *maps.begin();
  const auto def = definitions.find(id);
  if (def == definitions.end() || def->second.advances.size() != def->second.codes.size()) return false;
  const Definition& d = def->second;
  for (size_t i = 0; i < d.codes.size(); ++i) {
    Glyph g;
    g.advance = float(d.advances[i]) * kAdvance;
    font.glyphs[d.codes[i]] = g;
  }
  for (const auto& [glyph, place] : map) {
    if (glyph >= d.codes.size() || place >= places.size()) continue;
    Glyph& g = font.glyphs[d.codes[glyph]];
    const float* v = places[place].v;
    g.l = v[0];
    g.t = v[1];
    g.r = v[2];
    g.b = v[3];
    g.ox = v[4];
    g.oy = v[5];
    g.drawn = true;
  }
  for (const auto& k : d.kerning) font.kerning[uint32_t(k[0]) << 16 | uint32_t(k[1])] = float(k[2]) * kAdvance;
  return font.glyphs.count('A') && font.glyphs.count(' ');
}

// The sheet: the letters and their outlines, each at three sizes.
Piece MakeSheet(const Picture& atlas) {
  if (atlas.width != kAtlasW || atlas.height != kAtlasH) return {};
  std::vector<uint8_t> layers[3];
  layers[0].resize(size_t(kAtlasW) * kAtlasH);
  for (size_t i = 0; i < layers[0].size(); ++i) layers[0][i] = atlas.rgba[i * 4 + 3];
  layers[1] = Grow(layers[0], kAtlasW, kAtlasH, 2.4f);
  layers[2] = Grow(layers[0], kAtlasW, kAtlasH, 4.2f);
  Picture sheet;
  sheet.width = kAtlasW;
  sheet.height = kSheetH;
  sheet.rgba.assign(size_t(kAtlasW) * kSheetH * 4, 0);
  for (size_t i = 0; i < sheet.rgba.size(); i += 4) sheet.rgba[i] = sheet.rgba[i + 1] = sheet.rgba[i + 2] = 255;
  for (int layer = 0; layer < 3; ++layer) {
    std::vector<uint8_t> level = layers[layer];
    int w = kAtlasW, h = kAtlasH;
    for (int l = 0; l < 3; ++l) {
      float fx, fy, scale;
      Region(layer, l, fx, fy, scale);
      const int x0 = int(fx), y0 = int(fy);
      for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
          sheet.rgba[(size_t(y0 + y) * kAtlasW + size_t(x0 + x)) * 4 + 3] = level[size_t(y) * size_t(w) + size_t(x)];
        }
      }
      if (l == 2) break;
      std::vector<uint8_t> next(size_t(w / 2) * size_t(h / 2));
      for (int y = 0; y < h / 2; ++y) {
        for (int x = 0; x < w / 2; ++x) {
          const size_t a = size_t(y * 2) * size_t(w) + size_t(x * 2);
          next[size_t(y) * size_t(w / 2) + size_t(x)] =
              uint8_t((level[a] + level[a + 1] + level[a + size_t(w)] + level[a + size_t(w) + 1] + 2) / 4);
        }
      }
      level = std::move(next);
      w /= 2;
      h /= 2;
    }
  }
  Piece piece;
  Level level;
  level.width = sheet.width;
  level.height = sheet.height;
  level.picture = std::move(sheet);
  piece.levels.push_back(std::move(level));
  return piece;
}

// What of a portrait is drawn, and its head: the square around the top of it.
void Measure(const Picture& p, Portrait& out) {
  int x0 = p.width, y0 = p.height, x1 = -1, y1 = -1;
  const auto alpha = [&](int x, int y) { return p.rgba[(size_t(y) * size_t(p.width) + size_t(x)) * 4 + 3]; };
  for (int y = 0; y < p.height; ++y) {
    for (int x = 0; x < p.width; ++x) {
      if (alpha(x, y) < 40) continue;
      x0 = std::min(x0, x);
      x1 = std::max(x1, x);
      y0 = std::min(y0, y);
      y1 = std::max(y1, y);
    }
  }
  if (x1 < x0) return;
  const float w = float(p.width), h = float(p.height);
  out.bust0 = ImVec2(float(x0) / w, float(y0) / h);
  out.bust1 = ImVec2(float(x1 + 1) / w, float(y1 + 1) / h);
  out.aspect = float(x1 + 1 - x0) / float(y1 + 1 - y0);
  // a side where a good piece of it goes straight along the edge of what is drawn: cut there, not its silhouette
  const auto solid = [&](int x, int y) { return alpha(x, y) >= 128; };
  int left = 0, right = 0, top_row = 0;
  for (int y = y0; y <= y1; ++y) {
    left += solid(std::min(x0 + 1, p.width - 1), y);
    right += solid(std::max(x1 - 1, 0), y);
  }
  for (int x = x0; x <= x1; ++x) top_row += solid(x, std::min(y0 + 1, p.height - 1));
  out.cut_left = left > (y1 - y0) / 12;
  out.cut_right = right > (y1 - y0) / 12;
  out.cut_top = top_row > (x1 - x0) / 40;
  // the head's middle: the ink's, from a tenth to a third of the way down
  double sum = 0, count = 0;
  const int from = y0 + (y1 - y0) / 10, to = y0 + (y1 - y0) / 3;
  for (int y = from; y <= to; ++y) {
    for (int x = x0; x <= x1; ++x) {
      if (alpha(x, y) < 40) continue;
      sum += x;
      count += 1;
    }
  }
  const float middle = count > 0 ? float(sum / count) : float(x0 + x1) * 0.5f;
  const float side = float(y1 - y0) * 0.66f;
  const float top = float(y0) - side * 0.05f;
  out.face0 = ImVec2((middle - side * 0.5f) / w, top / h);
  out.face1 = ImVec2((middle + side * 0.5f) / w, (top + side) / h);
}

void Load(std::filesystem::path root) {
  const auto started = std::chrono::steady_clock::now();
  const std::filesystem::path asset = root / "Asset";
  Store& s = g_store;
  int found = 0;
  std::string missing;
  const auto open = [&](const std::filesystem::path& file, Package& package) {
    std::string why;
    if (package.Open(file, &why)) return true;
    missing += (missing.empty() ? "" : ", ") + file.filename().string() + " (" + why + ")";
    return false;
  };
  const auto take = [&](Package& package, const char* name) {
    std::map<std::string, Picture> whole;  // those cut in pieces
    for (const Source& source : kSources) {
      if (std::string_view(source.package) != name) continue;
      Piece piece;
      if (source.w) {
        auto it = whole.find(source.texture);
        if (it == whole.end()) it = whole.emplace(source.texture, package.Texture(source.texture)).first;
        piece = MakePiece(Crop(it->second, source.x, source.y, source.w, source.h));
      } else {
        piece.blocks = package.TextureBlocks(source.texture);
      }
      if (piece) ++found;
      s.pieces[size_t(source.art)] = std::move(piece);
    }
  };
  const auto portrait = [&](Package& package, const char* texture, const std::string& key) {
    Portrait p;
    p.piece.blocks = package.TextureBlocks(texture);
    const Picture picture = package::Decode(p.piece.blocks);
    if (!picture.ok()) return;
    Measure(picture, p);
    s.portraits[key] = std::move(p);
  };
  for (const char* name : {"ui_i_tower_hud", "ui_s_mainmenu", "ui_ps_ladder", "ui_o_lan_chatroom", "ui_o_connecting",
                           "ui_c_buttonLib", "ui_i_recorder"}) {
    Package package;
    if (!open(asset / (std::string(name) + ".xxx"), package)) continue;
    take(package, name);
    if (std::string_view(name) == "ui_i_tower_hud") {
      if (ReadFont(package.Movie(), "Birch Std MKSmallMenu_Bold.tga", s.font)) {
        s.font.sheet = MakeSheet(package.Texture("Birch Std MKSmallMenu_Bold"));
      }
      if (!s.font.sheet) s.font = {};
    } else if (std::string_view(name) == "ui_ps_ladder") {
      for (const package::Export& e : package.Exports()) {
        if (e.class_name != "Texture2D") continue;
        const std::string& n = e.name;
        if (n.rfind("ladder_", 0) == 0 && n.size() > 9 && n.compare(n.size() - 2, 2, "_a") == 0) {
          portrait(package, n.c_str(), n.substr(7, n.size() - 9));  // "ladder_johnnycage_f_a": "johnnycage_f"
        } else if (n.rfind("bg_", 0) == 0) {
          Piece piece;
          piece.blocks = package.TextureBlocks(n);
          if (piece) s.stages.emplace(n.substr(3), std::move(piece));
        }
      }
    }
  }
  // the fighters added to the game: each one's own package
  for (const auto& [file, key] : std::initializer_list<std::pair<std::filesystem::path, const char*>>{
           {asset / "Skarlet_ui.xxx", "skarlet"},
           {asset / "Kenshi_ui.xxx", "kenshi"},
           {asset / "Rain_ui.xxx", "rain"},
           {asset / "FreddyKrueger_ui.xxx", "freddykrueger"},
           {root / "dlc" / "0000000000000000" / "575207FD" / "00000002" / "KRATOS" / "Kratos_ui.xxx", "kratos"}}) {
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) continue;
    Package package;
    if (open(file, package)) portrait(package, "ladder_a", key);
  }
  size_t kept = Kept(s.font.sheet);
  for (const Piece& piece : s.pieces) kept += Kept(piece);
  for (const auto& [key, p] : s.portraits) kept += Kept(p.piece);
  for (const auto& [key, piece] : s.stages) kept += Kept(piece);
  const size_t portraits = s.portraits.size(), stages = s.stages.size();
  const bool font = bool(s.font.sheet);
  g_loaded.store(true, std::memory_order_release);  // (the UI thread's from here on)
  REXLOG_INFO("[ui] the game's art for the menus: {} pieces, {} portraits, {} stages, the font {} ({} ms, {:.1f} MB){}",
              found, portraits, stages, font ? "in" : "missing",
              std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count(),
              double(kept) / (1024.0 * 1024.0), missing.empty() ? std::string() : "; not read: " + missing);
}

std::string Key(std::string_view fighter) {
  std::string key;
  for (const char c : fighter) {
    if (c >= 'A' && c <= 'Z') key.push_back(char(c - 'A' + 'a'));
    if (c >= 'a' && c <= 'z') key.push_back(c);
  }
  if (key == "cybersubzero") return "cyberzero";
  if (key == "noobsaibot") return "noob";
  if (key == "johnny" || key == "cage") return "johnnycage";
  if (key == "freddy") return "freddykrueger";
  return key;
}

Portrait* FindPortrait(std::string_view fighter, bool mirrored = false) {
  if (!Loaded()) return nullptr;
  const std::string key = Key(fighter);
  // two are drawn apart for the other side, so their words read right (Johnny Cage's tattoo, Stryker's cap)
  if (mirrored) {
    if (auto it = g_store.portraits.find(key + "_f"); it != g_store.portraits.end()) return &it->second;
  }
  auto it = g_store.portraits.find(key);
  return it == g_store.portraits.end() ? nullptr : &it->second;
}

bool DrawPiece(ImDrawList* list, Piece& piece, const ImVec2& a, const ImVec2& b, ImVec2 uv0, ImVec2 uv1, ImU32 tint) {
  if (!list || !piece) return false;
  const float share = std::max(1e-3f, std::fabs(uv1.x - uv0.x));
  Level* level = PickLevel(piece, std::fabs(b.x - a.x) / share);
  ImTextureData* texture = level ? Texture(*level) : nullptr;
  if (!texture) return false;
  list->AddImage(texture->GetTexRef(), a, b, uv0, uv1, tint);
  return true;
}

uint32_t Next(std::string_view text, size_t& i) {
  unsigned int c = 0;
  const int n = ImTextCharFromUtf8(&c, text.data() + i, text.data() + text.size());
  i += size_t(std::max(1, n));
  return c;
}

ImU32 Mix(ImU32 a, ImU32 b, float t) {
  t = std::clamp(t, 0.0f, 1.0f);
  ImU32 out = 0;
  for (const int shift : {IM_COL32_R_SHIFT, IM_COL32_G_SHIFT, IM_COL32_B_SHIFT, IM_COL32_A_SHIFT}) {
    const float x = float((a >> shift) & 0xFF), y = float((b >> shift) & 0xFF);
    out |= ImU32(x + (y - x) * t + 0.5f) << shift;
  }
  return out;
}

}  // namespace

void Start(const std::filesystem::path& game_root) {
  static std::once_flag once;
  std::call_once(once, [&] {
    std::thread([root = game_root] {
      // (a file of the game changed by hand, with sizes that make no sense: the menus go on without its art)
      try {
        Load(root);
      } catch (const std::exception& e) {
        REXLOG_WARN("[ui] the game's art for the menus could not be read: {}", e.what());
      }
    }).detach();
  });
}

bool Loaded() { return g_loaded.load(std::memory_order_acquire); }

Sprite Get(Art art, float width) {
  Sprite out;
  if (!Loaded()) return out;
  Piece& piece = g_store.pieces[size_t(art)];
  Level* level = PickLevel(piece, width);
  ImTextureData* texture = level ? Texture(*level) : nullptr;
  if (!texture) return out;
  out.texture = texture->GetTexRef();
  out.size = ImVec2(float(piece.width()), float(piece.height()));
  return out;
}

bool Draw(ImDrawList* list, Art art, const ImVec2& a, const ImVec2& b, ImU32 tint) {
  if (!Loaded()) return false;
  return DrawPiece(list, g_store.pieces[size_t(art)], a, b, ImVec2(0, 0), ImVec2(1, 1), tint);
}

bool DrawTurned(ImDrawList* list, Art art, const ImVec2& center, const ImVec2& size, float angle, ImU32 tint) {
  const Sprite sprite = Get(art, size.x);
  if (!list || !sprite) return false;
  const float c = std::cos(angle), s = std::sin(angle), hx = size.x * 0.5f, hy = size.y * 0.5f;
  const auto at = [&](float x, float y) { return ImVec2(center.x + x * c - y * s, center.y + x * s + y * c); };
  list->AddImageQuad(sprite.texture, at(-hx, -hy), at(hx, -hy), at(hx, hy), at(-hx, hy), ImVec2(0, 0), ImVec2(1, 0),
                     ImVec2(1, 1), ImVec2(0, 1), tint);
  return true;
}

bool HasPortrait(std::string_view fighter) { return FindPortrait(fighter) != nullptr; }

bool DrawBust(ImDrawList* list, std::string_view fighter, const ImVec2& bottom_center, float height, bool mirrored,
              ImU32 tint) {
  Portrait* p = FindPortrait(fighter, mirrored);
  if (!p) return false;
  const bool own = mirrored && p != FindPortrait(fighter, false);  // drawn for that side already
  const float w = height * p->aspect;
  ImVec2 uv0 = p->bust0, uv1 = p->bust1;
  if (mirrored && !own) std::swap(uv0.x, uv1.x);
  return DrawPiece(list, p->piece, ImVec2(bottom_center.x - w * 0.5f, bottom_center.y - height),
                   ImVec2(bottom_center.x + w * 0.5f, bottom_center.y), uv0, uv1, tint);
}

bool StandBust(ImDrawList* list, std::string_view fighter, const ImVec2& a, const ImVec2& b, const Stand& how) {
  Portrait* p = FindPortrait(fighter, how.right);
  if (!list || !p) return false;
  const bool flip = how.right && p == FindPortrait(fighter, false);  // (some are drawn for that side already)
  ImVec2 uv0 = p->bust0, uv1 = p->bust1;
  if (flip) std::swap(uv0.x, uv1.x);
  const bool inner_cut = how.right == flip ? p->cut_right : p->cut_left;
  float height = how.height > 0 ? how.height : (b.y - a.y) * 1.08f;
  if (how.rise && p->cut_top) height = std::min(height, (b.y - a.y) * 1.03f + how.sink);  // its cut just out of sight
  const float width = height * p->aspect;
  const float left = how.right ? b.x - width : a.x, bottom = b.y + how.sink, top = bottom - height;
  list->PushClipRect(ImVec2(a.x, how.rise && !p->cut_top ? std::min(a.y, top) : a.y), b, true);
  // from one side to the other of it (0 to 1), as seen
  const auto strip = [&](float from, float to, float alpha_from, float alpha_to) {
    const ImVec2 s0(left + width * from, top), s1(left + width * to, bottom);
    const int first = list->VtxBuffer.Size;
    if (!DrawPiece(list, p->piece, s0, s1, ImVec2(uv0.x + (uv1.x - uv0.x) * from, uv0.y), ImVec2(uv0.x + (uv1.x - uv0.x) * to, uv1.y), how.tint)) {
      return;
    }
    if (alpha_from == alpha_to) return;
    const float whole = float((how.tint >> IM_COL32_A_SHIFT) & 0xFF);
    for (int i = first; i < list->VtxBuffer.Size; ++i) {
      ImDrawVert& v = list->VtxBuffer[i];
      const float share = v.pos.x < (s0.x + s1.x) * 0.5f ? alpha_from : alpha_to;
      v.col = (v.col & ~IM_COL32_A_MASK) | (ImU32(whole * share + 0.5f) << IM_COL32_A_SHIFT);
    }
  };
  constexpr float kFade = 0.20f;
  if (!inner_cut) {
    strip(0, 1, 1, 1);
  } else if (how.right) {
    strip(0, kFade, 0, 1);
    strip(kFade, 1, 1, 1);
  } else {
    strip(0, 1 - kFade, 1, 1);
    strip(1 - kFade, 1, 1, 0);
  }
  list->PopClipRect();
  return true;
}

bool DrawFace(ImDrawList* list, std::string_view fighter, const ImVec2& a, float size, ImU32 tint) {
  Portrait* p = FindPortrait(fighter);
  if (!p) return false;
  return DrawPiece(list, p->piece, a, ImVec2(a.x + size, a.y + size), p->face0, p->face1, tint);
}

bool DrawStage(ImDrawList* list, std::string_view stage, const ImVec2& a, const ImVec2& b, ImU32 tint) {
  if (!Loaded()) return false;
  const auto it = g_store.stages.find(stage);
  return it != g_store.stages.end() && DrawPiece(list, it->second, a, b, ImVec2(0, 0), ImVec2(1, 1), tint);
}

bool CanLetter(std::string_view text) {
  if (!Loaded() || !g_store.font.sheet) return false;
  for (size_t i = 0; i < text.size();) {
    if (!g_store.font.glyphs.count(Next(text, i))) return false;
  }
  return true;
}

float LetterWidth(std::string_view text, float cap, const Ink& ink) {
  const Font& font = g_store.font;
  const float k = cap / kCapital;
  float x = 0;
  uint32_t last = 0;
  for (size_t i = 0; i < text.size();) {
    const uint32_t c = Next(text, i);
    const auto g = font.glyphs.find(c);
    if (g == font.glyphs.end()) continue;
    if (last) {
      if (const auto kern = font.kerning.find(last << 16 | c); kern != font.kerning.end()) x += kern->second * k;
      x += ink.tracking * cap;
    }
    x += g->second.advance * k;
    last = c;
  }
  return x;
}

float Letter(ImDrawList* list, const ImVec2& pos, std::string_view text, float cap, const Ink& ink) {
  Font& font = g_store.font;
  if (!list || cap <= 0 || !Loaded() || !font.sheet) return 0;
  ImTextureData* texture = Texture(font.sheet.levels[0]);
  if (!texture) return 0;
  const float k = cap / kCapital;
  const int level = k > 0.60f ? 0 : k > 0.30f ? 1 : 2;
  const float baseline = pos.y + cap;
  float width = 0;
  // the shadow, the outline, the letters: each over the whole word, so no letter's outline covers the one before
  struct Pass {
    int layer;
    float dx, dy;
    ImU32 top, bottom;
  };
  const int outline = ink.outline ? (ink.width > 3.0f ? 2 : 1) : 0;
  const Pass passes[] = {{outline, ink.drop * cap, ink.drop * cap, ink.shadow, ink.shadow},
                         {outline, 0, 0, ink.outline, ink.outline},
                         {0, 0, 0, ink.top, ink.bottom}};
  for (int n = 0; n < 3; ++n) {
    const Pass& pass = passes[n];
    if ((n == 0 && (!(ink.shadow & IM_COL32_A_MASK) || ink.drop <= 0)) || (n == 1 && !ink.outline)) continue;
    float rx, ry, scale;
    Region(pass.layer, level, rx, ry, scale);
    list->PushTexture(texture->GetTexRef());
    float x = pos.x + pass.dx;
    uint32_t last = 0;
    for (size_t i = 0; i < text.size();) {
      const uint32_t c = Next(text, i);
      const auto found = font.glyphs.find(c);
      if (found == font.glyphs.end()) continue;
      const Glyph& g = found->second;
      if (last) {
        if (const auto kern = font.kerning.find(last << 16 | c); kern != font.kerning.end()) x += kern->second * k;
        x += ink.tracking * cap;
      }
      if (g.drawn) {
        const ImVec2 a(x + (g.l - g.ox) * k, baseline + (g.t - g.oy) * k + pass.dy);
        const ImVec2 b(x + (g.r - g.ox) * k, baseline + (g.b - g.oy) * k + pass.dy);
        const ImVec2 ua((rx + g.l * scale) / kAtlasW, (ry + g.t * scale) / kSheetH);
        const ImVec2 ub((rx + g.r * scale) / kAtlasW, (ry + g.b * scale) / kSheetH);
        const ImU32 ca = Mix(pass.top, pass.bottom, (a.y - pass.dy - pos.y) / cap);
        const ImU32 cb = Mix(pass.top, pass.bottom, (b.y - pass.dy - pos.y) / cap);
        list->PrimReserve(6, 4);
        const ImDrawIdx v = ImDrawIdx(list->_VtxCurrentIdx);
        list->PrimWriteIdx(v);
        list->PrimWriteIdx(ImDrawIdx(v + 1));
        list->PrimWriteIdx(ImDrawIdx(v + 2));
        list->PrimWriteIdx(v);
        list->PrimWriteIdx(ImDrawIdx(v + 2));
        list->PrimWriteIdx(ImDrawIdx(v + 3));
        list->PrimWriteVtx(a, ua, ca);
        list->PrimWriteVtx(ImVec2(b.x, a.y), ImVec2(ub.x, ua.y), ca);
        list->PrimWriteVtx(b, ub, cb);
        list->PrimWriteVtx(ImVec2(a.x, b.y), ImVec2(ua.x, ub.y), cb);
      }
      x += g.advance * k;
      last = c;
    }
    list->PopTexture();
    width = x - pass.dx - pos.x;
  }
  return width;
}

}  // namespace mk9::ui
