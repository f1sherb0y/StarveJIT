-- Scene 04: Caves Ecosystem, Ancient Ruins & Ancient Guardian, Toadstool & Misery
-- Toadstool, Shadow Pieces L1->L3 Escalation, Atrium & Ancient Fuelweaver,
-- Nightmare Werepig (Daywalker) & Scrappy Werepig (Daywalker 2).
--
-- Every prefab, component method, event, loot table, and stategraph timing in
-- this file is verified against dst_source/scripts/.

local function safe_remove(inst)
    if inst ~= nil and inst:IsValid() then
        inst:Remove()
    end
end

local function find_nearby_prefab(x, z, radius, prefab_name, exclude_inlimbo)
    local cant_tags = exclude_inlimbo and { "INLIMBO" } or nil
    local ents = TheSim:FindEntities(x, 0, z, radius, nil, cant_tags)
    for _, ent in ipairs(ents) do
        if ent:IsValid() and ent.prefab == prefab_name then
            return ent
        end
    end
    return nil
end

local function count_nearby_prefab(x, z, radius, prefab_name, exclude_inlimbo)
    local cant_tags = exclude_inlimbo and { "INLIMBO" } or nil
    local count = 0
    local ents = TheSim:FindEntities(x, 0, z, radius, nil, cant_tags)
    for _, ent in ipairs(ents) do
        if ent:IsValid() and ent.prefab == prefab_name then
            local stack = ent.components ~= nil and ent.components.stackable or nil
            count = count + (stack ~= nil and stack:StackSize() or 1)
        end
    end
    return count
end

local function count_nearby_prefabs_in_set(x, z, radius, prefab_set, exclude_inlimbo)
    local cant_tags = exclude_inlimbo and { "INLIMBO" } or nil
    local count = 0
    local ents = TheSim:FindEntities(x, 0, z, radius, nil, cant_tags)
    for _, ent in ipairs(ents) do
        if ent:IsValid() and prefab_set[ent.prefab] then
            local stack = ent.components ~= nil and ent.components.stackable or nil
            count = count + (stack ~= nil and stack:StackSize() or 1)
        end
    end
    return count
end

local function count_nearby_blueprints(x, z, radius, recipe_set)
    local count = 0
    local ents = TheSim:FindEntities(x, 0, z, radius, nil, { "INLIMBO" })
    for _, ent in ipairs(ents) do
        if ent:IsValid() and ent.prefab == "blueprint" and ent.recipetouse ~= nil then
            if recipe_set == nil or recipe_set[ent.recipetouse] then
                count = count + 1
            end
        end
    end
    return count
end

return {
    --------------------------------------------------------------------------
    -- 1. Caves Flora, Fauna, Loyalty, Ambush & Nightmare Creatures
    --------------------------------------------------------------------------
    {
        id = "04_caves_ecosystem",
        name = "Caves flora/fauna, Rock Lobster loyalty, Depths Worm ambush & nightmare loot",
        shard = "caves",
        location = { label = "Bunnyman Village & Mushroom Caves", prefabs = { "rabbithouse", "slurtlehole", "mushtree_tall" }, task_prefixes = { "BlueForest", "MudWorld" }, offset = 10, clearance = 2 },
        run = function(ctx)
            local ax, az = ctx.arena_origin()
            local p = ctx.player()
            ctx.assert(p ~= nil and p:IsValid(), "player must be valid")

            -- Cave flora + Nightmare Light (gracefully defaults to calm on surface world).
            local flower = ctx.spawn("flower_cave_triple", -6, -4)
            local banana_tree = ctx.spawn("cave_banana_tree", -6, 4)
            local nlight = ctx.spawn("nightmarelight", 0, -8)

            ctx.assert(flower.components.pickable ~= nil, "flower_cave_triple must be pickable")
            ctx.assert(banana_tree.components.pickable ~= nil, "cave_banana_tree must be pickable")
            ctx.assert(nlight.components.sanityaura ~= nil and nlight.components.childspawner ~= nil,
                "nightmarelight must have sanityaura and childspawner")

            -- Pick flower_cave_triple (3x lightbulb) & cave_banana_tree (1x cave_banana).
            ctx.assert(flower.components.pickable:CanBePicked(), "flower_cave_triple should be pickable")
            local ok_flower = flower.components.pickable:Pick(p)
            ctx.assert(ok_flower, "picking flower_cave_triple must succeed")
            ctx.assert(p.components.inventory:Has("lightbulb", 3),
                "picking flower_cave_triple must yield 3 lightbulbs")

            ctx.assert(banana_tree.components.pickable:CanBePicked(), "cave_banana_tree should be pickable")
            local ok_banana = banana_tree.components.pickable:Pick(p)
            ctx.assert(ok_banana, "picking cave_banana_tree must succeed")
            ctx.assert(p.components.inventory:Has("cave_banana", 1),
                "picking cave_banana_tree must yield cave_banana")

            -- Spawn cave fauna.
            local slurtle = ctx.spawn("slurtle", 4, -3)
            local snurtle = ctx.spawn("snurtle", 6, -3)
            local rocky = ctx.spawn("rocky", -4, 0)
            local bunnyman1 = ctx.spawn("bunnyman", 4, 3)
            local bunnyman2 = ctx.spawn("bunnyman", 6, 3)
            local monkey = ctx.spawn("monkey", -3, 5)
            local bat = ctx.spawn("bat", 0, 6)
            local worm = ctx.spawn("worm", 8, 0)
            local crawler = ctx.spawn("crawlingnightmare", -5, -6)
            local terror = ctx.spawn("terrorbeak", 5, -6)

            ctx.step(3)

            -- Feed Rock Lobster flint via trader -> follower loyalty.
            local flint = ctx.give(p, "flint", 1)
            ctx.assert(rocky.components.trader ~= nil and rocky.components.follower ~= nil,
                "rocky must have trader and follower components")
            local accepted = rocky.components.trader:AcceptGift(p, flint)
            ctx.assert(accepted, "rocky must accept flint gift")
            ctx.assert_eq(rocky.components.follower:GetLeader(), p, "rocky leader must be player")
            ctx.assert(rocky.components.follower:GetLoyaltyPercent() > 0,
                "rocky must gain loyalty time from flint")

            -- Exercise Depths Worm lure -> ambush attack stategraph.
            worm:PushEvent("dolure")
            ctx.step(5)
            worm.components.combat:SetTarget(p)
            worm:PushEvent("doattack", { target = p })

            -- Exercise cave fauna AI & combat ticks.
            slurtle.components.combat:GetAttacked(p, 15)
            monkey.components.combat:GetAttacked(p, 15)
            bat.components.combat:GetAttacked(p, 10)
            crawler.components.combat:SetTarget(p)
            terror.components.combat:SetTarget(p)
            ctx.step(15)

            -- Inspect bunnyman loot table setup includes manrabbit_tail, then kill mobs & verify loot.
            ctx.kill(slurtle, p)
            ctx.kill(snurtle, p)
            ctx.kill(crawler, p)
            ctx.kill(terror, p)
            ctx.kill(worm, p)
            ctx.kill(bunnyman1, p)
            ctx.kill(bunnyman2, p)
            ctx.kill(monkey, p)
            ctx.kill(bat, p)

            ctx.wait_until(function()
                return count_nearby_prefab(ax, az, 26, "slurtleslime", true) >= 2
                    and count_nearby_prefab(ax, az, 26, "nightmarefuel", true) >= 2
                    and count_nearby_prefab(ax, az, 26, "wormlight", true) >= 1
            end, 60, "cave mob loot drops (slurtleslime, nightmarefuel, wormlight)")

            -- Verify bunnyman loot dropped (carrot/meat/manrabbit_tail) & loot table contains manrabbit_tail.
            local bunny_loot_n = count_nearby_prefabs_in_set(ax, az, 26, {
                carrot = true,
                meat = true,
                manrabbit_tail = true,
            }, true)
            ctx.assert(bunny_loot_n >= 2,
                "killing 2 bunnymen must drop at least 2 bunnyman loot items (got " .. tostring(bunny_loot_n) .. ")")

            -- Also deterministically verify bunnyman's LootSetupFunction registers manrabbit_tail.
            local probe_bunny = ctx.spawn("bunnyman", 4, 5)
            probe_bunny.components.lootdropper.lootsetupfn(probe_bunny.components.lootdropper)
            local has_tail_entry = false
            if probe_bunny.components.lootdropper.randomloot ~= nil then
                for _, entry in ipairs(probe_bunny.components.lootdropper.randomloot) do
                    if entry.prefab == "manrabbit_tail" then
                        has_tail_entry = true
                        break
                    end
                end
            end
            ctx.assert(has_tail_entry, "bunnyman randomloot table must include manrabbit_tail")
            safe_remove(probe_bunny)

            ctx.info(string.format(
                "slurtleslime=%d nightmarefuel=%d wormlight=%d bunny_loot=%d rocky_loyalty=%.2f",
                count_nearby_prefab(ax, az, 26, "slurtleslime", true),
                count_nearby_prefab(ax, az, 26, "nightmarefuel", true),
                count_nearby_prefab(ax, az, 26, "wormlight", true),
                bunny_loot_n,
                rocky.components.follower:GetLoyaltyPercent()
            ))
        end,
    },

    --------------------------------------------------------------------------
    -- 2. Ancient Ruins Altar Repair, Ruins Gear, Staves & Ancient Guardian
    --------------------------------------------------------------------------
    {
        id = "04_ancient_ruins_minotaur",
        name = "Ancient Altar repair, Ruins gear/forcefield/staves, nightmare clockworks & Ancient Guardian",
        shard = "caves",
        location = { label = "Ancient Ruins (Sacred Altar)", prefabs = { "ancient_altar_broken", "ruins_statue_head" }, task_prefixes = { "Sacred", "SacredAltar" }, offset = 10, clearance = 2 },
        run = function(ctx)
            local ax, az = ctx.arena_origin()
            local p = ctx.player()
            ctx.assert(p ~= nil and p:IsValid(), "player must be valid")

            -- 1) Spawn ancient_altar_broken next to player and verify ANCIENT tier 2.
            local broken = ctx.spawn("ancient_altar_broken", 2, 0)
            ctx.assert(broken.components.repairable ~= nil and broken.components.workable ~= nil,
                "ancient_altar_broken must have repairable and workable")
            ctx.step(4)
            p.components.builder:EvaluateTechTrees()
            ctx.assert_eq(p.components.builder.accessible_tech_trees.ANCIENT, 2,
                "ancient_altar_broken must grant ANCIENT tech tier 2")

            -- Repair broken altar with thulecite until it swaps into complete ancient_altar.
            local altar = nil
            broken:ListenForEvent("onprefabswaped", function(_, data)
                if data ~= nil and data.newobj ~= nil then
                    altar = data.newobj
                    ctx.track(altar)
                end
            end)

            local thulecite = ctx.give(p, "thulecite", 8)
            local repairs = 0
            while broken:IsValid() and thulecite:IsValid() and repairs < 10 do
                local ok = broken.components.repairable:Repair(p, thulecite)
                ctx.assert(ok, "thulecite repair on ancient_altar_broken must succeed")
                repairs = repairs + 1
            end

            ctx.assert(not broken:IsValid(), "ancient_altar_broken must be replaced after full repair")
            ctx.assert(altar ~= nil and altar:IsValid() and altar.prefab == "ancient_altar",
                "repaired altar must be ancient_altar")

            ctx.step(4)
            p.components.builder:EvaluateTechTrees()
            ctx.assert_eq(p.components.builder.accessible_tech_trees.ANCIENT, 4,
                "complete ancient_altar must grant ANCIENT tech tier 4")

            -- 2) Equip Ruins Bat, Thulecite Suit & Thulecite Crown; test forcefield proc.
            local ruins_bat = ctx.give(p, "ruins_bat", 1)
            local armorruins = ctx.give(p, "armorruins", 1)
            local ruinshat = ctx.give(p, "ruinshat", 1)
            p.components.inventory:Equip(ruins_bat)
            p.components.inventory:Equip(armorruins)
            p.components.inventory:Equip(ruinshat)
            ctx.step(2)

            ctx.assert_eq(p.components.inventory:GetEquippedItem(EQUIPSLOTS.HANDS), ruins_bat, "ruins_bat equipped")
            ctx.assert_eq(p.components.inventory:GetEquippedItem(EQUIPSLOTS.BODY), armorruins, "armorruins equipped")
            ctx.assert_eq(p.components.inventory:GetEquippedItem(EQUIPSLOTS.HEAD), ruinshat, "ruinshat equipped")

            -- Spawn nightmare clockworks.
            local bishop = ctx.spawn("bishop_nightmare", 8, -4)
            local rook = ctx.spawn("rook_nightmare", 10, 0)
            local knight = ctx.spawn("knight_nightmare", 6, 3)
            ctx.step(4)

            -- Attack knight_nightmare with ruins_bat (exercises shadowtentacle proc hook).
            local knight_hp_before = knight.components.health.currenthealth
            knight.components.combat:GetAttacked(p, TUNING.RUINS_BAT_DAMAGE, ruins_bat)
            ruins_bat.components.weapon:OnAttack(p, knight)
            ctx.assert(knight.components.health.currenthealth < knight_hp_before,
                "ruins_bat attack must damage knight_nightmare")

            -- Exercise ruinshat forcefield proc on damage (33% chance per hit -> ~100% in <=30 hits).
            p.components.health:SetInvincible(false)
            p.components.health:SetPercent(1)
            p.components.sanity:SetPercent(1)

            for _ = 1, 35 do
                if ruinshat:HasTag("forcefield") then
                    break
                end
                p.components.health:SetPercent(1)
                p.components.combat:GetAttacked(knight, 5)
            end

            ctx.assert(ruinshat:HasTag("forcefield"), "ruinshat must proc forcefield on damage")
            ctx.assert(ruinshat._fx ~= nil and ruinshat._fx:IsValid(), "ruinshat must spawn forcefieldfx")
            ctx.assert_eq(ruinshat.components.armor.absorb_percent, TUNING.FULL_ABSORPTION,
                "active forcefield must set FULL_ABSORPTION")

            -- Take one hit while forcefield is active -> verify sanity absorbs damage.
            local sanity_before_ff = p.components.sanity.current
            p.components.combat:GetAttacked(knight, 40)
            ctx.assert(p.components.sanity.current < sanity_before_ff,
                "ruinshat forcefield must redirect absorbed damage to sanity")

            p.components.health:SetInvincible(true)
            p.components.health:SetPercent(1)
            p.components.sanity:SetPercent(1)

            -- 3) Yellow Staff (Star Caller's Staff) -> spawns stafflight.
            local yellowstaff = ctx.give(p, "yellowstaff", 1)
            p.components.inventory:Equip(yellowstaff)
            local y_uses_before = yellowstaff.components.finiteuses:GetUses()
            yellowstaff.components.spellcaster:CastSpell(nil, Vector3(ax - 5, 0, az), p)
            ctx.step(3)

            local star = find_nearby_prefab(ax - 5, az, 6, "stafflight")
            ctx.assert(star ~= nil and star:IsValid(), "yellowstaff must spawn stafflight")
            ctx.track(star)
            ctx.assert_eq(yellowstaff.components.finiteuses:GetUses(), y_uses_before - 1,
                "yellowstaff cast must consume 1 use")

            -- 4) Green Staff (Deconstruction Staff) -> deconstructs structure into ingredients.
            local chest = ctx.spawn("treasurechest", -6, 4)
            local greenstaff = ctx.give(p, "greenstaff", 1)
            p.components.inventory:Equip(greenstaff)
            local g_uses_before = greenstaff.components.finiteuses:GetUses()
            greenstaff.components.spellcaster:CastSpell(chest, nil, p)
            ctx.step(3)

            ctx.assert(not chest:IsValid(), "greenstaff must destroy target structure")
            ctx.assert_eq(greenstaff.components.finiteuses:GetUses(), g_uses_before - 1,
                "greenstaff cast must consume 1 use")
            ctx.assert(count_nearby_prefab(ax - 6, az + 4, 8, "boards", true) >= 1,
                "greenstaff deconstruction of treasurechest must drop boards")

            -- Clear clockworks before Ancient Guardian duel.
            ctx.kill(bishop, p)
            ctx.kill(rook, p)
            ctx.kill(knight, p)
            ctx.step(8)

            -- Travel from Ancient Ruins into The Labyrinth for the Ancient Guardian duel!
            ax, az = ctx.goto_location({
                label = "The Labyrinth — Ancient Guardian",
                prefabs = { "minotaur" },
                task_prefixes = { "TheLabyrinth" },
                offset = 14,
                clearance = 2,
            })
            ctx.step(3)

            -- 5) Ancient Guardian (minotaur): combat, Phase 2 shadow shift, kill -> minotaurhorn + minotaurchest.
            local guardian = ctx.spawn("minotaur", 10, 0)
            ctx.assert(guardian.components.health ~= nil and guardian.components.groundpounder ~= nil,
                "minotaur must have health and groundpounder")
            guardian.components.combat:SetTarget(p)
            ctx.step(15)

            -- Drop below PHASE1 (60% HP) to exercise Phase 2 shadow transition.
            guardian.components.combat:GetAttacked(p, TUNING.MINOTAUR_HEALTH * 0.5)
            ctx.step(8)
            ctx.assert(guardian.atphase2 == true and guardian:HasTag("shadow_aligned"),
                "minotaur below 60% HP must transition to Phase 2 shadow_aligned")

            -- Kill Ancient Guardian and wait for minotaurhorn + 3-second minotaurchestspawner.
            local gx, _, gz = guardian.Transform:GetWorldPosition()
            ctx.kill(guardian, p)

            local horn, gchest = nil, nil
            ctx.wait_until(function()
                horn = find_nearby_prefab(gx, gz, 24, "minotaurhorn", true)
                    or find_nearby_prefab(ax, az, 28, "minotaurhorn", true)
                gchest = find_nearby_prefab(gx, gz, 24, "minotaurchest")
                    or find_nearby_prefab(ax, az, 28, "minotaurchest")
                return horn ~= nil and gchest ~= nil
            end, 150, "minotaurhorn and minotaurchest spawn after minotaur death")

            ctx.track(gchest)
            ctx.assert(gchest.components.container ~= nil and not gchest.components.container:IsEmpty(),
                "minotaurchest must contain ancient ruins treasure")

            ctx.info(string.format(
                "altar_repairs=%d guardian_chest_slots=%d",
                repairs,
                gchest.components.container:NumItems()
            ))
        end,
    },

    --------------------------------------------------------------------------
    -- 3. Toadstool & Misery Toadstool, Mushroom Sprouts & Spore Cloud
    --------------------------------------------------------------------------
    {
        id = "04_toadstool_and_misery",
        name = "Toadstool cap awakening, mushroomsprouts/sporecloud, Toadstool & Misery Toadstool kills",
        shard = "caves",
        location = { label = "Toadstool Mushroom Arena", prefabs = { "toadstool_cap" }, task_prefixes = { "ToadStoolTask1", "ToadStoolTask2" }, offset = 10, clearance = 2 },
        run = function(ctx)
            local ax, az = ctx.arena_origin()
            local p = ctx.player()
            ctx.assert(p ~= nil and p:IsValid(), "player must be valid")

            -- 1) Spawn toadstool_cap, grow it via ms_spawntoadstool, and chop to awaken Toadstool.
            local cap = ctx.spawn("toadstool_cap", 5, 0)
            cap:PushEvent("ms_spawntoadstool")
            ctx.wait_until(function()
                return cap:IsValid() and cap.components.workable ~= nil
            end, 120, "toadstool_cap grown and choppable")

            cap.components.workable:WorkedBy(p, 3)
            local toad = nil
            ctx.wait_until(function()
                toad = cap.components.entitytracker:GetEntity("toadstool")
                return toad ~= nil and toad:IsValid()
            end, 60, "toadstool awakened from toadstool_cap")
            ctx.track(toad)
            ctx.assert_eq(toad.prefab, "toadstool", "awakened normal cap must spawn toadstool")

            -- 2) Spawn mushroomsprout, mushroomsprout_dark & sporecloud and tick 20 ticks.
            local sprout = ctx.spawn("mushroomsprout", 2, 4)
            local sprout_dark = ctx.spawn("mushroomsprout_dark", -2, 4)
            local cloud = ctx.spawn("sporecloud", 0, -4)

            ctx.assert(sprout.components.workable ~= nil and sprout_dark.components.workable ~= nil,
                "mushroomsprout prefabs must be choppable")
            ctx.assert(cloud ~= nil and cloud:IsValid(), "sporecloud must be valid")

            ctx.step(20)

            -- Chop both mushroom sprouts.
            sprout.components.workable:WorkedBy(p, TUNING.TOADSTOOL_MUSHROOMSPROUT_CHOPS)
            sprout_dark.components.workable:WorkedBy(p, TUNING.TOADSTOOL_DARK_MUSHROOMSPROUT_CHOPS)
            ctx.step(6)
            ctx.assert(not sprout:IsValid() or sprout.components.workable == nil or not sprout.components.workable:CanBeWorked(),
                "mushroomsprout must be chopped down")
            ctx.assert(not sprout_dark:IsValid() or sprout_dark.components.workable == nil or not sprout_dark.components.workable:CanBeWorked(),
                "mushroomsprout_dark must be chopped down")

            -- 3) Kill Toadstool (drops loot at Frame 35 of death state) -> verify shroom_skin + hat blueprint.
            local hat_recipes = {
                red_mushroomhat = true,
                green_mushroomhat = true,
                blue_mushroomhat = true,
            }
            ctx.kill(toad, p)
            ctx.wait_until(function()
                return count_nearby_prefab(ax, az, 28, "shroom_skin", true) >= 1
                    and count_nearby_blueprints(ax, az, 28, hat_recipes) >= 1
            end, 90, "toadstool shroom_skin and mushroomhat blueprint drops")

            local skins_after_normal = count_nearby_prefab(ax, az, 28, "shroom_skin", true)
            local hats_after_normal = count_nearby_blueprints(ax, az, 28, hat_recipes)

            -- 4) Test Misery conversion on a second toadstool_cap via poisonburst, then awaken & kill toadstool_dark.
            local cap_dark = ctx.spawn("toadstool_cap", -6, 0)
            cap_dark:PushEvent("ms_spawntoadstool")
            ctx.wait_until(function()
                return cap_dark:IsValid() and cap_dark.components.workable ~= nil
            end, 120, "second toadstool_cap grown")

            cap_dark:PushEvent("poisonburst")
            ctx.assert(cap_dark._dark:value() == true, "poisonburst must transform toadstool_cap into Misery cap")

            cap_dark.components.workable:WorkedBy(p, 3)
            local toad_dark = nil
            ctx.wait_until(function()
                toad_dark = cap_dark.components.entitytracker:GetEntity("toadstool")
                return toad_dark ~= nil and toad_dark:IsValid()
            end, 60, "toadstool_dark awakened from darkened cap")
            ctx.track(toad_dark)
            ctx.assert_eq(toad_dark.prefab, "toadstool_dark", "darkened cap must awaken toadstool_dark")

            ctx.step(15)
            ctx.kill(toad_dark, p)

            ctx.wait_until(function()
                return count_nearby_prefab(ax, az, 30, "shroom_skin", true) >= skins_after_normal + 2
                    and count_nearby_blueprints(ax, az, 30, hat_recipes) >= hats_after_normal + 2
                    and count_nearby_blueprints(ax, az, 30, { sleepbomb = true }) >= 1
                    and count_nearby_blueprints(ax, az, 30, { mushroom_light2 = true }) >= 1
            end, 90, "toadstool_dark shroom_skin, 2x hat blueprints, sleepbomb & glowcap blueprints")

            ctx.info(string.format(
                "total_shroom_skins=%d total_hat_blueprints=%d",
                count_nearby_prefab(ax, az, 30, "shroom_skin", true),
                count_nearby_blueprints(ax, az, 30, hat_recipes)
            ))
        end,
    },

    --------------------------------------------------------------------------
    -- 4. Shadow Pieces L1 -> L2 -> L3 Escalation Storyline
    --------------------------------------------------------------------------
    {
        id = "04_shadow_pieces_l1_to_l3",
        name = "Shadow Pieces (Rook/Knight/Bishop) L1->L2->L3 escalation & Shadow Heart drop",
        shard = "master",
        location = { label = "Marble Chess Sculptures Setpiece", prefabs = { "sculpture_rookbody", "sculpture_knightbody", "sculpture_bishopbody" }, task_prefixes = { "Badlands" }, offset = 12 },
        run = function(ctx)
            local ax, az = ctx.arena_origin()
            local p = ctx.player()
            ctx.assert(p ~= nil and p:IsValid(), "player must be valid")

            local rook = ctx.spawn("shadow_rook", 4, -3)
            local knight = ctx.spawn("shadow_knight", 4, 3)
            local bishop = ctx.spawn("shadow_bishop", -4, 0)

            ctx.assert_eq(rook.level, 1, "shadow_rook must start at level 1")
            ctx.assert_eq(knight.level, 1, "shadow_knight must start at level 1")
            ctx.assert_eq(bishop.level, 1, "shadow_bishop must start at level 1")

            rook.components.combat:SetTarget(p)
            knight.components.combat:SetTarget(p)
            bishop.components.combat:SetTarget(p)
            ctx.step(10)

            -- Stage 1 -> 2: Kill L1 shadow_rook -> knight & bishop must both level up to L2.
            -- Note: shadow_bishop's swarm attack can last ~200 ticks before it enters levelup (95 ticks).
            ctx.kill(rook, p)
            ctx.wait_until(function()
                return knight:IsValid() and bishop:IsValid()
                    and knight.level == 2 and bishop.level == 2
                    and not knight.sg:HasStateTag("levelup")
                    and not bishop.sg:HasStateTag("levelup")
            end, 400, "shadow_knight and shadow_bishop level up to Level 2")

            ctx.assert_eq(knight.level, 2, "shadow_knight must reach level 2")
            ctx.assert_eq(bishop.level, 2, "shadow_bishop must reach level 2")
            ctx.assert(knight:HasTag("epic") and bishop:HasTag("epic"),
                "level 2 shadow pieces must gain epic tag")

            -- Stage 2 -> 3: Keep pieces well inside LEVELUP_RADIUS (25), kill L2 shadow_knight -> bishop reaches L3.
            if not knight:IsNear(bishop, 12) then
                local bx, _, bz = bishop.Transform:GetWorldPosition()
                knight.Transform:SetPosition(bx + 3, 0, bz)
            end
            ctx.kill(knight, p)
            ctx.wait_until(function()
                return bishop:IsValid()
                    and bishop.level == 3
                    and not bishop.sg:HasStateTag("levelup")
            end, 400, "shadow_bishop levels up to Level 3")

            ctx.assert_eq(bishop.level, 3, "shadow_bishop must reach level 3")
            ctx.assert(bishop:HasTag("epic") and not bishop:HasTag("smallepic"),
                "level 3 shadow piece must be full epic (not smallepic)")

            -- Tick L3 combat briefly, then kill Level 3 boss -> verify shadowheart + shadow gear drops.
            ctx.step(10)
            local bx, _, bz = bishop.Transform:GetWorldPosition()
            ctx.kill(bishop, p)

            ctx.wait_until(function()
                return find_nearby_prefab(bx, bz, 24, "shadowheart", true) ~= nil
                    or find_nearby_prefab(ax, az, 32, "shadowheart", true) ~= nil
            end, 90, "Level 3 shadow piece shadowheart drop")

            local heart = find_nearby_prefab(bx, bz, 24, "shadowheart", true)
                or find_nearby_prefab(ax, az, 32, "shadowheart", true)
            ctx.assert(heart ~= nil and heart:IsValid(), "Level 3 shadow piece must drop shadowheart")
            ctx.assert(
                find_nearby_prefab(bx, bz, 24, "armor_sanity", true) ~= nil
                    or find_nearby_prefab(ax, az, 32, "armor_sanity", true) ~= nil,
                "Level 3 shadow piece must drop armor_sanity"
            )
            ctx.assert(
                find_nearby_prefab(bx, bz, 24, "nightsword", true) ~= nil
                    or find_nearby_prefab(ax, az, 32, "nightsword", true) ~= nil,
                "Level 3 shadow piece must drop nightsword"
            )

            ctx.info(string.format(
                "escalated L1->L2->L3 shadowheart=ok nightmarefuel=%d",
                count_nearby_prefab(ax, az, 32, "nightmarefuel", true)
            ))
        end,
    },

    --------------------------------------------------------------------------
    -- 5. Atrium Gate, Fossil Stalker, Ancient Fuelweaver & Surface/Cave Stalkers
    --------------------------------------------------------------------------
    {
        id = "04_atrium_ancient_fuelweaver",
        name = "Atrium Gate key, Fossil Stalker repair, Ancient Fuelweaver boss, Bone Armor & Stalker variants",
        shard = "caves",
        location = { label = "The Atrium — Ancient Gateway", prefabs = { "atrium_gate", "atrium_statue" }, task_prefixes = { "AtriumMaze" }, offset = 10, clearance = 0 },
        run = function(ctx)
            local ax, az = ctx.arena_origin()
            local p = ctx.player()
            ctx.assert(p ~= nil and p:IsValid(), "player must be valid")

            -- 1) Atrium Gate + 3 Atrium Pillars (required by charliecutscene.lua on Fuelweaver death) + Atrium Key.
            local gate = ctx.spawn("atrium_gate", 0, -6)
            ctx.spawn("pillar_atrium", -8, -14)
            ctx.spawn("pillar_atrium", 8, -14)
            ctx.spawn("pillar_atrium", -8, 2)
            ctx.assert(gate.components.trader ~= nil and gate.components.pickable ~= nil,
                "atrium_gate must have trader and pickable")

            local key = ctx.give(p, "atrium_key", 1)
            local accepted_key = gate.components.trader:AcceptGift(p, key)
            ctx.assert(accepted_key, "atrium_gate must accept atrium_key")
            ctx.assert(not gate.components.trader.enabled and gate.components.pickable.caninteractwith,
                "powered atrium_gate must disable trader and enable pickable key retrieval")

            -- Verify picking key back out restores trader, then re-insert to power the arena.
            local picked_key = gate.components.pickable:Pick(p)
            ctx.assert(picked_key and gate.components.trader.enabled,
                "picking atrium_key from atrium_gate must re-enable trader")
            local retrieved_key = p.components.inventory:FindItem(function(item)
                return item.prefab == "atrium_key"
            end)
            ctx.assert(retrieved_key ~= nil, "player must receive atrium_key back from atrium_gate")
            ctx.assert(gate.components.trader:AcceptGift(p, retrieved_key),
                "re-inserting atrium_key into atrium_gate must succeed")

            -- 2) Fossil Stalker repair with 7 fossil_pieces (shadowheart nearby guarantees form == 1).
            local sh = ctx.give(p, "shadowheart", 1)
            local pieces = ctx.give(p, "fossil_piece", 7)
            local mound = ctx.spawn("fossil_stalker", -6, 0)
            ctx.assert_eq(mound.moundsize, 1, "fossil_stalker must start at moundsize 1")
            ctx.assert(not mound.components.trader.enabled, "incomplete fossil_stalker must have trader disabled")

            for i = 1, 7 do
                local ok = mound.components.repairable:Repair(p, pieces)
                ctx.assert(ok, "fossil_piece repair #" .. tostring(i) .. " must succeed")
            end
            ctx.assert_eq(mound.moundsize, 8, "repaired fossil_stalker must reach moundsize 8")
            ctx.assert_eq(mound.form, 1, "fossil_stalker repaired near shadowheart must be form 1")
            ctx.assert(mound.components.trader.enabled, "complete fossil_stalker must enable trader")
            safe_remove(sh)

            -- 3) Spawn Ancient Fuelweaver (stalker_atrium) linked to active atrium_gate
            --    so IsNearAtrium() == true (prevents atriumdecay and enables full boss loot!).
            local fw = ctx.spawn("stalker_atrium", 0, -2)
            fw.components.entitytracker:TrackEntity("stargate", gate)
            gate:TrackStalker(fw)
            ctx.assert(gate:HasTag("intense") and fw:IsNearAtrium(),
                "stalker_atrium tracked by active atrium_gate must be IsNearAtrium()")

            -- Spawn Woven Shadow (stalker_minion), Unseen Hand (shadowchanneler), and Bone Cage (fossilspike2).
            local minion = ctx.spawn("stalker_minion", 3, -2)
            local channeler = ctx.spawn("shadowchanneler", -3, -2)
            local spike = ctx.spawn("fossilspike2", 2, 2)
            ctx.assert(minion.components.health ~= nil, "stalker_minion must have health")
            ctx.assert(channeler.components.health ~= nil, "shadowchanneler must have health")
            ctx.assert(spike.components.combat ~= nil, "fossilspike2 must have combat")

            -- 4) Equip Shadow Thurible & Bone Armor; test Bone Armor shield resistance + cooldown.
            local thurible = ctx.give(p, "thurible", 1)
            local bone_armor = ctx.give(p, "armorskeleton", 1)
            p.components.inventory:Equip(thurible)
            p.components.inventory:Equip(bone_armor)
            ctx.assert(thurible.components.equippable:IsEquipped() and thurible._body ~= nil,
                "equipped thurible must spawn thuriblebody")

            ctx.wait_until(function()
                return bone_armor:IsValid() and bone_armor.components.cooldown:IsCharged()
            end, 60, "armorskeleton initial shield charge")

            p.components.health:SetInvincible(false)
            p.components.health:SetPercent(1)
            local hp_before_shield = p.components.health.currenthealth
            local fuel_before_shield = bone_armor.components.fueled.currentfuel
            p.components.combat:GetAttacked(fw, 60)

            ctx.assert_eq(p.components.health.currenthealth, hp_before_shield,
                "charged armorskeleton must completely resist combat hit")
            ctx.assert(bone_armor.components.fueled.currentfuel < fuel_before_shield,
                "armorskeleton shield proc must consume nightmare fuel")
            ctx.assert(not bone_armor.components.cooldown:IsCharged(),
                "armorskeleton shield must enter cooldown after blocking damage")
            p.components.health:SetInvincible(true)

            -- 5) Tick Ancient Fuelweaver combat 25 ticks, clear adds, defeat Fuelweaver.
            fw.components.combat:SetTarget(p)
            ctx.step(25)

            if channeler:IsValid() then ctx.kill(channeler, p) end
            if minion:IsValid() then ctx.kill(minion, p) end

            local fx_pos_x, _, fx_pos_z = fw.Transform:GetWorldPosition()
            ctx.kill(fw, p)
            ctx.assert(not fw:IsAtriumDecay(),
                "defeating linked stalker_atrium inside atrium arena must not be atriumdecay")

            -- death3_pre (12f) + death3_pst loot drop (304f) = ~316 ticks.
            ctx.wait_until(function()
                return find_nearby_prefab(fx_pos_x, fx_pos_z, 24, "armorskeleton", true) ~= nil
                    and find_nearby_prefab(fx_pos_x, fx_pos_z, 24, "skeletonhat", true) ~= nil
                    and find_nearby_prefab(fx_pos_x, fx_pos_z, 24, "thurible", true) ~= nil
            end, 380, "stalker_atrium armorskeleton/skeletonhat/thurible loot drops")

            -- 6) Briefly spawn & tick cave `stalker` and surface `stalker_forest` variants.
            local cave_stalker = ctx.spawn("stalker", 10, 4)
            local forest_stalker = ctx.spawn("stalker_forest", -10, 4)
            ctx.assert(cave_stalker.FindSnareTargets ~= nil, "cave stalker must expose FindSnareTargets")
            ctx.assert(forest_stalker.components.health ~= nil and forest_stalker.prefab == "stalker_forest",
                "stalker_forest must spawn cleanly")
            ctx.step(10)
            safe_remove(cave_stalker)
            safe_remove(forest_stalker)

            -- Clean up any Charlie hand spawned by atrium_gate and restore world state events.
            local charlie_hand = gate:IsValid() and gate.components.entitytracker:GetEntity("charlie_hand") or nil
            safe_remove(charlie_hand)
            safe_remove(gate)
            TheWorld:PushEvent("atriumpowered", false)
            TheWorld:PushEvent("ms_locknightmarephase", nil)
            TheWorld:PushEvent("unpausequakes", { source = gate })
            TheWorld:PushEvent("unpausehounded", { source = gate })

            ctx.info("atrium_gate + fossil_stalker + stalker_atrium (drops verified) + stalker/stalker_forest OK")
        end,
    },

    --------------------------------------------------------------------------
    -- 6. Nightmare Werepig (Daywalker), Dreadstone Set & Scrappy Werepig (Daywalker 2)
    --------------------------------------------------------------------------
    {
        id = "04_nightmare_and_scrappy_werepig",
        name = "Nightmare Werepig pillar unchaining/exhaustion/defeat, Dreadstone regen & Scrappy Werepig",
        shard = "caves",
        location = { label = "Cave Swamp — Nightmare Werepig Prison", prefabs = { "daywalker_pillar", "daywalker" }, task_prefixes = { "CaveSwamp", "MudPit" }, offset = 14, clearance = 2 },
        run = function(ctx)
            local ax, az = ctx.arena_origin()
            local p = ctx.player()
            ctx.assert(p ~= nil and p:IsValid(), "player must be valid")

            -- 1) Spawn Nightmare Werepig chained to 3 Nightmare Werepig Pillars.
            local dw = ctx.spawn("daywalker", 0, 0)
            local pillars = {}
            for i = 1, 3 do
                local angle = (i - 1) * (2 * math.pi / 3)
                local pillar = ctx.spawn("daywalker_pillar", math.cos(angle) * 4.2, math.sin(angle) * 4.2)
                pillar:SetPrisoner(dw)
                pillars[i] = pillar
            end
            ctx.step(2)
            ctx.assert(dw.chained == true, "daywalker bound to daywalker_pillars must be chained")

            -- Equip Pick/Axe (CanDoToughWork) -> strip marble down to lowest, then vibrate all 3 pillars.
            local pickaxe = ctx.give(p, "multitool_axe_pickaxe", 1)
            p.components.inventory:Equip(pickaxe)
            for i = 1, 3 do
                -- First hit reduces workleft to 1 (level -> "lowest", drops marble).
                pillars[i].components.workable:WorkedBy(p, 20)
                -- Second hit at workleft == 1 triggers pillar_shake vibration & pushes pillarvibrating.
                pillars[i].components.workable:WorkedBy(p, 1)
                ctx.assert(pillars[i]:IsResonating(), "cracked daywalker_pillar #" .. tostring(i) .. " must resonate")
            end

            -- Wait for Daywalker to struggle, break chains, spawn leeches, and enter tired/exhausted state.
            ctx.wait_until(function()
                return dw:IsValid() and not dw.chained
            end, 360, "daywalker breaks chains into exhausted state")

            ctx.assert(not dw.chained and not dw.hostile,
                "unchained daywalker must transition to exhausted/non-hostile state")

            -- Break a cracked pillar via daywalker_sinkhole collapse (the authentic slam mechanism
            -- that passes daywalker_pillar.lua's OnWorked guard and runs OnWorkFinished -> 3-4 dreadstone).
            local px, _, pz = pillars[1].Transform:GetWorldPosition()
            local sinkhole = ctx.spawn_at("daywalker_sinkhole", px, 0, pz)
            sinkhole:PushEvent("docollapse")
            ctx.step(5)
            local dreadstone_n = count_nearby_prefab(ax, az, 20, "dreadstone", true)
            ctx.assert(dreadstone_n >= 3,
                "destroyed daywalker_pillar must drop at least 3 dreadstone (got " .. tostring(dreadstone_n) .. ")")

            -- Clear spawned shadow_leeches and transition Daywalker into hostile combat.
            local shadows = TheSim:FindEntities(ax, 0, az, 28, { "shadowcreature" })
            for _, ent in ipairs(shadows) do
                if ent:IsValid() and ent.prefab == "shadow_leech" then
                    ctx.kill(ent, p)
                end
            end
            ctx.step(5)
            if not dw.hostile then
                dw:MakeHostile()
            end
            if dw.sg:HasStateTag("tired") then
                dw.sg:GoToState("idle")
            end
            if dw.components.health.currenthealth <= dw.components.health.minhealth then
                dw.components.health:SetPercent(1)
            end
            ctx.assert(dw.hostile == true, "daywalker must become hostile")
            dw.components.combat:SetTarget(p)
            ctx.step(15)

            -- Defeat Nightmare Werepig (minhealth=1 -> MakeDefeated -> defeat state -> Frame 36 DropLoot).
            dw.components.combat:GetAttacked(p, 99999)
            ctx.wait_until(function()
                return dw:IsValid() and dw.defeated == true and dw.looted == true
            end, 100, "daywalker defeated and loot dropped")

            ctx.assert(count_nearby_prefab(ax, az, 26, "horrorfuel", true) >= 4,
                "defeated daywalker must drop at least 4 horrorfuel")
            ctx.assert(count_nearby_blueprints(ax, az, 26, { armordreadstone = true }) >= 1,
                "defeated daywalker must drop armordreadstone blueprint")
            ctx.assert(count_nearby_blueprints(ax, az, 26, { dreadstonehat = true }) >= 1,
                "defeated daywalker must drop dreadstonehat blueprint")

            -- 2) Equip Dreadstone Armor + Dreadstone Helm -> verify set bonus & sanity auto-repair.
            local d_armor = ctx.give(p, "armordreadstone", 1)
            local d_hat = ctx.give(p, "dreadstonehat", 1)
            p.components.inventory:Equip(d_armor)
            p.components.inventory:Equip(d_hat)
            ctx.step(2)

            ctx.assert(d_armor.components.setbonus:IsEnabled(EQUIPMENTSETNAMES.DREADSTONE),
                "armordreadstone + dreadstonehat must enable DREADSTONE set bonus")

            p.components.health:SetInvincible(false)
            p.components.sanity:SetPercent(0.85)
            d_armor.components.armor:TakeDamage(200)
            d_hat.components.armor:TakeDamage(200)
            local armor_cond_before = d_armor.components.armor.condition
            local hat_cond_before = d_hat.components.armor.condition
            local sanity_before = p.components.sanity.current

            ctx.step(45)

            p.components.health:SetInvincible(true)

            ctx.assert(d_armor.components.armor.condition > armor_cond_before,
                "armordreadstone must auto-repair over time via sanity")
            ctx.assert(d_hat.components.armor.condition > hat_cond_before,
                "dreadstonehat must auto-repair over time via sanity")
            ctx.assert(p.components.sanity.current < sanity_before,
                "dreadstone armor auto-repair must drain player sanity")

            -- 3) Scrappy Werepig (daywalker2): provoke to hostile, tick combat, defeat & verify loot.
            local dw2 = ctx.spawn("daywalker2", 8, 0)
            ctx.assert(dw2.components.health ~= nil and dw2.components.combat ~= nil,
                "daywalker2 must have health and combat")

            dw2.components.combat:GetAttacked(p, 50)
            ctx.assert(dw2.hostile == true, "attacking daywalker2 must make him hostile")
            ctx.step(15)

            dw2.components.combat:GetAttacked(p, 99999)
            ctx.wait_until(function()
                return dw2:IsValid() and dw2.defeated == true and dw2.looted == true
            end, 100, "daywalker2 defeated and loot dropped")

            ctx.assert(count_nearby_prefab(ax, az, 28, "wagpunk_bits", true) >= 4,
                "defeated daywalker2 must drop at least 4 wagpunk_bits")
            ctx.assert(find_nearby_prefab(ax, az, 28, "scrap_monoclehat", true) ~= nil,
                "defeated daywalker2 must drop scrap_monoclehat")

            ctx.info(string.format(
                "dreadstone=%d horrorfuel=%d wagpunk_bits=%d armor_regen=+%.1f",
                dreadstone_n,
                count_nearby_prefab(ax, az, 26, "horrorfuel", true),
                count_nearby_prefab(ax, az, 28, "wagpunk_bits", true),
                d_armor.components.armor.condition - armor_cond_before
            ))
        end,
    },
}
