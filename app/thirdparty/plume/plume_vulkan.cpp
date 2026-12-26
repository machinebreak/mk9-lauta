//
// plume
//
// Copyright (c) 2024 renderbag and contributors. All rights reserved.
// Licensed under the MIT license. See LICENSE file for details.
//

#define VMA_IMPLEMENTATION
#define VOLK_IMPLEMENTATION 

#include "plume_vulkan.h"

#include <algorithm>
#include <cmath>
#include <climits>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <unordered_map>

#if defined(__SWITCH__)
#include "plume_lsfg_bridge.h"

#include <cstdlib>
#include <filesystem>

extern "C" {
    VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance instance, const char *pName);
    VKAPI_ATTR VkResult VKAPI_CALL vk_icdNegotiateLoaderICDInterfaceVersion(uint32_t *pSupportedVersion);
}
#endif

#if DLSS_ENABLED
#   include "render/plume_dlss.h"
#endif

#ifndef NDEBUG
#   define VULKAN_VALIDATION_LAYER_ENABLED
#   define VULKAN_OBJECT_NAMES_ENABLED
#endif

// TODO:
// - Fix resource pools.

namespace plume {
    // Persistent pipeline cache (ConfigureVulkanPipelineCache).

    static std::string PipelineCachePath;
    static std::string PipelineCacheBuildTag;
    static std::atomic<bool> PreciseBarriers{ false };

    void SetVulkanPreciseBarriers(bool enabled) {
        PreciseBarriers.store(enabled, std::memory_order_relaxed);
    }

    static std::atomic<bool> ExactStages{ false }, PassesDepend{ false };  // mk9-lauta (2026-12-26)

    void SetVulkanExactStages(bool enabled) {
        ExactStages.store(enabled, std::memory_order_relaxed);
        if (enabled) {
            PassesDepend.store(true, std::memory_order_relaxed);  // (all of the render passes have to be alike)
        }
    }

    // What the pass draws on waits for what the ones before it wrote there: pixels for pixels.
    static void AddPassDependency(VkRenderPassCreateInfo &info) {
        static const VkSubpassDependency dependency = {
            VK_SUBPASS_EXTERNAL, 0,
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            0
        };

        if (PassesDepend.load(std::memory_order_relaxed)) {
            info.pDependencies = &dependency;
            info.dependencyCount = 1;
        }
    }

    static std::atomic<bool> PipelineRobustnessOff{ false };  // banjo-nx

    void SetVulkanPipelineRobustnessOff(bool enabled) {
        PipelineRobustnessOff.store(enabled, std::memory_order_relaxed);
    }

    static std::atomic<bool> SerialPipelines{ false }, SerialShaders{ false };  // mk9-lauta
    static std::mutex SerialPipelinesMutex;

    void SetVulkanSerialPipelines(bool enabled, bool shaders) {
        SerialPipelines.store(enabled, std::memory_order_relaxed);
        SerialShaders.store(enabled && shaders, std::memory_order_relaxed);
    }

    static std::atomic<bool> TilePasses{ false };  // mk9-lauta

    static std::atomic<bool> SlimDevice{ false }, SlimDeviceAddresses{ false }, ScissorPasses{ false };  // mk9-lauta

    void SetVulkanSlimDevice(bool enabled, bool addresses) {
        SlimDevice.store(enabled, std::memory_order_relaxed);
        SlimDeviceAddresses.store(addresses, std::memory_order_relaxed);
    }

#if defined(__ANDROID__)
    static std::atomic<uint32_t> SwapChainOutput{0};  // the lines, twice; turned in the lowest bit

    void SetVulkanSwapChainOutput(uint32_t lines, bool turned) {
        SwapChainOutput.store((lines << 1) | (turned ? 1 : 0), std::memory_order_relaxed);
    }

    uint32_t VulkanSwapChainTurn(const RenderSwapChain *swapChain, uint32_t &windowWidth, uint32_t &windowHeight) {
        const VulkanSwapChain *s = static_cast<const VulkanSwapChain *>(swapChain);
        windowWidth = s->windowWidth;
        windowHeight = s->windowHeight;
        return s->turn;
    }
#endif

    void SetVulkanScissorPasses(bool enabled) {
        ScissorPasses.store(enabled, std::memory_order_relaxed);
    }

    static std::atomic<bool> Depth24Always{ false }, Depth24{ false };  // mk9-lauta

    void SetVulkanDepth24(bool always) {
        Depth24Always.store(always, std::memory_order_relaxed);
    }

    bool VulkanDepth24() {
        return Depth24.load(std::memory_order_relaxed);
    }

    static void PickDepthFormat(VkPhysicalDevice physicalDevice) {
        const auto drawnAndSampled = [&](VkFormat format) {
            constexpr VkFormatFeatureFlags Wanted = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
            VkFormatProperties properties = {};
            vkGetPhysicalDeviceFormatProperties(physicalDevice, format, &properties);
            return (properties.optimalTilingFeatures & Wanted) == Wanted;
        };

        const bool wanted = Depth24Always.load(std::memory_order_relaxed) || !drawnAndSampled(VK_FORMAT_D32_SFLOAT_S8_UINT);
        Depth24.store(wanted && drawnAndSampled(VK_FORMAT_D24_UNORM_S8_UINT), std::memory_order_relaxed);
    }

    void SetVulkanTilePasses(bool enabled) {
        TilePasses.store(enabled, std::memory_order_relaxed);
    }

    static std::unique_lock<std::mutex> LockSerialPipelines() {
        return SerialPipelines.load(std::memory_order_relaxed) ? std::unique_lock(SerialPipelinesMutex) : std::unique_lock<std::mutex>();
    }

    // mk9-lauta (2026-12-26): Qualcomm's own drivers (Mesa's Turnip numbers its versions as Mesa) before 512.490, and
    // any of an Adreno 5xx, write to a target whose write mask is 0 in some draws with a depth test (PPSSPP found it).
    static bool WriteMaskLeaks(const VkPhysicalDeviceProperties &properties) {
        const bool qualcomm = (properties.vendorID == 0x5143) && (properties.driverVersion >= 0x80000000u);
        return qualcomm && ((properties.driverVersion < 0x801EA000u) || (properties.deviceID < 0x06000000u));
    }

    // mk9-lauta (2026-12-23): MK9_TRACE_PASSES=<file> in the environment (a test): for a tenth of a second of every ten,
    // what the command lists do to the images: each pass with its attachments, clears and draws, and the barriers and
    // copies between them. tools/android/pass_report.py says from it what a phone's GPU, which draws by tiles, reads
    // and writes back in a frame.
    static bool TracePasses = false;

    static FILE *PassTraceFile() {
        static FILE *file = []() -> FILE * {
            const char *path = std::getenv("MK9_TRACE_PASSES");
            return (path != nullptr) && (path[0] != 0) ? std::fopen(path, "w") : nullptr;
        }();
        return file;
    }

#   define PLUME_TRACE(...) do { if (TracePasses) fprintf(PassTraceFile(), __VA_ARGS__); } while (0)

    // Writes that may have happened while an image was in this layout. Layouts that only read need no
    // memory dependency (an execution dependency covers write-after-read); unknown contents need none.
    static VkAccessFlags toSrcAccess(RenderTextureLayout layout) {
        switch (layout) {
        case RenderTextureLayout::UNKNOWN:
        case RenderTextureLayout::SHADER_READ:
        case RenderTextureLayout::DEPTH_READ:
        case RenderTextureLayout::COPY_SOURCE:
        case RenderTextureLayout::RESOLVE_SOURCE:
        case RenderTextureLayout::PRESENT:
            return 0;
        case RenderTextureLayout::COLOR_WRITE:
            return VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        case RenderTextureLayout::DEPTH_WRITE:
            return VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        case RenderTextureLayout::COPY_DEST:
            return VK_ACCESS_TRANSFER_WRITE_BIT;
        case RenderTextureLayout::RESOLVE_DEST:
            return VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        case RenderTextureLayout::GENERAL:
        default:
            return VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        }
    }

    // Every access the image may receive while in this layout.
    static VkAccessFlags toDstAccess(RenderTextureLayout layout) {
        switch (layout) {
        case RenderTextureLayout::SHADER_READ:
            return VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_INPUT_ATTACHMENT_READ_BIT;
        case RenderTextureLayout::COLOR_WRITE:
            return VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        case RenderTextureLayout::DEPTH_WRITE:
            return VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        case RenderTextureLayout::DEPTH_READ:
            return VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_INPUT_ATTACHMENT_READ_BIT;
        case RenderTextureLayout::COPY_SOURCE:
        case RenderTextureLayout::RESOLVE_SOURCE:
            return VK_ACCESS_TRANSFER_READ_BIT;
        case RenderTextureLayout::COPY_DEST:
            return VK_ACCESS_TRANSFER_WRITE_BIT;
        case RenderTextureLayout::RESOLVE_DEST:
            return VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        case RenderTextureLayout::PRESENT:
            return 0;
        case RenderTextureLayout::UNKNOWN:
        case RenderTextureLayout::GENERAL:
        default:
            return VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        }
    }

    // A derived destination access is only used when the barrier's destination stages can perform it;
    // otherwise the driver would filter it out, so the barrier falls back to the conservative masks.
    static bool stagesCover(RenderBarrierStages stages, VkAccessFlags access) {
        constexpr VkAccessFlags transferAccess = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        constexpr VkAccessFlags graphicsAccess = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
            VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT;
        constexpr VkAccessFlags shaderAccess = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_UNIFORM_READ_BIT;

        if ((access & transferAccess) && !(stages & RenderBarrierStage::COPY)) {
            return false;
        }

        if ((access & graphicsAccess) && !(stages & RenderBarrierStage::GRAPHICS)) {
            return false;
        }

        if ((access & shaderAccess) && !(stages & (RenderBarrierStage::GRAPHICS | RenderBarrierStage::COMPUTE))) {
            return false;
        }

        return true;
    }

    static VkAccessFlags toBufferWriteAccess(RenderBarrierStages stages) {
        VkAccessFlags access = 0;
        access |= (stages & RenderBarrierStage::COPY) ? VK_ACCESS_TRANSFER_WRITE_BIT : 0;
        access |= (stages & (RenderBarrierStage::GRAPHICS | RenderBarrierStage::COMPUTE)) ? VK_ACCESS_SHADER_WRITE_BIT : 0;
        return (stages == RenderBarrierStage::NONE) ? (VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT) : access;
    }

    static VkAccessFlags toBufferReadAccess(RenderBarrierStages stages, RenderBufferFlags flags) {
        VkAccessFlags shaderReads = 0;
        shaderReads |= (flags & RenderBufferFlag::VERTEX) ? VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT : 0;
        shaderReads |= (flags & RenderBufferFlag::INDEX) ? VK_ACCESS_INDEX_READ_BIT : 0;
        shaderReads |= (flags & RenderBufferFlag::CONSTANT) ? VK_ACCESS_UNIFORM_READ_BIT : 0;
        shaderReads |= (flags & ~(RenderBufferFlag::VERTEX | RenderBufferFlag::INDEX | RenderBufferFlag::CONSTANT | RenderBufferFlag::HOST_CACHED)) ? VK_ACCESS_SHADER_READ_BIT : 0;
        if (shaderReads == 0) {
            shaderReads = VK_ACCESS_MEMORY_READ_BIT; // Unknown usage: stay conservative.
        }

        VkAccessFlags access = 0;
        access |= (stages & RenderBarrierStage::COPY) ? VK_ACCESS_TRANSFER_READ_BIT : 0;
        access |= (stages & (RenderBarrierStage::GRAPHICS | RenderBarrierStage::COMPUTE)) ? shaderReads : 0;
        return (stages == RenderBarrierStage::NONE) ? VK_ACCESS_MEMORY_READ_BIT : access;
    }

    void ConfigureVulkanPipelineCache(const std::string &path, const std::string &buildTag) {
        PipelineCachePath = path;
        PipelineCacheBuildTag = buildTag;
    }

    // A file written under another key the application knows to be compatible (same driver) is loaded too; it is
    // saved again under the current key.
    static uint64_t PipelineCacheLegacyKey = 0;

    void ConfigureVulkanPipelineCacheLegacyKey(uint64_t key) {
        PipelineCacheLegacyKey = key;
    }

#if defined(__SWITCH__)
    static std::atomic<uint32_t> SwitchSwapChainSize{ 0 }; // width << 16 | height; 0: the NWindow's own size.
    static std::atomic<void (*)(const char *)> SwitchDeviceLostCallback{ nullptr };
    static std::atomic<void (*)(const char *)> SwitchDriverMessageCallback{ nullptr };
    static std::atomic<bool> SwitchDeviceLostReported{ false };

    void SetSwitchSwapChainSize(uint32_t width, uint32_t height) {
        SwitchSwapChainSize.store(((width & 0xFFFF) << 16) | (height & 0xFFFF), std::memory_order_release);
    }

    void SetSwitchDeviceLostCallback(void (*callback)(const char *call)) {
        SwitchDeviceLostCallback.store(callback, std::memory_order_release);
    }

    void SetSwitchDriverMessageCallback(void (*callback)(const char *message)) {
        SwitchDriverMessageCallback.store(callback, std::memory_order_release);
    }

    static std::atomic<bool> SwitchPipelineCacheSaveOnMiss{ false };

    void SetSwitchPipelineCacheSaveOnMiss(bool enabled) {
        SwitchPipelineCacheSaveOnMiss.store(enabled, std::memory_order_release);
    }

    static void ReportSwitchDeviceLost(VkResult res, const char *call) {
        if ((res != VK_ERROR_DEVICE_LOST) || SwitchDeviceLostReported.exchange(true)) {
            return;
        }

        if (auto callback = SwitchDeviceLostCallback.load(std::memory_order_acquire)) {
            callback(call);
        }
    }

    static VKAPI_ATTR VkBool32 VKAPI_CALL SwitchDebugMessengerCallback(VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT types,
        const VkDebugUtilsMessengerCallbackDataEXT *data, void *userData)
    {
        if ((data != nullptr) && (data->pMessage != nullptr)) {
            if (auto callback = SwitchDriverMessageCallback.load(std::memory_order_acquire)) {
                callback(data->pMessage);
            }
        }

        return VK_FALSE;
    }
#endif

    struct PipelineCacheFileHeader {
        char magic[4];
        uint32_t version;
        uint64_t key;
        uint64_t dataSize;
#   if defined(__ANDROID__)
        // mk9-lauta (2026-12-26): a phone turned off as the file was written leaves its size and other bytes in it, and the
        // driver only looks at the first ones: a game that never opened again.
        uint64_t dataHash;
#   endif
    };

    static constexpr char PipelineCacheMagic[4] = { 'P', 'L', 'P', 'C' };
    // mk9-lauta (2026-12-22): 2: every shader of Renut's changed (render/spirv_adapt.h), and the old ones' pipelines
    // would stay in the file for nothing.
#   if defined(__ANDROID__)
    static constexpr uint32_t PipelineCacheVersion = 3;

    static uint64_t hashPipelineCache(const uint8_t *data, size_t size) {
        uint64_t hash = 0xCBF29CE484222325ULL ^ size;
        size_t i = 0;
        for (; i + 8 <= size; i += 8) {
            uint64_t word;
            memcpy(&word, data + i, 8);
            hash = (hash ^ word) * 0x9E3779B97F4A7C15ULL;
            hash ^= hash >> 32;
        }
        for (; i < size; i++) {
            hash = (hash ^ data[i]) * 0x100000001B3ULL;
        }
        return hash;
    }
#   else
    static constexpr uint32_t PipelineCacheVersion = 2;
#   endif

    static uint64_t fnv1a64(uint64_t hash, const void *data, size_t size) {
        const uint8_t *bytes = static_cast<const uint8_t *>(data);
        for (size_t i = 0; i < size; i++) {
            hash ^= bytes[i];
            hash *= 0x100000001B3ULL;
        }

        return hash;
    }

    // mk9-lauta (2026-12-22): tests: the GPU without the features MK9_TEST_GPU_LACKS names ("multiViewport,depthClamp"):
    // what a phone's GPU is asked for, seen on a PC with the validation layer (docs/android/gpus.md).
    static void removeTestFeatures(VkPhysicalDeviceFeatures &features) {
        const char *lacks = std::getenv("MK9_TEST_GPU_LACKS");
        if (lacks == nullptr || *lacks == '\0') {
            return;
        }

#   define PLUME_FEATURE(name) { #name, &VkPhysicalDeviceFeatures::name }
        static const struct { const char *name; VkBool32 VkPhysicalDeviceFeatures::*feature; } known[] = {
            PLUME_FEATURE(robustBufferAccess), PLUME_FEATURE(geometryShader), PLUME_FEATURE(tessellationShader),
            PLUME_FEATURE(sampleRateShading), PLUME_FEATURE(dualSrcBlend), PLUME_FEATURE(logicOp),
            PLUME_FEATURE(multiDrawIndirect), PLUME_FEATURE(depthClamp), PLUME_FEATURE(fillModeNonSolid),
            PLUME_FEATURE(depthBounds), PLUME_FEATURE(wideLines), PLUME_FEATURE(alphaToOne), PLUME_FEATURE(multiViewport),
            PLUME_FEATURE(samplerAnisotropy), PLUME_FEATURE(textureCompressionBC),
            PLUME_FEATURE(textureCompressionASTC_LDR), PLUME_FEATURE(occlusionQueryPrecise),
            PLUME_FEATURE(pipelineStatisticsQuery), PLUME_FEATURE(vertexPipelineStoresAndAtomics),
            PLUME_FEATURE(shaderTessellationAndGeometryPointSize), PLUME_FEATURE(shaderImageGatherExtended),
            PLUME_FEATURE(shaderStorageImageExtendedFormats), PLUME_FEATURE(shaderStorageImageMultisample),
            PLUME_FEATURE(shaderStorageImageReadWithoutFormat), PLUME_FEATURE(shaderStorageImageWriteWithoutFormat),
            PLUME_FEATURE(shaderClipDistance), PLUME_FEATURE(shaderCullDistance), PLUME_FEATURE(shaderFloat64),
            PLUME_FEATURE(shaderInt64), PLUME_FEATURE(shaderInt16), PLUME_FEATURE(shaderResourceResidency),
            PLUME_FEATURE(shaderResourceMinLod), PLUME_FEATURE(sparseBinding), PLUME_FEATURE(variableMultisampleRate),
            PLUME_FEATURE(inheritedQueries),
        };
#   undef PLUME_FEATURE

        const std::string list = std::string(",") + lacks + ",";
        for (const auto &entry : known) {
            if (list.find(std::string(",") + entry.name + ",") != std::string::npos) {
                features.*(entry.feature) = VK_FALSE;
                fprintf(stderr, "MK9_TEST_GPU_LACKS: the GPU without %s.\n", entry.name);
            }
        }
    }

#if defined(__SWITCH__)
    static SwitchFrameGenerationConfig SwitchFrameGeneration;
    static bool SwitchFrameGenerationPrepared = false;

    static bool enableNvkNoCbuf() {
        const char *current = std::getenv("NVK_DEBUG");
        if (current != nullptr && std::strstr(current, "no_cbuf") != nullptr) {
            return true;
        }

        std::string options = current != nullptr ? current : "";
        if (!options.empty()) {
            options += ',';
        }

        options += "no_cbuf";
        return setenv("NVK_DEBUG", options.c_str(), 1) == 0;
    }

    void ConfigureSwitchFrameGeneration(const SwitchFrameGenerationConfig &config) {
        SwitchFrameGeneration = config;
        SwitchFrameGenerationPrepared = false;

        if (!config.enabled) {
            return;
        }

        std::error_code error;
        if (config.shaderPath.empty() || !std::filesystem::is_regular_file(config.shaderPath, error)) {
            fprintf(stderr, "LSFG-VK disabled: Lossless.dll was not found at %s.\n", config.shaderPath.c_str());
            return;
        }

        if (!enableNvkNoCbuf()) {
            fprintf(stderr, "LSFG-VK disabled: unable to enable NVK_DEBUG=no_cbuf.\n");
            return;
        }

        if (!std::isfinite(SwitchFrameGeneration.flowScale) ||
                SwitchFrameGeneration.flowScale < 0.125f || SwitchFrameGeneration.flowScale > 0.5f) {
            SwitchFrameGeneration.flowScale = 0.25f;
        }

        SwitchFrameGenerationPrepared = true;
    }
#endif

    // Backend constants.

    // Required buffer alignment for acceleration structures.
    static const uint64_t AccelerationStructureBufferAlignment = 256;

    // Required buffer alignment for shader binding table.
    static const uint64_t ShaderBindingTableAlignment = 256;

    // Controls the maximum amount of native queues the backend will create per queue family.
    // Command queues are created as virtual queues on top of the native queues provided by Vulkan,
    // so they're not under the limit set by the the device or the backend.
    static const uint32_t MaxQueuesPerFamilyCount = 4;

    // Required extensions.

    static const std::unordered_set<std::string> RequiredInstanceExtensions = {
        VK_KHR_SURFACE_EXTENSION_NAME,
#   ifdef VULKAN_OBJECT_NAMES_ENABLED
        VK_EXT_DEBUG_UTILS_EXTENSION_NAME,
#   endif
#   if defined(_WIN32)
        VK_KHR_WIN32_SURFACE_EXTENSION_NAME,
#   elif defined(__SWITCH__)
        VK_NN_VI_SURFACE_EXTENSION_NAME,
#   elif defined(__ANDROID__)
        VK_KHR_ANDROID_SURFACE_EXTENSION_NAME,
#   elif defined(__linux__)
#   if !defined(PLUME_SDL_VULKAN_ENABLED)
        VK_KHR_XLIB_SURFACE_EXTENSION_NAME,
#   endif
#   elif defined(__APPLE__)
        VK_EXT_METAL_SURFACE_EXTENSION_NAME,
#   endif
    };

    static const std::unordered_set<std::string> OptionalInstanceExtensions = {
#   if defined(__SWITCH__) && !defined(VULKAN_OBJECT_NAMES_ENABLED)
        // Only to receive the driver's error messages (SetSwitchDriverMessageCallback).
        VK_EXT_DEBUG_UTILS_EXTENSION_NAME,
#   endif
#   if defined(__APPLE__) && !defined(__SWITCH__)
        // Tells the system Vulkan loader to enumerate portability drivers, if supported.
        VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME,
#   endif
    };
    
    static const std::unordered_set<std::string> RequiredDeviceExtensions = {
        VK_KHR_SWAPCHAIN_EXTENSION_NAME,
    };
    
    static const std::unordered_set<std::string> OptionalDeviceExtensions = {
        VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME,
        VK_EXT_SCALAR_BLOCK_LAYOUT_EXTENSION_NAME,
        VK_EXT_ROBUSTNESS_2_EXTENSION_NAME,
        VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME,
        VK_KHR_SAMPLER_MIRROR_CLAMP_TO_EDGE_EXTENSION_NAME,
        VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
        VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME,
        VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME,
        VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
        VK_EXT_SAMPLE_LOCATIONS_EXTENSION_NAME,
        VK_EXT_LOAD_STORE_OP_NONE_EXTENSION_NAME,
        // banjo-nx (2026-10-17): the driver's heap budgets and usage for vmaGetHeapBudgets (see the allocator below).
        VK_EXT_MEMORY_BUDGET_EXTENSION_NAME,
        // banjo-nx (2026-10-17): per-pipeline robustness (SetVulkanPipelineRobustnessOff).
        VK_EXT_PIPELINE_ROBUSTNESS_EXTENSION_NAME,
        // mk9-lauta (2026-12-22): ASTC texels of 8 bits a component (VulkanTextureView).
        VK_EXT_ASTC_DECODE_MODE_EXTENSION_NAME,
#   if !defined(__SWITCH__)
        VK_KHR_PRESENT_ID_EXTENSION_NAME,
        VK_KHR_PRESENT_WAIT_EXTENSION_NAME,
#   endif
        VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME,
#   if defined(__SWITCH__)
        // SwitchPipelineCacheSaveOnMiss: whether a pipeline creation hit the pipeline cache.
        VK_EXT_PIPELINE_CREATION_FEEDBACK_EXTENSION_NAME,
#   endif
        // Vulkan spec requires this to be enabled if supported by the driver.
        VK_KHR_PORTABILITY_SUBSET_EXTENSION_NAME,
    };

    // Common functions.

    static uint32_t roundUp(uint32_t value, uint32_t powerOf2Alignment) {
        return (value + powerOf2Alignment - 1) & ~(powerOf2Alignment - 1);
    }

    static uint64_t roundUp(uint64_t value, uint64_t powerOf2Alignment) {
        return (value + powerOf2Alignment - 1) & ~(powerOf2Alignment - 1);
    }

    VkFormat toVk(RenderFormat format) {
        switch (format) {
        case RenderFormat::UNKNOWN:
            return VK_FORMAT_UNDEFINED;
        case RenderFormat::R32G32B32A32_TYPELESS:
            return VK_FORMAT_R32G32B32A32_SFLOAT;
        case RenderFormat::R32G32B32A32_FLOAT:
            return VK_FORMAT_R32G32B32A32_SFLOAT;
        case RenderFormat::R32G32B32A32_UINT:
            return VK_FORMAT_R32G32B32A32_UINT;
        case RenderFormat::R32G32B32A32_SINT:
            return VK_FORMAT_R32G32B32A32_SINT;
        case RenderFormat::R32G32B32_TYPELESS:
            return VK_FORMAT_R32G32B32_SFLOAT;
        case RenderFormat::R32G32B32_FLOAT:
            return VK_FORMAT_R32G32B32_SFLOAT;
        case RenderFormat::R32G32B32_UINT:
            return VK_FORMAT_R32G32B32_UINT;
        case RenderFormat::R32G32B32_SINT:
            return VK_FORMAT_R32G32B32_SINT;
        case RenderFormat::R16G16B16A16_TYPELESS:
            return VK_FORMAT_R16G16B16A16_SFLOAT;
        case RenderFormat::R16G16B16A16_FLOAT:
            return VK_FORMAT_R16G16B16A16_SFLOAT;
        case RenderFormat::R16G16B16A16_UNORM:
            return VK_FORMAT_R16G16B16A16_UNORM;
        case RenderFormat::R16G16B16A16_UINT:
            return VK_FORMAT_R16G16B16A16_UINT;
        case RenderFormat::R16G16B16A16_SNORM:
            return VK_FORMAT_R16G16B16A16_SNORM;
        case RenderFormat::R16G16B16A16_SINT:
            return VK_FORMAT_R16G16B16A16_SINT;
        case RenderFormat::R32G32_TYPELESS:
            return VK_FORMAT_R32G32_SFLOAT;
        case RenderFormat::R32G32_FLOAT:
            return VK_FORMAT_R32G32_SFLOAT;
        case RenderFormat::R8G8B8A8_TYPELESS:
            return VK_FORMAT_R8G8B8A8_UNORM;
        case RenderFormat::R8G8B8A8_UNORM:
            return VK_FORMAT_R8G8B8A8_UNORM;
        case RenderFormat::R8G8B8A8_UNORM_SRGB:
            return VK_FORMAT_R8G8B8A8_SRGB;
        case RenderFormat::R8G8B8A8_UINT:
            return VK_FORMAT_R8G8B8A8_UINT;
        case RenderFormat::R8G8B8A8_SNORM:
            return VK_FORMAT_R8G8B8A8_SNORM;
        case RenderFormat::R8G8B8A8_SINT:
            return VK_FORMAT_R8G8B8A8_SINT;
        case RenderFormat::B8G8R8A8_UNORM:
            return VK_FORMAT_B8G8R8A8_UNORM;
        case RenderFormat::R16G16_TYPELESS:
            return VK_FORMAT_R16G16_SFLOAT;
        case RenderFormat::R16G16_FLOAT:
            return VK_FORMAT_R16G16_SFLOAT;
        case RenderFormat::R16G16_UNORM:
            return VK_FORMAT_R16G16_UNORM;
        case RenderFormat::R16G16_UINT:
            return VK_FORMAT_R16G16_UINT;
        case RenderFormat::R16G16_SNORM:
            return VK_FORMAT_R16G16_SNORM;
        case RenderFormat::R16G16_SINT:
            return VK_FORMAT_R16G16_SINT;
        case RenderFormat::R32_TYPELESS:
            return VK_FORMAT_R32_SFLOAT;
        case RenderFormat::D32_FLOAT:
            return VK_FORMAT_D32_SFLOAT;
        case RenderFormat::D32_FLOAT_S8_UINT:
            // mk9-lauta (2026-12-26): see SetVulkanDepth24.
            return VulkanDepth24() ? VK_FORMAT_D24_UNORM_S8_UINT : VK_FORMAT_D32_SFLOAT_S8_UINT;
        case RenderFormat::D24_UNORM_S8_UINT:  // banjo-nx (2026-10-19)
            return VK_FORMAT_D24_UNORM_S8_UINT;
        case RenderFormat::S8_UINT:
            return VK_FORMAT_S8_UINT;
        case RenderFormat::R32_FLOAT:
            return VK_FORMAT_R32_SFLOAT;
        case RenderFormat::R32_UINT:
            return VK_FORMAT_R32_UINT;
        case RenderFormat::R32_SINT:
            return VK_FORMAT_R32_SINT;
        case RenderFormat::R8G8_TYPELESS:
            return VK_FORMAT_R8G8_UNORM;
        case RenderFormat::R8G8_UNORM:
            return VK_FORMAT_R8G8_UNORM;
        case RenderFormat::R8G8_UINT:
            return VK_FORMAT_R8G8_UINT;
        case RenderFormat::R8G8_SNORM:
            return VK_FORMAT_R8G8_SNORM;
        case RenderFormat::R8G8_SINT:
            return VK_FORMAT_R8G8_SINT;
        case RenderFormat::R16_TYPELESS:
            return VK_FORMAT_R16_SFLOAT;
        case RenderFormat::R16_FLOAT:
            return VK_FORMAT_R16_SFLOAT;
        case RenderFormat::D16_UNORM:
            return VK_FORMAT_D16_UNORM;
        case RenderFormat::R16_UNORM:
            return VK_FORMAT_R16_UNORM;
        case RenderFormat::R16_UINT:
            return VK_FORMAT_R16_UINT;
        case RenderFormat::R16_SNORM:
            return VK_FORMAT_R16_SNORM;
        case RenderFormat::R16_SINT:
            return VK_FORMAT_R16_SINT;
        case RenderFormat::R8_TYPELESS:
            return VK_FORMAT_R8_UNORM;
        case RenderFormat::R8_UNORM:
            return VK_FORMAT_R8_UNORM;
        case RenderFormat::R8_UINT:
            return VK_FORMAT_R8_UINT;
        case RenderFormat::R8_SNORM:
            return VK_FORMAT_R8_SNORM;
        case RenderFormat::R8_SINT:
            return VK_FORMAT_R8_SINT;
        case RenderFormat::BC1_TYPELESS:
            return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
        case RenderFormat::BC1_UNORM:
            return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
        case RenderFormat::BC1_UNORM_SRGB:
            return VK_FORMAT_BC1_RGBA_SRGB_BLOCK;
        case RenderFormat::BC2_TYPELESS:
            return VK_FORMAT_BC2_UNORM_BLOCK;
        case RenderFormat::BC2_UNORM:
            return VK_FORMAT_BC2_UNORM_BLOCK;
        case RenderFormat::BC2_UNORM_SRGB:
            return VK_FORMAT_BC2_SRGB_BLOCK;
        case RenderFormat::BC3_TYPELESS:
            return VK_FORMAT_BC3_UNORM_BLOCK;
        case RenderFormat::BC3_UNORM:
            return VK_FORMAT_BC3_UNORM_BLOCK;
        case RenderFormat::BC3_UNORM_SRGB:
            return VK_FORMAT_BC3_SRGB_BLOCK;
        case RenderFormat::BC4_TYPELESS:
            return VK_FORMAT_BC4_UNORM_BLOCK;
        case RenderFormat::BC4_UNORM:
            return VK_FORMAT_BC4_UNORM_BLOCK;
        case RenderFormat::BC4_SNORM:
            return VK_FORMAT_BC4_SNORM_BLOCK;
        case RenderFormat::BC5_TYPELESS:
            return VK_FORMAT_BC5_UNORM_BLOCK;
        case RenderFormat::BC5_UNORM:
            return VK_FORMAT_BC5_UNORM_BLOCK;
        case RenderFormat::BC5_SNORM:
            return VK_FORMAT_BC5_SNORM_BLOCK;
        case RenderFormat::BC6H_TYPELESS:
            return VK_FORMAT_BC6H_UFLOAT_BLOCK;
        case RenderFormat::BC6H_UF16:
            return VK_FORMAT_BC6H_UFLOAT_BLOCK;
        case RenderFormat::BC6H_SF16:
            return VK_FORMAT_BC6H_SFLOAT_BLOCK;
        case RenderFormat::BC7_TYPELESS:
            return VK_FORMAT_BC7_UNORM_BLOCK;
        case RenderFormat::BC7_UNORM:
            return VK_FORMAT_BC7_UNORM_BLOCK;
        case RenderFormat::BC7_UNORM_SRGB:
            return VK_FORMAT_BC7_SRGB_BLOCK;
        case RenderFormat::ASTC_4X4_UNORM:
            return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
        case RenderFormat::ASTC_4X4_UNORM_SRGB:
            return VK_FORMAT_ASTC_4x4_SRGB_BLOCK;
        default:
            assert(false && "Unknown format.");
            return VK_FORMAT_UNDEFINED;
        }
    }

    static VkImageType toImageType(RenderTextureDimension dimension) {
        switch (dimension) {
        case RenderTextureDimension::TEXTURE_1D:
            return VK_IMAGE_TYPE_1D;
        case RenderTextureDimension::TEXTURE_2D:
            return VK_IMAGE_TYPE_2D;
        case RenderTextureDimension::TEXTURE_3D:
            return VK_IMAGE_TYPE_3D;
        default:
            assert(false && "Unknown resource dimension.");
            return VK_IMAGE_TYPE_MAX_ENUM;
        }
    }

    static VkImageViewType toImageViewType(RenderTextureViewDimension dimension, uint16_t arraySize) {
        switch (dimension) {
        case RenderTextureViewDimension::TEXTURE_1D:
            return arraySize > 1 ? VK_IMAGE_VIEW_TYPE_1D_ARRAY : VK_IMAGE_VIEW_TYPE_1D;
        case RenderTextureViewDimension::TEXTURE_2D:
            return arraySize > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
        case RenderTextureViewDimension::TEXTURE_3D:
            return VK_IMAGE_VIEW_TYPE_3D;
        case RenderTextureViewDimension::TEXTURE_CUBE:
            return arraySize > 6 ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY : VK_IMAGE_VIEW_TYPE_CUBE;
        default:
            assert(false && "Unknown resource dimension.");
            return VK_IMAGE_VIEW_TYPE_MAX_ENUM;
        }
    }

    static VkImageTiling toVk(RenderTextureArrangement arrangement) {
        switch (arrangement) {
        case RenderTextureArrangement::UNKNOWN:
            return VkImageTiling::VK_IMAGE_TILING_OPTIMAL;
        case RenderTextureArrangement::ROW_MAJOR:
            return VkImageTiling::VK_IMAGE_TILING_LINEAR;
        default:
            assert(false && "Unknown texture arrangement.");
            return VkImageTiling::VK_IMAGE_TILING_MAX_ENUM;
        }
    }

    static VkVertexInputRate toVk(RenderInputSlotClassification classification) {
        switch (classification) {
        case RenderInputSlotClassification::PER_VERTEX_DATA:
            return VK_VERTEX_INPUT_RATE_VERTEX;
        case RenderInputSlotClassification::PER_INSTANCE_DATA:
            return VK_VERTEX_INPUT_RATE_INSTANCE;
        default:
            assert(false && "Unknown input slot classification.");
            return VK_VERTEX_INPUT_RATE_MAX_ENUM;
        }
    }

    static VkCullModeFlags toVk(RenderCullMode cullMode) {
        switch (cullMode) {
        case RenderCullMode::NONE:
            return VK_CULL_MODE_NONE;
        case RenderCullMode::FRONT:
            return VK_CULL_MODE_FRONT_BIT;
        case RenderCullMode::BACK:
            return VK_CULL_MODE_BACK_BIT;
        default:
            assert(false && "Unknown cull mode.");
            return VK_CULL_MODE_FLAG_BITS_MAX_ENUM;
        }
    }

    static VkFrontFace toVk(RenderFrontFace frontFace) {
        switch (frontFace) {
        case RenderFrontFace::CLOCKWISE:
            return VK_FRONT_FACE_CLOCKWISE;
        case RenderFrontFace::COUNTER_CLOCKWISE:
            return VK_FRONT_FACE_COUNTER_CLOCKWISE;
        default:
            assert(false && "Unknown front face.");
            return VK_FRONT_FACE_CLOCKWISE;
        }
    }

    static VkPrimitiveTopology toVk(RenderPrimitiveTopology topology) {
        switch (topology) {
        case RenderPrimitiveTopology::POINT_LIST:
            return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
        case RenderPrimitiveTopology::LINE_LIST:
            return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
        case RenderPrimitiveTopology::LINE_STRIP:
            return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
        case RenderPrimitiveTopology::TRIANGLE_LIST:
            return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST; 
        case RenderPrimitiveTopology::TRIANGLE_STRIP:
            return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;  
        case RenderPrimitiveTopology::TRIANGLE_FAN:
            return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
        default:
            assert(false && "Unknown primitive topology type.");
            return VK_PRIMITIVE_TOPOLOGY_MAX_ENUM;
        }
    }

    static VkBlendFactor toVk(RenderBlend blend) {
        switch (blend) {
        case RenderBlend::ZERO:
            return VK_BLEND_FACTOR_ZERO;
        case RenderBlend::ONE:
            return VK_BLEND_FACTOR_ONE;
        case RenderBlend::SRC_COLOR:
            return VK_BLEND_FACTOR_SRC_COLOR;
        case RenderBlend::INV_SRC_COLOR:
            return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
        case RenderBlend::SRC_ALPHA:
            return VK_BLEND_FACTOR_SRC_ALPHA;
        case RenderBlend::INV_SRC_ALPHA:
            return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        case RenderBlend::DEST_ALPHA:
            return VK_BLEND_FACTOR_DST_ALPHA;
        case RenderBlend::INV_DEST_ALPHA:
            return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
        case RenderBlend::DEST_COLOR:
            return VK_BLEND_FACTOR_DST_COLOR;
        case RenderBlend::INV_DEST_COLOR:
            return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
        case RenderBlend::SRC_ALPHA_SAT:
            return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
        case RenderBlend::BLEND_FACTOR:
            return VK_BLEND_FACTOR_CONSTANT_COLOR;
        case RenderBlend::INV_BLEND_FACTOR:
            return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
        case RenderBlend::SRC1_COLOR:
            return VK_BLEND_FACTOR_SRC1_COLOR;
        case RenderBlend::INV_SRC1_COLOR:
            return VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR;
        case RenderBlend::SRC1_ALPHA:
            return VK_BLEND_FACTOR_SRC1_ALPHA;
        case RenderBlend::INV_SRC1_ALPHA:
            return VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA;
        default:
            assert(false && "Unknown blend factor.");
            return VK_BLEND_FACTOR_MAX_ENUM;
        }
    }

    static VkBlendOp toVk(RenderBlendOperation operation) {
        switch (operation) {
        case RenderBlendOperation::ADD:
            return VK_BLEND_OP_ADD;
        case RenderBlendOperation::SUBTRACT:
            return VK_BLEND_OP_SUBTRACT;
        case RenderBlendOperation::REV_SUBTRACT:
            return VK_BLEND_OP_REVERSE_SUBTRACT;
        case RenderBlendOperation::MIN:
            return VK_BLEND_OP_MIN;
        case RenderBlendOperation::MAX:
            return VK_BLEND_OP_MAX;
        default:
            assert(false && "Unknown blend operation.");
            return VK_BLEND_OP_MAX_ENUM;
        }
    }

    static VkLogicOp toVk(RenderLogicOperation operation) {
        switch (operation) {
        case RenderLogicOperation::CLEAR:
            return VK_LOGIC_OP_CLEAR;
        case RenderLogicOperation::SET:
            return VK_LOGIC_OP_SET;
        case RenderLogicOperation::COPY:
            return VK_LOGIC_OP_COPY;
        case RenderLogicOperation::COPY_INVERTED:
            return VK_LOGIC_OP_COPY_INVERTED;
        case RenderLogicOperation::NOOP:
            return VK_LOGIC_OP_NO_OP;
        case RenderLogicOperation::INVERT:
            return VK_LOGIC_OP_INVERT;
        case RenderLogicOperation::AND:
            return VK_LOGIC_OP_AND;
        case RenderLogicOperation::NAND:
            return VK_LOGIC_OP_NAND;
        case RenderLogicOperation::OR:
            return VK_LOGIC_OP_OR;
        case RenderLogicOperation::NOR:
            return VK_LOGIC_OP_NOR;
        case RenderLogicOperation::XOR:
            return VK_LOGIC_OP_XOR;
        case RenderLogicOperation::EQUIV:
            return VK_LOGIC_OP_EQUIVALENT;
        case RenderLogicOperation::AND_REVERSE:
            return VK_LOGIC_OP_AND_REVERSE;
        case RenderLogicOperation::AND_INVERTED:
            return VK_LOGIC_OP_AND_INVERTED;
        case RenderLogicOperation::OR_REVERSE:
            return VK_LOGIC_OP_OR_REVERSE;
        case RenderLogicOperation::OR_INVERTED:
            return VK_LOGIC_OP_OR_INVERTED;
        default:
            assert(false && "Unknown logic operation.");
            return VK_LOGIC_OP_MAX_ENUM;
        }
    }

    static VkCompareOp toVk(RenderComparisonFunction function) {
        switch (function) {
        case RenderComparisonFunction::NEVER:
            return VK_COMPARE_OP_NEVER;
        case RenderComparisonFunction::LESS:
            return VK_COMPARE_OP_LESS;
        case RenderComparisonFunction::EQUAL:
            return VK_COMPARE_OP_EQUAL;
        case RenderComparisonFunction::LESS_EQUAL:
            return VK_COMPARE_OP_LESS_OR_EQUAL;
        case RenderComparisonFunction::GREATER:
            return VK_COMPARE_OP_GREATER;
        case RenderComparisonFunction::NOT_EQUAL:
            return VK_COMPARE_OP_NOT_EQUAL;
        case RenderComparisonFunction::GREATER_EQUAL:
            return VK_COMPARE_OP_GREATER_OR_EQUAL;
        case RenderComparisonFunction::ALWAYS:
            return VK_COMPARE_OP_ALWAYS;
        default:
            assert(false && "Unknown comparison function.");
            return VK_COMPARE_OP_MAX_ENUM;
        }
    }

    static VkStencilOp toVk(RenderStencilOp operation) {
        switch (operation) {
        case RenderStencilOp::KEEP:
            return VK_STENCIL_OP_KEEP;
        case RenderStencilOp::ZERO:
            return VK_STENCIL_OP_ZERO;
        case RenderStencilOp::REPLACE:
            return VK_STENCIL_OP_REPLACE;
        case RenderStencilOp::INCREMENT_AND_CLAMP:
            return VK_STENCIL_OP_INCREMENT_AND_CLAMP;
        case RenderStencilOp::DECREMENT_AND_CLAMP:
            return VK_STENCIL_OP_DECREMENT_AND_CLAMP;
        case RenderStencilOp::INVERT:
            return VK_STENCIL_OP_INVERT;
        case RenderStencilOp::INCREMENT_AND_WRAP:
            return VK_STENCIL_OP_INCREMENT_AND_WRAP;
        case RenderStencilOp::DECREMENT_AND_WRAP:
            return VK_STENCIL_OP_DECREMENT_AND_WRAP;
        default:
            assert(false && "Unknown stencil operation.");
            return VK_STENCIL_OP_MAX_ENUM;
        }
    }

    static VkDescriptorType toVk(RenderDescriptorRangeType type) {
        switch (type) {
        case RenderDescriptorRangeType::CONSTANT_BUFFER:
            return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        case RenderDescriptorRangeType::FORMATTED_BUFFER:
            return VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;
        case RenderDescriptorRangeType::READ_WRITE_FORMATTED_BUFFER:
            return VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER;
        case RenderDescriptorRangeType::TEXTURE:
            return VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        case RenderDescriptorRangeType::READ_WRITE_TEXTURE:
            return VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        case RenderDescriptorRangeType::SAMPLER:
            return VK_DESCRIPTOR_TYPE_SAMPLER;
        case RenderDescriptorRangeType::STRUCTURED_BUFFER:
            return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        case RenderDescriptorRangeType::READ_WRITE_STRUCTURED_BUFFER:
            return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        case RenderDescriptorRangeType::BYTE_ADDRESS_BUFFER:
            return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        case RenderDescriptorRangeType::READ_WRITE_BYTE_ADDRESS_BUFFER:
            return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        case RenderDescriptorRangeType::ACCELERATION_STRUCTURE:
            return VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
        case RenderDescriptorRangeType::CONSTANT_BUFFER_DYNAMIC:
            return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        default:
            assert(false && "Unknown descriptor range type.");
            return VK_DESCRIPTOR_TYPE_MAX_ENUM;
        }
    }

    static VkFilter toVk(RenderFilter filter) {
        switch (filter) {
        case RenderFilter::NEAREST:
            return VK_FILTER_NEAREST;
        case RenderFilter::LINEAR:
            return VK_FILTER_LINEAR;
        default:
            assert(false && "Unknown filter.");
            return VK_FILTER_MAX_ENUM;
        }
    }

    static VkSamplerMipmapMode toVk(RenderMipmapMode mode) {
        switch (mode) {
        case RenderMipmapMode::NEAREST:
            return VK_SAMPLER_MIPMAP_MODE_NEAREST;
        case RenderMipmapMode::LINEAR:
            return VK_SAMPLER_MIPMAP_MODE_LINEAR;
        default:
            assert(false && "Unknown mipmap mode.");
            return VK_SAMPLER_MIPMAP_MODE_MAX_ENUM;
        }
    }

    static VkSamplerAddressMode toVk(RenderTextureAddressMode mode, bool samplerMirrorClampToEdgeSupported) {
        switch (mode) {
        case RenderTextureAddressMode::WRAP:
            return VK_SAMPLER_ADDRESS_MODE_REPEAT;
        case RenderTextureAddressMode::MIRROR:
            return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
        case RenderTextureAddressMode::CLAMP:
            return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        case RenderTextureAddressMode::BORDER:
            return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        case RenderTextureAddressMode::MIRROR_ONCE:
            assert(samplerMirrorClampToEdgeSupported && "MIRROR_ONCE is not supported when samplerMirrorClampToEdge is not supported.");
            return VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE;
        default:
            assert(false && "Unknown texture address mode.");
            return VK_SAMPLER_ADDRESS_MODE_MAX_ENUM;
        }
    }

    static VkBorderColor toVk(RenderBorderColor color) {
        switch (color) {
        case RenderBorderColor::TRANSPARENT_BLACK:
            return VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
        case RenderBorderColor::OPAQUE_BLACK:
            return VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
        case RenderBorderColor::OPAQUE_WHITE:
            return VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
        default:
            assert(false && "Unknown border color.");
            return VK_BORDER_COLOR_MAX_ENUM;
        }
    }

    static VkAccelerationStructureTypeKHR toVk(RenderAccelerationStructureType type) {
        switch (type) {
        case RenderAccelerationStructureType::TOP_LEVEL:
            return VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
        case RenderAccelerationStructureType::BOTTOM_LEVEL:
            return VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        default:
            assert(false && "Unknown acceleration structure type.");
            return VK_ACCELERATION_STRUCTURE_TYPE_MAX_ENUM_KHR;
        }
    }
    
    static VkPipelineStageFlags toStageFlags(RenderBarrierStages stages, bool geometrySupported, bool rtSupported) {
        VkPipelineStageFlags flags = 0;

        if (stages & RenderBarrierStage::GRAPHICS) {
            flags |= VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT;
            flags |= VK_PIPELINE_STAGE_VERTEX_INPUT_BIT;
            flags |= VK_PIPELINE_STAGE_VERTEX_SHADER_BIT;
            flags |= VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
            flags |= VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
            flags |= VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
            flags |= VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;

            if (geometrySupported) {
                flags |= VK_PIPELINE_STAGE_GEOMETRY_SHADER_BIT;
            }
        }

        if (stages & RenderBarrierStage::COMPUTE) {
            flags |= VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;

            if (rtSupported) {
                flags |= VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
                flags |= VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR;
            }
        }

        if (stages & RenderBarrierStage::COPY) {
            flags |= VK_PIPELINE_STAGE_TRANSFER_BIT;
            flags |= VK_PIPELINE_STAGE_HOST_BIT;
        }

        return flags;
    }

    // mk9-lauta (2026-12-26): SetVulkanExactStages: of the barrier's stages, those that use an image in this layout, or
    // this buffer.
    static VkPipelineStageFlags toUsedStages(RenderBarrierStages stages, RenderTextureLayout layout, bool geometrySupported, bool rtSupported) {
        constexpr VkPipelineStageFlags depthTests = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        VkPipelineStageFlags flags = toStageFlags(stages & RenderBarrierStage::COMPUTE, geometrySupported, rtSupported);
        flags |= (stages & RenderBarrierStage::COPY) ? VK_PIPELINE_STAGE_TRANSFER_BIT : 0;
        if (stages & RenderBarrierStage::GRAPHICS) {
            switch (layout) {
            case RenderTextureLayout::SHADER_READ: {
                // MK9_TEST_WRONG_STAGES in the environment: a mistake for the validator to find (phone_gpu.py --sync),
                // which shows that its silence means something.
                static const bool wrong = std::getenv("MK9_TEST_WRONG_STAGES") != nullptr;
                flags |= wrong ? VK_PIPELINE_STAGE_VERTEX_SHADER_BIT : VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
                break;
            }
            case RenderTextureLayout::COLOR_WRITE:
            case RenderTextureLayout::PRESENT:  // (the screen's image goes and comes back in the stage that waits for it)
                flags |= VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
                break;
            case RenderTextureLayout::DEPTH_WRITE:
                flags |= depthTests;
                break;
            case RenderTextureLayout::DEPTH_READ:
                flags |= depthTests | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
                break;
            default:
                flags |= toStageFlags(RenderBarrierStage::GRAPHICS, geometrySupported, rtSupported);
                break;
            }
        }

        return flags;
    }

    static VkPipelineStageFlags toUsedStages(RenderBarrierStages stages, const RenderBufferDesc &desc, bool geometrySupported, bool rtSupported) {
        VkPipelineStageFlags flags = toStageFlags(stages & (RenderBarrierStage::COMPUTE | RenderBarrierStage::COPY), geometrySupported, rtSupported);
        if (stages & RenderBarrierStage::GRAPHICS) {
            constexpr RenderBufferFlags inputs = RenderBufferFlag::VERTEX | RenderBufferFlag::INDEX;
            const bool shaders = (desc.flags & ~(inputs | RenderBufferFlag::HOST_CACHED)) || !(desc.flags & inputs);
            flags |= (desc.flags & inputs) ? VK_PIPELINE_STAGE_VERTEX_INPUT_BIT : 0;
            flags |= shaders ? (VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT) : 0;
        }

        return flags;
    }

    static VkShaderStageFlagBits toStage(RenderRaytracingPipelineLibrarySymbolType type) {
        switch (type) {
        case RenderRaytracingPipelineLibrarySymbolType::RAYGEN:
            return VK_SHADER_STAGE_RAYGEN_BIT_KHR;
        case RenderRaytracingPipelineLibrarySymbolType::MISS:
            return VK_SHADER_STAGE_MISS_BIT_KHR;
        case RenderRaytracingPipelineLibrarySymbolType::CLOSEST_HIT:
            return VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR;
        case RenderRaytracingPipelineLibrarySymbolType::ANY_HIT:
            return VK_SHADER_STAGE_ANY_HIT_BIT_KHR;
        case RenderRaytracingPipelineLibrarySymbolType::INTERSECTION:
            return VK_SHADER_STAGE_INTERSECTION_BIT_KHR;
        case RenderRaytracingPipelineLibrarySymbolType::CALLABLE:
            return VK_SHADER_STAGE_CALLABLE_BIT_KHR;
        default:
            assert(false && "Unknown raytracing pipeline library symbol type.");
            return VkShaderStageFlagBits(0);
        }
    }

    static uint32_t toFamilyIndex(RenderCommandListType type) {
        switch (type) {
        case RenderCommandListType::DIRECT:
            return 0;
        case RenderCommandListType::COMPUTE:
            return 1;
        case RenderCommandListType::COPY:
            return 2;
        default:
            assert(false && "Unknown command list type.");
            return 0;
        }
    }

    static VkIndexType toIndexType(RenderFormat format) {
        switch (format) {
        case RenderFormat::R8_UINT:
            return VK_INDEX_TYPE_UINT8_EXT;
        case RenderFormat::R16_UINT:
            return VK_INDEX_TYPE_UINT16;
        case RenderFormat::R32_UINT:
            return VK_INDEX_TYPE_UINT32;
        default:
            assert(false && "Format is not supported as an index type.");
            return VK_INDEX_TYPE_MAX_ENUM;
        }
    }

    static VkBuildAccelerationStructureFlagsKHR toRTASBuildFlags(bool preferFastBuild, bool preferFastTrace) {
        VkBuildAccelerationStructureFlagsKHR flags = 0;
        flags |= preferFastBuild ? VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR : 0;
        flags |= preferFastTrace ? VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR : 0;
        return flags;
    }
    
    static VkImageLayout toImageLayout(RenderTextureLayout layout) {
        switch (layout) {
        case RenderTextureLayout::UNKNOWN:
            return VK_IMAGE_LAYOUT_UNDEFINED;
        case RenderTextureLayout::GENERAL:
            return VK_IMAGE_LAYOUT_GENERAL;
        case RenderTextureLayout::SHADER_READ:
            return VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        case RenderTextureLayout::COLOR_WRITE:
            return VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        case RenderTextureLayout::DEPTH_WRITE:
            return VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        case RenderTextureLayout::DEPTH_READ:
            return VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        case RenderTextureLayout::COPY_SOURCE:
            return VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        case RenderTextureLayout::COPY_DEST:
            return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        case RenderTextureLayout::RESOLVE_SOURCE:
            return VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        case RenderTextureLayout::RESOLVE_DEST:
            return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        case RenderTextureLayout::PRESENT:
            return VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        default:
            assert(false && "Unknown texture layout.");
            return VK_IMAGE_LAYOUT_UNDEFINED;
        }
    }

    static VkImageAspectFlags toViewAspectFlags(const RenderFormat format, const RenderTextureFlags flags) {
        if ((flags & RenderTextureFlag::DEPTH_TARGET) == 0) {
            return VK_IMAGE_ASPECT_COLOR_BIT;
        }

        // A stencil-only image has no depth aspect.
        return (format == RenderFormat::S8_UINT) ? VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_DEPTH_BIT;
    }

    static VkImageAspectFlags toAspectFlags(const RenderFormat format, const RenderTextureFlags flags) {
        VkImageAspectFlags aspect = toViewAspectFlags(format, flags);
        if ((flags & RenderTextureFlag::DEPTH_TARGET) != 0 && RenderFormatIsStencil(format)) {
            aspect |= VK_IMAGE_ASPECT_STENCIL_BIT;
        }
        return aspect;
    }

    static VkComponentSwizzle toVk(RenderSwizzle swizzle) {
        switch (swizzle) {
        case RenderSwizzle::IDENTITY:
            return VK_COMPONENT_SWIZZLE_IDENTITY;
        case RenderSwizzle::ZERO:
            return VK_COMPONENT_SWIZZLE_ZERO;
        case RenderSwizzle::ONE:
            return VK_COMPONENT_SWIZZLE_ONE;
        case RenderSwizzle::R:
            return VK_COMPONENT_SWIZZLE_R;
        case RenderSwizzle::G:
            return VK_COMPONENT_SWIZZLE_G;
        case RenderSwizzle::B:
            return VK_COMPONENT_SWIZZLE_B;
        case RenderSwizzle::A:
            return VK_COMPONENT_SWIZZLE_A;
        default:
            assert(false && "Unknown swizzle type.");
            return VK_COMPONENT_SWIZZLE_IDENTITY;
        }
    }

    static RenderDeviceType toDeviceType(VkPhysicalDeviceType type) {
        switch (type) {
        case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
            return RenderDeviceType::INTEGRATED;
        case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
            return RenderDeviceType::DISCRETE;
        case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
            return RenderDeviceType::VIRTUAL;
        case VK_PHYSICAL_DEVICE_TYPE_CPU:
            return RenderDeviceType::CPU;
        default:
            return RenderDeviceType::UNKNOWN;
        }
    }

    static void setObjectName(VkDevice device, VkObjectType objectType, uint64_t object, const std::string &name) {
#   ifdef VULKAN_OBJECT_NAMES_ENABLED
        VkDebugUtilsObjectNameInfoEXT nameInfo = {};
        nameInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT;
        nameInfo.objectType = objectType;
        nameInfo.objectHandle = object;
        nameInfo.pObjectName = name.c_str();
        VkResult res = vkSetDebugUtilsObjectNameEXT(device, &nameInfo);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkSetDebugUtilsObjectNameEXT failed with error code 0x%X.\n", res);
            return;
        }
#   endif
    }

    static void fillSpecInfo(const RenderSpecConstant *specConstants, uint32_t specConstantsCount,
        VkSpecializationInfo &specInfo, VkSpecializationMapEntry *specEntries, uint32_t *specData)
    {
        for (uint32_t i = 0; i < specConstantsCount; i++) {
            VkSpecializationMapEntry &entry = specEntries[i];
            entry.constantID = specConstants[i].index;
            entry.offset = i * sizeof(uint32_t);
            entry.size = sizeof(uint32_t);
            specData[i] = specConstants[i].value;
        }

        specInfo.mapEntryCount = specConstantsCount;
        specInfo.pMapEntries = specEntries;
        specInfo.dataSize = specConstantsCount * sizeof(uint32_t);
        specInfo.pData = specData;
    }

    // Underlying implementation for popcount
    // https://stackoverflow.com/questions/109023/how-to-count-the-number-of-set-bits-in-a-32-bit-integer
    static int numberOfSetBits(uint32_t i) {
        i = i - ((i >> 1) & 0x55555555);
        i = (i & 0x33333333) + ((i >> 2) & 0x33333333);
        return (((i + (i >> 4)) & 0x0F0F0F0F) * 0x01010101) >> 24;
    }

    // VulkanBuffer

    VulkanBuffer::VulkanBuffer(VulkanDevice *device, VulkanPool *pool, const RenderBufferDesc &desc) {
        assert(device != nullptr);

        this->device = device;
        this->pool = pool;
        this->desc = desc;

        const RenderBufferFlags storageFormattedMask = (RenderBufferFlag::STORAGE | RenderBufferFlag::FORMATTED);
        VkBufferCreateInfo bufferInfo = {};
        bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bufferInfo.size = desc.size;
        bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        bufferInfo.usage |= (desc.flags & RenderBufferFlag::VERTEX) ? VK_BUFFER_USAGE_VERTEX_BUFFER_BIT : 0;
        bufferInfo.usage |= (desc.flags & RenderBufferFlag::INDEX) ? VK_BUFFER_USAGE_INDEX_BUFFER_BIT : 0;
        bufferInfo.usage |= (desc.flags & RenderBufferFlag::STORAGE) ? VK_BUFFER_USAGE_STORAGE_BUFFER_BIT : 0;
        bufferInfo.usage |= (desc.flags & RenderBufferFlag::CONSTANT) ? VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT : 0;
        bufferInfo.usage |= (desc.flags & RenderBufferFlag::FORMATTED) ? VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT : 0;
        bufferInfo.usage |= ((desc.flags & storageFormattedMask) == storageFormattedMask) ? VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT : 0;
        bufferInfo.usage |= (desc.flags & RenderBufferFlag::ACCELERATION_STRUCTURE) ? VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR : 0;
        bufferInfo.usage |= (desc.flags & RenderBufferFlag::ACCELERATION_STRUCTURE_SCRATCH) ? VK_BUFFER_USAGE_STORAGE_BUFFER_BIT : 0;
        bufferInfo.usage |= (desc.flags & RenderBufferFlag::ACCELERATION_STRUCTURE_INPUT) ? VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR : 0;
        bufferInfo.usage |= (desc.flags & RenderBufferFlag::SHADER_BINDING_TABLE) ? VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR : 0;
        
        const uint32_t deviceAddressMask = RenderBufferFlag::CONSTANT | RenderBufferFlag::ACCELERATION_STRUCTURE | RenderBufferFlag::ACCELERATION_STRUCTURE_SCRATCH | RenderBufferFlag::ACCELERATION_STRUCTURE_INPUT | RenderBufferFlag::SHADER_BINDING_TABLE;
        const bool useDeviceAddress = device->capabilities.bufferDeviceAddress && (desc.flags & deviceAddressMask);
        bufferInfo.usage |= useDeviceAddress ? VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT : 0;
        
        VmaAllocationCreateInfo createInfo = {};
        /* TODO: Debug pools.
        createInfo.pool = (pool != nullptr) ? pool->vk : VK_NULL_HANDLE;
        */
        createInfo.usage = VMA_MEMORY_USAGE_AUTO;

        switch (desc.heapType) {
        case RenderHeapType::DEFAULT:
            bufferInfo.usage |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
            bufferInfo.usage |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            createInfo.preferredFlags |= VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
            break;
        case RenderHeapType::UPLOAD:
            bufferInfo.usage |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
            // banjo-nx: HOST_CACHED asks for cached host memory (random access) instead of write-combined.
            createInfo.flags |= (desc.flags & RenderBufferFlag::HOST_CACHED) ? VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT
                                                                             : VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
            break;
        case RenderHeapType::READBACK:
            bufferInfo.usage |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            createInfo.flags |= VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;
            break;
        case RenderHeapType::GPU_UPLOAD:
            bufferInfo.usage |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
            bufferInfo.usage |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            createInfo.flags |= VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
            createInfo.requiredFlags |= VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
            break;
        default:
            assert(false && "Unknown heap type.");
            break;
        }

        if (desc.committed) {
            createInfo.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
        }

        // Host-visible heaps stay mapped for the buffer's lifetime, so map() is a pointer read
        // instead of a vkMapMemory/vkUnmapMemory pair (VMA maps and unmaps the whole block when its
        // reference count goes from/to zero).
        if ((desc.heapType == RenderHeapType::UPLOAD) || (desc.heapType == RenderHeapType::READBACK) || (desc.heapType == RenderHeapType::GPU_UPLOAD)) {
            createInfo.flags |= VMA_ALLOCATION_CREATE_MAPPED_BIT;
        }

        VkDeviceSize minAlignment = 0;

        // The specification imposes an alignment requirement for SBTs.
        if (desc.flags & RenderBufferFlag::SHADER_BINDING_TABLE) {
            minAlignment = device->rtPipelineProperties.shaderGroupBaseAlignment;
        }

        VkResult res;
        if (minAlignment > 0) {
            res = vmaCreateBufferWithAlignment(device->allocator, &bufferInfo, &createInfo, minAlignment, &vk, &allocation, &allocationInfo);
        }
        else {
            res = vmaCreateBuffer(device->allocator, &bufferInfo, &createInfo, &vk, &allocation, &allocationInfo);
        }

        if (res != VK_SUCCESS) {
            fprintf(stderr, "vmaCreateBuffer failed with error code 0x%X.\n", res);
            return;
        }
    }

    VulkanBuffer::~VulkanBuffer() {
        if (vk != VK_NULL_HANDLE) {
            vmaDestroyBuffer(device->allocator, vk, allocation);
        }
    }

    void *VulkanBuffer::map(uint32_t subresource, const RenderRange *readRange) {
        if (allocationInfo.pMappedData != nullptr) {
            // mk9-lauta (2026-12-25): what the GPU wrote, seen by the CPU: cached memory of a phone is not coherent
            // with every GPU (nothing where it is, as on PCs).
            if (desc.heapType == RenderHeapType::READBACK) {
                vmaInvalidateAllocation(device->allocator, allocation, 0, VK_WHOLE_SIZE);
            }

            return allocationInfo.pMappedData;
        }

        void *data = nullptr;
        VkResult res = vmaMapMemory(device->allocator, allocation, &data);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vmaMapMemory failed with error code 0x%X.\n", res);
            return nullptr;
        }

        return data;
    }

    void VulkanBuffer::unmap(uint32_t subresource, const RenderRange *writtenRange) {
        if (allocationInfo.pMappedData != nullptr) {
            // Persistently mapped. banjo-nx: the written range is published to the GPU (a cache clean on cached,
            // non-coherent memory; VMA does nothing on coherent memory).
            if ((writtenRange != nullptr) && (writtenRange->end > writtenRange->begin)) {
                vmaFlushAllocation(device->allocator, allocation, writtenRange->begin, writtenRange->end - writtenRange->begin);
            }

            return;
        }

        vmaUnmapMemory(device->allocator, allocation);
    }

    std::unique_ptr<RenderBufferFormattedView> VulkanBuffer::createBufferFormattedView(RenderFormat format) {
        return std::make_unique<VulkanBufferFormattedView>(this, format);
    }

    void VulkanBuffer::setName(const std::string &name) {
        setObjectName(device->vk, VK_OBJECT_TYPE_BUFFER, uint64_t(vk), name);
    }

    uint64_t VulkanBuffer::getDeviceAddress() const {
        assert((desc.flags & RenderBufferFlag::DEVICE_ADDRESSABLE) != 0 && "Buffer must have been created with GPU_ADDRESSABLE flag.");
        // mk9-lauta (2026-12-26): every draw wants the memory exports' one, and a buffer's never changes. In Android's
        // emulator the question goes to the PC and back: a third of the render thread's time.
        if (const uint64_t known = deviceAddress.load(std::memory_order_relaxed); known != 0) {
            return known;
        }

        VkBufferDeviceAddressInfo info;
        info.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
        info.pNext = nullptr;
        info.buffer = vk;
        // mk9-lauta (2026-11-15): the device's own function (VulkanDevice::getBufferDeviceAddress); 0 without one
        // (the renderer does not start on such a device: renut_gpu's VulkanCanDraw)
        const uint64_t address = device->getBufferDeviceAddress != nullptr ? device->getBufferDeviceAddress(device->vk, &info) : 0;
        deviceAddress.store(address, std::memory_order_relaxed);
        return address;
    }

    // VulkanBufferFormattedView

    VulkanBufferFormattedView::VulkanBufferFormattedView(VulkanBuffer *buffer, RenderFormat format) {
        assert(buffer != nullptr);
        assert((buffer->desc.flags & RenderBufferFlag::FORMATTED) && "Buffer must allow formatted views.");

        this->buffer = buffer;

        VkBufferViewCreateInfo createInfo = {};
        createInfo.sType = VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO;
        createInfo.buffer = buffer->vk;
        createInfo.format = toVk(format);
        createInfo.offset = 0;
        createInfo.range = buffer->desc.size;

        VkResult res = vkCreateBufferView(buffer->device->vk, &createInfo, nullptr, &vk);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreateBufferView failed with error code 0x%X.\n", res);
            return;
        }
    }

    VulkanBufferFormattedView::~VulkanBufferFormattedView() {
        if (vk != VK_NULL_HANDLE) {
            vkDestroyBufferView(buffer->device->vk, vk, nullptr);
        }
    }

    // VulkanTexture

    VulkanTexture::VulkanTexture(VulkanDevice *device, VulkanPool *pool, const RenderTextureDesc &desc) {
        assert(device != nullptr);

        this->device = device;
        this->pool = pool;
        this->desc = desc;
        this->ownership = true;

        VkImageCreateInfo imageInfo = {};
        imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        imageInfo.imageType = toImageType(desc.dimension);
        imageInfo.format = toVk(desc.format);
        imageInfo.extent.width = uint32_t(desc.width);
        imageInfo.extent.height = desc.height;
        imageInfo.extent.depth = desc.depth;
        imageInfo.mipLevels = desc.mipLevels;
        imageInfo.arrayLayers = desc.arraySize;
        imageInfo.samples = VkSampleCountFlagBits(desc.multisampling.sampleCount);
        imageInfo.tiling = toVk(desc.textureArrangement);
        imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        imageInfo.usage |= (desc.flags & RenderTextureFlag::RENDER_TARGET) ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0;
        imageInfo.usage |= (desc.flags & RenderTextureFlag::DEPTH_TARGET) ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : 0;
        imageInfo.usage |= (desc.flags & RenderTextureFlag::STORAGE) ? VK_IMAGE_USAGE_STORAGE_BIT : 0;

#   if defined(__SWITCH__)
        // NVK only gives a depth image a ZCULL (hierarchical Z) plane when it is written as a depth
        // attachment and nothing else: TRANSFER_DST makes it ineligible (nvk_image.c,
        // ZCULL_COMPATIBLE_IMAGE_USAGE). Depth targets are only ever cleared with
        // vkCmdClearAttachments and written by draws, so the transfer destination usage is dropped.
        // This only has an effect with a Mesa build that enables ZCULL on Horizon.
        if (desc.flags & RenderTextureFlag::DEPTH_TARGET) {
            imageInfo.usage &= ~VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        }
#   endif

        if (desc.multisampling.sampleLocationsEnabled && (desc.flags & RenderTextureFlag::DEPTH_TARGET)) {
            imageInfo.flags |= VK_IMAGE_CREATE_SAMPLE_LOCATIONS_COMPATIBLE_DEPTH_BIT_EXT;
        }

        if (desc.flags & RenderTextureFlag::CUBE) {
            imageInfo.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
        }

        imageFormat = imageInfo.format;
        fillSubresourceRange();

        VmaAllocationCreateInfo createInfo = {};
        createInfo.pool = (pool != nullptr) ? pool->vk : VK_NULL_HANDLE;
        createInfo.preferredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;

        if (desc.committed) {
            createInfo.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
        }

        VkResult res = vmaCreateImage(device->allocator, &imageInfo, &createInfo, &vk, &allocation, &allocationInfo);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vmaCreateImage failed with error code 0x%X.\n", res);
            return;
        }

        createImageView(imageInfo.format);
    }

    VulkanTexture::VulkanTexture(VulkanDevice *device, VkImage image) {
        assert(device != nullptr);
        assert(image != VK_NULL_HANDLE);

        this->device = device;
        vk = image;
        usedStages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;  // mk9-lauta: the screen's: its semaphore is waited for there
    }

    VulkanTexture::~VulkanTexture() {
        if (imageView != VK_NULL_HANDLE) {
            vkDestroyImageView(device->vk, imageView, nullptr);
        }

        if (ownership && (vk != VK_NULL_HANDLE)) {
            vmaDestroyImage(device->allocator, vk, allocation);
        }
    }
    
    void VulkanTexture::createImageView(VkFormat format) {
        VkImageView view = VK_NULL_HANDLE;
        VkImageViewCreateInfo viewInfo = {};
        viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image = vk;
        viewInfo.viewType = toImageViewType(RenderTextureDimensionToView(desc.dimension), desc.arraySize);
        viewInfo.format = format;
        viewInfo.components.r = VK_COMPONENT_SWIZZLE_IDENTITY;
        viewInfo.components.g = VK_COMPONENT_SWIZZLE_IDENTITY;
        viewInfo.components.b = VK_COMPONENT_SWIZZLE_IDENTITY;
        viewInfo.components.a = VK_COMPONENT_SWIZZLE_IDENTITY;
        viewInfo.subresourceRange = imageSubresourceRange;
        
        VkResult res = vkCreateImageView(device->vk, &viewInfo, nullptr, &imageView);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreateImageView failed with error code 0x%X.\n", res);
            return;
        }
    }

    std::unique_ptr<RenderTextureView> VulkanTexture::createTextureView(const RenderTextureViewDesc &desc) const {
        return std::make_unique<VulkanTextureView>(this, desc);
    }

    void VulkanTexture::setName(const std::string &name) {
        setObjectName(device->vk, VK_OBJECT_TYPE_IMAGE, uint64_t(vk), name);
    }

    void VulkanTexture::fillSubresourceRange() {
        imageSubresourceRange.aspectMask = toViewAspectFlags(desc.format, desc.flags);
        imageSubresourceRange.baseMipLevel = 0;
        imageSubresourceRange.levelCount = desc.mipLevels;
        imageSubresourceRange.baseArrayLayer = 0;
        imageSubresourceRange.layerCount = desc.arraySize;
    }

    // VulkanTextureView

    VulkanTextureView::VulkanTextureView(const VulkanTexture *texture, const RenderTextureViewDesc &desc) {
        assert(texture != nullptr);
        assert(desc.mipSlice < texture->desc.mipLevels);
        assert(desc.arrayIndex < texture->desc.arraySize);

        this->texture = texture;
        this->desc = desc;

        const uint32_t mipLevels = std::min(desc.mipLevels, texture->desc.mipLevels - desc.mipSlice);
        const uint32_t arraySize = std::min(desc.arraySize, texture->desc.arraySize - desc.arrayIndex);

        // banjo-nx (2026-10-18): an S8_UINT view of a combined depth/stencil target is its stencil plane (Vulkan: the
        // image's own format with the stencil aspect), for Renut's depth resolve words.
        const bool stencilView = desc.format == RenderFormat::S8_UINT && (texture->desc.flags & RenderTextureFlag::DEPTH_TARGET) &&
                                 texture->desc.format != RenderFormat::S8_UINT && RenderFormatIsStencil(texture->desc.format);

        VkImageViewCreateInfo viewInfo = {};
        viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image = texture->vk;
        viewInfo.viewType = toImageViewType(desc.dimension, arraySize);
        viewInfo.format = toVk(stencilView ? texture->desc.format : desc.format);
        viewInfo.components.r = toVk(desc.componentMapping.r);
        viewInfo.components.g = toVk(desc.componentMapping.g);
        viewInfo.components.b = toVk(desc.componentMapping.b);
        viewInfo.components.a = toVk(desc.componentMapping.a);
        viewInfo.subresourceRange.aspectMask =
            stencilView ? VK_IMAGE_ASPECT_STENCIL_BIT : toViewAspectFlags(texture->desc.format, texture->desc.flags);
        viewInfo.subresourceRange.baseMipLevel = desc.mipSlice;
        viewInfo.subresourceRange.levelCount = mipLevels;
        viewInfo.subresourceRange.baseArrayLayer = desc.arrayIndex;
        viewInfo.subresourceRange.layerCount = arraySize;

        // mk9-lauta (2026-12-22): 8 bits a component is all these textures have, and what a Mali keeps in its texture
        // cache is half as large with them as with the 16-bit floats ASTC's texels are otherwise. (The sRGB ones are.)
        VkImageViewASTCDecodeModeEXT decodeMode = {};
        if (texture->device->astcDecodeModeSupported && viewInfo.format == VK_FORMAT_ASTC_4x4_UNORM_BLOCK) {
            decodeMode.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_ASTC_DECODE_MODE_EXT;
            decodeMode.decodeMode = VK_FORMAT_R8G8B8A8_UNORM;
            viewInfo.pNext = &decodeMode;
        }

        VkResult res = vkCreateImageView(texture->device->vk, &viewInfo, nullptr, &vk);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreateImageView failed with error code 0x%X.\n", res);
            return;
        }
    }

    VulkanTextureView::~VulkanTextureView() {
        if (vk != VK_NULL_HANDLE) {
            vkDestroyImageView(texture->device->vk, vk, nullptr);
        }
    }

    // VulkanAccelerationStructure

    VulkanAccelerationStructure::VulkanAccelerationStructure(VulkanDevice *device, const RenderAccelerationStructureDesc &desc) {
        assert(device != nullptr);
        assert(desc.buffer.ref != nullptr);

        this->device = device;
        this->type = desc.type;

        const VulkanBuffer *interfaceBuffer = static_cast<const VulkanBuffer *>(desc.buffer.ref);
        VkAccelerationStructureCreateInfoKHR createInfo = {};
        createInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
        createInfo.buffer = interfaceBuffer->vk;
        createInfo.offset = desc.buffer.offset;
        createInfo.size = desc.size;
        createInfo.type = toVk(desc.type);

        VkResult res = vkCreateAccelerationStructureKHR(device->vk, &createInfo, nullptr, &vk);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreateAccelerationStructureKHR failed with error code 0x%X.\n", res);
            return;
        }
    }

    VulkanAccelerationStructure::~VulkanAccelerationStructure() {
        if (vk != VK_NULL_HANDLE) {
            vkDestroyAccelerationStructureKHR(device->vk, vk, nullptr);
        }
    }

    // VulkanDescriptorSetLayout

    // mk9-lauta (2026-12-26): RenderDescriptorRange::stages.
    static VkShaderStageFlags toVkStages(RenderShaderStageFlags stages) {
        if (stages == 0) {
            return VK_SHADER_STAGE_ALL;
        }

        VkShaderStageFlags flags = 0;
        flags |= (stages & RenderShaderStageFlag::VERTEX) ? VK_SHADER_STAGE_VERTEX_BIT : 0;
        flags |= (stages & RenderShaderStageFlag::GEOMETRY) ? VK_SHADER_STAGE_GEOMETRY_BIT : 0;
        flags |= (stages & RenderShaderStageFlag::PIXEL) ? VK_SHADER_STAGE_FRAGMENT_BIT : 0;
        flags |= (stages & RenderShaderStageFlag::COMPUTE) ? VK_SHADER_STAGE_COMPUTE_BIT : 0;
        return flags;
    }

    VulkanDescriptorSetLayout::VulkanDescriptorSetLayout(VulkanDevice *device, const RenderDescriptorSetDesc &descriptorSetDesc) {
        assert(device != nullptr);

        this->device = device;

        // Gather immutable sampler handles.
        thread_local std::vector<VkSampler> samplerHandles;
        samplerHandles.clear();

        for (uint32_t i = 0; i < descriptorSetDesc.descriptorRangesCount; i++) {
            const RenderDescriptorRange &srcRange = descriptorSetDesc.descriptorRanges[i];
            if (srcRange.immutableSampler != nullptr) {
                for (uint32_t j = 0; j < srcRange.count; j++) {
                    const VulkanSampler *interfaceSampler = static_cast<const VulkanSampler *>(srcRange.immutableSampler[j]);
                    assert(interfaceSampler != nullptr);
                    samplerHandles.emplace_back(interfaceSampler->vk);
                }
            }
        }
        
        // Create bindings.
        uint32_t immutableSamplerIndex = 0;
        for (uint32_t i = 0; i < descriptorSetDesc.descriptorRangesCount; i++) {
            const RenderDescriptorRange &srcRange = descriptorSetDesc.descriptorRanges[i];
            VkDescriptorSetLayoutBinding dstBinding = {};
            dstBinding.binding = srcRange.binding;
            dstBinding.descriptorCount = srcRange.count;
            dstBinding.stageFlags = toVkStages(srcRange.stages);
            dstBinding.descriptorType = toVk(srcRange.type);
            if (srcRange.immutableSampler != nullptr) {
                dstBinding.pImmutableSamplers = &samplerHandles[immutableSamplerIndex];
                immutableSamplerIndex += srcRange.count;
            }

            uint32_t indexBase = uint32_t(descriptorIndexBases.size());
            uint32_t bindingIndex = uint32_t(setBindings.size());
            for (uint32_t j = 0; j < srcRange.count; j++) {
                descriptorIndexBases.emplace_back(indexBase);
                descriptorBindingIndices.emplace_back(bindingIndex);
            }

            setBindings.emplace_back(dstBinding);
        }

        VkDescriptorSetLayoutCreateInfo setLayoutInfo = {};
        setLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        setLayoutInfo.pBindings = !setBindings.empty() ? setBindings.data() : nullptr;
        setLayoutInfo.bindingCount = uint32_t(setBindings.size());
        
        thread_local std::vector<VkDescriptorBindingFlags> bindingFlags;
        VkDescriptorSetLayoutBindingFlagsCreateInfo flagsInfo = {};
        if (descriptorSetDesc.lastRangeIsBoundless && (descriptorSetDesc.descriptorRangesCount > 0)) {
            bindingFlags.clear();
            // mk9-lauta (2026-12-22): the ranges before the last one as well: Renut's draws have their samplers and their
            // textures in one set (render/pipeline.cpp, BuildDrawLayout), written while earlier frames use it.
            bindingFlags.resize(descriptorSetDesc.descriptorRangesCount, VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT | VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT);
            bindingFlags[descriptorSetDesc.descriptorRangesCount - 1] = VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT | VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT;

            flagsInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
            flagsInfo.pBindingFlags = bindingFlags.data();
            flagsInfo.bindingCount = uint32_t(bindingFlags.size());

            setLayoutInfo.pNext = &flagsInfo;
            setLayoutInfo.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
        }
        
        VkResult res = vkCreateDescriptorSetLayout(device->vk, &setLayoutInfo, nullptr, &vk);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreateDescriptorSetLayout failed with error code 0x%X.\n", res);
            return;
        }
    }

    VulkanDescriptorSetLayout::~VulkanDescriptorSetLayout() {
        if (vk != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(device->vk, vk, nullptr);
        }
    }

    // VulkanPipelineLayout

    VulkanPipelineLayout::VulkanPipelineLayout(VulkanDevice *device, const RenderPipelineLayoutDesc &desc) {
        assert(device != nullptr);

        this->device = device;

        VkPipelineLayoutCreateInfo layoutInfo = {};
        layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;

        for (uint32_t i = 0; i < desc.pushConstantRangesCount; i++) {
            const RenderPushConstantRange &srcRange = desc.pushConstantRanges[i];
            VkPushConstantRange dstRange = {};
            dstRange.size = srcRange.size;
            dstRange.offset = srcRange.offset;
            dstRange.stageFlags |= (srcRange.stageFlags & RenderShaderStageFlag::VERTEX) ? VK_SHADER_STAGE_VERTEX_BIT : 0;
            dstRange.stageFlags |= (srcRange.stageFlags & RenderShaderStageFlag::GEOMETRY) ? VK_SHADER_STAGE_GEOMETRY_BIT : 0;
            dstRange.stageFlags |= (srcRange.stageFlags & RenderShaderStageFlag::PIXEL) ? VK_SHADER_STAGE_FRAGMENT_BIT : 0;
            dstRange.stageFlags |= (srcRange.stageFlags & RenderShaderStageFlag::COMPUTE) ? VK_SHADER_STAGE_COMPUTE_BIT : 0;
            dstRange.stageFlags |= (srcRange.stageFlags & RenderShaderStageFlag::RAYGEN) ? VK_SHADER_STAGE_RAYGEN_BIT_KHR : 0;
            dstRange.stageFlags |= (srcRange.stageFlags & RenderShaderStageFlag::ANY_HIT) ? VK_SHADER_STAGE_ANY_HIT_BIT_KHR : 0;
            dstRange.stageFlags |= (srcRange.stageFlags & RenderShaderStageFlag::CLOSEST_HIT) ? VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR : 0;
            dstRange.stageFlags |= (srcRange.stageFlags & RenderShaderStageFlag::MISS) ? VK_SHADER_STAGE_MISS_BIT_KHR : 0;
            dstRange.stageFlags |= (srcRange.stageFlags & RenderShaderStageFlag::CALLABLE) ? VK_SHADER_STAGE_CALLABLE_BIT_KHR : 0;
            pushConstantRanges.emplace_back(dstRange);
        }

        layoutInfo.pPushConstantRanges = !pushConstantRanges.empty() ? pushConstantRanges.data() : nullptr;
        layoutInfo.pushConstantRangeCount = uint32_t(pushConstantRanges.size());

        thread_local std::vector<VkDescriptorSetLayout> setLayoutHandles;
        setLayoutHandles.clear();

        for (uint32_t i = 0; i < desc.descriptorSetDescsCount; i++) {
            VulkanDescriptorSetLayout *setLayout = new VulkanDescriptorSetLayout(device, desc.descriptorSetDescs[i]);
            descriptorSetLayouts.emplace_back(setLayout);
            setLayoutHandles.emplace_back(setLayout->vk);
        }

        layoutInfo.pSetLayouts = !setLayoutHandles.empty() ? setLayoutHandles.data() : nullptr;
        layoutInfo.setLayoutCount = uint32_t(setLayoutHandles.size());

        VkResult res = vkCreatePipelineLayout(device->vk, &layoutInfo, nullptr, &vk);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreatePipelineLayout failed with error code 0x%X.\n", res);
            return;
        }
    }

    VulkanPipelineLayout::~VulkanPipelineLayout() {
        if (vk != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(device->vk, vk, nullptr);
        }

        for (VulkanDescriptorSetLayout *setLayout : descriptorSetLayouts) {
            delete setLayout;
        }
    }

    // VulkanShader

    VulkanShader::VulkanShader(VulkanDevice *device, const void *data, uint64_t size, const char *entryPointName, RenderShaderFormat format) {
        assert(device != nullptr);
        assert(data != nullptr);
        assert(size > 0);
        assert(format != RenderShaderFormat::UNKNOWN);
        assert(format == RenderShaderFormat::SPIRV);

        this->device = device;
        this->format = format;
        this->entryPointName = (entryPointName != nullptr) ? std::string(entryPointName) : std::string();

        VkShaderModuleCreateInfo shaderInfo = {};
        shaderInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        shaderInfo.pCode = reinterpret_cast<const uint32_t *>(data);
        shaderInfo.codeSize = size;
        std::unique_lock<std::mutex> serial;
        if (SerialShaders.load(std::memory_order_relaxed)) {
            serial = LockSerialPipelines();
        }

        VkResult res = vkCreateShaderModule(device->vk, &shaderInfo, nullptr, &vk);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreateShaderModule failed with error code 0x%X.\n", res);
            return;
        }
    }

    VulkanShader::~VulkanShader() {
        std::unique_lock<std::mutex> serial;
        if (SerialShaders.load(std::memory_order_relaxed)) {
            serial = LockSerialPipelines();
        }

        if (vk != VK_NULL_HANDLE) {
            vkDestroyShaderModule(device->vk, vk, nullptr);
        }
    }

    void VulkanShader::setName(const std::string &name) {
        setObjectName(device->vk, VK_OBJECT_TYPE_SHADER_MODULE, uint64_t(vk), name);
    }

    // VulkanSampler

    VulkanSampler::VulkanSampler(VulkanDevice *device, const RenderSamplerDesc &desc) {
        assert(device != nullptr);

        this->device = device;

        VkSamplerCreateInfo samplerInfo = {};
        samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        samplerInfo.minFilter = toVk(desc.minFilter);
        samplerInfo.magFilter = toVk(desc.magFilter);
        samplerInfo.mipmapMode = toVk(desc.mipmapMode);
        samplerInfo.addressModeU = toVk(desc.addressU, device->capabilities.samplerMirrorClampToEdge);
        samplerInfo.addressModeV = toVk(desc.addressV, device->capabilities.samplerMirrorClampToEdge);
        samplerInfo.addressModeW = toVk(desc.addressW, device->capabilities.samplerMirrorClampToEdge);
        samplerInfo.mipLodBias = desc.mipLODBias;
        samplerInfo.anisotropyEnable = desc.anisotropyEnabled;
        // mk9-lauta (2026-12-22): up to what the GPU takes (1 on the Adreno 650's driver and the PowerVR GE8320's)
        samplerInfo.maxAnisotropy = std::clamp(float(desc.maxAnisotropy), 1.0f, std::max(device->physicalDeviceProperties.limits.maxSamplerAnisotropy, 1.0f));
        if (samplerInfo.maxAnisotropy <= 1.0f || !device->samplerAnisotropySupported) {
            samplerInfo.anisotropyEnable = VK_FALSE;
        }
        samplerInfo.compareEnable = desc.comparisonEnabled;
        samplerInfo.compareOp = toVk(desc.comparisonFunc);
        samplerInfo.minLod = desc.minLOD;
        samplerInfo.maxLod = desc.maxLOD;
        samplerInfo.borderColor = toVk(desc.borderColor);
        samplerInfo.unnormalizedCoordinates = VK_FALSE;

        VkResult res = vkCreateSampler(device->vk, &samplerInfo, nullptr, &vk);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreateSampler failed with error code 0x%X.\n", res);
            return;
        }
    }

    VulkanSampler::~VulkanSampler() {
        if (vk != VK_NULL_HANDLE) {
            vkDestroySampler(device->vk, vk, nullptr);
        }
    }

    // VulkanPipeline

    VulkanPipeline::VulkanPipeline(VulkanDevice *device, Type type) {
        assert(device != nullptr);
        assert(type != Type::Unknown);

        this->device = device;
        this->type = type;
    }

    VulkanPipeline::~VulkanPipeline() { }

    // VulkanComputePipeline

    VulkanComputePipeline::VulkanComputePipeline(VulkanDevice *device, const RenderComputePipelineDesc &desc) : VulkanPipeline(device, Type::Compute) {
        assert(desc.computeShader != nullptr);
        assert(desc.pipelineLayout != nullptr);
        assert((desc.threadGroupSizeX > 0) && (desc.threadGroupSizeY > 0) && (desc.threadGroupSizeZ > 0));

        std::vector<VkSpecializationMapEntry> specEntries(desc.specConstantsCount);
        std::vector<uint32_t> specData(desc.specConstantsCount);
        VkSpecializationInfo specInfo = {};
        fillSpecInfo(desc.specConstants, desc.specConstantsCount, specInfo, specEntries.data(), specData.data());

        const VulkanShader *computeShader = static_cast<const VulkanShader *>(desc.computeShader);
        VkPipelineShaderStageCreateInfo stageInfo = {};
        stageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stageInfo.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        stageInfo.module = computeShader->vk;
        stageInfo.pName = computeShader->entryPointName.c_str();
        stageInfo.pSpecializationInfo = (specInfo.mapEntryCount > 0) ? &specInfo : nullptr;

        const VulkanPipelineLayout *pipelineLayout = static_cast<const VulkanPipelineLayout *>(desc.pipelineLayout);
        VkComputePipelineCreateInfo pipelineInfo = {};
        pipelineInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        pipelineInfo.layout = pipelineLayout->vk;
        pipelineInfo.stage = stageInfo;

#   if defined(__SWITCH__)
        // SwitchPipelineCacheSaveOnMiss: see the graphics pipelines.
        VkPipelineCreationFeedback creationFeedback = {};
        VkPipelineCreationFeedback stageFeedback = {};
        VkPipelineCreationFeedbackCreateInfo feedbackInfo = {};
        const bool countMisses = SwitchPipelineCacheSaveOnMiss.load(std::memory_order_acquire) && (device->pipelineCache != VK_NULL_HANDLE);
        const bool feedback = countMisses && device->pipelineCreationFeedback && (pipelineInfo.pNext == nullptr);
        if (feedback) {
            feedbackInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO;
            feedbackInfo.pPipelineCreationFeedback = &creationFeedback;
            feedbackInfo.pipelineStageCreationFeedbackCount = 1;
            feedbackInfo.pPipelineStageCreationFeedbacks = &stageFeedback;
            pipelineInfo.pNext = &feedbackInfo;
        }
#   endif

        std::unique_lock<std::mutex> serial = LockSerialPipelines();
        VkResult res = vkCreateComputePipelines(device->vk, device->pipelineCache, 1, &pipelineInfo, nullptr, &vk);
#   if defined(__SWITCH__)
        if (countMisses) {
            device->notePipelineCreation(res, creationFeedback, feedback);
        }
#   endif
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreateComputePipelines failed with error code 0x%X.\n", res);
            return;
        }
    }

    VulkanComputePipeline::~VulkanComputePipeline() {
        if (vk != VK_NULL_HANDLE) {
            vkDestroyPipeline(device->vk, vk, nullptr);
        }
    }

    void VulkanComputePipeline::setName(const std::string &name) {
        setObjectName(device->vk, VK_OBJECT_TYPE_PIPELINE, uint64_t(vk), name);
    }

    RenderPipelineProgram VulkanComputePipeline::getProgram(const std::string &name) const {
        assert(false && "Compute pipelines can't retrieve shader programs.");
        return RenderPipelineProgram();
    }

    // VulkanGraphicsPipeline

    VulkanGraphicsPipeline::VulkanGraphicsPipeline(VulkanDevice *device, const RenderGraphicsPipelineDesc &desc) : VulkanPipeline(device, Type::Graphics) {
        assert(desc.pipelineLayout != nullptr);

        thread_local std::vector<VkPipelineShaderStageCreateInfo> stages;
        stages.clear();

        std::vector<VkSpecializationMapEntry> specEntries(desc.specConstantsCount);
        std::vector<uint32_t> specData(desc.specConstantsCount);
        VkSpecializationInfo specInfo = {};
        fillSpecInfo(desc.specConstants, desc.specConstantsCount, specInfo, specEntries.data(), specData.data());

        const VkSpecializationInfo *pSpecInfo = (specInfo.mapEntryCount > 0) ? &specInfo : nullptr;
        if (desc.vertexShader != nullptr) {
            const VulkanShader *vertexShader = static_cast<const VulkanShader *>(desc.vertexShader);
            VkPipelineShaderStageCreateInfo stageInfo = {};
            stageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stageInfo.stage = VK_SHADER_STAGE_VERTEX_BIT;
            stageInfo.module = vertexShader->vk;
            stageInfo.pName = vertexShader->entryPointName.c_str();
            stageInfo.pSpecializationInfo = pSpecInfo;
            stages.emplace_back(stageInfo);
        }

        if (desc.geometryShader != nullptr) {
            const VulkanShader *geometryShader = static_cast<const VulkanShader *>(desc.geometryShader);
            VkPipelineShaderStageCreateInfo stageInfo = {};
            stageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stageInfo.stage = VK_SHADER_STAGE_GEOMETRY_BIT;
            stageInfo.module = geometryShader->vk;
            stageInfo.pName = geometryShader->entryPointName.c_str();
            stageInfo.pSpecializationInfo = pSpecInfo;
            stages.emplace_back(stageInfo);
        }

        if (desc.pixelShader != nullptr) {
            const VulkanShader *pixelShader = static_cast<const VulkanShader *>(desc.pixelShader);
            VkPipelineShaderStageCreateInfo stageInfo = {};
            stageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stageInfo.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
            stageInfo.module = pixelShader->vk;
            stageInfo.pName = pixelShader->entryPointName.c_str();
            stageInfo.pSpecializationInfo = pSpecInfo;
            stages.emplace_back(stageInfo);
        }

        thread_local std::vector<VkVertexInputBindingDescription> vertexBindings;
        thread_local std::vector<VkVertexInputAttributeDescription> vertexAttributes;
        vertexBindings.clear();
        vertexAttributes.clear();

        for (uint32_t i = 0; i < desc.inputSlotsCount; i++) {
            const RenderInputSlot &inputSlot = desc.inputSlots[i];
            VkVertexInputBindingDescription binding = {};
            binding.binding = inputSlot.index;
            binding.stride = inputSlot.stride;
            binding.inputRate = toVk(inputSlot.classification);
            vertexBindings.emplace_back(binding);
        }

        for (uint32_t i = 0; i < desc.inputElementsCount; i++) {
            const RenderInputElement &inputElement = desc.inputElements[i];
            VkVertexInputAttributeDescription attribute = {};
            attribute.location = inputElement.location;
            attribute.binding = inputElement.slotIndex;
            attribute.format = toVk(inputElement.format);
            attribute.offset = inputElement.alignedByteOffset;
            vertexAttributes.emplace_back(attribute);
        }

        VkPipelineVertexInputStateCreateInfo vertexInput = {};
        vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        vertexInput.pVertexBindingDescriptions = !vertexBindings.empty() ? vertexBindings.data() : nullptr;
        vertexInput.vertexBindingDescriptionCount = uint32_t(vertexBindings.size());
        vertexInput.pVertexAttributeDescriptions = !vertexAttributes.empty() ? vertexAttributes.data() : nullptr;
        vertexInput.vertexAttributeDescriptionCount = uint32_t(vertexAttributes.size());

        VkPipelineInputAssemblyStateCreateInfo inputAssembly = {};
        inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        inputAssembly.topology = toVk(desc.primitiveTopology);
        if (desc.primitiveTopology == RenderPrimitiveTopology::LINE_STRIP || desc.primitiveTopology == RenderPrimitiveTopology::TRIANGLE_STRIP) {
            inputAssembly.primitiveRestartEnable = desc.stripCuts ? VK_TRUE : VK_FALSE;
        }

        // mk9-lauta (2026-12-22): one viewport and scissor, for every color target (they were one a target). A viewport
        // is chosen by the index a shader writes, which none here does, not by the target; more than one needs the
        // multiViewport feature, which two thirds of the phones lack, and each had to be set before the draw.
        VkPipelineViewportStateCreateInfo viewportState = {};
        viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        viewportState.viewportCount = 1;
        viewportState.scissorCount = 1;

        VkPipelineRasterizationStateCreateInfo rasterization = {};
        rasterization.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        // mk9-lauta (2026-12-22): where the GPU has it (one phone in ten does not); without it depth is clipped.
        rasterization.depthClampEnable = !desc.depthClipEnabled && device->depthClampSupported;
        rasterization.rasterizerDiscardEnable = VK_FALSE;
        rasterization.polygonMode = VK_POLYGON_MODE_FILL;
        rasterization.lineWidth = 1.0f;
        rasterization.cullMode = toVk(desc.cullMode);
        rasterization.frontFace = toVk(desc.frontFace);

        if (desc.dynamicDepthBiasEnabled) {
            rasterization.depthBiasEnable = true;
        }
        else if ((desc.depthBias != 0) || (desc.depthBiasClamp != 0.0f) || (desc.slopeScaledDepthBias != 0.0f)) {
            rasterization.depthBiasEnable = true;
            rasterization.depthBiasConstantFactor = float(desc.depthBias);
            rasterization.depthBiasClamp = desc.depthBiasClamp;
            rasterization.depthBiasSlopeFactor = desc.slopeScaledDepthBias;
        }

        thread_local std::vector<VkSampleLocationEXT> sampleLocationVector;
        VkSampleLocationsInfoEXT sampleLocationsInfo = {};
        VkPipelineSampleLocationsStateCreateInfoEXT sampleLocations = {};
        const void *multisamplingNext = nullptr;
        if (desc.multisampling.sampleLocationsEnabled) {
            const float *coordinateRange = device->sampleLocationProperties.sampleLocationCoordinateRange;
            const float coordinateBase = coordinateRange[0];
            const float coordinateSpace = (coordinateRange[1] - coordinateRange[0]) / 15.0f;
            sampleLocationVector.resize(desc.multisampling.sampleCount);
            for (uint32_t i = 0; i < desc.multisampling.sampleCount; i++) {
                const RenderMultisamplingLocation &location = desc.multisampling.sampleLocations[i];
                sampleLocationVector[i].x = coordinateBase + (location.x + 8) * coordinateSpace;
                sampleLocationVector[i].y = coordinateBase + (location.y + 8) * coordinateSpace;
            }

            sampleLocationsInfo.sType = VK_STRUCTURE_TYPE_SAMPLE_LOCATIONS_INFO_EXT;
            sampleLocationsInfo.sampleLocationsPerPixel = VkSampleCountFlagBits(desc.multisampling.sampleCount);
            sampleLocationsInfo.sampleLocationGridSize.width = 1;
            sampleLocationsInfo.sampleLocationGridSize.height = 1;
            sampleLocationsInfo.sampleLocationsCount = uint32_t(sampleLocationVector.size());
            sampleLocationsInfo.pSampleLocations = sampleLocationVector.data();

            sampleLocations.sType = VK_STRUCTURE_TYPE_PIPELINE_SAMPLE_LOCATIONS_STATE_CREATE_INFO_EXT;
            sampleLocations.sampleLocationsEnable = true;
            sampleLocations.sampleLocationsInfo = sampleLocationsInfo;
            multisamplingNext = &sampleLocations;
        }

        VkPipelineMultisampleStateCreateInfo multisampling = {};
        multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        multisampling.pNext = multisamplingNext;
        multisampling.rasterizationSamples = VkSampleCountFlagBits(desc.multisampling.sampleCount);
        multisampling.alphaToCoverageEnable = desc.alphaToCoverageEnabled;

        thread_local std::vector<VkPipelineColorBlendAttachmentState> colorBlendAttachments;
        colorBlendAttachments.clear();

        for (uint32_t i = 0; i < desc.renderTargetCount; i++) {
            VkPipelineColorBlendAttachmentState attachment = {};
            const RenderBlendDesc &blendDesc = desc.renderTargetBlend[i];
            attachment.blendEnable = blendDesc.blendEnabled;
            attachment.srcColorBlendFactor = toVk(blendDesc.srcBlend);
            attachment.dstColorBlendFactor = toVk(blendDesc.dstBlend);
            attachment.colorBlendOp = toVk(blendDesc.blendOp);
            attachment.srcAlphaBlendFactor = toVk(blendDesc.srcBlendAlpha);
            attachment.dstAlphaBlendFactor = toVk(blendDesc.dstBlendAlpha);
            attachment.alphaBlendOp = toVk(blendDesc.blendOpAlpha);
            attachment.colorWriteMask = blendDesc.renderTargetWriteMask;
            if ((attachment.colorWriteMask == 0) && WriteMaskLeaks(device->physicalDeviceProperties)) {
                // What it writes is what was there.
                attachment.blendEnable = VK_TRUE;
                attachment.srcColorBlendFactor = attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
                attachment.dstColorBlendFactor = attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                attachment.colorBlendOp = attachment.alphaBlendOp = VK_BLEND_OP_ADD;
            }

            colorBlendAttachments.emplace_back(attachment);
        }

        VkPipelineColorBlendStateCreateInfo colorBlend = {};
        colorBlend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        colorBlend.logicOpEnable = desc.logicOpEnabled;
        colorBlend.logicOp = toVk(desc.logicOp);
        colorBlend.pAttachments = !colorBlendAttachments.empty() ? colorBlendAttachments.data() : nullptr;
        colorBlend.attachmentCount = uint32_t(colorBlendAttachments.size());
        
        VkPipelineDepthStencilStateCreateInfo depthStencil = {};
        depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        depthStencil.depthTestEnable = desc.depthEnabled;
        depthStencil.depthWriteEnable = desc.depthWriteEnabled;
        depthStencil.depthCompareOp = toVk(desc.depthFunction);
        depthStencil.depthBoundsTestEnable = VK_FALSE;
        depthStencil.minDepthBounds = 0.0f;
        depthStencil.maxDepthBounds = 1.0f;
        depthStencil.stencilTestEnable = desc.stencilEnabled;
        depthStencil.front.passOp = toVk(desc.stencilFrontFace.passOp);
        depthStencil.front.failOp = toVk(desc.stencilFrontFace.failOp);
        depthStencil.front.depthFailOp = toVk(desc.stencilFrontFace.depthFailOp);
        depthStencil.front.compareOp = toVk(desc.stencilFrontFace.compareFunction);
        depthStencil.front.compareMask = desc.stencilReadMask;
        depthStencil.front.writeMask = desc.stencilWriteMask;
        depthStencil.front.reference = desc.stencilReference;
        depthStencil.back.passOp = toVk(desc.stencilBackFace.passOp);
        depthStencil.back.failOp = toVk(desc.stencilBackFace.failOp);
        depthStencil.back.depthFailOp = toVk(desc.stencilBackFace.depthFailOp);
        depthStencil.back.compareOp = toVk(desc.stencilBackFace.compareFunction);
        depthStencil.back.compareMask = desc.stencilReadMask;
        depthStencil.back.writeMask = desc.stencilWriteMask;
        depthStencil.back.reference = desc.stencilReference;

        thread_local std::vector<VkDynamicState> dynamicStates;
        dynamicStates.clear();
        dynamicStates.emplace_back(VK_DYNAMIC_STATE_VIEWPORT);
        dynamicStates.emplace_back(VK_DYNAMIC_STATE_SCISSOR);

        if (desc.dynamicDepthBiasEnabled) {
            dynamicStates.emplace_back(VK_DYNAMIC_STATE_DEPTH_BIAS);
        }

        if (desc.stencilEnabled && desc.dynamicStencilReferenceEnabled) {
            dynamicStates.emplace_back(VK_DYNAMIC_STATE_STENCIL_REFERENCE);
        }

        dynamicDepthBias = desc.dynamicDepthBiasEnabled;

        VkPipelineDynamicStateCreateInfo dynamicState = {};
        dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dynamicState.pDynamicStates = dynamicStates.data();
        dynamicState.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());

        thread_local std::vector<VkFormat> renderTargetFormats;
        renderTargetFormats.resize(desc.renderTargetCount);
        for (uint32_t i = 0; i < desc.renderTargetCount; i++) {
            renderTargetFormats[i] = toVk(desc.renderTargetFormat[i]);
        }

        renderPass = createRenderPass(device, renderTargetFormats.data(), desc.renderTargetCount, toVk(desc.depthTargetFormat), VkSampleCountFlagBits(desc.multisampling.sampleCount));
        if (renderPass == VK_NULL_HANDLE) {
            return;
        }

        const VulkanPipelineLayout *pipelineLayout = static_cast<const VulkanPipelineLayout *>(desc.pipelineLayout);
        VkGraphicsPipelineCreateInfo pipelineInfo = {};
        pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        pipelineInfo.pStages = stages.data();
        pipelineInfo.stageCount = uint32_t(stages.size());
        pipelineInfo.pVertexInputState = &vertexInput;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState = &viewportState;
        pipelineInfo.pRasterizationState = &rasterization;
        pipelineInfo.pMultisampleState = &multisampling;
        pipelineInfo.pColorBlendState = &colorBlend;
        pipelineInfo.pDepthStencilState = &depthStencil;
        pipelineInfo.pDynamicState = &dynamicState;
        pipelineInfo.layout = pipelineLayout->vk;
        pipelineInfo.renderPass = renderPass;

#   if defined(__SWITCH__)
        // SwitchPipelineCacheSaveOnMiss: the creation reports whether it hit the cache (output only).
        VkPipelineCreationFeedback creationFeedback = {};
        VkPipelineCreationFeedback stageFeedbacks[8] = {};
        VkPipelineCreationFeedbackCreateInfo feedbackInfo = {};
        const bool countMisses = SwitchPipelineCacheSaveOnMiss.load(std::memory_order_acquire) && (device->pipelineCache != VK_NULL_HANDLE);
        const bool feedback = countMisses && device->pipelineCreationFeedback && (pipelineInfo.stageCount <= std::size(stageFeedbacks)) && (pipelineInfo.pNext == nullptr);
        if (feedback) {
            feedbackInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO;
            feedbackInfo.pPipelineCreationFeedback = &creationFeedback;
            feedbackInfo.pipelineStageCreationFeedbackCount = pipelineInfo.stageCount;
            feedbackInfo.pPipelineStageCreationFeedbacks = stageFeedbacks;
            pipelineInfo.pNext = &feedbackInfo;
        }
#   endif

        // banjo-nx (2026-10-17): SetVulkanPipelineRobustnessOff. Chained last, so the creation feedback above (which
        // wants an empty chain) is not displaced.
        VkPipelineRobustnessCreateInfoEXT robustnessInfo = {};
        if (device->pipelineRobustness && PipelineRobustnessOff.load(std::memory_order_relaxed)) {
            robustnessInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_ROBUSTNESS_CREATE_INFO_EXT;
            robustnessInfo.storageBuffers = VK_PIPELINE_ROBUSTNESS_BUFFER_BEHAVIOR_DISABLED_EXT;
            robustnessInfo.uniformBuffers = VK_PIPELINE_ROBUSTNESS_BUFFER_BEHAVIOR_DISABLED_EXT;
            robustnessInfo.vertexInputs = VK_PIPELINE_ROBUSTNESS_BUFFER_BEHAVIOR_DEVICE_DEFAULT_EXT;
            robustnessInfo.images = VK_PIPELINE_ROBUSTNESS_IMAGE_BEHAVIOR_DISABLED_EXT;
            robustnessInfo.pNext = pipelineInfo.pNext;
            pipelineInfo.pNext = &robustnessInfo;
        }

        std::unique_lock<std::mutex> serial = LockSerialPipelines();
        VkResult res = vkCreateGraphicsPipelines(device->vk, device->pipelineCache, 1, &pipelineInfo, nullptr, &vk);
#   if defined(__SWITCH__)
        if (countMisses) {
            device->notePipelineCreation(res, creationFeedback, feedback);
        }
#   endif
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreateGraphicsPipelines failed with error code 0x%X.\n", res);
            return;
        }
    }

    VulkanGraphicsPipeline::~VulkanGraphicsPipeline() {
        std::unique_lock<std::mutex> serial = LockSerialPipelines();  // mk9-lauta (2026-12-23): nor destroyed meanwhile
        if (vk != VK_NULL_HANDLE) {
            vkDestroyPipeline(device->vk, vk, nullptr);
        }

        if (renderPass != VK_NULL_HANDLE) {
            vkDestroyRenderPass(device->vk, renderPass, nullptr);
        }
    }

    void VulkanGraphicsPipeline::setName(const std::string &name) {
        setObjectName(device->vk, VK_OBJECT_TYPE_PIPELINE, uint64_t(vk), name);
    }

    RenderPipelineProgram VulkanGraphicsPipeline::getProgram(const std::string &name) const {
        assert(false && "Graphics pipelines can't retrieve shader programs.");
        return RenderPipelineProgram();
    }

    VkRenderPass VulkanGraphicsPipeline::createRenderPass(VulkanDevice *device, const VkFormat *renderTargetFormat, uint32_t renderTargetCount, VkFormat depthTargetFormat, VkSampleCountFlagBits sampleCount) {
        VkRenderPass renderPass = VK_NULL_HANDLE;
        VkSubpassDescription subpass = {};
        VkAttachmentReference depthReference = {};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;

        thread_local std::vector<VkAttachmentDescription> attachments;
        thread_local std::vector<VkAttachmentReference> colorReferences;
        attachments.clear();
        colorReferences.clear();
        for (uint32_t i = 0; i < renderTargetCount; i++) {
            VkAttachmentReference reference = {};
            reference.attachment = uint32_t(attachments.size());
            reference.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            colorReferences.emplace_back(reference);

            VkAttachmentDescription attachment = {};
            attachment.format = renderTargetFormat[i];
            attachment.samples = sampleCount;
            attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            attachment.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            attachment.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            attachments.emplace_back(attachment);
        }

        subpass.pColorAttachments = !colorReferences.empty() ? colorReferences.data() : nullptr;
        subpass.colorAttachmentCount = uint32_t(colorReferences.size());

        if (depthTargetFormat != VK_FORMAT_UNDEFINED) {
            depthReference.attachment = uint32_t(attachments.size());
            depthReference.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            subpass.pDepthStencilAttachment = &depthReference;

            VkAttachmentDescription attachment = {};
            attachment.format = depthTargetFormat;
            attachment.samples = sampleCount;
            attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            attachment.stencilLoadOp = attachment.loadOp;
            attachment.stencilStoreOp = attachment.storeOp;
            attachment.initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            attachment.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            attachments.emplace_back(attachment);
        }

        VkRenderPassCreateInfo passInfo = {};
        passInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        passInfo.pAttachments = !attachments.empty() ? attachments.data() : nullptr;
        passInfo.attachmentCount = uint32_t(attachments.size());
        passInfo.pSubpasses = &subpass;
        passInfo.subpassCount = 1;

        AddPassDependency(passInfo);
        VkResult res = vkCreateRenderPass(device->vk, &passInfo, nullptr, &renderPass);
        if (res == VK_SUCCESS) {
            return renderPass;
        }
        else {
            fprintf(stderr, "vkCreateRenderPass failed with error code 0x%X.\n", res);
            return VK_NULL_HANDLE;
        }
    }

    // VulkanRaytracingPipeline

    VulkanRaytracingPipeline::VulkanRaytracingPipeline(VulkanDevice *device, const RenderRaytracingPipelineDesc &desc, const RenderPipeline *previousPipeline) : VulkanPipeline(device, VulkanPipeline::Type::Raytracing) {
        assert(desc.pipelineLayout != nullptr);
        assert(!desc.stateUpdateEnabled && "State updates are not supported.");

        std::vector<VkPipelineShaderStageCreateInfo> shaderStages;
        std::vector<VkRayTracingShaderGroupCreateInfoKHR> shaderGroups;
        std::unordered_map<std::string, uint32_t> shaderIndices;

        // Prepare all the vectors for the spec constants beforehand so they're not re-allocated.
        std::vector<VkSpecializationMapEntry> specEntries;
        std::vector<uint32_t> specData;
        std::vector<VkSpecializationInfo> specInfo;
        for (uint32_t i = 0; i < desc.librariesCount; i++) {
            const RenderRaytracingPipelineLibrary &library = desc.libraries[i];
            for (uint32_t j = 0; j < library.symbolsCount; j++) {
                const RenderRaytracingPipelineLibrarySymbol &symbol = library.symbols[j];
                if (symbol.specConstantsCount == 0) {
                    continue;
                }

                for (uint32_t i = 0; i < symbol.specConstantsCount; i++) {
                    specEntries.emplace_back();
                    specData.emplace_back();
                }

                specInfo.emplace_back();
            }
        }

        uint32_t specConstantIndex = 0;
        uint32_t specConstantCursor = 0;
        for (uint32_t i = 0; i < desc.librariesCount; i++) {
            const RenderRaytracingPipelineLibrary &library = desc.libraries[i];
            assert(library.shader != nullptr);

            const VulkanShader *interfaceShader = static_cast<const VulkanShader *>(library.shader);
            for (uint32_t j = 0; j < library.symbolsCount; j++) {
                const RenderRaytracingPipelineLibrarySymbol &symbol = library.symbols[j];
                const bool isRaygen = (symbol.type == RenderRaytracingPipelineLibrarySymbolType::RAYGEN);
                const bool isMiss = (symbol.type == RenderRaytracingPipelineLibrarySymbolType::MISS);
                const uint32_t shaderStageIndex = uint32_t(shaderStages.size());
                const char *exportName = (symbol.exportName != nullptr) ? symbol.exportName : symbol.importName;
                if (isRaygen || isMiss) {
                    VkRayTracingShaderGroupCreateInfoKHR groupInfo = {};
                    groupInfo.sType = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR;
                    groupInfo.type = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR;
                    groupInfo.closestHitShader = VK_SHADER_UNUSED_KHR;
                    groupInfo.anyHitShader = VK_SHADER_UNUSED_KHR;
                    groupInfo.intersectionShader = VK_SHADER_UNUSED_KHR;
                    groupInfo.generalShader = shaderStageIndex;
                    nameProgramMap[std::string(exportName)] = uint32_t(shaderGroups.size());
                    shaderGroups.emplace_back(groupInfo);
                }

                VkPipelineShaderStageCreateInfo stageInfo = {};
                stageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
                stageInfo.pName = symbol.importName;
                stageInfo.module = interfaceShader->vk;
                stageInfo.stage = toStage(symbol.type);

                if (symbol.specConstantsCount > 0) {
                    stageInfo.pSpecializationInfo = &specInfo[specConstantIndex];
                    fillSpecInfo(symbol.specConstants, symbol.specConstantsCount, specInfo[specConstantIndex], &specEntries[specConstantCursor], &specData[specConstantCursor]);
                    specConstantCursor += symbol.specConstantsCount;
                    specConstantIndex++;
                }

                shaderIndices[std::string(exportName)] = uint32_t(shaderStages.size());
                shaderStages.emplace_back(stageInfo);
            }
        }

        for (uint32_t i = 0; i < desc.hitGroupsCount; i++) {
            auto getShaderIndex = [&](const char *name) {
                if (name != nullptr) {
                    auto it = shaderIndices.find(std::string(name));
                    assert(it != shaderIndices.end());
                    return it->second;
                }
                else {
                    return uint32_t(VK_SHADER_UNUSED_KHR);
                }
            };

            const RenderRaytracingPipelineHitGroup &hitGroup = desc.hitGroups[i];
            VkRayTracingShaderGroupCreateInfoKHR groupInfo = {};
            groupInfo.sType = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR;
            groupInfo.type = VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR;
            groupInfo.generalShader = VK_SHADER_UNUSED_KHR;
            groupInfo.closestHitShader = getShaderIndex(hitGroup.closestHitName);
            groupInfo.anyHitShader = getShaderIndex(hitGroup.anyHitName);
            groupInfo.intersectionShader = getShaderIndex(hitGroup.intersectionName);
            nameProgramMap[std::string(hitGroup.hitGroupName)] = uint32_t(shaderGroups.size());
            shaderGroups.emplace_back(groupInfo);
        }

        VkRayTracingPipelineInterfaceCreateInfoKHR interfaceInfo = {};
        interfaceInfo.sType = VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_INTERFACE_CREATE_INFO_KHR;
        interfaceInfo.maxPipelineRayPayloadSize = desc.maxPayloadSize;
        interfaceInfo.maxPipelineRayHitAttributeSize = desc.maxAttributeSize;

        const VulkanPipelineLayout *pipelineLayout = static_cast<const VulkanPipelineLayout *>(desc.pipelineLayout);
        VkRayTracingPipelineCreateInfoKHR pipelineInfo = {};
        pipelineInfo.sType = VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR;
        pipelineInfo.pStages = shaderStages.data();
        pipelineInfo.stageCount = static_cast<uint32_t>(shaderStages.size());
        pipelineInfo.pGroups = shaderGroups.data();
        pipelineInfo.groupCount = static_cast<uint32_t>(shaderGroups.size());
        pipelineInfo.maxPipelineRayRecursionDepth = desc.maxRecursionDepth;
        pipelineInfo.layout = pipelineLayout->vk;

        this->descriptorSetCount = uint32_t(pipelineLayout->descriptorSetLayouts.size());

        VkResult res = vkCreateRayTracingPipelinesKHR(device->vk, VK_NULL_HANDLE, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &vk);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreateRayTracingPipelinesKHR failed with error code 0x%X.\n", res);
            return;
        }

        groupCount = pipelineInfo.groupCount;
    }
    
    VulkanRaytracingPipeline::~VulkanRaytracingPipeline() {
        if (vk != VK_NULL_HANDLE) {
            vkDestroyPipeline(device->vk, vk, nullptr);
        }
    }

    void VulkanRaytracingPipeline::setName(const std::string &name) {
        setObjectName(device->vk, VK_OBJECT_TYPE_PIPELINE, uint64_t(vk), name);
    }

    RenderPipelineProgram VulkanRaytracingPipeline::getProgram(const std::string &name) const {
        auto it = nameProgramMap.find(name);
        assert((it != nameProgramMap.end()) && "Program must exist in the PSO.");
        return it->second;
    }

    // VulkanDescriptorSet

    VulkanDescriptorSet::VulkanDescriptorSet(VulkanDevice *device, const RenderDescriptorSetDesc &desc) {
        assert(device != nullptr);

        this->device = device;

        thread_local std::unordered_map<VkDescriptorType, uint32_t> typeCounts;
        typeCounts.clear();
        
        uint32_t boundlessRangeSize = 0;
        uint32_t rangeCount = desc.descriptorRangesCount;
        if (desc.lastRangeIsBoundless) {
            assert((desc.descriptorRangesCount > 0) && "There must be at least one descriptor set to define the last range as boundless.");

            // Ensure at least one entry is created for boundless ranges.
            boundlessRangeSize = std::max(desc.boundlessRangeSize, 1U);

            const RenderDescriptorRange &lastDescriptorRange = desc.descriptorRanges[desc.descriptorRangesCount - 1];
            typeCounts[toVk(lastDescriptorRange.type)] += boundlessRangeSize;
            rangeCount--;
        }

        for (uint32_t i = 0; i < rangeCount; i++) {
            const RenderDescriptorRange &descriptorRange = desc.descriptorRanges[i];
            typeCounts[toVk(descriptorRange.type)] += descriptorRange.count;
        }

        setLayout = new VulkanDescriptorSetLayout(device, desc);

        descriptorPool = createDescriptorPool(device, typeCounts, desc.lastRangeIsBoundless);
        if (descriptorPool == VK_NULL_HANDLE) {
            return;
        }

        VkDescriptorSetAllocateInfo allocateInfo = {};
        allocateInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        allocateInfo.descriptorPool = descriptorPool;
        allocateInfo.pSetLayouts = &setLayout->vk;
        allocateInfo.descriptorSetCount = 1;

        VkDescriptorSetVariableDescriptorCountAllocateInfo countInfo = {};
        if (desc.lastRangeIsBoundless) {
            countInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_ALLOCATE_INFO;
            countInfo.pDescriptorCounts = &boundlessRangeSize;
            countInfo.descriptorSetCount = 1;
            allocateInfo.pNext = &countInfo;
        }

        VkResult res = vkAllocateDescriptorSets(device->vk, &allocateInfo, &vk);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkAllocateDescriptorSets failed with error code 0x%X.\n", res);
            return;
        }
    }

    VulkanDescriptorSet::~VulkanDescriptorSet() {
        if (descriptorPool != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(device->vk, descriptorPool, nullptr);
        }

        delete setLayout;
    }
    
    void VulkanDescriptorSet::setBuffer(uint32_t descriptorIndex, const RenderBuffer *buffer, uint64_t bufferSize, const RenderBufferStructuredView *bufferStructuredView, const RenderBufferFormattedView *bufferFormattedView) {
        if (buffer == nullptr) {
            return;
        }

        const VulkanBuffer *interfaceBuffer = static_cast<const VulkanBuffer *>(buffer);
        const VkBufferView *bufferView = nullptr;
        VkDescriptorBufferInfo bufferInfo = {};
        bufferInfo.buffer = interfaceBuffer->vk;
        bufferInfo.range = (bufferSize > 0) ? bufferSize : interfaceBuffer->desc.size;

        if (bufferFormattedView != nullptr) {
            assert((bufferStructuredView == nullptr) && "Can't use structured views and formatted views at the same time.");

            const VulkanBufferFormattedView *interfaceBufferFormattedView = static_cast<const VulkanBufferFormattedView *>(bufferFormattedView);
            bufferView = &interfaceBufferFormattedView->vk;
        }
        else if (bufferStructuredView != nullptr) {
            assert((bufferFormattedView == nullptr) && "Can't use structured views and formatted views at the same time.");
            assert(bufferStructuredView->structureByteStride > 0);

            bufferInfo.offset = bufferStructuredView->firstElement * bufferStructuredView->structureByteStride;
        }
        else {
            bufferInfo.offset = 0;
        }

        setDescriptor(descriptorIndex, &bufferInfo, nullptr, bufferView, nullptr);
    }

    void VulkanDescriptorSet::setTexture(uint32_t descriptorIndex, const RenderTexture *texture, const RenderTextureLayout textureLayout, const RenderTextureView *textureView) {
        if (texture == nullptr) {
            return;
        }

        const VulkanTexture *interfaceTexture = static_cast<const VulkanTexture *>(texture);
        VkDescriptorImageInfo imageInfo = {};
        imageInfo.imageLayout = toImageLayout(textureLayout);

        if (textureView != nullptr) {
            const VulkanTextureView *interfaceTextureView = static_cast<const VulkanTextureView *>(textureView);
            imageInfo.imageView = interfaceTextureView->vk;
        }
        else {
            imageInfo.imageView = (interfaceTexture != nullptr) ? interfaceTexture->imageView : VK_NULL_HANDLE;
        }

        setDescriptor(descriptorIndex, nullptr, &imageInfo, nullptr, nullptr);
    }

    void VulkanDescriptorSet::setSampler(uint32_t descriptorIndex, const RenderSampler *sampler) {
        if (sampler == nullptr) {
            return;
        }

        const VulkanSampler *interfaceSampler = static_cast<const VulkanSampler *>(sampler);
        VkDescriptorImageInfo imageInfo = {};
        imageInfo.sampler = interfaceSampler->vk;
        setDescriptor(descriptorIndex, nullptr, &imageInfo, nullptr, nullptr);
    }

    void VulkanDescriptorSet::setAccelerationStructure(uint32_t descriptorIndex, const RenderAccelerationStructure *accelerationStructure) {
        if (accelerationStructure == nullptr) {
            return;
        }

        const VulkanAccelerationStructure *interfaceAccelerationStructure = static_cast<const VulkanAccelerationStructure *>(accelerationStructure);
        VkWriteDescriptorSetAccelerationStructureKHR setAccelerationStructure = {};
        setAccelerationStructure.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
        setAccelerationStructure.pAccelerationStructures = &interfaceAccelerationStructure->vk;
        setAccelerationStructure.accelerationStructureCount = 1;
        setDescriptor(descriptorIndex, nullptr, nullptr, nullptr, &setAccelerationStructure);
    }

    void VulkanDescriptorSet::setDescriptor(uint32_t descriptorIndex, const VkDescriptorBufferInfo *bufferInfo, const VkDescriptorImageInfo *imageInfo, const VkBufferView *texelBufferView, void *pNext) {
        assert(descriptorIndex < setLayout->descriptorBindingIndices.size());

        const uint32_t indexBase = setLayout->descriptorIndexBases[descriptorIndex];
        const uint32_t bindingIndex = setLayout->descriptorBindingIndices[descriptorIndex];
        const VkDescriptorSetLayoutBinding &setLayoutBinding = setLayout->setBindings[bindingIndex];
        VkWriteDescriptorSet writeDescriptor = {};
        writeDescriptor.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writeDescriptor.pNext = pNext;
        writeDescriptor.dstSet = vk;
        writeDescriptor.dstBinding = setLayoutBinding.binding;
        writeDescriptor.dstArrayElement = descriptorIndex - indexBase;
        writeDescriptor.descriptorCount = 1;
        writeDescriptor.descriptorType = setLayoutBinding.descriptorType;
        writeDescriptor.pBufferInfo = bufferInfo;
        writeDescriptor.pImageInfo = imageInfo;
        writeDescriptor.pTexelBufferView = texelBufferView;

        vkUpdateDescriptorSets(device->vk, 1, &writeDescriptor, 0, nullptr);
    }

    VkDescriptorPool VulkanDescriptorSet::createDescriptorPool(VulkanDevice *device, const std::unordered_map<VkDescriptorType, uint32_t> &typeCounts, bool lastRangeIsBoundless) {
        thread_local std::vector<VkDescriptorPoolSize> poolSizes;
        poolSizes.clear();

        VkDescriptorPool descriptorPool;
        for (auto it : typeCounts) {
            VkDescriptorPoolSize poolSize = {};
            poolSize.type = it.first;
            poolSize.descriptorCount = it.second;
            poolSizes.emplace_back(poolSize);
        }

        VkDescriptorPoolCreateInfo poolInfo = {};
        poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        poolInfo.maxSets = 1;
        poolInfo.pPoolSizes = !poolSizes.empty() ? poolSizes.data() : nullptr;
        poolInfo.poolSizeCount = uint32_t(poolSizes.size());

        if (lastRangeIsBoundless) {
            poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
        }

        VkResult res = vkCreateDescriptorPool(device->vk, &poolInfo, nullptr, &descriptorPool);
        if (res == VK_SUCCESS) {
            return descriptorPool;
        }
        else {
            fprintf(stderr, "vkCreateDescriptorPool failed with error code 0x%X.\n", res);
            return VK_NULL_HANDLE;
        }
    }

    // VulkanSwapChain

    VulkanSwapChain::VulkanSwapChain(VulkanCommandQueue *commandQueue, const RenderSwapChainDesc &desc) {
        assert(commandQueue != nullptr);
        assert(desc.textureCount > 0);

        this->commandQueue = commandQueue;
        this->desc = desc;

        VkResult res;

#   if defined(_WIN32)
        assert(desc.renderWindow != 0);
        VkWin32SurfaceCreateInfoKHR surfaceCreateInfo = {};
        surfaceCreateInfo.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
        surfaceCreateInfo.hwnd = HWND(desc.renderWindow);
        surfaceCreateInfo.hinstance = GetModuleHandle(nullptr);

        VulkanInterface *renderInterface = commandQueue->device->renderInterface;
        res = vkCreateWin32SurfaceKHR(renderInterface->instance, &surfaceCreateInfo, nullptr, &surface);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreateWin32SurfaceKHR failed with error code 0x%X.\n", res);
            return;
        }
#   elif defined(__SWITCH__)
        assert(desc.renderWindow != nullptr);
        VkViSurfaceCreateInfoNN surfaceCreateInfo = {};
        surfaceCreateInfo.sType = VK_STRUCTURE_TYPE_VI_SURFACE_CREATE_INFO_NN;
        surfaceCreateInfo.window = desc.renderWindow;

        VulkanInterface *renderInterface = commandQueue->device->renderInterface;
        res = vkCreateViSurfaceNN(renderInterface->instance, &surfaceCreateInfo, nullptr, &surface);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreateViSurfaceNN failed with error code 0x%X.\n", res);
            return;
        }
#   elif defined(PLUME_SDL_VULKAN_ENABLED)
        VulkanInterface *renderInterface = commandQueue->device->renderInterface;
        SDL_bool sdlRes = SDL_Vulkan_CreateSurface(desc.renderWindow, renderInterface->instance, &surface);
        if (sdlRes == SDL_FALSE) {
            fprintf(stderr, "SDL_Vulkan_CreateSurface failed with error %s.\n", SDL_GetError());
            return;
        }
#   elif defined(__ANDROID__)
        assert(desc.renderWindow != nullptr);
        VkAndroidSurfaceCreateInfoKHR surfaceCreateInfo = {};
        surfaceCreateInfo.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
        surfaceCreateInfo.window = desc.renderWindow;

        VulkanInterface *renderInterface = commandQueue->device->renderInterface;
        res = vkCreateAndroidSurfaceKHR(renderInterface->instance, &surfaceCreateInfo, nullptr, &surface);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreateAndroidSurfaceKHR failed with error code 0x%X.\n", res);
            return;
        }
#   elif defined(__linux__)
        assert(desc.renderWindow.display != 0);
        assert(desc.renderWindow.window != 0);
        VkXlibSurfaceCreateInfoKHR surfaceCreateInfo = {};
        surfaceCreateInfo.sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR;
        surfaceCreateInfo.dpy = desc.renderWindow.display;
        surfaceCreateInfo.window = desc.renderWindow.window;

        VulkanInterface *renderInterface = commandQueue->device->renderInterface;
        res = vkCreateXlibSurfaceKHR(renderInterface->instance, &surfaceCreateInfo, nullptr, &surface);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreateXlibSurfaceKHR failed with error code 0x%X.\n", res);
            return;
        }
#   elif defined(__APPLE__)
        assert(desc.renderWindow.window != 0);
        assert(desc.renderWindow.view != 0);
        // Creates a wrapper around the window for storing and fetching sizes.
        this->windowWrapper = std::make_unique<CocoaWindow>(desc.renderWindow.window);
        
        VkMetalSurfaceCreateInfoEXT surfaceCreateInfo = {};
        surfaceCreateInfo.sType = VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT;
        surfaceCreateInfo.pLayer = desc.renderWindow.view;

        VulkanInterface *renderInterface = commandQueue->device->renderInterface;
        res = vkCreateMetalSurfaceEXT(renderInterface->instance, &surfaceCreateInfo, nullptr, &surface);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreateMetalSurfaceEXT failed with error code 0x%X.\n", res);
            return;
        }
#   endif

        VkBool32 presentSupported = false;
        VkPhysicalDevice physicalDevice = commandQueue->device->physicalDevice;
        res = vkGetPhysicalDeviceSurfaceSupportKHR(physicalDevice, commandQueue->familyIndex, surface, &presentSupported);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkGetPhysicalDeviceSurfaceSupportKHR failed with error code 0x%X.\n", res);
            return;
        }

        if (!presentSupported) {
            fprintf(stderr, "Command queue does not support present.\n");
            return;
        }

        VkSurfaceCapabilitiesKHR surfaceCapabilities = {};
        vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, surface, &surfaceCapabilities);

        // Pick an alpha compositing mode
        if (surfaceCapabilities.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) {
            pickedAlphaFlag = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        }
        else if (surfaceCapabilities.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR) {
            pickedAlphaFlag = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
        }
        else {
            fprintf(stderr, "No known supported alpha compositing mode\n");
            return;
        }

        const uint32_t maximumImageCount = surfaceCapabilities.maxImageCount == 0
            ? UINT32_MAX
            : std::max(surfaceCapabilities.minImageCount, surfaceCapabilities.maxImageCount);

        // Clamp the requested buffer count between the bounds of the surface capabilities.
        this->desc.textureCount = std::clamp(desc.textureCount, surfaceCapabilities.minImageCount, maximumImageCount);

        uint32_t surfaceFormatCount = 0;
        vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surface, &surfaceFormatCount, nullptr);

        std::vector<VkSurfaceFormatKHR> surfaceFormats(surfaceFormatCount);
        vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surface, &surfaceFormatCount, surfaceFormats.data());

        uint32_t presentModeCount = 0;
        vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, surface, &presentModeCount, nullptr);

        std::vector<VkPresentModeKHR> presentModes(presentModeCount);
        vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, surface, &presentModeCount, presentModes.data());
        immediatePresentModeSupported = std::find(presentModes.begin(), presentModes.end(), VK_PRESENT_MODE_IMMEDIATE_KHR) != presentModes.end();
        mailboxPresentModeSupported = std::find(presentModes.begin(), presentModes.end(), VK_PRESENT_MODE_MAILBOX_KHR) != presentModes.end();

        // Check if the format we requested is part of the supported surface formats.
        std::vector<VkSurfaceFormatKHR> compatibleSurfaceFormats;
        VkFormat requestedFormat = toVk(desc.format);
        for (uint32_t i = 0; i < surfaceFormatCount; i++) {
            if (surfaceFormats[i].format == requestedFormat) {
                compatibleSurfaceFormats.emplace_back(surfaceFormats[i]);
                break;
            }
        }

        if (compatibleSurfaceFormats.empty()) {
            fprintf(stderr, "No compatible surface formats were found.\n");
            return;
        }

        // Pick the preferred color space, if not available, pick whatever first shows up on the list.
        for (const VkSurfaceFormatKHR &surfaceFormat : compatibleSurfaceFormats) {
            if (surfaceFormat.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
                pickedSurfaceFormat = surfaceFormat;
                break;
            }
        }

        if (pickedSurfaceFormat.format == VK_FORMAT_UNDEFINED) {
            pickedSurfaceFormat = compatibleSurfaceFormats[0];
        }

        // Sets the required presentation mode.
        setVsyncEnabled(true);

        // Pick an alpha compositing mode, prefer opaque over inherit.
        if (surfaceCapabilities.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) {
            pickedAlphaFlag = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        }
        else if (surfaceCapabilities.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR) {
            pickedAlphaFlag = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
        }
        else {
            fprintf(stderr, "No supported alpha compositing mode was found.\n");
            return;
        }

#if defined(__SWITCH__)
        if (SwitchFrameGenerationPrepared && commandQueue->device->frameGenerationCapable) {
            constexpr VkImageUsageFlags transferUsage =
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            constexpr VkFormatFeatureFlags transferFeatures =
                VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
            VkFormatProperties swapchainProperties = {};
            VkFormatProperties frameGenerationProperties = {};
            vkGetPhysicalDeviceFormatProperties(physicalDevice, pickedSurfaceFormat.format, &swapchainProperties);
            vkGetPhysicalDeviceFormatProperties(physicalDevice, VK_FORMAT_R8G8B8A8_UNORM, &frameGenerationProperties);

            frameGenerationCompatible =
                pickedSurfaceFormat.format == VK_FORMAT_R8G8B8A8_UNORM &&
                (surfaceCapabilities.supportedUsageFlags & transferUsage) == transferUsage &&
                (swapchainProperties.optimalTilingFeatures & transferFeatures) == transferFeatures &&
                (frameGenerationProperties.optimalTilingFeatures & transferFeatures) == transferFeatures;

            if (frameGenerationCompatible) {
                const uint32_t desiredImageCount = std::min(this->desc.textureCount + 2, maximumImageCount);
                this->desc.textureCount = std::max(this->desc.textureCount, desiredImageCount);
                requiredPresentMode = VK_PRESENT_MODE_FIFO_KHR;
            }
            else {
                fprintf(stderr, "LSFG-VK disabled: the VI swapchain does not support the required transfers.\n");
            }
        }
#endif

        // Parent command queue should track this swap chain.
        commandQueue->swapChains.insert(this);
    }

    VulkanSwapChain::~VulkanSwapChain() {
        releaseImageViews();
        releaseSwapChain();

        if (surface != VK_NULL_HANDLE) {
            VulkanInterface *renderInterface = commandQueue->device->renderInterface;
            vkDestroySurfaceKHR(renderInterface->instance, surface, nullptr);
        }

        // Remove tracking from the parent command queue.
        commandQueue->swapChains.erase(this);
    }

    bool VulkanSwapChain::present(uint32_t textureIndex, RenderCommandSemaphore **waitSemaphores, uint32_t waitSemaphoreCount) {
        thread_local std::vector<VkSemaphore> waitSemaphoresVector;
        waitSemaphoresVector.clear();
        for (uint32_t i = 0; i < waitSemaphoreCount; i++) {
            VulkanCommandSemaphore *interfaceSemaphore = (VulkanCommandSemaphore *)(waitSemaphores[i]);
            waitSemaphoresVector.emplace_back(interfaceSemaphore->vk);
        }

        VkPresentInfoKHR presentInfo = {};
        presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        presentInfo.pSwapchains = &vk;
        presentInfo.swapchainCount = 1;
        presentInfo.pImageIndices = &textureIndex;
        presentInfo.pWaitSemaphores = !waitSemaphoresVector.empty() ? waitSemaphoresVector.data() : nullptr;
        presentInfo.waitSemaphoreCount = uint32_t(waitSemaphoresVector.size());

        VkPresentIdKHR presentId = {};
        if (desc.enablePresentWait) {
            assert(commandQueue->device->capabilities.presentWait && "Present wait must be supported by the RenderDevice.");

            currentPresentId++;
            presentId.sType = VK_STRUCTURE_TYPE_PRESENT_ID_KHR;
            presentId.pPresentIds = &currentPresentId;
            presentId.swapchainCount = 1;
            presentInfo.pNext = &presentId;
        }
        
        VkResult res;
        {
            const std::scoped_lock queueLock(*commandQueue->queue->mutex);
#if defined(__SWITCH__)
            if (frameGenerationCompatible && frameGenerationRuntime == nullptr && !frameGenerationInitAttempted) {
                frameGenerationInitAttempted = true;

                std::vector<VkImage> images;
                images.reserve(textures.size());
                for (const VulkanTexture &texture : textures) {
                    images.emplace_back(texture.vk);
                }

                if (images.size() >= 3) {
                    LsfgNxCreateInfo info = {};
                    info.instance = commandQueue->device->renderInterface->instance;
                    info.physical_device = commandQueue->device->physicalDevice;
                    info.device = commandQueue->device->vk;
                    info.queue = commandQueue->queue->vk;
                    info.queue_family_index = commandQueue->familyIndex;
                    info.get_instance_proc_addr = vkGetInstanceProcAddr;
                    info.swapchain = vk;
                    info.extent = { width, height };
                    info.swapchain_images = images.data();
                    info.swapchain_image_count = uint32_t(images.size());
                    info.shader_dll_path = SwitchFrameGeneration.shaderPath.c_str();
                    info.pipeline_cache_path = SwitchFrameGeneration.pipelineCachePath.c_str();
                    info.flow_scale = SwitchFrameGeneration.flowScale;
                    info.performance_mode = SwitchFrameGeneration.performanceMode;
                    frameGenerationRuntime = lsfg_nx_create(&info);
                }

                if (frameGenerationRuntime == nullptr) {
                    frameGenerationCompatible = false;
                    fprintf(stderr, "LSFG-VK disabled: runtime initialization failed.\n");
                }
                else {
                    fprintf(stderr, "LSFG-VK 2x frame generation enabled.\n");
                }
            }

            if (frameGenerationRuntime != nullptr) {
                if (!lsfg_nx_present(frameGenerationRuntime, commandQueue->queue->vk, &presentInfo, &res)) {
                    res = VK_ERROR_INITIALIZATION_FAILED;
                }
                if (res == VK_ERROR_INITIALIZATION_FAILED) {
                    frameGenerationCompatible = false;
                    releaseFrameGeneration();
                    fprintf(stderr, "LSFG-VK disabled after a runtime failure.\n");
                }
            }
            else
#endif
            {
                res = vkQueuePresentKHR(commandQueue->queue->vk, &presentInfo);
            }
        }

#if defined(__SWITCH__)
        ReportSwitchDeviceLost(res, "vkQueuePresentKHR");
#endif
#if defined(__ANDROID__)
        // mk9-lauta (2026-12-25): the phone turned over (Android says so with VK_SUBOPTIMAL_KHR; asked once a second too)
        if ((output & 1) != 0 && (res == VK_SUBOPTIMAL_KHR || ++transformChecks % 60 == 0)) {
            VkSurfaceCapabilitiesKHR surfaceCapabilities = {};
            if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(commandQueue->device->physicalDevice, surface, &surfaceCapabilities) == VK_SUCCESS)
                turnedOver = surfaceCapabilities.currentTransform != windowTransform;
        }
#endif
#if defined(__APPLE__)
        // Under MoltenVK, VK_SUBOPTIMAL_KHR does not result in a valid state for rendering. We intentionally
        // only check for this error during present to avoid having to synchronize manually against the semaphore
        // signalled by vkAcquireNextImageKHR.
        if (res != VK_SUCCESS) {
#else
        if ((res != VK_SUCCESS) && (res != VK_SUBOPTIMAL_KHR)) {
#endif
            return false;
        }

        return true;
    }

    void VulkanSwapChain::wait() {
        assert(desc.enablePresentWait && "Present wait should've been explicitly enabled during swap chain creation before using the wait function.");

        if (currentPresentId >= desc.maxFrameLatency) {
            constexpr uint64_t waitTimeout = 100000000;
            vkWaitForPresentKHR(commandQueue->device->vk, vk, currentPresentId - (desc.maxFrameLatency - 1), waitTimeout);
        }
    }

    bool VulkanSwapChain::resize() {
        getWindowSize(width, height);

        // Don't recreate the swap chain at all if the window doesn't have a valid size.
        if ((width == 0) || (height == 0)) {
            return false;
        }

        // Destroy resources tied to the current swap chain.
#if defined(__SWITCH__)
        releaseFrameGeneration();
#endif
        releaseImageViews();

        // Query surface capabilities to get the valid extent bounds.
        VkSurfaceCapabilitiesKHR surfaceCapabilities = {};
        vkGetPhysicalDeviceSurfaceCapabilitiesKHR(commandQueue->device->physicalDevice, surface, &surfaceCapabilities);

        // Clamp the extent to the surface capabilities' min/max bounds.
        // This is required because the window size may differ from the valid surface extent
        // (e.g., due to window decorations, compositor behavior, or timing issues).
        width = std::clamp(width, surfaceCapabilities.minImageExtent.width, surfaceCapabilities.maxImageExtent.width);
        height = std::clamp(height, surfaceCapabilities.minImageExtent.height, surfaceCapabilities.maxImageExtent.height);

        createInfo.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
#if defined(__ANDROID__)
        // mk9-lauta (2026-12-25): see SetVulkanSwapChainOutput. (Android stretches images of any size over the window.)
        windowWidth = width;
        windowHeight = height;
        output = SwapChainOutput.load(std::memory_order_relaxed);
        windowTransform = surfaceCapabilities.currentTransform;
        turnedOver = false;
        turn = 0;
        if (const uint32_t lines = output >> 1; lines != 0 && std::min(width, height) > lines) {
            const double share = double(lines) / double(std::min(width, height));
            width = std::max(uint32_t(std::lround(width * share / 2.0)) * 2, 2u);
            height = std::max(uint32_t(std::lround(height * share / 2.0)) * 2, 2u);
        }
        if ((output & 1) != 0 && (surfaceCapabilities.supportedTransforms & windowTransform) != 0) {
            turn = windowTransform == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR    ? 1
                   : windowTransform == VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR ? 2
                   : windowTransform == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR ? 3
                                                                                : 0;
            if (turn != 0) {
                createInfo.preTransform = windowTransform;
                if ((turn & 1) != 0)
                    std::swap(width, height);
            }
        }
#endif

        createInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
        createInfo.surface = surface;
        createInfo.minImageCount = desc.textureCount;
        createInfo.imageFormat = pickedSurfaceFormat.format;
        createInfo.imageColorSpace = pickedSurfaceFormat.colorSpace;
        createInfo.imageExtent.width = width;
        createInfo.imageExtent.height = height;
        createInfo.imageArrayLayers = 1;
#if defined(__ANDROID__)
        // mk9-lauta (2026-12-25): they are only drawn to, and a phone's GPU compresses what is only that
        createInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
#else
        createInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
#endif
#if defined(__SWITCH__)
        if (frameGenerationCompatible) {
            createInfo.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        }
#endif
        createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        createInfo.compositeAlpha = pickedAlphaFlag;
        createInfo.presentMode = requiredPresentMode;
        createInfo.clipped = VK_TRUE;
        createInfo.oldSwapchain = vk;

        VkResult res = vkCreateSwapchainKHR(commandQueue->device->vk, &createInfo, nullptr, &vk);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreateSwapchainKHR failed with error code 0x%X.\n", res);
            return false;
        }

        // Store the chosen present mode to identify later whether the swapchain needs to be recreated.
        createdPresentMode = requiredPresentMode;

        // Reset present counter.
        presentCount = 1;

        if (createInfo.oldSwapchain != VK_NULL_HANDLE) {
            vkDestroySwapchainKHR(commandQueue->device->vk, createInfo.oldSwapchain, nullptr);
        }

        uint32_t retrievedImageCount = 0;
        vkGetSwapchainImagesKHR(commandQueue->device->vk, vk, &retrievedImageCount, nullptr);
        if (retrievedImageCount < desc.textureCount) {
            releaseSwapChain();
            fprintf(stderr, "Image count differs from the texture count.\n");
            return false;
        }

        desc.textureCount = retrievedImageCount;

        std::vector<VkImage> images(desc.textureCount);
        res = vkGetSwapchainImagesKHR(commandQueue->device->vk, vk, &desc.textureCount, images.data());
        if (res != VK_SUCCESS) {
            releaseSwapChain();
            fprintf(stderr, "vkGetSwapchainImagesKHR failed with error code 0x%X.\n", res);
            return false;
        }

        // Assign the swap chain images to the buffer resources.
        textures.resize(desc.textureCount);

        for (uint32_t i = 0; i < desc.textureCount; i++) {
            textures[i] = VulkanTexture(commandQueue->device, images[i]);
            textures[i].desc.dimension = RenderTextureDimension::TEXTURE_2D;
            textures[i].desc.format = desc.format;
            textures[i].desc.width = width;
            textures[i].desc.height = height;
            textures[i].desc.depth = 1;
            textures[i].desc.mipLevels = 1;
            textures[i].desc.arraySize = 1;
            textures[i].desc.flags = RenderTextureFlag::RENDER_TARGET;
            textures[i].fillSubresourceRange();
            textures[i].createImageView(pickedSurfaceFormat.format);
        }

        return true;
    }

    bool VulkanSwapChain::needsResize() const {
        uint32_t windowWidth, windowHeight;
        getWindowSize(windowWidth, windowHeight);
#if defined(__ANDROID__)
        return (vk == VK_NULL_HANDLE) || (windowWidth != this->windowWidth) || (windowHeight != this->windowHeight) ||
               (requiredPresentMode != createdPresentMode) || turnedOver || (output != SwapChainOutput.load(std::memory_order_relaxed));
#else
        return (vk == VK_NULL_HANDLE) || (windowWidth != width) || (windowHeight != height) || (requiredPresentMode != createdPresentMode);
#endif
    }

    void VulkanSwapChain::setVsyncEnabled(bool vsyncEnabled) {
#if defined(__SWITCH__)
        // Two FIFO presents provide the generated/original cadence. Immediate mode can replace
        // or tear away the generated frame before it receives a display interval.
        if (frameGenerationCompatible) {
            requiredPresentMode = VK_PRESENT_MODE_FIFO_KHR;
            return;
        }
#endif
        // Immediate mode must be supported and the presentation mode will only be used on the next resize.
        // needsResize() will return as true as long as the created and required present mode do not match.
        if (immediatePresentModeSupported && !vsyncEnabled) {
            requiredPresentMode = VK_PRESENT_MODE_IMMEDIATE_KHR;
        }
        // FIFO is guaranteed to be supported.
        else {
            requiredPresentMode = VK_PRESENT_MODE_FIFO_KHR;
        }
    }

    bool VulkanSwapChain::isVsyncEnabled() const {
        return (createdPresentMode == VK_PRESENT_MODE_FIFO_KHR) || (createdPresentMode == VK_PRESENT_MODE_MAILBOX_KHR);
    }

    uint32_t VulkanSwapChain::getWidth() const {
        return width;
    }

    uint32_t VulkanSwapChain::getHeight() const {
        return height;
    }

    RenderTexture *VulkanSwapChain::getTexture(uint32_t textureIndex) {
        return &textures[textureIndex];
    }

    uint32_t VulkanSwapChain::getTextureCount() const {
        return desc.textureCount;
    }

    RenderWindow VulkanSwapChain::getWindow() const {
        return desc.renderWindow;
    }

    bool VulkanSwapChain::isEmpty() const {
        return (vk == VK_NULL_HANDLE) || (width == 0) || (height == 0);
    }

    uint32_t VulkanSwapChain::getRefreshRate() const {
        VkRefreshCycleDurationGOOGLE refreshCycle = {};
        VkResult res = vkGetRefreshCycleDurationGOOGLE(commandQueue->device->vk, vk, &refreshCycle);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkGetRefreshCycleDurationGOOGLE failed with error code 0x%X.\n", res);
            return 0;
        }

        return std::lround(1000000000.0 / refreshCycle.refreshDuration);
    }

    void VulkanSwapChain::getWindowSize(uint32_t &dstWidth, uint32_t &dstHeight) const {
#   if defined(_WIN32)
        RECT rect;
        GetClientRect(desc.renderWindow, &rect);
        dstWidth = rect.right - rect.left;
        dstHeight = rect.bottom - rect.top;
#   elif defined(PLUME_SDL_VULKAN_ENABLED)
        SDL_GetWindowSizeInPixels(desc.renderWindow, (int *)(&dstWidth), (int *)(&dstHeight));
#   elif defined(__ANDROID__)
        dstWidth = ANativeWindow_getWidth(desc.renderWindow);
        dstHeight = ANativeWindow_getHeight(desc.renderWindow);
#   elif defined(__SWITCH__)
        const uint32_t requestedSize = SwitchSwapChainSize.load(std::memory_order_acquire);
        uint32_t nativeWidth = 0;
        uint32_t nativeHeight = 0;
        if (requestedSize != 0) {
            dstWidth = requestedSize >> 16;
            dstHeight = requestedSize & 0xFFFF;
        }
        else if (desc.renderWindow != nullptr && nwindowGetDimensions(desc.renderWindow, &nativeWidth, &nativeHeight) == 0) {
            dstWidth = nativeWidth;
            dstHeight = nativeHeight;
        }
        else {
            dstWidth = 1280;
            dstHeight = 720;
        }
#   elif defined(__linux__)
        XWindowAttributes attributes;
        XGetWindowAttributes(desc.renderWindow.display, desc.renderWindow.window, &attributes);
        // The attributes width and height members do not include the border.
        dstWidth = attributes.width;
        dstHeight = attributes.height;
#   elif defined(__APPLE__)
        CocoaWindowAttributes attributes;
        windowWrapper->getWindowAttributes(&attributes);
        dstWidth = attributes.width;
        dstHeight = attributes.height;
#   endif
    }

    bool VulkanSwapChain::acquireTexture(RenderCommandSemaphore *signalSemaphore, uint32_t *textureIndex) {
        assert(signalSemaphore != nullptr);

        VulkanCommandSemaphore *interfaceSemaphore = static_cast<VulkanCommandSemaphore *>(signalSemaphore);
        VkResult res = vkAcquireNextImageKHR(commandQueue->device->vk, vk, UINT64_MAX, interfaceSemaphore->vk, VK_NULL_HANDLE, textureIndex);
#   if defined(__SWITCH__)
        ReportSwitchDeviceLost(res, "vkAcquireNextImageKHR");
#   endif
        if ((res != VK_SUCCESS) && (res != VK_SUBOPTIMAL_KHR)) {
            return false;
        }

        return true;
    }

    void VulkanSwapChain::releaseSwapChain() {
#if defined(__SWITCH__)
        releaseFrameGeneration();
#endif
        if (vk != VK_NULL_HANDLE) {
            vkDestroySwapchainKHR(commandQueue->device->vk, vk, nullptr);
            vk = VK_NULL_HANDLE;
        }
    }

    void VulkanSwapChain::releaseImageViews() {
        for (VulkanTexture &texture : textures) {
            if (texture.imageView != VK_NULL_HANDLE) {
                vkDestroyImageView(commandQueue->device->vk, texture.imageView, nullptr);
                texture.imageView = VK_NULL_HANDLE;
            }
        }
    }

#if defined(__SWITCH__)
    void VulkanSwapChain::releaseFrameGeneration() {
        if (frameGenerationRuntime != nullptr) {
            lsfg_nx_destroy(frameGenerationRuntime);
            frameGenerationRuntime = nullptr;
        }

        frameGenerationInitAttempted = false;
    }
#endif

    // VulkanFramebuffer
    
    VulkanFramebuffer::VulkanFramebuffer(VulkanDevice *device, const RenderFramebufferDesc &desc) {
        assert(device != nullptr);

        this->device = device;
        depthAttachmentReadOnly = desc.depthAttachmentReadOnly;

        VkResult res;
        for (uint32_t i = 0; i < desc.colorAttachmentsCount; i++) {
            const VulkanTexture *colorAttachment;
            VkImageView colorAttachmentImageView;
            RenderFormat colorAttachmentFormat;
            if (desc.colorAttachmentViews && desc.colorAttachmentViews[i]) {
                const VulkanTextureView* colorAttachmentView = static_cast<const VulkanTextureView *>(desc.colorAttachmentViews[i]);
                colorAttachment = colorAttachmentView->texture;
                colorAttachmentImageView = colorAttachmentView->vk;
                colorAttachmentFormat = colorAttachmentView->desc.format;
            } else {
                colorAttachment = static_cast<const VulkanTexture *>(desc.colorAttachments[i]);
                colorAttachmentImageView = colorAttachment->imageView;
                colorAttachmentFormat = colorAttachment->desc.format;
            }
            assert((colorAttachment->desc.flags & RenderTextureFlag::RENDER_TARGET) && "Color attachment must be a render target.");
            colorAttachments.emplace_back(colorAttachment);
            imageViews.emplace_back(colorAttachmentImageView);

            // mk9-lauta (2026-12-22): what every attachment covers (it was the first one's size): a framebuffer larger
            // than one of its attachments is not valid, and a phone's tiles then have nothing behind them there.
            if (i == 0) {
                width = uint32_t(colorAttachment->desc.width);
                height = colorAttachment->desc.height;
            }
            else {
                width = std::min(width, uint32_t(colorAttachment->desc.width));
                height = std::min(height, uint32_t(colorAttachment->desc.height));
            }

            VkAttachmentReference reference = {};
            reference.attachment = uint32_t(attachments.size());
            reference.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            colorReferences.emplace_back(reference);

            VkAttachmentDescription attachment = {};
            attachment.format = toVk(colorAttachmentFormat);
            attachment.samples = VkSampleCountFlagBits(colorAttachment->desc.multisampling.sampleCount);
            attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            attachment.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            attachment.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            attachments.emplace_back(attachment);
        }

        if (desc.depthAttachment != nullptr || desc.depthAttachmentView != nullptr) {
            VkImageView depthAttachmentImageView;
            RenderTextureViewDesc depthAttachmentViewDesc;
            if (desc.depthAttachmentView != nullptr) {
                const VulkanTextureView* depthAttachmentView = static_cast<const VulkanTextureView *>(desc.depthAttachmentView);
                depthAttachment = depthAttachmentView->texture;
                depthAttachmentImageView = depthAttachmentView->vk;
                depthAttachmentViewDesc = depthAttachmentView->desc;
            } else {
                depthAttachment = static_cast<const VulkanTexture *>(desc.depthAttachment);
                depthAttachmentImageView = depthAttachment->imageView;
                depthAttachmentViewDesc.format = depthAttachment->desc.format;
                depthAttachmentViewDesc.dimension = RenderTextureDimensionToView(depthAttachment->desc.dimension);
            }
            if (RenderFormatIsDepth(depthAttachmentViewDesc.format) && RenderFormatIsStencil(depthAttachmentViewDesc.format)) {
                // Base image view is configured for sampling depth. For framebuffer attachment,
                // create a separate view configured for both depth and stencil.
                depthAttachmentView = std::make_unique<VulkanTextureView>(depthAttachment, depthAttachmentViewDesc);
                depthAttachmentImageView = depthAttachmentView->vk;
            }
            assert((depthAttachment->desc.flags & RenderTextureFlag::DEPTH_TARGET) && "Depth attachment must be a depth target.");
            imageViews.emplace_back(depthAttachmentImageView);

            if (desc.colorAttachmentsCount == 0) {
                width = uint32_t(depthAttachment->desc.width);
                height = depthAttachment->desc.height;
            }
            else {
                width = std::min(width, uint32_t(depthAttachment->desc.width));  // mk9-lauta (2026-12-22): as above
                height = std::min(height, uint32_t(depthAttachment->desc.height));
            }

            depthReference.attachment = uint32_t(attachments.size());
            depthReference.layout = desc.depthAttachmentReadOnly ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

            // Upgrade the operations to NONE if supported. Fixes the following validation issue: https://github.com/KhronosGroup/Vulkan-ValidationLayers/issues/2349
            // We prefer to just ignore this potential hazard on older Vulkan versions as it just seems to be an edge case for some hardware.
            const bool preferNoneForReadOnly = desc.depthAttachmentReadOnly && device->loadStoreOpNoneSupported;
            VkAttachmentDescription attachment = {};
            attachment.format = toVk(depthAttachmentViewDesc.format);
            attachment.samples = VkSampleCountFlagBits(depthAttachment->desc.multisampling.sampleCount);
#if defined(__SWITCH__)
            // [Switch] Round 15: a read-only depth attachment is still depth tested, so its values are loaded (LOAD_OP_NONE
            // leaves the contents undefined inside the pass, and NVK turns ZCULL off for it); only the store is NONE.
            attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
#else
            attachment.loadOp = preferNoneForReadOnly ? VK_ATTACHMENT_LOAD_OP_NONE_EXT : VK_ATTACHMENT_LOAD_OP_LOAD;
#endif
            attachment.storeOp = preferNoneForReadOnly ? VK_ATTACHMENT_STORE_OP_NONE_EXT : VK_ATTACHMENT_STORE_OP_STORE;
            attachment.stencilLoadOp = attachment.loadOp;
            attachment.stencilStoreOp = attachment.storeOp;
            attachment.initialLayout = depthReference.layout;
            attachment.finalLayout = depthReference.layout;
            attachments.emplace_back(attachment);
        }

        VkSubpassDescription subpass = {};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.pColorAttachments = !colorReferences.empty() ? colorReferences.data() : nullptr;
        subpass.colorAttachmentCount = uint32_t(colorReferences.size());

        if (desc.depthAttachment != nullptr || desc.depthAttachmentView != nullptr) {
            subpass.pDepthStencilAttachment = &depthReference;
        }

        VkRenderPassCreateInfo passInfo = {};
        passInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        passInfo.pAttachments = attachments.data();
        passInfo.attachmentCount = uint32_t(attachments.size());
        passInfo.pSubpasses = &subpass;
        passInfo.subpassCount = 1;

        AddPassDependency(passInfo);
        res = vkCreateRenderPass(device->vk, &passInfo, nullptr, &renderPass);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreateRenderPass failed with error code 0x%X.\n", res);
            return;
        }
        
        VkFramebufferCreateInfo fbInfo = {};
        fbInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fbInfo.renderPass = renderPass;
        fbInfo.pAttachments = imageViews.data();
        fbInfo.attachmentCount = uint32_t(imageViews.size());
        fbInfo.width = width;
        fbInfo.height = height;
        fbInfo.layers = 1;

        res = vkCreateFramebuffer(device->vk, &fbInfo, nullptr, &vk);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreateFramebuffer failed with error code 0x%X.\n", res);
            return;
        }
    }

    VulkanFramebuffer::~VulkanFramebuffer() {
        if (vk != VK_NULL_HANDLE) {
            vkDestroyFramebuffer(device->vk, vk, nullptr);
        }

        if (renderPass != VK_NULL_HANDLE) {
            vkDestroyRenderPass(device->vk, renderPass, nullptr);
        }

        for (const ClearingPass &clearing : clearingPasses) {
            vkDestroyFramebuffer(device->vk, clearing.framebuffer, nullptr);
            vkDestroyRenderPass(device->vk, clearing.renderPass, nullptr);
        }
    }

    // mk9-lauta (2026-12-23): differs from renderPass in its load operations alone, so the pipelines take either.
    VulkanFramebuffer::ClearingPass VulkanFramebuffer::passThatClears(uint32_t clears) const {
        for (const ClearingPass &clearing : clearingPasses) {
            if (clearing.clears == clears) {
                return clearing;
            }
        }

        std::vector<VkAttachmentDescription> clearingAttachments = attachments;
        for (uint32_t i = 0; i < colorAttachments.size(); i++) {
            if (clears & (1u << i)) {
                clearingAttachments[i].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            }
        }

        if (depthAttachment != nullptr) {
            VkAttachmentDescription &depth = clearingAttachments.back();
            if (clears & (1u << ClearDepthBit)) {
                depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            }

            if (clears & (1u << ClearStencilBit)) {
                depth.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            }
        }

        VkSubpassDescription subpass = {};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.pColorAttachments = !colorReferences.empty() ? colorReferences.data() : nullptr;
        subpass.colorAttachmentCount = uint32_t(colorReferences.size());
        subpass.pDepthStencilAttachment = (depthAttachment != nullptr) ? &depthReference : nullptr;

        VkRenderPassCreateInfo passInfo = {};
        passInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        passInfo.pAttachments = clearingAttachments.data();
        passInfo.attachmentCount = uint32_t(clearingAttachments.size());
        passInfo.pSubpasses = &subpass;
        passInfo.subpassCount = 1;

        ClearingPass clearing;
        clearing.clears = clears;
        AddPassDependency(passInfo);
        VkResult res = vkCreateRenderPass(device->vk, &passInfo, nullptr, &clearing.renderPass);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreateRenderPass failed with error code 0x%X.\n", res);
            return {};
        }

        VkFramebufferCreateInfo fbInfo = {};
        fbInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fbInfo.renderPass = clearing.renderPass;
        fbInfo.pAttachments = imageViews.data();
        fbInfo.attachmentCount = uint32_t(imageViews.size());
        fbInfo.width = width;
        fbInfo.height = height;
        fbInfo.layers = 1;
        res = vkCreateFramebuffer(device->vk, &fbInfo, nullptr, &clearing.framebuffer);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreateFramebuffer failed with error code 0x%X.\n", res);
            vkDestroyRenderPass(device->vk, clearing.renderPass, nullptr);
            return {};
        }

        clearingPasses.emplace_back(clearing);
        return clearing;
    }

    uint32_t VulkanFramebuffer::getWidth() const {
        return width;
    }

    uint32_t VulkanFramebuffer::getHeight() const {
        return height;
    }

    bool VulkanFramebuffer::contains(const VulkanTexture *attachment) const {
        assert(attachment != nullptr);

        for (uint32_t i = 0; i < colorAttachments.size(); i++) {
            if (colorAttachments[i] == attachment) {
                return true;
            }
        }

        return (depthAttachment == attachment);
    }

    // VulkanQueryPool

    VulkanQueryPool::VulkanQueryPool(VulkanDevice *device, uint32_t queryCount) {
        assert(device != nullptr);
        assert(queryCount > 0);

        this->device = device;

        VkQueryPoolCreateInfo createInfo = {};
        createInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        createInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
        createInfo.queryCount = queryCount;
        
        VkResult res = vkCreateQueryPool(device->vk, &createInfo, nullptr, &vk);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreateQueryPool failed with error code 0x%X.\n", res);
            return;
        }
        
        results.resize(queryCount);
    }

    VulkanQueryPool::~VulkanQueryPool() {
        vkDestroyQueryPool(device->vk, vk, nullptr);
    }

    void VulkanQueryPool::queryResults() {
        queryResults(uint32_t(results.size()));
    }

    // banjo-nx (package 28b): only queries [0, count), so a frame's unwritten ones need no filling.
    bool VulkanQueryPool::queryResults(uint32_t count) {
        count = std::min<uint32_t>(count, uint32_t(results.size()));
        if (count == 0)
            return true;
	    VkResult res = vkGetQueryPoolResults(device->vk, vk, 0, count, sizeof(uint64_t) * count, results.data(), sizeof(uint64_t), VK_QUERY_RESULT_64_BIT);
        if (res != VK_SUCCESS) {
#       if defined(__SWITCH__)
            ReportSwitchDeviceLost(res, "vkGetQueryPoolResults");
#       endif
            fprintf(stderr, "vkGetQueryPoolResults failed with error code 0x%X.\n", res);
            return true;
        }

        // Conversion sourced from Godot Engine's Vulkan Rendering Driver.
        auto mult64to128 = [](uint64_t u, uint64_t v, uint64_t &h, uint64_t &l) {
            uint64_t u1 = (u & 0xffffffff);
            uint64_t v1 = (v & 0xffffffff);
            uint64_t t = (u1 * v1);
            uint64_t w3 = (t & 0xffffffff);
            uint64_t k = (t >> 32);
    
            u >>= 32;
            t = (u * v1) + k;
            k = (t & 0xffffffff);
            uint64_t w1 = (t >> 32);
    
            v >>= 32;
            t = (u1 * v) + k;
            k = (t >> 32);
    
            h = (u * v) + w1 + k;
            l = (t << 32) + w3;
        };

        // Convert results to timestamps.
        constexpr uint64_t shift_bits = 16;
        double timestampPeriod = double(device->physicalDeviceProperties.limits.timestampPeriod);
#if defined(__SWITCH__)
        // banjo-nx (package 28): NVK on Horizon reports a period of 1 ns, but the Tegra X1's GPU timer ticks at
        // 614.4 MHz (1.6276 ns; UnleashedRecomp-NX measured 1.627 against the wall clock): GPU times read 61 % of
        // the real ones.
        if (timestampPeriod == 1.0)
            timestampPeriod = 1.0e9 / 614.4e6;
#endif
        uint64_t h = 0, l = 0;
        for (uint32_t i = 0; i < count; ++i) {
            uint64_t &result = results[i];
            mult64to128(result, uint64_t(timestampPeriod * double(1 << shift_bits)), h, l);
            result = l;
            result >>= shift_bits;
            result |= h << (64 - shift_bits);
        }
        return true;
    }

    const uint64_t *VulkanQueryPool::getResults() const {
        return results.data();
    }

    uint32_t VulkanQueryPool::getCount() const {
        return uint32_t(results.size());
    }

    // VulkanCommandList

    VulkanCommandList::VulkanCommandList(VulkanCommandQueue *queue) {
        assert(queue != nullptr);

        this->queue = queue;

        VkCommandPoolCreateInfo poolInfo = {};
        poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        poolInfo.queueFamilyIndex = queue->device->queueFamilyIndices[toFamilyIndex(queue->type)];

        VkResult res = vkCreateCommandPool(queue->device->vk, &poolInfo, nullptr, &commandPool);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreateCommandPool failed with error code 0x%X.\n", res);
            return;
        }

        VkCommandBufferAllocateInfo allocateInfo = {};
        allocateInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocateInfo.commandPool = commandPool;
        allocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocateInfo.commandBufferCount = 1;

        res = vkAllocateCommandBuffers(queue->device->vk, &allocateInfo, &vk);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkAllocateCommandBuffers failed with error code 0x%X.\n", res);
            return;
        }
    }

    VulkanCommandList::~VulkanCommandList() {
        if (vk != VK_NULL_HANDLE) {
            vkFreeCommandBuffers(queue->device->vk, commandPool, 1, &vk);
        }

        if (commandPool != VK_NULL_HANDLE) {
            vkDestroyCommandPool(queue->device->vk, commandPool, nullptr);
        }
    }

    void VulkanCommandList::resetStateCache() {
        boundGraphicsPipeline = VK_NULL_HANDLE;
        boundComputePipeline = VK_NULL_HANDLE;
        indexBufferBound = false;
        boundVertexBufferMask = 0;
        viewportBound = false;
        scissorBound = false;
        depthBiasBound = false;
    }

    void VulkanCommandList::begin() {
        resetStateCache();
        pendingClears = 0;
        discarded.clear();
        if (PassTraceFile() != nullptr) {
            const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
            if (TracePasses && (ms % 10000 >= 100)) {
                PLUME_TRACE("window ends\n");
                fflush(PassTraceFile());
            }
            TracePasses = ms % 10000 < 100;
            PLUME_TRACE("begin %p\n", (void *)(vk));
        }
#if defined(__APPLE__)
        graphicsSet0 = VK_NULL_HANDLE;
        graphicsSet0Layout = VK_NULL_HANDLE;
#endif
        vkResetCommandBuffer(vk, 0);

        VkCommandBufferBeginInfo beginInfo = {};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

        VkResult res = vkBeginCommandBuffer(vk, &beginInfo);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkBeginCommandBuffer failed with error code 0x%X.\n", res);
            return;
        }
    }

    void VulkanCommandList::end() {
        endActiveRenderPass("end");
        PLUME_TRACE("end %p\n", (void *)(vk));

        VkResult res = vkEndCommandBuffer(vk);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkEndCommandBuffer failed with error code 0x%X.\n", res);
            return;
        }

        targetFramebuffer = nullptr;
        activeComputePipelineLayout = nullptr;
        activeGraphicsPipelineLayout = nullptr;
        activeRaytracingPipelineLayout = nullptr;
    }

    void VulkanCommandList::barriers(RenderBarrierStages stages, const RenderBufferBarrier *bufferBarriers, uint32_t bufferBarriersCount, const RenderTextureBarrier *textureBarriers, uint32_t textureBarriersCount) {
        assert((bufferBarriersCount == 0) || (bufferBarriers != nullptr));
        assert((textureBarriersCount == 0) || (textureBarriers != nullptr));

        if ((bufferBarriersCount == 0) && (textureBarriersCount == 0)) {
            return;
        }

        // mk9-lauta (2026-12-23): clears still to come wait for the next pass, unless a barrier is for what they clear.
        bool clearsWait = (activeRenderPass == VK_NULL_HANDLE) && (pendingClears != 0);
        for (uint32_t i = 0; (i < textureBarriersCount) && clearsWait; i++) {
            clearsWait = !targetFramebuffer->contains(static_cast<const VulkanTexture *>(textureBarriers[i].texture));
        }

        if (!clearsWait) {
            endActiveRenderPass(textureBarriersCount ? "texture barrier" : "buffer barrier");
        }

        const bool geometryEnabled = queue->device->capabilities.geometryShader;
        const bool rtEnabled = queue->device->capabilities.raytracing;
        const bool exactStages = ExactStages.load(std::memory_order_relaxed);
        VkPipelineStageFlags srcStageMask = exactStages ? 0 : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        VkPipelineStageFlags dstStageMask = exactStages ? 0 : (VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT | toStageFlags(stages, geometryEnabled, rtEnabled));
        const auto use = [&](VkPipelineStageFlags &usedStages, VkPipelineStageFlags from, VkPipelineStageFlags to) {
            srcStageMask |= exactStages ? usedStages : from;
            dstStageMask |= to;
            usedStages = to;
        };
        std::vector<VkBufferMemoryBarrier> &bufferMemoryBarriers = scratchBufferBarriers;
        std::vector<VkImageMemoryBarrier> &imageMemoryBarriers = scratchImageBarriers;
        const bool preciseBarriers = PreciseBarriers.load(std::memory_order_relaxed);
        bufferMemoryBarriers.clear();
        imageMemoryBarriers.clear();

        for (uint32_t i = 0; i < bufferBarriersCount; i++) {
            const RenderBufferBarrier &bufferBarrier = bufferBarriers[i];
            VulkanBuffer *interfaceBuffer = static_cast<VulkanBuffer *>(bufferBarrier.buffer);
            VkBufferMemoryBarrier bufferMemoryBarrier = {};
            bufferMemoryBarrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
            if (preciseBarriers) {
                // Previous writes need to be made available; previous reads only need the execution
                // dependency given by the stage masks.
                // No earlier barrier means no stage to wait on (TOP_OF_PIPE), so no access either.
                const bool previouslyWritten = (interfaceBuffer->barrierStages != RenderBarrierStage::NONE) && (interfaceBuffer->barrierAccess & RenderBufferAccess::WRITE);
                bufferMemoryBarrier.srcAccessMask = previouslyWritten ? toBufferWriteAccess(interfaceBuffer->barrierStages) : 0;
                bufferMemoryBarrier.dstAccessMask = 0;
                bufferMemoryBarrier.dstAccessMask |= (bufferBarrier.accessBits & RenderBufferAccess::READ) ? toBufferReadAccess(stages, interfaceBuffer->desc.flags) : 0;
                bufferMemoryBarrier.dstAccessMask |= (bufferBarrier.accessBits & RenderBufferAccess::WRITE) ? toBufferWriteAccess(stages) : 0;
                if ((bufferBarrier.accessBits == RenderBufferAccess::NONE) || !stagesCover(stages, bufferMemoryBarrier.dstAccessMask)) {
                    bufferMemoryBarrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
                    bufferMemoryBarrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
                }
            }
            else {
                bufferMemoryBarrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT; // TODO
                bufferMemoryBarrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT; // TODO
            }
            bufferMemoryBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            bufferMemoryBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            bufferMemoryBarrier.buffer = interfaceBuffer->vk;
            bufferMemoryBarrier.offset = 0;
            bufferMemoryBarrier.size = interfaceBuffer->desc.size;
            bufferMemoryBarriers.emplace_back(bufferMemoryBarrier);
            use(interfaceBuffer->usedStages, toStageFlags(interfaceBuffer->barrierStages, geometryEnabled, rtEnabled),
                exactStages ? toUsedStages(stages, interfaceBuffer->desc, geometryEnabled, rtEnabled) : 0);
            interfaceBuffer->barrierStages = stages;
            interfaceBuffer->barrierAccess = (bufferBarrier.accessBits != RenderBufferAccess::NONE) ? bufferBarrier.accessBits : (RenderBufferAccess::READ | RenderBufferAccess::WRITE);
        }

        for (uint32_t i = 0; i < textureBarriersCount; i++) {
            const RenderTextureBarrier &textureBarrier = textureBarriers[i];
            VulkanTexture *interfaceTexture = static_cast<VulkanTexture *>(textureBarrier.texture);
            VkImageMemoryBarrier imageMemoryBarrier = {};
            imageMemoryBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            imageMemoryBarrier.image = interfaceTexture->vk;
            if (preciseBarriers && stagesCover(stages, toDstAccess(textureBarrier.layout))) {
                imageMemoryBarrier.srcAccessMask = toSrcAccess(interfaceTexture->textureLayout);
                imageMemoryBarrier.dstAccessMask = toDstAccess(textureBarrier.layout);
            }
            else {
                imageMemoryBarrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT; // TODO
                imageMemoryBarrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT; // TODO
            }
            imageMemoryBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            imageMemoryBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            imageMemoryBarrier.oldLayout = toImageLayout(interfaceTexture->textureLayout);
            imageMemoryBarrier.newLayout = toImageLayout(textureBarrier.layout);
            imageMemoryBarrier.subresourceRange.levelCount = interfaceTexture->desc.mipLevels;
            imageMemoryBarrier.subresourceRange.layerCount = interfaceTexture->desc.arraySize;
            imageMemoryBarrier.subresourceRange.aspectMask = toAspectFlags(interfaceTexture->desc.format, interfaceTexture->desc.flags);
            imageMemoryBarriers.emplace_back(imageMemoryBarrier);
            use(interfaceTexture->usedStages, toStageFlags(interfaceTexture->barrierStages, geometryEnabled, rtEnabled),
                exactStages ? toUsedStages(stages, textureBarrier.layout, geometryEnabled, rtEnabled) : 0);
            PLUME_TRACE("barrier %p image %p %d to %d\n", (void *)(vk), (void *)(interfaceTexture->vk), int(interfaceTexture->textureLayout), int(textureBarrier.layout));
            if ((textureBarrier.layout != RenderTextureLayout::COLOR_WRITE) && (textureBarrier.layout != RenderTextureLayout::DEPTH_WRITE)) {
                takeDiscarded(interfaceTexture);  // something else is about to write it, or to read it as it is
            }

            interfaceTexture->textureLayout = textureBarrier.layout;
            interfaceTexture->barrierStages = stages;
        }
        
        if (bufferMemoryBarriers.empty() && imageMemoryBarriers.empty()) {
            return;
        }

        srcStageMask = (srcStageMask != 0) ? srcStageMask : VkPipelineStageFlags(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
        dstStageMask = (dstStageMask != 0) ? dstStageMask : VkPipelineStageFlags(VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
        PLUME_TRACE("stages %p %X to %X\n", (void *)(vk), srcStageMask, dstStageMask);
        vkCmdPipelineBarrier(vk, srcStageMask, dstStageMask, 0, 0, nullptr, uint32_t(bufferMemoryBarriers.size()), bufferMemoryBarriers.data(), uint32_t(imageMemoryBarriers.size()), imageMemoryBarriers.data());
    }

    void VulkanCommandList::dispatch(uint32_t threadGroupCountX, uint32_t threadGroupCountY, uint32_t threadGroupCountZ) {
        assert(activeComputePipelineLayout != nullptr);

        vkCmdDispatch(vk, threadGroupCountX, threadGroupCountY, threadGroupCountZ);
    }

    void VulkanCommandList::traceRays(uint32_t width, uint32_t height, uint32_t depth, RenderBufferReference shaderBindingTable, const RenderShaderBindingGroupsInfo &shaderBindingGroupsInfo) {
        const VulkanBuffer *interfaceBuffer = static_cast<const VulkanBuffer *>(shaderBindingTable.ref);
        assert(interfaceBuffer != nullptr);
        assert((interfaceBuffer->desc.flags & RenderBufferFlag::SHADER_BINDING_TABLE) && "Buffer must allow being used as a shader binding table.");
        assert(activeRaytracingPipelineLayout != nullptr);

        VkBufferDeviceAddressInfo tableAddressInfo = {};
        tableAddressInfo.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
        tableAddressInfo.buffer = interfaceBuffer->vk;

        const VkDeviceAddress tableAddress = vkGetBufferDeviceAddress(queue->device->vk, &tableAddressInfo) + shaderBindingTable.offset;
        const RenderShaderBindingGroupInfo &rayGen = shaderBindingGroupsInfo.rayGen;
        const RenderShaderBindingGroupInfo &miss = shaderBindingGroupsInfo.miss;
        const RenderShaderBindingGroupInfo &hitGroup = shaderBindingGroupsInfo.hitGroup;
        const RenderShaderBindingGroupInfo &callable = shaderBindingGroupsInfo.callable;
        VkStridedDeviceAddressRegionKHR rayGenSbt = {};
        VkStridedDeviceAddressRegionKHR missSbt = {};
        VkStridedDeviceAddressRegionKHR hitSbt = {};
        VkStridedDeviceAddressRegionKHR callableSbt = {};
        rayGenSbt.deviceAddress = (rayGen.size > 0) ? (tableAddress + rayGen.offset + rayGen.startIndex * rayGen.stride) : 0;
        rayGenSbt.size = rayGen.stride; // RayGen is a special case where the size must be the same as the stride.
        rayGenSbt.stride = rayGen.stride;
        missSbt.deviceAddress = (miss.size > 0) ? (tableAddress + miss.offset + miss.startIndex * miss.stride) : 0;
        missSbt.size = miss.size;
        missSbt.stride = miss.stride;
        hitSbt.deviceAddress = (hitGroup.size > 0) ? (tableAddress + hitGroup.offset + hitGroup.startIndex * hitGroup.stride) : 0;
        hitSbt.size = hitGroup.size;
        hitSbt.stride = hitGroup.stride;
        callableSbt.deviceAddress = (callable.size > 0) ? (tableAddress + callable.offset + callable.startIndex * callable.stride) : 0;
        callableSbt.size = callable.size;
        callableSbt.stride = callable.stride;
        vkCmdTraceRaysKHR(vk, &rayGenSbt, &missSbt, &hitSbt, &callableSbt, width, height, depth);
    }

    void VulkanCommandList::drawInstanced(uint32_t vertexCountPerInstance, uint32_t instanceCount, uint32_t startVertexLocation, uint32_t startInstanceLocation) {
        assert(activeGraphicsPipelineLayout != nullptr);
        checkActiveRenderPass();
        tracedFirst = (passDraws++ == 0) ? vertexCountPerInstance : tracedFirst;

        vkCmdDraw(vk, vertexCountPerInstance, instanceCount, startVertexLocation, startInstanceLocation);
    }
    
    void VulkanCommandList::drawIndexedInstanced(uint32_t indexCountPerInstance, uint32_t instanceCount, uint32_t startIndexLocation, int32_t baseVertexLocation, uint32_t startInstanceLocation) {
        assert(activeGraphicsPipelineLayout != nullptr);
        checkActiveRenderPass();
        tracedFirst = (passDraws++ == 0) ? indexCountPerInstance : tracedFirst;

        vkCmdDrawIndexed(vk, indexCountPerInstance, instanceCount, startIndexLocation, baseVertexLocation, startInstanceLocation);
    }

    void VulkanCommandList::setPipeline(const RenderPipeline *pipeline) {
        assert(pipeline != nullptr);

        const VulkanPipeline *interfacePipeline = static_cast<const VulkanPipeline *>(pipeline);
        switch (interfacePipeline->type) {
        case VulkanPipeline::Type::Compute: {
            const VulkanComputePipeline *computePipeline = static_cast<const VulkanComputePipeline *>(interfacePipeline);
            if (computePipeline->vk != boundComputePipeline) {
                vkCmdBindPipeline(vk, VK_PIPELINE_BIND_POINT_COMPUTE, computePipeline->vk);
                boundComputePipeline = computePipeline->vk;
            }

            break;
        }
        case VulkanPipeline::Type::Graphics: {
            const VulkanGraphicsPipeline *graphicsPipeline = static_cast<const VulkanGraphicsPipeline *>(interfacePipeline);
            if (graphicsPipeline->vk != boundGraphicsPipeline) {
                vkCmdBindPipeline(vk, VK_PIPELINE_BIND_POINT_GRAPHICS, graphicsPipeline->vk);
                boundGraphicsPipeline = graphicsPipeline->vk;

                // Binding a pipeline whose depth bias is static makes the dynamic value undefined.
                if (!graphicsPipeline->dynamicDepthBias) {
                    depthBiasBound = false;
                }
            }

            break;
        }
        case VulkanPipeline::Type::Raytracing: {
            const VulkanRaytracingPipeline *raytracingPipeline = static_cast<const VulkanRaytracingPipeline *>(interfacePipeline);
            vkCmdBindPipeline(vk, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, raytracingPipeline->vk);
            break;
        }
        default:
            assert(false && "Unknown pipeline type.");
            break;
        }
    }

    void VulkanCommandList::setComputePipelineLayout(const RenderPipelineLayout *pipelineLayout) {
        assert(pipelineLayout != nullptr);

        activeComputePipelineLayout = static_cast<const VulkanPipelineLayout *>(pipelineLayout);
    }

    void VulkanCommandList::setComputePushConstants(uint32_t rangeIndex, const void *data, uint32_t offset, uint32_t size) {
        assert(activeComputePipelineLayout != nullptr);
        assert(rangeIndex < activeComputePipelineLayout->pushConstantRanges.size());
        
        const VkPushConstantRange &range = activeComputePipelineLayout->pushConstantRanges[rangeIndex];
        vkCmdPushConstants(vk, activeComputePipelineLayout->vk, range.stageFlags & VK_SHADER_STAGE_COMPUTE_BIT, range.offset + offset, size == 0 ? range.size : size, data);
    }

    void VulkanCommandList::setComputeDescriptorSet(RenderDescriptorSet *descriptorSet, uint32_t setIndex) {
        setDescriptorSet(VK_PIPELINE_BIND_POINT_COMPUTE, activeComputePipelineLayout, descriptorSet, setIndex);
    }

    void VulkanCommandList::setGraphicsPipelineLayout(const RenderPipelineLayout *pipelineLayout) {
        assert(pipelineLayout != nullptr);

        activeGraphicsPipelineLayout = static_cast<const VulkanPipelineLayout *>(pipelineLayout);
    }

    void VulkanCommandList::setGraphicsPushConstants(uint32_t rangeIndex, const void *data, uint32_t offset, uint32_t size) {
        assert(activeGraphicsPipelineLayout != nullptr);
        assert(rangeIndex < activeGraphicsPipelineLayout->pushConstantRanges.size());

        const VkPushConstantRange &range = activeGraphicsPipelineLayout->pushConstantRanges[rangeIndex];
        vkCmdPushConstants(vk, activeGraphicsPipelineLayout->vk, range.stageFlags & VK_SHADER_STAGE_ALL_GRAPHICS, range.offset + offset, size == 0 ? range.size : size, data);
    }

    void VulkanCommandList::setGraphicsDescriptorSet(RenderDescriptorSet *descriptorSet, uint32_t setIndex) {
        setDescriptorSet(VK_PIPELINE_BIND_POINT_GRAPHICS, activeGraphicsPipelineLayout, descriptorSet, setIndex);
    }

    void VulkanCommandList::setGraphicsRootDescriptor(RenderBufferReference bufferReference, uint32_t rootDescriptorIndex) {
        assert(false && "Root descriptors are not supported in Vulkan.");
    }

    void VulkanCommandList::setRaytracingPipelineLayout(const RenderPipelineLayout *pipelineLayout) {
        assert(pipelineLayout != nullptr);

        activeRaytracingPipelineLayout = static_cast<const VulkanPipelineLayout *>(pipelineLayout);
    }

    void VulkanCommandList::setRaytracingPushConstants(uint32_t rangeIndex, const void *data, uint32_t offset, uint32_t size) {
        assert(activeRaytracingPipelineLayout != nullptr);
        assert(rangeIndex < activeRaytracingPipelineLayout->pushConstantRanges.size());

        const VkPushConstantRange &range = activeRaytracingPipelineLayout->pushConstantRanges[rangeIndex];
        const VkShaderStageFlags raytracingStageFlags = VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_ANY_HIT_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR |
            VK_SHADER_STAGE_MISS_BIT_KHR | VK_SHADER_STAGE_INTERSECTION_BIT_KHR | VK_SHADER_STAGE_CALLABLE_BIT_KHR;

        vkCmdPushConstants(vk, activeRaytracingPipelineLayout->vk, range.stageFlags & raytracingStageFlags, range.offset + offset, size == 0 ? range.size : size, data);
    }

    void VulkanCommandList::setRaytracingDescriptorSet(RenderDescriptorSet *descriptorSet, uint32_t setIndex) {
        setDescriptorSet(VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, activeRaytracingPipelineLayout, descriptorSet, setIndex);
    }

    void VulkanCommandList::setIndexBuffer(const RenderIndexBufferView *view) {
        if (view != nullptr) {
            const VulkanBuffer *interfaceBuffer = static_cast<const VulkanBuffer *>(view->buffer.ref);
            const VkBuffer buffer = (interfaceBuffer != nullptr) ? interfaceBuffer->vk : VK_NULL_HANDLE;
            const VkIndexType indexType = toIndexType(view->format);
            if (indexBufferBound && (buffer == boundIndexBuffer) && (view->buffer.offset == boundIndexOffset) && (indexType == boundIndexType)) {
                return;
            }

            vkCmdBindIndexBuffer(vk, buffer, view->buffer.offset, indexType);
            boundIndexBuffer = buffer;
            boundIndexOffset = view->buffer.offset;
            boundIndexType = indexType;
            indexBufferBound = true;
        }
    }

    void VulkanCommandList::setVertexBuffers(uint32_t startSlot, const RenderVertexBufferView *views, uint32_t viewCount, const RenderInputSlot *inputSlots) {
        if ((views != nullptr) && (viewCount > 0)) {
            // Input slots aren't actually used by Vulkan as the stride is baked into the pipeline, but we validate it for the sake of consistency with D3D12.
            assert(inputSlots != nullptr);

            VkBuffer bufferArray[MaxCachedVertexBuffers];
            VkDeviceSize offsetArray[MaxCachedVertexBuffers];
            thread_local std::vector<VkBuffer> bufferVector;
            thread_local std::vector<VkDeviceSize> offsetVector;
            const bool cacheable = (startSlot + viewCount) <= MaxCachedVertexBuffers;
            VkBuffer *buffers = bufferArray;
            VkDeviceSize *offsets = offsetArray;
            if (!cacheable) {
                bufferVector.resize(viewCount);
                offsetVector.resize(viewCount);
                buffers = bufferVector.data();
                offsets = offsetVector.data();
            }

            bool unchanged = cacheable;
            for (uint32_t i = 0; i < viewCount; i++) {
                const VulkanBuffer *interfaceBuffer = static_cast<const VulkanBuffer *>(views[i].buffer.ref);
                if ((interfaceBuffer == nullptr) && !queue->device->nullDescriptorSupported) {
                    interfaceBuffer = static_cast<const VulkanBuffer *>(queue->device->nullBuffer.get());
                }

                buffers[i] = (interfaceBuffer != nullptr) ? interfaceBuffer->vk : VK_NULL_HANDLE;
                offsets[i] = views[i].buffer.offset;

                if (unchanged) {
                    const uint32_t slot = startSlot + i;
                    unchanged = ((boundVertexBufferMask >> slot) & 1) && (boundVertexBuffers[slot] == buffers[i]) && (boundVertexOffsets[slot] == offsets[i]);
                }
            }

            if (unchanged) {
                return;
            }

            vkCmdBindVertexBuffers(vk, startSlot, viewCount, buffers, offsets);

            if (cacheable) {
                for (uint32_t i = 0; i < viewCount; i++) {
                    boundVertexBuffers[startSlot + i] = buffers[i];
                    boundVertexOffsets[startSlot + i] = offsets[i];
                    boundVertexBufferMask |= 1U << (startSlot + i);
                }
            }
        }
    }

    void VulkanCommandList::setViewports(const RenderViewport *viewports, uint32_t count) {
        if (count > 1) {
            thread_local std::vector<VkViewport> viewportVector;
            viewportVector.clear();

            for (uint32_t i = 0; i < count; i++) {
                viewportVector.emplace_back(VkViewport{ viewports[i].x, viewports[i].y, viewports[i].width, viewports[i].height, viewports[i].minDepth, viewports[i].maxDepth });
            }

            if (!viewportVector.empty()) {
                vkCmdSetViewport(vk, 0, uint32_t(viewportVector.size()), viewportVector.data());
            }

            viewportBound = false;
        }
        else {
            // Single element fast path.
            VkViewport viewport = VkViewport{ viewports[0].x, viewports[0].y, viewports[0].width, viewports[0].height, viewports[0].minDepth, viewports[0].maxDepth };
            if (viewportBound && (memcmp(&viewport, &boundViewport, sizeof(viewport)) == 0)) {
                return;
            }

            vkCmdSetViewport(vk, 0, 1, &viewport);
            boundViewport = viewport;
            viewportBound = true;
        }
    }

    void VulkanCommandList::setScissors(const RenderRect *scissorRects, uint32_t count) {
        if (count > 1) {
            thread_local std::vector<VkRect2D> scissorVector;
            scissorVector.clear();

            for (uint32_t i = 0; i < count; i++) {
                scissorVector.emplace_back(VkRect2D{ VkOffset2D{ scissorRects[i].left, scissorRects[i].top }, VkExtent2D{ uint32_t(scissorRects[i].right - scissorRects[i].left), uint32_t(scissorRects[i].bottom - scissorRects[i].top) } });
            }

            if (!scissorVector.empty()) {
                vkCmdSetScissor(vk, 0, uint32_t(scissorVector.size()), scissorVector.data());
            }

            scissorBound = false;
        }
        else {
            // Single element fast path.
            VkRect2D scissor = VkRect2D{ VkOffset2D{ scissorRects[0].left, scissorRects[0].top }, VkExtent2D{ uint32_t(scissorRects[0].right - scissorRects[0].left), uint32_t(scissorRects[0].bottom - scissorRects[0].top) } };
            if (scissorBound && (memcmp(&scissor, &boundScissor, sizeof(scissor)) == 0)) {
                return;
            }

            if ((activeRenderPass != VK_NULL_HANDLE) && narrows(scissor)) {
                PLUME_TRACE("scissor %p %d,%d %ux%u of %ux%u after %u draws\n", (void *)(vk), scissor.offset.x, scissor.offset.y, scissor.extent.width, scissor.extent.height, targetFramebuffer->width, targetFramebuffer->height, passDraws);
            }

            // mk9-lauta (2026-12-25): see SetVulkanScissorPasses.
            if ((activeRenderPass != VK_NULL_HANDLE) && ScissorPasses.load(std::memory_order_relaxed) && (narrowPass || narrows(scissor))) {
                endActiveRenderPass("another scissor");
            }

            vkCmdSetScissor(vk, 0, 1, &scissor);
            boundScissor = scissor;
            scissorBound = true;
        }
    }

    void VulkanCommandList::setFramebuffer(const RenderFramebuffer *framebuffer) {
        // mk9-lauta (2026-12-23): the same targets again: their pass goes on, rather than being written back and read.
        if ((framebuffer != nullptr) && (framebuffer == targetFramebuffer) && TilePasses.load(std::memory_order_relaxed)) {
            return;
        }

        endActiveRenderPass("other targets");

        if (framebuffer != nullptr) {
            const VulkanFramebuffer *interfaceFramebuffer = static_cast<const VulkanFramebuffer *>(framebuffer);
            targetFramebuffer = interfaceFramebuffer;
        }
        else {
            targetFramebuffer = nullptr;
        }
    }

    void VulkanCommandList::setStencilReference(uint32_t reference) {
        vkCmdSetStencilReference(vk, VK_STENCIL_FACE_FRONT_AND_BACK, reference);
    }

    void VulkanCommandList::setDepthBias(float depthBias, float depthBiasClamp, float slopeScaledDepthBias) {
        const float values[3] = { depthBias, depthBiasClamp, slopeScaledDepthBias };
        if (depthBiasBound && (memcmp(values, boundDepthBias, sizeof(values)) == 0)) {
            return;
        }

        vkCmdSetDepthBias(vk, depthBias, depthBiasClamp, slopeScaledDepthBias);
        memcpy(boundDepthBias, values, sizeof(values));
        depthBiasBound = true;
    }

    static void clearCommonRectVector(uint32_t width, uint32_t height, const RenderRect *clearRects, uint32_t clearRectsCount, std::vector<VkClearRect> &rectVector) {
        rectVector.clear();

        if (clearRectsCount > 0) {
            for (uint32_t i = 0; i < clearRectsCount; i++) {
                VkClearRect clearRect;
                clearRect.rect.offset.x = clearRects[i].left;
                clearRect.rect.offset.y = clearRects[i].top;
                clearRect.rect.extent.width = clearRects[i].right - clearRects[i].left;
                clearRect.rect.extent.height = clearRects[i].bottom - clearRects[i].top;
                clearRect.baseArrayLayer = 0;
                clearRect.layerCount = 1;
                rectVector.emplace_back(clearRect);
            }
        }
        else {
            VkClearRect clearRect;
            clearRect.rect.offset.x = 0;
            clearRect.rect.offset.y = 0;
            clearRect.rect.extent.width = width;
            clearRect.rect.extent.height = height;
            clearRect.baseArrayLayer = 0;
            clearRect.layerCount = 1;
            rectVector.emplace_back(clearRect);
        }
    }

    void VulkanCommandList::clearColor(uint32_t attachmentIndex, RenderColor colorValue, const RenderRect *clearRects, uint32_t clearRectsCount) {
        assert(targetFramebuffer != nullptr);
        assert(attachmentIndex < targetFramebuffer->colorAttachments.size());
        assert((clearRectsCount == 0) || (clearRects != nullptr));

        if ((attachmentIndex < std::size(pendingClearColors)) && clearLater(clearRects, clearRectsCount)) {
            pendingClearColors[attachmentIndex].color = { { colorValue.r, colorValue.g, colorValue.b, colorValue.a } };
            pendingClears |= 1u << attachmentIndex;
            return;
        }

        checkActiveRenderPass(true);

        thread_local std::vector<VkClearRect> rectVector;
        clearCommonRectVector(targetFramebuffer->getWidth(), targetFramebuffer->getHeight(), clearRects, clearRectsCount, rectVector);

        VkClearAttachment attachment = {};
        auto &rgba = attachment.clearValue.color.float32;
        rgba[0] = colorValue.r;
        rgba[1] = colorValue.g;
        rgba[2] = colorValue.b;
        rgba[3] = colorValue.a;
        attachment.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        attachment.colorAttachment = attachmentIndex;
        PLUME_TRACE("clear %p colour %u after %u draws: %d,%d %ux%u\n", (void *)(vk), attachmentIndex, passDraws, rectVector[0].rect.offset.x, rectVector[0].rect.offset.y, rectVector[0].rect.extent.width, rectVector[0].rect.extent.height);
        vkCmdClearAttachments(vk, 1, &attachment, uint32_t(rectVector.size()), rectVector.data());
#if defined(__APPLE__)
        rebindAfterClear();
#endif
    }

    void VulkanCommandList::clearDepthStencil(bool clearDepth, bool clearStencil, float depthValue, uint32_t stencilValue, const RenderRect *clearRects, uint32_t clearRectsCount) {
        assert(targetFramebuffer != nullptr);
        assert((clearRectsCount == 0) || (clearRects != nullptr));

        if ((targetFramebuffer->depthAttachment != nullptr) && !targetFramebuffer->depthAttachmentReadOnly && clearLater(clearRects, clearRectsCount)) {
            if (clearDepth) {
                pendingClearDepth.depthStencil.depth = depthValue;
                pendingClears |= 1u << VulkanFramebuffer::ClearDepthBit;
            }

            if (clearStencil) {
                pendingClearDepth.depthStencil.stencil = stencilValue;
                pendingClears |= 1u << VulkanFramebuffer::ClearStencilBit;
            }

            return;
        }

        checkActiveRenderPass(true);

        thread_local std::vector<VkClearRect> rectVector;
        clearCommonRectVector(targetFramebuffer->getWidth(), targetFramebuffer->getHeight(), clearRects, clearRectsCount, rectVector);

        VkClearAttachment attachment = {};
        attachment.clearValue.depthStencil.depth = depthValue;
        attachment.clearValue.depthStencil.stencil = stencilValue;

        if (clearDepth) {
            attachment.aspectMask |= VK_IMAGE_ASPECT_DEPTH_BIT;
        }
        if (clearStencil) {
            attachment.aspectMask |= VK_IMAGE_ASPECT_STENCIL_BIT;
        }

        PLUME_TRACE("clear %p depth %u after %u draws: %d,%d %ux%u\n", (void *)(vk), attachment.aspectMask, passDraws, rectVector[0].rect.offset.x, rectVector[0].rect.offset.y, rectVector[0].rect.extent.width, rectVector[0].rect.extent.height);
        vkCmdClearAttachments(vk, 1, &attachment, uint32_t(rectVector.size()), rectVector.data());
#if defined(__APPLE__)
        rebindAfterClear();
#endif
    }

    void VulkanCommandList::copyBufferRegion(RenderBufferReference dstBuffer, RenderBufferReference srcBuffer, uint64_t size) {
        endActiveRenderPassFor(nullptr, nullptr, "buffer copy");

        assert(dstBuffer.ref != nullptr);
        assert(srcBuffer.ref != nullptr);

        const VulkanBuffer *interfaceDstBuffer = static_cast<const VulkanBuffer *>(dstBuffer.ref);
        const VulkanBuffer *interfaceSrcBuffer = static_cast<const VulkanBuffer *>(srcBuffer.ref);
        VkBufferCopy bufferCopy = {};
        bufferCopy.dstOffset = dstBuffer.offset;
        bufferCopy.srcOffset = srcBuffer.offset;
        bufferCopy.size = size;
        vkCmdCopyBuffer(vk, interfaceSrcBuffer->vk, interfaceDstBuffer->vk, 1, &bufferCopy);
    }

    void VulkanCommandList::copyTextureRegion(const RenderTextureCopyLocation &dstLocation, const RenderTextureCopyLocation &srcLocation, uint32_t dstX, uint32_t dstY, uint32_t dstZ, const RenderBox *srcBox) {
        endActiveRenderPassFor(dstLocation.texture, srcLocation.texture, "copy");
        PLUME_TRACE("copy %p image %p from %p\n", (void *)(vk), (void *)(dstLocation.texture != nullptr ? static_cast<const VulkanTexture *>(dstLocation.texture)->vk : VK_NULL_HANDLE), (void *)(srcLocation.texture != nullptr ? static_cast<const VulkanTexture *>(srcLocation.texture)->vk : VK_NULL_HANDLE));
        
        assert(dstLocation.type != RenderTextureCopyType::UNKNOWN);
        assert(srcLocation.type != RenderTextureCopyType::UNKNOWN);

        const VulkanTexture *dstTexture = static_cast<const VulkanTexture *>(dstLocation.texture);
        const VulkanTexture *srcTexture = static_cast<const VulkanTexture *>(srcLocation.texture);
        const VulkanBuffer *dstBuffer = static_cast<const VulkanBuffer *>(dstLocation.buffer);
        const VulkanBuffer *srcBuffer = static_cast<const VulkanBuffer *>(srcLocation.buffer);
        if ((dstLocation.type == RenderTextureCopyType::SUBRESOURCE) && (srcLocation.type == RenderTextureCopyType::PLACED_FOOTPRINT)) {
            assert(dstTexture != nullptr);
            assert(srcBuffer != nullptr);

            const uint32_t blockWidth = RenderFormatBlockWidth(dstTexture->desc.format);
            VkBufferImageCopy imageCopy = {};
            imageCopy.bufferOffset = srcLocation.placedFootprint.offset;
            imageCopy.bufferRowLength = ((srcLocation.placedFootprint.rowWidth + blockWidth - 1) / blockWidth) * blockWidth;
            imageCopy.bufferImageHeight = ((srcLocation.placedFootprint.height + blockWidth - 1) / blockWidth) * blockWidth;
            imageCopy.imageSubresource.aspectMask = toAspectFlags(dstTexture->desc.format, dstTexture->desc.flags);
            imageCopy.imageSubresource.baseArrayLayer = dstLocation.subresource.arrayIndex;
            imageCopy.imageSubresource.layerCount = 1;
            imageCopy.imageSubresource.mipLevel = dstLocation.subresource.mipLevel;
            imageCopy.imageOffset.x = dstX;
            imageCopy.imageOffset.y = dstY;
            imageCopy.imageOffset.z = dstZ;
            imageCopy.imageExtent.width = srcLocation.placedFootprint.width;
            imageCopy.imageExtent.height = srcLocation.placedFootprint.height;
            imageCopy.imageExtent.depth = srcLocation.placedFootprint.depth;
            vkCmdCopyBufferToImage(vk, srcBuffer->vk, dstTexture->vk, toImageLayout(dstTexture->textureLayout), 1, &imageCopy);
        }
        else if ((dstLocation.type == RenderTextureCopyType::PLACED_FOOTPRINT) && (srcLocation.type == RenderTextureCopyType::SUBRESOURCE)) {
            // banjo-nx (2026-10-17): texture to buffer, for readbacks, as D3D12's CopyTextureRegion takes it. The
            // footprint's width, height and depth are the copy's extent unless srcBox gives one.
            assert(srcTexture != nullptr);
            assert(dstBuffer != nullptr);
            assert((dstX == 0) && (dstY == 0) && (dstZ == 0));

            const uint32_t blockWidth = RenderFormatBlockWidth(srcTexture->desc.format);
            VkBufferImageCopy imageCopy = {};
            imageCopy.bufferOffset = dstLocation.placedFootprint.offset;
            imageCopy.bufferRowLength = ((dstLocation.placedFootprint.rowWidth + blockWidth - 1) / blockWidth) * blockWidth;
            imageCopy.bufferImageHeight = ((dstLocation.placedFootprint.height + blockWidth - 1) / blockWidth) * blockWidth;
            imageCopy.imageSubresource.aspectMask = toAspectFlags(srcTexture->desc.format, srcTexture->desc.flags);
            imageCopy.imageSubresource.baseArrayLayer = srcLocation.subresource.arrayIndex;
            imageCopy.imageSubresource.layerCount = 1;
            imageCopy.imageSubresource.mipLevel = srcLocation.subresource.mipLevel;
            if (srcBox != nullptr) {
                imageCopy.imageOffset.x = srcBox->left;
                imageCopy.imageOffset.y = srcBox->top;
                imageCopy.imageOffset.z = srcBox->front;
                imageCopy.imageExtent.width = srcBox->right - srcBox->left;
                imageCopy.imageExtent.height = srcBox->bottom - srcBox->top;
                imageCopy.imageExtent.depth = srcBox->back - srcBox->front;
            }
            else {
                imageCopy.imageExtent.width = dstLocation.placedFootprint.width;
                imageCopy.imageExtent.height = dstLocation.placedFootprint.height;
                imageCopy.imageExtent.depth = dstLocation.placedFootprint.depth;
            }

            vkCmdCopyImageToBuffer(vk, srcTexture->vk, toImageLayout(srcTexture->textureLayout), dstBuffer->vk, 1, &imageCopy);
        }
        else {
            VkImageCopy imageCopy = {};
            imageCopy.srcSubresource.aspectMask = toAspectFlags(srcTexture->desc.format, srcTexture->desc.flags);
            imageCopy.srcSubresource.baseArrayLayer = srcLocation.subresource.arrayIndex;
            imageCopy.srcSubresource.layerCount = 1;
            imageCopy.srcSubresource.mipLevel = srcLocation.subresource.mipLevel;
            imageCopy.dstSubresource.aspectMask = toAspectFlags(dstTexture->desc.format, dstTexture->desc.flags);
            imageCopy.dstSubresource.baseArrayLayer = dstLocation.subresource.arrayIndex;
            imageCopy.dstSubresource.layerCount = 1;
            imageCopy.dstSubresource.mipLevel = dstLocation.subresource.mipLevel;
            imageCopy.dstOffset.x = dstX;
            imageCopy.dstOffset.y = dstY;
            imageCopy.dstOffset.z = dstZ;

            if (srcBox != nullptr) {
                imageCopy.srcOffset.x = srcBox->left;
                imageCopy.srcOffset.y = srcBox->top;
                imageCopy.srcOffset.z = srcBox->front;
                imageCopy.extent.width = srcBox->right - srcBox->left;
                imageCopy.extent.height = srcBox->bottom - srcBox->top;
                imageCopy.extent.depth = srcBox->back - srcBox->front;
            }
            else {
                imageCopy.srcOffset.x = 0;
                imageCopy.srcOffset.y = 0;
                imageCopy.srcOffset.z = 0;
                imageCopy.extent.width = srcTexture->desc.width;
                imageCopy.extent.height = srcTexture->desc.height;
                imageCopy.extent.depth = srcTexture->desc.depth;
            }

            vkCmdCopyImage(vk, srcTexture->vk, toImageLayout(srcTexture->textureLayout), dstTexture->vk, toImageLayout(dstTexture->textureLayout), 1, &imageCopy);
        }
    }

    void VulkanCommandList::copyBuffer(const RenderBuffer *dstBuffer, const RenderBuffer *srcBuffer) {
        endActiveRenderPassFor(nullptr, nullptr, "buffer copy");

        assert(dstBuffer != nullptr);
        assert(srcBuffer != nullptr);
        
        const VulkanBuffer *interfaceDstBuffer = static_cast<const VulkanBuffer *>(dstBuffer);
        const VulkanBuffer *interfaceSrcBuffer = static_cast<const VulkanBuffer *>(srcBuffer);
        VkBufferCopy bufferCopy = {};
        bufferCopy.dstOffset = 0;
        bufferCopy.srcOffset = 0;
        bufferCopy.size = interfaceDstBuffer->desc.size;
        vkCmdCopyBuffer(vk, interfaceSrcBuffer->vk, interfaceDstBuffer->vk, 1, &bufferCopy);
    }

    void VulkanCommandList::copyTexture(const RenderTexture *dstTexture, const RenderTexture *srcTexture) {
        endActiveRenderPassFor(dstTexture, srcTexture, "copy");
        PLUME_TRACE("copy %p image %p from %p\n", (void *)(vk), (void *)(static_cast<const VulkanTexture *>(dstTexture)->vk), (void *)(static_cast<const VulkanTexture *>(srcTexture)->vk));

        assert(dstTexture != nullptr);
        assert(srcTexture != nullptr);

        thread_local std::vector<VkImageCopy> imageCopies;
        imageCopies.clear();

        const VulkanTexture *dst = static_cast<const VulkanTexture *>(dstTexture);
        const VulkanTexture *src = static_cast<const VulkanTexture *>(srcTexture);
        VkImageLayout srcLayout = toImageLayout(src->textureLayout);
        VkImageLayout dstLayout = toImageLayout(dst->textureLayout);
        VkImageCopy imageCopy = {};
        imageCopy.srcSubresource.aspectMask = toAspectFlags(src->desc.format, src->desc.flags);
        imageCopy.srcSubresource.baseArrayLayer = 0;
        imageCopy.srcSubresource.layerCount = 1;
        imageCopy.dstSubresource.aspectMask = toAspectFlags(dst->desc.format, dst->desc.flags);
        imageCopy.dstSubresource.baseArrayLayer = 0;
        imageCopy.dstSubresource.layerCount = 1;
        imageCopy.extent.width = uint32_t(dst->desc.width);
        imageCopy.extent.height = dst->desc.height;
        imageCopy.extent.depth = dst->desc.depth;

        assert(dst->desc.mipLevels > 0);
        assert(src->desc.mipLevels == dst->desc.mipLevels);

        for (uint32_t i = 0; i < dst->desc.mipLevels; i++) {
            imageCopy.srcSubresource.mipLevel = i;
            imageCopy.dstSubresource.mipLevel = i;
            imageCopies.emplace_back(imageCopy);
        }

        vkCmdCopyImage(vk, src->vk, srcLayout, dst->vk, dstLayout, uint32_t(imageCopies.size()), imageCopies.data());
    }

    void VulkanCommandList::resolveTexture(const RenderTexture *dstTexture, const RenderTexture *srcTexture) {
        resolveTextureRegion(dstTexture, 0, 0, srcTexture, nullptr, RenderResolveMode::AVERAGE);
    }

    void VulkanCommandList::resolveTextureRegion(const RenderTexture *dstTexture, uint32_t dstX, uint32_t dstY, const RenderTexture *srcTexture, const RenderRect *srcRect, RenderResolveMode resolveMode) {
        assert(dstTexture != nullptr);
        assert(srcTexture != nullptr);
        assert(resolveMode == RenderResolveMode::AVERAGE && "Vulkan only supports AVERAGE resolve mode.");

        thread_local std::vector<VkImageResolve> imageResolves;
        imageResolves.clear();

        const VulkanTexture *dst = static_cast<const VulkanTexture *>(dstTexture);
        const VulkanTexture *src = static_cast<const VulkanTexture *>(srcTexture);
        VkImageLayout srcLayout = toImageLayout(src->textureLayout);
        VkImageLayout dstLayout = toImageLayout(dst->textureLayout);
        VkImageResolve imageResolve = {};
        imageResolve.srcSubresource.aspectMask = toAspectFlags(src->desc.format, src->desc.flags);
        imageResolve.srcSubresource.baseArrayLayer = 0;
        imageResolve.srcSubresource.layerCount = 1;
        imageResolve.dstOffset.x = dstX;
        imageResolve.dstOffset.y = dstY;
        imageResolve.dstSubresource.aspectMask = toAspectFlags(dst->desc.format, dst->desc.flags);
        imageResolve.dstSubresource.baseArrayLayer = 0;
        imageResolve.dstSubresource.layerCount = 1;
        imageResolve.extent.depth = dst->desc.depth;

        if (srcRect != nullptr) {
            imageResolve.srcOffset.x = srcRect->left;
            imageResolve.srcOffset.y = srcRect->top;
            imageResolve.extent.width = (srcRect->right - srcRect->left);
            imageResolve.extent.height = (srcRect->bottom - srcRect->top);
        }
        else {
            imageResolve.extent.width = uint32_t(dst->desc.width);
            imageResolve.extent.height = dst->desc.height;
        }

        assert(dst->desc.mipLevels > 0);
        assert(src->desc.mipLevels == dst->desc.mipLevels);

        for (uint32_t i = 0; i < dst->desc.mipLevels; i++) {
            imageResolve.srcSubresource.mipLevel = i;
            imageResolve.dstSubresource.mipLevel = i;
            imageResolves.emplace_back(imageResolve);
        }

        vkCmdResolveImage(vk, src->vk, srcLayout, dst->vk, dstLayout, uint32_t(imageResolves.size()), imageResolves.data());
    }
    
    void VulkanCommandList::buildBottomLevelAS(const RenderAccelerationStructure *dstAccelerationStructure, RenderBufferReference scratchBuffer, const RenderBottomLevelASBuildInfo &buildInfo) {
        assert(dstAccelerationStructure != nullptr);
        assert(scratchBuffer.ref != nullptr);

        const VulkanAccelerationStructure *interfaceAccelerationStructure = static_cast<const VulkanAccelerationStructure *>(dstAccelerationStructure);
        assert(interfaceAccelerationStructure->type == RenderAccelerationStructureType::BOTTOM_LEVEL);

        const VulkanBuffer *interfaceScratchBuffer = static_cast<const VulkanBuffer *>(scratchBuffer.ref);
        assert((interfaceScratchBuffer->desc.flags & RenderBufferFlag::ACCELERATION_STRUCTURE_SCRATCH) && "Scratch buffer must be allowed.");

        VkBufferDeviceAddressInfo scratchAddressInfo = {};
        scratchAddressInfo.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
        scratchAddressInfo.buffer = interfaceScratchBuffer->vk;

        VkAccelerationStructureBuildGeometryInfoKHR buildGeometryInfo = {};
        buildGeometryInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
        buildGeometryInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        buildGeometryInfo.flags = toRTASBuildFlags(buildInfo.preferFastBuild, buildInfo.preferFastTrace);
        buildGeometryInfo.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        buildGeometryInfo.dstAccelerationStructure = interfaceAccelerationStructure->vk;
        buildGeometryInfo.scratchData.deviceAddress = vkGetBufferDeviceAddress(queue->device->vk, &scratchAddressInfo) + scratchBuffer.offset;
        buildGeometryInfo.pGeometries = reinterpret_cast<const VkAccelerationStructureGeometryKHR *>(buildInfo.buildData.data());
        buildGeometryInfo.geometryCount = buildInfo.meshCount;

        VkAccelerationStructureBuildRangeInfoKHR buildRangeInfo = {};
        buildRangeInfo.primitiveCount = buildInfo.primitiveCount;
        buildRangeInfo.primitiveOffset = 0;
        buildRangeInfo.firstVertex = 0;
        buildRangeInfo.transformOffset = 0;

        VkAccelerationStructureBuildRangeInfoKHR *buildRangeInfoPtr = &buildRangeInfo;
        vkCmdBuildAccelerationStructuresKHR(vk, 1, &buildGeometryInfo, &buildRangeInfoPtr);
    }

    void VulkanCommandList::buildTopLevelAS(const RenderAccelerationStructure *dstAccelerationStructure, RenderBufferReference scratchBuffer, RenderBufferReference instancesBuffer, const RenderTopLevelASBuildInfo &buildInfo) {
        assert(dstAccelerationStructure != nullptr);
        assert(scratchBuffer.ref != nullptr);
        assert(instancesBuffer.ref != nullptr);

        const VulkanAccelerationStructure *interfaceAccelerationStructure = static_cast<const VulkanAccelerationStructure *>(dstAccelerationStructure);
        assert(interfaceAccelerationStructure->type == RenderAccelerationStructureType::TOP_LEVEL);

        const VulkanBuffer *interfaceScratchBuffer = static_cast<const VulkanBuffer *>(scratchBuffer.ref);
        assert((interfaceScratchBuffer->desc.flags & RenderBufferFlag::ACCELERATION_STRUCTURE_SCRATCH) && "Scratch buffer must be allowed.");

        VkBufferDeviceAddressInfo scratchAddressInfo = {};
        scratchAddressInfo.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
        scratchAddressInfo.buffer = interfaceScratchBuffer->vk;

        const VulkanBuffer *interfaceInstancesBuffer = static_cast<const VulkanBuffer *>(instancesBuffer.ref);
        assert((interfaceInstancesBuffer->desc.flags & RenderBufferFlag::ACCELERATION_STRUCTURE_INPUT) && "Acceleration structure input must be allowed.");

        VkBufferDeviceAddressInfo instancesAddressInfo = {};
        instancesAddressInfo.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
        instancesAddressInfo.buffer = interfaceInstancesBuffer->vk;

        VkAccelerationStructureGeometryKHR topGeometry = {};
        topGeometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
        topGeometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;

        VkAccelerationStructureGeometryInstancesDataKHR &instancesData = topGeometry.geometry.instances;
        instancesData.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
        instancesData.data.deviceAddress = vkGetBufferDeviceAddress(queue->device->vk, &instancesAddressInfo) + instancesBuffer.offset;

        VkAccelerationStructureBuildGeometryInfoKHR buildGeometryInfo = {};
        buildGeometryInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
        buildGeometryInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
        buildGeometryInfo.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        buildGeometryInfo.dstAccelerationStructure = interfaceAccelerationStructure->vk;
        buildGeometryInfo.scratchData.deviceAddress = vkGetBufferDeviceAddress(queue->device->vk, &scratchAddressInfo) + scratchBuffer.offset;
        buildGeometryInfo.pGeometries = &topGeometry;
        buildGeometryInfo.geometryCount = 1;

        VkAccelerationStructureBuildRangeInfoKHR buildRangeInfo = {};
        buildRangeInfo.primitiveCount = buildInfo.instanceCount;
        buildRangeInfo.primitiveOffset = 0;
        buildRangeInfo.firstVertex = 0;
        buildRangeInfo.transformOffset = 0;

        VkAccelerationStructureBuildRangeInfoKHR *buildRangeInfoPtr = &buildRangeInfo;
        vkCmdBuildAccelerationStructuresKHR(vk, 1, &buildGeometryInfo, &buildRangeInfoPtr);
    }

    void VulkanCommandList::discardTexture(const RenderTexture* texture) {
        // Not required in Vulkan. mk9-lauta (2026-12-23): but the next pass on it need not read it (SetVulkanTilePasses).
        const VulkanTexture *image = static_cast<const VulkanTexture *>(texture);
        const bool inPass = (activeRenderPass != VK_NULL_HANDLE) && targetFramebuffer->contains(image);
        if (TilePasses.load(std::memory_order_relaxed) && !inPass && (std::find(discarded.begin(), discarded.end(), image) == discarded.end())) {
            discarded.push_back(image);
        }
    }

    void VulkanCommandList::resetQueryPool(const RenderQueryPool *queryPool, uint32_t queryFirstIndex, uint32_t queryCount) {
        assert(queryPool != nullptr);

        const VulkanQueryPool *interfaceQueryPool = static_cast<const VulkanQueryPool *>(queryPool);
        vkCmdResetQueryPool(vk, interfaceQueryPool->vk, queryFirstIndex, queryCount);
    }

    void VulkanCommandList::writeTimestamp(const RenderQueryPool *queryPool, uint32_t queryIndex) {
        assert(queryPool != nullptr);

        const VulkanQueryPool *interfaceQueryPool = static_cast<const VulkanQueryPool *>(queryPool);
        vkCmdWriteTimestamp(vk, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, interfaceQueryPool->vk, queryIndex);
    }

    // mk9-lauta (2026-12-25): whether a scissor leaves out part of the targets.
    bool VulkanCommandList::narrows(const VkRect2D &scissor) const {
        return (targetFramebuffer != nullptr) &&
            ((scissor.offset.x > 0) || (scissor.offset.y > 0) ||
             (int64_t(scissor.offset.x) + scissor.extent.width < targetFramebuffer->width) ||
             (int64_t(scissor.offset.y) + scissor.extent.height < targetFramebuffer->height));
    }

    // wholeArea: for a clear, which may be of any part of the targets.
    void VulkanCommandList::checkActiveRenderPass(bool wholeArea) {
        assert(targetFramebuffer != nullptr);

        if (wholeArea && narrowPass) {
            endActiveRenderPass("a clear");
        }

        if (activeRenderPass == VK_NULL_HANDLE) {
            VkRenderPassBeginInfo beginInfo = {};
            beginInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            beginInfo.renderPass = targetFramebuffer->renderPass;
            beginInfo.framebuffer = targetFramebuffer->vk;
            beginInfo.renderArea.extent.width = targetFramebuffer->width;
            beginInfo.renderArea.extent.height = targetFramebuffer->height;

            if (!discarded.empty()) {
                clearDiscarded();
            }

            VkClearValue clearValues[std::size(pendingClearColors) + 1];
            const uint32_t clears = pendingClears;
            if (clears != 0) {
                const VulkanFramebuffer::ClearingPass clearing = targetFramebuffer->passThatClears(clears);
                const uint32_t colorCount = uint32_t(targetFramebuffer->colorAttachments.size());
                std::copy_n(pendingClearColors, colorCount, clearValues);
                clearValues[colorCount] = pendingClearDepth;
                if (clearing.framebuffer != VK_NULL_HANDLE) {
                    beginInfo.renderPass = clearing.renderPass;
                    beginInfo.framebuffer = clearing.framebuffer;
                }
                beginInfo.pClearValues = clearValues;
                beginInfo.clearValueCount = colorCount + ((targetFramebuffer->depthAttachment != nullptr) ? 1 : 0);
                pendingClears = 0;
            }

            // mk9-lauta (2026-12-25): SetVulkanScissorPasses: what the pass begins with is the targets' in the area it
            // draws on, so what it clears needs them whole.
            if ((clears == 0) && !wholeArea && scissorBound && ScissorPasses.load(std::memory_order_relaxed) && narrows(boundScissor)) {
                constexpr int32_t tile = 16;
                const int32_t width = int32_t(targetFramebuffer->width), height = int32_t(targetFramebuffer->height);
                const int32_t left = std::max(boundScissor.offset.x, 0) / tile * tile;
                const int32_t top = std::max(boundScissor.offset.y, 0) / tile * tile;
                const int64_t right = (int64_t(boundScissor.offset.x) + boundScissor.extent.width + tile - 1) / tile * tile;
                const int64_t bottom = (int64_t(boundScissor.offset.y) + boundScissor.extent.height + tile - 1) / tile * tile;
                if ((left < std::min<int64_t>(right, width)) && (top < std::min<int64_t>(bottom, height))) {
                    beginInfo.renderArea.offset = { left, top };
                    beginInfo.renderArea.extent = { uint32_t(std::min<int64_t>(right, width) - left), uint32_t(std::min<int64_t>(bottom, height) - top) };
                    narrowPass = true;
                }
            }

            vkCmdBeginRenderPass(vk, &beginInfo, VkSubpassContents::VK_SUBPASS_CONTENTS_INLINE);
            activeRenderPass = targetFramebuffer->renderPass;
            passDraws = 0;
            // mk9-lauta (2026-12-25): the viewport and the scissor again, in the pass itself: they are set before the
            // first draw opens it, and on some of Arm's GPUs a pass kept an older one's (another game's port: the
            // picture cut at a corner).
            if (TilePasses.load(std::memory_order_relaxed)) {
                if (viewportBound) {
                    vkCmdSetViewport(vk, 0, 1, &boundViewport);
                }

                if (scissorBound) {
                    vkCmdSetScissor(vk, 0, 1, &boundScissor);
                }
            }
            if (TracePasses) {
                PLUME_TRACE("pass %p %ux%u", (void *)(vk), targetFramebuffer->width, targetFramebuffer->height);
                for (const VulkanTexture *color : targetFramebuffer->colorAttachments) {
                    PLUME_TRACE(" colour %p %d", (void *)(color->vk), int(color->desc.format));
                }
                if (targetFramebuffer->depthAttachment != nullptr) {
                    PLUME_TRACE(" depth%s %p %d", targetFramebuffer->depthAttachmentReadOnly ? "-read" : "", (void *)(targetFramebuffer->depthAttachment->vk), int(targetFramebuffer->depthAttachment->desc.format));
                }
                PLUME_TRACE("\n");
                for (uint32_t i = 0; i < targetFramebuffer->colorAttachments.size(); i++) {
                    if (clears & (1u << i)) {
                        PLUME_TRACE("clear %p colour %u after 0 draws: 0,0 %ux%u as it begins\n", (void *)(vk), i, targetFramebuffer->width, targetFramebuffer->height);
                    }
                }
                if ((clears >> VulkanFramebuffer::ClearDepthBit) != 0) {
                    PLUME_TRACE("clear %p depth %u after 0 draws: 0,0 %ux%u as it begins\n", (void *)(vk), (clears >> VulkanFramebuffer::ClearDepthBit) << 1, targetFramebuffer->width, targetFramebuffer->height);
                }
            }
        }
    }

    // mk9-lauta (2026-12-23): whether a clear waits for the pass it is the start of: no draw came before it, and it takes
    // the whole images.
    bool VulkanCommandList::clearLater(const RenderRect *clearRects, uint32_t clearRectsCount) const {
        if ((activeRenderPass != VK_NULL_HANDLE) || !TilePasses.load(std::memory_order_relaxed) || (clearRectsCount > 1)) {
            return false;
        }

        return (clearRectsCount == 0) || ((clearRects[0].left <= 0) && (clearRects[0].top <= 0) && (clearRects[0].right >= int32_t(targetFramebuffer->width)) && (clearRects[0].bottom >= int32_t(targetFramebuffer->height)));
    }

    // Whether discardTexture was given the image, which is then forgotten.
    bool VulkanCommandList::takeDiscarded(const VulkanTexture *image) {
        const auto found = std::find(discarded.begin(), discarded.end(), image);
        if (found == discarded.end()) {
            return false;
        }

        discarded.erase(found);
        return true;
    }

    // The images of the pass about to begin whose contents nothing needs are cleared to zeros, which costs such a GPU no
    // more than leaving in them what its tiles held, and shows nothing of it if a draw leaves a pixel out.
    void VulkanCommandList::clearDiscarded() {
        for (uint32_t i = 0; i < std::min(targetFramebuffer->colorAttachments.size(), std::size(pendingClearColors)); i++) {
            if (takeDiscarded(targetFramebuffer->colorAttachments[i]) && !(pendingClears & (1u << i))) {
                pendingClearColors[i] = {};
                pendingClears |= 1u << i;
            }
        }

        if ((targetFramebuffer->depthAttachment != nullptr) && !targetFramebuffer->depthAttachmentReadOnly && takeDiscarded(targetFramebuffer->depthAttachment)) {
            if (!(pendingClears & (1u << VulkanFramebuffer::ClearDepthBit))) {
                pendingClearDepth.depthStencil.depth = 0.0f;
                pendingClears |= 1u << VulkanFramebuffer::ClearDepthBit;
            }

            if (!(pendingClears & (1u << VulkanFramebuffer::ClearStencilBit))) {
                pendingClearDepth.depthStencil.stencil = 0;
                pendingClears |= 1u << VulkanFramebuffer::ClearStencilBit;
            }
        }
    }

    // Before a copy between these images (null: buffers): clears still to come wait for their pass unless they are of
    // one of them.
    void VulkanCommandList::endActiveRenderPassFor(const RenderTexture *first, const RenderTexture *second, const char *why) {
        if ((activeRenderPass == VK_NULL_HANDLE) && (pendingClears != 0)) {
            const VulkanTexture *images[] = { static_cast<const VulkanTexture *>(first), static_cast<const VulkanTexture *>(second) };
            if (std::none_of(std::begin(images), std::end(images), [this](const VulkanTexture *image) { return (image != nullptr) && targetFramebuffer->contains(image); })) {
                return;
            }
        }

        endActiveRenderPass(why);
    }

    void VulkanCommandList::endActiveRenderPass(const char *why) {
        if ((activeRenderPass == VK_NULL_HANDLE) && (pendingClears != 0)) {
            checkActiveRenderPass();  // the clears alone
        }

        if (activeRenderPass != VK_NULL_HANDLE) {
            PLUME_TRACE("done %p %u draws, the first of %u: %s\n", (void *)(vk), passDraws, passDraws ? tracedFirst : 0, why);
            vkCmdEndRenderPass(vk);
            activeRenderPass = VK_NULL_HANDLE;
            narrowPass = false;
            passBreaks++;
            passDraws = 0;
        }
    }

    void VulkanCommandList::setGraphicsDescriptorSetDynamic(RenderDescriptorSet *descriptorSet, uint32_t setIndex, const uint32_t *dynamicOffsets, uint32_t dynamicOffsetsCount) {
        assert(activeGraphicsPipelineLayout != nullptr);
        assert(descriptorSet != nullptr);
        assert(setIndex < activeGraphicsPipelineLayout->descriptorSetLayouts.size());

        const VulkanDescriptorSet *interfaceSet = static_cast<const VulkanDescriptorSet *>(descriptorSet);
        vkCmdBindDescriptorSets(vk, VK_PIPELINE_BIND_POINT_GRAPHICS, activeGraphicsPipelineLayout->vk, setIndex, 1, &interfaceSet->vk, dynamicOffsetsCount, dynamicOffsets);
#if defined(__APPLE__)
        if (setIndex == 0)
            noteGraphicsSet0(activeGraphicsPipelineLayout->vk, interfaceSet->vk, dynamicOffsets, dynamicOffsetsCount);
#endif
    }

    void VulkanCommandList::setDescriptorSet(VkPipelineBindPoint bindPoint, const VulkanPipelineLayout *pipelineLayout, const RenderDescriptorSet *descriptorSet, uint32_t setIndex) {
        assert(pipelineLayout != nullptr);
        assert(descriptorSet != nullptr);
        assert(setIndex < pipelineLayout->descriptorSetLayouts.size());

        const VulkanDescriptorSet *interfaceSet = static_cast<const VulkanDescriptorSet *>(descriptorSet);
        vkCmdBindDescriptorSets(vk, bindPoint, pipelineLayout->vk, setIndex, 1, &interfaceSet->vk, 0, nullptr);
#if defined(__APPLE__)
        if ((bindPoint == VK_PIPELINE_BIND_POINT_GRAPHICS) && (setIndex == 0))
            noteGraphicsSet0(pipelineLayout->vk, interfaceSet->vk, nullptr, 0);
#endif
    }

#if defined(__APPLE__)
    void VulkanCommandList::noteGraphicsSet0(VkPipelineLayout layout, VkDescriptorSet set, const uint32_t *offsets, uint32_t count) {
        graphicsSet0Layout = layout;
        graphicsSet0 = set;
        graphicsSet0OffsetCount = std::min(count, uint32_t(std::size(graphicsSet0Offsets)));
        for (uint32_t i = 0; i < graphicsSet0OffsetCount; i++) {
            graphicsSet0Offsets[i] = offsets[i];
        }
    }

    void VulkanCommandList::rebindAfterClear() {
        if (graphicsSet0 != VK_NULL_HANDLE) {
            vkCmdBindDescriptorSets(vk, VK_PIPELINE_BIND_POINT_GRAPHICS, graphicsSet0Layout, 0, 1, &graphicsSet0, graphicsSet0OffsetCount, graphicsSet0Offsets);
        }
    }
#endif

    // VulkanCommandFence

    VulkanCommandFence::VulkanCommandFence(VulkanDevice *device) {
        assert(device != nullptr);

        this->device = device;

        VkFenceCreateInfo fenceInfo = {};
        fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;

        VkResult res = vkCreateFence(device->vk, &fenceInfo, nullptr, &vk);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreateFence failed with error code 0x%X.\n", res);
            return;
        }
    }

    VulkanCommandFence::~VulkanCommandFence() {
        if (vk != VK_NULL_HANDLE) {
            vkDestroyFence(device->vk, vk, nullptr);
        }
    }

    // VulkanCommandSemaphore

    VulkanCommandSemaphore::VulkanCommandSemaphore(VulkanDevice *device) {
        assert(device != nullptr);

        this->device = device;

        VkSemaphoreCreateInfo semaphoreInfo = {};
        semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

        VkResult res = vkCreateSemaphore(device->vk, &semaphoreInfo, nullptr, &vk);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreateSemaphore failed with error code 0x%X.\n", res);
            return;
        }
    }

    VulkanCommandSemaphore::~VulkanCommandSemaphore() {
        if (vk != VK_NULL_HANDLE) {
            vkDestroySemaphore(device->vk, vk, nullptr);
        }
    }

    // VulkanCommandQueue

    VulkanCommandQueue::VulkanCommandQueue(VulkanDevice *device, RenderCommandListType type) {
        assert(device != nullptr);
        assert(type != RenderCommandListType::UNKNOWN);

        this->device = device;
        this->type = type;

        familyIndex = device->queueFamilyIndices[toFamilyIndex(type)];
        device->queueFamilies[familyIndex].add(this);
    }

    VulkanCommandQueue::~VulkanCommandQueue() {
        device->queueFamilies[familyIndex].remove(this);
    }

    std::unique_ptr<RenderCommandList> VulkanCommandQueue::createCommandList() {
        return std::make_unique<VulkanCommandList>(this);
    }

    std::unique_ptr<RenderSwapChain> VulkanCommandQueue::createSwapChain(const RenderSwapChainDesc &desc) {
        return std::make_unique<VulkanSwapChain>(this, desc);
    }

    void VulkanCommandQueue::executeCommandLists(const RenderCommandList **commandLists, uint32_t commandListCount, RenderCommandSemaphore **waitSemaphores, uint32_t waitSemaphoreCount, RenderCommandSemaphore **signalSemaphores, uint32_t signalSemaphoreCount, RenderCommandFence *signalFence) {
        assert(commandLists != nullptr);
        assert(commandListCount > 0);

        thread_local std::vector<VkSemaphore> waitSemaphoreVector;
        thread_local std::vector<VkSemaphore> signalSemaphoreVector;
        thread_local std::vector<VkCommandBuffer> commandBuffers;
        waitSemaphoreVector.clear();
        signalSemaphoreVector.clear();
        commandBuffers.clear();

        for (uint32_t i = 0; i < waitSemaphoreCount; i++) {
            VulkanCommandSemaphore *interfaceSemaphore = static_cast<VulkanCommandSemaphore *>(waitSemaphores[i]);
            waitSemaphoreVector.emplace_back(interfaceSemaphore->vk);
        }

        for (uint32_t i = 0; i < signalSemaphoreCount; i++) {
            VulkanCommandSemaphore *interfaceSemaphore = static_cast<VulkanCommandSemaphore *>(signalSemaphores[i]);
            signalSemaphoreVector.emplace_back(interfaceSemaphore->vk);
        }

        for (uint32_t i = 0; i < commandListCount; i++) {
            assert(commandLists[i] != nullptr);

            const VulkanCommandList *interfaceCommandList = static_cast<const VulkanCommandList *>(commandLists[i]);
            commandBuffers.emplace_back(interfaceCommandList->vk);
        }

        VkSubmitInfo submitInfo = {};
        submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submitInfo.pCommandBuffers = commandBuffers.data();
        submitInfo.commandBufferCount = uint32_t(commandBuffers.size());

        const VkPipelineStageFlags waitStages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        if (!waitSemaphoreVector.empty()) {
            submitInfo.pWaitSemaphores = waitSemaphoreVector.data();
            submitInfo.waitSemaphoreCount = uint32_t(waitSemaphoreVector.size());
            submitInfo.pWaitDstStageMask = &waitStages;
        }

        if (!signalSemaphoreVector.empty()) {
            submitInfo.pSignalSemaphores = signalSemaphoreVector.data();
            submitInfo.signalSemaphoreCount = uint32_t(signalSemaphoreVector.size());
        }

        VkFence submitFence = VK_NULL_HANDLE;
        if (signalFence != nullptr) {
            VulkanCommandFence *interfaceFence = static_cast<VulkanCommandFence *>(signalFence);
            submitFence = interfaceFence->vk;
        }

        VkResult res;
        {
            const std::scoped_lock queueLock(*queue->mutex);
            res = vkQueueSubmit(queue->vk, 1, &submitInfo, submitFence);
        }

        if (res != VK_SUCCESS) {
#       if defined(__SWITCH__)
            ReportSwitchDeviceLost(res, "vkQueueSubmit");
#       endif
            fprintf(stderr, "vkQueueSubmit failed with error code 0x%X.\n", res);
            return;
        }
    }
    
    void VulkanCommandQueue::waitForCommandFence(RenderCommandFence *fence) {
        assert(fence != nullptr);

        VulkanCommandFence *interfaceFence = static_cast<VulkanCommandFence *>(fence);
        VkResult res = vkWaitForFences(device->vk, 1, &interfaceFence->vk, VK_TRUE, UINT64_MAX);
        if (res != VK_SUCCESS) {
#       if defined(__SWITCH__)
            ReportSwitchDeviceLost(res, "vkWaitForFences");
#       endif
            fprintf(stderr, "vkWaitForFences failed with error code 0x%X.\n", res);
            return;
        }

        vkResetFences(device->vk, 1, &interfaceFence->vk);
    }

    // VulkanPool

    VulkanPool::VulkanPool(VulkanDevice *device, const RenderPoolDesc &desc) {
        assert(device != nullptr);

        this->device = device;

        VmaAllocationCreateInfo memoryInfo = {};
        switch (desc.heapType) {
        case RenderHeapType::DEFAULT:
            memoryInfo.preferredFlags |= VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
            break;
        case RenderHeapType::UPLOAD:
            memoryInfo.flags |= VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
            break;
        case RenderHeapType::READBACK:
            memoryInfo.flags |= VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;
            break;
        default:
            assert(false && "Unknown heap type.");
            break;
        }

        uint32_t memoryTypeIndex = 0;
        VkResult res = vmaFindMemoryTypeIndex(device->allocator, UINT32_MAX, &memoryInfo, &memoryTypeIndex);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vmaFindMemoryTypeIndex failed with error code 0x%X.\n", res);
            return;
        }

        VmaPoolCreateInfo createInfo = {};
        createInfo.memoryTypeIndex = memoryTypeIndex;
        createInfo.minBlockCount = desc.minBlockCount;
        createInfo.maxBlockCount = desc.maxBlockCount;
        createInfo.flags |= desc.useLinearAlgorithm ? VMA_POOL_CREATE_LINEAR_ALGORITHM_BIT : 0;

        res = vmaCreatePool(device->allocator, &createInfo, &vk);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vmaCreatePool failed with error code 0x%X.\n", res);
            return;
        }
    }

    VulkanPool::~VulkanPool() {
        if (vk != VK_NULL_HANDLE) {
            vmaDestroyPool(device->allocator, vk);
        }
    }

    std::unique_ptr<RenderBuffer> VulkanPool::createBuffer(const RenderBufferDesc &desc) {
        return std::make_unique<VulkanBuffer>(device, this, desc);
    }

    std::unique_ptr<RenderTexture> VulkanPool::createTexture(const RenderTextureDesc &desc) {
        return std::make_unique<VulkanTexture>(device, this, desc);
    }
    
    // VulkanQueueFamily

    void VulkanQueueFamily::add(VulkanCommandQueue *virtualQueue) {
        assert(virtualQueue != nullptr);

        // Insert virtual queue into the queue with the least amount of virtual queues.
        uint32_t queueIndex = 0;
        uint32_t lowestCount = UINT_MAX;
        for (uint32_t i = 0; i < queues.size(); i++) {
            uint32_t virtualQueueCount = uint32_t(queues[i].virtualQueues.size());
            if (virtualQueueCount < lowestCount) {
                queueIndex = i;
                lowestCount = virtualQueueCount;
            }
        }

        if (queues[queueIndex].mutex == nullptr) {
            queues[queueIndex].mutex = std::make_unique<std::mutex>();
        }

        virtualQueue->queue = &queues[queueIndex];
        virtualQueue->queueIndex = queueIndex;
        queues[queueIndex].virtualQueues.insert(virtualQueue);
    }

    void VulkanQueueFamily::remove(VulkanCommandQueue *virtualQueue) {
        assert(virtualQueue != nullptr);

        queues[virtualQueue->queueIndex].virtualQueues.erase(virtualQueue);
    }

    // VulkanDevice
    
    VulkanDevice::VulkanDevice(VulkanInterface *renderInterface, const std::string &preferredDeviceName) {
        assert(renderInterface != nullptr);

        this->renderInterface = renderInterface;

        uint32_t deviceCount = 0;
        vkEnumeratePhysicalDevices(renderInterface->instance, &deviceCount, nullptr);
        if (deviceCount == 0) {
            fprintf(stderr, "Unable to find devices that support Vulkan.\n");
            return;
        }
        
        std::vector<VkPhysicalDevice> physicalDevices(deviceCount);
        vkEnumeratePhysicalDevices(renderInterface->instance, &deviceCount, physicalDevices.data());

        uint32_t currentDeviceTypeScore = 0;
        uint32_t deviceTypeScoreTable[] = {
            0,  // VK_PHYSICAL_DEVICE_TYPE_OTHER
            3,  // VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU
            4,  // VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU
            2,  // VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU
            1   // VK_PHYSICAL_DEVICE_TYPE_CPU
        };

        for (uint32_t i = 0; i < deviceCount; i++) {
            VkPhysicalDeviceProperties deviceProperties;
            vkGetPhysicalDeviceProperties(physicalDevices[i], &deviceProperties);

            uint32_t deviceTypeIndex = deviceProperties.deviceType;
            if (deviceTypeIndex > 4) {
                continue;
            }

            std::string deviceName(deviceProperties.deviceName);
            uint32_t deviceTypeScore = deviceTypeScoreTable[deviceTypeIndex];
            bool preferDeviceTypeScore = (deviceTypeScore > currentDeviceTypeScore);
            bool preferUserChoice = preferredDeviceName == deviceName;
            bool preferOption = preferDeviceTypeScore || preferUserChoice;
            if (preferOption) {
                physicalDevice = physicalDevices[i];
                description.name = deviceName;
                description.type = toDeviceType(deviceProperties.deviceType);
                description.driverVersion = deviceProperties.driverVersion;
                description.vendor = RenderDeviceVendor(deviceProperties.vendorID);
                description.apiVersion = deviceProperties.apiVersion;
                currentDeviceTypeScore = deviceTypeScore;

                if (preferUserChoice) {
                    break;
                }
            }
        }

        if (physicalDevice == VK_NULL_HANDLE) {
            fprintf(stderr, "Unable to find a device with the required features.\n");
            return;
        }

        PickDepthFormat(physicalDevice);  // mk9-lauta

        // Check for extensions.
        uint32_t extensionCount;
        vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &extensionCount, nullptr);

        std::vector<VkExtensionProperties> availableExtensions(extensionCount);
        vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &extensionCount, availableExtensions.data());

        std::unordered_set<std::string> missingRequiredExtensions = RequiredDeviceExtensions;
        std::unordered_set<std::string> supportedOptionalExtensions;
#   if DLSS_ENABLED
        const std::unordered_set<std::string> dlssExtensions = DLSS::getRequiredDeviceExtensionsVulkan(this);
#   endif
        for (uint32_t i = 0; i < extensionCount; i++) {
            const std::string extensionName(availableExtensions[i].extensionName);
            missingRequiredExtensions.erase(extensionName);

            if (OptionalDeviceExtensions.find(extensionName) != OptionalDeviceExtensions.end()) {
                supportedOptionalExtensions.insert(extensionName);
            }
#       if DLSS_ENABLED
            else if (dlssExtensions.find(extensionName) != dlssExtensions.end()) {
                supportedOptionalExtensions.insert(extensionName);
            }
#       endif
        }
        
        if (!missingRequiredExtensions.empty()) {
            for (const std::string &extension : missingRequiredExtensions) {
                fprintf(stderr, "Missing required extension: %s.\n", extension.c_str());
            }

            fprintf(stderr, "Unable to create device. Required extensions are missing.\n");
            return;
        }

        // mk9-lauta (2026-12-25): see SetVulkanSlimDevice.
        const bool slim = SlimDevice.load(std::memory_order_relaxed), addressesWanted = !slim || SlimDeviceAddresses.load(std::memory_order_relaxed);
        if (slim) {
            for (const char *unused : { VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME, VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME, VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME,
                     VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME, VK_EXT_ROBUSTNESS_2_EXTENSION_NAME }) {
                supportedOptionalExtensions.erase(unused);
            }
        }

        if (!addressesWanted) {
            supportedOptionalExtensions.erase(VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME);
        }

        // Store properties.
        vkGetPhysicalDeviceProperties(physicalDevice, &physicalDeviceProperties);

        // Check for supported features.
        void *featuresChain = nullptr;
        VkPhysicalDeviceDescriptorIndexingFeatures indexingFeatures = {};
        // mk9-lauta (2026-12-22): or Vulkan 1.2, where it is core and a driver need not list the extension (the Android
        // emulator's does not). The instance asks for 1.2 (VulkanInterface).
        const bool vulkan12Device = VK_API_VERSION_MAJOR(physicalDeviceProperties.apiVersion) > 1 || VK_API_VERSION_MINOR(physicalDeviceProperties.apiVersion) >= 2;
        const bool descriptorIndexingFound = vulkan12Device || supportedOptionalExtensions.find(VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME) != supportedOptionalExtensions.end();
        if (descriptorIndexingFound) {
            indexingFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES;
            featuresChain = &indexingFeatures;
        }

        VkPhysicalDeviceScalarBlockLayoutFeatures layoutFeatures = {};
        const bool scalarBlockLayoutFound = supportedOptionalExtensions.find(VK_EXT_SCALAR_BLOCK_LAYOUT_EXTENSION_NAME) != supportedOptionalExtensions.end();
        if (scalarBlockLayoutFound) {
            layoutFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SCALAR_BLOCK_LAYOUT_FEATURES;
            layoutFeatures.pNext = featuresChain;
            featuresChain = &layoutFeatures;
        }

#if defined(__SWITCH__)
        VkPhysicalDeviceTimelineSemaphoreFeatures timelineFeatures = {};
        if (SwitchFrameGenerationPrepared) {
            timelineFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES;
            timelineFeatures.pNext = featuresChain;
            featuresChain = &timelineFeatures;
        }
#endif

        VkPhysicalDevicePresentIdFeaturesKHR presentIdFeatures = {};
        VkPhysicalDevicePresentWaitFeaturesKHR presentWaitFeatures = {};
        const bool presentWaitFound = supportedOptionalExtensions.find(VK_KHR_PRESENT_ID_EXTENSION_NAME) != supportedOptionalExtensions.end() && supportedOptionalExtensions.find(VK_KHR_PRESENT_WAIT_EXTENSION_NAME) != supportedOptionalExtensions.end();
        if (presentWaitFound) {
            presentIdFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR;
            presentIdFeatures.pNext = featuresChain;
            featuresChain = &presentIdFeatures;

            presentWaitFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_FEATURES_KHR;
            presentWaitFeatures.pNext = featuresChain;
            featuresChain = &presentWaitFeatures;
        }

        VkPhysicalDeviceRobustness2FeaturesEXT robustnessFeatures = {};
        const bool robustnessFound = supportedOptionalExtensions.find(VK_EXT_ROBUSTNESS_2_EXTENSION_NAME) != supportedOptionalExtensions.end();
        if (robustnessFound) {
            robustnessFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT;
            robustnessFeatures.pNext = featuresChain;
            featuresChain = &robustnessFeatures;
        }

        VkPhysicalDeviceBufferDeviceAddressFeatures bufferDeviceAddressFeatures = {};
        // mk9-lauta (2026-12-23): Vulkan 1.2 has them of its own, whether or not the driver lists the extension
        const bool bufferDeviceAddressFound = (vulkan12Device && addressesWanted) || supportedOptionalExtensions.find(VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME) != supportedOptionalExtensions.end();
        if (bufferDeviceAddressFound) {
            bufferDeviceAddressFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES;
            bufferDeviceAddressFeatures.pNext = featuresChain;
            featuresChain = &bufferDeviceAddressFeatures;
        }

        VkPhysicalDevicePortabilitySubsetFeaturesKHR portabilityFeatures = {};
        const bool portabilityFound = supportedOptionalExtensions.find(VK_KHR_PORTABILITY_SUBSET_EXTENSION_NAME) != supportedOptionalExtensions.end();
        if (portabilityFound) {
            portabilityFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PORTABILITY_SUBSET_FEATURES_KHR;
            portabilityFeatures.pNext = featuresChain;
            featuresChain = &portabilityFeatures;
        }

        VkPhysicalDeviceRayTracingPipelineFeaturesKHR rayTracingPipelineFeatures = {};
        VkPhysicalDeviceAccelerationStructureFeaturesKHR accelerationStructureFeatures = {};
        const bool rayTracingFound = (supportedOptionalExtensions.find(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME) != supportedOptionalExtensions.end()) && (supportedOptionalExtensions.find(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) != supportedOptionalExtensions.end());
        if (rayTracingFound) {
            rayTracingPipelineFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR;
            rayTracingPipelineFeatures.pNext = featuresChain;
            featuresChain = &rayTracingPipelineFeatures;

            accelerationStructureFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
            accelerationStructureFeatures.pNext = featuresChain;
            featuresChain = &accelerationStructureFeatures;
        }

        // banjo-nx: VK_EXT_pipeline_robustness's feature, queried with the others and enabled below if present.
        VkPhysicalDevicePipelineRobustnessFeaturesEXT pipelineRobustnessFeatures = {};
        const bool pipelineRobustnessFound = supportedOptionalExtensions.find(VK_EXT_PIPELINE_ROBUSTNESS_EXTENSION_NAME) != supportedOptionalExtensions.end();
        if (pipelineRobustnessFound) {
            pipelineRobustnessFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_ROBUSTNESS_FEATURES_EXT;
            pipelineRobustnessFeatures.pNext = featuresChain;
            featuresChain = &pipelineRobustnessFeatures;
        }

        VkPhysicalDeviceFeatures2 deviceFeatures = {};
        deviceFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        deviceFeatures.pNext = featuresChain;
        vkGetPhysicalDeviceFeatures2(physicalDevice, &deviceFeatures);
        removeTestFeatures(deviceFeatures.features);

        // Check for properties.
        if (rayTracingFound) {
            rtPipelineProperties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR;

            VkPhysicalDeviceProperties2 deviceProperties2 = {};
            deviceProperties2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
            deviceProperties2.pNext = &rtPipelineProperties;
            vkGetPhysicalDeviceProperties2(physicalDevice, &deviceProperties2);
        }

        const bool sampleLocationsFound = supportedOptionalExtensions.find(VK_EXT_SAMPLE_LOCATIONS_EXTENSION_NAME) != supportedOptionalExtensions.end();
        if (sampleLocationsFound) {
            sampleLocationProperties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLE_LOCATIONS_PROPERTIES_EXT;

            VkPhysicalDeviceProperties2 deviceProperties2 = {};
            deviceProperties2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
            deviceProperties2.pNext = &sampleLocationProperties;
            vkGetPhysicalDeviceProperties2(physicalDevice, &deviceProperties2);
        }

        // Build the device creation chain.
        void *createDeviceChain = nullptr;
        const bool rayTracingSupported = rayTracingPipelineFeatures.rayTracingPipeline && accelerationStructureFeatures.accelerationStructure;
        if (rayTracingSupported) {
            rayTracingPipelineFeatures.pNext = createDeviceChain;
            createDeviceChain = &rayTracingPipelineFeatures;

            accelerationStructureFeatures.pNext = createDeviceChain;
            createDeviceChain = &accelerationStructureFeatures;
        }

        // mk9-lauta (2026-12-22): and descriptors written after a set is bound, which every boundless set is made with.
        const bool descriptorIndexingSupported = indexingFeatures.descriptorBindingPartiallyBound && indexingFeatures.descriptorBindingVariableDescriptorCount && indexingFeatures.runtimeDescriptorArray &&
            indexingFeatures.descriptorBindingSampledImageUpdateAfterBind;
        if (descriptorIndexingSupported) {
            indexingFeatures.pNext = createDeviceChain;
            createDeviceChain = &indexingFeatures;
        }

        const bool scalarBlockLayoutSupported = layoutFeatures.scalarBlockLayout;
        if (scalarBlockLayoutSupported) {
            layoutFeatures.pNext = createDeviceChain;
            createDeviceChain = &layoutFeatures;
        }

        const bool presentWaitSupported = presentIdFeatures.presentId && presentWaitFeatures.presentWait;
        if (presentWaitSupported) {
            presentIdFeatures.pNext = createDeviceChain;
            createDeviceChain = &presentIdFeatures;

            presentWaitFeatures.pNext = createDeviceChain;
            createDeviceChain = &presentWaitFeatures;
        }

        depthClampSupported = deviceFeatures.features.depthClamp;
        samplerAnisotropySupported = deviceFeatures.features.samplerAnisotropy;
        nullDescriptorSupported = robustnessFeatures.nullDescriptor;
        if (nullDescriptorSupported) {
            robustnessFeatures.pNext = createDeviceChain;
            createDeviceChain = &robustnessFeatures;
        }

        // banjo-nx: the extension is enabled with the optional ones; its feature has to be asked for too.
        pipelineRobustness = pipelineRobustnessFound && pipelineRobustnessFeatures.pipelineRobustness;
        astcDecodeModeSupported = supportedOptionalExtensions.find(VK_EXT_ASTC_DECODE_MODE_EXTENSION_NAME) != supportedOptionalExtensions.end();
        if (pipelineRobustness) {
            pipelineRobustnessFeatures.pNext = createDeviceChain;
            createDeviceChain = &pipelineRobustnessFeatures;
        }

        const bool bufferDeviceAddressSupported = bufferDeviceAddressFeatures.bufferDeviceAddress;
        if (bufferDeviceAddressSupported) {
            bufferDeviceAddressFeatures.pNext = createDeviceChain;
            createDeviceChain = &bufferDeviceAddressFeatures;
        }
        
        if (portabilityFound) {
            portabilityFeatures.pNext = createDeviceChain;
            createDeviceChain = &portabilityFeatures;
        }

#if defined(__SWITCH__)
        frameGenerationCapable = SwitchFrameGenerationPrepared && timelineFeatures.timelineSemaphore;
        if (frameGenerationCapable) {
            timelineFeatures.pNext = createDeviceChain;
            timelineFeatures.timelineSemaphore = VK_TRUE;
            createDeviceChain = &timelineFeatures;
        }
        else if (SwitchFrameGenerationPrepared) {
            fprintf(stderr, "LSFG-VK disabled: timeline semaphores are unavailable.\n");
        }
#endif

        // Retrieve the information for the queue families.
        uint32_t queueFamilyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &queueFamilyCount, nullptr);

        std::vector<VkQueueFamilyProperties> queueFamilyProperties(queueFamilyCount);
        std::vector<bool> queueFamilyUsed(queueFamilyCount, false);
        vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &queueFamilyCount, queueFamilyProperties.data());

        auto pickFamilyQueue = [&](RenderCommandListType type, VkQueueFlags flags) {
            uint32_t familyIndex = 0;
            uint32_t familySetBits = sizeof(uint32_t) * 8;
            uint32_t familyQueueCount = 0;
            bool familyUsed = false;
            for (uint32_t i = 0; i < queueFamilyCount; i++) {
                const VkQueueFamilyProperties &props = queueFamilyProperties[i];

                // The family queue flags must contain all the flags required by the command list type.
                if ((props.queueFlags & flags) != flags) {
                    continue;
                }

                // Prefer picking the queues with the least amount of bits set that match the mask we're looking for.
                // If the queue families have matching capabilities but one is already used, prefer the unused one.
                uint32_t setBits = numberOfSetBits(props.queueFlags);
                bool used = queueFamilyUsed[i];
                if ((setBits < familySetBits) || ((setBits == familySetBits) && ((props.queueCount > familyQueueCount) || (familyUsed && !used)))) {
                    familyIndex = i;
                    familySetBits = setBits;
                    familyQueueCount = props.queueCount;
                    familyUsed = used;
                }
            }

            queueFamilyIndices[toFamilyIndex(type)] = familyIndex;
            queueFamilyUsed[familyIndex] = true;
        };

        // Pick the family queues for each type of command list.
        pickFamilyQueue(RenderCommandListType::DIRECT, VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT);
        pickFamilyQueue(RenderCommandListType::COMPUTE, VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT);
        pickFamilyQueue(RenderCommandListType::COPY, VK_QUEUE_TRANSFER_BIT);

        // Create the struct to store the virtual queues.
        queueFamilies.resize(queueFamilyCount);

        // Create the logical device with the desired family queues.
        std::vector<VkDeviceQueueCreateInfo> queueCreateInfos;
        std::vector<float> queuePriorities(MaxQueuesPerFamilyCount, 1.0f);
        queueCreateInfos.reserve(queueFamilyCount);
        for (uint32_t i = 0; i < queueFamilyCount; i++) {
            if (queueFamilyUsed[i]) {
                VkDeviceQueueCreateInfo queueCreateInfo = {};
                queueCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
                queueCreateInfo.queueCount = std::min(queueFamilyProperties[i].queueCount, MaxQueuesPerFamilyCount);
                queueCreateInfo.queueFamilyIndex = i;
                queueCreateInfo.pQueuePriorities = queuePriorities.data();
                queueCreateInfos.emplace_back(queueCreateInfo);
                queueFamilies[i].queues.resize(queueCreateInfo.queueCount);
            }
        }

        std::vector<const char *> enabledExtensions;
        for (const std::string &extension : RequiredDeviceExtensions) {
            enabledExtensions.push_back(extension.c_str());
        }

        for (const std::string &extension : supportedOptionalExtensions) {
            enabledExtensions.push_back(extension.c_str());
        }

        VkDeviceCreateInfo createInfo = {};
        createInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        createInfo.pNext = createDeviceChain;
        createInfo.pQueueCreateInfos = queueCreateInfos.data();
        createInfo.queueCreateInfoCount = uint32_t(queueCreateInfos.size());
        createInfo.ppEnabledExtensionNames = enabledExtensions.data();
        createInfo.enabledExtensionCount = uint32_t(enabledExtensions.size());
        createInfo.pEnabledFeatures = &deviceFeatures.features;

        VkResult res = vkCreateDevice(physicalDevice, &createInfo, nullptr, &vk);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreateDevice failed with error code 0x%X.\n", res);
            return;
        }

        for (uint32_t i = 0; i < queueFamilyCount; i++) {
            for (uint32_t j = 0; j < queueFamilies[i].queues.size(); j++) {
                vkGetDeviceQueue(vk, i, j, &queueFamilies[i].queues[j].vk);
            }
        }

        // mk9-lauta (2026-11-15): the device's own API version decides which name vkGetBufferDeviceAddress has: a
        // Vulkan 1.1 driver (a 2018 one under a newer loader) has only the KHR extension's, and the core name came
        // back null there (a Radeon HD 7800's driver 18.10: the first upload ring's address was a call to address 0).
        const uint32_t deviceApiVersion = physicalDeviceProperties.apiVersion;
        const bool deviceIsVulkan12 = VK_API_VERSION_MAJOR(deviceApiVersion) > 1 || VK_API_VERSION_MINOR(deviceApiVersion) >= 2;
        bool bufferDeviceAddressUsable = bufferDeviceAddressSupported;
        if (bufferDeviceAddressUsable) {
            const char *names[2] = { "vkGetBufferDeviceAddress", "vkGetBufferDeviceAddressKHR" };
            if (!deviceIsVulkan12) {
                std::swap(names[0], names[1]);
            }
            for (const char *name : names) {
                getBufferDeviceAddress = reinterpret_cast<PFN_vkGetBufferDeviceAddress>(vkGetDeviceProcAddr(vk, name));
                if (getBufferDeviceAddress != nullptr) {
                    break;
                }
            }
            if (getBufferDeviceAddress == nullptr) {
                fprintf(stderr, "Buffer device addresses: the feature is there but vkGetBufferDeviceAddress is not.\n");
                bufferDeviceAddressUsable = false;
            }
        }

        VmaVulkanFunctions vmaFunctions = {};
        vmaFunctions.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
        vmaFunctions.vkGetDeviceProcAddr = vkGetDeviceProcAddr;
        vmaFunctions.vkAllocateMemory = vkAllocateMemory;
        vmaFunctions.vkBindBufferMemory = vkBindBufferMemory;
        vmaFunctions.vkBindImageMemory = vkBindImageMemory;
        vmaFunctions.vkCreateBuffer = vkCreateBuffer;
        vmaFunctions.vkCreateImage = vkCreateImage;
        vmaFunctions.vkDestroyBuffer = vkDestroyBuffer;
        vmaFunctions.vkDestroyImage = vkDestroyImage;
        vmaFunctions.vkFlushMappedMemoryRanges = vkFlushMappedMemoryRanges;
        vmaFunctions.vkFreeMemory = vkFreeMemory;
        vmaFunctions.vkGetBufferMemoryRequirements = vkGetBufferMemoryRequirements;
        vmaFunctions.vkGetImageMemoryRequirements = vkGetImageMemoryRequirements;
        vmaFunctions.vkGetPhysicalDeviceMemoryProperties = vkGetPhysicalDeviceMemoryProperties;
        vmaFunctions.vkGetPhysicalDeviceProperties = vkGetPhysicalDeviceProperties;
        vmaFunctions.vkInvalidateMappedMemoryRanges = vkInvalidateMappedMemoryRanges;
        vmaFunctions.vkMapMemory = vkMapMemory;
        vmaFunctions.vkUnmapMemory = vkUnmapMemory;
        vmaFunctions.vkCmdCopyBuffer = vkCmdCopyBuffer;

        VmaAllocatorCreateInfo allocatorInfo = {};
        allocatorInfo.flags |= bufferDeviceAddressUsable ? VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT : 0;
        // banjo-nx (2026-10-17): with VK_EXT_memory_budget vmaGetHeapBudgets gives the driver's own budget and usage
        // (every allocation's real footprint, the driver's own included) instead of VMA's estimate, 80 % of each heap
        // and VMA's allocations only. On the Switch NVK's heap is the console's memory, far more than the budget the
        // driver gives (about 1,280 MB): renderers that evict by the budget need the real one.
        const bool memoryBudgetFound = supportedOptionalExtensions.find(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME) != supportedOptionalExtensions.end();
        allocatorInfo.flags |= memoryBudgetFound ? VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT : 0;
        allocatorInfo.physicalDevice = physicalDevice;
        allocatorInfo.device = vk;
#   if defined(__ANDROID__)
        // mk9-lauta (2026-12-22): the memory is taken in blocks of 256 MB otherwise, and a phone's is everybody's: the
        // last one, nearly empty, was a tenth of the smaller phones'.
        allocatorInfo.preferredLargeHeapBlockSize = 32ull << 20;
#   endif
        allocatorInfo.pVulkanFunctions = &vmaFunctions;
        allocatorInfo.instance = renderInterface->instance;
        // mk9-lauta (2026-11-15): the lower of the instance's and the device's: VMA takes core functions by the version
        // it is given, and a Vulkan 1.1 device has none of 1.2's.
        allocatorInfo.vulkanApiVersion = std::min(renderInterface->appInfo.apiVersion,
            VK_MAKE_API_VERSION(0, VK_API_VERSION_MAJOR(deviceApiVersion), VK_API_VERSION_MINOR(deviceApiVersion), 0));

        res = vmaCreateAllocator(&allocatorInfo, &allocator);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vmaCreateAllocator failed with error code 0x%X.\n", res);
            release();
            return;
        }

        // Find the biggest device local memory available on the device.
        VkDeviceSize memoryHeapSize = 0;
        const VkPhysicalDeviceMemoryProperties *memoryProps = nullptr;
        vmaGetMemoryProperties(allocator, &memoryProps);

        constexpr VkMemoryPropertyFlags uploadHeapPropertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        bool hasHostVisibleDeviceLocalMemory = false;
        for (uint32_t i = 0; i < memoryProps->memoryTypeCount; i++) {
            if ((memoryProps->memoryTypes[i].propertyFlags & uploadHeapPropertyFlags) == uploadHeapPropertyFlags) {
                hasHostVisibleDeviceLocalMemory = true;
            }
        }

        for (uint32_t i = 0; i < memoryProps->memoryHeapCount; i++) {
            if (memoryProps->memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
                memoryHeapSize = std::max(memoryProps->memoryHeaps[i].size, memoryHeapSize);
            }
        }

        // Fill description.
        description.dedicatedVideoMemory = memoryHeapSize;

        // Fill capabilities.
        capabilities.geometryShader = deviceFeatures.features.geometryShader;
        capabilities.raytracing = rayTracingSupported;
        capabilities.raytracingStateUpdate = false;
        capabilities.sampleLocations = (sampleLocationProperties.sampleLocationSampleCounts != 0);
        capabilities.resolveRegion = true;
        capabilities.resolveModes = false;
        capabilities.descriptorIndexing = descriptorIndexingSupported;
        capabilities.scalarBlockLayout = scalarBlockLayoutSupported;
        capabilities.bufferDeviceAddress = bufferDeviceAddressUsable;
        capabilities.shaderInt64 = deviceFeatures.features.shaderInt64;
        capabilities.samplerMirrorClampToEdge = supportedOptionalExtensions.find(VK_KHR_SAMPLER_MIRROR_CLAMP_TO_EDGE_EXTENSION_NAME) != supportedOptionalExtensions.end();
        capabilities.presentWait = presentWaitSupported;
        capabilities.displayTiming = supportedOptionalExtensions.find(VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME) != supportedOptionalExtensions.end();
        capabilities.maxTextureSize = physicalDeviceProperties.limits.maxImageDimension2D;
        capabilities.textureCompressionBC = deviceFeatures.features.textureCompressionBC;
        capabilities.textureCompressionASTC = deviceFeatures.features.textureCompressionASTC_LDR;
        capabilities.preferHDR = memoryHeapSize > (512 * 1024 * 1024);
        capabilities.dynamicDepthBias = true;
        capabilities.queryPools = true;
        capabilities.uma = (description.type == RenderDeviceType::INTEGRATED) && hasHostVisibleDeviceLocalMemory;
        capabilities.gpuUploadHeap = capabilities.uma;

#   if defined(__APPLE__)
        // MoltenVK supports triangle fans but does so via compute shaders to translate to lists, since it has to
        // support all cases including indirect draw. This results in renderpass restarts that can harm performance,
        // so force disable native triangle fan support and rely on the game to emulate fans if needed.
        capabilities.triangleFan = false;
#   else
        capabilities.triangleFan = true;
#   endif

        // Fill Vulkan-only capabilities.
        loadStoreOpNoneSupported = supportedOptionalExtensions.find(VK_EXT_LOAD_STORE_OP_NONE_EXTENSION_NAME) != supportedOptionalExtensions.end();
#   if defined(__SWITCH__)
        pipelineCreationFeedback = supportedOptionalExtensions.find(VK_EXT_PIPELINE_CREATION_FEEDBACK_EXTENSION_NAME) != supportedOptionalExtensions.end();
#   endif

        if (!nullDescriptorSupported) {
            nullBuffer = createBuffer(RenderBufferDesc::DefaultBuffer(16, RenderBufferFlag::VERTEX));
        }

        createPipelineCache();
    }

    void VulkanDevice::createPipelineCache() {
        if (PipelineCachePath.empty()) {
            return;
        }

        // On Horizon the driver id is the package version, so a new Mesa build does not necessarily
        // change the cache UUID. The build tag supplied by the application covers that case.
        uint64_t key = 0xCBF29CE484222325ULL;
        key = fnv1a64(key, PipelineCacheBuildTag.data(), PipelineCacheBuildTag.size());
        key = fnv1a64(key, &physicalDeviceProperties.vendorID, sizeof(physicalDeviceProperties.vendorID));
        key = fnv1a64(key, &physicalDeviceProperties.deviceID, sizeof(physicalDeviceProperties.deviceID));
        key = fnv1a64(key, &physicalDeviceProperties.driverVersion, sizeof(physicalDeviceProperties.driverVersion));
        key = fnv1a64(key, physicalDeviceProperties.pipelineCacheUUID, sizeof(physicalDeviceProperties.pipelineCacheUUID));
        pipelineCacheKey = key;
        pipelineCachePath = PipelineCachePath;

        auto readCacheFile = [&](const std::string &path, std::vector<uint8_t> &data) {
            if (FILE *file = fopen(path.c_str(), "rb")) {
                PipelineCacheFileHeader header = {};
                if ((fread(&header, sizeof(header), 1, file) == 1) &&
                    (memcmp(header.magic, PipelineCacheMagic, sizeof(PipelineCacheMagic)) == 0) &&
                    (header.version == PipelineCacheVersion) &&
                    ((header.key == pipelineCacheKey) || ((PipelineCacheLegacyKey != 0) && (header.key == PipelineCacheLegacyKey))) &&
                    (header.dataSize > 0) && (header.dataSize < (512ULL << 20))) {
                    data.resize(size_t(header.dataSize));
                    if (fread(data.data(), 1, data.size(), file) != data.size()) {
                        data.clear();
                    }
#   if defined(__ANDROID__)
                    else if (hashPipelineCache(data.data(), data.size()) != header.dataHash) {
                        fprintf(stderr, "Pipeline cache: the file is damaged, it starts over.\n");
                        data.clear();
                    }
#   endif
                }

                fclose(file);
            }
        };

        std::vector<uint8_t> initialData;
        readCacheFile(pipelineCachePath, initialData);
#   if defined(__SWITCH__)
        // A save writes the .tmp file completely, removes the old file, then renames (FAT does not replace on rename).
        // Closed from HOME between the two, the console is left with only the .tmp: a complete cache, which a load would
        // otherwise not find, and the next run would compile every pipeline again (round 11's config 1 started cold).
        if (initialData.empty()) {
            const std::string temporaryPath = pipelineCachePath + ".tmp";
            readCacheFile(temporaryPath, initialData);
            if (!initialData.empty()) {
                fprintf(stderr, "Pipeline cache: recovered from %s.\n", temporaryPath.c_str());
                if (rename(temporaryPath.c_str(), pipelineCachePath.c_str()) != 0) {
                    // Left as is: the next save rewrites both.
                }
            }
        }
#   endif

        VkPipelineCacheCreateInfo createInfo = {};
        createInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
        createInfo.initialDataSize = initialData.size();
        createInfo.pInitialData = initialData.empty() ? nullptr : initialData.data();

        // The driver validates its own header and starts empty if the data is not compatible.
        VkResult res = vkCreatePipelineCache(vk, &createInfo, nullptr, &pipelineCache);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreatePipelineCache failed with error code 0x%X.\n", res);
            pipelineCache = VK_NULL_HANDLE;
            return;
        }

        pipelineCacheSavedSize = initialData.size();
        fprintf(stderr, "Pipeline cache: %s (%zu bytes loaded).\n", pipelineCachePath.c_str(), initialData.size());
    }

    bool VulkanDevice::savePipelineCache() {
        if (pipelineCache == VK_NULL_HANDLE) {
            return false;
        }

        const std::scoped_lock lock(pipelineCacheSaveMutex);
#   if defined(__SWITCH__)
        // SwitchPipelineCacheSaveOnMiss: every creation since the last save hit the cache, so it holds nothing new.
        // Not even the size is asked for: the driver walks the whole cache under its lock for that. The count is
        // taken before the data, and recorded only once the file is written, so misses during a save count next time.
        const bool saveOnMiss = SwitchPipelineCacheSaveOnMiss.load(std::memory_order_acquire);
        const uint64_t misses = pipelineCacheMisses.load(std::memory_order_acquire);
        if (saveOnMiss && (misses == pipelineCacheSavedMisses)) {
            return false;
        }
#   endif

        size_t dataSize = 0;
        std::unique_lock<std::mutex> serial = LockSerialPipelines();  // mk9-lauta (2026-12-23): nor read while one is made
        if ((vkGetPipelineCacheData(vk, pipelineCache, &dataSize, nullptr) != VK_SUCCESS) || (dataSize == 0)) {
            return false;
        }

        // Pipeline caches only grow, so an unchanged size means there is nothing new to write.
        if (dataSize == pipelineCacheSavedSize) {
#   if defined(__SWITCH__)
            if (saveOnMiss) {
                pipelineCacheSavedMisses = misses;
            }
#   endif
            return false;
        }

        // banjo-nx (2026-10-17): allocated without throwing. On the Switch the driver's cache is tens of megabytes and
        // the heap is fixed (1,024 MB, half of it the guest's memory): a std::vector that cannot have them throws
        // std::bad_alloc on the saving thread, which ends the process (banjo-nx's own renderer did once, its pipeline
        // cache writer). The save is skipped instead; the file on disk stays as it is.
        std::unique_ptr<uint8_t[]> data(new (std::nothrow) uint8_t[dataSize]);
        if (data == nullptr) {
            fprintf(stderr, "Pipeline cache: no memory for its %zu bytes; not saved.\n", dataSize);
            return false;
        }
        VkResult res = vkGetPipelineCacheData(vk, pipelineCache, &dataSize, data.get());
        serial = {};
        if ((res != VK_SUCCESS) && (res != VK_INCOMPLETE)) {
            return false;
        }

        PipelineCacheFileHeader header = {};
        memcpy(header.magic, PipelineCacheMagic, sizeof(PipelineCacheMagic));
        header.version = PipelineCacheVersion;
        header.key = pipelineCacheKey;
        header.dataSize = dataSize;
#   if defined(__ANDROID__)
        header.dataHash = hashPipelineCache(data.get(), dataSize);
#   endif

        const std::string temporaryPath = pipelineCachePath + ".tmp";
        FILE *file = fopen(temporaryPath.c_str(), "wb");
        if (file == nullptr) {
            return false;
        }

        bool written = (fwrite(&header, sizeof(header), 1, file) == 1) && (fwrite(data.get(), 1, dataSize, file) == dataSize);
        written = (fclose(file) == 0) && written;
        if (!written) {
            remove(temporaryPath.c_str());
            return false;
        }

        // rename() does not replace an existing file on every filesystem (FAT on the Switch).
        remove(pipelineCachePath.c_str());
        if (rename(temporaryPath.c_str(), pipelineCachePath.c_str()) != 0) {
            return false;
        }

        pipelineCacheSavedSize = dataSize;
#   if defined(__SWITCH__)
        if (saveOnMiss) {
            pipelineCacheSavedMisses = misses;
        }
#   endif
        return true;
    }

#   if defined(__SWITCH__)
    void VulkanDevice::notePipelineCreation(VkResult result, const VkPipelineCreationFeedback &feedback, bool reported) {
        const bool hit = reported && (result == VK_SUCCESS) && ((feedback.flags & VK_PIPELINE_CREATION_FEEDBACK_VALID_BIT) != 0) &&
            ((feedback.flags & VK_PIPELINE_CREATION_FEEDBACK_APPLICATION_PIPELINE_CACHE_HIT_BIT) != 0);
        if (!hit) {
            pipelineCacheMisses.fetch_add(1, std::memory_order_acq_rel);
        }
    }
#   endif

    VulkanDevice::~VulkanDevice() {
        release();
    }

    std::unique_ptr<RenderDescriptorSet> VulkanDevice::createDescriptorSet(const RenderDescriptorSetDesc &desc) {
        return std::make_unique<VulkanDescriptorSet>(this, desc);
    }

    std::unique_ptr<RenderShader> VulkanDevice::createShader(const void *data, uint64_t size, const char *entryPointName, RenderShaderFormat format) {
        return std::make_unique<VulkanShader>(this, data, size, entryPointName, format);
    }

    std::unique_ptr<RenderSampler> VulkanDevice::createSampler(const RenderSamplerDesc &desc) {
        return std::make_unique<VulkanSampler>(this, desc);
    }

    std::unique_ptr<RenderPipeline> VulkanDevice::createComputePipeline(const RenderComputePipelineDesc &desc) {
        return std::make_unique<VulkanComputePipeline>(this, desc);
    }

    std::unique_ptr<RenderPipeline> VulkanDevice::createGraphicsPipeline(const RenderGraphicsPipelineDesc &desc) {
        return std::make_unique<VulkanGraphicsPipeline>(this, desc);
    }

    std::unique_ptr<RenderPipeline> VulkanDevice::createRaytracingPipeline(const RenderRaytracingPipelineDesc &desc, const RenderPipeline *previousPipeline) {
        return std::make_unique<VulkanRaytracingPipeline>(this, desc, previousPipeline);
    }

    std::unique_ptr<RenderCommandQueue> VulkanDevice::createCommandQueue(RenderCommandListType type) {
        return std::make_unique<VulkanCommandQueue>(this, type);
    }

    std::unique_ptr<RenderBuffer> VulkanDevice::createBuffer(const RenderBufferDesc &desc) {
        return std::make_unique<VulkanBuffer>(this, nullptr, desc);
    }

    std::unique_ptr<RenderTexture> VulkanDevice::createTexture(const RenderTextureDesc &desc) {
        return std::make_unique<VulkanTexture>(this, nullptr, desc);
    }

    std::unique_ptr<RenderAccelerationStructure> VulkanDevice::createAccelerationStructure(const RenderAccelerationStructureDesc &desc) {
        return std::make_unique<VulkanAccelerationStructure>(this, desc);
    }

    std::unique_ptr<RenderPool> VulkanDevice::createPool(const RenderPoolDesc &desc) {
        return std::make_unique<VulkanPool>(this, desc);
    }

    std::unique_ptr<RenderPipelineLayout> VulkanDevice::createPipelineLayout(const RenderPipelineLayoutDesc &desc) {
        return std::make_unique<VulkanPipelineLayout>(this, desc);
    }

    std::unique_ptr<RenderCommandFence> VulkanDevice::createCommandFence() {
        return std::make_unique<VulkanCommandFence>(this);
    }

    std::unique_ptr<RenderCommandSemaphore> VulkanDevice::createCommandSemaphore() {
        return std::make_unique<VulkanCommandSemaphore>(this);
    }

    std::unique_ptr<RenderFramebuffer> VulkanDevice::createFramebuffer(const RenderFramebufferDesc &desc) {
        return std::make_unique<VulkanFramebuffer>(this, desc);
    }

    std::unique_ptr<RenderQueryPool> VulkanDevice::createQueryPool(uint32_t queryCount) {
        return std::make_unique<VulkanQueryPool>(this, queryCount);
    }

    void VulkanDevice::setBottomLevelASBuildInfo(RenderBottomLevelASBuildInfo &buildInfo, const RenderBottomLevelASMesh *meshes, uint32_t meshCount, bool preferFastBuild, bool preferFastTrace) {
        assert(meshes != nullptr);
        assert(meshCount > 0);

        uint32_t primitiveCount = 0;
        thread_local std::vector<uint32_t> geometryPrimitiveCounts;
        geometryPrimitiveCounts.resize(meshCount);

        buildInfo.buildData.resize(sizeof(VkAccelerationStructureGeometryKHR) * meshCount);
        VkAccelerationStructureGeometryKHR *geometries = reinterpret_cast<VkAccelerationStructureGeometryKHR *>(buildInfo.buildData.data());
        for (uint32_t i = 0; i < meshCount; i++) {
            const RenderBottomLevelASMesh &mesh = meshes[i];
            VkAccelerationStructureGeometryKHR &geometry = geometries[i];
            geometry = {};
            geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
            geometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
            geometry.flags = VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR;
            geometry.flags |= mesh.isOpaque ? VK_GEOMETRY_OPAQUE_BIT_KHR : 0;

            const VulkanBuffer *interfaceVertexBuffer = static_cast<const VulkanBuffer *>(mesh.vertexBuffer.ref);
            const VulkanBuffer *interfaceIndexBuffer = static_cast<const VulkanBuffer *>(mesh.indexBuffer.ref);
            assert((interfaceIndexBuffer == nullptr) || ((interfaceIndexBuffer->desc.flags & RenderBufferFlag::ACCELERATION_STRUCTURE_INPUT) && "Acceleration structure input allowed on index buffer."));
            assert((interfaceVertexBuffer == nullptr) || ((interfaceVertexBuffer->desc.flags & RenderBufferFlag::ACCELERATION_STRUCTURE_INPUT) && "Acceleration structure input allowed on vertex buffer."));

            VkAccelerationStructureGeometryTrianglesDataKHR &triangles = geometry.geometry.triangles;
            triangles = {};
            triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
            triangles.vertexFormat = toVk(mesh.vertexFormat);
            triangles.vertexStride = mesh.vertexStride;
            triangles.maxVertex = mesh.vertexCount - 1;

            if (interfaceVertexBuffer != nullptr) {
                VkBufferDeviceAddressInfo vertexAddressInfo = {};
                vertexAddressInfo.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
                vertexAddressInfo.buffer = interfaceVertexBuffer->vk;
                triangles.vertexData.deviceAddress = vkGetBufferDeviceAddress(vk, &vertexAddressInfo) + mesh.vertexBuffer.offset;
            }

            if (interfaceIndexBuffer != nullptr) {
                triangles.indexType = toIndexType(mesh.indexFormat);

                VkBufferDeviceAddressInfo indexAddressInfo = {};
                indexAddressInfo.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
                indexAddressInfo.buffer = interfaceIndexBuffer->vk;
                triangles.indexData.deviceAddress = vkGetBufferDeviceAddress(vk, &indexAddressInfo) + mesh.indexBuffer.offset;
                geometryPrimitiveCounts[i] = mesh.indexCount / 3;
            }
            else {
                triangles.indexType = VK_INDEX_TYPE_NONE_KHR;
                geometryPrimitiveCounts[i] = mesh.vertexCount / 3;
            }

            primitiveCount += geometryPrimitiveCounts[i];
        }

        VkAccelerationStructureBuildGeometryInfoKHR buildGeometryInfo = {};
        buildGeometryInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
        buildGeometryInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        buildGeometryInfo.flags = toRTASBuildFlags(preferFastBuild, preferFastTrace);
        buildGeometryInfo.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        buildGeometryInfo.pGeometries = geometries;
        buildGeometryInfo.geometryCount = meshCount;

        VkAccelerationStructureBuildSizesInfoKHR buildSizesInfo = {};
        buildSizesInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
        vkGetAccelerationStructureBuildSizesKHR(vk, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &buildGeometryInfo, geometryPrimitiveCounts.data(), &buildSizesInfo);

        buildInfo.meshCount = meshCount;
        buildInfo.primitiveCount = primitiveCount;
        buildInfo.preferFastBuild = preferFastBuild;
        buildInfo.preferFastTrace = preferFastTrace;
        buildInfo.scratchSize = roundUp(buildSizesInfo.buildScratchSize, AccelerationStructureBufferAlignment);
        buildInfo.accelerationStructureSize = roundUp(buildSizesInfo.accelerationStructureSize, AccelerationStructureBufferAlignment);
    }

    void VulkanDevice::setTopLevelASBuildInfo(RenderTopLevelASBuildInfo &buildInfo, const RenderTopLevelASInstance *instances, uint32_t instanceCount, bool preferFastBuild, bool preferFastTrace) {
        assert(instances != nullptr);
        assert(instanceCount > 0);

        // Build the instance data to be uploaded.
        buildInfo.instancesBufferData.resize(sizeof(VkAccelerationStructureInstanceKHR) * instanceCount, 0);
        VkAccelerationStructureInstanceKHR *bufferInstances = reinterpret_cast<VkAccelerationStructureInstanceKHR *>(buildInfo.instancesBufferData.data());
        for (uint32_t i = 0; i < instanceCount; i++) {
            const RenderTopLevelASInstance &instance = instances[i];
            const VulkanBuffer *interfaceBottomLevelAS = static_cast<const VulkanBuffer *>(instance.bottomLevelAS.ref);
            assert(interfaceBottomLevelAS != nullptr);

            VkAccelerationStructureInstanceKHR &bufferInstance = bufferInstances[i];
            bufferInstance.instanceCustomIndex = instance.instanceID;
            bufferInstance.mask = instance.instanceMask;
            bufferInstance.instanceShaderBindingTableRecordOffset = instance.instanceContributionToHitGroupIndex;
            bufferInstance.flags = instance.cullDisable ? VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR : 0;
            memcpy(bufferInstance.transform.matrix, instance.transform.m, sizeof(bufferInstance.transform.matrix));

            VkBufferDeviceAddressInfo blasAddressInfo = {};
            blasAddressInfo.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
            blasAddressInfo.buffer = interfaceBottomLevelAS->vk;
            bufferInstance.accelerationStructureReference = vkGetBufferDeviceAddress(vk, &blasAddressInfo) + instance.bottomLevelAS.offset;
        }

        // Retrieve the size the TLAS will require.
        VkAccelerationStructureGeometryKHR topGeometry = {};
        topGeometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
        topGeometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;

        VkAccelerationStructureGeometryInstancesDataKHR &instancesData = topGeometry.geometry.instances;
        instancesData.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;

        VkAccelerationStructureBuildGeometryInfoKHR buildGeometryInfo = {};
        buildGeometryInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
        buildGeometryInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
        buildGeometryInfo.flags = toRTASBuildFlags(preferFastBuild, preferFastTrace);
        buildGeometryInfo.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        buildGeometryInfo.pGeometries = &topGeometry;
        buildGeometryInfo.geometryCount = 1;

        VkAccelerationStructureBuildSizesInfoKHR buildSizesInfo = {};
        buildSizesInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
        vkGetAccelerationStructureBuildSizesKHR(vk, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &buildGeometryInfo, &instanceCount, &buildSizesInfo);

        buildInfo.instanceCount = instanceCount;
        buildInfo.preferFastBuild = preferFastBuild;
        buildInfo.preferFastTrace = preferFastTrace;
        buildInfo.scratchSize = roundUp(buildSizesInfo.buildScratchSize, AccelerationStructureBufferAlignment);
        buildInfo.accelerationStructureSize = roundUp(buildSizesInfo.accelerationStructureSize, AccelerationStructureBufferAlignment);
    }
    
    void VulkanDevice::setShaderBindingTableInfo(RenderShaderBindingTableInfo &tableInfo, const RenderShaderBindingGroups &groups, const RenderPipeline *pipeline, RenderDescriptorSet **descriptorSets, uint32_t descriptorSetCount) {
        assert(pipeline != nullptr);
        assert((descriptorSets != nullptr) && "Vulkan doesn't require descriptor sets, but they should be passed to keep consistency with D3D12.");

        const VulkanRaytracingPipeline *raytracingPipeline = static_cast<const VulkanRaytracingPipeline *>(pipeline);
        assert((raytracingPipeline->type == VulkanPipeline::Type::Raytracing) && "Only raytracing pipelines can be used to build shader binding tables.");
        assert((raytracingPipeline->descriptorSetCount <= descriptorSetCount) && "There must be enough descriptor sets available for the pipeline.");

        const uint32_t handleSize = rtPipelineProperties.shaderGroupHandleSize;
        thread_local std::vector<uint8_t> groupHandles;
        groupHandles.clear();
        groupHandles.resize(raytracingPipeline->groupCount * handleSize, 0);
        VkResult res = vkGetRayTracingShaderGroupHandlesKHR(vk, raytracingPipeline->vk, 0, raytracingPipeline->groupCount, groupHandles.size(), groupHandles.data());
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkGetRayTracingShaderGroupHandlesKHR failed with error code 0x%X.\n", res);
            return;
        }
        
        const uint32_t handleSizeAligned = roundUp(handleSize, rtPipelineProperties.shaderGroupHandleAlignment);
        const uint32_t regionAlignment = roundUp(handleSizeAligned, rtPipelineProperties.shaderGroupBaseAlignment);
        uint64_t tableSize = 0;

        auto setGroup = [&](RenderShaderBindingGroupInfo &groupInfo, const RenderShaderBindingGroup &renderGroup) {
            groupInfo.startIndex = 0;

            if (renderGroup.pipelineProgramsCount == 0) {
                groupInfo.stride = 0;
                groupInfo.offset = 0;
                groupInfo.size = 0;
            }
            else {
                groupInfo.stride = regionAlignment;
                groupInfo.offset = tableSize;
                groupInfo.size = groupInfo.stride * renderGroup.pipelineProgramsCount;
                tableSize += groupInfo.size;
            }
        };

        setGroup(tableInfo.groups.rayGen, groups.rayGen);
        setGroup(tableInfo.groups.miss, groups.miss);
        setGroup(tableInfo.groups.hitGroup, groups.hitGroup);
        setGroup(tableInfo.groups.callable, groups.callable);

        tableSize = roundUp(tableSize, ShaderBindingTableAlignment);
        tableInfo.tableBufferData.clear();
        tableInfo.tableBufferData.resize(tableSize, 0);

        auto copyGroupData = [&](RenderShaderBindingGroupInfo &groupInfo, const RenderShaderBindingGroup &renderGroup) {
            for (uint32_t i = 0; i < renderGroup.pipelineProgramsCount; i++) {
                const uint8_t *shaderId = groupHandles.data() + renderGroup.pipelinePrograms[i].programIndex * handleSize;
                const uint64_t tableOffset = groupInfo.offset + i * groupInfo.stride;
                memcpy(&tableInfo.tableBufferData[tableOffset], shaderId, handleSize);
            }
        };

        copyGroupData(tableInfo.groups.rayGen, groups.rayGen);
        copyGroupData(tableInfo.groups.miss, groups.miss);
        copyGroupData(tableInfo.groups.hitGroup, groups.hitGroup);
        copyGroupData(tableInfo.groups.callable, groups.callable);
    }

    const RenderDeviceCapabilities &VulkanDevice::getCapabilities() const {
        return capabilities;
    }

    const RenderDeviceDescription &VulkanDevice::getDescription() const {
        return description;
    }

    RenderSampleCounts VulkanDevice::getSampleCountsSupported(RenderFormat format) const {
        // mk9-lauta (2026-12-26): those it can be sampled with too, as this renderer's targets are
        const VkPhysicalDeviceLimits &limits = physicalDeviceProperties.limits;
        if (RenderFormatIsDepth(format)) {
            return RenderSampleCounts(limits.framebufferDepthSampleCounts & limits.framebufferStencilSampleCounts & limits.sampledImageDepthSampleCounts);
        }
        else {
            return RenderSampleCounts(limits.framebufferColorSampleCounts & limits.sampledImageColorSampleCounts);
        }
    }

    void VulkanDevice::release() {
        if (pipelineCache != VK_NULL_HANDLE) {
            vkDestroyPipelineCache(vk, pipelineCache, nullptr);
            pipelineCache = VK_NULL_HANDLE;
        }
        nullBuffer = nullptr; // force destruction before destroying allocator

        if (allocator != VK_NULL_HANDLE) {
            vmaDestroyAllocator(allocator);
            allocator = VK_NULL_HANDLE;
        }

        if (vk != VK_NULL_HANDLE) {
            vkDestroyDevice(vk, nullptr);
            vk = VK_NULL_HANDLE;
        }
    }

    bool VulkanDevice::isValid() const {
        return vk != nullptr;
    }

    bool VulkanDevice::beginCapture() {
        assert(false && "Captures are not currently implemented in Vulkan.");
        return false;
    }

    bool VulkanDevice::endCapture() {
        assert(false && "Captures are not currently implemented in Vulkan.");
        return false;
    }

    // VulkanInterface

    // mk9-lauta (2026-12-16): SetVulkanGetInstanceProcAddr's driver (nullptr: the system's Vulkan library)
    static PFN_vkGetInstanceProcAddr VulkanGetInstanceProcAddrOverride = nullptr;

#if PLUME_SDL_VULKAN_ENABLED
    VulkanInterface::VulkanInterface(RenderWindow sdlWindow) {
#else
    VulkanInterface::VulkanInterface() {
#endif
#if defined(__SWITCH__)
        uint32_t icdVersion = 7;
        vk_icdNegotiateLoaderICDInterfaceVersion(&icdVersion);

        PFN_vkGetInstanceProcAddr getInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
            vk_icdGetInstanceProcAddr(VK_NULL_HANDLE, "vkGetInstanceProcAddr"));

        if (getInstanceProcAddr == nullptr) {
            getInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(&vk_icdGetInstanceProcAddr);
        }

        volkInitializeCustom(getInstanceProcAddr);
        // sa2-nx (2026-10-20, from banjo-nx via Peggle 2): without the driver (PLUME_SWITCH_NO_NVK, the failing ICD
        // stubs) volk finds nothing, and the code below would call vkEnumerateInstanceExtensionProperties through null:
        // no instance (isValid() false, CreateVulkanInterface returns null).
        if (vkCreateInstance == nullptr || vkEnumerateInstanceExtensionProperties == nullptr) {
            fprintf(stderr, "plume: no Vulkan driver (vkCreateInstance not found).\n");
            return;
        }
        VkResult res = VK_SUCCESS;
#else
        VkResult res = VK_SUCCESS;
        if (VulkanGetInstanceProcAddrOverride != nullptr) {
            // mk9-lauta (2026-12-16): a driver the app brings (SetVulkanGetInstanceProcAddr)
            volkInitializeCustom(VulkanGetInstanceProcAddrOverride);
            if (vkCreateInstance == nullptr || vkEnumerateInstanceExtensionProperties == nullptr) {
                fprintf(stderr, "plume: the given Vulkan driver has no vkCreateInstance.\n");
                return;
            }
        } else {
            res = volkInitialize();
        }
        if (res != VK_SUCCESS) {
            fprintf(stderr, "volkInitialize failed with error code 0x%X.\n", res);
            return;
        }
#endif

        appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        appInfo.pApplicationName = "plume";
        appInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
        appInfo.pEngineName = "plume";
        appInfo.engineVersion = VK_MAKE_VERSION(1, 0, 0);
        appInfo.apiVersion = VK_API_VERSION_1_2;

        VkInstanceCreateInfo createInfo = {};
        createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        createInfo.pApplicationInfo = &appInfo;
        createInfo.ppEnabledLayerNames = nullptr;
        createInfo.enabledLayerCount = 0;

#   if defined(__APPLE__) && !defined(__SWITCH__)
        createInfo.flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
#   endif

        // Check for extensions.
        uint32_t extensionCount;
        vkEnumerateInstanceExtensionProperties(nullptr, &extensionCount, nullptr);

        std::vector<VkExtensionProperties> availableExtensions(extensionCount);
        vkEnumerateInstanceExtensionProperties(nullptr, &extensionCount, availableExtensions.data());

        std::unordered_set<std::string> requiredExtensions = RequiredInstanceExtensions;
        std::unordered_set<std::string> supportedOptionalExtensions;
#   if DLSS_ENABLED
        const std::unordered_set<std::string> dlssExtensions = DLSS::getRequiredInstanceExtensionsVulkan();
#   endif

#   if PLUME_SDL_VULKAN_ENABLED
        // Push the extensions specified by SDL as required.
        // SDL2 has this awkward requirement for the window to pull the extensions from. 
        // This can be removed when upgrading to SDL3.
        if (sdlWindow != nullptr) {
            uint32_t sdlVulkanExtensionCount = 0;
            if (SDL_Vulkan_GetInstanceExtensions(sdlWindow, &sdlVulkanExtensionCount, nullptr)) {
                std::vector<char *> sdlVulkanExtensions;
                sdlVulkanExtensions.resize(sdlVulkanExtensionCount);
                if (SDL_Vulkan_GetInstanceExtensions(sdlWindow, &sdlVulkanExtensionCount, (const char **)(sdlVulkanExtensions.data()))) {
                    for (char *sdlVulkanExtension : sdlVulkanExtensions) {
                        requiredExtensions.insert(sdlVulkanExtension);
                    }
                }
            }
        }
#   endif

        std::unordered_set<std::string> missingRequiredExtensions = requiredExtensions;
        for (uint32_t i = 0; i < extensionCount; i++) {
            const std::string extensionName(availableExtensions[i].extensionName);
            missingRequiredExtensions.erase(extensionName);

            if (OptionalInstanceExtensions.find(extensionName) != OptionalInstanceExtensions.end()) {
                supportedOptionalExtensions.insert(extensionName);
            }
#       if DLSS_ENABLED
            else if (dlssExtensions.find(extensionName) != dlssExtensions.end()) {
                supportedOptionalExtensions.insert(extensionName);
            }
#       endif
        }

        if (!missingRequiredExtensions.empty()) {
            for (const std::string &extension : missingRequiredExtensions) {
                fprintf(stderr, "Missing required extension: %s.\n", extension.c_str());
            }

            fprintf(stderr, "Unable to create instance. Required extensions are missing.\n");
            return;
        }

        std::vector<const char *> enabledExtensions;
        for (const std::string &extension : requiredExtensions) {
            enabledExtensions.push_back(extension.c_str());
        }

        for (const std::string &extension : supportedOptionalExtensions) {
            enabledExtensions.push_back(extension.c_str());
        }

        createInfo.ppEnabledExtensionNames = enabledExtensions.data();
        createInfo.enabledExtensionCount = uint32_t(enabledExtensions.size());

#   ifdef VULKAN_VALIDATION_LAYER_ENABLED
        // Search for validation layer and enabled it.
        uint32_t layerCount;
        vkEnumerateInstanceLayerProperties(&layerCount, nullptr);

        std::vector<VkLayerProperties> availableLayers(layerCount);
        vkEnumerateInstanceLayerProperties(&layerCount, availableLayers.data());
        
        const char validationLayerName[] = "VK_LAYER_KHRONOS_validation";
        const char *enabledLayerNames[] = { validationLayerName };
        for (const VkLayerProperties &layerProperties : availableLayers) {
            if (strcmp(layerProperties.layerName, validationLayerName) == 0) {
                createInfo.ppEnabledLayerNames = enabledLayerNames;
                createInfo.enabledLayerCount = 1;
                break;
            }
        }
#   endif
        
        res = vkCreateInstance(&createInfo, nullptr, &instance);
        if (res != VK_SUCCESS) {
            fprintf(stderr, "vkCreateInstance failed with error code 0x%X.\n", res);
            return;
        }

        volkLoadInstance(instance);

#   if defined(__SWITCH__) && !defined(VULKAN_OBJECT_NAMES_ENABLED)
        if ((supportedOptionalExtensions.find(VK_EXT_DEBUG_UTILS_EXTENSION_NAME) != supportedOptionalExtensions.end()) && (vkCreateDebugUtilsMessengerEXT != nullptr)) {
            VkDebugUtilsMessengerCreateInfoEXT messengerInfo = {};
            messengerInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
            messengerInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
            messengerInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
            messengerInfo.pfnUserCallback = SwitchDebugMessengerCallback;
            if (vkCreateDebugUtilsMessengerEXT(instance, &messengerInfo, nullptr, &switchDebugMessenger) != VK_SUCCESS) {
                switchDebugMessenger = VK_NULL_HANDLE;
            }
        }
#   endif

        // Fill capabilities.
        capabilities.shaderFormat = RenderShaderFormat::SPIRV;

        // Fill device names.
        uint32_t deviceCount = 0;
        vkEnumeratePhysicalDevices(instance, &deviceCount, nullptr);
        if (deviceCount > 0) {
            std::vector<VkPhysicalDevice> physicalDevices(deviceCount);
            vkEnumeratePhysicalDevices(instance, &deviceCount, physicalDevices.data());

            for (uint32_t i = 0; i < deviceCount; i++) {
                VkPhysicalDeviceProperties deviceProperties;
                vkGetPhysicalDeviceProperties(physicalDevices[i], &deviceProperties);
                uint32_t deviceTypeIndex = deviceProperties.deviceType;
                if (deviceTypeIndex <= 4) {
                    deviceNames.emplace_back(deviceProperties.deviceName);
                }
            }
        }
    }

    VulkanInterface::~VulkanInterface() {
#   if defined(__SWITCH__)
        if (switchDebugMessenger != VK_NULL_HANDLE) {
            vkDestroyDebugUtilsMessengerEXT(instance, switchDebugMessenger, nullptr);
            switchDebugMessenger = VK_NULL_HANDLE;
        }
#   endif
        if (instance != nullptr) {
            vkDestroyInstance(instance, nullptr);
        }
    }

    std::unique_ptr<RenderDevice> VulkanInterface::createDevice(const std::string &preferredDeviceName) {
        std::unique_ptr<VulkanDevice> createdDevice = std::make_unique<VulkanDevice>(this, preferredDeviceName);
        return createdDevice->isValid() ? std::move(createdDevice) : nullptr;
    }

    const RenderInterfaceCapabilities &VulkanInterface::getCapabilities() const {
        return capabilities;
    }

    const std::vector<std::string> &VulkanInterface::getDeviceNames() const {
        return deviceNames;
    }

    bool VulkanInterface::isValid() const {
        return instance != nullptr;
    }

    // Global creation function.

#if PLUME_SDL_VULKAN_ENABLED
    std::unique_ptr<RenderInterface> CreateVulkanInterface(RenderWindow sdlWindow) {
        std::unique_ptr<VulkanInterface> createdInterface = std::make_unique<VulkanInterface>(sdlWindow);
        return createdInterface->isValid() ? std::move(createdInterface) : nullptr;
    }
#else
    std::unique_ptr<RenderInterface> CreateVulkanInterface() {
        std::unique_ptr<VulkanInterface> createdInterface = std::make_unique<VulkanInterface>();
        return createdInterface->isValid() ? std::move(createdInterface) : nullptr;
    }
#endif

    void SetVulkanGetInstanceProcAddr(void *getInstanceProcAddr) {
        VulkanGetInstanceProcAddrOverride = reinterpret_cast<PFN_vkGetInstanceProcAddr>(getInstanceProcAddr);
    }

    // banjo-nx (2026-10-17): see SetVulkanPipelineRobustnessOff.
    bool VulkanPipelineRobustnessAvailable(const RenderDevice *device) {
        return (device != nullptr) && static_cast<const VulkanDevice *>(device)->pipelineRobustness;
    }
};
