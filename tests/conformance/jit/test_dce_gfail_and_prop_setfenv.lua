-- Conformance & Regression Suite for Closure Bugs CL-1 & CL-3:
--   1. CL-1(a): Shaped & hashed `rec_idx_key` (plus small-table `pairs()` unroll)
--      polymorphic closure + `lj_opt_dce` + `lj_opt_loop` `LJ_TRERR_GFAIL` unroll.
--   2. CL-1(b): Monomorphic dead `BC_FNEW` (`sj_func_newL_imm`) + `lj_opt_dce` +
--      `LJ_TRERR_GFAIL` / `LJ_TRERR_TYPEINS` unroll followed by `getcurrf(J)`.
--   3. CL-1(c): Dead `BC_TNEW` (`lj_tab_new_fb_jit`) + `lj_opt_dce` +
--      `LJ_TRERR_GFAIL` unroll followed by `getcurrf(J)`.
--   4. CL-3: `setfenv` & `debug.setfenv` on Property-Proxy `__index` and
--      `__newindex` closures (both monomorphic and polymorphic `PROTO_CLC_POLY`,
--      shaped and unshaped hash tables) across cold interpreter -> Tier-1.5 MJIT
--      (50 iters) -> Tier-2 Trace JIT (500 iters), matching PUC-Rio Lua 5.1.

-- ============================================================================
-- 1. CL-1(a): Shaped & Hashed `rec_idx_key` + `sj_can_unroll_small_itern`
--             Polymorphic Closure + `LJ_TRERR_GFAIL`
-- ============================================================================
do
  local function make_runner(upv)
    return function(entry, n, init_flag)
      local acc = 0
      local flag = init_flag
      for _ = 1, n do
        local v = entry.listener
        if flag then
          acc = acc + upv + v
        end
        flag = not flag
      end
      return acc
    end
  end

  for k = 1, 6 do make_runner(k) end
  local run_a = make_runner(10)
  local run_b = make_runner(20)

  -- Shaped table path (`lj_record.c` shaped `rec_idx_key`)
  local shaped = { listener = 3, other = 4 }
  assert(run_a(shaped, 4, false) == 26)
  assert(run_b(shaped, 1000, false) == 11500)
  assert(run_b(shaped, 1000, true) == 11500)

  -- Hash dictionary table path (>56 keys forces hash table)
  local hashed = {}
  for k = 1, 64 do hashed["k" .. k] = k end
  hashed.listener = 7
  local run_c = make_runner(30)
  assert(run_c(hashed, 1000, false) == 18500)
  assert(run_c(hashed, 1000, true) == 18500)

  -- Inlined small-table `pairs()` unroll inside polymorphic closure + GFAIL
  local function make_small_iter_callee(tag)
    return function(tbl)
      local s = 0
      for _, v in pairs(tbl) do
        s = s + v
      end
      return s + tag
    end
  end
  for k = 1, 6 do make_small_iter_callee(k) end
  local iter_callee = make_small_iter_callee(5)

  local function make_iter_caller(bonus)
    return function(tbl, n)
      local acc = 0
      local flag = true
      for _ = 1, n do
        local r = iter_callee(tbl)
        if flag then
          acc = acc + r
        else
          acc = acc + bonus
        end
        flag = not flag
      end
      return acc
    end
  end
  for k = 1, 6 do make_iter_caller(k) end
  local caller_fn = make_iter_caller(11)
  local small_hash = { [true] = 2, a = 3, b = 4 }
  -- iter_callee(small_hash) == 2 + 3 + 4 + 5 == 14; alternating 14 and 11
  assert(caller_fn(small_hash, 400) == 200 * 14 + 200 * 11)
end

-- ============================================================================
-- 2. CL-1(b): Monomorphic Dead `BC_FNEW` (`sj_func_newL_imm`) + `LJ_TRERR_GFAIL`
-- ============================================================================
do
  local saved_gval = rawget(_G, "_sj_cl1_gval")
  rawset(_G, "_sj_cl1_gval", 10)

  -- Variant A: alternating branch kills dead `BC_FNEW` + `SLOAD #0` on iter 1,
  -- hits `LJ_TRERR_GFAIL` in `lj_opt_loop`, and executes `BC_GGET` (`getcurrf(J)`)
  -- on unrolled iter 2.
  local function make_dead_fnew_gget()
    return function(n)
      local flag = true
      local sum = 0
      for _ = 1, n do
        if flag then
          do
            local dead_fn = function() return 42 end
            local _ = dead_fn
          end
          sum = sum + 1
        else
          sum = sum + _sj_cl1_gval
        end
        flag = not flag
      end
      return sum
    end
  end

  local fn_a = make_dead_fnew_gget()
  assert(fn_a(1000) == 500 * 1 + 500 * 10)

  -- Variant B: zero `PROTO_CLC_POLY`, int->num loop-carried instability triggers
  -- `LJ_TRERR_GFAIL` after DCE eliminated dead `BC_FNEW` & `SLOAD #0`.
  local box = { 1.5 }
  local function dead_fnew_typeins(n)
    local x = 1
    local acc = 0
    for i = 1, n do
      do
        local dead_fn = function() return 42 end
        local _ = dead_fn
      end
      do
        local f2 = function() return 99 end
        if i > 100000 then acc = acc + f2() end
      end
      acc = acc + x
      x = box[1]
    end
    return acc
  end

  for _ = 1, 20 do
    assert(dead_fnew_typeins(100) == 1 + 99 * 1.5)
  end

  rawset(_G, "_sj_cl1_gval", saved_gval)
end

-- ============================================================================
-- 3. CL-1(c): Dead `BC_TNEW` (`lj_tab_new_fb_jit`) + `LJ_TRERR_GFAIL`
-- ============================================================================
do
  local saved_gval = rawget(_G, "_sj_cl1_tnew_g")
  rawset(_G, "_sj_cl1_tnew_g", 13)

  local function make_dead_tnew_runner(upv)
    return function(n, train)
      local flag = true
      local acc = 0
      for i = 1, n do
        if flag then
          do
            -- Train shaped TNEW feedback when `train` is true; when `train` is
            -- false in the hot loop, `BC_TNEW` emits `lj_tab_new_fb_jit(getcurrf(J))`
            -- whose result is completely dead before the loop header snapshot!
            local dead_t = {}
            if train then
              dead_t.a = i
              dead_t.b = i + 1
              acc = acc + dead_t.a
            end
          end
          acc = acc + 2
        else
          acc = acc + upv + _sj_cl1_tnew_g
        end
        flag = not flag
      end
      return acc
    end
  end

  -- Create >= 6 closures so `PROTO_CLC_POLY` is also active for `ah == 0` TNEW
  for k = 1, 6 do
    local warm = make_dead_tnew_runner(k)
    warm(8, true)
  end
  local tnew_fn = make_dead_tnew_runner(7)
  assert(tnew_fn(6, true) == (1 + 2) + 20 + (3 + 2) + 20 + (5 + 2) + 20)
  assert(tnew_fn(1000, false) == 500 * 2 + 500 * (7 + 13))

  -- Also test monomorphic non-zero hbits shaped TNEW (`{ a = i, b = i }` where
  -- stores become dead or table is unused) + GFAIL
  local function mono_dead_tnew(n, train)
    local flag = true
    local acc = 0
    for i = 1, n do
      if flag then
        local t = { a = nil, b = nil }
        if train then
          t.a = i
          acc = acc + t.a
        end
        acc = acc + 3
      else
        acc = acc + _sj_cl1_tnew_g
      end
      flag = not flag
    end
    return acc
  end
  assert(mono_dead_tnew(4, true) == (1 + 3) + 13 + (3 + 3) + 13)
  assert(mono_dead_tnew(1000, false) == 500 * 3 + 500 * 13)

  rawset(_G, "_sj_cl1_tnew_g", saved_gval)
end

-- ============================================================================
-- 4. CL-3: `setfenv` / `debug.setfenv` on Property-Proxy `__index` & `__newindex`
--          Across Cold -> Tier-1.5 MJIT (50 iters) -> Tier-2 Trace JIT (500 iters)
-- ============================================================================
do
  local function run_prop_proxy_setfenv_suite(make_mt_fn, use_shaped_inst)
    local mt = make_mt_fn(100)

    local function new_obj(prop_init)
      if use_shaped_inst then
        return setmetatable({
          _ = {
            prop = { prop_init or 42, function() end },
          },
        }, mt)
      else
        -- Include non-string hash key `[true] = 1` so table is unshaped
        -- (`!sj_tab_is_shaped(t)`), exercising MJIT `SJ_TAB_PROP_PROXY_BIT`!
        return setmetatable({
          [true] = 1,
          _ = {
            [true] = 1,
            prop = { prop_init or 42, function() end },
          },
        }, mt)
      end
    end

    local function read_loop(o, n)
      local s = 0
      for _ = 1, n do
        s = s + o.method_val + o.prop
      end
      return s
    end

    local function write_fresh_loop(objs, n)
      for i = 1, n do
        objs[i].dynamic_field = i
      end
    end

    -- Phase A: Cold interpreter (2 iterations)
    local o_cold = new_obj(5)
    assert(read_loop(o_cold, 2) == 2 * (100 + 5))
    local cold_objs = { new_obj(5), new_obj(5) }
    write_fresh_loop(cold_objs, 2)
    assert(rawget(cold_objs[1], "dynamic_field") == 1)
    assert(rawget(cold_objs[2], "dynamic_field") == 2)

    -- Phase B: Tier-1.5 MJIT (50 outer calls, small inner loop n=4 < hotloop=56
    -- so MJIT compiles `read_loop` & `write_fresh_loop` and arms `SJ_TAB_PROP_PROXY_BIT`
    -- before Tier-2 loop compilation!)
    local o_mjit = new_obj(7)
    for _ = 1, 50 do
      assert(read_loop(o_mjit, 4) == 4 * (100 + 7))
    end
    local mjit_objs = {}
    for k = 1, 50 do
      local batch = { new_obj(7), new_obj(7), new_obj(7), new_obj(7) }
      write_fresh_loop(batch, 4)
      mjit_objs[k] = batch[4]
    end
    assert(rawget(mjit_objs[50], "dynamic_field") == 4)

    -- Mutate environments via `setfenv` right after Tier-1.5 MJIT warmup!
    local mjit_rawset_calls = 0
    local env_mjit = {
      rawget = function(t, k)
        if k == "_" then
          return { method_val = { 700 }, prop = { 17 }, dynamic_field = nil }
        end
        return rawget(t, k)
      end,
      getmetatable = getmetatable,
      rawset = function(t, k, v)
        mjit_rawset_calls = mjit_rawset_calls + 1
        rawset(t, k, v + 10000)
      end,
    }
    setfenv(mt.__index, env_mjit)
    setfenv(mt.__newindex, env_mjit)

    local post_mjit_objs = { new_obj(7), new_obj(7), new_obj(7), new_obj(7) }
    assert(read_loop(post_mjit_objs[1], 4) == 4 * (700 + 17))
    write_fresh_loop(post_mjit_objs, 4)
    assert(mjit_rawset_calls == 4)
    assert(rawget(post_mjit_objs[1], "dynamic_field") == 10001)
    assert(rawget(post_mjit_objs[4], "dynamic_field") == 10004)

    -- Restore `_G` so Tier-2 Trace JIT compiles the `sj_rec_prop_bypass` fast-path!
    setfenv(mt.__index, _G)
    setfenv(mt.__newindex, _G)

    -- Phase C: Tier-2 Trace JIT (500 iterations!)
    local o_t2 = new_obj(9)
    assert(read_loop(o_t2, 500) == 500 * (100 + 9))
    local t2_objs = {}
    for i = 1, 500 do t2_objs[i] = new_obj(9) end
    write_fresh_loop(t2_objs, 500)
    assert(rawget(t2_objs[1], "dynamic_field") == 1)
    assert(rawget(t2_objs[500], "dynamic_field") == 500)

    -- Mutate environments after Tier-2 compilation (override `getmetatable` too,
    -- and test `debug.setfenv` on `__newindex`!)
    local t2_rawset_calls = 0
    local fake_mt = { method_val = 999 }
    local env_t2 = {
      rawget = rawget,
      getmetatable = function(_) return fake_mt end,
      rawset = function(t, k, v)
        t2_rawset_calls = t2_rawset_calls + 1
        rawset(t, k, v + 50000)
      end,
    }
    setfenv(mt.__index, env_t2)
    debug.setfenv(mt.__newindex, env_t2)

    local post_t2_objs = {}
    for i = 1, 500 do post_t2_objs[i] = new_obj(11) end
    -- Immediate first call + full 500-iter re-trace under `env_t2`!
    assert(read_loop(post_t2_objs[1], 500) == 500 * (999 + 11))
    write_fresh_loop(post_t2_objs, 500)
    assert(t2_rawset_calls == 500)
    assert(rawget(post_t2_objs[1], "dynamic_field") == 50001)
    assert(rawget(post_t2_objs[500], "dynamic_field") == 50500)

    -- Restore `_G` again and verify 500 more iterations restore original behavior!
    setfenv(mt.__index, _G)
    setfenv(mt.__newindex, _G)
    local restored_objs = {}
    for i = 1, 500 do restored_objs[i] = new_obj(13) end
    assert(read_loop(restored_objs[1], 500) == 500 * (100 + 13))
    write_fresh_loop(restored_objs, 500)
    assert(t2_rawset_calls == 500)
    assert(rawget(restored_objs[1], "dynamic_field") == 1)
    assert(rawget(restored_objs[500], "dynamic_field") == 500)
  end

  -- 4A. Monomorphic property-proxy closures (`flags < PROTO_CLC_POLY`):
  --     Use `loadstring` so each suite gets a fresh `GCproto` with closure count 1!
  local function make_mono_prop_mt(mval)
    local chunk = assert(loadstring([[
      local mval = ...
      return {
        method_val = mval,
        __index = function(t, k)
          local p = rawget(t, "_")[k]
          if p ~= nil then return p[1] end
          return getmetatable(t)[k]
        end,
        __newindex = function(t, k, v)
          local p = rawget(t, "_")[k]
          if p == nil then
            rawset(t, k, v)
          else
            local old = p[1]
            p[1] = v
            p[2](t, v, old)
          end
        end,
      }
    ]]))
    return chunk(mval)
  end

  run_prop_proxy_setfenv_suite(make_mono_prop_mt, false)
  run_prop_proxy_setfenv_suite(make_mono_prop_mt, true)

  -- 4B. Polymorphic property-proxy closures (`flags >= PROTO_CLC_POLY`):
  local function poly_prop_factory(mval)
    return {
      method_val = mval,
      __index = function(t, k)
        local p = rawget(t, "_")[k]
        if p ~= nil then return p[1] end
        return getmetatable(t)[k]
      end,
      __newindex = function(t, k, v)
        local p = rawget(t, "_")[k]
        if p == nil then
          rawset(t, k, v)
        else
          local old = p[1]
          p[1] = v
          p[2](t, v, old)
        end
      end,
    }
  end
  for k = 1, 8 do poly_prop_factory(k) end

  run_prop_proxy_setfenv_suite(poly_prop_factory, false)
  run_prop_proxy_setfenv_suite(poly_prop_factory, true)
end

print("DCE_GFAIL_AND_PROP_SETFENV_OK")
