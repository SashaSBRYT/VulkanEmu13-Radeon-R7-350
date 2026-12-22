// End to end: application -> real Vulkan loader -> Vulkan13Emu layer -> mock 1.2 ICD.
// All three required extensions are used together in one command buffer.
#include "test_util.hpp"
#include "vulkan13emu/vk_util.hpp"

#include <dlfcn.h>

using v13e::vk_struct;

namespace {
const char* kLayer = "VK_LAYER_V13E_compat";
PFN_vkGetInstanceProcAddr g_gipa;
int (*g_count)(const char*);

template <class F> F ifn(VkInstance i, const char* n) { return reinterpret_cast<F>(g_gipa(i, n)); }

VkInstance make_instance(bool with_layer) {
    auto app = vk_struct<VkApplicationInfo>(VK_STRUCTURE_TYPE_APPLICATION_INFO);
    app.apiVersion = VK_API_VERSION_1_2;
    auto ci = vk_struct<VkInstanceCreateInfo>(VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO);
    ci.pApplicationInfo = &app;
    if (with_layer) { ci.enabledLayerCount = 1; ci.ppEnabledLayerNames = &kLayer; }
    VkInstance i = VK_NULL_HANDLE;
    ifn<PFN_vkCreateInstance>(VK_NULL_HANDLE, "vkCreateInstance")(&ci, nullptr, &i);
    return i;
}
VkPhysicalDevice first_pd(VkInstance i) {
    uint32_t n = 1;
    VkPhysicalDevice pd = VK_NULL_HANDLE;
    ifn<PFN_vkEnumeratePhysicalDevices>(i, "vkEnumeratePhysicalDevices")(i, &n, &pd);
    return pd;
}
bool lists(VkInstance i, VkPhysicalDevice pd, const char* ext) {
    auto f = ifn<PFN_vkEnumerateDeviceExtensionProperties>(i, "vkEnumerateDeviceExtensionProperties");
    uint32_t n = 0;
    f(pd, nullptr, &n, nullptr);
    std::vector<VkExtensionProperties> v(n);
    if (n) f(pd, nullptr, &n, v.data());
    for (auto& e : v) if (!std::strcmp(e.extensionName, ext)) return true;
    return false;
}
const char* kExts[] = {"VK_KHR_synchronization2", "VK_KHR_dynamic_rendering", "VK_KHR_push_descriptor",
                       "VK_KHR_copy_commands2", "VK_EXT_private_data"};
} // namespace

TEST(without_the_layer_the_driver_has_none_of_the_extensions) {
    VkInstance i = make_instance(false);
    CHECK(i != VK_NULL_HANDLE);
    VkPhysicalDevice pd = first_pd(i);
    for (auto* e : kExts) CHECK(!lists(i, pd, e));
    ifn<PFN_vkDestroyInstance>(i, "vkDestroyInstance")(i, nullptr);
}

TEST(with_the_layer_all_extensions_work_together_through_the_real_loader) {
    VkInstance i = make_instance(true);
    CHECK(i != VK_NULL_HANDLE);
    if (!i) return;
    VkPhysicalDevice pd = first_pd(i);
    for (auto* e : kExts) CHECK(lists(i, pd, e));

    VkPhysicalDeviceProperties props{};
    ifn<PFN_vkGetPhysicalDeviceProperties>(i, "vkGetPhysicalDeviceProperties")(pd, &props);
    CHECK(VK_API_VERSION_MINOR(props.apiVersion) == 2); // the layer never claims 1.3

    auto s2 = vk_struct<VkPhysicalDeviceSynchronization2Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES);
    auto dr = vk_struct<VkPhysicalDeviceDynamicRenderingFeatures>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES);
    s2.pNext = &dr;
    auto f2 = vk_struct<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
    f2.pNext = &s2;
    ifn<PFN_vkGetPhysicalDeviceFeatures2>(i, "vkGetPhysicalDeviceFeatures2")(pd, &f2);
    CHECK(s2.synchronization2 && dr.dynamicRendering);

    float prio = 1.f;
    auto qi = vk_struct<VkDeviceQueueCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO);
    qi.queueCount = 1; qi.pQueuePriorities = &prio;
    auto dci = vk_struct<VkDeviceCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO);
    dci.pNext = &s2;
    dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qi;
    dci.enabledExtensionCount = 5; dci.ppEnabledExtensionNames = kExts;
    VkDevice dev = VK_NULL_HANDLE;
    CHECK(ifn<PFN_vkCreateDevice>(i, "vkCreateDevice")(pd, &dci, nullptr, &dev) == VK_SUCCESS);
    if (!dev) return;
    auto gdpa = ifn<PFN_vkGetDeviceProcAddr>(i, "vkGetDeviceProcAddr");
#define D(n) auto n = reinterpret_cast<PFN_vk##n>(gdpa(dev, "vk" #n)); CHECK(n != nullptr); if (!n) return
    D(GetDeviceQueue); D(QueueSubmit2KHR); D(CreateImage); D(CreateImageView); D(CreateDescriptorSetLayout);
    D(CreatePipelineLayout); D(CreateCommandPool); D(AllocateCommandBuffers); D(BeginCommandBuffer); D(EndCommandBuffer);
    D(CmdBeginRenderingKHR); D(CmdPushDescriptorSetKHR); D(CmdPipelineBarrier2KHR);
    D(CmdCopyBuffer2KHR); D(DestroyCommandPool); D(DestroyPipelineLayout); D(DestroyDescriptorSetLayout);
    D(DestroyImageView); D(DestroyImage); D(DestroyDevice);
#undef D
    VkQueue queue = VK_NULL_HANDLE;
    GetDeviceQueue(dev, 0, 0, &queue);

    auto ici = vk_struct<VkImageCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
    ici.imageType = VK_IMAGE_TYPE_2D; ici.format = VK_FORMAT_R8G8B8A8_UNORM; ici.extent = {64, 64, 1};
    ici.mipLevels = ici.arrayLayers = 1; ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    VkImage img{};
    CHECK(CreateImage(dev, &ici, nullptr, &img) == VK_SUCCESS);
    auto vci = vk_struct<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
    vci.image = img; vci.viewType = VK_IMAGE_VIEW_TYPE_2D; vci.format = ici.format;
    vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageView view{};
    CHECK(CreateImageView(dev, &vci, nullptr, &view) == VK_SUCCESS);

    VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_ALL, nullptr};
    auto li = vk_struct<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
    li.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR; li.bindingCount = 1; li.pBindings = &b;
    VkDescriptorSetLayout sl{};
    CHECK(CreateDescriptorSetLayout(dev, &li, nullptr, &sl) == VK_SUCCESS);
    auto pli = vk_struct<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
    pli.setLayoutCount = 1; pli.pSetLayouts = &sl;
    VkPipelineLayout pl{};
    CHECK(CreatePipelineLayout(dev, &pli, nullptr, &pl) == VK_SUCCESS);

    auto cpi = vk_struct<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
    VkCommandPool pool{};
    CHECK(CreateCommandPool(dev, &cpi, nullptr, &pool) == VK_SUCCESS);
    auto ai = vk_struct<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
    ai.commandPool = pool; ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ai.commandBufferCount = 1;
    VkCommandBuffer cb{};
    CHECK(AllocateCommandBuffers(dev, &ai, &cb) == VK_SUCCESS);
    auto bi = vk_struct<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
    CHECK(BeginCommandBuffer(cb, &bi) == VK_SUCCESS);

    auto ib = vk_struct<VkImageMemoryBarrier2>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2);
    ib.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    ib.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    ib.newLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL; ib.image = img; ib.subresourceRange = vci.subresourceRange;
    auto dep = vk_struct<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
    dep.imageMemoryBarrierCount = 1; dep.pImageMemoryBarriers = &ib;
    CmdPipelineBarrier2KHR(cb, &dep);

    auto att = vk_struct<VkRenderingAttachmentInfo>(VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO);
    att.imageView = view; att.imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    auto ri = vk_struct<VkRenderingInfo>(VK_STRUCTURE_TYPE_RENDERING_INFO);
    ri.renderArea.extent = {64, 64}; ri.layerCount = 1; ri.colorAttachmentCount = 1; ri.pColorAttachments = &att;
    CmdBeginRenderingKHR(cb, &ri);
    VkDescriptorBufferInfo dbi{(VkBuffer)(uintptr_t)0xB0, 0, 16};
    auto w = vk_struct<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    w.descriptorCount = 1; w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; w.pBufferInfo = &dbi;
    CmdPushDescriptorSetKHR(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &w);
    // Extension commands must also work when fetched through vkGetInstanceProcAddr.
    auto end_via_instance = ifn<PFN_vkCmdEndRenderingKHR>(i, "vkCmdEndRenderingKHR");
    CHECK(end_via_instance != nullptr);
    if (end_via_instance) end_via_instance(cb);

    auto region = vk_struct<VkBufferCopy2>(VK_STRUCTURE_TYPE_BUFFER_COPY_2);
    region.size = 16;
    auto copy = vk_struct<VkCopyBufferInfo2>(VK_STRUCTURE_TYPE_COPY_BUFFER_INFO_2);
    copy.srcBuffer = dbi.buffer; copy.dstBuffer = dbi.buffer; copy.regionCount = 1; copy.pRegions = &region;
    CmdCopyBuffer2KHR(cb, &copy);
    CHECK(EndCommandBuffer(cb) == VK_SUCCESS);

    auto cbi = vk_struct<VkCommandBufferSubmitInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO);
    cbi.commandBuffer = cb;
    auto sub = vk_struct<VkSubmitInfo2>(VK_STRUCTURE_TYPE_SUBMIT_INFO_2);
    sub.commandBufferInfoCount = 1; sub.pCommandBufferInfos = &cbi;
    CHECK(QueueSubmit2KHR(queue, 1, &sub, VK_NULL_HANDLE) == VK_SUCCESS);

    CHECK(g_count("CmdPipelineBarrier") == 1);
    CHECK(g_count("CreateRenderPass2") == 1 && g_count("CreateFramebuffer") == 1);
    CHECK(g_count("CmdBeginRenderPass") == 1 && g_count("CmdEndRenderPass") == 1);
    CHECK(g_count("AllocateDescriptorSets") == 1 && g_count("CmdBindDescriptorSets") == 1);
    CHECK(g_count("CmdCopyBuffer") == 1 && g_count("QueueSubmit") == 1);

    DestroyCommandPool(dev, pool, nullptr);
    DestroyPipelineLayout(dev, pl, nullptr);
    DestroyDescriptorSetLayout(dev, sl, nullptr);
    DestroyImageView(dev, view, nullptr);
    DestroyImage(dev, img, nullptr);
    DestroyDevice(dev, nullptr);
    ifn<PFN_vkDestroyInstance>(i, "vkDestroyInstance")(i, nullptr);
    // everything the layer created on its own was destroyed again
    CHECK(g_count("DestroyRenderPass") == g_count("CreateRenderPass2"));
    CHECK(g_count("DestroyFramebuffer") == g_count("CreateFramebuffer"));
    CHECK(g_count("DestroyDescriptorPool") == g_count("CreateDescriptorPool"));
    CHECK(g_count("violation") == 0);
}

int main() {
    void* loader = dlopen("libvulkan.so.1", RTLD_NOW);
    // Keep the mock ICD loaded across instances so its counters stay valid.
    void* icd = dlopen(V13E_MOCK_ICD_PATH, RTLD_NOW);
    if (!loader || !icd) { std::fprintf(stderr, "cannot load loader/mock ICD: %s\n", dlerror()); return 1; }
    g_gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(loader, "vkGetInstanceProcAddr"));
    g_count = reinterpret_cast<int (*)(const char*)>(dlsym(icd, "mockicd_count"));
    return t::run_all("loader");
}
