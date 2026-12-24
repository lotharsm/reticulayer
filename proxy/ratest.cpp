// ratest.cpp: the proxy's code patches (reticulayer_proxy.cpp): fast_sprites' check against the game's conversion, with
// a stand-in for it; the search for the patched code, on made-up code; res_1080_15x on a made-up mode list; native_res
// (its names, and both steps on this program itself); the output folder and manifest; the import slot in
// the original import table (EA's copy protection); the mouse cursors (cursors.h), with the game's files;
// smooth_sims (smoothsims.h) on a made-up animator.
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

// native_res on this program itself: a stand-in for the game's DefaultModeName with the bytes NativeApply looks for (it
// pushes this program's "1024x768 (4:3)", the only one in its .rdata) and the helper it calls (ecx: where the text
// goes)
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
// stand-in for DefaultModeName giving the primary monitor's name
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

// The logs go to %LOCALAPPDATA%\Reticulayer (here: a folder next to this program) although the game folder (here: this
// program's) is writable, and to <game>\reticulayer without that variable; the manifest has the layer's full path,
// escaped
static bool OutDirTest() {
    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring dir(self);
    dir.resize(dir.find_last_of(L'\\'));
    SetEnvironmentVariableW(L"LOCALAPPDATA", (dir + L"\\outdir-test").c_str());
    CreateDirectoryW((dir + L"\\outdir-test").c_str(), nullptr);
    const std::wstring want = dir + L"\\outdir-test\\Reticulayer";
    const bool local = OutDir(dir) == want && OutDir(dir) == want;  // made, then found
    SetEnvironmentVariableW(L"LOCALAPPDATA", nullptr);
    const bool own = OutDir(dir) == dir + L"\\reticulayer";
    const std::string m = ManifestFor(L"C:\\Program Files\\EA Games\\The Sims \u00c4\\reticulayer.dll");
    const bool man = m.find("\"library_path\": \"C:\\\\Program Files\\\\EA Games\\\\The Sims \xc3\x84\\\\reticulayer.dll\",") !=
                     std::string::npos && m.find("reticulayer.dll") == m.rfind("reticulayer.dll");
    printf("output folder: %%LOCALAPPDATA%% %s, without it the game folder %s, manifest %s\n", local ? "OK" : "FAILED",
           own ? "OK" : "FAILED", man ? "OK" : "FAILED");
    return local && own && man;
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

// smooth_sims on a made-up animator, laid out as the game's: the class tables found in made-up constants, the hooks run
// through them, and what a draw sees against the poses that belong there. The stand-ins compute the bones' places with
// the game's own arithmetic (1.10.7 VA 0x6D2F10), written out here apart from the code under test.
struct FakeSkel {
    BYTE anim[0x300] = {}, holder[0x80] = {}, skel[0x100] = {}, bone[4][0x190] = {};
    BYTE* list[5] = {bone[0], bone[1], nullptr, bone[2], bone[3]};  // top -> 1 -> 2 and 3
};
static FakeSkel* g_fakeAnim;
static SmoothPose g_fakeNext, g_fakeSeen;  // the pose the next tick gives; the skeleton as the last draw had it
static float g_fakeWorld[4][7];            // the bones' places in the skeleton: position, rotation

static void FakeBone(int i, const float* pos, const float* q) {
    const float* l = reinterpret_cast<float*>(g_fakeAnim->bone[i] + 0x48);
    const float x = l[3], y = l[4], z = l[5], w = l[6], X = q[0], Y = q[1], Z = q[2], W = q[3], n = -W;
    float* o = g_fakeWorld[i];
    o[6] = -(n * w - X * x - Y * y - Z * z);
    o[5] = Y * x + Z * w - X * y + n * z;
    o[4] = Y * w - Z * x + n * y + X * z;
    o[3] = n * x + X * w + Z * y - Y * z;
    o[0] = (X * X + W * W - Y * Y - Z * Z) * l[0] + (2 * X * Y - 2 * Z * W) * l[1] + (2 * Z * X + 2 * Y * W) * l[2] + pos[0];
    o[1] = (W * W - X * X + Y * Y - Z * Z) * l[1] + (2 * Z * W + 2 * X * Y) * l[0] + (2 * Y * Z - 2 * X * W) * l[2] + pos[1];
    o[2] = (2 * X * Z - 2 * Y * W) * l[0] + (2 * Y * Z + 2 * X * W) * l[1] + (W * W - X * X - Y * Y + Z * Z) * l[2] + pos[2];
    for (BYTE* c = SmoothPtr(g_fakeAnim->bone[i], 0x40); c; c = SmoothPtr(c, 0x38)) FakeBone((int)((c - g_fakeAnim->bone[0]) / 0x190), o, o + 3);
}
static int __fastcall FakeWorld(BYTE*, void*, UINT_PTR) {
    const float p[3] = {}, q[4] = {0, 0, 0, 1};
    FakeBone(0, p, q);
    return 0;
}
static int __fastcall FakePlace(BYTE* anim, void*, UINT_PTR m) { return memcpy(anim + 0x38, reinterpret_cast<void*>(m), 0x44), 0; }
static int __fastcall FakePose(BYTE* anim, void*, UINT_PTR) {
    for (int i = 0; i < 5; ++i)
        if (g_fakeAnim->list[i]) memcpy(g_fakeAnim->list[i] + 0x48, &g_fakeNext.bone[i], 28);
    return memcpy(anim + 0x38, g_fakeNext.root, 0x44), 7;
}
static int __fastcall FakeDraw(BYTE* anim, void*, UINT_PTR) { return SmoothRead(anim, g_fakeAnim->skel, &g_fakeSeen), 9; }

static bool SmoothTest() {
    // the search: every function once in made-up code, the tables in made-up constants
    std::vector<BYTE> code(1 << 14, 0xCC);
    std::vector<DWORD> con(400, 0x11111111);
    const char* pats[] = {kSmoothPose0, kSmoothDraw0, kSmoothPose1, kSmoothDraw1, kSmoothPlace, kSmoothWorld,
                          kSmoothClock, kSmoothLoop, kSmoothRot, kSmoothPos, kSmoothList, kSmoothTimer};
    DWORD at[12];
    for (int i = 0; i < 12; ++i) PutCode(&code[at[i] = 300 + 1000 * i], pats[i], 0x55);
    auto va = [&](int i) { return (DWORD)(UINT_PTR)&code[at[i]]; };
    for (int k = 0; k < 2; ++k) {
        DWORD* v = &con[20 + 100 * k];
        v[0x50 / 4] = va(2 * k), v[0x78 / 4] = va(2 * k + 1), v[0xB8 / 4] = va(4);
    }
    SmoothSites s{};
    auto find = [&] { return SmoothFind(code.data(), (DWORD)code.size(), reinterpret_cast<BYTE*>(con.data()), (DWORD)con.size() * 4, &s); };
    bool ok = !find() && s.table[0] == &con[20] && s.table[1] == &con[120] && s.world == &code[at[5]] && s.clock == &code[at[6]];
    con[20 + 0xB8 / 4] ^= 4, ok &= find() != nullptr, con[20 + 0xB8 / 4] ^= 4;  // a table with another place function
    for (int i = 0; i < 12; ++i) code[at[i] + 1] ^= 1, ok &= find() != nullptr, code[at[i] + 1] ^= 1;
    ok &= !find();
    const bool found = ok;

    FakeSkel f;
    g_fakeAnim = &f;
    SmoothPtr(f.anim, 8) = f.holder, SmoothPtr(f.holder, 4) = f.skel;
    SmoothPtr(f.skel, 0x78) = f.bone[0];
    SmoothPtr(f.skel, 0x7C) = reinterpret_cast<BYTE*>(f.list), SmoothPtr(f.skel, 0x80) = reinterpret_cast<BYTE*>(f.list + 5);
    SmoothPtr(f.bone[0], 0x40) = f.bone[1], SmoothPtr(f.bone[1], 0x40) = f.bone[2], SmoothPtr(f.bone[2], 0x38) = f.bone[3];
    BYTE sim[0x200] = {}, app[0x40] = {}, *appp = app;
    SmoothPtr(app, 0x1C) = sim;
    DWORD& tick = *reinterpret_cast<DWORD*>(sim + 0x98);
    int &ms = *reinterpret_cast<int*>(sim + 0xBC), &len = *reinterpret_cast<int*>(sim + 0xC0);
    DWORD* second = reinterpret_cast<DWORD*>(sim + 0xC4);
    len = second[1] = 42, second[0] = 1000, tick = 1000;  // the second timer full: the first one counts
    g_smoothApp = &appp;
    g_smooth = {};
    g_smooth.pose[0] = reinterpret_cast<BYTE*>((UINT_PTR)&FakePose), g_smooth.draw[0] = reinterpret_cast<BYTE*>((UINT_PTR)&FakeDraw);
    g_smooth.place = reinterpret_cast<BYTE*>((UINT_PTR)&FakePlace), g_smooth.world = reinterpret_cast<BYTE*>((UINT_PTR)&FakeWorld);

    // a pose: the place turned by turn around y at x, z; bone 1 turned by lean around y, too, and off by its position
    auto pose = [&](float x, float z, float turn, float lean, float px, float pz, float arm) {
        SmoothPose p{};
        p.n = 5;
        SmoothXf r = {{0, sinf(turn / 2), 0, cosf(turn / 2)}, {x, 0.5f, z}, 0.9f};
        SmoothMatrix(r, p.root);
        for (SmoothBone& b : p.bone) b.rot[3] = 1;
        const float l[4] = {0, -sinf(lean / 2), 0, cosf(lean / 2)}, a[4] = {-sinf(arm / 2), 0, 0, cosf(arm / 2)};  // (stored inverted)
        memcpy(p.bone[1].rot, l, 16), memcpy(p.bone[3].rot, a, 16);
        p.bone[0].pos[1] = 1, p.bone[1].pos[0] = px, p.bone[1].pos[2] = pz, p.bone[3].pos[0] = 0.4f, p.bone[4].pos[1] = 0.8f;
        p.bone[2] = {};  // the null entry
        return p;
    };
    auto step = [&](const SmoothPose& p) {  // one tick, as the game's: every object, then the count
        g_fakeNext = p, ms = 0;
        ok &= SmoothPoseHook<0>(f.anim, nullptr, 0) == 7;
        ++tick;
    };
    auto draw = [&](int at) {
        SmoothPose before{}, after{};
        SmoothRead(f.anim, f.skel, &before), ms = at;
        ok &= SmoothDrawHook<0>(f.anim, nullptr, 0) == 9;
        SmoothRead(f.anim, f.skel, &after);
        ok &= !memcmp(before.root, after.root, 64) && !memcmp(before.bone, after.bone, sizeof(SmoothBone) * 5);  // the tick's pose is back
    };
    auto lot = [&](const SmoothPose& p, int i, float* o) {  // where bone i of p is in the lot
        for (int k = 0; k < 5; ++k)
            if (f.list[k]) memcpy(f.list[k] + 0x48, &p.bone[k], 28);
        FakeWorld(nullptr, nullptr, 1);
        for (int c = 0; c < 3; ++c) o[c] = g_fakeWorld[i][0] * p.root[c] + g_fakeWorld[i][1] * p.root[4 + c] + g_fakeWorld[i][2] * p.root[8 + c] + p.root[12 + c];
    };
    auto off = [](const float* a, const float* b) { return fabsf(a[0] - b[0]) + fabsf(a[1] - b[1]) + fabsf(a[2] - b[2]); };

    // walking: at 21 of 42 ms the body is half way, the arm at half its swing
    const SmoothPose w0 = pose(10, 5, 0.3f, 0, 0, 0, 0), w1 = pose(10.4f, 5.2f, 0.3f, 0, 0, 0, 0.4f), wm = pose(10.2f, 5.1f, 0.3f, 0, 0, 0, 0.2f);
    float a[3], b[3], worst = 0;
    step(w0);
    draw(10);
    const bool first = !memcmp(g_fakeSeen.root, w0.root, 64);  // one tick only: as posed
    step(w1);
    draw(21);
    SmoothPose seen = g_fakeSeen;
    for (int i = 0; i < 4; ++i) lot(seen, i, a), lot(wm, i, b), worst = std::max(worst, off(a, b));
    for (int c = 0; c < 4; ++c) worst = std::max(worst, fabsf(seen.bone[3].rot[c] - wm.bone[3].rot[c]));
    const bool walk = worst < 1e-3f;
    lot(w1, 0, a);  // put the skeleton back as posed
    // the first timer full, the second half way: the tick still waits for it, so half way, not the tick's own pose
    second[0] = 21, draw(50), second[0] = 1000;
    const bool waits = fabsf(g_fakeSeen.root[12] - 10.2f) < 1e-3f;
    // the clock runs on, then goes round without a new tick (paused): the last tick's own pose, and it stays
    draw(51), draw(3);
    const bool paused = !memcmp(g_fakeSeen.root, w1.root, 64);
    draw(20);
    const bool stays = !memcmp(g_fakeSeen.root, w1.root, 64);

    // the end of a turn: the place takes over 0.8 rad and an offset from bone 1; seen from the lot nothing moves
    const float t = 0.8f, px = 1.2f, pz = -0.5f;
    const SmoothPose c0 = pose(3, 3, 0, t, px, pz, 0), c1 = pose(3 + 0.9f * px, 3 + 0.9f * pz, t, 0, 0, 0, 0);
    step(c0), step(c1);
    float still = 0;
    for (int m = 0; m < 42; m += 7) {
        draw(m);
        seen = g_fakeSeen;
        for (int i = 1; i < 4; ++i) lot(seen, i, a), lot(c0, i, b), still = std::max(still, off(a, b));
        lot(c1, 0, a);
    }
    const bool commit = still < 1e-3f && g_smoothDraws[kSmoothBlended] == 8;
    // placed elsewhere, a tick left out, a bone changed since the tick: drawn as it is
    step(pose(20, 3, t, 0, 0, 0, 0)), draw(20);
    const bool jump = g_smoothDraws[kSmoothJump] == 1 && g_fakeSeen.root[12] == 20;
    ++tick, step(pose(20.1f, 3, t, 0, 0, 0, 0)), draw(20);
    const bool gap = g_smoothDraws[kSmoothGap] == 2 && g_fakeSeen.root[12] == 20.1f;
    step(pose(20.2f, 3, t, 0, 0, 0, 0)), f.bone[3][0x48] ^= 1, draw(20);
    const bool changed = g_smoothDraws[kSmoothChanged] == 1;
    g_smoothApp = nullptr;
    ok = ok && first && walk && waits && paused && stays && commit && jump && gap && changed;
    printf("smooth_sims: search %s; one tick: %s; half way: off by %.5f; second timer: %s; paused: %s; end of a turn: moves by %.5f; jump, gap, changed bone: %s%s\n",
           found ? "ok" : "WRONG", first ? "as posed" : "WRONG", worst, waits ? "waited for" : "WRONG", paused && stays ? "the tick's pose" : "WRONG", still,
           jump && gap && changed ? "as posed" : "WRONG", ok ? "" : " FAILED");
    return ok;
}

int main(int argc, char** argv) {
    if (argc == 2) return !CursorTest(argv[1]);
    const bool cursorsOk = CursorTest(nullptr);
    const bool pixOk = PixTest();
    const bool codeOk = CodeTest() & FinderTest() & ModeListTest() & NativeTest() & OutDirTest() & OrigImportTest() & SmoothTest();
    return !(pixOk && codeOk && cursorsOk);
}
