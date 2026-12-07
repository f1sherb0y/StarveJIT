-- Round 27A VM/JIT Breakthrough Microbenchmark
-- Measures P1 (fused hset_str / hset_gc + guardless nil), P2 (SJ_STR_IN_MT),
-- P4 (IR_NE disjoint-table LICM class.lua:185), P6 (tnew_empty + grandchild P3a).

local clock = os.clock
local function bench(name, fn)
  fn() -- warmup
  local t0 = clock()
  local res = fn()
  local dt = (clock() - t0) * 1000.0
  print(string.format("%-32s %7.3f ms  chk=%s", name, dt, tostring(res)))
end

-- P1a: Fused dynamic string t[k]=v + guardless t[k]=nil (entityscript/stategraph/class pattern)
bench("P1_hset_str_flip_500k", function()
  local keys = {}
  for i = 1, 32 do keys[i] = "k_dyn_" .. i end
  local t = {}
  local s = 0
  for r = 1, 15000 do
    for i = 1, 32 do
      local k = keys[i]
      t[k] = i + r
    end
    for i = 1, 32, 2 do t[keys[i]] = nil end
    s = s + t[keys[2]]
  end
  return s
end)

-- P1b: Fused dynamic GC-object key t[obj]=v + guardless t[obj]=nil (brain/sg/AddListener pattern)
bench("P1_hset_gc_flip_500k", function()
  local objs = {}
  for i = 1, 32 do objs[i] = { id = i } end
  local t = {}
  local s = 0
  for r = 1, 15000 do
    for i = 1, 32 do t[objs[i]] = i + r end
    for i = 1, 32, 2 do t[objs[i]] = nil end
    s = s + t[objs[2]]
  end
  return s
end)

-- P2: Absent field lookup across 20-method polymorphic classes (bloom collision stress -> SJ_STR_IN_MT!)
bench("P2_mt_absent_2M", function()
  local Classes = {}
  for c = 1, 8 do
    local C = {}; C.__index = C
    for m = 1, 28 do C["method_" .. m] = function() return m end end
    setmetatable(C, {})
    Classes[c] = C
  end
  local insts = {}
  for i = 1, 64 do insts[i] = setmetatable({ x = i }, Classes[(i % 8) + 1]) end
  local hits = 0
  for _ = 1, 32000 do
    for i = 1, 64 do
      local o = insts[i]
      if o.never_a_method_a then hits = hits + 1 end
      if o.never_a_method_b then hits = hits + 1 end
    end
  end
  return hits
end)

-- P4: class.lua:185 obj._[k] = { nil, v } loop (IR_NE disjoint-table LICM + P1 fused hset_str!)
bench("P4_class_props_loop_20k", function()
  local props = {}
  for i = 1, 12 do props["prop_" .. i] = function() return i end end
  local function make_obj()
    local obj = {}
    obj._ = {}
    for k, v in pairs(props) do
      obj._[k] = { nil, v }
    end
    return obj
  end
  local s = 0
  for i = 1, 20000 do
    local o = make_obj()
    s = s + (o._.prop_1 ~= nil and 1 or 0)
  end
  return s
end)

-- P6: IR_TNEW(0,0) empty table alloc burst (vm_tnew_empty_fast)
bench("P6_tnew_empty_500k", function()
  local n = 0
  for i = 1, 500000 do
    local t = {}
    if t then n = n + 1 end
  end
  return n
end)
