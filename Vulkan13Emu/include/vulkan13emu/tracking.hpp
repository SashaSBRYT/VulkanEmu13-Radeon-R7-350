#pragma once
// Resource tracking shared by the translators.
// Locking: each tracker owns one mutex; no tracker calls into another while
// holding its lock, and none calls the driver while holding its lock.
#include "vulkan13emu/push_descriptor_state.hpp"
#include "vulkan13emu/dynamic_rendering_state.hpp"

#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace v13e {

VkImageAspectFlags aspects_for_format(VkFormat f);

// --- images / views -----------------------------------------------------------

struct ImageInfo {
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageAspectFlags aspects = 0;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    VkExtent2D extent{}; // of mip level 0; {0,0} if unknown
};

struct ViewInfo {
    VkImage image = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageSubresourceRange range{};
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT; // copied from the image at creation
    VkExtent2D extent{}; // of the view's base mip level; {0,0} if unknown
};

class ResourceTracker {
public:
    void add_image(VkImage img, VkFormat fmt, VkSampleCountFlagBits samples, VkExtent2D extent);
    void remove_image(VkImage img);
    void add_view(VkImageView v, const VkImageViewCreateInfo& ci);
    // Returns the framebuffer-cache keys to purge (views are tracked by the caller).
    void remove_view(VkImageView v);
    // Swapchain images are created by the driver; they are discovered through
    // vkGetSwapchainImagesKHR and always have exactly one sample.
    void add_swapchain(VkSwapchainKHR sc, VkFormat fmt, VkExtent2D extent);
    void set_swapchain_images(VkSwapchainKHR sc, const VkImage* images, uint32_t count);
    void remove_swapchain(VkSwapchainKHR sc);
    std::optional<VkFormat> swapchain_format(VkSwapchainKHR sc) const;
    std::optional<ImageInfo> image(VkImage img) const;
    std::optional<ViewInfo> view(VkImageView v) const;
    VkImageAspectFlags image_aspects(VkImage img) const; // 0 if unknown
    size_t image_count() const;
    size_t view_count() const;

private:
    mutable std::mutex m_;
    std::unordered_map<VkImage, ImageInfo> images_;
    std::unordered_map<VkImageView, ViewInfo> views_;
    struct Swapchain {
        VkFormat format = VK_FORMAT_UNDEFINED;
        VkExtent2D extent{};
        std::vector<VkImage> images;
    };
    std::unordered_map<VkSwapchainKHR, Swapchain> swapchains_;
};

// --- descriptor layouts ---------------------------------------------------------

struct BindingInfo {
    VkDescriptorType type = VK_DESCRIPTOR_TYPE_SAMPLER;
    uint32_t count = 0;
    VkShaderStageFlags stages = 0;
    bool immutable_samplers = false;
};

struct SetLayoutInfo {
    bool push = false;
    std::map<uint32_t, BindingInfo> bindings;       // ordered by binding number
    std::vector<uint64_t> signature;                // equal signature == identically defined layout
    uint32_t total_descriptors() const;
};

struct PushTemplateInfo {
    VkPipelineBindPoint bind_point = VK_PIPELINE_BIND_POINT_GRAPHICS;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    uint32_t set = 0;
    std::vector<VkDescriptorUpdateTemplateEntry> entries;
};

class DescriptorTracker {
public:
    void add_set_layout(VkDescriptorSetLayout l, const VkDescriptorSetLayoutCreateInfo& ci);
    void remove_set_layout(VkDescriptorSetLayout l);
    std::shared_ptr<const SetLayoutInfo> set_layout(VkDescriptorSetLayout l) const;

    void add_pipeline_layout(VkPipelineLayout l, const VkPipelineLayoutCreateInfo& ci);
    void remove_pipeline_layout(VkPipelineLayout l);
    // Set layout at `index` of the pipeline layout (VK_NULL_HANDLE if unknown).
    VkDescriptorSetLayout pipeline_layout_set(VkPipelineLayout l, uint32_t index) const;

    // Push templates are layer-side objects: the handle given to the app is
    // never passed to the driver.
    VkDescriptorUpdateTemplate add_push_template(PushTemplateInfo info);
    std::shared_ptr<const PushTemplateInfo> push_template(VkDescriptorUpdateTemplate t) const;
    bool remove_push_template(VkDescriptorUpdateTemplate t);
    size_t push_template_count() const;

private:
    mutable std::mutex m_;
    std::unordered_map<VkDescriptorSetLayout, std::shared_ptr<SetLayoutInfo>> set_layouts_;
    std::unordered_map<VkPipelineLayout, std::vector<VkDescriptorSetLayout>> pipeline_layouts_;
    std::unordered_map<uint64_t, std::shared_ptr<PushTemplateInfo>> templates_;
    uint64_t next_template_ = 0x56313345'00000001ull; // "V13E"-tagged, never a driver value in practice
};

// --- command buffers -----------------------------------------------------------

struct CbRecord {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBufferLevel level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    // Sticky error. Reported by vkEndCommandBuffer; recording continues so that
    // the application sees a deterministic failure at one well-defined place.
    VkResult error = VK_SUCCESS;
    PushCbState push;
    DynCbState dyn;
};

class CbTracker {
public:
    std::shared_ptr<CbRecord> add(VkCommandBuffer cb, VkCommandPool pool, VkCommandBufferLevel level);
    std::shared_ptr<CbRecord> get(VkCommandBuffer cb) const;
    std::shared_ptr<CbRecord> remove(VkCommandBuffer cb);
    std::vector<std::pair<VkCommandBuffer, std::shared_ptr<CbRecord>>> remove_pool(VkCommandPool pool);
    std::vector<std::pair<VkCommandBuffer, std::shared_ptr<CbRecord>>> pool_members(VkCommandPool pool) const;
    std::vector<std::shared_ptr<CbRecord>> drain();
    size_t size() const;

private:
    mutable std::shared_mutex m_;
    std::unordered_map<VkCommandBuffer, std::shared_ptr<CbRecord>> cbs_;
    std::unordered_map<VkCommandPool, std::unordered_set<VkCommandBuffer>> by_pool_;
};

} // namespace v13e
