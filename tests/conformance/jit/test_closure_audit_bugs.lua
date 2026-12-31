-- Regression suite for StarveJIT Closure & Allocator Audit Bugs:
--   1. CL-2: PROTO_UV_PRECLOSE vs debug.setupvalue open-upvalue stack aliasing
--            & GCproto flag invalidation across subsequent closure instances.
--   2. CL-5: Malformed \x1bLuaQ OP_CLOSURE OOB OP_MOVE / OP_GETUPVAL / invalid
--            pseudo-op clean rejection (32-bit & 64-bit size_t headers), plus
--            valid \x1bLuaQ OP_CLOSURE positive control.
--   3. Bug B/C (lib_aux.c): High-VA SJ_VERIFIER allocator sweep across
--            sizeof(GG_State)-sized (~27 KiB) string/table/trace allocations.

-- ============================================================================
-- 1. CL-2: PROTO_UV_PRECLOSE + debug.setupvalue stack-slot aliasing
-- ============================================================================
do
  local function mutate_uv(fn, val)
    local name = debug.setupvalue(fn, 1, val)
    assert(name ~= nil)
  end

  -- 1a. Direct source form (immutable-appearing local read after callee mutates uv)
  local function outer_imm(init, do_mut)
    local x = init
    local fn = function() return x end
    if do_mut then
      mutate_uv(fn, 999)
    end
    return x, fn()
  end

  for i = 1, 3000 do
    local rx, rfn = outer_imm(i, i == 3000)
    if i < 3000 then
      assert(rx == i and rfn == i)
    else
      assert(rx == 999 and rfn == 999,
        string.format("CL-2 outer_imm desync: x=%s fn()=%s", tostring(rx), tostring(rfn)))
    end
  end

  -- 1b. Pre-capture written local (VSTACK_VAR_RW without VSTACK_UV_RW) read after call
  local function outer_rw(init, do_mut)
    local x = 0
    x = init + 1
    local fn = function() return x end
    if do_mut then
      mutate_uv(fn, 7777)
    end
    return x, fn()
  end

  for i = 1, 3000 do
    local rx, rfn = outer_rw(i, i == 3000)
    if i < 3000 then
      assert(rx == i + 1 and rfn == i + 1)
    else
      assert(rx == 7777 and rfn == 7777,
        string.format("CL-2 outer_rw desync: x=%s fn()=%s", tostring(rx), tostring(rfn)))
    end
  end

  -- 1c. loadstring() form so lj_parse.c fs_fixup_uv2 is exercised even when
  --     this test file itself is precompiled via luac5.1.
  local dyn_runner = assert(loadstring([[
    local function mut(fn, v)
      debug.setupvalue(fn, 1, v)
    end
    local function f_imm(v, flag)
      local a = v
      local g = function() return a end
      if flag then mut(g, 12345) end
      return a, g()
    end
    local function f_rw(v, flag)
      local a = 1
      a = v
      local g = function() return a end
      if flag then mut(g, 54321) end
      return a, g()
    end
    -- Also test post-return debug.setupvalue on a preclosed proto across multiple
    -- fresh closures sharing the same GCproto (must clear PROTO_UV_IMMUTABLE|PRECLOSE).
    local function make_const_closure(v)
      local k = v
      return function() return k end
    end
    return f_imm, f_rw, make_const_closure
  ]]))
  local f_imm, f_rw, make_const_closure = dyn_runner()

  for i = 1, 2500 do
    local a, b = f_imm(i, i == 2500)
    if i == 2500 then
      assert(a == 12345 and b == 12345, "CL-2 loadstring f_imm failed")
    else
      assert(a == i and b == i)
    end
    local c, d = f_rw(i, i == 2500)
    if i == 2500 then
      assert(c == 54321 and d == 54321, "CL-2 loadstring f_rw failed")
    else
      assert(c == i and d == i)
    end
  end

  -- Exercise repeated closures from make_const_closure after debug.setupvalue
  local function eval_loop(fn, n)
    local s = 0
    for i = 1, n do s = s + fn() end
    return s
  end
  local c1 = make_const_closure(10)
  assert(eval_loop(c1, 1000) == 10000)
  debug.setupvalue(c1, 1, 42)
  assert(eval_loop(c1, 100) == 4200)
  for round = 1, 10 do
    local ck = make_const_closure(round * 100)
    assert(eval_loop(ck, 200) == round * 20000)
    debug.setupvalue(ck, 1, round * 100 + 7)
    assert(eval_loop(ck, 50) == (round * 100 + 7) * 50)
  end
end

-- ============================================================================
-- 2. CL-5: Malformed \x1bLuaQ OP_CLOSURE upvalue pseudo-ops clean rejection
-- ============================================================================
do
  local function pack_u32(v)
    local b1 = v % 256; v = (v - b1) / 256
    local b2 = v % 256; v = (v - b2) / 256
    local b3 = v % 256; v = (v - b3) / 256
    local b4 = v % 256
    return string.char(b1, b2, b3, b4)
  end

  local function pack_sizet(v, sz)
    if sz == 8 then
      return pack_u32(v) .. pack_u32(0)
    end
    return pack_u32(v)
  end

  local function pack_abc(op, a, b, c)
    return pack_u32(op + a * 64 + c * 16384 + b * 8388608)
  end

  local function pack_abx(op, a, bx)
    return pack_u32(op + a * 64 + bx * 16384)
  end

  local function make_closure_chunk(sizet_sz, root_nups, root_maxstack, pseudo_ins)
    local hdr = "\27Lua\81\0\1\4" .. string.char(sizet_sz) .. "\4\8\0"
    -- Child proto: nups=1, numparams=0, is_vararg=0, maxstacksize=2
    -- [1] GETUPVAL R0, U0 (op=4); [2] RETURN R0, 2 (op=30)
    local child =
      pack_sizet(0, sizet_sz) ..
      pack_u32(1) .. pack_u32(1) ..
      string.char(1, 0, 0, 2) ..
      pack_u32(2) ..
      pack_abc(4, 0, 0, 0) ..
      pack_abc(30, 0, 2, 0) ..
      pack_u32(0) ..
      pack_u32(0) ..
      pack_u32(0) .. pack_u32(0) .. pack_u32(0)

    -- Root proto:
    -- [1] LOADBOOL R0, 1, 0 (op=2, sets R0=true)
    -- [2] CLOSURE R1, 0 (op=36)
    -- [3] pseudo_ins
    -- [4] CALL R1, 1, 2 (op=28, R1 = R1())
    -- [5] RETURN R1, 2, 0 (op=30, return R1)
    local root =
      pack_sizet(3, sizet_sz) .. "@t\0" ..
      pack_u32(0) .. pack_u32(0) ..
      string.char(root_nups, 0, 2, root_maxstack) ..
      pack_u32(5) ..
      pack_abc(2, 0, 1, 0) ..
      pack_abx(36, 1, 0) ..
      pseudo_ins ..
      pack_abc(28, 1, 1, 2) ..
      pack_abc(30, 1, 2, 0) ..
      pack_u32(0) ..
      pack_u32(1) .. child ..
      pack_u32(0) .. pack_u32(0) .. pack_u32(0)

    return hdr .. root
  end

  -- Only test native size_t width when running under PUC-Rio lua5.1 (which rejects
  -- mismatched size_t headers), while StarveJIT's universal reader handles both 4 & 8!
  local is_starvejit = (type(jit) == "table") or (type(starvejit) == "table")
  local widths = is_starvejit and { 4, 8 } or { string.byte(string.dump(function() end), 9) }

  for _, sz in ipairs(widths) do
    -- (a) OOB OP_GETUPVAL (B=50 >= root_nups=0)
    local fn1, err1 = loadstring(make_closure_chunk(sz, 0, 2, pack_abc(4, 0, 50, 0)))
    assert(fn1 == nil and type(err1) == "string", "CL-5 failed to reject OOB OP_GETUPVAL B=50")

    -- (b) Off-by-one OOB OP_GETUPVAL (B=0 >= root_nups=0)
    local fn2, err2 = loadstring(make_closure_chunk(sz, 0, 2, pack_abc(4, 0, 0, 0)))
    assert(fn2 == nil and type(err2) == "string", "CL-5 failed to reject OOB OP_GETUPVAL B=0/nups=0")

    -- (c) OOB OP_MOVE (B=200 >= root_maxstack=2, even though 200 < L51_MAXSTACK=250!)
    local fn3, err3 = loadstring(make_closure_chunk(sz, 0, 2, pack_abc(0, 0, 200, 0)))
    assert(fn3 == nil and type(err3) == "string", "CL-5 failed to reject OOB OP_MOVE B=200")

    -- (d) Off-by-one OOB OP_MOVE (B=2 >= root_maxstack=2)
    local fn4, err4 = loadstring(make_closure_chunk(sz, 0, 2, pack_abc(0, 0, 2, 0)))
    assert(fn4 == nil and type(err4) == "string", "CL-5 failed to reject OOB OP_MOVE B=2/maxstack=2")

    -- (e) OOB OP_MOVE past L51_MAXSTACK (B=250 >= 250)
    local fn5, err5 = loadstring(make_closure_chunk(sz, 0, 250, pack_abc(0, 0, 250, 0)))
    assert(fn5 == nil and type(err5) == "string", "CL-5 failed to reject OOB OP_MOVE B=250")

    -- (f) Invalid pseudo-op opcode (OP_SETUPVAL=8 instead of OP_MOVE=0 / OP_GETUPVAL=4)
    local fn6, err6 = loadstring(make_closure_chunk(sz, 0, 2, pack_abc(8, 0, 0, 0)))
    assert(fn6 == nil and type(err6) == "string", "CL-5 failed to reject invalid pseudo-op OP_SETUPVAL")

    -- (g) Positive control: valid OP_MOVE B=0 (< root_maxstack=2) returns R0 == true
    local ok_fn = assert(loadstring(make_closure_chunk(sz, 0, 2, pack_abc(0, 0, 0, 0))))
    assert(ok_fn() == true)
  end
end

-- ============================================================================
-- 3. Bug B/C (lib_aux.c): sizeof(GG_State) allocation size collision sweep
-- ============================================================================
do
  local sink = {}
  -- Sweep 4-byte-aligned string sizes across [22000, 34000] bytes, covering
  -- sizeof(GG_State) (~27,120 bytes) across all build configurations.
  for len = 22000, 34000, 4 do
    sink[1] = string.rep("A", len) .. "!"
    if len % 1000 == 0 then
      sink[2] = string.rep("B", len) .. "?"
    end
  end
  assert(#sink[1] == 34001)
  sink[1] = nil
  sink[2] = nil
  collectgarbage("collect")
  collectgarbage("collect")
end

print("CLOSURE_AUDIT_BUGS_OK")
