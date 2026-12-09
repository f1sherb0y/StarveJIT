# StarveJIT Windows x64 One-Line Installer / Uninstaller
# Usage:
#   Install:   irm https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.ps1 | iex
#   Uninstall: & ([scriptblock]::Create((irm https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.ps1))) -Uninstall
param(
    [switch]$Uninstall,
    [string]$DstDir = ""
)

$ErrorActionPreference = "Stop"
$Repo = "f1sherb0y/StarveJIT"

function Get-SteamLibraries {
    $roots = @()
    foreach ($k in "HKCU:\Software\Valve\Steam", "HKLM:\SOFTWARE\WOW6432Node\Valve\Steam", "HKLM:\SOFTWARE\Valve\Steam") {
        try {
            $p = Get-ItemProperty -Path $k -ErrorAction Stop
            if ($p.SteamPath)   { $roots += ($p.SteamPath -replace '/', '\') }
            if ($p.InstallPath) { $roots += ($p.InstallPath -replace '/', '\') }
        } catch {}
    }
    $libs = New-Object System.Collections.Generic.List[string]
    foreach ($r in $roots) {
        if ($r -and (Test-Path $r)) {
            $libs.Add($r)
            $vdf = Join-Path $r "steamapps\libraryfolders.vdf"
            if (Test-Path $vdf) {
                $txt = Get-Content -Raw $vdf -ErrorAction SilentlyContinue
                foreach ($m in [regex]::Matches($txt, '"path"\s+"([^"]+)"')) {
                    $p2 = $m.Groups[1].Value -replace '\\\\', '\'
                    if (Test-Path $p2) { $libs.Add($p2) }
                }
            }
        }
    }
    foreach ($fallback in "C:\Program Files (x86)\Steam", "C:\Program Files\Steam", "D:\SteamLibrary", "E:\SteamLibrary", "D:\Steam") {
        if (Test-Path $fallback) { $libs.Add($fallback) }
    }
    return ($libs | Select-Object -Unique)
}

function Find-DstTargets([string[]]$Libs, [string]$Explicit) {
    if ($Explicit) { return @($Explicit) }
    $targets = @()
    foreach ($l in $Libs) {
        $c1 = Join-Path $l "steamapps\common\Don't Starve Together"
        if (Test-Path (Join-Path $c1 "bin64\dontstarve_steam_x64.exe")) { $targets += $c1 }
        $c2 = Join-Path $l "steamapps\common\Don't Starve Together Dedicated Server"
        if (Test-Path (Join-Path $c2 "bin64\dontstarve_dedicated_server_nullrenderer_x64.exe")) { $targets += $c2 }
    }
    return ($targets | Select-Object -Unique)
}

function Find-LocalWorkshopDll([string[]]$Libs) {
    foreach ($l in $Libs) {
        $ugc = Join-Path $l "steamapps\workshop\content\322330"
        if (Test-Path $ugc) {
            $hits = Get-ChildItem -Path $ugc -Directory -ErrorAction SilentlyContinue | ForEach-Object {
                $dll = Join-Path $_.FullName "bin64\dbghelp.dll"
                $mi  = Join-Path $_.FullName "modinfo.lua"
                if ((Test-Path $dll) -and (Test-Path $mi) -and (Select-String -Path $mi -Pattern 'name\s*=\s*"StarveJIT"' -Quiet)) {
                    Get-Item $dll
                }
            } | Sort-Object LastWriteTime -Descending
            if ($hits) { return $hits[0].FullName }
        }
    }
    return $null
}

$libs = Get-SteamLibraries
$targets = Find-DstTargets -Libs $libs -Explicit $DstDir
if (-not $targets -or $targets.Count -eq 0) {
    Write-Host "[ERROR] Could not locate Don't Starve Together (bin64). Pass -DstDir <path>." -ForegroundColor Red
    exit 1
}

if ($Uninstall) {
    foreach ($t in $targets) {
        $dstDll = Join-Path $t "bin64\dbghelp.dll"
        if (Test-Path $dstDll) {
            Remove-Item -Force $dstDll
            Write-Host "[OK] Removed $dstDll" -ForegroundColor Green
        }
        $bak = "$dstDll.bak"
        if (Test-Path $bak) {
            Move-Item -Force $bak $dstDll
            Write-Host "[INFO] Restored $bak"
        }
    }
    Write-Host "StarveJIT uninstalled cleanly." -ForegroundColor Green
    exit 0
}

$tmpDir = Join-Path ([System.IO.Path]::GetTempPath()) ("starvejit_install_" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $tmpDir -Force | Out-Null

try {
    $srcDll = Find-LocalWorkshopDll -Libs $libs
    if ($srcDll) {
        Write-Host "[INFO] Found local Steam Workshop StarveJIT DLL: $srcDll" -ForegroundColor Cyan
    } else {
        Write-Host "[INFO] Fetching latest StarveJIT release from GitHub ($Repo)..." -ForegroundColor Cyan
        $rel = Invoke-RestMethod -Uri "https://api.github.com/repos/$Repo/releases/latest" -Headers @{ "User-Agent" = "StarveJIT-Installer" }
        $asset = $rel.assets | Where-Object { $_.name -like "*-win64-dst.zip" } | Select-Object -First 1
        if (-not $asset) { throw "Could not find *-win64-dst.zip in latest GitHub release." }
        $zipPath = Join-Path $tmpDir $asset.name
        Invoke-WebRequest -Uri $asset.browser_download_url -OutFile $zipPath

        $shaAsset = $rel.assets | Where-Object { $_.name -eq "SHA256SUMS.txt" } | Select-Object -First 1
        if ($shaAsset) {
            $shaText = (Invoke-WebRequest -Uri $shaAsset.browser_download_url).Content
            $expected = ($shaText -split "`n" | Where-Object { $_ -match [regex]::Escape($asset.name) } | Select-Object -First 1)
            if ($expected -and $expected -match '^([0-9a-fA-F]{64})\s+') {
                $want = $matches[1].ToLower()
                $got  = (Get-FileHash -Algorithm SHA256 -Path $zipPath).Hash.ToLower()
                if ($got -ne $want) { throw "SHA-256 mismatch for $($asset.name) (expected $want, got $got)" }
                Write-Host "[OK] SHA-256 verified ($got)" -ForegroundColor Green
            }
        }

        Expand-Archive -Path $zipPath -DestinationPath $tmpDir -Force
        $found = Get-ChildItem -Path $tmpDir -Recurse -Filter "dbghelp.dll" | Select-Object -First 1
        if (-not $found) { throw "dbghelp.dll not found inside archive." }
        $srcDll = $found.FullName
    }

    foreach ($t in $targets) {
        $bin64 = Join-Path $t "bin64"
        $dstDll = Join-Path $bin64 "dbghelp.dll"
        if ((Test-Path $dstDll) -and (-not (Select-String -Path $dstDll -Pattern "StarveJIT" -Quiet -ErrorAction SilentlyContinue))) {
            if (-not (Test-Path "$dstDll.bak")) {
                Copy-Item -Force $dstDll "$dstDll.bak"
                Write-Host "[INFO] Backed up existing dbghelp.dll -> dbghelp.dll.bak"
            }
        }
        Copy-Item -Force $srcDll $dstDll
        Write-Host "[OK] Installed StarveJIT -> $dstDll" -ForegroundColor Green
    }

    Write-Host ""
    Write-Host "StarveJIT installation complete! Launch Don't Starve Together via Steam normally." -ForegroundColor Green
} finally {
    Remove-Item -Recurse -Force $tmpDir -ErrorAction SilentlyContinue
}
