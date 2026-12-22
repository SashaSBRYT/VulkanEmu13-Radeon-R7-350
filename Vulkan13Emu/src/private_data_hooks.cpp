#include "vulkan13emu/hooks.hpp"
#include "vulkan13emu/log.hpp"

namespace v13e::hooks {

VkResult VKAPI_CALL CreatePrivateDataSlot(VkDevice device, const VkPrivateDataSlotCreateInfo* ci,
                                          const VkAllocationCallbacks*, VkPrivateDataSlot* out) {
    DeviceCtx* dev = Registry::get().device_for(device);
    if (!dev) return VK_ERROR_DEVICE_LOST;
    if (!ci || !out) return VK_ERROR_UNKNOWN;
    if (ci->pNext || ci->flags != 0) {
        V13E_ERROR("vkCreatePrivateDataSlot: unsupported flags/pNext");
        return VK_ERROR_FEATURE_NOT_PRESENT;
    }
    *out = dev->priv.create_slot();
    return VK_SUCCESS;
}

void VKAPI_CALL DestroyPrivateDataSlot(VkDevice device, VkPrivateDataSlot slot, const VkAllocationCallbacks*) {
    DeviceCtx* dev = Registry::get().device_for(device);
    if (!dev || slot == VK_NULL_HANDLE) return;
    if (!dev->priv.destroy_slot(slot)) V13E_WARN("vkDestroyPrivateDataSlot: unknown slot");
}

VkResult VKAPI_CALL SetPrivateData(VkDevice device, VkObjectType type, uint64_t object, VkPrivateDataSlot slot, uint64_t data) {
    DeviceCtx* dev = Registry::get().device_for(device);
    if (!dev) return VK_ERROR_DEVICE_LOST;
    if (!dev->priv.set(type, object, slot, data)) {
        V13E_ERROR("vkSetPrivateData: unknown slot");
        return VK_ERROR_OUT_OF_HOST_MEMORY; // the only failure codes the spec allows here
    }
    return VK_SUCCESS;
}

void VKAPI_CALL GetPrivateData(VkDevice device, VkObjectType type, uint64_t object, VkPrivateDataSlot slot, uint64_t* data) {
    DeviceCtx* dev = Registry::get().device_for(device);
    if (!data) return;
    *data = 0;
    if (!dev || !dev->priv.get(type, object, slot, data)) V13E_WARN("vkGetPrivateData: unknown slot");
}

} // namespace v13e::hooks
