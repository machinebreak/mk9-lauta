// mk9-lauta: the PS Vita version's extra costumes (mk9_vita_costumes.h).

#include "mk9_vita_costumes.h"

#if !defined(MK9_VITA_COSTUMES)
// The PC builds only (app/CMakeLists.txt: the patches and miniz are there).
namespace mk9::vita_costumes {
void Install(rex::filesystem::VirtualFileSystem*, const std::filesystem::path&) {}
bool Installed() { return false; }
uint32_t Signature() { return 0; }
std::string Summary() { return {}; }
void AtStart(const std::filesystem::path&) {}
bool PackIn() { return false; }
bool PackMissing() { return false; }
}  // namespace mk9::vita_costumes
#else

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#if defined(__ANDROID__)
#include <cerrno>
#include <fcntl.h>
#include <sys/sysinfo.h>
#include <unistd.h>
#endif

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/filesystem/devices/host_path_device.h>
#include <rex/filesystem/vfs.h>
#include <rex/logging.h>

#include <fmt/format.h>

#include "miniz.h"
#include "mk9_fetch_window.h"
#include "mk9_package.h"
#include "mk9_platform.h"
#include "mk9_updater.h"
#include "online/i18n.h"

REXCVAR_DEFINE_BOOL(mk9_vita_costumes, true, "MK9",
                    "The PS Vita version's extra costumes, with their Babalities: the MK2 retro ones of Scorpion, "
                    "Sub-Zero, Reptile, Ermac and Mileena and Skarlet's MK2 and MK3, made from the player's game files "
                    "at the first start, and the MK3 retro ones of Scorpion, Sub-Zero, Reptile, Ermac, Smoke, Noob and "
                    "Rain and Kenshi's and Skarlet's alternate ones, from the pack of the Vita's own meshes and "
                    "textures (downloaded once, about 15 MB) (mk9_vita_costumes.h)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_STRING(mk9_vita_costumes_pack, "", "MK9",
                      "Tests: the pack of the costumes made of the PS Vita's own meshes and textures read from this "
                      "file (tools/costumes/make_mk3_pack.py) instead of the downloaded one")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mk9::vita_costumes {
namespace {

// The patches and the INI lines (tools/costumes/make_bundle.py: no game data, the bytes that are new)
const unsigned char kVitaCostumes[] = {
#embed "../costumes/vita_costumes.bin"
};
constexpr size_t kVitaCostumesSize = sizeof(kVitaCostumes);

// The pack of the costumes made of the Vita's own meshes and textures (tools/costumes/make_mk3_pack.py): the same
// format, but its new bytes are the Vita's data, converted, so it is not built in: it is hosted apart, in a repository
// of its own (as the Kratos port is), and downloaded at the start (AtStart). A pack with other bytes is a release of its
// own there (v2, ...), named here by the game version that uses it. Tests: mk9_vita_costumes_pack, a local file.
constexpr const char* kPackUrl =
    "https://github.com/machinebreak/mk9-lauta-vita-costumes/releases/download/v1/vita_costumes_pack.bin";
constexpr const char* kPackSha = "e96f7e310f900f340f8149fdfa11979c4b1d279677e0c20848f286f7e870d64d";
constexpr uint64_t kPackSize = 15309810;

namespace fs = std::filesystem;
using package::Be16;
using package::Be32;
using package::Be64;
using package::PackageImage;

constexpr std::string_view kGameMount = "\\Device\\Harddisk0\\Partition1";

std::atomic<bool> g_installed{false};
std::atomic<uint32_t> g_signature{0};
std::string g_summary;


// A reader over the bundle and the patches: every read checked against the end.
struct Reader {
  const uint8_t* p;
  const uint8_t* end;
  bool ok = true;
  bool Need(size_t n) {
    if (!ok || size_t(end - p) < n) ok = false;
    return ok;
  }
  uint16_t U16() { return Need(2) ? (p += 2, Be16(p - 2)) : 0; }
  uint32_t U32() { return Need(4) ? (p += 4, Be32(p - 4)) : 0; }
  uint64_t U64() { return Need(8) ? (p += 8, Be64(p - 8)) : 0; }
  std::string Str(size_t n) {
    if (!Need(n)) return {};
    std::string s(reinterpret_cast<const char*>(p), n);
    p += n;
    return s;
  }
  const uint8_t* Bytes(size_t n) { return Need(n) ? (p += n, p - n) : nullptr; }
};

// ---------------------------------------------------------------------------------------------------------------------
// The bundle: 'MK9V' u32 version; u32 costumes; per costume: u16+key, u32 DLC id, u16 INI edits (u8 kind: 0 a line
// added to the top of a section if it is not there, 1 a key set in a section made before [IniVersion] if missing;
// u16+section, u16+line), u16 patches (u32+the patch). A patch (tools/costumes/makepatch.py): 'MK9C' u32 1; u16
// sources (u16+path, u64 size, 32-byte SHA-256); u16+target path, u64 size, 32-byte SHA-256; u32+zlib of the
// operations (1 COPY varint source, offset, length; 2 DATA varint length, bytes; 0 END).

struct Source {
  std::string path;
  uint64_t size = 0;
};

struct Patch {
  std::vector<Source> sources;
  std::string target;
  uint64_t size = 0;
  uint8_t sha[32] = {};
  const uint8_t* ops = nullptr;
  size_t ops_size = 0;
};

struct IniEdit {
  uint8_t kind = 0;
  std::string section, line;
};

struct Costume {
  std::string key;
  uint32_t id = 0;
  std::vector<IniEdit> ini;
  std::vector<Patch> patches;
  bool from_pack = false;  // the downloaded pack's (made of the Vita's own data)
};

bool ParsePatch(const uint8_t* data, size_t size, Patch& patch) {
  Reader r{data, data + size};
  if (r.Str(4) != "MK9C" || r.U32() != 1) return false;
  const uint16_t sources = r.U16();
  for (uint16_t i = 0; i < sources && r.ok; ++i) {
    Source s;
    s.path = r.Str(r.U16());
    s.size = r.U64();
    r.Bytes(32);  // the source's SHA-256: the target's own covers it (a source of other bytes gives other bytes)
    patch.sources.push_back(std::move(s));
  }
  patch.target = r.Str(r.U16());
  patch.size = r.U64();
  if (const uint8_t* sha = r.Bytes(32)) std::memcpy(patch.sha, sha, 32);
  patch.ops_size = r.U32();
  patch.ops = r.Bytes(patch.ops_size);
  return r.ok && patch.ops && !patch.sources.empty();
}

bool ParseBundle(const uint8_t* data, size_t size, std::vector<Costume>& out) {
  Reader r{data, data + size};
  if (r.Str(4) != "MK9V" || r.U32() != 1) return false;
  const uint32_t count = r.U32();
  for (uint32_t i = 0; i < count && r.ok; ++i) {
    Costume c;
    c.key = r.Str(r.U16());
    c.id = r.U32();
    const uint16_t edits = r.U16();
    for (uint16_t k = 0; k < edits && r.ok; ++k) {
      IniEdit e;
      if (const uint8_t* kind = r.Bytes(1)) e.kind = *kind;
      e.section = r.Str(r.U16());
      e.line = r.Str(r.U16());
      c.ini.push_back(std::move(e));
    }
    const uint16_t patches = r.U16();
    for (uint16_t k = 0; k < patches && r.ok; ++k) {
      const uint32_t size = r.U32();
      const uint8_t* data = r.Bytes(size);
      Patch p;
      if (!data || !ParsePatch(data, size, p)) return false;
      c.patches.push_back(std::move(p));
    }
    out.push_back(std::move(c));
  }
  return r.ok;
}

// ---------------------------------------------------------------------------------------------------------------------
// Files

std::string Lower(std::string text) {
  for (char& c : text) c = char(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

// A game file by its path ('/' separated) as it is on the disk: Linux's file systems tell "Asset" from "asset".
fs::path OnDisk(const fs::path& root, const std::string& relative) {
  fs::path at = root;
  size_t start = 0;
  while (start < relative.size()) {
    const size_t slash = relative.find('/', start);
    const std::string part = relative.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
    start = slash == std::string::npos ? relative.size() : slash + 1;
    if (part.empty()) continue;
    std::error_code ec;
    if (fs::exists(at / part, ec)) {
      at /= part;
      continue;
    }
    fs::path found;
    for (const auto& entry : fs::directory_iterator(at, ec)) {
      if (Lower(rex::path_to_utf8(entry.path().filename())) == Lower(part)) {
        found = entry.path();
        break;
      }
    }
    at = found.empty() ? at / part : found;
  }
  return at;
}

bool ReadAll(const fs::path& file, std::string& out) {
  std::error_code ec;
  const uintmax_t size = fs::file_size(file, ec);
  if (ec) return false;
  // (a stream's own 4 KB at a time are 7,000 calls a package, through FUSE on a phone)
  std::vector<char> buffer(size_t(std::min<uintmax_t>(size + 1, 1u << 20)));
  std::ifstream in;
  in.rdbuf()->pubsetbuf(buffer.data(), std::streamsize(buffer.size()));
  in.open(file, std::ios::binary);
  if (!in) return false;
  out.resize(size_t(size));
  in.read(out.data(), std::streamsize(size));
  return uintmax_t(in.gcount()) == size;
}

// What the start's window shows: a package counts half once it is made and the rest as it is written (or left out).
struct Progress {
  std::atomic<uint64_t>& done;
  uint64_t left;
  void Add(uint64_t bytes) {
    bytes = std::min(bytes, left);
    left -= bytes;
    done += bytes;
  }
  ~Progress() { done += left; }
};

// A file written beside its place, then renamed over it: a half-written one never takes the place of a whole one.
bool WriteNew(const fs::path& file, std::string_view data, Progress* progress = nullptr) {
  std::error_code ec;
  fs::create_directories(file.parent_path(), ec);
  const fs::path part = fs::path(file).concat(".part");
#if defined(__ANDROID__)
  const int to = open(part.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0660);
  if (to < 0) return false;
  bool written = true;
  for (size_t at = 0; written && at < data.size();) {
    const ssize_t n = write(to, data.data() + at, std::min<size_t>(data.size() - at, 4u << 20));
    if (n < 0 && errno == EINTR) continue;
    written = n > 0;
    if (written) at += size_t(n);
    if (written && progress) progress->Add(uint64_t(n) / 2);
  }
  if (written) fsync(to);  // (a phone turned off now would keep the name and the size with nothing inside)
  close(to);
  if (!written) {
    fs::remove(part, ec);
    return false;
  }
#else
  {
    std::ofstream out(part, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(data.data(), std::streamsize(data.size()));
    if (!out) return false;
  }
#endif
  fs::rename(part, file, ec);
  if (ec) {
    fs::remove(file, ec);
    fs::rename(part, file, ec);
  }
  return !ec;
}

std::string Hex(const uint8_t* data, size_t size) {
  static const char kDigits[] = "0123456789abcdef";
  std::string out;
  for (size_t i = 0; i < size; ++i) {
    out += kDigits[data[i] >> 4];
    out += kDigits[data[i] & 15];
  }
  return out;
}

// Beside each package made, the SHA-256 it was checked against: a release whose patch makes other bytes (a costume
// fixed) makes it again, even at the same size.
fs::path Mark(const fs::path& file) { return fs::path(file).concat(".sha256"); }

uint64_t ReadVarint(const uint8_t*& p, const uint8_t* end, bool& ok) {
  uint64_t v = 0;
  for (int shift = 0; shift < 64; shift += 7) {
    if (p >= end) return ok = false, 0;
    const uint8_t b = *p++;
    v |= uint64_t(b & 0x7F) << shift;
    if (!(b & 0x80)) return v;
  }
  return ok = false, 0;
}

// A package of the game's decompressed (some 30 MB), the same for every patch that copies from it: made by the first
// thread that asks for it, gone after the last one.
struct Image {
  std::once_flag once;
  std::vector<uint8_t> bytes;
  std::string why;            // it could not be made
  std::atomic<int> uses{0};  // the patches that still want it
};
using Images = std::map<std::string, Image>;  // all of them there before the threads start

const std::vector<uint8_t>* ImageOf(const Source& s, const fs::path& game_root, Images& images, std::string& why) {
  Image& image = images.at(s.path);
  std::call_once(image.once, [&] {
    const fs::path path = OnDisk(game_root, s.path);
    std::error_code ec;
    if (fs::file_size(path, ec) != s.size || ec) {
      image.why = s.path + " no es el del juego de Xbox 360";
      return;
    }
    std::string raw, reason;
    if (!ReadAll(path, raw) || !PackageImage(raw, image.bytes, reason)) image.why = s.path + ": " + reason;
  });
  if (image.why.empty()) return &image.bytes;
  why = image.why;
  return nullptr;
}

// One package: its sources' images, the patch's operations, the file checked against its SHA-256 and written.
bool Make(const Patch& patch, const fs::path& game_root, Images& images, const fs::path& file, Progress& progress,
          std::string& why) {
  std::vector<const std::vector<uint8_t>*> sources;
  for (const Source& s : patch.sources) {
    const std::vector<uint8_t>* const image = ImageOf(s, game_root, images, why);
    if (!image) return false;
    sources.push_back(image);
  }
  // the operations
  std::vector<uint8_t> ops(4u << 20);
  mz_ulong ops_size = 0;
  for (int tries = 0; tries < 6; ++tries) {
    ops_size = mz_ulong(ops.size());
    const int rc = mz_uncompress(ops.data(), &ops_size, patch.ops, mz_ulong(patch.ops_size));
    if (rc == MZ_OK) break;
    if (rc != MZ_BUF_ERROR) return why = "parche roto", false;
    ops.resize(ops.size() * 4);
  }
  std::string out;
  out.reserve(size_t(patch.size));
  const uint8_t* p = ops.data();
  const uint8_t* const end = ops.data() + ops_size;
  bool ok = true;
  while (ok && p < end) {
    const uint8_t op = *p++;
    if (op == 0) break;
    if (op == 1) {
      const uint64_t source = ReadVarint(p, end, ok), offset = ReadVarint(p, end, ok), length = ReadVarint(p, end, ok);
      if (!ok || source >= sources.size() || offset + length > sources[source]->size()) return why = "parche roto", false;
      out.append(reinterpret_cast<const char*>(sources[source]->data() + offset), size_t(length));
    } else if (op == 2) {
      const uint64_t length = ReadVarint(p, end, ok);
      if (!ok || uint64_t(end - p) < length) return why = "parche roto", false;
      out.append(reinterpret_cast<const char*>(p), size_t(length));
      p += length;
    } else {
      return why = "parche roto", false;
    }
    if (out.size() > patch.size) return why = "parche roto", false;
  }
  if (!ok || out.size() != patch.size) return why = "parche roto", false;
  uint8_t sha[32];
  if (!mk9::updater::BytesSha256(out.data(), out.size(), sha) || std::memcmp(sha, patch.sha, 32) != 0) {
    return why = "el traje armado no coincide (¿archivos del juego de otra versión?)", false;
  }
  progress.Add(patch.size / 2);
  if (!WriteNew(file, out, &progress)) return why = "no se pudo escribir " + rex::path_to_utf8(file), false;
  WriteNew(Mark(file), Hex(patch.sha, 32));
  return true;
}

// Made at an earlier start by this release's patch (its size, and the SHA-256 it was checked against beside it).
bool Made(const fs::path& file, const Patch& patch) {
  std::error_code ec;
  if (fs::file_size(file, ec) != patch.size || ec) return false;
  std::string mark;
  return ReadAll(Mark(file), mark) && mark == Hex(patch.sha, 32);
}

fs::path Folder() { return mk9::platform::ExeDir() / "cache" / "costumes"; }

// The size of the packages missing here: the first start's, the pack's, or a release's with other patches.
uint64_t Missing(const std::vector<Costume>& costumes) {
  uint64_t bytes = 0;
  for (const Costume& c : costumes) {
    for (const Patch& p : c.patches) bytes += Made(Folder() / rex::to_path(p.target), p) ? 0 : p.size;
  }
  return bytes;
}

// How many threads make them. Each holds some 150 MB (a package and the three it is made of): fewer on a small phone.
int Makers() {
  int makers = std::clamp(int(std::thread::hardware_concurrency()) / 2, 1, 4);
#if defined(__ANDROID__)
  struct sysinfo memory {};
  if (sysinfo(&memory) == 0) {
    const uint64_t ram = uint64_t(memory.totalram) * memory.mem_unit;
    makers = std::min(makers, ram < (uint64_t(13) << 28) ? 1 : ram < (uint64_t(9) << 29) ? 2 : 4);  // 3.25 GB, 4.5 GB
  }
#endif
  return makers;
}

int g_made = 0;  // at this start

// The missing packages made; done: their bytes, as they are.
// mk9-lauta (2026-12-26): by several threads (they were one's: 10 s of a fast PC for the 32 of the two sets, a minute of
// a phone's).
void MakeMissing(const std::vector<Costume>& costumes, const fs::path& game_root, std::atomic<uint64_t>& done) {
  struct Job {
    const Costume* costume;
    const Patch* patch;
  };
  std::vector<Job> jobs;
  Images images;
  for (const Costume& c : costumes) {
    for (const Patch& p : c.patches) {
      if (Made(Folder() / rex::to_path(p.target), p)) continue;
      jobs.push_back({&c, &p});
      for (const Source& s : p.sources) ++images[s.path].uses;
    }
  }
  if (jobs.empty()) return;
  const auto start = std::chrono::steady_clock::now();
  std::atomic<size_t> next{0};
  std::atomic<int> made{0};
  const auto work = [&] {
    for (size_t i; (i = next.fetch_add(1)) < jobs.size();) {
      const auto& [costume, patch] = jobs[i];
      Progress progress{done, patch->size};
      std::string why;
      bool ok = false;
      std::error_code ec;
      const fs::space_info space = fs::space(Folder().parent_path(), ec);
      try {
        // no room for it: said before the work, which every start would do again for nothing
        if (!ec && space.available < patch->size + (uint64_t(64) << 20)) throw std::runtime_error("no hay lugar en el disco");
        ok = Make(*patch, game_root, images, Folder() / rex::to_path(patch->target), progress, why);
      } catch (const std::exception& e) {
        why = e.what();  // no memory for it
      }
      for (const Source& s : patch->sources) {
        Image& image = images.at(s.path);
        if (image.uses.fetch_sub(1) == 1) std::vector<uint8_t>().swap(image.bytes);
      }
      if (ok) {
        ++made;
      } else {
        REXLOG_WARN("[costumes] {}: {} not made ({}): left out", costume->key, patch->target, why);
      }
    }
  };
  std::vector<std::thread> threads;
  for (int i = std::min(Makers(), int(jobs.size())); i > 1; --i) threads.emplace_back(work);
  work();
  for (std::thread& t : threads) t.join();
  g_made += made;
  REXLOG_INFO("[costumes] {} of {} packages made ({} MB) in {:.1f} s by {} threads", made.load(), jobs.size(),
              done.load() / 1000000, std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(),
              threads.size() + 1);
}

// mk9-lauta (2026-12-23): a slip in a published patch, corrected in the package it made. The pack stays the same: its
// packages' SHA-256 are the set's signature, which the rooms compare, and with others this version could not play online
// with the 1.4.8.
struct Correction {
  std::string_view file;
  uint64_t offset;
  std::string_view was, is;  // of the same length
};
constexpr Correction kCorrections[] = {
    // Reptile MK3 (issue #45): his script asks for the mask he takes off when he wins by the MK1 costume's name, and the
    // package has it by its own: a piece without a mesh, and the game froze looking for its bones (jobs.toml).
    {"CHAR_Reptile_E.xxx", 0x7A00B3, "RE_C_Cowl_Sk", "RE_E_Cowl_Sk"},
};

void Correct(const fs::path& file) {
  const std::string name = rex::path_to_utf8(file.filename());
  for (const Correction& c : kCorrections) {
    if (name != c.file) continue;
    std::string now(c.was.size(), '\0');
    {
      std::ifstream in(file, std::ios::binary);
      if (!in.seekg(std::streamoff(c.offset)) || !in.read(now.data(), std::streamsize(now.size())) || now != c.was) continue;
    }
    std::fstream out(file, std::ios::binary | std::ios::in | std::ios::out);
    out.seekp(std::streamoff(c.offset));
    out.write(c.is.data(), std::streamsize(c.is.size()));
    out.flush();
    if (out) {
      REXLOG_INFO("[costumes] {} corrected: {} -> {}", name, c.was, c.is);
    } else {
      REXLOG_WARN("[costumes] {} could not be corrected ({} -> {})", name, c.was, c.is);
    }
  }
}

// ---------------------------------------------------------------------------------------------------------------------
// Coalesced.ini: a 4-byte header, then (big-endian length, name) (length, body) per INI file. The costumes' lines go
// to the game's Xe-MK9Game.ini.

void PutBe32(std::string& d, uint32_t v) {
  d.push_back(char(v >> 24));
  d.push_back(char(v >> 16));
  d.push_back(char(v >> 8));
  d.push_back(char(v));
}

std::vector<std::string> Split(const std::string& text, const std::string& sep) {
  std::vector<std::string> out;
  size_t start = 0;
  while (true) {
    const size_t at = text.find(sep, start);
    if (at == std::string::npos) {
      out.push_back(text.substr(start));
      return out;
    }
    out.push_back(text.substr(start, at - start));
    start = at + sep.size();
  }
}

// The section's header line and the line after its last one (the next header), or npos.
std::pair<size_t, size_t> SectionSpan(const std::vector<std::string>& lines, const std::string& header) {
  for (size_t i = 0; i < lines.size(); ++i) {
    if (Lower(lines[i]) != Lower(header)) continue;
    size_t e = i + 1;
    while (e < lines.size() && (lines[e].empty() || lines[e][0] != '[')) ++e;
    return {i, e};
  }
  return {std::string::npos, std::string::npos};
}

bool EditIni(std::string& body, const std::vector<const Costume*>& costumes) {
  std::string end;
  if (!body.empty() && body.back() == '\0') {
    body.pop_back();
    end = std::string(1, '\0');
  }
  const std::string eol = body.find("\r\n") != std::string::npos ? "\r\n" : "\n";
  std::vector<std::string> lines = Split(body, eol);
  for (const Costume* c : costumes) {
    for (const IniEdit& edit : c->ini) {
      auto [h, e] = SectionSpan(lines, edit.section);
      if (edit.kind == 0) {
        if (h == std::string::npos) return false;
        if (std::find(lines.begin() + long(h) + 1, lines.begin() + long(e), edit.line) == lines.begin() + long(e)) {
          lines.insert(lines.begin() + long(h) + 1, edit.line);
        }
        continue;
      }
      if (h == std::string::npos) {  // a section of its own, before [IniVersion] (or at the end)
        size_t at = SectionSpan(lines, "[IniVersion]").first;
        if (at == std::string::npos) at = lines.size();
        lines.insert(lines.begin() + long(at), {edit.section, std::string()});
        std::tie(h, e) = SectionSpan(lines, edit.section);
      }
      const std::string key = Lower(edit.line.substr(0, edit.line.find('=')));
      bool set = false;
      for (size_t i = h + 1; i < e; ++i) {
        if (Lower(lines[i].substr(0, lines[i].find('='))) == key) {
          lines[i] = edit.line;
          set = true;
          break;
        }
      }
      if (!set) {  // after the section's last line (its lines in the bundle's order)
        size_t at = e;
        while (at > h + 1 && lines[at - 1].empty()) --at;
        lines.insert(lines.begin() + long(at), edit.line);
      }
    }
  }
  body.clear();
  for (size_t i = 0; i < lines.size(); ++i) {
    if (i) body += eol;
    body += lines[i];
  }
  body += end;
  return true;
}

bool EditCoalesced(const std::string& data, const std::vector<const Costume*>& costumes, std::string& out) {
  struct Entry {
    std::string name, body;
  };
  std::vector<Entry> entries;
  const auto* d = reinterpret_cast<const uint8_t*>(data.data());
  size_t o = 4;
  while (o < data.size()) {
    if (o + 4 > data.size()) return false;
    const size_t n = Be32(d + o);
    if (o + 8 + n > data.size()) return false;
    Entry e;
    e.name = data.substr(o + 4, n);
    o += 4 + n;
    const size_t m = Be32(d + o);
    if (o + 4 + m > data.size()) return false;
    e.body = data.substr(o + 4, m);
    o += 4 + m;
    entries.push_back(std::move(e));
  }
  int edited = 0;
  for (Entry& e : entries) {
    std::string name = e.name;
    while (!name.empty() && name.back() == '\0') name.pop_back();
    name = Lower(name);
    if (name.size() < 14 || name.compare(name.size() - 14, 14, "xe-mk9game.ini") != 0) continue;
    if (!EditIni(e.body, costumes)) return false;
    ++edited;
  }
  if (edited != 1) return false;
  out = data.substr(0, 4);
  for (const Entry& e : entries) {
    PutBe32(out, uint32_t(e.name.size()));
    out += e.name;
    PutBe32(out, uint32_t(e.body.size()));
    out += e.body;
  }
  return true;
}

// mk9-lauta (2026-12-11): the costume menu's names (Localization/Coalesced.<lang>, MK9Game.<lang>'s [PlayerSelect]:
// "char_<costume>=<name>" and "<costume>=<the fighter's name>"). The disc names every PS Vita costume but two (Skarlet's
// D and Kenshi's B): their menu said "BUG_ME". The lines missing are added: MK1/MK2/MK3 by the costume's look (its
// SourceAsset), else the language's name of a second costume (char_scorpion_b's). Nothing when nothing is missing.
bool EditLocalization(const std::string& data, const std::vector<const Costume*>& costumes, std::string& out,
                      int& added) {
  added = 0;
  std::vector<std::pair<std::string, std::string>> entries;
  const auto* d = reinterpret_cast<const uint8_t*>(data.data());
  size_t o = 4;
  while (o < data.size()) {
    if (o + 4 > data.size()) return false;
    const size_t n = Be32(d + o);
    if (o + 8 + n > data.size()) return false;
    std::string name = data.substr(o + 4, n);
    o += 4 + n;
    const size_t m = Be32(d + o);
    if (o + 4 + m > data.size()) return false;
    entries.emplace_back(std::move(name), data.substr(o + 4, m));
    o += 4 + m;
  }
  for (auto& [name, body] : entries) {
    if (Lower(name).find("\\mk9game.") == std::string::npos) continue;
    std::string end;
    if (!body.empty() && body.back() == '\0') {
      body.pop_back();
      end = std::string(1, '\0');
    }
    const std::string eol = body.find("\r\n") != std::string::npos ? "\r\n" : "\n";
    std::vector<std::string> lines = Split(body, eol);
    auto [h, e] = SectionSpan(lines, "[PlayerSelect]");
    if (h == std::string::npos) {
      body += end;
      continue;
    }
    auto value = [&](const std::string& key) -> std::string {
      for (size_t i = h + 1; i < e; ++i) {
        const size_t eq = lines[i].find('=');
        if (eq != std::string::npos && Lower(lines[i].substr(0, eq)) == key) return lines[i].substr(eq + 1);
      }
      return {};
    };
    const std::string second = value("char_scorpion_b");
    if (second.empty()) {  // (a language with no costume names: none added)
      body += end;
      continue;
    }
    std::vector<std::string> add;
    for (const Costume* c : costumes) {
      const std::string key = Lower(c->key);
      const size_t cut = key.rfind('_');
      if (cut == std::string::npos) continue;
      if (value("char_" + key).empty()) {
        std::string look;
        for (const IniEdit& edit : c->ini) {
          if (Lower(edit.line).rfind("sourceasset=", 0) == 0) look = Lower(edit.line);
        }
        const std::string label = look.find("_mk3") != std::string::npos   ? "MK3"
                                  : look.find("_mk2") != std::string::npos ? "MK2"
                                  : look.find("_mk1") != std::string::npos ? "MK1"
                                                                            : second;
        add.push_back("char_" + key + "=" + label);
      }
      if (value(key).empty()) {
        const std::string fighter = value(key.substr(0, cut));
        if (!fighter.empty()) add.push_back(key + "=" + fighter);
      }
    }
    if (add.empty()) {
      body += end;
      continue;
    }
    lines.insert(lines.begin() + long(h) + 1, add.begin(), add.end());
    added += int(add.size());
    body.clear();
    for (size_t i = 0; i < lines.size(); ++i) {
      if (i) body += eol;
      body += lines[i];
    }
    body += end;
  }
  if (!added) return true;
  out = data.substr(0, 4);
  for (const auto& [name, body] : entries) {
    PutBe32(out, uint32_t(name.size()));
    out += name;
    PutBe32(out, uint32_t(body.size()));
    out += body;
  }
  return true;
}

// The TOC: Coalesced.ini's line with its new size, a line per costume package ("<size> 0 0 ..\Asset\<name> 0"; the
// size set when the game's TOC lists it already).
std::string EditToc(const std::string& toc, uint64_t coalesced, const std::vector<std::pair<std::string, uint64_t>>& add,
                    const std::vector<std::pair<std::string, uint64_t>>& sizes = {}) {
  const std::string eol = toc.find("\r\n") != std::string::npos ? "\r\n" : "\n";
  std::vector<std::string> lines = Split(toc, eol);
  while (!lines.empty() && lines.back().empty()) lines.pop_back();
  // a file's line ("<size> 0 0 <path> 0") given its new size; false when the TOC does not list it
  auto set_size = [&](const std::string& path, uint64_t size) {
    bool found = false;
    for (std::string& line : lines) {
      const size_t space = line.find(' ');
      const std::string low = Lower(line);
      const size_t at = low.find(Lower(path));
      if (space == std::string::npos || at == std::string::npos || at == 0 || low[at - 1] != ' ' ||
          low.compare(at + path.size(), 1, " ") != 0) {
        continue;
      }
      line = std::to_string(size) + line.substr(space);
      found = true;
    }
    return found;
  };
  set_size("..\\Config\\Coalesced.ini", coalesced);
  for (const auto& [path, size] : sizes) set_size(path, size);
  for (const auto& [name, size] : add) {
    if (!set_size("..\\Asset\\" + name, size)) lines.push_back(std::to_string(size) + " 0 0 ..\\Asset\\" + name + " 0");
  }
  std::string out;
  for (const std::string& line : lines) out += line + eol;
  return out;
}

uint32_t Fnv(std::string_view text, uint32_t h = 2166136261u) {
  for (unsigned char c : text) h = (h ^ c) * 16777619u;
  return h;
}

std::string g_pack;  // the pack's bytes (its patches point into them)
// The start's download of it (AtStart): thousandths, and whether it goes on (the window's bar)
std::atomic<int> g_pack_got{0};
std::atomic<bool> g_pack_downloading{false};
bool g_pack_checked = false;         // PackPath() is the published pack: checked at this start (or just downloaded)
bool g_pack_missing = false;         // wanted at this start, but not here (its download failed: F2 says so)
std::atomic<bool> g_pack_in{false};  // its costumes are in this game (the rooms say so)

fs::path PackPath() { return mk9::platform::ExeDir() / "costumes" / "vita_costumes_pack.bin"; }

// The published pack: its size, then its SHA-256.
bool PackGood(const fs::path& file) {
  std::error_code ec;
  uint8_t digest[32];
  return *kPackSha && fs::file_size(file, ec) == kPackSize && !ec && updater::FileSha256(file, digest) &&
         Hex(digest, 32) == kPackSha;
}

// The pack's costumes after the built-in ones: the downloaded pack (when it is the published one) or the test's file.
void LoadPack(std::vector<Costume>& costumes) {
  const std::string test = REXCVAR_GET(mk9_vita_costumes_pack);
  const fs::path file = test.empty() ? PackPath() : rex::to_path(test);
  std::error_code ec;
  if (!fs::is_regular_file(file, ec)) return;
  if (test.empty() && !g_pack_checked && !PackGood(file)) {
    REXLOG_WARN("[costumes] {} is not the published pack (size or SHA-256): deleted", rex::path_to_utf8(file));
    fs::remove(file, ec);
    return;
  }
  std::vector<Costume> more;
  if (!ReadAll(file, g_pack) || !ParseBundle(reinterpret_cast<const uint8_t*>(g_pack.data()), g_pack.size(), more)) {
    REXLOG_ERROR("[costumes] the pack {} is damaged: its costumes left out", rex::path_to_utf8(file));
    return;
  }
  REXLOG_INFO("[costumes] the pack {}: {} costumes", rex::path_to_utf8(file), more.size());
  for (Costume& c : more) {
    c.from_pack = true;
    costumes.push_back(std::move(c));
  }
}

// Every costume: the ones built in and, when it is here, the pack's.
const std::vector<Costume>& All() {
  static const std::vector<Costume> all = [] {
    std::vector<Costume> costumes;
    if (!ParseBundle(kVitaCostumes, kVitaCostumesSize, costumes)) {
      REXLOG_ERROR("[costumes] the built-in costume patches are damaged: none");
      return std::vector<Costume>();
    }
    LoadPack(costumes);
    return costumes;
  }();
  return all;
}

// Downloaded at the start when it is published and not here; not in an online session's game (started again joined
// to a room, watching, or a replay: its content was what the room compared) nor in a test (no lobby, a scripted pad,
// an online test, a test's pack).
bool PackWanted() {
  if (!*kPackUrl || !REXCVAR_GET(mk9_vita_costumes) || rex::cvar::GetFlagByName("mk9_lobby_url") == "off") return false;
  for (const char* name : {"mk9_net_room", "mk9_net_role", "mk9_net_replay", "mk9_input_script",
                           "mk9_input_script_file", "mk9_online_test", "mk9_vita_costumes_pack"}) {
    if (!rex::cvar::GetFlagByName(name).empty()) return false;
  }
  return true;
}

// The download, on its own thread while the window shows it: on from the .partial a stopped one left, and in the
// pack's place only when it is the published one.
void DownloadPack() {
  const fs::path file = PackPath();
  fs::path partial = file;
  partial += ".partial";
  std::error_code ec;
  fs::create_directories(file.parent_path(), ec);
  uint64_t got = fs::exists(partial, ec) ? fs::file_size(partial, ec) : 0;
  if (ec || got >= kPackSize) got = 0;  // nothing usable there: from the start
  std::ofstream out(partial, std::ios::binary | (got ? std::ios::app : std::ios::trunc));
  if (!out) {
    REXLOG_ERROR("[costumes] could not write {}", rex::path_to_utf8(partial));
    return;
  }
  REXLOG_INFO("[costumes] downloading the PS Vita costumes' pack ({} MB) from {}{}", kPackSize >> 20, kPackUrl,
              got ? fmt::format(", on from {} KB", got >> 10) : std::string());
  g_pack_got = int(got * 1000 / kPackSize);  // the bar from where it was
  std::string error;
  const bool ok = updater::DownloadTo(
      kPackUrl,
      [&](const char* data, size_t n) {
        out.write(data, std::streamsize(n));
        if (!out) return false;
        got += n;
        g_pack_got = int(std::min<uint64_t>(1000, got * 1000 / kPackSize));
        return true;
      },
      &error, got);
  out.close();
  if (!ok) {
    REXLOG_WARN("[costumes] the pack's download stopped ({}): it goes on at the next start", error);
    return;
  }
  if (!PackGood(partial)) {
    REXLOG_ERROR("[costumes] the download is not the published pack (size or SHA-256): discarded");
    fs::remove(partial, ec);
    return;
  }
  fs::rename(partial, file, ec);
  if (ec) {
    REXLOG_ERROR("[costumes] the pack could not take its place ({}): it is downloaded again at the next start",
                 ec.message());
    fs::remove(partial, ec);
    return;
  }
  g_pack_checked = true;
  REXLOG_INFO("[costumes] the PS Vita costumes' pack downloaded: its costumes are in from this start");
}

void FetchPack() {
  if (!PackWanted()) return;
  const fs::path file = PackPath();
  std::error_code ec;
  if (fs::exists(file, ec)) {
    if (PackGood(file)) {
      g_pack_checked = true;
      return;
    }
    REXLOG_WARN("[costumes] {} is not the published pack (size or SHA-256): downloaded again", rex::path_to_utf8(file));
    fs::remove(file, ec);
  }
  g_pack_downloading = true;
  std::thread download([] {
    DownloadPack();
    g_pack_downloading = false;
  });
  const bool stayed = fetch_window::Run(
      {"MK9 Online by Lauta - PS Vita", i18n::T("Descargando los trajes de PS Vita"),
       i18n::T("Los trajes extra de la versión de PS Vita se suman al juego (una sola vez, unos 15 MB). Cuando "
               "termine, el juego arranca con ellos."),
       i18n::T("Si cerrás esta ventana se cierra el juego: la descarga sigue la próxima vez que lo abras."), kPackSize},
      [](float& progress) {
        progress = float(g_pack_got.load(std::memory_order_relaxed)) / 1000.0f;
        return g_pack_downloading.load(std::memory_order_relaxed);
      });
  if (!stayed) {
    REXLOG_INFO("[costumes] the start's window was closed while the pack downloaded: the game closes (the download "
                "goes on at the next start)");
    fetch_window::CloseGame();
  }
  download.join();  // ended (the window closed by itself), or no window could open: its end waited for here
  g_pack_missing = !g_pack_checked;
  REXLOG_INFO("[costumes] the start's window: {}", g_pack_checked ? "the pack downloaded" : "no pack this time");
}

#if defined(__ANDROID__)
// mk9-lauta (2026-12-26): the packages made before the renderer has the screen, with a window that says how far it is: in
// Install, behind a black picture, the first start of a slow phone took a minute that looked like a hang.
void MakeWithWindow(const fs::path& game_root) {
  if (game_root.empty() || !REXCVAR_GET(mk9_vita_costumes)) return;
  const std::vector<Costume>& costumes = All();
  const uint64_t bytes = Missing(costumes);
  if (!bytes) return;
  std::atomic<uint64_t> done{0};
  std::atomic<bool> making{true};
  std::thread maker([&] {
    MakeMissing(costumes, game_root, done);
    making = false;
  });
  fetch_window::Words words{"MK9 Online by Lauta - PS Vita", i18n::T("Preparando los trajes de PS Vita"),
                            i18n::T("Se arman con los archivos de tu juego, una sola vez. Cuando termine, el juego arranca "
                                    "con ellos."),
                            i18n::T("Si cerrás el juego, sigue la próxima vez que lo abras."), bytes};
  words.making = true;
  const bool stayed = fetch_window::Run(words, [&](float& progress) {
    progress = float(double(done.load(std::memory_order_relaxed)) / double(bytes));
    return making.load(std::memory_order_relaxed);
  });
  if (!stayed) {
    REXLOG_INFO("[costumes] the start's window was closed while the costumes were made: the game closes (the rest at the "
                "next start)");
    fetch_window::CloseGame();
  }
  maker.join();
}
#endif

}  // namespace

void AtStart(const std::filesystem::path& game_root) {
  FetchPack();
#if defined(__ANDROID__)
  MakeWithWindow(game_root);
#endif
}

void Install(rex::filesystem::VirtualFileSystem* vfs, const std::filesystem::path& game_root) {
  if (!vfs || game_root.empty() || !REXCVAR_GET(mk9_vita_costumes)) return;
  const auto start = std::chrono::steady_clock::now();
  const std::vector<Costume>& costumes = All();
  const fs::path folder = Folder();
  std::atomic<uint64_t> done{0};
  MakeMissing(costumes, game_root, done);
  std::vector<const Costume*> ready;
  std::vector<std::pair<std::string, uint64_t>> files;
  for (const Costume& c : costumes) {
    // a costume with a package that could not be made is left out
    if (!std::all_of(c.patches.begin(), c.patches.end(),
                     [&](const Patch& p) { return Made(folder / rex::to_path(p.target), p); })) {
      continue;
    }
    for (const Patch& p : c.patches) {
      Correct(folder / rex::to_path(p.target));
      files.emplace_back(p.target.substr(p.target.rfind('/') + 1), p.size);
    }
    ready.push_back(&c);
  }
  if (ready.empty()) return;
  // the registration: the game's own Coalesced.ini and TOC (as they are now: the disc's, or Kratos') with the lines
  std::string coalesced, toc, coalesced_out;
  if (!ReadAll(OnDisk(game_root, "Config/Coalesced.ini"), coalesced) || !ReadAll(OnDisk(game_root, "Xbox360TOC.txt"), toc) ||
      !EditCoalesced(coalesced, ready, coalesced_out)) {
    REXLOG_WARN("[costumes] the game's Coalesced.ini or TOC could not be read or edited: no costumes");
    return;
  }
  // the costume menu's names the disc lacks (EditLocalization), in each language's file
  std::vector<std::pair<fs::path, std::string>> localized;
  std::vector<std::pair<std::string, uint64_t>> sizes;
  for (const char* lang : {"eng", "fra", "ger", "int", "ita", "por", "spa"}) {
    const std::string file = std::string("Coalesced.") + lang;
    std::string data, edited;
    int added = 0;
    if (!ReadAll(OnDisk(game_root, "Localization/" + file), data) || !EditLocalization(data, ready, edited, added) ||
        !added) {
      continue;
    }
    sizes.emplace_back("..\\Localization\\" + file, edited.size());
    localized.emplace_back(folder / "Localization" / file, std::move(edited));
  }
  const std::string toc_out = EditToc(toc, coalesced_out.size(), files, sizes);
  for (const auto& [path, data] : localized) {
    std::string now;
    if ((!ReadAll(path, now) || now != data) && !WriteNew(path, data)) {
      REXLOG_WARN("[costumes] {} could not be written: the costume menu keeps the disc's names", rex::path_to_utf8(path));
    }
  }
  std::string have;
  for (const auto& [path, data] : {std::pair<fs::path, const std::string*>{folder / "Config" / "Coalesced.ini", &coalesced_out},
                                   {folder / "Xbox360TOC.txt", &toc_out}}) {
    if ((!ReadAll(path, have) || have != *data) && !WriteNew(path, *data)) {
      REXLOG_WARN("[costumes] {} could not be written: no costumes", rex::path_to_utf8(path));
      return;
    }
  }
  auto device = std::make_unique<rex::filesystem::HostPathDevice>(std::string(kGameMount), folder, true);
  device->SetOverlay(true);
  if (!device->Initialize() || !vfs->RegisterDevice(std::move(device))) {
    REXLOG_WARN("[costumes] {} could not be mounted: no costumes", rex::path_to_utf8(folder));
    return;
  }
  // the set and each package's bytes (a release that fixes a costume says so to the other games)
  uint32_t signature = Fnv("mk9-lauta vita costumes 1");
  std::string keys;
  for (const Costume* c : ready) {
    signature = Fnv(c->key, signature);
    for (const Patch& p : c->patches) signature = Fnv(std::string_view(reinterpret_cast<const char*>(p.sha), 32), signature);
    keys += (keys.empty() ? "" : ", ") + c->key;
  }
  g_signature = signature ? signature : 1;
  g_summary = std::to_string(ready.size());
  g_pack_in = std::any_of(ready.begin(), ready.end(), [](const Costume* c) { return c->from_pack; });
  g_installed = true;
  REXLOG_INFO("[costumes] {} PS Vita costumes ({}; {} packages made now) in {}, over the game's files, in {:.1f} s",
              ready.size(), keys, g_made, rex::path_to_utf8(folder),
              std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
}

bool Installed() { return g_installed.load(std::memory_order_relaxed); }

uint32_t Signature() { return g_signature.load(std::memory_order_relaxed); }

std::string Summary() { return g_summary; }

bool PackIn() { return g_pack_in.load(std::memory_order_relaxed); }

bool PackMissing() { return g_pack_missing; }

}  // namespace mk9::vita_costumes

#endif  // MK9_VITA_COSTUMES
