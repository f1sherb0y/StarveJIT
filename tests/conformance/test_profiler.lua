-- StarveJIT Advanced Profiler (SJProf) Conformance & Edge-Case Suite
-- Runs on Linux and Win64, JIT ON and OFF, .lua source and .luac bytecode.

-- 1. FR-4 Stealth & API Presence
assert(_G.jit == nil, "jit global leaked")
assert(package.loaded["jit.profile"] == nil, "package.loaded['jit.profile'] leaked")
assert(package.preload["jit.profile"] == nil, "package.preload['jit.profile'] leaked")
assert(type(starvejit) == "table", "starvejit global missing")
assert(type(starvejit.profiler) == "table", "starvejit.profiler missing")
assert(package.loaded["jit.profiler"] == nil, "package.loaded['jit.profiler'] leaked")
assert(package.preload["jit.profiler"] == nil, "package.preload['jit.profiler'] leaked")

local prof = starvejit.profiler
local req_prof = require("starvejit.profiler")
assert(type(req_prof) == "table" and type(req_prof.start) == "function",
       "require('starvejit.profiler') failed")
assert(req_prof == prof, "starvejit.profiler and require('starvejit.profiler') must return same table")

-- 1b. Pre-init reset MUST NOT deadlock/crash (especially on Win64 CRITICAL_SECTION!)
assert(prof.reset() == true)

local jit_on = starvejit.status()

-- 2. High-res clocks (wall & thread CPU)
local w0 = prof.clock_ns()
local c0 = prof.cpu_ns()
assert(type(w0) == "number" and w0 > 0, "clock_ns invalid")
assert(type(c0) == "number" and c0 >= 0, "cpu_ns invalid")
local spin = 0
for i = 1, 200000 do spin = spin + i * 0.5 end
assert(spin > 0)
local w1 = prof.clock_ns()
local c1 = prof.cpu_ns()
assert(w1 >= w0, "clock_ns went backwards")
assert(c1 >= c0, "cpu_ns went backwards")

-- 3. Pre-start edge cases (safe no-ops, no crash)
prof.reset()
local st0 = prof.status()
assert(st0.active == false, "profiler should start inactive")
prof.pop()
prof.pop()
prof.mark("ignored")
prof.counter("ignored", 1.5)
prof.frame()
local empty_fmt = prof.format_summary(5)
assert(type(empty_fmt) == "string" and empty_fmt:find("StarveJIT Profiler"), "empty format_summary failed")
local empty_stop = prof.stop()
assert(type(empty_stop) == "table" and empty_stop.active == false)

-- 4. Warm up a JIT loop & enter generational GC mode BEFORE start()
local function prewarmed_loop(n)
  local s = 0
  for i = 1, n do s = s + (i % 7) * 0.25 end
  return s
end
assert(prewarmed_loop(5000) > 0)
collectgarbage("collect")

-- 5. Nested zones + self-time subtraction + deep overflow + unbalanced pop + sampling + GC
assert(prof.start({ sample_us = 500, mode = "z", label = "conformance" }) == true)
assert(prof.status().active == true)

local function busy_inner(n)
  local acc = 0
  for i = 1, n do acc = acc + (i * 0.125) - (i % 5) end
  return acc
end

local sink_ring = {}
local function make_short_garbage()
  local keep = 0
  for i = 1, 25000 do
    local t = { a = i, b = i + 1, c = "tmp" }
    sink_ring[(i % 32) + 1] = t
    keep = keep + sink_ring[(i % 32) + 1].a
  end
  return keep
end

for f = 1, 4 do
  prof.push("FrameOuter")
  prof.push("BusyInner")
  assert(busy_inner(600000) ~= 0)
  prof.pop()
  prof.push("ShortGarbage")
  assert(make_short_garbage() > 0)
  prof.pop()
  prof.mark("frame_mark", "detail_text")
  prof.counter("custom_metric", f * 10.5)
  prof.pop()
  prof.frame()
end

-- Verify prewarmed loop runs with zero flushes
assert(prewarmed_loop(200000) > 0)

-- Trigger explicit full GC
collectgarbage("collect")

-- Deep nesting (> SJ_PROF_MAX_DEPTH = 128) must overflow gracefully and rebalance
for d = 1, 150 do prof.push("Deep_" .. (d % 4)) end
for d = 1, 150 do prof.pop() end
-- Unbalanced extra pops must not underflow
prof.pop()
prof.pop()

-- Special characters & very long zone name (>255 bytes)
local long_name = string.rep("LongZone\"\\\n\t", 30)
prof.push(long_name)
prof.pop()

local sum = prof.stop()
assert(prof.status().active == false)
assert(sum.duration_ms > 0, "duration_ms must be > 0")
assert(sum.frame_count == 4, "expected 4 frames, got " .. tostring(sum.frame_count))
assert(sum.frames.count == 4 and sum.frames.max_ms >= sum.frames.p50_ms)
assert(sum.events > 0, "expected recorded events")

-- Zero-flush invariant in mode='z'!
assert(sum.jit.flushes == 0, "mode='z' must NOT flush traces, got flushes=" .. tostring(sum.jit.flushes))

-- Check nested self-time subtraction on FrameOuter vs BusyInner
local zmap = {}
for _, z in ipairs(sum.top_zones) do zmap[z.name] = z end
-- Inspect all zones via summary(50)
local sum50 = prof.summary(50)
for _, z in ipairs(sum50.top_zones) do zmap[z.name] = z end
assert(zmap["FrameOuter"] and zmap["FrameOuter"].calls == 4, "FrameOuter missing or wrong calls")
assert(zmap["BusyInner"] and zmap["BusyInner"].calls == 4, "BusyInner missing or wrong calls")
assert(zmap["FrameOuter"].total_ms >= zmap["BusyInner"].total_ms * 0.95,
       "FrameOuter total_ms should encompass BusyInner")
assert(zmap["FrameOuter"].self_ms < zmap["FrameOuter"].total_ms,
       "FrameOuter self_ms should exclude children")

-- Check GC stats
assert(sum.gc.full_count >= 1, "expected full GC count >= 1, got " .. tostring(sum.gc.full_count))
assert(sum.gc.minor_count >= 1, "expected minor GC count >= 1, got " .. tostring(sum.gc.minor_count))
assert(sum.gc.minor_freed_kb > 0, "expected minor GC to free short-lived garbage")

-- Check samples captured (with 4 x 600k busy loops + 25k allocs, wall > 5ms at 500us)
assert(sum.samples >= 1 or sum.vm_states.total_ticks >= 1,
       "expected profiler samples or async timer ticks")

-- 6. JIT compile, abort, exit, and flush diagnostics (when JIT is ON)
if jit_on then
  prof.start({ sample_us = 0, label = "jit_diag" })
  -- Fresh function to force trace compilation + trace exits
  local fresh_fn = assert(loadstring([[
    local s = 0
    for i = 1, 2000 do
      if i % 3 == 0 then s = s + 1 else s = s + 2 end
    end
    return s
  ]]))
  assert(fresh_fn() > 0)

  -- Fresh function triggering guaranteed JIT abort (STORENN: store with NaN key)
  local abort_fn = assert(loadstring([[
    local n = 0
    for i = 1, 200 do
      local t = {}
      local ok = pcall(function() t[0/0] = 1 end)
      if not ok then n = n + 1 end
    end
    return n
  ]]))
  assert(abort_fn() == 200)

  -- Inlined callee side-exit location resolution test (Bug #5)
  local inlined_callee = assert(loadstring(
    "return function(x)\n" ..
    "  local y = x + 1\n" ..
    "  if x > 100 then\n" ..
    "    return y * 3\n" ..
    "  end\n" ..
    "  return y\n" ..
    "end\n",
    "@scripts/components/inline_target.lua"
  ))()
  local caller_loop = assert(loadstring(
    "local fn = ...\n" ..
    "local s = 0\n" ..
    "for i = 1, 200 do\n" ..
    "  s = s + fn(i)\n" ..
    "end\n" ..
    "return s\n",
    "@scripts/prefabs/caller_loop.lua"
  ))
  assert(caller_loop(inlined_callee) > 0)

  -- Explicit flush
  starvejit.flush()

  local jsum = prof.stop()
  assert(jsum.jit.compiles >= 1, "expected JIT compiles >= 1, got " .. tostring(jsum.jit.compiles))
  assert(jsum.jit.aborts >= 1, "expected JIT aborts >= 1, got " .. tostring(jsum.jit.aborts))
  assert(#jsum.top_aborts >= 1 and #jsum.top_aborts[1].reason > 0, "expected top_aborts populated")
  assert(jsum.jit.flushes >= 1, "expected JIT flushes >= 1, got " .. tostring(jsum.jit.flushes))
  assert(jsum.jit.total_exits >= 1, "expected JIT trace exits >= 1")
  assert(#jsum.top_texits >= 1, "expected top_texits populated")
  local found_inlined_exit = false
  for _, te in ipairs(prof.summary(50).top_texits) do
    if te.loc and te.loc:find("inline_target.lua", 1, true) then
      found_inlined_exit = true
      break
    end
  end
  assert(found_inlined_exit, "expected top_texits to resolve inlined callee scripts/components/inline_target.lua")

  -- Regression: trace exits inside FRAME_CONT (__add metamethod), FRAME_VARG (vararg),
  -- long kleiloadlua mod path (>120 chars without '@'), and segment-boundary my_mods/ check
  prof.start({ sample_us = 0, label = "exit_frames" })
  local long_mod_path = "/mnt/data/SteamLibrary/steamapps/common/Don't Starve Together/mods/workshop-3743015430/scripts/components/very_long_component_name_regression.lua"
  assert(#long_mod_path > 120)
  local long_mod_fn = assert(loadstring(
    "return function(n)\n  local s = 0\n  for i = 1, n do\n    if i > 100 then s = s + 2 else s = s + 1 end\n  end\n  return s\nend\n",
    long_mod_path
  ))()
  local fake_mod_fn = assert(loadstring(
    "return function(n)\n  local s = 0\n  for i = 1, n do\n    if i > 100 then s = s + 2 else s = s + 1 end\n  end\n  return s\nend\n",
    "@/home/user/my_mods/not_a_dst_mod.lua"
  ))()
  local varg_fn = assert(loadstring(
    "return function(a, ...)\n  local b = ...\n  if a > 100 then return a + (b or 0) * 3 end\n  return a + (b or 0)\nend\n",
    "@scripts/components/varg_exit_target.lua"
  ))()
  local mm_mt = {
    __add = assert(loadstring(
      "return function(a, b)\n  local v = a.v + b.v\n  if v > 120 then return { v = v * 2 } end\n  return { v = v }\nend\n",
      "@scripts/components/mm_add_target.lua"
    ))()
  }
  assert(long_mod_fn(200) > 0)
  assert(fake_mod_fn(200) > 0)
  local vs = 0
  for i = 1, 200 do vs = vs + varg_fn(i, i + 1) end
  assert(vs > 0)
  local ms = 0
  for i = 1, 200 do
    local r = setmetatable({ v = i }, mm_mt) + setmetatable({ v = 10 }, mm_mt)
    ms = ms + r.v
  end
  assert(ms > 0)
  local esum2 = prof.stop()
  local saw_long_mod, saw_fake_ok, saw_varg_exit, saw_mm_exit = false, true, false, false
  for _, te in ipairs(prof.summary(50).top_texits) do
    if te.loc then
      if te.loc:find("^mods/workshop%-3743015430/") then saw_long_mod = true end
      if te.loc:find("^mods/not_a_dst_mod%.lua") then saw_fake_ok = false end
      if te.loc:find("varg_exit_target.lua", 1, true) then saw_varg_exit = true end
      if te.loc:find("mm_add_target.lua", 1, true) then saw_mm_exit = true end
    end
  end
  assert(esum2.jit.total_exits >= 1)
  assert(saw_long_mod, "long kleiloadlua mod path (>120 chars) must keep mods/workshop-* prefix")
  assert(saw_fake_ok, "my_mods/ path must NOT be falsely truncated to mods/")
  assert(saw_varg_exit, "expected FRAME_VARG trace exit resolved to varg_exit_target.lua")
  assert(saw_mm_exit, "expected FRAME_CONT __add trace exit resolved to mm_add_target.lua")
end

-- 7. Ring buffer wraparound & non-ring bounded capacity + error handling
prof.start({ sample_us = 0, max_events = 32, ring = true, vm = false })
for i = 1, 100 do
  prof.push("RingZ")
  prof.pop()
end
local rsum = prof.stop()
assert(rsum.events == 32, "ring buffer should hold 32 events, got " .. tostring(rsum.events))
assert(rsum.dropped_events >= 68, "ring buffer should track overwritten events, got " .. tostring(rsum.dropped_events))

prof.start({ sample_us = 0, max_events = 32, ring = false, vm = false })
for i = 1, 100 do
  prof.push("CapZ")
  prof.pop()
end
local csum = prof.stop()
assert(csum.events == 32, "bounded buffer should hold 32 events, got " .. tostring(csum.events))
assert(csum.dropped_events == 68, "bounded buffer should drop 68 events, got " .. tostring(csum.dropped_events))

-- Invalid dump path returns (nil, err) cleanly without crashing
local ok_bad, err_bad = prof.dump("/nonexistent_sjprof_dir_xyz/out.sjprof")
assert(ok_bad == nil and type(err_bad) == "string", "invalid dump path should fail cleanly")

-- 8. Sampling mode 'f' and 'l' + live dump while active + reset
prof.start({ sample_us = 1000, mode = "f", label = "mode_f" })
assert(busy_inner(200000) ~= 0)
local ok_f = prof.stop()
assert(type(ok_f) == "table" and ok_f.active == false)

prof.start({ sample_us = 1000, mode = "l", label = "mode_l" })
assert(busy_inner(200000) ~= 0)
local ok_l = prof.stop()
assert(type(ok_l) == "table" and ok_l.active == false)

-- Dump directly to .json and .sjprof if TMPDIR/scratch is writable
local tmp_base = os.getenv("TMPDIR") or "/mnt/data/tmp_starvejit"
if tmp_base and #tmp_base > 0 then
  prof.start({ sample_us = 500, label = "io_check" })
  prof.push("Quote\"Back\\Slash\nTab\tZone")
  assert(busy_inner(100000) ~= 0)
  prof.pop()
  prof.frame()
  local json_path = tmp_base .. "/sjprof_conformance_test.json"
  local bin_path  = tmp_base .. "/sjprof_conformance_test.sjprof"
  -- Live dump while active!
  local lok, lerr = prof.dump(json_path)
  if lok then
    local f = io.open(json_path, "rb")
    if f then
      local content = f:read("*a")
      f:close()
      assert(content:find('"traceEvents"'), "direct JSON missing traceEvents")
      assert(content:find('Quote\\"Back\\\\Slash\\nTab\\tZone', 1, true), "JSON escaping broken")
    end
  end
  local sres, serr = prof.stop(bin_path)
  if sres then
    local f = io.open(bin_path, "rb")
    if f then
      local magic = f:read(8)
      f:close()
      assert(magic == "SJPROF01", "invalid .sjprof magic: " .. tostring(magic))
    end
  end
end

-- 10. Automatic frame_zone isolation (pre-frame GC must NOT leak into Frame #1,
--     and nested same-name zone must NOT double-record a frame)
assert(prof.start({ sample_us = 0, zones = true, vm = true, frames = true, frame_zone = "TickFrame" }) == true)
-- Generate GC before TickFrame begins
do
  local pre_ring = {}
  for i = 1, 8000 do
    pre_ring[(i % 32) + 1] = { i, i + 1, i + 2 }
  end
  collectgarbage("collect")
end
prof.push("TickFrame")
prof.push("TickFrame") -- nested depth 1: must NOT trigger frame record on pop
prof.pop()
local s_inner = 0
for i = 1, 2000 do s_inner = s_inner + i end
assert(s_inner > 0)
prof.pop()
local fsum = prof.stop()
assert(fsum.frames.count == 1, "expected exactly 1 depth-0 TickFrame, got " .. tostring(fsum.frames.count))
assert(fsum.frames.gc_avg_ms <= fsum.frames.avg_ms + 0.5,
       string.format("pre-frame GC leaked into Frame #1: gc=%.3fms > wall=%.3fms",
                     fsum.frames.gc_avg_ms, fsum.frames.avg_ms))

-- 11. Empty capture edge case (start immediately followed by stop)
assert(prof.start({ sample_us = 0, zones = true, vm = true, frames = true }) == true)
local esum = prof.stop()
assert(esum.frames.count == 0)
assert(type(prof.format_summary(esum)) == "string")

-- 12. Regression: ephemeral __index label/frame_zone + GC reclaim (no UAF),
--     option clamping (NaN/Inf/too-small sample_us), recursive zone total_ms,
--     and starvejit.profile interop
do
  local uaf_opts = setmetatable({}, {
    __index = function(_, k)
      if k == "label" then
        return "UAF_LABEL_" .. tostring(12345) .. string.rep("A", 20)
      elseif k == "frame_zone" then
        collectgarbage("collect")
        collectgarbage("collect")
        local trash = {}
        for i = 1, 2000 do trash[i] = string.rep("Z", 40) .. tostring(i) end
        return "RecFrame"
      elseif k == "sample_us" then
        return 50
      elseif k == "max_events" then
        return math.huge
      elseif k == "min_zone_ns" then
        return 0/0
      end
    end
  })
  assert(prof.start(uaf_opts) == true)
  local st_clamp = prof.status()
  assert(st_clamp.sample_us == 100, "sample_us < 100 must clamp to 100, got " .. tostring(st_clamp.sample_us))
  -- Recursive zone: total_ms must NOT double-count inclusive time!
  prof.push("RecZone")
  local t0 = prof.clock_ns()
  local acc = 0
  for i = 1, 50000 do acc = acc + i end
  prof.push("RecZone")
  for i = 1, 200000 do acc = acc + i end
  prof.pop()
  prof.pop()
  local outer_ms = (prof.clock_ns() - t0) / 1e6
  assert(acc > 0)
  -- Live summary & format_summary while active + bounds clamping (Bug #7)
  local lsum = prof.summary(20)
  assert(lsum.active == true and lsum.duration_ms >= 0)
  assert(type(lsum.coarse_cpu) == "boolean", "summary.coarse_cpu must be boolean")
  if lsum.top_zones and lsum.top_zones[1] then
    if lsum.coarse_cpu then
      assert(lsum.top_zones[1].cpu_ms == nil and lsum.top_zones[1].self_cpu_ms == nil,
             "coarse_cpu summary top_zones must omit per-zone cpu_ms")
    else
      assert(type(lsum.top_zones[1].cpu_ms) == "number", "high-res summary top_zones must have numeric cpu_ms")
    end
  end
  assert(starvejit[123] == nil and starvejit.nonexistent_field == nil)
  assert(type(prof.format_summary(5)) == "string")
  assert(type(prof.format_summary(-5)) == "string")
  assert(type(prof.format_summary(0)) == "string")
  assert(type(prof.format_summary(0.5)) == "string")
  assert(type(prof.format_summary(999999)) == "string")
  assert(type(prof.format_summary(2^32 + 5)) == "string")
  assert(type(prof.format_summary(math.huge)) == "string")
  assert(type(prof.format_summary(-math.huge)) == "string")
  assert(type(prof.format_summary(0/0)) == "string")
  assert(type(prof.format_summary(lsum, -10)) == "string")
  assert(type(prof.summary(-5)) == "table")
  assert(type(prof.summary(0)) == "table")
  assert(type(prof.summary(0.5)) == "table")
  assert(type(prof.summary(999999)) == "table")
  assert(type(prof.summary(2^32 + 5)) == "table")
  assert(type(prof.summary(math.huge)) == "table")
  assert(type(prof.summary(0/0)) == "table")
  local rsum2 = prof.stop()
  assert(rsum2.label == "UAF_LABEL_12345" .. string.rep("A", 20),
         "label corrupted by GC UAF: " .. tostring(rsum2.label))
  local rz = nil
  for _, z in ipairs(prof.summary(50).top_zones) do
    if z.name == "RecZone" then rz = z break end
  end
  assert(rz and rz.calls == 2, "RecZone calls should be 2")
  assert(rz.total_ms <= outer_ms * 1.5 + 1.0,
         string.format("RecZone double-counted total_ms=%.3f vs outer=%.3f", rz.total_ms, outer_ms))

  -- Interop with built-in starvejit.profile
  local jprof = require("starvejit.profile")
  prof.start({ sample_us = 500 })
  jprof.start("i1", function() end)
  local x = 0; for i = 1, 100000 do x = x + i end
  assert(x > 0)
  jprof.stop()
  prof.stop()
  -- Subsequent starvejit.profile run must work cleanly after profiler stops
  jprof.start("i1", function() end)
  for i = 1, 100000 do x = x + i end
  jprof.stop()
end

assert(prof.reset() == true)
assert(prof.status().has_data == false)

print("CONFORMANCE_PROFILER_OK")
