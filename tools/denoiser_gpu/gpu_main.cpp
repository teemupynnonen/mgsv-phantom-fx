// Runs the real sun shadow denoisers on the GPU and writes, for each scenario, a frame of truth | one ray | FFX | SIGMA
// and the numbers beside them. The shadows are traced on the CPU (the same scene as tools/denoiser_compare); the
// denoisers are the shaders themselves: master's FidelityFX HLSL and NRD 4.18's SIGMA SPIR-V, both on Vulkan compute.
// README.md has the build and the options.
#include "common.hpp"
#include "png.hpp"
#include "scene.hpp"

#include <NRD.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using namespace denoiser_compare;

#ifndef FFX_TEMPORAL_SPV
#define FFX_TEMPORAL_SPV "ffx_temporal.spv"
#endif
#ifndef FFX_FILTER_SPV
#define FFX_FILTER_SPV "ffx_filter.spv"
#endif

namespace
{
constexpr float NearPlane = 0.05f, FarPlane = 500.0f;

// ---- Vulkan plumbing ----

#define VK(x) checkVk((x), #x, __FILE__, __LINE__)

void checkVk(VkResult r, const char* what, const char* file, int line)
{
    if (r == VK_SUCCESS) return;
    std::fprintf(stderr, "%s failed (%d) at %s:%d\n", what, static_cast<int>(r), file, line);
    std::exit(1);
}

std::uint32_t alignUp(std::uint32_t v, std::uint32_t a) { return (v + a - 1) / a * a; }

struct Gpu
{
    VkInstance instance{};
    VkPhysicalDevice physical{};
    VkDevice device{};
    VkQueue queue{};
    std::uint32_t family{};
    VkCommandPool commandPool{};
    VkCommandBuffer command{};
    VkFence fence{};
    VkPhysicalDeviceMemoryProperties memory{};
    VkPhysicalDeviceFeatures features{};
    std::uint32_t minUniformAlignment{256};
    std::string deviceName;
    VkQueryPool queryPool{};
    bool timestamps{};
    float timestampPeriod{1.0f};
};

const char* deviceTypeName(VkPhysicalDeviceType t)
{
    switch (t)
    {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return "discrete";
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return "integrated";
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return "virtual";
    case VK_PHYSICAL_DEVICE_TYPE_CPU: return "CPU";
    default: return "other";
    }
}

int deviceRank(VkPhysicalDeviceType t)
{
    switch (t)
    {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return 0;
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return 1;
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return 2;
    case VK_PHYSICAL_DEVICE_TYPE_OTHER: return 3;
    case VK_PHYSICAL_DEVICE_TYPE_CPU: return 4;
    default: return 5;
    }
}

void init(Gpu& g, const std::string& deviceFilter)
{
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "denoiser_gpu";
    app.apiVersion = VK_API_VERSION_1_2;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    VK(vkCreateInstance(&ici, nullptr, &g.instance));

    std::uint32_t count = 0;
    VK(vkEnumeratePhysicalDevices(g.instance, &count, nullptr));
    std::vector<VkPhysicalDevice> devices(count);
    VK(vkEnumeratePhysicalDevices(g.instance, &count, devices.data()));
    struct Candidate
    {
        VkPhysicalDevice device;
        VkPhysicalDeviceType type;
        std::uint32_t family;
        std::string name;
        int rank;
    };
    std::vector<Candidate> candidates;
    for (VkPhysicalDevice d : devices)
    {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(d, &props);
        std::uint32_t families = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(d, &families, nullptr);
        std::vector<VkQueueFamilyProperties> q(families);
        vkGetPhysicalDeviceQueueFamilyProperties(d, &families, q.data());
        std::uint32_t computeFamily = UINT32_MAX;
        for (std::uint32_t i = 0; i < families; ++i)
            if ((q[i].queueFlags & VK_QUEUE_COMPUTE_BIT) && computeFamily == UINT32_MAX) computeFamily = i;
        if (computeFamily == UINT32_MAX) continue;
        const bool nameOk = deviceFilter.empty() || std::string(props.deviceName).find(deviceFilter) != std::string::npos;
        std::printf("Vulkan device: %s (%s)%s\n", props.deviceName, deviceTypeName(props.deviceType), nameOk ? "" : " [not selected by --device]");
        if (nameOk) candidates.push_back({d, props.deviceType, computeFamily, props.deviceName, deviceRank(props.deviceType)});
    }
    if (candidates.empty())
    {
        std::fprintf(stderr, "No Vulkan device with a compute queue%s%s\n", deviceFilter.empty() ? "" : " matching '", deviceFilter.c_str());
        std::exit(1);
    }
    const auto best = std::min_element(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.rank < b.rank; });
    g.physical = best->device;
    g.family = best->family;
    g.deviceName = best->name;

    vkGetPhysicalDeviceFeatures(g.physical, &g.features);
    VkPhysicalDeviceFeatures want{};
    want.shaderStorageImageExtendedFormats = g.features.shaderStorageImageExtendedFormats;
    want.shaderStorageImageReadWithoutFormat = g.features.shaderStorageImageReadWithoutFormat;
    want.shaderStorageImageWriteWithoutFormat = g.features.shaderStorageImageWriteWithoutFormat;
    float priority = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = g.family;
    qci.queueCount = 1;
    qci.pQueuePriorities = &priority;
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.pEnabledFeatures = &want;
    VK(vkCreateDevice(g.physical, &dci, nullptr, &g.device));
    vkGetDeviceQueue(g.device, g.family, 0, &g.queue);
    vkGetPhysicalDeviceMemoryProperties(g.physical, &g.memory);

    VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpci.queueFamilyIndex = g.family;
    VK(vkCreateCommandPool(g.device, &cpci, nullptr, &g.commandPool));
    VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cbai.commandPool = g.commandPool;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = 1;
    VK(vkAllocateCommandBuffers(g.device, &cbai, &g.command));
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VK(vkCreateFence(g.device, &fci, nullptr, &g.fence));

    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(g.physical, &props);
    g.minUniformAlignment = props.limits.minUniformBufferOffsetAlignment;
    g.timestampPeriod = props.limits.timestampPeriod;
    std::uint32_t families = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(g.physical, &families, nullptr);
    std::vector<VkQueueFamilyProperties> q(families);
    vkGetPhysicalDeviceQueueFamilyProperties(g.physical, &families, q.data());
    g.timestamps = q[g.family].timestampValidBits > 0 && props.limits.timestampPeriod > 0.0f;
    if (g.timestamps)
    {
        VkQueryPoolCreateInfo qpci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qpci.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qpci.queryCount = 4;
        if (vkCreateQueryPool(g.device, &qpci, nullptr, &g.queryPool) != VK_SUCCESS) g.timestamps = false;
    }
    std::printf("Selected device: %s (%s), GPU timestamps %s\n", g.deviceName.c_str(), deviceTypeName(props.deviceType),
        g.timestamps ? "on" : "off");
}

void timestamp(const Gpu& g, VkCommandBuffer cmd, std::uint32_t slot)
{
    if (g.timestamps) vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, g.queryPool, slot);
}

std::uint32_t memoryTypeOf(const Gpu& g, std::uint32_t bits, VkMemoryPropertyFlags want)
{
    for (std::uint32_t i = 0; i < g.memory.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (g.memory.memoryTypes[i].propertyFlags & want) == want) return i;
    std::fprintf(stderr, "No memory type for the request\n");
    std::exit(1);
}

struct Buffer
{
    VkBuffer buffer{};
    VkDeviceMemory memory{};
    VkDeviceSize size{};
    std::uint8_t* map{};
};

Buffer makeBuffer(const Gpu& g, VkDeviceSize size, VkBufferUsageFlags usage)
{
    Buffer b;
    b.size = size;
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = size;
    bci.usage = usage | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VK(vkCreateBuffer(g.device, &bci, nullptr, &b.buffer));
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(g.device, b.buffer, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = memoryTypeOf(g, req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VK(vkAllocateMemory(g.device, &ai, nullptr, &b.memory));
    VK(vkBindBufferMemory(g.device, b.buffer, b.memory, 0));
    VK(vkMapMemory(g.device, b.memory, 0, VK_WHOLE_SIZE, 0, reinterpret_cast<void**>(&b.map)));
    std::memset(b.map, 0, static_cast<std::size_t>(size));
    return b;
}

void destroy(const Gpu& g, Buffer& b)
{
    if (b.buffer) vkDestroyBuffer(g.device, b.buffer, nullptr);
    if (b.memory) vkFreeMemory(g.device, b.memory, nullptr);
    b = {};
}

struct Image
{
    VkImage image{};
    VkDeviceMemory memory{};
    VkImageView view{};
    VkFormat format{VK_FORMAT_UNDEFINED};
    std::uint32_t w{}, h{};
    bool initialized{};
};

Image makeImage(const Gpu& g, std::uint32_t w, std::uint32_t h, VkFormat format, bool storage, bool sampled = true)
{
    Image im;
    im.w = w;
    im.h = h;
    im.format = format;
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = format;
    ici.extent = {w, h, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (sampled) ici.usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
    if (storage) ici.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VK(vkCreateImage(g.device, &ici, nullptr, &im.image));
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(g.device, im.image, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = memoryTypeOf(g, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VK(vkAllocateMemory(g.device, &ai, nullptr, &im.memory));
    VK(vkBindImageMemory(g.device, im.image, im.memory, 0));
    VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = im.image;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = format;
    vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VK(vkCreateImageView(g.device, &vci, nullptr, &im.view));
    return im;
}

VkFormat formatOf(const Gpu& g, nrd::Format f, bool forStorage)
{
    const auto storageOk = [&](VkFormat v) {
        VkFormatProperties p{};
        vkGetPhysicalDeviceFormatProperties(g.physical, v, &p);
        return (p.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) != 0;
    };
    const auto promote = [&](VkFormat half, VkFormat full) { return forStorage && !storageOk(half) ? full : half; };
    switch (f)
    {
    case nrd::Format::R8_UNORM: return VK_FORMAT_R8_UNORM;
    case nrd::Format::RG8_UNORM: return VK_FORMAT_R8G8_UNORM;
    case nrd::Format::RGBA8_UNORM: return VK_FORMAT_R8G8B8A8_UNORM;
    case nrd::Format::R16_SFLOAT: return promote(VK_FORMAT_R16_SFLOAT, VK_FORMAT_R32_SFLOAT);
    case nrd::Format::RG16_SFLOAT: return promote(VK_FORMAT_R16G16_SFLOAT, VK_FORMAT_R32G32_SFLOAT);
    case nrd::Format::RGBA16_SFLOAT: return promote(VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT);
    case nrd::Format::R32_UINT: return VK_FORMAT_R32_UINT;
    case nrd::Format::R32_SFLOAT: return VK_FORMAT_R32_SFLOAT;
    case nrd::Format::R10_G10_B10_A2_UNORM: return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    default: std::fprintf(stderr, "NRD format %u not mapped\n", static_cast<unsigned>(f)); std::exit(1);
    }
}

struct DescriptorBinding
{
    std::uint32_t binding;
    VkDescriptorType type;
    std::uint32_t count{1};
    const VkSampler* immutable{};
};

VkDescriptorSetLayout makeSetLayout(const Gpu& g, const std::vector<DescriptorBinding>& bindings)
{
    std::vector<VkDescriptorSetLayoutBinding> b;
    for (const auto& e : bindings)
    {
        VkDescriptorSetLayoutBinding x{};
        x.binding = e.binding;
        x.descriptorType = e.type;
        x.descriptorCount = e.count;
        x.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        x.pImmutableSamplers = e.immutable;
        b.push_back(x);
    }
    VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    ci.bindingCount = static_cast<std::uint32_t>(b.size());
    ci.pBindings = b.data();
    VkDescriptorSetLayout layout{};
    VK(vkCreateDescriptorSetLayout(g.device, &ci, nullptr, &layout));
    return layout;
}

VkDescriptorPool makePool(const Gpu& g, std::uint32_t maxSets, const std::vector<std::pair<VkDescriptorType, std::uint32_t>>& totals)
{
    std::vector<VkDescriptorPoolSize> sizes;
    for (const auto& t : totals) sizes.push_back({t.first, t.second});
    VkDescriptorPoolCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    ci.maxSets = maxSets;
    ci.poolSizeCount = static_cast<std::uint32_t>(sizes.size());
    ci.pPoolSizes = sizes.data();
    VkDescriptorPool pool{};
    VK(vkCreateDescriptorPool(g.device, &ci, nullptr, &pool));
    return pool;
}

VkDescriptorSet allocateSet(const Gpu& g, VkDescriptorPool pool, VkDescriptorSetLayout layout)
{
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = pool;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &layout;
    VkDescriptorSet set{};
    VK(vkAllocateDescriptorSets(g.device, &ai, &set));
    return set;
}

VkShaderModule makeShader(const Gpu& g, const std::string& path)
{
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f)
    {
        std::fprintf(stderr, "Cannot open shader %s\n", path.c_str());
        std::exit(1);
    }
    const std::size_t bytes = static_cast<std::size_t>(f.tellg());
    std::vector<std::uint32_t> code((bytes + 3) / 4);
    f.seekg(0);
    f.read(reinterpret_cast<char*>(code.data()), static_cast<std::streamsize>(bytes));
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = bytes;
    ci.pCode = code.data();
    VkShaderModule m{};
    VK(vkCreateShaderModule(g.device, &ci, nullptr, &m));
    return m;
}

VkPipeline makePipeline(const Gpu& g, VkShaderModule module, const char* entry, VkPipelineLayout layout)
{
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.module = module;
    ci.stage.pName = entry;
    ci.layout = layout;
    VkPipeline p{};
    VK(vkCreateComputePipelines(g.device, VK_NULL_HANDLE, 1, &ci, nullptr, &p));
    return p;
}

void barrier(const Gpu& g, VkCommandBuffer cmd, VkPipelineStageFlags srcStage, VkAccessFlags srcAccess, VkPipelineStageFlags dstStage, VkAccessFlags dstAccess)
{
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = srcAccess;
    mb.dstAccessMask = dstAccess;
    vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 1, &mb, 0, nullptr, 0, nullptr);
}

void computeBarrier(const Gpu& g, VkCommandBuffer cmd)
{
    barrier(g, cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_UNIFORM_READ_BIT);
}

// ---- Camera matrices ----

struct Mat4
{
    double m[16]{}; // row-major
};

Mat4 identity()
{
    Mat4 r;
    r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0;
    return r;
}

Mat4 mul(const Mat4& a, const Mat4& b)
{
    Mat4 r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
        {
            double s = 0;
            for (int k = 0; k < 4; ++k) s += a.m[i * 4 + k] * b.m[k * 4 + j];
            r.m[i * 4 + j] = s;
        }
    return r;
}

Mat4 inverse(Mat4 a)
{
    Mat4 r = identity();
    for (int c = 0; c < 4; ++c)
    {
        int p = c;
        for (int row = c + 1; row < 4; ++row)
            if (std::abs(a.m[row * 4 + c]) > std::abs(a.m[p * 4 + c])) p = row;
        for (int k = 0; k < 4; ++k)
        {
            std::swap(a.m[c * 4 + k], a.m[p * 4 + k]);
            std::swap(r.m[c * 4 + k], r.m[p * 4 + k]);
        }
        const double s = a.m[c * 4 + c];
        for (int k = 0; k < 4; ++k)
        {
            a.m[c * 4 + k] /= s;
            r.m[c * 4 + k] /= s;
        }
        for (int row = 0; row < 4; ++row)
        {
            if (row == c) continue;
            const double f = a.m[row * 4 + c];
            for (int k = 0; k < 4; ++k)
            {
                a.m[row * 4 + k] -= f * a.m[c * 4 + k];
                r.m[row * 4 + k] -= f * r.m[c * 4 + k];
            }
        }
    }
    return r;
}

std::array<float, 16> columnMajor(const Mat4& m)
{
    std::array<float, 16> out{};
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col) out[col * 4 + row] = static_cast<float>(m.m[row * 4 + col]);
    return out;
}

Mat4 viewMatrix(const Camera& c)
{
    Mat4 v = identity();
    const auto row = [&](int r, Vec3 axis) {
        v.m[r * 4 + 0] = axis.x;
        v.m[r * 4 + 1] = axis.y;
        v.m[r * 4 + 2] = axis.z;
        v.m[r * 4 + 3] = -dot(c.eye, axis);
    };
    row(0, c.right);
    row(1, c.up);
    row(2, c.forward);
    return v;
}

Mat4 projectionMatrix(const Camera& c)
{
    Mat4 p;
    p.m[0] = 1.0 / c.tanX;
    p.m[5] = 1.0 / c.tanY;
    p.m[10] = -NearPlane / (FarPlane - NearPlane);
    p.m[11] = NearPlane * FarPlane / (FarPlane - NearPlane);
    p.m[14] = 1.0;
    return p;
}

struct CameraMats
{
    std::array<float, 16> viewToClip, viewToClipPrev, worldToView, worldToViewPrev;
    Mat4 viewProjection, viewProjectionPrev, viewProjectionInverse;
};

CameraMats cameraMats(const Frame& f)
{
    CameraMats m;
    const Mat4 vc = viewMatrix(f.camera), vp = projectionMatrix(f.camera);
    const Mat4 vcv = viewMatrix(f.previousCamera), vpv = projectionMatrix(f.previousCamera);
    m.viewProjection = mul(vp, vc);
    m.viewProjectionPrev = mul(vpv, vcv);
    m.viewProjectionInverse = inverse(m.viewProjection);
    m.viewToClip = columnMajor(vp);
    m.viewToClipPrev = columnMajor(vpv);
    m.worldToView = columnMajor(vc);
    m.worldToViewPrev = columnMajor(vcv);
    return m;
}

// ---- Shared upload / readback ----

float halfToFloat(std::uint16_t h)
{
    const std::uint32_t sign = static_cast<std::uint32_t>(h >> 15) << 31;
    const std::uint32_t exp = (h >> 10) & 0x1F;
    const std::uint32_t mant = h & 0x3FF;
    std::uint32_t bits;
    if (exp == 0)
    {
        if (mant == 0) bits = sign;
        else
        {
            float v = std::ldexp(static_cast<float>(mant), -24);
            v = h >> 15 ? -v : v;
            return v;
        }
    }
    else if (exp == 31) bits = sign | 0x7F800000u | (mant << 13);
    else bits = sign | ((exp + 112) << 23) | (mant << 13);
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

VkMappedMemoryRange mappedRange(const Buffer& b)
{
    VkMappedMemoryRange r{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
    r.memory = b.memory;
    r.offset = 0;
    r.size = VK_WHOLE_SIZE;
    return r;
}

// ---- FFX (master's shaders) ----

struct Ffx
{
    static constexpr int MaxSets = 4;
    VkDescriptorSetLayout setLayout{};
    VkPipelineLayout pipelineLayout{};
    VkPipeline temporal{}, filter{};
    std::vector<VkShaderModule> modules;
    VkDescriptorPool pool{};
    VkSampler nearest{}, linear{};

    Image depth, normal, velocity;
    Image reprojection, history, output;
    Image moments[2], depths[2];
    Buffer frameUbo, dispatchUbo, masks, tileMeta;
    int w{}, h{};

    void create(const Gpu& g, int width, int height)
    {
        w = width;
        h = height;
        VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sci.magFilter = sci.minFilter = VK_FILTER_NEAREST;
        sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VK(vkCreateSampler(g.device, &sci, nullptr, &nearest));

        const std::vector<DescriptorBinding> bindings{
            {2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER},
            {3, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER},
            {20, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE},
            {21, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE},
            {37, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE},
            {83, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER},
            {84, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER},
            {85, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE},
            {86, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE},
            {87, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2},
            {89, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2},
            {91, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE},
        };
        setLayout = makeSetLayout(g, bindings);
        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        plci.setLayoutCount = 1;
        plci.pSetLayouts = &setLayout;
        VK(vkCreatePipelineLayout(g.device, &plci, nullptr, &pipelineLayout));
        pool = makePool(g, MaxSets, {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2 * MaxSets}, {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 3 * MaxSets},
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 * MaxSets}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 7 * MaxSets}});

        VkShaderModule t = makeShader(g, FFX_TEMPORAL_SPV), f = makeShader(g, FFX_FILTER_SPV);
        modules = {t, f};
        temporal = makePipeline(g, t, "ClassifyShadowTiles", pipelineLayout);
        filter = makePipeline(g, f, "FilterShadows", pipelineLayout);

        depth = makeImage(g, w, h, VK_FORMAT_R32_SFLOAT, false);
        normal = makeImage(g, w, h, VK_FORMAT_R32G32B32A32_SFLOAT, false);
        velocity = makeImage(g, w, h, VK_FORMAT_R32G32B32A32_SFLOAT, false);
        reprojection = makeImage(g, w, h, VK_FORMAT_R32G32_SFLOAT, true);
        history = makeImage(g, w, h, VK_FORMAT_R32G32_SFLOAT, true);
        output = makeImage(g, w, h, VK_FORMAT_R32_SFLOAT, true);
        for (int i = 0; i < 2; ++i)
        {
            moments[i] = makeImage(g, w, h, VK_FORMAT_R32G32B32A32_SFLOAT, true);
            depths[i] = makeImage(g, w, h, VK_FORMAT_R32_SFLOAT, true);
        }
        frameUbo = makeBuffer(g, 32768, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        dispatchUbo = makeBuffer(g, 3 * 256, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        const std::size_t maskTiles = static_cast<std::size_t>((w + 7) / 8) * ((h + 3) / 4);
        masks = makeBuffer(g, maskTiles * 4 + 64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        const std::size_t metaTiles = static_cast<std::size_t>((w + 7) / 8) * ((h + 7) / 8);
        tileMeta = makeBuffer(g, metaTiles * 4 + 64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    }

    // One frame's inputs, descriptor sets, dispatches and readback copy; the output goes into the readback buffer at
    // `outOffset` (4 bytes a pixel).
    void record(const Gpu& g, VkCommandBuffer cmd, const Frame& f, int frameIndex, Buffer& staging, std::size_t& cursor,
        Buffer& readback, std::size_t outOffset, const CameraMats& m)
    {
        const int t = f.width, u = f.height;
        VK(vkResetDescriptorPool(g.device, pool, 0));

        // Depth: reversed-Z, 0 where the sky is.
        std::vector<float> depthData(static_cast<std::size_t>(t) * u, 0.0f);
        for (int y = 0; y < u; ++y)
            for (int x = 0; x < t; ++x)
                if (isReceiver(f, x, y))
                    depthData[static_cast<std::size_t>(y) * t + x] = NearPlane * (FarPlane / f.viewZ(x, y) - 1.0f) / (FarPlane - NearPlane);

        // Normals: 0.5 n + 0.5, 0 for the sky.
        std::vector<float> normalData(static_cast<std::size_t>(t) * u * 4, 0.0f);
        for (int y = 0; y < u; ++y)
            for (int x = 0; x < t; ++x)
                if (isReceiver(f, x, y))
                {
                    const Vec3 n = f.normal(x, y);
                    float* p = &normalData[(static_cast<std::size_t>(y) * t + x) * 4];
                    p[0] = 0.5f * n.x + 0.5f;
                    p[1] = 0.5f * n.y + 0.5f;
                    p[2] = 0.5f * n.z + 0.5f;
                    p[3] = 1.0f;
                }

        // The game's velocity for moving meshes: R 1 where one drew, B and A its pixel motion, 0.5 v + 0.5.
        std::vector<float> velocityData(static_cast<std::size_t>(t) * u * 4, 0.0f);
        for (int y = 0; y < u; ++y)
            for (int x = 0; x < t; ++x)
            {
                float* p = &velocityData[(static_cast<std::size_t>(y) * t + x) * 4];
                p[0] = 0.0f;
                p[1] = 0.0f;
                p[2] = 0.5f;
                p[3] = 0.5f;
                if (f.moving(x, y))
                {
                    const float dx = -f.motion(x, y).x * static_cast<float>(t);
                    const float dy = -f.motion(x, y).y * static_cast<float>(u);
                    p[0] = 1.0f;
                    p[2] = 0.5f + 0.5f * dx / 64.0f;
                    p[3] = 0.5f + 0.5f * dy / 64.0f;
                }
            }

        // The 8x4 ray masks: bit set where the ray reached the sun; off-screen pixels count lit.
        const int maskCols = (t + 7) / 8, maskRows = (u + 3) / 4;
        std::vector<std::uint32_t> maskData(static_cast<std::size_t>(maskCols) * maskRows, 0);
        for (int y = 0; y < maskRows * 4; ++y)
            for (int x = 0; x < maskCols * 8; ++x)
            {
                const bool lit = x >= t || y >= u || f.lit(x, y) > 0.5f;
                if (lit) maskData[static_cast<std::size_t>(y / 4) * maskCols + x / 8] |= 1u << ((y % 4) * 8 + (x % 8));
            }
        std::memcpy(masks.map, maskData.data(), maskData.size() * 4);

        uploadImage(g, cmd, depth, staging, cursor, depthData.data(), depthData.size() * 4);
        uploadImage(g, cmd, normal, staging, cursor, normalData.data(), normalData.size() * 4);
        uploadImage(g, cmd, velocity, staging, cursor, velocityData.data(), velocityData.size() * 4);
        const auto ensureGeneral = [&](Image& im) {
            if (im.initialized) return;
            VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            b.srcAccessMask = 0;
            b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = im.image;
            b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
            im.initialized = true;
        };
        for (Image* im : {&reprojection, &history, &output, &moments[0], &moments[1], &depths[0], &depths[1]}) ensureGeneral(*im);
        barrier(g, cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);

        // Frame constants.
        std::memset(frameUbo.map, 0, 32768);
        const auto putMat = [&](std::size_t off, const Mat4& mat) {
            const auto cols = columnMajor(mat);
            std::memcpy(frameUbo.map + off, cols.data(), 64);
        };
        const auto putF4 = [&](std::size_t off, float a, float b, float c, float d) {
            const float v[4]{a, b, c, d};
            std::memcpy(frameUbo.map + off, v, 16);
        };
        const auto putU4 = [&](std::size_t off, std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d) {
            const std::uint32_t v[4]{a, b, c, d};
            std::memcpy(frameUbo.map + off, v, 16);
        };
        putMat(0, m.viewProjection);
        putMat(64, m.viewProjectionInverse);
        putMat(128, m.viewProjectionPrev);
        putF4(272, f.camera.eye.x, f.camera.eye.y, f.camera.eye.z, 0.0f);
        putF4(288, f.toSun.x, f.toSun.y, f.toSun.z, 0.0f);
        putU4(464, static_cast<std::uint32_t>(t), static_cast<std::uint32_t>(u), static_cast<std::uint32_t>(frameIndex), 0);
        putF4(480, NearPlane, FarPlane, 0.0f, 0.0f);
        putF4(672, f.sunTangent, 1.0f, 1e5f, frameIndex == 0 ? 1.0f : 0.0f);
        putU4(688, 1, 0, 0, 0); // objectMotion.x: the velocity texture holds moving meshes
        for (int pass = 0; pass < 3; ++pass)
        {
            const std::uint32_t d[4]{static_cast<std::uint32_t>(pass), 1u << pass, 0, 0};
            std::memcpy(dispatchUbo.map + pass * 256, d, 16);
        }

        const int cur = frameIndex & 1, prev = 1 - cur;
        VkDescriptorSet sets[3];
        std::vector<VkWriteDescriptorSet> writes;
        std::vector<VkDescriptorImageInfo> imageInfos(10);
        VkDescriptorBufferInfo frameInfo{frameUbo.buffer, 0, 32768};
        VkDescriptorBufferInfo dispatchInfos[3]{{dispatchUbo.buffer, 0, 64}, {dispatchUbo.buffer, 256, 64}, {dispatchUbo.buffer, 512, 64}};
        VkDescriptorBufferInfo maskInfo{masks.buffer, 0, masks.size};
        VkDescriptorBufferInfo metaInfo{tileMeta.buffer, 0, tileMeta.size};
        imageInfos[0] = {VK_NULL_HANDLE, depth.view, VK_IMAGE_LAYOUT_GENERAL};
        imageInfos[1] = {VK_NULL_HANDLE, normal.view, VK_IMAGE_LAYOUT_GENERAL};
        imageInfos[2] = {VK_NULL_HANDLE, velocity.view, VK_IMAGE_LAYOUT_GENERAL};
        imageInfos[3] = {VK_NULL_HANDLE, reprojection.view, VK_IMAGE_LAYOUT_GENERAL};
        imageInfos[4] = {VK_NULL_HANDLE, history.view, VK_IMAGE_LAYOUT_GENERAL};
        imageInfos[5] = {VK_NULL_HANDLE, output.view, VK_IMAGE_LAYOUT_GENERAL};
        imageInfos[6] = {VK_NULL_HANDLE, moments[cur].view, VK_IMAGE_LAYOUT_GENERAL};
        imageInfos[7] = {VK_NULL_HANDLE, moments[prev].view, VK_IMAGE_LAYOUT_GENERAL};
        imageInfos[8] = {VK_NULL_HANDLE, depths[cur].view, VK_IMAGE_LAYOUT_GENERAL};
        imageInfos[9] = {VK_NULL_HANDLE, depths[prev].view, VK_IMAGE_LAYOUT_GENERAL};

        const auto imageWrite = [&](VkDescriptorSet set, std::uint32_t binding, VkDescriptorType type, std::uint32_t count, std::uint32_t infoAt) {
            VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = set;
            w.dstBinding = binding;
            w.descriptorCount = count;
            w.descriptorType = type;
            w.pImageInfo = &imageInfos[infoAt];
            return w;
        };
        for (int pass = 0; pass < 3; ++pass)
        {
            sets[pass] = allocateSet(g, pool, setLayout);
            VkDescriptorBufferInfo& dispatchInfo = dispatchInfos[pass];
            VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = sets[pass];
            w.dstBinding = 2;
            w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            w.pBufferInfo = &frameInfo;
            writes.push_back(w);
            w.dstBinding = 3;
            w.pBufferInfo = &dispatchInfo;
            writes.push_back(w);
            w.dstBinding = 83;
            w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w.pBufferInfo = &maskInfo;
            writes.push_back(w);
            w.dstBinding = 84;
            w.pBufferInfo = &metaInfo;
            writes.push_back(w);
            writes.push_back(imageWrite(sets[pass], 20, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, 0));
            writes.push_back(imageWrite(sets[pass], 21, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, 1));
            writes.push_back(imageWrite(sets[pass], 37, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, 2));
            writes.push_back(imageWrite(sets[pass], 85, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, 3));
            writes.push_back(imageWrite(sets[pass], 86, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, 4));
            writes.push_back(imageWrite(sets[pass], 91, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, 5));
            writes.push_back(imageWrite(sets[pass], 87, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2, 6));
            writes.push_back(imageWrite(sets[pass], 89, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2, 8));
        }
        vkUpdateDescriptorSets(g.device, static_cast<std::uint32_t>(writes.size()), writes.data(), 0, nullptr);

        const std::uint32_t gx = static_cast<std::uint32_t>((t + 7) / 8), gy = static_cast<std::uint32_t>((u + 7) / 8);

        timestamp(g, cmd, 0);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, temporal);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout, 0, 1, &sets[0], 0, nullptr);
        vkCmdDispatch(cmd, gx, gy, 1);
        for (int pass = 0; pass < 3; ++pass)
        {
            computeBarrier(g, cmd);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, filter);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout, 0, 1, &sets[pass], 0, nullptr);
            vkCmdDispatch(cmd, gx, gy, 1);
        }
        timestamp(g, cmd, 1);
        computeBarrier(g, cmd);
        barrier(g, cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        VkBufferImageCopy copy{};
        copy.bufferOffset = outOffset;
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {static_cast<std::uint32_t>(t), static_cast<std::uint32_t>(u), 1};
        vkCmdCopyImageToBuffer(cmd, output.image, VK_IMAGE_LAYOUT_GENERAL, readback.buffer, 1, &copy);
        barrier(g, cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);

    }

    // Uploads an image through the shared staging buffer and leaves it in GENERAL.
    static void uploadImage(const Gpu& g, VkCommandBuffer cmd, Image& im, Buffer& staging, std::size_t& cursor, const void* data, std::size_t bytes)
    {
        cursor = (cursor + 15) / 16 * 16;
        std::memcpy(staging.map + cursor, data, bytes);
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = im.initialized ? (VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT) : 0;
        b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.oldLayout = im.initialized ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED;
        b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = im.image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        VkBufferImageCopy copy{};
        copy.bufferOffset = cursor;
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {im.w, im.h, 1};
        vkCmdCopyBufferToImage(cmd, staging.buffer, im.image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
        im.initialized = true;
        cursor += bytes;
    }
};

// ---- NRD (SIGMA_SHADOW, its real shaders) ----

struct Nrd
{
    static constexpr int MaxDispatches = 64;
    nrd::Instance* instance{};
    const nrd::InstanceDesc* desc{};
    const nrd::LibraryDesc* lib{};
    VkDescriptorSetLayout set0Layout{}, set1Layout{};
    VkPipelineLayout pipelineLayout{};
    std::vector<VkShaderModule> modules;
    std::vector<VkPipeline> pipelines;
    VkDescriptorPool pool{};
    VkSampler nearest{}, linear{};
    std::vector<Image> permanent, transient;
    Image penumbra, normalRoughness, viewZ, motion, output;
    Image dummySampled, dummyStorage;
    Buffer constants, readbackDummy;
    int w{}, h{};
    std::uint32_t texMax{}, storMax{};
    std::uint32_t textureOffset{}, storageOffset{}, samplerOffset{}, cbOffset{};
    nrd::CommonSettings common{};

    void create(const Gpu& g, int width, int height)
    {
        w = width;
        h = height;
        lib = nrd::GetLibraryDesc();
        textureOffset = lib->spirvBindingOffsets.textureOffset;
        storageOffset = lib->spirvBindingOffsets.storageTextureAndBufferOffset;
        samplerOffset = lib->spirvBindingOffsets.samplerOffset;
        cbOffset = lib->spirvBindingOffsets.constantBufferOffset;

        const nrd::DenoiserDesc denoisers[]{{0, nrd::Denoiser::SIGMA_SHADOW}};
        nrd::InstanceCreationDesc creation{};
        creation.denoisers = denoisers;
        creation.denoisersNum = 1;
        if (nrd::CreateInstance(creation, instance) != nrd::Result::SUCCESS)
        {
            std::fprintf(stderr, "NRD failed to create its instance\n");
            std::exit(1);
        }
        desc = nrd::GetInstanceDesc(*instance);
        texMax = std::max(desc->descriptorPoolDesc.perSetTexturesMaxNum, 1u);
        storMax = std::max(desc->descriptorPoolDesc.perSetStorageTexturesMaxNum, 1u);

        VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sci.magFilter = sci.minFilter = VK_FILTER_NEAREST;
        VK(vkCreateSampler(g.device, &sci, nullptr, &nearest));
        sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
        VK(vkCreateSampler(g.device, &sci, nullptr, &linear));

        // Set 0: sampled and storage textures. Set 1: the two immutable samplers and the constants.
        std::vector<DescriptorBinding> b0;
        for (std::uint32_t i = 0; i < texMax; ++i) b0.push_back({textureOffset + i, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE});
        for (std::uint32_t i = 0; i < storMax; ++i) b0.push_back({storageOffset + i, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE});
        set0Layout = makeSetLayout(g, b0);
        const VkSampler samplers[2]{nearest, linear};
        std::vector<DescriptorBinding> b1;
        for (std::uint32_t i = 0; i < desc->samplersNum && i < 2; ++i)
            b1.push_back({samplerOffset + desc->samplersBaseRegisterIndex + i, VK_DESCRIPTOR_TYPE_SAMPLER, 1, &samplers[i]});
        b1.push_back({cbOffset + desc->constantBufferRegisterIndex, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER});
        set1Layout = makeSetLayout(g, b1);
        const VkDescriptorSetLayout sets[2]{set0Layout, set1Layout};
        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        plci.setLayoutCount = 2;
        plci.pSetLayouts = sets;
        VK(vkCreatePipelineLayout(g.device, &plci, nullptr, &pipelineLayout));

        for (std::uint32_t i = 0; i < desc->pipelinesNum; ++i)
        {
            const auto& p = desc->pipelines[i].computeShaderSPIRV;
            if (!p.bytecode || !p.size)
            {
                std::fprintf(stderr, "NRD built without SPIR-V shaders\n");
                std::exit(1);
            }
            VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            smci.codeSize = static_cast<std::size_t>(p.size);
            smci.pCode = reinterpret_cast<const std::uint32_t*>(p.bytecode);
            VkShaderModule mod{};
            VK(vkCreateShaderModule(g.device, &smci, nullptr, &mod));
            modules.push_back(mod);
            pipelines.push_back(makePipeline(g, mod, desc->shaderEntryPoint, pipelineLayout));
        }

        // Pool textures, at the formats NRD asks for.
        const auto makePoolImages = [&](const nrd::TextureDesc* descs, std::uint32_t count) {
            std::vector<Image> out;
            for (std::uint32_t i = 0; i < count; ++i)
            {
                const VkFormat fmt = formatOf(g, descs[i].format, true);
                out.push_back(makeImage(g, (w + descs[i].downsampleFactor - 1) / descs[i].downsampleFactor,
                    (h + descs[i].downsampleFactor - 1) / descs[i].downsampleFactor, fmt, true, true));
            }
            return out;
        };
        permanent = makePoolImages(desc->permanentPool, desc->permanentPoolSize);
        transient = makePoolImages(desc->transientPool, desc->transientPoolSize);

        const bool outStorageHalf = [&] {
            VkFormatProperties fp{};
            vkGetPhysicalDeviceFormatProperties(g.physical, VK_FORMAT_R16_SFLOAT, &fp);
            return (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) != 0;
        }();
        penumbra = makeImage(g, w, h, VK_FORMAT_R32_SFLOAT, false, true);
        viewZ = makeImage(g, w, h, VK_FORMAT_R32_SFLOAT, false, true);
        normalRoughness = makeImage(g, w, h, VK_FORMAT_A2B10G10R10_UNORM_PACK32, false, true);
        motion = makeImage(g, w, h, VK_FORMAT_R32G32B32A32_SFLOAT, false, true);
        output = makeImage(g, w, h, outStorageHalf ? VK_FORMAT_R16_SFLOAT : VK_FORMAT_R32_SFLOAT, true, true);
        dummySampled = makeImage(g, 1, 1, VK_FORMAT_R32G32B32A32_SFLOAT, false, true);
        dummyStorage = makeImage(g, 1, 1, VK_FORMAT_R32G32B32A32_SFLOAT, true, false);
        const auto moveDummy = [&](Image& im) {
            std::vector<std::uint8_t> zeros(16, 0);
            // A tiny staging copy done once, through the command buffer.
            Buffer stage = makeBuffer(g, 16, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
            std::memcpy(stage.map, zeros.data(), 16);
            VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            VK(vkBeginCommandBuffer(g.command, &bi));
            std::size_t cursor = 0;
            Ffx::uploadImage(g, g.command, im, stage, cursor, zeros.data(), zeros.size());
            VK(vkEndCommandBuffer(g.command));
            VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            si.commandBufferCount = 1;
            si.pCommandBuffers = &g.command;
            VK(vkQueueSubmit(g.queue, 1, &si, g.fence));
            VK(vkWaitForFences(g.device, 1, &g.fence, VK_TRUE, UINT64_MAX));
            VK(vkResetFences(g.device, 1, &g.fence));
            destroy(g, stage);
        };
        moveDummy(dummySampled);
        moveDummy(dummyStorage);

        // The constants ring: a slice a dispatch.
        const std::uint32_t stride = alignUp(std::max(desc->constantBufferMaxDataSize, 16u), g.minUniformAlignment);
        constants = makeBuffer(g, static_cast<VkDeviceSize>(stride) * MaxDispatches, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        constantStride = stride;

        pool = makePool(g, MaxDispatches * 2, {{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, MaxDispatches * texMax},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, MaxDispatches * storMax}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, MaxDispatches},
            {VK_DESCRIPTOR_TYPE_SAMPLER, MaxDispatches * 2}});
    }

    std::uint32_t constantStride{};

    Image* imageOf(const nrd::ResourceDesc& r)
    {
        switch (r.type)
        {
        case nrd::ResourceType::PERMANENT_POOL: return &permanent[r.indexInPool];
        case nrd::ResourceType::TRANSIENT_POOL: return &transient[r.indexInPool];
        case nrd::ResourceType::IN_MV: return &motion;
        case nrd::ResourceType::IN_NORMAL_ROUGHNESS: return &normalRoughness;
        case nrd::ResourceType::IN_VIEWZ: return &viewZ;
        case nrd::ResourceType::IN_PENUMBRA: return &penumbra;
        case nrd::ResourceType::OUT_SHADOW_TRANSLUCENCY: return &output;
        default:
            std::fprintf(stderr, "NRD asked for %s, not given\n", nrd::GetResourceTypeString(r.type));
            std::exit(1);
        }
    }

    void record(const Gpu& g, VkCommandBuffer cmd, const Frame& f, int frameIndex, const CameraMats& m, Buffer& staging, std::size_t& cursor,
        Buffer& readback, std::size_t outOffset)
    {
        const int t = f.width, u = f.height;
        VK(vkResetDescriptorPool(g.device, pool, 0));

        std::vector<float> pen(static_cast<std::size_t>(t) * u, Fp16Max);
        std::vector<float> vz(static_cast<std::size_t>(t) * u);
        std::vector<float> mv(static_cast<std::size_t>(t) * u * 4, 0.0f);
        std::vector<std::uint32_t> nr(static_cast<std::size_t>(t) * u, 0);
        const auto quantize = [](float v) { return static_cast<std::uint32_t>(std::lround(saturate(v) * 1023.0f)); };
        for (int y = 0; y < u; ++y)
            for (int x = 0; x < t; ++x)
            {
                const std::size_t i = static_cast<std::size_t>(y) * t + x;
                vz[i] = f.viewZ(x, y);
                Vec3 n{0.0f, 0.0f, 1.0f};
                if (isReceiver(f, x, y))
                {
                    n = f.normal(x, y);
                    if (!(f.lit(x, y) > 0.5f))
                    {
                        const float occluder = std::max(f.occluder(x, y), 1e-3f);
                        pen[i] = occluder >= Fp16Max ? Fp16Max : std::min(occluder * f.sunTangent * 0.5f, 32768.0f);
                    }
                }
                const Vec3 nn = normalize(n);
                const float sum = std::abs(nn.x) + std::abs(nn.y) + std::abs(nn.z);
                const Vec3 qn{sum > 0 ? nn.x / sum : nn.x, sum > 0 ? nn.y / sum : nn.y, sum > 0 ? nn.z / sum : nn.z};
                float ry = qn.y * 0.5f + 0.5f;
                float rx = qn.x * 0.5f + ry;
                ry -= qn.x * 0.5f;
                const float rz = (qn.z < 0 ? -1.0f : 1.0f) * 0.5f + 0.5f;
                nr[i] = quantize(rx) | (quantize(ry) << 10) | (quantize(rz) << 20);
                const Vec3 motion = f.motion(x, y);
                mv[i * 4 + 0] = motion.x;
                mv[i * 4 + 1] = motion.y;
                mv[i * 4 + 2] = motion.z;
                mv[i * 4 + 3] = 0.0f;
            }

        Ffx::uploadImage(g, cmd, penumbra, staging, cursor, pen.data(), pen.size() * 4);
        Ffx::uploadImage(g, cmd, viewZ, staging, cursor, vz.data(), vz.size() * 4);
        Ffx::uploadImage(g, cmd, normalRoughness, staging, cursor, nr.data(), nr.size() * 4);
        Ffx::uploadImage(g, cmd, motion, staging, cursor, mv.data(), mv.size() * 4);
        const auto ensureGeneral = [&](Image& im) {
            if (im.initialized) return;
            VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            b.srcAccessMask = 0;
            b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = im.image;
            b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
            im.initialized = true;
        };
        for (auto& im : permanent) ensureGeneral(im);
        for (auto& im : transient) ensureGeneral(im);
        ensureGeneral(output);
        barrier(g, cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);

        common = nrd::CommonSettings{};
        std::memcpy(common.viewToClipMatrix, m.viewToClip.data(), 64);
        std::memcpy(common.viewToClipMatrixPrev, m.viewToClipPrev.data(), 64);
        std::memcpy(common.worldToViewMatrix, m.worldToView.data(), 64);
        std::memcpy(common.worldToViewMatrixPrev, m.worldToViewPrev.data(), 64);
        common.motionVectorScale[0] = common.motionVectorScale[1] = common.motionVectorScale[2] = 1.0f;
        common.resourceSize[0] = common.resourceSizePrev[0] = common.rectSize[0] = common.rectSizePrev[0] = static_cast<std::uint16_t>(t);
        common.resourceSize[1] = common.resourceSizePrev[1] = common.rectSize[1] = common.rectSizePrev[1] = static_cast<std::uint16_t>(u);
        common.viewZScale = 1.0f;
        common.denoisingRange = DenoisingRange;
        common.frameIndex = static_cast<std::uint32_t>(frameIndex);
        common.accumulationMode = frameIndex == 0 ? nrd::AccumulationMode::CLEAR_AND_RESTART
            : f.cameraCut                                  ? nrd::AccumulationMode::RESTART
                                                           : nrd::AccumulationMode::CONTINUE;
        if (nrd::SetCommonSettings(*instance, common) != nrd::Result::SUCCESS) { std::fprintf(stderr, "NRD SetCommonSettings failed\n"); std::exit(1); }
        nrd::SigmaSettings sigma{};
        sigma.lightDirection[0] = f.toSun.x;
        sigma.lightDirection[1] = f.toSun.y;
        sigma.lightDirection[2] = f.toSun.z;
        if (nrd::SetDenoiserSettings(*instance, 0, &sigma) != nrd::Result::SUCCESS) { std::fprintf(stderr, "NRD SetDenoiserSettings failed\n"); std::exit(1); }
        const nrd::DispatchDesc* dispatches{};
        std::uint32_t dispatchCount{};
        const nrd::Identifier identifier = 0;
        if (nrd::GetComputeDispatches(*instance, &identifier, 1, dispatches, dispatchCount) != nrd::Result::SUCCESS) { std::fprintf(stderr, "NRD GetComputeDispatches failed\n"); std::exit(1); }
        if (dispatchCount > MaxDispatches)
        {
            std::fprintf(stderr, "NRD recorded %u dispatches, more than %d\n", dispatchCount, MaxDispatches);
            std::exit(1);
        }

        timestamp(g, cmd, 2);
        std::uint32_t lastOffset = 0;
        bool first = true;
        for (std::uint32_t d = 0; d < dispatchCount; ++d)
        {
            const auto& dispatch = dispatches[d];
            const auto& pipe = desc->pipelines[dispatch.pipelineIndex];

            // Constants.
            VkDeviceSize slice = static_cast<VkDeviceSize>(lastOffset);
            if (dispatch.constantBufferDataSize && !dispatch.constantBufferDataMatchesPreviousDispatch)
            {
                slice = static_cast<VkDeviceSize>(d) * constantStride;
                std::memcpy(constants.map + slice, dispatch.constantBufferData, dispatch.constantBufferDataSize);
                lastOffset = static_cast<std::uint32_t>(slice);
            }
            else if (dispatch.constantBufferDataMatchesPreviousDispatch && first && dispatch.constantBufferDataSize)
            {
                slice = static_cast<VkDeviceSize>(d) * constantStride;
                std::memcpy(constants.map + slice, dispatch.constantBufferData, dispatch.constantBufferDataSize);
                lastOffset = static_cast<std::uint32_t>(slice);
            }
            first = false;

            VkDescriptorSet set0 = allocateSet(g, pool, set0Layout);
            VkDescriptorSet set1 = allocateSet(g, pool, set1Layout);

            std::vector<VkDescriptorImageInfo> sampled(texMax), storage(storMax);
            for (auto& s : sampled) s = {VK_NULL_HANDLE, dummySampled.view, VK_IMAGE_LAYOUT_GENERAL};
            for (auto& s : storage) s = {VK_NULL_HANDLE, dummyStorage.view, VK_IMAGE_LAYOUT_GENERAL};

            std::uint32_t n = 0;
            for (std::uint32_t r = 0; r < pipe.resourceRangesNum; ++r)
            {
                const auto& range = pipe.resourceRanges[r];
                const bool isStorage = range.descriptorType == nrd::DescriptorType::STORAGE_TEXTURE;
                for (std::uint32_t j = 0; j < range.descriptorsNum; ++j, ++n)
                {
                    const nrd::ResourceDesc& resource = dispatch.resources[n];
                    Image* im = imageOf(resource);
                    if (isStorage) storage[j] = {VK_NULL_HANDLE, im->view, VK_IMAGE_LAYOUT_GENERAL};
                    else sampled[j] = {VK_NULL_HANDLE, im->view, VK_IMAGE_LAYOUT_GENERAL};
                }
            }

            std::vector<VkWriteDescriptorSet> writes;
            for (std::uint32_t i = 0; i < texMax; ++i)
            {
                VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                w.dstSet = set0;
                w.dstBinding = textureOffset + i;
                w.descriptorCount = 1;
                w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
                w.pImageInfo = &sampled[i];
                writes.push_back(w);
            }
            for (std::uint32_t i = 0; i < storMax; ++i)
            {
                VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                w.dstSet = set0;
                w.dstBinding = storageOffset + i;
                w.descriptorCount = 1;
                w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
                w.pImageInfo = &storage[i];
                writes.push_back(w);
            }
            VkDescriptorBufferInfo cbInfo{constants.buffer, slice, desc->constantBufferMaxDataSize};
            VkWriteDescriptorSet wc{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            wc.dstSet = set1;
            wc.dstBinding = cbOffset + desc->constantBufferRegisterIndex;
            wc.descriptorCount = 1;
            wc.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            wc.pBufferInfo = &cbInfo;
            writes.push_back(wc);
            vkUpdateDescriptorSets(g.device, static_cast<std::uint32_t>(writes.size()), writes.data(), 0, nullptr);

            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines[dispatch.pipelineIndex]);
            const VkDescriptorSet bound[2]{set0, set1};
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout, 0, 2, bound, 0, nullptr);
            vkCmdDispatch(cmd, dispatch.gridWidth, dispatch.gridHeight, 1);
            computeBarrier(g, cmd);
        }
        timestamp(g, cmd, 3);

        barrier(g, cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        VkBufferImageCopy copy{};
        copy.bufferOffset = outOffset;
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {static_cast<std::uint32_t>(t), static_cast<std::uint32_t>(u), 1};
        vkCmdCopyImageToBuffer(cmd, output.image, VK_IMAGE_LAYOUT_GENERAL, readback.buffer, 1, &copy);
        barrier(g, cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    }
};

// ---- Scenes, report and pictures ----

World baseWorld()
{
    World w;
    w.spheres.push_back({{1.2f, 1.4f, 5.0f}, 0.7f, {}});
    w.boxes.push_back({{-1.6f, 0.0f, 4.0f}, {-1.2f, 2.6f, 4.4f}});
    w.boxes.push_back({{-4.5f, 0.0f, 3.0f}, {-4.1f, 2.2f, 9.0f}});
    w.boxes.push_back({{-3.9f, 0.0f, 5.5f}, {-3.5f, 1.8f, 5.9f}});
    for (float x = 0.5f; x <= 3.5f; x += 0.3f) w.boxes.push_back({{x, 0.0f, 7.0f}, {x + 0.05f, 1.4f, 7.05f}});
    w.boxes.push_back({{0.5f, 1.35f, 7.0f}, {3.55f, 1.4f, 7.05f}});
    w.boxes.push_back({{2.5f, 1.6f, 2.5f}, {4.0f, 1.7f, 3.5f}});
    return w;
}

Vec3 sunAt(float degrees)
{
    const float a = degrees * 3.14159265f / 180.0f;
    const Vec3 base = normalize({-0.5f, 0.7f, 0.35f});
    return {base.x * std::cos(a) - base.z * std::sin(a), base.y, base.x * std::sin(a) + base.z * std::cos(a)};
}

struct Options
{
    std::string scenario{"all"}, out{"denoiser_gpu_out"};
    int width{256}, height{144}, frames{40}, truthSamples{64}, warmup{8};
    float sunTangent{0.004625f};
    std::string device;
    bool images{true};
};

struct Scenario
{
    std::string name, what;
    std::function<void(int, World&, View&)> setup;
    int cutFrame{-1};
};

std::vector<Scenario> scenarios(const Options& o)
{
    const float aspect = static_cast<float>(o.width) / static_cast<float>(o.height);
    const auto camera = [aspect](Vec3 eye, Vec3 target) { return Camera::lookAt(eye, target, 60.0f, aspect); };
    const Camera still = camera({0.5f, 3.5f, -3.0f}, {0.0f, 0.5f, 5.0f});
    std::vector<Scenario> list;
    list.push_back({"static", "Camera, sun and scene still: convergence and flicker",
        [=](int, World& w, View& v) {
            w = baseWorld();
            v.camera = still;
            v.toSun = sunAt(0.0f);
        }});
    list.push_back({"pan", "Camera moving sideways 5 cm a frame: reprojection",
        [=](int i, World& w, View& v) {
            w = baseWorld();
            const float dx = 0.05f * static_cast<float>(i);
            v.camera = camera({0.5f + dx, 3.5f, -3.0f}, {dx, 0.5f, 5.0f});
            v.toSun = sunAt(0.0f);
        }});
    list.push_back({"moving_occluder", "The sphere moving 5 cm a frame, with its own motion: a moving shadow's lag",
        [=](int i, World& w, View& v) {
            w = baseWorld();
            w.spheres[0].velocity = {0.05f, 0.0f, 0.0f};
            w.spheres[0].centre.x += 0.05f * static_cast<float>(i);
            v.camera = still;
            v.toSun = sunAt(0.0f);
        }});
    list.push_back({"moving_sun", "The sun turning 0.2 degrees a frame: shadows move with no motion to follow",
        [=](int i, World& w, View& v) {
            w = baseWorld();
            v.camera = still;
            v.toSun = sunAt(0.2f * static_cast<float>(i));
        }});
    const int cut = o.frames / 2;
    list.push_back({"camera_cut", "A camera cut halfway: how fast each recovers",
        [=](int i, World& w, View& v) {
            w = baseWorld();
            v.camera = i < cut ? still : camera({-2.0f, 5.0f, 1.0f}, {1.0f, 0.0f, 6.0f});
            v.cameraCut = i == cut;
            v.toSun = sunAt(0.0f);
        },
        cut});
    list.push_back({"open_ground", "Ground alone: everything lit, which both must keep exactly",
        [=](int, World& w, View& v) {
            w = World{};
            v.camera = still;
            v.toSun = sunAt(0.0f);
        }});
    return list;
}

void writePanelGrid(const std::string& path, const Frame& f, const Plane<float>& ffx, const Plane<float>& sigma)
{
    const int w = f.width, h = f.height, scale = 2;
    const int gridW = 2 * w * scale, gridH = 2 * h * scale;
    std::vector<std::uint8_t> rgb(static_cast<std::size_t>(gridW) * gridH * 3);
    const Plane<float>* panels[4]{&f.truth, &f.lit, &ffx, &sigma};
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            const bool receiver = isReceiver(f, x, y);
            for (int p = 0; p < 4; ++p)
            {
                const int panel = p; // 0 truth, 1 noisy, 2 ffx, 3 sigma
                const int cellX = panel % 2, cellY = panel / 2;
                const float raw = receiver ? (*panels[p])(x, y) : 0.0f;
                const float v = std::isfinite(raw) ? saturate(raw) : 0.0f;
                for (int sy = 0; sy < scale; ++sy)
                    for (int sx = 0; sx < scale; ++sx)
                    {
                        const int px = (cellX * w + x) * scale + sx, py = (cellY * h + y) * scale + sy;
                        std::uint8_t* d = &rgb[(static_cast<std::size_t>(py) * gridW + px) * 3];
                        if (receiver)
                        {
                            d[0] = d[1] = d[2] = static_cast<std::uint8_t>(v * 255.0f + 0.5f);
                        }
                        else
                        {
                            d[0] = 89;
                            d[1] = 115;
                            d[2] = 179;
                        }
                    }
            }
        }
    if (!writePng(path, gridW, gridH, rgb)) std::fprintf(stderr, "Could not write %s\n", path.c_str());
}

struct Accumulator
{
    double squares{}, count{};
    void add(double e)
    {
        squares += e * e;
        count += 1.0;
    }
    double rmse() const { return count > 0 ? std::sqrt(squares / count) : 0.0; }
};

struct Result
{
    std::string name, what;
    Accumulator noisy, ffx, sigma, ffxPenumbra, sigmaPenumbra;
    int ffxNonFinite{}, sigmaNonFinite{};
    double ffxMs{}, sigmaMs{}, renderMs{};
    int timedFrames{};
};

std::string number(double v)
{
    char text[32];
    std::snprintf(text, sizeof text, "%.4f", v);
    return text;
}
} // namespace

int main(int argc, char** argv)
{
    Options o;
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        const auto value = [&]() -> std::string {
            if (i + 1 >= argc)
            {
                std::fprintf(stderr, "%s needs a value\n", a.c_str());
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == "--scenario") o.scenario = value();
        else if (a == "--out") o.out = value();
        else if (a == "--width") o.width = std::stoi(value());
        else if (a == "--height") o.height = std::stoi(value());
        else if (a == "--frames") o.frames = std::stoi(value());
        else if (a == "--truth-samples") o.truthSamples = std::stoi(value());
        else if (a == "--warmup") o.warmup = std::stoi(value());
        else if (a == "--sun-size") o.sunTangent = std::stof(value());
        else if (a == "--device") o.device = value();
        else if (a == "--no-images") o.images = false;
        else
        {
            std::fprintf(stderr, "Usage: denoiser_gpu [--scenario NAME|all] [--out DIR] [--width W] [--height H] [--frames N] "
                                 "[--truth-samples N] [--warmup N] [--sun-size TAN] [--device NAME] [--no-images]\n");
            return 2;
        }
    }

    Gpu g;
    init(g, o.device);

    std::filesystem::create_directories(o.out);
    const int w = o.width, h = o.height;

    Ffx ffx;
    ffx.create(g, w, h);
    Nrd nrd;
    nrd.create(g, w, h);

    // Shared staging and readback buffers.
    Buffer staging = makeBuffer(g, static_cast<VkDeviceSize>(w) * h * 96 + (1 << 20), VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    const std::size_t outBytes = static_cast<std::size_t>(w) * h * 4;
    Buffer readback = makeBuffer(g, outBytes * 2, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    const std::size_t ffxOutOffset = 0, nrdOutOffset = (outBytes + 255) / 256 * 256;

    std::vector<Result> results;
    for (const auto& s : scenarios(o))
    {
        if (o.scenario != "all" && o.scenario != s.name) continue;
        Result result{s.name, s.what};
        Camera previous{};
        const std::string framesDir = o.out + "/frames/" + s.name;
        if (o.images) std::filesystem::create_directories(framesDir);

        std::ofstream csv(o.out + "/" + s.name + ".csv");
        csv << "frame,rmse_noisy,rmse_ffx,rmse_sigma,ffx_gpu_ms,sigma_gpu_ms,render_ms\n";

        for (int i = 0; i < o.frames; ++i)
        {
            World world;
            View view;
            view.index = static_cast<std::uint32_t>(i);
            view.sunTangent = o.sunTangent;
            s.setup(i, world, view);
            view.previousCamera = i == 0 ? view.camera : previous;
            previous = view.camera;

            const auto renderStart = std::chrono::steady_clock::now();
            const Frame f = render(world, view, w, h, o.truthSamples);
            const double renderMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - renderStart).count();
            const CameraMats m = cameraMats(f);

            // One command buffer a frame: upload, both denoisers, read back.
            VK(vkResetCommandBuffer(g.command, 0));
            VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            VK(vkBeginCommandBuffer(g.command, &bi));
            if (g.timestamps) vkCmdResetQueryPool(g.command, g.queryPool, 0, 4);
            std::size_t cursor = 0;
            VK(vkResetDescriptorPool(g.device, ffx.pool, 0));
            ffx.record(g, g.command, f, i, staging, cursor, readback, ffxOutOffset, m);
            nrd.record(g, g.command, f, i, m, staging, cursor, readback, nrdOutOffset);
            // Host-written constants and masks.
            const VkMappedMemoryRange ranges[4]{mappedRange(ffx.frameUbo), mappedRange(ffx.dispatchUbo), mappedRange(ffx.masks), mappedRange(nrd.constants)};
            VK(vkFlushMappedMemoryRanges(g.device, 4, ranges));
            VK(vkEndCommandBuffer(g.command));
            VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            si.commandBufferCount = 1;
            si.pCommandBuffers = &g.command;
            VK(vkQueueSubmit(g.queue, 1, &si, g.fence));
            VK(vkWaitForFences(g.device, 1, &g.fence, VK_TRUE, UINT64_MAX));
            VK(vkResetFences(g.device, 1, &g.fence));
            double ffxMs = 0.0, sigmaMs = 0.0;
            if (g.timestamps)
            {
                std::uint64_t ticks[4]{};
                VK(vkGetQueryPoolResults(g.device, g.queryPool, 0, 4, sizeof(ticks), ticks, sizeof(std::uint64_t), VK_QUERY_RESULT_64_BIT));
                const double toMs = static_cast<double>(g.timestampPeriod) * 1e-6;
                ffxMs = static_cast<double>(ticks[1] - ticks[0]) * toMs;
                sigmaMs = static_cast<double>(ticks[3] - ticks[2]) * toMs;
            }
            if (i >= o.warmup && g.timestamps)
            {
                result.ffxMs += ffxMs;
                result.sigmaMs += sigmaMs;
                result.renderMs += renderMs;
                ++result.timedFrames;
            }

            Plane<float> ffxShadow(w, h, 1.0f), sigmaShadow(w, h, 1.0f);
            const float* ffxRead = reinterpret_cast<const float*>(readback.map + ffxOutOffset);
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) ffxShadow(x, y) = saturate(ffxRead[y * w + x]);
            if (nrd.output.format == VK_FORMAT_R16_SFLOAT)
            {
                const std::uint16_t* nrdRead = reinterpret_cast<const std::uint16_t*>(readback.map + nrdOutOffset);
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < w; ++x)
                    {
                        const float v = halfToFloat(nrdRead[y * w + x]);
                        sigmaShadow(x, y) = saturate(v * v);
                    }
            }
            else
            {
                const float* nrdRead = reinterpret_cast<const float*>(readback.map + nrdOutOffset);
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < w; ++x)
                    {
                        const float v = nrdRead[y * w + x];
                        sigmaShadow(x, y) = saturate(v * v);
                    }
            }

            Accumulator fn, ff, sg;
            const bool measured = i >= o.warmup;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x)
                {
                    if (!isReceiver(f, x, y)) continue;
                    const float truth = f.truth(x, y);
                    const float en = f.lit(x, y) - truth;
                    const bool ffxOk = std::isfinite(ffxShadow(x, y)), sigmaOk = std::isfinite(sigmaShadow(x, y));
                    const float ef = ffxOk ? ffxShadow(x, y) - truth : 0.0f;
                    const float es = sigmaOk ? sigmaShadow(x, y) - truth : 0.0f;
                    if (measured && !ffxOk) ++result.ffxNonFinite;
                    if (measured && !sigmaOk) ++result.sigmaNonFinite;
                    fn.add(en);
                    ff.add(ef);
                    sg.add(es);
                    if (measured)
                    {
                        result.noisy.add(en);
                        result.ffx.add(ef);
                        result.sigma.add(es);
                        if (truth > 0.02f && truth < 0.98f)
                        {
                            result.ffxPenumbra.add(ef);
                            result.sigmaPenumbra.add(es);
                        }
                    }
                }
            csv << i << ',' << fn.rmse() << ',' << ff.rmse() << ',' << sg.rmse() << ',' << ffxMs << ',' << sigmaMs << ',' << renderMs << '\n';

            if (o.images)
            {
                char name[64];
                std::snprintf(name, sizeof name, "/f%03d.png", i);
                writePanelGrid(framesDir + name, f, ffxShadow, sigmaShadow);
                if (i == o.frames - 1) writePanelGrid(o.out + "/" + s.name + ".png", f, ffxShadow, sigmaShadow);
            }
        }
        results.push_back(result);
        std::printf("done %s\n", s.name.c_str());
    }

    std::ostringstream report;
    report << "# Sun shadow denoisers on the GPU: FidelityFX (master's shaders) against SIGMA (NRD 4.18's shaders)\n\n"
           << "The real shaders on " << g.deviceName << " (Vulkan compute), " << w << "x" << h << ", " << o.frames << " frames, the first " << o.warmup
           << " left out, sun tangent " << o.sunTangent << ", truth from " << o.truthSamples << " rays a pixel. Error is denoised minus truth; lower "
           << "is better.\n\n| scenario | noisy | FFX | SIGMA | FFX penumbrae | SIGMA penumbrae | FFX non-finite px |\n|---|---|---|---|---|---|---|\n";
    for (const auto& r : results)
        report << "| " << r.name << " | " << number(r.noisy.rmse()) << " | " << number(r.ffx.rmse()) << " | " << number(r.sigma.rmse()) << " | "
               << number(r.ffxPenumbra.rmse()) << " | " << number(r.sigmaPenumbra.rmse()) << " | " << r.ffxNonFinite << " |\n";
    report << "\nNon-finite pixels are left out of the error (FFX's packed history can produce a few on a moving camera or cut).\n\n";
    if (g.timestamps)
    {
        double cpuTotal = 0.0;
        int cpuFrames = 0;
        for (const auto& r : results)
        {
            cpuTotal += r.renderMs;
            cpuFrames += r.timedFrames;
        }
        report << "## GPU dispatch time a frame (ms, average of the measured frames, Vulkan timestamps)\n\n"
               << "Only the denoiser dispatches: uploads, readbacks and the CPU ray tracing are left out (the ray tracing took about "
               << number(cpuFrames ? cpuTotal / cpuFrames : 0.0) << " ms a frame on the CPU here).\n\n| scenario | FFX | SIGMA | SIGMA / FFX |\n|---|---|---|---|\n";
        for (const auto& r : results)
        {
            if (!r.timedFrames) continue;
            const double ff = r.ffxMs / r.timedFrames, sg = r.sigmaMs / r.timedFrames;
            report << "| " << r.name << " | " << number(ff) << " | " << number(sg) << " | " << number(ff > 0 ? sg / ff : 0.0) << " |\n";
        }
    }
    else report << "(No GPU timestamps on this device; no dispatch timing.)\n";
    report << "\nImages: `<out>/<name>.png` and `<out>/frames/<name>/fNNN.png` (truth | 1 ray, FFX | SIGMA). "
           << "Run `python3 tools/denoiser_gpu/make_view.py <out>` for labelled MP4s, GIFs and an HTML page.\n\n";
    for (const auto& r : results) report << "- **" << r.name << "**: " << r.what << "\n";
    std::cout << report.str();
    std::ofstream(o.out + "/report.md") << report.str();
    return 0;
}
