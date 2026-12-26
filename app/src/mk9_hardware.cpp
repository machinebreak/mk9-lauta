// mk9-lauta (2026-11-09): what this PC is, for its defaults (mk9_hardware.h).

#include "mk9_hardware.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <d3d12.h>
#include <dxgi1_4.h>
#else
#include <dlfcn.h>
#if defined(__APPLE__)
#include <sys/sysctl.h>
#else
#include <sys/sysinfo.h>
#endif
#if defined(__ANDROID__)
#include <sys/system_properties.h>
#endif

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include <fmt/format.h>
#endif

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/logging.h>

#include "mk9_start_guard.h"
#include "options_ui.h"

#if defined(_WIN32)
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3d12.lib")
#else
REXCVAR_DECLARE(std::string, renut_gpu_adapter);  // the renderer's (renut_engine/gpu/backend/backend.cpp)
#if defined(__ANDROID__)
REXCVAR_DECLARE(bool, renut_vulkan_test_unusable);  // there too: tests, a GPU that cannot
REXCVAR_DECLARE(bool, renut_vulkan_fetch_buffer);  // renut_engine/gpu/render/draw_sets.cpp
#endif
#endif

REXCVAR_DEFINE_STRING(mk9_preset_detected, "", "MK9",
                      "The quality preset the first start chose for this PC (mk9_hardware.h); empty: not chosen yet, "
                      "the next start chooses it");

#if defined(__ANDROID__)
REXCVAR_DEFINE_BOOL(mk9_phone_settings, false, "MK9",
                    "Android, written by the game: this phone's settings are of a version whose resolution goes down by "
                    "itself; false with those of an earlier one, which the next start brings up to date");
#endif

namespace mk9::hardware {
namespace {

#if defined(_WIN32)
std::string Utf8(const wchar_t* text) {
  const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
  std::string out(size_t(std::max(size, 1)) - 1, '\0');
  if (size > 1) WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), size, nullptr, nullptr);
  return out;
}
#endif

std::string Lower(std::string text) {
  for (char& c : text) c = char(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

bool Has(const std::string& text, const char* what) { return text.find(what) != std::string::npos; }

constexpr uint64_t kGB = 1ull << 30;

#if defined(_WIN32)
// mk9-lauta (2026-11-11): the player chose the graphics API: a renut_gpu_backend line in mk9.toml (F2, or the renderer's
// start watchdog after two starts that failed) or on the command line (the tests).
bool ApiChosen() {
  if (std::wstring(GetCommandLineW()).find(L"renut_gpu_backend") != std::wstring::npos) return true;
  wchar_t env[16] = {};  // the SDK's cvars from the environment (tools/online/run_game.ps1: REX_RENUT_GPU_BACKEND)
  if (GetEnvironmentVariableW(L"REX_RENUT_GPU_BACKEND", env, 16) > 0) return true;
  wchar_t exe[MAX_PATH] = {};
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  std::wstring path(exe);
  path = path.substr(0, path.find_last_of(L"\\/") + 1) + L"mk9.toml";
  std::ifstream in(path);
  for (std::string line; std::getline(in, line);) {
    size_t i = line.find_first_not_of(" \t");
    if (i != std::string::npos && line.compare(i, 17, "renut_gpu_backend") == 0) return true;
  }
  return false;
}

// Where the renderer's Direct3D 12 path is weakest and Vulkan is the better default: a player's low-end PC showed broken
// characters and floors on Direct3D 12 and none on Vulkan (2026-11-11), and a strict Direct3D 12 (WARP) leaves whole
// draws out; the Vulkan path is the one this renderer is built and tested on most. Intel's integrated GPUs (not Arc),
// GPUs older than Direct3D 12's resource binding tier 3, and dedicated cards with less than 2 GB. The reason, or null.
const char* VulkanReason(const Info& info) {
  const std::string gpu = Lower(info.gpu);
  if (info.vendor == 0x8086 && !Has(gpu, "arc")) return "an Intel integrated GPU";
  if (info.d3d12 && info.binding_tier < 3) return "a GPU older than Direct3D 12's resource binding tier 3";
  if (!info.uma && info.vram && info.vram < 2 * kGB) return "a graphics card with less than 2 GB of its own";
  return nullptr;
}

bool VulkanPresent() {
  HMODULE vulkan = LoadLibraryW(L"vulkan-1.dll");
  if (!vulkan) return false;
  FreeLibrary(vulkan);
  return true;
}

// A Direct3D 12 device on the adapter for a moment: what it offers.
void QueryD3D12(IDXGIAdapter1* adapter, Info& info) {
  ID3D12Device* device = nullptr;
  if (FAILED(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device),
                               reinterpret_cast<void**>(&device))) || !device) {
    return;
  }
  info.d3d12 = true;
  D3D12_FEATURE_DATA_D3D12_OPTIONS options{};
  if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof(options)))) {
    info.binding_tier = int(options.ResourceBindingTier);
    info.heap_tier = int(options.ResourceHeapTier);
  }
  for (D3D_SHADER_MODEL model : {D3D_SHADER_MODEL_6_7, D3D_SHADER_MODEL_6_6, D3D_SHADER_MODEL_6_5,
                                 D3D_SHADER_MODEL_6_4, D3D_SHADER_MODEL_6_3, D3D_SHADER_MODEL_6_2,
                                 D3D_SHADER_MODEL_6_1, D3D_SHADER_MODEL_6_0}) {
    D3D12_FEATURE_DATA_SHADER_MODEL shader{model};
    if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &shader, sizeof(shader)))) {
      info.shader_model = int(shader.HighestShaderModel);
      break;
    }
  }
  D3D12_FEATURE_DATA_ARCHITECTURE architecture{};
  if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE, &architecture, sizeof(architecture)))) {
    info.uma = architecture.UMA;
  }
  device->Release();
  LARGE_INTEGER version{};
  if (SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &version))) info.driver = uint64_t(version.QuadPart);
}
#else
// mk9-lauta (2026-11-13): Linux: the PC's memory by sysinfo; the GPU by Vulkan (its loader, libvulkan.so.1, opened for
// a moment as Windows' build opens vulkan-1.dll), the one the renderer takes: plume's choice (renut_gpu_adapter's name,
// else the best kind: discrete, integrated, virtual, the CPU's; the first of it). A CPU's (llvmpipe, lavapipe) counts as
// none, as DXGI's Basic Render Driver on Windows. An integrated GPU's memory is the PC's (Vulkan gives a share of the
// RAM as its own): none of its own, as the first start's screen says it on Windows (first_run_ui.cpp).
#if defined(__ANDROID__)
// mk9-lauta (2026-12-23): whether the renderer can draw with a phone's GPU: Vulkan 1.1, or an Adreno 6xx or later, which
// Mesa's Turnip draws with (mk9_gpu_driver_android.h). (2026-12-25: buffer device addresses too were asked for, which the
// Adreno 5xx and the PowerVR GE8xxx lack: only without renut_vulkan_fetch_buffer now, docs/android/gpus.md)
bool CanDraw(PFN_vkGetInstanceProcAddr get, VkInstance instance, VkPhysicalDevice device, const VkPhysicalDeviceProperties& p) {
  if (REXCVAR_GET(renut_vulkan_test_unusable)) return false;
#if defined(__aarch64__)
  if (p.vendorID == 0x5143 && (p.deviceID >> 24) >= 6) return true;  // 6xx, 7xx (07 or 43), 8xx (44)
#endif
  if (p.apiVersion < VK_API_VERSION_1_1) return false;
  if (REXCVAR_GET(renut_vulkan_fetch_buffer)) return true;
  const auto extensions = reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(get(instance, "vkEnumerateDeviceExtensionProperties"));
  const auto features2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(get(instance, "vkGetPhysicalDeviceFeatures2"));
  if (!extensions || !features2) return true;  // not known: the renderer finds out
  bool there = p.apiVersion >= VK_API_VERSION_1_2;
  uint32_t count = 0;
  if (!there && extensions(device, nullptr, &count, nullptr) == VK_SUCCESS) {
    std::vector<VkExtensionProperties> list(count);
    if (extensions(device, nullptr, &count, list.data()) < VK_SUCCESS) return true;
    for (const VkExtensionProperties& e : list) there |= std::strcmp(e.extensionName, VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME) == 0;
  }
  if (!there) return false;
  VkPhysicalDeviceBufferDeviceAddressFeatures addresses{};
  addresses.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES;
  VkPhysicalDeviceFeatures2 features{};
  features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  features.pNext = &addresses;
  features2(device, &features);
  return addresses.bufferDeviceAddress;
}
#endif

void QueryVulkan(bool details, Info& info) {
#if defined(__ANDROID__)
  info.cannot_draw = true;  // until a device says otherwise
#endif
#if defined(__APPLE__)
  // macOS: the Vulkan loader built with the SDK, beside the game (MoltenVK behind it). The renderer points the loader
  // at the MoltenVK manifest the build stages (backend.cpp) only later: this probe runs first, so it does the same, or
  // it finds no GPU and the first start picks the lowest preset (2026-12-21: "Baja", 480p, on an M5).
  const std::filesystem::path exe_folder = rex::filesystem::GetExecutableFolder();
  if (const char* set = std::getenv("VK_DRIVER_FILES"); !set || !*set) {
    const std::filesystem::path icd = exe_folder / "vulkan/share/vulkan/icd.d/MoltenVK_icd.json";
    std::error_code ec;
    if (std::filesystem::exists(icd, ec)) setenv("VK_DRIVER_FILES", icd.c_str(), 1);
  }
  void* library = dlopen((exe_folder / "vulkan/lib/libvulkan.1.dylib").c_str(), RTLD_NOW | RTLD_LOCAL);
  if (!library) library = dlopen("@rpath/libvulkan.1.dylib", RTLD_NOW | RTLD_LOCAL);
  if (!library) library = dlopen("libvulkan.1.dylib", RTLD_NOW | RTLD_LOCAL);
#else
  void* library = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
#endif
  if (!library) library = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
  if (!library) return;
  const auto get = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(library, "vkGetInstanceProcAddr"));
  const auto create = get ? reinterpret_cast<PFN_vkCreateInstance>(get(VK_NULL_HANDLE, "vkCreateInstance")) : nullptr;
  VkApplicationInfo app{};
  app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
  app.pApplicationName = "mk9-lauta";
  app.apiVersion = VK_API_VERSION_1_1;
  VkInstanceCreateInfo create_info{};
  create_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  create_info.pApplicationInfo = &app;
#if defined(__APPLE__)
  // MoltenVK is a portability driver: the loader lists it only to an instance that asks for those
  const char* const portability[] = {VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME};
  create_info.flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
  create_info.enabledExtensionCount = 1;
  create_info.ppEnabledExtensionNames = portability;
#endif
  VkInstance instance = VK_NULL_HANDLE;
  if (!create || create(&create_info, nullptr, &instance) != VK_SUCCESS || !instance) {
    dlclose(library);
    return;
  }
  const auto destroy = reinterpret_cast<PFN_vkDestroyInstance>(get(instance, "vkDestroyInstance"));
  const auto enumerate =
      reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(get(instance, "vkEnumeratePhysicalDevices"));
  const auto properties =
      reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(get(instance, "vkGetPhysicalDeviceProperties"));
  const auto properties2 =
      reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(get(instance, "vkGetPhysicalDeviceProperties2"));
  const auto memory =
      reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(get(instance, "vkGetPhysicalDeviceMemoryProperties"));
  uint32_t count = 0;
  std::vector<VkPhysicalDevice> devices;
  if (enumerate && properties && memory && enumerate(instance, &count, nullptr) >= VK_SUCCESS && count) {
    devices.resize(count);
    if (enumerate(instance, &count, devices.data()) < VK_SUCCESS) count = 0;
    devices.resize(count);
  }
  const std::string wanted = REXCVAR_GET(renut_gpu_adapter);
  constexpr uint32_t kScore[] = {0, 3, 4, 2, 1};  // other, integrated, discrete, virtual, CPU: plume's
  uint32_t best_score = 0;
  VkPhysicalDevice best = VK_NULL_HANDLE;
  VkPhysicalDeviceProperties chosen{};
  for (VkPhysicalDevice device : devices) {
    VkPhysicalDeviceProperties p{};
    properties(device, &p);
    if (uint32_t(p.deviceType) > 4) continue;
    const bool named = !wanted.empty() && wanted == p.deviceName;
    if (kScore[p.deviceType] > best_score || named) {
      best = device;
      chosen = p;
      best_score = kScore[p.deviceType];
      if (named) break;
    }
  }
#if defined(__ANDROID__)
  if (best != VK_NULL_HANDLE) info.cannot_draw = !CanDraw(get, instance, best, chosen);
#endif
  if (best != VK_NULL_HANDLE && chosen.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU) {
    info.gpu = chosen.deviceName;
    info.vendor = chosen.vendorID;
    info.uma = chosen.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    info.driver = chosen.driverVersion;
    info.vulkan_api = chosen.apiVersion;
    if (!info.uma) {
      VkPhysicalDeviceMemoryProperties m{};
      memory(best, &m);
      for (uint32_t i = 0; i < m.memoryHeapCount && i < VK_MAX_MEMORY_HEAPS; ++i) {
        if (m.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) info.vram = std::max(info.vram, m.memoryHeaps[i].size);
      }
    }
    // the driver's own name for itself (Vulkan 1.2 on the device)
    if (details && properties2 && chosen.apiVersion >= VK_API_VERSION_1_2) {
      VkPhysicalDeviceDriverProperties driver{};
      driver.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES;
      VkPhysicalDeviceProperties2 p2{};
      p2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
      p2.pNext = &driver;
      properties2(best, &p2);
      info.vulkan_driver = std::string(driver.driverName);
      if (driver.driverInfo[0]) info.vulkan_driver += std::string(", ") + driver.driverInfo;
    }
  }
  if (destroy) destroy(instance, nullptr);
  dlclose(library);
}
#endif

}  // namespace

Info Detect([[maybe_unused]] bool d3d12) {
#if !defined(_WIN32)
  // mk9-lauta (2026-12-25): asked once in the process's life, before the renderer draws. A Vulkan instance made and
  // destroyed beside the renderer's, as the first start's screen did (first_run_ui.cpp), locked both inside the
  // emulator's driver one start in ten: a black screen with sound. Nothing to try with a phone's.
  static const Info known = [] {
    Info info;
#if defined(__APPLE__)
    uint64_t ram = 0;
    size_t ram_size = sizeof(ram);
    if (sysctlbyname("hw.memsize", &ram, &ram_size, nullptr, 0) == 0) info.ram = ram;
#else
    struct sysinfo memory {};
    if (sysinfo(&memory) == 0) info.ram = uint64_t(memory.totalram) * (memory.mem_unit ? memory.mem_unit : 1);
#endif
    info.threads = std::thread::hardware_concurrency();
    QueryVulkan(true, info);
    return info;
  }();
  return known;
#else
  Info info;
  MEMORYSTATUSEX memory{sizeof(memory)};
  if (GlobalMemoryStatusEx(&memory)) info.ram = memory.ullTotalPhys;
  info.threads = std::thread::hardware_concurrency();
  IDXGIFactory1* factory = nullptr;
  if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)))) {
    IDXGIAdapter1* adapter = nullptr;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
      DXGI_ADAPTER_DESC1 desc{};
      adapter->GetDesc1(&desc);
      adapter->Release();
      if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;  // Microsoft's Basic Render Driver
      info.gpu = Utf8(desc.Description);
      info.vendor = desc.VendorId;
      info.vram = desc.DedicatedVideoMemory;
      if (d3d12) {
        IDXGIAdapter1* again = nullptr;  // the one released above, asked for once more
        if (SUCCEEDED(factory->EnumAdapters1(i, &again)) && again) {
          QueryD3D12(again, info);
          again->Release();
        }
      }
      break;
    }
    factory->Release();
  }
  return info;
#endif
}

std::string ChoosePreset(const Info& info) {
  const std::string gpu = Lower(info.gpu);
  if (info.ram && info.ram <= 4 * kGB + kGB / 2) return "Muy baja";  // 4 GB PCs: the memory, before anything
#if defined(__ANDROID__)
  // mk9-lauta (2026-12-16): a phone's GPU, by its family (unmeasured ones on the low side): the flagships' at the
  // console's 720p, the upper middle at 540p, the rest at 480p; all of them less, by themselves, where it is too much
  // (phone_quality.h). A name of none of these (the emulator's) goes on as a PC's.
  const auto model = [&](const char* prefix) {  // the number after the prefix (Adreno (TM) 642L -> 642), -1 if absent
    const size_t at = gpu.find(prefix);
    return at == std::string::npos ? -1 : std::atoi(gpu.c_str() + at + std::strlen(prefix));
  };
  int adreno = model("adreno (tm) ");
  if (adreno < 0) adreno = model("adreno ");
  if (adreno >= 0) {
    if (adreno >= 800 || adreno == 725 || (adreno >= 730 && adreno < 800) || adreno == 650 || adreno == 660 ||
        adreno == 690)
      return "Consola";  // Snapdragon 865 / 888 / 8 Gen 1 and later, 7+ Gen 2
    if (adreno == 630 || (adreno >= 640 && adreno <= 644) || adreno == 662 || (adreno >= 710 && adreno < 730))
      return "Baja";     // Snapdragon 845, 855, 778G / 780G, 7 Gen 1 to 3, 6 Gen 1
    return "Muy baja";   // Adreno 5xx and 610 to 620
  }
  int mali = model("mali-g");
  if (mali < 0) mali = model("immortalis-g");
  if (Has(gpu, "immortalis") || Has(gpu, "xclipse 9") || mali >= 700 || Has(gpu, "-ultra") || Has(gpu, "-premium"))
    return "Consola";  // Dimensity 9000 and later, Exynos 2200 and later, Tensor G2 and later
  if (Has(gpu, "xclipse") || Has(gpu, "-pro") || mali == 77 || mali == 78 || mali == 68 || (mali >= 610 && mali < 700))
    return "Baja";
  if (mali >= 0 || Has(gpu, "mali") || Has(gpu, "powervr")) return "Muy baja";  // Mali-G52/G57/G76 and older
#endif
  // integrated graphics, by the name (an APU's memory set aside by the firmware can be several GB: not a measure)
  if (info.vendor == 0x8086 && !Has(gpu, "arc")) {
    return Has(gpu, "iris") ? "Baja" : "Muy baja";  // UHD / HD Graphics: Celeron, Pentium and older Core laptops
  }
  if (info.vendor == 0x1002 && !Has(gpu, "rx ") && !Has(gpu, "pro w") && !Has(gpu, "radeon vii")) {
    // the RDNA 2/3 APUs (Radeon 660M to 890M) draw like the console; the Vega ones ("Radeon Graphics") less
    for (const char* rdna : {"660m", "680m", "740m", "760m", "780m", "880m", "890m", "8050s", "8060s"}) {
      if (Has(gpu, rdna)) return "Consola";
    }
    return "Baja";
  }
  // Apple silicon (its GPU shares the Mac's memory, so no memory of its own to go by): 1080p, with the dynamic
  // resolution as the safety net
  if (info.vendor == 0x106B) return "Alta";
  // a graphics card of its own
  if (info.vram >= 6 * kGB) return "Alta";
  if (info.vram >= 2 * kGB) return "Consola";
  return "Baja";
}

#if defined(__ANDROID__)
// mk9-lauta (2026-12-25): how much a phone saves memory: by what it has (the kernel holds some back: one of 4 GB says
// 3.7, one of 6 some 5.5), and one step more for each time Android ended the game for its memory (mk9_start_guard.h).
// What the player set stays.
void SaveMemory(const Info& info) {
  constexpr int kSteps = 4;
  int step = !info.ram ? 0 : info.ram <= 13 * kGB / 4 ? 3 : info.ram <= 9 * kGB / 2 ? 2 : info.ram <= 13 * kGB / 2 ? 1 : 0;
  const int asked = mk9::start_guard::MemorySaving();
  step = std::min(step + asked, kSteps);
  if (!step) return;
  static constexpr struct {
    const char* name;
    const char* values[kSteps];
  } kSavings[] = {
      {"banjo_renut_memory_policy", {"true", "true", "true", "true"}},
      {"banjo_renut_stream_cache_mb", {"64", "48", "32", "32"}},
      // the textures of the screens before kept (a fight's own always are)
      {"mk9_textures_cap_mb", {"256", "192", "128", "96"}},
      // the largest level of the large ones left out
      {"mk9_textures_half", {"0", "1024", "512", "256"}},
      {"mk9_prebuild_keep", {"0", "0", "0", "0"}},
  };
  for (const auto& saving : kSavings) {
    if (!rex::cvar::HasNonDefaultValue(saving.name)) rex::cvar::SetFlagByName(saving.name, saving.values[step - 1]);
  }
  REXLOG_INFO("[hardware] {} MB of RAM: the renderer saves memory, step {} of {}{}", info.ram >> 20, step, kSteps,
              asked ? " (Android ended the game for its memory before)" : "");
}

std::string PhoneName() {
  const auto prop = [](const char* name) {
    char value[PROP_VALUE_MAX] = {};
    __system_property_get(name, value);
    return std::string(value);
  };
  std::string chip = prop("ro.soc.manufacturer");
  chip += (chip.empty() ? "" : " ") + prop("ro.soc.model");  // Android 12 and later
  if (prop("ro.soc.model").empty()) chip = prop("ro.board.platform");
  return fmt::format("{} {} ({}), Android {} (API {})", prop("ro.product.manufacturer"), prop("ro.product.model"), chip,
                     prop("ro.build.version.release"), prop("ro.build.version.sdk"));
}

void LogPhone() { REXLOG_INFO("[hardware] phone: {}", PhoneName()); }
#endif

void ApplyDefaults() {
  const bool chosen = !REXCVAR_GET(mk9_preset_detected).empty();
  const Info info = Detect(true);
#if defined(__ANDROID__)
  LogPhone();
#endif
  REXLOG_INFO("[hardware] {} (vendor {:04X}, {} MB of its own), {} MB of RAM, {} threads", info.gpu, info.vendor,
              info.vram >> 20, info.ram >> 20, info.threads);
#if !defined(_WIN32)
  // Linux: Vulkan, the renderer's only graphics API there (nothing to choose)
  if (!info.gpu.empty()) {
    const uint32_t d = uint32_t(info.driver);
    // the driver's version: NVIDIA's in its own fields (10.8.8.6 bits), the others' as Vulkan's (VK_MAKE_VERSION)
    const std::string version = info.vendor == 0x10DE
                                    ? fmt::format("{}.{}.{}", d >> 22, (d >> 14) & 0xFF, (d >> 6) & 0xFF)
                                    : fmt::format("{}.{}.{}", d >> 22, (d >> 12) & 0x3FF, d & 0xFFF);
    REXLOG_INFO("[hardware] Vulkan {}.{}.{} there, {} memory, driver {}{}", VK_API_VERSION_MAJOR(info.vulkan_api),
                VK_API_VERSION_MINOR(info.vulkan_api), VK_API_VERSION_PATCH(info.vulkan_api),
                info.uma ? "unified" : "its own", version,
                info.vulkan_driver.empty() ? std::string() : " (" + info.vulkan_driver + ")");
  } else {
    REXLOG_WARN("[hardware] no Vulkan GPU on this PC (its driver missing?): the game needs one");
  }
  if (info.cannot_draw) REXLOG_WARN("[hardware] the renderer cannot draw with that GPU (it asks for Vulkan 1.1)");
  mk9::start_guard::Found(info.gpu, uint32_t(info.driver));  // mk9-lauta (2026-12-25)
#else
  if (info.d3d12) {
    REXLOG_INFO("[hardware] Direct3D 12 there: resource binding tier {}, resource heap tier {}, shader model {}.{}, {} "
                "memory, driver {}.{}.{}.{}",
                info.binding_tier, info.heap_tier, info.shader_model >> 4, info.shader_model & 0xF,
                info.uma ? "unified" : "its own", info.driver >> 48, (info.driver >> 32) & 0xFFFF,
                (info.driver >> 16) & 0xFFFF, info.driver & 0xFFFF);
  } else {
    REXLOG_WARN("[hardware] no Direct3D 12 device on it");
  }
#endif
  std::vector<std::pair<std::string, std::string>> values;
#if defined(__ANDROID__)
  SaveMemory(info);
#else
  // a PC with 6 GB or less: the renderer's memory policy (unless the player set it)
  if (info.ram && info.ram <= 6 * kGB && !rex::cvar::HasNonDefaultValue("banjo_renut_memory_policy")) {
    rex::cvar::SetFlagByName("banjo_renut_memory_policy", "true");
    rex::cvar::SetFlagByName("banjo_renut_stream_cache_mb", "64");
    REXLOG_INFO("[hardware] {} MB of RAM: the renderer saves memory (banjo_renut_memory_policy)", info.ram >> 20);
  }
#endif
  // mk9-lauta (2026-11-11): the graphics API, when the player has not chosen one (each start: a later release may
  // decide otherwise, and a choice in F2 is kept)
#if defined(_WIN32)
  if (!ApiChosen()) {
    if (const char* reason = VulkanReason(info)) {
      if (VulkanPresent()) {
        rex::cvar::SetFlagByName("renut_gpu_backend", "vulkan");
        REXLOG_INFO("[hardware] Vulkan for this PC ({}): F2 > Sistema > API gráfica changes it", reason);
      } else {
        REXLOG_WARN("[hardware] {}, where Vulkan would be better, but no Vulkan on this PC: Direct3D 12", reason);
      }
    }
  }
#endif
#if defined(__ANDROID__)
  // mk9-lauta (2026-12-25): the betas' settings drew what was chosen whether the phone could or not, and the fights went
  // slower with it: what keeps them at 60 is put on once (F2 has both)
  if (chosen && !REXCVAR_GET(mk9_phone_settings)) {
    values = {{"mk9_draw_mode", "auto"}, {"mk9_dynamic_resolution", "true"}, {"mk9_phone_settings", "true"}};
    for (const auto& [key, value] : values) rex::cvar::SetFlagByName(key, value);
    mk9::options_ui::SaveToConfig(values);
    REXLOG_INFO("[hardware] the settings of an earlier version: the resolution goes down by itself from now on");
  }
  if (!chosen) {
    values.emplace_back("mk9_phone_settings", "true");
    rex::cvar::SetFlagByName("mk9_phone_settings", "true");
  }
  // mk9-lauta (2026-12-26, issue #50): the versions before offered it (options_ui.cpp), and on a Mali it closed the game
  // on every start
  if (rex::cvar::GetFlagByName("sa2_renut_msaa") != "0") {
    REXLOG_INFO("[hardware] sa2_renut_msaa was {}: off, a phone draws without it", rex::cvar::GetFlagByName("sa2_renut_msaa"));
    rex::cvar::SetFlagByName("sa2_renut_msaa", "0");
    mk9::options_ui::SaveToConfig({{"sa2_renut_msaa", "0"}});
  }
#endif
  if (chosen) return;
  const std::string preset = ChoosePreset(info);
  if (const auto* preset_values = mk9::options_ui::PresetValues(preset)) {
    for (const auto& [key, value] : *preset_values) {
      rex::cvar::SetFlagByName(key, value);
      values.emplace_back(key, value);
    }
  }
  values.emplace_back("mk9_preset_detected", preset);
  rex::cvar::SetFlagByName("mk9_preset_detected", preset);
  // mk9-lauta (2026-11-11, F3): the first start's steps show until finished or skipped (first_run_ui.h); the players
  // of earlier releases have mk9_preset_detected already and never see them
  values.emplace_back("mk9_first_run_done", "false");
  rex::cvar::SetFlagByName("mk9_first_run_done", "false");
  mk9::options_ui::SaveToConfig(values);
#if defined(__ANDROID__)
  REXLOG_INFO("[hardware] first start: quality preset \"{}\" for this phone (F2 changes it)", preset);
#else
  REXLOG_INFO("[hardware] first start: quality preset \"{}\" for this PC (F2 changes it)", preset);
#endif
}

}  // namespace mk9::hardware
