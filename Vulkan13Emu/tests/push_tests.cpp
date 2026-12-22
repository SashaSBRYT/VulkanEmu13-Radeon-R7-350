// VK_KHR_push_descriptor emulation through the real layer hooks.
#include "fixture.hpp"
#include <thread>

using namespace t;
using v13e::vk_struct;

namespace {
const char* kPD = "VK_KHR_push_descriptor";

mock::Config cfg(std::vector<std::string> exts = {}) { mock::Config c; c.exts = std::move(exts); return c; }

struct Ctx : Fixture {
    VkDescriptorSetLayout push_layout{}, plain_layout{};
    VkPipelineLayout pl{};
    VkCommandBuffer cb{};

    explicit Ctx(mock::Config c, std::vector<const char*> exts = {kPD}) : Fixture(std::move(c), std::move(exts)) {
        // Set 0: push layout with a uniform buffer (binding 0, 1 element), a combined image sampler
        // (binding 1, 2 elements) and a storage buffer (binding 2).
        VkDescriptorSetLayoutBinding b[3] = {};
        b[0] = {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_ALL, nullptr};
        b[1] = {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2, VK_SHADER_STAGE_ALL, nullptr};
        b[2] = {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_ALL, nullptr};
        auto li = vk_struct<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
        li.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
        li.bindingCount = 3; li.pBindings = b;
        auto create = app.fn<PFN_vkCreateDescriptorSetLayout>("vkCreateDescriptorSetLayout");
        create(app.device, &li, nullptr, &push_layout);
        li.flags = 0; li.bindingCount = 1;
        create(app.device, &li, nullptr, &plain_layout);

        VkDescriptorSetLayout sls[2] = {push_layout, plain_layout};
        auto pi = vk_struct<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
        pi.setLayoutCount = 2; pi.pSetLayouts = sls;
        app.fn<PFN_vkCreatePipelineLayout>("vkCreatePipelineLayout")(app.device, &pi, nullptr, &pl);
        cb = alloc_cb();
        begin(cb);
    }
    void push(const std::vector<VkWriteDescriptorSet>& w, uint32_t set = 0, VkPipelineBindPoint bp = VK_PIPELINE_BIND_POINT_GRAPHICS) {
        app.fn<PFN_vkCmdPushDescriptorSetKHR>("vkCmdPushDescriptorSetKHR")(cb, bp, pl, set, static_cast<uint32_t>(w.size()), w.data());
    }
};

VkWriteDescriptorSet ubo_write(const VkDescriptorBufferInfo* bi, uint32_t binding = 0, VkDescriptorType t = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER) {
    auto w = vk_struct<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    w.dstBinding = binding; w.descriptorCount = 1; w.descriptorType = t; w.pBufferInfo = bi;
    return w;
}
VkWriteDescriptorSet img_write(const VkDescriptorImageInfo* ii, uint32_t n, uint32_t binding = 1, uint32_t elem = 0) {
    auto w = vk_struct<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    w.dstBinding = binding; w.dstArrayElement = elem; w.descriptorCount = n;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w.pImageInfo = ii;
    return w;
}
VkBuffer buf(uint64_t v) { return Fixture::u64_handle<VkBuffer>(v); }
VkImageView view(uint64_t v) { return Fixture::u64_handle<VkImageView>(v); }
VkSampler smp(uint64_t v) { return Fixture::u64_handle<VkSampler>(v); }

size_t live_pools(const mock::State& s) { size_t n = 0; for (auto& p : s.pools) n += p.alive; return n; }
} // namespace

TEST(push_flag_is_stripped_before_the_driver_sees_the_layout) {
    Ctx c(cfg());
    CHECK(c.st().errors.empty());
    CHECK(c.st().set_layouts.size() == 2);
    for (auto& l : c.st().set_layouts) CHECK((l.flags & VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR) == 0);
    CHECK(c.st().set_layouts[0].bindings == 3);
}

TEST(push_becomes_pool_alloc_update_bind) {
    Ctx c(cfg());
    VkDescriptorBufferInfo bi{buf(0xB1), 16, 256};
    c.push({ubo_write(&bi)});
    auto& s = c.st();
    CHECK(s.pools.size() == 1 && s.pools[0].max_sets == 16);
    CHECK(s.sets_allocated == 1);
    CHECK(s.writes.size() == 1);
    CHECK(s.writes[0].binding == 0 && s.writes[0].type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
    CHECK(s.writes[0].buffers.size() == 1 && s.writes[0].buffers[0].buffer == buf(0xB1));
    CHECK(s.writes[0].buffers[0].offset == 16 && s.writes[0].buffers[0].range == 256);
    CHECK(s.binds.size() == 1 && s.binds[0].layout == c.pl && s.binds[0].first == 0);
    CHECK(s.binds[0].bp == VK_PIPELINE_BIND_POINT_GRAPHICS);
    CHECK(s.binds[0].sets.size() == 1 && s.binds[0].sets[0] == s.writes[0].set);
    // order: allocate -> update -> bind
    auto& calls = s.calls;
    auto pos = [&](const char* n) { for (size_t i = 0; i < calls.size(); ++i) if (calls[i] == n) return int(i); return -1; };
    CHECK(pos("AllocateDescriptorSets") < pos("UpdateDescriptorSets"));
    CHECK(pos("UpdateDescriptorSets") < pos("CmdBindDescriptorSets"));
    CHECK(c.end(c.cb) == VK_SUCCESS);
    CHECK(s.errors.empty());
}

TEST(push_shadow_keeps_earlier_bindings_when_pushing_a_subset) {
    Ctx c(cfg());
    VkDescriptorBufferInfo ub{buf(0xB1), 0, 64};
    VkDescriptorImageInfo ii[2] = {{smp(1), view(2), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, {smp(3), view(4), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
    c.push({ubo_write(&ub), img_write(ii, 2)});
    c.st().writes.clear();

    VkDescriptorBufferInfo ub2{buf(0xB2), 0, 128};
    c.push({ubo_write(&ub2)}); // only binding 0 changes; binding 1 must survive in the new set
    auto& w = c.st().writes;
    CHECK(w.size() == 2);
    bool saw0 = false, saw1 = false;
    for (auto& r : w) {
        if (r.binding == 0) { saw0 = true; CHECK(r.buffers.at(0).buffer == buf(0xB2)); }
        if (r.binding == 1) { saw1 = true; CHECK(r.count == 2 && r.images.at(1).imageView == view(4)); }
    }
    CHECK(saw0 && saw1);
    CHECK(c.st().binds.size() == 2 && c.st().binds[0].sets[0] != c.st().binds[1].sets[0]); // fresh set each time
    CHECK(c.st().errors.empty());
}

TEST(push_partial_array_write_and_rollover_into_next_binding) {
    Ctx c(cfg());
    // Write 2 elements starting at binding 1, element 1: element 1 of binding 1, then rolls into
    // binding 2 (which has a different type -> invalid) ... so first use a valid one:
    VkDescriptorImageInfo ii[1] = {{smp(7), view(8), VK_IMAGE_LAYOUT_GENERAL}};
    c.push({img_write(ii, 1, 1, 1)}); // element 1 only
    auto& w = c.st().writes;
    CHECK(w.size() == 1 && w[0].binding == 1 && w[0].element == 1 && w[0].count == 1);

    // Roll-over with a type mismatch must be an error, not a silent truncation.
    c.st().writes.clear();
    VkDescriptorImageInfo two[2] = {ii[0], ii[0]};
    c.push({img_write(two, 2, 1, 1)}); // element 1 of binding 1, then binding 2 (storage buffer)
    CHECK(c.st().writes.empty());
    CHECK(c.end(c.cb) == VK_ERROR_UNKNOWN);
}

TEST(push_layout_mismatch_and_bad_input_fail_the_command_buffer) {
    {   // pushing to a set whose layout is NOT a push layout
        Ctx c(cfg());
        VkDescriptorBufferInfo bi{buf(1), 0, 4};
        c.push({ubo_write(&bi)}, 1);
        CHECK(c.st().binds.empty() && c.st().pools.empty());
        CHECK(c.end(c.cb) == VK_ERROR_UNKNOWN);
    }
    {   // binding that does not exist
        Ctx c(cfg());
        VkDescriptorBufferInfo bi{buf(1), 0, 4};
        c.push({ubo_write(&bi, 9)});
        CHECK(c.st().binds.empty());
        CHECK(c.end(c.cb) == VK_ERROR_UNKNOWN);
    }
    {   // wrong descriptor type for the binding
        Ctx c(cfg());
        VkDescriptorBufferInfo bi{buf(1), 0, 4};
        c.push({ubo_write(&bi, 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)});
        CHECK(c.st().binds.empty());
        CHECK(c.end(c.cb) == VK_ERROR_UNKNOWN);
    }
    {   // missing data array
        Ctx c(cfg());
        c.push({ubo_write(nullptr)});
        CHECK(c.st().binds.empty());
        CHECK(c.end(c.cb) == VK_ERROR_UNKNOWN);
    }
    {   // pNext on a write is not supported -> explicit error, not ignored
        Ctx c(cfg());
        VkDescriptorBufferInfo bi{buf(1), 0, 4};
        auto w = ubo_write(&bi);
        int dummy = 0; w.pNext = &dummy;
        c.push({w});
        CHECK(c.st().binds.empty());
        CHECK(c.end(c.cb) == VK_ERROR_UNKNOWN);
    }
}

TEST(push_layouts_with_unsupported_descriptor_types_are_rejected) {
    Ctx c(cfg());
    VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_ALL, nullptr};
    auto li = vk_struct<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
    li.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
    li.bindingCount = 1; li.pBindings = &b;
    VkDescriptorSetLayout l{};
    const size_t before = c.st().set_layouts.size();
    CHECK(c.app.fn<PFN_vkCreateDescriptorSetLayout>("vkCreateDescriptorSetLayout")(c.app.device, &li, nullptr, &l) == VK_ERROR_FEATURE_NOT_PRESENT);
    CHECK(c.st().set_layouts.size() == before); // the driver never saw it
}

TEST(push_pool_chunks_grow_when_exhausted) {
    Ctx c(cfg());
    VkDescriptorBufferInfo bi{buf(1), 0, 4};
    for (int i = 0; i < 17; ++i) c.push({ubo_write(&bi)});
    auto& s = c.st();
    CHECK(s.sets_allocated == 17);
    CHECK(s.pools.size() == 2);
    CHECK(s.pools[0].max_sets == 16 && s.pools[1].max_sets == 32);
    CHECK(s.binds.size() == 17);
    CHECK(c.end(c.cb) == VK_SUCCESS);
    CHECK(s.errors.empty());
}

TEST(push_recovers_when_driver_reports_pool_exhaustion_early) {
    // A driver may report OUT_OF_POOL_MEMORY before our own counter says "full"
    // (e.g. descriptor-type budget). The layer must switch to a new chunk, not fail.
    Ctx c(cfg());
    VkDescriptorBufferInfo bi{buf(1), 0, 4};
    c.push({ubo_write(&bi)});
    c.st().pools[0].max_sets = 1; // pretend the pool is smaller than we asked for
    c.push({ubo_write(&bi)});
    CHECK(c.st().pools.size() == 2);
    CHECK(c.st().binds.size() == 2);
    CHECK(c.end(c.cb) == VK_SUCCESS);
}

TEST(push_pools_are_reset_not_destroyed_when_the_command_buffer_is_reset) {
    Ctx c(cfg());
    VkDescriptorBufferInfo bi{buf(1), 0, 4};
    for (int i = 0; i < 3; ++i) c.push({ubo_write(&bi)});
    CHECK(c.st().pools.size() == 1);
    CHECK(c.end(c.cb) == VK_SUCCESS);
    CHECK(c.begin(c.cb) == VK_SUCCESS); // implicit reset
    CHECK(c.st().pool_destroyed == 0);
    CHECK(c.st().pools[0].resets == 1 && c.st().pools[0].used == 0);
    // After the reset, pushing starts over in the same pool (no growth).
    for (int i = 0; i < 3; ++i) c.push({ubo_write(&bi)});
    CHECK(c.st().pools.size() == 1);
    CHECK(c.st().errors.empty());
}

TEST(push_shadow_is_cleared_by_command_buffer_reset) {
    Ctx c(cfg());
    VkDescriptorBufferInfo ub{buf(1), 0, 4};
    VkDescriptorImageInfo ii[2] = {{smp(1), view(2), VK_IMAGE_LAYOUT_GENERAL}, {smp(3), view(4), VK_IMAGE_LAYOUT_GENERAL}};
    c.push({ubo_write(&ub), img_write(ii, 2)});
    CHECK(c.end(c.cb) == VK_SUCCESS);
    c.begin(c.cb);
    c.st().writes.clear();
    c.push({ubo_write(&ub)});
    CHECK(c.st().writes.size() == 1); // binding 1 from the previous recording must not leak in
}

TEST(push_resources_are_released_on_free_pool_destroy_and_device_destroy) {
    {   // vkFreeCommandBuffers
        Ctx c(cfg());
        VkDescriptorBufferInfo bi{buf(1), 0, 4};
        c.push({ubo_write(&bi)});
        c.end(c.cb);
        c.app.fn<PFN_vkFreeCommandBuffers>("vkFreeCommandBuffers")(c.app.device, Fixture::u64_handle<VkCommandPool>(0x77), 1, &c.cb);
        CHECK(live_pools(c.st()) == 0);
    }
    {   // vkDestroyCommandPool
        Ctx c(cfg());
        VkDescriptorBufferInfo bi{buf(1), 0, 4};
        c.push({ubo_write(&bi)});
        c.end(c.cb);
        c.app.fn<PFN_vkDestroyCommandPool>("vkDestroyCommandPool")(c.app.device, Fixture::u64_handle<VkCommandPool>(0x77), nullptr);
        CHECK(live_pools(c.st()) == 0);
    }
    {   // vkDestroyDevice with the command buffer still allocated
        mock::State* sp;
        {
            Ctx c(cfg());
            sp = &c.st();
            VkDescriptorBufferInfo bi{buf(1), 0, 4};
            for (int i = 0; i < 20; ++i) c.push({ubo_write(&bi)});
            CHECK(sp->pools.size() == 2);
            c.app.destroy_device();
            CHECK(live_pools(*sp) == 0);
            CHECK(sp->pool_destroyed == 2);
            CHECK(sp->errors.empty());
        }
    }
}

TEST(push_with_template_uses_layer_side_handle_that_never_reaches_the_driver) {
    Ctx c(cfg());
    struct Data { VkDescriptorBufferInfo ub; VkDescriptorImageInfo img[2]; } data{
        {buf(0xAA), 8, 32}, {{smp(1), view(2), VK_IMAGE_LAYOUT_GENERAL}, {smp(3), view(4), VK_IMAGE_LAYOUT_GENERAL}}};
    VkDescriptorUpdateTemplateEntry e[2] = {};
    e[0] = {0, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, offsetof(Data, ub), sizeof(VkDescriptorBufferInfo)};
    e[1] = {1, 0, 2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, offsetof(Data, img), sizeof(VkDescriptorImageInfo)};
    auto ti = vk_struct<VkDescriptorUpdateTemplateCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_UPDATE_TEMPLATE_CREATE_INFO);
    ti.descriptorUpdateEntryCount = 2; ti.pDescriptorUpdateEntries = e;
    ti.templateType = VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_PUSH_DESCRIPTORS_KHR;
    ti.pipelineBindPoint = VK_PIPELINE_BIND_POINT_COMPUTE; ti.pipelineLayout = c.pl; ti.set = 0;
    VkDescriptorUpdateTemplate t{};
    CHECK(c.app.fn<PFN_vkCreateDescriptorUpdateTemplateKHR>("vkCreateDescriptorUpdateTemplateKHR")(c.app.device, &ti, nullptr, &t) == VK_SUCCESS);
    CHECK(t != VK_NULL_HANDLE);

    c.app.fn<PFN_vkCmdPushDescriptorSetWithTemplateKHR>("vkCmdPushDescriptorSetWithTemplateKHR")(c.cb, t, c.pl, 0, &data);
    auto& s = c.st();
    CHECK(s.binds.size() == 1 && s.binds[0].bp == VK_PIPELINE_BIND_POINT_COMPUTE); // bind point comes from the template
    CHECK(s.writes.size() == 2);
    for (auto& r : s.writes) {
        if (r.binding == 0) CHECK(r.buffers.at(0).buffer == buf(0xAA) && r.buffers[0].range == 32);
        if (r.binding == 1) CHECK(r.images.size() == 2 && r.images[1].sampler == smp(3));
    }
    // Using the push template as an ordinary update template is invalid usage: it must not crash the driver.
    c.app.fn<PFN_vkUpdateDescriptorSetWithTemplateKHR>("vkUpdateDescriptorSetWithTemplateKHR")(c.app.device, VkDescriptorSet{}, t, &data);
    CHECK(s.writes.size() == 2);
    c.app.fn<PFN_vkDestroyDescriptorUpdateTemplateKHR>("vkDestroyDescriptorUpdateTemplateKHR")(c.app.device, t, nullptr);
    for (auto& call : s.calls) CHECK(call.find("DescriptorUpdateTemplate") == std::string::npos);
    CHECK(c.end(c.cb) == VK_SUCCESS);
    CHECK(s.errors.empty());
}

TEST(push_template_with_dynamic_descriptor_type_is_rejected) {
    Ctx c(cfg());
    VkDescriptorUpdateTemplateEntry e{0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 0, sizeof(VkDescriptorBufferInfo)};
    auto ti = vk_struct<VkDescriptorUpdateTemplateCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_UPDATE_TEMPLATE_CREATE_INFO);
    ti.descriptorUpdateEntryCount = 1; ti.pDescriptorUpdateEntries = &e;
    ti.templateType = VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_PUSH_DESCRIPTORS_KHR;
    ti.pipelineLayout = c.pl;
    VkDescriptorUpdateTemplate t{};
    CHECK(c.app.fn<PFN_vkCreateDescriptorUpdateTemplateKHR>("vkCreateDescriptorUpdateTemplateKHR")(c.app.device, &ti, nullptr, &t) == VK_ERROR_FEATURE_NOT_PRESENT);
}

TEST(push_to_unknown_pipeline_layout_is_an_error_not_a_crash) {
    Ctx c(cfg());
    VkDescriptorBufferInfo bi{buf(1), 0, 4};
    auto w = ubo_write(&bi);
    c.app.fn<PFN_vkCmdPushDescriptorSetKHR>("vkCmdPushDescriptorSetKHR")(c.cb, VK_PIPELINE_BIND_POINT_GRAPHICS, Fixture::u64_handle<VkPipelineLayout>(0xDEAD), 0, 1, &w);
    CHECK(c.st().binds.empty());
    CHECK(c.end(c.cb) == VK_ERROR_UNKNOWN);
}

TEST(push_native_driver_is_passed_through_without_emulation) {
    mock::Config mc = cfg({kPD});
    Ctx c(mc, {kPD});
    CHECK(c.dev()->is_active(v13e::Feature::push_descriptor) == false); // nothing is hooked when native
    VkDescriptorBufferInfo bi{buf(1), 0, 4};
    auto w = ubo_write(&bi);
    c.app.fn<PFN_vkCmdPushDescriptorSetKHR>("vkCmdPushDescriptorSetKHR")(c.cb, VK_PIPELINE_BIND_POINT_GRAPHICS, c.pl, 0, 1, &w);
    CHECK(c.st().count("native:CmdPushDescriptorSetKHR") == 1);
    CHECK(c.st().pools.empty() && c.st().binds.empty());
    // With a native driver the PUSH flag must reach it unchanged.
    CHECK((c.st().set_layouts[0].flags & VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR) != 0);
}

TEST(push_two_bind_points_and_two_sets_keep_independent_shadows) {
    Ctx c(cfg());
    VkDescriptorBufferInfo a{buf(0xA), 0, 4}, b{buf(0xB), 0, 4};
    c.push({ubo_write(&a)}, 0, VK_PIPELINE_BIND_POINT_GRAPHICS);
    c.push({ubo_write(&b, 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)}, 0, VK_PIPELINE_BIND_POINT_COMPUTE);
    auto& w = c.st().writes;
    CHECK(w.size() == 2);                        // compute push must not drag graphics' binding 0 along
    CHECK(w[1].binding == 2 && w[1].type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
}

TEST(push_is_thread_safe_across_command_buffers) {
    Ctx c(cfg());
    constexpr int kThreads = 8, kPushes = 40;
    std::vector<VkCommandBuffer> cbs;
    for (int i = 0; i < kThreads; ++i) { cbs.push_back(c.alloc_cb()); c.begin(cbs.back()); }
    std::vector<std::thread> th;
    auto push = c.app.fn<PFN_vkCmdPushDescriptorSetKHR>("vkCmdPushDescriptorSetKHR");
    for (int i = 0; i < kThreads; ++i)
        th.emplace_back([&, i] {
            VkDescriptorBufferInfo bi{buf(0x100 + i), 0, 4};
            auto w = ubo_write(&bi);
            for (int k = 0; k < kPushes; ++k) push(cbs[i], VK_PIPELINE_BIND_POINT_GRAPHICS, c.pl, 0, 1, &w);
        });
    for (auto& x : th) x.join();
    for (auto cb : cbs) CHECK(c.end(cb) == VK_SUCCESS);
    CHECK(c.st().sets_allocated == kThreads * kPushes);
    CHECK(c.st().binds.size() == size_t(kThreads * kPushes));
    CHECK(c.st().errors.empty());
}

int main() { return run_all("push"); }
