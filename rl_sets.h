// rl_sets.h: draw-state bookkeeping and shadow descriptor sets.
// Part of reticulayer.cpp's one translation unit, included there only.
#pragma once

// ---------------------------------------------------------------------------------------------
// Draw-state bookkeeping
// ---------------------------------------------------------------------------------------------
// ---------------------------------------------------------------------------------------------
// Shadow sets (all under g_st)
// ---------------------------------------------------------------------------------------------
static VkDescriptorPool NewOwnPool(DeviceData* dd) {
    VkDescriptorPoolSize sizes[11];
    for (int t = 0; t < 11; ++t) sizes[t] = VkDescriptorPoolSize{(VkDescriptorType)t, 1024};
    VkDescriptorPoolCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    ci.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    ci.maxSets = 1024;
    ci.poolSizeCount = 11;
    ci.pPoolSizes = sizes;
    VkDescriptorPool p = VK_NULL_HANDLE;
    if (dd->CreateDescriptorPool(dd->device, &ci, nullptr, &p) != VK_SUCCESS) return VK_NULL_HANDLE;
    dd->ownPools.push_back(p);
    return p;
}

static bool AllocShadow(DeviceData* dd, uint64_t layout, Shadow& sh) {
    VkDescriptorSetLayout l = (VkDescriptorSetLayout)layout;
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &l;
    for (size_t i = dd->ownPools.size(); i-- > 0;) {  // newest pool first
        ai.descriptorPool = dd->ownPools[i];
        if (dd->AllocateDescriptorSets(dd->device, &ai, &sh.ds) == VK_SUCCESS) {
            sh.pool = ai.descriptorPool;
            return true;
        }
    }
    ai.descriptorPool = NewOwnPool(dd);
    if (ai.descriptorPool && dd->AllocateDescriptorSets(dd->device, &ai, &sh.ds) == VK_SUCCESS) {
        sh.pool = ai.descriptorPool;
        return true;
    }
    sh.ds = VK_NULL_HANDLE;
    return false;
}

static void DropShadows(DeviceData* dd, SetInfo& si) {
    for (auto& kv : si.shadows)
        if (kv.second.ds && dd) dd->FreeDescriptorSets(dd->device, kv.second.pool, 1, &kv.second.ds);
    si.shadows.clear();
}

// fills shadow `key` of the set: a copy of every binding of the game's set, then the given writes
static VkDescriptorSet FillShadow(DeviceData* dd, uint64_t setHandle, SetInfo& si, uint32_t key, const LayoutInfo& li,
                                  std::vector<VkWriteDescriptorSet>& writes, std::vector<VkDescriptorImageInfo>& infos) {
    Shadow& sh = si.shadows[key];
    if (sh.ds) {  // stale: a recorded or running draw may still read it, so a fresh set; the old one goes 120 frames later
        g_shadowGrave.emplace_back(g_frames + kGraveFrames, sh);
        sh.ds = VK_NULL_HANDLE;
        ++g_shadowRefills;
    }
    if (!AllocShadow(dd, si.layout, sh)) {
        si.shadows.erase(key);
        ++g_shadowFails;
        return VK_NULL_HANDLE;
    }
    ++g_shadowAllocs;
    // Two calls: within one vkUpdateDescriptorSets the writes are applied before the copies.
    VkDescriptorSet orig = (VkDescriptorSet)setHandle;
    std::vector<VkCopyDescriptorSet> copies;
    for (auto& x : li.bindings) {
        if (!x.count) continue;
        VkCopyDescriptorSet c{VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET};
        c.srcSet = orig;
        c.srcBinding = x.binding;
        c.dstSet = sh.ds;
        c.dstBinding = x.binding;
        c.descriptorCount = x.count;
        copies.push_back(c);
    }
    if (!copies.empty()) dd->UpdateDescriptorSets(dd->device, 0, nullptr, (uint32_t)copies.size(), copies.data());
    for (size_t i = 0; i < writes.size(); ++i) {
        writes[i].dstSet = sh.ds;
        writes[i].pImageInfo = &infos[i];
    }
    dd->UpdateDescriptorSets(dd->device, (uint32_t)writes.size(), writes.data(), 0, nullptr);
    sh.stale = false;
    return sh.ds;
}
