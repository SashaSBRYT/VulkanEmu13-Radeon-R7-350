#pragma once
// Render pass / framebuffer cache used by the Dynamic Rendering translator.
//
// Render passes are keyed by their full description; framebuffers by the
// render pass *compatibility class* plus the exact views, so passes that differ
// only in load/store ops or layouts share framebuffers (allowed by the spec).
// Framebuffers are purged when any of their views is destroyed.
#include "vulkan13emu/dispatch.hpp"

#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace v13e {

struct RpAttachment {
    VkFormat format = VK_FORMAT_UNDEFINED; // UNDEFINED => unused slot
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    VkAttachmentLoadOp load_op = VK_ATTACHMENT_LOAD_OP_LOAD;
    VkAttachmentStoreOp store_op = VK_ATTACHMENT_STORE_OP_STORE;
    VkAttachmentLoadOp stencil_load_op = VK_ATTACHMENT_LOAD_OP_LOAD;
    VkAttachmentStoreOp stencil_store_op = VK_ATTACHMENT_STORE_OP_STORE;
    VkImageLayout layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    VkImageLayout stencil_layout = VK_IMAGE_LAYOUT_UNDEFINED; // only if separate_stencil
    bool separate_stencil = false;
    // Resolve target (single subpass => ignored for compatibility).
    bool has_resolve = false;
    VkFormat resolve_format = VK_FORMAT_UNDEFINED;
    VkImageLayout resolve_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkResolveModeFlagBits resolve_mode = VK_RESOLVE_MODE_NONE;       // depth (or color: unused)
    VkResolveModeFlagBits stencil_resolve_mode = VK_RESOLVE_MODE_NONE;
};

struct RpDesc {
    uint32_t view_mask = 0;
    std::vector<RpAttachment> colors;
    bool has_ds = false;
    RpAttachment ds;
};

struct RpHandle {
    VkRenderPass pass = VK_NULL_HANDLE;
    uint32_t compat_id = 0;
};

class RenderPassCache {
public:
    // Creates (or returns the cached) render pass. VK_SUCCESS on success.
    VkResult get_render_pass(VkDevice dev, const DeviceDispatch& d, const RpDesc& desc, RpHandle* out);
    // Framebuffer for `views` (layout: colors..., resolves..., ds, ds-resolve; null entries must
    // already be removed by the caller). Width/height/layers as for VkFramebufferCreateInfo.
    VkResult get_framebuffer(VkDevice dev, const DeviceDispatch& d, const RpHandle& rp,
                             const std::vector<VkImageView>& views, uint32_t w, uint32_t h,
                             uint32_t layers, VkFramebuffer* out);
    void on_view_destroyed(VkDevice dev, const DeviceDispatch& d, VkImageView v);
    void destroy_all(VkDevice dev, const DeviceDispatch& d);
    size_t render_pass_count() const;
    size_t framebuffer_count() const;

private:
    mutable std::mutex m_;
    std::unordered_map<std::string, RpHandle> passes_;
    std::unordered_map<std::string, uint32_t> class_ids_; // attachment-structure key -> id
    struct FbEntry {
        VkFramebuffer fb = VK_NULL_HANDLE;
        std::vector<VkImageView> views;
    };
    std::unordered_map<std::string, FbEntry> fbs_;
    std::unordered_map<VkImageView, std::unordered_set<std::string>> fbs_by_view_;
    std::unordered_map<uint32_t, VkRenderPass> first_pass_for_class_;
    uint32_t next_compat_ = 1;
};

} // namespace v13e
