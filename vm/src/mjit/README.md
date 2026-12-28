# Tier-1.5 Copy-and-Patch Pure-C Stencil Method JIT (`vm/src/mjit/`)

`vm/src/lj_mjit.c` is a thin unity compilation driver that `#include`s modular `.inc` slices in strict dependency order:

| Slice | Purpose |
|---|---|
| `01_arena_unwind.inc` | 2 MB RWX arena allocator, DWARF `.eh_frame` (`__register_frame`) & Win64 SEH `.pdata`/`.xdata` (`RtlAddFunctionTable`) registration, host `r12`/`r13` root-frame preservation, reusable compiler scratch buffers, `STARVEJIT_TRACE=0` Tier-1.5-only diagnostics mode, and lifecycle/stats APIs |
| `02_runtime_helpers.inc` | VM-synced runtime C helpers (`mjit_h_*`: stack growth, Tier-2 promotion, metamethods, Direct-Bridge C++ leaf calls, `FF_*` builtins, `STARVEJIT-A8` yield-safe `BC_CAT`) |
| `03_fast_ic_helpers.inc` | Pure-C inline-cache, shaped-table, 1/2-hop OOP method IC, vararg/`__call` dispatch, generic iterator, and current-white upvalue close helpers |
| `stencils/*.inc` | Checked-in zero-dependency machine-code & relocation tables generated ahead-of-time from `tools/stencils/*.c` by `python3 tools/stencils/gen_stencils.py` (Clang 21 `preserve_none` + `[[clang::musttail]]` for `x86_64-unknown-linux-gnu` and `x86_64-w64-mingw32`), including `acc`-carried super-stencils (`TGETS_IC_acc`, `IST/ISF_acc`, `ISEQ/ISNE_K64_acc`, `ISEQN/ISNEN_acc`, `ISLT/ISGE/ISLE/ISGT_acca/_accd`), inline 1-hop `SJ_TAB_SELFIDX_BIT` OOP method IC, inline `BC_MOD*`, and inline `BC_TGETV` string-key hash probing |
| `04_copy_and_patch.inc` | Single-pass Copy-and-Patch bytecode compiler (`memcpy` + 4B/8B integer relocation patching, `acc_slot`/`acc_alias` register-carry super-stencil selection across `MOV` + `TGETS` method calls and `TGETS -> TGETS` chains, zero raw x86-64 hex opcode emitters) and `#ifdef SJ_VERIFIER` post-patch CFG/`RSP % 16` MCode verifier |

Regenerate or drift-check stencils with:

```bash
python3 tools/stencils/gen_stencils.py
python3 tools/stencils/gen_stencils.py --check
```
