// ratest.cpp: read_ahead (version_proxy.cpp) against the system: random reads and seeks on a read-only .iff, through
// the window and straight, must give the same bytes, results, errors and positions. Built and run by build.bat.
#include "version_proxy.cpp"

int main() {
    InitializeCriticalSection(&g_raCs);
    g_raRead = &ReadFile, g_raSeek = &SetFilePointer, g_raSeekEx = &SetFilePointerEx, g_raClose = &CloseHandle;
    wchar_t dir[MAX_PATH];
    GetTempPathW(MAX_PATH, dir);
    if (!RaSetDir(dir)) return printf("read_ahead: temp folder not found\n"), 1;
    const std::wstring path = std::wstring(dir) + L"ratest.iff";
    const DWORD size = 300007;
    std::string data(size, 0);
    unsigned s = 12345;
    auto rnd = [&] { return s = s * 1103515245 + 12345, (s >> 8) & 0xFFFFFF; };
    for (char& c : data) c = (char)rnd();
    HANDLE w = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD put = 0;
    WriteFile(w, data.data(), size, &put, nullptr);
    CloseHandle(w);
    int fails = 0;
    for (int round = 0; round < 3; ++round) {  // a closed handle's value may come back: its window must not
        HANDLE a = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        HANDLE b = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        static const DWORD sizes[] = {0, 1, 7, 128, 129, 4096, 32767, 32768, 40000, 100000};
        std::string ba(120000, 0), bb(120000, 0);
        for (int i = 0; i < 200000; ++i) {
            const unsigned op = rnd() % 10;
            if (op < 6) {
                const DWORD n = sizes[rnd() % 10];
                DWORD ga = 99, gb = 99;
                const BOOL ra = RaReadFile(a, &ba[0], n, &ga, nullptr), rb = ReadFile(b, &bb[0], n, &gb, nullptr);
                if (ra != rb || ga != gb || memcmp(ba.data(), bb.data(), ga)) ++fails;
            } else if (op < 9) {
                const DWORD method = rnd() % 3;
                const LONG d = (LONG)(rnd() % 400000) - 100000;
                const bool useHi = rnd() & 1;
                LONG ha = d < 0 ? -1 : 0, hb = ha;
                SetLastError(7);
                const DWORD ra = RaSetFilePointer(a, d, useHi ? &ha : nullptr, method);
                const DWORD ea = GetLastError();
                SetLastError(7);
                const DWORD rb = SetFilePointer(b, d, useHi ? &hb : nullptr, method);
                const DWORD eb = GetLastError();
                if (ra != rb || ha != hb || (ra == INVALID_SET_FILE_POINTER && ea != eb)) ++fails;
            } else {
                LARGE_INTEGER d, pa = {}, pb = {};
                d.QuadPart = (LONGLONG)(rnd() % 400000) - 100000;
                const DWORD method = rnd() % 3;
                const BOOL ra = RaSetFilePointerEx(a, d, &pa, method), rb = SetFilePointerEx(b, d, &pb, method);
                if (ra != rb || (ra && pa.QuadPart != pb.QuadPart)) ++fails;
            }
        }
        RaCloseHandle(a);
        CloseHandle(b);
    }
    // a file in a UserData folder (the game writes those): straight through
    const std::wstring ud = std::wstring(dir) + L"UserData3";
    CreateDirectoryW(ud.c_str(), nullptr);
    const std::wstring upath = ud + L"\\ratest.iff";
    CopyFileW(path.c_str(), upath.c_str(), FALSE);
    HANDLE u = CreateFileW(upath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    char u4[4];
    DWORD gu = 0;
    RaReadFile(u, u4, 4, &gu, nullptr);
    RaCloseHandle(u);
    DeleteFileW(upath.c_str());
    RemoveDirectoryW(ud.c_str());
    // a file outside the folder: straight through
    GetSystemDirectoryW(dir, MAX_PATH);
    RaSetDir(dir);
    HANDLE o = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    char c4[4];
    DWORD g4 = 0;
    RaReadFile(o, c4, 4, &g4, nullptr);
    RaCloseHandle(o);
    DeleteFileW(path.c_str());
    const bool ok = !fails && g_raFiles == 3 && g_raFills > 0 && g4 == 4 && gu == 4;
    printf("read_ahead: %d mismatches in 600000 operations; %ld window fills, %ld files (3 in the folder, 0 in UserData3 or outside)%s\n",
           fails, g_raFills, g_raFiles, ok ? "" : " FAILED");
    return !ok;
}
