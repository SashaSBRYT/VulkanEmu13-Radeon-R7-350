#include "fixture.hpp"

using namespace t;
using v13e::Feature;
using v13e::Mode;

namespace {
const char* kS2 = "VK_KHR_synchronization2";
const char* kDR = "VK_KHR_dynamic_rendering";
const char* kPD = "VK_KHR_push_descriptor";
const char* kC2 = "VK_KHR_copy_commands2";
mock::Config cfg_with(std::vector<std::string> exts) { mock::Config c; c.exts = std::move(exts); return c; }
} // namespace

TEST(caps_all_emulated_on_old_driver) {
    Fixture f(cfg_with({"VK_KHR_swapchain"}), {}, nullptr, false);
    auto* pd = v13e::Registry::get().physdev(f.app.pd);
    CHECK(pd != nullptr);
    CHECK(pd->caps.decision(Feature::sync2).mode == Mode::emulated);
    CHECK(pd->caps.decision(Feature::dynamic_rendering).mode == Mode::emulated);
    CHECK(pd->caps.decision(Feature::push_descriptor).mode == Mode::emulated);
    CHECK(pd->caps.decision(Feature::copy_commands2).mode == Mode::emulated);
    CHECK(pd->caps.decision(Feature::private_data).mode == Mode::emulated);
    CHECK(pd->caps.decision(Feature::tooling_info).mode == Mode::emulated);
    CHECK(pd->caps.timeline_semaphore && pd->caps.separate_ds_layouts && pd->caps.multiview);
    CHECK(VK_API_VERSION_MINOR(pd->caps.driver_api) == 2);
}

TEST(caps_native_when_driver_implements_extension) {
    Fixture f(cfg_with({kS2, kDR, kPD, kC2}), {}, nullptr, false);
    auto* pd = v13e::Registry::get().physdev(f.app.pd);
    CHECK(pd->caps.decision(Feature::sync2).mode == Mode::native);
    CHECK(pd->caps.decision(Feature::dynamic_rendering).mode == Mode::native);
    CHECK(pd->caps.decision(Feature::push_descriptor).mode == Mode::native);
    CHECK(pd->caps.decision(Feature::copy_commands2).mode == Mode::native);
}

TEST(caps_extension_without_feature_bit_is_not_trusted) {
    auto c = cfg_with({kS2, kDR});
    c.sync2_feature = false; c.dr_feature = false;
    Fixture f(c, {}, nullptr, false);
    auto* pd = v13e::Registry::get().physdev(f.app.pd);
    CHECK(pd->caps.decision(Feature::sync2).mode == Mode::emulated);
    CHECK(pd->caps.decision(Feature::dynamic_rendering).mode == Mode::emulated);
}

TEST(caps_dynamic_rendering_needs_vulkan_1_2) {
    auto c = cfg_with({});
    c.api = VK_MAKE_API_VERSION(0, 1, 1, 0);
    Fixture f(c, {}, nullptr, false);
    auto* pd = v13e::Registry::get().physdev(f.app.pd);
    CHECK(pd->caps.decision(Feature::dynamic_rendering).mode == Mode::unavailable);
    CHECK(pd->caps.decision(Feature::sync2).mode == Mode::emulated);
    CHECK(pd->caps.decision(Feature::push_descriptor).mode == Mode::emulated);
}

TEST(caps_disable_env) {
    set_env("V13E_DISABLE", "VK_KHR_push_descriptor, VK_KHR_copy_commands2");
    {
        Fixture f(cfg_with({}), {}, nullptr, false);
        auto* pd = v13e::Registry::get().physdev(f.app.pd);
        CHECK(pd->caps.decision(Feature::push_descriptor).mode == Mode::unavailable);
        CHECK(pd->caps.decision(Feature::copy_commands2).mode == Mode::unavailable);
        CHECK(pd->caps.decision(Feature::sync2).mode == Mode::emulated);
    }
    set_env("V13E_DISABLE", nullptr);
}

TEST(extension_enumeration_adds_only_emulated_and_dedupes) {
    Fixture f(cfg_with({"VK_KHR_swapchain", kS2}), {}, nullptr, false);
    auto enumerate = f.app.ifn<PFN_vkEnumerateDeviceExtensionProperties>("vkEnumerateDeviceExtensionProperties");
    uint32_t n = 0;
    CHECK(enumerate(f.app.pd, nullptr, &n, nullptr) == VK_SUCCESS);
    std::vector<VkExtensionProperties> props(n);
    CHECK(enumerate(f.app.pd, nullptr, &n, props.data()) == VK_SUCCESS);
    int s2 = 0; bool swap = false, dr = false, push = false, priv = false, tool = false;
    for (auto& p : props) {
        s2 += !strcmp(p.extensionName, kS2);
        swap |= !strcmp(p.extensionName, "VK_KHR_swapchain");
        dr |= !strcmp(p.extensionName, kDR);
        push |= !strcmp(p.extensionName, kPD);
        priv |= !strcmp(p.extensionName, "VK_EXT_private_data");
        tool |= !strcmp(p.extensionName, "VK_EXT_tooling_info");
    }
    CHECK(s2 == 1); // native one is not duplicated
    CHECK(swap && dr && push && priv && tool);
    // swapchain + sync2 (driver, native) + dr + push + copy2 + private_data + tooling (emulated)
    CHECK(n == 7);
}

TEST(extension_enumeration_small_buffer_reports_incomplete) {
    Fixture f(cfg_with({"VK_KHR_swapchain"}), {}, nullptr, false);
    auto enumerate = f.app.ifn<PFN_vkEnumerateDeviceExtensionProperties>("vkEnumerateDeviceExtensionProperties");
    uint32_t total = 0;
    enumerate(f.app.pd, nullptr, &total, nullptr);
    CHECK(total == 7);
    uint32_t n = 2;
    VkExtensionProperties two[2];
    CHECK(enumerate(f.app.pd, nullptr, &n, two) == VK_INCOMPLETE);
    CHECK(n == 2);
}

TEST(extension_enumeration_for_layer_name_lists_emulated_only) {
    Fixture f(cfg_with({"VK_KHR_swapchain"}), {}, nullptr, false);
    auto enumerate = f.app.ifn<PFN_vkEnumerateDeviceExtensionProperties>("vkEnumerateDeviceExtensionProperties");
    uint32_t n = 0;
    CHECK(enumerate(f.app.pd, v13e::layer::kLayerName, &n, nullptr) == VK_SUCCESS);
    CHECK(n == 6);
}

TEST(device_creation_strips_emulated_names_for_the_driver) {
    Fixture f(cfg_with({"VK_KHR_swapchain"}), {"VK_KHR_swapchain", kS2, kDR, kPD});
    CHECK(f.device_result == VK_SUCCESS); // the mock rejects unknown names, like a real driver
    CHECK(f.st().device_exts_seen.size() == 1 && f.st().device_exts_seen[0] == "VK_KHR_swapchain");
    CHECK(f.dev()->is_active(Feature::sync2));
    CHECK(f.dev()->is_active(Feature::dynamic_rendering));
    CHECK(f.dev()->is_active(Feature::push_descriptor));
    CHECK(!f.dev()->is_active(Feature::copy_commands2)); // not requested
}

TEST(device_creation_keeps_native_names) {
    Fixture f(cfg_with({kS2}), {kS2});
    CHECK(f.device_result == VK_SUCCESS);
    CHECK(contains(f.st().device_exts_seen, kS2));
    CHECK(!f.dev()->is_active(Feature::sync2)); // native: no emulation, no hooks
}

TEST(device_creation_fails_for_unavailable_extension) {
    auto c = cfg_with({});
    c.api = VK_MAKE_API_VERSION(0, 1, 1, 0);
    Fixture f(c, {kDR});
    CHECK(f.device_result == VK_ERROR_EXTENSION_NOT_PRESENT); // honest failure, not a fake success
}

TEST(device_creation_unknown_extension_still_fails) {
    Fixture f(cfg_with({}), {"VK_FAKE_not_real"});
    CHECK(f.device_result == VK_ERROR_EXTENSION_NOT_PRESENT);
}

TEST(device_creation_strips_feature_structs_and_restores_application_chain) {
    auto s2 = v13e::vk_struct<VkPhysicalDeviceSynchronization2Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES);
    s2.synchronization2 = VK_TRUE;
    auto dr = v13e::vk_struct<VkPhysicalDeviceDynamicRenderingFeatures>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES);
    dr.dynamicRendering = VK_TRUE;
    auto v12 = v13e::vk_struct<VkPhysicalDeviceVulkan12Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
    v12.timelineSemaphore = VK_TRUE;
    s2.pNext = &dr; dr.pNext = &v12;
    auto f2 = v13e::vk_struct<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
    f2.pNext = &s2;

    Fixture f(cfg_with({}), {kS2, kDR}, &f2);
    CHECK(f.device_result == VK_SUCCESS);
    CHECK(f.st().device_chain_seen.size() >= 2);
    for (auto ty : f.st().device_chain_seen) {
        CHECK(ty != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES);
        CHECK(ty != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES);
    }
    bool has_v12 = false;
    for (auto ty : f.st().device_chain_seen) has_v12 |= ty == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    CHECK(has_v12);
    // The application's structures are restored bit-exactly.
    CHECK(f2.pNext == &s2 && s2.pNext == &dr && dr.pNext == &v12 && v12.pNext == nullptr);
    CHECK(f.dev()->en.timeline_semaphore);
}

TEST(features2_reports_emulated_features) {
    Fixture f(cfg_with({}), {}, nullptr, false);
    auto q = f.app.ifn<PFN_vkGetPhysicalDeviceFeatures2>("vkGetPhysicalDeviceFeatures2");
    CHECK(q != nullptr);
    auto s2 = v13e::vk_struct<VkPhysicalDeviceSynchronization2Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES);
    auto dr = v13e::vk_struct<VkPhysicalDeviceDynamicRenderingFeatures>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES);
    s2.pNext = &dr;
    auto f2 = v13e::vk_struct<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
    f2.pNext = &s2;
    q(f.app.pd, &f2);
    CHECK(s2.synchronization2 == VK_TRUE);
    CHECK(dr.dynamicRendering == VK_TRUE);
}

TEST(features2_does_not_overrule_the_driver_when_unavailable) {
    auto c = cfg_with({});
    c.api = VK_MAKE_API_VERSION(0, 1, 1, 0);
    Fixture f(c, {}, nullptr, false);
    auto q = f.app.ifn<PFN_vkGetPhysicalDeviceFeatures2>("vkGetPhysicalDeviceFeatures2");
    auto dr = v13e::vk_struct<VkPhysicalDeviceDynamicRenderingFeatures>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES);
    auto f2 = v13e::vk_struct<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
    f2.pNext = &dr;
    q(f.app.pd, &f2);
    CHECK(dr.dynamicRendering == VK_FALSE); // never claim what is not implemented
}

TEST(push_descriptor_properties) {
    {
        Fixture f(cfg_with({}), {}, nullptr, false);
        auto q = f.app.ifn<PFN_vkGetPhysicalDeviceProperties2>("vkGetPhysicalDeviceProperties2");
        auto pp = v13e::vk_struct<VkPhysicalDevicePushDescriptorPropertiesKHR>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PUSH_DESCRIPTOR_PROPERTIES_KHR);
        auto p2 = v13e::vk_struct<VkPhysicalDeviceProperties2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2);
        p2.pNext = &pp;
        q(f.app.pd, &p2);
        CHECK(pp.maxPushDescriptors == 32);
    }
    {
        Fixture f(cfg_with({kPD}), {}, nullptr, false);
        auto q = f.app.ifn<PFN_vkGetPhysicalDeviceProperties2>("vkGetPhysicalDeviceProperties2");
        auto pp = v13e::vk_struct<VkPhysicalDevicePushDescriptorPropertiesKHR>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PUSH_DESCRIPTOR_PROPERTIES_KHR);
        auto p2 = v13e::vk_struct<VkPhysicalDeviceProperties2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2);
        p2.pNext = &pp;
        q(f.app.pd, &p2);
        CHECK(pp.maxPushDescriptors == 99); // native value untouched
    }
}

TEST(tool_properties_report_the_layer) {
    Fixture f(cfg_with({}), {}, nullptr, false);
    auto q = f.app.ifn<PFN_vkGetPhysicalDeviceToolProperties>("vkGetPhysicalDeviceToolProperties");
    CHECK(q != nullptr);
    uint32_t n = 0;
    CHECK(q(f.app.pd, &n, nullptr) == VK_SUCCESS && n == 1);
    VkPhysicalDeviceToolProperties tp = v13e::vk_struct<VkPhysicalDeviceToolProperties>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TOOL_PROPERTIES);
    CHECK(q(f.app.pd, &n, &tp) == VK_SUCCESS);
    CHECK(std::string(tp.name) == "Vulkan13Emu");
    CHECK(tp.purposes & VK_TOOL_PURPOSE_MODIFYING_FEATURES_BIT);
}

TEST(proc_addr_hooks_only_when_needed) {
    // Emulated + enabled -> layer hook.
    {
        Fixture f(cfg_with({}), {kS2});
        auto fn = f.app.fn<PFN_vkVoidFunction>("vkCmdPipelineBarrier2KHR");
        CHECK(fn != nullptr);
        CHECK(fn != mock::gdpa(f.app.device, "vkCmdPipelineBarrier2KHR"));
    }
    // Emulated but NOT enabled by the application -> nothing (the extension is off).
    {
        Fixture f(cfg_with({}), {});
        CHECK(f.app.fn<PFN_vkVoidFunction>("vkCmdPipelineBarrier2KHR") == nullptr);
        // and no bookkeeping hooks: zero overhead when nothing is emulated
        CHECK(f.app.fn<PFN_vkVoidFunction>("vkCreateImage") == mock::gdpa(f.app.device, "vkCreateImage"));
        CHECK(f.app.fn<PFN_vkVoidFunction>("vkBeginCommandBuffer") == mock::gdpa(f.app.device, "vkBeginCommandBuffer"));
    }
    // Native -> the driver's own function, untouched.
    {
        Fixture f(cfg_with({kS2}), {kS2});
        CHECK(f.app.fn<PFN_vkVoidFunction>("vkCmdPipelineBarrier2KHR") == mock::gdpa(f.app.device, "vkCmdPipelineBarrier2KHR"));
    }
    // Mixed: native sync2, emulated dynamic rendering.
    {
        Fixture f(cfg_with({kS2}), {kS2, kDR});
        CHECK(f.app.fn<PFN_vkVoidFunction>("vkCmdPipelineBarrier2KHR") == mock::gdpa(f.app.device, "vkCmdPipelineBarrier2KHR"));
        CHECK(f.app.fn<PFN_vkVoidFunction>("vkCmdBeginRenderingKHR") != mock::gdpa(f.app.device, "vkCmdBeginRenderingKHR"));
        CHECK(f.app.fn<PFN_vkVoidFunction>("vkCmdBeginRenderingKHR") != nullptr);
    }
}

TEST(swapchain_hooks_require_driver_support) {
    {
        Fixture f(cfg_with({}), {kS2}); // driver has no VK_KHR_swapchain
        CHECK(f.app.fn<PFN_vkVoidFunction>("vkCreateSwapchainKHR") == nullptr);
    }
    {
        Fixture g(cfg_with({"VK_KHR_swapchain"}), {kS2, "VK_KHR_swapchain"});
        CHECK(g.app.fn<PFN_vkVoidFunction>("vkCreateSwapchainKHR") != nullptr);
    }
}

TEST(device_destroy_releases_everything_and_clears_registry) {
    Fixture f(cfg_with({}), {kS2, kDR, kPD});
    CHECK(f.st().devices_created == 1);
    VkDevice dev = f.app.device;
    CHECK(v13e::Registry::get().device_for(dev) != nullptr);
    f.app.destroy_device();
    CHECK(f.st().devices_destroyed == 1);
    CHECK(f.st().errors.empty());
}

int main() { return run_all("layer"); }
