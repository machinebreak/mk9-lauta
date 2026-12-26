// mk9-lauta: the in-game updater (mk9_updater.h).

#include "mk9_updater.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#if defined(_WIN32)
#include <windows.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <winhttp.h>
#else
// mk9-lauta (2026-11-13): Linux: downloads by libcurl (curl_http.h), the hash by mk9_sha256.h (the system's
// libcrypto, else picohash), the signature by micro-ecc (P-256, the same key), the release a .tar.gz unpacked by
// tar, the program started again
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include "miniz.h"
#include "mk9_sha256.h"
#include "online/curl_http.h"
#include "uECC.h"

extern char** environ;
#endif

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include <fmt/format.h>
#include <nlohmann/json.hpp>


#include <rex/cvar.h>
#include <rex/logging.h>

#include "mk9_platform.h"
#include "mk9_start_guard.h"
#include "online/i18n.h"
#include "online/netplay.h"

#if defined(_WIN32)
// (Windows only: lld, the Android NDK's linker, honours these on ELF too and fails without the libraries)
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "shell32.lib")
#endif

REXCVAR_DEFINE_BOOL(mk9_update_check, true, "MK9",
                    "At start, ask GitHub whether there is a newer release of mk9-lauta (the banner over the game)");
REXCVAR_DEFINE_STRING(mk9_update_repo, "machinebreak/mk9-lauta", "MK9",
                      "The GitHub repository the updater asks for releases (owner/name)");
REXCVAR_DEFINE_STRING(mk9_update_api, "", "MK9",
                      "Tests: the address of the newest release's description (GitHub's JSON) instead of GitHub's");
REXCVAR_DEFINE_STRING(mk9_update_test_version, "", "MK9",
                      "Tests: the version this program says it is to the updater (1.5.0, 1.4.8-android.3)");
REXCVAR_DEFINE_BOOL(mk9_update_test_auto, false, "MK9",
                    "Tests: a newer release is downloaded, installed and started by itself (the new program is started "
                    "without this option)");

#ifndef MK9_LAUTA_VERSION
#define MK9_LAUTA_VERSION "0.0.0"
#endif

namespace mk9::updater {
namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;

// The release's package for this system, and its signature (mk9-lauta 2026-11-13: Linux's is a .tar.gz, which keeps
// the program's executable bit).
#if defined(_WIN32)
constexpr std::string_view kPackageSuffix = "-windows-x64.zip";
#elif defined(__ANDROID__)
// mk9-lauta (2026-12-15): the APK, installed by Android's own installer (platform::InstallPackage)
constexpr std::string_view kPackageSuffix = "-android-arm64.apk";
#elif defined(__APPLE__)
// mk9-lauta (2026-12-21): macOS' own (the Linux package would unpack Linux programs over the game): the program's
// files at the root, as Linux's, for the copy the app runs from (tools/release/make_release_macos.sh)
constexpr std::string_view kPackageSuffix = "-macos-arm64.tar.gz";
#else
constexpr std::string_view kPackageSuffix = "-linux-x64.tar.gz";
#endif
#ifndef MK9_ANDROID_BUILD
#define MK9_ANDROID_BUILD 99
#endif

// The release key's public half (P-256: X then Y). Releases are signed with its private half, which never leaves the
// maintainer's machine (tools/release/sign_release.py).
constexpr uint8_t kPublicKey[64] = {
    0x5d, 0x79, 0xd3, 0x43, 0x76, 0x8c, 0x5b, 0xd7, 0x41, 0x94, 0x01, 0x68, 0x3b, 0xaf, 0xe1, 0xc2,
    0x02, 0x69, 0xb4, 0x35, 0x24, 0x7e, 0x3b, 0x60, 0x98, 0x90, 0xdc, 0x97, 0xf8, 0x53, 0x03, 0xa9,
    0x98, 0xf8, 0x7f, 0x75, 0x37, 0xfa, 0x8c, 0x7f, 0x64, 0x9d, 0x89, 0x17, 0x78, 0xb6, 0x82, 0x30,
    0x10, 0x91, 0xf1, 0xf9, 0x68, 0x4d, 0x5e, 0x43, 0x19, 0x38, 0x8d, 0xbb, 0x72, 0xa2, 0xd0, 0x85,
};

// What the release has besides the program, and the player's own: never replaced.
bool Kept(const fs::path& relative) {
  if (relative.empty()) return false;
  const std::wstring first = relative.begin()->wstring();
  std::wstring lower = first;
  std::transform(lower.begin(), lower.end(), lower.begin(), ::towlower);
  return lower == L"mk9.toml" || lower == L"game_root" || lower == L"logs" || lower == L"cache" ||
         lower == L"update" || lower == L"captures" || lower.rfind(L"online_session", 0) == 0;
}

struct State {
  std::mutex mutex;
  Status status;
  std::string zip_url, sig_url, zip_name;
  uint64_t zip_size = 0;
  bool busy = false;         // the worker runs
  bool dismissed = false;    // "Más tarde": no notice until the next start
  bool auto_install = false; // mk9_update_test_auto
};
State g;

#if defined(_WIN32)
fs::path ExeFolder() {
  wchar_t path[MAX_PATH] = {};
  GetModuleFileNameW(nullptr, path, MAX_PATH);
  return fs::path(path).parent_path();
}

std::string Utf8(const std::wstring& w) {
  if (w.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
  std::string s(size_t(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
  return s;
}

std::wstring Wide(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
  std::wstring w(size_t(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
  return w;
}
#else
fs::path ExeFolder() { return platform::ExeDir(); }
// paths are UTF-8 bytes on Linux: the names as they are
std::string Utf8(const std::string& s) { return s; }
std::string Wide(const std::string& s) { return s; }
#endif

void SetStatus(Phase phase, const std::string& message, double progress = 0) {
  std::lock_guard lock(g.mutex);
  g.status.phase = phase;
  g.status.message = message;
  g.status.progress = progress;
}

// "v1.2.3" or "1.2.3": a comparable number (each part up to 999).
uint64_t VersionNumber(std::string v) {
  if (!v.empty() && (v[0] == 'v' || v[0] == 'V')) v.erase(0, 1);
  unsigned a = 0, b = 0, c = 0;
  if (std::sscanf(v.c_str(), "%u.%u.%u", &a, &b, &c) < 1) return 0;
  return uint64_t(a) * 1000000 + uint64_t(b) * 1000 + c;
}

// mk9-lauta (2026-12-15): a release's place for the Android build: its version, then its Android build (a tag
// vX.Y.Z-android.N is that version's beta N; a plain vX.Y.Z, 99: after its betas).
uint64_t ReleaseKey(std::string tag) {
  uint64_t build = 99;
  if (const size_t at = tag.find("-android."); at != std::string::npos) {
    build = std::strtoull(tag.c_str() + at + 9, nullptr, 10);
    tag.resize(at);
  }
  return VersionNumber(tag) * 100 + std::min<uint64_t>(build, 99);
}

// This program's version, an Android beta's with its own ("1.4.8-android.3"; MK9_ANDROID_BUILD 99 is the version itself).
std::string OwnVersion() {
  if (const std::string test = REXCVAR_GET(mk9_update_test_version); !test.empty()) return test;
  std::string version = MK9_LAUTA_VERSION;
#if defined(__ANDROID__)
  if (MK9_ANDROID_BUILD < 99) version += "-android." + std::to_string(MK9_ANDROID_BUILD);
#endif
  return version;
}

// GET over HTTPS, the body to 'sink' as it comes (false from it stops); total: the Content-Length when there is one.
#if defined(_WIN32)
bool HttpGet(const std::string& url, const std::function<bool(const char*, size_t)>& sink, uint64_t* total,
             std::string* error, uint64_t from = 0) {
  const std::wstring wurl = Wide(url);
  URL_COMPONENTS parts{sizeof(parts)};
  wchar_t host[256] = {}, path[2048] = {};
  parts.lpszHostName = host;
  parts.dwHostNameLength = 256;
  parts.lpszUrlPath = path;
  parts.dwUrlPathLength = 2048;
  wchar_t extra[2048] = {};
  parts.lpszExtraInfo = extra;
  parts.dwExtraInfoLength = 2048;
  if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &parts)) {
    *error = mk9::i18n::T("dirección inválida");
    return false;
  }
  const std::wstring agent = L"mk9-lauta/" + Wide(MK9_LAUTA_VERSION);
  HINTERNET session = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                  WINHTTP_NO_PROXY_BYPASS, 0);
  if (!session) {
    *error = mk9::i18n::T("sin conexión");
    return false;
  }
  WinHttpSetTimeouts(session, 10000, 10000, 15000, 30000);
  bool ok = false;
  if (HINTERNET connect = WinHttpConnect(session, host, parts.nPort, 0)) {
    const std::wstring object = std::wstring(path) + extra;
    if (HINTERNET request = WinHttpOpenRequest(connect, L"GET", object.c_str(), nullptr, WINHTTP_NO_REFERER,
                                               WINHTTP_DEFAULT_ACCEPT_TYPES,
                                               parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)) {
      std::wstring headers = L"Accept: application/vnd.github+json, application/octet-stream\r\n";
      if (from) headers += L"Range: bytes=" + std::to_wstring(from) + L"-\r\n";  // mk9-lauta: go on from there
      if (WinHttpSendRequest(request, headers.c_str(), DWORD(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
          WinHttpReceiveResponse(request, nullptr)) {
        DWORD code = 0, size = sizeof(code);
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &code, &size, WINHTTP_NO_HEADER_INDEX);
        if (code != 200 && !(from && code == 206)) {
          *error = "respuesta " + std::to_string(code);
        } else {
          if (total) {
            wchar_t length[32] = {};
            DWORD bytes = sizeof(length);
            *total = WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, length,
                                         &bytes, WINHTTP_NO_HEADER_INDEX)
                         ? std::wcstoull(length, nullptr, 10)
                         : 0;
          }
          ok = true;
          std::vector<char> buffer(1 << 16);
          for (;;) {
            DWORD available = 0;
            if (!WinHttpQueryDataAvailable(request, &available)) {
              ok = false;
              *error = mk9::i18n::T("la descarga se cortó");
              break;
            }
            if (!available) break;
            DWORD read = 0;
            if (!WinHttpReadData(request, buffer.data(), std::min<DWORD>(available, DWORD(buffer.size())), &read) ||
                !read) {
              ok = false;
              *error = mk9::i18n::T("la descarga se cortó");
              break;
            }
            if (!sink(buffer.data(), read)) {
              ok = false;
              if (error->empty()) *error = "cancelada";
              break;
            }
          }
        }
      } else {
        *error = mk9::i18n::T("sin conexión con GitHub");
      }
      WinHttpCloseHandle(request);
    }
    WinHttpCloseHandle(connect);
  }
  WinHttpCloseHandle(session);
  return ok;
}
#else
bool HttpGet(const std::string& url, const std::function<bool(const char*, size_t)>& sink, uint64_t* total,
             std::string* error, uint64_t from = 0) {
  net::HttpOptions options;
  options.timeout_ms = 0;  // a release is a long download: it ends when it stalls for 30 s
  options.connect_timeout_ms = 10000;
  options.range_from = from;  // mk9-lauta: go on from there
  options.headers.push_back("Accept: application/vnd.github+json, application/octet-stream");
  options.headers.push_back(std::string("User-Agent: mk9-lauta/") + MK9_LAUTA_VERSION);
  bool cancelled = false;
  const net::HttpResult r = net::HttpGet(url, options, [&](const char* data, size_t size) {
    if (!sink(data, size)) {
      cancelled = true;
      return false;
    }
    return true;
  });
  if (total) *total = r.total;
  if (r.ok) return true;
  if (r.code && !cancelled) REXLOG_INFO("[net] a download failed: {} (curl {})", r.text, r.code);
  if (cancelled) {
    if (error->empty()) *error = "cancelada";
  } else if (r.status && r.status != 200 && !(from && r.status == 206)) {
    *error = "respuesta " + std::to_string(r.status);
  } else if (r.kind == "dns" || r.kind == "connect" || r.kind == "tls") {
    *error = mk9::i18n::T("sin conexión con GitHub");
  } else {
    *error = mk9::i18n::T("la descarga se cortó");
  }
  return false;
}
#endif

// SHA-256 of a file.
#if defined(_WIN32)
bool Sha256(const fs::path& file, uint8_t out[32]) {
  BCRYPT_ALG_HANDLE alg = nullptr;
  if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return false;
  BCRYPT_HASH_HANDLE hash = nullptr;
  bool ok = BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0;
  std::ifstream in(file, std::ios::binary);
  std::vector<char> buffer(1 << 20);
  while (ok && in) {
    in.read(buffer.data(), std::streamsize(buffer.size()));
    const std::streamsize n = in.gcount();
    if (n > 0) ok = BCryptHashData(hash, reinterpret_cast<PUCHAR>(buffer.data()), ULONG(n), 0) == 0;
  }
  if (ok) ok = BCryptFinishHash(hash, out, 32, 0) == 0;
  if (hash) BCryptDestroyHash(hash);
  BCryptCloseAlgorithmProvider(alg, 0);
  return ok;
}

// The release key's signature (r and s, 64 bytes) of a SHA-256.
bool SignatureValid(const uint8_t digest[32], const std::vector<uint8_t>& signature) {
  if (signature.size() != 64) return false;
  BCRYPT_ALG_HANDLE alg = nullptr;
  if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0) != 0) return false;
  struct {
    BCRYPT_ECCKEY_BLOB header;
    uint8_t xy[64];
  } blob{};
  blob.header.dwMagic = BCRYPT_ECDSA_PUBLIC_P256_MAGIC;
  blob.header.cbKey = 32;
  std::memcpy(blob.xy, kPublicKey, 64);
  BCRYPT_KEY_HANDLE key = nullptr;
  bool ok = BCryptImportKeyPair(alg, nullptr, BCRYPT_ECCPUBLIC_BLOB, &key, reinterpret_cast<PUCHAR>(&blob),
                                sizeof(blob), 0) == 0;
  if (ok) {
    ok = BCryptVerifySignature(key, nullptr, const_cast<PUCHAR>(digest), 32,
                               const_cast<PUCHAR>(signature.data()), 64, 0) == 0;
    BCryptDestroyKey(key);
  }
  BCryptCloseAlgorithmProvider(alg, 0);
  return ok;
}
#else
bool Sha256(const fs::path& file, uint8_t out[32]) { return mk9_sha256_file(file.c_str(), out) != 0; }

// The release key's signature (r and s, 64 bytes) of a SHA-256: micro-ecc's P-256 (the same check as BCrypt's).
bool SignatureValid(const uint8_t digest[32], const std::vector<uint8_t>& signature) {
  if (signature.size() != 64) return false;
  return uECC_verify(kPublicKey, digest, 32, signature.data(), uECC_secp256r1()) == 1;
}
#endif

std::vector<uint8_t> FromHex(const std::string& text) {
  std::vector<uint8_t> out;
  int high = -1;
  for (char c : text) {
    int v = -1;
    if (c >= '0' && c <= '9') v = c - '0';
    else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
    else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
    else continue;
    if (high < 0) {
      high = v;
    } else {
      out.push_back(uint8_t(high << 4 | v));
      high = -1;
    }
  }
  return out;
}

#if defined(_WIN32)
// Runs a program without a window and waits for it (exit code, or -1).
int RunHidden(std::wstring command_line) {
  STARTUPINFOW si{sizeof(si)};
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(nullptr, command_line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si,
                      &pi)) {
    return -1;
  }
  WaitForSingleObject(pi.hProcess, 10 * 60 * 1000);
  DWORD code = DWORD(-1);
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return int(code);
}

// The zip unpacked into 'to': Windows' tar (10 1803 and later), else PowerShell.
bool Unpack(const fs::path& zip, const fs::path& to) {
  std::error_code ec;
  fs::remove_all(to, ec);
  fs::create_directories(to, ec);
  wchar_t system[MAX_PATH] = {};
  GetSystemDirectoryW(system, MAX_PATH);
  const fs::path tar = fs::path(system) / L"tar.exe";
  if (fs::exists(tar) &&
      RunHidden(L"\"" + tar.wstring() + L"\" -xf \"" + zip.wstring() + L"\" -C \"" + to.wstring() + L"\"") == 0) {
    return true;
  }
  fs::remove_all(to, ec);
  fs::create_directories(to, ec);
  return RunHidden(L"powershell -NoProfile -NonInteractive -Command \"Expand-Archive -LiteralPath '" + zip.wstring() +
                   L"' -DestinationPath '" + to.wstring() + L"' -Force\"") == 0;
}
#else
// Runs a program (found on PATH) and waits for it: its exit code, or -1.
int RunAndWait(const std::vector<std::string>& args) {
  std::vector<std::string> owned = args;
  std::vector<char*> argv;
  for (std::string& a : owned) argv.push_back(a.data());
  argv.push_back(nullptr);
  pid_t pid = 0;
  if (posix_spawnp(&pid, argv[0], nullptr, nullptr, argv.data(), environ) != 0) return -1;
  int status = 0;
  if (waitpid(pid, &status, 0) != pid) return -1;
  return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

// A .zip (the Kratos port's) by miniz, inside the program (unzip is not on every distribution): each name checked (no
// absolute path, no "..") before its file is written; each file's CRC-32 checked by miniz.
bool Unzip(const fs::path& zip, const fs::path& to) {
  mz_zip_archive archive{};
  if (!mz_zip_reader_init_file(&archive, zip.c_str(), 0)) return false;
  bool ok = true;
  std::error_code ec;
  const mz_uint count = mz_zip_reader_get_num_files(&archive);
  for (mz_uint i = 0; ok && i < count; ++i) {
    mz_zip_archive_file_stat stat;
    if (!mz_zip_reader_file_stat(&archive, i, &stat)) {
      ok = false;
      break;
    }
    std::string name = stat.m_filename;
    std::replace(name.begin(), name.end(), '\\', '/');
    fs::path relative;
    for (const fs::path& part : fs::path(name)) {
      const std::string text = part.string();
      if (text.empty() || text == "." || text == "/") continue;
      if (text == "..") {
        ok = false;
        break;
      }
      relative /= part;
    }
    if (!ok || relative.empty()) continue;
    const fs::path dest = to / relative;
    if (mz_zip_reader_is_file_a_directory(&archive, i)) {
      fs::create_directories(dest, ec);
      continue;
    }
    fs::create_directories(dest.parent_path(), ec);
    ok = mz_zip_reader_extract_to_file(&archive, i, dest.c_str(), 0);
  }
  if (!ok) REXLOG_ERROR("[update] {}: could not unpack ({})", zip.string(), mz_zip_get_error_string(archive.m_last_error));
  mz_zip_reader_end(&archive);
  return ok;
}

// The release unpacked into 'to': a .tar.gz by tar (every distribution has it), a .zip by miniz.
bool Unpack(const fs::path& package, const fs::path& to) {
  std::error_code ec;
  fs::remove_all(to, ec);
  fs::create_directories(to, ec);
  const std::string name = package.filename().string();
  if (name.size() > 7 && name.compare(name.size() - 7, 7, ".tar.gz") == 0) {
    return RunAndWait({"tar", "-xzf", package.string(), "-C", to.string()}) == 0;
  }
  return Unzip(package, to);
}
#endif

fs::path UpdateFolder() { return ExeFolder() / L"update"; }

// The staged release that is ready to install, if any ("" if none): update\ready.txt holds its version.
std::string StagedVersion() {
  std::ifstream in(UpdateFolder() / L"ready.txt");
  std::string version;
  std::getline(in, version);
  return version;
}

// mk9-lauta (2026-12-26): GitHub's API answers 60 questions an hour to all who share an internet address, then
// "respuesta 403", and a mobile network puts thousands of phones behind one: they never heard of a new version. The
// releases' feed has no such limit. From it, as the API says it: the newest release after this program's that has this
// system's signed package, or this program's own when there is none. Not an object: no answer there either.
json ReleaseFromFeed() {
  const std::string page = "https://github.com/" + REXCVAR_GET(mk9_update_repo) + "/releases";
  std::string feed, error;
  if (!HttpGet(page + ".atom", [&](const char* d, size_t n) { feed.append(d, n); return feed.size() < (4u << 20); },
               nullptr, &error)) {
    REXLOG_INFO("[update] nor from the releases' feed: {}", error);
    return nullptr;
  }
  std::map<uint64_t, std::string> newer;
  constexpr std::string_view kEntry = "<id>tag:github.com,2008:Repository/";  // then its number, '/', the tag, "</id>"
  for (size_t at = feed.find(kEntry); at != std::string::npos; at = feed.find(kEntry, at + 1)) {
    const size_t slash = feed.find('/', at + kEntry.size());
    const size_t end = feed.find('<', at + kEntry.size());
    if (slash == std::string::npos || end == std::string::npos || slash > end) continue;
    const std::string tag = feed.substr(slash + 1, end - slash - 1);
    if (const uint64_t key = ReleaseKey(tag); key > ReleaseKey(OwnVersion())) newer[key] = tag;
  }
  json release = json::object();
  release["tag_name"] = "v" + OwnVersion();
  for (auto it = newer.rbegin(); it != newer.rend(); ++it) {
    const std::string name = "mk9-lauta-" + it->second + std::string(kPackageSuffix);
    const std::string url = page + "/download/" + it->second + "/" + name;
    std::string signature;
    if (!HttpGet(url + ".sig", [&](const char* d, size_t n) { signature.append(d, n); return signature.size() < 4096; },
                 nullptr, &error))
      continue;  // no package for this system in that one
    release["tag_name"] = it->second;
    release["html_url"] = page + "/tag/" + it->second;
    for (const char* suffix : {"", ".sig"}) {
      json asset = json::object();
      asset["name"] = name + suffix;
      asset["browser_download_url"] = url + suffix;
      release["assets"].push_back(asset);
    }
    break;
  }
  return release;
}

void Check() {
  SetStatus(Phase::kChecking, mk9::i18n::T("Buscando una versión nueva..."));
  std::string body, error;
  json from_feed;
#if defined(__ANDROID__)
  // the Android betas are pre-releases (the PC's /releases/latest never shows them): the newest of the last ones
  const char* kReleases = "/releases?per_page=30";
#else
  const char* kReleases = "/releases/latest";
#endif
  const std::string api = !REXCVAR_GET(mk9_update_api).empty()
                              ? REXCVAR_GET(mk9_update_api)
                              : "https://api.github.com/repos/" + REXCVAR_GET(mk9_update_repo) + kReleases;
  if (!HttpGet(api, [&](const char* d, size_t n) { body.append(d, n); return body.size() < (4u << 20); }, nullptr,
               &error)) {
    REXLOG_INFO("[update] the check failed: {}", error);
    if (error.rfind("respuesta", 0) == 0) from_feed = ReleaseFromFeed();  // GitHub is there
    if (!from_feed.is_object()) {
      SetStatus(Phase::kFailed, fmt::format(fmt::runtime(mk9::i18n::T("No se pudo buscar una versión nueva ({}).")), error));
      return;
    }
  }
#if defined(__ANDROID__)
  // the newest release with an APK in it
  json release = from_feed.is_object() ? from_feed : json::object();
  if (!from_feed.is_object()) {
    const json list = json::parse(body, nullptr, false);
    uint64_t best = 0;
    for (const json& r : list.is_array() ? list : json::array()) {
      if (!r.is_object() || !r.contains("tag_name") || !r["tag_name"].is_string()) continue;
      bool has_apk = false;
      const auto assets = r.find("assets");
      for (const json& a : assets != r.end() && assets->is_array() ? *assets : json::array()) {
        const std::string name = a.is_object() && a.contains("name") && a["name"].is_string() ? a["name"].get<std::string>() : "";
        has_apk |= name.size() > kPackageSuffix.size() &&
                   name.compare(name.size() - kPackageSuffix.size(), kPackageSuffix.size(), kPackageSuffix) == 0;
      }
      const uint64_t key = ReleaseKey(r["tag_name"].get<std::string>());
      if (has_apk && key > best) {
        best = key;
        release = r;
      }
    }
    if (!release.contains("tag_name")) {
      REXLOG_INFO("[update] no release has an Android package (-android-arm64.apk) yet");
      SetStatus(Phase::kUpToDate, mk9::i18n::T("Tenés la última versión."));
      return;
    }
  }
#else
  const json release = from_feed.is_object() ? from_feed : json::parse(body, nullptr, false);
#endif
  if (!release.is_object() || !release.contains("tag_name")) {
    SetStatus(Phase::kFailed, mk9::i18n::T("GitHub no dio la última versión."));
    return;
  }
  // mk9-lauta (2026-12-11): a field of another type (GitHub gives null for a release with no notes) makes json's
  // value() throw: the check fails, not the game
  const auto text = [](const json& j, const char* key) {
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
  };
  const std::string tag = text(release, "tag_name");
  std::string zip_url, sig_url, zip_name;
  uint64_t zip_size = 0;
  const auto assets = release.find("assets");
  for (const json& asset : assets != release.end() && assets->is_array() ? *assets : json::array()) {
    if (!asset.is_object()) continue;
    const std::string name = text(asset, "name");
    const std::string url = text(asset, "browser_download_url");
    const std::string_view n = name;
    if (n.size() > kPackageSuffix.size() && n.substr(n.size() - kPackageSuffix.size()) == kPackageSuffix) {
      zip_url = url;
      zip_name = name;
      const auto size = asset.find("size");
      zip_size = size != asset.end() && size->is_number_unsigned() ? size->get<uint64_t>() : 0;
    } else if (n.size() > kPackageSuffix.size() + 4 && n.substr(n.size() - 4) == ".sig" &&
               n.substr(n.size() - 4 - kPackageSuffix.size(), kPackageSuffix.size()) == kPackageSuffix) {
      sig_url = url;
    }
  }
  const std::string latest = tag.size() > 1 && (tag[0] == 'v' || tag[0] == 'V') ? tag.substr(1) : tag;
  const bool newer = ReleaseKey(latest) > ReleaseKey(OwnVersion());
  {
    std::lock_guard lock(g.mutex);
    g.status.latest = latest;
    g.status.page = text(release, "html_url");
    g.status.notes = text(release, "body");
    g.zip_url = zip_url;
    g.sig_url = sig_url;
    g.zip_name = zip_name;
    g.zip_size = zip_size;
  }
  REXLOG_INFO("[update] newest release {} ({}), this program {}", latest, newer ? "newer" : "not newer", OwnVersion());
  if (!newer) {
    SetStatus(Phase::kUpToDate, mk9::i18n::T("Tenés la última versión."));
  } else if (StagedVersion() == latest) {
#if defined(__ANDROID__)
    // an APK goes in by Android's installer, not at the next start
    SetStatus(Phase::kReady, fmt::format(fmt::runtime(mk9::i18n::T("La v{} ya está bajada: tocá Instalar ahora.")), latest), 1);
#else
    SetStatus(Phase::kReady, fmt::format(fmt::runtime(mk9::i18n::T("La v{} ya está bajada: se instala al reiniciar.")), latest), 1);
#endif
  } else if (zip_url.empty() || sig_url.empty()) {
    SetStatus(Phase::kAvailable, mk9::i18n::T("Hay una versión nueva, pero sin el archivo firmado: bajala a mano."));
  } else {
    SetStatus(Phase::kAvailable, fmt::format(fmt::runtime(mk9::i18n::T("Hay una versión nueva: v{}.")), latest));
    if (REXCVAR_GET(mk9_update_test_auto)) {
      std::lock_guard lock(g.mutex);
      g.auto_install = true;
    }
  }
}

void DownloadWorker() {
  std::string zip_url, sig_url, zip_name, latest;
  uint64_t expected = 0;
  {
    std::lock_guard lock(g.mutex);
    zip_url = g.zip_url;
    sig_url = g.sig_url;
    zip_name = g.zip_name;
    latest = g.status.latest;
    expected = g.zip_size;
  }
  const fs::path folder = UpdateFolder();
  std::error_code ec;
  fs::create_directories(folder, ec);
  fs::remove(folder / L"ready.txt", ec);
  const fs::path zip = folder / Wide(zip_name);
  const fs::path partial = fs::path(zip).concat(L".partial");
  std::string error;
  // the signature first (small)
  std::string sig_text;
  if (!HttpGet(sig_url, [&](const char* d, size_t n) { sig_text.append(d, n); return sig_text.size() < 4096; },
               nullptr, &error)) {
    SetStatus(Phase::kFailed, fmt::format(fmt::runtime(mk9::i18n::T("No se pudo bajar la firma ({}).")), error));
    return;
  }
  {
    std::ofstream out(partial, std::ios::binary | std::ios::trunc);
    uint64_t got = 0, total = 0;
    bool ok = out && HttpGet(
                         zip_url,
                         [&](const char* d, size_t n) {
                           out.write(d, std::streamsize(n));
                           got += n;
                           const uint64_t all = total ? total : expected;
                           if (all) {
                             char text[96];
                             std::snprintf(text, sizeof(text), mk9::i18n::T("Bajando la v%s... %.0f MB de %.0f MB"), latest.c_str(),
                                           got / 1048576.0, all / 1048576.0);
                             SetStatus(Phase::kDownloading, text, std::min(1.0, double(got) / double(all)));
                           }
                           return bool(out);
                         },
                         &total, &error);
    out.close();
    if (!ok) {
      fs::remove(partial, ec);
      SetStatus(Phase::kFailed, fmt::format(fmt::runtime(mk9::i18n::T("No se pudo bajar la v{} ({}).")), latest, error));
      return;
    }
  }
  SetStatus(Phase::kDownloading, mk9::i18n::T("Verificando la firma..."), 1);
  uint8_t digest[32] = {};
  if (!Sha256(partial, digest) || !SignatureValid(digest, FromHex(sig_text))) {
    fs::remove(partial, ec);
    REXLOG_ERROR("[update] {}: the signature does not match: not installed", zip_name);
    SetStatus(Phase::kFailed, mk9::i18n::T("La descarga no tiene una firma válida: no se instala."));
    return;
  }
#if defined(__ANDROID__)
  // the APK as it came (its signature checked): Android's installer takes it from here (InstallAndRestart)
  fs::remove(folder / L"update.apk", ec);
  fs::rename(partial, folder / L"update.apk", ec);
  std::ofstream(folder / L"ready.txt") << latest << "\n";
  REXLOG_INFO("[update] v{} downloaded, signature checked: Android's installer is next", latest);
  SetStatus(Phase::kReady, fmt::format(fmt::runtime(mk9::i18n::T("La v{} está lista: tocá Instalar ahora.")), latest), 1);
  return;
#endif
  fs::remove(zip, ec);
  fs::rename(partial, zip, ec);
  SetStatus(Phase::kDownloading, mk9::i18n::T("Preparando los archivos..."), 1);
  if (!Unpack(zip, folder / L"staging")) {
    SetStatus(Phase::kFailed, fmt::format(fmt::runtime(mk9::i18n::T("No se pudo descomprimir la v{}.")), latest));
    return;
  }
  fs::remove(zip, ec);
  std::ofstream(folder / L"ready.txt") << latest << "\n";
  REXLOG_INFO("[update] v{} downloaded, signature checked, unpacked: installs at the restart", latest);
  SetStatus(Phase::kReady, fmt::format(fmt::runtime(mk9::i18n::T("La v{} está lista. Se instala al reiniciar.")), latest), 1);
  bool now = false;
  {
    std::lock_guard lock(g.mutex);
    now = g.auto_install;
  }
  if (now) InstallAndRestart();
}

template <typename Work>
void RunWorker(Work work) {
  {
    std::lock_guard lock(g.mutex);
    if (g.busy) return;
    g.busy = true;
  }
  std::thread([work] {
    work();
    std::lock_guard lock(g.mutex);
    g.busy = false;
  }).detach();
}

// The files of an update installed before (kept as .old while the old program ran) go; a staged release this program
// already is goes too.
void CleanUp() {
#if defined(__ANDROID__)
  // an APK installed already (this version or newer) leaves nothing behind but its download
  if (const std::string staged = StagedVersion();
      !staged.empty() && ReleaseKey(staged) <= VersionNumber(MK9_LAUTA_VERSION) * 100 + MK9_ANDROID_BUILD) {
    std::error_code ec;
    fs::remove_all(UpdateFolder(), ec);
  }
  return;
#endif
  const fs::path exe = ExeFolder();
  std::error_code ec;
  for (fs::recursive_directory_iterator it(exe, fs::directory_options::skip_permission_denied, ec), end;
       it != end; it.increment(ec)) {
    if (ec) break;
    if (it->is_directory(ec) && Kept(fs::relative(it->path(), exe, ec))) {
      it.disable_recursion_pending();
      continue;
    }
    if (it->is_regular_file(ec) && it->path().extension() == L".old") fs::remove(it->path(), ec);
  }
  const std::string staged = StagedVersion();
  if (!staged.empty() && VersionNumber(staged) <= VersionNumber(MK9_LAUTA_VERSION)) {
    fs::remove_all(UpdateFolder(), ec);
    REXLOG_INFO("[update] now on v{}: the update's files are gone", MK9_LAUTA_VERSION);
  }
}

}  // namespace

void Install() {
  static std::once_flag once;
  std::call_once(once, [] {
    {
      std::lock_guard lock(g.mutex);
      g.status.current = OwnVersion();
    }
    CleanUp();
    if (mk9::platform::ByLauncher()) {
      REXLOG_INFO("[update] started by RecompLauncher, which installs the new versions: nothing to check here");
      return;
    }
    if (REXCVAR_GET(mk9_update_check) && !mk9::netplay::Active()) {
      RunWorker([] {
        Check();
        bool now = false;
        {
          std::lock_guard lock(g.mutex);
          now = g.auto_install;
        }
        if (now) DownloadWorker();
      });
    }
  });
}

Status GetStatus() {
  std::lock_guard lock(g.mutex);
  Status s = g.status;
  s.installable = !g.zip_url.empty() && !g.sig_url.empty();
  s.dismissed = g.dismissed;
  return s;
}

void Dismiss() {
  std::lock_guard lock(g.mutex);
  g.dismissed = true;
}

void CheckNow() { RunWorker(&Check); }

void Download() {
  {
    std::lock_guard lock(g.mutex);
    if (g.zip_url.empty() || g.sig_url.empty()) return;
  }
  SetStatus(Phase::kDownloading, mk9::i18n::T("Empezando la descarga..."), 0);
  RunWorker(&DownloadWorker);
}

// The program in this folder (a new version just installed, or this one) started as this one was, and this one
// closed; returns only if it could not start.
static void StartAgain() {
#if !defined(_WIN32)
  // mk9-lauta (2026-11-13): Linux: the same arguments but a test's update switches, the program this folder has now
  std::vector<std::string> args;
  for (const std::string& arg : platform::OwnArguments()) {
    if (arg.rfind("--mk9_update_test", 0) != 0) args.push_back(arg);
  }
  if (platform::StartDetached(platform::LaunchPath(), args, ExeFolder())) {
    rex::FlushLogging();
    start_guard::EndedWell();
    _exit(0);
  }
  return;
#else
  const fs::path exe_folder = ExeFolder();
  STARTUPINFOW si{sizeof(si)};
  PROCESS_INFORMATION pi{};
  const fs::path exe = exe_folder / L"mk9.exe";
  std::wstring command = L"\"" + exe.wstring() + L"\"";
  int argc = 0;
  if (wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
    for (int i = 1; i < argc; ++i) {
      const std::wstring arg = argv[i];
      if (arg.rfind(L"--mk9_update_test", 0) == 0) continue;
      command += L" \"" + arg + L"\"";
    }
    LocalFree(argv);
  }
  if (CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, exe_folder.c_str(), &si,
                     &pi)) {
    AllowSetForegroundWindow(pi.dwProcessId);  // mk9-lauta (2026-11-23): the updated game may come to the front
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    ExitProcess(0);
  }
#endif
}

void InstallAndRestart() {
#if defined(__ANDROID__)
  // Android installs its packages itself: its installer on the downloaded APK (the player confirms there)
  const fs::path apk = UpdateFolder() / L"update.apk";
  std::error_code exists_ec;
  if (!fs::exists(apk, exists_ec)) {
    SetStatus(Phase::kFailed, mk9::i18n::T("No está la actualización bajada."));
  } else if (!platform::InstallPackage(apk)) {
    SetStatus(Phase::kFailed, mk9::i18n::T("No se pudo abrir el instalador de Android."));
  } else {
    REXLOG_INFO("[update] Android's installer opened on {}", apk.string());
    SetStatus(Phase::kReady,
              mk9::i18n::T("Confirmá la instalación en la ventana de Android. Si Android pide permiso para instalar "
                           "apps de MK9 by Lauta, dalo, volvé y tocá Instalar ahora otra vez."),
              1);
  }
  return;
#endif
  const fs::path exe_folder = ExeFolder();
  const fs::path staging = UpdateFolder() / L"staging";
  std::error_code ec;
  if (!fs::exists(staging, ec)) {
    SetStatus(Phase::kFailed, mk9::i18n::T("No está la actualización bajada."));
    return;
  }
  // every file of the release, over the program's; the replaced ones as .old (a running program's file can be
  // renamed, not overwritten)
  std::vector<std::pair<fs::path, fs::path>> moved;  // (installed file, its .old or empty)
  bool ok = true;
  for (fs::recursive_directory_iterator it(staging, ec), end; ok && it != end; it.increment(ec)) {
    if (ec) {
      ok = false;
      break;
    }
    if (!it->is_regular_file(ec)) continue;
    const fs::path relative = fs::relative(it->path(), staging, ec);
    if (Kept(relative)) continue;
    const fs::path target = exe_folder / relative;
    fs::create_directories(target.parent_path(), ec);
    fs::path old;
    if (fs::exists(target, ec)) {
      old = fs::path(target).concat(L".old");
      fs::remove(old, ec);
      fs::rename(target, old, ec);
      if (ec) {
        ok = false;
        break;
      }
    }
    fs::rename(it->path(), target, ec);
    if (ec) {
      fs::copy_file(it->path(), target, fs::copy_options::overwrite_existing, ec);
    }
    if (ec) {
      if (!old.empty()) fs::rename(old, target, ec);
      ok = false;
      break;
    }
    moved.emplace_back(target, old);
  }
  if (!ok) {
    // back as it was
    for (auto it = moved.rbegin(); it != moved.rend(); ++it) {
      fs::remove(it->first, ec);
      if (!it->second.empty()) fs::rename(it->second, it->first, ec);
    }
    REXLOG_ERROR("[update] installing failed: the program's files are back as they were");
    SetStatus(Phase::kFailed, mk9::i18n::T("No se pudo instalar (¿la carpeta del juego es de solo lectura?). Quedó como estaba."));
    return;
  }
  REXLOG_INFO("[update] {} files installed: starting the new version", moved.size());
  fs::remove_all(UpdateFolder(), ec);
  StartAgain();
  SetStatus(Phase::kFailed, mk9::i18n::T("La versión nueva quedó instalada: cerrá y abrí el juego."));
}

void Restart() {
  REXLOG_INFO("[update] the game starts again");
  StartAgain();
  REXLOG_ERROR("[update] the game could not start again");
}

void Open(const std::string& what) {
#if defined(__ANDROID__)
  // the logs folder: Android's share menu with the newest ones; anything else is a page
  if (what == LogsFolder()) {
    platform::ShareLogs();
  } else {
    platform::OpenUrl(what);
  }
  return;
#endif
#if defined(_WIN32)
  ShellExecuteW(nullptr, L"open", Wide(what).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
  // the desktop's default program for it (a browser for a page, the file manager for a folder)
  platform::StartDetached("/usr/bin/xdg-open", {what}, fs::path());
#endif
}

std::string LogsFolder() {
#if defined(_WIN32)
  return Utf8((ExeFolder() / L"logs").wstring());
#else
  return (ExeFolder() / "logs").string();
#endif
}

bool UnpackZip(const std::filesystem::path& zip, const std::filesystem::path& to) { return Unpack(zip, to); }

bool FileSha256(const std::filesystem::path& file, uint8_t out[32]) { return Sha256(file, out); }

bool BytesSha256(const void* data, size_t size, uint8_t out[32]) {
#if defined(_WIN32)
  BCRYPT_ALG_HANDLE alg = nullptr;
  BCRYPT_HASH_HANDLE hash = nullptr;
  if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return false;
  bool ok = BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0;
  const auto* p = static_cast<const uint8_t*>(data);
  while (ok && size) {
    const ULONG part = ULONG(std::min<size_t>(size, 1u << 30));
    ok = BCryptHashData(hash, const_cast<PUCHAR>(p), part, 0) == 0;
    p += part;
    size -= part;
  }
  if (ok) ok = BCryptFinishHash(hash, out, 32, 0) == 0;
  if (hash) BCryptDestroyHash(hash);
  BCryptCloseAlgorithmProvider(alg, 0);
  return ok;
#else
  mk9_sha256* hash = mk9_sha256_begin();
  if (!hash) return false;
  mk9_sha256_add(hash, data, size);
  mk9_sha256_end(hash, out);
  return true;
#endif
}

bool DownloadTo(const std::string& url, const std::function<bool(const char*, size_t)>& sink, std::string* error,
                uint64_t from) {
  return HttpGet(url, sink, nullptr, error, from);
}

}  // namespace mk9::updater
