// MK9 online: the lobby (lobby.h).

#include "online/lobby.h"
#include "online/i18n.h"
#include "online/profiles.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winhttp.h>
#else
// mk9-lauta (2026-11-13): Linux: libcurl (curl_http.h) where Windows has WinHTTP
#include "mk9_platform.h"
#include "online/curl_http.h"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <random>
#include <thread>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/logging.h>

REXCVAR_DEFINE_STRING(mk9_lobby_url, "wss://107-172-143-35.sslip.io/lobby?game=mk9pc", "MK9 Online",
                      "The online lobby: rooms, the global chat, quick match (ws:// or wss://; \"off\" = none: tests)");
REXCVAR_DEFINE_BOOL(mk9_lobby_by_address, false, "MK9 Online",
                    "The lobby at its address from the start (a session's game: the game that started it found that "
                    "this connection's DNS does not know the lobby's name)");

namespace mk9::lobby {
namespace {

using json = nlohmann::json;
using Clock = std::chrono::steady_clock;

constexpr size_t kMaxChat = 200;

// The link (mk9-lauta, 2026-12-23). A player's lobby (wired straight to the provider) said "no connection: retrying"
// every 20 to 30 s, and after a second time their room was out of the list. Three things did it here: the game spoke
// only every 25 s, and some networks forget a quiet connection before that; one that died without a word was found out
// when the system gave up on it; and the new one said the name but not the room, which the lobby lets go with the old
// one. Now a quiet link is asked for a word soon, one that does not answer is left at once, the next one says the
// name, the room and what was waiting, and the screens tell the player only when that takes a while.
constexpr auto kQuiet = std::chrono::seconds(10);         // nothing heard for this long: a ping
constexpr auto kQuietInRoom = std::chrono::seconds(4);    // in a room (its players speak every 3 s; 12 s and one is gone)
constexpr auto kNoAnswer = std::chrono::seconds(8);       // and nothing for this long after it: the link is dead
constexpr auto kNoAnswerInRoom = std::chrono::seconds(5);
constexpr auto kGrace = std::chrono::seconds(6);          // a link that fell is not told before this
constexpr auto kLasted = std::chrono::seconds(5);         // one that lasted this long comes back at once
constexpr auto kUnlisted = std::chrono::seconds(5);       // the open room missing from the list for this long: again

// Once the DNS failed for the lobby's name, every connection after goes straight to its address (no 8 s wait first).
std::atomic<bool> g_by_address{false};

// mk9-lauta (2026-12-09): the failures after which the lobby is tried at the address in its name: the name not
// found ("dns"), and the name's connection refused or silent ("connect", "timeout"; a DNS filter that answers
// 0.0.0.0 or a web filter that stops the name).
bool FallsBackToAddress(const std::string& why) { return why == "dns" || why == "connect" || why == "timeout"; }

#if defined(_WIN32)
std::wstring Wide(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
  std::wstring w(size_t(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
  return w;
}

struct Url {
  bool ok = false, secure = false;
  std::wstring host, path;  // path with its query
  INTERNET_PORT port = 0;
};

Url Parse(const std::string& text) {
  Url url;
  std::string s = text;
  // WinHttpCrackUrl knows http(s) only: ws(s) is the same URL otherwise
  if (s.rfind("wss://", 0) == 0) s = "https://" + s.substr(6);
  if (s.rfind("ws://", 0) == 0) s = "http://" + s.substr(5);
  std::wstring w = Wide(s);
  URL_COMPONENTS parts{};
  parts.dwStructSize = sizeof(parts);
  wchar_t host[256] = {}, path[2048] = {}, extra[2048] = {};
  parts.lpszHostName = host;
  parts.dwHostNameLength = DWORD(std::size(host));
  parts.lpszUrlPath = path;
  parts.dwUrlPathLength = DWORD(std::size(path));
  parts.lpszExtraInfo = extra;
  parts.dwExtraInfoLength = DWORD(std::size(extra));
  if (!WinHttpCrackUrl(w.c_str(), 0, 0, &parts)) return url;
  url.ok = true;
  url.secure = parts.nScheme == INTERNET_SCHEME_HTTPS;
  url.host = host;
  url.port = parts.nPort;
  url.path = std::wstring(path) + extra;
  return url;
}

// mk9-lauta (2026-11-11): the address a name like the lobby's carries ("107-172-143-35.sslip.io" -> "107.172.143.35");
// "" for any other name. Some providers' DNS (Claro's, a player's diagnosis: WinHTTP 12007) does not answer for
// sslip.io: the game then goes to that address without asking the DNS.
std::wstring AddressInName(const std::wstring& host) {
  std::wstring out;
  size_t i = 0;
  for (int part = 0; part < 4; ++part) {
    size_t digits = 0;
    unsigned value = 0;
    while (i < host.size() && host[i] >= L'0' && host[i] <= L'9' && digits < 3) {
      value = value * 10 + unsigned(host[i] - L'0');
      ++i;
      ++digits;
    }
    if (digits == 0 || value > 255 || i >= host.size() || host[i] != (part < 3 ? L'-' : L'.')) return {};
    ++i;
    out += std::to_wstring(value);
    if (part < 3) out += L'.';
  }
  return out;
}


// mk9-lauta (2026-11-12): the lobby at its address with the name kept, on every Windows. A player on 0.5.0 still had
// "dns" (12007): WINHTTP_OPTION_RESOLUTION_HOSTNAME is not in every Windows. Instead WinHTTP goes through a proxy of
// this game's own on 127.0.0.1: it asks it for the name (CONNECT name:443, or an absolute http:// URL), so it never
// asks the DNS; the proxy connects to the address the name carries (AddressInName; no other name) and passes the
// bytes as they are. TLS stays WinHTTP's, end to end: the server name (SNI), the certificate's check and Host.
std::string Narrow(const std::wstring& w) { return std::string(w.begin(), w.end()); }  // ASCII names and numbers

bool SendAll(SOCKET socket, const char* data, size_t size) {
  while (size) {
    const int n = send(socket, data, int(std::min<size_t>(size, 1 << 16)), 0);
    if (n <= 0) return false;
    data += n;
    size -= size_t(n);
  }
  return true;
}

// One way of a tunnel: what 'from' sends goes to 'to'; at the end 'to' is told nothing more comes.
void Pass(SOCKET from, SOCKET to) {
  char buffer[16384];
  for (;;) {
    const int n = recv(from, buffer, int(sizeof(buffer)), 0);
    if (n <= 0 || !SendAll(to, buffer, size_t(n))) break;
  }
  shutdown(to, SD_SEND);
}

void Refuse(SOCKET client, const char* why) {
  REXLOG_WARN("[lobby] the local proxy refused a request: {}", why);
  static const char kAnswer[] = "HTTP/1.1 502 Bad Gateway\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
  SendAll(client, kAnswer, sizeof(kAnswer) - 1);
  closesocket(client);
}

void ServeProxy(SOCKET client) {
  std::string head;
  char buffer[4096];
  while (head.find("\r\n\r\n") == std::string::npos && head.size() < 16384) {
    const int n = recv(client, buffer, int(sizeof(buffer)), 0);
    if (n <= 0) {
      closesocket(client);
      return;
    }
    head.append(buffer, size_t(n));
  }
  const size_t line_end = head.find("\r\n");
  if (head.find("\r\n\r\n") == std::string::npos || line_end == std::string::npos) return Refuse(client, "no header");
  const std::string line = head.substr(0, line_end);
  const size_t a = line.find(' '), b = a == std::string::npos ? a : line.find(' ', a + 1);
  if (b == std::string::npos) return Refuse(client, "a request line without a target");
  const std::string method = line.substr(0, a), target = line.substr(a + 1, b - a - 1), version = line.substr(b + 1);
  const bool tunnel = method == "CONNECT";
  std::string authority = target, path = "/";
  uint16_t port = tunnel ? 443 : 80;
  if (!tunnel) {
    if (target.rfind("http://", 0) != 0) return Refuse(client, "not an http:// URL");
    authority = target.substr(7);
    if (const size_t slash = authority.find('/'); slash != std::string::npos) {
      path = authority.substr(slash);
      authority.resize(slash);
    }
  }
  if (const size_t colon = authority.rfind(':'); colon != std::string::npos) {
    port = uint16_t(std::strtoul(authority.c_str() + colon + 1, nullptr, 10));
    authority.resize(colon);
  }
  const std::string address = Narrow(AddressInName(std::wstring(authority.begin(), authority.end())));
  if (address.empty() || port == 0) return Refuse(client, "a name with no address in it");
  sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_port = htons(port);
  SOCKET server = INVALID_SOCKET;
  if (inet_pton(AF_INET, address.c_str(), &to.sin_addr) != 1 ||
      (server = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)) == INVALID_SOCKET ||
      connect(server, reinterpret_cast<const sockaddr*>(&to), int(sizeof(to))) != 0) {
    const int error = WSAGetLastError();
    if (server != INVALID_SOCKET) closesocket(server);
    REXLOG_WARN("[lobby] the local proxy could not reach {}:{} (Winsock error {})", address, port, error);
    return Refuse(client, "the address did not answer");
  }
  bool ok;
  if (tunnel) {
    static const char kOpen[] = "HTTP/1.1 200 Connection established\r\n\r\n";
    const std::string rest = head.substr(head.find("\r\n\r\n") + 4);
    ok = SendAll(client, kOpen, sizeof(kOpen) - 1) && SendAll(server, rest.data(), rest.size());
  } else {
    const std::string request = method + " " + path + " " + version + head.substr(line_end);
    ok = SendAll(server, request.data(), request.size());
  }
  if (ok) {
    std::thread up([client, server] { Pass(client, server); });
    Pass(server, client);
    up.join();
  }
  closesocket(server);
  closesocket(client);
}

// The proxy's "127.0.0.1:<port>" (started the first time), or "" when it could not start.
std::wstring LocalProxy() {
  static std::mutex mutex;
  static uint16_t port = 0;
  static bool failed = false;
  std::lock_guard<std::mutex> lock(mutex);
  if (!port && !failed) {
    WSADATA data;
    SOCKET listener = WSAStartup(MAKEWORD(2, 2), &data) == 0 ? socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)
                                                               : INVALID_SOCKET;
    sockaddr_in at{};
    at.sin_family = AF_INET;
    at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int size = int(sizeof(at));
    if (listener == INVALID_SOCKET || bind(listener, reinterpret_cast<const sockaddr*>(&at), size) != 0 ||
        listen(listener, 8) != 0 || getsockname(listener, reinterpret_cast<sockaddr*>(&at), &size) != 0) {
      REXLOG_ERROR("[lobby] the local proxy could not start (Winsock error {})", WSAGetLastError());
      if (listener != INVALID_SOCKET) closesocket(listener);
      failed = true;
    } else {
      port = ntohs(at.sin_port);
      std::thread([listener] {
        for (;;) {
          const SOCKET client = accept(listener, nullptr, nullptr);
          if (client == INVALID_SOCKET) return;
          std::thread(ServeProxy, client).detach();
        }
      }).detach();
      REXLOG_INFO("[lobby] local proxy on 127.0.0.1:{}: the lobby's connections go to its address (no DNS)", port);
    }
  }
  return port ? L"127.0.0.1:" + std::to_wstring(port) : std::wstring();
}

// A WinHTTP session: as always, or (by_address) through the local proxy.
HINTERNET OpenSession(bool by_address) {
  if (by_address) {
    const std::wstring proxy = LocalProxy();
    if (!proxy.empty()) {
      return WinHttpOpen(L"mk9-online/1.0", WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy.c_str(), WINHTTP_NO_PROXY_BYPASS, 0);
    }
  }
  return WinHttpOpen(L"mk9-online/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                     WINHTTP_NO_PROXY_BYPASS, 0);
}

// What a failed connection was, for the screens: "dns" (the name not found), "connect" (no answer, refused: a firewall,
// an antivirus, the provider), "timeout", "tls" (the secure connection: the PC's date, its certificates), "http" (the
// server answered something else), "other".
std::string Why(DWORD error, DWORD status) {
  switch (error) {
    case ERROR_WINHTTP_NAME_NOT_RESOLVED: return "dns";
    case ERROR_WINHTTP_CANNOT_CONNECT:
    case ERROR_WINHTTP_CONNECTION_ERROR: return "connect";
    case ERROR_WINHTTP_TIMEOUT: return "timeout";
    case ERROR_WINHTTP_SECURE_FAILURE:
    case ERROR_WINHTTP_SECURE_INVALID_CA:
    case ERROR_WINHTTP_SECURE_CERT_DATE_INVALID:
    case ERROR_WINHTTP_SECURE_CERT_CN_INVALID:
    case ERROR_WINHTTP_SECURE_CERT_REV_FAILED:
    case ERROR_WINHTTP_SECURE_CHANNEL_ERROR:
    case ERROR_WINHTTP_SECURE_INVALID_CERT:
    case ERROR_WINHTTP_SECURE_CERT_REVOKED:
    case ERROR_WINHTTP_SECURE_CERT_WRONG_USAGE: return "tls";
    default: break;
  }
  if (status && status != 101) return "http";
  return "other";
}
#else
// mk9-lauta (2026-11-13): Linux. The lobby's URL (ws:// or wss://): its parts.
struct Url {
  bool ok = false, secure = false;
  std::string host, path;  // path with its query
  long port = 0;
};

Url Parse(const std::string& text) {
  Url url;
  const size_t colon = text.find("://");
  if (colon == std::string::npos) return url;
  const std::string scheme = text.substr(0, colon);
  if (scheme == "wss" || scheme == "https") {
    url.secure = true;
  } else if (scheme != "ws" && scheme != "http") {
    return url;
  }
  const size_t host_at = colon + 3;
  size_t path_at = text.find_first_of("/?", host_at);
  if (path_at == std::string::npos) path_at = text.size();
  std::string authority = text.substr(host_at, path_at - host_at);
  url.path = path_at < text.size() ? text.substr(path_at) : "/";
  if (url.path[0] == '?') url.path = "/" + url.path;
  url.port = url.secure ? 443 : 80;
  if (const size_t c = authority.rfind(':'); c != std::string::npos) {
    url.port = std::strtol(authority.c_str() + c + 1, nullptr, 10);
    authority.resize(c);
  }
  url.host = authority;
  url.ok = !url.host.empty() && url.port > 0 && url.port < 65536;
  return url;
}

// The address a name like the lobby's carries ("107-172-143-35.sslip.io" -> "107.172.143.35"); "" for any other name
// (lobby.cpp's Windows AddressInName, in bytes).
std::string AddressInName(const std::string& host) {
  std::string out;
  size_t i = 0;
  for (int part = 0; part < 4; ++part) {
    size_t digits = 0;
    unsigned value = 0;
    while (i < host.size() && host[i] >= '0' && host[i] <= '9' && digits < 3) {
      value = value * 10 + unsigned(host[i] - '0');
      ++i;
      ++digits;
    }
    if (digits == 0 || value > 255 || i >= host.size() || host[i] != (part < 3 ? '-' : '.')) return {};
    ++i;
    out += std::to_string(value);
    if (part < 3) out += '.';
  }
  return out;
}

// The URL of a GET on the lobby's host (its /ice): the same scheme as the lobby's, http(s).
std::string HttpUrl(const Url& url, const std::string& path) {
  return std::string(url.secure ? "https://" : "http://") + url.host + ":" + std::to_string(url.port) + path;
}
#endif

class Client {
 public:
  // The room this game hosts, as its message for the lobby (null: none), said now and at every new link.
  void Host(json message) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      host_ = std::move(message);
      host_said_ = Clock::now();
      host_wrong_ = {};
      if (!running_) return;
      PushLocked(host_.is_null() ? json{{"t", "unhost"}} : host_);
    }
    send_cv_.notify_one();
  }

  uint32_t Links() const { return links_.load(std::memory_order_relaxed); }
  bool Fragile() const { return fragile_.load(std::memory_order_relaxed); }

  void Start(const std::string& name) {
    std::unique_lock<std::mutex> lock(mutex_);
    wanted_name_ = name;
    if (running_) {
      lock.unlock();
      Send({{"t", "name"}, {"name", name}});
      return;
    }
    running_ = true;
    stopping_ = false;
    state_.link = Link::kConnecting;
    ++state_.version;
    worker_ = std::thread([this] { Run(); });
    sender_ = std::thread([this] { SendLoop(); });
  }

  void Stop() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!running_) return;
      stopping_ = true;
    }
    send_cv_.notify_all();
    CloseSocket();
    if (worker_.joinable()) worker_.join();
    if (sender_.joinable()) sender_.join();
    std::lock_guard<std::mutex> lock(mutex_);
    running_ = false;
    host_ = nullptr;
    state_.link = Link::kOff;
    state_.up = false;
    ++state_.version;
  }

  State Snapshot() {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_;
  }

  // mutex_ held: a message for the sending thread.
  void PushLocked(const json& message) {
    outbox_.push_back(message.dump(-1, ' ', false, json::error_handler_t::replace));
    if (outbox_.size() > 64) outbox_.pop_front();
  }

  // mutex_ held: the join of the room this game is a guest of: the one joined, else its profile room's guest "pf".
  json JoinLocked() const {
    if (!guest_room_.empty()) return {{"t", "join"}, {"room", guest_room_}, {"id", guest_id_}};
    return {{"t", "join"}, {"room", pf_room_}, {"id", pf_room_.empty() ? "" : "pf"}};
  }

  void Send(const json& message) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!running_) return;
      // what was asked while offline goes once the link is up; a hello is said at each connection anyway
      outbox_.push_back(message.dump(-1, ' ', false, json::error_handler_t::replace));
      if (outbox_.size() > 64) outbox_.pop_front();
    }
    send_cv_.notify_one();
  }

  void SetCountry(const std::string& country) {
    std::string name;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (country_ == country) return;
      country_ = country;
      name = wanted_name_;
      if (!running_ || name.empty()) return;
    }
    Send({{"t", "name"}, {"name", name}, {"country", country}});
  }

  bool PollEvent(Event* event) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (events_.empty()) return false;
    *event = std::move(events_.front());
    events_.pop_front();
    return true;
  }

  bool PollIce(Event* event) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (ice_.empty()) return false;
    *event = std::move(ice_.front());
    ice_.pop_front();
    return true;
  }

  // mk9-lauta (2026-11-11): the profiles' messages (profiles.h), apart.
  bool PollProfile(Event* event) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (profiles_.empty()) return false;
    *event = std::move(profiles_.front());
    profiles_.pop_front();
    return true;
  }

  // The room this game is a guest of (the room's flow: "" leaves it). mk9-lauta (2026-11-11): kept, so a link that
  // comes back joins it again, and with none the game is the guest of its own profile room (profiles.h).
  void Join(const std::string& room, const std::string& id) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      guest_room_ = room;
      guest_id_ = id;
      if (!running_) return;
      PushLocked(JoinLocked());
    }
    send_cv_.notify_one();
  }

  // mk9-lauta (2026-11-13): the room's STUN and TURN servers, which a player behind a provider's NAT needs to reach
  // the other one at all (the relay). The session's game asked for them as it started, while its first try at the
  // lobby was still finding out that the DNS does not know the lobby's name (Claro and others): /ice went by name,
  // failed, and the session ran with no STUN and no TURN ("STUN none, 0 TURN server(s)": 30 s of "path not yet",
  // "se fue de la sesión" on the other side). Now /ice goes to the lobby's address too when the name is not found
  // (the game that relaunched it says so from the start: mk9_lobby_by_address), tries again once, and the last
  // answer that came is kept for when none does (Cloudflare's credentials last 12 hours; the lobby keeps an answer
  // an hour).
#if defined(_WIN32)
  json IceServers() {
    static const bool by_address_from_start = REXCVAR_GET(mk9_lobby_by_address);
    if (by_address_from_start) g_by_address = true;
    const Url url = Parse(REXCVAR_GET(mk9_lobby_url));
    if (!url.ok) return json::array();
    const std::wstring address = AddressInName(url.host);
    std::string why;
    for (int attempt = 0; attempt < 2; ++attempt) {
      if (attempt) std::this_thread::sleep_for(std::chrono::seconds(1));
      DWORD error = 0;
      json out = FetchIce(url, g_by_address, &error);
      if (!out.empty()) return KeepIce(out);
      if (!g_by_address && !address.empty() && FallsBackToAddress(Why(error, 0))) {
        out = FetchIce(url, true, &error);
        if (!out.empty()) {
          g_by_address = true;
          REXLOG_WARN("[ice] this connection's DNS does not find the lobby's name: its STUN and TURN servers asked "
                      "at its address");
          return KeepIce(out);
        }
      }
      why = error ? Why(error, 0) : "no answer";
    }
    json kept = KeptIce();
    REXLOG_WARN("[ice] the lobby did not give its STUN and TURN servers ({}): {}", why,
                kept.empty() ? "none (the connection may not go through)" : "the ones kept from before");
    return kept;
  }
#else
  json IceServers() {
    static const bool by_address_from_start = REXCVAR_GET(mk9_lobby_by_address);
    if (by_address_from_start) g_by_address = true;
    const Url url = Parse(REXCVAR_GET(mk9_lobby_url));
    if (!url.ok) return json::array();
    const std::string address = AddressInName(url.host);
    std::string why;
    for (int attempt = 0; attempt < 2; ++attempt) {
      if (attempt) std::this_thread::sleep_for(std::chrono::seconds(1));
      std::string kind;
      json out = FetchIce(url, g_by_address && !address.empty() ? address : std::string(), &kind);
      if (!out.empty()) return KeepIce(out);
      if (!g_by_address && !address.empty() && FallsBackToAddress(kind)) {
        out = FetchIce(url, address, &kind);
        if (!out.empty()) {
          g_by_address = true;
          REXLOG_WARN("[ice] this connection's DNS does not find the lobby's name: its STUN and TURN servers asked "
                      "at its address");
          return KeepIce(out);
        }
      }
      why = kind.empty() ? "no answer" : kind;
    }
    json kept = KeptIce();
    REXLOG_WARN("[ice] the lobby did not give its STUN and TURN servers ({}): {}", why,
                kept.empty() ? "none (the connection may not go through)" : "the ones kept from before");
    return kept;
  }
#endif

 private:
#if defined(_WIN32)
  // One GET of the lobby's /ice (by name, or by_address through the local proxy): the servers, or an empty array
  // (error: WinHTTP's error, 0 when the answer was not a list).
  json FetchIce(const Url& url, bool by_address, DWORD* error) {
    *error = 0;
    HINTERNET session = OpenSession(by_address);
    if (!session) {
      *error = GetLastError();
      return json::array();
    }
    WinHttpSetTimeouts(session, 5000, 5000, 5000, 5000);
    json out = json::array();
    if (HINTERNET connect = WinHttpConnect(session, url.host.c_str(), url.port, 0)) {
      if (HINTERNET request = WinHttpOpenRequest(connect, L"GET", L"/ice", nullptr, WINHTTP_NO_REFERER,
                                                 WINHTTP_DEFAULT_ACCEPT_TYPES, url.secure ? WINHTTP_FLAG_SECURE : 0)) {
        if (WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(request, nullptr)) {
          std::string body;
          DWORD available = 0;
          while (WinHttpQueryDataAvailable(request, &available) && available) {
            std::string chunk(available, '\0');
            DWORD read = 0;
            if (!WinHttpReadData(request, chunk.data(), available, &read) || !read) break;
            body.append(chunk.data(), read);
          }
          out = json::parse(body, nullptr, false);
          if (!out.is_array()) out = json::array();
        } else {
          *error = GetLastError();
        }
        WinHttpCloseHandle(request);
      } else {
        *error = GetLastError();
      }
      WinHttpCloseHandle(connect);
    } else {
      *error = GetLastError();
    }
    WinHttpCloseHandle(session);
    return out;
  }

  // The last /ice answer that came, kept beside the game (cache\ice_servers.json) with when it came.
  static std::filesystem::path IceFile() {
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    return std::filesystem::path(exe).parent_path() / L"cache" / L"ice_servers.json";
  }

  json KeepIce(const json& servers) {
    std::error_code ec;
    std::filesystem::create_directories(IceFile().parent_path(), ec);
    const json kept = {{"at", int64_t(std::time(nullptr))}, {"servers", servers}};
    if (std::FILE* f = _wfopen(IceFile().c_str(), L"wb")) {
      const std::string text = kept.dump(-1, ' ', false, json::error_handler_t::replace);
      std::fwrite(text.data(), 1, text.size(), f);
      std::fclose(f);
    }
    return servers;
  }

  json KeptIce() {
    std::FILE* f = _wfopen(IceFile().c_str(), L"rb");
    if (!f) return json::array();
    std::string text;
    char buffer[4096];
    for (size_t n; (n = std::fread(buffer, 1, sizeof(buffer), f)) > 0;) text.append(buffer, n);
    std::fclose(f);
    const json kept = json::parse(text, nullptr, false);
    if (!kept.is_object() || !kept.contains("at") || !kept.contains("servers")) return json::array();
    const int64_t age = int64_t(std::time(nullptr)) - kept.value("at", int64_t(0));
    if (age < 0 || age > 10 * 3600 || !kept["servers"].is_array()) return json::array();
    return kept["servers"];
  }
#else
  // One GET of the lobby's /ice (address: at that address with the name kept; "" by name): the servers, or an empty
  // array (kind: what failed, "" when the answer was not a list).
  json FetchIce(const Url& url, const std::string& address, std::string* kind) {
    kind->clear();
    net::HttpOptions options;
    options.resolve_address = address;
    options.timeout_ms = 5000;
    options.connect_timeout_ms = 5000;
    std::string body;
    const net::HttpResult r = net::HttpGetText(HttpUrl(url, "/ice"), options, &body, 1u << 20);
    if (!r.ok) {
      *kind = r.kind;
      return json::array();
    }
    json out = json::parse(body, nullptr, false);
    return out.is_array() ? out : json::array();
  }

  // The last /ice answer that came, kept beside the game (cache/ice_servers.json) with when it came.
  static std::filesystem::path IceFile() { return platform::ExeDir() / "cache" / "ice_servers.json"; }

  json KeepIce(const json& servers) {
    std::error_code ec;
    std::filesystem::create_directories(IceFile().parent_path(), ec);
    const json kept = {{"at", int64_t(std::time(nullptr))}, {"servers", servers}};
    if (std::FILE* f = platform::OpenFile(IceFile(), "wb")) {
      const std::string text = kept.dump(-1, ' ', false, json::error_handler_t::replace);
      std::fwrite(text.data(), 1, text.size(), f);
      std::fclose(f);
    }
    return servers;
  }

  json KeptIce() {
    std::FILE* f = platform::OpenFile(IceFile(), "rb");
    if (!f) return json::array();
    std::string text;
    char buffer[4096];
    for (size_t n; (n = std::fread(buffer, 1, sizeof(buffer), f)) > 0;) text.append(buffer, n);
    std::fclose(f);
    const json kept = json::parse(text, nullptr, false);
    if (!kept.is_object() || !kept.contains("at") || !kept.contains("servers")) return json::array();
    const int64_t age = int64_t(std::time(nullptr)) - kept.value("at", int64_t(0));
    if (age < 0 || age > 10 * 3600 || !kept["servers"].is_array()) return json::array();
    return kept["servers"];
  }
#endif


 private:
  void Run() {
    int retry_s = 1;
    while (!Stopping()) {
      Down(Link::kConnecting);
      bool lasted = false;
      if (Connect()) {
        std::string name, country;
        {
          std::lock_guard<std::mutex> lock(mutex_);
          name = wanted_name_;
          country = country_;
          heard_ = up_at_ = Clock::now();
          asked_ = false;
          got_ = got_bytes_ = 0;
          drop_why_.clear();
        }
        json hello = {{"t", "hello"}, {"v", 2}, {"sub", true}, {"name", name}};
        if (!country.empty()) hello["country"] = country;
        SendNow(hello);
        // mk9-lauta (2026-11-11): a new link is nobody's guest: the room's join again (the profile room's comes with
        // the lobby's "me", once it has said the name). mk9-lauta (2026-12-23): and nobody's host
        json join, host;
        {
          std::lock_guard<std::mutex> lock(mutex_);
          if (!guest_room_.empty()) join = JoinLocked();
          host = host_;
          host_said_ = Clock::now();
          host_wrong_ = {};
        }
        if (!join.is_null()) SendNow(join);
        if (!host.is_null()) SendNow(host);
        {
          std::lock_guard<std::mutex> lock(mutex_);
          ready_ = state_.up = true;  // what was waiting goes after those
          state_.link = Link::kOnline;
          ++state_.version;
        }
        links_.fetch_add(1, std::memory_order_relaxed);
        send_cv_.notify_one();
        const std::string why = ReceiveLoop();
        CloseSocket();
        lasted = Fell(why);
      }
      if (Stopping()) break;
      Down(Link::kRetrying);
      // one that had lasted comes back at once (not everybody's at the same instant: the lobby itself may have started
      // again); one that does not come, or falls right away, waits more each time
      int wait_ms = retry_s * 1000;
      if (lasted) {
        retry_s = 1;
        wait_ms = 100 + int(std::random_device{}() % 600);
      } else {
        retry_s = std::min(retry_s * 2, 30);
      }
      for (; wait_ms > 0 && !Stopping(); wait_ms -= 100) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
  }

  // No link: the screens are told, but for the first seconds of one that fell (kGrace).
  void Down(Link link) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_.link == link || (state_.link == Link::kOnline && Clock::now() - down_at_ < kGrace)) return;
    state_.link = link;
    ++state_.version;
  }

  // The link that was up fell: into the log with why. true: it had lasted.
  bool Fell(const std::string& why) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto now = Clock::now();
    ready_ = state_.up = false;
    ++state_.version;
    down_at_ = now;
    if (stopping_) return false;
    const auto seconds = [](Clock::duration d) { return std::chrono::duration<double>(d).count(); };
    REXLOG_WARN("[lobby] the connection fell after {:.1f} s ({}; {} messages, {} bytes received, the last {:.1f} s "
                "before): connecting again", seconds(now - up_at_), drop_why_.empty() ? why : drop_why_, got_, got_bytes_,
                seconds(now - heard_));
    // twice in three minutes: a network that cuts it (by its time, by what goes through it, by a big message)
    if (last_fall_ != Clock::time_point{} && now - last_fall_ < std::chrono::minutes(3) && !fragile_.exchange(true)) {
      REXLOG_WARN("[lobby] this connection keeps falling: no pictures through it from now on");
    }
    last_fall_ = now;
    return now - up_at_ >= kLasted;
  }

#if defined(_WIN32)
  bool Connect() {
    const std::string text = REXCVAR_GET(mk9_lobby_url);
    const Url url = Parse(text);
    if (!url.ok) {
      static bool warned = false;
      if (!warned) REXLOG_ERROR("[lobby] mk9_lobby_url is not a ws:// or wss:// URL: {}", text);
      warned = true;
      return false;
    }
    const std::wstring address = AddressInName(url.host);
    static const bool by_address_from_start = REXCVAR_GET(mk9_lobby_by_address);
    if (by_address_from_start && !address.empty()) g_by_address = true;
    if (Attempt(text, url, address, g_by_address)) return true;
    // the name not found: its address straight away (the provider's DNS), and from now on. mk9-lauta (2026-12-09):
    // also when the name's connection does not open or answer ("connect", "timeout": WinHTTP 12029 for several
    // players of 1.4.4 with the lobby up): a DNS that hides the name gives 0.0.0.0, a web filter may stop it by name
    if (!g_by_address && !address.empty() && FallsBackToAddress(LastWhy()) && Attempt(text, url, address, true)) {
      g_by_address = true;
      REXLOG_WARN("[lobby] {} could not be reached by its name: connected to its address, {}", text,
                  std::string(address.begin(), address.end()));
      return true;
    }
    return false;
  }

  std::string LastWhy() {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_.link_error;
  }

  // One try at the lobby: by name, or (by_address) at the name's address with the name kept for TLS and Host.
  bool Attempt(const std::string& text, const Url& url, const std::wstring& address, bool by_address) {
    HINTERNET session = OpenSession(by_address && !address.empty());
    if (!session) return false;
    WinHttpSetTimeouts(session, 8000, 8000, 8000, 0);  // receiving waits as long as it takes (the pings keep it alive)
    HINTERNET connect = WinHttpConnect(session, url.host.c_str(), url.port, 0);
    HINTERNET request = connect ? WinHttpOpenRequest(connect, L"GET", url.path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                                     WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                     url.secure ? WINHTTP_FLAG_SECURE : 0)
                                : nullptr;
    HINTERNET socket = nullptr;
    const bool address_set = by_address && !address.empty();
    // mk9-lauta (2026-11-11): the failing call's error, taken at once (closing a handle may change it), and why in
    // words for the screens (a player with no lobby sees the cause and what to try)
    DWORD error = connect ? 0 : GetLastError(), status = 0;
    if (request && WinHttpSetOption(request, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0) &&
        WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(request, nullptr)) {
      DWORD size = sizeof(status);
      WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                          &status, &size, WINHTTP_NO_HEADER_INDEX);
      if (status == 101) socket = WinHttpWebSocketCompleteUpgrade(request, 0);
      if (!socket && status == 101) error = GetLastError();
    } else if (!error) {
      error = GetLastError();
    }
    if (request) WinHttpCloseHandle(request);
    if (!socket) {
      const std::string why = Why(error, status);
      {
        std::lock_guard<std::mutex> lock(mutex_);
        if (state_.link_error != why || state_.link_code != error) {
          state_.link_error = why;
          state_.link_code = error;
          state_.link_status = status;
          ++state_.version;
          REXLOG_WARN("[lobby] could not reach {}{} ({}: WinHTTP error {}, HTTP status {}): trying again", text,
                      address_set ? " at its address" : "", why, error, status);
        }
      }
      if (connect) WinHttpCloseHandle(connect);
      WinHttpCloseHandle(session);
      return false;
    }
    {
      std::lock_guard<std::mutex> lock(socket_mutex_);
      session_ = session;
      connect_ = connect;
      socket_ = socket;
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      state_.link_error.clear();
      state_.link_code = state_.link_status = 0;
    }
    REXLOG_INFO("[lobby] connected to {}{}", text, address_set ? " (at its address: no DNS)" : "");
    return true;
  }
#else
  bool Connect() {
    const std::string text = REXCVAR_GET(mk9_lobby_url);
    const Url url = Parse(text);
    if (!url.ok) {
      static bool warned = false;
      if (!warned) REXLOG_ERROR("[lobby] mk9_lobby_url is not a ws:// or wss:// URL: {}", text);
      warned = true;
      return false;
    }
    const std::string address = AddressInName(url.host);
    static const bool by_address_from_start = REXCVAR_GET(mk9_lobby_by_address);
    if (by_address_from_start && !address.empty()) g_by_address = true;
    if (Attempt(text, address, g_by_address)) return true;
    // the name not found or not answering: its address straight away, and from now on (see the Windows side)
    if (!g_by_address && !address.empty() && FallsBackToAddress(LastWhy()) && Attempt(text, address, true)) {
      g_by_address = true;
      REXLOG_WARN("[lobby] {} could not be reached by its name: connected to its address, {}", text, address);
      return true;
    }
    return false;
  }

  std::string LastWhy() {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_.link_error;
  }

  // One try at the lobby: by name, or (by_address) at the name's address with the name kept for TLS and Host.
  bool Attempt(const std::string& text, const std::string& address, bool by_address) {
    const bool address_set = by_address && !address.empty();
    net::HttpOptions options;
    options.resolve_address = address_set ? address : std::string();
    options.connect_timeout_ms = 8000;
    net::HttpResult r;
    std::shared_ptr<net::WebSocket> socket = net::WebSocket::Connect(text, options, &r);
    if (!socket) {
      const std::string why = r.kind.empty() ? "other" : r.kind;
      {
        std::lock_guard<std::mutex> lock(mutex_);
        if (state_.link_error != why || state_.link_code != uint32_t(r.code)) {
          state_.link_error = why;
          state_.link_code = uint32_t(r.code);
          state_.link_status = uint32_t(r.status);
          ++state_.version;
          REXLOG_WARN("[lobby] could not reach {}{} ({}: curl error {}, HTTP status {}: {}): trying again", text,
                      address_set ? " at its address" : "", why, r.code, r.status, r.text);
        }
      }
      return false;
    }
    {
      std::lock_guard<std::mutex> lock(socket_mutex_);
      socket_ = std::move(socket);
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      state_.link_error.clear();
      state_.link_code = state_.link_status = 0;
    }
    REXLOG_INFO("[lobby] connected to {}{}", text, address_set ? " (at its address: no DNS)" : "");
    return true;
  }
#endif

#if defined(_WIN32)
  void CloseSocket() {
    std::lock_guard<std::mutex> lock(socket_mutex_);
    if (socket_) {
      WinHttpCloseHandle(socket_);  // abortive: a receive waiting on it returns at once
      socket_ = nullptr;
    }
    if (connect_) WinHttpCloseHandle(connect_);
    if (session_) WinHttpCloseHandle(session_);
    connect_ = session_ = nullptr;
  }

  // Until the link is over: why.
  std::string ReceiveLoop() {
    std::string message;
    std::vector<char> buffer(64 * 1024);
    for (;;) {
      HINTERNET socket;
      {
        std::lock_guard<std::mutex> lock(socket_mutex_);
        socket = socket_;
      }
      if (!socket) return "closed here";
      DWORD read = 0;
      WINHTTP_WEB_SOCKET_BUFFER_TYPE type{};
      if (const DWORD error = WinHttpWebSocketReceive(socket, buffer.data(), DWORD(buffer.size()), &read, &type);
          error != NO_ERROR) {
        return fmt::format("WinHTTP error {}", error);
      }
      if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) return "the lobby closed it";
      Heard(read);
      message.append(buffer.data(), read);
      if (message.size() > 256 * 1024) return "a message too long";
      if (type == WINHTTP_WEB_SOCKET_UTF8_FRAGMENT_BUFFER_TYPE || type == WINHTTP_WEB_SOCKET_BINARY_FRAGMENT_BUFFER_TYPE)
        continue;
      OnMessage(message);
      message.clear();
    }
  }
#else
  void CloseSocket() {
    std::shared_ptr<net::WebSocket> socket;
    {
      std::lock_guard<std::mutex> lock(socket_mutex_);
      socket = std::move(socket_);
      socket_.reset();
    }
    if (socket) socket->Abort();  // a receive waiting on it returns at once; it goes when its last user lets go
  }

  // Until the link is over: why.
  std::string ReceiveLoop() {
    std::string message;
    for (;;) {
      std::shared_ptr<net::WebSocket> socket;
      {
        std::lock_guard<std::mutex> lock(socket_mutex_);
        socket = socket_;
      }
      if (!socket) return "closed here";
      if (!socket->Receive(&message, 256 * 1024)) return socket->Why();
      Heard(message.size());
      OnMessage(message);
      message.clear();
    }
  }
#endif

  // Something came through the link: it is alive.
  void Heard(size_t bytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    heard_ = Clock::now();
    asked_ = false;
    got_bytes_ += bytes;
  }

  // mutex_ held: the open room this game hosts is not in the lobby's list as it should be (what it said got lost with a
  // link, or a quick match took the room and never came), for a while now: said again.
  bool UnlistedLocked(Clock::time_point now) {
    if (host_.is_null() || !host_.value("open", false)) return false;
    const std::string code = host_.value("room", ""), status = host_.value("status", "");
    const bool right = std::any_of(state_.rooms.begin(), state_.rooms.end(), [&](const lobby::Room& r) {
      return r.code == code && r.playing == (status == "playing");
    });
    if (right) {
      host_wrong_ = {};
      return false;
    }
    if (host_wrong_ == Clock::time_point{}) host_wrong_ = now;
    if (now - host_wrong_ < kUnlisted || now - host_said_ < kUnlisted) return false;
    host_wrong_ = {};
    host_said_ = now;
    return true;
  }

  // Sends what is queued while the link is up, and watches over it (kQuiet).
  void SendLoop() {
    for (;;) {
      std::string text;
      bool dead = false, queued = false;
      {
        std::unique_lock<std::mutex> lock(mutex_);
        send_cv_.wait_for(lock, std::chrono::seconds(1), [this] { return stopping_ || (!outbox_.empty() && ready_); });
        if (stopping_) return;
        const auto now = Clock::now();
        const bool room = !guest_room_.empty() || !host_.is_null();
        if (!ready_) {
          if (state_.link == Link::kOnline && now - down_at_ > kGrace) {
            state_.link = Link::kRetrying;
            ++state_.version;
          }
        } else if (asked_ && now - asked_at_ > (room ? kNoAnswerInRoom : kNoAnswer)) {
          dead = true;
          drop_why_ = "it went silent: no answer to a ping";
        } else if (!asked_ && now - heard_ > (room ? kQuietInRoom : kQuiet)) {
          asked_ = true;
          asked_at_ = now;
          text = R"({"t":"ping"})";
        } else if (UnlistedLocked(now)) {
          REXLOG_INFO("[lobby] the room {} is not in the list as it should: said again", host_.value("room", ""));
          text = host_.dump(-1, ' ', false, json::error_handler_t::replace);
        } else if (!outbox_.empty()) {
          text = std::move(outbox_.front());
          outbox_.pop_front();
          queued = true;
        }
      }
      if (dead) {
        CloseSocket();  // the receiving thread connects again
      } else if (!text.empty() && !SendText(text)) {
        if (queued) {
          std::lock_guard<std::mutex> lock(mutex_);
          outbox_.push_front(std::move(text));  // for the next link
        }
        CloseSocket();
      }
    }
  }

#if defined(_WIN32)
  void SendNow(const json& message) { SendText(message.dump(-1, ' ', false, json::error_handler_t::replace)); }

  bool SendText(const std::string& text) {
    std::lock_guard<std::mutex> lock(socket_mutex_);  // one send at a time; receiving goes on meanwhile
    return socket_ && WinHttpWebSocketSend(socket_, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE,
                                           const_cast<char*>(text.data()), DWORD(text.size())) == NO_ERROR;
  }
#else
  void SendNow(const json& message) { SendText(message.dump(-1, ' ', false, json::error_handler_t::replace)); }

  bool SendText(const std::string& text) {
    std::shared_ptr<net::WebSocket> socket;
    {
      std::lock_guard<std::mutex> lock(socket_mutex_);
      socket = socket_;
    }
    return socket && socket->SendText(text);  // one frame at a time (curl_http.h); receiving goes on meanwhile
  }
#endif

  bool Stopping() {
    std::lock_guard<std::mutex> lock(mutex_);
    return stopping_;
  }

  static std::string Str(const json& m, const char* key) {
    auto it = m.find(key);
    return it != m.end() && it->is_string() ? it->get<std::string>() : std::string();
  }
  static int64_t Int(const json& m, const char* key) {
    auto it = m.find(key);
    return it != m.end() && it->is_number() ? it->get<int64_t>() : 0;
  }

  static std::vector<Room> Rooms(const json& list) {
    std::vector<Room> rooms;
    if (!list.is_array()) return rooms;
    for (const json& r : list) {
      if (!r.is_object()) continue;
      Room room;
      room.code = Str(r, "room");
      room.title = Str(r, "title");
      room.host = Str(r, "host");
      room.country = Str(r, "cc");
      room.playing = Str(r, "status") == "playing";
      room.since = Int(r, "since");
      // twice in the list: its host has a new link and the lobby has not let go of the old one yet (it waits 90 s)
      const auto same = std::find_if(rooms.begin(), rooms.end(), [&](const Room& o) { return o.code == room.code; });
      if (same != rooms.end()) rooms.erase(same);  // (oldest first: the new one's stays)
      rooms.push_back(std::move(room));
    }
    return rooms;
  }

  // A line of the lobby's own, in the chat's words.
  // (mk9-lauta, 2026-11-17: in the player's language, i18n.h)
  static std::string SystemText(const json& m) {
    const std::string kind = Str(m, "kind"), by = Str(m, "by"), name = Str(m, "name");
    const auto tf = [](const char* es, const auto&... args) { return fmt::format(fmt::runtime(i18n::T(es)), args...); };
    if (kind == "ban") return tf("{} baneó a {}", by, name);
    if (kind == "unban") return tf("{} desbaneó a {}", by, name);
    if (kind == "timeout") return tf("{} silenció a {} por {} min", by, name, Int(m, "minutes"));
    if (kind == "notice") return tf("Aviso de {}: {}", by, Str(m, "text"));
    return Str(m, "text");
  }

  void AddLine(ChatLine line) {
    state_.chat.push_back(std::move(line));
    while (state_.chat.size() > kMaxChat) state_.chat.pop_front();
  }

  ChatLine Line(const json& m) {
    ChatLine line;
    line.id = Int(m, "id");
    line.name = Str(m, "name");
    line.country = Str(m, "cc");
    line.text = Str(m, "t") == "sys" ? SystemText(m) : Str(m, "text");
    line.at = Int(m, "at");
    line.staff = m.value("staff", false);
    return line;
  }

  // mk9-lauta (2026-12-11): a field of another type than this release's makes json's value() and get() throw: that
  // message goes, not the game (an exception out of the lobby's thread ended the process with nothing in its log)
  void OnMessage(const std::string& text) {
    try {
      OnMessageJson(text);
    } catch (const std::exception& e) {
      static int told = 0;
      if (told++ < 10) REXLOG_WARN("[lobby] a message could not be read ({}): left out", e.what());
    }
  }

  void OnMessageJson(const std::string& text) {
    json m = json::parse(text, nullptr, false);
    if (!m.is_object()) return;
    const std::string t = Str(m, "t");
    std::lock_guard<std::mutex> lock(mutex_);
    ++got_;
    if (t == "pong") return;
    if (t == "sig") {
      json data = m.value("data", json());
      auto& queue = data.is_object() && data.contains("ice") ? ice_
                    : data.is_object() && data.contains("pf") ? profiles_
                                                               : events_;
      queue.push_back({Event::Kind::kSig, Str(m, "room"), std::move(data)});
      if (queue.size() > 256) queue.pop_front();
      return;
    }
    if (t == "match") {
      events_.push_back({Event::Kind::kMatch, m["room"].is_string() ? m["room"].get<std::string>() : std::string(), {}});
      return;
    }
    if (t == "welcome") {
      state_.online = int(Int(m, "online"));
      state_.rooms = Rooms(m.value("rooms", json::array()));
      const json& notice = m.value("notice", json());
      state_.notice = notice.is_object() ? Str(notice, "text") : std::string();
      state_.chat.clear();
      if (m.contains("history") && m["history"].is_array()) {
        for (const json& line : m["history"]) {
          if (line.is_object()) AddLine(Line(line));
        }
      }
    } else if (t == "me") {
      state_.name = Str(m, "name");
      state_.named = m.value("ok", false);
      state_.name_error = state_.named ? std::string() : Str(m, "error");
      // mk9-lauta (2026-11-11): the name the lobby gave: its profile room (profiles.h), joined while in no room
      if (const std::string room = profiles::RoomOf(state_.name); room != pf_room_) {
        pf_room_ = room;
        REXLOG_INFO("[lobby] the profile asks for {} come to room {}", state_.name, pf_room_);
      }
      if (guest_room_.empty() && !pf_room_.empty()) {
        PushLocked(JoinLocked());
        send_cv_.notify_one();
      }
    } else if (t == "rooms") {
      state_.rooms = Rooms(m.value("rooms", json::array()));
      state_.online = int(Int(m, "online"));
    } else if (t == "online") {
      state_.online = int(Int(m, "n"));
    } else if (t == "chat" || t == "sys") {
      AddLine(Line(m));
    } else if (t == "del") {
      const json& ids = m.value("ids", json::array());
      if (ids.is_array()) {
        for (const json& id : ids) {
          if (!id.is_number()) continue;
          const int64_t gone = id.get<int64_t>();
          state_.chat.erase(std::remove_if(state_.chat.begin(), state_.chat.end(),
                                           [&](const ChatLine& l) { return l.id == gone; }),
                            state_.chat.end());
        }
      }
    } else if (t == "notice") {
      const json& notice = m.value("notice", json());
      state_.notice = notice.is_object() ? Str(notice, "text") : std::string();
    } else if (t == "error") {
      state_.error = Str(m, "text");
    } else {
      return;
    }
    ++state_.version;
  }

  std::mutex mutex_;              // the state, the queues, the flags
  std::condition_variable send_cv_;
  bool running_ = false, stopping_ = false;
  std::string wanted_name_;
  std::string country_;  // this player's, two letters (SetCountry)
  State state_;
  std::deque<std::string> outbox_;
  std::deque<Event> events_, ice_, profiles_;
  std::string guest_room_, guest_id_;  // the room this game joined as its guest ("" none: Join)
  std::string pf_room_;                // this game's profile room (profiles.h; "" until the lobby says the name)
  json host_;                          // the room this game hosts, as said to the lobby (null none: Host)
  Clock::time_point host_said_{}, host_wrong_{};  // when, and since when the list does not have it so
  // the link: said hello (what is queued goes), a ping without its answer yet; since when, last heard, fallen
  bool ready_ = false, asked_ = false;
  Clock::time_point up_at_{}, heard_{}, asked_at_{}, down_at_{}, last_fall_{};
  uint64_t got_ = 0, got_bytes_ = 0;   // the messages and bytes it brought
  std::string drop_why_;               // why this game let go of it ("": it fell by itself)
  std::atomic<uint32_t> links_{0};
  std::atomic<bool> fragile_{false};
  std::thread worker_, sender_;

#if defined(_WIN32)
  std::mutex socket_mutex_;       // the WinHTTP handles
  HINTERNET session_ = nullptr, connect_ = nullptr, socket_ = nullptr;
#else
  std::mutex socket_mutex_;       // the WebSocket (curl_http.h)
  std::shared_ptr<net::WebSocket> socket_;
#endif
};

Client& TheClient() {
  static Client client;
  return client;
}

}  // namespace

// "off" (or "none", or empty in a config file): no lobby at all. An empty value on the command line leaves the default
// in place, so tests that must not reach the real lobby say "off".
bool Configured() {
  const std::string& url = REXCVAR_GET(mk9_lobby_url);
  return !url.empty() && url != "off" && url != "none";
}

void Start(const std::string& name) {
  if (Configured()) TheClient().Start(name);
}
void Stop() { TheClient().Stop(); }
State Snapshot() { return TheClient().Snapshot(); }

void SetName(const std::string& name) { TheClient().Send({{"t", "name"}, {"name", name}}); }
void SetCountry(const std::string& country) { TheClient().SetCountry(country); }
void Chat(const std::string& text) { TheClient().Send({{"t", "chat"}, {"text", text}}); }
void Host(const std::string& room, const std::string& title, bool open, bool playing) {
  TheClient().Host({{"t", "host"}, {"room", room}, {"title", title}, {"open", open}, {"mode", "fight"},
                    {"status", playing ? "playing" : "waiting"}});
}
void Unhost() { TheClient().Host(nullptr); }
uint32_t Links() { return TheClient().Links(); }
bool Fragile() { return TheClient().Fragile(); }
void Join(const std::string& room, const std::string& id) { TheClient().Join(room, id); }
void Quick() { TheClient().Send({{"t", "quick"}, {"mode", "fight"}}); }
void SigToHost(const std::string& room, const nlohmann::json& data) {
  TheClient().Send({{"t", "sig"}, {"room", room}, {"to", "host"}, {"data", data}});
}
void SigToGuest(const std::string& room, const std::string& id, const nlohmann::json& data) {
  TheClient().Send({{"t", "sig"}, {"room", room}, {"to", "guest"}, {"id", id}, {"data", data}});
}
bool PollEvent(Event* event) { return TheClient().PollEvent(event); }
bool PollIce(Event* event) { return TheClient().PollIce(event); }
bool PollProfile(Event* event) { return TheClient().PollProfile(event); }
nlohmann::json IceServers() { return TheClient().IceServers(); }
bool ByAddress() { return g_by_address.load(); }

}  // namespace mk9::lobby
