// The Reticulayer proxy (built as msvfw32.dll): switches the Reticulayer Vulkan layer on in the stock game.
//
// Sims.exe imports MSVFW32.dll and VERSION.dll, neither a KnownDLL, so Windows loads a copy of either from the game
// folder before the game's own code runs (and long before the game loads vulkan-1.dll). This file works under both
// names: msvfw32.dll is the default, version.dll the fallback for when another mod already uses msvfw32.dll (and the
// other way round). DllMain then sets the Vulkan loader's environment variables for this process:
//   VK_ADD_LAYER_PATH  = <game>;...                 (where it writes the layer manifest, see below)
//   VK_INSTANCE_LAYERS = ...;VK_LAYER_reticulayer  (enables it like an application-requested layer)
// The Vulkan loader only finds layers through manifest files, so the manifest is part of this DLL: each start
// writes it to <game>\VkLayer_reticulayer.json (only when its content differs), pointing at .\reticulayer.dll,
// i.e. <game>\reticulayer.dll. Nothing to install besides the two DLLs and reticulayer.ini, all next to Sims.exe
// (under Wine / Proton also reticulayer-wine.dll, see below).
// The file exports the functions of both DLLs, each forwarded to its own system DLL, whatever name it has. Installed
// under both names, only the first copy loaded does anything; the other only forwards.
//
// It only does this inside <folder of this DLL>\Sims.exe, and not when DISABLE_RETICULAYER=1. It writes
// what it did to <game>\reticulayer\version_proxy.log (overwritten each start).
//
// Under Wine / Proton (ntdll exports wine_get_version; nothing of this runs on Windows) two things stand in the way:
// Wine's own vulkan-1.dll loads no Windows layers, and the game runs elevated (integrity 0x3000), so the official
// loader ignores VK_ADD_LAYER_PATH and finds layers only through HKLM. There the proxy also
//   - writes HKLM\SOFTWARE\Khronos\Vulkan\ExplicitLayers: <manifest path> = 0 (REG_DWORD; the 32-bit view, in the
//     game's own Wine prefix; only when it is not already there),
//   - unpacks the official loader from <game>\reticulayer-wine.dll to <game>\reticulayer\vulkan-1.dll (only when that
//     file differs) and loads it by its full path, so that the game's later LoadLibrary("vulkan-1.dll") gets that
//     module instead of Wine's,
//   - logs the registered Vulkan drivers, sets VK_LOADER_DEBUG=error,warn,layer and copies the loader's messages
//     (OutputDebugString) to <game>\reticulayer\vulkan_loader.log (overwritten each start, at most 1 MiB).
//
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <memory>
#include <new>
#include <string>
#include <unordered_map>
#include <vector>

#define LAYER_NAME L"VK_LAYER_reticulayer"
#define LAYER_JSON L"VkLayer_reticulayer.json"
#define LAYER_DLL L"reticulayer.dll"

// The layer manifest, written to <game>\VkLayer_reticulayer.json (next to reticulayer.dll). library_path is relative to
// the manifest's folder.
static const char kManifest[] =
    "{\n"
    "    \"file_format_version\": \"1.1.2\",\n"
    "    \"layer\": {\n"
    "        \"name\": \"VK_LAYER_reticulayer\",\n"
    "        \"type\": \"GLOBAL\",\n"
    "        \"library_path\": \".\\\\reticulayer.dll\",\n"
    "        \"api_version\": \"1.3.231\",\n"
    "        \"implementation_version\": \"3\",\n"
    "        \"description\": \"Reticulayer: filter override for The Sims Legacy Collection (reticulayer.ini); written by the Reticulayer proxy\",\n"
    "        \"disable_environment\": { \"DISABLE_RETICULAYER\": \"1\" }\n"
    "    }\n"
    "}\n";

// Writes data to path unless the file already holds exactly that. Returns false if it could not.
static bool WriteIfDifferent(const std::wstring& path, const void* data, size_t len) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") == 0 && f) {
        std::string buf(len + 1, '\0');
        size_t got = fread(&buf[0], 1, buf.size(), f);
        fclose(f);
        if (got == len && memcmp(buf.data(), data, len) == 0) return true;
    }
    f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"wb") != 0 || !f) return false;
    bool ok = fwrite(data, 1, len, f) == len;
    return fclose(f) == 0 && ok;
}

// ---- Forwarding to the system version.dll and msvfw32.dll ----
// This file exports both DLLs' functions, so it works installed as either name; each export goes to its own system DLL.
static const char* const kNames[] = {
    "GetFileVersionInfoA",      "GetFileVersionInfoByHandle", "GetFileVersionInfoExA",   "GetFileVersionInfoExW",
    "GetFileVersionInfoSizeA",  "GetFileVersionInfoSizeExA",  "GetFileVersionInfoSizeExW", "GetFileVersionInfoSizeW",
    "GetFileVersionInfoW",      "VerFindFileA",               "VerFindFileW",            "VerInstallFileA",
    "VerInstallFileW",          "VerLanguageNameA",           "VerLanguageNameW",        "VerQueryValueA",
    "VerQueryValueW",
    // msvfw32.dll from here on (kVersionCount)
    "DrawDibBegin",             "DrawDibChangePalette",     "DrawDibClose",             "DrawDibDraw",
    "DrawDibEnd",               "DrawDibGetBuffer",         "DrawDibGetPalette",        "DrawDibOpen",
    "DrawDibProfileDisplay",    "DrawDibRealize",           "DrawDibSetPalette",        "DrawDibStart",
    "DrawDibStop",              "DrawDibTime",              "GetOpenFileNamePreview",   "GetOpenFileNamePreviewA",
    "GetOpenFileNamePreviewW",  "GetSaveFileNamePreviewA",  "GetSaveFileNamePreviewW",  "ICClose",
    "ICCompress",               "ICCompressorChoose",       "ICCompressorFree",         "ICDecompress",
    "ICDraw",                   "ICDrawBegin",              "ICGetDisplayFormat",       "ICGetInfo",
    "ICImageCompress",          "ICImageDecompress",        "ICInfo",                   "ICInstall",
    "ICLocate",                 "ICMThunk32",               "ICOpen",                   "ICOpenFunction",
    "ICRemove",                 "ICSendMessage",            "ICSeqCompressFrame",       "ICSeqCompressFrameEnd",
    "ICSeqCompressFrameStart",  "MCIWndCreate",             "MCIWndCreateA",            "MCIWndCreateW",
    "MCIWndRegisterClass",      "StretchDIB",               "VideoForWindowsVersion",
};
static const int kVersionCount = 17;
static FARPROC g_fn[sizeof kNames / sizeof kNames[0]];

// Called by the stubs below; returns the real function (cdecl: preserves ebx, esi, edi, ebp).
extern "C" FARPROC __cdecl ProxyResolve(int i) {
    FARPROC f = g_fn[i];
    if (f) return f;
    static const wchar_t* const kDll[2] = {L"\\version.dll", L"\\msvfw32.dll"};
    static HMODULE real[2] = {};
    const int d = i < kVersionCount ? 0 : 1;
    if (!real[d]) {
        wchar_t path[MAX_PATH];
        UINT n = GetSystemDirectoryW(path, MAX_PATH);  // System32; WOW64 redirects it to SysWOW64
        if (n && n < MAX_PATH - 16) {
            wcscpy_s(path + n, MAX_PATH - n, kDll[d]);
            real[d] = LoadLibraryW(path);  // by full path: a different module from this file, even under the same name
        }
    }
    f = real[d] ? GetProcAddress(real[d], kNames[i]) : nullptr;
    if (!f)
        FatalAppExitA(0, d ? "Reticulayer proxy: the system msvfw32.dll could not be loaded"
                           : "Reticulayer proxy: the system version.dll could not be loaded");
    g_fn[i] = f;
    return f;
}

// Each export jumps to the real function with the caller's stack untouched.
#define STUB(i, name)                                \
    extern "C" __declspec(naked) void Proxy_##name() { \
        __asm push i                                 \
        __asm call ProxyResolve                      \
        __asm add esp, 4                             \
        __asm jmp eax                                \
    }
STUB(0, GetFileVersionInfoA)
STUB(1, GetFileVersionInfoByHandle)
STUB(2, GetFileVersionInfoExA)
STUB(3, GetFileVersionInfoExW)
STUB(4, GetFileVersionInfoSizeA)
STUB(5, GetFileVersionInfoSizeExA)
STUB(6, GetFileVersionInfoSizeExW)
STUB(7, GetFileVersionInfoSizeW)
STUB(8, GetFileVersionInfoW)
STUB(9, VerFindFileA)
STUB(10, VerFindFileW)
STUB(11, VerInstallFileA)
STUB(12, VerInstallFileW)
STUB(13, VerLanguageNameA)
STUB(14, VerLanguageNameW)
STUB(15, VerQueryValueA)
STUB(16, VerQueryValueW)
STUB(17, DrawDibBegin)
STUB(18, DrawDibChangePalette)
STUB(19, DrawDibClose)
STUB(20, DrawDibDraw)
STUB(21, DrawDibEnd)
STUB(22, DrawDibGetBuffer)
STUB(23, DrawDibGetPalette)
STUB(24, DrawDibOpen)
STUB(25, DrawDibProfileDisplay)
STUB(26, DrawDibRealize)
STUB(27, DrawDibSetPalette)
STUB(28, DrawDibStart)
STUB(29, DrawDibStop)
STUB(30, DrawDibTime)
STUB(31, GetOpenFileNamePreview)
STUB(32, GetOpenFileNamePreviewA)
STUB(33, GetOpenFileNamePreviewW)
STUB(34, GetSaveFileNamePreviewA)
STUB(35, GetSaveFileNamePreviewW)
STUB(36, ICClose)
STUB(37, ICCompress)
STUB(38, ICCompressorChoose)
STUB(39, ICCompressorFree)
STUB(40, ICDecompress)
STUB(41, ICDraw)
STUB(42, ICDrawBegin)
STUB(43, ICGetDisplayFormat)
STUB(44, ICGetInfo)
STUB(45, ICImageCompress)
STUB(46, ICImageDecompress)
STUB(47, ICInfo)
STUB(48, ICInstall)
STUB(49, ICLocate)
STUB(50, ICMThunk32)
STUB(51, ICOpen)
STUB(52, ICOpenFunction)
STUB(53, ICRemove)
STUB(54, ICSendMessage)
STUB(55, ICSeqCompressFrame)
STUB(56, ICSeqCompressFrameEnd)
STUB(57, ICSeqCompressFrameStart)
STUB(58, MCIWndCreate)
STUB(59, MCIWndCreateA)
STUB(60, MCIWndCreateW)
STUB(61, MCIWndRegisterClass)
STUB(62, StretchDIB)
STUB(63, VideoForWindowsVersion)

// ---- Wine / Proton ----
static HANDLE g_dbgLog = INVALID_HANDLE_VALUE;
static volatile LONG g_dbgBytes = 0;

// Copies OutputDebugStringA text (DBG_PRINTEXCEPTION_C: [0] = length with the terminator, [1] = the string) to the
// loader log; other exceptions pass on untouched.
static LONG CALLBACK DebugStringToLog(EXCEPTION_POINTERS* e) {
    const EXCEPTION_RECORD* r = e->ExceptionRecord;
    if (r->ExceptionCode != 0x40010006 /*DBG_PRINTEXCEPTION_C*/ || r->NumberParameters < 2) return EXCEPTION_CONTINUE_SEARCH;
    const char* s = reinterpret_cast<const char*>(r->ExceptionInformation[1]);
    DWORD n = (DWORD)r->ExceptionInformation[0];
    if (!s || !n) return EXCEPTION_CONTINUE_EXECUTION;
    if (s[n - 1] == 0) --n;
    if (g_dbgLog != INVALID_HANDLE_VALUE && InterlockedExchangeAdd(&g_dbgBytes, (LONG)n) < (1 << 20)) {
        DWORD w = 0;
        WriteFile(g_dbgLog, s, n, &w, nullptr);
        if (n && s[n - 1] != '\n') WriteFile(g_dbgLog, "\r\n", 2, &w, nullptr);
    }
    return EXCEPTION_CONTINUE_EXECUTION;
}

// The bundled loader: <game>\reticulayer-wine.dll carries it as resource VULKAN_LOADER (proxy\reticulayer-wine.rc, no
// code). It is written to <outDir>\vulkan-1.dll unless that file already holds exactly those bytes; the file must keep
// the name vulkan-1.dll, as the game's LoadLibrary("vulkan-1.dll") matches loaded modules by name. Returns its path, or
// an empty string when there is no loader to load.
template <class Say>
static std::wstring UnpackLoader(const std::wstring& dir, const std::wstring& outDir, Say say) {
    const std::wstring pack = dir + L"\\reticulayer-wine.dll", loader = outDir + L"\\vulkan-1.dll";
    HMODULE h = LoadLibraryExW(pack.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!h) {
        say(L"%ls could not be opened (error %lu): the game gets Wine's own vulkan-1.dll, which loads no layers",
            pack.c_str(), GetLastError());
        return L"";
    }
    HRSRC r = FindResourceW(h, L"VULKAN_LOADER", RT_RCDATA);
    HGLOBAL g = r ? LoadResource(h, r) : nullptr;
    const void* data = g ? LockResource(g) : nullptr;
    const DWORD size = r ? SizeofResource(h, r) : 0;
    std::wstring ok;
    if (!data || !size)
        say(L"%ls holds no VULKAN_LOADER resource", pack.c_str());
    else if (!WriteIfDifferent(loader, data, size))
        say(L"%ls could NOT be written from %ls", loader.c_str(), pack.c_str());
    else
        ok = loader;
    FreeLibrary(h);
    return ok;
}

// Under Wine: registry entry for the manifest, the registered drivers, loader messages, the bundled loader.
template <class Say>
static void WineSetup(const std::wstring& dir, const std::wstring& outDir, const std::wstring& manifest, Say say) {
    // the loader's messages
    g_dbgLog = CreateFileW((outDir + L"\\vulkan_loader.log").c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (g_dbgLog != INVALID_HANDLE_VALUE) AddVectoredExceptionHandler(1, DebugStringToLog);
    if (GetEnv(L"VK_LOADER_DEBUG").empty()) SetEnvironmentVariableW(L"VK_LOADER_DEBUG", L"error,warn,layer");
    say(L"VK_LOADER_DEBUG=%ls, loader messages -> %ls\\vulkan_loader.log%ls", GetEnv(L"VK_LOADER_DEBUG").c_str(),
        outDir.c_str(), g_dbgLog == INVALID_HANDLE_VALUE ? L" (could NOT be created)" : L"");

    // the manifest in HKLM (the elevated loader reads layers only from there)
    HKEY k = nullptr;
    LONG rc = RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Khronos\\Vulkan\\ExplicitLayers", 0, nullptr, 0,
                              KEY_QUERY_VALUE | KEY_SET_VALUE, nullptr, &k, nullptr);
    if (rc == ERROR_SUCCESS) {
        DWORD v = 1, type = 0, len = sizeof v;
        const bool have = RegQueryValueExW(k, manifest.c_str(), nullptr, &type, (BYTE*)&v, &len) == ERROR_SUCCESS &&
                          type == REG_DWORD && v == 0;
        if (!have) {
            const DWORD zero = 0;
            rc = RegSetValueExW(k, manifest.c_str(), 0, REG_DWORD, (const BYTE*)&zero, sizeof zero);
        }
        say(L"registry: HKLM\\SOFTWARE\\Khronos\\Vulkan\\ExplicitLayers: %ls = 0 %ls", manifest.c_str(),
            have ? L"(already there)" : rc == ERROR_SUCCESS ? L"(written)" : L"(write FAILED)");
        RegCloseKey(k);
    } else {
        say(L"registry: HKLM\\SOFTWARE\\Khronos\\Vulkan\\ExplicitLayers could NOT be opened (error %ld)", rc);
    }

    // the drivers the official loader will find (Wine registers its own, winevulkan)
    int drivers = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Khronos\\Vulkan\\Drivers", 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
        for (DWORD i = 0;; ++i) {
            wchar_t name[1024];
            DWORD nl = 1024, type = 0, v = 0, vl = sizeof v;
            if (RegEnumValueW(k, i, name, &nl, nullptr, &type, (BYTE*)&v, &vl) != ERROR_SUCCESS) break;
            ++drivers;
            say(L"driver: %ls = %lu%ls", name, v, GetFileAttributesW(name) == INVALID_FILE_ATTRIBUTES ? L" (file NOT found)" : L"");
        }
        RegCloseKey(k);
    }
    if (!drivers) say(L"driver: none registered under HKLM\\SOFTWARE\\Khronos\\Vulkan\\Drivers (the official loader would find no GPU)");

    // the official loader, loaded by its full path before the game asks for vulkan-1.dll
    const std::wstring loader = UnpackLoader(dir, outDir, say);
    if (!loader.empty()) {
        HMODULE m = LoadLibraryW(loader.c_str());
        const DWORD err = m ? 0 : GetLastError();
        wchar_t got[MAX_PATH * 2] = L"(none)";
        HMODULE byName = GetModuleHandleW(L"vulkan-1.dll");
        if (byName) GetModuleFileNameW(byName, got, MAX_PATH * 2);
        say(L"loader %ls: %ls; vulkan-1.dll by name -> %ls", loader.c_str(), m ? L"loaded" : L"load FAILED", got);
        if (!m) say(L"  error %lu", err);
    }
}

// ---- Finding the game's code (res_1080_15x, fast_sprites) ----
// Every place a code patch changes or relies on is found by its bytes in Sims.exe's .text, not at a fixed address, so
// the patches survive an update that only moves the code. A pattern is two hex digits per byte, "??" for any byte: only
// where the loader or the linker writes an address (absolute addresses, rel32 targets). Everything else is exact,
// instructions and struct and stack offsets alike, so a changed function is not found and its patch is left out.

// the .text section of the module at base, or false
static bool CodeSection(const BYTE* base, const BYTE** text, DWORD* size) {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
        if (!strncmp(reinterpret_cast<const char*>(sec[i].Name), ".text", 8)) {
            *text = base + sec[i].VirtualAddress;
            *size = sec[i].Misc.VirtualSize;
            return true;
        }
    return false;
}

// how often pat (its first byte fixed, at most 512 bytes) occurs in the n bytes at t; at: the first two matches.
// A malformed pattern (not "XX" / "??" tokens apart by spaces, too long, its first byte "??") is found 0 times.
static int CodeFind(const BYTE* t, DWORD n, const char* pat, const BYTE* at[2]) {
    BYTE v[512];
    bool any[512];
    DWORD m = 0;
    auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 0x20) >= 'a' && (c | 0x20) <= 'f' ? (c | 0x20) - 'a' + 10 : -1; };
    at[0] = at[1] = nullptr;
    for (const char* p = pat; *p;) {
        if (*p == ' ') {
            ++p;
            continue;
        }
        if (m == 512 || !p[1] || (p[2] && p[2] != ' ')) return 0;
        any[m] = p[0] == '?' && p[1] == '?';
        const int hi = hex(p[0]), lo = hex(p[1]);
        if (!any[m] && (hi < 0 || lo < 0)) return 0;
        v[m] = any[m] ? 0 : (BYTE)(hi << 4 | lo);
        ++m;
        p += 2;
    }
    int count = 0;
    if (!m || m > n || any[0]) return 0;
    const BYTE* const last = t + n - m;  // the last place a match can start
    for (const BYTE* q = t; q <= last; ++q) {
        q = static_cast<const BYTE*>(memchr(q, v[0], last - q + 1));
        if (!q) break;
        DWORD k = 1;
        while (k < m && (any[k] || q[k] == v[k])) ++k;
        if (k == m && count < 2) at[count] = q;
        count += k == m;
    }
    return count;
}

// how many `call rel32` (E8) in the n bytes at t go to target; *at: the last of them
static int CodeCalls(const BYTE* t, DWORD n, const BYTE* target, const BYTE** at) {
    int count = 0;
    for (DWORD i = 0; i + 5 <= n; ++i)
        if (t[i] == 0xE8 && t + i + 5 + *reinterpret_cast<const int32_t*>(t + i + 1) == target) ++count, *at = t + i;
    return count;
}

// Writes n patches (at[i]: lens[i] bytes from bytes[i]) into the game's code. Every page they touch is made writable
// first, each on its own so that each gets its own protection back, and either all are written or none. Returns
// nullptr, or why not; *notRestored: a page's protection could not be put back (it stays writable).
static const char* CodeWrite(int n, BYTE* const at[], const BYTE* const bytes[], const DWORD lens[], bool* notRestored) {
    const UINT_PTR kPage = 0x1000;  // x86 Windows
    BYTE* pages[8];
    DWORD old[8];
    int np = 0;
    *notRestored = false;
    for (int i = 0; i < n; ++i)
        for (UINT_PTR p = (UINT_PTR)at[i] / kPage * kPage; p < (UINT_PTR)at[i] + lens[i]; p += kPage) {
            int k = 0;
            while (k < np && pages[k] != (BYTE*)p) ++k;
            if (k < np) continue;
            if (np == 8) return "the patches touch too many code pages";
            pages[np++] = (BYTE*)p;
        }
    static char why[64];
    const char* r = nullptr;
    int open = 0;
    while (open < np && VirtualProtect(pages[open], 1, PAGE_EXECUTE_READWRITE, &old[open])) ++open;
    if (open < np) {
        snprintf(why, sizeof why, "VirtualProtect FAILED (error %lu)", GetLastError());
        r = why;
    }
    else
        for (int i = 0; i < n; ++i) memcpy(at[i], bytes[i], lens[i]);
    for (int k = open; k-- > 0;)
        if (!VirtualProtect(pages[k], 1, old[k], &old[k])) *notRestored = true;
    if (!r)
        for (int i = 0; i < n; ++i) FlushInstructionCache(GetCurrentProcess(), at[i], lens[i]);
    return r;
}

// ---- res_1080_15x (res_1080_15x=0 or defaults=0 turns it off): the 1920x1080 setting draws the UI at 1.5x ----
// The game's UI scale is a whole number, floor(height / 600), and its layout (canvas) is the chosen mode divided by
// it: 1920x1080 gives scale 1 and a 1920x1080 layout, everything at 1x. With the key, the game gets 1280x720 as the
// mode's size whenever the chosen mode is 1920x1080 (the list still shows 1920x1080, and saves it by that name): the
// 1280x720 layout the game uses at 4K, drawn at 2x (2560x1440) and shrunk to the screen, i.e. the UI at 1.5x. On a 4K
// screen 1920x1080 then looks like 3840x2160. The mode's size is read in two places (in Sims.exe 1.10.7 VA 0x6F2A3B,
// the mode found by its saved name, and 0x6F2B1C, the fallback); both are found by their bytes (R1080Find) and
// redirected to the stubs below. Each stub does what the replaced code did, with 1920x1080 swapped for 1280x720, and
// leaves the registers and flags as it did (eax the height), so nothing after the sites needs checking.
// Patched at the game's first EnumDisplayDevicesA or EnumDisplaySettingsA (see R1080Late).
static DWORD g_r1080RetA = 0, g_r1080RetB = 0;
static volatile LONG g_r1080Hits = 0;

extern "C" __declspec(naked) void R1080StubA() {
    __asm {
        pushfd
        push ecx
        movsx eax, word ptr [esi + 18h]
        movsx ecx, word ptr [esi + 1Ah]
        cmp eax, 1920
        jne a_keep
        cmp ecx, 1080
        jne a_keep
        mov eax, 1280
        mov ecx, 720
        lock inc dword ptr [g_r1080Hits]
    a_keep:
        mov dword ptr [ebp - 260h], eax
        mov dword ptr [ebp - 26Ch], ecx
        mov eax, ecx  // as the replaced code leaves it: eax the height, ecx and the flags unchanged
        pop ecx
        popfd
        jmp dword ptr [g_r1080RetA]
    }
}

extern "C" __declspec(naked) void R1080StubB() {
    __asm {
        pushfd
        push ecx
        movsx eax, word ptr [esi + 18h]
        movsx ecx, word ptr [esi + 1Ah]
        cmp eax, 1920
        jne b_keep
        cmp ecx, 1080
        jne b_keep
        mov eax, 1280
        mov ecx, 720
        lock inc dword ptr [g_r1080Hits]
    b_keep:
        mov dword ptr [ebp - 260h], eax
        mov dword ptr [ebp - 26Ch], ecx
        mov eax, ecx  // as the replaced code leaves it: eax the height, ecx and the flags unchanged
        pop ecx
        popfd
        jmp dword ptr [g_r1080RetB]
    }
}

static bool g_r1080On = false;
static wchar_t g_proxyLog[MAX_PATH * 2] = L"";

// one more line in version_proxy.log after the start (the file is closed then)
static void ProxyLogLater(const wchar_t* fmt, ...) {
    FILE* f = nullptr;
    if (!g_proxyLog[0] || _wfopen_s(&f, g_proxyLog, L"a") != 0 || !f) return;
    va_list ap;
    va_start(ap, fmt);
    vfwprintf(f, fmt, ap);
    va_end(ap);
    fputwc(L'\n', f);
    fclose(f);
}

static const char* const kR1080NotAsExpected = "the code that reads the mode's size was not found as expected (another game version?)";

// at both sites: movsx eax,word ptr [esi+18h]; mov [ebp-260h],eax; movsx eax,word ptr [esi+1Ah]; mov [ebp-26Ch],eax
// (the struct and stack offsets the stubs use); site A goes on with a jmp
#define R1080_LOADS "0F BF 46 18 89 85 A0 FD FF FF 0F BF 46 1A 89 85 94 FD FF FF"
static const char kR1080Loads[] = R1080_LOADS;
static const char kR1080SiteA[] = R1080_LOADS " E9 ?? ?? ?? ??";

struct R1080Sites {
    const BYTE *a, *b, *retA;  // the two sites; A's jmp target, where stub A returns (stub B returns to b + 20)
};

// Both sites in the n bytes of code at t: the 20 bytes twice, once followed by the jmp (A); B after A, and A's jmp
// target after B's 20 bytes, inside the code. Returns nullptr, or why not.
static const char* R1080Find(const BYTE* t, DWORD n, R1080Sites* s) {
    const BYTE* a[2];
    const BYTE* l[2];
    if (CodeFind(t, n, kR1080SiteA, a) != 1 || CodeFind(t, n, kR1080Loads, l) != 2) return kR1080NotAsExpected;
    s->a = a[0];
    s->b = l[0] == a[0] ? l[1] : l[0];
    s->retA = s->a + 25 + *reinterpret_cast<const int32_t*>(s->a + 21);
    if (s->b < s->a || s->retA < s->b + 20 || s->retA >= t + n) return kR1080NotAsExpected;
    return nullptr;
}

static DWORD g_r1080RvaA = 0, g_r1080RvaB = 0;  // where the sites were found, for the log

// The patch itself: both sites found, then redirected to the stubs. Returns nullptr, or why not.
// *notRestored: the code page's protection could not be put back.
static const char* R1080Apply(bool* notRestored) {
    *notRestored = false;
    BYTE* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    const BYTE* text = nullptr;
    DWORD tn = 0;
    R1080Sites s{};
    const char* why = !CodeSection(base, &text, &tn) ? "Sims.exe has no .text section" : R1080Find(text, tn, &s);
    if (!why) {
        g_r1080RetA = (DWORD)(UINT_PTR)s.retA;
        g_r1080RetB = (DWORD)(UINT_PTR)(s.b + 20);
        g_r1080RvaA = (DWORD)(s.a - base), g_r1080RvaB = (DWORD)(s.b - base);
        BYTE* sites[2] = {const_cast<BYTE*>(s.a), const_cast<BYTE*>(s.b)};
        const DWORD lens[2] = {25, 20};
        void* stubs[2] = {(void*)&R1080StubA, (void*)&R1080StubB};
        BYTE patch[2][25];  // jmp stub, then NOPs
        const BYTE* bytes[2] = {patch[0], patch[1]};
        for (int i = 0; i < 2; ++i) {
            memset(patch[i], 0x90, sizeof patch[i]);
            patch[i][0] = 0xE9;
            const DWORD rel = (DWORD)((UINT_PTR)stubs[i] - ((UINT_PTR)sites[i] + 5));
            memcpy(patch[i] + 1, &rel, 4);
        }
        why = CodeWrite(2, sites, bytes, lens, notRestored);
    }
    if (!why) g_r1080On = true;
    return why;
}

static const wchar_t kR1080Applied[] = L"res_1080_15x: the 1920x1080 setting uses the 1280x720 layout (UI at 1.5x on a 1080-line screen)";
static const wchar_t kR1080NotRestored[] = L"res_1080_15x: the code page's protection could not be restored (it stays writable)";

// A Sims.exe wrapped by Steam's DRM (Steam's own copy; the wrapper's section is .bind) holds its code encrypted until
// the wrapper decrypts it, just before the game's entry point: at our DllMain the sites do not match yet. Then the patch
// waits for the game's first call of EnumDisplayDevicesA or EnumDisplaySettingsA (through Sims.exe's import table): the
// game's own code runs by then. The function that reads the chosen mode's size (VA 0x6F21A0, both sites) calls
// EnumDisplayDevicesA before either site on every path; EnumDisplaySettingsA (an older display check, which can be
// skipped) is hooked too, so whichever comes first applies it. The search for the code decides there.
// A Sims.exe without the wrapper takes the same path: there SimsModLoader's check must come first too (below).
typedef BOOL(WINAPI* EnumDisplayDevicesAFn)(LPCSTR, DWORD, DISPLAY_DEVICEA*, DWORD);
typedef BOOL(WINAPI* EnumDisplaySettingsAFn)(LPCSTR, DWORD, DEVMODEA*);
static EnumDisplayDevicesAFn g_r1080DevNext = nullptr;
static EnumDisplaySettingsAFn g_r1080SetNext = nullptr;
static volatile LONG g_r1080Waiting = 0;  // 1: the patch waits for the first hooked call

static DWORD* ImportSlot(const char* dll, const char* name);

// Calls fn (no arguments) so that it returns through "ret", a 0xC3 byte in Sims.exe's code, then back here: to fn the
// call comes from the game's own code.
extern "C" __declspec(naked) DWORD __stdcall CallFromGame(FARPROC fn, const BYTE* ret) {
    __asm {
        mov eax, [esp + 4]
        mov edx, [esp + 8]
        call setup  // pushes the address of the next instruction, where the game's ret returns to
        ret 8
    setup:
        push edx  // fn returns to the game's ret
        jmp eax
    }
}

// SimsModLoader (github.com/SimReMods/SimsModLoader, a winmm.dll in the game folder that loads every mod in mods\, e.g.
// those of The Sims: Seasons, Visit Lots or Eyedropper) checks a hash of the game's code at the game's first winmm call
// (by its return address in the game's code); a code patch made before that check makes it refuse to load any mod, and
// it never checks again. So before patching, the game "calls" winmm's timeGetTime once, through its own import table
// and returning through its own code: the loader checks the code unpatched. Harmless without the loader, or when it has
// checked.
static void R1080LetModLoaderCheck() {
    DWORD* slot = ImportSlot("winmm.dll", "timeGetTime");
    const BYTE* text = nullptr;
    DWORD tn = 0;
    const BYTE* ret = CodeSection(reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr)), &text, &tn)
                          ? static_cast<const BYTE*>(memchr(text, 0xC3, tn))
                          : nullptr;
    if (slot && ret) CallFromGame(reinterpret_cast<FARPROC>((UINT_PTR)*slot), ret);
}

// ---- fast_sprites (fast_sprites=0 or defaults=0 turns it off) ----
// The game's sprite pixel conversion (in Sims.exe 1.10.7 VA 0x679C30, its one call at 0x67A7F0; found by their bytes,
// FastPixFind) done by FastPix. Each pixel is a palette index and an alpha byte; the game makes it premultiplied 32-bit
// colour at 5-6-5 precision, with a virtual call per pixel to a colour-key test. A zoom level change converts every
// sprite of the new level, the larger part of its pause. FastPix gives the same bytes, with the colour-key test inline
// when it is the game's (thunk 0x406070 -> test 0x7396B0: magenta at full alpha is left out); any other test: the
// game's own conversion. Up to the first kPixCheck sprites with the colour-key test and the first kPixCheck without
// also go through the game's conversion, into a copy, and every pixel is compared: if one differs (the search pins the
// conversion's code, not the data it reads), that sprite gets the game's bytes and every later one goes to the game's
// conversion. That checks only the pixel values those sprites hold. fast_sprites_check=1 (debug): every sprite is
// checked, and every differing one gets the game's bytes (version_proxy.log at exit).
static const LONG kPixCheck = 64;
static int g_fastPix = 0;  // 1 on, 2 on and every sprite checked
static DWORD g_pixOrig = 0, g_pixThunk = 0, g_pixKey = 0;
static volatile LONG g_pixCalls = 0, g_pixOther = 0, g_pixBad = 0, g_pixBadCalls = 0;
static volatile LONG g_pixChecks[2] = {}, g_pixChecked = 0;  // [key]: sprites of that kind so far; checked in all
static volatile LONG g_pixBack = 0, g_pixBackCalls = 0;       // a checked sprite differed: the game converts from then on
static volatile LONGLONG g_pixCount = 0, g_pixTicks = 0, g_pixRefTicks = 0;  // RefTicks: the game's own conversion, when checked
typedef void(__cdecl* PixFn)(void*, const WORD*, DWORD**, BYTE*);

static inline DWORD PixOne(DWORD pal, unsigned v, bool key) {
    const DWORD c = (pal & 0xFFFFFF) | (DWORD)(v >> 8) << 24;
    if (key && (BYTE)(c >> 16) >= 0xF8 && (BYTE)(c >> 8) <= 3 && (BYTE)c >= 0xF8 && c >> 24 >= 0xF8) return 0;
    const unsigned a = c >> 24, q = a > 0xF8 ? 0xFF : (a + 6) & 0xF8;
    const unsigned b = ((c & 0xF8) * q + 128) / 255 & 0xF8, g = (((c >> 8) & 0xFC) * q + 128) / 255 & 0xFC,
                   r = (((c >> 16) & 0xF8) * q + 128) / 255 & 0xF8;
    return b | g << 8 | r << 16 | q << 24;
}

// s: {image, part}: the palette at image+0xC (256 entries), the pixels at *(image+0x40C) from part+8 on; wh: width,
// height (16 bit each); *outp: where the colours go; opt+0x24: the colour-key test object, or null
static void __cdecl FastPix(BYTE** s, const WORD* wh, DWORD** outp, BYTE* opt) {
    const DWORD n = (DWORD)wh[0] * wh[1];
    if (!n) return;  // the game reads opt only per pixel: nothing to read then
    if (g_pixBack) {
        InterlockedIncrement(&g_pixBackCalls);
        reinterpret_cast<PixFn>(g_pixOrig)(s, wh, outp, opt);
        return;
    }
    LARGE_INTEGER q0, q1;
    QueryPerformanceCounter(&q0);
    BYTE* test = *reinterpret_cast<BYTE**>(opt + 0x24);
    const bool key = test != nullptr;
    if (test && ((*reinterpret_cast<DWORD**>(test))[2] != g_pixThunk || *reinterpret_cast<DWORD*>(test + 4) != g_pixKey)) {
        InterlockedIncrement(&g_pixOther);
        reinterpret_cast<PixFn>(g_pixOrig)(s, wh, outp, opt);
        return;
    }
    const DWORD* pal = reinterpret_cast<const DWORD*>(s[0] + 0xC);
    const WORD* src = *reinterpret_cast<WORD**>(s[0] + 0x40C) + *reinterpret_cast<DWORD*>(s[1] + 8);
    DWORD* out = *outp;
    // alpha above 0xF8 is full (the colour only rounded to 5-6-5), below 2 is none: those two from a table
    DWORD full[256];
    for (int i = 0; i < 256; ++i) full[i] = PixOne(pal[i], 0xFF00, key);
    for (DWORD i = 0; i < n; ++i) {
        const unsigned v = src[i], a = v >> 8;
        out[i] = a > 0xF8 ? full[v & 0xFF] : a < 2 ? 0 : PixOne(pal[v & 0xFF], v, key);
    }
    QueryPerformanceCounter(&q1);
    InterlockedExchangeAdd64(&g_pixTicks, q1.QuadPart - q0.QuadPart);
    InterlockedExchangeAdd64(&g_pixCount, n);
    InterlockedIncrement(&g_pixCalls);
    if (g_fastPix != 2 && InterlockedIncrement(&g_pixChecks[key]) > kPixCheck) return;
    // no exception through the game's frames: without the memory, this sprite is not checked
    const std::unique_ptr<DWORD[]> ref(new (std::nothrow) DWORD[n]);
    if (!ref) return;
    InterlockedIncrement(&g_pixChecked);
    DWORD* refp = ref.get();
    QueryPerformanceCounter(&q0);
    reinterpret_cast<PixFn>(g_pixOrig)(s, wh, &refp, opt);
    QueryPerformanceCounter(&q1);
    InterlockedExchangeAdd64(&g_pixRefTicks, q1.QuadPart - q0.QuadPart);
    LONG bad = 0;
    for (DWORD i = 0; i < n; ++i) bad += out[i] != ref[i];
    if (!bad) return;
    if (InterlockedIncrement(&g_pixBadCalls) <= 5)
        for (DWORD i = 0; i < n; ++i)
            if (out[i] != ref[i]) {
                ProxyLogLater(L"fast_sprites check: pixel %lu of %lu (value %04X, palette %08X, key %d): game %08X, ours %08X", i, n,
                              src[i], pal[src[i] & 0xFF], key, ref[i], out[i]);
                break;
            }
    InterlockedExchangeAdd(&g_pixBad, bad);
    memcpy(out, ref.get(), n * sizeof(DWORD));  // this sprite: the game's bytes
    if (g_fastPix != 2 && !InterlockedExchange(&g_pixBack, 1))
        ProxyLogLater(L"fast_sprites: a checked sprite differs from the game's conversion (another game version?): the game converts every later sprite");
}

// The whole conversion, to its `ret` (cdecl): every offset FastPix reads (+0xC and +0x40C in the image, +8 in the part,
// +0x24 in opt, slot 2 of the test's vtable), the pixel arithmetic, and that it writes only the output (*outp read
// once, never written back). SEH handler and cookie: addresses.
static const char kPixConv[] =
    "55 8B EC 6A FF 68 ?? ?? ?? ?? 64 A1 00 00 00 00 50 83 EC 18 56 57 A1 ?? ?? ?? ?? 33 C5 50 8D 45 F4 64 A3 00 00 00 00 "
    "8B 45 10 8B 00 89 45 F0 8B 45 08 33 F6 C7 45 FC 00 00 00 00 8B 10 8B 40 04 8B 48 08 8B 82 0C 04 00 00 83 C2 0C 89 55 DC "
    "8D 3C 48 8B 45 0C 89 7D E0 0F B7 48 02 0F B7 00 0F AF C8 89 4D E4 85 C9 0F 84 04 01 00 00 0F 1F 00 0F B7 0C 77 0F B6 C1 "
    "C1 E9 08 8B 04 82 89 45 10 8B 45 14 88 4D 13 8B 48 24 85 C9 74 27 8B 45 10 8D 55 EC 89 45 E8 89 45 EC 8B 01 52 8B 40 08 FF D0 "
    "84 C0 74 14 C7 45 0C 00 00 00 00 8B 4D 0C 89 4D 10 EB 08 8B 4D 10 EB 03 8B 4D E8 8A 55 10 8B C1 C1 E8 08 80 E2 F8 89 45 10 "
    "8B C1 C1 E8 10 C1 E9 18 89 45 E8 80 F9 F8 77 08 80 C1 06 80 E1 F8 EB 03 80 C9 FF 0F B6 D2 B8 81 80 80 80 0F B6 F9 0F AF D7 "
    "83 EA 80 F7 E2 B8 81 80 80 80 C1 EA 07 80 E2 F8 88 55 08 8B 55 10 81 E2 FC 00 00 00 0F AF D7 83 EA 80 F7 E2 B8 81 80 80 80 "
    "C1 EA 07 80 E2 FC 88 55 09 8B 55 E8 81 E2 F8 00 00 00 0F AF D7 83 EA 80 F7 E2 C1 EA 07 80 E2 F8 88 55 0A 80 F9 F8 77 0B 80 "
    "C1 06 80 E1 F8 88 4D 0B EB 04 C6 45 0B FF 8B 7D F0 46 8B 45 08 8B 55 DC 89 07 83 C7 04 89 7D F0 8B 7D E0 3B 75 E4 0F 82 FF "
    "FE FF FF 8B 4D F4 64 89 0D 00 00 00 00 59 5F 5E 8B E5 5D C3";
// the whole colour-key test FastPix does inline
static const char kPixKey[] =
    "55 8B EC 8B 45 08 8B C8 C1 E9 10 80 F9 F8 72 19 8B C8 C1 E9 08 80 F9 03 77 0F 3C F8 72 0B C1 E8 18 3C F8 72 04 B0 01 5D C3 32 C0 5D C3";
// the thunk in the test object's vtable: calls the function at [ecx+4] (the test) with the pixel
static const char kPixThunk[] =
    "55 8B EC 6A FF 68 ?? ?? ?? ?? 64 A1 00 00 00 00 50 A1 ?? ?? ?? ?? 33 C5 50 8D 45 F4 64 A3 00 00 00 00 8B 45 08 8B 49 04 "
    "C7 45 FC 00 00 00 00 FF 30 FF D1 83 C4 04 8B 4D F4 64 89 0D 00 00 00 00";

struct PixSites {
    const BYTE *conv, *key, *thunk, *call;  // call: the conversion's one call
};

// The three functions, each exactly once, and exactly one call of the conversion, followed by `add esp,10h` (the
// caller pops the 4 arguments, as for FastPix), in the n bytes of code at t. Returns nullptr, or why not.
static const char* FastPixFind(const BYTE* t, DWORD n, PixSites* s) {
    static char why[96];
    const struct {
        const char* pat;
        const BYTE** to;
        const char* what;
    } find[3] = {{kPixConv, &s->conv, "the sprite conversion"}, {kPixKey, &s->key, "the colour-key test"},
                 {kPixThunk, &s->thunk, "the colour-key thunk"}};
    for (const auto& w : find) {
        const BYTE* at[2];
        const int c = CodeFind(t, n, w.pat, at);
        if (c != 1) {
            snprintf(why, sizeof why, "%s found %d times, not once (another game version?)", w.what, c);
            return why;
        }
        *w.to = at[0];
    }
    const int c = CodeCalls(t, n, s->conv, &s->call);
    if (c != 1) {
        snprintf(why, sizeof why, "the sprite conversion called %d times, not once (another game version?)", c);
        return why;
    }
    if (n - (DWORD)(s->call - t) < 8 || memcmp(s->call + 5, "\x83\xC4\x10", 3))
        return "the sprite conversion's call is not followed by add esp,10h (another game version?)";
    return nullptr;
}

static void FastPixApply() {
    if (!g_fastPix) return;
    BYTE* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    const BYTE* text = nullptr;
    DWORD tn = 0;
    PixSites s{};
    const char* why = !CodeSection(base, &text, &tn) ? "Sims.exe has no .text section" : FastPixFind(text, tn, &s);
    if (why) {
        ProxyLogLater(L"fast_sprites: NOT applied: %hs", why);
        return;
    }
    BYTE* site[1] = {const_cast<BYTE*>(s.call)};
    g_pixOrig = (DWORD)(UINT_PTR)s.conv, g_pixThunk = (DWORD)(UINT_PTR)s.thunk, g_pixKey = (DWORD)(UINT_PTR)s.key;  // before FastPix can run
    BYTE call[5] = {0xE8};
    const int32_t rel = (int32_t)((UINT_PTR)&FastPix - (UINT_PTR)(site[0] + 5));
    memcpy(call + 1, &rel, 4);
    const BYTE* bytes[1] = {call};
    const DWORD lens[1] = {5};
    bool notRestored = false;
    why = CodeWrite(1, site, bytes, lens, &notRestored);
    if (notRestored) ProxyLogLater(L"fast_sprites: the code page's protection could not be restored (it stays writable)");
    if (why) {
        g_pixOrig = g_pixThunk = g_pixKey = 0;  // not applied: no counters at exit
        ProxyLogLater(L"fast_sprites: NOT applied: %hs", why);
        return;
    }
    const DWORD rc = (DWORD)(s.conv - base), rs = (DWORD)(s.call - base);
    if (g_fastPix == 2)
        ProxyLogLater(L"fast_sprites: applied (conversion at +0x%X, its call at +0x%X), every sprite checked against the game's conversion (fast_sprites_check=1)", rc, rs);
    else
        ProxyLogLater(L"fast_sprites: applied (conversion at +0x%X, its call at +0x%X): sprite pixels converted by the proxy (the first %ld with and %ld without the colour-key test checked against the game's)", rc, rs, kPixCheck, kPixCheck);
}

static bool g_r1080Want = false;

// the keys that patch the game at the late hook, for the log
static std::wstring LateNames() {
    const std::wstring s = std::wstring(g_r1080Want ? L", res_1080_15x" : L"") + (g_fastPix ? L", fast_sprites" : L"");
    return s.empty() ? s : s.substr(2);
}

// the code patches, once, at the game's first hooked call
static void R1080Late(const char* via) {
    if (!InterlockedExchange(&g_r1080Waiting, 0)) return;  // once, at the first hooked call
    R1080LetModLoaderCheck();
    FastPixApply();
    if (!g_r1080Want) return;
    bool notRestored = false;
    const char* why = R1080Apply(&notRestored);
    if (notRestored) ProxyLogLater(kR1080NotRestored);
    if (why) ProxyLogLater(L"res_1080_15x: NOT applied at the game's first %hs: %hs", via, why);
    else ProxyLogLater(L"%ls (sites at +0x%X and +0x%X; applied at the game's first %hs)", kR1080Applied, g_r1080RvaA, g_r1080RvaB, via);
}

static BOOL WINAPI R1080EnumDisplayDevicesA(LPCSTR device, DWORD i, DISPLAY_DEVICEA* dd, DWORD flags) {
    R1080Late("EnumDisplayDevicesA");
    return g_r1080DevNext(device, i, dd, flags);
}

static BOOL WINAPI R1080EnumDisplaySettingsA(LPCSTR device, DWORD mode, DEVMODEA* dm) {
    R1080Late("EnumDisplaySettingsA");
    return g_r1080SetNext(device, mode, dm);
}

// Sims.exe's import table slot of dll!"name" (by name where the table has names, else by the address the loader
// put there), or null
static DWORD* ImportSlot(const char* dll, const char* name) {
    BYTE* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return nullptr;
    HMODULE mod = GetModuleHandleA(dll);
    const FARPROC real = mod ? GetProcAddress(mod, name) : nullptr;
    for (auto* d = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); d->Name; ++d) {
        if (_stricmp(reinterpret_cast<const char*>(base + d->Name), dll) != 0) continue;
        auto* slot = reinterpret_cast<DWORD*>(base + d->FirstThunk);
        const auto* names = d->OriginalFirstThunk ? reinterpret_cast<const DWORD*>(base + d->OriginalFirstThunk) : nullptr;
        for (size_t i = 0; slot[i]; ++i) {
            const bool byName = names && names[i] && !(names[i] & IMAGE_ORDINAL_FLAG32) &&
                                !strcmp(reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names[i])->Name, name);
            if (byName || (real && slot[i] == (DWORD)(UINT_PTR)real)) return &slot[i];
        }
    }
    return nullptr;
}

// the import table slot (read-only memory) pointed at "hook"
static bool SetImportSlot(DWORD* slot, void* hook) {
    DWORD old = 0;
    if (!VirtualProtect(slot, 4, PAGE_READWRITE, &old)) return false;
    *slot = (DWORD)(UINT_PTR)hook;
    VirtualProtect(slot, 4, old, &old);
    return true;
}

// both hooks: the forward pointers and the waiting flag first, then the slots. False if neither could be set.
static bool R1080HookLate() {
    DWORD* dev = ImportSlot("user32.dll", "EnumDisplayDevicesA");
    DWORD* set = ImportSlot("user32.dll", "EnumDisplaySettingsA");
    if (dev) g_r1080DevNext = reinterpret_cast<EnumDisplayDevicesAFn>((UINT_PTR)*dev);
    if (set) g_r1080SetNext = reinterpret_cast<EnumDisplaySettingsAFn>((UINT_PTR)*set);
    if (!dev && !set) return false;
    g_r1080Waiting = 1;
    bool any = false;
    if (dev) any |= SetImportSlot(dev, (void*)&R1080EnumDisplayDevicesA);
    if (set) any |= SetImportSlot(set, (void*)&R1080EnumDisplaySettingsA);
    if (!any) g_r1080Waiting = 0;
    return any;
}

// Sims.exe carries the section of Steam's DRM wrapper (.bind): its code is encrypted until the game's entry point
static bool SimsWrapped() {
    BYTE* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
        if (!strncmp(reinterpret_cast<const char*>(sec[i].Name), ".bind", 8)) return true;
    return false;
}

// which Sims.exe this is, for reports after a game update: its link time stamp, image size, file size and DRM wrapper
static std::wstring SimsVersion(const wchar_t* exe) {
    BYTE* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    WIN32_FILE_ATTRIBUTE_DATA fa = {};
    const unsigned long long size =
        GetFileAttributesExW(exe, GetFileExInfoStandard, &fa) ? (unsigned long long)fa.nFileSizeHigh << 32 | fa.nFileSizeLow : 0;
    wchar_t b[200];
    swprintf(b, 200, L"Sims.exe: PE time stamp 0x%08lX, image size 0x%lX, file size %llu bytes, Steam DRM wrapper: %ls",
             nt->FileHeader.TimeDateStamp, nt->OptionalHeader.SizeOfImage, size, SimsWrapped() ? L"yes" : L"no");
    return b;
}

static std::wstring GetEnv(const wchar_t* name);

// ---- read_ahead (read_ahead=0 or defaults=0 turns it off) ----
// The game reads its object files (Objects.far, Trees.iff, ...) unbuffered, about 128 bytes a ReadFile: tens of
// thousands of calls per zoom level change. Sims.exe's ReadFile and SetFilePointer(Ex) on a read-only, synchronous
// .far / .iff handle inside the game's folder (not in its UserData folders, which the game writes) are served from a
// 32 KB window of the file (the same bytes); its CloseHandle drops the window. Every other handle, and any overlapped
// read, goes straight through.
// shortcut: the handle's own file pointer may stand at the window's end; only Sims.exe's imports know where the game
// is. Fine while nothing else reads these handles (the game's own file stream), revisit if another module does.
struct RaFile {
    LONGLONG pos = 0;    // where the game is in the file
    LONGLONG osPos = 0;  // where the handle's own file pointer is
    LONGLONG bufAt = 0;  // file offset of buf[0]
    DWORD bufLen = 0;
    BYTE buf[32768];
};
static CRITICAL_SECTION g_raCs;
static std::unordered_map<HANDLE, RaFile*> g_ra;  // handles seen: their window, or null (not one to window)
static decltype(&ReadFile) g_raRead = nullptr;
static decltype(&SetFilePointer) g_raSeek = nullptr;
static decltype(&SetFilePointerEx) g_raSeekEx = nullptr;
static decltype(&CloseHandle) g_raClose = nullptr;
static LONG g_raReads = 0, g_raFills = 0, g_raFiles = 0;
static wchar_t g_raDir[MAX_PATH] = L"";  // the folder whose files get a window, as GetFinalPathNameByHandleW gives it, with '\'

static bool RaSetDir(const wchar_t* dir) {
    HANDLE d = CreateFileW(dir, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (d == INVALID_HANDLE_VALUE) return false;
    const DWORD n = GetFinalPathNameByHandleW(d, g_raDir, MAX_PATH - 1, 0);
    CloseHandle(d);
    if (!n || n >= MAX_PATH - 1) return g_raDir[0] = 0, false;
    if (g_raDir[n - 1] != L'\\') g_raDir[n] = L'\\', g_raDir[n + 1] = 0;
    return true;
}

static bool RaReadOnlySync(HANDLE h) {
    typedef LONG(NTAPI * QueryObjectFn)(HANDLE, int, void*, ULONG, ULONG*);
    typedef LONG(NTAPI * QueryFileFn)(HANDLE, void*, void*, ULONG, int);
    static const auto qo = reinterpret_cast<QueryObjectFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryObject"));
    static const auto qf = reinterpret_cast<QueryFileFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationFile"));
    ULONG basic[14] = {}, mode = 0;  // OBJECT_BASIC_INFORMATION: [1] the granted access
    ULONG_PTR io[2] = {};            // IO_STATUS_BLOCK
    if (!qo || !qf || qo(h, 0, basic, sizeof basic, nullptr) != 0 || qf(h, io, &mode, sizeof mode, 16) != 0) return false;
    const bool write = (basic[1] & (FILE_WRITE_DATA | FILE_APPEND_DATA | GENERIC_WRITE | GENERIC_ALL)) != 0;
    // FILE_SYNCHRONOUS_IO_ALERT / _NONALERT: the handle keeps a file pointer; FILE_NO_INTERMEDIATE_BUFFERING: aligned reads only
    return !write && (mode & 0x30) && !(mode & 0x8);
}

// UserData, UserData2, ...: the game writes the neighbourhoods there, so no window that could go stale
static bool RaUserData(const wchar_t* rel) {
    if (_wcsnicmp(rel, L"UserData", 8)) return false;
    const wchar_t* r = rel + 8;
    while (*r >= L'0' && *r <= L'9') ++r;
    return *r == L'\\';
}

// the handle's window (under g_raCs), made at its first read or seek; null for a handle not to window
static RaFile* RaOf(HANDLE h) {
    const auto it = g_ra.find(h);
    if (it != g_ra.end()) return it->second;
    RaFile* f = nullptr;
    wchar_t p[MAX_PATH];
    const DWORD n = GetFinalPathNameByHandleW(h, p, MAX_PATH, 0);
    const wchar_t* ext = n > 4 && n < MAX_PATH ? p + n - 4 : L"";
    const size_t dn = wcslen(g_raDir);
    LARGE_INTEGER cur = {};
    if ((!_wcsicmp(ext, L".far") || !_wcsicmp(ext, L".iff")) && dn && !_wcsnicmp(p, g_raDir, dn) &&
        !RaUserData(p + dn) && GetFileType(h) == FILE_TYPE_DISK && RaReadOnlySync(h) &&
        g_raSeekEx(h, LARGE_INTEGER{}, &cur, FILE_CURRENT)) {
        f = new RaFile;
        f->pos = f->osPos = cur.QuadPart;
        ++g_raFiles;
    }
    g_ra[h] = f;
    return f;
}

// the handle's own file pointer moved to where the game is
static bool RaSync(RaFile* f, HANDLE h) {
    if (f->osPos == f->pos) return true;
    LARGE_INTEGER to;
    to.QuadPart = f->pos;
    if (!g_raSeekEx(h, to, nullptr, FILE_BEGIN)) return false;
    f->osPos = f->pos;
    return true;
}

// the handle left to the system from here on (an overlapped read, a failed call), its pointer where the game is
static void RaDrop(HANDLE h, RaFile* f) {
    RaSync(f, h);
    delete f;
    g_ra[h] = nullptr;
}

static BOOL WINAPI RaReadFile(HANDLE h, LPVOID out, DWORD n, LPDWORD got, LPOVERLAPPED ov) {
    EnterCriticalSection(&g_raCs);
    RaFile* f = RaOf(h);
    if (f && (ov || !got)) RaDrop(h, f), f = nullptr;
    if (!f) {
        LeaveCriticalSection(&g_raCs);
        return g_raRead(h, out, n, got, ov);
    }
    ++g_raReads;
    BYTE* o = static_cast<BYTE*>(out);
    DWORD done = 0;
    while (done < n) {
        if (f->pos >= f->bufAt && f->pos < f->bufAt + f->bufLen) {  // in the window
            const DWORD k = (DWORD)min((LONGLONG)(n - done), f->bufAt + f->bufLen - f->pos);
            memcpy(o + done, f->buf + (f->pos - f->bufAt), k);
            done += k, f->pos += k;
            continue;
        }
        const bool direct = n - done >= sizeof f->buf;  // a large read goes straight into the game's memory
        DWORD r = 0;
        if (!RaSync(f, h) || !g_raRead(h, direct ? o + done : f->buf, direct ? n - done : sizeof f->buf, &r, nullptr)) {
            RaDrop(h, f);  // the rest as the system does it, with its error
            LeaveCriticalSection(&g_raCs);
            DWORD more = 0;
            const BOOL ok = g_raRead(h, o + done, n - done, &more, nullptr);
            *got = done + more;
            return ok;
        }
        f->osPos = f->pos + r;
        if (direct) {
            done += r, f->pos += r;
            break;  // all of it, or the end of the file
        }
        ++g_raFills;
        f->bufAt = f->pos, f->bufLen = r;
        if (!r) break;  // the end of the file
    }
    *got = done;
    LeaveCriticalSection(&g_raCs);
    return TRUE;
}

static DWORD WINAPI RaSetFilePointer(HANDLE h, LONG lo, PLONG hi, DWORD method) {
    EnterCriticalSection(&g_raCs);
    RaFile* f = RaOf(h);
    if (f && (method == FILE_BEGIN || method == FILE_CURRENT)) {
        const LONGLONG to = (method == FILE_CURRENT ? f->pos : 0) + (hi ? ((LONGLONG)*hi << 32) | (DWORD)lo : (LONGLONG)lo);
        if (to >= 0 && (hi || to <= 0x7FFFFFFF)) {  // else the system's error
            f->pos = to;
            if (hi) *hi = (LONG)(to >> 32);
            LeaveCriticalSection(&g_raCs);
            SetLastError(NO_ERROR);
            return (DWORD)to;
        }
    }
    if (f && !RaSync(f, h)) RaDrop(h, f), f = nullptr;
    const DWORD r = g_raSeek(h, lo, hi, method);
    const DWORD e = GetLastError();
    if (f && (r != INVALID_SET_FILE_POINTER || e == NO_ERROR)) f->pos = f->osPos = ((LONGLONG)(hi ? (DWORD)*hi : 0) << 32) | r;
    LeaveCriticalSection(&g_raCs);
    SetLastError(e);
    return r;
}

static BOOL WINAPI RaSetFilePointerEx(HANDLE h, LARGE_INTEGER d, PLARGE_INTEGER out, DWORD method) {
    EnterCriticalSection(&g_raCs);
    RaFile* f = RaOf(h);
    if (f && (method == FILE_BEGIN || method == FILE_CURRENT)) {
        const LONGLONG to = (method == FILE_CURRENT ? f->pos : 0) + d.QuadPart;
        if (to >= 0) {
            f->pos = to;
            if (out) out->QuadPart = to;
            LeaveCriticalSection(&g_raCs);
            return TRUE;
        }
    }
    if (f && !RaSync(f, h)) RaDrop(h, f), f = nullptr;
    LARGE_INTEGER r = {};
    const BOOL ok = g_raSeekEx(h, d, &r, method);
    const DWORD e = GetLastError();
    if (f && ok) f->pos = f->osPos = r.QuadPart;
    if (ok && out) *out = r;
    LeaveCriticalSection(&g_raCs);
    SetLastError(e);
    return ok;
}

static BOOL WINAPI RaCloseHandle(HANDLE h) {
    EnterCriticalSection(&g_raCs);  // held over the close: the value may come back for the next file at once
    const auto it = g_ra.find(h);
    if (it != g_ra.end()) delete it->second, g_ra.erase(it);
    const BOOL r = g_raClose(h);
    const DWORD e = GetLastError();
    LeaveCriticalSection(&g_raCs);
    SetLastError(e);
    return r;
}

// all the import slots, or none: reads and seeks must both know the window
static bool RaHook(const std::wstring& gameDir) {
    DWORD* slot[4] = {ImportSlot("kernel32.dll", "ReadFile"), ImportSlot("kernel32.dll", "SetFilePointer"),
                      ImportSlot("kernel32.dll", "CloseHandle"), ImportSlot("kernel32.dll", "SetFilePointerEx")};
    void* const hook[4] = {(void*)&RaReadFile, (void*)&RaSetFilePointer, (void*)&RaCloseHandle, (void*)&RaSetFilePointerEx};
    if (!slot[0] || !slot[1] || !slot[2] || !RaSetDir(gameDir.c_str())) return false;
    const int n = slot[3] ? 4 : 3;
    DWORD old[4] = {};
    int open = 0;
    while (open < n && VirtualProtect(slot[open], 4, PAGE_READWRITE, &old[open])) ++open;
    if (open == n) {
        InitializeCriticalSection(&g_raCs);
        g_raRead = reinterpret_cast<decltype(g_raRead)>((UINT_PTR)*slot[0]);
        g_raSeek = reinterpret_cast<decltype(g_raSeek)>((UINT_PTR)*slot[1]);
        g_raClose = reinterpret_cast<decltype(g_raClose)>((UINT_PTR)*slot[2]);
        g_raSeekEx = slot[3] ? reinterpret_cast<decltype(g_raSeekEx)>((UINT_PTR)*slot[3]) : &SetFilePointerEx;
        for (int i = n; i-- > 0;) *slot[i] = (DWORD)(UINT_PTR)hook[i];  // the reads last
    }
    for (int i = open; i-- > 0;) VirtualProtect(slot[i], 4, old[i], &old[i]);
    return open == n;
}

// res_1080_15x and fast_sprites patch the game's code at the same late hook; read_ahead hooks imports at once
template <class Say>
static void Res1080(const std::wstring& ini, Say say) {
    const int def = GetPrivateProfileIntW(L"filter", L"defaults", 1, ini.c_str()) != 0 ? 1 : 0;  // like the layer
    g_r1080Want = GetPrivateProfileIntW(L"filter", L"res_1080_15x", def, ini.c_str()) != 0;
    if (!g_r1080Want) say(L"res_1080_15x: off (res_1080_15x=0, or defaults=0 without the key)");
    if (GetPrivateProfileIntW(L"filter", L"read_ahead", def, ini.c_str()))
        say(RaHook(ini.substr(0, ini.find_last_of(L"\\/"))) ? L"read_ahead: on: Sims.exe's reads of read-only .far / .iff files in the game folder through a 32 KB window"
                     : L"read_ahead: NOT applied: no ReadFile / SetFilePointer / CloseHandle entry in Sims.exe's import table, or the game folder not found");
    else say(L"read_ahead: off (read_ahead=0, or defaults=0 without the key)");
    g_fastPix = GetPrivateProfileIntW(L"filter", L"fast_sprites", def, ini.c_str()) ? (GetPrivateProfileIntW(L"filter", L"fast_sprites_check", 0, ini.c_str()) ? 2 : 1) : 0;
    if (g_fastPix) say(L"fast_sprites: on (applied at the game's first display call)");
    else say(L"fast_sprites: off (fast_sprites=0, or defaults=0 without the key)");
    const std::wstring namesS = LateNames();
    if (namesS.empty()) return;
    const wchar_t* names = namesS.c_str();
    // wrapped by Steam's DRM or not: the byte checks at the game's first display call decide
    if (!R1080HookLate())
        say(L"%ls: NOT applied: Sims.exe's import table has no EnumDisplayDevicesA / EnumDisplaySettingsA entry to wait for", names);
    else
        say(L"%ls: checked and applied at the game's first EnumDisplayDevicesA or EnumDisplaySettingsA", names);
}

// ---- Layer activation ----
static std::wstring GetEnv(const wchar_t* name) {
    wchar_t buf[4096];
    DWORD n = GetEnvironmentVariableW(name, buf, 4096);
    return (n && n < 4096) ? std::wstring(buf, n) : std::wstring();
}

// Adds item to a ';'-separated variable (front or back) unless it is already there. Returns the new value.
static std::wstring AddToList(const wchar_t* name, const std::wstring& item, bool front) {
    std::wstring v = GetEnv(name);
    std::wstring padded = L";" + v + L";";
    if (padded.find(L";" + item + L";") == std::wstring::npos) {
        v = v.empty() ? item : (front ? item + L";" + v : v + L";" + item);
        SetEnvironmentVariableW(name, v.c_str());
    }
    return v;
}

static DWORD IntegrityRid() {
    HANDLE tok = nullptr;
    DWORD rid = 0, len = 0;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
        BYTE buf[SECURITY_MAX_SID_SIZE + sizeof(TOKEN_MANDATORY_LABEL)];
        if (GetTokenInformation(tok, TokenIntegrityLevel, buf, sizeof buf, &len)) {
            auto* l = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buf);
            rid = *GetSidSubAuthority(l->Label.Sid, *GetSidSubAuthorityCount(l->Label.Sid) - 1);
        }
        CloseHandle(tok);
    }
    return rid;
}

static void Activate(HMODULE self) {
    wchar_t buf[MAX_PATH * 2] = {};
    DWORD n = GetModuleFileNameW(self, buf, MAX_PATH * 2);
    std::wstring dir(buf, n);
    dir.resize(dir.find_last_of(L"\\/"));

    wchar_t exe[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH * 2);
    if (_wcsicmp(exe, (dir + L"\\Sims.exe").c_str()) != 0) return;  // another program in this folder

    // once per process: the same file may be installed as version.dll and as msvfw32.dll at once; the first one loaded
    // marks the process (by its id, as child processes inherit the variable) and the other only forwards
    wchar_t pid[16];
    swprintf_s(pid, L"%lu", GetCurrentProcessId());
    if (GetEnv(L"RETICULAYER_PROXY") == pid) return;
    SetEnvironmentVariableW(L"RETICULAYER_PROXY", pid);

    std::wstring layerDir = dir;  // reticulayer.dll, reticulayer.ini and the manifest sit next to Sims.exe
    std::wstring outDir = dir + L"\\reticulayer";
    CreateDirectoryW(outDir.c_str(), nullptr);
    FILE* log = nullptr;
    _wfopen_s(&log, (outDir + L"\\version_proxy.log").c_str(), L"w");
    auto say = [&](const wchar_t* fmt, auto... args) {
        if (!log) return;
        fwprintf(log, fmt, args...);
        fputwc(L'\n', log);
    };
    SYSTEMTIME st;
    GetLocalTime(&st);
    say(L"Reticulayer proxy %ls %04d-%02d-%02d %02d:%02d:%02d in %ls", buf + dir.size() + 1, st.wYear, st.wMonth,
        st.wDay, st.wHour, st.wMinute, st.wSecond, exe);
    say(L"%ls", SimsVersion(exe).c_str());

    if (GetEnv(L"DISABLE_RETICULAYER") == L"1") {
        say(L"DISABLE_RETICULAYER=1: layer not enabled");
    } else if (GetFileAttributesW((layerDir + L"\\" LAYER_DLL).c_str()) == INVALID_FILE_ATTRIBUTES) {
        say(L"%ls not found: layer not enabled", (layerDir + L"\\" LAYER_DLL).c_str());
    } else if (!WriteIfDifferent(layerDir + L"\\" LAYER_JSON, kManifest, sizeof kManifest - 1)) {
        say(L"%ls could not be written: layer not enabled", (layerDir + L"\\" LAYER_JSON).c_str());
    } else {
        say(L"manifest %ls", (layerDir + L"\\" LAYER_JSON).c_str());
        std::wstring path = AddToList(L"VK_ADD_LAYER_PATH", layerDir, true);
        std::wstring layers = AddToList(L"VK_INSTANCE_LAYERS", LAYER_NAME, false);
        say(L"VK_ADD_LAYER_PATH=%ls", path.c_str());
        say(L"VK_INSTANCE_LAYERS=%ls", layers.c_str());
        DWORD rid = IntegrityRid();
        say(L"process integrity 0x%x%ls", rid,
            rid > SECURITY_MANDATORY_MEDIUM_RID ? L": above medium, the Vulkan loader ignores VK_ADD_LAYER_PATH" : L"");
        typedef const char*(__cdecl * WineVer)();
        const auto wv = reinterpret_cast<WineVer>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version"));
        if (wv) {
            say(L"Wine %hs: registry entry and bundled loader instead", wv());
            WineSetup(dir, outDir, layerDir + L"\\" LAYER_JSON, say);
        }
    }
    if (GetEnv(L"DISABLE_RETICULAYER") != L"1") {
        Res1080(layerDir + L"\\reticulayer.ini", say);
        wcscpy_s(g_proxyLog, (outDir + L"\\version_proxy.log").c_str());
    }
    if (log) fclose(log);
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) Activate(h);
    if (reason == DLL_PROCESS_DETACH && g_r1080Waiting)  // the hooked calls never came
        ProxyLogLater(L"%ls: NOT applied: the game never called EnumDisplayDevicesA / EnumDisplaySettingsA", LateNames().c_str());
    if (reason == DLL_PROCESS_DETACH && (g_r1080On || g_raRead || g_pixOrig) && g_proxyLog[0]) {  // counters, at the end
        FILE* f = nullptr;
        if (_wfopen_s(&f, g_proxyLog, L"a") == 0 && f) {
            if (g_r1080On) fwprintf(f, L"res_1080_15x: 1920x1080 given as 1280x720 %ld times this session\n", g_r1080Hits);
            if (g_raRead) fwprintf(f, L"read_ahead: %ld files windowed, %ld reads served, %ld window fills\n", g_raFiles, g_raReads, g_raFills);
            if (g_pixOrig) {
                LARGE_INTEGER fq;
                QueryPerformanceFrequency(&fq);
                fwprintf(f, L"fast_sprites: %ld sprites, %lld pixels converted in %.1f ms; %ld left to the game (another colour-key test)", g_pixCalls, g_pixCount, 1000.0 * g_pixTicks / fq.QuadPart, g_pixOther);
                fwprintf(f, L"; checked against the game's conversion: %ld sprites (the game took %.1f ms for them), %ld pixels differ, in %ld sprites", g_pixChecked, 1000.0 * g_pixRefTicks / fq.QuadPart, g_pixBad, g_pixBadCalls);
                if (g_pixBack) fwprintf(f, L"; then %ld sprites converted by the game", g_pixBackCalls);
                fputwc(L'\n', f);
            }
            fclose(f);
        }
    }
    return TRUE;
}
