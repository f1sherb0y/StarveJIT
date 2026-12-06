-- Realistic DST-megabase Generational GC Benchmark
-- Models a persistent 20,000-entity live world graph (~150-220 MB Lua heap)
-- with 1,000 simulated 30 Hz server ticks allocating short-lived temporaries
-- (Vector3, event tables, closures, short strings) plus occasional old->young writes.

local clock = os.clock
local format = string.format
local setmetatable = setmetatable
local collectgarbage = collectgarbage

local Vec3MT = {}
Vec3MT.__index = Vec3MT
function Vec3MT:DistSq(other)
  local dx = self.x - other.x
  local dy = self.y - other.y
  local dz = self.z - other.z
  return dx * dx + dy * dy + dz * dz
end
local function Vector3(x, y, z)
  return setmetatable({ x = x, y = y, z = z }, Vec3MT)
end

local EntityMT = {}
EntityMT.__index = EntityMT

local CompMT = {}
CompMT.__index = CompMT

-- 1. Build persistent 20,000-entity live world graph (~180 MB Lua heap)
local NUM_ENTS = 20000
local world = {
  ents = {},
  prefabs = {},
  spatial = {},
  weak_cache = setmetatable({}, { __mode = "v" }),
}

local prefab_names = {
  "evergreen", "sapling", "grass", "berrybush", "beefalo",
  "pigman", "hound", "spider", "chester", "firepit",
  "icebox", "treasurechest", "wall_stone", "birdcage", "farm_plant",
  "lureplant", "tallbird", "tentacle", "merm", "bunnyman",
}

local t_build0 = clock()
for i = 1, NUM_ENTS do
  local pname = prefab_names[(i % #prefab_names) + 1]
  local gx = (i * 17) % 200
  local gz = (i * 31) % 200
  local cell_key = gx * 256 + gz

  local comps = {}
  -- Each entity holds ~10 persistent component tables + closures + strings + subtables
  for c = 1, 10 do
    local state_val = i * 13 + c
    local comp = setmetatable({
      name = pname .. "_comp_" .. c,
      enabled = (c % 2 == 0),
      timer = c * 0.5,
      config = { a = state_val, b = state_val + 1, c = state_val + 2, d = pname },
      history = { state_val, state_val + 1, state_val + 2, state_val + 3,
                  state_val + 4, state_val + 5, state_val + 6, state_val + 7 },
      onupdate = function(dt)
        state_val = state_val + dt
        return state_val
      end,
    }, CompMT)
    comps[c] = comp
  end

  local listeners = {
    onattacked = { function(inst, data) return inst.guid + (data and data.dmg or 0) end },
    onremove   = { function(inst) return inst.guid end },
    locomote   = { function(inst) return inst.pos.x end },
  }

  local ent = setmetatable({
    guid = i,
    prefab = pname,
    uid_str = "ent_" .. i .. "_" .. pname,
    pos = Vector3(gx * 4.0, 0.0, gz * 4.0),
    tags = { [pname] = true, ["entity"] = true, ["cell_" .. (cell_key % 64)] = true },
    components = comps,
    event_listeners = listeners,
    inventory = { slots = { {}, {}, {}, {} }, active = nil },
    brain_state = { target = nil, last_pos = nil, last_tag = nil },
    neighbors = {},
  }, EntityMT)

  world.ents[i] = ent
  local bucket = world.spatial[cell_key]
  if not bucket then
    bucket = {}
    world.spatial[cell_key] = bucket
  end
  bucket[#bucket + 1] = ent
end

-- Wire persistent cross-entity references (realistic graph connectivity)
for i = 1, NUM_ENTS do
  local e = world.ents[i]
  e.neighbors[1] = world.ents[(i % NUM_ENTS) + 1]
  e.neighbors[2] = world.ents[((i + 97) % NUM_ENTS) + 1]
  e.neighbors[3] = world.ents[((i + 1993) % NUM_ENTS) + 1]
  if i % 50 == 0 then
    world.weak_cache[i] = e
  end
end

collectgarbage("collect")
local t_build = (clock() - t_build0) * 1000.0
local base_mb = collectgarbage("count") / 1024.0

-- 2. Simulate 1,000 server ticks allocating short-lived temporaries
-- (~600 KB - 1 MB of short-lived garbage per tick + periodic old->young writes)
local NUM_TICKS = 1000
local tick_ms = {}
local peak_kb = collectgarbage("count")
local checksum = 0
local ents = world.ents

local t_sim0 = clock()
for tick = 1, NUM_TICKS do
  local t0 = clock()
  local base_idx = ((tick - 1) * 19) % NUM_ENTS

  -- Allocate 1,000 short-lived Vector3 + event payload + closure + string tuples per tick
  for k = 1, 1000 do
    local idx = ((base_idx + k) % NUM_ENTS) + 1
    local e = ents[idx]

    -- Short-lived Vector3 temporaries
    local v1 = Vector3(e.pos.x + k * 0.1, 0, e.pos.z - k * 0.1)
    local v2 = Vector3(e.neighbors[1].pos.x, 0, e.neighbors[1].pos.z)
    local dsq = v1:DistSq(v2)

    -- Short-lived event table + nested payload
    local ev = {
      name = "tick_update",
      inst = e,
      tick = tick,
      dist = dsq,
      payload = { x = v1.x, z = v1.z, seq = k },
    }

    -- Short-lived closure capturing temporaries
    local cb = function()
      return ev.dist + ev.payload.seq
    end
    checksum = checksum + cb()

    -- Short-lived serialized/formatted strings (DataDumper/HUD/net-sync style)
    if k % 4 == 0 then
      local s = "tick=" .. tick .. ":ent=" .. e.guid .. ":x=" .. k
      checksum = checksum + #s
    end

    -- Occasional old->young mutation (exercises write barriers!)
    if k % 60 == 0 then
      e.brain_state.last_pos = Vector3(v1.x, 0, v1.z)
      e.brain_state.last_tag = "seen_" .. tick .. "_" .. k
      world.weak_cache[NUM_ENTS + k] = { transient = tick, id = k }
    end
  end

  local kb = collectgarbage("count")
  if kb > peak_kb then peak_kb = kb end
  tick_ms[tick] = (clock() - t0) * 1000.0
end
local total_sim_ms = (clock() - t_sim0) * 1000.0

-- Verify live world graph integrity
local verified = 0
for i = 1, NUM_ENTS, 100 do
  local e = ents[i]
  assert(e.guid == i and e.components[10] ~= nil and e.neighbors[3] ~= nil)
  verified = verified + 1
end
assert(verified == NUM_ENTS / 100)
assert(checksum > 0)

-- Sort tick times for percentile calculation
table.sort(tick_ms)
local function pct(p)
  local idx = math.floor(#tick_ms * p)
  if idx < 1 then idx = 1 end
  if idx > #tick_ms then idx = #tick_ms end
  return tick_ms[idx]
end

local post_sim_mb = collectgarbage("count") / 1024.0
collectgarbage("collect")
local final_mb = collectgarbage("count") / 1024.0

print(format("MEGABASE_GC_BENCH: ents=%d ticks=%d build_ms=%.1f", NUM_ENTS, NUM_TICKS, t_build))
print(format("  base_heap=%.2f MB  peak_heap=%.2f MB (+%.2f MB)  post_sim=%.2f MB  final_heap=%.2f MB",
  base_mb, peak_kb / 1024.0, peak_kb / 1024.0 - base_mb, post_sim_mb, final_mb))
print(format("  total_sim_ms=%.2f ms  mean=%.3f ms  p50=%.3f ms  p95=%.3f ms  p99=%.3f ms  max=%.3f ms",
  total_sim_ms, total_sim_ms / NUM_TICKS, pct(0.50), pct(0.95), pct(0.99), tick_ms[#tick_ms]))
