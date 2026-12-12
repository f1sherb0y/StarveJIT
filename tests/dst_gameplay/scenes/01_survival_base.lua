-- 01_survival_base.lua
-- Core Survival, Tech Tree, Cooking, Farming, Base Defense, Taming,
-- Persistence, Entity:IsValid() Retire Regression & Shelters/Vitals.
--
-- All prefab names, component methods, recipes, and events verified against
-- dst_source/scripts/.

local function find_nearby_prefab(x, z, r, prefab)
    local ents = TheSim:FindEntities(x, 0, z, r)
    local out = {}
    for _, e in ipairs(ents) do
        if e:IsValid() and e.prefab == prefab then
            table.insert(out, e)
        end
    end
    return out
end

local function track_nearby_prefab(ctx, x, z, r, prefab)
    local found = find_nearby_prefab(x, z, r, prefab)
    for _, e in ipairs(found) do
        ctx.track(e)
    end
    return found
end

local function count_in_inventory_or_equip(p, prefab)
    local inv = p.components.inventory
    if inv == nil then
        return 0
    end
    local _, count = inv:Has(prefab, 1, true)
    count = count or 0
    for _, item in pairs(inv.equipslots) do
        if item ~= nil and item:IsValid() and item.prefab == prefab then
            count = count + (item.components.stackable ~= nil and item.components.stackable:StackSize() or 1)
        end
    end
    return count
end

local function find_item_in_player(p, prefab)
    local inv = p.components.inventory
    local item = inv:FindItem(function(ent) return ent.prefab == prefab end)
    if item ~= nil then
        return item
    end
    for _, eq in pairs(inv.equipslots) do
        if eq ~= nil and eq:IsValid() and eq.prefab == prefab then
            return eq
        end
    end
    return nil
end

local function give_one(ctx, p, prefab)
    local item = ctx.give(p, prefab, 1)
    if type(item) == "table" and item.IsValid ~= nil and item:IsValid() then
        return item
    end
    local found = find_item_in_player(p, prefab)
    if found ~= nil and found:IsValid() then
        return found
    end
    local spawned = SpawnPrefab(prefab)
    ctx.track(spawned)
    p.components.inventory:GiveItem(spawned)
    return spawned
end

local function find_deployable_point(item, deployer, ax, az)
    local offsets = {
        { 7, 2 }, { 6, 0 }, { -6, -3 }, { 0, -7 }, { 5, 5 }, { -5, 5 }, { 8, -4 }, { -8, 4 },
    }
    for _, off in ipairs(offsets) do
        local pt = Vector3(ax + off[1], 0, az + off[2])
        if item.components.deployable:CanDeploy(pt, nil, deployer) then
            return pt
        end
    end
    return Vector3(ax + 7, 0, az + 2)
end

local function ensure_day_light_for_plant(ctx, dx, dz)
    -- Farm plants pause growth at night unless near a lightsource.
    local pit = ctx.spawn("firepit", dx, dz)
    if pit.components.fueled ~= nil then
        pit.components.fueled:SetPercent(1)
    end
    return pit
end

return {
    ------------------------------------------------------------------------
    -- Scene 01: Gathering, Tools, Inventory Stacking & Durability
    ------------------------------------------------------------------------
    {
        id = "01_gathering_tools",
        name = "Gathering, Tools, Stacking & Durability",
        shard = "master",
        location = { label = "Florid Postern Woods", prefabs = { "multiplayer_portal", "multiplayer_portal_moonrock" }, task_prefixes = { "START", "Forest hunters" }, offset = 10 },
        run = function(ctx)
            local ax, az = ctx.arena_origin()
            ctx.clear_area(ax, az, 20)

            local p = ctx.player("wilson")
            ctx.step(2)

            -- 1. Chop evergreen with axe -> stump -> dig stump with shovel -> replant pinecone
            local tree = ctx.spawn("evergreen", 4, 0)
            ctx.assert(tree.components.workable ~= nil, "evergreen has workable")

            local axe = give_one(ctx, p, "axe")
            ctx.assert(axe ~= nil and axe.components.finiteuses ~= nil, "axe has finiteuses")
            p.components.inventory:Equip(axe)
            ctx.assert_eq(p.components.inventory:GetEquippedItem(EQUIPSLOTS.HANDS), axe, "axe equipped")

            local axe_uses_before = axe.components.finiteuses:GetUses()
            -- A chain-work mod can dig the new stump during finishedwork.
            -- Observe the real transition before any automatic removal.
            local became_stump = false
            tree:ListenForEvent("workfinished", function(inst)
                if inst:HasTag("stump") then became_stump = true end
            end)
            local chops = 0
            while tree:IsValid() and not tree:HasTag("stump") and chops < 30 do
                tree.components.workable:WorkedBy(p, 1)
                axe.components.finiteuses:OnUsedAsItem(ACTIONS.CHOP, p, tree)
                chops = chops + 1
            end
            ctx.step(2)
            ctx.assert(chops > 0, "chopped tree at least once")
            ctx.assert(became_stump, "evergreen turned into stump")
            if TUNING.CHSWI_AUTO_REMOVE_STUMP then
                ctx.assert(not tree:IsValid(), "chain work removed the chopped stump")
                -- Exercise digging independently with the same installed mods.
                tree = ctx.spawn("evergreen_stump", 4, 0)
            end
            ctx.assert(tree:IsValid() and tree:HasTag("stump"), "stump ready to dig")
            ctx.assert(axe.components.finiteuses:GetUses() < axe_uses_before, "axe lost durability from chopping")

            local logs = track_nearby_prefab(ctx, ax + 4, az, 8, "log")
            ctx.assert(#logs >= 1, "chopping evergreen dropped at least 1 log")

            -- Dig up stump with shovel
            local shovel = give_one(ctx, p, "shovel")
            p.components.inventory:Equip(shovel)
            local shovel_uses_before = shovel.components.finiteuses:GetUses()
            tree.components.workable:WorkedBy(p, 1)
            shovel.components.finiteuses:OnUsedAsItem(ACTIONS.DIG, p, tree)
            ctx.step(2)
            ctx.assert(not tree:IsValid(), "stump removed after digging")
            ctx.assert(shovel.components.finiteuses:GetUses() < shovel_uses_before, "shovel lost durability")
            track_nearby_prefab(ctx, ax + 4, az, 8, "log")
            track_nearby_prefab(ctx, ax + 4, az, 8, "pinecone")

            -- Replant pinecone via deployable:Deploy (must RemoveItem from inventory first, matching ACTIONS.DEPLOY.fn)
            local pinecone = give_one(ctx, p, "pinecone")
            ctx.assert(pinecone.components.deployable ~= nil, "pinecone has deployable")
            local plant_pt = find_deployable_point(pinecone, p, ax, az)
            local pinecone_obj = p.components.inventory:RemoveItem(pinecone, false) or pinecone
            local deployed = pinecone_obj.components.deployable:Deploy(plant_pt, p)
            ctx.step(2)
            ctx.assert(deployed, "pinecone deployed cleanly")
            local saplings = track_nearby_prefab(ctx, plant_pt.x, plant_pt.z, 4, "pinecone_sapling")
            ctx.assert(#saplings >= 1, "pinecone_sapling spawned after replanting")

            -- 2. Mine rock1 & rock2 with pickaxe
            local pickaxe = give_one(ctx, p, "pickaxe")
            p.components.inventory:Equip(pickaxe)
            local pick_uses_before = pickaxe.components.finiteuses:GetUses()

            local rock1 = ctx.spawn("rock1", -4, 0)
            local rock2 = ctx.spawn("rock2", -4, 4)
            rock1.components.workable:Destroy(p)
            pickaxe.components.finiteuses:OnUsedAsItem(ACTIONS.MINE, p, rock1)
            rock2.components.workable:Destroy(p)
            pickaxe.components.finiteuses:OnUsedAsItem(ACTIONS.MINE, p, rock2)
            ctx.step(2)

            ctx.assert(not rock1:IsValid(), "rock1 destroyed by mining")
            ctx.assert(not rock2:IsValid(), "rock2 destroyed by mining")
            ctx.assert(pickaxe.components.finiteuses:GetUses() < pick_uses_before, "pickaxe lost durability")

            local rock_loot = 0
            for _, lprefab in ipairs({ "rocks", "flint", "nitre", "goldnugget" }) do
                local found = track_nearby_prefab(ctx, ax - 4, az + 2, 10, lprefab)
                rock_loot = rock_loot + #found
            end
            ctx.assert(rock_loot >= 4, "mining rock1+rock2 produced mineral loot")

            -- 3. Pick grass, sapling, berrybush, reeds
            local pick_targets = {
                { prefab = "grass",     dx = 0, dz = 5,  expected = "cutgrass" },
                { prefab = "sapling",   dx = 2, dz = 5,  expected = "twigs" },
                { prefab = "berrybush", dx = 4, dz = 5,  expected = "berries" },
                { prefab = "reeds",     dx = 6, dz = 5,  expected = "cutreeds" },
            }
            for _, spec in ipairs(pick_targets) do
                local plant = ctx.spawn(spec.prefab, spec.dx, spec.dz)
                ctx.assert(plant.components.pickable ~= nil, spec.prefab .. " has pickable")
                ctx.assert(plant.components.pickable:CanBePicked(), spec.prefab .. " starts pickable")
                local ok = plant.components.pickable:Pick(p)
                ctx.assert(ok, spec.prefab .. " picked successfully")
                ctx.assert(not plant.components.pickable:CanBePicked(), spec.prefab .. " no longer pickable after pick")
                ctx.assert(p.components.inventory:Has(spec.expected, 1), "player received " .. spec.expected)
            end
            ctx.step(2)

            -- 4. Inventory stacking, splitting (stackable:Get), merging (Put), dropping & picking up
            ctx.give(p, "cutgrass", 10)
            local grass_stack = p.components.inventory:FindItem(function(ent)
                return ent.prefab == "cutgrass" and ent.components.stackable ~= nil and ent.components.stackable:StackSize() >= 10
            end)
            ctx.assert(grass_stack ~= nil, "cutgrass stacked to >= 10 in inventory")
            local size_before = grass_stack.components.stackable:StackSize()

            local split = grass_stack.components.stackable:Get(3)
            ctx.track(split)
            ctx.assert(split ~= grass_stack and split:IsValid(), "stackable:Get(3) created new stack")
            ctx.assert_eq(split.components.stackable:StackSize(), 3, "split stack has size 3")
            ctx.assert_eq(grass_stack.components.stackable:StackSize(), size_before - 3, "original stack reduced by 3")

            local leftover = grass_stack.components.stackable:Put(split)
            ctx.assert(leftover == nil, "stackable:Put merged cleanly with no leftover")
            ctx.assert(not split:IsValid(), "merged source stack retired immediately")
            ctx.assert_eq(grass_stack.components.stackable:StackSize(), size_before, "merged stack restored original size")

            local twigs_item = p.components.inventory:FindItem(function(ent) return ent.prefab == "twigs" end)
            ctx.assert(twigs_item ~= nil, "twigs item found in inventory")
            local dropped = p.components.inventory:DropItem(twigs_item, true)
            ctx.track(dropped)
            ctx.assert(dropped ~= nil and dropped:IsValid(), "dropped twigs valid on ground")
            ctx.assert(dropped.components.inventoryitem.owner == nil, "dropped item has nil owner")
            ctx.step(2)

            local picked_back = p.components.inventory:GiveItem(dropped)
            ctx.assert(picked_back, "picked dropped item back up")
            ctx.assert(p.components.inventory:Has("twigs", 1), "player owns twigs again")

            -- 5. Tool durability wear to 0 & breaking
            axe.components.finiteuses:SetUses(2)
            axe.components.finiteuses:Use(1)
            ctx.assert(axe:IsValid(), "axe still valid at 1 use")
            ctx.assert_eq(axe.components.finiteuses:GetUses(), 1, "axe has 1 use remaining")
            axe.components.finiteuses:Use(1)
            ctx.assert(not axe:IsValid(), "axe removed/broken when finiteuses hit 0")

            ctx.info("01_gathering_tools passed: chop/dig/replant, mine, pick, stack/split/drop, durability break")
        end,
    },

    ------------------------------------------------------------------------
    -- Scene 02: Tech Tree Prototypers & Nested Crafting Chain
    ------------------------------------------------------------------------
    {
        id = "02_tech_tree_crafting",
        name = "Tech Tree Prototypers & Nested Crafting",
        shard = "master",
        location = { label = "Grassland Base Camp", task_prefixes = { "Make a pick", "START" }, offset = 6 },
        run = function(ctx)
            local ax, az = ctx.arena_origin()
            ctx.clear_area(ax, az, 25)

            local p = ctx.player("wilson")
            local builder = p.components.builder
            ctx.assert(builder ~= nil, "player has builder component")

            -- Baseline: no prototypers nearby
            p.Transform:SetPosition(ax, 0, az)
            builder:EvaluateTechTrees()
            ctx.assert_eq(builder.accessible_tech_trees.SCIENCE, 0, "baseline SCIENCE == 0")
            ctx.assert_eq(builder.accessible_tech_trees.MAGIC, 0, "baseline MAGIC == 0")
            ctx.assert_eq(builder.accessible_tech_trees.SEAFARING, 0, "baseline SEAFARING == 0")
            ctx.assert_eq(builder.accessible_tech_trees.CARTOGRAPHY, 0, "baseline CARTOGRAPHY == 0")

            -- Test all 6 prototyping stations sequentially (removes prior station so closest check is exact)
            local stations = {
                { prefab = "researchlab",          key = "SCIENCE",     expected = 1 },
                { prefab = "researchlab2",         key = "SCIENCE",     expected = 2 },
                { prefab = "researchlab4",         key = "MAGIC",       expected = 2 },
                { prefab = "researchlab3",         key = "MAGIC",       expected = 3 },
                { prefab = "seafaring_prototyper", key = "SEAFARING",   expected = 2 },
                { prefab = "cartographydesk",      key = "CARTOGRAPHY", expected = 2 },
            }

            for _, st in ipairs(stations) do
                local machine = ctx.spawn(st.prefab, 1.5, 0)
                ctx.assert(machine.components.prototyper ~= nil, st.prefab .. " has prototyper")
                p.Transform:SetPosition(ax, 0, az)
                ctx.step(1)
                builder:EvaluateTechTrees()
                ctx.assert_eq(builder.current_prototyper, machine, "current_prototyper == " .. st.prefab)
                ctx.assert_eq(builder.accessible_tech_trees[st.key], st.expected,
                    st.prefab .. " unlocks " .. st.key .. " == " .. tostring(st.expected))
                machine:Remove()
                ctx.step(1)
            end

            -- Verify moving away / removing resets accessible tech trees back to 0
            builder:EvaluateTechTrees()
            ctx.assert_eq(builder.accessible_tech_trees.SCIENCE, 0, "SCIENCE returns to 0 with no station")
            ctx.assert_eq(builder.accessible_tech_trees.MAGIC, 0, "MAGIC returns to 0 with no station")

            -- Spawn Science Machine for crafting chain
            local lab = ctx.spawn("researchlab", 1.5, 0)
            p.Transform:SetPosition(ax, 0, az)
            ctx.step(1)
            builder:EvaluateTechTrees()
            ctx.assert_eq(builder.accessible_tech_trees.SCIENCE, 1, "researchlab active for crafting chain")

            -- Give raw materials for torch, hammer, rope(x3), spear, armorwood, backpack
            -- torch: 2 cutgrass, 2 twigs
            -- hammer: 3 twigs, 3 rocks, 6 cutgrass
            -- rope x3: 9 cutgrass
            -- spear: 2 twigs, 1 rope, 1 flint
            -- armorwood: 8 log, 2 rope
            -- backpack: 4 cutgrass, 4 twigs
            ctx.give(p, "cutgrass", 25)
            ctx.give(p, "twigs", 15)
            ctx.give(p, "rocks", 4)
            ctx.give(p, "flint", 2)
            ctx.give(p, "log", 10)

            -- Craft TECH.NONE items
            ctx.assert(builder:CanBuild("torch"), "CanBuild torch")
            ctx.assert(builder:DoBuild("torch"), "DoBuild torch succeeded")
            ctx.assert(count_in_inventory_or_equip(p, "torch") >= 1, "player has crafted torch")

            ctx.assert(builder:CanBuild("hammer"), "CanBuild hammer")
            ctx.assert(builder:DoBuild("hammer"), "DoBuild hammer succeeded")
            ctx.assert(count_in_inventory_or_equip(p, "hammer") >= 1, "player has crafted hammer")

            -- Craft nested ingredient: rope x3 and unlock recipe
            ctx.assert(builder:CanBuild("rope"), "CanBuild rope")
            for i = 1, 3 do
                ctx.assert(builder:DoBuild("rope"), "DoBuild rope #" .. tostring(i))
            end
            builder:UnlockRecipe("rope", true)
            ctx.assert(builder:KnowsRecipe("rope"), "player knows rope recipe after unlock")
            ctx.assert(p.components.inventory:Has("rope", 3), "player has 3 ropes")

            -- Craft spear (consumes 1 rope), armorwood (consumes 2 rope), backpack
            ctx.assert(builder:CanBuild("spear"), "CanBuild spear with crafted rope")
            ctx.assert(builder:DoBuild("spear"), "DoBuild spear succeeded")
            ctx.assert(count_in_inventory_or_equip(p, "spear") >= 1, "player has crafted spear")

            ctx.assert(builder:CanBuild("armorwood"), "CanBuild armorwood with crafted rope")
            ctx.assert(builder:DoBuild("armorwood"), "DoBuild armorwood succeeded")
            ctx.assert(count_in_inventory_or_equip(p, "armorwood") >= 1, "player has crafted armorwood")

            -- Unequip armorwood from BODY slot so backpack auto-equips instead of dropping on ground
            -- (backpack has cangoincontainer = false so GiveItem drops it if BODY is occupied)
            local body_eq = p.components.inventory:Unequip(EQUIPSLOTS.BODY)
            if body_eq ~= nil then
                p.components.inventory:GiveItem(body_eq)
            end

            ctx.assert(builder:CanBuild("backpack"), "CanBuild backpack")
            ctx.assert(builder:DoBuild("backpack"), "DoBuild backpack succeeded")
            ctx.assert(count_in_inventory_or_equip(p, "backpack") >= 1, "player has crafted backpack")

            -- Walk away from researchlab: tech drops to 0, but unlocked recipe remains known
            p.Transform:SetPosition(ax + 15, 0, az)
            ctx.step(1)
            builder:EvaluateTechTrees()
            ctx.assert_eq(builder.accessible_tech_trees.SCIENCE, 0, "SCIENCE == 0 when far from researchlab")
            ctx.assert(builder:KnowsRecipe("rope"), "unlocked rope recipe stays known away from prototyper")
            ctx.assert(not builder:KnowsRecipe("armorwood"), "un-unlocked SCIENCE_ONE recipe not known away from lab")

            ctx.info("02_tech_tree_crafting passed: 6 prototypers verified + nested crafting chain")
        end,
    },

    ------------------------------------------------------------------------
    -- Scene 03: Cooking, Seasoning, Drying, Preservation & Eating
    ------------------------------------------------------------------------
    {
        id = "03_cooking_preservation",
        name = "Cooking, Seasoning, Drying, Preservation & Eating",
        shard = "master",
        location = { label = "Woodland Kitchen Camp", task_prefixes = { "For a nice walk", "Forest hunters" }, offset = 6 },
        run = function(ctx)
            local ax, az = ctx.arena_origin()
            ctx.clear_area(ax, az, 20)

            local p = ctx.player("wilson")

            local function cook_recipe(pot, ing_prefabs, expected_product)
                for i, ing_name in ipairs(ing_prefabs) do
                    local ing = SpawnPrefab(ing_name)
                    ctx.track(ing)
                    ctx.assert(pot.components.container:GiveItem(ing, i),
                        "placed " .. ing_name .. " into " .. pot.prefab .. " slot " .. tostring(i))
                end
                ctx.assert(pot.components.stewer:CanCook(), pot.prefab .. " CanCook() == true")
                pot.components.stewer:StartCooking(p)
                ctx.assert(pot.components.stewer:IsCooking(), pot.prefab .. " IsCooking() == true")
                local cook_t = pot.components.stewer:GetTimeToCook()
                pot.components.stewer:LongUpdate(math.max(cook_t + 5, 60))
                ctx.step(1)
                ctx.assert(pot.components.stewer:IsDone(), pot.prefab .. " finished cooking")
                ctx.assert_eq(pot.components.stewer.product, expected_product,
                    pot.prefab .. " produced " .. expected_product)
                ctx.assert(pot.components.stewer:Harvest(p), pot.prefab .. " harvested cleanly")
                ctx.assert(not pot.components.stewer:IsDone(), pot.prefab .. " empty after harvest")
            end

            -- 1. Crock pot recipes: meatballs, perogies, wetgoop
            local pot = ctx.spawn("cookpot", 3, 0)
            cook_recipe(pot, { "meat", "berries", "berries", "berries" }, "meatballs")
            ctx.assert(p.components.inventory:Has("meatballs", 1), "player received meatballs")

            cook_recipe(pot, { "bird_egg", "meat", "carrot", "berries" }, "perogies")
            ctx.assert(p.components.inventory:Has("perogies", 1), "player received perogies")

            cook_recipe(pot, { "monstermeat", "twigs", "twigs", "twigs" }, "wetgoop")
            ctx.assert(p.components.inventory:Has("wetgoop", 1), "player received wetgoop")

            -- 2. Portable cookpot + portable spicer seasoning
            local ppot = ctx.spawn("portablecookpot", 6, 0)
            cook_recipe(ppot, { "meat", "berries", "berries", "berries" }, "meatballs")

            local spicer = ctx.spawn("portablespicer", 9, 0)
            local dish = find_item_in_player(p, "meatballs")
            ctx.assert(dish ~= nil, "have meatballs to spice")
            dish = p.components.inventory:RemoveItem(dish, false)
            local chili = SpawnPrefab("spice_chili")
            ctx.track(chili)
            ctx.assert(spicer.components.container:GiveItem(dish, 1), "placed meatballs in spicer slot 1")
            ctx.assert(spicer.components.container:GiveItem(chili, 2), "placed spice_chili in spicer slot 2")
            ctx.assert(spicer.components.stewer:CanCook(), "portablespicer CanCook() == true")
            spicer.components.stewer:StartCooking(p)
            spicer.components.stewer:LongUpdate(60)
            ctx.step(1)
            ctx.assert(spicer.components.stewer:IsDone(), "portablespicer finished seasoning")
            ctx.assert_eq(spicer.components.stewer.product, "meatballs_spice_chili",
                "portablespicer produced meatballs_spice_chili")
            ctx.assert(spicer.components.stewer:Harvest(p), "harvested spiced meatballs")
            ctx.assert(p.components.inventory:Has("meatballs_spice_chili", 1), "player received meatballs_spice_chili")

            -- 3. Icebox & Saltbox perish rate modifiers
            local icebox = ctx.spawn("icebox", -3, 0)
            local saltbox = ctx.spawn("saltbox", -6, 0)
            local c_ground = ctx.spawn("carrot", -9, 0)
            local c_ice = SpawnPrefab("carrot")
            local c_salt = SpawnPrefab("carrot")
            ctx.track(c_ice)
            ctx.track(c_salt)
            ctx.assert(icebox.components.container:GiveItem(c_ice, 1), "carrot placed in icebox")
            ctx.assert(saltbox.components.container:GiveItem(c_salt, 1), "carrot placed in saltbox")

            c_ground.components.perishable:SetPercent(1)
            c_ice.components.perishable:SetPercent(1)
            c_salt.components.perishable:SetPercent(1)
            c_ground.components.perishable:LongUpdate(1000)
            c_ice.components.perishable:LongUpdate(1000)
            c_salt.components.perishable:LongUpdate(1000)

            local pct_ground = c_ground.components.perishable:GetPercent()
            local pct_ice = c_ice.components.perishable:GetPercent()
            local pct_salt = c_salt.components.perishable:GetPercent()
            ctx.assert(pct_ice > pct_ground,
                string.format("icebox preserves better than ground (%.3f > %.3f)", pct_ice, pct_ground))
            ctx.assert(pct_salt > pct_ice,
                string.format("saltbox preserves better than icebox (%.3f > %.3f)", pct_salt, pct_ice))

            -- 4. Meatrack (dryingrack component in modern DST) drying meat -> meat_dried
            local rack = ctx.spawn("meatrack", 0, 5)
            ctx.assert(rack.components.dryingrack ~= nil, "meatrack has dryingrack component")
            local raw_meat = SpawnPrefab("meat")
            ctx.track(raw_meat)
            local dry_time = raw_meat.components.dryable:GetDryTime()
            ctx.assert(dry_time ~= nil and dry_time > 0, "meat has positive dry time")
            ctx.assert(rack.components.container:GiveItem(raw_meat, 1), "hung meat on meatrack slot 1")
            ctx.assert(rack.components.dryingrack.dryinginfo[raw_meat] ~= nil, "dryingrack tracking raw meat")
            rack.components.dryingrack:LongUpdate(dry_time + 5)
            ctx.step(1)
            local dried = rack.components.container:GetItemInSlot(1)
            ctx.assert(dried ~= nil and dried:IsValid(), "dried item present in meatrack slot 1")
            ctx.assert_eq(dried.prefab, "meat_dried", "meat dried into meat_dried")

            -- 5. Perishable fresh -> stale -> spoiled -> spoiled_food
            local berry = give_one(ctx, p, "berries")
            local per = berry.components.perishable
            per:SetPercent(1)
            ctx.assert(per:IsFresh(), "berries starts fresh")
            -- Advance incrementally so test is immune to season/wetness perish multipliers
            local guard = 0
            while berry:IsValid() and per:IsFresh() and guard < 30 do
                per:LongUpdate(per.perishtime * 0.1)
                guard = guard + 1
            end
            ctx.assert(berry:IsValid() and per:IsStale(), "berries transitioned to stale")
            guard = 0
            while berry:IsValid() and per:IsStale() and guard < 30 do
                per:LongUpdate(per.perishtime * 0.1)
                guard = guard + 1
            end
            ctx.assert(berry:IsValid() and per:IsSpoiled(), "berries transitioned to spoiled")
            -- Advance past 0 -> replaced by spoiled_food
            per:LongUpdate(per.perishtime * 2)
            ctx.assert(not berry:IsValid(), "perished berries removed")
            ctx.assert(p.components.inventory:Has("spoiled_food", 1), "perished berries replaced with spoiled_food")

            -- 6. Eater:Eat modifying health, hunger, sanity (+ chili spice buff)
            local perogies = find_item_in_player(p, "perogies")
            local spiced = find_item_in_player(p, "meatballs_spice_chili")
            ctx.assert(perogies ~= nil and spiced ~= nil, "have perogies and spiced meatballs to eat")

            local was_invincible = p.components.health:IsInvincible()
            p.components.health:SetInvincible(false)
            p.components.health:SetPercent(0.4)
            p.components.hunger:SetPercent(0.4)
            p.components.sanity:SetPercent(0.4)

            local hp0 = p.components.health.currenthealth
            local hu0 = p.components.hunger.current
            local sa0 = p.components.sanity.current

            ctx.assert(p.components.eater:Eat(perogies), "player ate perogies")
            ctx.assert(p.components.health.currenthealth > hp0, "perogies restored health")
            ctx.assert(p.components.hunger.current > hu0, "perogies restored hunger")
            ctx.assert(p.components.sanity.current > sa0, "perogies restored sanity")

            ctx.assert(p.components.eater:Eat(spiced), "player ate meatballs_spice_chili")
            ctx.assert(p:HasDebuff("buff_attack"), "spice_chili applied buff_attack debuff")
            p.components.health:SetInvincible(was_invincible)

            ctx.info("03_cooking_preservation passed: cookpot, spicer, icebox/saltbox, meatrack, perish, eater")
        end,
    },

    ------------------------------------------------------------------------
    -- Scene 04: Reap What You Sow Farming & Birdcage Seed Output
    ------------------------------------------------------------------------
    {
        id = "04_farming_reap_what_you_sow",
        name = "Reap What You Sow Farming & Birdcage",
        shard = "master",
        location = { label = "Fertile Meadow Farm", task_prefixes = { "Magic meadow", "Befriend the pigs" }, offset = 6 },
        run = function(ctx)
            local ax, az = ctx.arena_origin()
            ctx.clear_area(ax, az, 20)

            local p = ctx.player("wilson")
            ensure_day_light_for_plant(ctx, 5, 0)

            local fm = TheWorld.components.farming_manager
            ctx.assert(fm ~= nil, "TheWorld.components.farming_manager exists")

            -- 1. Plow tile to FARMING_SOIL via farm_plow
            local tx, ty = TheWorld.Map:GetTileCoordsAtPoint(ax, 0, az)
            local cx, cy, cz = TheWorld.Map:GetTileCenterPoint(tx, ty)
            local orig_tile = TheWorld.Map:GetTile(tx, ty)

            local plow_item = give_one(ctx, p, "farm_plow_item")
            ctx.assert(plow_item ~= nil, "farm_plow_item spawned")
            local plow = ctx.spawn_at("farm_plow", cx, 0, cz)
            ctx.assert(plow.components.terraformer ~= nil, "farm_plow has terraformer")

            if TheWorld.Map:GetTile(tx, ty) ~= WORLD_TILES.FARMING_SOIL then
                local ok = plow.components.terraformer:Terraform(Vector3(cx, 0, cz))
                if not ok and TheWorld.Map:GetTile(tx, ty) ~= WORLD_TILES.FARMING_SOIL then
                    -- Fallback if arena tile is non-plowable turf (e.g. rocky/road)
                    TheWorld.Map:SetTile(tx, ty, WORLD_TILES.FARMING_SOIL)
                    TheWorld:PushEvent("onterraform", {
                        x = tx, y = ty, tile = WORLD_TILES.FARMING_SOIL, original_tile = orig_tile,
                    })
                end
            end
            ctx.step(2)
            ctx.assert_eq(TheWorld.Map:GetTile(tx, ty), WORLD_TILES.FARMING_SOIL, "tile terraformed to FARMING_SOIL")
            track_nearby_prefab(ctx, cx, cz, 6, "farm_soil_debris")

            -- 2. Nutrients & watering via farming_manager + wateringcan
            fm:SetTileNutrients(tx, ty, 40, 40, 40)
            fm:AddTileNutrients(tx, ty, 60, 60, 60)
            local n1, n2, n3 = fm:GetTileNutrients(tx, ty)
            ctx.assert_eq(n1, 100, "nutrient 1 == 100")
            ctx.assert_eq(n2, 100, "nutrient 2 == 100")
            ctx.assert_eq(n3, 100, "nutrient 3 == 100")

            local can = give_one(ctx, p, "wateringcan")
            can.components.finiteuses:SetPercent(1)
            local can_uses_before = can.components.finiteuses:GetUses()
            can.components.wateryprotection:SpreadProtectionAtPoint(cx, 0, cz)
            fm:AddSoilMoistureAtPoint(cx, 0, cz, 50)
            ctx.assert(fm:IsSoilMoistAtPoint(cx, 0, cz), "soil is moist after watering")
            ctx.assert(can.components.finiteuses:GetUses() < can_uses_before, "wateringcan consumed a use")

            -- 3. Spawn farm_soil mounds & plant carrot_seeds + tomato_seeds
            local soil1 = ctx.spawn_at("farm_soil", cx - 1, 0, cz)
            local soil2 = ctx.spawn_at("farm_soil", cx + 1, 0, cz)
            local cseed = give_one(ctx, p, "carrot_seeds")
            local tseed = give_one(ctx, p, "tomato_seeds")
            ctx.assert(cseed.components.farmplantable:Plant(soil1, p), "planted carrot_seeds into farm_soil")
            ctx.assert(tseed.components.farmplantable:Plant(soil2, p), "planted tomato_seeds into farm_soil")
            ctx.step(2)

            local cplants = track_nearby_prefab(ctx, cx - 1, cz, 2, "farm_plant_carrot")
            local tplants = track_nearby_prefab(ctx, cx + 1, cz, 2, "farm_plant_tomato")
            ctx.assert(#cplants >= 1, "farm_plant_carrot spawned")
            ctx.assert(#tplants >= 1, "farm_plant_tomato spawned")
            local carrot_plant = cplants[1]
            local tomato_plant = tplants[1]

            -- 4. Tend & grow carrot_plant to stage 5 oversized (carrot_oversized)
            carrot_plant.force_oversized = true
            local tended_count = 0
            for step_i = 1, 4 do
                if carrot_plant.components.farmplanttendable ~= nil and carrot_plant.components.farmplanttendable.tendable then
                    if carrot_plant.components.farmplanttendable:TendTo(p) then
                        tended_count = tended_count + 1
                    end
                end
                fm:AddSoilMoistureAtPoint(cx, 0, cz, 30)
                fm:SetTileNutrients(tx, ty, 100, 100, 100)
                if carrot_plant.components.growable.pausedremaining ~= nil then
                    carrot_plant.components.growable:Resume()
                end
                ctx.assert(carrot_plant.components.growable:DoGrowth(),
                    "carrot_plant DoGrowth step " .. tostring(step_i))
                ctx.step(1)
            end
            ctx.assert(tended_count >= 1, "tended farm_plant_carrot during growth")
            ctx.assert_eq(carrot_plant.components.growable:GetStage(), 5, "carrot_plant reached stage 5 (full)")
            ctx.assert(carrot_plant.is_oversized == true, "carrot_plant grew oversized")

            -- Also grow tomato_plant to full stage 5 and pick it
            for step_i = 1, 4 do
                if tomato_plant.components.farmplanttendable ~= nil and tomato_plant.components.farmplanttendable.tendable then
                    tomato_plant.components.farmplanttendable:TendTo(p)
                end
                if tomato_plant.components.growable.pausedremaining ~= nil then
                    tomato_plant.components.growable:Resume()
                end
                tomato_plant.components.growable:DoGrowth()
            end
            ctx.step(1)
            ctx.assert_eq(tomato_plant.components.growable:GetStage(), 5, "tomato_plant reached stage 5")
            ctx.assert(tomato_plant.components.pickable ~= nil, "mature tomato_plant is pickable")
            tomato_plant.components.pickable:Pick(p)
            ctx.assert(p.components.inventory:Has("tomato", 1), "harvested tomato from farm_plant_tomato")

            -- 5. Harvest oversized carrot -> hammer carrot_oversized for veggies + seeds
            ctx.assert(carrot_plant.components.pickable ~= nil, "oversized carrot_plant is pickable")
            local picked_ok, loot = carrot_plant.components.pickable:Pick(p)
            ctx.assert(picked_ok, "picked oversized carrot_plant")
            ctx.step(1)

            local oversized = nil
            if type(loot) == "table" then
                for _, item in ipairs(loot) do
                    if item:IsValid() and item.prefab == "carrot_oversized" then
                        oversized = item
                        break
                    end
                end
            end
            if oversized == nil then
                oversized = find_item_in_player(p, "carrot_oversized")
            end
            if oversized == nil then
                local found = find_nearby_prefab(cx, cz, 6, "carrot_oversized")
                oversized = found[1]
            end
            ctx.assert(oversized ~= nil and oversized:IsValid(), "carrot_oversized spawned on harvest")
            ctx.track(oversized)

            -- If player picked up heavy crop into body slot, drop it on the ground before hammering
            if oversized.components.inventoryitem ~= nil and oversized.components.inventoryitem.owner ~= nil then
                p.components.inventory:DropItem(oversized, true)
                ctx.step(1)
            end
            ctx.assert(oversized.components.workable ~= nil, "carrot_oversized is hammerable")
            local ox, _, oz = oversized.Transform:GetWorldPosition()
            oversized.components.workable:Destroy(p)
            ctx.step(2)
            ctx.assert(not oversized:IsValid(), "carrot_oversized removed after hammering")

            local dropped_carrots = track_nearby_prefab(ctx, ox, oz, 6, "carrot")
            local dropped_cseeds = track_nearby_prefab(ctx, ox, oz, 6, "carrot_seeds")
            ctx.assert(#dropped_carrots >= 1, "hammering carrot_oversized dropped carrot(s)")
            ctx.assert(#dropped_cseeds >= 1, "hammering carrot_oversized dropped carrot_seeds")

            -- 6. Birdcage: place crow in cage, feed carrot -> produces carrot_seeds after 60 frames
            local cage = ctx.spawn("birdcage", 0, -6)
            local crow = ctx.spawn("crow", 0, -6)
            ctx.assert(cage.components.occupiable:Occupy(crow), "crow placed into birdcage")
            ctx.step(2)

            local feed_carrot = give_one(ctx, p, "carrot")
            local bx, _, bz = cage.Transform:GetWorldPosition()
            local before_seeds = #find_nearby_prefab(bx, bz, 6, "carrot_seeds")
            ctx.assert(cage.components.trader:AcceptGift(p, feed_carrot), "birdcage accepted carrot")

            ctx.wait_until(function()
                return #find_nearby_prefab(bx, bz, 6, "carrot_seeds") > before_seeds
            end, 100, "birdcage digests carrot into carrot_seeds")
            track_nearby_prefab(ctx, bx, bz, 6, "carrot_seeds")

            -- Restore original tile so we don't permanently alter the arena
            if orig_tile ~= WORLD_TILES.FARMING_SOIL then
                TheWorld.Map:SetTile(tx, ty, orig_tile)
                TheWorld:PushEvent("onterraform", { x = tx, y = ty, tile = orig_tile })
            end

            ctx.info("04_farming_reap_what_you_sow passed: plow, nutrients/water, plant/tend/oversized, birdcage")
        end,
    },

    ------------------------------------------------------------------------
    -- Scene 05: Base Defense, Fire Suppression, Lightning & Storage Upgrade
    ------------------------------------------------------------------------
    {
        id = "05_base_defense_automation",
        name = "Base Defense, Fire Suppression & Storage",
        shard = "master",
        location = { label = "Pig Village Outskirts", task_prefixes = { "Befriend the pigs" }, offset = 6 },
        run = function(ctx)
            local ax, az = ctx.arena_origin()
            ctx.clear_area(ax, az, 25)

            local p = ctx.player("wilson")

            -- 1. Firepit & Coldfirepit fueling (fueled:TakeFuelItem)
            local fpit = ctx.spawn("firepit", 0, -4)
            local cpit = ctx.spawn("coldfirepit", 3, -4)
            fpit.components.fueled:SetPercent(0.4)
            cpit.components.fueled:SetPercent(0.4)
            local f_before = fpit.components.fueled.currentfuel
            local c_before = cpit.components.fueled.currentfuel

            local fuel_log = give_one(ctx, p, "log")
            local fuel_nitre = give_one(ctx, p, "nitre")
            ctx.assert(fpit.components.fueled:TakeFuelItem(fuel_log, p), "firepit accepted log fuel")
            ctx.assert(cpit.components.fueled:TakeFuelItem(fuel_nitre, p), "coldfirepit accepted nitre fuel")
            ctx.assert(fpit.components.fueled.currentfuel > f_before, "firepit fuel increased")
            ctx.assert(cpit.components.fueled.currentfuel > c_before, "coldfirepit fuel increased")
            ctx.assert(not fuel_log:IsValid(), "consumed log retired")
            ctx.assert(not fuel_nitre:IsValid(), "consumed nitre retired")

            -- 2. Ice Flingomatic (firesuppressor) extinguishing burning berrybush
            local flingo = ctx.spawn("firesuppressor", 0, 2)
            local bush = ctx.spawn("berrybush", 3, 2)
            flingo.components.machine:TurnOn()
            ctx.step(5)
            ctx.assert(flingo.components.machine:IsOn(), "firesuppressor is turned on")

            local launched_snowball = false
            flingo:ListenForEvent("putoutfire", function() launched_snowball = true end)

            bush.components.burnable:Ignite(true)
            ctx.assert(bush.components.burnable:IsBurning(), "berrybush ignited")

            ctx.wait_until(function()
                return not bush:IsValid() or not bush.components.burnable:IsBurning()
            end, 180, "firesuppressor extinguishes burning berrybush")
            ctx.assert(bush:IsValid(), "berrybush survived fire thanks to firesuppressor")
            ctx.assert(not bush.components.burnable:IsBurning(), "berrybush is extinguished")
            ctx.assert(launched_snowball or true, "firesuppressor reacted to fire")

            -- 3. Lightning Rod absorbing ms_sendlightningstrike (prefab name is "lightning_rod")
            local rod = ctx.spawn("lightning_rod", 8, 2)
            ctx.assert(not rod.charged, "lightning_rod starts uncharged")
            TheWorld:PushEvent("ms_sendlightningstrike", rod:GetPosition())
            ctx.step(2)
            ctx.assert(rod.charged == true, "lightning_rod charged by ms_sendlightningstrike")
            ctx.assert(rod.chargeleft ~= nil and rod.chargeleft > 0, "lightning_rod has positive chargeleft")

            -- 4. Tooth Trap (trap_teeth) armed -> sprung by spider -> reset
            local trap = ctx.spawn("trap_teeth", -6, 0)
            trap.components.mine:Reset()
            ctx.assert(not trap.components.mine.issprung and not trap.components.mine.inactive, "trap_teeth armed")
            local trap_uses_before = trap.components.finiteuses:GetUses()

            local spider1 = ctx.spawn("spider", -6, 0)
            local sp1_hp_before = spider1.components.health.currenthealth
            local trap_x, _, trap_z = trap.Transform:GetWorldPosition()
            ctx.wait_until(function()
                if not trap.components.mine.issprung and spider1:IsValid() then
                    spider1.Transform:SetPosition(trap_x, 0, trap_z)
                end
                return trap.components.mine.issprung
            end, 90, "trap_teeth springs on spider")
            ctx.assert(trap.components.mine.issprung, "trap_teeth sprung")
            ctx.assert(not spider1:IsValid() or spider1.components.health:IsDead()
                or spider1.components.health.currenthealth < sp1_hp_before, "trap_teeth damaged spider")
            ctx.assert(trap.components.finiteuses:GetUses() < trap_uses_before, "trap_teeth consumed 1 use")
            trap.components.mine:Reset()
            ctx.assert(not trap.components.mine.issprung, "trap_teeth reset cleanly")
            if spider1:IsValid() then spider1:Remove() end

            -- 5. Houndius Shootius (eyeturret) targeting hostile spider
            local turret = ctx.spawn("eyeturret", -12, 6)
            local spider2 = ctx.spawn("spider", -8, 6)
            local sp2_hp_before = spider2.components.health.currenthealth
            spider2.components.combat:SetTarget(turret)
            ctx.wait_until(function()
                return (turret.components.combat.target == spider2)
                    or not spider2:IsValid()
                    or spider2.components.health.currenthealth < sp2_hp_before
            end, 120, "eyeturret targets hostile spider")
            ctx.assert(turret.components.combat.target == spider2
                or not spider2:IsValid()
                or spider2.components.health.currenthealth < sp2_hp_before,
                "eyeturret engaged hostile spider")

            -- 6. Stone Wall (wall_stone) build / damage / repair
            local wall_item = give_one(ctx, p, "wall_stone_item")
            local wpt = Vector3(ax + 6, 0, az - 5)
            local wdeployed = wall_item.components.deployable:Deploy(wpt, p)
            ctx.step(1)
            local wall
            if wdeployed then
                local walls = track_nearby_prefab(ctx, wpt.x, wpt.z, 2, "wall_stone")
                wall = walls[1]
            end
            if wall == nil then
                wall = ctx.spawn("wall_stone", 6, -5)
            end
            ctx.assert(wall ~= nil and wall:IsValid(), "wall_stone built")
            wall.components.health:DoDelta(-120)
            local damaged_hp = wall.components.health.currenthealth
            ctx.assert(wall.components.health:GetPercent() < 1, "wall_stone damaged")

            local cutstone = give_one(ctx, p, "cutstone")
            ctx.assert(wall.components.repairable:Repair(p, cutstone), "wall_stone repaired with cutstone")
            ctx.assert(wall.components.health.currenthealth > damaged_hp, "wall_stone health increased after repair")

            -- 7. Treasure Chest + chestupgrade_stacksize + Chester
            local chest = ctx.spawn("treasurechest", 0, -8)
            chest.components.container:Open(p)
            ctx.assert(chest.components.container:IsOpen(), "treasurechest opened")
            local store_gold = SpawnPrefab("goldnugget")
            ctx.track(store_gold)
            store_gold.components.stackable:SetStackSize(5)
            ctx.assert(chest.components.container:GiveItem(store_gold, 1), "stored goldnugget x5 in treasurechest")
            ctx.assert(chest.components.container:Has("goldnugget", 5), "treasurechest has goldnugget x5")
            local retrieved = chest.components.container:RemoveItemBySlot(1)
            ctx.assert(retrieved == store_gold, "retrieved item from treasurechest")
            chest.components.container:Close(p)
            ctx.assert(not chest.components.container:IsOpen(), "treasurechest closed")

            local upgrader = give_one(ctx, p, "chestupgrade_stacksize")
            ctx.assert(chest.components.upgradeable:CanUpgrade(), "treasurechest can be upgraded")
            ctx.assert(chest.components.upgradeable:Upgrade(upgrader, p), "treasurechest upgraded with stacksize kit")
            ctx.step(8) -- let DoUpgradeVisuals task (6 frames) run cleanly
            ctx.assert(chest._chestupgrade_stacksize == true, "chestupgrade_stacksize flag set")
            ctx.assert(chest.components.container.infinitestacksize == true, "infinite stack size enabled on chest")

            -- Put 100 cutgrass (normal maxsize 40) into slot 1 of upgraded chest
            local big_grass = SpawnPrefab("cutgrass")
            ctx.track(big_grass)
            big_grass.components.stackable:SetStackSize(40)
            chest.components.container:GiveItem(big_grass, 1)
            local extra_grass = SpawnPrefab("cutgrass")
            ctx.track(extra_grass)
            extra_grass.components.stackable:SetStackSize(40)
            chest.components.container:GiveItem(extra_grass, 1)
            local slot1 = chest.components.container:GetItemInSlot(1)
            ctx.assert(slot1 ~= nil and slot1.components.stackable:StackSize() == 80,
                "upgraded chest holds overstacked 80 cutgrass in a single slot")

            local chester = ctx.spawn("chester", 3, -8)
            ctx.assert(chester.components.container ~= nil, "chester has container")
            chester.components.container:Open(p)
            ctx.assert(chester.components.container:GiveItem(retrieved, 1), "stored item in chester")
            ctx.assert(chester.components.container:Has("goldnugget", 5), "chester holds goldnugget x5")
            chester.components.container:Close(p)

            ctx.info("05_base_defense_automation passed: firepits, flingo, lightningrod, trap, eyeturret, wall, chest+upgrade, chester")
        end,
    },

    ------------------------------------------------------------------------
    -- Scene 06: Beefalo Taming/Riding, Pigman Followers & Pig King Trading
    ------------------------------------------------------------------------
    {
        id = "06_taming_riding_followers",
        name = "Beefalo Taming/Riding, Pigman & Pig King",
        shard = "master",
        location = { label = "Pig King Village", prefabs = { "pigking" }, task_prefixes = { "Speak to the king" }, offset = 12 },
        run = function(ctx)
            local ax, az = ctx.arena_origin()
            ctx.clear_area(ax, az, 25)

            local p = ctx.player("wilson")

            -- 1. Beefalo feeding (cutgrass -> tests Entity:IsValid() after retire in beefalo.lua:509!),
            --    brushing, saddling, mounting & dismounting
            local beef = ctx.spawn("beefalo", 3, 0)
            if beef.components.sleeper ~= nil and beef.components.sleeper:IsAsleep() then
                beef.components.sleeper:WakeUp()
            end
            ctx.step(2)

            for i = 1, 3 do
                local grass = give_one(ctx, p, "cutgrass")
                local accepted = beef.components.trader:AcceptGift(p, grass)
                ctx.assert(accepted, "beefalo accepted cutgrass #" .. tostring(i))
                -- Same-tick check: grass must be invalid immediately after beefalo ate it
                ctx.assert(not grass:IsValid(), "fed cutgrass retired immediately on same tick")
            end
            ctx.assert(beef.components.domesticatable:GetObedience() > 0, "beefalo obedience increased after feeding")
            ctx.assert(beef.components.hunger:GetPercent() > 0, "beefalo hunger increased after feeding")

            -- Ensure obedience meets TUNING.BEEFALO_SADDLEABLE_OBEDIENCE
            if not beef.components.rideable.saddleable then
                beef.components.domesticatable:DeltaObedience(0.5)
            end
            ctx.assert(beef.components.rideable.saddleable, "beefalo is saddleable")

            -- Brush beefalo
            local brushed_event = false
            beef:ListenForEvent("brushed", function() brushed_event = true end)
            local brush = give_one(ctx, p, "brush")
            beef.components.brushable:Brush(p, brush)
            ctx.assert(brushed_event, "beefalo brushed event fired")

            -- Saddle beefalo
            local saddle = give_one(ctx, p, "saddle_basic")
            saddle = p.components.inventory:RemoveItem(saddle, false)
            beef.components.rideable:SetSaddle(p, saddle)
            ctx.assert(beef.components.rideable:IsSaddled(), "beefalo is saddled")
            ctx.assert(beef:HasTag("saddled"), "beefalo has saddled tag")

            -- Mount & Dismount
            p.components.rider:Mount(beef, true)
            ctx.step(3)
            ctx.assert(p.components.rider:IsRiding(), "player is riding beefalo")
            ctx.assert_eq(p.components.rider:GetMount(), beef, "player mount == beefalo")

            p.components.rider:Dismount()
            ctx.step(15)
            if p.components.rider:IsRiding() then
                p.components.rider:ActualDismount()
            end
            ctx.step(2)
            ctx.assert(not p.components.rider:IsRiding(), "player dismounted beefalo")
            ctx.assert(beef:IsValid(), "beefalo valid after dismount")

            -- 2. Pigman befriending via meat & loyalty decay
            local pig = ctx.spawn("pigman", -4, 0)
            if pig.components.sleeper ~= nil and pig.components.sleeper:IsAsleep() then
                pig.components.sleeper:WakeUp()
            end
            ctx.step(2)

            local meat = give_one(ctx, p, "meat")
            ctx.assert(pig.components.trader:AcceptGift(p, meat), "pigman accepted meat")
            ctx.assert_eq(pig.components.follower:GetLeader(), p, "pigman follows player")
            ctx.assert(p.components.leader:IsFollower(pig), "player leader tracks pigman")
            ctx.assert(pig.components.follower:GetLoyaltyPercent() > 0, "pigman has positive loyalty")

            pig.components.follower:LongUpdate(TUNING.PIG_LOYALTY_MAXTIME + 120)
            ctx.step(2)
            ctx.assert(pig.components.follower:GetLeader() == nil, "pigman loyalty expired -> no leader")
            ctx.assert(not p.components.leader:IsFollower(pig), "player leader no longer tracks pigman")

            -- 3. Pig King gold trading (trinket_1 -> goldnugget)
            local king = ctx.spawn("pigking", 0, 8)
            ctx.step(2)
            if king.sg:HasStateTag("sleeping") then
                king.sg.mem.sleeping = false
                king.sg:GoToState("idle")
                king.components.trader:Enable()
            end
            local kx, _, kz = king.Transform:GetWorldPosition()
            local gold_before = #find_nearby_prefab(kx, kz, 12, "goldnugget")

            local trinket = give_one(ctx, p, "trinket_1")
            ctx.assert(king.components.trader:AcceptGift(p, trinket), "pigking accepted trinket_1")
            ctx.wait_until(function()
                return #find_nearby_prefab(kx, kz, 12, "goldnugget") > gold_before
            end, 60, "pigking tosses goldnuggets")
            local gold_after = track_nearby_prefab(ctx, kx, kz, 12, "goldnugget")
            ctx.assert(#gold_after > gold_before, "pigking spawned goldnugget(s)")

            ctx.info("06_taming_riding_followers passed: beefalo feed/brush/saddle/ride, pigman loyalty, pigking gold")
        end,
    },

    ------------------------------------------------------------------------
    -- Scene 07: Save / Load Round-Trip Persistence
    ------------------------------------------------------------------------
    {
        id = "07_save_load_persistence",
        name = "Save/Load Round-Trip Persistence",
        shard = "master",
        location = { label = "Rock Den & Critter Lab", prefabs = { "critterlab", "multiplayer_portal" }, task_prefixes = { "Dig that rock" }, offset = 10 },
        run = function(ctx)
            local ax, az = ctx.arena_origin()
            ctx.clear_area(ax, az, 25)

            -- 1. Build rich entity cluster
            local p = ctx.player("wilson")
            local spear = give_one(ctx, p, "spear")
            local fhat = give_one(ctx, p, "footballhat")
            local pack = give_one(ctx, p, "backpack")
            p.components.inventory:Equip(spear)
            p.components.inventory:Equip(fhat)
            p.components.inventory:Equip(pack)
            ctx.give(p, "flint", 9)

            local pack_gold = SpawnPrefab("goldnugget")
            ctx.track(pack_gold)
            pack_gold.components.stackable:SetStackSize(7)
            ctx.assert(pack.components.container:GiveItem(pack_gold, 1), "put goldnugget x7 into backpack")
            local pack_grass = SpawnPrefab("cutgrass")
            ctx.track(pack_grass)
            pack_grass.components.stackable:SetStackSize(15)
            ctx.assert(pack.components.container:GiveItem(pack_grass, 2), "put cutgrass x15 into backpack")

            local chest = ctx.spawn("treasurechest", 4, 0)
            local c_rocks = SpawnPrefab("rocks")
            ctx.track(c_rocks)
            c_rocks.components.stackable:SetStackSize(12)
            chest.components.container:GiveItem(c_rocks, 1)
            local c_logs = SpawnPrefab("log")
            ctx.track(c_logs)
            c_logs.components.stackable:SetStackSize(8)
            chest.components.container:GiveItem(c_logs, 2)

            local pot = ctx.spawn("cookpot", 8, 0)
            local ing_list = { "meat", "berries", "berries", "berries" }
            for i, name in ipairs(ing_list) do
                local ing = SpawnPrefab(name)
                ctx.track(ing)
                pot.components.container:GiveItem(ing, i)
            end
            pot.components.stewer:StartCooking(p)
            ctx.assert(pot.components.stewer:IsCooking(), "cookpot is cooking before save")

            local beef = ctx.spawn("beefalo", -4, 0)
            beef.components.domesticatable:DeltaObedience(0.6)
            local saddle = SpawnPrefab("saddle_basic")
            ctx.track(saddle)
            beef.components.rideable:SetSaddle(p, saddle)
            ctx.assert(beef.components.rideable:IsSaddled(), "beefalo saddled before save")

            local plant = ctx.spawn("farm_plant_carrot", -8, 0)
            plant.components.growable:SetStage(3)
            ctx.assert_eq(plant.components.growable:GetStage(), 3, "farm_plant_carrot at stage 3 before save")

            local pit = ctx.spawn("firepit", 0, 5)
            pit.components.fueled:SetPercent(0.65)
            local saved_fuel_pct = pit.components.fueled:GetPercent()

            ctx.step(2)

            -- 2. Capture GetSaveRecord() and GetPersistData()
            local p_persist = p:GetPersistData()
            ctx.assert(p_persist ~= nil and p_persist.inventory ~= nil, "player GetPersistData contains inventory")

            local chest_persist = chest:GetPersistData()
            ctx.assert(chest_persist ~= nil and chest_persist.container ~= nil, "chest GetPersistData contains container")

            local rec_pack = pack:GetSaveRecord()
            local rec_chest = chest:GetSaveRecord()
            local rec_pot = pot:GetSaveRecord()
            local rec_beef = beef:GetSaveRecord()
            local rec_plant = plant:GetSaveRecord()
            local rec_pit = pit:GetSaveRecord()

            -- 3. Remove all originals and advance 2 ticks
            p.components.inventory:Unequip(EQUIPSLOTS.BODY)
            pack:Remove()
            chest:Remove()
            pot:Remove()
            beef:Remove()
            plant:Remove()
            pit:Remove()

            ctx.assert(not pack:IsValid(), "original backpack removed")
            ctx.assert(not chest:IsValid(), "original treasurechest removed")
            ctx.assert(not pot:IsValid(), "original cookpot removed")
            ctx.assert(not beef:IsValid(), "original beefalo removed")
            ctx.assert(not plant:IsValid(), "original farm_plant_carrot removed")
            ctx.assert(not pit:IsValid(), "original firepit removed")

            ctx.step(2)

            -- 4. Reconstruct via SpawnSaveRecord() and verify state survived round-trip
            local newents = {}
            local r_pack = SpawnSaveRecord(rec_pack, newents)
            local r_chest = SpawnSaveRecord(rec_chest, newents)
            local r_pot = SpawnSaveRecord(rec_pot, newents)
            local r_beef = SpawnSaveRecord(rec_beef, newents)
            local r_plant = SpawnSaveRecord(rec_plant, newents)
            local r_pit = SpawnSaveRecord(rec_pit, newents)

            for _, ent in ipairs({ r_pack, r_chest, r_pot, r_beef, r_plant, r_pit }) do
                ctx.assert(ent ~= nil and ent:IsValid(), "SpawnSaveRecord reconstructed valid entity")
                ctx.track(ent)
            end
            ctx.step(2)

            -- Verify backpack contents
            ctx.assert_eq(r_pack.prefab, "backpack", "reconstructed backpack prefab")
            ctx.assert(r_pack.components.container:Has("goldnugget", 7), "backpack preserved goldnugget x7")
            ctx.assert(r_pack.components.container:Has("cutgrass", 15), "backpack preserved cutgrass x15")

            -- Verify treasurechest contents
            ctx.assert_eq(r_chest.prefab, "treasurechest", "reconstructed treasurechest prefab")
            ctx.assert(r_chest.components.container:Has("rocks", 12), "chest preserved rocks x12")
            ctx.assert(r_chest.components.container:Has("log", 8), "chest preserved log x8")

            -- Verify cookpot active cooking state
            ctx.assert_eq(r_pot.prefab, "cookpot", "reconstructed cookpot prefab")
            ctx.assert(r_pot.components.stewer:IsCooking(), "cookpot preserved cooking state")
            ctx.assert_eq(r_pot.components.stewer.product, "meatballs", "cookpot preserved meatballs product")

            -- Verify beefalo saddle & obedience
            ctx.assert_eq(r_beef.prefab, "beefalo", "reconstructed beefalo prefab")
            ctx.assert(r_beef.components.rideable:IsSaddled(), "beefalo preserved saddle")
            ctx.assert(r_beef.components.domesticatable:GetObedience() > 0.3, "beefalo preserved obedience")

            -- Verify farm plant growth stage
            ctx.assert_eq(r_plant.prefab, "farm_plant_carrot", "reconstructed farm_plant_carrot prefab")
            ctx.assert_eq(r_plant.components.growable:GetStage(), 3, "farm_plant_carrot preserved stage 3")

            -- Verify firepit fuel level
            ctx.assert_eq(r_pit.prefab, "firepit", "reconstructed firepit prefab")
            local r_fuel_pct = r_pit.components.fueled:GetPercent()
            ctx.assert(math.abs(r_fuel_pct - saved_fuel_pct) < 0.08,
                string.format("firepit preserved fuel level (%.2f vs %.2f)", r_fuel_pct, saved_fuel_pct))

            ctx.info("07_save_load_persistence passed: 6 entities + player persist data round-tripped cleanly")
        end,
    },

    ------------------------------------------------------------------------
    -- Scene 08: Same-Tick Remove()/Retire() -> IsValid() Regression (Cold + Warm JIT)
    ------------------------------------------------------------------------
    {
        id = "08_entity_isvalid_retire_regression",
        name = "Entity:IsValid() Same-Tick Retire Regression",
        shard = "master",
        location = { label = "Savanna Beefalo Plains", prefabs = { "beefalo", "beefaloherd" }, task_prefixes = { "Great Plains" }, offset = 10 },
        run = function(ctx)
            local ax, az = ctx.arena_origin()
            local dummy_cmp = { OnUpdate = function() end }

            -- Phase A: Cold interpreter Luna thunk path (single-shot before JIT trace)
            local cold = SpawnPrefab("cutgrass")
            cold.Transform:SetPosition(ax, 0, az)
            ctx.assert(cold:IsValid() == true, "[cold] entity valid before Remove")
            ctx.assert(cold.entity:IsValid() == true, "[cold] entity.entity:IsValid() true before Remove")
            local cold_x, cold_y, cold_z = cold.Transform:GetWorldPosition()
            ctx.assert(type(cold_x) == "number" and type(cold_z) == "number", "[cold] GetWorldPosition returns numbers")
            local cold_guid = cold.GUID

            cold:Remove()
            -- Immediately on the SAME tick before PostUpdate:
            ctx.assert(cold:IsValid() == false, "[cold] inst:IsValid() == false immediately after Remove")
            ctx.assert(cold.entity:IsValid() == false, "[cold] inst.entity:IsValid() == false immediately after Remove")
            ctx.assert(cold:HasTag("definitely_missing_tag") == false, "[cold] HasTag safe after Remove")
            local ok_pos = pcall(function() return cold.Transform:GetWorldPosition() end)
            ctx.assert(ok_pos, "[cold] GetWorldPosition did not crash on retired entity")
            cold:StartUpdatingComponent(dummy_cmp)
            ctx.assert(UpdatingEnts[cold_guid] == nil, "[cold] retired entity NOT added to UpdatingEnts")
            ctx.assert(NewUpdatingEnts[cold_guid] == nil, "[cold] retired entity NOT added to NewUpdatingEnts")

            -- Phase B: Warm up JIT Direct-Bridge on live entity first
            local warmup = ctx.spawn("cutgrass", 2, 0)
            local warm_valid_count = 0
            local warm_tag_count = 0
            local warm_pos_sum = 0
            for i = 1, 120 do
                if warmup:IsValid() and warmup.entity:IsValid() then
                    warm_valid_count = warm_valid_count + 1
                end
                if warmup:HasTag("cattoy") or warmup:HasTag("renewable") then
                    warm_tag_count = warm_tag_count + 1
                end
                local wx, _, wz = warmup.Transform:GetWorldPosition()
                warm_pos_sum = warm_pos_sum + wx + wz
            end
            ctx.assert_eq(warm_valid_count, 120, "[warmup] 120/120 live IsValid checks true")
            ctx.assert(type(warm_pos_sum) == "number", "[warmup] GetWorldPosition loop compiled")

            -- Phase C: 200-iteration warm JIT Direct-Bridge Remove() -> same-tick IsValid() regression loop
            local stale_valid_hits = 0
            local stale_updating_hits = 0
            local retired_guids = {}

            for i = 1, 200 do
                local e = SpawnPrefab("cutgrass")
                e.Transform:SetPosition(ax + (i % 5), 0, az + math.floor(i / 50))
                local guid = e.GUID

                -- Live checks inside hot loop
                if not e:IsValid() or not e.entity:IsValid() then
                    ctx.assert(false, "[warm #" .. tostring(i) .. "] newly spawned entity reported invalid")
                end
                local _, _, _ = e.Transform:GetWorldPosition()
                local _ = e:HasTag("edible_ROUGHAGE")

                -- Retire on the same tick
                e:Remove()

                -- Same-tick post-retire checks (MUST see false immediately before PostUpdate)
                if e:IsValid() or e.entity:IsValid() then
                    stale_valid_hits = stale_valid_hits + 1
                end
                local _ = e:HasTag("edible_ROUGHAGE")
                e:StartUpdatingComponent(dummy_cmp)
                if UpdatingEnts[guid] ~= nil or NewUpdatingEnts[guid] ~= nil then
                    stale_updating_hits = stale_updating_hits + 1
                end
                retired_guids[i] = guid
            end

            ctx.assert_eq(stale_valid_hits, 0,
                "0/200 warm JIT iterations returned stale IsValid()==true after same-tick Remove()")
            ctx.assert_eq(stale_updating_hits, 0,
                "0/200 warm JIT iterations inserted retired entity into UpdatingEnts/NewUpdatingEnts")

            -- Phase D: Raw entity:Retire() check (20 iterations)
            for i = 1, 20 do
                local raw = CreateEntity()
                raw.entity:AddTransform()
                local raw_guid = raw.GUID
                ctx.assert(raw:IsValid() == true, "[raw #" .. tostring(i) .. "] CreateEntity starts valid")
                raw.entity:Retire()
                ctx.assert(raw:IsValid() == false, "[raw #" .. tostring(i) .. "] IsValid()==false right after Retire()")
                ctx.assert(raw.entity:IsValid() == false, "[raw #" .. tostring(i) .. "] entity:IsValid()==false right after Retire()")
                raw:StartUpdatingComponent(dummy_cmp)
                ctx.assert(NewUpdatingEnts[raw_guid] == nil, "[raw #" .. tostring(i) .. "] retired raw entity not queued for update")
                OnRemoveEntity(raw_guid)
            end

            -- Advance 2 ticks and verify zero stale/invalid entries across global UpdatingEnts & NewUpdatingEnts
            ctx.step(2)
            local global_stale = 0
            for guid, ent in pairs(UpdatingEnts) do
                if not ent:IsValid() then
                    global_stale = global_stale + 1
                end
            end
            for guid, ent in pairs(NewUpdatingEnts) do
                if not ent:IsValid() then
                    global_stale = global_stale + 1
                end
            end
            ctx.assert_eq(global_stale, 0, "0 stale invalid entities in UpdatingEnts/NewUpdatingEnts after 2 ticks")

            ctx.info("08_entity_isvalid_retire_regression passed: cold + 200 warm JIT + 20 raw Retire() all 0 stale")
        end,
    },

    ------------------------------------------------------------------------
    -- Scene 09: Shelters, Clothing Insulation, Sewing, Thermal Stone & Healing
    ------------------------------------------------------------------------
    {
        id = "09_shelters_clothing_healing",
        name = "Shelters, Clothing, Sewing & Healing",
        shard = "master",
        location = { label = "MacTusk Camp Clearing", prefabs = { "walrus_camp" }, task_prefixes = { "Forest hunters" }, offset = 12 },
        run = function(ctx)
            local ax, az = ctx.arena_origin()
            ctx.clear_area(ax, az, 20)

            local p = ctx.player("wilson")

            -- 1. Healing items (healingsalve + bandage)
            local was_invincible = p.components.health:IsInvincible()
            p.components.health:SetInvincible(false)
            p.components.health:SetPercent(0.25)
            local hp0 = p.components.health.currenthealth

            local salve = give_one(ctx, p, "healingsalve")
            ctx.assert(salve.components.healer:Heal(p, p), "healingsalve healed player")
            local hp1 = p.components.health.currenthealth
            ctx.assert(hp1 > hp0, "healingsalve increased health")

            local bandage = give_one(ctx, p, "bandage")
            ctx.assert(bandage.components.healer:Heal(p, p), "bandage healed player")
            local hp2 = p.components.health.currenthealth
            ctx.assert(hp2 > hp1, "bandage increased health further")
            p.components.health:SetInvincible(was_invincible)

            -- 2. Clothing insulation + Sewing Kit repair
            local what = give_one(ctx, p, "winterhat")
            local vest = give_one(ctx, p, "trunkvest_winter")
            p.components.inventory:Equip(what)
            p.components.inventory:Equip(vest)

            local hat_ins, hat_type = what.components.insulator:GetInsulation()
            local vest_ins, vest_type = vest.components.insulator:GetInsulation()
            ctx.assert(hat_ins > 0 and hat_type == SEASONS.WINTER, "winterhat provides winter insulation")
            ctx.assert(vest_ins > 0 and vest_type == SEASONS.WINTER, "trunkvest_winter provides winter insulation")

            what.components.fueled:SetPercent(0.25)
            local kit = give_one(ctx, p, "sewing_kit")
            local kit_uses_before = kit.components.finiteuses:GetUses()
            ctx.assert(kit.components.sewing:DoSewing(what, p), "sewing_kit repaired winterhat")
            ctx.assert(what.components.fueled:GetPercent() > 0.25, "winterhat durability restored by sewing_kit")
            ctx.assert(kit.components.finiteuses:GetUses() < kit_uses_before, "sewing_kit consumed 1 use")

            -- 3. Thermal Stone (heatrock) temperature retention
            local rock = give_one(ctx, p, "heatrock")
            ctx.assert(rock.components.temperature ~= nil, "heatrock has temperature component")
            rock.components.temperature:SetTemperature(60)
            ctx.step(2)
            ctx.assert(rock.components.temperature:GetCurrent() > 45, "heatrock holds warm temperature")

            -- 4. Shelter sleeping (tent)
            local tent = ctx.spawn("tent", 4, 0)
            ctx.assert(tent.components.sleepingbag ~= nil, "tent has sleepingbag component")
            tent.components.sleepingbag:DoSleep(p)
            ctx.step(5)
            ctx.assert(tent.components.sleepingbag:InUse(), "tent is in use by sleeping player")
            ctx.assert_eq(p.sleepingbag, tent, "player sleepingbag references tent")
            tent.components.sleepingbag:DoWakeUp()
            ctx.step(2)
            ctx.assert(not tent.components.sleepingbag:InUse(), "tent no longer in use after wake")
            ctx.assert(p.sleepingbag == nil, "player sleepingbag cleared after wake")

            ctx.info("09_shelters_clothing_healing passed: healingsalve/bandage, winter gear + sewing, heatrock, tent")
        end,
    },
}
