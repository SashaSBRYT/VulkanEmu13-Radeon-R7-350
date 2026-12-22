#pragma once
// Layer entry points that are not tied to a single feature. Exported C symbols
// (loader negotiation) live in layer_exports.cpp so that tests can link this
// library without exporting anything.
#include "vulkan13emu/context.hpp"

namespace v13e::layer {

inline constexpr const char* kLayerName = "VK_LAYER_V13E_compat";
inline constexpr const char* kLayerDescription =
    "Vulkan13Emu: honest Vulkan 1.3 feature compatibility layer (translates, never fakes)";
inline constexpr uint32_t kImplementationVersion = 2;

VKAPI_ATTR VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo*, const VkAllocationCallbacks*, VkInstance*);
VKAPI_ATTR void VKAPI_CALL DestroyInstance(VkInstance, const VkAllocationCallbacks*);
VKAPI_ATTR VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice, const VkDeviceCreateInfo*, const VkAllocationCallbacks*, VkDevice*);
VKAPI_ATTR void VKAPI_CALL DestroyDevice(VkDevice, const VkAllocationCallbacks*);
VKAPI_ATTR VkResult VKAPI_CALL EnumerateDeviceExtensionProperties(VkPhysicalDevice, const char*, uint32_t*, VkExtensionProperties*);
VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceFeatures2(VkPhysicalDevice, VkPhysicalDeviceFeatures2*);
VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceProperties2(VkPhysicalDevice, VkPhysicalDeviceProperties2*);
VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceToolProperties(VkPhysicalDevice, uint32_t*, VkPhysicalDeviceToolProperties*);

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetInstanceProcAddrImpl(VkInstance, const char*);
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddrImpl(VkDevice, const char*);

// Human readable support report for the physical device (also used by tools/v13e_info).
std::string describe_capabilities(const Capabilities& caps);

} // namespace v13e::layer
