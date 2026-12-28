// catalog.h: draws the icons of the Buy and Build catalogs at a larger scale (ui_redraw=).
//
// An icon is a 74x37 BMP_ chunk in the object's file: two states of 37x37 texels side by side, normal and highlighted.
// The game's makers got it by shrinking the object's pictures of the closest zoom. Those are in the same file, so this
// does the same again with less shrinking. caticons.h says for each icon of the game which pictures make it and where
// they lie (numbers only). Downloaded objects and those of later packs (The Sims: Seasons) are tried the usual way
// (Usual) and kept if they fit. An icon without a larger picture is enlarged with sharper edges (Sharpen).
// Everything here runs on up to four threads of its own (Post), so the game never waits for it.
//
// An icon's line: its file (archive|file, or a loose file; |file: in the archive of the line above), the BMP_ chunk's
// number, its Signature, how it is put together, and where that lies on the icon: the scale, then the left and top edge,
// in the icon's texels. How, parts separated by spaces (none: the object's first state seen from direction 16):
//   d<n>  the direction    s<n>[,<n>...]  the state, of all tiles or of each    x<n>  without sprite n
//   a<tile>,<state>,<n>    also layer n of that state    l<n>  pixels per floor for objects two floors high
//   o     over the plain background: the icon shows an older look of the object, or another state
//   f<n>  floor: sprite n alone    w<n>[,<m>]  wallpaper: the third picture of sprite n (SPR#) alone, or a fence: only
//                                              where that of sprite m has something
#pragma once
#include "picredraw.h"
#include <process.h>
#include <array>
#include <atomic>
#include <climits>
#include <deque>
#include <emmintrin.h>
#include <memory>

namespace ct {

static const int kN = 37;  // one state of an icon, in texels

struct Icon {
    const char* file;
    uint16_t id;
    uint64_t sig;
    const char* how;
    float z, x, y;
};
#include "caticons.h"

static std::string FileOf(const Icon& k) {
    if (k.file[0] != '|') return k.file;
    const Icon* a = &k;
    while (a->file[0] == '|') --a;
    return std::string(a->file, strcspn(a->file, "|")) + k.file;
}

// little-endian values of a file; 0 past its end (a downloaded file may hold anything)
struct Bytes {
    const std::vector<uint8_t>& b;
    uint32_t U8(size_t at) const { return at < b.size() ? b[at] : 0; }
    uint32_t U16(size_t at) const { return U8(at) | U8(at + 1) << 8; }
    uint32_t U32(size_t at) const { return U16(at) | U16(at + 2) << 16; }
    float F32(size_t at) const {
        const uint32_t u = U32(at);
        float f;
        memcpy(&f, &u, 4);
        return std::isfinite(f) ? f : 0;
    }
};

// a picture: premultiplied r, g, b (0-255) and alpha (0-1) per pixel, and how far away each pixel is
struct Image {
    int w = 0, h = 0;
    std::vector<float> d;
    std::vector<uint8_t> z;
    void Size(int nw, int nh) { w = nw, h = nh, d.assign((size_t)w * h * 4, 0), z.assign((size_t)w * h, 255); }
};

struct Object { int base, states, group, sub, icon, level; };
struct File {
    std::map<int, std::vector<uint8_t>> spr2, sprn, pal, dgrp, bmp;
    std::vector<Object> obj;
    int firstPal = -1;
    const std::vector<uint8_t>* Palette(uint32_t id) const {  // 16 bytes, then 256 x r, g, b
        auto it = pal.find((int)id);
        if (it == pal.end()) it = pal.find(firstPal);
        return it != pal.end() && it->second.size() >= 16 + 768 ? &it->second : nullptr;
    }
};

static File Parse(const std::vector<uint8_t>& b) {
    File f;
    pr::Chunks(b, [&](const char* type, int id, std::vector<uint8_t>&& data) {
        if (!memcmp(type, "SPR2", 4)) f.spr2[id] = std::move(data);
        else if (!memcmp(type, "SPR#", 4)) f.sprn[id] = std::move(data);
        else if (!memcmp(type, "DGRP", 4)) f.dgrp[id] = std::move(data);
        else if (!memcmp(type, "BMP_", 4)) f.bmp.emplace(id, std::move(data));  // (two of a number: the first counts)
        else if (!memcmp(type, "PALT", 4)) {
            if (f.firstPal < 0) f.firstPal = id;
            f.pal[id] = std::move(data);
        } else if (!memcmp(type, "OBJD", 4)) {
            auto field = [&](int i) { return (int)Bytes{data}.U16(4 + 2 * (size_t)i); };
            f.obj.push_back(Object{field(1), field(2), field(8), field(9), field(39), (int16_t)field(54)});
        }
    });
    return f;
}

// picture i of an SPR2 sprite: rows of runs (distance and colour; those and coverage; nothing; colour alone)
static bool Sprite(const File& f, uint32_t id, uint32_t i, Image& o) {
    auto it = f.spr2.find((int)id);
    if (it == f.spr2.end()) return false;
    const Bytes b{it->second};
    const size_t size = it->second.size();
    if (b.U32(0) != 1000 || i >= b.U32(4)) return false;
    const std::vector<uint8_t>* pal = f.Palette(b.U32(8));
    size_t p = b.U32(12 + 4 * (size_t)i);
    const int w = (int)b.U16(p), h = (int)b.U16(p + 2);
    if (!pal || !w || !h || w > 1024 || h > 1024 || p > size) return false;
    o.Size(w, h);
    p += 16;
    for (int y = 0; y < h && p + 2 <= size;) {
        const uint32_t m = b.U16(p), cmd = m >> 13, n = m & 0x1fff;
        if (cmd == 4) {  // empty rows
            y += n, p += 2;
            continue;
        }
        if (cmd) break;  // 5: the end
        const size_t end = std::min(size, p + n);
        int x = 0;
        for (p += 2; p + 2 <= end;) {
            const uint32_t r = b.U16(p), type = r >> 13, len = r & 0x1fff;
            p += 2;
            if (type == 3) {
                x += len;
                continue;
            }
            if (type != 1 && type != 2 && type != 6) break;
            const size_t from = p;
            for (uint32_t k = 0; k < len && p < size; ++k, ++x) {
                const uint8_t z = type == 6 ? 0 : (uint8_t)b.U8(p++);
                const uint32_t c = 16 + b.U8(p++) * 3;
                const float a = type == 2 ? std::min(1.0f, b.U8(p++) / 31.0f) : 1.0f;
                if (x >= w) continue;
                const size_t t = (size_t)y * w + x;
                for (int e = 0; e < 3; ++e) o.d[t * 4 + e] = (*pal)[c + e] * a;
                o.d[t * 4 + 3] = a, o.z[t] = z;
            }
            p += (p - from) & 1;
        }
        p = end, ++y;
    }
    return true;
}

// picture i of an SPR# sprite of the wallpapers
static bool Wallpaper(const File& f, int id, uint32_t i, Image& o) {
    auto it = f.sprn.find(id);
    if (it == f.sprn.end()) return false;
    const Bytes b{it->second};
    const std::vector<uint8_t>* pal = f.Palette(b.U32(8));
    const size_t p = b.U32(12 + 4 * (size_t)i);
    const int h = (int)b.U16(p + 4), w = (int)b.U16(p + 6);
    if (i >= b.U32(4) || !pal || !w || !h || w > 1024 || h > 1024 || p + 8 > it->second.size()) return false;
    o.Size(w, h);
    pr::SprRows(it->second.data() + p + 8, it->second.data() + it->second.size(), [&](int x, int y, uint8_t c) {
        if (x >= w || y >= h) return;
        float* t = &o.d[((size_t)y * w + x) * 4];
        for (int e = 0; e < 3; ++e) t[e] = (*pal)[16 + c * 3 + e];
        t[3] = 1;
    });
    return true;
}

struct Layer { uint32_t sprite, picture, flags; int x, y; float z; };

// the layers of a DGRP seen from a direction, at the closest zoom
static std::vector<Layer> Layers(const File& f, int id, int dir) {
    std::vector<Layer> r;
    auto it = f.dgrp.find(id);
    if (it == f.dgrp.end()) return r;
    const Bytes b{it->second};
    const size_t size = it->second.size();
    const uint32_t v = b.U16(0);
    const bool wide = v == 20003 || v == 20004;
    if (!wide && v != 20000 && v != 20001) return r;
    size_t p = wide ? 6 : 4;
    for (uint32_t i = 0, n = wide ? b.U32(2) : b.U16(2); i < n && p < size; ++i) {
        const uint32_t d = wide ? b.U32(p) : b.U8(p + 2), zoom = wide ? b.U32(p + 4) : b.U8(p + 3), k = wide ? b.U32(p + 8) : b.U16(p);
        p += wide ? 12 : 4;
        for (uint32_t j = 0; j < k && p < size; ++j) {
            if (wide)
                r.push_back(Layer{b.U32(p), b.U32(p + 4), b.U32(p + 20), (int)b.U32(p + 8), (int)b.U32(p + 12), b.F32(p + 16)});
            else
                r.push_back(Layer{b.U16(p + 2), b.U16(p + 4), b.U16(p + 6), (int16_t)b.U16(p + 8), (int16_t)b.U16(p + 10),
                                  v == 20001 ? b.F32(p + 12) : 0});
            p += v == 20004 ? 32 : v == 20003 ? 24 : v == 20001 ? 16 : 12;
        }
        if ((int)d == dir && zoom == 3) return r;
        r.clear();
    }
    return r;
}

struct How {
    int dir = 16, floor = 0, sprite = 0, mask = 0;
    char kind = 0;  // o, f or w
    std::vector<int> state{0}, without;
    std::vector<std::array<int, 3>> also;
};

static How ReadHow(const char* t) {
    How h;
    while (*t) {
        const char c = *t++;
        std::vector<int> n;
        while (*t && *t != ' ') {
            char* end = nullptr;
            n.push_back((int)strtol(t, &end, 10));
            t = *end == ',' ? end + 1 : end;
        }
        if (*t == ' ') ++t;
        if (n.empty()) n.push_back(0);
        if (c == 'd') h.dir = n[0];
        else if (c == 's') h.state = n;
        else if (c == 'x') h.without.push_back(n[0]);
        else if (c == 'a' && n.size() == 3) h.also.push_back({n[0], n[1], n[2]});
        else if (c == 'l') h.floor = n[0];
        else h.kind = c, h.sprite = n[0], h.mask = n.size() > 1 ? n[1] : 0;
    }
    return h;
}

// the object whose icon is BMP_ chunk `icon`, put together at full size; false = it has no such pictures
static bool Compose(const File& f, int icon, const How& how, Image& o) {
    if (how.kind == 'f') return Sprite(f, how.sprite, 0, o);
    if (how.kind == 'w') {
        Image m;
        if (!Wallpaper(f, how.sprite, 2, o) || !how.mask) return o.w > 0;
        if (!Wallpaper(f, how.mask, 2, m) || m.w != o.w || m.h != o.h) return false;
        for (size_t i = 0; i < m.d.size(); ++i) o.d[i] *= m.d[i / 4 * 4 + 3];
        return true;
    }
    const Object* main = nullptr;
    for (auto& q : f.obj)
        if (!main && q.icon == icon && (!q.group || q.sub == 0xffff)) main = &q;
    if (!main) return false;
    std::vector<const Object*> tiles;
    for (auto& q : f.obj)
        if (main->group ? q.group == main->group && q.sub != 0xffff : &q == main) tiles.push_back(&q);
    struct Part { Image i; int x, y; bool mirrored; float z; int row; };
    std::vector<Part> parts;
    for (size_t t = 0; t < tiles.size(); ++t) {
        const Object& q = *tiles[t];
        const int u = main->group ? (int8_t)(q.sub & 255) : 0, v = main->group ? (int8_t)(q.sub >> 8) : 0;
        const int tx = how.dir == 64 ? u : how.dir == 1 ? v : how.dir == 4 ? -u : -v;
        const int ty = how.dir == 64 ? -v : how.dir == 1 ? u : how.dir == 4 ? v : -u;
        auto put = [&](const Layer& l) {
            Part p;
            if (!Sprite(f, l.sprite, l.picture, p.i)) return;
            p.x = l.x + (tx - ty) * 64, p.y = l.y - p.i.h + (tx + ty) * 32 - q.level * how.floor;
            p.mirrored = l.flags & 1, p.z = l.z, p.row = tx + ty + q.level * 100;
            parts.push_back(std::move(p));
        };
        const int state = std::min(how.state[t < how.state.size() ? t : 0], std::max(0, q.states - 1));
        for (auto& l : Layers(f, q.base + state, how.dir))
            if (std::find(how.without.begin(), how.without.end(), (int)l.sprite) == how.without.end()) put(l);
        for (auto& a : how.also)
            if (a[0] == (int)t) {
                const auto more = Layers(f, q.base + a[1], how.dir);
                if (a[2] >= 0 && a[2] < (int)more.size()) put(more[a[2]]);
            }
    }
    if (parts.empty()) return false;
    std::stable_sort(parts.begin(), parts.end(), [](const Part& a, const Part& b) { return a.row != b.row ? a.row < b.row : a.z > b.z; });
    int64_t x0 = INT_MAX, y0 = INT_MAX, x1 = INT_MIN, y1 = INT_MIN;
    for (auto& p : parts) {
        x0 = std::min<int64_t>(x0, p.x), y0 = std::min<int64_t>(y0, p.y);
        x1 = std::max<int64_t>(x1, (int64_t)p.x + p.i.w), y1 = std::max<int64_t>(y1, (int64_t)p.y + p.i.h);
    }
    if (x1 - x0 > 2048 || y1 - y0 > 2048) return false;
    o.Size((int)(x1 - x0), (int)(y1 - y0));
    std::vector<float> depth(o.z.size(), 1e9f);
    for (auto& p : parts)
        for (int y = 0; y < p.i.h; ++y)
            for (int x = 0; x < p.i.w; ++x) {
                const size_t s = (size_t)y * p.i.w + (p.mirrored ? p.i.w - 1 - x : x);
                const size_t t = (size_t)(p.y - y0 + y) * o.w + (size_t)(p.x - x0 + x);
                const float a = p.i.d[s * 4 + 3], z = p.i.z[s] + (p.z - p.row) * 90;
                if (a <= 0 || z > depth[t] + 1) continue;  // behind what is there
                if (a > 0.5f) depth[t] = z;
                for (int e = 0; e < 4; ++e) o.d[t * 4 + e] = p.i.d[s * 4 + e] + o.d[t * 4 + e] * (1 - a);
            }
    return true;
}

// s, scaled by (zx, zy) with its corner at (x, y), averaged over each of W x H pixels
static std::vector<float> Place(const Image& s, float zx, float zy, float x, float y, int W, int H) {
    struct Shares {  // of target pixel i: the source pixels from first[i] on, share[from[i]] to share[from[i + 1] - 1]
        std::vector<int> first, from;
        std::vector<float> share;
        Shares(int n, int N, float z, float at) : first(N), from(N + 1) {
            for (int i = 0; i < N; ++i) {
                const float a = std::max(0.0f, (i - at) / z), b = std::min((float)n, (i + 1 - at) / z);
                first[i] = (int)a;
                for (int k = (int)a; k < n && k < b; ++k) {
                    const float q = (std::min(b, k + 1.0f) - std::max(a, (float)k)) * z;
                    if (q > 0) share.push_back(q);
                    else if ((int)share.size() == from[i]) ++first[i];
                }
                from[i + 1] = (int)share.size();
            }
        }
    };
    const Shares wx(s.w, W, zx, x), wy(s.h, H, zy, y);
    int x0 = 0, x1 = W;  // the target columns s reaches
    while (x0 < x1 && wx.from[x0 + 1] == wx.from[x0]) ++x0;
    while (x1 > x0 && wx.from[x1] == wx.from[x1 - 1]) --x1;
    std::vector<float> t((size_t)W * 4), o((size_t)W * H * 4);
    int done = -1;  // (a source row at the border of two target rows counts in both)
    for (int j = 0; j < H; ++j)
        for (int k = wy.from[j]; k < wy.from[j + 1]; ++k) {
            const int row = wy.first[j] + k - wy.from[j];
            if (row != done) {
                const float* const from = &s.d[(size_t)row * s.w * 4];
                for (int i = x0; i < x1; ++i) {
                    __m128 v = _mm_setzero_ps();
                    const float* p = from + (size_t)wx.first[i] * 4;
                    for (int q = wx.from[i]; q < wx.from[i + 1]; ++q, p += 4) v = _mm_add_ps(v, _mm_mul_ps(_mm_loadu_ps(p), _mm_set1_ps(wx.share[q])));
                    _mm_storeu_ps(&t[(size_t)i * 4], v);
                }
                done = row;
            }
            float* const to = &o[(size_t)j * W * 4];
            const __m128 w = _mm_set1_ps(wy.share[k]);
            for (int i = x0; i < x1; ++i) _mm_storeu_ps(to + i * 4, _mm_add_ps(_mm_loadu_ps(to + i * 4), _mm_mul_ps(_mm_loadu_ps(&t[(size_t)i * 4]), w)));
        }
    return o;
}

using Cell = std::vector<float>;  // one state of an icon: r, g, b per texel

static Cell ReadCell(const uint8_t* src, bool bgr, int cell) {
    Cell c(kN * kN * 3);
    for (int i = 0; i < kN * kN * 3; ++i) {
        const int e = i % 3;
        c[i] = src[(i / 3 / kN * kN * 2 + cell * kN + i / 3 % kN) * 4 + (bgr ? 2 - e : e)];
    }
    return c;
}

// c (C values per texel) at (u, v), in texels from the middle of the first: straight between them
template <int C>
static void Between(const std::vector<float>& c, float u, float v, float* o) {
    u = std::min(std::max(u, 0.0f), kN - 1.0f), v = std::min(std::max(v, 0.0f), kN - 1.0f);
    const int i = std::min((int)u, kN - 2), j = std::min((int)v, kN - 2);
    const float a = u - i, b = v - j;
    for (int e = 0; e < C; ++e) {
        auto at = [&](int x, int y) { return c[((size_t)(j + y) * kN + i + x) * C + e]; };
        o[e] = (at(0, 0) * (1 - a) + at(1, 0) * a) * (1 - b) + (at(0, 1) * (1 - a) + at(1, 1) * a) * b;
    }
}

// a cell to enlarge: its texels with 2 more on every side (as its edge), four values each (the last one unused), their
// brightness, and whether all the texels Along reads around one have the same colour
struct Wide {
    static const int kW = kN + 4;
    std::vector<float> c, lum;
    std::vector<uint8_t> flat;
    explicit Wide(const Cell& s) : c(kW * kW * 4), lum(kW * kW), flat(kW * kW) {
        auto edge = [](int k) { return std::min(std::max(k - 2, 0), kN - 1); };
        for (int i = 0; i < kW * kW; ++i) {
            const float* p = &s[(edge(i / kW) * kN + edge(i % kW)) * 3];
            for (int e = 0; e < 3; ++e) c[i * 4 + e] = p[e];
            lum[i] = (p[0] * 0.5f + p[1] + p[2] * 0.5f) / 255;
        }
        for (int y = 1; y + 2 < kW; ++y)
            for (int x = 1; x + 2 < kW; ++x) {
                bool same = true;
                for (int j = -1; j <= 2 && same; ++j)
                    for (int i = -1; i <= 2 && same; ++i) same = !memcmp(&c[((y + j) * kW + x + i) * 4], &c[(y * kW + x) * 4], 12);
                flat[y * kW + x] = same;
            }
    }
};

// c at (u, v), in texels from the middle of the first, along the edges in it: FSR 1's enlargement (EASU), as the upscale
// filter does on the GPU, 30 % of it plain
static void Along(const Wide& c, float u, float v, float* o) {
    const int fx = (int)floorf(u), fy = (int)floorf(v), at = (fy + 2) * c.kW + fx + 2;
    const float ax = u - fx, ay = v - fy;
    const __m128 p0 = _mm_loadu_ps(&c.c[at * 4]), p1 = _mm_loadu_ps(&c.c[at * 4 + 4]);
    const __m128 p2 = _mm_loadu_ps(&c.c[(at + c.kW) * 4]), p3 = _mm_loadu_ps(&c.c[(at + c.kW) * 4 + 4]);
    const __m128 X = _mm_set1_ps(ax), Y = _mm_set1_ps(ay), rx = _mm_set1_ps(1 - ax), ry = _mm_set1_ps(1 - ay);
    const __m128 plain = _mm_add_ps(_mm_mul_ps(_mm_add_ps(_mm_mul_ps(p0, rx), _mm_mul_ps(p1, X)), ry),
                                    _mm_mul_ps(_mm_add_ps(_mm_mul_ps(p2, rx), _mm_mul_ps(p3, X)), Y));
    __m128 s = p0;
    if (!c.flat[at]) {
        const float* const l = &c.lum[at];
        float dx = 0, dy = 0, len = 0;
        for (int k = 0; k < 4; ++k) {
            const int i = k & 1, j = k >> 1;
            const float *const q = l + j * c.kW + i, m = *q, w = (i ? ax : 1 - ax) * (j ? ay : 1 - ay);
            auto axis = [&](float lo, float hi, float& d) {
                const float most = std::max(fabsf(hi - m), fabsf(m - lo)), n = most > 0 ? std::min(1.0f, fabsf(hi - lo) / most) : 0;
                d += (hi - lo) * w, len += n * n * w;
            };
            axis(q[-1], q[1], dx), axis(q[-c.kW], q[c.kW], dy);
        }
        const float q = dx * dx + dy * dy;
        if (q < 1 / 32768.0f) dx = 1, dy = 0;
        else dx /= sqrtf(q), dy /= sqrtf(q);
        len = len * len / 4;
        const float sx = 1 + (1 / std::max(fabsf(dx), fabsf(dy)) - 1) * len, sy = 1 - 0.5f * len, lobe = 0.5f + (0.25f - 0.04f - 0.5f) * len;
        __m128 sum = _mm_setzero_ps();
        float all = 0;
        for (int j = -1; j <= 2; ++j)
            for (int i = -1; i <= 2; ++i) {
                if ((i == -1 || i == 2) && (j == -1 || j == 2)) continue;
                const float x = i - ax, y = j - ay, a = (x * dx + y * dy) * sx, b = (-x * dy + y * dx) * sy;
                const float d = std::min(a * a + b * b, 1 / lobe), wb = 0.4f * d - 1, wa = lobe * d - 1;
                const float w = (25 / 16.0f * wb * wb - 9 / 16.0f) * wa * wa;
                sum = _mm_add_ps(sum, _mm_mul_ps(_mm_loadu_ps(&c.c[(at + j * c.kW + i) * 4]), _mm_set1_ps(w)));
                all += w;
            }
        const __m128 lo = _mm_min_ps(_mm_min_ps(p0, p1), _mm_min_ps(p2, p3)), hi = _mm_max_ps(_mm_max_ps(p0, p1), _mm_max_ps(p2, p3));
        s = _mm_min_ps(hi, _mm_max_ps(lo, _mm_div_ps(sum, _mm_set1_ps(all))));
    }
    float r[4];
    _mm_storeu_ps(r, _mm_add_ps(_mm_mul_ps(s, _mm_set1_ps(0.7f)), _mm_mul_ps(plain, _mm_set1_ps(0.3f))));
    for (int e = 0; e < 3; ++e) o[e] = r[e];
}

struct Spot { float z, x, y; };  // where the full-size picture lies on the icon

// the mean over 3 x 3 texels (fewer at the border)
static std::vector<float> Mean(const std::vector<float>& s, int C) {
    std::vector<float> o(s.size());
    for (int y = 0; y < kN; ++y)
        for (int x = 0; x < kN; ++x)
            for (int e = 0; e < C; ++e) {
                float t = 0;
                int n = 0;
                for (int j = std::max(0, y - 1); j <= std::min(kN - 1, y + 1); ++j)
                    for (int i = std::max(0, x - 1); i <= std::min(kN - 1, x + 1); ++i) t += s[(j * kN + i) * C + e], ++n;
                o[(y * kN + x) * C + e] = t / n;
            }
    return o;
}

// Both states of the icon src (74x37 texels) at scale sc into px, from the full-size picture s. The picture is laid over
// the icon's own background; the icon's colours, smoothed, correct its colours; and where the two differ a lot (an open
// door, an effect), the icon stays, enlarged as the upscale filter does it.
static void Mix(const uint8_t* src, bool bgr, float sc, Image s, const Spot& at, bool own, std::vector<uint8_t>& px) {
    const int W = (int)tr::Scaled(kN * 2, sc), H = (int)tr::Scaled(kN, sc);
    const float sx = W / (kN * 2.0f), sy = H / (float)kN;
    px.assign((size_t)W * H * 4, 0);
    for (int cell = 0; cell < 2; ++cell) {
        const Cell icon = ReadCell(src, bgr, cell);
        std::vector<float> low = Place(s, at.z, at.z, at.x, at.y, kN, kN);
        if (cell) {  // the highlighted state: how much more or less contrast, from the object's texels (a line through them)
            const Cell plain = ReadCell(src, bgr, 0);
            double n = 0, a = 0, b = 0, aa = 0, ab = 0;
            for (int i = 0; i < kN * kN * 3; ++i) {
                const double w = low[i / 3 * 4 + 3];
                n += w, a += w * plain[i], b += w * icon[i], aa += w * plain[i] * plain[i], ab += w * plain[i] * icon[i];
            }
            const double few = n * 100;  // (nearly one colour: it stays as it is)
            const float gain = n > 0 ? (float)((ab - a * b / n + few) / (aa - a * a / n + few)) : 1;
            const float add = n > 0 ? (float)((b - gain * a) / n) : 0;
            for (size_t i = 0; i < s.d.size(); i += 4)
                for (int e = 0; e < 3; ++e) s.d[i + e] = std::min(std::max(s.d[i + e] * gain + add * s.d[i + 3], 0.0f), 255 * s.d[i + 3]);
            low = Place(s, at.z, at.z, at.x, at.y, kN, kN);
        }
        // the icon without the object: what it covers takes the nearest free texel (this keeps a shadow on the ground)
        Cell back = icon;
        std::vector<int> left(kN * kN, -1), right(kN * kN, -1);  // the nearest free texel of the row on each side
        for (int y = 0; y < kN; ++y)
            for (int x = 0; x < kN; ++x) {
                const int i = y * kN + x, k = y * kN + kN - 1 - x;
                left[i] = low[i * 4 + 3] <= 0.03f ? i : x ? left[i - 1] : -1;
                right[k] = low[k * 4 + 3] <= 0.03f ? k : x ? right[k + 1] : -1;
            }
        for (int i = 0; i < kN * kN; ++i) {
            if (!own && low[i * 4 + 3] <= 0.03f) continue;
            int best = 0, dist = INT_MAX;  // (none free, or own: the corner's)
            for (int r = 0; !own && r < kN && r * r <= dist; ++r)  // rows further and further away; of equally near ones the first
                for (int y : {i / kN - r, i / kN + r}) {
                    if (y < 0 || y >= kN) continue;
                    for (int j : {left[y * kN + i % kN], right[y * kN + i % kN]}) {
                        const int dx = j % kN - i % kN, d = dx * dx + r * r;
                        if (j >= 0 && (d < dist || (d == dist && j < best))) dist = d, best = j;
                    }
                }
            for (int e = 0; e < 3; ++e) back[i * 3 + e] = icon[best * 3 + e];
        }
        const Wide ground(back), whole(icon);
        std::vector<float> rest(kN * kN * 3), keep(kN * kN);
        if (!own) {
            for (int i = 0; i < kN * kN * 3; ++i) {
                const float* l = &low[i / 3 * 4];
                rest[i] = icon[i] - (l[i % 3] + back[i] * (1 - l[3]));
            }
            rest = Mean(rest, 3);
            for (int i = 0; i < kN * kN; ++i) {
                const float* r = &rest[i * 3];
                const float t = std::min(std::max((sqrtf(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]) / 1.2f - 26) / 26, 0.0f), 1.0f);
                keep[i] = t * t * (3 - 2 * t);
            }
            const std::vector<float> wide = Mean(keep, 1);
            for (int i = 0; i < kN * kN; ++i) keep[i] = std::max(keep[i], wide[i]);
        }
        const std::vector<float> high = Place(s, at.z * sx, at.z * sy, (at.x + cell * kN) * sx, at.y * sy, W, H);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                if ((x + 0.5f < kN * sx) != !cell) continue;
                const float u = (x + 0.5f) / sx - cell * kN - 0.5f, v = (y + 0.5f) / sy - 0.5f;
                const float* h = &high[((size_t)y * W + x) * 4];
                float b[3] = {}, c[3], k, soft[3] = {};
                if (h[3] < 1) Along(ground, u, v, b);
                Between<3>(rest, u, v, c);
                Between<1>(keep, u, v, &k);
                if (k > 0) Along(whole, u, v, soft);
                uint8_t* o = &px[((size_t)y * W + x) * 4];
                for (int e = 0; e < 3; ++e) {
                    const float sharp = h[e] + b[e] * (1 - h[3]) + c[e];
                    o[bgr ? 2 - e : e] = (uint8_t)(std::min(std::max(sharp * (1 - k) + soft[e] * k, 0.0f), 255.0f) + 0.5f);
                }
                o[3] = src[(std::min((int)((y + 0.5f) / sy), kN - 1) * kN * 2 + std::min((int)((x + 0.5f) / sx), kN * 2 - 1)) * 4 + 3];
            }
    }
}

// How far the edges around each texel of an icon run one way (0-1): much on an outline, little in leaves or a rough surface
static std::vector<float> OneWay(const Wide& c) {
    std::vector<float> o(kN * kN);
    for (int y = 0; y < kN; ++y)
        for (int x = 0; x < kN; ++x) {
            float a = 0, b = 0, d = 0;
            for (int j = std::max(0, y - 2); j <= std::min(kN - 1, y + 2); ++j)
                for (int i = std::max(0, x - 2); i <= std::min(kN - 1, x + 2); ++i) {
                    const float* const l = &c.lum[(j + 2) * c.kW + i + 2];
                    const float dx = l[1] - l[-1], dy = l[c.kW] - l[-c.kW];
                    a += dx * dx, b += dx * dy, d += dy * dy;
                }
            const float t = sqrtf((a - d) * (a - d) + 4 * b * b) / (a + d + 0.02f);
            o[y * kN + x] = std::min(std::max((t - 0.25f) / 0.35f, 0.0f), 1.0f);
        }
    return o;
}

// Both states of the icon src at scale sc into px, for an object without a larger picture: enlarged as the upscale filter
// does it, then in small steps smoothed along the edges and made steeper across them. Every step stays between the colours
// of the four texels around, so there are no halos, and is corrected so that the result shrunk again is the icon. Where the
// edges run all ways, the filter's look stays: sharpened, a rough surface looks painted.
static void Sharpen(const uint8_t* src, bool bgr, float sc, std::vector<uint8_t>& px) {
    const int W = (int)tr::Scaled(kN * 2, sc), H = (int)tr::Scaled(kN, sc);
    const float sx = W / (kN * 2.0f), sy = H / (float)kN;
    px.assign((size_t)W * H * 4, 0);
    for (int cell = 0; cell < 2; ++cell) {
        const Cell icon = ReadCell(src, bgr, cell);
        const Wide wide(icon);
        const std::vector<float> oneWay = OneWay(wide);
        const int x0 = cell ? (int)ceilf(kN * sx - 0.5f) : 0, w = cell ? W - x0 : (int)ceilf(kN * sx - 0.5f), n = w * H;
        auto U = [&](int x) { return (x + x0 + 0.5f) / sx - cell * kN - 0.5f; };
        auto V = [&](int y) { return (y + 0.5f) / sy - 0.5f; };
        Image s;
        s.w = w, s.h = H, s.d.resize((size_t)n * 4);
        std::vector<float> lo(s.d.size()), hi(s.d.size());
        std::vector<int> busy;  // the pixels with different texels around: the others stay
        for (int i = 0; i < n; ++i) {
            const float u = U(i % w), v = V(i / w);
            Along(wide, u, v, &s.d[i * 4]);
            s.d[i * 4 + 3] = 1;
            const float* const p = &wide.c[(((int)floorf(v) + 2) * wide.kW + (int)floorf(u) + 2) * 4];
            const __m128 a = _mm_loadu_ps(p), b = _mm_loadu_ps(p + 4), c = _mm_loadu_ps(p + wide.kW * 4), d = _mm_loadu_ps(p + wide.kW * 4 + 4);
            _mm_storeu_ps(&lo[i * 4], _mm_min_ps(_mm_min_ps(a, b), _mm_min_ps(c, d)));
            _mm_storeu_ps(&hi[i * 4], _mm_max_ps(_mm_max_ps(a, b), _mm_max_ps(c, d)));
            if (memcmp(&lo[i * 4], &hi[i * 4], 12)) busy.push_back(i);
        }
        const std::vector<float> soft = s.d;
        std::vector<float> lum(n), way((size_t)n * 4), half((size_t)n * 4), off(kN * kN * 3);
        auto X = [&](int x) { return std::min(std::max(x, 0), w - 1); };
        auto Y = [&](int y) { return std::min(std::max(y, 0), H - 1) * w; };
        for (int step = 0; step < (int)(4 * sc + 0.5f); ++step) {
            for (int i = 0; i < n; ++i) lum[i] = (s.d[i * 4] + s.d[i * 4 + 1] + s.d[i * 4 + 2]) / 3;
            for (int i : busy) {
                const int x = i % w, y = i / w;
                const float dx = (lum[Y(y) + X(x + 1)] - lum[Y(y) + X(x - 1)]) / 2, dy = (lum[Y(y + 1) + x] - lum[Y(y - 1) + x]) / 2;
                _mm_storeu_ps(&way[i * 4], _mm_setr_ps(dx * dx, dx * dy, dy * dy, 0));
            }
            auto blur = [&](const std::vector<float>& from, std::vector<float>& to, bool down) {
                static const float share[3] = {1, 0.7165f, 0.2636f};  // e^(-d * d / 3)
                for (int i : busy) {
                    __m128 t = _mm_setzero_ps();
                    for (int k = -2; k <= 2; ++k)
                        t = _mm_add_ps(t, _mm_mul_ps(_mm_loadu_ps(&from[(size_t)(down ? Y(i / w + k) + i % w : i / w * w + X(i % w + k)) * 4]), _mm_set1_ps(share[abs(k)])));
                    _mm_storeu_ps(&to[(size_t)i * 4], t);
                }
            };
            blur(way, half, false), blur(half, way, true);
            Image next = s;
            for (int i : busy) {
                const float a = way[i * 4], b = way[i * 4 + 1], d = way[i * 4 + 2], q = sqrtf((a - d) * (a - d) + 4 * b * b);
                const float turn = q > 0 ? (a - d) / q : 1, r = q / (a + d + 30);
                const float c = sqrtf((1 + turn) / 2), e = b < 0 ? -sqrtf((1 - turn) / 2) : sqrtf((1 - turn) / 2);  // across the edge
                auto at = [&](float dx, float dy) {
                    const float u = i % w + dx, v = i / w + dy;
                    const int fx = (int)floorf(u), fy = (int)floorf(v);
                    const __m128 p = _mm_set1_ps(u - fx), h = _mm_set1_ps(v - fy);
                    auto g = [&](int k, int j) { return _mm_loadu_ps(&s.d[(size_t)(Y(fy + j) + X(fx + k)) * 4]); };
                    auto mix = [](__m128 l, __m128 m, __m128 t) { return _mm_add_ps(l, _mm_mul_ps(_mm_sub_ps(m, l), t)); };
                    return mix(mix(g(0, 0), g(1, 0), p), mix(g(0, 1), g(1, 1), p), h);
                };
                const __m128 v = _mm_loadu_ps(&s.d[i * 4]), two = _mm_add_ps(v, v), f = at(c, e), g = at(-c, -e);
                float bend[4];
                _mm_storeu_ps(bend, _mm_sub_ps(_mm_add_ps(f, g), two));
                const float side = std::min(std::max((bend[0] + bend[1] + bend[2]) / 12, -1.0f), 1.0f);  // of the edge
                const __m128 rise = _mm_andnot_ps(_mm_set1_ps(-0.0f), _mm_sub_ps(f, g));
                const __m128 along = _mm_sub_ps(_mm_add_ps(at(-e, c), at(e, -c)), two);
                _mm_storeu_ps(&next.d[i * 4], _mm_sub_ps(_mm_add_ps(v, _mm_mul_ps(along, _mm_set1_ps(r * 0.3f))), _mm_mul_ps(rise, _mm_set1_ps(r * side * 0.075f))));
            }
            const std::vector<float> back = Place(next, 1 / sx, 1 / sy, x0 / sx - cell * kN, 0, kN, kN);
            for (int i = 0; i < kN * kN * 3; ++i) off[i] = icon[i] - back[i / 3 * 4 + i % 3] / std::max(back[i / 3 * 4 + 3], 0.01f);
            for (int i : busy) {
                float o[4] = {};
                Between<3>(off, U(i % w), V(i / w), o);
                const __m128 v = _mm_add_ps(_mm_loadu_ps(&next.d[i * 4]), _mm_mul_ps(_mm_loadu_ps(o), _mm_set1_ps(0.5f)));
                _mm_storeu_ps(&s.d[i * 4], _mm_max_ps(_mm_loadu_ps(&lo[i * 4]), _mm_min_ps(_mm_loadu_ps(&hi[i * 4]), v)));
                s.d[i * 4 + 3] = 1;
            }
        }
        for (int i = 0; i < n; ++i) {
            const int x = i % w + x0, y = i / w;
            float k;
            Between<1>(oneWay, U(i % w), V(y), &k);
            uint8_t* const o = &px[((size_t)y * W + x) * 4];
            for (int e = 0; e < 3; ++e) o[bgr ? 2 - e : e] = (uint8_t)(std::min(std::max(soft[i * 4 + e] + (s.d[i * 4 + e] - soft[i * 4 + e]) * k, 0.0f), 255.0f) + 0.5f);
            o[3] = src[(std::min((int)((y + 0.5f) / sy), kN - 1) * kN * 2 + std::min((int)((x + 0.5f) / sx), kN * 2 - 1)) * 4 + 3];
        }
    }
}

// whether the shrunk picture p shows the icon: the mean difference and the worst 5 x 5 patch are small (a shadow under the
// object counts little, as the pictures have none); score: the lower, the nearer
static bool Fits(const Cell& icon, const std::vector<float>& p, float* score) {
    static const float ground[3] = {104, 164, 184};  // the background of the game's icons
    Cell d(icon.size());
    float sum = 0, worst = 0;
    for (int i = 0; i < kN * kN; ++i) {
        const float free = 1 - p[i * 4 + 3], *c = &icon[i * 3];
        const bool shadow = free > 0.6f && c[0] + c[1] + c[2] < 452 && c[2] >= c[0] - 4 && c[1] >= c[0] - 4;
        for (int e = 0; e < 3; ++e) {
            d[i * 3 + e] = (c[e] - (p[i * 4 + e] + ground[e] * free)) * (shadow ? 0.3f : 1);
            sum += d[i * 3 + e] * d[i * 3 + e];
        }
    }
    for (int y = 0; y + 5 <= kN; ++y)
        for (int x = 0; x + 5 <= kN; ++x) {
            float t[3] = {};
            for (int i = 0; i < 75; ++i) t[i % 3] += d[((y + i / 15) * kN + x + i / 3 % 5) * 3 + i % 3];
            worst = std::max(worst, sqrtf(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]) / 25);
        }
    const float mean = sqrtf(sum / (kN * kN * 3));
    *score = mean + 0.25f * worst;
    return mean < 12 && worst < 30;
}

// The game makers' usual way, for objects not in caticons.h: direction 16, else 4 (beds), all of it, shrunk until its
// larger side is 37 texels, in the middle; each state until one fits the icon (how, at). False = none does, or the
// object is hardly larger than that.
static bool Usual(const File& f, int id, const uint8_t* src, bool bgr, How& how, Spot& at) {
    Image s;
    const Cell icon = ReadCell(src, bgr, 0);
    int states = 1;
    for (auto& q : f.obj) states = std::max(states, q.states);
    states = std::min(states, 40);
    for (int n = 0; n < states * 2; ++n) {
        how.dir = n < states ? 16 : 4, how.state[0] = n % states;
        if (!Compose(f, id, how, s)) continue;
        int x0 = s.w, y0 = s.h, x1 = 0, y1 = 0;
        for (int i = 0; i < s.w * s.h; ++i)
            if (s.d[(size_t)i * 4 + 3] > 0.1f)
                x0 = std::min(x0, i % s.w), x1 = std::max(x1, i % s.w + 1), y0 = std::min(y0, i / s.w), y1 = i / s.w + 1;
        if (!x1) continue;
        const float z = std::min(1.0f, kN / (float)std::max(x1 - x0, y1 - y0));
        if (z > 0.83f && !how.state[0]) return false;
        float best = 1e9f;
        bool fits = false;
        for (float dy : {0.0f, -1.0f, 1.0f, -0.5f, 0.5f})
            for (float dx : {0.0f, -1.0f, 1.0f, -0.5f, 0.5f}) {
                const Spot q{z, (kN - (x1 - x0) * z) / 2 + dx - x0 * z, (kN - (y1 - y0) * z) / 2 + dy - y0 * z};
                float score;
                const bool ok = Fits(icon, Place(s, z, z, q.x, q.y, kN, kN), &score);
                if (score < best) best = score, fits = ok, at = q;
            }
        if (fits) return true;
    }
    return false;
}

// a quick look before the whole icon is compared: the mean red and blue of each quarter of its normal state
static uint64_t Signature(const uint8_t* src, bool bgr) {
    uint64_t s = 0;
    for (int q = 0; q < 8; ++q) {
        const int x0 = q & 4 ? 18 : 0, x1 = q & 4 ? kN : 18, y0 = q & 2 ? 18 : 0, y1 = q & 2 ? kN : 18;
        const bool red = !(q & 1);
        uint32_t t = 0;
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) t += src[(y * kN * 2 + x) * 4 + (red == bgr ? 2 : 0)];
        s = s << 8 | t / ((x1 - x0) * (y1 - y0));
    }
    return s;
}
static bool Near(uint64_t a, uint64_t b) {
    for (int i = 0; i < 64; i += 8)
        if (abs((int)(a >> i & 255) - (int)(b >> i & 255)) > 5) return false;
    return true;
}

// The game's files, as a worker needs them: the directories of the archives read so far, the last file taken from them
// (many objects share one), and the icons of downloaded objects and of later packs.
struct Files {
    std::wstring game;  // the game's folder, with a \ at the end
    std::map<std::wstring, std::map<std::string, tr::FarEntry>> archives;
    std::wstring last;
    File file;
    struct Found {
        std::wstring file;
        int id;
        uint64_t sig;
        int fits = 0;  // how it is drawn: 0 not tried yet, 1 found (how, at), 2 its pictures do not fit
        How how;
        Spot at{};
    };
    std::vector<Found> own;
    bool listed = false;
    std::vector<std::wstring> todo;  // files there not read yet

    static std::string Lower(std::string s) {
        for (auto& c : s) c = (char)tolower((unsigned char)c);
        return s;
    }
    const std::map<std::string, tr::FarEntry>& Archive(const std::wstring& path) {
        auto it = archives.find(path);
        if (it != archives.end()) return it->second;
        auto& dir = archives[path];
        FILE* fp = _wfsopen((game + path).c_str(), L"rb", _SH_DENYNO);  // (the game may have it open)
        if (!fp) return dir;
        std::vector<tr::FarEntry> list;
        if (tr::FarList(fp, list))
            for (auto& e : list) dir[Lower(e.name)] = e;
        fclose(fp);
        return dir;
    }
    // path: archive|file, or a loose file; empty = not there
    std::vector<uint8_t> Read(const std::wstring& path) {
        std::vector<uint8_t> b;
        const size_t bar = path.find(L'|');
        long off = 0, size = -1;
        if (bar != std::wstring::npos) {
            std::string name;
            for (wchar_t c : path.substr(bar + 1)) name += (char)c;
            const auto& dir = Archive(path.substr(0, bar));
            auto it = dir.find(Lower(name));
            if (it == dir.end()) return b;
            off = (long)it->second.off, size = (long)it->second.size;
        }
        FILE* fp = _wfsopen((game + path.substr(0, bar)).c_str(), L"rb", _SH_DENYNO);
        if (!fp) return b;
        if (size < 0 && !fseek(fp, 0, SEEK_END)) size = ftell(fp);
        if (size > 0 && size < (64 << 20) && !fseek(fp, off, SEEK_SET)) {
            b.resize(size);
            if (fread(b.data(), 1, b.size(), fp) != b.size()) b.clear();
        }
        fclose(fp);
        return b;
    }
    const File& Get(const std::wstring& path) {
        if (path != last) {
            last.clear();
            file = Parse(Read(path));
            last = path;
        }
        return file;
    }
    // the icon as the game uploads it (blue first, alpha 255); false = another size or format
    static bool Upload(const std::vector<uint8_t>& bmp, std::vector<uint8_t>& up) {
        uint32_t w, h;
        std::vector<uint32_t> px;
        if (!pr::ReadBmp(bmp, w, h, px) || w != kN * 2 || h != kN) return false;
        up.resize(px.size() * 4);
        for (size_t i = 0; i < px.size(); ++i) {
            const uint32_t c = px[i] | 0xff000000;
            memcpy(&up[i * 4], &c, 4);
        }
        return true;
    }
    // whether the icon with that number in that file is src (each colour within 8: the game may round it)
    bool Is(const std::wstring& path, int id, const uint8_t* src, bool bgr) {
        const File& f = Get(path);
        auto it = f.bmp.find(id);
        std::vector<uint8_t> up;
        if (it == f.bmp.end() || !Upload(it->second, up)) return false;
        for (size_t i = 0; i < up.size(); ++i)
            if (i % 4 < 3 && abs(up[i] - src[i / 4 * 4 + (bgr ? i % 4 : 2 - i % 4)]) > 8) return false;
        return true;
    }
    // whether a folder is a pack that caticons.h does not know: ExpansionPack8 (The Sims: Seasons) or a higher number
    static bool LaterPack(const wchar_t* name) {
        if (_wcsnicmp(name, L"ExpansionPack", 13) || !iswdigit(name[13])) return false;
        wchar_t* end;
        return wcstol(name + 13, &end, 10) > 7 && !*end;
    }
    void ListPacks() {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((game + L"ExpansionPack*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return;
        do {
            if (LaterPack(fd.cFileName)) List(std::wstring(fd.cFileName) + L"\\");
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    // all files that caticons.h does not know, into todo
    void ListAll() {
        listed = true;
        ListPacks();
        for (auto dir : {L"Downloads\\", L"GameData\\UserObjects\\"}) List(dir);
    }
    // the files under a folder, into todo
    void List(const std::wstring& dir) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((game + dir + L"*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return;
        do {
            const std::wstring name = fd.cFileName;
            const wchar_t* const ext = name.size() > 4 ? &name[name.size() - 4] : L"";
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT || name == L"." || name == L"..") continue;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) List(dir + name + L"\\");
            else if (!_wcsicmp(ext, L".iff") || !_wcsicmp(ext, L".far")) todo.push_back(dir + name);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    // the icons in the next of them, into own (an archive: its files are next)
    // shortcut: reads every file there once per session, in the background; keep the result on disk if that gets too slow
    void ReadNext() {
        const std::wstring path = todo.back();
        todo.pop_back();
        if (path.find(L'|') == std::wstring::npos && !_wcsicmp(&path[path.size() - 4], L".far")) {
            for (auto& e : Archive(path)) {
                if (e.first.size() < 5 || e.first.substr(e.first.size() - 4) != ".iff") continue;
                todo.push_back(path + L"|");
                for (char c : e.first) todo.back() += (wchar_t)(unsigned char)c;
            }
            return;
        }
        pr::Chunks(Read(path), [&](const char* type, int id, std::vector<uint8_t>&& bmp) {
            std::vector<uint8_t> up;
            if (!memcmp(type, "BMP_", 4) && Upload(bmp, up)) own.push_back(Found{path, id, Signature(up.data(), true)});
        });
    }
    // how that icon is drawn, if not tried yet
    void Fit(Found& k) {
        if (k.fits) return;
        k.fits = 2;
        const File& f = Get(k.file);
        auto it = f.bmp.find(k.id);
        std::vector<uint8_t> up;
        if (it != f.bmp.end() && Upload(it->second, up) && Usual(f, k.id, up.data(), true, k.how, k.at)) k.fits = 1;
    }
};

// The icon src (74x37 texels, 4 bytes each; bgr: blue first) at scale sc into px, in the same format, if caticons.h lists
// it: 1 drawn, 2 it stays as it is, 0 not in the list. note: which one it is, or why it stays.
static int Known(Files& files, const uint8_t* src, bool bgr, float sc, std::vector<uint8_t>& px, std::string& note) {
    const uint64_t sig = Signature(src, bgr);
    Image s;
    for (auto& k : kIcons) {
        if (!Near(k.sig, sig)) continue;
        const std::string name = FileOf(k);
        const std::wstring path(name.begin(), name.end());
        if (!files.Is(path, k.id, src, bgr)) continue;
        const How how = ReadHow(k.how);
        note = name + " " + std::to_string(k.id);
        if (!Compose(files.Get(path), k.id, how, s)) return note += ": its pictures are not readable", 2;
        return Mix(src, bgr, sc, std::move(s), Spot{k.z, k.x, k.y}, how.kind == 'o', px), 1;
    }
    return 0;
}

// the same for an icon of a downloaded object or a later pack, after Fit: 1 or 2
static int Paint(Files& files, const Files::Found& k, const uint8_t* src, bool bgr, float sc, std::vector<uint8_t>& px, std::string& note) {
    note.clear();
    for (wchar_t c : k.file) note += c < 128 ? (char)c : '?';
    note += " " + std::to_string(k.id);
    Image s;
    if (k.fits != 1 || !Compose(files.Get(k.file), k.id, k.how, s)) return note += ": its pictures do not fit the icon", 2;
    return Mix(src, bgr, sc, std::move(s), k.at, false, px), 1;
}

// The same for those icons in the files read so far, from the one with number next on; 0 = in none of them, and there are
// more to read (ReadNext, the last folder first).
static int Own(Files& files, const uint8_t* src, bool bgr, float sc, std::vector<uint8_t>& px, std::string& note, size_t& next) {
    if (!files.listed) files.ListAll();
    const uint64_t sig = Signature(src, bgr);
    for (; next < files.own.size(); ++next) {
        Files::Found& k = files.own[next];
        if (!Near(k.sig, sig) || !files.Is(k.file, k.id, src, bgr)) continue;
        files.Fit(k);
        return Paint(files, k, src, bgr, sc, px, note);
    }
    note = "not in the list, nor an icon of a downloaded object or a later pack";
    return files.todo.empty() ? 2 : 0;
}

// an icon to draw, or pic (from its texels src); state: 0 waiting, 1 drawn, 2 stays as it is (from then on the job is the
// asker's again; the asker sets it to call a pic off)
struct Job {
    const pr::Pic* pic = nullptr;
    std::wstring game;
    std::vector<uint8_t> src, px;
    bool bgr = true;
    float sc = 1;
    std::string note;
    size_t next = 0;  // (Own)
    std::atomic<int> state{0};
};

// (never freed: the threads may still run when the DLL's other data goes)
struct Queue {
    static const int kThreads = 4;
    SRWLOCK lock = SRWLOCK_INIT;
    std::deque<std::shared_ptr<Job>> jobs;
    std::vector<std::shared_ptr<Job>> unknown;  // not in the list: until their file has been read
    bool busy[kThreads] = {};                   // threads running
    bool reading = false;                       // one of them has own
    bool ahead = false;                         // Prepare: some of own is not in ready yet
    std::vector<Files::Found> ready;            // the icons of own after Fit, for all threads
    Files files[kThreads], own;                 // each thread's; for the unknown icons
};
static Queue& TheQueue() {
    static Queue& q = *new Queue;
    return q;
}

// a job, by f, which gives its new state, or 0 if it cannot tell; false = it could not
template <class F>
static bool Try(Job& job, F&& f) {
    const ULONGLONG t0 = GetTickCount64();
    int r = 2;
    try {
        r = f();
        if (r) job.note += ", " + std::to_string(GetTickCount64() - t0) + " ms";
    } catch (const std::exception&) {  // out of memory: this one stays as it is
    }
    if (r) job.state.store(r, std::memory_order_release);
    return r != 0;
}

// r, the result of Known, Ready or Own; an icon that would stay as it is (2) is sharpened instead
static int OrSharpen(Job& job, int r) {
    if (r != 2) return r;
    Sharpen(job.src.data(), job.bgr, job.sc, job.px);
    job.note += "; enlarged";
    return 1;
}

// an unknown icon that Prepare has come to already: as Known
static int Ready(Queue& q, Files& files, const uint8_t* src, bool bgr, float sc, std::vector<uint8_t>& px, std::string& note) {
    const uint64_t sig = Signature(src, bgr);
    std::vector<Files::Found> alike;
    AcquireSRWLockShared(&q.lock);
    try {
        for (auto& k : q.ready)
            if (Near(k.sig, sig)) alike.push_back(k);
    } catch (const std::exception&) {  // out of memory: without these
    }
    ReleaseSRWLockShared(&q.lock);
    for (auto& k : alike)
        if (files.Is(k.file, k.id, src, bgr)) return Paint(files, k, src, bgr, sc, px, note);
    return 0;
}

// Prepare's next step, by the thread that has own: the folders, a file or an icon; false = that was all
static bool Ahead(Queue& q) {
    Files& own = q.own;
    if (!own.listed) return own.ListAll(), true;
    if (!own.todo.empty()) return own.ReadNext(), true;
    const size_t n = q.ready.size();  // (only this thread changes it)
    if (n == own.own.size()) return false;
    own.Fit(own.own[n]);
    Files::Found k = own.own[n];
    AcquireSRWLockExclusive(&q.lock);
    try {
        q.ready.push_back(std::move(k));
    } catch (const std::exception&) {  // out of memory: no more of them
        own.own.resize(n);
    }
    ReleaseSRWLockExclusive(&q.lock);
    return true;
}

// thread n: the jobs; without any, one of the threads looks for the unknown icons, a file at a time, or goes on with
// Prepare
static unsigned __stdcall Work(void* n) {
    Queue& q = TheQueue();
    const int me = (int)(INT_PTR)n;
    for (;;) {
        std::shared_ptr<Job> job;
        std::vector<std::shared_ptr<Job>> unknown;
        bool more = true;
        AcquireSRWLockExclusive(&q.lock);
        if (!q.jobs.empty()) {
            job = std::move(q.jobs.front());
            q.jobs.pop_front();
        } else if (!q.reading && (!q.unknown.empty() || q.ahead)) {
            q.reading = true;
            unknown.swap(q.unknown);
        } else
            q.busy[me] = false;
        const bool end = !q.busy[me];
        ReleaseSRWLockExclusive(&q.lock);
        if (end) return 0;
        if (job && job->pic) {
            if (!job->state) Try(*job, [&] { return pr::Draw(*job->pic, job->src.data(), job->bgr, job->sc, job->px, nullptr) ? 1 : 2; });
        } else if (job) {
            Files& files = q.files[me];
            files.game = job->game;
            if (!Try(*job, [&] {
                    const int r = Known(files, job->src.data(), job->bgr, job->sc, job->px, job->note);
                    return OrSharpen(*job, r ? r : Ready(q, files, job->src.data(), job->bgr, job->sc, job->px, job->note));
                }))
                unknown.push_back(job);
        } else if (unknown.empty()) {
            try {
                more = Ahead(q);
            } catch (const std::exception&) {  // out of memory: the rest when it is asked for
                more = false;
            }
        } else {
            size_t left = 0;
            for (auto& j : unknown) {
                q.own.game = j->game;
                if (!Try(*j, [&] { return OrSharpen(*j, Own(q.own, j->src.data(), j->bgr, j->sc, j->px, j->note, j->next)); })) unknown[left++] = j;
            }
            unknown.resize(left);
            try {
                if (left) q.own.ReadNext();
            } catch (const std::exception&) {  // out of memory: without that file
            }
        }
        AcquireSRWLockExclusive(&q.lock);
        q.unknown.insert(q.unknown.end(), unknown.begin(), unknown.end());
        if (!job) q.reading = false;
        if (!more) q.ahead = false;
        ReleaseSRWLockExclusive(&q.lock);
    }
}

// hands a job to the worker threads, which run only while there are any; none: Prepare's work
static void Post(const std::shared_ptr<Job>& job) {
    static const int most = [] {  // (one processor is left to the game)
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        return std::min(std::max((int)si.dwNumberOfProcessors - 1, 1), (int)Queue::kThreads);
    }();
    Queue& q = TheQueue();
    int me = -1;
    AcquireSRWLockExclusive(&q.lock);
    if (job) q.jobs.push_back(job);
    for (int i = 0; i < most && me < 0; ++i)
        if (!q.busy[i]) me = i, q.busy[i] = true;
    ReleaseSRWLockExclusive(&q.lock);
    if (me < 0) return;
    HMODULE self;  // the DLL stays loaded from here on: the threads run its code
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&Work), &self);
    HANDLE t = (HANDLE)_beginthreadex(nullptr, 0, Work, (void*)(INT_PTR)me, CREATE_SUSPENDED, nullptr);
    if (!t) {
        AcquireSRWLockExclusive(&q.lock);
        q.busy[me] = false;
        bool any = false;
        for (bool b : q.busy) any |= b;
        if (!any) {  // no thread at all: they stay as they are
            for (auto& j : q.jobs) j->state = 2;
            for (auto& j : q.unknown) j->state = 2;
            q.jobs.clear(), q.unknown.clear();
        }
        ReleaseSRWLockExclusive(&q.lock);
        return;
    }
    SetThreadPriority(t, THREAD_PRIORITY_BELOW_NORMAL);
    ResumeThread(t);
    CloseHandle(t);
}

// Finds out how the icons of downloaded objects and later packs are drawn, before a catalog shows them (once, while the
// game loads): that takes longer than drawing them. The drawings themselves would take 100 KB each at 3x.
static void Prepare(const std::wstring& game) {
    Queue& q = TheQueue();
    AcquireSRWLockExclusive(&q.lock);
    q.own.game = game;
    q.ahead = true;
    ReleaseSRWLockExclusive(&q.lock);
    Post(nullptr);
}

}  // namespace ct
