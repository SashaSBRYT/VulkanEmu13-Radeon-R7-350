// VK_KHR_dynamic_rendering emulation through the real layer hooks.
#include "fixture.hpp"

#include <thread>

using namespace t;
using v13e::vk_struct;

namespace {
const char* kDR = "VK_KHR_dynamic_rendering";

mock::Config cfg() { return mock::Config{}; }

constexpr VkFormat kColor = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkFormat kDepth = VK_FORMAT_D32_SFLOAT;
constexpr VkFormat kDS = VK_FORMAT_D24_UNORM_S8_UINT;

// Device with multiview + separateDepthStencilLayouts enabled (as an app using them would).
struct Features {
    VkPhysicalDeviceVulkan11Features v11 = vk_struct<VkPhysicalDeviceVulkan11Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES);
    VkPhysicalDeviceVulkan12Features v12 = vk_struct<VkPhysicalDeviceVulkan12Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
    Features(bool multiview, bool separate) {
        v11.multiview = multiview; v12.separateDepthStencilLayouts = separate; v11.pNext = &v12;
    }
};

struct Ctx : Fixture {
    VkCommandBuffer cb{};
    PFN_vkCmdBeginRenderingKHR begin_r{};
    PFN_vkCmdEndRenderingKHR end_r{};

    Ctx(mock::Config c = cfg(), const void* pnext = nullptr) : Fixture(std::move(c), {kDR}, pnext) {
        begin_r = app.fn<PFN_vkCmdBeginRenderingKHR>("vkCmdBeginRenderingKHR");
        end_r = app.fn<PFN_vkCmdEndRenderingKHR>("vkCmdEndRenderingKHR");
        cb = alloc_cb();
        begin(cb);
    }

    VkImageView make_view(VkFormat fmt, VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT) {
        auto ci = vk_struct<VkImageCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
        ci.format = fmt; ci.samples = samples;
        VkImage img{};
        app.fn<PFN_vkCreateImage>("vkCreateImage")(app.device, &ci, nullptr, &img);
        auto vi = vk_struct<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
        vi.image = img; vi.format = fmt;
        VkImageView v{};
        app.fn<PFN_vkCreateImageView>("vkCreateImageView")(app.device, &vi, nullptr, &v);
        return v;
    }
    void destroy_view(VkImageView v) { app.fn<PFN_vkDestroyImageView>("vkDestroyImageView")(app.device, v, nullptr); }

    const mock::RpRec* rp(VkRenderPass h) const {
        for (auto& r : st().render_passes) if (r.handle == h) return &r;
        return nullptr;
    }
    // The render pass of the most recent vkCmdBeginRenderPass.
    const mock::RpRec* last_rp() const { return st().begin_rp.empty() ? nullptr : rp(st().begin_rp.back().rp); }
};

VkRenderingAttachmentInfo color_att(VkImageView v, VkAttachmentLoadOp l = VK_ATTACHMENT_LOAD_OP_CLEAR,
                                    VkAttachmentStoreOp s = VK_ATTACHMENT_STORE_OP_STORE) {
    auto a = vk_struct<VkRenderingAttachmentInfo>(VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO);
    a.imageView = v; a.imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
    a.loadOp = l; a.storeOp = s;
    a.clearValue.color.float32[0] = 0.25f; a.clearValue.color.float32[3] = 1.f;
    return a;
}
VkRenderingInfo rendering(const VkRenderingAttachmentInfo* colors, uint32_t n,
                          const VkRenderingAttachmentInfo* depth = nullptr, const VkRenderingAttachmentInfo* stencil = nullptr,
                          uint32_t w = 640, uint32_t h = 480) {
    auto r = vk_struct<VkRenderingInfo>(VK_STRUCTURE_TYPE_RENDERING_INFO);
    r.renderArea = {{0, 0}, {w, h}}; r.layerCount = 1;
    r.colorAttachmentCount = n; r.pColorAttachments = colors;
    r.pDepthAttachment = depth; r.pStencilAttachment = stencil;
    return r;
}
VkRenderingAttachmentInfo ds_att(VkImageView v, VkImageLayout layout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL) {
    auto a = vk_struct<VkRenderingAttachmentInfo>(VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO);
    a.imageView = v; a.imageLayout = layout;
    a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; a.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a.clearValue.depthStencil = {0.5f, 7};
    return a;
}

VkPipeline make_pipeline(Ctx& c, const VkPipelineRenderingCreateInfo* ri, VkRenderPass rp = VK_NULL_HANDLE,
                         VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT, VkResult* res = nullptr) {
    auto ms = vk_struct<VkPipelineMultisampleStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO);
    ms.rasterizationSamples = samples;
    auto gi = vk_struct<VkGraphicsPipelineCreateInfo>(VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO);
    gi.pNext = ri; gi.renderPass = rp; gi.pMultisampleState = &ms;
    VkPipeline p{};
    VkResult r = c.app.fn<PFN_vkCreateGraphicsPipelines>("vkCreateGraphicsPipelines")(c.app.device, VK_NULL_HANDLE, 1, &gi, nullptr, &p);
    if (res) *res = r;
    return p;
}
} // namespace

// --------------------------------------------------------------------------- pipelines

TEST(pipeline_without_render_pass_gets_a_compatible_pass_and_never_null_at_the_driver) {
    Ctx c;
    VkFormat fmts[1] = {kColor};
    auto ri = vk_struct<VkPipelineRenderingCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO);
    ri.colorAttachmentCount = 1; ri.pColorAttachmentFormats = fmts; ri.depthAttachmentFormat = kDepth;
    VkResult r{};
    CHECK(make_pipeline(c, &ri, VK_NULL_HANDLE, VK_SAMPLE_COUNT_4_BIT, &r) != VK_NULL_HANDLE && r == VK_SUCCESS);
    CHECK(c.st().pipelines.size() == 1 && c.st().pipelines[0].rp != VK_NULL_HANDLE);
    CHECK(c.st().pipelines[0].subpass == 0);
    const auto* rp = c.rp(c.st().pipelines[0].rp);
    CHECK(rp && rp->att.size() == 2);
    if (rp && rp->att.size() == 2) {
        CHECK(rp->att[0].format == kColor && rp->att[0].samples == VK_SAMPLE_COUNT_4_BIT);
        CHECK(rp->att[1].format == kDepth && rp->att[1].samples == VK_SAMPLE_COUNT_4_BIT);
    }
    // identical state -> same cached pass; different state -> another one
    make_pipeline(c, &ri, VK_NULL_HANDLE, VK_SAMPLE_COUNT_4_BIT);
    CHECK(c.st().render_passes.size() == 1);
    fmts[0] = VK_FORMAT_B8G8R8A8_UNORM;
    make_pipeline(c, &ri, VK_NULL_HANDLE, VK_SAMPLE_COUNT_4_BIT);
    CHECK(c.st().render_passes.size() == 2);
    CHECK(c.st().errors.empty());
}

TEST(pipeline_with_an_explicit_render_pass_is_passed_through_untouched) {
    Ctx c;
    VkRenderPass app_rp = Fixture::u64_handle<VkRenderPass>(0xABC);
    make_pipeline(c, nullptr, app_rp);
    CHECK(c.st().pipelines.size() == 1 && c.st().pipelines[0].rp == app_rp);
    CHECK(c.st().render_passes.empty());
}

TEST(pipeline_without_rendering_info_means_attachmentless_rendering) {
    Ctx c;
    CHECK(make_pipeline(c, nullptr) != VK_NULL_HANDLE);
    const auto* rp = c.rp(c.st().pipelines.at(0).rp);
    CHECK(rp && rp->att.empty());
}

TEST(pipeline_libraries_and_unsupported_multiview_are_rejected) {
    Ctx c; // multiview NOT enabled by the application
    auto ri = vk_struct<VkPipelineRenderingCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO);
    ri.viewMask = 0x3;
    VkResult r{};
    make_pipeline(c, &ri, VK_NULL_HANDLE, VK_SAMPLE_COUNT_1_BIT, &r);
    CHECK(r == VK_ERROR_FEATURE_NOT_PRESENT);
    CHECK(c.st().pipelines.empty());

    auto gi = vk_struct<VkGraphicsPipelineCreateInfo>(VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO);
    gi.flags = VK_PIPELINE_CREATE_LIBRARY_BIT_KHR;
    VkPipeline p{};
    CHECK(c.app.fn<PFN_vkCreateGraphicsPipelines>("vkCreateGraphicsPipelines")(c.app.device, VK_NULL_HANDLE, 1, &gi, nullptr, &p) == VK_ERROR_FEATURE_NOT_PRESENT);
    CHECK(c.st().pipelines.empty());
}

// --------------------------------------------------------------------------- begin / end

TEST(begin_end_rendering_maps_to_a_render_pass_with_matching_ops_and_clears) {
    Ctx c;
    auto v = c.make_view(kColor);
    auto a = color_att(v);
    auto info = rendering(&a, 1);
    info.renderArea = {{16, 8}, {600, 400}};
    c.begin_r(c.cb, &info);
    c.end_r(c.cb);
    auto& s = c.st();
    CHECK(s.begin_rp.size() == 1 && s.end_rp == 1);
    const auto* rp = c.last_rp();
    CHECK(rp && rp->att.size() == 1);
    if (rp && !rp->att.empty()) {
        auto& at = rp->att[0];
        CHECK(at.format == kColor && at.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR && at.storeOp == VK_ATTACHMENT_STORE_OP_STORE);
        // no implicit transitions: the app's own barriers stay in charge
        CHECK(at.initialLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL && at.finalLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    }
    auto& b = s.begin_rp[0];
    CHECK(b.clears.size() == 1 && b.clears[0].color.float32[0] == 0.25f);
    CHECK(b.area.offset.x == 16 && b.area.extent.width == 600);
    CHECK(b.contents == VK_SUBPASS_CONTENTS_INLINE);
    // framebuffer must cover offset + extent
    CHECK(s.framebuffers.size() == 1 && s.framebuffers[0].w == 616 && s.framebuffers[0].h == 408 && s.framebuffers[0].layers == 1);
    CHECK(s.framebuffers[0].views.size() == 1 && s.framebuffers[0].views[0] == v);
    CHECK(c.end(c.cb) == VK_SUCCESS);
    CHECK(s.errors.empty());
}

TEST(rendering_pass_is_compatible_with_the_pipeline_pass_for_the_same_formats) {
    Ctx c;
    VkFormat f[1] = {kColor};
    auto ri = vk_struct<VkPipelineRenderingCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO);
    ri.colorAttachmentCount = 1; ri.pColorAttachmentFormats = f;
    make_pipeline(c, &ri);
    auto v = c.make_view(kColor);
    auto a = color_att(v, VK_ATTACHMENT_LOAD_OP_LOAD); // load/store ops do not affect compatibility
    auto info = rendering(&a, 1);
    c.begin_r(c.cb, &info);
    c.end_r(c.cb);
    const auto* pp = c.rp(c.st().pipelines.at(0).rp);
    const auto* bp = c.last_rp();
    CHECK(pp && bp && pp->att.size() == bp->att.size());
    if (pp && bp && pp->att.size() == bp->att.size() && !pp->att.empty()) {
        CHECK(pp->att[0].format == bp->att[0].format && pp->att[0].samples == bp->att[0].samples);
    }
}

TEST(none_ops_are_mapped_to_supersets_and_dont_care_is_preserved) {
    Ctx c;
    auto v = c.make_view(kColor);
    auto a = color_att(v, static_cast<VkAttachmentLoadOp>(1000400000) /*LOAD_OP_NONE*/, static_cast<VkAttachmentStoreOp>(1000301000) /*STORE_OP_NONE*/);
    auto info = rendering(&a, 1);
    c.begin_r(c.cb, &info); c.end_r(c.cb);
    CHECK(c.last_rp()->att[0].loadOp == VK_ATTACHMENT_LOAD_OP_LOAD && c.last_rp()->att[0].storeOp == VK_ATTACHMENT_STORE_OP_STORE);
    auto b = color_att(v, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE);
    info = rendering(&b, 1);
    c.begin_r(c.cb, &info); c.end_r(c.cb);
    CHECK(c.last_rp()->att[0].loadOp == VK_ATTACHMENT_LOAD_OP_DONT_CARE && c.last_rp()->att[0].storeOp == VK_ATTACHMENT_STORE_OP_DONT_CARE);
    CHECK(c.end(c.cb) == VK_SUCCESS);
}

TEST(multiple_colors_with_a_null_slot_keep_indices_and_clear_values_aligned) {
    Ctx c;
    auto v0 = c.make_view(kColor), v2 = c.make_view(VK_FORMAT_B8G8R8A8_UNORM);
    VkRenderingAttachmentInfo a[3] = {color_att(v0), color_att(VK_NULL_HANDLE), color_att(v2)};
    a[2].clearValue.color.float32[0] = 0.75f;
    auto info = rendering(a, 3);
    c.begin_r(c.cb, &info); c.end_r(c.cb);
    const auto* rp = c.last_rp();
    CHECK(rp && rp->att.size() == 2 && rp->color.size() == 3);
    if (rp && rp->color.size() == 3) {
        CHECK(rp->color[0] == 0 && rp->color[1] == VK_ATTACHMENT_UNUSED && rp->color[2] == 1);
    }
    auto& b = c.st().begin_rp.at(0);
    CHECK(b.clears.size() == 2 && b.clears[1].color.float32[0] == 0.75f);
    CHECK(c.st().framebuffers.at(0).views.size() == 2);
    CHECK(c.st().errors.empty());
}

TEST(depth_and_stencil_share_one_attachment_after_colors) {
    Ctx c;
    auto vc = c.make_view(kColor), vd = c.make_view(kDS);
    auto ca = color_att(vc);
    auto da = ds_att(vd, VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL);
    auto sa = ds_att(vd, VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL);
    sa.clearValue.depthStencil.stencil = 9;
    sa.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    auto info = rendering(&ca, 1, &da, &sa);
    c.begin_r(c.cb, &info); c.end_r(c.cb);
    const auto* rp = c.last_rp();
    CHECK(rp && rp->att.size() == 2 && rp->ds == 1);
    if (rp && rp->att.size() == 2) {
        CHECK(rp->att[1].format == kDS);
        CHECK(rp->att[1].storeOp == VK_ATTACHMENT_STORE_OP_DONT_CARE && rp->att[1].stencilStoreOp == VK_ATTACHMENT_STORE_OP_STORE);
        CHECK(rp->att[1].initialLayout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    }
    auto& b = c.st().begin_rp.at(0);
    CHECK(b.clears.size() == 2 && b.clears[1].depthStencil.depth == 0.5f && b.clears[1].depthStencil.stencil == 9);
    CHECK(c.st().errors.empty());
}

TEST(depth_only_attachment_of_a_depth_only_format) {
    for (bool separate : {true, false}) {
        Features f(false, separate);
        Ctx c(cfg(), &f.v11);
        auto v = c.make_view(kDepth);
        auto d = ds_att(v, VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL);
        auto info = rendering(nullptr, 0, &d, nullptr);
        c.begin_r(c.cb, &info); c.end_r(c.cb);
        const auto* rp = c.last_rp();
        CHECK(rp && rp->att.size() == 1 && rp->ds == 0 && rp->color.empty());
        if (rp && !rp->att.empty()) {
            CHECK(rp->att[0].format == kDepth);
            // A depth-only *format* has no stencil aspect to disturb, so the exact combined layout is used
            // regardless of separateDepthStencilLayouts.
            CHECK(rp->att[0].initialLayout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
            (void)separate;
        }
        CHECK(c.end(c.cb) == VK_SUCCESS);
    }
}

TEST(different_depth_and_stencil_views_are_rejected) {
    Ctx c;
    auto v1 = c.make_view(kDS), v2 = c.make_view(kDS);
    auto d = ds_att(v1), s = ds_att(v2);
    auto info = rendering(nullptr, 0, &d, &s);
    c.begin_r(c.cb, &info);
    CHECK(c.st().begin_rp.empty());
    CHECK(c.end(c.cb) == VK_ERROR_FEATURE_NOT_PRESENT);
}

TEST(single_aspect_of_a_combined_format_needs_a_combined_layout) {
    Features f(false, true);
    Ctx c(cfg(), &f.v11);
    auto v = c.make_view(kDS);
    auto d = ds_att(v, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL); // would leave stencil in an unknown layout
    auto info = rendering(nullptr, 0, &d, nullptr);
    c.begin_r(c.cb, &info);
    CHECK(c.st().begin_rp.empty());
    CHECK(c.end(c.cb) == VK_ERROR_FEATURE_NOT_PRESENT);
    // with a combined layout it is fine
    c.begin(c.cb);
    auto d2 = ds_att(v, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    info = rendering(nullptr, 0, &d2, nullptr);
    c.begin_r(c.cb, &info); c.end_r(c.cb);
    CHECK(c.st().begin_rp.size() == 1);
    CHECK(c.end(c.cb) == VK_SUCCESS);
}

TEST(separate_depth_stencil_layouts_are_used_only_when_the_feature_is_enabled) {
    for (bool separate : {true, false}) {
        Features f(false, separate);
        Ctx c(cfg(), &f.v11);
        auto v = c.make_view(kDS);
        auto d = ds_att(v, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
        auto s = ds_att(v, VK_IMAGE_LAYOUT_STENCIL_READ_ONLY_OPTIMAL);
        auto info = rendering(nullptr, 0, &d, &s);
        c.begin_r(c.cb, &info); c.end_r(c.cb);
        if (separate) {
            const auto* rp = c.last_rp();
            CHECK(rp && !rp->att.empty());
            CHECK(c.end(c.cb) == VK_SUCCESS);
        } else {
            CHECK(c.st().begin_rp.empty());
            CHECK(c.end(c.cb) == VK_ERROR_FEATURE_NOT_PRESENT);
        }
    }
}

// --------------------------------------------------------------------------- resolve

TEST(color_resolve_adds_a_resolve_attachment_with_aligned_clear_values) {
    Ctx c;
    auto msaa = c.make_view(kColor, VK_SAMPLE_COUNT_4_BIT), single = c.make_view(kColor);
    auto a = color_att(msaa);
    a.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT; a.resolveImageView = single; a.resolveImageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
    auto info = rendering(&a, 1);
    c.begin_r(c.cb, &info); c.end_r(c.cb);
    const auto* rp = c.last_rp();
    CHECK(rp && rp->att.size() == 2 && rp->resolve.size() == 1 && rp->resolve[0] == 1);
    if (rp && rp->att.size() == 2) CHECK(rp->att[0].samples == VK_SAMPLE_COUNT_4_BIT && rp->att[1].samples == VK_SAMPLE_COUNT_1_BIT);
    CHECK(c.st().begin_rp.at(0).clears.size() == 2);
    auto& fb = c.st().framebuffers.at(0);
    CHECK(fb.views.size() == 2 && fb.views[0] == msaa && fb.views[1] == single);
    CHECK(c.st().errors.empty());
}

TEST(unsupported_color_resolve_modes_and_missing_resolve_views_fail) {
    Ctx c;
    auto msaa = c.make_view(kColor, VK_SAMPLE_COUNT_4_BIT), single = c.make_view(kColor);
    auto a = color_att(msaa);
    a.resolveMode = VK_RESOLVE_MODE_MAX_BIT; a.resolveImageView = single; a.resolveImageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
    auto info = rendering(&a, 1);
    c.begin_r(c.cb, &info);
    CHECK(c.st().begin_rp.empty());
    CHECK(c.end(c.cb) == VK_ERROR_FEATURE_NOT_PRESENT);
    c.begin(c.cb);
    a.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT; a.resolveImageView = VK_NULL_HANDLE;
    info = rendering(&a, 1);
    c.begin_r(c.cb, &info);
    CHECK(c.st().begin_rp.empty());
    CHECK(c.end(c.cb) == VK_ERROR_FEATURE_NOT_PRESENT);
}

TEST(depth_resolve_is_checked_against_the_driver_resolve_capabilities) {
    // mock driver: depth SAMPLE_ZERO|AVERAGE, stencil SAMPLE_ZERO. One Fixture at a time:
    // constructing a second one resets the shared mock state and layer registry.
    for (VkResolveModeFlagBits mode : {VK_RESOLVE_MODE_AVERAGE_BIT, VK_RESOLVE_MODE_MAX_BIT}) {
        Features f(false, true);
        Ctx c(cfg(), &f.v11);
        auto msaa = c.make_view(kDepth, VK_SAMPLE_COUNT_4_BIT), single = c.make_view(kDepth);
        auto d = ds_att(msaa, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
        d.resolveMode = mode; d.resolveImageView = single; d.resolveImageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        auto info = rendering(nullptr, 0, &d, nullptr);
        c.begin_r(c.cb, &info); c.end_r(c.cb);
        if (mode == VK_RESOLVE_MODE_AVERAGE_BIT) {
            const auto* rp = c.last_rp();
            CHECK(rp && rp->has_ds_resolve && rp->depth_mode == VK_RESOLVE_MODE_AVERAGE_BIT && rp->ds_resolve == 1);
            CHECK(rp && rp->att.size() == 2);
            CHECK(c.st().begin_rp.at(0).clears.size() == 2);
            CHECK(c.end(c.cb) == VK_SUCCESS);
            CHECK(c.st().errors.empty());
        } else { // MAX is not among the driver's depth resolve modes -> explicit failure
            CHECK(c.st().begin_rp.empty());
            CHECK(c.end(c.cb) == VK_ERROR_FEATURE_NOT_PRESENT);
        }
    }
}

// --------------------------------------------------------------------------- cache

TEST(framebuffers_are_cached_and_purged_when_a_view_is_destroyed) {
    Ctx c;
    auto v1 = c.make_view(kColor), v2 = c.make_view(kColor);
    for (int i = 0; i < 5; ++i) {
        auto a = color_att(v1);
        auto info = rendering(&a, 1);
        c.begin_r(c.cb, &info); c.end_r(c.cb);
    }
    CHECK(c.st().framebuffers.size() == 1 && c.st().render_passes.size() == 1);
    {   // other view -> new framebuffer, same render pass
        auto a = color_att(v2);
        auto info = rendering(&a, 1);
        c.begin_r(c.cb, &info); c.end_r(c.cb);
    }
    CHECK(c.st().framebuffers.size() == 2 && c.st().render_passes.size() == 1);
    {   // other load op -> other render pass, but the framebuffer is reusable (compatible passes)
        auto a = color_att(v1, VK_ATTACHMENT_LOAD_OP_LOAD);
        auto info = rendering(&a, 1);
        c.begin_r(c.cb, &info); c.end_r(c.cb);
    }
    CHECK(c.st().render_passes.size() == 2 && c.st().framebuffers.size() == 2);
    CHECK(c.st().fb_destroyed == 0);

    c.destroy_view(v1);
    CHECK(c.st().fb_destroyed == 1); // only the framebuffer that used v1 is gone
    {
        auto a = color_att(v2);
        auto info = rendering(&a, 1);
        c.begin_r(c.cb, &info); c.end_r(c.cb);
    }
    CHECK(c.st().framebuffers.size() == 2); // v2's framebuffer was still cached
    CHECK(c.end(c.cb) == VK_SUCCESS);
    CHECK(c.st().errors.empty());
}

TEST(framebuffer_follows_the_image_extent_so_a_changing_render_area_does_not_grow_the_cache) {
    Ctx c;
    auto ci = vk_struct<VkImageCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
    ci.format = kColor; ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.extent = {1024, 512, 1};
    VkImage img{};
    c.app.fn<PFN_vkCreateImage>("vkCreateImage")(c.app.device, &ci, nullptr, &img);
    auto vi = vk_struct<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
    vi.image = img; vi.format = kColor; vi.subresourceRange.baseMipLevel = 1; // 512x256
    VkImageView v{};
    c.app.fn<PFN_vkCreateImageView>("vkCreateImageView")(c.app.device, &vi, nullptr, &v);
    auto a = color_att(v);
    for (uint32_t w = 10; w <= 500; w += 10) {
        auto info = rendering(&a, 1, nullptr, nullptr, w, 100);
        c.begin_r(c.cb, &info); c.end_r(c.cb);
    }
    CHECK(c.st().framebuffers.size() == 1);
    CHECK(c.st().framebuffers.at(0).w == 512 && c.st().framebuffers.at(0).h == 256);
    CHECK(c.st().begin_rp.back().area.extent.width == 500); // renderArea itself is untouched
}

TEST(a_destroyed_view_is_forgotten_by_the_layer) {
    Ctx c;
    auto v = c.make_view(kColor);
    c.destroy_view(v);
    auto a = color_att(v);
    auto info = rendering(&a, 1);
    c.begin_r(c.cb, &info);
    CHECK(c.st().begin_rp.empty());
    CHECK(c.end(c.cb) == VK_ERROR_FEATURE_NOT_PRESENT);
}

TEST(all_render_passes_and_framebuffers_are_destroyed_with_the_device) {
    mock::State* sp = nullptr;
    {
        Ctx c;
        sp = &c.st();
        for (int i = 0; i < 4; ++i) {
            auto v = c.make_view(i % 2 ? kColor : VK_FORMAT_B8G8R8A8_UNORM);
            auto a = color_att(v);
            auto info = rendering(&a, 1);
            c.begin_r(c.cb, &info); c.end_r(c.cb);
        }
        VkFormat f[1] = {kDepth};
        auto ri = vk_struct<VkPipelineRenderingCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO);
        ri.colorAttachmentCount = 1; ri.pColorAttachmentFormats = f;
        make_pipeline(c, &ri);
        CHECK(sp->render_passes.size() == 3 && sp->framebuffers.size() == 4);
        c.app.destroy_device();
        CHECK(sp->rp_destroyed == sp->render_passes.size());
        CHECK(sp->fb_destroyed == sp->framebuffers.size());
        CHECK(sp->errors.empty());
    }
}

// --------------------------------------------------------------------------- multiview, flags, errors

TEST(multiview_uses_one_layer_and_the_view_mask) {
    Features f(true, false);
    Ctx c(cfg(), &f.v11);
    auto v = c.make_view(kColor);
    auto a = color_att(v);
    auto info = rendering(&a, 1);
    info.viewMask = 0x3; info.layerCount = 2;
    c.begin_r(c.cb, &info); c.end_r(c.cb);
    CHECK(c.last_rp() && c.last_rp()->view_mask == 0x3);
    CHECK(c.st().framebuffers.at(0).layers == 1);
    CHECK(c.end(c.cb) == VK_SUCCESS);
}

TEST(multiview_without_the_feature_is_an_error) {
    Ctx c;
    auto v = c.make_view(kColor);
    auto a = color_att(v);
    auto info = rendering(&a, 1);
    info.viewMask = 0x1;
    c.begin_r(c.cb, &info);
    CHECK(c.st().begin_rp.empty());
    CHECK(c.end(c.cb) == VK_ERROR_FEATURE_NOT_PRESENT);
}

TEST(layer_count_is_passed_to_the_framebuffer) {
    Ctx c;
    auto v = c.make_view(kColor);
    auto a = color_att(v);
    auto info = rendering(&a, 1);
    info.layerCount = 6;
    c.begin_r(c.cb, &info); c.end_r(c.cb);
    CHECK(c.st().framebuffers.at(0).layers == 6);
}

TEST(suspend_resume_and_unknown_pnext_are_rejected_not_ignored) {
    Ctx c;
    auto v = c.make_view(kColor);
    auto a = color_att(v);
    {
        auto info = rendering(&a, 1);
        info.flags = VK_RENDERING_SUSPENDING_BIT;
        c.begin_r(c.cb, &info);
        CHECK(c.st().begin_rp.empty());
        CHECK(c.end(c.cb) == VK_ERROR_FEATURE_NOT_PRESENT);
    }
    {
        c.begin(c.cb);
        auto info = rendering(&a, 1);
        info.flags = VK_RENDERING_RESUMING_BIT;
        c.begin_r(c.cb, &info);
        CHECK(c.st().begin_rp.empty());
        CHECK(c.end(c.cb) == VK_ERROR_FEATURE_NOT_PRESENT);
    }
    {
        c.begin(c.cb);
        int dummy = 0;
        auto info = rendering(&a, 1);
        info.pNext = &dummy; // e.g. a shading-rate attachment
        c.begin_r(c.cb, &info);
        CHECK(c.st().begin_rp.empty());
        CHECK(c.end(c.cb) == VK_ERROR_FEATURE_NOT_PRESENT);
    }
    {
        c.begin(c.cb);
        int dummy = 0;
        auto bad = a; bad.pNext = &dummy;
        auto info = rendering(&bad, 1);
        c.begin_r(c.cb, &info);
        CHECK(c.st().begin_rp.empty());
        CHECK(c.end(c.cb) == VK_ERROR_FEATURE_NOT_PRESENT);
    }
    {
        c.begin(c.cb);
        auto info = rendering(&a, 1);
        info.flags = 0x80; // unknown flag
        c.begin_r(c.cb, &info);
        CHECK(c.st().begin_rp.empty());
        CHECK(c.end(c.cb) == VK_ERROR_FEATURE_NOT_PRESENT);
    }
}

TEST(unbalanced_begin_and_end_are_reported) {
    Ctx c;
    c.end_r(c.cb); // end without begin
    CHECK(c.st().end_rp == 0);
    CHECK(c.end(c.cb) == VK_ERROR_UNKNOWN);

    c.begin(c.cb);
    auto v = c.make_view(kColor);
    auto a = color_att(v);
    auto info = rendering(&a, 1);
    c.begin_r(c.cb, &info);
    c.begin_r(c.cb, &info); // nested begin
    CHECK(c.st().begin_rp.size() == 1);
    CHECK(c.end(c.cb) == VK_ERROR_UNKNOWN);
}

TEST(secondary_contents_flag_selects_secondary_subpass_contents) {
    Ctx c;
    auto v = c.make_view(kColor);
    auto a = color_att(v);
    auto info = rendering(&a, 1);
    info.flags = VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT;
    c.begin_r(c.cb, &info); c.end_r(c.cb);
    CHECK(c.st().begin_rp.at(0).contents == VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);
}

TEST(vkCmdBeginRendering_inside_a_secondary_command_buffer_is_rejected) {
    Ctx c;
    auto sec = c.alloc_cb(Fixture::u64_handle<VkCommandPool>(0x77), VK_COMMAND_BUFFER_LEVEL_SECONDARY);
    c.begin(sec);
    auto v = c.make_view(kColor);
    auto a = color_att(v);
    auto info = rendering(&a, 1);
    c.begin_r(sec, &info);
    CHECK(c.st().begin_rp.empty());
    CHECK(c.end(sec) == VK_ERROR_FEATURE_NOT_PRESENT);
}

// --------------------------------------------------------------------------- secondary inheritance

TEST(secondary_inheritance_rendering_info_becomes_a_compatible_render_pass) {
    Ctx c;
    VkFormat f[1] = {kColor};
    auto ri = vk_struct<VkCommandBufferInheritanceRenderingInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO);
    ri.colorAttachmentCount = 1; ri.pColorAttachmentFormats = f; ri.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    auto ii = vk_struct<VkCommandBufferInheritanceInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO);
    ii.pNext = &ri;
    auto sec = c.alloc_cb(Fixture::u64_handle<VkCommandPool>(0x77), VK_COMMAND_BUFFER_LEVEL_SECONDARY);
    CHECK(c.begin(sec, VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT, &ii) == VK_SUCCESS);
    auto& rec = c.st().begin_cb.back();
    CHECK(rec.inh_rp != VK_NULL_HANDLE && rec.inh_subpass == 0 && rec.inh_fb == VK_NULL_HANDLE);
    const auto* rp = c.rp(rec.inh_rp);
    CHECK(rp && rp->att.size() == 1 && rp->att[0].format == kColor);
    // the pass is the same one a matching pipeline (and the primary's rendering) uses -> compatible
    auto fmts = f;
    auto pri = vk_struct<VkPipelineRenderingCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO);
    pri.colorAttachmentCount = 1; pri.pColorAttachmentFormats = fmts;
    make_pipeline(c, &pri);
    CHECK(c.st().pipelines.at(0).rp == rec.inh_rp);
    CHECK(c.end(sec) == VK_SUCCESS);
}

TEST(secondary_inheritance_with_suspend_resume_fails_the_command_buffer) {
    Ctx c;
    auto ri = vk_struct<VkCommandBufferInheritanceRenderingInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO);
    ri.flags = VK_RENDERING_RESUMING_BIT;
    auto ii = vk_struct<VkCommandBufferInheritanceInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO);
    ii.pNext = &ri;
    auto sec = c.alloc_cb(Fixture::u64_handle<VkCommandPool>(0x77), VK_COMMAND_BUFFER_LEVEL_SECONDARY);
    // vkBeginCommandBuffer may not return FEATURE_NOT_PRESENT, so the failure is sticky and reported by End.
    CHECK(c.begin(sec, VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT, &ii) == VK_SUCCESS);
    // The driver must never see RENDER_PASS_CONTINUE together with a NULL render pass.
    CHECK(!c.st().begin_cb.empty());
    CHECK((c.st().begin_cb.back().flags & VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT) == 0);
    CHECK(c.end(sec) == VK_ERROR_FEATURE_NOT_PRESENT);
}

TEST(secondary_without_inheritance_rendering_info_is_untouched) {
    Ctx c;
    auto ii = vk_struct<VkCommandBufferInheritanceInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO);
    ii.renderPass = Fixture::u64_handle<VkRenderPass>(0x55); ii.subpass = 2;
    auto sec = c.alloc_cb(Fixture::u64_handle<VkCommandPool>(0x77), VK_COMMAND_BUFFER_LEVEL_SECONDARY);
    CHECK(c.begin(sec, VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT, &ii) == VK_SUCCESS);
    CHECK(c.st().begin_cb.back().inh_rp == ii.renderPass && c.st().begin_cb.back().inh_subpass == 2);
}

// --------------------------------------------------------------------------- concurrency

TEST(concurrent_rendering_on_many_command_buffers_shares_one_cache_entry) {
    Ctx c;
    auto v = c.make_view(kColor);
    constexpr int kThreads = 8, kIters = 50;
    std::vector<VkCommandBuffer> cbs;
    for (int i = 0; i < kThreads; ++i) { cbs.push_back(c.alloc_cb()); c.begin(cbs.back()); }
    std::vector<std::thread> th;
    for (int i = 0; i < kThreads; ++i)
        th.emplace_back([&, i] {
            auto a = color_att(v);
            auto info = rendering(&a, 1);
            for (int k = 0; k < kIters; ++k) { c.begin_r(cbs[i], &info); c.end_r(cbs[i]); }
        });
    for (auto& x : th) x.join();
    for (auto cb : cbs) CHECK(c.end(cb) == VK_SUCCESS);
    CHECK(c.st().begin_rp.size() == size_t(kThreads * kIters));
    // Racing threads may each create an object; the cache keeps one and destroys the losers.
    // What must hold is that exactly one of each stays alive and nothing is destroyed twice.
    CHECK(c.st().render_passes.size() - c.st().rp_destroyed == 1);
    CHECK(c.st().framebuffers.size() - c.st().fb_destroyed == 1);
    CHECK(c.st().errors.empty());
}

int main() { return run_all("dynrender"); }
