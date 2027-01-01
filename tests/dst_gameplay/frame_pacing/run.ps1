# Windows PowerShell 5.1. Use a native desktop session with no other DST client.
param(
    [Parameter(Mandatory=$true)][string]$GameDir,
    [Parameter(Mandatory=$true)][string]$OutputFile,
    [string]$Dll = "$PSScriptRoot\..\..\..\lib\win64\dbghelp.dll"
)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\..\win64_gui\steam_launch_guard.ps1"
$game = (Get-Item -LiteralPath $GameDir).FullName
$dllFile = (Get-Item -LiteralPath $Dll).FullName
$out = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputFile)
if (Test-Path -LiteralPath $out) { throw "Output already exists: $out" }
if (![IO.Directory]::Exists([IO.Path]::GetDirectoryName($out))) { throw "Missing output directory for $out" }
if (Get-Process dontstarve_steam_x64 -ErrorAction SilentlyContinue) { throw 'Close the running DST client first.' }

$profiles = "$PSScriptRoot\..\..\..\dst\builds"
$build = (Get-Content -Raw -LiteralPath "$game\version.txt").Trim()
$active = Get-Content -Raw -LiteralPath "$profiles\active_build.json" | ConvertFrom-Json
if ($build -notin (@($active.active_build) + $active.compatibility_builds)) { throw "Unsupported DST build $build" }
$meta = Get-Content -Raw -LiteralPath "$profiles\$build\build.json" | ConvertFrom-Json
$client = $meta.roles.windows_client
$exe = $client.binary_name
if ((Get-FileHash -LiteralPath "$game\bin64\$exe").Hash -ne $client.sha256 -or
    (Get-FileHash -LiteralPath "$game\data\databundles\scripts.zip").Hash -notin $meta.scripts_bundles.scripts_zip_sha256) {
    throw "Client or scripts do not match build $build"
}

$work = Join-Path ([IO.Path]::GetTempPath()) ("SJFrames-" + [guid]::NewGuid().ToString('N'))
$bin = "$work\bin64"
$storage = "$work\storage"
$previousReports = $env:STARVEJIT_REPORTS
$previousLog = $env:STARVEJIT_DST_LOG
$proc = $null
New-Item -ItemType Directory -Path $work | Out-Null
try {
    # Reuse only static assets. A full copy writes several GiB immediately
    # before sampling. Keep binaries, unsafedata and all other files private.
    $assets = 'anim','bigportraits','databundles','fx','haptics','images','levels','minimap','movies','sound'
    $copyArgs = '/E','/XJ','/R:1','/W:1','/A-:R','/NFL','/NDL','/NJH','/NJS','/NP'
    & robocopy.exe "$game\bin64" $bin @copyArgs /XF dbghelp.dll
    if ($LASTEXITCODE -gt 7) { throw "Failed to stage bin64 ($LASTEXITCODE)" }
    Initialize-SjWin64GuiLaunch -ClientBinDir $bin
    & robocopy.exe "$game\data" "$work\data" @copyArgs /XD unsafedata $assets
    if ($LASTEXITCODE -gt 7) { throw "Failed to stage data ($LASTEXITCODE)" }
    foreach ($part in $assets) {
        $source = "$game\data\$part"
        if (Test-Path -LiteralPath $source -PathType Container) {
            New-Item -ItemType Junction -Path "$work\data\$part" -Value $source | Out-Null
        }
    }
    Copy-Item -LiteralPath "$game\version.txt" -Destination $work
    Copy-Item -LiteralPath $dllFile -Destination "$bin\dbghelp.dll"
    $mod = "$work\mods\sj_frame_pacing"
    New-Item -ItemType Directory -Path $mod,"$work\data\unsafedata","$storage\Review" | Out-Null
    if (Test-Path -LiteralPath "$game\data\unsafedata\fileforpackaging") {
        Copy-Item -LiteralPath "$game\data\unsafedata\fileforpackaging" -Destination "$work\data\unsafedata\fileforpackaging" -Force
    }
    Copy-Item -LiteralPath "$PSScriptRoot\scene.lua" -Destination "$mod\modmain.lua"
    @('name="StarveJIT frame test"','description="Private offline frame timing test"','author="StarveJIT"',
      'version="1"','api_version=10','dst_compatible=true','client_only_mod=true',
      'all_clients_require_mod=false') | Set-Content -Encoding ASCII -LiteralPath "$mod\modinfo.lua"
    @('ForceEnableMod("sj_frame_pacing")','DisableLocalModWarning()') | Set-Content -Encoding ASCII -LiteralPath "$work\mods\modsettings.lua"
    @('[graphics]','windowed=true','use_small_textures=false','screenshake=false','screenmode=1',
      '[account]','netbook_mode=false','[network]','enable_snapshots=false') |
        Set-Content -Encoding ASCII -LiteralPath "$storage\Review\client.ini"
    $env:STARVEJIT_REPORTS = '0'
    $env:STARVEJIT_DST_LOG = "$work\engine.log"
    $options = @('-offline','-bind_ip','127.0.0.1','-persistent_storage_root',('"' + $storage + '"'),
                 '-conf_dir','Review','-skip_update_server_mods','-windowed','-width','1280','-height','720')
    # A redirected stdout file makes LuaPrint wait for disk writes on the
    # game thread. Read DST's own log once the client exits.
    $proc = Start-Process -FilePath "$bin\$exe" -WorkingDirectory $bin -ArgumentList $options -PassThru
    $finished = Wait-SjWin64GuiClient -Process $proc -TimeoutSeconds 300
    $log = @(Get-ChildItem -LiteralPath $storage -Recurse -Filter client_log.txt -File)
    if ($log.Count -ne 1) { throw 'Expected exactly one private client log' }
    $chunks = New-Object Text.StringBuilder
    $length = $null
    $shutdown = $false
    $loadError = $null
    foreach ($line in [IO.File]::ReadLines($log[0].FullName)) {
        if ($line -match 'Error loading modinfo\.lua\. These fields are required: .+') { $loadError = $Matches[0] }
        if ($line -match '\[SJ_FRAME_ERROR\] (.*)') { throw $Matches[1] }
        if ($line -match '\[SJ_FRAME_DATA\]([^\t]+)') { [void]$chunks.Append($Matches[1]) }
        if ($line -match '\[SJ_FRAME_END\](\d+)') { $length = [int]$Matches[1] }
        if ($length -and $line -match 'Shutting down') { $shutdown = $true }
    }
    if (!$length -and $loadError) { throw $loadError }
    if (!$finished) { throw 'Frame test timed out' }
    if (!$length -or $length -ne $chunks.Length) { throw 'Missing or truncated frame data' }
    if (!$shutdown) { throw 'The client did not report shutdown after collecting frames' }
    $json = $chunks.ToString()
    $run = ConvertFrom-Json -InputObject $json
    if ($run.build -ne $build -or $run.windows.Count -ne 24 -or !$run.log_ns.Count) {
        throw 'Incomplete frame test'
    }
    foreach ($window in $run.windows) {
        if (!$window.intervals_ns.Count -or $window.intervals_ns.Count -ne $window.cpu_ns.Count) {
            throw 'Incomplete wall or thread timing data'
        }
    }
    $stream = [IO.File]::Open($out, 'CreateNew', 'Write')
    try {
        $bytes = [Text.Encoding]::UTF8.GetBytes($json)
        $stream.Write($bytes, 0, $bytes.Length)
    } finally { $stream.Dispose() }
    Write-Output ("Maximum setup log time {0:F3} ms" -f (($run.log_ns | Measure-Object -Maximum).Maximum / 1e6))
    $run.windows | Group-Object mode,tween | ForEach-Object {
        $ns = @($_.Group.intervals_ns | Sort-Object)
        $mean = ($ns | Measure-Object -Average).Average
        [pscustomobject]@{
            Setting = $_.Name
            Frames = $ns.Count
            FPS = [math]::Round(1e9 / $mean, 2)
            MeanMs = [math]::Round($mean / 1e6, 4)
            P95ms = $ns[[math]::Ceiling(0.95 * $ns.Count) - 1] / 1e6
            P99ms = $ns[[math]::Ceiling(0.99 * $ns.Count) - 1] / 1e6
            MaxMs = $ns[-1] / 1e6
            Overruns = @($ns | Where-Object { $_ -ge 30e6 }).Count
        }
    }
} finally {
    $env:STARVEJIT_REPORTS = $previousReports
    $env:STARVEJIT_DST_LOG = $previousLog
    if ($proc -and !$proc.HasExited) {
        if ($proc.MainModule.FileName -ne "$bin\$exe") { throw 'Test client path changed' }
        $proc.Kill()
        if (!$proc.WaitForExit(5000)) { throw "Client still active in $work" }
    }
    # Unlink each junction non-recursively before removing the private copy.
    # Recursive deletion alone can fail on junctions in Windows PowerShell 5.1.
    if ([IO.Directory]::Exists("$work\data")) {
        Get-ChildItem -LiteralPath "$work\data" -Force -Attributes ReparsePoint |
            ForEach-Object { [IO.Directory]::Delete($_.FullName) }
    }
    [IO.Directory]::Delete($work, $true)
}
