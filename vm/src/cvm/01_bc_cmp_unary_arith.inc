/*
** StarveJIT CVM Slice 01 — Comparisons, Unary Ops, Arithmetic, Bitwise,
** Constants (incl. 262,144-const BC_KEXT0..31) & Upvalues/Closures.
**
** Every hot handler is a zero-frame SJ_CVM_CC (preserve_none) leaf ending in
** SJ_DISPATCH_NEXT (musttail); all C-calling metamethod/GC/barrier branches
** are outlined into SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC continuations.
*/

/* -- IEEE-754 exact floor & Lua 5.1 floor-modulo ------------------------- */

static LJ_AINLINE double sj_cvm_ieee_floor(double x)
{
  union { double d; uint64_t u; } ux, ua, ut;
  ux.d = x;
  ua.u = ux.u & U64x(7fffffff, ffffffff);
  if (ua.d < 4503599627370496.0) {
    ut.d = (ua.d + 4503599627370496.0) - 4503599627370496.0;
    ut.u |= (ux.u & U64x(80000000, 00000000));
    if (x < ut.d)
      ut.d -= 1.0;
    return ut.d;
  }
  return x;
}

static LJ_AINLINE double sj_cvm_ieee_mod(double a, double b)
{
  double q = sj_cvm_ieee_floor(a / b);
  return a - q * b;
}

static LJ_AINLINE int32_t sj_cvm_tobit_f64(double n)
{
  union { double d; uint64_t u; } u;
  u.d = n + 6755399441055744.0;  /* 2^52 + 2^51 */
  return (int32_t)u.u;
}

/* -- Outlined cold metamethod & GC barrier continuations ----------------- */

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_comp_slow(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  TValue *res;
  sj_cvm_save_state(L, base, pc);
  res = lj_meta_comp(L, &base[SJ_RA(ins)], &base[SJ_RD(ins)], (int)SJ_OP(ins));
  base = L->base;
  if ((uintptr_t)res > 1u) {
    SJ_MUSTTAIL return sj_cvm_vmeta_binop(
      L, kbase, dispatch, pc, base, (uint32_t)(res - base));
  }
  /* 0 -> false (skip JMP at *pc), 1 -> true (take JMP at *pc). */
  pc++;
  if ((uintptr_t)res != 0)
    pc += SJ_SD(pc[-1]);
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_equal_slow(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  /* Note: pc already advanced past the following BC_JMP when called from
  ** BC_ISEQ or BC_ISNE; step back to pc - 1 matching vm_x64.dasc vmeta_equal. */
  const BCIns *cmp_next_pc = pc - 1;
  cTValue *o1 = &base[SJ_RA(ins)];
  cTValue *o2 = &base[SJ_RD(ins)];
  TValue *res;
  sj_cvm_save_state(L, base, cmp_next_pc);
#if LJ_HASFFI
  if (tviscdata(o1) || (SJ_OP(ins) <= BC_ISNEV && tviscdata(o2))) {
    res = lj_meta_equal_cd(L, ins);
  } else
#endif
  {
    int ne = (int)(SJ_OP(ins) & 1u);
    res = lj_meta_equal(L, gcV(o1), gcV(o2), ne);
  }
  base = L->base;
  if ((uintptr_t)res > 1u) {
    SJ_MUSTTAIL return sj_cvm_vmeta_binop(
      L, kbase, dispatch, cmp_next_pc, base, (uint32_t)(res - base));
  }
  if ((uintptr_t)res != 0)
    pc += SJ_SD(pc[-1]);
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

#if LJ_HASFFI
static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_equal_cd_slow(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  const BCIns *cmp_next_pc = pc - 1;
  TValue *res;
  sj_cvm_save_state(L, base, cmp_next_pc);
  res = lj_meta_equal_cd(L, ins);
  base = L->base;
  if ((uintptr_t)res > 1u) {
    SJ_MUSTTAIL return sj_cvm_vmeta_binop(
      L, kbase, dispatch, cmp_next_pc, base, (uint32_t)(res - base));
  }
  if ((uintptr_t)res != 0)
    pc += SJ_SD(pc[-1]);
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}
#endif

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_istype_slow(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  sj_cvm_save_state(L, base, pc);
  lj_meta_istype(L, SJ_RA(ins), SJ_RD(ins));
  base = L->base;
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_arith_slow(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  BCOp op = SJ_OP(ins);
  TValue *ra = &base[SJ_RA(ins)];
  TValue *rb, *rc, *mm;
  if (op == BC_UNM) {
    rb = rc = &base[SJ_RD(ins)];
  } else {
    int vk = ((int)op - (int)BC_ADDVN) / ((int)BC_ADDNV - (int)BC_ADDVN);
    if (vk == 0) {
      rb = &base[SJ_RB(ins)];
      rc = (TValue *)&kbase[SJ_RC(ins)];
    } else if (vk == 1) {
      rb = (TValue *)&kbase[SJ_RC(ins)];
      rc = &base[SJ_RB(ins)];
    } else {
      rb = &base[SJ_RB(ins)];
      rc = &base[SJ_RC(ins)];
    }
  }
  sj_cvm_save_state(L, base, pc);
  mm = lj_meta_arith(L, ra, rb, rc, (BCReg)op);
  base = L->base;
  if (mm != NULL) {
    SJ_MUSTTAIL return sj_cvm_vmeta_binop(
      L, kbase, dispatch, pc, base, (uint32_t)(mm - base));
  }
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_pow_slow(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  double b = numV(&base[SJ_RB(ins)]);
  double c = numV(&base[SJ_RC(ins)]);
  setnumV(&base[SJ_RA(ins)], pow(b, c));
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_len_tab_or_meta(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  TValue *o = &base[SJ_RD(ins)];
  if (tvistab(o)) {
    GCtab *t = tabV(o);
#if LJ_52
    GCtab *mt = tabref(t->metatable);
    if (mt != NULL && !(mt->nomm & (1u << MM_len)))
      goto call_meta;
#endif
    setnumV(&base[SJ_RA(ins)], (lua_Number)(int32_t)lj_tab_len(t));
    SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
  }
#if LJ_52
call_meta:
#endif
  {
    TValue *mm;
    sj_cvm_save_state(L, base, pc);
    mm = lj_meta_len(L, o);
    base = L->base;
#if LJ_52
    if (mm == NULL) {
      setnumV(&base[SJ_RA(ins)], (lua_Number)(int32_t)lj_tab_len(tabV(&base[SJ_RD(ins)])));
      SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
    }
#endif
    SJ_MUSTTAIL return sj_cvm_vmeta_binop(
      L, kbase, dispatch, pc, base, (uint32_t)(mm - base));
  }
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_cat_slow(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  uint32_t rb = SJ_RB(ins);
  uint32_t rc = SJ_RC(ins);
  TValue *mm;
  sj_cvm_save_state(L, base, pc);
  mm = lj_meta_cat(L, &base[rc], (int)(rc - rb));
  base = L->base;
  if (mm != NULL) {
    SJ_MUSTTAIL return sj_cvm_vmeta_binop(
      L, kbase, dispatch, pc, base, (uint32_t)(mm - base));
  }
  copyTV(L, &base[SJ_RA(ins)], &base[rb]);
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_bitop_slow(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  BCOp op = SJ_OP(ins);
  TValue *ra = &base[SJ_RA(ins)];
  TValue *rb = (op == BC_BNOT) ? &base[SJ_RD(ins)] : &base[SJ_RB(ins)];
  TValue *rc = (op == BC_BNOT) ? rb : &base[SJ_RC(ins)];
  sj_cvm_save_state(L, base, pc);
  lj_meta_bitop(L, ra, rb, rc, (BCReg)op);
  base = L->base;
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_barrieruv_slow(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  GCfuncL *fn = &frame_func(base - 1)->l;
  GCupval *uv = gco2uv(gcref(fn->uvptr[SJ_RA(ins)]));
  lj_gc_barrieruv(sj_disp2g(dispatch), uvval(uv));
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_uclo_slow(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  L->base = base;
  lj_func_closeuv(L, &base[SJ_RA(ins)]);
  base = L->base;
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_fnew_slow(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  GCfuncL *parent = &frame_func(base - 1)->l;
  GCproto *pt = (GCproto *)gcrefp((&kbase[~(intptr_t)SJ_RD(ins)])->gcr, void);
  GCfunc *fn;
  sj_cvm_save_state(L, base, pc);
  fn = lj_func_newL_gc(L, pt, parent);
  base = L->base;
  setfuncV(L, &base[SJ_RA(ins)], fn);
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

/* -- Hot Bytecode Handlers: Comparisons ---------------------------------- */

#define SJ_DEF_BC_COMP(NAME, COND_EXPR) \
static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_##NAME( \
  lua_State *L, const TValue *kbase, ASMFunction *dispatch, \
  const BCIns *pc, TValue *base, uint32_t ins) \
{ \
  cTValue *va = &base[SJ_RA(ins)]; \
  cTValue *vd = &base[SJ_RD(ins)]; \
  if (LJ_LIKELY(tvisnum(va) && tvisnum(vd))) { \
    double a = numV(va), d = numV(vd); \
    uint32_t jmp_ins = *pc++; \
    if (COND_EXPR) { \
      const BCIns *tpc = pc + SJ_SD(jmp_ins); \
      SJ_PC_NOSELECT(tpc); \
      SJ_DISPATCH_NEXT(L, kbase, dispatch, tpc, base); \
    } \
    SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base); \
  } \
  SJ_MUSTTAIL return sj_cvm_comp_slow(L, kbase, dispatch, pc, base, ins); \
}

/* Note: NaN semantics matching Lua 5.1 & vm_x64.dasc:
** ISLT: a < d (false on NaN)
** ISGE: !(a < d) — wait: in Lua 5.1, `not (a < b)` is emitted as ISGE!
** Check vm_x64.dasc line 6506: "To preserve NaN semantics GE/GT branch on
** unordered, but LT/LE don't."
** Specifically: ISLT branches when (a < d); ISGE branches when !(a < d);
** ISLE branches when (a <= d); ISGT branches when !(a <= d)! */
SJ_DEF_BC_COMP(ISLT, (a < d))
SJ_DEF_BC_COMP(ISGE, !(a < d))
SJ_DEF_BC_COMP(ISLE, (a <= d))
SJ_DEF_BC_COMP(ISGT, !(a <= d))
#undef SJ_DEF_BC_COMP

#define SJ_DEF_BC_EQV(NAME, IS_EQ) \
static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_##NAME( \
  lua_State *L, const TValue *kbase, ASMFunction *dispatch, \
  const BCIns *pc, TValue *base, uint32_t ins) \
{ \
  cTValue *va = &base[SJ_RA(ins)]; \
  cTValue *vd = &base[SJ_RD(ins)]; \
  uint32_t jmp_ins = *pc++; \
  int eq; \
  if (tvisnum(va) && tvisnum(vd)) { \
    eq = (numV(va) == numV(vd)); \
  } else { \
    uint32_t ta = itype(va), td = itype(vd); \
    if (LJ_HASFFI && LJ_UNLIKELY(ta == LJ_TCDATA || td == LJ_TCDATA)) { \
      SJ_MUSTTAIL return sj_cvm_equal_slow(L, kbase, dispatch, pc, base, ins); \
    } \
    if (va->u64 == vd->u64) { \
      eq = 1; \
    } else if (ta != td || ta > LJ_TISTABUD) { \
      eq = 0; \
    } else { \
      GCtab *mt = tabref(tabV(va)->metatable); \
      if (mt != NULL && !(mt->nomm & (1u << MM_eq))) { \
	SJ_MUSTTAIL return sj_cvm_equal_slow(L, kbase, dispatch, pc, base, ins); \
      } \
      eq = 0; \
    } \
  } \
  if (eq == (IS_EQ)) { \
    const BCIns *tpc = pc + SJ_SD(jmp_ins); \
    SJ_PC_NOSELECT(tpc); \
    SJ_DISPATCH_NEXT(L, kbase, dispatch, tpc, base); \
  } \
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base); \
}

SJ_DEF_BC_EQV(ISEQV, 1)
SJ_DEF_BC_EQV(ISNEV, 0)
#undef SJ_DEF_BC_EQV

#define SJ_DEF_BC_EQS(NAME, IS_EQ) \
static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_##NAME( \
  lua_State *L, const TValue *kbase, ASMFunction *dispatch, \
  const BCIns *pc, TValue *base, uint32_t ins) \
{ \
  cTValue *va = &base[SJ_RA(ins)]; \
  uint32_t jmp_ins = *pc++; \
  uint64_t kstr_tv; \
  int eq; \
  if (LJ_HASFFI && LJ_UNLIKELY(tviscdata(va))) { \
    SJ_MUSTTAIL return sj_cvm_equal_cd_slow(L, kbase, dispatch, pc, base, ins); \
  } \
  kstr_tv = kbase[~(intptr_t)SJ_RD(ins)].u64 | ((uint64_t)LJ_TSTR << 47); \
  eq = (va->u64 == kstr_tv); \
  if (eq == (IS_EQ)) { \
    const BCIns *tpc = pc + SJ_SD(jmp_ins); \
    SJ_PC_NOSELECT(tpc); \
    SJ_DISPATCH_NEXT(L, kbase, dispatch, tpc, base); \
  } \
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base); \
}

SJ_DEF_BC_EQS(ISEQS, 1)
SJ_DEF_BC_EQS(ISNES, 0)
#undef SJ_DEF_BC_EQS

#define SJ_DEF_BC_EQN(NAME, IS_EQ) \
static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_##NAME( \
  lua_State *L, const TValue *kbase, ASMFunction *dispatch, \
  const BCIns *pc, TValue *base, uint32_t ins) \
{ \
  cTValue *va = &base[SJ_RA(ins)]; \
  uint32_t jmp_ins = *pc++; \
  int eq; \
  if (LJ_LIKELY(tvisnum(va))) { \
    eq = (numV(va) == numV(&kbase[SJ_RD(ins)])); \
  } else { \
    if (LJ_HASFFI && LJ_UNLIKELY(tviscdata(va))) { \
      SJ_MUSTTAIL return sj_cvm_equal_cd_slow(L, kbase, dispatch, pc, base, ins); \
    } \
    eq = 0; \
  } \
  if (eq == (IS_EQ)) { \
    const BCIns *tpc = pc + SJ_SD(jmp_ins); \
    SJ_PC_NOSELECT(tpc); \
    SJ_DISPATCH_NEXT(L, kbase, dispatch, tpc, base); \
  } \
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base); \
}

SJ_DEF_BC_EQN(ISEQN, 1)
SJ_DEF_BC_EQN(ISNEN, 0)
#undef SJ_DEF_BC_EQN

#define SJ_DEF_BC_EQP(NAME, IS_EQ) \
static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_##NAME( \
  lua_State *L, const TValue *kbase, ASMFunction *dispatch, \
  const BCIns *pc, TValue *base, uint32_t ins) \
{ \
  cTValue *va = &base[SJ_RA(ins)]; \
  uint32_t jmp_ins = *pc++; \
  uint32_t tp = ~SJ_RD(ins); \
  uint32_t ta = itype(va); \
  if (LJ_HASFFI && LJ_UNLIKELY(ta == LJ_TCDATA)) { \
    SJ_MUSTTAIL return sj_cvm_equal_cd_slow(L, kbase, dispatch, pc, base, ins); \
  } \
  if ((ta == tp) == (IS_EQ)) { \
    const BCIns *tpc = pc + SJ_SD(jmp_ins); \
    SJ_PC_NOSELECT(tpc); \
    SJ_DISPATCH_NEXT(L, kbase, dispatch, tpc, base); \
  } \
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base); \
}

SJ_DEF_BC_EQP(ISEQP, 1)
SJ_DEF_BC_EQP(ISNEP, 0)
#undef SJ_DEF_BC_EQP

/* -- Unary test & copy ops ----------------------------------------------- */

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_ISTC(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  TValue v = base[SJ_RD(ins)];
  uint32_t jmp_ins = *pc++;
  if (tvistruecond(&v)) {
    base[SJ_RA(ins)] = v;
    pc += SJ_SD(jmp_ins);
    SJ_PC_NOSELECT(pc);
  }
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_ISFC(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  TValue v = base[SJ_RD(ins)];
  uint32_t jmp_ins = *pc++;
  if (!tvistruecond(&v)) {
    base[SJ_RA(ins)] = v;
    pc += SJ_SD(jmp_ins);
    SJ_PC_NOSELECT(pc);
  }
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_IST(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  uint32_t jmp_ins = *pc++;
  SJ_PC_JUMP_IF(tvistruecond(&base[SJ_RD(ins)]), pc, jmp_ins);
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_ISF(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  uint32_t jmp_ins = *pc++;
  SJ_PC_JUMP_IF(!tvistruecond(&base[SJ_RD(ins)]), pc, jmp_ins);
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_ISTYPE(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  int32_t it = (int32_t)((int64_t)base[SJ_RA(ins)].u64 >> 47);
  if (LJ_LIKELY(it + (int32_t)SJ_RD(ins) == 0)) {
    SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
  }
  SJ_MUSTTAIL return sj_cvm_istype_slow(L, kbase, dispatch, pc, base, ins);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_ISNUM(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  if (LJ_LIKELY(tvisnum(&base[SJ_RA(ins)]))) {
    SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
  }
  SJ_MUSTTAIL return sj_cvm_istype_slow(L, kbase, dispatch, pc, base, ins);
}

/* -- Unary ops ----------------------------------------------------------- */

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_MOV(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  uint64_t v = base[SJ_RD(ins)].u64;
  uint32_t ra = SJ_RA(ins);
  SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn);
  base[ra].u64 = v;
  SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_NOT(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  int b = !tvistruecond(&base[SJ_RD(ins)]);
  uint32_t ra = SJ_RA(ins);
  SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn);
  setboolV(&base[ra], b);
  SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_UNM(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  cTValue *vd = &base[SJ_RD(ins)];
  if (LJ_LIKELY(tvisnum(vd))) {
    uint64_t neg = vd->u64 ^ U64x(80000000, 00000000);
    uint32_t ra = SJ_RA(ins);
    SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn);
    base[ra].u64 = neg;
    SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn);
  }
  SJ_MUSTTAIL return sj_cvm_arith_slow(L, kbase, dispatch, pc, base, ins);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_LEN(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  cTValue *vd = &base[SJ_RD(ins)];
  if (tvisstr(vd)) {
    uint32_t len = strV(vd)->len;
    uint32_t ra = SJ_RA(ins);
    SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn);
    setnumV(&base[ra], (lua_Number)len);
    SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn);
  }
  SJ_MUSTTAIL return sj_cvm_len_tab_or_meta(L, kbase, dispatch, pc, base, ins);
}

/* -- Binary arithmetic ops ----------------------------------------------- */

#define SJ_DEF_BC_ARITH_VN(NAME, EXPR) \
static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_##NAME( \
  lua_State *L, const TValue *kbase, ASMFunction *dispatch, \
  const BCIns *pc, TValue *base, uint32_t ins) \
{ \
  cTValue *vb = &base[SJ_RB(ins)]; \
  if (LJ_LIKELY(tvisnum(vb))) { \
    double a = numV(vb), b = numV(&kbase[SJ_RC(ins)]); \
    uint32_t ra = SJ_RA(ins); \
    SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn); \
    setnumV(&base[ra], (EXPR)); \
    SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn); \
  } \
  SJ_MUSTTAIL return sj_cvm_arith_slow(L, kbase, dispatch, pc, base, ins); \
}

#define SJ_DEF_BC_ARITH_NV(NAME, EXPR) \
static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_##NAME( \
  lua_State *L, const TValue *kbase, ASMFunction *dispatch, \
  const BCIns *pc, TValue *base, uint32_t ins) \
{ \
  cTValue *vb = &base[SJ_RB(ins)]; \
  if (LJ_LIKELY(tvisnum(vb))) { \
    double a = numV(&kbase[SJ_RC(ins)]), b = numV(vb); \
    uint32_t ra = SJ_RA(ins); \
    SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn); \
    setnumV(&base[ra], (EXPR)); \
    SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn); \
  } \
  SJ_MUSTTAIL return sj_cvm_arith_slow(L, kbase, dispatch, pc, base, ins); \
}

#define SJ_DEF_BC_ARITH_VV(NAME, EXPR) \
static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_##NAME( \
  lua_State *L, const TValue *kbase, ASMFunction *dispatch, \
  const BCIns *pc, TValue *base, uint32_t ins) \
{ \
  cTValue *vb = &base[SJ_RB(ins)]; \
  cTValue *vc = &base[SJ_RC(ins)]; \
  if (LJ_LIKELY(tvisnum(vb) && tvisnum(vc))) { \
    double a = numV(vb), b = numV(vc); \
    uint32_t ra = SJ_RA(ins); \
    SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn); \
    setnumV(&base[ra], (EXPR)); \
    SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn); \
  } \
  SJ_MUSTTAIL return sj_cvm_arith_slow(L, kbase, dispatch, pc, base, ins); \
}

SJ_DEF_BC_ARITH_VN(ADDVN, a + b)
SJ_DEF_BC_ARITH_VN(SUBVN, a - b)
SJ_DEF_BC_ARITH_VN(MULVN, a * b)
SJ_DEF_BC_ARITH_VN(DIVVN, a / b)
SJ_DEF_BC_ARITH_VN(MODVN, sj_cvm_ieee_mod(a, b))

SJ_DEF_BC_ARITH_NV(ADDNV, a + b)
SJ_DEF_BC_ARITH_NV(SUBNV, a - b)
SJ_DEF_BC_ARITH_NV(MULNV, a * b)
SJ_DEF_BC_ARITH_NV(DIVNV, a / b)
SJ_DEF_BC_ARITH_NV(MODNV, sj_cvm_ieee_mod(a, b))

SJ_DEF_BC_ARITH_VV(ADDVV, a + b)
SJ_DEF_BC_ARITH_VV(SUBVV, a - b)
SJ_DEF_BC_ARITH_VV(MULVV, a * b)
SJ_DEF_BC_ARITH_VV(DIVVV, a / b)
SJ_DEF_BC_ARITH_VV(MODVV, sj_cvm_ieee_mod(a, b))

#undef SJ_DEF_BC_ARITH_VN
#undef SJ_DEF_BC_ARITH_NV
#undef SJ_DEF_BC_ARITH_VV

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_POW(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  if (LJ_LIKELY(tvisnum(&base[SJ_RB(ins)]) && tvisnum(&base[SJ_RC(ins)]))) {
    SJ_MUSTTAIL return sj_cvm_pow_slow(L, kbase, dispatch, pc, base, ins);
  }
  SJ_MUSTTAIL return sj_cvm_arith_slow(L, kbase, dispatch, pc, base, ins);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_CAT(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  SJ_MUSTTAIL return sj_cvm_cat_slow(L, kbase, dispatch, pc, base, ins);
}

/* -- Bitwise ops --------------------------------------------------------- */

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_BNOT(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  cTValue *vd = &base[SJ_RD(ins)];
  if (LJ_LIKELY(tvisnum(vd))) {
    int32_t x = ~sj_cvm_tobit_f64(numV(vd));
    uint32_t ra = SJ_RA(ins);
    SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn);
    setnumV(&base[ra], (lua_Number)x);
    SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn);
  }
  SJ_MUSTTAIL return sj_cvm_bitop_slow(L, kbase, dispatch, pc, base, ins);
}

#define SJ_DEF_BC_BITOP(NAME, EXPR) \
static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_##NAME( \
  lua_State *L, const TValue *kbase, ASMFunction *dispatch, \
  const BCIns *pc, TValue *base, uint32_t ins) \
{ \
  cTValue *vb = &base[SJ_RB(ins)]; \
  cTValue *vc = &base[SJ_RC(ins)]; \
  if (LJ_LIKELY(tvisnum(vb) && tvisnum(vc))) { \
    int32_t b = sj_cvm_tobit_f64(numV(vb)); \
    int32_t c = sj_cvm_tobit_f64(numV(vc)); \
    int32_t r = (int32_t)(EXPR); \
    uint32_t ra = SJ_RA(ins); \
    SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn); \
    setnumV(&base[ra], (lua_Number)r); \
    SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn); \
  } \
  SJ_MUSTTAIL return sj_cvm_bitop_slow(L, kbase, dispatch, pc, base, ins); \
}

SJ_DEF_BC_BITOP(BAND, b & c)
SJ_DEF_BC_BITOP(BOR,  b | c)
SJ_DEF_BC_BITOP(BXOR, b ^ c)
SJ_DEF_BC_BITOP(BSHL, (uint32_t)b << (c & 31))
SJ_DEF_BC_BITOP(BSHR, (uint32_t)b >> (c & 31))
SJ_DEF_BC_BITOP(BSAR, b >> (c & 31))
#undef SJ_DEF_BC_BITOP

/* -- Constant ops (incl. 262,144-const BC_KEXT0..31) --------------------- */

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_KSTR(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  uint64_t v = kbase[~(intptr_t)SJ_RD(ins)].u64 | ((uint64_t)LJ_TSTR << 47);
  uint32_t ra = SJ_RA(ins);
  SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn);
  base[ra].u64 = v;
  SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_KCDATA(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
#if LJ_HASFFI
  uint64_t v = kbase[~(intptr_t)SJ_RD(ins)].u64 | ((uint64_t)LJ_TCDATA << 47);
  uint32_t ra = SJ_RA(ins);
  SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn);
  base[ra].u64 = v;
  SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn);
#else
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
#endif
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_KSHORT(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  int16_t k = (int16_t)SJ_RD(ins);
  uint32_t ra = SJ_RA(ins);
  SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn);
  setnumV(&base[ra], (lua_Number)k);
  SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_KNUM(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  uint64_t v = kbase[SJ_RD(ins)].u64;
  uint32_t ra = SJ_RA(ins);
  SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn);
  base[ra].u64 = v;
  SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_KPRI(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  uint64_t v = ~((uint64_t)SJ_RD(ins) << 47);
  uint32_t ra = SJ_RA(ins);
  SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn);
  base[ra].u64 = v;
  SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_KNIL(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  TValue *p = &base[SJ_RA(ins)];
  TValue *pend = &base[SJ_RD(ins)];
  do {
    setnilV(p++);
  } while (p <= pend);
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_KEXT(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  GCproto *pt = funcproto(frame_func(base - 1));
  const TValue *kext = pt->kext;
  uint32_t idx = ((uint32_t)(SJ_OP(ins) - BC_KEXT0) << 16) | SJ_RD(ins);
  base[SJ_RA(ins)].u64 = kext[idx].u64;
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

/* -- Upvalues & closures ------------------------------------------------- */

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_UGET(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  GCfuncL *fn = &frame_func(base - 1)->l;
  GCupval *uv = gco2uv(gcref(fn->uvptr[SJ_RD(ins)]));
  uint64_t v = uvval(uv)->u64;
  uint32_t ra = SJ_RA(ins);
  SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn);
  base[ra].u64 = v;
  SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_USETV(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  GCfuncL *fn = &frame_func(base - 1)->l;
  GCupval *uv = gco2uv(gcref(fn->uvptr[SJ_RA(ins)]));
  TValue v = base[SJ_RD(ins)];
  uvval(uv)->u64 = v.u64;
  if (LJ_UNLIKELY(uv->closed && isblack(obj2gco(uv)) && tvisgcv(&v) && iswhite(gcV(&v)))) {
    SJ_MUSTTAIL return sj_cvm_barrieruv_slow(L, kbase, dispatch, pc, base, ins);
  }
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_USETS(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  GCfuncL *fn = &frame_func(base - 1)->l;
  GCupval *uv = gco2uv(gcref(fn->uvptr[SJ_RA(ins)]));
  uint64_t raw = kbase[~(intptr_t)SJ_RD(ins)].u64;
  GCstr *s = (GCstr *)(uintptr_t)raw;
  uvval(uv)->u64 = raw | ((uint64_t)LJ_TSTR << 47);
  if (LJ_UNLIKELY(isblack(obj2gco(uv)) && uv->closed && iswhite(obj2gco(s)))) {
    SJ_MUSTTAIL return sj_cvm_barrieruv_slow(L, kbase, dispatch, pc, base, ins);
  }
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_USETN(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  GCfuncL *fn = &frame_func(base - 1)->l;
  GCupval *uv = gco2uv(gcref(fn->uvptr[SJ_RA(ins)]));
  uvval(uv)->u64 = kbase[SJ_RD(ins)].u64;
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_USETP(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  GCfuncL *fn = &frame_func(base - 1)->l;
  GCupval *uv = gco2uv(gcref(fn->uvptr[SJ_RA(ins)]));
  uvval(uv)->u64 = ~((uint64_t)SJ_RD(ins) << 47);
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_UCLO(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  pc += SJ_SD(ins);
  if (LJ_UNLIKELY(gcref(L->openupval) != NULL)) {
    SJ_MUSTTAIL return sj_cvm_uclo_slow(L, kbase, dispatch, pc, base, ins);
  }
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_FNEW(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  SJ_MUSTTAIL return sj_cvm_fnew_slow(L, kbase, dispatch, pc, base, ins);
}
