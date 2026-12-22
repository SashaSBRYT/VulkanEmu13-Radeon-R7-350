// VK_KHR_push_descriptor emulation.
//
// A push-descriptor set layout is created as an ordinary layout (the PUSH flag is
// stripped before the driver sees it) and remembered. vkCmdPushDescriptorSet then:
//   1. merges the writes into a per-(bind point, set) *shadow* of the pushed state
//      (pushing only some bindings keeps the rest, as with a real push set);
//   2. allocates a fresh descriptor set from a pool owned by the command buffer;
//   3. writes the whole shadow into it and binds it.
// Pools live until the command buffer is reset/freed, i.e. exactly as long as the
// recorded commands can still execute. Nothing is ever freed while in flight.
#include "vulkan13emu/hooks.hpp"
#include "vulkan13emu/log.hpp"
#include "vulkan13emu/vk_util.hpp"

#include <algorithm>
#include <cstring>

namespace v13e {
namespace {

constexpr uint32_t kMaxPushDescriptors = 32; // value reported as maxPushDescriptors

enum class DescClass { image, buffer, texel, unsupported };

DescClass classify(VkDescriptorType t) {
    switch (t) {
    case VK_DESCRIPTOR_TYPE_SAMPLER:
    case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
    case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
    case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
    case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT: return DescClass::image;
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
    case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER: return DescClass::buffer;
    case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
    case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER: return DescClass::texel;
    default: return DescClass::unsupported; // dynamic buffers, inline uniform blocks, acceleration structures...
    }
}

DeviceCtx* dev_of(VkCommandBuffer cb) { return Registry::get().device_for(cb); }

uint64_t shadow_key(VkPipelineBindPoint bp, uint32_t set) { return (uint64_t(bp) << 32) | set; }

// Writes one element, following the spec's "roll over into the next binding" rule.
// Returns false (and a reason) if the destination does not exist or types mismatch.
struct Placer {
    const SetLayoutInfo& li;
    PushShadow& shadow;
    const char* error = nullptr;

    PushShadow::Binding& binding_slot(uint32_t b) {
        auto& sb = shadow.bindings[b];
        const uint32_t n = li.bindings.at(b).count;
        if (sb.elems.size() != n) { sb.elems.resize(n); sb.valid.assign(n, 0); }
        return sb;
    }

    // `fill(i, descriptor)` supplies element i of the write.
    template <class Fill>
    bool place(uint32_t binding, uint32_t element, uint32_t count, VkDescriptorType type, Fill&& fill) {
        auto it = li.bindings.find(binding);
        if (it == li.bindings.end()) { error = "binding does not exist in the push layout"; return false; }
        uint32_t elem = element;
        for (uint32_t i = 0; i < count; ++i) {
            while (elem >= it->second.count) {
                elem -= it->second.count;
                ++it;
                if (it == li.bindings.end()) { error = "write runs past the last binding"; return false; }
            }
            if (it->second.type != type) { error = "descriptor type does not match the layout"; return false; }
            auto& sb = binding_slot(it->first);
            PushedDescriptor& pd = sb.elems[elem];
            pd = PushedDescriptor{};
            pd.type = type;
            fill(i, pd);
            sb.valid[elem] = 1;
            ++elem;
        }
        return true;
    }
};

struct PushError {
    const char* what;
};

} // namespace

namespace {

// Allocates a set for `layout` from the command buffer's chunks (growing as needed).
VkResult allocate_set(DeviceCtx& dev, PushCbState& st, VkDescriptorSetLayout layout,
                      const SetLayoutInfo& li, VkDescriptorSet* out) {
    auto& chunks = st.chunks[layout];

    auto make_chunk = [&]() -> VkResult {
        const uint32_t prev = chunks.empty() ? 0 : chunks.back().capacity;
        const uint32_t cap = std::min<uint32_t>(512, std::max<uint32_t>(16, prev * 2));
        std::vector<VkDescriptorPoolSize> sizes;
        for (auto& [b, bi] : li.bindings) {
            auto it = std::find_if(sizes.begin(), sizes.end(), [&](auto& s) { return s.type == bi.type; });
            if (it == sizes.end()) sizes.push_back({bi.type, bi.count * cap});
            else it->descriptorCount += bi.count * cap;
        }
        sizes.erase(std::remove_if(sizes.begin(), sizes.end(), [](auto& s) { return s.descriptorCount == 0; }), sizes.end());
        if (sizes.empty()) sizes.push_back({VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}); // empty layout: pool needs >= 1 size
        auto pi = vk_struct<VkDescriptorPoolCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
        pi.maxSets = cap;
        pi.poolSizeCount = static_cast<uint32_t>(sizes.size());
        pi.pPoolSizes = sizes.data();
        PushPoolChunk c;
        c.capacity = cap;
        VkResult r = dev.d.CreateDescriptorPool(dev.device, &pi, nullptr, &c.pool);
        if (r == VK_SUCCESS) chunks.push_back(c);
        return r;
    };

    for (int attempt = 0; attempt < 2; ++attempt) {
        if (chunks.empty() || chunks.back().used >= chunks.back().capacity) {
            if (VkResult r = make_chunk(); r != VK_SUCCESS) return r;
        }
        auto ai = vk_struct<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
        ai.descriptorPool = chunks.back().pool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &layout;
        VkResult r = dev.d.AllocateDescriptorSets(dev.device, &ai, out);
        if (r == VK_SUCCESS) { ++chunks.back().used; return r; }
        if (r == VK_ERROR_OUT_OF_POOL_MEMORY || r == VK_ERROR_FRAGMENTED_POOL) {
            chunks.back().used = chunks.back().capacity; // exhausted: next iteration makes a bigger chunk
            continue;
        }
        return r;
    }
    return VK_ERROR_OUT_OF_POOL_MEMORY;
}

// Replays the shadow into `set`.
void write_shadow(DeviceCtx& dev, const PushShadow& sh, VkDescriptorSet set) {
    struct Run { uint32_t binding, start, count; VkDescriptorType type; size_t offset; DescClass cls; };
    std::vector<Run> runs;
    std::vector<VkDescriptorImageInfo> images;
    std::vector<VkDescriptorBufferInfo> buffers;
    std::vector<VkBufferView> texels;
    size_t total = 0;
    for (auto& [b, sb] : sh.bindings) total += sb.elems.size();
    images.reserve(total); buffers.reserve(total); texels.reserve(total);

    for (auto& [b, sb] : sh.bindings) {
        for (uint32_t i = 0; i < sb.elems.size();) {
            if (!sb.valid[i]) { ++i; continue; }
            uint32_t j = i;
            while (j < sb.elems.size() && sb.valid[j] && sb.elems[j].type == sb.elems[i].type) ++j;
            Run r{b, i, j - i, sb.elems[i].type, 0, classify(sb.elems[i].type)};
            for (uint32_t k = i; k < j; ++k) {
                switch (r.cls) {
                case DescClass::image: if (k == i) r.offset = images.size(); images.push_back(sb.elems[k].image); break;
                case DescClass::buffer: if (k == i) r.offset = buffers.size(); buffers.push_back(sb.elems[k].buffer); break;
                default: if (k == i) r.offset = texels.size(); texels.push_back(sb.elems[k].texel); break;
                }
            }
            runs.push_back(r);
            i = j;
        }
    }
    std::vector<VkWriteDescriptorSet> writes;
    writes.reserve(runs.size());
    for (auto& r : runs) {
        auto w = vk_struct<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
        w.dstSet = set; w.dstBinding = r.binding; w.dstArrayElement = r.start;
        w.descriptorCount = r.count; w.descriptorType = r.type;
        if (r.cls == DescClass::image) w.pImageInfo = &images[r.offset];
        else if (r.cls == DescClass::buffer) w.pBufferInfo = &buffers[r.offset];
        else w.pTexelBufferView = &texels[r.offset];
        writes.push_back(w);
    }
    if (!writes.empty())
        dev.d.UpdateDescriptorSets(dev.device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
}

// Common tail of both push entry points. `merge` fills the shadow; returns an error string or null.
template <class Merge>
void push_impl(DeviceCtx& dev, VkCommandBuffer cb, VkPipelineBindPoint bp, VkPipelineLayout layout,
               uint32_t set, const char* fn, Merge&& merge) {
    auto rec = dev.cbs.get(cb);
    if (!rec) { V13E_ERROR("%s: unknown command buffer %p (was it allocated before the layer was active?)", fn, static_cast<void*>(cb)); return; }

    VkDescriptorSetLayout sl = dev.desc.pipeline_layout_set(layout, set);
    auto li = sl ? dev.desc.set_layout(sl) : nullptr;
    if (!li) { fail_cb(dev, cb, VK_ERROR_UNKNOWN, "push descriptors: unknown pipeline layout or set index"); return; }
    if (!li->push) { fail_cb(dev, cb, VK_ERROR_UNKNOWN, "push descriptors: set layout was not created with PUSH_DESCRIPTOR_BIT"); return; }

    PushShadow& sh = rec->push.shadows[shadow_key(bp, set)];
    if (sh.layout_signature != li->signature) { // different layout: previously pushed contents are disturbed
        sh = PushShadow{};
        sh.layout_signature = li->signature;
    }
    if (const char* err = merge(*li, sh)) { fail_cb(dev, cb, VK_ERROR_UNKNOWN, err); return; }

    VkDescriptorSet ds = VK_NULL_HANDLE;
    VkResult r = allocate_set(dev, rec->push, sl, *li, &ds);
    if (r != VK_SUCCESS) { fail_cb(dev, cb, r == VK_ERROR_OUT_OF_POOL_MEMORY ? VK_ERROR_OUT_OF_DEVICE_MEMORY : r, "push descriptors: descriptor set allocation failed"); return; }
    write_shadow(dev, sh, ds);
    dev.d.CmdBindDescriptorSets(cb, bp, layout, set, 1, &ds, 0, nullptr);
    ++rec->push.pushes;
}

} // namespace

namespace hooks {

VkResult VKAPI_CALL CreateDescriptorSetLayout(VkDevice device, const VkDescriptorSetLayoutCreateInfo* ci,
                                              const VkAllocationCallbacks* a, VkDescriptorSetLayout* out) {
    DeviceCtx* dev = Registry::get().device_for(device);
    VkDescriptorSetLayoutCreateInfo copy = *ci;
    const bool push = (ci->flags & VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR) != 0;
    if (push) {
        uint32_t total = 0;
        for (uint32_t i = 0; i < ci->bindingCount; ++i) {
            const auto& b = ci->pBindings[i];
            if (classify(b.descriptorType) == DescClass::unsupported) {
                V13E_ERROR("push descriptor layout: descriptor type %d is not allowed/supported in push sets", static_cast<int>(b.descriptorType));
                return VK_ERROR_FEATURE_NOT_PRESENT;
            }
            total += b.descriptorCount;
        }
        if (total > kMaxPushDescriptors)
            V13E_WARN("push descriptor layout has %u descriptors; maxPushDescriptors is %u (invalid usage)", total, kMaxPushDescriptors);
        copy.flags &= ~static_cast<VkDescriptorSetLayoutCreateFlags>(VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR);
    }
    VkResult r = dev->d.CreateDescriptorSetLayout(device, &copy, a, out);
    if (r == VK_SUCCESS) dev->desc.add_set_layout(*out, *ci);
    return r;
}

void VKAPI_CALL DestroyDescriptorSetLayout(VkDevice device, VkDescriptorSetLayout l, const VkAllocationCallbacks* a) {
    DeviceCtx* dev = Registry::get().device_for(device);
    dev->desc.remove_set_layout(l);
    dev->d.DestroyDescriptorSetLayout(device, l, a);
}

VkResult VKAPI_CALL CreatePipelineLayout(VkDevice device, const VkPipelineLayoutCreateInfo* ci,
                                         const VkAllocationCallbacks* a, VkPipelineLayout* out) {
    DeviceCtx* dev = Registry::get().device_for(device);
    VkResult r = dev->d.CreatePipelineLayout(device, ci, a, out);
    if (r == VK_SUCCESS) dev->desc.add_pipeline_layout(*out, *ci);
    return r;
}

void VKAPI_CALL DestroyPipelineLayout(VkDevice device, VkPipelineLayout l, const VkAllocationCallbacks* a) {
    DeviceCtx* dev = Registry::get().device_for(device);
    dev->desc.remove_pipeline_layout(l);
    dev->d.DestroyPipelineLayout(device, l, a);
}

VkResult VKAPI_CALL CreateDescriptorUpdateTemplate(VkDevice device, const VkDescriptorUpdateTemplateCreateInfo* ci,
                                                   const VkAllocationCallbacks* a, VkDescriptorUpdateTemplate* out) {
    DeviceCtx* dev = Registry::get().device_for(device);
    if (ci->templateType != VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_PUSH_DESCRIPTORS_KHR)
        return dev->d.CreateDescriptorUpdateTemplate ? dev->d.CreateDescriptorUpdateTemplate(device, ci, a, out)
                                                     : VK_ERROR_FEATURE_NOT_PRESENT;
    if (ci->pNext) { V13E_ERROR("push descriptor template: pNext not supported"); return VK_ERROR_FEATURE_NOT_PRESENT; }
    for (uint32_t i = 0; i < ci->descriptorUpdateEntryCount; ++i)
        if (classify(ci->pDescriptorUpdateEntries[i].descriptorType) == DescClass::unsupported) {
            V13E_ERROR("push descriptor template: unsupported descriptor type");
            return VK_ERROR_FEATURE_NOT_PRESENT;
        }
    PushTemplateInfo info;
    info.bind_point = ci->pipelineBindPoint;
    info.layout = ci->pipelineLayout;
    info.set = ci->set;
    info.entries.assign(ci->pDescriptorUpdateEntries, ci->pDescriptorUpdateEntries + ci->descriptorUpdateEntryCount);
    *out = dev->desc.add_push_template(std::move(info));
    return VK_SUCCESS;
}

void VKAPI_CALL DestroyDescriptorUpdateTemplate(VkDevice device, VkDescriptorUpdateTemplate t, const VkAllocationCallbacks* a) {
    DeviceCtx* dev = Registry::get().device_for(device);
    if (dev->desc.remove_push_template(t)) return; // layer-side object: the driver never saw it
    if (dev->d.DestroyDescriptorUpdateTemplate) dev->d.DestroyDescriptorUpdateTemplate(device, t, a);
}

void VKAPI_CALL UpdateDescriptorSetWithTemplate(VkDevice device, VkDescriptorSet set, VkDescriptorUpdateTemplate t, const void* data) {
    DeviceCtx* dev = Registry::get().device_for(device);
    if (dev->desc.push_template(t)) {
        // Invalid usage by the application. Passing our private handle to the driver would crash it.
        V13E_ERROR("vkUpdateDescriptorSetWithTemplate called with a push-descriptor template: ignored");
        return;
    }
    if (dev->d.UpdateDescriptorSetWithTemplate) dev->d.UpdateDescriptorSetWithTemplate(device, set, t, data);
}

void VKAPI_CALL CmdPushDescriptorSet(VkCommandBuffer cb, VkPipelineBindPoint bp, VkPipelineLayout layout,
                                     uint32_t set, uint32_t count, const VkWriteDescriptorSet* writes) {
    DeviceCtx* dev = dev_of(cb);
    if (!dev) return;
    push_impl(*dev, cb, bp, layout, set, "vkCmdPushDescriptorSet",
              [&](const SetLayoutInfo& li, PushShadow& sh) -> const char* {
        if (count && !writes) return "vkCmdPushDescriptorSet: null pDescriptorWrites";
        Placer p{li, sh};
        for (uint32_t i = 0; i < count; ++i) {
            const auto& w = writes[i];
            if (w.pNext) return "vkCmdPushDescriptorSet: pNext on a write is not supported";
            const DescClass cls = classify(w.descriptorType);
            if (cls == DescClass::unsupported) return "vkCmdPushDescriptorSet: unsupported descriptor type";
            if ((cls == DescClass::image && !w.pImageInfo) || (cls == DescClass::buffer && !w.pBufferInfo) ||
                (cls == DescClass::texel && !w.pTexelBufferView))
                return "vkCmdPushDescriptorSet: missing descriptor data array";
            bool ok = p.place(w.dstBinding, w.dstArrayElement, w.descriptorCount, w.descriptorType,
                              [&](uint32_t k, PushedDescriptor& d) {
                if (cls == DescClass::image) d.image = w.pImageInfo[k];
                else if (cls == DescClass::buffer) d.buffer = w.pBufferInfo[k];
                else d.texel = w.pTexelBufferView[k];
            });
            if (!ok) return p.error;
        }
        return nullptr;
    });
}

void VKAPI_CALL CmdPushDescriptorSetWithTemplate(VkCommandBuffer cb, VkDescriptorUpdateTemplate t,
                                                 VkPipelineLayout layout, uint32_t set, const void* data) {
    DeviceCtx* dev = dev_of(cb);
    if (!dev) return;
    auto tpl = dev->desc.push_template(t);
    if (!tpl) { fail_cb(*dev, cb, VK_ERROR_UNKNOWN, "vkCmdPushDescriptorSetWithTemplate: not a push descriptor template"); return; }
    if (!data) { fail_cb(*dev, cb, VK_ERROR_UNKNOWN, "vkCmdPushDescriptorSetWithTemplate: null pData"); return; }
    push_impl(*dev, cb, tpl->bind_point, layout, set, "vkCmdPushDescriptorSetWithTemplate",
              [&](const SetLayoutInfo& li, PushShadow& sh) -> const char* {
        Placer p{li, sh};
        const auto* base = static_cast<const char*>(data);
        for (const auto& e : tpl->entries) {
            const DescClass cls = classify(e.descriptorType);
            bool ok = p.place(e.dstBinding, e.dstArrayElement, e.descriptorCount, e.descriptorType,
                              [&](uint32_t k, PushedDescriptor& d) {
                const char* src = base + e.offset + size_t(k) * e.stride;
                if (cls == DescClass::image) std::memcpy(&d.image, src, sizeof d.image);
                else if (cls == DescClass::buffer) std::memcpy(&d.buffer, src, sizeof d.buffer);
                else std::memcpy(&d.texel, src, sizeof d.texel);
            });
            if (!ok) return p.error;
        }
        return nullptr;
    });
}

} // namespace hooks
} // namespace v13e
