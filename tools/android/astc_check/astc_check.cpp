// The game's DXT blocks as the phones' GPUs get them (render/bc_to_astc.h), measured: blocks from the standard input
// (or files), their conversion's time, and the ASTC blocks and the original's texels written out for ARM's own decoder
// to be compared with (astc_check.py runs all of it).
//
//   astc_check <dxt1|dxt3|dxt5> <width> <height> <in.bin> <out.astc> <out.rgba>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "renut_engine/gpu/render/bc_to_astc.h"

namespace {

void Colours(const uint8_t *b, bool three, uint8_t out[16][4]) {
  const uint32_t c[2] = {uint32_t(b[0]) | uint32_t(b[1]) << 8, uint32_t(b[2]) | uint32_t(b[3]) << 8};
  int p[4][4] = {};
  for (int i = 0; i < 2; ++i) {
    const int r = c[i] >> 11, g = (c[i] >> 5) & 63, bl = c[i] & 31;
    p[i][0] = r << 3 | r >> 2, p[i][1] = g << 2 | g >> 4, p[i][2] = bl << 3 | bl >> 2, p[i][3] = 255;
  }
  const bool four = c[0] > c[1] || !three;
  for (int k = 0; k < 3; ++k) {
    p[2][k] = four ? (2 * p[0][k] + p[1][k] + 1) / 3 : (p[0][k] + p[1][k] + 1) / 2;
    p[3][k] = four ? (p[0][k] + 2 * p[1][k] + 1) / 3 : 0;
  }
  p[2][3] = 255, p[3][3] = four ? 255 : 0;
  uint32_t bits;
  std::memcpy(&bits, b + 4, 4);
  for (int i = 0; i < 16; ++i)
    for (int k = 0; k < 4; ++k)
      out[i][k] = uint8_t(p[(bits >> (2 * i)) & 3][k]);
}

void Alphas(const uint8_t *b, uint8_t out[16][4]) {
  int p[8] = {b[0], b[1]};
  for (int i = 1; i < 7; ++i)
    p[i + 1] = b[0] > b[1] ? ((7 - i) * b[0] + i * b[1] + 3) / 7 : i < 5 ? ((5 - i) * b[0] + i * b[1] + 2) / 5 : i == 5 ? 0 : 255;
  uint64_t bits = 0;
  std::memcpy(&bits, b + 2, 6);
  for (int i = 0; i < 16; ++i)
    out[i][3] = uint8_t(p[(bits >> (3 * i)) & 7]);
}

} // namespace

int main(int argc, char **argv) {
  if (argc != 7)
    return std::fprintf(stderr, "astc_check <dxt1|dxt3|dxt5> <width> <height> <in.bin> <out.astc> <out.rgba>\n"), 2;
  const std::string kind = argv[1];
  const uint32_t width = uint32_t(std::stoul(argv[2])), height = uint32_t(std::stoul(argv[3]));
  const uint32_t across = (width + 3) / 4, down = (height + 3) / 4, bytes = kind == "dxt1" ? 8 : 16;
  std::vector<uint8_t> in(size_t(across) * down * bytes), astc(size_t(across) * down * 16), rgba(size_t(width) * height * 4);
  FILE *f = std::fopen(argv[4], "rb");
  if (!f || std::fread(in.data(), 1, in.size(), f) != in.size())
    return std::fprintf(stderr, "%s: too short\n", argv[4]), 2;
  std::fclose(f);
  const auto start = std::chrono::steady_clock::now();
  (kind == "dxt1" ? renut::gpu::AstcFromBC1 : kind == "dxt3" ? renut::gpu::AstcFromBC2 : renut::gpu::AstcFromBC3)(
      in.data(), astc.data(), across * down);
  const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
  for (uint32_t y = 0; y < down; ++y) {
    for (uint32_t x = 0; x < across; ++x) {
      const uint8_t *b = in.data() + (size_t(y) * across + x) * bytes;
      uint8_t texels[16][4];
      Colours(kind == "dxt1" ? b : b + 8, kind == "dxt1", texels);
      if (kind == "dxt3") {
        for (int i = 0; i < 16; ++i)
          texels[i][3] = uint8_t(((b[i / 2] >> (4 * (i & 1))) & 15) * 17);
      } else if (kind == "dxt5") {
        Alphas(b, texels);
      }
      for (uint32_t i = 0; i < 16; ++i)
        if (x * 4 + i % 4 < width && y * 4 + i / 4 < height)
          std::memcpy(rgba.data() + (size_t(y * 4 + i / 4) * width + x * 4 + i % 4) * 4, texels[i], 4);
    }
  }
  const uint8_t header[16] = {0x13, 0xAB, 0xA1, 0x5C, 4, 4, 1, uint8_t(width), uint8_t(width >> 8), uint8_t(width >> 16),
                              uint8_t(height), uint8_t(height >> 8), uint8_t(height >> 16), 1, 0, 0};
  f = std::fopen(argv[5], "wb");
  std::fwrite(header, 1, 16, f), std::fwrite(astc.data(), 1, astc.size(), f), std::fclose(f);
  f = std::fopen(argv[6], "wb");
  std::fwrite(rgba.data(), 1, rgba.size(), f), std::fclose(f);
  std::printf("%.1f\n", ns / (double(across) * down));
  return 0;
}
