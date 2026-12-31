/*
** StarveJIT CVM Slice 06 — Math/Conversion Helpers & All 22 Tier-2/Tier-1.5
** Slab/Table/Closure Fast Helpers (lj_vm_*_fast).
**
** Architecture:
** - 100% of slab allocation, skeleton cloning, shaped-table allocation,
**   HREF probing, table len/isempty/remove_shift, next() iteration, and
**   tail-call pruning logic is implemented in pure C using Clang's
**   `__attribute__((preserve_all))` (with cold C slow paths outlined into
**   separate `preserve_all` functions so hot slab hits touch ZERO XMMs!).
** - Thin localized 6-instruction ABI adapters translate untouched lj_asm_x86.h's
**   custom non-C register / ZF / stack-slot conventions to the C kernels.
*/

#define SJ_PRESERVE_ALL	__attribute__((noinline, preserve_all))
#define SJ_COLD_PALL	__attribute__((noinline, cold, preserve_all))

/* External StarveJIT slow-path helpers (lj_tab.c / lj_func.c / sj_profiler.c). */
#if defined(SJ_USE_SLAB) && LJ_GC64 && LJ_TARGET_X64 && LJ_HASJIT
LJ_FUNCA GCtab *lj_tab_new1_slab_slow(lua_State *L, uint32_t ahsize);
LJ_FUNCA GCtab *lj_tab_dup_slab_slow(lua_State *L, const GCtab *kt);
LJ_FUNCA TValue *lj_tab_newkey_str_slow(lua_State *L, GCtab *t, GCstr *kstr);
LJ_FUNCA TValue *lj_tab_newkey_gc_slow(lua_State *L, GCtab *t, GCobj *key);
LJ_FUNCA GCfunc *sj_func_newL_imm_slab_slow(lua_State *L, GCproto *pt, GCfuncL *parent);
#endif

/* ======================================================================== */
/* == 1. CPUID, IEEE-754 Rounding & Numeric Conversion Helpers           == */
/* ======================================================================== */

int lj_vm_cpuid(uint32_t f, uint32_t res[4])
{
  uint32_t a, b, c, d;
  __asm__ volatile(
    "xorl %%ecx, %%ecx\n\t"
    "cpuid\n\t"
    : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
    : "0"(f)
  );
  res[0] = a;
  res[1] = b;
  res[2] = c;
  res[3] = d;
  return (int)a;
}

static LJ_AINLINE double sj_cvm_ieee_trunc(double x)
{
  union { double d; uint64_t u; } ux, ua, ut;
  uint64_t sign;
  ux.d = x;
  sign = ux.u & U64x(80000000, 00000000);
  ua.u = ux.u & U64x(7fffffff, ffffffff);
  if (ua.d < 4503599627370496.0) {
    ut.d = (ua.d + 4503599627370496.0) - 4503599627370496.0;
    if (ua.d < ut.d)
      ut.d -= 1.0;
    ut.u |= sign;
    return ut.d;
  }
  return x;
}

double lj_vm_floor(double x)
{
  return sj_cvm_ieee_floor(x);
}

double lj_vm_ceil(double x)
{
  return sj_cvm_ieee_ceil(x);
}

#if LJ_HASJIT
double lj_vm_trunc(double x)
{
  return sj_cvm_ieee_trunc(x);
}

/* Tier-2 lj_asm_x86.h calls lj_vm_{floor,ceil,trunc}_sse expecting arg/result
** in xmm0 and ONLY xmm0..xmm3 + eax clobbered (ALL GPRs rcx..r15 and xmm4..15
** preserved!). */
SJ_USED static SJ_PRESERVE_ALL double sj_cvm_floor_pall(double x)
{
  return sj_cvm_ieee_floor(x);
}

SJ_USED static SJ_PRESERVE_ALL double sj_cvm_ceil_pall(double x)
{
  return sj_cvm_ieee_ceil(x);
}

SJ_USED static SJ_PRESERVE_ALL double sj_cvm_trunc_pall(double x)
{
  return sj_cvm_ieee_trunc(x);
}

#if LJ_ABI_WIN
#define SJ_DEF_SSE_ROUND_STUB(pub, fn) \
  __asm__( \
    ".text\n.p2align 4\n.globl " #pub "\n.seh_proc " #pub "\n" \
    #pub ":\n\t" \
    "pushq %r11\n\t.seh_pushreg %r11\n\t" \
    "subq $32, %rsp\n\t.seh_stackalloc 32\n\t.seh_endprologue\n\t" \
    "callq " #fn "\n\t" \
    "addq $32, %rsp\n\t" \
    "popq %r11\n\t" \
    "retq\n\t.seh_endproc\n");
#else
#define SJ_DEF_SSE_ROUND_STUB(pub, fn) \
  __asm__( \
    ".text\n.p2align 4\n.globl " #pub "\n.hidden " #pub "\n" \
    #pub ":\n\t.cfi_startproc\n\t" \
    "pushq %r11\n\t.cfi_def_cfa_offset 16\n\t.cfi_offset %r11, -16\n\t" \
    "callq " #fn "\n\t" \
    "popq %r11\n\t.cfi_def_cfa_offset 8\n\t" \
    "retq\n\t.cfi_endproc\n");
#endif

SJ_DEF_SSE_ROUND_STUB(lj_vm_floor_sse, sj_cvm_floor_pall)
SJ_DEF_SSE_ROUND_STUB(lj_vm_ceil_sse,  sj_cvm_ceil_pall)
SJ_DEF_SSE_ROUND_STUB(lj_vm_trunc_sse, sj_cvm_trunc_pall)
#undef SJ_DEF_SSE_ROUND_STUB
#endif /* LJ_HASJIT */

int64_t lj_vm_num2int_check(double x)
{
  int32_t i;
  __asm__("cvttsd2sil %1, %0" : "=r"(i) : "x"(x));
  if ((double)i == x)
    return (int64_t)(uint32_t)i;  /* Zero-extended 32-bit int matching vm_x64.dasc! */
  return (int64_t)U64x(80000000, 80000000);
}

int64_t lj_vm_num2i64(double x)
{
  int64_t i;
  __asm__("cvttsd2siq %1, %0" : "=r"(i) : "x"(x));
  return i;
}

uint64_t lj_vm_num2u64(double x)
{
  int64_t i;
  __asm__("cvttsd2siq %1, %0" : "=r"(i) : "x"(x));
  if (LJ_UNLIKELY((uint64_t)i == U64x(80000000, 00000000) && !(x < 0.0))) {
    double shifted = x - 18446744073709551616.0;  /* -0x1p64 */
    __asm__("cvttsd2siq %1, %0" : "=r"(i) : "x"(shifted));
  }
  return (uint64_t)i;
}

int32_t lj_vm_tobit(double x)
{
  return sj_cvm_tobit_f64(x);
}

/* ======================================================================== */
/* == 2. Tier-2 Table Iteration (lj_vm_next & lj_vm_next_fast)           == */
/* ======================================================================== */

#if LJ_HASJIT

/* Pure-C core shared by both lj_vm_next and lj_vm_next_fast!
** Writes [val, key] into tmp_pair[0..1] for array/shaped/end cases, or returns
** &node[i].val directly for standard hash nodes, and sets *out_idx = next_idx. */
SJ_USED static SJ_PRESERVE_ALL TValue *sj_cvm_next_core(
  GCtab *t, uint32_t idx, TValue *tmp_pair, uint32_t *out_idx)
{
  uint32_t asize = t->asize;

  /* 1. Array part. */
  if (idx < asize) {
    TValue *arr = tvref(t->array);
    for (; idx < asize; idx++) {
      if (!tvisnil(&arr[idx])) {
	tmp_pair[0] = arr[idx];
	setnumV(&tmp_pair[1], (lua_Number)idx);
	*out_idx = idx + 1u;
	return tmp_pair;
      }
    }
  }

  /* 2. Shaped table traversal in hash order. */
  idx -= asize;
  if (sj_tab_is_shaped(t)) {
    SJShape *sh = (SJShape *)mref(t->node, void);
    uint32_t span = sh->span;
    TValue *slots = tvref(t->array);
    for (; idx < span; idx++) {
      uint32_t slot = sh->order[idx];
      if (slot != 0xffu && !tvisnil(&slots[slot])) {
	tmp_pair[0] = slots[slot];
	tmp_pair[1].u64 = (uint64_t)(uintptr_t)sh->keys[slot] | ((uint64_t)LJ_TSTR << 47);
	*out_idx = idx + asize + 1u;
	return tmp_pair;
      }
    }
    setnilV(&tmp_pair[1]);
    *out_idx = idx + asize;
    return tmp_pair;
  }

  /* 3. Standard hash part. */
  {
    uint32_t hmask = t->hmask;
    if (idx <= hmask) {
      Node *node = noderef(t->node);
      for (; idx <= hmask; idx++) {
	if (!tvisnil(&node[idx].val)) {
	  *out_idx = idx + asize + 1u;
	  return &node[idx].val;
	}
      }
    }
  }

  /* End of iteration: set key to nil (not value). */
  setnilV(&tmp_pair[1]);
  *out_idx = idx + asize;
  return tmp_pair;
}

/* Note on caller temp buffer location (SPOFS_TMP):
** On entry to lj_vm_next / lj_vm_next_fast (rsp % 16 == 8):
** - Linux SysV: [entry_rsp + 8]  (16 bytes: val at +8,  key at +16)
** - Win64:      [entry_rsp + 40] (16 bytes: val at +40, key at +48)
** Returns rax = TValue *, edx = next_idx!
** lj_vm_next_fast ALWAYS takes rcx = t, edx = idx (even on Linux SysV!)
** and clobbers ONLY rax, rcx, rdx, flags! */
#if LJ_ABI_WIN
__asm__(
  ".text\n"
  ".p2align 4\n"
  ".globl lj_vm_next\n"
  ".globl lj_vm_next_fast\n"
  ".seh_proc lj_vm_next\n"
  "lj_vm_next:\n"
  "lj_vm_next_fast:\n\t"
  "pushq %r11\n\t.seh_pushreg %r11\n\t"
  "pushq %r8\n\t.seh_pushreg %r8\n\t"
  "pushq %r9\n\t.seh_pushreg %r9\n\t"
  "subq $48, %rsp\n\t.seh_stackalloc 48\n\t"
  ".seh_endprologue\n\t"
  "leaq 112(%rsp), %r8\n\t"          /* arg3: tmp_pair = entry_rsp(72) + 40 = 112 */
  "leaq 32(%rsp), %r9\n\t"           /* arg4: &out_idx */
  "callq sj_cvm_next_core\n\t"
  "movl 32(%rsp), %edx\n\t"
  "addq $48, %rsp\n\t"
  "popq %r9\n\t"
  "popq %r8\n\t"
  "popq %r11\n\t"
  "retq\n\t"
  ".seh_endproc\n"
);
#else
__asm__(
  ".text\n"
  ".p2align 4\n"
  ".globl lj_vm_next\n"
  ".hidden lj_vm_next\n"
  "lj_vm_next:\n\t"
  ".cfi_startproc\n\t"
  /* SysV C args: rdi = t, esi = idx */
  "pushq %r11\n\t.cfi_def_cfa_offset 16\n\t.cfi_offset %r11, -16\n\t"
  "pushq %rcx\n\t.cfi_def_cfa_offset 24\n\t.cfi_offset %rcx, -24\n\t"
  "subq $16, %rsp\n\t.cfi_def_cfa_offset 40\n\t"
  "leaq 40(%rsp), %rdx\n\t"          /* arg3: tmp_pair = entry_rsp(32) + 8 = 40 */
  "leaq 0(%rsp), %rcx\n\t"           /* arg4: &out_idx */
  "callq sj_cvm_next_core\n\t"
  "movl 0(%rsp), %edx\n\t"
  "addq $16, %rsp\n\t.cfi_def_cfa_offset 24\n\t"
  "popq %rcx\n\t.cfi_def_cfa_offset 16\n\t"
  "popq %r11\n\t.cfi_def_cfa_offset 8\n\t"
  "retq\n\t"
  ".cfi_endproc\n\t"

  ".p2align 4\n"
  ".globl lj_vm_next_fast\n"
  ".hidden lj_vm_next_fast\n"
  "lj_vm_next_fast:\n\t"
  ".cfi_startproc\n\t"
  /* Custom Tier-2 args even on SysV: rcx = t, edx = idx! Clobber ONLY rax, rcx, rdx, flags! */
  "pushq %r11\n\t.cfi_def_cfa_offset 16\n\t.cfi_offset %r11, -16\n\t"
  "pushq %rdi\n\t.cfi_def_cfa_offset 24\n\t.cfi_offset %rdi, -24\n\t"
  "pushq %rsi\n\t.cfi_def_cfa_offset 32\n\t.cfi_offset %rsi, -32\n\t"
  "subq $16, %rsp\n\t.cfi_def_cfa_offset 48\n\t"
  "movq %rcx, %rdi\n\t"              /* arg1: t */
  "movl %edx, %esi\n\t"              /* arg2: idx */
  "leaq 48(%rsp), %rdx\n\t"          /* arg3: tmp_pair = entry_rsp(40) + 8 = 48 */
  "leaq 0(%rsp), %rcx\n\t"           /* arg4: &out_idx */
  "callq sj_cvm_next_core\n\t"
  "movl 0(%rsp), %edx\n\t"
  "addq $16, %rsp\n\t.cfi_def_cfa_offset 32\n\t"
  "popq %rsi\n\t.cfi_def_cfa_offset 24\n\t"
  "popq %rdi\n\t.cfi_def_cfa_offset 16\n\t"
  "popq %r11\n\t.cfi_def_cfa_offset 8\n\t"
  "retq\n\t"
  ".cfi_endproc\n"
);
#endif

#endif /* LJ_HASJIT */

/* ======================================================================== */
/* == 3. Tier-2 Tail-Call Prune & All 22 Slab/Table/Closure Fast Helpers == */
/* ======================================================================== */

#if defined(STARVEJIT) && LJ_GC64 && LJ_TARGET_X64 && LJ_HASJIT

/* -- 3A. lj_vm_sj_tc_prune (clobbers FLAGS ONLY; preserves ALL 16 GPRs & XMMs!) -- */

SJ_USED static SJ_PRESERVE_ALL void sj_kern_tc_prune(ASMFunction *dispatch)
{
  global_State *g = sj_disp2g(dispatch);
  lua_State *L = gco2th(gcref(g->cur_L));
  uint32_t len = L->sj_tc_len;
  if (len != 0 && L->sj_tc != NULL) {
    int32_t slot = (int32_t)(tvref(g->jit_base) - tvref(L->stack));
    while (len > 0 && L->sj_tc[len - 1].frame_slot >= slot)
      len--;
    L->sj_tc_len = len;
    L->sj_tc_top = len ? (tvref(L->stack) + L->sj_tc[len - 1].frame_slot) : NULL;
  }
}

#if LJ_ABI_WIN
__asm__(
  ".text\n.p2align 4\n.globl lj_vm_sj_tc_prune\n"
  ".seh_proc lj_vm_sj_tc_prune\n"
  "lj_vm_sj_tc_prune:\n\t"
  "pushq %rax\n\t.seh_pushreg %rax\n\t"
  "pushq %rcx\n\t.seh_pushreg %rcx\n\t"
  "pushq %r11\n\t.seh_pushreg %r11\n\t"
  "subq $32, %rsp\n\t.seh_stackalloc 32\n\t.seh_endprologue\n\t"
  "movq %rbx, %rcx\n\t"
  "callq sj_kern_tc_prune\n\t"
  "addq $32, %rsp\n\t"
  "popq %r11\n\t"
  "popq %rcx\n\t"
  "popq %rax\n\t"
  "retq\n\t"
  ".seh_endproc\n"
);
#else
__asm__(
  ".text\n.p2align 4\n.globl lj_vm_sj_tc_prune\n.hidden lj_vm_sj_tc_prune\n"
  "lj_vm_sj_tc_prune:\n\t"
  ".cfi_startproc\n\t"
  "pushq %rax\n\t.cfi_def_cfa_offset 16\n\t.cfi_offset %rax, -16\n\t"
  "pushq %rdi\n\t.cfi_def_cfa_offset 24\n\t.cfi_offset %rdi, -24\n\t"
  "pushq %r11\n\t.cfi_def_cfa_offset 32\n\t.cfi_offset %r11, -32\n\t"
  "movq %r14, %rdi\n\t"
  "callq sj_kern_tc_prune\n\t"
  "popq %r11\n\t.cfi_def_cfa_offset 24\n\t"
  "popq %rdi\n\t.cfi_def_cfa_offset 16\n\t"
  "popq %rax\n\t.cfi_def_cfa_offset 8\n\t"
  "retq\n\t"
  ".cfi_endproc\n"
);
#endif

#if defined(SJ_USE_SLAB)

/* -- 3B. Pure-C Slab Allocator Primitives & Cold C Wrappers -------------- */

static LJ_AINLINE void *sj_slab_pop_bin(SJSlabBin *bin, size_t slot_sz)
{
  void *p = bin->freelist;
  if (p != NULL) {
    void *next = *(void **)p;
    bin->freelist = next;
    __builtin_prefetch(next, 0, 3);
    bin->free_cnt--;
    return p;
  }
  p = bin->bump;
  if (LJ_LIKELY((char *)p + slot_sz <= (char *)bin->bump_end)) {
    bin->bump = (char *)p + slot_sz;
    return p;
  }
  return NULL;
}

static LJ_AINLINE void sj_slab_push_bin(SJSlabBin *bin, void *p)
{
  *(void **)p = bin->freelist;
  bin->freelist = p;
  bin->free_cnt++;
}

static LJ_AINLINE void sj_slab_link_gc(global_State *g, GCobj *o, uint8_t gct, size_t total_sz)
{
  g->gc.total += total_sz;
  setgcrefr(o->gch.nextgc, g->gc.root);
  setgcref(g->gc.root, o);
  g->gcgen.young_objs++;
  o->gch.marked = (uint8_t)(g->gc.currentwhite & LJ_GC_WHITES);
  o->gch.gct = gct;
}

/* Outlined cold preserve_all wrappers around normal-C slow paths so hot
** preserve_all kernels remain XMM-free leaves! */

static SJ_COLD_PALL void sj_cold_prof_sample(global_State *g, size_t sz, int kind)
{
  sj_prof_alloc_sample_slow(gco2th(gcref(g->cur_L)), sz, kind);
}

static LJ_AINLINE void sj_slab_prof_check(global_State *g, size_t sz, int kind)
{
  if (LJ_UNLIKELY(g->sj_prof_alloc_on != 0)) {
    g->sj_prof_alloc_countdown -= (int64_t)sz;
    if (LJ_UNLIKELY(g->sj_prof_alloc_countdown <= 0))
      sj_cold_prof_sample(g, sz, kind);
  }
}

SJ_USED static SJ_COLD_PALL GCtab *sj_kern_tnew_slow(ASMFunction *dispatch, uint32_t ahsize)
{
  global_State *g = sj_disp2g(dispatch);
  return lj_tab_new1_slab_slow(gco2th(gcref(g->cur_L)), ahsize);
}

static SJ_COLD_PALL GCtab *sj_cold_tdup_slow(global_State *g, const GCtab *kt)
{
  return lj_tab_dup_slab_slow(gco2th(gcref(g->cur_L)), kt);
}

static SJ_COLD_PALL TValue *sj_cold_newref_str_slow(global_State *g, GCtab *t, GCstr *kstr)
{
  return lj_tab_newkey_str_slow(gco2th(gcref(g->cur_L)), t, kstr);
}

static SJ_COLD_PALL TValue *sj_cold_newref_gc_slow(global_State *g, GCtab *t, GCobj *key)
{
  return lj_tab_newkey_gc_slow(gco2th(gcref(g->cur_L)), t, key);
}

static SJ_COLD_PALL GCfunc *sj_cold_fnew_imm_slow(global_State *g, GCproto *pt, GCfuncL *parent)
{
  return sj_func_newL_imm_slab_slow(gco2th(gcref(g->cur_L)), pt, parent);
}

static SJ_COLD_PALL uint32_t sj_cold_tab_len_slow(GCtab *t)
{
  return (uint32_t)lj_tab_len(t);
}

/* -- 3C. Pure-C Kernels for IR_TNEW Slab Allocators ---------------------- */

SJ_USED static SJ_PRESERVE_ALL GCtab *sj_kern_tnew_empty(ASMFunction *dispatch)
{
  global_State *g = sj_disp2g(dispatch);
  GCtab *t = (GCtab *)sj_slab_pop_bin(&g->sj_slab.bins[SJ_SLAB_CLS_TAB], sizeof(GCtab));
  if (LJ_UNLIKELY(t == NULL))
    return sj_kern_tnew_slow(dispatch, 0);
  sj_slab_link_gc(g, obj2gco(t), (uint8_t)~LJ_TTAB, sizeof(GCtab));
  t->nomm = SJ_TAB_NOMM_INIT;
  t->colo = 0;
  *(uint32_t *)&t->sj_fb_slot = 0;
  setmref(t->array, NULL);
  setgcrefnull(t->metatable);
  t->asize = 0;
  t->hmask = 0;
  setmref(t->node, &g->nilnode);
  t->sj_freetop_ofs = 0;
  t->sj_str_bloom = 0;
  sj_slab_prof_check(g, sizeof(GCtab), 1);
  return t;
}

SJ_USED static SJ_PRESERVE_ALL GCtab *sj_kern_tnew_arr(ASMFunction *dispatch, uint32_t packed)
{
  global_State *g = sj_disp2g(dispatch);
  uint32_t asize = packed & 0xffu;
  uint32_t cls = (packed >> 8) & 0xffu;
  size_t slot_sz = (size_t)(packed >> 16);
  size_t actual_sz = sizeof(GCtab) + (size_t)asize * sizeof(TValue);
  GCtab *t = (GCtab *)sj_slab_pop_bin(&g->sj_slab.bins[cls], slot_sz);
  if (LJ_UNLIKELY(t == NULL))
    return sj_kern_tnew_slow(dispatch, asize);
  sj_slab_link_gc(g, obj2gco(t), (uint8_t)~LJ_TTAB, actual_sz);
  t->nomm = SJ_TAB_NOMM_INIT;
  t->colo = (int8_t)asize;
  *(uint32_t *)&t->sj_fb_slot = 0;
  setgcrefnull(t->metatable);
  t->asize = asize;
  t->hmask = 0;
  setmref(t->node, &g->nilnode);
  t->sj_freetop_ofs = 0;
  t->sj_str_bloom = 0;
  if (asize != 0) {
    TValue *arr = (TValue *)(t + 1);
    uint32_t i;
    setmref(t->array, arr);
    for (i = 0; i < asize; i++)
      setnilV(&arr[i]);
  } else {
    setmref(t->array, NULL);
  }
  sj_slab_prof_check(g, actual_sz, 1);
  return t;
}

static LJ_AINLINE void sj_clear_nodes(Node *node, uint32_t hsize)
{
  uint32_t i;
  for (i = 0; i < hsize; i++) {
    setnilV(&node[i].val);
    setnilV(&node[i].key);
    setmref(node[i].next, NULL);
  }
}

SJ_USED static SJ_PRESERVE_ALL GCtab *sj_kern_tnew_hcolo(ASMFunction *dispatch, uint32_t packed)
{
  global_State *g = sj_disp2g(dispatch);
  uint32_t hbits = packed & 0xffu;
  uint32_t cls = (packed >> 8) & 0xffu;
  size_t nsz = (size_t)(packed >> 16);
  size_t total_sz = sizeof(GCtab) + nsz;
  uint32_t hsize = 1u << hbits;
  GCtab *t = (GCtab *)sj_slab_pop_bin(&g->sj_slab.bins[cls], total_sz);
  Node *node;
  if (LJ_UNLIKELY(t == NULL))
    return sj_kern_tnew_slow(dispatch, hbits << 24);
  sj_slab_link_gc(g, obj2gco(t), (uint8_t)~LJ_TTAB, total_sz);
  t->nomm = SJ_TAB_NOMM_INIT;
  t->colo = (int8_t)(hbits | SJ_TAB_COLO_HASH);
  *(uint32_t *)&t->sj_fb_slot = 0;
  setmref(t->array, NULL);
  setgcrefnull(t->metatable);
  t->asize = 0;
  t->hmask = hsize - 1u;
  node = (Node *)(t + 1);
  setmref(t->node, node);
  t->sj_freetop_ofs = (int32_t)nsz;
  t->sj_str_bloom = 0;
  sj_clear_nodes(node, hsize);
  sj_slab_prof_check(g, total_sz, 1);
  return t;
}

SJ_USED static SJ_PRESERVE_ALL GCtab *sj_kern_tnew_hash(ASMFunction *dispatch, uint32_t packed)
{
  global_State *g = sj_disp2g(dispatch);
  uint32_t hbits = packed & 0xffu;
  uint32_t node_cls = (packed >> 8) & 0xffu;
  size_t nsz = (size_t)(packed >> 16);
  uint32_t hsize = 1u << hbits;
  GCtab *t = (GCtab *)sj_slab_pop_bin(&g->sj_slab.bins[SJ_SLAB_CLS_TAB], sizeof(GCtab));
  Node *node;
  if (LJ_UNLIKELY(t == NULL))
    return sj_kern_tnew_slow(dispatch, hbits << 24);
  node = (Node *)sj_slab_pop_bin(&g->sj_slab.bins[node_cls], nsz);
  if (LJ_UNLIKELY(node == NULL)) {
    sj_slab_push_bin(&g->sj_slab.bins[SJ_SLAB_CLS_TAB], t);
    return sj_kern_tnew_slow(dispatch, hbits << 24);
  }
  sj_slab_link_gc(g, obj2gco(t), (uint8_t)~LJ_TTAB, sizeof(GCtab) + nsz);
  t->nomm = SJ_TAB_NOMM_INIT;
  t->colo = 0;
  *(uint32_t *)&t->sj_fb_slot = 0;
  setmref(t->array, NULL);
  setgcrefnull(t->metatable);
  setmref(t->node, node);
  t->asize = 0;
  t->hmask = hsize - 1u;
  t->sj_freetop_ofs = (int32_t)nsz;
  t->sj_str_bloom = 0;
  sj_clear_nodes(node, hsize);
  sj_slab_prof_check(g, sizeof(GCtab) + nsz, 1);
  return t;
}

SJ_USED static SJ_PRESERVE_ALL GCtab *sj_kern_tnew_mixed(ASMFunction *dispatch, uint32_t packed)
{
  global_State *g = sj_disp2g(dispatch);
  uint32_t asize = packed & 0x1fu;
  uint32_t hbits = (packed >> 5) & 7u;
  uint32_t tab_cls = (packed >> 8) & 0xfu;
  uint32_t node_cls = (packed >> 12) & 0x1fu;
  size_t tab_slot_sz = (size_t)((packed >> 17) & 0x1fu) << 3;
  size_t nsz = (size_t)(packed >> 22) << 4;
  size_t actual_sz = sizeof(GCtab) + (size_t)asize * sizeof(TValue) + nsz;
  uint32_t hsize = 1u << hbits;
  GCtab *t = (GCtab *)sj_slab_pop_bin(&g->sj_slab.bins[tab_cls], tab_slot_sz);
  Node *node;
  TValue *arr;
  uint32_t i;

  if (LJ_UNLIKELY(t == NULL))
    return sj_kern_tnew_slow(dispatch, asize | (hbits << 24));
  node = (Node *)sj_slab_pop_bin(&g->sj_slab.bins[node_cls], nsz);
  if (LJ_UNLIKELY(node == NULL)) {
    sj_slab_push_bin(&g->sj_slab.bins[tab_cls], t);
    return sj_kern_tnew_slow(dispatch, asize | (hbits << 24));
  }
  sj_slab_link_gc(g, obj2gco(t), (uint8_t)~LJ_TTAB, actual_sz);
  t->nomm = SJ_TAB_NOMM_INIT;
  t->colo = (int8_t)asize;
  *(uint32_t *)&t->sj_fb_slot = 0;
  setgcrefnull(t->metatable);
  t->asize = asize;
  arr = (TValue *)(t + 1);
  setmref(t->array, arr);
  for (i = 0; i < asize; i++)
    setnilV(&arr[i]);
  t->hmask = hsize - 1u;
  setmref(t->node, node);
  t->sj_freetop_ofs = (int32_t)nsz;
  t->sj_str_bloom = 0;
  sj_clear_nodes(node, hsize);
  sj_slab_prof_check(g, actual_sz, 1);
  return t;
}

/* -- 3D. Pure-C Kernels for IR_TDUP & Skeleton/Feedback Table Cloners ---- */

static LJ_AINLINE void sj_copy_nodes_reloc(Node *dst, const Node *src, uint32_t hsize)
{
  ptrdiff_t delta = (char *)dst - (char *)src;
  uint32_t i;
  for (i = 0; i < hsize; i++) {
    TValue v = src[i].val;
    Node *nxt = nextnode(&src[i]);
    if (LJ_UNLIKELY(tvistab(&v)))
      setnilV(&v);
    dst[i].val = v;
    dst[i].key = src[i].key;
    setmref(dst[i].next, nxt ? (Node *)((char *)nxt + delta) : NULL);
  }
}

SJ_USED static SJ_PRESERVE_ALL GCtab *sj_kern_tdup_arr(
  ASMFunction *dispatch, const GCtab *kt, uint32_t packed)
{
  global_State *g = sj_disp2g(dispatch);
  uint32_t asize = packed & 0xffu;
  uint32_t cls = (packed >> 8) & 0xffu;
  size_t slot_sz = (size_t)(packed >> 16);
  size_t actual_sz = sizeof(GCtab) + (size_t)asize * sizeof(TValue);
  GCtab *t = (GCtab *)sj_slab_pop_bin(&g->sj_slab.bins[cls], slot_sz);
  if (LJ_UNLIKELY(t == NULL))
    return sj_cold_tdup_slow(g, kt);
  sj_slab_link_gc(g, obj2gco(t), (uint8_t)~LJ_TTAB, actual_sz);
  t->nomm = SJ_TAB_NOMM_INIT;
  t->colo = (int8_t)asize;
  *(uint32_t *)&t->sj_fb_slot = 0;
  setgcrefnull(t->metatable);
  t->asize = asize;
  t->hmask = 0;
  setmref(t->node, &g->nilnode);
  t->sj_freetop_ofs = 0;
  t->sj_str_bloom = 0;
  if (asize != 0) {
    TValue *dst = (TValue *)(t + 1);
    const TValue *src = tvref(kt->array);
    uint32_t i;
    setmref(t->array, dst);
    for (i = 0; i < asize; i++)
      dst[i] = src[i];
  } else {
    setmref(t->array, NULL);
  }
  sj_slab_prof_check(g, actual_sz, 1);
  return t;
}

SJ_USED static SJ_PRESERVE_ALL GCtab *sj_kern_tdup_hcolo(
  ASMFunction *dispatch, const GCtab *kt, uint32_t packed)
{
  global_State *g = sj_disp2g(dispatch);
  uint32_t hbits = packed & 0xffu;
  uint32_t cls = (packed >> 8) & 0xffu;
  size_t nsz = (size_t)(packed >> 16);
  size_t total_sz = sizeof(GCtab) + nsz;
  GCtab *t = (GCtab *)sj_slab_pop_bin(&g->sj_slab.bins[cls], total_sz);
  Node *dst;
  if (LJ_UNLIKELY(t == NULL))
    return sj_cold_tdup_slow(g, kt);
  dst = (Node *)(t + 1);
  sj_slab_link_gc(g, obj2gco(t), (uint8_t)~LJ_TTAB, total_sz);
  t->nomm = 0;
  t->colo = (int8_t)(hbits | SJ_TAB_COLO_HASH);
  *(uint32_t *)&t->sj_fb_slot = *(const uint32_t *)&kt->sj_fb_slot;
  setmref(t->array, NULL);
  setgcrefnull(t->metatable);
  setmref(t->node, dst);
  t->asize = 0;
  t->hmask = kt->hmask;
  t->sj_freetop_ofs = kt->sj_freetop_ofs;
  t->sj_str_bloom = kt->sj_str_bloom;
  sj_copy_nodes_reloc(dst, noderef(kt->node), kt->hmask + 1u);
  sj_slab_prof_check(g, total_sz, 1);
  return t;
}

SJ_USED static SJ_PRESERVE_ALL GCtab *sj_kern_tdup_hash(
  ASMFunction *dispatch, const GCtab *kt, uint32_t packed)
{
  global_State *g = sj_disp2g(dispatch);
  uint32_t node_cls = (packed >> 8) & 0xffu;
  size_t nsz = (size_t)(packed >> 16);
  GCtab *t = (GCtab *)sj_slab_pop_bin(&g->sj_slab.bins[SJ_SLAB_CLS_TAB], sizeof(GCtab));
  Node *dst;
  if (LJ_UNLIKELY(t == NULL))
    return sj_cold_tdup_slow(g, kt);
  dst = (Node *)sj_slab_pop_bin(&g->sj_slab.bins[node_cls], nsz);
  if (LJ_UNLIKELY(dst == NULL)) {
    sj_slab_push_bin(&g->sj_slab.bins[SJ_SLAB_CLS_TAB], t);
    return sj_cold_tdup_slow(g, kt);
  }
  sj_slab_link_gc(g, obj2gco(t), (uint8_t)~LJ_TTAB, sizeof(GCtab) + nsz);
  t->nomm = 0;
  t->colo = 0;
  *(uint32_t *)&t->sj_fb_slot = *(const uint32_t *)&kt->sj_fb_slot;
  setmref(t->array, NULL);
  setgcrefnull(t->metatable);
  setmref(t->node, dst);
  t->asize = 0;
  t->hmask = kt->hmask;
  t->sj_freetop_ofs = kt->sj_freetop_ofs;
  t->sj_str_bloom = kt->sj_str_bloom;
  sj_copy_nodes_reloc(dst, noderef(kt->node), kt->hmask + 1u);
  sj_slab_prof_check(g, sizeof(GCtab) + nsz, 1);
  return t;
}

static LJ_AINLINE uint32_t sj_hcolo_cls_for_hbits(uint32_t hbits)
{
  return (uint32_t)((0x001815120f0d0b00ULL >> (hbits * 8u)) & 0xffu);
}

SJ_USED static SJ_PRESERVE_ALL GCtab *sj_kern_tdup_skel(
  ASMFunction *dispatch, const SJProtoTpl *ptpl)
{
  global_State *g = sj_disp2g(dispatch);
  uint32_t hbits;
  size_t nsz;
  GCtab *t;
  Node *dst;

  while (LJ_UNLIKELY(ptpl->retired != 0)) {
    if (ptpl->upgrade_id != 0) {
      ptpl = &g->sj_tpl_pool[ptpl->upgrade_id - 1u];
      continue;
    }
    if (ptpl->upgrade_hbits >= 1u && ptpl->upgrade_hbits <= SJ_SLAB_MAX_HBITS) {
      uint32_t uh = ptpl->upgrade_hbits;
      uint32_t ucls = sj_hcolo_cls_for_hbits(uh);
      uint32_t packed = uh | (ucls << 8) | ((24u << uh) << 16);
      t = (uh <= SJ_TAB_COLO_HASH_MAX) ?
	  sj_kern_tnew_hcolo(dispatch, packed) :
	  sj_kern_tnew_hash(dispatch, packed);
      if (LJ_UNLIKELY(t == NULL))
	return sj_cold_tdup_slow(g, ptpl->gc_tpl);
      if (uh < SJ_TNEW_FB_MAX_HBITS) {
	t->sj_fb_slot = ptpl->fb_slot & SJ_TAB_FB_SLOT_MASK;
	t->sj_fb_gen = ptpl->fb_gen;
      }
      return t;
    }
    break;
  }

  hbits = ptpl->hbits;
  nsz = (size_t)ptpl->hsize * sizeof(Node);
  if (hbits <= SJ_TAB_COLO_HASH_MAX) {
    t = (GCtab *)sj_slab_pop_bin(&g->sj_slab.bins[ptpl->slab_cls], sizeof(GCtab) + nsz);
    if (LJ_UNLIKELY(t == NULL))
      return sj_cold_tdup_slow(g, ptpl->gc_tpl);
    dst = (Node *)(t + 1);
    sj_slab_link_gc(g, obj2gco(t), (uint8_t)~LJ_TTAB, sizeof(GCtab) + nsz);
    t->colo = (int8_t)(hbits | SJ_TAB_COLO_HASH);
  } else {
    t = (GCtab *)sj_slab_pop_bin(&g->sj_slab.bins[SJ_SLAB_CLS_TAB], sizeof(GCtab));
    if (LJ_UNLIKELY(t == NULL))
      return sj_cold_tdup_slow(g, ptpl->gc_tpl);
    dst = (Node *)sj_slab_pop_bin(&g->sj_slab.bins[ptpl->slab_cls], nsz);
    if (LJ_UNLIKELY(dst == NULL)) {
      sj_slab_push_bin(&g->sj_slab.bins[SJ_SLAB_CLS_TAB], t);
      return sj_cold_tdup_slow(g, ptpl->gc_tpl);
    }
    sj_slab_link_gc(g, obj2gco(t), (uint8_t)~LJ_TTAB, sizeof(GCtab) + nsz);
    t->colo = 0;
  }

  t->nomm = ptpl->nomm_safe ? SJ_TAB_NOMM_INIT : 0;
  t->sj_fb_slot = ptpl->fb_slot;
  t->sj_fb_gen = ptpl->fb_gen;
  t->sj_fb_voted = 0;
  setmref(t->array, NULL);
  setgcrefnull(t->metatable);
  setmref(t->node, dst);
  t->asize = 0;
  t->hmask = (uint32_t)ptpl->hsize - 1u;
  t->sj_freetop_ofs = (int32_t)((uint32_t)ptpl->freetop_i * (uint32_t)sizeof(Node));
  t->sj_str_bloom = ptpl->str_bloom;
  memcpy(dst, ptpl->raw_nodes, nsz);
  {
    uint32_t i, nc = ptpl->nchains;
    for (i = 0; i < nc; i++)
      setmref(dst[ptpl->chain_src[i]].next, &dst[ptpl->chain_dst[i]]);
  }
  sj_slab_prof_check(g, sizeof(GCtab) + nsz, 1);
  return t;
}

SJ_USED static SJ_PRESERVE_ALL GCtab *sj_kern_tdup_skel_idx(
  ASMFunction *dispatch, uint32_t tpl_idx)
{
  global_State *g = sj_disp2g(dispatch);
  return sj_kern_tdup_skel(dispatch, &g->sj_tpl_pool[tpl_idx - 1u]);
}

static GCtab *sj_alloc_shaped_tab(
  GG_State *gg, SJTNewFB *fb, uint32_t slot_idx, const BCIns *pc)
{
  global_State *g = &gg->g;
  uint32_t decl_hbits, root_id, cap_cls, cap_half, cap_bytes, slab_cls;
  SJShape *sh;
  GCtab *t;
  TValue *slots;
  uint32_t i, nslots;

  if (LJ_UNLIKELY(g->sj_prof_alloc_on != 0))
    return NULL;
  decl_hbits = (uint32_t)(*(const uint16_t *)((const char *)pc - 2)) >> 11;
  root_id = decl_hbits + 1u;
  if (root_id > gg->sj_shape_count || gg->sj_shapes == NULL)
    return NULL;
  sh = gg->sj_shapes[root_id];
  if (sh == NULL)
    return NULL;
  cap_cls = fb->shape_cap_cls;
  if (cap_cls >= SJ_SHAPE_NCAPCLS)
    return NULL;
  cap_half = (uint32_t)((0x0073148310620c41ULL >> (cap_cls * 5u)) & 31u);
  cap_bytes = cap_half << 4;
  slab_cls = (cap_cls == 0) ? SJ_SLAB_CLS_SHAPE0 : (cap_cls + SJ_SLAB_CLS_SHAPE_BASE);
  t = (GCtab *)sj_slab_pop_bin(&g->sj_slab.bins[slab_cls], sizeof(GCtab) + cap_bytes);
  if (LJ_UNLIKELY(t == NULL))
    return NULL;

  sj_slab_link_gc(g, obj2gco(t), (uint8_t)~LJ_TTAB, sizeof(GCtab) + cap_bytes);
  t->nomm = SJ_TAB_NOMM_INIT;
  t->colo = (int8_t)(cap_cls + SJ_TAB_COLO_SHAPE);
  t->sj_fb_slot = (uint16_t)((slot_idx + 1u) | SJ_TAB_UNMARKED_OOP);
  t->sj_fb_gen = fb->gen;
  t->sj_fb_voted = 0;
  slots = (TValue *)(t + 1);
  setmref(t->array, slots);
  setgcrefnull(t->metatable);
  setmref(t->node, sh);
  t->asize = 0;
  t->hmask = 0;
  t->sj_freetop_ofs = (int32_t)((cap_cls << 16) | SJ_SHAPE_TAG | SJ_SHAPE_COLO | sh->id);
  t->sj_str_bloom = 0;
  nslots = cap_bytes >> 3;
  for (i = 0; i < nslots; i++)
    setnilV(&slots[i]);
  return t;
}

SJ_USED static SJ_PRESERVE_ALL GCtab *sj_kern_tnew_fb(
  ASMFunction *dispatch, GCfunc *fn, const BCIns *pc)
{
  GG_State *gg = sj_disp2gg(dispatch);
  global_State *g = &gg->g;
  uint16_t cslot;

  if (!g->sj_tnew_presize)
    return sj_kern_tnew_empty(dispatch);

  cslot = fn->l.sj_tnew_slot;
  if (cslot != 0) {
    uintptr_t pcoffs = ((uintptr_t)pc - (uintptr_t)mref(fn->l.pc, const BCIns)) >> 2;
    if ((cslot & SJ_FUNC_TNEW_SHAPE_BIT) == 0) {
      if (!g->sj_tnew_tpl_disabled && pcoffs == fn->l.sj_tnew_pcoffs) {
	const SJProtoTpl *ptpl = &g->sj_tpl_pool[cslot - 1u];
	if (ptpl->retired == 0) {
	  g->sj_tpl_clock++;
	  return sj_kern_tdup_skel(dispatch, ptpl);
	}
	fn->l.sj_tnew_slot = 0;
      }
    } else if (!g->sj_no_shape && pcoffs == fn->l.sj_tnew_pcoffs && g->sj_tnew_fb != NULL) {
      uint32_t sidx = (cslot & SJ_FUNC_TNEW_SLOT_MASK) - 1u;
      SJTNewFB *fb = &g->sj_tnew_fb[sidx];
      if (fb->asize_idx == 0 && fb->shape_votes >= 4u)
	return sj_alloc_shaped_tab(gg, fb, sidx, pc);
      fn->l.sj_tnew_slot = 0;
    }
  }

  if (g->sj_tnew_fb == NULL)
    return NULL;

  {
    uint64_t key = ((uint64_t)(uintptr_t)fn * 0x9e3779b97f4a7c15ULL) ^
		   ((uint64_t)(uintptr_t)pc * 0xbf58476d1ce4e5b9ULL);
    uint32_t slot = (uint32_t)(key ^ (key >> 32)) & SJ_TNEW_FB_MASK;
    uint64_t tag = key ? key : 1ULL;
    SJTNewFB *fb = &g->sj_tnew_fb[slot];
    GCtab *t = NULL;
    int attach_fb = 1;

    if (fb->tag != tag) {
      uint32_t base_slot = slot & ~3u;
      uint32_t w;
      fb = NULL;
      for (w = 0; w < 4u; w++) {
	if (g->sj_tnew_fb[base_slot + w].tag == tag) {
	  slot = base_slot + w;
	  fb = &g->sj_tnew_fb[slot];
	  break;
	}
      }
      if (fb == NULL)
	return NULL;
    }

    if (!g->sj_no_shape && fb->asize_idx == 0 && fb->shape_votes >= 4u)
      return sj_alloc_shaped_tab(gg, fb, slot, pc);

    if (*(const uint16_t *)((const char *)pc - 2) != 0)
      return NULL;

    if (fb->tpl_state == 3u) {
      if (!g->sj_tnew_tpl_disabled) {
	if (fb->tpl_id == 0)
	  return NULL;
	g->sj_tpl_clock++;
	return sj_kern_tdup_skel(dispatch, &g->sj_tpl_pool[fb->tpl_id - 1u]);
      }
    } else if (fb->tpl_state != 4u) {
      if (fb->tpl_state != 0 || fb->alloc_cnt < 4u || fb->hbits != 0 || fb->asize_idx != 0)
	return NULL;
      t = sj_kern_tnew_empty(dispatch);
      if (t == NULL)
	return NULL;
      goto stamp_fb;
    }

    /* Presized path (tpl_state == 4 or tpl_disabled fallback). */
    if (fb->asize_idx != 0) {
      t = sj_kern_tnew_empty(dispatch);
      if (t == NULL)
	return NULL;
    } else {
      uint32_t hb = fb->hbits;
      if (hb == 0) {
	t = sj_kern_tnew_empty(dispatch);
	if (t == NULL)
	  return NULL;
      } else {
	uint32_t ucls, packed;
	if (hb > SJ_SLAB_MAX_HBITS)
	  return NULL;
	ucls = sj_hcolo_cls_for_hbits(hb);
	packed = hb | (ucls << 8) | ((24u << hb) << 16);
	if (hb <= SJ_TAB_COLO_HASH_MAX) {
	  t = sj_kern_tnew_hcolo(dispatch, packed);
	  if (t == NULL)
	    return NULL;
	  t->hmask = 0;
	  setmref(t->node, &g->nilnode);
	  t->sj_freetop_ofs = 0;
	} else {
	  t = sj_kern_tnew_hash(dispatch, packed);
	  if (t == NULL)
	    return NULL;
	  if (fb->hbits >= SJ_TNEW_FB_MAX_HBITS)
	    attach_fb = 0;
	}
      }
    }

stamp_fb:
    if (attach_fb) {
      uint8_t dc;
      t->sj_fb_slot = (uint16_t)(slot + 1u);
      t->sj_fb_gen = fb->gen;
      dc = (uint8_t)(fb->decay_cnt + 1u);
      if (dc >= 32u) {
	uint32_t i;
	fb->decay_cnt = 0;
	for (i = 0; i < 6u; i++)
	  fb->h_lvl_votes[i] >>= 1;
	fb->a_votes >>= 1;
      } else {
	fb->decay_cnt = dc;
      }
    }
    return t;
  }
}

/* -- 3E. Pure-C Kernels for IR_NEWREF, FNEW_IMM, TAB_LEN/ISEMPTY & HREF -- */

static LJ_AINLINE void sj_newref_stamp_str(global_State *g, GCtab *t, GCstr *kstr)
{
  t->sj_str_bloom |= (1u << (kstr->sid & 31u));
  if ((t->sj_fb_voted & SJ_TAB_EVER_MT) != 0) {
    kstr->hashalg |= SJ_STR_IN_MT;
    if (obj2gco(kstr) == gcref(g->gcroot[GCROOT_MMNAME + MM_mode]))
      t->sj_fb_voted &= (uint8_t)~SJ_TAB_NO_WEAK_MT;
  }
  if (!(kstr->hashalg & SJ_STR_IN_OOP_INST)) {
    GCtab *mt = tabref(t->metatable);
    if (mt != NULL &&
	(mt->sj_fb_voted & (SJ_TAB_EVER_MT | SJ_TAB_OOP_MT)) == (SJ_TAB_EVER_MT | SJ_TAB_OOP_MT))
      kstr->hashalg |= SJ_STR_IN_OOP_INST;
    else
      t->sj_fb_slot |= SJ_TAB_UNMARKED_OOP;
  }
}

SJ_USED static SJ_PRESERVE_ALL TValue *sj_kern_newref_str(
  ASMFunction *dispatch, GCtab *t, GCstr *kstr)
{
  global_State *g = sj_disp2g(dispatch);
  uint32_t hmask;
  Node *mp;

  if ((isblack(obj2gco(t)) && iswhite(obj2gco(kstr))) || t->hmask == 0)
    return sj_cold_newref_str_slow(g, t, kstr);
  if (obj2gco(t) == gcval(&g->registrytv))
    return sj_cold_newref_str_slow(g, t, kstr);

  hmask = t->hmask;
  mp = &noderef(t->node)[kstr->sid & hmask];
  if (tvisnil(&mp->val)) {
    if (!tvisnil(&mp->key))
      return sj_cold_newref_str_slow(g, t, kstr);
    if (t->sj_freetop_ofs == 0) {
      Node *base_n, *other;
      if (hmask != 1u)
	return sj_cold_newref_str_slow(g, t, kstr);
      base_n = noderef(t->node);
      other = (mp == base_n) ? (base_n + 1) : base_n;
      if (!tvisnil(&other->key)) {
	if (t->asize != 0 || tvisnil(&other->val) || !tvisstr(&other->key))
	  return sj_cold_newref_str_slow(g, t, kstr);
      }
    }
    sj_newref_stamp_str(g, t, kstr);
    mp->key.u64 = (uint64_t)(uintptr_t)kstr | ((uint64_t)LJ_TSTR << 47);
    return &mp->val;
  }

  /* Occupied mainpos: non-evicting same-mainpos string collision fast path. */
  if (tvisstr(&mp->key) && ((strV(&mp->key)->sid ^ kstr->sid) & hmask) == 0) {
    int32_t fofs = t->sj_freetop_ofs;
    Node *base_n = noderef(t->node);
    if (fofs == 0) {
      if (hmask != 1u || t->asize != 0)
	return sj_cold_newref_str_slow(g, t, kstr);
      fofs = 2 * (int32_t)sizeof(Node);
    }
    while (fofs > 0) {
      Node *fn;
      fofs -= (int32_t)sizeof(Node);
      fn = (Node *)((char *)base_n + fofs);
      if (tvisnil(&fn->key)) {
	t->sj_freetop_ofs = fofs;
	setmref(fn->next, nextnode(mp));
	setmref(mp->next, fn);
	sj_newref_stamp_str(g, t, kstr);
	fn->key.u64 = (uint64_t)(uintptr_t)kstr | ((uint64_t)LJ_TSTR << 47);
	return &fn->val;
      }
    }
  }
  return sj_cold_newref_str_slow(g, t, kstr);
}

SJ_USED static SJ_PRESERVE_ALL TValue *sj_kern_newref_gc(
  ASMFunction *dispatch, GCtab *t, GCobj *key)
{
  global_State *g = sj_disp2g(dispatch);
  uint64_t tagged_k;
  uint32_t h_key, hmask;
  Node *mp;

  if ((isblack(obj2gco(t)) && iswhite(key)) || (int32_t)t->sj_freetop_ofs <= 0)
    return sj_cold_newref_gc_slow(g, t, key);
  if (obj2gco(t) == gcval(&g->registrytv))
    return sj_cold_newref_gc_slow(g, t, key);

  tagged_k = ((~(uint64_t)key->gch.gct) << 47) | (uint64_t)(uintptr_t)key;
  h_key = sj_cvm_hashgcref_u64(tagged_k);
  hmask = t->hmask;
  mp = &noderef(t->node)[h_key & hmask];

  if (tvisnil(&mp->val)) {
    if (!tvisnil(&mp->key))
      return sj_cold_newref_gc_slow(g, t, key);
    mp->key.u64 = tagged_k;
    return &mp->val;
  }

  /* Occupied mainpos: non-evicting same-mainpos GC-key collision fast path. */
  {
    uint32_t mp_it = itype(&mp->key);
    if (mp_it >= LJ_TUDATA && mp_it < LJ_TSTR &&
	((sj_cvm_hashgcref_u64(mp->key.u64) ^ h_key) & hmask) == 0) {
      int32_t fofs = t->sj_freetop_ofs;
      Node *base_n = noderef(t->node);
      while (fofs > 0) {
	Node *fn;
	fofs -= (int32_t)sizeof(Node);
	fn = (Node *)((char *)base_n + fofs);
	if (tvisnil(&fn->key)) {
	  t->sj_freetop_ofs = fofs;
	  setmref(fn->next, nextnode(mp));
	  setmref(mp->next, fn);
	  fn->key.u64 = tagged_k;
	  return &fn->val;
	}
      }
    }
  }
  return sj_cold_newref_gc_slow(g, t, key);
}

static LJ_AINLINE GCobj *sj_alloc_imm_uv(global_State *g, GCfuncL *parent, uint16_t uvi)
{
  GCupval *uv;
  if (!(uvi & PROTO_UV_LOCAL))
    return gcref(parent->uvptr[uvi]);
  uv = (GCupval *)sj_slab_pop_bin(&g->sj_slab.bins[SJ_SLAB_CLS_UPVAL], sizeof(GCupval));
  if (LJ_UNLIKELY(uv == NULL))
    return NULL;
  sj_slab_link_gc(g, obj2gco(uv), (uint8_t)~LJ_TUPVAL, sizeof(GCupval));
  uv->closed = 1;
  uv->immutable = (uint8_t)((uvi >> 14) & 1u);
  setnilV(&uv->tv);
  setmref(uv->v, &uv->tv);
  uv->dhash = ((uint32_t)uvi << 24) ^ (uint32_t)(uintptr_t)mref(parent->pc, void);
  return obj2gco(uv);
}

SJ_USED static SJ_PRESERVE_ALL GCfunc *sj_kern_fnew_imm(
  ASMFunction *dispatch, GCfuncL *parent, GCproto *pt)
{
  global_State *g = sj_disp2g(dispatch);
  uint32_t nuv = pt->sizeuv;
  const uint16_t *uv_tab = proto_uv(pt);
  GCobj *uv0 = NULL, *uv1 = NULL;
  size_t fn_sz;
  GCfunc *fn;

  if (nuv >= 1u) {
    uv0 = sj_alloc_imm_uv(g, parent, uv_tab[0]);
    if (LJ_UNLIKELY(uv0 == NULL))
      return sj_cold_fnew_imm_slow(g, pt, parent);
    if (nuv >= 2u) {
      uv1 = sj_alloc_imm_uv(g, parent, uv_tab[1]);
      if (LJ_UNLIKELY(uv1 == NULL))
	return sj_cold_fnew_imm_slow(g, pt, parent);
    }
  }

  fn_sz = sizeLfunc(nuv);
  fn = (GCfunc *)sj_slab_pop_bin(&g->sj_slab.bins[SJ_SLAB_CLS_LFUNC0 + nuv], fn_sz);
  if (LJ_UNLIKELY(fn == NULL))
    return sj_cold_fnew_imm_slow(g, pt, parent);

  sj_slab_link_gc(g, obj2gco(fn), (uint8_t)~LJ_TFUNC, fn_sz);
  fn->l.ffid = FF_LUA;
  fn->l.nupvalues = (uint8_t)nuv;
  *(uint32_t *)&fn->l.sj_tnew_slot = 0;
  setmref(fn->l.pc, proto_bc(pt));
  setgcrefr(fn->l.env, parent->env);
  if (nuv >= 1u) {
    setgcref(fn->l.uvptr[0], uv0);
    if (nuv >= 2u)
      setgcref(fn->l.uvptr[1], uv1);
  }
  if ((pt->flags & 0xe0u) != 0xe0u)
    pt->flags = (uint8_t)(pt->flags + PROTO_CLCOUNT);
  sj_slab_prof_check(g, fn_sz, SJ_PROF_ALLOC_FUNC);
  return fn;
}

SJ_USED static SJ_PRESERVE_ALL uint32_t sj_kern_tab_len(GCtab *t)
{
  uint32_t asize = t->asize;
  if (asize > 1u) {
    uint32_t hi = asize - 1u;
    const TValue *arr = tvref(t->array);
    if (tvisnil(&arr[hi])) {
      uint32_t lo = 0;
      while (hi > lo + 1u) {
	uint32_t mid = (lo + hi) >> 1;
	if (tvisnil(&arr[mid]))
	  hi = mid;
	else
	  lo = mid;
      }
      return lo;
    }
    if (t->hmask == 0)
      return hi;
    return sj_cold_tab_len_slow(t);
  }
  if (t->hmask != 0)
    return sj_cold_tab_len_slow(t);
  return 0;
}

SJ_USED static SJ_PRESERVE_ALL void sj_kern_tab_remove_shift(
  GCtab *t, uint32_t pos, uint32_t len)
{
  TValue *arr = tvref(t->array);
  for (; pos < len; pos++)
    arr[pos] = arr[pos + 1u];
  setnilV(&arr[len]);
}

SJ_USED static SJ_PRESERVE_ALL uint32_t sj_kern_tab_isempty(GCtab *t)
{
  uint32_t asize = t->asize;
  if (asize != 0) {
    const TValue *arr = tvref(t->array);
    uint32_t i;
    if (!tvisnil(&arr[asize - 1u]))
      return 0;
    for (i = 0; i + 1u < asize; i++) {
      if (!tvisnil(&arr[i]))
	return 0;
    }
  }
  if (t->hmask != 0) {
    const Node *node = noderef(t->node);
    uint32_t i, hmask = t->hmask;
    for (i = 0; i <= hmask; i++) {
      if (!tvisnil(&node[i].val))
	return 0;
    }
    return 1;
  }
  if (sj_tab_is_shaped(t)) {
    SJShape *sh = (SJShape *)mref(t->node, void);
    const TValue *slots = tvref(t->array);
    uint32_t i, nkeys = sh->nkeys;
    for (i = 0; i < nkeys; i++) {
      if (!tvisnil(&slots[i]))
	return 0;
    }
  }
  return 1;
}

/* Returns 1 if present & non-nil (ZF=0), 0 if absent or nil (ZF=1). */
SJ_USED static SJ_PRESERVE_ALL int sj_kern_href_str_nil(
  GCtab *t, GCstr *k, int check_bloom)
{
  if (check_bloom && (t->sj_str_bloom & (1u << (k->sid & 31u))) == 0)
    return 0;
  if (sj_tab_is_shaped(t)) {
    SJShape *sh = (SJShape *)mref(t->node, void);
    uint32_t mask = sh->hash_mask;
    const uint8_t *shash = sh->slot_hash;
    GCstr *const *keys = sh->keys;
    uint32_t h;
    if (mask == 0 || shash == NULL)
      return 0;
    h = k->sid & mask;
    for (;;) {
      uint32_t slot = shash[h];
      if (slot == 0)
	return 0;
      if (keys[slot - 1u] == k)
	return !tvisnil(&tvref(t->array)[slot - 1u]);
      h = (h + 1u) & mask;
    }
  }
  {
    uint64_t key_tv = (uint64_t)(uintptr_t)k | ((uint64_t)LJ_TSTR << 47);
    const Node *n = &noderef(t->node)[k->sid & t->hmask];
    do {
      if (n->key.u64 == key_tv)
	return !tvisnil(&n->val);
      n = nextnode(n);
    } while (n != NULL);
  }
  return 0;
}

SJ_USED static SJ_PRESERVE_ALL TValue *sj_kern_href_str_shape(
  GCtab *t, uintptr_t k_raw_or_tagged)
{
  GCstr *k = (GCstr *)(k_raw_or_tagged & LJ_GCVMASK);
  SJShape *sh = (SJShape *)mref(t->node, void);
  uint32_t mask = sh->hash_mask;
  const uint8_t *shash = sh->slot_hash;
  GCstr *const *keys = sh->keys;
  uint32_t h;
  if (mask == 0 || shash == NULL)
    return NULL;
  h = k->sid & mask;
  for (;;) {
    uint32_t slot = shash[h];
    if (slot == 0)
      return NULL;
    if (keys[slot - 1u] == k)
      return &tvref(t->array)[slot - 1u];
    h = (h + 1u) & mask;
  }
}

/* -- 3F. Localized Tier-2 Custom-ABI Entry Adapters ---------------------- */

#if LJ_ABI_WIN

/* Win64: RID_DISPATCH = rbx; C args: rcx, rdx, r8, r9; 32B shadow space.
** Entry rsp % 16 == 8. Push N regs + sub -> rsp % 16 == 0 before callq!
** Full .seh_proc / .seh_pushreg / .seh_stackalloc metadata guarantees
** err_unwind_win_jit unwinds cleanly through any throwing slow path! */
#define SJ_STUB_DISP0(pub, kern) \
  __asm__(".text\n.p2align 4\n.globl " #pub "\n.seh_proc " #pub "\n" #pub ":\n\t" \
    "pushq %r11\n\t.seh_pushreg %r11\n\t" \
    "subq $32, %rsp\n\t.seh_stackalloc 32\n\t.seh_endprologue\n\t" \
    "movq %rbx, %rcx\n\t" \
    "callq " #kern "\n\t" \
    "addq $32, %rsp\n\t" \
    "popq %r11\n\t" \
    "retq\n\t.seh_endproc\n");

/* Input: ecx, DISPATCH(rbx) -> C(rbx, ecx). Clobbers ONLY rax, rcx, flags! */
#define SJ_STUB_DISP_ECX(pub, kern) \
  __asm__(".text\n.p2align 4\n.globl " #pub "\n.seh_proc " #pub "\n" #pub ":\n\t" \
    "pushq %r11\n\t.seh_pushreg %r11\n\t" \
    "pushq %rdx\n\t.seh_pushreg %rdx\n\t" \
    "subq $40, %rsp\n\t.seh_stackalloc 40\n\t.seh_endprologue\n\t" \
    "movl %ecx, %edx\n\t" \
    "movq %rbx, %rcx\n\t" \
    "callq " #kern "\n\t" \
    "addq $40, %rsp\n\t" \
    "popq %rdx\n\t" \
    "popq %r11\n\t" \
    "retq\n\t.seh_endproc\n");

/* Input: rcx, DISPATCH(rbx) -> C(rbx, rcx). Clobbers ONLY rax, rcx, rdx, flags! */
#define SJ_STUB_DISP_RCX(pub, kern) \
  __asm__(".text\n.p2align 4\n.globl " #pub "\n.seh_proc " #pub "\n" #pub ":\n\t" \
    "pushq %r11\n\t.seh_pushreg %r11\n\t" \
    "subq $32, %rsp\n\t.seh_stackalloc 32\n\t.seh_endprologue\n\t" \
    "movq %rcx, %rdx\n\t" \
    "movq %rbx, %rcx\n\t" \
    "callq " #kern "\n\t" \
    "addq $32, %rsp\n\t" \
    "popq %r11\n\t" \
    "retq\n\t.seh_endproc\n");

/* Input: rcx, rdx, DISPATCH(rbx) -> C(rbx, rcx, rdx). Clobbers ONLY rax, rcx, rdx, flags! */
#define SJ_STUB_DISP_RCX_RDX(pub, kern) \
  __asm__(".text\n.p2align 4\n.globl " #pub "\n.seh_proc " #pub "\n" #pub ":\n\t" \
    "pushq %r11\n\t.seh_pushreg %r11\n\t" \
    "pushq %r8\n\t.seh_pushreg %r8\n\t" \
    "subq $40, %rsp\n\t.seh_stackalloc 40\n\t.seh_endprologue\n\t" \
    "movq %rdx, %r8\n\t" \
    "movq %rcx, %rdx\n\t" \
    "movq %rbx, %rcx\n\t" \
    "callq " #kern "\n\t" \
    "addq $40, %rsp\n\t" \
    "popq %r8\n\t" \
    "popq %r11\n\t" \
    "retq\n\t.seh_endproc\n");

/* Input: rcx (no DISPATCH) -> C(rcx). */
#define SJ_STUB_RCX1(pub, kern) \
  __asm__(".text\n.p2align 4\n.globl " #pub "\n.seh_proc " #pub "\n" #pub ":\n\t" \
    "pushq %r11\n\t.seh_pushreg %r11\n\t" \
    "subq $32, %rsp\n\t.seh_stackalloc 32\n\t.seh_endprologue\n\t" \
    "callq " #kern "\n\t" \
    "addq $32, %rsp\n\t" \
    "popq %r11\n\t" \
    "retq\n\t.seh_endproc\n");

__asm__(
  ".text\n"
  ".p2align 4\n.globl lj_vm_tab_remove_shift_fast\n"
  ".seh_proc lj_vm_tab_remove_shift_fast\n"
  "lj_vm_tab_remove_shift_fast:\n\t"
  "pushq %r11\n\t.seh_pushreg %r11\n\t"
  "subq $32, %rsp\n\t.seh_stackalloc 32\n\t.seh_endprologue\n\t"
  "callq sj_kern_tab_remove_shift\n\t"
  "addq $32, %rsp\n\t"
  "popq %r11\n\t"
  "retq\n\t"
  ".seh_endproc\n\t"

  /* ZF-only output: MUST NOT use addq on %rsp after testl (use leaq)! */
  ".p2align 4\n.globl lj_vm_href_str_nil_fast\n"
  ".seh_proc lj_vm_href_str_nil_fast\n"
  "lj_vm_href_str_nil_fast:\n\t"
  "pushq %rax\n\t.seh_pushreg %rax\n\t"
  "pushq %r8\n\t.seh_pushreg %r8\n\t"
  "pushq %r11\n\t.seh_pushreg %r11\n\t"
  "subq $32, %rsp\n\t.seh_stackalloc 32\n\t.seh_endprologue\n\t"
  "movl $1, %r8d\n\t"
  "callq sj_kern_href_str_nil\n\t"
  "testl %eax, %eax\n\t"
  "leaq 32(%rsp), %rsp\n\t"
  "popq %r11\n\t"
  "popq %r8\n\t"
  "popq %rax\n\t"
  "retq\n\t"
  ".seh_endproc\n\t"

  ".p2align 4\n.globl lj_vm_href_str_nil_probe\n"
  ".seh_proc lj_vm_href_str_nil_probe\n"
  "lj_vm_href_str_nil_probe:\n\t"
  "pushq %rax\n\t.seh_pushreg %rax\n\t"
  "pushq %r8\n\t.seh_pushreg %r8\n\t"
  "pushq %r11\n\t.seh_pushreg %r11\n\t"
  "subq $32, %rsp\n\t.seh_stackalloc 32\n\t.seh_endprologue\n\t"
  "xorl %r8d, %r8d\n\t"
  "callq sj_kern_href_str_nil\n\t"
  "testl %eax, %eax\n\t"
  "leaq 32(%rsp), %rsp\n\t"
  "popq %r11\n\t"
  "popq %r8\n\t"
  "popq %rax\n\t"
  "retq\n\t"
  ".seh_endproc\n\t"

  ".p2align 4\n.globl lj_vm_href_str_shape_fast\n"
  ".seh_proc lj_vm_href_str_shape_fast\n"
  "lj_vm_href_str_shape_fast:\n\t"
  "pushq %rax\n\t.seh_pushreg %rax\n\t"
  "pushq %rdx\n\t.seh_pushreg %rdx\n\t"
  "pushq %r11\n\t.seh_pushreg %r11\n\t"
  "subq $32, %rsp\n\t.seh_stackalloc 32\n\t.seh_endprologue\n\t"
  "callq sj_kern_href_str_shape\n\t"
  "movq %rax, %rcx\n\t"
  "addq $32, %rsp\n\t"
  "popq %r11\n\t"
  "popq %rdx\n\t"
  "popq %rax\n\t"
  "testq %rcx, %rcx\n\t"
  "retq\n\t"
  ".seh_endproc\n"
);

#else /* Linux SysV: RID_DISPATCH = r14; C args: rdi, rsi, rdx, rcx */

#define SJ_STUB_DISP0(pub, kern) \
  __asm__(".text\n.p2align 4\n.globl " #pub "\n.hidden " #pub "\n" #pub ":\n\t" \
    ".cfi_startproc\n\t" \
    "pushq %r11\n\t.cfi_def_cfa_offset 16\n\t.cfi_offset %r11, -16\n\t" \
    "pushq %rdi\n\t.cfi_def_cfa_offset 24\n\t.cfi_offset %rdi, -24\n\t" \
    "subq $8, %rsp\n\t.cfi_def_cfa_offset 32\n\t" \
    "movq %r14, %rdi\n\t" \
    "callq " #kern "\n\t" \
    "addq $8, %rsp\n\t.cfi_def_cfa_offset 24\n\t" \
    "popq %rdi\n\t.cfi_def_cfa_offset 16\n\t" \
    "popq %r11\n\t.cfi_def_cfa_offset 8\n\t" \
    "retq\n\t.cfi_endproc\n");

#define SJ_STUB_DISP_ECX(pub, kern) \
  __asm__(".text\n.p2align 4\n.globl " #pub "\n.hidden " #pub "\n" #pub ":\n\t" \
    ".cfi_startproc\n\t" \
    "pushq %r11\n\t.cfi_def_cfa_offset 16\n\t.cfi_offset %r11, -16\n\t" \
    "pushq %rdi\n\t.cfi_def_cfa_offset 24\n\t.cfi_offset %rdi, -24\n\t" \
    "pushq %rsi\n\t.cfi_def_cfa_offset 32\n\t.cfi_offset %rsi, -32\n\t" \
    "movq %r14, %rdi\n\t" \
    "movl %ecx, %esi\n\t" \
    "callq " #kern "\n\t" \
    "popq %rsi\n\t.cfi_def_cfa_offset 24\n\t" \
    "popq %rdi\n\t.cfi_def_cfa_offset 16\n\t" \
    "popq %r11\n\t.cfi_def_cfa_offset 8\n\t" \
    "retq\n\t.cfi_endproc\n");

#define SJ_STUB_DISP_RCX(pub, kern) \
  __asm__(".text\n.p2align 4\n.globl " #pub "\n.hidden " #pub "\n" #pub ":\n\t" \
    ".cfi_startproc\n\t" \
    "pushq %r11\n\t.cfi_def_cfa_offset 16\n\t.cfi_offset %r11, -16\n\t" \
    "pushq %rdi\n\t.cfi_def_cfa_offset 24\n\t.cfi_offset %rdi, -24\n\t" \
    "pushq %rsi\n\t.cfi_def_cfa_offset 32\n\t.cfi_offset %rsi, -32\n\t" \
    "movq %r14, %rdi\n\t" \
    "movq %rcx, %rsi\n\t" \
    "callq " #kern "\n\t" \
    "popq %rsi\n\t.cfi_def_cfa_offset 24\n\t" \
    "popq %rdi\n\t.cfi_def_cfa_offset 16\n\t" \
    "popq %r11\n\t.cfi_def_cfa_offset 8\n\t" \
    "retq\n\t.cfi_endproc\n");

#define SJ_STUB_DISP_RCX_RDX(pub, kern) \
  __asm__(".text\n.p2align 4\n.globl " #pub "\n.hidden " #pub "\n" #pub ":\n\t" \
    ".cfi_startproc\n\t" \
    "pushq %r11\n\t.cfi_def_cfa_offset 16\n\t.cfi_offset %r11, -16\n\t" \
    "pushq %rdi\n\t.cfi_def_cfa_offset 24\n\t.cfi_offset %rdi, -24\n\t" \
    "pushq %rsi\n\t.cfi_def_cfa_offset 32\n\t.cfi_offset %rsi, -32\n\t" \
    "movq %r14, %rdi\n\t" \
    "movq %rcx, %rsi\n\t" \
    "callq " #kern "\n\t" \
    "popq %rsi\n\t.cfi_def_cfa_offset 24\n\t" \
    "popq %rdi\n\t.cfi_def_cfa_offset 16\n\t" \
    "popq %r11\n\t.cfi_def_cfa_offset 8\n\t" \
    "retq\n\t.cfi_endproc\n");

#define SJ_STUB_RCX1(pub, kern) \
  __asm__(".text\n.p2align 4\n.globl " #pub "\n.hidden " #pub "\n" #pub ":\n\t" \
    ".cfi_startproc\n\t" \
    "pushq %r11\n\t.cfi_def_cfa_offset 16\n\t.cfi_offset %r11, -16\n\t" \
    "pushq %rdi\n\t.cfi_def_cfa_offset 24\n\t.cfi_offset %rdi, -24\n\t" \
    "subq $8, %rsp\n\t.cfi_def_cfa_offset 32\n\t" \
    "movq %rcx, %rdi\n\t" \
    "callq " #kern "\n\t" \
    "addq $8, %rsp\n\t.cfi_def_cfa_offset 24\n\t" \
    "popq %rdi\n\t.cfi_def_cfa_offset 16\n\t" \
    "popq %r11\n\t.cfi_def_cfa_offset 8\n\t" \
    "retq\n\t.cfi_endproc\n");

__asm__(
  ".text\n"
  ".p2align 4\n.globl lj_vm_tab_remove_shift_fast\n.hidden lj_vm_tab_remove_shift_fast\n"
  "lj_vm_tab_remove_shift_fast:\n\t"
  ".cfi_startproc\n\t"
  "pushq %r11\n\t.cfi_def_cfa_offset 16\n\t.cfi_offset %r11, -16\n\t"
  "pushq %rdi\n\t.cfi_def_cfa_offset 24\n\t.cfi_offset %rdi, -24\n\t"
  "pushq %rsi\n\t.cfi_def_cfa_offset 32\n\t.cfi_offset %rsi, -32\n\t"
  "movq %rcx, %rdi\n\t"
  "movl %edx, %esi\n\t"
  "movl %r8d, %edx\n\t"
  "callq sj_kern_tab_remove_shift\n\t"
  "popq %rsi\n\t.cfi_def_cfa_offset 24\n\t"
  "popq %rdi\n\t.cfi_def_cfa_offset 16\n\t"
  "popq %r11\n\t.cfi_def_cfa_offset 8\n\t"
  "retq\n\t"
  ".cfi_endproc\n\t"

  ".p2align 4\n.globl lj_vm_href_str_nil_fast\n.hidden lj_vm_href_str_nil_fast\n"
  "lj_vm_href_str_nil_fast:\n\t"
  ".cfi_startproc\n\t"
  "pushq %rax\n\t.cfi_def_cfa_offset 16\n\t.cfi_offset %rax, -16\n\t"
  "pushq %rdi\n\t.cfi_def_cfa_offset 24\n\t.cfi_offset %rdi, -24\n\t"
  "pushq %rsi\n\t.cfi_def_cfa_offset 32\n\t.cfi_offset %rsi, -32\n\t"
  "pushq %rdx\n\t.cfi_def_cfa_offset 40\n\t.cfi_offset %rdx, -40\n\t"
  "pushq %r11\n\t.cfi_def_cfa_offset 48\n\t.cfi_offset %r11, -48\n\t"
  "movq %rcx, %rdi\n\t"
  "movq %rdx, %rsi\n\t"
  "movl $1, %edx\n\t"
  "callq sj_kern_href_str_nil\n\t"
  "testl %eax, %eax\n\t"
  "popq %r11\n\t.cfi_def_cfa_offset 40\n\t"
  "popq %rdx\n\t.cfi_def_cfa_offset 32\n\t"
  "popq %rsi\n\t.cfi_def_cfa_offset 24\n\t"
  "popq %rdi\n\t.cfi_def_cfa_offset 16\n\t"
  "popq %rax\n\t.cfi_def_cfa_offset 8\n\t"
  "retq\n\t"
  ".cfi_endproc\n\t"

  ".p2align 4\n.globl lj_vm_href_str_nil_probe\n.hidden lj_vm_href_str_nil_probe\n"
  "lj_vm_href_str_nil_probe:\n\t"
  ".cfi_startproc\n\t"
  "pushq %rax\n\t.cfi_def_cfa_offset 16\n\t.cfi_offset %rax, -16\n\t"
  "pushq %rdi\n\t.cfi_def_cfa_offset 24\n\t.cfi_offset %rdi, -24\n\t"
  "pushq %rsi\n\t.cfi_def_cfa_offset 32\n\t.cfi_offset %rsi, -32\n\t"
  "pushq %rdx\n\t.cfi_def_cfa_offset 40\n\t.cfi_offset %rdx, -40\n\t"
  "pushq %r11\n\t.cfi_def_cfa_offset 48\n\t.cfi_offset %r11, -48\n\t"
  "movq %rcx, %rdi\n\t"
  "movq %rdx, %rsi\n\t"
  "xorl %edx, %edx\n\t"
  "callq sj_kern_href_str_nil\n\t"
  "testl %eax, %eax\n\t"
  "popq %r11\n\t.cfi_def_cfa_offset 40\n\t"
  "popq %rdx\n\t.cfi_def_cfa_offset 32\n\t"
  "popq %rsi\n\t.cfi_def_cfa_offset 24\n\t"
  "popq %rdi\n\t.cfi_def_cfa_offset 16\n\t"
  "popq %rax\n\t.cfi_def_cfa_offset 8\n\t"
  "retq\n\t"
  ".cfi_endproc\n\t"

  ".p2align 4\n.globl lj_vm_href_str_shape_fast\n.hidden lj_vm_href_str_shape_fast\n"
  "lj_vm_href_str_shape_fast:\n\t"
  ".cfi_startproc\n\t"
  "pushq %rax\n\t.cfi_def_cfa_offset 16\n\t.cfi_offset %rax, -16\n\t"
  "pushq %rdi\n\t.cfi_def_cfa_offset 24\n\t.cfi_offset %rdi, -24\n\t"
  "pushq %rsi\n\t.cfi_def_cfa_offset 32\n\t.cfi_offset %rsi, -32\n\t"
  "pushq %rdx\n\t.cfi_def_cfa_offset 40\n\t.cfi_offset %rdx, -40\n\t"
  "pushq %r11\n\t.cfi_def_cfa_offset 48\n\t.cfi_offset %r11, -48\n\t"
  "movq %rcx, %rdi\n\t"
  "movq %rdx, %rsi\n\t"
  "callq sj_kern_href_str_shape\n\t"
  "movq %rax, %rcx\n\t"
  "popq %r11\n\t.cfi_def_cfa_offset 40\n\t"
  "popq %rdx\n\t.cfi_def_cfa_offset 32\n\t"
  "popq %rsi\n\t.cfi_def_cfa_offset 24\n\t"
  "popq %rdi\n\t.cfi_def_cfa_offset 16\n\t"
  "popq %rax\n\t.cfi_def_cfa_offset 8\n\t"
  "testq %rcx, %rcx\n\t"
  "retq\n\t"
  ".cfi_endproc\n"
);

#endif

SJ_STUB_DISP_ECX(lj_vm_tnew_slow,          sj_kern_tnew_slow)
SJ_STUB_DISP0(lj_vm_tnew_empty_fast,       sj_kern_tnew_empty)
SJ_STUB_DISP_ECX(lj_vm_tnew_arr_fast,      sj_kern_tnew_arr)
SJ_STUB_DISP_ECX(lj_vm_tnew_hcolo_fast,    sj_kern_tnew_hcolo)
SJ_STUB_DISP_ECX(lj_vm_tnew_hash_fast,     sj_kern_tnew_hash)
SJ_STUB_DISP_ECX(lj_vm_tnew_mixed_fast,    sj_kern_tnew_mixed)

SJ_STUB_DISP_RCX_RDX(lj_vm_tdup_arr_fast,  sj_kern_tdup_arr)
SJ_STUB_DISP_RCX_RDX(lj_vm_tdup_hcolo_fast,sj_kern_tdup_hcolo)
SJ_STUB_DISP_RCX_RDX(lj_vm_tdup_hash_fast, sj_kern_tdup_hash)
SJ_STUB_DISP_ECX(lj_vm_tdup_skel_idx_fast, sj_kern_tdup_skel_idx)
SJ_STUB_DISP_RCX(lj_vm_tdup_skel_fast,     sj_kern_tdup_skel)

SJ_STUB_DISP_RCX_RDX(lj_vm_newref_str_fast,sj_kern_newref_str)
SJ_STUB_DISP_RCX_RDX(lj_vm_newref_gc_fast, sj_kern_newref_gc)
SJ_STUB_DISP_RCX_RDX(lj_vm_tnew_fb_fast,   sj_kern_tnew_fb)
SJ_STUB_DISP_RCX_RDX(lj_vm_fnew_imm_fast,  sj_kern_fnew_imm)

SJ_STUB_RCX1(lj_vm_tab_len_fast,           sj_kern_tab_len)
SJ_STUB_RCX1(lj_vm_tab_isempty_fast,       sj_kern_tab_isempty)

#undef SJ_STUB_DISP0
#undef SJ_STUB_DISP_ECX
#undef SJ_STUB_DISP_RCX
#undef SJ_STUB_DISP_RCX_RDX
#undef SJ_STUB_RCX1

#endif /* SJ_USE_SLAB */
#endif /* STARVEJIT && LJ_GC64 && LJ_TARGET_X64 && LJ_HASJIT */
