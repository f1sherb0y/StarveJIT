-- Milestone 2 Benchmark: Selective Cold-Trace Eviction vs Global Flush
-- Scenario: 1,500 cold "startup/worldgen" traces + 16 steady-state hot loops
-- under tight maxtrace=500, followed by steady-state gameplay waves with
-- periodic cold UI/mod/event traces.

local jit = rawget(_G, "starvejit") or rawget(_G, "jit")
if not jit then
  local ok, m = pcall(require, "starvejit")
  if ok then jit = m else
    ok, m = pcall(require, "jit")
    if ok then jit = m end
  end
end
local jit_on = (jit ~= nil) and jit.status()

local function make_cold(id)
  return assert(loadstring(string.format([[
    return function(n)
      local s = %d
      for i = 1, n do
        if (i %% 4) == 0 then s = s + i * 2 else s = s + i end
      end
      return s
    end
  ]], id)))()
end

local function make_hot(id)
  return assert(loadstring(string.format([[
    return function(n)
      local s = %d * 0.5
      for i = 1, n do
        s = s + (i * 1.25 - 0.5) / (1.0 + (i %% 17))
      end
      return s
    end
  ]], id)))()
end

local flushes = 0
local hot_compiles = 0
local total_compiles = 0
local hot_funcs = {}
local hot_set = {}
for i = 1, 16 do
  local f = make_hot(i)
  hot_funcs[i] = f
  hot_set[f] = true
end

local cb
if jit_on then
  jit.flush()
  jit.opt.start("maxtrace=500", "hotloop=20", "hotexit=5")
  cb = function(what, tr, func)
    if what == "flush" then
      flushes = flushes + 1
    elseif what == "stop" then
      total_compiles = total_compiles + 1
      if hot_set[func] then
        hot_compiles = hot_compiles + 1
      end
    end
  end
  jit.attach(cb, "trace")
end

local t0 = os.clock()

-- Phase 1: 1,500 cold startup/worldgen traces (retained like DST loaded modules/prefabs)
local retained_cold = {}
local acc = 0
for i = 1, 1500 do
  local f = make_cold(i)
  retained_cold[i] = f
  acc = acc + f(60)
end

local t_startup = os.clock()

local function run_hot_tick(reps, n)
  local s = 0
  for rep = 1, reps do
    for i = 1, 16 do
      s = s + hot_funcs[i](n)
    end
  end
  return s
end

-- Phase 2: Warm up steady-state hot loops
acc = acc + run_hot_tick(20, 1000)
local hot_compiles_warmup = hot_compiles

-- Phase 3: Steady-state gameplay (30 waves: 50 retained cold traces + steady hot loops)
local t_steady0 = os.clock()
for wave = 1, 30 do
  for c = 1, 50 do
    local f = make_cold(3000 + wave * 100 + c)
    retained_cold[#retained_cold + 1] = f
    acc = acc + f(60)
  end
  acc = acc + run_hot_tick(25, 4000)
end
local t_end = os.clock()
assert(#retained_cold == 3000)

if jit_on then
  jit.attach(cb)
end

assert(acc > 0)
print(string.format(
  "total_ms=%.2f startup_ms=%.2f steady_ms=%.2f flushes=%d total_compiles=%d hot_compiles_warmup=%d hot_compiles_final=%d hot_recompiles=%d",
  (t_end - t0) * 1000.0,
  (t_startup - t0) * 1000.0,
  (t_end - t_steady0) * 1000.0,
  flushes,
  total_compiles,
  hot_compiles_warmup,
  hot_compiles,
  hot_compiles - hot_compiles_warmup
))
