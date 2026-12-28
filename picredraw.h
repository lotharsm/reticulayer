// picredraw.h: redraws the game's small UI pictures and its speech bubbles from shapes at a larger scale (ui_redraw=).
//
// uipictures.txt (packed into the DLL, Pics) lists the pictures: their name in UIGraphics\UIGraphics.far (the bubbles:
// Sprites.iff\<sprite>-<size>, from GameData\Sprites.iff; those of the message boxes: <object file>.iff\<number>.bmp,
// from the archives of kObjectFars), their grid of cells (button states: the same shapes in other colours) and their
// shapes, in texels of one cell. No colour is stored: Draw() finds each shape's colour from the picture itself (least squares: the shapes,
// painted and averaged per texel, must give the picture; texels far from that count little), so every state gets its
// own. A picture is redrawn only if its file in the archive is the one the shapes were made for and the upload shows
// that file (Find); anything else is left alone.
//
// The top of uipictures.txt explains how the shapes are written. In the code below a ';' stands for the end of a line,
// and paths have m, l, c and letters up to a space for M, L, C with their points (Parser::Letters): packpics.ps1 packs
// them at build time.
#pragma once
#include "textredraw.h"
#include <map>
#include <share.h>

namespace pr {

struct Pic {
    const char* name;  // in UIGraphics.far, or Sprites.iff\<sprite>-<size>, or <object file>.iff\<number>.bmp
    uint16_t w, h;
    uint8_t nx, ny;     // cells
    uint64_t hash;      // FNV-1a of the file (the bubbles: of the sprite)
    const char* shapes;
};

// a raw deflate stream (RFC 1951), as the build writes it; empty = damaged
static std::string Inflate(const uint8_t* p, size_t n) {
    static const int kLen[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const int kDist[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097,
                                  6145, 8193, 12289, 16385, 24577};
    static const int kOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    std::string out;
    size_t at = 0;  // in bits
    bool ok = true;
    auto bits = [&](int k) {
        int v = 0;
        for (int i = 0; i < k; ++i, ++at) {
            if (at >= n * 8) return ok = false, 0;
            v |= (p[at >> 3] >> (at & 7) & 1) << i;
        }
        return v;
    };
    struct Code {
        int count[16] = {}, sym[288] = {};  // the codes per length; the symbols in code order
        Code(const uint8_t* len, int m) {
            int k = 0;
            for (int l = 1; l < 16; ++l)
                for (int i = 0; i < m; ++i)
                    if (len[i] == l) ++count[l], sym[k++] = i;
        }
    };
    auto next = [&](const Code& c) {
        for (int l = 1, code = 0, first = 0, k = 0; l < 16 && ok; ++l) {
            code = code << 1 | bits(1), first <<= 1;
            if (code - first < c.count[l]) return c.sym[k + code - first];
            k += c.count[l], first += c.count[l];
        }
        return ok = false, 0;
    };
    for (bool last = false; !last && ok;) {
        last = bits(1) != 0;
        const int type = bits(2);
        if (type == 0) {  // stored
            at = (at + 7) & ~(size_t)7;
            const int m = bits(16), inv = bits(16);
            if (!ok || (m ^ inv) != 0xffff || at / 8 + m > n) return "";
            out.append((const char*)p + at / 8, m);
            at += (size_t)m * 8;
            continue;
        }
        uint8_t len[320] = {};
        int nl = 288, nd = 30;
        if (type == 1) {
            for (int i = 0; i < 318; ++i) len[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : i < 288 ? 8 : 5;
        } else if (type == 2) {
            nl = bits(5) + 257, nd = bits(5) + 1;
            const int nc = bits(4) + 4;
            uint8_t cl[19] = {};
            for (int i = 0; i < nc; ++i) cl[kOrder[i]] = (uint8_t)bits(3);
            const Code c(cl, 19);
            if (nl > 286 || nd > 30) return "";
            for (int i = 0; i < nl + nd && ok;) {
                const int s = next(c);
                if (s < 16) {
                    len[i++] = (uint8_t)s;
                    continue;
                }
                const int v = s == 16 && i ? len[i - 1] : 0, r = s == 16 ? 3 + bits(2) : s == 17 ? 3 + bits(3) : 11 + bits(7);
                if (i + r > nl + nd) return "";
                memset(len + i, v, r), i += r;
            }
        } else {
            return "";
        }
        const Code lit(len, nl), dist(len + nl, nd);
        while (ok) {
            int s = next(lit);
            if (!ok || s == 256) break;
            if (s < 256) {
                out += (char)s;
                continue;
            }
            if ((s -= 257) > 28) return "";
            int m = kLen[s] + bits(s < 8 || s == 28 ? 0 : s / 4 - 1);
            const int d = next(dist);
            const size_t back = kDist[d] + (size_t)bits(d < 4 ? 0 : d / 2 - 1);
            if (!ok || back > out.size()) return "";
            for (; m; --m) out += out[out.size() - back];
        }
    }
    return ok ? out : "";
}

// the pictures of uipictures.txt; none if this DLL does not carry it whole
static const std::vector<Pic>& Pics() {
    static std::string t;
    static const std::vector<Pic> pics = [] {
        std::vector<Pic> v;
        const auto res = tr::Resource(L"UI_PICTURES");
        t = Inflate((const uint8_t*)res.first, res.second);
        for (size_t at = 0, end; at < t.size(); at = end + 1) {
            end = std::min(t.find('\n', at), t.size() - 1);
            if (!t.compare(at, 2, "//")) continue;
            t[end] = 0;
            Pic p{};
            int name = 0;
            if (sscanf_s(&t[at], "%hu %hu %hhu %hhu %llx %n", &p.w, &p.h, &p.nx, &p.ny, &p.hash, &name) != 5) return std::vector<Pic>();
            p.name = &t[at + name], p.shapes = &t[std::min(end + 2, t.size() - 1)];  // (past the space)
            while ((end = std::min(t.find('\n', end + 1), t.size() - 1)) + 1 < t.size() && t[end + 1] == ' ') t[end] = ';';
            t[end] = 0;
            v.push_back(p);
        }
        return v;
    }();
    return pics;
}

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
    px.assign((size_t)w * h, bpp == 8 ? pal(0) : 0);  // (some RLE rows end early: the game shows colour 0 there)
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

// The setup screens show the game's logo ten times as large as the neighborhood's bar does, one per language: its white
// letters, each ringed in red, are read from there (T in a path)
struct Logo {
    const char* name;  // in UIGraphics.far
    uint64_t hash;     // FNV-1a of the file
};
static const Logo kLogos[] = {
    {"Other\\setup.bmp", 0x3D534ADFFC97F827},
    {"Other\\Setupde.bmp", 0x249061A4E55A3CB2},
    {"Other\\Setupfr.BMP", 0xAADB77D18309B906},
    {"Other\\Setupsp.bmp", 0xDA98D58A66737B5D},
};
static std::vector<std::vector<Pt>> g_letters[sizeof kLogos / sizeof kLogos[0]];  // their outlines, set by Originals

// the outlines of a logo's letters: its areas without red that are mostly white
static std::vector<std::vector<Pt>> Letters(const std::vector<uint32_t>& px, int w, int h) {
    const float edge = 145;  // halfway between the white and the red
    std::vector<float> f(px.size());
    for (int i = 0; i < w * h; ++i) {
        const int x = i % w, y = i / w, r = px[i] >> 16, o = std::max(px[i] >> 8 & 255, px[i] & 255);
        f[i] = x && y && x < w - 1 && y < h - 1 ? 255.0f - std::max(0, r - o) : 0;
    }
    std::vector<uint8_t> seen(px.size());
    std::vector<int> area;
    for (int i = 0; i < w * h; ++i) {
        if (seen[i] || f[i] < edge) continue;
        area.assign(1, i), seen[i] = 1;
        size_t white = 0;
        for (size_t a = 0; a < area.size(); ++a) {
            const uint32_t c = px[area[a]];
            white += std::min(c >> 8 & 255, c & 255) >= 240;
            for (int n : {area[a] - 1, area[a] + 1, area[a] - w, area[a] + w})  // (the picture's border is below edge)
                if (!seen[n] && f[n] >= edge) seen[n] = 1, area.push_back(n);
        }
        if (area.size() < 20 || white * 3 < area.size())
            for (int a : area) f[a] = 0;
    }
    // marching squares: per cell of 4 texels, from each side where the outline comes in (seen clockwise: low, then
    // high) to the one where it leaves; there the neighbor goes on. Sides: 2 * texel, + 1 = the one downwards
    std::map<int, int> next;
    for (int y = 0; y + 1 < h; ++y)
        for (int x = 0; x + 1 < w; ++x) {
            const int i = y * w + x, side[4] = {2 * i, 2 * (i + 1) + 1, 2 * (i + w), 2 * i + 1};
            const bool in[4] = {f[i] >= edge, f[i + 1] >= edge, f[i + w + 1] >= edge, f[i + w] >= edge};
            for (int k = 0; k < 4; ++k) {
                if (in[k] || !in[(k + 1) % 4]) continue;
                int o = (k + 1) % 4;
                while (in[(o + 1) % 4]) o = (o + 1) % 4;
                next[side[k]] = side[o];
            }
        }
    std::vector<std::vector<Pt>> out;
    while (!next.empty()) {
        out.emplace_back();
        for (auto at = next.begin(); at != next.end();) {
            const int a = at->first / 2, down = at->first & 1, b = down ? a + w : a + 1, to = at->second;
            const float t = (edge - f[a]) / (f[b] - f[a]);
            out.back().push_back(Pt{a % w + 0.5f + (down ? 0 : t), a / w + 0.5f + (down ? t : 0)});
            next.erase(at);
            at = next.find(to);
        }
    }
    return out;
}
struct Term {
    char op, name;  // op: '|', '&', '/'; the first is '|'
    float dx, dy;
};
struct Edge {
    Pt a, b;
    int group;  // which | group of its path
};
struct Shapes {
    std::map<char, std::vector<std::vector<Pt>>> paths;
    std::map<char, std::map<int, std::vector<Edge>>> rows;  // per path, per whole y: the edges that reach it
    std::map<char, std::vector<Term>> exprs;
    struct Paint { std::vector<Term> e; bool grad, pic, own, bright; };  // ~ ^ * ! (^*: pic and own)
    std::vector<Paint> paint;
    bool edge = false, ink = false, over = false, ok = true;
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
    // a packed number: one to four letters, $ to ~ without : ; ? and backslash
    int Letters() {
        auto digit = [&]() {
            const int c = *p;
            if (c) ++p;
            return c - '$' - (c > ':') - (c > ';') - (c > '?') - (c > '\\');
        };
        const int one = 66, base = 87;  // the first letter: a value below one, else how the next go on
        int z = digit();
        if (z == base - 1) {
            z = 0;
            for (int i = 0; i < 3; ++i) z = z * base + digit();
            z += one + (base - 1 - one) * base;
        } else if (z >= one) {
            z = one + (z - one) * base;
            z += digit();
        }
        return z & 1 ? -(z + 1) / 2 : z / 2;
    }
};

static bool ParsePath(Parser& in, std::vector<std::vector<Pt>>& out) {
    auto arc = [&](std::vector<Pt>& v, float cx, float cy, float rx, float ry, int from, int n) {
        for (int i = from; i <= from + n; ++i) v.push_back(Pt{cx + rx * cosf(i * 3.14159265f / 48), cy + ry * sinf(i * 3.14159265f / 48)});
    };
    char cmd = 0;
    // packed (m, l, c): in 1/100 texel, a point is the step from the point before it, in curves the change of that step
    bool packed = false;
    int at[2] = {}, step[2] = {}, axis = 0;
    auto num = [&]() {
        if (!packed) return in.Num();
        const int v = in.Letters(), i = axis;
        axis ^= 1;
        step[i] = cmd == 'C' ? step[i] + v : v;
        return (at[i] += step[i]) / 100.0f;
    };
    for (;;) {
        packed = packed && *in.p && *in.p != ' ' && *in.p != ';';
        if (!packed) in.Skip();
        if (!*in.p || *in.p == ';') break;
        if (!packed && !in.More()) {
            cmd = *in.p++;
            if (cmd == '|') out.emplace_back();  // (Row ends a group of subpaths at an empty one)
            if (cmd == 'Z' || cmd == '|') continue;
            packed = cmd == 'm' || cmd == 'l' || cmd == 'c';
            if (packed) cmd += 'A' - 'a', step[0] = step[1] = 0;
        }
        if (!packed && !in.More()) return false;
        const float a = num(), b = num();
        if (cmd == 'M') {
            out.push_back({Pt{a, b}});
            cmd = 'L';
        } else if (cmd == 'L' && !out.empty()) {
            out.back().push_back(Pt{a, b});
        } else if (cmd == 'C' && !out.empty()) {
            const float c = num(), d = num(), e = num(), f = num();
            const Pt s = out.back().back();
            // as many straight pieces as keep the corners between them invisible (within 0.01 texels of the curve)
            const float bend = std::max(hypotf(s.x - 2 * a + c, s.y - 2 * b + d), hypotf(a - 2 * c + e, b - 2 * d + f));
            const int n = std::min(96, std::max(16, (int)ceilf(sqrtf(75 * bend))));
            for (int i = 1; i <= n; ++i) {
                const float t = (float)i / n, u = 1 - t;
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
        } else if (cmd == 'T') {
            const float x0 = b, y0 = in.Num(), x1 = in.Num(), y1 = in.Num(), X0 = in.Num(), Y0 = in.Num(), X1 = in.Num(), Y1 = in.Num();
            if (a < 0 || a >= sizeof kLogos / sizeof kLogos[0]) return false;
            const size_t from = out.size();
            Pt lo{1e9f, 1e9f}, hi{-1e9f, -1e9f};  // of all chosen letters
            for (auto& l : g_letters[(int)a]) {
                Pt p{1e9f, 1e9f}, q{-1e9f, -1e9f};
                for (auto& v : l) p.x = std::min(p.x, v.x), p.y = std::min(p.y, v.y), q.x = std::max(q.x, v.x), q.y = std::max(q.y, v.y);
                const float mx = (p.x + q.x) / 2, my = (p.y + q.y) / 2;
                if (mx < x0 || mx > x1 || my < y0 || my > y1) continue;
                out.push_back(l);
                lo.x = std::min(lo.x, p.x), lo.y = std::min(lo.y, p.y), hi.x = std::max(hi.x, q.x), hi.y = std::max(hi.y, q.y);
            }
            if (out.size() == from) return false;
            for (size_t i = from; i < out.size(); ++i)
                for (auto& v : out[i]) v = Pt{X0 + (v.x - lo.x) * (X1 - X0) / (hi.x - lo.x), Y0 + (v.y - lo.y) * (Y1 - Y0) / (hi.y - lo.y)};
        } else {
            return false;
        }
    }
    return !out.empty();
}

// the sprite that = or @ names: its place in Pics() (SIZE_MAX: none)
static size_t Named(const char* text) {
    const size_t n = strcspn(text + 1, " ");
    for (size_t i = 0; i < Pics().size(); ++i)
        if (!strncmp(Pics()[i].name, "Sprites.iff\\", 12) && !strncmp(Pics()[i].name + 12, text + 1, n) && !Pics()[i].name[12 + n]) return i;
    return SIZE_MAX;
}

static Shapes Parse(const char* text) {
    Shapes s;
    if (*text == '=' && Named(text) != SIZE_MAX) return Parse(Pics()[Named(text)].shapes);
    Parser in{text};
    if (*text == '%') s.ink = true, ++in.p;
    if (*text == '+') s.over = true, ++in.p;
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
            int group = 0;
            auto& rows = s.rows[at[0]];
            for (auto& poly : s.paths[at[0]]) {
                group += poly.empty();
                for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++)
                    if (poly[i].y != poly[j].y)
                        for (int y = (int)floorf(std::min(poly[i].y, poly[j].y)); y <= (int)floorf(std::max(poly[i].y, poly[j].y)); ++y)
                            rows[y].push_back(Edge{poly[i], poly[j], group});
            }
        } else if (at[0] && at[1] == '=') {
            in.p += 2;
            auto e = expr();
            s.exprs[at[0]] = e;
        } else if (*at == '#') {
            s.edge = true, ++in.p;
        } else if (*at) {
            const bool grad = *at == '~', pic = *at == '^', own = at[pic] == '*', bright = *at == '!';
            in.p += (grad || pic || own || bright) + (pic && own);
            s.paint.push_back(Shapes::Paint{expr(), grad, pic, own, bright});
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
            const float yy = y - oy;
            const int n = (int)one.size();
            auto fill = [&]() {  // what the subpaths since the last | cross here
                std::sort(xs.begin(), xs.end());
                for (size_t i = 0; i + 1 < xs.size(); i += 2) {
                    const int a = std::max(0, (int)ceilf((xs[i] - x0) * rate - 0.5f)), b = std::min(n, (int)ceilf((xs[i + 1] - x0) * rate - 0.5f));
                    if (b <= a) continue;
                    if (!some) std::fill(one.begin(), one.end(), (uint8_t)0);
                    memset(&one[a], 1, b - a), some = true;
                }
                xs.clear();
            };
            const auto& rows = s.rows.at(t.name);
            const auto row = rows.find((int)floorf(yy));
            int group = 0;
            if (row != rows.end())
                for (const Edge& g : row->second) {
                    if (g.group != group) fill(), group = g.group;
                    if ((g.a.y > yy) != (g.b.y > yy)) xs.push_back(g.a.x + (yy - g.a.y) * (g.b.x - g.a.x) / (g.b.y - g.a.y) + ox);
                }
            fill();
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

// gives each texel of b that is not known the mean of its neighbors that are, ring by ring
static void Spread(std::vector<float>& b, std::vector<uint8_t>& known, int cw, int ch) {
    std::vector<uint8_t> next;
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
}

// The part of a cell (cw x ch texels at t, rows of w) that ^ paints show: its texels where no other paint is near (cov:
// the shares, see Draw), carried on over short gaps in a row (the bars' stripes), then in a column (a tile's edge),
// then spread into the rest, without its dithering. 3 floats per texel. only: the ^* paint whose texels count (-1: ^)
static std::vector<float> Backdrop(const Shapes& s, const std::vector<float>& cov, const uint8_t* t, int w, int cw, int ch,
                                   int only) {
    const int np = (int)s.paint.size();
    std::vector<float> b((size_t)cw * ch * 3);
    std::vector<uint8_t> known((size_t)cw * ch);
    auto other = [&](int x, int y) {
        float o = 0;
        for (int k = 0; k < np; ++k) o += s.paint[k].pic ? 0 : cov[((size_t)y * cw + x) * (np + 1) + k + 1];
        return o > 0.02f;
    };
    auto mostly = [&](int x, int y) {  // whether other paints than only cover most of it
        if (x < 0 || y < 0 || x >= cw || y >= ch) return false;
        const float* c = &cov[((size_t)y * cw + x) * (np + 1)];
        return 1 - c[0] - c[only + 1] > 0.6f;
    };
    for (int y = 0; y < ch; ++y)
        for (int x = 0; x < cw; ++x) {
            const uint8_t* q = &t[((size_t)y * w + x) * 4];
            bool ok = q[3] != 0;
            if (only >= 0)
                ok = ok && cov[((size_t)y * cw + x) * (np + 1) + only + 1] > 0.97f && !mostly(x - 1, y) &&
                     !mostly(x + 1, y) && !mostly(x, y - 1) && !mostly(x, y + 1);
            for (int j = std::max(0, y - 1); only < 0 && j <= std::min(ch - 1, y + 1); ++j)
                for (int i = std::max(0, x - 1); i <= std::min(cw - 1, x + 1); ++i) ok = ok && !other(i, j);
            known[(size_t)y * cw + x] = ok;
            for (int e = 0; ok && e < 3; ++e) b[((size_t)y * cw + x) * 3 + e] = q[e];
        }
    auto bridge = [&](size_t from, size_t step, int n) {
        for (int x = 0, last = -1; x < n; ++x) {
            if (!known[from + x * step]) continue;
            const float *p = &b[(from + std::max(last, 0) * step) * 3], *q = &b[(from + x * step) * 3];
            for (int i = last + 1; last >= 0 && x - last <= 16 && i < x; ++i) {
                for (int e = 0; e < 3; ++e) b[(from + i * step) * 3 + e] = p[e] + (q[e] - p[e]) * (i - last) / (x - last);
                known[from + i * step] = 1;
            }
            last = x;
        }
    };
    for (int y = 0; y < ch; ++y) bridge((size_t)y * cw, 1, cw);
    for (int x = 0; x < cw; ++x) bridge(x, cw, ch);
    Spread(b, known, cw, ch);
    Degrain(b, cw, ch);
    return b;
}

// The same for a * paint (number k): the texels it covers with their neighbors, spread into the rest
static std::vector<float> Own(const std::vector<float>& cov, int np, int k, const uint8_t* t, int w, int cw, int ch) {
    std::vector<float> b((size_t)cw * ch * 3);
    std::vector<uint8_t> known((size_t)cw * ch);
    auto share = [&](int x, int y) { return x < 0 || y < 0 || x >= cw || y >= ch ? 0 : cov[((size_t)y * cw + x) * (np + 1) + k + 1]; };
    for (int y = 0; y < ch; ++y)
        for (int x = 0; x < cw; ++x) {
            const uint8_t* q = &t[((size_t)y * w + x) * 4];
            if (!q[3] || share(x, y) < 0.97f || std::min({share(x - 1, y), share(x + 1, y), share(x, y - 1), share(x, y + 1)}) < 0.8f) continue;
            known[(size_t)y * cw + x] = 1;
            for (int e = 0; e < 3; ++e) b[((size_t)y * cw + x) * 3 + e] = q[e];
        }
    const auto own = known;
    auto edge = [&](int x, int y) { const uint8_t* q = &own[(size_t)y * cw + x]; return !(q[0] && q[-1] && q[1] && q[-cw] && q[cw]); };
    Spread(b, known, cw, ch);
    for (int n = 0; n < 2; ++n) {  // evens out the steps of a slanted edge, which would show as dots along it
        const auto from = b;
        for (int y = 1; y + 1 < ch; ++y)
            for (int x = 1; x + 1 < cw; ++x)
                for (int e = 0; edge(x, y) && e < 3; ++e) {
                    float sum = 0;
                    for (int j = -1; j <= 1; ++j)
                        for (int i = -1; i <= 1; ++i) sum += from[((size_t)(y + j) * cw + x + i) * 3 + e];
                    b[((size_t)y * cw + x) * 3 + e] = sum / 9;
                }
    }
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

// Adds the edge of # to px, a drawing of Draw (W x H at scale sc): in the picture its texels are part shape, part the
// panel it was painted on, and fully opaque. rim: the colour of that part (4 floats per cell)
static void Rim(const Pic& p, float sc, const std::vector<float>& rim, std::vector<uint8_t>& px, int W, int H) {
    const float r = 0.5f * sc;  // its width
    const int R = (int)ceilf(r);
    std::vector<uint8_t> edge((size_t)W * H);
    auto cell = [&](int v, int size, int n) { return std::min(n - 1, (int)((v + 0.5f) / sc) / size); };  // of a pixel's x or y
    auto cellOf = [&](int X, int Y) { return cell(Y, p.h / p.ny, p.ny) * p.nx + cell(X, p.w / p.nx, p.nx); };
    for (int Y = 0; Y < H; ++Y)
        for (int X = 0; X < W; ++X) {
            const int a = px[((size_t)Y * W + X) * 4 + 3];
            if (a == 255) continue;
            float best = 0;  // the most opaque pixel of the cell within r
            for (int j = std::max(0, Y - R); j <= std::min(H - 1, Y + R); ++j)
                for (int i = std::max(0, X - R); i <= std::min(W - 1, X + R); ++i) {
                    const uint8_t v = px[((size_t)j * W + i) * 4 + 3];
                    if (v > best && cellOf(i, j) == cellOf(X, Y))
                        best = std::max(best, v * std::min(1.0f, r + 0.5f - hypotf((float)(i - X), (float)(j - Y))));
                }
            edge[(size_t)Y * W + X] = (uint8_t)((255 - a) * best / 255);
        }
    for (int Y = 0; Y < H; ++Y)
        for (int X = 0; X < W; ++X) {
            const float* c = &rim[(size_t)cellOf(X, Y) * 4];
            uint8_t* o = &px[((size_t)Y * W + X) * 4];
            for (int e = 0; e < 4; ++e) o[e] = (uint8_t)std::min(255L, o[e] + lroundf(edge[(size_t)Y * W + X] / 255.0f * c[e]));
        }
}

static const std::vector<std::vector<uint32_t>>& Originals(const std::wstring& farPath);

// c (a picture of Originals) as an upload (bgr: blue first), the colour key as nothing; cut: the bits its colours keep
static std::vector<uint8_t> Texels(const std::vector<uint32_t>& c, bool bgr, uint32_t cut = 0xffffff) {
    std::vector<uint8_t> t;
    t.reserve(c.size() * 4);
    for (uint32_t v : c)
        for (int e = 0; e < 4; ++e)
            t.push_back(v == 0xff00ff ? 0 : e == 3 ? 255 : (uint8_t)((v & cut) >> (bgr || e == 1 ? 8 * e : 16 - 8 * e)));
    return t;
}

// which bits an upload has kept of the colours of c: the game cuts them to 5, 6 and 5 bits; 0 = something else
static uint32_t Cut(const std::vector<uint32_t>& c, const std::vector<uint8_t>& src, bool bgr) {
    for (uint32_t cut : {0xf8fcf8u, 0xffffffu, 0xf8f8f8u})
        if (Texels(c, bgr, cut) == src) return cut;
    return 0;
}

// whether the game loads p with its interface, at every start
static bool AtStart(const Pic& p) { return !_strnicmp(p.name, "cpanel\\", 7) || !_strnicmp(p.name, "NghUI\\", 6) || !_strnicmp(p.name, "Shared\\", 7); }

// whether p's drawing (transparent outside its shapes) is laid over the filtered picture
static bool Over(const Pic& p) { return *p.shapes == '+'; }

// Redraws src (p.w x p.h texels of 4 bytes, alpha last, premultiplied, rows not padded; bgr: blue first) at scale sc into
// px (W x H, tr::Scaled). *err: the mean difference per channel (0..255) between src and the drawing at 1x (without its
// edge, Rim; + pictures: where the shapes are). size: of the image instead of p's (then p is drawn from ox, oy of it, in
// p's texels)
static bool Draw(const Pic& p, const uint8_t* src, bool bgr, float sc, std::vector<uint8_t>& px, float* err, const Pic* size = nullptr,
                 float size_sc = 0, float ox = 0, float oy = 0) {
    if (*p.shapes == '@') {
        const size_t i = Named(p.shapes);
        if (i == SIZE_MAX || Originals(L"")[i].empty()) return false;
        Parser in{strchr(p.shapes, ' ')};
        const float a = in.Num(), x = in.Num(), y = in.Num();
        return Draw(Pics()[i], Texels(Originals(L"")[i], bgr).data(), bgr, sc * a, px, err, &p, sc, x / a, y / a);
    }
    const Shapes s = Parse(p.shapes);
    const int cw = p.w / p.nx, ch = p.h / p.ny, np = (int)s.paint.size();
    if (!s.ok || np > 60) return false;
    std::vector<uint8_t> white;  // a symbol on the bubble's white, where the paints leave it
    if (s.ink) {
        white.assign(src, src + (size_t)p.w * p.h * 4);
        for (size_t t = 0; t < white.size(); ++t) white[t] = t % 4 == 3 ? 255 : (uint8_t)std::min(255, white[t] + 255 - src[t | 3]);
        src = white.data();
    }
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
    std::vector<int> slot(np, -1);  // paints that show the picture: which part of it (all ^ paints: the same)
    std::vector<int> part;          // the paint each part belongs to
    for (int k = 0, shared = -1; k < np; ++k) {
        if (!s.paint[k].pic && !s.paint[k].own) continue;
        if (s.paint[k].pic && !s.paint[k].own && shared >= 0) {
            slot[k] = shared;
            continue;
        }
        slot[k] = (int)part.size();
        if (s.paint[k].pic && !s.paint[k].own) shared = slot[k];
        part.push_back(k);
    }
    const int ns = (int)part.size();
    std::vector<std::vector<float>> back((size_t)p.nx * p.ny * ns);
    std::vector<float> rim((size_t)p.nx * p.ny * 4);
    double diff = 0, n = 0;
    std::vector<double> row(nu), A((size_t)nu * (nu + 3));
    auto terms = [&](int x, int y, const float* c) {  // one texel's equation (x, y relative to the cell, small numbers)
        for (int k = 0; k < np; ++k) {
            row[col[k]] = slot[k] >= 0 || s.paint[k].bright ? 0 : c[k + 1];
            if (s.paint[k].grad) row[col[k] + 1] = c[k + 1] * ((x + 0.5) / cw - 0.5), row[col[k] + 2] = c[k + 1] * ((y + 0.5) / ch - 0.5);
        }
    };
    auto shown = [&](int cell, int x, int y, int e) {  // what ^, * and ! paints add to a texel
        float v = s.ink ? cov[((size_t)y * cw + x) * (np + 1)] * 255 : 0;
        for (int k = 0; k < np; ++k) {
            const float c = cov[((size_t)y * cw + x) * (np + 1) + k + 1];
            if (s.paint[k].bright) v += c * colour[((size_t)cell * nu + col[k]) * 4 + e];
            if (slot[k] >= 0) v += c * (e == 3 ? 255 : back[(size_t)cell * ns + slot[k]][((size_t)y * cw + x) * 3 + e]);
        }
        return v;
    };
    for (int cell = 0; cell < p.nx * p.ny; ++cell) {
        const int ox = cell % p.nx * cw, oy = cell / p.nx * ch;
        for (int i = 0; i < ns; ++i) {
            const uint8_t* t = &src[((size_t)oy * p.w + ox) * 4];
            const Shapes::Paint& q = s.paint[part[i]];
            back[(size_t)cell * ns + i] = q.pic ? Backdrop(s, cov, t, p.w, cw, ch, q.own ? part[i] : -1)
                                                : Own(cov, np, part[i], t, p.w, cw, ch);
        }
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
        double left[4] = {}, open = 0;  // what the shapes leave of opaque texels they cover in part or not
        for (int y = 0; y < ch; ++y)
            for (int x = 0; x < cw; ++x) {
                const uint8_t* t = &src[((size_t)(oy + y) * p.w + ox + x) * 4];
                if (s.over && cov[((size_t)y * cw + x) * (np + 1)] > 0.99f) continue;
                ++n;
                terms(x, y, &cov[((size_t)y * cw + x) * (np + 1)]);
                double d[4];
                for (int e = 0; e < 4; ++e) {
                    double v = shown(cell, x, y, e);
                    for (int i = 0; i < nu; ++i) v += row[i] * cl[i * 4 + e];
                    d[e] = t[e] - v;
                    diff += fabs(d[e]);
                }
                if (!t[3] || d[3] < 50) continue;
                for (int e = 0; e < 4; ++e) left[e] += d[3] / 255 * d[e];
                open += d[3] / 255 * d[3] / 255;
            }
        for (int e = 0; open > 0 && e < 4; ++e) rim[(size_t)cell * 4 + e] = (float)std::min(255.0, std::max(0.0, left[e] / open));
    }
    if (err) *err = (float)(diff / (n * 4));
    // the drawing: F x F samples per output texel
    const uint32_t W = tr::Scaled(size ? size->w : p.w, size ? size_sc : sc), H = tr::Scaled(size ? size->h : p.h, size ? size_sc : sc);
    px.assign((size_t)W * H * 4, 0);
    std::vector<float> acc((size_t)W * 4);
    std::vector<uint8_t> cellTop;
    std::vector<float> soft((size_t)W * ns * 3);  // this row of each part
    for (uint32_t Y = 0; Y < H; ++Y) {
        std::fill(acc.begin(), acc.end(), 0.0f);
        for (uint32_t X = 0; ns && X < W; ++X) {
            const float x = (X + 0.5f) / sc - ox, y = (Y + 0.5f) / sc - oy;
            const int cx = std::min((int)(x / cw), p.nx - 1), cy = std::min((int)(y / ch), p.ny - 1);
            for (int i = 0; i < ns; ++i)
                Smooth(back[(size_t)(cy * p.nx + cx) * ns + i].data(), cw, ch, x - cx * cw, y - cy * ch, &soft[((size_t)i * W + X) * 3]);
        }
        for (int f = 0; f < F; ++f) {
            const float y = (Y + (f + 0.5f) / F) / sc - oy;
            const int cy = std::min((int)(y / ch), p.ny - 1);
            float was = 0;
            for (int cx = 0; cx < p.nx; ++cx) {
                const int a = (int)ceilf(cx * cw * sc * F - 0.5f), b = size ? (int)W * F : std::min((int)W * F, (int)ceilf((cx + 1) * cw * sc * F - 0.5f));
                if (b <= a) continue;
                const float x0 = a / (sc * F) - cx * cw - ox;
                if (!cx || (int)cellTop.size() != b - a || x0 != was) {  // else as in the cell before (whole scales)
                    cellTop.resize(b - a);
                    Top(s, y - cy * ch, x0, sc * F, cellTop);
                    was = x0;
                }
                if (std::all_of(cellTop.begin(), cellTop.end(), [](uint8_t t) { return !t; })) continue;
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
                    if (slot[k] >= 0) {
                        for (int e = 0; e < 3; ++e) o[e] += n * soft[((size_t)slot[k] * W + at) * 3 + e];
                        o[3] += n * 255.0f;
                    } else if (s.paint[k].grad) {
                        const float gx = ((i + 0.5f) / (sc * F) - cx * cw - ox) / cw - 0.5f;
                        for (int e = 0; e < 4; ++e) o[e] += std::min(255.0f, std::max(0.0f, c[e] + gx * c[4 + e] + gy * c[8 + e]));
                    } else {
                        for (int e = 0; e < 4; ++e) o[e] += n * std::min(255.0f, std::max(0.0f, c[e]));
                    }
                }
            }
        }
        for (uint32_t i = 0; i < W * 4; ++i) px[(size_t)Y * W * 4 + i] = (uint8_t)lroundf(acc[i] / (F * F));
    }
    if (s.edge) Rim(p, sc, rim, px, (int)W, (int)H);
    for (size_t t = 0; s.ink && t < px.size(); t += 4) {  // over white again, then as little alpha as gives that colour
        uint8_t* q = &px[t];
        const int rest = 255 - q[3], least = std::min({q[0], q[1], q[2]}) + rest;
        for (int e = 0; e < 3; ++e) q[e] = (uint8_t)(q[e] + rest - least);
        q[3] = (uint8_t)(255 - least);
    }
    return true;
}

// whether p is a size of a sprite (which one) in GameData\Sprites.iff
static bool IsSprite(const Pic& p, int& id, int& size) { return sscanf_s(p.name, "Sprites.iff\\%d-%d", &id, &size) == 2; }
static bool IsSprite(const Pic& p) { return !strncmp(p.name, "Sprites.iff\\", 12); }

static uint32_t U32(const uint8_t* p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

// The chunks of an .iff file, each given to got(type, id, data): 64 bytes, then per chunk a 76-byte header (type, u32
// size with it, u16 id) and its data, big-endian.
template <class Got>
static void Chunks(const std::vector<uint8_t>& b, Got got) {
    for (size_t p = 64; p + 76 <= b.size();) {
        const size_t n = U32(&b[p + 4]);
        if (n < 76 || n > b.size() - p) break;
        got((const char*)&b[p], b[p + 8] << 8 | b[p + 9], std::vector<uint8_t>(b.begin() + p + 76, b.begin() + p + n));
        p += n;
    }
}

// The rows of an SPR# picture (q: after its size; end: of the file), each texel given to put(x, y, colour).
template <class Put>
static void SprRows(const uint8_t* q, const uint8_t* end, Put put) {
    for (int y = 0; q + 1 < end && *q != 5; q += 2) {  // 5: end
        if (*q == 9) y += q[1];                        // empty rows
        if (*q != 4) continue;
        int x = 0;  // a row: 1 = nothing, 2 = one colour n times (and a filler byte), 3 = n colours (to an even count)
        const uint8_t* const next = std::min(end, q + std::max<int>(q[1], 2));
        for (q += 2; q + 1 < next;) {
            const int op = q[0], n = q[1];
            q += 2;
            if (op == 1) x += n;
            for (int k = 0; op > 1 && k < n && q + (op == 2 ? 0 : k) < end; ++k) put(x++, y, q[op == 2 ? 0 : k]);
            q += op == 1 ? 0 : op == 2 ? 2 : n + (n & 1);
        }
        q = next - 2, ++y;
    }
}

// The sprites of Pics() from the game's Sprites.iff, checked by hash, into all (as Originals).
static void ReadSprites(const std::wstring& path, std::vector<std::vector<uint32_t>>& all) {
    FILE* f = _wfsopen(path.c_str(), L"rb", _SH_DENYNO);  // (the game may have it open)
    if (!f) return;
    std::vector<uint8_t> b;
    fseek(f, 0, SEEK_END);
    const long len = ftell(f);
    if (len > 0 && len < (16 << 20)) {
        b.resize(len);
        fseek(f, 0, SEEK_SET);
        if (fread(b.data(), 1, b.size(), f) != b.size()) b.clear();
    }
    fclose(f);
    std::map<uint32_t, std::vector<uint8_t>> sprites, palettes;
    Chunks(b, [&](const char* type, int id, std::vector<uint8_t>&& data) {
        if (!memcmp(type, "SPR#", 4)) sprites[id] = std::move(data);
        else if (!memcmp(type, "PALT", 4)) palettes[id] = std::move(data);
    });
    for (size_t i = 0; i < all.size(); ++i) {
        const Pic& p = Pics()[i];
        int id, size;
        if (!IsSprite(p, id, size)) continue;
        const std::vector<uint8_t>& s = sprites[id];
        if (s.empty() || Fnv(s) != p.hash) continue;
        // (the sprite is the known one from here on: its offsets and counts are right)
        const std::vector<uint8_t>& pal = palettes[U32(&s[8])];  // 16 bytes, then 256 x r, g, b
        if (pal.size() < 16 + 768) continue;
        all[i].assign((size_t)p.w * p.h, 0xff00ff);
        SprRows(&s[U32(&s[12 + 4 * size]) + 8], s.data() + s.size(), [&](int x, int y, uint8_t c) {
            all[i][(size_t)y * p.w + x] = pal[16 + c * 3] << 16 | pal[17 + c * 3] << 8 | pal[18 + c * 3];
        });
    }
}

// whether an image of w x h texels can hold p: its size, or for a sprite up to a square (the rows below it empty)
static bool Holds(const Pic& p, uint32_t w, uint32_t h) {
    return p.w == w && (p.h == h || (p.h < h && h <= w && IsSprite(p)));
}

static bool HasSize(uint32_t w, uint32_t h) {
    for (auto& p : Pics())
        if (Holds(p, w, h)) return true;
    return false;
}

// Where the objects are that show pictures of Pics() in the message boxes
static const wchar_t* const kObjectFars[] = {
    L"GameData\\Objects\\Objects.far", L"ExpansionShared\\ExpansionShared.far", L"ExpansionPack4\\ExpansionPack4.far",
    L"ExpansionPack6\\ExpansionPack6.far"};

// The pictures of the objects' files (BMP_ chunks, each a BMP file), by hash, into all (as Originals): the number in the
// name is only for the reader, as the translations of a picture share it.
static void ReadObjects(const std::wstring& game, std::vector<std::vector<uint32_t>>& all) {
    std::string err;
    for (const wchar_t* archive : kObjectFars)
        tr::ReadFar(game + archive, [&](const std::string& name) {
            for (auto& p : Pics())
                if (!_strnicmp(p.name, name.c_str(), name.size()) && p.name[name.size()] == '\\') return true;
            return false;
        }, [&](const std::string&, std::vector<uint8_t>&& raw) {
            Chunks(raw, [&](const char* type, int, std::vector<uint8_t>&& bmp) {
                if (memcmp(type, "BMP_", 4) || bmp.size() < 54 || !HasSize(bmp[18] | bmp[19] << 8, bmp[22] | bmp[23] << 8)) return;
                const uint64_t hash = Fnv(bmp);
                for (size_t i = 0; i < all.size(); ++i) {
                    uint32_t w, h;
                    if (Pics()[i].hash == hash && (!ReadBmp(bmp, w, h, all[i]) || w != Pics()[i].w || h != Pics()[i].h)) all[i].clear();
                }
            });
        }, err);
}

// The archive's files for the pictures of Pics(), checked by hash (texels empty: not the file the shapes were made for,
// or a large logo they need is not)
static const std::vector<std::vector<uint32_t>>& Originals(const std::wstring& farPath) {
    static std::vector<std::vector<uint32_t>> all;
    if (all.empty()) {
        all.resize(Pics().size());
        std::string err;
        tr::ReadFar(farPath, [&](const std::string& name) {
            for (auto& p : Pics())
                if (!_stricmp(p.name, name.c_str())) return true;
            for (auto& l : kLogos)
                if (!_stricmp(l.name, name.c_str())) return true;
            return false;
        }, [&](const std::string& name, std::vector<uint8_t>&& raw) {
            for (size_t i = 0; i < sizeof kLogos / sizeof kLogos[0]; ++i) {
                uint32_t w, h;
                std::vector<uint32_t> px;
                if (!_stricmp(kLogos[i].name, name.c_str()) && Fnv(raw) == kLogos[i].hash && ReadBmp(raw, w, h, px))
                    g_letters[i] = Letters(px, (int)w, (int)h);
            }
            for (size_t i = 0; i < all.size(); ++i) {
                uint32_t w, h;
                if (!_stricmp(Pics()[i].name, name.c_str()) && Fnv(raw) == Pics()[i].hash &&
                    (!ReadBmp(raw, w, h, all[i]) || w != Pics()[i].w || h != Pics()[i].h))
                    all[i].clear();
                if (strstr(Pics()[i].name, "\\ThumbTemplate.BMP"))  // (the game makes its dark blue corners transparent)
                    for (auto& c : all[i])
                        if ((c & 0xffffff) == 0x000052) c = 0xff00ff;
            }
        }, err);
        const size_t up = farPath.rfind(L"UIGraphics\\");  // (the folder: the game's, with GameData next to it)
        if (up != std::wstring::npos) {
            ReadSprites(farPath.substr(0, up) + L"GameData\\Sprites.iff", all);
            ReadObjects(farPath.substr(0, up), all);
        }
        for (size_t i = 0; i < all.size(); ++i)  // a logo without its large one
            if (strstr(Pics()[i].shapes, ":T ") && !Parse(Pics()[i].shapes).ok) all[i].clear();
    }
    return all;
}

// whether an uploaded texel q (4 bytes, alpha last; bgr: blue first) shows the archive's colour c: within 8 (the game
// may round it) and fully opaque, or nothing where the file has its colour key (magenta). A sprite may as well come with
// its light colours as transparency: both must look alike on white.
static bool Same(uint32_t c, const uint8_t* q, bool bgr, bool sprite) {
    if (sprite) {
        const int rest = 255 - q[3], k = c == 0xff00ff ? 0xffffff : (int)c;
        return abs(q[bgr ? 2 : 0] + rest - (k >> 16)) <= 12 && abs(q[1] + rest - (k >> 8 & 255)) <= 12 && abs(q[bgr ? 0 : 2] + rest - (k & 255)) <= 12;
    }
    if (c == 0xff00ff) return !(q[0] | q[1] | q[2] | q[3]);
    return q[3] == 255 && abs(q[bgr ? 2 : 0] - (int)(c >> 16)) <= 8 && abs(q[1] - (int)(c >> 8 & 255)) <= 8 && abs(q[bgr ? 0 : 2] - (int)(c & 255)) <= 8;
}

// a quick look before Find, as other images have these sizes too: whether one row of an upload (h / 4) shows at
// least half of a picture's texels there
static bool RowFits(const std::wstring& farPath, const uint8_t* row, uint32_t w, uint32_t h, bool bgr) {
    const auto& all = Originals(farPath);
    for (size_t i = 0; i < all.size(); ++i) {
        if (!Holds(Pics()[i], w, h) || all[i].empty()) continue;
        const bool sprite = IsSprite(Pics()[i]);
        uint32_t same = 0, n = 0, empty = 0;  // n: the texels the picture has there (some rows have none)
        for (uint32_t x = 0; x < w; ++x) {
            const uint32_t c = all[i][(size_t)(h / 4) * w + x];
            const bool is = Same(c, &row[x * 4], bgr, sprite);
            if (c == 0xff00ff) empty += is;
            else ++n, same += is;
        }
        if (n ? same * 2 >= n : empty == w) return true;
    }
    return false;
}

// which picture an upload shows (src: its texels); nullptr = none; note then says how near the best of that size came
// (empty: not near, some other image)
static const Pic* Find(const std::wstring& farPath, const uint8_t* src, uint32_t w, uint32_t h, bool bgr, std::string& note) {
    const auto& all = Originals(farPath);
    size_t best = SIZE_MAX;
    for (size_t i = 0; i < all.size(); ++i) {
        if (!Holds(Pics()[i], w, h) || all[i].empty()) continue;
        const bool sprite = IsSprite(Pics()[i]);
        size_t bad = 0, first = 0;
        auto at = [&](size_t t) { return t < all[i].size() ? all[i][t] : 0xff00ffu; };
        for (size_t t = 0; t < (size_t)w * h; ++t) {
            const uint32_t c = at(t);
            if (!Same(c, &src[t * 4], bgr, sprite) && !bad++) first = t;
        }
        if (!bad) return &Pics()[i];
        if (bad < best) {
            best = bad;
            char b[200];
            const uint8_t* q = &src[first * 4];
            snprintf(b, sizeof b, "nearest %s: %u texels differ, the first at %u,%u: file %06X, upload %02X %02X %02X %02X", Pics()[i].name,
                     (unsigned)bad, (unsigned)(first % w), (unsigned)(first / w), at(first), q[0], q[1], q[2], q[3]);
            note = b;
        }
    }
    if (best == SIZE_MAX) note = "the game's files have none of the known pictures of this size";
    else if (best * 2 > (size_t)w * h) note.clear();
    return nullptr;
}

}  // namespace pr
