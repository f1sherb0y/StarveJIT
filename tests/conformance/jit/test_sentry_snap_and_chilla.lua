-- StarveJIT Regression Suite: Track 3 (Carbon-VM-TraceJIT-Snap)
-- Deterministic regression tests for:
--   1. STARVEJIT-19T & STARVEJIT-CZ: Stale TREF_FRAME/TREF_CONT & dead TRef
--      resurrection across frame pops (frame_iscont/lj_cont_cat, frame_isvarg,
--      frame_ispcall, IR_RETF, recff_next), high-slot snapshot_framelinks
--      uint8_t topslot overflow, and recff_stitch / BC_FR2 bounds near LJ_MAX_JSLOTS.
--   2. STARVEJIT-142 & STARVEJIT-143: Chilla-VM cx:s0101 sequential multi-mod
--      Lua-vs-C call-depth parity + tail-called vararg chunk debug.getinfo("n")
--      and debug.traceback parity (FRAME_VARG below collapsed tail-call frame).
--   3. STARVEJIT-1EZ & STARVEJIT-1JD: Multi-Reset() polymorphic pairs(data) +
--      BC_GGET (IRFL_FUNC_ENV / IRFL_TAB_HMASK) + shaped-table Periodic.onfinish
--      closure-field stress across IR_RETF and side-trace exits.
--   4. File userdata metatable lookup across replacement, protection and removal.
--
-- Pure Lua 5.1 syntax: compatible with lua5.1, StarveJIT JIT=ON (MJIT=1 & MJIT=0),
-- StarveJIT JIT=OFF, and luac5.1 .luac bytecode round-trip.

local sj = rawget(_G, "starvejit")

-- =========================================================================
-- Minimal Lua 5.1 \x1bLuaQ (64-bit size_t=8 & 32-bit size_t=4) Assembler
-- =========================================================================
local is_64bit_luac = (#string.dump(function() end) >= 12) and
                      (string.byte(string.dump(function() end), 9) == 8)

local function u32le(v)
  if v < 0 then v = v + 4294967296 end
  local b0 = v % 256
  local b1 = math.floor(v / 256) % 256
  local b2 = math.floor(v / 65536) % 256
  local b3 = math.floor(v / 16777216) % 256
  return string.char(b0, b1, b2, b3)
end

local function u64le(v)
  local lo = v % 4294967296
  local hi = math.floor(v / 4294967296)
  return u32le(lo) .. u32le(hi)
end

local function pack_abc(op, a, b, c)
  a = a or 0; b = b or 0; c = c or 0
  return (op % 64) + (a % 256) * 64 + (c % 512) * 16384 + (b % 512) * 8388608
end

local function pack_abx(op, a, bx)
  return (op % 64) + (a % 256) * 64 + (bx % 262144) * 16384
end

local function pack_asbx(op, a, sbx)
  return pack_abx(op, a, sbx + 131071)
end

local function build_luac51(code, consts, numparams, maxstack, is_vararg)
  local sizet = is_64bit_luac and 8 or 4
  local pack_sz = (sizet == 8) and u64le or u32le
  local parts = {
    "\27Lua\81\0\1\4" .. string.char(sizet) .. "\4\8\0",
    pack_sz(0),
    u32le(0) .. u32le(0),
    string.char(0, numparams or 0, is_vararg or 0, maxstack or 16),
    u32le(#code),
  }
  for i = 1, #code do
    parts[#parts + 1] = u32le(code[i])
  end
  consts = consts or {}
  parts[#parts + 1] = u32le(#consts)
  for i = 1, #consts do
    local c = consts[i]
    if type(c) == "string" then
      parts[#parts + 1] = "\4" .. pack_sz(#c + 1) .. c .. "\0"
    elseif c == nil then
      parts[#parts + 1] = "\0"
    elseif type(c) == "boolean" then
      parts[#parts + 1] = c and "\1\1" or "\1\0"
    else
      error("unsupported const type in minimal builder: " .. type(c))
    end
  end
  parts[#parts + 1] = u32le(0) .. u32le(0) .. u32le(0) .. u32le(0)
  return table.concat(parts)
end

-- =========================================================================
-- 1. STARVEJIT-19T & STARVEJIT-CZ: Stale TREF_FRAME / TREF_CONT & Snapshot
--    Bounds Regressions
-- =========================================================================

-- 1a. Exact STARVEJIT-19T & STARVEJIT-CZ SEGV reproduction:
--     Lua 5.1 OP_CONCAT A=7, B=1, C=2 (dst > C) with __concat metamethod
--     (lj_cont_cat) leaves [contptr, TREF_CONT, mmfn, TREF_FRAME] at R1..R4
--     without clearing popped slots when dst jumps J->maxslot to 8.
--     Overwriting R3 with "carrotcake" while R4 stays live across a tail-link
--     (LJ_TRLINK_ROOT) into Loop 2 previously caused asm_baseslot to shift
--     g->jit_base onto "carrotcake", faulting in lj_snap_restore_ex curr_topL(L)
--     at 0x656b - 0x95 = 0x64d6 on Loop 2 side-exit!
local function test_19t_cz_concat_tail_link_exit()
  local mt = {
    __concat = function(a, b)
      return tostring(a.s) .. tostring(b)
    end
  }
  _G.__sj_t3_obj = setmetatable({ s = "carrotcake" }, mt)
  _G.__sj_t3_one = 1

  for _, loop_bound in ipairs({ 10, 300 }) do
    _G.__sj_t3_lim = loop_bound
    local code = {
      pack_abx(5, 1, 0),       -- [0]  GETGLOBAL R1, "__sj_t3_obj"
      pack_abx(1, 2, 1),       -- [1]  LOADK R2, "!"
      pack_abx(1, 3, 2),       -- [2]  LOADK R3, "carrotcake"
      pack_abx(1, 4, 2),       -- [3]  LOADK R4, "carrotcake"
      -- Loop 1 at R8..R11:
      pack_abx(5, 8, 3),       -- [4]  GETGLOBAL R8, "__sj_t3_one"
      pack_abx(5, 9, 4),       -- [5]  GETGLOBAL R9, "__sj_t3_lim"
      pack_abx(5, 10, 3),      -- [6]  GETGLOBAL R10, "__sj_t3_one"
      pack_asbx(32, 8, 3),     -- [7]  FORPREP R8 -> [11]
      pack_abc(23, 0, 0, 10),  -- [8]  EQ 0, R0, R10 (R0 == 1 stays in Loop 1)
      pack_asbx(22, 0, 2),     -- [9]  JMP +2 -> [12] (side-exit Loop 1 when R0 ~= 1)
      pack_abc(0, 6, 11, 0),   -- [10] MOVE R6, R11
      pack_asbx(31, 8, -4),    -- [11] FORLOOP R8 -> [8]
      -- Side-trace path [12..]:
      pack_abc(21, 7, 1, 2),   -- [12] CONCAT R7, R1..R2 (dst=7 > C=2)
      pack_abx(1, 3, 2),       -- [13] LOADK R3, "carrotcake"
      -- Loop 2 at R8..R11:
      pack_abx(5, 8, 3),       -- [14] GETGLOBAL R8, "__sj_t3_one"
      pack_abx(5, 9, 4),       -- [15] GETGLOBAL R9, "__sj_t3_lim"
      pack_abx(5, 10, 3),      -- [16] GETGLOBAL R10, "__sj_t3_one"
      pack_asbx(32, 8, 3),     -- [17] FORPREP R8 -> [21]
      pack_abc(23, 1, 0, 9),   -- [18] EQ 1, R0, R9 (R0 ~= lim stays in Loop 2)
      pack_asbx(22, 0, 2),     -- [19] JMP +2 -> [22] (side-exit Loop 2 when R0 == lim)
      pack_abc(0, 6, 11, 0),   -- [20] MOVE R6, R11
      pack_asbx(31, 8, -4),    -- [21] FORLOOP R8 -> [18]
      pack_abc(30, 1, 8, 0),   -- [22] RETURN R1..R7 (keeps R1..R7 live across Loop 2)
    }
    local f = assert(loadstring(build_luac51(
      code,
      { "__sj_t3_obj", "!", "carrotcake", "__sj_t3_one", "__sj_t3_lim" },
      1, 16, 0
    )))
    for _ = 1, 80 do
      local _, _, r3, _, _, r6, r7 = f(1)
      assert(r3 == "carrotcake" and r6 == loop_bound and r7 == "carrotcake!")
    end
    for _ = 1, 180 do
      local _, _, r3, _, _, r6, r7 = f(2)
      assert(r3 == "carrotcake" and r6 == loop_bound and r7 == "carrotcake!")
    end
    -- Trigger side-exit out of tail-linked Loop 2 (previously SIGSEGV at 0x64d6)
    for _ = 1, 20 do
      local _, _, r3, _, _, _, r7 = f(loop_bound)
      assert(r3 == "carrotcake" and r7 == "carrotcake!")
    end
  end

  _G.__sj_t3_obj = nil
  _G.__sj_t3_one = nil
  _G.__sj_t3_lim = nil
end
test_19t_cz_concat_tail_link_exit()

-- 1b. Multi-part chained __concat (bslot != maxslot), lj_cont_ra (__add / __index
--     into high dst slot), lj_cont_nop (__newindex), and lj_cont_cond* (__lt)
local function test_continuation_frame_slot_hygiene()
  local mt = {
    __concat = function(a, b)
      local av = (type(a) == "table") and a.v or tostring(a)
      local bv = (type(b) == "table") and b.v or tostring(b)
      return av .. bv
    end,
    __add = function(a, b)
      return a.n + b
    end,
    __index = function(t, k)
      return rawget(t, "base_" .. tostring(k)) or 77
    end,
    __newindex = function(t, k, v)
      rawset(t, "set_" .. tostring(k), v)
    end,
    __lt = function(a, b)
      return a.n < b.n
    end,
  }
  local o1 = setmetatable({ v = "A", n = 10, base_x = 42 }, mt)
  local o2 = setmetatable({ v = "B", n = 20 }, mt)

  local function run_chain(iter)
    local s1 = "head:" .. o1 .. ":" .. o2 .. ":" .. tostring(iter)
    local n1 = o1 + iter
    local x1 = o1.x
    o1.last = iter
    local cmp = (o1 < o2)
    local keep1, keep2, keep3 = "k1", "k2", "k3"
    if iter == 175 then
      return s1, n1, x1, o1.set_last, cmp, keep1, keep2, keep3
    end
    return #s1 + n1 + x1 + (cmp and 1 or 0)
  end

  for i = 1, 200 do
    if i == 175 then
      local s1, n1, x1, sl, cmp, k1, k2, k3 = run_chain(i)
      assert(s1 == "head:A:B:175" and n1 == 185 and x1 == 42 and sl == 175)
      assert(cmp == true and k1 == "k1" and k2 == "k2" and k3 == "k3")
    else
      assert(run_chain(i) == #( "head:A:B:" .. tostring(i) ) + (10 + i) + 42 + 1)
    end
  end
end
test_continuation_frame_slot_hygiene()

-- 1c. Inlined vararg return (frame_isvarg + rec_func_vararg), extra-arg fixed-param
--     call (rec_func_setup nargs > numparams), pcall return with rbase > 0
--     (frame_ispcall), and .luac child closure capturing high local slots
local function test_varg_pcall_extra_args_and_fnew()
  local function vararg_leaf(a, ...)
    local n = select("#", ...)
    if n == 0 then return a end
    local b = select(1, ...)
    return a + (b or 0) + n
  end

  local function fixed_one_param(a)
    -- Called with 5 arguments; extra args 2..5 must never leak above maxslot
    local u
    return a + (u and 1000 or 1)
  end

  local function pcall_target(x)
    local pad1, pad2, pad3 = 10, 20, 30
    return x + pad1 + pad2 - pad3
  end

  local function driver(n)
    local acc = 0
    for i = 1, n do
      local v1 = vararg_leaf(i, 10, 20, 30)
      local v2 = fixed_one_param(i, "extra2", "extra3", "extra4", "extra5")
      local ok, v3 = pcall(pcall_target, i)
      assert(ok and v3 == i)
      local captured = v1 + v2 + v3
      local cl = function() return captured end
      acc = acc + cl()
    end
    return acc
  end

  local expected = 0
  for i = 1, 160 do
    expected = expected + (i + 13) + (i + 1) + i
  end
  assert(driver(160) == expected)

  -- Also verify dumped/reloaded .luac execution of the same pattern
  _G.__sj_t3_vleaf = vararg_leaf
  _G.__sj_t3_fone = fixed_one_param
  _G.__sj_t3_ptgt = pcall_target
  local luac_fn = assert(loadstring(string.dump(function(n)
    local acc = 0
    for i = 1, n do
      local v1 = _G.__sj_t3_vleaf(i, 10, 20, 30)
      local v2 = _G.__sj_t3_fone(i, "e2", "e3", "e4", "e5")
      local ok, v3 = pcall(_G.__sj_t3_ptgt, i)
      if not ok then error(v3) end
      local cap = v1 + v2 + v3
      local cl = function() return cap end
      acc = acc + cl()
    end
    return acc
  end)))
  assert(luac_fn(160) == expected)
  _G.__sj_t3_vleaf = nil
  _G.__sj_t3_fone = nil
  _G.__sj_t3_ptgt = nil
end
test_varg_pcall_extra_args_and_fnew()

-- 1d. High-slot polymorphic PIC call (J->baseslot ~ 184) to wide-frame callee
--     (framesize > 100 -> ftop - lim > 255 uint8_t topslot overflow in
--     snapshot_framelinks), recff_stitch near LJ_MAX_JSLOTS, and >250-slot
--     BC_FR2 MULTRES call with NYI fast-function fallback
local function test_high_slot_topslot_stitch_and_bc_fr2()
  -- Wide callee (~110 local slots)
  local wide_lines = { "return function(x)" }
  local wide_sum = {}
  for i = 1, 105 do
    wide_lines[#wide_lines + 1] = string.format("local w%d = x + %d", i, i)
    if i <= 4 then wide_sum[#wide_sum + 1] = "w" .. i end
  end
  wide_lines[#wide_lines + 1] = "return " .. table.concat(wide_sum, " + ") .. "\nend"
  local wide_callee_a = assert(loadstring(table.concat(wide_lines, "\n")))()
  local wide_callee_b = assert(loadstring(table.concat(wide_lines, "\n")))()
  local callees = { wide_callee_a, wide_callee_b }

  -- Caller with 182 live locals calling polymorphic `fn(i)` at slot ~184
  -- (184 + 105 = 289 > 255: previously wrapped uint8_t snap->topslot to 33!)
  local caller_lines = { "local callees = ...\nreturn function(n)\nlocal acc = 0" }
  for i = 1, 178 do
    caller_lines[#caller_lines + 1] = string.format("local l%d = %d", i, i % 7)
  end
  caller_lines[#caller_lines + 1] = [[
    for i = 1, n do
      local fn = callees[(i % 2) + 1]
      acc = acc + fn(i) + l1 + l178
    end
    return acc
  end]]
  local high_pic_caller = assert(loadstring(table.concat(caller_lines, "\n")))(callees)
  local got_high = high_pic_caller(160)
  local exp_high = 0
  for i = 1, 160 do
    exp_high = exp_high + (4 * i + 10) + (1 % 7) + (178 % 7)
  end
  assert(got_high == exp_high, "high-slot PIC topslot overflow mismatch")

  -- Stitch & BC_FR2 near LJ_MAX_JSLOTS (~246 active slots, 188 locals + 53 args):
  -- Variant A: Fixed-arg sum54(..., (gethook() and 1 or 1)) near LJ_MAX_JSLOTS
  local function tail_pair(x) return x, x + 1 end
  local function sum_vararg(...)
    return select("#", ...)
  end
  local function wide_caller(args, body)
    local lines = { "local " .. args .. " = ...\nreturn function(n)\nlocal acc = 0" }
    for i = 1, 188 do
      lines[#lines + 1] = string.format("local s%d = 1", i)
    end
    lines[#lines + 1] = body
    return assert(loadstring(table.concat(lines, "\n")))
  end
  local args54 = {}
  for i = 1, 53 do args54[i] = "1" end
  args54[54] = "(gethook() and 1 or 1)"
  local near_max_190 = wide_caller("gethook, sum_vararg", string.format([[
    for i = 1, n do
      acc = acc + sum_vararg(%s) + s1 + s188
    end
    return acc
  end]], table.concat(args54, ", ")))(debug.gethook, sum_vararg)
  assert(near_max_190(140) == 140 * (54 + 2))

  -- Variant B: MULTRES NYI fast-function gethook() as tail arg at slot ~246
  -- (framesize + LJ_FR2 holes > 250 -> emits BC_CALL gethook -> BC_FR2 -> BC_CALLM!)
  local args53_nyi = {}
  for i = 1, 52 do args53_nyi[i] = "1" end
  args53_nyi[53] = "gethook()"
  local fr2_nyi_loader = wide_caller("gethook, sum_vararg", string.format([[
    for i = 1, n do
      acc = acc + sum_vararg(%s) + s1 + s188
    end
    return acc
  end]], table.concat(args53_nyi, ", ")))
  assert(fr2_nyi_loader(debug.gethook, sum_vararg)(140) == 140 * (55 + 2))
  local fr2_nyi_luac = assert(loadstring(string.dump(fr2_nyi_loader)))
  assert(fr2_nyi_luac(debug.gethook, sum_vararg)(140) == 140 * (55 + 2))

  -- Variant C: MULTRES Lua call tail_pair(i) -> BC_FR2 -> BC_CALLM (source + .luac)
  local args53_lua = {}
  for i = 1, 52 do args53_lua[i] = "1" end
  args53_lua[53] = "tail_pair(i)"
  local fr2_lua_loader = wide_caller("tail_pair, sum_vararg", string.format([[
    for i = 1, n do
      acc = acc + sum_vararg(%s) + s1 + s188
    end
    return acc
  end]], table.concat(args53_lua, ", ")))
  assert(fr2_lua_loader(tail_pair, sum_vararg)(140) == 140 * (54 + 2))
  local fr2_lua_luac = assert(loadstring(string.dump(fr2_lua_loader)))
  assert(fr2_lua_luac(tail_pair, sum_vararg)(140) == 140 * (54 + 2))

  -- Variant D: next(t) at baseslot 247 has one argument and one result.
  -- Writing an unused second result here used to leave slot 248 live.
  local high_next = wide_caller("next, t, count", string.format([[
    for i = 1, n do
      acc = acc + count(%s, (next(t)))
    end
    return acc
  end]], table.concat(args54, ",", 1, 47)))(next, {}, sum_vararg)
  assert(high_next(400) == 400 * 48)
end
test_high_slot_topslot_stitch_and_bc_fr2()

-- =========================================================================
-- 2. STARVEJIT-142 & STARVEJIT-143: Chilla-VM cx:s0101 Multi-Mod Parity &
--    Tail-Called Vararg Chunk debug.getinfo("n") / Traceback Parity
-- =========================================================================
local function test_chilla_s0101_and_vararg_tailcall_debug()
  -- 2a. Tail-called vararg chunk (exact DST env.modimport -> Chilla-VM entry
  --     `setfenv(result, env); return result(...)`):
  --     BC_FUNCV pushes FRAME_VARG above the collapsed tail-call slot;
  --     debug.getinfo(1, "Snl") MUST report name == nil, namewhat == ""
  --     (matching PUC-Rio Lua 5.1, never leaking caller 'modimport'!).
  local function fake_modimport(chunk, ...)
    return chunk(...)
  end
  local vararg_chunk = assert(loadstring([[
    local a, b = ...
    local info = debug.getinfo(1, "Snl")
    local info2 = debug.getinfo(2, "Snl")
    local tb = debug.traceback("probe", 1)
    return info.name, info.namewhat, info2.what, tb, (a or 0) + (b or 0)
  ]], "@main/difu_probe.lua"))

  local function caller_ph()
    return fake_modimport(vararg_chunk, 19, 23)
  end
  local function outer_host()
    local n1, nw1, w2, tb, sum = caller_ph()
    return n1, nw1, w2, tb, sum
  end

  for _ = 1, 150 do
    local n1, nw1, w2, tb, sum = outer_host()
    assert(n1 == nil and nw1 == "",
           "tail-called vararg chunk leaked caller name: name=" .. tostring(n1) .. " nw=" .. tostring(nw1))
    assert(w2 == "tail", "expected virtual tail frame at level 2, got " .. tostring(w2))
    assert(not tb:find("in function 'fake_modimport'", 1, true),
           "traceback leaked collapsed caller 'fake_modimport': " .. tostring(tb))
    assert(sum == 42)
  end

  -- 2b. Sequential multi-mod Chilla-VM cx:s0101 simulation:
  --     Interleave STARVEJIT-3J call-hook load(reader) probes (workshop-3014076942)
  --     with Chilla-VM cx:s0101 Lua-vs-C recursion depth checks and GC cycles
  --     to guarantee earlier mod hooks/GC never desynchronize D_lua vs D_c.
  local function tail_rec_probe(n, fn, a, b)
    if n <= 0 then
      return fn(a, b)
    end
    local r = tail_rec_probe(n - 1, fn, a, b)
    return r
  end

  local function lua_leaf(a) return a end

  local function find_max_depth(target, a, b)
    -- Exact Chilla-VM cx:s0101 algorithm: exponential doubling until overflow,
    -- followed by binary search on [lo, hi].
    local lo, hi = 1, 1
    while pcall(tail_rec_probe, hi, target, a, b) do
      lo = hi
      hi = hi * 2
    end
    while lo < hi do
      local mid = math.floor((lo + hi + 1) / 2)
      local ok = pcall(tail_rec_probe, mid, target, a, b)
      if ok then lo = mid else hi = mid - 1 end
    end
    return lo
  end

  for round = 1, 2 do
    -- Run call-hook + load(empty_reader) probe immediately before s0101
    local hook_cnt = 0
    debug.sethook(function() hook_cnt = hook_cnt + 1 end, "c")
    local empty_fn = load(function() return nil end)
    local cur_h = debug.gethook()
    debug.sethook()
    assert(type(empty_fn) == "function" and cur_h ~= nil and hook_cnt == 5)

    -- Chilla-VM cx:s0100 stack-overflow probe (warms PUC-Rio luaD_growCI to
    -- LUAI_MAXCALLS=20000 before cx:s0101 binary-searches D_lua vs D_c).
    local function s0100() return 1 + s0100() end
    local ok_s0100 = pcall(s0100)
    assert(not ok_s0100)

    local d_lua = find_max_depth(lua_leaf, 77, nil)
    local d_ls  = find_max_depth(loadstring, "return 77", nil)
    local d_tc  = find_max_depth(table.concat, { "x", "y" }, ":")
    local d_rg  = find_max_depth(rawget, { k = 77 }, "k")

    assert(d_lua == d_ls and d_lua == d_tc and d_lua == d_rg,
           string.format("cx:s0101 mismatch in round %d: lua=%d ls=%d tc=%d rg=%d",
                         round, d_lua, d_ls, d_tc, d_rg))
    collectgarbage("collect")
  end
end
test_chilla_s0101_and_vararg_tailcall_debug()

-- =========================================================================
-- 3. STARVEJIT-1EZ & STARVEJIT-1JD: Multi-Reset() Polymorphic pairs(data) +
--    BC_GGET (IRFL_FUNC_ENV / IRFL_TAB_HMASK) + Shaped-Table Periodic.onfinish
--    Closure-Field Stress Across IR_RETF
-- =========================================================================
local function test_1ez_1jd_scheduler_and_polymorphic_pairs()
  _G.__sj_t3_global_scale = 2

  -- Shaped Periodic class matching DST scripts/scheduler.lua Periodic:_ctor
  local Periodic = {}
  Periodic.__index = Periodic
  local function new_periodic(fn, period, limit, id, onfinish)
    return setmetatable({
      fn = fn,
      id = id,
      period = period,
      limit = limit,
      onfinish = onfinish,
      nexttick = 1,
    }, Periodic)
  end

  function Periodic:Cancel()
    self.nexttick = nil
    if self.onfinish then
      -- STARVEJIT-1JD crashed here with "attempt to call field 'onfinish' (a number value)"
      self:onfinish(false)
      self.onfinish = nil
    end
    self.fn = nil
  end

  -- Callee that populates wide numeric locals (0.0) and side-exits to return
  -- via IR_RETF back into the scheduler tick caller.
  local function wide_numeric_helper(tick, trigger_retf)
    local z0, z1, z2, z3, z4, z5, z6, z7 = 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0
    local s = 0
    for k = 1, 12 do
      if trigger_retf and k == 6 then
        return z0 + z1 + z2 + z3 + z4 + z5 + z6 + z7 + 1
      end
      s = s + k
    end
    return s + (tick % 3)
  end

  -- Polymorphic pairs(data) + BC_GGET consumer matching scripts/entityscript.lua:2001
  local function consume_entity_data(data)
    local total = 0
    if data then
      for k, v in pairs(data) do
        local scale = _G.__sj_t3_global_scale
        if type(v) == "number" then
          total = total + v * scale
        elseif type(v) == "string" then
          total = total + #v * scale
        elseif type(v) == "boolean" then
          total = total + (v and scale or 0)
        elseif type(v) == "table" then
          total = total + (v.n or 1) * scale
        end
        if type(k) == "number" then
          total = total + k
        end
      end
    end
    return total
  end

  local datasets = {
    nil,
    {},
    { health = 100, sanity = 150, hunger = 120 },                 -- shaped string-key table 1
    { prefab = "carrotcake", stack = 40, fresh = true, rot = 0 }, -- shaped string-key table 2
    { 10, 20, 30, 40 },                                           -- pure array table
    { [1] = 5, [2] = 15, extra = "ok", nested = { n = 7 } },      -- mixed array + hash table
    { [100] = 3, [200] = 6, [300] = 9 },                          -- sparse integer-hash table
  }

  -- Run 5 Reset() cycles (flushing all JIT traces mid-flight when starvejit.flush exists)
  for cycle = 1, 5 do
    if sj and type(sj.flush) == "function" then
      sj.flush()
    end

    local finish_natural = 0
    local finish_cancel = 0
    local work_runs = 0
    local tasks = {}

    for id = 1, 90 do
      local lim = (id % 3 == 0) and 2 or 4
      tasks[id] = new_periodic(
        function()
          work_runs = work_runs + 1
        end,
        1,
        lim,
        id,
        function(p, completed)
          assert(type(p) == "table", "Periodic self corrupted")
          if completed then
            finish_natural = finish_natural + 1
          else
            finish_cancel = finish_cancel + 1
          end
        end
      )
    end

    local data_acc = 0
    for tick = 1, 5 do
      for id = 1, #tasks do
        local v = tasks[id]
        local helper_res = wide_numeric_helper(tick, tick >= 3 and (id % 2 == 0))
        assert(type(helper_res) == "number")
        data_acc = data_acc + consume_entity_data(datasets[((id + tick) % #datasets) + 1])

        if v.nexttick and v.nexttick <= tick then
          if v.fn then
            assert(type(v.fn) == "function", "Periodic.fn corrupted to " .. type(v.fn))
            v.fn()
          end
          if v.limit then
            v.limit = v.limit - 1
          end
          if not v.limit or v.limit > 0 then
            if id % 7 == 0 and tick == 2 then
              v:Cancel()
            else
              v.nexttick = tick + v.period
            end
          else
            if v.onfinish then
              assert(type(v.onfinish) == "function",
                     "STARVEJIT-1JD regression: Periodic.onfinish corrupted to " .. type(v.onfinish))
              v:onfinish(true)
              v.onfinish = nil
            end
            v.fn = nil
            v.nexttick = nil
          end
        end
      end
    end

    assert(finish_natural + finish_cancel == 90,
           string.format("cycle %d lost Periodic onfinish callbacks: nat=%d cancel=%d",
                         cycle, finish_natural, finish_cancel))
    assert(work_runs > 200 and data_acc > 0)
  end

  _G.__sj_t3_global_scale = nil
end
test_1ez_1jd_scheduler_and_polymorphic_pairs()

-- 4. A file keeps its userdata subtype even when debug.setmetatable changes
--    the table. Exercise both getmetatable and ordinary indexing on hot loops.
local function test_file_metatables()
  local util
  if sj and sj.status() and package.preload["starvejit.util"] then
    util = require("starvejit.util")
    sj.flush()
  end
  local streams = {io.stdout, io.stderr, io.stdin}
  local hits = 0
  for i = 1, 500 do
    local index = getmetatable(streams[i % 3 + 1]).__index
    if index and index == getmetatable(io.stdout).__index then hits = hits + 1 end
  end
  assert(hits == 500)
  if util then
    local trace = util.traceinfo(1)
    -- sj.status() stays true in MJIT-only mode even though tracing is disabled.
    if os.getenv("STARVEJIT_TRACE") == "0" and util.mjitstats().enabled then
      assert(not trace, "file metatable loop traced in MJIT-only mode")
    else
      assert(trace and trace.linktype == "loop", "file metatable loop did not compile")
    end
  end

  local function read_mt(f)
    local mt
    for i = 1, 500 do mt = getmetatable(f) end
    return mt
  end
  local function sum_field(f)
    local sum = 0
    for i = 1, 500 do sum = sum + f.value end
    return sum
  end

  local file = assert(io.tmpfile())
  local original = getmetatable(file)
  assert(read_mt(file) == original)
  local replacement = {__index = {value = 1}}
  debug.setmetatable(file, replacement)
  assert(read_mt(file) == replacement)
  assert(sum_field(file) == 500)
  replacement.__index = {value = 2}
  replacement.__metatable = false
  assert(sum_field(file) == 1000)
  assert(read_mt(file) == false)
  debug.setmetatable(file, nil)
  assert(read_mt(file) == nil)
  debug.setmetatable(file, original)
  assert(read_mt(file) == original)
  assert(file:close())
end
test_file_metatables()

print("TEST_SENTRY_SNAP_AND_CHILLA_OK")
