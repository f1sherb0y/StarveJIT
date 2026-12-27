#!/usr/bin/env bash
# StarveJIT Multi-Scene GCC LTO + PGO Build Pipeline (Round 32B)
#
# Builds optimized Linux x86-64 StarveJIT binaries:
#   - libstarvejit.so   (StarveJIT VM shared library, trained via dynamic runner + DST)
#   - libstarvejit.a    (StarveJIT VM static library)
#   - bin/starvejit     (Standalone CLI binary)
#   - libstarvejit_dst.so (DST Dedicated Server LD_PRELOAD injector + C++ engine opts)
#
# Uses GCC LTO + hot/cold basic-block partitioning + multi-scene atomic PGO:
#   Stage 1: Instrumented LTO build (-fprofile-generate + -fprofile-update=atomic)
#   Stage 2: Multi-scene training across standalone Lua benchmarks/conformance AND
#            headless DST Dedicated Server 1,060-entity Spawn/Snowball/FindEntities/Cleanup
#            (trains BOTH *_dyn.gcda for libstarvejit.so AND *.gcda for libstarvejit.a)
#   Stage 3: Final PGO + LTO + -freorder-blocks-and-partition + -fno-semantic-interposition
#
# Usage:
#   tools/release/build_pgo.sh [options]
#     --repo DIR       Source StarveJIT checkout (default: repo root)
#     --out DIR        Output directory for built artifacts (default: <repo>/pgo_out)
#     --work DIR       Parent for a private scratch directory (default: $TMPDIR or /tmp)
#     --mode pgo|lto   Build mode: full 3-stage PGO+LTO (default) or 1-stage LTO only
#     --jobs N         Parallel make jobs (default: 2)
#     --dst-bin DIR    Dedicated Server bin64 directory (repeat for each supported build)
#     --storage DIR    Isolated DST persistent_storage_root for Stage 2 training
#     --port PORT      DST server port in [10998..11018] for LAN training (default: 11015)
#     --cpus LIST      CPU affinity for training (default: 0-3)
#     --skip-dst       Skip headless DST training (Lua-only PGO training)
#     --skip-tests     Skip post-build python3 tests/run_tests.py verification
#     --keep-work      Keep scratch profile directory after completion
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(cd "$SCRIPT_DIR/../.." && pwd)"
OUT_DIR=""
WORK_PARENT="${TMPDIR:-/tmp}"
MODE="pgo"
JOBS="${MAKE_JOBS:-2}"
DST_BIN_DIR="${STARVEJIT_DST_BIN_DIR:-}"
DST_TRAIN_DIRS=()
STORAGE_DIR=""
DST_PORT="11015"
CPU_LIST="0-3"
SKIP_DST=0
SKIP_TESTS=0
KEEP_WORK=0

while [[ $# -gt 0 ]]; do
  case "$1" in
    --repo)       REPO_DIR="$(cd "$2" && pwd)"; shift 2 ;;
    --out)        OUT_DIR="$2"; shift 2 ;;
    --work)       WORK_PARENT="$2"; shift 2 ;;
    --mode)       MODE="$2"; shift 2 ;;
    --jobs|-j)    JOBS="$2"; shift 2 ;;
    --dst-bin)
      if [[ ! -x "$2/dontstarve_dedicated_server_nullrenderer_x64" ]]; then
        echo "Missing Linux dedicated server in $2" >&2
        exit 2
      fi
      DST_TRAIN_DIRS+=("$(cd "$2" && pwd)")
      shift 2 ;;
    --storage)    STORAGE_DIR="$2"; shift 2 ;;
    --port)       DST_PORT="$2"; shift 2 ;;
    --cpus)       CPU_LIST="$2"; shift 2 ;;
    --skip-dst)   SKIP_DST=1; shift ;;
    --skip-tests) SKIP_TESTS=1; shift ;;
    --keep-work)  KEEP_WORK=1; shift ;;
    -h|--help)
      sed -n '2,30p' "$0"
      exit 0
      ;;
    *)
      echo "Unknown option: $1" >&2
      exit 2
      ;;
  esac
done

if [[ ${#DST_TRAIN_DIRS[@]} -eq 0 && -z "$DST_BIN_DIR" ]]; then
  DST_BIN_DIR="$(python3 - <<'PY' 2>/dev/null || true
import os, re
roots = [
    os.path.expanduser("~/.local/share/Steam"),
    os.path.expanduser("~/.steam/steam"),
    os.path.expanduser("~/.var/app/com.valvesoftware.Steam/.local/share/Steam"),
]
libs = []
for r in roots:
    if os.path.isdir(r):
        libs.append(r)
        vdf = os.path.join(r, "steamapps", "libraryfolders.vdf")
        if os.path.isfile(vdf):
            try:
                for m in re.finditer(r'"path"\s+"([^"]+)"', open(vdf, encoding="utf-8", errors="ignore").read()):
                    libs.append(m.group(1).replace("\\\\", "\\"))
            except OSError:
                pass
for l in libs:
    cand = os.path.join(l, "steamapps", "common", "Don't Starve Together Dedicated Server", "bin64")
    if os.path.isfile(os.path.join(cand, "dontstarve_dedicated_server_nullrenderer_x64")):
        print(cand)
        break
PY
)"
fi

if [[ ${#DST_TRAIN_DIRS[@]} -eq 0 && -n "$DST_BIN_DIR" ]]; then
  DST_TRAIN_DIRS+=("$DST_BIN_DIR")
fi

if [[ -z "$OUT_DIR" ]]; then
  OUT_DIR="$REPO_DIR/pgo_out"
fi
if [[ "$MODE" != "pgo" && "$MODE" != "lto" ]]; then
  echo "Invalid --mode '$MODE' (expected 'pgo' or 'lto')" >&2
  exit 2
fi

if [[ -n "$STORAGE_DIR" && ! -d "$STORAGE_DIR/DoNotStarveTogether/DSTDebugger/Master" ]]; then
  echo "Missing DoNotStarveTogether/DSTDebugger/Master in $STORAGE_DIR" >&2
  exit 2
fi
if [[ "$MODE" == pgo && "$SKIP_DST" == 0 && ${#DST_TRAIN_DIRS[@]} == 0 ]]; then
  echo "No DST server found. Provide --dst-bin or request standalone training with --skip-dst." >&2
  exit 2
fi

# Only remove the directory this invocation created. --work can be shared.
mkdir -p -- "$OUT_DIR" "$WORK_PARENT"
OUT_DIR="$(cd "$OUT_DIR" && pwd -P)"
WORK_PARENT="$(cd "$WORK_PARENT" && pwd -P)"
WORK_DIR="$(mktemp -d "$WORK_PARENT/starvejit-pgo.XXXXXXXX")"
cleanup() {
  if [[ "$KEEP_WORK" -eq 0 ]]; then
    rm -rf -- "$WORK_DIR"
  else
    echo "[build_pgo] Kept work directory $WORK_DIR"
  fi
}
trap cleanup EXIT

# Include local source edits in either a checkout or an unpacked source tree.
SRC_WORK="$WORK_DIR/src"
mkdir "$SRC_WORK"
tar -C "$REPO_DIR" --exclude='.git' --exclude='./build' --exclude='./dist' \
  --exclude='pgo_out' --exclude="$(basename "$WORK_DIR")" --exclude='*.o' --exclude='*.gcda' -cf - . \
  | tar -C "$SRC_WORK" -xf -
if git -C "$REPO_DIR" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
  git -C "$REPO_DIR" show -s --format=%ct > "$SRC_WORK/vm/.relver" 2>/dev/null || true
fi

VM_DIR="$SRC_WORK/vm/src"
VM_BUILD_DIR="$SRC_WORK/build/vm/linux"
DST_DIR="$SRC_WORK/dst"
PROF_DIR="$WORK_DIR/prof"
VM_XCFLAGS="-DSTARVEJIT=1"
AR_BIN="$(command -v gcc-ar || command -v ar)"

build_all() {
  local vm_cflags="$1"
  local vm_ldflags="$2"
  local dst_cflags="$3"
  local dst_ldflags="$4"
  local vm_exe_flags="${5:-}"

  rm -rf "$VM_BUILD_DIR"
  make -C "$VM_DIR" clean >/dev/null
  make -C "$DST_DIR" ROOT="$SRC_WORK" clean >/dev/null

  make -C "$VM_DIR" -j"$JOBS" \
    BUILD_DIR="$VM_BUILD_DIR" STAGE_LUAJIT_H=1 \
    BUILDMODE=mixed TARGET_SONAME=libstarvejit.so \
    XCFLAGS="$VM_XCFLAGS" \
    TARGET_AR="$AR_BIN rcus" \
    TARGET_CFLAGS="$vm_cflags" \
    TARGET_LDFLAGS="$vm_ldflags $vm_exe_flags" \
    TARGET_SHLDFLAGS="$vm_ldflags"

  mkdir -p "$SRC_WORK/bin" "$SRC_WORK/lib"
  cp -f "$VM_BUILD_DIR/luajit" "$SRC_WORK/bin/starvejit"
  # The profiler CLI test also runs in a fresh checkout without a prior make vm.
  install -m 755 "$SRC_WORK/tools/starvejit-prof" "$SRC_WORK/bin/starvejit-prof"
  cp -f "$VM_BUILD_DIR/libluajit.a" "$SRC_WORK/lib/libstarvejit.a"
  cp -f "$VM_BUILD_DIR/libluajit.so" "$SRC_WORK/lib/libstarvejit.so"

  make -C "$DST_DIR" -j"$JOBS" ROOT="$SRC_WORK" \
    CFLAGS="$dst_cflags" \
    LDFLAGS="$dst_ldflags"

  cp -f "$SRC_WORK/build/dst/linux/libstarvejit_dst.so" "$SRC_WORK/lib/libstarvejit_dst.so"
  cp -f "$SRC_WORK/build/dst/linux/libstarvejit_dst_bindings.a" "$SRC_WORK/lib/libstarvejit_dst_bindings.a"
}

COMMON_OPT="-O3 -fno-strict-aliasing -flto=$JOBS -fno-semantic-interposition"
COMMON_LD="-O3 -flto=$JOBS -fno-semantic-interposition"
PART_FLAG="-freorder-blocks-and-partition"

if [[ "$MODE" == "lto" ]]; then
  echo "[build_pgo] Building 1-stage GCC LTO ($JOBS jobs)..."
  build_all \
    "$COMMON_OPT $PART_FLAG" \
    "$COMMON_LD $PART_FLAG" \
    "$COMMON_OPT $PART_FLAG -Wall -Wextra -fPIC -DSTARVEJIT=1 -I$VM_BUILD_DIR -I$VM_DIR -I$DST_DIR" \
    "-shared $COMMON_LD $PART_FLAG -L$SRC_WORK/lib -lstarvejit -ldl -Wl,-rpath,'\$\$ORIGIN'"
else
  mkdir -p "$PROF_DIR"
  PGO_GEN="-fprofile-generate=$PROF_DIR -fprofile-update=atomic"
  PGO_USE="-fprofile-use=$PROF_DIR -fprofile-correction"
  if [[ "$SKIP_DST" -eq 0 ]]; then
    DST_PGO_GEN="$PGO_GEN"
    DST_PGO_USE="$PGO_USE"
  else
    DST_PGO_GEN=""
    DST_PGO_USE=""
  fi

  # Pull the entire archive into the training CLI. Otherwise ld omits
  # embedder-only objects (including lib_buffer and sj_dst_core_fast) and
  # GCC never sees their static counters, even though the .so was trained.
  echo "[build_pgo] Stage 1/3: Building instrumented LTO+PGO ($JOBS jobs)..."
  build_all \
    "$COMMON_OPT $PGO_GEN" \
    "$COMMON_LD $PGO_GEN" \
    "$COMMON_OPT $DST_PGO_GEN -Wall -Wextra -fPIC -DSTARVEJIT=1 -I$VM_BUILD_DIR -I$VM_DIR -I$DST_DIR" \
    "-shared $COMMON_LD $DST_PGO_GEN -L$SRC_WORK/lib -lstarvejit -ldl -Wl,-rpath,'\$\$ORIGIN'" \
    "-Wl,--whole-archive,$VM_BUILD_DIR/libluajit.a,--no-whole-archive"

  # Link a dynamic CLI driver against libstarvejit.so so standalone Lua training
  # populates *_dyn.gcda (shared library) in addition to *.gcda (static library).
  DYN_RUNNER="$WORK_DIR/starvejit_dyn"
  gcc -o "$DYN_RUNNER" "$VM_BUILD_DIR/luajit.o" \
    -L"$SRC_WORK/lib" -lstarvejit -lm -ldl -Wl,-rpath,"$SRC_WORK/lib" \
    $COMMON_LD $PGO_GEN

  echo "[build_pgo] Stage 2A/3: Multi-scene standalone Lua training..."
  LUA_WORKLOADS=(
    "$SRC_WORK/benchmarks/bench_r25_spawn_snow.lua"
    "$SRC_WORK/benchmarks/bench_ecs_polymorphic.lua"
    "$SRC_WORK/benchmarks/bench_gc_generational.lua"
    "$SRC_WORK/tests/conformance/core/test_lua51_core.lua"
  )
  if [[ -n "${STARVEJIT_PGO_EXTRA_LUA:-}" && -f "${STARVEJIT_PGO_EXTRA_LUA}" ]]; then
    LUA_WORKLOADS+=("${STARVEJIT_PGO_EXTRA_LUA}")
  fi

  for runner in "$DYN_RUNNER" "$SRC_WORK/bin/starvejit"; do
    for wl in "${LUA_WORKLOADS[@]}"; do
      if [[ -f "$wl" ]]; then
        echo "  -> $(basename "$runner") $(basename "$wl")"
        taskset -c "$CPU_LIST" "$runner" "$wl" >/dev/null
      fi
    done
  done

  # Train each compiled engine with its own game data and disposable save.
  for index in "${!DST_TRAIN_DIRS[@]}"; do
    if [[ "$SKIP_DST" -ne 0 ]]; then break; fi
    DST_BIN_DIR="${DST_TRAIN_DIRS[$index]}"
    echo "[build_pgo] Stage 2B/3: Multi-scene headless DST training (1,060-entity Spawn+Snow+Find+Cleanup)..."
    TRAIN_STORAGE="$WORK_DIR/dst_storage_$index"
    if [[ -n "$STORAGE_DIR" ]]; then
      cp -aL "$STORAGE_DIR" "$TRAIN_STORAGE"
    else
      # Synthesize a clean offline training cluster so Stage 2B works on any machine.
      mkdir -p "$TRAIN_STORAGE/DoNotStarveTogether/DSTDebugger/Master"
      cat > "$TRAIN_STORAGE/DoNotStarveTogether/DSTDebugger/cluster.ini" << 'CEOF'
[GAMEPLAY]
game_mode = survival
max_players = 2
pause_when_empty = false
[NETWORK]
cluster_name = StarveJITPGOTrain
offline_cluster = true
lan_only_cluster = true
[MISC]
console_enabled = true
[SHARD]
shard_enabled = false
CEOF
      cat > "$TRAIN_STORAGE/DoNotStarveTogether/DSTDebugger/Master/worldgenoverride.lua" << 'WEOF'
return {override_enabled=true,worldgen_preset="SURVIVAL_TOGETHER",settings_preset="SURVIVAL_TOGETHER",overrides={world_size="small"}}
WEOF
    fi

    # Patch isolated training ports in scratch storage copy.
    ST_CL="$TRAIN_STORAGE/DoNotStarveTogether/DSTDebugger"
    if [[ -f "$ST_CL/cluster.ini" ]]; then
      sed -i 's/master_port = .*/master_port = 11296/' "$ST_CL/cluster.ini"
      sed -i 's/pause_when_empty = true/pause_when_empty = false/' "$ST_CL/cluster.ini"
    fi
    cat > "$ST_CL/Master/server.ini" << EOF
[NETWORK]
server_port = $DST_PORT

[SHARD]
is_master = true
name = Master
id = 1

[STEAM]
master_server_port = 27295
authentication_port = 8995

[ACCOUNT]
encode_user_path = true
EOF

    TRAIN_LUA="$WORK_DIR/train_dst.lua"
    cat > "$TRAIN_LUA" << 'LUAEOF'
local prof = require("starvejit.profiler")
local function train_cycle(tag)
  rawset(_G, "_sj_s1060", nil)
  math.randomseed(1337)
  local spawned = {}
  local function ring(prefab, n, r0, r1, fn)
    for i = 1, n do
      local a = (i / n) * math.pi * 2 + (i % 7) * 0.03
      local r = r0 + ((i * 37) % 100) / 100 * (r1 - r0)
      local e = assert(SpawnPrefab(prefab), "Training failed to spawn " .. prefab)
      e.Transform:SetPosition(math.cos(a) * r, 0, math.sin(a) * r)
      if e.components.health then e.components.health:SetInvincible(true) end
      if fn then fn(e) end
      spawned[#spawned + 1] = e
    end
  end
  ring("pigman", 160, 6, 22)
  ring("spider", 160, 6, 22)
  ring("hound", 80, 7, 23)
  ring("bee", 150, 5, 24)
  ring("butterfly", 150, 4, 24)
  ring("rabbit", 120, 8, 25)
  ring("berrybush", 100, 5, 22)
  ring("firepit", 60, 6, 20, function(e)
    if e.components.fueled then e.components.fueled:SetPercent(1) end
  end)
  ring("firesuppressor", 40, 8, 22, function(e)
    if e.components.machine and not e.components.machine:IsOn() then
      e.components.machine:TurnOn()
    end
  end)
  ring("spiderden", 40, 9, 24)
  rawset(_G, "_sj_s1060", spawned)
  for i = 1, #spawned do
    local e = spawned[i]
    if e:IsValid() then
      if e.brain then e.brain:Stop() end
      if e.components.freezable then e.components.freezable:AddColdness(10, 5) end
      if e.sg then e.sg:GoToState("idle") end
    end
  end
  for q = 1, 60 do
    local qx = ((q * 7) % 30) - 15
    local qz = ((q * 11) % 30) - 15
    TheSim:FindEntities(qx, 0, qz, 12, nil, { "FX", "DECOR", "INLIMBO", "burnt" })
    TheSim:FindEntities(qx, 0, qz, 18, { "character" }, { "INLIMBO" })
    TheSim:FindEntities(qx, 0, qz, 16, nil, { "FX", "INLIMBO" }, { "monster", "insect", "animal" })
  end
  for i = 1, #spawned do
    local e = spawned[i]
    if e and e:IsValid() then e:Remove() end
  end
  rawset(_G, "_sj_s1060", nil)
  collectgarbage("collect")
  collectgarbage("collect")
  print("TRAIN_CYCLE_DONE " .. tag)
end
train_cycle("C1")
if TheWorld then
  TheWorld:DoTaskInTime(0.35, function()
    train_cycle("C2")
    TheWorld:DoTaskInTime(0.35, function()
      train_cycle("C3")
      TheWorld:DoTaskInTime(0.25, function()
        print("TRAIN_ALL_DONE")
        c_shutdown(false)
      end)
    end)
  end)
else
  train_cycle("C2")
  train_cycle("C3")
  print("TRAIN_ALL_DONE")
  c_shutdown(false)
end
LUAEOF

    python3 - "$SRC_WORK" "$DST_BIN_DIR" "$TRAIN_STORAGE" "$TRAIN_LUA" "$DST_PORT" "$CPU_LIST" << 'PYEOF'
import os, shutil, subprocess, sys, time
from pathlib import Path

src_work, dst_dir, storage, train_lua, port, cpus = sys.argv[1:7]
sys.path.insert(0, str(Path(src_work) / "tests/dst_gameplay/parity"))
from staging import lua_quote, resolve_and_verify_dst_root, verify_linux_injection_banner

_, bundle, _, _ = resolve_and_verify_dst_root(Path(dst_dir))
print("[build_pgo] Training verified DST build", bundle.build_id, flush=True)
golden = storage + "_golden"
shutil.copytree(storage, golden)
done = False

for attempt in range(1, 4):
    if attempt > 1:
        shutil.rmtree(storage)
        shutil.copytree(golden, storage)
    env = os.environ.copy()
    env["LD_PRELOAD"] = f"{src_work}/lib/libstarvejit_dst.so"
    env["LD_LIBRARY_PATH"] = f"{src_work}/lib:" + env.get("LD_LIBRARY_PATH", "")
    env["STARVEJIT_REPORTS"] = "0"
    env["STARVEJIT_DST_JIT"] = "1"
    env["STARVEJIT_MJIT"] = "1"
    cmd = [
        "timeout", "--kill-after=10s", "120s", "taskset", "-c", cpus,
        "./dontstarve_dedicated_server_nullrenderer_x64",
        "-persistent_storage_root", storage,
        "-conf_dir", "DoNotStarveTogether",
        "-cluster", "DSTDebugger",
        "-shard", "Master",
        "-offline",
        "-bind_ip", "127.0.0.1",
        "-skip_update_server_mods",
        "-console",
        "-port", port,
    ]
    p = subprocess.Popen(cmd, cwd=dst_dir, env=env, stdin=subprocess.PIPE,
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1)
    booted = False
    banner = ""
    tail = []
    for line in p.stdout:
        tail.append(line.rstrip())
        if len(tail) > 40:
            tail.pop(0)
        if "[StarveJIT]" in line or "TRAIN_" in line or "SOCKET_PORT_ALREADY_IN_USE" in line:
            print("  [DST]", line.rstrip(), flush=True)
        if "[StarveJIT] Injected into DST" in line:
            banner = line.rstrip()
        if "SOCKET_PORT_ALREADY_IN_USE" in line:
            p.terminate()
            p.wait(timeout=15)
            sys.exit(1)
        if not booted and (
            "[Shard] Shard server started" in line
            or "Sim paused" in line
            or "Telling Client our new session identifier:" in line
        ):
            booted = True
            time.sleep(0.8)
            try:
                p.stdin.write(f'dofile({lua_quote(train_lua)})\n')
                p.stdin.flush()
            except BrokenPipeError:
                break
        if "TRAIN_ALL_DONE" in line:
            done = True
    rc = p.wait()  # GNU timeout also bounds a silent process with an open pipe.
    # Profile counters are flushed on normal exit, after TRAIN_ALL_DONE.
    if done and rc == 0:
        verify_linux_injection_banner(banner, bundle.build_id, jit=True)
        break
    done = False
    print(f"  [DST] Attempt {attempt} incomplete (rc={rc}, booted={booted}), retrying...", flush=True)
    for tl in tail[-25:]:
        print("    [DST-TAIL]", tl, flush=True)

if not done:
    print("  [DST] Training failed after 3 attempts", file=sys.stderr)
    sys.exit(1)
PYEOF
  done

  echo "[build_pgo] Collected profiles: total=$(find "$PROF_DIR" -name '*.gcda' | wc -l) dyn=$(find "$PROF_DIR" -name '*_dyn.gcda' | wc -l) dst=$(find "$PROF_DIR" -name '*sj_dst_*.gcda' | wc -l)"

  echo "[build_pgo] Stage 3/3: Building final PGO + LTO + partitioned binaries ($JOBS jobs)..."
  build_all \
    "$COMMON_OPT $PART_FLAG $PGO_USE" \
    "$COMMON_LD $PART_FLAG $PGO_USE" \
    "$COMMON_OPT $PART_FLAG $DST_PGO_USE -Wall -Wextra -fPIC -DSTARVEJIT=1 -I$VM_BUILD_DIR -I$VM_DIR -I$DST_DIR" \
    "-shared $COMMON_LD $PART_FLAG $DST_PGO_USE -L$SRC_WORK/lib -lstarvejit -ldl -Wl,-rpath,'\$\$ORIGIN'"
fi

UNDEF_SJ="$(nm -u "$SRC_WORK/lib/libstarvejit_dst.so" | grep -E ' U sj_' || true)"
if [[ -n "$UNDEF_SJ" ]]; then
  echo "[build_pgo] ERROR: LTO left undefined sj_* symbol(s) in libstarvejit_dst.so:" >&2
  echo "$UNDEF_SJ" >&2
  exit 1
fi

if [[ "$SKIP_TESTS" -eq 0 ]]; then
  echo "[build_pgo] Verifying built binaries with tests/run_tests.py..."
  python3 "$SRC_WORK/tests/run_tests.py"
fi

cp -f "$SRC_WORK/bin/starvejit" "$OUT_DIR/starvejit"
cp -f "$SRC_WORK/lib/libstarvejit.a" "$OUT_DIR/libstarvejit.a"
cp -f "$SRC_WORK/lib/libstarvejit.so" "$OUT_DIR/libstarvejit.so"
cp -f "$SRC_WORK/lib/libstarvejit_dst.so" "$OUT_DIR/libstarvejit_dst.so"
cp -f "$SRC_WORK/lib/libstarvejit_dst_bindings.a" "$OUT_DIR/libstarvejit_dst_bindings.a"

mkdir -p "$OUT_DIR/StarveJIT"
cp -f "$SRC_WORK"/lib/StarveJIT/{starvejit-reporter,dsn.txt,reporter.version} "$OUT_DIR/StarveJIT/"
echo "[build_pgo] SUCCESS ($MODE): artifacts installed in $OUT_DIR"
ls -lh "$OUT_DIR/starvejit" "$OUT_DIR/libstarvejit.a" "$OUT_DIR/libstarvejit.so" "$OUT_DIR/libstarvejit_dst.so"
