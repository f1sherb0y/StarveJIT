-- Round 25 Standalone Benchmark: Warm Spawn + Snowball Freeze Workload
-- Models DST 1,060-entity spawn (Class + props + _ctor + polymorphic AddComponent
-- + ListenForEvent/AddListener + StateGraph GoToState) and Snowball Freeze
-- (BehaviourNode:Stop recursive polymorphic traversal + RemoveListener/next()==nil
-- + PushEvent_Internal + GoToState).

local prof_ok, prof = pcall(require, "starvejit.profiler")
local util_ok, jutil = pcall(require, "starvejit.util")

local function now_ms()
  if prof_ok and prof.clock_ns then
    return prof.clock_ns() / 1e6
  end
  return os.clock() * 1000.0
end

-- Exact Lua 5.1 property-proxy Class() pattern
local function __index(t, k)
  local p = rawget(t, "_")[k]
  if p ~= nil then
    return p[1]
  end
  return getmetatable(t)[k]
end

local function __newindex(t, k, v)
  local p = rawget(t, "_")[k]
  if p == nil then
    rawset(t, k, v)
  else
    local old = p[1]
    p[1] = v
    p[2](t, v, old)
  end
end

local function Class(base, _ctor, props)
  local c = {}
  if type(base) == "function" then
    if type(_ctor) == "table" and props == nil then
      props = _ctor
    end
    _ctor = base
    base = nil
  elseif type(base) == "table" then
    for i, v in pairs(base) do
      c[i] = v
    end
    c._base = base
  end
  if props ~= nil then
    c.__index = __index
    c.__newindex = __newindex
  else
    c.__index = c
  end
  local mt = {}
  mt.__call = function(class_tbl, ...)
    local obj = {}
    if props ~= nil then
      obj._ = {}
      for k, v in pairs(props) do
        obj._[k] = { nil, v }
      end
    end
    setmetatable(obj, c)
    if c._ctor then
      c._ctor(obj, ...)
    end
    return obj
  end
  c._ctor = _ctor
  setmetatable(c, mt)
  return c
end

local function RemoveByValue(t, value)
  if t ~= nil then
    for i, v in ipairs(t) do
      if v == value then
        table.remove(t, i)
        return i
      end
    end
  end
end

-- Event system (AddListener / RemoveListener / PushEvent_Internal)
local function AddListener(t, event, inst, fn)
  local listeners = t[event]
  if not listeners then
    listeners = {}
    t[event] = listeners
  end
  local listener_fns = listeners[inst]
  if not listener_fns then
    listener_fns = {}
    listeners[inst] = listener_fns
  end
  table.insert(listener_fns, fn)
end

local function RemoveListener(t, event, inst, fn)
  if not t then return end
  local listeners = t[event]
  if not listeners then return end
  local listener_fns = listeners[inst]
  if listener_fns then
    RemoveByValue(listener_fns, fn)
    if next(listener_fns) == nil then
      listeners[inst] = nil
    end
  end
  if next(listeners) == nil then
    t[event] = nil
  end
end

-- EntityScript
local Components = {}
local PostInitFns = {}

local function LoadComponent(name)
  return Components[name]
end

local EntityScript = Class(function(self, guid, prefab)
  self.GUID = guid
  self.prefab = prefab
  self.valid = true
  self.components = {}
  self.lower_components_shadow = {}
  self.tags = {}
  self.event_listeners = nil
  self.event_listening = nil
  self.sg = nil
  self.brain = nil
  self.replica = {}
  self.inlimbo = false
  self.spawntime = 0
  self.actioncomponents = {}
end)

function EntityScript:IsValid()
  return self.valid
end

function EntityScript:AddTag(tag)
  self.tags[tag] = true
end

function EntityScript:RemoveTag(tag)
  self.tags[tag] = nil
end

function EntityScript:HasTag(tag)
  return self.tags[tag] == true
end

function EntityScript:ListenForEvent(event, fn, source)
  source = source or self
  if not source.event_listeners then
    source.event_listeners = {}
  end
  AddListener(source.event_listeners, event, self, fn)
  if not self.event_listening then
    self.event_listening = {}
  end
  AddListener(self.event_listening, event, source, fn)
end

function EntityScript:RemoveEventCallback(event, fn, source)
  assert(type(fn) == "function")
  source = source or self
  RemoveListener(source.event_listeners, event, self, fn)
  RemoveListener(self.event_listening, event, source, fn)
end

function EntityScript:PushEvent(event, data)
  if self.event_listeners then
    local listeners = self.event_listeners[event]
    if listeners then
      local tocall = {}
      for entity, fns in pairs(listeners) do
        for i, fn in ipairs(fns) do
          table.insert(tocall, fn)
        end
      end
      for i, fn in ipairs(tocall) do
        fn(self, data)
      end
    end
  end
end

function EntityScript:AddComponent(name)
  local lower_name = string.lower(name)
  if self.lower_components_shadow[lower_name] ~= nil then
    return self.components[lower_name]
  end
  local cmp = LoadComponent(name)
  if not cmp then
    error("component " .. name .. " does not exist!")
  end
  local loadedcmp = cmp(self)
  self.components[name] = loadedcmp
  self.lower_components_shadow[lower_name] = true
  local postinitfns = PostInitFns[name]
  if postinitfns then
    for _, fn in ipairs(postinitfns) do
      fn(loadedcmp, self)
    end
  end
  return loadedcmp
end

function EntityScript:RemoveAllEventCallbacks()
  if self.event_listening then
    for event, sources in pairs(self.event_listening) do
      for source, fns in pairs(sources) do
        if source.event_listeners then
          local listeners = source.event_listeners[event]
          if listeners then
            listeners[self] = nil
          end
        end
      end
    end
    self.event_listening = nil
  end
  if self.event_listeners then
    for event, listeners in pairs(self.event_listeners) do
      for listener, fns in pairs(listeners) do
        if listener.event_listening then
          local sources = listener.event_listening[event]
          if sources then
            sources[self] = nil
          end
        end
      end
    end
    self.event_listeners = nil
  end
end

-- StateGraph
local SGTagsToEntTags = {
  busy = true, moving = true, attack = true, idle = true,
  frozen = true, sleeping = true, dead = true, hit = true,
}

local StateGraphInstance = Class(function(self, sg, inst)
  self.sg = sg
  self.inst = inst
  self.currentstate = nil
  self.laststate = nil
  self.statemem = {}
  self.tags = {}
  self.timeinstate = 0
  self.timeout = nil
  self.timelineindex = nil
  self.lastupdatetime = 0
  self.statestarttime = 0
end)

function StateGraphInstance:GoToState(statename, params)
  local state = self.sg.states[statename]
  if not state then return end
  if self.currentstate ~= nil and self.currentstate.onexit ~= nil then
    self.currentstate.onexit(self.inst, statename)
  end
  self.statemem = {}
  self.lasttags = self.tags
  self.tags = {}
  if state.tags ~= nil then
    for k, v in pairs(state.tags) do
      self.tags[k] = true
    end
  end
  for k, v in pairs(SGTagsToEntTags) do
    if self.tags[k] then
      self.inst:AddTag(k)
    else
      self.inst:RemoveTag(k)
    end
  end
  self.timeout = nil
  self.laststate = self.currentstate
  self.currentstate = state
  self.timeinstate = 0
  self.timelineindex = state.timeline ~= nil and 1 or nil
  if state.onenter ~= nil then
    state.onenter(self.inst, params)
  end
  self.inst:PushEvent("newstate", { statename = statename })
  self.lasttags = nil
end

-- BehaviourTree (polymorphic subclasses + recursive Stop())
local READY = "READY"
local BehaviourNode = Class(function(self, name, children)
  self.name = name or ""
  self.children = children
  self.status = READY
  self.lastresult = READY
  self.nextupdatetick = 0
  if children then
    for i, k in ipairs(children) do
      k.parent = self
    end
  end
end)

function BehaviourNode:Stop()
  if self.OnStop then
    self:OnStop()
  end
  if self.children then
    for idx, child in ipairs(self.children) do
      child:Stop()
    end
  end
end

local PriorityNode = Class(BehaviourNode, function(self, children, period)
  BehaviourNode._ctor(self, "Priority", children)
  self.period = period or 1
  self.idx = nil
end)

local SequenceNode = Class(BehaviourNode, function(self, children)
  BehaviourNode._ctor(self, "Sequence", children)
  self.idx = 1
end)

local WhileNode = Class(BehaviourNode, function(self, cond, name, node)
  BehaviourNode._ctor(self, name or "While", { node })
  self.cond = cond
end)

local ParallelNode = Class(BehaviourNode, function(self, children, name)
  BehaviourNode._ctor(self, name or "Parallel", children)
end)

local ConditionNode = Class(BehaviourNode, function(self, fn, name)
  BehaviourNode._ctor(self, name or "Condition")
  self.fn = fn
end)

local ActionNode = Class(BehaviourNode, function(self, action, name)
  BehaviourNode._ctor(self, name or "Action")
  self.action = action
end)

local EventNode = Class(BehaviourNode, function(self, inst, event, child)
  BehaviourNode._ctor(self, "Event(" .. event .. ")", { child })
  self.inst = inst
  self.event = event
  self.fn = function() self.triggered = true end
  self.inst:ListenForEvent(self.event, self.fn)
end)

function EventNode:OnStop()
  if self.fn then
    self.inst:RemoveEventCallback(self.event, self.fn)
    self.fn = nil
  end
end

local Brain = Class(function(self, inst, root)
  self.inst = inst
  self.bt = root
  self.stopped = false
end)

function Brain:Stop()
  if self.bt then
    self.bt:Stop()
  end
  self.stopped = true
end

-- 18 distinct heterogeneous component classes (half with props, half without; sizes 4..24 fields)
local function nop_setter(self, val, old) end
local function nop_cb(inst, data) end

Components.combat = Class(function(self, inst)
  self.inst = inst
  self.nextbattlecrytime = nil
  self.battlecryenabled = true
  self.attackrange = 3
  self.hitrange = 3
  self.areahitrange = nil
  self.areahitdamagepercent = nil
  self.defaultdamage = 20
  self.playerdamagepercent = 1
  self.min_attack_period = 2
  self.laststartattacktime = 0
  self.lastwasattackedtime = 0
  self.keeptargetfn = nil
  self.keeptargettimeout = 0
  self.hiteffectsymbol = "marker"
  self.canattack = true
  self.lasttargetGUID = nil
  self.target = nil
  self.panic_thresh = nil
  self.forcefacing = true
  self.bonusdamagefn = nil
  self.externaldamagemultipliers = {}
  inst:ListenForEvent("attacked", nop_cb)
  inst:ListenForEvent("onattackother", nop_cb)
end, {
  target = nop_setter,
  canattack = nop_setter,
  min_attack_period = nop_setter,
  attackrange = nop_setter,
})

Components.health = Class(function(self, inst)
  self.inst = inst
  self.maxhealth = 100
  self.minhealth = 0
  self.currenthealth = 100
  self.invincible = false
  self.absorb = 0
  self.playerabsorb = 0
  self.destroytime = nil
  self.fire_damage_scale = 1
  self.nofadeout = false
  self.penalty = 0
  self.canmurder = true
  self.canheal = true
  self.takingfiredamage = false
  self.takingfiredamagetime = 0
  self.redirect = nil
  self.deltamodifierfn = nil
  inst:ListenForEvent("death", nop_cb)
end, {
  currenthealth = nop_setter,
  maxhealth = nop_setter,
  invincible = nop_setter,
  penalty = nop_setter,
  takingfiredamage = nop_setter,
})

Components.locomotor = Class(function(self, inst)
  self.inst = inst
  self.dest = nil
  self.atdestfn = nil
  self.bufferedaction = nil
  self.arrive_step_dist = 0.1
  self.arrive_dist = 0.1
  self.walkspeed = 4
  self.runspeed = 6
  self.throttle = 1
  self.creep_check_timeout = 0
  self.slowmultiplier = 0.6
  self.fastmultiplier = 1.3
  self.groundspeedmultiplier = 1.0
  self.enablegroundspeedmultiplier = true
  self.isrunning = false
  self.wasoncreep = false
  self.triggerscreep = true
  self.is_prediction_enabled = false
  self.externalspeedmultipliers = {}
  inst:ListenForEvent("locomote", nop_cb)
end, {
  walkspeed = nop_setter,
  runspeed = nop_setter,
})

Components.freezable = Class(function(self, inst)
  self.inst = inst
  self.state = "NORMAL"
  self.resistance = 1
  self.coldness = 0
  self.wearofftime = 10
  self.damagetobreak = 0
  self.damagetaken = 0
  self.fxlevel = 1
  self.fxdata = {}
  self.fxchildren = {}
  self.diminishingreturns = false
  self.extraresist = 0
  inst:ListenForEvent("attacked", nop_cb)
  inst:ListenForEvent("onignite", nop_cb)
end, {
  coldness = nop_setter,
  state = nop_setter,
})
function Components.freezable:AddColdness(coldness, freezetime)
  self.coldness = self.coldness + coldness
  if self.coldness >= self.resistance then
    self.state = "FROZEN"
    self.inst:PushEvent("freeze", { freezetime = freezetime })
  end
end

Components.burnable = Class(function(self, inst)
  self.inst = inst
  self.flammability = 1
  self.fxdata = {}
  self.fxlevel = 1
  self.fxchildren = {}
  self.burning = false
  self.burntime = nil
  self.extinguishimmediately = true
  self.smoldering = false
  self.onignite = nil
  self.onextinguish = nil
  self.onburnt = nil
  self.canlight = true
  inst:ListenForEvent("onextinguish", nop_cb)
end, {
  burning = nop_setter,
  smoldering = nop_setter,
  canlight = nop_setter,
})

Components.sleeper = Class(function(self, inst)
  self.inst = inst
  self.isasleep = false
  self.resistance = 1
  self.sleepiness = 0
  self.wearofftime = 10
  self.testperiod = 4
  self.lasttransitiontime = 0
  self.sleeptestfn = nop_cb
  self.waketestfn = nop_cb
  self.hibernate = false
  self.diminishingreturns = false
  inst:ListenForEvent("onwakeup", nop_cb)
  inst:ListenForEvent("gotosleep", nop_cb)
end, {
  isasleep = nop_setter,
})

Components.lootdropper = Class(function(self, inst)
  self.inst = inst
  self.numrandomloot = nil
  self.randomloot = nil
  self.chancerandomloot = nil
  self.totalrandomweight = nil
  self.chanceloot = nil
  self.ifnotchanceloot = nil
  self.droppingchanceloot = false
  self.loot = nil
  self.chanceloottable = nil
  self.trappable = true
  self.min_speed = nil
  self.max_speed = nil
end)

Components.eater = Class(function(self, inst)
  self.inst = inst
  self.eater = false
  self.strongstomach = false
  self.preferseating = { "MEAT" }
  self.caneat = { "MEAT", "VEGGIE" }
  self.oneatfn = nil
  self.lasteattime = nil
  self.ignoresspoilage = false
  self.eatwholestack = false
  self.healthabsorption = 1
  self.hungerabsorption = 1
  self.sanityabsorption = 1
end, {
  caneat = nop_setter,
  preferseating = nop_setter,
})

Components.follower = Class(function(self, inst)
  self.inst = inst
  self.leader = nil
  self.targettime = nil
  self.maxfollowtime = nil
  self.canaccepttarget = true
  self.keepdeadleader = false
  self.portnearleader = true
  self.cached_player_leader_userid = nil
  inst:ListenForEvent("stopfollowing", nop_cb)
end, {
  leader = nop_setter,
})

Components.inventory = Class(function(self, inst)
  self.inst = inst
  self.isopen = false
  self.isvisible = false
  self.ignoreoverflow = false
  self.itemslots = {}
  self.maxslots = 15
  self.equipslots = {}
  self.activeitem = nil
  self.acceptsstacks = true
  self.ignorescangoincontainer = false
  self.opencontainers = {}
  self.dropondeath = true
  self.heavyobstaclephysics_override = nil
  inst:ListenForEvent("itemget", nop_cb)
end, {
  activeitem = nop_setter,
  isopen = nop_setter,
})

Components.inspectable = Class(function(self, inst)
  self.inst = inst
  self.description = nil
  self.getstatus = nil
  self.nameoverride = nil
end)

Components.hauntable = Class(function(self, inst)
  self.inst = inst
  self.onhaunt = nil
  self.onunhaunt = nil
  self.haunted = false
  self.hauntvalue = nil
  self.no_wipe_value = false
  self.cooldowntimer = 0
  self.cooldown = nil
  self.panic = false
  self.panictimer = 0
  self.usefx = true
  self.flicker = "off"
end)

Components.knownlocations = Class(function(self, inst)
  self.inst = inst
  self.locations = {}
end)

Components.sanityaura = Class(function(self, inst)
  self.inst = inst
  self.aura = 0
  self.aurafn = nil
  self.fallofffn = nil
  self.max_distsq = 100
end)

Components.talker = Class(function(self, inst)
  self.inst = inst
  self.task = nil
  self.ignoring = nil
  self.mod_str_fn = nil
  self.offset = nil
  self.offset_fn = nil
  self.colour = nil
  self.font = nil
  self.fontsize = nil
  self.chatter = nil
end)

Components.trader = Class(function(self, inst)
  self.inst = inst
  self.enabled = true
  self.deleteitemonaccept = true
  self.acceptnontradable = false
  self.test = nil
  self.abletoaccepttest = nil
  self.onaccept = nil
  self.onrefuse = nil
end, {
  enabled = nop_setter,
})

Components.werebeast = Class(function(self, inst)
  self.inst = inst
  self.onsetwerefn = nil
  self.onsetnormalfn = nil
  self.triggerlimit = 4
  self.triggeramount = 0
  self.weretime = 60
  self.were = false
  inst:ListenForEvent("moonphasechanged", nop_cb)
end)

Components.homeseeker = Class(function(self, inst)
  self.inst = inst
  self.removecomponent = true
  self.home = nil
  self.onhomeremoved = function() self.home = nil end
end)

for k in pairs(Components) do
  PostInitFns[k] = {}
end

-- 7 StateGraphs
local SGs = {}
local function make_sg(name)
  local sg = {
    name = name,
    states = {
      idle = {
        name = "idle",
        tags = { idle = true, canrotate = true },
        onenter = function(inst) inst.inlimbo = false end,
        onexit = function(inst) end,
      },
      frozen = {
        name = "frozen",
        tags = { busy = true, frozen = true },
        onenter = function(inst) end,
        onexit = function(inst) end,
      },
    }
  }
  SGs[name] = sg
  return sg
end

local Archetypes = {
  { name = "pigman",  n = 200, sg = make_sg("SGpig"),
    cmps = { "combat","health","locomotor","freezable","burnable","sleeper","lootdropper","eater","follower","inventory","inspectable","hauntable","knownlocations","talker","trader","werebeast","homeseeker" } },
  { name = "spider",  n = 200, sg = make_sg("SGspider"),
    cmps = { "combat","health","locomotor","freezable","burnable","sleeper","lootdropper","eater","follower","inspectable","hauntable","knownlocations","sanityaura","homeseeker" } },
  { name = "hound",   n = 160, sg = make_sg("SGhound"),
    cmps = { "combat","health","locomotor","freezable","burnable","sleeper","lootdropper","eater","follower","inspectable","hauntable","knownlocations","sanityaura" } },
  { name = "bee",     n = 160, sg = make_sg("SGbee"),
    cmps = { "combat","health","locomotor","freezable","burnable","sleeper","lootdropper","inspectable","hauntable","knownlocations","homeseeker" } },
  { name = "beefalo", n = 100, sg = make_sg("SGbeefalo"),
    cmps = { "combat","health","locomotor","freezable","burnable","sleeper","lootdropper","eater","follower","inspectable","hauntable","knownlocations","trader","homeseeker" } },
  { name = "frog",    n = 120, sg = make_sg("SGfrog"),
    cmps = { "combat","health","locomotor","freezable","burnable","sleeper","lootdropper","inspectable","hauntable","knownlocations" } },
  { name = "rabbit",  n = 120, sg = make_sg("SGrabbit"),
    cmps = { "health","locomotor","freezable","burnable","sleeper","lootdropper","eater","inspectable","hauntable","knownlocations","homeseeker" } },
}

local function always_false() return false end
local function nop_act() end

local function build_brain(inst)
  local root = PriorityNode({
    WhileNode(always_false, "OnFire", SequenceNode({
      ConditionNode(always_false, "IsBurning"),
      ActionNode(nop_act, "Panic"),
    })),
    EventNode(inst, "gohome", SequenceNode({
      ConditionNode(always_false, "HasHome"),
      ActionNode(nop_act, "GoHome"),
    })),
    ParallelNode({
      ConditionNode(always_false, "CanFight"),
      WhileNode(always_false, "Chase", SequenceNode({
        ConditionNode(always_false, "HasTarget"),
        ActionNode(nop_act, "Attack"),
        ConditionNode(always_false, "InRange"),
      })),
    }, "CombatBranch"),
    SequenceNode({
      ConditionNode(always_false, "HasLeader"),
      WhileNode(always_false, "Follow", ActionNode(nop_act, "MoveToLeader")),
      ConditionNode(always_false, "NearLeader"),
    }),
    EventNode(inst, "attacked", ActionNode(nop_act, "Retaliate")),
    SequenceNode({
      ConditionNode(always_false, "CanEat"),
      ActionNode(nop_act, "FindFood"),
      ActionNode(nop_act, "Wander"),
    }),
  }, 0.25)
  return Brain(inst, root)
end

local next_guid = 1
local function SpawnEntity(arch)
  local e = EntityScript(next_guid, arch.name)
  next_guid = next_guid + 1
  local cmps = arch.cmps
  for i = 1, #cmps do
    e:AddComponent(cmps[i])
  end
  e.sg = StateGraphInstance(arch.sg, e)
  e.sg:GoToState("idle")
  e.brain = build_brain(e)
  return e
end

local want_prof = false
local want_nogc = false
local want_t15 = false
if arg then
  for i = 1, #arg do
    if arg[i] == "--prof" then want_prof = true end
    if arg[i] == "--nogc" then want_nogc = true end
    if arg[i] == "--t15" then want_t15 = true end
  end
end

if want_t15 then
  local jit = require("starvejit")
  jit.off(EntityScript.AddComponent)
  jit.off(EntityScript.ListenForEvent)
  jit.off(EntityScript.RemoveEventCallback)
  jit.off(EntityScript.PushEvent)
  jit.off(EntityScript.RemoveAllEventCallbacks)
  jit.off(AddListener)
  jit.off(RemoveListener)
  jit.off(RemoveByValue)
  jit.off(StateGraphInstance.GoToState)
  jit.off(BehaviourNode.Stop)
  jit.off(BehaviourNode._ctor)
  jit.off(EntityScript._ctor)
  jit.off(getmetatable(EntityScript).__call)
  for _, c in pairs(Components) do
    if c._ctor then jit.off(c._ctor) end
  end
end

local function run_iter(tag, do_prof)
  collectgarbage("collect")
  if want_nogc then collectgarbage("stop") end
  local mem0 = collectgarbage("count")
  if do_prof and prof_ok then
    prof.start({ interval_us = 200, sample_mode = "z" })
  end
  local spawned = {}
  local t0 = now_ms()
  for a = 1, #Archetypes do
    local arch = Archetypes[a]
    for i = 1, arch.n do
      spawned[#spawned + 1] = SpawnEntity(arch)
    end
  end
  local t1 = now_ms()

  local s0 = now_ms()
  for i = 1, #spawned do
    local e = spawned[i]
    if e:IsValid() then
      if e.brain then e.brain:Stop() end
      if e.components.freezable then e.components.freezable:AddColdness(10, 5) end
      if e.sg then e.sg:GoToState("idle") end
    end
  end
  local s1 = now_ms()

  local r0 = now_ms()
  for i = 1, #spawned do
    local e = spawned[i]
    if e:IsValid() then
      e:RemoveAllEventCallbacks()
      e.valid = false
    end
  end
  local r1 = now_ms()
  local mem1 = collectgarbage("count")

  if do_prof and prof_ok then
    prof.stop()
    local tmp_dir = os.getenv("TMPDIR") or "/tmp"
    prof.dump(tmp_dir .. "/r25_bench.sjprof")
  end

  local nt = 0
  if util_ok and jutil.traceinfo then
    for i = 1, 16384 do if jutil.traceinfo(i) then nt = nt + 1 end end
  end
  if want_nogc then collectgarbage("restart") end
  io.write(string.format("R25_BENCH %-4s spawn=%6.2fms snow=%6.2fms rem=%6.2fms tot=%6.2fms alloc=%7.1fKB traces=%d\n",
    tag, t1 - t0, s1 - s0, r1 - r0, (t1 - t0) + (s1 - s0) + (r1 - r0), mem1 - mem0, nt))
end

for r = 1, 5 do
  run_iter("R" .. r, want_prof and r == 5)
end
