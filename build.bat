@echo off
:: ============================================================================
:: Build MHW Shared Overlay Middleware (`mhw_overlay.dll`)
:: Usage:
::   build.bat             -> builds build\mhw_overlay.dll
::   build.bat --deploy    -> builds and copies to Steam nativePC\plugins\
::                            (copies default mhw_overlay.ini only if absent)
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
set "IMGUIDIR=%ROOT%third_party\imgui"
set "HOOKDIR=%ROOT%third_party\mhw_hook"
set "OUTDIR=%ROOT%build"
set "OBJIMG=%OUTDIR%\obj_imgui"
set "OBJSRC=%OUTDIR%\obj_src"
if "%MHW_GAME_DIR%"=="" (
    set "GAME_PLUG_DIR=%ProgramFiles(x86)%\Steam\steamapps\common\Monster Hunter World\nativePC\plugins"
) else (
    set "GAME_PLUG_DIR=%MHW_GAME_DIR%\nativePC\plugins"
)

if not exist "%OUTDIR%" mkdir "%OUTDIR%"
if not exist "%OBJIMG%" mkdir "%OBJIMG%"
if not exist "%OBJSRC%" mkdir "%OBJSRC%"

echo ===== [1/3] Compiling Dear ImGui (third_party\imgui) =====
cl.exe /nologo /c /std:c++17 /O2 /MT /EHsc /GR- /MP /W3 /utf-8 ^
    /D "WIN32" /D "NDEBUG" /D "_WINDOWS" /D "NOMINMAX" ^
    /I "%IMGUIDIR%" ^
    "%IMGUIDIR%\imgui.cpp" ^
    "%IMGUIDIR%\imgui_draw.cpp" ^
    "%IMGUIDIR%\imgui_tables.cpp" ^
    "%IMGUIDIR%\imgui_widgets.cpp" ^
    /Fo"%OBJIMG%\\"
if errorlevel 1 exit /b 1

echo.
echo ===== [2/3] Compiling mhw_overlay sources (/W4 /WX) =====
cl.exe /nologo /c /std:c++17 /O2 /MT /EHsc /GR- /MP /W4 /WX /utf-8 ^
    /D "WIN32" /D "NDEBUG" /D "_WINDOWS" /D "_USRDLL" /D "NOMINMAX" /D "MHW_OVERLAY_EXPORTS" ^
    /I "%INCDIR%" /I "%SRCDIR%" /I "%IMGUIDIR%" /I "%HOOKDIR%\include" ^
    "%SRCDIR%\dllmain.cpp" ^
    "%SRCDIR%\overlay_hook.cpp" ^
    "%SRCDIR%\overlay_fonts.cpp" ^
    "%SRCDIR%\overlay_wndproc.cpp" ^
    "%SRCDIR%\overlay_backend_dx11.cpp" ^
    "%SRCDIR%\overlay_backend_dx12.cpp" ^
    "%SRCDIR%\overlay_state.cpp" ^
    "%SRCDIR%\overlay_hub.cpp" ^
    "%SRCDIR%\overlay_api_ui.cpp" ^
    "%SRCDIR%\overlay_api_draw.cpp" ^
    "%SRCDIR%\overlay_api_tex.cpp" ^
    "%HOOKDIR%\src\memory.cpp" ^
    "%HOOKDIR%\src\detour.cpp" ^
    /Fo"%OBJSRC%\\"
if errorlevel 1 exit /b 1

echo.
echo ===== [3/3] Linking build\mhw_overlay.dll =====
link.exe /nologo /DLL /OPT:REF /OPT:ICF ^
    /OUT:"%OUTDIR%\mhw_overlay.dll" ^
    "%OBJIMG%\imgui.obj" ^
    "%OBJIMG%\imgui_draw.obj" ^
    "%OBJIMG%\imgui_tables.obj" ^
    "%OBJIMG%\imgui_widgets.obj" ^
    "%OBJSRC%\dllmain.obj" ^
    "%OBJSRC%\overlay_hook.obj" ^
    "%OBJSRC%\overlay_fonts.obj" ^
    "%OBJSRC%\overlay_wndproc.obj" ^
    "%OBJSRC%\overlay_backend_dx11.obj" ^
    "%OBJSRC%\overlay_backend_dx12.obj" ^
    "%OBJSRC%\overlay_state.obj" ^
    "%OBJSRC%\overlay_hub.obj" ^
    "%OBJSRC%\overlay_api_ui.obj" ^
    "%OBJSRC%\overlay_api_draw.obj" ^
    "%OBJSRC%\overlay_api_tex.obj" ^
    "%OBJSRC%\memory.obj" ^
    "%OBJSRC%\detour.obj" ^
    kernel32.lib user32.lib gdi32.lib imm32.lib d3d11.lib d3d12.lib dxgi.lib
if errorlevel 1 exit /b 1

echo.
echo [OK] Built "%OUTDIR%\mhw_overlay.dll"

if /I "%~1"=="--deploy" (
    if not exist "%GAME_PLUG_DIR%" mkdir "%GAME_PLUG_DIR%"
    copy /y "%OUTDIR%\mhw_overlay.dll" "%GAME_PLUG_DIR%\mhw_overlay.dll" >nul
    if errorlevel 1 (
        echo ERROR: Failed copying to "%GAME_PLUG_DIR%\mhw_overlay.dll"
        exit /b 1
    )
    if not exist "%GAME_PLUG_DIR%\mhw_overlay.ini" (
        if exist "%ROOT%mhw_overlay.ini" (
            copy /y "%ROOT%mhw_overlay.ini" "%GAME_PLUG_DIR%\mhw_overlay.ini" >nul
            if errorlevel 1 (
                echo ERROR: Failed copying default ini to "%GAME_PLUG_DIR%\mhw_overlay.ini"
                exit /b 1
            )
            echo [OK] Installed default "%GAME_PLUG_DIR%\mhw_overlay.ini"
        )
    ) else (
        echo [OK] Preserved existing "%GAME_PLUG_DIR%\mhw_overlay.ini"
    )
    echo [OK] Deployed "%GAME_PLUG_DIR%\mhw_overlay.dll"
)

exit /b 0
