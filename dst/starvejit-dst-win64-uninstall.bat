@echo off
setlocal EnableExtensions EnableDelayedExpansion
chcp 65001 >nul 2>&1

title StarveJIT Windows x64 Uninstaller

set "SCRIPT_DIR=%~dp0"
set "DST_DIR=%~1"

if not defined DST_DIR (
    for %%R in ("%SCRIPT_DIR%..\.." "%SCRIPT_DIR%..\..\.." "%SCRIPT_DIR%..") do (
        if not defined DST_DIR if exist "%%~fR\bin64\dontstarve_steam_x64.exe" (
            set "DST_DIR=%%~fR"
        )
    )
)

if not defined DST_DIR (
    for /f "usebackq delims=" %%D in (`powershell -NoProfile -Command "$paths = @(); foreach ($k in 'HKCU:\Software\Valve\Steam','HKLM:\SOFTWARE\WOW6432Node\Valve\Steam','HKLM:\SOFTWARE\Valve\Steam') { try { $p = (Get-ItemProperty -Path $k -ErrorAction Stop); if ($p.SteamPath) { $paths += $p.SteamPath }; if ($p.InstallPath) { $paths += $p.InstallPath } } catch {} }; $libs = New-Object System.Collections.Generic.List[string]; foreach ($p in $paths) { $p = $p -replace '/','\'; if (Test-Path $p) { $libs.Add($p); $vdf = Join-Path $p 'steamapps\libraryfolders.vdf'; if (Test-Path $vdf) { $txt = Get-Content -Raw $vdf -ErrorAction SilentlyContinue; foreach ($m in [regex]::Matches($txt, '\"path\"\s+\"([^\"]+)\"')) { $libs.Add(($m.Groups[1].Value -replace '\\\\','\')) } } } }; foreach ($l in ($libs | Select-Object -Unique)) { $c = Join-Path $l \"steamapps\common\Don't Starve Together\"; if (Test-Path (Join-Path $c 'bin64\dontstarve_steam_x64.exe')) { Write-Output $c; break } }" 2^>nul`) do (
        if not defined DST_DIR set "DST_DIR=%%D"
    )
)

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
    echo [ERROR] Could not locate Don't Starve Together directory.
    echo [错误] 未找到饥荒联机版目录，请将游戏目录拖到本脚本上运行。
    goto :fail
)

set "TARGET_DLL=%DST_DIR%\bin64\dbghelp.dll"

echo ========================================================================
echo   StarveJIT v1.0.0 - Windows x64 Uninstaller / 卸载程序
echo ========================================================================
echo Target / 目标目录: %DST_DIR%\bin64
echo.

if exist "%TARGET_DLL%" (
    del /f /q "%TARGET_DLL%" >nul 2>&1
    if exist "%TARGET_DLL%" (
        echo [ERROR] Could not remove dbghelp.dll. Please close DST first and retry.
        echo [错误] 删除 dbghelp.dll 失败！请先完全关闭游戏后再重试。
        goto :fail
    )
    echo [OK] Removed %TARGET_DLL%
    echo [成功] 已移除 StarveJIT 代理文件。
) else (
    echo [INFO] StarveJIT dbghelp.dll is not installed in %DST_DIR%\bin64.
    echo [信息] 目标目录中未安装 StarveJIT。
)

if exist "%TARGET_DLL%.bak" (
    move /y "%TARGET_DLL%.bak" "%TARGET_DLL%" >nul
    echo [INFO] Restored backup dbghelp.dll.bak -^> dbghelp.dll
    echo [信息] 已恢复备份文件 dbghelp.dll.bak
)

echo.
echo StarveJIT uninstalled cleanly. / 卸载完成。
echo ========================================================================
if "%~1"=="" pause
exit /b 0

:fail
echo.
if "%~1"=="" pause
exit /b 1
