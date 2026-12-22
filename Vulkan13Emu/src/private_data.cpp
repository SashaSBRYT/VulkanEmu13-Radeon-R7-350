#include "vulkan13emu/private_data.hpp"

#include "vulkan13emu/vk_util.hpp"

namespace v13e {
namespace {
uint64_t to_u(VkPrivateDataSlot s) { return handle_to_u64(s); }
VkPrivateDataSlot from_u(uint64_t v) { return u64_to_handle<VkPrivateDataSlot>(v); }
} // namespace

VkPrivateDataSlot PrivateDataStore::create_slot() {
    std::lock_guard<std::mutex> lk(m_);
    uint64_t id = next_++;
    slots_[id];
    return from_u(id);
}

bool PrivateDataStore::destroy_slot(VkPrivateDataSlot slot) {
    std::lock_guard<std::mutex> lk(m_);
    return slots_.erase(to_u(slot)) != 0;
}

bool PrivateDataStore::set(VkObjectType type, uint64_t object, VkPrivateDataSlot slot, uint64_t value) {
    std::lock_guard<std::mutex> lk(m_);
    auto it = slots_.find(to_u(slot));
    if (it == slots_.end()) return false;
    it->second[{static_cast<int32_t>(type), object}] = value;
    return true;
}

bool PrivateDataStore::get(VkObjectType type, uint64_t object, VkPrivateDataSlot slot, uint64_t* value) const {
    std::lock_guard<std::mutex> lk(m_);
    auto it = slots_.find(to_u(slot));
    if (it == slots_.end()) return false;
    auto v = it->second.find({static_cast<int32_t>(type), object});
    *value = v == it->second.end() ? 0 : v->second;
    return true;
}

size_t PrivateDataStore::slot_count() const {
    std::lock_guard<std::mutex> lk(m_);
    return slots_.size();
}

} // namespace v13e
