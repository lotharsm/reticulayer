@echo off
rem Builds into out\: reticulayer.dll and the msvfw32.dll proxy (both 32-bit, the two files to install), and the test
rem programs ovtest.exe, trtest.exe and ratest.exe, with MSVC. Also reticulayer-wine-addon.dll, the Vulkan loader
rem for Wine / Proton.
rem The DLLs: hybrid CRT, the VC runtime linked in (/MT) and the C runtime library from Windows' ucrtbase.dll
rem (Windows 10 and later, Wine/Proton built in), so nothing has to be installed.
rem Needs Visual Studio 2017 or newer (any edition, or the Build Tools) with the C++ x86 build tools, found with
rem vswhere. Run it from anywhere, or from an x86 developer command prompt.
setlocal
cd /d "%~dp0"

if /i "%VSCMD_ARG_TGT_ARCH%"=="x86" goto build
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto novs
set "VSDIR="
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR goto novs
rem vcvars32.bat looks for vswhere.exe on PATH
set "PATH=%PATH%;%ProgramFiles(x86)%\Microsoft Visual Studio\Installer"
call "%VSDIR%\VC\Auxiliary\Build\vcvars32.bat" >nul || exit /b 1

:build
if not exist out mkdir out
rem the Vulkan headers: a git submodule, fetched here if the clone came without it
set "VKH=vendor\vulkan-headers\include\vulkan\vulkan_core.h"
if not exist %VKH% git submodule update --init --depth 1 vendor/vulkan-headers
if not exist %VKH% (echo The Vulkan headers are missing: get the source with git clone, not as a zip file& exit /b 1)
rem the version in both logs: git describe (v0.9.1, v0.9.1-3-gabc1234, ...-dirty), "unknown" without git
set "RLV=unknown"
for /f "usebackq delims=" %%v in (`git describe --tags --always --dirty 2^>nul`) do set "RLV=%%v"
echo Reticulayer %RLV%
rem the shapes of the UI pictures, packed, for reticulayer.rc
powershell -NoProfile -ExecutionPolicy Bypass -File tools\packpics.ps1 uipictures.txt out\uipictures.bin || exit /b 1
rc /nologo /fo out\reticulayer.res reticulayer.rc || exit /b 1
cl /nologo /O2 /MT /EHsc /std:c++17 /W3 /LD /Ivendor\vulkan-headers\include /DRL_VERSION=\"%RLV%\" reticulayer.cpp /Fo:out\ /Fe:out\reticulayer.dll gdiplus.lib delayimp.lib out\reticulayer.res /link /DEF:reticulayer.def /DELAYLOAD:gdiplus.dll /NODEFAULTLIB:libucrt.lib ucrt.lib || exit /b 1
cl /nologo /O2 /MT /EHsc /std:c++17 /W3 /LD /DUNICODE /D_UNICODE /DRL_VERSION=\"%RLV%\" proxy\reticulayer_proxy.cpp /Fo:out\ /Fe:out\msvfw32.dll /link /DEF:proxy\version.def advapi32.lib user32.lib gdi32.lib /NODEFAULTLIB:libucrt.lib ucrt.lib || exit /b 1
rem reticulayer-wine-addon.dll (Wine / Proton only): no code, the official loader from vendor\vulkan-loader as a
rem resource
rc /nologo /fo out\reticulayer-wine-addon.res proxy\reticulayer-wine-addon.rc || exit /b 1
link /nologo /dll /noentry /machine:x86 /out:out\reticulayer-wine-addon.dll out\reticulayer-wine-addon.res || exit /b 1
cl /nologo /O2 /MT /EHsc /std:c++17 /W3 /Ivendor\vulkan-headers\include /D_CRT_SECURE_NO_WARNINGS ovtest.cpp /Fo:out\ /Fe:out\ovtest.exe || exit /b 1
cl /nologo /O2 /MT /EHsc /std:c++17 /W3 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS trtest.cpp /Fo:out\ /Fe:out\trtest.exe gdiplus.lib out\reticulayer.res || exit /b 1
cl /nologo /O2 /MT /EHsc /std:c++17 /W3 /DUNICODE /D_UNICODE proxy\ratest.cpp /Fo:out\ /Fe:out\ratest.exe advapi32.lib user32.lib gdi32.lib || exit /b 1
dumpbin /nologo /exports out\reticulayer.dll | findstr /r /c:"vk"
dumpbin /nologo /exports out\msvfw32.dll | findstr /c:"number of functions"
dumpbin /nologo /headers out\reticulayer.dll out\msvfw32.dll | findstr /c:"machine"
exit /b 0

:novs
echo Visual Studio with the C++ x86 build tools was not found.
exit /b 1
