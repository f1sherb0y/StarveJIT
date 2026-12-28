#!/usr/bin/env bash
# StarveJIT Hybrid Clang-CVM + GCC 3-Tier LTO + PGO Build Pipeline (Phase 3B)
#
# Builds optimized Linux x86-64 StarveJIT binaries:
#   - libstarvejit.so   (StarveJIT VM shared library, trained via dynamic runner + DST)
#   - libstarvejit.a    (StarveJIT VM static library)
#   - bin/starvejit     (Standalone CLI binary)
#   - libstarvejit_dst.so (DST Dedicated Server LD_PRELOAD injector + C++ engine opts)
#
# Hybrid toolchain (mirrors vm/src/Makefile): the Tier-0 CVM interpreter
# (`vm/src/cvm/sj_cvm*.c` -> `sj_cvm.o`, `sj_cvm_enter.o`) is ALWAYS compiled by
# Clang (`CVM_CLANG`, `musttail`/`preserve_none`) at `-O3` with only -D/-U/-I/-g
# forwarded from TARGET_CFLAGS, so GCC-only flags (-flto, -fprofile-*) never
# reach it. Everything else (Tier-1.5 stencil MJIT runtime, Tier-2 trace JIT,
# GC, stdlib, DST injector) is GCC LTO + PGO:
#   Stage 1: Instrumented build: GCC LTO -fprofile-generate -fprofile-update=atomic
#            + Clang IR-PGO -fprofile-generate for sj_cvm*.o (libclang_rt.profile)
#   Stage 2: Multi-scene training of ALL THREE tiers per workload: default 3-tier,
#            STARVEJIT_TRACE=0 (Tier-0 CVM + Tier-1.5 MJIT only), STARVEJIT_MJIT=0
#            (Tier-0 + Tier-2 traces) and -joff (pure Tier-0 CVM), across standalone
#            Lua benchmarks/conformance AND headless DST Dedicated Server 1,060-entity
#            Spawn/Snowball/FindEntities/Cleanup (trains *_dyn.gcda for libstarvejit.so,
#            *.gcda for libstarvejit.a and cvm/*.profraw for the Clang CVM objects)
#   Stage 3: Final GCC PGO + LTO + -freorder-blocks-and-partition +
#            -fno-semantic-interposition, Clang -fprofile-use for sj_cvm*.o, then
#            verifies the CVM objects are Clang/-O3 (no GCC LTO IR, no gcov/llvm
#            profile counters) and every shipped ELF requires <= GLIBC_2.29.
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
#     --no-cvm-pgo     Build the Clang Tier-0 CVM without Clang IR-PGO (still -O3)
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
CVM_PGO=1
GLIBC_MAX="2.29"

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
    --no-cvm-pgo) CVM_PGO=0; shift ;;
    --keep-work)  KEEP_WORK=1; shift ;;
    -h|--help)
      sed -n '2,46p' "$0"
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

# Clang used for the Tier-0 CVM objects: same probe order as vm/src/Makefile.
CVM_CLANG_BIN=""
for c in clang-22 clang-21 clang-20 clang-19 clang; do
  if command -v "$c" >/dev/null 2>&1; then CVM_CLANG_BIN="$c"; break; fi
done
if [[ -z "$CVM_CLANG_BIN" ]]; then
  echo "[build_pgo] ERROR: no clang found for the Tier-0 CVM (sj_cvm*.o)" >&2
  exit 2
fi
CVM_PROFDATA=""
CVM_PROF_RT=""
if [[ "$MODE" == pgo && "$CVM_PGO" -eq 1 ]]; then
  # llvm-profdata MUST match the CVM clang's raw-profile format version.
  CVM_CLANG_REAL="$(readlink -f "$(command -v "$CVM_CLANG_BIN")")"
  CVM_CLANG_MAJOR="$("$CVM_CLANG_BIN" -dumpversion | cut -d. -f1)"
  for cand in "$(dirname "$CVM_CLANG_REAL")/llvm-profdata" "llvm-profdata-$CVM_CLANG_MAJOR" llvm-profdata; do
    if command -v "$cand" >/dev/null 2>&1 &&
       "$cand" --version 2>/dev/null | grep -c "version $CVM_CLANG_MAJOR\." >/dev/null; then
      CVM_PROFDATA="$(command -v "$cand")"; break
    fi
  done
  CVM_PROF_RT="$("$CVM_CLANG_BIN" --print-file-name=libclang_rt.profile-x86_64.a)"
  if [[ ! -f "$CVM_PROF_RT" ]]; then
    CVM_PROF_RT="$("$CVM_CLANG_BIN" --print-runtime-dir)/libclang_rt.profile.a"
  fi
  if [[ -z "$CVM_PROFDATA" || ! -f "$CVM_PROF_RT" ]]; then
    echo "[build_pgo] WARNING: llvm-profdata/libclang_rt.profile for $CVM_CLANG_BIN not found; CVM stays -O3 without Clang PGO" >&2
    CVM_PGO=0
  fi
else
  CVM_PGO=0
fi
echo "[build_pgo] Tier-0 CVM: $CVM_CLANG_BIN -O3 (Clang IR-PGO: $([[ $CVM_PGO -eq 1 ]] && echo on || echo off))"

build_all() {
  local vm_cflags="$1"
  local vm_ldflags="$2"
  local dst_cflags="$3"
  local dst_ldflags="$4"
  local vm_exe_flags="${5:-}"
  local cvm_clang="${6:-$CVM_CLANG_BIN}"
  local cvm_libs="${7:-}"

  rm -rf "$VM_BUILD_DIR"
  make -C "$VM_DIR" clean >/dev/null
  make -C "$DST_DIR" ROOT="$SRC_WORK" clean >/dev/null

  make -C "$VM_DIR" -j"$JOBS" \
    BUILD_DIR="$VM_BUILD_DIR" STAGE_LUAJIT_H=1 \
    BUILDMODE=mixed TARGET_SONAME=libstarvejit.so \
    XCFLAGS="$VM_XCFLAGS" \
    CVM_CLANG="$cvm_clang" \
    TARGET_AR="$AR_BIN rcus" \
    TARGET_CFLAGS="$vm_cflags" \
    TARGET_LDFLAGS="$vm_ldflags $vm_exe_flags" \
    TARGET_SHLDFLAGS="$vm_ldflags" \
    TARGET_LIBS="$cvm_libs"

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

# The Clang Tier-0 CVM objects must stay native Clang -O3 code: no GCC LTO IR /
# gcov counters leaking in from TARGET_CFLAGS, and LLVM profile counters only in
# the Stage 1 instrumented build ($1 = "instrumented" | "final").
verify_cvm_objects() {
  local stage="$1" obj
  for obj in "$VM_BUILD_DIR/sj_cvm.o" "$VM_BUILD_DIR/sj_cvm_enter.o"; do
    if [[ ! -f "$obj" ]]; then
      echo "[build_pgo] ERROR: missing Clang CVM object $obj" >&2; exit 1
    fi
    if ! readelf -p .comment "$obj" 2>/dev/null | grep -ci clang >/dev/null; then
      echo "[build_pgo] ERROR: $obj was not compiled by Clang" >&2; exit 1
    fi
    if readelf -S -W "$obj" | grep -c '\.gnu\.lto_' >/dev/null ||
       nm "$obj" | grep -c '__gcov' >/dev/null; then
      echo "[build_pgo] ERROR: GCC LTO/gcov flags leaked into Clang CVM object $obj" >&2; exit 1
    fi
    if [[ "$stage" == final ]] &&
       readelf -S -W "$obj" | grep -c '__llvm_prf_cnts' >/dev/null; then
      echo "[build_pgo] ERROR: final $obj still carries LLVM profile counters" >&2; exit 1
    fi
  done
  if [[ "$stage" == instrumented && "$CVM_PGO" -eq 1 ]] &&
     ! readelf -S -W "$VM_BUILD_DIR/sj_cvm.o" | grep -c '__llvm_prf_cnts' >/dev/null; then
    echo "[build_pgo] ERROR: Stage 1 sj_cvm.o is missing Clang IR-PGO instrumentation" >&2; exit 1
  fi
  # The CVM rule must keep its fixed `-O3` (CVM_CFLAGS) in this vm/src/Makefile.
  if ! grep -q 'CVM_CFLAGS=.*-O3' "$VM_DIR/Makefile"; then
    echo "[build_pgo] ERROR: vm/src/Makefile CVM_CFLAGS no longer pins -O3" >&2; exit 1
  fi
}

# Shipped ELFs must load on glibc <= $GLIBC_MAX (Steam Runtime / older distros).
verify_glibc_max() {
  local f need
  for f in "$@"; do
    need="$(objdump -T "$f" | grep -o 'GLIBC_[0-9][0-9.]*' | sed 's/GLIBC_//' | sort -uV | tail -1)"
    if [[ -n "$need" && "$(printf '%s\n%s\n' "$need" "$GLIBC_MAX" | sort -V | tail -1)" != "$GLIBC_MAX" ]]; then
      echo "[build_pgo] ERROR: $(basename "$f") requires GLIBC_$need (> GLIBC_$GLIBC_MAX):" >&2
      objdump -T "$f" | grep -E "GLIBC_($need)" >&2 || true
      exit 1
    fi
    echo "[build_pgo] $(basename "$f"): max GLIBC_${need:-none} <= GLIBC_$GLIBC_MAX"
  done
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
  verify_cvm_objects final
else
  mkdir -p "$PROF_DIR"
  PGO_GEN="-fprofile-generate=$PROF_DIR -fprofile-update=atomic"
  PGO_USE="-fprofile-use=$PROF_DIR -fprofile-correction"
  CVM_PROFRAW_DIR="$PROF_DIR/cvm"
  CVM_PROFDATA_FILE="$PROF_DIR/cvm.profdata"
  if [[ "$CVM_PGO" -eq 1 ]]; then
    mkdir -p "$CVM_PROFRAW_DIR"
    # `%4m` merges raw counters online across every Stage 2A/2B process instead of
    # overwriting a single `default.profraw`.
    export LLVM_PROFILE_FILE="$CVM_PROFRAW_DIR/cvm-%4m.profraw"
    CVM_GEN_CLANG="$CVM_CLANG_BIN -fprofile-generate=$CVM_PROFRAW_DIR"
    # GCC drives the final link, so force ld to pull in libclang_rt.profile's
    # `.init_array` atexit writer (`__llvm_profile_runtime`).
    CVM_GEN_LD="-Wl,-u,__llvm_profile_runtime $CVM_PROF_RT"
  else
    CVM_GEN_CLANG="$CVM_CLANG_BIN"
    CVM_GEN_LD=""
  fi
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
    "-Wl,--whole-archive,$VM_BUILD_DIR/libluajit.a,--no-whole-archive" \
    "$CVM_GEN_CLANG" "$CVM_GEN_LD"
  verify_cvm_objects instrumented

  # Link a dynamic CLI driver against libstarvejit.so so standalone Lua training
  # populates *_dyn.gcda (shared library) in addition to *.gcda (static library).
  DYN_RUNNER="$WORK_DIR/starvejit_dyn"
  gcc -o "$DYN_RUNNER" "$VM_BUILD_DIR/luajit.o" \
    -L"$SRC_WORK/lib" -lstarvejit -lm -ldl -Wl,-rpath,"$SRC_WORK/lib" \
    $COMMON_LD $PGO_GEN

  echo "[build_pgo] Stage 2A/3: Multi-scene x 3-tier standalone Lua training..."
  LUA_WORKLOADS=(
    "$SRC_WORK/benchmarks/bench_r25_spawn_snow.lua"
    "$SRC_WORK/benchmarks/bench_ecs_polymorphic.lua"
    "$SRC_WORK/benchmarks/bench_gc_generational.lua"
    "$SRC_WORK/benchmarks/bench_mjit.lua"
    "$SRC_WORK/tests/conformance/core/test_lua51_core.lua"
    "$SRC_WORK/tests/conformance/mjit/test_mjit_superstencils.lua"
    "$SRC_WORK/tests/conformance/mjit/test_mjit_tables_ic.lua"
  )
  # Tier matrix: "label|env|cli-flag". Every workload trains the Clang Tier-0 CVM
  # alone (-joff), CVM + Tier-1.5 stencil MJIT (STARVEJIT_TRACE=0, every function
  # MJIT-compiled on first call), CVM + Tier-2 traces (STARVEJIT_MJIT=0) and the
  # shipped default 3-tier CVM -> MJIT -> trace pipeline.
  TIER_MODES=(
    "3tier||"
    "tier15|STARVEJIT_TRACE=0 STARVEJIT_MJIT_HOTFUNC=1|"
    "tier2|STARVEJIT_MJIT=0|"
    "tier0||-joff"
  )
  if [[ -n "${STARVEJIT_PGO_EXTRA_LUA:-}" && -f "${STARVEJIT_PGO_EXTRA_LUA}" ]]; then
    LUA_WORKLOADS+=("${STARVEJIT_PGO_EXTRA_LUA}")
  fi

  for runner in "$DYN_RUNNER" "$SRC_WORK/bin/starvejit"; do
    for wl in "${LUA_WORKLOADS[@]}"; do
      [[ -f "$wl" ]] || continue
      for tm in "${TIER_MODES[@]}"; do
        IFS='|' read -r tier_label tier_env tier_flag <<< "$tm"
        echo "  -> $(basename "$runner") [$tier_label] $(basename "$wl")"
        # shellcheck disable=SC2086
        (cd "$SRC_WORK" && env STARVEJIT_REPORTS=0 $tier_env \
           taskset -c "$CPU_LIST" "$runner" $tier_flag "$wl" >/dev/null)
      done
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

  echo "[build_pgo] Collected profiles: total=$(find "$PROF_DIR" -name '*.gcda' | wc -l) dyn=$(find "$PROF_DIR" -name '*_dyn.gcda' | wc -l) dst=$(find "$PROF_DIR" -name '*sj_dst_*.gcda' | wc -l) cvm_raw=$(find "$PROF_DIR" -name '*.profraw' | wc -l)"
  CVM_USE_CLANG="$CVM_CLANG_BIN"
  if [[ "$CVM_PGO" -eq 1 ]]; then
    if ! compgen -G "$CVM_PROFRAW_DIR/*.profraw" >/dev/null; then
      echo "[build_pgo] ERROR: Clang CVM training produced no .profraw files" >&2
      exit 1
    fi
    "$CVM_PROFDATA" merge -o "$CVM_PROFDATA_FILE" "$CVM_PROFRAW_DIR"/*.profraw
    CVM_USE_CLANG="$CVM_CLANG_BIN -fprofile-use=$CVM_PROFDATA_FILE -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date"
  fi

  echo "[build_pgo] Stage 3/3: Building final PGO + LTO + partitioned binaries ($JOBS jobs)..."
  build_all \
    "$COMMON_OPT $PART_FLAG $PGO_USE" \
    "$COMMON_LD $PART_FLAG $PGO_USE" \
    "$COMMON_OPT $PART_FLAG $DST_PGO_USE -Wall -Wextra -fPIC -DSTARVEJIT=1 -I$VM_BUILD_DIR -I$VM_DIR -I$DST_DIR" \
    "-shared $COMMON_LD $PART_FLAG $DST_PGO_USE -L$SRC_WORK/lib -lstarvejit -ldl -Wl,-rpath,'\$\$ORIGIN'" \
    "" "$CVM_USE_CLANG" ""
  verify_cvm_objects final
fi

verify_glibc_max \
  "$SRC_WORK/bin/starvejit" \
  "$SRC_WORK/lib/libstarvejit.so" \
  "$SRC_WORK/lib/libstarvejit_dst.so" \
  "$SRC_WORK/lib/StarveJIT/starvejit-reporter"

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
