#pragma once
// Instance / physical device / device contexts and the process-wide registry.
//
// Loader protocol: every dispatchable handle begins with a pointer that is
// identical for all objects of the same instance (or device). That pointer is the
// "dispatch key" under which the layer files its per-instance / per-device state.
#include "vulkan13emu/capabilities.hpp"
#include "vulkan13emu/private_data.hpp"
#include "vulkan13emu/rp_cache.hpp"
#include "vulkan13emu/tracking.hpp"

#include <array>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>

namespace v13e {

struct InstanceCtx {
    VkInstance instance = VK_NULL_HANDLE;
    InstanceDispatch d;
};

struct PhysDevCtx {
    VkPhysicalDevice pd = VK_NULL_HANDLE;
    InstanceCtx* inst = nullptr;
    Capabilities caps;
};

struct DeviceCtx {
    VkDevice device = VK_NULL_HANDLE;
    PhysDevCtx* pdev = nullptr;
    DeviceDispatch d;

    // active[f]: the layer emulates f for this device AND the application enabled
    // the extension. Only active features install hooks.
    std::array<bool, kFeatureCount> active{};
    bool is_active(Feature f) const { return active[static_cast<size_t>(f)]; }
    const Capabilities& caps() const { return pdev->caps; }

    // Features the *application* enabled at vkCreateDevice (what it may legally use).
    struct Enabled {
        bool timeline_semaphore = false;
        bool protected_memory = false;
        bool separate_ds_layouts = false;
        bool multiview = false;
    } en;

    ResourceTracker res;
    DescriptorTracker desc;
    CbTracker cbs;
    RenderPassCache rp_cache;
    PrivateDataStore priv;

    // True when anything needs image/view/layout/command-buffer bookkeeping.
    bool needs_tracking() const {
        // copy_commands2 is included only so that rejected commands can be reported through
        // vkEndCommandBuffer instead of being silently dropped.
        return is_active(Feature::dynamic_rendering) || is_active(Feature::push_descriptor) ||
               is_active(Feature::sync2) || is_active(Feature::copy_commands2);
    }
};

inline void* dispatch_key(const void* dispatchable) {
    return *reinterpret_cast<void* const*>(dispatchable);
}

class Registry {
public:
    static Registry& get();

    InstanceCtx* add_instance(void* key, std::unique_ptr<InstanceCtx> c);
    InstanceCtx* instance_by_key(void* key) const;
    std::unique_ptr<InstanceCtx> remove_instance(void* key);

    // Physical-device contexts are created lazily on first use (detection runs once).
    PhysDevCtx* physdev(VkPhysicalDevice pd);
    void forget_physdevs_of(InstanceCtx* inst);

    DeviceCtx* add_device(void* key, std::unique_ptr<DeviceCtx> c);
    DeviceCtx* device_by_key(void* key) const;
    std::unique_ptr<DeviceCtx> remove_device(void* key);

    DeviceCtx* device_for(VkDevice d) const { return device_by_key(dispatch_key(d)); }
    DeviceCtx* device_for(VkQueue q) const { return device_by_key(dispatch_key(q)); }
    DeviceCtx* device_for(VkCommandBuffer c) const { return device_by_key(dispatch_key(c)); }

    // Test support: drop everything.
    void clear();

private:
    mutable std::shared_mutex m_;
    std::unordered_map<void*, std::unique_ptr<InstanceCtx>> instances_;
    std::unordered_map<void*, std::unique_ptr<DeviceCtx>> devices_;
    std::unordered_map<VkPhysicalDevice, std::unique_ptr<PhysDevCtx>> physdevs_;
};

} // namespace v13e
