/**
 * @file    gpu/render/spirv_adapt.h
 * @brief   A shader's SPIR-V rewritten for what the Vulkan device takes, when the shader is made.
 *
 * mk9-lauta (2026-12-22): the shader cache is one for every device, made for a desktop GPU: eight descriptor sets,
 * unbounded texture arrays, 64-bit integers for buffer addresses, vertex input locations up to 19, 27 vectors from every
 * vertex shader to its pixel shader. Phones take less (docs/android/gpus.md): four sets (most), no descriptor indexing
 * (the Malis before Valhall: G52, G72, G76; the Adreno 610 and 618's own drivers), no 64-bit integers (every Mali up to
 * the G610's 1.1 drivers, the Adreno 600s' own drivers), 16 vertex inputs (Adreno 610, PowerVR, Maleoon), 16 vectors
 * between the two shaders (PowerVR BXM). Nothing here depends on the renderer:
 * tools/android/spirv_check runs it over the whole cache and hands the result to spirv-val.
 */
#pragma once

#include <bit>
#include <cstdint>
#include <string>
#include <vector>

namespace renut::gpu {

// Where a descriptor set of the shader goes in the pipeline layout (all of the shaders' bindings are 0).
struct SpirvSetPlace {
  uint32_t set;
  uint32_t binding;
  uint32_t count = 0;  // the size of its array when the arrays are bounded (SpirvTarget::bounded)
};

struct SpirvTarget {
  // By the shader's set number; null leaves the sets as they are.
  const SpirvSetPlace *places = nullptr;
  uint32_t place_count = 0;
  // No descriptor indexing: the texture and sampler arrays the shader declares unbounded have their places' counts,
  // and their indices, which are the same for a whole draw, are no longer said to vary.
  bool bounded = false;
  // Whether shaders may use 64-bit integers; false: the addresses are made of pairs of 32-bit ones.
  bool int64 = true;
  // A vertex shader's inputs at locations 0, 1, 2... in the order of their own (InputLocation).
  bool compact_inputs = false;
  // What goes from the vertex shader to the pixel shader, likewise: a pixel shader's inputs one after the other, and a
  // vertex shader's outputs those of 'outputs' alone, the ones its pipeline's pixel shader reads.
  bool compact_outputs = false;
  uint32_t outputs = 0;
};

// Rewrites the module's words. False, with the reason, for one it does not know how to rewrite: 'words' stays as it
// was. 'inputs' receives the locations of the shader's inputs as the cache has them, bit i = location i.
bool AdaptSpirv(std::vector<uint32_t> &words, const SpirvTarget &target, std::string *why = nullptr,
                uint32_t *inputs = nullptr);

// Where compact_inputs and compact_outputs put the one of a location, 'inputs' being the shader's (AdaptSpirv).
constexpr uint32_t InputLocation(uint32_t inputs, uint32_t location) {
  return uint32_t(std::popcount(inputs & ((1u << location) - 1u)));
}

} // namespace renut::gpu
