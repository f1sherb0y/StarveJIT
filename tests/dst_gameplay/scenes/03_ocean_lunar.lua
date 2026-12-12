-- Scene 03: Ocean Sailing, Fishing, Lunar Island, Celestial Altar Assembly,
-- Pearl/Crab King, Moon Quay Pirates & 3-Phase Celestial Champion Storyline.
--
-- Every prefab, component method, event, and stategraph state in this file is
-- verified against dst_source/scripts/.

local function safe_remove(inst)
    if inst ~= nil and inst:IsValid() then
        inst:Remove()
    end
end

local function find_nearby_prefab(x, z, radius, prefab_name)
    local ents = TheSim:FindEntities(x, 0, z, radius)
    for _, ent in ipairs(ents) do
        if ent:IsValid() and ent.prefab == prefab_name then
            return ent
        end
    end
    return nil
end

local function count_nearby_prefabs(x, z, radius, prefab_set)
    local count = 0
    local ents = TheSim:FindEntities(x, 0, z, radius)
    for _, ent in ipairs(ents) do
        if ent:IsValid() and prefab_set[ent.prefab] then
            count = count + 1
        end
    end
    return count
end

local function count_nearby_items(x, z, radius)
    local count = 0
    local ents = TheSim:FindEntities(x, 0, z, radius, { "_inventoryitem" }, { "INLIMBO" })
    for _, ent in ipairs(ents) do
        if ent:IsValid() then
            count = count + 1
        end
    end
    return count
end

local function safe_return_player_to_land(ctx, p, lx, lz)
    if p ~= nil and p:IsValid() then
        if p.sg ~= nil and p.sg:HasStateTag("fishing") then
            p.sg:GoToState("idle")
        end
        p.Transform:SetPosition(lx, 0, lz)
        if p.components.health ~= nil then
            p.components.health:SetInvincible(false)
        end
        ctx.step(2)
    end
end

return {
    --------------------------------------------------------------------------
    -- 1. Ocean Sailing, Boat Equipment, Leaks & Entity Sinking
    --------------------------------------------------------------------------
    {
        id = "03_boat_sailing_leaks",
        name = "Boat sailing, mast/anchor/steering/trawler, leak patching & ocean sinking",
        shard = "master",
        location = { label = "Open Sea Coastline", prefabs = { "hermitcrab", "hermithouse_construction1", "hermithouse" }, offset = 8, clearance = 2 },
        run = function(ctx)
            local ox, oz = ctx.find_ocean(20)
            local lx, lz = ctx.find_land(12)
            ctx.assert(ox ~= nil and oz ~= nil, "find_ocean(20) must return ocean coords")
            ctx.assert(lx ~= nil and lz ~= nil, "find_land(12) must return land coords")

            local p = ctx.player("wilson")
            ctx.assert(p ~= nil and p:IsValid(), "player must be valid")

            -- Spawn boat and deck equipment.
            local boat = ctx.spawn_at("boat", ox, 0, oz)
            ctx.assert(boat ~= nil and boat.components.boatphysics ~= nil, "boat must have boatphysics")
            ctx.step(2)

            local mast = ctx.spawn_at("mast", ox + 1.2, 0, oz)
            local anchor = ctx.spawn_at("anchor", ox - 1.2, 0, oz)
            local wheel = ctx.spawn_at("steeringwheel", ox, 0, oz + 1.2)
            local cannon = ctx.spawn_at("boat_cannon", ox, 0, oz - 1.5)
            local trawler = ctx.spawn_at("ocean_trawler", ox + 7.5, 0, oz)

            ctx.assert(mast ~= nil and mast.components.mast ~= nil, "mast must have mast component")
            ctx.assert(anchor ~= nil and anchor.components.anchor ~= nil, "anchor must have anchor component")
            ctx.assert(wheel ~= nil and wheel.components.steeringwheel ~= nil, "steeringwheel must have steeringwheel component")
            ctx.assert(cannon ~= nil and cannon.components.boatcannon ~= nil, "boat_cannon must have boatcannon component")
            ctx.assert(trawler ~= nil and trawler.components.oceantrawler ~= nil, "ocean_trawler must have oceantrawler component")

            -- Allow DoTaskInTime(0) boat attachment hooks to bind.
            ctx.step(3)
            ctx.assert_eq(mast.components.mast.boat, boat, "mast should bind to boat platform")
            ctx.assert_eq(anchor.components.anchor:GetBoat(), boat, "anchor should bind to boat platform")

            -- Move player onto boat and verify walkable platform attachment.
            p.Transform:SetPosition(ox, 0, oz)
            ctx.step(2)
            ctx.assert_eq(p:GetCurrentPlatform(), boat, "player standing on boat should report boat as current platform")

            -- Exercise steeringwheel start/stop.
            wheel.components.steeringwheel:StartSteering(p)
            ctx.assert(wheel:HasTag("occupied"), "steeringwheel should have occupied tag while steering")
            ctx.assert_eq(wheel.components.steeringwheel.sailor, p, "steeringwheel sailor should be player")
            wheel.components.steeringwheel:StopSteering()
            ctx.assert(not wheel:HasTag("occupied"), "steeringwheel should clear occupied tag after StopSteering")

            -- Exercise anchor lower and raise.
            ctx.assert(not anchor.components.anchor.is_anchor_lowered, "anchor should start raised")
            local started_lower = anchor.components.anchor:StartLoweringAnchor()
            ctx.assert(started_lower, "StartLoweringAnchor should succeed")
            ctx.wait_until(function()
                return anchor:IsValid() and anchor.components.anchor.is_anchor_lowered
            end, 150, "anchor finishes lowering")
            ctx.assert(anchor:HasTag("anchor_lowered"), "lowered anchor should have anchor_lowered tag")
            ctx.assert(boat.components.boatphysics:GetTotalAnchorDrag() > 0, "lowered anchor should add boat drag")

            local units_before_raise = anchor.components.anchor.raiseunits
            local started_raise = anchor.components.anchor:AddAnchorRaiser(p)
            ctx.assert(started_raise == true, "AddAnchorRaiser should succeed")
            ctx.step(10)
            ctx.assert(anchor.components.anchor.raiseunits < units_before_raise, "Anchor:OnUpdate should decrease raiseunits while raising")
            -- Fast-forward remaining rope length so OnUpdate completes AnchorRaised() -> raising_pst -> raised
            -- without waiting up to 10s on VERY_DEEP ocean tiles.
            anchor.components.anchor.raiseunits = 0
            ctx.wait_until(function()
                return anchor:IsValid()
                    and not anchor.components.anchor.is_anchor_transitioning
                    and anchor.sg ~= nil and anchor.sg.currentstate.name == "raised"
            end, 60, "anchor finishes raising to raised state")
            ctx.assert(anchor:HasTag("anchor_raised"), "raised anchor should have anchor_raised tag")
            ctx.assert(not anchor:HasTag("anchor_transitioning"), "raised anchor should clear anchor_transitioning tag")
            ctx.assert_eq(boat.components.boatphysics:GetTotalAnchorDrag(), 0, "raised anchor should remove boat drag")

            -- Exercise mast unfurl, boatphysics velocity, and furl.
            mast.components.mast:UnfurlSail()
            ctx.wait_until(function()
                return mast:IsValid() and mast.components.mast.is_sail_raised
            end, 120, "mast finishes unfurling sail")
            ctx.assert(mast:HasTag("sailraised"), "unfurled mast should have sailraised tag")
            ctx.assert(mast.components.mast:CalcSailForce() > 0, "unfurled mast should produce positive sail force")

            local start_x, _, start_z = boat.Transform:GetWorldPosition()
            boat.components.boatphysics:ApplyForce(1, 0, 2.5)
            ctx.step(10)
            local speed = boat.components.boatphysics:GetVelocity()
            local moved_x, _, moved_z = boat.Transform:GetWorldPosition()
            local dist_sq = (moved_x - start_x) * (moved_x - start_x) + (moved_z - start_z) * (moved_z - start_z)
            ctx.assert(speed > 0 or dist_sq > 0.01, "boatphysics ApplyForce + sail should move boat")

            mast.components.mast:SailFurled()
            ctx.step(2)
            ctx.assert(not mast.components.mast.is_sail_raised, "SailFurled should lower sail")
            ctx.assert(mast:HasTag("saillowered"), "furled mast should have saillowered tag")

            -- Halt boat velocity for deterministic leak testing.
            boat.components.boatphysics.velocity_x = 0
            boat.components.boatphysics.velocity_z = 0

            -- Exercise ocean_trawler Lower / Raise.
            trawler.components.oceantrawler:Lower()
            ctx.assert(trawler.components.oceantrawler:IsLowered(), "ocean_trawler should report lowered")
            ctx.assert(trawler:HasTag("trawler_lowered"), "ocean_trawler should have trawler_lowered tag")
            ctx.step(5)
            trawler.components.oceantrawler:Raise()
            ctx.assert(not trawler.components.oceantrawler:IsLowered(), "ocean_trawler should report raised")

            -- Exercise boat_leak spawning and patching with boatpatch.
            local bx, _, bz = boat.Transform:GetWorldPosition()
            p.Transform:SetPosition(bx - 1.5, 0, bz)
            local leak = ctx.spawn_at("boat_leak", bx + 1.5, 0, bz)
            ctx.assert(leak ~= nil and leak.components.boatleak ~= nil, "boat_leak must have boatleak component")
            leak.components.boatleak:SetState("small_leak")
            ctx.step(3)
            ctx.assert(leak:IsValid(), "boat_leak on boat must survive checkforleakimmune")
            ctx.assert(leak:HasTag("boat_leak"), "active boat_leak should have boat_leak tag")
            ctx.assert(leak.components.boatleak.has_leaks == true, "boatleak.has_leaks should be true")

            local patch = ctx.spawn_at("boatpatch", bx, 0, bz)
            ctx.assert(patch ~= nil and patch.components.boatpatch ~= nil, "boatpatch must have boatpatch component")
            local repaired = leak.components.boatleak:Repair(p, patch)
            ctx.assert(repaired == true, "boatleak:Repair should succeed with boatpatch")
            ctx.wait_until(function()
                return leak:IsValid() and leak:HasTag("boat_repaired_patch")
            end, 30, "boat_leak transitions to repaired patch")
            ctx.assert(not leak.components.boatleak.has_leaks, "repaired boat_leak should clear has_leaks")

            -- Test sinking a non-buoyant item on open ocean via ShouldEntitySink + SinkEntity.
            -- The boat moved during the sailing test. A fixed eastward
            -- offset can now land on shore or another boat.
            local sink_x, sink_z
            local map = TheWorld.Map
            for i = 0, 15 do
                local angle = i * math.pi / 8
                local x, z = bx + 12 * math.cos(angle), bz + 12 * math.sin(angle)
                if map:IsOceanTileAtPoint(x, 0, z) and not map:GetPlatformAtPoint(x, z)
                    and not map:IsPassableAtPoint(x, 0, z, false) then
                    sink_x, sink_z = x, z
                    break
                end
            end
            ctx.assert(sink_x ~= nil, "open water required for sink test")
            local nugget = ctx.spawn_at("goldnugget", sink_x, 0, sink_z)
            ctx.assert(nugget ~= nil and nugget:IsValid(), "goldnugget must spawn for sink test")
            ctx.assert(ShouldEntitySink(nugget, true) == true, "non-buoyant goldnugget over open ocean should satisfy ShouldEntitySink")
            SinkEntity(nugget)
            ctx.assert(not nugget:IsValid(), "SinkEntity should remove non-irreplaceable sinking item")

            -- Safely return player to land BEFORE removing boat!
            safe_return_player_to_land(ctx, p, lx, lz)
            ctx.assert(p:GetCurrentPlatform() == nil, "player returned to land should not be on boat platform")

            safe_remove(leak)
            safe_remove(mast)
            safe_remove(anchor)
            safe_remove(wheel)
            safe_remove(cannon)
            safe_remove(trawler)
            safe_remove(boat)
            ctx.clear_area(ox, oz, 22)
            ctx.info("03_boat_sailing_leaks complete")
        end,
    },

    --------------------------------------------------------------------------
    -- 2. Ocean Fishing, Weighing, Salvage Winch & Sea Creatures
    --------------------------------------------------------------------------
    {
        id = "03_ocean_fishing_creatures",
        name = "Ocean fishing rod, pocket scale, underwater salvage winch & sea creatures",
        shard = "master",
        location = { label = "Deep Sea Fishing Grounds", prefabs = { "monkeyisland_portal", "hermitcrab" }, offset = 8, clearance = 2 },
        run = function(ctx)
            local ox, oz = ctx.find_ocean(24)
            local lx, lz = ctx.find_land(12)
            ctx.assert(ox ~= nil and oz ~= nil, "find_ocean(24) must return ocean coords")

            local p = ctx.player("wilson")
            local boat = ctx.spawn_at("boat", ox, 0, oz)
            ctx.step(2)
            p.Transform:SetPosition(ox, 0, oz)
            p.components.health:SetInvincible(true)
            ctx.step(2)
            ctx.assert_eq(p:GetCurrentPlatform(), boat, "player should be on boat for fishing scene")

            -- Spawn small and medium ocean fish.
            local fish_small = ctx.spawn_at("oceanfish_small_1", ox + 4.5, 0, oz)
            local fish_med = ctx.spawn_at("oceanfish_medium_1", ox - 4.5, 0, oz)
            ctx.assert(fish_small ~= nil and fish_small.components.oceanfishable ~= nil, "oceanfish_small_1 must have oceanfishable")
            ctx.assert(fish_med ~= nil and fish_med.components.oceanfishable ~= nil, "oceanfish_medium_1 must have oceanfishable")
            ctx.step(5)

            -- Equip oceanfishingrod and exercise Cast -> Hook (SetTarget) -> Reel -> CatchFish.
            local rod = ctx.spawn_at("oceanfishingrod", ox, 0, oz)
            ctx.assert(rod ~= nil and rod.components.oceanfishingrod ~= nil, "oceanfishingrod must have oceanfishingrod component")
            p.components.inventory:Equip(rod)
            p.sg:GoToState("oceanfishing_idle")

            local cast_ok = rod.components.oceanfishingrod:Cast(p, Vector3(ox + 4.5, 0, oz))
            ctx.assert(cast_ok == true, "oceanfishingrod:Cast should launch bobber projectile")
            ctx.assert(rod.components.oceanfishingrod.target ~= nil, "rod should track cast target")
            ctx.step(3)

            -- Hook fish_small onto the rod and reel it in.
            rod.components.oceanfishingrod:SetTarget(fish_small)
            ctx.assert_eq(rod.components.oceanfishingrod.target, fish_small, "rod target should be hooked fish")
            ctx.assert_eq(fish_small.components.oceanfishable:GetRod(), rod, "fish should reference fishing rod")
            ctx.step(3)

            rod.components.oceanfishingrod:Reel()
            ctx.step(2)

            local caught_fish = nil
            local on_fish_caught = function(_, data)
                if data ~= nil then
                    caught_fish = data.fish
                end
            end
            p:ListenForEvent("fishcaught", on_fish_caught)
            rod.components.oceanfishingrod:CatchFish()
            p:RemoveEventCallback("fishcaught", on_fish_caught)

            ctx.assert(caught_fish ~= nil and caught_fish:IsValid(), "CatchFish should produce inventory fish projectile")
            ctx.track(caught_fish)
            ctx.assert(caught_fish.components.weighable ~= nil, "caught ocean fish must have weighable component")
            local weight = caught_fish.components.weighable:GetWeight()
            ctx.assert(weight ~= nil and weight > 0, "caught ocean fish must have positive weight")

            -- Weigh caught fish using pocket_scale.
            local scale = ctx.spawn_at("pocket_scale", ox, 0, oz)
            ctx.assert(scale ~= nil and scale.components.itemweigher ~= nil, "pocket_scale must have itemweigher component")
            local uses_before = scale.components.finiteuses:GetUses()
            local weighed = scale.components.itemweigher:DoWeighIn(caught_fish, p)
            ctx.assert(weighed == true, "pocket_scale DoWeighIn should succeed")
            ctx.assert_eq(scale.components.finiteuses:GetUses(), uses_before - 1, "pocket_scale should consume 1 use")

            p.sg:GoToState("idle")
            p.components.inventory:Unequip(EQUIPSLOTS.HANDS)
            safe_remove(rod)
            safe_remove(scale)
            safe_remove(caught_fish)
            safe_remove(fish_med)

            -- Exercise underwater_salvageable + winch salvage lifecycle.
            local winch = ctx.spawn_at("winch", ox + 1.5, 0, oz)
            ctx.assert(winch ~= nil and winch.components.winch ~= nil, "winch must have winch component")
            local salvage = ctx.spawn_at("underwater_salvageable", ox + 1.5, 0, oz)
            ctx.assert(salvage ~= nil and salvage.components.winchtarget ~= nil, "underwater_salvageable must have winchtarget")
            local cargo = ctx.spawn_at("shell_cluster", ox + 1.5, 0, oz)
            salvage.components.inventory:GiveItem(cargo)
            ctx.step(2)

            local lower_ok = winch.components.winch:StartLowering()
            ctx.assert(lower_ok == true, "winch:StartLowering should succeed")
            ctx.step(4)
            winch.components.winch:FullyLowered()
            ctx.step(2)
            ctx.assert_eq(winch.components.inventory:GetItemInSlot(1), cargo, "winch should salvage cargo from underwater_salvageable")
            ctx.assert(not salvage:IsValid(), "salvaged underwater_salvageable should be removed")
            winch.components.winch:FullyRaised()
            ctx.step(2)
            safe_remove(cargo)
            safe_remove(winch)

            -- Spawn & engage ocean creatures: shark, gnarwail, squid, cookiecutter, malbatross.
            local creature_specs = {
                { prefab = "shark",        dx = 7,  dz = 0 },
                { prefab = "gnarwail",     dx = -7, dz = 0 },
                { prefab = "squid",        dx = 0,  dz = 7 },
                { prefab = "cookiecutter", dx = 0,  dz = -7 },
                { prefab = "malbatross",   dx = 7,  dz = 7 },
            }
            local creatures = {}
            for _, spec in ipairs(creature_specs) do
                local mob = ctx.spawn_at(spec.prefab, ox + spec.dx, 0, oz + spec.dz)
                ctx.assert(mob ~= nil and mob:IsValid(), "failed to spawn ocean creature: " .. spec.prefab)
                ctx.assert(mob.components.health ~= nil, spec.prefab .. " must have health component")
                if mob.components.combat ~= nil then
                    mob.components.combat:SetTarget(p)
                end
                table.insert(creatures, mob)
            end

            ctx.step(15)

            for _, mob in ipairs(creatures) do
                if mob:IsValid() and not mob.components.health:IsDead() then
                    ctx.kill(mob, p)
                end
            end
            ctx.step(15)

            for _, mob in ipairs(creatures) do
                ctx.assert(not mob:IsValid() or mob.components.health:IsDead(), "ocean creature should be dead after kill")
            end

            local loot_count = count_nearby_items(ox, oz, 20)
            ctx.assert(loot_count > 0, "killing ocean creatures should drop loot")

            -- Safely return player to land before removing boat & ocean entities.
            safe_return_player_to_land(ctx, p, lx, lz)
            safe_remove(boat)
            ctx.clear_area(ox, oz, 24)
            ctx.info("03_ocean_fishing_creatures complete (loot=" .. tostring(loot_count) .. ")")
        end,
    },

    --------------------------------------------------------------------------
    -- 3. Lunar Island, Celestial Altar Assembly & Enlightenment Mode
    --------------------------------------------------------------------------
    {
        id = "03_lunar_island_altar_story",
        name = "Lunar Island rocks, Celestial Altar assembly, Lunacy enlightenment & fauna",
        shard = "master",
        location = { label = "Lunar Island Shores", prefabs = { "moon_altar_rock_glass", "moon_fissure" }, task_prefixes = { "MoonIsland_Beach", "MoonIsland_Forest" }, offset = 10, clearance = 2 },
        run = function(ctx)
            local lx, lz = ctx.find_land(18)
            ctx.assert(lx ~= nil and lz ~= nil, "find_land(18) must return land coords")

            local p = ctx.player("wilson")
            p.Transform:SetPosition(lx, 0, lz)
            p.components.health:SetInvincible(true)
            ctx.step(2)

            -- Mine the three Celestial Altar rocks to uncover altar pieces.
            local rock_specs = {
                { rock = "moon_altar_rock_glass", piece = "moon_altar_glass", dx = -4, dz = 0 },
                { rock = "moon_altar_rock_seed",  piece = "moon_altar_seed",  dx = -4, dz = 3 },
                { rock = "moon_altar_rock_idol",  piece = "moon_altar_idol",  dx = -4, dz = -3 },
            }
            local mined_pieces = {}
            for _, spec in ipairs(rock_specs) do
                local rock = ctx.spawn_at(spec.rock, lx + spec.dx, 0, lz + spec.dz)
                ctx.assert(rock ~= nil and rock.components.workable ~= nil, spec.rock .. " must have workable")
                rock.components.workable:WorkedBy(p, TUNING.MOONALTAR_ROCKS_MINE)
                ctx.step(2)
                ctx.assert(not rock:IsValid(), spec.rock .. " should be removed after mining")
                local piece = find_nearby_prefab(lx + spec.dx, lz + spec.dz, 4, spec.piece)
                ctx.assert(piece ~= nil and piece:IsValid(), "mining " .. spec.rock .. " should spawn " .. spec.piece)
                ctx.track(piece)
                mined_pieces[spec.piece] = piece
            end

            -- Assemble moon_altar through stages 1 -> 2 -> 3 via repairable.
            local altar = ctx.spawn_at("moon_altar", lx + 4, 0, lz)
            ctx.assert(altar ~= nil and altar._stage == 1, "moon_altar should start at stage 1")
            ctx.assert(altar.components.repairable ~= nil, "stage-1 moon_altar should have repairable")

            local ok_stage2 = altar.components.repairable:Repair(p, mined_pieces.moon_altar_seed)
            ctx.assert(ok_stage2 == true and altar._stage == 2, "slotting moon_altar_seed should advance moon_altar to stage 2")

            local ok_stage3 = altar.components.repairable:Repair(p, mined_pieces.moon_altar_idol)
            ctx.assert(ok_stage3 == true and altar._stage == 3, "slotting moon_altar_idol should complete moon_altar at stage 3")
            ctx.assert(altar.components.prototyper ~= nil, "completed moon_altar must gain prototyper component")
            ctx.assert(altar.components.repairable == nil, "completed moon_altar should remove repairable component")

            -- Assemble moon_altar_astral (stage 1 -> stage 2 with moon_altar_ward).
            local astral = ctx.spawn_at("moon_altar_astral", lx + 12, 0, lz + 6)
            ctx.assert(astral ~= nil and astral._stage == 1, "moon_altar_astral should start at stage 1")
            local ward = ctx.spawn_at("moon_altar_ward", lx + 11, 0, lz + 6)
            local ok_astral = astral.components.repairable:Repair(p, ward)
            ctx.assert(ok_astral == true and astral._stage == 2, "slotting moon_altar_ward should complete moon_altar_astral")
            ctx.assert(astral.components.prototyper ~= nil, "completed moon_altar_astral must gain prototyper component")

            -- Spawn moon_altar_cosmic (single-piece complete altar).
            local cosmic = ctx.spawn_at("moon_altar_cosmic", lx - 12, 0, lz - 6)
            ctx.assert(cosmic ~= nil and cosmic.components.prototyper ~= nil, "moon_altar_cosmic must have prototyper")
            ctx.assert(cosmic.components.moonaltarlinktarget ~= nil, "moon_altar_cosmic must have moonaltarlinktarget")

            -- Exercise Enlightenment (Lunacy) sanity mode.
            p.components.sanity:EnableLunacy(true, "test")
            p.components.sanity:SetPercent(0.95)
            ctx.step(2)
            ctx.assert(p.components.sanity:IsLunacyMode() == true, "sanity:EnableLunacy(true) should activate Lunacy mode")
            ctx.assert(p.components.sanity:IsEnlightened() == true, "high lunacy sanity should report IsEnlightened()")

            -- Spawn Lunar Island creatures & flora and verify clean ticking + interactions.
            local gestalt = ctx.spawn_at("gestalt", lx + 3, 0, lz + 4)
            local butterfly = ctx.spawn_at("moonbutterfly", lx - 2, 0, lz + 4)
            local carrat = ctx.spawn_at("carrat", lx + 2, 0, lz - 4)
            local dragon = ctx.spawn_at("fruitdragon", lx - 3, 0, lz - 4)
            local bush = ctx.spawn_at("rock_avocado_bush", lx + 6, 0, lz - 3)
            local mg_rock = ctx.spawn_at("moonglass_rock", lx + 6, 0, lz + 3)

            ctx.assert(gestalt ~= nil and gestalt:IsValid(), "gestalt should spawn cleanly")
            ctx.assert(butterfly ~= nil and butterfly:IsValid(), "moonbutterfly should spawn cleanly")
            ctx.assert(carrat ~= nil and carrat:IsValid(), "carrat should spawn cleanly")
            ctx.assert(dragon ~= nil and dragon:IsValid(), "fruitdragon should spawn cleanly")
            ctx.assert(bush ~= nil and bush.components.pickable ~= nil, "rock_avocado_bush must have pickable")
            ctx.assert(mg_rock ~= nil and mg_rock.components.workable ~= nil, "moonglass_rock must have workable")

            ctx.step(15)

            -- Pick rock_avocado_bush.
            if bush:IsValid() and bush.components.pickable:CanBePicked() then
                local picked = bush.components.pickable:Pick(p)
                ctx.assert(picked == true, "picking rock_avocado_bush should succeed")
            end

            -- Mine moonglass_rock and verify moonglass drops.
            if mg_rock:IsValid() then
                mg_rock.components.workable:WorkedBy(p, TUNING.ROCKS_MINE)
                ctx.step(2)
                ctx.assert(not mg_rock:IsValid(), "moonglass_rock should break after mining")
                local glass = find_nearby_prefab(lx + 6, lz + 3, 6, "moonglass")
                ctx.assert(glass ~= nil, "mining moonglass_rock should drop moonglass")
            end

            -- Kill fruitdragon to verify combat/death handling.
            if dragon:IsValid() and dragon.components.health ~= nil then
                ctx.kill(dragon, p)
                ctx.step(5)
                ctx.assert(not dragon:IsValid() or dragon.components.health:IsDead(), "fruitdragon should die cleanly")
            end

            -- Restore sanity & clean up any moon_altar_link or lunar entities.
            -- Note: when running on the real Lunar Island, `lunacyarea` naturally keeps
            -- Enlightenment active even after our explicit `"test"` source is cleared!
            p.components.sanity:EnableLunacy(false, "test")
            p.components.sanity:SetPercent(1.0)
            local src_list = p.components.sanity._lunacy_sources
            if src_list ~= nil and type(src_list.CalculateModifierFromKey) == "function" then
                ctx.assert(not src_list:CalculateModifierFromKey("test"),
                    "sanity:EnableLunacy(false, 'test') should clear the 'test' lunacy source")
            elseif not (TheWorld.Map ~= nil and TheWorld.Map:IsVisualGroundAtPoint(lx, 0, lz)
                        and p.components.areaaware ~= nil and p.components.areaaware:CurrentlyInTag("lunacyarea")) then
                ctx.assert(not p.components.sanity:IsLunacyMode(),
                    "sanity:EnableLunacy(false) should restore normal sanity mode outside Lunar Island")
            end
            p.components.health:SetInvincible(false)

            local link = find_nearby_prefab(lx, lz, 25, "moon_altar_link")
            safe_remove(link)
            safe_remove(altar)
            safe_remove(astral)
            safe_remove(cosmic)
            safe_remove(gestalt)
            safe_remove(butterfly)
            safe_remove(carrat)
            safe_remove(bush)
            safe_remove(mined_pieces.moon_altar_glass)
            ctx.clear_area(lx, lz, 24)
            ctx.info("03_lunar_island_altar_story complete")
        end,
    },

    --------------------------------------------------------------------------
    -- 4. Pearl (Hermit Crab) Friendship & Crab King Ocean Boss Fight
    --------------------------------------------------------------------------
    {
        id = "03_hermit_pearl_crabking",
        name = "Pearl (Hermit Crab) friendlevels, Crab King gem socketing, fight & loot",
        shard = "master",
        location = { label = "Hermit Island (Pearl's Home)", prefabs = { "hermitcrab", "hermithouse_construction1", "hermithouse" }, offset = 6, clearance = 2 },
        run = function(ctx)
            local lx, lz = ctx.find_land(16)
            ctx.assert(lx ~= nil, "need land position on Hermit Island")

            local p = ctx.player("wilson")
            p.Transform:SetPosition(lx, 0, lz)
            ctx.step(2)

            -- Part A: Pearl (hermitcrab) & hermithouse + friendlevels progression.
            local house = ctx.spawn_at("hermithouse", lx + 5, 0, lz)
            local hermit = ctx.spawn_at("hermitcrab", lx + 3, 0, lz)
            ctx.assert(house ~= nil and house:IsValid(), "hermithouse must spawn cleanly")
            ctx.assert(hermit ~= nil and hermit.components.friendlevels ~= nil, "hermitcrab must have friendlevels component")
            ctx.step(3)

            local fl = hermit.components.friendlevels
            -- Clone hermitcrab's module-level shared friendlytasks table onto this test
            -- instance so repeated runs or world-gen Hermit Crab state never interfere
            -- (and we never mutate the real world Hermit Crab's shared task table).
            local test_tasks = deepcopy(fl.friendlytasks)
            for _, task_data in pairs(test_tasks) do
                task_data.complete = nil
            end
            fl:SetFriendlyTasks(test_tasks)
            ctx.assert_eq(fl:GetLevel(), 0, "fresh hermitcrab should start at friend level 0")
            fl:CompleteTask(4, p) -- PLANT_FLOWERS
            fl:CompleteTask(5, p) -- REMOVE_JUNK
            fl:CompleteTask(6, p) -- PLANT_BERRIES
            fl:CompleteTask(7, p) -- FILL_MEATRACKS
            ctx.assert_eq(fl:GetLevel(), 4, "completing 4 unique tasks should raise friend level to 4")
            local rewards = fl:DoRewards(p)
            ctx.assert(rewards ~= nil and #rewards > 0, "friendlevels:DoRewards should yield friendship gifts")
            for _, gift in ipairs(rewards) do
                safe_remove(gift)
            end

            -- Part B: Sail to the real Crab King Ocean Arena!
            local ox, oz = ctx.goto_location({
                label = "Crab King Ocean Arena",
                prefabs = { "crabking", "crabking_spawner" },
                ocean = true,
                offset = 16,
            })
            if ox == nil or not TheWorld.Map:IsOceanTileAtPoint(ox, 0, oz) then
                ox, oz = ctx.find_ocean(24)
            end
            ctx.assert(ox ~= nil, "need open ocean position near Crab King")
            local boat = ctx.spawn_at("boat", ox, 0, oz)
            ctx.step(2)
            p.Transform:SetPosition(ox, 0, oz)
            p.components.health:SetInvincible(true)
            ctx.step(2)

            local crabking = ctx.spawn_at("crabking", ox + 7, 0, oz)
            ctx.assert(crabking ~= nil and crabking.components.trader ~= nil, "crabking must have trader component")
            ctx.step(2) -- Allow SnapToGrid task.
            ctx.assert_eq(#crabking.socketed, 0, "crabking should start with 0 socketed gems")
            ctx.assert(not crabking:HasTag("epic"), "dormant crabking should not have epic tag yet")

            -- Socket hermit_pearl via trader:AcceptGift, then 8 gems via SocketItem to reach MAX_SOCKETS (9).
            local pearl = ctx.spawn_at("hermit_pearl", ox, 0, oz)
            local accepted_pearl = crabking.components.trader:AcceptGift(p, pearl)
            ctx.assert(accepted_pearl == true, "crabking trader should accept hermit_pearl")
            ctx.assert_eq(#crabking.socketed, 1, "crabking should have 1 socketed gem after pearl")
            ctx.assert_eq(crabking.gemcount.pearl, 1, "crabking gemcount.pearl should be 1")

            local gems = {
                "redgem", "bluegem", "purplegem", "yellowgem",
                "greengem", "orangegem", "redgem", "bluegem",
            }
            for _, gem_prefab in ipairs(gems) do
                local gem = ctx.spawn_at(gem_prefab, ox, 0, oz)
                crabking:SocketItem(gem)
            end
            ctx.assert_eq(#crabking.socketed, 9, "crabking should have all 9 sockets filled")
            ctx.assert(crabking:HasTag("epic") and crabking:HasTag("hostile"), "fully socketed crabking should awaken as epic hostile boss")

            -- Spawn crabking_claw & crabking_cannontower (initialize gem counts as Crab King does).
            local claw = ctx.spawn_at("crabking_claw", ox + 5, 0, oz + 3)
            local tower = ctx.spawn_at("crabking_cannontower", ox + 5, 0, oz - 3)
            tower.redgemcount = crabking.gemcount.red or 2
            tower.yellowgemcount = crabking.gemcount.yellow or 1
            tower:UpdateMortarArt()
            ctx.assert(claw ~= nil and claw:IsValid(), "crabking_claw must spawn cleanly")
            ctx.assert(tower ~= nil and tower:IsValid(), "crabking_cannontower must spawn cleanly")

            crabking.components.combat:SetTarget(p)
            ctx.step(22)

            -- Defeat Crab King and wait for 26*FRAMES death timeline loot/crown/cracked pearl drop.
            local ckx, _, ckz = crabking.Transform:GetWorldPosition()
            ctx.kill(crabking, p)
            if claw:IsValid() and not claw.components.health:IsDead() then
                ctx.kill(claw, p)
            end
            if tower:IsValid() and not tower.components.health:IsDead() then
                ctx.kill(tower, p)
            end
            ctx.step(35)

            ctx.assert(not crabking:IsValid() or crabking.components.health:IsDead(), "crabking should be defeated")
            local ck_loot_prefabs = {
                hermit_cracked_pearl = true,
                moon_altar_crown = true,
                trident_blueprint = true,
                chesspiece_crabking_sketch = true,
                boat_bumper_crabking_kit = true,
                barnacle = true,
                meat = true,
                redgem = true,
                bluegem = true,
                purplegem = true,
                underwater_salvageable = true,
            }
            local dropped = count_nearby_prefabs(ckx, ckz, 18, ck_loot_prefabs)
            ctx.assert(dropped > 0, "defeating socketed Crab King should drop boss loot / gems / cracked pearl")

            -- Safely return player to land before removing boat and cleaning up.
            safe_return_player_to_land(ctx, p, lx, lz)
            safe_remove(boat)
            safe_remove(crabking)
            safe_remove(claw)
            safe_remove(tower)
            safe_remove(hermit)
            safe_remove(house)
            ctx.clear_area(ox, oz, 26)
            ctx.clear_area(lx, lz, 16)
            ctx.info("03_hermit_pearl_crabking complete (loot=" .. tostring(dropped) .. ")")
        end,
    },

    --------------------------------------------------------------------------
    -- 5. Moon Quay (Monkey Island), Pirates, Boat Cannon & Monkey Curse
    --------------------------------------------------------------------------
    {
        id = "03_moon_quay_monkeys",
        name = "Moon Quay pirates, boat cannonball firing, cursed token & Monkey Queen tribute",
        shard = "master",
        location = { label = "Moon Quay Pirate Island", prefabs = { "monkeyqueen", "monkeyisland_portal" }, offset = 8, clearance = 2 },
        run = function(ctx)
            local lx, lz = ctx.find_land(16)
            local ox, oz = ctx.find_ocean(20)
            ctx.assert(lx ~= nil and ox ~= nil, "need both land and ocean positions")

            local p = ctx.player("wilson")
            p.Transform:SetPosition(lx, 0, lz)
            p.components.health:SetInvincible(true)
            ctx.step(2)

            -- Spawn Moon Quay NPCs, structures, and flora.
            local queen = ctx.spawn_at("monkeyqueen", lx + 5, 0, lz)
            local flagpole = ctx.spawn_at("pirate_flag_pole", lx + 7, 0, lz + 2)
            local monkeytail = ctx.spawn_at("monkeytail", lx + 3, 0, lz + 4)
            local bananabush = ctx.spawn_at("bananabush", lx - 3, 0, lz + 4)
            local pmonkey = ctx.spawn_at("powder_monkey", lx - 5, 0, lz)
            local pmate = ctx.spawn_at("prime_mate", lx - 6, 0, lz - 2)

            ctx.assert(queen ~= nil and queen.components.trader ~= nil, "monkeyqueen must have trader component")
            ctx.assert(flagpole ~= nil and flagpole:IsValid(), "pirate_flag_pole must spawn cleanly")
            ctx.assert(monkeytail ~= nil and monkeytail.components.pickable ~= nil, "monkeytail must have pickable")
            ctx.assert(bananabush ~= nil and bananabush.components.pickable ~= nil, "bananabush must have pickable")
            ctx.assert(pmonkey ~= nil and pmonkey.components.combat ~= nil, "powder_monkey must have combat")
            ctx.assert(pmate ~= nil and pmate.components.combat ~= nil, "prime_mate must have combat")
            ctx.step(3)

            -- Pick bananabush if ready.
            if bananabush.components.pickable:CanBePicked() then
                bananabush.components.pickable:Pick(p)
            end

            -- Apply Monkey Curse via cursed_monkey_token and remove it via Monkey Queen banana tribute.
            local token = ctx.spawn_at("cursed_monkey_token", lx, 0, lz)
            token.components.stackable:SetStackSize(2)
            p.components.cursable:ForceOntoOwner(token)
            ctx.step(3)
            ctx.assert((p.components.cursable.curses.MONKEY or 0) >= 2, "cursed_monkey_token should apply MONKEY curse to player")

            if queen.sg:HasStateTag("sleeping") then
                queen.sg:GoToState("idle")
            end
            local banana = ctx.spawn_at("cave_banana", lx, 0, lz)
            ctx.assert(banana:HasTag("monkeyqueenbribe"), "cave_banana must have monkeyqueenbribe tag")
            local tribute_ok = queen.components.trader:AcceptGift(p, banana)
            ctx.assert(tribute_ok == true, "monkeyqueen should accept cave_banana tribute")

            ctx.wait_until(function()
                return (p.components.cursable.curses.MONKEY or 0) == 0
            end, 180, "monkeyqueen removes MONKEY curse after banana tribute")
            ctx.assert_eq(p.components.cursable.curses.MONKEY or 0, 0, "player MONKEY curse count should be 0 after tribute")

            -- Exercise boat_cannon loading & firing cannonball_rock over open ocean.
            local boat = ctx.spawn_at("boat", ox, 0, oz)
            local cannon = ctx.spawn_at("boat_cannon", ox, 0, oz)
            ctx.step(2)
            cannon.components.boatcannon:LoadAmmo("cannonball_rock")
            ctx.assert(cannon.components.boatcannon:IsAmmoLoaded() == true, "boat_cannon should report ammo loaded")
            ctx.assert(cannon:HasTag("ammoloaded"), "loaded boat_cannon should have ammoloaded tag")
            cannon.components.boatcannon:Shoot()
            ctx.assert(not cannon.components.boatcannon:IsAmmoLoaded(), "boat_cannon should clear ammo after Shoot()")

            -- Engage pirate monkeys and tick combat + cannonball flight.
            if pmonkey:IsValid() then pmonkey.components.combat:SetTarget(p) end
            if pmate:IsValid() then pmate.components.combat:SetTarget(p) end
            ctx.step(20)

            if pmonkey:IsValid() and not pmonkey.components.health:IsDead() then
                ctx.kill(pmonkey, p)
            end
            if pmate:IsValid() and not pmate.components.health:IsDead() then
                ctx.kill(pmate, p)
            end
            ctx.step(10)

            ctx.assert(not pmonkey:IsValid() or pmonkey.components.health:IsDead(), "powder_monkey should be dead")
            ctx.assert(not pmate:IsValid() or pmate.components.health:IsDead(), "prime_mate should be dead")

            -- Ensure no stray curse remains and clean up.
            if (p.components.cursable.curses.MONKEY or 0) > 0 then
                p.components.cursable:RemoveCurse("MONKEY", p.components.cursable.curses.MONKEY)
            end
            p.components.health:SetInvincible(false)

            safe_remove(cannon)
            safe_remove(boat)
            safe_remove(queen)
            safe_remove(flagpole)
            safe_remove(monkeytail)
            safe_remove(bananabush)
            ctx.clear_area(ox, oz, 24)
            ctx.clear_area(lx, lz, 20)
            ctx.info("03_moon_quay_monkeys complete")
        end,
    },

    --------------------------------------------------------------------------
    -- 6. Wagstaff Static Capture & Complete 3-Phase Celestial Champion Boss
    --------------------------------------------------------------------------
    {
        id = "03_celestial_champion_3phase",
        name = "Wagstaff static capture & 3-Phase Celestial Champion boss to Enlightened Crown",
        shard = "master",
        location = { label = "Lunar Island Altar Plateau", prefabs = { "moon_altar_rock_idol", "moon_altar_rock_seed", "moon_fissure" }, task_prefixes = { "MoonIsland_Baths", "MoonIsland_Mine" }, offset = 10, clearance = 2 },
        run = function(ctx)
            local lx, lz = ctx.find_land(20)
            ctx.assert(lx ~= nil and lz ~= nil, "find_land(20) must return land coords")

            local p = ctx.player("wilson")
            p.Transform:SetPosition(lx, 0, lz)
            p.components.health:SetInvincible(true)
            ctx.step(2)

            -- Part A: Wagstaff NPC + Moonstorm Static capture -> moonstorm_static_item.
            local wagstaff = ctx.spawn_at("wagstaff_npc", lx + 4, 0, lz)
            local static = ctx.spawn_at("moonstorm_static", lx + 6, 0, lz)
            ctx.assert(wagstaff ~= nil and wagstaff:IsValid(), "wagstaff_npc must spawn cleanly")
            ctx.assert(static ~= nil and static:HasTag("moonstorm_static"), "moonstorm_static must spawn with moonstorm_static tag")
            ctx.step(5)

            static:finished()
            local static_item = nil
            ctx.wait_until(function()
                static_item = find_nearby_prefab(lx + 6, lz, 4, "moonstorm_static_item")
                return static_item ~= nil and static_item:IsValid()
            end, 90, "moonstorm_static converts to moonstorm_static_item")
            ctx.assert(static_item ~= nil and static_item:IsValid(), "moonstorm_static:finished() should produce moonstorm_static_item")

            safe_remove(static_item)
            safe_remove(wagstaff)

            -- Part B: Phase 1 (alterguardian_phase1) -> Phase 2 transition.
            local bx, bz = lx + 7, lz
            local phase1 = ctx.spawn_at("alterguardian_phase1", bx, 0, bz)
            ctx.assert(phase1 ~= nil and phase1.components.health ~= nil, "alterguardian_phase1 must spawn cleanly")
            phase1.components.combat:SetTarget(p)
            ctx.step(20)

            ctx.kill(phase1, p)
            ctx.assert(phase1.components.health:IsDead(), "alterguardian_phase1 should die when killed")
            ctx.step(30) -- Allow 26*FRAMES death loot drop.

            if phase1:IsValid() then
                phase1:PushEvent("phasetransition")
            end
            ctx.step(2)

            local phase2 = find_nearby_prefab(bx, bz, 12, "alterguardian_phase2")
            ctx.assert(phase2 ~= nil and phase2:IsValid(), "Phase 1 phasetransition must spawn alterguardian_phase2")
            ctx.track(phase2)
            ctx.assert(not phase1:IsValid(), "Phase 1 entity should be removed on transition to Phase 2")

            -- Part C: Phase 2 (alterguardian_phase2) -> Phase 3 transition.
            ctx.step(5)
            -- Exit spawn invincibility cleanly via stategraph transition to idle.
            if phase2.sg:HasStateTag("noattack") then
                phase2.sg:GoToState("idle")
            end
            phase2.components.combat:SetTarget(p)
            ctx.step(20)

            local p2x, _, p2z = phase2.Transform:GetWorldPosition()
            ctx.kill(phase2, p)
            ctx.assert(phase2.components.health:IsDead(), "alterguardian_phase2 should die when killed")
            ctx.step(25)

            if phase2:IsValid() then
                phase2:PushEvent("phasetransition")
            end
            ctx.step(2)

            local phase3 = find_nearby_prefab(p2x, p2z, 12, "alterguardian_phase3")
            ctx.assert(phase3 ~= nil and phase3:IsValid(), "Phase 2 phasetransition must spawn alterguardian_phase3")
            ctx.track(phase3)
            ctx.assert(not phase2:IsValid(), "Phase 2 entity should be removed on transition to Phase 3")

            -- Part D: Phase 3 (alterguardian_phase3) -> alterguardian_phase3deadorb -> alterguardian_phase3dead -> alterguardianhat!
            ctx.step(5)
            if phase3.sg:HasStateTag("noattack") then
                phase3.sg:GoToState("idle")
            end
            phase3.components.combat:SetTarget(p)
            ctx.step(20)

            local defeated_event_fired = false
            local on_moonboss_defeated = function()
                defeated_event_fired = true
            end
            TheWorld:ListenForEvent("moonboss_defeated", on_moonboss_defeated)

            local p3x, _, p3z = phase3.Transform:GetWorldPosition()
            ctx.kill(phase3, p)
            ctx.assert(phase3.components.health:IsDead(), "alterguardian_phase3 should die when killed")
            -- StateGraph events are buffered and processed on the next tick, so wait for
            -- SGalterguardian_phase3 to enter "death" and push "moonboss_defeated".
            ctx.wait_until(function()
                return defeated_event_fired
            end, 15, "alterguardian_phase3 enters death state and pushes moonboss_defeated")
            TheWorld:RemoveEventCallback("moonboss_defeated", on_moonboss_defeated)
            ctx.assert(defeated_event_fired == true, "killing alterguardian_phase3 must push moonboss_defeated world event")

            -- Wait for Phase 3 death animation to finish and spawn alterguardian_phase3deadorb.
            local orb = nil
            ctx.wait_until(function()
                orb = find_nearby_prefab(p3x, p3z, 12, "alterguardian_phase3deadorb")
                return orb ~= nil and orb:IsValid()
            end, 160, "alterguardian_phase3 spawns alterguardian_phase3deadorb")
            ctx.assert(orb ~= nil and orb:IsValid(), "alterguardian_phase3deadorb must spawn after Phase 3 death")
            ctx.track(orb)

            -- Trigger Wagstaff orb extraction -> alterguardian_phase3dead.
            -- Note: phase3_death_pst is 60 anim frames at 27 fps = 2.22s (~67 server ticks).
            orb:PushEvent("orbtaken")
            local dead_boss = nil
            ctx.wait_until(function()
                dead_boss = find_nearby_prefab(p3x, p3z, 12, "alterguardian_phase3dead")
                return dead_boss ~= nil and dead_boss:IsValid()
            end, 120, "alterguardian_phase3deadorb becomes alterguardian_phase3dead")
            ctx.assert(dead_boss ~= nil and dead_boss:IsValid(), "alterguardian_phase3dead must spawn after orbtaken")
            ctx.track(dead_boss)

            -- Mine alterguardian_phase3dead to drop Enlightened Crown (alterguardianhat)!
            ctx.assert(dead_boss.components.workable ~= nil, "alterguardian_phase3dead must be workable (mineable)")
            dead_boss.components.workable:WorkedBy(p, TUNING.ROCKS_MINE)
            ctx.step(3)
            ctx.assert(not dead_boss:IsValid(), "alterguardian_phase3dead should be removed once mined")

            local crown = find_nearby_prefab(p3x, p3z, 12, "alterguardianhat")
            ctx.assert(crown ~= nil and crown:IsValid(), "mining alterguardian_phase3dead must drop alterguardianhat (Enlightened Crown)")

            -- Cleanup boss arena, Wagstaff post-boss, traps, and altar pieces.
            p.components.health:SetInvincible(false)
            TheWorld:PushEvent("ms_stopthemoonstorms")
            TheWorld:PushEvent("ms_despawn_wagstaff_npc_pstboss")
            ctx.clear_area(lx, lz, 30)
            ctx.clear_area(p3x, p3z, 24)
            ctx.info("03_celestial_champion_3phase complete (alterguardianhat dropped!)")
        end,
    },
}
