/**
 * @file    gpu/render/draw_sets.h
 * @brief   The descriptor sets of the renderer's draws on Vulkan.
 *
 * mk9-lauta (2026-12-22): the recompiled shaders name eight sets (pipeline.h): the bindless texture table four times
 * (as 2D, 3D, cube and 2D array), the samplers and three uniform buffers. Vulkan promises four, and that is what most
 * phones have (maxBoundDescriptorSets: 4 on the Adreno 600s and on the Malis with a Vulkan 1.1 driver, 7 on the newer
 * ones; docs/android/gpus.md), so the shaders' sets are renumbered when they are made (spirv_adapt.h):
 *
 *   set 0   binding 0 the samplers, 1-4 the textures as 2D, 3D, cube and 2D array
 *   set 1   the vertex shader's float constants (a dynamic uniform buffer, as the next two)
 *   set 2   the pixel shader's
 *   set 3   SharedConstants
 *
 * Set 0 is one table for every draw where the device has descriptor indexing (every PC, and the phones with a Mali
 * from the G57 on or an Adreno from the 619 on). Elsewhere each draw binds one with its own textures alone (PerDraw):
 * the fetch constant's number is its place in the sampler and 2D arrays, and the draw's one 3D, cube or stacked
 * texture is the first of its array. The sets are kept by what they hold: most draws find theirs made in an earlier
 * frame.
 */
#pragma once

#include <cstdint>

#include <plume_render_interface.h>
#include <plume_render_interface_builders.h>

#include "renut_engine/gpu/render/spirv_adapt.h"

namespace renut::gpu {

constexpr uint32_t kDrawTableSet = 0;
constexpr uint32_t kDrawConstantsSet = 1;  // and the two after it

constexpr uint32_t kDrawSamplerBinding = 0;
constexpr uint32_t kDrawTextureBinding = 1;  // and the three after it
constexpr uint32_t kDrawTextureArrays = 4;   // 2D, 3D, cube, 2D array

// Per draw, the arrays' sizes. No shader of the cache's 19,094 samples a fetch constant past 15, nor more than one 3D,
// one cube or one stacked texture; the second place of those is the null texture's.
constexpr uint32_t kPerDrawTextures2D = 16;
constexpr uint32_t kPerDrawTexturesOther = 2;

// The recompiled shaders' sets 0-7, all with binding 0 (shader_common.h): Texture2D[], Texture3D[], TextureCube[],
// SamplerState[], Texture2DArray[], the vertex and the pixel shader's constants, SharedConstants. The counts are for
// PerDraw.
constexpr uint32_t kShaderSets = 8;
constexpr SpirvSetPlace kDrawPlaces[kShaderSets] = {
    {kDrawTableSet, kDrawTextureBinding, kPerDrawTextures2D},
    {kDrawTableSet, kDrawTextureBinding + 1, kPerDrawTexturesOther},
    {kDrawTableSet, kDrawTextureBinding + 2, kPerDrawTexturesOther},
    {kDrawTableSet, kDrawSamplerBinding, kPerDrawTextures2D},
    {kDrawTableSet, kDrawTextureBinding + 3, kPerDrawTexturesOther},
    {kDrawConstantsSet, 0},
    {kDrawConstantsSet + 1, 0},
    {kDrawConstantsSet + 2, 0},
};

// The renderer's own pixel shaders' sets 0-2 (shaders/host/utility.hlsli) when the draws bind their own: a sampler,
// two textures (the second one the gamma ramp's) and one read as integers (the stencil's).
constexpr uint32_t kUtilitySets = 3;
constexpr uint32_t kUtilityTextures = 2;
constexpr SpirvSetPlace kUtilityPlaces[kUtilitySets] = {{0, 1, kUtilityTextures}, {0, 0, 1}, {0, 2, 1}};

struct UtilityPush;
struct VideoState;

// What a draw of the utility layout reads by its push constants' indices.
enum class UtilityReads {
  Texture,     // texture_index with sampler_index
  Present,     // and the gamma ramp, param1's bits (0: none)
  Depth,       // texture_index, a depth texture, and sampler_index, its stencil, when param1 is not 0
};

namespace draw_sets {

// The device's way, once it exists: before any layout, shader or descriptor.
void Start(VideoState &s);
// Whether each draw binds a set of its own.
bool PerDraw();
// Whether a pipeline's vertex shader is made for its pixel shader, with the outputs that one reads alone
// (CreateCachedShader): the recompiled ones all give the same 27, more than some GPUs take from one to the other. No
// geometry shader can then go between them.
bool FitsShaders();

// How a recompiled shader's SPIR-V is adapted for the device, and one of the renderer's own shaders' ('utility': its
// pixel shaders of the utility layout); whether those need it at all.
SpirvTarget GuestShaderTarget();
SpirvTarget HostShaderTarget(bool utility);
bool AdaptsHostShaders();

// Set 0 of the draw layout; and, per draw, the utility layout's one set.
plume::RenderDescriptorSetBuilder TableBuilder();
plume::RenderDescriptorSetBuilder UtilityBuilder();

// Per draw: a bindless slot's texture and a sampler slot's sampler, which the draws' sets are made from.
void SetTexture(uint32_t slot, const plume::RenderTexture *texture, const plume::RenderTextureView *view);
void SetSampler(uint32_t slot, const plume::RenderSampler *sampler);

// Per draw: the set of a draw whose shaders sample the fetch constants of 'fetch_mask' with the words FillTextures
// wrote (SharedConstants' texture_indices and sampler_indices), which become places in the set. Null when the device
// has no memory for it.
plume::RenderDescriptorSet *ForDraw(uint32_t fetch_mask, uint32_t (&textures)[3][32], uint32_t (&samplers)[32]);
// Per draw: the same for a draw of the utility layout.
plume::RenderDescriptorSet *ForUtility(UtilityPush &push, UtilityReads reads);

// Once a frame: the sets no draw has used for a while are given other textures.
void AdvanceFrame();

} // namespace draw_sets

} // namespace renut::gpu
