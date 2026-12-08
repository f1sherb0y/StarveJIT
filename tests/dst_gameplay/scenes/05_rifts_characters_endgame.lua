-- 05_rifts_characters_endgame.lua
-- Domain: Lunar & Shadow Rifts, Planar Combat, Mutated Bosses, Frostjaw,
--         Great Depths Worm, Ancient Archive, All 19 Playable Characters + Skill Trees,
--         Stage Play, Terrarium, Kitcoons, Carnival Minigames & 400-Entity GC Stress.

local function safe_remove(inst)
    if inst ~= nil and inst:IsValid() then
        inst:Remove()
    end
end

local function is_connected_player(ent)
    local players = rawget(_G, "AllPlayers")
    if players ~= nil then
        for i = 1, #players do
            if players[i] == ent then
                return true
            end
        end
    end
    return false
end

local function find_nearby_by_prefab(x, z, r, prefab_name)
    local ents = TheSim:FindEntities(x, 0, z, r)
    local found = {}
    for _, e in ipairs(ents) do
        if e:IsValid() and e.prefab == prefab_name then
            found[#found + 1] = e
        end
    end
    return found
end

local function count_nearby_prefabs(x, z, r, prefab_list)
    local wanted = {}
    for _, name in ipairs(prefab_list) do
        wanted[name] = true
    end
    local counts = {}
    local ents = TheSim:FindEntities(x, 0, z, r)
    for _, e in ipairs(ents) do
        if e:IsValid() and wanted[e.prefab] then
            counts[e.prefab] = (counts[e.prefab] or 0) + 1
        end
    end
    return counts
end

local function equip_new(ctx, p, prefab)
    local item = ctx.give(p, prefab, 1)
    ctx.assert(item ~= nil and item:IsValid(), "failed to give " .. prefab)
    p.components.inventory:Equip(item)
    return item
end

local function set_pos_offset(inst, ax, az, dx, dz)
    if inst ~= nil and inst:IsValid() then
        inst.Transform:SetPosition(ax + dx, 0, az + dz)
    end
end

-- Helper to exercise a server-side skilltree activate/deactivate cycle safely
-- on both live connected players (who may already have the skill active) and
-- simulated players (which may not have a client or ThePlayer).
local function test_skilltree_toggle(ctx, p, skill_name, expected_tag, verify_tag_removed)
    local stu = p.components.skilltreeupdater
    ctx.assert(stu ~= nil, p.prefab .. " missing skilltreeupdater")
    ctx.assert(stu:IsValidSkill(skill_name), p.prefab .. " invalid skill: " .. skill_name)

    -- Ensure server branch in SkillTreeUpdater (avoids ThePlayer nil index on dedicated sim)
    local had_userid = p.userid ~= nil
    if not had_userid then
        p.userid = "sim_" .. p.prefab
    end

    stu:SetSkipValidation(true)

    -- Live connected players may already have this skill activated; deactivate first
    -- so we cleanly test ActivateSkill -> DeactivateSkill and restore afterward.
    local was_active = stu:IsActivated(skill_name)
    if was_active then
        stu:DeactivateSkill(skill_name, nil, true)
        ctx.assert(not stu:IsActivated(skill_name), p.prefab .. " failed to pre-deactivate existing skill " .. skill_name)
        ctx.step(1)
    end

    local activated_event = false
    local deactivated_event = false
    local function on_act(_, data)
        if data and data.skill == skill_name then
            activated_event = true
        end
    end
    local function on_deact(_, data)
        if data and data.skill == skill_name then
            deactivated_event = true
        end
    end
    p:ListenForEvent("onactivateskill_server", on_act)
    p:ListenForEvent("ondeactivateskill_server", on_deact)

    -- Pass fromrpc = true so server does not send RPC to a fake userid
    stu:ActivateSkill(skill_name, nil, true)
    ctx.assert(stu:IsActivated(skill_name), p.prefab .. " failed to activate skill " .. skill_name)
    ctx.assert(activated_event, p.prefab .. " did not fire onactivateskill_server for " .. skill_name)
    if expected_tag ~= nil then
        ctx.assert(p:HasTag(expected_tag), p.prefab .. " missing tag '" .. expected_tag .. "' after activating " .. skill_name)
    end

    ctx.step(2)

    stu:DeactivateSkill(skill_name, nil, true)
    ctx.assert(not stu:IsActivated(skill_name), p.prefab .. " failed to deactivate skill " .. skill_name)
    ctx.assert(deactivated_event, p.prefab .. " did not fire ondeactivateskill_server for " .. skill_name)
    if verify_tag_removed and expected_tag ~= nil then
        ctx.assert(not p:HasTag(expected_tag), p.prefab .. " still has tag '" .. expected_tag .. "' after deactivating " .. skill_name)
    end

    p:RemoveEventCallback("onactivateskill_server", on_act)
    p:RemoveEventCallback("ondeactivateskill_server", on_deact)

    -- Restore live player's original skill state if it was already active
    if was_active then
        stu:ActivateSkill(skill_name, nil, true)
    end

    stu:SetSkipValidation(false)
    if not had_userid then
        p.userid = nil
    end
end

local scenes = {
    ---------------------------------------------------------------------------
    -- Scene 1: Lunar Rifts & Planar Combat
    ---------------------------------------------------------------------------
    {
        id = "05_lunar_rifts_planar_combat",
        name = "Lunar Rifts & Planar Combat (Brightshade gear, planardamage/entity/defense)",
        shard = "master",
        location = { label = "Lunar Island — Lunar Rift Frontier", prefabs = { "moon_fissure", "moon_altar_rock_seed" }, task_prefixes = { "MoonIsland_Mine", "MoonIsland_Forest" }, offset = 10, clearance = 2 },
        run = function(ctx)
            local ax, az = ctx.arena_origin()
            local p = ctx.player("wilson")
            set_pos_offset(p, ax, az, 0, 0)
            p.components.health:SetInvincible(false)

            -- Spawn Lunar Rift entities
            local portal = ctx.spawn("lunarrift_portal", 10, 0)
            local crystal = ctx.spawn("lunarrift_crystal_big", 6, 4)
            local grazer = ctx.spawn("lunar_grazer", -4, 3)
            local plant = ctx.spawn("lunarthrall_plant", 2, 0)
            local vine = ctx.spawn("lunarthrall_plant_vine", 3, -2)

            ctx.assert(portal ~= nil and portal.components.riftthralltype ~= nil, "lunarrift_portal missing riftthralltype")
            ctx.assert(crystal ~= nil and crystal.components.workable ~= nil, "lunarrift_crystal_big missing workable")
            ctx.assert(grazer ~= nil and grazer.components.planarentity ~= nil and grazer.components.planardamage ~= nil, "lunar_grazer missing planar components")
            ctx.assert(plant ~= nil and plant.components.planarentity ~= nil and plant.components.planardamage ~= nil, "lunarthrall_plant missing planar components")
            ctx.assert(vine ~= nil and vine.makeweak ~= nil, "lunarthrall_plant_vine missing makeweak")
            -- Weak vine segments gain health, combat & planarentity when initialized via makeweak(headplant)
            vine:makeweak(plant)
            ctx.assert(vine.components.planarentity ~= nil and vine.components.health ~= nil, "lunarthrall_plant_vine missing planarentity/health after makeweak")
            ctx.assert(plant.components.planardamage:GetDamage() > 0, "lunarthrall_plant planardamage should be > 0")
            ctx.assert(grazer.components.planardamage:GetDamage() > 0, "lunar_grazer planardamage should be > 0")

            -- Equip Brightshade gear and verify planar stats + set bonus
            local sword = equip_new(ctx, p, "sword_lunarplant")
            local base_sword_planar = sword.components.planardamage:GetDamage()
            ctx.assert(base_sword_planar > 0, "sword_lunarplant planardamage should be > 0")

            local armor = equip_new(ctx, p, "armor_lunarplant")
            ctx.assert(armor.components.planardefense ~= nil and armor.components.planardefense:GetDefense() > 0, "armor_lunarplant planardefense should be > 0")

            local hat = equip_new(ctx, p, "lunarplanthat")
            ctx.assert(hat.components.planardefense ~= nil and hat.components.planardefense:GetDefense() > 0, "lunarplanthat planardefense should be > 0")

            -- Wearing lunarplanthat activates Brightshade set bonus on sword_lunarplant
            ctx.assert(sword.components.planardamage:GetDamage() > base_sword_planar, "Brightshade setbonus did not boost sword_lunarplant planar damage")

            -- Also verify staff_lunarplant planar damage & equip swap
            local staff = equip_new(ctx, p, "staff_lunarplant")
            ctx.assert(staff.components.planardamage ~= nil and staff.components.planardamage:GetDamage() > 0, "staff_lunarplant planardamage should be > 0")
            p.components.inventory:Equip(sword)

            ctx.step(5)

            -- Verify planardefense absorbs incoming planar attack on player wearing Brightshade armor + hat
            local armor_before = armor.components.armor.condition
            local hp_before = p.components.health.currenthealth
            p.components.combat:GetAttacked(plant, 25, nil, nil, { planar = 15 })
            ctx.assert(p.components.health:IsDead() == false, "player should survive planar hit with Brightshade armor")
            ctx.assert(p.components.health.currenthealth <= hp_before, "player health check after planar attack")
            ctx.assert(armor.components.armor.condition < armor_before, "armor_lunarplant should absorb damage")
            p.components.health:SetPercent(1)
            p.components.health:SetInvincible(true)

            -- Engage lunarthrall_plant and lunar_grazer with planar attacks over ~20 ticks
            local plant_hp0 = plant.components.health.currenthealth
            local grazer_hp0 = grazer.components.health.currenthealth
            plant.components.combat:SetTarget(p)
            grazer.components.combat:SetTarget(p)

            for i = 1, 20 do
                if i % 5 == 1 then
                    if plant:IsValid() and not plant.components.health:IsDead() then
                        set_pos_offset(p, ax, az, 1, 0)
                        p.components.combat:DoAttack(plant, sword, nil, nil, nil, 10)
                    end
                    if grazer:IsValid() and grazer.components.health.currenthealth > 1 then
                        local gx, _, gz = grazer.Transform:GetWorldPosition()
                        p.Transform:SetPosition(gx + 1.5, 0, gz)
                        p.components.combat:DoAttack(grazer, sword, nil, nil, nil, 10)
                    end
                end
                ctx.step(1)
            end

            ctx.assert(plant:IsValid() and plant.components.health.currenthealth < plant_hp0, "lunarthrall_plant did not take planar damage")
            ctx.assert(grazer:IsValid() and grazer.components.health.currenthealth < grazer_hp0, "lunar_grazer did not take planar damage")

            -- Kill lunarthrall_plant (drops lunarplant_husk) and destroy crystal (drops purebrilliance)
            ctx.kill(plant, p)
            if crystal:IsValid() and crystal.components.workable ~= nil then
                crystal.components.workable:Destroy(p)
            end
            ctx.step(10)

            local loot = count_nearby_prefabs(ax, az, 20, { "purebrilliance", "lunarplant_husk" })
            ctx.assert((loot.lunarplant_husk or 0) >= 1, "expected lunarplant_husk loot from lunarthrall_plant")
            ctx.assert((loot.purebrilliance or 0) >= 1, "expected purebrilliance loot from lunarrift_crystal_big")
            ctx.info(string.format("Lunar rift combat OK: husks=%d purebrilliance=%d grazer_hp=%.1f",
                loot.lunarplant_husk or 0, loot.purebrilliance or 0, grazer.components.health.currenthealth))

            safe_remove(portal)
            safe_remove(grazer)
            safe_remove(vine)
            ctx.clear_area(ax, az, 25)
        end,
    },

    ---------------------------------------------------------------------------
    -- Scene 2: Shadow Rifts & Voidcraft Ink Blights
    ---------------------------------------------------------------------------
    {
        id = "05_shadow_rifts_voidcraft",
        name = "Shadow Rifts & Voidcraft (all 3 Ink Blights + Fused Shadeling)",
        shard = "caves",
        location = { label = "Ancient Ruins — Shadow Rift Zone", prefabs = { "ruins_statue_head", "chessjunk1", "ancient_altar_broken" }, task_prefixes = { "Sacred", "Military" }, offset = 10, clearance = 2 },
        run = function(ctx)
            local ax, az = ctx.arena_origin()
            local p = ctx.player("wilson")
            set_pos_offset(p, ax, az, 0, 0)
            p.components.health:SetInvincible(true)

            -- Spawn Shadow Rift portal, Fused Shadeling, and all 3 Ink Blights
            local portal = ctx.spawn("shadowrift_portal", 10, 0)
            local shadeling = ctx.spawn("fused_shadeling", -3, 2)
            local hands = ctx.spawn("shadowthrall_hands", 3, 2)
            local horns = ctx.spawn("shadowthrall_horns", 3, -2)
            local wings = ctx.spawn("shadowthrall_wings", -2, -3)

            ctx.assert(portal ~= nil and portal.components.riftthralltype ~= nil, "shadowrift_portal missing riftthralltype")
            ctx.assert(shadeling ~= nil and shadeling.components.health ~= nil, "fused_shadeling missing health")

            local thralls = { hands, horns, wings }
            for _, t in ipairs(thralls) do
                ctx.assert(t ~= nil and t:IsValid(), "shadowthrall failed to spawn")
                ctx.assert(t.components.planarentity ~= nil, t.prefab .. " missing planarentity")
                ctx.assert(t.components.planardamage ~= nil, t.prefab .. " missing planardamage")
                ctx.assert(t.components.health ~= nil and t.components.combat ~= nil, t.prefab .. " missing health/combat")
            end

            -- Equip Voidcraft gear & verify planar stats
            local scythe = equip_new(ctx, p, "voidcloth_scythe")
            local base_scythe_planar = scythe.components.planardamage:GetDamage()
            ctx.assert(base_scythe_planar > 0, "voidcloth_scythe planardamage should be > 0")

            local armor = equip_new(ctx, p, "armor_voidcloth")
            ctx.assert(armor.components.planardefense ~= nil and armor.components.planardefense:GetDefense() > 0, "armor_voidcloth planardefense should be > 0")

            local hat = equip_new(ctx, p, "voidclothhat")
            ctx.assert(hat.components.planardefense ~= nil and hat.components.planardefense:GetDefense() > 0, "voidclothhat planardefense should be > 0")
            ctx.assert(scythe.components.planardamage:GetDamage() > base_scythe_planar, "Voidcraft setbonus did not boost voidcloth_scythe planar damage")

            -- Also verify voidcloth_umbrella equips cleanly with raindome & shadowlevel
            local umbrella = equip_new(ctx, p, "voidcloth_umbrella")
            ctx.assert(umbrella.components.raindome ~= nil and umbrella.components.shadowlevel ~= nil, "voidcloth_umbrella missing raindome/shadowlevel")
            p.components.inventory:Equip(scythe)

            -- Record initial health and engage combat across all 3 thralls + shadeling
            local init_hp = {}
            for _, t in ipairs(thralls) do
                init_hp[t] = t.components.health.currenthealth
                t.components.combat:SetTarget(p)
            end
            shadeling.components.combat:SetTarget(p)

            for i = 1, 20 do
                if i % 4 == 1 then
                    for _, t in ipairs(thralls) do
                        if t:IsValid() and not t.components.health:IsDead() then
                            local tx, _, tz = t.Transform:GetWorldPosition()
                            p.Transform:SetPosition(tx + 1.5, 0, tz)
                            p.components.combat:DoAttack(t, scythe, nil, nil, nil, 10)
                        end
                    end
                end
                ctx.step(1)
            end

            for _, t in ipairs(thralls) do
                ctx.assert(t:IsValid() and t.components.health.currenthealth < init_hp[t],
                    t.prefab .. " did not take Voidcraft planar damage")
            end

            -- Defeat all 3 Ink Blights and Fused Shadeling
            -- (SGshadowthrall_hands/horns/wings drop loot at FrameEvent 53 / 44 / 33)
            for _, t in ipairs(thralls) do
                ctx.kill(t, p)
            end
            if shadeling:IsValid() and not shadeling.components.health:IsDead() then
                ctx.kill(shadeling, p)
            end

            ctx.wait_until(function()
                local drops = count_nearby_prefabs(ax, az, 30, { "voidcloth", "horrorfuel" })
                return (drops.voidcloth or 0) >= 3 and (drops.horrorfuel or 0) >= 2
            end, 90, "Ink Blights voidcloth & horrorfuel loot drop")

            local loot = count_nearby_prefabs(ax, az, 30, { "voidcloth", "horrorfuel" })
            ctx.assert((loot.voidcloth or 0) >= 3, "expected voidcloth loot from Ink Blights")
            ctx.assert((loot.horrorfuel or 0) >= 2, "expected horrorfuel loot from Ink Blights / Fused Shadeling")
            ctx.info(string.format("Shadow rift combat OK: voidcloth=%d horrorfuel=%d",
                loot.voidcloth or 0, loot.horrorfuel or 0))

            safe_remove(portal)
            ctx.clear_area(ax, az, 30)
        end,
    },

    ---------------------------------------------------------------------------
    -- Scene 3: Wagstaff Lunar-Mutated Rift Bosses
    ---------------------------------------------------------------------------
    {
        id = "05_mutated_rift_bosses",
        name = "Wagstaff Lunar-Mutated Rift Bosses (Mutated Deerclops, Bearger, Warg)",
        shard = "master",
        location = { label = "Badlands — Lunar Rift Outbreak", prefabs = { "dragonfly_spawner", "houndmound" }, task_prefixes = { "Badlands" }, offset = 18 },
        run = function(ctx)
            local ax, az = ctx.arena_origin()
            local p = ctx.player("wilson")
            set_pos_offset(p, ax, az, 0, 0)
            p.components.health:SetInvincible(true)

            local sword = equip_new(ctx, p, "sword_lunarplant")
            equip_new(ctx, p, "armor_lunarplant")
            equip_new(ctx, p, "lunarplanthat")

            -- Exercise all 3 Lunar-Mutated Rift Bosses
            local bosses = {
                { prefab = "mutateddeerclops", wait_loot = 60, extra_loot = "ice" },
                { prefab = "mutatedbearger",   wait_loot = 90, extra_loot = "spoiled_food" },
                { prefab = "mutatedwarg",      wait_loot = 60, extra_loot = "moonglass" },
            }

            for _, spec in ipairs(bosses) do
                set_pos_offset(p, ax, az, 0, 0)
                local boss = ctx.spawn(spec.prefab, 4, 0)
                ctx.assert(boss ~= nil and boss:IsValid(), "failed to spawn " .. spec.prefab)
                ctx.assert(boss.components.health ~= nil and boss.components.combat ~= nil, spec.prefab .. " missing health/combat")
                ctx.assert(boss.components.planarentity ~= nil, spec.prefab .. " missing planarentity")

                local hp0 = boss.components.health.currenthealth
                boss.components.combat:SetTarget(p)

                -- Engage combat & let special attacks tick 20 ticks
                for i = 1, 20 do
                    if i % 5 == 1 and boss:IsValid() and not boss.components.health:IsDead() then
                        local bx, _, bz = boss.Transform:GetWorldPosition()
                        p.Transform:SetPosition(bx + 2.5, 0, bz)
                        p.components.combat:DoAttack(boss, sword, nil, nil, nil, 12)
                    end
                    ctx.step(1)
                end

                ctx.assert(boss:IsValid() and boss.components.health.currenthealth < hp0,
                    spec.prefab .. " did not take combat damage")

                -- Defeat boss and wait for death animation + DropDeathLoot()
                ctx.kill(boss, p)
                ctx.wait_until(function()
                    local drops = count_nearby_prefabs(ax, az, 25, { "purebrilliance" })
                    return (drops.purebrilliance or 0) >= 1
                end, spec.wait_loot, spec.prefab .. " purebrilliance loot drop")

                local drops = count_nearby_prefabs(ax, az, 25, { "purebrilliance", spec.extra_loot })
                ctx.assert((drops.purebrilliance or 0) >= 1, spec.prefab .. " did not drop purebrilliance")
                ctx.info(string.format("%s defeated: purebrilliance=%d %s=%d",
                    spec.prefab, drops.purebrilliance or 0, spec.extra_loot, drops[spec.extra_loot] or 0))

                -- Clean up corpse, summoned hounds/ice spikes, and drops before next boss
                ctx.clear_area(ax, az, 35)
                ctx.step(2)
            end

            -- Also verify Wagstaff Spark Ark / Security Pulse Cage prefabs (empty & full)
            local cage_empty = ctx.spawn("security_pulse_cage", 2, 2)
            local cage_full = ctx.spawn("security_pulse_cage_full", -2, 2)
            ctx.assert(cage_empty ~= nil and cage_empty.components.inventoryitem ~= nil, "security_pulse_cage invalid")
            ctx.assert(cage_full ~= nil and cage_full.components.inventoryitem ~= nil, "security_pulse_cage_full invalid")
            ctx.step(5)
            safe_remove(cage_empty)
            safe_remove(cage_full)
        end,
    },

    ---------------------------------------------------------------------------
    -- Scene 4A (Caves): Ancient Archive & Great Depths Worm
    ---------------------------------------------------------------------------
    {
        id = "05_archive_and_worm_boss",
        name = "Ancient Archive (Centipede + Orchestrina) & Great Depths Worm",
        shard = "caves",
        location = { label = "Ancient Archive — Orchestrina Hall", prefabs = { "archive_orchestrina_main", "archive_switch", "archive_lockbox_dispencer" }, task_prefixes = { "ArchiveMaze" }, offset = 10, clearance = 2 },
        run = function(ctx)
            local ax, az = ctx.arena_origin()
            local p = ctx.player("wilson")
            set_pos_offset(p, ax, az, 0, 0)
            p.components.health:SetInvincible(true)

            -- Part A: Ancient Archive (archive_centipede & archive_orchestrina_main)
            local centipede = ctx.spawn("archive_centipede", 4, 2)
            ctx.assert(centipede ~= nil and centipede.components.health ~= nil and centipede.components.combat ~= nil,
                "archive_centipede missing health/combat")
            centipede.components.combat:SetTarget(p)
            ctx.step(15)
            ctx.kill(centipede, p)
            ctx.step(5)

            -- In the real Caves shard, the Ancient Archive starts unpowered until
            -- archivemanager:SwitchPowerOn(true) energizes it (just like slotting
            -- an Iridescent Gem into archive_switch). Energize it so the entire
            -- Archive lights up and archive_orchestrina_main activates!
            local archive_mgr = TheWorld.components ~= nil and TheWorld.components.archivemanager or nil
            local prev_archive_power = archive_mgr ~= nil and archive_mgr:GetPowerSetting() or nil
            if archive_mgr ~= nil and not prev_archive_power then
                archive_mgr:SwitchPowerOn(true)
                ctx.step(3)
                ctx.assert(archive_mgr:GetPowerSetting() == true, "archivemanager should be powered on")
            end

            local orch = ctx.spawn("archive_orchestrina_main", -5, -4)
            ctx.assert(orch ~= nil and orch.status == "off", "archive_orchestrina_main should start status == 'off'")
            local lockbox = ctx.spawn("archive_lockbox", -5, -4)
            ctx.assert(lockbox ~= nil and lockbox:HasTag("archive_lockbox"), "archive_lockbox invalid")

            -- Orchestrina checks for lockbox every 0.10s (3 ticks)
            ctx.wait_until(function()
                return orch:IsValid() and orch.status == "on"
            end, 25, "archive_orchestrina_main activation by archive_lockbox")
            ctx.info("Ancient Archive OK: archive energized, centipede defeated & orchestrina activated")

            safe_remove(lockbox)
            safe_remove(orch)
            if archive_mgr ~= nil and prev_archive_power == false then
                archive_mgr:SwitchPowerOn(false)
            end
            ctx.clear_area(ax, az, 30)

            -- Travel to real Depths Worm caverns for Great Depths Worm!
            ax, az = ctx.goto_location({
                label = "Depths Worm Caverns — Great Depths Worm",
                prefabs = { "worm", "flower_cave" },
                task_prefixes = { "MudLights", "MudCave", "MudWorld" },
                offset = 10,
                clearance = 2,
            })
            set_pos_offset(p, ax, az, 0, 0)

            -- Part B: Great Depths Worm (worm_boss) multi-segment emergence, combat & defeat
            local worm = ctx.spawn("worm_boss", 5, 0)
            ctx.assert(worm ~= nil and worm.components.health ~= nil and worm.components.updatelooper ~= nil,
                "worm_boss missing health/updatelooper")
            worm.components.combat:SetTarget(p)

            -- Tick 35 ticks so updatelooper creates chunks, dirt mounds & worm_boss_segment/head
            ctx.step(35)
            ctx.assert(worm:IsValid() and worm.chunks ~= nil and #worm.chunks >= 1,
                "worm_boss did not create any chunks on update")

            local worm_hp0 = worm.components.health.currenthealth
            worm.components.health:DoDelta(-500, false, "test", true, p, true)
            ctx.assert(worm.components.health.currenthealth < worm_hp0, "worm_boss did not take damage")

            ctx.kill(worm, p)
            ctx.assert(not worm:IsValid() or worm.components.health:IsDead(), "worm_boss should be dead after kill")
            ctx.step(20)
            ctx.info(string.format("Great Depths Worm OK: chunks=%d", worm:IsValid() and #worm.chunks or 0))
            safe_remove(worm)
            ctx.clear_area(ax, az, 30)
        end,
    },

    ---------------------------------------------------------------------------
    -- Scene 4B (Master Surface): Frostjaw Ocean Ice Combat & Fish Trade
    ---------------------------------------------------------------------------
    {
        id = "05_frostjaw_ocean_ice",
        name = "Frostjaw (Sharkboi) Ocean Ice Combat & Oceanfish Trade",
        shard = "master",
        location = { label = "Northern Ocean Ice Coast", prefabs = { "walrus_camp", "hermitcrab" }, task_prefixes = { "MoonIsland_Beach", "Great Plains" }, offset = 10, clearance = 2 },
        run = function(ctx)
            local ax, az = ctx.arena_origin()
            local p = ctx.player("wilson")
            set_pos_offset(p, ax, az, 0, 0)
            p.components.health:SetInvincible(true)

            local sword = equip_new(ctx, p, "sword_lunarplant")

            -- Frostjaw (sharkboi) combat, defeat-to-trader transition & oceanfish trade
            local sharkboi = ctx.spawn("sharkboi", 4, 0)
            ctx.assert(sharkboi ~= nil and sharkboi.components.health ~= nil, "sharkboi failed to spawn")
            ctx.assert_eq(sharkboi.components.health.minhealth, 1, "sharkboi should have minhealth == 1")

            sharkboi.components.combat:SetTarget(p)
            for i = 1, 15 do
                if i % 5 == 1 and sharkboi:IsValid() then
                    local sx, _, sz = sharkboi.Transform:GetWorldPosition()
                    p.Transform:SetPosition(sx + 2, 0, sz)
                    p.components.combat:DoAttack(sharkboi, sword, nil, nil, nil, 12)
                end
                ctx.step(1)
            end

            -- Reduce Frostjaw to minhealth (1) to trigger defeated -> trader transition
            sharkboi.components.health:DoDelta(-99999, false, "test", true, p, true)
            ctx.assert_eq(sharkboi.components.health.currenthealth, 1, "sharkboi should stop at minhealth 1")

            -- Wait until defeat_pst calls MakeTrader() AND exits its "busy" state into idle
            ctx.wait_until(function()
                return sharkboi:IsValid()
                    and sharkboi.components.trader ~= nil
                    and (sharkboi.sg == nil or not sharkboi.sg:HasStateTag("busy"))
            end, 260, "sharkboi defeated -> idle trader ready")

            -- Give heavy medium oceanfish (oceanfish_medium_3_inv: weight_min 246.77 >= 150)
            local fish = ctx.give(p, "oceanfish_medium_3_inv", 1)
            ctx.assert(fish ~= nil and fish:HasTag("oceanfish"), "oceanfish_medium_3_inv invalid")
            ctx.assert(fish.components.weighable ~= nil and fish.components.weighable:GetWeight() >= 150,
                "oceanfish_medium_3_inv weight should be >= 150")

            local stock_before = sharkboi.stock
            local accepted = sharkboi.components.trader:AcceptGift(p, fish)
            ctx.assert(accepted, "sharkboi trader refused valid heavy oceanfish")
            ctx.step(35)
            ctx.assert(sharkboi.pendingreward ~= nil or (sharkboi.stock ~= nil and sharkboi.stock < stock_before),
                "sharkboi trade did not register reward or decrement stock")
            ctx.info(string.format("Frostjaw OK: stock %d -> %d", stock_before or -1, sharkboi.stock or -1))
            safe_remove(sharkboi)
            ctx.clear_area(ax, az, 20)
        end,
    },

    ---------------------------------------------------------------------------
    -- Scene 5: All 19 Playable Characters + Perks + Skill Trees
    ---------------------------------------------------------------------------
    {
        id = "05_all_19_characters_perks",
        name = "All 19 Playable DST Characters, Unique Perks & Skill Trees",
        shard = "master",
        location = { label = "Florid Postern — All 19 Survivors", prefabs = { "multiplayer_portal", "multiplayer_portal_moonrock" }, offset = 10 },
        run = function(ctx)
            local ax, az = ctx.arena_origin()
            local verified = 0

            local char_specs = {
                {
                    prefab = "wilson",
                    check = function(p)
                        ctx.assert(p.components.beard ~= nil, "wilson missing beard")
                        test_skilltree_toggle(ctx, p, "wilson_alchemy_1", nil)
                    end,
                },
                {
                    prefab = "willow",
                    check = function(p)
                        ctx.assert(p.components.fuelmaster ~= nil, "willow missing fuelmaster")
                        local lighter = ctx.give(p, "lighter", 1)
                        local bernie = ctx.give(p, "bernie_inactive", 1)
                        ctx.assert(lighter ~= nil and bernie ~= nil, "willow failed to receive lighter/bernie_inactive")
                        test_skilltree_toggle(ctx, p, "willow_controlled_burn_1", "controlled_burner")
                    end,
                },
                {
                    prefab = "wolfgang",
                    check = function(p)
                        ctx.assert(p.components.mightiness ~= nil, "wolfgang missing mightiness")
                        p.components.mightiness:DoDelta(60, true)
                        ctx.assert(p.components.mightiness:IsMighty(), "wolfgang should become mighty after DoDelta(60)")
                        test_skilltree_toggle(ctx, p, "wolfgang_critwork_1", nil)
                    end,
                },
                {
                    prefab = "wendy",
                    check = function(p)
                        ctx.assert(p.components.ghostlybond ~= nil, "wendy missing ghostlybond")
                        local flower = ctx.give(p, "abigail_flower", 1)
                        ctx.assert(flower ~= nil and flower:IsValid(), "wendy failed to receive abigail_flower")
                    end,
                },
                {
                    prefab = "wx78",
                    check = function(p)
                        local umo = p.components.upgrademoduleowner
                        ctx.assert(umo ~= nil, "wx78 missing upgrademoduleowner")
                        umo:SetChargeLevel(6)
                        local mod = SpawnPrefab("wx78module_maxhealth")
                        ctx.assert(mod ~= nil and mod.components.upgrademodule ~= nil, "wx78module_maxhealth invalid")
                        ctx.track(mod)
                        local bartype = mod.components.upgrademodule:GetType()
                        umo:PushModule(bartype, mod)
                        ctx.assert(umo:GetUsedSlotCount(bartype) > 0, "wx78 PushModule did not occupy circuit slots")
                        if is_connected_player(p) then
                            umo:PopAllModules(bartype)
                        end
                    end,
                },
                {
                    prefab = "wickerbottom",
                    check = function(p)
                        ctx.assert(p.components.reader ~= nil, "wickerbottom missing reader")
                        local book = ctx.give(p, "book_birds", 1)
                        ctx.assert(book ~= nil and book.components.book ~= nil, "book_birds invalid")
                    end,
                },
                {
                    prefab = "woodie",
                    check = function(p)
                        ctx.assert(p.components.wereness ~= nil, "woodie missing wereness")
                        p.components.wereness:SetPercent(0.5)
                        ctx.assert(math.abs(p.components.wereness:GetPercent() - 0.5) < 0.05, "woodie wereness SetPercent failed")
                        local lucy = ctx.give(p, "lucy", 1)
                        ctx.assert(lucy ~= nil and lucy:IsValid(), "woodie failed to receive lucy")
                        test_skilltree_toggle(ctx, p, "woodie_curse_weremeter_1", nil)
                    end,
                },
                {
                    prefab = "wes",
                    check = function(p)
                        ctx.assert(p.components.efficientuser ~= nil and p.components.houndedtarget ~= nil, "wes missing efficientuser/houndedtarget")
                        local balloons = ctx.give(p, "balloons_empty", 1)
                        ctx.assert(balloons ~= nil and balloons:IsValid(), "wes failed to receive balloons_empty")
                    end,
                },
                {
                    prefab = "waxwell",
                    check = function(p)
                        ctx.assert(p.components.petleash ~= nil and p.components.magician ~= nil, "waxwell missing petleash/magician")
                        local journal = ctx.give(p, "waxwelljournal", 1)
                        ctx.assert(journal ~= nil and journal:IsValid(), "waxwell failed to receive waxwelljournal")
                    end,
                },
                {
                    prefab = "wathgrithr",
                    check = function(p)
                        ctx.assert(p.components.singinginspiration ~= nil and p.components.battleborn ~= nil, "wathgrithr missing singinginspiration/battleborn")
                        p.components.singinginspiration:DoDelta(50)
                        ctx.assert(p.components.singinginspiration:GetPercent() > 0, "wathgrithr inspiration did not increase")
                        local song = ctx.give(p, "battlesong_durability", 1)
                        ctx.assert(song ~= nil and song:IsValid(), "wathgrithr failed to receive battlesong_durability")
                        test_skilltree_toggle(ctx, p, "wathgrithr_arsenal_spear_1", nil)
                    end,
                },
                {
                    prefab = "webber",
                    check = function(p)
                        ctx.assert(p.components.beard ~= nil and p:HasTag("spiderwhisperer"), "webber missing beard/spiderwhisperer")
                        local hat = equip_new(ctx, p, "spiderhat")
                        ctx.assert(hat ~= nil and hat:IsValid(), "webber failed to equip spiderhat")
                    end,
                },
                {
                    prefab = "winona",
                    check = function(p)
                        ctx.assert(p:HasTag("handyperson"), "winona missing handyperson tag")
                        local cat = ctx.spawn("winona_catapult", 3, 0)
                        local bat = ctx.spawn("winona_battery_low", 5, 0)
                        ctx.assert(cat ~= nil and cat:IsValid() and bat ~= nil and bat:IsValid(), "winona structures failed to spawn")
                        ctx.step(2)
                        safe_remove(cat)
                        safe_remove(bat)
                    end,
                },
                {
                    prefab = "warly",
                    check = function(p)
                        ctx.assert(p.components.foodmemory ~= nil, "warly missing foodmemory")
                        p.components.foodmemory:RememberFood("meatballs")
                        ctx.assert_eq(p.components.foodmemory:GetMemoryCount("meatballs"), 1, "warly foodmemory RememberFood failed")
                        local pot = ctx.give(p, "portablecookpot_item", 1)
                        ctx.assert(pot ~= nil and pot:IsValid(), "warly failed to receive portablecookpot_item")
                    end,
                },
                {
                    prefab = "wortox",
                    check = function(p)
                        ctx.assert(p.components.souleater ~= nil, "wortox missing souleater")
                        -- Hunger:DoDelta returns early while health:IsInvincible() is true
                        local was_invincible = p.components.health:IsInvincible()
                        p.components.health:SetInvincible(false)
                        p.components.hunger:DoDelta(-30)
                        local h_before = p.components.hunger.current
                        local soul = ctx.give(p, "wortox_soul", 1)
                        ctx.assert(soul ~= nil and soul:IsValid(), "wortox failed to receive wortox_soul")
                        p.components.souleater:EatSoul(soul)
                        local h_after = p.components.hunger.current
                        p.components.health:SetInvincible(was_invincible)
                        ctx.assert(h_after > h_before, "wortox EatSoul did not restore hunger")
                    end,
                },
                {
                    prefab = "wormwood",
                    check = function(p)
                        ctx.assert(p.components.bloomness ~= nil, "wormwood missing bloomness")
                        p.components.bloomness:SetLevel(2)
                        ctx.assert_eq(p.components.bloomness:GetLevel(), 2, "wormwood bloomness SetLevel(2) failed")
                        test_skilltree_toggle(ctx, p, "wormwood_identify_plants2", "farmplantidentifier", true)
                    end,
                },
                {
                    prefab = "wurt",
                    check = function(p)
                        ctx.assert(p.components.itemaffinity ~= nil and p:HasTag("merm_builder") and p:HasTag("playermerm"),
                            "wurt missing itemaffinity/merm_builder/playermerm")
                        local king = ctx.spawn("mermking", 4, 0)
                        ctx.assert(king ~= nil and king:IsValid(), "mermking failed to spawn")
                        ctx.step(2)
                        safe_remove(king)
                    end,
                },
                {
                    prefab = "walter",
                    check = function(p)
                        ctx.assert(p.components.storyteller ~= nil and p.components.wobycourier ~= nil, "walter missing storyteller/wobycourier")
                        local sling = ctx.give(p, "slingshot", 1)
                        ctx.assert(sling ~= nil and sling:IsValid(), "walter failed to receive slingshot")
                        local woby = ctx.spawn("wobysmall", 2, 1)
                        ctx.assert(woby ~= nil and woby:IsValid(), "wobysmall failed to spawn")
                        ctx.step(2)
                        safe_remove(woby)
                    end,
                },
                {
                    prefab = "wanda",
                    check = function(p)
                        ctx.assert(p.components.oldager ~= nil, "wanda missing oldager")
                        ctx.assert(p.components.oldager:GetCurrentYearPercent() ~= nil, "wanda oldager GetCurrentYearPercent nil")
                        local heal_watch = ctx.give(p, "pocketwatch_heal", 1)
                        local weap_watch = ctx.give(p, "pocketwatch_weapon", 1)
                        ctx.assert(heal_watch ~= nil and weap_watch ~= nil, "wanda failed to receive pocketwatches")
                    end,
                },
                {
                    prefab = "wonkey",
                    check = function(p)
                        ctx.assert(p:HasTag("wonkey") and p:HasTag("monkey"), "wonkey missing wonkey/monkey tags")
                        ctx.assert(p.components.locomotor ~= nil, "wonkey missing locomotor")
                        local hat = ctx.give(p, "monkey_smallhat", 1)
                        ctx.assert(hat ~= nil and hat:IsValid(), "wonkey failed to receive monkey_smallhat")
                    end,
                },
            }

            ctx.assert_eq(#char_specs, 19, "expected all 19 playable characters")

            for _, spec in ipairs(char_specs) do
                local p = ctx.player(spec.prefab)
                ctx.assert(p ~= nil and p:IsValid() and p.prefab == spec.prefab, "failed to spawn character " .. spec.prefab)
                set_pos_offset(p, ax, az, 0, 0)
                ctx.step(3)
                spec.check(p)
                verified = verified + 1
                if not is_connected_player(p) then
                    safe_remove(p)
                end
                ctx.step(1)
            end

            ctx.assert_eq(verified, 19, "all 19 playable characters should pass perk checks")
            ctx.info("All 19 playable characters + 6 skill trees verified cleanly")
            ctx.clear_area(ax, az, 15)
        end,
    },

    ---------------------------------------------------------------------------
    -- Scene 6: Stage Play, Terrarium, Catcoon/Kitcoon & Carnival Minigames
    ---------------------------------------------------------------------------
    {
        id = "05_stage_play_terrarium_events",
        name = "Stage Play, Terrarium, Kitcoons & Carnival Minigames",
        shard = "master",
        location = { label = "Charlie's Stage & Terrarium", prefabs = { "charlie_stage_post", "terrariumchest" }, offset = 8 },
        run = function(ctx)
            local ax, az = ctx.arena_origin()
            local p = ctx.player("wilson")
            set_pos_offset(p, ax, az, 0, 1)

            -- 1. Charlie Stage Play + playbill + sewing mannequins
            local stage = ctx.spawn("charlie_stage_post", 0, 0)
            ctx.assert(stage ~= nil and stage.components.stageactingprop ~= nil, "charlie_stage_post missing stageactingprop")
            ctx.step(3) -- let DoTaskInTime(0, setup) spawn lecturn, playbill_the_doll, and stageushers

            local playbill = ctx.spawn("playbill_the_doll", 2, 1)
            ctx.assert(playbill ~= nil and playbill:HasTag("playbill"), "playbill_the_doll invalid")

            local man1 = ctx.spawn("sewing_mannequin", -2, 1)
            local man2 = ctx.spawn("sewing_mannequin", 2, -1)
            ctx.assert(man1 ~= nil and man1.components.stageactor ~= nil and man1.components.inventory ~= nil, "sewing_mannequin invalid")
            ctx.assert(man2 ~= nil and man2.components.stageactor ~= nil, "second sewing_mannequin invalid")

            local m_hat = ctx.spawn("strawhat", -2, 1)
            local m_body = ctx.spawn("armorwood", -2, 1)
            man1.components.inventory:Equip(m_hat)
            man1.components.inventory:Equip(m_body)
            ctx.assert(man1.components.inventory:GetEquippedItem(EQUIPSLOTS.HEAD) == m_hat, "mannequin failed to equip hat")

            local started = stage.components.stageactingprop:DoPerformance(p)
            ctx.step(15)
            -- Only clear if performance has not already ended/aborted (EndPerformance clears .cast to nil)
            if started and stage:IsValid() and stage.components.stageactingprop ~= nil
                and stage.components.stageactingprop.cast ~= nil
            then
                stage.components.stageactingprop:ClearPerformance(p)
            end

            -- 2. Terrarium activation & deactivation
            local terrarium = ctx.spawn("terrarium", -6, 0)
            ctx.assert(terrarium ~= nil and terrarium.components.activatable ~= nil, "terrarium missing activatable")
            if terrarium.components.activatable.inactive then
                terrarium.components.activatable:DoActivate(p)
                ctx.assert(terrarium.is_on == true, "terrarium did not turn on after DoActivate")
                ctx.step(10)
                if terrarium.components.activatable.inactive then
                    terrarium.components.activatable:DoActivate(p)
                end
            end

            -- 3. Catcoon & Kitcoon
            local catcoon = ctx.spawn("catcoon", 6, 4)
            local kitcoon = ctx.spawn("kitcoon_forest", 5, 5)
            ctx.assert(catcoon ~= nil and catcoon.components.health ~= nil, "catcoon invalid")
            ctx.assert(kitcoon ~= nil and kitcoon.components.kitcoon ~= nil, "kitcoon_forest missing kitcoon component")
            ctx.step(10)

            -- 4. Carnival Plaza & 3 Carnival Minigames
            local plaza = ctx.spawn("carnival_plaza", -10, 6)
            ctx.assert(plaza ~= nil and plaza.components.carnivaldecorranker ~= nil, "carnival_plaza invalid")

            local game_specs = {
                { prefab = "carnivalgame_feedchicks_station", dx = 10,  dz = -8 },
                { prefab = "carnivalgame_memory_station",     dx = -10, dz = -8 },
                { prefab = "carnivalgame_shooting_station",   dx = 10,  dz = 8  },
            }
            local stations = {}
            for _, g in ipairs(game_specs) do
                local st = ctx.spawn(g.prefab, g.dx, g.dz)
                ctx.assert(st ~= nil and st.components.minigame ~= nil and st.components.objectspawner ~= nil,
                    g.prefab .. " missing minigame/objectspawner")
                -- Trigger OnBuilt so the station spawns its nests / cards / shooting targets
                st:PushEvent("onbuilt", { rot = 0 })
                ctx.assert(#st.components.objectspawner.objects > 0, g.prefab .. " OnBuilt did not spawn game props")
                st.components.minigame:Activate()
                ctx.assert(st.components.minigame:IsActive(), g.prefab .. " failed to activate minigame")
                stations[#stations + 1] = st
            end

            ctx.step(15)

            -- Clean deactivation & removal verification
            for _, st in ipairs(stations) do
                if st:IsValid() then
                    if st.components.minigame:IsActive() then
                        st.components.minigame:Deactivate()
                    end
                    st:Remove()
                end
                ctx.assert(not st:IsValid(), "carnival station still valid after Remove()")
            end

            local props = { stage, playbill, man1, man2, terrarium, catcoon, kitcoon, plaza }
            for _, e in ipairs(props) do
                safe_remove(e)
                ctx.assert(not e:IsValid(), "event prop still valid after Remove()")
            end
            ctx.step(3)
            ctx.clear_area(ax, az, 35)
            ctx.info("Stage play, Terrarium, Catcoon/Kitcoon & 3 Carnival minigames ticked & cleaned up")
        end,
    },

    ---------------------------------------------------------------------------
    -- Scene 7: 400-Entity Live Mixed Ecosystem Combat & GC Stress
    ---------------------------------------------------------------------------
    {
        id = "05_combat_gc_stress_500",
        name = "400-Entity Mixed Ecosystem Combat, Fire/Freeze & Full GC Stress",
        shard = "master",
        location = { label = "Marsh / Swamp Battleground", prefabs = { "mermhouse", "pond_mos" }, task_prefixes = { "Squeltch" }, offset = 12 },
        run = function(ctx)
            local ax, az = ctx.arena_origin()
            local STRESS_TAG = "starvejit_stress_tag"
            local PULSE_TAG = "starvejit_pulse_tag"

            local plan = {
                { prefab = "pigman",             count = 60, rmin = 5,  rmax = 20 },
                { prefab = "spider",             count = 70, rmin = 5,  rmax = 20 },
                { prefab = "hound",              count = 50, rmin = 6,  rmax = 22 },
                { prefab = "bee",                count = 60, rmin = 4,  rmax = 20 },
                { prefab = "butterfly",          count = 60, rmin = 4,  rmax = 20 },
                { prefab = "rabbit",             count = 50, rmin = 6,  rmax = 22 },
                { prefab = "firepit",            count = 15, rmin = 5,  rmax = 18 },
                { prefab = "firesuppressor",     count = 10, rmin = 6,  rmax = 16 },
                { prefab = "lunarthrall_plant",  count = 13, rmin = 7,  rmax = 20 },
                { prefab = "shadowthrall_hands", count = 4,  rmin = 8,  rmax = 18 },
                { prefab = "shadowthrall_horns", count = 4,  rmin = 8,  rmax = 18 },
                { prefab = "shadowthrall_wings", count = 4,  rmin = 8,  rmax = 18 },
            }

            local spawned = {}
            local idx = 0
            for _, entry in ipairs(plan) do
                for i = 1, entry.count do
                    idx = idx + 1
                    local angle = (idx * 2.3999632297) -- golden angle distribution
                    local frac = (i - 1) / math.max(1, entry.count)
                    local r = entry.rmin + (entry.rmax - entry.rmin) * frac
                    local dx = math.cos(angle) * r
                    local dz = math.sin(angle) * r
                    local inst = ctx.spawn(entry.prefab, dx, dz)
                    ctx.assert(inst ~= nil and inst:IsValid(), "stress spawn failed for " .. entry.prefab)
                    inst:AddTag(STRESS_TAG)
                    spawned[#spawned + 1] = inst

                    -- Activate fire/freeze/suppression dynamics across the arena
                    if entry.prefab == "firesuppressor" and inst.components.machine ~= nil then
                        if not inst.components.machine:IsOn() then
                            inst.components.machine:TurnOn()
                        end
                    elseif entry.prefab == "spider" and i <= 10 and inst.components.burnable ~= nil then
                        inst.components.burnable:Ignite(true)
                    elseif entry.prefab == "hound" and i <= 10 and inst.components.freezable ~= nil then
                        inst.components.freezable:AddColdness(5)
                    end
                end
            end

            ctx.assert_eq(#spawned, 400, "expected exactly 400 stress entities spawned")

            -- Run 45 live ticks (1.5s sim time) with periodic FindEntities, SetPosition, and Tag churn
            local query_hits = 0
            for tick = 1, 45 do
                ctx.step(1)
                if tick % 15 == 0 then
                    local found = TheSim:FindEntities(ax, 0, az, 45, { STRESS_TAG })
                    ctx.assert(#found > 0, "FindEntities returned 0 stress entities at tick " .. tick)
                    query_hits = query_hits + #found

                    -- Exercise SetPosition + AddTag/HasTag/RemoveTag on a slice of live entities
                    local touched = 0
                    for j = 1, math.min(50, #found) do
                        local e = found[j]
                        if e:IsValid() then
                            local ex, ey, ez = e.Transform:GetWorldPosition()
                            e.Transform:SetPosition(ex + 0.05, ey, ez - 0.05)
                            e:AddTag(PULSE_TAG)
                            ctx.assert(e:HasTag(PULSE_TAG), "AddTag/HasTag failed on " .. e.prefab)
                            e:RemoveTag(PULSE_TAG)
                            ctx.assert(not e:HasTag(PULSE_TAG), "RemoveTag failed on " .. e.prefab)
                            touched = touched + 1
                        end
                    end
                    ctx.assert(touched > 0, "no entities touched during stress pulse")
                end
            end

            -- Mass Remove() + arena cleanup + full GC cycles
            for _, e in ipairs(spawned) do
                safe_remove(e)
            end
            ctx.clear_area(ax, az, 50)
            ctx.step(2)

            collectgarbage("collect")
            collectgarbage("collect")

            -- Assert 0 stale valid references and 0 surviving stress-tagged entities
            local stale = 0
            for _, e in ipairs(spawned) do
                if e:IsValid() then
                    stale = stale + 1
                end
            end
            ctx.assert_eq(stale, 0, "found stale valid refs after mass Remove() + GC")

            local leftover = TheSim:FindEntities(ax, 0, az, 55, { STRESS_TAG })
            ctx.assert_eq(#leftover, 0, "found leftover stress-tagged entities after cleanup")
            ctx.info(string.format("400-entity stress OK: 45 ticks, query_hits=%d, stale=0", query_hits))
        end,
    },
}

return scenes
