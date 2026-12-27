-- Regression suite for Sentry Cluster 3:
-- GC64 / sj_slab / dlmalloc / GCtab / Generational GC memory soundness
-- (STARVEJIT-V5, RJ, G0, T3, 10K, V4, WX, J8, 10R, DB).

-- 1. Non-string collectable tombstone keys (GCtab, GCfunc, coroutine) deleted
--    while JIT trace recording / execution / C-calls are active (!retire) across
--    minor and incremental major GC cycles + slab reuse and sj_slab_trim.
do
  local old_map = {}
  -- Promote old_map into old generation first.
  for i = 1, 64 do
    old_map["seed_" .. i] = i
  end
  collectgarbage("collect")

  local function run_deadkey_churn(round)
    local survivors = {}
    -- Hot loop triggers Tier-1 MJIT & Tier-2 trace recording/execution while
    -- inserting and deleting non-string collectable keys (tables, closures,
    -- coroutines) and running incremental GC steps so gc_traverse_tab hits !retire.
    for i = 1, 400 do
      local k_tab = { id = i, round = round }
      local k_fn = function() return i + round end
      local k_co = coroutine.create(function() return i end)
      old_map[k_tab] = true
      old_map[k_fn] = i
      old_map[k_co] = "live"
      if i % 3 ~= 0 then
        -- Delete collectable keys to leave nil-valued tombstones in old_map.
        old_map[k_tab] = nil
        old_map[k_fn] = nil
        old_map[k_co] = nil
      else
        survivors[#survivors + 1] = k_tab
      end
      if i % 17 == 0 then
        collectgarbage("step", 8)
      end
    end
    -- Allocate fresh tables/closures/strings that reuse freed slab slots and
    -- re-key old_map with primitive values (exercising tombstone key barriers).
    for i = 1, 300 do
      local fresh = { tag = "fresh", idx = i, s = "payload_" .. i }
      old_map[fresh] = true
      if i % 2 == 0 then
        old_map[fresh] = nil
      else
        survivors[#survivors + 1] = fresh
      end
    end
    collectgarbage("step", 64)
    for idx = 1, #survivors do
      local k = survivors[idx]
      assert(type(k) == "table", "corrupted surviving table key")
      assert(old_map[k] == true, "missing surviving table key in old_map")
      old_map[k] = nil
    end
  end

  for r = 1, 12 do
    run_deadkey_churn(r)
    if r % 4 == 0 then
      collectgarbage("collect")
    end
  end
  for i = 1, 64 do
    assert(old_map["seed_" .. i] == i)
  end
end

-- 2. Weak-key, weak-value, and ephemeron-like tables with deleted and expiring
--    collectable keys (tables, closures, coroutines, userdata via newproxy)
--    across incremental GCSseparate and minor GC cycles.
do
  local wk = setmetatable({}, { __mode = "k" })
  local wv = setmetatable({}, { __mode = "v" })
  local wkv = setmetatable({}, { __mode = "kv" })
  local pin_ud = {}

  for round = 1, 10 do
    for i = 1, 250 do
      local kt = { a = i, b = round }
      local vt = { v = i * 2 }
      local ud = newproxy(true)
      getmetatable(ud).__gc = function() end
      wk[kt] = i
      wk[ud] = { tag = i }
      wv["k_" .. i] = vt
      wv[kt] = vt
      wkv[kt] = vt
      if i % 4 == 0 then
        -- Explicit nil deletion before GC clears weak entries.
        wk[kt] = nil
        wv["k_" .. i] = nil
        wkv[kt] = nil
      end
      if i % 25 == 0 then
        pin_ud[#pin_ud + 1] = ud
        collectgarbage("step", 16)
      end
    end
    -- Transition one weak table to strong mid-cycle and back.
    if round == 5 then
      local mt = getmetatable(wv)
      setmetatable(wv, nil)
      collectgarbage("step", 32)
      setmetatable(wv, mt)
    end
    collectgarbage("step", 128)
  end
  pin_ud = nil
  collectgarbage("collect")
  collectgarbage("collect")
  local wk_cnt = 0
  for k, v in pairs(wk) do
    assert(type(k) == "table" or type(k) == "userdata")
    wk_cnt = wk_cnt + 1
  end
  assert(wk_cnt == 0, "expected all dead weak keys cleared, got " .. wk_cnt)
end

-- 3. Multi-chunk sj_slab burst + sj_slab_trim + cross-class chunk recycling
--    (16B cls=0 arrays, 64B cls=6 GCtabs, 80B cls=8 shaped/arrays, 112B..1600B
--    hash-colocated tables, and >1600B dlmalloc arrays shrinking back to slab).
do
  for cycle = 1, 6 do
    local burst = {}
    -- Exceed 2x 64KB chunk trigger in cls=0 (16B), cls=6 (64B), cls=8 (80B),
    -- and cls=11 (112B) so sj_slab_trim trims empty chunks and sorts freelists.
    for i = 1, 9000 do
      local t
      local m = i % 5
      if m == 0 then
        t = {}
      elseif m == 1 then
        t = { x = i }
        t[1] = i -- hash-colo table acquiring 16B cls=0 array part!
      elseif m == 2 then
        t = { i, i + 1 } -- array-colo 80B (cls=8)
      elseif m == 3 then
        t = { a = i, b = i + 1, c = i + 2, d = i + 3 }
      else
        -- Large >200-element dlmalloc array that shrinks back into a small slab array!
        if i <= 300 then
          t = {}
          for j = 1, 260 do t[j] = j end
          for j = 3, 260 do t[j] = nil end
          t[10000] = i -- force rehash + array shrink from 2056B dlmalloc -> 24B slab!
        else
          t = { k = "s_" .. i }
        end
      end
      burst[i] = t
    end
    -- Keep every 97th entry alive across trim so partially-live chunks survive
    -- while 100%-empty chunks are returned and reused across slab classes.
    local kept = {}
    for i = 1, #burst, 97 do
      kept[#kept + 1] = burst[i]
    end
    burst = nil
    collectgarbage("collect")
    for idx = 1, #kept do
      local t = kept[idx]
      assert(type(t) == "table")
    end
  end
  collectgarbage("collect")
end

-- 4. String table + large tmpbuf growth and GC shrink stability.
do
  local strs = {}
  local parts = {}
  for i = 1, 6000 do
    local s = string.format("sentry_slab_str_%d_%d", i, i * 7)
    strs[i] = s
    if i <= 600 then
      parts[i] = s
    end
  end
  local joined = table.concat(parts, ",")
  assert(#joined > 4096)
  strs = nil
  parts = nil
  joined = nil
  collectgarbage("collect")
  collectgarbage("collect")
end

print("SENTRY_GC_SLAB_OK")
