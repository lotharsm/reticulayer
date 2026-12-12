// rl_spcache.h: sprite_cache=.
// Part of reticulayer.cpp's one translation unit, included there only.
#pragma once

// ---- sprite_cache= (see g_spCache) ----
static VkFormat SpColFmt() { return VK_FORMAT_R16G16B16A16_UNORM; }

// the bake's sampler, set layout, pipeline layout, render pass, quad and pipeline (the game's vertex stage, the bake module)
static std::string SpMakeBake(DeviceData* dd, const VkGraphicsPipelineCreateInfo& ci, VkShaderModule bake) {
    const VkPipelineShaderStageCreateInfo* vs = nullptr;
    for (uint32_t s = 0; s < ci.stageCount; ++s)
        if (ci.pStages[s].stage == VK_SHADER_STAGE_VERTEX_BIT) vs = &ci.pStages[s];
    if (!vs) return "NOT made (no vertex stage)";
    std::lock_guard<std::mutex> l(g_st);
    if (!NearestSampler(dd, &g_spSampler)) return "NOT made (sampler)";
    VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = 1;
    lci.pBindings = &b;
    if (dd->CreateDescriptorSetLayout(dd->device, &lci, nullptr, &g_spBakeDsl) != VK_SUCCESS) return g_spBakeDsl = VK_NULL_HANDLE, "NOT made (set layout)";
    VkDescriptorSetLayout two[2] = {g_spBakeDsl, g_spBakeDsl};
    VkPushConstantRange pcr{VK_SHADER_STAGE_VERTEX_BIT, 0, 64};
    VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plci.setLayoutCount = 2;
    plci.pSetLayouts = two;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &pcr;
    if (dd->CreatePipelineLayout(dd->device, &plci, nullptr, &g_spBakeLayout) != VK_SUCCESS) return g_spBakeLayout = VK_NULL_HANDLE, "NOT made (pipeline layout)";
    VkAttachmentDescription at[2] = {};
    for (int k = 0; k < 2; ++k) {
        at[k].format = k ? VK_FORMAT_R8G8_UNORM : SpColFmt();
        at[k].samples = VK_SAMPLE_COUNT_1_BIT;
        at[k].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        at[k].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        at[k].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        at[k].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        at[k].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        at[k].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    VkAttachmentReference refs[2] = {{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, {1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 2;
    sub.pColorAttachments = refs;
    VkSubpassDependency deps[2] = {
        {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0},
        {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, 0}};
    VkRenderPassCreateInfo rci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rci.attachmentCount = 2;
    rci.pAttachments = at;
    rci.subpassCount = 1;
    rci.pSubpasses = &sub;
    rci.dependencyCount = 2;
    rci.pDependencies = deps;
    if (dd->CreateRenderPass(dd->device, &rci, nullptr, &g_spRp) != VK_SUCCESS) return g_spRp = VK_NULL_HANDLE, "NOT made (render pass)";
    // the quad: the #30 vertex input (position, colour, uv, depth range), corners (0, 0)..(1, 1) in the game's order; the
    // push matrix takes it to the whole copy (clip = 2 p - 1), uv = p
    struct V {
        float pos[3], col[4], uv[2], zr[2];
    };
    const float c[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const int order[6] = {0, 1, 2, 2, 3, 0};
    V q[6];
    for (int k = 0; k < 6; ++k) {
        const float* p = c[order[k]];
        q[k] = V{{p[0], p[1], 0}, {1, 1, 1, 1}, {p[0], p[1]}, {0, 0}};
    }
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = sizeof q;
    bci.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    if (dd->CreateBuffer(dd->device, &bci, nullptr, &g_spVb) != VK_SUCCESS) return g_spVb = VK_NULL_HANDLE, "NOT made (vertex buffer)";
    VkMemoryRequirements mr{};
    dd->GetBufferMemoryRequirements(dd->device, g_spVb, &mr);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = mr.size;
    const int mt = MemType(dd, mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (mt < 0) return "NOT made (no host-visible memory)";
    ai.memoryTypeIndex = (uint32_t)mt;
    void* ptr = nullptr;
    if (dd->AllocateMemory(dd->device, &ai, nullptr, &g_spVbMem) != VK_SUCCESS) return g_spVbMem = VK_NULL_HANDLE, "NOT made (vertex memory)";
    if (dd->BindBufferMemory(dd->device, g_spVb, g_spVbMem, 0) != VK_SUCCESS || dd->MapMemory(dd->device, g_spVbMem, 0, VK_WHOLE_SIZE, 0, &ptr) != VK_SUCCESS || !ptr)
        return "NOT made (vertex memory bind / map)";
    memcpy(ptr, q, sizeof q);
    dd->UnmapMemory(dd->device, g_spVbMem);
    VkPipelineShaderStageCreateInfo st[2] = {*vs, {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
    st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    st[1].module = bake;
    st[1].pName = "main";
    VkVertexInputBindingDescription vib{0, sizeof(V), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription via[4] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 12},
                                                {2, 0, VK_FORMAT_R32G32_SFLOAT, 28}, {3, 0, VK_FORMAT_R32G32_SFLOAT, 36}};
    VkPipelineVertexInputStateCreateInfo vis{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vis.vertexBindingDescriptionCount = 1;
    vis.pVertexBindingDescriptions = &vib;
    vis.vertexAttributeDescriptionCount = 4;
    vis.pVertexAttributeDescriptions = via;
    VkPipelineInputAssemblyStateCreateInfo ias{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ias.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vps{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vps.viewportCount = vps.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState cba[2] = {};
    cba[0].colorWriteMask = cba[1].colorWriteMask = 0xf;
    VkPipelineColorBlendStateCreateInfo cbs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cbs.attachmentCount = 2;
    cbs.pAttachments = cba;
    VkDynamicState dyns[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dys{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dys.dynamicStateCount = 2;
    dys.pDynamicStates = dyns;
    VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gp.stageCount = 2;
    gp.pStages = st;
    gp.pVertexInputState = &vis;
    gp.pInputAssemblyState = &ias;
    gp.pViewportState = &vps;
    gp.pRasterizationState = &rs;
    gp.pMultisampleState = &ms;
    gp.pColorBlendState = &cbs;
    gp.pDynamicState = &dys;
    gp.layout = g_spBakeLayout;
    gp.renderPass = g_spRp;
    gp.basePipelineIndex = -1;
    if (dd->CreateGraphicsPipelines(dd->device, VK_NULL_HANDLE, 1, &gp, nullptr, &g_spBakePipe) != VK_SUCCESS || !g_spBakePipe)
        return g_spBakePipe = VK_NULL_HANDLE, "FAILED";
    return "made (colour RGBA16, aux RG8)";
}

static void SpFree(DeviceData* dd, SpCopy& c) {
    for (int k = 0; k < 2; ++k) {
        if (c.bakeDs[k] && c.bakePool[k]) dd->FreeDescriptorSets(dd->device, c.bakePool[k], 1, &c.bakeDs[k]);
        if (c.rdDs[k] && c.rdPool[k]) dd->FreeDescriptorSets(dd->device, c.rdPool[k], 1, &c.rdDs[k]);
    }
    if (c.fb) dd->DestroyFramebuffer(dd->device, c.fb, nullptr);
    for (int k = 0; k < 2; ++k) {
        if (c.src[k]) dd->DestroyImageView(dd->device, c.src[k], nullptr);
        if (c.view[k]) dd->DestroyImageView(dd->device, c.view[k], nullptr);
        if (c.img[k]) dd->DestroyImage(dd->device, c.img[k], nullptr);
        if (c.mem[k]) dd->FreeMemory(dd->device, c.mem[k], nullptr);
    }
    c = SpCopy{};
}

// a copy goes; recorded or running work may still read it, so it is destroyed 120 frames later (under g_st)
static void SpBury(std::map<SpKey, SpCopy>::iterator it) {
    g_spBytes -= std::min(g_spBytes, it->second.bytes);
    g_spGrave.emplace_back(g_frames + kGraveFrames, it->second);
    g_spCopies.erase(it);
    ++g_spDropped;
}

// an upload into image `img` (or its destruction): its copies go, and nothing waits to be made from it (under g_st)
static void SpTouch(uint64_t img, bool upload) {
    for (auto it = g_spCopies.begin(); it != g_spCopies.end();) {
        auto nx = std::next(it);
        if (it->second.col == img || it->second.dep == img) SpBury(it);
        it = nx;
    }
    for (size_t i = 0; i < g_spWant.size();) {
        const SpKey& k = g_spWant[i].key;
        if (std::get<0>(k) == img || std::get<1>(k) == img) {
            g_spWanted.erase(k);
            g_spWant.erase(g_spWant.begin() + i);
        } else {
            ++i;
        }
    }
    for (auto it = g_spFailed.begin(); it != g_spFailed.end();)
        it = std::get<0>(*it) == img || std::get<1>(*it) == img ? g_spFailed.erase(it) : std::next(it);
    if (upload) {
        auto& u = g_spUp[img];
        u.first = g_frames;
        ++u.second;
    } else {
        g_spUp.erase(img);
    }
}

// makes the copy `key` and records its bake into `cb` (outside any render pass); "" = made (under g_st)
static std::string SpMake(DeviceData* dd, VkCommandBuffer cb, const SpKey& key) {
    auto ci = g_images.find(std::get<0>(key)), di = g_images.find(std::get<1>(key));
    if (ci == g_images.end() || di == g_images.end()) return "a texture is gone";
    const ImageInfo &cii = ci->second, &dii = di->second;
    if (cii.samples != VK_SAMPLE_COUNT_1_BIT || dii.samples != VK_SAMPLE_COUNT_1_BIT) return "multisampled texture";
    if (dii.fmt != VK_FORMAT_R8_UNORM) return "depth texture not R8_UNORM";
    SpCopy c;
    c.col = std::get<0>(key), c.dep = std::get<1>(key), c.k = std::get<2>(key);
    c.w = cii.w * c.k, c.h = cii.h * c.k;
    const char* why = nullptr;
    for (int k = 0; k < 2 && !why; ++k) {
        const VkImageCreateInfo ici = Image2D(k ? VK_FORMAT_R8G8_UNORM : SpColFmt(), c.w, c.h,
                                              VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        VkDeviceSize bytes = 0;
        why = MakeImage(dd, ici, &c.img[k], &c.mem[k], &c.view[k], VK_IMAGE_ASPECT_COLOR_BIT, &bytes);
        c.bytes += bytes;
        if (why) break;
        VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};  // our view of the game's texture k (the bake reads it)
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vci.image = (VkImage)(k ? c.dep : c.col);
        vci.format = k ? dii.fmt : cii.fmt;
        if (dd->CreateImageView(dd->device, &vci, nullptr, &c.src[k]) != VK_SUCCESS) {
            c.src[k] = VK_NULL_HANDLE, why = "texture view creation failed";
            break;
        }
    }
    if (!why) {
        VkFramebufferCreateInfo fci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fci.renderPass = g_spRp;
        fci.attachmentCount = 2;
        fci.pAttachments = c.view;
        fci.width = c.w;
        fci.height = c.h;
        fci.layers = 1;
        if (dd->CreateFramebuffer(dd->device, &fci, nullptr, &c.fb) != VK_SUCCESS) c.fb = VK_NULL_HANDLE, why = "framebuffer failed";
    }
    for (int k = 0; k < 2 && !why; ++k) {
        Shadow sh;
        if (!AllocShadow(dd, (uint64_t)g_spBakeDsl, sh)) {
            why = "no descriptor set";
            break;
        }
        c.bakeDs[k] = sh.ds, c.bakePool[k] = sh.pool;
        VkDescriptorImageInfo di{g_spSampler, c.src[k], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = sh.ds;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = &di;
        dd->UpdateDescriptorSets(dd->device, 1, &w, 0, nullptr);
    }
    if (why) {
        SpFree(dd, c);
        return why;
    }
    VkClearValue cv[2] = {};
    VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rb.renderPass = g_spRp;
    rb.framebuffer = c.fb;
    rb.renderArea = {{0, 0}, {c.w, c.h}};
    rb.clearValueCount = 2;
    rb.pClearValues = cv;
    dd->CmdBeginRenderPass(cb, &rb, VK_SUBPASS_CONTENTS_INLINE);
    dd->CmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_spBakePipe);
    dd->CmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_spBakeLayout, 0, 2, c.bakeDs, 0, nullptr);
    const VkDeviceSize off = 0;
    dd->CmdBindVertexBuffers(cb, 0, 1, &g_spVb, &off);
    const float m[16] = {2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1, 0, -1, -1, 0, 1};
    dd->CmdPushConstants(cb, g_spBakeLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, 64, m);
    const VkViewport vp{0, 0, (float)c.w, (float)c.h, 0, 1};
    const VkRect2D sc{{0, 0}, {c.w, c.h}};
    dd->CmdSetViewport(cb, 0, 1, &vp);
    dd->CmdSetScissor(cb, 0, 1, &sc);
    dd->CmdDraw(cb, 6, 1, 0, 0);
    dd->CmdEndRenderPass(cb);
    c.bakeCb = cb;
    c.madeFrame = c.lastUse = g_frames;
    g_spBytes += c.bytes;
    g_spCopies[key] = c;
    return "";
}

// the read's descriptor sets of copy `c`: the game's sets 0 and 1 of this draw, copied, binding 0 the copy (nearest)
static bool SpReadSets(DeviceData* dd, SpCopy& c, const CbState& s) {
    if (c.rdDs[0] && c.rdDs[1]) return true;
    if (c.rdFailed) return false;
    for (uint32_t si = 0; si < 2; ++si) {
        auto sit = g_sets.find(s.sets[si]);
        auto lit = sit == g_sets.end() ? g_layoutInfo.end() : g_layoutInfo.find(sit->second.layout);
        bool ok = lit != g_layoutInfo.end() && !lit->second.flags;
        const LayoutBinding* b0 = nullptr;
        if (ok)
            for (auto& x : lit->second.bindings)
                if (x.binding == 0) b0 = &x;
        ok = ok && b0 && b0->type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER && b0->count >= 1;
        if (ok && b0->immutable) {  // a fixed sampler there must be nearest already
            ok = false;
            auto im = g_layoutImmutable.find(sit->second.layout);
            if (im != g_layoutImmutable.end()) {
                auto ib = im->second.find(0);
                auto sm = ib != im->second.end() ? g_samplers.find(ib->second) : g_samplers.end();
                ok = sm != g_samplers.end() && sm->second.mag == VK_FILTER_NEAREST && sm->second.min == VK_FILTER_NEAREST;
            }
        }
        Shadow sh;
        if (ok) ok = AllocShadow(dd, sit->second.layout, sh);
        if (!ok) {
            c.rdFailed = true;
            for (uint32_t k = 0; k < 2; ++k)
                if (c.rdDs[k]) dd->FreeDescriptorSets(dd->device, c.rdPool[k], 1, &c.rdDs[k]), c.rdDs[k] = VK_NULL_HANDLE;
            return false;
        }
        std::vector<VkCopyDescriptorSet> copies;
        for (auto& x : lit->second.bindings) {
            if (!x.count) continue;
            VkCopyDescriptorSet cp{VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET};
            cp.srcSet = (VkDescriptorSet)s.sets[si];
            cp.srcBinding = x.binding;
            cp.dstSet = sh.ds;
            cp.dstBinding = x.binding;
            cp.descriptorCount = x.count;
            copies.push_back(cp);
        }
        if (!copies.empty()) dd->UpdateDescriptorSets(dd->device, 0, nullptr, (uint32_t)copies.size(), copies.data());
        VkDescriptorImageInfo di{g_spSampler, c.view[si], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = sh.ds;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = &di;
        dd->UpdateDescriptorSets(dd->device, 1, &w, 0, nullptr);
        c.rdDs[si] = sh.ds, c.rdPool[si] = sh.pool;
    }
    return true;
}

// the image set `si` of the draw reads at binding 0 (0 = none)
static uint64_t SpSetImage(const CbState& s, uint32_t si) {
    auto sit = s.sets[si] ? g_sets.find(s.sets[si]) : g_sets.end();
    if (sit == g_sets.end()) return 0;
    auto b = sit->second.b.find(0);
    if (b == sit->second.b.end()) return 0;
    auto v = g_views.find(b->second.view);
    return v == g_views.end() ? 0 : v->second;
}

// command buffers submitted: draws that asked for copies may have them made; copies baked in them may be read anywhere
static void SpSubmitted(const VkCommandBuffer* cbs, uint32_t n) {
    if (!g_spCache || !cbs) return;
    std::lock_guard<std::mutex> l(g_st);
    for (auto& w : g_spWant)
        for (uint32_t i = 0; i < n && !w.ready; ++i) w.ready = cbs[i] == w.cb;
    for (auto& kv : g_spCopies)
        for (uint32_t i = 0; i < n && !kv.second.submitted; ++i) kv.second.submitted = cbs[i] == kv.second.bakeCb;
}

// the start of a primary command buffer: the copies asked for since are made (under 24 M pixels per command buffer)
static void SpOnBegin(DeviceData* dd, VkCommandBuffer cb, std::vector<std::string>& lines) {
    std::lock_guard<std::mutex> l(g_st);
    const double t0 = SpNowMs();
    struct Acc {
        double t0;
        ~Acc() { g_spCpuBegin += SpNowMs() - t0; }
    } acc{t0};
    // a bake recorded in this command buffer that was never submitted is lost (the buffer is recorded again)
    for (auto it = g_spCopies.begin(); it != g_spCopies.end();) {
        auto nx = std::next(it);
        if (!it->second.submitted && it->second.bakeCb == cb) SpBury(it);
        it = nx;
    }
    if (!g_spBakePipe) return;
    uint64_t budget = 24u << 20;
    for (size_t i = 0; i < g_spWant.size();) {
        if (!g_spWant[i].ready) {
            ++i;
            continue;
        }
        const SpKey key = g_spWant[i].key;
        auto ci = g_images.find(std::get<0>(key));
        const uint64_t px = ci == g_images.end() ? 0 : (uint64_t)ci->second.w * ci->second.h * std::get<2>(key) * std::get<2>(key);
        if (px > budget) break;
        budget -= px;
        g_spWant.erase(g_spWant.begin() + i);
        g_spWanted.erase(key);
        if (g_spCopies.count(key)) continue;
        const std::string why = SpMake(dd, cb, key);
        if (why.empty()) {
            ++g_spMade, ++g_spMadeTotal, g_spMadePix += px;
        } else {
            g_spFailed.insert(key);
            if (g_spFailLogged++ < 20) {
                char b[200];
                snprintf(b, sizeof b, "sprite cache: copy of I%d at %ux NOT made (%s)", ci == g_images.end() ? -1 : ci->second.id,
                         std::get<2>(key), why.c_str());
                lines.push_back(b);
            }
        }
    }
}

// each present: graves, late submits, eviction (not drawn for 600 frames; above 512 MB the least recently drawn), the report
static void SpPresent(DeviceData* dd, uint64_t frame) {
    std::lock_guard<std::mutex> l(g_st);
    const double tp0 = SpNowMs();
    Reap(g_spGrave, frame, [&](SpCopy& c) { SpFree(dd, c); });
    for (auto& w : g_spWant)  // a submit not seen (another submit path): made 3 frames on
        if (!w.ready && frame >= w.frame + 3) w.ready = true;
    for (auto it = g_spCopies.begin(); it != g_spCopies.end();) {  // a bake not submitted 3 frames on: lost
        auto nx = std::next(it);
        if (!it->second.submitted && frame >= it->second.madeFrame + 3) SpBury(it);
        it = nx;
    }
    if (frame % 60 == 0) {
        for (auto it = g_spCopies.begin(); it != g_spCopies.end();) {
            auto nx = std::next(it);
            if (it->second.lastUse + 600 < frame) SpBury(it);
            it = nx;
        }
        while (g_spBytes > (512ull << 20) && !g_spCopies.empty()) {
            auto old = g_spCopies.begin();
            for (auto it = g_spCopies.begin(); it != g_spCopies.end(); ++it)
                if (it->second.lastUse < old->second.lastUse) old = it;
            SpBury(old);
        }
    }
    static ULONGLONG t0 = 0;
    static uint64_t f0 = 0;
    const ULONGLONG now = GetTickCount64();
    if (!t0) t0 = now, f0 = frame;
    g_spCpuPresent += SpNowMs() - tp0;
    if (now - t0 < 10000) return;
    const double fr = frame > f0 ? (double)(frame - f0) : 1;
    std::string why;
    for (int k = 0; k < kSpN; ++k)
        if (g_spSkip[k]) {
            char b[64];
            snprintf(b, sizeof b, "%s%s %.1f", why.empty() ? "" : ", ", kSpWhy[k], g_spSkip[k] / fr);
            why += b;
        }
    char b[600];
    snprintf(b, sizeof b, "sprite cache: over %.0f s, %.0f frames: #26 draws %.1f/frame, %.1f read from copies (%.0f %%); the twin's (per frame): %s; "
             "copies %zu (%.0f MB), made %llu (%.1f M pixels), dropped %llu",
             (now - t0) / 1000.0, fr, g_spDrawsN / fr, g_spReads / fr, g_spDrawsN ? 100.0 * g_spReads / g_spDrawsN : 0.0,
             why.empty() ? "none" : why.c_str(), g_spCopies.size(), g_spBytes / 1048576.0, (unsigned long long)g_spMade,
             g_spMadePix / 1e6, (unsigned long long)g_spDropped);
    g_deferLog.push_back(b);
    snprintf(b, sizeof b, "sprite cache: CPU per frame: draw hook %.3f ms (of that reading vertex memory %.3f), command buffer starts %.3f, presents %.3f, transfers %.3f",
             g_spCpuDraw / fr, g_spCpuRead / fr, g_spCpuBegin / fr, g_spCpuPresent / fr, g_spCpuTouch / fr);
    g_deferLog.push_back(b);
    snprintf(b, sizeof b, "sprite cache: vertex reads per frame: streaming %.1f, memcpy %.1f", g_spReadVN[0] / fr, g_spReadVN[1] / fr);
    g_deferLog.push_back(b);
    snprintf(b, sizeof b, "sprite cache: draws in phase per frame by their offset (copy texels): exactly 0 %.1f, below 1e-6 %.1f, "
             "below 1e-5 %.1f, up to %g %.1f", g_spOffN[0] / fr, g_spOffN[1] / fr, g_spOffN[2] / fr, kSpGate, g_spOffN[3] / fr);
    g_deferLog.push_back(b);
    for (auto& x : g_spOffN) x = 0;
    g_spReadVN[0] = g_spReadVN[1] = 0;
    g_spCpuDraw = g_spCpuRead = g_spCpuBegin = g_spCpuPresent = g_spCpuTouch = 0;
    t0 = now, f0 = frame;
    g_spDrawsN = g_spReads = g_spMade = g_spMadePix = g_spDropped = 0;
    for (auto& x : g_spSkip) x = 0;
}

// sprite_cache=: the game's vertex memory is uncached for the CPU, where memcpy took 33 us per #26 draw (2.9 ms per
// frame at the closest zoom) and 16-byte streaming loads (SSE4.1) 1.3 us: those, over the 16-byte blocks the range
// touches (within the mapping: its start is 16-byte aligned and blocks do not cross pages)
static bool SpSse41() {
    static int has = -1;
    if (has < 0) {
        int r[4];
        __cpuid(r, 1);
        has = (r[2] & (1 << 19)) != 0;
    }
    return has != 0;
}

static bool SpStreamCopy(uint8_t* dst, const uint8_t* src, size_t n) {
    if (!SpSse41()) return false;
    const uintptr_t a = (uintptr_t)src & ~(uintptr_t)15, e = ((uintptr_t)src + n + 15) & ~(uintptr_t)15;
    __declspec(align(16)) uint8_t tmp[96 * 64 + 32];
    if (e - a > sizeof tmp) return false;
    __try {
        for (uintptr_t p = a; p < e; p += 16) _mm_store_si128((__m128i*)(tmp + (p - a)), _mm_stream_load_si128((__m128i*)p));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    memcpy(dst, tmp + ((uintptr_t)src - a), n);
    return true;
}

// sprite_cache=: the whole scale k at which every quad of this draw (6 vertices each, at most 16) shows its texture,
// unflipped and axis-aligned, with its pixel centres on the centres of a k-times copy (phase 0, within 1/500 of a copy
// texel) and its corners inside the texture; 0 = none of that (*why: the first rule broken). Each quad's map from its
// first three vertices, checked against all six.
static uint32_t SpDrawScale(const CbState& s, const PipeInfo& pi, uint32_t first, uint32_t count, int* why) {
    *why = kSpShape;
    if (count < 6 || count % 6 || count > 96) return 0;
    int posA, uvA, posN;
    FindPosUv(pi, &posA, &uvA, &posN);
    if (posA < 0 || uvA < 0 || !s.vb || !pi.vStride || pi.vStride > 64) return 0;
    if (pi.vaOff[posA] + posN * 4 > pi.vStride || pi.vaOff[uvA] + 8 > pi.vStride) return 0;
    auto bi = g_bufMem.find(s.vb);
    if (bi == g_bufMem.end()) return 0;
    auto mi = g_memMap.find(bi->second.mem);
    if (mi == g_memMap.end()) return 0;
    const uint64_t at = bi->second.off + s.vbOff + (uint64_t)first * pi.vStride, need = (uint64_t)count * pi.vStride;
    if (at < mi->second.off || (mi->second.size != VK_WHOLE_SIZE && at + need > mi->second.off + mi->second.size)) return 0;
    uint8_t v[96 * 64];
    if (need > sizeof v) return 0;
    const uint8_t* src = mi->second.ptr + (at - mi->second.off);
    const bool stream = ((uintptr_t)src & ~(uintptr_t)15) >= (uintptr_t)mi->second.ptr && SpSse41();
    const double tr = SpNowMs();
    const bool got = stream ? SpStreamCopy(v, src, (size_t)need) : SafeCopy(v, src, (size_t)need);
    g_spCpuRead += SpNowMs() - tr, ++g_spReadVN[stream ? 0 : 1];
    if (!got) return 0;
    const VkViewport vp = s.vpSet ? s.vp : pi.vp;
    uint32_t k0 = 0;
    double offMax = 0;
    for (uint32_t q = 0; q < count / 6; ++q) {
        double X[6], Y[6], U[6], V[6];
        for (uint32_t i = 0; i < 6; ++i) {
            float p[3], t[2];
            double x, y;
            if (!PosUv(v + (q * 6 + i) * pi.vStride, pi, posA, posN, uvA, p, t) || !ToPixels(s, vp, p, &x, &y)) return 0;
            // snapped like the rasterizer snaps them: the float noise of the position matrix (about 4e-5 pixel) is gone on
            // the GPU and must not count against the phase gate
            const double sp = (double)(1u << std::min(g_spSubPix, 16u));
            X[i] = floor(x * sp + 0.5) / sp;
            Y[i] = floor(y * sp + 0.5) / sp;
            U[i] = (double)t[0] * s.texW;
            V[i] = (double)t[1] * s.texH;
        }
        double au, bu, av, bv;
        if (!AffineUv(X, Y, U, V, &au, &bu, &av, &bv)) return 0;
        for (uint32_t i = 0; i < 6; ++i) {
            const double pu = U[0] + au * (X[i] - X[0]) + bu * (Y[i] - Y[0]), pv = V[0] + av * (X[i] - X[0]) + bv * (Y[i] - Y[0]);
            if (fabs(pu - U[i]) > 1e-3 || fabs(pv - V[i]) > 1e-3) return 0;  // not one affine quad
        }
        if (fabs(bu) > 1e-6 || fabs(av) > 1e-6) return 0;  // rotated or sheared
        if (au <= 0 || bv <= 0) return *why = kSpFlip, 0;
        const double kx = 1 / au, ky = 1 / bv;
        const long k = lround(kx);
        if (k < 2 || k > 8 || fabs(kx - k) > 1e-3 || fabs(ky - k) > 1e-3 || (k0 && (uint32_t)k != k0)) return *why = kSpScale, 0;
        k0 = (uint32_t)k;
        // phase 0: the copy texel coordinate at the pixel centre next to each corner is a texel centre, within kSpGate
        // (measured there, not at the screen's origin: the float uv's rounding, carried across thousands of pixels,
        // would be larger than the gate)
        for (uint32_t i = 0; i < 6; ++i) {
            const double fx = (U[i] + au * (floor(X[i]) + 0.5 - X[i])) * k - 0.5, fy = (V[i] + bv * (floor(Y[i]) + 0.5 - Y[i])) * k - 0.5;
            const double e = std::max(fabs(fx - floor(fx + 0.5)), fabs(fy - floor(fy + 0.5)));
            if (e > kSpGate) return *why = kSpPhase, 0;
            offMax = std::max(offMax, e);
        }
        for (uint32_t i = 0; i < 6; ++i)
            if (U[i] < -1e-3 || V[i] < -1e-3 || U[i] > s.texW + 1e-3 || V[i] > s.texH + 1e-3) return *why = kSpRange, 0;
    }
    ++g_spOffN[offMax == 0 ? 0 : offMax < 1e-6 ? 1 : offMax < 1e-5 ? 2 : 3];
    *why = -1;
    return k0;
}
