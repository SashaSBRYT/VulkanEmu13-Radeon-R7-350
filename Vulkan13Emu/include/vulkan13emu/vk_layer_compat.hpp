#pragma once
// Thin wrapper around <vulkan/vk_layer.h> (loader/layer interface structures).
#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

namespace v13e {

// Finds the loader's VkLayer{Instance,Device}CreateInfo carrying VK_LAYER_LINK_INFO.
template <class T>
inline T* find_layer_create_info(const void* chain, VkStructureType type) {
    for (auto* n = static_cast<const VkBaseInStructure*>(chain); n; n = n->pNext) {
        if (n->sType == type) {
            auto* ci = const_cast<T*>(reinterpret_cast<const T*>(n));
            if (ci->function == VK_LAYER_LINK_INFO) return ci;
        }
    }
    return nullptr;
}

} // namespace v13e
