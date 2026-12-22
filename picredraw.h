// picredraw.h: redraws the game's small UI pictures from shapes at a larger scale (ui_redraw=).
//
// uipictures.h lists the pictures: their name in UIGraphics\UIGraphics.far, their grid of cells (button states: the
// same shapes in other colours) and their shapes, in texels of one cell. No colour is stored: Draw() finds each shape's
// colour from the picture itself (least squares: the shapes, painted and averaged per texel, must give the picture;
// texels far from that count little), so every state gets its own. A picture is redrawn only if its file in the archive
// is the one the shapes were made for and the upload shows that file (Find); anything else is left alone.
//
// Shapes, separated by ';':
//   X:<path>   names a path: M x y / L x y ... / C x1 y1 x2 y2 x y ... / Z, E cx cy rx ry (ellipse),
//              R x0 y0 x1 y1 r (rounded rectangle); subpaths inside each other are holes (even-odd)
//   X=<expr>   names an expression: a name, then any of |Y (and Y), &Y (inside Y only), /Y (without Y); each name may
//              be moved: Y+dx dy
//   <expr>     paints it, over what is there; ~<expr>: with a colour that changes linearly over the shape;
//              ^<expr>: with the picture itself, smoothly enlarged and without its dithering (soft shading), as if
//              the other shapes were not there;
//              !<expr>: with the colour of its brightest texels (thin light lines, blurred in the picture)
#pragma once
#include "textredraw.h"
#include <map>

namespace pr {

struct Pic {
    const char* name;  // in UIGraphics.far
    uint16_t w, h;
    uint8_t nx, ny;     // cells
    uint64_t hash;      // FNV-1a of the file
    const char* shapes;
};
#include "uipictures.h"

static uint64_t Fnv(const std::vector<uint8_t>& b) {
    uint64_t h = 14695981039346656037ull;
    for (uint8_t c : b) h = (h ^ c) * 1099511628211ull;
    return h;
}

// a BMP file (8-bit, plain or RLE; 24-bit) as 0xRRGGBB texels, top row first; false = another format, or cut short
static bool ReadBmp(const std::vector<uint8_t>& f, uint32_t& w, uint32_t& h, std::vector<uint32_t>& px) {
    auto u32 = [&](size_t at) { return f[at] | f[at + 1] << 8 | f[at + 2] << 16 | (uint32_t)f[at + 3] << 24; };
    if (f.size() < 54 || f[0] != 'B' || f[1] != 'M') return false;
    const uint32_t off = u32(10), hs = u32(14), bpp = f[28], comp = u32(30);
    w = u32(18), h = u32(22);
    if (!w || !h || w > 4096 || h > 4096 || hs > 256 || (bpp != 8 && bpp != 24) || comp > (bpp == 8 ? 1u : 0u)) return false;
    if (off > f.size() || (bpp == 8 && 14 + hs + 1024 > f.size())) return false;
    auto pal = [&](uint8_t i) { return u32(14 + hs + i * 4) & 0xffffff; };
    px.assign((size_t)w * h, 0);
    if (!comp) {
        const size_t row = ((size_t)w * bpp + 31) / 32 * 4;
        if (off + row * h > f.size()) return false;
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x) {
                const uint8_t* p = &f[off + (h - 1 - y) * row + x * (bpp / 8)];
                px[(size_t)y * w + x] = bpp == 8 ? pal(*p) : (uint32_t)(p[2] << 16 | p[1] << 8 | p[0]);
            }
        return true;
    }
    uint32_t x = 0, y = 0;
    auto put = [&](uint8_t v) {
        if (x < w && y < h) px[(size_t)(h - 1 - y) * w + x] = pal(v);
        ++x;
    };
    for (size_t p = off; p + 1 < f.size();) {
        const uint8_t n = f[p], v = f[p + 1];
        p += 2;
        if (n) {
            for (int i = 0; i < n; ++i) put(v);
        } else if (v == 0) {
            x = 0, ++y;
        } else if (v == 1) {
            return true;
        } else if (v == 2) {
            if (p + 1 >= f.size()) return false;
            x += f[p], y += f[p + 1], p += 2;
        } else {
            if (p + v > f.size()) return false;
            for (int i = 0; i < v; ++i) put(f[p + i]);
            p += v + (v & 1);
        }
    }
    return true;
}

struct Pt { float x, y; };
struct Term {
    char op, name;  // op: '|', '&', '/'; the first is '|'
    float dx, dy;
};
struct Shapes {
    std::map<char, std::vector<std::vector<Pt>>> paths;
    std::map<char, std::vector<Term>> exprs;
    struct Paint { std::vector<Term> e; bool grad, pic, bright; };
    std::vector<Paint> paint;
    bool ok = true;
};

struct Parser {
    const char* p;
    void Skip() { while (*p == ' ' || *p == '\n') ++p; }
    bool More() { Skip(); return *p == '-' || *p == '.' || (*p >= '0' && *p <= '9'); }
    // (not strtof: a decimal comma set by the game's or a mod's setlocale would break it)
    float Num() {
        Skip();
        const bool neg = *p == '-';
        if (neg) ++p;
        float v = 0, d = 1;
        while (*p >= '0' && *p <= '9') v = v * 10 + (*p++ - '0');
        if (*p == '.')
            for (++p; *p >= '0' && *p <= '9'; ++p) v += (*p - '0') * (d /= 10);
        return neg ? -v : v;
    }
};

static bool ParsePath(Parser& in, std::vector<std::vector<Pt>>& out) {
    auto arc = [&](std::vector<Pt>& v, float cx, float cy, float rx, float ry, int from, int n) {
        for (int i = from; i <= from + n; ++i) v.push_back(Pt{cx + rx * cosf(i * 3.14159265f / 48), cy + ry * sinf(i * 3.14159265f / 48)});
    };
    char cmd = 0;
    for (in.Skip(); *in.p && *in.p != ';'; in.Skip()) {
        if (!in.More()) {
            cmd = *in.p++;
            if (cmd == 'Z') continue;
        }
        if (!in.More()) return false;
        const float a = in.Num(), b = in.Num();
        if (cmd == 'M') {
            out.push_back({Pt{a, b}});
            cmd = 'L';
        } else if (cmd == 'L' && !out.empty()) {
            out.back().push_back(Pt{a, b});
        } else if (cmd == 'C' && !out.empty()) {
            const float c = in.Num(), d = in.Num(), e = in.Num(), f = in.Num();
            const Pt s = out.back().back();
            for (int i = 1; i <= 16; ++i) {
                const float t = i / 16.0f, u = 1 - t;
                out.back().push_back(Pt{u * u * u * s.x + 3 * u * u * t * a + 3 * u * t * t * c + t * t * t * e,
                                        u * u * u * s.y + 3 * u * u * t * b + 3 * u * t * t * d + t * t * t * f});
            }
        } else if (cmd == 'E') {
            const float rx = in.Num(), ry = in.Num();
            out.emplace_back();
            arc(out.back(), a, b, rx, ry, 0, 96);
        } else if (cmd == 'R') {
            const float c = in.Num(), d = in.Num(), r = in.Num();
            out.emplace_back();
            arc(out.back(), c - r, d - r, r, r, 0, 24);
            arc(out.back(), a + r, d - r, r, r, 24, 24);
            arc(out.back(), a + r, b + r, r, r, 48, 24);
            arc(out.back(), c - r, b + r, r, r, 72, 24);
        } else {
            return false;
        }
    }
    return !out.empty();
}

static Shapes Parse(const char* text) {
    Shapes s;
    Parser in{text};
    auto expr = [&]() {
        std::vector<Term> e;
        char op = '|';
        for (in.Skip(); *in.p && *in.p != ';'; in.Skip()) {
            Term t{op, *in.p++, 0, 0};
            if (*in.p == '+') ++in.p, t.dx = in.Num(), t.dy = in.Num();
            s.ok = s.ok && (s.paths.count(t.name) || s.exprs.count(t.name));
            e.push_back(t);
            in.Skip();
            if (*in.p && *in.p != ';') op = *in.p++;
        }
        s.ok = s.ok && !e.empty();
        return e;
    };
    for (; s.ok && *in.p; in.Skip()) {
        in.Skip();
        const char* const at = in.p;
        if (at[0] && at[1] == ':') {
            in.p += 2;
            s.ok = ParsePath(in, s.paths[at[0]]);
        } else if (at[0] && at[1] == '=') {
            in.p += 2;
            auto e = expr();
            s.exprs[at[0]] = e;
        } else if (*at) {
            const bool grad = *at == '~', pic = *at == '^', bright = *at == '!';
            in.p += grad || pic || bright;
            s.paint.push_back(Shapes::Paint{expr(), grad, pic, bright});
        }
        if (*in.p == ';') ++in.p;
    }
    s.ok = s.ok && !s.paint.empty();
    return s;
}

// which samples of one row are inside an expression; samples lie at (i + 0.5) / rate texels, x0 = the first one's
// texel. false = none
static bool Row(const Shapes& s, const std::vector<Term>& e, float dx, float dy, float y, float x0, float rate, std::vector<uint8_t>& in) {
    std::vector<uint8_t> one;
    std::vector<float> xs;
    std::fill(in.begin(), in.end(), (uint8_t)0);
    bool any = false;
    for (const Term& t : e) {
        if (t.op != '|' && !any) continue;
        const float ox = dx + t.dx, oy = dy + t.dy;
        auto sub = s.exprs.find(t.name);
        bool some = false;
        one.resize(in.size());
        if (sub != s.exprs.end()) {
            some = Row(s, sub->second, ox, oy, y, x0, rate, one);
        } else {
            xs.clear();
            const float yy = y - oy;
            for (auto& poly : s.paths.at(t.name))
                for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++)
                    if ((poly[i].y > yy) != (poly[j].y > yy))
                        xs.push_back(poly[i].x + (yy - poly[i].y) * (poly[j].x - poly[i].x) / (poly[j].y - poly[i].y) + ox);
            std::sort(xs.begin(), xs.end());
            std::fill(one.begin(), one.end(), (uint8_t)0);
            const int n = (int)one.size();
            for (size_t i = 0; i + 1 < xs.size(); i += 2) {
                const int a = std::max(0, (int)ceilf((xs[i] - x0) * rate - 0.5f)), b = std::min(n, (int)ceilf((xs[i + 1] - x0) * rate - 0.5f));
                if (b > a) memset(&one[a], 1, b - a), some = true;
            }
        }
        if (t.op == '|') any |= some;
        if (t.op == '&' && !some) any = false, std::fill(in.begin(), in.end(), (uint8_t)0);
        if (!some) continue;
        uint8_t* o = in.data();
        const uint8_t* q = one.data();
        const size_t n = in.size();
        // (a loop each, which the compiler turns into 16 samples at a time)
        if (t.op == '|') for (size_t i = 0; i < n; ++i) o[i] |= q[i];
        else if (t.op == '&') for (size_t i = 0; i < n; ++i) o[i] &= q[i];
        else for (size_t i = 0; i < n; ++i) o[i] &= q[i] ^ 1;
    }
    return any;
}

// the topmost paint (1.., 0 = none) at each sample of one row
static void Top(const Shapes& s, float y, float x0, float rate, std::vector<uint8_t>& top) {
    std::vector<uint8_t> in(top.size());
    std::fill(top.begin(), top.end(), (uint8_t)0);
    for (size_t k = 0; k < s.paint.size(); ++k) {
        if (!Row(s, s.paint[k].e, 0, 0, y, x0, rate, in)) continue;
        const uint8_t v = (uint8_t)(k + 1);
        for (size_t i = 0; i < in.size(); ++i) top[i] = in[i] ? v : top[i];
    }
}

// Takes the dithering out of b (cw x ch texels, 3 floats each): each texel becomes the mean of the texels around it
// (mostly along the row, as the bars' colours change slowly there) that have nearly its colour. Edges and highlights
// stay, and so does a gradient: a texel counts only together with the one opposite.
static void Degrain(std::vector<float>& b, int cw, int ch) {
    const int R = 10, V = 2;
    const float range = 14;
    std::vector<float> guide(b.size()), out(b.size());  // guide: the mean of 5 in the row, so that no single grain decides
    for (int y = 0; y < ch; ++y)
        for (int x = 0; x < cw; ++x) {
            const int a = std::max(0, x - 2), z = std::min(cw - 1, x + 2);
            for (int i = a; i <= z; ++i)
                for (int e = 0; e < 3; ++e) guide[((size_t)y * cw + x) * 3 + e] += b[((size_t)y * cw + i) * 3 + e] / (z - a + 1);
        }
    float bell[V + 1][2 * R + 1];
    for (int j = 0; j <= V; ++j)
        for (int i = -R; i <= R; ++i) bell[j][i + R] = expf(-i * i / (R * R * 0.35f) - j * j / (V * V * 0.7f));
    for (int y = 0; y < ch; ++y)
        for (int x = 0; x < cw; ++x) {
            const int r = std::min(R, std::min(x, cw - 1 - x)), v = std::min(V, std::min(y, ch - 1 - y));
            const size_t p = ((size_t)y * cw + x) * 3;
            float sum[3] = {}, n = 0;
            for (int j = 0; j <= v; ++j)
                for (int i = j ? -r : 0; i <= r; ++i) {
                    const size_t q = ((size_t)(y + j) * cw + x + i) * 3, o = ((size_t)(y - j) * cw + x - i) * 3;
                    float d = 0;
                    for (int e = 0; e < 3; ++e)
                        d = std::max(d, std::max(fabsf(guide[q + e] - guide[p + e]), fabsf(guide[o + e] - guide[p + e])));
                    if (d >= range) continue;
                    const float w = (1 - d / range) * bell[j][i + R] * (i || j ? 1 : 0.5f);
                    n += 2 * w;
                    for (int e = 0; e < 3; ++e) sum[e] += w * (b[q + e] + b[o + e]);
                }
            for (int e = 0; e < 3; ++e) out[p + e] = sum[e] / n;
        }
    b.swap(out);
}

// The part of a cell (cw x ch texels at t, rows of w) that ^ paints show: its texels where no other paint is near (cov:
// the shares, see Draw), carried on over short gaps in a row (the bars' stripes), then spread into the rest, without its
// dithering. 3 floats per texel
static std::vector<float> Backdrop(const Shapes& s, const std::vector<float>& cov, const uint8_t* t, int w, int cw, int ch) {
    const int np = (int)s.paint.size();
    std::vector<float> b((size_t)cw * ch * 3);
    std::vector<uint8_t> known((size_t)cw * ch), next;
    auto other = [&](int x, int y) {
        float o = 0;
        for (int k = 0; k < np; ++k) o += s.paint[k].pic ? 0 : cov[((size_t)y * cw + x) * (np + 1) + k + 1];
        return o > 0.02f;
    };
    for (int y = 0; y < ch; ++y)
        for (int x = 0; x < cw; ++x) {
            const uint8_t* q = &t[((size_t)y * w + x) * 4];
            bool ok = q[3] != 0;
            for (int j = std::max(0, y - 1); j <= std::min(ch - 1, y + 1); ++j)
                for (int i = std::max(0, x - 1); i <= std::min(cw - 1, x + 1); ++i) ok = ok && !other(i, j);
            known[(size_t)y * cw + x] = ok;
            for (int e = 0; ok && e < 3; ++e) b[((size_t)y * cw + x) * 3 + e] = q[e];
        }
    for (int y = 0; y < ch; ++y)
        for (int x = 0, last = -1; x < cw; ++x) {
            float* r = &b[(size_t)y * cw * 3];
            if (!known[(size_t)y * cw + x]) continue;
            for (int i = last + 1; last >= 0 && x - last <= 16 && i < x; ++i) {
                for (int e = 0; e < 3; ++e) r[i * 3 + e] = r[last * 3 + e] + (r[x * 3 + e] - r[last * 3 + e]) * (i - last) / (x - last);
                known[(size_t)y * cw + i] = 1;
            }
            last = x;
        }
    for (bool more = true; more;) {
        more = false;
        next = known;
        for (int y = 0; y < ch; ++y)
            for (int x = 0; x < cw; ++x) {
                if (known[(size_t)y * cw + x]) continue;
                float sum[3] = {}, n = 0;
                for (int j = std::max(0, y - 1); j <= std::min(ch - 1, y + 1); ++j)
                    for (int i = std::max(0, x - 1); i <= std::min(cw - 1, x + 1); ++i)
                        if (known[(size_t)j * cw + i]) {
                            n += 1;
                            for (int e = 0; e < 3; ++e) sum[e] += b[((size_t)j * cw + i) * 3 + e];
                        }
                if (!n) continue;
                for (int e = 0; e < 3; ++e) b[((size_t)y * cw + x) * 3 + e] = sum[e] / n;
                next[(size_t)y * cw + x] = 1, more = true;
            }
        known = next;
    }
    Degrain(b, cw, ch);
    return b;
}

// Catmull-Rom at x, y (texels)
static void Smooth(const float* b, int cw, int ch, float x, float y, float* o) {
    const float fx = floorf(x - 0.5f), fy = floorf(y - 0.5f), tx = x - 0.5f - fx, ty = y - 0.5f - fy;
    auto weights = [](float t, float* w) {
        w[0] = t * (-0.5f + t * (1 - 0.5f * t)), w[1] = 1 + t * t * (-2.5f + 1.5f * t);
        w[2] = t * (0.5f + t * (2 - 1.5f * t)), w[3] = t * t * (-0.5f + 0.5f * t);
    };
    float wx[4], wy[4];
    weights(tx, wx), weights(ty, wy);
    o[0] = o[1] = o[2] = 0;
    for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 4; ++i) {
            const float* q = &b[((size_t)std::min(ch - 1, std::max(0, (int)fy + j - 1)) * cw + std::min(cw - 1, std::max(0, (int)fx + i - 1))) * 3];
            for (int e = 0; e < 3; ++e) o[e] += wx[i] * wy[j] * q[e];
        }
    for (int e = 0; e < 3; ++e) o[e] = std::min(255.0f, std::max(0.0f, o[e]));
}

// Redraws src (p.w x p.h texels of 4 bytes, alpha last, premultiplied, rows not padded) at scale sc into px (W x H,
// tr::Scaled). *err: the mean difference per channel (0..255) between src and the drawing at 1x.
static bool Draw(const Pic& p, const uint8_t* src, float sc, std::vector<uint8_t>& px, float* err) {
    const Shapes s = Parse(p.shapes);
    const int cw = p.w / p.nx, ch = p.h / p.ny, np = (int)s.paint.size();
    if (!s.ok || np > 60) return false;
    // each paint's share of each texel of a cell, then per cell the colours: 1 unknown per paint, 3 with a gradient
    const int F = 8;
    std::vector<float> cov((size_t)cw * ch * (np + 1));
    std::vector<uint8_t> top(cw * F);
    for (int y = 0; y < ch * F; ++y) {
        Top(s, (y + 0.5f) / F, 0, (float)F, top);
        for (int x = 0; x < cw * F; ++x) cov[((size_t)(y / F) * cw + x / F) * (np + 1) + top[x]] += 1.0f / (F * F);
    }
    std::vector<int> col(np + 1);
    int nu = 0;
    for (int k = 0; k < np; ++k) col[k] = nu, nu += s.paint[k].grad ? 3 : 1;
    std::vector<float> colour((size_t)p.nx * p.ny * nu * 4);
    bool pics = false;
    for (auto& q : s.paint) pics |= q.pic;
    std::vector<std::vector<float>> back(p.nx * p.ny);
    double diff = 0;
    std::vector<double> row(nu), A((size_t)nu * (nu + 3));
    auto terms = [&](int x, int y, const float* c) {  // one texel's equation (x, y relative to the cell, small numbers)
        for (int k = 0; k < np; ++k) {
            row[col[k]] = s.paint[k].pic || s.paint[k].bright ? 0 : c[k + 1];
            if (s.paint[k].grad) row[col[k] + 1] = c[k + 1] * ((x + 0.5) / cw - 0.5), row[col[k] + 2] = c[k + 1] * ((y + 0.5) / ch - 0.5);
        }
    };
    auto shown = [&](int cell, int x, int y, int e) {  // what ^ and ! paints add to a texel
        float v = 0;
        for (int k = 0; k < np; ++k) {
            const float c = cov[((size_t)y * cw + x) * (np + 1) + k + 1];
            if (s.paint[k].bright) v += c * colour[((size_t)cell * nu + col[k]) * 4 + e];
            if (s.paint[k].pic) v += c * (e == 3 ? 255 : back[cell][((size_t)y * cw + x) * 3 + e]);
        }
        return v;
    };
    for (int cell = 0; cell < p.nx * p.ny; ++cell) {
        const int ox = cell % p.nx * cw, oy = cell / p.nx * ch;
        if (pics) back[cell] = Backdrop(s, cov, &src[((size_t)oy * p.w + ox) * 4], p.w, cw, ch);
        // each paint is opaque or absent (the colour key; a disabled button has no shadow), as most of its texels are
        std::vector<double> vote(np);
        for (int y = 0; y < ch; ++y)
            for (int x = 0; x < cw; ++x)
                for (int k = 0; k < np; ++k) {
                    const float c = cov[((size_t)y * cw + x) * (np + 1) + k + 1];
                    vote[k] += c * c * c * c * (src[((size_t)(oy + y) * p.w + ox + x) * 4 + 3] - 127.5);
                }
        float* cl = &colour[(size_t)cell * nu * 4];
        for (int k = 0; k < np; ++k) {  // ! paints: the mean of the brightest quarter of the texels they mostly cover
            if (!s.paint[k].bright || vote[k] <= 0) continue;
            std::vector<std::pair<int, const uint8_t*>> l;
            for (int y = 0; y < ch; ++y)
                for (int x = 0; x < cw; ++x) {
                    const uint8_t* t = &src[((size_t)(oy + y) * p.w + ox + x) * 4];
                    if (t[3] && cov[((size_t)y * cw + x) * (np + 1) + k + 1] > 0.5f) l.push_back({t[0] + t[1] + t[2], t});
                }
            std::sort(l.begin(), l.end(), [](auto& a, auto& b) { return a.first > b.first; });
            l.resize((l.size() + 3) / 4);
            for (int e = 0; e < 4; ++e) {
                for (auto& q : l) cl[col[k] * 4 + e] += (float)q.second[e];
                if (!l.empty()) cl[col[k] * 4 + e] /= l.size();
            }
        }
        for (int pass = 0; pass < 4; ++pass) {
            std::fill(A.begin(), A.end(), 0.0);
            for (int y = 0; y < ch; ++y)
                for (int x = 0; x < cw; ++x) {
                    const float* c = &cov[((size_t)y * cw + x) * (np + 1)];
                    const uint8_t* t = &src[((size_t)(oy + y) * p.w + ox + x) * 4];
                    if (!t[3]) continue;
                    const float m = *std::max_element(c, c + np + 1), in = m * m * m * m * m * m * m * m;  // texels inside one shape count most
                    terms(x, y, c);
                    float rhs[3];
                    for (int e = 0; e < 3; ++e) rhs[e] = t[e] - shown(cell, x, y, e);
                    float off = 0;  // from the last pass's colours: texels the shapes do not explain count little
                    for (int e = 0; pass && e < 3; ++e) {
                        float v = rhs[e];
                        for (int i = 0; i < nu; ++i) v -= (float)row[i] * cl[i * 4 + e];
                        off += v * v;
                    }
                    const float wt = in / (1 + off / 400);
                    for (int i = 0; i < nu; ++i) {
                        if (!row[i]) continue;
                        for (int j = 0; j < nu; ++j) A[(size_t)i * (nu + 3) + j] += wt * row[i] * row[j];
                        for (int e = 0; e < 3; ++e) A[(size_t)i * (nu + 3) + nu + e] += wt * row[i] * rhs[e];
                    }
                }
            for (int i = 0; i < nu; ++i) A[(size_t)i * (nu + 3) + i] += 1e-3;  // a paint that nothing shows: 0
            for (int i = 0; i < nu; ++i) {  // Gauss-Jordan (symmetric, positive definite: no pivoting)
                double* r = &A[(size_t)i * (nu + 3)];
                for (int j = nu + 2; j >= i; --j) r[j] /= r[i];
                for (int q = 0; q < nu; ++q) {
                    double* o = &A[(size_t)q * (nu + 3)];
                    const double f = o[i];
                    if (q == i || f == 0) continue;
                    for (int j = i; j < nu + 3; ++j) o[j] -= f * r[j];
                }
            }
            for (int k = 0; k < np; ++k)
                for (int u = 0; !s.paint[k].bright && u < (s.paint[k].grad ? 3 : 1); ++u)
                    for (int e = 0; e < 4; ++e)
                        cl[(col[k] + u) * 4 + e] = vote[k] <= 0 ? 0.0f : e == 3 ? (u ? 0.0f : 255.0f) : (float)A[(size_t)(col[k] + u) * (nu + 3) + nu + e];
        }
        for (int y = 0; y < ch; ++y)
            for (int x = 0; x < cw; ++x) {
                terms(x, y, &cov[((size_t)y * cw + x) * (np + 1)]);
                for (int e = 0; e < 4; ++e) {
                    double v = shown(cell, x, y, e);
                    for (int i = 0; i < nu; ++i) v += row[i] * cl[i * 4 + e];
                    diff += fabs(v - src[((size_t)(oy + y) * p.w + ox + x) * 4 + e]);
                }
            }
    }
    if (err) *err = (float)(diff / ((double)p.w * p.h * 4));
    // the drawing: F x F samples per output texel
    const uint32_t W = tr::Scaled(p.w, sc), H = tr::Scaled(p.h, sc);
    px.assign((size_t)W * H * 4, 0);
    std::vector<float> acc((size_t)W * 4);
    std::vector<uint8_t> cellTop;
    std::vector<float> soft(pics ? (size_t)W * 3 : 0);  // this row of what ^ paints show
    for (uint32_t Y = 0; Y < H; ++Y) {
        std::fill(acc.begin(), acc.end(), 0.0f);
        for (uint32_t X = 0; pics && X < W; ++X) {
            const float x = (X + 0.5f) / sc, y = (Y + 0.5f) / sc;
            const int cx = std::min((int)(x / cw), p.nx - 1), cy = std::min((int)(y / ch), p.ny - 1);
            Smooth(back[cy * p.nx + cx].data(), cw, ch, x - cx * cw, y - cy * ch, &soft[(size_t)X * 3]);
        }
        for (int f = 0; f < F; ++f) {
            const float y = (Y + (f + 0.5f) / F) / sc;
            const int cy = std::min((int)(y / ch), p.ny - 1);
            float was = 0;
            for (int cx = 0; cx < p.nx; ++cx) {
                const int a = (int)ceilf(cx * cw * sc * F - 0.5f), b = std::min((int)W * F, (int)ceilf((cx + 1) * cw * sc * F - 0.5f));
                if (b <= a) continue;
                const float x0 = a / (sc * F) - cx * cw;
                if (!cx || (int)cellTop.size() != b - a || x0 != was) {  // else as in the cell before (whole scales)
                    cellTop.resize(b - a);
                    Top(s, y - cy * ch, x0, sc * F, cellTop);
                    was = x0;
                }
                const float* cl = &colour[(size_t)(cy * p.nx + cx) * nu * 4];
                const float gy = (y - cy * ch) / ch - 0.5f;
                for (int i = a; i < b; ++i) {
                    const int k = cellTop[i - a] - 1;
                    // a pixel's F samples are mostly alike: one step then
                    const bool all = i % F == 0 && i + F <= b && !memcmp(&cellTop[i - a], &cellTop[i - a + 1], F - 1) && (k < 0 || !s.paint[k].grad);
                    const int n = all ? F : 1, at = i / F;
                    if (all) i += F - 1;
                    if (k < 0) continue;
                    const float* c = &cl[col[k] * 4];
                    float* o = &acc[(size_t)at * 4];
                    if (s.paint[k].pic) {
                        for (int e = 0; e < 3; ++e) o[e] += n * soft[(size_t)at * 3 + e];
                        o[3] += n * 255.0f;
                    } else if (s.paint[k].grad) {
                        const float gx = ((i + 0.5f) / (sc * F) - cx * cw) / cw - 0.5f;
                        for (int e = 0; e < 4; ++e) o[e] += std::min(255.0f, std::max(0.0f, c[e] + gx * c[4 + e] + gy * c[8 + e]));
                    } else {
                        for (int e = 0; e < 4; ++e) o[e] += n * std::min(255.0f, std::max(0.0f, c[e]));
                    }
                }
            }
        }
        for (uint32_t i = 0; i < W * 4; ++i) px[(size_t)Y * W * 4 + i] = (uint8_t)lroundf(acc[i] / (F * F));
    }
    return true;
}

// The archive's files for the pictures of kPics, checked by hash (texels empty: not the file the shapes were made for)
static const std::vector<std::vector<uint32_t>>& Originals(const std::wstring& farPath) {
    static std::vector<std::vector<uint32_t>> all;
    if (all.empty()) {
        all.resize(sizeof kPics / sizeof kPics[0]);
        std::string err;
        tr::ReadFar(farPath, [&](const std::string& name) {
            for (auto& p : kPics)
                if (!_stricmp(p.name, name.c_str())) return true;
            return false;
        }, [&](const std::string& name, std::vector<uint8_t>&& raw) {
            for (size_t i = 0; i < all.size(); ++i) {
                uint32_t w, h;
                if (!_stricmp(kPics[i].name, name.c_str()) && Fnv(raw) == kPics[i].hash &&
                    (!ReadBmp(raw, w, h, all[i]) || w != kPics[i].w || h != kPics[i].h))
                    all[i].clear();
            }
        }, err);
    }
    return all;
}

static bool HasSize(uint32_t w, uint32_t h) {
    for (auto& p : kPics)
        if (p.w == w && p.h == h) return true;
    return false;
}

// which picture an upload shows (src: texels of 4 bytes, alpha last; bgr: blue first): the archive's colours (within 8:
// the game may round them), fully opaque, and nothing where the file has its colour key (magenta). nullptr = none;
// note then says how near the best one of that size came
static const Pic* Find(const std::wstring& farPath, const uint8_t* src, uint32_t w, uint32_t h, bool bgr, std::string& note) {
    const auto& all = Originals(farPath);
    size_t best = SIZE_MAX;
    for (size_t i = 0; i < all.size(); ++i) {
        if (kPics[i].w != w || kPics[i].h != h || all[i].empty()) continue;
        size_t bad = 0, first = 0;
        for (size_t t = 0; t < all[i].size(); ++t) {
            const uint32_t c = all[i][t];
            const uint8_t* q = &src[t * 4];
            const int r = q[bgr ? 2 : 0], g = q[1], b = q[bgr ? 0 : 2];
            const bool same = c == 0xff00ff ? !(q[0] | q[1] | q[2] | q[3])
                                            : q[3] == 255 && abs(r - (int)(c >> 16)) <= 8 && abs(g - (int)(c >> 8 & 255)) <= 8 && abs(b - (int)(c & 255)) <= 8;
            if (!same && !bad++) first = t;
        }
        if (!bad) return &kPics[i];
        if (bad < best) {
            best = bad;
            char b[200];
            const uint8_t* q = &src[first * 4];
            snprintf(b, sizeof b, "nearest %s: %u texels differ, the first at %u,%u: file %06X, upload %02X %02X %02X %02X", kPics[i].name,
                     (unsigned)bad, (unsigned)(first % w), (unsigned)(first / w), all[i][first], q[0], q[1], q[2], q[3]);
            note = b;
        }
    }
    if (best == SIZE_MAX) note = "UIGraphics.far has none of the known pictures of this size";
    return nullptr;
}

}  // namespace pr
