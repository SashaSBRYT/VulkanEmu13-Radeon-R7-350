// The only exported symbols of the layer DLL/SO (loader <-> layer interface).
#include "vulkan13emu/layer_internal.hpp"
#include "vulkan13emu/log.hpp"
#include "vulkan13emu/vk_layer_compat.hpp"

#if defined(_WIN32)
#define V13E_EXPORT __declspec(dllexport)
#else
#define V13E_EXPORT __attribute__((visibility("default")))
#endif

extern "C" {

V13E_EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance, const char*);
V13E_EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char*);

#if defined(_WIN32)
VKAPI_ATTR VkResult VKAPI_CALL
#else
V13E_EXPORT VKAPI_ATTR VkResult VKAPI_CALL
#endif
vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface* p) {
    if (!p || p->sType != LAYER_NEGOTIATE_INTERFACE_STRUCT) return VK_ERROR_INITIALIZATION_FAILED;
    if (p->loaderLayerInterfaceVersion > CURRENT_LOADER_LAYER_INTERFACE_VERSION)
        p->loaderLayerInterfaceVersion = CURRENT_LOADER_LAYER_INTERFACE_VERSION;
    if (p->loaderLayerInterfaceVersion >= 2) {
        p->pfnGetInstanceProcAddr = &vkGetInstanceProcAddr;
        p->pfnGetDeviceProcAddr = &vkGetDeviceProcAddr;
        p->pfnGetPhysicalDeviceProcAddr = nullptr; // not needed: no physical-device-level extension commands
    }
    V13E_INFO("loader negotiated layer interface version %u", p->loaderLayerInterfaceVersion);
    return VK_SUCCESS;
}

V13E_EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance i, const char* n) {
    return v13e::layer::GetInstanceProcAddrImpl(i, n);
}

V13E_EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice d, const char* n) {
    return v13e::layer::GetDeviceProcAddrImpl(d, n);
}

} // extern "C"
