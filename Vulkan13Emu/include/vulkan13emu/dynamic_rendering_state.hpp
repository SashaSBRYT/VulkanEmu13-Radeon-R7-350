#pragma once
// Per-command-buffer state of the Dynamic Rendering translator (plain data).
#include <vulkan/vulkan.h>

namespace v13e {

struct DynCbState {
    bool in_rendering = false;     // between vkCmdBeginRendering and vkCmdEndRendering
    VkRenderPass render_pass = VK_NULL_HANDLE; // layer-owned (cache); never destroyed per command buffer
    bool secondary_contents = false;
    uint64_t begins = 0;           // statistics
};

} // namespace v13e
