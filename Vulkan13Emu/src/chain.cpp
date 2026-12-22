#include "vulkan13emu/chain.hpp"

#include <algorithm>

namespace v13e {

ChainEditor::~ChainEditor() {
    for (auto it = undo_.rbegin(); it != undo_.rend(); ++it) *it->first = it->second;
}

const void* ChainEditor::strip(const void* head, const std::vector<VkStructureType>& types) {
    auto* node = const_cast<VkBaseOutStructure*>(static_cast<const VkBaseOutStructure*>(head));
    VkBaseOutStructure* prev = nullptr;
    VkBaseOutStructure* new_head = node;
    while (node) {
        if (node->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2) {
            auto* f2 = reinterpret_cast<VkPhysicalDeviceFeatures2*>(node);
            const void* original = f2->pNext;
            const void* edited = strip(original, types);
            if (edited != original) {
                undo_.emplace_back(&f2->pNext, const_cast<void*>(original));
                f2->pNext = const_cast<void*>(edited);
            }
        }
        if (std::find(types.begin(), types.end(), node->sType) != types.end()) {
            VkBaseOutStructure* next = node->pNext;
            if (prev) {
                undo_.emplace_back(reinterpret_cast<void**>(&prev->pNext), static_cast<void*>(node));
                prev->pNext = next;
            } else {
                new_head = next;
            }
            ++removed_;
            node = next;
            continue;
        }
        prev = node;
        node = node->pNext;
    }
    return new_head;
}

void scan_enabled_features(const void* chain, DeviceCtx::Enabled& en) {
    for (auto* n = static_cast<const VkBaseInStructure*>(chain); n; n = n->pNext) {
        switch (n->sType) {
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2:
            scan_enabled_features(reinterpret_cast<const VkPhysicalDeviceFeatures2*>(n)->pNext, en);
            break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES: {
            auto* f = reinterpret_cast<const VkPhysicalDeviceVulkan11Features*>(n);
            en.multiview |= f->multiview == VK_TRUE;
            en.protected_memory |= f->protectedMemory == VK_TRUE;
            break;
        }
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES: {
            auto* f = reinterpret_cast<const VkPhysicalDeviceVulkan12Features*>(n);
            en.timeline_semaphore |= f->timelineSemaphore == VK_TRUE;
            en.separate_ds_layouts |= f->separateDepthStencilLayouts == VK_TRUE;
            break;
        }
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES:
            en.multiview |= reinterpret_cast<const VkPhysicalDeviceMultiviewFeatures*>(n)->multiview == VK_TRUE;
            break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROTECTED_MEMORY_FEATURES:
            en.protected_memory |= reinterpret_cast<const VkPhysicalDeviceProtectedMemoryFeatures*>(n)->protectedMemory == VK_TRUE;
            break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES:
            en.timeline_semaphore |= reinterpret_cast<const VkPhysicalDeviceTimelineSemaphoreFeatures*>(n)->timelineSemaphore == VK_TRUE;
            break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SEPARATE_DEPTH_STENCIL_LAYOUTS_FEATURES:
            en.separate_ds_layouts |= reinterpret_cast<const VkPhysicalDeviceSeparateDepthStencilLayoutsFeatures*>(n)->separateDepthStencilLayouts == VK_TRUE;
            break;
        default: break;
        }
    }
}

} // namespace v13e
