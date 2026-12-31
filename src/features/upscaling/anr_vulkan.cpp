// VK_KHR_cooperative_matrix for ANR on Proton's vkd3d-proton; anr_vulkan.hpp describes why.
#include "features/upscaling/anr_vulkan.hpp"

#include "log.hpp"

#include <Windows.h>
#include <d3d12.h>
#include <MinHook.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace phantom_fx::anr_vulkan
{
namespace
{
// Vulkan's ABI for what the hook touches, without the SDK's Vulkan headers.
struct VkPhysicalDeviceFeatures
{
    std::uint32_t bits[55];
};
struct VkPhysicalDeviceFeatures2
{
    std::uint32_t sType;
    void* pNext;
    VkPhysicalDeviceFeatures features;
};
struct VkPhysicalDeviceCooperativeMatrixFeaturesKHR
{
    std::uint32_t sType;
    void* pNext;
    std::uint32_t cooperativeMatrix;
    std::uint32_t cooperativeMatrixRobustBufferAccess;
};
struct VkDeviceCreateInfo
{
    std::uint32_t sType;
    const void* pNext;
    std::uint32_t flags;
    std::uint32_t queueCreateInfoCount;
    const void* pQueueCreateInfos;
    std::uint32_t enabledLayerCount;
    const char* const* ppEnabledLayerNames;
    std::uint32_t enabledExtensionCount;
    const char* const* ppEnabledExtensionNames;
    const void* pEnabledFeatures;
};
static_assert(offsetof(VkPhysicalDeviceFeatures2, features) == 16 && offsetof(VkDeviceCreateInfo, ppEnabledExtensionNames) == 56
        && offsetof(VkDeviceCreateInfo, pEnabledFeatures) == 64,
    "Vulkan's x64 layout");

constexpr std::uint32_t CooperativeMatrixFeaturesType = 1000506000;
constexpr const char* CooperativeMatrix = "VK_KHR_cooperative_matrix";
// vkd3d-proton's ID3D12DXVKInteropDevice.
constexpr GUID InteropId{0x39da4e09, 0xbd1c, 0x4198, {0x9f, 0xae, 0x86, 0xbb, 0xe3, 0xbe, 0x41, 0xfd}};
constexpr HRESULT InvalidArgument = static_cast<HRESULT>(0x80070057);

using GetInstanceProcAddr = void* (*)(void* instance, const char* name);
using CreateDevice = std::int32_t (*)(void* physicalDevice, const VkDeviceCreateInfo* createInfo, const void* allocator, void** device);
using GetDeviceExtensions = HRESULT (*)(void* interop, std::uint32_t* count, const char** extensions);
using GetDeviceFeatures = HRESULT (*)(void* interop, const void** features);

GetInstanceProcAddr originalGipa{};
CreateDevice originalCreateDevice{};
GetDeviceExtensions originalGetDeviceExtensions{};
GetDeviceFeatures originalGetDeviceFeatures{};

const char* const cooperativeMatrixName = CooperativeMatrix;
// The feature chain handed to ANR, over vkd3d-proton's own.
VkPhysicalDeviceFeatures2 featuresWithCooperativeMatrix{};
VkPhysicalDeviceCooperativeMatrixFeaturesKHR reportedCooperativeMatrix{};

bool installed{};
bool needReport{};     // The extension was added to the device
void* interopDevice{}; // vkd3d-proton's interface of the game's Direct3D 12 device

template<class Function>
bool hook(void* target, void* detour, Function& original, const char* what)
{
    if (!target)
    {
        log(std::string("ANR: ") + what + " is missing from Vulkan.");
        return false;
    }

    auto status = MH_CreateHook(target, detour, reinterpret_cast<void**>(&original));
    if (status == MH_OK) status = MH_EnableHook(target);
    if (status != MH_OK)
    {
        log(std::string("ANR: hooking ") + what + " failed (" + MH_StatusToString(status) + ").");
        return false;
    }

    return true;
}

std::int32_t createDevice(void* physicalDevice, const VkDeviceCreateInfo* createInfo, const void* allocator, void** device)
{
    if (!createInfo || !device || !originalCreateDevice) return originalCreateDevice(physicalDevice, createInfo, allocator, device);
    log("ANR: vkd3d-proton is creating its Vulkan device.");

    std::vector<const char*> extensions;
    extensions.reserve(createInfo->enabledExtensionCount + 1);
    for (std::uint32_t i = 0; i < createInfo->enabledExtensionCount; ++i) extensions.push_back(createInfo->ppEnabledExtensionNames[i]);
    if (std::find_if(extensions.begin(), extensions.end(), [](const char* name) { return std::strcmp(name, CooperativeMatrix) == 0; }) != extensions.end())
    {
        log("ANR: vkd3d-proton's device already has VK_KHR_cooperative_matrix.");
        return originalCreateDevice(physicalDevice, createInfo, allocator, device);
    }
    extensions.push_back(cooperativeMatrixName);

    VkDeviceCreateInfo modified = *createInfo;
    modified.enabledExtensionCount = static_cast<std::uint32_t>(extensions.size());
    modified.ppEnabledExtensionNames = extensions.data();
    VkPhysicalDeviceCooperativeMatrixFeaturesKHR cooperative{CooperativeMatrixFeaturesType, const_cast<void*>(createInfo->pNext), 1u, 0u};
    modified.pNext = &cooperative;

    const auto result = originalCreateDevice(physicalDevice, &modified, allocator, device);
    if (result == 0)
    {
        needReport = true;
        log("ANR: added VK_KHR_cooperative_matrix to vkd3d-proton's device.");
        return 0;
    }

    // Another GPU or driver may refuse it; the device is then vkd3d-proton's own again.
    needReport = false;
    const auto fallback = originalCreateDevice(physicalDevice, createInfo, allocator, device);
    if (fallback == 0) log("ANR: vkd3d-proton refused VK_KHR_cooperative_matrix (" + std::to_string(result) + "); ANR may not run.");
    return fallback;
}

void* getInstanceProcAddr(void* instance, const char* name)
{
    if (name && std::strcmp(name, "vkCreateDevice") == 0 && originalCreateDevice) return reinterpret_cast<void*>(&createDevice);
    return originalGipa(instance, name);
}

HRESULT getDeviceExtensions(void* interop, std::uint32_t* count, const char** extensions)
{
    if (interop != interopDevice || !needReport) return originalGetDeviceExtensions(interop, count, extensions);

    std::uint32_t own{};
    const auto result = originalGetDeviceExtensions(interop, &own, nullptr);
    if (FAILED(result) || !count) return result;

    if (!extensions)
    {
        *count = own + 1;
        return S_OK;
    }
    if (*count < own + 1) return InvalidArgument;

    const auto filled = originalGetDeviceExtensions(interop, &own, extensions);
    if (FAILED(filled)) return filled;
    extensions[own] = cooperativeMatrixName;
    *count = own + 1;
    return S_OK;
}

HRESULT getDeviceFeatures(void* interop, const void** features)
{
    if (interop != interopDevice || !needReport) return originalGetDeviceFeatures(interop, features);

    const void* own{};
    const auto result = originalGetDeviceFeatures(interop, &own);
    if (FAILED(result) || !own || !features) return result;

    const auto base = static_cast<const VkPhysicalDeviceFeatures2*>(own);
    featuresWithCooperativeMatrix = *base;
    reportedCooperativeMatrix = {CooperativeMatrixFeaturesType, base->pNext, 1u, 0u};
    featuresWithCooperativeMatrix.pNext = &reportedCooperativeMatrix;
    *features = &featuresWithCooperativeMatrix;
    return S_OK;
}

void releaseInterop(void* interop)
{
    void** vtable = *reinterpret_cast<void***>(interop);
    reinterpret_cast<std::uint32_t (*)(void*)>(vtable[2])(interop);
}

bool underWine()
{
    const auto ntdll = GetModuleHandleW(L"ntdll.dll");
    return ntdll && GetProcAddress(ntdll, "wine_get_version");
}
}

bool install() noexcept
{
    if (installed) return true;
    if (!underWine())
    {
        log("ANR: not under Wine; vkd3d-proton's Vulkan device is left as it is.");
        return false;
    }

    HMODULE vulkan = GetModuleHandleW(L"vulkan-1.dll");
    if (!vulkan) vulkan = LoadLibraryW(L"vulkan-1.dll");
    const auto gipa = reinterpret_cast<void*>(vulkan ? GetProcAddress(vulkan, "vkGetInstanceProcAddr") : nullptr);
    const auto create = reinterpret_cast<void*>(vulkan ? GetProcAddress(vulkan, "vkCreateDevice") : nullptr);
    if (!gipa || !create)
    {
        log("ANR: vulkan-1.dll's functions are missing; vkd3d-proton's device is left as it is.");
        return false;
    }

    if (!hook(create, reinterpret_cast<void*>(&createDevice), originalCreateDevice, "vkCreateDevice")
        || !hook(gipa, reinterpret_cast<void*>(&getInstanceProcAddr), originalGipa, "vkGetInstanceProcAddr"))
        return false;

    installed = true;
    return true;
}

void attach(ID3D12Device* device) noexcept
{
    if (!installed || !device) return;

    if (!needReport)
    {
        log("ANR: vkd3d-proton's device was not given VK_KHR_cooperative_matrix.");
        return;
    }

    void* interop{};
    if (FAILED(device->QueryInterface(InteropId, &interop)) || !interop)
    {
        log("ANR: the Direct3D 12 device is not vkd3d-proton's.");
        return;
    }

    void** vtable = *reinterpret_cast<void***>(interop);
    if (!originalGetDeviceExtensions
        && !hook(vtable[5], reinterpret_cast<void*>(&getDeviceExtensions), originalGetDeviceExtensions, "GetDeviceExtensions"))
    {
        releaseInterop(interop);
        return;
    }
    if (!originalGetDeviceFeatures
        && !hook(vtable[6], reinterpret_cast<void*>(&getDeviceFeatures), originalGetDeviceFeatures, "GetDeviceFeatures"))
    {
        releaseInterop(interop);
        return;
    }
    interopDevice = interop;
    releaseInterop(interop);
}

void detach() noexcept
{
    interopDevice = nullptr;
    needReport = false;
}
}
