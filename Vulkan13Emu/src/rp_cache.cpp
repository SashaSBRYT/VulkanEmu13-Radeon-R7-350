#include "vulkan13emu/rp_cache.hpp"

#include "vulkan13emu/log.hpp"
#include "vulkan13emu/vk_util.hpp"

#include <cstring>
#include <type_traits>

namespace v13e {
namespace {

template <class T>
void put(std::string& s, const T& v) {
    static_assert(std::is_trivially_copyable_v<T>);
    s.append(reinterpret_cast<const char*>(&v), sizeof v);
}

template <class H>
uint64_t handle_u64(H h) {
    if constexpr (std::is_pointer_v<H>) return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(h));
    else return static_cast<uint64_t>(h);
}

// Attachment *structure*: what a framebuffer's attachment list looks like.
void put_structure(std::string& s, const RpAttachment& a) {
    put(s, static_cast<uint32_t>(a.format));
    put(s, static_cast<uint32_t>(a.samples));
    put(s, a.has_resolve);
    put(s, static_cast<uint32_t>(a.resolve_format));
}

std::string structure_key(const RpDesc& d) {
    std::string s;
    put(s, d.view_mask);
    put(s, static_cast<uint32_t>(d.colors.size()));
    for (auto& c : d.colors) put_structure(s, c);
    put(s, d.has_ds);
    if (d.has_ds) put_structure(s, d.ds);
    return s;
}

void put_full(std::string& s, const RpAttachment& a) {
    put_structure(s, a);
    put(s, static_cast<uint32_t>(a.load_op));
    put(s, static_cast<uint32_t>(a.store_op));
    put(s, static_cast<uint32_t>(a.stencil_load_op));
    put(s, static_cast<uint32_t>(a.stencil_store_op));
    put(s, static_cast<uint32_t>(a.layout));
    put(s, static_cast<uint32_t>(a.stencil_layout));
    put(s, a.separate_stencil);
    put(s, static_cast<uint32_t>(a.resolve_layout));
    put(s, static_cast<uint32_t>(a.resolve_mode));
    put(s, static_cast<uint32_t>(a.stencil_resolve_mode));
}

std::string full_key(const RpDesc& d) {
    std::string s = structure_key(d);
    for (auto& c : d.colors) put_full(s, c);
    if (d.has_ds) put_full(s, d.ds);
    return s;
}

// Holds every array the VkRenderPassCreateInfo2 points to.
struct Build {
    std::vector<VkAttachmentDescription2> att;
    std::vector<VkAttachmentDescriptionStencilLayout> att_stencil; // reserved up-front: pointers stay valid
    std::vector<VkAttachmentReference2> color_refs, resolve_refs;
    std::vector<VkAttachmentReferenceStencilLayout> ref_stencil;
    VkAttachmentReference2 ds_ref{};
    VkAttachmentReference2 ds_resolve_ref{};
    VkSubpassDescriptionDepthStencilResolve ds_resolve{};
    VkSubpassDescription2 sub{};
    VkRenderPassCreateInfo2 ci{};
};

VkAttachmentReference2 make_ref(uint32_t idx, VkImageLayout layout) {
    auto r = vk_struct<VkAttachmentReference2>(VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2);
    r.attachment = idx;
    r.layout = layout;
    return r;
}

uint32_t add_attachment(Build& b, VkFormat fmt, VkSampleCountFlagBits samples, VkAttachmentLoadOp lo,
                        VkAttachmentStoreOp so, VkAttachmentLoadOp slo, VkAttachmentStoreOp sso,
                        VkImageLayout layout, bool separate_stencil, VkImageLayout stencil_layout) {
    auto a = vk_struct<VkAttachmentDescription2>(VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2);
    a.format = fmt;
    a.samples = samples;
    a.loadOp = lo; a.storeOp = so; a.stencilLoadOp = slo; a.stencilStoreOp = sso;
    a.initialLayout = layout; a.finalLayout = layout;
    if (separate_stencil) {
        auto sl = vk_struct<VkAttachmentDescriptionStencilLayout>(VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_STENCIL_LAYOUT);
        sl.stencilInitialLayout = stencil_layout;
        sl.stencilFinalLayout = stencil_layout;
        b.att_stencil.push_back(sl);
        a.pNext = &b.att_stencil.back(); // vector was reserved, no reallocation
    }
    b.att.push_back(a);
    return static_cast<uint32_t>(b.att.size() - 1);
}

void build(const RpDesc& d, Build& b) {
    b.att.reserve(2 * d.colors.size() + 2);
    b.att_stencil.reserve(4);
    b.ref_stencil.reserve(4);

    std::vector<uint32_t> color_idx(d.colors.size(), VK_ATTACHMENT_UNUSED);
    std::vector<uint32_t> resolve_idx(d.colors.size(), VK_ATTACHMENT_UNUSED);
    bool any_resolve = false;
    for (size_t i = 0; i < d.colors.size(); ++i) {
        const auto& c = d.colors[i];
        if (c.format == VK_FORMAT_UNDEFINED) continue;
        color_idx[i] = add_attachment(b, c.format, c.samples, c.load_op, c.store_op,
                                      VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                      c.layout, false, VK_IMAGE_LAYOUT_UNDEFINED);
    }
    for (size_t i = 0; i < d.colors.size(); ++i) {
        const auto& c = d.colors[i];
        if (c.format == VK_FORMAT_UNDEFINED || !c.has_resolve) continue;
        // Resolve targets are fully overwritten by the resolve operation.
        resolve_idx[i] = add_attachment(b, c.resolve_format, VK_SAMPLE_COUNT_1_BIT,
                                        VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_STORE,
                                        VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                        c.resolve_layout, false, VK_IMAGE_LAYOUT_UNDEFINED);
        any_resolve = true;
    }
    uint32_t ds_idx = VK_ATTACHMENT_UNUSED, ds_res_idx = VK_ATTACHMENT_UNUSED;
    if (d.has_ds) {
        const auto& a = d.ds;
        ds_idx = add_attachment(b, a.format, a.samples, a.load_op, a.store_op, a.stencil_load_op,
                                a.stencil_store_op, a.layout, a.separate_stencil, a.stencil_layout);
        if (a.has_resolve)
            ds_res_idx = add_attachment(b, a.resolve_format, VK_SAMPLE_COUNT_1_BIT,
                                        VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_STORE,
                                        VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_STORE,
                                        a.resolve_layout, a.separate_stencil, a.stencil_layout);
    }

    for (size_t i = 0; i < d.colors.size(); ++i) {
        b.color_refs.push_back(make_ref(color_idx[i], d.colors[i].layout));
        b.resolve_refs.push_back(make_ref(resolve_idx[i], d.colors[i].resolve_layout));
    }

    b.sub = vk_struct<VkSubpassDescription2>(VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2);
    b.sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    b.sub.viewMask = d.view_mask;
    b.sub.colorAttachmentCount = static_cast<uint32_t>(b.color_refs.size());
    b.sub.pColorAttachments = b.color_refs.empty() ? nullptr : b.color_refs.data();
    b.sub.pResolveAttachments = any_resolve ? b.resolve_refs.data() : nullptr;

    if (d.has_ds) {
        b.ds_ref = make_ref(ds_idx, d.ds.layout);
        if (d.ds.separate_stencil) {
            auto sl = vk_struct<VkAttachmentReferenceStencilLayout>(VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_STENCIL_LAYOUT);
            sl.stencilLayout = d.ds.stencil_layout;
            b.ref_stencil.push_back(sl);
            b.ds_ref.pNext = &b.ref_stencil.back();
        }
        b.sub.pDepthStencilAttachment = &b.ds_ref;
        if (d.ds.has_resolve) {
            b.ds_resolve_ref = make_ref(ds_res_idx, d.ds.resolve_layout);
            if (d.ds.separate_stencil) {
                auto sl = vk_struct<VkAttachmentReferenceStencilLayout>(VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_STENCIL_LAYOUT);
                sl.stencilLayout = d.ds.stencil_layout;
                b.ref_stencil.push_back(sl);
                b.ds_resolve_ref.pNext = &b.ref_stencil.back();
            }
            b.ds_resolve = vk_struct<VkSubpassDescriptionDepthStencilResolve>(VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE);
            b.ds_resolve.depthResolveMode = d.ds.resolve_mode;
            b.ds_resolve.stencilResolveMode = d.ds.stencil_resolve_mode;
            b.ds_resolve.pDepthStencilResolveAttachment = &b.ds_resolve_ref;
            b.sub.pNext = &b.ds_resolve;
        }
    }

    b.ci = vk_struct<VkRenderPassCreateInfo2>(VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2);
    b.ci.attachmentCount = static_cast<uint32_t>(b.att.size());
    b.ci.pAttachments = b.att.empty() ? nullptr : b.att.data();
    b.ci.subpassCount = 1;
    b.ci.pSubpasses = &b.sub;
    // No explicit dependencies: the implicit external dependencies of a render pass
    // do not wait on anything, which matches dynamic rendering (the application's
    // own barriers provide all ordering).
}

} // namespace

VkResult RenderPassCache::get_render_pass(VkDevice dev, const DeviceDispatch& d, const RpDesc& desc, RpHandle* out) {
    const std::string key = full_key(desc);
    const std::string skey = structure_key(desc);
    {
        std::lock_guard<std::mutex> lk(m_);
        if (auto it = passes_.find(key); it != passes_.end()) { *out = it->second; return VK_SUCCESS; }
    }
    if (!d.CreateRenderPass2) return VK_ERROR_FEATURE_NOT_PRESENT;

    Build b;
    build(desc, b);
    VkRenderPass rp = VK_NULL_HANDLE;
    VkResult r = d.CreateRenderPass2(dev, &b.ci, nullptr, &rp);
    if (r != VK_SUCCESS) {
        V13E_ERROR("vkCreateRenderPass2 failed: %d", static_cast<int>(r));
        return r;
    }

    std::lock_guard<std::mutex> lk(m_);
    if (auto it = passes_.find(key); it != passes_.end()) {
        // Lost a race with another thread; keep the first, drop ours.
        VkRenderPass dup = rp;
        *out = it->second;
        // Destroy outside the lock is not possible without re-locking; destroying here is
        // cheap and the driver call does not re-enter the layer.
        d.DestroyRenderPass(dev, dup, nullptr);
        return VK_SUCCESS;
    }
    auto [cit, inserted] = class_ids_.emplace(skey, next_compat_);
    if (inserted) { ++next_compat_; first_pass_for_class_[cit->second] = rp; }
    RpHandle h{rp, cit->second};
    passes_[key] = h;
    *out = h;
    return VK_SUCCESS;
}

VkResult RenderPassCache::get_framebuffer(VkDevice dev, const DeviceDispatch& d, const RpHandle& rp,
                                          const std::vector<VkImageView>& views, uint32_t w, uint32_t h,
                                          uint32_t layers, VkFramebuffer* out) {
    std::string key;
    put(key, rp.compat_id); put(key, w); put(key, h); put(key, layers);
    for (auto v : views) put(key, handle_u64(v));

    VkRenderPass creation_pass;
    {
        std::lock_guard<std::mutex> lk(m_);
        if (auto it = fbs_.find(key); it != fbs_.end()) { *out = it->second.fb; return VK_SUCCESS; }
        creation_pass = first_pass_for_class_.at(rp.compat_id);
    }
    auto ci = vk_struct<VkFramebufferCreateInfo>(VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO);
    ci.renderPass = creation_pass;
    ci.attachmentCount = static_cast<uint32_t>(views.size());
    ci.pAttachments = views.empty() ? nullptr : views.data();
    ci.width = w; ci.height = h; ci.layers = layers;
    VkFramebuffer fb = VK_NULL_HANDLE;
    VkResult r = d.CreateFramebuffer(dev, &ci, nullptr, &fb);
    if (r != VK_SUCCESS) {
        V13E_ERROR("vkCreateFramebuffer failed: %d", static_cast<int>(r));
        return r;
    }
    std::lock_guard<std::mutex> lk(m_);
    if (auto it = fbs_.find(key); it != fbs_.end()) {
        d.DestroyFramebuffer(dev, fb, nullptr);
        *out = it->second.fb;
        return VK_SUCCESS;
    }
    fbs_[key] = FbEntry{fb, views};
    for (auto v : views) fbs_by_view_[v].insert(key);
    *out = fb;
    return VK_SUCCESS;
}

void RenderPassCache::on_view_destroyed(VkDevice dev, const DeviceDispatch& d, VkImageView v) {
    std::vector<VkFramebuffer> dead;
    {
        std::lock_guard<std::mutex> lk(m_);
        auto it = fbs_by_view_.find(v);
        if (it == fbs_by_view_.end()) return;
        for (const auto& key : it->second) {
            auto f = fbs_.find(key);
            if (f == fbs_.end()) continue;
            for (auto other : f->second.views)
                if (other != v)
                    if (auto o = fbs_by_view_.find(other); o != fbs_by_view_.end()) o->second.erase(key);
            dead.push_back(f->second.fb);
            fbs_.erase(f);
        }
        fbs_by_view_.erase(v);
    }
    for (auto fb : dead) d.DestroyFramebuffer(dev, fb, nullptr);
}

void RenderPassCache::destroy_all(VkDevice dev, const DeviceDispatch& d) {
    std::vector<VkFramebuffer> fbs;
    std::vector<VkRenderPass> rps;
    {
        std::lock_guard<std::mutex> lk(m_);
        for (auto& [k, e] : fbs_) fbs.push_back(e.fb);
        for (auto& [k, h] : passes_) rps.push_back(h.pass);
        fbs_.clear(); fbs_by_view_.clear(); passes_.clear(); class_ids_.clear(); first_pass_for_class_.clear();
    }
    for (auto fb : fbs) d.DestroyFramebuffer(dev, fb, nullptr);
    for (auto rp : rps) d.DestroyRenderPass(dev, rp, nullptr);
}

size_t RenderPassCache::render_pass_count() const { std::lock_guard<std::mutex> lk(m_); return passes_.size(); }
size_t RenderPassCache::framebuffer_count() const { std::lock_guard<std::mutex> lk(m_); return fbs_.size(); }

} // namespace v13e
