@echo off
setlocal EnableExtensions EnableDelayedExpansion
chcp 65001 >nul 2>&1

title StarveJIT Windows x64 Installer

set "SCRIPT_DIR=%~dp0"
set "PROXY_DLL="

if exist "%SCRIPT_DIR%bin64\dbghelp.dll" set "PROXY_DLL=%SCRIPT_DIR%bin64\dbghelp.dll"
if not defined PROXY_DLL if exist "%SCRIPT_DIR%dbghelp.dll" set "PROXY_DLL=%SCRIPT_DIR%dbghelp.dll"
if not defined PROXY_DLL if exist "%SCRIPT_DIR%..\lib\win64\dbghelp.dll" set "PROXY_DLL=%SCRIPT_DIR%..\lib\win64\dbghelp.dll"

if not defined PROXY_DLL (
    echo [ERROR] dbghelp.dll not found next to this script.
    echo [错误] 未找到 dbghelp.dll，请确认压缩包或创意工坊模组文件完整。
    goto :fail
)

set "DST_DIR=%~1"

rem 1. If running from <DST>\mods\<mod>\, resolve <DST> directly
if not defined DST_DIR (
    for %%R in ("%SCRIPT_DIR%..\.." "%SCRIPT_DIR%..\..\.." "%SCRIPT_DIR%..") do (
        if not defined DST_DIR if exist "%%~fR\bin64\dontstarve_steam_x64.exe" (
            set "DST_DIR=%%~fR"
        )
    )
)

rem 2. Auto-detect via Steam Registry & libraryfolders.vdf (PowerShell)
if not defined DST_DIR (
    for /f "usebackq delims=" %%D in (`powershell -NoProfile -Command "$paths = @(); foreach ($k in 'HKCU:\Software\Valve\Steam','HKLM:\SOFTWARE\WOW6432Node\Valve\Steam','HKLM:\SOFTWARE\Valve\Steam') { try { $p = (Get-ItemProperty -Path $k -ErrorAction Stop); if ($p.SteamPath) { $paths += $p.SteamPath }; if ($p.InstallPath) { $paths += $p.InstallPath } } catch {} }; $libs = New-Object System.Collections.Generic.List[string]; foreach ($p in $paths) { $p = $p -replace '/','\'; if (Test-Path $p) { $libs.Add($p); $vdf = Join-Path $p 'steamapps\libraryfolders.vdf'; if (Test-Path $vdf) { $txt = Get-Content -Raw $vdf -ErrorAction SilentlyContinue; foreach ($m in [regex]::Matches($txt, '\"path\"\s+\"([^\"]+)\"')) { $libs.Add(($m.Groups[1].Value -replace '\\\\','\')) } } } }; foreach ($l in ($libs | Select-Object -Unique)) { $c = Join-Path $l \"steamapps\common\Don't Starve Together\"; if (Test-Path (Join-Path $c 'bin64\dontstarve_steam_x64.exe')) { Write-Output $c; break } }" 2^>nul`) do (
        if not defined DST_DIR set "DST_DIR=%%D"
    )
)

rem 3. Fallback common Steam paths
if not defined DST_DIR (
    for %%D in (
        "C:\Program Files (x86)\Steam\steamapps\common\Don't Starve Together"
        "C:\Program Files\Steam\steamapps\common\Don't Starve Together"
        "D:\SteamLibrary\steamapps\common\Don't Starve Together"
        "E:\SteamLibrary\steamapps\common\Don't Starve Together"
        "D:\Steam\steamapps\common\Don't Starve Together"
    ) do (
        if not defined DST_DIR if exist "%%~D\bin64\dontstarve_steam_x64.exe" set "DST_DIR=%%~D"
    )
)

if not defined DST_DIR (
    echo [ERROR] Could not locate Don't Starve Together ^(bin64\dontstarve_steam_x64.exe^).
    echo [错误] 未自动找到饥荒联机版目录。
    echo.
    echo Usage / 用法:
    echo   Drag the "Don't Starve Together" folder onto this script, or run:
    echo   将 "Don't Starve Together" 文件夹拖到本脚本上，或在命令行运行：
    echo   "%~nx0" "C:\Path\To\Don't Starve Together"
    goto :fail
)

set "BIN64_DIR=%DST_DIR%\bin64"
set "TARGET_DLL=%BIN64_DIR%\dbghelp.dll"

if not exist "%BIN64_DIR%\dontstarve_steam_x64.exe" (
    if not exist "%BIN64_DIR%\dontstarve_dedicated_server_nullrenderer_x64.exe" (
        echo [ERROR] Not a valid DST directory: "%DST_DIR%"
        echo [错误] 目标目录中未找到 DST 64位可执行文件: "%DST_DIR%"
        goto :fail
    )
)

echo ========================================================================
echo   StarveJIT v1.0.0 - Windows x64 Installer / 安装程序
echo ========================================================================
echo Source / 源文件: %PROXY_DLL%
echo Target / 目标目录: %BIN64_DIR%
echo.

rem Non-destructive backup if an unrelated dbghelp.dll already exists
if exist "%TARGET_DLL%" (
    findstr /m /c:"StarveJIT" "%TARGET_DLL%" >nul 2>&1
    if errorlevel 1 (
        if not exist "%TARGET_DLL%.bak" (
            copy /y "%TARGET_DLL%" "%TARGET_DLL%.bak" >nul
            echo [INFO] Backed up existing dbghelp.dll -^> dbghelp.dll.bak
            echo [信息] 已备份原有 dbghelp.dll 为 dbghelp.dll.bak
        )
    )
)

copy /y "%PROXY_DLL%" "%TARGET_DLL%" >nul
if errorlevel 1 (
    echo [ERROR] Failed to copy dbghelp.dll. Please close DST first and retry.
    echo [错误] 复制 dbghelp.dll 失败！请先完全关闭游戏后再重试。
    goto :fail
)

echo [OK] Installed StarveJIT successfully!
echo [成功] StarveJIT 安装完成！
echo.
echo Launch Don't Starve Together via Steam normally.
echo 现在直接从 Steam 正常启动《饥荒联机版》即可生效（客户端与自建房/专用服均自动启用）。
echo.
echo Note: When DST updates to a new build, StarveJIT automatically bypasses
echo       injection safely until an updated release is installed.
echo 提示：游戏大版本更新时，StarveJIT 会自动安全跳过注入，不会导致游戏崩溃。
echo ========================================================================
if "%~1"=="" pause
exit /b 0

:fail
echo.
if "%~1"=="" pause
exit /b 1
