# 01 — DST Official PUC-Rio Lua 5.1.4 Parity, Hardcoded Limits, `\x1bLuaQ` Transpiler & Encrypted/Giant Mod Compatibility

> **Part of the [StarveJIT Engineering Knowledge Base](README.md).** Read this document before editing `vm/src/lj_lex.c`, `vm/src/lj_parse.c`, `vm/src/luac51/`, `vm/src/lj_debug.c`, `vm/src/lj_strfmt*`, `vm/src/lj_strscan.c`, `vm/src/sj_msvcr90_strtod.h`, `vm/src/luaconf.h`, or `dst/plugins/`.

---

## Part A: Undocumented DST Lua 5.1 & Mod/Obfuscator Mechanisms

### A.1 Stealth Lua 5.1.4 Runtime Surface, Disabled 5.2/LuaJIT Extensions & `LJLIB_LUA` C-Builtin Masking
- **Behavioral Oracle Rule (`AGENTS.md` §1, `REQUIREMENTS.md` §2)**: DST's shipped PUC-Rio Lua 5.1.4 (compiled with VS2008 / `MSVCR90.dll` LLP64 on Win64; GCC LP64 on Linux) is the sole behavioral oracle. Every upstream LuaJIT 2.1 divergence observable from Lua or C API is treated as a bug.
- **Zero-Leakage Stealth Identity (`FR-4`)**:
  - `_VERSION == "Lua 5.1"`; `_G.jit == nil`, `_G.ffi == nil`; `package.loaded.jit* == nil`, `package.preload.jit* == nil`, `package.preload.ffi == nil`; `package.path` / `package.cpath` and `require("jit"|"ffi")` failure strings scrub `"luajit"` (`vm/src/luaconf.h`, `vm/src/lib_init.c`, `vm/src/lib_jit.c`, `vm/src/lib_package.c`).
  - Engine controls live exclusively under `_G.starvejit` (`starvejit.version`, `starvejit.tier`, `starvejit.stats()`, `starvejit.dump(fn, strip)`, `starvejit.gc.*`, `starvejit.profile.*`). `string.dump(fn, ...)` ignores extra arguments like stock Lua 5.1 (`vm/src/lib_string.c`).
  - **Vanilla `bit` Global Preservation (`15d8bc2`)**: `sj_dst_openlibs()` in `dst/inject/sj_dst_inject.c` and `dst/inject/sj_dst_inject_win64.c` omits `luaopen_bit`, keeping `package.loaded["bit"] == nil` and `require("bit")` failing like stock DST while Klei's own unsigned 32-bit C++ `Luna<Bit>` binding remains untouched in `_G.bit` (preventing LuaJIT BitOp's signed `bit.tobit` semantics from corrupting mod checksums/hashes).
- **Strict Lua 5.1 Lexer/Parser Gate (`lj_lex_51(ls)` in `vm/src/lj_lex.c`, `vm/src/lj_parse.c`, commit `3d8fc3a`)**:
  - Rejects Lua 5.2 / LuaJIT extensions: `goto` / `::label::` (`goto`, `const`, `continue` remain valid ordinary identifiers), binary literals `0b11`, hex floats `0x1.fp2`, numeric underscores `1_000`, `1LL`/`1ULL`/`1i` cdata literals (allowed ONLY when `G(L)->sj_ffi_lex_allow != 0` inside `DontStarveLuaJIT2` plugin loads), `\xXX` / `\u{...}` / `\z` string escapes, leading/consecutive `;` empty statements, high-byte (`>= 128`) identifier bytes, UTF-8 BOM & `#!...` shebangs in `loadstring` (`ls->sj_file` permits `#!` only for `luaL_loadfile`), and C-style operators (`!`, `!=`, `&&`, `||`, `?.`, `??`, `->`, `<<`, `>>`, `~>>`, `&`, `|`, `~`).
- **Strict Lua 5.1 Stdlib Surface (`3d8fc3a`)**:
  - Removed 5.2/5.3 globals & fields: `debug.upvalueid`, `debug.upvaluejoin`, `coroutine.isyieldable`, `table.move`, `collectgarbage("isrunning")`, `debug.getinfo(fn, "u").nparams` / `isvararg`, `debug.getlocal(fn, slot)` function inspection, `string.rep` 3rd `sep` argument, `%g`/`%G` pattern class, `string.format` `%a`/`%A`/`%F`/`%p` specifiers (plus `>5` flags or `>= 100` width/precision digits), `xpcall` forwarding extra arguments, and `coroutine.yield` across `pcall`/`xpcall` / metamethods / iterators.
  - Restored Lua 5.1 `math.mod` alias (`math.fmod`, `vm/src/lib_math.c:256`), `table.setn` throwing `"‘setn’ is obsolete"`, `string.gfind` alias, `load(reader [, chunkname])` strictly requiring a function reader (`loadstring` strictly requiring a string, and `load`/`loadstring`/`loadfile` ignoring 3rd/4th `mode`/`env` arguments; `vm/src/lib_base.c`).
  - **`string.format("%s" | "%q")` Parity (`a09e49f`, `vm/src/lj_strfmt.c`)**: `%s` resolves `tostring` from `_G` (honoring `__tostring` metamethods and user overrides of `_G.tostring` rather than internal `lj_strfmt_obj`), and `%q` strictly rejects non-string/number values (`boolean`, `nil`, `table`) instead of coercing them.
- **`LJLIB_LUA` Bytecode-Builtin C-Function Masking (`2224797`, `205b8dc`)**:
  - LuaJIT implements several stdlib functions as internal bytecode (`pt->firstline == ~(BCLine)0`, e.g., `string.len`, `math.deg`, `math.rad`, `table.foreach`, `table.foreachi`, `table.getn`, `table.remove`).
  - StarveJIT masks any `pt->firstline == ~(BCLine)0` closure as a standard Lua 5.1 C function across `lua_iscfunction`, `debug.getinfo` (`what = "C"`, `source = "=[C]"`, `short_src = "[C]"`, `linedefined = -1`, `lastlinedefined = -1`, `currentline = -1`, `nups = 0`, `activelines = nil`), `lua_getlocal`, `getfenv`/`setfenv` (`"'setfenv' cannot change environment of given object"`), `coroutine.create` (`"Lua function expected"`), `string.dump`/`lua_dump` (`"unable to dump given function"`), traceback formatting (preventing `[builtin:...]` leaks and `proto_line` OOB reads on `sizebc == 0` headers), and `lj_dispatch_ins` (suppressing bogus `line = 0` / `count` hooks inside builtins without wrapping `hookcount`) (`vm/src/lj_debug.c`, `vm/src/lib_debug.c`, `vm/src/lib_base.c`, `vm/src/lib_string.c`, `vm/src/lj_api.c`, `vm/src/lj_load.c`, `vm/src/lj_dispatch.c`).
  - `debug.getupvalue` / `debug.setupvalue` on C functions return 0 values (matching `ldblib.c`), while C API `lua_getupvalue` / `lua_setupvalue` continue to access C closure upvalues.
  - Per-thread `debug.sethook` / `debug.gethook` stores the Lua callback in a registry hook table (`hookf` style) pushed onto `L`'s stack around `lua_call(L, 2, 0)`, isolating per-coroutine hook functions and masks (`vm/src/lib_debug.c`).

---

### A.2 All 17 DST Official Lua 5.1.4 Hardcoded Limits & `BC_FR2` / Lazy-Scratch 250-Slot Architecture

| # | Limit / Parameter | Stock PUC-Rio 5.1.4 | Stock LuaJIT 2.1 (GC64) | DST Official / StarveJIT | Source Location(s) |
|---|---|---|---|---|---|
| 1 | Max upvalues per function (`LUAI_MAXUPVALUES` / `LJ_MAX_UPVAL`) | `60` | `60` | **`160`** (Klei custom bump; e.g. `weather.lua` >60 upvals) | `vm/src/lj_def.h:76`, `vm/src/luac51/01_format_reader.inc:335` |
| 2 | Max active locals per function (`LUAI_MAXVARS` / `LJ_MAX_LOCVAR`) | `200` | `200` | **`200`** (`199` explicit params on `:method` due to `self`; exact `fs.minline` error line) | `vm/src/lj_def.h:74`, `vm/src/lj_parse.c:3177,3562,3580`, `vm/src/luac51/01_format_reader.inc:337` |
| 3 | Max function register slots (`MAXSTACK` / `LJ_MAX_SLOTS`) | `250` (`.lua` rejects idx `>=250`, max 249; `.luac` allows `maxstacksize <= 250`) | `250` (`LJ_FR2=1` wastes 2 slots/call -> rejects valid Lua 5.1 code!) | **`.lua` `< 250` (249), `.luac` `<= 250`**; internal `LJ_MAX_SLOTS = 254` (`LJ_MAX_JSLOTS = 250`) + `call_holes` + `list_slots` + `BC_FR2` + lazy `.luac` scratch | `vm/src/lj_def.h:68,100`, `vm/src/lj_parse.c:190-191,724,3324,3407,3639-3736`, `vm/src/luac51/01_format_reader.inc:338`, `vm/src/luac51/02_transpiler.inc:439-586,1262`, `vm/src/luac51/03_emitter_dump.inc:108-110,549,1108` |
| 4 | Max total call frames (`LUAI_MAXCALLS`) | `20,000` | Stack-size bound (~32k) | **`20,000`** (`L->sj_call_budget` / `L->sj_call_limit`, `+250` error-handler headroom) | `vm/src/luaconf.h:96`, `vm/src/lj_state.c`, `vm/src/cvm/03_bc_call_ret_loop.inc` |
| 5 | Max nested C calls (`LUAI_MAXCCALLS` / `LUAI_MAXCCALLS_ERR`) | `200` (`225` in err handler) | `200` (not tracked identically across fastfuncs/pcall) | **`200`** (`"C stack overflow"`) / **`225`** (`"error in error handling"`), tracked via `g->sj_nccalls` / `g->sj_nccalls_lim` + MJIT `sj_mjit_cdepth >= 64` CVM fallback | `vm/src/luaconf.h:97-98`, `vm/src/lj_api.c`, `vm/src/lj_err.c`, `vm/src/lib_base.c`, `vm/src/cvm/04_fastfuncs.inc`, `vm/src/cvm/05_jit_ffi_bridges.inc`, `vm/src/mjit/02_runtime_helpers.inc` |
| 6 | Max thread `TValue` stack (`LUAI_MAXSTACK` / `LJ_STACK_MAX`) | Unbounded up to `MAXCALLS * MAXSTACK` | `65,500` (fails 20k × 80-slot frames!) | **`2,097,152`** slots (`2M`, shrinks under GC; widened `lua_Debug.i_ci` bit-packing `SJ_CI_OFF_BITS` / `SJ_CI_SIZE_MAX`) | `vm/src/luaconf.h:95`, `vm/src/lj_def.h`, `vm/src/lj_state.c`, `vm/src/lj_debug.c` |
| 7 | Max C API stack / `unpack` / `string.byte` (`LUAI_MAXCSTACK`) | `8,000` (`unpack` max `7,999`) | `8,000` | **`8,000`** (`unpack` 7,999 ok, 8,000 `"too many results to unpack"`; `string.byte` `"string slice too long"`) | `vm/src/luaconf.h:102`, `vm/src/lib_base.c`, `vm/src/lib_string.c` |
| 8 | Max syntax nesting level (`LUAI_MAXCCALLS` / `LJ_MAX_XLEVEL`) | `200` (shares `L->nCcalls`!) | `200` (isolated counter, `>=` off-by-1) | **`200`** shared with C depth (`ls->level = G(L)->sj_nccalls`, `++ls->level > 200` -> `"chunk has too many syntax levels"`) | `vm/src/lj_def.h:65`, `vm/src/lj_parse.c:3886,4745` |
| 9 | Multi-assignment LHS variables | `LUAI_MAXCCALLS - L->nCcalls` (`200`) | Unchecked / stack-bound | **`LJ_MAX_XLEVEL - ls->level`** (`200` at top level; `"too many variables in assignment"`) | `vm/src/lj_parse.c:4145` |
| 10 | Metamethod `__index` / `__newindex` chain (`MAXTAGLOOP` / `LJ_MAX_IDXCHAIN`) | `100` (`100` tables = 99 hops ok; `101` fails) | `100` | **`100`** (`"loop in gettable"` / `"loop in settable"` across CVM, MJIT, Trace JIT) | `vm/src/lj_def.h:81`, `vm/src/lj_meta.c`, `vm/src/lj_record.c` |
| 11 | Max pattern captures (`LUA_MAXCAPTURES`) | `32` | `32` | **`32`** (`33` -> `"too many captures"`) | `vm/src/luaconf.h:105`, `vm/src/lib_string.c` |
| 12 | Pattern recursion depth (`LJ_MAX_PATDEPTH`) | Uncapped (host C stack) | `200` (`LJ_MAX_XLEVEL`, breaks long mod regexes!) | **`4,096`** (`< 256 KiB` C stack; `> 4096` -> `"pattern too complex"`) | `vm/src/lj_def.h:69`, `vm/src/lib_string.c:362` |
| 13 | Chunk `short_src` (`LUA_IDSIZE = 60`) & Lexer Error `MAXSRC = 80` | `60` (`[string "..."]` 43 chars; `@file` `...`+52; `=src` 59) / `80` in `luaX_lexerror` (63 chars) | Different `[string]` truncation & strips `\t`/ctrl chars | **Exact `luaO_chunkid` (`60` / `80`)**: stops ONLY at `\n` or `\r` (preserves `\t` & `\001..\031`) | `vm/src/luaconf.h:120`, `vm/src/lj_debug.c:501-546`, `vm/src/lj_lex.c` |
| 14 | Table constructor batch flush (`LFIELDS_PER_FLUSH`) | `50` | `~` (uses `TSETM`/template) | **`50`** (`list_slots = (narr - 1) % 50` accounted in `bcreg_bump` for 250-slot parity!) | `vm/src/lj_parse.c:3324`, `vm/src/luac51/02_transpiler.inc:1104`, `vm/src/luac51/03_emitter_dump.inc` |
| 15 | Constants per function (`MAXARG_Bx` vs `SJ_KEXT_MAX`) | `262,143` (`2^18 - 1`) | `65,536` GC + `65,536` num | **`> 2,223,000`** (`61,440` low GC + `65,000` low num + `2,097,152` `BC_KEXT0..31` + zero-const `narr >= 32,768` array counter) | `vm/src/lj_bc.h:130-161`, `vm/src/lj_parse.c:290-415`, `vm/src/luac51/02_transpiler.inc:3-7` |
| 16 | Control-structure jump span (`MAXARG_sBx`) | `±131,071` (`2^17 - 1`) | `±32,767` (`BCMAX_JMP`) | **Unbounded up to `LJ_MAX_BCINS` (`2^26`)** via zero-overhead Jump-Island relaxation (`sj_relax_wide_jmps`) | `vm/src/lj_parse.c:2453-2860`, `vm/src/luac51/02_transpiler.inc` |
| 17 | Table & GC defaults (`LJ_MAX_ABITS`, `LJ_MAX_HBITS`, `LUAI_GCPAUSE`, `LUAI_GCMUL`) | `2^26` array/hash, `GCPAUSE=200`, `GCMUL=200` | `ABITS=28`, `HBITS=26` (non-transactional OOM corrupts `GCtab`!) | `ABITS=28`, `HBITS=26` with **transactional OOM-safe `lj_tab_resize`**, `LUAI_GCPAUSE=200`, `LUAI_GCMUL=200` | `vm/src/luaconf.h`, `vm/src/lj_def.h`, `vm/src/lj_tab.c` |

- **How `BC_FR2` & Lazy Scratch Solve the 64-Bit `LJ_FR2 = 1` 250-Slot Paradox (`88885cf`)**:
  - In GC64 LuaJIT (`LJ_FR2 = 1`), every call reserves an extra register slot `[callee, fr2_link, arg1, ...]`. Deeply nested calls or 200 locals + 48 call args (`200 + 1 + 1 + 48 = 250`) overflow stock LuaJIT's 250-slot cap even though PUC-Rio Lua 5.1 uses `249` registers.
  - StarveJIT sets `LJ_MAX_SLOTS = 254` (`< NO_REG = 255`, keeping `LJ_MAX_JSLOTS = 250`). `FuncState` tracks `call_holes` (active `LJ_FR2` holes, up to 4) and `list_slots` (pending Lua 5.1 `SETLIST` array-batch elements `(narr - 1) % 50`), enforcing `sz + fs->list_slots >= 250u + fs->call_holes` in `bcreg_bump`.
  - Whenever `framesize` exceeds `250`, `compact_args()` eliminates the extra `fr2` hole during argument evaluation and either shifts evaluated arguments up by 1 via `BC_MOV` (fixed-arity `BC_CALL`) or emits **`BC_FR2`** right before `BC_CALLM` / `BC_CALLMT` (`vm/src/lj_bc.h`, `vm/src/lj_parse.c:3639-3736`) to shift `[base+1 .. top)` up by 1 slot at runtime (including adjusting `L->sj_open_upvals` if a closure captured a temporary arg slot!).
  - In `vm/src/luac51/02_transpiler.inc` (`T->tmp0..tmp2`) and `vm/src/luac51/03_emitter_dump.inc` (`C.tmp0..tmp3`), transpiler scratch registers are allocated **lazily**: `framesize` / `maxstack` only expands past `p51->maxstacksize` if `tr_emit` / `rev_emit` actually references `ra >= tmp0`, allowing full 250-slot `.luac` chunks (`R(0)..R(249)`, including `OP_SELF` and `RK >= 256`) to load, JIT, and `string.dump()` without hitting `> 250`.

---

### A.3 Giant 20+ MB Cave Save `map_fn` Architecture (`>524,288` Constants -> Zero-Constant Array Counter + 2.22M `BC_KEXT0..31` + `kpinned`)
- **DST Cave/Modded World Save Structure**: DST serializes world state as giant Lua chunks (`session/...`, 20 MB – 100+ MB) whose single `map_fn` function contains `undertile` arrays with **650,000+ integers** and `flattenedPoints` arrays with **70,000+ nested `{x, y}` sub-tables**.
- **Three Interlocking Mechanisms (`2c9d0cd`, `88885cf`)**:
  1. **Zero-Constant Running Register Counter for `narr >= 32,768` (`vm/src/lj_parse.c`, `expr_table`)**:
     - Stock LuaJIT switches non-template table constructors (`vcall` / `>65k` elements) to per-element `BC_TSETV` stores; once `narr > 32,767` (exceeding signed 16-bit `BC_KSHORT`), every element previously interned a distinct float index in `BC_KNUM`, burning 600k+ constant-pool entries!
     - At `narr == 32,768` (when `fs->freereg + 3 < LJ_MAX_SLOTS`), `expr_table` relocates the table register from `orig_treg` to `orig_treg + 2`, initializes `orig_treg = 1` (`BC_KSHORT 1`) and `orig_treg + 1 = 32768` (`32767 + 1`), and emits `BC_ADDVV` + `BC_TSETV` for every element `>= 32,768`, consuming **zero** constant-pool entries for arbitrarily large array literals (millions of elements). Guards `last_use_ireg` before `fs->pc--` on trailing `BC_TSETM`, and moves the table back to `orig_treg` at `}`.
     - `L51_OP_SETLIST` in `vm/src/luac51/02_transpiler.inc:1110-1145` similarly synthesizes large array base offsets (`idx0 > 32,767`) in scratch registers (`q = idx0 / 32767`, `r = idx0 % 32767`, `BC_KSHORT` + `BC_MULVV` + `BC_ADDVV`) with zero `kext` allocation, and fixes `SETLIST C=0, B=0` (`> 25,550` multret elements, `511 * 50`) by capturing `setlist_pc = pc51` *before* `pc51++` consumes the `EXTRAARG` word.
  2. **2.22M Extended Constant Pool (`BC_KEXT0..BC_KEXT31` + `GCproto->kext`)**:
     - `GCproto` carries a heap-allocated `TValue *kext` (`sizekext` up to `SJ_KEXT_MAX = 2,097,152 = 32 * 65,536`, `vm/src/lj_bc.h:130-161`).
     - `BC_KEXT0..BC_KEXT31` encode `(op - BC_KEXT0) << 16 | d`, addressing `2,097,152` extended constants on top of `61,440` low GC slots + `65,000` low numeric slots (**`2,223,592` unique constants/function**, 8.5× Lua 5.1's 18-bit `262,143` cap), supported end-to-end across CVM (`vm/src/cvm/`), Copy-and-Patch MJIT (`vm/src/mjit/`), Tier-2 Trace Recorder (`vm/src/lj_record.c`), bytecode verifier (`vm/src/sj_bc_verify.h`), and `.luac` transpiler/dumper (`vm/src/luac51/`).
  3. **Generalized `fs->kpinned` Low-Slot Promotion (`vm/src/lj_parse.c:302-415`)**:
     - Low 16-bit constant pools reserve headroom (`SJ_LOW_KGC_CAP = 61,440`, `SJ_LOW_KN_CAP = 65,000`) so constants past those thresholds spill to `kext` (`SJ_KEXT_FLAG = 0x80000000u`).
     - If an already-spilled GC constant *or numeric constant* (`is_num` flag in `fs->kpinned`) is later required by an instruction that only accepts an 8-bit or 16-bit constant index (e.g., `BC_TGETS`, `BC_TSETM`, `BC_ADDVN`), `const_gc` / `const_num` promotes and pins it into the reserved low-16-bit headroom (`< 65,536`) without duplicating `kt` keys.

---

### A.4 Tail-Call Architecture: `L->sj_tc` Virtual Stack, C-Tail-Call Frame Preservation, `STARVEJIT-2Q` Depth Parity & `recff_metacall`
1. **Per-Thread `L->sj_tc` Virtual Tail-Call Stack (`a3d2c97`, `8ef1e72`, `6f3672b` `STARVEJIT-F`)**:
   - PUC-Rio Lua 5.1 increments `ci->tailcalls` on every Lua tail call and exposes virtual `(tail call)` frames to `debug.getinfo(level)` (`what = "tail"`, `name = ""`, `short_src = "(tail call)"`, `func = nil`), `debug.traceback`, and `getfenv(level)`/`setfenv(level)` (`"no function environment for tail call at level N"`). DST's `scripts/modutil.lua` (`getfenvminfield`), `scripts/strict.lua`, *BBGOAT* (`workshop-3750536829`), and *Auto Refuel* (`workshop-2130351510`) depend on exact frame numbering across tail calls.
   - `lua_State` (`vm/src/lj_obj.h:1120-1134`) embeds `SJTcEntry *sj_tc` (`(slot, count)` pairs) and `TValue *sj_tc_top` (`&stack[top_slot]` or `NULL`), statically asserted at **`offsetof(lua_State, sj_tc_top) < 128`** (`vm/src/lj_asm_x86.h:914`) so Tier-2 `IR_RETF` emits a single `disp8` `CMP` fast path and only calls `lj_vm_sj_tc_prune` when returning past a tail-called frame.
   - Trace snapshots store pending in-trace tail-call increments (`snap->sj_tc_slot[2]`, `snap->sj_tc_cnt[2]`, plus heap side-table `T->sj_tc_ovf` when `> 2` slots tail-call in one trace) and flush them on **both** side exits (`lj_snap_restore`) and normal trace links (`LJ_TRLINK_ROOT` / `STITCH` / `INTERP` / `RETURN`, `STARVEJIT-F`).
2. **C / Fast-Function Tail Calls Preserve Caller Frame & Open Upvalues (`d472a42`, `f28c14b`)**:
   - In PUC-Rio `luaD_precall`, `OP_TAILCALL` collapses the caller frame **only** if `!ttisfunction(func)` resolves to a Lua closure (`isLfunction`); `return c_func(...)` pushes a normal C frame above the Lua caller!
   - StarveJIT's `BC_CALLT` / `BC_CALLMT` check `isluafunc(fn)`: for C functions and `LJLIB_ASM`/`LJLIB_LUA` fast functions, the Lua caller frame is **preserved** (no `BC_UCLO` / `lj_func_closeuv` before the call, keeping caller locals captured as open upvalues alive while `c_func` runs, and keeping `getfenv(1)` / `debug.getinfo(1)` pointing to the Lua caller).
3. **`STARVEJIT-2Q` Lua-vs-C `BC_CALLT` Max-Depth Parity (`deedf2b`)**:
   - PUC-Rio checks `if (++L->nCalls >= LUAI_MAXCALLS)` inside `luaD_precall` **before** `OP_TAILCALL` collapses the Lua frame (`L->ci--`), meaning a tail call at `nCalls == LUAI_MAXCALLS - 1` throws `"stack overflow"` identically whether the callee is a Lua closure or a C function (`loadstring`, `table.concat`, `rawget`).
   - *Info Card* (`workshop-3783735406`, Chilla-VM check `cx:s0101`) binary-searches max recursion depth `D` for `f(n-1)` ending in `return fn(...)` and halts with anti-tamper failure if `D(lua_fn) != D(c_fn)` (`D+1` vs `D`).
   - Fixed across all 3 tiers: CVM (`sj_check_tailcall_depth` in `vm/src/cvm/03_bc_call_ret_loop.inc:378` checks `L->sj_deep_active && L->sj_call_budget <= 0` on `BC_CALLT`/`BC_CALLMT`), MJIT (stencil OSR-exits to CVM when `L->stacksize >= 32768 && L->sj_call_budget <= 0`), and Trace JIT (`lj_record_tailcall` records `peak = J->framedepth + 1` in `J->cur.sj_max_fdepth`), while still allowing `500,000+` O(1) tail-recursive iterations at normal stack depths.
4. **`recff_metacall` Fast-Function Tail-Call Collapse (`STARVEJIT-4A` / `STARVEJIT-4B`, `eed2b27`)**:
   - Fast functions delegating to metamethods via `recff_metacall` (`tostring()` -> `__tostring`, `pairs()` -> `__pairs`, `ipairs()` -> `__ipairs`) replace their own fast-function frame in-place in `vm_call_tail` even when the metamethod is a C/fast function (`type`, `next`, `io.type`, Klei C++ userdata `__tostring`).
   - `vm/src/lj_record.c` splits `lj_record_ff_tailcall()` (`preserve_c_frame = 0`) from bytecode `lj_record_tailcall()` (`preserve_c_frame = 1`), preventing phantom `+1 framedepth / +2 baseslot` shifts during trace recording.

---

### A.5 Self-Contained Pure-C VS2008 `MSVCR90` `strtod`, `STRFMT_F_MSVCR90` & Win64 LLP64 Numeric Parity
- **Why Prometheus Mods Break Under Standard IEEE-754 `strtod` (`STARVEJIT-62`, `15d8bc2`, `d1ea75d`)**:
  - Win64 DST links against Visual Studio 2008's `MSVCR90.dll`. Its `strtod` converts decimal strings through an internal **96-bit / 80-bitmantissa `_LDBL12`** pipeline (`_fltin2` -> `__strgtold12_l` -> `_ld12tod` / `__RoundMan`) rather than Clinger/Eisel-Lemire arbitrary-precision IEEE-754 round-to-nearest-even:
    1. Only the first **25 significant digits** are buffered; when >25 digits exist, digit #25 increments digit #24 if `>= 5` (discarding all remaining digits!).
    2. Pre-rounded 80-bit powers of 10 (`10^±1..7`, `10^±8..56`, `10^±64..448`, `10^±512..4608`) undergo runtime unrounding (`mantissa - 1`) and low-16-bit pre-scaling truncation before an `80×80 -> 96-bit` partial multiply.
    3. `__RoundMan` rounds 64-bit mantissas down to 53-bit `double` using **`round_bit && (sticky_word != 0)`** — meaning exact 80->53-bit halfway ties (`sticky == 0`) **round toward zero (truncate)** instead of round-to-nearest-even!
  - Prometheus-obfuscated mods minted on Win64 DST (e.g., *Colorful Helper* `workshop-2845329337`) encode bytecode dispatch keys as 17-digit float literals like `1.3663645140947707e16` (`MSVCR90` -> `13663645140947706.0` / `0x434845f3915a62bd`; IEEE-754 -> `13663645140947708.0` / `0x434845f3915a62be`, 1-ULP mismatch -> corrupt VM decryption).
- **Zero-CRT-Dependency Implementation (`AGENTS.md` §2.4, `vm/src/sj_msvcr90_strtod.h`, `vm/src/lj_strscan.c`)**:
  - `StarveJIT` never calls `MSVCR90.dll!strtod` or any host CRT conversion API. `vm/src/sj_msvcr90_strtod.h` reproduces the entire VS2008 `_LDBL12` algorithm in pure portable C99 (verified `0 / 257,161` mismatches against real WinSxS `MSVCR90.dll`), gated by `G(L)->sj_msvcr90_strtod` (enabled by `starvejit_set_msvcr90_strtod(L, 1)` in `dst/inject/sj_dst_inject_win64.c:291`).
- **Additional C89 / LLP64 Numeric & Formatting Rules (`78edbe4`, `3d8fc3a`)**:
  - **Huge Decimal Exponents & Embedded NUL (`vm/src/lj_strscan.c`)**: Exponents beyond `STRSCAN_MAXEXP` (`1e1048576` -> `inf`, `1e-1048576` -> `0.0`, `0.<1M zeros>1e10485760` -> `inf`) clamp and overflow/underflow cleanly instead of returning `STRSCAN_ERROR`. In `tonumber(s)` and string-to-number arithmetic coercion (`extended = 0`), scanning stops at the first embedded `\0` (`tonumber("12\0x") == 12`, `"1\0x" + 10 == 11`) like `luaO_str2d` (`strtod` on `const char *`).
  - **Win64 C89 `luaO_str2d` Hex & Special-Token Rules (`sj_strscan_apply_msvcr90` in `vm/src/lj_strscan.c`)**: Under `sj_msvcr90_strtod`, `tonumber` / lexer reject `"inf"`, `"infinity"`, `"nan"`, and hex floats `"0x1p0"`, and parse `"0x..."` hex integers via 32-bit `strtoul` saturation (`UINT32_MAX = 4294967295` *before* unary `-` negation: `tonumber("-0x100000000") == -4294967295` on Win64 LLP64!).
  - **`tonumber(s, base)` (`vm/src/lib_base.c`)**: Self-contained pure-C `unsigned long` base-2..36 parser matching 64-bit LP64 saturation on Linux vs 32-bit LLP64 `ULONG_MAX` saturation + negation on Win64, rejecting C23 `0b` prefixes in base 2.
  - **`STRFMT_F_MSVCR90` & LLP64 Integer Specifiers (`vm/src/lj_strfmt.c`, `vm/src/lj_strfmt_num.c`)**: Under `sj_msvcr90_strtod`, `tostring(num)` and `string.format("%e/%f/%g")` round decimal ties **away from zero** (`printf("%.14g")` tie rule) and emit 3-digit exponents (`1e+005`), while `%d`/`%i`/`%u`/`%o`/`%x`/`%X` truncate to 32-bit `long`/`unsigned long` on `LJ_ABI_WIN`.

---

### A.6 Error Diagnostics, Lexer/Loader Hooks, `\x1bLuaQ` Transpiler/Dumper & Jump-Island Relaxation
- **Forward `symbexec` `lj_debug_slotname` (`STARVEJIT-H8`, `fb2b578`, `vm/src/lj_debug.c:509-573`)**:
  - LuaJIT's backward bytecode scan misattributed temporary registers produced by short-circuit `and`/`or` merges (e.g., DST `scripts/entityscript.lua:211` `return (rawget(t, "inst") or t)(k)` reported `"attempt to call local 't' (a table value)"` instead of Lua 5.1's `"attempt to call a table value"`, and `(c and a or b)(1)` blamed `'a'` instead of `'b'`).
  - `lj_debug_slotname` now runs a forward single-pass symbolic scan from `pc = 1..lastpc` tracking `last_writer[reg]` and taking forward `BC_JMP` branches (`pc < dest && dest <= lastpc`, skipping `BC_UCLO`), matching PUC-Rio `ldebug.c:symbexec` 1-for-1 across CVM, MJIT, and Trace JIT.
- **`.luac` Colon-Method `bad self` & Negative `narg` Error Parity (`STARVEJIT-VB`, `fb2b578`, `vm/src/lj_debug.c:555-562`, `vm/src/lj_err.c:1306-1370`)**:
  - Source `.lua` compiles `obj:sub()` with `+LJ_FR2` spacing at lookup (`BC_MOV slot+2, b; BC_TGETS slot, b`), whereas transpiled `\x1bLuaQ` `OP_SELF` (`vm/src/luac51/02_transpiler.inc:1084-1091`) emits `BC_MOV ra+1, rb; BC_TGETS ra, ra+1` and shifts `self` past `LJ_FR2` at `OP_CALL`. `lj_debug_slotname` matches **both** patterns (`bc_a(mov) == slot + 1 + LJ_FR2` and `bc_a(mov) == slot + 1`) so `.luac` colon errors produce `"calling 'sub' on bad self (string expected, got table)"` (`LJ_ERR_BADSELF`).
  - `lj_err_arg` / `lj_err_argtype` preserve negative/zero `narg` (`#-1`, `#-2` from C `luaL_argerror`) instead of underflowing `unsigned` `narg - 1`, and omit `"to '?'"` when called at top level with no active Lua/C function frame.
- **Permissive Lua 5.1 `\c` String Escapes (`STARVEJIT-H/J/K`, `6f3672b`, `3d8fc3a`, `vm/src/lj_lex.c:248-305`)**:
  - Unrecognized backslash escapes (`\Y`, `\/`, `\.`, `\ `, `\x`, `\u`, `\z`, `\<UTF-8 byte>`) emit literal `c` rather than `"invalid escape sequence"`.
- **Zero-Overhead Jump-Island Relaxation (`STARVEJIT-3Z` `cdc8711` & `STARVEJIT-TJ` `a01f814`, `vm/src/lj_parse.c:2453-2860`, `vm/src/luac51/02_transpiler.inc`)**:
  - Normal functions (`<= 32,767` jump span) pay zero overhead; only when a jump target overflows 16-bit `BCMAX_JMP` does `fs_finish` switch `fs->wide_jmp` on (recording full 32-bit targets in `fs->jtarget32`, with 64-bit bounds-checked `jmp_patch*` chain traversal from `STARVEJIT-TJ`) and invoke `sj_relax_wide_jmps()`.
  - `sj_relax_wide_jmps()` inserts skip-guarded `BC_JMP` trampolines only at `sj_is_safe_island_pos()` boundaries (never splitting paired `CMP+JMP`, `CALLM+TSETM/RETM/FR2`, `UCLO`, or canonical `FORI/FORL`/`ISNEXT/ITERC/ITERL` headers) and lowers `> 32,767`-instruction `for` loops to `BC_LOOP` headers so giant generated/obfuscated state machines still JIT-compile.
- **PUC-Rio `\x1bLuaQ` Demand-Driven Streaming Transpiler & `string.dump()` Emitter (`vm/src/luac51/01..03_*.inc`)**:
  - Accepts standard 12-byte PUC-Rio Lua 5.1 headers (`\x1bLua`, `version=0x51`, `format=0`, `endian=1`, `int=4`, `size_t=4` or `8` auto-detected, `Instruction=4`, `lua_Number=8`, `integral=0`).
  - **Demand-Driven Reader (`STARVEJIT-3J`, `da8ab95`)**: `l51_ensure()` pulls chunks from `lua_Reader` lazily (never eagerly draining past the end of valid binary bytecode or leaking buffers on `lj_err_throw`; cleanup anchored on `ls->sj_l51_root` / `ls->sj_l51_tr` in `lj_lex_cleanup`).
  - **Text-Mode `load(reader)` Lookahead Parity (`STARVEJIT-3J`, `da8ab95`, `vm/src/lj_lex.c:605+`)**: Matches PUC-Rio `f_parser()` (`luaZ_lookahead` + `luaX_setinput`), invoking `reader` **twice** on an empty stream (`""` or `nil` followed by second call) so `debug.sethook(cb, "c")` counts identical call events (`B == 5`).
  - **Key `.luac` Transpiler & `string.dump()` Invariants (`7eda26c`, `9fd35b2`, `0169110`, `1636d00`, `d472a42`, `f28c14b`, `4556930`, `88885cf`)**:
    - Pre-initializes uninitialized local slots (`0..maxstacksize-1`) to `nil` (`BC_KNIL`) when read before write (valid in Lua 5.1 `.luac`).
    - Emits `BC_LOOP` headers at backward `OP_JMP` targets so `while`/`repeat`/obfuscated VM dispatch loops JIT-compile (`0169110`).
    - Pre-aligns chained/adjacent `MULTRES` instructions (`CALL B=0` -> `SETLIST B=0` / `RETURN B=0`, including `SETLIST C=0, B=0` `EXTRAARG` chains) and reconstructs exact 38-opcode `\x1bLuaQ` in `string.dump()` / `lua_dump()` (handling `BC_TSETM` nil holes, `BC_DUP` nested templates, `VARARG_NEEDSARG` implicit `arg`, `__newindex` metamethod register preservation, `BC_FR2`, `BC_KEXT0..31`, and exact `locvars` PC ranges).
  - **DST Precompiled Bytecode Rejection (`d1ea75d`, `vm/src/lj_load.c`)**: Klei's stock DST disables binary bytecode loading (`"<chunkname>: Disallowed functionality in precompiled chunk"`). `G(L)->sj_disallow_bytecode` is enabled by default in `dst/inject/sj_dst_inject.c:313` and `dst/inject/sj_dst_inject_win64.c:285` (overridable via `STARVEJIT_DST_ALLOW_BYTECODE=1`) and disabled (`0`) in standalone `luajit` CLI.
- **`debug.sethook` Call-Hook Dispatch & ~200k Trace-Flush Storm Short-Circuit (`da8ab95`, `a01f814`)**:
  - When `(g->hookmask & HOOK_EVENTMASK) != 0`, `lj_dispatch_call` (`vm/src/lj_dispatch.c`) routes `BC_FUNCF`/`BC_FUNCV` to non-hotcounting `BC_IFUNCF`/`BC_IFUNCV` so active debug hooks never trigger JIT recording or miss `"c"` call events.
  - `lj_trace_flushall()` (`vm/src/lj_trace.c:1719+`, `STARVEJIT-KY/KS/PW/PM/QA`) returns in **O(1)** when `J->freetrace <= 1 && J->mcarea == NULL && g->sj_mjit == NULL` (turning *Xuan'er* `3014076942`'s ~200,000 per-byte `debug.sethook` toggles during `main_loader` decryption into no-ops) and applies progressive hotcount cooldown backoff (`hotloop * 4..64`, up to `3,584`) after `>= 32` consecutive low-yield trace flushes.

---

### A.7 Tables, `VARARG_NEEDSARG`, Shared `WorldSim` PCG32 `math.random` & Klei VFS Hooks
1. **Bit-for-Bit `pairs()` / `next()` Iteration Order Parity (`9e76cf2`, `2495f3d`, `3d8fc3a`)**:
   - **String Hash (`vm/src/lj_str.c:401-410`, `vm/src/lj_tab.h:43`)**: `sj_lua51_strhash(str, len)` computes PUC-Rio Lua 5.1's exact stepped XOR/shift hash (`h = len; step = (len >> 5) + 1; h ^= (h << 5) + (h >> 2) + (uint8_t)str[l1 - 1]`) into `GCstr->sid` (used by `hashstr(t, s)`), while `GCstr->hash` retains LuaJIT's seeded ARX hash for string interning security.
   - **Number Hash (`vm/src/lj_tab.h:47-51`, `vm/src/lj_asm_x86.h`)**: `hashnum` returns `&node[0]` for `0.0`/`-0.0` and `&node[(lo + hi) % (hmask | 1u)]` otherwise (matching PUC-Rio `lnumhash`, with x86_64 `DIV` `RAX`/`RDX` eviction handled in `asm_href`, `1268c74`).
   - **Key `0` Excluded from Array Part (`vm/src/lj_tab.h:133`)**: `#define inarray(t, key) ((MSize)(key) > 0u && (MSize)(key) < (MSize)(t)->asize)` — key `0` always lives in the hash part so `next()` visits array keys `1..asize-1` first and key `0` in hash-node order.
   - **Single-Hash-Entry Table Literal (`SJ_TNEW_SINGLE = 0x800u`, `vm/src/lj_parse.c:3409`, `vm/src/lj_tab.c`)**: PUC-Rio allocates `2^0 = 1` hash node (`hmask = 0`) for `{ a = 1 }`, whereas GC64 LuaJIT requires `hbits >= 1` (`2` physical nodes) for free-node pointers. `SJ_TNEW_SINGLE` sets `hmask = 0` (`sj_freetop_ofs = 1`) on 1-key hash literals so single-key insertion/rehash sequence matches Lua 5.1 bit-for-bit.
   - **Dead Collectable Keys During Traversal (`sj_tab_deadkey`, `vm/src/lj_tab.h:99-102`)**: When an entry's value is set to `nil` and GC traverses the table, collectable keys are marked `key->u64 |= ~LJ_GCVMASK` (nil tag + preserved pointer payload) so `next(t, deleted_k)` still finds the predecessor slot instead of throwing `"invalid key to 'next'"`.
   - **Hidden-Class `SJShape` Iteration Order & `STARVEJIT_TNEW_PRESIZE = 0`**: Shaped OOP tables iterate via `sh->order[]` (exact Lua 5.1 hash-bucket order), and both DST injectors call `starvejit_set_tnew_presize(L, 0)` (`dst/inject/sj_dst_inject.c:134,307`, `dst/inject/sj_dst_inject_win64.c:279,459`) so allocation-site table pre-sizing never changes `hmask` or `pairs()` order in DST.
2. **Sparse Table `#t` & `{ f() }` Multi-Return Length Parity (`a09e49f`, `vm/src/lj_tab.c`, `tests/conformance/core/test_sparse_tables.lua`)**:
   - DST's `Container:FindItem` (chest sparse slots `{[1]=a, [5]=b}`) and `WormBrain` food selection rely on PUC-Rio `luaH_getn`'s exact binary-search boundary when `array[asize - 1]` is `nil` or trailing `f()` returns `nil`s (`BC_TSETM` updates/trims array slots without leaving phantom non-nil lengths).
3. **`VARARG_NEEDSARG` Implicit `arg` Table (`a719d9d`, `vm/src/lj_parse.c`, `vm/src/luac51/02_transpiler.inc`, `vm/src/cvm/03_bc_call_ret_loop.inc`)**:
   - Non-`...`-referencing vararg functions (`function f(a, ...) print(arg.n, arg[1]) end` or `.luac` `is_vararg == 3` `VARARG_HASARG | VARARG_NEEDSARG`) materialize the Lua 5.1 `arg = { ..., n = select("#", ...) }` local table across `.lua`, `.luac`, CVM, MJIT, Trace JIT, and `string.dump()`.
4. **Klei Shared `WorldSim` PCG32 `math.random` / `math.randomseed` (`a719d9d`, `1268c74`, `8ef1e72`, `dst/inject/sj_dst_inject*.c`, `vm/src/lj_prng.c`, `vm/src/lib_math.c`)**:
   - Undocumented DST engine quirk: Klei patched DST's `lmathlib.c` to route `math.random` and `math.randomseed` through **Klei's thread-local PCG32 PRNG** (`off_klei_srand` / `off_klei_rand`, divisor `4294967295.0 = 2^32 - 1`), which is **shared with C++ `WorldSim`**! Both Linux and Win64 DST injectors bind `starvejit_set_prng_hooks(klei_srand, klei_rand, 4294967295.0)` for 100% seed/worldgen parity, and `math_randomseed` casts via `(unsigned int)(int64_t)num` (`8ef1e72`) so seeds `>= 2^31` (e.g. `os.time()` / `3e9`) do not saturate to `INT32_MIN` on x86_64 `cvttsd2si`.
5. **Klei 3-Layer C++ Virtual Filesystem (`systemlib/kleifile.cpp` / `TheSim`) & `unsafedata` Redirection (`STARVEJIT-3D/3F`, `1b8847b`, `dst/inject/sj_dst_inject.c`, `dst/inject/sj_dst_inject_win64.c`, `dst/inject/sj_dst_bindings.c`)**:
   - **Layer 1 — `dofile` / `loadfile` / `luaopen_package` VFS Mounts & Steam UGC Precedence:** DST mounts `databundles/*.zip` (`scripts.zip`), `<DST>/data/`, and Steam Workshop V2 UGC mods (`steamapps/workshop/content/322330/<id>/`) inside Klei's C++ virtual filesystem (`KleiFile` / `TheSim`), NOT raw OS relative paths, and syncs `package.preload` with DST's `_G._PRELOAD`. StarveJIT routes `_G.loadfile`, `_G.dofile`, and `luaopen_package` in DST mode through Klei's VFS-backed `orig_luaL_loadfile` and `orig_luaopen_package`. **Crucial UGC Precedence Quirk:** Whenever `steam.exe` is running, subscribed Workshop V2 UGC mods (`workshop-<id>`) are mounted directly from Steam's UGC cache (`steamapps/workshop/content/322330/<id>`), **overriding** any local `<DST>/mods/workshop-<id>` folder!
   - **Layer 2 — `stdlib.luaopen_io` (`io.open` / `io.lines`) & `KleiFile::SetPathRedirect("unsafedata/", GetUnsafeDataDir())`:** Disassembling `dontstarve_steam_x64.exe` (`systemlib/kleifile.cpp` + `<DST>/data/unsafedata_readme.txt`) proves that at engine startup, Klei registers a global VFS prefix redirect rewriting `"unsafedata/<rest>"` — for **both reads and writes** — *before* walking `<DST>/data/`:
     - **Windows / Proton Client:** `<persistent_storage_root>/<conf_dir>/[<steam_account_id>/]client_save/unsafedata/<rest>` (default `Documents/Klei/DoNotStarveTogether/<userid>/client_save/unsafedata/`, honoring `-persistent_storage_root` incl. `APP:Klei/` and `-conf_dir`).
     - **Linux / macOS Client:** `~/.klei/DoNotStarveTogether/<userid>/client_save/unsafedata/` or `~/Documents/Klei/DoNotStarveTogether/<userid>/client_save/unsafedata/`.
     - **Dedicated Server:** `<persistent_storage_root>/<conf_dir>/<cluster>/<shard>/save/unsafedata/` (or `<cluster>/<shard>/unsafedata/`).
     - `resolve_io_path` rejects any path component after `unsafedata/` starting with `'.'` (`[Lua] io refused [%s]: a part after unsafedata/ starts with '.'`) and restricts write mode (`"w"`) exclusively to flat `unsafedata/` files (`.txt`, `.tex`, `.xml`, `.png`, `.json`). **Lua `io.open("unsafedata/...")` NEVER reads from or writes to `<DST>/data/unsafedata/`!**
   - **Layer 3 — `<DST>/data/unsafedata/fileforpackaging` Integrity Hash & Standalone Test-Mock Caveat:** `<DST>/data/unsafedata/` exists in the installation directory solely to hold Klei's static packaging sentinel `<DST>/data/unsafedata/fileforpackaging`, which is verified by DST's startup integrity check (missing or dirty `<DST>/data/` triggers the `"Game File Hash Mismatch"` / `"游戏文件哈希值不匹配"` screen). Never write runtime files into `<DST>/data/unsafedata/`, and never confuse `dst/inject/sj_dst_bindings.c`'s `l_sandboxed_io_open` (a standalone non-DST C-API test mock used only by `tests/dst/test_dst_bindings.c`) or host `lua5.1` relative `fopen()` with real DST's `stdlib.luaopen_io` VFS!

---

### A.8 Encrypted / Obfuscated Mod Anti-Tamper Catalogue & `DontStarveLuaJIT2` 3.6.x Isolated Plugin Host
1. **Verified Encrypted / Obfuscated Mod Anti-Tamper Mechanisms (`docs/encrypted-mods.md`, `tests/conformance/core/test_encrypted_mod_quirks.lua`)**:
   - **【璇儿】Xuan'er (`workshop-3014076942`, v6.2.5)**:
     - *(a) Folder-name `76942` anti-tamper check*: Checks its own `modname` / folder name for the Workshop ID suffix `76942` (must be staged/junctioned under `workshop-3014076942`, `tests/dst_gameplay/win64_gui/dedi_heavy_mods_1504.ps1:71-78`).
     - *(b) Empty-reader `B == 5` call-hook probe (`STARVEJIT-3J`)*: Installs `debug.sethook(y, "c")`, calls `load(function() end)` (returning `nil`), removes hook, and computes decryption stride from the exact hook invocation count (`B == 5`: `load`, `reader#1`, `reader#2`, `gethook`, `sethook`). Getting `B == 4` shifts the decryption key and causes an infinite 150s -> 5.8 GiB OOM loop!
     - *(c) ~200,000 `debug.sethook` per-byte decryption storm (`STARVEJIT-KY/KS/PW/PM/QA`)*: `main_loader` toggles `debug.sethook` ~200,000 times during chunked decryption, requiring O(1) empty-cache short-circuit in `lj_trace_flushall()`.
   - **Info Card / 信息卡 (`workshop-3783735406`, Chilla-VM v1.1)**:
     - *(a) `cx:d` call-hook counter*: Counts `"c"` hook events across Lua closures while hot loops execute (`da8ab95` `BC_IFUNCF`/`BC_IFUNCV` routing).
     - *(b) `cx:s0101` Lua-vs-C tail-call stack depth binary search (`STARVEJIT-2Q`)*: Binary-searches max call depth `D` ending in `return fn(...)` and asserts `D(lua_fn) == D(loadstring) == D(table.concat) == D(rawget)`.
     - *(c) Runtime identity probe*: Rejects `_G.jit ~= nil`, `_G.ffi ~= nil`, or `_VERSION ~= "Lua 5.1"`.
   - **五彩助手 / Colorful Helper (`workshop-2845329337`, Prometheus VM)**:
     - Encodes VM state transitions as 17-digit decimal float literals (`1.3663645140947707e16`) whose least-significant bit depends on VS2008 `MSVCR90.dll!strtod`'s `_LDBL12` 80->53-bit halfway tie-toward-zero truncation (`STARVEJIT-62`, `vm/src/sj_msvcr90_strtod.h`), plus inspects `_G.bit` expecting Klei's unsigned 32-bit `Luna<Bit>`.
   - **能力勋章 / Functional Medal (`workshop-1909182187`, `medal_mysterious.lua` Prometheus VM) + ActionQueue RB3 (`workshop-3479690934`)**:
     - Prometheus wraps obfuscated locals in `__concat` proxy tables (`(Y_ .. "ZM")(arg)`); when *ActionQueue RB3* evaluates box-select planting actions inside a **yieldable preview coroutine** (`cframe_canyield(L->cframe) != 0`), Tier-1 MJIT's `mjit_h_cat` MUST check `cframe_canyield` and OSR-exit to CVM **before** `lj_meta_cat` mutates `L->base[rb..rc]` in place (`STARVEJIT-A8`, `56c6c35`).
   - **丰收秘境 / Harvest Mysterious Realm (`workshop-3609964985`, custom `poly_block` cipher)**:
     - Runs tight polynomial 64-bit arithmetic decryption loops on Win64 where high virtual addresses (>4 GiB) + per-trace cold tail stubs caused `asm_fuseloadk64` RIP-displacement miscalculation when checked against `as->mctop` instead of `as->mctoporig` (`STARVEJIT-1W`, `df5e8bc`).
2. **`DontStarveLuaJIT2` 3.6.x Isolated Native Plugin Host (`dst/plugins/01_fs_discovery.inc` .. `05_loader.inc`, `dst/plugins/sj_dst_plugins.c`, commits `cdc8711`, `09b3db9`, `88885cf`, `735a30b`)**:
   - **Layer 1 Zero-Leakage Sandbox (`04_sandbox.inc`)**: Stores `ffi`, `bit`, `jit`, `table.new`, `table.clear`, `string.buffer`, and unsandboxed `os` (`getenv`, `execute`, `remove`, `rename`, `tmpname`, `exit`) in a private `LUA_REGISTRYINDEX` table (`_STARVEJIT_PLUGIN_PRIV`). Only plugin chunks executed through `ctx:import()` receive a proxy environment (`__index` -> `_G`) with scoped `G(L)->sj_ffi_lex_allow` (`1LL`/`1ULL`/`1i` cdata literals enabled only during plugin parsing and restored on error unwind). Encrypted mods in `_G` continue to see `_G.ffi == nil`, `_G.jit == nil`, `package.loaded.ffi == nil`.
   - **Layer 2 `plugin.json` Loader & Coexistence (`01_fs_discovery.inc`, `02_json.inc`, `03_io2.inc`, `05_loader.inc`)**: Discovers `mods/*/plugin.json` (`schema == 1`) for enabled mods in `modsettings.lua`, runs Kahn topological sort on `depends` / `optional_depends` / `load_before` / `conflicts`, exposes `ctx` (`register`, `get`, `import`, `io2`, `DS_LUAJIT_VERSION = "3.6.8"`, `DS_LUAJIT_PLUGIN_API_VERSION = 1`), skips WorldGen worker states (`WORLDGEN_MAIN`), skips if `DontStarveLuaJIT2` (`Injector.dll` / `frida-gum.dll`) or conflicting local `bin64/` proxy DLLs (`dinput8.dll`, `dxgi.dll`, `d3d9.dll`, `d3d11.dll`, `xinput1_3.dll`, `winmm.dll`) are active, and hands off `DrawAnimFrame` prologue cleanly when `dst_animation_tween` (`workshop-3844633071`) hooks it.

---

## Part B: Complete Issue Postmortem Inventory (Git History Audit)

### 1. `STARVEJIT-A8` — Yieldable Coroutine `__concat` Stack Corruption in Tier-1 MJIT
- **ID / Commit / Context**: `STARVEJIT-A8` · commit `56c6c35` (`v1.2.13`) · Live user crash with *Functional Medal / 能力勋章* (`workshop-1909182187`, `medal_mysterious.lua` Prometheus VM) + *ActionQueue RB3* (`workshop-3479690934`) box-select planting.
- **Exact Symptom / Error**: `[string "../mods/workshop-1909182187/scripts/medal_mysterious.lua"]:1: attempt to call a string value` during ActionQueue RB3 rectangular crop planting preview.
- **Root Cause**: Prometheus wraps locals in `__concat`-boxed proxy tables (`(Y_ .. "ZM")(arg)`). When RB3 evaluated valid actions inside a yieldable coroutine (`cframe_canyield(L->cframe) != 0`), Tier-1 MJIT's `mjit_h_cat` called `lj_meta_cat(L, L->base + rb, rc - rb + 1)` **before** checking `cframe_canyield`. `lj_meta_cat` coalesced adjacent string/number operands in place on `L->base[rb..rc]` and returned a metamethod `BCIns *`; `mjit_h_cat` then took the yieldable OSR-exit (`pc_next - 1`) to retry `BC_CAT` in CVM on the already-overwritten stack slots, yielding a raw string instead of the callable proxy.
- **Invariant / Fix**: Check `cframe_canyield(L->cframe)` at the top of `mjit_h_cat` and OSR-exit (`L->sj_mjit_osr_pc = pc_next - 1; return 2;`) **before** invoking `lj_meta_cat` so `L->base[rb..rc]` is untouched (`vm/src/mjit/02_runtime_helpers.inc`).
- **Verified Regression Test(s)**: `tests/conformance/mjit/test_sentry_mjit_err.lua`, `tests/dst_gameplay/win64_gui/dedi_heavy_mods_1504.ps1`.

### 2. `STARVEJIT-H8` — PUC-Rio `symbexec`-Style `lj_debug_slotname` Error Attribution
- **ID / Commit / Context**: `STARVEJIT-H8` · commit `fb2b578` (`v1.2.13`) · Sentry report from DST `scripts/entityscript.lua:211` (`return (rawget(t, "inst") or t)(k)`).
- **Exact Symptom / Error**: StarveJIT threw `"attempt to call local 't' (a table value)"` where stock DST Lua 5.1.4 threw `"attempt to call a table value"` (and for `local x = (c and a or b)(1)` blamed `'a'` instead of `'b'`).
- **Root Cause**: LuaJIT's backward scan from `err_pc` walked past short-circuit `BC_JMP` targets into only one arm of `and`/`or` expressions, misattributing merged temporary registers to a local variable copied in an earlier branch.
- **Invariant / Fix**: Rewrote `lj_debug_slotname` (`vm/src/lj_debug.c`) as a forward single-pass symbolic execution (`ldebug.c:symbexec` style) from `pc = 1..lastpc` tracking `last_writer[reg]` and following forward `BC_JMP`s (`pc < dest && dest <= lastpc`, ignoring `BC_UCLO`).
- **Verified Regression Test(s)**: `tests/conformance/mjit/test_sentry_mjit_err.lua`, `tests/conformance/core/test_dst_lua51_surface.lua`.

### 3. `STARVEJIT-VB` — `\x1bLuaQ` `.luac` Colon-Method `bad self` & Negative `narg` Error Parity
- **ID / Commit / Context**: `STARVEJIT-VB` · commit `fb2b578` (`v1.2.13`) · Precompiled `\x1bLuaQ` mod chunks & C API `luaL_argerror` negative indices.
- **Exact Symptom / Error**: Calling `({}):sub(1)` inside a transpiled `.luac` chunk produced `"bad argument #1 to 'sub' (string expected, got table)"` instead of `"calling 'sub' on bad self (string expected, got table)"`; `luaL_argerror(L, -1, ...)` underflowed unsigned `narg` and printed `"to '?'"` at top level.
- **Root Cause**: `.luac` `OP_SELF` transpiles to `BC_MOV ra+1, rb; BC_TGETS ra, ra+1` (no `+LJ_FR2` gap at lookup, unlike `.lua`'s `BC_MOV slot+1+LJ_FR2, b`), so `lj_debug_slotname` missed `"method"` classification; `lj_err_arg` subtracted `1` from unsigned `narg` before checking `< 0`.
- **Invariant / Fix**: Matched both `slot + 1 + LJ_FR2` and `slot + 1` receiver `BC_MOV` encodings in `lj_debug_slotname` (`vm/src/lj_debug.c`), preserved `narg <= 0` formatting, and suppressed `"to '?'"` when frameless in `err_argmsg` / `lj_err_argtype` (`vm/src/lj_err.c`).
- **Verified Regression Test(s)**: `tests/conformance/mjit/test_sentry_mjit_err.lua`, `tests/conformance/core/test_dst_lua51_surface.lua`.

### 4. `STARVEJIT-KY` / `KS` / `PW` / `PM` / `QA` — ~200k `debug.sethook` Trace-Flush Storm O(1) Short-Circuit
- **ID / Commit / Context**: `STARVEJIT-KY`, `STARVEJIT-KS`, `STARVEJIT-PW`, `STARVEJIT-PM`, `STARVEJIT-QA` · commit `a01f814` (`v1.2.13`) · *Xuan'er* (`workshop-3014076942`) `main_loader` per-byte hook decryption storm.
- **Exact Symptom / Error**: Multi-second boot stalls / trace-cache thrashing when obfuscated loaders invoke `debug.sethook` ~200,000 times consecutively.
- **Root Cause**: Every `lua_sethook` transition called `lj_trace_flushall(L)`, which unconditionally walked all `GCproto` objects (`lj_BC_FUNCF` unpatching), reset `hotcount[]`, and tore down MCode state even when zero traces or MJIT units existed.
- **Invariant / Fix**: Added O(1) early return in `lj_trace_flushall()` (`vm/src/lj_trace.c`) when `J->freetrace <= 1 && J->mcarea == NULL && g->sj_mjit == NULL`, plus progressive hotcount cooldown backoff (`hotloop * 4..64`, up to `3,584`) after `>= 32` consecutive low-yield flushes (`J->sj_flush_storm`).
- **Verified Regression Test(s)**: `tests/conformance/jit/test_sentry_trace_parse.lua`, `tests/c_api/vm/test_r28_bridge_c.c`.

### 5. `STARVEJIT-TJ` — Wide-Jump Chain 64-Bit Bounds Hardening in `lj_parse.c`
- **ID / Commit / Context**: `STARVEJIT-TJ` · commit `a01f814` (`v1.2.13`) · Sentry report during giant/obfuscated chunk compilation.
- **Exact Symptom / Error**: Signed 32-bit overflow / out-of-bounds `fs->bcbase[list]` dereference when patching wide jump lists (`jmp_next`, `jmp_patch`, `jmp_patchval`, `jmp_patchins`, `jmp_append`, `jmp_novalue`).
- **Root Cause**: Jump-list chain links computed `list + offset` in 32-bit `BCPos` without guarding `>= fs->pc` when `wide_jmp` / large bytecode buffers approached 16-bit delta limits.
- **Invariant / Fix**: Widened `jmp_next()` arithmetic to signed `int64_t` and validated `< (int64_t)fs->pc` at every jump-list hop in `vm/src/lj_parse.c`.
- **Verified Regression Test(s)**: `tests/conformance/jit/test_sentry_trace_parse.lua`.

### 6. `STARVEJIT-T3` / `STARVEJIT-10K` — Transactional OOM-Safe `lj_tab_resize`
- **ID / Commit / Context**: `STARVEJIT-T3`, `STARVEJIT-10K` · commit `b5fb2a8` (`v1.2.13`) · Sentry OOM unwind report during large table growth.
- **Exact Symptom / Error**: Half-mutated `GCtab` (`t->array = newarray` with old `hmask` or dangling `oldnode`) after `newhpart` threw `LUA_ERRMEM`, crashing subsequent `pairs()` or GC sweep.
- **Root Cause**: Upstream LuaJIT mutates `t->array` / `t->asize` before allocating `newhpart` in `lj_tab_resize`.
- **Invariant / Fix**: Pre-allocate both new array and new hash buffers before mutating `t`, freeing `newarray` cleanly if `newhpart` throws OOM (`vm/src/lj_tab.c`).
- **Verified Regression Test(s)**: `tests/conformance/gc/test_sentry_gc_slab.lua`.

### 7. Strict Lua 5.1.4 Lexer / Stdlib / Win64 LLP64 Format & `tonumber` Audit (`v1.2.8`)
- **ID / Commit / Context**: Commits `3d8fc3a`, `273efbd`, `f1d82ca`, `56ca0ba`, `722f9df`, `fdff606` (`v1.2.8`) · Comprehensive differential audit against PUC-Rio Lua 5.1.4 (LP64 Linux & VS2008 LLP64 Win64).
- **Exact Symptom / Error**: Mods or scripts probing Lua 5.2/LuaJIT syntax (`goto`, `0b11`, `0x1.fp2`, `1_000`, `1LL`, `\x41`, `\u{}`, `\z`, `;;`, UTF-8 BOM/`#!` in `loadstring`) or 5.2 stdlib (`debug.upvalueid`, `table.move`, `load("str")`, `string.rep` 3rd arg, `%g` class, `%a/%p` format) or Win64 `MSVCR90` `tostring(num)` ties / `0x...` 32-bit hex saturation observed LuaJIT behavior instead of DST Lua 5.1.4.
- **Root Cause**: LuaJIT 2.1 enables Lua 5.2/BitOp/FFI lexer tokens and stdlib extensions unconditionally and uses IEEE ties-to-even formatting and 64-bit hex parsing.
- **Invariant / Fix**: Gated all non-5.1 lexer tokens behind `lj_lex_51(ls)` (`vm/src/lj_lex.c`, `vm/src/lj_parse.c`; `1LL`/`1ULL`/`1i` scoped exclusively to `G(L)->sj_ffi_lex_allow` in `dst/plugins/04_sandbox.inc`), scrubbed 5.2 stdlib extensions (`vm/src/lib_base.c`, `lib_debug.c`, `lib_string.c`, `lib_table.c`, `lib_coroutine.c`), added shared `ls->level = G(L)->sj_nccalls` 200 syntax/LHS cap, implemented pure-C LP64/LLP64 `tonumber(s, base)` & Win64 C89 `sj_strscan_apply_msvcr90` (`vm/src/lj_strscan.c`), and added `STRFMT_F_MSVCR90` ties-away-from-zero + 32-bit LLP64 integer specifiers (`vm/src/lj_strfmt.c`, `vm/src/lj_strfmt_num.c`).
- **Verified Regression Test(s)**: `tests/conformance/core/test_dst_lua51_surface.lua`, `tests/conformance/core/test_dst_limits_parity.lua`, `tests/c_api/plugins/test_dst_plugins.c`.

### 8. Giant 20+ MB Cave Save `map_fn` (`>524,288` Constants) & 17 Hardcoded Limits Alignment (`v1.2.7`)
- **ID / Commit / Context**: Commit `88885cf` (`v1.2.7`) · Bilibili / Workshop player bug report loading a 20.5 MB Cave save (`session/...`, 655,360 `undertile` array elements + 72,309 `{x, y}` `flattenedPoints` tables) + full 17-limit DST audit.
- **Exact Symptom / Error**: Cave shard failed to load world save with `has more than 524288 constants`; `.lua` functions using 200 locals + 48 call args (`249` Lua 5.1 slots) or `.luac` functions with `maxstacksize == 250` failed under GC64 `LJ_FR2=1`; `string.match` failed on deep patterns at depth 200; `LUAI_MAXCCALLS = 200` was not enforced across fastfuncs/MJIT.
- **Root Cause**: (1) `expr_table` emitted 1 `BC_KNUM` constant per array element once `narr > 32,767`; (2) `BC_KEXT0..7` capped `kext` at `524,288` and `const_num` could not pin `kext` numbers into low 16-bit slots (`kpinned`); (3) `.luac` `L51_OP_SETLIST` with `C=0, B=0` (`>25,550` multret elements) indexed `mr_prod_reg[pc51]` after incrementing `pc51++` onto `EXTRAARG`; (4) GC64 `LJ_FR2` consumed 2 slots/call inside a 250-slot cap; (5) `LJ_MAX_PATDEPTH` shared `LJ_MAX_XLEVEL = 200`.
- **Invariant / Fix**: (1) Zero-constant running register counter (`BC_ADDVV` + `BC_TSETV`) in `expr_table` (`vm/src/lj_parse.c`) and `L51_OP_SETLIST` (`vm/src/luac51/02_transpiler.inc`) for `narr >= 32,768`; (2) 4× expansion to `BC_KEXT0..BC_KEXT31` (`2,097,152` `kext` -> `>2.22M` constants, `vm/src/lj_bc.h`, `cvm/`, `mjit/`, `lj_record.c`, `luac51/`) + numeric `fs->kpinned`; (3) `setlist_pc = pc51` fix before `EXTRAARG` skip in `vm/src/luac51/02_transpiler.inc`; (4) `LJ_MAX_SLOTS = 254` + `call_holes` + `list_slots` + `BC_FR2` compaction + lazy `.luac` scratch (`vm/src/lj_parse.c`, `vm/src/luac51/02_transpiler.inc`, `03_emitter_dump.inc`); (5) `LUAI_MAXCCALLS = 200` / `225` (`g->sj_nccalls`) + MJIT `sj_mjit_cdepth >= 64` CVM fallback + `LJ_MAX_PATDEPTH = 4096` (`vm/src/lj_def.h`, `vm/src/lib_string.c`).
- **Verified Regression Test(s)**: `tests/conformance/core/test_giant_save_constants.lua`, `tests/conformance/core/test_dst_limits_parity.lua`.

### 9. Huge Decimal Exponents (`1e1048576`) & Embedded-NUL `tonumber("12\0x")` Parity (`v1.2.6`)
- **ID / Commit / Context**: Commit `78edbe4` (`v1.2.6`) · Numeric edge-case conformance audit vs PUC-Rio Lua 5.1.4.
- **Exact Symptom / Error**: `tonumber("1e1048576")` returned `nil` (instead of `inf`), `tonumber("1e-1048576")` returned `nil` (instead of `0`), and `tonumber("12\0x")` returned `nil` (instead of `12`).
- **Root Cause**: LuaJIT's `lj_strscan_scan` rejected raw decimal exponents exceeding `STRSCAN_MAXEXP` (`1 << 20`) before adjusting for leading fractional zeros, and checked total `GCstr->len` instead of C-string NUL termination in non-lexer conversions.
- **Invariant / Fix**: Clamped huge decimal exponents after fractional-digit adjustment so overflow yields `±Inf` and underflow yields `±0.0` (including pure-C `sj_msvcr90_strtod`), and terminated `extended = 0` string scans at embedded `\0` (`vm/src/lj_strscan.c`).
- **Verified Regression Test(s)**: `tests/conformance/core/test_encrypted_mod_quirks.lua`, `tests/conformance/core/test_dst_lua51_surface.lua`.

### 10. `STARVEJIT-62` & Pure-C `sj_msvcr90_strtod.h` + `luaO_chunkid` + Precompiled Bytecode Rejection (`v1.2.4` -> `v1.2.5`)
- **ID / Commit / Context**: `STARVEJIT-62` · commits `15d8bc2` (`v1.2.4`) & `d1ea75d` (`v1.2.5`) · *Colorful Helper / 五彩助手* (`workshop-2845329337`, Prometheus VM) + Win64 CRT independence audit.
- **Exact Symptom / Error**: *Colorful Helper* crashed during Prometheus VM bootstrap on Win64 due to 1-ULP float literal rounding (`1.3663645140947707e16`) and `_G.bit` leakage; `debug.getinfo` `[string "..."]` `short_src` truncation differed on `\t`/control chars and length (43 vs 63); `loadstring("\27LuaQ...")` succeeded inside DST where stock DST rejects binary chunks.
- **Root Cause**: Prometheus constants were minted with VS2008 `MSVCR90.dll!strtod` (`_LDBL12` 80->53-bit halfway ties truncated toward zero); `v1.2.4` initially called `MSVCR90.dll!strtod` on Win64, violating cross-platform determinism and host-CRT isolation; `lj_debug_shortsrc` stripped `< 32` control chars unlike `luaO_chunkid`.
- **Invariant / Fix**: Replaced external CRT delegation with pure-C99 `vm/src/sj_msvcr90_strtod.h` (`0 / 257,161` mismatches vs WinSxS `MSVCR90.dll`, enabled via `starvejit_set_msvcr90_strtod(L, 1)` in `dst/inject/sj_dst_inject_win64.c`), removed `luaopen_bit` from `sj_dst_openlibs()`, matched `luaO_chunkid` (`LUA_IDSIZE = 60` / `MAXSRC = 80`) in `vm/src/lj_debug.c` & `vm/src/lj_lex.c`, and added `G(L)->sj_disallow_bytecode` in `vm/src/lj_load.c` (ON in DST injectors, OFF in CLI).
- **Verified Regression Test(s)**: `tests/conformance/core/test_encrypted_mod_quirks.lua`.

### 11. `STARVEJIT-3D` / `STARVEJIT-3F` — Klei VFS `dofile`/`loadfile` & `luaopen_package` (`v1.2.3`)
- **ID / Commit / Context**: `STARVEJIT-3D`, `STARVEJIT-3F` · commit `1b8847b` (`v1.2.3`) · *Island Adventures* (`workshop-3435352667` / `workshop-1467214795`) Steam Workshop V2 UGC virtual paths.
- **Exact Symptom / Error**: `cannot open ../mods/workshop-3435352667/modworldgenmain.lua: No such file or directory` when loading UGC mods stored outside raw `mods/` filesystem directories or inside `databundles/*.zip`.
- **Root Cause**: StarveJIT's `lib_base.c` `loadfile`/`dofile` and `lib_package.c` used OS `fopen()` instead of Klei's C++ VFS (`TheSim`) `luaL_loadfile` and `luaopen_package` (`_PRELOAD` sync).
- **Invariant / Fix**: Routed `_G.loadfile` and `_G.dofile` through Klei's `orig_luaL_loadfile` and called Klei's `orig_luaopen_package` in `dst/inject/sj_dst_bindings.c`, `dst/inject/sj_dst_inject.c`, and `dst/inject/sj_dst_inject_win64.c`.
- **Verified Regression Test(s)**: `tests/dst/test_dst_bindings.c`, `tests/conformance/core/test_dst_engine_quirks.lua`.

### 12. `STARVEJIT-4A` / `STARVEJIT-4B` — `recff_metacall` Fast-Function Tail-Call Frame Collapse (`v1.2.2`)
- **ID / Commit / Context**: `STARVEJIT-4A`, `STARVEJIT-4B` · commit `eed2b27` (`v1.2.2`) · Win64 client/server crash when tracing `tostring(ud)` / `pairs()` / `ipairs()` with C or fast metamethods.
- **Exact Symptom / Error**: Access violation / bad `KBASE` (`g->tmptv2`) in `lj_BC_GGET` after side exit (`4A`), or `0xffffffff` unsigned underflow in `canonicalize_slots` (`baseslot == 0`) during `lj_record_stop(LJ_TRLINK_RETURN)` (`4B`).
- **Root Cause**: `recff_metacall_cp()` called `lj_record_tailcall()`, which took StarveJIT's `!isluafunc(fn)` caller-preserving `BC_CALLT` branch (`+1 framedepth, +2 baseslot`) even though `vm_call_tail` replaces the fast-function frame in-place.
- **Invariant / Fix**: Split `lj_record_ff_tailcall()` (`preserve_c_frame = 0`) from bytecode `lj_record_tailcall()` (`preserve_c_frame = 1`) in `vm/src/lj_record.c` and `vm/src/lj_ffrecord.c`.
- **Verified Regression Test(s)**: `tests/conformance/core/test_metacall_tailcall.lua`.

### 13. `DontStarveLuaJIT2` 3.6.x Isolated Plugin Host, Conflicting Proxy Guard & `dst_animation_tween` Handoff (`v1.2.0`, `v1.2.2`, `v1.2.7`, `v1.2.10`)
- **ID / Commit / Context**: Commits `cdc8711` (`v1.2.0`), `09b3db9` (`v1.2.2`), `88885cf` (`v1.2.7`), `735a30b` (`v1.2.10`) · Native FFI Workshop mods (*dst_animation_tween* `workshop-3844633071`, *rawinputcamera*, etc.) coexisting with encrypted mods.
- **Exact Symptom / Error**: Native `plugin.json` mods required LuaJIT `ffi`/`bit`/`jit`/`1ULL` literals and `ctx`/`io2`, while exposing `_G.ffi` or `1ULL` globally triggered anti-tamper failures in encrypted mods; local `bin64/dinput8.dll` proxy leftovers or `DrawAnimFrame` prologue patches conflicted on Win64.
- **Root Cause**: Global `luaopen_ffi`/`luaopen_jit` pollute `_G` and `package.loaded`; `DontStarveLuaJIT2` proxy DLLs hook the same Lua exports; `dst_animation_tween` patches `DrawAnimFrame`'s prologue after `BootModPlugins`.
- **Invariant / Fix**: Implemented two-layer isolated plugin host in `dst/plugins/{01_fs_discovery,02_json,03_io2,04_sandbox,05_loader}.inc` & `dst/plugins/sj_dst_plugins.c` with private-registry FFI/JIT/Bit/OS, scoped `G(L)->sj_ffi_lex_allow` (`vm/src/lj_lex.c`), conflicting `bin64/` proxy DLL skip, and `DrawAnimFrame` prologue handoff (`dst/inject/sj_win64_lua_fps_bridge.inc`).
- **Verified Regression Test(s)**: `tests/c_api/plugins/test_dst_plugins.c`.

### 14. `STARVEJIT-3Z` — Zero-Overhead Wide-Jump Island Relaxation (`>32,767` BC Span) (`v1.2.0`)
- **ID / Commit / Context**: `STARVEJIT-3Z` · commit `cdc8711` (`v1.2.0`) · Large generated/obfuscated mod state machines (`if/elseif`, `while`, `for` bodies `> 32,767` instructions).
- **Exact Symptom / Error**: `control structure too long` at `32,768` bytecode instructions where DST Lua 5.1.4 allows `MAXARG_sBx = 131,071` (`2^17 - 1`).
- **Root Cause**: LuaJIT encodes branch offsets in 16-bit biased `BCIns` D operands (`BCMAX_JMP = 32,767`).
- **Invariant / Fix**: Added overflow-triggered `sj_relax_wide_jmps()` (`vm/src/lj_parse.c:2453-2860`, `vm/src/luac51/02_transpiler.inc`) inserting skip-guarded `BC_JMP` jump islands at safe instruction boundaries and lowering wide `for` loops to `BC_LOOP` across `.lua` and `.luac`.
- **Verified Regression Test(s)**: `tests/conformance/core/test_encrypted_mod_quirks.lua`.

### 15. `STARVEJIT-3J` — `load(reader)` Empty-Stream Double-Read Parity & Demand-Driven `\x1bLuaQ` Reader (`v1.1.8`)
- **ID / Commit / Context**: `STARVEJIT-3J` · commit `da8ab95` (`v1.1.8`) · *【璇儿】Xuan'er* (`workshop-3014076942` v6.2.5) server/client hang & OOM.
- **Exact Symptom / Error**: Loading *Xuan'er* hung for ~150 seconds and crashed with `not enough memory` at 5.8 GiB RAM.
- **Root Cause**: *Xuan'er*'s bootstrap measures `B` = `"c"` call-hook count around `load(function() end)` (`B == 5` in PUC-Rio `f_parser` because `luaZ_lookahead` peeks byte 1 -> `EOZ` and `luaX_setinput` calls `zgetc` -> reader call #2). LuaJIT's `lj_lex_setup` only called the empty reader once (`B == 4`), shifting the cipher key! Separately, `sj_luac51_read` eagerly drained `lua_Reader` to EOF before parsing `\x1bLuaQ`.
- **Invariant / Fix**: Performed initial lookahead + second reader fill on empty text streams in `lj_lex_setup` (`vm/src/lj_lex.c`, without re-checking `\x1b`/BOM/`#!`) and converted `vm/src/luac51/01_format_reader.inc` to demand-driven `l51_ensure` with unwind-safe `ls->sj_l51_root`/`sj_l51_tr` cleanup. (*Xuan'er* load dropped from 150s OOM to `~0.055s`.)
- **Verified Regression Test(s)**: `tests/conformance/core/test_encrypted_mod_quirks.lua`.

### 16. `debug.sethook` Call-Hook Suppression Under Active JIT (`v1.1.8`)
- **ID / Commit / Context**: Commit `da8ab95` (`v1.1.8`) · *Info Card / 信息卡* (`workshop-3783735406`, Chilla-VM v1.1 `cx:d` integrity check).
- **Exact Symptom / Error**: *Info Card* aborted initialization with Chilla-VM anti-tamper code `cx:d` when hot loops ran while `debug.sethook(fn, "c")` was active.
- **Root Cause**: `lj_dispatch_call` left `BC_FUNCF`/`BC_FUNCV` dispatch entries active when `HOOK_EVENTMASK` was set, allowing hotcounting/trace entry to bypass interpreter `"c"` hook callbacks.
- **Invariant / Fix**: Routed `BC_FUNCF`/`BC_FUNCV` to non-hotcounting `BC_IFUNCF`/`BC_IFUNCV` whenever `(g->hookmask & HOOK_EVENTMASK) != 0` in `vm/src/lj_dispatch.c` and guarded `vm/src/lj_trace.c`.
- **Verified Regression Test(s)**: `tests/conformance/core/test_encrypted_mod_quirks.lua`.

### 17. `STARVEJIT-2Q` — Lua-vs-C `BC_CALLT` Tail-Call Stack-Overflow Depth Parity (`v1.1.6`)
- **ID / Commit / Context**: `STARVEJIT-2Q` · commit `deedf2b` (`v1.1.6`) · *Info Card / 信息卡* (`workshop-3783735406`, Chilla-VM v1.1 `cx:s0101` stack probe).
- **Exact Symptom / Error**: *Info Card* threw `cx:s0101` anti-tamper error because binary-searched max recursion depth ending in `return lua_fn(...)` succeeded to `D + 1` while `return loadstring(...)` / `return rawget(...)` failed at `D`.
- **Root Cause**: PUC-Rio checks `++L->nCalls >= LUAI_MAXCALLS` in `luaD_precall` *before* collapsing a Lua tail-call frame, whereas `BC_CALLT` collapsed Lua frames without testing `sj_call_budget <= 0` while preserving caller frames on C callees.
- **Invariant / Fix**: Enforced pre-collapse `sj_call_budget <= 0` check on `BC_CALLT`/`BC_CALLMT` across CVM (`sj_check_tailcall_depth` in `vm/src/cvm/03_bc_call_ret_loop.inc`), MJIT (`L->stacksize >= 32768 && L->sj_call_budget <= 0` OSR exit), and Trace JIT (`peak = J->framedepth + 1` in `lj_record_tailcall`, `vm/src/lj_record.c`).
- **Verified Regression Test(s)**: `tests/conformance/core/test_encrypted_mod_quirks.lua`, `tests/conformance/core/test_dst_limits_parity.lua`.

### 18. `STARVEJIT-1W` (`1X`, `1Z`, `20`..`28`) — Win64 High-VA `asm_fuseloadk64` Constant-Pool Corruption (`v1.1.5`)
- **ID / Commit / Context**: `STARVEJIT-1W` (and duplicate crash IDs `1X`, `1Z`, `20`..`28`) · commit `df5e8bc` (`v1.1.5`) · *Harvest Mysterious Realm / 丰收秘境* (`workshop-3609964985`) `poly_block` cipher crash on Win64.
- **Exact Symptom / Error**: Silent 64-bit constant corruption / garbage strings during *Harvest Mysterious Realm* `poly_block` decryption on Win64 when trace MCode lived above 4 GiB.
- **Root Cause**: `asm_fuseloadk64` in `vm/src/lj_asm_x86.h` checked `disp32` reachability against `as->mctop` while `emit_loadk64` placed constants relative to `as->mctoporig` (which differs once per-trace cold stubs allocate at the trace tail).
- **Invariant / Fix**: Computed 64-bit constant-pool RIP displacement against `as->mctoporig` in `asm_fuseloadk64` (`vm/src/lj_asm_x86.h`).
- **Verified Regression Test(s)**: `tests/conformance/jit/test_opt_trace_ir.lua`, `tests/c_api/vm/test_opt_trace_ir_c.c`.

### 19. `STARVEJIT-C` / `STARVEJIT-D` — `LUAI_MAXCALLS = 20,000` & `LUAI_MAXSTACK = 2,097,152` Deep Recursion (`v1.1.4`)
- **ID / Commit / Context**: `STARVEJIT-C`, `STARVEJIT-D` · commit `6f3672b` (`v1.1.4`) · Deeply chained mod hooks & recursive serializers exceeding LuaJIT's 65,500-slot stack cap.
- **Exact Symptom / Error**: Premature `"stack overflow"` around ~800–3,000 frames (when frame size was 20–80 slots) instead of DST Lua 5.1.4's `LUAI_MAXCALLS = 20,000` frames; `debug.getinfo` `i_ci` overflowed 16-bit offsets above 65,536 slots.
- **Root Cause**: Stock LuaJIT caps `LJ_STACK_MAX` at `65,500` `TValue` slots and packs `lua_Debug.i_ci` as `(size << 16) | offset`.
- **Invariant / Fix**: Raised `LUAI_MAXSTACK` to `2,097,152` (`vm/src/luaconf.h`), implemented `LUAI_MAXCALLS = 20,000` frame budgeting (`L->sj_call_budget` / `L->sj_call_limit`, `vm/src/lj_state.c`, `vm/src/cvm/03_bc_call_ret_loop.inc`), and widened `lua_Debug.i_ci` packing (`SJ_CI_OFF_BITS` + `SJ_CI_SIZE_MAX` sentinel in `vm/src/lj_debug.c`).
- **Verified Regression Test(s)**: `tests/conformance/core/test_dst_limits_parity.lua`, `tests/conformance/core/test_dst_quirks.lua`.

### 20. `STARVEJIT-F` — Non-Side-Exit Trace Link Tail-Call Count Loss (`v1.1.4`)
- **ID / Commit / Context**: `STARVEJIT-F` · commit `6f3672b` (`v1.1.4`) · *BBGOAT* (`workshop-3750536829`) + *Auto Refuel* (`workshop-2130351510`) environment lookup failure.
- **Exact Symptom / Error**: `modutil.lua` `getfenvminfield` / `getfenv(level)` returned the wrong caller environment after a JIT-compiled tail call completed normally without taking a side exit.
- **Root Cause**: Pending in-trace virtual tail-call counts (`snap->sj_tc_slot`/`sj_tc_cnt`) were restored on side exits (`lj_snap_restore`) but dropped across normal trace links (`LJ_TRLINK_ROOT`, `STITCH`, `INTERP`, `RETURN`) and capped at 2 slots/trace.
- **Invariant / Fix**: Added `T->sj_tc_ovf` overflow table and emitted tail-call count flushes at trace-link exits (`vm/src/lj_record.c`, `vm/src/lj_snap.c`, `vm/src/lj_asm_x86.h`).
- **Verified Regression Test(s)**: `tests/conformance/core/test_dst_quirks.lua`.

### 21. `STARVEJIT-H` / `STARVEJIT-J` / `STARVEJIT-K` — Permissive Lua 5.1 Unknown `\c` String Escapes (`v1.1.4`)
- **ID / Commit / Context**: `STARVEJIT-H`, `STARVEJIT-J`, `STARVEJIT-K` · commit `6f3672b` (`v1.1.4`) · *Status Announcements* (`workshop-343753877`), *Too Many Items*, and `workshop-1365141672`.
- **Exact Symptom / Error**: `Syntax error: invalid escape sequence near '"...\Y..."'` (or `\/`, `\.`, `\ `) during mod load.
- **Root Cause**: LuaJIT adopted Lua 5.2's strict rejection of unknown backslash escapes in string literals, whereas PUC-Rio Lua 5.1 `read_string` falls through `default:` and emits the escaped byte literally.
- **Invariant / Fix**: Restored Lua 5.1 permissive `default:` literal fallthrough in `lex_string` (`vm/src/lj_lex.c`).
- **Verified Regression Test(s)**: `tests/conformance/core/test_dst_quirks.lua`, `tests/conformance/core/test_dst_lua51_surface.lua`.

### 22. Stock DST Behavioral Differential Survey (`Issue #1` / `PR #2`, `bgColorGray`)
- **ID / Commit / Context**: GitHub Issue `#1` / PR `#2` (`bgColorGray`) · commits `a8d38f1`, `2a05008`, `f4a6e39` · Automated A/B Master+Caves shard differential harness against stock DST (`liblua.so` / `lua51.dll`).
- **Exact Symptom / Error**: Established machine-checkable parity across RNG seed draw streams, `pairs()`/`next()` hash iteration order, entity prefab/component state snapshots, RPC/network serialization, and cross-engine save/reload between stock DST and StarveJIT.
- **Root Cause**: Need for an end-to-end live-shard oracle harness verifying zero gameplay drift across Linux and Win64 builds.
- **Invariant / Fix**: Added `tests/dst_gameplay/parity/run.py`, `cases.lua`, `entities.lua`, `shards.lua`, `compare.py`, and codified stock DST Lua 5.1.4 as the authoritative oracle in `AGENTS.md` and `REQUIREMENTS.md`.
- **Verified Regression Test(s)**: `tests/dst_gameplay/parity/run.py`, `tests/dst_gameplay/parity/cases.lua`.

### 23. `.luac` `SETLIST B==0` `MULTRES` Chain Pre-Alignment for Stripped `string.dump()`
- **ID / Commit / Context**: Commit `4556930` · Stripped `string.dump()` / `.luac` round-trip of `{ f() }` and `t = { a, b, g() }` constructors.
- **Exact Symptom / Error**: `SETLIST B=0` after a variable-return `CALL B=0` read misaligned registers when `LJ_FR2 = 1` shifted the multret result base relative to preceding fixed array slots.
- **Root Cause**: `SETLIST B=0` expects `MULTRES` results contiguous with `ra + 1..k`, whereas GC64 `LJ_FR2=1` places `CALL` arguments 2 slots above `callee`.
- **Invariant / Fix**: Pre-aligned `mr_chain_head` / `mr_prod_reg` call bases in `vm/src/luac51/02_transpiler.inc` and reverse-mapped `BC_TSETM` chains in `vm/src/luac51/03_emitter_dump.inc`.
- **Verified Regression Test(s)**: `tests/conformance/core/test_edge_cases.lua`, `tests/conformance/core/test_giant_save_constants.lua`.

### 24. `string.format("%s" | "%q")` & `{ f() }` Trailing-Nil `#t` Length Parity
- **ID / Commit / Context**: Commit `a09e49f` · Differential fuzzing against PUC-Rio Lua 5.1.4.
- **Exact Symptom / Error**: (1) `string.format("%s", obj)` ignored `_G.tostring` overrides and `string.format("%q", true)` formatted `"true"` instead of throwing `"bad argument #2 to 'format' (string expected, got boolean)"`; (2) `#{ (function() return 1, nil end)() }` differed from Lua 5.1 when `BC_TSETM` wrote trailing `nil`s.
- **Root Cause**: LuaJIT's `lj_strfmt_putarg` bypassed `_G.tostring` / accepted booleans&nils in `%q`, and `BC_TSETM` / `IR_TSETM` sized array templates without matching `OP_SETLIST B=0` slot writes.
- **Invariant / Fix**: Resolved `_G.tostring` for `%s` and enforced string/number-only `%q` in `vm/src/lj_strfmt.c`; aligned `BC_TSETM`interpreter/JIT array writes in `vm/src/lj_parse.c`, `vm/src/lj_tab.c`, `vm/src/lj_record.c`, `vm/src/lj_opt_mem.c`.
- **Verified Regression Test(s)**: `tests/conformance/core/test_edge_cases.lua`, `tests/conformance/core/test_sparse_tables.lua`, `tests/run_diff.py`.

### 25. `LJLIB_LUA` C-Builtin Masking, `debug.getupvalue` on C Functions, Per-Thread `hookf` & Builtin Traceback OOB Fix
- **ID / Commit / Context**: Commits `2224797`, `205b8dc` · Differential testing of `debug.*`, hooks, and tracebacks on `string.len`, `table.remove`, `table.foreach`, `math.deg`, `math.rad`.
- **Exact Symptom / Error**: `debug.getinfo(string.len).what` returned `"Lua"` (with `[builtin#...]` `short_src` and OOB `proto_line` read on `sizebc == 0`), `setfenv(table.remove, {})` did not fail as a C function, `debug.getupvalue(c_closure, 1)` exposed C upvalues to Lua, and `debug.sethook` leaked hooks across coroutines or fired bogus `line = 0` hooks inside builtins.
- **Root Cause**: LuaJIT implements those stdlib functions via `LJLIB_LUA` internal bytecode (`pt->firstline == ~(BCLine)0`) and shares a single global C hook pointer.
- **Invariant / Fix**: Masked `pt->firstline == ~(BCLine)0` closures as `"C"` everywhere (`vm/src/lj_debug.c`, `lib_debug.c`, `lib_base.c`, `lib_string.c`, `lj_api.c`, `lj_load.c`, `lj_dispatch.c`), blocked Lua `debug.getupvalue`/`setupvalue` on C functions, and implemented PUC-Rio's per-thread registry hook table (`hookf` in `vm/src/lib_debug.c`).
- **Verified Regression Test(s)**: `tests/conformance/core/test_edge_cases.lua`, `tests/c_api/vm/test_embed.c`, `tests/run_diff.py`.

### 26. C / Fast-Function Tail-Call Caller Frame & Open-Upvalue Preservation + `maxwellhome` `string.dump()`
- **ID / Commit / Context**: Commits `d472a42`, `f28c14b` · Live DST `maxwellhome` prefab `string.dump()` + `return setfenv(...)` / `return c_func(...)` open-upvalue lifetime.
- **Exact Symptom / Error**: (1) `return getfenv(1)` or `return c_func()` where `c_func` invoked a closure mutating a local of the returning Lua caller observed a closed/stale upvalue or missing caller frame; (2) `string.dump()` on DST functions containing `__newindex` stores, `maxwellhome` table templates, or adjacent `MULTRES` chains failed round-trip equivalence.
- **Root Cause**: `BC_CALLT` executed `BC_UCLO` / `lj_func_closeuv` and collapsed the Lua caller frame even when `!isluafunc(callee)`; `03_emitter_dump.inc` mis-tracked dead registers across metamethod-triggering table writes.
- **Invariant / Fix**: Preserved the Lua caller frame and deferred upvalue closing until after `!isluafunc(fn)` `BC_CALLT`/`BC_CALLMT` returns (`vm/src/lj_parse.c`, `vm/src/lj_record.c`, `vm/src/cvm/03_bc_call_ret_loop.inc`, `vm/src/mjit/`), and fixed `string.dump()` liveness/template emission (`vm/src/luac51/03_emitter_dump.inc`).
- **Verified Regression Test(s)**: `tests/conformance/core/test_edge_cases.lua`, `tests/conformance/core/test_lua51_core.lua`.

### 27. `math.randomseed(>= 2^31)` Saturation, C `lua_sethook` Trace Flush & Per-State DST `io` Sandbox
- **ID / Commit / Context**: Commit `8ef1e72` · Live DST `math.randomseed(os.time())` / `>= 2^31` seeds, C API `lua_sethook` mid-trace, and per-state DST `io` sandboxing.
- **Exact Symptom / Error**: `math.randomseed(3000000000)` produced identical PRNG streams for all seeds `>= 2^31` on x86_64 (`0x80000000` `cvttsd2si` overflow); C API `lua_sethook` did not flush active JIT traces.
- **Root Cause**: Direct `(unsigned int)(int32_t)double` conversion on x86_64 saturates `>= 2^31` to `INT32_MIN` instead of wrapping via 64-bit signed integer cast `(unsigned int)(int64_t)d`.
- **Invariant / Fix**: Converted seed via `(unsigned int)(int64_t)lj_lib_checknum(L, 1)` (`vm/src/lib_math.c`), flushed traces on C `lua_sethook` mask transitions (`vm/src/lj_dispatch.c`), and restored `L->sj_tc` across error unwind (`vm/src/lj_err.c`).
- **Verified Regression Test(s)**: `tests/conformance/core/test_lua51_core.lua`, `tests/conformance/core/test_dst_engine_quirks.lua`.

### 28. Live DST `160` Upvalues (`weather.lua`), `asm_href` x86_64 `DIV` Eviction & Shared `WorldSim` PCG32 Hooks
- **ID / Commit / Context**: Commit `1268c74` · First live DST boot (`scripts/components/weather.lua` >60 upvalues + `hashnum` JIT trace crash + `WorldSim` PRNG desync).
- **Exact Symptom / Error**: (1) `weather.lua` failed to load with `"too many upvalues"` at 61 upvalues; (2) Tier-2 JIT crashed or corrupted registers when compiling float hash-table lookups (`asm_href`); (3) `WorldSim` world generation diverged from Lua `math.random`.
- **Root Cause**: (1) Klei compiled DST's Lua 5.1.4 with `LUAI_MAXUPVALUES = 160`; (2) PUC-Rio's `hashnum` uses `% (hmask | 1)`, whose x86_64 integer `DIV` clobbers `RAX`/`RDX` if not evicted in `asm_href`; (3) DST shares Klei's thread-local PCG32 PRNG between C++ `WorldSim` and `math.random`.
- **Invariant / Fix**: Raised `LJ_MAX_UPVAL` to `160` (`vm/src/lj_def.h`), properly evicted `RID_RAX`/`RID_RDX` around `DIV` in `asm_href` (`vm/src/lj_asm_x86.h`), and added `starvejit_set_prng_hooks()` (`vm/src/lj_prng.c`, `dst/inject/sj_dst_inject*.c`).
- **Verified Regression Test(s)**: `tests/conformance/core/test_dst_limits_parity.lua`, `tests/conformance/core/test_lua51_core.lua`.

### 29. Native PUC-Rio `\x1bLuaQ` Bytecode Frontend, `BC_LOOP` Back-Edge Emission & `string.dump()` Emitter (`FR-2`, `FR-3`, `PR-4`)
- **ID / Commit / Context**: Commits `7eda26c`, `9fd35b2`, `0169110`, `1636d00` · Mods shipping precompiled Lua 5.1 `.luac` chunks or using `loadstring(string.dump(fn))` closure cloning.
- **Exact Symptom / Error**: Upstream LuaJIT rejects `\x1bLuaQ` bytecode and emits `\x1bLJ\x02` from `string.dump()`; initial transpiled `while`/`repeat` loops stayed in interpreter without `BC_LOOP` headers, and uninitialized `.luac` local reads saw garbage/frame links.
- **Root Cause**: Incompatible register-VM vs LuaJIT bytecode formats (38 three-operand opcodes with `RK(x)` 9-bit constants vs 2-operand `LJ_FR2` bytecode).
- **Invariant / Fix**: Built full `\x1bLuaQ` reader, validator, transpiler (`BC_KNIL` local pre-init, `BC_LOOP` backward-jump headers, hostile bytecode bounds verification), and reverse `string.dump()` / `lua_dump()` emitter in `vm/src/luac51/{01_format_reader,02_transpiler,03_emitter_dump}.inc`.
- **Verified Regression Test(s)**: `tests/conformance/core/test_lua51_core.lua`, `tests/conformance/core/test_edge_cases.lua`, `tests/fuzz/test_malformed_bc.py`.

### 30. Extended Constant Pool Foundation (`PR-2`, `>65,536` Constants)
- **ID / Commit / Context**: Commit `2c9d0cd` (`PR-2`) · Large DST prefabs/save tables exceeding LuaJIT's 16-bit 65,536 constant limit.
- **Exact Symptom / Error**: `function or expression too complex` / constant overflow past `65,536` GC or number constants.
- **Root Cause**: 16-bit `BCIns` D operand in `BC_KSTR`/`BC_KNUM`/`BC_TDUP` could only index `0..65535`.
- **Invariant / Fix**: Introduced `GCproto->kext` and `BC_KEXT0..7` (subsequently expanded 4× to `BC_KEXT0..31` = `2,097,152` `kext` slots in `88885cf`) across `vm/src/lj_obj.h`, `vm/src/lj_bc.h`, `vm/src/lj_parse.c`, `vm/src/lj_func.c`, `vm/src/lj_gc.c`, `vm/src/lj_record.c`.
- **Verified Regression Test(s)**: `tests/conformance/core/test_giant_save_constants.lua`, `tests/conformance/core/test_lua51_core.lua`.

### 31. Bit-for-Bit PUC-Rio Lua 5.1 `pairs()` / `next()` Iteration Order Parity (`PR-6`) & `STARVEJIT_TNEW_PRESIZE = 0`
- **ID / Commit / Context**: Commits `9e76cf2` (`PR-6`) & `2495f3d` (`R1`) · Deterministic multiplayer Master/Caves simulation & `pairs()` order parity.
- **Exact Symptom / Error**: `pairs()` / `next()` visited string, float, `0`-key, and 1-entry hash tables in a different order than stock DST Lua 5.1.4, causing deterministic RNG-seeded simulation divergence when `pairs()` order feeds `math.random` draws.
- **Root Cause**: LuaJIT uses seeded sparse ARX string hashes, `hashrot` float hashes, stores key `0` in `array[0]`, allocates 2 hash nodes (`hmask = 1`) for `{ a = 1 }`, and adaptive `TNEW` pre-sizing alters `hmask`.
- **Invariant / Fix**: Implemented `sj_lua51_strhash` in `GCstr->sid` (`vm/src/lj_str.c`), PUC-Rio `hashnum` (`vm/src/lj_tab.h`), `inarray(t, k) > 0`, `SJ_TNEW_SINGLE` (`hmask = 0`), `sj_tab_deadkey`, `SJShape` hash-order `sh->order[]` (`vm/src/lj_tab.c`), and locked `starvejit_set_tnew_presize(L, 0)` OFF in DST (`dst/inject/sj_dst_inject*.c`).
- **Verified Regression Test(s)**: `tests/conformance/core/test_lua51_core.lua`, `tests/conformance/rounds/test_r1_vm_opt.lua`, `tests/conformance/rounds/test_r3_tnew.lua`, `tests/dst_gameplay/parity/cases.lua`.

### 32. `VARARG_NEEDSARG` Implicit `arg` Table & Lua 5.1 Stdlib Foundation (`PR-1`, `PR-5`)
- **ID / Commit / Context**: Commit `a719d9d` (`PR-1` & `PR-5`) · Legacy DST scripts and Workshop mods using Lua 5.0/5.1 `function f(...) return arg.n, arg[1] end`, `math.mod`, `string.gfind`, `table.foreach`/`foreachi`/`getn`.
- **Exact Symptom / Error**: `attempt to index global 'arg' (a nil value)` inside vararg functions that omit `...` in their body.
- **Root Cause**: Stock LuaJIT drops Lua 5.1's `LUA_COMPAT_VARARG` (`VARARG_NEEDSARG`) implicit `arg` local table construction.
- **Invariant / Fix**: Added `PROTO_VARARG_NEEDSARG` detection in `vm/src/lj_parse.c` and `vm/src/luac51/02_transpiler.inc`, materializing `{ ..., n = nvararg }` on entry across CVM (`vm/src/cvm/03_bc_call_ret_loop.inc`), MJIT (`vm/src/mjit/02_runtime_helpers.inc`), and Trace JIT (`vm/src/lj_record.c`).
- **Verified Regression Test(s)**: `tests/conformance/core/test_lua51_core.lua`, `tests/conformance/core/test_cvm_parity.lua`.

### 33. Closure & Upvalue Parity Sweep (`PROTO_UV_PRECLOSE`, `lua_upvaluejoin`, Property-Proxy `setfenv`, `\x1bLuaQ` `L51_OP_CLOSURE`)
- **ID / Commit / Context**: `CL-2..CL-5` · Deep closure/upvalue adversarial audit against PUC-Rio Lua 5.1.4 following *Day & Night Shadows (Client)* (`workshop-3835974651`) verification.
- **Exact Symptom / Error**:
  1. `PROTO_UV_PRECLOSE` (`CL-2`): When an enclosing function passed a single-capture closure `fn` to a callee that mutated `fn`'s upvalue via `debug.setupvalue(fn, 1, 999)` before the enclosing function read its local `x`, the enclosing function returned the old value instead of `999`.
  2. Property-Proxy `setfenv` (`CL-3`): Calling `setfenv(mmfn, custom_env)` on a Klei-shaped property-proxy `__index`/`__newindex` closure was bypassed by monomorphic Tier-2 Trace JIT and sticky `SJ_TAB_PROP_PROXY_BIT` in Tier-1.5 MJIT.
  3. `lua_upvaluejoin` (`CL-4`): C API `lua_upvaluejoin` left traces executing `asm_uref`-baked `&uv->v` pointers into orphaned 48B `GCupval` slab slots (Heap UAF after GC sweep).
  4. `\x1bLuaQ` `L51_OP_CLOSURE` (`CL-5`): Crafted `.luac` chunks with OOB `OP_MOVE` (`pb >= maxstacksize`) or `OP_GETUPVAL` (`pb >= nups`) pseudo-ops (rejected by `lua5.1` `luaG_checkcode`) were accepted by `02_transpiler.inc`.
- **Invariant / Fix**: Restricted `PROTO_UV_PRECLOSE` in `vm/src/lj_parse.c` (`fs_fixup_uv2`) strictly to `sj_slot_unused_after` and cleared `PROTO_UV_IMMUTABLE | PROTO_UV_PRECLOSE` in `lua_setupvalue` (`vm/src/lj_api.c`); emitted `IRFL_FUNC_ENV == env` unconditionally in `vm/src/lj_record.c` and verified `mmfn->l.env == g->sj_prop_env` in `vm/src/mjit/03_fast_ic_helpers.inc`; cleared proto/upval immutability and unconditionally flushed traces in `lua_upvaluejoin` (`vm/src/lj_api.c`); and enforced `OP_MOVE` / `OP_GETUPVAL` pseudo-op bounds in `vm/src/luac51/02_transpiler.inc` and `vm/src/sj_bc_verify.h`.
- **Verified Regression Test(s)**: `tests/conformance/jit/test_closure_audit_bugs.lua`, `tests/conformance/jit/test_dce_gfail_and_prop_setfenv.lua`, `tests/c_api/vm/test_upvaluejoin_and_direct_grow.c`.

### 34. Craft Pot sorting, parser cleanup and Chilla-VM environments
1. **ID / Context** — `STARVEJIT-WM` (*Craft Pot*, Workshop `727774324`), `STARVEJIT-1KW` (nested functions in streamed chunks) and `STARVEJIT-142` / `STARVEJIT-143` (Chilla-VM imports and stack probes).
2. **Exact symptom** — Sorting two `wetgoop` recipes could raise `invalid order function for sorting`. Failed loads leaked pinned constants. A tail-called vararg chunk could inherit the caller’s name in a traceback, and a replacement environment could lose globals.
3. **Root cause** — The sort rejected valid scan endpoints. Lexer and reader errors bypassed parser cleanup and unwound the C frames holding the active functions. Debug lookup stopped at `FRAME_VARG`, and global lookup expected an ordinary hash table.
4. **Invariant / Fix**
   - In `vm/src/lib_table.c`, `auxsort` raises the comparator error only when `i > u` or `j < l`, matching DST Lua 5.1.4.
   - In `vm/src/lj_parse.c`, `proto_begin` reads the current function from `LexState` after parameter parsing, while `FuncState` stays on the C stack and extended-constant `SJKPinList` nodes link lazily onto `LexState.sj_kpinned` so `fs_fixup_k` and `lj_lex_cleanup` in `vm/src/lj_lex.c` free every pinned array even when `load(reader)` throws.
   - In `vm/src/lj_debug.c`, unwrap `FRAME_VARG` before calling `sj_tailcall_count`. In `vm/src/lib_base.c`, route `setfenv` through `lua_setfenv` in `vm/src/lj_api.c`, which unshapes function and thread environments before installation.
5. **Verified regression tests** — `tests/conformance/core/test_sentry_stdlib_parse_parity.lua` and `tests/conformance/jit/test_sentry_snap_and_chilla.lua`.
