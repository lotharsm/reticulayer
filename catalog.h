// catalog.h: draws the icons of the Buy and Build catalogs at a larger scale (ui_redraw=).
//
// An icon is a 74x37 BMP_ chunk in the object's file: two states of 37x37 texels side by side, normal and highlighted.
// The game's makers got it by shrinking the object's pictures of the closest zoom. Those are in the same file, so this
// does the same again with less shrinking. caticons.h says for each icon of the game which pictures make it and where
// they lie (numbers only); objects in the Downloads folder are tried the usual way (Usual) and kept if they fit.
// Everything here runs on a thread of its own (Post), so the game never waits for it.
//
// An icon's line: its file (archive|file, or a loose file; |file: in the archive of the line above), the BMP_ chunk's
// number, its Signature, how it is put together, and where that lies on the icon: the scale, then the left and top edge,
// in the icon's texels. How, parts separated by spaces (none: the object's first state seen from direction 16):
//   d<n>  the direction    s<n>[,<n>...]  the state, of all tiles or of each    x<n>  without sprite n
//   a<tile>,<state>,<n>    also layer n of that state    l<n>  pixels per floor for objects two floors high
//   o     over the plain background: the icon shows an older look of the object, or another state
//   f<n>  floor: sprite n alone    w<n>  wallpaper: the third picture of sprite n (SPR#) alone
#pragma once
#include "picredraw.h"
#include <process.h>
#include <array>
#include <atomic>
#include <climits>
#include <deque>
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
    int dir = 16, floor = 0, sprite = 0;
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
        else h.kind = c, h.sprite = n[0];
    }
    return h;
}

// the object whose icon is BMP_ chunk `icon`, put together at full size; false = it has no such pictures
static bool Compose(const File& f, int icon, const How& how, Image& o) {
    if (how.kind == 'f') return Sprite(f, how.sprite, 0, o);
    if (how.kind == 'w') return Wallpaper(f, how.sprite, 2, o);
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
    auto weights = [](int n, int N, float z, float at) {  // per target pixel: (source pixel, share of the target pixel)
        std::vector<std::vector<std::pair<int, float>>> r(N);
        for (int i = 0; i < N; ++i) {
            const float a = std::max(0.0f, (i - at) / z), b = std::min((float)n, (i + 1 - at) / z);
            for (int k = (int)a; k < n && k < b; ++k) {
                const float q = (std::min(b, k + 1.0f) - std::max(a, (float)k)) * z;
                if (q > 0) r[i].push_back({k, q});
            }
        }
        return r;
    };
    const auto wx = weights(s.w, W, zx, x), wy = weights(s.h, H, zy, y);
    std::vector<float> t((size_t)W * s.h * 4), o((size_t)W * H * 4);
    for (int j = 0; j < s.h; ++j)
        for (int i = 0; i < W; ++i)
            for (auto& q : wx[i])
                for (int e = 0; e < 4; ++e) t[((size_t)j * W + i) * 4 + e] += s.d[((size_t)j * s.w + q.first) * 4 + e] * q.second;
    for (int j = 0; j < H; ++j)
        for (auto& q : wy[j])
            for (int i = 0; i < W * 4; ++i) o[(size_t)j * W * 4 + i] += t[(size_t)q.first * W * 4 + i] * q.second;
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

// the same along the edges in it: FSR 1's enlargement (EASU), as the upscale filter does on the GPU, 30 % of it plain
static void Along(const Cell& c, float u, float v, float* o) {
    const int fx = (int)floorf(u), fy = (int)floorf(v);
    const float ax = u - fx, ay = v - fy;
    auto at = [&](int i, int j) { return &c[(std::min(std::max(fy + j, 0), kN - 1) * kN + std::min(std::max(fx + i, 0), kN - 1)) * 3]; };
    auto lum = [&](int i, int j) { const float* p = at(i, j); return (p[0] * 0.5f + p[1] + p[2] * 0.5f) / 255; };
    float dx = 0, dy = 0, len = 0;
    for (int k = 0; k < 4; ++k) {
        const int i = k & 1, j = k >> 1;
        const float w = (i ? ax : 1 - ax) * (j ? ay : 1 - ay), m = lum(i, j);
        auto axis = [&](float lo, float hi, float& d) {
            const float most = std::max(fabsf(hi - m), fabsf(m - lo)), l = most > 0 ? std::min(1.0f, fabsf(hi - lo) / most) : 0;
            d += (hi - lo) * w, len += l * l * w;
        };
        axis(lum(i - 1, j), lum(i + 1, j), dx), axis(lum(i, j - 1), lum(i, j + 1), dy);
    }
    const float q = dx * dx + dy * dy;
    if (q < 1 / 32768.0f) dx = 1, dy = 0;
    else dx /= sqrtf(q), dy /= sqrtf(q);
    len = len * len / 4;
    const float sx = 1 + (1 / std::max(fabsf(dx), fabsf(dy)) - 1) * len, sy = 1 - 0.5f * len, lobe = 0.5f + (0.25f - 0.04f - 0.5f) * len;
    float sum[3] = {}, all = 0;
    for (int j = -1; j <= 2; ++j)
        for (int i = -1; i <= 2; ++i) {
            if ((i == -1 || i == 2) && (j == -1 || j == 2)) continue;
            const float x = i - ax, y = j - ay, a = (x * dx + y * dy) * sx, b = (-x * dy + y * dx) * sy;
            const float d = std::min(a * a + b * b, 1 / lobe), wb = 0.4f * d - 1, wa = lobe * d - 1;
            const float w = (25 / 16.0f * wb * wb - 9 / 16.0f) * wa * wa;
            for (int e = 0; e < 3; ++e) sum[e] += at(i, j)[e] * w;
            all += w;
        }
    for (int e = 0; e < 3; ++e) {
        const float p[4] = {at(0, 0)[e], at(1, 0)[e], at(0, 1)[e], at(1, 1)[e]};
        const float s = std::min(std::max({p[0], p[1], p[2], p[3]}), std::max(std::min({p[0], p[1], p[2], p[3]}), sum[e] / all));
        o[e] = s * 0.7f + ((p[0] * (1 - ax) + p[1] * ax) * (1 - ay) + (p[2] * (1 - ax) + p[3] * ax) * ay) * 0.3f;
    }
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
        for (int i = 0; i < kN * kN; ++i) {
            if (!own && low[i * 4 + 3] <= 0.03f) continue;
            int best = 0, dist = INT_MAX;  // (none free, or own: the corner's)
            for (int j = 0; !own && j < kN * kN; ++j) {
                const int dy = j / kN - i / kN, dx = j % kN - i % kN;
                if (low[j * 4 + 3] <= 0.03f && dx * dx + dy * dy < dist) dist = dx * dx + dy * dy, best = j;
            }
            for (int e = 0; e < 3; ++e) back[i * 3 + e] = icon[best * 3 + e];
        }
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
                if (h[3] < 1) Along(back, u, v, b);
                Between<3>(rest, u, v, c);
                Between<1>(keep, u, v, &k);
                if (k > 0) Along(icon, u, v, soft);
                uint8_t* o = &px[((size_t)y * W + x) * 4];
                for (int e = 0; e < 3; ++e) {
                    const float sharp = h[e] + b[e] * (1 - h[3]) + c[e];
                    o[bgr ? 2 - e : e] = (uint8_t)(std::min(std::max(sharp * (1 - k) + soft[e] * k, 0.0f), 255.0f) + 0.5f);
                }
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

// The game makers' usual way, for objects not in caticons.h: direction 16, all of it, shrunk until its larger side is 37
// texels, in the middle; each state until one fits the icon. False = none does, or the object is hardly larger than that.
static bool Usual(const File& f, int id, const uint8_t* src, bool bgr, Image& s, Spot& at) {
    const Cell icon = ReadCell(src, bgr, 0);
    int states = 1;
    for (auto& q : f.obj) states = std::max(states, q.states);
    for (int state = 0; state < std::min(states, 40); ++state) {
        How how;
        how.state[0] = state;
        if (!Compose(f, id, how, s)) continue;
        int x0 = s.w, y0 = s.h, x1 = 0, y1 = 0;
        for (int i = 0; i < s.w * s.h; ++i)
            if (s.d[(size_t)i * 4 + 3] > 0.1f)
                x0 = std::min(x0, i % s.w), x1 = std::max(x1, i % s.w + 1), y0 = std::min(y0, i / s.w), y1 = i / s.w + 1;
        if (!x1) continue;
        const float z = std::min(1.0f, kN / (float)std::max(x1 - x0, y1 - y0));
        if (z > 0.83f && !state) return false;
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

// The game's files, as the worker needs them: the directories of the archives read so far, the last file taken from them
// (many objects share one), and the icons in the Downloads folder.
struct Files {
    std::wstring game;  // the game's folder, with a \ at the end
    std::map<std::wstring, std::map<std::string, tr::FarEntry>> archives;
    std::wstring last;
    File file;
    struct Found { std::wstring file; int id; uint64_t sig; };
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
    // the files under a folder (downloaded objects), into todo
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
};

// The icon src (74x37 texels, 4 bytes each; bgr: blue first) at scale sc into px, in the same format; false = it stays as
// it is. note: which one it is, or why it stays. later: not to read the Downloads folder now; it is set if that is needed.
static bool Draw(Files& files, const uint8_t* src, bool bgr, float sc, std::vector<uint8_t>& px, std::string& note, bool* later = nullptr) {
    const uint64_t sig = Signature(src, bgr);
    Image s;
    for (auto& k : kIcons) {
        if (!Near(k.sig, sig)) continue;
        const std::string name = FileOf(k);
        const std::wstring path(name.begin(), name.end());
        if (!files.Is(path, k.id, src, bgr)) continue;
        const How how = ReadHow(k.how);
        note = name + " " + std::to_string(k.id);
        if (!Compose(files.Get(path), k.id, how, s)) return note += ": its pictures are not readable", false;
        return Mix(src, bgr, sc, std::move(s), Spot{k.z, k.x, k.y}, how.kind == 'o', px), true;
    }
    if (!files.listed) {
        files.listed = true;
        files.List(L"Downloads\\"), files.List(L"GameData\\UserObjects\\");
    }
    for (size_t i = 0;; ++i) {
        while (i == files.own.size()) {
            note = "not in the list, nor an icon of a downloaded object";
            if (files.todo.empty()) return false;
            if (later) return *later = true, false;
            files.ReadNext();
        }
        const Files::Found k = files.own[i];
        if (!Near(k.sig, sig) || !files.Is(k.file, k.id, src, bgr)) continue;
        Spot at;
        note.clear();
        for (wchar_t c : k.file) note += c < 128 ? (char)c : '?';
        note += " " + std::to_string(k.id) + ", downloaded";
        if (!Usual(files.Get(k.file), k.id, src, bgr, s, at)) return note += ": its pictures do not fit the icon", false;
        return Mix(src, bgr, sc, std::move(s), at, false, px), true;
    }
}

// an icon to draw; state: 0 waiting, 1 drawn, 2 stays as it is (from then on the job is the asker's again)
struct Job {
    std::wstring game;
    std::vector<uint8_t> src, px;
    bool bgr = true;
    float sc = 1;
    std::string note;
    std::atomic<int> state{0};
};

// (never freed: the thread may still run when the DLL's other data goes)
struct Queue {
    SRWLOCK lock = SRWLOCK_INIT;
    std::deque<std::shared_ptr<Job>> jobs;
    bool running = false;
    // the thread's:
    Files files;
    std::vector<std::shared_ptr<Job>> unknown;  // icons of downloaded objects, perhaps: until their file has been read
};
static Queue& TheQueue() {
    static Queue& q = *new Queue;
    return q;
}

// reads one more downloaded file; the unknown icons that may be in it (after the last one: all) are jobs again
static void ReadOne(Queue& q) {
    const size_t from = q.files.own.size();
    try {
        if (!q.files.todo.empty()) q.files.ReadNext();
    } catch (const std::exception&) {  // out of memory: without that file
    }
    std::vector<std::shared_ptr<Job>> still;
    AcquireSRWLockExclusive(&q.lock);
    for (auto& job : q.unknown) {
        bool maybe = q.files.todo.empty();
        for (size_t i = from; i < q.files.own.size() && !maybe; ++i) maybe = Near(q.files.own[i].sig, Signature(job->src.data(), job->bgr));
        (maybe ? (void)q.jobs.push_back(job) : still.push_back(job));
    }
    ReleaseSRWLockExclusive(&q.lock);
    q.unknown.swap(still);
}

static unsigned __stdcall Work(void*) {
    Queue& q = TheQueue();
    for (;;) {
        std::shared_ptr<Job> job;
        AcquireSRWLockExclusive(&q.lock);
        if (!q.jobs.empty()) {
            job = std::move(q.jobs.front());
            q.jobs.pop_front();
        }
        if (!job && q.unknown.empty()) q.running = false;
        const bool end = !q.running;
        ReleaseSRWLockExclusive(&q.lock);
        if (end) return 0;
        if (!job) {
            ReadOne(q);
            continue;
        }
        const ULONGLONG t0 = GetTickCount64();
        bool ok = false, later = false;
        try {
            q.files.game = job->game;
            ok = Draw(q.files, job->src.data(), job->bgr, job->sc, job->px, job->note, &later);
            if (later) {
                q.unknown.push_back(job);
                continue;
            }
            job->note += ", " + std::to_string(GetTickCount64() - t0) + " ms";
        } catch (const std::exception&) {  // out of memory: this one stays as it is
            ok = false;
        }
        job->state.store(ok ? 1 : 2, std::memory_order_release);
    }
}

// hands a job to the worker thread, which runs only while there are any
static void Post(const std::shared_ptr<Job>& job) {
    Queue& q = TheQueue();
    AcquireSRWLockExclusive(&q.lock);
    q.jobs.push_back(job);
    const bool start = !q.running;
    q.running = true;
    ReleaseSRWLockExclusive(&q.lock);
    if (!start) return;
    HMODULE self;  // the DLL stays loaded from here on: the thread runs its code
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&Work), &self);
    HANDLE t = (HANDLE)_beginthreadex(nullptr, 0, Work, nullptr, CREATE_SUSPENDED, nullptr);
    if (!t) {  // no thread: they stay as they are
        AcquireSRWLockExclusive(&q.lock);
        for (auto& j : q.jobs) j->state = 2;
        q.jobs.clear(), q.running = false;
        ReleaseSRWLockExclusive(&q.lock);
        return;
    }
    SetThreadPriority(t, THREAD_PRIORITY_BELOW_NORMAL);
    ResumeThread(t);
    CloseHandle(t);
}

}  // namespace ct
