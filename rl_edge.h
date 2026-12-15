// rl_edge.h: edge_aa=, edge_depth=, edge_crease= and their passes on the world copy.
// Part of reticulayer.cpp's one translation unit, included there only.
#pragma once

// the depth attachment of a framebuffer (0 = none)
static uint64_t FbDepth(uint64_t fb) {
    auto it = g_fbs.find(fb);
    if (it == g_fbs.end()) return 0;
    for (uint64_t im : it->second.imgs) {
        auto ii = g_images.find(im);
        if (ii != g_images.end() && (AspectOf(ii->second.fmt) & VK_IMAGE_ASPECT_DEPTH_BIT)) return im;
    }
    return 0;
}
static int MemType(DeviceData* dd, uint32_t bits, VkMemoryPropertyFlags want);
static void EdFree(DeviceData* dd, EdCopy& c) {
    if (c.ds && c.pool) dd->FreeDescriptorSets(dd->device, c.pool, 1, &c.ds);
    if (c.fds && c.fpool) dd->FreeDescriptorSets(dd->device, c.fpool, 1, &c.fds);
    if (c.pds && c.ppool) dd->FreeDescriptorSets(dd->device, c.ppool, 1, &c.pds);
    if (c.mds && c.mpool) dd->FreeDescriptorSets(dd->device, c.mpool, 1, &c.mds);
    if (c.mview) dd->DestroyImageView(dd->device, c.mview, nullptr);
    if (c.mimg) dd->DestroyImage(dd->device, c.mimg, nullptr);
    if (c.mmem) dd->FreeMemory(dd->device, c.mmem, nullptr);
    if (c.pview) dd->DestroyImageView(dd->device, c.pview, nullptr);
    if (c.cview) dd->DestroyImageView(dd->device, c.cview, nullptr);
    if (c.pimg) dd->DestroyImage(dd->device, c.pimg, nullptr);
    if (c.pmem) dd->FreeMemory(dd->device, c.pmem, nullptr);
    if (c.fview) dd->DestroyImageView(dd->device, c.fview, nullptr);
    if (c.fimg) dd->DestroyImage(dd->device, c.fimg, nullptr);
    if (c.fmem) dd->FreeMemory(dd->device, c.fmem, nullptr);
    if (c.view) dd->DestroyImageView(dd->device, c.view, nullptr);
    if (c.img) dd->DestroyImage(dd->device, c.img, nullptr);
    if (c.mem) dd->FreeMemory(dd->device, c.mem, nullptr);
    c = EdCopy{};
}
// edge_depth=: the Rule's depth-edge and crease fields from the settings: the depth twin and the mask pass
// (crease_mask=) take them from here, so both work with the same constants
static spvpatch::Rule EdRule(spvpatch::Rule r) {
    r.edgeDepth = true;
    r.edStrength = g_edgeDepth;
    r.edT = kEdShape[0];
    r.edC0 = kEdShape[1];
    r.edC1 = kEdShape[2];
    r.edAlong = (int)(kEdShape[3] + 0.5f);
    r.edgeCrease = g_edgeCrease > 0;
    r.ecStrength = g_edgeCrease > 0 ? g_edgeCrease : 1.0f;
    r.ecAng = g_ecAng;
    return r;
}
// edge_depth=: one of the depth copy's compute passes (flags, products, mask): its set layout (binding 0 a sampled
// image, binding 1 a storage image), pipeline layout and pipeline, from the SPIR-V `code`. Returns nullptr, or the
// failure reason with the set layout and pipeline layout destroyed and all three handles null (under g_st).
static const char* MakeComputePass(DeviceData* dd, const std::vector<uint32_t>& code, VkDescriptorSetLayout* dsl,
                                   VkPipelineLayout* pl, VkPipeline* pipe) {
    const char* why = nullptr;
    VkDescriptorSetLayoutBinding b[2] = {{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
                                         {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
    VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = 2;
    lci.pBindings = b;
    if (!dd->CreateComputePipelines || !dd->CmdDispatch) why = "no compute functions";
    else if (dd->CreateDescriptorSetLayout(dd->device, &lci, nullptr, dsl) != VK_SUCCESS) *dsl = VK_NULL_HANDLE, why = "set layout failed";
    if (!why) {
        VkPipelineLayoutCreateInfo pci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pci.setLayoutCount = 1;
        pci.pSetLayouts = dsl;
        if (dd->CreatePipelineLayout(dd->device, &pci, nullptr, pl) != VK_SUCCESS) *pl = VK_NULL_HANDLE, why = "pipeline layout failed";
    }
    VkShaderModule m = VK_NULL_HANDLE;
    if (!why) {
        VkShaderModuleCreateInfo mci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        mci.codeSize = code.size() * 4;
        mci.pCode = code.data();
        if (dd->CreateShaderModule(dd->device, &mci, nullptr, &m) != VK_SUCCESS) m = VK_NULL_HANDLE, why = "module failed";
    }
    if (!why) {
        VkComputePipelineCreateInfo cci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        cci.stage = VkPipelineShaderStageCreateInfo{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        cci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        cci.stage.module = m;
        cci.stage.pName = "main";
        cci.layout = *pl;
        cci.basePipelineIndex = -1;
        if (dd->CreateComputePipelines(dd->device, VK_NULL_HANDLE, 1, &cci, nullptr, pipe) != VK_SUCCESS || !*pipe)
            *pipe = VK_NULL_HANDLE, why = "pipeline failed";
    }
    if (m) dd->DestroyShaderModule(dd->device, m, nullptr);
    if (why) {
        if (*pl) dd->DestroyPipelineLayout(dd->device, *pl, nullptr);
        if (*dsl) dd->DestroyDescriptorSetLayout(dd->device, *dsl, nullptr);
        *pl = VK_NULL_HANDLE, *dsl = VK_NULL_HANDLE;
    }
    return why;
}
// edge_depth=: first the compute passes' layouts and pipelines (crease_flags=: flag pass, edge_aa_prepass=: products
// pass, crease_mask=: mask pass; a pass that cannot be made turns its key off for good), then the depth set's layout
// (0 depth copy, 1 flags, 2 products, 3 mask, each only when used) (under g_st)
static void EdInit(DeviceData* dd) {
    if (g_edDsl) return;
    if (g_creaseFlags && !g_fgPipe) {
        const spvpatch::Rule dr;
        const char* why = MakeComputePass(dd, spvpatch::DepthFlagsModule(kEdShape[0], dr.ecT, dr.ecQ, g_passTiles),
                                          &g_fgDsl, &g_fgLayout, &g_fgPipe);
        if (why) g_creaseFlags = false;
        g_deferLog.push_back(std::string("crease flags: flag pass ") + (why ? std::string("NOT made (") + why + "), the world copy works the flags out itself" : g_passTiles ? "made (group tiles)" : "made"));
    }
    if (g_eaPrepass && !g_ppPipe) {  // edge_aa_prepass=: the products pass's layouts and pipeline; if not made, the key is off
        const char* why = MakeComputePass(dd, spvpatch::EdgeProductsModule(), &g_ppDsl, &g_ppLayout, &g_ppPipe);
        if (why) g_eaPrepass = false;
        g_deferLog.push_back(std::string("edge AA pre-pass: products pass ") + (why ? std::string("NOT made (") + why + "), the world copy works the products out itself" : "made"));
    }
    if (g_creaseMask && !g_creaseFlags) g_creaseMask = false;  // the mask pass reads the flag image
    if (g_creaseMask && !g_mkPipe) {  // crease_mask=: the mask pass's layouts and pipeline; if not made, the key is off
        const char* why = MakeComputePass(dd, spvpatch::CreaseMaskModule(EdRule(spvpatch::Rule{}), g_passTiles),
                                          &g_mkDsl, &g_mkLayout, &g_mkPipe);
        if (why) g_creaseMask = false;
        g_deferLog.push_back(std::string("crease mask: mask pass ") + (why ? std::string("NOT made (") + why + "), the world copy works the weights out itself" : g_passTiles ? "made (group tiles)" : "made"));
    }
    // the depth set: the depth copy (0), the flags (1), the products (2), the mask (3), each only where it is used
    VkDescriptorSetLayoutBinding b[4];
    uint32_t nb = 0;
    for (uint32_t k = 0; k < 4; ++k)
        if (k == 0 || (k == 1 && g_creaseFlags) || (k == 2 && g_eaPrepass) || (k == 3 && g_creaseMask))
            b[nb++] = {k, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = nb;
    lci.pBindings = b;
    if (dd->CreateDescriptorSetLayout(dd->device, &lci, nullptr, &g_edDsl) != VK_SUCCESS) g_edDsl = VK_NULL_HANDLE;
}

// edge_depth=: our copy of a world depth image, made on first use (under g_st); null if it cannot be made
static EdCopy* EdCopyFor(DeviceData* dd, uint64_t depth) {
    EdCopy& c = g_edCopies[depth];
    if (c.bad) return nullptr;
    if (c.img) return &c;
    auto ii = g_images.find(depth);
    const char* why = nullptr;
    if (ii == g_images.end()) why = "unknown image";
    else if (ii->second.fmt != VK_FORMAT_D32_SFLOAT) why = "not D32_SFLOAT";
    else if (!(ii->second.usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) why = "made without copy-source usage";
    else if (ii->second.samples != VK_SAMPLE_COUNT_1_BIT || ii->second.mips != 1 || ii->second.layers != 1) why = "multisampled or layered";
    if (!why) EdInit(dd);
    if (!why && !g_edSampler) NearestSampler(dd, &g_edSampler);
    if (!why && (!g_edDsl || !g_edSampler)) why = "no descriptor set layout or sampler";
    if (!why) {
        const ImageInfo& info = ii->second;
        VkImageCreateInfo ici = Image2D(VK_FORMAT_D32_SFLOAT, info.w, info.h, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        why = MakeImage(dd, ici, &c.img, &c.mem, &c.view, VK_IMAGE_ASPECT_DEPTH_BIT);
        if (!why && g_creaseFlags) {  // crease_flags=: the flag image, 2 texels larger on every side, rounded up to 8
            c.fw = (info.w + 4 + 7) / 8 * 8, c.fh = (info.h + 4 + 7) / 8 * 8;
            VkImageCreateInfo fci = ici;
            fci.format = VK_FORMAT_R8G8B8A8_UNORM;
            fci.extent = {c.fw, c.fh, 1};
            fci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            static const char* const kWhy[4] = {"flag image creation failed", "no memory for the flags",
                                                "flag memory bind failed", "flag view creation failed"};
            why = MakeImage(dd, fci, &c.fimg, &c.fmem, &c.fview, VK_IMAGE_ASPECT_COLOR_BIT, nullptr, kWhy);
        }
        if (!why && g_eaPrepass) {  // edge_aa_prepass=: the products image, 2 texels larger on every side, rounded up to 8
            c.pw = (info.w + 4 + 7) / 8 * 8, c.ph = (info.h + 4 + 7) / 8 * 8;
            VkImageCreateInfo pci = ici;
            pci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
            pci.extent = {c.pw, c.ph, 1};
            pci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            static const char* const kWhy[4] = {"products image creation failed", "no memory for the products",
                                                "products memory bind failed", "products view creation failed"};
            why = MakeImage(dd, pci, &c.pimg, &c.pmem, &c.pview, VK_IMAGE_ASPECT_COLOR_BIT, nullptr, kWhy);
        }
        if (!why && g_creaseMask) {  // crease_mask=: the mask image, the depth's size rounded up to 8
            c.mw = (info.w + 7) / 8 * 8, c.mh = (info.h + 7) / 8 * 8;
            VkImageCreateInfo mci = ici;
            mci.format = VK_FORMAT_R32G32B32A32_SFLOAT;
            mci.extent = {c.mw, c.mh, 1};
            mci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            static const char* const kWhy[4] = {"mask image creation failed", "no memory for the mask",
                                                "mask memory bind failed", "mask view creation failed"};
            why = MakeImage(dd, mci, &c.mimg, &c.mmem, &c.mview, VK_IMAGE_ASPECT_COLOR_BIT, nullptr, kWhy);
        }
        auto alloc = [&](VkDescriptorSetLayout lay, VkDescriptorSet& ds, VkDescriptorPool& pool) {
            Shadow sh;
            if (!AllocShadow(dd, (uint64_t)lay, sh)) return false;
            ds = sh.ds, pool = sh.pool;
            return true;
        };
        if (!why && !alloc(g_edDsl, c.ds, c.pool)) why = "no descriptor set";
        if (!why && g_creaseFlags && !alloc(g_fgDsl, c.fds, c.fpool)) why = "no descriptor set for the flag pass";
        if (!why && g_eaPrepass && !alloc(g_ppDsl, c.pds, c.ppool)) why = "no descriptor set for the products pass";
        if (!why && g_creaseMask && !alloc(g_mkDsl, c.mds, c.mpool)) why = "no descriptor set for the mask pass";
        if (!why) {
            VkDescriptorImageInfo di{g_edSampler, c.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkDescriptorImageInfo fr{g_edSampler, c.fview, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkDescriptorImageInfo fs{VK_NULL_HANDLE, c.fview, VK_IMAGE_LAYOUT_GENERAL};
            VkWriteDescriptorSet w[4] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET},
                                         {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
            for (auto& x : w) x.descriptorCount = 1, x.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w[0].dstSet = c.ds, w[0].pImageInfo = &di;
            w[1].dstSet = c.ds, w[1].dstBinding = 1, w[1].pImageInfo = &fr;     // the flag image for the world copy (read by the mask pass instead with crease_mask)
            w[2].dstSet = c.fds, w[2].pImageInfo = &di;                         // the flag pass reads the depth
            w[3].dstSet = c.fds, w[3].dstBinding = 1, w[3].pImageInfo = &fs;    // and writes the flags
            w[3].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            dd->UpdateDescriptorSets(dd->device, g_creaseFlags ? 4 : 1, w, 0, nullptr);
            if (g_eaPrepass) {  // the world copy reads the products at binding 2; the products pass writes them (its binding 0,
                // the world image, is written when the image is known: EdRecordCopy)
                VkDescriptorImageInfo pr{g_edSampler, c.pview, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
                VkDescriptorImageInfo ps{VK_NULL_HANDLE, c.pview, VK_IMAGE_LAYOUT_GENERAL};
                VkWriteDescriptorSet pw2[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
                pw2[0].dstSet = c.ds, pw2[0].dstBinding = 2, pw2[0].descriptorCount = 1;
                pw2[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, pw2[0].pImageInfo = &pr;
                pw2[1].dstSet = c.pds, pw2[1].dstBinding = 1, pw2[1].descriptorCount = 1;
                pw2[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, pw2[1].pImageInfo = &ps;
                dd->UpdateDescriptorSets(dd->device, 2, pw2, 0, nullptr);
            }
            if (g_creaseMask) {  // the world copy reads the mask at binding 3; the mask pass reads the flags and writes the mask
                VkDescriptorImageInfo mr2{g_edSampler, c.mview, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
                VkDescriptorImageInfo ms{VK_NULL_HANDLE, c.mview, VK_IMAGE_LAYOUT_GENERAL};
                VkWriteDescriptorSet mw2[3] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET},
                                               {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
                for (auto& x : mw2) x.descriptorCount = 1, x.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                mw2[0].dstSet = c.ds, mw2[0].dstBinding = 3, mw2[0].pImageInfo = &mr2;
                mw2[1].dstSet = c.mds, mw2[1].dstBinding = 0, mw2[1].pImageInfo = &fr;
                mw2[2].dstSet = c.mds, mw2[2].dstBinding = 1, mw2[2].pImageInfo = &ms;
                mw2[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
                dd->UpdateDescriptorSets(dd->device, 3, mw2, 0, nullptr);
            }
            c.w = info.w, c.h = info.h;
        }
    }
    char b[200];
    snprintf(b, sizeof b, "edge depth: copy of the world depth I%d %s", ii != g_images.end() ? ii->second.id : -1,
             why ? why : "made");
    g_deferLog.push_back(b);
    if (why) {
        EdFree(dd, c);
        c.bad = true;
        return nullptr;
    }
    return &c;
}

// edge_depth=: the flag pass or the mask pass of a depth copy. The image's last contents are not needed (the earlier world
// copies' reads are waited for); it is written in GENERAL, then read in `readers` (the world copy; for the flags also the mask pass)
static void EdComputePass(DeviceData* dd, VkCommandBuffer cb, VkImage img, VkPipeline pipe, VkPipelineLayout layout, VkDescriptorSet ds,
                          uint32_t w, uint32_t h, VkPipelineStageFlags readers, uint32_t stamp) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    b.image = img;
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    b.srcAccessMask = 0, b.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    dd->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0,
                           nullptr, 1, &b);
    dd->CmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    dd->CmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &ds, 0, nullptr);
    dd->CmdDispatch(cb, w / 8, h / 8, 1);
    b.oldLayout = VK_IMAGE_LAYOUT_GENERAL, b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    b.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    dd->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, readers, 0, 0, nullptr, 0, nullptr, 1, &b);
    GtStamp(dd, cb, stamp);
}

// edge_depth=: at the end of a pass into a world image, its depth (final layout of the pass) is copied into our image,
// which is left SHADER_READ_ONLY for the world copy; the game's image goes back to its final layout
// parts (edge_defer_copy=): 1 the depth copy, flag and mask passes, 2 the products pass, 3 both; depthNow / colNow: the
// depth's / world image's layout now, when barriers moved it from the pass's final layout (contents kept)
static void EdRecordCopy(DeviceData* dd, VkCommandBuffer cb, uint64_t rp, uint64_t fb, uint64_t depth, int parts = 3,
                         VkImageLayout depthNow = VK_IMAGE_LAYOUT_UNDEFINED, VkImageLayout colNow = VK_IMAGE_LAYOUT_UNDEFINED) {
    VkImageLayout fin, cfin = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImage dst, fimg = VK_NULL_HANDLE, pimg = VK_NULL_HANDLE, cimg = VK_NULL_HANDLE;
    VkDescriptorSet fds = VK_NULL_HANDLE, pds = VK_NULL_HANDLE, mds = VK_NULL_HANDLE;
    VkImage mimg = VK_NULL_HANDLE;
    uint32_t w, h, fw = 0, fh = 0, pw = 0, ph = 0, mw = 0, mh = 0;
    {
        std::lock_guard<std::mutex> l(g_st);
        auto fit = g_fbs.find(fb);
        auto rit = g_rpFinal.find(rp);
        if (fit == g_fbs.end() || rit == g_rpFinal.end()) return;
        size_t idx = 0;
        while (idx < fit->second.imgs.size() && fit->second.imgs[idx] != depth) ++idx;
        if (idx >= fit->second.imgs.size() || idx >= rit->second.size()) return;
        fin = rit->second[idx];
        if (fin == VK_IMAGE_LAYOUT_UNDEFINED || fin == VK_IMAGE_LAYOUT_PREINITIALIZED) return;
        if (depthNow) fin = depthNow;
        EdCopy* c = EdCopyFor(dd, depth);
        if (!c) return;
        dst = c->img, w = c->w, h = c->h;
        if (parts & 1) c->valid = true, ++g_edCopyCount;
        if (g_creaseFlags && c->fimg && (parts & 1)) {  // crease_flags=: the flag pass after the copy, unless the game uses compute here
            c->flagsOk = !g_cbs[cb].gameCompute;
            if (c->flagsOk) fimg = c->fimg, fds = c->fds, fw = c->fw, fh = c->fh, ++g_fgPasses;
            else ++g_fgSkipped;
            if (c->flagsOk && g_creaseMask && c->mimg) mimg = c->mimg, mds = c->mds, mw = c->mw, mh = c->mh, ++g_mkPasses;
        }
        if (g_eaPrepass && c->pimg && (parts & 2)) {  // edge_aa_prepass=: the products pass on the world image this pass drew
            c->ppOk = false;
            const char* why = nullptr;
            uint64_t col = 0;
            size_t ci = 0;
            for (size_t k = 0; k < fit->second.imgs.size(); ++k) {
                auto e = g_edImgs.find(fit->second.imgs[k]);
                if (e != g_edImgs.end() && e->second == depth && !col) col = fit->second.imgs[k], ci = k;
            }
            auto cii = g_images.find(col);
            if (!col || ci >= rit->second.size()) why = "no world image in the pass";
            else if (cii == g_images.end() || cii->second.w != w || cii->second.h != h) why = "the world image's size differs";
            else if (!(cii->second.usage & VK_IMAGE_USAGE_SAMPLED_BIT)) why = "the world image cannot be sampled";
            else if (rit->second[ci] == VK_IMAGE_LAYOUT_UNDEFINED || rit->second[ci] == VK_IMAGE_LAYOUT_PREINITIALIZED) why = "no final layout";
            else if (c->cimg && c->cimg != col) why = "another world image with this depth";
            else if (g_cbs[cb].gameCompute) why = "the game's compute state in the command buffer";
            if (!why && !c->cview) {  // our view of the world image (the game's view format), the products pass's binding 0
                auto vf = g_viewFmt.find(col);
                VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
                vci.image = (VkImage)col;
                vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
                vci.format = vf != g_viewFmt.end() ? vf->second : cii->second.fmt;
                vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                if (dd->CreateImageView(dd->device, &vci, nullptr, &c->cview) != VK_SUCCESS) c->cview = VK_NULL_HANDLE, why = "world view creation failed";
                if (!why) {
                    VkDescriptorImageInfo di{g_edSampler, c->cview, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
                    VkWriteDescriptorSet wd{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                    wd.dstSet = c->pds, wd.dstBinding = 0, wd.descriptorCount = 1;
                    wd.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, wd.pImageInfo = &di;
                    dd->UpdateDescriptorSets(dd->device, 1, &wd, 0, nullptr);
                    c->cimg = col;
                }
                char b[220];
                snprintf(b, sizeof b, "edge AA pre-pass: world image I%d %s (view %s, usage 0x%x), final layout %d: %s", cii->second.id,
                         Fmt(cii->second.fmt).c_str(), Fmt(vci.format).c_str(), (unsigned)cii->second.usage, (int)rit->second[ci],
                         why ? why : "products pass ready");
                g_deferLog.push_back(b);
            }
            if (!why) {
                c->ppOk = true, cimg = (VkImage)col, cfin = colNow ? colNow : rit->second[ci], pimg = c->pimg, pds = c->pds, pw = c->pw, ph = c->ph;
                ++g_ppPasses;
            } else {
                ++g_ppSkipped;
                static int logged = 0;
                if (logged++ < 4) g_deferLog.push_back(std::string("edge AA pre-pass: products pass skipped: ") + why);
            }
        }
    }
    if (parts & 1) {  // (edge_defer_copy=: the products pass alone leaves it out)
        const VkPipelineStageFlags att = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        VkImageMemoryBarrier ib[2] = {{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}, {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}};
        for (auto& b : ib) {
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
        }
        ib[0].image = (VkImage)depth;
        ib[0].oldLayout = fin, ib[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        ib[0].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, ib[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        ib[1].image = dst;  // its last contents are not needed (the earlier world copies' reads are waited for)
        ib[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, ib[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        ib[1].srcAccessMask = 0, ib[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        // (a layout a barrier of the game's moved it to: its stages are not known, so all)
        dd->CmdPipelineBarrier(cb, depthNow ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : att | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                               VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, ib);
        VkImageCopy r{};
        r.srcSubresource = r.dstSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
        r.extent = {w, h, 1};
        dd->CmdCopyImage(cb, (VkImage)depth, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
        ib[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, ib[0].newLayout = fin;
        ib[0].srcAccessMask = 0;
        ib[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                              VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        ib[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, ib[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        ib[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, ib[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        dd->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT,
                               depthNow ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT
                                        : att | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
                                              (fimg ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : 0),
                               0, 0, nullptr, 0, nullptr, 2, ib);
        GtStamp(dd, cb, kGtDepthCopy << 8 | 255);
    }
    if (pimg) {
        // edge_aa_prepass=: the products pass. The world image goes from the pass's final layout to SHADER_READ_ONLY and
        // back (its contents kept); the products' last contents are not needed (the earlier world copies' reads are
        // waited for): written in GENERAL, then read by the world copy
        VkImageMemoryBarrier pb[2] = {{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}, {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}};
        for (auto& b : pb) {
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        }
        const VkAccessFlags colAll = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                     VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        const VkPipelineStageFlags colStages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                                               VK_PIPELINE_STAGE_TRANSFER_BIT;
        pb[0].image = cimg;
        pb[0].oldLayout = cfin, pb[0].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        pb[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, pb[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        pb[1].image = pimg;
        pb[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, pb[1].newLayout = VK_IMAGE_LAYOUT_GENERAL;
        pb[1].srcAccessMask = 0, pb[1].dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        dd->CmdPipelineBarrier(cb, colNow ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : colStages, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0,
                               nullptr, 0, nullptr, 2, pb);
        dd->CmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g_ppPipe);
        dd->CmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g_ppLayout, 0, 1, &pds, 0, nullptr);
        dd->CmdDispatch(cb, pw / 8, ph / 8, 1);
        pb[0].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, pb[0].newLayout = cfin;
        pb[0].srcAccessMask = 0, pb[0].dstAccessMask = colAll;
        pb[1].oldLayout = VK_IMAGE_LAYOUT_GENERAL, pb[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        pb[1].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, pb[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        dd->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, colNow ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : colStages, 0, 0,
                               nullptr, 0, nullptr, 2, pb);
        GtStamp(dd, cb, kGtPrePass << 8 | 255);
    }
    if (!fimg) return;
    // crease_flags=: the flag pass; crease_mask=: then the mask pass, from the flags just written
    EdComputePass(dd, cb, fimg, g_fgPipe, g_fgLayout, fds, fw, fh,
                  VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | (mimg ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : 0), kGtFlagPass << 8 | 255);
    if (mimg) EdComputePass(dd, cb, mimg, g_mkPipe, g_mkLayout, mds, mw, mh, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, kGtMaskPass << 8 | 255);
}

// edge_defer_copy=: the waiting parts a command on img must see recorded first (under g_st)
static int EdPartsFor(const CbState& s, uint64_t img) {
    if (!s.pendDepth) return 0;
    int p = 0;
    if (img == s.pendDepth) p |= 1;  // the depth: the copy and the passes made from it
    for (auto& kv : g_edImgs)
        if (kv.second == s.pendDepth && kv.first == img) p |= 2;  // its world image's colour: the products pass
    return p & s.pendParts;
}

// edge_defer_copy=: record the waiting parts now (not inside a pass: there, only a pass that attaches no world image is
// open, see vkCmdBeginRenderPass)
static void EdFlush(VkCommandBuffer cb, int parts, const char* why) {
    if (!g_edDefer) return;
    uint64_t depth, rp, fb;
    VkImageLayout dl, cl;
    int p;
    {
        std::lock_guard<std::mutex> l(g_st);
        auto it = g_cbs.find(cb);
        if (it == g_cbs.end() || !it->second.pendDepth || it->second.inPass) return;
        CbState& s = it->second;
        p = s.pendParts & parts;
        if (!p) return;
        depth = s.pendDepth, rp = s.pendRp, fb = s.pendFb, dl = s.pendDepthLayout, cl = s.pendColLayout;
        s.pendParts ^= p;  // (p is a part of it)
        ++g_edFlushWhy[std::string(p == 3 ? "all" : p == 2 ? "products" : "depth half") + " before " + why];
        if (!s.pendParts) s.pendDepth = 0, s.pendDepthLayout = s.pendColLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        static int logged = 0;
        if (logged++ < 8)
            g_deferLog.push_back(std::string("edge_defer_copy: ") +
                                 (p == 3 ? "depth copy and its passes" : p == 2 ? "products pass" : "depth copy, flag and mask passes") +
                                 " recorded before " + why);
    }
    EdRecordCopy(Dev(cb), cb, rp, fb, depth, p, dl, cl);
}

// a transfer into img: a change of the depth needs its copy first; a change of the world image's colour does not (the
// products pass reads it later, as the world copy does)
static void SpTouch(uint64_t img, bool upload);
static void EdTouch(VkCommandBuffer cb, uint64_t img, const char* why) {
    if (g_spCache) {  // sprite_cache=: a clear, copy, blit or resolve into a texture: its copies go
        std::lock_guard<std::mutex> l(g_st);
        const double t0 = SpNowMs();
        SpTouch(img, true);
        g_spCpuTouch += SpNowMs() - t0;
    }
    if (!g_edDefer) return;
    int p;
    {
        std::lock_guard<std::mutex> l(g_st);
        auto it = g_cbs.find(cb);
        if (it == g_cbs.end()) return;
        p = EdPartsFor(it->second, img);
        p &= 1;  // a transfer into the world colour image does not need the products pass first
    }
    if (p) EdFlush(cb, p, why);
}

// a barrier on img: a layout change keeps the contents (the copy reads it in its new layout later); a discard or a
// queue family transfer needs the waiting parts first
static void EdBarrier(VkCommandBuffer cb, uint64_t img, VkImageLayout from, VkImageLayout to, uint32_t srcQ, uint32_t dstQ) {
    if (!g_edDefer) return;
    int p;
    char why[80];
    {
        std::lock_guard<std::mutex> l(g_st);
        auto it = g_cbs.find(cb);
        if (it == g_cbs.end()) return;
        CbState& s = it->second;
        p = EdPartsFor(s, img);
        if (!p) return;
        if (from != VK_IMAGE_LAYOUT_UNDEFINED && from != VK_IMAGE_LAYOUT_PREINITIALIZED && srcQ == dstQ && !s.inPass) {
            if (p & 1) s.pendDepthLayout = to;
            if (p & 2) s.pendColLayout = to;
            static int logged = 0;
            if (logged++ < 4) {
                snprintf(why, sizeof why, "edge_defer_copy: a layout change waited for (layout %d -> %d)", from, to);
                g_deferLog.push_back(why);
            }
            ++g_edFlushWhy[std::string("(no record) ") + (p & 1 ? "depth" : "world image") + " layout change"];
            return;
        }
        snprintf(why, sizeof why, "a barrier on the world images (layout %d -> %d)", from, to);
    }
    EdFlush(cb, p, why);
}

// edge_depth=: the descriptor set with the depth copy for the world copy's image (under g_st); null = no copy yet
static VkDescriptorSet EdSetFor(const CbState& s) {
    auto it = g_edImgs.find(s.texHandle);
    if (it == g_edImgs.end()) {  // learn which depth image goes with this world image (the game may alternate several)
        uint64_t depth = 0;
        for (auto& kv : g_fbs)
            for (uint64_t im : kv.second.imgs)
                if (im == s.texHandle && !depth) depth = FbDepth(kv.first);
        if (!depth) return VK_NULL_HANDLE;  // no live framebuffer draws it with a depth (yet): looked up again next draw
        it = g_edImgs.emplace(s.texHandle, depth).first;
        auto c = g_images.find(s.texHandle), d = g_images.find(depth);
        char b[200];
        snprintf(b, sizeof b, "edge depth: the world copy reads I%d %ux%u, drawn with depth I%d", c != g_images.end() ? c->second.id : -1,
                 s.texW, s.texH, d != g_images.end() ? d->second.id : -1);
        g_deferLog.push_back(b);
    }
    auto c = it->second ? g_edCopies.find(it->second) : g_edCopies.end();
    if (c == g_edCopies.end() || !c->second.valid || c->second.w != s.texW || c->second.h != s.texH) return VK_NULL_HANDLE;
    if (g_edDefer && s.pendDepth && s.pendDepth == it->second) {  // edge_defer_copy=: this frame's copy is not recorded yet
        if (!g_edDeferMiss++) g_deferLog.push_back("edge_defer_copy: a world copy while its depth copy waited (drawn without depth edges)");
        return VK_NULL_HANDLE;
    }
    if (g_creaseFlags && !c->second.flagsOk) return VK_NULL_HANDLE;  // crease_flags=: the flag pass was skipped
    if (g_eaPrepass && !c->second.ppOk) return VK_NULL_HANDLE;       // edge_aa_prepass=: the products pass was skipped
    return c->second.ds;
}

// edge_depth=: the depth twin of a world twin: the edge_depth module (its set = the game layout's set count) and a
// pipeline layout of the game's set layouts plus the depth set, same push constant ranges
static std::string MakeDepthTwin(DeviceData* dd, VkPipelineCache cache, const VkGraphicsPipelineCreateInfo& ci,
                                 std::vector<VkPipelineShaderStageCreateInfo> st, uint64_t srcFrag, uint64_t gamePipe) {
    WorldSrc src;
    PlInfo pl;
    VkPipelineLayout lay = VK_NULL_HANDLE;
    {
        std::lock_guard<std::mutex> l(g_st);
        auto sit = g_worldSrc.find(srcFrag);
        auto pit = g_plInfo.find((uint64_t)ci.layout);
        if (sit == g_worldSrc.end()) return "not made: no world source";
        if (pit == g_plInfo.end()) return "not made: unknown pipeline layout";
        src = sit->second;
        pl = pit->second;
        auto lit = g_edLayouts.find((uint64_t)ci.layout);
        if (lit != g_edLayouts.end()) lay = lit->second;
        EdInit(dd);
        if (!g_edDsl) return "not made: no descriptor set layout";
    }
    const uint32_t set = (uint32_t)pl.sets.size();
    if (set >= 7) return "not made: too many descriptor sets";
    if (!lay) {
        std::vector<VkDescriptorSetLayout> sets = pl.sets;
        sets.push_back(g_edDsl);
        VkPipelineLayoutCreateInfo lci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        lci.setLayoutCount = (uint32_t)sets.size();
        lci.pSetLayouts = sets.data();
        lci.pushConstantRangeCount = (uint32_t)pl.pc.size();
        lci.pPushConstantRanges = pl.pc.empty() ? nullptr : pl.pc.data();
        if (dd->CreatePipelineLayout(dd->device, &lci, nullptr, &lay) != VK_SUCCESS) return "not made: pipeline layout failed";
        std::lock_guard<std::mutex> l(g_st);
        g_edLayouts[(uint64_t)ci.layout] = lay;
    }
    spvpatch::Rule r = EdRule(src.rule);
    r.edSet = set;
    r.seamBlend = g_seamAny && g_dualSrc;
    r.holeFill = g_holeAny && g_dualSrc;
    r.edFlags = g_creaseFlags;
    r.eaPre = g_eaPrepass;
    r.ecMask = g_creaseMask;
    unsigned extra = 0;
    const int n = spvpatch::PatchSmooth(src.code, 0, 0, r, nullptr, nullptr, nullptr, nullptr, &extra);
    if (n <= 0 || !(extra & spvpatch::kExEdgeDepth)) return "not made: the shader could not be patched";
    if (r.edgeCrease && !(extra & spvpatch::kExCrease)) return "not made: the crease part could not be patched";
    if (r.seamBlend && !(extra & spvpatch::kExSeamBlend)) return "not made: the seam part could not be patched";
    if (r.holeFill && !(extra & spvpatch::kExHoleFill)) return "not made: the hole part could not be patched";
    if (r.edFlags && !(extra & spvpatch::kExFlagRead)) return "not made: the flag reads could not be patched";
    if (r.eaPre && !(extra & spvpatch::kExProductRead)) return "not made: the products reads could not be patched";
    if (r.ecMask && !(extra & spvpatch::kExMaskRead)) return "not made: the mask reads could not be patched";
    VkShaderModuleCreateInfo mci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    mci.codeSize = src.code.size() * 4;
    mci.pCode = src.code.data();
    VkShaderModule m = VK_NULL_HANDLE;
    if (dd->CreateShaderModule(dd->device, &mci, nullptr, &m) != VK_SUCCESS) return "not made: module failed";
    for (auto& s : st)
        if (s.stage == VK_SHADER_STAGE_FRAGMENT_BIT) s.module = m;
    VkGraphicsPipelineCreateInfo pci = TwinCi(ci, st.data());
    pci.layout = lay;
    VkPipeline p = VK_NULL_HANDLE;
    const bool ok = dd->CreateGraphicsPipelines(dd->device, cache, 1, &pci, nullptr, &p) == VK_SUCCESS && p;
    dd->DestroyShaderModule(dd->device, m, nullptr);
    if (!ok) return "not made: pipeline failed";
    std::lock_guard<std::mutex> l(g_st);
    g_worldDepthPipe[gamePipe] = DepthTwin{p, lay, set};
    char b[200];
    // kExFlagRead is set whenever the flag image is bound; with the mask the twin reads the mask instead of the
    // flags (the mask pass reads them), so ", flags read" is logged only without it.
    snprintf(b, sizeof b, "twin made (depth at set %u%s%s%s%s%s%s%s, fnv %016llX)", set, r.edgeCrease ? ", with creases" : "", extra & spvpatch::kExSeamBlend ? ", seam blend" : "", extra & spvpatch::kExHoleFill ? ", hole fill" : "", extra & spvpatch::kExFlatSkip ? ", flat areas skipped" : "", (extra & spvpatch::kExFlagRead) && !(extra & spvpatch::kExMaskRead) ? ", flags read" : "", extra & spvpatch::kExProductRead ? ", products read" : "", extra & spvpatch::kExMaskRead ? ", mask read" : "", (unsigned long long)Fnv1a(src.code.data(), src.code.size() * 4));
    return b;
}
