// trtest: runs the text redraw (textredraw.h) on an atlas saved as raw BGRA texels and saves the result as PNG.
// usage: trtest <UIGraphics.far> <atlas .bin (BGRA, tightly packed)> <width> <height> <scale> <out.png> [gate]
//        trtest <UIGraphics.far> selftest [png folder]: packs Fonts\variablesans_08/16/18/20/48.ffn as the game does and redraws
//        them at 3x, 3.001x and 2.8125x (1364x768 on a 4K screen: fractional scales), optionally saving each as PNG; then
//        the Simoleon (text_redraw_simoleon) off and on for several fonts and scales
//        trtest <UIGraphics.far> simoleon-installed: the Simoleon with the installed Comic Sans MS (no U+E000): '$' left alone
#include "textredraw.h"
#pragma comment(lib, "gdiplus.lib")

static bool PngClsid(CLSID* id) {
    UINT n = 0, sz = 0;
    Gdiplus::GetImageEncodersSize(&n, &sz);
    std::vector<uint8_t> buf(sz);
    auto* enc = (Gdiplus::ImageCodecInfo*)buf.data();
    Gdiplus::GetImageEncoders(n, sz, enc);
    for (UINT i = 0; i < n; ++i)
        if (!wcscmp(enc[i].MimeType, L"image/png")) return *id = enc[i].Clsid, true;
    return false;
}

// the nearest copy at scale s (what the layer starts a twin from)
static std::vector<uint8_t> Nearest(const std::vector<uint8_t>& src, uint32_t w, uint32_t h, float s, uint32_t& W, uint32_t& H) {
    W = tr::Scaled(w, s), H = tr::Scaled(h, s);
    std::vector<uint8_t> px((size_t)W * H * 4);
    for (uint32_t y = 0; y < H; ++y)
        for (uint32_t x = 0; x < W; ++x) {
            const uint32_t sx = (std::min)(w - 1, (uint32_t)((x + 0.5) / s)), sy = (std::min)(h - 1, (uint32_t)((y + 0.5) / s));
            memcpy(&px[((size_t)y * W + x) * 4], &src[((size_t)sy * w + sx) * 4], 4);
        }
    return px;
}

// PNG: white ink over dark blue (straight alpha from the texels), the panel look
static bool SavePng(const std::vector<uint8_t>& px, uint32_t W, uint32_t H, const wchar_t* path) {
    Gdiplus::Bitmap bm(W, H, PixelFormat32bppARGB);
    for (uint32_t y = 0; y < H; ++y)
        for (uint32_t x = 0; x < W; ++x) {
            const uint8_t* t = &px[((size_t)y * W + x) * 4];
            const float a = t[3] / 255.0f;
            auto mix = [&](int bg) { return (BYTE)lroundf(bg * (1 - a) + 235 * a); };
            bm.SetPixel(x, y, Gdiplus::Color(255, mix(10), mix(10), mix(90)));
        }
    CLSID png;
    return PngClsid(&png) && bm.Save(path, &png) == Gdiplus::Ok;
}

// the game's packing: inked glyphs in character order, edge to edge from x 1, rows as tall as their tallest glyph
static void Pack(const tr::Font& f, uint32_t w, std::vector<uint8_t>& src, uint32_t& h, std::vector<std::pair<uint32_t, uint32_t>>& at) {
    uint32_t x = 1, y = 0, rowH = 0;
    at.clear();
    for (auto& g : f.g) {
        if (x + g.w > w) x = 1, y += rowH, rowH = 0;
        at.emplace_back(x, y);
        x += g.w, rowH = (std::max)(rowH, (uint32_t)g.h);
    }
    h = y + rowH;
    src.assign((size_t)w * h * 4, 0);
    for (size_t i = 0; i < f.g.size(); ++i)
        for (int yy = 0; yy < f.g[i].h; ++yy)
            for (int xx = 0; xx < f.g[i].w; ++xx) {
                const int l = f.Px(f.g[i].x + xx, f.g[i].y + yy);
                uint8_t* t = &src[((size_t)(at[i].second + yy) * w + at[i].first + xx) * 4];
                t[0] = t[1] = t[2] = (uint8_t)tr::kLevC[l], t[3] = (uint8_t)tr::kLevA[l];
            }
}

// text_redraw_simoleon: one font redrawn at scale s with the Simoleon off and on. With it on, code 0x24 must be drawn as
// the Simoleon (expect true) or left alone (false: a real '$', or no Simoleon in the outline font), and the two twins may
// differ only in the texels of the 0x24 cell; off, '$' must be among the glyphs kept as scaled bitmaps (Western fonts).
// want: a text the on run's Simoleon note must contain
static bool SimoleonCheck(const std::vector<tr::Font>& fonts, const char* name, float s, bool expect, const wchar_t* pngDir,
                          const char* want = nullptr) {
    const tr::Font* f = nullptr;
    for (auto& x : fonts)
        if (x.name == name) f = &x;
    if (!f) return printf("simoleon: %s not in the archive -> FAIL\n", name), false;
    const uint32_t w = 1018;
    uint32_t h = 0;
    std::vector<std::pair<uint32_t, uint32_t>> at;
    std::vector<uint8_t> src;
    Pack(*f, w, src, h, at);
    size_t di = f->g.size();
    for (size_t i = 0; i < f->g.size(); ++i)
        if (f->g[i].ch == 0x24) di = i;
    if (di == f->g.size()) return printf("simoleon: %s has no code 0x24 -> FAIL\n", name), false;
    uint32_t W = 0, H = 0;
    std::vector<uint8_t> off = Nearest(src, w, h, s, W, H), on = off;
    tr::Report r0, r1;
    std::string e0, e1;
    if (!tr::Redraw(fonts, src.data(), w, w, h, s, 0.15f, off, r0, e0, false) ||
        !tr::Redraw(fonts, src.data(), w, w, h, s, 0.15f, on, r1, e1, true))
        return printf("simoleon: %s at %gx: %s%s -> FAIL\n", name, s, e0.c_str(), e1.c_str()), false;
    // the 0x24 cell in twin texels (fractional scales: every texel the cell touches)
    const tr::Glyph& g = f->g[di];
    const uint32_t cx0 = (uint32_t)floorf(at[di].first * s), cy0 = (uint32_t)floorf(at[di].second * s);
    const uint32_t cx1 = (uint32_t)ceilf((at[di].first + g.w) * s), cy1 = (uint32_t)ceilf((at[di].second + g.h) * s);
    size_t inCell = 0, outside = 0;
    for (uint32_t y = 0; y < H; ++y)
        for (uint32_t x = 0; x < W; ++x)
            if (memcmp(&off[((size_t)y * W + x) * 4], &on[((size_t)y * W + x) * 4], 4)) {
                if (x >= cx0 && x < cx1 && y >= cy0 && y < cy1) ++inCell;
                else ++outside;
            }
    const bool keptOff = r0.kept.find('$') != std::string::npos, keptOn = r1.kept.find('$') != std::string::npos;
    bool ok = r0.simoleon.empty() && !r0.simoleonDrawn && r1.simoleonDrawn == expect && outside == 0;
    if (expect) ok = ok && inCell > 0 && !keptOn && r1.redrawn == r0.redrawn + (keptOff ? 1 : 0) && keptOff;
    else ok = ok && inCell == 0 && keptOn == keptOff;
    // drawn, its ink must stay inside the cell (squeezed back by at most 1 px, not cut off)
    const bool squeezed = r1.fitted.find('$') != std::string::npos, cut = r1.clipped.find('$') != std::string::npos;
    if (expect) ok = ok && !cut;
    if (want) ok = ok && r1.simoleon.find(want) != std::string::npos;  // the log's reason
    if (pngDir) {
        wchar_t fn[MAX_PATH];
        const char* base = strrchr(name, '\\');
        swprintf(fn, MAX_PATH, L"%s\\%hs_%g_simoleon.png", pngDir, base ? base + 1 : name, s);
        SavePng(on, W, H, fn);
    }
    printf("simoleon: %s at %gx: %s; off: '$' %s, on: '$' %s%s; texels changed %zu in its cell, %zu elsewhere -> %s\n", name, s,
           r1.simoleon.c_str(), keptOff ? "kept as bitmap" : "redrawn", keptOn ? "kept as bitmap" : "redrawn",
           cut ? " (ink cut off at the cell)" : squeezed ? " (fitted into its cell)" : "", inCell, outside, ok ? "ok" : "FAIL");
    return ok;
}

// the ink of a twin per atlas texel (coverage summed, divided by the scale squared)
static double InkPerTexel(const std::vector<uint8_t>& px, float s) {
    double sum = 0;
    for (size_t i = 3; i < px.size(); i += 4) sum += tr::TexelCoverage(px[i]);
    return sum / (s * s);
}

int wmain(int argc, wchar_t** argv) {
    {  // the vendored outline font: <this exe's folder>\..\fonts\comic.ttf (the source folder's fonts\ when run from out\)
        wchar_t exe[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring dir = exe;
        dir.resize(dir.find_last_of(L"\\/") + 1);
        tr::SetFontFile(dir + L"..\\fonts\\comic.ttf");
    }
    if ((argc == 3 || argc == 4) && !wcscmp(argv[2], L"selftest")) {
        std::vector<tr::Font> fonts;
        std::string err;
        if (!tr::LoadFonts(argv[1], fonts, err)) return printf("fonts: %s\n", err.c_str()), 1;
        // the small label font and the big ones (message boxes, headings: atlases only 5-10x as wide as high)
        bool all = true;
        // and the 48 pt "Pause" font (16 letters, a 248 px wide sheet, the advance in the first metric field)
        for (const char* name : {"Fonts\\variablesans_08.ffn", "Fonts\\variablesans_16.ffn", "Fonts\\variablesans_18.ffn",
                                 "Fonts\\variablesans_20.ffn", "Fonts\\variablesans_48.ffn"}) {
        const tr::Font* f = nullptr;
        for (auto& x : fonts)
            if (x.name == name) f = &x;
        if (!f) {
            printf("selftest: %s not in the archive -> FAIL\n", name);
            all = false;
            continue;
        }
        const uint32_t w = 1018;
        uint32_t h = 0;
        std::vector<std::pair<uint32_t, uint32_t>> at;
        std::vector<uint8_t> src;
        Pack(*f, w, src, h, at);
        // 3x, then two fractional scales, which must find and redraw the same glyphs. 3.001x goes through the fractional
        // path at almost 3x: same ink per atlas texel within 1%. 2.8125x within 6% (GDI+ draws the outline somewhat
        // lighter below about 2.9x, whole 2x too: 0.98 of 3x for the small font)
        double ink3 = 0;
        for (float s : {3.0f, 3.001f, 2.8125f}) {
            uint32_t W = 0, H = 0;
            std::vector<uint8_t> px = Nearest(src, w, h, s, W, H);
            tr::Report rep;
            if (!tr::Redraw(fonts, src.data(), w, w, h, s, 0.15f, px, rep, err)) {
                printf("selftest: %s at %gx: %s -> FAIL\n", name, s, err.c_str());
                all = false;
                continue;
            }
            const double ink = InkPerTexel(px, s);
            if (s == 3.0f) ink3 = ink;
            // the outline must come from the vendored file, not from the font installed in Windows
            bool ok = rep.font == f->name && rep.matched == (int)f->g.size() &&
                      rep.redrawn >= (f->g.size() > 100 ? 200 : (int)f->g.size()) &&
                      rep.outline == "vendored comic.ttf";
            char inkNote[64] = "";
            if (s != 3.0f) {
                ok = ok && ink3 > 0 && fabs(ink / ink3 - 1) < (s < 3.0f ? 0.06 : 0.01);
                snprintf(inkNote, sizeof inkNote, ", ink %.3f of 3x's", ink3 > 0 ? ink / ink3 : 0.0);
            }
            if (argc == 4) {
                wchar_t fn[MAX_PATH];
                const char* base = strrchr(name, '\\');
                swprintf(fn, MAX_PATH, L"%s\\%hs_%g.png", argv[3], base ? base + 1 : name, s);
                if (!SavePng(px, W, H, fn)) printf("selftest: %ls not written\n", fn);
            }
            printf("selftest: %s (%ux%u) at %gx (%ux%u), outline from %s, %d of %d glyphs found, %d redrawn%s, %.0f ms -> %s\n",
                   rep.font.c_str(), w, h, s, W, H, rep.outline.c_str(), rep.matched, (int)f->g.size(), rep.redrawn, inkNote, rep.ms,
                   ok ? "ok" : "FAIL");
            all = all && ok;
        }
        }
        // text_redraw_simoleon: the vendored font's Simoleon (U+E000) replaces the game's '$' bitmap in the Western and
        // Polish fonts (whole and fractional scales); the Russian fonts' real '$' stays the Comic Sans '$'
        const wchar_t* dir = argc == 4 ? argv[3] : nullptr;
        for (const char* name : {"Fonts\\variablesans_07.ffn", "Fonts\\variablesans_08.ffn", "Fonts\\variablesans_12.ffn",
                                 "Fonts\\variablesans_16.ffn", "Fonts\\variablesans_20.ffn", "Fonts\\Polish\\variablesans_18.ffn"})
            all = SimoleonCheck(fonts, name, 3.0f, true, dir) && all;
        all = SimoleonCheck(fonts, "Fonts\\variablesans_20.ffn", 2.0f, true, dir) && all;
        all = SimoleonCheck(fonts, "Fonts\\variablesans_20.ffn", 2.8125f, true, dir) && all;
        all = SimoleonCheck(fonts, "Fonts\\Russian\\variablesans_20.ffn", 3.0f, false, dir) && all;
        return all ? 0 : 1;
    }
    // the Simoleon with the Comic Sans MS installed in Windows (no U+E000 there): 0x24 must be left alone
    if (argc == 3 && !wcscmp(argv[2], L"simoleon-installed")) {
        tr::SetFontFile(L"");
        std::vector<tr::Font> fonts;
        std::string err, src;
        if (!tr::LoadFonts(argv[1], fonts, err)) return printf("fonts: %s\n", err.c_str()), 1;
        if (!tr::StartGdiplus() || !tr::OutlineFamily(src)) return printf("simoleon-installed: skipped (%s)\n", src.c_str()), 0;
        printf("simoleon-installed: outline from %s\n", src.c_str());
        return SimoleonCheck(fonts, "Fonts\\variablesans_20.ffn", 3.0f, false, nullptr, "has no Simoleon") ? 0 : 1;
    }
    if (argc < 7) {
        printf("usage: trtest <far> <atlas.bin> <w> <h> <scale> <out.png> [gate]\n");
        return 2;
    }
    const uint32_t w = _wtoi(argv[3]), h = _wtoi(argv[4]);
    const float k = (float)_wtof(argv[5]);
    const float gate = argc > 7 ? (float)_wtof(argv[7]) : 0.15f;
    std::vector<tr::Font> fonts;
    std::string err;
    if (!tr::LoadFonts(argv[1], fonts, err)) return printf("fonts: %s\n", err.c_str()), 1;
    printf("%zu fonts loaded\n", fonts.size());
    FILE* fp = nullptr;
    if (_wfopen_s(&fp, argv[2], L"rb") || !fp) return printf("atlas not found\n"), 1;
    std::vector<uint8_t> src((size_t)w * h * 4);
    size_t got = fread(src.data(), 1, src.size(), fp);
    fclose(fp);
    if (got != src.size()) return printf("atlas: %zu of %zu bytes\n", got, src.size()), 1;
    uint32_t W = 0, H = 0;
    std::vector<uint8_t> px = Nearest(src, w, h, k, W, H);
    tr::Report rep;
    if (!tr::Redraw(fonts, src.data(), w, w, h, k, gate, px, rep, err)) return printf("redraw: %s\n", err.c_str()), 1;
    printf("font %s: %d of %d glyphs found, %d redrawn, kept: %s; origin offsets A %.3f B %.3f px; %.0f ms\n", rep.font.c_str(),
           rep.matched, rep.glyphs, rep.redrawn, rep.kept.c_str(), rep.A, rep.B, rep.ms);
    if (!SavePng(px, W, H, argv[6])) return printf("PNG not written\n"), 1;
    return 0;
}
