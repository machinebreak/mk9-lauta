/**
 * @file    gpu/render/gpu_self_test.cpp
 */
#include "renut_engine/gpu/render/gpu_self_test.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <SDL3/SDL.h>
#include <SDL3/SDL_system.h>
#endif

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/logging/api.h>

#include "miniz.h"

#include "mk9_background.h"
#include "mk9_crash_log.h"
#include "mk9_hardware.h"
#include "mk9_platform.h"
#include "mk9_start_guard.h"
#include "online/i18n.h"
#include "renut_engine/gpu/backend/backend.h"
#include "renut_engine/gpu/backend/native_window.h"
#include "renut_engine/gpu/backend/video.h"
#include "renut_engine/gpu/backend/video_internal.h"
#include "renut_engine/gpu/banjo_renut_tuning.h"
#include "renut_engine/gpu/log.h"
#include "renut_engine/gpu/render/draw_sets.h"
#include "renut_engine/gpu/render/pipeline.h"
#include "renut_engine/gpu/render/upload_ring.h"
#include "renut_engine/gpu/render/vertex_format.h"
#include "renut_engine/gpu/shaders/shader_cache.h"

#if defined(__ANDROID__)
#include <android/log.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

REXCVAR_DEFINE_STRING(mk9_gpu_test, "", "MK9/Renderer",
                      "Tries the GPU with every pipeline of the game's list, without the game, writes "
                      "logs/gpu_test_<date>.txt and closes: run (the menu that sends it, at the end), auto (nothing) or seeds "
                      "(what tools/android/gpu_test makes the reference of). Empty = the game");
REXCVAR_DEFINE_INT32(mk9_gpu_test_from, 0, "MK9/Renderer", "Tests: mk9_gpu_test from this pipeline of the list on")
    .range(0, 100000);
REXCVAR_DEFINE_INT32(mk9_gpu_test_count, 0, "MK9/Renderer", "Tests: mk9_gpu_test with this many pipelines (0 = all)")
    .range(0, 100000);
REXCVAR_DEFINE_INT32(mk9_gpu_test_die, -1, "MK9/Renderer", "Tests: the process dies at this pipeline of mk9_gpu_test")
    .range(-1, 100000);

namespace renut::gpu {

namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr uint32_t kTile = 16;                      // pixels
constexpr uint32_t kWidth = 1280, kHeight = 720;    // the picture of all of them
constexpr uint32_t kColumns = kWidth / kTile;
constexpr uint32_t kTiles = kColumns * (kHeight / kTile);
constexpr uint32_t kCells = 4;                      // a tile is compared by the averages of 4 x 4 parts
constexpr uint32_t kBatch = 64;                     // pipelines a submission
constexpr uint32_t kSeeds = 16;                     // sets of constants and triangles the reference is chosen from
constexpr uint32_t kVertices = 36;
constexpr uint32_t kSpeedPipelines = 24;            // PictureMs
constexpr int64_t kNoAnswerMs = 90 * 1000;          // one pipeline, or one submission
constexpr auto kColor = plume::RenderFormat::R8G8B8A8_UNORM;
constexpr auto kDepth = plume::RenderFormat::D32_FLOAT_S8_UINT;
constexpr float kBackground[4] = {0.25f, 0.5f, 0.75f, 0.5f};

using Averages = std::array<uint8_t, kCells * kCells * 4>;

// --- what is made up --------------------------------------------------------------------------------------------------

// The same number for the same place everywhere, in [0, 1).
float Noise(uint32_t a, uint32_t b, uint32_t c) {
  uint32_t h = a * 0x9E3779B1u ^ (b + 1u) * 0x85EBCA77u ^ (c + 1u) * 0xC2B2AE3Du;
  h ^= h >> 15;
  h *= 0x2C1B3C6Du;
  h ^= h >> 12;
  h *= 0x297A2D39u;
  h ^= h >> 15;
  return float(h >> 8) / 16777216.0f;
}

// A vertex shader's matrices are anywhere in its registers. With the registers' rows the unit vectors in turn, any four
// in a row are a matrix that moves the position's components around: one of the first four seeds leaves them as they are.
void VertexConstants(float (&registers)[257][4], uint32_t seed) {
  for (uint32_t r = 0; r < 256; ++r) {
    for (uint32_t c = 0; c < 4; ++c) {
      const float unit = ((r + seed) & 3u) == c ? 1.0f : 0.0f;
      const float any = Noise(r, c, 100 + seed);
      registers[r][c] = seed < 4 ? unit : seed < 8 ? 0.8f * unit + 0.12f * any : seed < 12 ? 0.6f * unit + 0.4f * any : any;
    }
  }
  std::memset(registers[256], 0, sizeof(registers[256]));
}

void PixelConstants(float (&registers)[257][4], uint32_t seed) {
  for (uint32_t r = 0; r < 256; ++r) {
    for (uint32_t c = 0; c < 4; ++c)
      registers[r][c] = 0.15f + 0.7f * Noise(r, c, 200 + (seed >> 1));
  }
  std::memset(registers[256], 0, sizeof(registers[256]));
}

struct Vec4 {
  float v[4];
};

// D3DDECLUSAGE
enum : uint32_t { kPosition = 0, kBlendWeight = 1, kBlendIndices = 2, kNormal = 3, kTexcoord = 5, kTangent = 6, kBinormal = 7, kColorUsage = 10 };

uint32_t UsageOf(const char *semantic) {
  static constexpr std::pair<const char *, uint32_t> kNames[] = {
      {"POSITION", kPosition}, {"BLENDWEIGHT", kBlendWeight}, {"BLENDINDICES", kBlendIndices}, {"NORMAL", kNormal},
      {"TEXCOORD", kTexcoord}, {"TANGENT", kTangent},         {"BINORMAL", kBinormal},         {"COLOR", kColorUsage}};
  for (const auto &[name, usage] : kNames) {
    if (semantic && std::strcmp(semantic, name) == 0)
      return usage;
  }
  return kTexcoord;
}

// Two triangles that cover the tile, or (every other half of the seeds) twelve at random ones.
bool Quad(uint32_t seed) { return !(seed & 8u); }

Vec4 VertexValue(uint32_t usage, uint32_t index, uint32_t vertex, uint32_t seed, bool strip) {
  float x, y, z = 0.5f;
  if (strip) {
    const uint32_t corner = vertex % 4u, side = (vertex / 4u) & 1u;
    x = ((corner & 1u) ^ side) ? 1.0f : -1.0f;
    y = (corner & 2u) ? 1.0f : -1.0f;
  } else if (Quad(seed)) {
    static constexpr float kCorners[6][2] = {{-1, -1}, {1, -1}, {-1, 1}, {-1, 1}, {1, -1}, {1, 1}};
    // (the second pair the other way round: whichever side is culled)
    const uint32_t corner = vertex % 6u, side = (vertex / 6u) & 1u;
    x = kCorners[corner][side], y = kCorners[corner][side ^ 1u];
  } else {
    x = 3.0f * Noise(vertex, 0, 300 + seed) - 1.5f;
    y = 3.0f * Noise(vertex, 1, 300 + seed) - 1.5f;
    z = 0.1f + 0.8f * Noise(vertex, 2, 300 + seed);
  }
  const float u = 0.5f + 0.5f * x, v = 0.5f + 0.5f * y;
  switch (usage) {
  case kPosition:
    return {{x, y, z, 1.0f}};
  case kBlendWeight:
    return {{1.0f, 0.0f, 0.0f, 0.0f}};
  case kBlendIndices:
    return {{0.0f, 0.0f, 0.0f, 0.0f}};
  case kNormal:  // packed: a byte's 0 to 1 is -1 to 1
    return {{0.5f + 0.1f * x, 0.5f + 0.1f * y, 0.98f, 1.0f}};
  case kTangent:
    return {{0.98f, 0.5f, 0.45f, 1.0f}};
  case kBinormal:
    return {{0.5f, 0.98f, 0.45f, 1.0f}};
  case kColorUsage:
    return {{0.3f + 0.5f * u, 0.9f - 0.5f * v, 0.6f, 0.8f}};
  default:
    return {{u * (1.0f + 0.25f * float(index)) + 0.1f * float(index), v * (1.0f + 0.2f * float(index)), 0.5f, 1.0f}};
  }
}

uint16_t Half(float f) {
  const uint32_t bits = std::bit_cast<uint32_t>(f);
  const uint32_t sign = (bits >> 16) & 0x8000u;
  const int32_t exponent = int32_t((bits >> 23) & 0xFF) - 127 + 15;
  if (exponent <= 0)
    return uint16_t(sign);
  if (exponent >= 31)
    return uint16_t(sign | 0x7BFFu);
  return uint16_t(sign | uint32_t(exponent) << 10 | ((bits >> 13) & 0x3FFu));
}

uint8_t Byte(float f) { return uint8_t(std::clamp(f, 0.0f, 1.0f) * 255.0f + 0.5f); }

// The value in a vertex buffer's format.
void WriteHost(uint8_t *to, plume::RenderFormat format, const Vec4 &value) {
  using F = plume::RenderFormat;
  switch (format) {
  case F::R32G32B32A32_FLOAT:
    std::memcpy(to, value.v, 16);
    return;
  case F::R32G32B32_FLOAT:
    std::memcpy(to, value.v, 12);
    return;
  case F::R32G32_FLOAT:
    std::memcpy(to, value.v, 8);
    return;
  case F::R32_FLOAT:
    std::memcpy(to, value.v, 4);
    return;
  case F::R16G16B16A16_FLOAT:
  case F::R16G16_FLOAT:
    for (uint32_t i = 0; i < (format == F::R16G16_FLOAT ? 2u : 4u); ++i) {
      const uint16_t half = Half(value.v[i]);
      std::memcpy(to + 2 * i, &half, 2);
    }
    return;
  case F::R8G8B8A8_UNORM:
  case F::B8G8R8A8_UNORM:
    for (uint32_t i = 0; i < 4; ++i)
      to[i] = Byte(value.v[i]);
    return;
  default:
    return;  // zeros
  }
}

// The value as a shader that fetches by itself decodes it (vfetchBound in shader_common.h): 'type' is a D3DDECLTYPE.
void WriteFetched(uint32_t *to, uint32_t type, const Vec4 &value) {
  const auto floats = [&](uint32_t count) {
    for (uint32_t i = 0; i < count; ++i)
      to[i] = std::bit_cast<uint32_t>(value.v[i]);
  };
  switch (type & 0x3Fu) {
  case 57: floats(3); return;
  case 38: floats(4); return;
  case 37: floats(2); return;
  case 36: floats(1); return;
  case 31:
    to[0] = Half(value.v[0]) | uint32_t(Half(value.v[1])) << 16;
    return;
  case 32:
    to[0] = Half(value.v[0]) | uint32_t(Half(value.v[1])) << 16;
    to[1] = Half(value.v[2]) | uint32_t(Half(value.v[3])) << 16;
    return;
  case 6:
    to[0] = Byte(value.v[0]) | uint32_t(Byte(value.v[1])) << 8 | uint32_t(Byte(value.v[2])) << 16 |
            uint32_t(Byte(value.v[3])) << 24;
    return;
  default:
    floats(4);
  }
}

// --- what is found ----------------------------------------------------------------------------------------------------

enum Status : uint8_t { kNotYet, kDrawn, kNotMade, kEndedProcess, kLostDevice, kNoAnswer, kStatuses };
constexpr const char *kStatusNames[kStatuses] = {"not reached",     "drawn", "NOT MADE", "ENDED THE PROCESS",
                                                 "LOST THE DEVICE", "NO ANSWER"};

struct Result {
  uint64_t hash;
  float make_ms;
  uint8_t status;
  uint8_t seed;
  uint8_t pad[2];
  Averages tile;
};
static_assert(sizeof(Result) == 80);

// What outlives a process the driver ends: a file mapped in memory.
struct Progress {
  uint32_t magic;
  uint32_t opening;      // starts in a row that never got to a pipeline
  uint32_t count;
  uint32_t next;         // the first one not tried
  uint32_t first, last;  // being tried
  uint32_t one_by_one;   // up to this one
  uint32_t why;          // how the last start ended, where it knew (a Status)
  uint32_t starts;
  uint32_t finished;
  uint64_t list;         // of these pipelines
  char what[64];         // tried by this version, with these settings
};
constexpr uint32_t kProgressMagic = 0x3354474Du;
constexpr uint32_t kMost = kTiles;

// gpu_test_reference.bin (tools/android/gpu_test/reference.py, from the PC's drivers' gpu_test_seeds_*.bin)
struct ReferenceHeader {
  uint32_t magic, count;
  float picture_ms, processor_ms;  // of a PC, to tell a phone's speed by
  char gpus[112];
};
constexpr uint32_t kReferenceMagic = 0x3352474Du;
enum : uint8_t { kUnstable = 1, kSpeed = 2 };  // flags: right drivers differ in it; one of PictureMs's
struct ReferenceTile {
  uint64_t hash;
  uint8_t seed, flags;
  uint8_t pad[6];
  Averages tile;
};
static_assert(sizeof(ReferenceTile) == 80 && sizeof(ReferenceHeader) == 128);

Progress *g_progress = nullptr;

Result *Results() { return reinterpret_cast<Result *>(g_progress + 1); }

std::string Version() {
#if defined(__ANDROID__)
  return fmt::format("{} android {}", MK9_LAUTA_VERSION, MK9_ANDROID_BUILD);
#else
  return MK9_LAUTA_VERSION;
#endif
}

fs::path LogFile(const std::string &name) { return mk9::platform::ExeDir() / "logs" / name; }

void OpenProgress() {
  constexpr size_t kSize = sizeof(Progress) + kMost * sizeof(Result);
#if defined(__ANDROID__)
  const std::string path = LogFile("gpu_test.progress").string();
  const int file = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
  if (file >= 0) {
    void *at = ftruncate(file, off_t(kSize)) == 0 ? mmap(nullptr, kSize, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0) : MAP_FAILED;
    close(file);
    if (at != MAP_FAILED)
      g_progress = static_cast<Progress *>(at);
  }
  if (!g_progress)
    RGPU_WARN("[gpu test] {} cannot be shared: a driver that ends the process ends the test", path);
#endif
  if (!g_progress)
    g_progress = static_cast<Progress *>(std::calloc(1, kSize));
  const std::string what = fmt::format("{} {}", Version(), mk9::start_guard::Way()).substr(0, sizeof(Progress::what) - 1);
  if (g_progress->magic != kProgressMagic || g_progress->finished || what != g_progress->what) {
    std::memset(static_cast<void *>(g_progress), 0, kSize);
    g_progress->magic = kProgressMagic;
    what.copy(g_progress->what, sizeof(Progress::what) - 1);
  }
}

// This process ends, and the test goes on in another (StartActivity opens it).
[[noreturn]] void GoOnInAnother(Status why) {
  g_progress->why = why;
  rex::FlushLogging();
  std::_Exit(1);
}

[[noreturn]] void End(int code) {
  rex::FlushLogging();
  mk9::start_guard::EndedWell();
  std::_Exit(code);
}

// A driver that never answers: seen from another thread.
std::atomic<int64_t> g_beat{0};
int64_t NowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count(); }
void Beat() { g_beat.store(NowMs(), std::memory_order_relaxed); }

void Watch() {
  Beat();
  std::thread([] {
    for (;;) {
      std::this_thread::sleep_for(std::chrono::seconds(1));
      if (mk9::background::Away())
        Beat();
      if (NowMs() - g_beat.load(std::memory_order_relaxed) < kNoAnswerMs)
        continue;
      std::string path;
      bool written = false;
#if defined(_WIN32) || defined(__ANDROID__)
      written = mk9::crash_log::WriteHangDump(&path);
#endif
      RGPU_ERROR("[gpu test] the driver has not answered for {} s at pipeline {}{}{}", kNoAnswerMs / 1000, g_progress->first,
                 written ? "; every thread's stack in " : "", path);
      GoOnInAnother(kNoAnswer);
    }
  }).detach();
}

// --- the drawing ------------------------------------------------------------------------------------------------------

// SharedConstants (draw.cpp) by the bytes the shaders read (shader_common.h).
struct Shared {
  uint32_t words[kSharedConstantsUboBytes / 4] = {};
  void U(uint32_t byte, uint32_t value) { words[byte / 4] = value; }
  void F(uint32_t byte, float value) { words[byte / 4] = std::bit_cast<uint32_t>(value); }
};

struct Kit {
  std::unique_ptr<plume::RenderTexture> color, depth;
  std::unique_ptr<plume::RenderTextureView> color_view;
  std::unique_ptr<plume::RenderFramebuffer> both, color_alone, depth_alone;
  std::unique_ptr<plume::RenderBuffer> readback;
  plume::RenderTextureLayout color_layout = plume::RenderTextureLayout::UNKNOWN;
  uint32_t color_slot = 0;
  std::vector<std::unique_ptr<plume::RenderTexture>> textures;
  std::vector<std::unique_ptr<plume::RenderTextureView>> views;
  std::unique_ptr<plume::RenderSampler> sampler;
  uint32_t flat[16] = {}, volume = 0, cube = 0;
  static constexpr uint32_t kSamplerSlot = kFirstDynamicSamplerSlot;
};
Kit g_kit;

constexpr uint32_t kFlatSize = 32, kSmallSize = 8;

// Soft shapes, another for each texture, and never quite 0 or 1.
void Texel(uint8_t *to, uint32_t which, float u, float v, float w) {
  const float a = 6.2831853f;
  const auto wave = [&](float x, float y, float phase) { return 0.5f + 0.42f * std::sin(a * (x * u + y * v + w) + phase); };
  const float n = float(which);
  to[0] = Byte(wave(1.0f, 0.0f, 0.7f * n));
  to[1] = Byte(wave(0.0f, 1.0f, 1.1f * n + 1.0f));
  to[2] = Byte(wave(1.0f, 1.0f, 0.4f * n + 2.0f));
  to[3] = Byte(0.55f + 0.4f * (wave(1.0f, -1.0f, 0.9f * n) - 0.5f));
}

bool MakeTexture(VideoState &s, uint32_t which, plume::RenderTextureViewDimension kind, uint32_t &slot) {
  using Kind = plume::RenderTextureViewDimension;
  const uint32_t size = kind == Kind::TEXTURE_2D ? kFlatSize : kSmallSize;
  const uint32_t slices = kind == Kind::TEXTURE_CUBE ? 6 : 1, depth = kind == Kind::TEXTURE_3D ? kSmallSize : 1;
  plume::RenderTextureDesc desc =
      kind == Kind::TEXTURE_3D ? plume::RenderTextureDesc::Texture3D(size, size, size, 1, kColor)
      : kind == Kind::TEXTURE_CUBE
          ? plume::RenderTextureDesc::Texture(plume::RenderTextureDimension::TEXTURE_2D, size, size, 1, 1, 6, kColor,
                                              plume::RenderTextureFlag::CUBE)
          : plume::RenderTextureDesc::Texture2D(size, size, 1, kColor);
  auto texture = s.device->createTexture(desc);
  if (!texture)
    return false;
  const uint32_t row = (size * 4 + 255u) & ~255u;
  UploadAllocation staging = Video::UploadsLocked().Allocate(uint64_t(row) * size * depth * slices, 512);
  if (!staging)
    return false;
  auto *bytes = static_cast<uint8_t *>(staging.cpu);
  for (uint32_t layer = 0; layer < depth * slices; ++layer) {
    for (uint32_t y = 0; y < size; ++y) {
      for (uint32_t x = 0; x < size; ++x)
        Texel(bytes + (size_t(layer) * size + y) * row + x * 4, which, (float(x) + 0.5f) / float(size),
              (float(y) + 0.5f) / float(size), float(layer) / float(depth * slices));
    }
  }
  plume::RenderCommandList *cmd = s.command_list;
  cmd->barriers(plume::RenderBarrierStage::COPY,
                plume::RenderTextureBarrier(texture.get(), plume::RenderTextureLayout::COPY_DEST));
  for (uint32_t slice = 0; slice < slices; ++slice) {
    cmd->copyTextureRegion(plume::RenderTextureCopyLocation::Subresource(texture.get(), 0, slice),
                           plume::RenderTextureCopyLocation::PlacedFootprint(
                               staging.ref.ref, kColor, size, size, depth, row / 4,
                               staging.ref.offset + uint64_t(slice) * row * size));
  }
  cmd->barriers(plume::RenderBarrierStage::GRAPHICS,
                plume::RenderTextureBarrier(texture.get(), plume::RenderTextureLayout::SHADER_READ));
  auto view = texture->createTextureView(kind == Kind::TEXTURE_3D     ? plume::RenderTextureViewDesc::Texture3D(kColor)
                                         : kind == Kind::TEXTURE_CUBE ? plume::RenderTextureViewDesc::TextureCube(kColor)
                                                                      : plume::RenderTextureViewDesc::Texture2D(kColor));
  slot = Video::AllocateTextureSlotLocked();
  if (!view || slot == kInvalidDescriptor)
    return false;
  Video::SetTextureSlotLocked(slot, texture.get(), view.get());
  g_kit.textures.push_back(std::move(texture));
  g_kit.views.push_back(std::move(view));
  return true;
}

bool MakeKit(VideoState &s) {
  Kit &k = g_kit;
  k.color = s.device->createTexture(plume::RenderTextureDesc::ColorTarget(kWidth, kHeight, kColor));
  k.depth = s.device->createTexture(plume::RenderTextureDesc::DepthTarget(kWidth, kHeight, kDepth));
  k.readback = s.device->createBuffer(plume::RenderBufferDesc::ReadbackBuffer(uint64_t(kWidth) * kHeight * 4));
  if (!k.color || !k.depth || !k.readback)
    return false;
  const plume::RenderTexture *attachment = k.color.get();
  k.both = s.device->createFramebuffer(plume::RenderFramebufferDesc(&attachment, 1, k.depth.get()));
  k.color_alone = s.device->createFramebuffer(plume::RenderFramebufferDesc(&attachment, 1));
  k.depth_alone = s.device->createFramebuffer(plume::RenderFramebufferDesc(nullptr, 0, k.depth.get()));
  k.color_view = k.color->createTextureView(plume::RenderTextureViewDesc::Texture2D(kColor));
  k.color_slot = Video::AllocateTextureSlotLocked();
  if (!k.both || !k.color_alone || !k.depth_alone || !k.color_view || k.color_slot == kInvalidDescriptor)
    return false;
  Video::SetTextureSlotLocked(k.color_slot, k.color.get(), k.color_view.get());
  plume::RenderSamplerDesc sampler;
  sampler.minFilter = sampler.magFilter = plume::RenderFilter::LINEAR;
  sampler.mipmapMode = plume::RenderMipmapMode::NEAREST;
  sampler.maxAnisotropy = 1;
  k.sampler = s.device->createSampler(sampler);
  if (!k.sampler)
    return false;
  Video::SetSamplerSlotLocked(Kit::kSamplerSlot, k.sampler.get());
  using Kind = plume::RenderTextureViewDimension;
  for (uint32_t i = 0; i < 16; ++i) {
    if (!MakeTexture(s, i, Kind::TEXTURE_2D, k.flat[i]))
      return false;
  }
  return MakeTexture(s, 16, Kind::TEXTURE_3D, k.volume) && MakeTexture(s, 17, Kind::TEXTURE_CUBE, k.cube);
}

plume::RenderRect TileRect(uint32_t tile) {
  const int32_t x = int32_t(tile % kColumns * kTile), y = int32_t(tile / kColumns * kTile);
  return plume::RenderRect(x, y, x + int32_t(kTile), y + int32_t(kTile));
}

const plume::RenderFramebuffer *FramebufferOf(const PipelineKey &key) {
  return !key.color_count ? g_kit.depth_alone.get()
         : key.depth_format == plume::RenderFormat::UNKNOWN ? g_kit.color_alone.get()
                                                            : g_kit.both.get();
}

constexpr uint32_t kNone[8] = {};

// Whether the picture has what the pipeline draws to.
bool Fits(const PipelineKey &key) {
  if (key.samples != 1 || key.color_count > 1 || key.rectangle_list || key.point_sprite || key.per_instance_streams)
    return false;
  if (key.color_count && key.color_formats[0] != kColor)
    return false;
  for (const void *shader : {key.vertex_shader, key.pixel_shader}) {
    // (one that writes memory needs the game's)
    for (const uint32_t registers : shader ? static_cast<const ShaderCacheEntry *>(shader)->memExportConstants : kNone) {
      if (registers)
        return false;
    }
  }
  return key.depth_format == kDepth || (key.color_count && key.depth_format == plume::RenderFormat::UNKNOWN);
}

// The depth and the stencil a pipeline's own tests let pass.
void PassingDepth(const PipelineKey &key, float &depth, uint32_t &stencil) {
  const uint32_t control = key.depth_control, ref = key.stencil_ref_mask & 0xFFu;
  const uint32_t test = (control >> 4) & 7u;
  depth = test == 1 || test == 3 ? 1.0f : test == 2 ? 0.5f : 0.0f;  // less, less or equal; equal; greater...
  static constexpr uint32_t kSame = 0x100u, kOther = 0x200u;
  static constexpr uint32_t kStencil[8] = {0, 0xFF, kSame, kSame, 0, kOther, kSame, 0};
  const uint32_t want = (control & 1u) ? kStencil[(control >> 8) & 7u] : 0u;
  stencil = want == kSame ? ref : want == kOther ? ~ref & 0xFFu : want;
}

// What the draws of a submission share.
struct Batch {
  std::map<std::pair<uint32_t, bool>, UploadAllocation> constants;  // by seed and stage
  UploadAllocation zeros;
};

UploadAllocation Constants(Batch &batch, const ShaderCacheEntry *entry, uint32_t seed, bool pixel) {
  const bool own = entry && entry->literalCount;
  auto &shared = batch.constants[{seed, pixel}];
  if (!own && shared)
    return shared;
  static float registers[257][4];
  if (pixel)
    PixelConstants(registers, seed);
  else
    VertexConstants(registers, seed);
  if (own) {
    for (uint32_t i = 0; i < entry->literalCount; ++i) {
      const ShaderLiteral &l = g_shaderLiterals[entry->literalOffset + i];
      if (l.reg < 256)
        std::memcpy(registers[l.reg], l.value, sizeof(l.value));
    }
  }
  static_assert(sizeof(registers) == kFloatConstantsUboBytes);
  const UploadAllocation made = Video::UploadsLocked().Upload(registers, sizeof(registers), 256);
  if (!own)
    shared = made;
  return made;
}

bool Draw(VideoState &s, Batch &batch, const ListedPipeline &p, const plume::RenderPipeline *pipeline, uint32_t seed,
          const plume::RenderRect &where) {
  const auto *vs = static_cast<const ShaderCacheEntry *>(p.key.vertex_shader);
  const auto *ps = static_cast<const ShaderCacheEntry *>(p.key.pixel_shader);
  const bool strip = p.key.topology == plume::RenderPrimitiveTopology::TRIANGLE_STRIP;
  UploadRing &ring = Video::UploadsLocked();

  Shared shared;
  const uint32_t textures = vs->textureFetchMask | (ps ? ps->textureFetchMask : 0u);
  uint32_t slots[3][32], samplers[32];
  for (uint32_t r = 0; r < 32; ++r) {
    const bool read = (textures >> r) & 1u;
    slots[0][r] = read ? g_kit.flat[r & 15u] : kNullTextureSlot;
    slots[1][r] = read ? g_kit.volume : kNullTexture3DSlot;
    slots[2][r] = read ? g_kit.cube : kNullTextureCubeSlot;
    samplers[r] = read ? Kit::kSamplerSlot : kLinearClampSamplerSlot;
  }
  plume::RenderDescriptorSet *own_set = nullptr;
  if (draw_sets::PerDraw() && !(own_set = draw_sets::ForDraw(textures, slots, samplers)))
    return false;
  std::memcpy(shared.words, slots, sizeof(slots));
  std::memcpy(shared.words + 96, samplers, sizeof(samplers));
  static constexpr uint32_t kBooleans[4] = {0u, ~0u, 0x55555555u, 0xAAAAAAAAu};
  for (uint32_t i = 0; i < 8; ++i)
    shared.U(512 + 4 * i, kBooleans[(seed >> 1) & 3u]);
  shared.F(552, 0.0f);
  shared.U(556, 7);  // no alpha test
  shared.F(1328, float(where.right - where.left));
  shared.F(1332, float(where.bottom - where.top));
  shared.F(1336, 1.0f);
  shared.F(1340, FLT_MAX);
  shared.F(1344, float(where.left));
  shared.F(1348, float(where.top));
  // the depth the other way round, as the game's fights have it: 1 near, 0 far
  const bool ranged = draw_sets::DepthRangeInShaders();
  shared.F(1352, ranged ? -1.0f : 1.0f);
  shared.F(1356, ranged ? 1.0f : 0.0f);

  // the vertices: the streams of the layout...
  plume::RenderCommandList *cmd = s.command_list;
  UploadAllocation streams[kMaxVertexStreams];
  for (uint32_t i = 0; i < kMaxVertexStreams; ++i) {
    const HostVertexStream &stream = p.layout->streams[i];
    if (!stream.used)
      continue;
    streams[i] = ring.Allocate(std::max<uint64_t>(uint64_t(kVertices) * stream.host_stride, 16), 16);
    if (!streams[i])
      return false;
    std::memset(streams[i].cpu, 0, size_t(kVertices) * stream.host_stride);
    for (const plume::RenderInputElement &e : p.layout->input_elements) {
      if (e.slotIndex != i)
        continue;
      for (uint32_t v = 0; v < kVertices; ++v)
        WriteHost(static_cast<uint8_t *>(streams[i].cpu) + size_t(v) * stream.host_stride + e.alignedByteOffset, e.format,
                  VertexValue(UsageOf(e.semanticName), e.semanticIndex, v, seed, strip));
    }
  }
  // ... and what the shader fetches by itself: 64 vertices of 64 words, an input every four words. The same again before
  // and after: some shaders work out an index, which with made-up values may be a few vertices off.
  UploadAllocation fetch;
  bool bound = false;
  for (uint32_t i = 0; i < std::min<uint32_t>(vs->vertexInputCount, kMaxBoundFetches); ++i)
    bound |= (g_shaderVertexInputs[vs->vertexInputOffset + i].flags & kVertexInputBoundFetch) != 0;
  if (bound || vs->vertexFetchMemoryMask) {
    constexpr uint32_t kFetched = 64, kWords = 64;
    constexpr uint32_t kBytes = kFetched * kWords * 4;
    fetch = ring.Allocate(3 * kBytes, 256);
    if (!fetch)
      return false;
    auto *words = reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(fetch.cpu) + kBytes);
    for (uint32_t v = 0; v < kFetched; ++v) {
      for (uint32_t w = 0; w < kWords; ++w)
        words[v * kWords + w] = std::bit_cast<uint32_t>(Noise(v, w, 400 + seed));
    }
    for (uint32_t i = 0; i < std::min<uint32_t>(vs->vertexInputCount, kMaxBoundFetches); ++i) {
      const ShaderVertexInput &input = g_shaderVertexInputs[vs->vertexInputOffset + i];
      if (!(input.flags & kVertexInputBoundFetch))
        continue;
      const uint32_t type = p.key.bound_types[i] ? p.key.bound_types[i] - 1 : 0x2A23B9u;
      shared.U(1056 + 16 * i, 64);
      shared.U(1060 + 16 * i, 4 * i);
      shared.U(1064 + 16 * i, kWords);
      shared.U(1068 + 16 * i, type & 0x3FFFFFu);
      for (uint32_t v = 0; v < kFetched; ++v)
        WriteFetched(words + v * kWords + 4 * i, type, VertexValue(input.usage, input.usageIndex, v % kVertices, seed, strip));
    }
    std::memcpy(words - kFetched * kWords, words, kBytes);
    std::memcpy(words + kFetched * kWords, words, kBytes);
    for (uint32_t i = 0; i < 96; ++i)
      shared.U(576 + 4 * i, uint32_t(fetch.ref.offset) + kBytes);  // from the chunk's start, as they are (no byte swap)
    if (!draw_sets::FetchesFromBuffer()) {
      const uint64_t base = fetch.gpu_address - fetch.ref.offset;
      shared.U(560, uint32_t(base));
      shared.U(564, uint32_t(base >> 32));
    }
    shared.U(972, uint32_t(std::min<uint64_t>(fetch.chunk_size, 0xFFFFFFF0ull)));
  }

  const UploadAllocation vs_constants = Constants(batch, vs, seed, false), ps_constants = Constants(batch, ps, seed, true);
  const UploadAllocation shared_constants = ring.Upload(shared.words, sizeof(shared.words), 256);
  if (!batch.zeros) {
    batch.zeros = ring.Allocate(kZeroStreamSize, 16);
    if (batch.zeros)
      std::memset(batch.zeros.cpu, 0, kZeroStreamSize);
  }
  if (!vs_constants || !ps_constants || !shared_constants || !batch.zeros)
    return false;

  cmd->setGraphicsPipelineLayout(s.draw_layout.get());
  cmd->setGraphicsDescriptorSet(own_set ? own_set : s.draw_table_set.get(), kDrawTableSet);
  cmd->setPipeline(pipeline);
  if (!banjo::renut_gpu::PushPointOnly()) {
    const DrawPushConstants push{vs_constants.gpu_address, ps_constants.gpu_address, shared_constants.gpu_address};
    cmd->setGraphicsPushConstants(0, &push, 0, sizeof(push));
  }
  plume::RenderDescriptorSet *shared_set = shared_constants.shared_constants_set;
  if (fetch && fetch.ref.ref != shared_constants.ref.ref && draw_sets::FetchesFromBuffer())
    shared_set = ring.SharedConstantsSet(shared_constants.ref.ref, fetch.ref.ref);
  if (!shared_set)
    return false;
  const uint32_t offsets[3] = {uint32_t(vs_constants.ref.offset), uint32_t(ps_constants.ref.offset),
                               uint32_t(shared_constants.ref.offset)};
  cmd->setGraphicsDescriptorSetDynamic(vs_constants.vertex_constants_set, ConstantsSet(kVertexConstantsSet), &offsets[0], 1);
  cmd->setGraphicsDescriptorSetDynamic(ps_constants.pixel_constants_set, ConstantsSet(kPixelConstantsSet), &offsets[1], 1);
  cmd->setGraphicsDescriptorSetDynamic(shared_set, ConstantsSet(kSharedConstantsSet), &offsets[2], 1);
  for (uint32_t i = 0; i < kMaxVertexStreams; ++i) {
    if (!streams[i])
      continue;
    const plume::RenderVertexBufferView view(streams[i].ref, kVertices * p.layout->streams[i].host_stride);
    const plume::RenderInputSlot slot(i, p.layout->streams[i].host_stride);
    cmd->setVertexBuffers(i, &view, 1, &slot);
  }
  const uint32_t zero = VulkanZeroStreamSlot(*p.layout);
  const plume::RenderVertexBufferView zero_view(batch.zeros.ref, kZeroStreamSize);
  const plume::RenderInputSlot zero_slot(zero, 0);
  cmd->setVertexBuffers(zero, &zero_view, 1, &zero_slot);

  cmd->setViewports(plume::RenderViewport(float(where.left), float(where.top), float(where.right - where.left),
                                          float(where.bottom - where.top), ranged ? 0.0f : 1.0f, ranged ? 1.0f : 0.0f));
  cmd->setScissors(where);
  if (strip) {
    cmd->drawInstanced(4, 1, 0, 0);
    cmd->drawInstanced(4, 1, 4, 0);
  } else {
    cmd->drawInstanced(Quad(seed) ? 12u : kVertices, 1, 0, 0);
  }
  return true;
}

void Attach(plume::RenderCommandList *cmd) {
  const plume::RenderTextureBarrier barriers[] = {
      plume::RenderTextureBarrier(g_kit.color.get(), plume::RenderTextureLayout::COLOR_WRITE),
      plume::RenderTextureBarrier(g_kit.depth.get(), plume::RenderTextureLayout::DEPTH_WRITE)};
  cmd->barriers(plume::RenderBarrierStage::GRAPHICS, barriers, 2);
  g_kit.color_layout = plume::RenderTextureLayout::COLOR_WRITE;
}

void ClearAll(plume::RenderCommandList *cmd) {
  cmd->setFramebuffer(g_kit.both.get());
  cmd->setViewports(plume::RenderViewport(0.0f, 0.0f, float(kWidth), float(kHeight)));
  cmd->setScissors(plume::RenderRect(0, 0, int32_t(kWidth), int32_t(kHeight)));
  cmd->clearColor(0, plume::RenderColor(kBackground[0], kBackground[1], kBackground[2], kBackground[3]));
  cmd->clearDepthStencil(true, true, 0.0f, 0);
}

struct Case {
  uint32_t index;  // of the list
  uint32_t tile;
  uint32_t seed;
};

// Draws them and waits for the GPU; read: the whole picture is in the readback buffer then. False: the device is lost.
bool DrawBatch(VideoState &s, const std::vector<ListedPipeline> &list, const std::vector<Case> &cases,
               const std::vector<const plume::RenderPipeline *> &pipelines, bool clear, bool read = true) {
  Video::EnsureCommandListLocked();
  Batch batch;
  plume::RenderCommandList *cmd = s.command_list;
  Attach(cmd);
  if (clear)
    ClearAll(cmd);
  const plume::RenderFramebuffer *bound = clear ? g_kit.both.get() : nullptr;
  for (size_t i = 0; i < cases.size(); ++i) {
    if (!pipelines[i])
      continue;
    const ListedPipeline &p = list[cases[i].index];
    const plume::RenderRect where = TileRect(cases[i].tile);
    const plume::RenderFramebuffer *framebuffer = FramebufferOf(p.key);
    if (framebuffer != bound)
      cmd->setFramebuffer(framebuffer);
    bound = framebuffer;
    if (p.key.depth_format != plume::RenderFormat::UNKNOWN) {
      float depth;
      uint32_t stencil;
      PassingDepth(p.key, depth, stencil);
      if (depth != 0.0f || stencil != 0) {
        cmd->setViewports(plume::RenderViewport(0.0f, 0.0f, float(kWidth), float(kHeight)));
        cmd->setScissors(where);
        cmd->clearDepthStencil(true, true, depth, stencil, &where, 1);
      }
    }
    Draw(s, batch, p, pipelines[i], cases[i].seed, where);
  }
  cmd->setFramebuffer(nullptr);
  if (!read) {
    detail::SubmitAndWaitLocked(s);
    return !DeviceLost(s.device.get());
  }
  cmd->barriers(plume::RenderBarrierStage::COPY,
                plume::RenderTextureBarrier(g_kit.color.get(), plume::RenderTextureLayout::COPY_SOURCE));
  g_kit.color_layout = plume::RenderTextureLayout::COPY_SOURCE;
  cmd->copyTextureRegion(
      plume::RenderTextureCopyLocation::PlacedFootprint(g_kit.readback.get(), kColor, kWidth, kHeight, 1, kWidth),
      plume::RenderTextureCopyLocation::Subresource(g_kit.color.get()));
  detail::SubmitAndWaitLocked(s);
  return !DeviceLost(s.device.get());
}

// The averages of a tile's parts, and how much of it was drawn on.
Averages ReadTile(const uint8_t *picture, uint32_t tile, uint32_t *drawn = nullptr) {
  const plume::RenderRect r = TileRect(tile);
  Averages out{};
  uint32_t touched = 0;
  constexpr uint32_t kPart = kTile / kCells;
  for (uint32_t cy = 0; cy < kCells; ++cy) {
    for (uint32_t cx = 0; cx < kCells; ++cx) {
      uint32_t sum[4] = {};
      for (uint32_t y = 0; y < kPart; ++y) {
        for (uint32_t x = 0; x < kPart; ++x) {
          const uint8_t *texel = picture + ((size_t(r.top) + cy * kPart + y) * kWidth + size_t(r.left) + cx * kPart + x) * 4;
          bool other = false;
          for (uint32_t c = 0; c < 4; ++c) {
            sum[c] += texel[c];
            other |= std::abs(int(texel[c]) - int(Byte(kBackground[c]))) > 2;
          }
          touched += other ? 1 : 0;
        }
      }
      for (uint32_t c = 0; c < 4; ++c)
        out[(cy * kCells + cx) * 4 + c] = uint8_t((sum[c] + kPart * kPart / 2) / (kPart * kPart));
    }
  }
  if (drawn)
    *drawn = touched;
  return out;
}

int Difference(const Averages &a, const Averages &b) {
  int most = 0;
  for (size_t i = 0; i < a.size(); ++i)
    most = std::max(most, std::abs(int(a[i]) - int(b[i])));
  return most;
}

double Ms(Clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); }

// The window the renderer finds by itself (native_window.cpp). On Windows not SDL's: the SDK's library has its own copy
// of SDL, and a second one cannot make windows.
bool OpenWindow() {
#if defined(_WIN32)
  WNDCLASSW type{};
  type.lpfnWndProc = DefWindowProcW;
  type.hInstance = GetModuleHandleW(nullptr);
  type.lpszClassName = L"mk9_gpu_test";
  RegisterClassW(&type);
  RECT area{0, 0, 1280, 720};
  AdjustWindowRect(&area, WS_OVERLAPPEDWINDOW, FALSE);
  const HWND window = CreateWindowExW(0, type.lpszClassName, L"mk9-lauta", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                      area.right - area.left, area.bottom - area.top, nullptr, nullptr, type.hInstance,
                                      nullptr);
  if (!window) {
    RGPU_ERROR("[gpu test] no window: error {}", GetLastError());
    return false;
  }
  ShowWindow(window, SW_SHOWNOACTIVATE);
  return true;
#else
#if defined(__ANDROID__)
  constexpr SDL_WindowFlags kFlags = SDL_WINDOW_FULLSCREEN;
#else
  constexpr SDL_WindowFlags kFlags = 0;
#endif
  SDL_InitSubSystem(SDL_INIT_VIDEO);
  if (!SDL_CreateWindow("mk9-lauta", 1280, 720, kFlags)) {
    RGPU_ERROR("[gpu test] no window: {}", SDL_GetError());
    return false;
  }
  SDL_DisableScreenSaver();
  return true;
#endif
}

void PumpEvents() {
#if defined(_WIN32)
  for (MSG message; PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&message);
#else
  SDL_PumpEvents();
#endif
}

// The picture so far on the screen, and the window's events.
void Show() {
  PumpEvents();
  PresentImage image;
  image.texture = g_kit.color.get();
  image.layout = &g_kit.color_layout;
  image.descriptor = g_kit.color_slot;
  image.width = kWidth;
  image.height = kHeight;
  Video::Present(&image);
}

// How long this GPU takes for a picture of 1280 x 720 with every pixel drawn once, by the materials the game draws most with
// (each in a part of it): the difference of ten and two of them, at full work.
float PictureMs(VideoState &s, const std::vector<ListedPipeline> &list, const std::vector<Case> &cases) {
  constexpr uint32_t kAcross = 6, kDown = kSpeedPipelines / kAcross;
  std::lock_guard lock(s.mutex);
  std::vector<std::unique_ptr<plume::RenderPipeline>> pipelines;
  for (const Case &c : cases)
    pipelines.push_back(MakePipelineLocked(list[c.index].key, *list[c.index].layout));
  const auto pictures = [&](uint32_t count) {
    Video::EnsureCommandListLocked();
    Batch batch;
    Attach(s.command_list);
    for (uint32_t picture = 0; picture < count; ++picture) {
      ClearAll(s.command_list);
      for (uint32_t i = 0; i < cases.size(); ++i) {
        const uint32_t x = i % kAcross, y = i / kAcross;
        const plume::RenderRect where(int32_t(x * kWidth / kAcross), int32_t(y * kHeight / kDown),
                                      int32_t((x + 1) * kWidth / kAcross), int32_t((y + 1) * kHeight / kDown));
        if (pipelines[i])
          Draw(s, batch, list[cases[i].index], pipelines[i].get(), cases[i].seed, where);
      }
      s.command_list->setFramebuffer(nullptr);
    }
    const auto before = Clock::now();
    detail::SubmitAndWaitLocked(s);
    const double ms = Ms(Clock::now() - before);
    detail::SubmitAndAdvance(s, nullptr, nullptr);  // (the slot's memory starts over)
    Beat();
    return ms;
  };
  double few = 1e9, many = 1e9;
  const auto until = Clock::now() + std::chrono::milliseconds(1500);
  for (uint32_t round = 0; round < 4 || (round < 60 && Clock::now() < until); ++round) {
    few = std::min(few, pictures(2));
    many = std::min(many, pictures(10));
    if (DeviceLost(s.device.get()))
      return 0.0f;
  }
  return float(std::max(0.0, many - few) / 8.0);
}

// How long a thread takes for some of what the recompiled game is made of: words with their bytes reversed from all over a
// few MB, floats, branches that depend on them.
float ProcessorMs() {
  constexpr uint32_t kWords = 1u << 20;
  std::vector<uint32_t> memory(kWords);
  uint32_t state = 1;
  for (uint32_t &word : memory)
    word = state = state * 1664525u + 1013904223u;
  const auto reversed = [](uint32_t w) { return w << 24 | (w & 0xFF00u) << 8 | ((w >> 8) & 0xFF00u) | w >> 24; };
  double best = 1e9;
  float sum = 0.0f;
  for (uint32_t round = 0; round < 24; ++round) {
    const auto before = Clock::now();
    uint32_t at = round;
    for (uint32_t i = 0; i < kWords; ++i) {
      const uint32_t word = reversed(memory[at & (kWords - 1)]);
      const float value = std::bit_cast<float>((word & 0x007FFFFFu) | 0x3F800000u);
      sum = sum * 0.5f + value * 1.25f;
      if (word & 0x100u)
        state += word;
      else
        state ^= at;
      at = at * 5u + (word & 0xFFFu) + 1u;
      memory[(at >> 9) & (kWords - 1)] = reversed(state);
    }
    best = std::min(best, Ms(Clock::now() - before));
  }
  return sum > 1e30f ? 0.0f : float(best);
}

std::string Stamp() {
  const std::tm t = mk9::platform::LocalTime(std::time(nullptr));
  char text[32];
  std::strftime(text, sizeof(text), "%Y%m%d_%H%M%S", &t);
  return text;
}

// This GPU's tiles above, the reference's below.
void WritePicture(const fs::path &path, const std::vector<Result> &results,
                  const std::unordered_map<uint64_t, const ReferenceTile *> &reference) {
  constexpr uint32_t kCell = kTile / kCells;
  const uint32_t rows = (uint32_t(results.size()) + kColumns - 1) / kColumns;
  const uint32_t width = kColumns * kTile, height = rows * kTile * 2 + 8;
  std::vector<uint8_t> picture(size_t(width) * height * 3, 0);
  const auto put = [&](const Averages &tile, uint32_t index, uint32_t top) {
    for (uint32_t y = 0; y < kTile; ++y) {
      for (uint32_t x = 0; x < kTile; ++x)
        std::memcpy(&picture[((size_t(top) + index / kColumns * kTile + y) * width + index % kColumns * kTile + x) * 3],
                    &tile[(y / kCell * kCells + x / kCell) * 4], 3);
    }
  };
  for (uint32_t i = 0; i < results.size(); ++i) {
    put(results[i].tile, i, 0);
    if (const auto it = reference.find(results[i].hash); it != reference.end())
      put(it->second->tile, i, rows * kTile + 8);
  }
  size_t size = 0;
  void *png = tdefl_write_image_to_png_file_in_memory(picture.data(), int(width), int(height), 3, &size);
  if (png)
    std::ofstream(path, std::ios::binary).write(static_cast<const char *>(png), std::streamsize(size));
  mz_free(png);
}

std::vector<char> ReferenceFile() {
#if defined(__ANDROID__)
  if (std::vector<char> packaged = mk9::platform::PackagedFile("gpu_test_reference.bin"); !packaged.empty())
    return packaged;
#endif
  std::ifstream in(mk9::platform::ExeDir() / "gpu_test_reference.bin", std::ios::binary);
  return std::vector<char>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void Tell(const std::string &text) {
#if defined(__ANDROID__)
  if (REXCVAR_GET(mk9_gpu_test) != "auto")
    SDL_ShowAndroidToast(text.c_str(), 1, -1, 0, 0);
#else
  (void)text;
#endif
}

// The report is written: whoever sends it is asked where to.
[[noreturn]] void Finish(const std::string &report, const std::string &stamp) {
  const fs::path path = LogFile("gpu_test_" + stamp + ".txt");
  std::ofstream(path) << report;
  g_progress->finished = 1;
  RGPU_INFO("[gpu test] done: {}", path.string());
#if defined(__ANDROID__)
  // Android's own log too: a phone farm's page shows that one
  size_t from = 0;
  for (int line = 0; line < 400 && from < report.size(); ++line) {
    const size_t to = std::min(report.find('\n', from), report.size());
    __android_log_print(ANDROID_LOG_INFO, "mk9-gpu-test", "%s", report.substr(from, to - from).c_str());
    from = to + 1;
  }
  if (REXCVAR_GET(mk9_gpu_test) != "auto" && mk9::platform::ShareLogs())
    std::this_thread::sleep_for(std::chrono::seconds(2));  // (its menu is of another process)
#endif
  End(0);
}

std::string Machine() {
#if defined(__ANDROID__)
  return mk9::hardware::PhoneName();
#else
  return "PC";
#endif
}

// --- what the reference is made of ------------------------------------------------------------------------------------

// gpu_test_seeds_<driver>.bin: every pipeline drawn with every seed.
struct SeedsHeader {
  uint32_t magic, count, seeds, reserved;
  char gpu[112];
};
constexpr uint32_t kSeedsMagic = 0x3153474Du;
struct SeedsPipeline {
  uint64_t hash;
  uint8_t made;
  uint8_t speed;  // drawn over and over it takes the same: no depth test that fails the second time, no stencil
  uint8_t pad[6];
};
struct SeedsTile {
  Averages tile;
  uint32_t drawn;  // pixels; kUnsteady: the same data drew something else in other company
};
constexpr uint32_t kUnsteady = 0x80000000u;
static_assert(sizeof(SeedsHeader) == 128 && sizeof(SeedsPipeline) == 16 && sizeof(SeedsTile) == 68);

[[noreturn]] void WriteSeeds(VideoState &s, const std::vector<ListedPipeline> &list) {
  const uint32_t count = uint32_t(list.size());
  std::vector<std::unique_ptr<plume::RenderPipeline>> pipelines(count);
  std::vector<SeedsPipeline> about(count);
  for (uint32_t i = 0; i < count; ++i) {
    std::lock_guard lock(s.mutex);
    const PipelineKey &key = list[i].key;
    if (Fits(key))
      pipelines[i] = MakePipelineLocked(key, *list[i].layout);
    if (!pipelines[i])
      RGPU_WARN("[gpu test] pipeline {} ({:016X}): {}", i, list[i].stored_hash, Fits(key) ? "not made" : "not for this picture");
    const uint32_t control = key.depth_control, test = (control >> 4) & 7u;
    about[i].hash = list[i].stored_hash;
    about[i].made = pipelines[i] != nullptr;
    about[i].speed = key.color_count && (key.color_mask & 7u) && key.depth_format == kDepth && !(control & 1u) &&
                     (!(control & 2u) || test == 6 || test == 7) &&
                     key.topology == plume::RenderPrimitiveTopology::TRIANGLE_LIST && !list[i].twin;
    Beat();
  }
  // Four times: the same set for every pipeline, then another for each, mixed in three ways. What a shader reads outside its
  // own data (an index it worked out) is another thing each time, and what it draws then says nothing of the driver.
  std::vector<SeedsTile> tiles(size_t(count) * kSeeds);
  uint32_t unsteady = 0;
  constexpr uint32_t kMixes[] = {0, 5, 3, 11};
  constexpr uint32_t kLooks = uint32_t(std::size(kMixes)) * kSeeds;
  for (uint32_t look = 0; look < kLooks; ++look) {
    const auto seed_of = [&](uint32_t i) { return (kMixes[look / kSeeds] * i + look) % kSeeds; };
    std::lock_guard lock(s.mutex);
    for (uint32_t first = 0; first < count; first += kBatch) {
      std::vector<Case> cases;
      std::vector<const plume::RenderPipeline *> made;
      for (uint32_t i = first; i < std::min(first + kBatch, count); ++i) {
        cases.push_back({i, i, seed_of(i)});
        made.push_back(pipelines[i].get());
      }
      if (!DrawBatch(s, list, cases, made, first == 0, first + kBatch >= count)) {
        RGPU_ERROR("[gpu test] the device was lost at pipelines {} to {}, look {}", first, first + kBatch, look);
        End(1);
      }
      detail::SubmitAndAdvance(s, nullptr, nullptr);  // (the slot's memory starts over)
      Beat();
    }
    const auto *picture = static_cast<const uint8_t *>(g_kit.readback->map());
    for (uint32_t i = 0; picture && i < count; ++i) {
      SeedsTile &tile = tiles[size_t(seed_of(i)) * count + i];
      if (look < kSeeds) {
        tile.tile = ReadTile(picture, i, &tile.drawn);
      } else if (!(tile.drawn & kUnsteady) && Difference(tile.tile, ReadTile(picture, i)) > 2) {
        tile.drawn |= kUnsteady;
        ++unsteady;
      }
    }
    g_kit.readback->unmap();
    if ((look + 1) % kSeeds == 0)
      RGPU_INFO("[gpu test] look {} of {}", look + 1, kLooks);
  }
  SeedsHeader header{kSeedsMagic, count, kSeeds, 0, {}};
  s.backend_description.copy(header.gpu, sizeof(header.gpu) - 1);
  std::string name;
  for (const char c : s.device->getDescription().name)
    name += std::isalnum(static_cast<unsigned char>(c)) ? c : '_';
  const fs::path path = mk9::platform::ExeDir() / ("gpu_test_seeds_" + name + ".bin");
  std::ofstream out(path, std::ios::binary);
  out.write(reinterpret_cast<const char *>(&header), sizeof(header));
  out.write(reinterpret_cast<const char *>(about.data()), std::streamsize(about.size() * sizeof(SeedsPipeline)));
  out.write(reinterpret_cast<const char *>(tiles.data()), std::streamsize(tiles.size() * sizeof(SeedsTile)));
  out.close();
  RGPU_INFO("[gpu test] {} pipelines, {} seeds, {} unsteady: {}", count, kSeeds, unsteady, path.string());
  End(0);
}

} // namespace

bool SelfTestAsked() { return !REXCVAR_GET(mk9_gpu_test).empty(); }

void RunSelfTest() {
  const std::string mode = REXCVAR_GET(mk9_gpu_test);
  RGPU_INFO("[gpu test] {}", mode);
  mk9::start_guard::Testing();
  std::error_code ec;
  fs::create_directories(LogFile(""), ec);
  OpenProgress();
  if (g_progress->opening >= 3) {
    // the driver does not even make the device: said, and no more tries
    Finish(fmt::format("mk9-lauta {}: the GPU's test\n{}\n\nthe process ended {} times in a row before the first pipeline\n",
                       Version(), Machine(), g_progress->opening),
           Stamp());
  }
  ++g_progress->opening;
  const auto began = Clock::now();
  Watch();
#if defined(__ANDROID__)
  mk9::background::Install();
#endif
  if (!OpenWindow()) End(1);
  for (int i = 0; i < 500; ++i) {  // its surface, on Android: a moment after
    PumpEvents();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    uint32_t width = 0, height = 0;
    if (i >= 20 && GetRenderWindowPixelSize(width, height))
      break;
  }
  auto &s = State();
  if (!Video::CreateHostDevice()) {
    Finish(fmt::format("mk9-lauta {}: the GPU's test\n{}\n\nno device: the renderer cannot use this GPU (the log says why)\n",
                       Version(), Machine()),
           Stamp());
  }
  std::vector<ListedPipeline> list = ListedPipelines();
  if (const int from = REXCVAR_GET(mk9_gpu_test_from); from > 0)
    list.erase(list.begin(), list.begin() + std::ptrdiff_t(std::min<size_t>(size_t(from), list.size())));
  const int asked = REXCVAR_GET(mk9_gpu_test_count);
  list.resize(std::min({list.size(), size_t(kMost), asked > 0 ? size_t(asked) : size_t(kMost)}));
  RGPU_INFO("[gpu test] {} pipelines on {}", list.size(), s.backend_description);
  bool kit = false;
  if (IsVulkan() && !list.empty()) {
    std::lock_guard lock(s.mutex);
    kit = Video::EnsureCommandListLocked() && MakeKit(s);
    detail::SubmitAndWaitLocked(s);
  }
  if (!kit || DeviceLost(s.device.get())) {
    RGPU_ERROR("[gpu test] cannot start: {}", !IsVulkan() ? "only on Vulkan" : list.empty() ? "no list" : "no textures");
    End(1);
  }
  if (mode == "seeds")
    WriteSeeds(s, list);

  const std::vector<char> file = ReferenceFile();
  std::unordered_map<uint64_t, const ReferenceTile *> reference;
  ReferenceHeader pc{};
  if (file.size() >= sizeof(pc)) {
    std::memcpy(&pc, file.data(), sizeof(pc));
    if (pc.magic == kReferenceMagic && file.size() >= sizeof(pc) + size_t(pc.count) * sizeof(ReferenceTile)) {
      const auto *tiles = reinterpret_cast<const ReferenceTile *>(file.data() + sizeof(pc));
      for (uint32_t i = 0; i < pc.count; ++i)
        reference.emplace(tiles[i].hash, tiles + i);
    }
  }
  if (reference.empty())
    RGPU_WARN("[gpu test] no reference to compare with (gpu_test_reference.bin)");

  // where an earlier start got to, if the driver ended it
  const uint32_t count = uint32_t(list.size());
  uint64_t list_hash = count;
  for (const ListedPipeline &p : list)
    list_hash = (list_hash ^ p.stored_hash) * 0x100000001B3ull;
  Progress &progress = *g_progress;
  Result *results = Results();
  if (progress.count != count || progress.list != list_hash) {
    progress.count = count;
    progress.list = list_hash;
    progress.next = progress.first = progress.last = progress.one_by_one = progress.starts = 0;
    std::memset(static_cast<void *>(results), 0, kMost * sizeof(Result));
  }
  progress.opening = 0;
  const auto died = [&](Status how) {
    const uint32_t first = progress.first, last = progress.last;
    RGPU_WARN("[gpu test] pipelines {} to {}: {}", first, last - 1, kStatusNames[how]);
    if (last - first == 1) {
      results[first].status = how;
      results[first].hash = list[first].stored_hash;
      progress.next = last;
    } else {
      progress.one_by_one = last;
      progress.next = first;
    }
    progress.first = progress.last = 0;
  };
  if (progress.last > progress.first && progress.last <= count)
    died(progress.why == kNotYet ? kEndedProcess : Status(progress.why % kStatuses));
  progress.why = kNotYet;
  if (++progress.starts == 1)
    Tell(mk9::i18n::T("Probando la GPU de este celular: tarda unos minutos. No cierres el juego."));

  bool clear = true;
  uint32_t told = progress.next * 4 / count;
  auto noted = Clock::now();
  while (progress.next < count) {
    const uint32_t first = progress.next;
    const uint32_t last = std::min(first + (first < progress.one_by_one ? 1u : kBatch), count);
    progress.last = last;
    progress.first = first;
    std::vector<Case> cases;
    std::vector<std::unique_ptr<plume::RenderPipeline>> made;
    std::vector<const plume::RenderPipeline *> pipelines;
    std::unique_lock lock(s.mutex);
    for (uint32_t i = first; i < last; ++i) {
      Result &r = results[i];
      const auto it = reference.find(list[i].stored_hash);
      r.hash = list[i].stored_hash;
      r.seed = it != reference.end() ? it->second->seed : 0;
      cases.push_back({i, i, r.seed});
      if (REXCVAR_GET(mk9_gpu_test_die) == int(i)) {
        rex::FlushLogging();
        std::abort();
      }
      const auto before = Clock::now();
      made.push_back(Fits(list[i].key) ? MakePipelineLocked(list[i].key, *list[i].layout) : nullptr);
      r.make_ms = float(Ms(Clock::now() - before));
      r.status = made.back() ? kDrawn : kNotMade;
      pipelines.push_back(made.back().get());
      Beat();
    }
    if (!DrawBatch(s, list, cases, pipelines, clear)) {
      RGPU_ERROR("[gpu test] the driver lost the device at pipelines {} to {}", first, last - 1);
      GoOnInAnother(kLostDevice);  // (another device needs another process)
    }
    clear = false;
    const auto *picture = static_cast<const uint8_t *>(g_kit.readback->map());
    for (uint32_t i = first; picture && i < last; ++i)
      results[i].tile = ReadTile(picture, i);
    g_kit.readback->unmap();
    progress.next = last;
    progress.first = progress.last = 0;
    lock.unlock();
    Show();
    Beat();
    if (Clock::now() - noted > std::chrono::seconds(10)) {
      noted = Clock::now();
      RGPU_INFO("[gpu test] {} of {}", last, count);
    }
    if (last * 4 / count > told && last < count) {
      told = last * 4 / count;
      Tell(fmt::format("{} %", told * 25));
    }
  }

  std::vector<Case> speed;
  for (uint32_t i = 0; i < count && speed.size() < kSpeedPipelines; ++i) {
    const auto it = reference.find(list[i].stored_hash);
    if (it != reference.end() && (it->second->flags & kSpeed) && results[i].status == kDrawn)
      speed.push_back({i, 0, it->second->seed});
  }
  const float picture_ms = speed.size() == kSpeedPipelines ? PictureMs(s, list, speed) : 0.0f;
  const float processor_ms = ProcessorMs();

  // the report
  const std::vector<Result> found(results, results + count);
  uint32_t same = 0, close = 0, other = 0, unstable = 0, none = 0, apart = 0;
  uint32_t by_status[kStatuses] = {};
  double making = 0.0;
  std::string lines;
  for (uint32_t i = 0; i < count; ++i) {
    const Result &r = found[i];
    if (!Fits(list[i].key)) {
      ++apart;
      continue;
    }
    ++by_status[r.status % kStatuses];
    making += r.make_ms;
    const auto *vs = static_cast<const ShaderCacheEntry *>(list[i].key.vertex_shader);
    const auto *ps = static_cast<const ShaderCacheEntry *>(list[i].key.pixel_shader);
    const std::string name = fmt::format("{:5} {:016X} VS {:016X} PS {:016X}", i, r.hash, vs->hash, ps ? ps->hash : 0);
    if (r.status != kDrawn) {
      lines += fmt::format("{}: {}\n", name, kStatusNames[r.status % kStatuses]);
      continue;
    }
    const auto it = reference.find(r.hash);
    if (it == reference.end()) {
      ++none;
      continue;
    }
    const int difference = Difference(r.tile, it->second->tile);
    if (difference <= 6) {
      ++same;
    } else if (it->second->flags & kUnstable) {
      ++unstable;
    } else {
      ++(difference <= 24 ? close : other);
      lines += fmt::format("{}: seed {}, differs by {}\n", name, r.seed, difference);
    }
  }
  std::vector<uint32_t> slowest(count);
  for (uint32_t i = 0; i < count; ++i)
    slowest[i] = i;
  std::sort(slowest.begin(), slowest.end(), [&](uint32_t a, uint32_t b) { return found[a].make_ms > found[b].make_ms; });
  // in the player's words first: what the phone shows as it ends
  const uint32_t bad = by_status[kNotMade] + by_status[kEndedProcess] + by_status[kLostDevice] + by_status[kNoAnswer];
  const std::string verdict =
      bad     ? fmt::format(fmt::runtime(mk9::i18n::T("El driver no puede con {} de los {} dibujos del juego.")), bad, count)
      : other ? fmt::format(fmt::runtime(mk9::i18n::T("{} de los {} dibujos del juego salen distintos que en una PC.")), other,
                            count)
      : same + close == 0 ? std::string(mk9::i18n::T("El driver puede con todos los dibujos del juego."))  // none to compare
                          : std::string(mk9::i18n::T("Tu GPU dibuja todo lo del juego igual que una PC."));
  const std::string report = verdict + "\n\n" + fmt::format(
      "mk9-lauta {}: the GPU's test\n{}\n{}; {}\nstarts {}, {:.0f} s in the last one\n"
      "pipelines {}: {} drawn, {} NOT MADE, {} ENDED THE PROCESS, {} LOST THE DEVICE, {} NO ANSWER ({} not tried)\n"
      "pictures: {} as the PC's, {} close, {} DIFFERENT; {} that differ between right drivers too, {} without a reference\n"
      "made in {:.1f} s, {:.1f} ms each, the slowest {:.0f} ms\n"
      "a picture of 1280 x 720: {:.2f} ms (the PC {:.2f})\nthe processor's work: {:.2f} ms (the PC {:.2f})\n\n",
      Version(), Machine(), s.backend_description, mk9::start_guard::Way(), progress.starts,
      Ms(Clock::now() - began) / 1000.0, count, by_status[kDrawn], by_status[kNotMade], by_status[kEndedProcess],
      by_status[kLostDevice], by_status[kNoAnswer], apart, same, close, other, unstable, none, making / 1000.0, making / count,
      found[slowest[0]].make_ms, picture_ms, pc.picture_ms, processor_ms, pc.processor_ms);
  RGPU_INFO("[gpu test] {}", report);
  for (uint32_t i = 0; i < std::min<uint32_t>(count, 10); ++i)
    lines += fmt::format("slow to make: {} {:016X}, {:.0f} ms\n", slowest[i], found[slowest[i]].hash, found[slowest[i]].make_ms);
  const std::string stamp = Stamp();
  WritePicture(LogFile("gpu_test_" + stamp + ".png"), found, reference);
  Finish(report + lines, stamp);
}

} // namespace renut::gpu
