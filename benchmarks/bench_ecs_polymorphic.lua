-- Milestone 3 Benchmark: DST-style Polymorphic ECS Dispatch, BehaviourTree,
-- and EntityScript Property/Metatable Lookups.
-- 500 entities x 15 distinct component classes with OnUpdate(dt)
-- + polymorphic BehaviourTree:Visit() traversal
-- + EntityScript metatable/property lookups across heterogeneous table layouts.

-- DST-style Class() helper (mirrors Klei scripts/class.lua)
local function Class(base, _ctor)
  local c = {}
  if not _ctor and type(base) == "function" then
    _ctor = base
    base = nil
  elseif type(base) == "table" then
    for i, v in pairs(base) do
      c[i] = v
    end
    c._base = base
  end
  c.__index = c
  local mt = {}
  mt.__call = function(class_tbl, ...)
    local obj = {}
    setmetatable(obj, c)
    if class_tbl._ctor then
      class_tbl._ctor(obj, ...)
    end
    return obj
  end
  c._ctor = _ctor
  setmetatable(c, mt)
  return c
end

-- EntityScript base class (metatable method & property lookups)
local EntityScript = Class(function(self, guid, prefab, x, z)
  self.GUID = guid
  self.prefab = prefab
  self.x = x
  self.y = 0
  self.z = z
  self.vx = ((guid * 7) % 11) - 5
  self.vz = ((guid * 13) % 9) - 4
  self.valid = true
  self.tags = { entity = true }
  self.components = {}
  self.updatecomponents = {}
  self.pendingtasks = nil
  self.accum = 0
end)

function EntityScript:IsValid()
  return self.valid
end

function EntityScript:HasTag(tag)
  return self.tags[tag] == true
end

function EntityScript:GetPosition()
  return self.x, self.y, self.z
end

function EntityScript:AddComponent(name, cmp)
  self.components[name] = cmp
  return cmp
end

function EntityScript:StartUpdatingComponent(cmp)
  self.updatecomponents[cmp] = true
end

-- 15 distinct component classes, each with a DIFFERENT table layout (heterogeneous keys)
-- and its own distinct OnUpdate(self, dt) function prototype!
local ComponentClasses = {}
local ComponentNames = {
  "locomotor", "health", "hunger", "sanity", "temperature",
  "combat", "burnable", "moisture", "perishable", "fueled",
  "growable", "sleeper", "aura", "workable", "follower"
}

-- Helper to create 15 distinct classes with distinct prototypes & heterogeneous table fields
do
  local C

  -- 1. Locomotor
  C = Class(function(self, inst)
    self.inst = inst; self.speed = 4.5; self.runspeed = 6.0; self.isrunning = true
  end)
  function C:OnUpdate(dt)
    local inst = self.inst
    local sp = self.isrunning and self.runspeed or self.speed
    inst.x = inst.x + inst.vx * dt * sp * 0.01
    inst.z = inst.z + inst.vz * dt * sp * 0.01
    inst.accum = inst.accum + sp * dt
  end
  ComponentClasses[1] = C

  -- 2. Health
  C = Class(function(self, inst)
    self.maxhealth = 150; self.currenthealth = 120; self.inst = inst; self.regen = 0.25; self.absorb = 0.1
  end)
  function C:OnUpdate(dt)
    local h = self.currenthealth + self.regen * dt
    if h > self.maxhealth then h = self.maxhealth end
    self.currenthealth = h
    self.inst.accum = self.inst.accum + h * 0.001
  end
  ComponentClasses[2] = C

  -- 3. Hunger
  C = Class(function(self, inst)
    self.burnrate = 1.0; self.hungerrate = 0.15; self.current = 100; self.max = 150; self.inst = inst
  end)
  function C:OnUpdate(dt)
    local c = self.current - self.hungerrate * self.burnrate * dt
    if c < 0 then c = self.max end
    self.current = c
    self.inst.accum = self.inst.accum + c * 0.001
  end
  ComponentClasses[3] = C

  -- 4. Sanity
  C = Class(function(self, inst)
    self.dapperness = 0.05; self.inst = inst; self.current = 180; self.max = 200; self.rate = -0.02
  end)
  function C:OnUpdate(dt)
    local s = self.current + (self.dapperness + self.rate) * dt
    if s > self.max then s = self.max elseif s < 0 then s = 0 end
    self.current = s
    self.inst.accum = self.inst.accum + s * 0.0005
  end
  ComponentClasses[4] = C

  -- 5. Temperature
  C = Class(function(self, inst)
    self.overheattemp = 70; self.current = 25; self.ambient = 20; self.inst = inst; self.rate = 0.1
  end)
  function C:OnUpdate(dt)
    self.current = self.current + (self.ambient - self.current) * self.rate * dt
    self.inst.accum = self.inst.accum + self.current * 0.001
  end
  ComponentClasses[5] = C

  -- 6. Combat
  C = Class(function(self, inst)
    self.damage = 34; self.min_attack_period = 0.4; self.cooldown = 0.2; self.inst = inst; self.range = 3.0
  end)
  function C:OnUpdate(dt)
    local cd = self.cooldown - dt
    if cd <= 0 then cd = self.min_attack_period end
    self.cooldown = cd
    self.inst.accum = self.inst.accum + cd * 0.01
  end
  ComponentClasses[6] = C

  -- 7. Burnable
  C = Class(function(self, inst)
    self.burning = false; self.burntime = 10; self.smolder = 0.0; self.inst = inst; self.flammability = 0.5
  end)
  function C:OnUpdate(dt)
    local sm = self.smolder + self.flammability * dt
    if sm > 1.0 then sm = 0.0 end
    self.smolder = sm
    self.inst.accum = self.inst.accum + sm * 0.01
  end
  ComponentClasses[7] = C

  -- 8. Moisture
  C = Class(function(self, inst)
    self.moisture = 10; self.maxmoisture = 100; self.dryingrate = 0.3; self.inst = inst; self.wet = false
  end)
  function C:OnUpdate(dt)
    local m = self.moisture - self.dryingrate * dt
    if m < 0 then m = 50 end
    self.moisture = m
    self.inst.accum = self.inst.accum + m * 0.001
  end
  ComponentClasses[8] = C

  -- 9. Perishable
  C = Class(function(self, inst)
    self.perishtime = 480; self.perishremainingtime = 300; self.inst = inst; self.localMultiplier = 1.0
  end)
  function C:OnUpdate(dt)
    local rem = self.perishremainingtime - dt * self.localMultiplier
    if rem <= 0 then rem = self.perishtime end
    self.perishremainingtime = rem
    self.inst.accum = self.inst.accum + rem * 0.0001
  end
  ComponentClasses[9] = C

  -- 10. Fueled
  C = Class(function(self, inst)
    self.maxfuel = 180; self.currentfuel = 90; self.rate = 1.0; self.consuming = true; self.inst = inst
  end)
  function C:OnUpdate(dt)
    if self.consuming then
      local f = self.currentfuel - self.rate * dt
      if f <= 0 then f = self.maxfuel end
      self.currentfuel = f
      self.inst.accum = self.inst.accum + f * 0.001
    end
  end
  ComponentClasses[10] = C

  -- 11. Growable
  C = Class(function(self, inst)
    self.stage = 1; self.maxstage = 3; self.progress = 0; self.inst = inst; self.growrate = 0.05
  end)
  function C:OnUpdate(dt)
    local p = self.progress + self.growrate * dt
    if p >= 1.0 then
      p = 0
      self.stage = (self.stage % self.maxstage) + 1
    end
    self.progress = p
    self.inst.accum = self.inst.accum + p * 0.01
  end
  ComponentClasses[11] = C

  -- 12. Sleeper
  C = Class(function(self, inst)
    self.asleep = false; self.resistance = 2; self.wearoff = 0.5; self.inst = inst; self.timer = 0
  end)
  function C:OnUpdate(dt)
    local t = self.timer + dt * self.wearoff
    if t > 5.0 then t = 0 end
    self.timer = t
    self.inst.accum = self.inst.accum + t * 0.005
  end
  ComponentClasses[12] = C

  -- 13. Aura
  C = Class(function(self, inst)
    self.radius = 4.0; self.tickperiod = 0.5; self.elapsed = 0; self.inst = inst; self.strength = 1.2
  end)
  function C:OnUpdate(dt)
    local e = self.elapsed + dt
    if e >= self.tickperiod then e = e - self.tickperiod end
    self.elapsed = e
    self.inst.accum = self.inst.accum + e * self.strength * 0.01
  end
  ComponentClasses[13] = C

  -- 14. Workable
  C = Class(function(self, inst)
    self.workleft = 10; self.maxwork = 10; self.inst = inst; self.regen = 0.02
  end)
  function C:OnUpdate(dt)
    local w = self.workleft + self.regen * dt
    if w > self.maxwork then w = self.maxwork end
    self.workleft = w
    self.inst.accum = self.inst.accum + w * 0.001
  end
  ComponentClasses[14] = C

  -- 15. Follower
  C = Class(function(self, inst)
    self.maxfollowtime = 60; self.targettime = 30; self.inst = inst; self.loyalty = 1.0
  end)
  function C:OnUpdate(dt)
    local tt = self.targettime - dt
    if tt <= 0 then tt = self.maxfollowtime end
    self.targettime = tt
    self.inst.accum = self.inst.accum + tt * 0.001
  end
  ComponentClasses[15] = C
end

-- Polymorphic BehaviourTree (mirrors DST scripts/behaviourtree.lua)
local READY, RUNNING, FAILED, SUCCESS = 0, 1, 2, 3

local BehaviourNode = Class(function(self, name, children)
  self.name = name
  self.children = children
  self.status = READY
end)
function BehaviourNode:Visit() self.status = FAILED end

local PriorityNode = Class(BehaviourNode, function(self, children, period)
  BehaviourNode._ctor(self, "Priority", children)
  self.idx = 1
  self.period = period or 0.5
end)
function PriorityNode:Visit()
  local children = self.children
  for i = 1, #children do
    local child = children[i]
    child:Visit()
    if child.status == RUNNING or child.status == SUCCESS then
      self.status = child.status
      return
    end
  end
  self.status = FAILED
end

local SequenceNode = Class(BehaviourNode, function(self, children)
  BehaviourNode._ctor(self, "Sequence", children)
end)
function SequenceNode:Visit()
  local children = self.children
  for i = 1, #children do
    local child = children[i]
    child:Visit()
    if child.status ~= SUCCESS then
      self.status = child.status
      return
    end
  end
  self.status = SUCCESS
end

local WhileNode = Class(BehaviourNode, function(self, cond, name, node)
  BehaviourNode._ctor(self, name, { node })
  self.cond = cond
end)
function WhileNode:Visit()
  if self.cond() then
    local child = self.children[1]
    child:Visit()
    self.status = child.status
  else
    self.status = FAILED
  end
end

local ConditionNode = Class(BehaviourNode, function(self, fn, name)
  BehaviourNode._ctor(self, name)
  self.fn = fn
end)
function ConditionNode:Visit()
  self.status = self.fn() and SUCCESS or FAILED
end

local ActionNode = Class(BehaviourNode, function(self, fn, name)
  BehaviourNode._ctor(self, name)
  self.fn = fn
end)
function ActionNode:Visit()
  self.fn()
  self.status = SUCCESS
end

local WaitNode = Class(BehaviourNode, function(self, ticks)
  BehaviourNode._ctor(self, "Wait")
  self.ticks = ticks
  self.count = 0
end)
function WaitNode:Visit()
  self.count = self.count + 1
  if self.count >= self.ticks then
    self.count = 0
    self.status = SUCCESS
  else
    self.status = RUNNING
  end
end

local ParallelNode = Class(BehaviourNode, function(self, children)
  BehaviourNode._ctor(self, "Parallel", children)
end)
function ParallelNode:Visit()
  local children = self.children
  local any_running = false
  for i = 1, #children do
    local child = children[i]
    child:Visit()
    if child.status == RUNNING then any_running = true end
  end
  self.status = any_running and RUNNING or SUCCESS
end

-- Build 500 entities, each with 5-6 distinct updating components (covering all 15 classes!)
-- plus a polymorphic BehaviourTree on 100 "mob" entities.
local UpdatingEnts = {}
local AllEnts = {}
local Brains = {}

for i = 1, 500 do
  local ent = EntityScript(i, "prefab_" .. (i % 15), i * 0.5, -i * 0.25)
  -- Give each entity slightly different extra properties so hash layouts vary!
  ent["extra_" .. (i % 7)] = i * 0.1
  if (i % 2) == 0 then ent.tags.mob = true end
  if (i % 3) == 0 then ent.tags.hostile = true end
  -- Attach 6 distinct component classes per entity (rotated across all 15 classes)
  for slot = 0, 5 do
    local cidx = ((i + slot * 3) % 15) + 1
    local cmp = ComponentClasses[cidx](ent)
    ent:AddComponent(ComponentNames[cidx], cmp)
    ent:StartUpdatingComponent(cmp)
  end
  UpdatingEnts[i] = ent
  AllEnts[i] = ent

  if i <= 100 then
    local e = ent
    local tree = PriorityNode({
      WhileNode(function() return e.accum > 1e9 end, "Panic",
        ActionNode(function() e.accum = e.accum - 1.0 end, "Calm")),
      SequenceNode({
        ConditionNode(function() return e:IsValid() end, "IsValid"),
        ParallelNode({
          WaitNode(3),
          ActionNode(function() e.accum = e.accum + 0.01 end, "Wander"),
        }),
      }),
      ActionNode(function() e.accum = e.accum + 0.005 end, "Idle"),
    }, 0.5)
    Brains[i] = tree
  end
end

-- Workload 1: DST UpdatingEnts polymorphic component OnUpdate(dt) loop
local function run_ecs_updates(ticks)
  local dt = 1.0 / 30.0
  for t = 1, ticks do
    for _, ent in pairs(UpdatingEnts) do
      for cmp in pairs(ent.updatecomponents) do
        cmp:OnUpdate(dt)
      end
    end
  end
end

-- Workload 2: Polymorphic BehaviourTree:Visit() traversal
local function run_bt_visits(ticks)
  local nb = #Brains
  for t = 1, ticks do
    for i = 1, nb do
      Brains[i]:Visit()
    end
  end
end

-- Workload 3: EntityScript metatable method & heterogeneous property lookups
local function run_prop_lookups(ticks)
  local sum = 0
  local n = #AllEnts
  for t = 1, ticks do
    for i = 1, n do
      local e = AllEnts[i]
      if e:IsValid() then
        local x, y, z = e:GetPosition()
        local bonus = e:HasTag("mob") and 1.0 or 0.5
        if e:HasTag("hostile") then bonus = bonus + 0.25 end
        sum = sum + (x + y + z) * 0.001 + bonus + e.accum * 1e-6
      end
    end
  end
  return sum
end

local t0 = os.clock()
run_ecs_updates(500)
local t1 = os.clock()
run_bt_visits(1600)
local t2 = os.clock()
local prop_sum = run_prop_lookups(1600)
local t3 = os.clock()

local total_accum = 0
for i = 1, #AllEnts do
  total_accum = total_accum + AllEnts[i].accum
end

assert(total_accum > 0 and prop_sum ~= 0)
print(string.format(
  "ecs_ms=%.2f bt_ms=%.2f prop_ms=%.2f total_ms=%.2f checksum=%.4f",
  (t1 - t0) * 1000.0,
  (t2 - t1) * 1000.0,
  (t3 - t2) * 1000.0,
  (t3 - t0) * 1000.0,
  total_accum + prop_sum
))
