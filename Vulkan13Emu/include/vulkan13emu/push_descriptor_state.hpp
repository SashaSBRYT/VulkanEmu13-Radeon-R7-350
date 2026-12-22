#pragma once
// Per-command-buffer state of the Push Descriptor translator (plain data).
#include <vulkan/vulkan.h>

#include <cstdint>
#include <map>
#include <unordered_map>
#include <vector>

namespace v13e {

// Value of one descriptor element currently "pushed" for a set slot.
struct PushedDescriptor {
    VkDescriptorType type = VK_DESCRIPTOR_TYPE_SAMPLER;
    VkDescriptorImageInfo image{};
    VkDescriptorBufferInfo buffer{};
    VkBufferView texel = VK_NULL_HANDLE;
};

// Shadow of what a real push-descriptor set would contain right now.
struct PushShadow {
    std::vector<uint64_t> layout_signature;
    // binding -> elements; `valid[i]` marks elements that were ever pushed.
    struct Binding {
        std::vector<PushedDescriptor> elems;
        std::vector<uint8_t> valid;
    };
    std::map<uint32_t, Binding> bindings;
};

// A descriptor pool owned by one command buffer. It lives until the command
// buffer is reset/freed, which the application may only do once the GPU has
// finished with it - exactly the lifetime push descriptors need.
struct PushPoolChunk {
    VkDescriptorPool pool = VK_NULL_HANDLE;
    uint32_t capacity = 0;
    uint32_t used = 0;
};

struct PushCbState {
    // (bindPoint << 32 | set) -> shadow
    std::map<uint64_t, PushShadow> shadows;
    // pools per set layout
    std::unordered_map<VkDescriptorSetLayout, std::vector<PushPoolChunk>> chunks;
    uint64_t pushes = 0; // statistics
};

} // namespace v13e
