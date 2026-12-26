/**
 * @file    gpu/render/shader_library.h
 * @brief   The XenosRecomp shader cache at runtime, and capture of shaders it lacks.
 */
#pragma once

#include <cstdint>
#include <memory>

#include <plume_render_interface.h>

#include "shader_cache.h"

namespace renut::gpu {

// XXH3_64 of a whole guest shader container (virtual + physical), the key the
// cache and tools/dump_shaders.py use.
uint64_t HashShaderContainer(const uint8_t *container);

const ShaderCacheEntry *FindShaderEntry(uint64_t hash);

// mk9-lauta (2026-12-26): a pixel shader as a pipeline's draws use it, where each pipeline has shaders of its own
// (draw_sets::OwnShaders).
enum class PixelShaderUse {
  Whole,      // as the cache has it
  Opaque,     // without the alpha test: nothing in it leaves a pixel out (draw_sets::OpaqueShaders)
  LateTests,  // it gives its pixels' depth itself: the depth and stencil tests after it (draw_sets::LateStencil)
};

// Builds the active backend's shader from a cache entry (decompressing the
// cache on first use). nullptr on failure.
// mk9-lauta (2026-12-22): 'outputs': the ones a vertex shader has where the pipelines' shaders are fitted to each
// other (draw_sets::FitsShaders), the input locations of the pixel shader it goes with.
std::unique_ptr<plume::RenderShader> CreateCachedShader(plume::RenderDevice *device, const ShaderCacheEntry &entry,
                                                        uint32_t outputs = 0,
                                                        PixelShaderUse use = PixelShaderUse::Whole);

// mk9-lauta (2026-12-22): Vulkan: the input locations of a shader CreateCachedShader made, bit i = location i: a vertex
// shader's as the declarations' layouts name them (vertex_format.h); its pipeline takes those alone, at InputLocation
// (spirv_adapt.h). All of them for a shader not made yet.
uint32_t ShaderInputLocations(const ShaderCacheEntry &entry);

// For a shader FindShaderEntry did not find (the game compiles a few at
// runtime, which no dump of its files has): writes its container to the
// capture directory (renut_shader_capture_dir), named as tools/dump_shaders.py
// names them, and logs it. The next build copies the captures into the shader
// dump directory and recompiles them into the cache. Once per hash.
void CaptureMissingShader(const uint8_t *container, bool pixel_shader, uint64_t hash);

// For the memory report: the decompressed shader cache kept in memory.
uint64_t ShaderCacheHostBytes();

// banjo-nx (banjo_gpu_bool_spec): the bools whose specialization constants (SpecId 1000 + N) the shader's SPIR-V
// declares, bit N of mask (8 words). All zero on D3D12, for a shader without, or one not in the cache.
void ShaderBoolSpecMask(const ShaderCacheEntry &entry, uint32_t mask[8]);

} // namespace renut::gpu
