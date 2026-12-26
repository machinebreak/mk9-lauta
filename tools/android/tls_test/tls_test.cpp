// tls_test <url> <the server's certificate> <threads> <connections each>: that many HTTPS connections at the same time,
// each one new; says how many failed and why. run.sh has the rest.
#include <curl/curl.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

static size_t Count(char*, size_t size, size_t n, void* got) {
  *static_cast<size_t*>(got) += size * n;
  return size * n;
}

int main(int argc, char** argv) {
  if (argc < 5) return 2;
  curl_global_init(CURL_GLOBAL_DEFAULT);
  std::atomic<int> good{0}, bad{0};
  std::mutex mutex;
  std::map<std::string, int> why;
  std::vector<std::thread> threads;
  for (int t = 0; t < std::atoi(argv[3]); ++t) {
    threads.emplace_back([&] {
      for (int i = 0; i < std::atoi(argv[4]); ++i) {
        CURL* h = curl_easy_init();
        char text[CURL_ERROR_SIZE] = {};
        size_t got = 0;
        curl_easy_setopt(h, CURLOPT_URL, argv[1]);
        curl_easy_setopt(h, CURLOPT_CAINFO, argv[2]);
        curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(h, CURLOPT_TIMEOUT_MS, 20000L);
        curl_easy_setopt(h, CURLOPT_ERRORBUFFER, text);
        curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, &Count);
        curl_easy_setopt(h, CURLOPT_WRITEDATA, &got);
        const CURLcode code = curl_easy_perform(h);
        curl_easy_cleanup(h);
        if (code == CURLE_OK && got) {
          ++good;
        } else {
          ++bad;
          std::lock_guard lock(mutex);
          ++why["curl " + std::to_string(code) + ": " + text];
        }
      }
    });
  }
  for (std::thread& t : threads) t.join();
  curl_global_cleanup();
  std::printf("%s: %d connections right, %d failed\n", curl_version(), good.load(), bad.load());
  for (const auto& [text, n] : why) std::printf("  %4d x %s\n", n, text.c_str());
  return bad ? 1 : 0;
}
