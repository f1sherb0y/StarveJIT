-- Conformance & GC stress suite for:
--  1. Spawn hot-path 0-iteration pairs({}) / ipairs({}) + later non-empty transitions.
--  2. Mutable-upvalue BC_FNEW closure constructors under Tier-1 / Tier-2 & GC churn.
--  3. Multi-wave dirty old-table write-barrier grayagain & remset pressure.

-- 1. Empty pairs({}) / ipairs({}) in hot spawn-like functions, followed by non-empty calls.
do
  local empty_tbl = {}
  local function spawn_entity(guid, post_fns, list_fns)
    local inst = { guid = guid, components = {} }
    for k, fn in pairs(post_fns) do
      fn(inst, k)
    end
    for idx, fn in ipairs(list_fns) do
      fn(inst, idx)
    end
    return inst
  end

  local sum = 0
  for i = 1, 500 do
    local e = spawn_entity(i, empty_tbl, empty_tbl)
    sum = sum + e.guid
  end
  assert(sum == 500 * 501 / 2)

  local post = {
    health = function(inst, k) inst.components[k] = 100 end,
    combat = function(inst, k) inst.components[k] = 25 end,
  }
  local list = {
    function(inst, idx) inst.guid = inst.guid + idx end,
    function(inst, idx) inst.guid = inst.guid + idx * 10 end,
  }
  for i = 1, 150 do
    local e = spawn_entity(i, post, list)
    assert(e.components.health == 100 and e.components.combat == 25)
    assert(e.guid == i + 21)
  end
end

-- 2. Replica-like constructor with mutable captured local upvalues (BC_FNEW + BC_UCLO).
do
  local function make_replica(seed)
    local stacksize = seed
    local function set_stack(v)
      stacksize = v
      return stacksize
    end
    local function get_stack()
      return stacksize
    end
    set_stack(seed + 3)
    return get_stack, set_stack
  end

  local total = 0
  for i = 1, 300 do
    local g, s = make_replica(i)
    assert(g() == i + 3)
    assert(s(i * 2) == i * 2)
    total = total + g()
  end
  assert(total == 300 * 301)
end

-- 3. Large old-generation remset + grayagain dirtying waves under incremental GC steps.
do
  local old_ents = {}
  for i = 1, 18000 do
    old_ents[i] = i
  end
  local dirty_tabs = {}
  for i = 1, 1200 do
    dirty_tabs[i] = { id = i, v = 0 }
  end
  collectgarbage("collect")

  for wave = 1, 8 do
    old_ents[wave] = { wave = wave, tag = "ent_" .. wave }
    for i = 1, #dirty_tabs do
      dirty_tabs[i].child = { w = wave, idx = i }
    end
    for j = 1, 2000 do
      local tmp = { j, j + 1, j + 2 }
      if j % 200 == 0 then
        collectgarbage("step", 16)
      end
      assert(tmp[1] == j)
    end
    collectgarbage("step", 32)
  end

  collectgarbage("collect")
  for wave = 1, 8 do
    assert(old_ents[wave].wave == wave)
  end
  for i = 1, #dirty_tabs do
    assert(dirty_tabs[i].child.w == 8 and dirty_tabs[i].child.idx == i)
  end
end

print("GC_SOFT_SUBSTEP_OK")
