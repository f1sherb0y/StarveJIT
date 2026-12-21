-- Installed as a client-only mod by run.ps1 in a disposable offline copy.
local G = GLOBAL
local function get(name) return G.rawget(G, name) end
local sj = get("starvejit")
local function fail(reason)
    print("[SJ_FRAME_ERROR] " .. G.tostring(reason))
    G.TheSim:Quit()
end

local function populate(player)
    local world = G.TheWorld
    G.assert(world.ismastersim and #G.AllPlayers == 1, "Expected a private host")
    player.components.health:SetInvincible(true)
    player.components.hunger:Pause()
    player.components.sanity:SetPercent(1)
    world:PushEvent("ms_setseason", "autumn")
    world:PushEvent("ms_setphase", "day")
    world:PushEvent("ms_setprecipitationmode", "never")
    world:PushEvent("ms_forceprecipitation", false)
    local origin = player:GetPosition()
    local pigs, fires = {}, {}
    local function place(name, angle, radius)
        local x = origin.x + radius * math.cos(angle)
        local z = origin.z + radius * math.sin(angle)
        if not world.Map:IsPassableAtPoint(x, 0, z) then return end
        local entity = G.assert(G.SpawnPrefab(name))
        entity.Transform:SetPosition(x, 0, z)
        return entity
    end
    for i = 1, 220 do
        local pig = place("pigman", i * 2.39996, 1.2 + math.sqrt(i) * .71)
        if pig then
            pig:StopBrain("frame_pacing")
            pig.components.health:SetInvincible(true)
            pigs[#pigs + 1] = pig
            if #pigs == 120 then break end
        end
    end
    for i = 1, 12 do
        local angle = i * math.pi / 6
        local fire = place("campfire", angle, 5.3) or place("campfire", angle, 4)
        G.assert(fire, "Blocked fire location").components.fueled:StopConsuming()
        fires[i] = fire
    end
    return function()
        G.assert(#pigs == 120, "Insufficient space for the crowd")
        for _, pig in G.ipairs(pigs) do
            G.assert(pig:IsValid() and not pig.components.locomotor:WantsToMoveForward(), "Crowd changed")
        end
        for _, fire in G.ipairs(fires) do
            G.assert(fire:IsValid() and fire.components.burnable:IsBurning(), "Fire went out")
        end
    end
end

local function measure(player)
    local check = populate(player)
    local clock, cpu = sj.profiler.clock_ns, sj.profiler.cpu_ns
    local settings = {
        {120, "off"}, {120, "on"}, {"auto", "off"}, {"auto", "on"}, {0, "off"}, {0, "on"},
    }
    local order = {1,2,3,4,5,6, 6,5,4,3,2,1, 4,3,6,5,2,1, 1,2,5,6,3,4}
    local windows, logs = {}, {}
    local track = {}
    local previous, previous_cpu, window
    local ready = clock() + 5e9
    local next_log = ready - 4e9

    local function tick()
        local now = clock()
        if now < ready then
            -- Exercise the native logger separately, with idle time between writes.
            if now >= next_log then
                next_log = now + 250e6
                print("[SJ_FRAME] logging probe")
                logs[#logs + 1] = clock() - now
            end
            return
        end
        local thread_time = cpu()
        if window then
            local frames = window.intervals_ns
            frames[#frames + 1] = now - previous
            window.cpu_ns[#frames] = thread_time - previous_cpu
            previous, previous_cpu = now, thread_time
            if now - window.start_ns < 4e9 then return end
            local status = sj.client_fps_status()
            G.assert(status.target_fps == (window.mode == "auto" and -1 or window.mode),
                     "FPS setting changed during measurement")
            G.assert(status.tween_active == (window.tween == "on"), "Tween setting was not applied")
            G.assert(status.swap_interval == status.applied_swap_interval and
                     not status.swap_interval_failed, "Swap interval was not applied")
            window.ticks = G.GetTick() - window.first_tick
            window.monitor_hz = status.monitor_hz
        end
        check()
        local setting = settings[order[#windows + 1]]
        if not setting then
            G.WallUpdatingEnts[track] = nil
            local data = G.json.encode({build = G.APP_VERSION, version = sj.version,
                                        log_ns = logs, windows = windows})
            for i = 1, #data, 640 do
                print("[SJ_FRAME_DATA]" .. data:sub(i, i + 639))
            end
            print("[SJ_FRAME_END]" .. #data)
            return G.TheSim:Quit()
        end
        G.assert(sj.set_target_fps(setting[1]) and sj.set_anim_tween(setting[2]), "Locked FPS or tween mode")
        window = {mode = setting[1], tween = setting[2], start_ns = now, first_tick = G.GetTick(),
                  intervals_ns = {}, cpu_ns = {}}
        windows[#windows + 1] = window
        previous, previous_cpu = now, thread_time
    end
    function track:OnWallUpdate()
        local ok, err = G.pcall(tick)
        if not ok then
            G.WallUpdatingEnts[self] = nil
            fail(err)
        end
    end
    G.WallUpdatingEnts[track] = {wallupdatecomponents = {[track] = true}}
end

local picked
local function setup()
    G.assert(sj and sj.set_target_fps and sj.set_anim_tween, "Missing client pacing API")
    local front = get("TheFrontEnd")
    local screen = front and front:GetActiveScreen()
    local name = screen and screen.name
    if name == "ModWarningScreen" then
        front:PopScreen()
    elseif name == "LobbyScreen" and screen.cb and not picked then
        picked = true
        screen.cb("wilson")
    elseif get("ThePlayer") and G.ThePlayer.HUD then
        G.ThePlayer:DoTaskInTime(2, function(player)
            local ok, err = G.pcall(measure, player)
            if not ok then fail(err) end
        end)
        return true
    elseif not get("TheWorld") and (name == "MainScreen" or name == "MultiplayerMainScreen" or
                                     name == "NetworkLoginPopup" or name == "TitleScreen") then
        front:SetOfflineMode(true)
        G.assert(G.ShardSaveGameIndex:IsSlotEmpty(1), "Requires an empty private slot")
        local params = G.GetDefaultServerData()
        params.name, params.online_mode, params.privacy_type = "Frame pacing", false, G.PRIVACY_TYPE.LOCAL
        params.game_mode, params.max_players = "survival", 1
        G.assert(G.TheSim:EnsureShardIndexPathExists(1) and G.TheNet:StartServer(false, 1, params),
                 "Unable to start offline host")
        local level = G.require("map/levels").GetDefaultLevelData(G.GetLevelType(params.game_mode))
        level.overrides.world_size = "small"
        local shard = G.ShardSaveGameIndex:GetShardIndex(1, "Master", true)
        shard:SetServerShardData(level, params, function()
            G.DisableAllDLC()
            G.StartNextInstance({reset_action = G.RESET_ACTION.LOAD_SLOT, save_slot = 1})
        end)
        return true
    end
end

AddGamePostInit(function()
    local task
    task = G.TheGlobalInstance:DoStaticPeriodicTask(.3, function()
        local ok, result = G.pcall(setup)
        if not ok or result then task:Cancel() end
        if not ok then fail(result) end
    end)
end)
