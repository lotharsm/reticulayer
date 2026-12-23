// rl_vertex.h: buffer and memory tracking and the vertex reads (MeasureScale, the quad maths).
// Part of reticulayer.cpp's one translation unit, included there only.
#pragma once

static VkViewport ScaleViewport(VkViewport v, uint32_t q);  // (rl_panel.h)

// Buffer and memory bindings and mappings are tracked (text_redraw=, panel_scale=, sprite_cache=) so that
// staging memory (the font atlases' uploads) and vertex memory (MeasureScale, SpDrawScale, the Ctrl+F9 vertex
// dump) can be read at record time. Ctrl+F9 alone does not turn tracking on (it must start before the key is pressed).
struct BufBind { uint64_t mem = 0, off = 0; };
struct MemMap { uint8_t* ptr = nullptr; uint64_t off = 0, size = 0; };
static std::unordered_map<uint64_t, BufBind> g_bufMem;
static std::unordered_map<uint64_t, MemMap> g_memMap;

// a 32-bit colour format the font-atlas capture copies
static bool Is32BitColour(VkFormat f) {
    switch (f) {
        case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_R8G8B8A8_SRGB: case VK_FORMAT_B8G8R8A8_UNORM:
        case VK_FORMAT_B8G8R8A8_SRGB: case VK_FORMAT_A8B8G8R8_UNORM_PACK32: case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
            return true;
        default: return false;
    }
}

// copies n bytes from game memory; false if the read faults (the staging memory may be gone)
static bool SafeCopy(void* dst, const void* src, size_t n) {
    __try {
        memcpy(dst, src, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool HasSse41() {
    static int has = -1;
    if (has < 0) {
        int r[4];
        __cpuid(r, 1);
        has = (r[2] & (1 << 19)) != 0;
    }
    return has != 0;
}

// SafeCopy for the memory the game writes for the GPU, which is uncached for the CPU: memcpy is slow there, 16-byte
// streaming loads (SSE4.1) are fast
static bool FastCopy(void* dst, const void* src, size_t n) {
    uint8_t* d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    const bool stream = HasSse41();
    __try {
        if (stream) {
            size_t head = (0 - (uintptr_t)s) & 15;
            if (head > n) head = n;
            memcpy(d, s, head);
            d += head, s += head, n -= head;
            for (; n >= 16; d += 16, s += 16, n -= 16) _mm_storeu_si128((__m128i*)d, _mm_stream_load_si128((__m128i*)s));
        }
        memcpy(d, s, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool TrackUploads() { return g_redraw || g_panelScale || g_spCache || g_picCache; }

// a pipeline's vertex position (its first 2-4 float attribute; *posN: 2 or 3 floats of it are read) and uv (the next
// 2-float attribute); -1 = none
static void FindPosUv(const PipeInfo& pi, int* posA, int* uvA, int* posN = nullptr) {
    *posA = *uvA = -1;
    if (posN) *posN = 2;
    for (uint32_t a = 0; a < pi.vaN; ++a) {
        const VkFormat f = (VkFormat)pi.vaFmt[a];
        const bool fl = f == VK_FORMAT_R32G32_SFLOAT || f == VK_FORMAT_R32G32B32_SFLOAT || f == VK_FORMAT_R32G32B32A32_SFLOAT;
        if (fl && *posA < 0) {
            *posA = (int)a;
            if (posN) *posN = f == VK_FORMAT_R32G32_SFLOAT ? 2 : 3;
        } else if (f == VK_FORMAT_R32G32_SFLOAT && *uvA < 0) {
            *uvA = (int)a;
        }
    }
}

// sprite_cache=: one vertex's position (posN floats, the rest 0) and uv; false if one is not finite
static bool PosUv(const uint8_t* e, const PipeInfo& pi, int posA, int posN, int uvA, float p[3], float t[2]) {
    p[0] = p[1] = p[2] = 0;
    memcpy(p, e + pi.vaOff[posA], posN * 4);
    memcpy(t, e + pi.vaOff[uvA], 8);
    return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]) && std::isfinite(t[0]) && std::isfinite(t[1]);
}

// sprite_cache=: a position through the push matrix (column-major; none: clip space) and the viewport to
// pixels; false if w is 0
static bool ToPixels(const CbState& s, const VkViewport& vp, const float p[3], double* x, double* y) {
    double cx = p[0], cy = p[1], cw = 1;
    if (s.pushSet) {
        const float* m = s.push;
        cx = m[0] * p[0] + m[4] * p[1] + m[8] * p[2] + m[12];
        cy = m[1] * p[0] + m[5] * p[1] + m[9] * p[2] + m[13];
        cw = m[3] * p[0] + m[7] * p[1] + m[11] * p[2] + m[15];
        if (cw == 0) return false;
    }
    *x = (cx / cw + 1) * vp.width / 2 + vp.x;
    *y = (cy / cw + 1) * vp.height / 2 + vp.y;
    return true;
}

// sprite_cache=: the affine map from pixels to texels through three vertices (texel = U[0] + au dx + bu dy,
// V[0] + av dx + bv dy from vertex 0); false if they lie on a line
static bool AffineUv(const double* X, const double* Y, const double* U, const double* V, double* au, double* bu, double* av, double* bv) {
    const double d1x = X[1] - X[0], d1y = Y[1] - Y[0], d2x = X[2] - X[0], d2y = Y[2] - Y[0], det = d1x * d2y - d1y * d2x;
    if (fabs(det) < 1e-6) return false;
    *au = ((U[1] - U[0]) * d2y - (U[2] - U[0]) * d1y) / det, *bu = ((U[2] - U[0]) * d1x - (U[1] - U[0]) * d2x) / det;
    *av = ((V[1] - V[0]) * d2y - (V[2] - V[0]) * d1y) / det, *bv = ((V[2] - V[0]) * d1x - (V[1] - V[0]) * d2x) / det;
    return true;
}

// text_redraw=: the on-screen scale of a draw's first quad, in screen pixels per texel, per axis (0 = not
// measurable on that axis): its position and uv ranges (from the vertex memory, mapped and read at record time),
// the position matrix (#16's vertex push constant; its diagonal, as an orthographic matrix), and the viewport.
// The game: positions in a 1280x720 space, 1 unit per texel, matrix diagonal 2/1280, viewport 3840 wide at 4K: 3.
static bool MeasureScale(const CbState& s, const PipeInfo& pi, uint32_t first, uint32_t count, float* mx, float* my) {
    *mx = *my = 0;
    if (!s.vb || !pi.vStride || count < 3 || !s.texW || !s.texH) return false;
    int posA, uvA;
    FindPosUv(pi, &posA, &uvA);
    if (posA < 0 || uvA < 0 || pi.vaOff[posA] + 8 > pi.vStride || pi.vaOff[uvA] + 8 > pi.vStride) return false;
    auto bi = g_bufMem.find(s.vb);
    if (bi == g_bufMem.end()) return false;
    auto mi = g_memMap.find(bi->second.mem);
    if (mi == g_memMap.end()) return false;
    const uint32_t nv = std::min<uint32_t>(count, 6);
    const uint64_t at = bi->second.off + s.vbOff + (uint64_t)first * pi.vStride, need = (uint64_t)nv * pi.vStride;
    if (at < mi->second.off || (mi->second.size != VK_WHOLE_SIZE && at + need > mi->second.off + mi->second.size)) return false;
    uint8_t v[6 * 128];
    if (need > sizeof v || !FastCopy(v, mi->second.ptr + (at - mi->second.off), (size_t)need)) return false;
    float x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f, u0 = 1e30f, u1 = -1e30f, w0 = 1e30f, w1 = -1e30f;
    for (uint32_t i = 0; i < nv; ++i) {
        float p[2], t[2];
        memcpy(p, v + i * pi.vStride + pi.vaOff[posA], 8);
        memcpy(t, v + i * pi.vStride + pi.vaOff[uvA], 8);
        if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(t[0]) || !std::isfinite(t[1])) return false;
        x0 = std::min(x0, p[0]), x1 = std::max(x1, p[0]), y0 = std::min(y0, p[1]), y1 = std::max(y1, p[1]);
        u0 = std::min(u0, t[0]), u1 = std::max(u1, t[0]), w0 = std::min(w0, t[1]), w1 = std::max(w1, t[1]);
    }
    float ax = 1, ay = 1;  // matrix diagonal over w (no push constants: positions are clip space)
    if (s.pushSet) {
        if (s.push[15] == 0) return false;
        ax = fabsf(s.push[0] / s.push[15]), ay = fabsf(s.push[5] / s.push[15]);
    }
    const VkViewport vp = s.vpSet ? (s.rtQ ? ScaleViewport(s.vp, s.rtQ) : s.vp) : pi.vp;  // panel_scale=: k times inside a twin
    const float tu = (u1 - u0) * s.texW, tv = (w1 - w0) * s.texH;
    if (tu > 0.5f && x1 > x0) *mx = ax * fabsf(vp.width) / 2 * (x1 - x0) / tu;
    if (tv > 0.5f && y1 > y0) *my = ay * fabsf(vp.height) / 2 * (y1 - y0) / tv;
    return *mx > 0 || *my > 0;
}
