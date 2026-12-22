#include "mock_driver.hpp"

#include "vulkan13emu/layer_internal.hpp"
#include "vulkan13emu/vk_layer_compat.hpp"
#include "vulkan13emu/vk_util.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>

namespace mock {
namespace {

using v13e::u64_to_handle;
using v13e::vk_struct;

struct FakeObj { void* key; };
std::mutex g_objs_m;
std::vector<std::unique_ptr<FakeObj>> g_objs;
std::vector<std::unique_ptr<char>> g_keys; // dispatch keys, owned by the mock (guarded by g_objs_m)
std::atomic<uint64_t> g_next{0x1000};
void* new_key() {
    std::lock_guard<std::mutex> lk(g_objs_m);
    g_keys.push_back(std::make_unique<char>());
    return g_keys.back().get();
}
VkPhysicalDevice g_pd{};
void* key_of(const void* h) { return *reinterpret_cast<void* const*>(h); }

template <class H> H mkh() { return u64_to_handle<H>(g_next.fetch_add(1)); }
template <class H> H mkobj(void* key) {
    std::lock_guard<std::mutex> lk(g_objs_m);
    g_objs.push_back(std::make_unique<FakeObj>(FakeObj{key}));
    return reinterpret_cast<H>(g_objs.back().get());
}
void rec(const char* n) { std::lock_guard<std::mutex> lk(state().m); state().calls.push_back(n); }
void err(const std::string& e) { std::lock_guard<std::mutex> lk(state().m); state().errors.push_back(e); }
bool has_ext(const char* n) {
    auto& e = state().cfg.exts;
    return std::find(e.begin(), e.end(), n) != e.end();
}

// ------------------------------------------------------------------ instance
VKAPI_ATTR VkResult VKAPI_CALL m_CreateInstance(const VkInstanceCreateInfo*, const VkAllocationCallbacks*, VkInstance* out) {
    void* key = new_key();
    *out = mkobj<VkInstance>(key);
    g_pd = mkobj<VkPhysicalDevice>(key);
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL m_DestroyInstance(VkInstance, const VkAllocationCallbacks*) { rec("DestroyInstance"); }
VKAPI_ATTR void VKAPI_CALL m_GetPhysicalDeviceProperties(VkPhysicalDevice, VkPhysicalDeviceProperties* p) {
    *p = {};
    p->apiVersion = state().cfg.api;
    p->limits.maxColorAttachments = 8;
    std::strcpy(p->deviceName, "Mock GCN1");
}
VKAPI_ATTR VkResult VKAPI_CALL m_EnumerateDeviceExtensionProperties(VkPhysicalDevice, const char* layer, uint32_t* n, VkExtensionProperties* props) {
    if (layer) { *n = 0; return VK_SUCCESS; }
    auto& e = state().cfg.exts;
    if (!props) { *n = static_cast<uint32_t>(e.size()); return VK_SUCCESS; }
    uint32_t c = std::min<uint32_t>(*n, static_cast<uint32_t>(e.size()));
    for (uint32_t i = 0; i < c; ++i) { std::strncpy(props[i].extensionName, e[i].c_str(), VK_MAX_EXTENSION_NAME_SIZE - 1); props[i].specVersion = 1; }
    *n = c;
    return c < e.size() ? VK_INCOMPLETE : VK_SUCCESS;
}
void collect_chain(const void* chain, std::vector<VkStructureType>& out) {
    for (auto* n = static_cast<const VkBaseInStructure*>(chain); n; n = n->pNext) {
        out.push_back(n->sType);
        if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2)
            collect_chain(reinterpret_cast<const VkPhysicalDeviceFeatures2*>(n)->pNext, out);
    }
}
VKAPI_ATTR VkResult VKAPI_CALL m_CreateDevice(VkPhysicalDevice pd, const VkDeviceCreateInfo* ci, const VkAllocationCallbacks*, VkDevice* out) {
    auto& st = state();
    std::lock_guard<std::mutex> lk(st.m);
    st.device_exts_seen.clear(); st.device_chain_seen.clear();
    for (uint32_t i = 0; i < ci->enabledExtensionCount; ++i) {
        st.device_exts_seen.push_back(ci->ppEnabledExtensionNames[i]);
        auto& e = st.cfg.exts;
        if (std::find(e.begin(), e.end(), ci->ppEnabledExtensionNames[i]) == e.end()) return VK_ERROR_EXTENSION_NOT_PRESENT; // like a real driver
    }
    collect_chain(ci->pNext, st.device_chain_seen);
    ++st.devices_created;
    *out = mkobj<VkDevice>(new_key());
    (void)pd;
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL m_GetPhysicalDeviceFeatures2(VkPhysicalDevice, VkPhysicalDeviceFeatures2* f) {
    auto& c = state().cfg;
    for (auto* n = static_cast<VkBaseOutStructure*>(f->pNext); n; n = n->pNext) {
        switch (n->sType) {
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES:
            reinterpret_cast<VkPhysicalDeviceSynchronization2Features*>(n)->synchronization2 = c.sync2_feature && has_ext("VK_KHR_synchronization2"); break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES:
            reinterpret_cast<VkPhysicalDeviceDynamicRenderingFeatures*>(n)->dynamicRendering = c.dr_feature && has_ext("VK_KHR_dynamic_rendering"); break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES: {
            auto* v = reinterpret_cast<VkPhysicalDeviceVulkan11Features*>(n);
            v->multiview = c.multiview; v->protectedMemory = c.protected_mem; break; }
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES: {
            auto* v = reinterpret_cast<VkPhysicalDeviceVulkan12Features*>(n);
            v->timelineSemaphore = c.timeline; v->separateDepthStencilLayouts = c.separate_ds; break; }
        default: break;
        }
    }
}
VKAPI_ATTR void VKAPI_CALL m_GetPhysicalDeviceProperties2(VkPhysicalDevice, VkPhysicalDeviceProperties2* p) {
    auto& c = state().cfg;
    for (auto* n = static_cast<VkBaseOutStructure*>(p->pNext); n; n = n->pNext) {
        if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES) {
            auto* v = reinterpret_cast<VkPhysicalDeviceVulkan12Properties*>(n);
            v->supportedDepthResolveModes = c.depth_resolve; v->supportedStencilResolveModes = c.stencil_resolve;
            v->independentResolve = c.independent_resolve; v->independentResolveNone = c.independent_resolve_none;
        } else if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PUSH_DESCRIPTOR_PROPERTIES_KHR) {
            reinterpret_cast<VkPhysicalDevicePushDescriptorPropertiesKHR*>(n)->maxPushDescriptors = c.native_max_push_descriptors;
        }
    }
}

// -------------------------------------------------------------------- device
VKAPI_ATTR void VKAPI_CALL m_DestroyDevice(VkDevice, const VkAllocationCallbacks*) { rec("DestroyDevice"); { std::lock_guard<std::mutex> lk(state().m); ++state().devices_destroyed; } }
VKAPI_ATTR VkResult VKAPI_CALL m_QueueSubmit(VkQueue, uint32_t n, const VkSubmitInfo* infos, VkFence fence) {
    rec("QueueSubmit");
    std::lock_guard<std::mutex> lk(state().m);
    for (uint32_t i = 0; i < n; ++i) {
        SubmitRec r;
        r.fence = fence;
        r.wait_sem.assign(infos[i].pWaitSemaphores, infos[i].pWaitSemaphores + infos[i].waitSemaphoreCount);
        r.wait_stage.assign(infos[i].pWaitDstStageMask, infos[i].pWaitDstStageMask + infos[i].waitSemaphoreCount);
        r.cbs.assign(infos[i].pCommandBuffers, infos[i].pCommandBuffers + infos[i].commandBufferCount);
        r.signal_sem.assign(infos[i].pSignalSemaphores, infos[i].pSignalSemaphores + infos[i].signalSemaphoreCount);
        for (auto* p = static_cast<const VkBaseInStructure*>(infos[i].pNext); p; p = p->pNext) {
            if (p->sType == VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO) {
                auto* t = reinterpret_cast<const VkTimelineSemaphoreSubmitInfo*>(p);
                r.has_timeline = true;
                r.wait_val.assign(t->pWaitSemaphoreValues, t->pWaitSemaphoreValues + t->waitSemaphoreValueCount);
                r.signal_val.assign(t->pSignalSemaphoreValues, t->pSignalSemaphoreValues + t->signalSemaphoreValueCount);
            } else if (p->sType == VK_STRUCTURE_TYPE_PROTECTED_SUBMIT_INFO) r.has_protected = true;
        }
        state().submits.push_back(std::move(r));
    }
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL m_CreateImage(VkDevice, const VkImageCreateInfo*, const VkAllocationCallbacks*, VkImage* o) { rec("CreateImage"); *o = mkh<VkImage>(); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL m_DestroyImage(VkDevice, VkImage, const VkAllocationCallbacks*) { rec("DestroyImage"); }
VKAPI_ATTR VkResult VKAPI_CALL m_CreateImageView(VkDevice, const VkImageViewCreateInfo*, const VkAllocationCallbacks*, VkImageView* o) { rec("CreateImageView"); *o = mkh<VkImageView>(); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL m_DestroyImageView(VkDevice, VkImageView, const VkAllocationCallbacks*) { rec("DestroyImageView"); }
VKAPI_ATTR VkResult VKAPI_CALL m_CreateSwapchainKHR(VkDevice, const VkSwapchainCreateInfoKHR*, const VkAllocationCallbacks*, VkSwapchainKHR* o) { rec("CreateSwapchainKHR"); *o = mkh<VkSwapchainKHR>(); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL m_DestroySwapchainKHR(VkDevice, VkSwapchainKHR, const VkAllocationCallbacks*) { rec("DestroySwapchainKHR"); }
VKAPI_ATTR VkResult VKAPI_CALL m_GetSwapchainImagesKHR(VkDevice, VkSwapchainKHR, uint32_t* n, VkImage* imgs) {
    static VkImage fixed[3] = {u64_to_handle<VkImage>(0xA001), u64_to_handle<VkImage>(0xA002), u64_to_handle<VkImage>(0xA003)};
    if (!imgs) { *n = 3; return VK_SUCCESS; }
    uint32_t c = std::min<uint32_t>(*n, 3);
    for (uint32_t i = 0; i < c; ++i) imgs[i] = fixed[i];
    *n = c;
    return c < 3 ? VK_INCOMPLETE : VK_SUCCESS;
}

// ---------------------------------------------------------------- descriptors
VKAPI_ATTR VkResult VKAPI_CALL m_CreateDescriptorSetLayout(VkDevice, const VkDescriptorSetLayoutCreateInfo* ci, const VkAllocationCallbacks*, VkDescriptorSetLayout* o) {
    rec("CreateDescriptorSetLayout");
    if ((ci->flags & VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR) && !has_ext("VK_KHR_push_descriptor")) {
        err("PUSH_DESCRIPTOR flag reached a driver without VK_KHR_push_descriptor");
        return VK_ERROR_FEATURE_NOT_PRESENT;
    }
    { std::lock_guard<std::mutex> lk(state().m); state().set_layouts.push_back({ci->flags, ci->bindingCount}); }
    *o = mkh<VkDescriptorSetLayout>();
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL m_DestroyDescriptorSetLayout(VkDevice, VkDescriptorSetLayout, const VkAllocationCallbacks*) { rec("DestroyDescriptorSetLayout"); }
VKAPI_ATTR VkResult VKAPI_CALL m_CreatePipelineLayout(VkDevice, const VkPipelineLayoutCreateInfo*, const VkAllocationCallbacks*, VkPipelineLayout* o) { rec("CreatePipelineLayout"); *o = mkh<VkPipelineLayout>(); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL m_DestroyPipelineLayout(VkDevice, VkPipelineLayout, const VkAllocationCallbacks*) { rec("DestroyPipelineLayout"); }
VKAPI_ATTR VkResult VKAPI_CALL m_CreateDescriptorPool(VkDevice, const VkDescriptorPoolCreateInfo* ci, const VkAllocationCallbacks*, VkDescriptorPool* o) {
    rec("CreateDescriptorPool");
    if (ci->poolSizeCount == 0) { err("pool created with zero pool sizes"); return VK_ERROR_INITIALIZATION_FAILED; }
    std::lock_guard<std::mutex> lk(state().m);
    state().pools.push_back({ci->maxSets, 0, true, 0});
    *o = u64_to_handle<VkDescriptorPool>(0x100000 + state().pools.size() - 1);
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL m_DestroyDescriptorPool(VkDevice, VkDescriptorPool p, const VkAllocationCallbacks*) {
    rec("DestroyDescriptorPool");
    std::lock_guard<std::mutex> lk(state().m);
    auto i = static_cast<size_t>(v13e::handle_to_u64(p) - 0x100000);
    if (i >= state().pools.size() || !state().pools[i].alive) state().errors.push_back("DestroyDescriptorPool on dead/unknown pool");
    else { state().pools[i].alive = false; ++state().pool_destroyed; }
}
VKAPI_ATTR VkResult VKAPI_CALL m_ResetDescriptorPool(VkDevice, VkDescriptorPool p, VkDescriptorPoolResetFlags) {
    rec("ResetDescriptorPool");
    std::lock_guard<std::mutex> lk(state().m);
    auto i = static_cast<size_t>(v13e::handle_to_u64(p) - 0x100000);
    if (i >= state().pools.size() || !state().pools[i].alive) { state().errors.push_back("ResetDescriptorPool on dead pool"); return VK_ERROR_UNKNOWN; }
    state().pools[i].used = 0; ++state().pools[i].resets;
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL m_AllocateDescriptorSets(VkDevice, const VkDescriptorSetAllocateInfo* ai, VkDescriptorSet* sets) {
    rec("AllocateDescriptorSets");
    std::lock_guard<std::mutex> lk(state().m);
    auto i = static_cast<size_t>(v13e::handle_to_u64(ai->descriptorPool) - 0x100000);
    if (i >= state().pools.size() || !state().pools[i].alive) { state().errors.push_back("AllocateDescriptorSets from dead pool"); return VK_ERROR_UNKNOWN; }
    auto& p = state().pools[i];
    if (p.used + ai->descriptorSetCount > p.max_sets) return VK_ERROR_OUT_OF_POOL_MEMORY;
    for (uint32_t k = 0; k < ai->descriptorSetCount; ++k) { sets[k] = mkh<VkDescriptorSet>(); ++p.used; ++state().sets_allocated; }
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL m_UpdateDescriptorSets(VkDevice, uint32_t n, const VkWriteDescriptorSet* w, uint32_t, const VkCopyDescriptorSet*) {
    rec("UpdateDescriptorSets");
    std::lock_guard<std::mutex> lk(state().m);
    for (uint32_t i = 0; i < n; ++i) {
        WriteRec r{w[i].dstSet, w[i].dstBinding, w[i].dstArrayElement, w[i].descriptorCount, w[i].descriptorType, {}, {}, {}};
        if (w[i].pImageInfo) r.images.assign(w[i].pImageInfo, w[i].pImageInfo + w[i].descriptorCount);
        if (w[i].pBufferInfo) r.buffers.assign(w[i].pBufferInfo, w[i].pBufferInfo + w[i].descriptorCount);
        if (w[i].pTexelBufferView) r.texels.assign(w[i].pTexelBufferView, w[i].pTexelBufferView + w[i].descriptorCount);
        state().writes.push_back(std::move(r));
    }
}
VKAPI_ATTR void VKAPI_CALL m_CmdBindDescriptorSets(VkCommandBuffer, VkPipelineBindPoint bp, VkPipelineLayout l, uint32_t first, uint32_t n, const VkDescriptorSet* s, uint32_t dyn, const uint32_t*) {
    rec("CmdBindDescriptorSets");
    std::lock_guard<std::mutex> lk(state().m);
    state().binds.push_back({bp, l, first, std::vector<VkDescriptorSet>(s, s + n), dyn});
}

// ------------------------------------------------------------ command buffers
VKAPI_ATTR VkResult VKAPI_CALL m_AllocateCommandBuffers(VkDevice d, const VkCommandBufferAllocateInfo* ai, VkCommandBuffer* o) {
    rec("AllocateCommandBuffers");
    for (uint32_t i = 0; i < ai->commandBufferCount; ++i) o[i] = mkobj<VkCommandBuffer>(key_of(d));
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL m_FreeCommandBuffers(VkDevice, VkCommandPool, uint32_t n, const VkCommandBuffer*) { rec("FreeCommandBuffers"); { std::lock_guard<std::mutex> lk(state().m); state().cbs_freed += n; } }
VKAPI_ATTR VkResult VKAPI_CALL m_ResetCommandBuffer(VkCommandBuffer, VkCommandBufferResetFlags) { rec("ResetCommandBuffer"); return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL m_ResetCommandPool(VkDevice, VkCommandPool, VkCommandPoolResetFlags) { rec("ResetCommandPool"); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL m_DestroyCommandPool(VkDevice, VkCommandPool, const VkAllocationCallbacks*) { rec("DestroyCommandPool"); }
VKAPI_ATTR VkResult VKAPI_CALL m_BeginCommandBuffer(VkCommandBuffer cb, const VkCommandBufferBeginInfo* bi) {
    rec("BeginCommandBuffer");
    BeginCbRec r{cb, bi->flags, VK_NULL_HANDLE, 0, VK_NULL_HANDLE};
    if (bi->pInheritanceInfo) { r.inh_rp = bi->pInheritanceInfo->renderPass; r.inh_subpass = bi->pInheritanceInfo->subpass; r.inh_fb = bi->pInheritanceInfo->framebuffer; }
    std::lock_guard<std::mutex> lk(state().m);
    state().begin_cb.push_back(r);
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL m_EndCommandBuffer(VkCommandBuffer) {
    rec("EndCommandBuffer");
    std::lock_guard<std::mutex> lk(state().m);
    VkResult r = state().next_end_cb_result;
    state().next_end_cb_result = VK_SUCCESS;
    return r;
}

// ------------------------------------------------------------- render passes
VKAPI_ATTR VkResult VKAPI_CALL m_CreateRenderPass2(VkDevice, const VkRenderPassCreateInfo2* ci, const VkAllocationCallbacks*, VkRenderPass* o) {
    rec("CreateRenderPass2");
    RpRec r;
    r.att.assign(ci->pAttachments, ci->pAttachments + ci->attachmentCount);
    const auto& sp = ci->pSubpasses[0];
    if (ci->subpassCount != 1) err("render pass with != 1 subpass");
    for (uint32_t i = 0; i < sp.colorAttachmentCount; ++i) r.color.push_back(sp.pColorAttachments[i].attachment);
    if (sp.pResolveAttachments) for (uint32_t i = 0; i < sp.colorAttachmentCount; ++i) r.resolve.push_back(sp.pResolveAttachments[i].attachment);
    if (sp.pDepthStencilAttachment) r.ds = sp.pDepthStencilAttachment->attachment;
    r.view_mask = sp.viewMask;
    for (auto* p = static_cast<const VkBaseInStructure*>(sp.pNext); p; p = p->pNext)
        if (p->sType == VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE) {
            auto* d = reinterpret_cast<const VkSubpassDescriptionDepthStencilResolve*>(p);
            r.has_ds_resolve = true; r.depth_mode = d->depthResolveMode; r.stencil_mode = d->stencilResolveMode;
            if (d->pDepthStencilResolveAttachment) r.ds_resolve = d->pDepthStencilResolveAttachment->attachment;
        }
    *o = mkh<VkRenderPass>();
    r.handle = *o;
    std::lock_guard<std::mutex> lk(state().m);
    state().render_passes.push_back(std::move(r));
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL m_DestroyRenderPass(VkDevice, VkRenderPass, const VkAllocationCallbacks*) { rec("DestroyRenderPass"); { std::lock_guard<std::mutex> lk(state().m); ++state().rp_destroyed; } }
VKAPI_ATTR VkResult VKAPI_CALL m_CreateFramebuffer(VkDevice, const VkFramebufferCreateInfo* ci, const VkAllocationCallbacks*, VkFramebuffer* o) {
    rec("CreateFramebuffer");
    std::lock_guard<std::mutex> lk(state().m);
    for (auto& rp : state().render_passes)
        if (rp.handle == ci->renderPass && rp.att.size() != ci->attachmentCount)
            state().errors.push_back("framebuffer attachment count does not match its render pass");
    FbRec r{mkh<VkFramebuffer>(), ci->renderPass, std::vector<VkImageView>(ci->pAttachments, ci->pAttachments + ci->attachmentCount), ci->width, ci->height, ci->layers};
    *o = r.handle;
    state().framebuffers.push_back(std::move(r));
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL m_DestroyFramebuffer(VkDevice, VkFramebuffer, const VkAllocationCallbacks*) { rec("DestroyFramebuffer"); { std::lock_guard<std::mutex> lk(state().m); ++state().fb_destroyed; } }
VKAPI_ATTR void VKAPI_CALL m_CmdBeginRenderPass(VkCommandBuffer, const VkRenderPassBeginInfo* bi, VkSubpassContents c) {
    rec("CmdBeginRenderPass");
    BeginRpRec r{bi->renderPass, bi->framebuffer, bi->renderArea, std::vector<VkClearValue>(bi->pClearValues, bi->pClearValues + bi->clearValueCount), c};
    std::lock_guard<std::mutex> lk(state().m);
    for (auto& rp : state().render_passes)
        if (rp.handle == bi->renderPass && bi->clearValueCount != rp.att.size())
            state().errors.push_back("clearValueCount != render pass attachment count");
    state().begin_rp.push_back(std::move(r));
}
VKAPI_ATTR void VKAPI_CALL m_CmdEndRenderPass(VkCommandBuffer) { rec("CmdEndRenderPass"); std::lock_guard<std::mutex> lk(state().m); ++state().end_rp; }
VKAPI_ATTR VkResult VKAPI_CALL m_CreateGraphicsPipelines(VkDevice, VkPipelineCache, uint32_t n, const VkGraphicsPipelineCreateInfo* ci, const VkAllocationCallbacks*, VkPipeline* o) {
    rec("CreateGraphicsPipelines");
    std::lock_guard<std::mutex> lk(state().m);
    for (uint32_t i = 0; i < n; ++i) {
        state().pipelines.push_back({ci[i].renderPass, ci[i].subpass});
        if (!ci[i].renderPass) { state().errors.push_back("pipeline with renderPass == NULL reached a driver without dynamic rendering"); return VK_ERROR_INITIALIZATION_FAILED; }
        o[i] = mkh<VkPipeline>();
    }
    return VK_SUCCESS;
}

// ------------------------------------------------------------------- barriers
VKAPI_ATTR void VKAPI_CALL m_CmdPipelineBarrier(VkCommandBuffer, VkPipelineStageFlags s, VkPipelineStageFlags d, VkDependencyFlags f,
                                                uint32_t mc, const VkMemoryBarrier* m, uint32_t bc, const VkBufferMemoryBarrier* b, uint32_t ic, const VkImageMemoryBarrier* i) {
    rec("CmdPipelineBarrier");
    if (!s || !d) err("CmdPipelineBarrier with a zero stage mask");
    std::lock_guard<std::mutex> lk(state().m);
    state().barriers.push_back({s, d, f, {m, m + mc}, {b, b + bc}, {i, i + ic}});
}
VKAPI_ATTR void VKAPI_CALL m_CmdSetEvent(VkCommandBuffer, VkEvent e, VkPipelineStageFlags s) {
    rec("CmdSetEvent"); if (!s) err("CmdSetEvent with zero stage mask");
    std::lock_guard<std::mutex> lk(state().m); state().set_events.push_back({e, s});
}
VKAPI_ATTR void VKAPI_CALL m_CmdResetEvent(VkCommandBuffer, VkEvent e, VkPipelineStageFlags s) {
    rec("CmdResetEvent"); if (!s) err("CmdResetEvent with zero stage mask");
    std::lock_guard<std::mutex> lk(state().m); state().reset_events.push_back({e, s});
}
VKAPI_ATTR void VKAPI_CALL m_CmdWaitEvents(VkCommandBuffer, uint32_t ec, const VkEvent* e, VkPipelineStageFlags s, VkPipelineStageFlags d,
                                           uint32_t mc, const VkMemoryBarrier* m, uint32_t bc, const VkBufferMemoryBarrier* b, uint32_t ic, const VkImageMemoryBarrier* i) {
    rec("CmdWaitEvents");
    if (!s || !d) err("CmdWaitEvents with a zero stage mask");
    std::lock_guard<std::mutex> lk(state().m);
    for (uint32_t k = 0; k < ec; ++k) state().waits.push_back({e[k], {s, d, 0, {m, m + mc}, {b, b + bc}, {i, i + ic}}});
}
VKAPI_ATTR void VKAPI_CALL m_CmdWriteTimestamp(VkCommandBuffer, VkPipelineStageFlagBits s, VkQueryPool, uint32_t q) {
    rec("CmdWriteTimestamp");
    std::lock_guard<std::mutex> lk(state().m); state().timestamps.push_back({s, q});
}

// ---------------------------------------------------------------------- copies
VKAPI_ATTR void VKAPI_CALL m_CmdCopyBuffer(VkCommandBuffer, VkBuffer, VkBuffer, uint32_t n, const VkBufferCopy* r) {
    rec("CmdCopyBuffer");
    std::lock_guard<std::mutex> lk(state().m); state().copies.push_back({"buffer", n, {r, r + n}, {}});
}
VKAPI_ATTR void VKAPI_CALL m_CmdCopyImage(VkCommandBuffer, VkImage, VkImageLayout, VkImage, VkImageLayout, uint32_t n, const VkImageCopy*) {
    rec("CmdCopyImage"); std::lock_guard<std::mutex> lk(state().m); state().copies.push_back({"image", n, {}, {}});
}
VKAPI_ATTR void VKAPI_CALL m_CmdBlitImage(VkCommandBuffer, VkImage, VkImageLayout, VkImage, VkImageLayout, uint32_t n, const VkImageBlit*, VkFilter f) {
    rec("CmdBlitImage"); std::lock_guard<std::mutex> lk(state().m); state().copies.push_back({"blit", n, {}, f});
}
VKAPI_ATTR void VKAPI_CALL m_CmdCopyBufferToImage(VkCommandBuffer, VkBuffer, VkImage, VkImageLayout, uint32_t n, const VkBufferImageCopy*) {
    rec("CmdCopyBufferToImage"); std::lock_guard<std::mutex> lk(state().m); state().copies.push_back({"buf2img", n, {}, {}});
}
VKAPI_ATTR void VKAPI_CALL m_CmdCopyImageToBuffer(VkCommandBuffer, VkImage, VkImageLayout, VkBuffer, uint32_t n, const VkBufferImageCopy*) {
    rec("CmdCopyImageToBuffer"); std::lock_guard<std::mutex> lk(state().m); state().copies.push_back({"img2buf", n, {}, {}});
}
VKAPI_ATTR void VKAPI_CALL m_CmdResolveImage(VkCommandBuffer, VkImage, VkImageLayout, VkImage, VkImageLayout, uint32_t n, const VkImageResolve*) {
    rec("CmdResolveImage"); std::lock_guard<std::mutex> lk(state().m); state().copies.push_back({"resolve", n, {}, {}});
}

// ------------------------------------------------- native extension functions
VKAPI_ATTR void VKAPI_CALL n_CmdPipelineBarrier2(VkCommandBuffer, const VkDependencyInfo*) { rec("native:CmdPipelineBarrier2KHR"); }
VKAPI_ATTR void VKAPI_CALL n_CmdBeginRendering(VkCommandBuffer, const VkRenderingInfo*) { rec("native:CmdBeginRenderingKHR"); }
VKAPI_ATTR void VKAPI_CALL n_CmdEndRendering(VkCommandBuffer) { rec("native:CmdEndRenderingKHR"); }
VKAPI_ATTR void VKAPI_CALL n_CmdPushDescriptorSet(VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout, uint32_t, uint32_t, const VkWriteDescriptorSet*) { rec("native:CmdPushDescriptorSetKHR"); }

struct Entry { const char* name; PFN_vkVoidFunction fn; const char* needs_ext; };
#define E(n) {"vk" #n, reinterpret_cast<PFN_vkVoidFunction>(&m_##n), nullptr}
const Entry kDevice[] = {
    E(DestroyDevice), E(QueueSubmit), E(CreateImage), E(DestroyImage), E(CreateImageView), E(DestroyImageView),
    {"vkCreateSwapchainKHR", reinterpret_cast<PFN_vkVoidFunction>(&m_CreateSwapchainKHR), "VK_KHR_swapchain"},
    {"vkDestroySwapchainKHR", reinterpret_cast<PFN_vkVoidFunction>(&m_DestroySwapchainKHR), "VK_KHR_swapchain"},
    {"vkGetSwapchainImagesKHR", reinterpret_cast<PFN_vkVoidFunction>(&m_GetSwapchainImagesKHR), "VK_KHR_swapchain"},
    E(CreateDescriptorSetLayout), E(DestroyDescriptorSetLayout), E(CreatePipelineLayout), E(DestroyPipelineLayout),
    E(CreateDescriptorPool), E(DestroyDescriptorPool), E(ResetDescriptorPool), E(AllocateDescriptorSets),
    E(UpdateDescriptorSets), E(CmdBindDescriptorSets), E(AllocateCommandBuffers), E(FreeCommandBuffers),
    E(ResetCommandBuffer), E(ResetCommandPool), E(DestroyCommandPool), E(BeginCommandBuffer), E(EndCommandBuffer),
    E(CreateRenderPass2), E(DestroyRenderPass), E(CreateFramebuffer), E(DestroyFramebuffer),
    E(CmdBeginRenderPass), E(CmdEndRenderPass), E(CreateGraphicsPipelines),
    E(CmdPipelineBarrier), E(CmdSetEvent), E(CmdResetEvent), E(CmdWaitEvents), E(CmdWriteTimestamp),
    E(CmdCopyBuffer), E(CmdCopyImage), E(CmdBlitImage), E(CmdCopyBufferToImage), E(CmdCopyImageToBuffer), E(CmdResolveImage),
    {"vkCmdPipelineBarrier2KHR", reinterpret_cast<PFN_vkVoidFunction>(&n_CmdPipelineBarrier2), "VK_KHR_synchronization2"},
    {"vkCmdBeginRenderingKHR", reinterpret_cast<PFN_vkVoidFunction>(&n_CmdBeginRendering), "VK_KHR_dynamic_rendering"},
    {"vkCmdEndRenderingKHR", reinterpret_cast<PFN_vkVoidFunction>(&n_CmdEndRendering), "VK_KHR_dynamic_rendering"},
    {"vkCmdPushDescriptorSetKHR", reinterpret_cast<PFN_vkVoidFunction>(&n_CmdPushDescriptorSet), "VK_KHR_push_descriptor"},
};
#undef E
#define IE(n) {"vk" #n, reinterpret_cast<PFN_vkVoidFunction>(&m_##n), nullptr}
const Entry kInstance[] = {
    IE(CreateInstance), IE(DestroyInstance), IE(GetPhysicalDeviceProperties), IE(EnumerateDeviceExtensionProperties),
    IE(CreateDevice), IE(GetPhysicalDeviceFeatures2), IE(GetPhysicalDeviceProperties2),
    {"vkGetPhysicalDeviceFeatures2KHR", reinterpret_cast<PFN_vkVoidFunction>(&m_GetPhysicalDeviceFeatures2), nullptr},
    {"vkGetPhysicalDeviceProperties2KHR", reinterpret_cast<PFN_vkVoidFunction>(&m_GetPhysicalDeviceProperties2), nullptr},
    {"vkGetDeviceProcAddr", reinterpret_cast<PFN_vkVoidFunction>(&gdpa), nullptr},
};
#undef IE

} // namespace

State& state() { static State s; return s; }

void reset(const Config& cfg) {
    // Called only while no other thread uses the mock (fixture construction), so the state
    // (including its mutex) can simply be rebuilt.
    auto& s = state();
    s.~State();
    new (&s) State();
    s.cfg = cfg;
}

int State::count(const std::string& name) const {
    return static_cast<int>(std::count(calls.begin(), calls.end(), name));
}

VkQueue make_queue(VkDevice device) { return mkobj<VkQueue>(key_of(device)); }

PFN_vkVoidFunction VKAPI_CALL gdpa(VkDevice, const char* name) {
    for (const auto& e : kDevice)
        if (!std::strcmp(e.name, name) && (!e.needs_ext || has_ext(e.needs_ext))) return e.fn;
    return nullptr;
}
PFN_vkVoidFunction VKAPI_CALL gipa(VkInstance, const char* name) {
    for (const auto& e : kInstance) if (!std::strcmp(e.name, name)) return e.fn;
    return nullptr;
}

// ------------------------------------------------------------------ loader sim
VkResult App::create_instance() {
    VkLayerInstanceLink link{nullptr, &mock::gipa, nullptr};
    VkLayerInstanceCreateInfo lci{};
    lci.sType = VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO;
    lci.function = VK_LAYER_LINK_INFO;
    lci.u.pLayerInfo = &link;
    VkInstanceCreateInfo ci = vk_struct<VkInstanceCreateInfo>(VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO);
    ci.pNext = &lci;
    // Like the real loader, ask with a non-null instance handle the layer does not know yet.
    static void* loader_instance_object[1] = {nullptr};
    auto create = reinterpret_cast<PFN_vkCreateInstance>(v13e::layer::GetInstanceProcAddrImpl(
        reinterpret_cast<VkInstance>(loader_instance_object), "vkCreateInstance"));
    if (!create) return VK_ERROR_INITIALIZATION_FAILED;
    VkResult r = create(&ci, nullptr, &instance);
    if (r != VK_SUCCESS) return r;
    igipa = &v13e::layer::GetInstanceProcAddrImpl;
    pd = g_pd;
    return VK_SUCCESS;
}

VkResult App::create_device(const std::vector<const char*>& exts, const void* pnext) {
    VkLayerDeviceLink link{nullptr, &mock::gipa, &mock::gdpa};
    VkLayerDeviceCreateInfo lci{};
    lci.sType = VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO;
    lci.function = VK_LAYER_LINK_INFO;
    lci.u.pLayerInfo = &link;
    lci.pNext = pnext; // like the real loader: its structure heads the chain, the application's follows
    VkDeviceCreateInfo ci = vk_struct<VkDeviceCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO);
    ci.pNext = &lci;
    ci.enabledExtensionCount = static_cast<uint32_t>(exts.size());
    ci.ppEnabledExtensionNames = exts.empty() ? nullptr : exts.data();
    auto create = ifn<PFN_vkCreateDevice>("vkCreateDevice");
    VkResult r = create(pd, &ci, nullptr, &device);
    if (r != VK_SUCCESS) return r;
    igdpa = &v13e::layer::GetDeviceProcAddrImpl;
    queue = make_queue(device);
    return VK_SUCCESS;
}

void App::destroy_device() {
    if (!device) return;
    fn<PFN_vkDestroyDevice>("vkDestroyDevice")(device, nullptr);
    device = VK_NULL_HANDLE;
}
void App::destroy_instance() {
    if (!instance) return;
    ifn<PFN_vkDestroyInstance>("vkDestroyInstance")(instance, nullptr);
    instance = VK_NULL_HANDLE;
}

} // namespace mock
