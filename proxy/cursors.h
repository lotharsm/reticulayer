// cursors.h: the game's mouse cursors, drawn smoothly at the size Windows shows them (part of ui_redraw=).
//
// The game loads its cursors from UIGraphics\Shared\cursors (32x32, black, white and transparent) and lets Windows show
// them, so they never pass through Vulkan and the layer cannot redraw them. Windows enlarges them to the system's
// cursor size (48x48 at 150 %) with uneven steps. The proxy hooks LoadCursorFromFileA in the game's import table and
// returns a cursor of that same size, drawn from cursorart.h, for each file that it knows (by a hash of the file).
//
// cursorart.h: operations separated by ';', painted in order: k black, w white, g grey (the originals' chequered
// shades), then ':' and one or more polygons (separated by ','; inside each other: holes), x y in 1/50 of a texel.
// A number after the letter: the polygons' outline instead, that wide, with sharp corners.
#pragma once
#include <math.h>
#include <algorithm>

struct CursorArt {
    const char* name;
    uint64_t hash;  // FNV-1a of the file
    const char* ops;
};
#include "cursorart.h"

static const int kCursorSub = 8;  // samples per pixel and direction

// v into every sample inside the polygons (even-odd)
static void CursorFill(std::vector<BYTE>& buf, int n, const std::vector<std::vector<float>>& polys, BYTE v) {
    float top = 1e9f, bottom = -1e9f;
    for (const auto& q : polys)
        for (size_t i = 1; i < q.size(); i += 2) top = std::min(top, q[i]), bottom = std::max(bottom, q[i]);
    std::vector<float> xs;
    for (int y = std::max(0, (int)ceilf(top - 0.5f)); y < std::min(n, (int)ceilf(bottom - 0.5f)); ++y) {
        const float c = y + 0.5f;
        xs.clear();
        for (const auto& q : polys)
            for (size_t i = 0, j = q.size() - 2; i < q.size(); j = i, i += 2)
                if ((q[j + 1] > c) != (q[i + 1] > c)) xs.push_back(q[j] + (c - q[j + 1]) / (q[i + 1] - q[j + 1]) * (q[i] - q[j]));
        std::sort(xs.begin(), xs.end());
        for (size_t i = 0; i + 1 < xs.size(); i += 2)
            for (int x = std::max(0, (int)ceilf(xs[i] - 0.5f)); x < std::min(n, (int)ceilf(xs[i + 1] - 0.5f)); ++x) buf[(size_t)y * n + x] = v;
    }
}

// the outline of a closed polygon, h to each side: a bar per edge and the corner between two edges (sharp up to three
// times h, cut off at 1.5 h beyond that)
static void CursorOutline(std::vector<BYTE>& buf, int n, const std::vector<float>& q, float h, BYTE v) {
    const size_t m = q.size() / 2;
    auto side = [&](size_t a, float* o) {
        a %= m;
        const size_t b = (a + 1) % m;
        const float dx = q[b * 2] - q[a * 2], dy = q[b * 2 + 1] - q[a * 2 + 1], l = std::max(1e-6f, sqrtf(dx * dx + dy * dy));
        o[0] = -dy / l * h, o[1] = dx / l * h;
    };
    for (size_t i = 0; i < m; ++i) {
        const float x0 = q[i * 2], y0 = q[i * 2 + 1], x1 = q[(i + 1) % m * 2], y1 = q[(i + 1) % m * 2 + 1];
        float a[2], b[2];
        side(i, a), side(i + 1, b);
        CursorFill(buf, n, {{x0 + a[0], y0 + a[1], x1 + a[0], y1 + a[1], x1 - a[0], y1 - a[1], x0 - a[0], y0 - a[1]}}, v);
        if (a[0] * b[1] - a[1] * b[0] > 0) a[0] = -a[0], a[1] = -a[1], b[0] = -b[0], b[1] = -b[1];  // the corner's outside
        std::vector<float> c = {x1, y1, x1 + a[0], y1 + a[1]};
        const float mx = a[0] + b[0], my = a[1] + b[1], l = sqrtf(mx * mx + my * my);
        if (l > 1e-3f * h) {
            const float ux = mx / l, uy = my / l, full = 2 * h * h / l;  // the direction and distance of the sharp corner
            if (full <= 3 * h) c.insert(c.end(), {x1 + ux * full, y1 + uy * full});
            else
                for (const float* p : {a, b}) {  // along the edge as far as 1.5 h
                    const float dx = -p[1], dy = p[0], g = dx * ux + dy * uy, k = fabsf(g) < 1e-6f ? 0 : (1.5f * h - (p[0] * ux + p[1] * uy)) / g;
                    c.insert(c.end(), {x1 + p[0] + dx * k, y1 + p[1] + dy * k});
                }
        }
        c.insert(c.end(), {x1 + b[0], y1 + b[1]});
        CursorFill(buf, n, {c}, v);
    }
}

// a cursor's pixels, size x size, top row first: blue, green, red, alpha (not premultiplied)
static std::vector<BYTE> CursorDraw(const char* ops, int size) {
    const int n = size * kCursorSub;
    const float f = n / 32.0f / 50;
    std::vector<BYTE> buf((size_t)n * n);
    for (const char* p = ops; *p;) {
        const BYTE v = *p == 'k' ? 1 : *p == 'w' ? 2 : 3;
        const float half = strtol(p + 1, const_cast<char**>(&p), 10) * f / 2;
        std::vector<std::vector<float>> polys(1);
        for (++p; *p && *p != ';';) {
            if (*p == ',') polys.emplace_back(), ++p;
            polys.back().push_back(strtol(p, const_cast<char**>(&p), 10) * f);
        }
        if (*p) ++p;
        if (half > 0)
            for (const auto& q : polys) CursorOutline(buf, n, q, half, v);
        else CursorFill(buf, n, polys, v);
    }
    std::vector<BYTE> px((size_t)size * size * 4);
    const int all = kCursorSub * kCursorSub;
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            int count[4] = {};
            for (int s = 0; s < all; ++s) ++count[buf[(size_t)(y * kCursorSub + s / kCursorSub) * n + x * kCursorSub + s % kCursorSub]];
            const int ink = all - count[0];
            BYTE* q = &px[((size_t)y * size + x) * 4];
            q[0] = q[1] = q[2] = ink ? (BYTE)((count[2] * 255 + count[3] * 128 + ink / 2) / ink) : 0;
            q[3] = (BYTE)((ink * 255 + all / 2) / all);
        }
    return px;
}

static const CursorArt* CursorFind(const std::vector<BYTE>& file) {
    uint64_t h = 14695981039346656037ull;
    for (BYTE c : file) h = (h ^ c) * 1099511628211ull;
    for (const CursorArt& c : kCursors)
        if (c.hash == h) return &c;
    return nullptr;
}

// the drawn cursor as a cursor resource (32-bit, and a mask for a display without alpha); hot spot: the file's, scaled
static HCURSOR CursorMake(const CursorArt& art, const std::vector<BYTE>& file, int size) {
    const std::vector<BYTE> px = CursorDraw(art.ops, size);
    const size_t row = (size_t)(size + 31) / 32 * 4;
    std::vector<BYTE> r(4 + sizeof(BITMAPINFOHEADER) + px.size() + row * size);
    const WORD hot[2] = {(WORD)((file[10] * 2 + 1) * size / 64), (WORD)((file[12] * 2 + 1) * size / 64)};
    memcpy(r.data(), hot, 4);
    BITMAPINFOHEADER bi = {sizeof bi, size, size * 2, 1, 32};
    memcpy(&r[4], &bi, sizeof bi);
    BYTE* out = &r[4 + sizeof bi];
    for (int y = 0; y < size; ++y) {
        const BYTE* from = &px[(size_t)(size - 1 - y) * size * 4];
        memcpy(out + (size_t)y * size * 4, from, (size_t)size * 4);
        for (int x = 0; x < size; ++x)
            if (from[x * 4 + 3] < 128) out[px.size() + y * row + x / 8] |= 0x80 >> x % 8;
    }
    return (HCURSOR)CreateIconFromResourceEx(r.data(), (DWORD)r.size(), FALSE, 0x00030000, size, size, LR_DEFAULTCOLOR);
}

// the width at which Windows shows a cursor; 0 = unknown
static int CursorSize(HCURSOR c) {
    ICONINFO ii = {};
    BITMAP bm = {};
    if (!c || !GetIconInfo(c, &ii)) return 0;
    GetObjectW(ii.hbmMask, sizeof bm, &bm);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    return bm.bmWidth;
}

typedef HCURSOR(WINAPI* LoadCursorFromFileAFn)(LPCSTR);
static LoadCursorFromFileAFn g_cursorNext = nullptr;
static int g_cursorSize = 0;    // cursor_size: 0 = the size at which Windows shows the original
static int g_cursorsDrawn = 0, g_cursorsShown = 0;  // how many so far, and their size

static HCURSOR WINAPI CursorLoad(LPCSTR path) {
    const HCURSOR c = g_cursorNext(path);
    const DWORD err = GetLastError();
    const int size = std::min(256, g_cursorSize ? g_cursorSize : CursorSize(c));
    HCURSOR mine = nullptr;
    if (c && size > 32) {  // at 32x32 the original is exact
        std::vector<BYTE> file(1024);
        DWORD got = 0;
        const HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            if (!ReadFile(f, file.data(), (DWORD)file.size(), &got, nullptr)) got = 0;
            CloseHandle(f);
        }
        file.resize(got);
        if (const CursorArt* art = CursorFind(file)) mine = CursorMake(*art, file, size);
    }
    if (mine) DestroyCursor(c), ++g_cursorsDrawn;
    g_cursorsShown = size;
    SetLastError(err);
    return mine ? mine : c;
}
