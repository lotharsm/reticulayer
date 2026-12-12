// rl_gputiming.h: gpu_timing= (debug).
// Part of reticulayer.cpp's one translation unit, included there only.
#pragma once

// ---- gpu_timing=N (debug): every N seconds one frame's GPU time per draw kind and per layer pass ----
// The frame between two presents is timed: every primary command buffer begun in it gets its own range of a timestamp
// query pool (reset at its start), and a timestamp (bottom of pipe) is written after every draw, render pass begin and
// end, the layer's depth copy and flag pass, and the game's copies and uploads. The time between two timestamps is
// credited to what was recorded between them (barriers and state changes go to the next stamp), so the parts add up
// to the command buffers' GPU time. Read at a later present without waiting (given up after 30 presents); one log line
// per timed frame. Secondary command buffers are not timed. The override's state (Ctrl+F11) is in the line, so the same
// session gives both.
static const uint32_t kGtChunk = 4096, kGtMaxCb = 8;
enum : uint32_t { kGtGame = 0, kGtTwin, kGtWorld, kGtText, kGtPortrait, kGtScreen, kGtPassBegin = 10, kGtPassEnd, kGtDepthCopy,
                  kGtFlagPass, kGtTransfer, kGtLayer, kGtStart, kGtPrePass, kGtMaskPass };
static const uint32_t kGtDraw = 0xFFFFFFFFu;  // the label OnDraw left in the command buffer's state
struct GtCb {
    VkCommandBuffer cb = VK_NULL_HANDLE;
    uint32_t base = 0, used = 0;
    std::vector<uint32_t> labels;
    bool over = false;
};
struct GtState {
    VkQueryPool pool[2] = {};
    std::vector<GtCb> cbs[2];
    int cur = 0, pend = -1, waited = 0;
    bool armed = false, failed = false, ovAtArm = false;
    DWORD lastArm = 0;
    uint64_t drawsAtArm = 0, drawsInFrame = 0, frameNo = 0;
};
static GtState g_gt;  // under g_st

static std::string GtName(uint32_t label) {
    const uint32_t kind = label >> 8, frag = label & 255;
    switch (kind) {
        case kGtPassBegin: return "pass begin (load, clear)";
        case kGtPassEnd: return "pass end (store)";
        case kGtDepthCopy: return "depth copy";
        case kGtFlagPass: return "flag pass";
        case kGtTransfer: return "game copies and uploads";
        case kGtLayer: return "layer twin uploads";
        case kGtStart: return "start";
        case kGtPrePass: return "products pass";
        case kGtMaskPass: return "mask pass";
    }
    char b[48];
    static const char* const suf[] = {"", " twin", " world copy", " text", " portrait", " to screen"};
    if (frag == 255) snprintf(b, sizeof b, "#?%s", kind < 6 ? suf[kind] : "");
    else snprintf(b, sizeof b, "#%02u%s", frag, kind < 6 ? suf[kind] : "");
    return b;
}

// a timestamp after the work just recorded, credited to label (kGtDraw: the draw's label from OnDraw); not under g_st
static void GtStamp(DeviceData* dd, VkCommandBuffer cb, uint32_t label) {
    if (!g_gpuTiming) return;
    VkQueryPool pool = VK_NULL_HANDLE;
    uint32_t q = 0;
    {
        std::lock_guard<std::mutex> l(g_st);
        auto it = g_cbs.find(cb);
        if (it == g_cbs.end() || it->second.gtSlot < 0) return;
        CbState& s = it->second;
        GtCb& c = g_gt.cbs[s.gtPool][s.gtSlot];
        if (c.used >= kGtChunk) {
            c.over = true;
            return;
        }
        q = c.base + c.used++;
        c.labels.push_back(label == kGtDraw ? s.gtLabel : label);
        pool = g_gt.pool[s.gtPool];
    }
    dd->CmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, q);
}

// at the start of a primary command buffer in a timed frame: its range, reset, and the first stamp
static void GtBegin(DeviceData* dd, VkCommandBuffer cb) {
    if (!g_gpuTiming) return;
    VkQueryPool pool = VK_NULL_HANDLE;
    uint32_t base = 0;
    {
        std::lock_guard<std::mutex> l(g_st);
        if (!g_gt.armed || g_secondaryCbs.count(cb)) return;
        auto& v = g_gt.cbs[g_gt.cur];
        size_t slot = 0;
        while (slot < v.size() && v[slot].cb != cb) ++slot;  // begun again in the same frame: the same range
        if (slot == v.size()) {
            if (v.size() >= kGtMaxCb) return;
            GtCb c;
            c.cb = cb;
            c.base = (uint32_t)slot * kGtChunk;
            v.push_back(c);
        }
        v[slot].used = 0, v[slot].labels.clear(), v[slot].over = false;
        CbState& s = g_cbs[cb];
        s.gtSlot = (int)slot, s.gtPool = g_gt.cur;
        pool = g_gt.pool[g_gt.cur], base = v[slot].base;
    }
    dd->CmdResetQueryPool(cb, pool, base, kGtChunk);
    GtStamp(dd, cb, kGtStart << 8 | 255);
}

// at each present: close the timed frame, read a closed one when its results are there, arm the next
static void GtPresent(DeviceData* dd) {
    if (!g_gpuTiming || !dd) return;
    std::string line;
    {
        std::lock_guard<std::mutex> l(g_st);
        if (g_gt.failed) return;
        if (!g_gt.pool[0]) {
            if (!dd->CreateQueryPool || !dd->CmdWriteTimestamp || !dd->CmdResetQueryPool || !dd->GetQueryPoolResults || !dd->tsOk) {
                g_gt.failed = true;
                line = "gpu timing: NOT available (no timestamps on the graphics queue)";
            } else {
                VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
                qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
                qi.queryCount = kGtChunk * kGtMaxCb;
                if (dd->CreateQueryPool(dd->device, &qi, nullptr, &g_gt.pool[0]) != VK_SUCCESS ||
                    dd->CreateQueryPool(dd->device, &qi, nullptr, &g_gt.pool[1]) != VK_SUCCESS) {
                    g_gt.failed = true;
                    line = "gpu timing: NOT available (query pools could not be made)";
                }
            }
        }
        const DWORD now = GetTickCount();
        if (!line.empty()) {
        } else if (g_gt.armed) {  // the timed frame ends here
            g_gt.armed = false;
            g_gt.pend = g_gt.cur;
            g_gt.cur ^= 1;
            g_gt.waited = 0;
            g_gt.drawsInFrame = g_draws - g_gt.drawsAtArm;
        } else if (g_gt.pend >= 0) {
            auto& v = g_gt.cbs[g_gt.pend];
            std::map<uint32_t, std::pair<double, uint32_t>> acc;  // label -> ms, stamps
            double total = 0;
            bool ready = true, over = false;
            uint32_t ncb = 0;
            std::vector<uint64_t> r;
            for (GtCb& c : v) {
                if (c.used < 2) continue;
                r.assign((size_t)c.used * 2, 0);
                VkResult res = dd->GetQueryPoolResults(dd->device, g_gt.pool[g_gt.pend], c.base, c.used, r.size() * 8, r.data(), 16,
                                                       VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
                for (uint32_t i = 0; i < c.used && ready; ++i) ready = res == VK_SUCCESS && r[i * 2 + 1] != 0;
                if (!ready) break;
                ++ncb;
                over |= c.over;
                for (uint32_t i = 1; i < c.used; ++i) {
                    const double ms = (double)(int64_t)(r[i * 2] - r[(i - 1) * 2]) * dd->tsPeriod * 1e-6;
                    auto& a = acc[c.labels[i]];
                    a.first += ms, ++a.second;
                    total += ms;
                }
            }
            if (!ready && ++g_gt.waited < 30) {
                // not there yet: the next present
            } else {
                g_gt.pend = -1;
                char b[160];
                if (!ready) {
                    snprintf(b, sizeof b, "gpu timing: frame %llu NOT read (results not there after 30 presents)",
                             (unsigned long long)g_gt.frameNo);
                    line = b;
                } else {
                    snprintf(b, sizeof b, "gpu timing: frame %llu, override %s, %llu draws, %u command buffers%s: GPU %.2f ms:",
                             (unsigned long long)g_gt.frameNo, g_gt.ovAtArm ? "ON" : "OFF", (unsigned long long)g_gt.drawsInFrame, ncb,
                             over ? " (some stamps dropped: too many)" : "", total);
                    line = b;
                    std::vector<std::pair<double, uint32_t>> order;
                    for (auto& kv : acc) order.push_back({kv.second.first, kv.first});
                    std::sort(order.begin(), order.end(), [](auto& x, auto& y) { return x.first > y.first; });
                    for (auto& o : order) {
                        snprintf(b, sizeof b, " %s %.2f (%u);", GtName(o.second).c_str(), o.first, acc[o.second].second);
                        line += b;
                    }
                }
            }
        } else if (now - g_gt.lastArm >= (DWORD)g_gpuTiming * 1000u) {
            g_gt.armed = true;
            g_gt.lastArm = now;
            g_gt.cbs[g_gt.cur].clear();
            g_gt.drawsAtArm = g_draws;
            g_gt.frameNo = g_frames;
            g_gt.ovAtArm = g_ovOn;
        }
    }
    if (!line.empty()) Log("%s", line.c_str());
}
