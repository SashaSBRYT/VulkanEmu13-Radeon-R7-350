#include "vulkan13emu/chain.hpp"
#include "vulkan13emu/hooks.hpp"
#include "vulkan13emu/layer_internal.hpp"
#include "vulkan13emu/log.hpp"
#include "vulkan13emu/vk_layer_compat.hpp"
#include "vulkan13emu/vk_util.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <sstream>

namespace v13e::layer {

namespace {

// Copies `src` into a caller-provided array with the standard Vulkan two-call semantics.
template <class T>
VkResult copy_out(const std::vector<T>& src, uint32_t* count, T* dst) {
    if (!dst) { *count = static_cast<uint32_t>(src.size()); return VK_SUCCESS; }
    const uint32_t n = std::min<uint32_t>(*count, static_cast<uint32_t>(src.size()));
    std::copy_n(src.begin(), n, dst);
    *count = n;
    return n < src.size() ? VK_INCOMPLETE : VK_SUCCESS;
}

PhysDevCtx* pdev_of(VkPhysicalDevice pd) { return Registry::get().physdev(pd); }

bool name_eq(const char* a, const char* b) { return std::strcmp(a, b) == 0; }

} // namespace

// ----------------------------------------------------------------------------
// Instance
// ----------------------------------------------------------------------------
VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo* ci, const VkAllocationCallbacks* a, VkInstance* out) {
    auto* link = find_layer_create_info<VkLayerInstanceCreateInfo>(ci->pNext, VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO);
    if (!link || !link->u.pLayerInfo) {
        V13E_ERROR("vkCreateInstance: loader did not provide a layer link (is the layer loaded by the Vulkan loader?)");
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    PFN_vkGetInstanceProcAddr gipa = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    auto next_create = reinterpret_cast<PFN_vkCreateInstance>(gipa(VK_NULL_HANDLE, "vkCreateInstance"));
    if (!next_create) return VK_ERROR_INITIALIZATION_FAILED;
    link->u.pLayerInfo = link->u.pLayerInfo->pNext; // advance the chain for the next layer

    VkResult r = next_create(ci, a, out);
    if (r != VK_SUCCESS) return r;

    auto ctx = std::make_unique<InstanceCtx>();
    ctx->instance = *out;
    ctx->d.load(*out, gipa);
    Registry::get().add_instance(dispatch_key(*out), std::move(ctx));
    V13E_INFO("instance created (layer %s v%u)", kLayerName, kImplementationVersion);
    return VK_SUCCESS;
}

void VKAPI_CALL DestroyInstance(VkInstance instance, const VkAllocationCallbacks* a) {
    void* key = dispatch_key(instance);
    InstanceCtx* ctx = Registry::get().instance_by_key(key);
    if (!ctx) return;
    PFN_vkDestroyInstance next = ctx->d.DestroyInstance;
    next(instance, a);
    Registry::get().remove_instance(key);
}

// ----------------------------------------------------------------------------
// Device
// ----------------------------------------------------------------------------
VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice pd, const VkDeviceCreateInfo* ci,
                                 const VkAllocationCallbacks* a, VkDevice* out) {
    PhysDevCtx* pdev = pdev_of(pd);
    if (!pdev) return VK_ERROR_INITIALIZATION_FAILED;
    auto* link = find_layer_create_info<VkLayerDeviceCreateInfo>(ci->pNext, VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO);
    if (!link || !link->u.pLayerInfo) return VK_ERROR_INITIALIZATION_FAILED;
    PFN_vkGetDeviceProcAddr gdpa = link->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;

    // Which emulated extensions did the application ask for?
    std::array<bool, kFeatureCount> active{};
    std::vector<const char*> names;
    for (uint32_t i = 0; i < ci->enabledExtensionCount; ++i) {
        const char* n = ci->ppEnabledExtensionNames[i];
        bool emulated = false;
        for (const auto& fi : feature_table())
            if (name_eq(n, fi.extension) && pdev->caps.decision(fi.feature).mode == Mode::emulated) {
                active[static_cast<size_t>(fi.feature)] = true;
                emulated = true;
            }
        if (!emulated) names.push_back(n); // the driver never sees names it does not implement
    }
    auto on = [&](Feature f) { return active[static_cast<size_t>(f)]; };

    DeviceCtx::Enabled en;
    scan_enabled_features(ci->pNext, en);

    std::vector<VkStructureType> strip;
    if (on(Feature::sync2)) strip.push_back(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES);
    if (on(Feature::dynamic_rendering)) strip.push_back(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES);
    if (on(Feature::private_data)) {
        strip.push_back(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRIVATE_DATA_FEATURES);
        strip.push_back(VK_STRUCTURE_TYPE_DEVICE_PRIVATE_DATA_CREATE_INFO);
    }

    ChainEditor editor;
    VkDeviceCreateInfo copy = *ci;
    copy.pNext = editor.strip(ci->pNext, strip);
    copy.enabledExtensionCount = static_cast<uint32_t>(names.size());
    copy.ppEnabledExtensionNames = names.empty() ? nullptr : names.data();

    VkResult r = pdev->inst->d.CreateDevice(pd, &copy, a, out);
    if (r != VK_SUCCESS) return r;

    auto ctx = std::make_unique<DeviceCtx>();
    ctx->device = *out;
    ctx->pdev = pdev;
    ctx->active = active;
    ctx->en = en;
    ctx->d.load(*out, gdpa);

    // Prerequisites for what we promised. Failing here is better than crashing later.
    const auto& d = ctx->d;
    bool ok = true;
    if (on(Feature::dynamic_rendering))
        ok &= d.CreateRenderPass2 && d.CreateFramebuffer && d.CmdBeginRenderPass && d.CmdEndRenderPass &&
              d.CreateGraphicsPipelines && d.DestroyRenderPass && d.DestroyFramebuffer;
    if (on(Feature::push_descriptor))
        ok &= d.CreateDescriptorPool && d.AllocateDescriptorSets && d.UpdateDescriptorSets && d.CmdBindDescriptorSets;
    if (on(Feature::sync2))
        ok &= d.CmdPipelineBarrier && d.CmdSetEvent && d.CmdResetEvent && d.CmdWaitEvents && d.CmdWriteTimestamp && d.QueueSubmit;
    if (!ok) {
        V13E_ERROR("driver lacks entry points required by an emulated extension; device creation failed");
        auto destroy = d.DestroyDevice;
        if (destroy) destroy(*out, a);
        *out = VK_NULL_HANDLE;
        return VK_ERROR_INITIALIZATION_FAILED;
    }

    for (const auto& fi : feature_table())
        if (on(fi.feature)) V13E_INFO("device: %s is emulated by the layer", fi.extension);
    Registry::get().add_device(dispatch_key(*out), std::move(ctx));
    return VK_SUCCESS;
}

void VKAPI_CALL DestroyDevice(VkDevice device, const VkAllocationCallbacks* a) {
    void* key = dispatch_key(device);
    DeviceCtx* dev = Registry::get().device_by_key(key);
    if (!dev) return;
    // The device is still alive here: release everything the layer created on it.
    for (auto& rec : dev->cbs.drain()) release_push_state(*dev, rec->push, true);
    dev->rp_cache.destroy_all(device, dev->d);
    PFN_vkDestroyDevice next = dev->d.DestroyDevice;
    next(device, a);
    Registry::get().remove_device(key);
}

// ----------------------------------------------------------------------------
// Capability reporting
// ----------------------------------------------------------------------------
VkResult VKAPI_CALL EnumerateDeviceExtensionProperties(VkPhysicalDevice pd, const char* layer_name,
                                                       uint32_t* count, VkExtensionProperties* props) {
    PhysDevCtx* pdev = pdev_of(pd);
    if (!pdev) return VK_ERROR_INITIALIZATION_FAILED;
    const bool ours = layer_name && name_eq(layer_name, kLayerName);
    if (layer_name && !ours) return pdev->inst->d.EnumerateDeviceExtensionProperties(pd, layer_name, count, props);

    std::vector<VkExtensionProperties> list;
    if (!ours) {
        uint32_t n = 0;
        if (VkResult r = pdev->inst->d.EnumerateDeviceExtensionProperties(pd, nullptr, &n, nullptr); r != VK_SUCCESS) return r;
        list.resize(n);
        VkResult r = pdev->inst->d.EnumerateDeviceExtensionProperties(pd, nullptr, &n, list.data());
        if (r != VK_SUCCESS && r != VK_INCOMPLETE) return r;
        list.resize(n);
    }
    for (const auto& fi : feature_table()) {
        if (pdev->caps.decision(fi.feature).mode != Mode::emulated) continue;
        auto has = std::any_of(list.begin(), list.end(), [&](auto& e) { return name_eq(e.extensionName, fi.extension); });
        if (has) continue;
        VkExtensionProperties p{};
        std::snprintf(p.extensionName, sizeof p.extensionName, "%s", fi.extension);
        p.specVersion = fi.spec_version;
        list.push_back(p);
    }
    return copy_out(list, count, props);
}

void VKAPI_CALL GetPhysicalDeviceFeatures2(VkPhysicalDevice pd, VkPhysicalDeviceFeatures2* f2) {
    PhysDevCtx* pdev = pdev_of(pd);
    if (!pdev || !pdev->inst->d.GetPhysicalDeviceFeatures2) return;
    pdev->inst->d.GetPhysicalDeviceFeatures2(pd, f2);
    const auto& caps = pdev->caps;
    for (auto* n = static_cast<VkBaseOutStructure*>(f2->pNext); n; n = n->pNext) {
        switch (n->sType) {
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES:
            if (caps.decision(Feature::sync2).mode == Mode::emulated)
                reinterpret_cast<VkPhysicalDeviceSynchronization2Features*>(n)->synchronization2 = VK_TRUE;
            break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES:
            if (caps.decision(Feature::dynamic_rendering).mode == Mode::emulated)
                reinterpret_cast<VkPhysicalDeviceDynamicRenderingFeatures*>(n)->dynamicRendering = VK_TRUE;
            break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRIVATE_DATA_FEATURES:
            if (caps.decision(Feature::private_data).mode == Mode::emulated)
                reinterpret_cast<VkPhysicalDevicePrivateDataFeatures*>(n)->privateData = VK_TRUE;
            break;
        default: break;
        }
    }
}

void VKAPI_CALL GetPhysicalDeviceProperties2(VkPhysicalDevice pd, VkPhysicalDeviceProperties2* p2) {
    PhysDevCtx* pdev = pdev_of(pd);
    if (!pdev || !pdev->inst->d.GetPhysicalDeviceProperties2) return;
    pdev->inst->d.GetPhysicalDeviceProperties2(pd, p2);
    if (pdev->caps.decision(Feature::push_descriptor).mode != Mode::emulated) return;
    for (auto* n = static_cast<VkBaseOutStructure*>(p2->pNext); n; n = n->pNext)
        if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PUSH_DESCRIPTOR_PROPERTIES_KHR)
            reinterpret_cast<VkPhysicalDevicePushDescriptorPropertiesKHR*>(n)->maxPushDescriptors = 32;
}

VkResult VKAPI_CALL GetPhysicalDeviceToolProperties(VkPhysicalDevice pd, uint32_t* count, VkPhysicalDeviceToolProperties* props) {
    PhysDevCtx* pdev = pdev_of(pd);
    if (!pdev) return VK_ERROR_INITIALIZATION_FAILED;
    if (pdev->caps.decision(Feature::tooling_info).mode != Mode::emulated) {
        if (!pdev->inst->d.GetPhysicalDeviceToolProperties) { *count = 0; return VK_SUCCESS; }
        return pdev->inst->d.GetPhysicalDeviceToolProperties(pd, count, props);
    }
    // The driver has no tooling extension, so it reports no tools of its own.
    VkPhysicalDeviceToolProperties me = vk_struct<VkPhysicalDeviceToolProperties>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TOOL_PROPERTIES);
    std::snprintf(me.name, sizeof me.name, "Vulkan13Emu");
    std::snprintf(me.version, sizeof me.version, "0.%u.0", kImplementationVersion);
    me.purposes = VK_TOOL_PURPOSE_MODIFYING_FEATURES_BIT;
    std::snprintf(me.description, sizeof me.description, "%s", kLayerDescription);
    std::snprintf(me.layer, sizeof me.layer, "%s", kLayerName);
    return copy_out(std::vector<VkPhysicalDeviceToolProperties>{me}, count, props);
}

std::string describe_capabilities(const Capabilities& c) {
    std::ostringstream o;
    o << "driver API " << VK_API_VERSION_MAJOR(c.driver_api) << '.' << VK_API_VERSION_MINOR(c.driver_api) << '.'
      << VK_API_VERSION_PATCH(c.driver_api) << ", " << c.driver_exts.size() << " device extensions\n";
    o << "  timelineSemaphore=" << c.timeline_semaphore << " separateDepthStencilLayouts=" << c.separate_ds_layouts
      << " multiview=" << c.multiview << " protectedMemory=" << c.protected_memory << '\n';
    for (const auto& fi : feature_table())
        o << "  " << fi.extension << ": " << to_string(c.decision(fi.feature).mode) << " - "
          << c.decision(fi.feature).reason << '\n';
    return o.str();
}

} // namespace v13e::layer
