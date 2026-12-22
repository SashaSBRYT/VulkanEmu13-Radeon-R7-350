#include "vulkan13emu/sync2_translate.hpp"
#include "vulkan13emu/vk_util.hpp"

namespace v13e::sync2 {

namespace {

constexpr uint64_t kLow32 = 0xFFFFFFFFull;

// Sync2-only stage bits (>= bit 32) that this translator understands.
constexpr VkPipelineStageFlags2 kHighStageKnown =
    VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_RESOLVE_BIT |
    VK_PIPELINE_STAGE_2_BLIT_BIT | VK_PIPELINE_STAGE_2_CLEAR_BIT |
    VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT |
    VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT |
    VK_PIPELINE_STAGE_2_PRE_RASTERIZATION_SHADERS_BIT;

constexpr VkAccessFlags2 kHighAccessKnown =
    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
    VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;

static_assert((VK_PIPELINE_STAGE_2_TRANSFER_BIT & kLow32) == VK_PIPELINE_STAGE_TRANSFER_BIT,
              "sync2 low bits must equal legacy bits");
static_assert((VK_ACCESS_2_SHADER_WRITE_BIT & kLow32) == VK_ACCESS_SHADER_WRITE_BIT,
              "sync2 low bits must equal legacy bits");

struct StageAccumulator {
    VkPipelineStageFlags src = 0, dst = 0;
};

Status add_stage(VkPipelineStageFlags2 f, VkPipelineStageFlags& acc) {
    auto v = to_legacy_stage_flags(f);
    if (!v) return Status::unsupported_flags;
    acc |= *v;
    return Status::ok;
}

bool pnext_is_null_or_sample_locations(const void* p) {
    if (!p) return true;
    auto* s = static_cast<const VkBaseInStructure*>(p);
    return s->sType == VK_STRUCTURE_TYPE_SAMPLE_LOCATIONS_INFO_EXT && s->pNext == nullptr;
}

} // namespace

const char* to_string(Status s) {
    switch (s) {
    case Status::ok: return "ok";
    case Status::unsupported_flags: return "unsupported_flags";
    case Status::unsupported_pnext: return "unsupported_pnext";
    case Status::unsupported_feature: return "unsupported_feature";
    case Status::bad_argument: return "bad_argument";
    }
    return "?";
}

std::optional<VkPipelineStageFlags> to_legacy_stage_flags(VkPipelineStageFlags2 flags) {
    if ((flags & ~kLow32 & ~kHighStageKnown) != 0) return std::nullopt;
    VkPipelineStageFlags out = static_cast<VkPipelineStageFlags>(flags & kLow32);
    if (flags & (VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_RESOLVE_BIT |
                 VK_PIPELINE_STAGE_2_BLIT_BIT | VK_PIPELINE_STAGE_2_CLEAR_BIT))
        out |= VK_PIPELINE_STAGE_TRANSFER_BIT;
    if (flags & (VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT | VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT))
        out |= VK_PIPELINE_STAGE_VERTEX_INPUT_BIT;
    if (flags & VK_PIPELINE_STAGE_2_PRE_RASTERIZATION_SHADERS_BIT)
        out |= VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
               VK_PIPELINE_STAGE_TESSELLATION_CONTROL_SHADER_BIT |
               VK_PIPELINE_STAGE_TESSELLATION_EVALUATION_SHADER_BIT |
               VK_PIPELINE_STAGE_GEOMETRY_SHADER_BIT;
    return out;
}

std::optional<VkAccessFlags> to_legacy_access_flags(VkAccessFlags2 flags) {
    if ((flags & ~kLow32 & ~kHighAccessKnown) != 0) return std::nullopt;
    VkAccessFlags out = static_cast<VkAccessFlags>(flags & kLow32);
    if (flags & (VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT))
        out |= VK_ACCESS_SHADER_READ_BIT;
    if (flags & VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT) out |= VK_ACCESS_SHADER_WRITE_BIT;
    return out;
}

VkPipelineStageFlags normalize_src_stage(VkPipelineStageFlags s) {
    return s ? s : static_cast<VkPipelineStageFlags>(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
}
VkPipelineStageFlags normalize_dst_stage(VkPipelineStageFlags s) {
    return s ? s : static_cast<VkPipelineStageFlags>(VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
}

std::optional<VkPipelineStageFlagBits> to_legacy_single_stage(VkPipelineStageFlags2 stage) {
    // vkCmdWriteTimestamp2 requires exactly one stage bit (NONE is invalid).
    if (stage == 0 || (stage & (stage - 1)) != 0) return std::nullopt;
    auto v = to_legacy_stage_flags(stage);
    if (!v || *v == 0 || (*v & (*v - 1)) != 0) {
        // PRE_RASTERIZATION_SHADERS expands to several legacy bits and has no
        // single-bit equivalent; the timestamp is conservatively taken at the
        // end of all prior work.
        if (v && stage == VK_PIPELINE_STAGE_2_PRE_RASTERIZATION_SHADERS_BIT)
            return VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        return std::nullopt;
    }
    return static_cast<VkPipelineStageFlagBits>(*v);
}

std::optional<VkImageLayout> to_legacy_layout(VkImageLayout layout,
                                              VkImageAspectFlags barrier_aspects,
                                              VkImageAspectFlags image_aspects,
                                              bool separate_ds) {
    const bool att = layout == VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
    const bool ro = layout == VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;
    if (!att && !ro) return layout;

    constexpr VkImageAspectFlags ds = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    if (barrier_aspects & VK_IMAGE_ASPECT_COLOR_BIT)
        return att ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL
                   : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    const VkImageAspectFlags b = barrier_aspects & ds;
    if (b == 0) return std::nullopt;

    const VkImageLayout ds_layout = att ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                                        : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    // Both aspects, or a depth-only/stencil-only *format*: the combined layout is exact.
    if (b == ds || (image_aspects != 0 && (image_aspects & ds) == b)) return ds_layout;
    if (!separate_ds) return ds_layout; // driver validates; app cannot legally do better
    if (b == VK_IMAGE_ASPECT_DEPTH_BIT)
        return att ? VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL;
    return att ? VK_IMAGE_LAYOUT_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_STENCIL_READ_ONLY_OPTIMAL;
}

Status translate_dependency(const VkDependencyInfo& info, const LayoutContext& ctx,
                            LegacyDependency& out) {
    out = LegacyDependency{};
    out.flags = info.dependencyFlags;
    StageAccumulator st;
    VkPipelineStageFlags raw_src = 0;

    auto stages = [&](VkPipelineStageFlags2 s, VkPipelineStageFlags2 d) {
        Status r = add_stage(s, st.src);
        if (r != Status::ok) return r;
        return add_stage(d, st.dst);
    };

    if ((info.memoryBarrierCount && !info.pMemoryBarriers) ||
        (info.bufferMemoryBarrierCount && !info.pBufferMemoryBarriers) ||
        (info.imageMemoryBarrierCount && !info.pImageMemoryBarriers))
        return Status::bad_argument;

    for (uint32_t i = 0; i < info.memoryBarrierCount; ++i) {
        const auto& b = info.pMemoryBarriers[i];
        if (b.pNext) return Status::unsupported_pnext;
        auto sa = to_legacy_access_flags(b.srcAccessMask);
        auto da = to_legacy_access_flags(b.dstAccessMask);
        if (!sa || !da) return Status::unsupported_flags;
        if (Status r = stages(b.srcStageMask, b.dstStageMask); r != Status::ok) return r;
        raw_src |= *to_legacy_stage_flags(b.srcStageMask);
        VkMemoryBarrier m{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, *sa, *da};
        out.memory.push_back(m);
    }

    for (uint32_t i = 0; i < info.bufferMemoryBarrierCount; ++i) {
        const auto& b = info.pBufferMemoryBarriers[i];
        if (b.pNext) return Status::unsupported_pnext;
        auto sa = to_legacy_access_flags(b.srcAccessMask);
        auto da = to_legacy_access_flags(b.dstAccessMask);
        if (!sa || !da) return Status::unsupported_flags;
        if (Status r = stages(b.srcStageMask, b.dstStageMask); r != Status::ok) return r;
        raw_src |= *to_legacy_stage_flags(b.srcStageMask);
        VkBufferMemoryBarrier m{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, nullptr, *sa, *da,
                                b.srcQueueFamilyIndex, b.dstQueueFamilyIndex, b.buffer,
                                b.offset, b.size};
        out.buffer.push_back(m);
    }

    for (uint32_t i = 0; i < info.imageMemoryBarrierCount; ++i) {
        const auto& b = info.pImageMemoryBarriers[i];
        if (!pnext_is_null_or_sample_locations(b.pNext)) return Status::unsupported_pnext;
        auto sa = to_legacy_access_flags(b.srcAccessMask);
        auto da = to_legacy_access_flags(b.dstAccessMask);
        if (!sa || !da) return Status::unsupported_flags;
        if (Status r = stages(b.srcStageMask, b.dstStageMask); r != Status::ok) return r;
        raw_src |= *to_legacy_stage_flags(b.srcStageMask);

        const VkImageAspectFlags image_aspects = ctx.image_aspects ? ctx.image_aspects(b.image) : 0;
        auto ol = to_legacy_layout(b.oldLayout, b.subresourceRange.aspectMask, image_aspects,
                                   ctx.separate_ds_layouts);
        auto nl = to_legacy_layout(b.newLayout, b.subresourceRange.aspectMask, image_aspects,
                                   ctx.separate_ds_layouts);
        if (!ol || !nl) return Status::unsupported_feature;

        VkImageMemoryBarrier m{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, b.pNext, *sa, *da, *ol, *nl,
                               b.srcQueueFamilyIndex, b.dstQueueFamilyIndex, b.image,
                               b.subresourceRange};
        out.image.push_back(m);
    }

    out.raw_src_union = raw_src;
    out.src_stage = normalize_src_stage(st.src);
    out.dst_stage = normalize_dst_stage(st.dst);
    return Status::ok;
}

Status translate_submit(const VkSubmitInfo2& info, const SubmitCaps& caps, LegacySubmitBatch& out) {
    out = LegacySubmitBatch{};
    if (info.pNext) return Status::unsupported_pnext;
    if (info.flags & ~static_cast<VkSubmitFlags>(VK_SUBMIT_PROTECTED_BIT))
        return Status::unsupported_flags;
    if ((info.flags & VK_SUBMIT_PROTECTED_BIT) && !caps.protected_submit)
        return Status::unsupported_feature;
    if ((info.waitSemaphoreInfoCount && !info.pWaitSemaphoreInfos) ||
        (info.commandBufferInfoCount && !info.pCommandBufferInfos) ||
        (info.signalSemaphoreInfoCount && !info.pSignalSemaphoreInfos))
        return Status::bad_argument;

    bool any_value = false;
    for (uint32_t i = 0; i < info.waitSemaphoreInfoCount; ++i) {
        const auto& w = info.pWaitSemaphoreInfos[i];
        if (w.pNext) return Status::unsupported_pnext;
        if (w.deviceIndex != 0) return Status::unsupported_feature; // device groups unsupported
        auto st = to_legacy_stage_flags(w.stageMask);
        if (!st) return Status::unsupported_flags;
        out.wait_semaphores.push_back(w.semaphore);
        // NONE is not representable in the legacy wait mask; ALL_COMMANDS is a superset.
        out.wait_stages.push_back(*st ? *st : static_cast<VkPipelineStageFlags>(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT));
        out.wait_values.push_back(w.value);
        any_value |= w.value != 0;
    }
    for (uint32_t i = 0; i < info.commandBufferInfoCount; ++i) {
        const auto& c = info.pCommandBufferInfos[i];
        if (c.pNext) return Status::unsupported_pnext;
        if (c.deviceMask > 1) return Status::unsupported_feature;
        out.command_buffers.push_back(c.commandBuffer);
    }
    for (uint32_t i = 0; i < info.signalSemaphoreInfoCount; ++i) {
        const auto& s = info.pSignalSemaphoreInfos[i];
        if (s.pNext) return Status::unsupported_pnext;
        if (s.deviceIndex != 0) return Status::unsupported_feature;
        if (!to_legacy_stage_flags(s.stageMask)) return Status::unsupported_flags;
        out.signal_semaphores.push_back(s.semaphore);
        out.signal_values.push_back(s.value);
        any_value |= s.value != 0;
    }
    // Binary semaphores ignore the value, so timeline info is only required
    // (and only legal) when the driver exposes timeline semaphores.
    out.use_timeline = caps.timeline_semaphore &&
                       (!out.wait_semaphores.empty() || !out.signal_semaphores.empty());
    if (any_value && !caps.timeline_semaphore) return Status::unsupported_feature;
    return Status::ok;
}

void build_vk_submit_infos(std::vector<LegacySubmitBatch>& batches,
                           const std::vector<bool>& is_protected,
                           std::vector<VkProtectedSubmitInfo>& protected_info,
                           std::vector<VkSubmitInfo>& out) {
    out.clear();
    auto prot_tpl = vk_struct<VkProtectedSubmitInfo>(VK_STRUCTURE_TYPE_PROTECTED_SUBMIT_INFO);
    prot_tpl.protectedSubmit = VK_TRUE;
    protected_info.assign(batches.size(), prot_tpl);
    out.reserve(batches.size());
    for (size_t i = 0; i < batches.size(); ++i) {
        auto& b = batches[i];
        b.timeline = vk_struct<VkTimelineSemaphoreSubmitInfo>(VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO);
        b.timeline.waitSemaphoreValueCount = static_cast<uint32_t>(b.wait_values.size());
        b.timeline.pWaitSemaphoreValues = b.wait_values.data();
        b.timeline.signalSemaphoreValueCount = static_cast<uint32_t>(b.signal_values.size());
        b.timeline.pSignalSemaphoreValues = b.signal_values.data();

        const void* next = b.use_timeline ? static_cast<const void*>(&b.timeline) : nullptr;
        const bool prot = i < is_protected.size() && is_protected[i];
        if (prot) {
            protected_info[i].pNext = next;
            next = &protected_info[i];
        }
        auto s = vk_struct<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
        s.pNext = next;
        s.waitSemaphoreCount = static_cast<uint32_t>(b.wait_semaphores.size());
        s.pWaitSemaphores = b.wait_semaphores.data();
        s.pWaitDstStageMask = b.wait_stages.data();
        s.commandBufferCount = static_cast<uint32_t>(b.command_buffers.size());
        s.pCommandBuffers = b.command_buffers.data();
        s.signalSemaphoreCount = static_cast<uint32_t>(b.signal_semaphores.size());
        s.pSignalSemaphores = b.signal_semaphores.data();
        out.push_back(s);
    }
}

} // namespace v13e::sync2
