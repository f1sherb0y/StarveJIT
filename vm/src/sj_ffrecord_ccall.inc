#ifdef STARVEJIT
/* -- Direct in-trace recording of proven leaf lua_CFunction calls -------- */

/* Bitfield layout of the 32-bit `meta` word passed to `sj_jit_ccall`:
**   bits  0..3 : nargs      (0..SJ_CCALL_MAXARGS)
**   bits  4..7 : nwant      (0..SJ_CCALL_MAXRES)
**   bits  8..15: cbase      (caller base register 0..255)
**   bit  16    : is_multres (1 = variable result count)
**   bit  17    : has_alt    (1 = single-result alternate IRT in type_sig[31:28])
**   bits 18..29: safe_ofs   (safe stack offset 0..4095 in TValue slots)
** Note: `cvm/05_jit_ffi_bridges.inc` (`lj_vm_jit_ccall_c`) decodes this same layout.
*/
#define SJ_CCALL_META_NARGS_SHIFT	0u
#define SJ_CCALL_META_NARGS_MASK	0xfu
#define SJ_CCALL_META_NWANT_SHIFT	4u
#define SJ_CCALL_META_NWANT_MASK	0xfu
#define SJ_CCALL_META_CBASE_SHIFT	8u
#define SJ_CCALL_META_CBASE_MASK	0xffu
#define SJ_CCALL_META_FLAGS_SHIFT	16u
#define SJ_CCALL_META_MULTRES_SHIFT	16u
#define SJ_CCALL_META_ALT_SHIFT		17u
#define SJ_CCALL_META_SAFEOFS_SHIFT	18u
#define SJ_CCALL_META_SAFEOFS_MASK	0xfffu
#define SJ_CCALL_META_SAFEOFS_LIMIT	(SJ_CCALL_META_SAFEOFS_MASK + 1u)
#define SJ_CCALL_TYPESIG_ALT_SHIFT	28u
#define SJ_CCALL_TYPESIG_IRT_MASK	0xfu

#define SJ_CCALL_META_NARGS(m) \
  (((m) >> SJ_CCALL_META_NARGS_SHIFT) & SJ_CCALL_META_NARGS_MASK)
#define SJ_CCALL_META_NWANT(m) \
  (((m) >> SJ_CCALL_META_NWANT_SHIFT) & SJ_CCALL_META_NWANT_MASK)
#define SJ_CCALL_META_CBASE(m) \
  (((m) >> SJ_CCALL_META_CBASE_SHIFT) & SJ_CCALL_META_CBASE_MASK)
#define SJ_CCALL_META_ISMULTRES(m) \
  (((m) >> SJ_CCALL_META_MULTRES_SHIFT) & 1u)
#define SJ_CCALL_META_HASALT(m) \
  (((m) >> SJ_CCALL_META_ALT_SHIFT) & 1u)
#define SJ_CCALL_META_SAFEOFS(m) \
  (((m) >> SJ_CCALL_META_SAFEOFS_SHIFT) & SJ_CCALL_META_SAFEOFS_MASK)
#define SJ_CCALL_META_PACK(nargs, nwant, cbase, is_multres, has_alt, safe_ofs) \
  ((((uint32_t)(nargs) & SJ_CCALL_META_NARGS_MASK) << SJ_CCALL_META_NARGS_SHIFT) | \
   (((uint32_t)(nwant) & SJ_CCALL_META_NWANT_MASK) << SJ_CCALL_META_NWANT_SHIFT) | \
   (((uint32_t)(cbase) & SJ_CCALL_META_CBASE_MASK) << SJ_CCALL_META_CBASE_SHIFT) | \
   (((uint32_t)(is_multres) & 1u) << SJ_CCALL_META_MULTRES_SHIFT) | \
   (((uint32_t)(has_alt) & 1u) << SJ_CCALL_META_ALT_SHIFT) | \
   (((uint32_t)(safe_ofs) & SJ_CCALL_META_SAFEOFS_MASK) << SJ_CCALL_META_SAFEOFS_SHIFT))

LJ_STATIC_ASSERT((SJ_CCALL_HTSIZE & (SJ_CCALL_HTSIZE - 1)) == 0);
LJ_STATIC_ASSERT(SJ_CCALL_MAXARGS <= SJ_CCALL_META_NARGS_MASK);
LJ_STATIC_ASSERT(SJ_CCALL_MAXRES <= SJ_CCALL_META_NWANT_MASK);
LJ_STATIC_ASSERT((SJ_CCALL_F_MULTRES << SJ_CCALL_META_FLAGS_SHIFT) ==
                 (1u << SJ_CCALL_META_MULTRES_SHIFT));
LJ_STATIC_ASSERT((SJ_CCALL_F_ALT << SJ_CCALL_META_FLAGS_SHIFT) ==
                 (1u << SJ_CCALL_META_ALT_SHIFT));
LJ_STATIC_ASSERT((SJ_CCALL_META_SAFEOFS_MASK << SJ_CCALL_META_SAFEOFS_SHIFT) <=
                 0x7fffffffu);
LJ_STATIC_ASSERT(SJ_CCALL_MAXRES * 4u <= SJ_CCALL_TYPESIG_ALT_SHIFT);

static uint64_t sj_ccall_uv0_key(GCfunc *fn)
{
  if (fn->c.nupvalues == 0) return 0;
  if (tvislightud(&fn->c.upvalue[0]) || tvisnum(&fn->c.upvalue[0]))
    return fn->c.upvalue[0].u64;
  if (tvisstr(&fn->c.upvalue[0]))
    return (uint64_t)strV(&fn->c.upvalue[0])->sid | (1ULL << 63);
  return 1ULL;
}

static SJCCallEntry *sj_ccall_lookup(jit_State *J, GCfunc *fn, int create)
{
  uint64_t fkey = (uint64_t)(uintptr_t)fn->c.f;
  uint64_t uv0 = sj_ccall_uv0_key(fn);
  uint32_t h, mask = SJ_CCALL_HTSIZE - 1, step;
  SJCCallEntry *victim = NULL;
  if (LJ_UNLIKELY(!J->sj_ccall_ht)) {
    if (!create) return NULL;
    J->sj_ccall_ht = lj_mem_newvec(J->L, SJ_CCALL_HTSIZE, SJCCallEntry);
    memset(J->sj_ccall_ht, 0, SJ_CCALL_HTSIZE * sizeof(SJCCallEntry));
  }
  h = (uint32_t)((fkey >> 4) ^ (fkey >> 16) ^ uv0 ^ (uv0 >> 32)) & mask;
  for (step = 0; step < (uint32_t)SJ_CCALL_HTSIZE; step++) {
    SJCCallEntry *e = &J->sj_ccall_ht[(h + step) & mask];
    if (e->f == fn->c.f && e->uv0 == uv0)
      return e;
    if (e->f == NULL) {
      if (!create) return NULL;
      e->f = fn->c.f;
      e->uv0 = uv0;
      e->poly_exits = 0;
      e->flags = 0;
      return e;
    }
    if (victim == NULL && !(e->flags & SJ_CCALL_BLACKLIST))
      victim = e;
  }
  if (!create)
    return NULL;
  if (victim == NULL)
    victim = &J->sj_ccall_ht[h & mask];
  victim->f = fn->c.f;
  victim->uv0 = uv0;
  victim->poly_exits = 0;
  victim->flags = 0;
  return victim;
}

void sj_ccall_blacklist(lua_State *L, GCfunc *fn)
{
  global_State *g = G(L);
  if (fn && iscfunc(fn)) {
    jit_State *J = G2J(g);
    GG_State *GG = G2GG(g);
    SJCCallEntry *e = sj_ccall_lookup(J, fn, 1);
    if (e) e->flags |= SJ_CCALL_BLACKLIST;
    if (g->sj_ccall_depth > 0 || !g->sj_recording_ccall) {
      lua_CFunction cf = fn->c.f;
      uint32_t i, n = GG->sj_ccall_flush_n;
      int found = 0;
      for (i = 0; i < n && i < SJ_CCALL_FLUSH_MAX; i++) {
        if (GG->sj_ccall_flush_fns[i] == cf) {
          found = 1;
          break;
        }
      }
      if (!found) {
        if (n < SJ_CCALL_FLUSH_MAX) {
          GG->sj_ccall_flush_fns[n] = cf;
          GG->sj_ccall_flush_n = n + 1u;
        } else {
          GG->sj_ccall_flush_n = SJ_CCALL_FLUSH_MAX + 1u;
          g->sj_ccall_need_flush = 1u;  /* > 16 overflow: fall back to flushall. */
        }
      }
      if (g->sj_ccall_need_flush == 0)
        g->sj_ccall_need_flush =
          (GG->sj_ccall_flush_n <= SJ_CCALL_FLUSH_MAX) ? 2u : 1u;
    }
  } else if (fn && isluafunc(fn)) {
    funcproto(fn)->sj_mjit_flags |= (uint16_t)SJ_MJIT_F_NO_BRIDGE;
    if (g->sj_ccall_depth > 0 || !g->sj_recording_ccall)
      g->sj_ccall_need_flush = 1u;
  }
}

#define SJ_CCALL_MAX_DEPTH	8u

typedef struct SJCCallFrame {
  struct SJCCallFrame *prev;
  GCfunc *active_fn;
  GCRef active_L;
  TValue *saved_stack;
  TValue *saved_base;
  TValue *saved_jit_base;
  uint32_t traceno;
  uint8_t in_jit_ccall;
  uint8_t force_exit;
} SJCCallFrame;

static LJ_AINLINE void sj_ccall_frame_push(global_State *g, lua_State *L,
  SJCCallFrame *save, GCfunc *fn, TValue *saved_stack, TValue *saved_base,
  TValue *jit_base, int32_t saved_vmstate, uint8_t is_c)
{
  if (LJ_LIKELY(g->sj_ccall_depth == 0)) {
    g->sj_saved_gc_threshold = g->gc.threshold;
    g->gc.threshold = LJ_MAX_MEM;
  } else {
    save->prev = g->sj_ccall_prev;
    save->active_fn = g->sj_active_ccall_fn;
    save->active_L = g->sj_active_ccall_L;
    save->saved_stack = g->sj_saved_stack;
    save->saved_base = g->sj_saved_base;
    save->saved_jit_base = g->sj_saved_jit_base;
    save->traceno = (g->sj_in_jit_ccall && saved_vmstate > 0 &&
                     g->sj_ccall_traceno == 0)
                      ? (uint32_t)saved_vmstate : g->sj_ccall_traceno;
    save->in_jit_ccall = g->sj_in_jit_ccall;
    save->force_exit = g->sj_ccall_force_exit;
    g->sj_ccall_prev = save;
  }
  g->sj_ccall_traceno = (saved_vmstate > 0) ? (uint32_t)saved_vmstate : 0u;
  g->sj_saved_stack = saved_stack;
  g->sj_saved_base = saved_base;
  g->sj_saved_jit_base = jit_base;
  g->sj_active_ccall_fn = fn;
  setgcref(g->sj_active_ccall_L, obj2gco(L));
  g->sj_ccall_force_exit = 0;
  g->sj_in_jit_ccall = is_c;
  g->sj_ccall_depth++;
}

static LJ_AINLINE uint8_t sj_ccall_frame_pop(global_State *g, uint8_t extra_force)
{
  uint8_t my_force = (uint8_t)((g->sj_ccall_force_exit != 0) |
                               (g->sj_ccall_need_flush != 0) |
                               (extra_force != 0));
  g->sj_ccall_depth--;
  if (LJ_LIKELY(g->sj_ccall_depth == 0)) {
    g->sj_ccall_prev = NULL;
    g->sj_in_jit_ccall = 0;
    g->sj_ccall_force_exit = 0;
    g->sj_ccall_traceno = 0;
    setgcrefnull(g->sj_active_ccall_L);
    g->gc.threshold = g->sj_saved_gc_threshold;
  } else {
    SJCCallFrame *p = g->sj_ccall_prev;
    g->sj_ccall_prev = p->prev;
    g->sj_active_ccall_fn = p->active_fn;
    g->sj_active_ccall_L = p->active_L;
    g->sj_saved_stack = p->saved_stack;
    g->sj_saved_base = p->saved_base;
    g->sj_saved_jit_base = p->saved_jit_base;
    g->sj_ccall_traceno = p->traceno;
    g->sj_in_jit_ccall = p->in_jit_ccall;
    /* Propagate global invalidations (flush/hook/GC/stack-grow) outward to outer T2 frames. */
    g->sj_ccall_force_exit = (uint8_t)(p->force_exit | my_force);
    /* Keep g->gc.threshold == LJ_MAX_MEM while outer T2 frames remain on C stack. */
  }
  return my_force;
}

void sj_ccall_mark_no_bridge_chain(global_State *g)
{
  SJCCallFrame *p;
  g->sj_ccall_need_flush = 1;
  g->sj_ccall_force_exit = 1;
  if (g->sj_active_ccall_fn && isluafunc(g->sj_active_ccall_fn))
    funcproto(g->sj_active_ccall_fn)->sj_mjit_flags |=
        (uint16_t)SJ_MJIT_F_NO_BRIDGE;
  for (p = g->sj_ccall_prev; p != NULL; p = p->prev) {
    if (p->active_fn && isluafunc(p->active_fn))
      funcproto(p->active_fn)->sj_mjit_flags |=
          (uint16_t)SJ_MJIT_F_NO_BRIDGE;
  }
}

void sj_ccall_abort_cleanup(global_State *g)
{
  g->sj_ccall_poly_flag = 0;
  g->sj_ccall_poly_nwant = 0;
  g->sj_ccall_poly_multres = 0;
  if (g->sj_in_jit_ccall || g->sj_ccall_depth) {
    lua_State *L = gcref(g->sj_active_ccall_L)
                     ? gco2th(gcref(g->sj_active_ccall_L))
                     : gco2th(gcref(g->cur_L));
    TValue *cur_stack = tvref(L->stack);
    uint8_t grew = 0;
    setgcref(g->cur_L, obj2gco(L));
    sj_ccall_blacklist(L, g->sj_active_ccall_fn);
    if (LJ_UNLIKELY(cur_stack != g->sj_saved_stack)) {
      ptrdiff_t delta = (char *)cur_stack - (char *)g->sj_saved_stack;
      setmref(g->jit_base, (TValue *)((char *)g->sj_saved_jit_base + delta));
      L->base = (TValue *)((char *)g->sj_saved_base + delta);
      grew = 1;
    } else {
      setmref(g->jit_base, g->sj_saved_jit_base);
      L->base = g->sj_saved_base;
    }
    g->sj_ccall_grow_need = 0;
    /* Pop ONLY the active (innermost throwing) frame; outer T2->T1 frames remain live on C stack! */
    if (g->sj_ccall_depth > 0) {
      (void)sj_ccall_frame_pop(g, grew);
    } else {
      g->sj_in_jit_ccall = 0;
      g->sj_ccall_force_exit = 0;
      g->sj_ccall_traceno = 0;
      setgcrefnull(g->sj_active_ccall_L);
      g->gc.threshold = g->sj_saved_gc_threshold;
    }
    /* Leave L->top intact so lj_trace_exit can copy L->top[-1] (error obj). */
  }
}

static int sj_ccall_match_entry(lua_State *L, cTValue *frame, GCRef active_L,
                                TValue *saved_stack, TValue *saved_jb,
                                cTValue **out_jb)
{
  uintptr_t jb_ofs;
  cTValue *jb;
  if (gcref(active_L) != obj2gco(L) || !saved_jb || !saved_stack)
    return 0;
  jb_ofs = (uintptr_t)saved_jb - (uintptr_t)saved_stack;
  jb = (cTValue *)((const char *)tvref(L->stack) + jb_ofs);
  if (frame > jb - 1 && frame_prevd(frame) == jb - 1) {
    if (out_jb) *out_jb = jb;
    return 1;
  }
  return 0;
}

int sj_ccall_is_synthetic_cframe(lua_State *L, cTValue *frame)
{
  global_State *g = G(L);
  SJCCallFrame *p;
  if (g->sj_ccall_depth == 0 || !frame || !frame_isc(frame))
    return 0;
  if (sj_ccall_match_entry(L, frame, g->sj_active_ccall_L,
                           g->sj_saved_stack, g->sj_saved_jit_base, NULL))
    return 1;
  for (p = g->sj_ccall_prev; p != NULL; p = p->prev) {
    if (sj_ccall_match_entry(L, frame, p->active_L,
                             p->saved_stack, p->saved_jit_base, NULL))
      return 1;
  }
  return 0;
}

int sj_ccall_find_synthetic_index(lua_State *L, cTValue *frame)
{
  cTValue *f = L->base - 1, *bot = tvref(L->stack) + LJ_FR2;
  int idx = 0;
  while (f > bot) {
    if (sj_ccall_is_synthetic_cframe(L, f)) {
      if (f == frame)
        return idx;
      idx++;
    }
    f = frame_prev(f);
  }
  return -1;
}

int sj_ccall_nth_synthetic_cframe(lua_State *L, int idx, cTValue **out_frame)
{
  cTValue *f = L->base - 1, *bot = tvref(L->stack) + LJ_FR2;
  int cur = 0;
  while (f > bot) {
    if (sj_ccall_is_synthetic_cframe(L, f)) {
      if (cur == idx) {
        *out_frame = f;
        return 1;
      }
      cur++;
    }
    f = frame_prev(f);
  }
  return 0;
}

#if LJ_FR2
static int sj_snap_find_slot(SnapEntry *map, MSize nent, uint32_t slot,
                             SnapEntry *out_sn)
{
  MSize i;
  for (i = 0; i < nent; i++) {
    if ((uint32_t)snap_slot(map[i]) == slot) {
      *out_sn = map[i];
      return 1;
    }
  }
  return 0;
}
#endif

int sj_ccall_recover_frames(lua_State *L, cTValue *syn_frame,
                            SJCCallInlineFrame *out, int max_out)
{
#if LJ_FR2
  global_State *g = G(L);
  jit_State *J = G2J(g);
  cTValue *jb = NULL;
  TraceNo tr = 0;
  GCtrace *T;
  uint32_t live_safe_ofs;
  IRRef ref, match_ref = 0;
  SnapNo sno;
  SnapShot *snap = NULL;
  SnapEntry *map;
  MSize nent;
  const BCIns *cur_retpc;
  uint32_t cur_bs;
  cTValue *root_slot0;
  int n = 0, guard = 0;

  if (g->sj_ccall_depth == 0 || !syn_frame || !frame_isc(syn_frame) ||
      !out || max_out <= 0)
    return 0;

  if (sj_ccall_match_entry(L, syn_frame, g->sj_active_ccall_L,
                           g->sj_saved_stack, g->sj_saved_jit_base, &jb)) {
    tr = (g->sj_in_jit_ccall && g->vmstate > 0)
           ? (TraceNo)g->vmstate : (TraceNo)g->sj_ccall_traceno;
  } else {
    SJCCallFrame *p;
    for (p = g->sj_ccall_prev; p != NULL; p = p->prev) {
      if (sj_ccall_match_entry(L, syn_frame, p->active_L,
                               p->saved_stack, p->saved_jit_base, &jb)) {
        tr = (TraceNo)p->traceno;
        break;
      }
    }
  }
  if (!jb || tr == 0 || tr >= J->sizetrace)
    return 0;
  T = traceref(J, tr);
  if (!T || !T->ir || !T->snap || !T->snapmap)
    return 0;

  live_safe_ofs = (uint32_t)((size_t)frame_sized(syn_frame) / sizeof(TValue)) -
                  (1u + LJ_FR2);
  for (ref = REF_BIAS; ref < T->nins; ref++) {
    IRIns *ir = &T->ir[ref];
    if (ir->o == IR_CALLS && ir->op2 == IRCALL_sj_jit_ccall) {
      IRIns *c3 = &T->ir[ir->op1];
      if (c3->o == IR_CARG) {
        IRIns *c2 = &T->ir[c3->op1];
        if (c2->o == IR_CARG) {
          IRIns *c1 = &T->ir[c2->op1];
          if (c1->o == IR_CARG && T->ir[c1->op2].o == IR_KINT) {
            uint32_t meta = (uint32_t)T->ir[c1->op2].i;
            if (SJ_CCALL_META_SAFEOFS(meta) == live_safe_ofs) {
              match_ref = ref;
              break;
            }
          }
        }
      }
    }
  }
  if (!match_ref)
    return 0;

  for (sno = 0; sno < T->nsnap; sno++) {
    if (T->snap[sno].ref > match_ref) {
      snap = &T->snap[sno];
      break;
    }
  }
  if (!snap)
    return 0;

  map = &T->snapmap[snap->mapofs];
  nent = snap->nent;
  cur_retpc = snap_pc(&map[nent]);
  cur_bs = 2u + (uint32_t)(map[nent + LJ_BE] & 0xffu);
  root_slot0 = jb - 2;

  while (cur_bs >= 2u && n < max_out && ++guard <= 64) {
    GCfunc *fn = NULL;
    GCproto *pt = NULL;
    SnapEntry sn;
    uint32_t s_fn;
    uint8_t tc_cnt = 0;
    int k;

    if (cur_bs > 2u && sj_snap_find_slot(map, nent, cur_bs - 1u, &sn)) {
      IRRef rpc = snap_ref(sn);
      if (rpc != REF_NIL && T->ir[rpc].o == IR_KNUM) {
        TValue ftv;
        ftv.u64 = ir_k64(&T->ir[rpc])->u64;
        if (frame_isvarg(&ftv)) {
          uint32_t vd = (uint32_t)((size_t)frame_sized(&ftv) / sizeof(TValue));
          if (vd == 0 || vd > cur_bs - 2u)
            break;
          cur_bs -= vd;
        }
      }
    }

    s_fn = cur_bs - 2u;
    if (sj_snap_find_slot(map, nent, s_fn, &sn) && snap_ref(sn) != REF_NIL) {
      IRIns *ir_fn = &T->ir[snap_ref(sn)];
      if (ir_fn->o == IR_KGC && irt_type(ir_fn->t) == IRT_FUNC) {
        fn = ir_kfunc(ir_fn);
        if (isluafunc(fn)) pt = funcproto(fn);
      } else if (ir_fn->o == IR_SLOAD) {
        cTValue *tv = &root_slot0[ir_fn->op1];
        if (tv < syn_frame && tvisfunc(tv) && isluafunc(funcV(tv))) {
          fn = funcV(tv);
          pt = funcproto(fn);
        }
      } else if (ir_fn->o == IR_CALLA &&
                 ir_fn->op2 == IRCALL_sj_func_newL_imm) {
        IRIns *ca = &T->ir[ir_fn->op1];
        if (ca->o == IR_CARG && T->ir[ca->op1].o == IR_KGC)
          pt = gco2pt(ir_kgc(&T->ir[ca->op1]));
      }
    }
    if (!pt && s_fn == 0 &&
        tvisfunc(&root_slot0[0]) && isluafunc(funcV(&root_slot0[0]))) {
      fn = funcV(&root_slot0[0]);
      pt = funcproto(fn);
    }
    if (!pt || !cur_retpc ||
        cur_retpc <= proto_bc(pt) || cur_retpc > proto_bc(pt) + pt->sizebc)
      break;

    for (k = 0; k < 2 && snap->sj_tc_cnt[k] != 0; k++) {
      if (snap->sj_tc_slot[k] == cur_bs)
        tc_cnt = snap->sj_tc_cnt[k];
    }
    if (snap->sj_tc_ovf_idx != 0 && T->sj_tc_ovf != NULL) {
      const SJSnapTcOvf *ovf = &T->sj_tc_ovf[snap->sj_tc_ovf_idx - 1];
      for (k = 0; k < (int)ovf->len; k++) {
        if (ovf->slot[k] == cur_bs)
          tc_cnt = ovf->cnt[k];
      }
    }

    out[n].fn = fn;
    out[n].pt = pt;
    out[n].retpc = cur_retpc;
    out[n].baseslot = (uint8_t)(cur_bs <= 255u ? cur_bs : 255u);
    out[n].tc_cnt = tc_cnt;
    n++;

    if (cur_bs == 2u)
      break;
    if (!sj_snap_find_slot(map, nent, cur_bs - 1u, &sn))
      break;
    {
      IRRef rpc = snap_ref(sn);
      TValue ftv;
      if (rpc == REF_NIL || T->ir[rpc].o != IR_KNUM)
        break;
      ftv.u64 = ir_k64(&T->ir[rpc])->u64;
      if (frame_islua(&ftv)) {
        const BCIns *next_retpc = frame_pc(&ftv);
        uint32_t ld = 1u + LJ_FR2 + bc_a(next_retpc[-1]);
        if (ld > cur_bs - 2u)
          break;
        cur_bs -= ld;
        cur_retpc = next_retpc;
      } else if (frame_iscont(&ftv) && cur_bs >= 4u &&
                 sj_snap_find_slot(map, nent, cur_bs - 3u, &sn) &&
                 snap_ref(sn) != REF_NIL && T->ir[snap_ref(sn)].o == IR_KNUM) {
        const BCIns *next_retpc =
          (const BCIns *)(uintptr_t)ir_k64(&T->ir[snap_ref(sn)])->u64;
        uint32_t cd = (uint32_t)((size_t)frame_sized(&ftv) / sizeof(TValue));
        if (cd == 0 || cd > cur_bs - 2u)
          break;
        cur_bs -= cd;
        cur_retpc = next_retpc;
      } else {
        break;
      }
    }
  }
  return n;
#else
  UNUSED(L); UNUSED(syn_frame); UNUSED(out); UNUSED(max_out);
  return 0;
#endif
}

#if LJ_GC64
/* Branchless 16-entry LJ_GC64 tag table indexed by IRType (0..15). */
static const uint64_t sj_irt_tag64[16] = {
  (uint64_t)~((uint64_t)0 << 47),  /* IRT_NIL */
  (uint64_t)~((uint64_t)1 << 47),  /* IRT_FALSE */
  (uint64_t)~((uint64_t)2 << 47),  /* IRT_TRUE */
  (uint64_t)LJ_TLIGHTUD << 47,     /* IRT_LIGHTUD */
  (uint64_t)LJ_TSTR << 47,         /* IRT_STR */
  0,                               /* IRT_P32 */
  (uint64_t)LJ_TTHREAD << 47,      /* IRT_THREAD */
  (uint64_t)LJ_TPROTO << 47,       /* IRT_PROTO */
  (uint64_t)LJ_TFUNC << 47,        /* IRT_FUNC */
  0,                               /* IRT_P64 */
  (uint64_t)LJ_TCDATA << 47,       /* IRT_CDATA */
  (uint64_t)LJ_TTAB << 47,         /* IRT_TAB */
  (uint64_t)LJ_TUDATA << 47,       /* IRT_UDATA */
  0,                               /* IRT_FLOAT */
  0,                               /* IRT_NUM */
  0                                /* IRT_I8 */
};
#endif

static int sj_irt_is_ccall_supported(IRType t)
{
  return t == IRT_NIL || t == IRT_FALSE || t == IRT_TRUE ||
#if LJ_GC64 || !LJ_64
         t == IRT_LIGHTUD ||
#endif
         t == IRT_STR || t == IRT_THREAD ||
         t == IRT_FUNC || t == IRT_TAB || t == IRT_UDATA || t == IRT_NUM;
}

/* Runtime helper called via IR_CALLS from compiled traces.
** Return values:
**  -1: Stack headroom too tight BEFORE calling fn->c.f(L). Safe to side-exit
**      to pre-call snapshot and execute in interpreter (zero double-execution).
**   0: fn->c.f(L) executed and all nwant results match type_sig.
**      Non-primitive results are written unboxed to g->sj_ccall_raw[].
**   1: Unexpected result type/count or runtime re-entry/stack-grow.
**      Results are stored in GC-rooted g->sj_ccall_poly[]; trace exits to
**      post-call snapshot at retpc and lj_trace_exit copies results into caller
**      slots (zero double-execution, no side-trace compilation).
**   2: Single-result call returned alt_irt (true<->false or obj->nil).
**      Trace exits to hot post-call snapshot with TREF_PRI(alt_irt) so a
**      side trace can compile the alternate branch cleanly.
*/
int32_t sj_jit_ccall(lua_State *L, GCfunc *fn, uint32_t meta,
                     uint32_t type_sig, SJCcallArgSig arg_sig)
{
  global_State *g = G(L);
  uint32_t nargs = SJ_CCALL_META_NARGS(meta);
  uint32_t nwant = SJ_CCALL_META_NWANT(meta);
  uint32_t is_multres = SJ_CCALL_META_ISMULTRES(meta);
  uint32_t safe_ofs = SJ_CCALL_META_SAFEOFS(meta);
  TValue *jit_base = tvref(g->jit_base);
  TValue *cframe = jit_base + safe_ofs;
  TValue *saved_stack, *saved_base, *saved_top, *cur_stack, *res_top, *c_base;
  TValue *dst, *src;
  ptrdiff_t avail;
  SJCCallFrame prev_frame;
  uint8_t my_force_exit;
  uint32_t i, copy_n;
  int nres;

#if SJ_HAS_MJIT
  /* Tier-2 -> Tier-1 Native Call Bridge for PROTO_NOJIT / BC_FNEW / blacklisted Lua callees!
  ** Re-entrant up to SJ_CCALL_MAX_DEPTH so non-recursive inner hot loops called from a
  ** bridged Tier-1 function can still execute natively in Tier-2!
  */
  if (LJ_UNLIKELY(isluafunc(fn))) {
    GCproto *pt = funcproto(fn);
    uint32_t fsz = nargs > pt->framesize ? nargs : pt->framesize;
    uint32_t need = (1u + LJ_FR2) + fsz + LUA_MINSTACK + 16u;
#if LJ_64
    uint32_t ret_ofs = (uint32_t)(arg_sig >> 32);
#else
    uint32_t ret_ofs = 0;
#endif
    void *outer_cf = NULL;
    const BCIns *saved_cf_pc = NULL;
    int32_t saved_vmstate;
    uint8_t grew = 0;
    int err;
    if (LJ_UNLIKELY(g->sj_ccall_depth >= SJ_CCALL_MAX_DEPTH || !g->sj_mjit_active ||
                    !pt->sj_mjit_entry || (pt->sj_mjit_flags & SJ_MJIT_F_NO_BRIDGE) ||
                    cframe_canyield(L->cframe) ||
                    cframe + need >= tvref(L->maxstack))) {
      if (pt->sj_mjit_flags & SJ_MJIT_F_NO_BRIDGE)
        g->sj_ccall_need_flush = 1;
      if (g->sj_ccall_depth < SJ_CCALL_MAX_DEPTH && cframe + need >= tvref(L->maxstack))
        g->sj_ccall_grow_need = safe_ofs + need + 8u;
      return -1;
    }
    saved_stack = tvref(L->stack);
    saved_base = L->base;
    saved_top = L->top;
    saved_vmstate = g->vmstate;

    setfuncV(L, cframe, fn);
    c_base = cframe + 1 + LJ_FR2;
    for (i = 0; i < nargs; i++) {
      uint32_t at = ((uint32_t)arg_sig >> (i * 4)) & 0xfu;
      uint64_t mask = (uint64_t)-(int64_t)(at > IRT_TRUE);
      c_base[i].u64 = (g->sj_ccall_raw[i] & mask) | sj_irt_tag64[at];
#ifdef LUA_USE_ASSERT
      checklivetv(L, &c_base[i], "sj_jit_mjit_call arg dead GC object");
#endif
    }
    L->base = jit_base;
    L->top = c_base + nargs;

    if (ret_ofs != 0 && L->cframe != NULL &&
        jit_base > tvref(L->stack) + LJ_FR2 &&
        isluafunc(frame_func(jit_base - 1))) {
      GCproto *caller_pt = funcproto(frame_func(jit_base - 1));
      if (LJ_LIKELY(ret_ofs <= caller_pt->sizebc)) {
        outer_cf = cframe_raw(L->cframe);
        saved_cf_pc = cframe_pc(outer_cf);
        setcframe_pc(outer_cf, proto_bc(caller_pt) + ret_ofs);
      }
    }

    sj_ccall_frame_push(g, L, &prev_frame, fn, saved_stack, saved_base, jit_base, saved_vmstate, 0);
    setvmstate(g, INTERP);
    setmref(g->jit_base, NULL);

    /* Fixed-arg and non-NEEDSARG vararg Tier-1 callees use the direct native trampoline
    ** (bypasses vm_pcall + BC_FUNCV); NEEDSARG vararg callees fall back to lj_vm_pcall. */
    if (!(pt->flags & PROTO_VARARG)) {
      err = lj_vm_mjit_direct_call(L, c_base, is_multres ? 0 : (int)(nwant + 1u),
                                   pt->sj_mjit_entry);
    } else if (!(pt->sj_flags & SJ_PROTO_NEEDSARG) &&
               c_base + nargs + (1u + LJ_FR2) + pt->framesize + LUA_MINSTACK + 16u < tvref(L->maxstack)) {
      TValue *varg_base = c_base + nargs + 1u + LJ_FR2;
      uint32_t np = pt->numparams;
      uint32_t j;
      c_base[-1].ftsz = ((char *)c_base - (char *)jit_base) + FRAME_CP;
      for (j = 0; j < np; j++) {
        if (j < nargs) {
          varg_base[j] = c_base[j];
          setnilV(&c_base[j]);
        } else {
          setnilV(&varg_base[j]);
        }
      }
      if ((pt->sj_flags & SJ_PROTO_HASARG))
        setnilV(&varg_base[np]);
      setfuncV(L, varg_base - (1u + LJ_FR2), fn);
      varg_base[-1].ftsz = ((char *)varg_base - (char *)c_base) + FRAME_VARG;
      L->top = varg_base + np + ((pt->sj_flags & SJ_PROTO_HASARG) ? 1u : 0u);
      err = lj_vm_mjit_direct_call_varg(L, varg_base, is_multres ? 0 : (int)(nwant + 1u),
                                        pt->sj_mjit_entry);
    } else {
      err = lj_vm_pcall(L, c_base, is_multres ? 0 : (int)(nwant + 1u), -1);
    }

    if (outer_cf != NULL)
      setcframe_pc(outer_cf, saved_cf_pc);

    cur_stack = tvref(L->stack);
    res_top = L->top;

    if (LJ_UNLIKELY(cur_stack != saved_stack)) {
      ptrdiff_t delta = (char *)cur_stack - (char *)saved_stack;
      cframe = (TValue *)((char *)cframe + delta);
      c_base = (TValue *)((char *)c_base + delta);
      saved_base = (TValue *)((char *)saved_base + delta);
      saved_top = (TValue *)((char *)saved_top + delta);
      jit_base = (TValue *)((char *)jit_base + delta);
      grew = 1;
    }
    my_force_exit = sj_ccall_frame_pop(g, grew);
    g->vmstate = saved_vmstate;
    setmref(g->jit_base, jit_base);

    if (LJ_UNLIKELY(err != 0)) {
      L->base = saved_base;
      if (err == LUA_ERRRUN)
        G2GG(g)->sj_err_handled = 1;
      lj_err_throw(L, err);
    }

    L->base = saved_base;
    L->top = saved_top;
    src = cframe;
    nres = (int)(res_top - cframe);
    if (LJ_UNLIKELY(nres < 0)) nres = 0;
    if (LJ_LIKELY(!my_force_exit)) {
      if (nwant == 0 && !is_multres)
        return 0;
      if (LJ_LIKELY(!is_multres || (uint32_t)nres == nwant)) {
        uint32_t sig = type_sig;
        int ok = 1;
        for (i = 0; i < nwant; i++, sig >>= 4) {
          uint32_t exp = sig & 0xfu;
          uint32_t got = ((int)i < nres) ? (uint32_t)itype2irt(&src[i]) : (uint32_t)IRT_NIL;
          if (LJ_UNLIKELY(got != exp)) {
            if (nwant == 1 && SJ_CCALL_META_HASALT(meta) &&
                got == ((type_sig >> SJ_CCALL_TYPESIG_ALT_SHIFT) &
                        SJ_CCALL_TYPESIG_IRT_MASK))
              return 2;
            ok = 0;
            break;
          }
          if (exp == IRT_NUM) {
            g->sj_ccall_raw[i] = src[i].u64;
          } else if (!irtype_ispri((IRType)exp)) {
            g->sj_ccall_raw[i] = src[i].u64 & LJ_GCVMASK;
          }
        }
        if (LJ_LIKELY(ok))
          return 0;
      }
    }
    goto poly_exit;
  }
#endif

  /* Re-entrant up to SJ_CCALL_MAX_DEPTH; check stack headroom BEFORE calling fn->c.f(L). */
  if (LJ_UNLIKELY(g->sj_ccall_depth >= SJ_CCALL_MAX_DEPTH ||
                  cframe + (1 + LJ_FR2) + nargs + LUA_MINSTACK >= tvref(L->maxstack))) {
    if (g->sj_ccall_depth < SJ_CCALL_MAX_DEPTH)
      g->sj_ccall_grow_need = (uint32_t)(safe_ofs + (1 + LJ_FR2) + nargs + LUA_MINSTACK + 8);
    return -1;
  }

  saved_stack = tvref(L->stack);
  saved_base = L->base;
  saved_top = L->top;

  /* Build valid FRAME_C frame above all trace-live slots. */
#if LJ_FR2
  setframe_gc(cframe, obj2gco(fn), LJ_TFUNC);
  setframe_ftsz(cframe + 1, ((char *)(cframe + 1) - (char *)(jit_base - 1)) + FRAME_C);
  c_base = cframe + 2;
#else
  setframe_gc(cframe, obj2gco(fn), LJ_TFUNC);
  setframe_ftsz(cframe, ((char *)cframe - (char *)(jit_base - 1)) + FRAME_C);
  c_base = cframe + 1;
#endif
  L->base = c_base;

  /* Box unboxed arguments from g->sj_ccall_raw[0..nargs-1] + arg_sig onto Lua stack. */
#if LJ_GC64
  for (i = 0; i < nargs; i++) {
    uint32_t at = ((uint32_t)arg_sig >> (i * 4)) & 0xfu;
    uint64_t mask = (uint64_t)-(int64_t)(at > IRT_TRUE);
    c_base[i].u64 = (g->sj_ccall_raw[i] & mask) | sj_irt_tag64[at];
#ifdef LUA_USE_ASSERT
    checklivetv(L, &c_base[i], "sj_jit_ccall arg dead GC object");
#endif
  }
#else
  for (i = 0; i < nargs; i++) {
    uint32_t at = ((uint32_t)arg_sig >> (i * 4)) & 0xfu;
    TValue *argd = c_base + i;
    if (at == IRT_NUM) {
      argd->u64 = g->sj_ccall_raw[i];
    } else if (at == IRT_NIL) {
      setnilV(argd);
    } else if (at == IRT_FALSE) {
      setboolV(argd, 0);
    } else if (at == IRT_TRUE) {
      setboolV(argd, 1);
    } else if (at == IRT_LIGHTUD) {
      argd->u64 = g->sj_ccall_raw[i];
    } else {
      setgcV(L, argd, (GCobj *)(uintptr_t)g->sj_ccall_raw[i], irt_toitype_((IRType)at));
    }
  }
#endif
  L->top = c_base + nargs;

  /* Push active C-call frame & suppress incremental GC while outer/current trace regs hold unanchored objects. */
  {
    int32_t saved_vmstate = g->vmstate;
    sj_ccall_frame_push(g, L, &prev_frame, fn, saved_stack, saved_base, jit_base, saved_vmstate, 1);

    nres = fn->c.f(L);

    cur_stack = tvref(L->stack);
    res_top = L->top;

    {
      uint8_t grew = 0;
      if (LJ_UNLIKELY(cur_stack != saved_stack)) {
        /* Lua stack reallocated during C call: relocate pointers and force exit. */
        ptrdiff_t delta = (char *)cur_stack - (char *)saved_stack;
        c_base = (TValue *)((char *)c_base + delta);
        saved_base = (TValue *)((char *)saved_base + delta);
        saved_top = (TValue *)((char *)saved_top + delta);
        jit_base = (TValue *)((char *)jit_base + delta);
        sj_ccall_blacklist(L, fn);
        grew = 1;
      }
      if (LJ_UNLIKELY(tvref(g->jit_base) != jit_base || g->vmstate != saved_vmstate)) {
        g->vmstate = saved_vmstate;
        setmref(g->jit_base, jit_base);
        sj_ccall_blacklist(L, fn);
        grew = 1;
      }
      my_force_exit = sj_ccall_frame_pop(g, grew);
    }
  }

  /* Restore L->base / L->top before checking results. */
  L->base = saved_base;
  L->top = saved_top;

  /* Fast-path: zero expected results and non-multres (void C calls). */
  if (LJ_LIKELY(!my_force_exit)) {
    if (nwant == 0 && !is_multres)
      return 0;
    avail = res_top - c_base;
    if (LJ_UNLIKELY(nres < 0)) nres = 0;
    if (LJ_UNLIKELY((ptrdiff_t)nres > avail)) nres = (int)avail;
    src = res_top - nres;
    if (LJ_LIKELY(!is_multres || (uint32_t)nres == nwant)) {
      /* Single merged result type-check & unbox pass. */
      uint32_t sig = type_sig;
      int ok = 1;
      for (i = 0; i < nwant; i++, sig >>= 4) {
        uint32_t exp = sig & 0xfu;
        uint32_t got = ((int)i < nres) ? (uint32_t)itype2irt(&src[i]) : (uint32_t)IRT_NIL;
        if (LJ_UNLIKELY(got != exp)) {
          if (nwant == 1 && SJ_CCALL_META_HASALT(meta) &&
              got == ((type_sig >> SJ_CCALL_TYPESIG_ALT_SHIFT) &
                      SJ_CCALL_TYPESIG_IRT_MASK))
            return 2;
          ok = 0;
          break;
        }
        if (exp == IRT_NUM) {
          g->sj_ccall_raw[i] = src[i].u64;
        } else if (!irtype_ispri((IRType)exp)) {
#if LJ_GC64
          g->sj_ccall_raw[i] = src[i].u64 & LJ_GCVMASK;
#else
          g->sj_ccall_raw[i] = (exp == IRT_LIGHTUD) ? src[i].u64
                                                    : (uint64_t)(uintptr_t)gcV(&src[i]);
#endif
        }
      }
      if (LJ_LIKELY(ok))
        return 0;
    }
  } else {
    avail = res_top - c_base;
    if (LJ_UNLIKELY(nres < 0)) nres = 0;
    if (LJ_UNLIKELY((ptrdiff_t)nres > avail)) nres = (int)avail;
    src = res_top - nres;
  }

  /* Slow / polymorphic / force-exit path: copy tagged TValues into GC-rooted
  ** g->sj_ccall_poly[] (or overflow g->sj_ccall_poly_ext[] for MULTRES > 7).
  */
#if SJ_HAS_MJIT
poly_exit:
#endif
  copy_n = is_multres ? (uint32_t)nres : nwant;
  if (LJ_LIKELY(copy_n <= SJ_CCALL_MAXRES)) {
    dst = g->sj_ccall_poly;
  } else {
    if (copy_n > g->sj_ccall_poly_ext_cap) {
      uint32_t ncap = g->sj_ccall_poly_ext_cap ? g->sj_ccall_poly_ext_cap : 16u;
      while (ncap < copy_n) ncap <<= 1;
      g->sj_ccall_poly_ext = (TValue *)lj_mem_realloc(
        L, g->sj_ccall_poly_ext,
        (GCSize)g->sj_ccall_poly_ext_cap * sizeof(TValue),
        (GCSize)ncap * sizeof(TValue));
      g->sj_ccall_poly_ext_cap = ncap;
    }
    dst = g->sj_ccall_poly_ext;
  }
  for (i = 0; i < copy_n; i++) {
    if ((int)i < nres)
      copyTV(L, &dst[i], &src[i]);
    else
      setnilV(&dst[i]);
  }

  if (!my_force_exit && iscfunc(fn)) {
    SJCCallEntry *e = sj_ccall_lookup(L2J(L), fn, 1);
    if (e && ++e->poly_exits >= 16)
      e->flags |= SJ_CCALL_BLACKLIST;
  }
  g->sj_ccall_poly_nwant = copy_n;
  g->sj_ccall_poly_cbase = (uint8_t)SJ_CCALL_META_CBASE(meta);
  g->sj_ccall_poly_multres = (uint8_t)is_multres;
  g->sj_ccall_poly_flag = 1;
  return 1;
}

#if LJ_GC64 && LJ_TARGET_X64
/* Cold post-call handler for lj_vm_jit_ccall_c (stack growth, unexpected
** re-entry/vmstate/jit_base mutation, forced exit, or polymorphic result). */
int32_t sj_jit_ccall_post_slow(lua_State *L, uint32_t meta, uint32_t type_sig,
                               int32_t nres, TValue *c_base, TValue *saved_top)
{
  global_State *g = G(L);
  GCfunc *fn = g->sj_active_ccall_fn;
  TValue *res_top = L->top;
  TValue *src, *dst;
  uint32_t nwant = SJ_CCALL_META_NWANT(meta);
  uint32_t is_multres = SJ_CCALL_META_ISMULTRES(meta);
  uint32_t i, copy_n;
  ptrdiff_t avail;
  uint8_t my_force_exit = 0;

  UNUSED(type_sig);
  if (g->sj_ccall_depth > 0) {
    TValue *saved_stack = g->sj_saved_stack;
    TValue *saved_base = g->sj_saved_base;
    TValue *jit_base = g->sj_saved_jit_base;
    TValue *cur_stack = tvref(L->stack);
    uint8_t grew = 0;
    if (cur_stack != saved_stack) {
      ptrdiff_t delta = (char *)cur_stack - (char *)saved_stack;
      c_base = (TValue *)((char *)c_base + delta);
      saved_base = (TValue *)((char *)saved_base + delta);
      saved_top = (TValue *)((char *)saved_top + delta);
      jit_base = (TValue *)((char *)jit_base + delta);
      sj_ccall_blacklist(L, fn);
      grew = 1;
    }
    if (tvref(g->jit_base) != jit_base) {
      setmref(g->jit_base, jit_base);
      sj_ccall_blacklist(L, fn);
      grew = 1;
    }
    my_force_exit = sj_ccall_frame_pop(g, grew);
    L->base = saved_base;
  }
  L->top = saved_top;

  avail = res_top - c_base;
  if (nres < 0) nres = 0;
  if ((ptrdiff_t)nres > avail) nres = (int32_t)avail;
  src = res_top - nres;

  copy_n = is_multres ? (uint32_t)nres : nwant;
  if (LJ_LIKELY(copy_n <= SJ_CCALL_MAXRES)) {
    dst = g->sj_ccall_poly;
  } else {
    if (copy_n > g->sj_ccall_poly_ext_cap) {
      uint32_t ncap = g->sj_ccall_poly_ext_cap ? g->sj_ccall_poly_ext_cap : 16u;
      while (ncap < copy_n) ncap <<= 1;
      g->sj_ccall_poly_ext = (TValue *)lj_mem_realloc(
        L, g->sj_ccall_poly_ext,
        (GCSize)g->sj_ccall_poly_ext_cap * sizeof(TValue),
        (GCSize)ncap * sizeof(TValue));
      g->sj_ccall_poly_ext_cap = ncap;
    }
    dst = g->sj_ccall_poly_ext;
  }
  for (i = 0; i < copy_n; i++) {
    if ((int32_t)i < nres)
      copyTV(L, &dst[i], &src[i]);
    else
      setnilV(&dst[i]);
  }
  if (!my_force_exit && fn && iscfunc(fn)) {
    SJCCallEntry *e = sj_ccall_lookup(L2J(L), fn, 1);
    if (e && ++e->poly_exits >= 16)
      e->flags |= SJ_CCALL_BLACKLIST;
  }
  g->sj_ccall_poly_nwant = copy_n;
  g->sj_ccall_poly_cbase = (uint8_t)SJ_CCALL_META_CBASE(meta);
  g->sj_ccall_poly_multres = (uint8_t)is_multres;
  g->sj_ccall_poly_flag = 1;
  return 1;
}
#endif

/* -- Host-registered direct-to-native C++ intrinsic recorder ------------- */

/* Zero-allocation registry lookup for userdata metatable by C string key. */
static GCtab *sj_registry_find_mt(GCtab *reg, const char *name, uint8_t len)
{
  Node *node = noderef(reg->node);
  uint32_t i, hmask = reg->hmask;
  for (i = 0; i <= hmask; i++) {
    Node *n = &node[i];
    if (tvisstr(&n->key) && tvistab(&n->val)) {
      GCstr *s = strV(&n->key);
      if (s->len == (MSize)len && memcmp(strdata(s), name, len) == 0)
        return tabV(&n->val);
    }
  }
  return NULL;
}

/* Verify all compile-time and runtime pre-call preconditions on rd->argv. */
static int sj_direct_check_pre(jit_State *J, RecordFFData *rd,
                               const SJDirectEntry *de,
                               uint32_t nargs, int nwant)
{
  global_State *g = J2G(J);
  GCtab *exp_mt = NULL;
  uint32_t i;

  if (nwant < 0 || nwant > 3)
    return 0;
  if (nargs < de->min_lua_args || nargs > de->nlua_args)
    return 0;

  if (de->ud_mt_len > 0) {
    exp_mt = sj_registry_find_mt(tabV(&g->registrytv),
                                 de->ud_mt_name, de->ud_mt_len);
    if (!exp_mt)
      return 0;
  }

  for (i = 0; i < de->nnative_args; i++) {
    uint8_t kind = de->arg_kinds[i];
    uint8_t lidx = de->arg_lua_idx[i];
    TRef arg;
    TValue *av;
    if (kind == SJ_DARG_OUT3_PTR || kind == SJ_DARG_LUA_STATE)
      continue;
    if (lidx >= nargs) {
      if (kind == SJ_DARG_TRAILING_STR || kind == SJ_DARG_OPT_STR_PTR ||
          kind == SJ_DARG_OPT_UDATA_THIS ||
          kind == SJ_DARG_OPT_TAB_PTR || kind == SJ_DARG_BOOL)
        continue;
      return 0;
    }
    arg = J->base[lidx];
    av = &rd->argv[lidx];
    if (!arg)
      return 0;
    switch (kind) {
    case SJ_DARG_SELF_THIS:
    case SJ_DARG_OPT_UDATA_THIS: {
      GCudata *ud;
      const char *pay;
      if (kind == SJ_DARG_OPT_UDATA_THIS && tref_isnil(arg) && tvisnil(av))
        break;
      if (!tref_isudata(arg) || !tvisudata(av))
        return 0;
      ud = udataV(av);
      if (tabref(ud->metatable) != exp_mt)
        return 0;
      if (ud->len < de->min_ud_len)
        return 0;
      pay = (const char *)uddata(ud);
      if (de->expected_tag &&
          *(void *const *)(pay + de->tag_ofs) != de->expected_tag)
        return 0;
      if (*(void *const *)(pay + de->this_ofs) == NULL)
        return 0;
      break;
    }
    case SJ_DARG_NUM:
    case SJ_DARG_INT32:
      if (!tref_isnumber(arg))
        return 0;
      break;
    case SJ_DARG_BOOL:
      break;
    case SJ_DARG_STRICT_BOOL:
      if (!tref_isbool(arg))
        return 0;
      break;
    case SJ_DARG_STR_PTR:
    case SJ_DARG_TRAILING_STR:
    case SJ_DARG_STR_LEN:
      if (!tref_isstr(arg))
        return 0;
      break;
    case SJ_DARG_OPT_STR_PTR:
      if (!tref_isnil(arg) && !tref_isstr(arg))
        return 0;
      break;
    case SJ_DARG_TAB_PTR:
      if (!tref_istab(arg) || !tvistab(av))
        return 0;
      break;
    case SJ_DARG_OPT_TAB_PTR:
      if (tref_isnil(arg) || tref_isfalse(arg))
        break;
      if (!tref_istab(arg) || !tvistab(av))
        return 0;
      break;
    case SJ_DARG_STR_HASH:
      if (!tref_isstr(arg) || !tref_isk(arg) || !de->str_hash_fn)
        return 0;
      break;
    case SJ_DARG_NUM_OR_STRHASH:
      if (tref_isstr(arg)) {
        if (!tref_isk(arg) || !de->str_hash_fn)
          return 0;
      } else if (!tref_isnumber(arg)) {
        return 0;
      }
      break;
    default:
      return 0;
    }
  }
  return 1;
}

static LJ_AINLINE TRef sj_record_num_i32(jit_State *J, TRef tr)
{
  if (tref_isinteger(tr))
    return tr;
#if LJ_64
  tr = emitir(IRT(IR_CONV, IRT_I64), tr,
              (IRT_I64 << IRCONV_DSH) | IRT_NUM | IRCONV_ANY);
  return emitir(IRTI(IR_CONV), tr,
                (IRT_INT << IRCONV_DSH) | IRT_I64 | IRCONV_NONE);
#else
  return emitir(IRTI(IR_CONV), tr, IRCONV_INT_NUM | IRCONV_ANY);
#endif
}

/* Emit direct IR_CALLXS inside LJ_POST_CCALL. Returns 1 if emitted, 0 to fall back. */
static int sj_record_direct_ccall(jit_State *J, const SJDirectEntry *de)
{
  global_State *g = J2G(J);
  BCReg cbase = J->sj_ccall_cbase;
  uint32_t nwant = (uint32_t)J->sj_ccall_nwant;
  GCtab *exp_mt = NULL;
  TRef nargs_tr[SJ_DIRECT_MAX_NATIVE_ARGS];
  TRef args_tr, fn_tr, res;
  IRType ret_irt;
  int got_code = 0;
  uint32_t i;

  /* 1. Validate return values & registry MT BEFORE emitting any IR. */
  if (J->sj_ccall_nwant < 0) {
    /* A unary predicate tail call uses the VM's multiple-result protocol.
    ** Only specialize an observed single result returning to the exact
    ** paired RETM. Other continuations keep the dynamic result count. */
    if (J->L->top != J->L->base + cbase + 1 ||
        bc_op(J->pc[-1]) != BC_CALLT || bc_op(*J->pc) != BC_RETM ||
        bc_a(*J->pc) != cbase || bc_d(*J->pc) != 0 ||
        de->ret_kind != SJ_DRET_BOOL || !(de->flags & SJ_DCALL_PURE_READ))
      return 0;
    nwant = 1;
  }
  if (nwant > 3)
    return 0;
  if (de->ud_mt_len > 0) {
    exp_mt = sj_registry_find_mt(tabV(&g->registrytv),
                                 de->ud_mt_name, de->ud_mt_len);
    if (!exp_mt)
      return 0;
  }

  switch (de->ret_kind) {
  case SJ_DRET_VOID:
    for (i = 0; i < nwant; i++) {
      if (!tvisnil(&J->L->base[cbase + i]))
        return 0;
    }
    break;
  case SJ_DRET_NUM:
    if (nwant >= 1) {
      if (!tvisnumber(&J->L->base[cbase]))
        return 0;
      for (i = 1; i < nwant; i++) {
        if (!tvisnil(&J->L->base[cbase + i]))
          return 0;
      }
    }
    break;
  case SJ_DRET_OPT_NUM:
    if (nwant >= 1) {
      TValue *r0 = &J->L->base[cbase];
      if (tvisnumber(r0)) got_code = 1;
      else if (tvisnil(r0)) got_code = 0;
      else return 0;
      for (i = 1; i < nwant; i++) {
        if (!tvisnil(&J->L->base[cbase + i]))
          return 0;
      }
    }
    break;
  case SJ_DRET_BOOL:
    if (nwant >= 1) {
      TValue *r0 = &J->L->base[cbase];
      if (!tvisbool(r0))
        return 0;
      got_code = tvistrue(r0) ? 1 : 0;
      for (i = 1; i < nwant; i++) {
        if (!tvisnil(&J->L->base[cbase + i]))
          return 0;
      }
    }
    break;
  case SJ_DRET_OPT_BOOL:
    if (nwant >= 1) {
      TValue *r0 = &J->L->base[cbase];
      if (tvistrue(r0)) got_code = 1;
      else if (tvisfalse(r0)) got_code = 0;
      else if (tvisnil(r0)) got_code = 2;
      else return 0;
      for (i = 1; i < nwant; i++) {
        if (!tvisnil(&J->L->base[cbase + i]))
          return 0;
      }
    }
    break;
  case SJ_DRET_NUM3:
    for (i = 0; i < nwant; i++) {
      if (!tvisnumber(&J->L->base[cbase + i]))
        return 0;
    }
    break;
  case SJ_DRET_NUM2:
    for (i = 0; i < nwant; i++) {
      if (i < 2) {
        if (!tvisnumber(&J->L->base[cbase + i]))
          return 0;
      } else if (!tvisnil(&J->L->base[cbase + i])) {
        return 0;
      }
    }
    break;
  case SJ_DRET_UDATA:
    if (nwant >= 1) {
      if (!tvisudata(&J->L->base[cbase]))
        return 0;
      for (i = 1; i < nwant; i++) {
        if (!tvisnil(&J->L->base[cbase + i]))
          return 0;
      }
    }
    break;
  case SJ_DRET_TAB:
    if (nwant >= 1) {
      if (!tvistab(&J->L->base[cbase]))
        return 0;
      for (i = 1; i < nwant; i++) {
        if (!tvisnil(&J->L->base[cbase + i]))
          return 0;
      }
    }
    break;
  default:
    return 0;
  }

  /* A userdata can retain its old metatable after a registry write.
  ** Guard the current binding as well as the userdata before calling native
  ** code. HREF handles relocation and the GC constants keep both keys live. */
  {
    TRef generation = emitir(IRT(IR_XLOAD, IRT_INT),
        lj_ir_kptr(J, (void *)&de->generation), IRXLOAD_VOLATILE);
    emitir(IRTGI(IR_EQ), generation, lj_ir_kint(J, (int32_t)de->generation));
  }
  if (exp_mt) {
    GCstr *key = lj_str_new(J->L, de->ud_mt_name, de->ud_mt_len);
    TRef reg = lj_ir_ktab(J, tabV(&g->registrytv));
    TRef actual = emitir(IRT(IR_XLOAD, IRT_I64),
        lj_ir_kptr(J, &g->registrytv), IRXLOAD_VOLATILE);
    TRef href, mt;
    emitir(IRTG(IR_EQ, IRT_I64), actual, lj_ir_kint64(J, g->registrytv.u64));
    href = emitir(IRT(IR_HREF, IRT_PGC), reg, lj_ir_kstr(J, key));
    mt = emitir(IRTG(IR_HLOAD, IRT_TAB), href, 0);
    emitir(IRTG(IR_EQ, IRT_TAB), mt, lj_ir_ktab(J, exp_mt));
  }

  /* 2. Emit pre-call argument guards & unbox native arguments (pre-call snap active). */
  for (i = 0; i < de->nnative_args; i++) {
    uint8_t kind = de->arg_kinds[i];
    uint8_t lidx = de->arg_lua_idx[i];
    TRef tr = (kind == SJ_DARG_OUT3_PTR || kind == SJ_DARG_LUA_STATE)
                ? 0
                : (lidx < J->sj_ccall_nargs ? J->sj_ccall_args[lidx] : TREF_NIL);
    if (kind != SJ_DARG_OUT3_PTR && kind != SJ_DARG_LUA_STATE) {
      lj_assertJ(tr != 0, "unloaded slot in sj_record_direct_ccall");
      if (LJ_UNLIKELY(!tr))
        return 0;
    }

    switch (kind) {
    case SJ_DARG_SELF_THIS:
    case SJ_DARG_OPT_UDATA_THIS: {
      TRef mt_tr, this_addr, this_tr;
      if (kind == SJ_DARG_OPT_UDATA_THIS && tref_isnil(tr)) {
        nargs_tr[i] = lj_ir_knull(J, IRT_PTR);
        break;
      }
      mt_tr = emitir(IRT(IR_FLOAD, IRT_TAB), tr, IRFL_UDATA_META);
      emitir(IRTG(IR_EQ, IRT_TAB), mt_tr,
             lj_ir_kgc(J, obj2gco(exp_mt), IRT_TAB));
      if (de->min_ud_len > 0) {
        TRef len_tr = emitir(IRT(IR_FLOAD, IRT_U32), tr, IRFL_UDATA_LEN);
        emitir(IRTG(IR_UGE, IRT_U32), len_tr,
               lj_ir_kint(J, (int32_t)de->min_ud_len));
      }
      if (de->expected_tag != NULL) {
        TRef tag_addr = emitir(IRT(IR_ADD, IRT_PTR), tr,
                               lj_ir_kintp(J, (intptr_t)(sizeof(GCudata) + de->tag_ofs)));
        TRef tag_tr = emitir(IRT(IR_XLOAD, IRT_PTR), tag_addr, IRXLOAD_READONLY);
        emitir(IRTG(IR_EQ, IRT_PTR), tag_tr,
               lj_ir_kintp(J, (intptr_t)de->expected_tag));
      }
      this_addr = emitir(IRT(IR_ADD, IRT_PTR), tr,
                         lj_ir_kintp(J, (intptr_t)(sizeof(GCudata) + de->this_ofs)));
      this_tr = emitir(IRT(IR_XLOAD, IRT_PTR), this_addr, 0);
      emitir(IRTG(IR_NE, IRT_PTR), this_tr, lj_ir_kintp(J, 0));
      nargs_tr[i] = this_tr;
      break;
    }
    case SJ_DARG_NUM:
      if (tref_isinteger(tr))
        tr = emitir(IRTN(IR_CONV), tr, IRCONV_NUM_INT);
      nargs_tr[i] = tr;
      break;
    case SJ_DARG_INT32:
      nargs_tr[i] = sj_record_num_i32(J, tr);
      break;
    case SJ_DARG_BOOL:
      nargs_tr[i] = lj_ir_kint(J, (tref_isnil(tr) || tref_isfalse(tr)) ? 0 : 1);
      break;
    case SJ_DARG_STRICT_BOOL:
      nargs_tr[i] = lj_ir_kint(J, tref_istrue(tr) ? 1 : 0);
      break;
    case SJ_DARG_STR_PTR:
      /* Use IR_ADD instead of IR_STRREF so SNEW substrings preserve NUL-termination. */
      nargs_tr[i] = emitir(IRT(IR_ADD, IRT_PTR), tr,
                           lj_ir_kintp(J, (intptr_t)sizeof(GCstr)));
      break;
    case SJ_DARG_STR_LEN:
      nargs_tr[i] = emitir(IRTI(IR_FLOAD), tr, IRFL_STR_LEN);
      break;
    case SJ_DARG_STR_HASH: {
      GCstr *s = ir_kstr(IR(tref_ref(tr)));
      uint32_t h = de->str_hash_fn(strdata(s), s->len);
      nargs_tr[i] = lj_ir_kint(J, (int32_t)h);
      break;
    }
    case SJ_DARG_NUM_OR_STRHASH:
      if (tref_isstr(tr)) {
        GCstr *s = ir_kstr(IR(tref_ref(tr)));
        uint32_t h = de->str_hash_fn(strdata(s), s->len);
        nargs_tr[i] = lj_ir_kint(J, (int32_t)h);
      } else if (tref_isinteger(tr)) {
        nargs_tr[i] = tr;
      } else {
#if LJ_64
        nargs_tr[i] = emitir(IRT(IR_CONV, IRT_I64), tr,
                             (IRT_I64 << IRCONV_DSH) | IRT_NUM | IRCONV_ANY);
#else
        nargs_tr[i] = emitir(IRTI(IR_CONV), tr, IRCONV_INT_NUM|IRCONV_ANY);
#endif
      }
      break;
    case SJ_DARG_OUT3_PTR:
      nargs_tr[i] = lj_ir_kptr(J, &g->sj_ccall_raw[0]);
      break;
    case SJ_DARG_LUA_STATE:
      nargs_tr[i] = lj_ir_ggfload(J, IRT_PGC, GG_OFS(g.cur_L));
      break;
    case SJ_DARG_TRAILING_STR:
    case SJ_DARG_OPT_STR_PTR:
      if (tref_isnil(tr))
        nargs_tr[i] = lj_ir_knull(J, IRT_PTR);
      else
        nargs_tr[i] = emitir(IRT(IR_ADD, IRT_PTR), tr,
                             lj_ir_kintp(J, (intptr_t)sizeof(GCstr)));
      break;
    case SJ_DARG_TAB_PTR:
      nargs_tr[i] = tr;
      break;
    case SJ_DARG_OPT_TAB_PTR:
      if (tref_isnil(tr) || tref_isfalse(tr))
        nargs_tr[i] = lj_ir_knull(J, IRT_PTR);
      else
        nargs_tr[i] = tr;
      break;
    default:
      return 0;
    }
  }

  /* 3. Build IR_CARG arg tree and emit IR_CALLXS. */
  args_tr = TREF_NIL;
  if (de->nnative_args > 0) {
    args_tr = nargs_tr[0];
    for (i = 1; i < de->nnative_args; i++)
      args_tr = emitir(IRT(IR_CARG, IRT_NIL), args_tr, nargs_tr[i]);
  }

#if LJ_64
  fn_tr = lj_ir_kint64(J, u64ptr(de->native_fn));
#else
  fn_tr = lj_ir_kptr(J, de->native_fn);
#endif
  ret_irt = (de->ret_kind == SJ_DRET_NUM) ? IRT_NUM :
            (de->ret_kind == SJ_DRET_UDATA ? IRT_UDATA :
            (de->ret_kind == SJ_DRET_TAB ? IRT_TAB : IRT_INT));

  {
    uint32_t xs_meta = SJ_CALLXS_SENTINEL;
    int mutates_lua = ((de->ret_kind == SJ_DRET_UDATA ||
                        de->ret_kind == SJ_DRET_TAB) &&
                       !(de->flags & SJ_DCALL_NO_TAB_MUT));
    int mutates_out3 = 0;
    int gpr_only = (ret_irt != IRT_NUM && ret_irt != IRT_FLOAT);
    for (i = 0; i < de->nnative_args; i++) {
      uint8_t ak = de->arg_kinds[i];
      IRType at = tref_type(nargs_tr[i]);
      if (at == IRT_NUM || at == IRT_FLOAT)
        gpr_only = 0;
      if (ak == SJ_DARG_OUT3_PTR)
        mutates_out3 = 1;
      if (ak == SJ_DARG_TAB_PTR ||
          ((ak == SJ_DARG_OPT_TAB_PTR || ak == SJ_DARG_LUA_STATE) &&
           !(de->flags & SJ_DCALL_NO_TAB_MUT)))
        mutates_lua = 1;
    }
    if ((de->flags & SJ_DCALL_NOFPRCLOBBER) && gpr_only)
      xs_meta |= CCI_NOFPRCLOBBER;
    if (mutates_lua)
      xs_meta |= SJ_CALLXS_MUT_LUA | SJ_CALLXS_MUT_XMEM;
    else if (!(de->flags & SJ_DCALL_PURE_READ))
      xs_meta |= SJ_CALLXS_MUT_XMEM;
    if (mutates_out3)
      xs_meta |= SJ_CALLXS_MUT_OUT3;
    fn_tr = emitir(IRT(IR_CARG, IRT_NIL), fn_tr,
                   lj_ir_kint(J, (int32_t)xs_meta));
  }

  res = emitir(IRT(IR_CALLXS, ret_irt), args_tr, fn_tr);

  /* 4. Pre-pop fallibility guard (< 0 or NULL deopts cleanly to BC_FUNCC, zero double-exec). */
  if (de->ret_kind == SJ_DRET_UDATA)
    emitir(IRTG(IR_NE, IRT_UDATA), res, lj_ir_knull(J, IRT_UDATA));
  else if (de->ret_kind == SJ_DRET_TAB)
    emitir(IRTG(IR_NE, IRT_TAB), res, lj_ir_knull(J, IRT_TAB));
  else if (de->ret_kind != SJ_DRET_NUM)
    emitir(IRTGI(IR_GE), res, lj_ir_kint(J, 0));

  /* 5. Pop C frame back to Lua caller at retpc. */
  {
    BCReg old_nslots = J->baseslot + J->maxslot;
    BCReg new_nslots;
    if (J->baseslot + (BCReg)J->sj_ccall_nargs > old_nslots)
      old_nslots = J->baseslot + (BCReg)J->sj_ccall_nargs;
    J->framedepth--;
    while (J->sj_tc_rec_len > 0 && J->sj_tc_rec_slot[J->sj_tc_rec_len - 1] >= J->baseslot)
      J->sj_tc_rec_len--;
    J->baseslot -= cbase + 1 + LJ_FR2;
    J->base -= cbase + 1 + LJ_FR2;
    for (i = 0; i < nwant; i++)
      J->base[cbase + i] = TREF_NIL;
    if (nwant == 0)
      J->base[cbase] = 0;
#if LJ_FR2
    if (nwant <= 1)
      J->base[cbase + 1] = 0;
#endif
    J->maxslot = cbase + (BCReg)nwant;
    new_nslots = J->baseslot + J->maxslot;
    if (old_nslots > new_nslots)
      memset(&J->slot[new_nslots], 0, (old_nslots - new_nslots) * sizeof(TRef));
  }

  /* 6. Post-pop hot side-traceable result guards & result TRefs. */
  switch (de->ret_kind) {
  case SJ_DRET_VOID:
    break;
  case SJ_DRET_NUM:
    if (nwant >= 1)
      J->base[cbase] = res;
    break;
  case SJ_DRET_OPT_NUM:
    if (nwant >= 1) {
      if (got_code == 1) {
        /* Expected number: alternate runtime res==0 exits hot with nil. */
        J->base[cbase] = TREF_NIL;
        J->mergesnap = 0;
        lj_snap_add(J);
        emitir(IRTGI(IR_NE), res, lj_ir_kint(J, 0));
        J->base[cbase] = emitir(IRT(IR_XLOAD, IRT_NUM),
                                lj_ir_kptr(J, &g->sj_ccall_raw[0]), 0);
      } else {
        /* Expected nil: alternate runtime res!=0 exits hot with loaded double. */
        TRef num_tr = emitir(IRT(IR_XLOAD, IRT_NUM),
                             lj_ir_kptr(J, &g->sj_ccall_raw[0]), 0);
        J->base[cbase] = num_tr;
        J->mergesnap = 0;
        lj_snap_add(J);
        emitir(IRTGI(IR_EQ), res, lj_ir_kint(J, 0));
        J->base[cbase] = TREF_NIL;
      }
    }
    break;
  case SJ_DRET_BOOL:
    if (nwant >= 1) {
      J->base[cbase] = got_code ? TREF_FALSE : TREF_TRUE;
      J->mergesnap = 0;
      lj_snap_add(J);
      emitir(IRTGI(got_code ? IR_NE : IR_EQ), res, lj_ir_kint(J, 0));
      J->base[cbase] = got_code ? TREF_TRUE : TREF_FALSE;
    }
    break;
  case SJ_DRET_OPT_BOOL:
    if (nwant >= 1) {
      int alt1, alt2;
      TRef alt1_tr, alt2_tr, got_tr;
      if (got_code == 1) {
        got_tr = TREF_TRUE;  alt1 = 0; alt1_tr = TREF_FALSE; alt2 = 2; alt2_tr = TREF_NIL;
      } else if (got_code == 0) {
        got_tr = TREF_FALSE; alt1 = 1; alt1_tr = TREF_TRUE;  alt2 = 2; alt2_tr = TREF_NIL;
      } else {
        got_tr = TREF_NIL;   alt1 = 0; alt1_tr = TREF_FALSE; alt2 = 1; alt2_tr = TREF_TRUE;
      }
      J->base[cbase] = alt1_tr;
      J->mergesnap = 0;
      lj_snap_add(J);
      emitir(IRTGI(IR_NE), res, lj_ir_kint(J, alt1));
      J->base[cbase] = alt2_tr;
      J->mergesnap = 0;
      lj_snap_add(J);
      emitir(IRTGI(IR_EQ), res, lj_ir_kint(J, got_code));
      J->base[cbase] = got_tr;
      UNUSED(alt2);
    }
    break;
  case SJ_DRET_NUM3:
    for (i = 0; i < nwant; i++) {
      TRef ptr = lj_ir_kptr(J, &g->sj_ccall_raw[i]);
      J->base[cbase + i] = emitir(IRT(IR_XLOAD, IRT_NUM), ptr, 0);
    }
    break;
  case SJ_DRET_NUM2:
    for (i = 0; i < nwant; i++) {
      if (i < 2) {
        TRef ptr = lj_ir_kptr(J, &g->sj_ccall_raw[i]);
        J->base[cbase + i] = emitir(IRT(IR_XLOAD, IRT_NUM), ptr, 0);
      } else {
        J->base[cbase + i] = TREF_NIL;
      }
    }
    break;
  case SJ_DRET_UDATA:
  case SJ_DRET_TAB:
    if (nwant >= 1)
      J->base[cbase] = res;
    break;
  }

  /* Trigger Snapshot C with final result TRefs before recording retpc. */
  J->needsnap = 1;
  return 1;
}

static void LJ_FASTCALL recff_c(jit_State *J, RecordFFData *rd)
{
  global_State *g = J2G(J);
  TValue *frame = J->L->base - 1;
  const BCIns *retpc;
  BCIns callins;
  BCOp op;
  BCReg cbase;
  int nwant;
  SJCCallEntry *e;
  const SJDirectEntry *de;
  uint32_t i, nargs = J->maxslot;

  J->sj_direct_match = NULL;

  if (J->framedepth <= 0 || !frame_islua(frame))
    goto fallback;
  if (nargs > SJ_CCALL_MAXARGS)
    goto fallback;
  retpc = frame_pc(frame);
  callins = retpc[-1];
  op = bc_op(callins);
  if (op != BC_CALL && op != BC_CALLM && op != BC_CALLT && op != BC_CALLMT)
    goto fallback;
  cbase = bc_a(callins);
  if (J->baseslot < cbase + 2*(1 + LJ_FR2))
    goto fallback;
  if (op == BC_CALLT || op == BC_CALLMT || bc_b(callins) == 0) {
    nwant = -1;
  } else {
    nwant = (int)bc_b(callins) - 1;
    if (nwant > SJ_CCALL_MAXRES)
      goto fallback;
  }
  e = sj_ccall_lookup(J, J->fn, 1);
  if (!e || (e->flags & SJ_CCALL_BLACKLIST))
    goto fallback;

  /* Check for host-registered direct-to-native C++ intrinsic match.
  ** Never fall through from a registered Direct-Bridge entry (whether on
  ** side-trace entry or pre-check guard rejection) to unguarded sj_jit_ccall! */
  de = sj_direct_lookup(g, J->fn);
  if (de) {
    int expected;
    if (J->parent != 0 && J->cur.nsnap == 1)
      goto fallback;
    expected = nwant;
    if (op == BC_CALLT && nargs == 1 && de->nlua_args == 1 &&
        de->nnative_args == 1 && de->arg_kinds[0] == SJ_DARG_SELF_THIS &&
        de->ret_kind == SJ_DRET_BOOL && (de->flags & SJ_DCALL_PURE_READ))
      expected = 1;
    if (!sj_direct_check_pre(J, rd, de, nargs, expected))
      goto fallback;
    J->sj_direct_match = de;
  }

  /* Take pre-call snapshot at BC_FUNCC (re-executes cleanly if stack tight or throw). */
  J->mergesnap = 0;
  lj_snap_add(J);

  /* Save call metadata and let interpreter execute fn->c.f(L) once. */
  J->sj_ccall_fn = J->fn;
  J->sj_ccall_fn_tr = lj_ir_kfunc(J, J->fn);
  J->sj_ccall_caller_pt = funcproto(frame_func(frame - (cbase + 1 + LJ_FR2)));
  J->sj_ccall_retpc = retpc;
  J->sj_ccall_caller_lbase = frame_prevl(frame) + 1;
  J->sj_ccall_nargs = (uint8_t)nargs;
  J->sj_ccall_nwant = (int8_t)nwant;
  J->sj_ccall_cbase = (uint8_t)cbase;
  for (i = 0; i < nargs; i++)
    J->sj_ccall_args[i] = J->base[i];

  g->sj_active_ccall_fn = J->fn;
  g->sj_ccall_reentered = 0;
  g->sj_recording_ccall = 1;
  J->postproc = LJ_POST_CCALL;
  rd->nres = -1;
  return;

fallback:
  recff_nyi(J, rd);
}

#if SJ_HAS_MJIT
/* Record-time structural leaf proof for Tier-2 -> Tier-1 bridging at
** J->framedepth >= 2 (when intermediate inlined frames are not materialized
** on L->stack). Only pure call-free, metamethod-free, runtime-error-free
** protos may bridge at depth >= 2; J->framedepth == 1 stays unrestricted. */
static int sj_proto_is_deep_safe(GCproto *pt)
{
  if (LJ_UNLIKELY(!(pt->sj_mjit_flags & SJ_MJIT_F_DEEP_CHK))) {
    const BCIns *bc = proto_bc(pt);
    MSize i, sz = pt->sizebc;
    int safe = 1;
    pt->sj_mjit_flags |= (uint16_t)SJ_MJIT_F_DEEP_CHK;
    for (i = 0; i < sz; i++) {
      switch (bc_op(bc[i])) {
      case BC_ISEQS: case BC_ISNES:
      case BC_ISEQN: case BC_ISNEN:
      case BC_ISEQP: case BC_ISNEP:
      case BC_ISTC: case BC_ISFC: case BC_IST: case BC_ISF:
      case BC_MOV: case BC_NOT:
      case BC_KSTR: case BC_KSHORT: case BC_KNUM: case BC_KPRI: case BC_KNIL:
      case BC_KEXT0: case BC_KEXT1: case BC_KEXT2: case BC_KEXT3:
      case BC_KEXT4: case BC_KEXT5: case BC_KEXT6: case BC_KEXT7:
      case BC_KEXT8: case BC_KEXT9: case BC_KEXT10: case BC_KEXT11:
      case BC_KEXT12: case BC_KEXT13: case BC_KEXT14: case BC_KEXT15:
      case BC_KEXT16: case BC_KEXT17: case BC_KEXT18: case BC_KEXT19:
      case BC_KEXT20: case BC_KEXT21: case BC_KEXT22: case BC_KEXT23:
      case BC_KEXT24: case BC_KEXT25: case BC_KEXT26: case BC_KEXT27:
      case BC_KEXT28: case BC_KEXT29: case BC_KEXT30: case BC_KEXT31:
      case BC_UGET: case BC_USETV: case BC_USETS: case BC_USETN: case BC_USETP:
      case BC_UCLO: case BC_FNEW:
      case BC_TNEW: case BC_TDUP:
      case BC_JMP: case BC_LOOP: case BC_ILOOP: case BC_JLOOP:
      case BC_RET: case BC_RET0: case BC_RET1: case BC_RETM:
      case BC_FUNCF: case BC_IFUNCF: case BC_JFUNCF:
        break;
      default:
        safe = 0;
        break;
      }
      if (!safe) break;
    }
    if (safe)
      pt->sj_mjit_flags |= (uint16_t)SJ_MJIT_F_DEEP_SAFE;
  }
  return (pt->sj_mjit_flags & SJ_MJIT_F_DEEP_SAFE) != 0;
}
#endif

/* Tier-2 -> Tier-1 Native Call Bridge recorder for PROTO_NOJIT / BC_IFUNCF /
** BC_FNEW-NYI fixed-arg Lua callees. Returns 1 if bridged (sets LJ_POST_MJITCALL),
** or 0 to fall back cleanly to normal abort. */
int lj_ffrecord_mjitcall(jit_State *J)
{
#if SJ_HAS_MJIT
  global_State *g = J2G(J);
  TValue *frame = J->L->base - 1;
  GCproto *pt = J->pt;
  const BCIns *retpc;
  BCIns callins;
  BCOp op;
  BCReg cbase;
  int nwant;
  uint32_t i, nargs = J->maxslot;
  TRef fn_tr;
  GCobj *ou;

  if (!J->pc || (bc_op(*J->pc) != BC_IFUNCF && bc_op(*J->pc) != BC_FUNCF))
    return 0;
  if (!g->sj_mjit_enabled || !pt || !isluafunc(J->fn)) return 0;
  if ((g->hookmask & (LUA_MASKCALL|LUA_MASKRET|LUA_MASKLINE|LUA_MASKCOUNT))) return 0;
  if ((pt->flags & PROTO_VARARG) ||
      (pt->sj_mjit_flags & (SJ_MJIT_F_NO_BRIDGE | SJ_MJIT_F_DISABLED | SJ_MJIT_F_FAILED)))
    return 0;
  if (J->framedepth <= 0 || !frame_islua(frame)) return 0;
  if (J->framedepth >= 2) {
    cTValue *f = frame;
    TValue *root_frame = J->L->base - J->baseslot + LJ_FR2;
    if (!sj_proto_is_deep_safe(pt)) return 0;
    while (f > root_frame) {
      if (frame_ispcall(f)) return 0;
      f = frame_prev(f);
    }
  }
  if (nargs > SJ_CCALL_MAXARGS) return 0;
  retpc = frame_pc(frame);
  callins = retpc[-1];
  op = bc_op(callins);
  if (op != BC_CALL && op != BC_CALLM) return 0;
  cbase = bc_a(callins);
  if (J->baseslot < cbase + 2*(1 + LJ_FR2)) return 0;
  if (bc_b(callins) == 0) {
    nwant = -1;
  } else {
    nwant = (int)bc_b(callins) - 1;
    if (nwant > SJ_CCALL_MAXRES) return 0;
  }

  /* Capture live callee closure TRef (never bake a stale kfunc for PROTO_CLC_POLY). */
  fn_tr = J->base[-1 - LJ_FR2] & ~(TRef)TREF_FRAME;
  if (!fn_tr || !tref_isfunc(fn_tr)) return 0;

  /* Reject bridging if any real (non-preclosed) open upvalue aliases a live
  ** trace slot (>= REF_BASE). Do NOT blacklist SJ_MJIT_F_NO_BRIDGE because
  ** open-upvalue aliasing is caller-context-specific. */
  {
    TValue *root_base = J->L->base - J->baseslot;
    TValue *trace_base = root_base + 1 + LJ_FR2;
    ou = gcref(J->L->openupval);
    while (ou != NULL) {
      TValue *uvp = uvval(gco2uv(ou));
      if (uvp < trace_base) break;
      if (uvp >= root_base && uvp < root_base + 256) {
        uint32_t aslot = (uint32_t)(uvp - root_base);
        if (J->sj_preclosed_uv[aslot >> 5] & (1u << (aslot & 31))) {
          ou = gcref(gco2uv(ou)->nextgc);
          continue;
        }
      }
      return 0;
    }
  }

  /* Ensure callee is compiled in Tier-1 (takes ~3 us on first bridge). */
  if (!pt->sj_mjit_entry) {
    if (!lj_mjit_compile(J->L, pt))
      return 0;
  }

  J->sj_direct_match = NULL;

  /* Ensure all argument slots are loaded on BC_FUNCF/BC_IFUNCF side traces
  ** (snapshot_slots() omits unmodified non-inherited SLOADs). */
  for (i = 0; i < nargs; i++)
    if (!J->base[i]) (void)lj_record_sload(J, (int32_t)i);

  /* Take pre-call snapshot at BC_FUNCF/BC_IFUNCF (re-executes cleanly if stack tight/yield). */
  J->mergesnap = 0;
  lj_snap_add(J);

  /* Runtime open-upvalue guard: ensure no open upvalue aliases >= REF_BASE
  ** before crossing into Tier-1. Guard failure exits cleanly to the pre-call snapshot. */
  {
    TRef trl = emitir(IRT(IR_LREF, IRT_THREAD), 0, 0);
    TRef trou = emitir(IRT(IR_FLOAD, IRT_PGC), trl, IRFL_THREAD_OPENUPVAL);
    if (ou == NULL) {
      emitir(IRTG(IR_EQ, IRT_PGC), trou, lj_ir_knull(J, IRT_PGC));
    } else {
      TRef uv_v;
      emitir(IRTG(IR_NE, IRT_PGC), trou, lj_ir_knull(J, IRT_PGC));
      uv_v = emitir(IRT(IR_FLOAD, IRT_PGC), trou, IRFL_UV_V);
      emitir(IRTG(IR_ULT, IRT_PGC), uv_v, REF_BASE);
    }
  }

  /* Save call metadata and pause recording until callee returns to retpc. */
  J->sj_ccall_fn = J->fn;
  J->sj_ccall_fn_tr = fn_tr;
  J->sj_ccall_caller_pt = funcproto(frame_func(frame - (cbase + 1 + LJ_FR2)));
  J->sj_ccall_retpc = retpc;
  J->sj_ccall_caller_lbase = frame_prevl(frame) + 1;
  J->sj_mjit_caller_ofs = (char *)(frame_prevl(frame) + 1) - (char *)tvref(J->L->stack);
  J->sj_mjit_bridge_steps = 0;
  J->sj_ccall_nargs = (uint8_t)nargs;
  J->sj_ccall_nwant = (int8_t)nwant;
  J->sj_ccall_cbase = (uint8_t)cbase;
  for (i = 0; i < nargs; i++)
    J->sj_ccall_args[i] = J->base[i];

  g->sj_active_ccall_fn = J->fn;
  g->sj_ccall_reentered = 0;
  g->sj_recording_ccall = 1;
  J->postproc = LJ_POST_MJITCALL;
  return 1;
#else
  UNUSED(J);
  return 0;
#endif
}

void lj_ffrecord_post_ccall(jit_State *J)
{
  global_State *g = J2G(J);
  GCfunc *fn = J->sj_ccall_fn;
  const SJDirectEntry *de = (const SJDirectEntry *)J->sj_direct_match;
  uint32_t nargs = J->sj_ccall_nargs;
  BCReg cbase = J->sj_ccall_cbase;
  uint32_t is_multres = (J->sj_ccall_nwant < 0) ? 1u : 0u;
  uint32_t nwant, i, safe_ofs, meta, type_sig, arg_sig, has_alt = 0, alt_irt = 0;
  IRType rtypes[SJ_CCALL_MAXRES];
  TRef saved_fn_tr = J->sj_ccall_fn_tr;
  TRef fn_tr, status;

  J->sj_ccall_fn_tr = 0;
  J->sj_direct_match = NULL;
  g->sj_recording_ccall = 0;

  /* Verify fn->c.f(L) returned directly to retpc without re-entering Lua,
  ** growing the stack, yielding, or triggering GC/hooks.
  */
  if (g->sj_ccall_reentered ||
      J->pc != J->sj_ccall_retpc ||
      J->L->base != J->sj_ccall_caller_lbase ||
      J->pt != J->sj_ccall_caller_pt) {
    sj_ccall_blacklist(J->L, fn);
    lj_trace_err(J, LJ_TRERR_NYIFFU);
  }

  /* Emit direct native IR_CALLXS if matched and return values conform.
  ** Never fall through from a registered Direct-Bridge entry to sj_jit_ccall! */
  if (de) {
    if (sj_record_direct_ccall(J, de))
      return;
    lj_trace_err(J, LJ_TRERR_NYIFFU);
  }

  if (is_multres) {
    ptrdiff_t got = J->L->top - (J->L->base + cbase);
    if (got < 0 || got > SJ_CCALL_MAXRES)
      lj_trace_err(J, LJ_TRERR_NYIFFU);
    nwant = (uint32_t)got;
  } else {
    nwant = (uint32_t)J->sj_ccall_nwant;
  }

  /* Inspect actual returned types from the interpreter execution. */
  type_sig = 0;
  for (i = 0; i < nwant; i++) {
    IRType t = itype2irt(&J->L->base[cbase + i]);
    if (!sj_irt_is_ccall_supported(t))
      lj_trace_err(J, LJ_TRERR_NYIFFU);
    rtypes[i] = t;
    type_sig |= ((uint32_t)t & 0xfu) << (i * 4);
  }

  /* Single-result alternate fast side-exit (true<->false or obj->nil). */
  if (nwant == 1) {
    if (rtypes[0] == IRT_TRUE) {
      has_alt = 1; alt_irt = IRT_FALSE;
    } else if (rtypes[0] == IRT_FALSE) {
      has_alt = 1; alt_irt = IRT_TRUE;
    } else if (rtypes[0] != IRT_NIL) {
      has_alt = 1; alt_irt = IRT_NIL;
    }
    if (has_alt)
      type_sig |= (alt_irt & SJ_CCALL_TYPESIG_IRT_MASK) <<
                  SJ_CCALL_TYPESIG_ALT_SHIFT;
  }

  /* Safe Lua stack offset above all trace-live slots, caller framesize,
  ** returned-to frame (when retdepth > 0), and root framesize.
  */
  safe_ofs = (uint32_t)(J->baseslot + J->maxslot);
  if (J->sj_ccall_caller_pt) {
    uint32_t caller_bs = (uint32_t)(J->baseslot - (cbase + 1 + LJ_FR2));
    uint32_t cfsz = caller_bs + (uint32_t)J->sj_ccall_caller_pt->framesize + 4u;
    if (safe_ofs < cfsz) safe_ofs = cfsz;
  }
  if (J->sj_ret_pt) {
    uint32_t rfsz = (uint32_t)J->sj_ret_pt->framesize + 4u;
    if (safe_ofs < rfsz) safe_ofs = rfsz;
  }
  if (gcref(J->cur.startpt)) {
    uint32_t fsz = (uint32_t)gco2pt(gcref(J->cur.startpt))->framesize + 4u;
    if (safe_ofs < fsz) safe_ofs = fsz;
  }
  safe_ofs += 4u;
  if (safe_ofs <= (uint32_t)J->sj_ccall_last_safe_ofs)
    safe_ofs = (uint32_t)J->sj_ccall_last_safe_ofs + 1u;
  if (safe_ofs >= SJ_CCALL_META_SAFEOFS_LIMIT)
    lj_trace_err(J, LJ_TRERR_STACKOV);
  J->sj_ccall_last_safe_ofs = (uint16_t)safe_ofs;

  meta = SJ_CCALL_META_PACK(nargs, nwant, cbase, is_multres, has_alt, safe_ofs);

  /* Store non-primitive arguments unboxed into g->sj_ccall_raw[] (zero TBAR/AREF!). */
  arg_sig = 0;
  for (i = 0; i < nargs; i++) {
    TRef arg = J->sj_ccall_args[i];
    IRType at;
    lj_assertJ(arg != 0, "unloaded slot (TRef==0) in sj_ccall_args[%u]", i);
    if (LJ_UNLIKELY(!arg))
      lj_trace_err(J, LJ_TRERR_NYIFFU);
    if (!LJ_DUALNUM && tref_isinteger(arg))
      arg = emitir(IRTN(IR_CONV), arg, IRCONV_NUM_INT);
    at = tref_type(arg);
    if (!sj_irt_is_ccall_supported(at))
      lj_trace_err(J, LJ_TRERR_NYIFFU);
    arg_sig |= ((uint32_t)at & 0xfu) << (i * 4);
    if (!irtype_ispri(at)) {
      TRef ptr = lj_ir_kptr(J, &g->sj_ccall_raw[i]);
      emitir(IRT(IR_XSTORE, at), ptr, arg);
    }
  }

  fn_tr = saved_fn_tr ? saved_fn_tr : lj_ir_kfunc(J, fn);
  {
    SJCcallArgSig arg_sig_full = (SJCcallArgSig)arg_sig;
#if LJ_64 && SJ_HAS_MJIT
    if (isluafunc(fn) && J->framedepth == 1 &&
        J->sj_ccall_caller_pt != NULL &&
        J->sj_ccall_retpc >= proto_bc(J->sj_ccall_caller_pt) &&
        (uintptr_t)(J->sj_ccall_retpc - proto_bc(J->sj_ccall_caller_pt)) <=
            (uintptr_t)J->sj_ccall_caller_pt->sizebc) {
      uint32_t ret_ofs = (uint32_t)(J->sj_ccall_retpc -
                                    proto_bc(J->sj_ccall_caller_pt));
      arg_sig_full |= ((uint64_t)ret_ofs << 32);
    }
#endif
    status = lj_ir_call(J, IRCALL_sj_jit_ccall, fn_tr,
                        lj_ir_kint(J, (int32_t)meta),
                        lj_ir_kint(J, (int32_t)type_sig),
                        lj_ir_kintp(J, (intptr_t)arg_sig_full));
  }

  /* Guard stack headroom BEFORE popping frame: -1 cleanly retries BC_FUNCC. */
  emitir(IRTGI(IR_NE), status, lj_ir_kint(J, -1));

  /* Pop C frame back to Lua caller at retpc. */
  {
    BCReg old_nslots = J->baseslot + J->maxslot;
    BCReg new_nslots;
    if (J->baseslot + nargs > old_nslots)
      old_nslots = J->baseslot + nargs;
    J->framedepth--;
    while (J->sj_tc_rec_len > 0 && J->sj_tc_rec_slot[J->sj_tc_rec_len - 1] >= J->baseslot)
      J->sj_tc_rec_len--;
    J->baseslot -= cbase + 1 + LJ_FR2;
    J->base -= cbase + 1 + LJ_FR2;
    for (i = 0; i < nwant; i++)
      J->base[cbase + i] = TREF_NIL;
    if (nwant == 0)
      J->base[cbase] = 0;
#if LJ_FR2
    if (nwant <= 1)
      J->base[cbase + 1] = 0;
#endif
    J->maxslot = cbase + (BCReg)nwant;
    new_nslots = J->baseslot + J->maxslot;
    if (old_nslots > new_nslots)
      memset(&J->slot[new_nslots], 0, (old_nslots - new_nslots) * sizeof(TRef));
  }

  /* Snapshot A: post-call at retpc (SNAPCOUNT_DONE — never side-traced). */
  J->mergesnap = 0;
  lj_snap_add(J);
  J->cur.snap[J->cur.nsnap - 1].count = SNAPCOUNT_DONE;

  if (has_alt) {
    /* Status 1 = unexpected type/count/reentry -> exit via Snapshot A. */
    emitir(IRTGI(IR_NE), status, lj_ir_kint(J, 1));
    /* Snapshot B: hot side-exit with TREF_PRI(alt_irt) so side traces compile! */
    J->base[cbase] = TREF_PRI(alt_irt);
    J->mergesnap = 0;
    lj_snap_add(J);
    emitir(IRTGI(IR_EQ), status, lj_ir_kint(J, 0));
  } else {
    emitir(IRTGI(IR_EQ), status, lj_ir_kint(J, 0));
  }

  /* Load verified unboxed results directly via IR_XLOAD (zero loads for pri,
  ** zero redundant runtime tag checks — sj_jit_ccall already verified type_sig).
  */
  for (i = 0; i < nwant; i++) {
    if (irtype_ispri(rtypes[i])) {
      J->base[cbase + i] = TREF_PRI(rtypes[i]);
    } else {
      TRef ptr = lj_ir_kptr(J, &g->sj_ccall_raw[i]);
      J->base[cbase + i] = emitir(IRT(IR_XLOAD, rtypes[i]), ptr, 0);
    }
  }

  /* Trigger Snapshot C with real result TRefs before recording retpc (mandatory!). */
  J->needsnap = 1;
}
#else
/* Must stop the trace for classic C functions with arbitrary side-effects. */
#define recff_c		recff_nyi
#endif
