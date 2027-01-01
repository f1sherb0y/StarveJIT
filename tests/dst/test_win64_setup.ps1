# Run in Windows PowerShell 5.1 with -Package pointing at the extracted
# win64-dst release folder. All targets are disposable, no Steam required.
param([Parameter(Mandatory=$true)][string]$Package)
$ErrorActionPreference = 'Stop'
$env:STARVEJIT_REPORTS = '0'
$source = (Get-Item -LiteralPath $Package).FullName
$root = Join-Path ([IO.Path]::GetTempPath()) ("SJ test " + [guid]::NewGuid().ToString('N'))
$game = Join-Path $root "库 [A]!\Program Files (x86)\Steam\steamapps\common\Don't Starve Together"
$bin = Join-Path $game 'bin64'
$dll = Join-Path $bin 'dbghelp.dll'
$reporter = Join-Path $bin 'StarveJIT\StarveJITReporter.exe'
$expected = (Get-FileHash -LiteralPath "$source\dbghelp.dll").Hash
$testTemp = Join-Path $root 'temp'
$installLog = Join-Path $testTemp 'starvejit_install.log'

function Invoke-Setup([string]$Action, [string]$Target, [bool]$ShouldPass = $true, [string]$PkgDir = $script:packageCopy) {
    $cmd = Join-Path $PkgDir ($Action + '_windows.bat')
    $start = New-Object Diagnostics.ProcessStartInfo
    $start.FileName = $env:ComSpec
    if ($Target) {
        $start.Arguments = '/d /v:off /s /c ""' + $cmd + '" "' + $Target + '" <nul >"' + $root + '\setup.log" 2>&1"'
    } else {
        $start.Arguments = '/d /v:off /s /c ""' + $cmd + '" <nul >"' + $root + '\setup.log" 2>&1"'
    }
    $start.UseShellExecute = $false
    $start.EnvironmentVariables['TEMP'] = $testTemp
    $start.EnvironmentVariables['TMP'] = $testTemp
    $proc = [Diagnostics.Process]::Start($start)
    if (-not $proc.WaitForExit(30000)) { throw "Setup timed out ($Action)" }
    if (($proc.ExitCode -eq 0) -ne $ShouldPass) {
        Get-Content -LiteralPath "$root\setup.log" -Encoding UTF8
        throw "Unexpected $Action exit code $($proc.ExitCode)"
    }
    if ([IO.File]::Exists("$game\bin\dbghelp.dll")) { throw 'Modified 32-bit client' }
}

function Get-SetupSnapshot {
    # Include backups, staged engines, user files and any leaked transaction directories.
    Get-ChildItem -LiteralPath $game -Force -Recurse | Sort-Object FullName | ForEach-Object {
        $hash = if ($_.PSIsContainer) { 'directory' } else { (Get-FileHash -LiteralPath $_.FullName).Hash }
        "$($_.FullName) $hash"
    }
}

function Assert-SetupUnchanged([string]$Action, [string]$PkgDir, [string]$LockedPath = '') {
    $before = @(Get-SetupSnapshot)
    $lock = $null
    try {
        if ($LockedPath) { $lock = [IO.File]::Open($LockedPath, 'Open', 'Read', 'Read') }
        Invoke-Setup $Action $game $false $PkgDir
    } finally {
        if ($lock) { $lock.Dispose() }
    }
    $diff = Compare-Object $before @(Get-SetupSnapshot)
    if ($diff) { throw "Failed $Action changed files ($mode, $LockedPath): $($diff.InputObject)" }
}

function Get-LastInstallLogLine {
    if (-not [IO.File]::Exists($installLog)) { throw "Missing install log: $installLog" }
    $lines = @([IO.File]::ReadAllLines($installLog, [Text.Encoding]::UTF8) | Where-Object { $_.Trim().Length -gt 0 })
    if (-not $lines -or $lines.Count -eq 0) { throw "Empty install log: $installLog" }
    return $lines[$lines.Count - 1]
}

try {
    [void][IO.Directory]::CreateDirectory($bin)
    [void][IO.Directory]::CreateDirectory("$game\bin")
    [void][IO.Directory]::CreateDirectory($testTemp)
    [IO.File]::WriteAllText("$game\bin\dontstarve_steam.exe", '')
    $script:packageCopy = Join-Path $root '解压 ! [package]'
    Copy-Item -LiteralPath $source -Destination $script:packageCopy -Recurse
    Invoke-Setup install $game $false
    if ([IO.File]::Exists($dll)) { throw 'Installed into 32-bit-only game' }
    [IO.File]::WriteAllText("$bin\dontstarve_steam_x64.exe", '')

    # Unit-test install.ps1 helper functions via AST (SHA256SUMS exact token,
    # multi-library buildid ranking, MinGW libssp-0/libgomp-1 rejection).
    $psScript = Join-Path $source 'install.ps1'
    if ([IO.File]::Exists($psScript)) {
        $tokens = $null; $errors = $null
        $ast = [System.Management.Automation.Language.Parser]::ParseFile($psScript, [ref]$tokens, [ref]$errors)
        if ($errors -and $errors.Count -gt 0) { throw "Parse errors in install.ps1: $($errors[0].Message)" }
        $helperNames = @('Normalize-DstDir', 'Read-ManifestInfo', 'Find-DstTargets',
                         'Test-ScanDrive', 'Test-SteamLocation', 'Get-SteamLibraries', 'Test-Package',
                         'Find-LocalWorkshopDll', 'Get-ExpectedSha256', 'Get-ReleaseZipName', 'Test-StarveJitProxy', 'Test-StarveJitReporterFile', 'Get-InstallSourceKind')
        $funcDefs = $ast.FindAll({ param($n) $n -is [System.Management.Automation.Language.FunctionDefinitionAst] -and ($helperNames -contains $n.Name) }, $false)
        if ($funcDefs.Count -ne $helperNames.Count) { throw 'Missing installer helper' }
        foreach ($fn in $funcDefs) { Invoke-Expression $fn.Extent.Text }

        # Med #6: SHA256SUMS exact filename token matching (and reject prefix/suffix spoofs)
        $h1 = 'a' * 64
        $h2 = 'b' * 64
        $shaSample = "$h1  other-StarveJIT-v1.1.3-win64-dst.zip`r`n" +
                     "$h1  StarveJIT-v1.1.3-win64-dst.zip.sig`r`n" +
                     "$h1  ./StarveJIT-v1.1.3-win64-dst.zip`r`n" +
                     "$h2 *StarveJIT-v1.1.3-win64-dst.zip`r`n"
        if ((Get-ExpectedSha256 $shaSample 'StarveJIT-v1.1.3-win64-dst.zip') -ne $h2) {
            throw 'Get-ExpectedSha256 failed exact binary-mode match'
        }
        $shaSpoofOnly = "$h1  other-StarveJIT-v1.1.3-win64-dst.zip`n$h1  StarveJIT-v1.1.3-win64-dst.zip.sig`n"
        if ($null -ne (Get-ExpectedSha256 $shaSpoofOnly 'StarveJIT-v1.1.3-win64-dst.zip')) {
            throw 'Get-ExpectedSha256 matched substring spoof!'
        }
        if ((Get-ReleaseZipName $shaSample) -ne 'StarveJIT-v1.1.3-win64-dst.zip' -or
            $null -ne (Get-ReleaseZipName $shaSpoofOnly)) { throw 'Get-ReleaseZipName picked the wrong file' }

        # "irm ... | iex" runs the script from a string. GetString keeps a BOM,
        # as irm does, and PowerShell 5.1 then fails to parse param().
        $asDownloaded = [Text.Encoding]::UTF8.GetString([IO.File]::ReadAllBytes($psScript))
        try { [void][scriptblock]::Create($asDownloaded) }
        catch { throw "install.ps1 cannot run through irm | iex: $_" }
        'PASS install.ps1 parses as a downloaded string (irm | iex)'

        $psText = [IO.File]::ReadAllText($psScript, [Text.Encoding]::UTF8)
        if ($psText -notmatch 'Missing SHA256SUMS\.txt') {
            throw 'install.ps1 must fail closed when SHA256SUMS.txt is missing'
        }

        # Med #4 / #51: Multi-library highest appmanifest_322330 buildid preference
        $libOld = Join-Path $root 'LibOld'
        $libNew = Join-Path $root "Don't Starve Together Library [B]"
        $gOld = Join-Path $libOld "steamapps\common\Don't Starve Together"
        $gNew = Join-Path $libNew "steamapps\common\Don't Starve Together"
        [void][IO.Directory]::CreateDirectory((Join-Path $gOld 'bin64'))
        [void][IO.Directory]::CreateDirectory((Join-Path $gNew 'bin64'))
        [IO.File]::WriteAllText((Join-Path $gOld 'bin64\dontstarve_steam_x64.exe'), 'MZ')
        [IO.File]::WriteAllText((Join-Path $gNew 'bin64\dontstarve_steam_x64.exe'), 'MZ')
        [IO.File]::WriteAllText((Join-Path $libOld 'steamapps\appmanifest_322330.acf'), "`"AppState`"`n{`n`t`"installdir`"`t`"Don't Starve Together`"`n`t`"buildid`"`t`"16244386`"`n}`n")
        [IO.File]::WriteAllText((Join-Path $libNew 'steamapps\appmanifest_322330.acf'), "`"AppState`"`n{`n`t`"installdir`"`t`"Don't Starve Together`"`n`t`"buildid`"`t`"27075228`"`n}`n")
        $o32 = $null
        $ranked = @(Find-DstTargets -Libs @($libOld, $libNew) -Explicit '' -Only32Out ([ref]$o32))
        $idxOld = [Array]::IndexOf($ranked, $gOld)
        $idxNew = [Array]::IndexOf($ranked, $gNew)
        if ($idxNew -lt 0 -or $idxOld -lt 0 -or $idxNew -gt $idxOld) {
            throw "Find-DstTargets failed to rank higher buildid first: $($ranked -join ', ')"
        }
        $explicit = @(Find-DstTargets -Libs @($libNew) -Explicit "$gOld\bin64\" -Only32Out ([ref]$o32))
        if ($explicit.Count -ne 1 -or $explicit[0] -ne $gOld) { throw 'Explicit target lost to buildid ranking' }

        # A user can move DST to a different library from its Workshop downloads.
        $wsBin = Join-Path $libNew 'steamapps\workshop\content\322330\3853257361\bin64'
        [void][IO.Directory]::CreateDirectory($wsBin)
        Copy-Item -LiteralPath "$source\dbghelp.dll" -Destination $wsBin
        $vdf = Join-Path $libOld 'steamapps\libraryfolders.vdf'
        foreach ($key in 'path', '1') {
            $entry = '"{0}"   "{1}"' -f $key, $libNew.Replace('\', '\\')
            [IO.File]::WriteAllText($vdf, $entry)
            $found = Find-LocalWorkshopDll -Libs @() -DstDir $explicit[0]
            if ($found -ne "$wsBin\dbghelp.dll") { throw "Missed Workshop library for explicit -DstDir ($key)" }
        }

        # Partial StarveJIT\ reporter file ownership unit checks
        $realRepSrc = Join-Path $source 'StarveJIT\StarveJITReporter.exe'
        $realDsnSrc = Join-Path $source 'StarveJIT\dsn.txt'
        if ([IO.File]::Exists($realRepSrc)) {
            if (-not (Test-StarveJitReporterFile $realRepSrc)) { throw 'Test-StarveJitReporterFile rejected real StarveJITReporter.exe' }
            if (-not (Test-StarveJitReporterFile $realDsnSrc)) { throw 'Test-StarveJitReporterFile rejected real dsn.txt' }
        }
        $fakeDir = Join-Path $root 'fake_rep_unit'
        [void][IO.Directory]::CreateDirectory($fakeDir)
        $fakeExe = Join-Path $fakeDir 'StarveJITReporter.exe'
        $fakeDsn = Join-Path $fakeDir 'dsn.txt'
        [IO.File]::WriteAllText($fakeExe, 'MZ unrelated third-party executable')
        [IO.File]::WriteAllText($fakeDsn, 'not-a-valid-sentry-dsn')
        if (Test-StarveJitReporterFile $fakeExe) { throw 'Test-StarveJitReporterFile accepted unrelated EXE' }
        if (Test-StarveJitReporterFile $fakeDsn) { throw 'Test-StarveJitReporterFile accepted unrelated dsn.txt' }

        # Only exact path components identify Workshop installs.
        if ((Get-InstallSourceKind 'D:\SteamLibrary\steamapps\workshop\content\322330\3853257361\bin64\dbghelp.dll') -ne 'workshop') {
            throw 'Get-InstallSourceKind failed to detect 3853257361 workshop path'
        }
        if ((Get-InstallSourceKind 'C:\Downloads\StarveJIT-v1.3.2-win64-dst\dbghelp.dll') -ne 'standalone') {
            throw 'Get-InstallSourceKind failed to detect standalone path'
        }
        foreach ($leaf in '38532573610', 'copy-3853257361', 'workshop-3853257361-backup') {
            if ((Get-InstallSourceKind "C:\$leaf\dbghelp.dll") -ne 'standalone') { throw "Misclassified $leaf" }
        }
        foreach ($kind in [IO.DriveType]::Fixed, [IO.DriveType]::Removable) {
            foreach ($ready in $true, $false) {
                $drive = [pscustomobject]@{ DriveType = $kind; IsReady = $ready }
                if ((Test-ScanDrive $drive) -ne $ready) { throw "Wrong scan decision for $kind, ready=$ready" }
            }
        }
        $network = [pscustomobject]@{ DriveType = [IO.DriveType]::Network }
        $script:probedNetwork = $false
        $network | Add-Member -MemberType ScriptProperty -Name IsReady -Value { $script:probedNetwork = $true; $true }
        if ((Test-ScanDrive $network) -or $script:probedNetwork) { throw 'Fallback scan probed a network drive' }
        'PASS install.ps1 AST unit tests (SHA256SUMS exact token, fail-closed, multi-library buildid ranking, reporter file ownership, updater source & dead-drive safety)'
    }

    foreach ($mode in 'PowerShell', 'batch') {
        if ($mode -eq 'batch') { Remove-Item -LiteralPath "$($script:packageCopy)\install.ps1" }
        [IO.File]::WriteAllText($dll, 'other DLL')
        [IO.File]::WriteAllText("$dll.bak", 'old backup')
        Invoke-Setup install $game $false
        if ((Get-LastInstallLogLine) -notmatch 'conflict_existing_bak') {
            throw "Expected conflict_existing_bak in install log for $mode"
        }
        Invoke-Setup uninstall $game
        if ([IO.File]::ReadAllText($dll) -ne 'other DLL' -or
            [IO.File]::ReadAllText("$dll.bak") -ne 'old backup') { throw 'Overwrote existing DLL or backup' }
        [IO.File]::Delete("$dll.bak")

        # Med #4: Locked-file rollback MUST work for BOTH PowerShell AND batch modes!
        $lock = [IO.File]::Open($dll, 'Open', 'Read', 'Read')
        try { Invoke-Setup install $game $false } finally { $lock.Dispose() }
        if ([IO.File]::Exists($reporter) -or [IO.Directory]::Exists((Join-Path $bin 'StarveJIT')) -or
            [IO.File]::Exists("$dll.bak") -or [IO.File]::ReadAllText($dll) -ne 'other DLL') {
            throw "Failed to roll back a locked install ($mode)"
        }
        $rbLine = Get-LastInstallLogLine
        if ($rbLine -notmatch 'result=rolled_back') {
            throw "Expected result=rolled_back in install log ($mode), got: $rbLine"
        }

        # Retry after closing lock must succeed (not wedged in :conflict)
        Invoke-Setup install $game
        $okLine = Get-LastInstallLogLine
        if ($okLine -notmatch 'result=ok' -or $okLine -notmatch 'source_check=ok') {
            throw "Expected result=ok & source_check=ok in install log ($mode), got: $okLine"
        }
        # Trailing backslash on bin64\ and updater.state / runtime pruning / uninstall cleanup
        $sjDir = Join-Path $bin 'StarveJIT'
        $uState = Join-Path $sjDir 'updater.state'
        if (-not [IO.File]::Exists($uState) -or ([IO.File]::ReadAllText($uState, [Text.Encoding]::UTF8) -notmatch '(?m)^install_source=standalone\r?$')) {
            throw "Expected install_source=standalone in updater.state ($mode)"
        }
        # Seed primary_revoked=1 + stale updater runtime dirs, then install from a Workshop-named package path
        [IO.File]::WriteAllText($uState, "primary_revoked=1`nprimary_revoked=0`ninstall_source=standalone`nstrikes_client=2`n", (New-Object Text.UTF8Encoding($false)))
        foreach ($staleSub in 'engines\1.2.0', 'previous\1.1.9', '.staging\tmp', '.trash\old') {
            $stalePath = Join-Path $sjDir $staleSub
            [void][IO.Directory]::CreateDirectory($stalePath)
            [IO.File]::WriteAllText((Join-Path $stalePath 'stale.bin'), 'old')
        }
        $wsPkg = Join-Path $root ("workshop_" + $mode + "\3853257361")
        [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($wsPkg))
        Copy-Item -LiteralPath $script:packageCopy -Destination $wsPkg -Recurse
        $badge = Join-Path $game 'data\unsafedata\starvejit_updater_status.txt'
        [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($badge))
        [IO.File]::WriteAllText($badge, 'ready_version=2.0.0')
        $keep = Join-Path $sjDir 'my notes.txt'
        [IO.File]::WriteAllText($keep, 'unrelated')
        foreach ($name in 'updates.disabled', 'updater.state.lock', '.update.lock', 'updater_status.txt') {
            [IO.File]::WriteAllText((Join-Path $sjDir $name), 'marker')
        }
        foreach ($action in 'install', 'uninstall') {
            # Batch journals the badge before updater_status.txt. Lock the latter to force a restore.
            foreach ($locked in $uState, $reporter, $badge, "$sjDir\updater_status.txt", "$sjDir\updater.state.lock", "$sjDir\.update.lock") {
                Assert-SetupUnchanged $action $wsPkg $locked
            }
        }
        # A regular file in a directory slot is not a managed updater tree.
        $staging = Join-Path $sjDir '.staging'
        [IO.Directory]::Move($staging, "$staging.saved")
        [IO.File]::WriteAllText($staging, 'unrelated')
        Assert-SetupUnchanged install $wsPkg
        Assert-SetupUnchanged uninstall $wsPkg
        [IO.File]::Delete($staging)
        [IO.Directory]::Move("$staging.saved", $staging)
        $savedState = [IO.File]::ReadAllBytes($uState)
        foreach ($bad in "primary_revoked=1XX","primary_revoked=1`nprimary_revoked=no","primary_revoked=1`nbroken") {
            [IO.File]::WriteAllText($uState, $bad + "`n")
            Assert-SetupUnchanged install $wsPkg
        }
        [IO.File]::WriteAllBytes($uState, $savedState)
        Invoke-Setup install ($bin + '\') $true $wsPkg
        if ((Get-FileHash -LiteralPath $dll).Hash -ne $expected -or -not [IO.File]::Exists($reporter)) {
            throw "Incomplete installation ($mode)"
        }
        if ([IO.File]::Exists($badge) -or [IO.File]::Exists("$sjDir\updater_status.txt") -or
            [IO.File]::ReadAllText("$sjDir\updates.disabled") -ne 'marker' -or
            [IO.File]::ReadAllText("$dll.bak") -ne 'other DLL') {
            throw "Reinstall lost the opt-out or backup, or retained stale status ($mode)"
        }
        $uStateTxt = [IO.File]::ReadAllText($uState, [Text.Encoding]::UTF8)
        if ($uStateTxt -notmatch '(?m)^primary_revoked=1\r?$' -or $uStateTxt -notmatch '(?m)^install_source=workshop\r?$' -or $uStateTxt -match 'strikes_client') {
            throw "updater.state failed to preserve primary_revoked=1 or set install_source=workshop ($mode): $uStateTxt"
        }
        foreach ($staleRoot in 'engines', 'previous', '.staging', '.trash') {
            if ([IO.Directory]::Exists((Join-Path $sjDir $staleRoot))) {
                throw "Failed to prune stale StarveJIT\$staleRoot on install ($mode)"
            }
            $rtDir = Join-Path $sjDir ($staleRoot + '\sub')
            [void][IO.Directory]::CreateDirectory($rtDir)
            [IO.File]::WriteAllText((Join-Path $rtDir 'payload.bin'), 'active')
        }
        [IO.File]::WriteAllText($badge, 'ready_version=2.0.0')
        foreach ($uf in 'updater_status.txt', 'updates.disabled', 'updater.state.lock', '.update.lock') {
            [IO.File]::WriteAllText((Join-Path $sjDir $uf), 'marker')
        }
        Invoke-Setup uninstall ($bin + '\')
        Invoke-Setup uninstall $game
        if ([IO.File]::ReadAllText($dll) -ne 'other DLL' -or
            [IO.File]::Exists("$dll.bak") -or [IO.File]::Exists($reporter) -or
            [IO.File]::Exists($badge) -or [IO.File]::ReadAllText($keep) -ne 'unrelated' -or
            @(Get-ChildItem -LiteralPath $sjDir -Force).Count -ne 1) { throw "Incomplete removal or user file loss ($mode)" }
        [IO.File]::Delete($keep)
        [IO.Directory]::Delete($sjDir)

        # Low #9: Reject libssp-0.dll and libgomp-1.dll MinGW runtime dependencies
        $origDllBytes = [IO.File]::ReadAllBytes("$source\dbghelp.dll")
        foreach ($badRt in 'libssp-0.dll', 'libgomp-1.dll') {
            $badPkg = Join-Path $root ("bad_" + $mode + "_" + $badRt)
            Copy-Item -LiteralPath $script:packageCopy -Destination $badPkg -Recurse
            $extra = [Text.Encoding]::ASCII.GetBytes("`0" + $badRt + "`0")
            $combined = New-Object byte[] ($origDllBytes.Length + $extra.Length)
            [Array]::Copy($origDllBytes, 0, $combined, 0, $origDllBytes.Length)
            [Array]::Copy($extra, 0, $combined, $origDllBytes.Length, $extra.Length)
            [IO.File]::WriteAllBytes((Join-Path $badPkg 'dbghelp.dll'), $combined)
            Invoke-Setup install $game $false $badPkg
            if ([IO.File]::ReadAllText($dll) -ne 'other DLL') {
                throw "Accepted $badRt DLL in $mode mode!"
            }
            $rtLine = Get-LastInstallLogLine
            if ($rtLine -notmatch 'mingw_runtime') {
                throw "Expected mingw_runtime in install log ($mode/$badRt), got: $rtLine"
            }
        }

        # #51: Missing source dbghelp.dll (simulating AV quarantine) logs source_check=missing_dll
        $missPkg = Join-Path $root ("miss_" + $mode)
        Copy-Item -LiteralPath $script:packageCopy -Destination $missPkg -Recurse
        Remove-Item -LiteralPath (Join-Path $missPkg 'dbghelp.dll')
        Invoke-Setup install $game $false $missPkg
        $missLine = Get-LastInstallLogLine
        if ($missLine -notmatch 'source_check=missing_dll') {
            throw "Expected source_check=missing_dll in install log ($mode), got: $missLine"
        }

        # Partial bin64\StarveJIT\ (missing reporter.version & dbghelp.dll, plus stale .sj-setup-* / .sj-rb)
        # MUST upgrade and uninstall cleanly without falsely reporting unrelated file or 'Close DST and the reporter'.
        Invoke-Setup install $game
        Remove-Item -LiteralPath $dll -Force
        Remove-Item -LiteralPath (Join-Path $bin 'StarveJIT\reporter.version') -Force
        Remove-Item -LiteralPath (Join-Path $bin 'StarveJIT\dsn.txt') -Force
        $staleSetup = Join-Path $bin '.sj-setup-deadbeef1234'
        $staleRb = Join-Path $bin 'StarveJIT\.sj-rb'
        $recovery = Join-Path $bin '.sj-setup-aabbcc\old-updater.state'
        [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($recovery))
        [IO.File]::WriteAllText($recovery, 'must survive')
        [void][IO.Directory]::CreateDirectory($staleSetup)
        [void][IO.Directory]::CreateDirectory($staleRb)
        [IO.File]::WriteAllText((Join-Path $staleSetup 'leftover.tmp'), 'stale')
        [IO.File]::WriteAllText((Join-Path $staleRb 'leftover.tmp'), 'stale')
        Invoke-Setup install $game $true
        if ((Get-FileHash -LiteralPath $dll).Hash -ne $expected -or
            -not [IO.File]::Exists((Join-Path $bin 'StarveJIT\reporter.version')) -or
            [IO.Directory]::Exists($staleSetup) -or [IO.Directory]::Exists($staleRb) -or
            [IO.File]::ReadAllText($recovery) -ne 'must survive') {
            throw "Failed to recover partial StarveJIT\ or clean stale .sj-setup-* ($mode)"
        }
        # Partial uninstall when dbghelp.dll and reporter.version were deleted manually
        Remove-Item -LiteralPath $dll -Force
        Remove-Item -LiteralPath (Join-Path $bin 'StarveJIT\reporter.version') -Force
        Invoke-Setup uninstall $game $true
        if ([IO.File]::Exists($reporter) -or [IO.Directory]::Exists((Join-Path $bin 'StarveJIT'))) {
            throw "Failed to uninstall partial StarveJIT\ without reporter.version ($mode)"
        }
        # Restore pre-existing 'other DLL' baseline and verify genuinely unrelated StarveJIT\StarveJITReporter.exe is preserved
        if ([IO.File]::Exists("$dll.bak")) { Move-Item -LiteralPath "$dll.bak" -Destination $dll -Force }
        else { [IO.File]::WriteAllText($dll, 'other DLL') }
        [void][IO.Directory]::CreateDirectory((Join-Path $bin 'StarveJIT'))
        [IO.File]::WriteAllText($reporter, 'MZ unrelated third-party helper binary')
        Invoke-Setup install $game $false
        $unrelLine = Get-LastInstallLogLine
        if ($unrelLine -notmatch 'unrelated_reporter_file') {
            throw "Expected unrelated_reporter_file in install log ($mode), got: $unrelLine"
        }
        if ($mode -eq 'PowerShell') {
            $setupOut = [IO.File]::ReadAllText("$root\setup.log", [Text.Encoding]::UTF8)
            if ($setupOut -match 'Close DST and the reporter') {
                throw "PowerShell mode falsely emitted 'Close DST and the reporter' on unrelated_reporter_file: $setupOut"
            }
        }
        if ([IO.File]::ReadAllText($reporter) -ne 'MZ unrelated third-party helper binary') {
            throw "Overwrote genuinely unrelated StarveJITReporter.exe ($mode)"
        }
        Remove-Item -LiteralPath (Join-Path $bin 'StarveJIT') -Recurse -Force

        "PASS $mode setup, partial-reporter recovery, unrelated-file guard, rollback, trailing backslash, MinGW rejection, logging, backup, upgrade and repeated removal"
    }

    # Med #4 / #51: Live batch multi-library buildid scan via two free subst drives
    $used = [IO.DriveInfo]::GetDrives() | ForEach-Object { $_.Name.Substring(0,1) }
    $freeLetters = @('V','W','X','Y','T','S','R','Q','P' | Where-Object { $_ -notin $used })
    if ($freeLetters.Count -ge 2) {
        $dOld = $freeLetters[0]
        $dNew = $freeLetters[1]
        $subOld = Join-Path $root 'subst_old'
        $subNew = Join-Path $root 'subst_new'
        $sOldGame = Join-Path $subOld "SteamLibrary\steamapps\common\Don't Starve Together"
        # Only a complete VDF path and appmanifest installdir can find the higher build.
        $custom = "Don't Starve Together Library"
        $customGame = "Don't Starve Together Custom"
        $newLib = Join-Path $subNew $custom
        $sNewGame = Join-Path $newLib "steamapps\common\$customGame"
        [void][IO.Directory]::CreateDirectory((Join-Path $sOldGame 'bin64'))
        [void][IO.Directory]::CreateDirectory((Join-Path $sNewGame 'bin64'))
        [IO.File]::WriteAllText((Join-Path $sOldGame 'bin64\dontstarve_steam_x64.exe'), 'MZ')
        [IO.File]::WriteAllText((Join-Path $sNewGame 'bin64\dontstarve_steam_x64.exe'), 'MZ')
        [IO.File]::WriteAllText((Join-Path $subOld 'SteamLibrary\steamapps\appmanifest_322330.acf'), "`"AppState`"`n{`n`t`"installdir`"`t`"Don't Starve Together`"`n`t`"buildid`"`t`"16244386`"`n}`n")
        [IO.File]::WriteAllText((Join-Path $newLib 'steamapps\appmanifest_322330.acf'), "`"AppState`"`n{`n`t`"installdir`"`t`"$customGame`"`n`t`"buildid`"`t`"999999999`"`n}`n")
        $libPath = "${dNew}:\$custom"
        $vdf = Join-Path $subOld 'SteamLibrary\steamapps\libraryfolders.vdf'
        [IO.File]::WriteAllText($vdf, ('"path"   "{0}"' -f $libPath.Replace('\','\\')))
        # Never allow auto-detection to modify an actual Steam installation.
        # Restrict only the disposable BAT copies at the point of mutation.
        foreach ($name in 'install_windows.bat', 'uninstall_windows.bat') {
            $bat = Join-Path $script:packageCopy $name
            $text = [IO.File]::ReadAllText($bat, [Text.Encoding]::ASCII)
            $targetLabel = "`r`n:target`r`n"
            if (-not $text.Contains($targetLabel)) { throw "No target guard insertion point in $name" }
            $guard = 'if /i not "%DST_DIR%"=="{0}\steamapps\common\{1}" exit /b 23' -f $libPath, $customGame
            [IO.File]::WriteAllText($bat, $text.Replace($targetLabel, $targetLabel + $guard + "`r`n"), [Text.Encoding]::ASCII)
        }
        $mapped = @()
        try {
            foreach ($letter in $dOld, $dNew) {
                $sub = if ($letter -eq $dOld) { $subOld } else { $subNew }
                & subst "${letter}:" $sub
                if ($LASTEXITCODE -ne 0) { throw "Cannot create fixture drive $letter" }
                $mapped += $letter
            }
            Invoke-Setup install '' $true
            if ([IO.File]::Exists((Join-Path $sOldGame 'bin64\dbghelp.dll'))) {
                throw "batch scan picked older buildid on ${dOld}: instead of ${dNew}:"
            }
            if (-not [IO.File]::Exists((Join-Path $sNewGame 'bin64\dbghelp.dll'))) {
                throw "batch scan failed to install into higher buildid on ${dNew}:"
            }
            Invoke-Setup uninstall '' $true
            if ([IO.File]::Exists((Join-Path $sNewGame 'bin64\dbghelp.dll'))) {
                throw "batch uninstall failed to remove from higher buildid on ${dNew}:"
            }
            "PASS batch multi-library buildid scan (${dNew}: 999999999 beats ${dOld}: 16244386)"
        } finally {
            foreach ($letter in $mapped) { & subst "${letter}:" /d }
        }
    }
} finally {
    if (Test-Path -LiteralPath $root) { Remove-Item -LiteralPath $root -Force -Recurse }
}
