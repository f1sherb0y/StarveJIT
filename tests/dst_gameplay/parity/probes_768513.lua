-- The runner selects the same applicable contracts for stock and StarveJIT.
-- Build 765779 predates the pool, tick-rate and ice-skating scripts.
local legacy, check_retired = ...

local results = {}
local function record(tag, val)
    results[#results + 1] = tag .. "=" .. tostring(val)
end

local function make_ent()
    local o = CreateEntity()
    o.entity:AddTransform()
    o.persists = false
    o.entity:SetCanSleep(false)
    return o
end

-- 1. Pooled FX (util/pool.lua + TrySpawnServerPooledFx + SSO/non-SSO SetPrefabName)
local fx_defs = require("fx")
local pooled_fx_name1 = fx_defs[1].name
local pooled_fx_name2 = fx_defs[2].name
local f1_guids = {}
if not legacy then
    require("util/pool")
    for i = 1, 4 do
        local f1 = SpawnPrefab(pooled_fx_name1)
        assert(f1 ~= nil and f1:IsValid(), "spawn " .. tostring(pooled_fx_name1))
        f1_guids[f1.GUID] = true
        assert(Ents[f1.GUID] == f1 and f1.prefab == pooled_fx_name1, "f1 initial prefab")
    end

    -- Exercise custom EntityPool + ClientSleepableEntityPool across >200 JIT warmup iterations
    local created, restarted, recycled, removed = 0, 0, 0, 0
    local epool = EntityPool(
        function()
            created = created + 1
            local e = CreateEntity()
            e.persists = false
            e.entity:AddTransform()
            e.entity:AddFollower()
            return e
        end,
        function() restarted = restarted + 1 end,
        nil,
        function() recycled = recycled + 1 end,
        function() removed = removed + 1 end
    )
    local parent = make_ent()
    local first_pooled_guid = nil
    for i = 1, 250 do
        local p = epool:Get()
        if first_pooled_guid == nil then first_pooled_guid = p.GUID end
        assert(p.GUID == first_pooled_guid and Ents[p.GUID] == p, "EntityPool GUID reuse")
        p.entity:SetParent(parent.entity)
        p:SetPrefabName((i % 2 == 0) and "short_fx" or "very_long_pooled_prefab_name_768513")
        assert(p.entity:GetPrefabName() == ((i % 2 == 0) and "short_fx" or "very_long_pooled_prefab_name_768513"))
        epool:Recycle(p)
    end
    epool:Clear()
    parent:Remove()
    record("pool_counts", string.format("%d/%d/%d/%d", created, restarted, recycled, removed))

    -- Also test ClientSleepableEntityPool lifecycle
    local cpool = ClientSleepableEntityPool(function()
        local e = CreateEntity()
        e.persists = false
        e.entity:AddTransform()
        return e
    end)
    for i = 1, 120 do
        local c = cpool:Get()
        cpool:Recycle(c)
    end
    cpool:Clear()
    record("cpool_empty", cpool:GetSize())
end

-- 2. AddFollowerComponentFromSim, >16 container burst, and parent/child/follower Retire
do
    local parent = make_ent()
    parent.entity:AddAnimState()
    parent.AnimState:SetBank("wilson")
    parent.AnimState:SetBuild("wilson")
    parent.AnimState:PlayAnimation("idle")

    local followers = {}
    for i = 1, 60 do
        local c = make_ent()
        if legacy then c.entity:AddFollower() else AddFollowerComponentFromSim(c.GUID) end
        assert(c.Follower ~= nil, "AddFollowerComponentFromSim attached Follower")
        c.Follower:FollowSymbol(parent.GUID, "swap_object", i, 0, 0)
        followers[i] = c
    end
    for i = 1, 30 do
        followers[i].Follower:StopFollowing()
    end
    -- Retire parent while 30 followers + networked child + waking physics child are attached
    local net_child = make_ent()
    net_child.entity:AddNetwork()
    net_child.entity:SetPristine()
    net_child.entity:SetParent(parent.entity)

    local phys_child = make_ent()
    local child_wakes = 0
    phys_child.OnPhysicsWake = function() child_wakes = child_wakes + 1 end
    MakeCharacterPhysics(phys_child, 1, 0.5)
    phys_child.entity:SetParent(parent.entity)

    parent:Remove()
    for i = 31, 60 do
        if followers[i]:IsValid() then followers[i]:Remove() end
    end
    for i = 1, 30 do
        if followers[i]:IsValid() then followers[i]:Remove() end
    end
    record("follower_retire_valid", tostring(parent:IsValid()) .. "/" .. tostring(net_child:IsValid()))

    -- Spawn >16 containers burst + item slot tasks
    local chests = {}
    for i = 1, 20 do
        local ch = SpawnPrefab("treasurechest")
        ch.Transform:SetPosition(i * 0.5, 0, -20)
        if ch.components.container then
            local item = SpawnPrefab("twigs")
            ch.components.container:GiveItem(item)
        end
        chests[i] = ch
    end
    local full_chests = 0
    for i = 1, 20 do
        if chests[i].components.container and not chests[i].components.container:IsEmpty() then
            full_chests = full_chests + 1
        end
        chests[i]:Remove()
    end
    record("container_burst_20", full_chests)
end

-- 3. AnimState Hide/Show (>8 layers), SortOrder (-5..5), getters, and FindBuild/FindAnim misses
do
    local o = make_ent()
    local anim = o.entity:AddAnimState()
    anim:SetBank("wilson")
    anim:SetBuild("wilson")
    anim:PlayAnimation("idle", true)

    local layers = {
        "ARM_carry", "ARM_normal", "hat", "HAIR_HAT", "HEAD_HAT",
        "HEAD_HAT_NOHELM", "HEAD_HAT_HELM", "skirt", "torso", "leg",
        "foot", "hand_extra_11", "hand_extra_12", "hand_extra_13"
    }
    for iter = 1, 300 do
        for i = 1, #layers do
            anim:Hide(layers[i])
            anim:Hide(layers[i]) -- idempotent duplicate hide
        end
        for i = #layers, 1, -1 do
            anim:Show(layers[i])
            anim:Show(layers[i]) -- idempotent non-hidden show
        end
        anim:Show("never_hidden_layer_768513")
    end

    local sort_reads = {}
    for ord = -4, 4 do
        for iter = 1, 120 do
            anim:SetSortOrder(ord)
        end
        sort_reads[#sort_reads + 1] = tostring(anim:GetSortOrder())
    end
    record("sort_orders", table.concat(sort_reads, ","))

    for iter = 1, 200 do
        anim:SetLayer(LAYER_WORLD)
        anim:SetInheritsSortKey(iter % 2 == 0)
        anim:SetRayTestOnBB(iter % 2 == 1)
    end
    record("anim_props", string.format("%d/%s/%s/%s",
        anim:GetLayer(),
        tostring(anim:GetInheritsSortKey()),
        tostring(anim:BuildHasSymbol("arm_upper")),
        tostring(anim:BuildHasSymbol("nonexistent_sym_768513"))))

    -- Missing build/bank/anim exercises FindBuild / FindAnim miss fallback with log flag
    anim:SetBuild("nonexistent_build_768513")
    anim:SetBank("nonexistent_bank_768513")
    anim:PlayAnimation("nonexistent_anim_768513")
    o:Remove()
end

-- 4. Duplicate & ownerless NetVars (RegisterNetVar return bool, replacement & warning parity)
do
    local o = make_ent()
    o.entity:AddNetwork()
    local ev_count = 0
    o:ListenForEvent("p768_dup_ev", function() ev_count = ev_count + 1 end)
    local nv1 = net_byte(o.GUID, "p768.dup", "p768_dup_ev")
    local nv2 = net_byte(o.GUID, "p768.dup", "p768_dup_ev")
    o._nv1, o._nv2 = nv1, nv2
    o.entity:SetPristine()
    nv2:set_local(3)
    nv2:set(7)
    o.entity:FlushLocalDirtyNetVars()
    record("dup_netvar", string.format("%d/%d", nv2:value(), ev_count))
    o:Remove()

    -- Ownerless NetVar path (entity without Network component)
    local no_net = make_ent()
    local ok_own, nv_own = pcall(net_byte, no_net.GUID, "p768.ownerless", "p768_own_ev")
    record("ownerless_netvar_ok", tostring(ok_own) .. "/" .. type(nv_own))
    no_net:Remove()
end

-- 4b. Duplicate Entity:Add* proxy reuse / replacement parity (cold + hot Direct-Bridge + non-udata slot)
do
    local d = CreateEntity()
    d.persists = false
    local t1 = d.entity:AddTransform()
    local t2 = d.entity:AddTransform()
    local n1 = d.entity:AddNetwork()
    local n2 = d.entity:AddNetwork()
    local a1 = d.entity:AddAnimState()
    local a2 = d.entity:AddAnimState()
    local f1 = d.entity:AddFollower()
    local f2 = d.entity:AddFollower()
    local hot_t, hot_n
    for i = 1, 300 do
        hot_t = d.entity:AddTransform()
        hot_n = d.entity:AddNetwork()
    end
    d.Transform = "custom_slot"
    local after_custom
    for i = 1, 200 do
        after_custom = d.entity:AddTransform()
    end
    record("dup_addcomp_proxy", string.format("%s/%s/%s/%s/%s/%s/%s",
        tostring(t1 == t2), tostring(n1 == n2), tostring(a1 == a2), tostring(f1 == f2),
        tostring(hot_t == t2), tostring(hot_n == n2), type(after_custom)))
    d:Remove()
end

-- 5. Invalidated Transform proxy validation after JIT trace warmup + full post-tick C++ retirement
local tr_victim = make_ent()
local tr_stale_handle = tr_victim.Transform
local function warm_getrot(t) return select("#", t:GetRotation()), (t:GetRotation()) end
local function warm_mut(t, x, r, s)
    t:SetPosition(x, 0, -x)
    t:OffsetPosition(0.5, 0, -0.5)
    t:SetRotation(r)
    t:LoadRotation(r)
    t:SetScale(s, s, s)
end
do
    for i = 1, 400 do
        local n, r = warm_getrot(tr_stale_handle)
        assert(n == 1 and type(r) == "number", "warm valid GetRotation")
        warm_mut(tr_stale_handle, i * 0.01, (i % 180) - 90, 1.0)
    end
    tr_victim:Remove()
end

-- 6. Physics fields, SetShape (fresh/active/sleeping/parented), TickRate & IceSkater/Locomotor
do
    local parent = make_ent()
    MakeCharacterPhysics(parent, 10, 0.5)
    local child = make_ent()
    local wakes = 0
    child.OnPhysicsWake = function() wakes = wakes + 1 end
    local p = MakeCharacterPhysics(child, 25, 0.75)
    child.entity:SetParent(parent.entity)

    for i = 1, 200 do
        p:SetMass(25)
        p:SetCollisionGroup(COLLISION.CHARACTERS)
        p:SetCollisionMask(COLLISION.WORLD)
        p:SetMotorVel(3.5, 0, -1.5)
    end
    p:SetActive(false)
    local active_before = p:IsActive()
    p:SetActive(true)
    local active_after = p:IsActive()
    p:SetSphere(0.6)
    p:SetCapsule(0.8, 1.8)
    p:SetCylinder(0.7, 1.6)
    local mx, my, mz = p:GetMotorVel()
    record("phys_props", string.format("%.2f/%.2f/%.2f/%d/%d/%s/%s/%.1f",
        p:GetRadius(), p:GetMass(), p:GetHeight(),
        p:GetCollisionMask(), p:GetCollisionGroup(),
        tostring(active_before), tostring(active_after), mx))
    child:Remove()
    parent:Remove()

end

if not legacy then
    local TickRate = require("util/tickrate")
    local tr_rate = TickRate()
    tr_rate:SetMinSamples(2)
    tr_rate:SetMaxSamples(8)
    tr_rate:AddTick()
    record("tickrate_init", tostring(tr_rate.numdt))

    local mover = make_ent()
    mover.entity:AddAnimState()
    MakeCharacterPhysics(mover, 75, 0.5)
    mover:AddComponent("locomotor")
    mover:AddComponent("iceskater")
    mover.components.locomotor:RunForward()
    mover.components.locomotor:OnUpdate(FRAMES)
    mover.components.locomotor:Stop()
    record("iceskater_locomotor", tostring(mover.components.iceskater ~= nil))
    mover:Remove()
end

-- Wait 1.25s so tr_victim is retired across ticks AND f1 finishes its 1.0s auto-recycle timer into _proxyfxpool!
TheWorld:DoTaskInTime(1.25, function()
    if check_retired then
        local bystanders = {}
        for i = 1, 24 do
            local b = make_ent()
            b.Transform:SetPosition(100 + i, 0, 200 + i)
            b.Transform:SetRotation(33)
            b.Transform:SetScale(1.5, 1.5, 1.5)
            bystanders[i] = b
        end
        local stale_n, stale_v = warm_getrot(tr_stale_handle)
        warm_mut(tr_stale_handle, 999, -123, 9.0)
        record("stale_tr_getrot", string.format("%d/%s", stale_n, tostring(stale_v)))
        local intact = true
        for i = 1, 24 do
            local bx, by, bz = bystanders[i].Transform:GetWorldPosition()
            local br = bystanders[i].Transform:GetRotation()
            if math.abs(bx - (100 + i)) > 1e-3 or math.abs(bz - (200 + i)) > 1e-3 or math.abs(br - 33) > 1e-3 then
                intact = false
            end
            bystanders[i]:Remove()
        end
        record("stale_tr_bystanders_intact", intact)
    end

    if not legacy then
        local all_recycled_to_limbo = true
        for g in pairs(f1_guids) do
            local e = Ents[g]
            if not (e ~= nil and e:IsValid() and e:IsInLimbo()) then
                all_recycled_to_limbo = false
            end
        end
        local any_reused_guid = false
        local all_renamed = true
        local spawned_fx = {}
        for i = 1, 64 do
            local f2 = SpawnPrefab(pooled_fx_name2)
            spawned_fx[i] = f2
            if not (f2 ~= nil and Ents[f2.GUID] == f2 and f2.prefab == pooled_fx_name2) then
                all_renamed = false
            end
            if f2 ~= nil and f1_guids[f2.GUID] then
                any_reused_guid = true
            end
        end
        for i = 1, #spawned_fx do
            if spawned_fx[i] and spawned_fx[i]:IsValid() then spawned_fx[i]:Remove() end
        end
        record("server_fx_pool_reused", string.format("limbo=%s/renamed=%s/reused_guid=%s",
            tostring(all_recycled_to_limbo), tostring(all_renamed), tostring(any_reused_guid)))
    end
    for _, item in ipairs(results) do
        print("[P768513] " .. item)
    end
    print("[P768513] ALL_DONE")
end)
