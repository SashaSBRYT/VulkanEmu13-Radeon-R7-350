#include "vulkan13emu/context.hpp"

#include "vulkan13emu/log.hpp"

#include <cstdlib>

namespace v13e {

Registry& Registry::get() {
    static Registry r;
    return r;
}

InstanceCtx* Registry::add_instance(void* key, std::unique_ptr<InstanceCtx> c) {
    std::unique_lock lk(m_);
    auto* raw = c.get();
    instances_[key] = std::move(c);
    return raw;
}
InstanceCtx* Registry::instance_by_key(void* key) const {
    std::shared_lock lk(m_);
    auto it = instances_.find(key);
    return it == instances_.end() ? nullptr : it->second.get();
}
std::unique_ptr<InstanceCtx> Registry::remove_instance(void* key) {
    std::unique_lock lk(m_);
    auto it = instances_.find(key);
    if (it == instances_.end()) return nullptr;
    auto c = std::move(it->second);
    instances_.erase(it);
    for (auto p = physdevs_.begin(); p != physdevs_.end();)
        p = p->second->inst == c.get() ? physdevs_.erase(p) : std::next(p);
    return c;
}

PhysDevCtx* Registry::physdev(VkPhysicalDevice pd) {
    InstanceCtx* inst = instance_by_key(dispatch_key(pd));
    if (!inst) return nullptr;
    {
        std::shared_lock lk(m_);
        auto it = physdevs_.find(pd);
        if (it != physdevs_.end()) return it->second.get();
    }
    // Detection calls into the driver: do it without holding the registry lock.
    auto ctx = std::make_unique<PhysDevCtx>();
    ctx->pd = pd;
    ctx->inst = inst;
    ctx->caps = detect_capabilities(inst->d, pd, std::getenv("V13E_DISABLE"));
    std::unique_lock lk(m_);
    auto [it, inserted] = physdevs_.emplace(pd, std::move(ctx));
    return it->second.get();
}

DeviceCtx* Registry::add_device(void* key, std::unique_ptr<DeviceCtx> c) {
    std::unique_lock lk(m_);
    auto* raw = c.get();
    devices_[key] = std::move(c);
    return raw;
}
DeviceCtx* Registry::device_by_key(void* key) const {
    std::shared_lock lk(m_);
    auto it = devices_.find(key);
    return it == devices_.end() ? nullptr : it->second.get();
}
std::unique_ptr<DeviceCtx> Registry::remove_device(void* key) {
    std::unique_lock lk(m_);
    auto it = devices_.find(key);
    if (it == devices_.end()) return nullptr;
    auto c = std::move(it->second);
    devices_.erase(it);
    return c;
}

void Registry::clear() {
    std::unique_lock lk(m_);
    devices_.clear();
    physdevs_.clear();
    instances_.clear();
}

} // namespace v13e
