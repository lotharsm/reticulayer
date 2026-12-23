// textredraw.h: redraws the game's font atlases at a larger scale (text_redraw=1).
//
// The game's UI fonts are prerendered bitmaps (UIGraphics\UIGraphics.far, Fonts\variablesans_NN.ffn: Comic Sans MS at
// NN pt, 96 dpi, 16 coverage levels). At load it packs each font's inked glyphs into a wide atlas texture, in
// character order, edge to edge. This module finds every glyph of an uploaded atlas in the .ffn files (exact match
// of the coverage levels), renders it again with GDI+ at the UI scale from the TrueType outline (whole or fractional;
// fractional scales go through FracAcc), placed where the prerendered glyph lies, and writes it into the glyph's cell
// of the scaled atlas. Glyphs that do not fit the outline well (gate), or have no Unicode code, get their prerendered
// bitmap scaled up smoothly instead.
#pragma once
#include <windows.h>
#include <objidl.h>
#include <algorithm>
namespace Gdiplus {  // gdiplus.h needs min and max (absent with NOMINMAX)
using std::max;
using std::min;
}  // namespace Gdiplus
#include <gdiplus.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace tr {

// the atlas texel bytes of the 16 coverage levels: alpha and the grey of the colour channels
static const int kLevA[16] = {0, 16, 40, 56, 72, 88, 104, 120, 136, 152, 176, 192, 208, 224, 240, 255};
static const int kLevC[16] = {0, 16, 32, 48, 64, 80, 96, 112, 128, 144, 168, 184, 200, 216, 232, 248};

struct Glyph {
    uint16_t ch;
    uint8_t w, h;
    uint16_t x, y;
    int8_t a, b, c;  // b: left bearing, c: top offset (px); a: unused (the advance in the 48 pt font, else equal to b)
};

struct Font {
    std::string name;  // path inside the archive
    UINT cp = 1252;    // code page of codes 0x80..0xFF
    float em = 0;      // em size in px (pt * 96 / 72)
    std::vector<Glyph> g;  // inked glyphs, in character order
    std::vector<uint8_t> raw;
    uint32_t bo = 0, sw = 256, rows = 0;  // sheet: start, width (px), rows
    int Px(int x, int y) const {  // coverage level 0..15 at a sheet pixel (4 bits, left pixel high)
        if (x < 0 || (uint32_t)x >= sw || y < 0 || (uint32_t)y >= rows) return 0;
        uint8_t v = raw[bo + (size_t)y * (sw / 2) + x / 2];
        return (x & 1) ? (v & 15) : (v >> 4);
    }
};

static bool ParseFfn(const std::string& name, std::vector<uint8_t>&& raw, Font& f) {
    if (raw.size() < 0x20 || memcmp(raw.data(), "FNTF", 4) != 0) return false;
    uint16_t cnt;
    uint32_t end;
    memcpy(&cnt, &raw[10], 2);
    memcpy(&end, &raw[0x1c], 4);
    if (0x20 + (size_t)cnt * 11 > raw.size() || (size_t)end + 16 > raw.size()) return false;
    f.name = name;
    f.raw = std::move(raw);
    f.bo = end + 16;
    // the sheet's size sits in the 16 bytes before it: u16 width at +4, u16 height at +6 (most fonts 256 px wide; the
    // 48 pt font, which only holds the letters of "Pause" and its translations, 248)
    uint16_t sw, sh;
    memcpy(&sw, &f.raw[end + 4], 2);
    memcpy(&sh, &f.raw[end + 6], 2);
    if (sw < 2 || (sw & 1)) return false;
    f.sw = sw;
    f.rows = (uint32_t)std::min<size_t>(sh, (f.raw.size() - f.bo) / (sw / 2));
    // size from the name (variablesans_NN...), code page from the folder
    size_t us = name.find("variablesans_");
    if (us == std::string::npos) return false;
    f.em = (float)atoi(name.c_str() + us + 13) * 96.0f / 72.0f;
    if (f.em <= 0) return false;
    std::string low = name;
    for (auto& ch : low) ch = (char)tolower((unsigned char)ch);
    f.cp = low.find("polish") != std::string::npos ? 1250 : low.find("russian") != std::string::npos ? 1251 : 1252;
    for (int i = 0; i < cnt; ++i) {
        const uint8_t* p = &f.raw[0x20 + (size_t)i * 11];
        Glyph gl;
        memcpy(&gl.ch, p, 2);
        gl.w = p[2], gl.h = p[3];
        memcpy(&gl.x, p + 4, 2);
        memcpy(&gl.y, p + 6, 2);
        gl.a = (int8_t)p[8], gl.b = (int8_t)p[9], gl.c = (int8_t)p[10];
        if (!gl.w || !gl.h) continue;
        bool ink = false;
        for (int y = 0; y < gl.h && !ink; ++y)
            for (int x = 0; x < gl.w && !ink; ++x) ink = f.Px(gl.x + x, gl.y + y) > 0;
        if (ink) f.g.push_back(gl);
    }
    std::sort(f.g.begin(), f.g.end(), [](const Glyph& l, const Glyph& r) { return l.ch < r.ch; });
    return !f.g.empty();
}

// the directory of a FAR (version 1) archive; false = it is not one
struct FarEntry { std::string name; uint32_t size, off; };
static bool FarList(FILE* fp, std::vector<FarEntry>& list) {
    auto rd = [&](void* p, size_t n) { return fread(p, 1, n, fp) == n; };
    char sig[8];
    uint32_t ver = 0, mo = 0, n = 0;
    if (!rd(sig, 8) || memcmp(sig, "FAR!byAZ", 8) || !rd(&ver, 4) || !rd(&mo, 4) || ver != 1 || fseek(fp, (long)mo, SEEK_SET) || !rd(&n, 4))
        return false;
    bool ok = true;
    for (uint32_t i = 0; i < n && ok; ++i) {
        uint32_t s1, s2, off, nl;
        ok = rd(&s1, 4) && rd(&s2, 4) && rd(&off, 4) && rd(&nl, 4) && nl < 1024;
        std::string nm(ok ? nl : 0, '\0');
        ok = ok && rd(&nm[0], nl);
        if (ok) list.push_back(FarEntry{nm, s1, off});
    }
    return true;
}

// the files of a FAR (version 1) archive that want(name) asks for, each given to got(name, bytes)
template <class Want, class Got>
static bool ReadFar(const std::wstring& farPath, Want want, Got got, std::string& err) {
    FILE* fp = nullptr;
    if (_wfopen_s(&fp, farPath.c_str(), L"rb") || !fp) {
        err = "UIGraphics.far not found";
        return false;
    }
    std::vector<FarEntry> list;
    if (!FarList(fp, list)) {
        fclose(fp);
        err = "UIGraphics.far: not a FAR version 1 archive";
        return false;
    }
    for (auto& e : list) {
        if (!want(e.name)) continue;
        std::vector<uint8_t> raw(e.size);
        if (fseek(fp, (long)e.off, SEEK_SET) || fread(raw.data(), 1, raw.size(), fp) != raw.size()) continue;
        got(e.name, std::move(raw));
    }
    fclose(fp);
    return true;
}

// every Fonts\...\variablesans_*.ffn of UIGraphics.far
static bool LoadFonts(const std::wstring& farPath, std::vector<Font>& out, std::string& err) {
    auto want = [](std::string low) {
        for (auto& ch : low) ch = (char)tolower((unsigned char)ch);
        return low.find("variablesans_") != std::string::npos && low.size() > 4 && low.substr(low.size() - 4) == ".ffn";
    };
    auto got = [&](const std::string& name, std::vector<uint8_t>&& raw) {
        Font f;
        if (ParseFfn(name, std::move(raw), f)) out.push_back(std::move(f));
    };
    if (!ReadFar(farPath, want, got, err)) return false;
    if (out.empty()) err = "UIGraphics.far: no fonts";
    return !out.empty();
}

// exact match of glyph g at atlas position (x, y): the alpha bytes are the levels' bytes
static bool GlyphAt(const Font& f, const Glyph& g, const uint8_t* src, uint32_t rl, uint32_t w, uint32_t h, uint32_t x, uint32_t y) {
    if (x + g.w > w || y + g.h > h) return false;
    for (int yy = 0; yy < g.h; ++yy)
        for (int xx = 0; xx < g.w; ++xx)
            if (src[((size_t)(y + yy) * rl + x + xx) * 4 + 3] != kLevA[f.Px(g.x + xx, g.y + yy)]) return false;
    return true;
}

struct Placed {
    const Glyph* g;
    uint32_t x, y;  // cell in the atlas
};

// the glyphs of font f in the atlas, found in order from a cursor; stops early when the font clearly is not this atlas
static int MatchFont(const Font& f, const uint8_t* src, uint32_t rl, uint32_t w, uint32_t h, std::vector<Placed>& out) {
    out.clear();
    uint32_t cx = 0, cy = 0;
    int miss = 0;
    for (size_t i = 0; i < f.g.size(); ++i) {
        const Glyph& g = f.g[i];
        bool found = false;
        uint32_t fx = 0, fy = 0;
        // at the cursor (or a few texels on), else the first place after it in raster order
        for (uint32_t dx = 0; dx < 4 && !found; ++dx)
            if (GlyphAt(f, g, src, rl, w, h, cx + dx, cy)) found = true, fx = cx + dx, fy = cy;
        if (!found && (!out.empty() || i > 0))
            for (uint32_t y = cy; y + g.h <= h && !found; ++y)
                for (uint32_t x = y == cy ? cx : 0; x + g.w <= w && !found; ++x)
                    if (GlyphAt(f, g, src, rl, w, h, x, y)) found = true, fx = x, fy = y;
        if (!found) {
            if (out.empty() || ++miss > 8) return (int)out.size();  // the first glyph must sit at the start
            continue;
        }
        miss = 0;
        out.push_back(Placed{&g, fx, fy});
        cx = fx + g.w, cy = fy;
    }
    return (int)out.size();
}

static wchar_t Unicode(const Font& f, uint16_t ch) {
    if (ch == 0xAD) return L'-';  // soft hyphen: drawn as a hyphen
    if (ch < 0x80) return (wchar_t)ch;
    if (ch > 0xFF) return (wchar_t)ch;
    char b = (char)ch;
    wchar_t u = 0;
    return MultiByteToWideChar(f.cp, MB_ERR_INVALID_CHARS, &b, 1, &u, 1) == 1 ? u : 0;
}

static bool StartGdiplus() {
    static int state = 0;  // 0 not tried, 1 ok, -1 failed
    if (!state) {
        ULONG_PTR token = 0;
        Gdiplus::GdiplusStartupInput in;
        state = Gdiplus::GdiplusStartup(&token, &in, nullptr) == Gdiplus::Ok ? 1 : -1;
    }
    return state == 1;
}

// a resource (RCDATA) of the module this code is in; {nullptr, 0} = none
static std::pair<const void*, DWORD> Resource(const wchar_t* name) {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&Resource), &self);
    HRSRC r = self ? FindResourceW(self, name, MAKEINTRESOURCEW(10) /*RT_RCDATA*/) : nullptr;
    HGLOBAL g = r ? LoadResource(self, r) : nullptr;
    const void* p = g ? LockResource(g) : nullptr;
    return {p, p ? SizeofResource(self, r) : 0};
}

// The outline font: the vendored Comic Relief (made to the metrics of Comic Sans MS, the font of the bitmaps), from
// memory (SetFontMemory: reticulayer.dll carries it as a resource) or from a file (SetFontFile: trtest), loaded
// privately (not installed in Windows), else Comic Sans MS as installed. Set one before the first Redraw; the memory
// wins.
static std::wstring& FontFile() {
    static std::wstring path;
    return path;
}
static void SetFontFile(const std::wstring& path) { FontFile() = path; }
static std::pair<const void*, DWORD>& FontMemory() {
    static std::pair<const void*, DWORD> m{nullptr, 0};
    return m;
}
// the bytes must stay valid for the process's lifetime (a resource of the DLL does)
static void SetFontMemory(const void* p, DWORD n) { FontMemory() = {p, n}; }
// the family to draw with, or nullptr; src says where it came from (or why the vendored file was not used)
static const Gdiplus::FontFamily* OutlineFamily(std::string& src) {
    static bool done = false;
    static std::string from;
    static const Gdiplus::FontFamily* fam = nullptr;
    if (!done) {
        done = true;
        static Gdiplus::PrivateFontCollection* pfc = nullptr;  // kept for the process's lifetime
        static Gdiplus::FontFamily vendored;
        std::string why;
        const bool mem = FontMemory().first && FontMemory().second;
        const char* what = mem ? "embedded Comic Relief" : "vendored Comic Relief";
        if (!mem && FontFile().empty()) {
            why = "no vendored font set";
        } else if (!mem && GetFileAttributesW(FontFile().c_str()) == INVALID_FILE_ATTRIBUTES) {
            why = "vendored Comic Relief not found";
        } else {
            pfc = new Gdiplus::PrivateFontCollection;
            INT found = 0;
            const Gdiplus::Status st = mem ? pfc->AddMemoryFont(FontMemory().first, (INT)FontMemory().second)
                                           : pfc->AddFontFile(FontFile().c_str());
            if (st != Gdiplus::Ok || pfc->GetFamilyCount() < 1 ||
                pfc->GetFamilies(1, &vendored, &found) != Gdiplus::Ok || found < 1) {
                why = std::string(what) + " did not load";
            } else {
                WCHAR name[LF_FACESIZE] = {};
                vendored.GetFamilyName(name);
                if (wcscmp(name, L"Comic Relief") || !vendored.IsStyleAvailable(Gdiplus::FontStyleRegular))
                    why = std::string(what) + " is not Comic Relief regular";
                else
                    fam = &vendored, from = what;
            }
        }
        if (!fam) {
            static Gdiplus::FontFamily installed(L"Comic Sans MS");
            if (installed.GetLastStatus() == Gdiplus::Ok && installed.IsStyleAvailable(Gdiplus::FontStyleRegular))
                fam = &installed, from = "installed Comic Sans MS (" + why + ")";
            else
                from = why + ", and Comic Sans MS is not installed";
        }
    }
    src = from;
    return fam;
}

// The game's Simoleon sign: code 0x24 ('$') in the Western and Polish fonts is an S with a closed oval in the middle,
// not a dollar sign (the Russian fonts have a real '$' there). The outline font has no such glyph: RenderChar draws
// kSimoleon from this outline (modelled on the game's bitmaps, text_redraw_simoleon=1), in 1/2048 em, y up from the
// baseline. Two closed curves, the S and its hole: a start point, then a control point and an end point per piece.
static const wchar_t kSimoleon = 0xE000;  // (a code no font uses)
static const int kSimoleonS = 143;        // the points of the S; the rest: the hole
static const short kSimoleonOutline[][2] = {
    {988, 1496}, {1042, 1491}, {1096, 1480}, {1150, 1469}, {1202, 1454}, {1253, 1439}, {1309, 1426}, {1365, 1413},
    {1379, 1352}, {1392, 1291}, {1343, 1258}, {1293, 1224}, {1239, 1243}, {1185, 1261}, {1133, 1274}, {1081, 1286},
    {1027, 1298}, {972, 1310}, {919, 1301}, {865, 1292}, {816, 1264}, {767, 1236}, {727, 1205}, {686, 1173},
    {636, 1136}, {586, 1098}, {590, 1049}, {594, 999}, {626, 947}, {658, 894}, {702, 934}, {745, 974}, {798, 989},
    {851, 1003}, {905, 1011}, {959, 1019}, {1014, 1015}, {1069, 1010}, {1121, 995}, {1173, 980}, {1221, 952},
    {1269, 924}, {1307, 885}, {1344, 846}, {1365, 792}, {1386, 738}, {1378, 687}, {1369, 635}, {1421, 608},
    {1472, 581}, {1461, 520}, {1449, 458}, {1446, 407}, {1443, 355}, {1426, 301}, {1409, 247}, {1377, 203},
    {1344, 159}, {1298, 129}, {1252, 98}, {1204, 74}, {1155, 49}, {1104, 29}, {1053, 8}, {1001, -8}, {949, -25},
    {896, -36}, {842, -48}, {788, -52}, {733, -57}, {679, -46}, {625, -35}, {576, -12}, {526, 11}, {479, 39},
    {431, 67}, {388, 99}, {345, 131}, {295, 160}, {245, 189}, {246, 250}, {247, 311}, {304, 333}, {360, 354},
    {407, 320}, {453, 286}, {498, 256}, {542, 226}, {589, 197}, {635, 168}, {688, 150}, {740, 132}, {795, 140},
    {849, 148}, {902, 163}, {955, 177}, {1006, 196}, {1056, 215}, {1108, 240}, {1159, 265}, {1198, 294}, {1237, 322},
    {1255, 395}, {1272, 468}, {1243, 464}, {1213, 460}, {1156, 432}, {1098, 403}, {1046, 400}, {994, 397}, {939, 399},
    {883, 401}, {831, 416}, {778, 431}, {731, 458}, {683, 485}, {642, 523}, {601, 561}, {585, 617}, {569, 673},
    {561, 717}, {552, 760}, {509, 795}, {465, 829}, {444, 882}, {423, 934}, {403, 984}, {382, 1034}, {391, 1091},
    {399, 1147}, {432, 1191}, {465, 1235}, {505, 1273}, {545, 1310}, {589, 1343}, {633, 1376}, {680, 1405},
    {726, 1434}, {776, 1457}, {825, 1480}, {879, 1491}, {933, 1501}, {988, 1496}, {908, 833}, {858, 823}, {808, 798},
    {757, 773}, {748, 719}, {738, 665}, {786, 632}, {834, 599}, {883, 587}, {932, 574}, {986, 576}, {1040, 578},
    {1089, 593}, {1138, 608}, {1179, 650}, {1219, 691}, {1191, 741}, {1162, 790}, {1113, 810}, {1064, 829},
    {1011, 836}, {958, 842}, {908, 833},
};

// coverage (0..1) of one character's outline, origin at (ox, oy), filled
static void RenderChar(const Gdiplus::FontFamily& fam, wchar_t ch, float emPx, float ox, float oy, int W, int H,
                       std::vector<float>& cov) {
    cov.assign((size_t)W * H, 0.0f);
    Gdiplus::Bitmap bm(W, H, PixelFormat32bppARGB);
    {
        Gdiplus::Graphics g(&bm);
        g.Clear(Gdiplus::Color(255, 0, 0, 0));
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        Gdiplus::GraphicsPath path;
        Gdiplus::StringFormat sf(Gdiplus::StringFormat::GenericTypographic());
        if (ch == kSimoleon) {
            const float base = oy + emPx * fam.GetCellAscent(Gdiplus::FontStyleRegular) / fam.GetEmHeight(Gdiplus::FontStyleRegular);
            auto at = [&](int i) { return Gdiplus::PointF(ox + emPx * kSimoleonOutline[i][0] / 2048, base - emPx * kSimoleonOutline[i][1] / 2048); };
            for (int i = 0; i + 2 < (int)(sizeof kSimoleonOutline / sizeof kSimoleonOutline[0]); i += 2) {
                if (i + 1 == kSimoleonS) path.CloseFigure(), ++i;
                const Gdiplus::PointF a = at(i), c = at(i + 1), b = at(i + 2);
                path.AddBezier(a, Gdiplus::PointF((a.X + 2 * c.X) / 3, (a.Y + 2 * c.Y) / 3), Gdiplus::PointF((b.X + 2 * c.X) / 3, (b.Y + 2 * c.Y) / 3), b);
            }
            path.CloseFigure();
        } else {
            path.AddString(&ch, 1, &fam, Gdiplus::FontStyleRegular, emPx, Gdiplus::PointF(ox, oy), &sf);
        }
        Gdiplus::SolidBrush white(Gdiplus::Color(255, 255, 255, 255));
        g.FillPath(&white, &path);
    }
    Gdiplus::BitmapData d;
    Gdiplus::Rect r(0, 0, W, H);
    if (bm.LockBits(&r, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &d) != Gdiplus::Ok) return;
    for (int y = 0; y < H; ++y) {
        const uint8_t* row = (const uint8_t*)d.Scan0 + (size_t)y * d.Stride;
        for (int x = 0; x < W; ++x) cov[(size_t)y * W + x] = row[x * 4 + 1] / 255.0f;
    }
    bm.UnlockBits(&d);
}

// A glyph rendered at 8x with its origin near the prior; fits the 1x .ffn bitmap by shifting the render in 1/8 px
// steps and box-filtering it (the 1x coverage the outline would give at that origin).
struct Fit8 {
    static const int S = 8, M = 3;  // fine pixels per px; margin (px) around the box
    int W = 0, H = 0;
    float ox0 = 0, oy0 = 0;   // origin of the render, in box px
    std::vector<double> I;    // integral image (W+1) x (H+1)
    double total = 0;
    double Sum(int x0, int y0, int x1, int y1) const {  // fine rect [x0,x1) x [y0,y1), clipped
        x0 = (std::max)(0, (std::min)(W, x0)), x1 = (std::max)(0, (std::min)(W, x1));
        y0 = (std::max)(0, (std::min)(H, y0)), y1 = (std::max)(0, (std::min)(H, y1));
        if (x1 <= x0 || y1 <= y0) return 0;
        const int s = W + 1;
        return I[(size_t)y1 * s + x1] - I[(size_t)y0 * s + x1] - I[(size_t)y1 * s + x0] + I[(size_t)y0 * s + x0];
    }
    void Make(const Gdiplus::FontFamily& fam, const Font& f, const Glyph& g, wchar_t u, float A0, float B0) {
        W = (g.w + 2 * M) * S, H = (g.h + 2 * M) * S;
        ox0 = A0 - g.b, oy0 = B0 - g.c;
        std::vector<float> cov;
        RenderChar(fam, u, f.em * S, (M + ox0) * S, (M + oy0) * S, W, H, cov);
        I.assign((size_t)(W + 1) * (H + 1), 0.0);
        for (int y = 0; y < H; ++y) {
            double run = 0;
            for (int x = 0; x < W; ++x) {
                run += cov[(size_t)y * W + x];
                I[(size_t)(y + 1) * (W + 1) + x + 1] = I[(size_t)y * (W + 1) + x + 1] + run;
            }
        }
        total = I.back();
    }
    // mean error of the render shifted by (dx, dy) fine px against the bitmap; ink outside the box counts too
    double Err(const Font& f, const Glyph& g, int dx, int dy) const {
        double e = 0, inside = 0;
        for (int y = 0; y < g.h; ++y)
            for (int x = 0; x < g.w; ++x) {
                const int fx = (M + x) * S - dx, fy = (M + y) * S - dy;
                double s = Sum(fx, fy, fx + S, fy + S);
                inside += s;
                e += fabs(s / (S * S) - f.Px(g.x + x, g.y + y) / 15.0);
            }
        e += (total - inside) / (S * S);
        return e / (g.w * g.h);
    }
};

// writes coverage v (0..1) as an atlas texel: the levels' bytes, interpolated
static void PutTexel(uint8_t* o, float v) {
    v = (std::min)(1.0f, (std::max)(0.0f, v)) * 15.0f;
    const int l = (std::min)(14, (int)v);
    const float t = v - l;
    o[0] = o[1] = o[2] = (uint8_t)lroundf(kLevC[l] + t * (kLevC[l + 1] - kLevC[l]));
    o[3] = (uint8_t)lroundf(kLevA[l] + t * (kLevA[l + 1] - kLevA[l]));
}

// a glyph the outline does not match: its bitmap scaled up smoothly (bilinear coverage, nothing from outside its
// cell, then an S-curve that keeps the edges crisp)
static void SmoothCell(const Font& f, const Glyph& g, uint32_t cx, uint32_t cy, uint32_t k, std::vector<uint8_t>& px, uint32_t W) {
    auto C = [&](int x, int y) { return x < 0 || y < 0 || x >= g.w || y >= g.h ? 0.0f : f.Px(g.x + x, g.y + y) / 15.0f; };
    for (uint32_t y = 0; y < g.h * k; ++y)
        for (uint32_t x = 0; x < g.w * k; ++x) {
            const float u = (x + 0.5f) / k - 0.5f, v = (y + 0.5f) / k - 0.5f;
            const int x0 = (int)floorf(u), y0 = (int)floorf(v);
            const float fx = u - x0, fy = v - y0;
            float c = (C(x0, y0) * (1 - fx) + C(x0 + 1, y0) * fx) * (1 - fy) + (C(x0, y0 + 1) * (1 - fx) + C(x0 + 1, y0 + 1) * fx) * fy;
            const float t = (std::min)(1.0f, (std::max)(0.0f, (c - 0.15f) / 0.6f));
            PutTexel(&px[((size_t)(cy * k + y) * W + cx * k + x) * 4], t * t * (3 - 2 * t));
        }
}

// a twin's size at scale s: n texels -> Scaled(n, s) (whole scales: n * s exactly)
static uint32_t Scaled(uint32_t n, float s) { return (uint32_t)lroundf(n * s); }
static bool WholeScale(float s) { return fabsf(s - lroundf(s)) < 1e-4f; }

// coverage (0..1) of an atlas texel: its alpha byte read back through the levels
static float TexelCoverage(uint8_t a) {
    for (int l = 0; l < 15; ++l)
        if (a <= kLevA[l + 1]) return (l + (float)(a - kLevA[l]) / (kLevA[l + 1] - kLevA[l])) / 15.0f;
    return 1.0f;
}

// fractional scales: the glyph cells' edges fall inside twin texels. Each cell adds its coverage (supersampled, only
// the subsamples inside the cell's exact rectangle) and the share of each texel it covers; texels a cell touched are
// then written from that coverage, plus the nearest copy's for the share no cell covers (unmatched glyphs, gaps).
struct FracAcc {
    static const int SS = 4;
    uint32_t W, H;
    float s;
    std::vector<float> cov, area;
    FracAcc(uint32_t W_, uint32_t H_, float s_) : W(W_), H(H_), s(s_), cov((size_t)W_ * H_, 0.0f), area((size_t)W_ * H_, 0.0f) {}
    struct Box {
        float X0, Y0, X1, Y1;  // the cell in twin px
        int x0, y0, x1, y1;    // the texels it touches
    };
    Box Cell(uint32_t cx, uint32_t cy, int gw, int gh) const {
        Box b;
        b.X0 = cx * s, b.Y0 = cy * s, b.X1 = (cx + gw) * s, b.Y1 = (cy + gh) * s;
        b.x0 = (int)floorf(b.X0), b.y0 = (int)floorf(b.Y0);
        b.x1 = (std::min)((int)W, (int)ceilf(b.X1)), b.y1 = (std::min)((int)H, (int)ceilf(b.Y1));
        return b;
    }
    // f(sub x, sub y, twin x, twin y): coverage at a subsample; sub = subsample index from the box's first texel
    template <class F>
    void Add(const Box& b, F f) {
        for (int y = b.y0; y < b.y1; ++y)
            for (int x = b.x0; x < b.x1; ++x) {
                float c = 0;
                int n = 0;
                for (int j = 0; j < SS; ++j) {
                    const float sy = y + (j + 0.5f) / SS;
                    if (sy < b.Y0 || sy >= b.Y1) continue;
                    for (int i = 0; i < SS; ++i) {
                        const float sx = x + (i + 0.5f) / SS;
                        if (sx < b.X0 || sx >= b.X1) continue;
                        c += f((x - b.x0) * SS + i, (y - b.y0) * SS + j, sx, sy);
                        ++n;
                    }
                }
                cov[(size_t)y * W + x] += c / (SS * SS);
                area[(size_t)y * W + x] += (float)n / (SS * SS);
            }
    }
    void Write(std::vector<uint8_t>& px) const {
        for (size_t i = 0; i < cov.size(); ++i) {
            if (area[i] <= 0) continue;
            const float rest = (std::max)(0.0f, 1.0f - area[i]);
            PutTexel(&px[i * 4], cov[i] + rest * TexelCoverage(px[i * 4 + 3]));
        }
    }
};

// SmoothCell at a fractional scale: the same bilinear coverage and S-curve, per subsample
static void SmoothCellFrac(const Font& f, const Glyph& g, uint32_t cx, uint32_t cy, FracAcc& acc) {
    auto C = [&](int x, int y) { return x < 0 || y < 0 || x >= g.w || y >= g.h ? 0.0f : f.Px(g.x + x, g.y + y) / 15.0f; };
    const FracAcc::Box b = acc.Cell(cx, cy, g.w, g.h);
    acc.Add(b, [&](int, int, float sx, float sy) {
        const float u = (sx - b.X0) / acc.s - 0.5f, v = (sy - b.Y0) / acc.s - 0.5f;
        const int x0 = (int)floorf(u), y0 = (int)floorf(v);
        const float fx = u - x0, fy = v - y0;
        float c = (C(x0, y0) * (1 - fx) + C(x0 + 1, y0) * fx) * (1 - fy) + (C(x0, y0 + 1) * (1 - fx) + C(x0 + 1, y0 + 1) * fx) * fy;
        const float t = (std::min)(1.0f, (std::max)(0.0f, (c - 0.15f) / 0.6f));
        return t * t * (3 - 2 * t);
    });
}

// The outline's ink can reach past the glyph's cell (round tops of 2, 3, 9 overshoot the hinted bitmap's box); the
// game shows only the cell, so that ink would be cut off flat. The render is made on a canvas with a margin; where the
// ink (subsample rows / columns with any visible coverage, 0.03 or more: a higher cut leaves the soft edge outside, a
// flat rim on round tops) passes a cell edge by at most maxOver, it is mapped back inside: per axis, the ink's extent is
// stretched linearly onto its part inside the cell (a squeeze of up to about 15 percent).
struct CellFit {
    float ax = 1, bx = 0, ay = 1, by = 0;  // canvas source = a * destination + b, per axis (subsample units)
    bool squeezed = false;
    float overPx = 0;  // the largest overshoot past an edge, in subsamples
    static void Axis(const std::vector<float>& m, float c0, float c1, float maxOver, float& a, float& b, bool& sq, float& over) {
        int lo = -1, hi = -1;
        for (int i = 0; i < (int)m.size(); ++i)
            if (m[i] >= 0.03f) { if (lo < 0) lo = i; hi = i + 1; }
        a = 1, b = 0;
        if (lo < 0) return;
        const float o = (std::max)(0.0f, c0 - lo) + (std::max)(0.0f, hi - c1);
        over = (std::max)(over, o);
        if (o <= 0 || o > maxOver) return;
        const float nlo = (std::max)((float)lo, c0), nhi = (std::min)((float)hi, c1);
        if (nhi - nlo < 1) return;
        a = (hi - lo) / (nhi - nlo), b = lo - nlo * a, sq = true;
    }
    // c: Wc x Hc canvas; the cell is [cx0, cx1) x [cy0, cy1) in canvas subsamples
    static CellFit Make(const std::vector<float>& c, int Wc, int Hc, float cx0, float cy0, float cx1, float cy1, float maxOver) {
        std::vector<float> rows(Hc, 0.0f), cols(Wc, 0.0f);
        for (int y = 0; y < Hc; ++y)
            for (int x = 0; x < Wc; ++x) {
                const float v = c[(size_t)y * Wc + x];
                rows[y] = (std::max)(rows[y], v), cols[x] = (std::max)(cols[x], v);
            }
        CellFit f;
        Axis(cols, cx0, cx1, maxOver, f.ax, f.bx, f.squeezed, f.overPx);
        Axis(rows, cy0, cy1, maxOver, f.ay, f.by, f.squeezed, f.overPx);
        return f;
    }
    // coverage at canvas subsample (x, y) after the mapping (bilinear between subsample centres)
    float At(const std::vector<float>& c, int Wc, int Hc, int x, int y) const {
        if (!squeezed) return x >= 0 && y >= 0 && x < Wc && y < Hc ? c[(size_t)y * Wc + x] : 0.0f;
        const float u = ax * (x + 0.5f) + bx - 0.5f, v = ay * (y + 0.5f) + by - 0.5f;
        const int x0 = (int)floorf(u), y0 = (int)floorf(v);
        const float fx = u - x0, fy = v - y0;
        auto C = [&](int xx, int yy) { return xx < 0 || yy < 0 || xx >= Wc || yy >= Hc ? 0.0f : c[(size_t)yy * Wc + xx]; };
        return (C(x0, y0) * (1 - fx) + C(x0 + 1, y0) * fx) * (1 - fy) + (C(x0, y0 + 1) * (1 - fx) + C(x0 + 1, y0 + 1) * fx) * fy;
    }
};

struct Report {    std::string font;
    std::string outline;  // where the outline font came from (see OutlineFamily)
    int glyphs = 0, matched = 0, redrawn = 0;
    int squeezed = 0;      // redrawn glyphs whose ink passed the cell's edge and was mapped back inside
    std::string fitted;    // the printable ones among them (trtest's Simoleon check)
    std::string clipped;   // glyphs whose ink passes the cell by more than the limit (left cut off)
    float overMax = 0;     // the largest overshoot seen, px at 1x
    std::string kept;  // characters left as the prerendered bitmap (gate)
    float A = 0, B = 0;  // origin offsets found for the font (px)
    double ms = 0;
    // simoleon on: what became of code 0x24 ("drawn as the Simoleon (fit e)", "left as '$' (...)", ...); empty when off
    std::string simoleon;
    bool simoleonDrawn = false;
};

// px: the atlas at scale sc (Scaled(w, sc) x Scaled(h, sc) texels), already holding the nearest copy; redrawn cells are
// overwritten (fractional scales: see FracAcc). gate: largest mean
// fit error for a glyph to be redrawn; 1.5 times that in a font whose letters fit well (Comic Relief's C, E, Q and R
// differ a little from the bitmaps', while the bold and shadowed fonts miss as a whole). simoleon: code 0x24 may be
// drawn as kSimoleon (when its fit is under the gate and better than the '$' outline's; its y is searched within 1 px
// of the font's baseline, as the sign's height is the game's, not a Comic Sans metric).
static bool Redraw(const std::vector<Font>& fonts, const uint8_t* src, uint32_t rl, uint32_t w, uint32_t h, float sc,
                   float gate, std::vector<uint8_t>& px, Report& rep, std::string& err, bool simoleon = false) {
    LARGE_INTEGER t0, t1, fq;
    QueryPerformanceCounter(&t0);
    // which font: the one with the most glyphs found
    const Font* best = nullptr;
    std::vector<Placed> place, tmp;
    for (auto& f : fonts) {
        int n = MatchFont(f, src, rl, w, h, tmp);
        if (n > (int)place.size()) place.swap(tmp), best = &f;
    }
    if (!best || place.size() < best->g.size() * 9 / 10) {
        err = best ? "only " + std::to_string(place.size()) + " of " + std::to_string(best->g.size()) + " glyphs of " +
                         best->name + " found"
                   : "no font found";
        return false;
    }
    const Font& f = *best;
    rep.font = f.name, rep.glyphs = (int)f.g.size(), rep.matched = (int)place.size();
    if (!StartGdiplus()) {
        err = "GDI+ did not start";
        return false;
    }
    const Gdiplus::FontFamily* famp = OutlineFamily(rep.outline);
    if (!famp) {
        err = rep.outline;
        return false;
    }
    const Gdiplus::FontFamily& fam = *famp;
    // priors for the origin (px from the box's top left plus the bearing / top offset): the outline font at this em
    const float A0 = 0.04f * f.em, B0 = -0.246f * f.em;
    std::vector<Fit8> fits(place.size());
    std::vector<wchar_t> uni(place.size());
    const int R = (std::max)(12, (int)lroundf(f.em * 0.4f));  // search: +-1.5 px, +-5% of the em for big fonts
    // pass 1: letters give the font's baseline (median); x per glyph
    std::vector<float> As, Bs, Es;
    for (size_t i = 0; i < place.size(); ++i) {
        const Glyph& g = *place[i].g;
        uni[i] = Unicode(f, g.ch);
        if (!uni[i]) continue;
        fits[i].Make(fam, f, g, uni[i], A0, B0);
        if (!((g.ch >= 'a' && g.ch <= 'z') || (g.ch >= 'A' && g.ch <= 'Z'))) continue;
        double be = 1e9;
        int bx = 0, by = 0;
        for (int dy = -R; dy <= R; ++dy)
            for (int dx = -R; dx <= R; ++dx) {
                double e = fits[i].Err(f, g, dx, dy);
                if (e < be) be = e, bx = dx, by = dy;
            }
        As.push_back(A0 + bx / 8.0f), Bs.push_back(B0 + by / 8.0f), Es.push_back((float)be);
    }
    if (Bs.size() < 10) {
        err = "too few letters to place the glyphs";
        return false;
    }
    std::sort(As.begin(), As.end());
    std::sort(Bs.begin(), Bs.end());
    std::sort(Es.begin(), Es.end());
    const float wide = Es[Es.size() / 2] <= gate * 2 / 3 ? gate * 1.5f : gate;
    rep.A = As[As.size() / 2], rep.B = Bs[Bs.size() / 2];
    const int dyB = (int)lroundf((rep.B - B0) * 8), dxA = (int)lroundf((rep.A - A0) * 8);
    // pass 2: every glyph on the font's baseline, x fitted; the gate; the render at the scale. Whole scales
    // write each cell's texels; fractional ones go through FracAcc
    const bool whole = WholeScale(sc);
    const uint32_t k = whole ? (uint32_t)lroundf(sc) : 0;
    const uint32_t W = Scaled(w, sc);
    FracAcc acc(whole ? 0 : W, whole ? 0 : Scaled(h, sc), sc);
    const int SS = FracAcc::SS;  // supersampling of the final render (FracAcc samples the same grid)
    const float over = (std::max)(2.5f, 0.1f * f.em);  // CellFit's limit, px (Comic Relief's t: 8% taller)
    std::vector<float> cov;
    for (size_t i = 0; i < place.size(); ++i) {
        const Glyph& g = *place[i].g;
        if (!uni[i] || fits[i].I.empty()) {
            char hx[16];
            snprintf(hx, sizeof hx, "<%02X>", g.ch);
            rep.kept += hx;
            if (whole) SmoothCell(f, g, place[i].x, place[i].y, k, px, W);
            else SmoothCellFrac(f, g, place[i].x, place[i].y, acc);
            continue;
        }
        double be = 1e9;
        int bx = 0, by = dyB;
        for (int dx = dxA - R; dx <= dxA + R; ++dx) {
            double e = fits[i].Err(f, g, dx, dyB);
            if (e < be) be = e, bx = dx;
        }
        if (simoleon && g.ch == 0x24) {
            char sb[160];
            Fit8 sf;
            sf.Make(fam, f, g, kSimoleon, A0, B0);
            double se = 1e9;
            int sx = 0, sy = dyB;
            for (int dy = dyB - 8; dy <= dyB + 8; ++dy)
                for (int dx = dxA - R; dx <= dxA + R; ++dx) {
                    double e = sf.Err(f, g, dx, dy);
                    if (e < se) se = e, sx = dx, sy = dy;
                }
            if (se <= gate && se < be) {
                snprintf(sb, sizeof sb, "drawn as the Simoleon (fit %.3f; '$' %.3f)", se, be);
                fits[i] = std::move(sf), uni[i] = kSimoleon, be = se, bx = sx, by = sy, rep.simoleonDrawn = true;
            } else {
                snprintf(sb, sizeof sb, "left as '$' (fit: Simoleon %.3f, '$' %.3f, gate %g)", se, be, gate);
            }
            rep.simoleon = sb;
        }
        // $: the Simoleon's bitmap is near a dollar sign. Period, colon: only dots, up to 1 px off in Comic Relief
        if (be > (g.ch == '$' ? gate : (g.ch == '.' || g.ch == ':') && wide > gate ? 1 : wide)) {
            char hx[16];
            snprintf(hx, sizeof hx, g.ch >= 0x21 && g.ch < 0x7f ? "%c" : "<%02X>", g.ch);
            rep.kept += hx;
            if (whole) SmoothCell(f, g, place[i].x, place[i].y, k, px, W);
            else SmoothCellFrac(f, g, place[i].x, place[i].y, acc);
            continue;
        }
        const float ox = fits[i].ox0 + bx / 8.0f, oy = fits[i].oy0 + by / 8.0f;  // origin in box px
        // the render goes on a canvas with a margin of MG subsamples; CellFit maps ink past the cell's edges back inside
        auto noteFit = [&](const CellFit& fit, float perPx, float maxOver) {
            rep.overMax = (std::max)(rep.overMax, fit.overPx / perPx);
            if (fit.squeezed) {
                ++rep.squeezed;
                if (g.ch >= 0x21 && g.ch < 0x7f) rep.fitted += (char)g.ch;
            }
            else if (fit.overPx > maxOver) {
                char hx[16];
                snprintf(hx, sizeof hx, g.ch >= 0x21 && g.ch < 0x7f ? "%c" : "<%02X>", g.ch);
                rep.clipped += hx;
            }
        };
        if (!whole) {
            const FracAcc::Box b = acc.Cell(place[i].x, place[i].y, g.w, g.h);
            const int CW = (b.x1 - b.x0) * SS, CH = (b.y1 - b.y0) * SS;
            const int MG = ((int)over + 2) * (int)ceilf(sc) * SS, Wc = CW + 2 * MG, Hc = CH + 2 * MG;
            RenderChar(fam, uni[i], f.em * sc * SS, (ox * sc + b.X0 - b.x0) * SS + MG, (oy * sc + b.Y0 - b.y0) * SS + MG, Wc, Hc,
                       cov);
            const CellFit fit = CellFit::Make(cov, Wc, Hc, MG + (b.X0 - b.x0) * SS, MG + (b.Y0 - b.y0) * SS, MG + (b.X1 - b.x0) * SS,
                                              MG + (b.Y1 - b.y0) * SS, over * sc * SS);
            noteFit(fit, sc * SS, over * sc * SS);
            acc.Add(b, [&](int sx, int sy, float, float) { return fit.At(cov, Wc, Hc, MG + sx, MG + sy); });
            ++rep.redrawn;
            continue;
        }
        const int CW = g.w * k * SS, CH = g.h * k * SS;
        const int MG = ((int)over + 2) * (int)k * SS, Wc = CW + 2 * MG, Hc = CH + 2 * MG;
        RenderChar(fam, uni[i], f.em * k * SS, ox * k * SS + MG, oy * k * SS + MG, Wc, Hc, cov);
        const CellFit fit = CellFit::Make(cov, Wc, Hc, (float)MG, (float)MG, (float)(MG + CW), (float)(MG + CH),
                                          over * k * SS);
        noteFit(fit, (float)(k * SS), over * k * SS);
        for (uint32_t y = 0; y < g.h * k; ++y)
            for (uint32_t x = 0; x < g.w * k; ++x) {
                float s = 0;
                for (int j = 0; j < SS; ++j)
                    for (int i2 = 0; i2 < SS; ++i2) s += fit.At(cov, Wc, Hc, MG + x * SS + i2, MG + y * SS + j);
                PutTexel(&px[((size_t)(place[i].y * k + y) * W + place[i].x * k + x) * 4], s / (SS * SS));
            }
        ++rep.redrawn;
    }
    if (!whole) acc.Write(px);
    QueryPerformanceCounter(&t1);
    QueryPerformanceFrequency(&fq);
    rep.ms = (t1.QuadPart - t0.QuadPart) * 1000.0 / fq.QuadPart;
    return true;
}

}  // namespace tr
