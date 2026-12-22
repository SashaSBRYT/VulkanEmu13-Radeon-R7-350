#include "vulkan13emu/tracking.hpp"

#include <algorithm>
#include <type_traits>

namespace v13e {

namespace {
template <class H>
uint64_t h2u(H h) {
    if constexpr (std::is_pointer_v<H>) return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(h));
    else return static_cast<uint64_t>(h);
}
template <class H>
H u2h(uint64_t v) {
    if constexpr (std::is_pointer_v<H>) return reinterpret_cast<H>(static_cast<uintptr_t>(v));
    else return static_cast<H>(v);
}
} // namespace

VkImageAspectFlags aspects_for_format(VkFormat f) {
    switch (f) {
    case VK_FORMAT_D16_UNORM:
    case VK_FORMAT_X8_D24_UNORM_PACK32:
    case VK_FORMAT_D32_SFLOAT: return VK_IMAGE_ASPECT_DEPTH_BIT;
    case VK_FORMAT_S8_UINT: return VK_IMAGE_ASPECT_STENCIL_BIT;
    case VK_FORMAT_D16_UNORM_S8_UINT:
    case VK_FORMAT_D24_UNORM_S8_UINT:
    case VK_FORMAT_D32_SFLOAT_S8_UINT: return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    case VK_FORMAT_UNDEFINED: return 0;
    default: return VK_IMAGE_ASPECT_COLOR_BIT;
    }
}

// ---- ResourceTracker ---------------------------------------------------------

void ResourceTracker::add_image(VkImage img, VkFormat fmt, VkSampleCountFlagBits samples, VkExtent2D extent) {
    std::lock_guard<std::mutex> lk(m_);
    images_[img] = ImageInfo{fmt, aspects_for_format(fmt), samples, extent};
}
void ResourceTracker::remove_image(VkImage img) {
    std::lock_guard<std::mutex> lk(m_);
    images_.erase(img);
}
void ResourceTracker::add_view(VkImageView v, const VkImageViewCreateInfo& ci) {
    std::lock_guard<std::mutex> lk(m_);
    ViewInfo vi;
    vi.image = ci.image;
    vi.format = ci.format;
    vi.range = ci.subresourceRange;
    if (auto it = images_.find(ci.image); it != images_.end()) {
        vi.samples = it->second.samples;
        const uint32_t mip = ci.subresourceRange.baseMipLevel;
        const VkExtent2D e = it->second.extent;
        if (e.width && e.height && mip < 32) vi.extent = {std::max(1u, e.width >> mip), std::max(1u, e.height >> mip)};
    }
    views_[v] = vi;
}
void ResourceTracker::remove_view(VkImageView v) {
    std::lock_guard<std::mutex> lk(m_);
    views_.erase(v);
}
void ResourceTracker::add_swapchain(VkSwapchainKHR sc, VkFormat fmt, VkExtent2D extent) {
    std::lock_guard<std::mutex> lk(m_);
    swapchains_[sc].format = fmt;
    swapchains_[sc].extent = extent;
}
void ResourceTracker::set_swapchain_images(VkSwapchainKHR sc, const VkImage* images, uint32_t count) {
    std::lock_guard<std::mutex> lk(m_);
    auto it = swapchains_.find(sc);
    if (it == swapchains_.end()) return;
    for (auto old : it->second.images) images_.erase(old);
    it->second.images.assign(images, images + count);
    for (uint32_t i = 0; i < count; ++i)
        images_[images[i]] = ImageInfo{it->second.format, aspects_for_format(it->second.format), VK_SAMPLE_COUNT_1_BIT,
                                     it->second.extent};
}
void ResourceTracker::remove_swapchain(VkSwapchainKHR sc) {
    std::lock_guard<std::mutex> lk(m_);
    auto it = swapchains_.find(sc);
    if (it == swapchains_.end()) return;
    for (auto old : it->second.images) images_.erase(old);
    swapchains_.erase(it);
}
std::optional<VkFormat> ResourceTracker::swapchain_format(VkSwapchainKHR sc) const {
    std::lock_guard<std::mutex> lk(m_);
    auto it = swapchains_.find(sc);
    if (it == swapchains_.end()) return std::nullopt;
    return it->second.format;
}
std::optional<ImageInfo> ResourceTracker::image(VkImage img) const {
    std::lock_guard<std::mutex> lk(m_);
    auto it = images_.find(img);
    if (it == images_.end()) return std::nullopt;
    return it->second;
}
std::optional<ViewInfo> ResourceTracker::view(VkImageView v) const {
    std::lock_guard<std::mutex> lk(m_);
    auto it = views_.find(v);
    if (it == views_.end()) return std::nullopt;
    return it->second;
}
VkImageAspectFlags ResourceTracker::image_aspects(VkImage img) const {
    auto i = image(img);
    return i ? i->aspects : 0;
}
size_t ResourceTracker::image_count() const { std::lock_guard<std::mutex> lk(m_); return images_.size(); }
size_t ResourceTracker::view_count() const { std::lock_guard<std::mutex> lk(m_); return views_.size(); }

// ---- DescriptorTracker -----------------------------------------------------------

uint32_t SetLayoutInfo::total_descriptors() const {
    uint32_t n = 0;
    for (auto& [b, info] : bindings) n += info.count;
    return n;
}

void DescriptorTracker::add_set_layout(VkDescriptorSetLayout l, const VkDescriptorSetLayoutCreateInfo& ci) {
    auto info = std::make_shared<SetLayoutInfo>();
    info->push = (ci.flags & VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR) != 0;
    for (uint32_t i = 0; i < ci.bindingCount; ++i) {
        const auto& b = ci.pBindings[i];
        BindingInfo bi{b.descriptorType, b.descriptorCount, b.stageFlags, b.pImmutableSamplers != nullptr};
        info->bindings[b.binding] = bi;
    }
    info->signature.push_back(ci.flags);
    for (auto& [b, bi] : info->bindings) {
        info->signature.push_back((uint64_t(b) << 32) | uint64_t(bi.type));
        info->signature.push_back((uint64_t(bi.count) << 32) | uint64_t(bi.stages));
        info->signature.push_back(bi.immutable_samplers ? 1 : 0);
    }
    std::lock_guard<std::mutex> lk(m_);
    set_layouts_[l] = std::move(info);
}
void DescriptorTracker::remove_set_layout(VkDescriptorSetLayout l) {
    std::lock_guard<std::mutex> lk(m_);
    set_layouts_.erase(l);
}
std::shared_ptr<const SetLayoutInfo> DescriptorTracker::set_layout(VkDescriptorSetLayout l) const {
    std::lock_guard<std::mutex> lk(m_);
    auto it = set_layouts_.find(l);
    return it == set_layouts_.end() ? nullptr : it->second;
}

void DescriptorTracker::add_pipeline_layout(VkPipelineLayout l, const VkPipelineLayoutCreateInfo& ci) {
    std::vector<VkDescriptorSetLayout> v(ci.pSetLayouts, ci.pSetLayouts + ci.setLayoutCount);
    std::lock_guard<std::mutex> lk(m_);
    pipeline_layouts_[l] = std::move(v);
}
void DescriptorTracker::remove_pipeline_layout(VkPipelineLayout l) {
    std::lock_guard<std::mutex> lk(m_);
    pipeline_layouts_.erase(l);
}
VkDescriptorSetLayout DescriptorTracker::pipeline_layout_set(VkPipelineLayout l, uint32_t index) const {
    std::lock_guard<std::mutex> lk(m_);
    auto it = pipeline_layouts_.find(l);
    if (it == pipeline_layouts_.end() || index >= it->second.size()) return VK_NULL_HANDLE;
    return it->second[index];
}

VkDescriptorUpdateTemplate DescriptorTracker::add_push_template(PushTemplateInfo info) {
    std::lock_guard<std::mutex> lk(m_);
    uint64_t id = next_template_++;
    templates_[id] = std::make_shared<PushTemplateInfo>(std::move(info));
    return u2h<VkDescriptorUpdateTemplate>(id);
}
std::shared_ptr<const PushTemplateInfo> DescriptorTracker::push_template(VkDescriptorUpdateTemplate t) const {
    std::lock_guard<std::mutex> lk(m_);
    auto it = templates_.find(h2u(t));
    return it == templates_.end() ? nullptr : it->second;
}
bool DescriptorTracker::remove_push_template(VkDescriptorUpdateTemplate t) {
    std::lock_guard<std::mutex> lk(m_);
    return templates_.erase(h2u(t)) != 0;
}
size_t DescriptorTracker::push_template_count() const {
    std::lock_guard<std::mutex> lk(m_);
    return templates_.size();
}

// ---- CbTracker -------------------------------------------------------------------

std::shared_ptr<CbRecord> CbTracker::add(VkCommandBuffer cb, VkCommandPool pool, VkCommandBufferLevel level) {
    auto r = std::make_shared<CbRecord>();
    r->pool = pool;
    r->level = level;
    std::unique_lock lk(m_);
    cbs_[cb] = r;
    by_pool_[pool].insert(cb);
    return r;
}
std::shared_ptr<CbRecord> CbTracker::get(VkCommandBuffer cb) const {
    std::shared_lock lk(m_);
    auto it = cbs_.find(cb);
    return it == cbs_.end() ? nullptr : it->second;
}
std::shared_ptr<CbRecord> CbTracker::remove(VkCommandBuffer cb) {
    std::unique_lock lk(m_);
    auto it = cbs_.find(cb);
    if (it == cbs_.end()) return nullptr;
    auto r = it->second;
    cbs_.erase(it);
    if (auto p = by_pool_.find(r->pool); p != by_pool_.end()) {
        p->second.erase(cb);
        if (p->second.empty()) by_pool_.erase(p);
    }
    return r;
}
std::vector<std::pair<VkCommandBuffer, std::shared_ptr<CbRecord>>> CbTracker::pool_members(VkCommandPool pool) const {
    std::vector<std::pair<VkCommandBuffer, std::shared_ptr<CbRecord>>> out;
    std::shared_lock lk(m_);
    if (auto p = by_pool_.find(pool); p != by_pool_.end())
        for (auto cb : p->second) out.emplace_back(cb, cbs_.at(cb));
    return out;
}
std::vector<std::pair<VkCommandBuffer, std::shared_ptr<CbRecord>>> CbTracker::remove_pool(VkCommandPool pool) {
    std::vector<std::pair<VkCommandBuffer, std::shared_ptr<CbRecord>>> out;
    std::unique_lock lk(m_);
    if (auto p = by_pool_.find(pool); p != by_pool_.end()) {
        for (auto cb : p->second) {
            out.emplace_back(cb, cbs_.at(cb));
            cbs_.erase(cb);
        }
        by_pool_.erase(p);
    }
    return out;
}
std::vector<std::shared_ptr<CbRecord>> CbTracker::drain() {
    std::vector<std::shared_ptr<CbRecord>> out;
    std::unique_lock lk(m_);
    for (auto& [cb, r] : cbs_) out.push_back(r);
    cbs_.clear();
    by_pool_.clear();
    return out;
}
size_t CbTracker::size() const { std::shared_lock lk(m_); return cbs_.size(); }

} // namespace v13e
