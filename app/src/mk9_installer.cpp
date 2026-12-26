// mk9-lauta (2026-11-09): the first start's installer (mk9_installer.h).

#include "mk9_installer.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <bcrypt.h>
#include <commctrl.h>
#include <shobjidl.h>
#else
// mk9-lauta (2026-11-13): Linux: the disc read by pread, SHA-256 by mk9_sha256.h, the window a small one of the game's
// (mk9_small_window.h: SDL's, drawn with Dear ImGui), SDL's file dialogs
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <ctime>
#include <optional>

#include <SDL3/SDL.h>

#include "imgui.h"
#include <rex/system.h>

#include "mk9_sha256.h"
#include "mk9_small_window.h"
#if defined(__ANDROID__)
#include <spdlog/sinks/basic_file_sink.h>

#include "mk9_background.h"
#include "mk9_hardware.h"
#include "mk9_kratos.h"
#include "ui/start_screens.h"
#endif
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#include <fmt/format.h>
#include <rex/filesystem.h>
#include <rex/logging.h>
#include <toml++/toml.hpp>

#include "mk9_platform.h"
#include "online/i18n.h"

#if defined(MK9_BUILTIN_CONFIG)
#include "mk9_builtin_config.h"  // kMk9GameFiles: app/mk9_game_files.txt
#endif

#if defined(_WIN32)
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "ole32.lib")
#endif

namespace mk9::installer {
namespace {

namespace fs = std::filesystem;

// mk9-lauta (2026-11-17): the installer in the player's language (before mk9.toml is read: this PC's, i18n.h)
using i18n::T;

template <typename... Args>
std::string Tf(const char* es, Args&&... args) {
  return fmt::format(fmt::runtime(T(es)), std::forward<Args>(args)...);
}

// mk9-lauta (2026-12-24, issue #26): the player's copy, given from outside (mk9_installer.h). Empty: none.
fs::path GivenCopy() {
  for (const char* name : {"MK9_INSTALL_FROM", "MK9_TEST_INSTALL"}) {
    if (const fs::path path = platform::EnvPath(name); !path.empty()) return path;
  }
  return {};
}

// --- The game's files: path, size, SHA-256 (app/mk9_game_files.txt) ------------------------------------------------

struct GameFile {
  std::string path;  // '/' separated, as in the list
  uint64_t size = 0;
  std::array<uint8_t, 32> sha256{};
};

std::string Lower(std::string_view text) {
  std::string out(text);
  for (char& c : out) c = char(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

std::vector<GameFile> GameFiles() {
  std::vector<GameFile> files;
#if defined(MK9_BUILTIN_CONFIG)
  std::string_view text = kMk9GameFiles;
  while (!text.empty()) {
    const size_t end = text.find('\n');
    std::string_view line = text.substr(0, end);
    text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (line.empty() || line[0] == '#') continue;
    const size_t a = line.find(' ');
    const size_t b = a == std::string_view::npos ? a : line.find(' ', a + 1);
    if (b == std::string_view::npos || b - a - 1 != 64) continue;
    GameFile f;
    f.size = std::strtoull(std::string(line.substr(0, a)).c_str(), nullptr, 10);
    for (size_t i = 0; i < 32; ++i) {
      f.sha256[i] = uint8_t(std::stoul(std::string(line.substr(a + 1 + 2 * i, 2)), nullptr, 16));
    }
    f.path = std::string(line.substr(b + 1));
    files.push_back(std::move(f));
  }
#endif
  return files;
}

#if defined(_WIN32)
// --- SHA-256 (Windows' CNG) -----------------------------------------------------------------------------------------

class Sha256 {
 public:
  Sha256() {
    if (BCryptOpenAlgorithmProvider(&alg_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0) {
      BCryptCreateHash(alg_, &hash_, nullptr, 0, nullptr, 0, 0);
    }
  }
  ~Sha256() {
    if (hash_) BCryptDestroyHash(hash_);
    if (alg_) BCryptCloseAlgorithmProvider(alg_, 0);
  }
  void Update(const void* data, size_t size) {
    if (hash_) BCryptHashData(hash_, static_cast<PUCHAR>(const_cast<void*>(data)), ULONG(size), 0);
  }
  std::array<uint8_t, 32> Finish() {
    std::array<uint8_t, 32> out{};
    if (hash_) BCryptFinishHash(hash_, out.data(), ULONG(out.size()), 0);
    return out;
  }

 private:
  BCRYPT_ALG_HANDLE alg_ = nullptr;
  BCRYPT_HASH_HANDLE hash_ = nullptr;
};
#else
// --- SHA-256 (Linux: mk9_sha256.h, the system's libcrypto, else picohash) -------------------------------------------

class Sha256 {
 public:
  Sha256() : hash_(mk9_sha256_begin()) {}
  ~Sha256() {
    if (hash_) {
      unsigned char unused[32];
      mk9_sha256_end(hash_, unused);
    }
  }
  Sha256(const Sha256&) = delete;
  Sha256& operator=(const Sha256&) = delete;
  void Update(const void* data, size_t size) { mk9_sha256_add(hash_, data, size); }
  std::array<uint8_t, 32> Finish() {
    std::array<uint8_t, 32> out{};
    if (hash_) mk9_sha256_end(hash_, out.data());
    hash_ = nullptr;
    return out;
  }

 private:
  mk9_sha256* hash_ = nullptr;
};
#endif

// --- An Xbox 360 disc image (XDVDFS: the game partition's directory trees) -----------------------------------------

class Disc {
 public:
  struct Entry {
    uint64_t offset = 0;
    uint64_t size = 0;
  };

  ~Disc() {
#if defined(_WIN32)
    if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
#else
    if (fd_ >= 0) close(fd_);
#endif
  }

  bool Open(const fs::path& path, std::string& error) {
#if defined(_WIN32)
    file_ = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                        FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file_ == INVALID_HANDLE_VALUE) {
#else
#if defined(__ANDROID__)
    // mk9-lauta (2026-12-15): Android's file picker hands out content:// URIs, not paths: the system opens the file
    // and gives the descriptor (sdk/src/core/filesystem_android.cpp).
    if (rex::filesystem::IsAndroidContentUri(path.string())) {
      fd_ = rex::filesystem::OpenAndroidContentFileDescriptor(path.string(), "r");
    } else
#endif
    fd_ = open(path.c_str(), O_RDONLY | O_CLOEXEC);
#if defined(POSIX_FADV_SEQUENTIAL)
    if (fd_ >= 0) posix_fadvise(fd_, 0, 0, POSIX_FADV_SEQUENTIAL);
#endif
    if (fd_ < 0) {
#endif
      error = T("No se pudo abrir el archivo.");
      return false;
    }
#if defined(__ANDROID__)
    // mk9-lauta (2026-12-23): a file of a cloud's app comes through a pipe, with no way to read it from its middle
    struct stat about {};
    const bool known = fstat(fd_, &about) == 0;
    const bool seekable = lseek(fd_, 0, SEEK_CUR) >= 0;
    REXLOG_INFO("[installer] the image: {} MB{}", known ? uint64_t(about.st_size) >> 20 : 0, seekable ? "" : ", which cannot be read from its middle");
    if (!seekable) {
      error = T("Ese archivo está en la nube: bajalo al celular y elegilo desde ahí.");
      return false;
    }
#endif
    // where the game partition starts: a plain image, or a whole disc of each Xbox 360 disc generation
    static const uint64_t kPartitions[] = {0, 0x2080000, 0xFD90000, 0x18300000};
    for (uint64_t partition : kPartitions) {
      uint8_t sector[2048];
      if (!Read(partition + 32 * 2048, sector, sizeof(sector))) continue;
      if (std::memcmp(sector, "MICROSOFT*XBOX*MEDIA", 20) != 0) continue;
      const uint32_t root_sector = Get32(sector + 20), root_size = Get32(sector + 24);
      std::set<uint64_t> seen;
      Walk(partition, root_sector, root_size, "", 0, seen);
      if (!files_.empty()) return true;
    }
    // mk9-lauta (2026-12-23): the image as it was downloaded, still in its archive
    uint8_t first[8] = {};
    Read(0, first, sizeof(first));
    const bool packed = std::memcmp(first, "PK\x03\x04", 4) == 0 || std::memcmp(first, "Rar!", 4) == 0 || std::memcmp(first, "7z\xBC\xAF", 4) == 0;
    error = packed ? T("Ese archivo está comprimido (.zip, .rar o .7z): descomprimilo y elegí la imagen .iso que tiene adentro.")
                   : T("No es una imagen de un disco de Xbox 360.");
    return false;
  }

  const Entry* Find(std::string_view path) const {
    auto it = files_.find(Lower(path));
    return it == files_.end() ? nullptr : &it->second;
  }

  bool Read(uint64_t offset, void* out, size_t size) {
#if !defined(_WIN32)
    auto* bytes = static_cast<uint8_t*>(out);
    while (size > 0) {
      const ssize_t got = pread(fd_, bytes, std::min<size_t>(size, 1 << 24), off_t(offset));
      if (got < 0 && errno == EINTR) continue;
      if (got <= 0) return false;
      bytes += got;
      size -= size_t(got);
      offset += uint64_t(got);
    }
    return true;
#else
    LARGE_INTEGER at;
    at.QuadPart = LONGLONG(offset);
    if (!SetFilePointerEx(file_, at, nullptr, FILE_BEGIN)) return false;
    auto* bytes = static_cast<uint8_t*>(out);
    while (size > 0) {
      DWORD got = 0;
      const DWORD want = DWORD(std::min<size_t>(size, 1 << 24));
      if (!ReadFile(file_, bytes, want, &got, nullptr) || got == 0) return false;
      bytes += got;
      size -= got;
    }
    return true;
#endif
  }

 private:
  static uint32_t Get32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
  static uint16_t Get16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }

  // One directory's table: a binary tree of entries (left and right children as offsets in 4-byte words).
  void Walk(uint64_t partition, uint32_t sector, uint32_t size, const std::string& prefix, int depth,
            std::set<uint64_t>& seen) {
    if (size == 0 || size > (64u << 20) || depth > 32) return;
    const uint64_t at = partition + uint64_t(sector) * 2048;
    if (!seen.insert(at).second) return;
    std::vector<uint8_t> table(size);
    if (!Read(at, table.data(), size)) return;
    std::vector<uint32_t> stack{0};
    std::set<uint32_t> visited;
    while (!stack.empty()) {
      const uint32_t off = stack.back();
      stack.pop_back();
      if (off + 14 > size || !visited.insert(off).second) continue;
      const uint8_t* e = table.data() + off;
      const uint16_t left = Get16(e), right = Get16(e + 2);
      if (left == 0xFFFF && right == 0xFFFF) continue;  // padding
      const uint32_t start = Get32(e + 4), length = Get32(e + 8);
      const uint8_t attributes = e[12], name_length = e[13];
      if (off + 14 + name_length > size) continue;
      const std::string name(reinterpret_cast<const char*>(e + 14), name_length);
      if (left) stack.push_back(uint32_t(left) * 4);
      if (right) stack.push_back(uint32_t(right) * 4);
      if (name.empty()) continue;
      const std::string path = prefix.empty() ? name : prefix + "/" + name;
      if (attributes & 0x10) {
        Walk(partition, start, length, path, depth + 1, seen);
      } else {
        files_[Lower(path)] = Entry{partition + uint64_t(start) * 2048, length};
      }
    }
  }

#if defined(_WIN32)
  HANDLE file_ = INVALID_HANDLE_VALUE;
#else
  int fd_ = -1;
#endif
  std::map<std::string, Entry> files_;
};

// --- The work: from an image or a folder ----------------------------------------------------------------------------

struct Job {
  std::atomic<bool> running{false}, done{false}, ok{false}, cancel{false};
  std::atomic<uint64_t> bytes_done{0}, bytes_total{0};
  std::mutex mutex;
  std::string status;  // the file being written, or the error
  fs::path result;
};

void SetStatus(Job& job, std::string text) {
  std::lock_guard lock(job.mutex);
  job.status = std::move(text);
}

#if defined(_WIN32)
std::string Utf8(const std::wstring& text) {
  if (text.empty()) return {};
  const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr);
  std::string out(size_t(std::max(size, 0)), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), out.data(), size, nullptr, nullptr);
  return out;
}

std::wstring Wide(std::string_view text) {
  if (text.empty()) return {};
  const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
  std::wstring out(size_t(std::max(size, 0)), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), out.data(), size);
  return out;
}
#else
// paths are UTF-8 bytes on Linux: the list's as they are
std::string Wide(std::string_view text) { return std::string(text); }

// A game file in a folder the player chose, as it is on the disk: Linux's file systems tell "dlc" from "DLC" (the
// game's own, the SDK's, does not; nor Windows'): each name the list's, else the one there that differs only in case.
fs::path OnDisk(const fs::path& folder, const std::string& relative) {
  fs::path at = folder;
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
      if (Lower(entry.path().filename().string()) == Lower(part)) {
        found = entry.path();
        break;
      }
    }
    at = found.empty() ? at / part : found;
  }
  return at;
}
#endif

const char* WrongVersion() {
  return T("no es la versión que usa mk9-lauta (Mortal Kombat Komplete Edition de Xbox 360, la europea: En, Fr, De, "
           "Es, It, Pt).");
}

// mk9-lauta (2026-12-24, issue #35): the disc of another version (the American one), for the log a player can send: which
// program it is, and how much of what the game uses is there. The program here was made from the European disc's.
// (logs/mk9_install.log: on a phone the installer's log is that file already; on a PC there is no log yet)
void LogOtherVersion(Disc& disc, const std::vector<GameFile>& files, const fs::path& exe_folder) {
  size_t same = 0, missing = 0, other = 0;
  std::vector<std::string> lines;
  for (const GameFile& f : files) {
    const Disc::Entry* e = disc.Find(f.path);
    if (e && e->size == f.size) {
      ++same;
      continue;
    }
    ++(e ? other : missing);
    if (lines.size() < 80) lines.push_back(e ? fmt::format("{}: {} bytes, ours {}", f.path, e->size, f.size) : f.path + ": missing");
  }
  lines.insert(lines.begin(), fmt::format("another version of the game: of our {} files, {} are there with the same size, {} with another, {} are missing",
                                          files.size(), same, other, missing));
  const auto write = [&] {
    for (const std::string& line : lines) REXLOG_WARN("[installer] {}", line);
#if !defined(__ANDROID__)
    std::error_code ec;
    fs::create_directories(exe_folder / "logs", ec);
    std::ofstream out(exe_folder / "logs" / "mk9_install.log", std::ios::binary | std::ios::trunc);
    out << "MK9 by Lauta " MK9_LAUTA_VERSION "\n";
    for (const std::string& line : lines) out << line << '\n';
#endif
  };
  const Disc::Entry* program = disc.Find("default.xex");
  std::vector<uint8_t> xex(program && program->size >= 4096 && program->size <= (64u << 20) ? size_t(program->size) : 0);
  if (xex.empty() || !disc.Read(program->offset, xex.data(), xex.size())) return write();
  Sha256 sha;
  sha.Update(xex.data(), xex.size());
  std::string hash;
  for (const uint8_t byte : sha.Finish()) hash += fmt::format("{:02x}", byte);
  // the XEX's execution info (optional header 0x40006): the media, the version and the title
  const auto word = [&](size_t at) {
    return at + 4 <= xex.size() ? uint32_t(xex[at]) << 24 | uint32_t(xex[at + 1]) << 16 | uint32_t(xex[at + 2]) << 8 | xex[at + 3] : 0u;
  };
  std::string info = "no execution info";
  const uint32_t headers = std::min(word(20), 64u);
  for (uint32_t i = 0; i < headers; ++i) {
    if (word(24 + i * 8) != 0x00040006) continue;
    const size_t at = word(28 + i * 8);
    info = fmt::format("media {:08X}, version {:08X}, base version {:08X}, title {:08X}, disc {} of {}", word(at), word(at + 4), word(at + 8),
                       word(at + 12), at + 18 < xex.size() ? xex[at + 18] : 0, at + 19 < xex.size() ? xex[at + 19] : 0);
  }
  lines.insert(lines.begin() + 1, fmt::format("its default.xex: {} bytes, SHA-256 {}, {}", program->size, hash, info));
  write();
}

// The player's image, open, with every file of the list in it (`total`: their bytes). If not, the job's status says why.
bool OpenGame(Disc& disc, const fs::path& image, const std::vector<GameFile>& files, const fs::path& exe_folder, Job& job,
              uint64_t& total) {
  SetStatus(job, T("Leyendo la imagen..."));
  std::string error;
  if (!disc.Open(image, error)) {
    SetStatus(job, error);
    return false;
  }
  if (files.empty()) {
    SetStatus(job, T("Esta copia del juego no trae la lista de archivos."));
    return false;
  }
  // the right game: default.xex first, then every file the game uses
  total = 0;
  for (const GameFile& f : files) {
    const Disc::Entry* e = disc.Find(f.path);
    if (!e) {
      LogOtherVersion(disc, files, exe_folder);
      SetStatus(job, Tf("A la imagen le falta {}: {}", f.path, WrongVersion()));
      return false;
    }
    if (e->size != f.size) {
      LogOtherVersion(disc, files, exe_folder);
      SetStatus(job, Tf("En la imagen, {} tiene otro tamaño: {}", f.path, WrongVersion()));
      return false;
    }
    total += f.size;
  }
  return true;
}

// One file of the image's written to `target`, checked by its SHA-256 as it goes. If not (or the player cancelled), the
// job's status says why, and what is at `target` is not to be used.
bool CopyOut(Disc& disc, const GameFile& f, const fs::path& target, std::vector<uint8_t>& buffer, Job& job) {
  const Disc::Entry* e = disc.Find(f.path);
  std::error_code ec;
  fs::create_directories(target.parent_path(), ec);
#if defined(_WIN32)
  HANDLE out = CreateFileW(target.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (out == INVALID_HANDLE_VALUE) {
#else
  std::FILE* out = platform::OpenFile(target, "wb");
  if (!out) {
#endif
    SetStatus(job, Tf("No se pudo escribir {}.", f.path));
    return false;
  }
  Sha256 sha;
  uint64_t left = f.size, at = e->offset;
  bool fine = true;
  while (left > 0 && fine) {
    const size_t chunk = size_t(std::min<uint64_t>(left, buffer.size()));
    if (!disc.Read(at, buffer.data(), chunk)) {
      SetStatus(job, Tf("No se pudo leer {} de la imagen (¿está dañada?).", f.path));
      fine = false;
      break;
    }
    sha.Update(buffer.data(), chunk);
#if defined(_WIN32)
    DWORD wrote = 0;
    if (!WriteFile(out, buffer.data(), DWORD(chunk), &wrote, nullptr) || wrote != chunk) {
#else
    if (std::fwrite(buffer.data(), 1, chunk, out) != chunk) {
#endif
      SetStatus(job, Tf("No se pudo escribir {} (¿se llenó el disco?).", f.path));
      fine = false;
      break;
    }
    left -= chunk;
    at += chunk;
    job.bytes_done += chunk;
    if (job.cancel) break;
  }
#if defined(_WIN32)
  CloseHandle(out);
#else
  if (std::fclose(out) != 0 && fine) {  // what was still buffered is written at the close: a full disk shows here
    SetStatus(job, Tf("No se pudo escribir {} (¿se llenó el disco?).", f.path));
    fine = false;
  }
#endif
  if (fine && !job.cancel && sha.Finish() != f.sha256) {
    SetStatus(job, Tf("{} no coincide con el original: {}", f.path,
                      Lower(f.path) == "default.xex" ? WrongVersion() : T("la imagen está dañada.")));
    fine = false;
  }
  if (fine && job.cancel) SetStatus(job, T("Cancelado."));
  return fine && !job.cancel;
}

#if defined(__ANDROID__)
// mk9-lauta (2026-12-26): what was written is on the disk when this comes back, not on its way there: a phone that ran out
// of battery right after its install had the files' names and sizes, and nothing in them. (sync, not syncfs of the folder:
// Android shows an app's folder through a file system of its own, where syncfs flushes nothing: 0.0 ms, and the error of
// some file of another day.)
void OnTheDisk(Job& job) {
  SetStatus(job, T("Guardando los archivos..."));
  const auto start = std::chrono::steady_clock::now();
  sync();
  REXLOG_INFO("[installer] the files went to the disk in {} ms",
              std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
}
#endif

bool InstallFromDisc(const fs::path& image, const fs::path& exe_folder, Job& job) {
  Disc disc;
  const std::vector<GameFile> files = GameFiles();
  uint64_t total = 0;
  if (!OpenGame(disc, image, files, exe_folder, job, total)) return false;
  job.bytes_total = total;
  std::error_code ec;
  const fs::path partial = exe_folder / "game_root.partial";
  // mk9-lauta (2026-12-23): a cut install of ours, up to 7 GB, before the free space is measured (it was after: a try cut
  // near its end left no room for the next one, for ever)
  fs::remove_all(partial, ec);
#if defined(_WIN32)
  ULARGE_INTEGER free_bytes{};
  if (GetDiskFreeSpaceExW(exe_folder.c_str(), &free_bytes, nullptr, nullptr) &&
      free_bytes.QuadPart < total + (256ull << 20)) {
    SetStatus(job, Tf("No hay lugar: hacen falta {} GB libres en {}.", (total >> 30) + 1,
                      Utf8(exe_folder.root_name().wstring())));
    return false;
  }
#else
  std::error_code space_ec;
  const fs::space_info space = fs::space(exe_folder, space_ec);
  if (!space_ec && space.available < total + (256ull << 20)) {
    SetStatus(job, Tf("No hay lugar: hacen falta {} GB libres en {}.", (total >> 30) + 1, exe_folder.string()));
    return false;
  }
#endif
  fs::create_directories(partial, ec);
  if (ec) {
#if defined(_WIN32)
    SetStatus(job, Tf("No se puede escribir en {}: poné la carpeta del juego en otro lugar (por ejemplo Documentos).",
                      Utf8(exe_folder.wstring())));
#else
    SetStatus(job, Tf("No se puede escribir en {}: poné la carpeta del juego en otro lugar (por ejemplo en tu "
                      "carpeta personal).",
                      exe_folder.string()));
#endif
    return false;
  }
  // default.xex first: a wrong version stops before 7 GB are copied
  std::vector<const GameFile*> order;
  for (const GameFile& f : files) order.push_back(&f);
  std::stable_partition(order.begin(), order.end(), [](const GameFile* f) { return Lower(f->path) == "default.xex"; });
  std::vector<uint8_t> buffer(4 << 20);
  for (const GameFile* f : order) {
    if (job.cancel) {
      SetStatus(job, T("Cancelado."));
      fs::remove_all(partial, ec);
      return false;
    }
    SetStatus(job, f->path);
    if (!CopyOut(disc, *f, partial / fs::path(Wide(f->path)), buffer, job)) {
      if (job.cancel) SetStatus(job, T("Cancelado."));
      fs::remove_all(partial, ec);
      return false;
    }
  }
#if defined(__ANDROID__)
  OnTheDisk(job);
#endif
  // the finished folder takes game_root's place (an old one is kept aside, never deleted)
  const fs::path root = exe_folder / "game_root";
  if (fs::exists(root, ec)) {
#if defined(_WIN32)
    fs::rename(root, exe_folder / ("game_root.old-" + std::to_string(GetTickCount64())), ec);
#else
    fs::rename(root, exe_folder / ("game_root.old-" + std::to_string(std::time(nullptr))), ec);
#endif
  }
  fs::rename(partial, root, ec);
#if defined(_WIN32)
  // mk9-lauta (2026-12-26): Windows refuses while another program has the folder or one of its files open (an antivirus
  // over what was just written, an Explorer's window), and 7 GB were copied for nothing: tried until it is let go
  for (int tries = 0; ec && !job.cancel; ++tries) {
    if (tries == 8) {
      SetStatus(job, T("El juego ya está copiado, pero otro programa está usando la carpeta game_root.partial: cerralo "
                       "para terminar."));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    fs::rename(partial, root, ec);
  }
#endif
  if (ec) {
    SetStatus(job, T(job.cancel ? "Cancelado." : "No se pudo renombrar game_root.partial a game_root."));
    return false;
  }
  job.result = root;
  return true;
}

#if defined(__ANDROID__)
// --- The repair of the game a phone has (mk9_installer.h) ----------------------------------------------------------

struct Repairing {
  fs::path root;                   // the game's folder; empty: the installer installs
  std::vector<std::string> wrong;  // its files that are missing or damaged, as far as is known
  bool asked = false;              // the player asked for it, and named none
  bool looked = false;             // every file was looked at inside
  std::atomic<bool> copying{false};
  bool copied = false;             // something was
  bool anyway = false;             // to play with what there is
};

// Whether the file there is the disc's (or, of the two that Kratos' port changes, the one it makes), byte for byte.
bool Right(const fs::path& root, const GameFile& f, std::vector<uint8_t>& buffer, Job& job) {
  const fs::path path = OnDisk(root, f.path);
  std::error_code ec;
  const uint64_t size = fs::file_size(path, ec);
  if (ec) return false;
  if (size != f.size) return kratos::PortsFile(root, f.path);
  std::FILE* in = platform::OpenFile(path, "rb");
  if (!in) return false;
  Sha256 sha;
  uint64_t read = 0;
  while (!job.cancel) {
    const size_t got = std::fread(buffer.data(), 1, buffer.size(), in);
    if (got == 0) break;
    sha.Update(buffer.data(), got);
    read += got;
    job.bytes_done += got;
  }
  std::fclose(in);
  return read == size && sha.Finish() == f.sha256;
}

// Every file of the game's looked at inside. False: the player stopped it.
bool LookAtGame(Repairing& repair, Job& job) {
  const std::vector<GameFile> files = GameFiles();
  uint64_t total = 0, done = 0;
  for (const GameFile& f : files) total += f.size;
  job.bytes_done = 0;
  job.bytes_total = total;
  std::vector<uint8_t> buffer(4 << 20);
  std::vector<std::string> wrong;
  const uint64_t started = SDL_GetTicks();
  for (const GameFile& f : files) {
    SetStatus(job, f.path);
    const bool right = Right(repair.root, f, buffer, job);
    if (job.cancel) {
      SetStatus(job, T("Cancelado."));
      return false;
    }
    if (!right) {
      REXLOG_WARN("[installer] {}: missing or damaged", f.path);
      wrong.push_back(f.path);
    }
    done += f.size;
    job.bytes_done = done;
  }
  REXLOG_INFO("[installer] {} files looked at in {} s: {} missing or damaged", files.size(), (SDL_GetTicks() - started) / 1000,
              wrong.size());
  SetStatus(job, {});
  repair.wrong = std::move(wrong);
  repair.looked = true;
  return true;
}

bool RepairFromDisc(const fs::path& image, Repairing& repair, Job& job) {
  Disc disc;
  const std::vector<GameFile> files = GameFiles();
  uint64_t total = 0;
  if (!OpenGame(disc, image, files, platform::ExeDir(), job, total)) return false;
  if (!repair.looked && !LookAtGame(repair, job)) return false;
  // the two that Kratos' port changes go together: with one of them the disc's again, the other is of no use
  const auto wrong = [&](std::string_view path) { return std::find(repair.wrong.begin(), repair.wrong.end(), path) != repair.wrong.end(); };
  for (const auto& [one, other] : {std::pair("Config/Coalesced.ini", "Xbox360TOC.txt"), std::pair("Xbox360TOC.txt", "Config/Coalesced.ini")}) {
    if (wrong(one) && !wrong(other)) repair.wrong.push_back(other);
  }
  total = 0;
  for (const GameFile& f : files) total += wrong(f.path) ? f.size : 0;
  std::error_code ec;
  if (const fs::space_info space = fs::space(repair.root, ec); !ec && space.available < total + (64ull << 20)) {
    SetStatus(job, Tf("No hay lugar: hacen falta {} GB libres en {}.", (total >> 30) + 1, repair.root.string()));
    return false;
  }
  job.bytes_done = 0;
  job.bytes_total = total;
  repair.copying = true;
  std::vector<uint8_t> buffer(4 << 20);
  for (const GameFile& f : files) {
    if (!wrong(f.path)) continue;
    SetStatus(job, f.path);
    const fs::path target = OnDisk(repair.root, f.path);
    const fs::path partial = fs::path(target).concat(".partial");
    if (!CopyOut(disc, f, partial, buffer, job)) {
      fs::remove(partial, ec);
      repair.copying = false;
      return false;
    }
    fs::rename(partial, target, ec);
    if (ec) {
      SetStatus(job, Tf("No se pudo escribir {}.", f.path));
      repair.copying = false;
      return false;
    }
    REXLOG_INFO("[installer] {}: copied again", f.path);
    repair.copied = true;
    std::erase(repair.wrong, f.path);
  }
  OnTheDisk(job);
  return true;
}

// What is missing or damaged, for the page.
std::string WrongText(const std::vector<std::string>& wrong) {
  if (wrong.empty()) return {};
  std::string names;
  for (size_t i = 0; i < wrong.size() && i < 3; ++i) names += (i ? ", " : "") + wrong[i];
  if (wrong.size() > 3) names += ", …";
  return wrong.size() == 1 ? Tf("Un archivo del juego falta o está dañado: {}.", names)
                           : Tf("{} archivos del juego faltan o están dañados: {}.", wrong.size(), names);
}
#endif

// The player's mk9.toml: game_data_root set to this folder (the line replaced, or added). With none yet, the template
// first, which the SDK would write later (mk9_app.h DefaultConfigFile) but not over this one.
void KeepGameRoot(const fs::path& exe_folder, const fs::path& root) {
  const fs::path config = exe_folder / "mk9.toml";
  std::vector<std::string> lines;
  const auto read = [&](std::istream&& in) {
    for (std::string line; std::getline(in, line);) {
      if (!line.empty() && line.back() == '\r') line.pop_back();
      lines.push_back(line);
    }
  };
  if (std::error_code ec; fs::exists(config, ec)) {
    read(std::ifstream(config, std::ios::binary));
#if defined(MK9_BUILTIN_CONFIG)
  } else {
    read(std::istringstream(kMk9PlayerConfig));
#endif
  }
  std::string value;
#if defined(_WIN32)
  for (char c : Utf8(root.wstring())) {
#else
  for (char c : root.string()) {
#endif
    if (c == '\\' || c == '"') value.push_back('\\');
    value.push_back(c);
  }
  const std::string entry = "game_data_root = \"" + value + "\"";
  bool replaced = false;
  for (std::string& line : lines) {
    if (line.rfind("game_data_root", 0) == 0) {
      line = entry;
      replaced = true;
    }
  }
  if (!replaced) lines.push_back(entry);
  std::ofstream out(config, std::ios::binary | std::ios::trunc);
  for (const std::string& line : lines) out << line << "\r\n";
}

bool InstallFromFolder(const fs::path& folder, const fs::path& exe_folder, Job& job) {
  SetStatus(job, T("Revisando la carpeta..."));
  const std::vector<GameFile> files = GameFiles();
  std::error_code ec;
  std::vector<std::string> problems;
  uint64_t total = 0;
  for (const GameFile& f : files) total += f.size;
  job.bytes_total = total;
  for (const GameFile& f : files) {
#if defined(_WIN32)
    const fs::path path = folder / fs::path(Wide(f.path));
#else
    const fs::path path = OnDisk(folder, f.path);
#endif
    uint64_t size = fs::file_size(path, ec);
    if (!ec && size != f.size && (f.path == "Config/Coalesced.ini" || f.path == "Xbox360TOC.txt")) {
      // mk9-lauta (2026-12-24): a folder this game made, with Kratos in it (nearly every one): he changes these two and
      // keeps the disc's (mk9_kratos.h). It was turned away; the start's own check knows his (kratos::PatchedSize)
      std::error_code none;
      const uint64_t kept = fs::file_size(folder / "kratos_backup" / fs::path(f.path).filename(), none);
      if (!none) size = kept;
    }
    if (ec) {
      problems.push_back(Tf("{}: falta", f.path));
    } else if (size != f.size) {
      problems.push_back(Tf("{}: otro tamaño", f.path));
    } else if (Lower(f.path) == "default.xex") {
      // the right version: default.xex's hash
      std::ifstream in(path, std::ios::binary);
      Sha256 sha;
      std::vector<char> buffer(1 << 20);
      while (in) {
        in.read(buffer.data(), std::streamsize(buffer.size()));
        if (in.gcount() > 0) sha.Update(buffer.data(), size_t(in.gcount()));
      }
      if (sha.Finish() != f.sha256) {
        SetStatus(job, Tf("El default.xex de esa carpeta {}", WrongVersion()));
        return false;
      }
    }
    job.bytes_done += f.size;
    if (job.cancel) {
      SetStatus(job, T("Cancelado."));
      return false;
    }
  }
  if (!problems.empty()) {
    std::string text = Tf("{} archivo(s) del juego faltan o están incompletos en esa carpeta ({}{}). Elegí la "
                          "carpeta donde está default.xex, o la ISO.",
                          problems.size(), problems.front(), problems.size() > 1 ? ", ..." : "");
    SetStatus(job, text);
    return false;
  }
  KeepGameRoot(exe_folder, folder);
  job.result = folder;
  return true;
}

// --- The window ---------------------------------------------------------------------------------------------------

#if defined(_WIN32)
enum : int { kIdIso = 101, kIdFolder = 102, kIdQuit = 103, kTimer = 1 };

struct Window {
  HWND hwnd = nullptr, title = nullptr, body = nullptr, iso = nullptr, folder = nullptr, quit = nullptr,
       bar = nullptr, status = nullptr;
  HFONT font = nullptr, title_font = nullptr;
  UINT dpi = 96;
  fs::path exe_folder;
  Job job;
  std::thread worker;
  fs::path chosen;
  ULONGLONG closing_at = 0;
  bool auto_started = false;
};
Window* g_window = nullptr;

int Scale(int value) { return MulDiv(value, int(g_window->dpi), 96); }

void SetText(HWND control, const std::string& text) {
  SetWindowTextW(control, Wide(text).c_str());
  // (issue #24: screen readers announce the new text, the progress line's above all)
  NotifyWinEvent(EVENT_OBJECT_NAMECHANGE, control, OBJID_CLIENT, CHILDID_SELF);
}

void Start(bool image, const fs::path& path) {
  Window& w = *g_window;
  if (w.job.running) return;
  if (w.worker.joinable()) w.worker.join();
  w.job.done = false;
  w.job.ok = false;
  w.job.cancel = false;
  w.job.bytes_done = 0;
  w.job.bytes_total = 0;
  w.job.running = true;
  EnableWindow(w.iso, FALSE);
  EnableWindow(w.folder, FALSE);
  SetText(w.quit, T("Cancelar"));
  SetFocus(w.quit);
  ShowWindow(w.bar, SW_SHOW);
  SendMessageW(w.bar, PBM_SETPOS, 0, 0);
  REXLOG_INFO("[installer] from {}", Utf8(path.wstring()));
  w.worker = std::thread([image, path] {
    Window& w = *g_window;
    const bool ok = image ? InstallFromDisc(path, w.exe_folder, w.job) : InstallFromFolder(path, w.exe_folder, w.job);
    w.job.ok = ok;
    w.job.running = false;
    w.job.done = true;
  });
}

fs::path Pick(HWND owner, bool folder) {
  fs::path result;
  IFileOpenDialog* dialog = nullptr;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return result;
  DWORD options = 0;
  dialog->GetOptions(&options);
  dialog->SetOptions(options | FOS_FORCEFILESYSTEM | (folder ? FOS_PICKFOLDERS : 0));
  if (folder) {
    dialog->SetTitle(Wide(T("Elegí la carpeta del juego (la que tiene default.xex)")).c_str());
  } else {
    const std::wstring iso = Wide(T("Imagen de disco de Xbox 360 (*.iso)")), all = Wide(T("Todos los archivos"));
    const COMDLG_FILTERSPEC types[] = {{iso.c_str(), L"*.iso"}, {all.c_str(), L"*.*"}};
    dialog->SetFileTypes(2, types);
    dialog->SetTitle(Wide(T("Elegí la ISO del juego")).c_str());
  }
  if (SUCCEEDED(dialog->Show(owner))) {
    IShellItem* item = nullptr;
    if (SUCCEEDED(dialog->GetResult(&item))) {
      PWSTR path = nullptr;
      if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
        result = path;
        CoTaskMemFree(path);
      }
      item->Release();
    }
  }
  dialog->Release();
  return result;
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
  Window& w = *g_window;
  switch (msg) {
    case WM_COMMAND:
      switch (LOWORD(wparam)) {
        case kIdIso:
          if (fs::path p = Pick(hwnd, false); !p.empty()) Start(true, p);
          return 0;
        case kIdFolder:
          if (fs::path p = Pick(hwnd, true); !p.empty()) Start(false, p);
          return 0;
        case kIdQuit:
          if (w.job.running) {
            w.job.cancel = true;
          } else {
            DestroyWindow(hwnd);
          }
          return 0;
        default:
          break;
      }
      break;
    case WM_TIMER: {
      if (!w.auto_started) {
        w.auto_started = true;
        if (const fs::path path = GivenCopy(); !path.empty()) {
          std::error_code ec;
          Start(!fs::is_directory(path, ec), path);
        }
      }
      if (w.closing_at && GetTickCount64() >= w.closing_at) {
        DestroyWindow(hwnd);
        return 0;
      }
      const uint64_t total = w.job.bytes_total, done = w.job.bytes_done;
      std::string status;
      {
        std::lock_guard lock(w.job.mutex);
        status = w.job.status;
      }
      if (w.job.running) {
        const int permille = total ? int(done * 1000 / total) : 0;
        SendMessageW(w.bar, PBM_SETPOS, WPARAM(permille), 0);
        SetText(w.status,
                total ? status + Tf("  ({} %, {} de {} MB)", permille / 10, done >> 20, total >> 20) : status);
      } else if (w.job.done) {
        w.job.done = false;
        if (w.worker.joinable()) w.worker.join();
        if (w.job.ok) {
          SendMessageW(w.bar, PBM_SETPOS, 1000, 0);
          SetText(w.status, T("¡Listo! Arrancando el juego..."));
          REXLOG_INFO("[installer] done: {}", Utf8(w.job.result.wstring()));
          w.chosen = w.job.result;
          w.closing_at = GetTickCount64() + 900;
        } else {
          SetText(w.status, status);
          REXLOG_WARN("[installer] {}", status);
          EnableWindow(w.iso, TRUE);
          EnableWindow(w.folder, TRUE);
          SetText(w.quit, T("Salir"));
          SetFocus(w.iso);
        }
      }
      return 0;
    }
    case WM_CTLCOLORSTATIC: {
      HDC dc = reinterpret_cast<HDC>(wparam);
      SetBkMode(dc, TRANSPARENT);
      if (reinterpret_cast<HWND>(lparam) == w.title) SetTextColor(dc, RGB(150, 20, 20));
      return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
    }
    case WM_CLOSE:
      if (w.job.running) {
        w.job.cancel = true;
        return 0;
      }
      DestroyWindow(hwnd);
      return 0;
    case WM_DESTROY:
      KillTimer(hwnd, kTimer);
      PostQuitMessage(0);
      return 0;
    default:
      break;
  }
  return DefWindowProcW(hwnd, msg, wparam, lparam);
}

void RunWindow() {
  Window& w = *g_window;
  SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
  InitCommonControlsEx(&controls);
  HINSTANCE instance = GetModuleHandleW(nullptr);
  WNDCLASSEXW wc{sizeof(wc)};
  wc.lpfnWndProc = WindowProc;
  wc.hInstance = instance;
  wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));  // IDC_ARROW (this build has no UNICODE)
  wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
  wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
  wc.lpszClassName = L"mk9LautaInstaller";
  RegisterClassExW(&wc);
  w.dpi = GetDpiForSystem();
  const int width = Scale(620), height = Scale(330);
  RECT area{0, 0, width, height};
  AdjustWindowRectExForDpi(&area, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE, 0, w.dpi);
  const int ww = area.right - area.left, wh = area.bottom - area.top;
  w.hwnd = CreateWindowExW(0, wc.lpszClassName, Wide(T("mk9-lauta - Instalación")).c_str(),
                           WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                           (GetSystemMetrics(SM_CXSCREEN) - ww) / 2, (GetSystemMetrics(SM_CYSCREEN) - wh) / 2, ww, wh,
                           nullptr, nullptr, instance, nullptr);
  NONCLIENTMETRICSW metrics{sizeof(metrics)};
  SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, w.dpi);
  metrics.lfMessageFont.lfHeight = -MulDiv(10, int(w.dpi), 72);
  w.font = CreateFontIndirectW(&metrics.lfMessageFont);
  LOGFONTW title = metrics.lfMessageFont;
  title.lfHeight = -MulDiv(16, int(w.dpi), 72);
  title.lfWeight = FW_BOLD;
  w.title_font = CreateFontIndirectW(&title);
  auto make = [&](const wchar_t* cls, const std::string& text, DWORD style, int x, int y, int cw, int ch, int id) {
    HWND control = CreateWindowExW(0, cls, Wide(text).c_str(), WS_CHILD | WS_VISIBLE | style, Scale(x), Scale(y),
                                   Scale(cw), Scale(ch), w.hwnd, reinterpret_cast<HMENU>(intptr_t(id)), instance,
                                   nullptr);
    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(w.font), TRUE);
    return control;
  };
  w.title = make(L"STATIC", "mk9-lauta", 0, 24, 18, 572, 34, 0);
  SendMessageW(w.title, WM_SETFONT, reinterpret_cast<WPARAM>(w.title_font), TRUE);
  w.body = make(L"STATIC",
                T("Para jugar hace falta tu copia de Mortal Kombat Komplete Edition de Xbox 360. Elegí la imagen .iso "
                  "del disco, o la carpeta donde ya la tenés extraída (la que tiene default.xex). Se revisa que sea la "
                  "versión correcta y se prepara una sola vez: desde la ISO se copian ~7 GB al lado del juego."),
                0, 24, 60, 572, 92, 0);
  w.iso = make(L"BUTTON", T("Elegir la ISO..."), BS_PUSHBUTTON | WS_TABSTOP, 24, 164, 200, 36, kIdIso);
  w.folder = make(L"BUTTON", T("Elegir una carpeta..."), BS_PUSHBUTTON | WS_TABSTOP, 236, 164, 200, 36, kIdFolder);
  w.quit = make(L"BUTTON", T("Salir"), BS_PUSHBUTTON | WS_TABSTOP, 476, 164, 120, 36, kIdQuit);
  w.bar = make(PROGRESS_CLASSW, "", 0, 24, 222, 572, 22, 0);
  SendMessageW(w.bar, PBM_SETRANGE32, 0, 1000);
  ShowWindow(w.bar, SW_HIDE);
  w.status = make(L"STATIC", "", SS_LEFT, 24, 252, 572, 60, 0);
  ShowWindow(w.hwnd, SW_SHOW);
  SetForegroundWindow(w.hwnd);
  // mk9-lauta (2026-12-11, issue #24): the keyboard reaches the buttons (Tab, Enter, Space; a screen reader names them)
  SetFocus(w.iso);
  SetTimer(w.hwnd, kTimer, 100, nullptr);
  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    if (!IsDialogMessageW(w.hwnd, &msg)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
  }
  if (w.worker.joinable()) {
    w.job.cancel = true;
    w.worker.join();
  }
  DeleteObject(w.font);
  DeleteObject(w.title_font);
  CoUninitialize();
}
#else  // Linux

// mk9-lauta (2026-11-13): Linux: a small window of the game's (mk9_small_window.h: SDL's, drawn with Dear ImGui and the
// screens' Barlow fonts); the same words, buttons, bar and steps as Windows' window. The ISO or the folder may also be
// dropped on the window: a desktop with neither the XDG portal nor zenity has no file dialog.

struct Window {
  fs::path exe_folder;
  Job job;
  std::thread worker;
  fs::path chosen;
  uint64_t closing_at = 0;  // SDL_GetTicks' ms
  bool auto_started = false;
  bool quit = false;
  bool show_bar = false;
  float progress = 0.0f;
  std::string status;  // the status line
  std::atomic<bool> dialog_open{false};
  std::mutex picked_mutex;
  std::optional<std::pair<bool, fs::path>> picked;  // a dialog's answer (an image?, its path), for the loop
  bool dialog_failed = false;                       // picked_mutex
#if defined(__ANDROID__)
  ui::Installing phone;       // what its page shows (ui/start_screens.h)
  bool ask_first = false;     // the game cannot run on it: said before anything is copied, until the player goes on
  uint64_t measured_at = 0;   // the free space, SDL_GetTicks' ms
  Repairing repair;
#endif
};
Window* g_window = nullptr;

void Start(bool image, const fs::path& path) {
  Window& w = *g_window;
  if (w.job.running) return;
  if (w.worker.joinable()) w.worker.join();
  w.job.done = false;
  w.job.ok = false;
  w.job.cancel = false;
  w.job.bytes_done = 0;
  w.job.bytes_total = 0;
  w.job.running = true;
  w.show_bar = true;
  w.progress = 0.0f;
  REXLOG_INFO("[installer] from {}", path.empty() ? std::string("nothing: a look at the game's files") : path.string());
  w.worker = std::thread([image, path] {
    Window& w = *g_window;
#if defined(__ANDROID__)
    // mk9-lauta (2026-12-23): it takes minutes: the copy goes on with the game out of the screen (mk9_background.h)
    const bool repair = !w.repair.root.empty();
    background::Work work(repair ? T("Reparando el juego") : T("Instalando el juego"), [&w] {
      const uint64_t total = w.job.bytes_total, done = w.job.bytes_done;
      return total ? Tf("{} % ({} de {} MB)", done * 100 / total, done / 1000000, total / 1000000)  // as its page
                   : std::string(T("Revisando los archivos..."));
    });
#endif
#if defined(__ANDROID__)
    // (a repair with no image given: only a look at the files, fine when nothing is wrong)
    const bool ok = repair && path.empty() ? LookAtGame(w.repair, w.job) && w.repair.wrong.empty()
                    : repair               ? RepairFromDisc(path, w.repair, w.job)
                    : image                ? InstallFromDisc(path, w.exe_folder, w.job)
                                           : InstallFromFolder(path, w.exe_folder, w.job);
    if (ok && repair) w.job.result = w.repair.root;
#else
    const bool ok = image ? InstallFromDisc(path, w.exe_folder, w.job) : InstallFromFolder(path, w.exe_folder, w.job);
#endif
#if defined(__ANDROID__)
    if (ok) {
      background::Tell(repair ? T("El juego ya está reparado") : T("El juego ya está instalado"), T("Tocá para jugar."));
    } else if (repair && path.empty() && !w.job.cancel) {
      background::Tell(T("El juego tiene archivos dañados"), T("Tocá para repararlo."));
    } else if (!w.job.cancel) {
      std::lock_guard lock(w.job.mutex);
      background::Tell(T("La instalación se cortó"), w.job.status);
    }
#endif
    w.job.ok = ok;
    w.job.running = false;
    w.job.done = true;
  });
}

// SDL's dialog's answer (on whatever thread SDL gives it: zenity's is a thread of its own).
void SDLCALL Picked(void* image, const char* const* files, int) {
  Window& w = *g_window;
  std::lock_guard lock(w.picked_mutex);
  w.dialog_open = false;
  if (!files) {
    REXLOG_WARN("[installer] the file dialog did not open: {}", SDL_GetError());
    w.dialog_failed = true;
    return;
  }
  if (files[0]) w.picked = std::make_pair(image != nullptr, fs::path(files[0]));
}

void Pick(bool folder) {
  Window& w = *g_window;
  if (w.dialog_open.exchange(true)) return;
  // (the texts T gives are the table's own: they outlive the dialog, which reads them later)
  static const SDL_DialogFileFilter kTypes[] = {{T("Imagen de disco de Xbox 360 (*.iso)"), "iso;ISO"},
                                                {T("Todos los archivos"), "*"}};
  const SDL_PropertiesID props = SDL_CreateProperties();
  SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_WINDOW_POINTER, small_window::Current());
  if (folder) {
    SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_TITLE_STRING,
                          T("Elegí la carpeta del juego (la que tiene default.xex)"));
  } else {
    SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_TITLE_STRING, T("Elegí la ISO del juego"));
#if !defined(__ANDROID__)  // Android filters by MIME type, and an .iso has none it knows: every file is offered
    SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_FILTERS_POINTER, const_cast<SDL_DialogFileFilter*>(kTypes));
    SDL_SetNumberProperty(props, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, 2);
#endif
  }
  SDL_ShowFileDialogWithProperties(folder ? SDL_FILEDIALOG_OPENFOLDER : SDL_FILEDIALOG_OPENFILE, Picked,
                                   folder ? nullptr : reinterpret_cast<void*>(1), props);
  SDL_DestroyProperties(props);
}

#if defined(__ANDROID__)
// mk9-lauta (2026-12-23): the game's log starts after the installer: until then its lines were in Android's own alone,
// which no player can send. A file for them, which "MK9 logs" shares as the game's.
class OwnLog {
 public:
  explicit OwnLog(const fs::path& exe_folder) {
    std::error_code ec;
    fs::create_directories(exe_folder / "logs", ec);
    try {
      sink_ = std::make_shared<spdlog::sinks::basic_file_sink_mt>((exe_folder / "logs" / "mk9_install.log").string(), true);
    } catch (const spdlog::spdlog_ex& e) {
      REXLOG_WARN("[installer] no log file: {}", e.what());
      return;
    }
    sink_->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] %v");
    rex::AddSink(sink_);
    if (const auto logger = rex::GetLogger()) logger->flush_on(spdlog::level::info);  // (the game's log makes its own)
  }
  ~OwnLog() {
    if (sink_) rex::RemoveSink(sink_);
  }

 private:
  spdlog::sink_ptr sink_;
};

// mk9-lauta (2026-12-23): a phone's page, in the menus' style: the phone looked at first (its GPU, its memory, its free
// space), then the steps, or how far the copy went.
void LookAtPhone() {
  Window& w = *g_window;
  // a copy cut before (Android ended the game while it was in the background): its room first
  std::error_code ec;
  if (const fs::path partial = w.exe_folder / "game_root.partial"; fs::exists(partial, ec)) {
    REXLOG_INFO("[installer] an earlier copy was cut: its files are removed");
    fs::remove_all(partial, ec);
  }
  const hardware::Info info = hardware::Detect(false);
  w.phone.gpu = info.gpu;
  w.phone.gpu_cannot = info.cannot_draw;
  w.ask_first = info.cannot_draw && w.repair.root.empty();
  w.phone.memory = info.ram;
  for (const GameFile& f : GameFiles()) {
    const auto& wrong = w.repair.wrong;
    if (w.repair.root.empty() || std::find(wrong.begin(), wrong.end(), f.path) != wrong.end()) w.phone.needed += f.size;
  }
  w.phone.needed += w.repair.root.empty() ? 256ull << 20 : 64ull << 20;
  std::error_code space_ec;
  const fs::space_info space = fs::space(w.exe_folder, space_ec);
  hardware::LogPhone();
  REXLOG_INFO("[installer] {}, Vulkan {}.{}{}, {} MB of memory, {} MB free{}", info.gpu.empty() ? "no Vulkan GPU" : info.gpu,
              info.vulkan_api >> 22, (info.vulkan_api >> 12) & 0x3FF,
              info.cannot_draw ? " (the renderer cannot draw with it)" : "", info.ram >> 20,
              space_ec ? 0 : space.available >> 20, space_ec ? " (" + space_ec.message() + ")" : std::string());
}

void DrawPhone(const small_window::Look& look) {
  Window& w = *g_window;
  ui::Installing& s = w.phone;
  if (const uint64_t now = SDL_GetTicks(); !w.job.running && (!w.measured_at || now - w.measured_at >= 1000)) {
    w.measured_at = now;
    std::error_code ec;
    const fs::space_info space = fs::space(w.exe_folder, ec);
    s.free_known = !ec;
    s.free = ec ? 0 : uint64_t(space.available);
  }
  s.running = w.job.running;
  s.finished = w.closing_at != 0;
  if (!w.repair.root.empty()) {
    using Repair = ui::Installing::Repair;
    s.repair = s.finished   ? (w.repair.copied ? Repair::kCopies : Repair::kLooks)
               : !s.running ? Repair::kAsks
                            : (w.repair.copying ? Repair::kCopies : Repair::kLooks);
    if (!s.running) s.wrong = WrongText(w.repair.wrong);
  }
  s.done = w.job.bytes_done;
  s.total = w.job.bytes_total;
  if (s.running) {
    std::lock_guard lock(w.job.mutex);
    s.status = w.job.status;
  } else {
    s.status = w.status;
  }
  switch (ui::DrawInstalling(s, w.ask_first, {look.scale, ImVec4(look.cut_left, look.cut_top, look.cut_right, look.cut_bottom)})) {
    case ui::InstallPress::kNone: break;
    case ui::InstallPress::kChoose:
      w.status.clear();
      Pick(false);
      break;
    case ui::InstallPress::kLeave:
      REXLOG_INFO("[installer] closed by the player");
      w.quit = true;
      break;
    case ui::InstallPress::kCancel: w.job.cancel = true; break;
    case ui::InstallPress::kAnyway:
      if (!w.repair.root.empty()) {
        REXLOG_INFO("[installer] to be played with the files there are");
        w.repair.anyway = w.quit = true;
        break;
      }
      REXLOG_INFO("[installer] to be installed anyway");
      w.ask_first = false;
      break;
  }
}
#endif

// What Windows' timer does (every frame here), then the window's contents. False: the window closes.
bool Frame(const small_window::Look& look) {
  Window& w = *g_window;
  if (!w.auto_started) {
    w.auto_started = true;
    if (const fs::path path = GivenCopy(); !path.empty()) {
      std::error_code ec;
      Start(!fs::is_directory(path, ec), path);
    }
#if defined(__ANDROID__)
    // mk9-lauta (2026-12-25): the player's choice in a picker that Android ended the game behind (GameActivity.java)
    else if (const std::string picked = platform::PickedBefore(); !picked.empty()) {
      Start(true, picked);
    } else if (w.repair.asked) {
      Start(true, {});  // (no image: the look at the files)
    }
#endif
  }
  if (w.quit || (w.closing_at && SDL_GetTicks() >= w.closing_at)) return false;
  {
    std::lock_guard lock(w.picked_mutex);
    if (w.picked && !w.job.running && !w.closing_at) Start(w.picked->first, w.picked->second);
    w.picked.reset();
    if (w.dialog_failed) {
      w.dialog_failed = false;
#if defined(__ANDROID__)
      w.status = T("Android no pudo abrir su selector de archivos. Instalá un administrador de archivos (por ejemplo, "
                   "Files de Google) y volvé a probar.");
#else
      w.status = T("No se pudo abrir el selector de archivos de tu escritorio: arrastrá la ISO o la carpeta a "
                   "esta ventana.");
#endif
    }
  }
  const uint64_t total = w.job.bytes_total, done = w.job.bytes_done;
  std::string status;
  {
    std::lock_guard lock(w.job.mutex);
    status = w.job.status;
  }
  if (w.job.running) {
    const int permille = total ? int(done * 1000 / total) : 0;
    w.progress = float(permille) / 1000.0f;
    w.status = total ? status + Tf("  ({} %, {} de {} MB)", permille / 10, done >> 20, total >> 20) : status;
  } else if (w.job.done) {
    w.job.done = false;
    if (w.worker.joinable()) w.worker.join();
    if (w.job.ok) {
      w.progress = 1.0f;
      w.status = T("¡Listo! Arrancando el juego...");
      REXLOG_INFO("[installer] done: {}", w.job.result.string());
      w.chosen = w.job.result;
      w.closing_at = SDL_GetTicks() + 900;
#if defined(__ANDROID__)
      if (!w.repair.root.empty()) w.closing_at += 1600;  // (it says that all is well)
#endif
    } else {
      w.status = status;
      if (!status.empty()) REXLOG_WARN("[installer] {}", status);
#if defined(__ANDROID__)
      // a look the player asked for and stopped, with nothing found: there is nothing to repair here
      if (!w.repair.root.empty() && w.repair.wrong.empty() && w.job.cancel) w.quit = true;
#endif
    }
  }

#if defined(__ANDROID__)
  DrawPhone(look);
  return true;
#else
  const float s = look.scale;
  ImGui::PushFont(look.title, 34.0f * s);
  ImGui::TextColored(ImVec4(0.95f, 0.72f, 0.25f, 1.0f), "mk9-lauta");
  ImGui::PopFont();
  ImGui::Spacing();
  ImGui::TextWrapped(
      "%s", T("Para jugar hace falta tu copia de Mortal Kombat Komplete Edition de Xbox 360. Elegí la imagen .iso del "
              "disco, o la carpeta donde ya la tenés extraída (la que tiene default.xex). Se revisa que sea la versión "
              "correcta y se prepara una sola vez: desde la ISO se copian ~7 GB al lado del juego. También podés "
              "arrastrar la ISO o la carpeta a esta ventana."));
  ImGui::Spacing();
  ImGui::Spacing();
  const bool busy = w.job.running || w.closing_at;
  const ImVec2 button(200.0f * s, 36.0f * s);
  ImGui::BeginDisabled(busy);
  if (ImGui::Button(T("Elegir la ISO..."), button)) Pick(false);
  ImGui::SameLine();
  if (ImGui::Button(T("Elegir una carpeta..."), button)) Pick(true);
  ImGui::EndDisabled();
  ImGui::SameLine(ImGui::GetWindowWidth() - 120.0f * s - ImGui::GetStyle().WindowPadding.x);
  ImGui::BeginDisabled(w.closing_at != 0);
  if (ImGui::Button(w.job.running ? T("Cancelar") : T("Salir"), ImVec2(120.0f * s, 36.0f * s))) {
    if (w.job.running) {
      w.job.cancel = true;
    } else {
      w.quit = true;
    }
  }
  ImGui::EndDisabled();
  ImGui::Spacing();
  if (w.show_bar) ImGui::ProgressBar(w.progress, ImVec2(-1.0f, 22.0f * s), "");
  ImGui::TextWrapped("%s", w.status.c_str());
  return true;
#endif
}

void RunWindow() {
  Window& w = *g_window;
#if defined(__ANDROID__)
  LookAtPhone();
#endif
  const bool opened = small_window::Run(
      T("mk9-lauta - Instalación"), 620, 330, Frame,
      [&w] {
        // the X: a job running is cancelled (the window stays, as on Windows); else it closes
        if (w.job.running) {
          w.job.cancel = true;
          return false;
        }
        return !w.closing_at;
      },
      [&w](const fs::path& path) {
        if (w.job.running || w.closing_at) return;
        std::error_code ec;
        Start(!fs::is_directory(path, ec), path);
      });
  if (!opened) {
    const std::string why = SDL_GetError();
    std::fprintf(stderr, "%s",
                 Tf("mk9: no se encontraron los archivos del juego y no se puede abrir la ventana del instalador "
                    "({}).\n     Abrí el juego desde tu escritorio, o poné la carpeta game_root al lado del "
                    "programa.\n",
                    why)
                     .c_str());
    // a message box needs no renderer: the player sees what to do, not a game that ends with nothing said
    rex::ShowSimpleMessageBox(
        rex::SimpleMessageBoxType::Error,
        Tf("No se encontraron los archivos del juego y no se pudo abrir la ventana del instalador ({}).\n\nPoné "
           "la carpeta game_root de tu copia del juego (Xbox 360, Komplete Edition) al lado del programa mk9, o "
           "arrancá el juego con la variable MK9_INSTALL_FROM apuntando a tu .iso o a la carpeta que tiene "
           "default.xex.",
           why));
  }
  if (w.worker.joinable()) {
    w.job.cancel = true;
    w.worker.join();
  }
}
#endif

}  // namespace

#if defined(__ANDROID__)
Repaired Repair(const fs::path& game_root, std::vector<std::string> wrong) {
  Window window;
  window.exe_folder = platform::ExeDir();
  window.repair.root = game_root;
  window.repair.asked = wrong.empty();
  window.repair.wrong = std::move(wrong);
  const bool asked = window.repair.asked;
  g_window = &window;
  REXLOG_INFO("[installer] the repair opens: {}", asked ? "asked for by the player" : "files are missing or incomplete");
  RunWindow();
  g_window = nullptr;
  if (window.repair.anyway) return Repaired::kAnyway;
  if (window.chosen.empty()) return Repaired::kLeft;
  // what the game makes again by itself: Kratos' files if one is damaged, and, asked for, all it keeps to go faster
  if (!kratos::Whole(game_root)) kratos::InstallAgain(game_root);
  if (asked) {
    std::error_code ec;
    fs::remove_all(window.exe_folder / "cache", ec);
    REXLOG_INFO("[installer] the caches are removed: they are made again{}", ec ? " (" + ec.message() + ")" : std::string());
  }
  return Repaired::kRepaired;
}
#endif

fs::path ConfiguredRoot(const fs::path& config_path) {
  std::error_code ec;
  if (config_path.empty() || !fs::is_regular_file(config_path, ec)) return {};
  try {
    const toml::table config = toml::parse_file(rex::path_to_utf8(config_path));
    if (const auto value = config["game_data_root"].value<std::string>(); value && !value->empty()) {
      return fs::path(Wide(*value));
    }
  } catch (const std::exception&) {
    // a config the SDK will complain about itself
  }
  return {};
}

fs::path Run(const fs::path& exe_folder) {
  Window window;
  window.exe_folder = exe_folder;
  g_window = &window;
#if defined(__ANDROID__)
  const OwnLog own_log(exe_folder);
  REXLOG_INFO("[installer] MK9 by Lauta " MK9_LAUTA_VERSION " for Android, beta {}", MK9_ANDROID_BUILD);
#endif
  REXLOG_INFO("[installer] no game files found: the installer opens");
#if defined(_WIN32)
  std::thread ui(RunWindow);  // its own thread: a COM apartment and a message loop of its own
  ui.join();
#else
  REXLOG_INFO("[installer] SHA-256 by {}", mk9_sha256_engine());
  RunWindow();  // SDL's window: on the main thread (this one), as SDL asks
#endif
  g_window = nullptr;
  return window.chosen;
}

}  // namespace mk9::installer
