/**
 * @file    gpu/render/upload_ring.h
 * @brief   Per-frame linear allocator over host-visible UPLOAD memory.
 *
 * One ring per frame slot. Allocations live until that slot's fence is waited
 * at reuse, when Reset() rewinds it. Overflow grows into extra chunks that are
 * kept (and reused) rather than failing the frame, until no frame has needed
 * them for a while: a load that uploads hundreds of megabytes of textures in
 * one frame would otherwise keep that much host memory for good.
 */
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include <plume_render_interface.h>

namespace renut::gpu {

// banjo-nx (2026-10-17): on Vulkan the guest shaders read their constants from dynamic uniform buffers (sets 5-7 of
// the draw layout, render/pipeline.cpp), which NVK keeps in Maxwell's constant banks, instead of through 64-bit
// pointers (global memory loads on NAK). Each chunk has two descriptor sets over its buffer, bound at the
// allocation's offset: the float constants' (all 256 registers) and SharedConstants'.
// banjo-nx (2026-10-18): 256 registers and a zero register after them (tools/deko3d_glsl_opt.py, pass bonerow: a
// relative read clamped to 256 reads zeros instead of selecting them).
constexpr uint32_t kFloatConstantsUboBytes = 256 * 16 + 16;
constexpr uint32_t kSharedConstantsUboBytes = 1360;  // sizeof(SharedConstants), render/draw.cpp (2026-10-19: + pixel origin)

struct UploadAllocation {
  plume::RenderBufferReference ref;  // buffer + offset, for copies / views
  void *cpu = nullptr;               // mapped write pointer
  uint64_t gpu_address = 0;          // device address (Vulkan raw loads)
  uint32_t size = 0;
  uint64_t chunk_size = 0;  // banjo-nx: the size of the chunk the allocation is in (the bound of a clamped fetch)
  // Vulkan (UploadRing::Init with constant_sets): the chunk's uniform buffer descriptor sets: for a vertex shader's
  // float constants, for a pixel shader's (mk9-lauta, 2026-12-26: they were one) and for SharedConstants. mk9-lauta
  // (2026-12-25): where the draws' vertex data comes from a buffer (draw_sets::FetchesFromBuffer), the last one has this
  // same chunk as that buffer (UploadRing::SharedConstantsSet for another).
  plume::RenderDescriptorSet *vertex_constants_set = nullptr;
  plume::RenderDescriptorSet *pixel_constants_set = nullptr;
  plume::RenderDescriptorSet *shared_constants_set = nullptr;
  explicit operator bool() const { return cpu != nullptr; }
};

class UploadRing {
public:
#if defined(__ANDROID__)
  // mk9-lauta (2026-12-25): a fight's frame writes a few MB, and a phone's GPU memory is the phone's
  static constexpr uint64_t kChunkSize = 8ull << 20;
#else
  static constexpr uint64_t kChunkSize = 32ull << 20;
#endif
  // Resets (frames of this slot) after which chunks beyond what those frames
  // used are released.
  static constexpr uint32_t kTrimResets = 300;

  // constant_sets: each chunk gets the uniform buffer descriptor sets (Vulkan draws).
  // host_cached (banjo-nx, banjo_renut_upload_cached): the chunks in CPU-cached memory, which Publish() hands to the
  // GPU before each submission.
  bool Init(plume::RenderDevice *device, const char *name, bool constant_sets = false, bool host_cached = false);
  // banjo-nx: publishes what was written since the last call (host_cached; nothing otherwise). Before every submission
  // of the slot's command list.
  void Publish();
  // banjo-nx (2026-10-19, render-thread proposal 23): what Publish() would clean now, handed over instead (another
  // core cleans it, RingCleaner in backend/video.cpp): each chunk's [published, written), then marked published.
  struct Range {
    plume::RenderBuffer *buffer;
    uint64_t begin, end;
  };
  void HandOff(std::vector<Range> &out);
  // The slot's fence has been waited: nothing uses the ring's memory.
  void Reset();
  UploadAllocation Allocate(uint64_t size, uint64_t alignment = 256);
  // banjo-nx (2026-10-19, render-thread proposal 10): 'size' bytes, with 'room' bytes (>= size) left in the chunk from
  // the allocation's start (a uniform buffer bound at a fixed size over a smaller allocation stays inside the chunk);
  // only 'size' is taken, so only that is published.
  UploadAllocation AllocateWithRoom(uint64_t size, uint64_t room, uint64_t alignment = 256);
  // The chunk the next allocation goes to, if it fits there (FetchCopy reuse).
  const plume::RenderBuffer *CurrentBuffer() const {
    return current_ < chunks_.size() ? chunks_[current_].buffer.get() : nullptr;
  }
  UploadAllocation Upload(const void *data, uint64_t size, uint64_t alignment = 256);
  // mk9-lauta (2026-12-25, draw_sets::FetchesFromBuffer): the set of a draw whose SharedConstants are in one chunk of
  // this ring and its vertex data in another. Null when either is not here.
  plume::RenderDescriptorSet *SharedConstantsSet(const plume::RenderBuffer *constants, const plume::RenderBuffer *fetch);
  uint64_t Bytes() const;

private:
  struct Chunk {
    std::unique_ptr<plume::RenderBuffer> buffer;
    uint8_t *mapped = nullptr;
    uint64_t size = 0;
    uint64_t address = 0;
    std::unique_ptr<plume::RenderDescriptorSet> vertex_constants_set, pixel_constants_set, shared_constants_set;
    uint64_t written = 0, published = 0;  // host_cached: the allocated extent, and how much of it Publish() flushed
    // SharedConstantsSet's, by the other chunk's buffer: none outlives either (Reset lets them all go with a chunk).
    std::vector<std::pair<const plume::RenderBuffer *, std::unique_ptr<plume::RenderDescriptorSet>>> with;
  };

  bool AddChunk(uint64_t min_size);
  std::unique_ptr<plume::RenderDescriptorSet> MakeSharedSet(const plume::RenderBuffer *constants,
                                                            const plume::RenderBuffer *fetch, uint64_t fetch_size);

  plume::RenderDevice *device_ = nullptr;
  const char *name_ = "upload";
  bool constant_sets_ = false;
  bool host_cached_ = false;
  std::vector<Chunk> chunks_;
  size_t current_ = 0;
  uint64_t offset_ = 0;
  // The most chunks a frame used since the last trim, and the resets since.
  size_t window_chunks_ = 1;
  uint32_t window_resets_ = 0;
};

} // namespace renut::gpu
