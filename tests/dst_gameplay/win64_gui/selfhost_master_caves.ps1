# Windows PowerShell 5.1. Run inside an interactive Windows 11 desktop session (e.g. `winvm bg --timeout 360`),
# with `steam.exe` running in Session 1 and `STARVEJIT_REPORTS=0`.
# Automated zero-click Win64 GUI Client (`dontstarve_steam_x64.exe`) Self-Hosted Master + Caves E2E.
param(
    [Parameter(Mandatory=$true)][string]$GameDir,
    [string]$Dll             = "$PSScriptRoot\..\..\..\lib\win64\dbghelp.dll",
    [string]$ReporterDir     = "$PSScriptRoot\..\..\..\lib\win64\StarveJIT",
    [string]$CompanionModDir = "$PSScriptRoot\..\..\..\workshop",
    [string]$WorkDir         = 'C:\Temp\sj_gui_selfhost'
)
$ErrorActionPreference = 'Stop'
$env:STARVEJIT_REPORTS = '0'

$srcGame      = (Get-Item -LiteralPath $GameDir).FullName
$dllFile      = (Get-Item -LiteralPath $Dll).FullName
$repDir       = (Get-Item -LiteralPath $ReporterDir).FullName
$companionDir = (Get-Item -LiteralPath $CompanionModDir).FullName
$work         = $WorkDir

$build = (Get-Content -LiteralPath "$srcGame\version.txt" -Raw).Trim()
$modinfoTxt = Get-Content -LiteralPath "$companionDir\modinfo.lua" -Raw
if ($modinfoTxt -notmatch '(?m)^version\s*=\s*"([^"]+)"') {
    throw "Could not parse version from $companionDir\modinfo.lua"
}
$sjVer = $Matches[1]

Get-Process dontstarve_steam_x64, dontstarve_dedicated_server_nullrenderer_x64, CrashReporter -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Seconds 1
if (Test-Path -LiteralPath "$work\data") {
    Get-ChildItem -LiteralPath "$work\data" -Force -Attributes ReparsePoint -ErrorAction SilentlyContinue |
        ForEach-Object { [IO.Directory]::Delete($_.FullName) }
}
if (Test-Path -LiteralPath $work) { Remove-Item -Recurse -Force $work }

$bin     = "$work\bin64"
$storage = "$work\storage"
New-Item -ItemType Directory -Force -Path $bin, "$work\data\unsafedata", "$work\mods", "$storage\DoNotStarveTogether" | Out-Null

# Stage clean bin64 + StarveJIT dbghelp.dll & reporter + steam_appid.txt (prevents SteamAPI_RestartAppIfNecessary dialog)
Copy-Item -Path "$srcGame\bin64\*" -Destination "$bin\" -Recurse -Force
Set-Content -LiteralPath "$bin\steam_appid.txt" -Value '322330' -Encoding ASCII -NoNewline
Copy-Item -LiteralPath "$srcGame\version.txt" -Destination "$work\version.txt" -Force
Copy-Item -LiteralPath $dllFile -Destination "$bin\dbghelp.dll" -Force
Copy-Item -Path $repDir -Destination "$bin\StarveJIT" -Recurse -Force

# Link static data directories (keep unsafedata private)
Get-ChildItem -LiteralPath "$srcGame\data" | Where-Object { $_.Name -ne 'unsafedata' } | ForEach-Object {
    $link = Join-Path "$work\data" $_.Name
    if ($_.PSIsContainer) {
        New-Item -ItemType Junction -Path $link -Value $_.FullName | Out-Null
    } else {
        Copy-Item -LiteralPath $_.FullName -Destination $link -Force
    }
}

# Stage actual StarveJIT Workshop Companion Mod (workshop-3853257361)
Copy-Item -Path $companionDir -Destination "$work\mods\workshop-3853257361" -Recurse -Force

# Stage zero-click automated GUI Self-Hosted (Master + Caves) E2E driver mod
$drv = "$work\mods\sj_gui_selfhost_e2e"
New-Item -ItemType Directory -Force -Path $drv | Out-Null
Set-Content -LiteralPath "$drv\modinfo.lua" -Encoding ASCII -Value @"
name = "SJ GUI SelfHost E2E"
description = "Automated Self-Hosted Master+Caves GUI Client E2E"
author = "StarveJIT"
version = "$sjVer"
api_version = 10
dst_compatible = true
client_only_mod = true
all_clients_require_mod = false
priority = -99999
"@

Set-Content -LiteralPath "$drv\modmain.lua" -Encoding ASCII -Value @"
local G = GLOBAL
local function get(k) return G.rawget(G, k) end
local sj = get("starvejit")
local EXPECTED_VER = "StarveJIT $sjVer"

local function fail(msg)
    print("[SJ_GUI_SELFHOST_ERR] " .. G.tostring(msg))
    if G.TheSystemService and G.TheSystemService.StopDedicatedServers then
        G.pcall(function() G.TheSystemService:StopDedicatedServers() end)
    end
    G.TheSim:Quit()
end

local state = "INIT"
local menu_seen_at = nil
local picked_char = false
local ingame_started = false

local function run_ingame_checks(player)
    print("[SJ_GUI_SELFHOST] INGAME_HUD_READY prefab=" .. G.tostring(player.prefab) ..
          " ismastersim=" .. G.tostring(G.TheWorld and G.TheWorld.ismastersim))

    local p_ok = player.player_classified ~= nil and player.player_classified._parent == player
    local inv_ok = player.replica and player.replica.inventory and player.replica.inventory.classified ~= nil
                   and player.replica.inventory.classified.entity:GetParent() == player
    if not p_ok or not inv_ok then
        return fail("Broken classified links: p_ok=" .. G.tostring(p_ok) .. " inv_ok=" .. G.tostring(inv_ok))
    end
    print("[SJ_GUI_SELFHOST] CLASSIFIED_LINKS_OK")

    local modes = {
        { fps = 120,    tween = "on",  label = "120FPS_TweenON" },
        { fps = "auto", tween = "on",  label = "AutoVSync_TweenON" },
        { fps = 0,      tween = "off", label = "Uncapped_TweenOFF" },
        { fps = 144,    tween = "on",  label = "144FPS_TweenON" },
    }
    local idx = 0
    local function next_mode()
        idx = idx + 1
        local m = modes[idx]
        if not m then
            local st = sj.client_fps_status()
            print(G.string.format("[SJ_GUI_SELFHOST] FINAL_FPS_STATUS target=%s tween=%s swap=%s",
                G.tostring(st and st.target_fps), G.tostring(st and st.tween_active), G.tostring(st and st.applied_swap_interval)))
            print("[SJ_GUI_SELFHOST] STOPPING_SELFHOSTED_SHARDS")
            G.TheNet:Disconnect(false)
            G.TheSystemService:StopDedicatedServers()
            G.TheGlobalInstance:DoStaticTaskInTime(3.0, function()
                print("[SJ_GUI_SELFHOST] ALL_CHECKS_PASSED_QUITTING")
                G.TheSim:Quit()
            end)
            return
        end
        G.assert(sj.set_target_fps(m.fps) and sj.set_anim_tween(m.tween), "Failed to set " .. m.label)
        local st = sj.client_fps_status()
        local x, y, z = player.Transform:GetWorldPosition()
        local near = G.TheSim:FindEntities(x, y, z, 40)
        print(G.string.format("[SJ_GUI_SELFHOST] MODE_OK %s target=%s tween_active=%s near_ents=%d",
            m.label, G.tostring(st.target_fps), G.tostring(st.tween_active), #near))
        if player.components and player.components.locomotor then
            player.components.locomotor:GoToPoint(G.Vector3(x + (idx % 2 == 0 and 3 or -3), 0, z + 2))
        end
        player:DoTaskInTime(2.5, function()
            local ok, err = G.pcall(next_mode)
            if not ok then fail(err) end
        end)
    end
    next_mode()
end

local function step()
    if not sj or sj.version ~= EXPECTED_VER then
        return fail("Expected " .. EXPECTED_VER .. ", got " .. G.tostring(sj and sj.version))
    end
    if G._VERSION ~= "Lua 5.1" or get("jit") ~= nil then
        return fail("Stealth check failed")
    end

    local fe = get("TheFrontEnd")
    local scr = fe and fe:GetActiveScreen()
    local sname = scr and scr.name or ""

    if sname == "ModWarningScreen" then
        fe:PopScreen()
        return
    end
    -- Only dismiss unexpected main-menu PopupDialogScreens BEFORE LaunchingServerPopup
    -- (LaunchingServerPopup itself inherits screen.name == "PopupDialogScreen"!)
    if sname == "PopupDialogScreen" and state == "INIT" then
        fe:PopScreen()
        return
    end

    -- Connecting to self-hosted dedicated shards runs Unload FE -> LOAD BE,
    -- which creates a fresh Lua VM where local `state` resets to "INIT".
    -- Always check LobbyScreen and ThePlayer.HUD unconditionally first!
    if sname == "LobbyScreen" and scr.cb and not picked_char then
        picked_char = true
        state = "LOBBY"
        print("[SJ_GUI_SELFHOST] LOBBY_PICK_WILSON")
        scr.cb("wilson")
        return
    end
    if get("ThePlayer") and G.ThePlayer.HUD and not ingame_started then
        ingame_started = true
        state = "INGAME"
        G.ThePlayer:DoTaskInTime(2.0, function(p)
            local ok, err = G.pcall(run_ingame_checks, p)
            if not ok then fail(err) end
        end)
        return
    end

    if not get("TheWorld") and state == "INIT" then
        if sname == "MultiplayerMainScreen" or sname == "MainScreen" or sname == "NetworkLoginPopup" or sname == "TitleScreen" then
            if sname == "NetworkLoginPopup" or sname == "MainScreen" or sname == "TitleScreen" then
                fe:SetOfflineMode(true)
            end
            if not menu_seen_at then
                menu_seen_at = G.os.clock()
                print("[SJ_GUI_SELFHOST] MAIN_MENU_VISIBLE screen=" .. sname .. " sj=" .. sj.version)
            elseif G.os.clock() - menu_seen_at >= 4.0 then
                state = "LAUNCHING_SHARDS"
                fe:SetOfflineMode(true)
                local slot = 1
                local levels = G.require("map/levels")
                local w1 = levels.GetDefaultLevelData(G.LEVELTYPE.SURVIVAL)
                w1.overrides.world_size = "small"
                local w2 = levels.GetDefaultLevelData(G.LEVELTYPE.SURVIVAL, "cave")
                w2.overrides.world_size = "small"

                local cluster_info = {
                    mods_config = "return {}",
                    world1gen = G.DataDumper(w1, nil, false),
                    world2gen = G.DataDumper(w2, nil, false),
                    friends_only = false,
                    settings = {
                        NETWORK = {
                            cluster_name = "SJ_Win11_SelfHosted_MasterCaves",
                            cluster_password = "",
                            cluster_description = "StarveJIT Self-Hosted Master+Caves E2E",
                            lan_only_cluster = "true",
                            offline_cluster = "true",
                            cluster_language = "zh",
                        },
                        GAMEPLAY = {
                            game_mode = "endless",
                            pvp = "false",
                            max_players = "2",
                        },
                    },
                }
                G.ShowLoading()
                local popup = G.require("screens/redux/launchingserverpopup")({},
                    function()
                        print("[SJ_GUI_SELFHOST] SHARDS_READY_CONNECTING_10999")
                        local ok_conn = G.TheNet:StartClient(G.DEFAULT_JOIN_IP, 10999, -1, "")
                        if not ok_conn then
                            fail("TheNet:StartClient(127.0.0.1:10999) returned false")
                        end
                        G.DisableAllDLC()
                    end,
                    function()
                        fail("LaunchingServerPopup reported dedicated server startup failed")
                    end)
                fe:PushScreen(popup)
                local ok_start = G.TheSystemService:StartDedicatedServers(slot, true, cluster_info, false, false, false, false)
                print("[SJ_GUI_SELFHOST] START_DEDICATED_SERVERS_MASTERCAVES=" .. G.tostring(ok_start))
                if not ok_start then
                    return fail("StartDedicatedServers(Master+Caves) returned false")
                end
            end
        end
    end
end

AddGamePostInit(function()
    local task
    task = G.TheGlobalInstance:DoStaticPeriodicTask(0.4, function()
        local ok, err = G.pcall(step)
        if not ok then
            task:Cancel()
            fail(err)
        end
    end)
end)
"@

Set-Content -LiteralPath "$work\mods\modsettings.lua" -Encoding ASCII -Value @"
ForceEnableMod("workshop-3853257361")
ForceEnableMod("sj_gui_selfhost_e2e")
DisableLocalModWarning()
"@

Set-Content -LiteralPath "$storage\DoNotStarveTogether\client.ini" -Encoding ASCII -Value @"
[graphics]
windowed = true
window_x = 16
window_y = 12
resolution_width = 1240
resolution_height = 700
use_small_textures = false
screenshake = false
screenmode = 1

[account]
netbook_mode = false

[network]
enable_snapshots = false

[misc]
modswarning = false
warn_mods_enabled = false
"@

$env:STARVEJIT_REPORTS = '0'
$env:STARVEJIT_DST_PHYSICS_THREADS = '4'
$env:STARVEJIT_DST_LOG = "$work\client_starvejit.log"

$argsList = @('-offline', '-bind_ip', '127.0.0.1', '-persistent_storage_root', "`"$storage`"",
              '-conf_dir', 'DoNotStarveTogether', '-skip_update_server_mods',
              '-windowed', '-width', '1240', '-height', '700')

Write-Output "=== Launching Visible Win64 GUI Client (Self-Hosted Master + Caves, Build $build, StarveJIT v$sjVer) ==="
$p = Start-Process -FilePath "$bin\dontstarve_steam_x64.exe" -WorkingDirectory $bin -ArgumentList $argsList -PassThru
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class SjWin32Stage1 {
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
}
"@ -ErrorAction SilentlyContinue
Get-Process steamwebhelper -ErrorAction SilentlyContinue | ForEach-Object {
    if ($_.MainWindowHandle -ne [IntPtr]::Zero) { [void][SjWin32Stage1]::ShowWindow($_.MainWindowHandle, 6) }
}
$focusedStage1 = $false
$swStage1 = [Diagnostics.Stopwatch]::StartNew()
while (-not $p.WaitForExit(2000)) {
    $cr = @(Get-Process CrashReporter -ErrorAction SilentlyContinue)
    if ($cr.Count -gt 0) {
        $cr | Stop-Process -Force
        try { $p.Kill() } catch {}
        Get-Process dontstarve_dedicated_server_nullrenderer_x64 -ErrorAction SilentlyContinue | Stop-Process -Force
        throw "Klei CrashReporter detected during Stage 1 GUI Self-Hosted run!"
    }
    if (-not $focusedStage1) {
        $p.Refresh()
        if ($p.MainWindowHandle -ne [IntPtr]::Zero) {
            [void][SjWin32Stage1]::ShowWindow($p.MainWindowHandle, 9)
            [void][SjWin32Stage1]::SetForegroundWindow($p.MainWindowHandle)
            $focusedStage1 = $true
        }
    }
    if ($swStage1.Elapsed.TotalSeconds -gt 300) {
        try { $p.Kill() } catch {}
        Get-Process dontstarve_dedicated_server_nullrenderer_x64 -ErrorAction SilentlyContinue | Stop-Process -Force
        throw "GUI Client Self-Hosted Master+Caves timed out after 300s"
    }
}

Start-Sleep -Seconds 2
$leftoverShards = @(Get-Process dontstarve_dedicated_server_nullrenderer_x64 -ErrorAction SilentlyContinue)
if ($leftoverShards.Count -gt 0) {
    $leftoverShards | Stop-Process -Force
    throw "Self-hosted child shards did not exit cleanly ($($leftoverShards.Count) still running)"
}

Write-Output "Client ExitCode=$($p.ExitCode)"
$cliSjLog  = if (Test-Path -LiteralPath "$work\client_starvejit.log") { Get-Content -LiteralPath "$work\client_starvejit.log" -Raw } else { '' }
$cliLogObj = @(Get-ChildItem -LiteralPath $storage -Recurse -Filter 'client_log.txt' -File)
$srvLogs   = @(Get-ChildItem -LiteralPath $storage -Recurse -Filter 'server_log.txt' -File)
if ($cliLogObj.Count -lt 1) { throw "Missing client_log.txt under $storage" }
$cliTxt = Get-Content -LiteralPath $cliLogObj[0].FullName -Raw

if ($p.ExitCode -ne 0) { throw "GUI Client exited with non-zero code $($p.ExitCode)" }
if ($cliSjLog -notmatch "Injected into DST Client x64 \(build $build\)") { throw "Missing Client $build injection banner" }
if ($cliSjLog -match "\[StarveJIT pid=$($p.Id)\].*Steam game server at exit") { throw "Client pid=$($p.Id) erroneously logged Steam game server at exit!" }
if ($cliSjLog -match 'EngineOpt skip|SrvOpt skip') { throw "Client had skipped hooks in client_starvejit.log!" }
if ($cliTxt -match 'SJ_GUI_SELFHOST_ERR|LUA ERROR|Stale Component Reference') { throw "Error detected in client_log.txt!" }
if ($cliTxt -notmatch 'ALL_CHECKS_PASSED_QUITTING') { throw "GUI Client did not reach ALL_CHECKS_PASSED_QUITTING" }
if ($srvLogs.Count -lt 2) { throw "Expected both Master and Caves self-hosted shard logs, got $($srvLogs.Count)" }
foreach ($sl in $srvLogs) {
    $stxt = Get-Content -LiteralPath $sl.FullName -Raw
    if ($stxt -match 'LUA ERROR') { throw "LUA ERROR in shard log $($sl.FullName)" }
}

Write-Output "=== WIN64 GUI CLIENT SELF-HOSTED MASTER + CAVES PASSED 100%! ==="
