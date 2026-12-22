// vkGetInstanceProcAddr / vkGetDeviceProcAddr dispatch tables.
//
// A hook is returned only when it is needed for *this* device: if the driver
// implements an extension natively, or the application did not enable it, the
// call goes straight to the driver with zero layer overhead.
#include "vulkan13emu/hooks.hpp"
#include "vulkan13emu/layer_internal.hpp"

#include <cstring>
#include <string_view>
#include <unordered_map>

namespace v13e::layer {

namespace {

using Pred = bool (*)(const DeviceCtx&);

bool p_sync2(const DeviceCtx& d) { return d.is_active(Feature::sync2); }
bool p_dr(const DeviceCtx& d) { return d.is_active(Feature::dynamic_rendering); }
bool p_push(const DeviceCtx& d) { return d.is_active(Feature::push_descriptor); }
bool p_copy2(const DeviceCtx& d) { return d.is_active(Feature::copy_commands2); }
bool p_priv(const DeviceCtx& d) { return d.is_active(Feature::private_data); }
bool p_track(const DeviceCtx& d) { return d.needs_tracking(); }
bool p_always(const DeviceCtx&) { return true; }

struct DevHook {
    const char* name;
    PFN_vkVoidFunction fn;
    Pred pred;
    bool needs_driver; // only hook when the driver exposes the function (extension entry points the app may not have enabled)
};

#define FN(f) reinterpret_cast<PFN_vkVoidFunction>(&hooks::f)

const DevHook kDeviceHooks[] = {
    // synchronization2
    {"vkCmdPipelineBarrier2KHR", FN(CmdPipelineBarrier2), p_sync2, false},
    {"vkCmdSetEvent2KHR", FN(CmdSetEvent2), p_sync2, false},
    {"vkCmdResetEvent2KHR", FN(CmdResetEvent2), p_sync2, false},
    {"vkCmdWaitEvents2KHR", FN(CmdWaitEvents2), p_sync2, false},
    {"vkCmdWriteTimestamp2KHR", FN(CmdWriteTimestamp2), p_sync2, false},
    {"vkQueueSubmit2KHR", FN(QueueSubmit2), p_sync2, false},
    // dynamic rendering
    {"vkCmdBeginRenderingKHR", FN(CmdBeginRendering), p_dr, false},
    {"vkCmdEndRenderingKHR", FN(CmdEndRendering), p_dr, false},
    {"vkCreateGraphicsPipelines", FN(CreateGraphicsPipelines), p_dr, false},
    // push descriptor
    {"vkCmdPushDescriptorSetKHR", FN(CmdPushDescriptorSet), p_push, false},
    {"vkCmdPushDescriptorSetWithTemplateKHR", FN(CmdPushDescriptorSetWithTemplate), p_push, false},
    {"vkCreateDescriptorSetLayout", FN(CreateDescriptorSetLayout), p_push, false},
    {"vkDestroyDescriptorSetLayout", FN(DestroyDescriptorSetLayout), p_push, false},
    {"vkCreatePipelineLayout", FN(CreatePipelineLayout), p_push, false},
    {"vkDestroyPipelineLayout", FN(DestroyPipelineLayout), p_push, false},
    {"vkCreateDescriptorUpdateTemplate", FN(CreateDescriptorUpdateTemplate), p_push, false},
    {"vkCreateDescriptorUpdateTemplateKHR", FN(CreateDescriptorUpdateTemplate), p_push, false},
    {"vkDestroyDescriptorUpdateTemplate", FN(DestroyDescriptorUpdateTemplate), p_push, false},
    {"vkDestroyDescriptorUpdateTemplateKHR", FN(DestroyDescriptorUpdateTemplate), p_push, false},
    {"vkUpdateDescriptorSetWithTemplate", FN(UpdateDescriptorSetWithTemplate), p_push, false},
    {"vkUpdateDescriptorSetWithTemplateKHR", FN(UpdateDescriptorSetWithTemplate), p_push, false},
    // copy_commands2
    {"vkCmdCopyBuffer2KHR", FN(CmdCopyBuffer2), p_copy2, false},
    {"vkCmdCopyImage2KHR", FN(CmdCopyImage2), p_copy2, false},
    {"vkCmdCopyBufferToImage2KHR", FN(CmdCopyBufferToImage2), p_copy2, false},
    {"vkCmdCopyImageToBuffer2KHR", FN(CmdCopyImageToBuffer2), p_copy2, false},
    {"vkCmdBlitImage2KHR", FN(CmdBlitImage2), p_copy2, false},
    {"vkCmdResolveImage2KHR", FN(CmdResolveImage2), p_copy2, false},
    // private data
    {"vkCreatePrivateDataSlotEXT", FN(CreatePrivateDataSlot), p_priv, false},
    {"vkDestroyPrivateDataSlotEXT", FN(DestroyPrivateDataSlot), p_priv, false},
    {"vkSetPrivateDataEXT", FN(SetPrivateData), p_priv, false},
    {"vkGetPrivateDataEXT", FN(GetPrivateData), p_priv, false},
    // bookkeeping
    {"vkCreateImage", FN(CreateImage), p_track, false},
    {"vkDestroyImage", FN(DestroyImage), p_track, false},
    {"vkCreateImageView", FN(CreateImageView), p_track, false},
    {"vkDestroyImageView", FN(DestroyImageView), p_track, false},
    {"vkCreateSwapchainKHR", FN(CreateSwapchainKHR), p_track, true},
    {"vkDestroySwapchainKHR", FN(DestroySwapchainKHR), p_track, true},
    {"vkGetSwapchainImagesKHR", FN(GetSwapchainImagesKHR), p_track, true},
    {"vkAllocateCommandBuffers", FN(AllocateCommandBuffers), p_track, false},
    {"vkFreeCommandBuffers", FN(FreeCommandBuffers), p_track, false},
    {"vkResetCommandBuffer", FN(ResetCommandBuffer), p_track, false},
    {"vkResetCommandPool", FN(ResetCommandPool), p_track, false},
    {"vkDestroyCommandPool", FN(DestroyCommandPool), p_track, false},
    {"vkBeginCommandBuffer", FN(BeginCommandBuffer), p_track, false},
    {"vkEndCommandBuffer", FN(EndCommandBuffer), p_track, false},
    // always
    {"vkGetDeviceProcAddr", reinterpret_cast<PFN_vkVoidFunction>(&GetDeviceProcAddrImpl), p_always, false},
    {"vkDestroyDevice", reinterpret_cast<PFN_vkVoidFunction>(&DestroyDevice), p_always, false},
};

const std::unordered_map<std::string_view, const DevHook*>& device_table() {
    static const auto t = [] {
        std::unordered_map<std::string_view, const DevHook*> m;
        for (const auto& h : kDeviceHooks) m.emplace(h.name, &h);
        return m;
    }();
    return t;
}

struct InstHook {
    const char* name;
    PFN_vkVoidFunction fn;
    bool needs_driver; // hook only if the next layer/driver exposes it
};

#define IFN(f) reinterpret_cast<PFN_vkVoidFunction>(&f)

const InstHook kInstanceHooks[] = {
    {"vkGetInstanceProcAddr", IFN(GetInstanceProcAddrImpl), false},
    {"vkCreateInstance", IFN(CreateInstance), false},
    {"vkDestroyInstance", IFN(DestroyInstance), false},
    {"vkCreateDevice", IFN(CreateDevice), false},
    {"vkGetDeviceProcAddr", IFN(GetDeviceProcAddrImpl), false},
    {"vkEnumerateDeviceExtensionProperties", IFN(EnumerateDeviceExtensionProperties), false},
    {"vkGetPhysicalDeviceFeatures2", IFN(GetPhysicalDeviceFeatures2), true},
    {"vkGetPhysicalDeviceFeatures2KHR", IFN(GetPhysicalDeviceFeatures2), true},
    {"vkGetPhysicalDeviceProperties2", IFN(GetPhysicalDeviceProperties2), true},
    {"vkGetPhysicalDeviceProperties2KHR", IFN(GetPhysicalDeviceProperties2), true},
    {"vkGetPhysicalDeviceToolProperties", IFN(GetPhysicalDeviceToolProperties), false},
    {"vkGetPhysicalDeviceToolPropertiesEXT", IFN(GetPhysicalDeviceToolProperties), false},
};

} // namespace

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetInstanceProcAddrImpl(VkInstance instance, const char* name) {
    if (!name) return nullptr;
    // These two must resolve whatever `instance` is: the loader asks for vkCreateInstance with its own
    // instance handle, which the layer has not seen yet. The loader handles the vkEnumerate* chain.
    if (!std::strcmp(name, "vkCreateInstance")) return IFN(CreateInstance);
    if (!std::strcmp(name, "vkGetInstanceProcAddr")) return IFN(GetInstanceProcAddrImpl);
    if (!instance) return nullptr;
    InstanceCtx* ctx = Registry::get().instance_by_key(dispatch_key(instance));
    if (!ctx) return nullptr;
    for (const auto& h : kInstanceHooks)
        if (!std::strcmp(h.name, name)) {
            if (h.needs_driver && !ctx->d.GetInstanceProcAddr(instance, name)) return nullptr;
            return h.fn;
        }
    return ctx->d.GetInstanceProcAddr(instance, name);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddrImpl(VkDevice device, const char* name) {
    if (!name || !device) return nullptr;
    DeviceCtx* dev = Registry::get().device_by_key(dispatch_key(device));
    if (!dev) return nullptr;
    auto it = device_table().find(name);
    if (it != device_table().end()) {
        const DevHook& h = *it->second;
        if (h.pred(*dev)) {
            if (!h.needs_driver || dev->d.GetDeviceProcAddr(device, name)) return h.fn;
            return nullptr;
        }
    }
    return dev->d.GetDeviceProcAddr(device, name);
}

} // namespace v13e::layer
