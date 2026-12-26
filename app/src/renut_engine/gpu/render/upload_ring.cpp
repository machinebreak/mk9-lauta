/**
 * @file    gpu/render/upload_ring.cpp
 */
#include "renut_engine/gpu/render/upload_ring.h"

#include <algorithm>
#include <cstring>
#include <string>

#include "renut_engine/gpu/banjo_renut_tuning.h"  // banjo-nx: banjo_renut_memory_policy
#include "renut_engine/gpu/backend/video.h"
#include "renut_engine/gpu/log.h"
#include "renut_engine/gpu/render/draw_sets.h"
#include "renut_engine/gpu/render/pipeline.h"

namespace renut::gpu {

// mk9-lauta (2026-12-25): SharedConstants' set (kSharedConstantsSet): its uniform buffer, bound at a draw's offset, and,
// with draw_sets::FetchesFromBuffer, the vertex data's: the whole buffer, as the slots count from its start.
std::unique_ptr<plume::RenderDescriptorSet> UploadRing::MakeSharedSet(const plume::RenderBuffer *constants,
                                                                      const plume::RenderBuffer *fetch,
                                                                      uint64_t fetch_size) {
  std::unique_ptr<plume::RenderDescriptorSet> set = draw_sets::ConstantsBuilder(kSharedConstantsSet).create(device_);
  if (set) {
    set->setBuffer(0, constants, kSharedConstantsUboBytes);
    if (draw_sets::FetchesFromBuffer())  // (128 MB: the least a device takes as its largest storage buffer)
      set->setBuffer(1, fetch, std::min<uint64_t>(fetch_size, 128ull << 20));
  }
  return set;
}

plume::RenderDescriptorSet *UploadRing::SharedConstantsSet(const plume::RenderBuffer *constants,
                                                           const plume::RenderBuffer *fetch) {
  Chunk *here = nullptr, *there = nullptr;
  for (Chunk &chunk : chunks_) {
    if (chunk.buffer.get() == constants)
      here = &chunk;
    if (chunk.buffer.get() == fetch)
      there = &chunk;
  }
  if (!here || !there)
    return nullptr;
  if (here == there)
    return here->shared_constants_set.get();
  for (const auto &[buffer, set] : here->with) {
    if (buffer == fetch)
      return set.get();
  }
  auto set = MakeSharedSet(constants, fetch, there->size);
  if (!set) {
    RGPU_ERROR("Upload ring '{}': a constant descriptor set failed", name_);
    return nullptr;
  }
  return here->with.emplace_back(fetch, std::move(set)).second.get();
}

bool UploadRing::Init(plume::RenderDevice *device, const char *name, bool constant_sets, bool host_cached) {
  device_ = device;
  name_ = name;
  constant_sets_ = constant_sets;
  host_cached_ = host_cached;
  chunks_.clear();
  current_ = 0;
  offset_ = 0;
  return AddChunk(kChunkSize);
}

bool UploadRing::AddChunk(uint64_t min_size) {
  const uint64_t size = std::max(kChunkSize, min_size);
  // Guest shaders on Vulkan read their constants with vk::RawBufferLoad from
  // these allocations: CONSTANT is what gives plume's Vulkan buffer a device
  // address (see AddressableBufferFlags).
  auto buffer = device_->createBuffer(plume::RenderBufferDesc::UploadBuffer(
      size, plume::RenderBufferFlag::CONSTANT | plume::RenderBufferFlag::VERTEX |
                plume::RenderBufferFlag::INDEX | plume::RenderBufferFlag::DEVICE_ADDRESSABLE |
                (constant_sets_ && draw_sets::FetchesFromBuffer() ? plume::RenderBufferFlag::STORAGE
                                                                  : plume::RenderBufferFlag::NONE) |
                (host_cached_ ? plume::RenderBufferFlag::HOST_CACHED : plume::RenderBufferFlag::NONE)));
  if (!buffer) {
    RGPU_ERROR("Upload ring '{}': createBuffer({} bytes) failed", name_, size);
    return false;
  }
  void *mapped = buffer->map();
  if (!mapped) {
    RGPU_ERROR("Upload ring '{}': map failed", name_);
    return false;
  }
  buffer->setName(std::string(name_) + " #" + std::to_string(chunks_.size()));
  Chunk chunk;
  chunk.address = buffer->getDeviceAddress();
  chunk.mapped = static_cast<uint8_t *>(mapped);
  chunk.size = size;
  if (constant_sets_) {
    // One dynamic uniform buffer each, the layout of sets 5-7 of the draw layout (render/pipeline.cpp).
    auto make_set = [&](uint32_t shader_set) {
      std::unique_ptr<plume::RenderDescriptorSet> set = draw_sets::ConstantsBuilder(shader_set).create(device_);
      if (set)
        set->setBuffer(0, buffer.get(), kFloatConstantsUboBytes);
      return set;
    };
    chunk.vertex_constants_set = make_set(kVertexConstantsSet);
    chunk.pixel_constants_set = make_set(kPixelConstantsSet);
    chunk.shared_constants_set = MakeSharedSet(buffer.get(), buffer.get(), size);
    if (!chunk.vertex_constants_set || !chunk.pixel_constants_set || !chunk.shared_constants_set) {
      RGPU_ERROR("Upload ring '{}': constant descriptor sets failed", name_);
      return false;
    }
  }
  chunk.buffer = std::move(buffer);
  chunks_.push_back(std::move(chunk));
  return true;
}

void UploadRing::Reset() {
  window_chunks_ = std::max(window_chunks_, current_ + 1);
  // banjo-nx: banjo_renut_memory_policy's trim interval (kTrimResets without it).
  if (++window_resets_ >= banjo::renut_gpu::UploadTrimResets(kTrimResets, kFramesInFlight)) {
    // A large chunk made for one big allocation goes too; the first one stays.
    if (chunks_.size() > window_chunks_) {
      for (Chunk &chunk : chunks_)
        chunk.with.clear();
      chunks_.resize(std::max<size_t>(window_chunks_, 1));
    }
    window_chunks_ = 1;
    window_resets_ = 0;
  }
  current_ = 0;
  offset_ = 0;
  for (Chunk &chunk : chunks_)
    chunk.written = chunk.published = 0;
}

void UploadRing::Publish() {
  if (!host_cached_)
    return;
  for (size_t i = 0; i <= current_ && i < chunks_.size(); ++i) {
    Chunk &chunk = chunks_[i];
    if (chunk.written > chunk.published) {
      // banjo-nx (2026-10-19, render-thread proposal 23): what the submit cleans, for the report (whether moving the
      // clean to another core is worth it once the constants are pushed).
      banjo::renut_gpu::CountRingPublished(chunk.written - chunk.published);
      const plume::RenderRange range(chunk.published, chunk.written);
      chunk.buffer->unmap(0, &range);  // plume: flushes the range of a persistently mapped buffer
      chunk.published = chunk.written;
    }
  }
}

void UploadRing::HandOff(std::vector<Range> &out) {
  if (!host_cached_)
    return;
  for (size_t i = 0; i <= current_ && i < chunks_.size(); ++i) {
    Chunk &chunk = chunks_[i];
    if (chunk.written > chunk.published) {
      banjo::renut_gpu::CountRingPublished(chunk.written - chunk.published);
      out.push_back({chunk.buffer.get(), chunk.published, chunk.written});
      chunk.published = chunk.written;
    }
  }
}

uint64_t UploadRing::Bytes() const {
  uint64_t bytes = 0;
  for (const Chunk &chunk : chunks_)
    bytes += chunk.size;
  return bytes;
}

UploadAllocation UploadRing::Allocate(uint64_t size, uint64_t alignment) {
  UploadAllocation out;
  if (size == 0 || chunks_.empty())
    return out;
  alignment = std::max<uint64_t>(alignment, 16);
  for (;;) {
    Chunk &chunk = chunks_[current_];
    const uint64_t aligned = (offset_ + alignment - 1) & ~(alignment - 1);
    if (aligned + size <= chunk.size) {
      out.ref = plume::RenderBufferReference(chunk.buffer.get(), aligned);
      out.cpu = chunk.mapped + aligned;
      out.gpu_address = chunk.address ? chunk.address + aligned : 0;
      out.size = static_cast<uint32_t>(size);
      out.chunk_size = chunk.size;  // banjo-nx
      out.vertex_constants_set = chunk.vertex_constants_set.get();
      out.pixel_constants_set = chunk.pixel_constants_set.get();
      out.shared_constants_set = chunk.shared_constants_set.get();
      offset_ = aligned + size;
      chunk.written = offset_;
      return out;
    }
    // Next chunk, growing the ring if this frame outgrew every existing one.
    if (current_ + 1 >= chunks_.size() && !AddChunk(size))
      return out;
    ++current_;
    offset_ = 0;
  }
}

UploadAllocation UploadRing::AllocateWithRoom(uint64_t size, uint64_t room, uint64_t alignment) {
  UploadAllocation out;
  if (size == 0 || chunks_.empty())
    return out;
  room = std::max(room, size);
  alignment = std::max<uint64_t>(alignment, 16);
  for (;;) {
    Chunk &chunk = chunks_[current_];
    const uint64_t aligned = (offset_ + alignment - 1) & ~(alignment - 1);
    if (aligned + room <= chunk.size) {
      out.ref = plume::RenderBufferReference(chunk.buffer.get(), aligned);
      out.cpu = chunk.mapped + aligned;
      out.gpu_address = chunk.address ? chunk.address + aligned : 0;
      out.size = static_cast<uint32_t>(size);
      out.chunk_size = chunk.size;
      out.vertex_constants_set = chunk.vertex_constants_set.get();
      out.pixel_constants_set = chunk.pixel_constants_set.get();
      out.shared_constants_set = chunk.shared_constants_set.get();
      offset_ = aligned + size;
      chunk.written = offset_;
      return out;
    }
    if (current_ + 1 >= chunks_.size() && !AddChunk(room))
      return out;
    ++current_;
    offset_ = 0;
  }
}

UploadAllocation UploadRing::Upload(const void *data, uint64_t size, uint64_t alignment) {
  UploadAllocation out = Allocate(size, alignment);
  if (out && data)
    std::memcpy(out.cpu, data, size);
  return out;
}

} // namespace renut::gpu
