@echo off
setlocal enabledelayedexpansion

set SRC_DIR=%~dp0src
set OUT_DLL=%~dp0..\CelestiaExt.dll
set SOURCES="%SRC_DIR%\DllMain.cpp" "%SRC_DIR%\HookEngine.cpp" "%SRC_DIR%\D3D9Hook.cpp" "%SRC_DIR%\UIRenderer.cpp" "%SRC_DIR%\SlotLockManager.cpp" "%SRC_DIR%\AutoSortHook.cpp" "%SRC_DIR%\InventoryLockFeature.cpp" "%SRC_DIR%\ItemTimerFeature.cpp" "%SRC_DIR%\CoopArenaHudFeature.cpp" "%SRC_DIR%\RunwayWrapFeature.cpp"

:: 1. Prefer 32-bit MinGW-w64 if in PATH
where i686-w64-mingw32-g++ >nul 2>&1
if %errorlevel%==0 (
    echo [CelestiaExt] Compilando com i686-w64-mingw32-g++...
    i686-w64-mingw32-g++ -shared -O2 -std=c++17 -Wall -Wextra -DNOMINMAX -DUNICODE -D_UNICODE ^
      -static -static-libgcc -static-libstdc++ -Wl,--kill-at ^
      -o "%OUT_DLL%" %SOURCES% -luser32 -lgdi32 -ld3d9
    goto :done
)

:: 2. Try MSVC (Visual Studio 2019/2022 via vswhere)
set VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe
if exist "%VSWHERE%" (
    for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
        set VS_PATH=%%i
    )
    if defined VS_PATH (
        if exist "!VS_PATH!\VC\Auxiliary\Build\vcvars32.bat" (
            echo [CelestiaExt] Compilando com MSVC x86...
            call "!VS_PATH!\VC\Auxiliary\Build\vcvars32.bat" >nul
            cl /nologo /LD /O2 /EHsc /std:c++17 /MT /W4 /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS ^
               %SOURCES% /Fe:"%OUT_DLL%" /link user32.lib gdi32.lib
            set BUILD_ERR=!errorlevel!
            del /q "%~dp0*.obj" "%~dp0..\*.obj" "%~dp0..\CelestiaExt.lib" "%~dp0..\CelestiaExt.exp" >nul 2>&1
            if !BUILD_ERR! neq 0 (
                echo ERRO ao compilar CelestiaExt.dll!
                exit /b !BUILD_ERR!
            )
            goto :done
        )
    )
)

:: 3. Fallback: 32-bit g++ (MSYS2 mingw32)
where g++ >nul 2>&1
if %errorlevel%==0 (
    echo [CelestiaExt] Compilando com g++ -m32...
    g++ -m32 -shared -O2 -std=c++17 -Wall -Wextra -DNOMINMAX ^
      -static -static-libgcc -static-libstdc++ -Wl,--kill-at ^
      -o "%OUT_DLL%" %SOURCES% -luser32 -lgdi32 -ld3d9
    goto :done
)

echo ERRO: Nenhum compilador C++ x86 (MSVC Build Tools ou MinGW i686) encontrado!
exit /b 1

:done
if %errorlevel% neq 0 (
    echo ERRO ao compilar CelestiaExt.dll!
    exit /b %errorlevel%
)
echo CelestiaExt.dll compilada com sucesso em "%OUT_DLL%"!
exit /b 0
