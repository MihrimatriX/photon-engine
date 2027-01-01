// vulkan_device.cpp — Sıfır SDK dinamik Vulkan yükleyici + Vulkan 1.1 Compute / VK_KHR_ray_query
// Donanım RT / 4 aşamalı Wavefront GPU yol izleyici arka ucu.
#include "engine/vulkan_device.h"

#include "core/color/spectral.h"
#include "core/image/cryptomatte.h"
#include "core/math/constants.h"
#include "core/math/frame.h"
#include "core/math/quat.h"
#include "core/threading/parallel.h"
#include "geometry/cylinder.h"
#include "geometry/disk.h"
#include "geometry/mesh.h"
#include "geometry/mesh_instance.h"
#include "geometry/sphere.h"
#include "geometry/triangle.h"
#include "integrators/caustics.h"
#include "lights/area_light.h"
#include "lights/directional_light.h"
#include "lights/environment_light.h"
#include "lights/point_light.h"
#include "lights/shape_lights.h"
#include "lights/spot_light.h"
#include "materials/dielectric.h"
#include "materials/disney.h"
#include "materials/labeled_material.h"
#include "materials/lambertian.h"
#include "materials/microfacet.h"
#include "materials/mirror.h"
#include "volumes/grid_volume.h"
#include "core/platform/path.h"

// Depoda izlenen önceden derlenmiş SPIR-V başlıkları (sıfır Vulkan SDK bağımlılığı).
#include "engine/shaders/pathtracer_rt_spv.h"
#include "engine/shaders/pathtracer_spv.h"
#include "engine/shaders/pathtracer_wf_spv.h"
#include "engine/shaders/caustics_spv.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <mutex>
#include <numeric>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace photon {

// ═══════════════════════════════════════════════════════════════════════════
// Dinamik Vulkan yükleyici (vulkan_abi.h)
// ═══════════════════════════════════════════════════════════════════════════
namespace vk {

namespace {

void* openVulkanLib() {
#if defined(_WIN32)
    return static_cast<void*>(LoadLibraryExA("vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32));
#else
    void* h = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!h) h = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    return h;
#endif
}

template <typename F>
F libSymbol(void* h, const char* name) {
#if defined(_WIN32)
    return reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(h), name)));
#else
    return reinterpret_cast<F>(dlsym(h, name));
#endif
}

template <typename F>
F instProc(PFN_vkGetInstanceProcAddr gipa, VkInstance inst, const char* name) {
    return reinterpret_cast<F>(gipa(inst, name));
}

template <typename F>
F devProc(PFN_vkGetDeviceProcAddr gdpa, VkDevice dev, const char* name) {
    return reinterpret_cast<F>(gdpa(dev, name));
}

} // namespace

const VulkanApi& loadVulkanGlobal() {
    static std::once_flag once;
    static VulkanApi api{};
    std::call_once(once, [] {
        void* h = openVulkanLib();
        if (!h) return;
        api.getInstanceProcAddr = libSymbol<PFN_vkGetInstanceProcAddr>(h, "vkGetInstanceProcAddr");
        if (!api.getInstanceProcAddr) return;
        api.enumerateInstanceVersion = instProc<PFN_vkEnumerateInstanceVersion>(api.getInstanceProcAddr, nullptr, "vkEnumerateInstanceVersion");
        api.createInstance = instProc<PFN_vkCreateInstance>(api.getInstanceProcAddr, nullptr, "vkCreateInstance");
        api.loaded = (api.createInstance != nullptr);
    });
    return api;
}

bool loadVulkanInstance(VkInstance instance, VulkanApi& api) {
    if (!api.getInstanceProcAddr || !instance) return false;
#define VK_INST_FN(field, name) api.field = instProc<PFN_##name>(api.getInstanceProcAddr, instance, #name)
    VK_INST_FN(destroyInstance, vkDestroyInstance);
    VK_INST_FN(enumeratePhysicalDevices, vkEnumeratePhysicalDevices);
    VK_INST_FN(getPhysicalDeviceProperties, vkGetPhysicalDeviceProperties);
    VK_INST_FN(getPhysicalDeviceMemoryProperties, vkGetPhysicalDeviceMemoryProperties);
    VK_INST_FN(getPhysicalDeviceQueueFamilyProperties, vkGetPhysicalDeviceQueueFamilyProperties);
    VK_INST_FN(enumerateDeviceExtensionProperties, vkEnumerateDeviceExtensionProperties);
    VK_INST_FN(getPhysicalDeviceFeatures2, vkGetPhysicalDeviceFeatures2);
    VK_INST_FN(createDevice, vkCreateDevice);
    VK_INST_FN(getDeviceProcAddr, vkGetDeviceProcAddr);
#undef VK_INST_FN
    return api.destroyInstance && api.enumeratePhysicalDevices && api.getPhysicalDeviceProperties &&
           api.getPhysicalDeviceMemoryProperties && api.getPhysicalDeviceQueueFamilyProperties &&
           api.enumerateDeviceExtensionProperties && api.createDevice && api.getDeviceProcAddr;
}

bool loadVulkanDevice(VkDevice device, VulkanApi& api, bool loadRayQuery) {
    if (!api.getDeviceProcAddr || !device) return false;
#define VK_DEV_FN(field, name) api.field = devProc<PFN_##name>(api.getDeviceProcAddr, device, #name)
    VK_DEV_FN(destroyDevice, vkDestroyDevice);
    VK_DEV_FN(getDeviceQueue, vkGetDeviceQueue);
    VK_DEV_FN(deviceWaitIdle, vkDeviceWaitIdle);
    VK_DEV_FN(createBuffer, vkCreateBuffer);
    VK_DEV_FN(destroyBuffer, vkDestroyBuffer);
    VK_DEV_FN(getBufferMemoryRequirements, vkGetBufferMemoryRequirements);
    VK_DEV_FN(allocateMemory, vkAllocateMemory);
    VK_DEV_FN(freeMemory, vkFreeMemory);
    VK_DEV_FN(bindBufferMemory, vkBindBufferMemory);
    VK_DEV_FN(mapMemory, vkMapMemory);
    VK_DEV_FN(unmapMemory, vkUnmapMemory);
    VK_DEV_FN(createShaderModule, vkCreateShaderModule);
    VK_DEV_FN(destroyShaderModule, vkDestroyShaderModule);
    VK_DEV_FN(createDescriptorSetLayout, vkCreateDescriptorSetLayout);
    VK_DEV_FN(destroyDescriptorSetLayout, vkDestroyDescriptorSetLayout);
    VK_DEV_FN(createPipelineLayout, vkCreatePipelineLayout);
    VK_DEV_FN(destroyPipelineLayout, vkDestroyPipelineLayout);
    VK_DEV_FN(createComputePipelines, vkCreateComputePipelines);
    VK_DEV_FN(destroyPipeline, vkDestroyPipeline);
    VK_DEV_FN(createPipelineCache, vkCreatePipelineCache);
    VK_DEV_FN(destroyPipelineCache, vkDestroyPipelineCache);
    VK_DEV_FN(getPipelineCacheData, vkGetPipelineCacheData);
    VK_DEV_FN(createDescriptorPool, vkCreateDescriptorPool);
    VK_DEV_FN(destroyDescriptorPool, vkDestroyDescriptorPool);
    VK_DEV_FN(allocateDescriptorSets, vkAllocateDescriptorSets);
    VK_DEV_FN(updateDescriptorSets, vkUpdateDescriptorSets);
    VK_DEV_FN(createCommandPool, vkCreateCommandPool);
    VK_DEV_FN(destroyCommandPool, vkDestroyCommandPool);
    VK_DEV_FN(allocateCommandBuffers, vkAllocateCommandBuffers);
    VK_DEV_FN(freeCommandBuffers, vkFreeCommandBuffers);
    VK_DEV_FN(resetCommandBuffer, vkResetCommandBuffer);
    VK_DEV_FN(beginCommandBuffer, vkBeginCommandBuffer);
    VK_DEV_FN(endCommandBuffer, vkEndCommandBuffer);
    VK_DEV_FN(cmdBindPipeline, vkCmdBindPipeline);
    VK_DEV_FN(cmdBindDescriptorSets, vkCmdBindDescriptorSets);
    VK_DEV_FN(cmdPushConstants, vkCmdPushConstants);
    VK_DEV_FN(cmdDispatch, vkCmdDispatch);
    VK_DEV_FN(cmdDispatchBase, vkCmdDispatchBase);
    VK_DEV_FN(cmdCopyBuffer, vkCmdCopyBuffer);
    VK_DEV_FN(cmdFillBuffer, vkCmdFillBuffer);
    VK_DEV_FN(cmdPipelineBarrier, vkCmdPipelineBarrier);
    VK_DEV_FN(queueSubmit, vkQueueSubmit);
    VK_DEV_FN(createFence, vkCreateFence);
    VK_DEV_FN(destroyFence, vkDestroyFence);
    VK_DEV_FN(waitForFences, vkWaitForFences);
    VK_DEV_FN(resetFences, vkResetFences);
#undef VK_DEV_FN

    bool ok = api.destroyDevice && api.getDeviceQueue && api.createBuffer && api.allocateMemory &&
              api.bindBufferMemory && api.mapMemory && api.createShaderModule && api.createComputePipelines &&
              api.createDescriptorSetLayout && api.createDescriptorPool && api.allocateDescriptorSets &&
              api.updateDescriptorSets && api.createCommandPool && api.allocateCommandBuffers &&
              api.cmdBindPipeline && api.cmdDispatch && api.cmdDispatchBase && api.cmdCopyBuffer && api.cmdFillBuffer && api.cmdPipelineBarrier &&
              api.queueSubmit && api.createFence && api.waitForFences;
    if (!ok) return false;

    if (loadRayQuery) {
        api.getBufferDeviceAddress = devProc<PFN_vkGetBufferDeviceAddress>(api.getDeviceProcAddr, device, "vkGetBufferDeviceAddress");
        if (!api.getBufferDeviceAddress)
            api.getBufferDeviceAddress = devProc<PFN_vkGetBufferDeviceAddress>(api.getDeviceProcAddr, device, "vkGetBufferDeviceAddressKHR");
        api.createAccelerationStructureKHR = devProc<PFN_vkCreateAccelerationStructureKHR>(api.getDeviceProcAddr, device, "vkCreateAccelerationStructureKHR");
        api.destroyAccelerationStructureKHR = devProc<PFN_vkDestroyAccelerationStructureKHR>(api.getDeviceProcAddr, device, "vkDestroyAccelerationStructureKHR");
        api.getAccelerationStructureBuildSizesKHR = devProc<PFN_vkGetAccelerationStructureBuildSizesKHR>(api.getDeviceProcAddr, device, "vkGetAccelerationStructureBuildSizesKHR");
        api.getAccelerationStructureDeviceAddressKHR = devProc<PFN_vkGetAccelerationStructureDeviceAddressKHR>(api.getDeviceProcAddr, device, "vkGetAccelerationStructureDeviceAddressKHR");
        api.cmdBuildAccelerationStructuresKHR = devProc<PFN_vkCmdBuildAccelerationStructuresKHR>(api.getDeviceProcAddr, device, "vkCmdBuildAccelerationStructuresKHR");
    }
    return true;
}

} // namespace vk

// ═══════════════════════════════════════════════════════════════════════════
// Yardımcılar: bit paketleme, SAH BVH2 kurucu, RT yetenek sorgusu
// ═══════════════════════════════════════════════════════════════════════════
namespace {

float u32ToF32(uint32_t u) {
    float f = 0.0f;
    std::memcpy(&f, &u, sizeof(float));
    return f;
}

float i32ToF32(int32_t i) {
    float f = 0.0f;
    std::memcpy(&f, &i, sizeof(float));
    return f;
}

uint32_t f32ToU32(float f) {
    uint32_t u = 0;
    std::memcpy(&u, &f, sizeof(uint32_t));
    return u;
}

gpu::Vec4 makeV4(const Vec3f& v, float w = 0.0f) { return gpu::Vec4{v.x, v.y, v.z, w}; }
gpu::Vec4 makeC4(const Color3f& c, float w = 0.0f) { return gpu::Vec4{c.r, c.g, c.b, w}; }

void mat4To3x4(const Mat4f& m, float out[3][4]) {
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c) out[r][c] = m.data[r][c];
}

void identity3x4(float out[3][4]) {
    std::memset(out, 0, sizeof(float) * 12);
    out[0][0] = out[1][1] = out[2][2] = 1.0f;
}

bool queryRayQuerySupport(const vk::VulkanApi& api, vk::VkPhysicalDevice phys,
                          const vk::VkPhysicalDeviceProperties& props) {
    if (props.apiVersion < vk::VK_API_VERSION_1_2 || !api.getPhysicalDeviceFeatures2) return false;
    uint32_t extCount = 0;
    if (api.enumerateDeviceExtensionProperties(phys, nullptr, &extCount, nullptr) != vk::VK_SUCCESS || extCount == 0)
        return false;
    std::vector<vk::VkExtensionProperties> exts(extCount);
    if (api.enumerateDeviceExtensionProperties(phys, nullptr, &extCount, exts.data()) != vk::VK_SUCCESS) return false;
    auto hasExt = [&](const char* name) {
        for (const auto& e : exts)
            if (std::strcmp(e.extensionName, name) == 0) return true;
        return false;
    };
    if (!hasExt("VK_KHR_acceleration_structure") || !hasExt("VK_KHR_deferred_host_operations") ||
        !hasExt("VK_KHR_ray_query"))
        return false;

    vk::VkPhysicalDeviceRayQueryFeaturesKHR rq{};
    vk::VkPhysicalDeviceAccelerationStructureFeaturesKHR as{};
    vk::VkPhysicalDeviceBufferDeviceAddressFeatures bda{};
    vk::VkPhysicalDeviceFeatures2 f2{};
    f2.pNext = &bda;
    bda.pNext = &as;
    as.pNext = &rq;
    api.getPhysicalDeviceFeatures2(phys, &f2);
    return bda.bufferDeviceAddress == vk::VK_TRUE && as.accelerationStructure == vk::VK_TRUE &&
           rq.rayQuery == vk::VK_TRUE;
}

uint32_t selectComputeQueueFamily(const vk::VulkanApi& api, vk::VkPhysicalDevice phys) {
    uint32_t count = 0;
    api.getPhysicalDeviceQueueFamilyProperties(phys, &count, nullptr);
    std::vector<vk::VkQueueFamilyProperties> fams(count);
    api.getPhysicalDeviceQueueFamilyProperties(phys, &count, fams.data());
    for (uint32_t i = 0; i < count; ++i) {
        if ((fams[i].queueFlags & vk::VK_QUEUE_COMPUTE_BIT) != 0u) return i;
    }
    return 0u;
}

vk::VkInstance createVulkanInstance(const vk::VulkanApi& globalApi, vk::VulkanApi& outApi, uint32_t* chosenApi = nullptr) {
    if (!globalApi.loaded) return nullptr;
    uint32_t instVer = vk::VK_API_VERSION_1_1;
    if (globalApi.enumerateInstanceVersion) {
        uint32_t v = 0;
        if (globalApi.enumerateInstanceVersion(&v) == vk::VK_SUCCESS && v >= vk::VK_API_VERSION_1_2)
            instVer = vk::VK_API_VERSION_1_2;
    }
    if (chosenApi) *chosenApi = instVer;
    vk::VkApplicationInfo app{};
    app.pApplicationName = "PhotonEngine";
    app.applicationVersion = 5;
    app.pEngineName = "PhotonEngine";
    app.engineVersion = 5;
    app.apiVersion = instVer;

    vk::VkInstanceCreateInfo ci{};
    ci.pApplicationInfo = &app;
    vk::VkInstance inst = nullptr;
    if (globalApi.createInstance(&ci, nullptr, &inst) != vk::VK_SUCCESS || !inst) return nullptr;
    outApi = globalApi;
    if (!vk::loadVulkanInstance(inst, outApi)) {
        if (outApi.destroyInstance) outApi.destroyInstance(inst, nullptr);
        return nullptr;
    }
    return inst;
}

// 1-ilkel/yaprak SAH BVH2 kurucu: prims[] sırası değişmez (RT customIndex+primIndex ile tam uyumlu).
uint32_t buildSahBvh2(const std::vector<AABB>& primBounds, std::vector<uint32_t>& indices,
                      size_t begin, size_t end, std::vector<gpu::GpuBvhNode>& nodes) {
    const uint32_t nodeIdx = static_cast<uint32_t>(nodes.size());
    nodes.emplace_back();

    AABB box = AABB::empty();
    AABB centroidBox = AABB::empty();
    for (size_t i = begin; i < end; ++i) {
        const AABB& b = primBounds[indices[i]];
        box.merge(b);
        centroidBox.merge(b.centroid());
    }
    // Sıfır kalınlıklı kutulara küçük pay ver (düzlem üçgenler)
    box.pMin -= Vec3f(1e-5f);
    box.pMax += Vec3f(1e-5f);

    const size_t count = end - begin;
    if (count <= 1) {
        nodes[nodeIdx].bmin_left = makeV4(box.pMin, u32ToF32(count == 1 ? indices[begin] : 0u));
        nodes[nodeIdx].bmax_meta = makeV4(box.pMax, u32ToF32(0x80000000u | static_cast<uint32_t>(count)));
        return nodeIdx;
    }

    // 8 kutulu SAH bölme
    int bestAxis = -1;
    int bestSplit = -1;
    float bestCost = INFINITY_F;
    const Vec3f cExt = centroidBox.pMax - centroidBox.pMin;
    constexpr int kBins = 8;

    for (int axis = 0; axis < 3; ++axis) {
        const float ext = axis == 0 ? cExt.x : (axis == 1 ? cExt.y : cExt.z);
        if (ext <= 1e-7f) continue;
        const float cMin = axis == 0 ? centroidBox.pMin.x : (axis == 1 ? centroidBox.pMin.y : centroidBox.pMin.z);
        AABB binBox[kBins];
        int binCnt[kBins] = {};
        for (int b = 0; b < kBins; ++b) binBox[b] = AABB::empty();
        for (size_t i = begin; i < end; ++i) {
            const Vec3f c = primBounds[indices[i]].centroid();
            const float v = axis == 0 ? c.x : (axis == 1 ? c.y : c.z);
            int bi = static_cast<int>(((v - cMin) / ext) * static_cast<float>(kBins));
            bi = std::clamp(bi, 0, kBins - 1);
            binBox[bi].merge(primBounds[indices[i]]);
            ++binCnt[bi];
        }
        AABB leftBox[kBins - 1], rightBox[kBins - 1];
        int leftCnt[kBins - 1], rightCnt[kBins - 1];
        AABB accL = AABB::empty();
        int cntL = 0;
        for (int b = 0; b < kBins - 1; ++b) {
            if (binCnt[b] > 0) accL.merge(binBox[b]);
            cntL += binCnt[b];
            leftBox[b] = accL;
            leftCnt[b] = cntL;
        }
        AABB accR = AABB::empty();
        int cntR = 0;
        for (int b = kBins - 1; b > 0; --b) {
            if (binCnt[b] > 0) accR.merge(binBox[b]);
            cntR += binCnt[b];
            rightBox[b - 1] = accR;
            rightCnt[b - 1] = cntR;
        }
        for (int b = 0; b < kBins - 1; ++b) {
            if (leftCnt[b] == 0 || rightCnt[b] == 0) continue;
            const float cost = leftBox[b].surfaceArea() * static_cast<float>(leftCnt[b]) +
                               rightBox[b].surfaceArea() * static_cast<float>(rightCnt[b]);
            if (cost < bestCost) {
                bestCost = cost;
                bestAxis = axis;
                bestSplit = b;
            }
        }
    }

    size_t mid = begin + count / 2;
    if (bestAxis >= 0) {
        const float ext = bestAxis == 0 ? cExt.x : (bestAxis == 1 ? cExt.y : cExt.z);
        const float cMin = bestAxis == 0 ? centroidBox.pMin.x : (bestAxis == 1 ? centroidBox.pMin.y : centroidBox.pMin.z);
        auto it = std::partition(indices.begin() + static_cast<ptrdiff_t>(begin),
                                 indices.begin() + static_cast<ptrdiff_t>(end), [&](uint32_t pi) {
            const Vec3f c = primBounds[pi].centroid();
            const float v = bestAxis == 0 ? c.x : (bestAxis == 1 ? c.y : c.z);
            int bi = std::clamp(static_cast<int>(((v - cMin) / ext) * static_cast<float>(kBins)), 0, kBins - 1);
            return bi <= bestSplit;
        });
        mid = static_cast<size_t>(it - indices.begin());
        if (mid == begin || mid == end) mid = begin + count / 2;
    }

    const uint32_t left = buildSahBvh2(primBounds, indices, begin, mid, nodes);
    const uint32_t right = buildSahBvh2(primBounds, indices, mid, end, nodes);
    nodes[nodeIdx].bmin_left = makeV4(box.pMin, u32ToF32(left));
    nodes[nodeIdx].bmax_meta = makeV4(box.pMax, u32ToF32(right));
    return nodeIdx;
}

std::mutex gHwMutex;
std::unordered_set<std::string> gHardwareVulkanIds;

void setBit64(uint32_t& lo, uint32_t& hi, uint32_t slot) {
    if (slot >= 64u) return;
    if (slot < 32u) lo |= (1u << slot);
    else hi |= (1u << (slot - 32u));
}

} // namespace

// ═══════════════════════════════════════════════════════════════════════════
// Cihaz tarama ve fabrika
// ═══════════════════════════════════════════════════════════════════════════

std::vector<DeviceInfo> probeVulkanDevices() {
    std::vector<DeviceInfo> out;
    const vk::VulkanApi& globalApi = vk::loadVulkanGlobal();
    if (!globalApi.loaded) return out;
    vk::VulkanApi api{};
    vk::VkInstance inst = createVulkanInstance(globalApi, api);
    if (!inst) return out;

    uint32_t count = 0;
    if (api.enumeratePhysicalDevices(inst, &count, nullptr) == vk::VK_SUCCESS && count > 0) {
        std::vector<vk::VkPhysicalDevice> phys(count);
        if (api.enumeratePhysicalDevices(inst, &count, phys.data()) == vk::VK_SUCCESS) {
            std::lock_guard<std::mutex> lk(gHwMutex);
            gHardwareVulkanIds.clear();
            for (uint32_t i = 0; i < count; ++i) {
                vk::VkPhysicalDeviceProperties props{};
                api.getPhysicalDeviceProperties(phys[i], &props);
                vk::VkPhysicalDeviceMemoryProperties mem{};
                api.getPhysicalDeviceMemoryProperties(phys[i], &mem);
                uint64_t vram = 0;
                for (uint32_t h = 0; h < mem.memoryHeapCount; ++h) {
                    if ((mem.memoryHeaps[h].flags & vk::VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0u)
                        vram += mem.memoryHeaps[h].size;
                }
                const bool rt = queryRayQuerySupport(api, phys[i], props);
                const bool isHw = props.deviceType == vk::VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ||
                                  props.deviceType == vk::VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;

                DeviceInfo d;
                d.id = "vulkan:" + std::to_string(i);
                d.kind = DeviceKind::Vulkan;
                d.name = props.deviceName;
                d.memoryBytes = vram;
                d.computeMajor = static_cast<int>(vk::apiVersionMajor(props.apiVersion));
                d.computeMinor = static_cast<int>(vk::apiVersionMinor(props.apiVersion));
                d.hardwareRayTracing = rt;
                d.usable = true;
                std::ostringstream note;
                note << "Vulkan " << d.computeMajor << "." << d.computeMinor;
                if (rt) note << ", Donanım RT (VK_KHR_ray_query) + Wavefront";
                else note << ", Compute SAH BVH2 + Wavefront";
                if (props.deviceType == vk::VK_PHYSICAL_DEVICE_TYPE_CPU) note << " (yazılım sürücü)";
                d.note = note.str();
                if (isHw) gHardwareVulkanIds.insert(d.id);
                out.push_back(std::move(d));
            }
        }
    }
    api.destroyInstance(inst, nullptr);
    return out;
}

bool isVulkanHardwareGpu(const std::string& id) {
    std::lock_guard<std::mutex> lk(gHwMutex);
    return gHardwareVulkanIds.count(id) > 0;
}

std::unique_ptr<RenderDevice> createVulkanDevice(int physicalIndex, const DeviceInfo& info, std::string* error) {
    auto dev = std::make_unique<VulkanDevice>(physicalIndex, info);
    if (!dev->init(error)) return nullptr;
    return dev;
}

// ═══════════════════════════════════════════════════════════════════════════
// VulkanDevice yaşam döngüsü
// ═══════════════════════════════════════════════════════════════════════════

VulkanDevice::VulkanDevice(int physicalIndex, DeviceInfo info)
    : m_physIndex(physicalIndex), m_info(std::move(info)) {}

VulkanDevice::~VulkanDevice() {
    if (m_device && m_vk.deviceWaitIdle) m_vk.deviceWaitIdle(m_device);
    destroyTlas();
    destroyAllBlas();
    destroyPipelines();
    auto freeBuf = [&](GpuBuffer& b) { destroyBuffer(b); };
    freeBuf(m_uboBuf);
    freeBuf(m_primBuf);
    freeBuf(m_bvhBuf);
    freeBuf(m_matBuf);
    freeBuf(m_lightBuf);
    freeBuf(m_texInfoBuf);
    freeBuf(m_texPixBuf);
    m_texUploaded.clear();
    m_texUploadedInfo.clear();
    freeBuf(m_envPixBuf);
    freeBuf(m_linkBuf);
    freeBuf(m_motionBuf);
    freeBuf(m_bsdfLutBuf);
    freeBuf(m_primTanBuf);
    freeBuf(m_volBuf);
    freeBuf(m_volDataBuf);
    freeBuf(m_labelBuf);
    freeBuf(m_lightSampBuf);
    freeBuf(m_lightNodeBuf);
    freeBuf(m_causticGridBuf);
    freeBuf(m_causticPhotonBuf);
    freeBuf(m_causticInfoBuf);
    freeBuf(m_outBeautyBuf);
    freeBuf(m_outAovBuf);
    freeBuf(m_outPassBuf);
    freeBuf(m_wfPathBuf);
    freeBuf(m_wfRayABuf);
    freeBuf(m_wfRayBBuf);
    freeBuf(m_wfHitBuf);
    freeBuf(m_wfShadowBuf);
    freeBuf(m_wfCntBuf);
    freeBuf(m_stagingBuf);
    freeBuf(m_readbackBuf);
    if (m_fence && m_vk.destroyFence) m_vk.destroyFence(m_device, m_fence, nullptr);
    if (m_cmdPool && m_vk.destroyCommandPool) m_vk.destroyCommandPool(m_device, m_cmdPool, nullptr);
    if (m_device && m_vk.destroyDevice) m_vk.destroyDevice(m_device, nullptr);
    if (m_instance && m_vk.destroyInstance) m_vk.destroyInstance(m_instance, nullptr);
}

DeviceFeatures VulkanDevice::features() const {
    DeviceFeatures f;
    f.aovs = true;
    f.lightPasses = true;
    f.adaptiveSampling = false;
    return f;
}

bool VulkanDevice::init(std::string* error) {
    const vk::VulkanApi& globalApi = vk::loadVulkanGlobal();
    if (!globalApi.loaded) {
        if (error) *error = "Vulkan sürücüsü (libvulkan / vulkan-1.dll) bulunamadı";
        return false;
    }
    m_instance = createVulkanInstance(globalApi, m_vk);
    if (!m_instance) {
        if (error) *error = "VkInstance oluşturulamadı";
        return false;
    }

    uint32_t count = 0;
    if (m_vk.enumeratePhysicalDevices(m_instance, &count, nullptr) != vk::VK_SUCCESS ||
        m_physIndex < 0 || static_cast<uint32_t>(m_physIndex) >= count) {
        if (error) *error = "Vulkan fiziksel cihazı bulunamadı";
        return false;
    }
    std::vector<vk::VkPhysicalDevice> phys(count);
    m_vk.enumeratePhysicalDevices(m_instance, &count, phys.data());
    m_phys = phys[static_cast<size_t>(m_physIndex)];

    vk::VkPhysicalDeviceProperties props{};
    m_vk.getPhysicalDeviceProperties(m_phys, &props);
    m_vk.getPhysicalDeviceMemoryProperties(m_phys, &m_memProps);
    m_discrete = props.deviceType == vk::VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    m_hardware = m_discrete || props.deviceType == vk::VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    for (uint32_t i = 0; i < m_memProps.memoryHeapCount; ++i)
        if ((m_memProps.memoryHeaps[i].flags & vk::VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0u)
            m_vramBytes = std::max(m_vramBytes, m_memProps.memoryHeaps[i].size);
    {
        // VkPhysicalDeviceLimits 8 bayta hizalıdır (yapıda 296. bayt, bu alanın 4. baytı); maxStorageBufferRange
        // sekizinci uint32'sidir. Belirtim en az 128 MB ister.
        uint32_t range = 0;
        std::memcpy(&range, props.limitsAndSparse + 4 + 7 * sizeof(uint32_t), sizeof(range));
        m_texBudget = std::max<uint64_t>(128ull << 20, std::min<uint64_t>(range, m_vramBytes / 2));
    }
    {
        KernelCacheTarget t;
        t.vendorId = props.vendorID;
        t.deviceId = props.deviceID;
        t.driverVersion = props.driverVersion;
        static_assert(sizeof(t.uuid) == sizeof(props.pipelineCacheUUID));
        std::memcpy(t.uuid, props.pipelineCacheUUID, sizeof(t.uuid));
        m_kernelCache = std::make_unique<KernelCache>(userDataDir() / "gpu_cache", t);
    }
    m_queueFamily = selectComputeQueueFamily(m_vk, m_phys);
    m_hasRayQuery = queryRayQuerySupport(m_vk, m_phys, props);

    float prio = 1.0f;
    vk::VkDeviceQueueCreateInfo qci{};
    qci.queueFamilyIndex = m_queueFamily;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;

    std::vector<const char*> exts;
    vk::VkPhysicalDeviceBufferDeviceAddressFeatures bda{};
    vk::VkPhysicalDeviceAccelerationStructureFeaturesKHR asFeat{};
    vk::VkPhysicalDeviceRayQueryFeaturesKHR rqFeat{};

    vk::VkDeviceCreateInfo dci{};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;

    if (m_hasRayQuery) {
        exts = {
            "VK_KHR_acceleration_structure",
            "VK_KHR_deferred_host_operations",
            "VK_KHR_ray_query",
        };
        bda.bufferDeviceAddress = vk::VK_TRUE;
        asFeat.accelerationStructure = vk::VK_TRUE;
        rqFeat.rayQuery = vk::VK_TRUE;
        bda.pNext = &asFeat;
        asFeat.pNext = &rqFeat;
        dci.pNext = &bda;
        dci.enabledExtensionCount = static_cast<uint32_t>(exts.size());
        dci.ppEnabledExtensionNames = exts.data();
    }

    if (m_vk.createDevice(m_phys, &dci, nullptr, &m_device) != vk::VK_SUCCESS || !m_device) {
        // RT uzantılarıyla açılmazsa düz Vulkan 1.1 Compute'a düş
        if (m_hasRayQuery) {
            m_hasRayQuery = false;
            m_info.hardwareRayTracing = false;
            dci.pNext = nullptr;
            dci.enabledExtensionCount = 0;
            dci.ppEnabledExtensionNames = nullptr;
            if (m_vk.createDevice(m_phys, &dci, nullptr, &m_device) != vk::VK_SUCCESS || !m_device) {
                if (error) *error = "VkDevice oluşturulamadı";
                return false;
            }
        } else {
            if (error) *error = "VkDevice oluşturulamadı";
            return false;
        }
    }

    if (!vk::loadVulkanDevice(m_device, m_vk, m_hasRayQuery)) {
        if (error) *error = "Vulkan cihaz işlevleri yüklenemedi";
        return false;
    }
    if (m_hasRayQuery && (!m_vk.getBufferDeviceAddress || !m_vk.createAccelerationStructureKHR ||
                          !m_vk.getAccelerationStructureBuildSizesKHR ||
                          !m_vk.getAccelerationStructureDeviceAddressKHR || !m_vk.cmdBuildAccelerationStructuresKHR)) {
        m_hasRayQuery = false;
        m_info.hardwareRayTracing = false;
    }

    m_vk.getDeviceQueue(m_device, m_queueFamily, 0, &m_queue);

    vk::VkCommandPoolCreateInfo cpci{};
    cpci.flags = vk::VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpci.queueFamilyIndex = m_queueFamily;
    if (m_vk.createCommandPool(m_device, &cpci, nullptr, &m_cmdPool) != vk::VK_SUCCESS) {
        if (error) *error = "VkCommandPool oluşturulamadı";
        return false;
    }

    vk::VkCommandBufferAllocateInfo cbai{};
    cbai.commandPool = m_cmdPool;
    cbai.level = vk::VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = 1;
    if (m_vk.allocateCommandBuffers(m_device, &cbai, &m_cmdBuf) != vk::VK_SUCCESS) {
        if (error) *error = "VkCommandBuffer ayrılamadı";
        return false;
    }

    vk::VkFenceCreateInfo fci{};
    if (m_vk.createFence(m_device, &fci, nullptr, &m_fence) != vk::VK_SUCCESS) {
        if (error) *error = "VkFence oluşturulamadı";
        return false;
    }

    if (!createPipelines(error)) return false;

    // UBO ve başlangıç boş tamponları
    if (!createBuffer(sizeof(gpu::GpuUniforms), vk::VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, m_uboBuf, false,
                      BufferHome::Upload)) {
        if (error) *error = "UBO tamponu oluşturulamadı";
        return false;
    }
    const uint32_t dummy[16] = {};
    uploadBuffer(dummy, sizeof(dummy), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_primBuf);
    uploadBuffer(dummy, sizeof(dummy), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_bvhBuf);
    uploadBuffer(dummy, sizeof(dummy), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_matBuf);
    uploadBuffer(dummy, sizeof(dummy), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_lightBuf);
    uploadBuffer(dummy, sizeof(dummy), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_texInfoBuf);
    uploadBuffer(dummy, sizeof(dummy), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_texPixBuf);
    uploadBuffer(dummy, sizeof(dummy), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_envPixBuf);
    uploadBuffer(dummy, sizeof(dummy), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_linkBuf);
    uploadBuffer(dummy, sizeof(dummy), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_motionBuf);
    uploadBuffer(dummy, sizeof(dummy), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_primTanBuf);
    uploadBuffer(dummy, sizeof(dummy), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_volBuf);
    uploadBuffer(dummy, sizeof(dummy), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_volDataBuf);
    uploadBuffer(dummy, sizeof(dummy), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_labelBuf);
    uploadBuffer(dummy, sizeof(dummy), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_lightSampBuf);
    uploadBuffer(dummy, sizeof(dummy), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_lightNodeBuf);
    // Disney/OpenPBR katman enerjisi, çoklu saçılma ve sheen tabloları: CPU ile birebir aynı sayılar.
    std::vector<float> lut = microfacetEnergyTables();
    const std::vector<float> lambda = wavelengthSamplingTable(); // dispersiyon (pt_media.glsl LUT_LAMBDA_*)
    lut.insert(lut.end(), lambda.begin(), lambda.end());
    uploadBuffer(lut.data(), lut.size() * sizeof(float), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_bsdfLutBuf);
    return true;
}

int VulkanDevice::findMemoryType(uint32_t typeBits, vk::VkFlags required, vk::VkFlags avoid) const {
    for (uint32_t i = 0; i < m_memProps.memoryTypeCount; ++i) {
        const vk::VkFlags f = m_memProps.memoryTypes[i].propertyFlags;
        if ((typeBits & (1u << i)) != 0u && (f & required) == required && (f & avoid) == 0u) return static_cast<int>(i);
    }
    return -1;
}

bool VulkanDevice::createBuffer(vk::VkDeviceSize size, vk::VkFlags usage, GpuBuffer& out, bool deviceAddress,
                                BufferHome home) {
    destroyBuffer(out);
    const vk::VkDeviceSize allocSz = std::max<vk::VkDeviceSize>(size, 64ull);
    vk::VkBufferCreateInfo bci{};
    bci.size = allocSz;
    bci.usage = usage | vk::VK_BUFFER_USAGE_TRANSFER_SRC_BIT | vk::VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                (deviceAddress ? vk::VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT : 0u);
    bci.sharingMode = vk::VK_SHARING_MODE_EXCLUSIVE;
    if (m_vk.createBuffer(m_device, &bci, nullptr, &out.buf) != vk::VK_SUCCESS) return false;

    vk::VkMemoryRequirements req{};
    m_vk.getBufferMemoryRequirements(m_device, out.buf, &req);

    vk::VkMemoryAllocateFlagsInfo afi{};
    afi.flags = vk::VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    vk::VkMemoryAllocateInfo mai{};
    mai.allocationSize = req.size;
    if (deviceAddress) mai.pNext = &afi;

    // Tercih sırası. Son çare her zaman CPU'nun gördüğü bellektir: VRAM dolunca yavaş ama çalışır.
    constexpr vk::VkFlags kLocal = vk::VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    constexpr vk::VkFlags kVisible = vk::VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
    constexpr vk::VkFlags kMapped = kVisible | vk::VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    std::array<int, 3> types = {-1, -1, findMemoryType(req.memoryTypeBits, kMapped)};
    if (home == BufferHome::Readback) {
        types[0] = findMemoryType(req.memoryTypeBits, kMapped | vk::VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
    } else if (home == BufferHome::Device && m_discrete) {
        types[0] = findMemoryType(req.memoryTypeBits, kLocal, kVisible);
        types[1] = findMemoryType(req.memoryTypeBits, kLocal);
    } else if (home == BufferHome::Device) {
        types[0] = findMemoryType(req.memoryTypeBits, kLocal | kMapped); // tümleşik / yazılım: kopyasız
    }
    for (const int t : types) {
        if (t < 0) continue;
        mai.memoryTypeIndex = static_cast<uint32_t>(t);
        if (m_vk.allocateMemory(m_device, &mai, nullptr, &out.mem) == vk::VK_SUCCESS) break;
        out.mem = vk::VK_NULL_HANDLE;
    }
    if (out.mem == vk::VK_NULL_HANDLE) {
        m_vk.destroyBuffer(m_device, out.buf, nullptr);
        out.buf = vk::VK_NULL_HANDLE;
        return false;
    }
    const bool mappable = (m_memProps.memoryTypes[mai.memoryTypeIndex].propertyFlags & kMapped) == kMapped;
    if (m_vk.bindBufferMemory(m_device, out.buf, out.mem, 0) != vk::VK_SUCCESS) {
        destroyBuffer(out);
        return false;
    }
    if (mappable && m_vk.mapMemory(m_device, out.mem, 0, allocSz, 0, &out.mapped) != vk::VK_SUCCESS) {
        destroyBuffer(out);
        return false;
    }
    out.size = allocSz;
    if (deviceAddress && m_vk.getBufferDeviceAddress) {
        vk::VkBufferDeviceAddressInfo bda{};
        bda.buffer = out.buf;
        out.addr = m_vk.getBufferDeviceAddress(m_device, &bda);
    }
    return true;
}

void VulkanDevice::destroyBuffer(GpuBuffer& b) {
    if (!m_device) return;
    if (b.mapped && b.mem) {
        m_vk.unmapMemory(m_device, b.mem);
        b.mapped = nullptr;
    }
    if (b.buf) {
        m_vk.destroyBuffer(m_device, b.buf, nullptr);
        b.buf = vk::VK_NULL_HANDLE;
    }
    if (b.mem) {
        m_vk.freeMemory(m_device, b.mem, nullptr);
        b.mem = vk::VK_NULL_HANDLE;
    }
    b.size = 0;
    b.addr = 0;
}

bool VulkanDevice::uploadBuffer(const void* data, vk::VkDeviceSize bytes, vk::VkFlags usage, GpuBuffer& out,
                                bool deviceAddress) {
    const vk::VkDeviceSize need = std::max<vk::VkDeviceSize>(bytes, 64ull);
    const bool needAlloc = (out.buf == vk::VK_NULL_HANDLE || out.size < need || (deviceAddress && out.addr == 0));
    if (needAlloc) {
        if (!createBuffer(need, usage, out, deviceAddress)) return false;
        m_descriptorsDirty = true;
    }
    static const uint8_t kZeros[64] = {};
    const bool empty = !data || bytes == 0;
    const void* src = empty ? kZeros : data;
    const vk::VkDeviceSize n = empty ? sizeof(kZeros) : bytes;
    if (!out.mapped) return stagingUpload(out, src, n);
    std::memcpy(out.mapped, src, static_cast<size_t>(n));
    return true;
}

bool VulkanDevice::stagingUpload(const GpuBuffer& dst, const void* data, vk::VkDeviceSize bytes) {
    constexpr vk::VkDeviceSize kChunk = 32ull << 20;
    const vk::VkDeviceSize want = std::clamp<vk::VkDeviceSize>(bytes, 1ull << 20, kChunk);
    if (m_stagingBuf.size < want && !createBuffer(want, 0, m_stagingBuf, false, BufferHome::Upload)) return false;
    const auto* src = static_cast<const uint8_t*>(data);
    for (vk::VkDeviceSize off = 0; off < bytes;) {
        vk::VkBufferCopy region{};
        region.dstOffset = off;
        region.size = std::min(bytes - off, m_stagingBuf.size);
        std::memcpy(m_stagingBuf.mapped, src + off, static_cast<size_t>(region.size));
        if (!beginCommands()) return false;
        m_vk.cmdCopyBuffer(m_cmdBuf, m_stagingBuf.buf, dst.buf, 1, &region);
        fullBarrier();
        m_vk.endCommandBuffer(m_cmdBuf);
        if (!submitAndWait(m_cmdBuf)) return false;
        off += region.size;
    }
    return true;
}

bool VulkanDevice::beginCommands() {
    m_vk.resetCommandBuffer(m_cmdBuf, 0);
    vk::VkCommandBufferBeginInfo bi{};
    bi.flags = vk::VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    return m_vk.beginCommandBuffer(m_cmdBuf, &bi) == vk::VK_SUCCESS;
}

void VulkanDevice::fullBarrier() {
    vk::VkMemoryBarrier mb{};
    mb.srcAccessMask = vk::VK_ACCESS_MEMORY_WRITE_BIT;
    mb.dstAccessMask = vk::VK_ACCESS_MEMORY_READ_BIT | vk::VK_ACCESS_MEMORY_WRITE_BIT;
    m_vk.cmdPipelineBarrier(m_cmdBuf, vk::VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, vk::VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0,
                            1, &mb, 0, nullptr, 0, nullptr);
}

bool VulkanDevice::submitAndWait(vk::VkCommandBuffer cmd) {
    m_vk.resetFences(m_device, 1, &m_fence);
    vk::VkSubmitInfo si{};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    vk::VkResult r = m_vk.queueSubmit(m_queue, 1, &si, m_fence);
    if (r == vk::VK_SUCCESS) r = m_vk.waitForFences(m_device, 1, &m_fence, vk::VK_TRUE, ~0ull);
    if (r != vk::VK_SUCCESS)
        std::cerr << "Vulkan: GPU gönderimi başarısız (VkResult " << static_cast<int>(r) << ")" << std::endl;
    return r == vk::VK_SUCCESS;
}

// ═══════════════════════════════════════════════════════════════════════════
// Boru hatları (Compute + Hardware RT + 4 aşamalı Wavefront)
// ═══════════════════════════════════════════════════════════════════════════

bool VulkanDevice::createPipelines(std::string* error) {
    auto makeDsl = [&](bool withAs, bool withWf, vk::VkDescriptorSetLayout& out) -> bool {
        std::vector<vk::VkDescriptorSetLayoutBinding> b;
        auto addB = [&](uint32_t binding, vk::VkDescriptorType t) {
            vk::VkDescriptorSetLayoutBinding d{};
            d.binding = binding;
            d.descriptorType = t;
            d.descriptorCount = 1;
            d.stageFlags = vk::VK_SHADER_STAGE_COMPUTE_BIT;
            b.push_back(d);
        };
        addB(0, vk::VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
        for (uint32_t i = 1; i <= 12; ++i) addB(i, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        if (withAs) addB(13, vk::VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR);
        if (withWf) {
            for (uint32_t i = 14; i <= 19; ++i) addB(i, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        }
        addB(20, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        addB(21, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        addB(22, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        addB(23, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        addB(24, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        addB(25, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        for (uint32_t i = 26; i <= 29; ++i) addB(i, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        vk::VkDescriptorSetLayoutCreateInfo ci{};
        ci.bindingCount = static_cast<uint32_t>(b.size());
        ci.pBindings = b.data();
        return m_vk.createDescriptorSetLayout(m_device, &ci, nullptr, &out) == vk::VK_SUCCESS;
    };

    auto makeLayout = [&](vk::VkDescriptorSetLayout dsl, uint32_t pushBytes, vk::VkPipelineLayout& out) -> bool {
        vk::VkPushConstantRange pcr{};
        pcr.stageFlags = vk::VK_SHADER_STAGE_COMPUTE_BIT;
        pcr.offset = 0;
        pcr.size = pushBytes;
        vk::VkPipelineLayoutCreateInfo ci{};
        ci.setLayoutCount = 1;
        ci.pSetLayouts = &dsl;
        if (pushBytes > 0) {
            ci.pushConstantRangeCount = 1;
            ci.pPushConstantRanges = &pcr;
        }
        return m_vk.createPipelineLayout(m_device, &ci, nullptr, &out) == vk::VK_SUCCESS;
    };

    if (!makeDsl(false, false, m_dslCompute) || !makeDsl(false, true, m_dslWf) ||
        !makeLayout(m_dslCompute, 0, m_plCompute) || !makeLayout(m_dslWf, 16, m_plWf)) {
        if (error) *error = "Compute tanımlayıcı düzeni oluşturulamadı";
        return false;
    }
    if (m_hasRayQuery) {
        if (!makeDsl(true, false, m_dslRt) || !makeDsl(true, true, m_dslWfRt) ||
            !makeLayout(m_dslRt, 0, m_plRt) || !makeLayout(m_dslWfRt, 16, m_plWfRt)) {
            m_hasRayQuery = false;
            m_info.hardwareRayTracing = false;
        }
    }

    // Boru hatları tembel (lazy) derlenir: yalnızca kullanılan mod (Megakernel / RT / Wavefront)
    // ilk render çağrısında SPIR-V'den derlenir (soğuk başlangıcı 3-7× hızlandırır).

    std::vector<vk::VkDescriptorPoolSize> poolSizes = {
        {vk::VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 4},
        {vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 160},
    };
    if (m_hasRayQuery) poolSizes.push_back({vk::VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 4});

    vk::VkDescriptorPoolCreateInfo dpci{};
    dpci.maxSets = 4;
    dpci.poolSizeCount = static_cast<uint32_t>(poolSizes.size());
    dpci.pPoolSizes = poolSizes.data();
    if (m_vk.createDescriptorPool(m_device, &dpci, nullptr, &m_descPool) != vk::VK_SUCCESS) {
        if (error) *error = "VkDescriptorPool oluşturulamadı";
        return false;
    }

    auto allocDs = [&](vk::VkDescriptorSetLayout dsl, vk::VkDescriptorSet& out) -> bool {
        vk::VkDescriptorSetAllocateInfo ai{};
        ai.descriptorPool = m_descPool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &dsl;
        return m_vk.allocateDescriptorSets(m_device, &ai, &out) == vk::VK_SUCCESS;
    };
    if (!allocDs(m_dslCompute, m_dsCompute) || !allocDs(m_dslWf, m_dsWf)) {
        if (error) *error = "VkDescriptorSet ayrılamadı";
        return false;
    }
    if (m_hasRayQuery) {
        if (!allocDs(m_dslRt, m_dsRt) || !allocDs(m_dslWfRt, m_dsWfRt)) {
            m_hasRayQuery = false;
            m_info.hardwareRayTracing = false;
        }
    }
    return true;
}

bool VulkanDevice::compileComputePipe(const uint32_t* spv, size_t spvBytes,
                                      vk::VkPipelineLayout pl, vk::VkPipeline& out) {
    if (out) return true;
    vk::VkShaderModuleCreateInfo smci{};
    smci.codeSize = spvBytes;
    smci.pCode = spv;
    vk::VkShaderModule sm = vk::VK_NULL_HANDLE;
    if (m_vk.createShaderModule(m_device, &smci, nullptr, &sm) != vk::VK_SUCCESS) return false;
    vk::VkComputePipelineCreateInfo pci{};
    pci.flags = vk::VK_PIPELINE_CREATE_DISPATCH_BASE_BIT; // megakernel bant bant gönderilir
    pci.stage.stage = vk::VK_SHADER_STAGE_COMPUTE_BIT;
    pci.stage.module = sm;
    pci.stage.pName = "main";
    pci.layout = pl;
    vk::VkPipelineCache cache = vk::VK_NULL_HANDLE;
    std::vector<uint8_t> stored;
    if (m_kernelCache && m_vk.createPipelineCache && m_vk.destroyPipelineCache && m_vk.getPipelineCacheData) {
        stored = m_kernelCache->load(spv, spvBytes);
        vk::VkPipelineCacheCreateInfo cci{};
        cci.initialDataSize = stored.size();
        cci.pInitialData = stored.empty() ? nullptr : stored.data();
        if (m_vk.createPipelineCache(m_device, &cci, nullptr, &cache) != vk::VK_SUCCESS) cache = vk::VK_NULL_HANDLE;
    }
    const vk::VkResult r = m_vk.createComputePipelines(m_device, cache, 1, &pci, nullptr, &out);
    m_vk.destroyShaderModule(m_device, sm, nullptr);
    if (cache) {
        size_t size = 0;
        if (r == vk::VK_SUCCESS && stored.empty() && m_vk.getPipelineCacheData(m_device, cache, &size, nullptr) == vk::VK_SUCCESS && size > 0) {
            std::vector<uint8_t> data(size);
            if (m_vk.getPipelineCacheData(m_device, cache, &size, data.data()) == vk::VK_SUCCESS) {
                data.resize(size);
                m_kernelCache->store(spv, spvBytes, data);
            }
        }
        m_vk.destroyPipelineCache(m_device, cache, nullptr);
    }
    return r == vk::VK_SUCCESS;
}

bool VulkanDevice::ensureComputePipeline() {
    return compileComputePipe(shaders::kPathTracerComputeSpv, shaders::kPathTracerComputeSpvSize,
                              m_plCompute, m_pipeCompute);
}

bool VulkanDevice::ensureRtPipeline() {
    if (!m_hasRayQuery) return false;
    if (!compileComputePipe(shaders::kPathTracerRayQuerySpv, shaders::kPathTracerRayQuerySpvSize,
                            m_plRt, m_pipeRt)) {
        m_hasRayQuery = false;
        m_info.hardwareRayTracing = false;
        return false;
    }
    return true;
}

bool VulkanDevice::ensureWfPipelines(bool wantRt) {
    if (!compileComputePipe(shaders::kWfGenSpv, shaders::kWfGenSpvSize, m_plWf, m_pipeWfGen)) return false;
    if (wantRt && m_hasRayQuery)
        return compileComputePipe(shaders::kWfIntersectRtSpv, shaders::kWfIntersectRtSpvSize, m_plWfRt, m_pipeWfIntersectRt) &&
               compileComputePipe(shaders::kWfShadeRtSpv, shaders::kWfShadeRtSpvSize, m_plWfRt, m_pipeWfShadeRt) &&
               compileComputePipe(shaders::kWfShadowRtSpv, shaders::kWfShadowRtSpvSize, m_plWfRt, m_pipeWfShadowRt);
    return compileComputePipe(shaders::kWfIntersectSpv, shaders::kWfIntersectSpvSize, m_plWf, m_pipeWfIntersect) &&
           compileComputePipe(shaders::kWfShadeSpv, shaders::kWfShadeSpvSize, m_plWf, m_pipeWfShade) &&
           compileComputePipe(shaders::kWfShadowSpv, shaders::kWfShadowSpvSize, m_plWf, m_pipeWfShadow);
}

bool VulkanDevice::ensureCausticPipeline(bool wantRt) {
    if (wantRt) return compileComputePipe(shaders::kCausticsRtSpv, shaders::kCausticsRtSpvSize, m_plWfRt, m_pipeCausticsRt);
    return compileComputePipe(shaders::kCausticsSpv, shaders::kCausticsSpvSize, m_plWf, m_pipeCaustics);
}

void VulkanDevice::prepare(const RenderSettings& settings) {
    // render() ile aynı seçim; donanım RT'nin kullanılacağı varsayılır (sahnede üçgen yoksa kalan
    // çekirdekler ilk render'da derlenir).
    if (settings.gpuMode == GpuMode::Wavefront || (settings.gpuMode == GpuMode::Auto && m_hardware))
        ensureWfPipelines(m_hasRayQuery);
    else if (settings.gpuMode == GpuMode::Megakernel || !ensureRtPipeline())
        ensureComputePipeline();
}

void VulkanDevice::destroyPipelines() {
    if (!m_device) return;
    auto dp = [&](vk::VkPipeline& p) { if (p) { m_vk.destroyPipeline(m_device, p, nullptr); p = vk::VK_NULL_HANDLE; } };
    auto dpl = [&](vk::VkPipelineLayout& l) { if (l) { m_vk.destroyPipelineLayout(m_device, l, nullptr); l = vk::VK_NULL_HANDLE; } };
    auto ddsl = [&](vk::VkDescriptorSetLayout& l) { if (l) { m_vk.destroyDescriptorSetLayout(m_device, l, nullptr); l = vk::VK_NULL_HANDLE; } };
    dp(m_pipeCompute);
    dp(m_pipeRt);
    dp(m_pipeWfGen);
    dp(m_pipeWfIntersect);
    dp(m_pipeWfIntersectRt);
    dp(m_pipeWfShade);
    dp(m_pipeWfShadow);
    dp(m_pipeWfShadeRt);
    dp(m_pipeWfShadowRt);
    dp(m_pipeCaustics);
    dp(m_pipeCausticsRt);
    dpl(m_plCompute);
    dpl(m_plRt);
    dpl(m_plWf);
    dpl(m_plWfRt);
    ddsl(m_dslCompute);
    ddsl(m_dslRt);
    ddsl(m_dslWf);
    ddsl(m_dslWfRt);
    if (m_descPool) {
        m_vk.destroyDescriptorPool(m_device, m_descPool, nullptr);
        m_descPool = vk::VK_NULL_HANDLE;
    }
}

void VulkanDevice::destroyTlas() {
    if (!m_device) return;
    if (m_tlas && m_vk.destroyAccelerationStructureKHR) {
        m_vk.destroyAccelerationStructureKHR(m_device, m_tlas, nullptr);
        m_tlas = vk::VK_NULL_HANDLE;
    }
    destroyBuffer(m_tlasBuf);
    destroyBuffer(m_tlasInstBuf);
}

void VulkanDevice::destroyAllBlas() {
    if (!m_device) return;
    auto freeBlas = [&](CachedBlas& blas) {
        if (blas.handle && m_vk.destroyAccelerationStructureKHR)
            m_vk.destroyAccelerationStructureKHR(m_device, blas.handle, nullptr);
        destroyBuffer(blas.asBuf);
        destroyBuffer(blas.vertBuf);
        destroyBuffer(blas.idxBuf);
    };
    for (auto& [k, blas] : m_blasCache) freeBlas(blas);
    m_blasCache.clear();
    for (auto& [k, blas] : m_standaloneBlasCache) freeBlas(blas);
    m_standaloneBlasCache.clear();
}

// ═══════════════════════════════════════════════════════════════════════════
// Donanım RT BLAS & TLAS kurulumu
// ═══════════════════════════════════════════════════════════════════════════

bool VulkanDevice::buildOrReuseBlasForMesh(const TriangleMesh* mesh, CachedBlas& out) {
    if (!mesh || mesh->numTriangles() == 0) return false;
    if (auto it = m_blasCache.find(mesh); it != m_blasCache.end()) {
        out = it->second;
        return true;
    }

    const auto& verts = mesh->positions();
    const auto& indices = mesh->indices();
    const uint32_t triCount = static_cast<uint32_t>(mesh->numTriangles());
    std::vector<float> pos;
    pos.reserve(verts.size() * 3);
    for (const Vec3f& v : verts) {
        pos.push_back(v.x);
        pos.push_back(v.y);
        pos.push_back(v.z);
    }

    CachedBlas blas;
    blas.triCount = triCount;
    const vk::VkFlags inUsage = vk::VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
    if (!uploadBuffer(pos.data(), pos.size() * sizeof(float), inUsage, blas.vertBuf, true) ||
        !uploadBuffer(indices.data(), indices.size() * sizeof(uint32_t), inUsage, blas.idxBuf, true)) {
        return false;
    }

    vk::VkAccelerationStructureGeometryKHR geom{};
    geom.geometryType = vk::VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    geom.flags = 0; // cameraInvisible / cutout aday filtrelemesine izin ver
    geom.geometry.triangles.sType = vk::VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    geom.geometry.triangles.vertexFormat = vk::VK_FORMAT_R32G32B32_SFLOAT;
    geom.geometry.triangles.vertexData.deviceAddress = blas.vertBuf.addr;
    geom.geometry.triangles.vertexStride = 12;
    geom.geometry.triangles.maxVertex = static_cast<uint32_t>(verts.size() > 0 ? verts.size() - 1 : 0);
    geom.geometry.triangles.indexType = vk::VK_INDEX_TYPE_UINT32;
    geom.geometry.triangles.indexData.deviceAddress = blas.idxBuf.addr;

    vk::VkAccelerationStructureBuildGeometryInfoKHR bgi{};
    bgi.type = vk::VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    bgi.flags = vk::VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    bgi.mode = vk::VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    bgi.geometryCount = 1;
    bgi.pGeometries = &geom;

    vk::VkAccelerationStructureBuildSizesInfoKHR sizes{};
    m_vk.getAccelerationStructureBuildSizesKHR(m_device, vk::VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                               &bgi, &triCount, &sizes);
    if (!createBuffer(sizes.accelerationStructureSize, vk::VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR,
                      blas.asBuf, true)) {
        destroyBuffer(blas.vertBuf);
        destroyBuffer(blas.idxBuf);
        return false;
    }

    vk::VkAccelerationStructureCreateInfoKHR asci{};
    asci.buffer = blas.asBuf.buf;
    asci.offset = 0;
    asci.size = sizes.accelerationStructureSize;
    asci.type = vk::VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    if (m_vk.createAccelerationStructureKHR(m_device, &asci, nullptr, &blas.handle) != vk::VK_SUCCESS) {
        destroyBuffer(blas.asBuf);
        destroyBuffer(blas.vertBuf);
        destroyBuffer(blas.idxBuf);
        return false;
    }

    GpuBuffer scratch;
    if (!createBuffer(sizes.buildScratchSize + 256, vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, scratch, true)) {
        m_vk.destroyAccelerationStructureKHR(m_device, blas.handle, nullptr);
        destroyBuffer(blas.asBuf);
        destroyBuffer(blas.vertBuf);
        destroyBuffer(blas.idxBuf);
        return false;
    }
    bgi.dstAccelerationStructure = blas.handle;
    bgi.scratchData.deviceAddress = (scratch.addr + 255ull) & ~255ull;

    vk::VkAccelerationStructureBuildRangeInfoKHR range{};
    range.primitiveCount = triCount;
    const vk::VkAccelerationStructureBuildRangeInfoKHR* pRange = &range;

    beginCommands();
    m_vk.cmdBuildAccelerationStructuresKHR(m_cmdBuf, 1, &bgi, &pRange);
    fullBarrier();
    m_vk.endCommandBuffer(m_cmdBuf);
    const bool ok = submitAndWait(m_cmdBuf);
    destroyBuffer(scratch);
    if (!ok) {
        m_vk.destroyAccelerationStructureKHR(m_device, blas.handle, nullptr);
        destroyBuffer(blas.asBuf);
        destroyBuffer(blas.vertBuf);
        destroyBuffer(blas.idxBuf);
        return false;
    }
    destroyBuffer(blas.vertBuf);
    destroyBuffer(blas.idxBuf);

    vk::VkAccelerationStructureDeviceAddressInfoKHR dai{};
    dai.accelerationStructure = blas.handle;
    blas.deviceAddress = m_vk.getAccelerationStructureDeviceAddressKHR(m_device, &dai);
    ++m_stats.blasBuilds;
    m_blasCache[mesh] = blas;
    out = blas;
    return true;
}

bool VulkanDevice::buildBlasForStandalone(const std::vector<float>& verts, CachedBlas& out) {
    const uint32_t vertCount = static_cast<uint32_t>(verts.size() / 3);
    const uint32_t triCount = vertCount / 3;
    if (triCount == 0) return false;

    CachedBlas blas;
    blas.triCount = triCount;
    const vk::VkFlags inUsage = vk::VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
    if (!uploadBuffer(verts.data(), verts.size() * sizeof(float), inUsage, blas.vertBuf, true)) return false;

    vk::VkAccelerationStructureGeometryKHR geom{};
    geom.geometryType = vk::VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    geom.flags = 0;
    geom.geometry.triangles.sType = vk::VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    geom.geometry.triangles.vertexFormat = vk::VK_FORMAT_R32G32B32_SFLOAT;
    geom.geometry.triangles.vertexData.deviceAddress = blas.vertBuf.addr;
    geom.geometry.triangles.vertexStride = 12;
    geom.geometry.triangles.maxVertex = vertCount - 1;
    geom.geometry.triangles.indexType = vk::VK_INDEX_TYPE_NONE_KHR;

    vk::VkAccelerationStructureBuildGeometryInfoKHR bgi{};
    bgi.type = vk::VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    bgi.flags = vk::VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    bgi.mode = vk::VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    bgi.geometryCount = 1;
    bgi.pGeometries = &geom;

    vk::VkAccelerationStructureBuildSizesInfoKHR sizes{};
    m_vk.getAccelerationStructureBuildSizesKHR(m_device, vk::VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                               &bgi, &triCount, &sizes);
    if (!createBuffer(sizes.accelerationStructureSize, vk::VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR,
                      blas.asBuf, true)) {
        destroyBuffer(blas.vertBuf);
        return false;
    }

    vk::VkAccelerationStructureCreateInfoKHR asci{};
    asci.buffer = blas.asBuf.buf;
    asci.offset = 0;
    asci.size = sizes.accelerationStructureSize;
    asci.type = vk::VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    if (m_vk.createAccelerationStructureKHR(m_device, &asci, nullptr, &blas.handle) != vk::VK_SUCCESS) {
        destroyBuffer(blas.asBuf);
        destroyBuffer(blas.vertBuf);
        return false;
    }

    GpuBuffer scratch;
    if (!createBuffer(sizes.buildScratchSize + 256, vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, scratch, true)) {
        m_vk.destroyAccelerationStructureKHR(m_device, blas.handle, nullptr);
        destroyBuffer(blas.asBuf);
        destroyBuffer(blas.vertBuf);
        return false;
    }
    bgi.dstAccelerationStructure = blas.handle;
    bgi.scratchData.deviceAddress = (scratch.addr + 255ull) & ~255ull;

    vk::VkAccelerationStructureBuildRangeInfoKHR range{};
    range.primitiveCount = triCount;
    const vk::VkAccelerationStructureBuildRangeInfoKHR* pRange = &range;

    beginCommands();
    m_vk.cmdBuildAccelerationStructuresKHR(m_cmdBuf, 1, &bgi, &pRange);
    fullBarrier();
    m_vk.endCommandBuffer(m_cmdBuf);
    const bool ok = submitAndWait(m_cmdBuf);
    destroyBuffer(scratch);
    if (!ok) {
        m_vk.destroyAccelerationStructureKHR(m_device, blas.handle, nullptr);
        destroyBuffer(blas.asBuf);
        destroyBuffer(blas.vertBuf);
        return false;
    }
    destroyBuffer(blas.vertBuf);

    vk::VkAccelerationStructureDeviceAddressInfoKHR dai{};
    dai.accelerationStructure = blas.handle;
    blas.deviceAddress = m_vk.getAccelerationStructureDeviceAddressKHR(m_device, &dai);
    ++m_stats.blasBuilds;
    out = blas;
    return true;
}

bool VulkanDevice::rebuildTlas(const std::vector<StaticTlasEntry>& entries) {
    destroyTlas();
    if (!m_hasRayQuery || entries.empty()) return false;

    std::vector<vk::VkAccelerationStructureInstanceKHR> insts;
    insts.reserve(entries.size());
    for (const StaticTlasEntry& e : entries) {
        CachedBlas blas{};
        if (e.meshKey) {
            if (!buildOrReuseBlasForMesh(e.meshKey, blas)) continue;
        } else {
            uint64_t h = 14695981039346656037ull ^ (static_cast<uint64_t>(e.standaloneVerts.size()) << 32u);
            for (float v : e.standaloneVerts) {
                uint32_t bits = 0;
                std::memcpy(&bits, &v, sizeof(bits));
                h = (h ^ bits) * 1099511628211ull;
            }
            if (auto it = m_standaloneBlasCache.find(h); it != m_standaloneBlasCache.end()) {
                blas = it->second;
            } else {
                if (!buildBlasForStandalone(e.standaloneVerts, blas)) continue;
                m_standaloneBlasCache[h] = blas;
            }
        }
        vk::VkAccelerationStructureInstanceKHR ins{};
        std::memcpy(ins.transform.matrix, e.transform3x4, sizeof(float) * 12);
        ins.instanceCustomIndexAndMask = (e.primBase & 0x00FFFFFFu) | (static_cast<uint32_t>(e.visibilityMask) << 24u);
        ins.sbtOffsetAndFlags = vk::VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR << 24u;
        ins.accelerationStructureReference = blas.deviceAddress;
        insts.push_back(ins);
    }
    if (insts.empty()) return false;

    const vk::VkFlags inUsage = vk::VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
    if (!uploadBuffer(insts.data(), insts.size() * sizeof(vk::VkAccelerationStructureInstanceKHR),
                      inUsage, m_tlasInstBuf, true)) {
        return false;
    }

    const uint32_t instCount = static_cast<uint32_t>(insts.size());
    vk::VkAccelerationStructureGeometryKHR geom{};
    geom.geometryType = vk::VK_GEOMETRY_TYPE_INSTANCES_KHR;
    geom.geometry.instances.sType = vk::VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    geom.geometry.instances.arrayOfPointers = vk::VK_FALSE;
    geom.geometry.instances.data.deviceAddress = m_tlasInstBuf.addr;

    vk::VkAccelerationStructureBuildGeometryInfoKHR bgi{};
    bgi.type = vk::VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    bgi.flags = vk::VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    bgi.mode = vk::VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    bgi.geometryCount = 1;
    bgi.pGeometries = &geom;

    vk::VkAccelerationStructureBuildSizesInfoKHR sizes{};
    m_vk.getAccelerationStructureBuildSizesKHR(m_device, vk::VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                               &bgi, &instCount, &sizes);
    if (!createBuffer(sizes.accelerationStructureSize, vk::VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR,
                      m_tlasBuf, true)) {
        return false;
    }

    vk::VkAccelerationStructureCreateInfoKHR asci{};
    asci.buffer = m_tlasBuf.buf;
    asci.offset = 0;
    asci.size = sizes.accelerationStructureSize;
    asci.type = vk::VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    if (m_vk.createAccelerationStructureKHR(m_device, &asci, nullptr, &m_tlas) != vk::VK_SUCCESS) {
        destroyTlas();
        return false;
    }

    GpuBuffer scratch;
    if (!createBuffer(sizes.buildScratchSize + 256, vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, scratch, true)) {
        destroyTlas();
        return false;
    }
    bgi.dstAccelerationStructure = m_tlas;
    bgi.scratchData.deviceAddress = (scratch.addr + 255ull) & ~255ull;

    vk::VkAccelerationStructureBuildRangeInfoKHR range{};
    range.primitiveCount = instCount;
    const vk::VkAccelerationStructureBuildRangeInfoKHR* pRange = &range;

    beginCommands();
    m_vk.cmdBuildAccelerationStructuresKHR(m_cmdBuf, 1, &bgi, &pRange);
    fullBarrier();
    m_vk.endCommandBuffer(m_cmdBuf);
    const bool ok = submitAndWait(m_cmdBuf);
    destroyBuffer(scratch);
    if (!ok) {
        destroyTlas();
        return false;
    }
    ++m_stats.tlasBuilds;
    m_descriptorsDirty = true;
    return true;
}

// ═══════════════════════════════════════════════════════════════════════════
// Sahne yükleme ve artımlı güncellemeler (Materials / Lights / Transforms)
// ═══════════════════════════════════════════════════════════════════════════

void VulkanDevice::setScene(std::shared_ptr<const Scene> scene) {
    updateScene(std::move(scene), SceneUpdateKind::Full);
}

void VulkanDevice::updateScene(std::shared_ptr<const Scene> scene, SceneUpdateKind kind) {
    if (!scene) {
        m_scene.reset();
        return;
    }
    const bool hadScene = (m_scene != nullptr);
    m_scene = std::move(scene);
    if (!hadScene || kind != SceneUpdateKind::Lights) m_causticTargets = causticTargets(*m_scene);

    if (!hadScene || kind == SceneUpdateKind::Full) {
        ++m_stats.fullUploads;
        m_pathsPerSecond = 0.0; // yeni sahnenin hızı bilinmiyor: gönderimler yeniden küçükten başlar
        rebuildGeometryAndBvh(false);
        rebuildMaterialsAndTextures();
        rebuildLightsAndLinks();
        rebuildVolumes();
        return;
    }

    switch (kind) {
        case SceneUpdateKind::Materials:
            ++m_stats.materialUpdates;
            rebuildMaterialsAndTextures();
            break;
        case SceneUpdateKind::Lights:
            ++m_stats.lightUpdates;
            rebuildLightsAndLinks();
            break;
        case SceneUpdateKind::Transforms:
            ++m_stats.transformUpdates;
            rebuildGeometryAndBvh(true); // önbellekli BLAS'lar korunur, yalnız TLAS+BVH2 yenilenir
            rebuildMaterialsAndTextures();
            rebuildLightsAndLinks();
            rebuildVolumes();
            break;
        case SceneUpdateKind::Full:
            break;
    }
}

void VulkanDevice::rebuildGeometryAndBvh(bool keepBlasCache) {
    if (!keepBlasCache) destroyAllBlas();
    m_matMap.ordered.clear();
    m_matMap.indexOf.clear();
    m_uidToLinkSlot.clear();
    m_emitterLightToPrim.clear();

    // 1. Önce Light Linking'de geçen UID'lere 1..62 arası yuvalar ver (63 = boş Include gözcüsü).
    uint32_t nextSlot = 1u;
    auto assignSlot = [&](uint64_t uid) -> uint32_t {
        if (uid == 0) return 0u;
        if (auto it = m_uidToLinkSlot.find(uid); it != m_uidToLinkSlot.end()) return it->second;
        if (nextSlot >= 63u) return 0u;
        const uint32_t s = nextSlot++;
        m_uidToLinkSlot[uid] = s;
        return s;
    };
    for (const Light* l : m_scene->lights()) {
        if (!l) continue;
        for (uint64_t uid : l->lightLink().nodeUids) assignSlot(uid);
        for (uint64_t uid : l->lightLink().shadowNodeUids) assignSlot(uid);
    }

    auto regMat = [&](const Material* m) -> uint32_t {
        if (auto it = m_matMap.indexOf.find(m); it != m_matMap.indexOf.end()) return it->second;
        const uint32_t idx = static_cast<uint32_t>(m_matMap.ordered.size());
        m_matMap.ordered.push_back(m);
        m_matMap.indexOf[m] = idx;
        return idx;
    };

    // Cryptomatte ad karması haritası (renderer.cpp ile birebir aynı)
    const auto& shapeNames = m_scene->shapeNames();
    const auto& shapeOwners = m_scene->shapeOwners();
    const auto& matNames = m_scene->materialNames();
    std::unordered_map<const Material*, float> matCryptoHash;
    size_t anonShape = 0, anonMat = 0;
    auto getMatCrypto = [&](const Material* m) -> float {
        if (!m) return 0.0f;
        if (auto it = matCryptoHash.find(m); it != matCryptoHash.end()) return it->second;
        std::string name;
        if (auto nit = matNames.find(m); nit != matNames.end() && !nit->second.empty()) name = nit->second;
        else name = "material_" + std::to_string(anonMat++);
        const float h = cryptoNameToFloat(name);
        matCryptoHash[m] = h;
        return h;
    };

    std::vector<gpu::GpuPrim> prims;
    std::vector<gpu::GpuPrimTangent> primTans;
    std::vector<AABB> primBounds;
    std::vector<gpu::GpuInstanceMotion> motions;
    std::vector<uint32_t> secondaryIndices;
    std::vector<StaticTlasEntry> tlasEntries;

    auto makeTriTangent = [](const std::vector<Vec4f>& tans, uint32_t i0, uint32_t i1, uint32_t i2,
                             const Transform* xf, float detSign) -> gpu::GpuPrimTangent {
        gpu::GpuPrimTangent gt{};
        auto fill = [&](uint32_t vi) -> gpu::Vec4 {
            if (vi >= tans.size()) return gpu::Vec4{0.0f, 0.0f, 0.0f, 1.0f};
            const Vec4f& t = tans[vi];
            Vec3f tv(t.x, t.y, t.z);
            if (xf) tv = xf->transformVector(tv);
            const float l2 = tv.lengthSquared();
            if (l2 > 1e-12f) tv = tv / std::sqrt(l2);
            else tv = Vec3f(0.0f);
            const float s = (t.w < 0.0f ? -1.0f : 1.0f) * detSign;
            return gpu::Vec4{tv.x, tv.y, tv.z, s};
        };
        gt.t0 = fill(i0);
        gt.t1 = fill(i1);
        gt.t2 = fill(i2);
        return gt;
    };
    const gpu::GpuPrimTangent kZeroTan{{0, 0, 0, 1}, {0, 0, 0, 1}, {0, 0, 0, 1}};

    // Bağımsız üçgenleri (ör. alan ışığı dörtgenleri) görünürlük maskesine göre grupla
    std::unordered_map<uint8_t, std::vector<const Triangle*>> standaloneTrisByMask;

    auto shapeCrypto = [&](const void* ptr, uint64_t uid) -> float {
        std::string name;
        if (auto it = shapeNames.find(ptr); it != shapeNames.end() && !it->second.empty()) name = it->second;
        else if (uid != 0) name = "object_" + std::to_string(uid);
        else name = "shape_" + std::to_string(anonShape++);
        return cryptoNameToFloat(name);
    };

    auto shapeMeta = [&](const Shape* s) {
        const void* ptr = s;
        uint64_t uid = 0;
        if (auto it = shapeOwners.find(ptr); it != shapeOwners.end()) uid = it->second;
        SurfaceInteraction dummy;
        dummy.hitObject = ptr;
        dummy.primIndex = 0;
        const bool camInv = m_scene->cameraInvisible(dummy);
        const bool catcher = m_scene->isShadowCatcher(dummy);
        const int emitBase = m_scene->emitterIndex(dummy);
        const uint32_t slot = assignSlot(uid);
        const uint8_t vis = s->visibilityMask();
        const float cObj = shapeCrypto(ptr, uid);
        const Color3f col = idColor(uid);
        return std::make_tuple(uid, camInv, catcher, emitBase, slot, vis, cObj, col);
    };

    for (const auto& sp : m_scene->shapes()) {
        if (!sp) continue;
        if (const auto* tri = dynamic_cast<const Triangle*>(sp.get())) {
            standaloneTrisByMask[tri->visibilityMask()].push_back(tri);
            continue;
        }
        const auto [uid, camInv, catcher, emitBase, slot, vis, cObj, objCol] = shapeMeta(sp.get());

        if (const auto* inst = dynamic_cast<const MeshInstance*>(sp.get())) {
            const TriangleMesh* mesh = inst->mesh().get();
            if (!mesh || mesh->numTriangles() == 0) continue;
            const Material* mat = inst->material() ? inst->material() : mesh->material();
            const uint32_t matIdx = regMat(mat);
            const float cMat = getMatCrypto(mat);
            const uint32_t matIdHash = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(mat) & 0xFFFFFFFFu);

            const uint32_t primBase = static_cast<uint32_t>(prims.size());
            const auto& verts = mesh->positions();
            const auto& norms = mesh->normals();
            const auto& uvs = mesh->uvs();
            const auto& tans = mesh->tangents();
            const auto& idx = mesh->indices();
            const size_t nTri = mesh->numTriangles();

            if (inst->hasMotion()) {
                // Hareketli örnek: yerel üçgen + GpuInstanceMotion (SLERP) + birleşik AABB
                const uint32_t motionIdx = static_cast<uint32_t>(motions.size());
                Vec3f p0, s0, p1, s1;
                Quatf q0, q1;
                decomposeTRS(inst->transform0(), p0, q0, s0);
                decomposeTRS(inst->transform1(), p1, q1, s1);
                if (q0.x * q1.x + q0.y * q1.y + q0.z * q1.z + q0.w * q1.w < 0.0f) {
                    q1 = Quatf(-q1.x, -q1.y, -q1.z, -q1.w);
                }
                gpu::GpuInstanceMotion gm{};
                gm.pos0 = makeV4(p0);
                gm.quat0 = gpu::Vec4{q0.x, q0.y, q0.z, q0.w};
                gm.scale0 = makeV4(s0);
                gm.pos1 = makeV4(p1);
                gm.quat1 = gpu::Vec4{q1.x, q1.y, q1.z, q1.w};
                gm.scale1 = makeV4(s1);
                motions.push_back(gm);

                const Transform xSteps[5] = {
                    inst->transformAt(0.0f), inst->transformAt(0.25f), inst->transformAt(0.5f),
                    inst->transformAt(0.75f), inst->transformAt(1.0f),
                };

                for (size_t t = 0; t < nTri; ++t) {
                    const uint32_t i0 = idx[t * 3 + 0], i1 = idx[t * 3 + 1], i2 = idx[t * 3 + 2];
                    const Vec3f v0 = verts[i0], v1 = verts[i1], v2 = verts[i2];
                    const Vec3f e1 = v1 - v0, e2 = v2 - v0;
                    const Vec3f gn = e1.cross(e2).normalized();
                    const Vec3f n0 = i0 < norms.size() ? norms[i0] : gn;
                    const Vec3f n1 = i1 < norms.size() ? norms[i1] : gn;
                    const Vec3f n2 = i2 < norms.size() ? norms[i2] : gn;
                    const Vec2f uv0 = i0 < uvs.size() ? uvs[i0] : Vec2f(0, 0);
                    const Vec2f uv1 = i1 < uvs.size() ? uvs[i1] : Vec2f(0, 0);
                    const Vec2f uv2 = i2 < uvs.size() ? uvs[i2] : Vec2f(0, 0);

                    const uint32_t flags = (camInv ? 2u : 0u) | (catcher ? 4u : 0u) | 8u |
                                           (static_cast<uint32_t>(vis) << 8u) | ((slot & 0xFFu) << 16u);
                    const uint32_t emitP1 = emitBase >= 0 ? static_cast<uint32_t>(emitBase + static_cast<int>(t) + 1) : 0u;
                    const uint32_t meta = ((motionIdx + 1u) << 16u) | (emitP1 & 0xFFFFu);

                    gpu::GpuPrim gp{};
                    gp.p0_mat = makeV4(v0, u32ToF32(matIdx));
                    gp.e1_flags = makeV4(e1, u32ToF32(flags));
                    gp.e2_meta = makeV4(e2, u32ToF32(meta));
                    gp.n0_u0 = makeV4(n0, uv0.x);
                    gp.n1_v0 = makeV4(n1, uv0.y);
                    gp.n2_u1 = makeV4(n2, uv1.x);
                    gp.ng_v1 = makeV4(gn, uv1.y);
                    gp.uv2_crypto = gpu::Vec4{uv2.x, uv2.y, cObj, cMat};
                    gp.objColor_p = makeC4(objCol, u32ToF32(matIdHash));

                    AABB tb = AABB::empty();
                    for (int k = 0; k < 5; ++k) {
                        tb.merge(xSteps[k].transformPoint(v0));
                        tb.merge(xSteps[k].transformPoint(v1));
                        tb.merge(xSteps[k].transformPoint(v2));
                    }
                    const uint32_t curPrim = static_cast<uint32_t>(prims.size());
                    if (emitBase >= 0) m_emitterLightToPrim[static_cast<uint32_t>(emitBase + static_cast<int>(t))] = curPrim;
                    secondaryIndices.push_back(curPrim);
                    prims.push_back(gp);
                    primTans.push_back(makeTriTangent(tans, i0, i1, i2, nullptr, 1.0f));
                    primBounds.push_back(tb);
                }
            } else {
                // Statik örnek: dünya uzayı üçgenleri + önbellekli BLAS + TLAS örneği
                const Transform& xf = inst->transform0();
                const Mat4f& xm = xf.matrix();
                const float det3 = xm(0, 0) * (xm(1, 1) * xm(2, 2) - xm(1, 2) * xm(2, 1)) -
                                   xm(0, 1) * (xm(1, 0) * xm(2, 2) - xm(1, 2) * xm(2, 0)) +
                                   xm(0, 2) * (xm(1, 0) * xm(2, 1) - xm(1, 1) * xm(2, 0));
                const float detSign = det3 < 0.0f ? -1.0f : 1.0f;
                for (size_t t = 0; t < nTri; ++t) {
                    const uint32_t i0 = idx[t * 3 + 0], i1 = idx[t * 3 + 1], i2 = idx[t * 3 + 2];
                    const Vec3f v0 = xf.transformPoint(verts[i0]);
                    const Vec3f v1 = xf.transformPoint(verts[i1]);
                    const Vec3f v2 = xf.transformPoint(verts[i2]);
                    const Vec3f e1 = v1 - v0, e2 = v2 - v0;
                    const Vec3f gnLocal = (verts[i1] - verts[i0]).cross(verts[i2] - verts[i0]);
                    const Vec3f gn = gnLocal.lengthSquared() > 1e-18f ? xf.transformNormal(gnLocal).normalized()
                                                                      : e1.cross(e2).normalized();
                    const Vec3f n0 = i0 < norms.size() ? xf.transformNormal(norms[i0]).normalized() : gn;
                    const Vec3f n1 = i1 < norms.size() ? xf.transformNormal(norms[i1]).normalized() : gn;
                    const Vec3f n2 = i2 < norms.size() ? xf.transformNormal(norms[i2]).normalized() : gn;
                    const Vec2f uv0 = i0 < uvs.size() ? uvs[i0] : Vec2f(0, 0);
                    const Vec2f uv1 = i1 < uvs.size() ? uvs[i1] : Vec2f(0, 0);
                    const Vec2f uv2 = i2 < uvs.size() ? uvs[i2] : Vec2f(0, 0);

                    const uint32_t flags = (camInv ? 2u : 0u) | (catcher ? 4u : 0u) |
                                           (static_cast<uint32_t>(vis) << 8u) | ((slot & 0xFFu) << 16u);
                    const uint32_t emitP1 = emitBase >= 0 ? static_cast<uint32_t>(emitBase + static_cast<int>(t) + 1) : 0u;

                    gpu::GpuPrim gp{};
                    gp.p0_mat = makeV4(v0, u32ToF32(matIdx));
                    gp.e1_flags = makeV4(e1, u32ToF32(flags));
                    gp.e2_meta = makeV4(e2, u32ToF32(emitP1 & 0xFFFFu));
                    gp.n0_u0 = makeV4(n0, uv0.x);
                    gp.n1_v0 = makeV4(n1, uv0.y);
                    gp.n2_u1 = makeV4(n2, uv1.x);
                    gp.ng_v1 = makeV4(gn, uv1.y);
                    gp.uv2_crypto = gpu::Vec4{uv2.x, uv2.y, cObj, cMat};
                    gp.objColor_p = makeC4(objCol, u32ToF32(matIdHash));

                    AABB tb = AABB::empty();
                    tb.merge(v0);
                    tb.merge(v1);
                    tb.merge(v2);
                    const uint32_t curPrim = static_cast<uint32_t>(prims.size());
                    if (emitBase >= 0) m_emitterLightToPrim[static_cast<uint32_t>(emitBase + static_cast<int>(t))] = curPrim;
                    prims.push_back(gp);
                    primTans.push_back(makeTriTangent(tans, i0, i1, i2, &xf, detSign));
                    primBounds.push_back(tb);
                }

                StaticTlasEntry te{};
                te.meshKey = mesh;
                te.primBase = primBase;
                te.triCount = static_cast<uint32_t>(nTri);
                te.visibilityMask = vis;
                mat4To3x4(xf.matrix(), te.transform3x4);
                tlasEntries.push_back(std::move(te));
            }
        } else if (const auto* mesh = dynamic_cast<const TriangleMesh*>(sp.get())) {
            if (mesh->numTriangles() == 0) continue;
            const Material* mat = mesh->material();
            const uint32_t matIdx = regMat(mat);
            const float cMat = getMatCrypto(mat);
            const uint32_t matIdHash = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(mat) & 0xFFFFFFFFu);

            const uint32_t primBase = static_cast<uint32_t>(prims.size());
            const auto& verts = mesh->positions();
            const auto& norms = mesh->normals();
            const auto& uvs = mesh->uvs();
            const auto& tans = mesh->tangents();
            const auto& idx = mesh->indices();
            const size_t nTri = mesh->numTriangles();

            for (size_t t = 0; t < nTri; ++t) {
                const uint32_t i0 = idx[t * 3 + 0], i1 = idx[t * 3 + 1], i2 = idx[t * 3 + 2];
                const Vec3f v0 = verts[i0], v1 = verts[i1], v2 = verts[i2];
                const Vec3f e1 = v1 - v0, e2 = v2 - v0;
                const Vec3f gn = e1.cross(e2).normalized();
                const Vec3f n0 = i0 < norms.size() ? norms[i0] : gn;
                const Vec3f n1 = i1 < norms.size() ? norms[i1] : gn;
                const Vec3f n2 = i2 < norms.size() ? norms[i2] : gn;
                const Vec2f uv0 = i0 < uvs.size() ? uvs[i0] : Vec2f(0, 0);
                const Vec2f uv1 = i1 < uvs.size() ? uvs[i1] : Vec2f(0, 0);
                const Vec2f uv2 = i2 < uvs.size() ? uvs[i2] : Vec2f(0, 0);

                const uint32_t flags = (camInv ? 2u : 0u) | (catcher ? 4u : 0u) |
                                       (static_cast<uint32_t>(vis) << 8u) | ((slot & 0xFFu) << 16u);
                const uint32_t emitP1 = emitBase >= 0 ? static_cast<uint32_t>(emitBase + static_cast<int>(t) + 1) : 0u;

                gpu::GpuPrim gp{};
                gp.p0_mat = makeV4(v0, u32ToF32(matIdx));
                gp.e1_flags = makeV4(e1, u32ToF32(flags));
                gp.e2_meta = makeV4(e2, u32ToF32(emitP1 & 0xFFFFu));
                gp.n0_u0 = makeV4(n0, uv0.x);
                gp.n1_v0 = makeV4(n1, uv0.y);
                gp.n2_u1 = makeV4(n2, uv1.x);
                gp.ng_v1 = makeV4(gn, uv1.y);
                gp.uv2_crypto = gpu::Vec4{uv2.x, uv2.y, cObj, cMat};
                gp.objColor_p = makeC4(objCol, u32ToF32(matIdHash));

                AABB tb = AABB::empty();
                tb.merge(v0);
                tb.merge(v1);
                tb.merge(v2);
                const uint32_t curPrim = static_cast<uint32_t>(prims.size());
                if (emitBase >= 0) m_emitterLightToPrim[static_cast<uint32_t>(emitBase + static_cast<int>(t))] = curPrim;
                prims.push_back(gp);
                primTans.push_back(makeTriTangent(tans, i0, i1, i2, nullptr, 1.0f));
                primBounds.push_back(tb);
            }

            StaticTlasEntry te{};
            te.meshKey = mesh;
            te.primBase = primBase;
            te.triCount = static_cast<uint32_t>(nTri);
            te.visibilityMask = vis;
            identity3x4(te.transform3x4);
            tlasEntries.push_back(std::move(te));
        } else if (const auto* sph = dynamic_cast<const Sphere*>(sp.get())) {
            const Material* mat = sph->material();
            const uint32_t matIdx = regMat(mat);
            const float cMat = getMatCrypto(mat);
            const uint32_t matIdHash = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(mat) & 0xFFFFFFFFu);

            const uint32_t flags = 1u | (camInv ? 2u : 0u) | (catcher ? 4u : 0u) |
                                   (static_cast<uint32_t>(vis) << 8u) | ((slot & 0xFFu) << 16u);
            const uint32_t emitP1 = emitBase >= 0 ? static_cast<uint32_t>(emitBase + 1) : 0u;

            gpu::GpuPrim gp{};
            gp.p0_mat = makeV4(sph->center(), u32ToF32(matIdx));
            gp.e1_flags = gpu::Vec4{sph->radius(), 0.0f, 0.0f, u32ToF32(flags)};
            gp.e2_meta = gpu::Vec4{0.0f, 0.0f, 0.0f, u32ToF32(emitP1 & 0xFFFFu)};
            gp.uv2_crypto = gpu::Vec4{0.0f, 0.0f, cObj, cMat};
            gp.objColor_p = makeC4(objCol, u32ToF32(matIdHash));

            secondaryIndices.push_back(static_cast<uint32_t>(prims.size()));
            prims.push_back(gp);
            primTans.push_back(kZeroTan);
            primBounds.push_back(sph->bounds());
        } else if (const auto* disk = dynamic_cast<const Disk*>(sp.get())) {
            // Disk (disk ışığının yüzeyi): merkez, iki yarı eksen, normal ve ters eksenler
            // (düzlemdeki noktanın elips koordinatları için). Küreler gibi ikincil BVH'de.
            const Material* mat = disk->material();
            const uint32_t matIdx = regMat(mat);
            const float cMat = getMatCrypto(mat);
            const uint32_t matIdHash = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(mat) & 0xFFFFFFFFu);
            const uint32_t flags = 16u | (camInv ? 2u : 0u) | (catcher ? 4u : 0u) |
                                   (static_cast<uint32_t>(vis) << 8u) | ((slot & 0xFFu) << 16u);
            const uint32_t emitP1 = emitBase >= 0 ? static_cast<uint32_t>(emitBase + 1) : 0u;
            const Vec3f ex = disk->ex(), ey = disk->ey();
            const float ex2 = ex.lengthSquared(), ey2 = ey.lengthSquared();

            gpu::GpuPrim gp{};
            gp.p0_mat = makeV4(disk->center(), u32ToF32(matIdx));
            gp.e1_flags = makeV4(ex, u32ToF32(flags));
            gp.e2_meta = makeV4(ey, u32ToF32(emitP1 & 0xFFFFu));
            gp.n0_u0 = makeV4(ex2 > 0.0f ? ex / ex2 : Vec3f(0.0f), 0.0f);
            gp.n1_v0 = makeV4(ey2 > 0.0f ? ey / ey2 : Vec3f(0.0f), 0.0f);
            gp.ng_v1 = makeV4(disk->normal(), 0.0f);
            gp.uv2_crypto = gpu::Vec4{0.0f, 0.0f, cObj, cMat};
            gp.objColor_p = makeC4(objCol, u32ToF32(matIdHash));

            secondaryIndices.push_back(static_cast<uint32_t>(prims.size()));
            prims.push_back(gp);
            primTans.push_back(kZeroTan);
            primBounds.push_back(disk->bounds());
        } else if (const auto* cyl = dynamic_cast<const Cylinder*>(sp.get())) {
            // Açık silindir (tüp ışığının yan yüzeyi): merkez, birim eksen, yarıçap ve yarı boy;
            // n0/n1 eksene dik taban (uv açısı için).
            const Material* mat = cyl->material();
            const uint32_t matIdx = regMat(mat);
            const float cMat = getMatCrypto(mat);
            const uint32_t matIdHash = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(mat) & 0xFFFFFFFFu);
            const uint32_t flags = 32u | (camInv ? 2u : 0u) | (catcher ? 4u : 0u) |
                                   (static_cast<uint32_t>(vis) << 8u) | ((slot & 0xFFu) << 16u);
            const uint32_t emitP1 = emitBase >= 0 ? static_cast<uint32_t>(emitBase + 1) : 0u;
            const Frame f(cyl->axis());

            gpu::GpuPrim gp{};
            gp.p0_mat = makeV4(cyl->center(), u32ToF32(matIdx));
            gp.e1_flags = makeV4(cyl->axis(), u32ToF32(flags));
            gp.e2_meta = gpu::Vec4{cyl->radius(), cyl->halfLength(), 0.0f, u32ToF32(emitP1 & 0xFFFFu)};
            gp.n0_u0 = makeV4(f.s, 0.0f);
            gp.n1_v0 = makeV4(f.t, 0.0f);
            gp.uv2_crypto = gpu::Vec4{0.0f, 0.0f, cObj, cMat};
            gp.objColor_p = makeC4(objCol, u32ToF32(matIdHash));

            secondaryIndices.push_back(static_cast<uint32_t>(prims.size()));
            prims.push_back(gp);
            primTans.push_back(kZeroTan);
            primBounds.push_back(cyl->bounds());
        }
    }

    // Bağımsız üçgenler (ör. Alan ışığı dörtgenleri): maske başına bitişik yerleştir
    for (const auto& [mask, tris] : standaloneTrisByMask) {
        if (tris.empty()) continue;
        StaticTlasEntry te{};
        te.meshKey = nullptr;
        te.primBase = static_cast<uint32_t>(prims.size());
        te.triCount = static_cast<uint32_t>(tris.size());
        te.visibilityMask = mask;
        identity3x4(te.transform3x4);
        te.standaloneVerts.reserve(tris.size() * 9);

        for (const Triangle* tri : tris) {
            const auto [uid, camInv, catcher, emitBase, slot, vis, cObj, objCol] = shapeMeta(tri);
            const Material* mat = tri->material();
            const uint32_t matIdx = regMat(mat);
            const float cMat = getMatCrypto(mat);
            const uint32_t matIdHash = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(mat) & 0xFFFFFFFFu);

            const Vec3f v0 = tri->v0(), v1 = tri->v1(), v2 = tri->v2();
            const Vec3f e1 = v1 - v0, e2 = v2 - v0;
            const Vec3f gn = e1.cross(e2).normalized();
            const uint32_t flags = (camInv ? 2u : 0u) | (catcher ? 4u : 0u) |
                                   (static_cast<uint32_t>(vis) << 8u) | ((slot & 0xFFu) << 16u);
            const uint32_t emitP1 = emitBase >= 0 ? static_cast<uint32_t>(emitBase + 1) : 0u;

            gpu::GpuPrim gp{};
            gp.p0_mat = makeV4(v0, u32ToF32(matIdx));
            gp.e1_flags = makeV4(e1, u32ToF32(flags));
            gp.e2_meta = makeV4(e2, u32ToF32(emitP1 & 0xFFFFu));
            gp.n0_u0 = makeV4(tri->n0(), tri->uv0().x);
            gp.n1_v0 = makeV4(tri->n1(), tri->uv0().y);
            gp.n2_u1 = makeV4(tri->n2(), tri->uv1().x);
            gp.ng_v1 = makeV4(gn, tri->uv1().y);
            gp.uv2_crypto = gpu::Vec4{tri->uv2().x, tri->uv2().y, cObj, cMat};
            gp.objColor_p = makeC4(objCol, u32ToF32(matIdHash));

            prims.push_back(gp);
            primTans.push_back(kZeroTan);
            primBounds.push_back(tri->bounds());

            for (const Vec3f& v : {v0, v1, v2}) {
                te.standaloneVerts.push_back(v.x);
                te.standaloneVerts.push_back(v.y);
                te.standaloneVerts.push_back(v.z);
            }
        }
        tlasEntries.push_back(std::move(te));
    }

    // SAH BVH2 kur (birincil = tüm ilkeller; ikincil = RT modunda küreler + hareketli mesh'ler)
    std::vector<gpu::GpuBvhNode> bvhNodes;
    m_secBvhRoot = 0;
    m_hasSecBvh = false;
    if (!prims.empty()) {
        bvhNodes.reserve(prims.size() * 2 + secondaryIndices.size() * 2);
        std::vector<uint32_t> allIdx(prims.size());
        std::iota(allIdx.begin(), allIdx.end(), 0u);
        buildSahBvh2(primBounds, allIdx, 0, allIdx.size(), bvhNodes);
        if (!secondaryIndices.empty()) {
            m_secBvhRoot = buildSahBvh2(primBounds, secondaryIndices, 0, secondaryIndices.size(), bvhNodes);
            m_hasSecBvh = true;
        }
    }

    m_primCount = static_cast<uint32_t>(prims.size());
    m_bvhNodeCount = static_cast<uint32_t>(bvhNodes.size());
    uploadBuffer(prims.data(), prims.size() * sizeof(gpu::GpuPrim), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_primBuf);
    uploadBuffer(primTans.data(), primTans.size() * sizeof(gpu::GpuPrimTangent), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_primTanBuf);
    uploadBuffer(bvhNodes.data(), bvhNodes.size() * sizeof(gpu::GpuBvhNode), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_bvhBuf);
    uploadBuffer(motions.data(), motions.size() * sizeof(gpu::GpuInstanceMotion), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_motionBuf);

    // Donanım RT TLAS kur (önbellekli BLAS'ları yeniden kullanır!)
    if (m_hasRayQuery) {
        rebuildTlas(tlasEntries);
    }
    m_descriptorsDirty = true;
}

void VulkanDevice::rebuildMaterialsAndTextures() {
    std::vector<gpu::GpuMaterial> mats;
    mats.reserve(std::max<size_t>(1, m_matMap.ordered.size()));

    std::vector<gpu::GpuTexInfo> texInfos;
    std::vector<std::pair<std::shared_ptr<const Image>, bool>> texImages; // texInfos ile aynı sırada; sette boş
    std::unordered_map<const Image*, int32_t> texMap;
    std::vector<gpu::GpuLabel> labels;

    // Görüntüye numara verir; pikseller en sonda topluca yüklenir (uploadTexturePixels).
    auto addTex = [&](std::shared_ptr<const Image> img, bool isSrgb) {
        texInfos.push_back({});
        texInfos.back().info = gpu::UVec4{0, 0, 0, isSrgb ? 1u : 0u};
        texImages.emplace_back(std::move(img), isSrgb);
    };
    auto packTex = [&](const std::shared_ptr<const Image>& img, bool isSrgb) -> int32_t {
        if (!img || img->width() <= 0 || img->height() <= 0) return -1;
        if (auto it = texMap.find(img.get()); it != texMap.end()) return it->second;
        const int32_t id = static_cast<int32_t>(texInfos.size());
        texMap[img.get()] = id;
        const Image::UdimGrid* grid = img->udim();
        if (!grid) {
            addTex(img, isSrgb);
            return id;
        }
        addTex(nullptr, false);
        texInfos.back().info = gpu::UVec4{static_cast<uint32_t>(grid->cols), static_cast<uint32_t>(grid->rows), static_cast<uint32_t>(id + 1), 2u};
        auto missing = std::make_shared<Image>(1, 1);
        missing->setPixel(0, 0, grid->missing);
        for (const auto& tile : grid->tiles) addTex(tile ? tile : missing, isSrgb);
        addTex(missing, isSrgb);
        return id;
    };

    SurfaceInteraction dummySi{};
    auto packBaseMaterial = [&](const Material* mptr, gpu::GpuMaterial& gm) {
        gm.base_metallic = gpu::Vec4{0.7f, 0.7f, 0.7f, 0.0f};
        gm.rough_spec_ior_t = gpu::Vec4{0.5f, 0.5f, 1.5f, 0.0f};
        gm.coat_cr_ci_sheen = gpu::Vec4{0.0f, 0.03f, 1.5f, 0.0f};
        gm.coatTint_opacity = gpu::Vec4{1.0f, 1.0f, 1.0f, 1.0f};
        gm.sheenCol_type = gpu::Vec4{1.0f, 1.0f, 1.0f, u32ToF32(1u)};
        gm.emit_flags = gpu::Vec4{0.0f, 0.0f, 0.0f, 0.0f};
        gm.tex0 = gpu::Vec4{i32ToF32(-1), i32ToF32(-1), i32ToF32(-1), i32ToF32(-1)};
        gm.tex1 = gpu::Vec4{i32ToF32(-1), 0.0f, 0.0f, 0.0f};
        gm.texXf = gpu::Vec4{1.0f, 0.0f, 0.0f, 1.0f};
        gm.edge_diffRough = gpu::Vec4{1.0f, 1.0f, 1.0f, 0.0f};
        gm.sheenR_dTrans = gpu::Vec4{0.3f, 0.0f, 0.0f, 0.0f};
        gm.thinFilm_emitTex = gpu::Vec4{0.0f, 1.4f, i32ToF32(-1), 0.0f};
        gm.flakes = gpu::Vec4{0.0f, 0.01f, 0.25f, 0.0f};
        gm.flakeCol_ssScale = gpu::Vec4{0.9f, 0.9f, 0.9f, 0.1f};
        gm.ssRad_ssAniso = gpu::Vec4{1.0f, 0.2f, 0.1f, 0.0f};
        gm.labelMeta = gpu::Vec4{0.0f, 0.0f, 0.0f, 0.0f};
        const float kNoTex = i32ToF32(-1);
        gm.mapRange = gpu::Vec4{0.0f, 1.0f, 0.0f, 1.0f};
        gm.mapNormal = gpu::Vec4{1.0f, 1.0f, 0.0f, 0.0f};
        gm.tint_specTex = gpu::Vec4{1.0f, 1.0f, 1.0f, kNoTex};
        gm.specF_sheenTex = gpu::Vec4{0.04f, 0.04f, 0.04f, kNoTex};
        gm.tex2 = gpu::Vec4{kNoTex, kNoTex, kNoTex, kNoTex};
        gm.tex3 = gm.tex2;
        gm.dirtParams.w = kNoTex; // miktarlar sıfır: katman yok

        if (const auto* d = dynamic_cast<const DisneyMaterial*>(mptr)) {
            const Color3f emit = d->emission();
            uint32_t mf = 0u;
            if (d->textureMapping() == DisneyMaterial::TextureMapping::Box) mf |= 2u;
            if (d->transmitsShadows()) mf |= 4u;
            if (d->hasCustomSheenColor()) mf |= 16u;
            const PbrMaps& pm = d->pbrMaps();
            const PbrImages& pi = d->pbrImages();
            if (pi.any()) mf |= 32u;
            if (pm.specGloss) mf |= 64u;
            if (const SurfaceDirt& dirt = pm.dirt; dirt.any()) {
                m_features |= gpu::kGpuFeatureDirt;
                gm.dirtCol_amount = makeC4(dirt.color, dirt.amount);
                gm.dirtParams = gpu::Vec4{dirt.roughness, dirt.radius, dirt.settle, i32ToF32(packTex(pi.dirtMask, false))};
                gm.wearCol_amount = makeC4(dirt.wearColor, dirt.wearAmount);
                gm.wearParams = gpu::Vec4{dirt.wearRoughness, dirt.wearRadius, dirt.wearMetallic, 0.0f};
            }
            gm.mapRange = gpu::Vec4{pm.roughnessMin, pm.roughnessMax - pm.roughnessMin, pm.metalnessMin, pm.metalnessMax - pm.metalnessMin};
            gm.mapNormal = gpu::Vec4{pm.normalStrength, pm.normalDirectX ? -pm.normalStrength : pm.normalStrength, pm.bumpStrength, pm.aoStrength};
            gm.tint_specTex = makeC4(pm.tint, i32ToF32(pm.specGloss ? packTex(pi.specularColor, true) : -1));
            gm.specF_sheenTex = makeC4(pm.specularFactor, i32ToF32(packTex(pi.sheenColor, true)));
            gm.tex2 = gpu::Vec4{i32ToF32(pm.aoStrength > 0.0f ? packTex(pi.ao, false) : -1), i32ToF32(packTex(pi.bumpNormal, false)),
                                i32ToF32(packTex(pi.coat, false)), i32ToF32(packTex(pi.coatRoughness, false))};
            gm.tex3 = gpu::Vec4{i32ToF32(packTex(pi.transmission, false)), i32ToF32(packTex(pi.specular, false)),
                                i32ToF32(packTex(pi.subsurface, false)), i32ToF32(packTex(pi.anisotropy, false))};
            gm.base_metallic = makeC4(d->baseColor(), d->metallic());
            gm.rough_spec_ior_t = gpu::Vec4{d->roughness(), d->specular(), d->ior(), d->specularTransmission()};
            gm.coat_cr_ci_sheen = gpu::Vec4{d->clearCoat(), d->clearCoatRoughness(), d->coatIor(), d->sheen()};
            gm.coatTint_opacity = makeC4(d->coatTint(), d->baseOpacity());
            const Color3f sc = d->hasCustomSheenColor() ? d->sheenColor() : Color3f(1.0f);
            gm.sheenCol_type = makeC4(sc, u32ToF32(0u));
            gm.emit_flags = makeC4(emit, u32ToF32(mf));
            gm.tex0 = gpu::Vec4{
                i32ToF32(packTex(d->albedoImage(), true)),
                i32ToF32(packTex(d->roughnessImage(), false)),
                i32ToF32(packTex(d->metalnessImage(), false)),
                i32ToF32(packTex(d->normalImage(), false)),
            };
            const TextureMatrix& tm = d->textureTransform();
            gm.tex1 = gpu::Vec4{i32ToF32(packTex(d->opacityImage(), false)), tm.tx, tm.ty, d->anisotropy()};
            gm.texXf = gpu::Vec4{tm.m00, tm.m01, tm.m10, tm.m11};
            gm.edge_diffRough = makeC4(d->edgeTint(), d->diffuseRoughness());
            gm.sheenR_dTrans = gpu::Vec4{d->sheenRoughness(), d->diffuseTransmission(), 0.0f, 0.0f};
            gm.thinFilm_emitTex = gpu::Vec4{
                d->thinFilmThickness(),
                d->thinFilmIor(),
                i32ToF32(packTex(d->emissionImage(), true)),
                d->subsurface(),
            };
            gm.flakes = gpu::Vec4{d->flakeDensity(), d->flakeSize(), d->flakeRoughness(), 0.0f};
            gm.flakeCol_ssScale = makeC4(d->flakeColor(), d->subsurfaceScale());
            gm.ssRad_ssAniso = makeC4(d->subsurfaceRadius(), d->subsurfaceAnisotropy());
        } else if (const auto* l = dynamic_cast<const Lambertian*>(mptr)) {
            const Color3f emit = l->emitted(dummySi);
            gm.base_metallic = makeC4(l->albedo(), 0.0f);
            gm.sheenCol_type = gpu::Vec4{1.0f, 1.0f, 1.0f, u32ToF32(1u)};
            // bit 3: tek yüzlü yayım (tek yüzlü alan/disk ışığı, küre ve tüp): arka yüz ışımaz.
            gm.emit_flags = makeC4(emit, u32ToF32(l->oneSidedEmission() ? 8u : 0u));
        } else if (const auto* g = dynamic_cast<const Dielectric*>(mptr)) {
            uint32_t mf = (g->thinWalled() ? 1u : 0u) | (g->transmitsShadows() ? 4u : 0u);
            gm.base_metallic = makeC4(g->tint(), 0.0f);
            gm.rough_spec_ior_t = gpu::Vec4{g->roughness(), 0.5f, g->ior(), 1.0f};
            gm.sheenCol_type = gpu::Vec4{1.0f, 1.0f, 1.0f, u32ToF32(2u)};
            gm.emit_flags = gpu::Vec4{0.0f, 0.0f, 0.0f, u32ToF32(mf)};
            gm.thinFilm_emitTex = gpu::Vec4{g->thinFilmThickness(), g->ior(), i32ToF32(-1), 0.0f};
            if (const Medium* med = g->interiorMedium()) {
                mf |= gpu::kGpuMatMedium | (med->scatters() ? gpu::kGpuMatScatter : 0u);
                gm.emit_flags.w = u32ToF32(mf);
                gm.flakeCol_ssScale = makeC4(med->sigmaA, med->g);
                gm.ssRad_ssAniso = makeC4(med->sigmaS, 0.0f);
                m_features |= gpu::kGpuFeatureMedia;
            }
            gm.ssRad_ssAniso.w = g->thinWalled() ? 0.0f : g->abbe();
            if (gm.ssRad_ssAniso.w > 0.0f) m_features |= gpu::kGpuFeatureDispersion;
            m_hasThinWalls = m_hasThinWalls || g->thinWalled();
        } else if (const auto* m = dynamic_cast<const Mirror*>(mptr)) {
            gm.base_metallic = makeC4(m->reflectance(), 1.0f);
            gm.rough_spec_ior_t = gpu::Vec4{0.0f, 1.0f, 1.5f, 0.0f};
            gm.sheenCol_type = gpu::Vec4{1.0f, 1.0f, 1.0f, u32ToF32(3u)};
        }
    };

    m_features = 0u;
    m_hasThinWalls = false;
    for (const Material* mat : m_matMap.ordered) {
        gpu::GpuMaterial gm{};
        if (const auto* lm = dynamic_cast<const LabeledMaterial*>(mat)) {
            packBaseMaterial(&lm->base(), gm);
            const uint32_t firstLabel = static_cast<uint32_t>(labels.size());
            for (size_t k = 0; k < lm->labelCount(); ++k) {
                const LabeledMaterial::Projection& p = lm->projection(k);
                const int32_t colTex = packTex(p.color, true);
                const int32_t alpTex = packTex(p.alpha, false);
                gpu::GpuLabel gl{};
                gl.origin_width = makeV4(p.origin, p.worldWidth);
                gl.axisU_height = makeV4(p.axisU, p.worldHeight);
                gl.axisV_radius = makeV4(p.axisV, p.worldRadius);
                gl.normal_opacity = makeV4(p.normal, p.opacity);
                const uint32_t lflags = (static_cast<uint32_t>(p.mode) & 3u) |
                                        (p.flip ? 4u : 0u) |
                                        (p.twoSided ? 8u : 0u);
                gl.rightU_flags = makeV4(p.rightUnit, u32ToF32(lflags));
                gl.upU_rough = makeV4(p.upUnit, p.roughness);
                const uint32_t texMeta = (static_cast<uint32_t>(colTex + 1) & 0xFFFFu) |
                                         ((static_cast<uint32_t>(alpTex + 1) & 0xFFFFu) << 16u);
                gl.normU_tex = makeV4(p.normalUnit, u32ToF32(texMeta));
                gl.surf_halfTex = gpu::Vec4{p.metallic, p.specular, p.halfTexelU, p.halfTexelV};
                labels.push_back(gl);
            }
            const uint32_t labelCount = static_cast<uint32_t>(labels.size()) - firstLabel;
            gm.labelMeta = gpu::Vec4{u32ToF32(firstLabel), u32ToF32(labelCount), 0.0f, 0.0f};
        } else {
            packBaseMaterial(mat, gm);
        }
        mats.push_back(gm);
    }

    m_hasSubsurface = std::any_of(mats.begin(), mats.end(),
                                  [](const gpu::GpuMaterial& m) { return m.thinFilm_emitTex.w > 0.0f; });
    uploadBuffer(mats.data(), mats.size() * sizeof(gpu::GpuMaterial), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_matBuf);
    uploadTexturePixels(std::move(texImages), texInfos);
    uploadBuffer(texInfos.data(), texInfos.size() * sizeof(gpu::GpuTexInfo), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_texInfoBuf);
    uploadBuffer(labels.data(), labels.size() * sizeof(gpu::GpuLabel), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_labelBuf);
    m_descriptorsDirty = true;
}

void VulkanDevice::uploadTexturePixels(std::vector<std::pair<std::shared_ptr<const Image>, bool>> images, std::vector<gpu::GpuTexInfo>& infos) {
    // Bir kaydırıcı değişince malzemeler yeniden kurulur ama dokular aynıdır: büyük setlerde kopya saniyeler sürerdi.
    // "Karo yok" görüntüleri her kurulumda yenidir; onlar rengiyle karşılaştırılır.
    auto same = [](const auto& a, const auto& b) {
        if (a.second != b.second) return false;
        if (a.first == b.first) return true;
        return a.first && b.first && a.first->pixelCount() == 1 && b.first->pixelCount() == 1 && a.first->getPixel(0, 0) == b.first->getPixel(0, 0);
    };
    if (images.size() == m_texUploaded.size() && std::equal(images.begin(), images.end(), m_texUploaded.begin(), same)) {
        for (size_t i = 0; i < infos.size(); ++i)
            if (images[i].first) infos[i] = m_texUploadedInfo[i];
        return;
    }
    // Kenar sınırı, hepsi bütçeye sığana dek yarılanır; küçük dokular olduğu gibi kalır.
    auto levelFor = [](const Image& img, int limit) {
        int level = 0;
        for (int side = std::max(img.width(), img.height()); side > limit && level + 1 < img.mipLevels(); side /= 2) ++level;
        return level;
    };
    auto pixelsAt = [](const Image& img, int level) {
        return static_cast<uint64_t>(std::max(1, img.width() >> level)) * static_cast<uint64_t>(std::max(1, img.height() >> level));
    };
    int limit = 1 << 16;
    uint64_t total = 0;
    for (;; limit /= 2) {
        total = 0;
        for (const auto& [img, srgb] : images)
            if (img) total += pixelsAt(*img, levelFor(*img, limit));
        if (total * sizeof(uint32_t) <= m_texBudget || limit <= 256) break;
    }
    if (limit < (1 << 16))
        std::cerr << "Vulkan: dokular ekran kartı belleğine sığsın diye en çok " << limit << " piksele indirildi\n";

    std::vector<uint32_t> pixels(static_cast<size_t>(total));
    size_t offset = 0;
    for (size_t i = 0; i < images.size(); ++i) {
        const auto& [src, srgb] = images[i];
        if (!src) continue;
        const int level = levelFor(*src, limit);
        const Image reduced = level > 0 ? src->mipImage(level) : Image();
        const Image& img = level > 0 ? reduced : *src;
        const uint32_t w = static_cast<uint32_t>(img.width()), h = static_cast<uint32_t>(img.height());
        infos[i].info = gpu::UVec4{w, h, static_cast<uint32_t>(offset), srgb ? 1u : 0u};
        uint32_t* out = pixels.data() + offset;
        offset += static_cast<size_t>(w) * h;
        const bool raw = img.storageFormat() == (srgb ? Image::StorageFormat::U8Srgb : Image::StorageFormat::U8Linear);
        parallelFor2D(static_cast<int>(w), static_cast<int>(h), [&, isSrgb = srgb](int x0, int x1, int y0, int y1) {
            for (int y = y0; y < y1; ++y)
                for (int x = x0; x < x1; ++x) {
                    const size_t at = static_cast<size_t>(y) * w + static_cast<size_t>(x);
                    if (raw) { // aynı kodlama: baytlar olduğu gibi
                        const uint8_t* p = img.dataU8() + at * 3;
                        out[at] = static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8u) | (static_cast<uint32_t>(p[2]) << 16u) | (255u << 24u);
                        continue;
                    }
                    const Color3f c = img.getPixel(x, y);
                    auto enc = [isSrgb](float v) -> uint32_t {
                        v = std::clamp(v, 0.0f, 1.0f);
                        if (isSrgb) v = v <= 0.0031308f ? (12.92f * v) : (1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f);
                        return static_cast<uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
                    };
                    out[at] = enc(c.r) | (enc(c.g) << 8u) | (enc(c.b) << 16u) | (255u << 24u);
                }
        }, 256);
    }
    m_texUploaded.clear();
    if (!uploadBuffer(pixels.data(), pixels.size() * sizeof(uint32_t), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_texPixBuf)) return;
    m_texUploaded = std::move(images);
    m_texUploadedInfo = infos;
}

void VulkanDevice::rebuildLightsAndLinks() {
    const auto& srcLights = m_scene->lights();
    std::vector<gpu::GpuLight> gpuLights;
    std::vector<gpu::GpuLinkEntry> linkTable;
    std::vector<uint32_t> iesData; // IES profilleri (pt_lights.glsl iesEvaluate)
    std::unordered_map<const IesProfile*, uint32_t> iesOffsets;
    gpuLights.reserve(srcLights.size());
    linkTable.reserve(srcLights.size());

    for (size_t i = 0; i < srcLights.size(); ++i) {
        const Light* l = srcLights[i];
        gpu::GpuLight gl{};
        const int gIdx = std::max(0, m_scene->lightGroupIndex(static_cast<int>(i)));
        uint32_t type = 0u;

        if (const auto* al = dynamic_cast<const AreaLight*>(l)) {
            type = 0u;
            gl.pos_type = makeV4(al->position(), 0.0f);
            gl.u_area = makeV4(al->u(), al->area());
            gl.v_cosIn = makeV4(al->v(), al->twoSided() ? 0.0f : 1.0f); // w: tek yüzlü
            gl.rad_cosOut = makeC4(al->radiance(), al->isRectangle() ? 1.0f : 0.0f); // w: katı açıda örneklenir
            gl.norm_power = makeV4(al->normal(), al->power().luminance());
        } else if (const auto* dk = dynamic_cast<const DiskLight*>(l)) {
            type = 5u;
            gl.pos_type = makeV4(dk->center(), 0.0f);
            gl.u_area = makeV4(dk->ex(), dk->area());
            gl.v_cosIn = makeV4(dk->ey(), dk->twoSided() ? 0.0f : 1.0f);
            gl.rad_cosOut = makeC4(dk->radiance(), 0.0f);
            gl.norm_power = makeV4(dk->normal(), dk->power().luminance());
        } else if (const auto* sk = dynamic_cast<const SphereLight*>(l)) {
            type = 6u;
            gl.pos_type = makeV4(sk->center(), 0.0f);
            gl.u_area = gpu::Vec4{sk->radius(), 0.0f, 0.0f, 4.0f * PI * sk->radius() * sk->radius()};
            gl.rad_cosOut = makeC4(sk->radiance(), 0.0f);
            gl.norm_power = gpu::Vec4{0, 1, 0, sk->power().luminance()};
        } else if (const auto* ck = dynamic_cast<const CylinderLight*>(l)) {
            type = 7u;
            const Frame f(ck->axis());
            gl.pos_type = makeV4(ck->center(), 0.0f);
            gl.u_area = makeV4(ck->axis(), ck->area());
            gl.v_cosIn = makeV4(f.s, ck->radius());
            gl.rad_cosOut = makeC4(ck->radiance(), ck->halfLength());
            gl.norm_power = makeV4(f.t, ck->power().luminance());
        } else if (const auto* tl = dynamic_cast<const TriangleLight*>(l)) {
            type = 4u;
            uint32_t primP1 = 0u;
            if (auto it = m_emitterLightToPrim.find(static_cast<uint32_t>(i)); it != m_emitterLightToPrim.end()) {
                primP1 = it->second + 1u;
            }
            gl.pos_type = makeV4(tl->p0(), 0.0f);
            gl.u_area = makeV4(tl->p1() - tl->p0(), tl->area());
            gl.v_cosIn = makeV4(tl->p2() - tl->p0(), u32ToF32(primP1));
            gl.rad_cosOut = makeC4(tl->radiance(), 0.0f);
            gl.norm_power = makeV4(tl->normal(), tl->power().luminance());
        } else if (const auto* pl = dynamic_cast<const PointLight*>(l)) {
            type = 1u;
            gl.pos_type = makeV4(pl->position(), 0.0f);
            gl.rad_cosOut = makeC4(pl->intensity(), 0.0f);
            gl.norm_power = gpu::Vec4{0, 1, 0, pl->power().luminance()};
        } else if (const auto* dl = dynamic_cast<const DirectionalLight*>(l)) {
            type = 2u;
            gl.pos_type = makeV4(dl->direction(), 0.0f);
            gl.rad_cosOut = makeC4(dl->irradiance(), 0.0f);
            gl.norm_power = gpu::Vec4{0, 1, 0, dl->power().luminance()};
        } else if (const auto* sl = dynamic_cast<const SpotLight*>(l)) {
            type = 3u;
            gl.pos_type = makeV4(sl->position(), 0.0f);
            uint32_t iesRef = 0u;
            if (const IesProfile* pr = sl->profile(); pr && !pr->vertical.empty() && !pr->horizontal.empty()) {
                // Aynı profili paylaşan armatürler tabloyu da paylaşır.
                auto [it, fresh] = iesOffsets.try_emplace(pr, static_cast<uint32_t>(iesData.size()) + 1u);
                if (fresh) {
                    iesData.push_back(static_cast<uint32_t>(pr->horizontal.size()));
                    iesData.push_back(static_cast<uint32_t>(pr->vertical.size()));
                    for (const std::vector<float>* part : {&pr->horizontal, &pr->vertical, &pr->values})
                        for (const float x : *part) iesData.push_back(f32ToU32(x));
                }
                iesRef = it->second;
            }
            gl.u_area = makeV4(sl->direction(), u32ToF32(iesRef));
            gl.v_cosIn = makeV4(sl->frame().s, sl->cosInner());
            gl.rad_cosOut = makeC4(sl->intensity(), sl->cosOuter());
            gl.norm_power = makeV4(sl->frame().t, sl->power().luminance());
        }
        const uint32_t meta = (type & 0xFFu) | ((static_cast<uint32_t>(gIdx) & 0xFFu) << 8u) |
                              ((static_cast<uint32_t>(i) & 0xFFFFu) << 16u);
        gl.pos_type.w = u32ToF32(meta);
        gpuLights.push_back(gl);

        // O(1) Light Linking & Shadow Linking 64-bit maskesi
        gpu::GpuLinkEntry le{};
        if (l) {
            const LightLinkSet& ll = l->lightLink();
            if (ll.mode == LightLinkSet::Mode::Include) {
                bool any = false;
                for (uint64_t uid : ll.nodeUids) {
                    if (auto it = m_uidToLinkSlot.find(uid); it != m_uidToLinkSlot.end()) {
                        setBit64(le.lightMask.x, le.lightMask.y, it->second);
                        any = true;
                    }
                }
                if (!any) setBit64(le.lightMask.x, le.lightMask.y, 63u); // boş Include: hiçbir nesne eşleşmez
            } else if (ll.mode == LightLinkSet::Mode::Exclude) {
                for (uint64_t uid : ll.nodeUids) {
                    if (auto it = m_uidToLinkSlot.find(uid); it != m_uidToLinkSlot.end())
                        setBit64(le.lightMask.z, le.lightMask.w, it->second);
                }
            }
            if (ll.shadowMode == LightLinkSet::Mode::Include) {
                bool any = false;
                for (uint64_t uid : ll.shadowNodeUids) {
                    if (auto it = m_uidToLinkSlot.find(uid); it != m_uidToLinkSlot.end()) {
                        setBit64(le.shadowMask.x, le.shadowMask.y, it->second);
                        any = true;
                    }
                }
                if (!any) setBit64(le.shadowMask.x, le.shadowMask.y, 63u);
            } else if (ll.shadowMode == LightLinkSet::Mode::Exclude) {
                for (uint64_t uid : ll.shadowNodeUids) {
                    if (auto it = m_uidToLinkSlot.find(uid); it != m_uidToLinkSlot.end())
                        setBit64(le.shadowMask.z, le.shadowMask.w, it->second);
                }
            }
        }
        linkTable.push_back(le);
    }

    m_lightCount = static_cast<uint32_t>(gpuLights.size());
    uploadBuffer(gpuLights.data(), gpuLights.size() * sizeof(gpu::GpuLight), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_lightBuf);
    uploadBuffer(linkTable.data(), linkTable.size() * sizeof(gpu::GpuLinkEntry), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_linkBuf);

    // Ortam haritası
    const EnvironmentLight* env = m_scene->environment();
    m_hasEnv = (env != nullptr);
    m_envW = 0;
    m_envH = 0;
    m_envHasDist = false;
    std::vector<gpu::Vec4> envPx;
    std::vector<float> envPdf;
    std::vector<uint32_t> lightSamp;
    if (env && env->image() && env->image()->width() > 0 && env->image()->height() > 0) {
        const Image& img = *env->image();
        m_envW = static_cast<uint32_t>(img.width());
        m_envH = static_cast<uint32_t>(img.height());
        m_envHasDist = env->exportDistribution(envPdf, lightSamp);
        envPx.resize(static_cast<size_t>(m_envW) * m_envH);
        for (uint32_t y = 0; y < m_envH; ++y) {
            for (uint32_t x = 0; x < m_envW; ++x) {
                const Color3f c = img.getPixel(static_cast<int>(x), static_cast<int>(y));
                const size_t i = static_cast<size_t>(y) * m_envW + x;
                envPx[i] = gpu::Vec4{c.r, c.g, c.b, m_envHasDist ? envPdf[i] : 0.0f};
            }
        }
    }
    uploadBuffer(envPx.data(), envPx.size() * sizeof(gpu::Vec4), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_envPixBuf);

    // Işık seçimi: CPU'nun LightSampler'ıyla aynı adaylar ve aynı ağaç (pt_lights.glsl)
    const LightSampler& sampler = m_scene->lightSampler();
    const int candidates = static_cast<int>(gpuLights.size()) + (env ? 1 : 0);
    std::vector<gpu::GpuLightNode> lightNodes;
    m_lightSel = {0u, static_cast<uint32_t>(lightSamp.size()), 0u, 0u};
    if (sampler.candidateCount() == candidates && !sampler.isUniform()) {
        m_lightSel[0] = 1u;
        if (sampler.usesBvh()) {
            m_lightSel[0] = 2u;
            for (int i = 0; i < candidates; ++i) {
                const uint64_t trail = sampler.trail(i);
                lightSamp.push_back(static_cast<uint32_t>(trail));
                lightSamp.push_back(static_cast<uint32_t>(trail >> 32u));
                lightSamp.push_back(static_cast<uint32_t>(sampler.trailDepth(i)));
                lightSamp.push_back(static_cast<uint32_t>(sampler.topSlot(i) + 1));
            }
            for (const int i : sampler.infiniteCandidates()) lightSamp.push_back(static_cast<uint32_t>(i));
            lightNodes.reserve(sampler.nodes().size());
            for (const LightSampler::Node& n : sampler.nodes()) {
                gpu::GpuLightNode g{};
                g.lo_phi = makeV4(n.lb.bounds.pMin, n.lb.phi);
                g.hi_cosO = makeV4(n.lb.bounds.pMax, n.lb.cosThetaO);
                g.w_cosE = makeV4(n.lb.w, n.lb.cosThetaE);
                g.link[0] = n.child1;
                g.link[1] = n.light;
                g.link[2] = n.lb.twoSided ? 1 : 0;
                lightNodes.push_back(g);
            }
            m_lightSel[2] = static_cast<uint32_t>(sampler.infiniteCandidates().size());
            m_lightSel[3] = static_cast<uint32_t>(lightNodes.size());
        }
    }
    m_iesOffset = static_cast<uint32_t>(lightSamp.size());
    lightSamp.insert(lightSamp.end(), iesData.begin(), iesData.end());
    // Gölge yakalayıcı ortamı MIS'siz örnekler: telafisiz dağılım da gerekir.
    m_envFullOffset = 0xFFFFFFFFu;
    if (m_envHasDist && m_scene->shadowCatcherShape()) {
        const uint32_t off = static_cast<uint32_t>(lightSamp.size());
        if (env->exportFullDistribution(lightSamp, m_envFullScale)) m_envFullOffset = off;
    }
    uploadBuffer(lightSamp.data(), lightSamp.size() * sizeof(uint32_t), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_lightSampBuf);
    uploadBuffer(lightNodes.data(), lightNodes.size() * sizeof(gpu::GpuLightNode), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_lightNodeBuf);
    m_descriptorsDirty = true;
}

void VulkanDevice::rebuildVolumes() {
    std::vector<gpu::GpuVolume> gpuVols;
    std::vector<float> volData;
    constexpr uint32_t kNone = 0xFFFFFFFFu;

    for (const auto& vp : m_scene->volumes().volumes()) {
        if (!vp || !vp->valid()) continue;
        const GridVolume::GpuVolumeExport ex = vp->exportGpuData(96);
        if (ex.majPacked.empty() || ex.majRes[0] <= 0 || ex.majRes[1] <= 0 || ex.majRes[2] <= 0) continue;

        auto appendFloats = [&](const std::vector<float>& src) -> uint32_t {
            if (src.empty()) return kNone;
            const uint32_t off = static_cast<uint32_t>(volData.size());
            volData.insert(volData.end(), src.begin(), src.end());
            return off;
        };

        const uint32_t majOff = appendFloats(ex.majPacked);
        const uint32_t densOff = ex.hasDensity ? appendFloats(ex.density) : kNone;
        const uint32_t emitOff = ex.hasEmissionGrid ? appendFloats(ex.emission) : kNone;
        const uint32_t tempOff = ex.hasTemperature ? appendFloats(ex.temperature) : kNone;

        const VolumeParams& pr = vp->params();
        const Mat4f& m = ex.worldToRefIndex;
        gpu::GpuVolume gv{};
        gv.w2iRow0 = gpu::Vec4{m.data[0][0], m.data[0][1], m.data[0][2], m.data[0][3]};
        gv.w2iRow1 = gpu::Vec4{m.data[1][0], m.data[1][1], m.data[1][2], m.data[1][3]};
        gv.w2iRow2 = gpu::Vec4{m.data[2][0], m.data[2][1], m.data[2][2], m.data[2][3]};
        gv.lo_cell = makeV4(ex.majLo, ex.majCell);
        gv.majRes_off = gpu::UVec4{static_cast<uint32_t>(ex.majRes[0]), static_cast<uint32_t>(ex.majRes[1]),
                                   static_cast<uint32_t>(ex.majRes[2]), majOff};
        gv.voxOrigin_density = makeV4(ex.voxOrigin, pr.density);
        gv.voxScale_aniso = makeV4(ex.voxScale, pr.anisotropy);
        gv.voxRes_densOff = gpu::UVec4{static_cast<uint32_t>(ex.voxRes[0]), static_cast<uint32_t>(ex.voxRes[1]),
                                       static_cast<uint32_t>(ex.voxRes[2]), densOff};
        uint32_t vflags = 0u;
        if (vp->emissive()) vflags |= 1u;
        if (ex.hasTemperature) vflags |= 2u;
        if (ex.hasEmissionGrid) vflags |= 4u;
        if (ex.hasDensity) vflags |= 8u;
        gv.emitOff_tempOff_fl = gpu::UVec4{emitOff, tempOff, vflags, f32ToU32(ex.emitFloor)};
        gv.albedo_emitStr = makeC4(pr.albedo, pr.emissionStrength);
        gv.emitCol_bbInt = makeC4(pr.emissionColor, pr.blackbodyIntensity);
        gv.bbTint_tScale = makeC4(pr.blackbodyTint, pr.temperatureScale);
        gv.tOff_pad = gpu::Vec4{pr.temperatureOffset, 0.0f, 0.0f, 0.0f};
        gpuVols.push_back(gv);
    }

    m_volumeCount = static_cast<uint32_t>(gpuVols.size());
    uploadBuffer(gpuVols.data(), gpuVols.size() * sizeof(gpu::GpuVolume), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_volBuf);
    uploadBuffer(volData.data(), volData.size() * sizeof(float), vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, m_volDataBuf);
    m_descriptorsDirty = true;
}

// ═══════════════════════════════════════════════════════════════════════════
// Çıktı tamponları, tanımlayıcı güncellemesi ve render
// ═══════════════════════════════════════════════════════════════════════════

bool VulkanDevice::ensureOutputBuffers(int w, int h, bool wantAovs, uint32_t passStride, bool wantWavefront) {
    const vk::VkDeviceSize pix = static_cast<vk::VkDeviceSize>(w) * static_cast<vk::VkDeviceSize>(h);
    // Her tampon kendi boyutuna bakar: çözünürlük başka bir kipte (AOV'siz, kuyruksuz) değişmiş olabilir.
    // Biraz büyük tampon saklanır (etkileşimde çözünürlük merdiveni), çok büyüğü VRAM'i geri vermek için
    // yenilenir.
    auto fit = [&](GpuBuffer& b, vk::VkDeviceSize bytes, vk::VkFlags usage, BufferHome home = BufferHome::Device) {
        const vk::VkDeviceSize need = std::max<vk::VkDeviceSize>(bytes, 64u);
        if (b.buf != vk::VK_NULL_HANDLE && b.size >= need && b.size <= std::max<vk::VkDeviceSize>(need * 4u, 1u << 20)) return true;
        m_descriptorsDirty = true;
        return createBuffer(need, usage, b, false, home);
    };
    constexpr vk::VkFlags kStorage = vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    if (!fit(m_outBeautyBuf, pix * sizeof(gpu::Vec4), kStorage) ||
        !fit(m_outAovBuf, wantAovs ? pix * 3 * sizeof(gpu::Vec4) : 0, kStorage) ||
        !fit(m_outPassBuf, pix * passStride * sizeof(gpu::Vec4), kStorage)) {
        return false;
    }
    // SSS'li sahnede gölge kuyruğunun ikinci yarısı çıkış köşelerinindir (wf_pathtracer.comp).
    if (wantWavefront &&
        (!fit(m_wfPathBuf, pix * sizeof(gpu::GpuPathState), kStorage) ||
         !fit(m_wfRayABuf, pix * sizeof(gpu::GpuRayWork), kStorage) ||
         !fit(m_wfRayBBuf, pix * sizeof(gpu::GpuRayWork), kStorage) ||
         !fit(m_wfHitBuf, pix * sizeof(gpu::GpuHitWork), kStorage) ||
         !fit(m_wfShadowBuf, pix * sizeof(gpu::GpuShadowWork) * (m_hasSubsurface ? 2u : 1u), kStorage) ||
         !fit(m_wfCntBuf, 64, kStorage))) {
        return false;
    }
    // Geri okuma: beauty | AOV | geçişler
    return fit(m_readbackBuf, pix * sizeof(gpu::Vec4) * (1u + (wantAovs ? 3u : 0u) + passStride),
               0, BufferHome::Readback);
}

void VulkanDevice::updateDescriptorSets(bool wantWavefront) {
    auto writeSet = [&](vk::VkDescriptorSet ds, bool withAs, bool withWf) {
        if (!ds) return;
        std::array<vk::VkDescriptorBufferInfo, 30> bi{};
        std::vector<vk::VkWriteDescriptorSet> writes;
        writes.reserve(30);
        auto addBuf = [&](uint32_t b, vk::VkDescriptorType t, const GpuBuffer& gb) {
            bi[b] = vk::VkDescriptorBufferInfo{gb.buf, 0, vk::VK_WHOLE_SIZE};
            vk::VkWriteDescriptorSet w{};
            w.dstSet = ds;
            w.dstBinding = b;
            w.descriptorCount = 1;
            w.descriptorType = t;
            w.pBufferInfo = &bi[b];
            writes.push_back(w);
        };
        addBuf(0, vk::VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, m_uboBuf);
        addBuf(1, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_primBuf);
        addBuf(2, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_bvhBuf);
        addBuf(3, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_matBuf);
        addBuf(4, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_lightBuf);
        addBuf(5, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_texInfoBuf);
        addBuf(6, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_texPixBuf);
        addBuf(7, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_envPixBuf);
        addBuf(8, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_outBeautyBuf);
        addBuf(9, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_outAovBuf);
        addBuf(10, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_linkBuf);
        addBuf(11, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_motionBuf);
        addBuf(12, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_outPassBuf);
        addBuf(20, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_bsdfLutBuf);
        addBuf(21, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_primTanBuf);
        addBuf(22, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_volBuf);
        addBuf(23, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_volDataBuf);
        addBuf(24, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_labelBuf);
        addBuf(25, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_lightSampBuf);
        addBuf(26, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_lightNodeBuf);
        addBuf(27, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_causticGridBuf);
        addBuf(28, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_causticPhotonBuf);
        addBuf(29, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_causticInfoBuf);

        vk::VkWriteDescriptorSetAccelerationStructureKHR asWrite{};
        if (withAs && m_tlas != vk::VK_NULL_HANDLE) {
            asWrite.accelerationStructureCount = 1;
            asWrite.pAccelerationStructures = &m_tlas;
            vk::VkWriteDescriptorSet w{};
            w.pNext = &asWrite;
            w.dstSet = ds;
            w.dstBinding = 13;
            w.descriptorCount = 1;
            w.descriptorType = vk::VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
            writes.push_back(w);
        }
        if (withWf && m_wfPathBuf.buf != vk::VK_NULL_HANDLE) {
            addBuf(14, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_wfPathBuf);
            addBuf(15, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_wfRayABuf);
            addBuf(16, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_wfRayBBuf);
            addBuf(17, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_wfHitBuf);
            addBuf(18, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_wfShadowBuf);
            addBuf(19, vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_wfCntBuf);
        }
        m_vk.updateDescriptorSets(m_device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
    };

    writeSet(m_dsCompute, false, false);
    if (m_hasRayQuery && m_tlas != vk::VK_NULL_HANDLE) writeSet(m_dsRt, true, false);
    if (wantWavefront) {
        writeSet(m_dsWf, false, true);
        if (m_hasRayQuery && m_tlas != vk::VK_NULL_HANDLE) writeSet(m_dsWfRt, true, true);
    }
    m_descriptorsDirty = false;
}

/// Kuyruksuz kipte bir foton haritasını paylaşan örnek sayısı.
constexpr int kCausticBatch = 4;

bool VulkanDevice::prepareCaustics(const CameraGpuDesc& camera, int width, int height) {
    const CausticPass plan = planCaustics(m_causticTargets, camera, width, height);
    m_causticPhotons = plan.photons;
    const auto fit = [&](GpuBuffer& b, vk::VkDeviceSize bytes, BufferHome home) {
        if (b.buf != vk::VK_NULL_HANDLE && b.size >= bytes) return true;
        m_descriptorsDirty = true;
        return createBuffer(bytes, vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, b, false, home);
    };
    std::vector<gpu::Vec4> info(2 + 2 * m_causticTargets.size());
    if (!fit(m_causticGridBuf, std::max<vk::VkDeviceSize>(plan.photons * 2ull * 8ull, 64), BufferHome::Device) ||
        !fit(m_causticPhotonBuf, std::max<vk::VkDeviceSize>(plan.photons * sizeof(gpu::GpuCausticPhoton), 64), BufferHome::Device) ||
        !fit(m_causticInfoBuf, (2 + 2 * kMaxCausticTargets) * sizeof(gpu::Vec4), BufferHome::Upload) || !m_causticInfoBuf.mapped)
        return false;
    info[0] = gpu::Vec4{u32ToF32(static_cast<uint32_t>(m_causticTargets.size())), u32ToF32(plan.photons),
                        u32ToF32(plan.photons * 2u - 1u), 0.0f};
    info[1] = gpu::Vec4{plan.radius, 0.0f, 0.0f, 0.0f};
    float sum = 0.0f;
    for (size_t i = 0; i < m_causticTargets.size(); ++i) {
        sum += plan.pick[i];
        info[2 + 2 * i] = makeV4(m_causticTargets[i].pMin, sum);
        info[3 + 2 * i] = makeV4(m_causticTargets[i].pMax, plan.pick[i]);
    }
    std::memcpy(m_causticInfoBuf.mapped, info.data(), info.size() * sizeof(gpu::Vec4));
    return true;
}

void VulkanDevice::recordCausticPass(uint32_t sampleIdx, bool useRt) {
    const auto barrier = [&](vk::VkFlags srcStage, vk::VkFlags srcAccess) {
        vk::VkMemoryBarrier mb{};
        mb.srcAccessMask = srcAccess;
        mb.dstAccessMask = vk::VK_ACCESS_SHADER_READ_BIT | vk::VK_ACCESS_SHADER_WRITE_BIT;
        m_vk.cmdPipelineBarrier(m_cmdBuf, srcStage, vk::VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
    };
    fullBarrier(); // önceki örneğin okumaları bitsin
    m_vk.cmdFillBuffer(m_cmdBuf, m_causticGridBuf.buf, 0, static_cast<vk::VkDeviceSize>(m_causticPhotons) * 16u, 0);
    barrier(vk::VK_PIPELINE_STAGE_TRANSFER_BIT, vk::VK_ACCESS_TRANSFER_WRITE_BIT);
    const uint32_t push[4] = {0u, sampleIdx, 0u, 0u};
    const vk::VkPipelineLayout layout = useRt ? m_plWfRt : m_plWf;
    m_vk.cmdBindPipeline(m_cmdBuf, vk::VK_PIPELINE_BIND_POINT_COMPUTE, useRt ? m_pipeCausticsRt : m_pipeCaustics);
    m_vk.cmdBindDescriptorSets(m_cmdBuf, vk::VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, useRt ? &m_dsWfRt : &m_dsWf, 0, nullptr);
    m_vk.cmdPushConstants(m_cmdBuf, layout, vk::VK_SHADER_STAGE_COMPUTE_BIT, 0, 16, push);
    m_vk.cmdDispatch(m_cmdBuf, m_causticPhotons / 64u, 1, 1);
    barrier(vk::VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, vk::VK_ACCESS_SHADER_WRITE_BIT);
}

SampleBatchResult VulkanDevice::render(const Camera& camera, const RenderSettings& settings, RenderTargets& targets,
                                       int firstSample, int count, const std::atomic<bool>* cancel) {
    SampleBatchResult res;
    if (!m_scene || !targets.beauty || count <= 0) return SampleBatchResult{false, 0};
    if (cancel && cancel->load(std::memory_order_relaxed)) return SampleBatchResult{false, 0};

    const int w = targets.beauty->width();
    const int h = targets.beauty->height();
    if (w <= 0 || h <= 0) return res;

    const bool wantAovs = (targets.aovs != nullptr);
    const bool wantPasses = (targets.passes != nullptr);
    if (wantAovs && (targets.aovs->albedo.width() != w || targets.aovs->albedo.height() != h))
        targets.aovs->resize(w, h);
    const bool groupsOnly = wantPasses && targets.passes->groupsOnly;
    if (wantPasses) {
        if (!targets.passes->sized(w, h)) targets.passes->resize(w, h);
        const auto& lgNames = m_scene->lightGroupNames();
        bool lgOk = (targets.passes->lightGroups.size() == lgNames.size());
        for (size_t i = 0; lgOk && i < lgNames.size(); ++i)
            lgOk = targets.passes->lightGroups[i].first == lgNames[i] &&
                   targets.passes->lightGroups[i].second.width() == w &&
                   targets.passes->lightGroups[i].second.height() == h;
        if (!lgOk) targets.passes->initLightGroups(w, h, lgNames);
    }
    // Piksel başına geçiş vec4'ü (pathtracer_common.glsl passStride ile aynı).
    const uint32_t groupCount = wantPasses ? static_cast<uint32_t>(std::min<size_t>(m_scene->lightGroupNames().size(), 16u)) : 0u;
    const uint32_t passStride = !wantPasses ? 0u : groupsOnly ? std::max(groupCount, 1u) : gpu::kGpuPassVec4Stride;
    if (wantPasses && !groupsOnly) {
        // Cryptomatte manifest ön-kayıt (CPU renderer.cpp ile birebir aynı)
        const auto& shapeNames = m_scene->shapeNames();
        const auto& shapeOwners = m_scene->shapeOwners();
        const auto& matNames = m_scene->materialNames();
        size_t anonShape = 0, anonMat = 0;
        std::unordered_set<const Material*> seenMats;
        auto regMatName = [&](const Material* m) {
            if (!m || !seenMats.insert(m).second) return;
            if (auto it = matNames.find(m); it != matNames.end() && !it->second.empty())
                targets.passes->cryptoMaterial.registerName(it->second);
            else
                targets.passes->cryptoMaterial.registerName("material_" + std::to_string(anonMat++));
        };
        for (const auto& [m, name] : matNames)
            if (m && !name.empty()) { seenMats.insert(m); targets.passes->cryptoMaterial.registerName(name); }
        for (const auto& sp : m_scene->shapes()) {
            if (!sp) continue;
            const void* ptr = sp.get();
            if (auto it = shapeNames.find(ptr); it != shapeNames.end() && !it->second.empty())
                targets.passes->cryptoObject.registerName(it->second);
            else if (auto oit = shapeOwners.find(ptr); oit != shapeOwners.end() && oit->second != 0)
                targets.passes->cryptoObject.registerName("object_" + std::to_string(oit->second));
            else
                targets.passes->cryptoObject.registerName("shape_" + std::to_string(anonShape++));
            if (const auto* inst = dynamic_cast<const MeshInstance*>(sp.get())) {
                regMatName(inst->material());
                if (inst->mesh()) regMatName(inst->mesh()->material());
            } else if (const auto* mesh = dynamic_cast<const TriangleMesh*>(sp.get())) regMatName(mesh->material());
            else if (const auto* sph = dynamic_cast<const Sphere*>(sp.get())) regMatName(sph->material());
            else if (const auto* dsk = dynamic_cast<const Disk*>(sp.get())) regMatName(dsk->material());
            else if (const auto* cyl = dynamic_cast<const Cylinder*>(sp.get())) regMatName(cyl->material());
            else if (const auto* tri = dynamic_cast<const Triangle*>(sp.get())) regMatName(tri->material());
        }
    }

    // Auto: ekran kartında wavefront. Kuyruklar piksel başına ~320 bayt tutar (4K'da ~2.7 GB); VRAM'in
    // %40'ını aşacak karede aynı fiziği kuyruksuz megakernel işler.
    const uint64_t wfBytes = static_cast<uint64_t>(w) * static_cast<uint64_t>(h) *
                             (sizeof(gpu::GpuPathState) + 2 * sizeof(gpu::GpuRayWork) + sizeof(gpu::GpuHitWork) +
                              (m_hasSubsurface ? 2 : 1) * sizeof(gpu::GpuShadowWork));
    const bool wfFits = !m_discrete || wfBytes * 5 <= m_vramBytes * 2;
    const bool useWavefront =
        wfFits && (settings.gpuMode == GpuMode::Wavefront || (settings.gpuMode == GpuMode::Auto && m_hardware));
    bool useRt = m_hasRayQuery && (m_tlas != vk::VK_NULL_HANDLE) && !useWavefront &&
                 settings.gpuMode != GpuMode::Megakernel;
    if (useWavefront) {
        const bool wfWantRt = m_hasRayQuery && (m_tlas != vk::VK_NULL_HANDLE);
        if (!ensureWfPipelines(wfWantRt)) return SampleBatchResult{false, 0};
    } else if (useRt) {
        if (!ensureRtPipeline()) {
            useRt = false;
            if (!ensureComputePipeline()) return SampleBatchResult{false, 0};
        }
    } else {
        if (!ensureComputePipeline()) return SampleBatchResult{false, 0};
    }
    const bool caustics = settings.caustics && !m_causticTargets.empty() && (m_lightCount > 0 || m_hasEnv);
    const bool causticRt = m_hasRayQuery && m_tlas != vk::VK_NULL_HANDLE && settings.gpuMode != GpuMode::Megakernel;
    if (caustics && !useWavefront && count > kCausticBatch) {
        // Megakernel bütün örnekleri tek gönderimde izler: fotonlar birkaç örnekte bir yenilensin diye parçalanır.
        for (int s = 0; s < count; s += kCausticBatch) {
            const SampleBatchResult part = render(camera, settings, targets, firstSample + s, std::min(kCausticBatch, count - s), cancel);
            res.samplesTraced += part.samplesTraced;
            if (!part.completed) return SampleBatchResult{false, res.samplesTraced};
        }
        res.completed = true;
        return res;
    }
    if (!ensureOutputBuffers(w, h, wantAovs, passStride, useWavefront)) return SampleBatchResult{false, 0};
    if ((caustics || m_causticInfoBuf.buf == vk::VK_NULL_HANDLE) && !prepareCaustics(camera.describeGpu(), w, h)) return SampleBatchResult{false, 0};
    if (caustics && !ensureCausticPipeline(causticRt)) return SampleBatchResult{false, 0};
    if (m_descriptorsDirty || useWavefront || caustics) updateDescriptorSets(useWavefront || caustics);
    if (!m_uboBuf.mapped || !m_readbackBuf.mapped) return SampleBatchResult{false, 0};

    // UBO doldur
    const CameraGpuDesc cam0 = camera.describeGpu();
    const CameraGpuDesc cam1 = camera.describeGpuEnd();
    const EnvironmentLight* env = m_scene->environment();
    const Background& bg = m_scene->background();

    uint32_t bitFlags = 0u;
    if (settings.motionBlur) bitFlags |= 1u;
    if (m_hasEnv) bitFlags |= 2u;
    if (env && env->hasSun()) bitFlags |= 4u;
    if (settings.motionBlur && camera.hasShutterEnd()) bitFlags |= 8u;
    if (m_hasSecBvh) bitFlags |= 16u;
    if (m_scene->hasShadowLinks()) bitFlags |= 32u;
    if (m_scene->hasLightLinks()) bitFlags |= 64u;
    if (settings.samplingPattern == SamplingPattern::BlueNoise) bitFlags |= 128u;
    if (m_scene->backgroundLightGroupIndex() == 0) bitFlags |= 256u;

    const int bnBudget = settings.blueNoiseBudget > 0
                             ? settings.blueNoiseBudget
                             : std::max(1, settings.samplesPerPixel);
    uint32_t bnLog2 = 0u;
    while ((1u << bnLog2) < static_cast<uint32_t>(bnBudget) && bnLog2 < 16u) ++bnLog2;

    gpu::GpuUniforms ubo{};
    ubo.dims = gpu::UVec4{static_cast<uint32_t>(w), static_cast<uint32_t>(h),
                          static_cast<uint32_t>(firstSample), static_cast<uint32_t>(count)};
    ubo.counts = gpu::UVec4{m_primCount, m_bvhNodeCount, m_lightCount, static_cast<uint32_t>(std::max(1, settings.maxBounces))};
    ubo.envInfo = gpu::UVec4{m_envW, m_envH, static_cast<uint32_t>(bg.mode),
                             static_cast<uint32_t>(std::max(0, m_scene->envLightGroupIndex()))};
    ubo.flags = gpu::UVec4{wantAovs ? 1u : 0u, !wantPasses ? 0u : groupsOnly ? 2u : 1u,
                           static_cast<uint32_t>(m_scene->lightGroupNames().size()), bitFlags};
    ubo.camPos_lens = makeV4(cam0.position, cam0.lensRadius);
    ubo.camLL_ortho = makeV4(cam0.lowerLeft, cam0.orthographic ? 1.0f : 0.0f);
    ubo.camHoriz_ao = makeV4(cam0.horizontal, settings.aoStrength);
    ubo.camVert_clamp = makeV4(cam0.vertical, settings.clampIndirect);
    ubo.camU_rot = makeV4(cam0.u, env ? env->rotation() : 0.0f);
    ubo.camV_int = makeV4(cam0.v, env ? env->intensity() : 0.0f);
    ubo.camFwd_shadowQ = makeV4(cam0.forward, static_cast<float>(std::max(1, settings.shadowQuality)));
    ubo.bgColor_filter = makeC4(bg.color, settings.filter.width);
    if (env && env->hasSun()) {
        ubo.sunDir_cosMax = makeV4(env->sunDirection(), env->sunCosMax());
        ubo.sunRad_ftype = makeC4(env->sunRadiance(), static_cast<float>(settings.filter.type));
    } else {
        ubo.sunRad_ftype.w = static_cast<float>(settings.filter.type);
    }
    ubo.camEndPos_lens = makeV4(cam1.position, cam1.lensRadius);
    ubo.camEndLL_sec = makeV4(cam1.lowerLeft, u32ToF32(m_secBvhRoot));
    ubo.camEndHoriz_p = makeV4(cam1.horizontal, u32ToF32(settings.gpuSeed()));
    ubo.camEndVert_p = makeV4(cam1.vertical, u32ToF32(m_volumeCount));
    ubo.camEndFwd_p = makeV4(cam1.forward, u32ToF32(bnLog2));
    ubo.lightSel = gpu::UVec4{m_lightSel[0], m_lightSel[1], m_lightSel[2], m_lightSel[3]};
    if (env) ubo.envSamp = gpu::Vec4{env->sunPdfWeight(), env->meanLuminance(), m_envHasDist ? 1.0f : 0.0f, 0.0f};
    ubo.extra = gpu::UVec4{m_envFullOffset, m_iesOffset, m_features | (caustics ? gpu::kGpuFeatureCaustics : 0u), f32ToU32(m_envFullScale)};
    std::memcpy(m_uboBuf.mapped, &ubo, sizeof(ubo));

    // Gönderim boyu: hedef ~0.1 sn. Tahmin yavaş parçada hemen düşer, hızlıda en çok 1.5 kat artar (boş
    // gökyüzünden cama geçen bant gibi ani yavaşlamalar için); üst sınır da yavaş sahnede TDR'den uzak tutar.
    constexpr double kTargetSeconds = 0.1;
    constexpr double kMaxPathsPerSubmit = 8.0e6;
    if (m_pathsPerSecond <= 0.0) m_pathsPerSecond = 2.0e6;
    auto pathBudget = [&] { return std::clamp(m_pathsPerSecond * kTargetSeconds, 64.0, kMaxPathsPerSubmit); };
    auto submitPaths = [&](double paths) {
        m_vk.endCommandBuffer(m_cmdBuf);
        const auto t0 = std::chrono::steady_clock::now();
        if (!submitAndWait(m_cmdBuf)) return false;
        const double sec = std::max(1e-5, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        m_pathsPerSecond = std::min(paths / sec, m_pathsPerSecond * 1.5);
        return true;
    };
    auto cancelled = [&] { return cancel && cancel->load(std::memory_order_relaxed); };

    auto memBarrier = [&](vk::VkFlags srcStage, vk::VkFlags srcAccess, vk::VkFlags dstStage, vk::VkFlags dstAccess) {
        vk::VkMemoryBarrier mb{};
        mb.srcAccessMask = srcAccess;
        mb.dstAccessMask = dstAccess;
        m_vk.cmdPipelineBarrier(m_cmdBuf, srcStage, dstStage, 0, 1, &mb, 0, nullptr, 0, nullptr);
    };

    if (useWavefront) {
        const uint32_t totalPix = static_cast<uint32_t>(w) * static_cast<uint32_t>(h);
        // Vulkan bir boyutta yalnız 65535 grubu güvence eder: kuyruk satırlara katlanır (queueIndex()).
        const uint32_t groups = (totalPix + 63u) / 64u;
        const uint32_t dx = std::min(groups, 65535u);
        const uint32_t dy = (groups + dx - 1u) / dx;
        const bool wfUseRt = m_hasRayQuery && (m_tlas != vk::VK_NULL_HANDLE);
        const uint32_t maxB = static_cast<uint32_t>(std::max(1, settings.maxBounces));
        // Işın izleyen aşamalar RT varsa onun boru hattını ve tanımlayıcı kümesini kullanır.
        const vk::VkPipelineLayout traceLayout = wfUseRt ? m_plWfRt : m_plWf;
        const vk::VkDescriptorSet traceSet = wfUseRt ? m_dsWfRt : m_dsWf;
        auto bindTrace = [&](vk::VkPipeline pipe, const uint32_t* push) {
            m_vk.cmdBindPipeline(m_cmdBuf, vk::VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
            m_vk.cmdBindDescriptorSets(m_cmdBuf, vk::VK_PIPELINE_BIND_POINT_COMPUTE, traceLayout, 0, 1, &traceSet, 0, nullptr);
            m_vk.cmdPushConstants(m_cmdBuf, traceLayout, vk::VK_SHADER_STAGE_COMPUTE_BIT, 0, 16, push);
        };
        int pending = 0; // kayıttaki örnek sayısı
        for (int s = 0; s < count; ++s) {
            if (pending == 0) {
                if (cancelled()) return SampleBatchResult{false, 0};
                beginCommands();
            }
            m_vk.cmdFillBuffer(m_cmdBuf, m_wfCntBuf.buf, 0, 16, 0);
            memBarrier(vk::VK_PIPELINE_STAGE_TRANSFER_BIT, vk::VK_ACCESS_TRANSFER_WRITE_BIT,
                       vk::VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                       vk::VK_ACCESS_SHADER_READ_BIT | vk::VK_ACCESS_SHADER_WRITE_BIT);

            if (caustics) recordCausticPass(static_cast<uint32_t>(firstSample + s), causticRt);
            uint32_t pc[4] = {0u, static_cast<uint32_t>(firstSample + s), 0u, s == 0 ? 1u : 0u};
            m_vk.cmdBindPipeline(m_cmdBuf, vk::VK_PIPELINE_BIND_POINT_COMPUTE, m_pipeWfGen);
            m_vk.cmdBindDescriptorSets(m_cmdBuf, vk::VK_PIPELINE_BIND_POINT_COMPUTE, m_plWf, 0, 1, &m_dsWf, 0, nullptr);
            m_vk.cmdPushConstants(m_cmdBuf, m_plWf, vk::VK_SHADER_STAGE_COMPUTE_BIT, 0, 16, pc);
            m_vk.cmdDispatch(m_cmdBuf, dx, dy, 1);
            memBarrier(vk::VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, vk::VK_ACCESS_SHADER_WRITE_BIT,
                       vk::VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                       vk::VK_ACCESS_SHADER_READ_BIT | vk::VK_ACCESS_SHADER_WRITE_BIT);

            // İnce camdan düz geçiş sekme sayılmaz ama kuyrukta bir tur harcar.
            const uint32_t rounds = maxB + (m_hasThinWalls ? 8u : 0u);
            for (uint32_t bounce = 0; bounce <= rounds; ++bounce) {
                const uint32_t ping = bounce & 1u;
                pc[0] = bounce;
                pc[2] = ping;
                pc[3] = 0u;

                // Sonraki kuyruk ve gölge sayacını sıfırla (yarışmasız)
                m_vk.cmdFillBuffer(m_cmdBuf, m_wfCntBuf.buf, static_cast<vk::VkDeviceSize>((1u - ping) * 4u), 4, 0);
                m_vk.cmdFillBuffer(m_cmdBuf, m_wfCntBuf.buf, 8, 8, 0);
                memBarrier(vk::VK_PIPELINE_STAGE_TRANSFER_BIT, vk::VK_ACCESS_TRANSFER_WRITE_BIT,
                           vk::VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           vk::VK_ACCESS_SHADER_READ_BIT | vk::VK_ACCESS_SHADER_WRITE_BIT);

                // Stage 1: Intersect (RT veya Compute BVH2)
                bindTrace(wfUseRt ? m_pipeWfIntersectRt : m_pipeWfIntersect, pc);
                m_vk.cmdDispatch(m_cmdBuf, dx, dy, 1);
                memBarrier(vk::VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, vk::VK_ACCESS_SHADER_WRITE_BIT,
                           vk::VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           vk::VK_ACCESS_SHADER_READ_BIT | vk::VK_ACCESS_SHADER_WRITE_BIT);

                // Stage 2: Shade
                bindTrace(wfUseRt ? m_pipeWfShadeRt : m_pipeWfShade, pc);
                m_vk.cmdDispatch(m_cmdBuf, dx, dy, 1);
                memBarrier(vk::VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, vk::VK_ACCESS_SHADER_WRITE_BIT,
                           vk::VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           vk::VK_ACCESS_SHADER_READ_BIT | vk::VK_ACCESS_SHADER_WRITE_BIT);

                // Stage 3: Shadow (SSS çıkış kuyruğu ayrı dağıtım: aynı piksele iki eşzamanlı yazma olmaz)
                for (uint32_t queue = 0; queue < (m_hasSubsurface ? 2u : 1u); ++queue) {
                    pc[3] = queue;
                    bindTrace(wfUseRt ? m_pipeWfShadowRt : m_pipeWfShadow, pc);
                    m_vk.cmdDispatch(m_cmdBuf, dx, dy, 1);
                    memBarrier(vk::VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, vk::VK_ACCESS_SHADER_WRITE_BIT,
                               vk::VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                               vk::VK_ACCESS_SHADER_READ_BIT | vk::VK_ACCESS_SHADER_WRITE_BIT);
                }
            }
            ++pending;
            if (s + 1 == count || static_cast<double>(totalPix) * (pending + 1) > pathBudget()) {
                fullBarrier();
                if (!submitPaths(static_cast<double>(totalPix) * pending)) return SampleBatchResult{false, 0};
                pending = 0;
            }
        }
    } else {
        if (caustics) {
            beginCommands();
            recordCausticPass(static_cast<uint32_t>(firstSample), causticRt);
            m_vk.endCommandBuffer(m_cmdBuf);
            if (!submitAndWait(m_cmdBuf)) return SampleBatchResult{false, 0};
        }
        const uint32_t gx = (static_cast<uint32_t>(w) + 7u) / 8u;
        const uint32_t gy = (static_cast<uint32_t>(h) + 7u) / 8u;
        // Her bant bütün örneklerini tek seferde izler ve yalnız kendi piksellerini yazar: bantlar arasında
        // geri okuma gerekmez. Bütçe bir satır grubuna yetmiyorsa satır da bölünür.
        const double pathsPerGroup = 64.0 * count;
        for (uint32_t y = 0, x = 0; y < gy;) {
            if (cancelled()) return SampleBatchResult{false, 0};
            const uint64_t budget = static_cast<uint64_t>(std::max(1.0, pathBudget() / pathsPerGroup));
            uint32_t nx = gx, ny = 1;
            if (x == 0 && budget >= gx) ny = static_cast<uint32_t>(std::min<uint64_t>(budget / gx, gy - y));
            else nx = static_cast<uint32_t>(std::min<uint64_t>(budget, gx - x));
            beginCommands();
            m_vk.cmdBindPipeline(m_cmdBuf, vk::VK_PIPELINE_BIND_POINT_COMPUTE, useRt ? m_pipeRt : m_pipeCompute);
            m_vk.cmdBindDescriptorSets(m_cmdBuf, vk::VK_PIPELINE_BIND_POINT_COMPUTE, useRt ? m_plRt : m_plCompute, 0, 1,
                                       useRt ? &m_dsRt : &m_dsCompute, 0, nullptr);
            m_vk.cmdDispatchBase(m_cmdBuf, x, y, 0, nx, ny, 1);
            fullBarrier();
            if (!submitPaths(pathsPerGroup * nx * ny)) return SampleBatchResult{false, 0};
            x += nx;
            if (x >= gx) {
                x = 0;
                y += ny;
            }
        }
    }

    // VRAM → CPU önbellekli tampon
    const vk::VkDeviceSize pixBytes = static_cast<vk::VkDeviceSize>(w) * static_cast<vk::VkDeviceSize>(h) * sizeof(gpu::Vec4);
    const vk::VkDeviceSize aovOff = pixBytes;
    const vk::VkDeviceSize passOff = aovOff + (wantAovs ? pixBytes * 3 : 0);
    beginCommands();
    auto copyOut = [&](const GpuBuffer& src, vk::VkDeviceSize dstOff, vk::VkDeviceSize bytes) {
        vk::VkBufferCopy region{};
        region.dstOffset = dstOff;
        region.size = bytes;
        m_vk.cmdCopyBuffer(m_cmdBuf, src.buf, m_readbackBuf.buf, 1, &region);
    };
    copyOut(m_outBeautyBuf, 0, pixBytes);
    if (wantAovs) copyOut(m_outAovBuf, aovOff, pixBytes * 3);
    if (wantPasses) copyOut(m_outPassBuf, passOff, pixBytes * passStride);
    memBarrier(vk::VK_PIPELINE_STAGE_TRANSFER_BIT, vk::VK_ACCESS_TRANSFER_WRITE_BIT,
               vk::VK_PIPELINE_STAGE_HOST_BIT, vk::VK_ACCESS_HOST_READ_BIT);
    m_vk.endCommandBuffer(m_cmdBuf);
    if (!submitAndWait(m_cmdBuf)) return SampleBatchResult{false, 0};

    // Geri okuma: Beauty + AOV + LightPass + LightGroups + Cryptomatte
    const auto* readPtr = static_cast<const uint8_t*>(m_readbackBuf.mapped);
    const auto* beautyPtr = reinterpret_cast<const gpu::Vec4*>(readPtr);
    const auto* aovPtr = wantAovs ? reinterpret_cast<const gpu::Vec4*>(readPtr + aovOff) : nullptr;
    const auto* passPtr = wantPasses ? reinterpret_cast<const gpu::Vec4*>(readPtr + passOff) : nullptr;
    const uint32_t cnt = static_cast<uint32_t>(count);

    auto accumulateRows = [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            for (int x = 0; x < w; ++x) {
                const size_t idx = static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x);
                const gpu::Vec4& b = beautyPtr[idx];
                targets.beauty->addBatch(x, y, Color3f(b.x, b.y, b.z), cnt, false);

                if (wantAovs) {
                    const gpu::Vec4& a0 = aovPtr[idx * 3 + 0];
                    const gpu::Vec4& a1 = aovPtr[idx * 3 + 1];
                    targets.aovs->albedo.addBatch(x, y, Color3f(a0.x, a0.y, a0.z), cnt, false);
                    targets.aovs->alpha.addBatch(x, y, Color3f(a0.w), cnt, false);
                    targets.aovs->normal.addBatch(x, y, Color3f(a1.x, a1.y, a1.z), cnt, true);
                }
                if (groupsOnly) {
                    const gpu::Vec4* lg = passPtr + idx * passStride;
                    for (uint32_t g = 0; g < groupCount; ++g)
                        targets.passes->lightGroups[g].second.addBatch(x, y, Color3f(lg[g].x, lg[g].y, lg[g].z), cnt, false);
                } else if (wantPasses) {
                    const size_t base = idx * passStride;
                    for (int k = 0; k < static_cast<int>(LightPass::Count); ++k) {
                        const gpu::Vec4& lp = passPtr[base + static_cast<size_t>(k)];
                        targets.passes->light[k].addBatch(x, y, Color3f(lp.x, lp.y, lp.z), cnt, false);
                    }
                    const size_t nGroups = std::min<size_t>(targets.passes->lightGroups.size(), 16u);
                    for (size_t g = 0; g < nGroups; ++g) {
                        const gpu::Vec4& lg = passPtr[base + 8u + g];
                        targets.passes->lightGroups[g].second.addBatch(x, y, Color3f(lg.x, lg.y, lg.z), cnt, false);
                    }
                    if (wantAovs) {
                        const gpu::Vec4& a1 = aovPtr[idx * 3 + 1];
                        const gpu::Vec4& a2 = aovPtr[idx * 3 + 2];
                        targets.passes->depth.addBatch(x, y, Color3f(a1.w), cnt, false);
                        targets.passes->position.addBatch(x, y, Color3f(a2.x, a2.y, a2.z), cnt, true);
                    }
                    const gpu::Vec4& oid = passPtr[base + 24u];
                    targets.passes->objectId.addBatch(x, y, Color3f(oid.x, oid.y, oid.z), cnt, false);
                    targets.passes->materialId.addBatch(x, y, idColor(f32ToU32(oid.w)) * static_cast<float>(cnt), cnt, false);

                    // Cryptomatte 4-girişli anti-aliased kapsama geri okuma
                    targets.passes->cryptoObject.addTotalSamples(x, y, cnt);
                    targets.passes->cryptoMaterial.addTotalSamples(x, y, cnt);
                    auto readCrypto = [&](size_t slot, CryptoFilm& cf) {
                        const gpu::Vec4& v0 = passPtr[slot];
                        const gpu::Vec4& v1 = passPtr[slot + 1u];
                        const float pairs[4][2] = {{v0.x, v0.y}, {v0.z, v0.w}, {v1.x, v1.y}, {v1.z, v1.w}};
                        for (int k = 0; k < 4; ++k) {
                            const uint32_t c = static_cast<uint32_t>(std::lround(std::max(0.0f, pairs[k][1])));
                            if (c > 0 && pairs[k][0] != 0.0f) cf.addSamples(x, y, pairs[k][0], c);
                        }
                    };
                    readCrypto(base + 25u, targets.passes->cryptoObject);
                    readCrypto(base + 27u, targets.passes->cryptoMaterial);
                }
            }
        }
    };
    // Satırlar bağımsızdır. Ortak havuz kullanılmaz: hibritte onu CPU render'ı doldurur ve GPU beklerdi.
    const int workers = static_cast<size_t>(w) * static_cast<size_t>(h) < 100000u
                            ? 1
                            : std::clamp(static_cast<int>(std::thread::hardware_concurrency()) / 2, 1, 8);
    std::vector<std::thread> threads;
    for (int t = 1; t < workers; ++t)
        threads.emplace_back(accumulateRows, static_cast<int>(static_cast<int64_t>(h) * t / workers),
                             static_cast<int>(static_cast<int64_t>(h) * (t + 1) / workers));
    accumulateRows(0, h / workers);
    for (std::thread& t : threads) t.join();

    res.completed = true;
    res.samplesTraced = static_cast<uint64_t>(w) * static_cast<uint64_t>(h) * static_cast<uint64_t>(count);
    return res;
}

} // namespace photon
