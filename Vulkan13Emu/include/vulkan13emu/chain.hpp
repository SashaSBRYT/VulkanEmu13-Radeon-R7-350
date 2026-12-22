#pragma once
// pNext chain utilities for vkCreateDevice.
#include "vulkan13emu/context.hpp"

#include <utility>
#include <vector>

namespace v13e {

// Temporarily unlinks structures from an application-owned pNext chain (the
// application's CreateInfo lives for the duration of the call) and restores the
// chain bit-exactly on destruction. Chains hanging off VkPhysicalDeviceFeatures2
// are edited as well.
class ChainEditor {
public:
    ChainEditor() = default;
    ChainEditor(const ChainEditor&) = delete;
    ChainEditor& operator=(const ChainEditor&) = delete;
    ~ChainEditor();

    // Returns the new head of the chain (may differ from `head`).
    const void* strip(const void* head, const std::vector<VkStructureType>& types);
    size_t removed() const { return removed_; }

private:
    std::vector<std::pair<void**, void*>> undo_; // (location, original value), restored in reverse
    size_t removed_ = 0;
};

// Reads what the application enabled (also inside VkPhysicalDeviceFeatures2).
void scan_enabled_features(const void* chain, DeviceCtx::Enabled& en);

} // namespace v13e
