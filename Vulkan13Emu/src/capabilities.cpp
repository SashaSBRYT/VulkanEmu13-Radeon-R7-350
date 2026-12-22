#include "vulkan13emu/capabilities.hpp"

#include "vulkan13emu/log.hpp"
#include "vulkan13emu/vk_util.hpp"

#include <algorithm>
#include <cstring>

namespace v13e {

const std::array<FeatureInfo, kFeatureCount>& feature_table() {
    static const std::array<FeatureInfo, kFeatureCount> t{{
        {Feature::sync2, "VK_KHR_synchronization2", 1},
        {Feature::dynamic_rendering, "VK_KHR_dynamic_rendering", 1},
        {Feature::push_descriptor, "VK_KHR_push_descriptor", 2},
        {Feature::copy_commands2, "VK_KHR_copy_commands2", 1},
        {Feature::private_data, "VK_EXT_private_data", 1},
        {Feature::tooling_info, "VK_EXT_tooling_info", 1},
    }};
    return t;
}

const char* to_string(Mode m) {
    switch (m) {
    case Mode::unavailable: return "unavailable";
    case Mode::native: return "native";
    case Mode::emulated: return "emulated";
    }
    return "?";
}

bool Capabilities::has_ext(std::string_view name) const {
    return std::find(driver_exts.begin(), driver_exts.end(), name) != driver_exts.end();
}

namespace {

bool in_list(const char* csv, std::string_view name) {
    if (!csv) return false;
    std::string_view s(csv);
    while (!s.empty()) {
        auto comma = s.find(',');
        auto tok = s.substr(0, comma);
        while (!tok.empty() && tok.front() == ' ') tok.remove_prefix(1);
        while (!tok.empty() && tok.back() == ' ') tok.remove_suffix(1);
        if (tok == name) return true;
        if (comma == std::string_view::npos) break;
        s.remove_prefix(comma + 1);
    }
    return false;
}

void set(Capabilities& c, Feature f, Mode m, std::string why) {
    c.decision(f) = FeatureDecision{m, std::move(why)};
}

} // namespace

Capabilities detect_capabilities(const InstanceDispatch& d, VkPhysicalDevice pd, const char* disabled) {
    Capabilities c;

    VkPhysicalDeviceProperties props{};
    d.GetPhysicalDeviceProperties(pd, &props);
    c.driver_api = props.apiVersion;
    c.max_color_attachments = props.limits.maxColorAttachments;

    uint32_t n = 0;
    if (d.EnumerateDeviceExtensionProperties(pd, nullptr, &n, nullptr) == VK_SUCCESS && n) {
        std::vector<VkExtensionProperties> exts(n);
        const VkResult r = d.EnumerateDeviceExtensionProperties(pd, nullptr, &n, exts.data());
        if (r == VK_SUCCESS || r == VK_INCOMPLETE) {
            exts.resize(n);
            for (auto& e : exts) c.driver_exts.emplace_back(e.extensionName);
        }
    }

    const bool api12 = VK_API_VERSION_MAJOR(c.driver_api) > 1 ||
                       (VK_API_VERSION_MAJOR(c.driver_api) == 1 && VK_API_VERSION_MINOR(c.driver_api) >= 2);

    // --- feature/property queries (needs vkGetPhysicalDeviceFeatures2) ---
    auto s2 = vk_struct<VkPhysicalDeviceSynchronization2Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES);
    auto dr = vk_struct<VkPhysicalDeviceDynamicRenderingFeatures>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES);
    auto pdata = vk_struct<VkPhysicalDevicePrivateDataFeatures>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRIVATE_DATA_FEATURES);
    auto v11 = vk_struct<VkPhysicalDeviceVulkan11Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES);
    auto v12 = vk_struct<VkPhysicalDeviceVulkan12Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);

    const bool ext_s2 = c.has_ext("VK_KHR_synchronization2");
    const bool ext_dr = c.has_ext("VK_KHR_dynamic_rendering");
    const bool ext_pd = c.has_ext("VK_EXT_private_data");

    if (d.GetPhysicalDeviceFeatures2) {
        // Only chain structs whose extension is actually exposed: unknown
        // sTypes must be ignored by drivers, but there is no reason to risk it.
        void* head = nullptr;
        auto link = [&](auto& s) { s.pNext = head; head = &s; };
        if (ext_s2) link(s2);
        if (ext_dr) link(dr);
        if (ext_pd) link(pdata);
        if (api12) { link(v11); link(v12); }
        auto f2 = vk_struct<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
        f2.pNext = head;
        d.GetPhysicalDeviceFeatures2(pd, &f2);
        if (api12) {
            c.timeline_semaphore = v12.timelineSemaphore;
            c.separate_ds_layouts = v12.separateDepthStencilLayouts;
            c.multiview = v11.multiview;
            c.protected_memory = v11.protectedMemory;
        }
    }

    if (api12 && d.GetPhysicalDeviceProperties2) {
        auto p12 = vk_struct<VkPhysicalDeviceVulkan12Properties>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES);
        auto p2 = vk_struct<VkPhysicalDeviceProperties2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2);
        p2.pNext = &p12;
        d.GetPhysicalDeviceProperties2(pd, &p2);
        c.depth_resolve_modes = p12.supportedDepthResolveModes;
        c.stencil_resolve_modes = p12.supportedStencilResolveModes;
        c.independent_resolve = p12.independentResolve;
        c.independent_resolve_none = p12.independentResolveNone;
    }

    // --- per-feature decisions ---------------------------------------------
    for (const auto& fi : feature_table()) {
        if (in_list(disabled, fi.extension)) {
            set(c, fi.feature, Mode::unavailable, "disabled by V13E_DISABLE");
        }
    }
    auto free_to_decide = [&](Feature f) { return c.decision(f).reason.empty(); };

    if (free_to_decide(Feature::sync2)) {
        if (ext_s2 && s2.synchronization2) set(c, Feature::sync2, Mode::native, "driver exposes VK_KHR_synchronization2 with the feature enabled-capable");
        else set(c, Feature::sync2, Mode::emulated, "translated to vkCmdPipelineBarrier/SetEvent/WaitEvents/WriteTimestamp/QueueSubmit");
    }
    if (free_to_decide(Feature::copy_commands2)) {
        if (c.has_ext("VK_KHR_copy_commands2")) set(c, Feature::copy_commands2, Mode::native, "driver exposes VK_KHR_copy_commands2");
        else set(c, Feature::copy_commands2, Mode::emulated, "translated to legacy vkCmdCopy*/Blit/Resolve");
    }
    if (free_to_decide(Feature::push_descriptor)) {
        if (c.has_ext("VK_KHR_push_descriptor")) set(c, Feature::push_descriptor, Mode::native, "driver exposes VK_KHR_push_descriptor");
        else set(c, Feature::push_descriptor, Mode::emulated, "per-command-buffer descriptor sets + vkUpdateDescriptorSets + vkCmdBindDescriptorSets");
    }
    if (free_to_decide(Feature::dynamic_rendering)) {
        if (ext_dr && dr.dynamicRendering) set(c, Feature::dynamic_rendering, Mode::native, "driver exposes VK_KHR_dynamic_rendering");
        else if (api12) set(c, Feature::dynamic_rendering, Mode::emulated, "translated to VkRenderPass2/VkFramebuffer (suspend/resume and local read are NOT supported)");
        else set(c, Feature::dynamic_rendering, Mode::unavailable, "needs Vulkan 1.2 (vkCreateRenderPass2)");
    }
    if (free_to_decide(Feature::private_data)) {
        if (ext_pd && pdata.privateData) set(c, Feature::private_data, Mode::native, "driver exposes VK_EXT_private_data");
        else set(c, Feature::private_data, Mode::emulated, "layer-side hash map keyed by (objectType, handle)");
    }
    if (free_to_decide(Feature::tooling_info)) {
        if (c.has_ext("VK_EXT_tooling_info")) set(c, Feature::tooling_info, Mode::native, "driver exposes VK_EXT_tooling_info");
        else set(c, Feature::tooling_info, Mode::emulated, "layer reports itself as a tool");
    }

    for (const auto& fi : feature_table())
        V13E_INFO("feature %-26s %-11s %s", fi.extension, to_string(c.decision(fi.feature).mode),
                  c.decision(fi.feature).reason.c_str());
    return c;
}

} // namespace v13e
