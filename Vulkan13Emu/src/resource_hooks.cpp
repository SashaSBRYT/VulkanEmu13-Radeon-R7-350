// Bookkeeping hooks: images, views, swapchains and command buffers.
// These only record facts and forward to the driver; they never change arguments.
#include "vulkan13emu/hooks.hpp"
#include "vulkan13emu/log.hpp"

namespace v13e {

void release_push_state(DeviceCtx& dev, PushCbState& st, bool destroy_pools) {
    for (auto& [layout, chunks] : st.chunks) {
        for (auto& c : chunks) {
            if (destroy_pools) dev.d.DestroyDescriptorPool(dev.device, c.pool, nullptr);
            else {
                dev.d.ResetDescriptorPool(dev.device, c.pool, 0);
                c.used = 0;
            }
        }
    }
    if (destroy_pools) st.chunks.clear();
    st.shadows.clear();
}

namespace {

DeviceCtx* dev_of(VkDevice d) { return Registry::get().device_for(d); }

void reset_record(DeviceCtx& dev, CbRecord& r, bool destroy_pools) {
    release_push_state(dev, r.push, destroy_pools);
    r.dyn = DynCbState{};
    r.error = VK_SUCCESS;
}

} // namespace

namespace hooks {

VkResult VKAPI_CALL CreateImage(VkDevice device, const VkImageCreateInfo* ci, const VkAllocationCallbacks* a, VkImage* out) {
    DeviceCtx* dev = dev_of(device);
    VkResult r = dev->d.CreateImage(device, ci, a, out);
    if (r == VK_SUCCESS) dev->res.add_image(*out, ci->format, ci->samples, {ci->extent.width, ci->extent.height});
    return r;
}
void VKAPI_CALL DestroyImage(VkDevice device, VkImage img, const VkAllocationCallbacks* a) {
    DeviceCtx* dev = dev_of(device);
    dev->res.remove_image(img);
    dev->d.DestroyImage(device, img, a);
}
VkResult VKAPI_CALL CreateImageView(VkDevice device, const VkImageViewCreateInfo* ci, const VkAllocationCallbacks* a, VkImageView* out) {
    DeviceCtx* dev = dev_of(device);
    VkResult r = dev->d.CreateImageView(device, ci, a, out);
    if (r == VK_SUCCESS) dev->res.add_view(*out, *ci);
    return r;
}
void VKAPI_CALL DestroyImageView(VkDevice device, VkImageView v, const VkAllocationCallbacks* a) {
    DeviceCtx* dev = dev_of(device);
    // Framebuffers referencing the view must go first.
    dev->rp_cache.on_view_destroyed(device, dev->d, v);
    dev->res.remove_view(v);
    dev->d.DestroyImageView(device, v, a);
}
VkResult VKAPI_CALL CreateSwapchainKHR(VkDevice device, const VkSwapchainCreateInfoKHR* ci, const VkAllocationCallbacks* a, VkSwapchainKHR* out) {
    DeviceCtx* dev = dev_of(device);
    VkResult r = dev->d.CreateSwapchainKHR(device, ci, a, out);
    if (r == VK_SUCCESS) dev->res.add_swapchain(*out, ci->imageFormat, ci->imageExtent);
    return r;
}
void VKAPI_CALL DestroySwapchainKHR(VkDevice device, VkSwapchainKHR sc, const VkAllocationCallbacks* a) {
    DeviceCtx* dev = dev_of(device);
    dev->res.remove_swapchain(sc);
    dev->d.DestroySwapchainKHR(device, sc, a);
}
VkResult VKAPI_CALL GetSwapchainImagesKHR(VkDevice device, VkSwapchainKHR sc, uint32_t* count, VkImage* images) {
    DeviceCtx* dev = dev_of(device);
    VkResult r = dev->d.GetSwapchainImagesKHR(device, sc, count, images);
    if (images && count && (r == VK_SUCCESS || r == VK_INCOMPLETE)) dev->res.set_swapchain_images(sc, images, *count);
    return r;
}

VkResult VKAPI_CALL AllocateCommandBuffers(VkDevice device, const VkCommandBufferAllocateInfo* ai, VkCommandBuffer* out) {
    DeviceCtx* dev = dev_of(device);
    VkResult r = dev->d.AllocateCommandBuffers(device, ai, out);
    if (r == VK_SUCCESS)
        for (uint32_t i = 0; i < ai->commandBufferCount; ++i) dev->cbs.add(out[i], ai->commandPool, ai->level);
    return r;
}
void VKAPI_CALL FreeCommandBuffers(VkDevice device, VkCommandPool pool, uint32_t n, const VkCommandBuffer* cbs) {
    DeviceCtx* dev = dev_of(device);
    for (uint32_t i = 0; i < n; ++i)
        if (cbs[i])
            if (auto rec = dev->cbs.remove(cbs[i])) release_push_state(*dev, rec->push, true);
    dev->d.FreeCommandBuffers(device, pool, n, cbs);
}
VkResult VKAPI_CALL ResetCommandBuffer(VkCommandBuffer cb, VkCommandBufferResetFlags flags) {
    DeviceCtx* dev = Registry::get().device_for(cb);
    VkResult r = dev->d.ResetCommandBuffer(cb, flags);
    if (r == VK_SUCCESS)
        if (auto rec = dev->cbs.get(cb)) reset_record(*dev, *rec, (flags & VK_COMMAND_BUFFER_RESET_RELEASE_RESOURCES_BIT) != 0);
    return r;
}
VkResult VKAPI_CALL ResetCommandPool(VkDevice device, VkCommandPool pool, VkCommandPoolResetFlags flags) {
    DeviceCtx* dev = dev_of(device);
    VkResult r = dev->d.ResetCommandPool(device, pool, flags);
    if (r == VK_SUCCESS)
        for (auto& [cb, rec] : dev->cbs.pool_members(pool))
            reset_record(*dev, *rec, (flags & VK_COMMAND_POOL_RESET_RELEASE_RESOURCES_BIT) != 0);
    return r;
}
void VKAPI_CALL DestroyCommandPool(VkDevice device, VkCommandPool pool, const VkAllocationCallbacks* a) {
    DeviceCtx* dev = dev_of(device);
    auto members = dev->cbs.remove_pool(pool);
    dev->d.DestroyCommandPool(device, pool, a);
    for (auto& [cb, rec] : members) release_push_state(*dev, rec->push, true);
}

VkResult VKAPI_CALL BeginCommandBuffer(VkCommandBuffer cb, const VkCommandBufferBeginInfo* bi) {
    DeviceCtx* dev = Registry::get().device_for(cb);
    if (auto rec = dev->cbs.get(cb)) reset_record(*dev, *rec, false); // vkBegin implicitly resets
    VkCommandBufferBeginInfo patched{};
    VkCommandBufferInheritanceInfo inh{};
    bool used = false;
    VkResult r = VK_SUCCESS;
    if (dev->is_active(Feature::dynamic_rendering)) r = dyn_prepare_begin_info(*dev, cb, bi, &patched, &inh, &used);
    if (r != VK_SUCCESS) {
        fail_cb(*dev, cb, r, "vkBeginCommandBuffer: unsupported dynamic rendering inheritance");
        // Still begin the command buffer so that its state stays valid; End reports the error.
        // RENDER_PASS_CONTINUE with renderPass == NULL is invalid for a driver without dynamic
        // rendering, so the bit is dropped: the (doomed) buffer is then a plain secondary buffer.
        patched = *bi;
        patched.flags &= ~static_cast<VkCommandBufferUsageFlags>(VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT);
        return dev->d.BeginCommandBuffer(cb, &patched);
    }
    return dev->d.BeginCommandBuffer(cb, used ? &patched : bi);
}

VkResult VKAPI_CALL EndCommandBuffer(VkCommandBuffer cb) {
    DeviceCtx* dev = Registry::get().device_for(cb);
    auto rec = dev->cbs.get(cb);
    if (rec && rec->dyn.in_rendering) fail_cb(*dev, cb, VK_ERROR_UNKNOWN, "vkEndCommandBuffer: vkCmdEndRendering missing");
    VkResult r = dev->d.EndCommandBuffer(cb);
    if (rec && rec->error != VK_SUCCESS) return rec->error;
    return r;
}

} // namespace hooks
} // namespace v13e
