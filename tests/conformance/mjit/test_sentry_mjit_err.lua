-- Regression tests for Cluster 4 (STARVEJIT-RF / W3 / DB Tier-1 MJIT call,
-- GC stack-shrink, STUB_TSETS raw rehash & luac51 round-trip) and Cluster 6
-- (STARVEJIT-H8 lj_debug_slotname Lua 5.1 symbexec parity & STARVEJIT-VB / KY
-- LJ_ERR_BADSELF / err_argmsg parity).

-- 1. STARVEJIT-H8: lj_debug_slotname forward-jump bypass parity (PUC-Rio Lua 5.1)
do
  -- Exact DST entityscript.lua:211 replica_mt.__index tail-call pattern:
  local function replica_index_tail(t, k)
    return (rawget(t, "inst") or t)(k)
  end
  local function replica_index_call(t, k)
    local r = (rawget(t, "inst") or t)(k)
    return r
  end

  -- Warm up across interpreter, Tier-1 MJIT, and Tier-2 JIT before triggering error:
  local ok_obj = { inst = function(k) return k end }
  for i = 1, 200 do
    assert(replica_index_tail(ok_obj, i) == i)
    assert(replica_index_call(ok_obj, i) == i)
  end

  local ok1, err1 = pcall(replica_index_tail, {}, "foo")
  assert(not ok1 and err1:match("attempt to call a table value$"),
         "STARVEJIT-H8 tail: unexpected error: " .. tostring(err1))

  local ok2, err2 = pcall(replica_index_call, {}, "foo")
  assert(not ok2 and err2:match("attempt to call a table value$"),
         "STARVEJIT-H8 call: unexpected error: " .. tostring(err2))

  -- Short-circuit `or` / `and` / ternary exact PUC-Rio Lua 5.1 symbexec parity:
  local function call_local_or(a, b)
    return (a or b)(1)
  end
  local ok3a, err3a = pcall(call_local_or, nil, {})
  assert(not ok3a and err3a:match("attempt to call a table value$"),
         "local or local: " .. tostring(err3a))

  local function call_and_only(c, a)
    return (c and a)(1)
  end
  local ok3b, err3b = pcall(call_and_only, true, {})
  assert(not ok3b and err3b:match("attempt to call a table value$"),
         "and_only: " .. tostring(err3b))

  -- In PUC-Rio Lua 5.1 symbexec, `(c and a or b)(1)` takes the first forward JMP
  -- (false-c branch -> `MOV reg, b`), attributing the slot to local 'b'!
  local function call_ternary(c, a, b)
    return (c and a or b)(1)
  end
  local ok3, err3 = pcall(call_ternary, false, math.sin, {})
  assert(not ok3 and err3:match("attempt to call local 'b' %(a table value%)"),
         "ternary symbexec parity: " .. tostring(err3))
  local ok3c, err3c = pcall(call_ternary, true, {}, math.sin)
  assert(not ok3c and err3c:match("attempt to call local 'b' %(a table value%)"),
         "ternary true symbexec parity: " .. tostring(err3c))

  local holder = { tbl = {} }
  local function call_field_or(t)
    return (rawget(t, "none") or holder.tbl)(1)
  end
  local ok4, err4 = pcall(call_field_or, {})
  assert(not ok4 and err4:match("attempt to call a table value$"),
         "or-field bypass: " .. tostring(err4))

  local bad_fn = math.sin
  local function call_argerr_or(t)
    return (rawget(t, "none") or bad_fn)("not_a_number")
  end
  local ok5, err5 = pcall(call_argerr_or, {})
  assert(not ok5 and err5:match("bad argument #1 to '%?' %(number expected, got string%)"),
         "or-callee funcname bypass: " .. tostring(err5))

  -- Positive controls: jumps AFTER the writer (e.g. conditional args) or BC_LOOP
  -- headers BEFORE the writer MUST still report local/field/method/upvalue names!
  local function pos_local_cond_arg(c)
    local f = {}
    return f(c and 1 or 2)
  end
  local ok6, err6 = pcall(pos_local_cond_arg, true)
  assert(not ok6 and err6:match("attempt to call local 'f' %(a table value%)"),
         "pos_local_cond_arg: " .. tostring(err6))

  local function pos_field_cond_arg(c)
    local h = { foo = {} }
    return h.foo(c and 1 or 2)
  end
  local ok7, err7 = pcall(pos_field_cond_arg, false)
  assert(not ok7 and err7:match("attempt to call field 'foo' %(a table value%)"),
         "pos_field_cond_arg: " .. tostring(err7))

  local function pos_method_cond_arg(c)
    local h = { foo = {} }
    return h:foo(c and 1 or 2)
  end
  local ok8, err8 = pcall(pos_method_cond_arg, true)
  assert(not ok8 and err8:match("attempt to call method 'foo' %(a table value%)"),
         "pos_method_cond_arg: " .. tostring(err8))

  local uv_tbl = {}
  local function pos_in_while_loop(n)
    local i = 0
    while i < n do
      i = i + 1
      local f = {}
      if i == n then
        return f(1)
      end
    end
    return uv_tbl(1)
  end
  local ok9, err9 = pcall(pos_in_while_loop, 3)
  assert(not ok9 and err9:match("attempt to call local 'f' %(a table value%)"),
         "pos_in_while_loop (BC_LOOP must not suppress): " .. tostring(err9))
  local ok10, err10 = pcall(pos_in_while_loop, 0)
  assert(not ok10 and err10:match("attempt to call upvalue 'uv_tbl' %(a table value%)"),
         "pos_upvalue: " .. tostring(err10))
end

-- 2. STARVEJIT-VB / STARVEJIT-KY: LJ_ERR_BADSELF & err_argmsg parity
do
  local fake_str = { sub = string.sub }
  local function bad_self_str(o)
    return o:sub(1, 2)
  end
  for i = 1, 80 do
    assert(bad_self_str("hello") == "he")
  end
  local ok1, err1 = pcall(bad_self_str, fake_str)
  assert(not ok1 and err1:match("calling 'sub' on bad self %(string expected, got table%)"),
         "bad_self_str: " .. tostring(err1))

  local ok2, err2 = pcall(function() return ("abc"):sub("bad") end)
  assert(not ok2 and err2:match("bad argument #1 to 'sub' %(number expected, got string%)"),
         "method arg #2 -> #1: " .. tostring(err2))

  local ok3, err3 = pcall(function() return string.sub({}, 1, 2) end)
  assert(not ok3 and err3:match("bad argument #1 to 'sub' %(string expected, got table%)"),
         "dot call arg #1: " .. tostring(err3))
end

-- 3. STARVEJIT-RF / STARVEJIT-W3: Tier-1 MJIT hot compilation in mjit_h_call,
--    BC_CALLM multi-result args > framesize, xpcall + GC stack shrink & STUB_TSETS rehash
do
  local function expand_args(n)
    return "s" .. n, false, n + 1, "tail" .. n, { k = n }
  end

  local function deep_grow(d)
    if d <= 0 then return 1 end
    local a, b, c, e = d, d + 1, d + 2, d + 3
    return deep_grow(d - 1) + (a - d) + (e - d - 3)
  end

  -- Grow L->stack deep first so subsequent GC cycles want to shrink L->stack
  -- while active inside mjit_h_call -> xpcall / lj_mjit_compile!
  assert(deep_grow(180) == 1)

  local callees = {}
  for idx = 1, 24 do
    callees[idx] = assert(loadstring(string.format([[
      local tag = "callee_%d_"
      return function(a, b, c, d, e)
        if b == nil then return false, tag .. tostring(a) end
        return false, tag .. tostring(a) .. "_" .. tostring(c) .. "_" .. tostring(e and e.k)
      end
    ]], idx)))()
  end

  local function err_handler(e)
    collectgarbage("collect")
    return "handled:" .. tostring(e)
  end

  local function mjit_driver(fn, iter)
    local t = {}
    for k = 1, 12 do
      t["k" .. k] = iter + k
    end
    -- BC_CALLM passing 5 args (exceeding small caller slot offset) while warming fn
    -- through mjit_h_call -> lj_mjit_compile + GC inside xpcall!
    local ok, r1, r2 = xpcall(function()
      if iter % 17 == 0 then
        collectgarbage("collect")
      end
      return fn(expand_args(iter))
    end, err_handler)
    assert(ok and r1 == false and type(r2) == "string", "xpcall mismatch: " .. tostring(r2))
    local f1, f2 = fn(expand_args(iter))
    assert(f1 == false and f2 == r2)
    return t.k12
  end

  for idx = 1, #callees do
    local fn = callees[idx]
    for iter = 1, 70 do
      assert(mjit_driver(fn, iter) == iter + 12)
    end
  end

  -- STUB_TSETS raw string-key rehash stress (mjit_h_tsets_raw sync + GC):
  local keys = {}
  for i = 1, 260 do keys[i] = "prop_key_" .. i end
  local function fill_raw_tsets(n)
    local o = {}
    o.a1 = 1; o.a2 = 2; o.a3 = 3; o.a4 = 4
    o.a5 = 5; o.a6 = 6; o.a7 = 7; o.a8 = 8
    o.a9 = 9; o.a10 = 10; o.a11 = 11; o.a12 = 12
    o.a13 = 13; o.a14 = 14; o.a15 = 15; o.a16 = 16
    o.a17 = n; o.a18 = n + 1; o.a19 = "v" .. n; o.a20 = { n }
    return o
  end
  for i = 1, 160 do
    local o = fill_raw_tsets(i)
    if i % 25 == 0 then collectgarbage("step", 40) end
    assert(o.a1 == 1 and o.a17 == i and o.a19 == "v" .. i and o.a20[1] == i)
  end
  assert(#keys == 260)

  -- STARVEJIT-DB: luac51 string.dump + loadstring round-trip on multi-constant function
  local function sample_dumpable(x, y)
    local acc = 0
    for i = 1, x do
      if i % 2 == 0 then
        acc = acc + i * 3 + (y or 5)
      else
        acc = acc - i + 7
      end
    end
    return acc, "ok_" .. tostring(acc)
  end
  local dumped = assert(string.dump(sample_dumpable))
  assert(dumped:sub(1, 4) == "\27Lua")
  local reloaded = assert(loadstring(dumped))
  for i = 1, 120 do
    local a1, s1 = sample_dumpable(25, i)
    local a2, s2 = reloaded(25, i)
    assert(a1 == a2 and s1 == s2)
  end
end

print("SENTRY_MJIT_ERR_OK")
