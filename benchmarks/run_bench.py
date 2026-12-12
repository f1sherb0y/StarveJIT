#!/usr/bin/env python3
"""StarveJIT Benchmark Suite (PERF-1, PERF-2, PERF-3, VER-1).

Measures speedup vs reference PUC-Rio Lua 5.1 on BOTH .lua source and
luac5.1-compiled .luac bytecode (with JIT ON and -joff interpreter mode).
"""

import os
import statistics
import subprocess
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SJ = os.path.join(ROOT, "bin", "starvejit")
LUA51 = "lua5.1"
LUAC51 = "luac5.1"

BENCHMARKS = {
    "arith_loop": r"""
local s = 0
for i = 1, 20000000 do
  s = s + (i * 3 - 1) % 97
end
assert(s > 900000000)
""",
    "branch_dispatch": r"""
-- One full permutation of the 16 states per block, with three paths.
local sum = 0
for i = 1, 6400000 do
  local state = (i * 7) % 16
  if state < 4 then
    sum = sum + 3
  elseif state < 10 then
    sum = sum - 1
  else
    sum = sum + 2
  end
end
assert(sum == 400000 * (4 * 3 - 6 + 6 * 2))
""",
    "recursion": r"""
local function fib(n)
  if n < 2 then return n end
  return fib(n - 1) + fib(n - 2)
end
assert(fib(30) == 832040)
""",
    "sieve_array": r"""
local N = 50000
local flags = {}
local count = 0
for rep = 1, 25 do
  count = 0
  for i = 1, N do flags[i] = true end
  for i = 2, N do
    if flags[i] then
      count = count + 1
      for k = i + i, N, i do flags[k] = false end
    end
  end
end
assert(count == 5133)
""",
    "dst_entity_tick": r"""
-- Simulates DST entity component update loop (table field access + math)
local ents = {}
for i = 1, 2000 do
  ents[i] = {
    x = i * 0.5, y = 0, z = -i * 0.25,
    vx = (i % 7) - 3, vz = (i % 5) - 2,
    health = 100 + (i % 50),
    regen = 0.01,
  }
end
local total = 0
for tick = 1, 400 do
  for i = 1, 2000 do
    local e = ents[i]
    e.x = e.x + e.vx * 0.033
    e.z = e.z + e.vz * 0.033
    e.health = e.health + e.regen
    local d = math.sqrt(e.x * e.x + e.z * e.z)
    total = total + d
  end
end
assert(total > 0)
""",
    "spectral_norm": r"""
local function A(i, j)
  local ij = i + j - 1
  return 1.0 / (ij * (ij - 1) * 0.5 + i)
end
local function Av(x, y, N)
  for i = 1, N do
    local a = 0
    for j = 1, N do a = a + x[j] * A(i, j) end
    y[i] = a
  end
end
local function Atv(x, y, N)
  for i = 1, N do
    local a = 0
    for j = 1, N do a = a + x[j] * A(j, i) end
    y[i] = a
  end
end
local N = 500
local u, v, t = {}, {}, {}
for i = 1, N do u[i] = 1 end
for i = 1, 8 do
  Av(u, t, N); Atv(t, v, N)
  Av(v, t, N); Atv(t, u, N)
end
local vBv, vv = 0, 0
for i = 1, N do vBv = vBv + u[i] * v[i]; vv = vv + v[i] * v[i] end
assert(math.abs(math.sqrt(vBv / vv) - 1.274224) < 1e-4)
""",
    "vm_in_lua_obf": r"""
-- Pure-Lua VM-in-Lua interpreter loop (FR-3 Category 3 obfuscator workload)
local OP_ADD, OP_SUB, OP_LT, OP_JMP, OP_RET = 1, 2, 3, 4, 5
local code = {
  { OP_LT, 2, 3 },    -- [1] if R2 < R3 then [2] else [3]
  { OP_JMP, 1 },      -- [2] pc=3+1=4
  { OP_JMP, 3 },      -- [3] pc=4+3=7 (OP_RET)
  { OP_ADD, 1, 1, 2 },-- [4]
  { OP_ADD, 2, 2, 4 },-- [5]
  { OP_JMP, -6 },     -- [6] pc=7-6=1
  { OP_RET, 1 },      -- [7]
}
local function run(n)
  local R = { 0, 1, n + 1, 1 }
  local pc = 1
  while true do
    local ins = code[pc]
    pc = pc + 1
    local op = ins[1]
    if op == OP_ADD then
      R[ins[2]] = R[ins[3]] + R[ins[4]]
    elseif op == OP_SUB then
      R[ins[2]] = R[ins[3]] - R[ins[4]]
    elseif op == OP_LT then
      if not (R[ins[2]] < R[ins[3]]) then pc = pc + 1 end
    elseif op == OP_JMP then
      pc = pc + ins[2]
    elseif op == OP_RET then
      return R[ins[2]]
    end
  end
end
local res = run(600000)
assert(res == 180000300000)
""",
}


def measure(cmd, runs=3):
    times = []
    for _ in range(runs):
        t0 = time.perf_counter()
        subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL)
        times.append(time.perf_counter() - t0)
    return statistics.median(times)


def main():
    print("=== StarveJIT Benchmark Suite vs Reference PUC-Rio Lua 5.1 ===")
    header = f"{'Benchmark':<18} {'Lua5.1(ms)':>10} {'SJ.lua(ms)':>10} {'Speedup':>9} {'SJ.luac(ms)':>11} {'Speedup':>9} {'SJ-joff(ms)':>11} {'Interp':>8}"
    print(header)
    print("-" * len(header))

    with tempfile.TemporaryDirectory() as td:
        for name, src in BENCHMARKS.items():
            sp = os.path.join(td, name + ".lua")
            bp = os.path.join(td, name + ".luac")
            open(sp, "w").write(src)
            subprocess.run([LUAC51, "-o", bp, sp], check=True)

            t_l51 = measure([LUA51, sp])
            t_sj_src = measure([SJ, sp])
            t_sj_bc = measure([SJ, bp])
            t_sj_off = measure([SJ, "-joff", bp])

            print(
                f"{name:<18} {t_l51*1000:10.1f} {t_sj_src*1000:10.1f} "
                f"{t_l51/t_sj_src:8.1f}x {t_sj_bc*1000:11.1f} "
                f"{t_l51/t_sj_bc:8.1f}x {t_sj_off*1000:11.1f} "
                f"{t_l51/t_sj_off:7.1f}x"
            )

        # PERF-3: GC frame-pacing microbenchmark (300 frames of table/closure churn)
        gc_src = r"""
local live = {}
for i = 1, 2000 do live[i] = { id = i, x = i * 0.5, z = -i * 0.25, tags = { a = true } } end
local max_ms, sum_ms = 0, 0
for frame = 1, 300 do
  local t0 = os.clock()
  for k = 1, 400 do
    local tmp = { x = k, y = frame, fn = function() return k end }
    live[(k * 7 + frame) % 2000 + 1] = tmp
  end
  collectgarbage("step", 50)
  local dt = (os.clock() - t0) * 1000.0
  if dt > max_ms then max_ms = dt end
  sum_ms = sum_ms + dt
end
print(string.format("%.3f %.3f", sum_ms / 300.0, max_ms))
"""
        gcp = os.path.join(td, "gc_pacing.lua")
        open(gcp, "w").write(gc_src)
        l51_gc = subprocess.check_output([LUA51, gcp], text=True).strip().split()
        sj_gc = subprocess.check_output([SJ, gcp], text=True).strip().split()
        print("\n=== PERF-3 GC Frame Pacing (300 frames x 400 updates + incremental GC, process CPU) ===")
        print(f"  PUC-Rio Lua 5.1 : mean={float(l51_gc[0]):6.3f} ms/frame, max_frame={float(l51_gc[1]):6.3f} ms")
        print(f"  StarveJIT (JIT) : mean={float(sj_gc[0]):6.3f} ms/frame, max_frame={float(sj_gc[1]):6.3f} ms")


if __name__ == "__main__":
    main()
