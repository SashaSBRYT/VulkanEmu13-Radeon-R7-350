#include "vulkan13emu/hooks.hpp"
#include "vulkan13emu/log.hpp"

namespace v13e {

using sync2::Status;

VkResult status_to_result(Status s) {
    switch (s) {
    case Status::ok: return VK_SUCCESS;
    case Status::bad_argument: return VK_ERROR_UNKNOWN;
    default: return VK_ERROR_FEATURE_NOT_PRESENT;
    }
}

void fail_cb(DeviceCtx& dev, VkCommandBuffer cb, VkResult result, const char* what) {
    V13E_ERROR("%s (command buffer %p, result %d); recording continues, vkEndCommandBuffer will fail",
               what, static_cast<void*>(cb), static_cast<int>(result));
    if (auto rec = dev.cbs.get(cb)) {
        if (rec->error == VK_SUCCESS) rec->error = result;
    }
}

namespace {

DeviceCtx* dev_of(VkCommandBuffer cb) { return Registry::get().device_for(cb); }

sync2::LayoutContext layout_ctx(DeviceCtx& dev) {
    sync2::LayoutContext c;
    c.separate_ds_layouts = dev.en.separate_ds_layouts;
    c.image_aspects = [&dev](VkImage img) { return dev.res.image_aspects(img); };
    return c;
}

// Returns false (and records the error) if the dependency cannot be translated.
bool translate(DeviceCtx& dev, VkCommandBuffer cb, const VkDependencyInfo* info,
               sync2::LegacyDependency& out, const char* fn) {
    if (!info) { fail_cb(dev, cb, VK_ERROR_UNKNOWN, "null VkDependencyInfo"); return false; }
    Status s = sync2::translate_dependency(*info, layout_ctx(dev), out);
    if (s != Status::ok) {
        char msg[160];
        std::snprintf(msg, sizeof msg, "%s: dependency not translatable (%s)", fn, sync2::to_string(s));
        fail_cb(dev, cb, status_to_result(s), msg);
        return false;
    }
    return true;
}

} // namespace

namespace hooks {

void VKAPI_CALL CmdPipelineBarrier2(VkCommandBuffer cb, const VkDependencyInfo* info) {
    DeviceCtx* dev = dev_of(cb);
    if (!dev) return;
    sync2::LegacyDependency dep;
    if (!translate(*dev, cb, info, dep, "vkCmdPipelineBarrier2")) return;
    dev->d.CmdPipelineBarrier(cb, dep.src_stage, dep.dst_stage, dep.flags,
                              static_cast<uint32_t>(dep.memory.size()), dep.memory.data(),
                              static_cast<uint32_t>(dep.buffer.size()), dep.buffer.data(),
                              static_cast<uint32_t>(dep.image.size()), dep.image.data());
}

void VKAPI_CALL CmdSetEvent2(VkCommandBuffer cb, VkEvent event, const VkDependencyInfo* info) {
    DeviceCtx* dev = dev_of(cb);
    if (!dev) return;
    sync2::LegacyDependency dep;
    if (!translate(*dev, cb, info, dep, "vkCmdSetEvent2")) return;
    // The memory barriers travel with vkCmdWaitEvents2 (the spec requires the same
    // dependency info there); the legacy call only needs the source stage mask.
    dev->d.CmdSetEvent(cb, event, dep.src_stage);
}

void VKAPI_CALL CmdResetEvent2(VkCommandBuffer cb, VkEvent event, VkPipelineStageFlags2 stage) {
    DeviceCtx* dev = dev_of(cb);
    if (!dev) return;
    auto s = sync2::to_legacy_stage_flags(stage);
    if (!s) { fail_cb(*dev, cb, VK_ERROR_FEATURE_NOT_PRESENT, "vkCmdResetEvent2: unsupported stage bits"); return; }
    dev->d.CmdResetEvent(cb, event, sync2::normalize_src_stage(*s));
}

void VKAPI_CALL CmdWaitEvents2(VkCommandBuffer cb, uint32_t count, const VkEvent* events,
                               const VkDependencyInfo* infos) {
    DeviceCtx* dev = dev_of(cb);
    if (!dev) return;
    if (count && (!events || !infos)) { fail_cb(*dev, cb, VK_ERROR_UNKNOWN, "vkCmdWaitEvents2: null arrays"); return; }
    // Translate everything first so that a bad entry does not leave a partial wait sequence.
    std::vector<sync2::LegacyDependency> deps(count);
    for (uint32_t i = 0; i < count; ++i)
        if (!translate(*dev, cb, &infos[i], deps[i], "vkCmdWaitEvents2")) return;
    // One legacy wait per event keeps every event paired with its own barriers/stages.
    for (uint32_t i = 0; i < count; ++i) {
        auto& dep = deps[i];
        dev->d.CmdWaitEvents(cb, 1, &events[i], dep.src_stage, dep.dst_stage,
                             static_cast<uint32_t>(dep.memory.size()), dep.memory.data(),
                             static_cast<uint32_t>(dep.buffer.size()), dep.buffer.data(),
                             static_cast<uint32_t>(dep.image.size()), dep.image.data());
    }
}

void VKAPI_CALL CmdWriteTimestamp2(VkCommandBuffer cb, VkPipelineStageFlags2 stage, VkQueryPool pool, uint32_t query) {
    DeviceCtx* dev = dev_of(cb);
    if (!dev) return;
    auto s = sync2::to_legacy_single_stage(stage);
    if (!s) { fail_cb(*dev, cb, VK_ERROR_FEATURE_NOT_PRESENT, "vkCmdWriteTimestamp2: stage must be exactly one supported bit"); return; }
    dev->d.CmdWriteTimestamp(cb, *s, pool, query);
}

VkResult VKAPI_CALL QueueSubmit2(VkQueue queue, uint32_t count, const VkSubmitInfo2* infos, VkFence fence) {
    DeviceCtx* dev = Registry::get().device_for(queue);
    if (!dev) return VK_ERROR_DEVICE_LOST;
    if (count && !infos) return VK_ERROR_UNKNOWN;

    sync2::SubmitCaps caps;
    caps.timeline_semaphore = dev->en.timeline_semaphore;
    caps.protected_submit = dev->en.protected_memory;

    std::vector<sync2::LegacySubmitBatch> batches(count);
    std::vector<bool> prot(count, false);
    for (uint32_t i = 0; i < count; ++i) {
        Status s = sync2::translate_submit(infos[i], caps, batches[i]);
        if (s != Status::ok) {
            V13E_ERROR("vkQueueSubmit2: submit %u not translatable (%s); nothing was submitted", i, sync2::to_string(s));
            return status_to_result(s);
        }
        prot[i] = (infos[i].flags & VK_SUBMIT_PROTECTED_BIT) != 0;
    }
    std::vector<VkProtectedSubmitInfo> prot_info;
    std::vector<VkSubmitInfo> out;
    sync2::build_vk_submit_infos(batches, prot, prot_info, out);
    return dev->d.QueueSubmit(queue, count, out.data(), fence);
}

} // namespace hooks
} // namespace v13e
