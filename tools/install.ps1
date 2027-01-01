# StarveJIT Windows x64 One-Line Installer / Uninstaller
# Usage:
#   Install:   irm https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.ps1 | iex
#   Uninstall: & ([scriptblock]::Create((irm https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.ps1))) -Uninstall
param(
    [switch]$Uninstall,
    [string]$DstDir = "",
    [string]$LocalPackage = ""
)

$ErrorActionPreference = "Stop"
$Repo = "f1sherb0y/StarveJIT"

# Keep this file pure ASCII without a BOM. PowerShell 5.1 needs a BOM to read
# non-ASCII text from a file, but "irm ... | iex" fails to parse a BOM.
$zh = @{
    PickFolder    = '\u8bf7\u9009\u62e9\u9965\u8352\u8054\u673a\u7248\u6e38\u620f\u76ee\u5f55'
    BadRuntime    = '\u6b64\u7248\u672c\u7f3a\u5c11\u8fd0\u884c\u5e93\uff0c\u8bf7\u4e0b\u8f7d\u4fee\u590d\u7248\u3002'
    Removed       = '\u5378\u8f7d\u5b8c\u6210'
    Reports       = '\u9ed8\u8ba4\u4e0a\u62a5\u65e5\u5fd7\u3001Lua \u5c40\u90e8\u53d8\u91cf\u3001\u8fd0\u884c\u6570\u636e\u548c\u5c0f\u578b\u8f6c\u50a8\u3002\u5173\u95ed'
    Installed     = '\u5b89\u88c5\u5b8c\u6210'
    CloseGame     = '\u8bf7\u5148\u5173\u95ed\u6e38\u620f\uff08\u542b\u540e\u53f0\u6d1e\u7a74/\u4e13\u670d\u8fdb\u7a0b\uff09\u548c\u4e0a\u62a5\u7a0b\u5e8f\u540e\u91cd\u8bd5\u3002'
    AccessDenied  = '\u5199\u5165\u6743\u9650\u88ab\u62d2\u7edd\uff1a\u8bf7\u53f3\u952e\u4ee5\u7ba1\u7406\u5458\u8eab\u4efd\u8fd0\u884c\uff0c\u6216\u68c0\u67e5 360/\u706b\u7ed2/Defender \u662f\u5426\u62e6\u622a\u4e86 bin64 \u76ee\u5f55\u3002'
    UnrelatedFile = '\u68c0\u6d4b\u5230\u975e StarveJIT \u6587\u4ef6\uff0c\u5df2\u4fdd\u7559\u5e76\u4e2d\u6b62\uff1a'
    WarnProxy     = '\u68c0\u6d4b\u5230 bin64 \u5b58\u5728\u5176\u4ed6\u6ce8\u5165 DLL\uff0c\u8bf7\u5220\u9664\u4ee5\u907f\u514d\u51b2\u7a81\u6216\u95ea\u9000\uff1a'
    NoGame        = '\u672a\u627e\u5230 64 \u4f4d\u6e38\u620f\u76ee\u5f55\u3002'
}
foreach ($key in @($zh.Keys)) { $zh[$key] = [regex]::Unescape($zh[$key]) }

$script:installMode = if ($LocalPackage) {
    if ($Uninstall) { 'ps-local-uninstall' } else { 'ps-local-install' }
} else {
    if ($Uninstall) { 'ps-online-uninstall' } else { 'ps-online-install' }
}
$script:installTarget = ''
$script:installSource = ''
$script:installSourceCheck = if ($Uninstall) { 'n/a' } else { 'not_checked' }
$script:installLogWritten = $false

function Write-InstallLog([string]$Result, [string]$Reason = '', [string]$Target = '', [string]$Source = '', [string]$SourceCheck = '') {
    try {
        $logPath = Join-Path ([IO.Path]::GetTempPath()) 'starvejit_install.log'
        $ts = [DateTime]::UtcNow.ToString('yyyy-MM-ddTHH:mm:ssZ')
        $tVal = if ($Target) { $Target } elseif ($script:installTarget) { $script:installTarget } else { '(none)' }
        $sVal = if ($Source) { $Source } elseif ($script:installSource) { $script:installSource } else { '(none)' }
        $cVal = if ($SourceCheck) { $SourceCheck } else { $script:installSourceCheck }
        $rClean = ($Reason -replace '[\r\n]+', ' ').Trim()
        if ($rClean.Length -gt 300) { $rClean = $rClean.Substring(0, 300) }
        $rClean = $rClean.Replace('"', "'")
        $tClean = $tVal.Replace('"', "'")
        $sClean = $sVal.Replace('"', "'")
        $line = '{0} mode={1} target="{2}" source="{3}" source_check={4} result={5} reason="{6}"' -f `
            $ts, $script:installMode, $tClean, $sClean, $cVal, $Result, $rClean
        if ([IO.File]::Exists($logPath) -and (Get-Item -LiteralPath $logPath).Length -gt 32768) {
            $existing = [IO.File]::ReadAllLines($logPath, [Text.Encoding]::UTF8)
            $keep = if ($existing.Length -gt 40) { $existing[($existing.Length - 40)..($existing.Length - 1)] } else { $existing }
            [IO.File]::WriteAllLines($logPath, $keep, (New-Object Text.UTF8Encoding($false)))
        }
        [IO.File]::AppendAllText($logPath, $line + "`r`n", (New-Object Text.UTF8Encoding($false)))
        $script:installLogWritten = $true
    } catch {}
}

# Ensure TLS 1.2 works on Windows 10 PowerShell 5.1 when downloading from GitHub
try {
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
} catch {}

function Normalize-DstDir([string]$Path) {
    if (-not $Path) { return $null }
    $d = $Path.Trim().Trim('"').Replace('/', '\').TrimEnd('\')
    if (-not $d -or -not (Test-Path -LiteralPath $d -PathType Container)) { return $null }

    if ((Test-Path -LiteralPath (Join-Path $d "bin64\dontstarve_steam_x64.exe")) -or
        (Test-Path -LiteralPath (Join-Path $d "bin64\dontstarve_dedicated_server_nullrenderer_x64.exe"))) {
        return (Get-Item -LiteralPath $d).FullName
    }
    if ((Split-Path -Leaf $d) -eq "bin64" -and ((Test-Path -LiteralPath (Join-Path $d "dontstarve_steam_x64.exe")) -or
        (Test-Path -LiteralPath (Join-Path $d "dontstarve_dedicated_server_nullrenderer_x64.exe")))) {
        return (Get-Item -LiteralPath $d).Parent.FullName
    }
    return $null
}

# Enumerate only local candidates for the fallback scan. Steam can name a
# custom library on another mounted drive. Never test every drive letter.
function Test-ScanDrive($Drive) {
    return ($Drive.DriveType -in @([IO.DriveType]::Fixed, [IO.DriveType]::Removable, [IO.DriveType]::Ram)) -and $Drive.IsReady
}

function Test-SteamLocation([string]$Path) {
    if ($Path -notmatch '^[a-z]:[\\/]') { return $false }
    try {
        $drive = [IO.DriveInfo]::new($Path.Substring(0, 1))
        return $drive.DriveType -notin @([IO.DriveType]::NoRootDirectory, [IO.DriveType]::Unknown) -and $drive.IsReady
    } catch { return $false }
}

function Get-SteamLibraries([string]$PreferredRoot = '') {
    $roots = New-Object System.Collections.Generic.List[string]
    $seenRoots = New-Object System.Collections.Generic.HashSet[string]([StringComparer]::OrdinalIgnoreCase)
    function Add-Root([string]$p) {
        if (-not $p) { return }
        $clean = $p.Trim().Trim('"').Replace('/', '\').TrimEnd('\')
        if ($clean -and $seenRoots.Add($clean) -and (Test-SteamLocation $clean) -and [IO.Directory]::Exists($clean)) {
            $roots.Add($clean)
        }
    }

    Add-Root $PreferredRoot
    foreach ($k in "HKCU:\Software\Valve\Steam", "HKLM:\SOFTWARE\WOW6432Node\Valve\Steam", "HKLM:\SOFTWARE\Valve\Steam") {
        try {
            $p = Get-ItemProperty -Path $k -ErrorAction Stop
            if ($p.SteamPath)   { Add-Root $p.SteamPath }
            if ($p.InstallPath) { Add-Root $p.InstallPath }
            if ($p.SteamExe)    { Add-Root (Split-Path -Parent $p.SteamExe) }
        } catch {}
    }

    foreach ($ak in @(
        "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 322330",
        "HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 322330",
        "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 343050",
        "HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 343050"
    )) {
        try {
            $loc = (Get-ItemProperty -Path $ak -ErrorAction Stop).InstallLocation
            if ($loc) {
                $commonDir = Split-Path -Parent ($loc.Trim().Trim('"').Replace('/', '\').TrimEnd('\'))
                if ($commonDir -and (Split-Path -Leaf $commonDir) -ieq 'common') {
                    $steamappsDir = Split-Path -Parent $commonDir
                    if ($steamappsDir -and (Split-Path -Leaf $steamappsDir) -ieq 'steamapps') {
                        Add-Root (Split-Path -Parent $steamappsDir)
                    }
                }
            }
        } catch {}
    }

    try {
        Get-Process -Name steam -ErrorAction SilentlyContinue | ForEach-Object {
            if ($_.Path) { Add-Root (Split-Path -Parent $_.Path) }
        }
    } catch {}

    foreach ($drv in [IO.DriveInfo]::GetDrives()) {
        try {
            if (Test-ScanDrive $drv) {
                $r = $drv.RootDirectory.FullName
                foreach ($sub in "Program Files (x86)\Steam", "Program Files\Steam", "Steam", "SteamLibrary", "Games\Steam", "Games\SteamLibrary", "Game\Steam", "Game\SteamLibrary") {
                    Add-Root (Join-Path $r $sub)
                }
            }
        } catch {}
    }

    $libs = New-Object System.Collections.Generic.List[string]
    $seenLibs = New-Object System.Collections.Generic.HashSet[string]([StringComparer]::OrdinalIgnoreCase)
    function Add-Lib([string]$p) {
        if (-not $p) { return }
        $clean = $p.Trim().Trim('"').Replace('\\', '\').Replace('/', '\').TrimEnd('\')
        if ($clean -and $seenLibs.Add($clean) -and (Test-SteamLocation $clean) -and [IO.Directory]::Exists($clean)) {
            $libs.Add($clean)
        }
    }

    foreach ($r in $roots) {
        Add-Lib $r
        foreach ($relVdf in "steamapps\libraryfolders.vdf", "config\libraryfolders.vdf") {
            $vdf = Join-Path $r $relVdf
            if (Test-Path -LiteralPath $vdf) {
                try {
                    # Always read as UTF-8 so non-ASCII (e.g. Chinese) custom library paths do not mojibake on PS 5.1
                    $txt = [IO.File]::ReadAllText($vdf, [Text.Encoding]::UTF8)
                    foreach ($m in [regex]::Matches($txt, '"path"\s+"([^"]+)"')) {
                        Add-Lib $m.Groups[1].Value
                    }
                    foreach ($m in [regex]::Matches($txt, '(?m)^\s*"\d+"\s+"([A-Za-z]:[^"]+)"')) {
                        Add-Lib $m.Groups[1].Value
                    }
                } catch {}
            }
        }
    }

    return $libs.ToArray()
}

function Read-ManifestInfo([string]$ManifestPath) {
    $info = @{ InstallDir = ''; BuildId = [long]0 }
    if (-not $ManifestPath -or -not [IO.File]::Exists($ManifestPath)) { return $info }
    try {
        $txt = [IO.File]::ReadAllText($ManifestPath, [Text.Encoding]::UTF8)
        $mDir = [regex]::Match($txt, '"installdir"\s+"([^"]+)"')
        if ($mDir.Success) { $info.InstallDir = $mDir.Groups[1].Value }
        $mBid = [regex]::Match($txt, '"buildid"\s+"(\d+)"')
        if ($mBid.Success) { $info.BuildId = [long]$mBid.Groups[1].Value }
    } catch {}
    return $info
}

function Find-DstTargets([string[]]$Libs, [string]$Explicit, [ref]$Only32Out) {
    $entries = New-Object 'System.Collections.Generic.Dictionary[string, object]' ([StringComparer]::OrdinalIgnoreCase)
    function Try-Add([string]$cand, [long]$buildId = 0, [int]$hasManifest = 0, [int]$fromRegistry = 0) {
        if (-not $cand) { return }
        $norm = Normalize-DstDir $cand
        if ($norm) {
            $isClient = if ([IO.File]::Exists((Join-Path $norm 'bin64\dontstarve_steam_x64.exe'))) { 1 } else { 0 }
            if ($buildId -eq 0) {
                try {
                    $parent = Split-Path -Parent $norm
                    if ($parent -and (Split-Path -Leaf $parent) -eq 'common') {
                        $steamapps = Split-Path -Parent $parent
                        $appId = if ($isClient -eq 1) { '322330' } else { '343050' }
                        $mi = Read-ManifestInfo (Join-Path $steamapps ("appmanifest_{0}.acf" -f $appId))
                        if ($mi.InstallDir -and ($mi.InstallDir -ieq (Split-Path -Leaf $norm))) {
                            $hasManifest = 1
                            if ($mi.BuildId -gt $buildId) { $buildId = $mi.BuildId }
                        }
                    }
                } catch {}
            }
            if ($entries.ContainsKey($norm)) {
                $e = $entries[$norm]
                if ($isClient -gt $e.IsClient) { $e.IsClient = $isClient }
                if ($buildId -gt $e.BuildId) { $e.BuildId = $buildId }
                if ($hasManifest -gt $e.HasManifest) { $e.HasManifest = $hasManifest }
                if ($fromRegistry -gt $e.FromRegistry) { $e.FromRegistry = $fromRegistry }
            } else {
                $entries[$norm] = [PSCustomObject]@{
                    Path         = $norm
                    IsClient     = $isClient
                    BuildId      = $buildId
                    HasManifest  = $hasManifest
                    FromRegistry = $fromRegistry
                    Order        = $entries.Count
                }
            }
        } elseif (-not $Only32Out.Value) {
            $d = $cand.Trim().Trim('"').Replace('/', '\').TrimEnd('\')
            if ($d -and (Test-Path -LiteralPath $d) -and (Test-Path -LiteralPath (Join-Path $d "bin\dontstarve_steam.exe"))) {
                $Only32Out.Value = $d
            }
        }
    }

    if ($Explicit) {
        Try-Add $Explicit
        if ($entries.Count -eq 0) { return @() }
        return @((@($entries.Values)[0]).Path)
    }

    # 1. Direct Steam App Uninstall registry entries (exact install location for any custom library)
    $appKeys = @(
        "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 322330",
        "HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 322330",
        "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 343050",
        "HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 343050"
    )
    foreach ($k in $appKeys) {
        try {
            $loc = (Get-ItemProperty -Path $k -ErrorAction Stop).InstallLocation
            if ($loc -and (Test-SteamLocation $loc)) { Try-Add $loc 0 0 1 }
        } catch {}
    }

    # 2. Scan Steam libraries via appmanifest_*.acf + standard common folder names
    foreach ($l in $Libs) {
        foreach ($appId in "322330", "343050") {
            $acf = Join-Path $l ("steamapps\appmanifest_{0}.acf" -f $appId)
            $mi = Read-ManifestInfo $acf
            if ($mi.InstallDir -and $mi.InstallDir -notmatch '[\\/:]|^\.{1,2}$') {
                Try-Add (Join-Path $l (Join-Path "steamapps\common" $mi.InstallDir)) $mi.BuildId 1 0
            }
        }
        Try-Add (Join-Path $l "steamapps\common\Don't Starve Together")
        Try-Add (Join-Path $l "steamapps\common\Don't Starve Together Dedicated Server")
    }

    if ($entries.Count -eq 0) { return @() }
    $sorted = @($entries.Values) | Sort-Object `
        @{ Expression = { $_.IsClient }; Descending = $true }, `
        @{ Expression = { $_.BuildId }; Descending = $true }, `
        @{ Expression = { $_.HasManifest }; Descending = $true }, `
        @{ Expression = { $_.FromRegistry }; Descending = $true }, `
        @{ Expression = { $_.Order }; Ascending = $true }
    $targets = New-Object System.Collections.Generic.List[string]
    foreach ($item in @($sorted)) { $targets.Add($item.Path) }
    return $targets.ToArray()
}

function Prompt-DstDirInteractive {
    if (-not [Environment]::UserInteractive) { return $null }
    try {
        Add-Type -AssemblyName System.Windows.Forms -ErrorAction Stop
        $dlg = New-Object System.Windows.Forms.FolderBrowserDialog
        $dlg.Description = "Select Don't Starve Together folder (contains bin64) / $($zh.PickFolder)"
        $dlg.ShowNewFolderButton = $false
        if ($dlg.ShowDialog() -eq [System.Windows.Forms.DialogResult]::OK -and $dlg.SelectedPath) {
            return $dlg.SelectedPath
        }
    } catch {}
    try {
        $manual = Read-Host "Enter or drag your 'Don't Starve Together' folder path here (leave blank to cancel)"
        if ($manual) { return $manual }
    } catch {}
    return $null
}

function Test-StarveJitProxy([string]$File, [switch]$Installing) {
    if (-not [IO.File]::Exists($File)) { return $false }
    $bytes = [IO.File]::ReadAllBytes($File)
    if ($bytes.Length -lt 64 -or $bytes[0] -ne 77 -or $bytes[1] -ne 90) { return $false }
    $pe = [BitConverter]::ToInt32($bytes, 60)
    if ($pe -lt 0 -or $pe -gt $bytes.Length - 24 -or
        [BitConverter]::ToUInt32($bytes, $pe) -ne 0x4550 -or
        [BitConverter]::ToUInt16($bytes, ($pe+4)) -ne 0x8664) { return $false }
    $text = [Text.Encoding]::ASCII.GetString($bytes)
    if (-not $text.Contains('[StarveJIT pid=') -or -not $text.Contains('Lua 5.1 C API entrypoints redirected')) { return $false }
    if ($Installing -and $text -match '(?i)\x00lib(winpthread|gcc_s_seh|stdc\+\+|ssp|gomp)-\d+\.dll\x00') {
        $script:installSourceCheck = "mingw_runtime:$($Matches[0].Trim([char]0))"
        throw "This StarveJIT DLL requires $($Matches[0].Trim([char]0)). Please use a standalone build. $($zh.BadRuntime)"
    }
    return $true
}

function Get-ExpectedSha256([string]$ShaText, [string]$FileName) {
    if (-not $ShaText -or -not $FileName) { return $null }
    $pattern = '^([0-9a-fA-F]{64})[ \t]+\*?' + [regex]::Escape($FileName) + '[ \t]*$'
    foreach ($line in ($ShaText -split "`r?`n")) {
        if ($line -match $pattern) {
            return $Matches[1].ToLowerInvariant()
        }
    }
    return $null
}

function Get-ReleaseZipName([string]$ShaText) {
    foreach ($line in ($ShaText -split "`r?`n")) {
        if ($line -match '^[0-9a-fA-F]{64}[ \t]+\*?(StarveJIT-v[0-9A-Za-z.+-]+-win64-dst\.zip)[ \t]*$') {
            return $Matches[1]
        }
    }
    return $null
}

$reportFiles = @('StarveJITReporter.exe','dsn.txt','reporter.version')
$updaterRuntimeDirs = @('engines','previous','.staging','.trash')
$updaterStateFiles = @('updater.state','updater.state.lock','updater_status.txt','updates.disabled','.update.lock')

function Get-InstallSourceKind([string]$SourcePath, [string]$PkgPath = '') {
    foreach ($p in @($SourcePath, $PkgPath)) {
        if ($p -and $p -match '(^|[\\/])(workshop-)?3853257361([\\/]|$)') {
            return 'workshop'
        }
    }
    return 'standalone'
}

function Test-StarveJitReporterFile([string]$File) {
    if (-not $File -or -not [IO.File]::Exists($File)) { return $false }
    try {
        $item = Get-Item -LiteralPath $File -Force -ErrorAction Stop
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { return $false }
        $leaf = $item.Name
        if ($leaf -ieq 'reporter.version') {
            if ($item.Length -gt 128) { return $false }
            $txt = [IO.File]::ReadAllText($File, [Text.Encoding]::ASCII).Trim()
            return ($txt.Length -eq 0 -or $txt -match '^[0-9]+\.[0-9]+\.[0-9]+[0-9A-Za-z.+-]*$')
        }
        if ($leaf -ieq 'dsn.txt') {
            if ($item.Length -gt 512) { return $false }
            $txt = [IO.File]::ReadAllText($File, [Text.Encoding]::ASCII).Trim()
            return ($txt -match '^https?://[A-Za-z0-9]+@[A-Za-z0-9.-]+(:[0-9]{1,5})?/[0-9]+$')
        }
        if ($leaf -ieq 'StarveJITReporter.exe') {
            if ($item.Length -lt 64 -or $item.Length -gt 33554432) { return $false }
            $bytes = [IO.File]::ReadAllBytes($File)
            if ($bytes[0] -ne 77 -or $bytes[1] -ne 90) { return $false }
            $text = [Text.Encoding]::ASCII.GetString($bytes)
            return ($text.Contains('StarveJIT reporter:') -and $text.Contains('starvejit-reporter/'))
        }
    } catch {}
    return $false
}

function Get-RunningTargetProcesses([string]$BinDir, [string[]]$Names) {
    $hits = New-Object System.Collections.Generic.List[object]
    $prefix = $BinDir.TrimEnd('\') + '\'
    foreach ($n in $Names) {
        try {
            Get-Process -Name $n -ErrorAction SilentlyContinue | ForEach-Object {
                $pPath = $null
                try { $pPath = $_.Path } catch {}
                if ($pPath -and $pPath.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase)) {
                    $hits.Add($_)
                }
            }
        } catch {}
    }
    return $hits.ToArray()
}

function Wait-TargetProcessesIdle([string]$BinDir, [string]$Source) {
    $dstNames = @('dontstarve_steam_x64', 'dontstarve_dedicated_server_nullrenderer_x64')
    $dstProcs = @(Get-RunningTargetProcesses -BinDir $BinDir -Names $dstNames)
    if ($dstProcs.Count -gt 0) {
        for ($i = 0; $i -lt 3; $i++) {
            Start-Sleep -Milliseconds 500
            $dstProcs = @(Get-RunningTargetProcesses -BinDir $BinDir -Names $dstNames)
            if ($dstProcs.Count -eq 0) { break }
        }
    }
    if ($dstProcs.Count -gt 0) {
        $p0 = $dstProcs[0]
        Write-InstallLog -Result 'rolled_back' -Reason ("dst_running:{0}" -f $p0.ProcessName) -Target $BinDir -Source $Source
        throw "$($p0.ProcessName).exe (PID $($p0.Id)) is still running in $BinDir. Close DST and retry. $($zh.CloseGame)"
    }

    # StarveJITReporter.exe watches DST and flushes final logs for ~1-3s after DST closes.
    $repProcs = @(Get-RunningTargetProcesses -BinDir $BinDir -Names @('StarveJITReporter'))
    if ($repProcs.Count -gt 0) {
        for ($i = 0; $i -lt 12; $i++) {
            Start-Sleep -Milliseconds 500
            $repProcs = @(Get-RunningTargetProcesses -BinDir $BinDir -Names @('StarveJITReporter'))
            if ($repProcs.Count -eq 0) { break }
        }
    }
    if ($repProcs.Count -gt 0) {
        $r0 = $repProcs[0]
        Write-InstallLog -Result 'rolled_back' -Reason 'reporter_running' -Target $BinDir -Source $Source
        throw "StarveJITReporter.exe (PID $($r0.Id)) is still running in $BinDir. Wait a few seconds or end it in Task Manager, then retry. $($zh.CloseGame)"
    }
}

function Remove-StaleSetupDirs([string]$BinDir, [string]$ReporterDir) {
    # These are legacy setup paths. Only discard temporary files. Interrupted
    # transactions may contain the only copy of a user's previous files.
    $dirs = @(Get-ChildItem -LiteralPath $BinDir -Directory -Filter '.sj-setup-*' -Force |
              Where-Object { $_.Name -match '^\.sj-setup-[0-9a-f]+$' })
    $rb = Join-Path $ReporterDir '.sj-rb'
    if ([IO.Directory]::Exists($rb)) { $dirs += Get-Item -LiteralPath $rb -Force }
    foreach ($folder in $dirs) {
        if ($folder.Attributes -band [IO.FileAttributes]::ReparsePoint) { continue }
        try {
            $files = @(Get-ChildItem -LiteralPath $folder.FullName -Force)
            if ($files | Where-Object { $_.PSIsContainer -or $_.Extension -ne '.tmp' -or $_.Name -like 'old-*' }) {
                continue
            }
            foreach ($file in $files) { [IO.File]::Delete($file.FullName) }
            [IO.Directory]::Delete($folder.FullName)
        } catch {
            Write-Warning "Keeping stale setup directory $($folder.FullName). $_"
        }
    }
}

function Test-Package([string]$Dll) {
    $script:installSource = $Dll
    if (-not [IO.File]::Exists($Dll)) {
        $script:installSourceCheck = 'missing_dll'
        throw "Missing StarveJIT Win64 DLL (not found or quarantined by antivirus): $Dll"
    }
    if (-not (Test-StarveJitProxy $Dll -Installing)) {
        $script:installSourceCheck = 'invalid_proxy'
        throw "Invalid StarveJIT Win64 DLL: $Dll"
    }
    $dir = Join-Path (Split-Path -Parent $Dll) 'StarveJIT'
    if (Test-Path -LiteralPath $dir) {
        foreach ($name in $reportFiles) {
            $path = Join-Path $dir $name
            if (-not [IO.File]::Exists($path) -or (Get-Item -LiteralPath $path).Length -eq 0) {
                $script:installSourceCheck = "missing_reporter:$name"
                throw "Incomplete reporter package. Missing or empty file: $path"
            }
        }
    }
    $script:installSourceCheck = 'ok'
}

function Find-LocalWorkshopDll([string[]]$Libs, [string]$DstDir = '') {
    if ($DstDir) {
        # -DstDir restricts the install target, not the Workshop download location.
        $common = [IO.Directory]::GetParent($DstDir)
        $preferred = ''
        if ($common -and $common.Name -eq 'common' -and $common.Parent.Name -eq 'steamapps') {
            $preferred = $common.Parent.Parent.FullName
        }
        $Libs = @(Get-SteamLibraries -PreferredRoot $preferred)
    }
    foreach ($l in $Libs) {
        $dll = Join-Path $l 'steamapps\workshop\content\322330\3853257361\bin64\dbghelp.dll'
        if ([IO.File]::Exists($dll)) {
            try { Test-Package $dll; return $dll }
            catch { Write-Warning "Skipping incompatible Workshop package. $_" }
        }
    }
    $script:installSource = ''
    $script:installSourceCheck = 'not_checked'
}

# Preserve the sticky revocation bit even when a later record says zero.
# Never replace an unreadable, truncated or malformed updater state.
function Read-PrimaryRevoked([string]$Path) {
    if (-not [IO.File]::Exists($Path)) { return $false }
    $size = (Get-Item -LiteralPath $Path -Force).Length
    if ($size -eq 0 -or $size -gt 65536) { throw "Invalid updater state size: $Path" }
    $bytes = [IO.File]::ReadAllBytes($Path)
    if ($bytes -contains 0) {
        throw "Invalid updater state: $Path"
    }
    $text = [Text.UTF8Encoding]::new($false, $true).GetString($bytes)
    if ($text[0] -eq [char]0xfeff) { $text = $text.Substring(1) }
    $revoked = $false
    foreach ($line in ($text -split '\r?\n')) {
        if ($line -match '^[ \t]*(#|$)') { continue }
        if ($line -cnotmatch '^[ \t]*([^=\r]{1,63})=([^\r]{0,127})$') { throw "Invalid updater state: $Path" }
        $key = $Matches[1]
        $value = $Matches[2]
        if ($key.Trim() -eq 'primary_revoked') {
            if ($key -cne 'primary_revoked' -or $value -notmatch '^[01]$') { throw "Invalid primary_revoked in $Path" }
            if ($value -eq '1') { $revoked = $true }
        } elseif ($key -match '^(active_version|rejected_(client|server)|(pending|strikes)_(client|server)_ver)$') {
            if ($value -and $value -notmatch '^(0|[1-9][0-9]{0,8})(\.(0|[1-9][0-9]{0,8})){2}$') {
                throw "Invalid updater version in $Path"
            }
        } elseif ($key -match '^(pending_(client|server)_pid|strikes_(client|server)|last_remote_check_sec)$') {
            [uint64]$count = 0
            if ($value -notmatch '^[0-9]+$' -or -not [uint64]::TryParse($value, [ref]$count) -or
                ($key.StartsWith('strikes_') -and $count -gt 1000) -or
                ($key.StartsWith('pending_') -and $count -gt [uint32]::MaxValue)) {
                throw "Invalid updater counter in $Path"
            }
        } elseif ($key -eq 'install_source' -and $value.Length -ge 16) {
            throw "Invalid install source in $Path"
        }
    }
    return $revoked
}

function Update-StarveJit([string]$Target, [string]$Source) {
    $bin = Join-Path $Target 'bin64'
    $dll = Join-Path $bin 'dbghelp.dll'
    $bak = "$dll.bak"
    $dir = Join-Path $bin 'StarveJIT'
    $script:installTarget = $bin
    if ($Source) { $script:installSource = $Source }
    $script:installLogWritten = $false

    Wait-TargetProcessesIdle -BinDir $bin -Source $Source
    foreach ($path in @($dir) + @($updaterRuntimeDirs + $updaterStateFiles | ForEach-Object { Join-Path $dir $_ })) {
        if (Test-Path -LiteralPath $path) {
            $item = Get-Item -LiteralPath $path -Force
            if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
                throw "Keeping linked updater path: $path"
            }
            if ($item.PSIsContainer -ne ($path -eq $dir -or $item.Name -in $updaterRuntimeDirs)) {
                throw "Unexpected updater path type: $path"
            }
        }
    }
    Remove-StaleSetupDirs -BinDir $bin -ReporterDir $dir

    $hasDll = [IO.File]::Exists($dll)
    $ours = $hasDll -and (Test-StarveJitProxy $dll)
    $hasBackup = [IO.File]::Exists($bak)
    $hasMarker = [IO.File]::Exists((Join-Path $dir 'reporter.version'))
    $ownedReportFiles = @()
    $unrelatedReportFiles = @()
    foreach ($name in $reportFiles) {
        $dest = Join-Path $dir $name
        if ([IO.File]::Exists($dest)) {
            if ($hasMarker -or (Test-StarveJitReporterFile $dest)) {
                $ownedReportFiles += $name
            } else {
                $unrelatedReportFiles += $dest
            }
        }
    }
    $hasReporter = $hasMarker -or ($ownedReportFiles.Count -gt 0)
    $ownedUpdaterFiles = @()
    $hasUpdaterDirs = $false
    if ([IO.Directory]::Exists($dir)) {
        foreach ($uname in $updaterStateFiles) {
            $udest = Join-Path $dir $uname
            if ([IO.File]::Exists($udest)) {
                $ownedUpdaterFiles += $uname
            }
        }
        foreach ($dname in $updaterRuntimeDirs) {
            if ([IO.Directory]::Exists((Join-Path $dir $dname))) {
                $hasUpdaterDirs = $true
            }
        }
    }
    $hasUpdater = ($ownedUpdaterFiles.Count -gt 0) -or $hasUpdaterDirs

    if ($Uninstall -and -not $ours -and -not $hasReporter -and -not $hasUpdater) {
        Write-Host "[INFO] No StarveJIT installation at $Target. Existing files kept."
        Write-InstallLog -Result 'noop' -Reason 'not_installed' -Target $bin -Source $Source -SourceCheck 'n/a'
        return
    }
    if (-not $Uninstall -and $hasDll -and -not $ours -and $hasBackup) {
        Write-InstallLog -Result 'failed' -Reason 'conflict_existing_bak' -Target $bin -Source $Source
        throw "Both $dll and $bak belong to another installation. Neither was overwritten."
    }
    $reportSrc = if (-not $Uninstall -and $Source) { Join-Path (Split-Path -Parent $Source) 'StarveJIT' } else { '' }
    if (-not $Uninstall -and $reportSrc -and [IO.Directory]::Exists($reportSrc) -and $unrelatedReportFiles.Count -gt 0) {
        $badDest = $unrelatedReportFiles[0]
        Write-InstallLog -Result 'failed' -Reason 'unrelated_reporter_file' -Target $bin -Source $Source
        throw "Keeping unrelated file: $badDest ($($zh.UnrelatedFile) $badDest)"
    }
    if ($Uninstall -and $hasDll -and -not $ours) {
        Write-Warning "Keeping unrelated DLL and any backup in $bin"
    }
    $work = Join-Path $bin ('.sj-txn-' + [guid]::NewGuid().ToString('N'))
    $undo = New-Object System.Collections.Generic.List[object]
    $locks = @()
    $cleanup = $true
    $createdDir = $false
    try {
        [void][IO.Directory]::CreateDirectory($work)
    } catch {
        $mkdirErr = $_
        Write-InstallLog -Result 'failed' -Reason ("mkdir_failed:{0}" -f $mkdirErr) -Target $bin -Source $Source
        if ($mkdirErr.Exception -is [System.UnauthorizedAccessException]) {
            throw "Access denied writing to $bin. $($zh.AccessDenied) $mkdirErr"
        }
        throw
    }
    try {
        # Deny readers/writers while retaining delete sharing for journal renames.
        # Match the native staging -> state lock order and fail if either is busy.
        foreach ($name in '.update.lock', 'updater.state.lock') {
            $path = Join-Path $dir $name
            if ([IO.File]::Exists($path)) {
                $locks += [IO.File]::Open($path, 'Open', 'ReadWrite', 'Delete')
            }
        }
        $files = @()
        $copiedReporter = $false
        if (-not $Uninstall) {
            if ($reportSrc -and [IO.Directory]::Exists($reportSrc)) {
                foreach ($name in $reportFiles) {
                    [IO.File]::Copy((Join-Path $reportSrc $name), (Join-Path $work $name))
                    $files += $name
                }
                $copiedReporter = $true
            }
            $srcKind = Get-InstallSourceKind -SourcePath $Source -PkgPath $LocalPackage
            $stateDest = Join-Path $dir 'updater.state'
            $stateText = if (Read-PrimaryRevoked $stateDest) { "primary_revoked=1`n" } else { '' }
            $stateText += "install_source=$srcKind`n"
            [IO.File]::WriteAllText((Join-Path $work 'updater.state'), $stateText, (New-Object Text.UTF8Encoding($false)))
            $files += 'updater.state'
            if (-not [IO.Directory]::Exists($dir)) {
                [void][IO.Directory]::CreateDirectory($dir)
                $createdDir = $true
            }
            [IO.File]::Copy($Source, (Join-Path $work 'dbghelp.dll'))
        } else {
            if ($hasReporter) { $files += $ownedReportFiles }
            if ($ownedUpdaterFiles.Count -gt 0) { $files += $ownedUpdaterFiles }
        }

        # Journal renames on the same volume. Move dbghelp.dll FIRST so a locked
        # game DLL aborts before touching StarveJIT\*, preventing half-updated dirs.
        function Move-SetupFile([string]$From, [string]$To, [switch]$Directory) {
            if ($Directory) { [IO.Directory]::Move($From, $To) }
            else { [IO.File]::Move($From, $To) }
            $undo.Add(@{From=$To; To=$From; Directory=$Directory.IsPresent})
        }
        if ($ours) { Move-SetupFile $dll (Join-Path $work 'old-dbghelp.dll') }
        if (-not $Uninstall) {
            if ($hasDll -and -not $ours) { Move-SetupFile $dll $bak }
            Move-SetupFile (Join-Path $work 'dbghelp.dll') $dll
        } elseif ($ours -and $hasBackup) {
            Move-SetupFile $bak $dll
        }
        foreach ($name in $files) {
            $dest = Join-Path $dir $name
            if ([IO.File]::Exists($dest)) { Move-SetupFile $dest (Join-Path $work ("old-" + $name)) }
            if (-not $Uninstall) { Move-SetupFile (Join-Path $work $name) $dest }
        }
        # Invalidate stale status only when committing an install/removal.
        # Retain the user's updates.disabled preference across reinstalls.
        $status = Join-Path $dir 'updater_status.txt'
        if (-not $Uninstall -and [IO.File]::Exists($status)) {
            Move-SetupFile $status (Join-Path $work 'old-updater_status.txt')
        }
        foreach ($dname in $updaterRuntimeDirs) {
            $subDir = Join-Path $dir $dname
            if ([IO.Directory]::Exists($subDir)) {
                Move-SetupFile $subDir (Join-Path $work ("old-" + $dname)) -Directory
            }
        }
        $badge = Join-Path $Target 'data\unsafedata\starvejit_updater_status.txt'
        if ([IO.File]::Exists($badge)) {
            Move-SetupFile $badge (Join-Path $work 'old-badge.txt')
        }
        if ($Uninstall) {
            if (($hasReporter -or $hasUpdater) -and [IO.Directory]::Exists($dir) -and -not (Get-ChildItem -LiteralPath $dir -Force)) {
                [IO.Directory]::Delete($dir)
            }
            Write-Host "[OK] Removed StarveJIT from $Target / $($zh.Removed)"
            Write-InstallLog -Result 'ok' -Target $bin -Source $Source -SourceCheck 'n/a'
        } else {
            if ($copiedReporter) {
                Write-Host "Crash reports include logs, Lua locals, runtime data and minidumps by default."
                Write-Host "$($zh.Reports) / Disable: bin64\StarveJIT\StarveJITReporter.exe --disable or STARVEJIT_REPORTS=0"
            }
            Write-Host "[OK] StarveJIT installed / $($zh.Installed) $dll" -ForegroundColor Green
            $conflictDlls = @('dinput8.dll','winmm.dll','version.dll','iphlpapi.dll','Injector.dll','frida-gum.dll','lua51.dll','luajit.dll') |
                Where-Object { [IO.File]::Exists((Join-Path $bin $_)) }
            if ($conflictDlls -and $conflictDlls.Count -gt 0) {
                Write-Warning ("Conflicting proxy DLL(s) found in {0}: {1} ({2} {1})" -f $bin, ($conflictDlls -join ', '), $zh.WarnProxy)
            }
            Write-InstallLog -Result 'ok' -Target $bin -Source $Source
        }
    } catch {
        $failure = $_
        for ($i=$undo.Count-1; $i -ge 0; --$i) {
            try {
                if ($undo[$i].Directory) { [IO.Directory]::Move($undo[$i].From,$undo[$i].To) }
                else { [IO.File]::Move($undo[$i].From,$undo[$i].To) }
            }
            catch { $cleanup = $false; Write-Warning "Recovery files kept in $work. $_" }
        }
        if ($createdDir -and [IO.Directory]::Exists($dir) -and -not (Get-ChildItem -LiteralPath $dir -Force)) {
            [IO.Directory]::Delete($dir)
        }
        Write-InstallLog -Result 'rolled_back' -Reason ("$failure") -Target $bin -Source $Source
        $anyRunning = @(Get-Process -Name 'dontstarve_steam_x64','dontstarve_dedicated_server_nullrenderer_x64','StarveJITReporter' -ErrorAction SilentlyContinue)
        if (($failure.Exception -is [System.UnauthorizedAccessException]) -and $anyRunning.Count -eq 0) {
            throw "Access denied writing to $bin. $($zh.AccessDenied) $failure"
        }
        throw "Close DST and the reporter, then retry. $($zh.CloseGame) $failure"
    } finally {
        foreach ($lock in $locks) { $lock.Dispose() }
        if ($cleanup) {
            try { Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction Stop }
            catch { Write-Warning "Could not remove setup files in $work. $_" }
        }
    }
}

try {
$wsLibHint = $null
if ($LocalPackage) {
    $LocalPackage = (Get-Item -LiteralPath $LocalPackage).FullName
    if (-not $DstDir) {
        # Only walk parents for an explicit <DST>\mods\<Mod> copy. For Workshop
        # 3853257361, record its Steam library as priority 0 and still scan all
        # Steam libraries so cross-disk DST moves pick the active buildid/client.
        $folder = Get-Item -LiteralPath $LocalPackage
        if ($folder.Parent -and $folder.Parent.Name -eq 'mods') {
            $DstDir = Normalize-DstDir $folder.Parent.Parent.FullName
        } elseif ($folder.FullName -match '\\steamapps\\workshop\\content\\322330\\3853257361$') {
            $steamappsParent = $folder.Parent.Parent.Parent.Parent
            if ($steamappsParent -and $steamappsParent.Parent) {
                $wsLibHint = $steamappsParent.Parent.FullName
            }
        }
    }
}
$libs = @()
if (-not $DstDir) {
    $discovered = @(Get-SteamLibraries)
    if ($wsLibHint) {
        $libs = @($wsLibHint) + @($discovered | Where-Object { $_ -ine $wsLibHint })
    } else {
        $libs = $discovered
    }
}
$only32 = $null
$targets = @(Find-DstTargets -Libs $libs -Explicit $DstDir -Only32Out ([ref]$only32))

if ((-not $targets -or $targets.Count -eq 0) -and (-not $DstDir)) {
    Write-Host "[INFO] Could not auto-detect Don't Starve Together (64-bit)." -ForegroundColor Yellow
    if ($only32) {
        Write-Host "[WARN] Detected 32-bit DST at '$only32' without bin64\. StarveJIT requires 64-bit DST." -ForegroundColor Yellow
    }
    $picked = Prompt-DstDirInteractive
    if ($picked) {
        $targets = @(Find-DstTargets -Libs $libs -Explicit $picked -Only32Out ([ref]$only32))
    }
}

if (-not $targets -or $targets.Count -eq 0) {
    Write-Host "[ERROR] Could not locate Don't Starve Together (bin64\dontstarve_steam_x64.exe)." -ForegroundColor Red
    if ($only32) {
        Write-Host "[WARN] Found 32-bit DST at '$only32' without bin64\. Please verify game files / use 64-bit DST in Steam." -ForegroundColor Yellow
    }
    Write-Host "Tip: Pass -DstDir '<path-to-Don't Starve Together>' or download StarveJIT-*-win64-dst.zip from Releases." -ForegroundColor Yellow
    if ($only32) { $script:installTarget = $only32 }
    throw "No supported 64-bit game installation found. $($zh.NoGame)"
}

if ($LocalPackage) {
    # A double-click targets one game, as in the original BAT installer.
    $targets = @($targets[0])
}
if ($Uninstall) {
    foreach ($t in $targets) { Update-StarveJit $t '' }
    return
}

if ($LocalPackage) {
    $script:installTarget = Join-Path $targets[0] 'bin64'
    $srcDll = Join-Path $LocalPackage 'bin64\dbghelp.dll'
    if (-not [IO.File]::Exists($srcDll)) { $srcDll = Join-Path $LocalPackage 'dbghelp.dll' }
    if (-not [IO.File]::Exists($srcDll)) {
        $pkgLeaf = Split-Path $LocalPackage -Leaf
        $pkgParent = Split-Path $LocalPackage -Parent
        if ($pkgLeaf -in @('dst', 'scripts') -and $pkgParent) {
            if ($pkgLeaf -eq 'dst') {
                $srcDll = Join-Path $pkgParent 'lib\win64\dbghelp.dll'
            } elseif ((Split-Path $pkgParent -Leaf) -eq 'dst') {
                $repoRoot = Split-Path $pkgParent -Parent
                if ($repoRoot) { $srcDll = Join-Path $repoRoot 'lib\win64\dbghelp.dll' }
            }
        } elseif ([IO.File]::Exists((Join-Path $LocalPackage 'lib\win64\dbghelp.dll'))) {
            $srcDll = Join-Path $LocalPackage 'lib\win64\dbghelp.dll'
        }
    }
    Test-Package $srcDll
    Update-StarveJit $targets[0] $srcDll
    return
}

$script:installTarget = Join-Path $targets[0] 'bin64'
$tmpDir = Join-Path ([System.IO.Path]::GetTempPath()) ("starvejit_install_" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $tmpDir -Force | Out-Null

try {
    $explicitTarget = if ($DstDir) { $targets[0] } else { '' }
    $srcDll = Find-LocalWorkshopDll -Libs $libs -DstDir $explicitTarget
    if ($srcDll) {
        Write-Host "[INFO] Found local Steam Workshop StarveJIT DLL: $srcDll" -ForegroundColor Cyan
    } else {
        Write-Host "[INFO] Fetching latest StarveJIT release from GitHub ($Repo)..." -ForegroundColor Cyan
        # Release links, not api.github.com, which allows 60 anonymous calls
        # an hour for everyone behind the same address.
        $base = "https://github.com/$Repo/releases/latest/download"
        $headers = @{ "User-Agent" = "StarveJIT-Installer" }
        try { $shaText = (Invoke-WebRequest -Uri "$base/SHA256SUMS.txt" -Headers $headers -TimeoutSec 60 -UseBasicParsing).Content }
        catch {
            $script:installSourceCheck = 'missing_sha256sums'
            throw "Missing SHA256SUMS.txt in latest GitHub release. $_"
        }
        if ($shaText -is [byte[]]) { $shaText = [Text.Encoding]::UTF8.GetString($shaText) }
        $zipName = Get-ReleaseZipName $shaText
        if (-not $zipName) {
            $script:installSourceCheck = 'missing_release_asset'
            throw "Could not find *-win64-dst.zip in latest GitHub release."
        }
        $zipPath = Join-Path $tmpDir $zipName
        Invoke-WebRequest -Uri "$base/$zipName" -Headers $headers -OutFile $zipPath -TimeoutSec 60 -UseBasicParsing
        $want = Get-ExpectedSha256 -ShaText $shaText -FileName $zipName
        if (-not $want) {
            $script:installSourceCheck = 'missing_sha256_entry'
            throw "No valid SHA-256 for $zipName in SHA256SUMS.txt"
        }
        $got = (Get-FileHash -Algorithm SHA256 -LiteralPath $zipPath).Hash.ToLowerInvariant()
        if ($got -ne $want) {
            $script:installSourceCheck = 'sha256_mismatch'
            throw "SHA-256 mismatch for $zipName (expected $want, got $got)"
        }
        Write-Host "[OK] SHA-256 verified ($got)" -ForegroundColor Green

        # Extract just the known runtime payloads to fixed local destinations.
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        if ((Get-Item -LiteralPath $zipPath).Length -gt 32MB) { throw "Oversized release archive." }
        $archive = [IO.Compression.ZipFile]::OpenRead($zipPath)
        try {
            $prefix = [IO.Path]::GetFileNameWithoutExtension($zipName)
            $srcDll = Join-Path $tmpDir 'dbghelp.dll'
            [void][IO.Directory]::CreateDirectory((Join-Path $tmpDir 'StarveJIT'))
            $total = 0L
            foreach ($rel in @('dbghelp.dll') + @($reportFiles | ForEach-Object { "StarveJIT/$_" })) {
                $members = @($archive.Entries | Where-Object { $_.FullName -ceq "$prefix/$rel" })
                if ($members.Count -ne 1 -or $members[0].Length -le 0 -or $members[0].Length -gt 32MB) {
                    throw "Missing, duplicate or invalid release entry: $rel"
                }
                $total += $members[0].Length
                if ($total -gt 64MB) { throw "Oversized release payload." }
                [IO.Compression.ZipFileExtensions]::ExtractToFile($members[0], (Join-Path $tmpDir $rel))
            }
        } finally { $archive.Dispose() }
    }

    Test-Package $srcDll
    foreach ($t in $targets) { Update-StarveJit $t $srcDll }

    Write-Host ""
    Write-Host "StarveJIT installation complete! Launch Don't Starve Together via Steam normally." -ForegroundColor Green
} finally {
    Remove-Item -Recurse -Force -LiteralPath $tmpDir -ErrorAction SilentlyContinue
}
} catch {
    if (-not $script:installLogWritten) {
        Write-InstallLog -Result 'failed' -Reason $_.Exception.Message
    }
    throw
}
