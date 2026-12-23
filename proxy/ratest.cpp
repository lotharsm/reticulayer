// ratest.cpp: the proxy's code patches (reticulayer_proxy.cpp): fast_sprites' check against the game's conversion, with
// a stand-in for it; the search for the patched code, on made-up code; res_1080_15x on a made-up mode list; native_res
// (its names, and both steps on this program itself); the output folder and manifest for a read-only game folder; the import slot in
// the original import table (EA's copy protection); the mouse cursors (cursors.h), with the game's files.
// Built by build.bat, run by test.bat.
#include "reticulayer_proxy.cpp"

// the game's conversion, stood in for: FastPix's result, with pixel g_refFlip changed
static int g_refCalls = 0, g_refFlip = -1;
static void __cdecl RefPix(void* sv, const WORD* wh, DWORD** outp, BYTE* opt) {
    ++g_refCalls;
    BYTE** s = static_cast<BYTE**>(sv);
    const bool key = *reinterpret_cast<BYTE**>(opt + 0x24) != nullptr;
    const DWORD* pal = reinterpret_cast<const DWORD*>(s[0] + 0xC);
    const WORD* src = *reinterpret_cast<WORD**>(s[0] + 0x40C) + *reinterpret_cast<DWORD*>(s[1] + 8);
    for (DWORD i = 0; i < (DWORD)wh[0] * wh[1]; ++i) (*outp)[i] = PixOne(pal[src[i] & 0xFF], src[i], key) ^ ((int)i == g_refFlip);
}

// the first kPixCheck sprites of each kind are checked, the rest not; a differing one gets the game's bytes and sends
// every later sprite to the game
static bool PixTest() {
    unsigned r = 777;
    auto rnd = [&] { return r = r * 1103515245 + 12345, r >> 8; };
    std::vector<BYTE> image(0x410);  // the palette at +0xC, the pixels' pointer at +0x40C
    DWORD* pal = reinterpret_cast<DWORD*>(image.data() + 0xC);
    for (int i = 0; i < 256; ++i) pal[i] = rnd() << 8 ^ rnd();
    pal[7] = 0xFFFF00FF;  // magenta: left out by the colour-key test at full alpha
    std::vector<WORD> px(48 * 40);
    for (WORD& v : px) v = (WORD)rnd();
    for (int i = 0; i < 40; ++i) px[i] = 0xFF07;
    *reinterpret_cast<WORD**>(image.data() + 0x40C) = px.data();
    BYTE part[12] = {};  // the part's first pixel (+8): 0
    BYTE* s[2] = {image.data(), part};
    const WORD wh[2] = {48, 40};
    DWORD vt[3] = {0, 0, 0x1234};  // the test object: the thunk in its vtable's slot 2, the test function at +4
    struct { DWORD* vt; DWORD fn; } test = {vt, 0x5678};
    BYTE optNo[0x28] = {}, optKey[0x28] = {};
    *reinterpret_cast<void**>(optKey + 0x24) = &test;
    g_pixOrig = (DWORD)(UINT_PTR)&RefPix, g_pixThunk = 0x1234, g_pixKey = 0x5678, g_fastPix = 1;
    std::vector<DWORD> out(px.size()), want[2] = {std::vector<DWORD>(px.size()), std::vector<DWORD>(px.size())};
    for (int k = 0; k < 2; ++k)
        for (size_t i = 0; i < px.size(); ++i) want[k][i] = PixOne(pal[px[i] & 0xFF], px[i], k != 0);
    int wrong = 0;
    auto run = [&](bool key) {
        DWORD* o = out.data();
        FastPix(s, wh, &o, key ? optKey : optNo);
    };
    for (int i = 0; i < 100; ++i) run(false), wrong += out != want[0];
    for (int i = 0; i < 100; ++i) run(true), wrong += out != want[1];
    const int checked = g_refCalls;  // kPixCheck of each kind
    g_refFlip = 5;
    g_refCalls = 0;
    g_pixChecks[0] = g_pixChecks[1] = 0;
    run(true);
    want[1][5] ^= 1;
    const bool firstGame = out == want[1] && g_pixBack == 1 && g_refCalls == 1;
    for (int i = 0; i < 3; ++i) run(false);
    want[0][5] ^= 1;
    const bool laterGame = out == want[0] && g_refCalls == 4 && g_pixBackCalls == 3;
    const bool ok = !wrong && checked == 2 * kPixCheck && firstGame && laterGame;
    printf("fast_sprites: %d of 200 sprites checked against the game's conversion, %d converted wrongly; a differing sprite: %s, later sprites: %s%s\n",
           checked, wrong, firstGame ? "the game's bytes" : "NOT the game's bytes", laterGame ? "to the game" : "NOT to the game",
           ok ? "" : " FAILED");
    return ok;
}

// writes pat at at, any byte ("??") as fill
static void PutCode(BYTE* at, const char* pat, BYTE fill) {
    for (const char* p = pat; *p;) {
        if (*p == ' ') {
            ++p;
            continue;
        }
        *at++ = *p == '?' ? fill : (BYTE)strtoul(std::string(p, 2).c_str(), nullptr, 16);
        p += 2;
    }
}

// CodeFind and CodeCalls on made-up code: a pattern once, twice, once again after a changed byte; "??" bytes free;
// a match at the very end; one call found by its target; malformed patterns found nowhere
static bool CodeTest() {
    std::vector<BYTE> code(1 << 16);
    unsigned r = 99;
    for (BYTE& b : code) b = (BYTE)((r = r * 1103515245 + 12345) >> 16);
    BYTE* t = code.data();
    const DWORD n = (DWORD)code.size();
    const DWORD keyLen = (DWORD)(strlen(kPixKey) + 1) / 3;
    const BYTE* at[2];
    bool ok = true;
    PutCode(t + 1000, kPixKey, 0);
    ok &= CodeFind(t, n, kPixKey, at) == 1 && at[0] == t + 1000;
    PutCode(t + 9000, kPixKey, 0);
    ok &= CodeFind(t, n, kPixKey, at) == 2 && at[0] == t + 1000 && at[1] == t + 9000;
    t[9005] ^= 1;
    ok &= CodeFind(t, n, kPixKey, at) == 1;
    PutCode(t + 20000, kPixThunk, 0x11);
    PutCode(t + 30000, kPixThunk, 0x22);
    ok &= CodeFind(t, n, kPixThunk, at) == 2 && at[0] == t + 20000 && at[1] == t + 30000;
    PutCode(t + n - keyLen, kPixKey, 0);
    ok &= CodeFind(t, n, kPixKey, at) == 2 && at[1] == t + n - keyLen;
    t[40000] = 0xE8;
    *reinterpret_cast<int32_t*>(t + 40001) = (int32_t)((t + 1000) - (t + 40005));
    const BYTE* call = nullptr;
    ok &= CodeCalls(t, n, t + 1000, &call) == 1 && call == t + 40000;
    // malformed patterns are found nowhere, even where their bytes are
    t[50000] = 0x0F, t[50001] = 0xBF;
    std::string tooLong;
    for (int i = 0; i < 513; ++i) tooLong += i ? " ??" : "0F";
    for (const char* bad : {"0F B", "0F BG", "0FBF", "0F ?F", "?? 0F", "", tooLong.c_str()}) {
        at[0] = t;
        ok &= CodeFind(t, n, bad, at) == 0 && !at[0];
    }
    ok &= CodeFind(t, n, "0F BF", at) >= 1;
    ok &= CodeFind(t, n, tooLong.substr(0, tooLong.size() - 3).c_str(), at) >= 1;  // 512 bytes: the most allowed
    printf("code search: made-up code%s\n", ok ? ": patterns and the call found as placed" : " FAILED");
    return ok;
}

// FastPixFind on made-up code: the sites placed as in the game are found; each rule it checks, broken once, makes it
// refuse
static bool FinderTest() {
    std::vector<BYTE> code(1 << 16);
    BYTE* t = code.data();
    const DWORD n = (DWORD)code.size();
    auto fresh = [&] {
        unsigned r = 7;
        for (BYTE& b : code) b = (BYTE)((r = r * 1103515245 + 12345) >> 16);
    };
    auto rel = [&](DWORD from, DWORD to) { *reinterpret_cast<int32_t*>(t + from) = (int32_t)to - (int32_t)(from + 4); };
    bool ok = true;

    // the conversion, the test, the thunk and one call of the conversion followed by add esp,10h
    const DWORD convLen = (DWORD)(strlen(kPixConv) + 1) / 3;
    auto pix = [&] {
        fresh();
        PutCode(t + 2000, kPixConv, 0);
        PutCode(t + 3000, kPixKey, 0);
        PutCode(t + 4000, kPixThunk, 0);
        t[5000] = 0xE8;
        rel(5001, 2000);
        memcpy(t + 5005, "\x83\xC4\x10", 3);
    };
    PixSites p{};
    pix();
    ok &= !FastPixFind(t, n, &p) && p.conv == t + 2000 && p.key == t + 3000 && p.thunk == t + 4000 && p.call == t + 5000;
    pix();  // the caller does not pop the arguments
    t[5005] = 0x90;
    ok &= FastPixFind(t, n, &p) != nullptr;
    pix();  // a second call
    t[6000] = 0xE8;
    rel(6001, 2000);
    ok &= FastPixFind(t, n, &p) != nullptr;
    pix();  // no call
    t[5000] = 0x90;
    ok &= FastPixFind(t, n, &p) != nullptr;
    pix();  // the call in the code's last 8 bytes: no room for add esp,10h
    t[5000] = 0x90;
    t[n - 6] = 0xE8;
    rel(n - 5, 2000);
    ok &= FastPixFind(t, n, &p) != nullptr;
    pix();  // the test twice
    PutCode(t + 7000, kPixKey, 0);
    ok &= FastPixFind(t, n, &p) != nullptr;
    pix();  // the conversion returns another way (ret 10h)
    t[2000 + convLen - 1] = 0xC2;
    ok &= FastPixFind(t, n, &p) != nullptr;
    printf("code search: fast_sprites sites %s (placed: found; each rule broken once: refused)\n", ok ? "OK" : "FAILED");
    return ok;
}

// The game's window object with its mode list, made up: monitors of monSize bytes at listAt, their modes at modesAt. Made
// by the callback of EnumDisplayMonitors, as in the game.
struct ModeName {
    std::string name;  // (kept here: GameMode points at its text)
    short w, h;
};
static struct {
    std::vector<ModeName> names;
    std::vector<GameMode> modes;
    std::vector<BYTE> object, monitors;
    DWORD listAt, monSize, modesAt;
} g_fake;

static BOOL CALLBACK FakeMonitors(HMONITOR, HDC, LPRECT, LPARAM object) {
    auto& f = g_fake;
    f.modes.clear();
    for (const ModeName& n : f.names) {
        GameMode m = {};
        if (n.name.size() > 15) m.heap = n.name.c_str();
        else strcpy_s(m.text, n.name.c_str());
        m.len = (DWORD)n.name.size(), m.cap = m.len > 15 ? 31 : 15, m.w = n.w, m.h = n.h;
        f.modes.push_back(m);
    }
    f.monitors.assign(2 * f.monSize, 0);
    const DWORD b = (DWORD)(UINT_PTR)f.modes.data(), half = (DWORD)(f.modes.size() / 2 * sizeof(GameMode));
    const DWORD pairs[2][2] = {{b, b + half}, {b + half, b + 2 * half}};  // the first monitor half of them, the second the rest
    for (int i = 0; i < 2; ++i) memcpy(&f.monitors[i * f.monSize + f.modesAt], pairs[i], 8);
    const DWORD m = (DWORD)(UINT_PTR)f.monitors.data(), list[3] = {m, m + 2 * f.monSize, m + 2 * f.monSize};
    memcpy(reinterpret_cast<BYTE*>(object) + f.listAt, list, sizeof list);
    return FALSE;  // once
}

// res_1080_15x through its hook: on both monitors the 1920x1080 entries get 1280x720 and nothing else changes; the same
// again on a list already changed; the same with every offset another one; a list with one wrong name is left alone
static bool ModeListTest() {
    auto& f = g_fake;
    const std::vector<ModeName> good = {{"3840x2160 (16:9)", 3840, 2160}, {"1920x1080 (16:9)", 1920, 1080}, {"800x600 (4:3)", 800, 600},
                                        {"1920x1080 (16:9)", 1920, 1080}, {"1920x1200 (14:9)", 1920, 1200}, {"1280x720 (16:9)", 1280, 720}};
    g_r1080Next = &EnumDisplayMonitors;
    // the sizes as expected after the hook (swapped or not), the rest of the memory as the callback made it
    auto check = [&](bool swapped) {
        bool ok = f.modes.size() == f.names.size();
        for (size_t i = 0; ok && i < f.modes.size(); ++i) {
            const ModeName& n = f.names[i];
            const bool sw = swapped && n.w == 1920 && n.h == 1080;
            const GameMode& m = f.modes[i];
            ok &= m.w == (sw ? 1280 : n.w) && m.h == (sw ? 720 : n.h) && m.len == n.name.size() &&
                  n.name == (m.cap > 15 ? m.heap : m.text);
        }
        return ok;
    };
    auto run = [&](const std::vector<ModeName>& names, DWORD listAt, DWORD monSize, DWORD modesAt) {
        f.names = names, f.listAt = listAt, f.monSize = monSize, f.modesAt = modesAt;
        f.object.assign(0x420, 0);
        g_r1080State = 0;
        return R1080EnumDisplayMonitors(nullptr, nullptr, &FakeMonitors, (LPARAM)f.object.data());
    };
    run(good, 0x184, 0x60, 0x54);  // as in 1.10.7
    const bool game = check(true) && g_r1080State == 3;
    const bool again = R1080List((DWORD)(UINT_PTR)f.object.data()) == 2 && check(true);
    run(good, 0x1A0, 0x74, 0x3C);
    const bool moved = check(true) && g_r1080State == 3;
    std::vector<ModeName> names = {good[0], good[2], good[4], good[5]};
    run(names, 0x184, 0x60, 0x54);
    const bool none = check(false) && g_r1080State == 2;
    bool refused = true;
    for (int i = 0; i < 2; ++i) {  // both monitors' lists wrong: a size not the name's, a name without a size
        names = good;
        for (int k : {0, 5}) i ? (void)(names[k].name = "Full screen") : (void)++names[k].w;
        run(names, 0x184, 0x60, 0x54);
        refused &= check(false) && g_r1080State == 1;
    }
    refused &= R1080List(0) == -1 && R1080List(0x10) == -1 && R1080List((DWORD)(UINT_PTR)&ModeListTest) == -1;  // no object
    g_r1080Next = nullptr;
    const bool ok = game && again && moved && none && refused;
    printf("res_1080_15x: made-up mode list as in the game %s, changed before %s, other offsets %s, without 1920x1080 %s, not a mode list: left alone %s%s\n",
           game ? "OK" : "FAILED", again ? "OK" : "FAILED", moved ? "OK" : "FAILED", none ? "OK" : "FAILED",
           refused ? "OK" : "FAILED", ok ? "" : " FAILED");
    return ok;
}

// native_res on this program itself: a copy of the game's DefaultModeName (same bytes; it pushes this program's
// "1024x768 (4:3)", the only one in its .rdata) and the helper it calls (ecx: where the text goes)
static const char kTestDefault[] = "1024x768 (4:3)";
static const char* g_taken = nullptr;
static void __fastcall TakeName(const char** out, int, const char* s) { *out = s; }
extern "C" __declspec(naked) const char** __cdecl TestDefaultModeName(const char** out) {
    __asm {
        push ebp
        mov ebp, esp
        push ecx
        mov ecx, [ebp + 8]
        push offset kTestDefault
        call TakeName
        mov eax, [ebp + 8]
        mov esp, ebp
        pop ebp
        ret
    }
}

// The name by the game's rule for a few screens; then both steps on this program: the default text blanked, the
// copy of DefaultModeName giving the primary monitor's name
static bool NativeTest() {
    const struct {
        int w, h;
        const char* name;
    } cases[] = {{3840, 2160, "3840x2160 (16:9)"}, {1920, 1080, "1920x1080 (16:9)"}, {2560, 1600, "2560x1600 (14:9)"},
                 {3440, 1440, "3440x1440 (22:9)"}, {1280, 1024, "1280x960 (4:3)"}, {800, 600, "800x600 (4:3)"},
                 {1024, 576, ""}, {720, 1280, ""}};
    bool namesOk = true;
    for (const auto& c : cases) {
        char b[32];
        NativeModeName(c.w, c.h, b, sizeof b);
        namesOk &= !strcmp(b, c.name);
    }
    bool notRestored = false;
    const char* why = NativeBlank();
    if (!why) why = NativeApply(&notRestored);
    TestDefaultModeName(&g_taken);
    const bool blanked = !*static_cast<volatile const char*>(kTestDefault);  // volatile: the compiler knows the old text
    const bool ok = !why && !notRestored && blanked && g_taken == g_nativeName && g_nativeName[0];
    printf("native_res: names by the game's rule %s; on this program: default blanked %s, the fallback gives \"%s\" (%s)%s\n",
           namesOk ? "OK" : "FAILED", blanked ? "yes" : "no", g_nativeName, why ? why : "applied", ok ? "" : " FAILED");
    return namesOk && ok;
}

// A read-only game folder (here: this program's path, where no folder can be made) sends the logs to
// %LOCALAPPDATA%\Reticulayer (here: a folder next to this program); that manifest has the layer's full path, escaped
static bool OutDirTest() {
    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring dir(self);
    dir.resize(dir.find_last_of(L'\\'));
    SetEnvironmentVariableW(L"LOCALAPPDATA", (dir + L"\\outdir-test").c_str());
    CreateDirectoryW((dir + L"\\outdir-test").c_str(), nullptr);
    const bool own = OutDir(dir) == dir + L"\\reticulayer";
    const bool alt = OutDir(self) == dir + L"\\outdir-test\\Reticulayer";
    const std::string m = ManifestFor(L"C:\\Program Files\\EA Games\\The Sims \u00c4\\reticulayer.dll");
    const bool man = m.find("\"library_path\": \"C:\\\\Program Files\\\\EA Games\\\\The Sims \xc3\x84\\\\reticulayer.dll\",") !=
                     std::string::npos && m.find("reticulayer.dll") == m.rfind("reticulayer.dll");
    printf("output folder: writable game folder %s, read-only game folder %s, full-path manifest %s\n", own ? "OK" : "FAILED",
           alt ? "OK" : "FAILED", man ? "OK" : "FAILED");
    return own && alt && man;
}

// EA's copy protection: the import slot found in the original table (this program's own, in .rdata) is the one the
// header's directory gives; a slot not yet filled (holding another address) and a name not imported give none
static bool OrigImportTest() {
    BYTE* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    const FARPROC real = GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetMonitorInfoW");
    DWORD* want = ImportSlot("user32.dll", "GetMonitorInfoW");
    const bool same = want && OriginalImportSlot(base, "USER32.DLL", "GetMonitorInfoW", real) == want;
    const bool unfilled = !OriginalImportSlot(base, "user32.dll", "GetMonitorInfoW", (FARPROC)&OrigImportTest);
    const bool absent = !OriginalImportSlot(base, "user32.dll", "GetMonitorInfo", real);
    printf("original import table: slot found %s, unfilled slot refused %s, other name refused %s\n", same ? "OK" : "FAILED",
           unfilled ? "OK" : "FAILED", absent ? "OK" : "FAILED");
    return same && unfilled && absent;
}

// The game's cursor files (next to this source folder; skipped without them) through the hook in this program's own
// import table: every one but edit.cur is known, drawn at the wanted size with its hot spot, near its original at
// 32x32; a changed file, and any at 32x32, stays Windows' own. sheet: a BMP file with all of them as Windows draws them
static bool CursorTest(const char* sheet) {
    const std::string dir = "..\\UIGraphics\\Shared\\cursors\\";
    WIN32_FIND_DATAA fd;
    const HANDLE h = FindFirstFileA((dir + "*.cur").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return printf("mouse cursors: skipped, no game files\n"), true;
    std::vector<std::string> names;
    do names.push_back(fd.cFileName);
    while (FindNextFileA(h, &fd));
    FindClose(h);
    const int size = 96, cols = 10, w = cols * size, rows = ((int)names.size() + cols - 1) / cols;
    BITMAPINFO bi = {{sizeof(BITMAPINFOHEADER), w, rows * size, 1, 32}};
    BYTE* bits = nullptr;
    const HDC dc = CreateCompatibleDC(nullptr);
    const HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void**)&bits, nullptr, 0);
    const HGDIOBJ old = SelectObject(dc, bmp);
    for (int i = 0; i < w * rows * size; ++i) reinterpret_cast<DWORD*>(bits)[i] = 0xBEA0C8;
    const bool hooked = HookCursors();
    int drawn = 0, bad = 0, i = 0;
    double worst = 0;
    std::string worstName;
    auto fileOf = [](const std::string& path) {
        std::vector<BYTE> b(1024);
        FILE* f = nullptr;
        if (fopen_s(&f, path.c_str(), "rb") || !f) return std::vector<BYTE>();
        b.resize(fread(b.data(), 1, b.size(), f));
        fclose(f);
        return b;
    };
    for (const std::string& name : names) {
        const std::vector<BYTE> file = fileOf(dir + name);
        const CursorArt* art = CursorFind(file);
        g_cursorSize = size, g_cursorsDrawn = 0;
        const HCURSOR c = LoadCursorFromFileA((dir + name).c_str());
        ICONINFO ii = {};
        GetIconInfo(c, &ii);
        if (ii.hbmMask) DeleteObject(ii.hbmMask);
        if (ii.hbmColor) DeleteObject(ii.hbmColor);
        const bool known = _stricmp(name.c_str(), "edit.cur") != 0;
        bool ok = c && !!art == known && g_cursorsDrawn == (known ? 1 : 0);
        if (known && ok) {
            ok = CursorSize(c) == size && ii.xHotspot == (DWORD)file[10] * 3 + 1 && ii.yHotspot == (DWORD)file[12] * 3 + 1;
            // at 32x32, on grey, against the file's own texels (after its 40-byte header and 2 colours: colour, then mask)
            const std::vector<BYTE> px = CursorDraw(art->ops, 32);
            const BYTE* bitsOf = &file[file[18] + file[19] * 256 + 48];
            double sum = 0;
            for (int t = 0; t < 1024; ++t) {
                const int at = (31 - t / 32) * 4 + t % 32 / 8, bit = 7 - t % 8;
                const int want = bitsOf[128 + at] >> bit & 1 ? 128 : bitsOf[at] >> bit & 1 ? 255 : 0;
                sum += abs((px[t * 4] * px[t * 4 + 3] + 128 * (255 - px[t * 4 + 3])) / 255 - want);
            }
            sum /= 1024;
            if (sum > worst) worst = sum, worstName = name;
            ++drawn;
        }
        g_cursorSize = 32, g_cursorsDrawn = 0;
        const HCURSOR plain = LoadCursorFromFileA((dir + name).c_str());
        ok = ok && plain && !g_cursorsDrawn;
        DestroyCursor(plain);
        if (!ok) printf("mouse cursors: %s FAILED\n", name.c_str()), ++bad;
        DrawIconEx(dc, i % cols * size, i / cols * size, c, size, size, 0, nullptr, DI_NORMAL), ++i;
        DestroyCursor(c);
    }
    std::vector<BYTE> other = fileOf(dir + names[0]);
    other.back() ^= 1;
    const bool ok = hooked && !bad && drawn && worst < 30 && !CursorFind(other);
    GdiFlush();
    FILE* f = nullptr;
    if (sheet && !fopen_s(&f, sheet, "wb") && f) {
        BITMAPFILEHEADER fh = {0x4D42, (DWORD)(54 + w * rows * size * 4), 0, 0, 54};
        fwrite(&fh, 14, 1, f), fwrite(&bi, 40, 1, f), fwrite(bits, 4, (size_t)w * rows * size, f), fclose(f);
    }
    SelectObject(dc, old), DeleteObject(bmp), DeleteDC(dc);
    printf("mouse cursors: %d of %d drawn at 96x96 with their hot spots, at 32x32 at most %.1f of 255 from the file (%s), other files left alone%s\n",
           drawn, (int)names.size(), worst, worstName.c_str(), ok ? "" : " FAILED");
    return ok;
}

int main(int argc, char** argv) {
    if (argc == 2) return !CursorTest(argv[1]);
    const bool cursorsOk = CursorTest(nullptr);
    const bool pixOk = PixTest();
    const bool codeOk = CodeTest() & FinderTest() & ModeListTest() & NativeTest() & OutDirTest() & OrigImportTest();
    return !(pixOk && codeOk && cursorsOk);
}
