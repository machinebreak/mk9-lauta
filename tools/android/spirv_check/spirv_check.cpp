// The shader cache as each kind of phone gets it, through the official validator (docs/android/gpus.md): every SPIR-V
// module of the cache is rewritten as app/src/renut_engine/gpu/render/spirv_adapt.cpp does when the game makes the
// shader, for each kind of device, and handed to spirv-val's library. Then the renderer's own shaders, as the phones
// with neither descriptor indexing nor 64-bit integers get them.
//
//   run.ps1 [-Sdk <Vulkan SDK>]    builds this and runs it on out\pc's cache
//
// spirv_check <shader_cache.cpp> <cache\shaders_SPIR-V_*.bin> <SPIRV-Tools-shared.dll>
// spirv_check <shader_cache.cpp> <cache\shaders_SPIR-V_*.bin> --write <pipeline list> <folder> <kind>
// spirv_check <shader_cache.cpp> <cache\shaders_SPIR-V_*.bin> --shader <hash> <file.spv> <kind>
//
// The second one writes the shaders of a list's pipelines as a device of that kind (0, 1... of 'kinds' below) makes
// them, their specialization constants set to each pipeline's: <hash>_<n>.vert.spv and .frag.spv, and pipelines.txt with
// the two of each pipeline (tools/android/mali_check gives them to Arm's own compiler).
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <filesystem>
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
  uint32_t flags;  // shader_cache.h kShaderFlagPixelKill, kShaderFlagPixelDepth
};

std::vector<char> ReadAll(const char *path) {
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// The entries' first five numbers: the hash, the DXIL's offset and size, the SPIR-V's; and the fifth after their two
// arrays, the flags.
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
        e.size) {
      const char *after = p;
      for (int arrays = 0; after && arrays < 2; ++arrays)
        if ((after = std::strchr(after, '}')))
          ++after;
      uint32_t skipped[4];
      if (!after || std::sscanf(after, ", %u, %u, %u, %u, 0x%x", &skipped[0], &skipped[1], &skipped[2], &skipped[3],
                                &e.flags) != 5) {
        std::printf("%016" PRIX64 ": its flags were not found\n", e.hash);
        std::exit(2);
      }
      out.push_back(e);
    }
    ++p;
  }
  return out;
}

// The model of the module's entry point: 0 a vertex shader, 4 a pixel shader.
uint32_t Model(const std::vector<uint32_t> &words) {
  for (size_t i = 5; i < words.size() && (words[i] >> 16); i += words[i] >> 16)
    if ((words[i] & 0xFFFF) == 15)
      return words[i + 1];
  return ~0u;
}

// Whether a target is for the shader: without its alpha test, a pixel shader that does not kill pixels by itself.
bool Applies(const renut::gpu::SpirvTarget &target, const std::vector<uint32_t> &words, uint32_t flags) {
  return !target.opaque || (Model(words) == 4 && flags == 0);
}

// What a target rules out and the validator allows: a capability left that the device does not have, an array of textures
// indexed by something other than a constant, a vertex input past the 16 every device takes. Null when there is none.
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
  if (Model(words) == 4 && (target.opaque || target.late_tests)) {
    bool replaces = false;
    for (size_t i = 5; i < words.size() && (words[i] >> 16); i += words[i] >> 16) {
      if ((words[i] & 0xFFFF) == 252 && target.opaque)  // OpKill
        return "left with a discard";
      replaces |= (words[i] & 0xFFFF) == 16 && words[i + 2] == 12;  // OpExecutionMode DepthReplacing
    }
    if (target.late_tests && !replaces)
      return "left without its depth";
  }
  for (size_t i = 5; i < words.size() && (words[i] >> 16); i += words[i] >> 16) {
    if ((words[i] & 0xFFFF) != 17)  // OpCapability: they come first
      break;
    if (words[i + 1] == 11 && !target.int64)
      return "left with 64-bit integers";
    if (words[i + 1] >= 5301 && words[i + 1] <= 5312 && target.bounded)  // ShaderNonUniform, RuntimeDescriptorArray...
      return "left with descriptor indexing";
    if (words[i + 1] >= 28 && words[i + 1] <= 31 && target.bounded)  // SampledImageArrayDynamicIndexing...
      return "left with an array indexed by what is not a constant";
    if ((words[i + 1] == 5347 || words[i + 1] == 11) && target.fetch.count)  // PhysicalStorageBufferAddresses, Int64
      return "left with buffer addresses";
  }
  if (target.bounded) {
    // every access to an array of textures or samplers, by a constant
    std::vector<uint32_t> constants, arrays, pointers, variables;
    const auto has = [](const std::vector<uint32_t> &ids, uint32_t id) {
      return std::find(ids.begin(), ids.end(), id) != ids.end();
    };
    std::vector<uint32_t> images;
    for (size_t i = 5; i < words.size() && (words[i] >> 16); i += words[i] >> 16) {
      const uint32_t *w = &words[i], op = w[0] & 0xFFFF;
      if (op == 25 || op == 26)  // OpTypeImage, OpTypeSampler
        images.push_back(w[1]);
      else if ((op == 28 || op == 29) && has(images, w[2]))  // OpTypeArray, OpTypeRuntimeArray
        arrays.push_back(w[1]);
      else if (op == 32 && has(arrays, w[3]))  // OpTypePointer
        pointers.push_back(w[1]);
      else if (op == 43)  // OpConstant
        constants.push_back(w[2]);
      else if (op == 59 && has(pointers, w[1]))  // OpVariable
        variables.push_back(w[2]);
      else if ((op == 65 || op == 66) && has(variables, w[3]) && !has(constants, w[4]))
        return "an array of textures indexed by what is not a constant";
    }
  }
  return target.compact_inputs && std::popcount(inputs) > 16 ? "more than 16 vertex inputs" : nullptr;
}

// A pipeline of the list (render/pipeline.h, PipelineKey) as far as its shaders go.
struct Listed {
  uint64_t vs, ps;
  bool opaque;  // its draws have no alpha test and do not blend (render/pipeline.h, OpaqueAlphaFunc)
  std::map<uint32_t, uint32_t> constants;  // by their SpecId, as render/pipeline.cpp's Build gives them
};

std::vector<Listed> ReadList(const char *path) {
  const std::vector<char> bytes = ReadAll(path);
  std::vector<Listed> out;
  constexpr size_t kKey = 256;
  for (size_t at = 16; at + 4 + kKey <= bytes.size();) {
    uint32_t size, w[kKey / 4];
    std::memcpy(&size, &bytes[at], 4);
    std::memcpy(w, &bytes[at + 4], kKey);
    at += 4 + size;
    Listed l;
    l.vs = w[0] | uint64_t(w[1]) << 32;
    l.ps = w[2] | uint64_t(w[3]) << 32;
    const uint32_t *mask = w + 27, *values = w + 35;
    for (uint32_t b = 0; b < 256; ++b)
      if (mask[b / 32] >> (b % 32) & 1)
        l.constants[1000 + b] = values[b / 32] >> (b % 32) & 1;
    if (w[43])
      l.constants[900] = w[43];
    if (w[44])
      l.constants[901] = w[44];
    l.opaque = w[45] == 8;
    for (uint32_t i = 0; i < w[12] && i < 4; ++i)
      l.opaque &= (w[14 + i] & 0x1FFF1FFF) == 0x00010001;  // ONE, ZERO, ADD
    for (uint32_t i = 0; i < 16; ++i)
      if (w[46 + i])
        l.constants[1300 + i] = w[46 + i] - 1;
    out.push_back(std::move(l));
  }
  return out;
}

// The specialization constants' own values replaced with the pipeline's.
void Specialise(std::vector<uint32_t> &words, const std::map<uint32_t, uint32_t> &constants) {
  std::map<uint32_t, uint32_t> ids;  // the constant's id -> its value
  for (size_t i = 5; i < words.size() && (words[i] >> 16); i += words[i] >> 16) {
    const uint32_t op = words[i] & 0xFFFF;
    if (op == 71 && words[i + 2] == 1) {  // OpDecorate SpecId
      if (const auto it = constants.find(words[i + 3]); it != constants.end())
        ids[words[i + 1]] = it->second;
    } else if (op == 50) {  // OpSpecConstant
      if (const auto it = ids.find(words[i + 2]); it != ids.end())
        words[i + 3] = it->second;
    } else if (op == 48 || op == 49) {  // OpSpecConstantTrue, OpSpecConstantFalse
      if (const auto it = ids.find(words[i + 2]); it != ids.end())
        words[i] = (words[i] & 0xFFFF0000u) | (it->second ? 48 : 49);
    } else if (op == 54) {
      break;
    }
  }
}

int Write(const std::vector<Entry> &entries, const std::vector<char> &cache, const char *list, const std::string &folder,
          const renut::gpu::SpirvTarget &target) {
  std::map<uint64_t, const Entry *> by_hash;
  for (const Entry &e : entries)
    by_hash[e.hash] = &e;
  const std::vector<Listed> pipelines = ReadList(list);
  std::map<std::vector<uint32_t>, std::string> written;
  std::map<uint64_t, uint32_t> variants;
  std::error_code ec;
  std::filesystem::create_directories(folder, ec);
  std::ofstream names(folder + "/pipelines.txt");
  size_t failed = 0;
  auto write = [&](uint64_t hash, const Listed &l, const char *stage, uint32_t outputs, uint32_t *inputs) -> std::string {
    const auto it = by_hash.find(hash);
    if (it == by_hash.end())
      return "-";
    const char *smol = cache.data() + it->second->offset;
    std::vector<uint32_t> words(smolv::GetDecodedBufferSize(smol, it->second->size) / 4);
    std::string why;
    renut::gpu::SpirvTarget fitted = target;
    fitted.outputs = outputs;
    fitted.opaque = target.opaque && l.opaque && stage[0] == 'f' && it->second->flags == 0;
    if (words.empty() || !smolv::Decode(smol, it->second->size, words.data(), words.size() * 4) ||
        !renut::gpu::AdaptSpirv(words, fitted, &why, inputs)) {
      ++failed;
      return "-";
    }
    Specialise(words, l.constants);
    std::string &name = written[words];
    if (name.empty()) {
      char text[64];
      std::snprintf(text, sizeof(text), "%016" PRIX64 "_%u.%s.spv", hash, variants[hash]++, stage);
      name = text;
      std::ofstream out(folder + "/" + name, std::ios::binary);
      out.write(reinterpret_cast<const char *>(words.data()), std::streamsize(words.size() * 4));
    }
    return name;
  };
  for (const Listed &l : pipelines) {
    // (the pixel shader first: with compact_outputs the vertex shader gives what that one reads, as Build does; the
    // vertex shader of a depth-only draw keeps none)
    uint32_t read = 0;
    const std::string ps = l.ps ? write(l.ps, l, "frag", 0, &read) : "-";
    const std::string vs = write(l.vs, l, "vert", read, nullptr);
    names << vs << ' ' << ps << '\n';
  }
  std::printf("%zu pipelines, %zu shaders written, %zu not adapted\n", pipelines.size(), written.size(), failed);
  return failed ? 1 : 0;
}

} // namespace

int main(int argc, char **argv) {
  if (argc < 4) {
    std::puts("spirv_check <shader_cache.cpp> <SPIR-V cache> <SPIRV-Tools-shared.dll>");
    return 2;
  }
  const std::vector<Entry> entries = ReadEntries(argv[1]);
  const std::vector<char> cache = ReadAll(argv[2]);
  const bool one = argc == 7 && std::strcmp(argv[3], "--shader") == 0;
  const bool write = one || (argc == 7 && std::strcmp(argv[3], "--write") == 0);
  HMODULE tools = write ? nullptr : LoadLibraryA(argv[3]);
  if (entries.empty() || cache.empty() || (!tools && !write)) {
    std::printf("%zu entries, %zu bytes of cache, validator %s\n", entries.size(), cache.size(), tools ? "ok" : "missing");
    return 2;
  }
  // (the validator's functions: not needed to write)
  const auto create = write ? nullptr : reinterpret_cast<decltype(&spvContextCreate)>(GetProcAddress(tools, "spvContextCreate"));
  const auto destroy = write ? nullptr : reinterpret_cast<decltype(&spvContextDestroy)>(GetProcAddress(tools, "spvContextDestroy"));
  const auto validate = write ? nullptr : reinterpret_cast<decltype(&spvValidateBinary)>(GetProcAddress(tools, "spvValidateBinary"));
  const auto forget = write ? nullptr : reinterpret_cast<decltype(&spvDiagnosticDestroy)>(GetProcAddress(tools, "spvDiagnosticDestroy"));

  struct Kind {
    const char *name;
    renut::gpu::SpirvTarget target;
  };
  using namespace renut::gpu;
  // (draw_sets::GuestShaderTarget)
  SpirvTarget table;
  table.places = kDrawPlaces;
  table.place_count = kShaderSets;
  table.place_of = DrawPlaceOf;
  table.compact_inputs = true;
  SpirvTarget pairs = table;
  pairs.int64 = false;
  SpirvTarget own_pairs = pairs, own_wide = table;
  own_pairs.bounded = own_wide.bounded = true;
  SpirvTarget fitted = table;
  fitted.compact_outputs = true;
  fitted.outputs = 0x030100FF;  // (a pixel shader that reads eleven of the interpolators: which does not matter here)
  SpirvTarget phone_table = table;  // the vertices from a buffer, as Android's default
  phone_table.fetch = kFetchPlace;
  phone_table.fetch_word = kFetchAddressWord;
  phone_table.number_safe = true;
  phone_table.small_scales = true;
  SpirvTarget phone_own = phone_table;
  phone_own.bounded = true;
  SpirvTarget phone_fitted = phone_own;
  phone_fitted.compact_outputs = true;
  phone_fitted.outputs = 0x030100FF;
  SpirvTarget phone_table_fitted = phone_table;
  phone_table_fitted.compact_outputs = true;
  phone_table_fitted.outputs = 0x030100FF;
  // (what some drivers get wrong: draw_sets.cpp, SurveyDriver)
  SpirvTarget ranged = phone_table_fitted;
  ranged.depth_range_word = kDepthRemapWord;
  SpirvTarget reading = phone_table_fitted;
  reading.reads_all = true;
  SpirvTarget opaque = phone_fitted;
  opaque.opaque = true;
  SpirvTarget opaque_reading = reading;
  opaque_reading.opaque = true;
  SpirvTarget late = phone_fitted;
  late.late_tests = true;
  SpirvTarget all = late;
  all.depth_range_word = kDepthRemapWord;
  all.reads_all = true;
  const Kind kinds[] = {
      {"a table (descriptor indexing), 64-bit integers", table},
      {"a table, no 64-bit integers", pairs},
      {"a set per draw, no 64-bit integers", own_pairs},
      {"a set per draw, 64-bit integers", own_wide},
      {"a table, the two shaders fitted to each other", fitted},
      {"a table, the vertices from a buffer", phone_table},
      {"a set per draw, the vertices from a buffer", phone_own},
      {"a set per draw, the vertices from a buffer, the two shaders fitted to each other", phone_fitted},
      {"a table, the vertices from a buffer, the two shaders fitted to each other", phone_table_fitted},
      {"the same, the depth range in the vertex shaders", ranged},
      {"the same, every constants' buffer read", reading},
      {"a set per draw, no alpha test", opaque},
      {"a table, no alpha test, every constants' buffer read", opaque_reading},
      {"a set per draw, the tests after the pixel shader", late},
      {"a set per draw, the depth range, every buffer read, the tests after the pixel shader", all},
  };
  if (one) {
    const uint64_t hash = std::strtoull(argv[4], nullptr, 16);
    for (const Entry &e : entries) {
      if (e.hash != hash)
        continue;
      const char *smol = cache.data() + e.offset;
      std::vector<uint32_t> words(smolv::GetDecodedBufferSize(smol, e.size) / 4);
      std::string why;
      if (words.empty() || !smolv::Decode(smol, e.size, words.data(), words.size() * 4) ||
          !AdaptSpirv(words, kinds[std::min<size_t>(std::strtoul(argv[6], nullptr, 10), std::size(kinds) - 1)].target, &why)) {
        std::printf("not adapted: %s\n", why.c_str());
        return 1;
      }
      std::ofstream(argv[5], std::ios::binary).write(reinterpret_cast<const char *>(words.data()), words.size() * 4);
      return 0;
    }
    std::printf("no such shader\n");
    return 1;
  }
  if (write)
    return Write(entries, cache, argv[4], argv[5], kinds[std::min<size_t>(std::strtoul(argv[6], nullptr, 10),
                                                                         std::size(kinds) - 1)].target);
  bool good = true;
  for (const Kind &kind : kinds) {
    std::atomic<size_t> next{0}, adapted{0}, valid{0}, exports{0}, sizes{0}, others{0};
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
          if (!Applies(kind.target, words, e.flags)) {
            ++others;
            continue;
          }
          std::string why;
          uint32_t inputs = 0;
          if (!AdaptSpirv(words, kind.target, &why, &inputs)) {
            // the shaders that write memory (memexport): no pipeline the game has ever drawn has one
            if (kind.target.fetch.count && why == "an address other than the vertex data's")
              ++exports;
            else
              problem("not adapted: " + why, e.hash);
            continue;
          }
          ++adapted;
          // (the ones that ask a texture's size divide it by its render scale: render_scale.h, renutTextureScale)
          for (size_t w = 5; w < words.size() && (words[w] >> 16); w += words[w] >> 16) {
            if (const uint32_t op = words[w] & 0xFFFF; op == 103 || op == 104) {
              if (++sizes; &kind == &kinds[5])
                std::printf("  (%016" PRIX64 " asks a texture's size)\n", e.hash);
              break;
            }
          }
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
    std::printf("%s: %zu shaders, %zu adapted, %zu valid", kind.name, entries.size(), adapted.load(), valid.load());
    if (exports)
      std::printf(", %zu that write memory left out", exports.load());
    if (others)
      std::printf(", %zu it is not for", others.load());
    std::printf(", %zu that ask a texture's size\n", sizes.load());
    int shown = 0;
    for (const auto &[what, p] : problems) {
      if (shown++ < 12)
        std::printf("  %zu x %s (%016" PRIX64 ")\n", p.first, what.substr(0, 300).c_str(), p.second);
    }
    good &= valid + exports + others == entries.size();
  }

  // (draw_sets::HostShaderTarget)
  SpirvTarget other;
  other.bounded = true;
  other.int64 = false;
  other.number_safe = true;
  SpirvTarget utility = other;
  utility.places = kUtilityPlaces;
  utility.place_count = kUtilitySets;
  utility.place_of = UtilityPlaceOf;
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
