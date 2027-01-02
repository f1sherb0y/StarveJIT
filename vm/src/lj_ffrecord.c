/*
** Fast function call recorder.
** Copyright (C) 2005-2026 Mike Pall. See Copyright Notice in luajit.h
*/

#define lj_ffrecord_c
#define LUA_CORE

#include "lj_obj.h"

#if LJ_HASJIT

#include "lj_err.h"
#include "lj_gc.h"
#include "lj_buf.h"
#include "lj_str.h"
#include "lj_tab.h"
#include "lj_frame.h"
#include "lj_bc.h"
#include "lj_ff.h"
#include "lj_ir.h"
#include "lj_jit.h"
#include "lj_ircall.h"
#include "lj_iropt.h"
#include "lj_trace.h"
#include "lj_snap.h"
#include "lj_record.h"
#include "lj_ffrecord.h"
#include "lj_crecord.h"
#include "lj_dispatch.h"
#include "lj_vm.h"
#include "lj_strscan.h"
#include "lj_strfmt.h"
#include "lj_serialize.h"
#ifdef STARVEJIT
#include "luajit.h"
#include "lj_mjit.h"
#if LJ_GC64 && LJ_LE
#define SJ_NODE_VAL_HI_OFS \
  ((int32_t)(offsetof(Node, val) + offsetof(TValue, u32.hi)))
LJ_STATIC_ASSERT(offsetof(Node, val) == 0 &&
		 sizeof(((TValue *)0)->u32.hi) == 4);
#endif
#endif

/* Some local macros to save typing. Undef'd at the end. */
#define IR(ref)			(&J->cur.ir[(ref)])

/* Pass IR on to next optimization in chain (FOLD). */
#define emitir(ot, a, b)	(lj_ir_set(J, (ot), (a), (b)), lj_opt_fold(J))

/* -- Fast function recording handlers ------------------------------------ */

/* Conventions for fast function call handlers:
**
** The argument slots start at J->base[0]. All of them are guaranteed to be
** valid and type-specialized references. J->base[J->maxslot] is set to 0
** as a sentinel. The runtime argument values start at rd->argv[0].
**
** In general fast functions should check for presence of all of their
** arguments and for the correct argument types. Some simplifications
** are allowed if the interpreter throws instead. But even if recording
** is aborted, the generated IR must be consistent (no zero-refs).
**
** The number of results in rd->nres is set to 1. Handlers that return
** a different number of results need to override it. A negative value
** prevents return processing (e.g. for pending calls).
**
** Results need to be stored starting at J->base[0]. Return processing
** moves them to the right slots later.
**
** The per-ffid auxiliary data is the value of the 2nd part of the
** LJLIB_REC() annotation. This allows handling similar functionality
** in a common handler.
*/

/* Type of handler to record a fast function. */
typedef void (LJ_FASTCALL *RecordFunc)(jit_State *J, RecordFFData *rd);

/* Get runtime value of int argument. */
static int32_t argv2int(jit_State *J, TValue *o)
{
  if (!lj_strscan_numberobjL(J->L, o))
    lj_trace_err(J, LJ_TRERR_BADTYPE);
  return numberVint(o);
}

/* Get runtime value of string argument. */
static GCstr *argv2str(jit_State *J, TValue *o)
{
  if (LJ_LIKELY(tvisstr(o))) {
    return strV(o);
  } else {
    GCstr *s;
    if (!tvisnumber(o))
      lj_trace_err(J, LJ_TRERR_BADTYPE);
    s = lj_strfmt_number(J->L, o);
    setstrV(J->L, o, s);
    return s;
  }
}

/* Return number of results wanted by caller. */
static ptrdiff_t results_wanted(jit_State *J)
{
  TValue *frame = J->L->base-1;
  if (frame_islua(frame))
    return (ptrdiff_t)bc_b(frame_pc(frame)[-1]) - 1;
  else
    return -1;
}

static TValue *rec_stop_stitch_cp(lua_State *L, lua_CFunction dummy, void *ud)
{
  jit_State *J = (jit_State *)ud;
  lj_record_stop(J, LJ_TRLINK_STITCH, 0);
  UNUSED(L); UNUSED(dummy);
  return NULL;
}

/* Trace stitching: add continuation below frame to start a new trace. */
static void recff_stitch(jit_State *J)
{
  ASMFunction cont = lj_cont_stitch;
  lua_State *L = J->L;
  TValue *base = L->base;
  BCReg nslot = J->maxslot + 1 + LJ_FR2;
  TValue *nframe = base + 1 + LJ_FR2;
  const BCIns *pc = frame_pc(base-1);
  TValue *pframe = frame_prevl(base-1);
  int errcode;

  /* Move func + args up in IR slots and insert continuation. */
#ifdef STARVEJIT
  if (J->baseslot + J->maxslot + 2 + LJ_FR2 >= LJ_MAX_JSLOTS)
    lj_trace_err(J, LJ_TRERR_STACKOV);
#endif
  lj_assertJ(J->baseslot >= 1+LJ_FR2, "bad baseslot in recff_stitch");
  lj_assertJ(J->base[-1-LJ_FR2] == 0 || tref_isfunc(J->base[-1-LJ_FR2]),
	     "non-func frame slot in recff_stitch");
  memmove(&J->base[1], &J->base[-1-LJ_FR2], sizeof(TRef)*nslot);
#if LJ_FR2
  J->base[2] = TREF_FRAME;
  J->base[-1] = lj_ir_k64(J, IR_KNUM, u64ptr(contptr(cont)));
  J->base[0] = lj_ir_k64(J, IR_KNUM, u64ptr(pc)) | TREF_CONT;
#else
  J->base[0] = lj_ir_kptr(J, contptr(cont)) | TREF_CONT;
#endif
  J->ktrace = tref_ref((J->base[-1-LJ_FR2] = lj_ir_ktrace(J)));
  J->base += 2 + LJ_FR2;
  J->baseslot += 2 + LJ_FR2;
  J->framedepth++;
#ifdef STARVEJIT
  if (J->framedepth > (int32_t)J->cur.sj_max_fdepth)
    J->cur.sj_max_fdepth = (J->framedepth > 255) ? 255 : (uint8_t)J->framedepth;
  if (J->sj_tc_rec_len > 0 &&
      J->sj_tc_rec_slot[J->sj_tc_rec_len - 1] == (uint8_t)(J->baseslot - (2 + LJ_FR2)) &&
      J->baseslot <= 255)
    J->sj_tc_rec_slot[J->sj_tc_rec_len - 1] = (uint8_t)J->baseslot;
#endif

  /* Ditto for the Lua stack. */
  memmove(&base[1], &base[-1-LJ_FR2], sizeof(TValue)*nslot);
  setframe_ftsz(nframe, ((char *)nframe - (char *)pframe) + FRAME_CONT);
  setcont(base-LJ_FR2, cont);
  setframe_pc(base, pc);
  setnilV(base-1-LJ_FR2);  /* Incorrect, but rec_check_slots() won't run anymore. */
  L->base += 2 + LJ_FR2;
  L->top += 2 + LJ_FR2;

  errcode = lj_vm_cpcall(L, NULL, J, rec_stop_stitch_cp);

  /* Undo Lua stack changes. */
  memmove(&base[-1-LJ_FR2], &base[1], sizeof(TValue)*nslot);
  setframe_pc(base-1, pc);
  L->base -= 2 + LJ_FR2;
  L->top -= 2 + LJ_FR2;

  if (errcode) {
    if (errcode == LUA_ERRRUN)
      copyTV(L, L->top-1, L->top + (1 + LJ_FR2));
    else
      setintV(L->top-1, (int32_t)LJ_TRERR_RECERR);
    lj_err_throw(L, errcode);  /* Propagate errors. */
  }
}

/* Fallback handler for fast functions that are not recorded (yet). */
static void LJ_FASTCALL recff_nyi(jit_State *J, RecordFFData *rd)
{
  if (J->cur.nins < (IRRef)J->param[JIT_P_minstitch] + REF_BASE) {
    lj_trace_err_info(J, LJ_TRERR_TRACEUV);
  } else {
    /* Can only stitch from Lua call. */
    if (J->framedepth && frame_islua(J->L->base-1)) {
      BCOp op = bc_op(*frame_pc(J->L->base-1));
      /* Stitched trace cannot start with *M op with variable # of args. */
      if (!(op == BC_CALLM || op == BC_CALLMT ||
	    op == BC_RETM || op == BC_TSETM
#ifdef STARVEJIT
	    || op == BC_FR2
#endif
	   )) {
	switch (J->fn->c.ffid) {
	case FF_error:
	case FF_debug_sethook:
	case FF_jit_flush:
	  break;  /* Don't stitch across special builtins. */
	default:
	  recff_stitch(J);  /* Use trace stitching. */
	  rd->nres = -1;
	  return;
	}
      }
    }
    /* Otherwise stop trace and return to interpreter. */
    lj_record_stop(J, LJ_TRLINK_RETURN, 0);
    rd->nres = -1;
  }
}

/* Fallback handler for unsupported variants of fast functions. */
#define recff_nyiu	recff_nyi

#include "sj_ffrecord_ccall.inc"

/* Emit BUFHDR for the global temporary buffer. */
static TRef recff_bufhdr(jit_State *J)
{
  return emitir(IRT(IR_BUFHDR, IRT_PGC),
		lj_ir_kptr(J, &J2G(J)->tmpbuf), IRBUFHDR_RESET);
}

/* Emit TMPREF. */
static TRef recff_tmpref(jit_State *J, TRef tr, int mode)
{
  if (!LJ_DUALNUM && tref_isinteger(tr))
    tr = emitir(IRTN(IR_CONV), tr, IRCONV_NUM_INT);
  return emitir(IRT(IR_TMPREF, IRT_PGC), tr, mode);
}

/* -- Base library fast functions ----------------------------------------- */

static void LJ_FASTCALL recff_assert(jit_State *J, RecordFFData *rd)
{
  /* Arguments already specialized. The interpreter throws for nil/false. */
  rd->nres = J->maxslot;  /* Pass through all arguments. */
}

static void LJ_FASTCALL recff_type(jit_State *J, RecordFFData *rd)
{
  /* Arguments already specialized. Result is a constant string. Neat, huh? */
  uint32_t t;
  if (tvisnumber(&rd->argv[0]))
    t = ~LJ_TNUMX;
  else if (LJ_64 && !LJ_GC64 && tvislightud(&rd->argv[0]))
    t = ~LJ_TLIGHTUD;
  else
    t = ~itype(&rd->argv[0]);
  J->base[0] = lj_ir_kstr(J, strV(&J->fn->c.upvalue[t]));
  UNUSED(rd);
}

static void LJ_FASTCALL recff_getmetatable(jit_State *J, RecordFFData *rd)
{
  TRef tr = J->base[0];
  if (tr) {
    RecordIndex ix;
    ix.tab = tr;
    copyTV(J->L, &ix.tabv, &rd->argv[0]);
    if (lj_record_mm_lookup(J, &ix, MM_metatable))
      J->base[0] = ix.mobj;
    else
      J->base[0] = ix.mt;
  }  /* else: Interpreter will throw. */
}

static void LJ_FASTCALL recff_setmetatable(jit_State *J, RecordFFData *rd)
{
  TRef tr = J->base[0];
  TRef mt = J->base[1];
  if (tref_istab(tr) && (tref_istab(mt) || (mt && tref_isnil(mt)))) {
    TRef fref, mtref;
    RecordIndex ix;
#if defined(STARVEJIT) && LJ_GC64
    int sj_need_mark_oop = 0;
#endif
    ix.tab = tr;
    copyTV(J->L, &ix.tabv, &rd->argv[0]);
    lj_record_mm_lookup(J, &ix, MM_metatable); /* Guard for no __metatable. */
#if defined(STARVEJIT) && LJ_GC64
    if (tref_istab(mt)) {
      GCtab *tab = tabV(&rd->argv[0]);
      GCtab *mtab = tabV(&rd->argv[1]);
      int fresh_empty = 0;
      uint32_t need_mt_flags = SJ_TAB_EVER_MT;
      if (!(mtab->sj_fb_voted & SJ_TAB_EVER_MT))
        sj_tab_mark_ever_mt(J2G(J), mtab);
      if (!J2G(J)->sj_no_shape) {
        if ((mtab->sj_fb_voted & (SJ_TAB_EVER_MT | SJ_TAB_NO_WEAK_MT)) ==
            (SJ_TAB_EVER_MT | SJ_TAB_NO_WEAK_MT)) {
          /* R34A: Fold sticky SJ_TAB_NO_WEAK_MT into existing IRFL_TAB_SJFLAGS check
          ** (0 extra IR, immune to function Comp:Method() zeroing mtab->nomm!). */
          if (sj_tab_is_shaped(tab) ||
              (IR(tref_ref(tr))->o != IR_TNEW && IR(tref_ref(tr))->o != IR_TDUP))
            need_mt_flags |= SJ_TAB_NO_WEAK_MT;
        } else {
          cTValue *mmode = lj_tab_getstr(mtab, mmname_str(J2G(J), MM_mode));
          if (mmode && !tvisnil(mmode)) {
            if (sj_tab_is_shaped(tab))
              lj_trace_err(J, LJ_TRERR_NYIFFU);
            if (tab->hmask == 0) {
              TRef nd = emitir(IRT(IR_FLOAD, IRT_PGC), tr, IRFL_TAB_NODE);
              emitir(IRTG(IR_EQ, IRT_PGC), nd, lj_ir_kkptr(J, niltvg(J2G(J))));
            } else {
              TRef hm = emitir(IRTI(IR_FLOAD), tr, IRFL_TAB_HMASK);
              emitir(IRTGI(IR_NE), hm, lj_ir_kint(J, 0));
            }
          } else if (sj_tab_is_shaped(tab) ||
                     (IR(tref_ref(tr))->o != IR_TNEW && IR(tref_ref(tr))->o != IR_TDUP)) {
            mtab->nomm |= (uint8_t)(1u << MM_mode);
            TRef mnm = emitir(IRT(IR_FLOAD, IRT_U8), mt, IRFL_TAB_NOMM);
            TRef mbit2 = emitir(IRTI(IR_BAND), mnm,
                                lj_ir_kint(J, (int32_t)(1u << MM_mode)));
            emitir(IRTGI(IR_NE), mbit2, lj_ir_kint(J, 0));
          }
        }
      }
      if ((mtab->sj_fb_voted & need_mt_flags) == need_mt_flags) {
        if (!tref_isk(mt) || (need_mt_flags & SJ_TAB_NO_WEAK_MT)) {
          TRef mfl = emitir(IRT(IR_FLOAD, IRT_U8), mt, IRFL_TAB_SJFLAGS);
          TRef mbit = emitir(IRTI(IR_BAND), mfl, lj_ir_kint(J, (int32_t)need_mt_flags));
          emitir(IRTGI(IR_EQ), mbit, lj_ir_kint(J, (int32_t)need_mt_flags));
        }
      } else if (!tref_isk(mt)) {
        /* Recorded metatable failed sj_tab_mark_ever_mt (e.g. had string tombstone);
        ** never let a polymorphic dynamic mt bypass sj_tab_mark_ever_mt. */
        lj_trace_err(J, LJ_TRERR_NYIFFU);
      }
      if (!tref_isk(tr)) {
        IRRef tref = tref_ref(tr);
        IRIns *tir = IR(tref);
        if (tir->o == IR_TNEW &&
            J->chain[IR_HSTORE] <= tref && J->chain[IR_ASTORE] <= tref &&
            J->chain[IR_NEWREF] <= tref && J->chain[IR_CALLS] <= tref &&
            J->sj_last_callxs_mut_ref <= tref) {
          fresh_empty = 1;  /* Pure IR_TNEW table has 0 pre-populated keys. */
        }
      }
      if (!fresh_empty) {
        if (!(tab->sj_fb_slot & SJ_TAB_UNMARKED_OOP)) {
          TRef fbs = emitir(IRT(IR_FLOAD, IRT_U8), tr, IRFL_TAB_FBSLOT);
          TRef ubit = emitir(IRTI(IR_BAND), fbs,
                             lj_ir_kint(J, (int32_t)(SJ_TAB_UNMARKED_OOP >> 8)));
          emitir(IRTGI(IR_EQ), ubit, lj_ir_kint(J, 0));
        } else {
          sj_tab_mark_oop_inst(J2G(J), tab, mtab);
          sj_need_mark_oop = 1;
        }
      }
    }
#endif
    fref = emitir(IRT(IR_FREF, IRT_PGC), tr, IRFL_TAB_META);
    mtref = tref_isnil(mt) ? lj_ir_knull(J, IRT_TAB) : mt;
    emitir(IRT(IR_FSTORE, IRT_TAB), fref, mtref);
#if defined(STARVEJIT) && LJ_GC64
    if (sj_need_mark_oop)
      lj_ir_call(J, IRCALL_sj_tab_mark_oop_inst_jit, tr);
#endif
#if defined(STARVEJIT) && LJ_GC64
    {
      IRIns *tir = IR(tref_ref(tr));
      if (tir->o != IR_TNEW && tir->o != IR_TDUP &&
          !(tir->o == IR_CALLA && tir->op2 == IRCALL_lj_tab_new_fb_jit)) {
        TRef sfref = emitir(IRT(IR_FREF, IRT_PGC), tr, IRFL_TAB_SJFLAGS);
        TRef oldf = emitir(IRT(IR_FLOAD, IRT_U8), tr, IRFL_TAB_SJFLAGS);
        TRef newf = emitir(IRTI(IR_BAND), oldf,
                           lj_ir_kint(J, (int32_t)(uint8_t)~SJ_TAB_NOMETA_INDEX));
        emitir(IRT(IR_FSTORE, IRT_U8), sfref, newf);
      }
    }
#endif
    if (!tref_isnil(mt))
      emitir(IRT(IR_TBAR, IRT_NIL), tr, mt);
    J->base[0] = tr;
    J->needsnap = 1;
  }  /* else: Interpreter will throw. */
}

static void LJ_FASTCALL recff_rawget(jit_State *J, RecordFFData *rd)
{
  RecordIndex ix;
  ix.tab = J->base[0]; ix.key = J->base[1];
  if (tref_istab(ix.tab) && ix.key) {
    ix.val = 0; ix.idxchain = 0;
    settabV(J->L, &ix.tabv, tabV(&rd->argv[0]));
    copyTV(J->L, &ix.keyv, &rd->argv[1]);
    J->base[0] = lj_record_idx(J, &ix);
  }  /* else: Interpreter will throw. */
}

static void LJ_FASTCALL recff_rawset(jit_State *J, RecordFFData *rd)
{
  RecordIndex ix;
  ix.tab = J->base[0]; ix.key = J->base[1]; ix.val = J->base[2];
  if (tref_istab(ix.tab) && ix.key && ix.val) {
    ix.idxchain = 0;
    settabV(J->L, &ix.tabv, tabV(&rd->argv[0]));
    copyTV(J->L, &ix.keyv, &rd->argv[1]);
    copyTV(J->L, &ix.valv, &rd->argv[2]);
    lj_record_idx(J, &ix);
    /* Pass through table at J->base[0] as result. */
  }  /* else: Interpreter will throw. */
}

static void LJ_FASTCALL recff_rawequal(jit_State *J, RecordFFData *rd)
{
  TRef tra = J->base[0];
  TRef trb = J->base[1];
  if (tra && trb) {
    int diff = lj_record_objcmp(J, tra, trb, &rd->argv[0], &rd->argv[1]);
    J->base[0] = diff ? TREF_FALSE : TREF_TRUE;
  }  /* else: Interpreter will throw. */
}

#if LJ_52
static void LJ_FASTCALL recff_rawlen(jit_State *J, RecordFFData *rd)
{
  TRef tr = J->base[0];
  if (tref_isstr(tr))
    J->base[0] = emitir(IRTI(IR_FLOAD), tr, IRFL_STR_LEN);
  else if (tref_istab(tr))
    J->base[0] = emitir(IRTI(IR_ALEN), tr, TREF_NIL);
  /* else: Interpreter will throw. */
  UNUSED(rd);
}
#endif

static void LJ_FASTCALL recff_unpack(jit_State *J, RecordFFData *rd)
{
  TRef trtab, trstart, trend;
  int32_t start, end;
  GCtab *t;
  /* Check for table. */
  trtab = J->base[0];
  if (!tref_istab(trtab)) return;  /* Interpreter will throw. */
  t = tabV(&rd->argv[0]);
  /* Starting index. */
  trstart = J->base[1];
  if (tref_isnil(trstart)) {  /* Default start = 1. */
    start = 1;
    trstart = lj_ir_kint(J, 1);
  } else {
    start = argv2int(J, &rd->argv[1]);
    trstart = lj_opt_narrow_toint(J, trstart);
    if (!tref_isk(trstart))
      emitir(IRTGI(IR_EQ), trstart, lj_ir_kint(J, start));
  }
  /* Ending index. */
  trend = J->base[2];
  if (J->maxslot < 3 || tref_isnil(trend)) {  /* Default end = #t. */
    end = (int32_t)lj_tab_len(t);
    trend = emitir(IRTI(IR_ALEN), trtab, TREF_NIL);
  } else {
    end = argv2int(J, &rd->argv[2]);
    trend = lj_opt_narrow_toint(J, trend);
  }
  if (!tref_isk(trend))
    emitir(IRTGI(IR_EQ), trend, lj_ir_kint(J, end));
  if (start <= end) {
    RecordIndex ix;
    int32_t i;
    uint32_t len = (uint32_t)end - (uint32_t)start;
    if (len > LJ_MAX_JSLOTS || (uint32_t)J->baseslot + len > LJ_MAX_JSLOTS)
      lj_trace_err_info(J, LJ_TRERR_STACKOV);
    rd->nres = (ptrdiff_t)(len + 1);
    ix.tab = trtab; ix.val = 0; ix.idxchain = 0;
    settabV(J->L, &ix.tabv, t);
    for (i = start; ; i++) {
      ix.key = lj_ir_kint(J, i);
      setintV(&ix.keyv, i);
      J->base[i - start] = lj_record_idx(J, &ix);
      if (i == end) break;
    }
  } else {  /* Empty result. */
    emitir(IRTGI(IR_LT), trend, trstart);
    rd->nres = 0;
  }
}

/* Determine mode of select() call. */
int32_t lj_ffrecord_select_mode(jit_State *J, TRef tr, TValue *tv)
{
  if (tref_isstr(tr) && *strVdata(tv) == '#') {  /* select('#', ...) */
    if (strV(tv)->len == 1) {
      emitir(IRTG(IR_EQ, IRT_STR), tr, lj_ir_kstr(J, strV(tv)));
    } else {
      TRef trptr = emitir(IRT(IR_STRREF, IRT_PGC), tr, lj_ir_kint(J, 0));
      TRef trchar = emitir(IRT(IR_XLOAD, IRT_U8), trptr, IRXLOAD_READONLY);
      emitir(IRTGI(IR_EQ), trchar, lj_ir_kint(J, '#'));
    }
    return 0;
  } else {  /* select(n, ...) */
    int32_t start = argv2int(J, tv);
    if (start == 0) lj_trace_err(J, LJ_TRERR_BADTYPE);  /* A bit misleading. */
    return start;
  }
}

static void LJ_FASTCALL recff_select(jit_State *J, RecordFFData *rd)
{
  TRef tr = J->base[0];
  if (tr) {
    ptrdiff_t start = lj_ffrecord_select_mode(J, tr, &rd->argv[0]);
    if (start == 0) {  /* select('#', ...) */
      J->base[0] = lj_ir_kint(J, J->maxslot - 1);
    } else if (tref_isk(tr)) {  /* select(k, ...) */
      ptrdiff_t n = (ptrdiff_t)J->maxslot;
      if (start < 0) start += n;
      else if (start > n) start = n;
      if (start >= 1) {
	ptrdiff_t i;
	rd->nres = n - start;
	for (i = 0; i < n - start; i++)
	  J->base[i] = J->base[start+i];
      }  /* else: Interpreter will throw. */
    } else {
      recff_nyiu(J, rd);
      return;
    }
  }  /* else: Interpreter will throw. */
}

static void LJ_FASTCALL recff_tonumber(jit_State *J, RecordFFData *rd)
{
  TRef tr = J->base[0];
  TRef base = J->base[1];
  if (tr && !tref_isnil(base)) {
    base = lj_opt_narrow_toint(J, base);
    if (!tref_isk(base) || IR(tref_ref(base))->i != 10) {
      recff_nyiu(J, rd);
      return;
    }
  }
  if (tref_isnumber_str(tr)) {
    if (tref_isstr(tr)) {
      TValue tmp;
      if (!lj_strscan_numL(J->L, strV(&rd->argv[0]), &tmp)) {
	recff_nyiu(J, rd);  /* Would need an inverted STRTO for this case. */
	return;
      }
      tr = emitir(IRTG(IR_STRTO, IRT_NUM), tr, 0);
    }
#if LJ_HASFFI
  } else if (tref_iscdata(tr)) {
    lj_crecord_tonumber(J, rd);
    return;
#endif
  } else {
    tr = TREF_NIL;
  }
  J->base[0] = tr;
  UNUSED(rd);
}

static TValue *recff_metacall_cp(lua_State *L, lua_CFunction dummy, void *ud)
{
  jit_State *J = (jit_State *)ud;
#ifdef STARVEJIT
  lj_record_ff_tailcall(J, 0, 1);
#else
  lj_record_tailcall(J, 0, 1);
#endif
  UNUSED(L); UNUSED(dummy);
  return NULL;
}

static int recff_metacall(jit_State *J, RecordFFData *rd, MMS mm)
{
  RecordIndex ix;
  ix.tab = J->base[0];
  copyTV(J->L, &ix.tabv, &rd->argv[0]);
  if (lj_record_mm_lookup(J, &ix, mm)) {  /* Has metamethod? */
    int errcode;
    TValue argv0;
    if (mm == MM_tostring) {
      lua_State *main = mainthread(J2G(J));
      if (J->L != main) lj_trace_err(J, LJ_TRERR_NYIFFU);
      emitir(IRTG(IR_EQ, IRT_THREAD), emitir(IRT(IR_LREF, IRT_THREAD), 0, 0),
             lj_ir_kgc(J, obj2gco(main), IRT_THREAD));
    }
    /* Temporarily insert metamethod below object. */
    J->base[1+LJ_FR2] = J->base[0];
    J->base[0] = ix.mobj;
    copyTV(J->L, &argv0, &rd->argv[0]);
    copyTV(J->L, &rd->argv[1+LJ_FR2], &rd->argv[0]);
    copyTV(J->L, &rd->argv[0], &ix.mobjv);
    /* Need to protect lj_record_tailcall because it may throw. */
    errcode = lj_vm_cpcall(J->L, NULL, J, recff_metacall_cp);
    /* Always undo Lua stack changes to avoid confusing the interpreter. */
    copyTV(J->L, &rd->argv[0], &argv0);
    if (errcode)
      lj_err_throw(J->L, errcode);  /* Propagate errors. */
    rd->nres = -1;  /* Pending call. */
    return 1;  /* Tailcalled to metamethod. */
  }
  return 0;
}

static void LJ_FASTCALL recff_tostring(jit_State *J, RecordFFData *rd)
{
  TRef tr = J->base[0];
  if (tref_isstr(tr)) {
    /* Ignore __tostring in the string base metatable. */
    /* Pass on result in J->base[0]. */
  } else if (tr && !recff_metacall(J, rd, MM_tostring)) {
    if (tref_isnumber(tr)) {
      J->base[0] = emitir(IRT(IR_TOSTR, IRT_STR), tr,
			  tref_isnum(tr) ? IRTOSTR_NUM : IRTOSTR_INT);
    } else if (tref_ispri(tr)) {
      J->base[0] = lj_ir_kstr(J, lj_strfmt_obj(J->L, &rd->argv[0]));
    } else {
      recff_nyiu(J, rd);
      return;
    }
  }
}

static void LJ_FASTCALL recff_ipairs_aux(jit_State *J, RecordFFData *rd)
{
  RecordIndex ix;
  ix.tab = J->base[0];
  if (tref_istab(ix.tab)) {
    if (!tvisnumber(&rd->argv[1]))  /* No support for string coercion. */
      lj_trace_err(J, LJ_TRERR_BADTYPE);
    setintV(&ix.keyv, numberVint(&rd->argv[1])+1);
    settabV(J->L, &ix.tabv, tabV(&rd->argv[0]));
    ix.val = 0; ix.idxchain = 0;
    ix.key = lj_opt_narrow_toint(J, J->base[1]);
    J->base[0] = ix.key = emitir(IRTI(IR_ADD), ix.key, lj_ir_kint(J, 1));
#ifdef STARVEJIT
    /* Fast termination for pure-array ipairs (hmask == 0, idx >= asize):
    ** avoids converting idx to double + 40-cycle hardware DIV in IR_HREF.
    */
    {
      GCtab *t = tabV(&ix.tabv);
      int32_t k = numberVint(&rd->argv[1]) + 1;
      if (t->hmask == 0 && k > 0 && (MSize)k >= t->asize) {
        TRef asizeref = emitir(IRTI(IR_FLOAD), ix.tab, IRFL_TAB_ASIZE);
        TRef hmaskref;
        emitir(IRTGI(IR_ULE), asizeref, ix.key);
        hmaskref = emitir(IRTI(IR_FLOAD), ix.tab, IRFL_TAB_HMASK);
        emitir(IRTGI(IR_EQ), hmaskref, lj_ir_kint(J, 0));
        J->base[1] = TREF_NIL;
        rd->nres = 0;
        return;
      }
    }
#endif
    J->base[1] = lj_record_idx(J, &ix);
    rd->nres = tref_isnil(J->base[1]) ? 0 : 2;
  }  /* else: Interpreter will throw. */
}

static void LJ_FASTCALL recff_xpairs(jit_State *J, RecordFFData *rd)
{
  TRef tr = J->base[0];
  if (!((LJ_52 || (LJ_HASFFI && tref_iscdata(tr))) &&
	recff_metacall(J, rd, MM_pairs + rd->data))) {
    if (tref_istab(tr)) {
      J->base[0] = lj_ir_kfunc(J, funcV(&J->fn->c.upvalue[0]));
      J->base[1] = tr;
      J->base[2] = rd->data ? lj_ir_kint(J, 0) : TREF_NIL;
      rd->nres = 3;
    }  /* else: Interpreter will throw. */
  }
}

static void LJ_FASTCALL recff_pcall(jit_State *J, RecordFFData *rd)
{
  if (J->maxslot >= 1) {
#if LJ_FR2
    /* Shift function arguments up. */
    memmove(J->base + 1, J->base, sizeof(TRef) * J->maxslot);
#endif
    lj_record_call(J, 0, J->maxslot - 1);
    rd->nres = -1;  /* Pending call. */
    J->needsnap = 1;  /* Start catching on-trace errors. */
  }  /* else: Interpreter will throw. */
}

static TValue *recff_xpcall_cp(lua_State *L, lua_CFunction dummy, void *ud)
{
  jit_State *J = (jit_State *)ud;
  lj_record_call(J, 1, 0);
  UNUSED(L); UNUSED(dummy);
  return NULL;
}

static void LJ_FASTCALL recff_xpcall(jit_State *J, RecordFFData *rd)
{
  if (J->maxslot >= 2) {
    TValue argv0, argv1;
    TRef tmp;
    int errcode;
    /* Swap function and traceback. */
    tmp = J->base[0]; J->base[0] = J->base[1]; J->base[1] = tmp;
    copyTV(J->L, &argv0, &rd->argv[0]);
    copyTV(J->L, &argv1, &rd->argv[1]);
    copyTV(J->L, &rd->argv[0], &argv1);
    copyTV(J->L, &rd->argv[1], &argv0);
#if LJ_FR2
    J->base[2] = J->base[1];  /* FR2 frame slot. No forwarded arguments. */
#endif
    /* Need to protect lj_record_call because it may throw. */
    errcode = lj_vm_cpcall(J->L, NULL, J, recff_xpcall_cp);
    /* Always undo Lua stack swap to avoid confusing the interpreter. */
    copyTV(J->L, &rd->argv[0], &argv0);
    copyTV(J->L, &rd->argv[1], &argv1);
    if (errcode)
      lj_err_throw(J->L, errcode);  /* Propagate errors. */
    rd->nres = -1;  /* Pending call. */
    J->needsnap = 1;  /* Start catching on-trace errors. */
  }  /* else: Interpreter will throw. */
}

static void LJ_FASTCALL recff_getfenv(jit_State *J, RecordFFData *rd)
{
  TRef tr = J->base[0];
  /* Only support getfenv(0) for now. */
  if (tref_isint(tr) && tref_isk(tr) && IR(tref_ref(tr))->i == 0) {
    TRef trl = emitir(IRT(IR_LREF, IRT_THREAD), 0, 0);
    J->base[0] = emitir(IRT(IR_FLOAD, IRT_TAB), trl, IRFL_THREAD_ENV);
    return;
  }
  recff_nyiu(J, rd);
}

#ifdef STARVEJIT
/* Compile-time proof that table `tabref` has at least one non-nil entry
** (so `lj_tab_isempty(tab) == 0`), avoiding an IRCALL_lj_tab_isempty stub call.
** Walks backward over the current linear trace, stopping at any instruction
** that could delete an entry (nil ASTORE/HSTORE) or trigger GC/arbitrary calls.
*/
static int sj_tab_proven_nonempty(jit_State *J, IRRef tabref)
{
  IRRef ref;
  int limit = 128;
  if (tabref == 0) return 0;
  for (ref = J->cur.nins - 1; ref >= REF_FIRST && --limit >= 0; ref--) {
    IRIns *ir = IR(ref);
    IROp o = (IROp)ir->o;
    if (o == IR_ALOAD || o == IR_HLOAD) {
      if (irt_isguard(ir->t) && irt_type(ir->t) != IRT_NIL) {
        IRIns *href = IR(ir->op1);
        IRRef tref = 0;
        if (o == IR_ALOAD && href->o == IR_AREF) {
          IRIns *arr = IR(href->op1);
          if (arr->o == IR_FLOAD && arr->op2 == IRFL_TAB_ARRAY)
            tref = arr->op1;
        } else if (o == IR_HLOAD) {
          if (href->o == IR_HREF || href->o == IR_NEWREF) {
            tref = href->op1;
          } else if (href->o == IR_HREFK) {
            IRIns *node = IR(href->op1);
            if (node->o == IR_FLOAD &&
                (node->op2 == IRFL_TAB_NODE || node->op2 == IRFL_TAB_ARRAY))
              tref = node->op1;
          }
        }
        if (tref == tabref) return 1;
      }
    } else if (o == IR_ASTORE || o == IR_HSTORE) {
      IRIns *val = IR(ir->op2);
      if (irt_isnil(val->t)) {
        return 0;
      } else {
        IRIns *href = IR(ir->op1);
        IRRef tref = 0;
        if (o == IR_ASTORE && href->o == IR_AREF) {
          IRIns *arr = IR(href->op1);
          if (arr->o == IR_FLOAD && arr->op2 == IRFL_TAB_ARRAY)
            tref = arr->op1;
        } else if (o == IR_HSTORE) {
          if (href->o == IR_HREF || href->o == IR_NEWREF) {
            tref = href->op1;
          } else if (href->o == IR_HREFK) {
            IRIns *node = IR(href->op1);
            if (node->o == IR_FLOAD &&
                (node->op2 == IRFL_TAB_NODE || node->op2 == IRFL_TAB_ARRAY))
              tref = node->op1;
          }
        }
        if (tref == tabref) return 1;
      }
    } else if (o == IR_CALLL && ir->op2 == IRCALL_lj_tab_isempty) {
      /* Pure read-only emptiness check: cannot mutate tables or trigger GC. */
      continue;
    } else if (o == IR_CALLS || o == IR_CALLXS || o == IR_CALLA ||
               o == IR_CALLL || o == IR_CALLN ||
               o == IR_TNEW || o == IR_TDUP || o == IR_SNEW ||
               o == IR_CNEW || o == IR_NEWREF ||
               o == IR_GCSTEP || o == IR_RETF) {
      return 0;
    }
  }
  return 0;
}
#endif

static void LJ_FASTCALL recff_next(jit_State *J, RecordFFData *rd)
{
#if LJ_BE
  /* YAGNI: Disabled on big-endian due to issues with lj_vm_next,
  ** IR_HIOP, RID_RETLO/RID_RETHI and ra_destpair.
  */
  recff_nyi(J, rd);
#else
  TRef tab = J->base[0];
  if (tref_istab(tab)) {
    RecordIndex ix;
    cTValue *keyv;
#ifdef STARVEJIT
    /* Fuse `if next(t) == nil` / `next(t) ~= nil` when the returned key slot
    ** is a provably dead expression temporary (`bc_a(BC_JMP) <= dst`): avoids
    ** key-type guard exits across heterogeneous key types (INT/STR/TAB/FUNC).
    */
    if (tref_isnil(J->base[1]) && J->framedepth && frame_islua(J->L->base - 1)) {
      const BCIns *retpc = frame_pc(J->L->base - 1);
      BCIns callins = retpc[-1];
      if (bc_op(callins) == BC_CALL && bc_b(callins) == 2) {
        BCReg dst = bc_a(callins);
        BCIns cmpins = retpc[0];
        BCOp cmpop = bc_op(cmpins);
        int is_nil_cmp = ((cmpop == BC_ISEQP || cmpop == BC_ISNEP) &&
                          bc_a(cmpins) == dst && bc_d(cmpins) == 0);
        int is_bool_cmp = ((cmpop == BC_IST || cmpop == BC_ISF) &&
                           bc_d(cmpins) == dst);
        if ((is_nil_cmp || is_bool_cmp) &&
            bc_op(retpc[1]) == BC_JMP && bc_a(retpc[1]) <= dst) {
          GCtab *t = tabV(&rd->argv[0]);
          int ok = 1;
          if (is_bool_cmp) {
            TValue fkey;
            setboolV(&fkey, 0);
            if (!tvisnil(lj_tab_get(J->L, t, &fkey))) {
              ok = 0;
            } else {
              RecordIndex fix;
              fix.tab = tab;
              settabV(J->L, &fix.tabv, t);
              fix.key = TREF_FALSE;
              setboolV(&fix.keyv, 0);
              fix.val = 0;
              fix.idxchain = 0;
              (void)lj_record_idx(J, &fix);
            }
          }
          if (ok) {
            int32_t empty = lj_tab_isempty(t);
            if (!empty && sj_tab_proven_nonempty(J, tref_ref(tab))) {
              J->base[0] = TREF_TRUE | TREF_NONNIL_TMP;
            } else if (t->hmask == 0 && t->asize <= 2u
#if LJ_GC64
                       && !sj_tab_is_shaped(t)
#endif
                      ) {
              /* R31A-P4a: Inline tiny array-only emptiness check (enables S2L
              ** forwarding from table.remove, zero stub call!). */
              TRef tr_asize = emitir(IRTI(IR_FLOAD), tab, IRFL_TAB_ASIZE);
              TRef tr_hmask = emitir(IRTI(IR_FLOAD), tab, IRFL_TAB_HMASK);
              emitir(IRTGI(IR_EQ), tr_asize, lj_ir_kint(J, (int32_t)t->asize));
              emitir(IRTGI(IR_EQ), tr_hmask, lj_ir_kint(J, 0));
#if LJ_GC64
              if (!J2G(J)->sj_no_shape) {
                TRef tr_bloom = emitir(IRTI(IR_FLOAD), tab, IRFL_TAB_BLOOM);
                emitir(IRTGI(IR_EQ), tr_bloom, lj_ir_kint(J, 0));
              }
#endif
              if (t->asize > 0) {
                TRef array = emitir(IRT(IR_FLOAD, IRT_PGC), tab, IRFL_TAB_ARRAY);
                if (empty) {
                  uint32_t ai;
                  for (ai = 0; ai < t->asize; ai++) {
                    TRef aref = emitir(IRT(IR_AREF, IRT_PGC), array,
                                       lj_ir_kint(J, (int32_t)ai));
                    emitir(IRTG(IR_ALOAD, IRT_NIL), aref, 0);
                  }
                } else {
                  uint32_t ai = (t->asize > 1u && !tvisnil(&tvref(t->array)[1]))
                                ? 1u : 0u;
                  TRef aref = emitir(IRT(IR_AREF, IRT_PGC), array,
                                     lj_ir_kint(J, (int32_t)ai));
                  IRType vt = itype2irt(&tvref(t->array)[ai]);
                  (void)emitir(IRTG(IR_ALOAD, vt), aref, 0);
                }
              }
              J->base[0] = empty ? TREF_NIL : (TREF_TRUE | TREF_NONNIL_TMP);
#if LJ_GC64 && LJ_LE
            } else if (t->asize == 0 && t->hmask == 1u) {
              /* R31A-P4a: Inline 2-node hash-only emptiness check (2 x64 cmps,
              ** zero stub call; uses IRXLOAD_VOLATILE so HSTORE cannot reorder). */
              TRef tr_asize = emitir(IRTI(IR_FLOAD), tab, IRFL_TAB_ASIZE);
              TRef tr_hmask = emitir(IRTI(IR_FLOAD), tab, IRFL_TAB_HMASK);
              TRef tr_node;
              emitir(IRTGI(IR_EQ), tr_asize, lj_ir_kint(J, 0));
              emitir(IRTGI(IR_EQ), tr_hmask, lj_ir_kint(J, 1));
              tr_node = emitir(IRT(IR_FLOAD, IRT_PGC), tab, IRFL_TAB_NODE);
              if (empty) {
                TRef p0 = emitir(IRT(IR_ADD, IRT_PGC), tr_node,
                                 lj_ir_kintpgc(J, SJ_NODE_VAL_HI_OFS));
                TRef v0 = emitir(IRT(IR_XLOAD, IRT_INT), p0, IRXLOAD_VOLATILE);
                TRef p1 = emitir(IRT(IR_ADD, IRT_PGC), tr_node,
                                 lj_ir_kintpgc(J, (int32_t)sizeof(Node) +
                                                  SJ_NODE_VAL_HI_OFS));
                TRef v1 = emitir(IRT(IR_XLOAD, IRT_INT), p1, IRXLOAD_VOLATILE);
                emitir(IRTGI(IR_EQ), v0, lj_ir_kint(J, -1));
                emitir(IRTGI(IR_EQ), v1, lj_ir_kint(J, -1));
                J->base[0] = TREF_NIL;
              } else {
                Node *n = noderef(t->node);
                int32_t ofs = !tvisnil(&n[0].val)
                                ? SJ_NODE_VAL_HI_OFS
                                : ((int32_t)sizeof(Node) + SJ_NODE_VAL_HI_OFS);
                TRef p = emitir(IRT(IR_ADD, IRT_PGC), tr_node, lj_ir_kintpgc(J, ofs));
                TRef v = emitir(IRT(IR_XLOAD, IRT_INT), p, IRXLOAD_VOLATILE);
                emitir(IRTGI(IR_NE), v, lj_ir_kint(J, -1));
                J->base[0] = TREF_TRUE | TREF_NONNIL_TMP;
              }
#endif
            } else {
              TRef tr = lj_ir_call(J, IRCALL_lj_tab_isempty, tab);
              if (empty) {
                emitir(IRTGI(IR_NE), tr, lj_ir_kint(J, 0));
                J->base[0] = TREF_NIL;
              } else {
                emitir(IRTGI(IR_EQ), tr, lj_ir_kint(J, 0));
                J->base[0] = TREF_TRUE | TREF_NONNIL_TMP;
              }
            }
            rd->nres = 1;
            return;
          }
        }
      }
    }
#endif
    ix.tab = tab;
    if (tref_isnil(J->base[1])) {  /* Shortcut for start of traversal. */
      ix.key = lj_ir_kint(J, 0);
      keyv = niltvg(J2G(J));
    } else if ((J->base[1] & TREF_KEYINDEX)) {
      ix.key = J->base[1] & ~TREF_KEYINDEX;
      keyv = &rd->argv[1];
    } else {
      TRef tmp = recff_tmpref(J, J->base[1], IRTMPREF_IN1);
      ix.key = lj_ir_call(J, IRCALL_lj_tab_keyindex, tab, tmp);
      keyv = &rd->argv[1];
    }
    copyTV(J->L, &ix.tabv, &rd->argv[0]);
    ix.keyv.u32.lo = lj_tab_keyindex(tabV(&ix.tabv), keyv);
    /* Omit the value, if not used by the caller. */
    ix.idxchain = (J->framedepth && frame_islua(J->L->base-1) &&
		   bc_b(frame_pc(J->L->base-1)[-1])-1 < 2);
    ix.mobj = 0;  /* We don't need the next index. */
    rd->nres = lj_record_next(J, &ix);
    J->base[0] = ix.key;
    /* With a single argument and result, slot 1 is already above top. */
    if (rd->nres == 2) J->base[1] = ix.val;
  }  /* else: Interpreter will throw. */
#endif
}

/* -- Math library fast functions ----------------------------------------- */

static void LJ_FASTCALL recff_math_abs(jit_State *J, RecordFFData *rd)
{
  TRef tr = lj_ir_tonum(J, J->base[0]);
  J->base[0] = emitir(IRTN(IR_ABS), tr, lj_ir_ksimd(J, LJ_KSIMD_ABS));
  UNUSED(rd);
}

/* Record rounding functions math.floor and math.ceil. */
static void LJ_FASTCALL recff_math_round(jit_State *J, RecordFFData *rd)
{
  TRef tr = J->base[0];
  if (!tref_isinteger(tr)) {  /* Pass through integers unmodified. */
    tr = emitir(IRTN(IR_FPMATH), lj_ir_tonum(J, tr), rd->data);
    /* Result is integral (or NaN/Inf), but may not fit an int32_t. */
    if (LJ_DUALNUM) {  /* Try to narrow using a guarded conversion to int. */
      lua_Number n = lj_vm_foldfpm(numberVnum(&rd->argv[0]), rd->data);
      if (lj_num2int_ok(n))
	tr = emitir(IRTGI(IR_CONV), tr, IRCONV_INT_NUM|IRCONV_CHECK);
    }
    J->base[0] = tr;
  }
}

/* Record unary math.* functions, mapped to IR_FPMATH opcode. */
static void LJ_FASTCALL recff_math_unary(jit_State *J, RecordFFData *rd)
{
  J->base[0] = emitir(IRTN(IR_FPMATH), lj_ir_tonum(J, J->base[0]), rd->data);
}

/* Record math.log. */
static void LJ_FASTCALL recff_math_log(jit_State *J, RecordFFData *rd)
{
  TRef tr = lj_ir_tonum(J, J->base[0]);
  if (J->base[1]) {
#ifdef LUAJIT_NO_LOG2
    uint32_t fpm = IRFPM_LOG;
#else
    uint32_t fpm = IRFPM_LOG2;
#endif
    TRef trb = lj_ir_tonum(J, J->base[1]);
    tr = emitir(IRTN(IR_FPMATH), tr, fpm);
    trb = emitir(IRTN(IR_FPMATH), trb, fpm);
    trb = emitir(IRTN(IR_DIV), lj_ir_knum_one(J), trb);
    tr = emitir(IRTN(IR_MUL), tr, trb);
  } else {
    tr = emitir(IRTN(IR_FPMATH), tr, IRFPM_LOG);
  }
  J->base[0] = tr;
  UNUSED(rd);
}

/* Record math.atan2. */
static void LJ_FASTCALL recff_math_atan2(jit_State *J, RecordFFData *rd)
{
  TRef tr = lj_ir_tonum(J, J->base[0]);
  TRef tr2 = lj_ir_tonum(J, J->base[1]);
  J->base[0] = lj_ir_call(J, IRCALL_atan2, tr, tr2);
  UNUSED(rd);
}

/* Record math.ldexp. */
static void LJ_FASTCALL recff_math_ldexp(jit_State *J, RecordFFData *rd)
{
  TRef tr = lj_ir_tonum(J, J->base[0]);
#if LJ_TARGET_X86ORX64
  TRef tr2 = lj_ir_tonum(J, J->base[1]);
#else
  TRef tr2 = lj_opt_narrow_toint(J, J->base[1]);
#endif
  J->base[0] = emitir(IRTN(IR_LDEXP), tr, tr2);
  UNUSED(rd);
}

static void LJ_FASTCALL recff_math_call(jit_State *J, RecordFFData *rd)
{
  TRef tr = lj_ir_tonum(J, J->base[0]);
  J->base[0] = emitir(IRTN(IR_CALLN), tr, rd->data);
}

static void LJ_FASTCALL recff_math_pow(jit_State *J, RecordFFData *rd)
{
  J->base[0] = lj_opt_narrow_arith(J, J->base[0], J->base[1],
				   &rd->argv[0], &rd->argv[1], IR_POW);
  UNUSED(rd);
}

static void LJ_FASTCALL recff_math_minmax(jit_State *J, RecordFFData *rd)
{
  TRef tr = lj_ir_tonumber(J, J->base[0]);
  uint32_t op = rd->data;
  BCReg i;
  for (i = 1; J->base[i] != 0; i++) {
    TRef tr2 = lj_ir_tonumber(J, J->base[i]);
    IRType t = IRT_INT;
    if (!(tref_isinteger(tr) && tref_isinteger(tr2))) {
      if (tref_isinteger(tr)) tr = emitir(IRTN(IR_CONV), tr, IRCONV_NUM_INT);
      if (tref_isinteger(tr2)) tr2 = emitir(IRTN(IR_CONV), tr2, IRCONV_NUM_INT);
      t = IRT_NUM;
    }
    tr = emitir(IRT(op, t), tr, tr2);
  }
  J->base[0] = tr;
}

static void LJ_FASTCALL recff_math_random(jit_State *J, RecordFFData *rd)
{
  GCudata *ud = udataV(&J->fn->c.upvalue[0]);
  TRef tr, one;
  lj_ir_kgc(J, obj2gco(ud), IRT_UDATA);  /* Prevent collection. */
#ifdef STARVEJIT
  one = lj_ir_knum_one(J);
  if (J->base[0]) {
    TRef tr1 = lj_ir_tonum(J, J->base[0]);
    if (J->base[1]) {
      TRef tr2 = lj_ir_tonum(J, J->base[1]);
      TRef trspan;
      if (J->base[2]) lj_trace_err(J, LJ_TRERR_NYIFFU);
      if (!tvisnumber(&rd->argv[0]) || !tvisnumber(&rd->argv[1]))
        lj_trace_err(J, LJ_TRERR_NYIFFU);
      {
        lua_Number nl = numberVnum(&rd->argv[0]);
        lua_Number nu = numberVnum(&rd->argv[1]);
        int64_t il, iu;
        if (!(nl > -2147483649.0 && nl < 2147483648.0 &&
              nu > -2147483649.0 && nu < 2147483648.0))
          lj_trace_err(J, LJ_TRERR_NYIFFU);
        il = (int64_t)nl;
        iu = (int64_t)nu;
        if (il < -2147483648LL || il > 2147483647LL ||
            iu < -2147483648LL || iu > 2147483647LL ||
            il > iu || (iu - il + 1LL) > 2147483647LL)
          lj_trace_err(J, LJ_TRERR_NYIFFU);
      }
      tr1 = sj_record_num_i32(J, tr1);
      tr2 = sj_record_num_i32(J, tr2);
      emitir(IRTGI(IR_LE), tr1, tr2);
      trspan = emitir(IRTGI(IR_SUBOV), tr2, tr1);
      trspan = emitir(IRTGI(IR_ADDOV), trspan, lj_ir_kint(J, 1));
      tr1 = emitir(IRTN(IR_CONV), tr1, IRCONV_NUM_INT);
      trspan = emitir(IRTN(IR_CONV), trspan, IRCONV_NUM_INT);
      tr = lj_ir_call(J, IRCALL_lj_prng_u64d, lj_ir_kptr(J, uddata(ud)));
      tr = emitir(IRTN(IR_MUL), tr, trspan);
      tr = emitir(IRTN(IR_FPMATH), tr, IRFPM_FLOOR);
      tr = emitir(IRTN(IR_ADD), tr, tr1);
    } else {
      if (!tvisnumber(&rd->argv[0]))
        lj_trace_err(J, LJ_TRERR_NYIFFU);
      {
        lua_Number nu = numberVnum(&rd->argv[0]);
        int64_t iu;
        if (!(nu > -2147483649.0 && nu < 2147483648.0))
          lj_trace_err(J, LJ_TRERR_NYIFFU);
        iu = (int64_t)nu;
        if (iu < 1 || iu > 2147483647LL)
          lj_trace_err(J, LJ_TRERR_NYIFFU);
      }
      tr1 = sj_record_num_i32(J, tr1);
      emitir(IRTGI(IR_GE), tr1, lj_ir_kint(J, 1));
      tr1 = emitir(IRTN(IR_CONV), tr1, IRCONV_NUM_INT);
      tr = lj_ir_call(J, IRCALL_lj_prng_u64d, lj_ir_kptr(J, uddata(ud)));
      tr = emitir(IRTN(IR_MUL), tr, tr1);
      tr = emitir(IRTN(IR_FPMATH), tr, IRFPM_FLOOR);
      tr = emitir(IRTN(IR_ADD), tr, one);
    }
  } else {
    tr = lj_ir_call(J, IRCALL_lj_prng_u64d, lj_ir_kptr(J, uddata(ud)));
  }
  J->base[0] = tr;
  UNUSED(rd);
#else
  tr = lj_ir_call(J, IRCALL_lj_prng_u64d, lj_ir_kptr(J, uddata(ud)));
  one = lj_ir_knum_one(J);
  tr = emitir(IRTN(IR_SUB), tr, one);
  if (J->base[0]) {
    TRef tr1 = lj_ir_tonum(J, J->base[0]);
    if (J->base[1]) {  /* d = floor(d*(r2-r1+1.0)) + r1 */
      TRef tr2 = lj_ir_tonum(J, J->base[1]);
      tr2 = emitir(IRTN(IR_SUB), tr2, tr1);
      tr2 = emitir(IRTN(IR_ADD), tr2, one);
      tr = emitir(IRTN(IR_MUL), tr, tr2);
      tr = emitir(IRTN(IR_FPMATH), tr, IRFPM_FLOOR);
      tr = emitir(IRTN(IR_ADD), tr, tr1);
    } else {  /* d = floor(d*r1) + 1.0 */
      tr = emitir(IRTN(IR_MUL), tr, tr1);
      tr = emitir(IRTN(IR_FPMATH), tr, IRFPM_FLOOR);
      tr = emitir(IRTN(IR_ADD), tr, one);
    }
  }
  J->base[0] = tr;
  UNUSED(rd);
#endif
}

/* -- Bit library fast functions ------------------------------------------ */

/* Record bit.tobit. */
static void LJ_FASTCALL recff_bit_tobit(jit_State *J, RecordFFData *rd)
{
  TRef tr = J->base[0];
#if LJ_HASFFI
  if (tref_iscdata(tr)) { recff_bit64_tobit(J, rd); return; }
#endif
  J->base[0] = lj_opt_narrow_tobit(J, tr);
  UNUSED(rd);
}

/* Record unary bit.bnot, bit.bswap. */
static void LJ_FASTCALL recff_bit_unary(jit_State *J, RecordFFData *rd)
{
#if LJ_HASFFI
  if (recff_bit64_unary(J, rd))
    return;
#endif
  J->base[0] = emitir(IRTI(rd->data), lj_opt_narrow_tobit(J, J->base[0]), 0);
}

/* Record N-ary bit.band, bit.bor, bit.bxor. */
static void LJ_FASTCALL recff_bit_nary(jit_State *J, RecordFFData *rd)
{
#if LJ_HASFFI
  if (recff_bit64_nary(J, rd))
    return;
#endif
  {
    TRef tr = lj_opt_narrow_tobit(J, J->base[0]);
    uint32_t ot = IRTI(rd->data);
    BCReg i;
    for (i = 1; J->base[i] != 0; i++)
      tr = emitir(ot, tr, lj_opt_narrow_tobit(J, J->base[i]));
    J->base[0] = tr;
  }
}

/* Record bit shifts. */
static void LJ_FASTCALL recff_bit_shift(jit_State *J, RecordFFData *rd)
{
#if LJ_HASFFI
  if (recff_bit64_shift(J, &J->base[0], &J->base[1], &rd->argv[0], &rd->argv[1], rd->data))
    return;
#endif
  {
    TRef tr = lj_opt_narrow_tobit(J, J->base[0]);
    TRef tsh = lj_opt_narrow_tobit(J, J->base[1]);
    IROp op = (IROp)rd->data;
    if (!(op < IR_BROL ? LJ_TARGET_MASKSHIFT : LJ_TARGET_MASKROT) &&
	!tref_isk(tsh))
      tsh = emitir(IRTI(IR_BAND), tsh, lj_ir_kint(J, 31));
#ifdef LJ_TARGET_UNIFYROT
    if (op == (LJ_TARGET_UNIFYROT == 1 ? IR_BROR : IR_BROL)) {
      op = LJ_TARGET_UNIFYROT == 1 ? IR_BROL : IR_BROR;
      tsh = emitir(IRTI(IR_NEG), tsh, tsh);
    }
#endif
    J->base[0] = emitir(IRTI(op), tr, tsh);
  }
}

static void LJ_FASTCALL recff_bit_tohex(jit_State *J, RecordFFData *rd)
{
#if LJ_HASFFI
  TRef hdr = recff_bufhdr(J);
  TRef tr = recff_bit64_tohex(J, rd, hdr);
  J->base[0] = emitir(IRTG(IR_BUFSTR, IRT_STR), tr, hdr);
#else
  recff_nyiu(J, rd);  /* Don't bother working around this NYI. */
#endif
}

/* -- String library fast functions --------------------------------------- */

/* Specialize to relative starting position for string. */
static TRef recff_string_start(jit_State *J, GCstr *s, int32_t *st, TRef tr,
			       TRef trlen, TRef tr0)
{
  int32_t start = *st;
  if (start < 0) {
    emitir(IRTGI(IR_LT), tr, tr0);
    tr = emitir(IRTI(IR_ADD), trlen, tr);
    start = start + (int32_t)s->len;
    emitir(start < 0 ? IRTGI(IR_LT) : IRTGI(IR_GE), tr, tr0);
    if (start < 0) {
      tr = tr0;
      start = 0;
    }
  } else if (start == 0) {
    emitir(IRTGI(IR_EQ), tr, tr0);
    tr = tr0;
  } else {
    tr = emitir(IRTGI(IR_ADDOV), tr, lj_ir_kint(J, -1));
    emitir(IRTGI(IR_GE), tr, tr0);
    start--;
  }
  *st = start;
  return tr;
}

/* Position arguments are ptrdiff_t. Values outside the string domain
** all clamp to the same endpoint. Specialize the observed range before
** choosing the trace path, including on a hot exit for a wide argument. */
static TRef recff_string_pos(jit_State *J, RecordFFData *rd, int arg, int32_t *pos)
{
  TValue *v = &rd->argv[arg];
  TRef tr = J->base[arg];
  lua_Number n;
  if (!lj_strscan_numberobjL(J->L, v)) lj_trace_err(J, LJ_TRERR_BADTYPE);
  n = numberVnum(v);
  if (tref_isinteger(tr)) {
    *pos = numberVint(v);
    return tr;
  }
  tr = lj_ir_tonum(J, tr);
  if (n >= 2147483648.0 && n < 9223372036854775808.0) {
    emitir(IRTG(IR_GE, IRT_NUM), tr, lj_ir_knum(J, 2147483648.0));
    emitir(IRTG(IR_LT, IRT_NUM), tr, lj_ir_knum(J, 9223372036854775808.0));
    *pos = INT32_MAX;
    return lj_ir_kint(J, INT32_MAX);
  }
  if (n < -2147483648.0) {
    emitir(IRTG(IR_LT, IRT_NUM), tr, lj_ir_knum(J, -2147483648.0));
    *pos = INT32_MIN;
    return lj_ir_kint(J, INT32_MIN);
  }
  if (!(n < 2147483648.0)) lj_trace_err(J, LJ_TRERR_BADTYPE);
  *pos = (int32_t)n;
  if ((lua_Number)*pos != n) {
    emitir(IRTG(IR_GE, IRT_NUM), tr, lj_ir_knum(J, -2147483648.0));
    emitir(IRTG(IR_LT, IRT_NUM), tr, lj_ir_knum(J, 2147483648.0));
    return emitir(IRTI(IR_CONV), tr, IRCONV_INT_NUM|IRCONV_ANY);
  }
  return emitir(IRTGI(IR_CONV), tr, IRCONV_INT_NUM|IRCONV_CHECK);
}

/* char and rep narrow Lua's integer to C int *after* truncation. */
static TRef recff_string_int(jit_State *J, TRef tr)
{
  if (tref_isinteger(tr)) return tr;
  tr = lj_ir_tonum(J, tr);
  tr = emitir(IRT(IR_CONV, IRT_I64), tr, (IRT_I64<<5)|IRT_NUM|IRCONV_ANY);
  return emitir(IRTI(IR_CONV), tr, (IRT_INT<<5)|IRT_I64|IRCONV_NONE);
}

/* Handle string.byte (rd->data = 0) and string.sub (rd->data = 1). */
static void LJ_FASTCALL recff_string_range(jit_State *J, RecordFFData *rd)
{
  TRef trstr = lj_ir_tostr(J, J->base[0]);
  TRef trlen = emitir(IRTI(IR_FLOAD), trstr, IRFL_STR_LEN);
  TRef tr0 = lj_ir_kint(J, 0);
  TRef trstart, trend;
  GCstr *str = argv2str(J, &rd->argv[0]);
  int32_t start, end;
  if (rd->data) {  /* string.sub(str, start [,end]) */
    trstart = recff_string_pos(J, rd, 1, &start);
    trend = J->base[2];
    if (tref_isnil(trend)) {
      trend = lj_ir_kint(J, -1);
      end = -1;
    } else {
      trend = recff_string_pos(J, rd, 2, &end);
    }
  } else {  /* string.byte(str, [,start [,end]]) */
    if (tref_isnil(J->base[1])) {
      start = 1;
      trstart = lj_ir_kint(J, 1);
    } else {
      trstart = recff_string_pos(J, rd, 1, &start);
    }
    if (J->base[1] && !tref_isnil(J->base[2])) {
      trend = recff_string_pos(J, rd, 2, &end);
    } else {
      trend = trstart;
      end = start;
    }
  }
  if (end < 0) {
    emitir(IRTGI(IR_LT), trend, tr0);
    trend = emitir(IRTI(IR_ADD), emitir(IRTI(IR_ADD), trlen, trend),
		   lj_ir_kint(J, 1));
    end = end+(int32_t)str->len+1;
  } else if ((MSize)end <= str->len) {
    if (trstart == trend && start != 0) {  /* Common 1-char case. */
      TRef trptr, tr = emitir(IRTI(IR_ADD), trstart, lj_ir_kint(J, -1));
      emitir(IRTGI(IR_ULT), tr, trlen);
      trptr = emitir(IRT(IR_STRREF, IRT_PGC), trstr, tr);
      if (rd->data) {  /* Return string.sub result. */
	J->base[0] = emitir(IRT(IR_SNEW, IRT_STR), trptr, lj_ir_kint(J, 1));
      } else {  /* Return string.byte result. */
	J->base[0] = emitir(IRT(IR_XLOAD, IRT_U8), trptr, IRXLOAD_READONLY);
      }
      return;
    }
    emitir(IRTGI(IR_ULE), trend, trlen);
  } else {
    emitir(IRTGI(IR_GT), trend, trlen);
    end = (int32_t)str->len;
    trend = trlen;
  }
  trstart = recff_string_start(J, str, &start, trstart, trlen, tr0);
  if (rd->data) {  /* Return string.sub result. */
    if (start <= end) {
      /* Also handle empty range here, to avoid extra traces. */
      TRef trptr, trslen = emitir(IRTGI(IR_SUBOV), trend, trstart);
      emitir(IRTGI(IR_GE), trslen, tr0);
      trptr = emitir(IRT(IR_STRREF, IRT_PGC), trstr, trstart);
      J->base[0] = emitir(IRT(IR_SNEW, IRT_STR), trptr, trslen);
    } else {  /* Range underflow: return empty string. */
      emitir(IRTGI(IR_LT), trend, trstart);
      J->base[0] = lj_ir_kstr(J, &J2G(J)->strempty);
    }
  } else {  /* Return string.byte result(s). */
    if (start < end) {
      ptrdiff_t i, len = end - start;
      TRef trslen = emitir(IRTGI(IR_SUBOV), trend, trstart);
      emitir(IRTGI(IR_EQ), trslen, lj_ir_kint(J, (int32_t)len));
      if (J->baseslot + len > LJ_MAX_JSLOTS)
	lj_trace_err_info(J, LJ_TRERR_STACKOV);
      rd->nres = len;
      for (i = 0; i < len; i++) {
	TRef tmp = emitir(IRTI(IR_ADD), trstart, lj_ir_kint(J, (int32_t)i));
	tmp = emitir(IRT(IR_STRREF, IRT_PGC), trstr, tmp);
	J->base[i] = emitir(IRT(IR_XLOAD, IRT_U8), tmp, IRXLOAD_READONLY);
      }
    } else {  /* Empty range or range underflow: return no results. */
      emitir(IRTGI(IR_LE), trend, trstart);
      rd->nres = 0;
    }
  }
}

static void LJ_FASTCALL recff_string_char(jit_State *J, RecordFFData *rd)
{
  TRef k255 = lj_ir_kint(J, 255);
  BCReg i;
  for (i = 0; J->base[i] != 0; i++) {  /* Convert char values to strings. */
    TRef tr = recff_string_int(J, J->base[i]);
    emitir(IRTGI(IR_ULE), tr, k255);
    J->base[i] = emitir(IRT(IR_TOSTR, IRT_STR), tr, IRTOSTR_CHAR);
  }
  if (i > 1) {  /* Concatenate the strings, if there's more than one. */
    TRef hdr = recff_bufhdr(J), tr = hdr;
    for (i = 0; J->base[i] != 0; i++)
      tr = emitir(IRTG(IR_BUFPUT, IRT_PGC), tr, J->base[i]);
    J->base[0] = emitir(IRTG(IR_BUFSTR, IRT_STR), tr, hdr);
  } else if (i == 0) {
    J->base[0] = lj_ir_kstr(J, &J2G(J)->strempty);
  }
  UNUSED(rd);
}

static void LJ_FASTCALL recff_string_rep(jit_State *J, RecordFFData *rd)
{
  TRef str = lj_ir_tostr(J, J->base[0]);
  TRef rep = recff_string_int(J, J->base[1]);
  TRef hdr = recff_bufhdr(J), tr = hdr;
  UNUSED(rd);
  tr = lj_ir_call(J, IRCALL_lj_buf_putstr_rep, tr, str, rep);
  J->base[0] = emitir(IRTG(IR_BUFSTR, IRT_STR), tr, hdr);
}

static void LJ_FASTCALL recff_string_op(jit_State *J, RecordFFData *rd)
{
  TRef str = lj_ir_tostr(J, J->base[0]);
#ifdef STARVEJIT
  if (rd->data == IRCALL_lj_buf_putstr_lower ||
      rd->data == IRCALL_lj_buf_putstr_upper) {
    if (tref_isk(str)) {
      GCstr *ks = ir_kstr(IR(tref_ref(str)));
      GCstr *res = (rd->data == IRCALL_lj_buf_putstr_lower)
                     ? lj_str_lower_fast(J->L, ks)
                     : lj_str_upper_fast(J->L, ks);
      J->base[0] = lj_ir_kstr(J, res);
      return;
    }
    J->base[0] = lj_ir_call(J,
      (rd->data == IRCALL_lj_buf_putstr_lower)
        ? IRCALL_lj_str_lower_fast : IRCALL_lj_str_upper_fast,
      str);
    return;
  }
#endif
  {
    TRef hdr = recff_bufhdr(J);
    TRef tr = lj_ir_call(J, rd->data, hdr, str);
    J->base[0] = emitir(IRTG(IR_BUFSTR, IRT_STR), tr, hdr);
  }
}

static void LJ_FASTCALL recff_string_find(jit_State *J, RecordFFData *rd)
{
  TRef trstr = lj_ir_tostr(J, J->base[0]);
  TRef trpat = lj_ir_tostr(J, J->base[1]);
  TRef trlen = emitir(IRTI(IR_FLOAD), trstr, IRFL_STR_LEN);
  TRef tr0 = lj_ir_kint(J, 0);
  TRef trstart;
  GCstr *str = argv2str(J, &rd->argv[0]);
  GCstr *pat = argv2str(J, &rd->argv[1]);
  int32_t start;
  J->needsnap = 1;
  if (tref_isnil(J->base[2])) {
    trstart = lj_ir_kint(J, 1);
    start = 1;
  } else {
    trstart = lj_opt_narrow_toint(J, J->base[2]);
    start = argv2int(J, &rd->argv[2]);
  }
  trstart = recff_string_start(J, str, &start, trstart, trlen, tr0);
  if ((MSize)start <= str->len) {
    emitir(IRTGI(IR_ULE), trstart, trlen);
  } else {
    emitir(IRTGI(IR_UGT), trstart, trlen);
#if LJ_52
    J->base[0] = TREF_NIL;
    return;
#else
    trstart = trlen;
    start = str->len;
#endif
  }
  /* Fixed arg or no pattern matching chars? (Specialized to pattern string.) */
  if ((J->base[2] && tref_istruecond(J->base[3])) ||
      (emitir(IRTG(IR_EQ, IRT_STR), trpat, lj_ir_kstr(J, pat)),
       !lj_str_haspattern(pat))) {  /* Search for fixed string. */
    TRef trsptr = emitir(IRT(IR_STRREF, IRT_PGC), trstr, trstart);
    TRef trpptr = emitir(IRT(IR_STRREF, IRT_PGC), trpat, tr0);
    TRef trslen = emitir(IRTI(IR_SUB), trlen, trstart);
    TRef trplen = emitir(IRTI(IR_FLOAD), trpat, IRFL_STR_LEN);
    TRef tr = lj_ir_call(J, IRCALL_lj_str_find, trsptr, trpptr, trslen, trplen);
    TRef trp0 = lj_ir_kkptr(J, NULL);
    if (lj_str_find(strdata(str)+(MSize)start, strdata(pat),
		    str->len-(MSize)start, pat->len)) {
      TRef pos;
      emitir(IRTG(IR_NE, IRT_PGC), tr, trp0);
      /* Recompute offset. trsptr may not point into trstr after folding. */
      pos = emitir(IRTI(IR_ADD), emitir(IRTI(IR_SUB), tr, trsptr), trstart);
      J->base[0] = emitir(IRTI(IR_ADD), pos, lj_ir_kint(J, 1));
      J->base[1] = emitir(IRTI(IR_ADD), pos, trplen);
      rd->nres = 2;
    } else {
      emitir(IRTG(IR_EQ, IRT_PGC), tr, trp0);
      J->base[0] = TREF_NIL;
    }
  } else {  /* Search for pattern. */
#ifdef STARVEJIT
    /* Fast-path zero-capture end-anchored negated single-char patterns:
    **   "[^X]*$"  and  "[^X]+$"  (e.g. "[^/]*$" in SpawnPrefab)
    ** where X is any literal non-NUL, non-'%', non-']' byte.
    */
    if (pat->len == 6) {
      const char *pd = strdata(pat);
      if (pd[0] == '[' && pd[1] == '^' && pd[3] == ']' &&
          (pd[4] == '*' || pd[4] == '+') && pd[5] == '$' &&
          pd[2] != '\0' && pd[2] != '%' && pd[2] != ']') {
        int32_t ch = (int32_t)(uint8_t)pd[2];
        TRef trsptr = emitir(IRT(IR_STRREF, IRT_PGC), trstr, trstart);
        TRef trslen = emitir(IRTI(IR_SUB), trlen, trstart);
        TRef trofs = lj_ir_call(J, IRCALL_lj_str_find_notchar_end,
                                trsptr, trslen, lj_ir_kint(J, ch));
        if (pd[4] == '*') {
          TRef pos = emitir(IRTI(IR_ADD), trstart, trofs);
          J->base[0] = emitir(IRTI(IR_ADD), pos, lj_ir_kint(J, 1));
          J->base[1] = trlen;
          rd->nres = 2;
        } else {
          int32_t ofs = lj_str_find_notchar_end(strdata(str)+(MSize)start,
                                                str->len-(MSize)start, ch);
          if ((MSize)ofs < str->len - (MSize)start) {
            TRef pos = emitir(IRTI(IR_ADD), trstart, trofs);
            emitir(IRTGI(IR_ULT), trofs, trslen);
            J->base[0] = emitir(IRTI(IR_ADD), pos, lj_ir_kint(J, 1));
            J->base[1] = trlen;
            rd->nres = 2;
          } else {
            emitir(IRTGI(IR_UGE), trofs, trslen);
            J->base[0] = TREF_NIL;
          }
        }
        return;
      }
    }
#endif
    recff_nyiu(J, rd);
    return;
  }
}

static void recff_format(jit_State *J, RecordFFData *rd, TRef hdr, int sbufx)
{
  ptrdiff_t arg = sbufx;
  TRef tr = hdr, trfmt = lj_ir_tostr(J, J->base[arg]);
  GCstr *fmt = argv2str(J, &rd->argv[arg]);
  FormatState fs;
  SFormat sf;
  int nfmt = 0;
  /* Specialize to the format string. */
  emitir(IRTG(IR_EQ, IRT_STR), trfmt, lj_ir_kstr(J, fmt));
  lj_strfmt_init(&fs, strdata(fmt), fmt->len);
  while ((sf = lj_strfmt_parse(&fs, 1)) != STRFMT_EOF) {  /* Parse format. */
    TRef tra = sf == STRFMT_LIT ? 0 : J->base[++arg];
    TRef trsf = lj_ir_kint(J, (int32_t)sf);
    IRCallID id;
    switch (STRFMT_TYPE(sf)) {
    case STRFMT_LIT:
      tr = emitir(IRTG(IR_BUFPUT, IRT_PGC), tr,
		  lj_ir_kstr(J, lj_str_new(J->L, fs.str, fs.len)));
      break;
    case STRFMT_INT:
      id = IRCALL_lj_strfmt_putfnum_int;
    handle_int:
      if (!tref_isinteger(tra)) {
#if LJ_HASFFI
	if (tref_iscdata(tra)) {
	  tra = lj_crecord_loadiu64(J, tra, &rd->argv[arg]);
	  tr = lj_ir_call(J, IRCALL_lj_strfmt_putfxint, tr, trsf, tra);
	  break;
	}
#endif
	goto handle_num;
      }
      if (sf == STRFMT_INT) { /* Shortcut for plain %d. */
	tr = emitir(IRTG(IR_BUFPUT, IRT_PGC), tr,
		    emitir(IRT(IR_TOSTR, IRT_STR), tra, IRTOSTR_INT));
      } else {
#if LJ_HASFFI
	tra = emitir(IRT(IR_CONV, IRT_U64), tra,
		     (IRT_INT|(IRT_U64<<5)|((LJ_ABI_WIN && STRFMT_TYPE(sf) == STRFMT_UINT) ? 0 : IRCONV_SEXT)));
	tr = lj_ir_call(J, IRCALL_lj_strfmt_putfxint, tr, trsf, tra);
	lj_needsplit(J);
#else
	recff_nyiu(J, rd);  /* Don't bother working around this NYI. */
	return;
#endif
      }
      break;
    case STRFMT_UINT:
      id = IRCALL_lj_strfmt_putfnum_uint;
      goto handle_int;
    case STRFMT_NUM:
      id = IRCALL_lj_strfmt_putfnum;
    handle_num:
      tra = lj_ir_tonum(J, tra);
      tr = lj_ir_call(J, id, tr, trsf, tra);
      if (LJ_SOFTFP32) lj_needsplit(J);
      break;
    case STRFMT_STR:
      if (!tref_isstr(tra)) {
	recff_nyiu(J, rd);  /* NYI: __tostring and non-string types for %s. */
	/* NYI: also buffers. */
	return;
      }
      if (sf == STRFMT_STR && tref_isk(tra) &&
          !memchr(strdata(ir_kstr(IR(tref_ref(tra)))), 0, ir_kstr(IR(tref_ref(tra)))->len))
	tr = emitir(IRTG(IR_BUFPUT, IRT_PGC), tr, tra);
      else if ((sf & STRFMT_T_QUOTED))
	tr = lj_ir_call(J, IRCALL_lj_strfmt_putquoted, tr, tra);
      else
	tr = lj_ir_call(J, IRCALL_lj_strfmt_putfstr, tr, trsf, tra);
      break;
    case STRFMT_CHAR:
      tra = recff_string_int(J, tra);
      if (sf == STRFMT_CHAR && tref_isk(tra) && (uint8_t)IR(tref_ref(tra))->i)
	tr = emitir(IRTG(IR_BUFPUT, IRT_PGC), tr,
		    emitir(IRT(IR_TOSTR, IRT_STR), tra, IRTOSTR_CHAR));
      else
	tr = lj_ir_call(J, IRCALL_lj_strfmt_putfchar, tr, trsf, tra);
      break;
    case STRFMT_PTR:  /* NYI */
    case STRFMT_ERR:
    default:
      recff_nyiu(J, rd);
      return;
    }
    if (++nfmt > 100) lj_trace_err(J, LJ_TRERR_TRACEOV);
  }
  if (sbufx) {
    emitir(IRT(IR_USE, IRT_NIL), tr, 0);
  } else {
    J->base[0] = emitir(IRTG(IR_BUFSTR, IRT_STR), tr, hdr);
  }
}

static void LJ_FASTCALL recff_string_format(jit_State *J, RecordFFData *rd)
{
  recff_format(J, rd, recff_bufhdr(J), 0);
}

/* -- Buffer library fast functions --------------------------------------- */

#if LJ_HASBUFFER

static LJ_AINLINE TRef recff_sbufx_get_L(jit_State *J, TRef ud)
{
  return emitir(IRT(IR_FLOAD, IRT_PGC), ud, IRFL_SBUF_L);
}

static LJ_AINLINE void recff_sbufx_set_L(jit_State *J, TRef ud, TRef val)
{
  TRef fref = emitir(IRT(IR_FREF, IRT_PGC), ud, IRFL_SBUF_L);
  emitir(IRT(IR_FSTORE, IRT_PGC), fref, val);
}

static LJ_AINLINE TRef recff_sbufx_get_ptr(jit_State *J, TRef ud, IRFieldID fl)
{
  return emitir(IRT(IR_FLOAD, IRT_PTR), ud, fl);
}

static LJ_AINLINE void recff_sbufx_set_ptr(jit_State *J, TRef ud, IRFieldID fl, TRef val)
{
  TRef fref = emitir(IRT(IR_FREF, IRT_PTR), ud, fl);
  emitir(IRT(IR_FSTORE, IRT_PTR), fref, val);
}

static LJ_AINLINE TRef recff_sbufx_len(jit_State *J, TRef trr, TRef trw)
{
  TRef len = emitir(IRT(IR_SUB, IRT_INTP), trw, trr);
  if (LJ_64)
    len = emitir(IRTI(IR_CONV), len, (IRT_INT<<5)|IRT_INTP|IRCONV_NONE);
  return len;
}

/* Emit typecheck for string buffer. */
static TRef recff_sbufx_check(jit_State *J, RecordFFData *rd, ptrdiff_t arg)
{
  TRef trtype, ud = J->base[arg];
  if (!tvisbuf(&rd->argv[arg])) lj_trace_err(J, LJ_TRERR_BADTYPE);
  trtype = emitir(IRT(IR_FLOAD, IRT_U8), ud, IRFL_UDATA_UDTYPE);
  emitir(IRTGI(IR_EQ), trtype, lj_ir_kint(J, UDTYPE_BUFFER));
  J->needsnap = 1;
  return ud;
}

/* Emit BUFHDR for write to extended string buffer. */
static TRef recff_sbufx_write(jit_State *J, TRef ud)
{
  TRef trbuf = emitir(IRT(IR_ADD, IRT_PGC), ud, lj_ir_kintpgc(J, sizeof(GCudata)));
  return emitir(IRT(IR_BUFHDR, IRT_PGC), trbuf, IRBUFHDR_WRITE);
}

/* Check for integer in range for the buffer API. */
static TRef recff_sbufx_checkint(jit_State *J, RecordFFData *rd, ptrdiff_t arg)
{
  TRef tr = J->base[arg];
  TRef trlim = lj_ir_kint(J, LJ_MAX_BUF);
  if (tref_isinteger(tr)) {
    emitir(IRTGI(IR_ULE), tr, trlim);
  } else if (tref_isnum(tr)) {
    tr = emitir(IRTI(IR_CONV), tr, IRCONV_INT_NUM|IRCONV_ANY);
    emitir(IRTGI(IR_ULE), tr, trlim);
#if LJ_HASFFI
  } else if (tref_iscdata(tr)) {
    tr = lj_crecord_loadiu64(J, tr, &rd->argv[arg]);
    emitir(IRTG(IR_ULE, IRT_U64), tr, lj_ir_kint64(J, LJ_MAX_BUF));
    tr = emitir(IRTI(IR_CONV), tr, (IRT_INT<<5)|IRT_I64|IRCONV_NONE);
#else
    UNUSED(rd);
#endif
  } else {
    lj_trace_err(J, LJ_TRERR_BADTYPE);
  }
  return tr;
}

static void LJ_FASTCALL recff_buffer_method_reset(jit_State *J, RecordFFData *rd)
{
  TRef ud = recff_sbufx_check(J, rd, 0);
  SBufExt *sbx = bufV(&rd->argv[0]);
  int iscow = (int)sbufiscow(sbx);
  TRef trl = recff_sbufx_get_L(J, ud);
  TRef trcow = emitir(IRT(IR_BAND, IRT_IGC), trl, lj_ir_kintpgc(J, SBUF_FLAG_COW));
  TRef zeropgc = lj_ir_kintpgc(J, 0);
  emitir(IRTG(iscow ? IR_NE : IR_EQ, IRT_IGC), trcow, zeropgc);
  if (iscow) {
    TRef zerop = lj_ir_kintp(J, 0);
    trl = emitir(IRT(IR_BXOR, IRT_IGC), trl, lj_ir_kintpgc(J, SBUF_FLAG_COW));
    recff_sbufx_set_ptr(J, ud, IRFL_SBUF_W, zerop);
    recff_sbufx_set_ptr(J, ud, IRFL_SBUF_E, zerop);
    recff_sbufx_set_ptr(J, ud, IRFL_SBUF_B, zerop);
    recff_sbufx_set_L(J, ud, trl);
    emitir(IRT(IR_FSTORE, IRT_PGC),
	   emitir(IRT(IR_FREF, IRT_PGC), ud, IRFL_SBUF_REF), zeropgc);
    recff_sbufx_set_ptr(J, ud, IRFL_SBUF_R, zerop);
  } else {
    TRef trb = recff_sbufx_get_ptr(J, ud, IRFL_SBUF_B);
    recff_sbufx_set_ptr(J, ud, IRFL_SBUF_W, trb);
    recff_sbufx_set_ptr(J, ud, IRFL_SBUF_R, trb);
  }
}

static void LJ_FASTCALL recff_buffer_method_skip(jit_State *J, RecordFFData *rd)
{
  TRef ud = recff_sbufx_check(J, rd, 0);
  TRef trr = recff_sbufx_get_ptr(J, ud, IRFL_SBUF_R);
  TRef trw = recff_sbufx_get_ptr(J, ud, IRFL_SBUF_W);
  TRef len = recff_sbufx_len(J, trr, trw);
  TRef trn = recff_sbufx_checkint(J, rd, 1);
  len = emitir(IRTI(IR_MIN), len, trn);
  trr = emitir(IRT(IR_ADD, IRT_PTR), trr, len);
  recff_sbufx_set_ptr(J, ud, IRFL_SBUF_R, trr);
}

static void LJ_FASTCALL recff_buffer_method_set(jit_State *J, RecordFFData *rd)
{
  TRef ud = recff_sbufx_check(J, rd, 0);
  TRef trbuf = recff_sbufx_write(J, ud);
  TRef tr = J->base[1];
  if (tref_isstr(tr)) {
    TRef trp = emitir(IRT(IR_STRREF, IRT_PGC), tr, lj_ir_kint(J, 0));
    TRef len = emitir(IRTI(IR_FLOAD), tr, IRFL_STR_LEN);
    IRIns *irp = IR(tref_ref(trp));
    /* trp must point into the anchored obj, even after folding. */
    if (irp->o == IR_STRREF)
      tr = irp->op1;
    else if (!tref_isk(tr))
      trp = emitir(IRT(IR_ADD, IRT_PGC), tr, lj_ir_kintpgc(J, sizeof(GCstr)));
    lj_ir_call(J, IRCALL_lj_bufx_set, trbuf, trp, len, tr);
#if LJ_HASFFI
  } else if (tref_iscdata(tr)) {
    TRef trp = lj_crecord_topcvoid(J, tr, &rd->argv[1]);
    TRef len = recff_sbufx_checkint(J, rd, 2);
    lj_ir_call(J, IRCALL_lj_bufx_set, trbuf, trp, len, tr);
#endif
  }  /* else: Interpreter will throw. */
}

static void LJ_FASTCALL recff_buffer_method_put(jit_State *J, RecordFFData *rd)
{
  TRef ud = recff_sbufx_check(J, rd, 0);
  TRef trbuf = recff_sbufx_write(J, ud);
  TRef tr;
  ptrdiff_t arg;
  if (!J->base[1]) return;
  for (arg = 1; (tr = J->base[arg]); arg++) {
    if (tref_isudata(tr)) {
      TRef ud2 = recff_sbufx_check(J, rd, arg);
      emitir(IRTG(IR_NE, IRT_PGC), ud, ud2);
    }
  }
  for (arg = 1; (tr = J->base[arg]); arg++) {
    if (tref_isstr(tr)) {
      trbuf = emitir(IRTG(IR_BUFPUT, IRT_PGC), trbuf, tr);
    } else if (tref_isnumber(tr)) {
      trbuf = emitir(IRTG(IR_BUFPUT, IRT_PGC), trbuf,
		     emitir(IRT(IR_TOSTR, IRT_STR), tr,
			    tref_isnum(tr) ? IRTOSTR_NUM : IRTOSTR_INT));
    } else if (tref_isudata(tr)) {
      TRef trr = recff_sbufx_get_ptr(J, tr, IRFL_SBUF_R);
      TRef trw = recff_sbufx_get_ptr(J, tr, IRFL_SBUF_W);
      TRef len = recff_sbufx_len(J, trr, trw);
      trbuf = lj_ir_call(J, IRCALL_lj_buf_putmem, trbuf, trr, len);
    } else {
      recff_nyiu(J, rd);
      return;
    }
  }
  emitir(IRT(IR_USE, IRT_NIL), trbuf, 0);
}

static void LJ_FASTCALL recff_buffer_method_putf(jit_State *J, RecordFFData *rd)
{
  TRef ud = recff_sbufx_check(J, rd, 0);
  TRef trbuf = recff_sbufx_write(J, ud);
  recff_format(J, rd, trbuf, 1);
}

static void LJ_FASTCALL recff_buffer_method_get(jit_State *J, RecordFFData *rd)
{
  TRef ud = recff_sbufx_check(J, rd, 0);
  TRef trr = recff_sbufx_get_ptr(J, ud, IRFL_SBUF_R);
  TRef trw = recff_sbufx_get_ptr(J, ud, IRFL_SBUF_W);
  TRef tr;
  ptrdiff_t arg;
  if (!J->base[1]) { J->base[1] = TREF_NIL; J->base[2] = 0; }
  for (arg = 0; (tr = J->base[arg+1]); arg++) {
    if (!tref_isnil(tr)) {
      J->base[arg+1] = recff_sbufx_checkint(J, rd, arg+1);
    }
  }
  for (arg = 0; (tr = J->base[arg+1]); arg++) {
    TRef len = recff_sbufx_len(J, trr, trw);
    if (tref_isnil(tr)) {
      J->base[arg] = emitir(IRT(IR_XSNEW, IRT_STR), trr, len);
      trr = trw;
    } else {
      TRef tru;
      len = emitir(IRTI(IR_MIN), len, tr);
      tru = emitir(IRT(IR_ADD, IRT_PTR), trr, len);
      J->base[arg] = emitir(IRT(IR_XSNEW, IRT_STR), trr, len);
      trr = tru;  /* Doing the ADD before the SNEW generates better code. */
    }
    recff_sbufx_set_ptr(J, ud, IRFL_SBUF_R, trr);
  }
  rd->nres = arg;
}

static void LJ_FASTCALL recff_buffer_method___tostring(jit_State *J, RecordFFData *rd)
{
  TRef ud = recff_sbufx_check(J, rd, 0);
  TRef trr = recff_sbufx_get_ptr(J, ud, IRFL_SBUF_R);
  TRef trw = recff_sbufx_get_ptr(J, ud, IRFL_SBUF_W);
  J->base[0] = emitir(IRT(IR_XSNEW, IRT_STR), trr, recff_sbufx_len(J, trr, trw));
}

static void LJ_FASTCALL recff_buffer_method___len(jit_State *J, RecordFFData *rd)
{
  TRef ud = recff_sbufx_check(J, rd, 0);
  TRef trr = recff_sbufx_get_ptr(J, ud, IRFL_SBUF_R);
  TRef trw = recff_sbufx_get_ptr(J, ud, IRFL_SBUF_W);
  J->base[0] = recff_sbufx_len(J, trr, trw);
}

#if LJ_HASFFI
static void LJ_FASTCALL recff_buffer_method_putcdata(jit_State *J, RecordFFData *rd)
{
  TRef ud = recff_sbufx_check(J, rd, 0);
  TRef trbuf = recff_sbufx_write(J, ud);
  TRef tr = lj_crecord_topcvoid(J, J->base[1], &rd->argv[1]);
  TRef len = recff_sbufx_checkint(J, rd, 2);
  trbuf = lj_ir_call(J, IRCALL_lj_buf_putmem, trbuf, tr, len);
  emitir(IRT(IR_USE, IRT_NIL), trbuf, 0);
}

static void LJ_FASTCALL recff_buffer_method_reserve(jit_State *J, RecordFFData *rd)
{
  TRef ud = recff_sbufx_check(J, rd, 0);
  TRef trbuf = recff_sbufx_write(J, ud);
  TRef trsz = recff_sbufx_checkint(J, rd, 1);
  J->base[1] = lj_ir_call(J, IRCALL_lj_bufx_more, trbuf, trsz);
  J->base[0] = lj_crecord_topuint8(J, recff_sbufx_get_ptr(J, ud, IRFL_SBUF_W));
  rd->nres = 2;
}

static void LJ_FASTCALL recff_buffer_method_commit(jit_State *J, RecordFFData *rd)
{
  TRef ud = recff_sbufx_check(J, rd, 0);
  TRef len = recff_sbufx_checkint(J, rd, 1);
  TRef trw = recff_sbufx_get_ptr(J, ud, IRFL_SBUF_W);
  TRef tre = recff_sbufx_get_ptr(J, ud, IRFL_SBUF_E);
  TRef left = emitir(IRT(IR_SUB, IRT_INTP), tre, trw);
  if (LJ_64)
    left = emitir(IRTI(IR_CONV), left, (IRT_INT<<5)|IRT_INTP|IRCONV_NONE);
  emitir(IRTGI(IR_ULE), len, left);
  trw = emitir(IRT(IR_ADD, IRT_PTR), trw, len);
  recff_sbufx_set_ptr(J, ud, IRFL_SBUF_W, trw);
}

static void LJ_FASTCALL recff_buffer_method_ref(jit_State *J, RecordFFData *rd)
{
  TRef ud = recff_sbufx_check(J, rd, 0);
  TRef trr = recff_sbufx_get_ptr(J, ud, IRFL_SBUF_R);
  TRef trw = recff_sbufx_get_ptr(J, ud, IRFL_SBUF_W);
  J->base[0] = lj_crecord_topuint8(J, trr);
  J->base[1] = recff_sbufx_len(J, trr, trw);
  rd->nres = 2;
}
#endif

static void LJ_FASTCALL recff_buffer_method_encode(jit_State *J, RecordFFData *rd)
{
  TRef ud = recff_sbufx_check(J, rd, 0);
  TRef trbuf = recff_sbufx_write(J, ud);
  TRef tmp = recff_tmpref(J, J->base[1], IRTMPREF_IN1);
  lj_ir_call(J, IRCALL_lj_serialize_put, trbuf, tmp);
  /* No IR_USE needed, since the call is a store. */
}

static void LJ_FASTCALL recff_buffer_method_decode(jit_State *J, RecordFFData *rd)
{
  TRef ud = recff_sbufx_check(J, rd, 0);
  TRef trbuf = recff_sbufx_write(J, ud);
  TRef tmp = recff_tmpref(J, TREF_NIL, IRTMPREF_OUT1);
  TRef trr = lj_ir_call(J, IRCALL_lj_serialize_get, trbuf, tmp);
  IRType t = (IRType)lj_serialize_peektype(bufV(&rd->argv[0]));
  /* No IR_USE needed, since the call is a store. */
  J->base[0] = lj_record_vload(J, tmp, 0, t);
  /* The sbx->r store must be after the VLOAD type check, in case it fails. */
  recff_sbufx_set_ptr(J, ud, IRFL_SBUF_R, trr);
}

static void LJ_FASTCALL recff_buffer_encode(jit_State *J, RecordFFData *rd)
{
  TRef tmp = recff_tmpref(J, J->base[0], IRTMPREF_IN1);
  J->base[0] = lj_ir_call(J, IRCALL_lj_serialize_encode, tmp);
  /* IR_USE needed for IR_CALLA, because the encoder may throw non-OOM. */
  emitir(IRT(IR_USE, IRT_NIL), J->base[0], 0);
  UNUSED(rd);
}

static void LJ_FASTCALL recff_buffer_decode(jit_State *J, RecordFFData *rd)
{
  if (tvisstr(&rd->argv[0])) {
    GCstr *str = strV(&rd->argv[0]);
    SBufExt sbx;
    IRType t;
    TRef tmp = recff_tmpref(J, TREF_NIL, IRTMPREF_OUT1);
    TRef tr = lj_ir_call(J, IRCALL_lj_serialize_decode, tmp, J->base[0]);
    /* IR_USE needed for IR_CALLA, because the decoder may throw non-OOM.
    ** That's why IRCALL_lj_serialize_decode needs a fake INT result.
    */
    emitir(IRT(IR_USE, IRT_NIL), tr, 0);
    memset(&sbx, 0, sizeof(SBufExt));
    lj_bufx_set_cow(J->L, &sbx, strdata(str), str->len);
    t = (IRType)lj_serialize_peektype(&sbx);
    J->base[0] = lj_record_vload(J, tmp, 0, t);
  }  /* else: Interpreter will throw. */
}

#endif

/* -- Table library fast functions ---------------------------------------- */

static void LJ_FASTCALL recff_table_insert(jit_State *J, RecordFFData *rd)
{
  RecordIndex ix;
  ix.tab = J->base[0];
  ix.val = J->base[1];
  rd->nres = 0;
  if (tref_istab(ix.tab) && ix.val) {
    if (!J->base[2]) {  /* Simple push: t[#t+1] = v */
      TRef trlen = emitir(IRTI(IR_ALEN), ix.tab, TREF_NIL);
      GCtab *t = tabV(&rd->argv[0]);
      ix.key = emitir(IRTI(IR_ADD), trlen, lj_ir_kint(J, 1));
      settabV(J->L, &ix.tabv, t);
      setintV(&ix.keyv, lj_tab_len(t) + 1);
      ix.idxchain = 0;
      lj_record_idx(J, &ix);  /* Set new value. */
    } else {  /* Complex case: insert in the middle. */
      recff_nyiu(J, rd);
      return;
    }
  }  /* else: Interpreter will throw. */
}

#ifdef STARVEJIT
static void LJ_FASTCALL recff_table_remove(jit_State *J, RecordFFData *rd)
{
  TRef trtab = J->base[0];
  GCtab *t;
  int32_t len, pos;
  TRef trlen, trpos;
  int has_pos;
  if (!tref_istab(trtab))
    return;  /* Interpreter will throw bad arg #1. */
  t = tabV(&rd->argv[0]);
  len = (int32_t)lj_tab_len(t);
  has_pos = (J->base[1] && !tref_isnil(J->base[1]));
  trlen = emitir(IRTI(IR_ALEN), trtab, TREF_NIL);
  if (has_pos) {
    pos = argv2int(J, &rd->argv[1]);
    trpos = lj_opt_narrow_toint(J, J->base[1]);
  } else {
    pos = len;
    trpos = trlen;
  }
  if (pos < 1 || pos > len) {
    if (!has_pos)
      emitir(IRTGI(IR_EQ), trlen, lj_ir_kint(J, 0));
    else if (pos < 1)
      emitir(IRTGI(IR_LT), trpos, lj_ir_kint(J, 1));
    else
      emitir(IRTGI(IR_GT), trpos, trlen);
    rd->nres = 0;
    return;
  }
  if ((uint32_t)len >= t->asize) {
    /* Rare hash-part element removal: fall back to native C implementation. */
    recff_nyiu(J, rd);
    return;
  }
  {
    TRef asize, array;
    int need_res = (results_wanted(J) != 0);
    if (!has_pos) {
      emitir(IRTGI(IR_GT), trlen, lj_ir_kint(J, 0));
    } else {
      emitir(IRTGI(IR_GE), trpos, lj_ir_kint(J, 1));
      if (pos == len)
        emitir(IRTGI(IR_EQ), trpos, trlen);
      else if (pos + 1 == len)
        emitir(IRTGI(IR_EQ), emitir(IRTI(IR_ADD), trpos, lj_ir_kint(J, 1)), trlen);
      else
        emitir(IRTGI(IR_LT), trpos, trlen);
    }
    asize = emitir(IRTI(IR_FLOAD), trtab, IRFL_TAB_ASIZE);
    emitir(IRTGI(IR_ABC), asize, trlen);
    if (pos == len) {
      /* O(1) pure-IR pop from end: zero loops, zero C calls! */
      TRef aref;
      array = emitir(IRT(IR_FLOAD, IRT_PGC), trtab, IRFL_TAB_ARRAY);
      aref = emitir(IRT(IR_AREF, IRT_PGC), array, trlen);
      if (need_res) {
        IRType vt = itype2irt(arrayslot(t, len));
        TRef val = emitir(IRTG(IR_ALOAD, vt), aref, 0);
        J->base[0] = irtype_ispri(vt) ? TREF_PRI(vt) : val;
        rd->nres = 1;
      } else {
        rd->nres = 0;
      }
      emitir(IRT(IR_ASTORE, IRT_NIL), aref, TREF_NIL);
      J->needsnap = 1;
    } else if (pos + 1 == len) {
      /* R31A-P4c: Inline 1-element shift (pos + 1 == len): 3 pure IR ops,
      ** zero IRCALL_lj_tab_remove_shift, zero IR_CALLS alias barrier! */
      TRef aref_pos, aref_len, v_end;
      IRType vt_end;
      array = emitir(IRT(IR_FLOAD, IRT_PGC), trtab, IRFL_TAB_ARRAY);
      aref_pos = emitir(IRT(IR_AREF, IRT_PGC), array, trpos);
      aref_len = emitir(IRT(IR_AREF, IRT_PGC), array, trlen);
      if (need_res) {
        IRType vt = itype2irt(arrayslot(t, pos));
        TRef val = emitir(IRTG(IR_ALOAD, vt), aref_pos, 0);
        J->base[0] = irtype_ispri(vt) ? TREF_PRI(vt) : val;
        rd->nres = 1;
      } else {
        rd->nres = 0;
      }
      vt_end = itype2irt(arrayslot(t, len));
      v_end = emitir(IRTG(IR_ALOAD, vt_end), aref_len, 0);
      if (irtype_ispri(vt_end)) v_end = TREF_PRI(vt_end);
      emitir(IRT(IR_ASTORE, vt_end), aref_pos, v_end);
      emitir(IRT(IR_ASTORE, IRT_NIL), aref_len, TREF_NIL);
      J->needsnap = 1;
    } else {
      /* Middle array removal: optional ALOAD before shift, then memmove C helper. */
      if (need_res) {
        TRef aref;
        IRType vt = itype2irt(arrayslot(t, pos));
        array = emitir(IRT(IR_FLOAD, IRT_PGC), trtab, IRFL_TAB_ARRAY);
        aref = emitir(IRT(IR_AREF, IRT_PGC), array, trpos);
        {
          TRef val = emitir(IRTG(IR_ALOAD, vt), aref, 0);
          J->base[0] = irtype_ispri(vt) ? TREF_PRI(vt) : val;
        }
        rd->nres = 1;
      } else {
        rd->nres = 0;
      }
      lj_ir_call(J, IRCALL_lj_tab_remove_shift, trtab, trpos, trlen);
      J->needsnap = 1;
    }
  }
}
#endif

static void LJ_FASTCALL recff_table_concat(jit_State *J, RecordFFData *rd)
{
  TRef tab = J->base[0];
  if (tref_istab(tab)) {
    TRef sep = !tref_isnil(J->base[1]) ?
	       lj_ir_tostr(J, J->base[1]) : lj_ir_knull(J, IRT_STR);
    TRef tri = (J->base[1] && !tref_isnil(J->base[2])) ?
	       lj_opt_narrow_toint(J, J->base[2]) : lj_ir_kint(J, 1);
    TRef tre = (J->base[1] && J->base[2] && !tref_isnil(J->base[3])) ?
	       lj_opt_narrow_toint(J, J->base[3]) :
	       emitir(IRTI(IR_ALEN), tab, TREF_NIL);
    TRef hdr = recff_bufhdr(J);
    TRef tr = lj_ir_call(J, IRCALL_lj_buf_puttab, hdr, tab, sep, tri, tre);
    emitir(IRTG(IR_NE, IRT_PTR), tr, lj_ir_kptr(J, NULL));
    J->base[0] = emitir(IRTG(IR_BUFSTR, IRT_STR), tr, hdr);
  }  /* else: Interpreter will throw. */
  UNUSED(rd);
}

static void LJ_FASTCALL recff_table_new(jit_State *J, RecordFFData *rd)
{
  TRef tra = lj_opt_narrow_toint(J, J->base[0]);
  TRef trh = lj_opt_narrow_toint(J, J->base[1]);
  if (tref_isk(tra) && tref_isk(trh)) {
    int32_t a = IR(tref_ref(tra))->i;
    if (a < 0x7fff) {
      uint32_t hbits = hsize2hbits(IR(tref_ref(trh))->i);
      a = a > 0 ? a+1 : 0;
      J->base[0] = emitir(IRTG(IR_TNEW, IRT_TAB), (uint32_t)a, hbits);
      return;
    }
  }
  J->base[0] = lj_ir_call(J, IRCALL_lj_tab_new_ah, tra, trh);
  UNUSED(rd);
}

static void LJ_FASTCALL recff_table_clear(jit_State *J, RecordFFData *rd)
{
  TRef tr = J->base[0];
  if (tref_istab(tr)) {
    rd->nres = 0;
#ifdef STARVEJIT
    if (J2G(J)->sj_prop_env != NULL) {
      if (tabV(&rd->argv[0]) == J2G(J)->sj_prop_env)
        emitir(IRT(IR_XSTORE, IRT_U8),
               lj_ir_kptr(J, &J2G(J)->sj_prop_builtins_ok), lj_ir_kint(J, 0));
      else
        emitir(IRTG(IR_NE, IRT_TAB), tr, lj_ir_ktab(J, J2G(J)->sj_prop_env));
    }
    if (J2G(J)->sj_g_std_env != NULL && J2G(J)->sj_g_std_epoch == 0) {
      if (tabV(&rd->argv[0]) == J2G(J)->sj_g_std_env)
        emitir(IRT(IR_XSTORE, IRT_U8),
               lj_ir_kptr(J, &J2G(J)->sj_g_std_epoch), lj_ir_kint(J, 1));
      else
        emitir(IRTG(IR_NE, IRT_TAB), tr, lj_ir_ktab(J, J2G(J)->sj_g_std_env));
    }
#endif
    lj_ir_call(J, IRCALL_lj_tab_clear, tr);
    J->needsnap = 1;
  }  /* else: Interpreter will throw. */
}

/* -- I/O library fast functions ------------------------------------------ */

/* Get FILE* for I/O function. Any I/O error aborts recording, so there's
** no need to encode the alternate cases for any of the guards.
*/
static TRef recff_io_fp(jit_State *J, TRef *udp, int32_t id)
{
  TRef tr, ud, fp;
  if (id) {  /* io.func() */
    ud = lj_ir_ggfload(J, IRT_UDATA, GG_OFS(g.gcroot[id]));
  } else {  /* fp:method() */
    ud = J->base[0];
    if (!tref_isudata(ud))
      lj_trace_err(J, LJ_TRERR_BADTYPE);
    tr = emitir(IRT(IR_FLOAD, IRT_U8), ud, IRFL_UDATA_UDTYPE);
    emitir(IRTGI(IR_EQ), tr, lj_ir_kint(J, UDTYPE_IO_FILE));
  }
  *udp = ud;
  fp = emitir(IRT(IR_FLOAD, IRT_PTR), ud, IRFL_UDATA_FILE);
  emitir(IRTG(IR_NE, IRT_PTR), fp, lj_ir_knull(J, IRT_PTR));
  return fp;
}

static void LJ_FASTCALL recff_io_write(jit_State *J, RecordFFData *rd)
{
  TRef ud, fp = recff_io_fp(J, &ud, rd->data);
  TRef zero = lj_ir_kint(J, 0);
  TRef one = lj_ir_kint(J, 1);
  ptrdiff_t i = rd->data == 0 ? 1 : 0;
  for (; J->base[i]; i++) {
    TRef str = lj_ir_tostr(J, J->base[i]);
    TRef buf = emitir(IRT(IR_STRREF, IRT_PGC), str, zero);
    TRef len = emitir(IRTI(IR_FLOAD), str, IRFL_STR_LEN);
    if (tref_isk(len) && IR(tref_ref(len))->i == 1) {
      IRIns *irs = IR(tref_ref(str));
      TRef tr = (irs->o == IR_TOSTR && irs->op2 == IRTOSTR_CHAR) ?
		irs->op1 :
		emitir(IRT(IR_XLOAD, IRT_U8), buf, IRXLOAD_READONLY);
      tr = lj_ir_call(J, IRCALL_fputc, tr, fp);
      if (results_wanted(J) != 0)  /* Check result only if not ignored. */
	emitir(IRTGI(IR_NE), tr, lj_ir_kint(J, -1));
    } else {
      TRef tr = lj_ir_call(J, IRCALL_fwrite, buf, one, len, fp);
      if (results_wanted(J) != 0)  /* Check result only if not ignored. */
	emitir(IRTGI(IR_EQ), tr, len);
    }
  }
  J->base[0] = LJ_52 ? ud : TREF_TRUE;
}

static void LJ_FASTCALL recff_io_flush(jit_State *J, RecordFFData *rd)
{
  TRef ud, fp = recff_io_fp(J, &ud, rd->data);
  TRef tr = lj_ir_call(J, IRCALL_fflush, fp);
  if (results_wanted(J) != 0)  /* Check result only if not ignored. */
    emitir(IRTGI(IR_EQ), tr, lj_ir_kint(J, 0));
  J->base[0] = TREF_TRUE;
}

/* -- Debug library fast functions ---------------------------------------- */

static void LJ_FASTCALL recff_debug_getmetatable(jit_State *J, RecordFFData *rd)
{
  GCtab *mt;
  TRef mtref;
  TRef tr = J->base[0];
  if (tref_istab(tr)) {
    mt = tabref(tabV(&rd->argv[0])->metatable);
    mtref = emitir(IRT(IR_FLOAD, IRT_TAB), tr, IRFL_TAB_META);
  } else if (tref_isudata(tr)) {
    mt = tabref(udataV(&rd->argv[0])->metatable);
    mtref = emitir(IRT(IR_FLOAD, IRT_TAB), tr, IRFL_UDATA_META);
  } else {
    mt = tabref(basemt_obj(J2G(J), &rd->argv[0]));
    J->base[0] = mt ? lj_ir_ktab(J, mt) : TREF_NIL;
    return;
  }
  emitir(IRTG(mt ? IR_NE : IR_EQ, IRT_TAB), mtref, lj_ir_knull(J, IRT_TAB));
  J->base[0] = mt ? mtref : TREF_NIL;
}

/* -- Record calls to fast functions -------------------------------------- */

#include "lj_recdef.h"

static uint32_t recdef_lookup(GCfunc *fn)
{
  if (fn->c.ffid < sizeof(recff_idmap)/sizeof(recff_idmap[0]))
    return recff_idmap[fn->c.ffid];
  else
    return 0;
}

/* Record entry to a fast function or C function. */
void lj_ffrecord_func(jit_State *J)
{
  RecordFFData rd;
  uint32_t m = recdef_lookup(J->fn);
  rd.data = m & 0xff;
  rd.nres = 1;  /* Default is one result. */
  rd.argv = J->L->base;
#ifdef STARVEJIT
  /* Restore argument invariant (lines 50-51) on side traces starting at a
  ** function header (BC_FUNCC/BC_FUNCCW/fastfunc): snapshot_slots() omits
  ** unmodified non-inherited SLOADs, leaving J->base[i] == 0 after replay.
  ** Zero-cost no-op when rec_call_setup() already loaded all arguments. */
  {
    BCReg s;
    for (s = 0; s < J->maxslot; s++)
      if (!J->base[s]) (void)lj_record_sload(J, (int32_t)s);
  }
#endif
  J->base[J->maxslot] = 0;  /* Mark end of arguments. */
  (recff_func[m >> 8])(J, &rd);  /* Call recff_* handler. */
  if (rd.nres >= 0) {
    if (J->postproc == LJ_POST_NONE) J->postproc = LJ_POST_FFRETRY;
    lj_record_ret(J, 0, rd.nres);
  }
}

#undef IR
#undef emitir

#endif
