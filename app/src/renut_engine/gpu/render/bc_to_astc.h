/**
 * @file    gpu/render/bc_to_astc.h
 * @brief   The game's DXT1, DXT3 and DXT5 blocks rewritten as ASTC 4x4 ones, for the GPUs without BC textures.
 *
 * mk9-lauta (2026-12-22): phones' GPUs do not read BC textures (all Malis, PowerVR, Xclipse and most Adreno 600s:
 * docs/android/gpus.md), and decoded to RGBA8 the game's take four to eight times the memory, and as much more of its
 * bandwidth at every sample. Every one of those GPUs reads ASTC, whose blocks of 4x4 texels can say what a DXT block
 * does: two colours and how far each texel is between them. DXT1 and the DXT3/5 blocks of one alpha come out within one
 * or two parts in 255 of the original; of the others, the alpha keeps eight levels where the block has one colour, and
 * four, fitted to it, where both change. Nothing is searched: a block takes tens of nanoseconds.
 */
#pragma once

#include <cstdint>

namespace renut::gpu {

// 'count' blocks of 8 bytes (DXT1) or 16 (DXT3, DXT5), as the PC's GPUs take them, into as many ASTC blocks of 16.
void AstcFromBC1(const uint8_t *src, uint8_t *dst, uint32_t count);
void AstcFromBC2(const uint8_t *src, uint8_t *dst, uint32_t count);
void AstcFromBC3(const uint8_t *src, uint8_t *dst, uint32_t count);

} // namespace renut::gpu
