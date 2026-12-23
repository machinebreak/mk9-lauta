// The shader cache as each kind of phone gets it, through the official validator (docs/android/gpus.md): every SPIR-V
// module of the cache is rewritten as app/src/renut_engine/gpu/render/spirv_adapt.cpp does when the game makes the
// shader, for each kind of device, and handed to spirv-val's library. Then the renderer's own shaders, as the phones
// with neither descriptor indexing nor 64-bit integers get them.
//
//   run.ps1 [-Sdk <Vulkan SDK>]    builds this and runs it on out\pc's cache
//
// spirv_check <shader_cache.cpp> <cache\shaders_SPIR-V_*.bin> <SPIRV-Tools-shared.dll>
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <smolv.h>
#include <spirv-tools/libspirv.h>

#include "renut_engine/gpu/render/draw_sets.h"
#include "renut_engine/gpu/render/spirv_adapt.h"

// The renderer's own, as the build made them (out\pc\renut_gpu\host_shaders).
#include "depth_resolve_ms_ps.spirv.h"
#include "depth_resolve_ps.spirv.h"
#include "overlay_ps.spirv.h"
#include "overlay_vs.spirv.h"
#include "present_ps.spirv.h"
#include "present_vs.spirv.h"
#include "resolve_copy_ps.spirv.h"
#include "stream_convert_cs.spirv.h"
#include "texture_mip_ps.spirv.h"

namespace {

struct Entry {
  uint64_t hash;
  uint32_t offset, size;
};

std::vector<char> ReadAll(const char *path) {
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// The entries' first five numbers: the hash, the DXIL's offset and size, the SPIR-V's.
std::vector<Entry> ReadEntries(const char *path) {
  std::vector<char> text = ReadAll(path);
  text.push_back(0);
  std::vector<Entry> out;
  const char *p = std::strstr(text.data(), "g_shaderCacheEntries[]");
  const char *end = p ? std::strstr(p, "};") : nullptr;
  while (p && (p = std::strstr(p, "\t{ 0x")) && p < end) {
    Entry e{};
    uint32_t dxil_offset, dxil_size;
    if (std::sscanf(p, "\t{ 0x%" SCNx64 ", %u, %u, %u, %u", &e.hash, &dxil_offset, &dxil_size, &e.offset, &e.size) == 5 &&
        e.size)
      out.push_back(e);
    ++p;
  }
  return out;
}

// What a target rules out and the validator allows: a capability left that the device does not have, a vertex input past
// the 16 every device takes. Null when there is none.
const char *Leftover(const std::vector<uint32_t> &words, const renut::gpu::SpirvTarget &target, uint32_t inputs) {
  if (target.compact_outputs) {
    // 64 components between the two shaders, four of them the position
    uint32_t between = 0, storage = 0;
    std::vector<uint32_t> located;
    for (size_t i = 5; i < words.size() && (words[i] >> 16); i += words[i] >> 16) {
      const uint32_t op = words[i] & 0xFFFF;
      if (op == 15)  // OpEntryPoint
        storage = words[i + 1] == 0 ? 3 : words[i + 1] == 4 ? 1 : ~0u;  // a vertex shader's outputs, a pixel one's inputs
      else if (op == 71 && words[i + 2] == 30)  // OpDecorate Location
        located.push_back(words[i + 1]);
      else if (op == 59 && words[i + 3] == storage)  // OpVariable
        between += std::count(located.begin(), located.end(), words[i + 2]) != 0;
      else if (op == 54)  // OpFunction
        break;
    }
    if (between > 15)
      return "more than 15 vectors between the shaders";
  }
  for (size_t i = 5; i < words.size() && (words[i] >> 16); i += words[i] >> 16) {
    if ((words[i] & 0xFFFF) != 17)  // OpCapability: they come first
      break;
    if (words[i + 1] == 11 && !target.int64)
      return "left with 64-bit integers";
    if (words[i + 1] >= 5301 && words[i + 1] <= 5312 && target.bounded)  // ShaderNonUniform, RuntimeDescriptorArray...
      return "left with descriptor indexing";
  }
  return target.compact_inputs && std::popcount(inputs) > 16 ? "more than 16 vertex inputs" : nullptr;
}

} // namespace

int main(int argc, char **argv) {
  if (argc < 4) {
    std::puts("spirv_check <shader_cache.cpp> <SPIR-V cache> <SPIRV-Tools-shared.dll>");
    return 2;
  }
  const std::vector<Entry> entries = ReadEntries(argv[1]);
  const std::vector<char> cache = ReadAll(argv[2]);
  HMODULE tools = LoadLibraryA(argv[3]);
  if (entries.empty() || cache.empty() || !tools) {
    std::printf("%zu entries, %zu bytes of cache, validator %s\n", entries.size(), cache.size(), tools ? "ok" : "missing");
    return 2;
  }
  const auto create = reinterpret_cast<decltype(&spvContextCreate)>(GetProcAddress(tools, "spvContextCreate"));
  const auto destroy = reinterpret_cast<decltype(&spvContextDestroy)>(GetProcAddress(tools, "spvContextDestroy"));
  const auto validate = reinterpret_cast<decltype(&spvValidateBinary)>(GetProcAddress(tools, "spvValidateBinary"));
  const auto forget = reinterpret_cast<decltype(&spvDiagnosticDestroy)>(GetProcAddress(tools, "spvDiagnosticDestroy"));

  struct Kind {
    const char *name;
    renut::gpu::SpirvTarget target;
  };
  using namespace renut::gpu;
  // (draw_sets::GuestShaderTarget)
  const Kind kinds[] = {
      {"a table (descriptor indexing), 64-bit integers", {kDrawPlaces, kShaderSets, false, true, true}},
      {"a table, no 64-bit integers", {kDrawPlaces, kShaderSets, false, false, true}},
      {"a set per draw, no 64-bit integers", {kDrawPlaces, kShaderSets, true, false, true}},
      {"a set per draw, 64-bit integers", {kDrawPlaces, kShaderSets, true, true, true}},
      // (for a pixel shader that reads eleven of the interpolators: which does not matter here)
      {"a table, the two shaders fitted to each other", {kDrawPlaces, kShaderSets, false, true, true, true, 0x030100FF}},
  };
  bool good = true;
  for (const Kind &kind : kinds) {
    std::atomic<size_t> next{0}, adapted{0}, valid{0};
    std::map<std::string, std::pair<size_t, uint64_t>> problems;
    std::mutex mutex;
    std::vector<std::thread> threads;
    for (unsigned t = 0; t < std::max(1u, std::thread::hardware_concurrency() / 2); ++t) {
      threads.emplace_back([&] {
        spv_context context = create(SPV_ENV_VULKAN_1_1);
        auto problem = [&](const std::string &what, uint64_t hash) {
          std::lock_guard lock(mutex);
          auto &p = problems[what];
          if (!p.first++)
            p.second = hash;
        };
        for (size_t i; (i = next++) < entries.size();) {
          const Entry &e = entries[i];
          const char *smol = cache.data() + e.offset;
          std::vector<uint32_t> words(smolv::GetDecodedBufferSize(smol, e.size) / 4);
          if (words.empty() || !smolv::Decode(smol, e.size, words.data(), words.size() * 4)) {
            problem("not decoded", e.hash);
            continue;
          }
          std::string why;
          uint32_t inputs = 0;
          if (!AdaptSpirv(words, kind.target, &why, &inputs)) {
            problem("not adapted: " + why, e.hash);
            continue;
          }
          ++adapted;
          spv_diagnostic diagnostic = nullptr;
          if (const char *left = Leftover(words, kind.target, inputs))
            problem(left, e.hash);
          else if (validate(context, words.data(), words.size(), &diagnostic) == SPV_SUCCESS)
            ++valid;
          else
            problem(std::string("not valid: ") + (diagnostic && diagnostic->error ? diagnostic->error : "?"), e.hash);
          if (diagnostic)
            forget(diagnostic);
        }
        destroy(context);
      });
    }
    for (std::thread &t : threads)
      t.join();
    std::printf("%s: %zu shaders, %zu adapted, %zu valid\n", kind.name, entries.size(), adapted.load(), valid.load());
    int shown = 0;
    for (const auto &[what, p] : problems) {
      if (shown++ < 12)
        std::printf("  %zu x %s (%016" PRIX64 ")\n", p.first, what.substr(0, 300).c_str(), p.second);
    }
    good &= valid == entries.size();
  }

  // (draw_sets::HostShaderTarget)
  const SpirvTarget utility{kUtilityPlaces, kUtilitySets, true, false, false}, other{nullptr, 0, true, false, false};
  const struct {
    const char *name;
    const unsigned char *data;
    size_t size;
    const SpirvTarget &target;
  } own[] = {{"present_ps", g_present_ps_spirv, sizeof(g_present_ps_spirv), utility},
             {"overlay_ps", g_overlay_ps_spirv, sizeof(g_overlay_ps_spirv), utility},
             {"texture_mip_ps", g_texture_mip_ps_spirv, sizeof(g_texture_mip_ps_spirv), utility},
             {"resolve_copy_ps", g_resolve_copy_ps_spirv, sizeof(g_resolve_copy_ps_spirv), utility},
             {"depth_resolve_ps", g_depth_resolve_ps_spirv, sizeof(g_depth_resolve_ps_spirv), utility},
             {"depth_resolve_ms_ps", g_depth_resolve_ms_ps_spirv, sizeof(g_depth_resolve_ms_ps_spirv), utility},
             {"present_vs", g_present_vs_spirv, sizeof(g_present_vs_spirv), other},
             {"overlay_vs", g_overlay_vs_spirv, sizeof(g_overlay_vs_spirv), other},
             {"stream_convert_cs", g_stream_convert_cs_spirv, sizeof(g_stream_convert_cs_spirv), other}};
  spv_context context = create(SPV_ENV_VULKAN_1_1);
  for (const auto &shader : own) {
    std::vector<uint32_t> words(shader.size / 4);
    std::memcpy(words.data(), shader.data, words.size() * 4);
    std::string why;
    spv_diagnostic diagnostic = nullptr;
    bool ok = AdaptSpirv(words, shader.target, &why);
    if (ok) {
      if (const char *left = Leftover(words, shader.target, 0)) {
        ok = false;
        why = left;
      } else if (validate(context, words.data(), words.size(), &diagnostic) != SPV_SUCCESS) {
        ok = false;
        why = diagnostic && diagnostic->error ? diagnostic->error : "?";
      }
    }
    std::printf("%s: %s\n", shader.name, ok ? "valid" : why.c_str());
    if (diagnostic)
      forget(diagnostic);
    good &= ok;
  }
  destroy(context);
  return good ? 0 : 1;
}
