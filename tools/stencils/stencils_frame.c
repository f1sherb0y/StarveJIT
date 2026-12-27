/*
** StarveJIT Phase 1B: RBP-Framed Per-Arena Bridges & Method Frame Shell.
** Compiled with `-fno-omit-frame-pointer -funwind-tables` so `gen_stencils.py`
** extracts exact compiler-generated `.eh_frame` (Linux) and `.pdata`/`.xdata`
** (Win64 SEH) unwind descriptors directly from Clang's object output.
*/

#include "mjit_stencils.h"

/* ------------------------------------------------------------------------ */
/* 1. Per-arena external VM -> C root entry bridge (`sj_arena_ext_bridge`). */
/*    Preserves host r12/r13 across `mjit_c_enter_root` and returns         */
/*    (rbx=L->base, rcx=resultofs, eax=multres, r14=disp, r15=L) to VM.     */
/* ------------------------------------------------------------------------ */
SJ_CC uint64_t sj_arena_ext_bridge(
    uint64_t host_r12, uint64_t host_r13, void *disp, lua_State *L,
    uint64_t u_rdi, uint64_t u_rsi, uint64_t nargs1, uint64_t u_rcx,
    uint64_t pt_ptr)
{
  uint64_t packed, multres, res_ofs;
  TValue *ret_base;
  (void)u_rcx;
  packed = SJ_CALL_HELPER(
      uint64_t, (lua_State *, void *, uint32_t, GCproto *, uint64_t, uint64_t),
      mjit_c_enter_root, L, disp, (uint32_t)nargs1,
      (GCproto *)(uintptr_t)pt_ptr, host_r12, host_r13);
  ret_base = L->base;
  multres = (uint32_t)packed;
  res_ofs = (uint32_t)(packed >> 32);
  {
    register uint64_t r12_o __asm__("r12") = host_r12;
    register uint64_t r13_o __asm__("r13") = host_r13;
    register void    *r14_o __asm__("r14") = disp;
    register lua_State *r15_o __asm__("r15") = L;
    register TValue  *rbx_o __asm__("rbx") = ret_base;
    register uint64_t rcx_o __asm__("rcx") = res_ofs;
#ifdef _WIN64
    /* Preserve Win64 non-volatile RDI/RSI untouched across root bridge entry/return! */
    register uint64_t rdi_o __asm__("rdi") = u_rdi;
    register uint64_t rsi_o __asm__("rsi") = u_rsi;
    __asm__ volatile("" : : "r"(r12_o), "r"(r13_o), "r"(r14_o),
                            "r"(r15_o), "r"(rbx_o), "r"(rcx_o),
                            "r"(rdi_o), "r"(rsi_o));
#else
    (void)u_rdi; (void)u_rsi;
    __asm__ volatile("" : : "r"(r12_o), "r"(r13_o), "r"(r14_o),
                            "r"(r15_o), "r"(rbx_o), "r"(rcx_o));
#endif
  }
  return multres;
}

/* ------------------------------------------------------------------------ */
/* 2. Per-arena OSR exit bridge (`sj_arena_osr_exit`).                      */
/*    Restores host r12/r13 from root slot, sets r14=disp, r15=L, rbx=base, */
/*    rax=target_pc, and jumps to `lj_vm_mjit_osr_exit`.                    */
/* ------------------------------------------------------------------------ */
SJ_CC uint64_t sj_arena_osr_exit(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint64_t saved[2];
  uintptr_t osr_fn;
  TValue *cur_base;
  (void)kbase;
  L->base = base;
  SJ_CALL_HELPER(void, (lua_State *, uint64_t *), mjit_c_pop_osr_regs, L, saved);
  cur_base = L->base;
  osr_fn = SJ_SYM_ADDR(lj_vm_mjit_osr_exit);
  {
    register uint64_t r12_o __asm__("r12") = saved[0];
    register uint64_t r13_o __asm__("r13") = saved[1];
    register void    *r14_o __asm__("r14") = dispatch;
    register lua_State *r15_o __asm__("r15") = L;
    register TValue  *rbx_o __asm__("rbx") = cur_base;
    __asm__ volatile(
      "jmp *%0"
      :
      : "c"(osr_fn), "a"(acc), "r"(r12_o), "r"(r13_o),
        "r"(r14_o), "r"(r15_o), "r"(rbx_o)
    );
  }
  __builtin_unreachable();
}

/* ------------------------------------------------------------------------ */
/* 3. Per-method RBP-anchored frame shell (`entry + MJIT_INT_ENTRY_OFS`).   */
/*    Saves (rbp, r15, r14, r13, r12, rbx), enters `__sj_body_entry` at     */
/*    `entry + MJIT_BODY_ENTRY_OFS` (`rsp % 16 == 8`), and unwinds any      */
/*    inner hot/cold stencil cleanly via fixed `RBP` CFA!                   */
/* ------------------------------------------------------------------------ */
SJ_FN_ABI uint64_t sj_method_shell(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint32_t nargs1)
{
  uint64_t r = __sj_body_entry(L, kbase, dispatch, base, (uint64_t)nargs1);
  __asm__ volatile("" : : : "rbx", "r12", "r13", "r14", "r15");
  return r;
}
