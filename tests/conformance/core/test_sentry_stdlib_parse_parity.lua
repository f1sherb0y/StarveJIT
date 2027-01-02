-- Regression tests for Track 1 (Carbon-VM-Stdlib-Parser):
-- 1. STARVEJIT-WM: table.sort auxsort() PUC-Rio Lua 5.1.4 bounds parity (i > u / j < l)
--    for Craft Pot (workshop-727774324/scripts/widgets/foodcrafting.lua:188-191)
--    non-strict "wetgoop" comparator, plus true invalid-comparator error parity.
-- 2. STARVEJIT-1KW: lj_parse.c nested parse_body -> parse_params -> proto_begin
--    (brightmare_gestaltguardbrain.lua AST) under chunked load(reader), aggressive GC,
--    re-entrant __gc finalizer loadstring/load, vararg implicit arg, and fs->kpinned
--    error-unwind memory cleanup across direct lj_lex_error paths.
-- 3. Function and thread environments at a shape-trained allocation site.
-- 4. Non-finite float (1/0, -1/0, 0/0) formatting parity across CVM / MJIT / Trace JIT.

local loadstring_fn = loadstring or load

-- ============================================================================
-- 1. STARVEJIT-WM: table.sort auxsort() Lua 5.1.4 bounds parity (i > u / j < l)
-- ============================================================================
do
  local function make_food(name, cc, rtc, pred, unf, prio)
    return {
      recipe = {
        name = name,
        correctCooker = cc,
        readytocook = rtc or false,
        predict = pred or 0,
        unfulfilled = unf or 1,
        priority = prio or 1,
      }
    }
  end

  -- Exact Craft Pot (workshop-727774324) SortFoods comparator
  local function craftpot_cmp(a, b)
    if a.recipe.correctCooker ~= b.recipe.correctCooker then return a.recipe.correctCooker end
    if a.recipe.readytocook ~= b.recipe.readytocook then return a.recipe.readytocook end
    if b.recipe.name == "wetgoop" then return true elseif a.recipe.name == "wetgoop" then return false end
    if a.recipe.predict ~= b.recipe.predict then return a.recipe.predict > b.recipe.predict end
    if a.recipe.unfulfilled ~= b.recipe.unfulfilled then return a.recipe.unfulfilled < b.recipe.unfulfilled end
    if a.recipe.priority ~= b.recipe.priority then return a.recipe.priority > b.recipe.priority end
    return a.recipe.name > b.recipe.name
  end

  -- (a) Deterministic permutation hitting j == l in inner --j scan (threw LJ_ERR_TABSORT when j <= l)
  local foods_j_eq_l = {
    make_food("meatballs", true),
    make_food("crepes3", false),
    make_food("crepes2", false),
    make_food("bunnystew", true),
    make_food("crepes1", false),
    make_food("wetgoop", true),
    make_food("wetgoop", true),
    make_food("crepes4", false),
  }
  table.sort(foods_j_eq_l, craftpot_cmp)
  local function names(foods)
    local result = {}
    for i, food in ipairs(foods) do result[i] = food.recipe.name end
    return table.concat(result, ",")
  end
  assert(names(foods_j_eq_l) ==
         "meatballs,bunnystew,wetgoop,wetgoop,crepes4,crepes3,crepes2,crepes1")

  -- (b) Deterministic permutation hitting i == u in inner ++i scan (threw LJ_ERR_TABSORT when i >= u)
  local foods_i_eq_u = {
    make_food("crepes3", false),
    make_food("wetgoop", true),
    make_food("crepes1", false),
    make_food("crepes4", false),
    make_food("bunnystew", true),
    make_food("crepes2", false),
    make_food("wetgoop", true),
    make_food("meatballs", true),
  }
  table.sort(foods_i_eq_u, craftpot_cmp)
  assert(names(foods_i_eq_u) ==
         "meatballs,bunnystew,wetgoop,crepes4,wetgoop,crepes3,crepes2,crepes1")

  -- (c) Repeat across deterministic PRNG shuffles to warm up MJIT/Trace JIT in comparator
  local seed_state = 1234567
  local function next_rand(n)
    seed_state = (seed_state * 1103515245 + 12345) % 2147483648
    return (seed_state % n) + 1
  end
  for iter = 1, 80 do
    local list = {
      make_food("meatballs", true, false, 1, 0, 5),
      make_food("bunnystew", true, true, 1, 0, 10),
      make_food("dragonpie", true, false, 0, 2, 15),
      make_food("wetgoop", true, false, 0, 0, -2),
      make_food("wetgoop", true, false, 0, 0, -2),
      make_food("crepes1", false, false, 0, 1, 20),
      make_food("crepes2", false, false, 0, 2, 20),
      make_food("crepes3", false, true, 0, 0, 20),
      make_food("crepes4", false, false, 0, 3, 20),
    }
    for k = #list, 2, -1 do
      local r = next_rand(k)
      list[k], list[r] = list[r], list[k]
    end
    table.sort(list, craftpot_cmp)
    assert(#list == 9)
  end

  -- (d) Strictly invalid comparators that cross i > u or j < l MUST still throw
  --     "invalid order function for sorting" identically to PUC-Rio Lua 5.1.4.
  local function check_invalid(first_true, expected_calls, expected_order)
    local calls = 0
    local list = { 10, 20, 30, 40, 50 }
    local ok, err = pcall(table.sort, list, function(a, b)
      calls = calls + 1
      if calls == expected_calls then
        -- Lua calls the comparator once *past* the endpoint before erroring.
        if first_true == 1 then assert(a == nil and b == 50)
        else assert(a == 30 and b == nil) end
      end
      return calls >= first_true
    end)
    assert(not ok and err == "invalid order function for sorting", tostring(err))
    assert(calls == expected_calls and table.concat(list, ",") == expected_order)
  end
  check_invalid(1, 7, "30,20,40,50,10")  -- ++i past u
  check_invalid(5, 8, "10,20,40,30,50")  -- --j past l

  -- (e) A false result at i == u + 1 does not raise. Lua 5.1 swaps the pivot
  --     into slot 6, then finishes the remaining partition (including the hole).
  local step_calls = 0
  local t_safe = { 4, 3, 2, 1, 5 }
  table.sort(t_safe, function(a, b)
    step_calls = step_calls + 1
    if step_calls <= 6 then
      return a ~= nil and b ~= nil
    end
    if a == nil or b == nil then return false end
    return a < b
  end)
  assert(step_calls == 16 and t_safe[1] == 1 and t_safe[2] == nil)
  assert(table.concat(t_safe, ",", 3, 6) == "2,3,4,5")
end

-- ============================================================================
-- 2. STARVEJIT-1KW: lj_parse.c nested parse_body / proto_begin + GC re-entrancy
-- ============================================================================
do
  -- Exact AST shape of scripts/brains/brightmare_gestaltguardbrain.lua:52-77
  local gestalt_brain_src = [[
    local Brain = {}
    local function Class(base, ctor)
      local c = { _ctor = ctor }
      c.__index = c
      return setmetatable(c, { __call = function(_, inst)
        local o = setmetatable({}, c)
        ctor(o, inst)
        return o
      end })
    end
    local function PriorityNode(children, period) return { kind = "prio", children = children, period = period } end
    local function SequenceNode(children) return { kind = "seq", children = children } end
    local function WhileNode(cond, name, node) return { kind = "while", cond = cond, name = name, node = node } end
    local function ActionNode(fn) return { kind = "act", fn = fn } end
    local function StandStill(inst) return { kind = "stand", inst = inst } end
    local function RunAway(...) return { kind = "run", ... } end
    local function ChaseAndAttack(...) return { kind = "chase", ... } end
    local function FaceEntity(...) return { kind = "face", ... } end
    local function Wander(...) return { kind = "wander", ... } end
    local function BT(inst, root) return { inst = inst, root = root } end

    local ATTACK_CHASE_TIME = 5
    local WANDER_TIMES = { minwalktime = 2, randwalktime = 2, minwaittime = 3, randwaittime = 3 }
    local AVOID_STALKER_DIST = 10
    local AVOID_STALKER_STOP = 12
    local STALKER_TAGS = { tags = { "stalker" } }
    local BrainCommon = { PossessChassisNode = function(self, rate) return { kind = "possess", rate = rate } end }

    local GestaltGuardBrain = Class(Brain, function(self, inst)
      self.inst = inst
    end)

    local function IsPlayerTooClose(inst) return inst.too_close end
    local function Relocate(inst) inst.relocated = true end
    local function GetFacingTarget(inst) return inst.target end
    local function KeepFacingTarget(inst, target) return inst.target == target end
    local function onrunaway(target, inst) return true end

    local UPDATE_RATE = 0.1
    function GestaltGuardBrain:OnStart()
      local root = PriorityNode({
        WhileNode(function() return not self.inst.sg:HasStateTag("jumping") end, "",
          PriorityNode({
            RunAway(self.inst, STALKER_TAGS, AVOID_STALKER_DIST, AVOID_STALKER_STOP, onrunaway),
            WhileNode(function() return self.inst.behaviour_level == 3 end, "Aggressive",
              ChaseAndAttack(self.inst, ATTACK_CHASE_TIME, nil, nil, nil, true)
            ),
            WhileNode(function() return IsPlayerTooClose(self.inst) end, "Relocate",
              SequenceNode{
                ActionNode(function() Relocate(self.inst) end),
                StandStill(self.inst),
              }
            ),
            BrainCommon.PossessChassisNode(self, UPDATE_RATE),
            FaceEntity(self.inst, GetFacingTarget, KeepFacingTarget),
            Wander(self.inst, nil, nil, WANDER_TIMES),
          }, UPDATE_RATE)),
      }, UPDATE_RATE)
      self.bt = BT(self.inst, root)
    end

    return GestaltGuardBrain
  ]]

  -- (a) Parse & execute via loadstring and via small-chunk streaming load(reader)
  --     including vararg implicit `arg` (SJ_PROTO_HASARG branch inside proto_begin).
  local vararg_nested_src = [[
    local M = {}
    function M:Build(...)
      local outer_n = arg.n
      local t = {
        (function(...)
          return arg.n + outer_n + (arg[1] or 0)
        end)(10, 20),
        (function() return self.tag end)(),
      }
      return t[1], t[2]
    end
    return M
  ]]

  local function make_chunked_reader(src, step, on_chunk)
    local pos = 1
    local len = #src
    return function()
      if on_chunk then on_chunk() end
      if pos > len then return nil end
      local s = src:sub(pos, pos + step - 1)
      pos = pos + step
      return s
    end
  end

  local BrainCls = assert(loadstring_fn(gestalt_brain_src, "@scripts/brains/brightmare_gestaltguardbrain.lua"))()
  local inst_mock = {
    behaviour_level = 3,
    too_close = true,
    sg = { HasStateTag = function(_, tag) return tag == "sleeping" end },
  }
  local b = BrainCls(inst_mock)
  b:OnStart()
  assert(b.bt.root.children[1].cond() == true)
  assert(b.bt.root.children[1].node.children[2].cond() == true)
  b.bt.root.children[1].node.children[3].node.children[1].fn()
  assert(inst_mock.relocated == true)

  local M = assert(load(make_chunked_reader(vararg_nested_src, 7), "@vararg_nested.lua"))()
  M.tag = "ok_tag"
  local r1, r2 = M:Build("a", "b", "c")
  assert(r1 == 15 and r2 == "ok_tag")

  -- (b) Aggressive GC + __gc finalizer re-entrantly invoking loadstring / load(reader)
  --     and coroutine loadstring while outer lj_parse is mid-stream in parse_body/proto_begin!
  local old_pause = collectgarbage("setpause", 100)
  local old_stepmul = collectgarbage("setstepmul", 5000)
  local gc_reentries = 0

  local function spawn_reentrant_gc_proxy()
    if not newproxy then return end
    local p = newproxy(true)
    getmetatable(p).__gc = function()
      gc_reentries = gc_reentries + 1
      local inner_fn = assert(loadstring_fn(
        "local o = {}; function o:run(...) local f = function() return arg.n end; return { f(), (function(x) return x + 1 end)(41) } end; return o",
        "@reentrant_gc_inner"
      ))
      local obj = inner_fn()
      local res = obj:run("x", "y")
      assert(res[1] == 2 and res[2] == 42)

      local co = coroutine.create(function()
        local cf = assert(load(make_chunked_reader("return function(a) return (function() return a * 3 end)() end", 5), "@co_parse"))
        return cf()(7)
      end)
      local ok_co, co_val = coroutine.resume(co)
      assert(ok_co and co_val == 21)
    end
  end

  for round = 1, 12 do
    local chunk_idx = 0
    local reader = make_chunked_reader(gestalt_brain_src, 13, function()
      chunk_idx = chunk_idx + 1
      if chunk_idx % 4 == 0 then
        spawn_reentrant_gc_proxy()
        local Sink = {}
        for k = 1, 24 do Sink[k] = ("pad_" .. round .. "_" .. chunk_idx .. "_" .. k) end
      end
    end)
    local cls = assert(load(reader, "@gestalt_guard_gc_" .. round))()
    local b2 = cls(inst_mock)
    b2:OnStart()
    assert(b2.bt.root.children[1].cond() == true)
  end
  collectgarbage("collect")
  if newproxy then
    assert(gc_reentries > 0, "expected __gc re-entrant parser invocations to fire")
  end
  if old_pause then collectgarbage("setpause", old_pause) end
  if old_stepmul then collectgarbage("setstepmul", old_stepmul) end

  -- (c) fs->kpinned cleanup on direct lj_lex_error unwind paths (>61,440 string constants
  --     spilling to kext, pinning one into low 16-bit kgc via global access, then hitting
  --     direct lj_lex_error syntax errors like break outside loop and mismatched 'end').
  if _G.starvejit then
    local parts = { "local function big()\nlocal s\n" }
    for i = 1, 61460 do
      parts[#parts + 1] = 's = "k_' .. i .. '"\n'
    end
    -- Reference global `k_61455` (already spilled to kext!) to allocate fs->kpinned:
    parts[#parts + 1] = "s = k_61455\n"
    local prefix = table.concat(parts)

    -- Direct lj_lex_error #1: break outside loop (gola_fixup -> LJ_ERR_XBREAK)
    local fn1, err1 = loadstring_fn(prefix .. "break\nend\n", "@kpinned_break_err")
    assert(fn1 == nil and tostring(err1):find("no loop to break", 1, true), tostring(err1))

    -- Direct lj_lex_error #2: multiline mismatched block (lex_match -> LJ_ERR_XMATCH)
    local fn2, err2 = loadstring_fn(prefix .. "if s then\n", "@kpinned_match_err")
    assert(fn2 == nil and tostring(err2):find("expected", 1, true), tostring(err2))

    -- Each open function has a pin buffer. Neither a lexer failure nor a
    -- throwing reader unwinds through the parser's syntax-error helpers.
    local nested = prefix .. prefix
    local fn3, err3 = loadstring_fn(nested .. 's = "unfinished', "@kpinned_lex")
    assert(fn3 == nil and err3:find("unfinished string", 1, true), tostring(err3))
    local first = true
    local fn4, err4 = load(function()
      if first then first = false return nested .. "s = " end
      error("reader stopped", 0)
    end, "@kpinned_reader")
    assert(fn4 == nil and err4:find("reader stopped", 1, true), tostring(err4))
    assert(assert(loadstring_fn("return 42"))() == 42)
  end
end

-- ============================================================================
-- 3. Exercise with STARVEJIT_SHAPE=1 STARVEJIT_TNEW_PRESIZE=1 and both MJIT modes.
-- ============================================================================
do
  local function make_env(i)
    local t = {}
    t.x, t.y, t.z = i, i + 1, i + 2
    return t
  end

  local function check_globals(f, env, i)
    assert(getfenv(f) == env)
    for _ = 1, 8 do
      local a, b, c = f()
      assert(a == i and b == i + 1 and c == i + 2, "lost environment globals")
    end
  end

  for _, setter in ipairs({ setfenv, debug.setfenv }) do
    local function read() return x, y, z end
    for i = 1, 100 do
      local env = make_env(i)
      assert(setter(read, env) == read)
      check_globals(read, env, i)
    end

    -- A loaded chunk inherits the thread's environment. Isolate level 0
    -- changes in a coroutine so that the harness retains its own globals.
    local co = coroutine.create(function()
      for i = 1, 12 do
        local env = make_env(i)
        if setter == setfenv then
          setter(0, env)
        else
          local thread = coroutine.running()
          assert(setter(thread, env) == thread)
        end
        assert(getfenv(0) == env)
        check_globals(assert(loadstring_fn("return x, y, z")), env, i)
      end
    end)
    local ok, err = coroutine.resume(co)
    assert(ok, err)
  end
end

-- ============================================================================
-- 4. Non-Finite Float Formatting Parity (1/0, -1/0, 0/0 across CVM/MJIT/JIT)
-- ============================================================================
do
  local pos_inf = 1 / 0
  local neg_inf = -1 / 0
  local nan_val = 0 / 0

  local function fmt_nonfinite(x)
    return tostring(x),
           "" .. x,
           string.format("%g", x),
           string.format("%G", x),
           string.format("%+f", x),
           string.format("% e", x),
           string.format("%E", x)
  end

  for i = 1, 120 do
    local s1, c1, g1, G1, pf1, se1, E1 = fmt_nonfinite(pos_inf)
    assert(s1 == "inf" and c1 == "inf" and g1 == "inf" and G1 == "INF")
    assert(pf1 == "+inf" and se1 == " inf" and E1 == "INF")

    local s2, c2, g2, G2, pf2, se2, E2 = fmt_nonfinite(neg_inf)
    assert(s2 == "-inf" and c2 == "-inf" and g2 == "-inf" and G2 == "-INF")
    assert(pf2 == "-inf" and se2 == "-inf" and E2 == "-INF")

    local s3, c3, g3, G3, _, _, E3 = fmt_nonfinite(nan_val)
    assert((s3 == "nan" or s3 == "-nan") and (c3 == "nan" or c3 == "-nan"))
    assert((g3 == "nan" or g3 == "-nan") and (G3 == "NAN" or G3 == "-NAN"))
    assert(E3 == "NAN" or E3 == "-NAN")
  end
end

print("SENTRY_STDLIB_PARSE_PARITY_OK")
