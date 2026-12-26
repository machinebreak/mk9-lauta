/**
 * @file    gpu/backend/present.cpp
 * @brief   End of frame: swapchain acquire, guest image scan-out, overlay,
 *          submit and present.
 */
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>

#include <plume_render_interface.h>

#include <rex/cvar.h>

#if defined(__ANDROID__)
#include "mk9_platform.h"  // mk9-lauta (2026-12-26): PictureShown
#endif
#include "mk9_start_guard.h"  // mk9-lauta (2026-12-25)
#include "renut_engine/gpu/backend/backend.h"
#include "renut_engine/gpu/backend/native_window.h"
#include "renut_engine/gpu/backend/output_turn.h"  // mk9-lauta (2026-12-25)
#include "renut_engine/gpu/backend/gpu_profile.h"
#include "renut_engine/gpu/render/draw.h"
#include "renut_engine/gpu/render/textures.h"
#include "renut_engine/gpu/log.h"
#include "renut_engine/gpu/overlay/overlay_ui.h"
#include "renut_engine/gpu/overlay/overlay_drawer.h"  // banjo-nx (2026-10-19): HasLatest
#include "renut_engine/gpu/banjo_renut_tuning.h"
#include "renut_engine/gpu/backend/render_thread.h"
#include "renut_engine/gpu/backend/video.h"
#include "renut_engine/gpu/backend/video_internal.h"
#include "renut_engine/gpu/banjo_renut_capture.h"
#if defined(PLUME_DEKO3D)
#include <plume_deko3d.h>  // banjo-nx: banjo_renut_capture_raw's format check
#endif

// banjo-nx (2026-10-17, deko3d renderer tests): the captures copy the game's frame texture as it is (4-byte formats only,
// its channels as BGRA), without the scan-out pass: which of the two a wrong capture comes from.
REXCVAR_DEFINE_BOOL(banjo_renut_capture_raw, false, "Banjo/Renut",
                    "Test: frame captures copy the game's frame texture itself instead of the scanned-out picture "
                    "(deko3d builds, 4-byte formats)");
// mk9-nx online (2026-11-08): the captures with reNut's overlay drawn over the frame (the online screens).
REXCVAR_DEFINE_BOOL(renut_capture_overlay, false, "Banjo/Renut",
                    "Test: frame captures (mk9_snapshot_s) include the overlay over the frame, as on screen");

// banjo-nx (2026-10-18, the deko3d depth of field): one of the game's textures on screen and in the captures in place of
// the frame, to compare a pass's inputs between the back ends (the [trace] resolve lines name the headers).
// mk9-lauta (2026-12-23): the same frames of a paused fight drawn the two ways, to compare them pixel by pixel.
#if defined(__ANDROID__)
constexpr bool kOwnPresentList = true;
#else
constexpr bool kOwnPresentList = false;
#endif
REXCVAR_DEFINE_BOOL(renut_present_own_list, kOwnPresentList, "MK9/Renderer",
                    "Vulkan: a frame's drawing is sent to the GPU before the display's image is asked for, and the output "
                    "to the screen follows in a list of its own. The default on phones");
REXCVAR_DEFINE_BOOL(mk9_picture_look, false, "MK9/Renderer",
                    "Test: the game's picture looked at once a second, as a phone's start does until its graphics "
                    "settings are known to be good (mk9_start_guard.h), and what it saw in the log");
REXCVAR_DEFINE_DOUBLE(renut_vulkan_tile_passes_until_s, 0.0, "MK9/Renderer",
                      "Test: renut_vulkan_tile_passes goes off this many seconds after the first frame (0: it stays)");
REXCVAR_DEFINE_STRING(banjo_renut_diag_show_texture, "", "Banjo/Renut",
                      "Diagnostic: show the host texture of this guest texture header (hex address, as the [trace] "
                      "resolve lines name them; or \"scene\", the drawing before its post-processing and its text) "
                      "instead of the frame, on screen and in captures");
REXCVAR_DEFINE_DOUBLE(banjo_renut_diag_show_gamma, 1.0, "Banjo/Renut",
                      "Diagnostic: banjo_renut_diag_show_texture's exponent (depth near 1 shows with 64 or so)");

// sa2-nx (2026-10-20): SA2's display gamma ramp at scan-out. Its Direct3D sets the ramp once at boot through the
// display's curve (VdGetCurrentDisplayGamma: [64] = 193, [128] = 462 of 1023, not the identity), and the Xbox 360's
// display controller applies it to every pixel it sends; the emulated GPU and sa2-nx's native renderer do the same
// (DC_LUT registers). Renut presented without it: every frame came out lighter than both (12-16 levels in the
// midtones, renut-renderer.md). Same lookup as theirs: each channel's 8-bit value picks its entry.
REXCVAR_DEFINE_BOOL(sa2_renut_gamma_ramp, true, "SA2/Renderer",
                    "Renut's renderer: apply the game's display gamma ramp at scan-out, as the Xbox 360's display "
                    "controller, the emulated GPU and the native renderer do (off: the frame as rendered, lighter)");

// mk9-lauta (2026-12-21): testing only. Makes the swapchain again every this many presents (same size, with presents
// in flight: the case where MoltenVK leaves the layer 1x1). 0 = off.
REXCVAR_DEFINE_INT32(renut_test_swapchain_rebuild_every, 0, "Nuts&Bolts/Debug",
                     "Testing: make the swapchain again every this many presents (0 = off)");
REXCVAR_DEFINE_BOOL(renut_vsync, true, "Nuts&Bolts/Graphics",
                    "Show each frame at the display's refresh: no tearing, and the game runs at "
                    "the refresh rate (frame_cap then only limits below it). Off shows frames at "
                    "once, with tearing.");

namespace renut::gpu {

namespace {

// renut_vsync onto the swapchain (both backends start with it on). Vulkan
// makes the change by recreating the swapchain, which needsResize asks for.
void ApplyVsync(VideoState &s) {
  static bool applied = true;
  const bool vsync = REXCVAR_GET(renut_vsync);
  if (vsync == applied)
    return;
  s.swap_chain->setVsyncEnabled(vsync);
  applied = vsync;
  RGPU_INFO("Vsync {}", vsync ? "on" : "off");
}

void RebuildSwapChain(VideoState &s) {
  // Submit rather than abandon an open list: plume tracks layouts on record.
  if (s.list_open)
    detail::SubmitAndAdvance(s, nullptr, nullptr);
  detail::WaitAllSubmitted(s);
  s.swap_framebuffers.clear();
  if (!s.swap_chain->resize() || !detail::BuildSwapChainTargets(s)) {
    if (s.swap_chain->getWidth() && s.swap_chain->getHeight())
      RGPU_ERROR("Swapchain resize failed");  // 0x0 while minimized is expected
  }
}

#if defined(__ANDROID__)
// mk9-lauta (2026-12-15): Android destroys the activity's window when the app goes to the background and makes a new
// one when it comes back. The swapchain (and its surface) are the old window's: with no window it goes; with a new one
// a new swapchain is made on it. False: no window now (present nothing).
bool FollowAndroidWindow(VideoState &s) {
  const plume::RenderWindow current = CurrentAndroidWindow();
  if (s.swap_chain && current == s.swap_window)
    return true;
  if (s.swap_chain) {
    if (s.list_open)
      detail::SubmitAndAdvance(s, nullptr, nullptr);
    detail::WaitAllSubmitted(s);
    s.swap_framebuffers.clear();
    s.swap_chain.reset();  // its VkSurfaceKHR with it (the driver's reference to the old window)
    RGPU_INFO("Swapchain: the window {} (the app {})", current ? "changed" : "went away",
              current ? "came back" : "in the background");
  }
  s.swap_window = current;
  if (!current)
    return false;
  if (!detail::CreateSwapChainLocked(s) || !s.swap_chain) {
    s.swap_chain.reset();
    return false;
  }
  RGPU_INFO("Swapchain: made on the new window");
  return !s.swap_framebuffers.empty() || s.swap_chain->needsResize();
}
#endif

// The most of the game's frame trimmed off each axis to fill the output.
// mk9-lauta (2026-12-22): it was 15 % off either one. MK9 uses its frame's whole height (the clock starts 3 % down, the
// life bars 5 %, and the super meters end 4 % from the bottom), so a phone or an ultrawide monitor showed half of the life
// bars: a wider output has bars at its sides now, and the whole picture. Across, the edges are the console's margin for
// televisions: what a 16:10 screen needs to be filled (5 % off each side) still goes.
// macOS (2026-12-21): 0 by default. A MacBook's screen is 16:10, so the 16:9 frame lost a tenth of its width (menu
// text and the overlay's buttons at the edges); with 0 the whole frame shows, with thin bars.
#if defined(__APPLE__)
#define RENUT_PRESENT_MAX_TRIM_DEFAULT 0.0
#else
#define RENUT_PRESENT_MAX_TRIM_DEFAULT 0.10
#endif
REXCVAR_DEFINE_DOUBLE(renut_present_max_trim, RENUT_PRESENT_MAX_TRIM_DEFAULT, "Nuts&Bolts/Graphics",
                      "The most of the game's frame trimmed off its sides to fill a narrower window without bars (0.10 = "
                      "up to 10%); past it, bars. 0 = always the whole frame, with bars");
// A shape that is 16:9 but for a pixel or two (1366x768) is filled: no hair of a bar at its sides.
constexpr float kHair = 0.01f;

struct FrameFit {
  plume::RenderViewport viewport;
  float visible[2] = {1.0f, 1.0f};  // the share of the frame shown on each axis
};

// The frame fills the output (a window that is not the frame's shape, say a
// maximized one) without bars: it covers it, keeping its proportions, and the
// part that overflows is trimmed evenly from both edges. Past the most of
// each axis, the rest is fitted with bars.
FrameFit FitFrame(uint32_t out_w, uint32_t out_h, uint32_t src_w, uint32_t src_h) {
  FrameFit fit;
  fit.viewport = plume::RenderViewport(0.0f, 0.0f, float(out_w), float(out_h));
  if (src_w == 0 || src_h == 0 || out_w == 0 || out_h == 0)
    return fit;
  const float out_aspect = float(out_w) / float(out_h);
  float src_aspect = float(src_w) / float(src_h);
  const float max_trim = std::clamp(float(REXCVAR_GET(renut_present_max_trim)), 0.0f, 0.5f);
  if (src_aspect > out_aspect) {
    fit.visible[0] = std::max(out_aspect / src_aspect, 1.0f - max_trim);
    src_aspect *= fit.visible[0];
  } else {
    const float share = src_aspect / out_aspect;
    fit.visible[1] = share >= 1.0f - kHair ? share : 1.0f;
    src_aspect /= fit.visible[1];
  }
  float w = float(out_w), h = float(out_h);
  if (src_aspect > out_aspect)
    h = w / src_aspect;
  else
    w = h * src_aspect;
  fit.viewport = plume::RenderViewport((float(out_w) - w) * 0.5f, (float(out_h) - h) * 0.5f, w, h);
  return fit;
}

// mk9-lauta (2026-11-10): the last present's placement of the frame in the window (overlay::FramePointToOutput).
struct Placement {
  float x = 0, y = 0, w = 0, h = 0, visible_u = 1, visible_v = 1;
  bool known = false;
};
std::mutex g_placement_mutex;
Placement g_placement;

// sa2-nx (2026-10-20, sa2_renut_gamma_ramp): the game's display gamma ramp (Video::SetGammaRamp), a 256 x 1 float
// texture in a bindless slot that the present shader reads.
struct GammaRamp {
  // The game thread's last copy (SetGammaRamp's compare, that thread only).
  uint8_t seen[1536] = {};
  bool seen_any = false;
  // Handed to the render thread.
  std::mutex mutex;
  uint8_t words[1536] = {};
  std::atomic<uint64_t> version{0};
  // Render thread, under State().mutex.
  uint64_t uploaded = 0;  // the version the texels below hold
  uint32_t uploads = 0;   // the frames that have carried it
  float texels[256 * 4] = {};
  std::unique_ptr<plume::RenderTexture> texture;
  std::unique_ptr<plume::RenderTextureView> view;
  uint32_t slot = kInvalidDescriptor;
};
GammaRamp g_gamma;

// mk9-lauta (2026-12-25): on a phone in the output's own 8 bits a channel: the final pass reads it three times for each
// pixel of the screen, and texels of four floats take Arm's GPUs four times as long. The same picture: these are the bytes
// the output makes of the floats.
#if defined(__ANDROID__)
constexpr plume::RenderFormat kGammaRampFormat = plume::RenderFormat::R8G8B8A8_UNORM;
constexpr uint32_t kGammaRampTexel = 4;
#else
constexpr plume::RenderFormat kGammaRampFormat = plume::RenderFormat::R32G32B32A32_FLOAT;
constexpr uint32_t kGammaRampTexel = 16;
#endif

// Before the frame's scan-out: the ramp goes to the texture. Every frame (4 KB), not only when the game changes it
// (SA2: once, at boot): banjo-nx found a frame's command list can be dropped at start-up, and its one upload with it
// (its run 78: black output until the ramp changed again).
void UpdateGammaRampLocked(VideoState &s) {
  GammaRamp &g = g_gamma;
  const uint64_t version = g.version.load(std::memory_order_acquire);
  if (!version || !REXCVAR_GET(sa2_renut_gamma_ramp))
    return;
  if (!g.texture) {
    g.texture = s.device->createTexture(plume::RenderTextureDesc::Texture2D(256, 1, 1, kGammaRampFormat));
    if (!g.texture)
      return;
    g.texture->setName("sa2-nx gamma ramp");
    g.view = g.texture->createTextureView(plume::RenderTextureViewDesc::Texture2D(kGammaRampFormat));
    g.slot = Video::AllocateTextureSlotLocked();
    if (!g.view || g.slot == kInvalidDescriptor) {
      g.view.reset();
      g.texture.reset();
      g.slot = kInvalidDescriptor;
      return;
    }
    Video::SetTextureSlotLocked(g.slot, g.texture.get(), g.view.get());
  }
  const bool changed = version != g.uploaded;
#if defined(__ANDROID__)
  // mk9-lauta (2026-12-25): ten seconds of frames are enough for a dropped list: a copy a frame makes a phone's GPU wait
  if (changed)
    g.uploads = 0;
  if (++g.uploads > 600)
    return;
#endif
  if (!Video::EnsureCommandListLocked())
    return;
  UploadAllocation staging = s.uploads[s.frame].Allocate(256 * kGammaRampTexel, 512);
  if (!staging)
    return;
  if (changed) {
    uint8_t words[1536];
    {
      std::lock_guard lock(g.mutex);
      std::memcpy(words, g.words, sizeof(words));
    }
    // The native renderer's table (sa2_native_targets.cpp RecomputeRamp): the 10-bit value / 1023, alpha 1.
    for (uint32_t i = 0; i < 256; ++i) {
      for (uint32_t c = 0; c < 3; ++c) {
        const uint8_t *w = words + (c * 256 + i) * 2;
        const uint32_t value = ((uint32_t(w[0]) << 8 | w[1]) >> 6) & 0x3FF;
        g.texels[i * 4 + c] = float(value) / 1023.0f;
      }
      g.texels[i * 4 + 3] = 1.0f;
    }
  }
#if defined(__ANDROID__)
  uint8_t bytes[256 * 4];
  for (uint32_t i = 0; i < 256 * 4; ++i)
    bytes[i] = uint8_t(g.texels[i] * 255.0f + 0.5f);
  static_assert(sizeof(bytes) == 256 * kGammaRampTexel);
  std::memcpy(staging.cpu, bytes, sizeof(bytes));
#else
  std::memcpy(staging.cpu, g.texels, sizeof(g.texels));
#endif
  const float *texels = g.texels;
  plume::RenderCommandList *cmd = s.command_list;
  cmd->barriers(plume::RenderBarrierStage::COPY,
                plume::RenderTextureBarrier(g.texture.get(), plume::RenderTextureLayout::COPY_DEST));
  cmd->copyTextureRegion(plume::RenderTextureCopyLocation::Subresource(g.texture.get(), 0),
                         plume::RenderTextureCopyLocation::PlacedFootprint(staging.ref.ref, kGammaRampFormat, 256, 1,
                                                                           1, 256, staging.ref.offset));
  cmd->barriers(plume::RenderBarrierStage::GRAPHICS,
                plume::RenderTextureBarrier(g.texture.get(), plume::RenderTextureLayout::SHADER_READ));
  if (changed)
    RGPU_INFO("sa2-nx: the game's display gamma ramp at scan-out (sa2_renut_gamma_ramp): [0] {:.0f}, [64] {:.0f}, "
              "[128] {:.0f}, [255] {:.0f} of 1023 (red)",
              texels[0] * 1023.0f, texels[64 * 4] * 1023.0f, texels[128 * 4] * 1023.0f, texels[255 * 4] * 1023.0f);
  g.uploaded = version;
}

// mk9-lauta (2026-12-25): turn: output_turn.h (out_w and out_h are the picture's as it is seen); window_w and window_h: the
// window it goes to, whose pixels the overlay is laid out in (0: the output's own).
void RecordScanOut(VideoState &s, const PresentImage &image, uint32_t out_w, uint32_t out_h, uint32_t turn = 0,
                   uint32_t window_w = 0, uint32_t window_h = 0) {
  plume::RenderCommandList *cmd = s.command_list;
  if (image.layout && *image.layout != plume::RenderTextureLayout::SHADER_READ) {
    cmd->barriers(plume::RenderBarrierStage::GRAPHICS,
                  plume::RenderTextureBarrier(image.texture, plume::RenderTextureLayout::SHADER_READ));
    *image.layout = plume::RenderTextureLayout::SHADER_READ;
  }

  const uint32_t src_w = image.source_width ? image.source_width : image.width;
  const uint32_t src_h = image.source_height ? image.source_height : image.height;
  const FrameFit fit = FitFrame(out_w, out_h, src_w, src_h);
  {
    const float to_x = window_w ? float(window_w) / float(out_w) : 1.0f;
    const float to_y = window_h ? float(window_h) / float(out_h) : 1.0f;
    std::lock_guard lock(g_placement_mutex);  // mk9-lauta: for overlay::FramePointToOutput
    g_placement = {fit.viewport.x * to_x,      fit.viewport.y * to_y, fit.viewport.width * to_x,
                   fit.viewport.height * to_y, fit.visible[0],        fit.visible[1],
                   true};
  }
  const plume::RenderViewport vp = TurnViewport(turn, out_w, out_h, fit.viewport);
  cmd->setViewports(vp);
  cmd->setScissors(plume::RenderRect(int32_t(vp.x), int32_t(vp.y), int32_t(vp.x + vp.width),
                                     int32_t(vp.y + vp.height)));

  cmd->setGraphicsPipelineLayout(s.utility_layout.get());
#if defined(__ANDROID__)
  cmd->setPipeline(turn ? s.present_turned_pipeline.get() : s.present_pipeline.get());
#else
  cmd->setPipeline(s.present_pipeline.get());
#endif
  Video::BindUtilityTablesLocked(cmd, UtilityReads::Present);

  UtilityPush push{};
  // The frame's share of the texture, less what the fit trims from its edges.
  const float frame_u = image.width ? float(src_w) / float(image.width) : 1.0f;
  const float frame_v = image.height ? float(src_h) / float(image.height) : 1.0f;
  push.scale[0] = frame_u * fit.visible[0];
  push.scale[1] = frame_v * fit.visible[1];
  push.translate[0] = frame_u * (1.0f - fit.visible[0]) * 0.5f;
  push.translate[1] = frame_v * (1.0f - fit.visible[1]) * 0.5f;
  push.texture_index = image.descriptor;
  push.sampler_index = kLinearClampSamplerSlot;
  push.param0 = image.gamma > 0.0f ? image.gamma : s.output_gamma;
  // sa2-nx: the game's gamma ramp (not on banjo_renut_diag_show_texture's texture): its slot as param1's bits, 0 =
  // none (slots 0-2 are the null textures, never the ramp's).
  const uint32_t ramp_slot = image.gamma <= 0.0f && g_gamma.uploaded && g_gamma.slot != kInvalidDescriptor &&
                                     REXCVAR_GET(sa2_renut_gamma_ramp)
                                 ? g_gamma.slot
                                 : 0u;
  push.param1 = std::bit_cast<float>(ramp_slot);
#if defined(__ANDROID__)
  if (turn) {
    // the triangle present_vs makes, each corner with its place in the frame, and the corners turned
    float scale[2] = {1.0f, 1.0f}, translate[2] = {0.0f, 0.0f};
    TurnScale(turn, scale, translate);
    TurnedVertex corners[3];
    for (uint32_t i = 0; i < 3; ++i) {
      const float u = i == 1 ? 2.0f : 0.0f, v = i == 2 ? 2.0f : 0.0f;
      const float x = u * 2.0f - 1.0f, y = 1.0f - v * 2.0f;
      corners[i] = {(TurnSwaps(turn) ? y : x) * scale[0], (TurnSwaps(turn) ? x : y) * scale[1],
                    u * push.scale[0] + push.translate[0], v * push.scale[1] + push.translate[1], ~0u};
    }
    push.scale[0] = push.scale[1] = 1.0f;
    push.translate[0] = push.translate[1] = 0.0f;
    static const plume::RenderInputSlot slot(0, sizeof(TurnedVertex));
    const UploadAllocation vertices = Video::UploadsLocked().Upload(corners, sizeof(corners), 16);
    if (!vertices)
      return;
    const plume::RenderVertexBufferView view(vertices.ref, vertices.size);
    cmd->setVertexBuffers(0, &view, 1, &slot);
  }
#endif
  Video::PushUtilityLocked(cmd, push, UtilityReads::Present);
  cmd->drawInstanced(3, 1, 0, 0);
}

// banjo-nx: the test captures (banjo_renut_capture.h). CaptureFrame asks; the next Present, minimized or not, scans
// the guest image out once more into an offscreen target of the frame's size and reads it back.
struct FrameCapture {
  std::mutex mutex;
  std::condition_variable cv;
  std::atomic<uint64_t> requested{0};
  uint64_t served = 0;  // under mutex
  bool ok = false;
  rex::ui::RawImage image;
  // Render thread only. Kept between captures of one size (the recording takes one per frame); never in flight
  // between them, as each capture waits for the GPU.
  std::unique_ptr<plume::RenderTexture> target;
  std::unique_ptr<plume::RenderFramebuffer> framebuffer;
  std::unique_ptr<plume::RenderBuffer> readback;
  uint32_t width = 0, height = 0, row_texels = 0;
  uint64_t served_render = 0;
};
FrameCapture g_capture;

// The present pipeline's format.
constexpr plume::RenderFormat kCaptureFormat = kSwapChainFormat;
constexpr bool kCaptureRgba = kSwapChainFormat == plume::RenderFormat::R8G8B8A8_UNORM;  // the readback's bytes are R G B A

bool CaptureFrameLocked(VideoState &s, const PresentImage &image, rex::ui::RawImage &out) {
  const uint32_t w = image.source_width ? image.source_width : image.width;
  const uint32_t h = image.source_height ? image.source_height : image.height;
  if (!w || !h || !Video::EnsureCommandListLocked())
    return false;
  FrameCapture &c = g_capture;
  if (!c.target || c.width != w || c.height != h) {
    c.framebuffer.reset();
    c.target.reset();
    c.readback.reset();
    plume::RenderTextureDesc desc = plume::RenderTextureDesc::Texture2D(w, h, 1, kCaptureFormat);
    desc.flags |= plume::RenderTextureFlag::RENDER_TARGET;
    c.target = s.device->createTexture(desc);
    if (!c.target)
      return false;
    const plume::RenderTexture *attachment = c.target.get();
    c.framebuffer = s.device->createFramebuffer(plume::RenderFramebufferDesc(&attachment, 1));
    c.row_texels = (w + 63) & ~63u;  // D3D12 copies rows of 256-byte multiples
    c.readback = s.device->createBuffer(plume::RenderBufferDesc::ReadbackBuffer(uint64_t(c.row_texels) * h * 4));
    if (!c.framebuffer || !c.readback) {
      c.framebuffer.reset();
      c.target.reset();
      c.readback.reset();
      return false;
    }
    c.width = w;
    c.height = h;
  }
  plume::RenderCommandList *cmd = s.command_list;
  bool raw = false;
  bool raw_rgba = kCaptureRgba;  // the frame texture's bytes are R G B A (else B G R A, as the scan-out's readback)
#if defined(PLUME_DEKO3D)
  if (REXCVAR_GET(banjo_renut_capture_raw) && IsDeko3D()) {
    const auto *t = static_cast<const plume::Deko3DTexture *>(image.texture);
    if (t && t->valid) {
      switch (t->desc.format) {
      case plume::RenderFormat::R8G8B8A8_TYPELESS:
      case plume::RenderFormat::R8G8B8A8_UNORM:
        raw = raw_rgba = true;
        break;
      case plume::RenderFormat::B8G8R8A8_UNORM:
        raw = true;
        break;
      default:
        break;
      }
    }
    static int logged = 0;
    if (t && logged++ < 4)
      RGPU_INFO("banjo_renut_capture_raw: frame texture {}x{} format {}{}", t->desc.width, t->desc.height,
                int(t->desc.format), raw ? "" : ": not 8-bit RGBA or BGRA, the scan-out is captured");
  }
#endif
  if (raw) {
    cmd->barriers(plume::RenderBarrierStage::COPY,
                  plume::RenderTextureBarrier(image.texture, plume::RenderTextureLayout::COPY_SOURCE));
    if (image.layout)
      *image.layout = plume::RenderTextureLayout::COPY_SOURCE;
    const plume::RenderBox box(0, 0, int32_t(w), int32_t(h));
    cmd->copyTextureRegion(
        plume::RenderTextureCopyLocation::PlacedFootprint(c.readback.get(), kCaptureFormat, w, h, 1, c.row_texels),
        plume::RenderTextureCopyLocation::Subresource(image.texture), 0, 0, 0, &box);
  } else {
  cmd->barriers(plume::RenderBarrierStage::GRAPHICS,
                plume::RenderTextureBarrier(c.target.get(), plume::RenderTextureLayout::COLOR_WRITE));
  cmd->setFramebuffer(c.framebuffer.get());
  {
    // mk9-lauta (2026-11-11): the capture's scan-out leaves the window's placement as the window's presents set it
    // (overlay::FramePointToOutput: a minimized test window's overlay is laid out by its own size, not the capture's)
    Placement window;
    {
      std::lock_guard lock(g_placement_mutex);
      window = g_placement;
    }
    RecordScanOut(s, image, w, h);
    std::lock_guard lock(g_placement_mutex);
    g_placement = window;
  }
  if (REXCVAR_GET(renut_capture_overlay)) {
    // mk9-nx online (2026-11-08): the overlay over the frame, as the screen shows it (the online screens in tests)
    cmd->setViewports(plume::RenderViewport(0.0f, 0.0f, float(w), float(h)));
    cmd->setScissors(plume::RenderRect(0, 0, int32_t(w), int32_t(h)));
    overlay::DrawLocked(cmd, w, h);
  }
  cmd->setFramebuffer(nullptr);
  cmd->barriers(plume::RenderBarrierStage::COPY,
                plume::RenderTextureBarrier(c.target.get(), plume::RenderTextureLayout::COPY_SOURCE));
  cmd->copyTextureRegion(
      plume::RenderTextureCopyLocation::PlacedFootprint(c.readback.get(), kCaptureFormat, w, h, 1, c.row_texels),
      plume::RenderTextureCopyLocation::Subresource(c.target.get()));
  }
  // Submits the frame's work with the capture and waits; the next list starts with nothing bound.
  detail::SubmitAndWaitLocked(s);
  const auto *data = static_cast<const uint8_t *>(c.readback->map());
  if (!data)
    return false;
  out.width = w;
  out.height = h;
  out.stride = size_t(w) * 4;
  out.data.resize(size_t(w) * h * 4);
  for (uint32_t y = 0; y < h; ++y) {
    const uint8_t *row = data + size_t(y) * c.row_texels * 4;
    uint8_t *dest = out.data.data() + size_t(y) * w * 4;
    // B G R A -> R G B X; a raw RGBA frame texture is in order already (before 2026-10-17 it was swapped too: every
    // raw capture of the Ryujinx runs had red and blue exchanged, the screen itself did not).
    const uint32_t r = raw_rgba ? 0 : 2, b = raw_rgba ? 2 : 0;
    for (uint32_t x = 0; x < w; ++x) {
      dest[x * 4 + 0] = row[x * 4 + r];
      dest[x * 4 + 1] = row[x * 4 + 1];
      dest[x * 4 + 2] = row[x * 4 + b];
      dest[x * 4 + 3] = 0xFF;
    }
  }
  c.readback->unmap();
  return true;
}

// mk9-lauta (2026-12-25, mk9_start_guard.h): the game's picture looked at once a second, until a phone's graphics
// settings are known to be good: the frame scanned out once more, into 64 x 36 pixels, and those read once the GPU has
// finished with them. A picture that stays black while the game draws is a driver that does not draw it.
struct PictureLook {
  static constexpr uint32_t kWidth = 64, kHeight = 36;
  std::unique_ptr<plume::RenderTexture> target;
  std::unique_ptr<plume::RenderFramebuffer> framebuffer;
  std::unique_ptr<plume::RenderBuffer> readback;
  std::chrono::steady_clock::time_point last;
  uint64_t presents = 0, taken_at = 0;  // taken_at: the present one is waited from (0: none)
  uint64_t draws_before = 0;
  uint32_t draws = 0;
  bool failed = false;
};
PictureLook g_look;

void LookLocked(VideoState &s, const PresentImage *image) {
  static const bool test = REXCVAR_GET(mk9_picture_look);
  if (!mk9::start_guard::Looks() && !test)
    return;
  PictureLook &l = g_look;
  ++l.presents;
  const uint32_t draws = uint32_t(g_draws_made - l.draws_before);
  l.draws_before = g_draws_made;
  if (l.failed || !image || !image->texture || image->descriptor == kInvalidDescriptor)
    return;
  if (l.taken_at && l.presents > l.taken_at + kFramesInFlight) {
    l.taken_at = 0;
    const auto *pixels = static_cast<const uint8_t *>(l.readback->map());
    if (!pixels)
      return;
    uint32_t most = 0, lit = 0;
    for (uint32_t i = 0; i < l.kWidth * l.kHeight; ++i) {
      const uint32_t light = std::max({pixels[i * 4], pixels[i * 4 + 1], pixels[i * 4 + 2]});
      most = std::max(most, light);
      lit += light > 6 ? 1 : 0;
    }
    l.readback->unmap();
    mk9::start_guard::Looked(lit < 4, l.draws);
    if (test)
      RGPU_INFO("[picture] {} draws, the lightest of {} points {}, {} not black", l.draws, l.kWidth * l.kHeight, most, lit);
  }
  const auto now = std::chrono::steady_clock::now();
  if (l.taken_at || now - l.last < std::chrono::seconds(1) || !Video::EnsureCommandListLocked())
    return;
  l.last = now;
  if (!l.target) {
    plume::RenderTextureDesc desc = plume::RenderTextureDesc::Texture2D(l.kWidth, l.kHeight, 1, kCaptureFormat);
    desc.flags |= plume::RenderTextureFlag::RENDER_TARGET;
    l.target = s.device->createTexture(desc);
    const plume::RenderTexture *attachment = l.target.get();
    if (l.target)
      l.framebuffer = s.device->createFramebuffer(plume::RenderFramebufferDesc(&attachment, 1));
    l.readback = s.device->createBuffer(plume::RenderBufferDesc::ReadbackBuffer(uint64_t(l.kWidth) * l.kHeight * 4));
    l.failed = !l.target || !l.framebuffer || !l.readback;
    if (l.failed)
      return;
  }
  plume::RenderCommandList *cmd = s.command_list;
  cmd->barriers(plume::RenderBarrierStage::GRAPHICS,
                plume::RenderTextureBarrier(l.target.get(), plume::RenderTextureLayout::COLOR_WRITE));
  cmd->setFramebuffer(l.framebuffer.get());
  cmd->clearColor(0, plume::RenderColor(0.0f, 0.0f, 0.0f, 1.0f));
  Placement window;
  {
    std::lock_guard lock(g_placement_mutex);
    window = g_placement;
  }
  RecordScanOut(s, *image, l.kWidth, l.kHeight);
  {
    std::lock_guard lock(g_placement_mutex);
    g_placement = window;
  }
  cmd->setFramebuffer(nullptr);
  cmd->barriers(plume::RenderBarrierStage::COPY,
                plume::RenderTextureBarrier(l.target.get(), plume::RenderTextureLayout::COPY_SOURCE));
  cmd->copyTextureRegion(plume::RenderTextureCopyLocation::PlacedFootprint(l.readback.get(), kCaptureFormat, l.kWidth,
                                                                           l.kHeight, 1, l.kWidth),
                         plume::RenderTextureCopyLocation::Subresource(l.target.get()));
  l.draws = draws;
  l.taken_at = l.presents;
}

// From PresentLocked: one relaxed load when nobody asked.
void ServeCaptureLocked(VideoState &s, const PresentImage *image) {
  FrameCapture &c = g_capture;
  const uint64_t requested = c.requested.load(std::memory_order_acquire);
  if (requested == c.served_render || !image || !image->texture || image->descriptor == kInvalidDescriptor)
    return;
  rex::ui::RawImage out;
  const bool ok = CaptureFrameLocked(s, *image, out);
  c.served_render = requested;
  {
    std::lock_guard lock(c.mutex);
    c.image = std::move(out);
    c.ok = ok;
    c.served = requested;
  }
  c.cv.notify_all();
}

// banjo_renut_diag_show_texture: the texture to show instead of the frame, when it has a 2D host texture and slot.
bool DiagTextureImageLocked(PresentImage &out) {
  static const std::string asked = REXCVAR_GET(banjo_renut_diag_show_texture);
  static const u32 named = asked.empty() ? 0u : u32(std::strtoul(asked.c_str(), nullptr, 16));
  const u32 va = asked == "scene" ? SceneTextureLocked() : named;
  if (!va)
    return false;
  HostTexture *t = FindHostTextureLocked(va);
  if (!t || !t->texture || t->slot == UINT32_MAX || t->slot == kInvalidDescriptor ||
      t->dimension != TextureDimension::Tex2D || t->stacked)
    return false;
  out.texture = t->texture.get();
  out.layout = &t->layout;
  out.descriptor = t->slot;
  out.width = t->alloc_width;
  out.height = t->alloc_height;
  out.gamma = float(REXCVAR_GET(banjo_renut_diag_show_gamma));
  return true;
}

// Records the back-buffer pass and presents. Caller holds s.mutex.
void PresentLocked(VideoState &s, const PresentImage *image) {
  // Logs, once, why the GPU stopped if an earlier submission faulted.
  ReportDeviceLost(s.device.get());
  PresentImage diag_image;
  if (image && DiagTextureImageLocked(diag_image))
    image = &diag_image;
#if defined(__ANDROID__)
  if (!FollowAndroidWindow(s)) {
    // the app is in the background: no window, nothing to present (the frame ring keeps moving)
    ServeCaptureLocked(s, image);
    if (s.list_open)
      detail::SubmitAndAdvance(s, nullptr, nullptr);
    return;
  }
#endif
  if (!s.swap_chain) {
    // mk9-nx (from usf4-nx): no swapchain while the Thorhax intro holds the output (Video::CreateHostDevice); made at
    // the first present after it. Until then the frame ring moves without a present, as when minimized.
#if defined(__SWITCH__)
    if (!RexSwitchOutputHeld() && detail::CreateSwapChainLocked(s))
      RGPU_INFO("Swapchain: made after the intro");
#endif
    if (!s.swap_chain) {
      ServeCaptureLocked(s, image);
      if (s.list_open)
        detail::SubmitAndAdvance(s, nullptr, nullptr);
      return;
    }
  }
  ApplyVsync(s);
  if (const int every = REXCVAR_GET(renut_test_swapchain_rebuild_every); every > 0) {
    static int presents = 0;
    if (++presents % every == 0)
      s.resize_requested.store(true, std::memory_order_release);
  }
  if (s.swap_chain->needsResize() || s.resize_requested.exchange(false, std::memory_order_acq_rel))
    RebuildSwapChain(s);
  UpdateGammaRampLocked(s);  // sa2-nx (2026-10-20): before the capture and the scan-out, which both apply it
  if (const double until = REXCVAR_GET(renut_vulkan_tile_passes_until_s); until > 0.0 && s.tile_passes) {
    static const auto first = std::chrono::steady_clock::now();
    if (std::chrono::duration<double>(std::chrono::steady_clock::now() - first).count() >= until) {
      s.tile_passes = false;
      plume::SetVulkanTilePasses(false);
      RGPU_INFO("Passes: no longer made for a GPU that draws by tiles (renut_vulkan_tile_passes_until_s)");
    }
  }
  ServeCaptureLocked(s, image);  // banjo-nx: test captures (banjo_renut_capture.h)
  LookLocked(s, image);
  if (s.swap_framebuffers.empty()) {
    // Minimized or failed resize: keep the frame ring moving without a present.
    if (s.list_open)
      detail::SubmitAndAdvance(s, nullptr, nullptr);
    return;
  }

#if defined(__APPLE__)
  // macOS (2026-12-21): while the window shows nothing (another Space, minimized) the layer gives no drawables: a frame
  // waiting for one hung the GPU (kIOGPUCommandBufferCallbackErrorHang, the device lost) after a swipe to another
  // Space. The frame runs without a present, and the swapchain is made again once the window shows.
  // Just after the window shows again (and at startup, before it first shows) the layer can give drawables of another
  // size than the swapchain's (1x1 seen): Metal's validation layer caught the frame drawn into one with a window-sized
  // scissor, which is undefined on the GPU. The layer's drawableSize is what the next drawable will be, so no present
  // is made unless it is the swapchain's size; on a difference the swapchain is made again (which sets it).
  {
    static bool hidden_before = true;  // the window is not up yet at the first present
    const bool hidden = RenderWindowHidden();
    if (hidden != hidden_before) {
      RGPU_INFO("Window {}", hidden ? "hidden: no presents" : "visible");
      hidden_before = hidden;
    }
    bool settling = false;
    uint32_t layer_w = 0, layer_h = 0;
    if (!hidden && RenderLayerDrawableSize(layer_w, layer_h) &&
        (layer_w != s.swap_chain->getWidth() || layer_h != s.swap_chain->getHeight())) {
      static uint32_t mismatches = 0;
      if (++mismatches <= 20)
        RGPU_INFO("The window's drawables are {}x{}, the swapchain {}x{}: no present, the swapchain made again", layer_w,
                  layer_h, s.swap_chain->getWidth(), s.swap_chain->getHeight());
      RebuildSwapChain(s);
      settling = s.swap_framebuffers.empty() || !RenderLayerDrawableSize(layer_w, layer_h) ||
                 layer_w != s.swap_chain->getWidth() || layer_h != s.swap_chain->getHeight();
    }
    if (hidden || settling) {
      if (s.list_open)
        detail::SubmitAndAdvance(s, nullptr, nullptr);
      return;
    }
  }
#endif
  // mk9-lauta (2026-12-25): the frame's own drawing starts on the GPU now, not once the display has an image to give; and
  // the output to the screen is a list of its own, which on some of Arm's GPUs is what keeps the game's scissors out of
  // it (another game's port, on this renderer: the picture cut at a corner until then).
  if (IsVulkan() && REXCVAR_GET(renut_present_own_list))
    detail::SubmitRecordedLocked(s);
  plume::RenderCommandSemaphore *acquire = s.acquire_semaphores[s.frame].get();
  uint32_t image_index = 0;
  auto acquire_image = [&] {
    render_thread::WaitScope wait;
    return s.swap_chain->acquireTexture(acquire, &image_index);
  };
  if (!acquire_image()) {
    RebuildSwapChain(s);
    acquire = s.acquire_semaphores[s.frame].get();
    if (s.swap_framebuffers.empty() || !acquire_image()) {
      if (s.list_open)
        detail::SubmitAndAdvance(s, nullptr, nullptr);
      return;
    }
  }

  if (!Video::EnsureCommandListLocked())
    return;
#if defined(__APPLE__)
  // The drawable just taken is the layer's drawableSize of now: when that is not the swapchain's (a window resize
  // between the check above and the acquire), nothing is drawn into it (a pass of the swapchain's size on a smaller
  // drawable is undefined on the GPU); it is presented as it is, which completes the acquire, and the swapchain is made
  // again on the next frame.
  {
    uint32_t layer_w = 0, layer_h = 0;
    if (RenderLayerDrawableSize(layer_w, layer_h) &&
        (layer_w != s.swap_chain->getWidth() || layer_h != s.swap_chain->getHeight())) {
      RGPU_INFO("The drawable taken is {}x{}, the swapchain {}x{}: presented without drawing", layer_w, layer_h,
                s.swap_chain->getWidth(), s.swap_chain->getHeight());
      plume::RenderTexture *untouched = s.swap_chain->getTexture(image_index);
      s.command_list->barriers(plume::RenderBarrierStage::GRAPHICS,
                               plume::RenderTextureBarrier(untouched, plume::RenderTextureLayout::PRESENT));
      plume::RenderCommandSemaphore *done = s.present_semaphores[image_index].get();
      detail::SubmitAndAdvance(s, acquire, done);
      plume::RenderCommandSemaphore *present_waits[] = {done};
      {
        render_thread::WaitScope wait;
        s.swap_chain->present(image_index, present_waits, 1);
      }
      s.resize_requested.store(true, std::memory_order_release);
      return;
    }
  }
#endif
  static const uint32_t kProfileLabel = gpu_profile::Label("present and overlays");
  gpu_profile::Mark(s, kProfileLabel);
  plume::RenderCommandList *cmd = s.command_list;
  plume::RenderTexture *back = s.swap_chain->getTexture(image_index);
  plume::RenderFramebuffer *back_fb = s.swap_framebuffers[image_index].get();
#if defined(__ANDROID__)
  // mk9-lauta (2026-12-25): the picture's size as it is seen, how the panel has it turned, and the window it fills
  uint32_t out_w = s.swap_chain->getWidth(), out_h = s.swap_chain->getHeight(), window_w = 0, window_h = 0;
  const uint32_t turn = plume::VulkanSwapChainTurn(s.swap_chain.get(), window_w, window_h);
  if (TurnSwaps(turn))
    std::swap(out_w, out_h);
#else
  const uint32_t out_w = s.swap_chain->getWidth();
  const uint32_t out_h = s.swap_chain->getHeight();
  constexpr uint32_t turn = 0, window_w = 0, window_h = 0;
#endif

  cmd->barriers(plume::RenderBarrierStage::GRAPHICS,
                plume::RenderTextureBarrier(back, plume::RenderTextureLayout::COLOR_WRITE));
  cmd->setFramebuffer(back_fb);
  const bool scan_out = image && image->texture && image->descriptor != kInvalidDescriptor;
  // Letterbox bars (and the whole output when there is no guest image). banjo-nx (2026-10-19, GPU): not when the
  // frame covers the whole output, where the scan-out writes every pixel the clear would.
  bool covers = false;
  if (scan_out) {
    const FrameFit fit = FitFrame(out_w, out_h, image->source_width ? image->source_width : image->width,
                                  image->source_height ? image->source_height : image->height);
    covers = fit.viewport.x <= 0.0f && fit.viewport.y <= 0.0f && fit.viewport.x + fit.viewport.width >= float(out_w) &&
             fit.viewport.y + fit.viewport.height >= float(out_h);
  }
  // mk9-lauta (2026-12-23): a GPU that draws by tiles clears them for nothing, and reads an older frame into them if not.
  if (!covers || s.tile_passes)
    cmd->clearColor(0, plume::RenderColor(0.0f, 0.0f, 0.0f, 1.0f));

  if (scan_out)
    RecordScanOut(s, *image, out_w, out_h, turn, window_w, window_h);

  cmd->setViewports(TurnViewport(turn, out_w, out_h, plume::RenderViewport(0.0f, 0.0f, float(out_w), float(out_h))));
  cmd->setScissors(TurnRect(turn, out_w, out_h, plume::RenderRect(0, 0, int32_t(out_w), int32_t(out_h))));
  // The SDK's own menus, then reNut's overlay over them.
  if (s.overlay_hook)
    s.overlay_hook(cmd, back_fb, out_w, out_h, turn);
  overlay::DrawLocked(cmd, out_w, out_h, turn);

  cmd->setFramebuffer(nullptr);
  cmd->barriers(plume::RenderBarrierStage::GRAPHICS,
                plume::RenderTextureBarrier(back, plume::RenderTextureLayout::PRESENT));

  plume::RenderCommandSemaphore *present_semaphore = s.present_semaphores[image_index].get();
  detail::SubmitAndAdvance(s, acquire, present_semaphore);
  plume::RenderCommandSemaphore *waits[] = {present_semaphore};
  bool presented;
  {
    // With vsync the present can hold until the display takes a frame.
    render_thread::WaitScope wait;
    presented = s.swap_chain->present(image_index, waits, 1);
  }
  if (!presented)
    s.resize_requested.store(true, std::memory_order_release);
  mk9::start_guard::Presented(scan_out);  // mk9-lauta (2026-12-25)
#if defined(__ANDROID__)
  // mk9-lauta (2026-12-26): the logo over the screen goes with the first picture that has something in it (what the game
  // gives before it is black), or after ten seconds of them
  static uint32_t black = 600;
  if (black && (--black == 0 || g_draws_made > 0 || overlay::HasPicture())) {
    black = 0;
    mk9::platform::PictureShown(true);
  }
#endif
}

} // namespace

namespace {

// A guest that has not presented for this long is stalled (loading, movie
// decode); the UI pump then presents the overlay on its own.
constexpr int64_t kGuestStallMs = 100;

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

} // namespace

// banjo-nx (2026-10-19, latency batch 3): the fences of the last guest presents' frames, as copies (the slot's fence is
// re-armed two frames later), for the display thread (renut_engine/display_sync.cpp) to test without waiting. Its own
// mutex: the render thread holds State().mutex for whole frames.
namespace {
constexpr uint32_t kPresentFences = 8;
struct PresentFence {
  uint64_t index = 0;
#if defined(PLUME_DEKO3D)
  plume::Deko3DFenceCopy fence;
#endif
};
std::mutex g_present_fence_mutex;
PresentFence g_present_fences[kPresentFences];
std::atomic<uint64_t> g_present_count{0};
} // namespace

void Video::SetGammaRamp(const uint8_t *big_endian_words) {
  GammaRamp &g = g_gamma;
  if (!big_endian_words || (g.seen_any && std::memcmp(g.seen, big_endian_words, sizeof(g.seen)) == 0))
    return;
  // A device that has no ramp yet (all zero) would black the picture out: the emulated display starts linear.
  bool any = false;
  for (uint32_t i = 0; i < sizeof(g.seen) && !any; ++i)
    any = big_endian_words[i] != 0;
  if (!any)
    return;
  std::memcpy(g.seen, big_endian_words, sizeof(g.seen));
  g.seen_any = true;
  {
    std::lock_guard lock(g.mutex);
    std::memcpy(g.words, big_endian_words, sizeof(g.words));
  }
  g.version.fetch_add(1, std::memory_order_acq_rel);
}

uint64_t Video::PresentCount() {
  return g_present_count.load(std::memory_order_acquire);
}

int Video::PresentDone(uint64_t index) {
#if defined(PLUME_DEKO3D)
  if (!index || index > g_present_count.load(std::memory_order_acquire))
    return -1;
  plume::Deko3DFenceCopy fence;
  {
    // Copied out: the test (an ioctl) runs without the mutex the render thread takes at every present.
    std::lock_guard lock(g_present_fence_mutex);
    const PresentFence &p = g_present_fences[index % kPresentFences];
    if (p.index != index)
      return 1;  // older than the ring: long finished (two frames in flight)
    fence = p.fence;
  }
  return plume::Deko3DFenceCopyDone(fence) ? 1 : 0;
#else
  (void)index;
  return -1;
#endif
}

void Video::Present(const PresentImage *image) {
  auto &s = State();
  if (s.shutting_down.load(std::memory_order_acquire))
    return;
  std::lock_guard lock(s.mutex);
  if (!s.host_ready || s.shutting_down.load(std::memory_order_acquire))
    return;
  PresentLocked(s, image);
  s.last_guest_present_ms.store(NowMs(), std::memory_order_release);
  detail::LatencyTrimLocked(s);  // banjo-nx (2026-10-20, input latency, banjo_deko3d_latency_trim)
  {
    // The frame just submitted: the slot before the one SubmitAndAdvance moved to.
    std::lock_guard fence_lock(g_present_fence_mutex);
    const uint64_t index = g_present_count.load(std::memory_order_relaxed) + 1;
    PresentFence &p = g_present_fences[index % kPresentFences];
    p.index = index;
#if defined(PLUME_DEKO3D)
    p.fence = plume::Deko3DCopyFence(s.fences[(s.frame + kFramesInFlight - 1) % kFramesInFlight].get());
#endif
    g_present_count.store(index, std::memory_order_release);
  }
}

void Video::PresentOverlayOnly() {
  auto &s = State();
  if (s.shutting_down.load(std::memory_order_acquire))
    return;
  const int64_t now = NowMs();
  if (s.guest_ready &&
      now - s.last_guest_present_ms.load(std::memory_order_acquire) < kGuestStallMs)
    return;
  // The render thread holds the mutex while it waits on the UI thread for the
  // overlay, so never block on it here.
  std::unique_lock lock(s.mutex, std::try_to_lock);
  if (!lock.owns_lock() || !s.host_ready || s.shutting_down.load(std::memory_order_acquire))
    return;
  // mk9-lauta (2026-11-10): never inside a guest frame. The render thread takes the mutex for each piece of work, so a
  // stall's present could come between two of a frame's draws (a list open: GPU work recorded since the last
  // present): it submitted half the frame, moved to the next slot (whose drain let the slot the frame had begun in be
  // reused while the frame's other half still read its uploads) and showed what the front buffer held then. In online
  // fights a frame waits for the other player's inputs, and a slow PC's frame takes over 100 ms by itself: frames
  // with the 3D scene black under the HUD and others with huge magenta and yellow triangles, the "flickering", "green
  // lights" and "texture bugs" of the 0.2.0 testers (reproduced at ~200 ms with a slow GPU: 31 black frames and 2 of
  // garbage in 900). Between frames (a stall at a frame's start, a load) it presents as before.
  if (s.guest_ready && s.list_open)
    return;
  // banjo-nx (2026-10-19, the colour flash): while the guest stalls (loading) with nothing of the overlay to show,
  // nothing is presented: the display keeps the last frame, as the console's does. The re-present of the last front
  // buffer showed whatever that texture held by then, and the game may free or remake it while it loads: on deko3d a
  // new image's memory is not cleared (Vulkan's came zeroed), a full-screen frame of other data. With the overlay up
  // the last frame is presented under it, but only from a texture a resolve wrote (else the overlay on black).
  // banjo_renut_stall_present = true: as before.
  // mk9-lauta (2026-12-22): that looked only at the SDK's own menus. In a session, the game waiting for a player whose
  // game had closed left the picture still for 20 s: neither the "no word from" warning with its way out nor the menu
  // (F1) was ever on the display. Our overlay's frame is presented too, each time it is not the one already there.
  if (s.guest_ready && !banjo::renut_gpu::StallPresentOn() && !OverlayDrawer::HasLatest() && !overlay::HasNews())
    return;
  PresentImage image =
      s.guest_ready && s.last_front_buffer ? FrontBufferImageLocked(s.last_front_buffer) : PresentImage{};
  if (image.texture && !banjo::renut_gpu::StallPresentOn() && !FrontBufferWrittenLocked(s.last_front_buffer))
    image = PresentImage{};
  PresentLocked(s, image.texture ? &image : nullptr);
}

bool CaptureFrame(rex::ui::RawImage &out, int timeout_ms) {
  FrameCapture &c = g_capture;
  std::unique_lock lock(c.mutex);
  const uint64_t ticket = c.requested.fetch_add(1, std::memory_order_acq_rel) + 1;
  if (!c.cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&] { return c.served >= ticket; }) || !c.ok)
    return false;
  out = c.image;
  return true;
}

// sa2-nx (2026-10-20): the two halves (banjo_renut_capture.h).
uint64_t RequestFrameCapture() {
  return g_capture.requested.fetch_add(1, std::memory_order_acq_rel) + 1;
}

bool WaitFrameCapture(uint64_t ticket, rex::ui::RawImage &out, int timeout_ms) {
  FrameCapture &c = g_capture;
  std::unique_lock lock(c.mutex);
  if (!c.cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&] { return c.served >= ticket; }) || !c.ok ||
      c.served != ticket)
    return false;
  out = c.image;
  return true;
}

namespace overlay {

bool FramePointToOutput(float u, float v, float *x, float *y) {
  std::lock_guard lock(g_placement_mutex);
  const Placement &p = g_placement;
  if (!p.known || p.visible_u <= 0.0f || p.visible_v <= 0.0f)
    return false;
  // the part of the frame shown is centred: (1 - visible) / 2 of it is trimmed from each edge
  *x = p.x + (u - (1.0f - p.visible_u) * 0.5f) / p.visible_u * p.w;
  *y = p.y + (v - (1.0f - p.visible_v) * 0.5f) / p.visible_v * p.h;
  return true;
}

float FrameHeightInOutput() {
  std::lock_guard lock(g_placement_mutex);
  return g_placement.known && g_placement.visible_v > 0.0f ? g_placement.h / g_placement.visible_v : 0.0f;
}

} // namespace overlay

} // namespace renut::gpu
