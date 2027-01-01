@echo off
setlocal EnableExtensions DisableDelayedExpansion
chcp 65001 >nul 2>&1
title StarveJIT Windows x64 install

set "SJ_ROOT=%~dp0."
set "SJ_GAME=%~1"
set "SJ_MODE=bat-launcher"
set "SJ_SRC_CHECK=not_checked"
set "SJ_SETUP=%~dp0install.ps1"
if not exist "%SJ_SETUP%" set "SJ_SETUP=%~dp0..\tools\install.ps1"
if not exist "%SJ_SETUP%" if exist "%~dp0..\..\tools\install.ps1" set "SJ_ROOT=%~dp0..\.."
if not exist "%SJ_SETUP%" set "SJ_SETUP=%~dp0..\..\tools\install.ps1"
set "SJ_PS=%SystemRoot%\Sysnative\WindowsPowerShell\v1.0\powershell.exe"
if not exist "%SJ_PS%" set "SJ_PS=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
set "SJ_HAS_PS="
if exist "%SJ_PS%" set "SJ_HAS_PS=1"
if not defined SJ_HAS_PS (
    where pwsh.exe >nul 2>&1 && (
        set "SJ_PS=pwsh.exe"
        set "SJ_HAS_PS=1"
    )
)
if not exist "%SJ_SETUP%" goto :basic
if not defined SJ_HAS_PS goto :basic
:run
"%SJ_PS%" -NoProfile -STA -ExecutionPolicy Bypass -Command "[Console]::OutputEncoding = New-Object Text.UTF8Encoding($false); $ErrorActionPreference='Stop'; try { & $env:SJ_SETUP -LocalPackage $env:SJ_ROOT -DstDir $env:SJ_GAME } catch { Write-Host $_.Exception.Message -ForegroundColor Red; exit 1 }"
if errorlevel 1 (
    if not exist "%TEMP%\starvejit_install.log" call :log failed ps_launcher_failed
    goto :fail
)
goto :ok

:basic
rem No PowerShell or missing helper: support explicit paths, Steam registry and common roots.
set "SJ_MODE=bat-basic-install"
set "DST_DIR="
set "ONLY32_DIR="
set "BIN64_DIR="
set "PROXY_DLL="
set "BEST_CLIENT=0"
set "BEST_BUILD=-1"
set "CAND=%SJ_GAME%"
if defined CAND (
    call :normalize
    if not defined DST_DIR goto :missing
)
if not defined DST_DIR (
    for %%R in ("%~dp0..\.." "%~dp0..\..\.." "%~dp0..") do (
        set "CAND=%%~fR"
        if not defined DST_DIR call :normalize
    )
)
if not defined DST_DIR (
    for %%K in (
        "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 322330"
        "HKLM\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 322330"
        "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 343050"
        "HKLM\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 343050"
    ) do (
        for /f "tokens=2,*" %%A in ('reg query %%K /v InstallLocation 2^>nul ^| findstr /i "InstallLocation"') do (
            call :consider_dir "%%B"
        )
    )
    for /f "tokens=2,*" %%A in ('reg query "HKCU\Software\Valve\Steam" /v SteamPath 2^>nul ^| findstr /i "SteamPath"') do call :consider_steam_root "%%B"
    for /f "tokens=2,*" %%A in ('reg query "HKLM\SOFTWARE\WOW6432Node\Valve\Steam" /v InstallPath 2^>nul ^| findstr /i "InstallPath"') do call :consider_steam_root "%%B"
    for /f "tokens=2,*" %%A in ('reg query "HKLM\SOFTWARE\Valve\Steam" /v InstallPath 2^>nul ^| findstr /i "InstallPath"') do call :consider_steam_root "%%B"
    call :scan_fixed_drives
)

if defined DST_DIR goto :target
echo Drag your 64-bit DST game folder here and press Enter.
set "CAND="
set /p "CAND=> "
if defined CAND call :normalize
if defined DST_DIR goto :target
:missing
echo [ERROR] Cannot find a 64-bit DST installation. Drag the game folder onto this script.
if defined ONLY32_DIR echo Only the 32-bit edition was found.
if defined ONLY32_DIR (
    call :log failed only_32bit_dst
) else (
    call :log failed dst_not_found
)
goto :fail

:target
set "BIN64_DIR=%DST_DIR%\bin64"
set "TARGET_DLL=%BIN64_DIR%\dbghelp.dll"
set "SJ_REPORT_DEST=%BIN64_DIR%\StarveJIT"
if exist "%TARGET_DLL%\" goto :fail
if exist "%TARGET_DLL%.bak\" goto :fail
if exist "%SJ_REPORT_DEST%" if not exist "%SJ_REPORT_DEST%\" goto :fail
if exist "%SJ_REPORT_DEST%\" (
    for %%A in ("%SJ_REPORT_DEST%") do set "SJ_ATTR=%%~aA"
    call :check_report_dir
    if errorlevel 1 goto :fail
)
set "SJ_SRC_CHECK=missing_dll"
echo Target: "%BIN64_DIR%"
set "PROXY_DLL=%~dp0dbghelp.dll"
if exist "%~dp0bin64\dbghelp.dll" set "PROXY_DLL=%~dp0bin64\dbghelp.dll"
if not exist "%PROXY_DLL%" set "PROXY_DLL=%~dp0..\lib\win64\dbghelp.dll"
if not exist "%PROXY_DLL%" set "PROXY_DLL=%~dp0..\..\lib\win64\dbghelp.dll"
if not exist "%PROXY_DLL%" goto :incomplete
for %%D in ("%PROXY_DLL%") do (
    if %%~zD EQU 0 (
        set "SJ_SRC_CHECK=empty_dll"
        goto :incomplete
    )
    pushd "%%~dpD" || (
        call :log failed source_dir_inaccessible
        goto :fail
    )
)
findstr /m /l /c:"[StarveJIT pid=" dbghelp.dll >nul 2>&1 || (
    set "SJ_SRC_CHECK=invalid_proxy"
    goto :invalid
)
findstr /m /l /c:"Lua 5.1 C API entrypoints redirected" dbghelp.dll >nul 2>&1 || (
    set "SJ_SRC_CHECK=invalid_proxy"
    goto :invalid
)
findstr /m /i /l /c:"libwinpthread-1.dll" /c:"libgcc_s_seh-1.dll" /c:"libstdc++-6.dll" /c:"libssp-0.dll" /c:"libgomp-1.dll" dbghelp.dll >nul 2>&1 && (
    set "SJ_SRC_CHECK=mingw_runtime"
    goto :invalid
)
popd
for %%D in ("%PROXY_DLL%") do set "SJ_REPORT_SRC=%%~dpDStarveJIT"
if exist "%SJ_REPORT_SRC%\" (
    for %%F in (StarveJITReporter.exe reporter.version dsn.txt) do (
        if not exist "%SJ_REPORT_SRC%\%%F" (
            set "SJ_SRC_CHECK=missing_reporter_%%F"
            goto :incomplete
        )
        for %%A in ("%SJ_REPORT_SRC%\%%F") do if %%~zA EQU 0 (
            set "SJ_SRC_CHECK=empty_reporter_%%F"
            goto :incomplete
        )
    )
)
set "SJ_SRC_CHECK=ok"

for /d %%S in ("%BIN64_DIR%\.sj-setup-*") do (
    set "SJ_STALE=%%~nxS"
    call :clean_setup
)
if exist "%SJ_REPORT_DEST%\.sj-rb\" (
    set "SJ_CLEAN=%SJ_REPORT_DEST%\.sj-rb"
    call :clean_temps
)
set "NEED_BAK="
if exist "%TARGET_DLL%" (
    call :owned
    if errorlevel 1 (
        if exist "%TARGET_DLL%.bak" goto :conflict
        set "NEED_BAK=1"
    )
)
set "HAD_REPORTER="
if exist "%SJ_REPORT_DEST%\reporter.version" set "HAD_REPORTER=1"
if exist "%SJ_REPORT_SRC%\" if not defined HAD_REPORTER (
    if exist "%SJ_REPORT_DEST%\StarveJITReporter.exe" (
        call :owned_reporter_exe
        if errorlevel 1 (
            echo [ERROR] Keeping unrelated file: "%SJ_REPORT_DEST%\StarveJITReporter.exe"
            call :log failed unrelated_reporter_file
            goto :fail
        )
    )
    if exist "%SJ_REPORT_DEST%\dsn.txt" (
        call :owned_reporter_dsn
        if errorlevel 1 (
            echo [ERROR] Keeping unrelated file: "%SJ_REPORT_DEST%\dsn.txt"
            call :log failed unrelated_reporter_file
            goto :fail
        )
    )
)

rem Prepare everything on the target volume before the first live rename.
set "SJ_WORK=%BIN64_DIR%\.sj-txn-%RANDOM%-%RANDOM%"
set "SJ_FILES=updater.state"
set "SJ_REASON=stage_failed"
set "SJ_COMMIT="
set "SJ_NEW_DLL="
set "SJ_OLD_DLL="
set "SJ_CREATED_DIR="
set "SJ_REVOKED="
set "SJ_RECOVERY="
set "SJ_BADGE=%DST_DIR%\data\unsafedata\starvejit_updater_status.txt"
mkdir "%SJ_WORK%" >nul 2>&1 || goto :fail
copy /b /y "%PROXY_DLL%" "%SJ_WORK%\new-dbghelp.dll" >nul || goto :rollback
if exist "%SJ_REPORT_SRC%\" (
    set "SJ_FILES=StarveJITReporter.exe dsn.txt reporter.version updater.state"
    for %%F in (StarveJITReporter.exe dsn.txt reporter.version) do (
        copy /b /y "%SJ_REPORT_SRC%\%%F" "%SJ_WORK%\new-%%F" >nul || goto :rollback
    )
)
if not exist "%SJ_REPORT_DEST%\" (
    mkdir "%SJ_REPORT_DEST%" >nul 2>&1 || goto :rollback
    set "SJ_CREATED_DIR=1"
)
set "SJ_REASON=state_read_failed"
if exist "%SJ_REPORT_DEST%\updater.state" (
    copy /b /y "%SJ_REPORT_DEST%\updater.state" "%SJ_WORK%\state.in" >nul || goto :rollback
    pushd "%SJ_WORK%" || goto :rollback
    call :read_state
    if errorlevel 1 (
        popd
        goto :rollback
    )
    popd
)
set "SJ_INSTALL_SRC=standalone"
if not "%PROXY_DLL:\3853257361\=%"=="%PROXY_DLL%" set "SJ_INSTALL_SRC=workshop"
if not "%PROXY_DLL:\workshop-3853257361\=%"=="%PROXY_DLL%" set "SJ_INSTALL_SRC=workshop"
set "SJ_REASON=state_write_failed"
(
    if defined SJ_REVOKED echo primary_revoked=1
    echo install_source=%SJ_INSTALL_SRC%
) >"%SJ_WORK%\new-updater.state"
if not exist "%SJ_WORK%\new-updater.state" goto :rollback
pushd "%SJ_WORK%" || goto :rollback
findstr /x /l /c:"install_source=%SJ_INSTALL_SRC%" new-updater.state >nul || (
    popd
    goto :rollback
)
if defined SJ_REVOKED (
    findstr /x /l /c:"primary_revoked=1" new-updater.state >nul || (
        popd
        goto :rollback
    )
)
popd

set "SJ_REASON=dll_replace_failed"
if exist "%TARGET_DLL%" (
    if defined NEED_BAK (
        move /y "%TARGET_DLL%" "%TARGET_DLL%.bak" >nul || goto :rollback
    ) else (
        move /y "%TARGET_DLL%" "%SJ_WORK%\old-dbghelp.dll" >nul || goto :rollback
    )
    set "SJ_OLD_DLL=1"
)
move /y "%SJ_WORK%\new-dbghelp.dll" "%TARGET_DLL%" >nul || goto :rollback
set "SJ_NEW_DLL=1"
set "SJ_COMMIT=1"
for %%F in (%SJ_FILES%) do (
    set "SJ_REASON=replace_failed_%%F"
    if exist "%SJ_REPORT_DEST%\%%F\" goto :rollback
    if exist "%SJ_REPORT_DEST%\%%F" (
        move /y "%SJ_REPORT_DEST%\%%F" "%SJ_WORK%\old-%%F" >nul || goto :rollback
    )
    move /y "%SJ_WORK%\new-%%F" "%SJ_REPORT_DEST%\%%F" >nul || goto :rollback
)
set "SJ_REASON=updater_cleanup_failed"
if exist "%SJ_BADGE%" if not exist "%SJ_BADGE%\" (
    move /y "%SJ_BADGE%" "%SJ_WORK%\old-badge.txt" >nul || goto :rollback
)
for %%U in (engines previous .staging .trash updater_status.txt) do (
    if exist "%SJ_REPORT_DEST%\%%U" (
        move /y "%SJ_REPORT_DEST%\%%U" "%SJ_WORK%\old-%%U" >nul || goto :rollback
    )
)
rd /s /q "%SJ_WORK%" >nul 2>&1
if exist "%SJ_WORK%\" echo [WARN] Close the reporter and remove "%SJ_WORK%".
if exist "%SJ_REPORT_SRC%\" echo Reports include logs, Lua locals, telemetry and minidumps. Disable with STARVEJIT_REPORTS=0.
call :log ok ""
goto :ok

:rollback
if exist "%SJ_WORK%\old-badge.txt" (
    move /y "%SJ_WORK%\old-badge.txt" "%SJ_BADGE%" >nul || set "SJ_RECOVERY=1"
)
rem A missing staged file after commit means its replacement was installed.
if defined SJ_COMMIT (
    for %%F in (%SJ_FILES%) do (
        if not exist "%SJ_WORK%\new-%%F" (
            move /y "%SJ_REPORT_DEST%\%%F" "%SJ_WORK%\new-%%F" >nul || set "SJ_RECOVERY=1"
        )
    )
    for %%F in (%SJ_FILES% engines previous .staging .trash updater_status.txt) do (
        if exist "%SJ_WORK%\old-%%F" (
            move /y "%SJ_WORK%\old-%%F" "%SJ_REPORT_DEST%\%%F" >nul || set "SJ_RECOVERY=1"
        )
    )
)
if defined SJ_NEW_DLL (
    move /y "%TARGET_DLL%" "%SJ_WORK%\new-dbghelp.dll" >nul || set "SJ_RECOVERY=1"
)
if defined SJ_OLD_DLL (
    if defined NEED_BAK (
        move /y "%TARGET_DLL%.bak" "%TARGET_DLL%" >nul || set "SJ_RECOVERY=1"
    ) else (
        move /y "%SJ_WORK%\old-dbghelp.dll" "%TARGET_DLL%" >nul || set "SJ_RECOVERY=1"
    )
)
if defined SJ_CREATED_DIR rd "%SJ_REPORT_DEST%" >nul 2>&1
if defined SJ_RECOVERY (
    echo [ERROR] Recovery files kept in "%SJ_WORK%".
) else (
    rd /s /q "%SJ_WORK%" >nul 2>&1
)
call :log rolled_back "%SJ_REASON%"
goto :fail

:invalid
popd
echo [ERROR] Use a standalone StarveJIT x64 build. This DLL is invalid or needs a separate runtime.
call :log failed "%SJ_SRC_CHECK%"
goto :fail

:incomplete
echo [ERROR] Incomplete package. Extract the entire archive and try again.
call :log failed "%SJ_SRC_CHECK%"
goto :fail
:conflict
echo [ERROR] Both a third-party DLL and backup exist. Keeping both.
call :log failed conflict_existing_bak
goto :fail

:clean_setup
set "SJ_ID=%SJ_STALE:~10%"
if not defined SJ_ID exit /b 0
for /f "delims=0123456789abcdefABCDEF" %%X in ("%SJ_ID%") do exit /b 0
set "SJ_CLEAN=%BIN64_DIR%\%SJ_STALE%"
:clean_temps
rem Leave recovery files and unrelated contents intact.
set "SJ_ATTR="
for %%S in ("%SJ_CLEAN%") do set "SJ_ATTR=%%~aS"
if defined SJ_ATTR goto :clean_temps_attr
exit /b 0
:clean_temps_attr
if not "%SJ_ATTR:l=%"=="%SJ_ATTR%" exit /b 0
if exist "%SJ_CLEAN%\old-*" exit /b 0
for %%F in ("%SJ_CLEAN%\*") do if /i not "%%~xF"==".tmp" exit /b 0
if exist "%SJ_CLEAN%\*.tmp" del /q "%SJ_CLEAN%\*.tmp" >nul 2>&1
rd "%SJ_CLEAN%" >nul 2>&1
exit /b 0

:read_state
rem Normalize LF and CRLF before FINDSTR /X. Never run state text as commands.
for %%S in (state.in) do if %%~zS GTR 65536 exit /b 1
findstr /p /r /c:"." state.in >nul || exit /b 1
(
    for /f "usebackq tokens=* eol=#" %%L in ("state.in") do (
        set "SJ_LINE=%%L"
        setlocal EnableDelayedExpansion
        echo(!SJ_LINE!
        endlocal
    )
) >state.lines
if errorlevel 1 exit /b 1
findstr /v /r /x /c:"[a-z_][a-z_]*=[a-z0-9.]*" state.lines >nul
if errorlevel 2 exit /b 1
if not errorlevel 1 exit /b 1
findstr /b /l /c:"primary_revoked=" state.lines >state.rev
if errorlevel 2 exit /b 1
if errorlevel 1 exit /b 0
findstr /v /x /l /c:"primary_revoked=0" /c:"primary_revoked=1" state.rev >nul
if errorlevel 2 exit /b 1
if not errorlevel 1 exit /b 1
findstr /x /l /c:"primary_revoked=1" state.rev >nul
if errorlevel 2 exit /b 1
if not errorlevel 1 set "SJ_REVOKED=1"
exit /b 0

:check_report_dir
if not defined SJ_ATTR exit /b 1
if not "%SJ_ATTR:l=%"=="%SJ_ATTR%" exit /b 1
rem Never move a file in place of a staged directory, or the reverse.
for %%D in (engines previous .staging .trash) do (
    if exist "%SJ_REPORT_DEST%\%%D" if not exist "%SJ_REPORT_DEST%\%%D\" exit /b 1
)
for %%F in (StarveJITReporter.exe dsn.txt reporter.version updater.state updater.state.lock updater_status.txt updates.disabled .update.lock) do (
    if exist "%SJ_REPORT_DEST%\%%F\" exit /b 1
)
rem Opening for append without writing detects busy, read-shared lock files.
for %%F in (.update.lock updater.state.lock) do (
    if exist "%SJ_REPORT_DEST%\%%F" (
        type nul >>"%SJ_REPORT_DEST%\%%F" || exit /b 1
    )
)
exit /b 0

:owned
rem FINDSTR cannot open some Unicode paths. Pass an ASCII relative filename.
pushd "%BIN64_DIR%" || exit /b 1
findstr /m /l /c:"[StarveJIT pid=" dbghelp.dll >nul 2>&1 || goto :notowned
findstr /m /l /c:"Lua 5.1 C API entrypoints redirected" dbghelp.dll >nul 2>&1 || goto :notowned
popd
exit /b 0
:notowned
popd
exit /b 1

:owned_reporter_exe
pushd "%SJ_REPORT_DEST%" || exit /b 1
findstr /m /l /c:"StarveJIT reporter:" StarveJITReporter.exe >nul 2>&1 || goto :notowned
findstr /m /l /c:"starvejit-reporter/" StarveJITReporter.exe >nul 2>&1 || goto :notowned
popd
exit /b 0

:owned_reporter_dsn
for %%A in ("%SJ_REPORT_DEST%\dsn.txt") do if %%~zA GTR 512 exit /b 1
pushd "%SJ_REPORT_DEST%" || exit /b 1
findstr /b /i /c:"https://" /c:"http://127.0.0.1:" dsn.txt >nul 2>&1 || goto :notowned
findstr /l /c:"@" dsn.txt >nul 2>&1 || goto :notowned
popd
exit /b 0

:consider_steam_root
set "CSR=%~1"
if not defined CSR exit /b 0
set "CSR=%CSR:/=\%"
call :consider_lib "%CSR%"
for %%V in ("%CSR%\steamapps\libraryfolders.vdf" "%CSR%\config\libraryfolders.vdf") do (
    if exist "%%~V" (
        for /f "usebackq tokens=1,*" %%P in ("%%~V") do (
            if /i "%%~P"=="path" (
                call :consider_vdf_lib "%%~Q"
            ) else (
                rem Legacy libraryfolders.vdf uses a numeric key and quoted path.
                if not "%%~Q"=="" call :consider_vdf_lib "%%~Q"
            )
        )
    )
)
exit /b 0

:scan_fixed_drives
rem Subst mappings can be absent from the physical-drive inventory.
for /f "tokens=1 delims=\:" %%L in ('subst 2^>nul') do call :scan_drive_letter "%%L"
if defined SJ_HAS_PS (
    for /f "delims=" %%L in ('call "%SJ_PS%" -NoProfile -NonInteractive -Command "foreach ($d in [IO.DriveInfo]::GetDrives()) { try { if (([int]$d.DriveType -in 2,3,6) -and $d.IsReady) { $d.Name.Substring(0,1) } } catch {} }" 2^>nul') do (
        call :scan_drive_letter "%%L"
    )
    exit /b 0
)
if defined SystemDrive call :scan_drive_letter "%SystemDrive:~0,1%"
rem Older Windows without PowerShell: query actual local volumes, never A..Z.
for /f "tokens=1 delims=:" %%L in ('wmic logicaldisk where "DriveType=3 or DriveType=2" get DeviceID 2^>nul ^| findstr /r "^[A-Za-z]:"') do call :scan_drive_letter "%%L"
exit /b 0

:scan_drive_letter
set "SJ_DRV=%~1"
if not defined SJ_DRV exit /b 0
set "SJ_DRV=%SJ_DRV:~0,1%"
if not exist "%SJ_DRV%:\" exit /b 0
for %%P in (
    "%SJ_DRV%:\Program Files (x86)\Steam"
    "%SJ_DRV%:\Program Files\Steam"
    "%SJ_DRV%:\Steam"
    "%SJ_DRV%:\SteamLibrary"
    "%SJ_DRV%:\Games\Steam"
    "%SJ_DRV%:\Games\SteamLibrary"
    "%SJ_DRV%:\Game\Steam"
    "%SJ_DRV%:\Game\SteamLibrary"
) do (
    if exist "%%~P\steamapps\" call :consider_steam_root "%%~P"
)
exit /b 0

:consider_vdf_lib
set "CVL=%~1"
if not defined CVL exit /b 0
if not "%CVL:~1,1%"==":" exit /b 0
set "CVL=%CVL:\\=\%"
if exist "%CVL%\steamapps\" call :consider_lib "%CVL%"
exit /b 0

:consider_lib
set "CL_ROOT=%~1"
if not exist "%CL_ROOT%\steamapps\" exit /b 0
set "CL_DIR="
if exist "%CL_ROOT%\steamapps\appmanifest_322330.acf" (
    for /f "usebackq tokens=1,*" %%A in ("%CL_ROOT%\steamapps\appmanifest_322330.acf") do (
        if /i "%%~A"=="installdir" set "CL_DIR=%%~B"
    )
)
call :try_cl_dir
if exist "%CL_ROOT%\steamapps\common\Don't Starve Together\" call :consider_dir "%CL_ROOT%\steamapps\common\Don't Starve Together"
set "CL_DIR="
if exist "%CL_ROOT%\steamapps\appmanifest_343050.acf" (
    for /f "usebackq tokens=1,*" %%A in ("%CL_ROOT%\steamapps\appmanifest_343050.acf") do (
        if /i "%%~A"=="installdir" set "CL_DIR=%%~B"
    )
)
call :try_cl_dir
if exist "%CL_ROOT%\steamapps\common\Don't Starve Together Dedicated Server\" call :consider_dir "%CL_ROOT%\steamapps\common\Don't Starve Together Dedicated Server"
exit /b 0

:try_cl_dir
if not defined CL_DIR exit /b 0
if "%CL_DIR%"==".." exit /b 0
if "%CL_DIR%"=="." exit /b 0
if not "%CL_DIR:\=%"=="%CL_DIR%" exit /b 0
if not "%CL_DIR:/=%"=="%CL_DIR%" exit /b 0
if not "%CL_DIR::=%"=="%CL_DIR%" exit /b 0
call :consider_dir "%CL_ROOT%\steamapps\common\%CL_DIR%"
exit /b 0

:consider_dir
set "CD_CAND=%~1"
if not defined CD_CAND exit /b 0
set "CD_SAVED_DST=%DST_DIR%"
set "DST_DIR="
set "CAND=%CD_CAND%"
call :normalize
set "CD_NORM=%DST_DIR%"
set "DST_DIR=%CD_SAVED_DST%"
if not defined CD_NORM exit /b 0
set "CD_CLIENT=0"
set "CD_APPID=343050"
if exist "%CD_NORM%\bin64\dontstarve_steam_x64.exe" (
    set "CD_CLIENT=1"
    set "CD_APPID=322330"
)
set "CD_BUILD=0"
for %%N in ("%CD_NORM%") do set "CD_LEAF=%%~nxN"
for %%P in ("%CD_NORM%\..") do set "CD_COMMON=%%~fP"
for %%P in ("%CD_COMMON%") do (
    set "CD_PARENT=%%~nxP"
    set "CD_STEAMAPPS=%%~dpP"
)
if /i "%CD_PARENT%"=="common" call :read_buildid "%CD_STEAMAPPS%appmanifest_%CD_APPID%.acf"
if not defined DST_DIR goto :accept_cand
if %CD_CLIENT% GTR %BEST_CLIENT% goto :accept_cand
if %CD_CLIENT% LSS %BEST_CLIENT% exit /b 0
if %CD_BUILD% GTR %BEST_BUILD% goto :accept_cand
exit /b 0
:accept_cand
set "DST_DIR=%CD_NORM%"
set "BEST_CLIENT=%CD_CLIENT%"
set "BEST_BUILD=%CD_BUILD%"
exit /b 0

:read_buildid
set "CD_BUILD=0"
set "CD_IDIR="
if not exist "%~1" exit /b 0
for /f "usebackq tokens=1,*" %%A in ("%~1") do (
    if /i "%%~A"=="buildid" set "CD_BUILD=%%~B"
    if /i "%%~A"=="installdir" set "CD_IDIR=%%~B"
)
if defined CD_IDIR if /i not "%CD_IDIR%"=="%CD_LEAF%" set "CD_BUILD=0"
set "CD_BAD="
for /f "delims=0123456789" %%X in ("%CD_BUILD%") do set "CD_BAD=1"
if defined CD_BAD set "CD_BUILD=0"
if not defined CD_BUILD set "CD_BUILD=0"
:strip_zero
if "%CD_BUILD%"=="0" exit /b 0
if not "%CD_BUILD:~0,1%"=="0" exit /b 0
set "CD_BUILD=%CD_BUILD:~1%"
if not defined CD_BUILD set "CD_BUILD=0"
goto :strip_zero

:normalize
if not defined CAND exit /b 0
set "CAND=%CAND:"=%"
set "CAND=%CAND:/=\%"
if not defined CAND exit /b 0
for %%D in ("%CAND%") do set "CAND=%%~fD"
:strip_slash
if not defined CAND exit /b 0
if not "%CAND:~-1%"=="\" goto :strip_done
if "%CAND:~1%"==":\" goto :strip_done
set "CAND=%CAND:~0,-1%"
goto :strip_slash
:strip_done
for %%D in ("%CAND%") do if /i "%%~nxD"=="bin64" for %%P in ("%%~fD\..") do set "CAND=%%~fP"
if exist "%CAND%\bin64\dontstarve_steam_x64.exe" set "DST_DIR=%CAND%"
if exist "%CAND%\bin64\dontstarve_dedicated_server_nullrenderer_x64.exe" set "DST_DIR=%CAND%"
if exist "%CAND%\bin\dontstarve_steam.exe" set "ONLY32_DIR=%CAND%"
exit /b 0

:log
set "SJ_LOG_DIR=%TEMP%"
if not defined SJ_LOG_DIR set "SJ_LOG_DIR=%TMP%"
if not defined SJ_LOG_DIR exit /b 0
set "SJ_LOG_T=%BIN64_DIR%"
if not defined SJ_LOG_T set "SJ_LOG_T=%DST_DIR%"
if not defined SJ_LOG_T set "SJ_LOG_T=%ONLY32_DIR%"
if not defined SJ_LOG_T set "SJ_LOG_T=(none)"
set "SJ_LOG_S=%PROXY_DLL%"
if not defined SJ_LOG_S set "SJ_LOG_S=(none)"
set "SJ_LOG_C=%SJ_SRC_CHECK%"
if not defined SJ_LOG_C set "SJ_LOG_C=not_checked"
>>"%SJ_LOG_DIR%\starvejit_install.log" echo %DATE% %TIME% mode=%SJ_MODE% target="%SJ_LOG_T%" source="%SJ_LOG_S%" source_check=%SJ_LOG_C% result=%~1 reason="%~2" 2>nul
exit /b 0

:fail
echo [ERROR] install failed. Check the folder and close DST before retrying.
if "%~1"=="" pause
exit /b 1
:ok
echo [OK] StarveJIT install complete.
if "%~1"=="" pause
exit /b 0
