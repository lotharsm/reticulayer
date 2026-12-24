// rl_outdir.h: where the proxy and the layer write (logs, the layer manifest, under Wine the loader). Shared so both
// pick the same folder.
#pragma once

// %LOCALAPPDATA%\Reticulayer, wherever the game is installed: nothing is written into the game folder. Only if that
// folder cannot be made (variable not set) it is <game>\reticulayer.
static std::wstring OutDir(const std::wstring& game) {
    wchar_t la[MAX_PATH * 2];
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", la, MAX_PATH * 2);
    if (n && n < MAX_PATH * 2) {
        const std::wstring dir = std::wstring(la, n) + L"\\Reticulayer";
        if (CreateDirectoryW(dir.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS) return dir;
    }
    const std::wstring own = game + L"\\reticulayer";
    CreateDirectoryW(own.c_str(), nullptr);
    return own;
}
