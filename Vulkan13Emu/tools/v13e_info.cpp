// v13e_info: audit of the ORIGINAL driver. Prints what the GPU/driver exposes and
// what the Vulkan13Emu layer would do for every feature it knows. Run it WITHOUT
// the layer enabled, otherwise emulated features show up as if they were native.
#include "vulkan13emu/capabilities.hpp"
#include "vulkan13emu/layer_internal.hpp"
#include "vulkan13emu/vk_util.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

using namespace v13e;

namespace {
PFN_vkGetInstanceProcAddr load_loader() {
#if defined(_WIN32)
    HMODULE m = LoadLibraryA("vulkan-1.dll");
    return m ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(m, "vkGetInstanceProcAddr")) : nullptr;
#else
    void* m = dlopen("libvulkan.so.1", RTLD_NOW);
    return m ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(m, "vkGetInstanceProcAddr")) : nullptr;
#endif
}

void print_version(const char* label, uint32_t v) {
    std::printf("%s%u.%u.%u\n", label, VK_API_VERSION_MAJOR(v), VK_API_VERSION_MINOR(v), VK_API_VERSION_PATCH(v));
}
} // namespace

int main() {
    PFN_vkGetInstanceProcAddr gipa = load_loader();
    if (!gipa) {
        std::fprintf(stderr, "Cannot load the Vulkan loader (is a Vulkan driver installed?)\n");
        return 1;
    }
    for (const char* var : {"VK_INSTANCE_LAYERS", "VK_LOADER_LAYERS_ENABLE"})
        if (const char* e = std::getenv(var); e && std::strstr(e, "V13E"))
            std::printf("WARNING: %s enables Vulkan13Emu; this report is NOT the raw driver.\n", var);

    uint32_t loader_version = VK_API_VERSION_1_0;
    if (auto f = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(gipa(VK_NULL_HANDLE, "vkEnumerateInstanceVersion")))
        f(&loader_version);
    print_version("Vulkan loader: ", loader_version);

    auto enum_layers = reinterpret_cast<PFN_vkEnumerateInstanceLayerProperties>(
        gipa(VK_NULL_HANDLE, "vkEnumerateInstanceLayerProperties"));
    uint32_t n = 0;
    if (enum_layers && enum_layers(&n, nullptr) == VK_SUCCESS && n) {
        std::vector<VkLayerProperties> layers(n);
        enum_layers(&n, layers.data());
        std::printf("Instance layers visible to the loader:\n");
        for (uint32_t i = 0; i < n; ++i) std::printf("  %s\n", layers[i].layerName);
    }

    auto create = reinterpret_cast<PFN_vkCreateInstance>(gipa(VK_NULL_HANDLE, "vkCreateInstance"));
    auto app = vk_struct<VkApplicationInfo>(VK_STRUCTURE_TYPE_APPLICATION_INFO);
    app.pApplicationName = "v13e_info";
    app.apiVersion = loader_version >= VK_API_VERSION_1_1 ? VK_API_VERSION_1_2 : VK_API_VERSION_1_0;
    auto ci = vk_struct<VkInstanceCreateInfo>(VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO);
    ci.pApplicationInfo = &app;
    VkInstance inst = VK_NULL_HANDLE;
    if (VkResult r = create(&ci, nullptr, &inst); r != VK_SUCCESS) {
        std::fprintf(stderr, "vkCreateInstance failed: %d\n", static_cast<int>(r));
        return 1;
    }

    InstanceDispatch d;
    d.load(inst, gipa);
    auto enum_pd = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(gipa(inst, "vkEnumeratePhysicalDevices"));
    uint32_t count = 0;
    enum_pd(inst, &count, nullptr);
    std::vector<VkPhysicalDevice> pds(count);
    if (count) enum_pd(inst, &count, pds.data());
    std::printf("Physical devices: %u\n", count);

    for (uint32_t i = 0; i < count; ++i) {
        VkPhysicalDeviceProperties p{};
        d.GetPhysicalDeviceProperties(pds[i], &p);
        std::printf("\n=== GPU %u: %s\n", i, p.deviceName);
        std::printf("vendorID 0x%04X deviceID 0x%04X driverVersion 0x%08X\n", p.vendorID, p.deviceID, p.driverVersion);
        print_version("device apiVersion: ", p.apiVersion);

        Capabilities c = detect_capabilities(d, pds[i], nullptr);
        std::printf("\nWhat Vulkan13Emu would do on this driver:\n%s", layer::describe_capabilities(c).c_str());

        std::sort(c.driver_exts.begin(), c.driver_exts.end());
        std::printf("\nDriver device extensions (%zu):\n", c.driver_exts.size());
        for (auto& e : c.driver_exts) std::printf("  %s\n", e.c_str());
    }
    d.DestroyInstance(inst, nullptr);
    return count ? 0 : 1;
}
