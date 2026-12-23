// rl_panel.h: panel_scale=.
// Part of reticulayer.cpp's one translation unit, included there only.
#pragma once

// panel_scale=: rectangles and viewports of a pass redirected into a twin at scale q. At a fractional scale a rectangle's
// edges are rounded to the nearest texel (so rectangles that meet still meet)
static VkRect2D ScaleRect(VkRect2D r, uint32_t q) {
    if (QWhole(q)) {
        const uint32_t k = q / kQ;
        r.offset.x *= (int32_t)k, r.offset.y *= (int32_t)k;
        r.extent.width = r.extent.width > 0x7fffffffu / k ? 0x7fffffffu : r.extent.width * k;
        r.extent.height = r.extent.height > 0x7fffffffu / k ? 0x7fffffffu : r.extent.height * k;
        return r;
    }
    const double s = q / (double)kQ;
    auto edge = [&](double v) { return (int64_t)llround(v * s); };
    const int64_t x0 = edge(r.offset.x), y0 = edge(r.offset.y);
    const int64_t x1 = edge((double)r.offset.x + r.extent.width), y1 = edge((double)r.offset.y + r.extent.height);
    r.offset.x = (int32_t)x0, r.offset.y = (int32_t)y0;
    r.extent.width = (uint32_t)(std::min<int64_t>)(0x7fffffff, (std::max<int64_t>)(0, x1 - x0));
    r.extent.height = (uint32_t)(std::min<int64_t>)(0x7fffffff, (std::max<int64_t>)(0, y1 - y0));
    return r;
}
static VkViewport ScaleViewport(VkViewport v, uint32_t q) {
    const float s = QWhole(q) ? (float)(q / kQ) : QS(q);
    v.x *= s, v.y *= s, v.width *= s, v.height *= s;
    return v;
}

// panel_scale=: a transfer that reads or writes a panel image with a twin works on the 1x game image, which is no
// longer drawn into (or whose new contents the twin does not get): counted and logged. Called under g_st.
static void RtTransfer(uint64_t img, const char* what) {
    if (!g_panelScale) return;
    auto t = g_rtImgs.find(img);
    if (t == g_rtImgs.end() || t->second.bad) return;
    ++g_rtTransfers;
    if (g_rtProblemLogged++ < 40)
        g_deferLog.push_back(std::string("panel scale: ") + what + " I" + std::to_string(t->second.id) + " " +
                             std::to_string(t->second.w) + "x" + std::to_string(t->second.h) +
                             ", a panel with a twin: the transfer sees the 1x image");
}

// panel_scale=: a transfer that reads a panel image whose twin was drawn (the game reads a picture back: the lot and
// Sim pictures it saves into the user data): the twin is first scaled into the game image (nearest, so a colour key is
// not blended), so the transfer sees what the game drew, at 1x. Otherwise it would see the 1x image, which only got the
// clears. Needs the game image's transfer-destination usage (added at vkCreateImage, RtReadBackUsage); else, and for
// every write, the transfer is only counted (RtTransfer). Called outside g_st, before the game's transfer; `il` is the
// image's layout there, and the twin's (barriers are mirrored).
static void RtReadBack(VkCommandBuffer cb, VkImage img, VkImageLayout il, const char* what) {
    if (!g_panelScale) return;
    VkImage twin = VK_NULL_HANDLE;
    uint32_t w = 0, h = 0, tw = 0, th = 0;
    {
        std::lock_guard<std::mutex> l(g_st);
        auto t = g_rtImgs.find((uint64_t)img);
        if (t == g_rtImgs.end() || t->second.bad) return;
        auto pv = g_rtPrev.find((uint64_t)img);  // the twin from before a remake, while the new one is not drawn
        const RtImg& r = !t->second.drawn && pv != g_rtPrev.end() ? pv->second : t->second;
        auto gi = g_images.find((uint64_t)img);
        if (!r.drawn || !r.inited || r.aspect != VK_IMAGE_ASPECT_COLOR_BIT || gi == g_images.end() ||
            !(gi->second.usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT) ||
            (il != VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL && il != VK_IMAGE_LAYOUT_GENERAL)) {
            RtTransfer((uint64_t)img, what);
            return;
        }
        twin = r.img, w = r.w, h = r.h, tw = QScaled(r.w, r.q), th = QScaled(r.h, r.q);
        ++g_rtReadBacks;
    }
    DeviceData* dd = Dev(cb);
    VkImageMemoryBarrier b[2] = {{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}, {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}};
    for (auto& x : b) {
        x.srcQueueFamilyIndex = x.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        x.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    }
    b[0].image = img, b[0].oldLayout = il, b[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b[0].srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, b[0].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b[1].image = twin, b[1].oldLayout = b[1].newLayout = il;
    b[1].srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, b[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    dd->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, b);
    VkImageBlit bl{};
    bl.srcSubresource = bl.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    bl.srcOffsets[1] = {(int32_t)tw, (int32_t)th, 1};
    bl.dstOffsets[1] = {(int32_t)w, (int32_t)h, 1};
    dd->CmdBlitImage(cb, twin, il, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_NEAREST);
    b[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, b[0].newLayout = il;
    b[0].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, b[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    dd->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, b);
}

// panel_scale=: a small colour target the game can read back gets the transfer-destination usage too (RtReadBack)
static VkImageUsageFlags RtReadBackUsage(const VkImageCreateInfo* ci) {
    const VkImageUsageFlags u = ci->usage;
    const bool under = ci->extent.width < 1280 || ci->extent.height < 720;
    if (!g_panelScale || ci->imageType != VK_IMAGE_TYPE_2D || ci->samples != VK_SAMPLE_COUNT_1_BIT || !under ||
        (u & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) !=
            (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT))
        return u;
    return u | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
}

static void FreeRtImg(DeviceData* dd, RtImg& t) {
    if (t.shared) {  // a shared depth twin: freed with the last panel that refers to it
        for (auto it = g_rtDepth.begin(); it != g_rtDepth.end(); ++it)
            if (it->second.first.img == t.img) {
                if (--it->second.second <= 0) {
                    RtImg s = it->second.first;
                    g_rtDepth.erase(it);
                    FreeRtImg(dd, s);
                }
                break;
            }
        t = RtImg{};
        return;
    }
    if (t.view) dd->DestroyImageView(dd->device, t.view, nullptr);
    if (t.img) dd->DestroyImage(dd->device, t.img, nullptr);
    if (t.mem) FreeMem(dd, t.mem);
    t = RtImg{};
}

// the twin from before a remake of a game image is no longer read (its new twin is drawn, dropped, or the image goes)
static void BuryRtPrev(uint64_t img) {
    auto p = g_rtPrev.find(img);
    if (p == g_rtPrev.end()) return;
    g_rtImgGrave.emplace_back(g_frames + kGraveFrames, p->second);
    g_rtPrev.erase(p);
}

// the copies of descriptor sets that read panel twins are made again at their next use
static void StaleRtShadows() {
    for (auto& kv : g_sets)
        for (auto& sh : kv.second.shadows)
            if (sh.first == kRtShadowKey) sh.second.stale = true;
}

// the scale small UI targets are rendered at (q): forced, else the UI scale last measured on text drawn into a full-size
// target (whole or fractional, from kMinScale), else the swapchain height / 720 when that is whole; 0 = none (1x: the
// targets stay as they are)
static uint32_t PanelQ() {
    if (g_panelScale >= 2) return g_panelForceQ;
    if (g_uiScale > 0) return ScaleQ(g_uiScale);
    uint32_t k = 0;
    for (auto& kv : g_swapchains) {
        const uint32_t h = kv.second.imageExtent.height;
        if (h % 720 == 0) k = std::max(k, h / 720);  // (the largest, as MakeTwin's guess)
    }
    return k >= 2 && k <= kRedrawMaxScale ? k * kQ : 0;
}

static bool MakeRtImg(DeviceData* dd, const ImageInfo& ii, uint32_t q, RtImg& t) {
    VkImageCreateInfo ici = Image2D(ii.fmt, QScaled(ii.w, q), QScaled(ii.h, q), ii.usage);
    ici.flags = ii.flags;
    t.q = q, t.w = ii.w, t.h = ii.h, t.id = ii.id, t.aspect = AspectOf(ii.fmt);
    const bool ok = !MakeImage(dd, kMemPanel, ici, &t.img, &t.mem, &t.view, t.aspect);
    if (!ok) FreeRtImg(dd, t);
    return ok;
}

// A depth attachment shares one twin with every panel of its size: the game clears a panel's depth before each pass
// (vkCmdClearDepthStencilImage, kept per panel and done inside the twin pass), so no content has to survive between
// passes. Halves the panel twins' memory (colour + D32F). The game creates its panel depths with sampled and transfer
// usage (0x27) but never reads them; a descriptor that does gets the game image (GetRtShadow: that panel back at 1x),
// and a transfer is counted as for any panel (RtTransfer).
static bool RtDepthShareable(const ImageInfo& ii) { return (AspectOf(ii.fmt) & VK_IMAGE_ASPECT_DEPTH_BIT) != 0; }
static bool GetRtDepth(DeviceData* dd, const ImageInfo& ii, uint32_t q, RtImg& t) {
    const auto key = std::make_tuple((uint32_t)ii.fmt, (uint32_t)ii.usage, (uint32_t)ii.flags, ii.w, ii.h, q);
    auto it = g_rtDepth.find(key);
    if (it == g_rtDepth.end()) {
        RtImg s;
        if (!MakeRtImg(dd, ii, q, s)) return false;
        it = g_rtDepth.emplace(key, std::make_pair(s, 0)).first;
        ++g_rtDepthMade;
    }
    ++it->second.second, ++g_rtDepthShared;
    t = it->second.first;
    t.id = ii.id, t.shared = true;
    return true;
}

// the g_rtDepth record of a shared depth twin
static RtImg* RtDepthRec(VkImage img) {
    for (auto& kv : g_rtDepth)
        if (kv.second.first.img == img) return &kv.second.first;
    return nullptr;
}

// panel_scale=: a small framebuffer (not the screen's size, not a swapchain image) gets a twin at the UI scale k on the
// same render pass, with a twin of each attachment; its passes are redirected there (vkCmdBeginRenderPass) and draws
// that read its colour image read the twin (OnDraw). Called under g_st; returns a log line or "".
static std::string MakeRtFb(DeviceData* dd, const VkFramebufferCreateInfo* ci, uint64_t fb) {
    char b[256];
    if (ci->flags || ci->layers != 1 || !ci->attachmentCount || ci->attachmentCount > 8) return "";
    if (ci->width >= 1280 && ci->height >= 720) return "";
    for (int i = 0; i < g_panelSkipN; ++i)
        if (ci->width == g_panelSkipW[i] && ci->height == g_panelSkipH[i]) return "";
    if (!ci->pAttachments) return "";
    {
        FbCi& c = g_rtFbCi[fb];
        c.rp = (uint64_t)ci->renderPass, c.w = ci->width, c.h = ci->height;
        c.views.assign(ci->pAttachments, ci->pAttachments + ci->attachmentCount);
    }
    std::vector<uint64_t> imgs;
    std::vector<const ImageInfo*> infos;
    bool colour = false, plain = true;
    for (uint32_t i = 0; i < ci->attachmentCount; ++i) {
        auto vit = g_views.find((uint64_t)ci->pAttachments[i]);
        auto iit = vit == g_views.end() ? g_images.end() : g_images.find(vit->second);
        if (iit == g_images.end()) return "";
        const ImageInfo& ii = iit->second;
        plain &= !ii.swapchain && ii.w == ci->width && ii.h == ci->height && ii.mips == 1 && ii.layers == 1 &&
                 ii.samples == VK_SAMPLE_COUNT_1_BIT && ii.tiling == VK_IMAGE_TILING_OPTIMAL &&
                 !(ii.flags & (VK_IMAGE_CREATE_SPARSE_BINDING_BIT | VK_IMAGE_CREATE_SPARSE_RESIDENCY_BIT |
                               VK_IMAGE_CREATE_SPARSE_ALIASED_BIT | VK_IMAGE_CREATE_ALIAS_BIT));
        colour |= (ii.usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) != 0;
        imgs.push_back(vit->second);
        infos.push_back(&ii);
    }
    auto rit = g_rpInit.find((uint64_t)ci->renderPass);
    const uint32_t q = PanelQ();
    const char* why = !colour ? nullptr
                      : !plain ? "an attachment is NOT a plain 2D image of the framebuffer's size"
                      : rit == g_rpInit.end() || rit->second.size() != ci->attachmentCount ? "render pass NOT known"
                      : !q ? "no UI scale of 1.25x or more"
                           : nullptr;
    for (size_t i = 0; !why && i < imgs.size(); ++i) {
        auto t = g_rtImgs.find(imgs[i]);
        if (t != g_rtImgs.end() && t->second.q != q) why = "an attachment already has a twin at another scale";
    }
    VkFramebuffer twin = VK_NULL_HANDLE;
    if (!why && colour) {
        std::vector<VkImageView> views;
        for (size_t i = 0; !why && i < imgs.size(); ++i) {
            auto t = g_rtImgs.find(imgs[i]);
            if (t == g_rtImgs.end()) {
                RtImg ri;
                if (RtDepthShareable(*infos[i]) ? !GetRtDepth(dd, *infos[i], q, ri) : !MakeRtImg(dd, *infos[i], q, ri)) {
                    why = "image, memory or view FAILED";
                    break;
                }
                t = g_rtImgs.emplace(imgs[i], ri).first;
            }
            views.push_back(t->second.view);
        }
        if (!why) {
            VkFramebufferCreateInfo fci = *ci;
            fci.pNext = nullptr;
            fci.pAttachments = views.data();
            fci.width = QScaled(ci->width, q);
            fci.height = QScaled(ci->height, q);
            if (dd->CreateFramebuffer(dd->device, &fci, nullptr, &twin) != VK_SUCCESS) why = "framebuffer FAILED", twin = VK_NULL_HANDLE;
        }
    }
    if (!colour) return "";
    if (why) {
        // twins already made for these images (by other framebuffers) must not be read: this one draws into the originals
        // (not a shared depth twin: each pass clears it, see RtDepthShareable)
        int dropped = 0;
        for (auto& img : imgs) {
            auto t = g_rtImgs.find(img);
            if (t != g_rtImgs.end() && !t->second.bad && !t->second.shared) t->second.bad = true, ++g_rtBadN, ++dropped, StaleRtShadows();
            BuryRtPrev(img);
        }
        if (strstr(why, "FAILED")) ++g_rtFailed;
        else if (strstr(why, "no UI scale") || strstr(why, "another scale"))
            g_rtStale = true;  // no scale yet, or twins at two scales: all are made again once the scale is known
        ++g_rtRefused;
        if (g_rtProblemLogged++ >= 40) return "";
        snprintf(b, sizeof b, "panel scale: %ux%u framebuffer (I%d) stays at 1x: %s%s", ci->width, ci->height,
                 infos.empty() ? -1 : infos[0]->id, why,
                 dropped ? " (twins of its images made before are no longer used)" : "");
        return b;
    }
    RtFb rf;
    rf.fb = twin, rf.q = q, rf.w = ci->width, rf.h = ci->height, rf.imgs = imgs, rf.initLayouts = rit->second;
    g_rtFbs[fb] = rf;
    if (g_rtCurQ && g_rtCurQ != q) g_rtStale = true;  // twins at two scales (a guess, then the scale measured)
    g_rtCurQ = q;
    ++g_rtMade;
    if (g_rtLogged++ >= 40) return "";
    snprintf(b, sizeof b, "panel scale: %ux%u framebuffer (I%d) gets a twin at %sx, %ux%u", ci->width, ci->height,
             infos[0]->id, QStr(q).c_str(), QScaled(ci->width, q), QScaled(ci->height, q));
    return b;
}

// The UI scale measured differs from the one the panel twins were made at (for 10 frames): every panel twin at another
// scale is made again at the new one, also for the framebuffers that stayed at 1x for want of a scale. The old twins go
// to the grave; a new twin is read only once a pass has drawn into it (until then the old twin if it was drawn,
// g_rtPrev, else the game image). A drawn twin whose framebuffer is gone gets no new one and stays: the game draws the
// neighbourhood's house pictures once and destroys their framebuffers. Called under g_st, at the start of a primary
// command buffer (outside any render pass).
static void RescalePanels(DeviceData* dd, uint32_t q, std::vector<std::string>& lines) {
    auto keeps = [&](uint64_t img) {
        auto t = g_rtImgs.find(img);
        return t != g_rtImgs.end() && t->second.q == q && !t->second.bad;
    };
    for (auto it = g_rtFbs.begin(); it != g_rtFbs.end();) {
        const RtFb& rf = it->second;
        if (rf.q == q && std::all_of(rf.imgs.begin(), rf.imgs.end(), keeps)) {
            ++it;
            continue;
        }
        g_rtFbGrave.emplace_back(g_frames + kGraveFrames, rf.fb);
        it = g_rtFbs.erase(it);
    }
    for (auto it = g_rtImgs.begin(); it != g_rtImgs.end();) {
        if (keeps(it->first)) {
            ++it;
            continue;
        }
        const RtImg& t = it->second;
        if (t.drawn && !t.bad && !t.shared) {  // its content stays readable until the new twin is drawn
            BuryRtPrev(it->first);
            g_rtPrev[it->first] = t;
        } else
            g_rtImgGrave.emplace_back(g_frames + kGraveFrames, t);
        it = g_rtImgs.erase(it);
    }
    StaleRtShadows();
    const uint32_t old = g_rtCurQ;
    const bool mixed = g_rtStale;
    g_rtCurQ = q;
    g_rtStale = false;
    ++g_rtRescales;
    int made = 0;
    std::vector<std::pair<uint64_t, FbCi>> all(g_rtFbCi.begin(), g_rtFbCi.end());  // MakeRtFb records them again
    for (auto& kv : all) {
        if (g_rtFbs.count(kv.first)) continue;  // kept
        VkFramebufferCreateInfo ci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        ci.renderPass = (VkRenderPass)kv.second.rp;
        ci.attachmentCount = (uint32_t)kv.second.views.size();
        ci.pAttachments = kv.second.views.data();
        ci.width = kv.second.w, ci.height = kv.second.h, ci.layers = 1;
        std::string m = MakeRtFb(dd, &ci, kv.first);
        if (!m.empty()) lines.push_back(m);
        made += g_rtFbs.count(kv.first) ? 1 : 0;
    }
    for (auto it = g_rtPrev.begin(); it != g_rtPrev.end();) {  // no framebuffer left to make a new twin for
        if (g_rtImgs.count(it->first)) {
            ++it;
            continue;
        }
        g_rtImgs[it->first] = it->second;
        it = g_rtPrev.erase(it);
    }
    if (g_rtRescales <= 20) {
        char b[200];
        snprintf(b, sizeof b, "panel scale: UI scale %sx measured (twins were at %s%s): %d small framebuffers get twins at %sx",
                 QStr(q).c_str(), old ? (QStr(old) + "x").c_str() : "none", mixed ? " and other scales, or missing" : "",
                 made, QStr(q).c_str());
        lines.push_back(b);
    }
}

// the read side: the copy of a descriptor set in which views of drawn panel images read their twins (the game's
// sampler and layout kept); *k = the twin's scale (q). Called under g_st.
static VkDescriptorSet GetRtShadow(DeviceData* dd, uint64_t setHandle, SetInfo& si, uint32_t* k) {
    auto lit = g_layoutInfo.find(si.layout);
    if (lit == g_layoutInfo.end()) return VK_NULL_HANDLE;
    std::vector<VkDescriptorImageInfo> infos;
    std::vector<VkWriteDescriptorSet> writes;
    infos.reserve(si.b.size());
    for (auto& kv : si.b) {
        auto vit = g_views.find(kv.second.view);
        if (vit == g_views.end()) continue;
        auto t = g_rtImgs.find(vit->second);
        if (t == g_rtImgs.end()) continue;
        if (t->second.shared && !t->second.bad) {  // a shared depth holds another panel's: drawn at 1x from now on
            t->second.bad = true, ++g_rtBadN, ++g_rtDepthReads;
            if (g_rtProblemLogged++ < 40)
                g_deferLog.push_back("panel scale: I" + std::to_string(t->second.id) +
                                     ", a depth with a shared twin, is read by a shader: NOT scaled from now on");
        }
        if (t->second.bad) {  // read from the game image (drawn there since its twin was dropped)
            if (t->second.drawn) ++g_rtMissed;
            continue;
        }
        const RtImg* src = &t->second;
        if (!t->second.drawn) {  // made again at a new scale and not drawn yet: the twin from before, if drawn
            auto p = g_rtPrev.find(vit->second);
            if (p == g_rtPrev.end()) continue;
            src = &p->second;
        }
        uint32_t bnd = kv.first >> 16;
        const LayoutBinding* lb = nullptr;
        for (auto& x : lit->second.bindings)
            if (x.binding == bnd) lb = &x;
        if (!lb || (lb->type != VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER && lb->type != VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE)) continue;
        *k = src->q;
        infos.push_back(VkDescriptorImageInfo{(VkSampler)kv.second.sampler, src->view, kv.second.il});
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstBinding = bnd;
        w.dstArrayElement = kv.first & 0xffff;
        w.descriptorCount = 1;
        w.descriptorType = lb->type;
        writes.push_back(w);
    }
    if (writes.empty()) return VK_NULL_HANDLE;
    if (lit->second.flags) {  // push descriptors or update-after-bind: no copy possible
        ++g_rtMissed;
        return VK_NULL_HANDLE;
    }
    auto existing = si.shadows.find(kRtShadowKey);
    if (existing != si.shadows.end() && existing->second.ds && !existing->second.stale) return existing->second.ds;
    VkDescriptorSet ds = FillShadow(dd, setHandle, si, kRtShadowKey, lit->second, writes, infos);
    if (!ds) ++g_rtMissed;
    return ds;
}

// image barriers on panel images are repeated on their twins (a twin not set up yet starts from UNDEFINED)
template <class B>
static void MirrorRtBarriers(uint32_t n, const B* ib, std::vector<B>& out) {
    if (!g_panelScale || !n || !ib) return;
    std::lock_guard<std::mutex> l(g_st);
    if (g_rtImgs.empty()) return;
    for (uint32_t i = 0; i < n; ++i) {
        auto t = g_rtImgs.find((uint64_t)ib[i].image);
        if (t == g_rtImgs.end() || ib[i].subresourceRange.baseMipLevel || ib[i].subresourceRange.baseArrayLayer) continue;
        if (t->second.shared) {  // a shared depth twin follows only the panel that drew into it last (see the pass)
            const RtImg* rec = RtDepthRec(t->second.img);
            if (!rec || rec->owner != (uint64_t)ib[i].image || !t->second.drawn) continue;
        }
        B m = ib[i];
        m.subresourceRange.levelCount = 1;
        m.subresourceRange.layerCount = 1;
        auto pv = g_rtPrev.find((uint64_t)ib[i].image);
        if (pv != g_rtPrev.end()) {  // the twin from before a remake is still read
            if (out.empty()) out.assign(ib, ib + n);
            m.image = pv->second.img;
            out.push_back(m);
        }
        m.image = t->second.img;
        if (!t->second.inited) m.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        // shortcut: set at record time, so a recording dropped before its submit leaves the twin's real layout behind;
        // track it per submit if the game ever re-records a panel pass unsubmitted
        t->second.inited = true;
        if (out.empty()) out.assign(ib, ib + n);
        out.push_back(m);
        ++g_rtBarriers;
    }
}
