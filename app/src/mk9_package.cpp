// mk9-lauta: the game's cooked packages (mk9_package.h).

#include "mk9_package.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>

namespace mk9::package {
namespace {

// ---------------------------------------------------------------------------------------------------------------------
// LZO1X, the game's package compression: lzo1x_decompress_safe's state machine (every read and write checked).

bool Lzo1x(const uint8_t* src, size_t src_len, uint8_t* dst, size_t dst_len) {
  const uint8_t* ip = src;
  const uint8_t* const ip_end = src + src_len;
  uint8_t* op = dst;
  uint8_t* const op_end = dst + dst_len;
  size_t t = 0;
  auto have = [&](size_t n) { return size_t(ip_end - ip) >= n; };
  auto room = [&](size_t n) { return size_t(op_end - op) >= n; };
  auto literals = [&](size_t n) {
    if (!have(n) || !room(n)) return false;
    std::memcpy(op, ip, n);
    op += n;
    ip += n;
    return true;
  };
  auto run = [&](size_t base, size_t& out) {  // a length's 0 bytes (255 each), then its last byte
    size_t n = 0;
    while (true) {
      if (!have(1)) return false;
      if (*ip != 0) break;
      n += 255;
      ++ip;
    }
    out = n + base + *ip++;
    return true;
  };
  auto copy = [&](size_t back, size_t n) {  // from 'back' bytes before (may overlap the bytes it writes)
    if (back == 0 || back > size_t(op - dst) || !room(n)) return false;
    const uint8_t* from = op - back;
    for (size_t i = 0; i < n; ++i) *op++ = from[i];
    return true;
  };
  enum { kLoop, kFirstLiteralRun, kMatch, kMatchDone, kMatchNext } state = kLoop;
  if (!have(1)) return false;
  if (*ip > 17) {
    t = size_t(*ip++) - 17;
    if (t < 4) {
      state = kMatchNext;
    } else {
      if (!literals(t)) return false;
      state = kFirstLiteralRun;
    }
  }
  while (true) {
    switch (state) {
      case kLoop:
        if (!have(1)) return false;
        t = *ip++;
        if (t >= 16) {
          state = kMatch;
          break;
        }
        if (t == 0 && !run(15, t)) return false;
        if (!literals(t + 3)) return false;
        state = kFirstLiteralRun;
        break;
      case kFirstLiteralRun: {
        if (!have(2)) return false;
        t = *ip++;
        if (t >= 16) {
          state = kMatch;
          break;
        }
        const size_t back = 1 + 0x0800 + (t >> 2) + (size_t(*ip++) << 2);
        if (!copy(back, 3)) return false;
        state = kMatchDone;
        break;
      }
      case kMatch: {
        if (t >= 64) {
          if (!have(1)) return false;
          const size_t back = 1 + ((t >> 2) & 7) + (size_t(*ip++) << 3);
          if (!copy(back, (t >> 5) + 1)) return false;
        } else if (t >= 32) {
          t &= 31;
          if (t == 0 && !run(31, t)) return false;
          if (!have(2)) return false;
          const size_t back = 1 + (ip[0] >> 2) + (size_t(ip[1]) << 6);
          ip += 2;
          if (!copy(back, t + 2)) return false;
        } else if (t >= 16) {
          const size_t far = (t & 8) << 11;
          t &= 7;
          if (t == 0 && !run(7, t)) return false;
          if (!have(2)) return false;
          const size_t back = far + (ip[0] >> 2) + (size_t(ip[1]) << 6);
          ip += 2;
          if (back == 0) return op == op_end;  // the end of the stream: all of the block written
          if (!copy(back + 0x4000, t + 2)) return false;
        } else {
          if (!have(1)) return false;
          const size_t back = 1 + (t >> 2) + (size_t(*ip++) << 2);
          if (!copy(back, 2)) return false;
        }
        state = kMatchDone;
        break;
      }
      case kMatchDone:
        t = ip[-2] & 3;
        state = t == 0 ? kLoop : kMatchNext;
        break;
      case kMatchNext:
        if (!literals(t) || !have(1)) return false;
        t = *ip++;
        state = kMatch;
        break;
    }
  }
}

// A package's decompressed image, the coordinates the patches copy from: the file's bytes up to its first chunk's
// uncompressed offset (the summary), then each LZO chunk decompressed at its offset.
}  // namespace

bool PackageImage(const std::string& raw, std::vector<uint8_t>& img, std::string& why) {
  const auto* d = reinterpret_cast<const uint8_t*>(raw.data());
  const size_t n = raw.size();
  if (n < 64 || Be32(d) != kPackageTag) return why = "no es un paquete del juego", false;
  const int32_t folder = int32_t(Be32(d + 20));
  if (folder < 0 || folder > 256) return why = "encabezado raro", false;
  const size_t flags_at = 24 + size_t(folder);
  size_t table = 0, count = 0;
  for (size_t p = flags_at + 32; p + 24 <= std::min<size_t>(n, 0x400); ++p) {  // the compression flags (2), the count
    if (Be32(d + p) != 2) continue;
    const uint32_t c = Be32(d + p + 4);
    if (c == 0 || c >= 4096) continue;
    const uint32_t us = Be32(d + p + 12), co = Be32(d + p + 16);
    if (us == 0 || us > 0x200000 || co == 0 || co + 4 > n || Be32(d + co) != kPackageTag) continue;
    table = p + 8;
    count = c;
    break;
  }
  if (!table || table + 16 * count > n) return why = "sin tabla de bloques", false;
  size_t size = 0;
  for (size_t i = 0; i < count; ++i) {
    size = std::max<size_t>(size, size_t(Be32(d + table + 16 * i)) + Be32(d + table + 16 * i + 4));
  }
  const size_t first = Be32(d + table);
  if (first > n || first > size || size > (1u << 30)) return why = "tabla de bloques rara", false;
  img.assign(size, 0);
  std::memcpy(img.data(), d, first);
  for (size_t i = 0; i < count; ++i) {
    const size_t uo = Be32(d + table + 16 * i), us = Be32(d + table + 16 * i + 4), co = Be32(d + table + 16 * i + 8);
    if (co + 16 > n || Be32(d + co) != kPackageTag) return why = "bloque roto", false;
    const size_t block = Be32(d + co + 4), usize = Be32(d + co + 12);
    if (block == 0 || usize < us || uo + us > size) return why = "bloque roto", false;
    const size_t blocks = (usize + block - 1) / block;
    size_t p = co + 16 + 8 * blocks, out = uo;
    if (p > n) return why = "bloque roto", false;
    std::vector<uint8_t> tail;
    for (size_t b = 0; b < blocks; ++b) {
      const size_t bc = Be32(d + co + 16 + 8 * b), bu = Be32(d + co + 16 + 8 * b + 4);
      if (p + bc > n) return why = "bloque cortado", false;
      if (out + bu <= uo + us) {
        if (!Lzo1x(d + p, bc, img.data() + out, bu)) return why = "LZO roto", false;
      } else {  // the chunk's last block past its size (never in the game's): through a buffer
        tail.assign(bu, 0);
        if (!Lzo1x(d + p, bc, tail.data(), bu)) return why = "LZO roto", false;
        std::memcpy(img.data() + out, tail.data(), std::min(bu, uo + us - out));
      }
      p += bc;
      out += bu;
    }
  }
  return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// The tables (found 2026-11-19, tools/costumes/mk9pkg.py): the summary's name count and offset, the exports', the
// imports' after the flags; a name: its length (negative: UTF-16), its characters, 8 bytes of flags; an import: 28
// bytes, its object's name at +20; an export: class, super, outer, name (8), archetype, flags (8), size, offset, then a
// component map (a count, 12 bytes each), its export flags and a GUID.

std::string Package::Name(size_t at) const {
  if (at + 8 > img_.size()) return {};
  const uint32_t index = Be32(&img_[at]), number = Be32(&img_[at + 4]);
  if (index >= names_.size()) return {};
  return number ? names_[index] + "_" + std::to_string(number - 1) : names_[index];
}

bool Package::Open(const std::filesystem::path& file, std::string* why) {
  std::string reason;
  std::string raw;
  {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
      if (why) *why = "no se pudo abrir";
      return false;
    }
    raw.assign(std::istreambuf_iterator<char>(in), {});
  }
  img_.clear();
  names_.clear();
  exports_.clear();
  if (!PackageImage(raw, img_, reason)) {
    // a package with no chunks (Kratos's, as his port makes it) is its own image
    if (reason != "sin tabla de bloques") {
      if (why) *why = reason;
      return false;
    }
    img_.assign(raw.begin(), raw.end());
  }
  const auto fail = [&](const char* text) {
    if (why) *why = text;
    img_.clear();
    return false;
  };
  const size_t n = img_.size();
  const uint32_t folder = Be32(&img_[20]);
  const size_t at = 24 + size_t(folder);
  if (at + 4 + 28 > n) return fail("encabezado corto");
  const auto i32 = [&](size_t o) { return o + 4 <= n ? Be32(&img_[o]) : 0u; };
  const uint32_t name_count = i32(at + 4), name_off = i32(at + 8), export_count = i32(at + 12),
                 export_off = i32(at + 16), import_count = i32(at + 20), import_off = i32(at + 24);
  size_t p = name_off;
  names_.reserve(name_count);
  for (uint32_t i = 0; i < name_count; ++i) {
    if (p + 4 > n) return fail("nombres rotos");
    const int32_t length = int32_t(i32(p));
    p += 4;
    std::string text;
    if (length >= 0) {
      if (p + size_t(length) > n) return fail("nombres rotos");
      text.assign(reinterpret_cast<const char*>(&img_[p]), length ? size_t(length) - 1 : 0);
      p += size_t(length);
    } else {
      const size_t bytes = size_t(-int64_t(length)) * 2;
      if (p + bytes > n) return fail("nombres rotos");
      for (size_t k = 0; k + 2 <= bytes; k += 2) text.push_back(char(img_[p + k + 1]));  // big-endian: Latin-1 kept
      if (!text.empty() && text.back() == '\0') text.pop_back();
      p += bytes;
    }
    p += 8;
    names_.push_back(std::move(text));
  }
  p = export_off;
  for (uint32_t i = 0; i < export_count; ++i) {
    if (p + 64 > n) return fail("exports rotos");
    const int32_t cls = int32_t(i32(p));
    Export e;
    if (cls < 0 && uint32_t(-cls) <= import_count) {
      e.class_name = Name(import_off + 28 * size_t(-cls - 1) + 20);
    } else if (cls > 0) {
      e.class_name = "export";
    } else {
      e.class_name = "Class";
    }
    e.name = Name(p + 12);
    e.size = i32(p + 32);
    e.offset = i32(p + 36);
    const uint32_t components = i32(p + 40);
    if (components > 4096 || e.offset + e.size > n) return fail("exports rotos");
    p += 64 + 12 * size_t(components);
    exports_.push_back(std::move(e));
  }
  return true;
}

size_t Package::Properties(size_t at, size_t end, std::vector<Property>& out) const {
  for (int guard = 0; guard < 4096; ++guard) {
    if (at + 8 > end) return 0;
    const std::string name = Name(at);
    if (name == "None") return at + 8;
    if (at + 24 > end) return 0;
    Property p;
    p.name = name;
    p.type = Name(at + 8);
    p.size = Be32(&img_[at + 16]);
    p.value = at + 24;
    if (p.type == "BoolProperty") {
      at = p.value + 4;  // its value after a size of 0
    } else {
      if (p.value + p.size > end) return 0;
      at = p.value + p.size;
    }
    out.push_back(std::move(p));
  }
  return 0;
}

std::vector<uint8_t> Package::Movie() const {
  for (const Export& e : exports_) {
    if (e.class_name != "MwyUIMovieData") continue;
    std::vector<Property> props;
    if (!Properties(e.offset, e.offset + e.size, props)) return {};
    for (const Property& p : props) {
      if (p.name != "RawData" || p.type != "ArrayProperty" || p.size < 4) continue;
      const size_t count = Be32(&img_[p.value]);
      if (count > p.size - 4) return {};
      return std::vector<uint8_t>(img_.begin() + ptrdiff_t(p.value + 4), img_.begin() + ptrdiff_t(p.value + 4 + count));
    }
  }
  return {};
}

// ---------------------------------------------------------------------------------------------------------------------
// The textures.

namespace {

// The Xbox 360's 2D tiling: the byte offset of block (x, y) in a surface `width` blocks wide (XGAddress2DTiledOffset).
size_t TiledOffset(uint32_t x, uint32_t y, uint32_t width, uint32_t bytes) {
  const uint32_t aligned = (width + 31) & ~31u;
  uint32_t log2 = 0;
  while ((1u << log2) < bytes) ++log2;
  const uint32_t macro = ((x >> 5) + (y >> 5) * (aligned >> 5)) << (log2 + 7);
  const uint32_t micro = ((x & 7) + ((y & 6) << 2)) << log2;
  const uint32_t offset = macro + ((micro & ~15u) << 1) + (micro & 15) + ((y & 8) << (3 + log2)) + ((y & 1) << 4);
  return size_t(((offset & ~511u) << 3) + ((offset & 448) << 2) + (offset & 63) + ((y & 16) << 7) +
                (((((y & 8) >> 2) + (x >> 3)) & 3) << 6));
}

void Color565(uint16_t v, uint8_t* rgb) {
  rgb[0] = uint8_t(((v >> 11) & 31) * 255 / 31);
  rgb[1] = uint8_t(((v >> 5) & 63) * 255 / 63);
  rgb[2] = uint8_t((v & 31) * 255 / 31);
}

// One 4x4 block (its 16-bit words already little-endian) into 16 RGBA texels.
void DecodeBlock(const uint8_t* b, int format, uint8_t out[16][4]) {
  std::array<uint8_t, 16> alpha;
  alpha.fill(255);
  const uint8_t* c = b;
  if (format == 7) {  // DXT5
    uint8_t table[8] = {b[0], b[1]};
    if (b[0] > b[1]) {
      for (int k = 0; k < 6; ++k) table[2 + k] = uint8_t(((6 - k) * b[0] + (1 + k) * b[1]) / 7);
    } else {
      for (int k = 0; k < 4; ++k) table[2 + k] = uint8_t(((4 - k) * b[0] + (1 + k) * b[1]) / 5);
      table[6] = 0;
      table[7] = 255;
    }
    uint64_t bits = 0;
    for (int k = 0; k < 6; ++k) bits |= uint64_t(b[2 + k]) << (8 * k);
    for (int k = 0; k < 16; ++k) alpha[size_t(k)] = table[(bits >> (3 * k)) & 7];
    c = b + 8;
  } else if (format == 6) {  // DXT3
    for (int k = 0; k < 16; ++k) alpha[size_t(k)] = uint8_t(((b[k / 2] >> ((k & 1) * 4)) & 15) * 17);
    c = b + 8;
  }
  const uint16_t c0 = uint16_t(c[0] | c[1] << 8), c1 = uint16_t(c[2] | c[3] << 8);
  uint8_t pal[4][4] = {};
  Color565(c0, pal[0]);
  Color565(c1, pal[1]);
  const bool four = format != 5 || c0 > c1;
  for (int k = 0; k < 3; ++k) {
    pal[2][k] = four ? uint8_t((2 * pal[0][k] + pal[1][k]) / 3) : uint8_t((pal[0][k] + pal[1][k]) / 2);
    pal[3][k] = four ? uint8_t((pal[0][k] + 2 * pal[1][k]) / 3) : uint8_t(0);
  }
  const uint32_t index = uint32_t(c[4]) | uint32_t(c[5]) << 8 | uint32_t(c[6]) << 16 | uint32_t(c[7]) << 24;
  for (int k = 0; k < 16; ++k) {
    const uint32_t s = (index >> (2 * k)) & 3;
    std::memcpy(out[k], pal[s], 3);
    out[k][3] = format == 5 ? (!four && s == 3 ? 0 : 255) : alpha[size_t(k)];
  }
}

// A block's bytes and its side in texels, by format (0 bytes: one not read here).
uint32_t BlockBytes(int format) { return format == 5 ? 8 : format == 6 || format == 7 ? 16 : format == 2 ? 4 : 0; }
uint32_t BlockSide(int format) { return format == 2 ? 1 : 4; }

}  // namespace

Picture Decode(const Blocks& blocks) {
  const uint32_t bytes = BlockBytes(blocks.format), side = BlockSide(blocks.format);
  if (!blocks.ok() || !bytes) return {};
  const uint32_t w = uint32_t(blocks.width), h = uint32_t(blocks.height);
  const uint32_t wb = (w + side - 1) / side, hb = (h + side - 1) / side;
  if (blocks.data.size() != size_t(wb) * hb * bytes) return {};
  Picture out;
  out.width = blocks.width;
  out.height = blocks.height;
  out.rgba.assign(size_t(w) * h * 4, 0);
  uint8_t texels[16][4];
  const uint8_t* b = blocks.data.data();
  for (uint32_t by = 0; by < hb; ++by) {
    for (uint32_t bx = 0; bx < wb; ++bx, b += bytes) {
      if (side == 1) {
        uint8_t* o = &out.rgba[(size_t(by) * w + bx) * 4];
        o[0] = b[1];
        o[1] = b[2];
        o[2] = b[3];
        o[3] = b[0];
        continue;
      }
      DecodeBlock(b, blocks.format, texels);
      for (int k = 0; k < 16; ++k) {
        const uint32_t x = bx * 4 + uint32_t(k % 4), y = by * 4 + uint32_t(k / 4);
        if (x < w && y < h) std::memcpy(&out.rgba[(size_t(y) * w + x) * 4], texels[k], 4);
      }
    }
  }
  return out;
}

Blocks Package::TextureBlocks(const std::string& name) const {
  for (const Export& e : exports_) {
    if (e.class_name != "Texture2D" || e.name != name) continue;
    std::vector<Property> props;
    const size_t end = e.offset + e.size;
    const size_t native = Properties(e.offset, end, props);
    if (!native) return {};
    int format = 2;  // PF_A8R8G8B8, the default
    for (const Property& p : props) {
      if (p.name == "Format" && p.type == "ByteProperty" && p.size == 1) format = img_[p.value];
    }
    const uint32_t bytes = BlockBytes(format), block = BlockSide(format);
    if (!bytes) return {};
    // the source art's bulk data (empty when cooked), then the mips: a count, each a bulk header (flags, elements,
    // bytes, its data's offset) with the data right after it, then its width and height. The first with data here
    for (size_t q = native; q + 24 <= std::min(native + 160, end); q += 4) {
      const uint32_t flags = Be32(&img_[q]), count = Be32(&img_[q + 4]), size = Be32(&img_[q + 8]);
      const uint32_t data = Be32(&img_[q + 12]);
      if (flags > 1 || !size || count != size || size_t(data) != q + 16 || size_t(data) + size + 8 > end) continue;
      const uint32_t w = Be32(&img_[data + size]), h = Be32(&img_[data + size + 4]);
      if (!w || !h || w > 4096 || h > 4096) return {};
      const uint32_t wb = (w + block - 1) / block, hb = (h + block - 1) / block;
      // the Xbox 360 keeps 16-bit words big-endian (32-bit ones in A8R8G8B8)
      std::vector<uint8_t> words(img_.begin() + ptrdiff_t(data), img_.begin() + ptrdiff_t(data + size));
      if (block == 4) {
        for (size_t k = 0; k + 2 <= words.size(); k += 2) std::swap(words[k], words[k + 1]);
      }
      Blocks out;
      out.width = int(w);
      out.height = int(h);
      out.format = format;
      out.data.assign(size_t(wb) * hb * bytes, 0);
      for (uint32_t by = 0; by < hb; ++by) {
        for (uint32_t bx = 0; bx < wb; ++bx) {
          const size_t at = TiledOffset(bx, by, wb, bytes);
          if (at + bytes <= words.size()) std::memcpy(&out.data[(size_t(by) * wb + bx) * bytes], &words[at], bytes);
        }
      }
      return out;
    }
    return {};
  }
  return {};
}

}  // namespace mk9::package
