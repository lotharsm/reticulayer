// trtest: self-tests of the text redraw (textredraw.h), the picture redraw (picredraw.h) and the catalog icons (catalog.h).
// usage: trtest <UIGraphics.far> selftest [png folder]: packs Fonts\variablesans_08/16/18/20/48.ffn as the game does and redraws
//        them at 3x, 3.001x and 2.8125x (1364x768 on a 4K screen: fractional scales), optionally saving each as PNG; then
//        the Simoleon (text_redraw_simoleon) off and on for several fonts and scales
//        (with the bundled Comic Relief; selftest-installed: the same with the installed Comic Sans MS)
//        trtest <UIGraphics.far> pictures <picture.bin> [png folder]: every picture of uipictures.txt is found and
//        redrawn at 3x and 2.8125x, changed ones are refused; picture.bin, .bin2, .bin3 and .bin4 get one each for
//        ovtest (width, height, texels, texels at 3x)
//        trtest <UIGraphics.far> catalog <picture.bin> [png folder]: every icon of caticons.h is found in the game's files
//        and drawn at 3x, a changed one is refused, one without a larger picture is enlarged, and the icons in the Downloads folder are tried the usual way
#include "catalog.h"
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
// the Simoleon (expect true) or left alone (false: a real '$'), and the two twins may
// differ only in the texels of the 0x24 cell; off, '$' must be among the glyphs kept as scaled bitmaps (Western fonts).
static bool SimoleonCheck(const std::vector<tr::Font>& fonts, const char* name, float s, bool expect, const wchar_t* pngDir) {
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

static bool PictureCheck(const wchar_t* farPath, const wchar_t* bin, const wchar_t* pngDir) {
    const ULONGLONG start = GetTickCount64();
    const auto& all = pr::Originals(farPath);
    printf("pictures: read in %llu ms\n", (unsigned long long)(GetTickCount64() - start));
    bool every = !all.empty();
    std::vector<std::pair<const pr::Pic*, std::vector<uint8_t>>> starts;  // the pictures of the game's start, drawn
    if (!every) printf("pictures: no shapes in this program -> FAIL\n");
    const auto res = tr::Resource(L"UI_PICTURES");  // cut short anywhere: refused, not half read
    for (DWORD n = 0; n < res.second; n += 1 + res.second / 50)
        if (!pr::Inflate((const uint8_t*)res.first, n).empty()) every = false, printf("pictures: %u of %u bytes unpacked -> FAIL\n", n, res.second);
    for (size_t i = 0; i < all.size(); ++i)  // a file whose rows end early: the game shows its colour 0 there
        if (strstr(pr::Pics()[i].name, "BuyVOne") && (all[i].empty() || all[i][127] != 0x626293))
            every = false, printf("pictures: %s: the end of a short row -> FAIL\n", pr::Pics()[i].name);
    for (size_t i = 0; i < all.size(); ++i) {
        const pr::Pic& p = pr::Pics()[i];
        if (all[i].empty()) {
            printf("pictures: %s not in the archive, or another file -> FAIL\n", p.name);
            every = false;
            continue;
        }
        // as the game uploads it: blue first, the colour key as nothing
        std::vector<uint8_t> up = pr::Texels(all[i], true), px, frac;
        std::string note;
        const pr::Pic* const hit = pr::Find(farPath, up.data(), p.w, p.h, true, note);
        bool ok = hit && !strcmp(hit->shapes, p.shapes) &&  // (two pictures of bars are nearly alike: one drawing)
                  pr::RowFits(farPath, &up[(size_t)(p.h / 4) * p.w * 4], p.w, p.h, true);
        std::vector<uint8_t> green(p.w * 4, 255);  // some other image
        for (size_t t = 0; t < green.size(); t += 2) green[t] = 0;
        ok = ok && !pr::RowFits(farPath, green.data(), p.w, p.h, true);
        std::vector<uint8_t> five = up, other = up;  // colours cut to 5 bits: still it; one texel changed: not it
        for (size_t t = 0; t < five.size(); ++t)
            if (t % 4 != 3) five[t] &= 0xf8;
        ok = ok && pr::Find(farPath, five.data(), p.w, p.h, true, note) == &p;
        // as the game cuts them: found, unless hardly a colour is cut; some other image: not
        ok = ok && pr::Cut(all[i], pr::Texels(all[i], false, 0xf8fcf8), false) == 0xf8fcf8 && pr::Texels(all[i], true, pr::Cut(all[i], up, true)) == up &&
             pr::Texels(all[i], true, pr::Cut(all[i], five, true)) == five;
        other[other.size() / 2] ^= 0x40;
        ok = ok && !pr::Find(farPath, other.data(), p.w, p.h, true, note) && !note.empty() && !pr::Cut(all[i], other, true);
        int id = 0, size = 0;
        std::vector<uint8_t> square = up;  // a sprite in a square image, the rows below it empty: still it; not empty: not it
        if (pr::IsSprite(p, id, size)) {
            square.resize((size_t)p.w * std::max(p.w, p.h) * 4);
            ok = ok && (p.h > p.w || (pr::HasSize(p.w, p.w) && pr::RowFits(farPath, &square[(size_t)(p.w / 4) * p.w * 4], p.w, p.w, true) &&
                 pr::Find(farPath, square.data(), p.w, p.w, true, note) == &p));
            std::vector<uint8_t> full = square;
            full.back() = 255;
            ok = ok && (p.h >= p.w || !pr::Find(farPath, full.data(), p.w, p.w, true, note));
            std::vector<uint8_t> clear = up;  // its light colours as transparency: still it
            for (size_t t = 0; t < clear.size(); t += 4) {
                const uint8_t least = clear[t + 3] ? std::min({clear[t], clear[t + 1], clear[t + 2]}) : 0;
                for (int e = 0; e < 4; ++e) clear[t + e] -= least;
            }
            ok = ok && pr::Find(farPath, clear.data(), p.w, p.h, true, note) == &p;
        }
        // the mean difference includes the outline of keyed pictures (hard in the file, smooth here): a wide limit; the
        // logos leave out the piece of the bar around them, and small symbols are mostly outline; so are the thin line
        // drawings of the message boxes; most of the catalog's and the camera's symbols are all outline
        const bool box = strstr(p.name, ".iff\\") || strstr(p.name, "Popup") || strstr(p.name, "Dialog");
        const bool fine = strstr(p.name, "\\Catalog\\") || strstr(p.name, "\\Buttons\\cam");
        const float limit = fine ? 40.0f : strstr(p.name, "TheSimsLogo") || p.h <= 26 || box ? 28.0f : 15.0f;
        float err = 0, err2 = 0;
        const ULONGLONG t0 = GetTickCount64();
        ok = ok && pr::Draw(p, up.data(), true, 3, px, &err) && px.size() == (size_t)p.w * p.h * 36 && err < limit;
        const ULONGLONG ms = GetTickCount64() - t0;
        if (ok && pr::AtStart(p)) starts.push_back({&p, px});
        if (ok && *p.shapes == '@') {  // drawn as another picture, smaller: the difference from its own file, both on white
            double off = 0;
            for (int i = 0; i < p.w * p.h * 3; ++i) {
                const int x = i / 3 % p.w, y = i / 3 / p.w, e = i % 3;
                int sum = 0;
                for (int s = 0; s < 9; ++s) {
                    const uint8_t* q = &px[((size_t)(y * 3 + s / 3) * p.w * 3 + x * 3 + s % 3) * 4];
                    sum += q[e] + 255 - q[3];
                }
                off += fabs(sum / 9.0 - (up[(size_t)i / 3 * 4 + e] + 255 - up[(size_t)i / 3 * 4 + 3]));
            }
            err = (float)(off / (p.w * p.h * 3));
        }
        ok = ok && pr::Draw(p, up.data(), true, 2.8125f, frac, &err2) && frac.size() == (size_t)tr::Scaled(p.w, 2.8125f) * tr::Scaled(p.h, 2.8125f) * 4;
        if (const char* mark = strchr(p.shapes, '#')) {  // its thin edge: every button state covers more with it (or is empty)
            const std::string bare(p.shapes, mark);
            pr::Pic q = p;
            q.shapes = bare.c_str();
            std::vector<uint8_t> without;
            std::vector<long long> more(p.nx), ink(p.nx);
            ok = ok && pr::Draw(q, up.data(), true, 3, without, &err2);
            for (size_t t = 0; ok && t < px.size() / 4; ++t) {
                const size_t state = t % (p.w * 3) / (p.w / p.nx * 3);
                more[state] += px[t * 4 + 3] - without[t * 4 + 3];
                ink[state] += px[t * 4 + 3];
            }
            for (int c = 0; c < p.nx; ++c) ok = ok && (more[c] > 0 || !ink[c]);
        }
        // premultiplied: no channel above the alpha
        for (size_t t = 0; ok && t < px.size(); t += 4) ok = px[t] <= px[t + 3] && px[t + 1] <= px[t + 3] && px[t + 2] <= px[t + 3];
        printf("pictures: %s %ux%u: %.1f of 255 from the file at 1x, %llu ms at 3x -> %s\n", p.name, p.w, p.h, err, (unsigned long long)ms,
               ok ? "ok" : "FAIL");
        every = every && ok;
        if (pngDir) {
            Gdiplus::Bitmap bm(p.w * 3, p.h * 3, p.w * 12, PixelFormat32bppPARGB, px.data());
            std::wstring fn = std::wstring(pngDir) + L"\\";
            for (const char* c = strrchr(p.name, '\\') + 1; *c; ++c) fn += (wchar_t)*c;
            CLSID png;
            if (!PngClsid(&png) || bm.Save((fn + L".png").c_str(), &png) != Gdiplus::Ok) printf("pictures: %ls.png not written\n", fn.c_str());
        }
        const bool bar = !strcmp(p.name, "NghUI\\banner_neighborhood.bmp");  // a second one, as wide as a font atlas
        const bool bubble = !strcmp(p.name, "Sprites.iff\\102-0");           // a third, less high than its image
        const bool laid = pr::Over(p);                                      // a fourth, only parts of it
        if (ok && (bar || bubble || laid || !strcmp(p.name, "cpanel\\Buttons\\Speed1.bmp"))) {
            FILE* f = nullptr;
            const uint32_t wh[2] = {p.w, bubble ? p.w : p.h};
            const std::wstring fn = std::wstring(bin) + (bar ? L"2" : bubble ? L"3" : laid ? L"4" : L"");
            px.resize(square.size() * 9);
            if (_wfopen_s(&f, fn.c_str(), L"wb") || !f) return printf("pictures: %ls not written -> FAIL\n", fn.c_str()), false;
            fwrite(wh, 4, 2, f);
            fwrite(square.data(), 1, square.size(), f);
            fwrite(px.data(), 1, px.size(), f);
            fclose(f);
        }
    }
    // those on the threads: the same; one called off is left alone
    std::vector<std::shared_ptr<ct::Job>> jobs;
    const ULONGLONG t1 = GetTickCount64();
    for (auto& s : starts) {
        jobs.push_back(std::make_shared<ct::Job>());
        ct::Job& j = *jobs.back();
        j.pic = s.first, j.src = pr::Texels(all[s.first - pr::Pics().data()], true), j.sc = 3;
        if (jobs.size() == 1) j.state = 2;
        ct::Post(jobs.back());
    }
    bool same = starts.size() > 300;
    for (size_t i = 0; i < jobs.size(); ++i) {
        for (int k = 0; k < 60000 && !jobs[i]->state; ++k) Sleep(1);
        same = same && (i ? jobs[i]->state == 1 && jobs[i]->px == starts[i].second : jobs[i]->px.empty());
    }
    printf("pictures: %d of the game's start on the threads in %llu ms -> %s\n", (int)jobs.size(), (unsigned long long)(GetTickCount64() - t1), same ? "ok" : "FAIL");
    return every && same;
}

// as the threads do it, one after the other
static bool DrawIcon(ct::Files& files, const uint8_t* src, bool bgr, float sc, std::vector<uint8_t>& px, std::string& note) {
    int r = ct::Known(files, src, bgr, sc, px, note);
    for (size_t next = 0; !r;) {
        r = ct::Own(files, src, bgr, sc, px, note, next);
        if (!r) files.ReadNext();
    }
    return r == 1;
}

static bool CatalogCheck(const std::wstring& farPath, const wchar_t* bin, const wchar_t* pngDir) {
    ct::Files files;
    files.game = farPath.substr(0, farPath.rfind(L"UIGraphics\\"));
    bool every = true;
    std::vector<uint8_t> up, px, other, changed;
    std::string note;
    const ULONGLONG start = GetTickCount64();
    int n = 0, good = 0;
    for (auto& k : ct::kIcons) {
        const std::string name = ct::FileOf(k);
        const ct::File& f = files.Get(std::wstring(name.begin(), name.end()));
        const auto it = f.bmp.find(k.id);
        bool ok = it != f.bmp.end() && ct::Files::Upload(it->second, up);
        ok = ok && ct::Near(k.sig, ct::Signature(up.data(), true)) && DrawIcon(files, up.data(), true, 3, px, note) && px.size() == up.size() * 9;
        // averaged per texel it must give the icon again
        double off = 0;
        for (size_t i = 0; ok && i < up.size(); ++i) {
            const size_t x = i / 4 % 74, y = i / 4 / 74;
            int sum = 0;
            for (size_t s = 0; s < 9; ++s) sum += px[((y * 3 + s / 3) * 222 + x * 3 + s % 3) * 4 + i % 4];
            off += fabs(sum / 9.0 - up[i]);
        }
        off /= up.size();
        // (those over the plain background show another look of the object)
        ok = ok && (strchr(k.how, 'o') || off < 8);
        if (!ok || pngDir) printf("catalog: %d %s %d: %.1f of 255 from the icon at 1x (%s) -> %s\n", n, name.c_str(), k.id, off, note.c_str(), ok ? "ok" : "FAIL");
        good += ok;
        if (ok && pngDir) {
            other.resize(px.size() * 2);  // the icon's texels above, the drawing below
            for (size_t i = 0; i < px.size(); ++i) other[i] = up[(i / 888 / 3 * 74 + i % 888 / 12) * 4 + i % 4], other[px.size() + i] = px[i];
            Gdiplus::Bitmap bm(222, 222, 888, PixelFormat32bppARGB, other.data());
            CLSID png;
            if (!PngClsid(&png) || bm.Save((std::wstring(pngDir) + L"\\" + std::to_wstring(n) + L".png").c_str(), &png) != Gdiplus::Ok)
                printf("catalog: png not written\n");
        }
        ++n;
        if (strcmp(name.c_str(), "GameData\\floors.iff") || k.id != 8) continue;
        // one icon more closely: red first gives the same, a fractional scale its size, and a changed icon stays as it is
        other = up;
        for (size_t t = 0; t < other.size(); t += 4) std::swap(other[t], other[t + 2]);
        std::vector<uint8_t> red;
        ok = DrawIcon(files, other.data(), false, 3, red, note) && red.size() == px.size();
        for (size_t t = 0; ok && t < px.size(); t += 4) ok = px[t] == red[t + 2] && px[t + 1] == red[t + 1] && px[t + 2] == red[t] && px[t + 3] == 255;
        ok = ok && DrawIcon(files, up.data(), true, 2.8125f, red, note) && red.size() == (size_t)tr::Scaled(74, 2.8125f) * tr::Scaled(37, 2.8125f) * 4;
        changed = up;
        changed[changed.size() / 2] ^= 0x40;
        ok = ok && !DrawIcon(files, changed.data(), true, 3, red, note) && !note.empty();
        printf("catalog: red first, 2.8125x, a changed icon refused -> %s\n", ok ? "ok" : "FAIL");
        every = every && ok;
        FILE* o = nullptr;  // for ovtest
        const uint32_t wh[2] = {74, 37};
        if (_wfopen_s(&o, bin, L"wb") || !o) return printf("catalog: %ls not written -> FAIL\n", bin), false;
        fwrite(wh, 4, 2, o);
        fwrite(up.data(), 1, up.size(), o);
        fwrite(px.data(), 1, px.size(), o);
        fclose(o);
    }
    every = every && good == n;
    printf("catalog: %d of %d icons drawn in %llu ms -> %s\n", good, n, (unsigned long long)(GetTickCount64() - start), good == n ? "ok" : "FAIL");
    // the same through the thread, an unknown icon first: it waits until Own has read its folders, the known one not
    auto unknown = std::make_shared<ct::Job>(), known = std::make_shared<ct::Job>();
    unknown->game = known->game = files.game, unknown->sc = known->sc = 3, known->src = up, unknown->src = changed;
    ct::Post(unknown), ct::Post(known);
    for (int i = 0; i < 6000 && (!unknown->state || !known->state); ++i) Sleep(10);
    ct::Sharpen(changed.data(), true, 3, other);  // (in no file: enlarged)
    bool thread = known->state == 1 && known->px == px && unknown->state == 1 && unknown->px == other;
    // a page of them at once
    std::vector<std::shared_ptr<ct::Job>> page;
    for (size_t i = 0; i < 20; ++i) {
        const ct::Icon& k = ct::kIcons[i * 7 + 300];
        const std::string name = ct::FileOf(k);
        page.push_back(std::make_shared<ct::Job>());
        page[i]->game = files.game, page[i]->sc = 3;
        thread = ct::Files::Upload(files.Get(std::wstring(name.begin(), name.end())).bmp.at(k.id), page[i]->src) && thread;
    }
    const ULONGLONG tp = GetTickCount64();
    for (auto& j : page) ct::Post(j);
    for (auto& j : page)
        for (int i = 0; i < 6000 && !j->state; ++i) Sleep(1);
    const ULONGLONG took = GetTickCount64() - tp;
    for (auto& j : page) thread = thread && j->state == 1 && DrawIcon(files, j->src.data(), true, 3, px, note) && px == j->px;
    printf("catalog: 20 icons at once in %llu ms\n", (unsigned long long)took);
    printf("catalog: through the thread (%s; %s) -> %s\n", known->note.c_str(), unknown->note.c_str(), thread ? "ok" : "FAIL");
    every = every && thread;
    // the usual way also finds direction 4: the game's own beds, where caticons.h says they lie
    int beds = 0;
    for (auto& k : ct::kIcons) {
        if (strcmp(k.how, "d4")) continue;
        const std::string name = ct::FileOf(k);
        const ct::File& f = files.Get(std::wstring(name.begin(), name.end()));
        ct::How how;
        ct::Spot at;
        beds += ct::Files::Upload(f.bmp.at(k.id), up) && ct::Usual(f, k.id, up.data(), true, how, at) &&
                fabsf(at.z - k.z) < 0.01f && fabsf(at.x - k.x) < 1 && fabsf(at.y - k.y) < 1;
    }
    printf("catalog: %d icons seen from direction 4 found the usual way -> %s\n", beds, beds >= 12 ? "ok" : "FAIL");
    every = every && beds >= 12;
    // the folders searched as later packs
    bool packs = true;
    for (auto name : {L"ExpansionPack8", L"expansionpack9", L"ExpansionPack12"}) packs = packs && ct::Files::LaterPack(name);
    for (auto name : {L"ExpansionPack", L"ExpansionPack7", L"ExpansionPack8 old", L"ExpansionPack-9", L"ExpansionShared"})
        packs = packs && !ct::Files::LaterPack(name);
    printf("catalog: folders of later packs -> %s\n", packs ? "ok" : "FAIL");
    every = every && packs;
    // the game's own Downloads folder as if it held unknown objects, and The Sims: Seasons if it is installed
    const ULONGLONG t0 = GetTickCount64();
    int fit[2] = {}, all[2] = {};
    for (auto& k : files.own) {
        const bool seasons = !k.file.compare(0, 15, L"ExpansionPack8\\");
        ++all[seasons];
        files.Fit(k);
        fit[seasons] += k.fits == 1;
    }
    const bool usual = (all[0] < 60 || fit[0] >= 45) && fit[1] >= all[1] * 3 / 4;  // (fewer than 60: some were removed)
    printf("catalog: %d of the %d icons in Downloads and %d of the %d of Seasons fit the usual way, %llu ms -> %s\n", fit[0],
           all[0], fit[1], all[1], (unsigned long long)(GetTickCount64() - t0), usual ? "ok" : "FAIL");
    // the same prepared by the threads: every result equal, and a page of those icons drawn as one by one
    ct::Prepare(files.game);
    ct::Queue& q = ct::TheQueue();
    for (int i = 0; i < 6000 && q.ahead; ++i) Sleep(10);
    bool ready = !q.ahead && q.ready.size() == files.own.size();
    page.clear();
    for (size_t i = 0; ready && i < q.ready.size(); ++i) {
        const ct::Files::Found &a = q.ready[i], &b = files.own[i];
        ready = a.file == b.file && a.id == b.id && a.fits == b.fits && a.how.dir == b.how.dir && a.how.state == b.how.state &&
                !memcmp(&a.at, &b.at, sizeof a.at);
        if (i % 7 || page.size() == 20) continue;
        page.push_back(std::make_shared<ct::Job>());
        page.back()->game = files.game, page.back()->sc = 3;
        ready = ready && ct::Files::Upload(files.Get(b.file).bmp.at(b.id), page.back()->src);
    }
    const ULONGLONG t1 = GetTickCount64();
    for (auto& j : page) ct::Post(j);
    for (auto& j : page)
        for (int i = 0; i < 6000 && !j->state; ++i) Sleep(1);
    const ULONGLONG t2 = GetTickCount64();
    for (auto& j : page) {
        if (!DrawIcon(files, j->src.data(), true, 3, px, note)) ct::Sharpen(j->src.data(), true, 3, px);
        ready = ready && j->state == 1 && px == j->px;
    }
    printf("catalog: %d icons prepared, %d of them at once in %llu ms -> %s\n", (int)q.ready.size(), (int)page.size(),
           (unsigned long long)(t2 - t1), ready ? "ok" : "FAIL");
    // no larger picture (the red pet bowl): enlarged, at whole and fractional scales, either colour first; shrunk again it
    // is the icon, and no colour is outside those of the texels around
    bool sharp = ct::Files::Upload(files.Get(L"ExpansionPack5\\ExpansionPack5.far|PetFoodBowl.iff").bmp.at(2000), up) &&
                  !DrawIcon(files, up.data(), true, 3, px, note);
    other = up;
    for (size_t i = 0; i < other.size(); i += 4) std::swap(other[i], other[i + 2]);
    double worst = 0;
    for (float sc : {1.5f, 2.8125f, 3.0f, 4.0f}) {
        const int W = (int)tr::Scaled(74, sc), H = (int)tr::Scaled(37, sc);
        ct::Sharpen(up.data(), true, sc, px), ct::Sharpen(other.data(), false, sc, changed);
        sharp = sharp && px.size() == (size_t)W * H * 4 && changed.size() == px.size();
        ct::Image s;
        s.w = W, s.h = H, s.d.assign(px.begin(), px.end());
        const std::vector<float> back = ct::Place(s, 74.0f / W, 37.0f / H, 0, 0, 74, 37);
        double off = 0;
        for (size_t i = 0; i < up.size(); ++i) off += fabs(back[i] - up[i]) / up.size();
        worst = std::max(worst, off);
        for (int i = 0; sharp && i < W * H * 4; ++i) {
            const int x = i / 4 % W, y = i / 4 / W, cell = x + 0.5f >= W / 2.0f;
            const float u = (x + 0.5f) * 74 / W - 0.5f, v = (y + 0.5f) * 37 / H - 0.5f;
            int lo = 255, hi = 0;
            for (int k = 0; k < 4; ++k) {
                const int tx = std::min(std::max((int)floorf(u) + (k & 1), cell * 37), cell * 37 + 36);
                const int ty = std::min(std::max((int)floorf(v) + (k >> 1), 0), 36), c = up[(ty * 74 + tx) * 4 + i % 4];
                lo = std::min(lo, c), hi = std::max(hi, c);
            }
            sharp = px[i] >= lo && px[i] <= hi && abs(px[i] - changed[i % 4 == 3 ? i : i / 4 * 4 + 2 - i % 4]) <= 1;
        }
    }
    sharp = sharp && worst < 1.5;
    printf("catalog: without a larger picture: enlarged, %.2f of 255 from the icon at 1x -> %s\n", worst, sharp ? "ok" : "FAIL");
    return every && usual && ready && sharp;
}

int wmain(int argc, wchar_t** argv) {
    const bool installed = argc >= 3 && !wcscmp(argv[2], L"selftest-installed");
    if ((argc == 3 || argc == 4) && (installed || !wcscmp(argv[2], L"selftest"))) {
        std::vector<tr::Font> fonts;
        std::string err, src;
        if (!tr::LoadFonts(argv[1], fonts, err)) return printf("fonts: %s\n", err.c_str()), 1;
        tr::g_bundledOnly = !installed;
        if (!tr::StartGdiplus() || !tr::OutlineFamily(src) || (installed && src != "installed Comic Sans MS"))
            return printf("%ls: %s (%s)\n", argv[2], installed ? "skipped" : "FAIL", src.c_str()), installed ? 0 : 1;
        bool all = true;
        // the small label font and the big ones (message boxes, headings: atlases only 5-10x as wide as high) and the
        // 48 pt "Pause" font (16 letters, a 248 px wide sheet, the advance in the first metric field)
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
        // 3x, then two fractional scales, which must find and redraw the same glyphs. 3.001x (cells between the texels) is
        // almost 3x: same ink per atlas texel within 1%. 2.8125x within 6% (GDI+ draws the outline somewhat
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
            // the outline must come from the font under test; no letter cut off
            bool ok = rep.font == f->name && rep.matched == (int)f->g.size() &&
                      rep.redrawn >= (f->g.size() > 100 ? 200 : (int)f->g.size()) &&
                      rep.outline == (installed ? "installed Comic Sans MS" : "bundled Comic Relief") && rep.clipped.empty();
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
            printf("selftest: %s (%ux%u) at %gx (%ux%u), outline from %s, %d of %d glyphs found, %d redrawn%s, kept %s, cut off %s, %.0f ms -> %s\n",
                   rep.font.c_str(), w, h, s, W, H, rep.outline.c_str(), rep.matched, (int)f->g.size(), rep.redrawn, inkNote,
                   rep.kept.empty() ? "none" : rep.kept.c_str(), rep.clipped.empty() ? "none" : rep.clipped.c_str(), rep.ms,
                   ok ? "ok" : "FAIL");
            all = all && ok;
        }
        }
        // text_redraw_simoleon: the Simoleon replaces the game's '$' bitmap in the Western and
        // Polish fonts (whole and fractional scales); the Russian fonts' real '$' stays a '$'
        const wchar_t* dir = argc == 4 ? argv[3] : nullptr;
        for (const char* name : {"Fonts\\variablesans_07.ffn", "Fonts\\variablesans_08.ffn", "Fonts\\variablesans_12.ffn",
                                 "Fonts\\variablesans_16.ffn", "Fonts\\variablesans_20.ffn", "Fonts\\Polish\\variablesans_18.ffn"})
            all = SimoleonCheck(fonts, name, 3.0f, true, dir) && all;
        all = SimoleonCheck(fonts, "Fonts\\variablesans_20.ffn", 2.0f, true, dir) && all;
        all = SimoleonCheck(fonts, "Fonts\\variablesans_20.ffn", 2.8125f, true, dir) && all;
        all = SimoleonCheck(fonts, "Fonts\\Russian\\variablesans_20.ffn", 3.0f, false, dir) && all;
        return all ? 0 : 1;
    }
    if ((argc == 4 || argc == 5) && !wcscmp(argv[2], L"pictures")) {
        tr::StartGdiplus();
        return PictureCheck(argv[1], argv[3], argc == 5 ? argv[4] : nullptr) ? 0 : 1;
    }
    if ((argc == 4 || argc == 5) && !wcscmp(argv[2], L"catalog")) {
        tr::StartGdiplus();
        return CatalogCheck(argv[1], argv[3], argc == 5 ? argv[4] : nullptr) ? 0 : 1;
    }
    printf("usage: trtest <far> selftest | selftest-installed [png folder]\n"
               "       trtest <far> pictures | catalog <picture.bin> [png folder]\n");
    return 2;
}
