// Minimal Vulkan 1.2 ICD without sync2 / dynamic rendering / push descriptor, used
// to run the layer under the REAL Vulkan loader (Linux). It renders nothing; it
// counts calls and records protocol violations a real 1.2 driver would reject.
#include <vulkan/vk_icd.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace {
std::mutex g_m;
std::map<std::string, int> g_calls;
std::atomic<uint64_t> g_next{0x1000};

void rec(const char* n) { std::lock_guard<std::mutex> lk(g_m); ++g_calls[n]; }
void violation(const char* what) { std::fprintf(stderr, "mock ICD violation: %s\n", what); rec("violation"); }

struct Dispatchable { VK_LOADER_DATA loader; };
template <class H> H new_dispatchable() {
    auto* o = new Dispatchable;
    set_loader_magic_value(o);
    return reinterpret_cast<H>(o);
}
template <class H> void delete_dispatchable(H h) { delete reinterpret_cast<Dispatchable*>(h); }
template <class H> H new_handle() { return (H)(uintptr_t)g_next.fetch_add(1); }

VkPhysicalDevice g_pd = VK_NULL_HANDLE;
VkQueue g_queue = VK_NULL_HANDLE;
std::map<uint64_t, std::vector<VkCommandBuffer>> g_pool_cbs; // guarded by g_m

#define ICD(ret, name) VKAPI_ATTR ret VKAPI_CALL icd_##name

ICD(VkResult, EnumerateInstanceVersion)(uint32_t* v) { *v = VK_MAKE_API_VERSION(0, 1, 2, 170); return VK_SUCCESS; }
ICD(VkResult, EnumerateInstanceExtensionProperties)(const char*, uint32_t* n, VkExtensionProperties*) { *n = 0; return VK_SUCCESS; }
ICD(VkResult, CreateInstance)(const VkInstanceCreateInfo*, const VkAllocationCallbacks*, VkInstance* out) {
    *out = new_dispatchable<VkInstance>();
    g_pd = new_dispatchable<VkPhysicalDevice>();
    return VK_SUCCESS;
}
ICD(void, DestroyInstance)(VkInstance i, const VkAllocationCallbacks*) {
    delete_dispatchable(i);
    delete_dispatchable(g_pd);
}
ICD(VkResult, EnumeratePhysicalDevices)(VkInstance, uint32_t* n, VkPhysicalDevice* out) {
    if (!out) { *n = 1; return VK_SUCCESS; }
    if (*n < 1) return VK_INCOMPLETE;
    *n = 1; out[0] = g_pd;
    return VK_SUCCESS;
}
ICD(void, GetPhysicalDeviceProperties)(VkPhysicalDevice, VkPhysicalDeviceProperties* p) {
    *p = {};
    p->apiVersion = VK_MAKE_API_VERSION(0, 1, 2, 170);
    p->vendorID = 0x1002;
    p->deviceType = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    p->limits.maxColorAttachments = 8;
    std::strcpy(p->deviceName, "V13E mock ICD (no real GPU)");
}
ICD(void, GetPhysicalDeviceProperties2)(VkPhysicalDevice pd, VkPhysicalDeviceProperties2* p) {
    icd_GetPhysicalDeviceProperties(pd, &p->properties);
    for (auto* n = static_cast<VkBaseOutStructure*>(p->pNext); n; n = n->pNext)
        if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES) {
            auto* r = reinterpret_cast<VkPhysicalDeviceDepthStencilResolveProperties*>(n);
            r->supportedDepthResolveModes = r->supportedStencilResolveModes = VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;
        }
}
ICD(void, GetPhysicalDeviceFeatures)(VkPhysicalDevice, VkPhysicalDeviceFeatures* f) { *f = {}; }
ICD(void, GetPhysicalDeviceFeatures2)(VkPhysicalDevice, VkPhysicalDeviceFeatures2* f) {
    for (auto* n = static_cast<VkBaseOutStructure*>(f->pNext); n; n = n->pNext) {
        if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES)
            reinterpret_cast<VkPhysicalDeviceVulkan11Features*>(n)->multiview = VK_TRUE;
        if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES)
            reinterpret_cast<VkPhysicalDeviceVulkan12Features*>(n)->timelineSemaphore = VK_TRUE;
    }
}
ICD(void, GetPhysicalDeviceFormatProperties)(VkPhysicalDevice, VkFormat, VkFormatProperties* p) { *p = {}; }
ICD(void, GetPhysicalDeviceFormatProperties2)(VkPhysicalDevice, VkFormat, VkFormatProperties2* p) { p->formatProperties = {}; }
ICD(VkResult, GetPhysicalDeviceImageFormatProperties)(VkPhysicalDevice, VkFormat, VkImageType, VkImageTiling, VkImageUsageFlags, VkImageCreateFlags, VkImageFormatProperties*) { return VK_ERROR_FORMAT_NOT_SUPPORTED; }
ICD(VkResult, GetPhysicalDeviceImageFormatProperties2)(VkPhysicalDevice, const VkPhysicalDeviceImageFormatInfo2*, VkImageFormatProperties2*) { return VK_ERROR_FORMAT_NOT_SUPPORTED; }
ICD(void, GetPhysicalDeviceQueueFamilyProperties)(VkPhysicalDevice, uint32_t* n, VkQueueFamilyProperties* p) {
    if (p && *n) { p[0] = {}; p[0].queueFlags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT; p[0].queueCount = 1; }
    *n = 1;
}
ICD(void, GetPhysicalDeviceQueueFamilyProperties2)(VkPhysicalDevice pd, uint32_t* n, VkQueueFamilyProperties2* p) {
    icd_GetPhysicalDeviceQueueFamilyProperties(pd, n, p ? &p[0].queueFamilyProperties : nullptr);
}
ICD(void, GetPhysicalDeviceMemoryProperties)(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties* p) { *p = {}; }
ICD(void, GetPhysicalDeviceMemoryProperties2)(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties2* p) { p->memoryProperties = {}; }
ICD(void, GetPhysicalDeviceSparseImageFormatProperties)(VkPhysicalDevice, VkFormat, VkImageType, VkSampleCountFlagBits, VkImageUsageFlags, VkImageTiling, uint32_t* n, VkSparseImageFormatProperties*) { *n = 0; }
ICD(void, GetPhysicalDeviceSparseImageFormatProperties2)(VkPhysicalDevice, const VkPhysicalDeviceSparseImageFormatInfo2*, uint32_t* n, VkSparseImageFormatProperties2*) { *n = 0; }
ICD(VkResult, EnumerateDeviceExtensionProperties)(VkPhysicalDevice, const char*, uint32_t* n, VkExtensionProperties*) { *n = 0; return VK_SUCCESS; }
ICD(VkResult, EnumerateDeviceLayerProperties)(VkPhysicalDevice, uint32_t* n, VkLayerProperties*) { *n = 0; return VK_SUCCESS; }

ICD(VkResult, CreateDevice)(VkPhysicalDevice, const VkDeviceCreateInfo* ci, const VkAllocationCallbacks*, VkDevice* out) {
    if (ci->enabledExtensionCount) return VK_ERROR_EXTENSION_NOT_PRESENT; // this driver has none
    *out = new_dispatchable<VkDevice>();
    g_queue = new_dispatchable<VkQueue>();
    return VK_SUCCESS;
}
ICD(void, DestroyDevice)(VkDevice d, const VkAllocationCallbacks*) { rec("DestroyDevice"); delete_dispatchable(g_queue); delete_dispatchable(d); }
ICD(void, GetDeviceQueue)(VkDevice, uint32_t, uint32_t, VkQueue* q) { *q = g_queue; }
ICD(VkResult, QueueSubmit)(VkQueue, uint32_t, const VkSubmitInfo*, VkFence) { rec("QueueSubmit"); return VK_SUCCESS; }
ICD(VkResult, DeviceWaitIdle)(VkDevice) { return VK_SUCCESS; }

#define SIMPLE_CREATE(Name, Info, Handle) \
    ICD(VkResult, Name)(VkDevice, const Info*, const VkAllocationCallbacks*, Handle* o) { rec(#Name); *o = new_handle<Handle>(); return VK_SUCCESS; }
#define SIMPLE_DESTROY(Name, Handle) \
    ICD(void, Name)(VkDevice, Handle, const VkAllocationCallbacks*) { rec(#Name); }
SIMPLE_CREATE(CreateImage, VkImageCreateInfo, VkImage)
SIMPLE_DESTROY(DestroyImage, VkImage)
SIMPLE_CREATE(CreateImageView, VkImageViewCreateInfo, VkImageView)
SIMPLE_DESTROY(DestroyImageView, VkImageView)
SIMPLE_CREATE(CreateCommandPool, VkCommandPoolCreateInfo, VkCommandPool)
SIMPLE_CREATE(CreatePipelineLayout, VkPipelineLayoutCreateInfo, VkPipelineLayout)
SIMPLE_DESTROY(DestroyPipelineLayout, VkPipelineLayout)
SIMPLE_CREATE(CreateDescriptorPool, VkDescriptorPoolCreateInfo, VkDescriptorPool)
SIMPLE_DESTROY(DestroyDescriptorPool, VkDescriptorPool)
SIMPLE_DESTROY(DestroyDescriptorSetLayout, VkDescriptorSetLayout)
SIMPLE_CREATE(CreateRenderPass, VkRenderPassCreateInfo, VkRenderPass)
SIMPLE_CREATE(CreateRenderPass2, VkRenderPassCreateInfo2, VkRenderPass)
SIMPLE_DESTROY(DestroyRenderPass, VkRenderPass)
SIMPLE_CREATE(CreateFramebuffer, VkFramebufferCreateInfo, VkFramebuffer)
SIMPLE_DESTROY(DestroyFramebuffer, VkFramebuffer)
SIMPLE_DESTROY(DestroyPipeline, VkPipeline)

ICD(VkResult, CreateDescriptorSetLayout)(VkDevice, const VkDescriptorSetLayoutCreateInfo* ci, const VkAllocationCallbacks*, VkDescriptorSetLayout* o) {
    if (ci->flags & VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR) violation("PUSH flag on a driver without push descriptors");
    rec("CreateDescriptorSetLayout"); *o = new_handle<VkDescriptorSetLayout>(); return VK_SUCCESS;
}
ICD(VkResult, CreateGraphicsPipelines)(VkDevice, VkPipelineCache, uint32_t n, const VkGraphicsPipelineCreateInfo* ci, const VkAllocationCallbacks*, VkPipeline* o) {
    for (uint32_t i = 0; i < n; ++i) {
        if (!ci[i].renderPass) violation("pipeline without render pass");
        o[i] = new_handle<VkPipeline>();
    }
    rec("CreateGraphicsPipelines"); return VK_SUCCESS;
}
ICD(VkResult, AllocateDescriptorSets)(VkDevice, const VkDescriptorSetAllocateInfo* ai, VkDescriptorSet* out) {
    for (uint32_t i = 0; i < ai->descriptorSetCount; ++i) out[i] = new_handle<VkDescriptorSet>();
    rec("AllocateDescriptorSets"); return VK_SUCCESS;
}
ICD(VkResult, ResetDescriptorPool)(VkDevice, VkDescriptorPool, VkDescriptorPoolResetFlags) { rec("ResetDescriptorPool"); return VK_SUCCESS; }
ICD(void, UpdateDescriptorSets)(VkDevice, uint32_t, const VkWriteDescriptorSet*, uint32_t, const VkCopyDescriptorSet*) { rec("UpdateDescriptorSets"); }

ICD(VkResult, AllocateCommandBuffers)(VkDevice, const VkCommandBufferAllocateInfo* ai, VkCommandBuffer* out) {
    std::lock_guard<std::mutex> lk(g_m);
    for (uint32_t i = 0; i < ai->commandBufferCount; ++i) {
        out[i] = new_dispatchable<VkCommandBuffer>();
        g_pool_cbs[(uint64_t)ai->commandPool].push_back(out[i]);
    }
    return VK_SUCCESS;
}
ICD(void, FreeCommandBuffers)(VkDevice, VkCommandPool pool, uint32_t n, const VkCommandBuffer* cbs) {
    std::lock_guard<std::mutex> lk(g_m);
    auto& v = g_pool_cbs[(uint64_t)pool];
    for (uint32_t i = 0; i < n; ++i) {
        v.erase(std::remove(v.begin(), v.end(), cbs[i]), v.end());
        delete_dispatchable(cbs[i]);
    }
}
ICD(void, DestroyCommandPool)(VkDevice, VkCommandPool pool, const VkAllocationCallbacks*) {
    std::lock_guard<std::mutex> lk(g_m);
    for (auto cb : g_pool_cbs[(uint64_t)pool]) delete_dispatchable(cb); // like a real driver
    g_pool_cbs.erase((uint64_t)pool);
}
ICD(VkResult, ResetCommandBuffer)(VkCommandBuffer, VkCommandBufferResetFlags) { return VK_SUCCESS; }
ICD(VkResult, ResetCommandPool)(VkDevice, VkCommandPool, VkCommandPoolResetFlags) { return VK_SUCCESS; }
ICD(VkResult, BeginCommandBuffer)(VkCommandBuffer, const VkCommandBufferBeginInfo*) { rec("BeginCommandBuffer"); return VK_SUCCESS; }
ICD(VkResult, EndCommandBuffer)(VkCommandBuffer) { rec("EndCommandBuffer"); return VK_SUCCESS; }

ICD(void, CmdBeginRenderPass)(VkCommandBuffer, const VkRenderPassBeginInfo*, VkSubpassContents) { rec("CmdBeginRenderPass"); }
ICD(void, CmdEndRenderPass)(VkCommandBuffer) { rec("CmdEndRenderPass"); }
ICD(void, CmdBindDescriptorSets)(VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout, uint32_t, uint32_t, const VkDescriptorSet*, uint32_t, const uint32_t*) { rec("CmdBindDescriptorSets"); }
ICD(void, CmdPipelineBarrier)(VkCommandBuffer, VkPipelineStageFlags s, VkPipelineStageFlags d, VkDependencyFlags, uint32_t, const VkMemoryBarrier*, uint32_t, const VkBufferMemoryBarrier*, uint32_t, const VkImageMemoryBarrier*) {
    if (!s || !d) violation("zero stage mask");
    rec("CmdPipelineBarrier");
}
ICD(void, CmdSetEvent)(VkCommandBuffer, VkEvent, VkPipelineStageFlags) { rec("CmdSetEvent"); }
ICD(void, CmdResetEvent)(VkCommandBuffer, VkEvent, VkPipelineStageFlags) { rec("CmdResetEvent"); }
ICD(void, CmdWaitEvents)(VkCommandBuffer, uint32_t, const VkEvent*, VkPipelineStageFlags, VkPipelineStageFlags, uint32_t, const VkMemoryBarrier*, uint32_t, const VkBufferMemoryBarrier*, uint32_t, const VkImageMemoryBarrier*) { rec("CmdWaitEvents"); }
ICD(void, CmdWriteTimestamp)(VkCommandBuffer, VkPipelineStageFlagBits, VkQueryPool, uint32_t) { rec("CmdWriteTimestamp"); }
ICD(void, CmdCopyBuffer)(VkCommandBuffer, VkBuffer, VkBuffer, uint32_t, const VkBufferCopy*) { rec("CmdCopyBuffer"); }

PFN_vkVoidFunction VKAPI_CALL icd_GetDeviceProcAddr(VkDevice, const char* name);

#define E(n) if (!std::strcmp(name, "vk" #n)) return reinterpret_cast<PFN_vkVoidFunction>(&icd_##n)
PFN_vkVoidFunction device_proc(const char* name) {
    E(GetDeviceProcAddr); E(DestroyDevice); E(GetDeviceQueue); E(QueueSubmit); E(DeviceWaitIdle);
    E(CreateImage); E(DestroyImage); E(CreateImageView); E(DestroyImageView);
    E(CreateCommandPool); E(DestroyCommandPool); E(ResetCommandPool);
    E(AllocateCommandBuffers); E(FreeCommandBuffers); E(ResetCommandBuffer); E(BeginCommandBuffer); E(EndCommandBuffer);
    E(CreateDescriptorSetLayout); E(DestroyDescriptorSetLayout); E(CreatePipelineLayout); E(DestroyPipelineLayout);
    E(CreateDescriptorPool); E(DestroyDescriptorPool); E(ResetDescriptorPool); E(AllocateDescriptorSets); E(UpdateDescriptorSets);
    E(CreateRenderPass); E(CreateRenderPass2); E(DestroyRenderPass); E(CreateFramebuffer); E(DestroyFramebuffer);
    E(CreateGraphicsPipelines); E(DestroyPipeline);
    E(CmdBeginRenderPass); E(CmdEndRenderPass); E(CmdBindDescriptorSets); E(CmdPipelineBarrier); E(CmdCopyBuffer);
    E(CmdSetEvent); E(CmdResetEvent); E(CmdWaitEvents); E(CmdWriteTimestamp);
    return nullptr;
}
PFN_vkVoidFunction VKAPI_CALL icd_GetDeviceProcAddr(VkDevice, const char* name) { return device_proc(name); }

PFN_vkVoidFunction instance_proc(const char* name) {
    E(EnumerateInstanceVersion); E(EnumerateInstanceExtensionProperties); E(CreateInstance); E(DestroyInstance);
    E(EnumeratePhysicalDevices); E(GetPhysicalDeviceProperties); E(GetPhysicalDeviceProperties2);
    E(GetPhysicalDeviceFeatures); E(GetPhysicalDeviceFeatures2);
    E(GetPhysicalDeviceFormatProperties); E(GetPhysicalDeviceFormatProperties2);
    E(GetPhysicalDeviceImageFormatProperties); E(GetPhysicalDeviceImageFormatProperties2);
    E(GetPhysicalDeviceQueueFamilyProperties); E(GetPhysicalDeviceQueueFamilyProperties2);
    E(GetPhysicalDeviceMemoryProperties); E(GetPhysicalDeviceMemoryProperties2);
    E(GetPhysicalDeviceSparseImageFormatProperties); E(GetPhysicalDeviceSparseImageFormatProperties2);
    E(EnumerateDeviceExtensionProperties); E(EnumerateDeviceLayerProperties); E(CreateDevice);
    return device_proc(name);
}
#undef E
} // namespace

extern "C" {
__attribute__((visibility("default"))) VKAPI_ATTR VkResult VKAPI_CALL vk_icdNegotiateLoaderICDInterfaceVersion(uint32_t* v) {
    if (*v > 5) *v = 5;
    return VK_SUCCESS;
}
__attribute__((visibility("default"))) VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance, const char* name) {
    return instance_proc(name);
}
// Test hook: number of times the "driver" saw a call.
__attribute__((visibility("default"))) int mockicd_count(const char* name) {
    std::lock_guard<std::mutex> lk(g_m);
    auto it = g_calls.find(name);
    return it == g_calls.end() ? 0 : it->second;
}
}
