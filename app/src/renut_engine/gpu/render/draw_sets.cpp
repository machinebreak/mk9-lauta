/**
 * @file    gpu/render/draw_sets.cpp
 */
#include "renut_engine/gpu/render/draw_sets.h"

#include <array>
#include <bit>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <vector>

#include <fmt/format.h>
#include <plume_vulkan.h>
#include <rex/cvar.h>
#include <xxhash.h>

#include "renut_engine/gpu/backend/backend.h"
#include "renut_engine/gpu/backend/video.h"
#include "renut_engine/gpu/log.h"
#include "renut_engine/gpu/render/textures.h"

REXCVAR_DEFINE_BOOL(renut_vulkan_descriptor_indexing, true, "MK9/Renderer",
                    "Vulkan: every texture in one table the draws share, where the GPU has descriptor indexing. Off: a "
                    "descriptor set of its own for each draw, as on the phones' GPUs without it (for tests). Takes "
                    "effect after a restart")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(renut_vulkan_int64, true, "MK9/Renderer",
                    "Vulkan: 64-bit integers in the shaders that read by address, where the GPU has them. Off: pairs of "
                    "32-bit ones, as on the phones' GPUs without them (for tests). Takes effect after a restart")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(renut_vulkan_fit_shaders, false, "MK9/Renderer",
                    "Vulkan: each pipeline's vertex shader gives its pixel shader what that one reads alone, as where "
                    "the GPU takes fewer than the 27 vectors they all have (PowerVR BXM). On: on any GPU (for tests). "
                    "Takes effect after a restart")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);

namespace renut::gpu::draw_sets {

namespace {

bool g_per_draw = false;
bool g_int64 = true;
bool g_fits_shaders = false;

// What the recompiled vertex shaders give (shader_recompiler.cpp): 25 interpolators, the point sprites' coordinate and
// size, and the position; their pixel shaders can read all but the size, and the pixel's position and face.
constexpr uint32_t kVertexOutputs = 28 * 4, kPixelInputs = 26 * 4 + 5;

// The views of a draw's set: the 2D ones, then two of each other array.
constexpr uint32_t kDrawViews = kPerDrawTextures2D + (kDrawTextureArrays - 1) * kPerDrawTexturesOther;
constexpr uint32_t kUtilityViews = kUtilityTextures + 1;

// What the bindless slots hold: the view, and a number of its own for every view written, by which a set is found (a
// slot given back and taken again holds another texture).
struct Slots {
  VkImageView views[kTextureDescriptorCount] = {};
  uint32_t contents[kTextureDescriptorCount] = {};
  VkSampler samplers[kSamplerDescriptorCount] = {};
  uint32_t sampler_contents[kSamplerDescriptorCount] = {};
  uint32_t written = 0;
};
std::unique_ptr<Slots> g_slots;
uint64_t g_frame = 1;

// Sets of one layout by what they hold.
template <uint32_t kViews, uint32_t kSamplers>
class Cache {
public:
  struct Key {
    uint32_t contents[kViews];
    uint32_t samplers[kSamplers];
  };

  bool Start(plume::VulkanDevice *device, const plume::RenderDescriptorSetBuilder &builder) {
    device_ = device;
    layout_ = std::make_unique<plume::VulkanDescriptorSetLayout>(device, builder.descriptorSetDesc);
    return layout_->vk != VK_NULL_HANDLE;
  }

  // 'slots': the bindless slots of the views, 'samplers' the sampler slots.
  plume::RenderDescriptorSet *Find(const uint32_t (&slots)[kViews], const uint32_t (&samplers)[kSamplers]) {
    Key key;
    for (uint32_t i = 0; i < kViews; ++i)
      key.contents[i] = g_slots->contents[slots[i]];
    for (uint32_t i = 0; i < kSamplers; ++i)
      key.samplers[i] = g_slots->sampler_contents[samplers[i]];
    if (last_ && std::memcmp(&last_->key, &key, sizeof(key)) == 0) {
      last_->used = g_frame;
      return last_->set.get();
    }
    uint64_t hash = XXH3_64bits(&key, sizeof(key));
    for (;; ++hash) {
      const auto it = entries_.find(hash);
      if (it == entries_.end())
        break;
      if (std::memcmp(&it->second.key, &key, sizeof(key)) == 0) {
        it->second.used = g_frame;
        last_ = &it->second;
        return last_->set.get();
      }
    }
    std::unique_ptr<plume::VulkanDescriptorSet> set = Take();
    if (!set)
      return nullptr;
    Write(set->vk, slots, samplers);
    Entry &entry = entries_[hash];  // (references to an unordered_map's elements stay valid)
    entry.key = key;
    entry.used = g_frame;
    entry.set = std::move(set);
    last_ = &entry;
    return entry.set.get();
  }

  // The sets unused for 'idle' frames, which no frame of the GPU's reads any more, become free ones.
  void Release(uint64_t idle) {
    for (auto it = entries_.begin(); it != entries_.end();) {
      if (it->second.used + idle > g_frame) {
        ++it;
        continue;
      }
      if (last_ == &it->second)
        last_ = nullptr;
      free_.push_back(std::move(it->second.set));
      it = entries_.erase(it);
    }
  }

  size_t made() const { return made_; }
  size_t used() const { return entries_.size(); }

private:
  struct Entry {
    Key key;
    uint64_t used = 0;
    std::unique_ptr<plume::VulkanDescriptorSet> set;
  };
  static constexpr uint32_t kPoolSets = 64;

  std::unique_ptr<plume::VulkanDescriptorSet> Take() {
    if (free_.empty() && !Grow())
      return nullptr;
    std::unique_ptr<plume::VulkanDescriptorSet> set = std::move(free_.back());
    free_.pop_back();
    return set;
  }

  // Another pool of sets: one for each would be an allocation of the driver's a draw.
  bool Grow() {
    const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_SAMPLER, kSamplers * kPoolSets},
                                          {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kViews * kPoolSets}};
    VkDescriptorPoolCreateInfo pool_info = {};
    pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool_info.maxSets = kPoolSets;
    pool_info.pPoolSizes = sizes;
    pool_info.poolSizeCount = uint32_t(std::size(sizes));
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkResult result = vkCreateDescriptorPool(device_->vk, &pool_info, nullptr, &pool);
    VkDescriptorSet sets[kPoolSets] = {};
    if (result == VK_SUCCESS) {
      std::array<VkDescriptorSetLayout, kPoolSets> layouts;
      layouts.fill(layout_->vk);
      VkDescriptorSetAllocateInfo info = {};
      info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
      info.descriptorPool = pool;
      info.pSetLayouts = layouts.data();
      info.descriptorSetCount = kPoolSets;
      result = vkAllocateDescriptorSets(device_->vk, &info, sets);
      if (result != VK_SUCCESS)
        vkDestroyDescriptorPool(device_->vk, pool, nullptr);
    }
    if (result != VK_SUCCESS) {
      static bool logged = false;
      if (!logged)
        RGPU_ERROR("Descriptor sets for the draws: error {} after {} of them; draws are left out", int(result), made_);
      logged = true;
      return false;
    }
    for (VkDescriptorSet set : sets)
      free_.push_back(std::make_unique<plume::VulkanDescriptorSet>(device_, set));
    made_ += kPoolSets;
    if (std::has_single_bit(made_) && made_ >= 512)
      RGPU_INFO("Descriptor sets for the draws: {} made, {} in use", made_, entries_.size());
    return true;
  }

  void Write(VkDescriptorSet set, const uint32_t (&slots)[kViews], const uint32_t (&samplers)[kSamplers]) {
    VkDescriptorImageInfo infos[kViews + kSamplers] = {};
    for (uint32_t i = 0; i < kViews; ++i) {
      infos[i].imageView = g_slots->views[slots[i]];
      infos[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    for (uint32_t i = 0; i < kSamplers; ++i)
      infos[kViews + i].sampler = g_slots->samplers[samplers[i]];
    // The layout's bindings: the samplers' first (kDrawSamplerBinding, and the utility set's), then the views' in order.
    VkWriteDescriptorSet writes[1 + kDrawTextureArrays] = {};
    uint32_t count = 0, view = 0;
    for (const VkDescriptorSetLayoutBinding &binding : layout_->setBindings) {
      VkWriteDescriptorSet &write = writes[count++];
      write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      write.dstSet = set;
      write.dstBinding = binding.binding;
      write.descriptorCount = binding.descriptorCount;
      write.descriptorType = binding.descriptorType;
      if (binding.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER) {
        write.pImageInfo = infos + kViews;
      } else {
        write.pImageInfo = infos + view;
        view += binding.descriptorCount;
      }
    }
    vkUpdateDescriptorSets(device_->vk, count, writes, 0, nullptr);
  }

  plume::VulkanDevice *device_ = nullptr;
  std::unique_ptr<plume::VulkanDescriptorSetLayout> layout_;
  std::unordered_map<uint64_t, Entry> entries_;
  std::vector<std::unique_ptr<plume::VulkanDescriptorSet>> free_;
  Entry *last_ = nullptr;
  size_t made_ = 0;
};

Cache<kDrawViews, kPerDrawTextures2D> *g_draws = nullptr;  // for the process's life, as the renderer's state
Cache<kUtilityViews, 1> *g_utilities = nullptr;

} // namespace

void Start(VideoState &s) {
  if (!IsVulkan())
    return;
  const plume::RenderDeviceCapabilities &capabilities = s.device->getCapabilities();
  g_int64 = capabilities.shaderInt64 && REXCVAR_GET(renut_vulkan_int64);
  g_per_draw = !capabilities.descriptorIndexing || !REXCVAR_GET(renut_vulkan_descriptor_indexing);
  auto *device = static_cast<plume::VulkanDevice *>(s.device.get());
  const VkPhysicalDeviceLimits &limits = device->physicalDeviceProperties.limits;
  g_fits_shaders = limits.maxVertexOutputComponents < kVertexOutputs ||
                   limits.maxFragmentInputComponents < kPixelInputs || REXCVAR_GET(renut_vulkan_fit_shaders);
  RGPU_INFO("Vulkan draws: {}, addresses in the shaders as {}{}",
            !g_per_draw                          ? "one table of textures"
            : capabilities.descriptorIndexing ? "a descriptor set each (renut_vulkan_descriptor_indexing is off)"
                                              : "a descriptor set each (the GPU has no descriptor indexing)",
            g_int64 ? "64-bit integers" : "pairs of 32-bit ones",
            g_fits_shaders ? fmt::format(", each vertex shader made for its pixel shader (the GPU takes {} components "
                                         "between them)", limits.maxVertexOutputComponents)
                           : "");
  if (!g_per_draw)
    return;
  g_slots = std::make_unique<Slots>();
  g_draws = new Cache<kDrawViews, kPerDrawTextures2D>;
  g_utilities = new Cache<kUtilityViews, 1>;
  if (!g_draws->Start(device, TableBuilder()) || !g_utilities->Start(device, UtilityBuilder()))
    RGPU_ERROR("Descriptor set layouts for the draws: creation failed");
}

bool PerDraw() { return g_per_draw; }
bool FitsShaders() { return g_fits_shaders; }

SpirvTarget GuestShaderTarget() {
  SpirvTarget target;
  target.places = kDrawPlaces;
  target.place_count = kShaderSets;
  target.bounded = g_per_draw;
  target.int64 = g_int64;
  target.compact_inputs = true;
  target.compact_outputs = g_fits_shaders;
  return target;
}

SpirvTarget HostShaderTarget(bool utility) {
  SpirvTarget target;
  if (utility && g_per_draw) {
    target.places = kUtilityPlaces;
    target.place_count = kUtilitySets;
  }
  target.bounded = g_per_draw;
  target.int64 = g_int64;
  return target;
}

bool AdaptsHostShaders() { return IsVulkan() && (g_per_draw || !g_int64); }

plume::RenderDescriptorSetBuilder TableBuilder() {
  plume::RenderDescriptorSetBuilder table;
  table.begin();
  table.addSampler(kDrawSamplerBinding, g_per_draw ? kPerDrawTextures2D : kSamplerDescriptorCount);
  for (uint32_t i = 0; i < kDrawTextureArrays; ++i) {
    table.addTexture(kDrawTextureBinding + i, !g_per_draw ? kTextureDescriptorCount
                                              : i == 0    ? kPerDrawTextures2D
                                                          : kPerDrawTexturesOther);
  }
  if (g_per_draw)
    table.end();
  else
    table.end(true, kTextureDescriptorCount);
  return table;
}

plume::RenderDescriptorSetBuilder UtilityBuilder() {
  plume::RenderDescriptorSetBuilder set;
  set.begin();
  set.addSampler(0, 1);
  set.addTexture(1, kUtilityTextures);
  set.addTexture(2, 1);
  set.end();
  return set;
}

void SetTexture(uint32_t slot, const plume::RenderTexture *texture, const plume::RenderTextureView *view) {
  if (!g_slots || slot >= kTextureDescriptorCount || !texture)
    return;
  g_slots->views[slot] = view ? static_cast<const plume::VulkanTextureView *>(view)->vk
                              : static_cast<const plume::VulkanTexture *>(texture)->imageView;
  g_slots->contents[slot] = ++g_slots->written;
}

void SetSampler(uint32_t slot, const plume::RenderSampler *sampler) {
  if (!g_slots || slot >= kSamplerDescriptorCount || !sampler)
    return;
  g_slots->samplers[slot] = static_cast<const plume::VulkanSampler *>(sampler)->vk;
  g_slots->sampler_contents[slot] = ++g_slots->written;
}

plume::RenderDescriptorSet *ForDraw(uint32_t fetch_mask, uint32_t (&textures)[3][32], uint32_t (&samplers)[32]) {
  constexpr uint32_t kSlotMask = (1u << kResolutionScaleShift) - 1;
  constexpr uint32_t kNullPlace = kPerDrawTexturesOther - 1;
  // The words of the fetch constants the shaders do not read are the same in every draw: the shared constants of draws
  // that differ in nothing else stay equal.
  struct Words {
    uint32_t textures[3][32];
    uint32_t samplers[32];
  };
  static const Words kWords = [] {
    Words w{};
    for (uint32_t r = 0; r < 32; ++r) {
      w.textures[0][r] = w.samplers[r] = r % kPerDrawTextures2D;
      w.textures[1][r] = w.textures[2][r] = kNullPlace;
    }
    return w;
  }();
  uint32_t slots[kDrawViews];
  uint32_t set_samplers[kPerDrawTextures2D];
  for (uint32_t i = 0; i < kDrawViews; ++i)
    slots[i] = kNullTextureSlot;
  uint32_t *volumes = slots + kPerDrawTextures2D, *cubes = volumes + kPerDrawTexturesOther,
           *stacks = cubes + kPerDrawTexturesOther;
  volumes[0] = volumes[1] = kNullTexture3DSlot;
  cubes[0] = cubes[1] = kNullTextureCubeSlot;
  for (uint32_t &sampler : set_samplers)
    sampler = kLinearClampSamplerSlot;

  Words words = kWords;
  // The one texture of an array of the others: the place of the one 'word' names, or the null's (array[1]).
  auto place = [&](uint32_t word, uint32_t null_slot, uint32_t *array) {
    const uint32_t slot = word & kSlotMask;
    if (slot == null_slot || slot >= kTextureDescriptorCount)
      return kNullPlace;
    if (array[0] != array[1] && array[0] != slot) {
      static bool logged = false;
      if (!logged)
        RGPU_WARN("A draw samples two 3D, cube or stacked textures: the second one is left out");
      logged = true;
      return kNullPlace;
    }
    array[0] = slot;
    return word & ~kSlotMask;
  };
  for (uint32_t m = fetch_mask; m; m &= m - 1) {
    const uint32_t r = uint32_t(std::countr_zero(m));
    if (r >= kPerDrawTextures2D) {
      static bool logged = false;
      if (!logged)
        RGPU_WARN("A draw samples fetch constant {}: the sets hold {}", r, kPerDrawTextures2D);
      logged = true;
      continue;
    }
    const uint32_t flat = textures[0][r], volume = textures[1][r];
    if ((flat & kSlotMask) < kTextureDescriptorCount)
      slots[r] = flat & kSlotMask;
    words.textures[0][r] = (flat & ~kSlotMask) | r;
    words.textures[1][r] = place(volume, kNullTexture3DSlot, volume & kStackedTextureBit ? stacks : volumes);
    words.textures[2][r] = place(textures[2][r], kNullTextureCubeSlot, cubes);
    if (samplers[r] < kSamplerDescriptorCount)
      set_samplers[r] = samplers[r];
  }
  std::memcpy(textures, words.textures, sizeof(words.textures));
  std::memcpy(samplers, words.samplers, sizeof(words.samplers));
  return g_draws->Find(slots, set_samplers);
}

plume::RenderDescriptorSet *ForUtility(UtilityPush &push, UtilityReads reads) {
  uint32_t slots[kUtilityViews] = {push.texture_index, kNullTextureSlot, kNullTextureUintSlot};
  uint32_t samplers[1] = {kLinearClampSamplerSlot};
  if (reads == UtilityReads::Depth) {
    if (push.param1 != 0.0f && push.sampler_index < kTextureDescriptorCount)
      slots[kUtilityTextures] = push.sampler_index;
  } else {
    samplers[0] = push.sampler_index;
  }
  push.sampler_index = 0;
  if (reads == UtilityReads::Present) {
    if (const uint32_t ramp = std::bit_cast<uint32_t>(push.param1)) {
      slots[1] = ramp;
      push.param1 = std::bit_cast<float>(1u);
    }
  }
  push.texture_index = 0;
  for (uint32_t i = 0; i < kUtilityTextures; ++i)
    slots[i] = slots[i] < kTextureDescriptorCount ? slots[i] : kNullTextureSlot;
  if (samplers[0] >= kSamplerDescriptorCount)
    samplers[0] = kLinearClampSamplerSlot;
  return g_utilities->Find(slots, samplers);
}

void AdvanceFrame() {
  if (!g_per_draw)
    return;
  // Two seconds at 60: far beyond the frames the GPU may still be reading (kFramesInFlight).
  constexpr uint64_t kIdleFrames = 120, kCheckFrames = 30;
  static_assert(kIdleFrames > 4 * kFramesInFlight);
  if (++g_frame % kCheckFrames == 0) {
    g_draws->Release(kIdleFrames);
    g_utilities->Release(kIdleFrames);
  }
}

} // namespace renut::gpu::draw_sets
