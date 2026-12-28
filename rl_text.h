// rl_text.h: text_redraw= (font atlas twins), ui_redraw= (twins of known UI pictures, speech bubbles and catalog icons).
// Part of reticulayer.cpp's one translation unit, included there only.
#pragma once

static void FreeTwin(DeviceData* dd, AtlasTwin& t) {
    if (t.view) dd->DestroyImageView(dd->device, t.view, nullptr);
    if (t.img) dd->DestroyImage(dd->device, t.img, nullptr);
    if (t.mem) FreeMem(dd, t.mem);
    if (t.stage) dd->DestroyBuffer(dd->device, t.stage, nullptr);
    if (t.stageMem) FreeMem(dd, t.stageMem);
    t = AtlasTwin{};
}

static void StaleTwinShadows() {
    for (auto& kv : g_sets)
        for (auto& sh : kv.second.shadows)
            if (sh.first & kTwinShadowKey) sh.second.stale = true;
}

// image `img`'s twins, kept texels and pending wants go (to the grave, kGraveFrames)
static void BuryTwin(uint64_t img) {
    g_atlasSrc.erase(img);
    for (size_t i = 0; i < g_twinWant.size();)
        if (g_twinWant[i].first == img) {
            g_twinWant[i] = g_twinWant.back();
            g_twinWant.pop_back();
        } else
            ++i;
    auto it = g_twins.find(img);
    if (it == g_twins.end()) return;
    for (auto& t : it->second) g_twinGrave.emplace_back(g_frames + kGraveFrames, t);
    g_twins.erase(it);
    StaleTwinShadows();
}

// twins whose upload never ran (lost(t): its command buffer recorded again or dropped before a submit) go, and their
// scale may be wanted again. Under g_st.
template <class Lost>
static void BuryLostTwins(Lost lost) {
    bool any = false;
    for (auto it = g_twins.begin(); it != g_twins.end();) {
        auto& v = it->second;
        for (size_t i = 0; i < v.size();)
            if (!v[i].submitted && lost(v[i])) {
                auto a = g_atlasSrc.find(it->first);
                if (a != g_atlasSrc.end()) a->second.tried.erase(v[i].q);
                g_twinGrave.emplace_back(g_frames + kGraveFrames, v[i]);
                v[i] = v.back();
                v.pop_back();
                any = true;
            } else
                ++i;
        it = v.empty() ? g_twins.erase(it) : std::next(it);
    }
    if (any) StaleTwinShadows();
}

// image `img`'s twin at scale k, if a draw recorded now into `cb` may read it
static const AtlasTwin* UsableTwin(uint64_t img, uint32_t k, VkCommandBuffer cb) {
    auto it = g_twins.find(img);
    if (it == g_twins.end()) return nullptr;
    for (auto& t : it->second)
        if (t.q == k && t.view && (t.submitted || t.withImage || t.uploadCb == cb)) return &t;
    return nullptr;
}

// text_redraw=: the copy of the set in which atlas views read their twins at scale k (the game's sampler kept)
static VkDescriptorSet GetTwinShadow(DeviceData* dd, uint64_t setHandle, SetInfo& si, uint32_t k, VkCommandBuffer cb) {
    for (auto& kv : si.b) {  // a twin whose upload this command buffer cannot rely on yet: no copy (the copy may hold it)
        auto vit = g_views.find(kv.second.view);
        auto tw = vit == g_views.end() ? g_twins.end() : g_twins.find(vit->second);
        if (tw == g_twins.end()) continue;
        for (auto& t : tw->second)
            if (t.q == k && !t.submitted && !t.withImage && t.uploadCb != cb) return VK_NULL_HANDLE;
    }
    auto existing = si.shadows.find(kTwinShadowKey | k);
    if (existing != si.shadows.end() && existing->second.ds && !existing->second.stale) return existing->second.ds;
    auto lit = g_layoutInfo.find(si.layout);
    if (lit == g_layoutInfo.end() || lit->second.flags) return VK_NULL_HANDLE;
    std::vector<VkDescriptorImageInfo> infos;
    std::vector<VkWriteDescriptorSet> writes;
    infos.reserve(si.b.size());
    for (auto& kv : si.b) {
        auto vit = g_views.find(kv.second.view);
        if (vit == g_views.end()) continue;
        const AtlasTwin* tw = UsableTwin(vit->second, k, cb);
        if (!tw) continue;
        uint32_t b = kv.first >> 16;
        const LayoutBinding* lb = nullptr;
        for (auto& x : lit->second.bindings)
            if (x.binding == b) lb = &x;
        if (!lb || (lb->type != VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER && lb->type != VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE)) continue;
        infos.push_back(VkDescriptorImageInfo{(VkSampler)kv.second.sampler, tw->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstBinding = b;
        w.dstArrayElement = kv.first & 0xffff;
        w.descriptorCount = 1;
        w.descriptorType = lb->type;
        writes.push_back(w);
    }
    if (writes.empty()) return VK_NULL_HANDLE;
    return FillShadow(dd, setHandle, si, kTwinShadowKey | k, lit->second, writes, infos);
}

// text_redraw=: font atlases get a twin at the UI scale, made when the game uploads the whole atlas in one
// vkCmdCopyBufferToImage region (MakeTwin). Magnified text then reads the twin through a copy of its descriptor set,
// with the game's pipeline and sampler. text_redraw=copy (debug): the text must look as with no filter.

// the nearest copy at scale q (tr::Scaled(w) x tr::Scaled(h) texels) of src (w x h texels, rows not padded)
static void MakeTwinPixels(const uint8_t* src, uint32_t w, uint32_t h, uint32_t q, std::vector<uint8_t>& px) {
    const uint32_t W = tr::Scaled(w, QS(q)), H = tr::Scaled(h, QS(q));
    px.resize((size_t)W * H * 4);
    if (QWhole(q)) {
        const uint32_t k = q / kQ;
        for (uint32_t y = 0; y < H; ++y)
            for (uint32_t x = 0; x < W; ++x) memcpy(&px[((size_t)y * W + x) * 4], &src[((size_t)(y / k) * w + x / k) * 4], 4);
        return;
    }
    const double s = q / (double)kQ;
    for (uint32_t y = 0; y < H; ++y) {
        const uint32_t sy = (std::min)(h - 1, (uint32_t)((y + 0.5) / s));
        for (uint32_t x = 0; x < W; ++x)
            memcpy(&px[((size_t)y * W + x) * 4], &src[((size_t)sy * w + (std::min)(w - 1, (uint32_t)((x + 0.5) / s))) * 4], 4);
    }
}

// ui_redraw=: whether the drawing of the catalog icon `as` at scale q is there; asks for it if nobody has yet. An icon that
// stays as it is gets marked failed. Called under g_st.
static bool IconReady(AtlasSrc& as, uint32_t q) {
    const auto it = g_icons.find({as.hash, q});
    if (it != g_icons.end()) {
        it->second.lastUse = g_frames;
        ct::Job& job = *it->second.job;
        const int state = job.state.load(std::memory_order_acquire);
        if (state == 2) as.icon = false, as.failed = true;
        if (state && !job.src.empty()) {  // seen for the first time
            std::vector<uint8_t>().swap(job.src);
            Log("catalog icon %s: %s", state == 1 ? "drawn" : "keeps its look", job.note.c_str());
        }
        return state == 1;
    }
    size_t bytes = 0;
    for (auto& kv : g_icons)
        if (kv.second.job->state == 1) bytes += kv.second.job->px.size();
    while (bytes > kIconBytes) {
        auto old = g_icons.end();
        for (auto k = g_icons.begin(); k != g_icons.end(); ++k)
            if (k->second.job->state == 1 && (old == g_icons.end() || k->second.lastUse < old->second.lastUse)) old = k;
        if (old == g_icons.end() || old->second.lastUse + kGraveFrames > g_frames) break;  // all on screen
        for (auto& kv : g_atlasSrc) {  // its twins go too; a later draw asks again
            if (!kv.second.icon || kv.second.hash != old->first.first) continue;
            kv.second.tried.clear();
            auto tw = g_twins.find(kv.first);
            if (tw == g_twins.end()) continue;
            for (auto& t : tw->second) g_twinGrave.emplace_back(g_frames + kGraveFrames, t);
            g_twins.erase(tw);
        }
        StaleTwinShadows();
        bytes -= old->second.job->px.size();
        g_icons.erase(old);
    }
    auto job = std::make_shared<ct::Job>();
    job->game = g_dllDir + L"\\", job->src = as.px, job->sc = QS(q);
    job->bgr = as.fmt == VK_FORMAT_B8G8R8A8_UNORM || as.fmt == VK_FORMAT_B8G8R8A8_SRGB;
    g_icons[{as.hash, q}] = IconDrawing{job, g_frames};
    ct::Post(job);
    return false;
}

// The drawing of picture p at scale q, if a thread has finished it for just these texels (it is moved to px). The first
// call at a scale asks the threads for all pictures the game loads at every start: drawn here one by one they stop the
// game for seconds, and Windows then takes its window for hung. One not finished yet is left to the caller. Called
// under g_st.
static bool DrawnAhead(const pr::Pic& p, const std::vector<uint8_t>& src, bool bgr, uint32_t q, std::vector<uint8_t>& px) {
    static std::map<const pr::Pic*, std::shared_ptr<ct::Job>> jobs;  // at the scale last asked for
    static std::set<uint32_t> asked;
    if (asked.insert(q).second) {
        for (auto& j : jobs) j.second->state = 2;
        jobs.clear();
        const auto& all = pr::Originals(L"");  // (read before p was found)
        const uint32_t cut = pr::Cut(all[&p - pr::Pics().data()], src, bgr);
        if (!cut) asked.erase(q);  // (a sprite: the next picture tells)
        for (size_t i = 0; cut && i < all.size(); ++i) {
            const pr::Pic& o = pr::Pics()[i];
            if (&o == &p || all[i].empty() || !pr::AtStart(o)) continue;
            auto job = std::make_shared<ct::Job>();
            job->pic = &o, job->src = pr::Texels(all[i], bgr, cut), job->bgr = bgr, job->sc = QS(q);
            jobs[&o] = job;
            ct::Post(job);
        }
        if (cut) LogC("UI redraw: %u pictures are drawn ahead at %gx (colours %06X)", (unsigned)jobs.size(), QS(q), cut);
    }
    const auto it = jobs.find(&p);
    if (it == jobs.end()) return false;
    const std::shared_ptr<ct::Job> job = it->second;
    if (job->sc != QS(q)) return false;
    jobs.erase(it);
    const bool fits = job->bgr == bgr && job->src == src, ok = fits && job->state.load(std::memory_order_acquire) == 1;
    if (!fits) Log("UI redraw: %s: the upload is not quite the file: drawn again", p.name);
    if (ok) px = std::move(job->px);
    else job->state = 2;
    return ok;
}

// Called under g_st.
static void BuildTwin(DeviceData* dd, VkCommandBuffer cb, uint64_t img, uint32_t q, bool withImage = false) {
    auto ait = g_atlasSrc.find(img);
    if (ait == g_atlasSrc.end() || ait->second.failed || q < kMinScale * kQ || q > kRedrawMaxScale * kQ) return;
    AtlasSrc& as = ait->second;
    as.tried.insert(q);
    auto tw = g_twins.find(img);
    if (tw != g_twins.end())
        for (auto& t : tw->second)
            if (t.q == q) return;
    std::vector<uint8_t> px;
    const uint32_t W = tr::Scaled(as.w, QS(q)), H = tr::Scaled(as.h, QS(q));
    if (!as.pic && !as.icon) MakeTwinPixels(as.px.data(), as.w, as.h, q, px);  // a picture is drawn whole, without the game's texels
    std::string note;
    if (as.pic) {
        // the drawings, kept: some take 0.2 s, and the game may upload a picture again as a new image
        static std::map<std::pair<const pr::Pic*, uint32_t>, std::vector<uint8_t>> drawn;
        std::vector<uint8_t>& d = drawn[{as.pic, q}];
        const ULONGLONG t0 = GetTickCount64();
        const bool bgr = as.fmt == VK_FORMAT_B8G8R8A8_UNORM || as.fmt == VK_FORMAT_B8G8R8A8_SRGB;
        const bool ahead = d.empty() && DrawnAhead(*as.pic, as.px, bgr, q, d);
        if (d.empty() && !pr::Draw(*as.pic, as.px.data(), bgr, QS(q), d, nullptr)) {
            as.pic = nullptr, as.failed = true;
            Log("WARNING UI redraw: shapes not readable");
            return;
        }
        px = d;
        px.resize((size_t)W * H * 4);  // (a bubble may be less high than its image)
        note = std::string("picture ") + as.pic->name + (ahead ? ", drawn ahead" : ", drawn in " + std::to_string(GetTickCount64() - t0) + " ms");
    } else if (as.icon) {
        const auto d = g_icons.find({as.hash, q});
        if (d == g_icons.end() || d->second.job->state != 1) return (void)as.tried.erase(q);
        px = d->second.job->px;
        note = "catalog icon " + d->second.job->note;
    } else if (g_redraw == kRedrawFonts) {
        // the fonts, once; the result per atlas content and scale (the game uploads some atlases again as new images)
        static std::vector<tr::Font> fonts;
        static std::string fontErr;
        static bool loaded = false;
        static std::unordered_map<uint64_t, std::pair<std::vector<uint8_t>, std::string>> cache;
        if (!loaded) {
            loaded = true;
            if (!tr::LoadFonts(g_dllDir + L"\\UIGraphics\\UIGraphics.far", fonts, fontErr)) fonts.clear();
        }
        const uint64_t hsh = (as.hash ^ (uint64_t)q << 20) * 1099511628211ull;
        auto cit = cache.find(hsh);
        if (cit != cache.end()) {
            px = cit->second.first;
            note = cit->second.second + ", as before";
            as.font = true;
        } else {
            // contents no font matched before (any scale) are not matched again
            static std::set<uint64_t> noFontHash;
            if (noFontHash.count(as.hash)) {
                as.failed = true;
                std::vector<uint8_t>().swap(as.px);
                return;
            }
            tr::Report rep;
            std::string err = fontErr;
            const ULONGLONG t0 = GetTickCount64();
            if (fonts.empty() || !tr::Redraw(fonts, as.px.data(), as.w, as.w, as.h, QS(q), g_redrawGate, px, rep, err, g_redrawSimoleon)) {
                as.failed = true;
                std::vector<uint8_t>().swap(as.px);  // no twin at any scale: the texels are not needed
                ++g_noFontN, g_noFontMs += GetTickCount64() - t0;
                if (err == "no font found") noFontHash.insert(as.hash);
                // images that hold no font at all (the game has many 512x8 strips) are reported once per size
                static std::set<uint64_t> noFontSizes;
                if (err == "no font found" && !noFontSizes.insert((uint64_t)as.w << 32 | as.h).second) return;
                // no font in the image is normal; anything else (no UIGraphics.far, no GDI+) stops every atlas: one WARNING
                static bool warned = false;
                const bool warn = !warned && err != "no font found" && err.compare(0, 5, "only ");
                warned |= warn;
                Log("%stext redraw: I%d %ux%u not redrawn (%s, %llu ms): it keeps its look", warn ? "WARNING " : "", as.id, as.w,
                    as.h, err.c_str(), (unsigned long long)(GetTickCount64() - t0));
                return;
            }
            as.font = true;
            char nb[520];
            snprintf(nb, sizeof nb, "%s, outline from %s, %d of %d glyphs redrawn (bitmap scaled for: %s), %d fitted into their cells (up to %.2f px over%s%s), %.0f ms", rep.font.c_str(),
                     rep.outline.c_str(), rep.redrawn, rep.matched, rep.kept.empty() ? "none" : rep.kept.c_str(), rep.squeezed, rep.overMax,
                     rep.clipped.empty() ? "" : "; cut off: ", rep.clipped.c_str(), rep.ms);
            note = nb;
            if (g_redrawSimoleon) note += "; Simoleon: " + (rep.simoleon.empty() ? std::string("no '$' in this font") : rep.simoleon);
            if (cache.size() < 128) cache[hsh] = std::make_pair(px, note);
        }
    } else {
        as.font = true;  // copy (debug): every candidate counts as a font
    }
    AtlasTwin t;
    t.w = W, t.h = H, t.q = q, t.id = as.id, t.uploadCb = cb, t.withImage = withImage, t.madeFrame = g_frames;
    // staging buffer, filled now
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = px.size();
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    bool ok = dd->CreateBuffer(dd->device, &bci, nullptr, &t.stage) == VK_SUCCESS;
    if (ok) {
        VkMemoryRequirements mr;
        dd->GetBufferMemoryRequirements(dd->device, t.stage, &mr);
        int mt = MemType(dd, mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = mr.size;
        ai.memoryTypeIndex = (uint32_t)mt;
        void* p = nullptr;
        ok = mt >= 0 && dd->AllocateMemory(dd->device, &ai, nullptr, &t.stageMem) == VK_SUCCESS &&
             (MemAdd(t.stageMem, mr.size, kMemText), true) &&
             dd->BindBufferMemory(dd->device, t.stage, t.stageMem, 0) == VK_SUCCESS &&
             dd->MapMemory(dd->device, t.stageMem, 0, VK_WHOLE_SIZE, 0, &p) == VK_SUCCESS;
        if (ok) {
            memcpy(p, px.data(), px.size());
            dd->UnmapMemory(dd->device, t.stageMem);
        }
    }
    // the twin image and its view
    if (ok)
        ok = !MakeImage(dd, kMemText, Image2D(as.fmt, W, H, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT), &t.img, &t.mem, &t.view);
    if (!ok) {
        FreeTwin(dd, t);
        Log("text redraw: I%d %ux%u: twin at %sx FAILED (memory, image or view)", as.id, as.w, as.h, QStr(q).c_str());
        return;
    }
    // its upload, recorded now (after the game's copy, or at the start of a command buffer)
    VkImageMemoryBarrier ib{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    ib.srcQueueFamilyIndex = ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    ib.image = t.img;
    ib.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    ib.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    ib.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    ib.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    dd->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &ib);
    VkBufferImageCopy c{};
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageExtent = {W, H, 1};
    dd->CmdCopyBufferToImage(cb, t.stage, t.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    ib.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    ib.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    ib.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    ib.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    dd->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &ib);
    // the staging buffer goes once the copy has surely run
    AtlasTwin st;
    st.stage = t.stage, st.stageMem = t.stageMem;
    t.stage = VK_NULL_HANDLE, t.stageMem = VK_NULL_HANDLE;
    g_twinGrave.emplace_back(g_frames + kGraveFrames, st);
    g_twins[img].push_back(t);
    StaleTwinShadows();
    ++g_twinsMade;
    Log("text redraw: twin of I%d %ux%u at %sx made, %ux%u (%s)", as.id, as.w, as.h, QStr(q).c_str(), W, H,
        g_redraw == kRedrawCopy ? "copy" : note.c_str());
}

// At the game's upload of a font atlas: its texels are kept (for twins at any scale), and the twin at the expected
// scale is made right away (the last scale measured, whole or fractional, else the swapchain height / 720
// rounded down: 4K 3, 1440p 2), its upload recorded right after the game's copy, in the same command buffer.
static void MakeTwin(DeviceData* dd, VkCommandBuffer cb, VkBuffer buf, VkImage img, uint32_t n, const VkBufferImageCopy* rg) {
    std::lock_guard<std::mutex> l(g_st);
    auto ii = g_images.find((uint64_t)img);
    if (ii == g_images.end()) return;
    BuryTwin((uint64_t)img);  // any upload replaces the twins
    const ImageInfo& im = ii->second;
    // font atlases and the wider candidates (big fonts), and images with the size of a known picture (some are both)
    const bool atlas = im.w >= (std::min)(g_textMinW, kRedrawMinW) && im.w >= (std::min)(g_textAspect, g_redrawAspect) * im.h &&
                       im.h <= kRedrawMaxH;
    const bool pic = g_picRedraw && pr::HasSize(im.w, im.h);
    const bool icon = g_picRedraw && im.w == ct::kN * 2 && im.h == ct::kN;
    if (!Is32BitColour(im.fmt) || (!atlas && !pic && !icon)) return;
    const VkBufferImageCopy& r = rg[0];
    if (n != 1 || r.imageOffset.x || r.imageOffset.y || r.imageExtent.width != im.w || r.imageExtent.height != im.h ||
        r.imageSubresource.mipLevel || r.imageSubresource.baseArrayLayer) {
        Log("text redraw: I%d %ux%u NOT uploaded whole (%u regions): no twin", im.id, im.w, im.h, n);
        return;
    }
    auto bi = g_bufMem.find((uint64_t)buf);
    auto mi = bi == g_bufMem.end() ? g_memMap.end() : g_memMap.find(bi->second.mem);
    const uint32_t rl = r.bufferRowLength ? r.bufferRowLength : im.w;
    const uint64_t at = bi == g_bufMem.end() ? 0 : bi->second.off + r.bufferOffset;
    const uint64_t need = ((uint64_t)rl * (im.h - 1) + im.w) * 4;
    const bool mapped = mi != g_memMap.end() && at >= mi->second.off &&
                        (mi->second.size == VK_WHOLE_SIZE || at + need <= mi->second.off + mi->second.size);
    const uint8_t* const up = mapped ? mi->second.ptr + (at - mi->second.off) : nullptr;
    const std::wstring farPath = g_dllDir + L"\\UIGraphics\\UIGraphics.far";
    const bool bgr = im.fmt == VK_FORMAT_B8G8R8A8_UNORM || im.fmt == VK_FORMAT_B8G8R8A8_SRGB;
    static bool counted = false;
    if (pic && !counted) {
        counted = true;
        ct::Prepare(g_dllDir + L"\\");  // (the game loads its interface: long before a catalog opens)
        size_t gone = 0;
        for (auto& o : pr::Originals(farPath)) gone += o.empty();
        if (gone)
            Log("WARNING UI redraw: %u of the %u known pictures are not in the game's files, or changed: they keep their look",
                (unsigned)gone, (unsigned)pr::Originals(farPath).size());
    }
    std::vector<uint8_t> src(im.w * 4);
    // (this memory is slow to read: other images of a picture's size are told by one row)
    if (mapped && !atlas && !icon && FastCopy(src.data(), up + (size_t)rl * (im.h / 4) * 4, src.size()) &&
        !pr::RowFits(farPath, src.data(), im.w, im.h, bgr))
        return;
    src.resize((size_t)need);
    if (!mapped || !FastCopy(src.data(), up, (size_t)need)) {
        Log("text redraw: I%d %ux%u: staging memory NOT readable: no twin", im.id, im.w, im.h);
        return;
    }
    AtlasSrc as;
    as.w = im.w, as.h = im.h, as.fmt = im.fmt, as.id = im.id;
    as.px.resize((size_t)im.w * im.h * 4);
    for (uint32_t y = 0; y < im.h; ++y) memcpy(&as.px[(size_t)y * im.w * 4], &src[(size_t)y * rl * 4], (size_t)im.w * 4);
    if (pic) {
        std::string why;
        as.pic = pr::Find(farPath, as.px.data(), im.w, im.h, bgr, why);
        if (!as.pic && !atlas && !icon) {
            if (why.empty()) return;
            static std::set<uint64_t> told;  // once per size
            if (!told.insert((uint64_t)im.w << 32 | im.h).second) return;
            Log("WARNING UI redraw: I%d %ux%u keeps its look (%s)", im.id, im.w, im.h, why.c_str());
            return;
        }
    }
    uint64_t hsh = 1469598103934665603ull ^ ((uint64_t)im.w << 32 | im.h);
    for (size_t i = 0; i < as.px.size(); ++i) hsh = (hsh ^ as.px[i]) * 1099511628211ull;
    as.hash = hsh;
    as.icon = icon && !as.pic;
    AtlasSrc& kept = g_atlasSrc[(uint64_t)img] = std::move(as);
    uint32_t q = g_lastScale;
    if (!q) {
        uint32_t k = 0;
        for (auto& sc : g_swapchains) k = std::max(k, sc.second.imageExtent.height / 720);
        q = (std::min)(k, kRedrawMaxScale) * kQ;
    }
    if (q < kMinScale * kQ) {
        Log("text redraw: I%d %ux%u kept: its twin is made when text from it is first drawn magnified", im.id, im.w, im.h);
        return;
    }
    if (kept.icon && !IconReady(kept, q)) return;  // drawn on a thread of its own: its twin is made once a draw finds it ready
    BuildTwin(dd, cb, (uint64_t)img, q, true);
}
