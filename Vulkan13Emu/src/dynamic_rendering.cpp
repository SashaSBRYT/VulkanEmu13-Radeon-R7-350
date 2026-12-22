// VK_KHR_dynamic_rendering emulation on top of VkRenderPass2 + VkFramebuffer.
//
//  * Pipelines created with renderPass == NULL get a *compatible* single-subpass
//    render pass (same attachment formats / sample counts / view mask).
//  * vkCmdBeginRendering builds (or fetches from the cache) a render pass whose
//    load/store ops and layouts mirror VkRenderingInfo and a framebuffer for the
//    views, then calls vkCmdBeginRenderPass. initialLayout == finalLayout ==
//    subpass layout, so the render pass never transitions anything: the
//    application's own barriers stay in charge, as with dynamic rendering.
//  * Anything that cannot be mapped exactly is rejected (sticky command buffer
//    error reported by vkEndCommandBuffer) instead of being approximated.
#include "vulkan13emu/hooks.hpp"
#include "vulkan13emu/log.hpp"
#include "vulkan13emu/vk_util.hpp"

#include <algorithm>

namespace v13e {
namespace {

// Values from VK_KHR_dynamic_rendering / VK_EXT_load_store_op_none that the core 1.2
// enums do not contain.
constexpr int kStoreOpNone = 1000301000;
constexpr int kLoadOpNone = 1000400000;

VkAttachmentLoadOp map_load(VkAttachmentLoadOp op) {
    if (static_cast<int>(op) == kLoadOpNone) return VK_ATTACHMENT_LOAD_OP_LOAD; // preserves contents: superset
    return op;
}
VkAttachmentStoreOp map_store(VkAttachmentStoreOp op) {
    if (static_cast<int>(op) == kStoreOpNone) return VK_ATTACHMENT_STORE_OP_STORE; // writes back unchanged data
    return op;
}

bool is_combined_ds_layout(VkImageLayout l) {
    return l == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL ||
           l == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL || l == VK_IMAGE_LAYOUT_GENERAL;
}

// A reason string (static) on failure.
struct Fail {
    const char* why = nullptr;
    explicit operator bool() const { return why != nullptr; }
};

constexpr VkRenderingFlags kSuspendResume = VK_RENDERING_SUSPENDING_BIT | VK_RENDERING_RESUMING_BIT;

// Render pass description for pipelines / secondary command buffers (compatibility only).
RpDesc compat_desc(uint32_t view_mask, uint32_t color_count, const VkFormat* color_formats,
                   VkFormat depth_fmt, VkFormat stencil_fmt, VkSampleCountFlagBits samples) {
    RpDesc d;
    d.view_mask = view_mask;
    for (uint32_t i = 0; i < color_count; ++i) {
        RpAttachment a;
        a.format = color_formats ? color_formats[i] : VK_FORMAT_UNDEFINED;
        a.samples = samples;
        a.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        d.colors.push_back(a);
    }
    const VkFormat ds = depth_fmt != VK_FORMAT_UNDEFINED ? depth_fmt : stencil_fmt;
    if (ds != VK_FORMAT_UNDEFINED) {
        d.has_ds = true;
        d.ds.format = ds;
        d.ds.samples = samples;
        d.ds.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    }
    return d;
}

} // namespace

// ----------------------------------------------------------------------------
// Secondary command buffers
// ----------------------------------------------------------------------------
VkResult dyn_prepare_begin_info(DeviceCtx& dev, VkCommandBuffer, const VkCommandBufferBeginInfo* in,
                                VkCommandBufferBeginInfo* out_bi, VkCommandBufferInheritanceInfo* out_ii,
                                bool* used) {
    *used = false;
    if (!in || !(in->flags & VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT) || !in->pInheritanceInfo) return VK_SUCCESS;
    const auto* ri = find_in_chain<VkCommandBufferInheritanceRenderingInfo>(
        in->pInheritanceInfo->pNext, VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO);
    if (!ri || in->pInheritanceInfo->renderPass != VK_NULL_HANDLE) return VK_SUCCESS;

    if (ri->flags & kSuspendResume) return VK_ERROR_FEATURE_NOT_PRESENT;
    if (ri->viewMask && !dev.en.multiview) return VK_ERROR_FEATURE_NOT_PRESENT;
    RpDesc desc = compat_desc(ri->viewMask, ri->colorAttachmentCount, ri->pColorAttachmentFormats,
                              ri->depthAttachmentFormat, ri->stencilAttachmentFormat, ri->rasterizationSamples);
    RpHandle rp;
    if (VkResult r = dev.rp_cache.get_render_pass(dev.device, dev.d, desc, &rp); r != VK_SUCCESS) return r;

    *out_ii = *in->pInheritanceInfo;
    out_ii->renderPass = rp.pass;
    out_ii->subpass = 0;
    out_ii->framebuffer = VK_NULL_HANDLE; // allowed; the framebuffer comes from the primary's render pass
    *out_bi = *in;
    out_bi->pInheritanceInfo = out_ii;
    *used = true;
    return VK_SUCCESS;
}

namespace hooks {

// ----------------------------------------------------------------------------
// Pipelines
// ----------------------------------------------------------------------------
VkResult VKAPI_CALL CreateGraphicsPipelines(VkDevice device, VkPipelineCache cache, uint32_t count,
                                            const VkGraphicsPipelineCreateInfo* infos,
                                            const VkAllocationCallbacks* a, VkPipeline* pipelines) {
    DeviceCtx* dev = Registry::get().device_for(device);
    bool any = false;
    for (uint32_t i = 0; i < count; ++i) any |= infos[i].renderPass == VK_NULL_HANDLE;
    if (!any) return dev->d.CreateGraphicsPipelines(device, cache, count, infos, a, pipelines);

    std::vector<VkGraphicsPipelineCreateInfo> copy(infos, infos + count);
    for (uint32_t i = 0; i < count; ++i) {
        auto& ci = copy[i];
        if (ci.renderPass != VK_NULL_HANDLE) continue;
        const auto* ri = find_in_chain<VkPipelineRenderingCreateInfo>(ci.pNext, VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO);
        if (ci.flags & VK_PIPELINE_CREATE_LIBRARY_BIT_KHR) {
            V13E_ERROR("vkCreateGraphicsPipelines: pipeline libraries are not supported");
            for (uint32_t k = 0; k < count; ++k) pipelines[k] = VK_NULL_HANDLE;
            return VK_ERROR_FEATURE_NOT_PRESENT;
        }
        VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
        if (ci.pMultisampleState) samples = ci.pMultisampleState->rasterizationSamples;
        RpDesc desc;
        if (ri) {
            if (ri->viewMask && !dev->en.multiview) {
                V13E_ERROR("pipeline viewMask requires the multiview feature");
                for (uint32_t k = 0; k < count; ++k) pipelines[k] = VK_NULL_HANDLE;
                return VK_ERROR_FEATURE_NOT_PRESENT;
            }
            desc = compat_desc(ri->viewMask, ri->colorAttachmentCount, ri->pColorAttachmentFormats,
                               ri->depthAttachmentFormat, ri->stencilAttachmentFormat, samples);
        } // else: attachment-less rendering -> empty description
        RpHandle rp;
        if (VkResult r = dev->rp_cache.get_render_pass(device, dev->d, desc, &rp); r != VK_SUCCESS) {
            for (uint32_t k = 0; k < count; ++k) pipelines[k] = VK_NULL_HANDLE;
            return r;
        }
        ci.renderPass = rp.pass;
        ci.subpass = 0;
        // VkPipelineRenderingCreateInfo stays in the chain: it is ignored when renderPass is set.
    }
    return dev->d.CreateGraphicsPipelines(device, cache, count, copy.data(), a, pipelines);
}

// ----------------------------------------------------------------------------
// vkCmdBeginRendering / vkCmdEndRendering
// ----------------------------------------------------------------------------
namespace {

struct Built {
    RpDesc desc;
    std::vector<VkImageView> views;
    std::vector<VkClearValue> clears;
    uint32_t width = 0, height = 0, layers = 1;
};

std::optional<VkImageLayout> layout_for(DeviceCtx& dev, VkImageLayout l, VkImageAspectFlags aspect, VkImageAspectFlags fmt_aspects) {
    return sync2::to_legacy_layout(l, aspect, fmt_aspects, dev.en.separate_ds_layouts);
}

bool resolve_mode_ok_color(VkResolveModeFlagBits m) {
    return m == VK_RESOLVE_MODE_AVERAGE_BIT || m == VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;
}

Fail build_rendering(DeviceCtx& dev, const VkRenderingInfo& info, Built& b) {
    if (info.flags & ~static_cast<VkRenderingFlags>(VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT | kSuspendResume))
        return {"unsupported VkRenderingFlags"};
    if (info.flags & kSuspendResume)
        return {"suspending/resuming render passes cannot be expressed with VkRenderPass"};
    if (info.pNext) return {"pNext on VkRenderingInfo (shading rate / density map / device group / ...) is not supported"};
    if (info.viewMask && !dev.en.multiview) return {"viewMask requires the multiview feature"};
    if (info.colorAttachmentCount && !info.pColorAttachments) return {"null pColorAttachments"};
    if (info.renderArea.offset.x < 0 || info.renderArea.offset.y < 0) return {"negative render area offset"};

    // Smallest attachment extent. Sizing the framebuffer to the images (not to renderArea) keeps
    // one cached framebuffer per set of views even if the application changes renderArea each frame.
    VkExtent2D images{UINT32_MAX, UINT32_MAX};
    bool all_known = true;
    auto fit = [&](const ViewInfo& v) {
        if (!v.extent.width || !v.extent.height) { all_known = false; return; }
        images.width = std::min(images.width, v.extent.width);
        images.height = std::min(images.height, v.extent.height);
    };

    b.desc.view_mask = info.viewMask;
    std::vector<VkImageView> resolve_views;
    std::vector<VkClearValue> color_clears, resolve_clears_unused;

    // ---- color ----
    for (uint32_t i = 0; i < info.colorAttachmentCount; ++i) {
        const auto& att = info.pColorAttachments[i];
        RpAttachment ra;
        VkClearValue cv{};
        if (att.pNext) return {"pNext on VkRenderingAttachmentInfo is not supported"};
        if (att.imageView == VK_NULL_HANDLE) {
            b.desc.colors.push_back(ra); // format UNDEFINED -> unused slot
            color_clears.push_back(cv);
            continue;
        }
        auto v = dev.res.view(att.imageView);
        if (!v) return {"color attachment view is unknown to the layer"};
        fit(*v);
        ra.format = v->format;
        ra.samples = v->samples;
        ra.load_op = map_load(att.loadOp);
        ra.store_op = map_store(att.storeOp);
        auto lay = layout_for(dev, att.imageLayout, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
        if (!lay) return {"unsupported color attachment layout"};
        ra.layout = *lay;
        cv = att.clearValue;
        if (att.resolveMode != VK_RESOLVE_MODE_NONE) {
            if (!att.resolveImageView) return {"resolveMode set without resolveImageView"};
            if (!resolve_mode_ok_color(att.resolveMode)) return {"color resolve mode other than AVERAGE/SAMPLE_ZERO is not supported"};
            auto rv = dev.res.view(att.resolveImageView);
            if (!rv) return {"color resolve view is unknown to the layer"};
            fit(*rv);
            auto rl = layout_for(dev, att.resolveImageLayout, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
            if (!rl) return {"unsupported color resolve layout"};
            ra.has_resolve = true;
            ra.resolve_format = rv->format;
            ra.resolve_layout = *rl;
            resolve_views.push_back(att.imageView == VK_NULL_HANDLE ? VK_NULL_HANDLE : att.resolveImageView);
        }
        b.desc.colors.push_back(ra);
        color_clears.push_back(cv);
        b.views.push_back(att.imageView);
    }
    // Framebuffer order: colors, color resolves, ds, ds resolve (same as the render pass builder).
    for (auto rv : resolve_views) b.views.push_back(rv);

    // clear values are indexed by *render pass attachment*: colors first (only used slots), ...
    for (uint32_t i = 0; i < b.desc.colors.size(); ++i)
        if (b.desc.colors[i].format != VK_FORMAT_UNDEFINED) b.clears.push_back(color_clears[i]);
    for (auto& c : b.desc.colors) if (c.has_resolve) b.clears.push_back(VkClearValue{});

    // ---- depth / stencil ----
    const VkRenderingAttachmentInfo* dp = info.pDepthAttachment;
    const VkRenderingAttachmentInfo* sp = info.pStencilAttachment;
    const bool d_on = dp && dp->imageView, s_on = sp && sp->imageView;
    if ((dp && dp->pNext) || (sp && sp->pNext)) return {"pNext on VkRenderingAttachmentInfo is not supported"};
    if (d_on || s_on) {
        if (d_on && s_on && dp->imageView != sp->imageView)
            return {"different depth and stencil views are not supported"};
        const VkImageView dsv = d_on ? dp->imageView : sp->imageView;
        auto v = dev.res.view(dsv);
        if (!v) return {"depth/stencil view is unknown to the layer"};
        fit(*v);
        const VkImageAspectFlags fa = aspects_for_format(v->format);
        const bool combined = (fa & VK_IMAGE_ASPECT_DEPTH_BIT) && (fa & VK_IMAGE_ASPECT_STENCIL_BIT);

        RpAttachment& a = b.desc.ds;
        b.desc.has_ds = true;
        a.format = v->format;
        a.samples = v->samples;
        a.load_op = d_on ? map_load(dp->loadOp) : VK_ATTACHMENT_LOAD_OP_LOAD;
        a.store_op = d_on ? map_store(dp->storeOp) : VK_ATTACHMENT_STORE_OP_STORE;
        a.stencil_load_op = s_on ? map_load(sp->loadOp) : VK_ATTACHMENT_LOAD_OP_LOAD;
        a.stencil_store_op = s_on ? map_store(sp->storeOp) : VK_ATTACHMENT_STORE_OP_STORE;

        std::optional<VkImageLayout> ld, ls;
        if (d_on) { ld = layout_for(dev, dp->imageLayout, VK_IMAGE_ASPECT_DEPTH_BIT, fa); if (!ld) return {"unsupported depth layout"}; }
        if (s_on) { ls = layout_for(dev, sp->imageLayout, VK_IMAGE_ASPECT_STENCIL_BIT, fa); if (!ls) return {"unsupported stencil layout"}; }
        if (d_on && s_on) {
            a.layout = *ld;
            if (*ld != *ls) {
                if (!dev.en.separate_ds_layouts) return {"different depth/stencil layouts need separateDepthStencilLayouts"};
                a.separate_stencil = true;
                a.stencil_layout = *ls;
            }
        } else {
            const VkImageLayout only = d_on ? *ld : *ls;
            // The untouched aspect of a combined format must be assumed to share the layout.
            if (combined && !is_combined_ds_layout(only))
                return {"single-aspect attachment of a combined depth/stencil format needs a combined layout"};
            a.layout = only;
        }

        VkClearValue cv{};
        if (d_on) cv.depthStencil.depth = dp->clearValue.depthStencil.depth;
        if (s_on) cv.depthStencil.stencil = sp->clearValue.depthStencil.stencil;
        b.views.push_back(dsv);

        // depth/stencil resolve
        const VkResolveModeFlagBits dm = d_on ? dp->resolveMode : VK_RESOLVE_MODE_NONE;
        const VkResolveModeFlagBits sm = s_on ? sp->resolveMode : VK_RESOLVE_MODE_NONE;
        if (dm != VK_RESOLVE_MODE_NONE || sm != VK_RESOLVE_MODE_NONE) {
            const VkImageView rv_d = (d_on && dm) ? dp->resolveImageView : VK_NULL_HANDLE;
            const VkImageView rv_s = (s_on && sm) ? sp->resolveImageView : VK_NULL_HANDLE;
            if ((dm && !rv_d) || (sm && !rv_s)) return {"resolveMode set without resolveImageView"};
            if (rv_d && rv_s && rv_d != rv_s) return {"different depth and stencil resolve views are not supported"};
            if (dm && !(dev.caps().depth_resolve_modes & dm)) return {"depth resolve mode not supported by the driver"};
            if (sm && !(dev.caps().stencil_resolve_modes & sm)) return {"stencil resolve mode not supported by the driver"};
            if (dm && sm && dm != sm && !dev.caps().independent_resolve) return {"different depth/stencil resolve modes not supported by the driver"};
            if ((!dm || !sm) && combined && !dev.caps().independent_resolve_none && !dev.caps().independent_resolve)
                return {"resolving only one aspect of a depth/stencil attachment is not supported by the driver"};
            const VkImageView rv = rv_d ? rv_d : rv_s;
            auto rvi = dev.res.view(rv);
            if (!rvi) return {"depth/stencil resolve view is unknown to the layer"};
            fit(*rvi);
            auto rl = layout_for(dev, rv_d ? dp->resolveImageLayout : sp->resolveImageLayout,
                                 rv_d ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_STENCIL_BIT, fa);
            if (!rl) return {"unsupported depth/stencil resolve layout"};
            a.has_resolve = true;
            a.resolve_format = rvi->format;
            a.resolve_layout = *rl;
            a.resolve_mode = dm;
            a.stencil_resolve_mode = sm;
            b.views.push_back(rv);
        }
        b.clears.push_back(cv);
        if (a.has_resolve) b.clears.push_back(VkClearValue{});
    }

    b.width = info.renderArea.offset.x + info.renderArea.extent.width;
    b.height = info.renderArea.offset.y + info.renderArea.extent.height;
    b.layers = info.viewMask ? 1 : info.layerCount; // multiview render passes require layers == 1
    if (b.width == 0 || b.height == 0 || b.layers == 0) return {"empty render area / layerCount"};
    if (!b.views.empty() && all_known && images.width >= b.width && images.height >= b.height) {
        b.width = images.width;
        b.height = images.height;
    }
    return {};
}

} // namespace

void VKAPI_CALL CmdBeginRendering(VkCommandBuffer cb, const VkRenderingInfo* info) {
    DeviceCtx* dev = Registry::get().device_for(cb);
    if (!dev) return;
    auto rec = dev->cbs.get(cb);
    if (!rec) { V13E_ERROR("vkCmdBeginRendering: unknown command buffer"); return; }
    if (!info) { fail_cb(*dev, cb, VK_ERROR_UNKNOWN, "vkCmdBeginRendering: null info"); return; }
    if (rec->level != VK_COMMAND_BUFFER_LEVEL_PRIMARY) {
        fail_cb(*dev, cb, VK_ERROR_FEATURE_NOT_PRESENT,
                "vkCmdBeginRendering inside a secondary command buffer cannot be emulated (vkCmdBeginRenderPass is primary-only)");
        return;
    }
    if (rec->dyn.in_rendering) { fail_cb(*dev, cb, VK_ERROR_UNKNOWN, "vkCmdBeginRendering: already inside a rendering instance"); return; }

    Built b;
    if (Fail f = build_rendering(*dev, *info, b)) { fail_cb(*dev, cb, VK_ERROR_FEATURE_NOT_PRESENT, f.why); return; }

    RpHandle rp;
    if (VkResult r = dev->rp_cache.get_render_pass(dev->device, dev->d, b.desc, &rp); r != VK_SUCCESS) {
        fail_cb(*dev, cb, r, "vkCmdBeginRendering: cannot create render pass"); return;
    }
    VkFramebuffer fb = VK_NULL_HANDLE;
    if (VkResult r = dev->rp_cache.get_framebuffer(dev->device, dev->d, rp, b.views, b.width, b.height, b.layers, &fb); r != VK_SUCCESS) {
        fail_cb(*dev, cb, r, "vkCmdBeginRendering: cannot create framebuffer"); return;
    }

    auto bi = vk_struct<VkRenderPassBeginInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO);
    bi.renderPass = rp.pass;
    bi.framebuffer = fb;
    bi.renderArea = info->renderArea;
    bi.clearValueCount = static_cast<uint32_t>(b.clears.size());
    bi.pClearValues = b.clears.empty() ? nullptr : b.clears.data();
    const bool secondary = (info->flags & VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT) != 0;
    dev->d.CmdBeginRenderPass(cb, &bi, secondary ? VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS : VK_SUBPASS_CONTENTS_INLINE);

    rec->dyn.in_rendering = true;
    rec->dyn.render_pass = rp.pass;
    rec->dyn.secondary_contents = secondary;
    ++rec->dyn.begins;
}

void VKAPI_CALL CmdEndRendering(VkCommandBuffer cb) {
    DeviceCtx* dev = Registry::get().device_for(cb);
    if (!dev) return;
    auto rec = dev->cbs.get(cb);
    if (!rec || !rec->dyn.in_rendering) { fail_cb(*dev, cb, VK_ERROR_UNKNOWN, "vkCmdEndRendering without matching vkCmdBeginRendering"); return; }
    dev->d.CmdEndRenderPass(cb);
    rec->dyn.in_rendering = false;
}

} // namespace hooks
} // namespace v13e
