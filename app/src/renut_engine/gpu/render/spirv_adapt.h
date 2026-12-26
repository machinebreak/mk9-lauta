/**
 * @file    gpu/render/spirv_adapt.h
 * @brief   A shader's SPIR-V rewritten for what the Vulkan device takes, when the shader is made.
 *
 * mk9-lauta (2026-12-22): the shader cache is one for every device, made for a desktop GPU: eight descriptor sets,
 * unbounded texture arrays, 64-bit integers for buffer addresses, vertex input locations up to 19, 27 vectors from every
 * vertex shader to its pixel shader. Phones take less (docs/android/gpus.md): four sets (most), no descriptor indexing
 * (the Malis before Valhall: G52, G72, G76; the Adreno 610 and 618's own drivers), no 64-bit integers (every Mali up to
 * the G610's 1.1 drivers, the Adreno 600s' own drivers), 16 vertex inputs (Adreno 610, PowerVR, Maleoon), 16 vectors
 * between the two shaders (PowerVR BXM), an array of textures indexed by constants alone (the compiler of every Mali
 * before Valhall refuses a shader that declares anything more, whatever its driver says). Nothing here depends on the
 * renderer:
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
  // and each is indexed by a constant: 'place_of' gives it, from the 32-bit word of the constants (SharedConstants, or
  // the push constants) the shader reads the index from. ~0u: not a word an index is read from.
  bool bounded = false;
  uint32_t (*place_of)(uint32_t word) = nullptr;
  // Whether shaders may use 64-bit integers; false: the addresses are made of pairs of 32-bit ones.
  bool int64 = true;
  // The vertex data the shaders read by address comes from a storage buffer at this place instead (when count is not
  // 0): what lies past its end is no fault then (robustBufferAccess), and neither buffer addresses nor 64-bit integers
  // are left. 'fetch_word' is the word of SharedConstants where that address is.
  SpirvSetPlace fetch{0, 0, 0};
  uint32_t fetch_word = 0;
  // min, max and clamp give the other operand when one is not a number, as Direct3D's do and as every PC's GPU does
  // whichever of the two instructions it gets; what the plain ones give on a phone is its own business.
  bool number_safe = false;
  // A phone's render scales (render_scale.h): codes 4 and 6 of a texture's scale are 1/2 and 3/4, not 3 and 6, in the
  // few shaders that ask how large a texture is (renutTextureScale in shader_common.h).
  bool small_scales = false;
  // A vertex shader's inputs at locations 0, 1, 2... in the order of their own (InputLocation).
  bool compact_inputs = false;
  // What goes from the vertex shader to the pixel shader, likewise: a pixel shader's inputs one after the other, and a
  // vertex shader's outputs those of 'outputs' alone, the ones its pipeline's pixel shader reads.
  bool compact_outputs = false;
  uint32_t outputs = 0;
  // mk9-lauta (2026-12-26): what some drivers get wrong or slow, of the recompiled shaders alone (docs/android/gpus.md).
  //
  // A vertex shader applies the viewport's depth range itself: clip z = z * a + w * b, with a and b two floats of
  // SharedConstants (depth_remap), the first one at this word. 0: the viewport has it.
  uint32_t depth_range_word = 0;
  // A pixel shader without anything that discards a pixel, for the draws whose alpha test is off: the GPU then knows
  // what is behind it before it runs. Not for one with a discard of its own (kShaderFlagPixelKill): they all go.
  bool opaque = false;
  // A pixel shader that gives its pixels' own depth back: the depth and stencil tests come after it.
  bool late_tests = false;
  // Every shader reads the uniform buffers of its stage, all of them, whether it needs them or not.
  bool reads_all = false;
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
