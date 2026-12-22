#pragma once
// Layer-side implementation of VK_EXT_private_data: a slot is a table of
// (objectType, objectHandle) -> uint64 owned by the layer. Fully software.
#include <vulkan/vulkan.h>

#include <map>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace v13e {

class PrivateDataStore {
public:
    VkPrivateDataSlot create_slot();
    // Returns false if the slot is unknown (invalid usage by the application).
    bool destroy_slot(VkPrivateDataSlot slot);
    bool set(VkObjectType type, uint64_t object, VkPrivateDataSlot slot, uint64_t value);
    // Unset data reads as 0, per the specification.
    bool get(VkObjectType type, uint64_t object, VkPrivateDataSlot slot, uint64_t* value) const;
    size_t slot_count() const;

private:
    mutable std::mutex m_;
    std::unordered_map<uint64_t, std::map<std::pair<int32_t, uint64_t>, uint64_t>> slots_;
    uint64_t next_ = 0x50524956'00000001ull; // "PRIV"-tagged opaque value
};

} // namespace v13e
