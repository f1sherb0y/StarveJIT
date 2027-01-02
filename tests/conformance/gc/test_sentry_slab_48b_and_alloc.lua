-- Regression suite for Sentry Track 4 (Carbon-VM-Slab-GC-Alloc):
--   1. STARVEJIT-1DG / STARVEJIT-1F0: 48-byte sj_slab.bins[4] multi-type churn
--      (TValue[6], Node[2], GCupval, 1-upvalue GCfuncL, 23-byte strings), open/close
--      upvalue transitions during incremental sweep/generational GC, and
--      sj_slab_trim exhausted-bump chunk release & refill cycles.
--   2. Shaped-table lj_tab_reasize / BC_TSETM unshape-before-hmask bug:
--      converging a TNEW site to SJShape (t->hmask == 0) and invoking BC_TSETM
--      with >0 multi-returns across interpreter, Tier-1 MJIT, and Tier-2 JIT.
--   3. STARVEJIT-15W: narr=506 (asize=507 -> 4056B / 4064B dlmalloc chunk)
--      prev_foot boundary (506.0 = 0x407fa00000000000) + adjacent >1600B chunk
--      coalescing across table growth, shrink, and full GC cycles.

-- 1. Shaped-table BC_TSETM / lj_tab_reasize regression (crashed before fix!).
do
  local function opt_varargs(emit, a, b, c, d)
    if emit then
      return a, b, c, d
    end
  end

  -- Single TNEW PC: first 4 calls emit 0 trailing varargs so the site converges
  -- to sj_tab_new_shaped (sj_tab_is_shaped(t) == true, t->hmask == 0, nkeys == 2
  -- -> 48-byte Node[2] on unshape). Subsequent calls emit 4 trailing values via
  -- BC_TSETM, invoking lj_tab_reasize on a live shaped table!
  local function make_record_with_tail(emit, x)
    return {
      alpha = x,
      beta = x * 3,
      opt_varargs(emit, x + 10, x + 20, x + 30, x + 40)
    }
  end

  for i = 1, 4 do
    local t = make_record_with_tail(false, i)
    assert(t.alpha == i and t.beta == i * 3 and t[1] == nil)
  end
  -- The first nonempty tail arrives after four shape votes when enabled.
  do
    local t5 = make_record_with_tail(true, 5)
    assert(t5.alpha == 5 and t5.beta == 15)
    assert(t5[1] == 15 and t5[2] == 25 and t5[3] == 35 and t5[4] == 45 and #t5 == 4)
  end

  for i = 1, 250 do
    local emit = (i % 2 == 1)
    local t = make_record_with_tail(emit, i)
    assert(t.alpha == i and t.beta == i * 3)
    if emit then
      assert(t[1] == i + 10 and t[2] == i + 20 and t[3] == i + 30 and t[4] == i + 40)
      assert(#t == 4)
    else
      assert(t[1] == nil and #t == 0)
    end
  end

  -- Also test a 6-key table (Node[8] on unshape)
  -- transitioning into BC_TSETM + array growth.
  local function make_wide_shaped_tail(emit, x)
    return {
      k1 = x, k2 = x + 1, k3 = x + 2,
      k4 = x + 3, k5 = x + 4, k6 = x + 5,
      opt_varargs(emit, x * 10, x * 20, x * 30, x * 40)
    }
  end

  for i = 1, 4 do
    local t = make_wide_shaped_tail(false, i)
    assert(t.k1 == i and t.k6 == i + 5 and #t == 0)
  end
  for i = 5, 160 do
    local t = make_wide_shaped_tail(true, i)
    assert(t.k1 == i and t.k6 == i + 5)
    assert(t[1] == i * 10 and t[4] == i * 40 and #t == 4)
  end
end

-- 2. STARVEJIT-1DG / STARVEJIT-1F0: 48-byte sj_slab.bins[4] intensive multi-type
--    allocation, incremental sweep + open-upvalue close, and sj_slab_trim refill.
do
  local function make_imm_fn1(v)
    -- 1-upvalue preclosed GCfuncL (48B) + closed GCupval (48B)
    return function(d) return v + d end
  end

  local function make_mut_fn1(init)
    -- 1-upvalue mutable GCfuncL (48B) + open->closed GCupval (48B)
    local st = init
    local function step(d)
      st = st + d
      return st
    end
    return step
  end

  -- Allocate >5,000 mixed 48-byte slab objects across multiple 64 KB chunks so
  -- sj_slab_trim exercises multi-chunk sorting, exhausted-bump cleanup, and chunk release.
  for wave = 1, 4 do
    local survivors = {}
    local transient = {}
    for i = 1, 3200 do
      local mod = i % 5
      local item
      if mod == 0 then
        -- Separated Node[2] (48B): array-colocated table + 2 hash keys.
        local t = { i, i + 1 }
        t.h1 = i * 2
        t.h2 = i * 3
        item = t
      elseif mod == 1 then
        -- 1-upvalue immutable closure (48B GCfuncL + 48B GCupval).
        item = make_imm_fn1(i)
      elseif mod == 2 then
        -- 1-upvalue mutable closure (48B GCfuncL + 48B open->closed GCupval).
        local fn = make_mut_fn1(i)
        assert(fn(5) == i + 5)
        item = fn
      elseif mod == 3 then
        -- GCstr is 24B. The 23-byte payload plus terminator fills 48B.
        item = string.format("slab48_%02d_item_%08d", wave, i)
      else
        -- Shaped 2-key table unshaped into 48B Node[2] via integer key.
        local t = {}
        t.a = i
        t.b = i + 7
        t[1] = i + 14
        item = t
      end

      transient[i] = item
      if i % 37 == 0 then
        survivors[#survivors + 1] = { idx = i, kind = mod, val = item }
      end
      if i % 250 == 0 then
        collectgarbage("step", 32)
      end
    end

    -- Release >97% of 48B objects and run full GC (triggers sj_slab_trim).
    transient = nil
    collectgarbage("collect")
    collectgarbage("collect")

    -- Verify every surviving 48B object across trimmed chunks is uncorrupted,
    -- while refilling bins[4] with fresh 48B allocations.
    for s = 1, #survivors do
      local ent = survivors[s]
      local idx, kind, v = ent.idx, ent.kind, ent.val
      if kind == 0 then
        assert(v[1] == idx and v.h1 == idx * 2 and v.h2 == idx * 3)
      elseif kind == 1 then
        assert(v(10) == idx + 10)
      elseif kind == 2 then
        assert(v(1) == idx + 6)
      elseif kind == 3 then
        assert(v == string.format("slab48_%02d_item_%08d", wave, idx))
      else
        assert(v.a == idx and v.b == idx + 7 and v[1] == idx + 14)
      end
      -- Interleave fresh 48B Node[2] allocation popping from trimmed freelist.
      local fresh = { s }
      fresh.x = s + 1
      fresh.y = s + 2
      assert(fresh[1] == s and fresh.x == s + 1 and fresh.y == s + 2)
    end
  end
end

-- 3. STARVEJIT-15W: narr=506 (asize=507 -> 4056B request / 4064B dlmalloc chunk)
--    prev_foot == 506.0 (0x407fa00000000000) boundary + dlmalloc coalescing stress.
do
  local ring = {}
  local source = {}
  for k = 1, 506 do source[k] = k * 1.0 end
  for round = 1, 40 do
    -- BC_TSETM requests exactly 507 slots, including the unused index zero.
    local arr = { unpack(source, 1, 506) }
    assert(#arr == 506 and arr[506] == 506.0)

    -- Allocate adjacent >1600B hash and array tables in dlmalloc.
    local big_hash = {}
    for k = 1, 96 do
      big_hash["bh_" .. k] = k + round
    end
    local big_arr = {}
    for k = 1, 300 do
      big_arr[k] = k * 2.0
    end

    -- Exercise boundary mutations at 506 / 507 (grow + table.remove back to 506).
    if round % 3 == 0 then
      table.insert(arr, 0.0)
      assert(#arr == 507 and arr[507] == 0.0 and arr[506] == 506.0)
      assert(table.remove(arr) == 0.0)
      assert(#arr == 506 and arr[506] == 506.0)
    elseif round % 3 == 1 then
      -- A dense prefix of four selects a 5-slot array on rehash.
      for k = 5, 300 do big_arr[k] = nil end
      big_arr.force_rehash = round
      assert(big_arr[4] == 8.0 and big_arr.force_rehash == round)
    end

    local slot = (round % 7) + 1
    ring[slot] = { a = arr, h = big_hash, b = big_arr, r = round }
    if round % 4 == 0 then
      collectgarbage("step", 128)
    end
    if round % 10 == 0 then
      collectgarbage("collect")
    end
  end

  collectgarbage("collect")
  for s = 1, #ring do
    local e = ring[s]
    if e then
      assert(e.a[506] == 506.0 and e.h.bh_96 == 96 + e.r)
    end
  end
  ring = nil
  collectgarbage("collect")
end

print("SENTRY_SLAB_48B_AND_ALLOC_OK")
