/**
 * @file    gpu/backend/video.cpp
 * @brief   Device creation, bindless tables, resource retirement and command
 *          list management for the native renderer.
 */
#include "mk9_renderer_start.h"  // mk9-lauta (2026-11-11): the renderer's start, watched
#include "mk9_gpu_driver_android.h"  // mk9-lauta (2026-12-16): Turnip on an Adreno that needs it
#include "mk9_start_guard.h"  // mk9-lauta (2026-12-25): a phone's start, watched
#if defined(__ANDROID__)
#include "online/i18n.h"
#endif
#include "renut_engine/gpu/backend/video.h"

#include <cstdio>
#include <mutex>
#include <deque>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <system_error>
#include <vector>
#include <atomic>
#include <chrono>  // banjo-nx (2026-10-20): banjo_deko3d_latency_trim
#include <string>
#include <thread>
#include <utility>
#include <fmt/format.h>
#if defined(__ANDROID__)
#include <SDL3/SDL_messagebox.h>  // mk9-lauta (2026-12-16): the error dialog
#endif

#if defined(_WIN32)
#include <io.h>
#include <share.h>
#endif

#include <plume_render_interface.h>
#include <plume_render_interface_builders.h>
#if defined(_WIN32)
#include <plume_d3d11.h>  // mk9-lauta (2026-11-16): the Direct3D 11 back end's bindings
#endif

#include "renut_engine/perf/frame_stats.h"
#include "renut_engine/gpu/backend/backend.h"
#include "renut_engine/gpu/backend/gpu_profile.h"
#include "renut_engine/gpu/log.h"
#include "renut_engine/gpu/backend/native_window.h"
#include "renut_engine/gpu/render/pipeline.h"
#include "renut_engine/gpu/render/format.h"  // mk9-lauta (2026-12-15): SetHostBlockCompression
#include "renut_engine/gpu/render/surfaces.h"  // mk9-lauta (2026-12-25): ResolutionScale
#include "renut_engine/gpu/render/draw.h"      // mk9-lauta (2026-12-25): g_draws_made
#include "renut_engine/gpu/backend/render_thread.h"
#include "renut_engine/gpu/backend/video_internal.h"
#include "renut_engine/gpu/banjo_renut_tuning.h"
#include "renut_engine/gpu/banjo_renut_record.h"  // banjo-nx (package 28b): banjo_renut_record_worker
#include <rex/system.h>
#include <rex/frame_latency.h>  // banjo-nx (2026-10-20): the latency probe's "input -> GPU done"
#include <rex/cvar.h>  // sa2-nx (2026-10-20): sa2_renut_double_buffer
#include <rex/logging.h>  // mk9-lauta (2026-12-16): FlushLogging
#if defined(PLUME_DEKO3D)
#include <plume_deko3d.h>  // banjo-nx (2026-10-20, banjo_deko3d_latency_trim): fence copies
#endif

#if defined(__ANDROID__)
#include "host_shaders/overlay_vs.spirv.h"  // mk9-lauta (2026-12-25): present_turned_pipeline
#include "renut_engine/gpu/backend/output_turn.h"
#include "renut_engine/gpu/sa2_renut_pacing.h"  // ChooseOutput
#endif
#include "host_shaders/depth_resolve_ms_ps.spirv.h"
#include "host_shaders/depth_resolve_ps.spirv.h"
#include "host_shaders/present_ps.spirv.h"
#include "host_shaders/present_vs.spirv.h"
#include "host_shaders/rectangle_list_gs.spirv.h"
#include "host_shaders/point_sprite_gs.spirv.h"
#include "host_shaders/stream_convert_cs.spirv.h"
#include "host_shaders/target_readback_cs.spirv.h"
#include "host_shaders/texture_mip_ps.spirv.h"
#include "host_shaders/resolve_copy_ps.spirv.h"
#if defined(PLUME_DEKO3D)  // banjo-nx (2026-10-17): the deko3d back end's (tools/deko3d_host_shader.py)
#include "host_shaders/depth_resolve_ms_ps.deko3d.h"
#include "host_shaders/depth_resolve_ps.deko3d.h"
#include "host_shaders/present_ps.deko3d.h"
#include "host_shaders/present_vs.deko3d.h"
#include "host_shaders/rectangle_list_gs.deko3d.h"
#include "host_shaders/point_sprite_gs.deko3d.h"
#include "host_shaders/stream_convert_cs.deko3d.h"
#include "host_shaders/target_readback_cs.deko3d.h"
#include "host_shaders/texture_mip_ps.deko3d.h"
#include "host_shaders/resolve_copy_ps.deko3d.h"
#endif
#if defined(_WIN32)
#include "host_shaders/depth_resolve_ms_ps.dxil.h"
#include "host_shaders/depth_resolve_ps.dxil.h"
#include "host_shaders/present_ps.dxil.h"
#include "host_shaders/present_vs.dxil.h"
#include "host_shaders/rectangle_list_gs.dxil.h"
#include "host_shaders/point_sprite_gs.dxil.h"
#include "host_shaders/stream_convert_cs.dxil.h"
#include "host_shaders/target_readback_cs.dxil.h"
#include "host_shaders/texture_mip_ps.dxil.h"
#include "host_shaders/resolve_copy_ps.dxil.h"
// mk9-lauta (2026-11-16): Direct3D 11's (FXC: const BYTE arrays, windows.h's type)
typedef unsigned char BYTE;
#include "host_shaders/depth_resolve_ms_ps.dxbc.h"
#include "host_shaders/depth_resolve_ps.dxbc.h"
#include "host_shaders/present_ps.dxbc.h"
#include "host_shaders/present_vs.dxbc.h"
#include "host_shaders/rectangle_list_gs.dxbc.h"
#include "host_shaders/point_sprite_gs.dxbc.h"
#include "host_shaders/stream_convert_cs.dxbc.h"
#include "host_shaders/target_readback_cs.dxbc.h"
#include "host_shaders/texture_mip_ps.dxbc.h"
#include "host_shaders/resolve_copy_ps.dxbc.h"
#endif

REXCVAR_DECLARE(std::string, renut_gpu_adapter);  // backend.cpp

REXCVAR_DEFINE_DOUBLE(mk9_test_slow_gpu, 0.0, "MK9/Diagnostics",
                      "A test: each frame's picture is ready as late as with a GPU that takes this many ms for one at "
                      "720p (a quarter of them the same at any resolution), which its measured times say too. 0: off")
    .range(0.0, 500.0);

REXCVAR_DEFINE_BOOL(sa2_renut_double_buffer, false, "SA2/Renderer",
                    "Renut's renderer: a swapchain of 2 images instead of 3 (input latency: a finished frame is shown at "
                    "the next refresh instead of queueing behind one already waiting). Off by default: a frame that "
                    "misses a refresh then waits a whole one, which hurts where frames are close to the budget (split "
                    "screen). Takes effect at start")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace renut::gpu {

// mk9-lauta (2026-12-26): the phones' build: their GPUs all draw by tiles.
#if defined(__ANDROID__)
constexpr bool kPhone = true;
#else
constexpr bool kPhone = false;
#endif

// banjo-nx (2026-10-19, CPU proposal 5): State() is inline (video.h): a load of this pointer, set by the first call.
VideoState *g_state = nullptr;

VideoState &StateSlow() {
  static VideoState s;
  g_state = &s;
  return s;
}

namespace {

// mk9-lauta (2026-12-22): the utility layout where each draw binds a set of its own (render/draw_sets.h).
bool BuildPerDrawUtilityLayout(VideoState &s) {
  plume::RenderPipelineLayoutBuilder layout;
  layout.begin(false, true);
  layout.addDescriptorSet(draw_sets::UtilityBuilder());
  layout.addPushConstant(0, 2, sizeof(UtilityPush),
                         plume::RenderShaderStageFlag::VERTEX | plume::RenderShaderStageFlag::PIXEL);
  layout.end();
  s.utility_layout = layout.create(s.device.get());
  if (!s.utility_layout)
    RGPU_ERROR("Utility pipeline layout creation failed");
  return s.utility_layout != nullptr;
}

bool BuildUtilityLayout(VideoState &s) {
  s.texture_slot_used.assign(kTextureDescriptorCount, false);
  s.sampler_slot_used.assign(kSamplerDescriptorCount, false);
  s.texture_slot_used[kNullTextureSlot] = true;
  s.sampler_slot_used[kLinearClampSamplerSlot] = true;
  s.sampler_slot_used[kPointClampSamplerSlot] = true;
  if (draw_sets::PerDraw())
    return BuildPerDrawUtilityLayout(s);

  plume::RenderDescriptorSetBuilder textures;
  textures.begin();
  textures.addTexture(0, kTextureDescriptorCount);
  textures.end(true, kTextureDescriptorCount);

  plume::RenderDescriptorSetBuilder samplers;
  samplers.begin();
  samplers.addSampler(0, kSamplerDescriptorCount);
  samplers.end(true, kSamplerDescriptorCount);

  // The two bindless tables are created once and shared by every layout that
  // includes them (plume's D3D12 backend draws sets from one global heap).
  s.texture_set = textures.create(s.device.get());
  s.sampler_set = samplers.create(s.device.get());
  if (IsVulkan())
    s.draw_table_set = draw_sets::TableBuilder().create(s.device.get());
  if (!s.texture_set || !s.sampler_set || (IsVulkan() && !s.draw_table_set)) {
    RGPU_ERROR("Bindless descriptor set creation failed");
    return false;
  }

  plume::RenderPipelineLayoutBuilder layout;
  layout.begin(false, true);
  layout.addDescriptorSet(textures);  // set 0 -> t0, space0
  layout.addDescriptorSet(samplers);  // set 1 -> s0, space1
  // banjo-nx (2026-10-18): the bindless table again, read as uint (the depth resolve's stencil views).
  layout.addDescriptorSet(textures);  // set 2 -> t0, space2
  layout.addPushConstant(0, 2, sizeof(UtilityPush),
                         plume::RenderShaderStageFlag::VERTEX |
                             plume::RenderShaderStageFlag::PIXEL);  // b0, space2
  layout.end();
  s.utility_layout = layout.create(s.device.get());
  if (!s.utility_layout) {
    RGPU_ERROR("Utility pipeline layout creation failed");
    return false;
  }
#if defined(_WIN32)
  if (IsD3D11()) {
    // mk9-lauta (2026-11-16, docs/renderer/d3d11.md): Direct3D 11 has no descriptor tables: the back end binds the
    // views and the sampler the push constants name (shaders/host/utility.hlsli RENUT_D3D11): t0 the texture, s0 its
    // sampler, t1 the gamma ramp (present_ps: param1's bits). mk9-lauta (2026-12-23): t2 the stencil the depth resolve
    // reads, by the index it has where the others have the sampler's (a shader gets the registers it declares).
    const plume::D3D11TableBinding bindings[] = {
        {plume::D3D11TableBinding::Kind::SRV, 0, 0, 0, uint32_t(offsetof(UtilityPush, texture_index)), 0xFFFFFFFFu},
        {plume::D3D11TableBinding::Kind::SAMPLER, 0, 1, 0, uint32_t(offsetof(UtilityPush, sampler_index)), 0xFFFFFFFFu},
        {plume::D3D11TableBinding::Kind::SRV, 1, 0, 0, uint32_t(offsetof(UtilityPush, param1)), 0xFFFFFFFFu},
        {plume::D3D11TableBinding::Kind::SRV, 2, 0, 0, uint32_t(offsetof(UtilityPush, sampler_index)), 0xFFFFFFFFu},
    };
    plume::D3D11SetTableBindings(s.utility_layout.get(), bindings, uint32_t(std::size(bindings)));
  }
#endif
  return true;
}

bool BuildSamplers(VideoState &s) {
  plume::RenderSamplerDesc linear;
  linear.minFilter = plume::RenderFilter::LINEAR;
  linear.magFilter = plume::RenderFilter::LINEAR;
  linear.mipmapMode = plume::RenderMipmapMode::LINEAR;
  linear.addressU = linear.addressV = linear.addressW = plume::RenderTextureAddressMode::CLAMP;
  s.linear_clamp_sampler = s.device->createSampler(linear);

  plume::RenderSamplerDesc point = linear;
  point.minFilter = plume::RenderFilter::NEAREST;
  point.magFilter = plume::RenderFilter::NEAREST;
  point.mipmapMode = plume::RenderMipmapMode::NEAREST;
  s.point_clamp_sampler = s.device->createSampler(point);

  if (!s.linear_clamp_sampler || !s.point_clamp_sampler) {
    RGPU_ERROR("Sampler creation failed");
    return false;
  }
  Video::SetSamplerSlotLocked(kLinearClampSamplerSlot, s.linear_clamp_sampler.get());
  Video::SetSamplerSlotLocked(kPointClampSamplerSlot, s.point_clamp_sampler.get());
  return true;
}

bool BuildNullTexture(VideoState &s) {
  constexpr auto kFormat = plume::RenderFormat::R8G8B8A8_UNORM;
  s.null_texture = s.device->createTexture(plume::RenderTextureDesc::Texture2D(1, 1, 1, kFormat));
  s.null_texture_3d =
      s.device->createTexture(plume::RenderTextureDesc::Texture3D(1, 1, 1, 1, kFormat));
  s.null_texture_cube = s.device->createTexture(plume::RenderTextureDesc::Texture(
      plume::RenderTextureDimension::TEXTURE_2D, 1, 1, 1, 1, 6, kFormat,
      plume::RenderTextureFlag::CUBE));
  if (!s.null_texture || !s.null_texture_3d || !s.null_texture_cube) {
    RGPU_ERROR("Null texture creation failed");
    return false;
  }
  s.null_texture->setName("renut null texture");
  s.null_texture_3d->setName("renut null texture 3d");
  s.null_texture_cube->setName("renut null texture cube");
  s.null_texture_view =
      s.null_texture->createTextureView(plume::RenderTextureViewDesc::Texture2D(kFormat));
  s.null_texture_3d_view =
      s.null_texture_3d->createTextureView(plume::RenderTextureViewDesc::Texture3D(kFormat));
  s.null_texture_cube_view =
      s.null_texture_cube->createTextureView(plume::RenderTextureViewDesc::TextureCube(kFormat));
  if (!s.null_texture_view || !s.null_texture_3d_view || !s.null_texture_cube_view)
    return false;
  // Every slot starts pointing at the 2D one, so a stale index still reads a
  // live (zero) descriptor. Contents are uploaded on the first command list.
  for (uint32_t i = 0; i < kTextureDescriptorCount; ++i)
    Video::SetTextureSlotLocked(i, s.null_texture.get(), s.null_texture_view.get());
  Video::SetTextureSlotLocked(kNullTexture3DSlot, s.null_texture_3d.get(), s.null_texture_3d_view.get());
  Video::SetTextureSlotLocked(kNullTextureCubeSlot, s.null_texture_cube.get(), s.null_texture_cube_view.get());
  s.texture_slot_used[kNullTexture3DSlot] = true;
  s.texture_slot_used[kNullTextureCubeSlot] = true;
  if (draw_sets::PerDraw()) {
    // mk9-lauta (2026-12-22): a set of a draw's own has a texture in every place, read or not: this in the stencil's
    constexpr auto kUintFormat = plume::RenderFormat::R8G8B8A8_UINT;
    s.null_texture_uint = s.device->createTexture(plume::RenderTextureDesc::Texture2D(1, 1, 1, kUintFormat));
    if (s.null_texture_uint)
      s.null_texture_uint_view =
          s.null_texture_uint->createTextureView(plume::RenderTextureViewDesc::Texture2D(kUintFormat));
    if (!s.null_texture_uint_view)
      return false;
    s.null_texture_uint->setName("renut null texture uint");
    Video::SetTextureSlotLocked(kNullTextureUintSlot, s.null_texture_uint.get(), s.null_texture_uint_view.get());
    s.texture_slot_used[kNullTextureUintSlot] = true;
  }
  // banjo-nx (2026-10-17): banjo_renut_diag_poison_slots, a test of the eviction rules.
  if (banjo::renut_gpu::PoisonSlotsOn()) {
    s.poison_texture = s.device->createTexture(plume::RenderTextureDesc::Texture2D(1, 1, 1, kFormat));
    if (s.poison_texture) {
      s.poison_texture->setName("banjo-nx poison texture");
      s.poison_texture_view =
          s.poison_texture->createTextureView(plume::RenderTextureViewDesc::Texture2D(kFormat));
    }
    if (!s.poison_texture_view)
      s.poison_texture.reset();
  }
  return true;
}

// Zero-fills the null textures (every subresource is a single texel).
bool InitializeNullTextures(VideoState &s) {
  UploadAllocation zero = s.uploads[s.frame].Allocate(256, 512);
  if (!zero)
    return false;
  std::memset(zero.cpu, 0, 256);
  plume::RenderCommandList *cmd = s.command_list;
  plume::RenderTexture *textures[] = {s.null_texture.get(), s.null_texture_3d.get(),
                                      s.null_texture_cube.get(), s.null_texture_uint.get()};
  const uint32_t slices[] = {1, 1, 6, 1};
  for (uint32_t t = 0; t < (s.null_texture_uint ? 4u : 3u); ++t) {
    cmd->barriers(plume::RenderBarrierStage::COPY,
                  plume::RenderTextureBarrier(textures[t], plume::RenderTextureLayout::COPY_DEST));
    for (uint32_t slice = 0; slice < slices[t]; ++slice) {
      cmd->copyTextureRegion(plume::RenderTextureCopyLocation::Subresource(textures[t], 0, slice),
                             plume::RenderTextureCopyLocation::PlacedFootprint(
                                 zero.ref.ref, plume::RenderFormat::R8G8B8A8_UNORM, 1, 1, 1, 64,
                                 zero.ref.offset));
    }
    cmd->barriers(plume::RenderBarrierStage::GRAPHICS,
                  plume::RenderTextureBarrier(textures[t], plume::RenderTextureLayout::SHADER_READ));
  }
  // banjo-nx: the poison texture's one texel, magenta and opaque.
  if (s.poison_texture) {
    UploadAllocation magenta = s.uploads[s.frame].Allocate(256, 512);
    if (!magenta)
      return false;
    const uint8_t texel[4] = {0xFF, 0x00, 0xFF, 0xFF};
    std::memset(magenta.cpu, 0, 256);
    std::memcpy(magenta.cpu, texel, sizeof(texel));
    cmd->barriers(plume::RenderBarrierStage::COPY,
                  plume::RenderTextureBarrier(s.poison_texture.get(), plume::RenderTextureLayout::COPY_DEST));
    cmd->copyTextureRegion(plume::RenderTextureCopyLocation::Subresource(s.poison_texture.get(), 0, 0),
                           plume::RenderTextureCopyLocation::PlacedFootprint(
                               magenta.ref.ref, plume::RenderFormat::R8G8B8A8_UNORM, 1, 1, 1, 64,
                               magenta.ref.offset));
    cmd->barriers(plume::RenderBarrierStage::GRAPHICS,
                  plume::RenderTextureBarrier(s.poison_texture.get(), plume::RenderTextureLayout::SHADER_READ));
  }
  return true;
}

bool BuildPresentPipeline(VideoState &s) {
  s.present_vs = CreateHostShader(s.device.get(), RENUT_HOST_SHADER(present_vs), "present_vs");
  s.present_ps = CreateHostShader(s.device.get(), RENUT_HOST_SHADER(present_ps), "present_ps", true);
  if (!s.present_vs || !s.present_ps)
    return false;

  plume::RenderGraphicsPipelineDesc desc;
  desc.pipelineLayout = s.utility_layout.get();
  desc.vertexShader = s.present_vs.get();
  desc.pixelShader = s.present_ps.get();
  desc.primitiveTopology = plume::RenderPrimitiveTopology::TRIANGLE_LIST;
  desc.cullMode = plume::RenderCullMode::NONE;
  desc.renderTargetCount = 1;
  desc.renderTargetFormat[0] = kSwapChainFormat;
  desc.renderTargetBlend[0] = plume::RenderBlendDesc::Copy();
  desc.depthTargetFormat = plume::RenderFormat::UNKNOWN;
  s.present_pipeline = s.device->createGraphicsPipeline(desc);
  if (!s.present_pipeline) {
    RGPU_ERROR("Present pipeline creation failed");
    return false;
  }
  s.present_pipeline->setName("renut present");
#if defined(__ANDROID__)
  // mk9-lauta (2026-12-25): with the overlay's vertices (a position, a place in the texture, a colour not used here)
  s.turned_vs = CreateHostShader(s.device.get(), RENUT_HOST_SHADER(overlay_vs), "turned_vs");
  if (s.turned_vs) {
    static const plume::RenderInputSlot slot(0, sizeof(TurnedVertex));
    const plume::RenderInputElement elements[] = {
        plume::RenderInputElement("POSITION", 0, 0, plume::RenderFormat::R32G32_FLOAT, 0, offsetof(TurnedVertex, x)),
        plume::RenderInputElement("TEXCOORD", 0, 1, plume::RenderFormat::R32G32_FLOAT, 0, offsetof(TurnedVertex, u)),
        plume::RenderInputElement("COLOR", 0, 2, plume::RenderFormat::R8G8B8A8_UNORM, 0, offsetof(TurnedVertex, color)),
    };
    desc.vertexShader = s.turned_vs.get();
    desc.inputSlots = &slot;
    desc.inputSlotsCount = 1;
    desc.inputElements = elements;
    desc.inputElementsCount = 3;
    s.present_turned_pipeline = s.device->createGraphicsPipeline(desc);
  }
  if (!s.present_turned_pipeline) {
    RGPU_ERROR("The turned present pipeline's creation failed: Android turns the picture");
    sa2::renut::ChooseOutput(false);  // (the swapchain is made again before the first frame)
  }
#endif
  return true;
}

// See depth_resolve.hlsli; present_vs draws the fullscreen triangle.
bool BuildDepthResolvePipelines(VideoState &s) {
  // banjo-nx (2026-10-18): the colour resolves drawn on deko3d (DrawResolveCopy); optional.
  s.resolve_copy_ps =
      CreateHostShader(s.device.get(), RENUT_HOST_SHADER(resolve_copy_ps), "resolve_copy_ps", true);
  s.depth_resolve_ps[0] =
      CreateHostShader(s.device.get(), RENUT_HOST_SHADER(depth_resolve_ps), "depth_resolve_ps", true);
  s.depth_resolve_ps[1] = CreateHostShader(s.device.get(), RENUT_HOST_SHADER(depth_resolve_ms_ps),
                                           "depth_resolve_ms_ps", true);
  for (uint32_t i = 0; i < 2; ++i) {
    if (!s.depth_resolve_ps[i])
      return false;
    plume::RenderGraphicsPipelineDesc desc;
    desc.pipelineLayout = s.utility_layout.get();
    desc.vertexShader = s.present_vs.get();
    desc.pixelShader = s.depth_resolve_ps[i].get();
    desc.primitiveTopology = plume::RenderPrimitiveTopology::TRIANGLE_LIST;
    desc.cullMode = plume::RenderCullMode::NONE;
    desc.renderTargetCount = 2;
    desc.renderTargetFormat[0] = kDepthResolveFormat;
    desc.renderTargetFormat[1] = kDepthResolveWordsFormat;
    desc.renderTargetBlend[0] = plume::RenderBlendDesc::Copy();
    desc.renderTargetBlend[1] = plume::RenderBlendDesc::Copy();
    desc.depthTargetFormat = plume::RenderFormat::UNKNOWN;
    s.depth_resolve_pipeline[i] = s.device->createGraphicsPipeline(desc);
    if (!s.depth_resolve_pipeline[i]) {
      RGPU_ERROR("Depth resolve pipeline creation failed");
      return false;
    }
    s.depth_resolve_pipeline[i]->setName(i ? "renut depth resolve (msaa)" : "renut depth resolve");
    // banjo-nx (2026-10-19, banjo_renut_depth_words_lazy): the depth only (the words target bound, not written).
    desc.renderTargetBlend[1].renderTargetWriteMask = 0;
    s.depth_resolve_float_pipeline[i] = s.device->createGraphicsPipeline(desc);
    if (s.depth_resolve_float_pipeline[i])
      s.depth_resolve_float_pipeline[i]->setName(i ? "renut depth resolve, depth only (msaa)"
                                                   : "renut depth resolve, depth only");
    if (s.tile_passes) {
      desc.renderTargetCount = 1;
      s.depth_resolve_alone_pipeline[i] = s.device->createGraphicsPipeline(desc);
      if (s.depth_resolve_alone_pipeline[i])
        s.depth_resolve_alone_pipeline[i]->setName(i ? "renut depth resolve, depth alone (msaa)"
                                                     : "renut depth resolve, depth alone");
    }
  }
  return true;
}

// mk9-lauta (2026-12-26): of the targets the game's frames end on, the only ones it clears the stencil of between draws.
// Optional: without it such a clear starts another pass (ClearTargets, draw.cpp).
void BuildStencilClearPipeline(VideoState &s) {
  if (!IsVulkan() || !draw_sets::ClearsRace())
    return;
  plume::RenderGraphicsPipelineDesc desc;
  desc.pipelineLayout = s.utility_layout.get();
  desc.vertexShader = s.present_vs.get();
  desc.primitiveTopology = plume::RenderPrimitiveTopology::TRIANGLE_LIST;
  desc.cullMode = plume::RenderCullMode::NONE;
  desc.renderTargetCount = 1;
  desc.renderTargetFormat[0] = plume::RenderFormat::R8G8B8A8_UNORM;
  desc.renderTargetBlend[0] = plume::RenderBlendDesc::Copy();
  desc.renderTargetBlend[0].renderTargetWriteMask = 0;
  desc.depthTargetFormat = DepthTargetFormat();
  desc.stencilEnabled = true;
  desc.stencilReadMask = desc.stencilWriteMask = 0xFF;
  desc.dynamicStencilReferenceEnabled = true;
  desc.stencilFrontFace.compareFunction = plume::RenderComparisonFunction::ALWAYS;
  desc.stencilFrontFace.failOp = desc.stencilFrontFace.passOp = desc.stencilFrontFace.depthFailOp =
      plume::RenderStencilOp::REPLACE;
  desc.stencilBackFace = desc.stencilFrontFace;
  s.stencil_clear_pipeline = s.device->createGraphicsPipeline(desc);
  if (!s.stencil_clear_pipeline) {
    RGPU_WARN("Stencil clear pipeline creation failed: such clears start another pass");
    return;
  }
  s.stencil_clear_pipeline->setName("renut stencil clear");
}

// Optional: without geometry shaders rectangle lists stay triangle lists and
// point sprites single pixels.
void BuildRectangleListShader(VideoState &s) {
  if (!s.device->getCapabilities().geometryShader) {
    RGPU_WARN("No geometry shader support; rectangle lists are drawn as triangle lists and "
              "point sprites as points");
    return;
  }
  // mk9-lauta (2026-12-22): it reads the 25 interpolators and the position
  if (!GeometryReads(s.device.get(), 26 * 4) || draw_sets::FitsShaders()) {
    RGPU_INFO("The GPU's geometry shaders read too few inputs: rectangle lists are drawn as triangle lists and point "
              "sprites as points (this game draws neither)");
    return;
  }
  // mk9-lauta (2026-12-25): point_sprite_gs reads by address, which a device made without them cannot take
  if (draw_sets::FetchesFromBuffer()) {
    RGPU_INFO("No geometry shaders: this game draws no rectangle lists and no point sprites");
    return;
  }
  s.rectangle_list_gs =
      CreateHostShader(s.device.get(), RENUT_HOST_SHADER(rectangle_list_gs), "rectangle_list_gs");
  // mk9-lauta (2026-12-22): it reads its constants with 64-bit integers; without them points stay points (this game
  // draws none)
  if (draw_sets::HostShaderTarget(false).int64)
    s.point_sprite_gs =
        CreateHostShader(s.device.get(), RENUT_HOST_SHADER(point_sprite_gs), "point_sprite_gs");
}

// See shaders/host/stream_convert_cs.hlsl.
plume::RenderDescriptorSetBuilder StreamConvertSetBuilder() {
  plume::RenderDescriptorSetBuilder buffers;
  buffers.begin();
  buffers.addReadWriteByteAddressBuffer(0, kStreamConvertBuffers);  // u0, space0
  buffers.end();
  return buffers;
}

// Optional: without it, draws that read memexport results as vertices wait
// for them on the CPU.
void BuildStreamConvertPipeline(VideoState &s) {
  // mk9-lauta (2026-12-26): not on phones: none of the pipelines this game has ever asked for exports to memory, and
  // Qualcomm's drivers before 512.503 crash with a dispatch after a draw's dynamic state on an Adreno 6xx (Godot found it)
  if (kPhone)
    return;
  plume::RenderPipelineLayoutBuilder layout;
  layout.begin(false, false);
  layout.addDescriptorSet(StreamConvertSetBuilder());
  layout.addPushConstant(0, 1, sizeof(StreamConvertPush), plume::RenderShaderStageFlag::COMPUTE);
  layout.end();
  s.stream_convert_layout = layout.create(s.device.get());
  s.stream_convert_cs =
      CreateHostShader(s.device.get(), RENUT_HOST_SHADER(stream_convert_cs), "stream_convert_cs");
  if (s.stream_convert_layout && s.stream_convert_cs) {
    s.stream_convert_pipeline = s.device->createComputePipeline(plume::RenderComputePipelineDesc(
        s.stream_convert_layout.get(), s.stream_convert_cs.get(), 64, 1, 1));
  }
  if (!s.stream_convert_pipeline) {
    RGPU_WARN("Stream conversion pipeline creation failed; draws reading memexport results as "
              "vertices wait for them");
    return;
  }
  s.stream_convert_pipeline->setName("renut stream convert");
}

// See shaders/host/target_readback_cs.hlsl.
plume::RenderDescriptorSetBuilder TargetReadbackSetBuilder() {
  plume::RenderDescriptorSetBuilder buffers;
  buffers.begin();
  buffers.addReadWriteByteAddressBuffer(0, 1);  // u0, space1
  buffers.end();
  return buffers;
}

// Optional: without it, render targets the game reads back on the CPU (photo
// mode's photos, guest/photo_capture.cpp) are not read back.
void BuildTargetReadbackPipeline(VideoState &s) {
  if (draw_sets::PerDraw() || kPhone)
    return;  // mk9-lauta (2026-12-22): it reads the table (and this game reads no render target back)
  plume::RenderDescriptorSetBuilder textures;  // the bindless table, as BuildUtilityLayout's
  textures.begin();
  textures.addTexture(0, kTextureDescriptorCount);
  textures.end(true, kTextureDescriptorCount);

  plume::RenderPipelineLayoutBuilder layout;
  layout.begin(false, false);
  layout.addDescriptorSet(textures);                    // set 0 -> t0, space0
  layout.addDescriptorSet(TargetReadbackSetBuilder());  // set 1 -> u0, space1
  layout.addPushConstant(0, 2, sizeof(TargetReadbackPush),
                         plume::RenderShaderStageFlag::COMPUTE);  // b0, space2
  layout.end();
  s.target_readback_layout = layout.create(s.device.get());
#if defined(_WIN32)
  if (IsD3D11() && s.target_readback_layout) {
    // mk9-lauta (2026-11-16): Direct3D 11: the copy's view at t0, by the push constants' index.
    const plume::D3D11TableBinding binding = {plume::D3D11TableBinding::Kind::SRV, 0, 0, 0,
                                              uint32_t(offsetof(TargetReadbackPush, texture_index)), 0xFFFFFFFFu};
    plume::D3D11SetTableBindings(s.target_readback_layout.get(), &binding, 1);
  }
#endif
  s.target_readback_cs = CreateHostShader(s.device.get(), RENUT_HOST_SHADER(target_readback_cs),
                                          "target_readback_cs");
  if (s.target_readback_layout && s.target_readback_cs) {
    s.target_readback_pipeline = s.device->createComputePipeline(plume::RenderComputePipelineDesc(
        s.target_readback_layout.get(), s.target_readback_cs.get(), 8, 8, 1));
  }
  if (!s.target_readback_pipeline) {
    RGPU_WARN("Render target readback pipeline creation failed; photos stay black");
    return;
  }
  s.target_readback_pipeline->setName("renut target readback");
}

} // namespace

namespace detail {

std::unique_ptr<plume::RenderDescriptorSet> CreateStreamConvertSet(VideoState &s) {
  return StreamConvertSetBuilder().create(s.device.get());
}

std::unique_ptr<plume::RenderDescriptorSet> CreateTargetReadbackSet(VideoState &s) {
  return TargetReadbackSetBuilder().create(s.device.get());
}

} // namespace detail

namespace detail {

bool BuildSwapChainTargets(VideoState &s) {
  s.swap_framebuffers.clear();
  s.present_semaphores.clear();
  const uint32_t count = s.swap_chain->getTextureCount();
#if defined(__APPLE__)
  SetRenderLayerDrawableSize(s.swap_chain->getWidth(), s.swap_chain->getHeight());
#endif
  for (uint32_t i = 0; i < count; ++i) {
    const plume::RenderTexture *texture = s.swap_chain->getTexture(i);
    plume::RenderFramebufferDesc desc(&texture, 1);
    auto framebuffer = s.device->createFramebuffer(desc);
    if (!framebuffer) {
      RGPU_ERROR("Swapchain framebuffer {} creation failed", i);
      s.swap_framebuffers.clear();
      return false;
    }
    s.swap_framebuffers.push_back(std::move(framebuffer));
    s.present_semaphores.push_back(s.device->createCommandSemaphore());
  }
  return count != 0;
}

void DrainSlot(VideoState &s, uint32_t slot) {
  s.retired_framebuffers[slot].clear();
  s.retired_views[slot].clear();
  s.retired_textures[slot].clear();
  s.retired_buffers[slot].clear();
  s.retired_sets[slot].clear();
  ReleaseCacheCopiesLocked(slot);
  s.exported_streams_used[slot] = 0;
  s.gpu_fetch_data_used[slot] = 0;
  s.memexport_scratch_used[slot] = 0;
  for (uint32_t index : s.retired_texture_slots[slot]) {
    if (index >= kFirstDynamicTextureSlot && index < kTextureDescriptorCount) {
      // banjo-nx: banjo_renut_diag_poison_slots points it at magenta instead.
      const bool poison = s.poison_texture != nullptr;
      Video::SetTextureSlotLocked(index, poison ? s.poison_texture.get() : s.null_texture.get(),
                                  poison ? s.poison_texture_view.get() : s.null_texture_view.get());
      if (s.texture_slot_used[index] && s.texture_slots_in_use)
        --s.texture_slots_in_use;
      s.texture_slot_used[index] = false;
    }
  }
  s.retired_texture_slots[slot].clear();
  s.uploads[slot].Reset();
}

// ---------------------------------------------------------------------------
// banjo-nx (2026-10-19): the ring cleaner (render-thread proposal 23) and the kick submits (input latency)
// ---------------------------------------------------------------------------
// The upload ring is CPU-cached memory: what the CPU wrote is cleaned to memory before the GPU reads it
// (UploadRing::Publish at a submit). At each kick, once the kick's fills are written, the ranges written since the last
// hand-off go to a thread on the background core (a clean by address reaches the line in any core's cache); a submit
// waits for the ranges its lists use, and takes over any the thread has not started (so a busy background core never
// holds the render thread up). Nothing writes a range after it is handed off: the ring only grows, and the fills of a
// kick are written before its hand-off.
// The kick submits: the list recorded up to a kick ends there (once it holds kKickSubmitDraws draws, at most
// kKickLists times a frame) and goes to the GPU at the next kick (its ranges are cleaned by then), or at the present,
// before the frame's last list; the GPU runs the commands in the order they were recorded either way.
namespace {

constexpr uint32_t kKickSubmitDraws = 200;
constexpr uint32_t kKickListsAFrame = 3;
// banjo-nx (2026-10-20, banjo_deko3d_eager_kicks): smaller lists, more of them, each submitted at its own kick.
constexpr uint32_t kEagerKickDraws = 100;
static_assert(kKickListsAFrame <= VideoState::kKickLists);

class RingCleaner {
public:
  // The ranges, cleaned in order; the ticket that Wait takes for them.
  uint64_t Enqueue(std::vector<UploadRing::Range> &&ranges) {
    if (ranges.empty())
      return 0;
    std::lock_guard lock(mutex_);
    Start();
    for (const UploadRing::Range &r : ranges)
      queue_.push_back({r, ++last_ticket_});
    const uint64_t ticket = last_ticket_;
    cv_.notify_one();
    return ticket;
  }

  // Every range up to 'ticket' (all of them for UINT64_MAX) is clean: those not started are cleaned here, and one the
  // thread is cleaning is waited for. (Tickets are in order: a range up to 'ticket' is queued, being cleaned, or done.)
  void Wait(uint64_t ticket) {
    std::unique_lock lock(mutex_);
    if (ticket == UINT64_MAX)
      ticket = last_ticket_;
    for (;;) {
      while (!queue_.empty() && queue_.front().ticket <= ticket) {
        const Job job = queue_.front();
        queue_.pop_front();
        lock.unlock();
        Clean(job.range);
        banjo::renut_gpu::CountKickSubmit(2);
        lock.lock();
      }
      if (working_ == 0 || working_ > ticket)
        return;
      render_thread::WaitScope wait;
      done_cv_.wait(lock, [&] { return working_ == 0 || working_ > ticket; });
    }
  }

private:
  struct Job {
    UploadRing::Range range;
    uint64_t ticket;
  };

  static void Clean(const UploadRing::Range &r) {
    const plume::RenderRange range(r.begin, r.end);
    r.buffer->unmap(0, &range);  // plume: cleans the range of a persistently mapped buffer
  }

  void Start() {
    if (started_)
      return;
    started_ = true;
    banjo::renut_gpu::StartLongLivedThread(
        [] { Instance().Run(); }, 64 * 1024);
  }

  void Run() {
    banjo::renut_gpu::OnBackgroundThreadStart("ring cleaner");
    std::unique_lock lock(mutex_);
    for (;;) {
      cv_.wait(lock, [this] { return !queue_.empty(); });
      const Job job = queue_.front();
      queue_.pop_front();
      working_ = job.ticket;
      lock.unlock();
      Clean(job.range);
      banjo::renut_gpu::CountKickSubmit(1);
      lock.lock();
      working_ = 0;
      done_cv_.notify_all();
    }
  }

public:
  static RingCleaner &Instance() {
    static RingCleaner cleaner;
    return cleaner;
  }

private:
  std::mutex mutex_;
  std::condition_variable cv_, done_cv_;
  std::deque<Job> queue_;
  uint64_t last_ticket_ = 0, working_ = 0;  // working_: the ticket of the range being cleaned, 0 for none
  bool started_ = false;
};

bool UseRingCleaner() {
  return IsDeko3D() && banjo::renut_gpu::RingCleanerOn();
}

// Every range written so far is clean (handed to the cleaner and waited for, the rest by Publish).
void PublishAll(VideoState &s, uint32_t slot) {
  if (UseRingCleaner()) {
    std::vector<UploadRing::Range> ranges;
    s.uploads[slot].HandOff(ranges);
    RingCleaner::Instance().Enqueue(std::move(ranges));
    RingCleaner::Instance().Wait(UINT64_MAX);
  }
  s.uploads[slot].Publish();
}

plume::RenderCommandList *SlotList(VideoState &s, uint32_t slot) {
  return s.slot_list[slot] ? s.slot_list[slot] : s.command_lists[slot].get();
}

} // namespace

namespace {

double SlowGpuTime(uint32_t slot, double measured);

// After the slot's fence has been waited: its frame's GPU time, the sum of its
// lists' spans (so the gaps where the GPU waited on the CPU are left out).
void CollectGpuTime(VideoState &s, uint32_t slot) {
  const uint32_t lists = s.timed_lists[slot];
  s.timed_lists[slot] = 0;
  plume::RenderQueryPool *pool = s.timestamps[slot].get();
  if (!pool || !lists)
    return;
  pool->queryResults();
  const uint64_t *ns = pool->getResults();
  uint64_t total = 0;
  for (uint32_t i = 0; i < lists; ++i) {
    if (ns[2 * i + 1] > ns[2 * i])
      total += ns[2 * i + 1] - ns[2 * i];
  }
  frame_stats::OnGpuFrame(SlowGpuTime(slot, double(total) / 1e6));
}

} // namespace

void BeginListTiming(VideoState &s) {
  gpu_profile::BeginList(s);
  s.timing_open = false;
  plume::RenderQueryPool *pool = s.timestamps[s.frame].get();
  uint32_t &lists = s.timed_lists[s.frame];
  if (!pool || lists >= VideoState::kTimedLists)
    return;
  // Vulkan queries are reset before they are written again, outside any
  // render pass: at the frame's first list, all of them.
  if (lists == 0)
    s.command_list->resetQueryPool(pool, 0, 2 * VideoState::kTimedLists);
  s.command_list->writeTimestamp(pool, 2 * lists);
  s.timing_open = true;
}

void EndListTiming(VideoState &s, bool last_in_frame) {
  gpu_profile::EndList(s, last_in_frame);
  plume::RenderQueryPool *pool = s.timestamps[s.frame].get();
  if (!pool || !s.timing_open)
    return;
  uint32_t &lists = s.timed_lists[s.frame];
  s.command_list->writeTimestamp(pool, 2 * lists + 1);
  ++lists;
  s.timing_open = false;
  // Vulkan returns no results while any query of the pool is unwritten.
  if (last_in_frame && IsVulkan()) {
    for (uint32_t i = 2 * lists; i < 2 * VideoState::kTimedLists; ++i)
      s.command_list->writeTimestamp(pool, i);
  }
}

// banjo-nx (2026-10-20, input latency, banjo_deko3d_latency_trim). Where the GPU is the limit, the render thread used to
// finish recording a frame long before the GPU could start it (the frame waited in the queue behind the one the GPU
// was running: about the GPU's frame time less the recording time, 30 ms and more in the heaviest scenes), and the game
// thread, released by the render thread, read its controller that much earlier than it needed to. With the key on,
// each kick submission signals a fence, and after a frame is submitted and presented the render thread waits until
// the GPU has finished all but the frame's last part (its last kick list): the next frame is recorded, and the game
// thread released, only then, while the GPU still has that last part to run. If the GPU then finishes the frame before
// the next frame sends it any work (it would sit idle), holding back stops for kTrimBackoffFrames frames.
namespace {
#if defined(PLUME_DEKO3D)
struct LatencyTrim {
  std::unique_ptr<plume::RenderCommandFence> kick_fences[kFramesInFlight][VideoState::kKickLists];
  uint32_t kick_submits[kFramesInFlight] = {};  // fenced kick submissions of the slot's frame
  plume::Deko3DFenceCopy last_kick[kFramesInFlight];  // the last of them
  plume::Deko3DFenceCopy frame_end[kFramesInFlight];  // the slot's frame's final submission
  bool sent[kFramesInFlight] = {};  // the slot's frame has sent the GPU work
  bool held_back = false;           // the frame before the open one was held back
  uint32_t backoff = 0;
  // The 10 s report's (read by the game thread without the lock).
  std::atomic<uint64_t> frames{0}, held{0}, held_us{0}, starved{0};
};
LatencyTrim g_trim;
constexpr uint32_t kTrimBackoffFrames = 60;
#endif
uint64_t g_presenting_swap = 0;                    // the guest Swap the frame being presented ends
uint64_t g_slot_swap[kFramesInFlight] = {};        // the guest Swap each slot's frame ends (0: none)
bool g_gpu_done_noted[kFramesInFlight] = {true, true};
}  // namespace

// The slot's frame's GPU work is done, the first time that is seen: the latency probe's "input -> GPU done". Seen at
// the kicks and the presents (a few ms late at most) or at the wait for the slot (exact when the wait blocked).
void NoteGpuDoneSeenLocked(uint32_t slot, bool waited) {
  if (g_gpu_done_noted[slot])
    return;
#if defined(PLUME_DEKO3D)
  if (!waited && !plume::Deko3DFenceCopyDone(g_trim.frame_end[slot]))
    return;
#else
  if (!waited)
    return;
#endif
  g_gpu_done_noted[slot] = true;
  rex::latency::NoteGpuDone(g_slot_swap[slot]);
}

#if defined(PLUME_DEKO3D)
// The slot's frame sends the GPU its first work. If the frame before was held back and the GPU has finished it, the GPU
// sat idle: no holding back for a while.
void FirstGpuWorkLocked(uint32_t slot) {
  LatencyTrim &t = g_trim;
  if (t.sent[slot])
    return;
  t.sent[slot] = true;
  const uint32_t prev = (slot + kFramesInFlight - 1) % kFramesInFlight;
  if (t.held_back && plume::Deko3DFenceCopyDone(t.frame_end[prev])) {
    t.starved.fetch_add(1, std::memory_order_relaxed);
    t.backoff = kTrimBackoffFrames;
  }
  t.held_back = false;
}
#endif

void LatencyTrimLocked(VideoState &s) {
#if defined(PLUME_DEKO3D)
  LatencyTrim &t = g_trim;
  t.frames.fetch_add(1, std::memory_order_relaxed);
  const uint32_t prev = (s.frame + kFramesInFlight - 1) % kFramesInFlight;  // the frame just submitted
  NoteGpuDoneSeenLocked((prev + kFramesInFlight - 1) % kFramesInFlight, false);
  if (!banjo::renut_gpu::LatencyTrimOn())
    return;
  if (t.backoff) {
    --t.backoff;
    return;
  }
  if (!t.kick_submits[prev])
    return;  // no kick list in the frame: nothing to wait for short of the whole frame
  const auto start = std::chrono::steady_clock::now();
  {
    render_thread::WaitScope wait;
    plume::Deko3DFenceCopyWait(t.last_kick[prev], s.device.get());
  }
  const uint64_t us = uint64_t(
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count());
  if (us >= 500) {
    t.held_back = true;
    t.held.fetch_add(1, std::memory_order_relaxed);
    t.held_us.fetch_add(us, std::memory_order_relaxed);
  }
#else
  (void)s;
#endif
}

std::string LatencyTrimReport() {
#if defined(PLUME_DEKO3D)
  LatencyTrim &t = g_trim;
  if (!banjo::renut_gpu::LatencyTrimOn())
    return {};
  const uint64_t frames = t.frames.exchange(0, std::memory_order_relaxed);
  const uint64_t held = t.held.exchange(0, std::memory_order_relaxed);
  const uint64_t held_us = t.held_us.exchange(0, std::memory_order_relaxed);
  const uint64_t starved = t.starved.exchange(0, std::memory_order_relaxed);
  return fmt::format("latency trim (banjo_deko3d_latency_trim): {} of {} frames held back {:.1f} ms on average; the "
                     "GPU ran dry after one {} times (held back no more for {} frames each)",
                     held, frames, held ? double(held_us) / 1000.0 / double(held) : 0.0, starved, kTrimBackoffFrames);
#else
  return {};
#endif
}

// mk9-lauta (2026-12-25, mk9_test_slow_gpu): a phone's GPU, played: one frame after another, each one's time by the
// resolution it is drawn at (phone_quality.h).
struct SlowGpu {
  using Clock = std::chrono::steady_clock;
  Clock::time_point ready[kFramesInFlight] = {}, busy{};
  double ms[kFramesInFlight] = {};
} g_slow_gpu;

void SlowGpuSubmitted(uint32_t slot) {  // (a frame left undrawn is not submitted: it goes with the next one)
  SlowGpu &g = g_slow_gpu;
  const double scale = ResolutionScale().Factor();
  static uint64_t draws = 0;  // a scene's: a movie or a load take next to nothing
  const bool scene = g_draws_made - std::exchange(draws, g_draws_made) >= 60;
  g.ms[slot] = scene ? REXCVAR_GET(mk9_test_slow_gpu) * (0.25 + 0.75 * scale * scale) : 0.0;
  g.busy = std::max(g.busy, SlowGpu::Clock::now()) +
           std::chrono::duration_cast<SlowGpu::Clock::duration>(std::chrono::duration<double, std::milli>(g.ms[slot]));
  g.ready[slot] = g.busy;
}

void WaitSlotLocked(VideoState &s, uint32_t slot) {
  if (!s.submitted[slot])
    return;
  NoteGpuDoneSeenLocked(slot, false);  // banjo-nx (2026-10-20): done already (seen now)
  {
    render_thread::WaitScope wait;
    s.queue->waitForCommandFence(s.fences[slot].get());
    if (g_slow_gpu.ms[slot] > 0.0)
      std::this_thread::sleep_until(g_slow_gpu.ready[slot]);
  }
  NoteGpuDoneSeenLocked(slot, true);
  s.submitted[slot] = false;
  CollectGpuTime(s, slot);
  gpu_profile::Collect(s, slot);
  // banjo-nx (2026-10-19, banjo_deko3d_kick_submit): every list of the slot's frame has run: its kick lists are free.
  s.kick_lists_used[slot] = 0;
  s.slot_list[slot] = nullptr;
}

namespace {
double SlowGpuTime(uint32_t slot, double measured) { return g_slow_gpu.ms[slot] > 0.0 ? g_slow_gpu.ms[slot] : measured; }
} // namespace

void WaitAllSubmitted(VideoState &s) {
  // Oldest slot first, so its memexport results land before newer ones.
  for (uint32_t k = 1; k <= kFramesInFlight; ++k) {
    const uint32_t i = (s.frame + k) % kFramesInFlight;
    if (s.submitted[i]) {
      WaitSlotLocked(s, i);
      CompleteMemExportsLocked(i);
      if (i != s.frame)
        DrainSlot(s, i);
    }
  }
}

void SubmitAndWaitLocked(VideoState &s) {
  if (!s.list_open)
    return;
  const uint32_t cur = s.frame;
  FinishRecordingLocked(s);
  EndListTiming(s, false);
  banjo::renut_gpu::record::Drain();  // banjo-nx (banjo_renut_record_worker): played on the real list first
  plume::RenderCommandList *current = SlotList(s, cur);
  current->end();
  PublishAll(s, cur);  // banjo-nx: banjo_renut_upload_cached (and the cleaner's ranges, 2026-10-19)
  // banjo-nx (2026-10-19, banjo_deko3d_kick_submit): the list ended at the last kick first.
  const plume::RenderCommandList *lists[] = {s.pending_list ? s.pending_list : current, current};
  const uint32_t count = s.pending_list ? 2 : 1;
  s.pending_list = nullptr;
  s.queue->executeCommandLists(lists, count, nullptr, 0, nullptr, 0, s.fences[cur].get());
  {
    render_thread::WaitScope wait;
    s.queue->waitForCommandFence(s.fences[cur].get());
  }
  s.submitted[cur] = false;
  // The slot's upload ring and retired objects stay: the rest of the frame
  // records into the same slot. banjo-nx: every list of it has run, so its first list is free again.
  s.kick_lists_used[cur] = 0;
  s.slot_list[cur] = nullptr;
  s.command_list = banjo::renut_gpu::record::Wrap(s.command_lists[cur].get());
  s.command_list->begin();
  s.list_draws = 0;
  ++s.list_generation;
  BeginListTiming(s);
}

// mk9-lauta (2026-12-25): what the frame has recorded goes to the GPU now, and the rest of it into another list of its
// slot (renut_present_own_list). The slot's fence, which the frame's last submission signals, covers this one too.
bool SubmitRecordedLocked(VideoState &s) {
  const uint32_t cur = s.frame;
  if (!s.list_open || s.kick_lists_used[cur] >= VideoState::kKickLists)
    return false;
  std::unique_ptr<plume::RenderCommandList> &next = s.kick_lists[cur][s.kick_lists_used[cur]];
  if (!next)
    next = s.queue->createCommandList();
  if (!next)
    return false;
  FinishRecordingLocked(s);
  EndListTiming(s, false);
  banjo::renut_gpu::record::Drain();
  plume::RenderCommandList *current = SlotList(s, cur);
  current->end();
  PublishAll(s, cur);
  const plume::RenderCommandList *lists[] = {current};
  s.queue->executeCommandLists(lists, 1, nullptr, 0, nullptr, 0, nullptr);
  ++s.kick_lists_used[cur];
  s.slot_list[cur] = next.get();
  s.command_list = banjo::renut_gpu::record::Wrap(next.get());
  s.command_list->begin();
  s.list_draws = 0;
  ++s.list_generation;
  BeginListTiming(s);
  return true;
}

void SubmitAndAdvance(VideoState &s, plume::RenderCommandSemaphore *wait,
                      plume::RenderCommandSemaphore *signal) {
  const uint32_t cur = s.frame;
  if (s.list_open) {
    FinishRecordingLocked(s);
    EndListTiming(s, true);
    banjo::renut_gpu::record::Drain();  // banjo-nx (banjo_renut_record_worker)
    plume::RenderCommandList *current = SlotList(s, cur);
    current->end();
    s.list_open = false;
    s.command_list = nullptr;
    PublishAll(s, cur);  // banjo-nx: banjo_renut_upload_cached (and the cleaner's ranges, 2026-10-19)
    // banjo-nx (2026-10-19, banjo_deko3d_kick_submit): the list ended at the last kick first.
    const plume::RenderCommandList *lists[] = {s.pending_list ? s.pending_list : current, current};
    const uint32_t count = s.pending_list ? 2 : 1;
    s.pending_list = nullptr;
    plume::RenderCommandSemaphore *waits[] = {wait};
    plume::RenderCommandSemaphore *signals[] = {signal};
    s.queue->executeCommandLists(lists, count, wait ? waits : nullptr, wait ? 1 : 0,
                                 signal ? signals : nullptr, signal ? 1 : 0,
                                 s.fences[cur].get());
    s.submitted[cur] = true;
    SlowGpuSubmitted(cur);
    // banjo-nx (2026-10-20, input latency): the guest Swap this frame ends, for the probe's "input -> GPU done".
    g_slot_swap[cur] = g_presenting_swap;
    g_gpu_done_noted[cur] = g_presenting_swap == 0;
#if defined(PLUME_DEKO3D)
    g_trim.frame_end[cur] = plume::Deko3DCopyFence(s.fences[cur].get());
    FirstGpuWorkLocked(cur);
#endif
  }
  g_presenting_swap = 0;

  // Record into the other slot next; the GPU keeps working on this one.
  s.frame = (cur + 1) % kFramesInFlight;
  WaitSlotLocked(s, s.frame);
  // mk9-lauta (2026-11-11): the GPU has finished frames (the slot's fence waited for), shown or not (a game started
  // minimized presents nothing): this start's API works (mk9_renderer_start.h)
  static uint32_t done = 0;
  if (done < 120 && ++done == 120) mk9::renderer_start::FramesDone();
#if defined(PLUME_DEKO3D)
  g_trim.kick_submits[s.frame] = 0;  // banjo-nx (2026-10-20, banjo_deko3d_latency_trim): the slot's new frame
  g_trim.last_kick[s.frame] = {};
  g_trim.sent[s.frame] = false;
#endif
  CompleteMemExportsLocked(s.frame);
  s.timed_lists[s.frame] = 0;
  DrainSlot(s, s.frame);
  draw_sets::AdvanceFrame();  // mk9-lauta (2026-12-26)
}

} // namespace detail

// mk9-lauta (2026-12-23): see SetVulkanTilePasses.
REXCVAR_DEFINE_BOOL(renut_vulkan_tile_passes, kPhone, "MK9/Renderer",
                    "Vulkan: what a pass clears whole as it starts is not read from memory first, which costs a phone's "
                    "GPU as much as drawing. The same picture. Takes effect after a restart")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(renut_vulkan_exact_stages, kPhone, "MK9/Renderer",
                    "Vulkan: between two passes the GPU waits only for what the second one needs of the first, so that a "
                    "phone's prepares the vertices of one while it paints the other. The same picture. Takes effect after "
                    "a restart")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(renut_vulkan_slim_device, kPhone, "MK9/Renderer",
                    "Vulkan: only what the renderer uses of the driver is turned on (no ray tracing, no "
                    "VK_EXT_robustness2, no buffer addresses where nothing reads by them). The default on phones. Takes "
                    "effect after a restart")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_STRING(renut_vulkan_scissor_passes, "auto", "MK9/Renderer",
                      "Vulkan: a scissor of part of the picture is a pass of its own: auto (Arm's GPUs of three digits, "
                      "Immortalis and G1, which did not follow one set in the middle of a pass), true or false. Takes "
                      "effect after a restart")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
// (2026-12-26: on every phone that has it: Qualcomm's drivers before 512.494 do not clear one of 32 bits, and a phone's
// GPU keeps one of 24 compressed, in half the memory. What the game draws is as exact: its depth goes from 1 near to 0
// far, and what is left of 1 after the shader's own arithmetic has steps of 24 bits already.)
REXCVAR_DEFINE_BOOL(renut_vulkan_depth24, kPhone, "MK9/Renderer",
                    "Vulkan: the depth of 24 bits with stencil, where the GPU has it (Samsung's Xclipse does not); off: the "
                    "one of 32, where it has that one (the Adreno 5xx and the PowerVR GE8320 do not). The default on phones. "
                    "Takes effect after a restart")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
// mk9-lauta (2026-12-15): BC textures (DXT1/3/5, DXT5A, DXN) on a GPU without them (all Mali and PowerVR, some Adreno
// drivers) are decoded on the CPU as they upload. (2026-12-22: where it has ASTC ones, DXT1/3/5 are rewritten as those:
// render/bc_to_astc.h, a quarter of the memory.) "astc" and "decode" do it on any GPU: tests of those paths.
REXCVAR_DEFINE_STRING(mk9_texture_bc, "auto", "MK9/Renderer",
                      "BC textures: auto (sampled by the GPU when it can, else as ASTC ones when it has those, else "
                      "decoded on the CPU), astc or decode (always so: tests)");

#if defined(__ANDROID__)
// mk9-lauta (2026-12-16; its own, 2026-12-25): a phone's device. An Adreno has two drivers, its own and Mesa's Turnip,
// which the APK brings (mk9_gpu_driver_android.h): the one this start is to use, and the other where that one makes no
// device the game can draw with. The phone's own is not even opened when Turnip is asked for: it may be the one that
// dies.
static void CreatePhoneDevice(VideoState &s, std::string *why) {
  const auto make = [&](bool turnip) {
    std::string reason;
    if (!turnip || mk9::gpu_driver::LoadTurnip(&reason)) {
      s.render_interface = CreateRenderInterface();
      if (s.render_interface)
        s.device = s.render_interface->createDevice(REXCVAR_GET(renut_gpu_adapter));
      if (!s.device)
        reason = s.render_interface ? "no device" : "no Vulkan instance";
      else if (!VulkanCanDraw(s.device.get(), &reason))
        s.device.reset();
    }
    if (s.device) {
      if (turnip)
        RGPU_INFO("Turnip on {}: the renderer runs on Mesa's driver", s.device->getDescription().name);
      return true;
    }
    RGPU_ERROR("{}: {}", turnip ? "Turnip" : "The phone's driver", reason);
    *why += (why->empty() ? "" : "; ") + std::string(turnip ? "Turnip: " : "") + reason;
    s.render_interface.reset();
    if (turnip)
      mk9::gpu_driver::UnloadTurnip();
    return false;
  };
  const bool turnip = mk9::gpu_driver::TurnipFirst();
  if (!make(turnip) && mk9::gpu_driver::MayUse(!turnip))
    make(!turnip);
  if (!s.device)
    return;
  why->clear();
  mk9::start_guard::DeviceReady(VulkanHasAddresses(s.device.get()));
}
#endif

bool Video::CreateHostDevice() {
  auto &s = State();
  std::lock_guard lock(s.mutex);
  if (s.host_ready)
    return true;

  plume::RenderWindow render_window{};
  if (!GetNativeRenderWindow(render_window))
    return false;

#if defined(_WIN32)
  // plume reports its failures (vkQueueSubmit, swapchain creation, ...) on
  // stderr, which a Windows GUI process without a console discards.
  // Opened shared (freopen_s denies other readers), so it can be read while
  // the game runs.
  if (_fileno(stderr) < 0) {
    std::error_code ec;
    std::filesystem::create_directories("logs", ec);
    FILE *file = nullptr;
    if (freopen_s(&file, "NUL", "w", stderr) == 0) {
      if (FILE *log = _fsopen("logs/plume_stderr.log", "w", _SH_DENYNO)) {
        _dup2(_fileno(log), _fileno(stderr));
        setvbuf(stderr, nullptr, _IONBF, 0);
        RGPU_INFO("plume's error messages go to logs/plume_stderr.log");
      }
    }
  }
#endif

  mk9::start_guard::BeforeDevice();  // mk9-lauta (2026-12-25): a phone's: how to use its GPU this time
  banjo::renut_gpu::BeforeDeviceCreated();  // banjo-nx: plume's pipeline cache and barriers (banjo_renut_tuning.h)
  plume::SetVulkanSlimDevice(REXCVAR_GET(renut_vulkan_slim_device), !draw_sets::WantsFetchBuffer());
  plume::SetVulkanDepth24(REXCVAR_GET(renut_vulkan_depth24));
  plume::SetVulkanExactStages(REXCVAR_GET(renut_vulkan_exact_stages));
  // mk9-lauta (2026-11-11): an API that twice in a row got no image on screen: the other one (mk9_renderer_start.h)
  mk9::renderer_start::BeforeDevice();
  std::string vulkan_why;
#if defined(__ANDROID__)
  CreatePhoneDevice(s, &vulkan_why);
#else
  s.render_interface = CreateRenderInterface();
  if (s.render_interface)
    s.device = s.render_interface->createDevice(REXCVAR_GET(renut_gpu_adapter));
  // mk9-lauta (2026-11-15): a Vulkan device this renderer cannot draw with (a Vulkan 1.1 driver without buffer device
  // addresses: the game crashed at its first upload ring) is no device
  const bool vulkan_unusable = s.device && IsVulkan() && !VulkanCanDraw(s.device.get(), &vulkan_why);
  if (vulkan_unusable) {
    RGPU_ERROR("Vulkan on {}: {}", s.device->getDescription().name, vulkan_why);
    s.device.reset();
  }
#endif
#if defined(_WIN32)
  // mk9-lauta (2026-11-15): Vulkan chosen (by the player, or by mk9_hardware for this PC) and not usable here: Direct3D
  // 12 instead, kept for the next starts (mk9_renderer_start.h VulkanUnusable)
  const bool tried_vulkan = IsVulkan();
  if (!s.device && IsVulkan()) {
    // mk9-lauta (2026-11-16): Direct3D 12, or Direct3D 11 where Direct3D 12 already failed to start on this PC
    const char *fallback = mk9::renderer_start::FallbackAfterVulkan();
    const bool to_d3d11 = std::string(fallback) == "d3d11";
    RGPU_WARN("Vulkan {}: trying {}", vulkan_unusable          ? "cannot draw this game on this device"
                                      : s.render_interface ? "device creation failed"
                                                           : "is not available",
              to_d3d11 ? "D3D11" : "D3D12");
    s.device.reset();
    s.render_interface.reset();
    ForceBackend(to_d3d11 ? Backend::D3D11 : Backend::D3D12);
    s.render_interface = CreateRenderInterface();
    if (s.render_interface)
      s.device = s.render_interface->createDevice(REXCVAR_GET(renut_gpu_adapter));
    if (s.device)
      mk9::renderer_start::VulkanUnusable(vulkan_unusable ? vulkan_why : "no Vulkan device", fallback);
  }
  // mk9-nx (2026-11-08): no Direct3D 12 on this GPU or driver: Vulkan instead (renut_gpu_backend stays as it is)
  if (!s.device && ActiveBackend() == Backend::D3D12 && !tried_vulkan) {
    RGPU_WARN("D3D12 {}: trying Vulkan", s.render_interface ? "device creation failed" : "is not available");
    s.device.reset();
    s.render_interface.reset();
    FallBackToVulkan();
    s.render_interface = CreateRenderInterface();
    if (s.render_interface)
      s.device = s.render_interface->createDevice(REXCVAR_GET(renut_gpu_adapter));
    if (s.device && !VulkanCanDraw(s.device.get(), &vulkan_why)) {
      RGPU_ERROR("Vulkan on {}: {}", s.device->getDescription().name, vulkan_why);
      s.device.reset();
    }
  }
  // mk9-lauta (2026-11-16, docs/renderer/d3d11.md): neither Direct3D 12 nor Vulkan: Direct3D 11, the last resort
  // (shader model 5.0, GPUs from 2010 on); renut_gpu_backend stays as it is
  if (!s.device && !IsD3D11()) {
    RGPU_WARN("{} did not start: trying D3D11", BackendName(ActiveBackend()));
    s.device.reset();
    s.render_interface.reset();
    ForceBackend(Backend::D3D11);
    s.render_interface = CreateRenderInterface();
    if (s.render_interface)
      s.device = s.render_interface->createDevice(REXCVAR_GET(renut_gpu_adapter));
  }
#endif
  if (!s.render_interface || !s.device) {
    RGPU_ERROR("{} {} creation failed", BackendName(ActiveBackend()),
               s.render_interface ? "device" : "render interface");
#if defined(__ANDROID__)
    // mk9-lauta (2026-12-25): with other settings first (the game starts again), while there are any
    if (mk9::start_guard::TryOthers(vulkan_why.empty() ? std::string("no Vulkan device") : vulkan_why)) {
      std::this_thread::sleep_for(std::chrono::seconds(20));  // (Android ends this process)
      std::_Exit(1);
    }
#endif
#if defined(_WIN32)
    // mk9-nx (2026-11-08): neither works: say so in the players' language instead of a black window
    rex::ShowSimpleMessageBox(
        rex::SimpleMessageBoxType::Error,
        "Tu placa de video no pudo arrancar el juego: hace falta una compatible con DirectX 11 (nivel 11_0), "
        "DirectX 12 o Vulkan 1.2 (casi todas desde 2010: NVIDIA GeForce GTX 400 o más nueva, AMD Radeon HD 5000 o "
        "más nueva, o el gráfico integrado de un Intel Core de 3.ª generación en adelante, HD 2500/4000 o más "
        "nuevo).\n\nSi la tuya es compatible, actualizá su driver desde la página de NVIDIA, AMD o Intel y volvé a "
        "abrir el juego. Si es más vieja, hace falta una placa de video aparte (sirve una usada barata, como una GTX "
        "750 Ti, una GT 1030 o una RX 550).");
    std::_Exit(1);
#elif defined(__ANDROID__)
    // mk9-lauta (2026-12-15): Android: what the phone lacks, and where the details are for the Discord. (2026-12-16: an
    // Android dialog, SDL's: the SDK's message box only wrote to stderr there, and the game closed without a word; the
    // log flushed first, so "MK9 logs" has the reason)
    {
      const std::string text = fmt::format(
          fmt::runtime(mk9::i18n::T(
              "Tu celular no pudo arrancar el juego{}.\n\nEl driver de su GPU no tiene lo que el juego necesita: Vulkan "
              "1.1 o más nuevo. Si hay una actualización del sistema, instalala y probá de nuevo.\n\nMandá los logs (el "
              "ícono \"MK9 logs\") en el Discord con el modelo del celular: así se puede ver si tiene arreglo.")),
          vulkan_why.empty() ? std::string() : " (" + vulkan_why + ")");
      RGPU_ERROR("No device: {}", vulkan_why.empty() ? std::string("no Vulkan device") : vulkan_why);
      rex::FlushLogging();
      SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "MK9 by Lauta", text.c_str(), nullptr);
    }
    mk9::start_guard::EndedWell();
    std::_Exit(1);
#elif (defined(__linux__) || defined(__APPLE__)) && !defined(__SWITCH__)
    // mk9-lauta (2026-11-15): Linux: Vulkan is the only API there; say what is missing instead of a crash or a black
    // window
    rex::ShowSimpleMessageBox(
        rex::SimpleMessageBoxType::Error,
        fmt::format("Tu placa de video no pudo arrancar el juego{}: hace falta Vulkan 1.2 con su driver (Mesa 23 o más "
                    "nuevo en AMD e Intel, el driver de NVIDIA 535 o más nuevo).\n\nActualizá el driver (en la mayoría "
                    "de las distribuciones, actualizando el sistema) y volvé a abrir el juego. El detalle quedó en la "
                    "carpeta logs.",
                    vulkan_why.empty() ? std::string() : " (" + vulkan_why + ")"));
    std::_Exit(1);
#endif
    return false;
  }
  banjo::renut_gpu::OnDeviceCreated(s.device.get());
  s.tile_passes = IsVulkan() && REXCVAR_GET(renut_vulkan_tile_passes);
  plume::SetVulkanTilePasses(s.tile_passes);
  const std::string scissor_passes = REXCVAR_GET(renut_vulkan_scissor_passes);
  const bool own_scissors = scissor_passes == "true" ||
                            (scissor_passes != "false" && MaliWithCommandStream(s.device->getDescription().name));
  plume::SetVulkanScissorPasses(IsVulkan() && own_scissors);
  if (IsVulkan() && own_scissors)
    RGPU_INFO("Passes: one for each scissor of part of the picture (renut_vulkan_scissor_passes {})", scissor_passes);
  if (s.tile_passes)
    RGPU_INFO("Passes: made for a GPU that draws by tiles");
  if (IsVulkan() && plume::VulkanDepth24())
    RGPU_INFO("Depth: of 24 bits ({})", REXCVAR_GET(renut_vulkan_depth24) ? "renut_vulkan_depth24" : "the GPU has no depth of 32 with stencil");
  // mk9-lauta (2026-12-23): another game's port with this renderer crashed on Malis and PowerVRs making several
  // pipelines at once, and stopped when it made them one by one; so do the drivers of some Adrenos
  plume::SetVulkanSerialPipelines(OnePipelineAtATime(),
                                  s.device->getDescription().vendor == plume::RenderDeviceVendor::IMAGINATION);
  if (OnePipelineAtATime())
    RGPU_INFO("Pipelines: one at a time");
  {
    const std::string choice = REXCVAR_GET(mk9_texture_bc);
    const plume::RenderDeviceCapabilities &has = s.device->getCapabilities();
    const BlockTextures textures = has.textureCompressionBC && choice != "decode" && choice != "astc"
                                       ? BlockTextures::Sampled
                                   : has.textureCompressionASTC && choice != "decode" ? BlockTextures::Astc
                                                                                      : BlockTextures::Decoded;
    SetHostBlockTextures(textures);
    RGPU_INFO("Textures: {}{}",
              textures == BlockTextures::Sampled ? "BC1-BC5 sampled by the GPU"
              : textures == BlockTextures::Astc  ? "BC1-BC3 rewritten as ASTC, BC4 and BC5 decoded on the CPU"
                                                 : "BC1-BC5 decoded on the CPU",
              textures == BlockTextures::Sampled ? ""
              : has.textureCompressionBC         ? " (mk9_texture_bc = " + choice + ")"
                                                 : " (the GPU has no BC textures)");
  }
  mk9::renderer_start::DeviceReady(IsVulkan() ? "vulkan" : IsD3D11() ? "d3d11" : "d3d12");
  SetAdapterNames(s.render_interface->getDeviceNames());  // F2's choice of graphics card
  s.backend_description =
      std::string(BackendName(ActiveBackend())) + " on " + s.device->getDescription().name;
  RGPU_INFO("Renderer: {}", s.backend_description);

  draw_sets::Start(s);  // mk9-lauta (2026-12-22): how the draws bind their textures on this device

  s.queue = s.device->createCommandQueue(plume::RenderCommandListType::DIRECT);
  if (!s.queue) {
    RGPU_ERROR("Command queue creation failed");
    return false;
  }
  for (uint32_t i = 0; i < kFramesInFlight; ++i) {
    s.command_lists[i] = s.queue->createCommandList();
    s.fences[i] = s.device->createCommandFence();
    s.acquire_semaphores[i] = s.device->createCommandSemaphore();
    if (!s.command_lists[i] || !s.fences[i] || !s.acquire_semaphores[i]) {
      RGPU_ERROR("Frame {} command objects creation failed", i);
      return false;
    }
    // banjo-nx: on Vulkan each chunk carries the draws' uniform buffer descriptor sets (upload_ring.h).
    if (!s.uploads[i].Init(s.device.get(), i == 0 ? "upload ring 0" : "upload ring 1", UsesVulkanBindings(),
                           banjo::renut_gpu::UploadCached()))
      return false;
    if (s.device->getCapabilities().queryPools)
      s.timestamps[i] = s.device->createQueryPool(2 * VideoState::kTimedLists);
  }

  // One image beyond the frames in flight, so acquiring never waits on scanout.
  // sa2-nx (2026-10-20, sa2_renut_double_buffer): two images, so a finished frame is shown at the next refresh instead
  // of queueing behind one already waiting for it; a frame that misses a refresh then waits a whole one.
  static const bool double_buffer = REXCVAR_GET(sa2_renut_double_buffer);
  const uint32_t images = double_buffer ? 2u : kFramesInFlight + 1;
  RGPU_INFO("Swapchain: {} images{}", images, double_buffer ? " (sa2_renut_double_buffer)" : "");
  s.swap_window = render_window;
  s.swap_images = images;
#if defined(__SWITCH__)
  // mk9-nx (2026-10-26, from usf4-nx): the Thorhax intro draws on the default window with a framebuffer of its own until
  // it ends (RexSwitchHoldOutput): a swapchain on that window now fails (libdeko3d ends the process). The device, the
  // queue and the render thread start now, so the game boots behind the intro; the swapchain comes at the first
  // present after RexSwitchReleaseOutput (PresentLocked), and until then frames are submitted but not shown.
  if (RexSwitchOutputHeld())
    RGPU_INFO("Swapchain: after the intro (the output is held)");
  else
#endif
  if (!detail::CreateSwapChainLocked(s))
    return false;

  if (!BuildUtilityLayout(s) || !BuildSamplers(s) || !BuildNullTexture(s) ||
      !BuildPresentPipeline(s) || !BuildDepthResolvePipelines(s) || !BuildDrawLayout(s)) {
    return false;
  }
  BuildRectangleListShader(s);
  BuildStencilClearPipeline(s);
  BuildStreamConvertPipeline(s);
  BuildTargetReadbackPipeline(s);
  // Optional: without it, scaled resolve destinations keep one level.
  s.texture_mip_ps =
      CreateHostShader(s.device.get(), RENUT_HOST_SHADER(texture_mip_ps), "texture_mip_ps", true);
  StartPipelinePrebuild();

  s.host_ready = true;
  return true;
}

namespace detail {

// The swapchain on s.swap_window (CreateHostDevice, or PresentLocked once the intro has ended: from usf4-nx).
bool CreateSwapChainLocked(VideoState &s) {
#if defined(__ANDROID__)
  // mk9-lauta (2026-12-25): turned unless it is known that the picture cannot be (the first one is made before its pipeline)
  sa2::renut::ChooseOutput(s.present_turned_pipeline != nullptr || !s.present_pipeline);
#endif
  plume::RenderSwapChainDesc swap_desc(s.swap_window, kSwapChainFormat, s.swap_images, false, kFramesInFlight);
  s.swap_chain = s.queue->createSwapChain(swap_desc);
  // plume's Vulkan swapchain is created lazily by resize().
  if (s.swap_chain && IsVulkan())
    s.swap_chain->resize();
  if (!s.swap_chain) {
    RGPU_ERROR("Swapchain creation failed");
    return false;
  }
  // banjo-nx: a window that starts minimized (window_start_minimized, the automated tests) has no
  // surface extent yet: PresentLocked builds the swapchain's targets once it has one (needsResize),
  // presenting nothing until then, as it does while minimized.
  if (s.swap_chain->isEmpty() || !BuildSwapChainTargets(s)) {
    if (s.swap_chain->getWidth() && s.swap_chain->getHeight()) {
      RGPU_ERROR("Swapchain creation failed");
      return false;
    }
    RGPU_INFO("Swapchain: the window has no size yet (minimized); presenting starts when it has one");
  }
  return true;
}

}  // namespace detail

bool Video::HostReady() {
  auto &s = State();
  std::lock_guard lock(s.mutex);
  return s.host_ready;
}

void Video::BeginShutdown() {
  auto &s = State();
  s.shutting_down.store(true, std::memory_order_release);
  StopPipelinePrebuild();
  render_thread::Stop();
  std::lock_guard lock(s.mutex);
  if (s.queue)
    detail::WaitAllSubmitted(s);
  banjo::renut_gpu::BeforeDeviceDestroyed();  // banjo-nx: the pipeline cache's last save
}

plume::RenderDevice *Video::Device() {
  return State().device.get();
}

void Video::SetGuestDevice(uint32_t device_va) {
  auto &s = State();
  std::lock_guard lock(s.mutex);
  s.guest_device.store(device_va, std::memory_order_release);
  s.guest_ready = device_va != 0;
}

uint32_t Video::GuestDevice() {
  return State().guest_device.load(std::memory_order_acquire);
}

void Video::RequestResize() {
  State().resize_requested.store(true, std::memory_order_release);
}

void Video::SetOverlayHook(OverlayHook hook) {
  auto &s = State();
  std::lock_guard lock(s.mutex);
  s.overlay_hook = std::move(hook);
}

bool Video::EnsureCommandListLocked() {
  auto &s = State();
  if (s.list_open)
    return true;
  if (!s.host_ready || s.shutting_down.load(std::memory_order_acquire))
    return false;

  // banjo-nx (banjo_renut_record_worker, package 28b): the proxy over the slot's list, played by the worker.
  s.command_list = banjo::renut_gpu::record::Wrap(detail::SlotList(s, s.frame));
  s.command_list->begin();
  s.list_open = true;
  s.list_draws = 0;  // banjo-nx (2026-10-19, banjo_deko3d_kick_submit)
  ++s.list_generation;
  detail::BeginListTiming(s);

  if (!s.null_texture_initialized)
    s.null_texture_initialized = InitializeNullTextures(s);
  return true;
}

void Video::NoteDrawLocked() {
  ++State().list_draws;
}

void Video::NotePresentingSwap(uint64_t swap) {
  detail::g_presenting_swap = swap;  // the render thread, right before the present that submits the frame
}

std::string Video::LatencyTrimReport() {
  return detail::LatencyTrimReport();  // atomics: no lock (the game thread's report)
}

void Video::KickLocked() {
  auto &s = State();
  if (!s.list_open || !IsDeko3D())
    return;
  const uint32_t cur = s.frame;
#if defined(PLUME_DEKO3D)
  // banjo-nx (2026-10-20): the frame before done? Seen at every kick (package 36i noted it only where a list went out
  // at the next kick, so with banjo_deko3d_eager_kicks "input -> GPU done" was seen later, not done later).
  detail::NoteGpuDoneSeenLocked((cur + kFramesInFlight - 1) % kFramesInFlight, false);
#endif
  // The ring written up to this kick (its fills included) to the cleaner.
  uint64_t ticket = 0;
  if (detail::UseRingCleaner()) {
    std::vector<UploadRing::Range> ranges;
    s.uploads[cur].HandOff(ranges);
    ticket = detail::RingCleaner::Instance().Enqueue(std::move(ranges));
  }
  // The list ended at the last kick: its memory is clean (its ranges were handed off then).
  if (s.pending_list) {
    if (detail::UseRingCleaner())
      detail::RingCleaner::Instance().Wait(s.pending_ticket);
    else
      s.uploads[cur].Publish();
    const plume::RenderCommandList *lists[] = {s.pending_list};
    // banjo-nx (2026-10-20, banjo_deko3d_latency_trim): a fence for each kick submission, how far the GPU has got.
    plume::RenderCommandFence *fence = nullptr;
#if defined(PLUME_DEKO3D)
    detail::LatencyTrim &t = detail::g_trim;
    if (banjo::renut_gpu::LatencyTrimOn() && t.kick_submits[cur] < VideoState::kKickLists) {
      std::unique_ptr<plume::RenderCommandFence> &f = t.kick_fences[cur][t.kick_submits[cur]];
      if (!f)
        f = s.device->createCommandFence();
      fence = f.get();
    }
#endif
    s.queue->executeCommandLists(lists, 1, nullptr, 0, nullptr, 0, fence);
#if defined(PLUME_DEKO3D)
    if (fence) {
      t.last_kick[cur] = plume::Deko3DCopyFence(fence);
      ++t.kick_submits[cur];
    }
    detail::FirstGpuWorkLocked(cur);
    detail::NoteGpuDoneSeenLocked((cur + kFramesInFlight - 1) % kFramesInFlight, false);
#endif
    s.pending_list = nullptr;
    banjo::renut_gpu::CountKickSubmit(0);
  }
  // The open list ends here when it holds enough draws; the frame goes on in a kick list of the slot.
  const bool eager = banjo::renut_gpu::EagerKicksOn();
  if (!banjo::renut_gpu::KickSubmitOn() ||
      s.list_draws < (eager ? detail::kEagerKickDraws : detail::kKickSubmitDraws) ||
      s.kick_lists_used[cur] >= (eager ? VideoState::kKickLists : detail::kKickListsAFrame))
    return;
  std::unique_ptr<plume::RenderCommandList> &next = s.kick_lists[cur][s.kick_lists_used[cur]];
  if (!next) {
    next = s.queue->createCommandList();
    if (!next)
      return;
  }
  detail::EndListTiming(s, false);
  banjo::renut_gpu::record::Drain();
  plume::RenderCommandList *current = detail::SlotList(s, cur);
  current->end();
  s.pending_list = current;
  s.pending_ticket = detail::UseRingCleaner() ? ticket : 0;
  ++s.kick_lists_used[cur];
  s.slot_list[cur] = next.get();
  s.command_list = banjo::renut_gpu::record::Wrap(next.get());
  s.command_list->begin();
  s.list_draws = 0;
  ++s.list_generation;
  detail::BeginListTiming(s);
#if defined(PLUME_DEKO3D)
  // banjo-nx (2026-10-20, banjo_deko3d_latency_trim): the frame's first list goes to the GPU at its own kick, not at
  // the next one (its memory cleaned first: the cleaner is waited for): after a frame held back, the GPU then has the
  // next frame's first part as soon as it is recorded.
  // banjo-nx (2026-10-20, banjo_deko3d_eager_kicks): every list at its own kick, so the GPU works while the render
  // thread is still replaying the frame.
  if (((banjo::renut_gpu::LatencyTrimOn() && !detail::g_trim.sent[cur]) || eager) && s.pending_list) {
    if (detail::UseRingCleaner())
      detail::RingCleaner::Instance().Wait(s.pending_ticket);
    else
      s.uploads[cur].Publish();
    detail::LatencyTrim &t = detail::g_trim;
    plume::RenderCommandFence *fence = nullptr;
    if (t.kick_submits[cur] < VideoState::kKickLists) {
      std::unique_ptr<plume::RenderCommandFence> &f = t.kick_fences[cur][t.kick_submits[cur]];
      if (!f)
        f = s.device->createCommandFence();
      fence = f.get();
    }
    const plume::RenderCommandList *lists[] = {s.pending_list};
    s.queue->executeCommandLists(lists, 1, nullptr, 0, nullptr, 0, fence);
    if (fence) {
      t.last_kick[cur] = plume::Deko3DCopyFence(fence);
      ++t.kick_submits[cur];
    }
    detail::FirstGpuWorkLocked(cur);
    s.pending_list = nullptr;
    banjo::renut_gpu::CountKickSubmit(0);
  }
#endif
}

plume::RenderCommandList *Video::CommandListLocked() {
  return State().command_list;
}

UploadRing &Video::UploadsLocked() {
  auto &s = State();
  return s.uploads[s.frame];
}

uint32_t Video::AllocateTextureSlotLocked() {
  auto &s = State();
  for (uint32_t i = kFirstDynamicTextureSlot; i < kTextureDescriptorCount; ++i) {
    if (!s.texture_slot_used[i]) {
      s.texture_slot_used[i] = true;
      ++s.texture_slots_in_use;
      return i;
    }
  }
  RGPU_ERROR("Bindless texture table full ({} slots)", kTextureDescriptorCount);
  return kInvalidDescriptor;
}

void Video::SetTextureSlotLocked(uint32_t slot, plume::RenderTexture *texture,
                                 plume::RenderTextureView *view) {
  if (slot >= kTextureDescriptorCount)
    return;
  if (draw_sets::PerDraw()) {
    draw_sets::SetTexture(slot, texture, view);
    return;
  }
  auto &s = State();
  s.texture_set->setTexture(slot, texture, plume::RenderTextureLayout::SHADER_READ, view);
  if (s.draw_table_set) {  // mk9-lauta (2026-12-22): the draws' one set: each array of theirs is a range of its own
    for (uint32_t array = 0; array < kDrawTextureArrays; ++array)
      s.draw_table_set->setTexture(kSamplerDescriptorCount + array * kTextureDescriptorCount + slot, texture,
                                   plume::RenderTextureLayout::SHADER_READ, view);
  }
}

void Video::SetSamplerSlotLocked(uint32_t slot, plume::RenderSampler *sampler) {
  if (slot >= kSamplerDescriptorCount)
    return;
  if (draw_sets::PerDraw()) {
    draw_sets::SetSampler(slot, sampler);
    return;
  }
  auto &s = State();
  s.sampler_set->setSampler(slot, sampler);
  if (s.draw_table_set)
    s.draw_table_set->setSampler(slot, sampler);
}

void Video::BindUtilityTablesLocked(plume::RenderCommandList *cmd, UtilityReads reads) {
  if (draw_sets::PerDraw())
    return;
  auto &s = State();
  cmd->setGraphicsDescriptorSet(s.texture_set.get(), 0);
  cmd->setGraphicsDescriptorSet(s.sampler_set.get(), 1);
  if (reads == UtilityReads::Depth)
    cmd->setGraphicsDescriptorSet(s.texture_set.get(), 2);  // banjo-nx: the stencil view, read as uint
}

void Video::PushUtilityLocked(plume::RenderCommandList *cmd, UtilityPush push, UtilityReads reads) {
  if (draw_sets::PerDraw()) {
    if (plume::RenderDescriptorSet *set = draw_sets::ForUtility(push, reads))
      cmd->setGraphicsDescriptorSet(set, 0);
  }
  cmd->setGraphicsPushConstants(0, &push, 0, sizeof(push));
}

uint32_t Video::TextureSlotsInUseLocked() {
  return State().texture_slots_in_use;
}

void Video::FreeTextureSlotLocked(uint32_t slot) {
  auto &s = State();
  if (slot >= kFirstDynamicTextureSlot && slot < kTextureDescriptorCount)
    s.retired_texture_slots[s.frame].push_back(slot);
}

void Video::RetireLocked(std::unique_ptr<plume::RenderTexture> texture) {
  if (texture) {
    auto &s = State();
    s.retired_textures[s.frame].push_back(std::move(texture));
  }
}

void Video::RetireLocked(std::unique_ptr<plume::RenderTextureView> view) {
  if (view) {
    auto &s = State();
    s.retired_views[s.frame].push_back(std::move(view));
  }
}

void Video::RetireLocked(std::unique_ptr<plume::RenderBuffer> buffer) {
  if (buffer) {
    auto &s = State();
    s.retired_buffers[s.frame].push_back(std::move(buffer));
  }
}

void Video::RetireLocked(std::unique_ptr<plume::RenderFramebuffer> framebuffer) {
  if (framebuffer) {
    auto &s = State();
    s.retired_framebuffers[s.frame].push_back(std::move(framebuffer));
  }
}

void Video::RetireLocked(std::unique_ptr<plume::RenderDescriptorSet> set) {
  if (set) {
    auto &s = State();
    s.retired_sets[s.frame].push_back(std::move(set));
  }
}

bool Video::UploadRGBA8Locked(plume::RenderTexture *texture, uint32_t width, uint32_t height,
                              const uint8_t *rgba) {
  auto &s = State();
  if (!s.list_open || !texture || !rgba || width == 0 || height == 0)
    return false;

  // D3D12 requires 256-byte aligned row pitches for buffer->texture copies.
  const uint32_t row_bytes = width * 4;
  const uint32_t row_pitch = (row_bytes + 255u) & ~255u;
  UploadAllocation staging = s.uploads[s.frame].Allocate(uint64_t(row_pitch) * height, 512);
  if (!staging)
    return false;
  auto *dst = static_cast<uint8_t *>(staging.cpu);
  for (uint32_t y = 0; y < height; ++y)
    std::memcpy(dst + size_t(y) * row_pitch, rgba + size_t(y) * row_bytes, row_bytes);

  s.command_list->barriers(plume::RenderBarrierStage::COPY,
                           plume::RenderTextureBarrier(texture, plume::RenderTextureLayout::COPY_DEST));
  s.command_list->copyTextureRegion(
      plume::RenderTextureCopyLocation::Subresource(texture, 0),
      plume::RenderTextureCopyLocation::PlacedFootprint(staging.ref.ref,
                                                        plume::RenderFormat::R8G8B8A8_UNORM, width,
                                                        height, 1, row_pitch / 4,
                                                        staging.ref.offset));
  s.command_list->barriers(plume::RenderBarrierStage::GRAPHICS,
                           plume::RenderTextureBarrier(texture, plume::RenderTextureLayout::SHADER_READ));
  return true;
}

} // namespace renut::gpu
