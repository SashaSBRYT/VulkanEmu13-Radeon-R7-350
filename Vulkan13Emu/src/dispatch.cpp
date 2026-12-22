#include "vulkan13emu/dispatch.hpp"

namespace v13e {

namespace {
template <class T>
T first_of(PFN_vkVoidFunction a, PFN_vkVoidFunction b) {
    return reinterpret_cast<T>(a ? a : b);
}
} // namespace

void InstanceDispatch::load(VkInstance instance, PFN_vkGetInstanceProcAddr gipa) {
    GetInstanceProcAddr = gipa;
    GetDeviceProcAddr = reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa(instance, "vkGetDeviceProcAddr"));
#define X(n) n = reinterpret_cast<PFN_vk##n>(gipa(instance, "vk" #n));
    V13E_INSTANCE_FUNCS(X)
#undef X
    GetPhysicalDeviceProperties2 = first_of<PFN_vkGetPhysicalDeviceProperties2>(
        gipa(instance, "vkGetPhysicalDeviceProperties2"), gipa(instance, "vkGetPhysicalDeviceProperties2KHR"));
    GetPhysicalDeviceFeatures2 = first_of<PFN_vkGetPhysicalDeviceFeatures2>(
        gipa(instance, "vkGetPhysicalDeviceFeatures2"), gipa(instance, "vkGetPhysicalDeviceFeatures2KHR"));
    GetPhysicalDeviceToolProperties = first_of<PFN_vkGetPhysicalDeviceToolProperties>(
        gipa(instance, "vkGetPhysicalDeviceToolProperties"), gipa(instance, "vkGetPhysicalDeviceToolPropertiesEXT"));
}

void DeviceDispatch::load(VkDevice device, PFN_vkGetDeviceProcAddr gdpa) {
#define X(n) n = reinterpret_cast<PFN_vk##n>(gdpa(device, "vk" #n));
    V13E_DEVICE_CORE_FUNCS(X)
#undef X
    GetDeviceProcAddr = gdpa;
    // Optional core 1.1/1.2 entry points; fall back to the KHR spelling.
    CreateDescriptorUpdateTemplate = first_of<PFN_vkCreateDescriptorUpdateTemplate>(
        gdpa(device, "vkCreateDescriptorUpdateTemplate"), gdpa(device, "vkCreateDescriptorUpdateTemplateKHR"));
    DestroyDescriptorUpdateTemplate = first_of<PFN_vkDestroyDescriptorUpdateTemplate>(
        gdpa(device, "vkDestroyDescriptorUpdateTemplate"), gdpa(device, "vkDestroyDescriptorUpdateTemplateKHR"));
    UpdateDescriptorSetWithTemplate = first_of<PFN_vkUpdateDescriptorSetWithTemplate>(
        gdpa(device, "vkUpdateDescriptorSetWithTemplate"), gdpa(device, "vkUpdateDescriptorSetWithTemplateKHR"));
    CreateRenderPass2 = first_of<PFN_vkCreateRenderPass2>(
        gdpa(device, "vkCreateRenderPass2"), gdpa(device, "vkCreateRenderPass2KHR"));
    CmdBeginRenderPass2 = first_of<PFN_vkCmdBeginRenderPass2>(
        gdpa(device, "vkCmdBeginRenderPass2"), gdpa(device, "vkCmdBeginRenderPass2KHR"));
    CmdEndRenderPass2 = first_of<PFN_vkCmdEndRenderPass2>(
        gdpa(device, "vkCmdEndRenderPass2"), gdpa(device, "vkCmdEndRenderPass2KHR"));

    CreateSwapchainKHR = reinterpret_cast<PFN_vkCreateSwapchainKHR>(gdpa(device, "vkCreateSwapchainKHR"));
    DestroySwapchainKHR = reinterpret_cast<PFN_vkDestroySwapchainKHR>(gdpa(device, "vkDestroySwapchainKHR"));
    GetSwapchainImagesKHR = reinterpret_cast<PFN_vkGetSwapchainImagesKHR>(gdpa(device, "vkGetSwapchainImagesKHR"));

    // Native extension entry points: only their KHR spelling is queried here.
    // (A driver exposing the core 1.3 spelling also exposes the KHR alias when
    // the extension is advertised; detection decides whether they are used.)
#define KHR(field, name) field = reinterpret_cast<decltype(field)>(gdpa(device, name))
    KHR(CmdPipelineBarrier2, "vkCmdPipelineBarrier2KHR");
    KHR(CmdSetEvent2, "vkCmdSetEvent2KHR");
    KHR(CmdResetEvent2, "vkCmdResetEvent2KHR");
    KHR(CmdWaitEvents2, "vkCmdWaitEvents2KHR");
    KHR(CmdWriteTimestamp2, "vkCmdWriteTimestamp2KHR");
    KHR(QueueSubmit2, "vkQueueSubmit2KHR");
    KHR(CmdBeginRendering, "vkCmdBeginRenderingKHR");
    KHR(CmdEndRendering, "vkCmdEndRenderingKHR");
    KHR(CmdPushDescriptorSet, "vkCmdPushDescriptorSetKHR");
    KHR(CmdPushDescriptorSetWithTemplate, "vkCmdPushDescriptorSetWithTemplateKHR");
#undef KHR
}

} // namespace v13e
