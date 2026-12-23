// Reticulayer - a Vulkan layer for The Sims Legacy Collection.
//
// The layer is switched on by the msvfw32.dll proxy next to Sims.exe (proxy\reticulayer_proxy.cpp), which sets
// VK_ADD_LAYER_PATH=<game> and VK_INSTANCE_LAYERS=VK_LAYER_reticulayer for the game process (and writes the
// layer manifest there). The DLL sits next to Sims.exe and stays a pure pass-through in any other process.
//
// 1. Probe: it records which sampler (filter / address mode), which game shader (#00..#32, see
//    known_shaders.h) and which texture sizes each draw uses, plus blits and image copies, and writes:
//      reticulayer\reticulayer.log          events (instance, device, samplers, pipelines, swapchain)
//      reticulayer\reticulayer_summary.txt  aggregated draw table, rewritten periodically and at exit
//
// 2. Filter override (reticulayer.ini next to the DLL: [filter]: enabled; every feature runs with the built-in
//    defaults kDef... (the test harness switches them in [test], see Ini); Ctrl+F11 toggles in game):
//    - sprite twins (smooth=, outline, FSR, alpha, seam and hole marks): the game's fragment shader is patched
//      (spvpatch.h) and a twin pipeline bound in place of the game's.
//    - #15 upscale (upscale=) and the world twin: the 1:1 world copy with the edge filters (edge_aa, edge_depth,
//      edge_crease, seam_blend, hole_fill) and their compute passes (flags, products, mask).
//    - text redraw (text_redraw=, textredraw.h): magnified text drawn again from fonts.
//    - panel scale (panel_scale=): small UI render targets rendered at the UI scale into twins.
//    - sprite cache (sprite_cache=): the #26 objects' patched shader worked out once per texture.
//    - debug: the Ctrl+F9 log sequence, gpu_timing=, frame_stats=.
//    Game handles are never modified; the layer binds its own twins and copies instead. Exceptions: dualSrcBlend is
//    added to the device features for seam_blend / hole_fill (written into the game's own VkPhysicalDeviceFeatures2
//    when its chain has one).
//
// One translation unit: this file holds the hooks; the rl_*.h parts it includes below hold the rest (TECHNICAL.md,
// "Build and test", lists them).

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <intrin.h>
#include <smmintrin.h>
#pragma comment(lib, "user32.lib")
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "known_shaders.h"
#include "spvpatch.h"
#include "textredraw.h"
#include "picredraw.h"
#include "catalog.h"

#include "rl_layer.h"
#include "rl_outdir.h"
#include "rl_core.h"
#include "rl_config.h"
#include "rl_summary.h"
#include "rl_sets.h"
#include "rl_vertex.h"
#include "rl_gputiming.h"
#include "rl_text.h"
#include "rl_edge.h"
#include "rl_spcache.h"
#include "rl_panel.h"
#include "rl_debug.h"

// binds ds at set si in place of the game's set (with the game's dynamic offsets) and records it as bound
static void BindSetAt(DeviceData* dd, VkCommandBuffer cb, CbState& s, uint32_t si, VkDescriptorSet ds) {
    dd->CmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, (VkPipelineLayout)s.layouts[si], si, 1, &ds,
                              (uint32_t)s.dyn[si].size(), s.dyn[si].empty() ? nullptr : s.dyn[si].data());
    s.actual[si] = (uint64_t)ds;
}

// the pipeline to bind back after a draw with a pipeline of ours: the bound twin, else the game's own
static VkPipeline RestorePipe(const CbState& s) {
    auto at = g_altPipe.find(s.pipe);
    return s.altBound && at != g_altPipe.end() ? at->second : (VkPipeline)s.pipe;
}

static void Rebuild(DeviceData* dd, VkCommandBuffer cb, CbState& s) {
    s.cur.clear();
    s.copy1to1 = false;
    s.texImg = -1;
    s.texHandle = 0;
    int vert = -1, frag = -1;
    uint32_t setCount = 8;
    auto pit = g_pipes.find(s.pipe);
    if (pit != g_pipes.end()) {
        vert = pit->second.vert;
        frag = pit->second.frag;
        setCount = pit->second.setCount;
    }
    // The game's sets, where a shadow set was bound for an earlier draw.
    for (uint32_t si = 0; si < setCount && dd; ++si) {
        if (!s.sets[si] || !s.layouts[si]) continue;
        uint64_t want = s.sets[si];
        if (want != s.actual[si]) BindSetAt(dd, cb, s, si, (VkDescriptorSet)want);
    }
    for (uint32_t si = 0; si < setCount; ++si) {
        if (!s.sets[si]) continue;
        auto sit = g_sets.find(s.sets[si]);
        if (sit == g_sets.end()) continue;
        for (auto& kv : sit->second.b) {
            uint64_t smp = kv.second.sampler;
            if (!smp) {
                auto lit = g_layoutImmutable.find(sit->second.layout);
                if (lit != g_layoutImmutable.end()) {
                    auto bit = lit->second.find(kv.first >> 16);
                    if (bit != lit->second.end()) smp = bit->second;
                }
            }
            if (!smp && !kv.second.view) continue;
            int sid = -2;
            if (smp) {
                auto it = g_samplers.find(smp);
                sid = it == g_samplers.end() ? -1 : it->second.id;
            }
            Stat& st = g_stats[StatKey(frag, vert, si, kv.first, sid, s.tw, s.th, s.swapTarget)];
            auto vit = g_views.find(kv.second.view);
            if (vit != g_views.end()) {
                auto iit = g_images.find(vit->second);
                if (iit != g_images.end()) {
                    const ImageInfo& ii = iit->second;
                    if (s.texImg < 0) {
                        s.texImg = ii.id;
                        s.texHandle = vit->second;
                        s.texW = ii.w;
                        s.texH = ii.h;
                        s.texFmt = (int)ii.fmt;
                        s.texRT = (ii.usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) != 0;
                    }
                    if (st.images.size() < 200000) st.images.insert(vit->second);
                    st.minW = std::min(st.minW, ii.w);
                    st.minH = std::min(st.minH, ii.h);
                    st.maxW = std::max(st.maxW, ii.w);
                    st.maxH = std::max(st.maxH, ii.h);
                    st.formats.insert((int)ii.fmt);
                    if (ii.usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) st.renderTargetSource = true;
                    if (frag == 15 && si == 0 && (ii.usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) && ii.w == s.tw &&
                        ii.h == s.th)
                        s.copy1to1 = true;
                }
            }
            s.cur.push_back(&st);
        }
    }
    if (s.cur.empty()) {
        s.cur.push_back(&g_stats[StatKey(frag, vert, 0, UINT32_MAX, -3, s.tw, s.th, s.swapTarget)]);
    }
    s.dirty = false;
}

// Returns the pipeline to bind for this draw in place of the bound one (world or depth twin, portrait twin, sprite-cache
// read twin, or the game's own pipeline with twin descriptor sets for panel-twin and text-twin reads), else
// VK_NULL_HANDLE; then *restore is the pipeline to bind back after the draw.
static VkPipeline OnDraw(DeviceData* dd, VkCommandBuffer cb, VkPipeline* restore, uint32_t count, bool indexed,
                         uint32_t first) {
    std::lock_guard<std::mutex> l(g_st);
    CbState& s = g_cbs[cb];
    if (s.dirty) Rebuild(dd, cb, s);
    VkPipeline twinPipe = VK_NULL_HANDLE;
    // panel_scale=: a draw that reads a panel image reads its twin (drawn at the UI scale) instead, with the game's
    // pipeline: the twin holds what the game image would, k times larger, so it is shown 1:1. Whether or not the
    // filter override is on (Ctrl+F11): the game image itself is no longer drawn into.
    bool rtRead = false;
    if (g_panelScale && s.texRT && !g_rtImgs.empty()) {
        auto pit = g_pipes.find(s.pipe);
        const uint32_t setCount = pit != g_pipes.end() ? pit->second.setCount : 8;
        uint32_t rk = 0;
        for (uint32_t si = 0; si < setCount && si < 8; ++si) {
            if (!s.sets[si] || !s.layouts[si]) continue;
            auto sit = g_sets.find(s.sets[si]);
            VkDescriptorSet ds = sit == g_sets.end() ? VK_NULL_HANDLE : GetRtShadow(dd, s.sets[si], sit->second, &rk);
            if (!ds) continue;
            BindSetAt(dd, cb, s, si, ds);
            rtRead = true;
        }
        if (rtRead) {
            twinPipe = (VkPipeline)s.pipe;
            *restore = RestorePipe(s);
            s.dirty = true;  // the next draw binds the game's sets again
            ++g_rtReads;
            if (pit != g_pipes.end() && pit->second.frag != 15) ++g_rtForeign;
            float mx = 0, my = 0;
            if (!indexed && pit != g_pipes.end() && MeasureScale(s, pit->second, first, count, &mx, &my)) {
                const float m = mx > 0 ? mx : my;
                const bool off = (mx > 0 && fabsf(mx - QS(rk)) > 0.02f) || (my > 0 && fabsf(my - QS(rk)) > 0.02f);
                if (off) ++g_rtReadsOff;
                uint64_t& seen = g_rtReadScale[(int)lroundf(m * 100)];
                if (!seen++ && g_rtReadScale.size() <= 16) {
                    char b[200];
                    snprintf(b, sizeof b, "panel scale: a twin at %sx is read at %.2fx (%.3f x %.3f) into %ux%u%s%s", QStr(rk).c_str(), m, mx, my,
                             s.tw, s.th, s.rtQ ? " (itself a twin)" : "", off ? ": not 1:1" : "");
                    g_deferLog.push_back(b);
                }
            }
        }
    }
    if (s.rtQ) {  // a pipeline with a fixed viewport cannot be scaled: it draws into the twin's top-left corner
        auto pit = g_pipes.find(s.pipe);
        if (pit != g_pipes.end() && !pit->second.dynViewport) ++g_rtStaticVp;
    }
    // the world twin: the 1:1 copy of a full-size render target into the frame (not the screen): the finished world
    const bool worldCopy = !twinPipe && g_ovOn && s.copy1to1 && !s.swapTarget && (g_worldAnySize || (s.tw >= 1280 && s.th >= 720));
    if (worldCopy && EdgeSkipNow() && g_worldPipe.count(s.pipe)) {
        if (!g_edSkip1xDraws++) {
            char b[120];
            snprintf(b, sizeof b, "edge_skip_1x: the game draws at %.2fx: world copies keep the game's pipeline", g_uiScale);
            g_deferLog.push_back(b);
        }
    } else if (worldCopy) {
        auto it = g_worldPipe.find(s.pipe);
        if (it != g_worldPipe.end()) {
            twinPipe = it->second;
            *restore = RestorePipe(s);
            ++g_worldDraws;
            // edge_depth=: the depth twin, with our depth copy bound at the set after the game's (the game's sets below
            // it stay bound: same set layouts and push constants); a game set at that index is bound again by Rebuild
            auto dt = g_edgeDepth > 0 && s.texHandle ? g_worldDepthPipe.find(s.pipe) : g_worldDepthPipe.end();
            if (dt != g_worldDepthPipe.end()) {
                VkDescriptorSet ds = EdSetFor(s);
                if (ds) {
                    dd->CmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, dt->second.layout, dt->second.set, 1, &ds, 0, nullptr);
                    s.actual[dt->second.set] = (uint64_t)ds;
                    for (uint32_t k = dt->second.set + 1; k < 8; ++k) s.actual[k] = 0;  // may be disturbed: bound again
                    s.dirty = true;
                    twinPipe = dt->second.pipe;
                    ++g_edDraws;
                    g_edMissed = 0;
                } else {
                    ++g_edFallback;
                    if (++g_edMissed <= kEdMissMax) twinPipe = VK_NULL_HANDLE;
                }
            }
        }
    }
    // the upscale twin (bound as the smooth twin) draws pictures; font atlases are text (text_redraw= below)
    bool textDraw = false, portDraw = false;
    // upscale_portraits=: images of the listed sizes take the portrait twin (checked before the text rule)
    if (!twinPipe && g_ovOn && g_portN && s.altBound && s.texImg >= 0) {
        bool hit = false;
        for (int i = 0; i < g_portN && !hit; ++i) hit = s.texW == g_portW[i] && s.texH == g_portH[i];
        auto it = hit ? g_portPipe.find(s.pipe) : g_portPipe.end();
        if (it != g_portPipe.end()) {
            twinPipe = it->second;
            *restore = RestorePipe(s);  // (s.altBound holds here)
            ++g_portDraws;
            portDraw = true;
        }
    }
    // text_redraw=: an atlas outside the size rule (a big font) whose font was matched (copy: any twin) is text too; one not matched
    // yet asks for a twin (the match) when drawn magnified, and keeps its look until then
    // ui_redraw=: a known picture reads its twin the same way (premultiplied: not where straight alpha is blended)
    // (known: whatever its shape, the bars are as wide as an atlas). laid: its twin has only parts of it (pr::Over)
    // icon: a catalog icon (its twin has the game's alpha, so any blending will do)
    bool bigFont = false, bigMaybe = false, known = false, icon = false, picture = false, picFiltered = false, laid = false;
    const bool textShape = s.texW >= g_textMinW && s.texW >= g_textAspect * s.texH;
    if (!twinPipe && g_ovOn && g_redraw && s.altBound && s.texImg >= 0 && !s.texRT && s.texHandle) {
        auto ait = g_atlasSrc.find(s.texHandle);
        icon = ait != g_atlasSrc.end() && ait->second.icon;
        known = icon || (ait != g_atlasSrc.end() && ait->second.pic);
        if (known) {
            auto pit = g_pipes.find(s.pipe);
            laid = !icon && pr::Over(*ait->second.pic);
            picture = bigMaybe = pit != g_pipes.end() && (laid ? pit->second.over : icon || !pit->second.straight);
            picFiltered = true;  // until it reads its twin or proves not magnified
        } else if (!textShape && ait != g_atlasSrc.end() && !ait->second.failed) {
            (ait->second.font ? bigFont : bigMaybe) = true;
        }
    }
    if (!twinPipe && g_ovOn && s.altBound && s.texImg >= 0 && !s.texRT && !known && (textShape || bigFont)) {
        // text: a font atlas drawn by an upscale= shader (the pipeline stays the bound upscale twin unless a twin is read);
        // an image of that shape no font matched (the 512x8 strips, the 800x52 menu bar) is a picture, not text
        auto pit = g_pipes.find(s.pipe);
        const int frag = pit != g_pipes.end() ? pit->second.frag : -1;
        auto ait = s.texHandle ? g_atlasSrc.find(s.texHandle) : g_atlasSrc.end();
        const bool noFont = ait != g_atlasSrc.end() && ait->second.failed;
        if (frag >= 0 && frag < 100 && g_upscale[frag] && !noFont) {
            ++g_textDraws;
            if (bigFont) ++g_bigFontDraws;
            textDraw = true;
        }
    }
    // text_redraw=: a text draw magnified by the UI scale, whole or fractional (measured from its vertices, the position matrix and
    // the viewport) reads the atlas's twin at scale k, with the game's pipeline; a twin not made yet is wanted
    bool twinDraw = false;
    uint32_t twinQ = 0;
    if ((textDraw || bigMaybe) && g_redraw && s.texHandle) {
        auto pit = g_pipes.find(s.pipe);
        if (pit != g_pipes.end()) {
            float mx = 0, my = 0;
            if (!indexed && MeasureScale(s, pit->second, first, count, &mx, &my)) {
                const float m = mx > 0 ? mx : my;
                // whole scales 2-8x and fractional ones from 1.25x (both axes alike within 1%) read a twin at that scale
                const bool even = !(mx > 0 && my > 0 && fabsf(mx - my) >= 0.01f * m);
                const uint32_t q = even ? ScaleQ(m) : 0;
                twinQ = q;
                // a button is drawn in three parts, the middle stretched to the length of its text: a picture's stretched
                // part reads the twin of its even ones if one axis has their scale
                static uint32_t picQ = 0;
                if (picture && q) picQ = q;
                else if (picture && !even && (ScaleQ(mx) == picQ || ScaleQ(my) == picQ)) twinQ = picQ;
                if (m < kMinScale) picFiltered = false;
                // the UI scale is taken only from text drawn straight into a full-size target: text inside a panel
                // twin (panel_scale=) is magnified by the twin's own scale and would only confirm it. An atlas not
                // matched yet (bigMaybe) may be no text at all: it only asks for its twin (the match); nor is an image
                // stretched on one axis (q alone cannot tell: it is 0 at 1x too)
                if (!s.rtQ && textDraw && even) {
                    if (q) g_lastScale = q;
                    if (s.tw >= 1280 && s.th >= 720) g_uiScale = m;
                }
                if (textDraw) ++g_textScaleDraws[(int)lroundf(m * 100)];
                static std::set<int> logged;  // scale x100, + 1 inside a panel twin
                if (textDraw && logged.size() < 16 && logged.insert((int)lroundf(m * 100) * 2 + (s.rtQ ? 1 : 0)).second) {
                    char b[220];
                    snprintf(b, sizeof b, "text redraw: text drawn at %.2fx (%.3f x %.3f) into %ux%u%s: %s", m, mx, my, s.tw, s.th,
                             s.rtQ ? " (inside a panel twin)" : "",
                             q ? "twins at that scale" : m < kMinScale ? "not magnified, the game's text stays"
                                                                       : "no twin at that scale, the upscale twin stays");
                    g_deferLog.push_back(b);
                }
            }
        }
        if (twinQ && !UsableTwin(s.texHandle, twinQ, cb)) {
            auto ait = g_atlasSrc.find(s.texHandle);
            if (ait != g_atlasSrc.end() && !ait->second.failed && (!icon || IconReady(ait->second, twinQ)) &&
                ait->second.tried.insert(twinQ).second) {
                g_twinWant.emplace_back(s.texHandle, twinQ);
            }
            if (textDraw) ++g_textNoTwinWait;
            twinQ = 0;
        }
        const uint32_t setCount = pit != g_pipes.end() ? pit->second.setCount : 8;
        for (uint32_t si = 0; twinQ && si < setCount && si < 8; ++si) {
            if (!s.sets[si] || !s.layouts[si]) continue;
            auto sit = g_sets.find(s.sets[si]);
            VkDescriptorSet ds = sit == g_sets.end() ? VK_NULL_HANDLE : GetTwinShadow(dd, s.sets[si], sit->second, twinQ, cb);
            if (!ds) continue;
            // the filtered picture first, under the parts (measured, so not indexed; the game's 2D draws have one instance)
            if (laid && !twinDraw) dd->CmdDraw(cb, count, 1, first, 0);
            BindSetAt(dd, cb, s, si, ds);
            twinDraw = true;
        }
        if (twinQ && !twinDraw && textDraw) ++g_textNoTwinSet;
        if (twinDraw) {
            *restore = RestorePipe(s);
            twinPipe = (VkPipeline)s.pipe;
            s.dirty = true;  // the next draw binds the game's sets again
            if (icon) IconReady(g_atlasSrc[s.texHandle], twinQ);  // (shown: kept)
            if (picture) {
                ++g_picDraws;
                picFiltered = false;
            } else {
                ++g_twinDraws;
                ++g_twinDrawsAt[twinQ];
            }
        }
    }
    if (picFiltered) ++g_picFiltered;
    // sprite_cache=: a sprite draw into the world at a whole scale with phase 0 reads its copy (the read twin, our
    // copies of sets 0 and 1; floors: set 0); a copy not made yet is asked for, and the draw keeps the patched twin
    if (!twinPipe && g_ovOn && g_spCache && s.altBound && !s.rtQ && s.texHandle && s.texW && s.texH && s.tw >= 1280 && s.th >= 720) {
        auto pit = g_pipes.find(s.pipe);
        const int kind = pit != g_pipes.end() ? SpKindOf(pit->second.frag) : -1;
        auto rpit = kind >= 0 ? g_spReadPipe.find(s.pipe) : g_spReadPipe.end();
        if (rpit != g_spReadPipe.end()) {
            const double t0 = SpNowMs();
            ++g_spDrawsN;
            int why = kSpShape;
            if (g_spViewFrame != g_frames) {  // a new frame: was the last one off scale?
                if (g_spViewFrame != ~0ull && (g_spViewFail || g_spViewOk)) g_spViewBad = g_spViewFail >= 8 && !g_spViewOk;  // (a frame that read nothing keeps it)
                g_spViewFrame = g_frames, g_spViewFail = g_spViewOk = 0;
            }
            const bool look = !indexed && !(g_spViewBad && g_frames % 30) && !(g_spViewFail >= 8 && !g_spViewOk);
            const uint32_t k = look ? SpDrawScale(s, pit->second, first, count, &why) : 0;
            if (!look && !indexed) why = kSpView;
            if (look) {
                if (k || why == kSpPhase || why == kSpRange) ++g_spViewOk;
                else if (why == kSpScale) ++g_spViewFail;
            }
            const uint64_t dep = k && kind != kSpFloor ? SpSetImage(s, 1) : 0;
            const bool go = k && (dep || kind == kSpFloor);
            if (k && !go) why = kSpNoDepth;
            if (SpCopy* c = go ? SpFind(dd, cb, s, SpKey(s.texHandle, dep, k, (SpKind)kind), &why) : nullptr) {
                for (uint32_t si = 0; si < c->n; ++si) BindSetAt(dd, cb, s, si, c->rdDs[si]);
                s.dirty = true;  // the next draw binds the game's sets again
                twinPipe = rpit->second;
                *restore = RestorePipe(s);  // (s.altBound holds here)
                ++g_spReads, ++g_spReadsTotal;
            } else {
                ++g_spSkip[why];
            }
            g_spCpuDraw += SpNowMs() - t0;
        }
    }
    // picture_cache=: a picture at a whole scale with phase 0 reads its enlarged copy, with the game's pipeline
    if (!twinPipe && g_ovOn && g_picCache && s.altBound && !s.rtQ && !textDraw && !picture && !indexed && !s.texRT && s.texHandle &&
        (uint64_t)s.texW * s.texH >= kPicMin && s.tw >= 1280 && s.th >= 720) {
        auto pit = g_pipes.find(s.pipe);
        const int frag = pit != g_pipes.end() ? pit->second.frag : -1;
        int why = 0;
        const uint32_t k = frag >= 0 && frag < 100 && g_upscale[frag] ? SpDrawScale(s, pit->second, first, count, &why) : 0;
        if (SpCopy* c = k ? SpFind(dd, cb, s, SpKey(s.texHandle, 0, k, pit->second.straight ? kSpStraight : kSpPremul), &why) : nullptr) {
            BindSetAt(dd, cb, s, 0, c->rdDs[0]);
            s.dirty = true;  // the next draw binds the game's sets again
            twinPipe = (VkPipeline)s.pipe;
            *restore = RestorePipe(s);
            ++g_picCopyReads, ++g_spReadsTotal;
        }
    }
    if (s.gtSlot >= 0) {  // gpu_timing=: what this draw is
        auto gp = g_pipes.find(s.pipe);
        const int frag = gp != g_pipes.end() && gp->second.frag >= 0 && gp->second.frag < 255 ? gp->second.frag : 255;
        const bool world = s.copy1to1 && !s.swapTarget && (g_worldAnySize || (s.tw >= 1280 && s.th >= 720));
        const uint32_t kind = s.swapTarget && s.copy1to1 ? kGtScreen : world ? kGtWorld : textDraw ? kGtText : portDraw ? kGtPortrait
                              : (s.altBound || twinPipe) ? kGtTwin : kGtGame;
        s.gtLabel = kind << 8 | (uint32_t)frag;
    }
    for (Stat* st : s.cur) ++st->draws;
    ++g_draws;
    if (s.altBound) ++g_smoothDraws;
    if (g_seqActive) {
        auto pit = g_pipes.find(s.pipe);
        char k[224];
        snprintf(k, sizeof k, "P%d #%02d%s tex I%d %ux%u %s%s%s %s%u", pit != g_pipes.end() ? pit->second.id : -1,
                 pit != g_pipes.end() ? pit->second.frag : -1, s.altBound ? " (twin)" : "", s.texImg, s.texW, s.texH,
                 FormatName(s.texFmt) ? FormatName(s.texFmt) : "fmt?",
                 s.texRT ? " RT" : "", textDraw ? (twinDraw ? " (text twin)" : " (text)") : portDraw ? " (portrait)" : picture && twinDraw ? " (picture twin)" : twinPipe && !s.swapTarget ? " (world copy)" : "",
                 indexed ? "i" : "v", count);
        if (s.seqKey != k) {
            SeqFlush(cb, s);
            s.seqKey = k;
        }
        ++s.seqCount;
        // Ctrl+F9 log: the vertices of text draws and panel-twin reads (first 48 per logged frame, non-indexed)
        if ((textDraw || s.texRT) && !indexed && pit != g_pipes.end() && g_vdumps < 48 && g_seqLines.size() < 20000) {
            ++g_vdumps;
            SeqFlush(cb, s);
            g_seqLines.push_back("vdump cb" + std::to_string(SeqCbNo(cb)) + " " + VertexDump(s, pit->second, first, count));
        }
    }
    return twinPipe;
}

// ---------------------------------------------------------------------------------------------
// Device-level intercepts
// ---------------------------------------------------------------------------------------------
static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkCreateSampler(VkDevice device, const VkSamplerCreateInfo* ci,
                                                           const VkAllocationCallbacks* a, VkSampler* p) {
    VkResult r = Dev(device)->CreateSampler(device, ci, a, p);
    if (r == VK_SUCCESS) {
        SamplerInfo s{};
        {
            std::lock_guard<std::mutex> l(g_st);
            s.id = g_nextSampler++;
            s.mag = ci->magFilter;
            s.min = ci->minFilter;
            s.mip = ci->mipmapMode;
            s.u = ci->addressModeU;
            s.v = ci->addressModeV;
            s.w = ci->addressModeW;
            s.aniso = ci->anisotropyEnable;
            s.maxAniso = ci->maxAnisotropy;
            s.minLod = ci->minLod;
            s.maxLod = ci->maxLod;
            s.bias = ci->mipLodBias;
            s.unnorm = ci->unnormalizedCoordinates;
            g_samplers[(uint64_t)*p] = s;
        }
        Log("vkCreateSampler: %s", SamplerText(s).c_str());
    }
    return r;
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkDestroySampler(VkDevice device, VkSampler sampler,
                                                        const VkAllocationCallbacks* a) {
    DeviceData* dd = Dev(device);
    {
        std::lock_guard<std::mutex> l(g_st);
        g_samplers.erase((uint64_t)sampler);
    }
    dd->DestroySampler(device, sampler, a);
}

static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkCreateShaderModule(VkDevice device, const VkShaderModuleCreateInfo* ci,
                                                                const VkAllocationCallbacks* a, VkShaderModule* p) {
    VkResult r = Dev(device)->CreateShaderModule(device, ci, a, p);
    if (r == VK_SUCCESS) {
        uint64_t h = Fnv1a(ci->pCode, ci->codeSize);
        int idx = -1;
        for (const KnownShader& k : kKnownShaders)
            if (k.size == ci->codeSize && k.hash == h) idx = k.index;
        bool dump = false;
        {
            std::lock_guard<std::mutex> l(g_st);
            if (idx < 0) {
                idx = g_nextUnknownShader++;
                char b[96];
                snprintf(b, sizeof b, "u%02d: %u bytes, fnv 0x%016llX", idx - 100, (unsigned)ci->codeSize,
                         (unsigned long long)h);
                g_unknownShaders.push_back(b);
                dump = true;
            }
            g_modules[(uint64_t)*p] = idx;
            if (idx < kShaders) g_shaderSeen[idx] = true;
        }
        if (dump) {
            wchar_t name[64];
            swprintf(name, 64, L"\\shader_u%02d.spv", idx - 100);
            CreateDirectoryW(g_outDir.c_str(), nullptr);
            FILE* f = nullptr;
            _wfopen_s(&f, (g_outDir + name).c_str(), L"wb");
            if (f) {
                fwrite(ci->pCode, 1, ci->codeSize, f);
                fclose(f);
            }
            Log("vkCreateShaderModule: UNKNOWN module u%02d (%u bytes, fnv 0x%016llX), dumped", idx - 100,
                (unsigned)ci->codeSize, (unsigned long long)h);
        } else {
            Log("vkCreateShaderModule: #%02d (%s, %u bytes)", idx, kKnownShaders[idx].stage, (unsigned)ci->codeSize);
        }
        // the world twin of #15 (bound only for the 1:1 copy of the world into the frame, see OnDraw): edge_aa
        if (idx == 15 && g_edgeAA > 0) {
            std::vector<uint32_t> bc(ci->pCode, ci->pCode + ci->codeSize / 4);
            spvpatch::Rule br;
            br.seamSnap = (g_seamAny || g_holeAny) && g_dualSrc;
            br.holeFill = g_holeAny && g_dualSrc;
            br.edgeAA = true;
            br.edgeAAStrength = g_edgeAA;
            br.eaC0 = kEaShape[0];
            br.eaC1 = kEaShape[1];
            br.eaE0 = kEaShape[2];
            br.eaE1 = kEaShape[3];
            br.eaEnergy = g_eaEnergy;
            char what[160];
            unsigned wex = 0;
            int n = spvpatch::PatchSmooth(bc, 0, 0, br, nullptr, nullptr, nullptr, nullptr, &wex);
            snprintf(what, sizeof what, "edge AA %g%s", br.edgeAAStrength,
                     !br.eaEnergy ? "" : wex & spvpatch::kExEaEnergy ? ", energy-weighted" : ", energy weighting NOT applied");
            VkResult bv = VK_ERROR_UNKNOWN;
            if (n > 0) {
                VkShaderModuleCreateInfo bci = *ci;
                bci.codeSize = bc.size() * 4;
                bci.pCode = bc.data();
                VkShaderModule m = VK_NULL_HANDLE;
                bv = Dev(device)->CreateShaderModule(device, &bci, nullptr, &m);
                if (bv == VK_SUCCESS) {
                    std::lock_guard<std::mutex> l(g_st);
                    g_worldModule[(uint64_t)*p] = m;
                    // edge_depth=: the depth twin's module is made per pipeline (its set index is the layout's set count)
                    if (g_edgeDepth > 0) g_worldSrc[(uint64_t)*p] = WorldSrc{std::vector<uint32_t>(ci->pCode, ci->pCode + ci->codeSize / 4), br};
                }
            }
            LogC("world: %s %s (%s; fnv %016llX)", ShaderName(idx).c_str(),
                n <= 0 ? "NOT patched (no plain read of set 0 binding 0)" : bv == VK_SUCCESS ? "patched, module created" : "patched, module FAILED",
                what, (unsigned long long)Fnv1a(bc.data(), bc.size() * 4));
        }
        // upscale=: twins v0 premultiplied, v1 straight alpha (in place of smooth=); upscale_portraits=: v2, v3
        // likewise, with their own sharpen and soft
        if (idx >= 0 && idx < 100 && g_upscale[idx]) {
            VkShaderModule made[4] = {};
            char state[4][128] = {};
            for (int v = 0; v < 4; ++v) {
                const bool port = v >= 2;
                if (port && !g_portN) continue;
                const float vSoft = port ? g_portSoft : g_upscaleSoft;
                std::vector<uint32_t> uc(ci->pCode, ci->pCode + ci->codeSize / 4);
                spvpatch::Rule ur;
                ur.picture = true;
                ur.pictureStraight = (v & 1) != 0;
                ur.pictureGate = 1.0f / kUpscaleMin;
                ur.fsrSharp = port ? g_portSharp : g_upscaleSharp;
                ur.pictureSoft = vSoft;
                ur.pictureBranch = g_upscaleBranch;
                unsigned ex = 0;
                int n = spvpatch::PatchSmooth(uc, 0, 0, ur, nullptr, nullptr, nullptr, nullptr, &ex);
                VkResult uv = VK_ERROR_UNKNOWN;
                if (n > 0) {
                    VkShaderModuleCreateInfo uci = *ci;
                    uci.codeSize = uc.size() * 4;
                    uci.pCode = uc.data();
                    uv = Dev(device)->CreateShaderModule(device, &uci, nullptr, &made[v]);
                }
                snprintf(state[v], sizeof state[v], "%s %s%s%s (%u bytes, fnv %016llX)", v & 1 ? "straight" : "premultiplied",
                         n <= 0 ? "NOT patched" : uv == VK_SUCCESS ? "created" : "FAILED",
                         vSoft <= 0 || n <= 0 ? "" : ex & spvpatch::kExUpSoft ? ", soft" : ", soft NOT applied",
                         !g_upscaleBranch || n <= 0 ? "" : ex & spvpatch::kExUpBranch ? ", branch" : ", branch NOT applied", (unsigned)(uc.size() * 4),
                         (unsigned long long)Fnv1a(uc.data(), uc.size() * 4));
            }
            {
                std::lock_guard<std::mutex> l(g_st);
                if (made[0]) g_smoothModule[(uint64_t)*p] = made[0];
                if (made[1]) g_straightModule[(uint64_t)*p] = made[1];
                if (made[2]) g_portModule[(uint64_t)*p] = made[2];
                if (made[3]) g_portStraightModule[(uint64_t)*p] = made[3];
            }
            LogC("upscale: %s from %gx: %s, %s", ShaderName(idx).c_str(), kUpscaleMin, state[0], state[1]);
            if (g_portN)
                LogC("upscale portraits: %s: %s, %s", ShaderName(idx).c_str(), state[2], state[3]);
            return r;
        }
        std::vector<uint32_t> code;
        int sites = 0;
        const char* outlineState = "";
        const char* endState = "";
        const char* fsrState = "";
        std::string extraState;
        bool seamMarked = false;
        // "smooth" targets: a patched twin of this module, used by twin pipelines while the override is on.
        // Rules mirror each game shader's own discard tests, so texels it throws away add no colour:
        //   #21, #23: discard if colour.a <= 0   (#23: speech bubbles and their icons)
        //   #22: discard if mask (set 1).r <= 0.05 or colour.a <= 0   (colour and mask align texel for texel)
        //   #26, #27, #28: discard if colour.a * vertex alpha < 0.25 or depth (set 1).r >= 1.0
        //   #31 (terrain): discard if colour.a <= 0 or its R8_UINT texture (set 1) % 256 == 255
        for (const FilterTarget& t : g_targets) {
            if (t.frag != idx) continue;
            if (code.empty()) code.assign(ci->pCode, ci->pCode + ci->codeSize / 4);
            spvpatch::Rule rule;
            if (idx == 22 && t.set == 0 && t.binding == 0) {
                rule.maskSet = 1;
                rule.maskBinding = 0;
                rule.maskGreater = true;
                rule.maskValue = 0.05f;
                rule.colourInMaskArea = true;
            } else if ((idx == 26 || idx == 27 || idx == 28) && t.set == 0 && t.binding == 0) {
                rule.alphaMin = 0.25f;
                rule.alphaInclusive = true;
                rule.maskSet = 1;
                rule.maskBinding = 0;
                rule.maskGreater = false;
                rule.maskValue = 1.0f;
            } else if (idx == 31 && t.set == 0 && t.binding == 0) {
                rule.maskSet = 1;
                rule.maskBinding = 0;
                rule.maskUint = true;
                rule.maskMod = 256;
                rule.maskNot = 255;
            }
            rule.soften = g_soften[idx];
            rule.outline = g_outline[idx] || rule.soften;
            rule.softBiasPx = g_softBiasPx;
            rule.softBiasAbs = g_softBiasAbs;
            if (g_endBias[idx]) {
                rule.endBiasPx = g_endBiasPx;
                rule.endBiasAbs = g_endBiasAbs;
            }
            rule.fsr = g_fsr[idx];
            rule.fsrSharp = rule.fsr ? g_spriteSharp : 0;
            rule.outlineGauss = rule.fsr && rule.soften ? g_wallGauss : 0;
            rule.fsrCoherence = g_fsrCoherence[idx];
            rule.fsrAlpha = g_fsrAlpha[idx];
            rule.cornerAlpha = g_cornerAlpha[idx];
            rule.seamMark = g_seamMark[idx] && g_edgeDepth > 0 && g_dualSrc;
            rule.holeMark = g_holeMark[idx] && g_edgeDepth > 0 && g_dualSrc;
            rule.tieBias = g_spCache && SpKindOf(idx) >= 0;  // the twin, the bake and the read alike
            rule.opaqueTol = rule.tieBias || rule.cornerAlpha;
            rule.quick = g_quick;
            bool outlined = false, biased = false, endBiased = false, fsrDone = false;
            unsigned extra = 0;
            sites += spvpatch::PatchSmooth(code, t.set, t.binding, rule, &outlined, &biased, &endBiased, &fsrDone, &extra);
            // sprite_cache=: the bake variant (the same patch, writing the copy) and the read variant (the game's shader with
            // the mark tail where the twin marks)
            if (g_spCache && SpKindOf(idx) >= 0 && t.set == 0 && t.binding == 0) {
                std::vector<uint32_t> bk(ci->pCode, ci->pCode + ci->codeSize / 4), rd = bk;
                spvpatch::Rule br = rule;
                br.spBake = true;
                unsigned bx = 0;
                bool bo = false;
                const int bn = spvpatch::PatchSmooth(bk, t.set, t.binding, br, &bo, nullptr, nullptr, nullptr, &bx);
                const bool marks = (extra & (spvpatch::kExSeamMark | spvpatch::kExHoleMark)) != 0;
                const bool rdOk = marks ? spvpatch::PatchSpriteRead(rd, rule, (extra & spvpatch::kExHoleMark) != 0) : !rule.soften;
                const char* st = !outlined ? "NOT made (the twin has no outline)" : bn <= 0 || !bo || !(bx & spvpatch::kExSpBake) ? "NOT made (bake not patched)"
                                 : !rdOk ? "NOT made (read variant not patched)" : nullptr;
                VkShaderModule bm = VK_NULL_HANDLE, rm = VK_NULL_HANDLE;
                if (!st) {
                    VkShaderModuleCreateInfo m1 = *ci;
                    m1.codeSize = bk.size() * 4;
                    m1.pCode = bk.data();
                    VkShaderModuleCreateInfo m2 = *ci;
                    m2.codeSize = rd.size() * 4;
                    m2.pCode = rd.data();
                    if (Dev(device)->CreateShaderModule(device, &m1, nullptr, &bm) != VK_SUCCESS) bm = VK_NULL_HANDLE;
                    if (Dev(device)->CreateShaderModule(device, &m2, nullptr, &rm) != VK_SUCCESS) rm = VK_NULL_HANDLE;
                    if (!bm || !rm) {
                        if (bm) Dev(device)->DestroyShaderModule(device, bm, nullptr);
                        if (rm) Dev(device)->DestroyShaderModule(device, rm, nullptr);
                        st = "NOT made (module failed)";
                    }
                }
                if (!st) {
                    std::lock_guard<std::mutex> l(g_st);
                    g_spBakeModule[(uint64_t)*p] = bm;
                    g_spReadModule[(uint64_t)*p] = rm;
                    if (marks) g_spReadMarks.insert((uint64_t)rm);
                }
                Log("sprite cache: %s bake and read variants %s (bake %u bytes, fnv %016llX; read %u bytes%s, fnv %016llX)", ShaderName(idx).c_str(),
                    st ? st : "made", (unsigned)(bk.size() * 4), (unsigned long long)Fnv1a(bk.data(), bk.size() * 4), (unsigned)(rd.size() * 4),
                    !marks ? ", no marks"
                    : !(extra & spvpatch::kExHoleMark) ? ", seam mark tail"
                    : extra & spvpatch::kExSeamMark ? ", seam and hole mark tail" : ", hole mark tail", (unsigned long long)Fnv1a(rd.data(), rd.size() * 4));
            }
            if (rule.fsr) fsrState = !fsrDone ? ", FSR 1 NOT applied (needs outline)" : rule.fsrSharp > 0 ? ", FSR 1, sharpen" : ", FSR 1";
            extraState.clear();
            if (rule.quick) extraState += extra & spvpatch::kExQuick ? ", short ways" : ", short ways NOT applied (needs outline and fsr)";
            if (g_fsrCoherence[idx]) extraState += extra & spvpatch::kExCoherence ? ", coherence" : ", coherence NOT applied (needs fsr)";
            if (g_wallGauss > 0 && rule.soften) extraState += extra & spvpatch::kExGauss ? ", wall gauss" : ", wall gauss NOT applied (needs fsr)";
            if (g_fsrAlpha[idx]) extraState += extra & spvpatch::kExEasuAlpha ? ", EASU alpha" : ", EASU alpha NOT applied (needs outline and fsr)";
            if (g_cornerAlpha[idx] && !(g_fsrAlpha[idx] && (extra & spvpatch::kExEasuAlpha)))
                extraState += extra & spvpatch::kExCornerAlpha ? ", corner alpha" : ", corner alpha NOT applied (needs outline)";
            if (rule.seamMark) {
                seamMarked = (extra & spvpatch::kExSeamMark) != 0;
                extraState += seamMarked ? ", seam marks" : ", seam marks NOT applied (needs outline and its colour stores in one block)";
            }
            if (rule.holeMark) {
                const bool holeMarked = (extra & spvpatch::kExHoleMark) != 0;
                seamMarked |= holeMarked;
                extraState += holeMarked ? ", hole marks" : ", hole marks NOT applied (needs outline and its colour stores in one block)";
            }
            if (g_endBias[idx])
                endState = !rule.outline ? ", end bias NOT applied (needs outline)"
                           : endBiased   ? ", end bias"
                                         : ", end bias NOT applied (no single FragDepth store)";
            if (rule.outline)
                outlineState = !outlined    ? ", outline NOT applied (unexpected shader layout)"
                               : !rule.soften ? ", outline"
                               : biased       ? ", outline, soft edges, depth bias"
                                              : ", outline, soft edges, depth bias NOT applied (no single FragDepth store)";
        }
        if (sites > 0) {
            VkShaderModuleCreateInfo pci = *ci;
            pci.codeSize = code.size() * 4;
            pci.pCode = code.data();
            VkShaderModule twin = VK_NULL_HANDLE;
            VkResult pr = Dev(device)->CreateShaderModule(device, &pci, nullptr, &twin);
            if (pr == VK_SUCCESS) {
                std::lock_guard<std::mutex> l(g_st);
                g_smoothModule[(uint64_t)*p] = twin;
                if (seamMarked) g_seamModules[(uint64_t)twin] = true;
            }
            Log("smooth: patched %s, %d texture read(s), %u -> %u bytes (fnv %016llX), module %s%s%s%s%s", ShaderName(idx).c_str(), sites,
                (unsigned)ci->codeSize, (unsigned)pci.codeSize, (unsigned long long)Fnv1a(pci.pCode, pci.codeSize),
                pr == VK_SUCCESS ? "created" : "FAILED", outlineState, endState, fsrState, extraState.c_str());
        } else if (!code.empty()) {
            LogC("smooth: %s has no plain texture read of the configured slot; left alone", ShaderName(idx).c_str());
        }
    }
    return r;
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkDestroyShaderModule(VkDevice device, VkShaderModule m,
                                                             const VkAllocationCallbacks* a) {
    DeviceData* dd = Dev(device);
    VkShaderModule twin, straight, worldM;
    {
        std::lock_guard<std::mutex> l(g_st);
        twin = Take(g_smoothModule, (uint64_t)m);
        if (twin) g_seamModules.erase((uint64_t)twin);
        straight = Take(g_straightModule, (uint64_t)m);
        worldM = Take(g_worldModule, (uint64_t)m);
        g_worldSrc.erase((uint64_t)m);
        for (auto* tm : {&g_spBakeModule, &g_spReadModule})  // sprite_cache=: its variants (pipelines made from them stay)
            if (VkShaderModule v = Take(*tm, (uint64_t)m)) {
                g_spReadMarks.erase((uint64_t)v);
                dd->DestroyShaderModule(device, v, nullptr);
            }
        for (auto* tm : {&g_portModule, &g_portStraightModule})
            if (VkShaderModule v = Take(*tm, (uint64_t)m)) dd->DestroyShaderModule(device, v, nullptr);
    }
    if (twin) dd->DestroyShaderModule(device, twin, nullptr);
    if (straight) dd->DestroyShaderModule(device, straight, nullptr);
    if (worldM) dd->DestroyShaderModule(device, worldM, nullptr);
    dd->DestroyShaderModule(device, m, a);
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkDestroyPipeline(VkDevice device, VkPipeline p, const VkAllocationCallbacks* a) {
    DeviceData* dd = Dev(device);
    VkPipeline alt, worldP;
    {
        std::lock_guard<std::mutex> l(g_st);
        alt = Take(g_altPipe, (uint64_t)p);
        worldP = Take(g_worldPipe, (uint64_t)p);
        if (VkPipeline v = Take(g_worldDepthPipe, (uint64_t)p).pipe) dd->DestroyPipeline(device, v, nullptr);
        for (auto* pm : {&g_portPipe, &g_spReadPipe})
            if (VkPipeline v = Take(*pm, (uint64_t)p)) dd->DestroyPipeline(device, v, nullptr);
    }
    if (alt) dd->DestroyPipeline(device, alt, nullptr);
    if (worldP) dd->DestroyPipeline(device, worldP, nullptr);
    dd->DestroyPipeline(device, p, a);
}

static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkCreateGraphicsPipelines(VkDevice device, VkPipelineCache cache,
                                                                     uint32_t count,
                                                                     const VkGraphicsPipelineCreateInfo* ci,
                                                                     const VkAllocationCallbacks* a, VkPipeline* p) {
    VkResult r = Dev(device)->CreateGraphicsPipelines(device, cache, count, ci, a, p);
    if (r == VK_SUCCESS || r == VK_PIPELINE_COMPILE_REQUIRED) {
        for (uint32_t i = 0; i < count; ++i) {
            if (!p[i]) continue;
            PipeInfo pi{0, -2, -2, 8, {}};
            {
                std::lock_guard<std::mutex> l(g_st);
                pi.id = g_nextPipe++;
                pi.straight = StraightBlend(ci[i]);
                pi.over = OverBlend(ci[i]);
                auto lit = g_plInfo.find((uint64_t)ci[i].layout);
                if (lit != g_plInfo.end()) pi.setCount = std::min<uint32_t>((uint32_t)lit->second.sets.size(), 8);
                for (uint32_t s = 0; s < ci[i].stageCount; ++s) {
                    const VkPipelineShaderStageCreateInfo& st = ci[i].pStages[s];
                    auto it = g_modules.find((uint64_t)st.module);
                    int idx = it == g_modules.end() ? -1 : it->second;
                    if (st.stage == VK_SHADER_STAGE_VERTEX_BIT) pi.vert = idx;
                    if (st.stage == VK_SHADER_STAGE_FRAGMENT_BIT) pi.frag = idx;
                }
                if (const VkPipelineVertexInputStateCreateInfo* vi = ci[i].pVertexInputState) {
                    for (uint32_t b = 0; b < vi->vertexBindingDescriptionCount; ++b)
                        if (vi->pVertexBindingDescriptions[b].binding == 0) pi.vStride = vi->pVertexBindingDescriptions[b].stride;
                    for (uint32_t a = 0; a < vi->vertexAttributeDescriptionCount && pi.vaN < 6; ++a) {
                        const VkVertexInputAttributeDescription& ad = vi->pVertexAttributeDescriptions[a];
                        if (ad.binding != 0) continue;
                        pi.vaLoc[pi.vaN] = ad.location;
                        pi.vaFmt[pi.vaN] = ad.format;
                        pi.vaOff[pi.vaN++] = ad.offset;
                    }
                }
                if (const VkPipelineDynamicStateCreateInfo* dy = ci[i].pDynamicState)
                    for (uint32_t d = 0; d < dy->dynamicStateCount; ++d)
                        pi.dynViewport |= dy->pDynamicStates[d] == VK_DYNAMIC_STATE_VIEWPORT;
                if (ci[i].pViewportState && ci[i].pViewportState->viewportCount && ci[i].pViewportState->pViewports) {
                    pi.vp = ci[i].pViewportState->pViewports[0];
                    pi.hasViewport = true;
                }
                g_pipes[(uint64_t)p[i]] = pi;
            }
            // Twin pipeline with the patched fragment shader, for "smooth" targets.
            std::vector<VkPipelineShaderStageCreateInfo> stages(ci[i].pStages, ci[i].pStages + ci[i].stageCount);
            bool twin = false, straightTwin = false;
            {
                // upscale=: a pipeline that blends straight alpha takes the straight variant
                const bool straightBlend = StraightBlend(ci[i]);
                std::lock_guard<std::mutex> l(g_st);
                for (auto& st : stages) {
                    if (st.stage != VK_SHADER_STAGE_FRAGMENT_BIT) continue;
                    auto sit = g_straightModule.find((uint64_t)st.module);
                    auto it = g_smoothModule.find((uint64_t)st.module);
                    if (straightBlend && sit != g_straightModule.end()) {
                        st.module = sit->second;
                        twin = straightTwin = true;
                    } else if (it != g_smoothModule.end()) {
                        st.module = it->second;
                        twin = true;
                    }
                }
            }
            const char* twinState = "";
            if (twin) {
                VkGraphicsPipelineCreateInfo tci = TwinCi(ci[i], stages.data());
                // seam_blend: a module with marks writes the true alpha to its second output (Index 1): the blend
                // takes SRC1_ALPHA wherever the game's state reads the source alpha, so the colour blends as before
                VkPipelineColorBlendStateCreateInfo seamCbs{};
                std::vector<VkPipelineColorBlendAttachmentState> seamAtt;
                bool seamTwin = false;
                {
                    std::lock_guard<std::mutex> l(g_st);
                    for (const auto& st : stages)
                        if (st.stage == VK_SHADER_STAGE_FRAGMENT_BIT && g_seamModules.count((uint64_t)st.module)) seamTwin = true;
                }
                if (seamTwin && ci[i].pColorBlendState && ci[i].pColorBlendState->attachmentCount == 1 &&
                    ci[i].pColorBlendState->pAttachments) {
                    seamCbs = *ci[i].pColorBlendState;
                    seamAtt.assign(seamCbs.pAttachments, seamCbs.pAttachments + 1);
                    auto f1 = [](VkBlendFactor f) {
                        return f == VK_BLEND_FACTOR_SRC_ALPHA             ? VK_BLEND_FACTOR_SRC1_ALPHA
                               : f == VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA ? VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA
                                                                          : f;
                    };
                    VkPipelineColorBlendAttachmentState& at = seamAtt[0];
                    at.srcColorBlendFactor = f1(at.srcColorBlendFactor);
                    at.dstColorBlendFactor = f1(at.dstColorBlendFactor);
                    at.srcAlphaBlendFactor = f1(at.srcAlphaBlendFactor);
                    at.dstAlphaBlendFactor = f1(at.dstAlphaBlendFactor);
                    seamCbs.pAttachments = seamAtt.data();
                    tci.pColorBlendState = &seamCbs;
                }
                VkPipeline alt = VK_NULL_HANDLE;
                if (seamTwin && tci.pColorBlendState != &seamCbs) {  // its second output needs the dual-source blend
                    twinState = " (smooth twin NOT made: no dual-source blend state)";
                } else if (Dev(device)->CreateGraphicsPipelines(device, cache, 1, &tci, nullptr, &alt) == VK_SUCCESS && alt) {
                    std::lock_guard<std::mutex> l(g_st);
                    g_altPipe[(uint64_t)p[i]] = alt;
                    twinState = straightTwin ? " (smooth twin created, straight alpha)" : seamTwin ? " (smooth twin created, dual-source blend)" : " (smooth twin created)";
                } else {
                    twinState = " (smooth twin FAILED)";
                }
                // picture_cache=: the bake, once per blending
                if (g_picCache && alt && pi.frag >= 0 && pi.frag < 100 && g_upscale[pi.frag] && !g_spBakePipe[kSpPremul + straightTwin]) {
                    for (const auto& st : stages)
                        if (st.stage == VK_SHADER_STAGE_FRAGMENT_BIT)
                            Log("picture cache: bake pipeline%s %s", straightTwin ? " (straight alpha)" : "",
                                SpMakeBake(Dev(device), ci[i], st.module, straightTwin ? kSpStraight : kSpPremul).c_str());
                }
                // sprite_cache=: the read twin (the game's shader with the mark tail, the twin's state) and, once, the bake
                VkShaderModule rdM = VK_NULL_HANDLE, bkM = VK_NULL_HANDLE;
                bool rdMarks = false, bakeFirst = false;
                if (g_spCache && alt) {
                    std::lock_guard<std::mutex> l(g_st);
                    for (uint32_t s = 0; s < ci[i].stageCount; ++s) {
                        if (ci[i].pStages[s].stage != VK_SHADER_STAGE_FRAGMENT_BIT) continue;
                        auto r1 = g_spReadModule.find((uint64_t)ci[i].pStages[s].module);
                        auto r2 = g_spBakeModule.find((uint64_t)ci[i].pStages[s].module);
                        if (r1 != g_spReadModule.end() && r2 != g_spBakeModule.end()) {
                            rdM = r1->second;
                            bkM = r2->second;
                            rdMarks = g_spReadMarks.count((uint64_t)rdM) != 0;
                        }
                    }
                    if (bkM && !g_spBakeTried[SpKindOf(pi.frag)]) bakeFirst = g_spBakeTried[SpKindOf(pi.frag)] = true;
                }
                if (rdM) {
                    std::vector<VkPipelineShaderStageCreateInfo> rst(ci[i].pStages, ci[i].pStages + ci[i].stageCount);
                    for (auto& s : rst)
                        if (s.stage == VK_SHADER_STAGE_FRAGMENT_BIT) s.module = rdM;
                    VkGraphicsPipelineCreateInfo rci = tci;
                    rci.pStages = rst.data();
                    if (!rdMarks) rci.pColorBlendState = ci[i].pColorBlendState;
                    VkPipeline rp = VK_NULL_HANDLE;
                    const bool blendOk = !rdMarks || tci.pColorBlendState == &seamCbs;
                    const bool ok = blendOk && Dev(device)->CreateGraphicsPipelines(device, cache, 1, &rci, nullptr, &rp) == VK_SUCCESS && rp;
                    if (ok) {
                        std::lock_guard<std::mutex> l(g_st);
                        g_spReadPipe[(uint64_t)p[i]] = rp;
                    }
                    Log("sprite cache: P%d read twin %s", pi.id, ok ? (rdMarks ? "created (dual-source blend)" : "created") : !blendOk ? "NOT made (no dual-source blend state)" : "FAILED");
                }
                if (bakeFirst)
                    Log("sprite cache: #%d bake pipeline %s", pi.frag, SpMakeBake(Dev(device), ci[i], bkM, (SpKind)SpKindOf(pi.frag)).c_str());
            }
            // the world twin: a twin with the world module (same state otherwise), bound per draw by OnDraw
            {
                std::vector<VkPipelineShaderStageCreateInfo> bst(ci[i].pStages, ci[i].pStages + ci[i].stageCount);
                bool has = false;
                uint64_t srcFrag = 0;  // the game's #15 module (edge_depth=)
                {
                    std::lock_guard<std::mutex> l(g_st);
                    for (auto& st : bst) {
                        auto it = g_worldModule.find((uint64_t)st.module);
                        if (st.stage == VK_SHADER_STAGE_FRAGMENT_BIT && it != g_worldModule.end()) {
                            srcFrag = (uint64_t)st.module;
                            st.module = it->second;
                            has = true;
                        }
                    }
                }
                if (has) {
                    VkGraphicsPipelineCreateInfo bci = TwinCi(ci[i], bst.data());
                    VkPipeline bp = VK_NULL_HANDLE;
                    bool ok = Dev(device)->CreateGraphicsPipelines(device, cache, 1, &bci, nullptr, &bp) == VK_SUCCESS && bp;
                    if (ok) {
                        std::lock_guard<std::mutex> l(g_st);
                        g_worldPipe[(uint64_t)p[i]] = bp;
                    }
                    Log("world: P%d twin %s", pi.id, ok ? "created" : "FAILED");
                    if (ok && g_edgeDepth > 0)
                        Log("edge depth: P%d %s", pi.id, MakeDepthTwin(Dev(device), cache, ci[i], bst, srcFrag, (uint64_t)p[i]).c_str());
                }
            }
            // upscale_portraits=: a twin with the portrait module (straight variant for straight-alpha blending),
            // bound per draw by OnDraw for images of the portrait sizes
            if (g_portN) {
                const bool straightBlend = StraightBlend(ci[i]);
                std::vector<VkPipelineShaderStageCreateInfo> tst(ci[i].pStages, ci[i].pStages + ci[i].stageCount);
                bool has = false;
                {
                    std::lock_guard<std::mutex> l(g_st);
                    auto& tm = straightBlend ? g_portStraightModule : g_portModule;
                    for (auto& st : tst) {
                        auto it = tm.find((uint64_t)st.module);
                        if (st.stage == VK_SHADER_STAGE_FRAGMENT_BIT && it != tm.end()) {
                            st.module = it->second;
                            has = true;
                        }
                    }
                }
                if (has) {
                    VkGraphicsPipelineCreateInfo tci = TwinCi(ci[i], tst.data());
                    VkPipeline tp = VK_NULL_HANDLE;
                    bool ok = Dev(device)->CreateGraphicsPipelines(device, cache, 1, &tci, nullptr, &tp) == VK_SUCCESS && tp;
                    if (ok) {
                        std::lock_guard<std::mutex> l(g_st);
                        g_portPipe[(uint64_t)p[i]] = tp;
                    }
                    Log("upscale portraits: P%d twin %s%s", pi.id, ok ? "created" : "FAILED", straightBlend ? " (straight alpha)" : "");
                }
            }
            // Blend / depth / multisample state, to explain how sprite edges are composited.
            char st[200] = "";
            int n = 0;
            const VkPipelineColorBlendStateCreateInfo* cb = ci[i].pColorBlendState;
            if (cb && cb->attachmentCount && cb->pAttachments) {
                const VkPipelineColorBlendAttachmentState& a = cb->pAttachments[0];
                if (a.blendEnable)
                    n += snprintf(st + n, sizeof(st) - n, " blend=c(%d,%d,op%d) a(%d,%d,op%d)", a.srcColorBlendFactor,
                        a.dstColorBlendFactor, a.colorBlendOp, a.srcAlphaBlendFactor, a.dstAlphaBlendFactor, a.alphaBlendOp);
                else
                    n += snprintf(st + n, sizeof(st) - n, " blend=off");
                n += snprintf(st + n, sizeof(st) - n, " mask=%X", a.colorWriteMask);
            }
            const VkPipelineDepthStencilStateCreateInfo* ds = ci[i].pDepthStencilState;
            if (ds && n < (int)sizeof(st))
                n += snprintf(st + n, sizeof(st) - n, " depth=%s%s op%d", ds->depthTestEnable ? "test" : "-",
                    ds->depthWriteEnable ? "+write" : "", ds->depthCompareOp);
            const VkPipelineMultisampleStateCreateInfo* ms = ci[i].pMultisampleState;
            if (ms && n < (int)sizeof(st))
                n += snprintf(st + n, sizeof(st) - n, " samples=%d%s%s", ms->rasterizationSamples,
                    ms->alphaToCoverageEnable ? " a2c" : "", ms->sampleShadingEnable ? " sampleshading" : "");
            if (const VkPipelineDynamicStateCreateInfo* dy = ci[i].pDynamicState)
                for (uint32_t d = 0; d < dy->dynamicStateCount && n < (int)sizeof(st) - 8; ++d)
                    n += snprintf(st + n, sizeof(st) - n, d ? ",%d" : " dyn=%d", dy->pDynamicStates[d]);
            Log("vkCreateGraphicsPipelines: P%d vert %s frag %s sets=%u%s%s", pi.id, ShaderName(pi.vert).c_str(),
                ShaderName(pi.frag).c_str(), pi.setCount, twinState, st);
        }
    }
    return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkCreatePipelineLayout(VkDevice device, const VkPipelineLayoutCreateInfo* ci,
                                                                  const VkAllocationCallbacks* a, VkPipelineLayout* p) {
    VkResult r = Dev(device)->CreatePipelineLayout(device, ci, a, p);
    if (r == VK_SUCCESS) {
        std::lock_guard<std::mutex> l(g_st);
        {  // edge_depth=: the depth twin's layout is built from these (and the set count of its pipelines)
            PlInfo& pl = g_plInfo[(uint64_t)*p];
            pl.sets.assign(ci->pSetLayouts, ci->pSetLayouts + ci->setLayoutCount);
            pl.pc.assign(ci->pPushConstantRanges, ci->pPushConstantRanges + ci->pushConstantRangeCount);
        }
    }
    return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkAllocateCommandBuffers(VkDevice device,
                                                                    const VkCommandBufferAllocateInfo* ai,
                                                                    VkCommandBuffer* p) {
    VkResult r = Dev(device)->AllocateCommandBuffers(device, ai, p);
    if (r == VK_SUCCESS) {
        std::lock_guard<std::mutex> l(g_st);
        for (uint32_t i = 0; i < ai->commandBufferCount; ++i) {
            if (ai->level == VK_COMMAND_BUFFER_LEVEL_SECONDARY)
                g_secondaryCbs.insert(p[i]);
            else
                g_secondaryCbs.erase(p[i]);
            // a reused handle: an upload recorded in the freed buffer never ran (vkFreeCommandBuffers is not seen)
            if (g_redraw) BuryLostTwins([&](const AtlasTwin& t) { return t.uploadCb == p[i]; });
        }
    }
    return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkCreateImage(VkDevice device, const VkImageCreateInfo* ci,
                                                         const VkAllocationCallbacks* a, VkImage* p) {
    VkImageCreateInfo ci2 = *ci;
    ci2.usage = RtReadBackUsage(ci);
    VkResult r = Dev(device)->CreateImage(device, &ci2, a, p);
    if (r == VK_SUCCESS) {
        std::lock_guard<std::mutex> l(g_st);
        ImageInfo ii{g_nextImage++, ci->extent.width, ci->extent.height, ci->format, ci2.usage, false};
        ii.mips = ci->mipLevels;
        ii.layers = ci->arrayLayers;
        ii.samples = ci->samples;
        ii.flags = ci->flags;
        ii.tiling = ci->tiling;
        if (ci->imageType != VK_IMAGE_TYPE_2D || ci->extent.depth != 1) ii.layers = 0;  // never twinned
        g_images[(uint64_t)*p] = ii;
        ++g_imagesCreated;
    }
    return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkCreateImageView(VkDevice device, const VkImageViewCreateInfo* ci,
                                                             const VkAllocationCallbacks* a, VkImageView* p) {
    VkResult r = Dev(device)->CreateImageView(device, ci, a, p);
    if (r == VK_SUCCESS) {
        std::lock_guard<std::mutex> l(g_st);
        g_views[(uint64_t)*p] = (uint64_t)ci->image;
        g_viewFmt[(uint64_t)ci->image] = ci->format;
    }
    return r;
}

// render passes: each attachment's initial and final layout and load op (edge_depth=, panel_scale=), and a log line
static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkCreateRenderPass(VkDevice device, const VkRenderPassCreateInfo* ci,
                                                              const VkAllocationCallbacks* a, VkRenderPass* p) {
    VkResult r = Dev(device)->CreateRenderPass(device, ci, a, p);
    if (r == VK_SUCCESS) {
        {
            std::lock_guard<std::mutex> l(g_st);
            std::vector<VkImageLayout>& il = g_rpInit[(uint64_t)*p];
            std::vector<VkImageLayout>& fl = g_rpFinal[(uint64_t)*p];
            std::vector<VkAttachmentLoadOp>& lo = g_rpLoad[(uint64_t)*p];
            il.clear(), fl.clear(), lo.clear();
            for (uint32_t i = 0; i < ci->attachmentCount; ++i)
                il.push_back(ci->pAttachments[i].initialLayout), fl.push_back(ci->pAttachments[i].finalLayout),
                    lo.push_back(ci->pAttachments[i].loadOp);
        }
        static int no = 0;
        std::string s;
        for (uint32_t i = 0; i < ci->attachmentCount; ++i) {
            const VkAttachmentDescription& d = ci->pAttachments[i];
            char b[160];
            snprintf(b, sizeof b, " [%s load%d store%d stencil load%d store%d layout %d->%d]", Fmt(d.format).c_str(), d.loadOp,
                     d.storeOp, d.stencilLoadOp, d.stencilStoreOp, d.initialLayout, d.finalLayout);
            s += b;
        }
        Log("vkCreateRenderPass: RP%d %p: %u attachments%s, %u subpasses, %u dependencies", ++no, (void*)*p,
            ci->attachmentCount, s.c_str(), ci->subpassCount, ci->dependencyCount);
    }
    return r;
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdClearAttachments(VkCommandBuffer cb, uint32_t n, const VkClearAttachment* at,
                                                             uint32_t rn, const VkClearRect* rects) {
    uint32_t k;
    {
        std::lock_guard<std::mutex> l(g_st);
        CbState& s = g_cbs[cb];
        k = s.rtQ;
    }
    if (k && rn && rects) {  // panel_scale=: a pass into a twin
        std::vector<VkClearRect> r(rects, rects + rn);
        for (auto& x : r) x.rect = ScaleRect(x.rect, k);
        Dev(cb)->CmdClearAttachments(cb, n, at, rn, r.data());
        return;
    }
    Dev(cb)->CmdClearAttachments(cb, n, at, rn, rects);
}

// panel_scale=: the twin a clear of img is repeated on (one whose layout is set), with the clear's ranges on it (mip 0,
// layer 0; its layout follows the game image's); none without such a twin or a range at mip 0, layer 0
static VkImage RtClearTwin(VkImage img, uint32_t n, const VkImageSubresourceRange* r, std::vector<VkImageSubresourceRange>& rr) {
    if (!g_panelScale) return VK_NULL_HANDLE;
    VkImage twin = VK_NULL_HANDLE;
    {
        std::lock_guard<std::mutex> l(g_st);
        auto t = g_rtImgs.find((uint64_t)img);
        if (t != g_rtImgs.end() && !t->second.bad && t->second.inited) twin = t->second.img;
    }
    if (!twin) return VK_NULL_HANDLE;
    for (uint32_t i = 0; i < n; ++i)
        if (!r[i].baseMipLevel && !r[i].baseArrayLayer) rr.push_back({r[i].aspectMask, 0, 1, 0, 1});
    return rr.empty() ? VK_NULL_HANDLE : twin;
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdClearColorImage(VkCommandBuffer cb, VkImage img, VkImageLayout il,
                                                            const VkClearColorValue* c, uint32_t n,
                                                            const VkImageSubresourceRange* r) {
    EdTouch(cb, (uint64_t)img, "a clear of the world image");
    Dev(cb)->CmdClearColorImage(cb, img, il, c, n, r);
    // panel_scale=: the clear is repeated on the twin
    std::vector<VkImageSubresourceRange> rr;
    if (VkImage twin = RtClearTwin(img, n, r, rr)) {
        Dev(cb)->CmdClearColorImage(cb, twin, il, c, (uint32_t)rr.size(), rr.data());
        std::lock_guard<std::mutex> l(g_st);
        ++g_rtColClears;
    }
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdCopyImageToBuffer(VkCommandBuffer cb, VkImage img, VkImageLayout il, VkBuffer buf,
                                                              uint32_t n, const VkBufferImageCopy* r) {
    RtReadBack(cb, img, il, "a copy to a buffer from");
    Dev(cb)->CmdCopyImageToBuffer(cb, img, il, buf, n, r);
}
static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdCopyImageToBuffer2(VkCommandBuffer cb, const VkCopyImageToBufferInfo2* ci) {
    RtReadBack(cb, ci->srcImage, ci->srcImageLayout, "a copy to a buffer from");
    Dev(cb)->CmdCopyImageToBuffer2(cb, ci);
}
static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdCopyImageToBuffer2KHR(VkCommandBuffer cb, const VkCopyImageToBufferInfo2* ci) {
    RtReadBack(cb, ci->srcImage, ci->srcImageLayout, "a copy to a buffer from");
    Dev(cb)->CmdCopyImageToBuffer2KHR(cb, ci);
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdSetScissor(VkCommandBuffer cb, uint32_t first, uint32_t n, const VkRect2D* sc) {
    uint32_t k = 0;
    if (n && sc && (g_seqActive || g_panelScale)) {
        std::lock_guard<std::mutex> l(g_st);
        CbState& s = g_cbs[cb];
        if (first == 0) s.sc = sc[0], s.scSet = true;
        k = s.rtQ;
        if (g_seqActive && g_seqLines.size() < 20000 && s.tw < 1280) {
            SeqFlush(cb, s);
            char b[120];
            snprintf(b, sizeof b, "seq cb%d   scissor %d,%d %ux%u (target %ux%u)%s", SeqCbNo(cb), sc[0].offset.x, sc[0].offset.y,
                     sc[0].extent.width, sc[0].extent.height, s.tw, s.th, k ? " (scaled)" : "");
            g_seqLines.push_back(b);
        }
    }
    if (k) {
        std::vector<VkRect2D> r(sc, sc + n);
        for (auto& x : r) x = ScaleRect(x, k);
        Dev(cb)->CmdSetScissor(cb, first, n, r.data());
        return;
    }
    Dev(cb)->CmdSetScissor(cb, first, n, sc);
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdPipelineBarrier(VkCommandBuffer cb, VkPipelineStageFlags src,
                                                            VkPipelineStageFlags dst, VkDependencyFlags dep, uint32_t mn,
                                                            const VkMemoryBarrier* mb, uint32_t bn,
                                                            const VkBufferMemoryBarrier* bb, uint32_t in,
                                                            const VkImageMemoryBarrier* ib) {
    for (uint32_t i = 0; g_edDefer && i < in && ib; ++i)  // edge_defer_copy=: a barrier on the world images
        EdBarrier(cb, (uint64_t)ib[i].image, ib[i].oldLayout, ib[i].newLayout, ib[i].srcQueueFamilyIndex, ib[i].dstQueueFamilyIndex);
    std::vector<VkImageMemoryBarrier> all;
    MirrorRtBarriers(in, ib, all);
    if (!all.empty()) {
        Dev(cb)->CmdPipelineBarrier(cb, src, dst, dep, mn, mb, bn, bb, (uint32_t)all.size(), all.data());
        return;
    }
    Dev(cb)->CmdPipelineBarrier(cb, src, dst, dep, mn, mb, bn, bb, in, ib);
}

static void PipelineBarrier2(VkCommandBuffer cb, const VkDependencyInfo* di, bool khr) {
    DeviceData* dd = Dev(cb);
    for (uint32_t i = 0; g_edDefer && di && i < di->imageMemoryBarrierCount; ++i) {  // edge_defer_copy=: a barrier on the world images
        const VkImageMemoryBarrier2& b = di->pImageMemoryBarriers[i];
        EdBarrier(cb, (uint64_t)b.image, b.oldLayout, b.newLayout, b.srcQueueFamilyIndex, b.dstQueueFamilyIndex);
    }
    std::vector<VkImageMemoryBarrier2> all;
    if (di) MirrorRtBarriers(di->imageMemoryBarrierCount, di->pImageMemoryBarriers, all);
    VkDependencyInfo d2;
    if (!all.empty()) {
        d2 = *di;
        d2.imageMemoryBarrierCount = (uint32_t)all.size();
        d2.pImageMemoryBarriers = all.data();
        di = &d2;
    }
    if (khr) dd->CmdPipelineBarrier2KHR(cb, di);
    else dd->CmdPipelineBarrier2(cb, di);
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdPipelineBarrier2(VkCommandBuffer cb, const VkDependencyInfo* di) {
    PipelineBarrier2(cb, di, false);
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdPipelineBarrier2KHR(VkCommandBuffer cb, const VkDependencyInfo* di) {
    PipelineBarrier2(cb, di, true);
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdEndRenderPass(VkCommandBuffer cb) {
    uint32_t k = 0;
    VkViewport vp{};
    VkRect2D sc{};
    bool vpSet = false, scSet = false;
    uint64_t rp = 0, fb = 0, edDepth = 0;
    if (g_panelScale || g_edgeDepth > 0) {
        std::lock_guard<std::mutex> l(g_st);
        CbState& s = g_cbs[cb];
        k = s.rtQ;
        s.rtQ = 0;
        vp = s.vp, sc = s.sc, vpSet = s.vpSet, scSet = s.scSet;
        rp = s.rp, fb = s.fb;
        edDepth = s.edDepth;
        s.edDepth = 0;
        s.inPass = false;
    }
    DeviceData* dd = Dev(cb);
    dd->CmdEndRenderPass(cb);
    GtStamp(dd, cb, kGtPassEnd << 8 | 255);
    if (edDepth && g_edDefer) {  // edge_defer_copy=: the copy waits (see vkCmdBeginRenderPass, EdFlush)
        EdFlush(cb, 3, "another world pass's copy");  // (not expected: the pass's begin recorded or dropped it)
        std::lock_guard<std::mutex> l(g_st);
        CbState& s = g_cbs[cb];
        s.pendDepth = edDepth, s.pendRp = rp, s.pendFb = fb, s.pendParts = 1 | (g_eaPrepass ? 2 : 0);
        s.pendDepthLayout = s.pendColLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        ++g_edDeferred;
    } else if (edDepth) {
        EdRecordCopy(dd, cb, rp, fb, edDepth);
    }
    if (k) {  // the game's own viewport and scissor again, for its next pass
        if (vpSet) dd->CmdSetViewport(cb, 0, 1, &vp);
        if (scSet) dd->CmdSetScissor(cb, 0, 1, &sc);
    }
}

// a destroyed render pass, image view: forgotten, so a panel twin is never made from them again (RescalePanels)
// shortcut: a framebuffer that outlives its render pass stays at 1x after a rescale ("unknown render pass"; not seen
// in the game), and so does every panel whose images it shares; keep a copy of the pass's create info if one ever does
static VKAPI_ATTR void VKAPI_CALL Layer_vkDestroyRenderPass(VkDevice device, VkRenderPass rp, const VkAllocationCallbacks* a) {
    {
        std::lock_guard<std::mutex> l(g_st);
        g_rpInit.erase((uint64_t)rp);
        g_rpFinal.erase((uint64_t)rp);
        g_rpLoad.erase((uint64_t)rp);
    }
    Dev(device)->DestroyRenderPass(device, rp, a);
}
static VKAPI_ATTR void VKAPI_CALL Layer_vkDestroyImageView(VkDevice device, VkImageView v, const VkAllocationCallbacks* a) {
    {
        std::lock_guard<std::mutex> l(g_st);
        g_views.erase((uint64_t)v);
    }
    Dev(device)->DestroyImageView(device, v, a);
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkDestroyFramebuffer(VkDevice device, VkFramebuffer fb, const VkAllocationCallbacks* a) {
    {
        std::lock_guard<std::mutex> l(g_st);
        g_fbs.erase((uint64_t)fb);  // (EdSetFor looks a world image's depth up among the live framebuffers)
        auto it = g_rtFbs.find((uint64_t)fb);
        if (it != g_rtFbs.end()) {  // freed with the game's (see vkDestroyImage)
            Dev(device)->DestroyFramebuffer(device, it->second.fb, nullptr);
            g_rtFbs.erase(it);
        }
        g_rtFbCi.erase((uint64_t)fb);
    }
    Dev(device)->DestroyFramebuffer(device, fb, a);
}

static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkCreateFramebuffer(VkDevice device, const VkFramebufferCreateInfo* ci,
                                                               const VkAllocationCallbacks* a, VkFramebuffer* p) {
    VkResult r = Dev(device)->CreateFramebuffer(device, ci, a, p);
    if (r == VK_SUCCESS) {
        bool swap = false;
        std::string atts;
        {
            std::lock_guard<std::mutex> l(g_st);
            int img = -1;
            std::vector<uint64_t> imgs;
            for (uint32_t i = 0; i < ci->attachmentCount && ci->pAttachments; ++i) {
                auto vit = g_views.find((uint64_t)ci->pAttachments[i]);
                if (vit == g_views.end()) continue;
                imgs.push_back(vit->second);
                auto iit = g_images.find(vit->second);
                if (iit == g_images.end()) continue;
                swap |= iit->second.swapchain;
                if (img < 0 && (iit->second.swapchain || (iit->second.usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)))
                    img = iit->second.id;
                atts += " " + Fmt(iit->second.fmt) + (iit->second.swapchain ? "(SW)" : "");
            }
            FbInfo& fi = g_fbs[(uint64_t)*p];
            fi = FbInfo{ci->width, ci->height, swap, img};
            fi.imgs.swap(imgs);
        }
        Log("vkCreateFramebuffer: %ux%u attachments:%s", ci->width, ci->height, atts.c_str());
        if (g_panelScale && !swap) {
            std::string m;
            {
                std::lock_guard<std::mutex> l(g_st);
                m = MakeRtFb(Dev(device), ci, (uint64_t)*p);
            }
            if (!m.empty()) Log("%s", m.c_str());
        }
    }
    return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkCreateDescriptorSetLayout(VkDevice device,
                                                                       const VkDescriptorSetLayoutCreateInfo* ci,
                                                                       const VkAllocationCallbacks* a,
                                                                       VkDescriptorSetLayout* p) {
    VkResult r = Dev(device)->CreateDescriptorSetLayout(device, ci, a, p);
    if (r == VK_SUCCESS) {
        std::string desc;
        int id;
        {
            std::lock_guard<std::mutex> l(g_st);
            id = g_nextLayout++;
            LayoutInfo& li = g_layoutInfo[(uint64_t)*p];
            li = LayoutInfo{};
            g_layoutImmutable.erase((uint64_t)*p);  // (a handle value may come back)
            li.flags = ci->flags;
            for (uint32_t i = 0; i < ci->bindingCount; ++i) {
                const VkDescriptorSetLayoutBinding& b = ci->pBindings[i];
                li.bindings.push_back(LayoutBinding{b.binding, b.descriptorType, b.descriptorCount,
                                                    b.pImmutableSamplers != nullptr});
                if (b.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC ||
                    b.descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC)
                    li.dynCount += b.descriptorCount;
                char t[128];
                snprintf(t, sizeof t, " b%u:type%d x%u stages=0x%x", b.binding, (int)b.descriptorType,
                         b.descriptorCount, (unsigned)b.stageFlags);
                desc += t;
                if (b.pImmutableSamplers && b.descriptorCount) {
                    g_layoutImmutable[(uint64_t)*p][b.binding] = (uint64_t)b.pImmutableSamplers[0];
                    auto it = g_samplers.find((uint64_t)b.pImmutableSamplers[0]);
                    desc += it == g_samplers.end() ? " immutable=S??" : " immutable=S" + std::to_string(it->second.id);
                }
            }
        }
        Log("vkCreateDescriptorSetLayout: L%d%s", id, desc.c_str());
    }
    return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkAllocateDescriptorSets(VkDevice device,
                                                                    const VkDescriptorSetAllocateInfo* ai,
                                                                    VkDescriptorSet* p) {
    DeviceData* dd = Dev(device);
    VkResult r = dd->AllocateDescriptorSets(device, ai, p);
    if (r == VK_SUCCESS) {
        std::lock_guard<std::mutex> l(g_st);
        for (uint32_t i = 0; i < ai->descriptorSetCount; ++i) {
            SetInfo& s = g_sets[(uint64_t)p[i]];
            DropShadows(dd, s);  // a reused handle whose free we missed
            s.layout = (uint64_t)ai->pSetLayouts[i];
            s.b.clear();
            g_poolSets[(uint64_t)ai->descriptorPool].insert((uint64_t)p[i]);
        }
    }
    return r;
}

// Forget the game's sets and free their shadows. Legal only once the game's sets are idle on the GPU,
// and every shadow is used only where its original is.
static void ForgetSets(DeviceData* dd, uint64_t pool, const uint64_t* sets, uint32_t n) {
    auto pit = g_poolSets.find(pool);
    for (uint32_t i = 0; i < n; ++i) {
        auto it = g_sets.find(sets[i]);
        if (it != g_sets.end()) {
            DropShadows(dd, it->second);
            g_sets.erase(it);
        }
        if (pit != g_poolSets.end()) pit->second.erase(sets[i]);
    }
}

static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkFreeDescriptorSets(VkDevice device, VkDescriptorPool pool, uint32_t n,
                                                                const VkDescriptorSet* sets) {
    DeviceData* dd = Dev(device);
    {
        std::lock_guard<std::mutex> l(g_st);
        std::vector<uint64_t> v;
        for (uint32_t i = 0; i < n; ++i)
            if (sets[i]) v.push_back((uint64_t)sets[i]);
        ForgetSets(dd, (uint64_t)pool, v.data(), (uint32_t)v.size());
    }
    return dd->FreeDescriptorSets(device, pool, n, sets);
}

static void ForgetPool(DeviceData* dd, uint64_t pool, bool erase) {
    auto pit = g_poolSets.find(pool);
    if (pit == g_poolSets.end()) return;
    std::vector<uint64_t> v(pit->second.begin(), pit->second.end());
    ForgetSets(dd, pool, v.data(), (uint32_t)v.size());
    if (erase) g_poolSets.erase(pool);
}

static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkResetDescriptorPool(VkDevice device, VkDescriptorPool pool,
                                                                 VkDescriptorPoolResetFlags flags) {
    DeviceData* dd = Dev(device);
    {
        std::lock_guard<std::mutex> l(g_st);
        ForgetPool(dd, (uint64_t)pool, false);
    }
    return dd->ResetDescriptorPool(device, pool, flags);
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkDestroyDescriptorPool(VkDevice device, VkDescriptorPool pool,
                                                               const VkAllocationCallbacks* a) {
    DeviceData* dd = Dev(device);
    {
        std::lock_guard<std::mutex> l(g_st);
        ForgetPool(dd, (uint64_t)pool, true);
    }
    dd->DestroyDescriptorPool(device, pool, a);
}

// a set's record key (binding << 16 | element) of an update's element, with Vulkan's rollover: an update past a
// binding's count goes on in the next binding (by number) that has descriptors; kNoSlot past 16 bits (not recorded)
static const uint32_t kNoSlot = UINT32_MAX;
static uint32_t SlotKey(const LayoutInfo* li, uint32_t b, uint32_t e) {
    while (li) {
        const LayoutBinding* cur = nullptr;
        const LayoutBinding* next = nullptr;
        for (auto& x : li->bindings) {
            if (x.binding == b) cur = &x;
            if (x.binding > b && x.count && (!next || x.binding < next->binding)) next = &x;
        }
        if (!cur || e < cur->count || !next) break;
        e -= cur->count, b = next->binding;
    }
    return b > 0xffff || e > 0xffff ? kNoSlot : (b << 16) | e;  // (0xffff, 0xffff) is kNoSlot too: not recorded
}
static const LayoutInfo* SetLayout(const SetInfo& s) {
    auto it = g_layoutInfo.find(s.layout);
    return it == g_layoutInfo.end() ? nullptr : &it->second;
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkUpdateDescriptorSets(VkDevice device, uint32_t writeCount,
                                                              const VkWriteDescriptorSet* w, uint32_t copyCount,
                                                              const VkCopyDescriptorSet* c) {
    // Forward first: a shadow refreshed after this point copies the new contents.
    Dev(device)->UpdateDescriptorSets(device, writeCount, w, copyCount, c);
    {
        std::lock_guard<std::mutex> l(g_st);
        for (uint32_t i = 0; i < writeCount; ++i) {
            auto sit = g_sets.find((uint64_t)w[i].dstSet);
            if (sit != g_sets.end())
                for (auto& kv : sit->second.shadows) kv.second.stale = true;
        }
        for (uint32_t i = 0; i < copyCount; ++i) {
            auto sit = g_sets.find((uint64_t)c[i].dstSet);
            if (sit != g_sets.end())
                for (auto& kv : sit->second.shadows) kv.second.stale = true;
        }
        for (uint32_t i = 0; i < writeCount; ++i) {
            const VkWriteDescriptorSet& wr = w[i];
            bool hasSampler = wr.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER ||
                              wr.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            bool hasImage = wr.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE ||
                            wr.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            if ((!hasSampler && !hasImage) || !wr.pImageInfo) continue;
            SetInfo& s = g_sets[(uint64_t)wr.dstSet];
            const LayoutInfo* li = SetLayout(s);
            for (uint32_t j = 0; j < wr.descriptorCount; ++j) {
                const uint32_t k = SlotKey(li, wr.dstBinding, wr.dstArrayElement + j);
                if (k == kNoSlot) continue;
                SetEntry& e = s.b[k];
                if (hasSampler) e.sampler = (uint64_t)wr.pImageInfo[j].sampler;
                if (hasImage) {
                    e.view = (uint64_t)wr.pImageInfo[j].imageView;
                    e.il = wr.pImageInfo[j].imageLayout;
                }
            }
        }
        for (uint32_t i = 0; i < copyCount; ++i) {
            auto sit = g_sets.find((uint64_t)c[i].srcSet);
            if (sit == g_sets.end()) continue;
            SetInfo src = sit->second;
            SetInfo& dst = g_sets[(uint64_t)c[i].dstSet];
            const LayoutInfo *sl = SetLayout(src), *dl = SetLayout(dst);
            for (uint32_t j = 0; j < c[i].descriptorCount; ++j) {
                auto e = src.b.find(SlotKey(sl, c[i].srcBinding, c[i].srcArrayElement + j));
                const uint32_t k = SlotKey(dl, c[i].dstBinding, c[i].dstArrayElement + j);
                if (k == kNoSlot) continue;
                if (e != src.b.end()) dst.b[k] = e->second;
                else dst.b.erase(k);  // nothing recorded there in the source: nothing now in the copy either
            }
        }
    }
}

// a template update is not decoded: the set's record is dropped (no twin read in it until vkUpdateDescriptorSets
// writes it again) and its shadows go stale
static void TemplateUpdated(VkDescriptorSet set) {
    static volatile LONG seen = 0;  // logged once: whether the game ever updates sets this way
    if (!InterlockedExchange(&seen, 1)) LogC("vkUpdateDescriptorSetWithTemplate: used by the game (sets updated so read no twins)");
    std::lock_guard<std::mutex> l(g_st);
    auto sit = g_sets.find((uint64_t)set);
    if (sit == g_sets.end()) return;
    sit->second.b.clear();
    for (auto& kv : sit->second.shadows) kv.second.stale = true;
}
static VKAPI_ATTR void VKAPI_CALL Layer_vkUpdateDescriptorSetWithTemplate(VkDevice device, VkDescriptorSet set,
                                                                         VkDescriptorUpdateTemplate t, const void* data) {
    Dev(device)->UpdateDescriptorSetWithTemplate(device, set, t, data);
    TemplateUpdated(set);
}
static VKAPI_ATTR void VKAPI_CALL Layer_vkUpdateDescriptorSetWithTemplateKHR(VkDevice device, VkDescriptorSet set,
                                                                            VkDescriptorUpdateTemplate t, const void* data) {
    Dev(device)->UpdateDescriptorSetWithTemplateKHR(device, set, t, data);
    TemplateUpdated(set);
}

// swapchain images (see Layer_vkGetPhysicalDeviceSurfaceCapabilitiesKHR): whether the game asked for the surface's
// capabilities through the hook at all
static volatile LONG g_swapAsked = 0;

static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkCreateSwapchainKHR(VkDevice device, const VkSwapchainCreateInfoKHR* ci,
                                                                const VkAllocationCallbacks* a, VkSwapchainKHR* p) {
    const VkResult r = Dev(device)->CreateSwapchainKHR(device, ci, a, p);
    static volatile LONG unasked = 0;  // logged once
    if (r == VK_SUCCESS && !g_swapAsked && !InterlockedExchange(&unasked, 1))
        LogC("swapchain images: NOT applied: the game made a swapchain without asking for the surface's capabilities through "
            "vkGetPhysicalDeviceSurfaceCapabilitiesKHR (another game version?)");
    if (r == VK_SUCCESS) {
        {
            std::lock_guard<std::mutex> l(g_st);
            VkSwapchainCreateInfoKHR copy = *ci;
            copy.pNext = nullptr;
            copy.pQueueFamilyIndices = nullptr;
            g_swapchains.clear();  // one window: an older one's size must not count in the guessed UI scale any more
            g_swapchains[(uint64_t)*p] = copy;
            g_uiScale = 0;  // a new screen size: the UI scale is measured again
            g_lastScale = 0;
        }
        LogC("vkCreateSwapchainKHR: %ux%u %s presentMode=%d minImages=%u usage=0x%x", ci->imageExtent.width,
            ci->imageExtent.height, Fmt(ci->imageFormat).c_str(), (int)ci->presentMode, ci->minImageCount,
            (unsigned)ci->imageUsage);
    }
    return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkGetSwapchainImagesKHR(VkDevice device, VkSwapchainKHR sc,
                                                                   uint32_t* count, VkImage* images) {
    VkResult r = Dev(device)->GetSwapchainImagesKHR(device, sc, count, images);
    if ((r == VK_SUCCESS || r == VK_INCOMPLETE) && images) {
        std::lock_guard<std::mutex> l(g_st);
        auto it = g_swapchains.find((uint64_t)sc);
        for (uint32_t i = 0; i < *count; ++i) {
            ImageInfo ii{g_nextImage++, 0, 0, VK_FORMAT_UNDEFINED, 0, true};
            if (it != g_swapchains.end()) {
                ii.w = it->second.imageExtent.width;
                ii.h = it->second.imageExtent.height;
                ii.fmt = it->second.imageFormat;
                ii.usage = it->second.imageUsage;
            }
            g_images[(uint64_t)images[i]] = ii;
        }
    }
    return r;
}

// lines built under g_st (g_deferLog), logged at each submit and present (whatever the settings)
static void FlushDeferLog() {
    std::vector<std::string> lines;
    {
        std::lock_guard<std::mutex> l(g_st);
        lines.swap(g_deferLog);
    }
    for (auto& ln : lines) Log("%s", ln.c_str());
}

// Ctrl+key pressed since the last call (was: its state then), while one of this process's windows has the focus
static bool CtrlKeyPressed(int vk, bool& was) {
    const bool down = (GetAsyncKeyState(VK_CONTROL) & 0x8000) && (GetAsyncKeyState(vk) & 0x8000);
    bool hit = false;
    if (down && !was) {
        DWORD pid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        hit = pid == GetCurrentProcessId();
    }
    was = down;
    return hit;
}

static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkQueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* pi) {
    uint64_t frame, drawsNow;
    std::string missing;
    {
        std::lock_guard<std::mutex> l(g_st);
        frame = ++g_frames;
        drawsNow = g_draws;
        if (frame == 1)
            for (int i = 0; i < kShaders; i++)
                if (!g_shaderSeen[i]) missing += " #" + std::to_string(i);
    }
    if (frame == 1) {
        // the status line: the game makes all its shaders before its first frame; one missing = the game changed
        LogC("first vkQueuePresentKHR");
        if (missing.empty())
            LogC("Reticulayer %s: all %d game shaders recognised, filter override %s (Ctrl+F11 toggles)", RL_VERSION,
                kShaders, g_ovOn ? "ON" : "OFF");
        else
            LogC("WARNING Reticulayer %s: game shaders%s not seen before the first frame (game updated?): filters for "
                "them are off, filter override %s", RL_VERSION, missing.c_str(), g_ovOn ? "ON" : "OFF");
    }
    GtPresent(Dev(queue));
    if (g_spCache || g_picCache) SpPresent(Dev(queue), frame);
    if (g_frameStats) {  // frame_stats=1: one line a second
        static double tStart = 0, tPrev = 0, worst = 0;
        static uint64_t fStart = 0, dStart = 0;
        const double t = SpNowMs() / 1000.0;
        if (tPrev > 0) worst = std::max(worst, t - tPrev);
        tPrev = t;
        if (tStart == 0) {
            tStart = t, fStart = frame, dStart = drawsNow, worst = 0;
        } else if (t - tStart >= 1.0) {
            const double n = (double)(frame - fStart);
            LogC("frame stats: %.1f fps (mean %.1f ms, worst %.1f ms), %.0f draws/frame, override %s", n / (t - tStart),
                1000.0 * (t - tStart) / n, 1000.0 * worst, (drawsNow - dStart) / n, g_ovOn ? "ON" : "OFF");
            tStart = t, fStart = frame, dStart = drawsNow, worst = 0;
        }
    }
    {  // edge_depth=: the copies of destroyed world depth images (vkDestroyImage), freed once no work can read them
        DeviceData* dd = Dev(queue);
        std::lock_guard<std::mutex> l(g_st);
        Reap(g_edGrave, frame, [&](EdCopy& c) { EdFree(dd, c); });
    }
    if (g_panelScale) {
        DeviceData* dd = Dev(queue);
        std::lock_guard<std::mutex> l(g_st);
        // the panel twins' scale against the one measured now (RescalePanels)
        const uint32_t pq = g_panelScale == 1 && g_rtRescales < 50 ? PanelQ() : 0;
        if (pq && (pq != g_rtCurQ || g_rtStale) && !g_rtFbCi.empty()) {
            if (++g_rtRescaleWait >= 10) g_rtRescaleWant = pq;
        } else
            g_rtRescaleWait = 0, g_rtRescaleWant = 0;
        Reap(g_rtFbGrave, frame, [&](VkFramebuffer fb) { dd->DestroyFramebuffer(dd->device, fb, nullptr); });
        Reap(g_rtImgGrave, frame, [&](RtImg& t) { FreeRtImg(dd, t); });
    }
    if (g_redraw || g_panelScale) {
        DeviceData* dd = Dev(queue);
        std::lock_guard<std::mutex> l(g_st);
        Reap(g_twinGrave, frame, [&](AtlasTwin& t) { FreeTwin(dd, t); });
        Reap(g_shadowGrave, frame, [&](Shadow& sh) { dd->FreeDescriptorSets(dd->device, sh.pool, 1, &sh.ds); });
        // a twin not submitted 3 frames on: from a primary command buffer (every submit path is seen) its upload is
        // lost; shortcut: from a secondary one it is taken as run (its primary's submit is not traced), trace
        // vkCmdExecuteCommands if one ever reads an empty twin
        BuryLostTwins([&](const AtlasTwin& t) { return frame >= t.madeFrame + 3 && !g_secondaryCbs.count(t.uploadCb); });
        for (auto& kv : g_twins)
            for (auto& t : kv.second)
                if (!t.submitted && frame >= t.madeFrame + 3 && g_secondaryCbs.count(t.uploadCb)) t.submitted = true;
    }
    FlushDeferLog();
    // Ctrl+F9 (debug): log the next frame's render passes and draws (see g_seqActive)
    {
        static bool seqWas = false;
        const bool start = CtrlKeyPressed(VK_F9, seqWas);
        std::vector<std::string> lines;
        bool ended = false;
        {
            std::lock_guard<std::mutex> l(g_st);
            if (g_seqActive) {
                for (auto& kv : g_cbs) SeqFlush(kv.first, kv.second);
                lines.swap(g_seqLines);
                g_seqCb.clear();
                g_seqActive = false;
                ended = true;
            }
            if (start) {
                g_seqActive = true;
                g_vdumps = 0;
            }
        }
        for (auto& ln : lines) LogC("%s", ln.c_str());
        if (ended) LogC("seq: end of frame %llu (%s)", (unsigned long long)frame, g_ovOn ? "override ON" : "override OFF");
        if (start) LogC("seq: logging frame %llu's render passes and draws (Ctrl+F9)", (unsigned long long)frame + 1);
    }
    // Ctrl+F11 toggles the filter override (CtrlKeyPressed)
    static bool wasDown = false;
    if (CtrlKeyPressed(VK_F11, wasDown) && g_ovAny) {
        g_ovOn = !g_ovOn;
        LogC("filter override %s (Ctrl+F11) at frame %llu", g_ovOn ? "ON" : "OFF", (unsigned long long)frame);
    }
    if (frame % 600 == 0) WriteSummary("periodic, every 600 frames");
    return Dev(queue)->QueuePresentKHR(queue, pi);
}

static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkBeginCommandBuffer(VkCommandBuffer cb, const VkCommandBufferBeginInfo* bi) {
    VkCommandBufferBeginInfo b2;
    VkCommandBufferInheritanceInfo inh;
    {
        std::lock_guard<std::mutex> l(g_st);
        CbState& s = g_cbs[cb];
        s = CbState{};
        // text_redraw=: twin uploads recorded here but not submitted are gone with the old recording
        if (g_redraw && !g_secondaryCbs.count(cb)) BuryLostTwins([cb](const AtlasTwin& t) { return t.uploadCb == cb; });
        if (bi && g_secondaryCbs.count(cb) && (bi->flags & VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT) && bi->pInheritanceInfo &&
            bi->pInheritanceInfo->framebuffer) {
            auto it = g_fbs.find((uint64_t)bi->pInheritanceInfo->framebuffer);
            if (it != g_fbs.end()) {
                s.tw = it->second.w;
                s.th = it->second.h;
                s.swapTarget = it->second.swapchain;
            }
            // panel_scale=: a secondary command buffer that continues a pass into a twin draws scaled into the twin
            auto rt = g_panelScale ? g_rtFbs.find((uint64_t)bi->pInheritanceInfo->framebuffer) : g_rtFbs.end();
            if (rt != g_rtFbs.end() && rt->second.fb) {
                inh = *bi->pInheritanceInfo;
                inh.framebuffer = rt->second.fb;
                b2 = *bi;
                b2.pInheritanceInfo = &inh;
                bi = &b2;
                s.rtQ = rt->second.q;
            }
        }
    }
    DeviceData* dd = Dev(cb);
    VkResult r = dd->BeginCommandBuffer(cb, bi);
    if (r == VK_SUCCESS) GtBegin(dd, cb);
    // panel_scale=: panel twins made again at the UI scale measured (outside any render pass)
    if (r == VK_SUCCESS && (g_panelScale == 1 || g_panelRemakeQ)) {
        std::vector<std::string> lines;
        {
            std::lock_guard<std::mutex> l(g_st);
            if (g_panelRemakeQ && std::any_of(g_rtImgs.begin(), g_rtImgs.end(), [](auto& kv) { return kv.second.drawn; }))
                g_rtRescaleWant = g_panelForceQ = g_panelRemakeQ;
            if (g_rtRescaleWant && !g_secondaryCbs.count(cb)) {
                if (g_rtRescaleWant == PanelQ()) RescalePanels(dd, g_rtRescaleWant, lines);
                g_rtRescaleWant = 0, g_rtRescaleWait = 0;
            }
        }
        for (auto& ln : lines) Log("%s", ln.c_str());
    }
    // text_redraw=: twins wanted by draws since (scales with no twin yet) are made and uploaded here, outside any
    // render pass, at the start of a primary command buffer
    if (r == VK_SUCCESS && g_redraw) {
        std::vector<std::string> lines;
        {
            std::lock_guard<std::mutex> l(g_st);
            if (!g_twinWant.empty() && !g_secondaryCbs.count(cb)) {
                std::vector<std::pair<uint64_t, uint32_t>> want;
                want.swap(g_twinWant);
                for (auto& w : want) {
                    std::string m = BuildTwin(dd, cb, w.first, w.second);
                    if (!m.empty()) lines.push_back(m);
                }
            }
        }
        for (auto& ln : lines) Log("%s", ln.c_str());
    }
    // sprite_cache=: copies asked for by draws in submitted command buffers are made here, outside any render pass
    if (r == VK_SUCCESS && (g_spCache || g_picCache)) {
        bool secondary;
        {
            std::lock_guard<std::mutex> l(g_st);
            secondary = g_secondaryCbs.count(cb) != 0;
        }
        std::vector<std::string> lines;
        if (!secondary) SpOnBegin(dd, cb, lines);
        for (auto& ln : lines) Log("%s", ln.c_str());
    }
    if (r == VK_SUCCESS) GtStamp(dd, cb, kGtLayer << 8 | 255);
    return r;
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdBeginRenderPass(VkCommandBuffer cb, const VkRenderPassBeginInfo* rp,
                                                            VkSubpassContents contents) {
    VkRenderPassBeginInfo redirected{};
    std::vector<VkImageMemoryBarrier> inits, depthBars;  // depthBars: shared depth twins (GetRtDepth)
    std::vector<std::pair<VkImageAspectFlags, VkClearDepthStencilValue>> depthClears;  // done inside the twin pass
    uint32_t rk = 0;
    VkViewport vp{};
    VkRect2D sc{};
    bool vpSet = false, scSet = false;
    int edFlush = 0;  // edge_defer_copy=: the waiting parts to record before this pass
    {
        std::lock_guard<std::mutex> l(g_st);
        CbState& s = g_cbs[cb];
        auto it = g_fbs.find((uint64_t)rp->framebuffer);
        if (it != g_fbs.end()) {
            s.tw = it->second.w;
            s.th = it->second.h;
            s.swapTarget = it->second.swapchain;
            s.fbImg = it->second.img;
        } else {
            s.tw = rp->renderArea.extent.width;
            s.th = rp->renderArea.extent.height;
            s.swapTarget = false;
            s.fbImg = -1;
        }
        s.fb = (uint64_t)rp->framebuffer, s.rp = (uint64_t)rp->renderPass;
        s.edDepth = 0;
        if (g_edgeDepth > 0 && it != g_fbs.end() && !EdgeSkipNow()) {  // edge_depth=: a pass into a world image
            // (with Ctrl+F11 off copied only without edge_off_skip: the copy then matches the colour at once when it is
            // turned on again)
            for (uint64_t im : it->second.imgs) {
                auto wi = g_edImgs.find(im);
                if (wi != g_edImgs.end() && wi->second && FbDepth(s.fb) == wi->second) s.edDepth = wi->second;
            }
            if (s.edDepth && g_edOffSkip && !g_ovOn) {  // edge_off_skip=: not copied; the last copy is stale from now on
                auto c = g_edCopies.find(s.edDepth);
                if (c != g_edCopies.end()) c->second.valid = false;
                s.edDepth = 0;
                ++g_edOffSkipped;
            }
        }
        if (g_edDefer && s.pendDepth) {  // edge_defer_copy=: the waiting copy
            if (s.edDepth == s.pendDepth && s.fb == s.pendFb) {  // the same world pass again: its own copy replaces it
                s.pendDepth = 0, s.pendParts = 0;
                s.pendDepthLayout = s.pendColLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                static int logged = 0;
                if (!g_edDropped++ || logged++ < 2) g_deferLog.push_back("edge_defer_copy: a waiting depth copy dropped: the same world pass again");
            } else if (it == g_fbs.end() || FbDepth(s.fb)) {  // a pass with a depth attachment (it may draw the world copy)
                edFlush = 3;
            } else {
                for (uint64_t im : it->second.imgs) edFlush |= EdPartsFor(s, im);
            }
        }
        s.dirty = true;
        if (g_seqActive) {
            SeqFlush(cb, s);
            char b[200];
            snprintf(b, sizeof b, "seq cb%d render pass -> I%d %ux%u%s, area %d,%d %ux%u (pass %p, %u clear values)", SeqCbNo(cb),
                     s.fbImg, s.tw, s.th, s.swapTarget ? " SW" : "", rp->renderArea.offset.x, rp->renderArea.offset.y,
                     rp->renderArea.extent.width, rp->renderArea.extent.height, (void*)rp->renderPass, rp->clearValueCount);
            if (g_seqLines.size() < 20000) g_seqLines.push_back(b);
        }
        s.rtQ = 0;
        // panel_scale=: a pass into a small framebuffer with a twin goes to the twin, its viewport and scissor scaled
        auto rt = g_panelScale ? g_rtFbs.find((uint64_t)rp->framebuffer) : g_rtFbs.end();
        bool rtOk = rt != g_rtFbs.end() && rt->second.fb;
        for (size_t i = 0; rtOk && i < rt->second.imgs.size(); ++i) {  // an image whose twin was dropped: the game image
            auto t = g_rtImgs.find(rt->second.imgs[i]);
            rtOk = t == g_rtImgs.end() || !t->second.bad;
        }
        if (rtOk) {
            const RtFb& rf = rt->second;
            // the initial layouts of the pass begun (a compatible pass may differ from the framebuffer's own)
            auto rpi = g_rpInit.find((uint64_t)rp->renderPass);
            const std::vector<VkImageLayout>& ils =
                rpi != g_rpInit.end() && rpi->second.size() == rf.imgs.size() ? rpi->second : rf.initLayouts;
            auto rpl = g_rpLoad.find((uint64_t)rp->renderPass);
            bool flip = false;
            for (size_t i = 0; i < rf.imgs.size(); ++i) {
                auto t = g_rtImgs.find(rf.imgs[i]);
                if (t == g_rtImgs.end()) continue;
                const VkImageLayout il = i < ils.size() ? ils[i] : VK_IMAGE_LAYOUT_UNDEFINED;
                if (t->second.shared) {
                    // a shared depth twin: kept as it is while this panel drew into it last and the game has not
                    // cleared its depth since (its barriers were mirrored); else the content is another panel's or
                    // stale, so it starts from UNDEFINED (after the last pass's writes) and, if the pass loads it,
                    // gets the game's last clear of this panel's depth.
                    // shortcut: ownership follows recording order, as the twins' layouts do (the game records and
                    // submits one command buffer at a time)
                    RtImg* rec = RtDepthRec(t->second.img);
                    const bool keep = rec && rec->owner == rf.imgs[i] && t->second.drawn && !t->second.clearPending;
                    if (rec) rec->owner = rf.imgs[i];
                    if (keep) continue;
                    VkImageMemoryBarrier ib{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                    ib.srcQueueFamilyIndex = ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    ib.image = t->second.img;
                    ib.subresourceRange = {t->second.aspect, 0, 1, 0, 1};
                    ib.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
                    ib.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
                    ib.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                    ib.newLayout = il;
                    depthBars.push_back(ib);  // (an UNDEFINED initial layout: a memory barrier, see below)
                    const bool load = rpl != g_rpLoad.end() && i < rpl->second.size() && rpl->second[i] == VK_ATTACHMENT_LOAD_OP_LOAD;
                    if (load && t->second.clearPending) depthClears.push_back({t->second.aspect, t->second.clearV});
                    else if (load) ++g_rtDepthNoClear;  // another panel drew into it since, and no new clear: content lost
                    t->second.clearPending = false;
                    t->second.inited = t->second.drawn = true;
                    continue;
                }
                if (!t->second.inited && il != VK_IMAGE_LAYOUT_UNDEFINED && il != VK_IMAGE_LAYOUT_PREINITIALIZED) {
                    VkImageMemoryBarrier ib{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                    ib.srcQueueFamilyIndex = ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    ib.image = t->second.img;
                    ib.subresourceRange = {t->second.aspect, 0, 1, 0, 1};
                    ib.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                    ib.newLayout = il;
                    ib.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                       VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
                    inits.push_back(ib);
                }
                t->second.inited = true;
                flip |= !t->second.drawn;
                t->second.drawn = true;
                BuryRtPrev(rf.imgs[i]);
            }
            if (flip) StaleRtShadows();
            redirected = *rp;
            redirected.framebuffer = rf.fb;
            redirected.renderArea = ScaleRect(rp->renderArea, rf.q);
            const uint32_t W = QScaled(rf.w, rf.q), H = QScaled(rf.h, rf.q);
            VkRect2D& ra = redirected.renderArea;
            if (ra.offset.x < 0) ra.offset.x = 0;
            if (ra.offset.y < 0) ra.offset.y = 0;
            if ((uint32_t)ra.offset.x > W) ra.offset.x = (int32_t)W;
            if ((uint32_t)ra.offset.y > H) ra.offset.y = (int32_t)H;
            ra.extent.width = std::min(ra.extent.width, W - (uint32_t)ra.offset.x);
            ra.extent.height = std::min(ra.extent.height, H - (uint32_t)ra.offset.y);
            s.rtQ = rk = rf.q;
            vp = s.vp, sc = s.sc, vpSet = s.vpSet, scSet = s.scSet;
            ++g_rtPasses;
            if (contents != VK_SUBPASS_CONTENTS_INLINE && g_rtLogged++ < 40)
                g_deferLog.push_back("panel scale: a pass into a twin runs secondary command buffers (their viewports are "
                                     "scaled only when they name the framebuffer)");
        } else if (g_panelScale && it != g_fbs.end() && !g_rtImgs.empty()) {
            // a pass that draws into a panel image itself (through a framebuffer without a twin): its twin is stale
            for (auto& img : it->second.imgs) {
                auto t = g_rtImgs.find(img);
                BuryRtPrev(img);
                if (t != g_rtImgs.end() && !t->second.bad && !t->second.shared) {  // (a shared depth: see MakeRtFb)
                    t->second.bad = true, ++g_rtBadN;
                    StaleRtShadows();
                    if (g_rtProblemLogged++ < 40)
                        g_deferLog.push_back("panel scale: I" + std::to_string(t->second.id) +
                                             " is drawn into, but NOT through its twin: read from the original from now on (its other passes too)");
                }
            }
        }
    }
    if (edFlush) EdFlush(cb, edFlush, "a pass that attaches the world images or a depth");
    if (g_edDefer) {
        std::lock_guard<std::mutex> l(g_st);
        g_cbs[cb].inPass = true;
    }
    DeviceData* dd = Dev(cb);
    if (!inits.empty())
        dd->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr,
                               (uint32_t)inits.size(), inits.data());
    if (!depthBars.empty()) {
        std::vector<VkImageMemoryBarrier> ib;
        VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = depthBars[0].srcAccessMask, mb.dstAccessMask = depthBars[0].dstAccessMask;
        for (auto& b : depthBars)
            if (b.newLayout != VK_IMAGE_LAYOUT_UNDEFINED) ib.push_back(b);
        dd->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0,
                               ib.size() < depthBars.size() ? 1 : 0, &mb, 0, nullptr, (uint32_t)ib.size(), ib.data());
    }
    dd->CmdBeginRenderPass(cb, rk ? &redirected : rp, contents);
    GtStamp(dd, cb, kGtPassBegin << 8 | 255);
    if (!depthClears.empty()) {
        // shortcut: the clear goes to the first subpass's depth attachment, the only one the game's panel passes have
        std::lock_guard<std::mutex> l(g_st);
        if (contents != VK_SUBPASS_CONTENTS_INLINE) g_rtDepthNoClear += depthClears.size();  // not allowed there
        else {
            for (auto& c : depthClears) {
                VkClearAttachment ca{c.first, 0, {}};
                ca.clearValue.depthStencil = c.second;
                VkClearRect cr{redirected.renderArea, 0, 1};
                dd->CmdClearAttachments(cb, 1, &ca, 1, &cr);
            }
            if (!g_rtDepthClears) g_deferLog.push_back("panel scale: a depth clear repeated on a twin (a panel drawn with depth)");
            g_rtDepthClears += depthClears.size();
        }
    }
    if (rk) {
        if (vpSet) {
            const VkViewport v = ScaleViewport(vp, rk);
            dd->CmdSetViewport(cb, 0, 1, &v);
        }
        if (scSet) {
            const VkRect2D r = ScaleRect(sc, rk);
            dd->CmdSetScissor(cb, 0, 1, &r);
        }
    }
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdBindPipeline(VkCommandBuffer cb, VkPipelineBindPoint bp, VkPipeline p) {
    VkPipeline bind = p;
    if (bp == VK_PIPELINE_BIND_POINT_COMPUTE) EdFlush(cb, 3, "the game's compute state");  // edge_defer_copy= (it may write the world images)
    if (bp == VK_PIPELINE_BIND_POINT_COMPUTE && g_creaseFlags) {
        std::lock_guard<std::mutex> l(g_st);
        g_cbs[cb].gameCompute = true;
    }
    if (bp == VK_PIPELINE_BIND_POINT_GRAPHICS) {
        std::lock_guard<std::mutex> l(g_st);
        CbState& s = g_cbs[cb];
        s.pipe = (uint64_t)p;  // statistics keep the game's pipeline
        s.dirty = true;
        s.altBound = false;
        if (g_ovOn) {
            auto it = g_altPipe.find((uint64_t)p);
            if (it != g_altPipe.end()) {
                bind = it->second;
                s.altBound = true;
            }
        }
    }
    Dev(cb)->CmdBindPipeline(cb, bp, bind);
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdBindDescriptorSets(VkCommandBuffer cb, VkPipelineBindPoint bp,
                                                               VkPipelineLayout layout, uint32_t first, uint32_t count,
                                                               const VkDescriptorSet* sets, uint32_t dynCount,
                                                               const uint32_t* dyn) {
    if (bp == VK_PIPELINE_BIND_POINT_COMPUTE && g_creaseFlags) {
        std::lock_guard<std::mutex> l(g_st);
        g_cbs[cb].gameCompute = true;
    }
    if (bp == VK_PIPELINE_BIND_POINT_GRAPHICS) {
        std::lock_guard<std::mutex> l(g_st);
        CbState& s = g_cbs[cb];
        uint32_t k = 0;  // next dynamic offset
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t dc = 0;
            auto sit = g_sets.find((uint64_t)sets[i]);
            if (sit != g_sets.end()) {
                auto lit = g_layoutInfo.find(sit->second.layout);
                if (lit != g_layoutInfo.end()) dc = lit->second.dynCount;
            }
            uint32_t idx = first + i;
            if (idx < 8) {
                s.sets[idx] = s.actual[idx] = (uint64_t)sets[i];
                s.layouts[idx] = (uint64_t)layout;
                s.dyn[idx].clear();
                for (uint32_t j = k; j < k + dc && j < dynCount; ++j) s.dyn[idx].push_back(dyn[j]);
            }
            k += dc;
        }
        s.dirty = true;
    }
    Dev(cb)->CmdBindDescriptorSets(cb, bp, layout, first, count, sets, dynCount, dyn);
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdBindVertexBuffers(VkCommandBuffer cb, uint32_t first, uint32_t n,
                                                              const VkBuffer* b, const VkDeviceSize* off) {
    if (first == 0 && n > 0 && b) {
        std::lock_guard<std::mutex> l(g_st);
        CbState& s = g_cbs[cb];
        s.vb = (uint64_t)b[0];
        s.vbOff = off ? off[0] : 0;
    }
    Dev(cb)->CmdBindVertexBuffers(cb, first, n, b, off);
}

// text_redraw=: a twin whose upload's command buffer is submitted may be read by any draw recorded from now on
static void TwinsSubmitted(const VkCommandBuffer* cbs, uint32_t n) {
    if (!g_redraw || !cbs) return;
    std::lock_guard<std::mutex> l(g_st);
    for (auto& kv : g_twins)
        for (auto& t : kv.second)
            if (!t.submitted)
                for (uint32_t i = 0; i < n; ++i)
                    if (cbs[i] == t.uploadCb) t.submitted = true;
}

static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkQueueSubmit(VkQueue q, uint32_t n, const VkSubmitInfo* si, VkFence f) {
    for (uint32_t i = 0; i < n; ++i) TwinsSubmitted(si[i].pCommandBuffers, si[i].commandBufferCount);
    for (uint32_t i = 0; i < n; ++i) SpSubmitted(si[i].pCommandBuffers, si[i].commandBufferCount);
    FlushDeferLog();
    const VkResult r = Dev(q)->QueueSubmit(q, n, si, f);
    return r;
}

static void TwinsSubmitted2(uint32_t n, const VkSubmitInfo2* si) {
    for (uint32_t i = 0; i < n; ++i)
        for (uint32_t c = 0; c < si[i].commandBufferInfoCount; ++c) {
            TwinsSubmitted(&si[i].pCommandBufferInfos[c].commandBuffer, 1);
            SpSubmitted(&si[i].pCommandBufferInfos[c].commandBuffer, 1);
        }
    FlushDeferLog();
}

static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkQueueSubmit2(VkQueue q, uint32_t n, const VkSubmitInfo2* si, VkFence f) {
    TwinsSubmitted2(n, si);
    const VkResult r = Dev(q)->QueueSubmit2(q, n, si, f);
    return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkQueueSubmit2KHR(VkQueue q, uint32_t n, const VkSubmitInfo2* si, VkFence f) {
    TwinsSubmitted2(n, si);
    const VkResult r = Dev(q)->QueueSubmit2KHR(q, n, si, f);
    return r;
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdPushConstants(VkCommandBuffer cb, VkPipelineLayout pl, VkShaderStageFlags st,
                                                           uint32_t off, uint32_t size, const void* data) {
    if ((st & VK_SHADER_STAGE_COMPUTE_BIT) && g_creaseFlags) {
        std::lock_guard<std::mutex> l(g_st);
        g_cbs[cb].gameCompute = true;
    }
    if ((st & VK_SHADER_STAGE_VERTEX_BIT) && data && off < 64) {
        std::lock_guard<std::mutex> l(g_st);
        CbState& s = g_cbs[cb];
        const uint32_t n = std::min<uint32_t>(size, 64 - off);
        memcpy((uint8_t*)s.push + off, data, n);
        if (off == 0 && n >= 64) s.pushSet = true;
    }
    Dev(cb)->CmdPushConstants(cb, pl, st, off, size, data);
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdSetViewport(VkCommandBuffer cb, uint32_t first, uint32_t n,
                                                        const VkViewport* vp) {
    uint32_t k = 0;
    if (n > 0 && vp) {
        std::lock_guard<std::mutex> l(g_st);
        CbState& s = g_cbs[cb];
        if (first == 0) s.vp = vp[0], s.vpSet = true;
        k = s.rtQ;
    }
    if (k) {  // panel_scale=: the pass draws into a twin at scale k
        std::vector<VkViewport> v(vp, vp + n);
        for (auto& x : v) x = ScaleViewport(x, k);
        Dev(cb)->CmdSetViewport(cb, first, n, v.data());
        return;
    }
    Dev(cb)->CmdSetViewport(cb, first, n, vp);
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdDraw(VkCommandBuffer cb, uint32_t vc, uint32_t ic, uint32_t fv,
                                                 uint32_t fi) {
    DeviceData* dd = Dev(cb);
    VkPipeline restore = VK_NULL_HANDLE;
    VkPipeline twin = OnDraw(dd, cb, &restore, vc, false, fv);
    if (twin) dd->CmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, twin);
    dd->CmdDraw(cb, vc, ic, fv, fi);
    GtStamp(dd, cb, kGtDraw);
    if (twin) dd->CmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, restore);
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdDrawIndexed(VkCommandBuffer cb, uint32_t ic, uint32_t inst, uint32_t fi,
                                                        int32_t vo, uint32_t finst) {
    DeviceData* dd = Dev(cb);
    VkPipeline restore = VK_NULL_HANDLE;
    VkPipeline twin = OnDraw(dd, cb, &restore, ic, true, 0);
    if (twin) dd->CmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, twin);
    dd->CmdDrawIndexed(cb, ic, inst, fi, vo, finst);
    GtStamp(dd, cb, kGtDraw);
    if (twin) dd->CmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, restore);
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdBlitImage(VkCommandBuffer cb, VkImage src, VkImageLayout srcLayout,
                                                      VkImage dst, VkImageLayout dstLayout, uint32_t n,
                                                      const VkImageBlit* rg, VkFilter filter) {
    {
        std::lock_guard<std::mutex> l(g_st);
        auto si = g_images.find((uint64_t)src);
        auto di = g_images.find((uint64_t)dst);
        bool ss = si != g_images.end() && si->second.swapchain;
        bool ds = di != g_images.end() && di->second.swapchain;
        int sf = si != g_images.end() ? (int)si->second.fmt : -1;
        int df = di != g_images.end() ? (int)di->second.fmt : -1;
        for (uint32_t i = 0; i < n; ++i) {
            uint32_t sw = (uint32_t)abs(rg[i].srcOffsets[1].x - rg[i].srcOffsets[0].x);
            uint32_t sh = (uint32_t)abs(rg[i].srcOffsets[1].y - rg[i].srcOffsets[0].y);
            uint32_t dw = (uint32_t)abs(rg[i].dstOffsets[1].x - rg[i].dstOffsets[0].x);
            uint32_t dh = (uint32_t)abs(rg[i].dstOffsets[1].y - rg[i].dstOffsets[0].y);
            ++g_blits[BlitKey(sw, sh, dw, dh, (int)filter, ss, ds, sf, df)];
        }
        RtTransfer((uint64_t)dst, "a blit into");
    }
    RtReadBack(cb, src, srcLayout, "a blit from");
    EdTouch(cb, (uint64_t)dst, "a blit into the world images");
    Dev(cb)->CmdBlitImage(cb, src, srcLayout, dst, dstLayout, n, rg, filter);
    GtStamp(Dev(cb), cb, kGtTransfer << 8 | 255);
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdCopyImage(VkCommandBuffer cb, VkImage src, VkImageLayout srcLayout,
                                                      VkImage dst, VkImageLayout dstLayout, uint32_t n,
                                                      const VkImageCopy* rg) {
    {
        std::lock_guard<std::mutex> l(g_st);
        auto di = g_images.find((uint64_t)dst);
        bool ds = di != g_images.end() && di->second.swapchain;
        for (uint32_t i = 0; i < n; ++i)
            ++g_copies[CopyKey(rg[i].extent.width, rg[i].extent.height, rg[i].extent.width, rg[i].extent.height, ds)];
        RtTransfer((uint64_t)dst, "a copy into");
    }
    RtReadBack(cb, src, srcLayout, "a copy from");
    EdTouch(cb, (uint64_t)dst, "a copy into the world images");
    Dev(cb)->CmdCopyImage(cb, src, srcLayout, dst, dstLayout, n, rg);
    GtStamp(Dev(cb), cb, kGtTransfer << 8 | 255);
}

static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkBindBufferMemory(VkDevice device, VkBuffer b, VkDeviceMemory m, VkDeviceSize off) {
    VkResult r = Dev(device)->BindBufferMemory(device, b, m, off);
    if (r == VK_SUCCESS && TrackUploads()) {
        std::lock_guard<std::mutex> l(g_st);
        g_bufMem[(uint64_t)b] = BufBind{(uint64_t)m, off};
    }
    return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkBindBufferMemory2(VkDevice device, uint32_t n, const VkBindBufferMemoryInfo* bi) {
    VkResult r = Dev(device)->BindBufferMemory2(device, n, bi);
    if (r == VK_SUCCESS && TrackUploads()) {
        std::lock_guard<std::mutex> l(g_st);
        for (uint32_t i = 0; i < n; ++i) g_bufMem[(uint64_t)bi[i].buffer] = BufBind{(uint64_t)bi[i].memory, bi[i].memoryOffset};
    }
    return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkMapMemory(VkDevice device, VkDeviceMemory m, VkDeviceSize off,
                                                       VkDeviceSize size, VkMemoryMapFlags fl, void** pp) {
    VkResult r = Dev(device)->MapMemory(device, m, off, size, fl, pp);
    if (r == VK_SUCCESS && TrackUploads() && pp && *pp) {
        std::lock_guard<std::mutex> l(g_st);
        g_memMap[(uint64_t)m] = MemMap{(uint8_t*)*pp, off, size};
    }
    return r;
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkUnmapMemory(VkDevice device, VkDeviceMemory m) {
    if (TrackUploads()) {
        std::lock_guard<std::mutex> l(g_st);
        g_memMap.erase((uint64_t)m);
    }
    Dev(device)->UnmapMemory(device, m);
}

static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkAllocateMemory(VkDevice device, const VkMemoryAllocateInfo* ai,
                                                            const VkAllocationCallbacks* a, VkDeviceMemory* m) {
    VkResult r = Dev(device)->AllocateMemory(device, ai, a, m);
    if (r == VK_SUCCESS) MemAdd(*m, ai->allocationSize, kMemGame);
    else Log("vkAllocateMemory: the game's %llu MB (type %u) FAILED (%d); %s", (unsigned long long)(ai->allocationSize >> 20),
             ai->memoryTypeIndex, (int)r, MemLine("then").c_str());
    return r;
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkFreeMemory(VkDevice device, VkDeviceMemory m, const VkAllocationCallbacks* a) {
    MemSub(m);
    if (TrackUploads()) {
        std::lock_guard<std::mutex> l(g_st);
        g_memMap.erase((uint64_t)m);
    }
    Dev(device)->FreeMemory(device, m, a);
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdCopyBufferToImage(VkCommandBuffer cb, VkBuffer buf, VkImage img,
                                                              VkImageLayout il, uint32_t n, const VkBufferImageCopy* rg) {
    EdTouch(cb, (uint64_t)img, "a transfer into the world images");
    if (g_panelScale) {
        std::lock_guard<std::mutex> l(g_st);
        RtTransfer((uint64_t)img, "an upload into");
    }
    DeviceData* dd = Dev(cb);
    dd->CmdCopyBufferToImage(cb, buf, img, il, n, rg);
    GtStamp(dd, cb, kGtTransfer << 8 | 255);
    if (g_redraw) {
        std::string m = MakeTwin(dd, cb, buf, img, n, rg);
        if (!m.empty()) Log("%s", m.c_str());
    }
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkDestroyImage(VkDevice device, VkImage img, const VkAllocationCallbacks* a) {
    if (g_spCache || g_picCache) {
        std::lock_guard<std::mutex> l(g_st);
        SpTouch((uint64_t)img, false);
    }
    if (g_redraw || g_panelScale) {
        std::lock_guard<std::mutex> l(g_st);
        if (g_redraw) BuryTwin((uint64_t)img);
        auto t = g_rtImgs.find((uint64_t)img);
        // freed at once: the game may destroy an image only once its submitted work on it is done (Vulkan spec), and its
        // twin was used only in that work. The first-launch expansion import destroys some 500 panels between two
        // submits, so twins kept until a fence after the next submit held 200 MB and more.
        // shortcut: trusts the game to follow that rule (it has in every run); a game that breaks it would need the
        // twins kept until a fence again
        if (t != g_rtImgs.end()) {
            FreeRtImg(Dev(device), t->second), ++g_rtFreed;
            g_rtImgs.erase(t);
            StaleRtShadows();
        }
        BuryRtPrev((uint64_t)img);
    }
    if (g_edgeDepth > 0) {  // edge_depth=: forget the world image; the copy of a depth image is destroyed a few frames on
        std::lock_guard<std::mutex> l(g_st);
        g_edImgs.erase((uint64_t)img);
        for (auto it = g_edImgs.begin(); it != g_edImgs.end();)  // world images drawn with this depth: learned again
            it = it->second == (uint64_t)img ? g_edImgs.erase(it) : std::next(it);
        auto c = g_edCopies.find((uint64_t)img);
        if (c != g_edCopies.end()) {
            if (c->second.img) g_edGrave.emplace_back(g_frames + kGraveFrames, c->second);
            g_edCopies.erase(c);
        }
        for (auto it = g_edCopies.begin(); it != g_edCopies.end();) {  // edge_aa_prepass=: our view of this world image
            if (it->second.cimg == (uint64_t)img) {
                // the view goes with the image (the game has waited for every use of it); the rest a few frames on
                if (it->second.cview) Dev(device)->DestroyImageView(device, it->second.cview, nullptr);
                it->second.cview = VK_NULL_HANDLE;
                if (it->second.img) g_edGrave.emplace_back(g_frames + kGraveFrames, it->second);
                it = g_edCopies.erase(it);
            } else {
                ++it;
            }
        }
        g_viewFmt.erase((uint64_t)img);
    }
    {
        std::lock_guard<std::mutex> l(g_st);
        g_images.erase((uint64_t)img);
    }
    Dev(device)->DestroyImage(device, img, a);
}


static void OnUpload2(const VkCopyBufferToImageInfo2* ci) {
    std::lock_guard<std::mutex> l(g_st);
    if (g_redraw) BuryTwin((uint64_t)ci->dstImage);  // twins come from vkCmdCopyBufferToImage only: this upload ends the image's twin
    if (g_panelScale) RtTransfer((uint64_t)ci->dstImage, "an upload into");
}

// the "2" transfers as their first versions: a panel image read after its twin was drawn gets the twin's pixels first
static void OnTransfer2(VkCommandBuffer cb, VkImage src, VkImageLayout sl, VkImage dst, const char* into, const char* from) {
    if (g_panelScale) {
        {
            std::lock_guard<std::mutex> l(g_st);
            RtTransfer((uint64_t)dst, into);
        }
        RtReadBack(cb, src, sl, from);
    }
    EdTouch(cb, (uint64_t)dst, "a transfer into the world images");
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdCopyBufferToImage2(VkCommandBuffer cb, const VkCopyBufferToImageInfo2* ci) {
    OnUpload2(ci);
    EdTouch(cb, (uint64_t)ci->dstImage, "a transfer into the world images");
    Dev(cb)->CmdCopyBufferToImage2(cb, ci);
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdCopyBufferToImage2KHR(VkCommandBuffer cb, const VkCopyBufferToImageInfo2* ci) {
    OnUpload2(ci);
    EdTouch(cb, (uint64_t)ci->dstImage, "a transfer into the world images");
    Dev(cb)->CmdCopyBufferToImage2KHR(cb, ci);
}

// Commands seen for edge_defer_copy= (a waiting depth copy is recorded before them: the end of the command buffer,
// secondary command buffers, transfers into the world images, passes begun another way) and for sprite_cache= (a
// transfer into a texture drops its copies, via EdTouch).
static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkEndCommandBuffer(VkCommandBuffer cb) {
    EdFlush(cb, 3, "the end of the command buffer");
    return Dev(cb)->EndCommandBuffer(cb);
}
static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdExecuteCommands(VkCommandBuffer cb, uint32_t n, const VkCommandBuffer* cbs) {
    EdFlush(cb, 3, "secondary command buffers");  // (inside a pass: one that attaches no world image, see EdFlush)
    Dev(cb)->CmdExecuteCommands(cb, n, cbs);
}
static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdClearDepthStencilImage(VkCommandBuffer cb, VkImage img, VkImageLayout il,
                                                                   const VkClearDepthStencilValue* v, uint32_t n,
                                                                   const VkImageSubresourceRange* r) {
    EdTouch(cb, (uint64_t)img, "a transfer into the world images");
    Dev(cb)->CmdClearDepthStencilImage(cb, img, il, v, n, r);
    // panel_scale=: the clear is repeated on the twin, as colour clears are. A panel drawn with depth testing (the
    // game's event inset, a small 3D view, clears its depth this way and loads it in the pass) otherwise draws into a
    // twin depth that was never cleared, and nothing passes the depth test: the inset stayed grey.
    // A shared depth twin (GetRtDepth) is not cleared here: the value is kept and the twin pass clears it.
    if (g_panelScale && v) {
        std::lock_guard<std::mutex> l(g_st);
        auto t = g_rtImgs.find((uint64_t)img);
        if (t != g_rtImgs.end() && t->second.shared) {
            t->second.clearPending = true, t->second.clearV = *v;
            return;
        }
    }
    std::vector<VkImageSubresourceRange> rr;
    if (VkImage twin = RtClearTwin(img, n, r, rr)) {
        Dev(cb)->CmdClearDepthStencilImage(cb, twin, il, v, (uint32_t)rr.size(), rr.data());
        std::lock_guard<std::mutex> l(g_st);
        if (!g_rtDepthClears++) g_deferLog.push_back("panel scale: a depth clear repeated on a twin (a panel drawn with depth)");
    }
}
static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdResolveImage(VkCommandBuffer cb, VkImage src, VkImageLayout sl, VkImage dst,
                                                         VkImageLayout dl, uint32_t n, const VkImageResolve* r) {
    EdTouch(cb, (uint64_t)dst, "a transfer into the world images");
    Dev(cb)->CmdResolveImage(cb, src, sl, dst, dl, n, r);
}
static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdCopyImage2(VkCommandBuffer cb, const VkCopyImageInfo2* ci) {
    OnTransfer2(cb, ci->srcImage, ci->srcImageLayout, ci->dstImage, "a copy into", "a copy from");
    Dev(cb)->CmdCopyImage2(cb, ci);
}
static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdCopyImage2KHR(VkCommandBuffer cb, const VkCopyImageInfo2* ci) {
    OnTransfer2(cb, ci->srcImage, ci->srcImageLayout, ci->dstImage, "a copy into", "a copy from");
    Dev(cb)->CmdCopyImage2KHR(cb, ci);
}
static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdBlitImage2(VkCommandBuffer cb, const VkBlitImageInfo2* bi) {
    OnTransfer2(cb, bi->srcImage, bi->srcImageLayout, bi->dstImage, "a blit into", "a blit from");
    Dev(cb)->CmdBlitImage2(cb, bi);
}
static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdBlitImage2KHR(VkCommandBuffer cb, const VkBlitImageInfo2* bi) {
    OnTransfer2(cb, bi->srcImage, bi->srcImageLayout, bi->dstImage, "a blit into", "a blit from");
    Dev(cb)->CmdBlitImage2KHR(cb, bi);
}
static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdResolveImage2(VkCommandBuffer cb, const VkResolveImageInfo2* ri) {
    EdTouch(cb, (uint64_t)ri->dstImage, "a transfer into the world images");
    Dev(cb)->CmdResolveImage2(cb, ri);
}
static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdResolveImage2KHR(VkCommandBuffer cb, const VkResolveImageInfo2* ri) {
    EdTouch(cb, (uint64_t)ri->dstImage, "a transfer into the world images");
    Dev(cb)->CmdResolveImage2KHR(cb, ri);
}
static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdBeginRenderPass2(VkCommandBuffer cb, const VkRenderPassBeginInfo* rp,
                                                             const VkSubpassBeginInfo* sb) {
    EdFlush(cb, 3, "a pass begun another way");
    Dev(cb)->CmdBeginRenderPass2(cb, rp, sb);
}
static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdBeginRenderPass2KHR(VkCommandBuffer cb, const VkRenderPassBeginInfo* rp,
                                                                const VkSubpassBeginInfo* sb) {
    EdFlush(cb, 3, "a pass begun another way");
    Dev(cb)->CmdBeginRenderPass2KHR(cb, rp, sb);
}
static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdBeginRendering(VkCommandBuffer cb, const VkRenderingInfo* ri) {
    EdFlush(cb, 3, "a pass begun another way");
    Dev(cb)->CmdBeginRendering(cb, ri);
}
static VKAPI_ATTR void VKAPI_CALL Layer_vkCmdBeginRenderingKHR(VkCommandBuffer cb, const VkRenderingInfo* ri) {
    EdFlush(cb, 3, "a pass begun another way");
    Dev(cb)->CmdBeginRenderingKHR(cb, ri);
}

// g_dualSrc: true only while every live device has dualSrcBlend, so no device gets dual-source shaders it cannot run
// (the caller holds g_dispMtx; readers of g_dualSrc take g_st or no lock: it changes only when a device comes or goes)
static void DualSrcUpdate() {
    bool all = !g_devices.empty();
    for (auto& kv : g_devices) all = all && kv.second->dualSrc;
    g_dualSrc = all;
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkDestroyDevice(VkDevice device, const VkAllocationCallbacks* a) {
    WriteSummary("device destroyed");
    DeviceData* dd = Dev(device);
    void* key = Key(device);
    {
        // Destroying the pools frees every set of ours (shadows, edge and sprite-cache sets: none is freed one by one
        // below)
        std::lock_guard<std::mutex> l(g_st);
        for (auto& kv : g_sets) kv.second.shadows.clear();
        g_shadowGrave.clear();
        for (VkDescriptorPool p : dd->ownPools) dd->DestroyDescriptorPool(device, p, nullptr);
        for (VkQueryPool& p : g_gt.pool)
            if (p && dd->DestroyQueryPool) dd->DestroyQueryPool(device, p, nullptr), p = VK_NULL_HANDLE;
        dd->ownPools.clear();
        for (auto& kv : g_altPipe) dd->DestroyPipeline(device, kv.second, nullptr);
        g_altPipe.clear();
        for (auto& kv : g_smoothModule) dd->DestroyShaderModule(device, kv.second, nullptr);
        g_smoothModule.clear();
        for (auto& kv : g_straightModule) dd->DestroyShaderModule(device, kv.second, nullptr);
        g_straightModule.clear();
        for (auto& kv : g_portPipe) dd->DestroyPipeline(device, kv.second, nullptr);
        g_portPipe.clear();
        for (auto& kv : g_portModule) dd->DestroyShaderModule(device, kv.second, nullptr);
        g_portModule.clear();
        for (auto& kv : g_portStraightModule) dd->DestroyShaderModule(device, kv.second, nullptr);
        g_portStraightModule.clear();
        for (auto& kv : g_twins)
            for (auto& t : kv.second) FreeTwin(dd, t);
        g_twins.clear();
        g_atlasSrc.clear();
        g_icons.clear();
        g_twinWant.clear();
        for (auto& g : g_twinGrave) FreeTwin(dd, g.second);
        g_twinGrave.clear();
        for (auto& kv : g_rtFbs) dd->DestroyFramebuffer(device, kv.second.fb, nullptr);
        g_rtFbs.clear();
        for (auto& g : g_rtFbGrave) dd->DestroyFramebuffer(device, g.second, nullptr);
        g_rtFbGrave.clear();
        for (auto& g : g_edGrave) g.second.ds = g.second.fds = g.second.pds = g.second.mds = VK_NULL_HANDLE, EdFree(dd, g.second);
        g_edGrave.clear();
        for (auto& kv : g_edCopies) kv.second.ds = kv.second.fds = kv.second.pds = kv.second.mds = VK_NULL_HANDLE, EdFree(dd, kv.second);
        g_edCopies.clear();
        g_viewFmt.clear();
        // the flag, products and mask passes' pipelines and layouts (made again for another device)
        if (g_fgPipe) dd->DestroyPipeline(device, g_fgPipe, nullptr);
        if (g_fgLayout) dd->DestroyPipelineLayout(device, g_fgLayout, nullptr);
        if (g_fgDsl) dd->DestroyDescriptorSetLayout(device, g_fgDsl, nullptr);
        g_fgPipe = VK_NULL_HANDLE, g_fgLayout = VK_NULL_HANDLE, g_fgDsl = VK_NULL_HANDLE;
        if (g_ppPipe) dd->DestroyPipeline(device, g_ppPipe, nullptr);
        if (g_ppLayout) dd->DestroyPipelineLayout(device, g_ppLayout, nullptr);
        if (g_ppDsl) dd->DestroyDescriptorSetLayout(device, g_ppDsl, nullptr);
        g_ppPipe = VK_NULL_HANDLE, g_ppLayout = VK_NULL_HANDLE, g_ppDsl = VK_NULL_HANDLE;
        if (g_mkPipe) dd->DestroyPipeline(device, g_mkPipe, nullptr);
        if (g_mkLayout) dd->DestroyPipelineLayout(device, g_mkLayout, nullptr);
        if (g_mkDsl) dd->DestroyDescriptorSetLayout(device, g_mkDsl, nullptr);
        g_mkPipe = VK_NULL_HANDLE, g_mkLayout = VK_NULL_HANDLE, g_mkDsl = VK_NULL_HANDLE;
        g_edImgs.clear();
        for (auto& kv : g_worldDepthPipe) dd->DestroyPipeline(device, kv.second.pipe, nullptr);
        g_worldDepthPipe.clear();
        for (auto& kv : g_edLayouts) dd->DestroyPipelineLayout(device, kv.second, nullptr);
        g_edLayouts.clear();
        if (g_edDsl) dd->DestroyDescriptorSetLayout(device, g_edDsl, nullptr);
        if (g_edSampler) dd->DestroySampler(device, g_edSampler, nullptr);
        if (g_edLinear) dd->DestroySampler(device, g_edLinear, nullptr);
        g_edDsl = VK_NULL_HANDLE, g_edSampler = g_edLinear = VK_NULL_HANDLE;
        for (auto& kv : g_rtImgs) FreeRtImg(dd, kv.second);
        g_rtImgs.clear();
        for (auto& g : g_rtImgGrave) FreeRtImg(dd, g.second);
        g_rtImgGrave.clear();
        for (auto& kv : g_rtPrev) FreeRtImg(dd, kv.second);
        g_rtPrev.clear(), g_rtFbCi.clear();
        for (auto& kv : g_rtDepth) FreeRtImg(dd, kv.second.first);  // (none left once every panel has freed its share)
        g_rtDepth.clear();
        // world twins of #15 pipelines and modules the game left alive; handles of the dying device forgotten
        for (auto& kv : g_worldPipe) dd->DestroyPipeline(device, kv.second, nullptr);
        for (auto& kv : g_worldModule) dd->DestroyShaderModule(device, kv.second, nullptr);
        g_worldPipe.clear(), g_worldModule.clear(), g_worldSrc.clear(), g_seamModules.clear();
        g_images.clear(), g_views.clear(), g_rpInit.clear(), g_rpFinal.clear(), g_rpLoad.clear(), g_swapchains.clear();
        // sprite_cache=: the copies and the bake's objects
        auto spDrop = [&](SpCopy& c) {
            for (int k = 0; k < 2; ++k) c.bakeDs[k] = c.rdDs[k] = VK_NULL_HANDLE;
            SpFree(dd, c);
        };
        for (auto& kv : g_spCopies) spDrop(kv.second);
        for (auto& g : g_spGrave) spDrop(g.second);
        g_spCopies.clear(), g_spGrave.clear(), g_spWant.clear(), g_spWanted.clear(), g_spFailed.clear(), g_spUp.clear();
        g_spBytes = 0;
        for (auto& kv : g_spReadPipe) dd->DestroyPipeline(device, kv.second, nullptr);
        g_spReadPipe.clear();
        for (auto* tm : {&g_spBakeModule, &g_spReadModule})
            for (auto& kv : *tm) dd->DestroyShaderModule(device, kv.second, nullptr);
        g_spBakeModule.clear(), g_spReadModule.clear(), g_spReadMarks.clear();
        if (g_spBakeLayout) dd->DestroyPipelineLayout(device, g_spBakeLayout, nullptr);
        if (g_spBakeDsl) dd->DestroyDescriptorSetLayout(device, g_spBakeDsl, nullptr);
        for (VkPipeline& p : g_spBakePipe)
            if (p) dd->DestroyPipeline(device, p, nullptr), p = VK_NULL_HANDLE;
        for (VkRenderPass& rp : g_spRp)
            if (rp) dd->DestroyRenderPass(device, rp, nullptr), rp = VK_NULL_HANDLE;
        if (g_spSampler) dd->DestroySampler(device, g_spSampler, nullptr);
        if (g_spVb) dd->DestroyBuffer(device, g_spVb, nullptr);
        if (g_spVbMem) dd->FreeMemory(device, g_spVbMem, nullptr);
        g_spBakeLayout = VK_NULL_HANDLE, g_spBakeDsl = VK_NULL_HANDLE;
        g_spSampler = VK_NULL_HANDLE, g_spVb = VK_NULL_HANDLE, g_spVbMem = VK_NULL_HANDLE, g_spVbReady = false;
        for (bool& b : g_spBakeTried) b = false;
    }
    dd->DestroyDevice(device, a);
    {
        std::lock_guard<std::mutex> l(g_dispMtx);
        g_devices.erase(key);
        DualSrcUpdate();
    }
    delete dd;
    LogC("vkDestroyDevice");
}

// pass-through (outside the game): only the layer's DeviceData goes with the device
static VKAPI_ATTR void VKAPI_CALL Layer_vkDestroyDevicePass(VkDevice device, const VkAllocationCallbacks* a) {
    DeviceData* dd = device ? Dev(device) : nullptr;
    if (!dd) return;
    void* key = Key(device);
    dd->DestroyDevice(device, a);
    {
        std::lock_guard<std::mutex> l(g_dispMtx);
        g_devices.erase(key);
        DualSrcUpdate();
    }
    delete dd;
}

static PFN_vkVoidFunction DeviceIntercept(const char* n) {
#define X(name) \
    if (!strcmp(n, #name)) return reinterpret_cast<PFN_vkVoidFunction>(&Layer_##name);
    X(vkDestroyDevice)
    X(vkCreateSampler)
    X(vkCreateShaderModule)
    X(vkCreateGraphicsPipelines)
    X(vkCreatePipelineLayout)
    X(vkAllocateCommandBuffers)
    X(vkCreateImage)
    X(vkCreateImageView)
    X(vkCreateFramebuffer)
    X(vkCreateRenderPass)
    X(vkCmdClearAttachments)
    X(vkCmdClearColorImage)
    X(vkCmdCopyImageToBuffer)
    X(vkCmdCopyImageToBuffer2)
    X(vkCmdCopyImageToBuffer2KHR)
    X(vkCmdSetScissor)
    X(vkCmdEndRenderPass)
    X(vkDestroyFramebuffer)
    X(vkDestroyRenderPass)
    X(vkDestroyImageView)
    X(vkCmdPipelineBarrier)
    X(vkCmdPipelineBarrier2)
    X(vkCmdPipelineBarrier2KHR)
    X(vkCreateDescriptorSetLayout)
    X(vkAllocateDescriptorSets)
    X(vkUpdateDescriptorSets)
    X(vkUpdateDescriptorSetWithTemplate)
    X(vkUpdateDescriptorSetWithTemplateKHR)
    X(vkCreateSwapchainKHR)
    X(vkGetSwapchainImagesKHR)
    X(vkQueuePresentKHR)
    X(vkBeginCommandBuffer)
    X(vkCmdBeginRenderPass)
    X(vkCmdBindPipeline)
    X(vkCmdBindDescriptorSets)
    X(vkCmdDraw)
    X(vkCmdDrawIndexed)
    X(vkCmdBindVertexBuffers)
    X(vkCmdSetViewport)
    X(vkCmdPushConstants)
    X(vkQueueSubmit)
    X(vkQueueSubmit2)
    X(vkQueueSubmit2KHR)
    X(vkCmdBlitImage)
    X(vkCmdCopyImage)
    X(vkDestroySampler)
    X(vkFreeDescriptorSets)
    X(vkResetDescriptorPool)
    X(vkDestroyDescriptorPool)
    X(vkDestroyShaderModule)
    X(vkDestroyPipeline)
    X(vkBindBufferMemory)
    X(vkBindBufferMemory2)
    X(vkMapMemory)
    X(vkUnmapMemory)
    X(vkAllocateMemory)
    X(vkFreeMemory)
    X(vkCmdCopyBufferToImage)
    X(vkCmdCopyBufferToImage2)
    X(vkCmdCopyBufferToImage2KHR)
    X(vkDestroyImage)
    X(vkEndCommandBuffer)
    X(vkCmdExecuteCommands)
    X(vkCmdClearDepthStencilImage)
    X(vkCmdResolveImage)
    X(vkCmdCopyImage2)
    X(vkCmdCopyImage2KHR)
    X(vkCmdBlitImage2)
    X(vkCmdBlitImage2KHR)
    X(vkCmdResolveImage2)
    X(vkCmdResolveImage2KHR)
    X(vkCmdBeginRenderPass2)
    X(vkCmdBeginRenderPass2KHR)
    X(vkCmdBeginRendering)
    X(vkCmdBeginRenderingKHR)
#undef X
    return nullptr;
}

// ---------------------------------------------------------------------------------------------
// Instance-level intercepts
// ---------------------------------------------------------------------------------------------
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Layer_vkGetInstanceProcAddr(VkInstance instance, const char* name);
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Layer_vkGetDeviceProcAddr(VkDevice device, const char* name);

static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkCreateInstance(const VkInstanceCreateInfo* ci,
                                                            const VkAllocationCallbacks* a, VkInstance* p) {
    auto* li = (VkLayerInstanceCreateInfo*)ci->pNext;
    while (li && !(li->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO && li->function == VK_LAYER_LINK_INFO))
        li = (VkLayerInstanceCreateInfo*)li->pNext;
    if (!li) return VK_ERROR_INITIALIZATION_FAILED;
    PFN_vkGetInstanceProcAddr gipa = li->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    li->u.pLayerInfo = li->u.pLayerInfo->pNext;
    g_passGipa = gipa;

    auto create = (PFN_vkCreateInstance)gipa(VK_NULL_HANDLE, "vkCreateInstance");
    VkResult r = create(ci, a, p);
    if (r != VK_SUCCESS) {
        if (g_active) LogC("vkCreateInstance failed: %d", (int)r);
        return r;
    }
    {
        std::lock_guard<std::mutex> l(g_dispMtx);
        g_lastInstance = *p;  // needed by vkCreateDevice in both modes
        g_instByKey[Key(*p)] = *p;
    }
    if (!g_active) return r;  // pass-through outside the game: no logging; only vkCreateDevice / vkDestroyDevice stay
                              // intercepted (the layer's own device bookkeeping)
    auto* id = new InstanceData{};
    id->gipa = gipa;
    id->DestroyInstance = (PFN_vkDestroyInstance)gipa(*p, "vkDestroyInstance");
    // a Vulkan 1.0 instance knows this function only through its extension (else the loader's stand-in answers without
    // the budget: 0 MB everywhere)
    if (ci->pApplicationInfo && ci->pApplicationInfo->apiVersion >= VK_API_VERSION_1_1)
        id->GetPhysicalDeviceMemoryProperties2 =
            (PFN_vkGetPhysicalDeviceMemoryProperties2)gipa(*p, "vkGetPhysicalDeviceMemoryProperties2");
    for (uint32_t i = 0; !id->GetPhysicalDeviceMemoryProperties2 && i < ci->enabledExtensionCount; ++i)
        if (!strcmp(ci->ppEnabledExtensionNames[i], VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME))
            id->GetPhysicalDeviceMemoryProperties2 =
                (PFN_vkGetPhysicalDeviceMemoryProperties2)gipa(*p, "vkGetPhysicalDeviceMemoryProperties2KHR");
    id->GetPhysicalDeviceProperties = (PFN_vkGetPhysicalDeviceProperties)gipa(*p, "vkGetPhysicalDeviceProperties");
    id->GetPhysicalDeviceMemoryProperties =
        (PFN_vkGetPhysicalDeviceMemoryProperties)gipa(*p, "vkGetPhysicalDeviceMemoryProperties");
    id->GetPhysicalDeviceSurfaceCapabilitiesKHR =
        (PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR)gipa(*p, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
    {
        std::lock_guard<std::mutex> l(g_dispMtx);
        g_instances[Key(*p)] = id;
    }
    std::string ext;
    for (uint32_t i = 0; i < ci->enabledExtensionCount; ++i) ext += std::string(" ") + ci->ppEnabledExtensionNames[i];
    const VkApplicationInfo* ai = ci->pApplicationInfo;
    LogC("vkCreateInstance: app='%s' engine='%s' apiVersion=%u.%u.%u extensions:%s",
        ai && ai->pApplicationName ? ai->pApplicationName : "", ai && ai->pEngineName ? ai->pEngineName : "",
        ai ? VK_API_VERSION_MAJOR(ai->apiVersion) : 0, ai ? VK_API_VERSION_MINOR(ai->apiVersion) : 0,
        ai ? VK_API_VERSION_PATCH(ai->apiVersion) : 0, ext.c_str());
    return r;
}

static VKAPI_ATTR void VKAPI_CALL Layer_vkDestroyInstance(VkInstance instance, const VkAllocationCallbacks* a) {
    if (!instance) return;
    InstanceData* id = Inst(instance);
    if (!id) return;  // created while inactive; vkDestroyInstance is not intercepted then
    void* key = Key(instance);
    id->DestroyInstance(instance, a);
    {
        std::lock_guard<std::mutex> l(g_dispMtx);
        g_instances.erase(key);
        g_instByKey.erase(key);
        if (g_lastInstance == instance) g_lastInstance = VK_NULL_HANDLE;
    }
    delete id;
    LogC("vkDestroyInstance");
}

// three swapchain images (always on): the surface reports at least 3 as its minImageCount. With the 2 images the game
// asks for (FIFO), its CPU work and the GPU's run one after the other; once both together pass one refresh, every frame
// waits for a second vblank (30 fps). The game raises its count to minImageCount (capped at maxImageCount) and makes
// one colour+depth framebuffer per image it gets, so it asks for 3 itself and draws into all of them; nothing in
// Sims.exe changes. (Asking the driver for 3 behind the game's back left the third image without a framebuffer, and the
// game crashed.) A surface whose maxImageCount is 1 or 2 is left alone.
static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkGetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice pd, VkSurfaceKHR surface,
                                                                                       VkSurfaceCapabilitiesKHR* caps) {
    InstanceData* id = Inst(pd);
    if (!id) {  // the physical device's key unknown: the last instance, as in vkCreateDevice
        VkInstance last;
        {
            std::lock_guard<std::mutex> l(g_dispMtx);
            last = g_lastInstance;
        }
        id = last ? Inst(last) : nullptr;
    }
    if (!id || !id->GetPhysicalDeviceSurfaceCapabilitiesKHR) return VK_ERROR_INITIALIZATION_FAILED;
    const VkResult r = id->GetPhysicalDeviceSurfaceCapabilitiesKHR(pd, surface, caps);
    InterlockedExchange(&g_swapAsked, 1);
    static bool logged = false;  // once: the game asks again for every swapchain
    if (r != VK_SUCCESS) return r;
    const uint32_t real = caps->minImageCount;
    const bool fits = caps->maxImageCount == 0 || caps->maxImageCount >= 3;
    if (fits && real < 3) caps->minImageCount = 3;
    if (!logged) {
        logged = true;
        if (fits) LogC("swapchain images: the surface's minImageCount %u given as %u (maxImageCount %u): the game asks for that many swapchain images",
                      real, caps->minImageCount, caps->maxImageCount);
        else LogC("swapchain images: NOT applied: the surface allows at most %u swapchain images", caps->maxImageCount);
    }
    return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL Layer_vkCreateDevice(VkPhysicalDevice pd, const VkDeviceCreateInfo* ci,
                                                          const VkAllocationCallbacks* a, VkDevice* p) {
    auto* li = (VkLayerDeviceCreateInfo*)ci->pNext;
    while (li && !(li->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO && li->function == VK_LAYER_LINK_INFO))
        li = (VkLayerDeviceCreateInfo*)li->pNext;
    if (!li) return VK_ERROR_INITIALIZATION_FAILED;
    PFN_vkGetInstanceProcAddr gipa = li->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    PFN_vkGetDeviceProcAddr gdpa = li->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    li->u.pLayerInfo = li->u.pLayerInfo->pNext;

    VkInstance inst;
    bool instKnown;
    {
        std::lock_guard<std::mutex> l(g_dispMtx);
        auto it = g_instByKey.find(Key(pd));
        instKnown = it != g_instByKey.end();
        inst = instKnown ? it->second : g_lastInstance;
    }
    if (!instKnown && g_active) LogC("vkCreateDevice: the physical device's instance is unknown (its dispatch key); using the last instance");
    auto create = (PFN_vkCreateDevice)gipa(inst, "vkCreateDevice");
    // seam_blend= (read here: the config is loaded after the device): the sprites' marks need dual-source blending
    VkDeviceCreateInfo dci = *ci;
    VkPhysicalDeviceFeatures dfeat{};
    bool wantDual = false;
    if (g_active) {  // pass-through outside the game: the application's features are left alone
        wchar_t sb[256] = {};
        const Ini ini;  // as LoadConfig reads it
        ini.Val(L"seam_blend", kDefSeamBlend, L"", sb);
        for (const wchar_t* q = sb; *q && !wantDual; ++q) wantDual = *q >= L'0' && *q <= L'9';
        ini.Val(L"hole_fill", kDefHoleFill, L"", sb);  // hole_fill needs it as well
        for (const wchar_t* q = sb; *q && !wantDual; ++q) wantDual = *q >= L'0' && *q <= L'9';
    }
    bool dual = false;
    if (wantDual) {
        auto gpf = (PFN_vkGetPhysicalDeviceFeatures)gipa(inst, "vkGetPhysicalDeviceFeatures");
        VkPhysicalDeviceFeatures have{};
        if (gpf) gpf(pd, &have);
        if (have.dualSrcBlend) {
            VkPhysicalDeviceFeatures2* f2 = nullptr;
            for (auto* n = (VkBaseOutStructure*)ci->pNext; n; n = n->pNext)
                if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2) f2 = (VkPhysicalDeviceFeatures2*)n;
            if (f2) {
                f2->features.dualSrcBlend = VK_TRUE;  // the game's own chain: one more feature
            } else {
                if (ci->pEnabledFeatures) dfeat = *ci->pEnabledFeatures;
                dfeat.dualSrcBlend = VK_TRUE;
                dci.pEnabledFeatures = &dfeat;
            }
            dual = true;
        }
    }
    VkResult r = create(pd, &dci, a, p);
    if (r != VK_SUCCESS) {
        if (g_active) LogC("vkCreateDevice failed: %d", (int)r);
        return r;
    }
    auto* dd = new DeviceData{};
    VkDevice d = *p;
    dd->device = d;
    dd->gdpa = gdpa;
    dd->dualSrc = dual;
#define F(name) dd->name = (PFN_vk##name)gdpa(d, "vk" #name);
    RL_DEVICE_FUNCS(F)
#undef F
    size_t others;
    {
        std::lock_guard<std::mutex> l(g_dispMtx);
        others = g_devices.size();
        g_devices[Key(d)] = dd;
        DualSrcUpdate();
    }
    if (!g_active) return r;  // pass-through: Layer_vkGetDeviceProcAddr forwards every name but vkDestroyDevice
    // shortcut: the layer's state is global, for one device (one per session in every log); a second live device would
    // share it, so it is only logged; make the state per device if this line ever shows
    if (others) LogC("vkCreateDevice: %u other device(s) alive: the layer's state is shared (not supported)", (unsigned)others);
    InstanceData* id = inst ? Inst(inst) : nullptr;
    if (id && id->GetPhysicalDeviceMemoryProperties) id->GetPhysicalDeviceMemoryProperties(pd, &dd->memProps);
    if (id && id->GetPhysicalDeviceProperties) {
        VkPhysicalDeviceProperties props{};
        id->GetPhysicalDeviceProperties(pd, &props);
        dd->tsPeriod = props.limits.timestampPeriod;
        g_spSubPix = props.limits.subPixelPrecisionBits ? props.limits.subPixelPrecisionBits : 8;
        dd->tsOk = props.limits.timestampComputeAndGraphics == VK_TRUE;
        g_memMaxAllocs = props.limits.maxMemoryAllocationCount;
        // the memory: lines' heap figures, when the device has VK_EXT_memory_budget (queried, need not be enabled) and
        // the instance can ask for them
        auto enumExt = (PFN_vkEnumerateDeviceExtensionProperties)id->gipa(inst, "vkEnumerateDeviceExtensionProperties");
        uint32_t ne = 0;
        if (enumExt && enumExt(pd, nullptr, &ne, nullptr) == VK_SUCCESS) {
            std::vector<VkExtensionProperties> ex(ne);
            if (enumExt(pd, nullptr, &ne, ex.data()) == VK_SUCCESS)
                for (auto& e : ex)
                    if (!strcmp(e.extensionName, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME) && props.apiVersion >= VK_API_VERSION_1_1)
                        g_memPd = pd, g_memProps2 = id->GetPhysicalDeviceMemoryProperties2;
        }
        char b[400];
        snprintf(b, sizeof b, "%s (driver 0x%x, Vulkan %u.%u.%u)", props.deviceName, props.driverVersion,
                 VK_API_VERSION_MAJOR(props.apiVersion), VK_API_VERSION_MINOR(props.apiVersion),
                 VK_API_VERSION_PATCH(props.apiVersion));
        std::lock_guard<std::mutex> l(g_st);
        g_deviceName = b;
    }
    std::string ext;
    for (uint32_t i = 0; i < ci->enabledExtensionCount; ++i) ext += std::string(" ") + ci->ppEnabledExtensionNames[i];
    LogC("vkCreateDevice: %s extensions:%s", g_deviceName.c_str(), ext.c_str());
    LoadConfig();
    LogC("filter override: %s, targets: %s (reticulayer.ini, Ctrl+F11 toggles)", g_ovOn ? "ON" : "OFF",
        g_targetText.c_str());
    return r;
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Layer_vkGetDeviceProcAddr(VkDevice device, const char* name) {
    if (!strcmp(name, "vkGetDeviceProcAddr")) return reinterpret_cast<PFN_vkVoidFunction>(&Layer_vkGetDeviceProcAddr);
    DeviceData* dd = device ? Dev(device) : nullptr;
    if (!dd) return nullptr;
    PFN_vkVoidFunction next = dd->gdpa(device, name);
    if (!next) return nullptr;
    PFN_vkVoidFunction mine = g_active ? DeviceIntercept(name)
                             : !strcmp(name, "vkDestroyDevice") ? reinterpret_cast<PFN_vkVoidFunction>(&Layer_vkDestroyDevicePass)
                                                                : nullptr;
    return mine ? mine : next;
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Layer_vkGetInstanceProcAddr(VkInstance instance, const char* name) {
#define X(fn) \
    if (!strcmp(name, #fn)) return reinterpret_cast<PFN_vkVoidFunction>(&Layer_##fn);
    X(vkGetInstanceProcAddr)
    X(vkCreateInstance)
    X(vkCreateDevice)
    X(vkGetDeviceProcAddr)  // in both modes: in pass-through it still routes vkDestroyDevice to Layer_vkDestroyDevicePass
    if (!g_active) {
        if (!instance) return nullptr;
        return g_passGipa ? g_passGipa(instance, name) : nullptr;
    }
    X(vkDestroyInstance)
#undef X
    if (!instance) return nullptr;
    InstanceData* id = Inst(instance);
    if (!id) return nullptr;
    PFN_vkVoidFunction next = id->gipa(instance, name);
    if (!next) return nullptr;
    if (!strcmp(name, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR") && id->GetPhysicalDeviceSurfaceCapabilitiesKHR)
        return reinterpret_cast<PFN_vkVoidFunction>(&Layer_vkGetPhysicalDeviceSurfaceCapabilitiesKHR);
    PFN_vkVoidFunction mine = DeviceIntercept(name);
    return mine ? mine : next;
}

// ---------------------------------------------------------------------------------------------
// Exports
// ---------------------------------------------------------------------------------------------
extern "C" {

VKAPI_ATTR VkResult VKAPI_CALL vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface* v) {
    if (!v || v->sType != LAYER_NEGOTIATE_INTERFACE_STRUCT) return VK_ERROR_INITIALIZATION_FAILED;
    if (v->loaderLayerInterfaceVersion < 2) return VK_ERROR_INITIALIZATION_FAILED;
    v->loaderLayerInterfaceVersion = 2;
    v->pfnGetInstanceProcAddr = &Layer_vkGetInstanceProcAddr;
    v->pfnGetDeviceProcAddr = &Layer_vkGetDeviceProcAddr;
    v->pfnGetPhysicalDeviceProcAddr = nullptr;
    return VK_SUCCESS;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char* name) {
    return Layer_vkGetInstanceProcAddr(instance, name);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice device, const char* name) {
    return Layer_vkGetDeviceProcAddr(device, name);
}

// For the test harness (ovtest): what Ctrl+F11 does, without a key press, a window or a present.
void reticulayerTestSetOverride(int on) {
    g_ovOn = on != 0;
    Log("filter override %s (test harness)", g_ovOn ? "ON" : "OFF");
}

// For the test harness (ovtest): sprite_cache= counters since the start: draws that read a copy, copies made, copies now,
// copies that could not be made.
void reticulayerTestSpriteCache(uint64_t* out) {
    std::lock_guard<std::mutex> l(g_st);
    out[0] = g_spReadsTotal, out[1] = g_spMadeTotal, out[2] = g_spCopies.size(), out[3] = g_spFailed.size();
}

}  // extern "C"

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(h);
        InitPaths();
    }
    return TRUE;
}
