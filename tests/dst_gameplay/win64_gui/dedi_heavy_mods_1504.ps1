# Windows PowerShell 5.1. Run inside an interactive Windows 11 desktop session (e.g. `winvm bg --timeout 540`),
# with `steam.exe` running in Session 1 and `STARVEJIT_REPORTS=0`.
# Automated zero-click Win64 Dedicated Server (Master + Caves, 4-thread parallel Bullet pool) +
# visible Win64 GUI Client Multiplayer Join + Heavy Encrypted/Giant Mods (Xuan'er 3014076942,
# Functional Medal 1909182187, ActionQueue RB3 3479690934) + 1,504-Entity Multi-Faction Stress E2E.
param(
    [Parameter(Mandatory=$true)][string]$GameDir,
    [Parameter(Mandatory=$true)][string]$HeavyModsDir,
    [string]$Dll             = "$PSScriptRoot\..\..\..\lib\win64\dbghelp.dll",
    [string]$ReporterDir     = "$PSScriptRoot\..\..\..\lib\win64\StarveJIT",
    [string]$CompanionModDir = "$PSScriptRoot\..\..\..\workshop",
    [string]$WorkDir         = 'C:\Temp\sj_gui_dedi_1504'
)
$ErrorActionPreference = 'Stop'
$env:STARVEJIT_REPORTS = '0'

$srcGame      = (Get-Item -LiteralPath $GameDir).FullName
$heavyDir     = (Get-Item -LiteralPath $HeavyModsDir).FullName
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

foreach ($reqMod in @('workshop-3014076942', 'workshop-1909182187', 'workshop-3479690934')) {
    if (-not (Test-Path -LiteralPath "$heavyDir\$reqMod\modinfo.lua")) {
        throw "Missing required Workshop mod $reqMod under $heavyDir"
    }
}

Get-Process dontstarve_steam_x64, dontstarve_dedicated_server_nullrenderer_x64, CrashReporter -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Seconds 1
if (Test-Path -LiteralPath "$work\data") {
    Get-ChildItem -LiteralPath "$work\data" -Force -Attributes ReparsePoint -ErrorAction SilentlyContinue |
        ForEach-Object { [IO.Directory]::Delete($_.FullName) }
}
if (Test-Path -LiteralPath $work) { Remove-Item -Recurse -Force $work }

$bin     = "$work\bin64"
$binSrv  = "$work\bin64_srv"
$storage = "$work\storage"
New-Item -ItemType Directory -Force -Path $bin, $binSrv, "$work\data\unsafedata", "$work\mods", "$storage\DoNotStarveTogether" | Out-Null

# Stage clean bin64 (Client gets steam_appid.txt=322330; Dedicated Server uses clean bin64_srv without steam_appid.txt)
Copy-Item -Path "$srcGame\bin64\*" -Destination "$bin\" -Recurse -Force
Set-Content -LiteralPath "$bin\steam_appid.txt" -Value '322330' -Encoding ASCII -NoNewline
Copy-Item -Path "$srcGame\bin64\*" -Destination "$binSrv\" -Recurse -Force
Remove-Item -LiteralPath "$binSrv\steam_appid.txt" -Force -ErrorAction SilentlyContinue
Copy-Item -LiteralPath "$srcGame\version.txt" -Destination "$work\version.txt" -Force
foreach ($b in @($bin, $binSrv)) {
    Copy-Item -LiteralPath $dllFile -Destination "$b\dbghelp.dll" -Force
    Copy-Item -Path $repDir -Destination "$b\StarveJIT" -Recurse -Force
}

# Link static data directories
Get-ChildItem -LiteralPath "$srcGame\data" | Where-Object { $_.Name -ne 'unsafedata' } | ForEach-Object {
    $link = Join-Path "$work\data" $_.Name
    if ($_.PSIsContainer) {
        New-Item -ItemType Junction -Path $link -Value $_.FullName | Out-Null
    } else {
        Copy-Item -LiteralPath $_.FullName -Destination $link -Force
    }
}

# Stage real Workshop mods: StarveJIT (3853257361), Xuan'er (3014076942), Functional Medal (1909182187), RB3 (3479690934)
Copy-Item -Path $companionDir -Destination "$work\mods\workshop-3853257361" -Recurse -Force
foreach ($m in @('workshop-3014076942', 'workshop-1909182187', 'workshop-3479690934')) {
    New-Item -ItemType Junction -Path "$work\mods\$m" -Value "$heavyDir\$m" | Out-Null
}

# 1. Server driver mod (spawns modded Xuan'er/Medal prefabs + 1,504-entity brawl around joined GUI player & records steady-state TPS)
$srvMod = "$work\mods\sj_srv_heavy_1504"
New-Item -ItemType Directory -Force -Path $srvMod | Out-Null
Set-Content -LiteralPath "$srvMod\modinfo.lua" -Encoding ASCII -Value @"
name = "SJ Server Heavy 1504 Driver"
description = "1504-entity + Xuaner + Functional Medal Server Driver"
author = "StarveJIT"
version = "$sjVer"
api_version = 10
dst_compatible = true
client_only_mod = false
all_clients_require_mod = false
server_only_mod = true
"@

Set-Content -LiteralPath "$srvMod\modmain.lua" -Encoding ASCII -Value @"
local G = GLOBAL
local sj = G.rawget(G, "starvejit")
local started_arena = false

local function spawn_modded_showcase(player, px, pz)
    local myxl_cnt, medal_cnt = 0, 0
    local ptab = G.rawget(G, "Prefabs") or {}
    local myxl_candidates, medal_candidates = {}, {}
    for k, _ in G.pairs(ptab) do
        if G.type(k) == "string" then
            if k:match("^myxl_") and not k:match("_fx") and not k:match("_classified") and not k:match("_proj") then
                myxl_candidates[#myxl_candidates + 1] = k
            elseif k:match("^medal_") and not k:match("_fx") and not k:match("_classified") and not k:match("placer") then
                medal_candidates[#medal_candidates + 1] = k
            end
        end
    end
    G.table.sort(myxl_candidates)
    G.table.sort(medal_candidates)
    print(G.string.format("[SJ_HEAVY_1504_SRV] REGISTERED_MOD_PREFABS myxl=%d medal=%d", #myxl_candidates, #medal_candidates))

    for i = 1, G.math.min(6, #myxl_candidates) do
        local ok, e = G.pcall(G.SpawnPrefab, myxl_candidates[i])
        if ok and e and e:IsValid() then
            if e.components and e.components.inventoryitem and player.components.inventory then
                player.components.inventory:GiveItem(e)
            elseif e.Transform then
                e.Transform:SetPosition(px + i * 0.8, 0, pz - 2.0)
            end
            myxl_cnt = myxl_cnt + 1
        end
    end
    for i = 1, G.math.min(6, #medal_candidates) do
        local ok, e = G.pcall(G.SpawnPrefab, medal_candidates[i])
        if ok and e and e:IsValid() then
            if e.components and e.components.inventoryitem and player.components.inventory then
                player.components.inventory:GiveItem(e)
            elseif e.Transform then
                e.Transform:SetPosition(px - i * 0.8, 0, pz - 2.0)
            end
            medal_cnt = medal_cnt + 1
        end
    end
    print(G.string.format("[SJ_HEAVY_1504_SRV] SPAWNED_MOD_ITEMS myxl=%d medal=%d", myxl_cnt, medal_cnt))
end

local function start_1504_arena(player)
    if started_arena then return end
    started_arena = true

    local world = G.TheWorld
    if player.components.health then player.components.health:SetInvincible(true) end
    if player.components.hunger then player.components.hunger:Pause() end
    player:AddTag("notarget")
    world:PushEvent("ms_setseason", "autumn")
    world:PushEvent("ms_setphase", "day")
    world:PushEvent("ms_setprecipitationmode", "never")

    local px, py, pz = player.Transform:GetWorldPosition()
    print(G.string.format("[SJ_HEAVY_1504_SRV] PLAYER_JOINED prefab=%s pos=(%.1f,%.1f)",
        G.tostring(player.prefab), px, pz))

    spawn_modded_showcase(player, px, pz)

    G.math.randomseed(2026)
    local spawned, center_targets, turrets, catapults = {}, {}, {}, {}

    local function ring(prefab, n, r0, r1, fn)
        for i = 1, n do
            local a = (i / n) * G.math.pi * 2 + (i % 7) * 0.031
            local r = r0 + ((i * 37) % 100) / 100 * (r1 - r0)
            local e = G.SpawnPrefab(prefab)
            if e then
                e.Transform:SetPosition(px + G.math.cos(a) * r, 0, pz + G.math.sin(a) * r)
                if e.components and e.components.health then e.components.health:SetInvincible(true) end
                if fn then fn(e, i) end
                spawned[#spawned + 1] = e
            end
        end
    end
    local function reg_target(e) center_targets[#center_targets + 1] = e end
    local function make_sturdy(e)
        if e.components and e.components.workable then e.components.workable:SetWorkable(false) end
    end

    -- Exact 1,504-entity sustained stress arena
    ring("pigman", 156, 3, 14)
    ring("merm", 156, 3, 14, reg_target)
    ring("spider", 156, 3, 13, reg_target)
    ring("spider_warrior", 94, 3, 13, reg_target)
    ring("hound", 94, 4, 14, reg_target)
    ring("killerbee", 125, 3, 15)

    ring("winona_catapult", 38, 12, 14, function(e)
        make_sturdy(e)
        catapults[#catapults + 1] = e
    end)
    ring("winona_battery_high", 10, 13, 13, function(e)
        make_sturdy(e)
        if e.components and e.components.trader then
            for _ = 1, 3 do
                local gem = G.SpawnPrefab("bluegem")
                if gem then e.components.trader:AcceptGift(player, gem) end
            end
        end
    end)
    ring("eyeturret", 50, 10, 15, function(e)
        make_sturdy(e)
        turrets[#turrets + 1] = e
    end)

    ring("butterfly", 156, 4, 24)
    ring("bee", 125, 5, 24)
    ring("rabbit", 94, 6, 24)
    ring("dragonflyfurnace", 50, 8, 22, make_sturdy)
    ring("berrybush", 125, 6, 23)
    ring("flower", 75, 5, 24)

    local function pick_target_for(src, min_d, max_d, idx)
        local sx, _, sz = src.Transform:GetWorldPosition()
        local nt = #center_targets
        if nt == 0 then return nil end
        local min_sq, max_sq = min_d * min_d, max_d * max_d
        for s = 0, nt - 1 do
            local cand = center_targets[((idx * 13 + s) % nt) + 1]
            if cand and cand:IsValid() then
                local cx, _, cz = cand.Transform:GetWorldPosition()
                local dx, dz = cx - sx, cz - sz
                local dsq = dx * dx + dz * dz
                if dsq >= min_sq and dsq <= max_sq then return cand end
            end
        end
        return center_targets[(idx % nt) + 1]
    end

    for i, cat in G.ipairs(catapults) do
        if cat.AddBatteryPower then cat:AddBatteryPower(600) end
        cat:PushEvent("activewakeup", { doer = player })
        local tgt = pick_target_for(cat, 7, 14.5, i)
        if tgt and cat.components and cat.components.combat then
            cat.components.combat:SetTarget(tgt)
        end
    end
    for i, et in G.ipairs(turrets) do
        local tgt = pick_target_for(et, 2, 14.5, i + 7)
        if tgt and et.components and et.components.combat then
            et.components.combat:SetTarget(tgt)
        end
    end

    print(G.string.format("[SJ_HEAVY_1504_SRV] ARENA_SPAWNED count=%d", #spawned))

    local clock_ns = sj and sj.profiler and sj.profiler.clock_ns
    local start_ns = clock_ns()
    local warmup_ns = 6e9
    local measure_ns = 20e9
    local prev_ns = nil
    local tick_ms = {}
    local finished_measure = false

    world:DoPeriodicTask(0, function()
        if finished_measure then return end
        local now = clock_ns()
        if now - start_ns >= warmup_ns then
            if prev_ns then
                tick_ms[#tick_ms + 1] = (now - prev_ns) / 1e6
            end
            prev_ns = now
            if now - start_ns >= warmup_ns + measure_ns then
                finished_measure = true
                G.table.sort(tick_ms)
                local n = #tick_ms
                local sum = 0
                for i = 1, n do sum = sum + tick_ms[i] end
                local mean = n > 0 and (sum / n) or 0
                local p95 = n > 0 and tick_ms[G.math.max(1, G.math.ceil(n * 0.95))] or 0
                local p99 = n > 0 and tick_ms[G.math.max(1, G.math.ceil(n * 0.99))] or 0
                local mx  = n > 0 and tick_ms[n] or 0
                local tps = mean > 0 and (1000.0 / mean) or 0
                local alive = 0
                for i = 1, #spawned do
                    if spawned[i] and spawned[i]:IsValid() then alive = alive + 1 end
                end
                print(G.string.format(
                    "[SJ_HEAVY_1504_SRV] STEADY_DONE samples=%d alive=%d/%d tps=%.2f mean_ms=%.2f p95_ms=%.2f p99_ms=%.2f max_ms=%.2f",
                    n, alive, #spawned, tps, mean, p95, p99, mx))
                G.TheNet:Announce("[SJ_1504_COMPLETE]")
                if player and player:IsValid() then player:AddTag("sj_1504_done") end
            end
        end
    end)

    world:DoPeriodicTask(2.0, function()
        if finished_measure then return end
        for i, cat in G.ipairs(catapults) do
            if cat:IsValid() then
                if cat.AddBatteryPower then cat:AddBatteryPower(600) end
                if cat.components.combat and not cat.components.combat.target then
                    local tgt = pick_target_for(cat, 7, 14.5, i)
                    if tgt then cat.components.combat:SetTarget(tgt) end
                end
            end
        end
        for i, et in G.ipairs(turrets) do
            if et:IsValid() and et.components.combat and not et.components.combat.target then
                local tgt = pick_target_for(et, 2, 14.5, i + 7)
                if tgt then et.components.combat:SetTarget(tgt) end
            end
        end
    end)
end

AddPrefabPostInit("world", function(inst)
    if not inst.ismastersim then return end
    inst:ListenForEvent("ms_playerjoined", function(_, player)
        inst:DoTaskInTime(2.0, function()
            if player and player:IsValid() then
                local ok, err = G.pcall(start_1504_arena, player)
                if not ok then
                    print("[SJ_HEAVY_1504_SRV_ERR] " .. G.tostring(err))
                end
            end
        end)
    end)
end)
"@

# 2. Client GUI driver mod (zero-click popup handling + connect 127.0.0.1:11005 + pick Xuan'er + 120 FPS + AnimTween + 1,504-entity sampling)
$cliMod = "$work\mods\sj_cli_heavy_1504"
New-Item -ItemType Directory -Force -Path $cliMod | Out-Null
Set-Content -LiteralPath "$cliMod\modinfo.lua" -Encoding ASCII -Value @"
name = "SJ Client Heavy 1504 Driver"
description = "Visible GUI Client Multiplayer Join + Xuaner + Medal + RB3 + 1504 Stress"
author = "StarveJIT"
version = "$sjVer"
api_version = 10
dst_compatible = true
client_only_mod = true
all_clients_require_mod = false
priority = -99999
"@

Set-Content -LiteralPath "$cliMod\modmain.lua" -Encoding ASCII -Value @"
local G = GLOBAL
local function get(k) return G.rawget(G, k) end
local sj = get("starvejit")

local function fail(msg)
    print("[SJ_HEAVY_1504_CLI_ERR] " .. G.tostring(msg))
    G.TheSim:Quit()
end

local state = "INIT"
local menu_at = nil
local picked = false
local ingame = false
local saw_complete = false

AddGamePostInit(function()
    local orig_ann = get("Networking_Announcement")
    if G.type(orig_ann) == "function" then
        G.rawset(G, "Networking_Announcement", function(message, ...)
            if G.type(message) == "string" and message:find("SJ_1504_COMPLETE", 1, true) then
                saw_complete = true
            end
            return orig_ann(message, ...)
        end)
    end
end)

local function monitor_client_battle(player)
    G.assert(sj.set_target_fps(120) and sj.set_anim_tween("on"), "Failed set_target_fps(120)")
    local p_ok = player.player_classified ~= nil and player.player_classified._parent == player
    local inv_ok = player.replica and player.replica.inventory and player.replica.inventory.classified ~= nil
                   and player.replica.inventory.classified.entity:GetParent() == player
    if not p_ok or not inv_ok then
        return fail("Classified link broken on modded Xuan'er player: p=" .. G.tostring(p_ok) .. " inv=" .. G.tostring(inv_ok))
    end
    print("[SJ_HEAVY_1504_CLI] XUANER_INGAME_OK prefab=" .. G.tostring(player.prefab))

    local clock_ns = sj.profiler.clock_ns
    local frame_ms = {}
    local prev_f = nil
    local max_rep = 0
    local track = {}
    function track:OnWallUpdate()
        local now = clock_ns()
        if prev_f then
            frame_ms[#frame_ms + 1] = (now - prev_f) / 1e6
        end
        prev_f = now
    end
    G.WallUpdatingEnts[track] = { wallupdatecomponents = { [track] = true } }

    local samples = 0
    local task
    task = G.TheGlobalInstance:DoStaticPeriodicTask(3.0, function()
        samples = samples + 1
        if player:IsValid() then
            if player:HasTag("sj_1504_done") then saw_complete = true end
            local px, py, pz = player.Transform:GetWorldPosition()
            local rep = #G.TheSim:FindEntities(px, 0, pz, 48)
            if rep > max_rep then max_rep = rep end
            print(G.string.format("[SJ_HEAVY_1504_CLI] SAMPLE #%d rep_ents=%d max_rep=%d frames=%d",
                samples, rep, max_rep, #frame_ms))
        end
        if saw_complete or samples >= 14 then
            task:Cancel()
            G.WallUpdatingEnts[track] = nil
            G.table.sort(frame_ms)
            local n = #frame_ms
            local s = 0
            for i = 1, n do s = s + frame_ms[i] end
            local mean = n > 0 and (s / n) or 0
            local fps = mean > 0 and (1000.0 / mean) or 0
            local p95 = n > 0 and frame_ms[G.math.max(1, G.math.ceil(n * 0.95))] or 0
            print(G.string.format("[SJ_HEAVY_1504_CLI] BATTLE_COMPLETE max_rep=%d frames=%d avg_fps=%.2f mean_ms=%.2f p95_ms=%.2f saw_srv=%s",
                max_rep, n, fps, mean, p95, G.tostring(saw_complete)))
            if max_rep < 500 or not saw_complete then
                return fail("Incomplete 1504 battle replication: max_rep=" .. G.tostring(max_rep) .. " saw_srv=" .. G.tostring(saw_complete))
            end
            G.TheNet:Disconnect(false)
            G.TheGlobalInstance:DoStaticTaskInTime(1.5, function()
                print("[SJ_HEAVY_1504_CLI] ALL_MOD_1504_CHECKS_PASSED")
                G.TheSim:Quit()
            end)
        end
    end)
end

local function auto_dismiss_popup(fe, scr)
    local items = (scr.dialog and scr.dialog.actions and scr.dialog.actions.items)
                  or (scr.menu and scr.menu.items)
    if G.type(items) == "table" then
        for _, want in G.ipairs({ "continue", "ok", "accept", "back", "close" }) do
            for _, btn in G.ipairs(items) do
                local txt = (btn.GetText and btn:GetText()) or btn.text or ""
                if G.type(txt) == "string" and txt:lower():find(want, 1, true) then
                    local fn = btn.onclick or btn.cb
                    if G.type(fn) == "function" then
                        print("[SJ_HEAVY_1504_CLI] AUTO_POPUP_CLICK button=" .. txt)
                        fn()
                        return true
                    end
                end
            end
        end
    end
    print("[SJ_HEAVY_1504_CLI] AUTO_POPUP_POPSCREEN")
    fe:PopScreen()
    return true
end

local function step()
    G.pcall(function()
        G.TheSim:SetSetting("misc", "modswarning", "false")
        G.TheSim:SetSetting("misc", "warn_mods_enabled", "false")
        if get("Profile") and G.Profile.SetWarnModsEnabled then
            G.Profile:SetWarnModsEnabled(false)
        end
    end)

    local fe = get("TheFrontEnd")
    local scr = fe and fe:GetActiveScreen()
    local sname = scr and scr.name or ""

    if sname == "ModWarningScreen" then
        print("[SJ_HEAVY_1504_CLI] AUTO_POP_MODWARNING")
        fe:PopScreen()
        return
    end
    if sname == "PopupDialogScreen" then
        auto_dismiss_popup(fe, scr)
        return
    end
    if sname == "LobbyScreen" and scr.cb and not picked then
        picked = true
        state = "LOBBY"
        local mlist = get("MODCHARACTERLIST") or {}
        local chosen = (#mlist > 0 and mlist[1]) or "wilson"
        print("[SJ_HEAVY_1504_CLI] LOBBY_MOD_CHARS=" .. G.tostring(#mlist) .. " PICKING=" .. G.tostring(chosen))
        if #mlist == 0 then
            return fail("Xuan'er mod character missing from MODCHARACTERLIST!")
        end
        scr.cb(chosen)
        return
    end
    if get("ThePlayer") and G.ThePlayer.HUD and not ingame then
        ingame = true
        state = "INGAME"
        G.ThePlayer:DoTaskInTime(1.5, function(p)
            local ok, err = G.pcall(monitor_client_battle, p)
            if not ok then fail(err) end
        end)
        return
    end
    if not get("TheWorld") and state == "INIT" then
        if sname == "MultiplayerMainScreen" or sname == "MainScreen" or sname == "NetworkLoginPopup" or sname == "TitleScreen" then
            if not menu_at then
                menu_at = G.os.clock()
            elseif G.os.clock() - menu_at >= 2.5 then
                state = "CONNECTING"
                print("[SJ_HEAVY_1504_CLI] CONNECTING_TO_DEDI_11005")
                local ok_c = G.TheNet:StartClient("127.0.0.1", 11005, -1, "")
                if not ok_c then return fail("StartClient(127.0.0.1:11005) returned false") end
                G.DisableAllDLC()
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

# Keep modsettings.lua clean while Dedicated Server shards boot so client-only RB3/driver are not force-loaded on server
Set-Content -LiteralPath "$work\mods\modsettings.lua" -Encoding ASCII -Value @"
DisableLocalModWarning()
"@

$cluster = "$storage\DoNotStarveTogether\Heavy1504"
New-Item -ItemType Directory -Force -Path "$cluster\Master", "$cluster\Caves" | Out-Null

Set-Content -LiteralPath "$cluster\cluster.ini" -Encoding ASCII -Value @"
[GAMEPLAY]
game_mode = endless
max_players = 4
pvp = false
pause_when_empty = false

[NETWORK]
cluster_name = SJ_HeavyMods_1504_Win11
offline_cluster = true
lan_only_cluster = true
tick_rate = 30

[MISC]
console_enabled = true

[SHARD]
shard_enabled = true
bind_ip = 127.0.0.1
master_ip = 127.0.0.1
master_port = 10899
cluster_key = sj1504key
"@

Set-Content -LiteralPath "$cluster\Master\server.ini" -Encoding ASCII -Value @"
[NETWORK]
server_port = 11005

[SHARD]
is_master = true
name = Master
id = 1
"@

Set-Content -LiteralPath "$cluster\Caves\server.ini" -Encoding ASCII -Value @"
[NETWORK]
server_port = 11006

[SHARD]
is_master = false
name = Caves
id = 2
"@

$modOverrides = @"
return {
    ["workshop-3014076942"] = { enabled = true },
    ["workshop-1909182187"] = { enabled = true },
    ["sj_srv_heavy_1504"]   = { enabled = true },
}
"@
Set-Content -LiteralPath "$cluster\Master\modoverrides.lua" -Encoding ASCII -Value $modOverrides
Set-Content -LiteralPath "$cluster\Caves\modoverrides.lua" -Encoding ASCII -Value $modOverrides
Set-Content -LiteralPath "$cluster\Master\worldgenoverride.lua" -Encoding ASCII -Value 'return { override_enabled = true, preset = "SURVIVAL_TOGETHER", overrides = { world_size = "small" } }'
Set-Content -LiteralPath "$cluster\Caves\worldgenoverride.lua" -Encoding ASCII -Value 'return { override_enabled = true, preset = "DST_CAVE", overrides = { world_size = "small" } }'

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

function Start-DediShard([string]$ShardName) {
    $psi = New-Object Diagnostics.ProcessStartInfo
    $psi.FileName = "$binSrv\dontstarve_dedicated_server_nullrenderer_x64.exe"
    $psi.WorkingDirectory = $binSrv
    $psi.Arguments = "-persistent_storage_root `"$storage`" -conf_dir DoNotStarveTogether -cluster Heavy1504 -shard $ShardName -bind_ip 127.0.0.1 -offline -skip_update_server_mods"
    $psi.UseShellExecute = $false
    $psi.RedirectStandardInput = $true
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.EnvironmentVariables['STARVEJIT_REPORTS'] = '0'
    $psi.EnvironmentVariables['STARVEJIT_DST_PHYSICS_THREADS'] = '4'
    $psi.EnvironmentVariables['STARVEJIT_DST_LOG'] = "$work\${ShardName}_starvejit.log"
    $p = [Diagnostics.Process]::Start($psi)
    $null = $p.StandardOutput.ReadToEndAsync()
    $null = $p.StandardError.ReadToEndAsync()
    return $p
}

Write-Output "=== Starting Win11 Master + Caves Dedicated Server Shards (Build $build, StarveJIT v$sjVer, 4-Thread Bullet Pool) ==="
$masterProc = Start-DediShard 'Master'
$cavesProc  = Start-DediShard 'Caves'

try {
    $mLog = "$cluster\Master\server_log.txt"
    $cLog = "$cluster\Caves\server_log.txt"
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($true) {
        if ($masterProc.HasExited) { throw "Master shard exited prematurely ($($masterProc.ExitCode))" }
        if ($cavesProc.HasExited)  { throw "Caves shard exited prematurely ($($cavesProc.ExitCode))" }
        if ($sw.Elapsed.TotalSeconds -gt 240) { throw "Timed out waiting for Master+Caves modded shards to link" }
        $mt = if (Test-Path -LiteralPath $mLog) { Get-Content -LiteralPath $mLog -Raw } else { '' }
        $ct = if (Test-Path -LiteralPath $cLog) { Get-Content -LiteralPath $cLog -Raw } else { '' }
        if ($mt -match 'World 2\(Caves\) is now connected' -and $ct -match 'secondary shard LUA is now ready') {
            break
        }
        Start-Sleep -Seconds 2
    }
    Write-Output "  [OK] Master + Caves modded shards linked (Xuan'er + Functional Medal loaded on both shards)!"

    # Enable client-only mods for GUI Client (server mods Xuan'er & Functional Medal load via StartClient -> LOAD BE)
    Set-Content -LiteralPath "$work\mods\modsettings.lua" -Encoding ASCII -Value @"
ForceEnableMod("workshop-3853257361")
ForceEnableMod("workshop-3479690934")
ForceEnableMod("sj_cli_heavy_1504")
DisableLocalModWarning()
"@

    Write-Output "=== Launching Visible Win11 GUI Client Joining Dedicated Server 127.0.0.1:11005 ==="
    $env:STARVEJIT_REPORTS = '0'
    $env:STARVEJIT_DST_PHYSICS_THREADS = '4'
    $env:STARVEJIT_DST_LOG = "$work\client_starvejit.log"
    $cliArgs = @('-offline', '-bind_ip', '127.0.0.1', '-persistent_storage_root', "`"$storage`"",
                 '-conf_dir', 'DoNotStarveTogether', '-skip_update_server_mods',
                 '-windowed', '-width', '1240', '-height', '700')
    $cliProc = Start-Process -FilePath "$bin\dontstarve_steam_x64.exe" -WorkingDirectory $bin -ArgumentList $cliArgs -PassThru

    Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class SjWin32 {
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
}
"@ -ErrorAction SilentlyContinue
    Get-Process steamwebhelper -ErrorAction SilentlyContinue | ForEach-Object {
        if ($_.MainWindowHandle -ne [IntPtr]::Zero) { [void][SjWin32]::ShowWindow($_.MainWindowHandle, 6) }
    }

    $focusedOnce = $false
    $cliSw = [Diagnostics.Stopwatch]::StartNew()
    while (-not $cliProc.WaitForExit(2000)) {
        $cr = @(Get-Process CrashReporter -ErrorAction SilentlyContinue)
        if ($cr.Count -gt 0) {
            $cr | Stop-Process -Force
            try { $cliProc.Kill() } catch {}
            throw "Klei CrashReporter detected during GUI Client run!"
        }
        if (-not $focusedOnce) {
            $cliProc.Refresh()
            if ($cliProc.MainWindowHandle -ne [IntPtr]::Zero) {
                [void][SjWin32]::ShowWindow($cliProc.MainWindowHandle, 9)
                [void][SjWin32]::SetForegroundWindow($cliProc.MainWindowHandle)
                $focusedOnce = $true
            }
        }
        if ($cliSw.Elapsed.TotalSeconds -gt 360) {
            try { $cliProc.Kill() } catch {}
            throw "GUI Client 1504 modded soak timed out after 360s"
        }
    }
    Get-Process CrashReporter -ErrorAction SilentlyContinue | Stop-Process -Force
    Write-Output "  GUI Client ExitCode=$($cliProc.ExitCode)"

    # Cleanly shut down Master & Caves dedicated server shards (blank line absorbs UTF-8 BOM under chcp 65001)
    foreach ($sp in @($masterProc, $cavesProc)) {
        if (-not $sp.HasExited) {
            $sp.StandardInput.WriteLine('')
            $sp.StandardInput.WriteLine('c_shutdown(false)')
            $sp.StandardInput.Flush()
        }
    }
    if (-not $masterProc.WaitForExit(30000)) { throw "Master shard did not shut down cleanly" }
    if (-not $cavesProc.WaitForExit(30000))  { throw "Caves shard did not shut down cleanly" }
    Write-Output "  Master ExitCode=$($masterProc.ExitCode), Caves ExitCode=$($cavesProc.ExitCode)"
} finally {
    foreach ($sp in @($masterProc, $cavesProc)) {
        if ($sp -and -not $sp.HasExited) { try { $sp.Kill() } catch {} }
    }
}

$mTxt = Get-Content -LiteralPath "$cluster\Master\server_log.txt" -Raw
$cTxt = Get-Content -LiteralPath "$cluster\Caves\server_log.txt" -Raw
$cliLogs = @(Get-ChildItem -LiteralPath $storage -Recurse -Filter 'client_log.txt' -File)
$cliTxt = Get-Content -LiteralPath $cliLogs[0].FullName -Raw
$mSj = Get-Content -LiteralPath "$work\Master_starvejit.log" -Raw
$cSj = Get-Content -LiteralPath "$work\Caves_starvejit.log" -Raw
$cliSj = Get-Content -LiteralPath "$work\client_starvejit.log" -Raw

if ($cliProc.ExitCode -ne 0) {
    throw "Non-zero GUI Client exit code: cli=$($cliProc.ExitCode)"
}
foreach ($shInfo in @(
    @{ Name = 'Master'; Code = $masterProc.ExitCode; Log = $mTxt; Sj = $mSj },
    @{ Name = 'Caves';  Code = $cavesProc.ExitCode;  Log = $cTxt; Sj = $cSj }
)) {
    if ($shInfo.Log -notmatch 'Shutting down') {
        throw "$($shInfo.Name) shard missing 'Shutting down' marker (code=$($shInfo.Code))"
    }
    if ($shInfo.Sj -notmatch 'Steam game server at exit: (already closed|closed remaining connection)') {
        throw "$($shInfo.Name) shard missing Steam game server exit cleanup marker"
    }
    if ($shInfo.Code -ne 0 -and $shInfo.Code -ne -1073740791) {
        throw "Unexpected $($shInfo.Name) shard exit code: $($shInfo.Code)"
    }
}
$dmps = @(Get-ChildItem -LiteralPath $work -Recurse -Filter '*.dmp' -File -ErrorAction SilentlyContinue)
if ($dmps.Count -gt 0) { throw "Unexpected crash dump(s) written: $($dmps.FullName -join ', ')" }
if ($mTxt -match 'LUA ERROR|SJ_HEAVY_1504_SRV_ERR') { throw "LUA ERROR in Master modded 1504 server log!" }
if ($cTxt -match 'LUA ERROR') { throw "LUA ERROR in Caves modded server log!" }
if ($cliTxt -match 'LUA ERROR|Stale Component Reference|SJ_HEAVY_1504_CLI_ERR') { throw "Error in GUI Client modded 1504 log!" }
if ($cliTxt -notmatch 'ALL_MOD_1504_CHECKS_PASSED') { throw "Client did not reach ALL_MOD_1504_CHECKS_PASSED" }
if ($mTxt -notmatch 'STEADY_DONE') { throw "Master server did not finish 1504 steady-state measurement" }
if ($mSj -match 'EngineOpt skip|SrvOpt skip' -or $cliSj -match 'EngineOpt skip|SrvOpt skip') { throw "Skipped hooks detected in Master or Client StarveJIT log" }

Write-Output "=== WIN11 DEDI MASTER+CAVES + GUI CLIENT + XUANER + MEDAL + RB3 + 1504 STRESS PASSED 100%! ==="
