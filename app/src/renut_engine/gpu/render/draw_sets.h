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
 *   set 3   SharedConstants; and, where the vertex data comes from a buffer (FetchesFromBuffer), that buffer at binding 1
 *
 * Set 0 is one table for every draw where the device has descriptor indexing (every PC, and the phones with a Mali
 * from the G57 on or an Adreno from the 619 on). Elsewhere each draw binds one with its own textures alone (PerDraw):
 * the fetch constant's number is its place in the sampler and 2D arrays, and the draw's one 3D, cube or stacked
 * texture is its array's. The shaders name those places by constants (spirv_adapt.h, place_of): Arm's compiler refuses
 * an index read from a buffer on every Mali before the G57 (2026-12-25, tools/android/mali_check). The sets are kept by
 * what they hold: most draws find theirs made in an earlier frame.
 *
 * And what the shaders do otherwise where a driver does not do as Vulkan says (2026-12-26; docs/android/gpus.md has
 * each fault, who found it and in which drivers).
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
// one cube or one stacked texture.
constexpr uint32_t kPerDrawTextures2D = 16;
constexpr uint32_t kPerDrawTexturesOther = 1;

// mk9-lauta (2026-12-25): the vertex data the vertex shaders index themselves (vfetchBound: every skinned fighter), as a
// storage buffer: the place after SharedConstants', and the word of those where the shaders have its address
// (vertex_fetch_data).
constexpr SpirvSetPlace kFetchPlace = {kDrawConstantsSet + 2, 1, 1};
constexpr uint32_t kFetchAddressWord = 140;
// The word of SharedConstants the depth range starts at (depth_remap, two floats).
constexpr uint32_t kDepthRemapWord = 338;

// Per draw, the place a recompiled shader's index names, by the word of SharedConstants it is in (texture_indices[3][32],
// then sampler_indices[32]).
constexpr uint32_t DrawPlaceOf(uint32_t word) {
  return word < 32 ? (word < kPerDrawTextures2D ? word : ~0u) : word < 96 ? 0u : word - 96 < kPerDrawTextures2D ? word - 96 : ~0u;
}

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

// The place an index of theirs names, by the word of UtilityPush it is in: param1 has the gamma ramp's, which is the
// second texture; the rest are the first of their arrays.
constexpr uint32_t UtilityPlaceOf(uint32_t word) { return word == 7 ? 1u : word == 4 || word == 5 ? 0u : ~0u; }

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
// Whether the vertex data the shaders index themselves comes from a storage buffer (kFetchPlace) instead of by its
// address: on phones. A read past the buffer's end is then no fault: some of Arm's GPUs run the vertex shader for
// indices no triangle names, and one bad address there loses the whole device. Nor are buffer addresses needed.
bool FetchesFromBuffer();
// The same before there is a device: what is asked for (renut_vulkan_fetch_buffer).
bool WantsFetchBuffer();
// Whether a pipeline's vertex shader is made for its pixel shader, with the outputs that one reads alone
// (CreateCachedShader): the recompiled ones all give the same 27, more than some GPUs take from one to the other. No
// geometry shader can then go between them.
bool FitsShaders();

// Whether a pipeline has shaders made for it alone: its pixel shader as its draws use it (PixelShaderUse,
// shader_library.h) and its vertex shader with what that one reads. Then nobody else needs a shader made: a draw looks
// at the cache's entries alone.
bool OwnShaders();
// Whether a draw without the alpha test has a pixel shader without it (pipeline.h, OpaqueAlphaFunc): on phones. Every
// pixel shader has the console's test, which may leave the pixel out, and a GPU that draws by tiles then has to run it
// before it knows what is hidden: Mali's forward pixel kill, PowerVR's hidden surface removal and Adreno's low resolution
// Z all give up. In a fight 131 of 136 pipelines never test.
bool OpaqueShaders();
// Whether the vertex shaders apply the viewport's depth range (kDepthRemapWord) and the viewports go from 0 to 1, as on
// Direct3D 12: MK9 draws its fights with the range the other way round, which Qualcomm's drivers did not follow before 2023.
bool DepthRangeInShaders();
// What a draw that compares its depth with the same surface's of an earlier pass gets nearer by, once or twice (draw.cpp):
// 0 but on an Adreno 5xx, where the same triangle does not give the same depth twice. Only with DepthRangeInShaders.
float DepthNudge();
// Whether a clear in the middle of a pass may come before the draws that were first (Qualcomm's drivers before 512.762):
// the renderer draws it instead (ClearTargets, draw.cpp).
bool ClearsRace();
// Whether a pixel the shader leaves out still counts in the stencil when the draw writes no depth: the shader then gives
// its depth itself (PixelShaderUse::LateTests).
bool LateStencil();

// The set of a recompiled shader's constants (its sets 5 to 7): the draw layout's and the upload ring's.
plume::RenderDescriptorSetBuilder ConstantsBuilder(uint32_t shader_set);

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

// Once a frame given to the GPU, after waiting for the one that used the same slot: the sets no draw has used for a while
// are given other textures. (Not once a frame of the game's: a replay catching up runs hundreds that draw nothing, and
// the last one drawn was taken for finished without having waited for it: found by the validator, 2026-12-26.)
void AdvanceFrame();

} // namespace draw_sets

} // namespace renut::gpu
