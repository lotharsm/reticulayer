// rl_outdir.h: where the proxy and the layer write (logs; the proxy also the manifest when the game folder is
// read-only). Shared so both pick the same folder.
#pragma once

// <game>\reticulayer if the game can write there, else %LOCALAPPDATA%\Reticulayer: a game under Program Files runs as
// a normal user, who may only read there.
static std::wstring OutDir(const std::wstring& game) {
    const std::wstring own = game + L"\\reticulayer";
    CreateDirectoryW(own.c_str(), nullptr);
    HANDLE h = CreateFileW((own + L"\\write.test").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
        return own;
    }
    wchar_t la[MAX_PATH * 2];
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", la, MAX_PATH * 2);
    if (!n || n >= MAX_PATH * 2) return own;
    const std::wstring alt = std::wstring(la, n) + L"\\Reticulayer";
    CreateDirectoryW(alt.c_str(), nullptr);
    return alt;
}
