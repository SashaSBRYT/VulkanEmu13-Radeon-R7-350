#include "test_util.hpp"
#include "vulkan13emu/sync2_translate.hpp"
#include "vulkan13emu/vk_util.hpp"

using namespace v13e;
using namespace v13e::sync2;

TEST(stage_low_bits_identity) {
    auto r = to_legacy_stage_flags(VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT);
    CHECK(r && *r == (VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT));
    auto none = to_legacy_stage_flags(VK_PIPELINE_STAGE_2_NONE);
    CHECK(none && *none == 0);
}

TEST(stage_sync2_only_bits_map_per_spec) {
    auto c = to_legacy_stage_flags(VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT);
    CHECK(c && *c == VK_PIPELINE_STAGE_TRANSFER_BIT);
    auto v = to_legacy_stage_flags(VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT);
    CHECK(v && *v == VK_PIPELINE_STAGE_VERTEX_INPUT_BIT);
    auto p = to_legacy_stage_flags(VK_PIPELINE_STAGE_2_PRE_RASTERIZATION_SHADERS_BIT);
    CHECK(p && *p == (VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_TESSELLATION_CONTROL_SHADER_BIT |
                      VK_PIPELINE_STAGE_TESSELLATION_EVALUATION_SHADER_BIT | VK_PIPELINE_STAGE_GEOMETRY_SHADER_BIT));
}

TEST(stage_unknown_high_bit_fails_closed) {
    CHECK(!to_legacy_stage_flags(1ull << 60));
    CHECK(!to_legacy_stage_flags(VK_PIPELINE_STAGE_2_COPY_BIT | (1ull << 50)));
}

TEST(access_mapping) {
    auto r = to_legacy_access_flags(VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    CHECK(r && *r == VK_ACCESS_SHADER_READ_BIT);
    r = to_legacy_access_flags(VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    CHECK(r && *r == (VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT));
    r = to_legacy_access_flags(VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_MEMORY_READ_BIT);
    CHECK(r && *r == (VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT));
    CHECK(!to_legacy_access_flags(1ull << 60));
}

TEST(normalize_stage_masks) {
    CHECK(normalize_src_stage(0) == VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
    CHECK(normalize_dst_stage(0) == VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    CHECK(normalize_src_stage(VK_PIPELINE_STAGE_TRANSFER_BIT) == VK_PIPELINE_STAGE_TRANSFER_BIT);
}

TEST(single_stage_for_timestamp) {
    auto s = to_legacy_single_stage(VK_PIPELINE_STAGE_2_COPY_BIT);
    CHECK(s && *s == VK_PIPELINE_STAGE_TRANSFER_BIT);
    CHECK(!to_legacy_single_stage(0));
    CHECK(!to_legacy_single_stage(VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT));
    auto pr = to_legacy_single_stage(VK_PIPELINE_STAGE_2_PRE_RASTERIZATION_SHADERS_BIT);
    CHECK(pr && *pr == VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
}

TEST(layout_mapping) {
    constexpr auto C = VK_IMAGE_ASPECT_COLOR_BIT, D = VK_IMAGE_ASPECT_DEPTH_BIT, S = VK_IMAGE_ASPECT_STENCIL_BIT;
    auto A = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
    auto R = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;
    CHECK(*to_legacy_layout(A, C, C, false) == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    CHECK(*to_legacy_layout(R, C, C, false) == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    CHECK(*to_legacy_layout(A, D | S, D | S, false) == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    CHECK(*to_legacy_layout(R, D | S, D | S, true) == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    // depth-only *format*: combined layout is exact even when separate layouts exist
    CHECK(*to_legacy_layout(A, D, D, true) == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    // combined format, single-aspect barrier: needs separateDepthStencilLayouts
    CHECK(*to_legacy_layout(A, D, D | S, true) == VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
    CHECK(*to_legacy_layout(R, S, D | S, true) == VK_IMAGE_LAYOUT_STENCIL_READ_ONLY_OPTIMAL);
    // unrelated layouts untouched
    CHECK(*to_legacy_layout(VK_IMAGE_LAYOUT_GENERAL, C, C, false) == VK_IMAGE_LAYOUT_GENERAL);
    CHECK(*to_legacy_layout(VK_IMAGE_LAYOUT_UNDEFINED, 0, 0, false) == VK_IMAGE_LAYOUT_UNDEFINED);
    CHECK(!to_legacy_layout(A, 0, 0, false)); // no aspect -> cannot decide
}

TEST(dependency_union_and_per_barrier_access) {
    VkMemoryBarrier2 m = vk_struct<VkMemoryBarrier2>(VK_STRUCTURE_TYPE_MEMORY_BARRIER_2);
    m.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT; m.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    m.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT; m.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;

    VkImageMemoryBarrier2 ib = vk_struct<VkImageMemoryBarrier2>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2);
    ib.srcStageMask = VK_PIPELINE_STAGE_2_NONE; ib.srcAccessMask = 0;
    ib.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    ib.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    ib.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; ib.newLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
    ib.srcQueueFamilyIndex = 3; ib.dstQueueFamilyIndex = 5;
    ib.image = reinterpret_cast<VkImage>(uintptr_t{0x1234});
    ib.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 2, 3, 4};

    VkDependencyInfo di = vk_struct<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
    di.dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;
    di.memoryBarrierCount = 1; di.pMemoryBarriers = &m;
    di.imageMemoryBarrierCount = 1; di.pImageMemoryBarriers = &ib;

    LegacyDependency out;
    CHECK(translate_dependency(di, LayoutContext{}, out) == Status::ok);
    CHECK(out.src_stage == VK_PIPELINE_STAGE_TRANSFER_BIT);
    CHECK(out.dst_stage == (VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT));
    CHECK(out.flags == VK_DEPENDENCY_BY_REGION_BIT);
    CHECK(out.memory.size() == 1 && out.memory[0].dstAccessMask == VK_ACCESS_SHADER_READ_BIT);
    CHECK(out.image.size() == 1);
    CHECK(out.image[0].newLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    CHECK(out.image[0].oldLayout == VK_IMAGE_LAYOUT_UNDEFINED);
    CHECK(out.image[0].srcQueueFamilyIndex == 3 && out.image[0].dstQueueFamilyIndex == 5);
    CHECK(out.image[0].subresourceRange.baseMipLevel == 1 && out.image[0].subresourceRange.layerCount == 4);
    CHECK(out.image[0].image == ib.image);
}

TEST(dependency_empty_and_none_stages) {
    VkDependencyInfo di = vk_struct<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
    LegacyDependency out;
    CHECK(translate_dependency(di, LayoutContext{}, out) == Status::ok);
    CHECK(out.src_stage == VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
    CHECK(out.dst_stage == VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
}

TEST(dependency_rejects_unknown_things) {
    VkMemoryBarrier2 m = vk_struct<VkMemoryBarrier2>(VK_STRUCTURE_TYPE_MEMORY_BARRIER_2);
    VkDependencyInfo di = vk_struct<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
    di.memoryBarrierCount = 1; di.pMemoryBarriers = &m;
    LegacyDependency out;

    m.srcStageMask = 1ull << 55;
    CHECK(translate_dependency(di, LayoutContext{}, out) == Status::unsupported_flags);
    m.srcStageMask = 0; m.dstAccessMask = 1ull << 55;
    CHECK(translate_dependency(di, LayoutContext{}, out) == Status::unsupported_flags);
    m.dstAccessMask = 0;
    VkBaseInStructure junk{VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr};
    m.pNext = &junk;
    CHECK(translate_dependency(di, LayoutContext{}, out) == Status::unsupported_pnext);
    m.pNext = nullptr;
    di.pMemoryBarriers = nullptr;
    CHECK(translate_dependency(di, LayoutContext{}, out) == Status::bad_argument);
}

TEST(dependency_layout_uses_image_aspects_callback) {
    VkImageMemoryBarrier2 ib = vk_struct<VkImageMemoryBarrier2>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2);
    ib.oldLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL; ib.newLayout = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;
    ib.image = reinterpret_cast<VkImage>(uintptr_t{0x77});
    ib.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    VkDependencyInfo di = vk_struct<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
    di.imageMemoryBarrierCount = 1; di.pImageMemoryBarriers = &ib;

    LayoutContext ctx;
    ctx.separate_ds_layouts = true;
    ctx.image_aspects = [](VkImage) { return VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT); };
    LegacyDependency out;
    CHECK(translate_dependency(di, ctx, out) == Status::ok);
    CHECK(out.image[0].oldLayout == VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
    CHECK(out.image[0].newLayout == VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL);
}

TEST(submit_translation_binary_and_timeline) {
    VkSemaphoreSubmitInfo w = vk_struct<VkSemaphoreSubmitInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO);
    w.semaphore = reinterpret_cast<VkSemaphore>(uintptr_t{1}); w.value = 7;
    w.stageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    VkSemaphoreSubmitInfo w0 = w; w0.semaphore = reinterpret_cast<VkSemaphore>(uintptr_t{2}); w0.stageMask = 0; w0.value = 0;
    VkSemaphoreSubmitInfo waits[2] = {w, w0};
    VkSemaphoreSubmitInfo sg = vk_struct<VkSemaphoreSubmitInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO);
    sg.semaphore = reinterpret_cast<VkSemaphore>(uintptr_t{3}); sg.value = 9; sg.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkCommandBufferSubmitInfo cb = vk_struct<VkCommandBufferSubmitInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO);
    cb.commandBuffer = reinterpret_cast<VkCommandBuffer>(uintptr_t{0x10});

    VkSubmitInfo2 si = vk_struct<VkSubmitInfo2>(VK_STRUCTURE_TYPE_SUBMIT_INFO_2);
    si.waitSemaphoreInfoCount = 2; si.pWaitSemaphoreInfos = waits;
    si.commandBufferInfoCount = 1; si.pCommandBufferInfos = &cb;
    si.signalSemaphoreInfoCount = 1; si.pSignalSemaphoreInfos = &sg;

    std::vector<LegacySubmitBatch> batches(1);
    SubmitCaps caps; caps.timeline_semaphore = true;
    CHECK(translate_submit(si, caps, batches[0]) == Status::ok);
    CHECK(batches[0].wait_stages[0] == VK_PIPELINE_STAGE_TRANSFER_BIT);
    CHECK(batches[0].wait_stages[1] == VK_PIPELINE_STAGE_ALL_COMMANDS_BIT); // NONE widened
    std::vector<VkProtectedSubmitInfo> prot; std::vector<VkSubmitInfo> infos;
    build_vk_submit_infos(batches, {false}, prot, infos);
    CHECK(infos.size() == 1 && infos[0].waitSemaphoreCount == 2 && infos[0].signalSemaphoreCount == 1);
    auto* tl = static_cast<const VkTimelineSemaphoreSubmitInfo*>(infos[0].pNext);
    CHECK(tl && tl->sType == VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO);
    CHECK(tl->pWaitSemaphoreValues[0] == 7 && tl->pSignalSemaphoreValues[0] == 9);

    // Without timeline support a non-zero value cannot be honoured: fail, do not drop it.
    SubmitCaps nocaps;
    CHECK(translate_submit(si, nocaps, batches[0]) == Status::unsupported_feature);
}

TEST(submit_rejects_protected_and_device_index) {
    VkSubmitInfo2 si = vk_struct<VkSubmitInfo2>(VK_STRUCTURE_TYPE_SUBMIT_INFO_2);
    LegacySubmitBatch b;
    si.flags = VK_SUBMIT_PROTECTED_BIT;
    CHECK(translate_submit(si, SubmitCaps{}, b) == Status::unsupported_feature);
    SubmitCaps pc; pc.protected_submit = true;
    CHECK(translate_submit(si, pc, b) == Status::ok);

    si.flags = 0;
    VkSemaphoreSubmitInfo sg = vk_struct<VkSemaphoreSubmitInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO);
    sg.deviceIndex = 1;
    si.signalSemaphoreInfoCount = 1; si.pSignalSemaphoreInfos = &sg;
    CHECK(translate_submit(si, SubmitCaps{}, b) == Status::unsupported_feature);
}

int main() { return t::run_all("sync2"); }
