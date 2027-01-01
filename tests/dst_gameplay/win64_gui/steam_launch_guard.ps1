# Shared Win64 GUI Client launch & Steam modal guard (Windows PowerShell 5.1, pure ASCII).
# Prevents and auto-recovers from Steam's CEF "Launch Game with custom arguments" modal dialog
# (`SteamAPI_RestartAppIfNecessary(322330)`), lingering Klei `CrashReporter.exe` dialogs, and
# maximized Steam Store windows occluding live `dontstarve_steam_x64.exe` E2E runs.

Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class SjSteamLaunchWin32 {
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint lpdwProcessId);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hWnd, uint Msg, IntPtr wParam, IntPtr lParam);
}
"@ -ErrorAction SilentlyContinue

function Clear-SjSteamForegroundModal {
    # Cancel any open Steam CEF modal (e.g. stale "Launch Game with custom arguments" prompt)
    # via VK_ESCAPE (never Enter/Continue, which would spawn an unwanted duplicate Steam copy)
    # and minimize Steam's top-level window so `dontstarve_steam_x64.exe` stays unobstructed.
    $WM_KEYDOWN = 0x0100
    $WM_KEYUP   = 0x0101
    $VK_ESCAPE  = [IntPtr]0x1B
    $SW_MINIMIZE = 6
    Get-Process steamwebhelper, steam -ErrorAction SilentlyContinue | ForEach-Object {
        $h = $_.MainWindowHandle
        if ($h -ne [IntPtr]::Zero -and [SjSteamLaunchWin32]::IsWindowVisible($h) -and
            -not [SjSteamLaunchWin32]::IsIconic($h)) {
            [void][SjSteamLaunchWin32]::PostMessage($h, $WM_KEYDOWN, $VK_ESCAPE, [IntPtr]::Zero)
            [void][SjSteamLaunchWin32]::PostMessage($h, $WM_KEYUP,   $VK_ESCAPE, [IntPtr]::Zero)
            Start-Sleep -Milliseconds 120
            [void][SjSteamLaunchWin32]::ShowWindow($h, $SW_MINIMIZE)
        }
    }
}

function Initialize-SjWin64GuiLaunch {
    param(
        [Parameter(Mandatory=$true)][string]$ClientBinDir,
        [string]$DedicatedServerBinDir = ''
    )
    $env:STARVEJIT_REPORTS = '0'
    $env:SteamAppId  = '322330'
    $env:SteamGameId = '322330'

    Get-Process CrashReporter -ErrorAction SilentlyContinue | Stop-Process -Force

    if (-not (Test-Path -LiteralPath $ClientBinDir -PathType Container)) {
        throw "ClientBinDir does not exist: $ClientBinDir"
    }
    $appIdPath = Join-Path $ClientBinDir 'steam_appid.txt'
    [IO.File]::WriteAllText($appIdPath, '322330', [Text.Encoding]::ASCII)
    if ([IO.File]::ReadAllText($appIdPath).Trim() -ne '322330') {
        throw "Failed to write steam_appid.txt=322330 in $ClientBinDir"
    }

    if ($DedicatedServerBinDir -and (Test-Path -LiteralPath $DedicatedServerBinDir -PathType Container)) {
        $cFull = [IO.Path]::GetFullPath($ClientBinDir).TrimEnd('\')
        $sFull = [IO.Path]::GetFullPath($DedicatedServerBinDir).TrimEnd('\')
        if ($cFull -ieq $sFull) {
            throw "DedicatedServerBinDir must be separate from ClientBinDir so dedicated shards omit steam_appid.txt"
        }
        Remove-Item -LiteralPath (Join-Path $DedicatedServerBinDir 'steam_appid.txt') -Force -ErrorAction SilentlyContinue
    }

    $steamExe = 'C:\Program Files (x86)\Steam\steam.exe'
    if (-not (Get-Process steam -ErrorAction SilentlyContinue)) {
        if (Test-Path -LiteralPath $steamExe) {
            Start-Process -FilePath $steamExe -ArgumentList '-silent', '-no-browser' | Out-Null
        }
    }
    if (Test-Path -LiteralPath $steamExe) {
        # Steam writes ActiveProcess\pid immediately on launch while ActiveUser is still 0
        # and Steam3Master IPC is not yet ready; calling SteamAPI_Init() before ActiveUser != 0
        # triggers "Steam must be running to play this game (SteamAPI_Init() failed)."
        $steamSw = [Diagnostics.Stopwatch]::StartNew()
        $steamReady = $false
        while ($steamSw.Elapsed.TotalSeconds -lt 60) {
            $ap = Get-ItemProperty -Path 'HKCU:\Software\Valve\Steam\ActiveProcess' -ErrorAction SilentlyContinue
            if ($ap -and $ap.pid -gt 0 -and $ap.ActiveUser -ne 0 -and
                (Get-Process -Id $ap.pid -ErrorAction SilentlyContinue)) {
                $steamReady = $true
                break
            }
            Start-Sleep -Milliseconds 400
        }
        if (-not $steamReady) {
            throw 'Steam client IPC (ActiveProcess\pid > 0 and ActiveUser != 0) did not become ready within 60s'
        }
    }

    Clear-SjSteamForegroundModal
}

function Wait-SjWin64GuiClient {
    param(
        [Parameter(Mandatory=$true)][Diagnostics.Process]$Process,
        [int]$TimeoutSeconds = 300,
        [scriptblock]$OnFailureCleanup = $null
    )
    $SW_RESTORE = 9
    $focusedOnce = $false
    $sw = [Diagnostics.Stopwatch]::StartNew()

    while (-not $Process.WaitForExit(2000)) {
        $cr = @(Get-Process CrashReporter -ErrorAction SilentlyContinue)
        if ($cr.Count -gt 0) {
            $cr | Stop-Process -Force
            try { $Process.Kill() } catch {}
            if ($OnFailureCleanup) { & $OnFailureCleanup }
            throw 'Klei CrashReporter detected during Win64 GUI Client run!'
        }

        # Auto-dismiss & minimize Steam if steamwebhelper un-minimizes or steals foreground mid-run
        $fg = [SjSteamLaunchWin32]::GetForegroundWindow()
        if ($fg -ne [IntPtr]::Zero) {
            [uint32]$fgPid = 0
            [void][SjSteamLaunchWin32]::GetWindowThreadProcessId($fg, [ref]$fgPid)
            if ($fgPid -ne 0) {
                $fgProc = Get-Process -Id $fgPid -ErrorAction SilentlyContinue
                if ($fgProc -and ($fgProc.ProcessName -ieq 'steamwebhelper' -or $fgProc.ProcessName -ieq 'steam')) {
                    Clear-SjSteamForegroundModal
                    $focusedOnce = $false
                }
            }
        }

        if (-not $focusedOnce) {
            $Process.Refresh()
            if ($Process.MainWindowHandle -ne [IntPtr]::Zero) {
                [void][SjSteamLaunchWin32]::ShowWindow($Process.MainWindowHandle, $SW_RESTORE)
                [void][SjSteamLaunchWin32]::SetForegroundWindow($Process.MainWindowHandle)
                $focusedOnce = $true
            }
        }

        if ($sw.Elapsed.TotalSeconds -gt $TimeoutSeconds) {
            try { $Process.Kill() } catch {}
            if ($OnFailureCleanup) { & $OnFailureCleanup }
            throw "Win64 GUI Client timed out after ${TimeoutSeconds}s"
        }
    }
    Get-Process CrashReporter -ErrorAction SilentlyContinue | Stop-Process -Force
    Clear-SjSteamForegroundModal
    return $true
}
