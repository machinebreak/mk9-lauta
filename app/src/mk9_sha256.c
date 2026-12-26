/* mk9-lauta (2026-11-13): SHA-256 on Linux (mk9_sha256.h). picohash is C (not C++) and its functions are static, so
 * nothing here clashes with the SDK's own sha256::SHA256 (inside its kernel's xboxkrnl_crypt.cpp). */
#include "mk9_sha256.h"

#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

#include "../thirdparty/libjuice/src/picohash.h"

#if defined(__ANDROID__) && defined(__aarch64__)
/* mk9-lauta (2026-12-26): a phone's processor by its own instructions for it (optional in ARMv8, in every phone's since
 * the Cortex-A53): an app may not open the system's libcrypto there, and picohash took a good part of the installer's
 * copy (7 GB) and of the costumes' making (600 MB). */
#define MK9_ARM_SHA256 1
#include <arm_neon.h>
#include <stdint.h>
#include <string.h>
#include <sys/auxv.h>
#ifndef HWCAP_SHA2
#define HWCAP_SHA2 (1 << 6)
#endif

static int ArmHashes(void) { return (getauxval(AT_HWCAP) & HWCAP_SHA2) != 0; }

typedef struct {
  uint32_t state[8];
  uint64_t bytes;
  unsigned char left[64]; /* what does not fill a block yet: bytes % 64 of them */
} mk9_arm_sha256;

static const uint32_t kArmFirst[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                                      0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
static const uint32_t kArmRounds[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

__attribute__((target("sha2"))) static void ArmBlocks(uint32_t state[8], const unsigned char* p, size_t blocks) {
  uint32x4_t abcd = vld1q_u32(state), efgh = vld1q_u32(state + 4);
  for (; blocks; --blocks, p += 64) {
    const uint32x4_t abcd_before = abcd, efgh_before = efgh;
    uint32x4_t w[4]; /* the schedule's last 16 words */
    for (int i = 0; i < 4; ++i) w[i] = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p + 16 * i)));
    for (int i = 0; i < 16; ++i) { /* four rounds each */
      const uint32x4_t sum = vaddq_u32(w[i & 3], vld1q_u32(kArmRounds + 4 * i));
      if (i < 12) {
        w[i & 3] = vsha256su1q_u32(vsha256su0q_u32(w[i & 3], w[(i + 1) & 3]), w[(i + 2) & 3], w[(i + 3) & 3]);
      }
      const uint32x4_t was = abcd;
      abcd = vsha256hq_u32(abcd, efgh, sum);
      efgh = vsha256h2q_u32(efgh, was, sum);
    }
    abcd = vaddq_u32(abcd, abcd_before);
    efgh = vaddq_u32(efgh, efgh_before);
  }
  vst1q_u32(state, abcd);
  vst1q_u32(state + 4, efgh);
}

static void ArmAdd(mk9_arm_sha256* h, const unsigned char* p, size_t size) {
  const size_t have = (size_t)(h->bytes % 64);
  h->bytes += size;
  if (have) {
    const size_t part = size < 64 - have ? size : 64 - have;
    memcpy(h->left + have, p, part);
    if (have + part < 64) return;
    ArmBlocks(h->state, h->left, 1);
    p += part;
    size -= part;
  }
  if (size >= 64) ArmBlocks(h->state, p, size / 64);
  if (size % 64) memcpy(h->left, p + size / 64 * 64, size % 64);
}

static void ArmEnd(mk9_arm_sha256* h, unsigned char digest[32]) {
  const uint64_t bits = h->bytes * 8;
  size_t have = (size_t)(h->bytes % 64);
  h->left[have++] = 0x80;
  if (have > 56) {
    memset(h->left + have, 0, 64 - have);
    ArmBlocks(h->state, h->left, 1);
    have = 0;
  }
  memset(h->left + have, 0, 56 - have);
  for (int i = 0; i < 8; ++i) h->left[56 + i] = (unsigned char)(bits >> (56 - 8 * i));
  ArmBlocks(h->state, h->left, 1);
  for (int i = 0; i < 32; ++i) digest[i] = (unsigned char)(h->state[i / 4] >> (24 - 8 * (i % 4)));
}
#endif

/* OpenSSL's EVP digest calls, the same in 3.x and 1.1 (EVP_MD_CTX_new and _free exist since 1.1.0) */
typedef struct mk9_evp_ctx mk9_evp_ctx;
typedef struct mk9_evp_md mk9_evp_md;
static struct {
  mk9_evp_ctx* (*ctx_new)(void);
  void (*ctx_free)(mk9_evp_ctx*);
  const mk9_evp_md* (*sha256)(void);
  int (*init)(mk9_evp_ctx*, const mk9_evp_md*, void* engine);
  int (*update)(mk9_evp_ctx*, const void*, size_t);
  int (*final)(mk9_evp_ctx*, unsigned char*, unsigned int*);
  int ok;
} g_ssl;
static pthread_once_t g_ssl_once = PTHREAD_ONCE_INIT;

static void LoadLibcrypto(void) {
#if !defined(__ANDROID__) /* (an app may not open the system's there) */
  static const char* const kNames[] = {"libcrypto.so.3", "libcrypto.so.1.1", "libcrypto.so"};
  for (size_t i = 0; i < sizeof(kNames) / sizeof(kNames[0]); ++i) {
    void* lib = dlopen(kNames[i], RTLD_NOW | RTLD_LOCAL);
    if (!lib) continue;
    *(void**)&g_ssl.ctx_new = dlsym(lib, "EVP_MD_CTX_new");
    *(void**)&g_ssl.ctx_free = dlsym(lib, "EVP_MD_CTX_free");
    *(void**)&g_ssl.sha256 = dlsym(lib, "EVP_sha256");
    *(void**)&g_ssl.init = dlsym(lib, "EVP_DigestInit_ex");
    *(void**)&g_ssl.update = dlsym(lib, "EVP_DigestUpdate");
    *(void**)&g_ssl.final = dlsym(lib, "EVP_DigestFinal_ex");
    if (g_ssl.ctx_new && g_ssl.ctx_free && g_ssl.sha256 && g_ssl.init && g_ssl.update && g_ssl.final) {
      g_ssl.ok = 1;
      return;  /* kept open for the process's life */
    }
    dlclose(lib);
  }
#endif
}

struct mk9_sha256 {
  mk9_evp_ctx* evp; /* NULL: picohash */
  picohash_ctx_t pico;
#if defined(MK9_ARM_SHA256)
  int by_arm; /* or the processor's instructions */
  mk9_arm_sha256 arm;
#endif
};

mk9_sha256* mk9_sha256_begin(void) {
  pthread_once(&g_ssl_once, LoadLibcrypto);
  mk9_sha256* hash = (mk9_sha256*)calloc(1, sizeof(mk9_sha256));
  if (!hash) return NULL;
#if defined(MK9_ARM_SHA256)
  if (ArmHashes()) {
    hash->by_arm = 1;
    memcpy(hash->arm.state, kArmFirst, sizeof(kArmFirst));
    return hash;
  }
#endif
  if (g_ssl.ok) {
    hash->evp = g_ssl.ctx_new();
    if (hash->evp && g_ssl.init(hash->evp, g_ssl.sha256(), NULL) != 1) {
      g_ssl.ctx_free(hash->evp);
      hash->evp = NULL;
    }
  }
  if (!hash->evp) picohash_init_sha256(&hash->pico);
  return hash;
}

void mk9_sha256_add(mk9_sha256* hash, const void* data, size_t size) {
  if (!hash || !size) return;
#if defined(MK9_ARM_SHA256)
  if (hash->by_arm) {
    ArmAdd(&hash->arm, (const unsigned char*)data, size);
    return;
  }
#endif
  if (hash->evp) {
    g_ssl.update(hash->evp, data, size);
  } else {
    picohash_update(&hash->pico, data, size);
  }
}

void mk9_sha256_end(mk9_sha256* hash, unsigned char digest[32]) {
  if (!hash) return;
#if defined(MK9_ARM_SHA256)
  if (hash->by_arm) {
    ArmEnd(&hash->arm, digest);
    free(hash);
    return;
  }
#endif
  if (hash->evp) {
    unsigned int length = 32;
    g_ssl.final(hash->evp, digest, &length);
    g_ssl.ctx_free(hash->evp);
  } else {
    picohash_final(&hash->pico, digest);
  }
  free(hash);
}

int mk9_sha256_file(const char* path, unsigned char digest[32]) {
  FILE* file = fopen(path, "rb");
  if (!file) return 0;
  const size_t size = 1u << 20;
  unsigned char* buffer = (unsigned char*)malloc(size);
  mk9_sha256* hash = mk9_sha256_begin();
  if (!buffer || !hash) {
    free(buffer);
    if (hash) mk9_sha256_end(hash, digest);
    fclose(file);
    return 0;
  }
  size_t n;
  while ((n = fread(buffer, 1, size, file)) > 0) mk9_sha256_add(hash, buffer, n);
  const int ok = !ferror(file);
  free(buffer);
  fclose(file);
  mk9_sha256_end(hash, digest);
  return ok;
}

const char* mk9_sha256_engine(void) {
#if defined(MK9_ARM_SHA256)
  if (ArmHashes()) return "the processor's instructions";
#endif
  pthread_once(&g_ssl_once, LoadLibcrypto);
  return g_ssl.ok ? "libcrypto" : "picohash";
}
