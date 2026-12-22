#pragma once
// Capability detection: what does the *actual* driver/GPU expose, and for each
// feature we know how to emulate, should the layer pass through, emulate, or
// stay out of the way. Nothing here assumes anything about a specific GPU.
#include "vulkan13emu/dispatch.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace v13e {

enum class Feature : uint8_t {
    sync2, dynamic_rendering, push_descriptor, copy_commands2, private_data, tooling_info, count_
};
constexpr size_t kFeatureCount = static_cast<size_t>(Feature::count_);

enum class Mode : uint8_t {
    unavailable, // not advertised
    native,      // driver implements it; the layer passes calls through untouched
    emulated     // the layer implements it on top of older functionality
};

struct FeatureInfo {
    Feature feature;
    const char* extension;
    uint32_t spec_version;
};
// Extensions this layer is able to emulate (order matches enum Feature).
const std::array<FeatureInfo, kFeatureCount>& feature_table();
const char* to_string(Mode m);

struct FeatureDecision {
    Mode mode = Mode::unavailable;
    std::string reason; // human-readable, shown by diagnostics
};

struct Capabilities {
    uint32_t driver_api = 0;
    std::vector<std::string> driver_exts;

    // Facts about the driver used by the translators.
    bool timeline_semaphore = false;
    bool separate_ds_layouts = false;
    bool multiview = false;
    bool protected_memory = false;
    VkResolveModeFlags depth_resolve_modes = 0;
    VkResolveModeFlags stencil_resolve_modes = 0;
    bool independent_resolve = false;
    bool independent_resolve_none = false;
    uint32_t max_color_attachments = 0;

    std::array<FeatureDecision, kFeatureCount> decisions{};

    bool has_ext(std::string_view name) const;
    const FeatureDecision& decision(Feature f) const { return decisions[static_cast<size_t>(f)]; }
    FeatureDecision& decision(Feature f) { return decisions[static_cast<size_t>(f)]; }
};

// `disabled`: comma separated extension names to force "unavailable"
// (environment V13E_DISABLE). Pass nullptr for none.
Capabilities detect_capabilities(const InstanceDispatch& d, VkPhysicalDevice pd,
                                 const char* disabled = nullptr);

} // namespace v13e
