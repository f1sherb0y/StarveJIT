-- StarveJIT CVM Tier-0 Per-PC Inline Cache, TGETS/SELF Chaining & Dispatch Conformance Test.
-- Pure Lua 5.1 compatible (must pass identically under lua5.1, starvejit -joff, MJIT, Tier-2 JIT,
-- verify-vm, ASan/UBSan, and Wine Win64).

-- 1. Monomorphic -> Polymorphic -> Megamorphic TGETS/TSETS (shaped inline 0..7, shaped ext 8..24, hash >64)
do
  local function make_wide_shaped(seed)
    local t = {}
    -- 20 string keys -> exercises both inline_keys[0..7] and extended keys[8..19]
    t.k01 = seed + 1;  t.k02 = seed + 2;  t.k03 = seed + 3;  t.k04 = seed + 4
    t.k05 = seed + 5;  t.k06 = seed + 6;  t.k07 = seed + 7;  t.k08 = seed + 8
    t.k09 = seed + 9;  t.k10 = seed + 10; t.k11 = seed + 11; t.k12 = seed + 12
    t.k13 = seed + 13; t.k14 = seed + 14; t.k15 = seed + 15; t.k16 = seed + 16
    t.k17 = seed + 17; t.k18 = seed + 18; t.k19 = seed + 19; t.k20 = seed + 20
    return t
  end

  local function make_big_hash(seed)
    local t = {}
    for i = 1, 80 do
      t["dyn_" .. i] = seed + i
    end
    t.k01 = seed + 1
    t.k08 = seed + 8
    t.k15 = seed + 15
    t.k20 = seed + 20
    return t
  end

  local function step_obj(o, delta)
    o.k01 = o.k01 + delta
    o.k15 = o.k15 + o.k08 - delta
    o.k20 = o.k20 + 1
    return o.k01 + o.k08 + o.k15 + o.k20
  end

  local s1 = make_wide_shaped(10)
  local s2 = make_wide_shaped(100)
  -- Heterogeneous shape (different key insertion order -> different slot indices!)
  local s3 = { z_pre1 = 1, z_pre2 = 2, k20 = 320, k15 = 315, k08 = 308, k01 = 301 }
  local h1 = make_big_hash(1000)

  -- Monomorphic shaped warmup
  local acc = 0
  for i = 1, 200 do
    acc = acc + step_obj(s1, 1)
  end
  assert(s1.k01 == 211 and s1.k20 == 230, "mono shaped mismatch")

  -- Transition same PCs to polymorphic shapes + big hash table
  local pool = { s1, s2, s3, h1 }
  for iter = 1, 200 do
    for idx = 1, 4 do
      acc = acc + step_obj(pool[idx], 2)
    end
  end
  assert(s1.k01 == 611 and s2.k01 == 501 and s3.k01 == 701 and h1.k01 == 1401,
         "poly shaped/hash TGETS/TSETS mismatch")
  assert(s3.k15 == 315 + 200 * (308 - 2), "heterogeneous slot mismatch")
  assert(h1.k20 == 1020 + 200, "big hash TSETS mismatch")
end

-- 2. Shape transitions, unshaping (>56 keys & integer key), and nil tombstones mid-loop
do
  local function read_xy(t)
    return (t.x or -1) * 100 + (t.y or -10)
  end
  local function write_x(t, v)
    t.x = v
  end

  local t = { x = 3, y = 7 }
  for i = 1, 100 do
    assert(read_xy(t) == 307)
    write_x(t, 3)
  end

  -- Shape transitions by adding new string fields up to >60 keys (forces unshape to hash)
  for k = 1, 64 do
    t["extra_" .. k] = k
    write_x(t, k)
    assert(read_xy(t) == k * 100 + 7, "shape transition/unshape failed at k=" .. k)
  end

  -- Tombstone (t.x = nil): IC must NOT return stale value or skip __index/__newindex!
  write_x(t, nil)
  assert(read_xy(t) == -93, "tombstone nil read failed")

  local newidx_log = 0
  setmetatable(t, {
    __index = function(_, key)
      if key == "x" then return 42 end
    end,
    __newindex = function(tbl, key, val)
      newidx_log = newidx_log + 1
      rawset(tbl, key, val * 10)
    end,
  })
  assert(read_xy(t) == 4207, "tombstone __index fallback failed")
  write_x(t, 5) -- prev slot is nil tombstone -> MUST invoke __newindex!
  assert(newidx_log == 1 and t.x == 50, "tombstone __newindex trap failed")
  write_x(t, 6) -- now non-nil own key -> direct write, no __newindex!
  assert(newidx_log == 1 and read_xy(t) == 607, "resurrected own key write failed")
end

-- 3. OOP SELFIDX (IC_MT), bloom-saturated hash instances, instance shadowing & metatable mutation
do
  local Base = {}
  Base.__index = Base
  function Base:calc(a) return self.v + a end
  for i = 1, 36 do Base["pad_m_" .. i] = function() return i end end

  local Alt = {}
  Alt.__index = Alt
  function Alt:calc(a) return self.v * 10 + a end

  local shaped_inst = setmetatable({ v = 5 }, Base)
  local hash_inst = { v = 9 }
  -- Saturate all 32 bits of sj_str_bloom on hash_inst
  for i = 1, 72 do hash_inst["field_" .. i] = i end
  setmetatable(hash_inst, Base)

  local function call_calc(inst, x)
    return inst:calc(x)
  end

  for i = 1, 150 do
    assert(call_calc(shaped_inst, 3) == 8)
    assert(call_calc(hash_inst, 3) == 12)
  end

  -- Per-instance method override MUST shadow IC_MT immediately
  shaped_inst.calc = function(self, a) return self.v + a + 1000 end
  hash_inst.calc = function(self, a) return self.v + a + 2000 end
  for i = 1, 50 do
    assert(call_calc(shaped_inst, 3) == 1008, "shaped override shadow failed")
    assert(call_calc(hash_inst, 3) == 2012, "hash override shadow failed")
  end

  -- Deleting per-instance override MUST fall back to Base.calc again
  shaped_inst.calc = nil
  hash_inst.calc = nil
  for i = 1, 50 do
    assert(call_calc(shaped_inst, 3) == 8, "shaped override delete failed")
    assert(call_calc(hash_inst, 3) == 12, "hash override delete failed")
  end

  -- Mutating Base.calc in-place on the SELFIDX metatable
  Base.calc = function(self, a) return self.v - a end
  assert(call_calc(shaped_inst, 3) == 2 and call_calc(hash_inst, 3) == 6,
         "in-place metatable method update failed")

  -- Swapping instance metatable via setmetatable
  setmetatable(shaped_inst, Alt)
  assert(call_calc(shaped_inst, 3) == 53, "setmetatable swap failed")

  -- Mutating Alt.__index from self-table (SELFIDX) to a function!
  Alt.__index = function(tbl, key)
    if key == "calc" then
      return function(self, a) return self.v * 100 + a end
    end
  end
  assert(call_calc(shaped_inst, 3) == 503, "SELFIDX -> function __index mutation failed")
end

-- 4. 2-hop metatable invalidation (`sj_mt2_index_epoch`) via BC_TSETS on mt2
do
  local mt2 = {}
  local mt1 = setmetatable({}, mt2)
  mt1.__index = mt1
  function mt1:present() return 11 end

  local obj = setmetatable({ a = 1 }, mt1)
  local function probe_missing(o)
    return o.not_there
  end

  -- Arm SJ_TAB_NOMETA_INDEX / SJ_TAB_IS_MT2 on absent lookup
  for i = 1, 100 do
    assert(obj:present() == 11)
    assert(probe_missing(obj) == nil)
  end

  -- Mutate mt2.__index via BC_TSETS -> must set g->sj_mt2_index_epoch = 1 and resolve!
  mt2.__index = function(_, k)
    return "mt2:" .. k
  end
  for i = 1, 50 do
    assert(probe_missing(obj) == "mt2:not_there", "mt2 __index mutation ignored")
  end
end

-- 5. Chained `TGETS -> TGETS -> MOV + TGETS` (`inst.components.health:DoDelta`) + mid-chain errors
do
  local Health = {}
  Health.__index = Health
  function Health:DoDelta(d)
    self.cur = self.cur + d
    return self.cur
  end

  local function make_ent(hp)
    return { components = { health = setmetatable({ cur = hp }, Health) } }
  end

  local function tick_ent(inst, d)
    return inst.components.health:DoDelta(d)
  end

  local e = make_ent(100)
  for i = 1, 200 do
    assert(tick_ent(e, -1) == 100 - i)
  end

  -- Mid-chain nil / non-table error must report clean pcall failure without corrupting state
  local broken1 = { components = nil }
  local broken2 = { components = { health = 12345 } }
  local ok1, err1 = pcall(tick_ent, broken1, 1)
  local ok2, err2 = pcall(tick_ent, broken2, 1)
  assert(not ok1 and type(err1) == "string", "mid-chain nil must fail cleanly")
  assert(not ok2 and type(err2) == "string", "mid-chain number receiver must fail cleanly")
  -- Chain must recover and continue hitting cleanly afterward
  assert(tick_ent(e, 50) == -50)

  -- Register-aliasing MOV + TGETS check: `local c = inst.components; local alias = c; return c.health.cur`
  local function reg_alias_chain(inst)
    local c = inst.components
    local copy = c
    local h = c.health
    return copy == c and h.cur
  end
  for i = 1, 100 do
    assert(reg_alias_chain(e) == -50)
  end
end

-- 6. BC_GGET / BC_GSET + GGET->TGETS chaining + setfenv environment swap
do
  local env1 = {
    box = { scale = 3 },
    counter = 10,
  }
  local env2 = setmetatable({
    box = { scale = 7 },
  }, {
    __index = function(_, k)
      if k == "counter" then return 1000 end
    end,
    __newindex = function(t, k, v)
      rawset(t, "logged_" .. k, v)
    end,
  })

  local function gop(x)
    counter = counter + x * box.scale
    return counter
  end

  setfenv(gop, env1)
  for i = 1, 120 do
    gop(1)
  end
  assert(env1.counter == 10 + 120 * 3, "env1 GGET/GSET mismatch")

  -- Swap environment on the same GCproto (same PCs!) to env2 with smaller hmask + metamethods
  setfenv(gop, env2)
  assert(gop(2) == 1000 or env2.logged_counter == 1014, "env2 swap __newindex failed")
  assert(env2.logged_counter == 1014 and rawget(env2, "counter") == nil)
end

-- 7. `debug.sethook` line & count hooks MUST NOT be bypassed by TGETS/MOV chaining!
do
  local Box = {}
  Box.__index = Box
  function Box:get() return self.v end

  local root = { inner = { item = setmetatable({ v = 99 }, Box) } }
  local function chained_lines(r)
    local a = r.inner
    local b = a.item
    return b:get()
  end

  -- Warm up ICs & chaining first
  for i = 1, 100 do
    assert(chained_lines(root) == 99)
  end

  local line_events = 0
  debug.sethook(function()
    line_events = line_events + 1
  end, "l")
  local res = chained_lines(root)
  debug.sethook()
  assert(res == 99)
  -- chained_lines has 3 statements + Box:get has 1 statement = at least 4 line events!
  assert(line_events >= 4, "TGETS chaining bypassed line hook: got " .. tostring(line_events))

  local count_events = 0
  debug.sethook(function()
    count_events = count_events + 1
  end, "", 1)
  res = chained_lines(root)
  debug.sethook()
  assert(res == 99 and count_events >= 6,
         "TGETS chaining bypassed count=1 hook: got " .. tostring(count_events))

  -- After clearing hooks, normal chained execution still works
  for i = 1, 100 do
    assert(chained_lines(root) == 99)
  end
end

-- 8. Zero-BCIns-mutation proof: `string.dump` before vs after IC warmup must be byte-identical
do
  local function sample_proto(obj, v)
    obj.a = (obj.b.c or 0) + v
    return obj.b:ping(obj.a)
  end

  local dump_before = string.dump(sample_proto)
  local Ping = {}
  Ping.__index = Ping
  function Ping:ping(x) return x + self.c end

  local target = { a = 0, b = setmetatable({ c = 5 }, Ping) }
  for i = 1, 300 do
    assert(sample_proto(target, i) == i + 10)
  end

  local dump_after = string.dump(sample_proto)
  assert(dump_before == dump_after, "BCIns mutated in memory: string.dump diverged!")

  local reloaded = assert(loadstring(dump_after))
  for i = 1, 100 do
    assert(reloaded(target, i) == i + 10)
  end
end

-- 9. Coroutines interleaving at shared hot IC sites + Lua 5.1 metamethod-yield boundary check
do
  local function co_worker(tbl, do_yield)
    local sum = 0
    for i = 1, 60 do
      sum = sum + tbl.a.b + tbl.a.c
      tbl.a.b = tbl.a.b + 1
      if do_yield and (i % 15 == 0) then
        local bonus = coroutine.yield(sum)
        sum = sum + bonus
      end
    end
    return sum
  end

  local t1 = { a = { b = 2, c = 3 } }
  -- Different shape + hash layout sharing the exact same co_worker PCs across coroutine switches!
  local t2_a = {}
  for k = 1, 40 do t2_a["h" .. k] = k end
  t2_a.b = 10
  t2_a.c = 20
  local t2 = { pad = 1, a = t2_a }

  local co1 = coroutine.create(co_worker)
  local co2 = coroutine.create(co_worker)

  local ok1, v1 = coroutine.resume(co1, t1, false)
  assert(ok1 and v1 == 60 * 3 + (60 * 63) / 2, "co1 fast IC failed: " .. tostring(v1))

  local ok2, yv = coroutine.resume(co2, t2, true)
  assert(ok2 and type(yv) == "number", "co2 first yield mismatch")
  while coroutine.status(co2) == "suspended" do
    -- Interleave monomorphic shaped runs on main thread while co2 is suspended!
    t1.a.b = 2
    assert(co_worker(t1, false) == v1)
    ok2, yv = coroutine.resume(co2, 5)
    assert(ok2)
  end
  -- 60 iters: b=10..69 (sum = 60*(10+69)/2 = 2370), c=20*60=1200, 4 yields * 5 = 20 -> 3590
  assert(yv == 3590, "co2 resumed total mismatch: " .. tostring(yv))

  -- Lua 5.1 parity: yielding inside __index metamethod must fail cleanly via pcall/resume
  local bad_mm = { a = setmetatable({}, { __index = function() return coroutine.yield(1) end }) }
  local co_bad = coroutine.create(co_worker)
  local ok_bad = coroutine.resume(co_bad, bad_mm, false)
  assert(not ok_bad, "Lua 5.1 must reject yield across __index metamethod boundary")
end

-- 10. GC table resize / rehash + incremental mark black-table write barrier on IC hits
do
  local holder = { slot = "init" }
  local big = {}
  for i = 1, 24 do big["k" .. i] = i end
  big.slot = "init"

  local function store_slot(t, v)
    t.slot = v
    return t.slot
  end

  -- Warm up both shaped (holder) and hash (big) IC_TSETS / IC_TGETS
  for i = 1, 100 do
    store_slot(holder, "warm")
    store_slot(big, "warm")
  end

  collectgarbage("collect")
  for i = 1, 400 do
    -- Advance incremental GC so `holder` and `big` become black while `fresh` is white!
    collectgarbage("step", 2)
    local fresh = { tag = "val_" .. i }
    assert(store_slot(holder, fresh).tag == "val_" .. i)
    assert(store_slot(big, fresh).tag == "val_" .. i)
    -- Simultaneously grow `big` so `big->hmask` & `big->node` rehash underneath cached IC!
    big["grow_" .. i] = i
  end
  collectgarbage("collect")
  assert(type(holder.slot) == "table" and holder.slot.tag == "val_400")
  assert(type(big.slot) == "table" and big.slot.tag == "val_400")
  assert(big.grow_400 == 400)
end

print("CVM_QUICKENING_OK")
