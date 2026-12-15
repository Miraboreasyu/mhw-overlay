@echo off
:: ============================================================================
:: Run MHW Overlay C11 ABI (3 modes) & Offline Unit Tests
:: ============================================================================
setlocal

where cl.exe >nul 2>&1
if not errorlevel 1 goto :have_cl

set "VSDIR="
if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" (
    for /f "usebackq tokens=*" %%I in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%I"
)
if "%VSDIR%"=="" if exist "%ProgramFiles%\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" (
    set "VSDIR=%ProgramFiles%\Microsoft Visual Studio\2022\Community"
)
if "%VSDIR%"=="" (
    echo ERROR: Visual Studio MSVC x64 toolchain not found.
    exit /b 1
)

set "VSCMD_SKIP_SENDTELEMETRY=1"
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1

:have_cl
set "ROOT=%~dp0"
set "SRCDIR=%ROOT%src"
set "INCDIR=%ROOT%include"
set "TESTDIR=%ROOT%tests"
set "OUTDIR=%ROOT%build\tests"

if not exist "%OUTDIR%" mkdir "%OUTDIR%"

echo ===== [1/4] Strict Pure C11 ABI Test (zero OS headers) =====
cl.exe /nologo /TC /std:c11 /O2 /MT /W4 /WX /utf-8 ^
    /I "%INCDIR%" ^
    "%TESTDIR%\test_overlay_abi_c.c" ^
    /Fe:"%OUTDIR%\test_overlay_abi_pure.exe" ^
    /Fo"%OUTDIR%\test_overlay_abi_pure.obj" ^
    /link kernel32.lib
if errorlevel 1 exit /b 1
"%OUTDIR%\test_overlay_abi_pure.exe"
if errorlevel 1 exit /b 1

echo.
echo ===== [2/4] Strict C11 ABI Test (mhw_overlay_api.h BEFORE windows.h) =====
cl.exe /nologo /TC /std:c11 /O2 /MT /W4 /WX /utf-8 /D TEST_BEFORE_WINDOWS ^
    /I "%INCDIR%" ^
    "%TESTDIR%\test_overlay_abi_c.c" ^
    /Fe:"%OUTDIR%\test_overlay_abi_before.exe" ^
    /Fo"%OUTDIR%\test_overlay_abi_before.obj" ^
    /link kernel32.lib
if errorlevel 1 exit /b 1
"%OUTDIR%\test_overlay_abi_before.exe"
if errorlevel 1 exit /b 1

echo.
echo ===== [3/4] Strict C11 ABI Test (windows.h BEFORE mhw_overlay_api.h) =====
cl.exe /nologo /TC /std:c11 /O2 /MT /W4 /WX /utf-8 /D TEST_AFTER_WINDOWS ^
    /I "%INCDIR%" ^
    "%TESTDIR%\test_overlay_abi_c.c" ^
    /Fe:"%OUTDIR%\test_overlay_abi_after.exe" ^
    /Fo"%OUTDIR%\test_overlay_abi_after.obj" ^
    /link kernel32.lib
if errorlevel 1 exit /b 1
"%OUTDIR%\test_overlay_abi_after.exe"
if errorlevel 1 exit /b 1

echo.
echo ===== [4/4] Offline Unit Test Suite (test_overlay_offline.cpp) =====
cl.exe /nologo /std:c++17 /O2 /MT /EHsc /W4 /WX /utf-8 /D "NOMINMAX" ^
    /I "%INCDIR%" /I "%SRCDIR%" /I "%TESTDIR%" ^
    "%TESTDIR%\test_overlay_offline.cpp" ^
    "%SRCDIR%\overlay_state.cpp" ^
    "%SRCDIR%\overlay_api_tex.cpp" ^
    /Fe:"%OUTDIR%\test_overlay_offline.exe" ^
    /Fo"%OUTDIR%\\" ^
    /link kernel32.lib
if errorlevel 1 exit /b 1

"%OUTDIR%\test_overlay_offline.exe" %*
if errorlevel 1 exit /b 1

echo.
echo ===== [5/5] Headless Dear ImGui Scroll Regression Suite (test_overlay_scroll.cpp) =====
cl.exe /nologo /std:c++17 /O2 /MT /EHsc /GR- /W3 /utf-8 ^
    /D "WIN32" /D "NDEBUG" /D "NOMINMAX" ^
    /I "%ROOT%third_party\imgui" ^
    "%ROOT%third_party\imgui\imgui.cpp" ^
    "%ROOT%third_party\imgui\imgui_draw.cpp" ^
    "%ROOT%third_party\imgui\imgui_tables.cpp" ^
    "%ROOT%third_party\imgui\imgui_widgets.cpp" ^
    /c /Fo"%OUTDIR%\\"
if errorlevel 1 exit /b 1

cl.exe /nologo /std:c++17 /O2 /MT /EHsc /GR- /W4 /WX /utf-8 ^
    /D "WIN32" /D "NDEBUG" /D "NOMINMAX" ^
    /I "%INCDIR%" /I "%SRCDIR%" /I "%ROOT%third_party\imgui" /I "%TESTDIR%" ^
    "%TESTDIR%\test_overlay_scroll.cpp" ^
    "%SRCDIR%\overlay_hub.cpp" ^
    "%SRCDIR%\overlay_state.cpp" ^
    "%SRCDIR%\overlay_api_tex.cpp" ^
    "%SRCDIR%\overlay_wndproc.cpp" ^
    "%OUTDIR%\imgui.obj" ^
    "%OUTDIR%\imgui_draw.obj" ^
    "%OUTDIR%\imgui_tables.obj" ^
    "%OUTDIR%\imgui_widgets.obj" ^
    /Fe:"%OUTDIR%\test_overlay_scroll.exe" ^
    /Fo"%OUTDIR%\\" ^
    /link kernel32.lib user32.lib
if errorlevel 1 exit /b 1

"%OUTDIR%\test_overlay_scroll.exe"
if errorlevel 1 exit /b 1

echo.
echo ===== ALL OVERLAY TESTS PASSED =====
exit /b 0
