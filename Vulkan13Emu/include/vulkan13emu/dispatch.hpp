#pragma once
// Dispatch tables: pointers to the *next* layer / driver. Everything the layer
// calls downstream goes through these; nothing calls the loader trampolines.
#include <vulkan/vulkan.h>

namespace v13e {

// Functions that must exist on any Vulkan 1.0+ implementation.
#define V13E_INSTANCE_FUNCS(X)              \
    X(DestroyInstance)                      \
    X(GetPhysicalDeviceProperties)          \
    X(EnumerateDeviceExtensionProperties)   \
    X(CreateDevice)

#define V13E_DEVICE_CORE_FUNCS(X)           \
    X(GetDeviceProcAddr)                    \
    X(DestroyDevice)                        \
    X(QueueSubmit)                          \
    X(CreateImage)  X(DestroyImage)         \
    X(CreateImageView) X(DestroyImageView)  \
    X(CreateBuffer) X(DestroyBuffer)        \
    X(GetBufferMemoryRequirements)          \
    X(GetImageMemoryRequirements)           \
    X(GetImageSparseMemoryRequirements)     \
    X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) \
    X(CreatePipelineLayout) X(DestroyPipelineLayout)           \
    X(CreateDescriptorPool) X(DestroyDescriptorPool) X(ResetDescriptorPool) \
    X(AllocateDescriptorSets) X(UpdateDescriptorSets)          \
    X(CmdBindDescriptorSets)                \
    X(AllocateCommandBuffers) X(FreeCommandBuffers)            \
    X(ResetCommandBuffer) X(ResetCommandPool) X(DestroyCommandPool) \
    X(BeginCommandBuffer) X(EndCommandBuffer)                  \
    X(CreateRenderPass) X(DestroyRenderPass)                   \
    X(CreateFramebuffer) X(DestroyFramebuffer)                 \
    X(CmdBeginRenderPass) X(CmdEndRenderPass) X(CmdExecuteCommands) \
    X(CreateGraphicsPipelines)              \
    X(CmdPipelineBarrier) X(CmdSetEvent) X(CmdResetEvent) X(CmdWaitEvents) \
    X(CmdWriteTimestamp)                    \
    X(CmdCopyBuffer) X(CmdCopyImage) X(CmdBlitImage)           \
    X(CmdCopyBufferToImage) X(CmdCopyImageToBuffer) X(CmdResolveImage)

// Vulkan 1.1/1.2 core entry points the translators rely on. Absent => the
// corresponding emulation is disabled (see capability detection).
#define V13E_DEVICE_OPTIONAL_FUNCS(X)       \
    X(CreateDescriptorUpdateTemplate) X(DestroyDescriptorUpdateTemplate) \
    X(UpdateDescriptorSetWithTemplate)      \
    X(CreateRenderPass2) X(CmdBeginRenderPass2) X(CmdEndRenderPass2)

struct InstanceDispatch {
    PFN_vkGetInstanceProcAddr GetInstanceProcAddr = nullptr;
    PFN_vkGetDeviceProcAddr GetDeviceProcAddr = nullptr;
    PFN_vkGetPhysicalDeviceProperties2 GetPhysicalDeviceProperties2 = nullptr; // core or KHR
    PFN_vkGetPhysicalDeviceFeatures2 GetPhysicalDeviceFeatures2 = nullptr;     // core or KHR
    PFN_vkGetPhysicalDeviceToolProperties GetPhysicalDeviceToolProperties = nullptr; // core or EXT
#define X(n) PFN_vk##n n = nullptr;
    V13E_INSTANCE_FUNCS(X)
#undef X
    void load(VkInstance instance, PFN_vkGetInstanceProcAddr gipa);
};

struct DeviceDispatch {
#define X(n) PFN_vk##n n = nullptr;
    V13E_DEVICE_CORE_FUNCS(X)
    V13E_DEVICE_OPTIONAL_FUNCS(X)
#undef X
    // Aliased entry points (core 1.1/1.2 name, else KHR name).
    PFN_vkCreateSwapchainKHR CreateSwapchainKHR = nullptr;
    PFN_vkDestroySwapchainKHR DestroySwapchainKHR = nullptr;
    PFN_vkGetSwapchainImagesKHR GetSwapchainImagesKHR = nullptr;

    // Native implementations (null when the driver lacks the extension).
    PFN_vkCmdPipelineBarrier2KHR CmdPipelineBarrier2 = nullptr;
    PFN_vkCmdSetEvent2KHR CmdSetEvent2 = nullptr;
    PFN_vkCmdResetEvent2KHR CmdResetEvent2 = nullptr;
    PFN_vkCmdWaitEvents2KHR CmdWaitEvents2 = nullptr;
    PFN_vkCmdWriteTimestamp2KHR CmdWriteTimestamp2 = nullptr;
    PFN_vkQueueSubmit2KHR QueueSubmit2 = nullptr;
    PFN_vkCmdBeginRenderingKHR CmdBeginRendering = nullptr;
    PFN_vkCmdEndRenderingKHR CmdEndRendering = nullptr;
    PFN_vkCmdPushDescriptorSetKHR CmdPushDescriptorSet = nullptr;
    PFN_vkCmdPushDescriptorSetWithTemplateKHR CmdPushDescriptorSetWithTemplate = nullptr;

    void load(VkDevice device, PFN_vkGetDeviceProcAddr gdpa);
};

} // namespace v13e
