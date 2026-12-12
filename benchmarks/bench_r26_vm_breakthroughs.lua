-- Round 26A Standalone VM/JIT Breakthrough Microbenchmark Suite
-- Models exact forensic .sjprof hotspots from Round 25 (73c8bc0) for P1..P5:
--   P1: Tier-1.5 vararg LJ_TTAB.__call + direct vararg + FF_rawset + STUB_FNEW
--   P2: Tier-1.5 caller -> small non-looping BC_JFUNCF callees (SJ_MJIT_F_T15_DIRECT)
--   P3: Recursive BehaviourNode:Stop (18 heterogeneous subclasses, called via pcall & Lua)
--   P4: Polymorphic side-trace return-cascade trace count & runtime
--   P5: Colocated hbits=6 (40 fields, 1600B) + presized hbits=7..9 (100..400 keys)

local clock = os.clock
local sj = starvejit
local sink

local function run_case(name, fn, warm, nogc)
  for _ = 1, (warm or 1) do fn() end
  collectgarbage("collect")
  if nogc then collectgarbage("stop") end
  local t0 = clock()
  local r = fn()
  local dt = (clock() - t0) * 1000
  if nogc then collectgarbage("restart") end
  print(string.format("%-26s %8.3f ms  chk=%s", name, dt, tostring(r)))
end

-- =========================================================================
-- P1: Tier-1.5 vararg Class __call, direct vararg, FF_rawset, STUB_FNEW
-- =========================================================================
do
  local function MakeClass(ctor, props)
    local c = {}
    if props then
      c.__index = function(t, k)
        local p = rawget(t, "_")
        if p then
          local e = p[k]
          if e then return e[1] end
        end
        return c[k]
      end
      c.__newindex = function(t, k, v)
        local p = rawget(t, "_")
        if p then
          local e = p[k]
          if e then
            local old = e[1]
            e[1] = v
            if e[2] then e[2](t, v, old) end
            return
          end
        end
        rawset(t, k, v)
      end
    else
      c.__index = c
    end
    c._ctor = ctor
    local mt = {}
    mt.__call = function(class_tbl, ...)
      local obj = {}
      if props ~= nil then
        obj._ = {}
        for k, v in pairs(props) do obj._[k] = { nil, v } end
      end
      setmetatable(obj, c)
      if c._ctor then c._ctor(obj, ...) end
      return obj
    end
    setmetatable(c, mt)
    if sj then
      sj.off(mt.__call)
      -- Passing nil to off() disables the entire engine.
      if c.__newindex then sj.off(c.__newindex) end
    end
    return c
  end

  local SimpleCls = MakeClass(function(self, inst, a, b)
    self.inst = inst; self.a = a; self.b = b; self.c = a + b
  end)
  if sj then sj.off(SimpleCls._ctor) end

  local PropsCls = MakeClass(function(self, inst, a)
    self.inst = inst; self.x = a; self.hp = 100
  end, { hp = function(self, v) end })
  if sj then sj.off(PropsCls._ctor) end

  local dummy_inst = { guid = 1 }

  local function p1_class_call(n)
    local acc = 0
    for i = 1, n do
      local o = SimpleCls(dummy_inst, i, i + 1)
      sink = o
      acc = acc + o.c
    end
    return acc
  end
  if sj then sj.off(p1_class_call) end
  for _ = 1, 30 do p1_class_call(5) end

  local function p1_varg_direct(a, ...)
    local x, y = ...
    return a + (x or 0) + (y or 0)
  end
  if sj then sj.off(p1_varg_direct) end
  local function p1_varg_loop(n)
    local acc = 0
    for i = 1, n do
      acc = acc + p1_varg_direct(i, 3, 7)
    end
    return acc
  end
  if sj then sj.off(p1_varg_loop) end
  for _ = 1, 30 do p1_varg_loop(5) end

  local function p1_rawset_fnew(n)
    local acc = 0
    local t = {}
    for i = 1, n do
      rawset(t, "k1", i)
      rawset(t, "k2", i + 1)
      local fn = function(z) return z + i end
      sink = fn
      acc = acc + t.k1
    end
    return acc
  end
  if sj then sj.off(p1_rawset_fnew) end
  for _ = 1, 30 do p1_rawset_fnew(5) end

  -- Also Tier-2 -> Tier-1.5 vararg bridge (sj_jit_ccall)
  local function p1_t2_to_t1_varg(n)
    local acc = 0
    for i = 1, n do
      acc = acc + p1_varg_direct(i, 1, 2)
    end
    return acc
  end

  run_case("P1_t15_class_call_40k", function() return p1_class_call(40000) end, 1, true)
  run_case("P1_t15_varg_direct_200k", function() return p1_varg_loop(200000) end, 1, true)
  run_case("P1_t15_rawset_fnew_100k", function() return p1_rawset_fnew(100000) end, 1, true)
  run_case("P1_t2_to_t1_varg_200k", function() return p1_t2_to_t1_varg(200000) end, 2, true)
end

-- =========================================================================
-- P2: Tier-1.5 caller -> small non-looping BC_JFUNCF callees
-- =========================================================================
do
  local Components = { health = { id = 1 }, combat = { id = 2 }, locomotor = { id = 3 }, burnable = { id = 4 } }
  local Tags = { monster = true, hostile = true }
  local sim_time = 123.5

  local function LoadComponent(name) return Components[name] end
  local function HasTag(t, tag) return t[tag] == true end
  local function AddTag(t, tag) t[tag] = true end
  local function RemoveTag(t, tag) t[tag] = nil end
  local function GetTime() return sim_time end
  local function IsValid(e) return e ~= nil and e.valid == true end

  -- Warm up all 6 small helpers into Tier-2 BC_JFUNCF!
  local ent = { valid = true, tags = Tags }
  local names = { "health", "combat", "locomotor", "burnable" }
  local function warm_helpers()
    local s = 0
    for i = 1, 500 do
      local nm = names[(i % 4) + 1]
      local c = LoadComponent(nm)
      if IsValid(ent) and HasTag(ent.tags, "monster") then
        AddTag(ent.tags, "tmp")
        RemoveTag(ent.tags, "tmp")
        s = s + c.id + GetTime()
      end
    end
    return s
  end
  warm_helpers(); warm_helpers()

  -- Tier-1.5 caller (like AddComponent / GoToState) calling small BC_JFUNCF callees
  local function p2_t15_caller(n)
    local s, idx = 0, 1
    for i = 1, n do
      local nm = names[idx]; idx = idx + 1; if idx > 4 then idx = 1 end
      local c = LoadComponent(nm)
      if IsValid(ent) and HasTag(ent.tags, "monster") then
        AddTag(ent.tags, "tmp")
        RemoveTag(ent.tags, "tmp")
        s = s + c.id + GetTime()
      end
    end
    return s
  end
  if sj then sj.off(p2_t15_caller) end
  for _ = 1, 30 do p2_t15_caller(5) end

  run_case("P2_t15_to_jfuncf_100k", function() return p2_t15_caller(100000) end, 1, true)
end

-- =========================================================================
-- P3: Recursive BehaviourNode:Stop (18 heterogeneous subclasses, pcall+Lua)
-- =========================================================================
do
  local function SubClass(base)
    local c = {}
    c.__index = c
    if base then setmetatable(c, base) end
    return c
  end

  local BehaviourNode = SubClass(nil)
  function BehaviourNode:Stop()
    if self.OnStop then self:OnStop() end
    if self.children then
      for idx, child in ipairs(self.children) do
        child:Stop()
      end
    end
  end
  function BehaviourNode:SaveStatus()
    self.saved = self.status
    if self.children then
      for idx, child in ipairs(self.children) do
        child:SaveStatus()
      end
    end
  end

  -- 18 heterogeneous subclasses with different field layouts (hmask 1..15)
  local subs = {}
  for s = 1, 18 do
    subs[s] = SubClass(BehaviourNode)
    if s == 7 or s == 14 then
      subs[s].OnStop = function(self) self.stopped = (self.stopped or 0) + 1 end
    end
  end

  local function mk_node(sub_idx, children)
    local n = { name = "n" .. sub_idx, status = "READY", children = children }
    for f = 1, (sub_idx % 8) do n["f_" .. sub_idx .. "_" .. f] = f end
    return setmetatable(n, subs[sub_idx])
  end

  -- Build 100 entities, each with a 65-node heterogeneous 4-level tree
  local trees = {}
  for e = 1, 100 do
    local l1 = {}
    for a = 1, 4 do
      local l2 = {}
      for b = 1, 4 do
        local l3 = {}
        for c = 1, 3 do
          local sidx = ((e + a * 3 + b * 5 + c) % 18) + 1
          l3[c] = mk_node(sidx, nil)
        end
        l2[b] = mk_node(((a + b) % 6) + 1, l3)
      end
      l1[a] = mk_node((a % 4) + 1, l2)
    end
    trees[e] = mk_node(1, l1)
  end

  -- First invoke via pcall (mimics C->Lua Brain:Stop() entry where root return hits !frame_islua!)
  for i = 1, 100 do
    pcall(BehaviourNode.Stop, trees[i])
    pcall(BehaviourNode.SaveStatus, trees[i])
  end

  local function p3_stop_pcall(iters)
    local cnt = 0
    for it = 1, iters do
      for i = 1, 100 do
        pcall(BehaviourNode.Stop, trees[i])
        cnt = cnt + 1
      end
    end
    return cnt
  end
  local function p3_stop_lua(iters)
    local cnt = 0
    for it = 1, iters do
      for i = 1, 100 do
        trees[i]:Stop()
        trees[i]:SaveStatus()
        cnt = cnt + 1
      end
    end
    return cnt
  end

  run_case("P3_behav_stop_pcall_10x", function() return p3_stop_pcall(10) end, 2, true)
  run_case("P3_behav_stop_lua_10x", function() return p3_stop_lua(10) end, 2, true)
end

-- =========================================================================
-- P5: Colocated hbits=6 (40 fields, 1600B) & presized hbits=7..9 (100..400)
-- =========================================================================
do
  local function make_h6(i)
    local t = {}
    t.f01=i; t.f02=i; t.f03=i; t.f04=i; t.f05=i; t.f06=i; t.f07=i; t.f08=i
    t.f09=i; t.f10=i; t.f11=i; t.f12=i; t.f13=i; t.f14=i; t.f15=i; t.f16=i
    t.f17=i; t.f18=i; t.f19=i; t.f20=i; t.f21=i; t.f22=i; t.f23=i; t.f24=i
    t.f25=i; t.f26=i; t.f27=i; t.f28=i; t.f29=i; t.f30=i; t.f31=i; t.f32=i
    t.f33=i; t.f34=i; t.f35=i; t.f36=i; t.f37=i; t.f38=i; t.f39=i; t.f40=i
    return t
  end
  local function p5_h6(n)
    local acc = 0
    for i = 1, n do
      local t = make_h6(i)
      sink = t
      acc = acc + t.f40
    end
    return acc
  end

  local ent_keys = {}
  for i = 1, 400 do ent_keys[i] = { id = i } end
  local function p5_large_h8(n, m)
    local acc = 0
    for i = 1, n do
      local ev = {}
      for j = 1, m do
        ev[ent_keys[j]] = true
      end
      sink = ev
      acc = acc + (ev[ent_keys[m]] and 1 or 0)
    end
    return acc
  end

  run_case("P5_colo_h6_40f_15k_GC", function() return p5_h6(15000) end, 2, false)
  run_case("P5_large_h8_200k_1k", function() return p5_large_h8(1000, 200) end, 2, false)
  run_case("P5_large_h9_380k_500", function() return p5_large_h8(500, 380) end, 2, false)
end
