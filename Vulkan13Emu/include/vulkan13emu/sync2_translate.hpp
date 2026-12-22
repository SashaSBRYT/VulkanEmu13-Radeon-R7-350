#pragma once
// Pure Synchronization2 -> legacy (core 1.0/1.2) translators.
// No loader or driver dependency: everything here is deterministic and unit-tested.
//
// Policy: translation is either exact or a documented *superset* (more
// synchronization than requested, never less). Anything that cannot be
// represented is reported through Status; callers must not silently continue.

#include <vulkan/vulkan.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace v13e::sync2 {

enum class Status {
    ok,
    unsupported_flags,   // bit with no legacy equivalent (e.g. extension bit we cannot express)
    unsupported_pnext,   // unknown struct in a pNext chain
    unsupported_feature, // e.g. protected submit / device index without driver support
    bad_argument
};

const char* to_string(Status s);

// --- flag conversion --------------------------------------------------------

// Spec mapping (VK_KHR_synchronization2): bits 0..31 are value-identical to the
// legacy bits; COPY/RESOLVE/BLIT/CLEAR -> TRANSFER, INDEX_INPUT and
// VERTEX_ATTRIBUTE_INPUT -> VERTEX_INPUT, PRE_RASTERIZATION_SHADERS ->
// {VERTEX,TESS_CTRL,TESS_EVAL,GEOMETRY}. Result may be 0 (== NONE).
std::optional<VkPipelineStageFlags> to_legacy_stage_flags(VkPipelineStageFlags2 flags);

// SHADER_SAMPLED_READ / SHADER_STORAGE_READ -> SHADER_READ,
// SHADER_STORAGE_WRITE -> SHADER_WRITE. Result may be 0 (== NONE).
std::optional<VkAccessFlags> to_legacy_access_flags(VkAccessFlags2 flags);

// Legacy call-level masks must be non-zero: src NONE -> TOP_OF_PIPE,
// dst NONE -> BOTTOM_OF_PIPE (these are the spec's "no-op" stages).
VkPipelineStageFlags normalize_src_stage(VkPipelineStageFlags s);
VkPipelineStageFlags normalize_dst_stage(VkPipelineStageFlags s);

// Single-stage conversion for vkCmdWriteTimestamp2.
std::optional<VkPipelineStageFlagBits> to_legacy_single_stage(VkPipelineStageFlags2 stage);

// ATTACHMENT_OPTIMAL / READ_ONLY_OPTIMAL do not exist in core 1.2.
// `barrier_aspects`: aspects named by the barrier/attachment range.
// `image_aspects`: all aspects of the image's format.
// `separate_ds_layouts`: VkPhysicalDeviceVulkan12Features::separateDepthStencilLayouts.
// Other layouts are returned unchanged.
std::optional<VkImageLayout> to_legacy_layout(VkImageLayout layout,
                                              VkImageAspectFlags barrier_aspects,
                                              VkImageAspectFlags image_aspects,
                                              bool separate_ds_layouts);

// --- dependency info --------------------------------------------------------

struct LayoutContext {
    // Returns all aspects of the image's format, or 0 if the image is unknown.
    std::function<VkImageAspectFlags(VkImage)> image_aspects;
    bool separate_ds_layouts = false;
};

struct LegacyDependency {
    VkPipelineStageFlags src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    VkPipelineStageFlags dst_stage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
    VkDependencyFlags flags = 0;
    std::vector<VkMemoryBarrier> memory;
    std::vector<VkBufferMemoryBarrier> buffer;
    std::vector<VkImageMemoryBarrier> image;
    // Raw union of the sync2 source stages (0 allowed). Needed to reproduce the
    // `stageMask` of vkCmdSetEvent from a dependency info.
    VkPipelineStageFlags raw_src_union = 0;
};

// All barriers of one VkDependencyInfo are merged into ONE legacy dependency:
// stage masks are the union over all barriers (a documented superset), access
// masks stay per barrier. Ownership transfers, layouts and subresource ranges
// are preserved exactly.
Status translate_dependency(const VkDependencyInfo& info, const LayoutContext& ctx,
                            LegacyDependency& out);

// --- queue submit -----------------------------------------------------------

struct LegacySubmitBatch {
    std::vector<VkSemaphore> wait_semaphores;
    std::vector<VkPipelineStageFlags> wait_stages;
    std::vector<uint64_t> wait_values;
    std::vector<VkCommandBuffer> command_buffers;
    std::vector<VkSemaphore> signal_semaphores;
    std::vector<uint64_t> signal_values;
    VkTimelineSemaphoreSubmitInfo timeline{};
    bool use_timeline = false;
};

struct SubmitCaps {
    bool timeline_semaphore = false;
    bool protected_submit = false; // protectedMemory feature enabled
};

// Fills one batch per VkSubmitInfo2. Callers must call finalize() after the
// vector stops growing (the VkSubmitInfo array holds pointers into the batches).
Status translate_submit(const VkSubmitInfo2& info, const SubmitCaps& caps,
                        LegacySubmitBatch& out);

// Builds VkSubmitInfo structs pointing into `batches`. `protected_info` must
// have batches.size() elements and outlive the result.
void build_vk_submit_infos(std::vector<LegacySubmitBatch>& batches,
                           const std::vector<bool>& is_protected,
                           std::vector<VkProtectedSubmitInfo>& protected_info,
                           std::vector<VkSubmitInfo>& out);

} // namespace v13e::sync2
