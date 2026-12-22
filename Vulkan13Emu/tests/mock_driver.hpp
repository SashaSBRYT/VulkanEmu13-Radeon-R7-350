#pragma once
// A recording fake Vulkan driver used as the "next layer" in tests, plus a minimal
// loader simulator. It behaves like a real driver in the ways that matter here:
//  * vkCreateDevice REJECTS extension names it does not implement,
//  * descriptor pools really run out of space,
//  * it records every call with the arguments the layer passed down.
#include <vulkan/vulkan.h>

#include <mutex>
#include <string>
#include <vector>

namespace mock {

struct Config {
    uint32_t api = VK_MAKE_API_VERSION(0, 1, 2, 170);
    std::vector<std::string> exts;            // device extensions the "driver" implements
    bool sync2_feature = true;                // reported when the sync2 extension is listed
    bool dr_feature = true;
    bool timeline = true, separate_ds = true, multiview = true, protected_mem = false;
    VkResolveModeFlags depth_resolve = VK_RESOLVE_MODE_SAMPLE_ZERO_BIT | VK_RESOLVE_MODE_AVERAGE_BIT;
    VkResolveModeFlags stencil_resolve = VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;
    bool independent_resolve = false, independent_resolve_none = true;
    uint32_t native_max_push_descriptors = 99; // reported only when the driver lists push_descriptor
};

struct BarrierRec {
    VkPipelineStageFlags src = 0, dst = 0;
    VkDependencyFlags flags = 0;
    std::vector<VkMemoryBarrier> mem;
    std::vector<VkBufferMemoryBarrier> buf;
    std::vector<VkImageMemoryBarrier> img;
};
struct WaitRec { VkEvent event; BarrierRec b; };
struct SubmitRec {
    std::vector<VkSemaphore> wait_sem, signal_sem;
    std::vector<VkPipelineStageFlags> wait_stage;
    std::vector<VkCommandBuffer> cbs;
    std::vector<uint64_t> wait_val, signal_val;
    bool has_timeline = false, has_protected = false;
    VkFence fence = VK_NULL_HANDLE;
};
struct RpRec {
    VkRenderPass handle{};
    std::vector<VkAttachmentDescription2> att;
    std::vector<uint32_t> color, resolve; // attachment indices (VK_ATTACHMENT_UNUSED allowed)
    uint32_t ds = VK_ATTACHMENT_UNUSED, ds_resolve = VK_ATTACHMENT_UNUSED;
    uint32_t view_mask = 0;
    bool has_ds_resolve = false;
    VkResolveModeFlagBits depth_mode = VK_RESOLVE_MODE_NONE, stencil_mode = VK_RESOLVE_MODE_NONE;
};
struct FbRec { VkFramebuffer handle{}; VkRenderPass rp{}; std::vector<VkImageView> views; uint32_t w = 0, h = 0, layers = 0; };
struct BeginRpRec {
    VkRenderPass rp{}; VkFramebuffer fb{}; VkRect2D area{};
    std::vector<VkClearValue> clears; VkSubpassContents contents{};
};
struct PipelineRec { VkRenderPass rp{}; uint32_t subpass = 0; };
struct SetLayoutRec { VkDescriptorSetLayoutCreateFlags flags = 0; uint32_t bindings = 0; };
struct PoolRec { uint32_t max_sets = 0, used = 0; bool alive = true; uint32_t resets = 0; };
struct WriteRec {
    VkDescriptorSet set{}; uint32_t binding = 0, element = 0, count = 0; VkDescriptorType type{};
    std::vector<VkDescriptorImageInfo> images; std::vector<VkDescriptorBufferInfo> buffers; std::vector<VkBufferView> texels;
};
struct BindSetsRec { VkPipelineBindPoint bp{}; VkPipelineLayout layout{}; uint32_t first = 0; std::vector<VkDescriptorSet> sets; uint32_t dyn = 0; };
struct BeginCbRec { VkCommandBuffer cb{}; VkCommandBufferUsageFlags flags = 0; VkRenderPass inh_rp{}; uint32_t inh_subpass = 0; VkFramebuffer inh_fb{}; };
struct CopyRec { std::string what; uint32_t regions = 0; std::vector<VkBufferCopy> buffer_regions; VkFilter filter{}; };

struct State {
    Config cfg;
    std::mutex m;
    std::vector<std::string> calls; // ordered names of every recorded call
    // device creation
    std::vector<std::string> device_exts_seen;
    std::vector<VkStructureType> device_chain_seen;
    uint32_t devices_created = 0, devices_destroyed = 0;
    // records
    std::vector<BarrierRec> barriers;
    std::vector<WaitRec> waits;
    std::vector<std::pair<VkEvent, VkPipelineStageFlags>> set_events, reset_events;
    std::vector<std::pair<VkPipelineStageFlagBits, uint32_t>> timestamps;
    std::vector<SubmitRec> submits;
    std::vector<RpRec> render_passes;
    std::vector<FbRec> framebuffers;
    std::vector<BeginRpRec> begin_rp;
    std::vector<PipelineRec> pipelines;
    std::vector<SetLayoutRec> set_layouts;
    std::vector<PoolRec> pools;
    std::vector<WriteRec> writes;
    std::vector<BindSetsRec> binds;
    std::vector<BeginCbRec> begin_cb;
    std::vector<CopyRec> copies;
    uint32_t rp_destroyed = 0, fb_destroyed = 0, pool_destroyed = 0, end_rp = 0, cbs_freed = 0;
    uint32_t sets_allocated = 0;
    // protocol violations the mock detected (a real driver would crash or return errors)
    std::vector<std::string> errors;
    // fault injection
    VkResult next_end_cb_result = VK_SUCCESS;

    int count(const std::string& name) const;
};

State& state();
void reset(const Config& cfg = Config{});

VkQueue make_queue(VkDevice device);
PFN_vkVoidFunction VKAPI_CALL gipa(VkInstance, const char*);
PFN_vkVoidFunction VKAPI_CALL gdpa(VkDevice, const char*);

// --- loader simulator: drives the real layer through its public entry points -------
struct App {
    VkInstance instance{};
    VkPhysicalDevice pd{};
    VkDevice device{};
    VkQueue queue{};
    PFN_vkGetInstanceProcAddr igipa = nullptr; // the layer's GIPA
    PFN_vkGetDeviceProcAddr igdpa = nullptr;   // the layer's GDPA

    // Creates an instance through the layer. Returns VK_SUCCESS or the failing result.
    VkResult create_instance();
    // Creates a device with the given enabled extensions and extra pNext chain.
    VkResult create_device(const std::vector<const char*>& exts, const void* pnext = nullptr);
    void destroy_device();
    void destroy_instance();
    template <class F> F fn(const char* name) const { return reinterpret_cast<F>(igdpa(device, name)); }
    template <class F> F ifn(const char* name) const { return reinterpret_cast<F>(igipa(instance, name)); }
};

} // namespace mock
