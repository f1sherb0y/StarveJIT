-- Regression tests for Sentry clusters:
-- 1. STARVEJIT-RS & STARVEJIT-SJ: J->trace[] NULL-slot derefs across stitched/side/root
--    trace recording interleaved with debug.sethook / debug.setupvalue / GC / flushes.
-- 2. STARVEJIT-TJ: lj_parse.c jump-list patching (jmp_patchval / jmp_next / jmp_patchins /
--    jmp_append / jmp_patchtestreg / jmp_dropval) across 16-bit boundary & >32768-BC spans
--    inside parse_args -> expr_tonextreg -> expr_toreg.
-- 3. Cluster 6 (STARVEJIT-KY/KS/PW/PM/QA): load(reader, "main_loader") 1-char reader
--    toggling debug.sethook + inner load() thousands of times on an empty trace cache.

local loadstring_fn = loadstring or load

-- 1. STARVEJIT-TJ: Wide (>33,500 BC) & 16-bit-boundary jump-list chains inside f(...)
do
  -- Build an arithmetic block that emits ~4 bytecodes per repetition without blowing
  -- constant or register limits (reuses 2 locals).
  local function make_pad(n_ops)
    local t = { "(function() local u = x; " }
    local chunk = "u = u + 1; u = u - 1; "
    for i = 1, n_ops do
      t[#t + 1] = chunk
    end
    t[#t + 1] = "return u end)()"
    return table.concat(t)
  end

  -- Wait: a child closure emits bytecodes in child FuncState, NOT outer FuncState!
  -- To emit >33,500 bytecodes in the SAME FuncState while keeping freereg small,
  -- chain sequential statements before f(...), OR inside the RHS of `and`/`or` use
  -- `(t[1] + t[1] + ...)`! Each `+ t[1]` emits TGETB + ADDVV (2 bytecodes) in the
  -- SAME FuncState and frees its temp register immediately!
  local function make_inline_sum(n_terms)
    local parts = { "t[1]" }
    for i = 1, n_terms do
      parts[i + 1] = "t[1]"
    end
    return table.concat(parts, "+")
  end

  -- (a) Wide backward & forward jump list inside parse_args -> expr_tonextreg -> expr_toreg:
  -- Each `+ t[1]` emits 2 BC instructions (BC_TGETB + BC_ADDVV). 17,000 terms = >34,000 BC
  -- instructions between LHS `(a == 1)` (pc ~ 22) and RHS `(b == 2)` (pc ~ 34,030), so:
  --   * jmp_append links e2.f (~34,030) BACKWARDS to e1.f (~22) across -34,008 insns;
  --   * jmp_patchval patches e1.f (~22) FORWARDS to jfalse (~34,035) across +34,013 insns!
  local big_sum = make_inline_sum(17000)
  local src_wide_call = table.concat({
    "local t, id = ...; ",
    "return function(a, b, c) ",
    "  local r1, r2, r3, r4, r5 = 1, 2, 3, 4, 5; ", -- push reg target to ~8 like STARVEJIT-TJ
    "  local res = id((a == 1) and ((", big_sum, ") == 17001 and (b == 2)) or c); ",
    "  return res, r1 + r5 ",
    "end"
  })
  local chunk_wide = assert(loadstring_fn(src_wide_call, "tj_wide_parse_args"))
  local fn_wide = chunk_wide({ 1 }, function(v) return v end)
  local v1, s1 = fn_wide(1, 2, "fallback")
  assert(v1 == true and s1 == 6)
  local v2, _ = fn_wide(0, 2, "fallback")
  assert(v2 == "fallback")
  local v3, _ = fn_wide(1, 9, "fallback")
  assert(v3 == "fallback")
  local v4, _ = fn_wide(0, 9, false)
  assert(v4 == false)

  -- (b) Value-producing BC_ISTC / BC_ISFC + NO_REG constant branches + `not (...)` jmp_dropval
  -- across >33,500 bytecodes in the same FuncState:
  local src_wide_val = table.concat({
    "local t, id = ...; ",
    "return function(a, b) ",
    "  local v_or = id(a or ((", big_sum, ") == 17001 and b)); ",
    "  local v_not = id(not (false and (", big_sum, ") == 0) and b); ",
    "  return v_or, v_not ",
    "end"
  })
  local fn_val = assert(loadstring_fn(src_wide_val, "tj_wide_istc_dropval"))({ 1 }, function(v) return v end)
  local o1, n1 = fn_val("kept", "rhs")
  assert(o1 == "kept" and n1 == "rhs")
  local o2, n2 = fn_val(false, "rhs2")
  assert(o2 == "rhs2" and n2 == "rhs2")
  local o3, n3 = fn_val(nil, false)
  assert(o3 == false and n3 == false)

  -- (c) Exact 16-bit signed BCBIAS_J boundary (~32,768 instructions: 16,382..16,386 * 2 BCs):
  for _, terms in ipairs({ 16380, 16383, 16384, 16385, 16388 }) do
    local bnd_sum = make_inline_sum(terms)
    local expected = terms + 1
    local src_bnd = table.concat({
      "local t, id = ...; ",
      "return function(a, b) ",
      "  return id((a == 1) and ((", bnd_sum, ") == ", tostring(expected), " and (b == 2))) ",
      "end"
    })
    local fn_bnd = assert(loadstring_fn(src_bnd, "tj_boundary_" .. terms))({ 1 }, function(v) return v end)
    assert(fn_bnd(1, 2) == true)
    assert(fn_bnd(0, 2) == false)
    assert(fn_bnd(1, 3) == false)
  end

  -- (d) Wide if / elseif / else escapelist (>34,000 BCs):
  local src_wide_if = table.concat({
    "local t = ...; ",
    "return function(k) ",
    "  local out = 0; ",
    "  if k == 1 then out = (", big_sum, ") ",
    "  elseif k == 2 then out = (", big_sum, ") + 10 ",
    "  else out = -1 end; ",
    "  return out ",
    "end"
  })
  local fn_if = assert(loadstring_fn(src_wide_if, "tj_wide_if"))({ 1 })
  assert(fn_if(1) == 17001)
  assert(fn_if(2) == 17011)
  assert(fn_if(3) == -1)
end

-- 2. STARVEJIT-SJ & STARVEJIT-RS: Stitched / side / multi-root traces interleaved with
--    debug.sethook, debug.setupvalue (immutable->mutable), and collectgarbage.
do
  local function dummy_hook() end

  -- Stitched trace loop + hook toggles & setupvalue across hot iterations
  for _, trig in ipairs({ 56, 57, 58, 59, 115, 116 }) do
    local imm = assert(loadstring_fn("local uv = 7; return function() return uv end"))()
    local acc = 0
    for i = 1, 140 do
      local x = tonumber("ff", 16)
      if i == trig then
        debug.sethook(dummy_hook, "c")
        debug.setupvalue(imm, 1, 42)
        debug.sethook()
      end
      acc = acc + x + imm()
    end
    assert(acc > 0)
  end

  -- Multiple root traces on a single prototype + setupvalue flush + GC cycles
  local function multi_root_proto(mode, n)
    local s = 0
    if mode == 1 then
      for i = 1, n do s = s + i end
    elseif mode == 2 then
      for i = 1, n do s = s + i * 2 end
    else
      for i = 1, n do s = s + i * 3 end
    end
    return s
  end

  for round = 1, 6 do
    local imm = assert(loadstring_fn("local uv = " .. round .. "; return function() return uv end"))()
    assert(multi_root_proto(1, 120) == 7260)
    assert(multi_root_proto(2, 120) == 14520)
    assert(multi_root_proto(3, 120) == 21780)
    collectgarbage("collect")
    debug.setupvalue(imm, 1, round + 100)
    assert(imm() == round + 100)
    assert(multi_root_proto(1, 120) == 7260)
  end
end

-- 3. Cluster 6 (~200k Flush Storm pattern from workshop-3014076942 main_loader):
--    1-char load() reader calling debug.sethook(h, "c") + inner load() + debug.sethook()
--    on every single byte on an empty trace cache.
do
  local payload = string.rep("local a = 1 + 2; ", 120) .. "return 98765"
  local idx = 0
  local len = #payload
  local function hook_probe() end
  local function mini_reader()
    return nil
  end
  local function char_reader()
    idx = idx + 1
    if idx > len then
      return nil
    end
    debug.sethook(hook_probe, "c")
    local f = load(mini_reader, "probe")
    debug.sethook()
    assert(type(f) == "function")
    return string.sub(payload, idx, idx)
  end

  local loaded = assert(load(char_reader, "main_loader"))
  assert(loaded() == 98765)
  assert(idx == len + 1)
end

print("SENTRY_TRACE_PARSE_OK")
