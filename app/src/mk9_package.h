// mk9-lauta: the game's cooked packages (.xxx: UE3 472, big-endian, LZO1X chunks), read only.
//
// PackageImage decompresses one; it came from mk9_vita_costumes.cpp (2026-12-22), which patches packages with it. The
// rest reads what the overlay's look takes from the player's own game files (ui/mk_art.h): the exports, the textures
// (Texture2D: DXT1, DXT3, DXT5 and A8R8G8B8, tiled as the Xbox 360 keeps them) and the Scaleform movies' bytes.

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace mk9::package {

constexpr uint32_t kPackageTag = 0x9E2A83C1;

inline uint16_t Be16(const uint8_t* p) { return uint16_t((p[0] << 8) | p[1]); }
inline uint32_t Be32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}
inline uint64_t Be64(const uint8_t* p) { return (uint64_t(Be32(p)) << 32) | Be32(p + 4); }

// A package's decompressed image (the summary, then every chunk at its uncompressed offset); why: the reason it failed.
bool PackageImage(const std::string& raw, std::vector<uint8_t>& img, std::string& why);

struct Picture {
  int width = 0, height = 0;
  std::vector<uint8_t> rgba;  // width * height * 4
  bool ok() const { return width > 0 && height > 0 && rgba.size() == size_t(width) * size_t(height) * 4; }
};

// A texture as its package keeps it (its blocks, in rows and in this machine's byte order): a quarter of a Picture, or an
// eighth. For the many that may never be drawn.
struct Blocks {
  int width = 0, height = 0;
  int format = 0;  // the game's: 2 A8R8G8B8, 5 DXT1, 6 DXT3, 7 DXT5
  std::vector<uint8_t> data;
  bool ok() const { return width > 0 && height > 0 && !data.empty(); }
};
Picture Decode(const Blocks& blocks);

struct Export {
  std::string class_name, name;
  size_t offset = 0, size = 0;  // its bytes in the image
};

class Package {
 public:
  bool Open(const std::filesystem::path& file, std::string* why);
  const std::vector<Export>& Exports() const { return exports_; }
  // the Texture2D of this name, its biggest mip (empty: not there, or a format not read here)
  Blocks TextureBlocks(const std::string& name) const;
  Picture Texture(const std::string& name) const { return Decode(TextureBlocks(name)); }
  // the first Scaleform movie's bytes (MwyUIMovieData's RawData: "GFX", version 8, uncompressed)
  std::vector<uint8_t> Movie() const;

 private:
  struct Property {
    std::string name, type;
    size_t value = 0, size = 0;
  };
  std::string Name(size_t at) const;                       // a name reference (index, number)
  size_t Properties(size_t at, size_t end, std::vector<Property>& out) const;  // where they end, 0 on failure
  std::vector<uint8_t> img_;
  std::vector<std::string> names_;
  std::vector<Export> exports_;
};

}  // namespace mk9::package
