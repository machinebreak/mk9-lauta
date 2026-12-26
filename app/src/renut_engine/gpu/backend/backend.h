/**
 * @file    gpu/backend/backend.h
 * @brief   Runtime choice between the D3D12 and Vulkan plume backends.
 *
 * Windows builds carry both backends and pick one at startup from the
 * renut_gpu_backend cvar. Other platforms are Vulkan only.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <plume_render_interface.h>

namespace renut::gpu {

// banjo-nx (2026-10-17): Deko3D, plume's deko3d back end on the Switch (docs/deko3d-renderer.md).
// mk9-lauta (2026-11-16): D3D11, plume's Direct3D 11 back end (docs/renderer/d3d11.md): Direct3D 12's way of binding
// (root descriptors, the same layouts), with DXBC shaders.
enum class Backend { D3D12, Vulkan, Deko3D, D3D11 };

// Resolved once from renut_gpu_backend on first call; stable afterwards, so a
// change from the settings takes effect on the next start.
namespace detail {
extern uint8_t g_backend_plus1;  // the backend + 1 once resolved
Backend LatchBackend();
}  // namespace detail
inline Backend ActiveBackend() {
  const uint8_t b = detail::g_backend_plus1;
  return b ? static_cast<Backend>(b - 1) : detail::LatchBackend();
}
inline bool IsVulkan() { return ActiveBackend() == Backend::Vulkan; }
// mk9-lauta (2026-11-16): Direct3D 11.
inline bool IsD3D11() { return ActiveBackend() == Backend::D3D11; }
// mk9-nx (2026-11-08): Direct3D 12 did not start (an old GPU or driver): Vulkan from here on, before the device.
void FallBackToVulkan();
// mk9-lauta (2026-11-11): this API from now on, before or after the first ActiveBackend (mk9_renderer_start.h).
void ForceBackend(Backend backend);
// mk9-lauta (2026-11-11): the graphics cards the API listed when the device was made (renut_gpu_adapter's choices in
// F2; empty before it).
void SetAdapterNames(std::vector<std::string> names);
std::vector<std::string> AdapterNames();
// banjo-nx: the deko3d back end.
inline bool IsDeko3D() { return ActiveBackend() == Backend::Deko3D; }
// banjo-nx: Vulkan's way of binding (dynamic constant buffer sets, push constants, buffer device addresses,
// specialization constants), which the deko3d back end takes too; D3D12 has root descriptors instead.
// mk9-lauta (2026-11-16): Direct3D 11 binds as Direct3D 12 does.
inline bool UsesVulkanBindings() {
  const Backend backend = ActiveBackend();
  return backend == Backend::Vulkan || backend == Backend::Deko3D;
}
const char *BackendName(Backend backend);

plume::RenderShaderFormat HostShaderFormat();

// Creates the plume interface for the active backend, or nullptr.
std::unique_ptr<plume::RenderInterface> CreateRenderInterface();

// mk9-lauta (2026-11-15): a Vulkan device this renderer can draw with (buffer device addresses, Vulkan 1.2); why: the
// reason when it cannot.
bool VulkanCanDraw(plume::RenderDevice *device, std::string *why);
// mk9-lauta (2026-12-25): whether the GPU has buffer addresses, asked for or not (renut_vulkan_slim_device).
bool VulkanHasAddresses(plume::RenderDevice *device);

// mk9-lauta (2026-12-22): what phones' Vulkan devices differ in (docs/android/gpus.md); true on the other back ends.
// Whether 16-bit unorm textures can be filtered (no Mali, Xclipse or Adreno 500 does it), and whether a geometry
// shader may read that many components (a Mali, 64).
bool FiltersUnorm16(plume::RenderDevice *device);
// mk9-lauta (2026-12-25): by its name, one of Arm's GPUs whose passes a command stream drives (2021 on).
bool MaliWithCommandStream(const std::string &name);
bool GeometryReads(plume::RenderDevice *device, uint32_t components);

// Buffer flags for how the renderer uses a buffer, per backend. plume's
// Vulkan buffers take their usage from particular flags: a device address
// (vk::RawBufferLoad/Store in the shaders) only with CONSTANT, a storage
// buffer binding only with STORAGE; DEVICE_ADDRESSABLE and UNORDERED_ACCESS
// alone give neither, and a shader then reads or writes through a garbage
// address (a lost device). D3D12 binds these as root descriptors and UAVs,
// which the flags below leave as they were.
plume::RenderBufferFlags AddressableBufferFlags();  // read/written by device address
plume::RenderBufferFlags StorageBufferFlags();      // bound as a storage buffer / UAV

// plume returns a graphics pipeline object even when the backend rejected the
// description; true if the backend pipeline exists.
bool GraphicsPipelineCreated(const plume::RenderPipeline *pipeline);

// Same for textures.
bool TextureCreated(const plume::RenderTexture *texture);

// True once the device is lost (D3D12 device removed). The first call that
// sees it logs the reason and, on D3D12, what DRED recorded: the command list
// and operation the GPU was executing and any page fault address.
bool ReportDeviceLost(plume::RenderDevice *device);
// mk9-lauta (2026-12-25, gpu_self_test.h): the same (Vulkan), without the report and what follows it.
bool DeviceLost(plume::RenderDevice *device);

// Video memory the process uses: 'local' the GPU's own (dedicated) memory,
// 'shared' system memory the GPU reaches (upload and readback heaps, and what
// the driver moves out of local memory when it runs short). The budgets are
// what the OS lets the process use before that happens. D3D12 reports the
// process's usage (DXGI); Vulkan what the device's allocator made (VMA).
struct GpuMemoryUsage {
  bool valid = false;
  uint64_t local_used = 0, local_budget = 0;
  uint64_t shared_used = 0, shared_budget = 0;
};
GpuMemoryUsage QueryGpuMemory(plume::RenderDevice *device);

// Sets the blend constant BLEND_FACTOR / INV_BLEND_FACTOR read for the rest of
// the command list. plume has no call for it, so this goes to the native
// command list. On Vulkan it lasts only until a pipeline that does not read
// the constant is bound (only those that read it have it as dynamic state).
bool SetBlendConstant(plume::RenderCommandList *cmd, const float rgba[4]);

// A host shader compiled at build time for both backends (see gpu.cmake).
struct HostShaderBlob {
  const uint8_t *spirv = nullptr;
  size_t spirv_size = 0;
  const uint8_t *dxil = nullptr;
  size_t dxil_size = 0;
  // banjo-nx: the deko3d back end's (plume::Deko3DShaderBlob: GLSL for uam and its default DKSH; Switch builds).
  const uint8_t *deko3d = nullptr;
  size_t deko3d_size = 0;
  // mk9-lauta (2026-11-16): Direct3D 11's (FXC, shader model 5.0; Windows builds).
  const uint8_t *dxbc = nullptr;
  size_t dxbc_size = 0;
};

// 'utility': a pixel shader of the utility layout, which reads the bindless tables (mk9-lauta, 2026-12-22: Vulkan
// without descriptor indexing takes it adapted: render/draw_sets.h).
std::unique_ptr<plume::RenderShader> CreateHostShader(plume::RenderDevice *device,
                                                      const HostShaderBlob &blob,
                                                      const char *name, bool utility = false);

} // namespace renut::gpu

// RENUT_HOST_SHADER(overlay_vs) -> HostShaderBlob for gpu/shaders/host/overlay_vs.hlsl.
// The including TU must include "host_shaders/<stem>.spirv.h" (and .dxil.h and .dxbc.h on Windows, the latter with
// BYTE declared: FXC's headers declare const BYTE arrays).
#if defined(_WIN32)
#define RENUT_HOST_SHADER(stem)                                                    \
  ::renut::gpu::HostShaderBlob {                                                   \
    g_##stem##_spirv, sizeof(g_##stem##_spirv), g_##stem##_dxil, sizeof(g_##stem##_dxil), nullptr, 0, \
        g_##stem##_dxbc, sizeof(g_##stem##_dxbc)                                   \
  }
#elif defined(PLUME_DEKO3D)
// banjo-nx: and "host_shaders/<stem>.deko3d.h" (tools/deko3d_host_shader.py) for the deko3d back end.
#define RENUT_HOST_SHADER(stem)                                                    \
  ::renut::gpu::HostShaderBlob {                                                   \
    g_##stem##_spirv, sizeof(g_##stem##_spirv), nullptr, 0, g_##stem##_deko3d, sizeof(g_##stem##_deko3d) \
  }
#else
#define RENUT_HOST_SHADER(stem)                                                    \
  ::renut::gpu::HostShaderBlob { g_##stem##_spirv, sizeof(g_##stem##_spirv), nullptr, 0 }
#endif
