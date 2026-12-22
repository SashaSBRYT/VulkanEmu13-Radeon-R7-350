// Sync2, copy_commands2 and private_data through the real layer hooks.
#include "fixture.hpp"

using namespace t;
using v13e::vk_struct;

namespace {
const char* kS2 = "VK_KHR_synchronization2";
const char* kC2 = "VK_KHR_copy_commands2";
const char* kPD = "VK_EXT_private_data";

mock::Config cfg(std::vector<std::string> exts = {}) { mock::Config c; c.exts = std::move(exts); return c; }

struct Ctx : Fixture {
    VkCommandBuffer cb{};
    Ctx(mock::Config c, std::vector<const char*> exts, const void* pnext = nullptr) : Fixture(std::move(c), std::move(exts), pnext) {
        cb = alloc_cb();
        begin(cb);
    }
};

VkImageMemoryBarrier2 img_barrier(VkImage img, VkImageAspectFlags aspect, VkImageLayout from, VkImageLayout to) {
    auto b = vk_struct<VkImageMemoryBarrier2>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2);
    b.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT; b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    b.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT; b.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    b.oldLayout = from; b.newLayout = to; b.image = img;
    b.subresourceRange = {aspect, 0, 1, 0, 1};
    return b;
}
} // namespace

TEST(sync2_pipeline_barrier_reaches_driver_as_legacy_call) {
    Ctx c(cfg(), {kS2});
    auto ib = img_barrier(Fixture::u64_handle<VkImage>(0x42), VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL);
    auto di = vk_struct<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
    di.imageMemoryBarrierCount = 1; di.pImageMemoryBarriers = &ib;
    c.app.fn<PFN_vkCmdPipelineBarrier2KHR>("vkCmdPipelineBarrier2KHR")(c.cb, &di);
    CHECK(c.st().barriers.size() == 1);
    auto& b = c.st().barriers[0];
    CHECK(b.src == VK_PIPELINE_STAGE_TRANSFER_BIT && b.dst == VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    CHECK(b.img.size() == 1 && b.img[0].newLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    CHECK(b.img[0].dstAccessMask == VK_ACCESS_SHADER_READ_BIT);
    CHECK(c.end(c.cb) == VK_SUCCESS);
    CHECK(c.st().errors.empty());
}

TEST(sync2_depth_layout_depends_on_tracked_image_format_and_feature) {
    for (bool separate : {true, false}) {
        mock::Config mc = cfg(); mc.separate_ds = separate;
        auto v12 = vk_struct<VkPhysicalDeviceVulkan12Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
        v12.separateDepthStencilLayouts = separate;
        Ctx c(mc, {kS2}, &v12);
        // vkCreateImage is hooked so the layer learns the format.
        auto ci = vk_struct<VkImageCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
        ci.format = VK_FORMAT_D32_SFLOAT_S8_UINT; ci.samples = VK_SAMPLE_COUNT_1_BIT;
        VkImage img{};
        c.app.fn<PFN_vkCreateImage>("vkCreateImage")(c.app.device, &ci, nullptr, &img);
        auto ib = img_barrier(img, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL);
        auto di = vk_struct<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
        di.imageMemoryBarrierCount = 1; di.pImageMemoryBarriers = &ib;
        c.app.fn<PFN_vkCmdPipelineBarrier2KHR>("vkCmdPipelineBarrier2KHR")(c.cb, &di);
        auto& b = c.st().barriers.at(0);
        CHECK(b.img[0].oldLayout == (separate ? VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL));
        CHECK(b.img[0].newLayout == (separate ? VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL));
    }
}

TEST(sync2_untranslatable_barrier_fails_the_command_buffer_not_silently) {
    Ctx c(cfg(), {kS2});
    auto mb = vk_struct<VkMemoryBarrier2>(VK_STRUCTURE_TYPE_MEMORY_BARRIER_2);
    mb.srcStageMask = 1ull << 55;
    auto di = vk_struct<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
    di.memoryBarrierCount = 1; di.pMemoryBarriers = &mb;
    c.app.fn<PFN_vkCmdPipelineBarrier2KHR>("vkCmdPipelineBarrier2KHR")(c.cb, &di);
    CHECK(c.st().barriers.empty());                      // nothing was dropped into the driver
    CHECK(c.end(c.cb) == VK_ERROR_FEATURE_NOT_PRESENT);  // and the app is told
    CHECK(c.st().count("EndCommandBuffer") == 1);        // the driver's command buffer is still closed properly
    CHECK(c.begin(c.cb) == VK_SUCCESS);                  // vkBegin resets the sticky error
    CHECK(c.end(c.cb) == VK_SUCCESS);
}

TEST(sync2_events) {
    Ctx c(cfg(), {kS2});
    auto mb = vk_struct<VkMemoryBarrier2>(VK_STRUCTURE_TYPE_MEMORY_BARRIER_2);
    mb.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT; mb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    mb.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT; mb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
    auto di = vk_struct<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
    di.memoryBarrierCount = 1; di.pMemoryBarriers = &mb;
    VkEvent e1 = Fixture::u64_handle<VkEvent>(1), e2 = Fixture::u64_handle<VkEvent>(2);

    c.app.fn<PFN_vkCmdSetEvent2KHR>("vkCmdSetEvent2KHR")(c.cb, e1, &di);
    CHECK(c.st().set_events.size() == 1 && c.st().set_events[0].second == VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);

    VkEvent evs[2] = {e1, e2};
    VkDependencyInfo dis[2] = {di, di};
    c.app.fn<PFN_vkCmdWaitEvents2KHR>("vkCmdWaitEvents2KHR")(c.cb, 2, evs, dis);
    CHECK(c.st().waits.size() == 2);                       // one legacy wait per event
    CHECK(c.st().waits[0].event == e1 && c.st().waits[1].event == e2);
    CHECK(c.st().waits[0].b.src == VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    CHECK(c.st().waits[0].b.mem.at(0).srcAccessMask == VK_ACCESS_SHADER_WRITE_BIT);
    CHECK(c.st().waits[0].b.mem.at(0).dstAccessMask == VK_ACCESS_SHADER_READ_BIT);

    // The stage mask given at set time equals the one given at wait time (required by the legacy API).
    CHECK(c.st().set_events[0].second == c.st().waits[0].b.src);

    c.app.fn<PFN_vkCmdResetEvent2KHR>("vkCmdResetEvent2KHR")(c.cb, e1, 0);
    CHECK(c.st().reset_events.at(0).second == VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
    CHECK(c.st().errors.empty());
    CHECK(c.end(c.cb) == VK_SUCCESS);
}

TEST(sync2_timestamp) {
    Ctx c(cfg(), {kS2});
    auto ts = c.app.fn<PFN_vkCmdWriteTimestamp2KHR>("vkCmdWriteTimestamp2KHR");
    ts(c.cb, VK_PIPELINE_STAGE_2_BLIT_BIT, Fixture::u64_handle<VkQueryPool>(9), 3);
    CHECK(c.st().timestamps.size() == 1 && c.st().timestamps[0].first == VK_PIPELINE_STAGE_TRANSFER_BIT && c.st().timestamps[0].second == 3);
    ts(c.cb, VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT, Fixture::u64_handle<VkQueryPool>(9), 4);
    CHECK(c.st().timestamps.size() == 1); // two stages are invalid: rejected, not guessed
    CHECK(c.end(c.cb) == VK_ERROR_FEATURE_NOT_PRESENT);
}

TEST(sync2_queue_submit_with_timeline_semaphores) {
    auto v12 = vk_struct<VkPhysicalDeviceVulkan12Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
    v12.timelineSemaphore = VK_TRUE;
    Ctx c(cfg(), {kS2}, &v12);
    auto w = vk_struct<VkSemaphoreSubmitInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO);
    w.semaphore = Fixture::u64_handle<VkSemaphore>(1); w.value = 5; w.stageMask = VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT;
    auto s = w; s.semaphore = Fixture::u64_handle<VkSemaphore>(2); s.value = 6;
    auto cbi = vk_struct<VkCommandBufferSubmitInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO);
    cbi.commandBuffer = c.cb;
    auto si = vk_struct<VkSubmitInfo2>(VK_STRUCTURE_TYPE_SUBMIT_INFO_2);
    si.waitSemaphoreInfoCount = 1; si.pWaitSemaphoreInfos = &w;
    si.commandBufferInfoCount = 1; si.pCommandBufferInfos = &cbi;
    si.signalSemaphoreInfoCount = 1; si.pSignalSemaphoreInfos = &s;
    VkFence fence = Fixture::u64_handle<VkFence>(77);
    CHECK(c.app.fn<PFN_vkQueueSubmit2KHR>("vkQueueSubmit2KHR")(c.app.queue, 1, &si, fence) == VK_SUCCESS);
    CHECK(c.st().submits.size() == 1);
    auto& r = c.st().submits[0];
    CHECK(r.has_timeline && r.wait_val == std::vector<uint64_t>{5} && r.signal_val == std::vector<uint64_t>{6});
    CHECK(r.wait_stage[0] == VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT);
    CHECK(r.cbs.size() == 1 && r.cbs[0] == c.cb && r.fence == fence);
}

TEST(sync2_queue_submit_refuses_what_it_cannot_express) {
    Ctx c(cfg(), {kS2}); // timeline semaphores NOT enabled by the application
    auto w = vk_struct<VkSemaphoreSubmitInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO);
    w.semaphore = Fixture::u64_handle<VkSemaphore>(1); w.value = 5; w.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    auto si = vk_struct<VkSubmitInfo2>(VK_STRUCTURE_TYPE_SUBMIT_INFO_2);
    si.waitSemaphoreInfoCount = 1; si.pWaitSemaphoreInfos = &w;
    auto submit = c.app.fn<PFN_vkQueueSubmit2KHR>("vkQueueSubmit2KHR");
    CHECK(submit(c.app.queue, 1, &si, VK_NULL_HANDLE) == VK_ERROR_FEATURE_NOT_PRESENT);
    CHECK(c.st().count("QueueSubmit") == 0); // nothing partially submitted
    si.waitSemaphoreInfoCount = 0; si.flags = VK_SUBMIT_PROTECTED_BIT;
    CHECK(submit(c.app.queue, 1, &si, VK_NULL_HANDLE) == VK_ERROR_FEATURE_NOT_PRESENT);
    si.flags = 0;
    CHECK(submit(c.app.queue, 0, nullptr, Fixture::u64_handle<VkFence>(3)) == VK_SUCCESS); // fence-only submit
    CHECK(c.st().submits.empty() && c.st().count("QueueSubmit") == 1);
}

TEST(driver_end_command_buffer_failure_is_propagated) {
    Ctx c(cfg(), {kS2});
    c.st().next_end_cb_result = VK_ERROR_OUT_OF_HOST_MEMORY;
    CHECK(c.end(c.cb) == VK_ERROR_OUT_OF_HOST_MEMORY);
}

// ---------------------------------------------------------------- copy_commands2
TEST(copy2_buffer_and_blit) {
    Ctx c(cfg(), {kC2});
    VkBufferCopy2 r[2];
    for (int i = 0; i < 2; ++i) { r[i] = vk_struct<VkBufferCopy2>(VK_STRUCTURE_TYPE_BUFFER_COPY_2); r[i].srcOffset = 10 + i; r[i].dstOffset = 20 + i; r[i].size = 30 + i; }
    auto ci = vk_struct<VkCopyBufferInfo2>(VK_STRUCTURE_TYPE_COPY_BUFFER_INFO_2);
    ci.srcBuffer = Fixture::u64_handle<VkBuffer>(1); ci.dstBuffer = Fixture::u64_handle<VkBuffer>(2);
    ci.regionCount = 2; ci.pRegions = r;
    c.app.fn<PFN_vkCmdCopyBuffer2KHR>("vkCmdCopyBuffer2KHR")(c.cb, &ci);
    CHECK(c.st().copies.size() == 1 && c.st().copies[0].regions == 2);
    CHECK(c.st().copies[0].buffer_regions[1].srcOffset == 11 && c.st().copies[0].buffer_regions[1].dstOffset == 21 && c.st().copies[0].buffer_regions[1].size == 31);

    VkImageBlit2 br = vk_struct<VkImageBlit2>(VK_STRUCTURE_TYPE_IMAGE_BLIT_2);
    auto bi = vk_struct<VkBlitImageInfo2>(VK_STRUCTURE_TYPE_BLIT_IMAGE_INFO_2);
    bi.regionCount = 1; bi.pRegions = &br; bi.filter = VK_FILTER_LINEAR;
    c.app.fn<PFN_vkCmdBlitImage2KHR>("vkCmdBlitImage2KHR")(c.cb, &bi);
    CHECK(c.st().copies.size() == 2 && c.st().copies[1].filter == VK_FILTER_LINEAR);
    CHECK(c.end(c.cb) == VK_SUCCESS);
}

TEST(copy2_all_variants_forward) {
    Ctx c(cfg(), {kC2});
    VkImageCopy2 ic = vk_struct<VkImageCopy2>(VK_STRUCTURE_TYPE_IMAGE_COPY_2);
    auto ii = vk_struct<VkCopyImageInfo2>(VK_STRUCTURE_TYPE_COPY_IMAGE_INFO_2); ii.regionCount = 1; ii.pRegions = &ic;
    VkBufferImageCopy2 bc = vk_struct<VkBufferImageCopy2>(VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2);
    auto bti = vk_struct<VkCopyBufferToImageInfo2>(VK_STRUCTURE_TYPE_COPY_BUFFER_TO_IMAGE_INFO_2); bti.regionCount = 1; bti.pRegions = &bc;
    auto itb = vk_struct<VkCopyImageToBufferInfo2>(VK_STRUCTURE_TYPE_COPY_IMAGE_TO_BUFFER_INFO_2); itb.regionCount = 1; itb.pRegions = &bc;
    VkImageResolve2 rc = vk_struct<VkImageResolve2>(VK_STRUCTURE_TYPE_IMAGE_RESOLVE_2);
    auto ri = vk_struct<VkResolveImageInfo2>(VK_STRUCTURE_TYPE_RESOLVE_IMAGE_INFO_2); ri.regionCount = 1; ri.pRegions = &rc;
    c.app.fn<PFN_vkCmdCopyImage2KHR>("vkCmdCopyImage2KHR")(c.cb, &ii);
    c.app.fn<PFN_vkCmdCopyBufferToImage2KHR>("vkCmdCopyBufferToImage2KHR")(c.cb, &bti);
    c.app.fn<PFN_vkCmdCopyImageToBuffer2KHR>("vkCmdCopyImageToBuffer2KHR")(c.cb, &itb);
    c.app.fn<PFN_vkCmdResolveImage2KHR>("vkCmdResolveImage2KHR")(c.cb, &ri);
    CHECK(c.st().count("CmdCopyImage") == 1 && c.st().count("CmdCopyBufferToImage") == 1);
    CHECK(c.st().count("CmdCopyImageToBuffer") == 1 && c.st().count("CmdResolveImage") == 1);
}

TEST(copy2_unrepresentable_pnext_is_an_error) {
    Ctx c(cfg(), {kC2});
    VkBaseInStructure junk{VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr};
    VkBufferCopy2 r = vk_struct<VkBufferCopy2>(VK_STRUCTURE_TYPE_BUFFER_COPY_2); r.pNext = &junk;
    auto ci = vk_struct<VkCopyBufferInfo2>(VK_STRUCTURE_TYPE_COPY_BUFFER_INFO_2); ci.regionCount = 1; ci.pRegions = &r;
    c.app.fn<PFN_vkCmdCopyBuffer2KHR>("vkCmdCopyBuffer2KHR")(c.cb, &ci);
    CHECK(c.st().copies.empty());                        // not forwarded...
    CHECK(c.end(c.cb) == VK_ERROR_FEATURE_NOT_PRESENT);  // ...and reported to the application
}

// -------------------------------------------------------------------- private data
TEST(private_data_roundtrip_without_touching_the_driver) {
    Fixture f(cfg(), {kPD});
    auto create = f.app.fn<PFN_vkCreatePrivateDataSlotEXT>("vkCreatePrivateDataSlotEXT");
    auto destroy = f.app.fn<PFN_vkDestroyPrivateDataSlotEXT>("vkDestroyPrivateDataSlotEXT");
    auto set = f.app.fn<PFN_vkSetPrivateDataEXT>("vkSetPrivateDataEXT");
    auto get = f.app.fn<PFN_vkGetPrivateDataEXT>("vkGetPrivateDataEXT");
    auto ci = vk_struct<VkPrivateDataSlotCreateInfo>(VK_STRUCTURE_TYPE_PRIVATE_DATA_SLOT_CREATE_INFO);
    VkPrivateDataSlot a{}, b{};
    CHECK(create(f.app.device, &ci, nullptr, &a) == VK_SUCCESS && create(f.app.device, &ci, nullptr, &b) == VK_SUCCESS && a != b);

    uint64_t v = 123;
    get(f.app.device, VK_OBJECT_TYPE_BUFFER, 0x10, a, &v);
    CHECK(v == 0); // unset data reads as zero
    CHECK(set(f.app.device, VK_OBJECT_TYPE_BUFFER, 0x10, a, 0xABCD) == VK_SUCCESS);
    CHECK(set(f.app.device, VK_OBJECT_TYPE_IMAGE, 0x10, a, 0x1111) == VK_SUCCESS); // same handle value, other type
    CHECK(set(f.app.device, VK_OBJECT_TYPE_BUFFER, 0x10, b, 0x2222) == VK_SUCCESS);
    get(f.app.device, VK_OBJECT_TYPE_BUFFER, 0x10, a, &v); CHECK(v == 0xABCD);
    get(f.app.device, VK_OBJECT_TYPE_IMAGE, 0x10, a, &v); CHECK(v == 0x1111);
    get(f.app.device, VK_OBJECT_TYPE_BUFFER, 0x10, b, &v); CHECK(v == 0x2222);
    destroy(f.app.device, a, nullptr);
    get(f.app.device, VK_OBJECT_TYPE_BUFFER, 0x10, b, &v); CHECK(v == 0x2222); // other slot unaffected
    CHECK(f.dev()->priv.slot_count() == 1);

    auto bad = v13e::vk_struct<VkPrivateDataSlotCreateInfo>(VK_STRUCTURE_TYPE_PRIVATE_DATA_SLOT_CREATE_INFO);
    bad.flags = 1; // reserved
    CHECK(create(f.app.device, &bad, nullptr, &a) == VK_ERROR_FEATURE_NOT_PRESENT);
    for (auto& call : f.st().calls) CHECK(call.find("PrivateData") == std::string::npos); // never reached the driver
}

int main() { return run_all("translators"); }
