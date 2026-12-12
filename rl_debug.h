// rl_debug.h: Ctrl+F9 logging and vertex dumps (debug).
// Part of reticulayer.cpp's one translation unit, included there only.
#pragma once

// Ctrl+F9 (debug): the render passes and draws recorded during the next frame go to reticulayer.log as "seq" lines,
// runs of equal draws merged ("x N"). Image ids (I<n>) link a render pass's target to later reads of it.
static bool g_seqActive = false;
static std::vector<std::string> g_seqLines;
static std::unordered_map<VkCommandBuffer, int> g_seqCb;  // command buffer -> short number

static int SeqCbNo(VkCommandBuffer cb) {
    int& n = g_seqCb[cb];
    if (!n) n = (int)g_seqCb.size();
    return n;
}

static void SeqFlush(VkCommandBuffer cb, CbState& s) {
    if (s.seqCount && g_seqLines.size() < 20000) {
        char b[256];
        snprintf(b, sizeof b, "seq cb%d   %s x%u", SeqCbNo(cb), s.seqKey.c_str(), s.seqCount);
        g_seqLines.push_back(b);
    }
    s.seqKey.clear();
    s.seqCount = 0;
}
// Ctrl+F9: a text draw's vertex input, viewport and first vertices (read from the mapped vertex memory at record
// time), and the on-screen scale they imply: quad width in pixels / (u range * texture width).
static std::string VertexDump(const CbState& s, const PipeInfo& pi, uint32_t first, uint32_t count) {
    char b[1600];
    int n = 0;
    const VkViewport vp = s.vpSet ? (s.rtQ ? ScaleViewport(s.vp, s.rtQ) : s.vp) : pi.vp;  // panel_scale=: k times inside a twin
    n += snprintf(b + n, sizeof b - n, "P%d tex I%d %ux%u target %ux%u viewport %.1f,%.1f %.1fx%.1f (%s) stride %u attrs",
                  pi.id, s.texImg, s.texW, s.texH, s.tw, s.th, vp.x, vp.y, vp.width, vp.height,
                  s.vpSet ? "set" : pi.hasViewport ? (pi.dynViewport ? "dynamic, not set" : "static") : "none", pi.vStride);
    for (uint32_t a = 0; a < pi.vaN; ++a) n += snprintf(b + n, sizeof b - n, " %u:fmt%u@%u", pi.vaLoc[a], pi.vaFmt[a], pi.vaOff[a]);
    int posA, uvA;
    FindPosUv(pi, &posA, &uvA);
    if (posA >= 0 && pi.vaOff[posA] + 8 > pi.vStride) posA = -1;  // only attributes inside a vertex are read
    if (uvA >= 0 && pi.vaOff[uvA] + 8 > pi.vStride) uvA = -1;
    auto bi = g_bufMem.find(s.vb);
    auto mi = bi == g_bufMem.end() ? g_memMap.end() : g_memMap.find(bi->second.mem);
    if (!s.vb || !pi.vStride) return std::string(b) + "; no vertex buffer";
    if (bi == g_bufMem.end()) return std::string(b) + "; vertex buffer not tracked";
    if (mi == g_memMap.end()) return std::string(b) + "; vertex memory not mapped";
    const uint32_t nv = std::min<uint32_t>(count, 6);
    const uint64_t at = bi->second.off + s.vbOff + (uint64_t)first * pi.vStride;
    const uint64_t need = (uint64_t)nv * pi.vStride;
    if (at < mi->second.off || (mi->second.size != VK_WHOLE_SIZE && at + need > mi->second.off + mi->second.size))
        return std::string(b) + "; outside the mapping";
    std::vector<uint8_t> v((size_t)need);
    if (!SafeCopy(v.data(), mi->second.ptr + (at - mi->second.off), (size_t)need)) return std::string(b) + "; read faulted";
    n += snprintf(b + n, sizeof b - n, "; first %u, mapped:", first);
    float x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f, u0 = 1e30f, u1 = -1e30f, w0 = 1e30f, w1 = -1e30f;
    for (uint32_t i = 0; i < nv; ++i) {
        const uint8_t* p = v.data() + (size_t)i * pi.vStride;
        n += snprintf(b + n, sizeof b - n, " [");
        for (uint32_t f = 0; f < pi.vStride / 4 && f < 8; ++f) {
            float x;
            memcpy(&x, p + f * 4, 4);
            n += snprintf(b + n, sizeof b - n, f ? " %g" : "%g", x);
        }
        n += snprintf(b + n, sizeof b - n, "]");
        float px[2] = {}, uv[2] = {};
        if (posA >= 0) memcpy(px, p + pi.vaOff[posA], 8);
        if (uvA >= 0) memcpy(uv, p + pi.vaOff[uvA], 8);
        x0 = std::min(x0, px[0]); x1 = std::max(x1, px[0]);
        y0 = std::min(y0, px[1]); y1 = std::max(y1, px[1]);
        u0 = std::min(u0, uv[0]); u1 = std::max(u1, uv[0]);
        w0 = std::min(w0, uv[1]); w1 = std::max(w1, uv[1]);
        if (n > (int)sizeof b - 200) break;
    }
    if (posA >= 0 && uvA >= 0 && u1 > u0 && w1 > w0 && s.texW && s.texH) {
        const float dx = x1 - x0, dy = y1 - y0, tu = (u1 - u0) * s.texW, tv = (w1 - w0) * s.texH;
        const bool ndc = std::max(std::max(fabsf(x0), fabsf(x1)), std::max(fabsf(y0), fabsf(y1))) <= 1.001f;
        const float sx = ndc ? dx * vp.width / 2 : dx, sy = ndc ? dy * vp.height / 2 : dy;
        n += snprintf(b + n, sizeof b - n, "; quad %.2fx%.2f %s -> %.2fx%.2f px, %.2fx%.2f texels: scale %.3f x %.3f",
                      dx, dy, ndc ? "NDC" : "units", sx, sy, tu, tv, sx / tu, sy / tv);
    }
    if (s.pushSet) {
        n += snprintf(b + n, sizeof b - n, "; push");
        for (int i = 0; i < 16; ++i) n += snprintf(b + n, sizeof b - n, " %g", s.push[i]);
    } else
        n += snprintf(b + n, sizeof b - n, "; no push constants");
    float mx, my;
    if (MeasureScale(s, pi, first, count, &mx, &my)) n += snprintf(b + n, sizeof b - n, "; measured %.3f x %.3f", mx, my);
    return b;
}
