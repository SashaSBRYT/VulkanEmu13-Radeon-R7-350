#pragma once
#include "mock_driver.hpp"
#include "test_util.hpp"
#include "vulkan13emu/context.hpp"
#include "vulkan13emu/layer_internal.hpp"
#include "vulkan13emu/vk_util.hpp"

namespace t {

// Fresh mock driver + layer registry + application, torn down on scope exit.
struct Fixture {
    mock::App app;
    VkResult instance_result = VK_SUCCESS, device_result = VK_SUCCESS;

    explicit Fixture(const mock::Config& cfg = {}, const std::vector<const char*>& device_exts = {},
                     const void* pnext = nullptr, bool create_device = true) {
        v13e::Registry::get().clear();
        mock::reset(cfg);
        instance_result = app.create_instance();
        if (create_device && instance_result == VK_SUCCESS) device_result = app.create_device(device_exts, pnext);
    }
    ~Fixture() {
        app.destroy_device();
        app.destroy_instance();
        v13e::Registry::get().clear();
    }
    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;

    v13e::DeviceCtx* dev() const { return v13e::Registry::get().device_for(app.device); }
    mock::State& st() const { return mock::state(); }

    VkCommandBuffer alloc_cb(VkCommandPool pool = u64_handle<VkCommandPool>(0x77), VkCommandBufferLevel lvl = VK_COMMAND_BUFFER_LEVEL_PRIMARY) {
        auto ai = v13e::vk_struct<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
        ai.commandPool = pool; ai.level = lvl; ai.commandBufferCount = 1;
        VkCommandBuffer cb{};
        auto f = app.fn<PFN_vkAllocateCommandBuffers>("vkAllocateCommandBuffers");
        f(app.device, &ai, &cb);
        return cb;
    }
    VkResult begin(VkCommandBuffer cb, VkCommandBufferUsageFlags flags = 0, const VkCommandBufferInheritanceInfo* inh = nullptr) {
        auto bi = v13e::vk_struct<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
        bi.flags = flags; bi.pInheritanceInfo = inh;
        return app.fn<PFN_vkBeginCommandBuffer>("vkBeginCommandBuffer")(cb, &bi);
    }
    VkResult end(VkCommandBuffer cb) { return app.fn<PFN_vkEndCommandBuffer>("vkEndCommandBuffer")(cb); }

    template <class H> static H u64_handle(uint64_t v) { return v13e::u64_to_handle<H>(v); }
};

inline bool contains(const std::vector<std::string>& v, const char* s) {
    for (auto& x : v) if (x == s) return true;
    return false;
}

} // namespace t
