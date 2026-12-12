@echo off
rem Builds into out\: reticulayer.dll and the version.dll proxy (both 32-bit, the two files to install), and the test
rem programs ovtest.exe and trtest.exe, with MSVC. Also reticulayer-wine.dll, the Vulkan loader for Wine / Proton.
rem The DLLs: hybrid CRT, the VC runtime linked in (/MT) and the C runtime library from Windows' ucrtbase.dll
rem (Windows 10 and later, Wine/Proton built in), so nothing has to be installed.
setlocal
rem VCVARS: your Visual Studio's vcvars32.bat, if it is not at the path below
if not defined VCVARS set VCVARS=C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars32.bat
call "%VCVARS%" >nul || (echo vcvars32 failed & exit /b 1)
cd /d "%~dp0"
if not exist out mkdir out
rc /nologo /fo out\reticulayer.res reticulayer.rc || exit /b 1
cl /nologo /O2 /MT /EHsc /std:c++17 /W3 /LD /Iinclude reticulayer.cpp /Fo:out\ /Fe:out\reticulayer.dll gdiplus.lib delayimp.lib out\reticulayer.res /link /DEF:reticulayer.def /DELAYLOAD:gdiplus.dll /NODEFAULTLIB:libucrt.lib ucrt.lib || exit /b 1
cl /nologo /O2 /MT /EHsc /std:c++17 /W3 /LD /DUNICODE /D_UNICODE proxy\version_proxy.cpp /Fo:out\ /Fe:out\version.dll /link /DEF:proxy\version.def advapi32.lib /NODEFAULTLIB:libucrt.lib ucrt.lib || exit /b 1
rem reticulayer-wine.dll (Wine / Proton only): no code, the official loader from vendor\vulkan-loader as a resource
rc /nologo /fo out\reticulayer-wine.res proxy\reticulayer-wine.rc || exit /b 1
link /nologo /dll /noentry /machine:x86 /out:out\reticulayer-wine.dll out\reticulayer-wine.res || exit /b 1
cl /nologo /O2 /MT /EHsc /std:c++17 /W3 /Iinclude /D_CRT_SECURE_NO_WARNINGS ovtest.cpp /Fo:out\ /Fe:out\ovtest.exe || exit /b 1
cl /nologo /O2 /MT /EHsc /std:c++17 /W3 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS trtest.cpp /Fo:out\ /Fe:out\trtest.exe gdiplus.lib || exit /b 1
dumpbin /nologo /exports out\reticulayer.dll | findstr /r /c:"vk"
dumpbin /nologo /exports out\version.dll | findstr /r /c:"Ver" /c:"GetFile"
dumpbin /nologo /headers out\reticulayer.dll out\version.dll | findstr /c:"machine"
