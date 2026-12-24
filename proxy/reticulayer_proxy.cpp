// The Reticulayer proxy (built as msvfw32.dll): switches the Reticulayer Vulkan layer on in the stock game.
//
// Sims.exe imports MSVFW32.dll and VERSION.dll, neither a KnownDLL, so Windows loads a copy of either from the game
// folder before the game's own code runs (and long before the game loads vulkan-1.dll). This file works under both
// names: msvfw32.dll is the default, version.dll the fallback for when another mod already uses msvfw32.dll (and the
// other way round). DllMain then sets the Vulkan loader's environment variables for this process:
//   VK_ADD_LAYER_PATH  = <game>;...                 (the layer manifest's folder, see below)
//   VK_INSTANCE_LAYERS = ...;VK_LAYER_reticulayer  (enables it like an application-requested layer)
// The Vulkan loader only finds layers through manifest files, so the manifest is part of this DLL: each start
// writes it to <game>\VkLayer_reticulayer.json (only when its content differs), pointing at .\reticulayer.dll,
// i.e. <game>\reticulayer.dll. Nothing to install besides the two DLLs and reticulayer.ini, all next to Sims.exe
// (under Wine / Proton also reticulayer-wine-addon.dll, see below). Where the game cannot write in its folder
// (installed under Program Files), the manifest goes to %LOCALAPPDATA%\Reticulayer with the layer's full path, and so
// do the logs of both DLLs (rl_outdir.h).
// The file exports the functions of both DLLs, each forwarded to its own system DLL, whatever name it has. Installed
// under both names, only the first copy loaded does anything; the other only forwards.
//
// It only does this inside <folder of this DLL>\Sims.exe, and not when DISABLE_RETICULAYER=1. It writes
// what it did to <game>\reticulayer\reticulayer_proxy.log (overwritten each start).
//
// Under Wine / Proton (ntdll exports wine_get_version; nothing of this runs on Windows) two things stand in the way:
// Wine's own vulkan-1.dll loads no Windows layers, and the game runs elevated (integrity 0x3000), so the official
// loader ignores VK_ADD_LAYER_PATH and finds layers only through HKLM. There the proxy also
//   - writes HKLM\SOFTWARE\Khronos\Vulkan\ExplicitLayers: <manifest path> = 0 (REG_DWORD; the 32-bit view, in the
//     game's own Wine prefix; only when it is not already there),
//   - unpacks the official loader from <game>\reticulayer-wine-addon.dll to <game>\reticulayer\vulkan-1.dll (only when
//     that file differs) and loads it by its full path, so that the game's later LoadLibrary("vulkan-1.dll") gets that
//     module instead of Wine's (needs vulkan-1=n,b in WINEDLLOVERRIDES, or Wine 11 loads its own anyway; logged),
//   - logs the registered Vulkan drivers, sets VK_LOADER_DEBUG=error,warn,layer and copies the loader's messages
//     (OutputDebugString) to <game>\reticulayer\vulkan_loader.log (overwritten each start, at most 1 MiB).
//
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <memory>
#include <new>
#include <string>
#include <vector>

#include "../rl_outdir.h"
#include "cursors.h"

#ifndef RL_VERSION
#define RL_VERSION "unknown"  // build.bat passes git describe
#endif
#define LAYER_NAME L"VK_LAYER_reticulayer"
#define LAYER_JSON L"VkLayer_reticulayer.json"
#define LAYER_DLL L"reticulayer.dll"

// The layer manifest; library_path is relative to the manifest's folder.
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

// The manifest for another folder than the game's: library_path = the full path of dll (UTF-8, JSON-escaped).
static std::string ManifestFor(const std::wstring& dll) {
    std::string m = kManifest, path;
    char u[MAX_PATH * 6];
    const int n = WideCharToMultiByte(CP_UTF8, 0, dll.c_str(), (int)dll.size(), u, sizeof u, nullptr, nullptr);
    for (int i = 0; i < n; ++i) path += u[i] == '\\' ? std::string("\\\\") : std::string(1, u[i]);
    const std::string rel = ".\\\\reticulayer.dll";
    return m.replace(m.find(rel), rel.size(), path);
}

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

// The bundled loader: <game>\reticulayer-wine-addon.dll carries it as resource VULKAN_LOADER
// (proxy\reticulayer-wine-addon.rc, no code). It is written to <outDir>\vulkan-1.dll unless that file
// already holds exactly those bytes; the file must keep the name vulkan-1.dll, as the game's
// LoadLibrary("vulkan-1.dll") matches loaded modules by name. Returns its path, or an empty string when there is no
// loader to load.
template <class Say>
static std::wstring UnpackLoader(const std::wstring& dir, const std::wstring& outDir, Say say) {
    const std::wstring pack = dir + L"\\reticulayer-wine-addon.dll", loader = outDir + L"\\vulkan-1.dll";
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
        // Wine marks its own PE DLLs with this text right after the DOS header
        if (m && !memcmp(reinterpret_cast<const char*>(m) + sizeof(IMAGE_DOS_HEADER), "Wine builtin DLL", 16))
            say(L"  but Wine loaded its OWN vulkan-1.dll instead (no layers): add vulkan-1=n,b to WINEDLLOVERRIDES");
    }
}

// ---- Finding the game's code (fast_sprites, smooth_sims, native_res) ----
// Every place a code patch changes or relies on is found by its bytes in Sims.exe's .text, not at a fixed address, so
// the patches survive an update that only moves the code. A pattern is two hex digits per byte, "??" for any byte: only
// where the loader or the linker writes an address (absolute addresses, rel32 targets). Everything else is exact,
// instructions and struct and stack offsets alike, so a changed function is not found and its patch is left out.

// the section of the module at base by its name (.text: the code), or false
static bool CodeSection(const BYTE* base, const BYTE** text, DWORD* size, const char* name = ".text") {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
        if (!strncmp(reinterpret_cast<const char*>(sec[i].Name), name, 8)) {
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

// ---- res_1080_15x (res_1080_15x=0 turns it off): the 1920x1080 setting draws the UI at 1.5x ----
// The game works with two whole numbers. Its layout is the chosen mode's size divided by floor(height / 600): 1920x1080
// gives a 1920x1080 layout, 1280x720 a 1280x720 one (as 3840x2160 does). In fullscreen it then draws at the screen's
// size divided by the layout's, rounded up, and shrinks the picture to the screen. So on a 1080-line screen 1920x1080
// is drawn at 1x, but 1280x720 (not in the game's list there) at 2x (1.5 rounded up, 2560x1440) and shown at 1.5x. With
// the key, the game gets 1280x720 as the mode's size whenever the chosen mode is 1920x1080 (the list still shows
// 1920x1080, and saves it by that name). On a 4K screen 1920x1080 then looks like 3840x2160.
// No code is changed: the game's window setup (Sims.exe 1.10.7 VA 0x6F21A0) builds its mode list anew with
// EnumDisplayMonitors (the callback's parameter is the object that holds the list), then reads the chosen mode's size
// from it, the only place that does; everything else goes by the names. So the call is hooked in Sims.exe's import
// table, and once it returns, the list's 1920x1080 entries get the numbers 1280x720. The list is found by what it holds
// (R1080List), not at a fixed offset.
static wchar_t g_proxyLog[MAX_PATH * 2] = L"";

// one more line in reticulayer_proxy.log after the start (the file is closed then)
static void ProxyLogLater(const wchar_t* fmt, ...) {
    FILE* f = nullptr;
    if (!g_proxyLog[0] || _wfopen_s(&f, g_proxyLog, L"a, ccs=UTF-8") != 0 || !f) return;
    va_list ap;
    va_start(ap, fmt);
    vfwprintf(f, fmt, ap);
    va_end(ap);
    fputwc(L'\n', f);
    fclose(f);
}

// the game's std::string (MSVC, 32-bit) and one mode: its name and its size
struct GameMode {
    union {
        char text[16];     // up to 15 characters
        const char* heap;  // more
    };
    DWORD len, cap;
    short w, h;
};
static_assert(sizeof(GameMode) == 0x1C, "the game's modes are 1Ch bytes apart");

// n bytes at p are ordinary writable memory (heap or data)
static bool Writable(DWORD p, DWORD n) {
    if (!p || p + n < p) return false;
    for (DWORD q = p; q < p + n;) {
        MEMORY_BASIC_INFORMATION m;
        if (!VirtualQuery(reinterpret_cast<void*>((UINT_PTR)q), &m, sizeof m) || m.State != MEM_COMMIT ||
            (m.Protect != PAGE_READWRITE && m.Protect != PAGE_WRITECOPY && m.Protect != PAGE_EXECUTE_READWRITE))
            return false;
        const DWORD end = (DWORD)(UINT_PTR)m.BaseAddress + (DWORD)m.RegionSize;
        if (end <= q) return false;
        q = end;
    }
    return true;
}

// The modes from b to e: how many are named 1920x1080 (they get the size 1280x720), or -1 if this is no mode list: every
// entry's name must begin with its own size ("1024x768 (4:3)"), or be a 1920x1080 changed before.
static int R1080Modes(DWORD b, DWORD e) {
    if (e <= b || b % 4 || (e - b) % sizeof(GameMode) || e - b > 0x4000 || !Writable(b, e - b)) return -1;
    auto* const first = reinterpret_cast<GameMode*>((UINT_PTR)b);
    auto* const last = reinterpret_cast<GameMode*>((UINT_PTR)e);
    static const char k1080[] = "1920x1080 (";
    auto is1080 = [](const GameMode* m) { return !strncmp(m->cap > 15 ? m->heap : m->text, k1080, sizeof k1080 - 1); };
    for (const GameMode* m = first; m < last; ++m) {
        char size[32];
        const int n = snprintf(size, sizeof size, "%dx%d (", m->w, m->h);
        if (m->len <= (DWORD)n || m->len > m->cap || m->cap > 255 ||
            (m->cap > 15 && !Writable((DWORD)(UINT_PTR)m->heap, m->len + 1)))
            return -1;
        if (strncmp(m->cap > 15 ? m->heap : m->text, size, n) && !(is1080(m) && m->w == 1280 && m->h == 720)) return -1;
    }
    int count = 0;
    for (GameMode* m = first; m < last; ++m)
        if (is1080(m)) m->w = 1280, m->h = 720, ++count;
    return count;
}

// The mode lists of the game's window object: it holds begin and end of its monitors (in 1.10.7 at +184h, 60h bytes
// each), and every monitor begin and end of its modes (at +54h). Both are looked for at every offset. After a match the
// next pair (end and the end of the reserved memory) is skipped: old entries may lie there. Returns the number of
// 1920x1080 entries, or -1: no mode list found.
static int R1080List(DWORD object) {
    for (DWORD o = object; o < object + 0x400 && Writable(o, 8); o += 4) {
        const DWORD* mon = reinterpret_cast<const DWORD*>((UINT_PTR)o);
        if (mon[1] <= mon[0] || mon[0] % 4 || mon[1] - mon[0] > 0x4000 || !Writable(mon[0], mon[1] - mon[0])) continue;
        int count = -1;
        for (DWORD i = mon[0]; i + 8 <= mon[1]; i += 4) {
            const DWORD* modes = reinterpret_cast<const DWORD*>((UINT_PTR)i);
            const int c = R1080Modes(modes[0], modes[1]);
            if (c >= 0) count = (count < 0 ? 0 : count) + c, i += 4;
        }
        if (count >= 0) return count;
    }
    return -1;
}

typedef BOOL(WINAPI* EnumDisplayMonitorsFn)(HDC, LPCRECT, MONITORENUMPROC, LPARAM);
static EnumDisplayMonitorsFn g_r1080Next = nullptr;
static int g_r1080State = 0;  // the last result: 0 not called yet, 1 no list, 2 no 1920x1080 in it, 3 applied

static BOOL WINAPI R1080EnumDisplayMonitors(HDC dc, LPCRECT clip, MONITORENUMPROC fn, LPARAM object) {
    const BOOL r = g_r1080Next(dc, clip, fn, object);
    const int n = R1080List((DWORD)object);
    const int state = n < 0 ? 1 : n ? 3 : 2;
    if (state != g_r1080State)
        ProxyLogLater(state == 1   ? L"res_1080_15x: NOT applied: the game's list of resolutions was not found as expected (another game version?)"
                      : state == 2 ? L"res_1080_15x: the game's list of resolutions has no 1920x1080: nothing to change"
                                   : L"res_1080_15x: the 1920x1080 setting uses the 1280x720 layout (UI at 1.5x on a 1080-line screen)");
    g_r1080State = state;
    return r;
}

// ---- The code patches (fast_sprites, native_res step 2) wait for the game's first display call ----
// Steam's DRM wrapper (section .bind) and EA's copy protection (.ooa) keep Sims.exe's code encrypted until just before
// the game's entry point: at our DllMain no site matches yet. So the code patches wait for the game's first call of
// EnumDisplayDevicesA or EnumDisplaySettingsA (through Sims.exe's import table); their byte searches decide there. The
// window setup (VA 0x6F21A0) calls EnumDisplayDevicesA before it uses the default mode name; EnumDisplaySettingsA (an
// older display check, which can be skipped) is hooked too, so whichever comes first applies them. SimsModLoader's
// check must come first (below).
typedef BOOL(WINAPI* EnumDisplayDevicesAFn)(LPCSTR, DWORD, DISPLAY_DEVICEA*, DWORD);
typedef BOOL(WINAPI* EnumDisplaySettingsAFn)(LPCSTR, DWORD, DEVMODEA*);
static EnumDisplayDevicesAFn g_lateDevNext = nullptr;
static EnumDisplaySettingsAFn g_lateSetNext = nullptr;
static volatile LONG g_lateWaiting = 0;  // 1: the patch waits for the first hooked call

static DWORD* ImportSlot(const char* dll, const char* name);
static bool SetImportSlot(DWORD* slot, void* hook);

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
static void LetModLoaderCheck() {
    DWORD* slot = ImportSlot("winmm.dll", "timeGetTime");
    const BYTE* text = nullptr;
    DWORD tn = 0;
    const BYTE* ret = CodeSection(reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr)), &text, &tn)
                          ? static_cast<const BYTE*>(memchr(text, 0xC3, tn))
                          : nullptr;
    if (slot && ret) CallFromGame(reinterpret_cast<FARPROC>((UINT_PTR)*slot), ret);
}

// ---- fast_sprites (fast_sprites=0 turns it off) ----
// The game's sprite pixel conversion (in Sims.exe 1.10.7 VA 0x679C30, its one call at 0x67A7F0; found by their bytes,
// FastPixFind) done by FastPix. Each pixel is a palette index and an alpha byte; the game makes it premultiplied 32-bit
// colour at 5-6-5 precision, with a virtual call per pixel to a colour-key test. A zoom level change converts every
// sprite of the new level, the larger part of its pause. FastPix gives the same bytes, with the colour-key test inline
// when it is the game's (thunk 0x406070 -> test 0x7396B0: magenta at full alpha is left out); any other test: the
// game's own conversion. Up to the first kPixCheck sprites with the colour-key test and the first kPixCheck without
// also go through the game's conversion, into a copy, and every pixel is compared: if one differs (the search pins the
// conversion's code, not the data it reads), that sprite gets the game's bytes and every later one goes to the game's
// conversion. That checks only the pixel values those sprites hold. fast_sprites_check=1 (debug): every sprite is
// checked, and every differing one gets the game's bytes (reticulayer_proxy.log at exit).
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
    // alpha above 0xF8 is full (the colour only rounded to 5-6-5): from a table; below 2 is none: 0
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

#include "smoothsims.h"

// ---- native_res (native_res=0 turns it off): with no resolution saved, the screen's own one ----
// The game saves its resolution as the mode's name ("3840x2160 (16:9)") in UserData\Options.iff. Without one (first
// start: the template Options.iff holds none) it takes the text "1024x768 (4:3)" from its .rdata (Sims.exe 1.10.7 VA
// 0x97EDAC: the options' static init, constructor, load of an old record and reset), and uses that text again as the
// fallback when the saved name is not in the monitor's mode list (DefaultModeName, VA 0x4325E0, called by the window
// setup and the graphics page, which then store it). native_res:
// 1. at start (DllMain, before the game's static init; .rdata is not encrypted by Steam's DRM wrapper, and
//    SimsModLoader hashes only .text) blanks that text: no saved name is now the empty name, which no mode matches;
//    a saved "1024x768 (4:3)" still matches and is used;
// 2. at the late hook, DefaultModeName's push of the text gets the native mode's name instead, by the game's own rule
//    (NativeModeName), so the window setup finds it in the list, uses it and stores it as the setting.
// Step 1 alone (step 2 not found) gives the monitor's full size: the game's path when no name matches.
static bool g_nativeWant = false;
static const BYTE* g_nativeText = nullptr;  // the game's default name, blanked at start
static char g_nativeName[32] = "";          // what DefaultModeName gives the game
static const char kNativeDefault[] = "31 30 32 34 78 37 36 38 20 28 34 3A 33 29 00";  // "1024x768 (4:3)" and its 0

// The game's name for the largest mode it lists for a w x h monitor (Sims.exe 1.10.7 VA 0x6EFB20): the full width, the
// height at most 3/4 of it, "%dx%d (%d:%d)" with the aspect in ninths rounded (12 ninths: 4:3). Empty below 600 lines:
// the game lists nothing then.
static void NativeModeName(int w, int h, char* out, size_t n) {
    if (h > w * 3 / 4) h = w * 3 / 4;
    *out = 0;
    if (h < 600) return;
    const int a = (h / 2 + w * 9) / h;
    snprintf(out, n, "%dx%d (%d:%d)", w, h, a == 12 ? 4 : a, a == 12 ? 3 : 9);
}

// step 1, at start. Returns nullptr, or why not.
static const char* NativeBlank() {
    const BYTE* rd = nullptr;
    DWORD n = 0;
    const BYTE* at[2];
    if (!CodeSection(reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr)), &rd, &n, ".rdata")) return "Sims.exe has no .rdata section";
    if (CodeFind(rd, n, kNativeDefault, at) != 1) return "the default mode name was not found exactly once (another game version?)";
    DWORD old = 0;
    if (!VirtualProtect(const_cast<BYTE*>(at[0]), 1, PAGE_READWRITE, &old)) return "VirtualProtect FAILED";
    *const_cast<BYTE*>(at[0]) = 0;
    VirtualProtect(const_cast<BYTE*>(at[0]), 1, old, &old);
    g_nativeText = at[0];
    return nullptr;
}

// step 2, at the late hook, only after step 1 succeeded (g_nativeText set). The game's process is DPI aware by then;
// the primary monitor is read system aware all the same, as the game reads it. Returns nullptr, or why not.
// shortcut: the primary monitor only; a game on another monitor (its `monitor` option) gets that monitor's full size
// unstored. Read the game's chosen monitor if that is ever reported.
static const char* NativeApply(bool* notRestored) {
    *notRestored = false;
    // DefaultModeName: push ebp; mov ebp,esp; push ecx; mov ecx,[ebp+8]; push <the text>; call <string from text>;
    // mov eax,[ebp+8]; mov esp,ebp; pop ebp; ret
    char pat[96];
    const DWORD v = (DWORD)(UINT_PTR)g_nativeText;
    snprintf(pat, sizeof pat, "55 8B EC 51 8B 4D 08 68 %02X %02X %02X %02X E8 ?? ?? ?? ?? 8B 45 08 8B E5 5D C3", v & 0xFF,
             v >> 8 & 0xFF, v >> 16 & 0xFF, v >> 24);
    const BYTE* text = nullptr;
    DWORD tn = 0;
    const BYTE* at[2];
    if (!CodeSection(reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr)), &text, &tn)) return "Sims.exe has no .text section";
    if (CodeFind(text, tn, pat, at) != 1) return "the fallback that gives the default mode name was not found as expected (another game version?)";
    typedef DPI_AWARENESS_CONTEXT(WINAPI * SetCtx)(DPI_AWARENESS_CONTEXT);
    const auto set = reinterpret_cast<SetCtx>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetThreadDpiAwarenessContext"));
    const DPI_AWARENESS_CONTEXT was = set ? set(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE) : nullptr;
    MONITORINFO mi = {sizeof mi};
    const BOOL got = GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi);
    if (was) set(was);
    if (!got) return "the primary monitor's size could not be read";
    NativeModeName(mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top, g_nativeName, sizeof g_nativeName);
    if (!g_nativeName[0]) return "the primary monitor has fewer than 600 lines (the game lists no mode)";
    BYTE* site[1] = {const_cast<BYTE*>(at[0]) + 8};
    const DWORD name = (DWORD)(UINT_PTR)g_nativeName;
    const BYTE* bytes[1] = {reinterpret_cast<const BYTE*>(&name)};
    const DWORD lens[1] = {4};
    return CodeWrite(1, site, bytes, lens, notRestored);
}

// the mouse cursors (cursors.h), through the game's import table
static bool HookCursors() {
    DWORD* slot = ImportSlot("user32.dll", "LoadCursorFromFileA");
    if (!slot) return false;
    g_cursorNext = reinterpret_cast<LoadCursorFromFileAFn>((UINT_PTR)*slot);
    if (SetImportSlot(slot, (void*)&CursorLoad)) return true;
    g_cursorNext = nullptr;
    return false;
}

// the keys that patch the game at the late hook, for the log
static std::wstring LateNames() {
    const std::wstring s = std::wstring(g_fastPix ? L", fast_sprites" : L"") +
                           (g_smoothWant ? L", smooth_sims" : L"") +
                           (g_nativeWant ? L", native_res's fallback" : L"");  // (its first step is done at start)
    return s.empty() ? s : s.substr(2);
}

// the code patches, once, at the game's first hooked call
static void LatePatches() {
    if (!InterlockedExchange(&g_lateWaiting, 0)) return;
    LetModLoaderCheck();
    FastPixApply();
    SmoothApply();
    bool notRestored = false;
    const char* why = nullptr;
    if (g_nativeWant) {
        why = NativeApply(&notRestored);
        if (notRestored) ProxyLogLater(L"native_res: the code page's protection could not be restored (it stays writable)");
        if (why) ProxyLogLater(L"native_res: fallback NOT applied: %hs (with no resolution saved, the game takes the monitor's full size without storing it)", why);
        else ProxyLogLater(L"native_res: with no resolution saved, the game takes \"%hs\" (the primary monitor's own mode)", g_nativeName);
    }
}

static BOOL WINAPI LateEnumDisplayDevicesA(LPCSTR device, DWORD i, DISPLAY_DEVICEA* dd, DWORD flags) {
    LatePatches();
    return g_lateDevNext(device, i, dd, flags);
}

static BOOL WINAPI LateEnumDisplaySettingsA(LPCSTR device, DWORD mode, DEVMODEA* dm) {
    LatePatches();
    return g_lateSetNext(device, mode, dm);
}

// The slot of dll!name in the game's original import table, found in .rdata by its descriptor (the DLL's name) and the
// function's name, for a Sims.exe whose header lists another import directory: EA's copy protection lists only its own
// DLL there and fills the game's table itself while the game starts. Only a slot it has already filled counts (holds
// real): a hook set before that would be overwritten.
static DWORD* OriginalImportSlot(BYTE* base, const char* dll, const char* name, FARPROC real) {
    const BYTE* rd = nullptr;
    DWORD n = 0;
    if (!real || !CodeSection(base, &rd, &n, ".rdata")) return nullptr;
    const DWORD lo = (DWORD)(rd - base), hi = lo + n;  // names are read only inside .rdata
    const size_t len = strlen(dll);
    auto inRd = [&](DWORD rva, DWORD size) { return rva >= lo && rva < hi && size <= hi - rva; };
    for (DWORD o = 0; o + sizeof(IMAGE_IMPORT_DESCRIPTOR) <= n; o += 4) {
        const auto* d = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(rd + o);
        if (!inRd(d->Name, (DWORD)len + 1) || !inRd(d->OriginalFirstThunk, 4) || !d->FirstThunk ||
            _strnicmp(reinterpret_cast<const char*>(base + d->Name), dll, len + 1))
            continue;
        const auto* names = reinterpret_cast<const DWORD*>(base + d->OriginalFirstThunk);
        for (DWORD i = 0; inRd(d->OriginalFirstThunk + 4 * i, 4) && names[i]; ++i)
            if (!(names[i] & IMAGE_ORDINAL_FLAG32) && inRd(names[i] + 2, 1) &&
                !strncmp(reinterpret_cast<const char*>(base + names[i] + 2), name, hi - names[i] - 2)) {
                DWORD* slot = reinterpret_cast<DWORD*>(base + d->FirstThunk) + i;
                return *slot == (DWORD)(UINT_PTR)real ? slot : nullptr;
            }
    }
    return nullptr;
}

// Sims.exe's import table slot of dll!"name" (by name where the table has names, else by the address the loader
// put there), or null
static DWORD* ImportSlot(const char* dll, const char* name) {
    BYTE* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    HMODULE mod = GetModuleHandleA(dll);
    const FARPROC real = mod ? GetProcAddress(mod, name) : nullptr;
    for (auto* d = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); dir.VirtualAddress && d->Name; ++d) {
        if (_stricmp(reinterpret_cast<const char*>(base + d->Name), dll) != 0) continue;
        auto* slot = reinterpret_cast<DWORD*>(base + d->FirstThunk);
        const auto* names = d->OriginalFirstThunk ? reinterpret_cast<const DWORD*>(base + d->OriginalFirstThunk) : nullptr;
        for (size_t i = 0; slot[i]; ++i) {
            const bool byName = names && names[i] && !(names[i] & IMAGE_ORDINAL_FLAG32) &&
                                !strcmp(reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names[i])->Name, name);
            if (byName || (real && slot[i] == (DWORD)(UINT_PTR)real)) return &slot[i];
        }
    }
    return OriginalImportSlot(base, dll, name, real);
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
static bool HookLate() {
    DWORD* dev = ImportSlot("user32.dll", "EnumDisplayDevicesA");
    DWORD* set = ImportSlot("user32.dll", "EnumDisplaySettingsA");
    if (dev) g_lateDevNext = reinterpret_cast<EnumDisplayDevicesAFn>((UINT_PTR)*dev);
    if (set) g_lateSetNext = reinterpret_cast<EnumDisplaySettingsAFn>((UINT_PTR)*set);
    if (!dev && !set) return false;
    g_lateWaiting = 1;
    bool any = false;
    if (dev) any |= SetImportSlot(dev, (void*)&LateEnumDisplayDevicesA);
    if (set) any |= SetImportSlot(set, (void*)&LateEnumDisplaySettingsA);
    if (!any) g_lateWaiting = 0;
    return any;
}

// Sims.exe has the section: .bind (Steam's DRM wrapper) or .ooa (EA's copy protection)
static bool SimsHasSection(const char* name) {
    BYTE* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
        if (!strncmp(reinterpret_cast<const char*>(sec[i].Name), name, 8)) return true;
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
    swprintf(b, 200, L"Sims.exe: PE time stamp 0x%08lX, image size 0x%lX, file size %llu bytes, Steam DRM wrapper: %ls%ls",
             nt->FileHeader.TimeDateStamp, nt->OptionalHeader.SizeOfImage, size, SimsHasSection(".bind") ? L"yes" : L"no",
             SimsHasSection(".ooa") ? L", EA copy protection: yes" : L"");
    return b;
}

static std::wstring GetEnv(const wchar_t* name);

// the keys that change the game itself: res_1080_15x, fast_sprites, smooth_sims and native_res
template <class Say>
static void GamePatches(const std::wstring& ini, Say say) {
    if (!GetPrivateProfileIntW(L"filter", L"res_1080_15x", 1, ini.c_str())) say(L"res_1080_15x: off (res_1080_15x=0)");
    else {
        DWORD* slot = ImportSlot("user32.dll", "EnumDisplayMonitors");
        if (slot) g_r1080Next = reinterpret_cast<EnumDisplayMonitorsFn>((UINT_PTR)*slot);
        if (!slot || !SetImportSlot(slot, (void*)&R1080EnumDisplayMonitors)) {
            g_r1080Next = nullptr;
            say(L"res_1080_15x: NOT applied: Sims.exe's import table has no EnumDisplayMonitors entry to hook (or, with EA's"
                L" copy protection, not filled in yet)");
        } else
            say(L"res_1080_15x: on (applied when the game lists its resolutions)");
    }
    g_fastPix = GetPrivateProfileIntW(L"filter", L"fast_sprites", 1, ini.c_str()) ? (GetPrivateProfileIntW(L"filter", L"fast_sprites_check", 0, ini.c_str()) ? 2 : 1) : 0;
    if (g_fastPix) say(L"fast_sprites: on (applied at the game's first display call)");
    else say(L"fast_sprites: off (fast_sprites=0)");
    const int smooth = GetPrivateProfileIntW(L"filter", L"smooth_sims", 1, ini.c_str());
    g_smoothWant = smooth != 0, g_smoothLog = smooth == 2;
    if (g_smoothWant) say(L"smooth_sims: on (applied at the game's first display call)");
    else say(L"smooth_sims: off (smooth_sims=0)");
    if (GetPrivateProfileIntW(L"filter", L"enabled", 1, ini.c_str()) && GetPrivateProfileIntW(L"filter", L"ui_redraw", 1, ini.c_str())) {
        g_cursorSize = std::max(0, (int)GetPrivateProfileIntW(L"filter", L"cursor_size", 0, ini.c_str()));
        if (HookCursors()) say(L"mouse cursors: redrawn when the game loads them (ui_redraw)");
        else say(L"mouse cursors: NOT redrawn: Sims.exe's import table has no LoadCursorFromFileA entry to hook (or, with EA's"
                 L" copy protection, not filled in yet)");
    }
    g_nativeWant = GetPrivateProfileIntW(L"filter", L"native_res", 1, ini.c_str()) != 0;
    if (!g_nativeWant) say(L"native_res: off (native_res=0)");
    else if (const char* why = NativeBlank()) {
        say(L"native_res: NOT applied: %hs", why);
        g_nativeWant = false;
    } else
        say(L"native_res: the game's default resolution name blanked (no resolution saved: the screen's own mode)");
    const std::wstring namesS = LateNames();
    if (namesS.empty()) return;
    const wchar_t* names = namesS.c_str();
    if (!HookLate())
        say(L"%ls: NOT applied: Sims.exe's import table has no EnumDisplayDevicesA / EnumDisplaySettingsA entry to wait for"
            L" (or, with EA's copy protection, not filled in yet)", names);
    else
        say(L"%ls: checked and applied at the game's first EnumDisplayDevicesA or EnumDisplaySettingsA", names);
}

// ---- Layer activation ----
static std::wstring GetEnv(const wchar_t* name) {
    std::wstring v(GetEnvironmentVariableW(name, nullptr, 0), L'\0');  // with the ending zero; 0: not set
    if (!v.empty()) v.resize(GetEnvironmentVariableW(name, &v[0], (DWORD)v.size()));
    return v;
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

    // once per process: the first copy loaded marks it by its id (child processes inherit the variable)
    wchar_t pid[16];
    swprintf_s(pid, L"%lu", GetCurrentProcessId());
    if (GetEnv(L"RETICULAYER_PROXY") == pid) return;
    SetEnvironmentVariableW(L"RETICULAYER_PROXY", pid);

    std::wstring layerDir = dir;  // reticulayer.dll and reticulayer.ini sit next to Sims.exe
    const std::wstring outDir = OutDir(dir);
    FILE* log = nullptr;
    _wfopen_s(&log, (outDir + L"\\reticulayer_proxy.log").c_str(), L"w, ccs=UTF-8");  // (paths in any script)
    auto say = [&](const wchar_t* fmt, auto... args) {
        if (!log) return;
        fwprintf(log, fmt, args...);
        fputwc(L'\n', log);
    };
    SYSTEMTIME st;
    GetLocalTime(&st);
    say(L"Reticulayer proxy " TEXT(RL_VERSION) L" %ls %04d-%02d-%02d %02d:%02d:%02d in %ls", buf + dir.size() + 1, st.wYear, st.wMonth,
        st.wDay, st.wHour, st.wMinute, st.wSecond, exe);
    say(L"%ls", SimsVersion(exe).c_str());
    if (outDir != dir + L"\\reticulayer") say(L"the game folder is read-only: logs in %ls", outDir.c_str());
    // the manifest: next to Sims.exe, or (game folder read-only) beside the logs, with the layer's full path
    auto manifest = [&]() -> std::wstring {
        if (WriteIfDifferent(layerDir + L"\\" LAYER_JSON, kManifest, sizeof kManifest - 1)) return layerDir;
        const std::string m = ManifestFor(layerDir + L"\\" LAYER_DLL);
        return WriteIfDifferent(outDir + L"\\" LAYER_JSON, m.data(), m.size()) ? outDir : std::wstring();
    };
    std::wstring manDir;

    if (GetEnv(L"DISABLE_RETICULAYER") == L"1") {
        say(L"DISABLE_RETICULAYER=1: layer not enabled");
    } else if (GetFileAttributesW((layerDir + L"\\" LAYER_DLL).c_str()) == INVALID_FILE_ATTRIBUTES) {
        say(L"%ls not found: layer not enabled", (layerDir + L"\\" LAYER_DLL).c_str());
    } else if ((manDir = manifest()).empty()) {
        say(L"%ls could not be written: layer not enabled", (outDir + L"\\" LAYER_JSON).c_str());
    } else {
        say(L"manifest %ls", (manDir + L"\\" LAYER_JSON).c_str());
        std::wstring path = AddToList(L"VK_ADD_LAYER_PATH", manDir, true);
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
            WineSetup(dir, outDir, manDir + L"\\" LAYER_JSON, say);
        }
    }
    if (GetEnv(L"DISABLE_RETICULAYER") != L"1") {
        GamePatches(layerDir + L"\\reticulayer.ini", say);
        wcscpy_s(g_proxyLog, (outDir + L"\\reticulayer_proxy.log").c_str());
    }
    if (log) fclose(log);
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) Activate(h);
    if (reason == DLL_PROCESS_DETACH && g_lateWaiting)  // the hooked calls never came
        ProxyLogLater(L"%ls: NOT applied: the game never called EnumDisplayDevicesA / EnumDisplaySettingsA", LateNames().c_str());
    if (reason == DLL_PROCESS_DETACH && g_r1080Next && !g_r1080State)
        ProxyLogLater(L"res_1080_15x: NOT applied: the game never called EnumDisplayMonitors");
    if (reason == DLL_PROCESS_DETACH && g_cursorNext)
        ProxyLogLater(L"mouse cursors: %d redrawn, the last one loaded shown at %dx%d", g_cursorsDrawn, g_cursorsShown, g_cursorsShown);
    if (reason == DLL_PROCESS_DETACH && g_pixOrig && g_proxyLog[0]) {  // counters, at the end
        FILE* f = nullptr;
        if (_wfopen_s(&f, g_proxyLog, L"a, ccs=UTF-8") == 0 && f) {
            LARGE_INTEGER fq;
            QueryPerformanceFrequency(&fq);
            fwprintf(f, L"fast_sprites: %ld sprites, %lld pixels converted in %.1f ms; %ld left to the game (another colour-key test)", g_pixCalls, g_pixCount, 1000.0 * g_pixTicks / fq.QuadPart, g_pixOther);
            fwprintf(f, L"; checked against the game's conversion: %ld sprites (the game took %.1f ms for them), %ld pixels differ, in %ld sprites", g_pixChecked, 1000.0 * g_pixRefTicks / fq.QuadPart, g_pixBad, g_pixBadCalls);
            if (g_pixBack) fwprintf(f, L"; then %ld sprites converted by the game", g_pixBackCalls);
            fputwc(L'\n', f);
            fclose(f);
        }
    }
    return TRUE;
}
