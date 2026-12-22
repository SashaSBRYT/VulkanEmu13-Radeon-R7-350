#pragma once
#include <vulkan/vulkan.h>

#include <cstdint>
#include <type_traits>

namespace v13e {

// Zero-initialised Vulkan structure with sType set.
template <class T>
inline T vk_struct(VkStructureType type) {
    T s{};
    s.sType = type;
    return s;
}

// Walks a pNext chain looking for `type`; returns nullptr if absent.
template <class T>
inline const T* find_in_chain(const void* head, VkStructureType type) {
    for (auto* p = static_cast<const VkBaseInStructure*>(head); p; p = p->pNext)
        if (p->sType == type) return reinterpret_cast<const T*>(p);
    return nullptr;
}

// Non-dispatchable handles are pointers on 64-bit and uint64_t on 32-bit builds.
template <class H>
inline uint64_t handle_to_u64(H h) {
    if constexpr (std::is_pointer_v<H>) return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(h));
    else return static_cast<uint64_t>(h);
}
template <class H>
inline H u64_to_handle(uint64_t v) {
    if constexpr (std::is_pointer_v<H>) return reinterpret_cast<H>(static_cast<uintptr_t>(v));
    else return static_cast<H>(v);
}

} // namespace v13e
