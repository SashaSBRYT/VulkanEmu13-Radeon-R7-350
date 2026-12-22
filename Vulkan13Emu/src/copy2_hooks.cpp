#include "vulkan13emu/hooks.hpp"
#include "vulkan13emu/log.hpp"

namespace v13e::hooks {
namespace {

// Rejects pNext chains: the only defined extension structs (VK_QCOM_rotated_copy_commands)
// change semantics and have no legacy equivalent, so they must never be dropped silently.
template <class Info>
bool check_info(DeviceCtx& dev, VkCommandBuffer cb, const Info* info, const char* fn) {
    if (!info) { fail_cb(dev, cb, VK_ERROR_UNKNOWN, "null copy info"); return false; }
    if (info->pNext) {
        char m[96]; std::snprintf(m, sizeof m, "%s: pNext on info structure is not supported", fn);
        fail_cb(dev, cb, VK_ERROR_FEATURE_NOT_PRESENT, m);
        return false;
    }
    if (info->regionCount && !info->pRegions) { fail_cb(dev, cb, VK_ERROR_UNKNOWN, "null pRegions"); return false; }
    return true;
}

template <class Region>
bool regions_clean(DeviceCtx& dev, VkCommandBuffer cb, const Region* r, uint32_t n, const char* fn) {
    for (uint32_t i = 0; i < n; ++i)
        if (r[i].pNext) {
            char m[96]; std::snprintf(m, sizeof m, "%s: pNext on region %u is not supported", fn, i);
            fail_cb(dev, cb, VK_ERROR_FEATURE_NOT_PRESENT, m);
            return false;
        }
    return true;
}

} // namespace

void VKAPI_CALL CmdCopyBuffer2(VkCommandBuffer cb, const VkCopyBufferInfo2* info) {
    DeviceCtx* dev = Registry::get().device_for(cb);
    if (!dev || !check_info(*dev, cb, info, "vkCmdCopyBuffer2") ||
        !regions_clean(*dev, cb, info->pRegions, info->regionCount, "vkCmdCopyBuffer2")) return;
    std::vector<VkBufferCopy> r(info->regionCount);
    for (uint32_t i = 0; i < r.size(); ++i)
        r[i] = {info->pRegions[i].srcOffset, info->pRegions[i].dstOffset, info->pRegions[i].size};
    dev->d.CmdCopyBuffer(cb, info->srcBuffer, info->dstBuffer, info->regionCount, r.data());
}

void VKAPI_CALL CmdCopyImage2(VkCommandBuffer cb, const VkCopyImageInfo2* info) {
    DeviceCtx* dev = Registry::get().device_for(cb);
    if (!dev || !check_info(*dev, cb, info, "vkCmdCopyImage2") ||
        !regions_clean(*dev, cb, info->pRegions, info->regionCount, "vkCmdCopyImage2")) return;
    std::vector<VkImageCopy> r(info->regionCount);
    for (uint32_t i = 0; i < r.size(); ++i) {
        const auto& s = info->pRegions[i];
        r[i] = {s.srcSubresource, s.srcOffset, s.dstSubresource, s.dstOffset, s.extent};
    }
    dev->d.CmdCopyImage(cb, info->srcImage, info->srcImageLayout, info->dstImage, info->dstImageLayout,
                        info->regionCount, r.data());
}

void VKAPI_CALL CmdCopyBufferToImage2(VkCommandBuffer cb, const VkCopyBufferToImageInfo2* info) {
    DeviceCtx* dev = Registry::get().device_for(cb);
    if (!dev || !check_info(*dev, cb, info, "vkCmdCopyBufferToImage2") ||
        !regions_clean(*dev, cb, info->pRegions, info->regionCount, "vkCmdCopyBufferToImage2")) return;
    std::vector<VkBufferImageCopy> r(info->regionCount);
    for (uint32_t i = 0; i < r.size(); ++i) {
        const auto& s = info->pRegions[i];
        r[i] = {s.bufferOffset, s.bufferRowLength, s.bufferImageHeight, s.imageSubresource, s.imageOffset, s.imageExtent};
    }
    dev->d.CmdCopyBufferToImage(cb, info->srcBuffer, info->dstImage, info->dstImageLayout, info->regionCount, r.data());
}

void VKAPI_CALL CmdCopyImageToBuffer2(VkCommandBuffer cb, const VkCopyImageToBufferInfo2* info) {
    DeviceCtx* dev = Registry::get().device_for(cb);
    if (!dev || !check_info(*dev, cb, info, "vkCmdCopyImageToBuffer2") ||
        !regions_clean(*dev, cb, info->pRegions, info->regionCount, "vkCmdCopyImageToBuffer2")) return;
    std::vector<VkBufferImageCopy> r(info->regionCount);
    for (uint32_t i = 0; i < r.size(); ++i) {
        const auto& s = info->pRegions[i];
        r[i] = {s.bufferOffset, s.bufferRowLength, s.bufferImageHeight, s.imageSubresource, s.imageOffset, s.imageExtent};
    }
    dev->d.CmdCopyImageToBuffer(cb, info->srcImage, info->srcImageLayout, info->dstBuffer, info->regionCount, r.data());
}

void VKAPI_CALL CmdBlitImage2(VkCommandBuffer cb, const VkBlitImageInfo2* info) {
    DeviceCtx* dev = Registry::get().device_for(cb);
    if (!dev || !check_info(*dev, cb, info, "vkCmdBlitImage2") ||
        !regions_clean(*dev, cb, info->pRegions, info->regionCount, "vkCmdBlitImage2")) return;
    std::vector<VkImageBlit> r(info->regionCount);
    for (uint32_t i = 0; i < r.size(); ++i) {
        const auto& s = info->pRegions[i];
        r[i].srcSubresource = s.srcSubresource;
        r[i].dstSubresource = s.dstSubresource;
        for (int k = 0; k < 2; ++k) { r[i].srcOffsets[k] = s.srcOffsets[k]; r[i].dstOffsets[k] = s.dstOffsets[k]; }
    }
    dev->d.CmdBlitImage(cb, info->srcImage, info->srcImageLayout, info->dstImage, info->dstImageLayout,
                        info->regionCount, r.data(), info->filter);
}

void VKAPI_CALL CmdResolveImage2(VkCommandBuffer cb, const VkResolveImageInfo2* info) {
    DeviceCtx* dev = Registry::get().device_for(cb);
    if (!dev || !check_info(*dev, cb, info, "vkCmdResolveImage2") ||
        !regions_clean(*dev, cb, info->pRegions, info->regionCount, "vkCmdResolveImage2")) return;
    std::vector<VkImageResolve> r(info->regionCount);
    for (uint32_t i = 0; i < r.size(); ++i) {
        const auto& s = info->pRegions[i];
        r[i] = {s.srcSubresource, s.srcOffset, s.dstSubresource, s.dstOffset, s.extent};
    }
    dev->d.CmdResolveImage(cb, info->srcImage, info->srcImageLayout, info->dstImage, info->dstImageLayout,
                           info->regionCount, r.data());
}

} // namespace v13e::hooks
