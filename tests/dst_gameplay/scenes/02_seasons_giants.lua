-- 02_seasons_giants.lua
-- Domain: Seasons, Weather, WorldState, Hound Waves & All Surface / Seasonal Bosses.
--
-- Scenes:
--   1. 02_seasons_weather_cycle   : Seasons, day/dusk/night, moonphase, temperature + heatrock,
--                                   rain + moisture + umbrella, darkness/grue vs torch/lantern,
--                                   and ms_sendlightningstrike.
--   2. 02_hound_waves_varg        : Mixed hound pack (hound, firehound, icehound) + warg (Varg),
--                                   brains/SGs/combat, fire burst, ice freeze AoE, howl summon & loot.
--   3. 02_autumn_bearger          : Bearger combat, groundpound + evergreen tree knockdown,
--                                   yawn stategraph, death & bearger_fur/meat loot.
--   4. 02_winter_deerclops_klaus  : Deerclops sanity aura/combat/death (deerclops_eyeball) +
--                                   Klaus Loot Stash unlock (klaus_sack + deer_antler1), deer
--                                   minions, Phase 1 -> Unchain Phase 2 resurrection & klaussackkey.
--   5. 02_spring_moose_moslings   : Moose/Goose honk/disarm, mooseegg hatch -> mosslings,
--                                   mossling angry tornado spin/lightning, death & loot.
--   6. 02_summer_dragonfly_antlion: Dragonfly + lavae combat, transform_fire enrage, stunnable
--                                   knockdown & dragon_scales loot; Antlion trader trinket tribute
--                                   -> angry combat, summonspikes & townportaltalisman loot.
--   7. 02_surface_raid_bosses     : Bee Queen (beeguard + honey_trail), Spider Queen (spider birth),
--                                   Treeguard (leif), Eye of Terror (minieyes) + Twins of Terror
--                                   (twinofterror1/twinofterror2), and Lord of the Fruit Flies.

local function G(name)
    return rawget(_G, name)
end

local function safe_remove(inst)
    if inst ~= nil and inst:IsValid() then
        inst:Remove()
    end
end

local function remember_home(inst)
    if inst ~= nil and inst:IsValid() and inst.components ~= nil and inst.components.knownlocations ~= nil then
        local pos = inst:GetPosition()
        inst.components.knownlocations:RememberLocation("spawnpoint", pos, false)
        inst.components.knownlocations:RememberLocation("home", pos, false)
    end
end

local function set_pos(inst, x, z)
    if inst == nil or not inst:IsValid() then return end
    if inst.Physics ~= nil then
        inst.Physics:Teleport(x, 0, z)
    elseif inst.Transform ~= nil then
        inst.Transform:SetPosition(x, 0, z)
    end
end

local function find_nearby(x, z, r, prefab_name)
    local TheSim = G("TheSim")
    local ents = TheSim:FindEntities(x, 0, z, r)
    local out = {}
    for i = 1, #ents do
        local e = ents[i]
        if e ~= nil and e:IsValid() and e.prefab == prefab_name then
            out[#out + 1] = e
        end
    end
    return out
end

local function count_nearby(x, z, r, prefab_name)
    return #find_nearby(x, z, r, prefab_name)
end

local function count_nearby_any(x, z, r, prefabs)
    local wanted = {}
    for i = 1, #prefabs do
        wanted[prefabs[i]] = true
    end
    local TheSim = G("TheSim")
    local ents = TheSim:FindEntities(x, 0, z, r)
    local total = 0
    for i = 1, #ents do
        local e = ents[i]
        if e ~= nil and e:IsValid() and wanted[e.prefab] then
            total = total + 1
        end
    end
    return total
end

local function wait_loot(ctx, x, z, r, prefab_name, max_ticks, desc)
    ctx.wait_until(function()
        return count_nearby(x, z, r, prefab_name) > 0
    end, max_ticks or 90, desc or ("loot " .. prefab_name))
    local found = find_nearby(x, z, r, prefab_name)
    for i = 1, #found do
        ctx.track(found[i])
    end
    return found
end

local function remove_item_from_player(p, item)
    if item == nil or not item:IsValid() then return end
    if p ~= nil and p:IsValid() and p.components ~= nil and p.components.inventory ~= nil then
        local removed = p.components.inventory:RemoveItem(item, true)
        if removed ~= nil and removed:IsValid() then
            removed:Remove()
            return
        end
    end
    safe_remove(item)
end

local function prep_player(p, invincible)
    if p == nil or not p:IsValid() then return end
    local c = p.components
    if c == nil then return end
    if c.debuffable ~= nil then
        c.debuffable:RemoveDebuff("spawnprotectionbuff")
    end
    if c.health ~= nil then
        c.health:SetPercent(1)
        c.health:SetInvincible(invincible == true)
    end
    if c.sanity ~= nil then
        c.sanity:SetPercent(1)
    end
    if c.hunger ~= nil then
        c.hunger:SetPercent(1)
    end
    if c.freezable ~= nil and c.freezable:IsFrozen() then
        c.freezable:Unfreeze()
    end
    if c.burnable ~= nil and c.burnable:IsBurning() then
        c.burnable:Extinguish()
    end
end

local function restore_world(ctx)
    local TheWorld = G("TheWorld")
    if TheWorld ~= nil then
        TheWorld:PushEvent("ms_setprecipitationmode", "dynamic")
        TheWorld:PushEvent("ms_forceprecipitation", false)
        TheWorld:PushEvent("ms_setseason", "autumn")
        TheWorld:PushEvent("ms_setphase", "day")
        TheWorld:PushEvent("ms_setmoonphase", { moonphase = "new", iswaxing = true })
    end
    ctx.step(2)
    if TheWorld ~= nil and TheWorld.components ~= nil and TheWorld.components.ambientlighting ~= nil then
        TheWorld.components.ambientlighting:LongUpdate(10)
    end
    ctx.step(2)
end

local function engage_target(mob, target)
    if mob ~= nil and mob:IsValid() and mob.components ~= nil and mob.components.combat ~= nil then
        mob.components.combat:SuggestTarget(target)
        if mob.components.combat.target == nil then
            mob.components.combat:SetTarget(target)
        end
    end
end

--------------------------------------------------------------------------
-- Scene 1: Seasons, Weather, WorldState, Temp, Rain, Darkness & Lightning
--------------------------------------------------------------------------
local scene_seasons_weather = {
    id = "02_seasons_weather_cycle",
    name = "Seasons, Weather, Temp/Heatrock, Rain/Umbrella, Darkness/Grue & Lightning",
    shard = "master",
    location = { label = "Moon Stone Glade", prefabs = { "moonbase" }, task_prefixes = { "Forest hunters" }, offset = 10 },
    run = function(ctx)
        local TheWorld = G("TheWorld")
        local Vector3 = G("Vector3")
        local EQUIPSLOTS = G("EQUIPSLOTS")
        local ax, az = ctx.arena_origin()
        ctx.clear_area(ax, az, 35)
        restore_world(ctx)

        local p = ctx.player()
        set_pos(p, ax, az)
        prep_player(p, false)

        -- 1. Drive season cycle: autumn -> winter -> spring -> summer -> autumn
        local seasons = { "autumn", "winter", "spring", "summer", "autumn" }
        for i = 1, #seasons do
            local s = seasons[i]
            TheWorld:PushEvent("ms_setseason", s)
            ctx.step(3)
            ctx.assert_eq(TheWorld.state.season, s, "world season should transition to " .. s)
        end
        ctx.info("verified full 4-season cycle")

        -- 2. Drive day phase cycle: day -> dusk -> night -> day
        local phases = { "day", "dusk", "night", "day" }
        for i = 1, #phases do
            local ph = phases[i]
            TheWorld:PushEvent("ms_setphase", ph)
            ctx.step(3)
            ctx.assert_eq(TheWorld.state.phase, ph, "world phase should transition to " .. ph)
        end
        ctx.info("verified day -> dusk -> night -> day cycle")

        -- 3. Drive moonphase cycle: new -> full (verify isfullmoon during night)
        TheWorld:PushEvent("ms_setphase", "night")
        TheWorld:PushEvent("ms_setmoonphase", { moonphase = "new", iswaxing = true })
        ctx.step(3)
        ctx.assert_eq(TheWorld.state.moonphase, "new", "moonphase should be new")
        ctx.assert(TheWorld.state.isnewmoon == true, "isnewmoon should be true at night on new moon")

        TheWorld:PushEvent("ms_setmoonphase", { moonphase = "full", iswaxing = false })
        ctx.step(3)
        ctx.assert_eq(TheWorld.state.moonphase, "full", "moonphase should be full")
        ctx.assert(TheWorld.state.isfullmoon == true, "isfullmoon should be true at night on full moon")
        ctx.info("verified new/full moonphase transitions")

        -- 4. Winter cooling + heated thermal stone (heatrock)
        TheWorld:PushEvent("ms_setseason", "winter")
        for _ = 1, 7 do
            TheWorld:PushEvent("ms_advanceseason")
        end
        TheWorld:PushEvent("ms_setphase", "night")
        ctx.step(5)
        ctx.assert_eq(TheWorld.state.season, "winter", "season should be mid-winter")
        ctx.assert(TheWorld.state.temperature < 10,
            "mid-winter ambient temp should be cold (<10C), got " .. tostring(TheWorld.state.temperature))

        p.components.temperature:SetTemperature(35)
        ctx.step(20)
        local cooled_temp = p.components.temperature:GetCurrent()
        ctx.assert(cooled_temp < 35,
            "player temperature should drop in winter, got " .. tostring(cooled_temp))

        local heatrock = ctx.give(p, "heatrock", 1)
        ctx.assert(heatrock ~= nil and heatrock:IsValid(), "heatrock spawned")
        heatrock.components.temperature:SetTemperature(65)
        local emitted_hot = heatrock.components.heater:GetHeat(p)
        ctx.assert(emitted_hot ~= nil and emitted_hot >= 40,
            "hot heatrock should emit heat >= 40, got " .. tostring(emitted_hot))
        ctx.assert(heatrock.components.heater:IsExothermic(), "hot heatrock should be exothermic")

        p.components.temperature:SetTemperature(12)
        ctx.step(20)
        local warmed_temp = p.components.temperature:GetCurrent()
        ctx.assert(warmed_temp > 12,
            "carried hot heatrock should warm player in winter, got " .. tostring(warmed_temp))
        remove_item_from_player(p, heatrock)
        ctx.info(string.format("verified winter cooling (35 -> %.2fC) & hot heatrock warming (12 -> %.2fC)",
            cooled_temp, warmed_temp))

        -- 5. Summer heating + chilled thermal stone (heatrock)
        TheWorld:PushEvent("ms_setseason", "summer")
        for _ = 1, 7 do
            TheWorld:PushEvent("ms_advanceseason")
        end
        TheWorld:PushEvent("ms_setphase", "day")
        ctx.step(5)
        ctx.assert_eq(TheWorld.state.season, "summer", "season should be peak summer")
        ctx.assert(TheWorld.state.temperature > 50,
            "peak summer ambient temp should be hot (>50C), got " .. tostring(TheWorld.state.temperature))

        p.components.temperature:SetTemperature(25)
        ctx.step(20)
        local heated_temp = p.components.temperature:GetCurrent()
        ctx.assert(heated_temp > 25,
            "player temperature should rise in summer, got " .. tostring(heated_temp))

        local coldrock = ctx.give(p, "heatrock", 1)
        coldrock.components.temperature:SetTemperature(-10)
        local emitted_cold = coldrock.components.heater:GetHeat(p)
        ctx.assert(emitted_cold ~= nil and emitted_cold <= 10,
            "chilled heatrock should emit cold <= 10, got " .. tostring(emitted_cold))
        ctx.assert(coldrock.components.heater:IsEndothermic(), "chilled heatrock should be endothermic")
        remove_item_from_player(p, coldrock)
        ctx.info(string.format("verified summer heating (25 -> %.2fC) & chilled heatrock endothermic", heated_temp))

        -- 6. Rain, moisture accumulation & umbrella waterproofness
        TheWorld:PushEvent("ms_setseason", "spring")
        TheWorld:PushEvent("ms_setphase", "day")
        TheWorld:PushEvent("ms_setprecipitationmode", "dynamic")
        ctx.step(3)
        TheWorld:PushEvent("ms_forceprecipitation", true)
        ctx.wait_until(function()
            return TheWorld.state.israining == true
        end, 40, "spring precipitation should start raining")

        p.components.moisture:SetMoistureLevel(0)
        ctx.step(25)
        local wet_val = p.components.moisture:GetMoisture()
        local bare_rate = p.components.moisture:GetMoistureRate()
        ctx.assert(wet_val > 0, "player moisture should increase in rain, got " .. tostring(wet_val))
        ctx.assert(bare_rate > 0, "bare player moisture rate should be > 0 in rain")

        local umbrella = ctx.give(p, "umbrella", 1)
        p.components.inventory:Equip(umbrella)
        ctx.step(5)
        local wp = p.components.moisture:GetWaterproofness()
        local shielded_rate = p.components.moisture:GetMoistureRate()
        ctx.assert(wp >= 0.8, "equipped umbrella waterproofness should be >= 0.8, got " .. tostring(wp))
        ctx.assert(shielded_rate < bare_rate,
            string.format("umbrella should reduce moisture rate (%.4f < %.4f)", shielded_rate, bare_rate))

        p.components.inventory:Unequip(EQUIPSLOTS.HANDS)
        remove_item_from_player(p, umbrella)

        TheWorld:PushEvent("ms_forceprecipitation", false)
        ctx.wait_until(function()
            return not TheWorld.state.israining
        end, 40, "precipitation should stop when forced off")
        p.components.moisture:SetMoistureLevel(0)
        ctx.info(string.format("verified rain moisture (%.2f) & umbrella protection (wp=%.2f)", wet_val, wp))

        -- 7. Darkness (grue) vs torch & lantern
        -- AmbientLighting lerps day -> night over 8s (240 ticks); complete the
        -- lerp via LongUpdate(10) so the arena reaches true new-moon darkness.
        TheWorld:PushEvent("ms_setseason", "autumn")
        TheWorld:PushEvent("ms_setmoonphase", { moonphase = "new", iswaxing = true })
        TheWorld:PushEvent("ms_setphase", "night")
        p.components.health:SetPercent(1)
        p.components.health:SetInvincible(false)
        ctx.step(2)
        if TheWorld.components ~= nil and TheWorld.components.ambientlighting ~= nil then
            TheWorld.components.ambientlighting:LongUpdate(10)
        end
        ctx.wait_until(function()
            return not p:IsInLight()
        end, 40, "player with no light at new-moon night should enter darkness")

        ctx.assert(p.components.grue ~= nil, "player should have grue component")
        ctx.assert(p.components.grue:CheckForStart() == true, "grue CheckForStart should be true in darkness")
        ctx.wait_until(function()
            return p.components.grue.level ~= nil
        end, 25, "grue should become active in pitch darkness")

        -- Equip torch -> safe in light, grue stops
        local torch = ctx.give(p, "torch", 1)
        p.components.inventory:Equip(torch)
        ctx.step(5)
        ctx.assert(p:IsInLight(), "player holding equipped torch should be in light")
        ctx.assert(p.components.grue.level == nil, "grue should stop when torch is equipped")
        p.components.inventory:Unequip(EQUIPSLOTS.HANDS)
        remove_item_from_player(p, torch)
        ctx.wait_until(function()
            return not p:IsInLight()
        end, 25, "player should return to darkness after removing torch")

        -- Equip lantern -> safe in light, grue stops
        local lantern = ctx.give(p, "lantern", 1)
        p.components.inventory:Equip(lantern)
        ctx.step(5)
        ctx.assert(p:IsInLight(), "player holding equipped lantern should be in light")
        ctx.assert(p.components.grue.level == nil, "grue should stop when lantern is equipped")
        p.components.inventory:Unequip(EQUIPSLOTS.HANDS)
        remove_item_from_player(p, lantern)
        ctx.info("verified grue darkness detection vs torch & lantern light")

        -- 8. Lightning strike (ms_sendlightningstrike -> charges lightning_rod)
        TheWorld:PushEvent("ms_setphase", "day")
        ctx.step(3)
        local rod = ctx.spawn("lightning_rod", 6, 0)
        ctx.assert(rod ~= nil and rod:IsValid(), "lightning_rod spawned")
        ctx.assert(not rod.charged, "fresh lightning_rod should start uncharged")
        TheWorld:PushEvent("ms_sendlightningstrike", Vector3(ax + 6, 0, az))
        ctx.wait_until(function()
            return rod:IsValid() and rod.charged == true
        end, 25, "ms_sendlightningstrike should charge nearby lightning_rod")
        ctx.info("verified ms_sendlightningstrike charging lightning_rod")

        -- 9. Clean world & player restore
        p.components.temperature:SetTemperature(25)
        p.components.moisture:SetMoistureLevel(0)
        p.components.health:SetPercent(1)
        restore_world(ctx)
        ctx.assert_eq(TheWorld.state.season, "autumn", "world restored to autumn")
        ctx.assert_eq(TheWorld.state.phase, "day", "world restored to day")
        ctx.assert(not TheWorld.state.israining, "precipitation restored off")
    end,
}

--------------------------------------------------------------------------
-- Scene 2: Hound Waves (Normal, Fire, Ice) & Varg (Warg)
--------------------------------------------------------------------------
local scene_hound_waves_varg = {
    id = "02_hound_waves_varg",
    name = "Hound Pack (Normal, Fire, Ice) & Varg Summon/Death",
    shard = "master",
    location = { label = "Badlands Hound Territory", prefabs = { "houndmound" }, task_prefixes = { "Badlands" }, offset = 18 },
    run = function(ctx)
        local ax, az = ctx.arena_origin()
        ctx.clear_area(ax, az, 40)

        local p = ctx.player()
        set_pos(p, ax, az)
        prep_player(p, true)

        -- Spawn mixed pack + Varg
        local hound = ctx.spawn("hound", 8, 0)
        local firehound = ctx.spawn("firehound", -8, 0)
        local icehound = ctx.spawn("icehound", 0, 8)
        local warg = ctx.spawn("warg", 0, -10)
        remember_home(warg)
        ctx.step(2)

        for _, mob in ipairs({ hound, firehound, icehound, warg }) do
            ctx.assert(mob ~= nil and mob:IsValid(), "pack member valid")
            ctx.assert(mob.sg ~= nil and mob.brain ~= nil, mob.prefab .. " should have SG and brain")
            engage_target(mob, p)
        end

        -- Let pack aggro, chase, and execute stategraphs for 18 ticks
        ctx.step(18)
        ctx.assert(warg:IsValid() and not warg.components.health:IsDead(), "warg alive after pack combat tick")

        -- Kill firehound at an isolated spot -> verify houndfire burst & guaranteed loot
        set_pos(firehound, ax - 10, az)
        local fx, _, fz = firehound.Transform:GetWorldPosition()
        ctx.kill(firehound, p)
        ctx.step(5)
        ctx.assert(firehound.components.health:IsDead(), "firehound died")
        local fires = wait_loot(ctx, fx, fz, 12, "houndfire", 20, "firehound DoFireExplosion houndfire burst")
        ctx.assert(#fires >= 1, "firehound spawned houndfire burst (" .. tostring(#fires) .. ")")
        ctx.wait_until(function()
            return count_nearby_any(fx, fz, 12, { "monstermeat", "cookedmonstermeat" }) > 0
        end, 30, "firehound monstermeat drop")
        wait_loot(ctx, fx, fz, 12, "houndstooth", 30, "firehound houndstooth drop")
        for i = 1, #fires do
            safe_remove(fires[i])
        end
        ctx.info("verified firehound death fire burst & loot")

        -- Kill icehound near a freezable pigman -> verify freeze AoE & guaranteed loot
        set_pos(icehound, ax, az + 10)
        local ix, _, iz = icehound.Transform:GetWorldPosition()
        local victim = ctx.spawn_at("pigman", ix + 2, 0, iz)
        ctx.step(1)
        ctx.assert(victim.components.freezable ~= nil, "pigman has freezable component")
        local cold_before = victim.components.freezable.coldness or 0
        ctx.kill(icehound, p)
        ctx.step(4)
        ctx.assert(icehound.components.health:IsDead(), "icehound died")
        local cold_after = victim.components.freezable.coldness or 0
        ctx.assert(cold_after > cold_before or victim.components.freezable:IsFrozen(),
            string.format("icehound death should add coldness/freeze nearby target (before=%.2f, after=%.2f)",
                cold_before, cold_after))
        wait_loot(ctx, ix, iz, 12, "monstermeat", 30, "icehound monstermeat drop")
        wait_loot(ctx, ix, iz, 12, "houndstooth", 30, "icehound houndstooth drop")
        safe_remove(victim)
        ctx.info("verified icehound death freeze AoE & loot")

        -- Kill normal hound at an isolated spot (away from fire/warg) -> verify loot drop
        if not hound:IsValid() or hound.components.health:IsDead() then
            hound = ctx.spawn("hound", 10, 0)
            ctx.step(1)
        else
            set_pos(hound, ax + 10, az)
        end
        local hx, _, hz = hound.Transform:GetWorldPosition()
        ctx.kill(hound, p)
        ctx.step(4)
        ctx.assert(hound.components.health:IsDead(), "hound died")
        ctx.wait_until(function()
            return count_nearby_any(hx, hz, 14, { "monstermeat", "cookedmonstermeat", "houndstooth" }) > 0
        end, 40, "hound monstermeat drop")

        -- Trigger Varg howl to summon hounds
        local hound_types = { "hound", "firehound", "icehound" }
        local before_hounds = count_nearby_any(ax, az, 35, hound_types)
        engage_target(warg, p)
        warg:PushEvent("dohowl")
        ctx.step(2)
        if warg:IsValid() and warg.sg ~= nil and warg.sg.currentstate ~= nil and warg.sg.currentstate.name ~= "howl" then
            warg.sg:GoToState("howl")
        end
        ctx.wait_until(function()
            return count_nearby_any(ax, az, 35, hound_types) > before_hounds
        end, 70, "warg howl should summon reinforcement hounds")
        local after_hounds = count_nearby_any(ax, az, 35, hound_types)
        ctx.info(string.format("verified warg howl summoned hounds (%d -> %d)", before_hounds, after_hounds))

        -- Kill Varg -> verify loot drop
        local wx, _, wz = warg.Transform:GetWorldPosition()
        ctx.kill(warg, p)
        ctx.step(6)
        ctx.assert(warg.components.health:IsDead(), "warg died")
        wait_loot(ctx, wx, wz, 12, "monstermeat", 25, "warg monstermeat loot")
        wait_loot(ctx, wx, wz, 12, "houndstooth", 25, "warg houndstooth loot")
        ctx.info("verified warg death & loot drops")

        prep_player(p, false)
        ctx.clear_area(ax, az, 42)
    end,
}

--------------------------------------------------------------------------
-- Scene 3: Autumn Giant — Bearger
--------------------------------------------------------------------------
local scene_autumn_bearger = {
    id = "02_autumn_bearger",
    name = "Autumn Giant: Bearger Combat, Groundpound, Tree Knockdown & Fur Loot",
    shard = "master",
    location = { label = "Deciduous Forest (Glommer's Glade)", prefabs = { "statueglommer", "pigking" }, task_prefixes = { "Speak to the king" }, offset = 12 },
    run = function(ctx)
        local ax, az = ctx.arena_origin()
        ctx.clear_area(ax, az, 40)

        local p = ctx.player()
        set_pos(p, ax, az)
        prep_player(p, true)

        -- Plant 4 evergreens right around Bearger's spawn position
        local trees = {
            ctx.spawn("evergreen", 6 + 2.5, 0),
            ctx.spawn("evergreen", 6 - 2.5, 0),
            ctx.spawn("evergreen", 6, 2.5),
            ctx.spawn("evergreen", 6, -2.5),
        }
        local bearger = ctx.spawn("bearger", 6, 0)
        remember_home(bearger)
        ctx.step(2)

        ctx.assert(bearger ~= nil and bearger:IsValid(), "bearger spawned")
        ctx.assert(bearger.components.groundpounder ~= nil, "bearger has groundpounder component")

        -- Engage combat and deal real combat damage
        engage_target(bearger, p)
        local hp_before = bearger.components.health.currenthealth
        bearger.components.combat:GetAttacked(p, 250)
        ctx.step(15)
        ctx.assert(bearger.components.health.currenthealth < hp_before,
            "bearger health should decrease after attack")

        -- Trigger groundpound to exercise ring destruction + tree knockdown
        bearger.sg:GoToState("pound")
        ctx.step(30)

        local knocked = 0
        for i = 1, #trees do
            local t = trees[i]
            if not t:IsValid() or t:HasTag("stump") then
                knocked = knocked + 1
            end
        end
        local logs_nearby = count_nearby(ax + 6, az, 15, "log")
        ctx.assert(knocked > 0 or logs_nearby > 0,
            string.format("bearger groundpound should knock down evergreens (knocked=%d, logs=%d)",
                knocked, logs_nearby))
        ctx.info(string.format("verified bearger groundpound knocked down %d/4 trees", knocked))

        -- Exercise Bearger yawn (sleep AoE) stategraph
        bearger.sg:GoToState("yawn")
        ctx.step(22)
        ctx.assert(bearger:IsValid() and not bearger.components.health:IsDead(), "bearger completed yawn cleanly")

        -- Kill Bearger -> SGbearger drops loot at FrameEvent(48) (longer if standing up from quad)
        local bx, _, bz = bearger.Transform:GetWorldPosition()
        ctx.kill(bearger, p)
        ctx.assert(bearger.components.health:IsDead(), "bearger marked dead")
        wait_loot(ctx, bx, bz, 15, "bearger_fur", 140, "bearger_fur loot drop")
        wait_loot(ctx, bx, bz, 15, "meat", 60, "bearger meat loot drop")
        ctx.info("verified bearger death & bearger_fur + meat loot drops")

        prep_player(p, false)
        ctx.clear_area(ax, az, 40)
    end,
}

--------------------------------------------------------------------------
-- Scene 4: Winter Giants — Deerclops & Klaus (2-Phase Unchain)
--------------------------------------------------------------------------
local scene_winter_deerclops_klaus = {
    id = "02_winter_deerclops_klaus",
    name = "Winter Giants: Deerclops Sanity/Freeze & Klaus 2-Phase Unchain",
    shard = "master",
    location = { label = "MacTusk Winter Plains", prefabs = { "walrus_camp" }, task_prefixes = { "Forest hunters" }, offset = 12 },
    run = function(ctx)
        local TheWorld = G("TheWorld")
        local ax, az = ctx.arena_origin()
        ctx.clear_area(ax, az, 42)

        TheWorld:PushEvent("ms_setseason", "winter")
        ctx.step(3)

        local p = ctx.player()
        set_pos(p, ax, az)
        prep_player(p, true)

        -- Part A: Deerclops
        local deerclops = ctx.spawn("deerclops", 5, 0)
        remember_home(deerclops)
        ctx.step(2)

        ctx.assert(deerclops ~= nil and deerclops:IsValid(), "deerclops spawned")
        ctx.assert(deerclops.components.sanityaura ~= nil, "deerclops has sanityaura")
        local aura = deerclops.components.sanityaura:GetAura(p)
        ctx.assert(aura < 0, "deerclops sanity aura should be negative, got " .. tostring(aura))

        -- Sanity:OnUpdate skips Recalc(dt) while health:IsInvincible() is true;
        -- briefly disable invincibility near Deerclops to verify genuine sanity aura drain.
        p.components.sanity:SetPercent(1.0)
        p.components.health:SetPercent(1.0)
        p.components.health:SetInvincible(false)
        ctx.wait_until(function()
            return p.components.sanity:GetPercent() < 1.0 and p.components.sanity.rate < 0
        end, 35, "player sanity should drain from deerclops sanity aura")
        local sanity_after = p.components.sanity:GetPercent()
        p.components.health:SetPercent(1.0)
        p.components.health:SetInvincible(true)

        engage_target(deerclops, p)
        deerclops.components.combat:GetAttacked(p, 200)
        ctx.step(24)

        local dx, _, dz = deerclops.Transform:GetWorldPosition()
        ctx.kill(deerclops, p)
        ctx.step(5)
        ctx.assert(deerclops.components.health:IsDead(), "deerclops died")
        wait_loot(ctx, dx, dz, 12, "deerclops_eyeball", 60, "deerclops_eyeball loot")
        wait_loot(ctx, dx, dz, 12, "meat", 60, "deerclops meat loot")
        ctx.info(string.format("verified deerclops sanity drain (1.0 -> %.3f) & deerclops_eyeball drop", sanity_after))

        ctx.clear_area(ax, az, 35)
        ctx.step(2)

        -- Part B: Klaus + Loot Stash (klaus_sack + deer_antler1)
        local sack = ctx.spawn("klaus_sack", 6, 0)
        local antler = ctx.spawn("deer_antler1", 4, 0)
        ctx.step(2)

        ctx.assert(sack ~= nil and sack:IsValid() and sack.components.klaussacklock ~= nil,
            "klaus_sack spawned with klaussacklock")
        local ok, fail_msg = sack.components.klaussacklock:UseKey(antler, p)
        ctx.assert(ok == false and fail_msg == "WRONGKEY",
            "deer_antler1 should fail as WRONGKEY and summon Klaus")

        local klaus = sack.components.entitytracker:GetEntity("klaus")
        ctx.assert(klaus ~= nil and klaus:IsValid(), "klaus_sack summoned klaus")
        ctx.track(klaus)
        if klaus.entity ~= nil and klaus.entity.SetCanSleep ~= nil then
            klaus.entity:SetCanSleep(false)
        end

        -- Verify & track Klaus's two gem deer (deer_red & deer_blue)
        local deer = klaus.components.commander:GetAllSoldiers()
        ctx.assert(#deer == 2, "klaus should have 2 deer soldiers, got " .. tostring(#deer))
        set_pos(klaus, ax + 7, az)
        remember_home(klaus)
        for i = 1, #deer do
            local d = deer[i]
            ctx.track(d)
            if d.entity ~= nil and d.entity.SetCanSleep ~= nil then
                d.entity:SetCanSleep(false)
            end
            set_pos(d, ax + 7, az + (i == 1 and 3 or -3))
        end

        ctx.assert(not klaus:IsUnchained(), "klaus should start chained (Phase 1)")
        engage_target(klaus, p)
        ctx.step(20)

        -- Kill Phase 1 Klaus -> triggers death -> resurrect -> resurrect_pst -> Unchain(true)
        ctx.kill(klaus, p)
        ctx.wait_until(function()
            return klaus:IsValid()
                and klaus:IsUnchained()
                and not klaus.components.health:IsDead()
        end, 260, "klaus Phase 1 death should automatically resurrect & unchain into Phase 2")
        ctx.info("verified klaus Phase 1 -> Phase 2 resurrection & Unchain")

        -- Phase 2 combat tick
        engage_target(klaus, p)
        ctx.step(18)

        -- Kill Phase 2 Klaus -> drops klaussackkey + monstermeat at TimeEvent(27*FRAMES)
        local kx, _, kz = klaus.Transform:GetWorldPosition()
        ctx.kill(klaus, p)
        local keys = wait_loot(ctx, kx, kz, 15, "klaussackkey", 70, "klaus Phase 2 klaussackkey drop")
        wait_loot(ctx, kx, kz, 15, "monstermeat", 60, "klaus Phase 2 monstermeat drop")

        -- klaus_sack.lua:56 blocks UseKey("KLAUS") while entitytracker still tracks
        -- Klaus's corpse (SGklaus normally erodes it at TimeEvent(5)). Remove the dead
        -- corpse now that Phase 2 death & loot are verified so the sack unlocks cleanly.
        safe_remove(klaus)
        ctx.step(2)
        ctx.assert(sack.components.entitytracker:GetEntity("klaus") == nil,
            "klaus_sack should forget klaus once corpse is removed")

        -- Use real Stag Antler (klaussackkey) to unlock klaus_sack and verify bundle/gift drop
        local unlock_ok = sack.components.klaussacklock:UseKey(keys[1], p)
        ctx.assert(unlock_ok == true, "klaussackkey should unlock klaus_sack")
        ctx.step(5)
        ctx.assert(count_nearby_any(ax + 6, az, 16, { "bundle", "gift" }) >= 1,
            "unlocking klaus_sack should spawn loot bundles")
        ctx.info("verified klaus Phase 2 death, klaussackkey drop & klaus_sack unlock")

        prep_player(p, false)
        ctx.clear_area(ax, az, 45)
        restore_world(ctx)
    end,
}

--------------------------------------------------------------------------
-- Scene 5: Spring Giants — Moose/Goose, Egg & Moslings
--------------------------------------------------------------------------
local scene_spring_moose_moslings = {
    id = "02_spring_moose_moslings",
    name = "Spring Giants: Moose/Goose Honk/Disarm, Egg Hatch & Mosling Spin",
    shard = "master",
    location = { label = "Moose/Goose Nesting Ground", prefabs = { "moose_nesting_ground" }, task_prefixes = { "Beeeees!" }, offset = 8 },
    run = function(ctx)
        local TheWorld = G("TheWorld")
        local EQUIPSLOTS = G("EQUIPSLOTS")
        local ax, az = ctx.arena_origin()
        ctx.clear_area(ax, az, 40)

        TheWorld:PushEvent("ms_setseason", "spring")
        ctx.step(3)

        local p = ctx.player()
        set_pos(p, ax, az)
        prep_player(p, true)

        -- Spawn Moose/Goose + Moose Egg
        local moose = ctx.spawn("moose", 5, 0)
        local egg = ctx.spawn("mooseegg", -6, 0)
        remember_home(moose)
        egg:InitEgg()
        ctx.step(2)

        -- Equip a spear to verify Moose honk/disarm knocks weapon out of player's hands
        local spear = ctx.give(p, "spear", 1)
        p.components.inventory:Equip(spear)
        ctx.assert_eq(p.components.inventory:GetEquippedItem(EQUIPSLOTS.HANDS), spear,
            "player should hold spear before moose disarm")

        engage_target(moose, p)
        ctx.step(6)
        moose.sg:GoToState("disarm")
        ctx.step(22)
        ctx.assert(p.components.inventory:GetEquippedItem(EQUIPSLOTS.HANDS) == nil,
            "moose honk/disarm should knock equipped spear from player hands")
        ctx.info("verified moose honk/disarm knocked spear out of hands")

        -- Hatch mooseegg -> spawns mosslings
        egg.sg:GoToState("hatch")
        ctx.wait_until(function()
            return count_nearby(ax - 6, az, 15, "mossling") >= 2
        end, 100, "mooseegg hatch should release mosslings")
        local mosslings = find_nearby(ax - 6, az, 15, "mossling")
        for i = 1, #mosslings do
            ctx.track(mosslings[i])
        end
        ctx.info("verified mooseegg hatched " .. tostring(#mosslings) .. " mosslings")

        -- Exercise angry mossling tornado spin & lightning strike
        local m1 = mosslings[1]
        set_pos(m1, ax - 4, az)
        engage_target(m1, p)
        m1.mother_dead = true
        m1.sg:GoToState("spin_pre")
        ctx.step(26)
        ctx.assert(m1:IsValid() and not m1.components.health:IsDead(), "mossling ticked cleanly through spin")

        -- Kill Moose/Goose & Mosling -> verify goose_feather, drumstick, meat
        local mx, _, mz = moose.Transform:GetWorldPosition()
        ctx.kill(moose, p)
        local m1x, _, m1z = m1.Transform:GetWorldPosition()
        ctx.kill(m1, p)
        ctx.step(8)

        ctx.assert(moose.components.health:IsDead(), "moose died")
        ctx.assert(m1.components.health:IsDead(), "mossling died")
        wait_loot(ctx, mx, mz, 14, "goose_feather", 30, "moose goose_feather loot")
        wait_loot(ctx, mx, mz, 14, "drumstick", 20, "moose drumstick loot")
        wait_loot(ctx, mx, mz, 14, "meat", 20, "moose meat loot")
        wait_loot(ctx, m1x, m1z, 12, "goose_feather", 20, "mossling goose_feather loot")
        ctx.info("verified moose & mossling death and goose_feather/drumstick/meat drops")

        -- Removing an occupied nest runs Herd:OnRemoveEntity, which starts
        -- ErodeAway on its last member. Let that coroutine finish while
        -- the nest still owns its AnimState, before sweeping this stage.
        if egg:IsValid() and egg.components.herd then
            local herd = egg.components.herd
            local members = {}
            for member in pairs(herd.members) do
                members[#members + 1] = member
            end
            for _, member in ipairs(members) do
                herd:RemoveMember(member)
            end
            if egg._eroding_away then
                ctx.wait_until(function() return not egg:IsValid() end, 60, "empty nest erosion")
            end
        end

        prep_player(p, false)
        ctx.clear_area(ax, az, 42)
        restore_world(ctx)
    end,
}

--------------------------------------------------------------------------
-- Scene 6: Summer Bosses — Dragonfly (+ Lavae) & Antlion
--------------------------------------------------------------------------
local scene_summer_dragonfly_antlion = {
    id = "02_summer_dragonfly_antlion",
    name = "Summer Bosses: Dragonfly Rage/Stun/Lavae & Antlion Tribute/Angry Combat",
    shard = "master",
    location = { label = "Dragonfly Lava Desert", prefabs = { "dragonfly_spawner", "lava_pond" }, task_prefixes = { "Badlands" }, offset = 14 },
    run = function(ctx)
        local TheWorld = G("TheWorld")
        local TUNING = G("TUNING")
        local ax, az = ctx.arena_origin()
        ctx.clear_area(ax, az, 42)

        -- Set dry summer so sandstorm activates for Antlion
        TheWorld:PushEvent("ms_setprecipitationmode", "dynamic")
        TheWorld:PushEvent("ms_forceprecipitation", false)
        TheWorld:PushEvent("ms_setseason", "summer")
        TheWorld:PushEvent("ms_setphase", "day")
        ctx.step(5)

        local p = ctx.player()
        set_pos(p, ax, az)
        prep_player(p, true)

        -- Part A: Dragonfly + Lavae
        local df = ctx.spawn("dragonfly", 7, 0)
        local lavae = ctx.spawn("lavae", 5, 4)
        remember_home(df)
        ctx.step(2)

        ctx.assert(df ~= nil and df:IsValid(), "dragonfly spawned")
        ctx.assert(lavae ~= nil and lavae:IsValid(), "lavae spawned")
        engage_target(df, p)
        engage_target(lavae, p)
        ctx.step(10)

        -- Trigger Dragonfly fire enrage stategraph transition
        df.sg:GoToState("transform_fire")
        ctx.wait_until(function()
            return df:IsValid() and df.enraged == true
        end, 50, "dragonfly transform_fire should set enraged = true")
        ctx.step(12)
        ctx.assert(df.enraged == true, "dragonfly remains enraged during combat")

        -- Trigger Dragonfly stun/knockdown via burst damage > TUNING.DRAGONFLY_STUN
        local stun_dmg = math.floor(((TUNING and TUNING.DRAGONFLY_STUN) or 1250) * 0.6) + 100
        df.components.combat:GetAttacked(p, stun_dmg)
        ctx.step(2)
        df.components.combat:GetAttacked(p, stun_dmg)
        ctx.wait_until(function()
            return df:IsValid() and df.sg ~= nil and (
                df.sg:HasStateTag("grounded")
                or (df.sg.currentstate ~= nil and (
                    df.sg.currentstate.name == "knockdown"
                    or df.sg.currentstate.name == "knockdown_idle"
                ))
            )
        end, 35, "dragonfly burst damage should trigger stunnable knockdown")
        ctx.info("verified dragonfly enrage & stunnable knockdown transitions")

        -- Kill lavae (guard in case enraged Dragonfly AoE / selfdestruct already removed it)
        if lavae ~= nil and lavae:IsValid() and not lavae.components.health:IsDead() then
            ctx.kill(lavae, p)
            ctx.step(4)
        end
        ctx.assert(lavae == nil or not lavae:IsValid() or lavae.components.health:IsDead(), "lavae died")

        ctx.assert(df ~= nil and df:IsValid(), "dragonfly still valid before kill")
        local dfx, _, dfz = df.Transform:GetWorldPosition()
        if not df.components.health:IsDead() then
            ctx.kill(df, p)
        end
        ctx.assert(df.components.health:IsDead(), "dragonfly died")
        -- Note: DoBreakOff may spawn dragon_scales immediately on kill during knockdown,
        -- whereas DropDeathLoot() fires at TimeEvent(29*FRAMES), so both waits need >= 70 ticks.
        wait_loot(ctx, dfx, dfz, 15, "dragon_scales", 70, "dragonfly dragon_scales loot (29*FRAMES)")
        wait_loot(ctx, dfx, dfz, 15, "meat", 80, "dragonfly meat loot (29*FRAMES)")
        local egg_count = count_nearby(dfx, dfz, 15, "lavae_egg")
        ctx.info("verified dragonfly death & dragon_scales/meat drops (lavae_egg=" .. tostring(egg_count) .. ")")

        ctx.clear_area(ax, az, 35)
        ctx.step(2)

        -- Travel from Dragonfly Lava Desert to the real Oasis Desert for Antlion!
        ax, az = ctx.goto_location({
            label = "Oasis Lake Desert — Antlion",
            prefabs = { "oasislake", "antlion_spawner" },
            task_prefixes = { "Lightning Bluff" },
            offset = 14,
        })
        set_pos(p, ax, az)
        ctx.step(3)

        -- Part B: Antlion (peaceful trader -> tribute -> angry combat -> sandspikes -> death)
        if TheWorld.components ~= nil and TheWorld.components.sandstorms ~= nil then
            ctx.wait_until(function()
                return TheWorld.components.sandstorms:IsSandstormActive()
            end, 30, "summer sandstorm should be active before spawning antlion")
        end

        local antlion = ctx.spawn("antlion", 6, 0)
        ctx.step(4)
        ctx.assert(antlion ~= nil and antlion:IsValid(), "antlion stayed valid in dry summer")
        ctx.assert(antlion.components.trader ~= nil and antlion.components.trader.enabled,
            "antlion starts in peaceful trader state")
        ctx.assert(antlion.components.combat == nil, "peaceful antlion has no combat component yet")
        ctx.assert(antlion.components.sinkholespawner ~= nil, "antlion has sinkholespawner component")

        -- Give trinket_1 tribute -> Antlion spits townportaltalisman at 80*FRAMES
        local trinket = ctx.give(p, "trinket_1", 1)
        ctx.assert(antlion.components.trader:AbleToAccept(trinket, p),
            "antlion should accept trinket_1 tribute")
        antlion.components.trader:AcceptGift(p, trinket)
        wait_loot(ctx, ax + 6, az, 14, "townportaltalisman", 115,
            "antlion tribute reward townportaltalisman (80*FRAMES)")
        ctx.info("verified antlion trader trinket tribute & townportaltalisman reward")

        -- Clear tribute reward so we can cleanly assert death loot later
        local rewards = find_nearby(ax + 6, az, 14, "townportaltalisman")
        for i = 1, #rewards do
            safe_remove(rewards[i])
        end

        -- Transition Antlion to angry combat state (SGantlion_angry + antlionbrain)
        antlion:StartCombat(p, "freeze")
        ctx.step(3)
        ctx.assert(antlion.components.combat ~= nil and antlion.components.health ~= nil,
            "angry antlion should gain combat and health components")
        ctx.assert(not antlion.components.trader.enabled, "angry antlion disables trader")

        -- Exercise summonspikes -> spawns sandspike_short/med/tall at 3*FRAMES
        antlion.sg:GoToState("summonspikes", p)
        local spike_prefabs = { "sandspike_short", "sandspike_med", "sandspike_tall" }
        ctx.wait_until(function()
            return count_nearby_any(ax, az, 20, spike_prefabs) > 0
        end, 30, "antlion summonspikes should spawn sandspikes")
        ctx.step(15)
        ctx.info("verified antlion angry stategraph & sandspike attack")

        -- Kill angry Antlion -> drops townportaltalisman at TimeEvent(42*FRAMES)
        local alx, _, alz = antlion.Transform:GetWorldPosition()
        ctx.kill(antlion, p)
        ctx.assert(antlion.components.health:IsDead(), "antlion died")
        wait_loot(ctx, alx, alz, 15, "townportaltalisman", 80,
            "antlion death townportaltalisman loot (42*FRAMES)")
        ctx.info("verified antlion death & townportaltalisman loot drop")

        prep_player(p, false)
        ctx.clear_area(ax, az, 45)
        restore_world(ctx)
    end,
}

--------------------------------------------------------------------------
-- Scene 7: Surface Raid Bosses (Bee Queen, Spider Queen, Leif, Eye/Twins, Lord Fruit Fly)
--------------------------------------------------------------------------
local scene_surface_raid_bosses = {
    id = "02_surface_raid_bosses",
    name = "Surface Raid Bosses: Bee Queen, Spider Queen, Treeguard, Eye/Twins & Lord Fruit Fly",
    shard = "master",
    location = { label = "Gigantic Beehive Meadow", prefabs = { "beequeenhivegrown", "beequeenhive" }, task_prefixes = { "Beeeees!" }, offset = 12 },
    run = function(ctx)
        local TheWorld = G("TheWorld")
        local ax, az = ctx.arena_origin()
        ctx.clear_area(ax, az, 42)

        local p = ctx.player()
        set_pos(p, ax, az)
        prep_player(p, true)

        -- 1. Bee Queen (beeguard minions + honey_trail + hivehat/royal_jelly loot)
        do
            local bq = ctx.spawn("beequeen", 6, 0)
            remember_home(bq)
            ctx.step(2)
            engage_target(bq, p)
            ctx.step(10)

            bq:PushEvent("spawnguards")
            ctx.step(2)
            if bq.sg ~= nil and bq.sg.currentstate ~= nil and bq.sg.currentstate.name ~= "spawnguards" then
                bq.sg:GoToState("spawnguards")
            end
            ctx.wait_until(function()
                return bq:IsValid() and bq.components.commander:GetNumSoldiers() > 0
            end, 60, "beequeen should spawn beeguard minions")

            local guards = bq.components.commander:GetAllSoldiers()
            for i = 1, #guards do
                ctx.track(guards[i])
            end
            ctx.step(15)
            ctx.assert(count_nearby(ax, az, 25, "honey_trail") > 0,
                "beequeen should leave honey_trail during combat")

            local x, _, z = bq.Transform:GetWorldPosition()
            ctx.kill(bq, p)
            wait_loot(ctx, x, z, 15, "hivehat", 65, "beequeen hivehat loot (28*FRAMES)")
            wait_loot(ctx, x, z, 15, "royal_jelly", 20, "beequeen royal_jelly loot")
            ctx.info(string.format("verified beequeen (%d beeguards, honey_trail, hivehat/royal_jelly)", #guards))
            ctx.clear_area(ax, az, 35)
            ctx.step(2)
        end

        -- 2. Spider Queen (spider birth via poop_pre/poop_loop + spidereggsack/spiderhat loot)
        do
            local sq = ctx.spawn("spiderqueen", 6, 0)
            ctx.step(2)
            engage_target(sq, p)
            ctx.step(10)

            local spider_types = { "spider", "spider_warrior", "spider_healer" }
            local before_spiders = count_nearby_any(ax, az, 25, spider_types)
            sq.components.incrementalproducer.toproduce = 1
            sq.sg:GoToState("poop_pre")
            ctx.wait_until(function()
                return count_nearby_any(ax, az, 25, spider_types) > before_spiders
            end, 70, "spiderqueen should birth spider minion")
            ctx.step(8)

            local x, _, z = sq.Transform:GetWorldPosition()
            ctx.kill(sq, p)
            ctx.step(5)
            ctx.assert(sq.components.health:IsDead(), "spiderqueen died")
            wait_loot(ctx, x, z, 12, "spidereggsack", 20, "spiderqueen spidereggsack loot")
            wait_loot(ctx, x, z, 12, "spiderhat", 20, "spiderqueen spiderhat loot")
            ctx.info("verified spiderqueen spider birth & spidereggsack/spiderhat drops")
            ctx.clear_area(ax, az, 35)
            ctx.step(2)
        end

        -- 3. Treeguard (leif)
        do
            local leif = ctx.spawn("leif", 6, 0)
            ctx.step(2)
            engage_target(leif, p)
            ctx.step(16)

            local x, _, z = leif.Transform:GetWorldPosition()
            ctx.kill(leif, p)
            ctx.step(5)
            ctx.assert(leif.components.health:IsDead(), "leif died")
            wait_loot(ctx, x, z, 12, "livinglog", 20, "leif livinglog loot")
            wait_loot(ctx, x, z, 12, "monstermeat", 20, "leif monstermeat loot")
            ctx.info("verified leif (Treeguard) combat & livinglog/monstermeat drops")
            ctx.clear_area(ax, az, 35)
            ctx.step(2)
        end

        -- 4. Eye of Terror + Twins of Terror (night combat, minieyes, death & loot)
        do
            ax, az = ctx.goto_location({
                label = "Terrarium Forest — Eye & Twins of Terror",
                prefabs = { "terrariumchest" },
                task_prefixes = { "Forest hunters" },
                offset = 10,
            })
            set_pos(p, ax, az)
            TheWorld:PushEvent("ms_setphase", "night")
            ctx.step(3)

            local eye = ctx.spawn("eyeofterror", 7, 0)
            remember_home(eye)
            ctx.step(2)
            engage_target(eye, p)
            ctx.step(10)

            eye.sg:GoToState("spawnminieyes")
            ctx.wait_until(function()
                return eye:IsValid() and eye.components.commander:GetNumSoldiers() > 0
            end, 50, "eyeofterror should spawn suspicious peeper minion")
            local minieyes = eye.components.commander:GetAllSoldiers()
            for i = 1, #minieyes do
                ctx.track(minieyes[i])
            end
            ctx.step(10)

            local ex, _, ez = eye.Transform:GetWorldPosition()
            ctx.kill(eye, p)
            wait_loot(ctx, ex, ez, 15, "eyemaskhat", 75, "eyeofterror eyemaskhat loot (36*FRAMES)")
            ctx.info("verified eyeofterror minieye spawn & eyemaskhat drop")
            ctx.clear_area(ax, az, 35)
            ctx.step(2)

            -- Twins of Terror (Retinazor = twinofterror1, Spazmatism = twinofterror2)
            local twin1 = ctx.spawn("twinofterror1", 7, 3)
            local twin2 = ctx.spawn("twinofterror2", 7, -3)
            remember_home(twin1)
            remember_home(twin2)
            ctx.step(2)
            engage_target(twin1, p)
            engage_target(twin2, p)
            ctx.step(20)

            local t1x, _, t1z = twin1.Transform:GetWorldPosition()
            local t2x, _, t2z = twin2.Transform:GetWorldPosition()
            ctx.kill(twin1, p)
            ctx.kill(twin2, p)
            wait_loot(ctx, t1x, t1z, 15, "yellowgem", 75, "twinofterror1 yellowgem loot (36*FRAMES)")
            wait_loot(ctx, t2x, t2z, 15, "greengem", 75, "twinofterror2 greengem loot (36*FRAMES)")
            ctx.info("verified twinofterror1 & twinofterror2 combat & yellowgem/greengem drops")

            TheWorld:PushEvent("ms_setphase", "day")
            ctx.clear_area(ax, az, 35)
            ctx.step(3)
        end

        -- 5. Lord of the Fruit Flies (lordfruitfly)
        do
            local lff = ctx.spawn("lordfruitfly", 6, 0)
            remember_home(lff)
            ctx.step(3)
            engage_target(lff, p)
            ctx.step(16)

            local x, _, z = lff.Transform:GetWorldPosition()
            ctx.kill(lff, p)
            ctx.step(5)
            ctx.assert(lff.components.health:IsDead(), "lordfruitfly died")
            wait_loot(ctx, x, z, 12, "plantmeat", 20, "lordfruitfly plantmeat loot")
            local has_fruit = count_nearby(x, z, 12, "fruitflyfruit")
            ctx.info("verified lordfruitfly combat & plantmeat drop (fruitflyfruit=" .. tostring(has_fruit) .. ")")
        end

        prep_player(p, false)
        ctx.clear_area(ax, az, 42)
        restore_world(ctx)
    end,
}

return {
    scene_seasons_weather,
    scene_hound_waves_varg,
    scene_autumn_bearger,
    scene_winter_deerclops_klaus,
    scene_spring_moose_moslings,
    scene_summer_dragonfly_antlion,
    scene_surface_raid_bosses,
}
