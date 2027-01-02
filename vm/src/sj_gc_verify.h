/*
** StarveJIT Verifier #5: Heap & GC Write-Barrier Graph Verifier
**
** Strictly compiled under #ifdef SJ_VERIFIER (zero production overhead).
** Hooks at:
**   1. End of atomic2() in lj_gc.c (after gc_clearweak, before white flip)
**   2. End of gc_minor() in lj_gc.c (after gc_clearweak, before minor sweep)
**   3. Start of close_state() in lj_state.c (before lj_func_closeuv / freeall)
**
** Verifies:
**   - Tri-color invariant: NO black (or surviving non-white at atomic/minor
**     safepoint) object may point to any white/dead child (excluding strempty
**     and weak GCROOT_FFI_FIN cdata keys).
**   - Root integrity: mainthread, vmthread, registry, g->gcroot[],
**     ctype_ctsG(g)->miscmap & ->L, SJShape key strings, template pool.
**   - Live trace & SJPIC integrity: every active trace in J->trace[1..N-1]
**     is marked non-white and all IR_KGC, startpt, link/nextroot/nextside,
**     and SJPIC hubs/anchors/entry_tr targets are valid and non-white.
**
** Environment knobs:
**   SJ_GC_VERIFY=0      disable verifier (default: 1 in SJ_VERIFIER builds)
**   SJ_GC_VERIFY_LOG=1  print summary counters at process exit
*/

#ifndef SJ_GC_VERIFY_H
#define SJ_GC_VERIFY_H

#ifdef SJ_VERIFIER

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

enum {
  SJ_GCV_POST_ATOMIC = 1,
  SJ_GCV_POST_MINOR  = 2,
  SJ_GCV_CLOSE_STATE = 3,
  SJ_GCV_MANUAL      = 4
};

typedef struct SJGCVerifyStats {
  uint64_t checks;
  uint64_t objs_walked;
  uint64_t edges_checked;
  uint64_t traces_checked;
  uint64_t failures;
} SJGCVerifyStats;

static SJGCVerifyStats g_sj_gcv_stats;
static int g_sj_gcv_inited = 0;
static int g_sj_gcv_enabled = 1;
static int g_sj_gcv_log = 0;
static int g_sj_gcv_nonfatal = 0;
static uint64_t g_sj_gcv_nonfatal_hits = 0;

static void sj_gcv_atexit(void)
{
  if (g_sj_gcv_log || g_sj_gcv_stats.failures > 0) {
    fprintf(stderr,
            "[SJ-GC-VERIFY] checks=%llu objs=%llu edges=%llu traces=%llu failures=%llu\n",
            (unsigned long long)g_sj_gcv_stats.checks,
            (unsigned long long)g_sj_gcv_stats.objs_walked,
            (unsigned long long)g_sj_gcv_stats.edges_checked,
            (unsigned long long)g_sj_gcv_stats.traces_checked,
            (unsigned long long)g_sj_gcv_stats.failures);
  }
}

static void sj_gcv_init_once(void)
{
  if (g_sj_gcv_inited) return;
  g_sj_gcv_inited = 1;
  {
    const char *e = getenv("SJ_GC_VERIFY");
    if (e && e[0] == '0' && e[1] == '\0') g_sj_gcv_enabled = 0;
    const char *l = getenv("SJ_GC_VERIFY_LOG");
    if (l && l[0] && l[0] != '0') g_sj_gcv_log = 1;
  }
  atexit(sj_gcv_atexit);
}

static const char *sj_gcv_mode_name(int mode)
{
  switch (mode) {
  case SJ_GCV_POST_ATOMIC: return "post_atomic";
  case SJ_GCV_POST_MINOR:  return "post_minor";
  case SJ_GCV_CLOSE_STATE: return "close_state";
  case SJ_GCV_MANUAL:      return "manual";
  default:                 return "unknown";
  }
}

static const char *sj_gcv_gct_name(uint8_t gct)
{
  switch (gct) {
  case (uint8_t)~LJ_TSTR:    return "str";
  case (uint8_t)~LJ_TUPVAL:  return "upval";
  case (uint8_t)~LJ_TTHREAD: return "thread";
  case (uint8_t)~LJ_TPROTO:  return "proto";
  case (uint8_t)~LJ_TFUNC:   return "func";
  case (uint8_t)~LJ_TTRACE:  return "trace";
  case (uint8_t)~LJ_TCDATA:  return "cdata";
  case (uint8_t)~LJ_TTAB:    return "tab";
  case (uint8_t)~LJ_TUDATA:  return "udata";
  default:                   return "INVALID";
  }
}

static int sj_gcv_valid_gct(uint8_t gct)
{
  return gct >= (uint8_t)~LJ_TSTR && gct <= (uint8_t)~LJ_TUDATA;
}

static void sj_gcv_fail(int mode, const char *kind,
                        const void *parent, uint8_t pgct, uint8_t pmark,
                        const char *edge,
                        const void *child, uint8_t cgct, uint8_t cmark)
{
  if (g_sj_gcv_nonfatal) {
    g_sj_gcv_nonfatal_hits++;
    return;
  }
  g_sj_gcv_stats.failures++;
  fprintf(stderr,
          "[SJ-GC-VERIFY FAIL] mode=%s kind=%s parent=%p(%s,m=0x%02x) "
          "edge=%s child=%p(%s,m=0x%02x)\n",
          sj_gcv_mode_name(mode), kind,
          parent, sj_gcv_gct_name(pgct), (unsigned)pmark,
          edge,
          child, sj_gcv_gct_name(cgct), (unsigned)cmark);
  fflush(stderr);
  abort();
}

static void sj_gcv_check_edge(global_State *g, int mode,
                              const void *parent, uint8_t pgct, uint8_t pmark,
                              const char *edge, GCobj *child)
{
  if (!child) return;
  g_sj_gcv_stats.edges_checked++;
  if (!sj_gcv_valid_gct(child->gch.gct)) {
    sj_gcv_fail(mode, "INVALID_CHILD_GCT",
                parent, pgct, pmark, edge,
                child, child->gch.gct, child->gch.marked);
    return;
  }
  if (child == obj2gco(&g->strempty))
    return;
  if (iswhite(child)) {
    sj_gcv_fail(mode, "TRICOLOR_WHITE_CHILD",
                parent, pgct, pmark, edge,
                child, child->gch.gct, child->gch.marked);
  }
}

static void sj_gcv_check_tv(global_State *g, int mode,
                            const void *parent, uint8_t pgct, uint8_t pmark,
                            const char *edge, cTValue *tv)
{
  if (tvisgcv(tv))
    sj_gcv_check_edge(g, mode, parent, pgct, pmark, edge, gcV(tv));
}

#if LJ_HASJIT
static void sj_gcv_check_trace(global_State *g, int mode, GCtrace *T,
                               int check_self_white, int check_children_white)
{
  jit_State *J = G2J(g);
  GCobj *to = obj2gco(T);
  IRRef ref;
  int check_tr_child;
  if (!T || T->traceno == 0) return;
  /* While LJ_GC_GEN_DEFERTRACE is set during GCSpropagate, lj_gc_barriertrace
  ** intentionally defers marking newly linked/stitched child traces until
  ** atomic1() clears DEFERTRACE and marks all surviving traces. A parent trace
  ** may still be black (e.g., reached from a yielded coroutine's stitched
  ** stack slot), so skip trace->trace white checks while DEFERTRACE is active.
  ** At POST_ATOMIC and POST_MINOR DEFERTRACE is always 0 -> full strict check.
  */
#ifdef STARVEJIT
  check_tr_child = check_children_white && !(g->gc.genflags & LJ_GC_GEN_DEFERTRACE);
#else
  check_tr_child = check_children_white;
#endif
  g_sj_gcv_stats.traces_checked++;
  if (!sj_gcv_valid_gct(to->gch.gct) || to->gch.gct != (uint8_t)~LJ_TTRACE) {
    sj_gcv_fail(mode, "CORRUPT_TRACE_GCT", T, to->gch.gct, to->gch.marked,
                "self", T, to->gch.gct, to->gch.marked);
    return;
  }
  if (check_self_white && iswhite(to)) {
    sj_gcv_fail(mode, "UNMARKED_LIVE_TRACE", NULL, 0, 0,
                "J->trace[]", T, to->gch.gct, to->gch.marked);
  }
  if (check_children_white) {
    for (ref = T->nk; ref < REF_TRUE; ref++) {
      IRIns *ir = &T->ir[ref];
      if (ir->o == IR_KGC) {
        sj_gcv_check_edge(g, mode, T, to->gch.gct, to->gch.marked,
                          "trace.IR_KGC", ir_kgc(ir));
      }
      if (irt_is64(ir->t) && ir->o != IR_KNULL)
        ref++;
    }
    if (gcref(T->startpt)) {
      sj_gcv_check_edge(g, mode, T, to->gch.gct, to->gch.marked,
                        "trace.startpt", gcref(T->startpt));
    }
#ifdef STARVEJIT
    if (gcref(T->sj_pic_anchor)) {
      sj_gcv_check_edge(g, mode, T, to->gch.gct, to->gch.marked,
                        "trace.sj_pic_anchor", gcref(T->sj_pic_anchor));
    }
#endif
  }
  if (T->link) {
    GCtrace *lt = (T->link < J->sizetrace) ? traceref(J, T->link) : NULL;
    if (!lt)
      sj_gcv_fail(mode, "DANGLING_TRACE_LINK", T, to->gch.gct, to->gch.marked,
                  "trace.link", (void *)(uintptr_t)T->link, 0, 0);
    else if (check_tr_child)
      sj_gcv_check_edge(g, mode, T, to->gch.gct, to->gch.marked,
                        "trace.link", obj2gco(lt));
  }
  if (T->nextroot) {
    GCtrace *nr = (T->nextroot < J->sizetrace) ? traceref(J, T->nextroot) : NULL;
    if (!nr)
      sj_gcv_fail(mode, "DANGLING_TRACE_NEXTROOT", T, to->gch.gct, to->gch.marked,
                  "trace.nextroot", (void *)(uintptr_t)T->nextroot, 0, 0);
    else if (check_tr_child)
      sj_gcv_check_edge(g, mode, T, to->gch.gct, to->gch.marked,
                        "trace.nextroot", obj2gco(nr));
  }
  if (T->nextside) {
    GCtrace *ns = (T->nextside < J->sizetrace) ? traceref(J, T->nextside) : NULL;
    if (!ns)
      sj_gcv_fail(mode, "DANGLING_TRACE_NEXTSIDE", T, to->gch.gct, to->gch.marked,
                  "trace.nextside", (void *)(uintptr_t)T->nextside, 0, 0);
    else if (check_tr_child)
      sj_gcv_check_edge(g, mode, T, to->gch.gct, to->gch.marked,
                        "trace.nextside", obj2gco(ns));
  }
#ifdef STARVEJIT
  {
    SJPIC *pic;
    for (pic = T->sj_pic; pic; pic = pic->next) {
      if (check_children_white && gcref(pic->first_anchor)) {
        sj_gcv_check_edge(g, mode, T, to->gch.gct, to->gch.marked,
                          "pic.first_anchor", gcref(pic->first_anchor));
      }
      if (pic->first_tr) {
        GCtrace *ft = (pic->first_tr < J->sizetrace) ? traceref(J, pic->first_tr) : NULL;
        if (!ft) {
          sj_gcv_fail(mode, "DANGLING_PIC_FIRST_TR", T, to->gch.gct, to->gch.marked,
                      "pic.first_tr", (void *)(uintptr_t)pic->first_tr, 0, 0);
        } else if (check_tr_child) {
          sj_gcv_check_edge(g, mode, T, to->gch.gct, to->gch.marked,
                            "pic.first_tr", obj2gco(ft));
        }
      }
      if (pic->bits) {
        uint32_t i, sz = 1u << pic->bits;
        for (i = 0; i < sz; i++) {
          if (check_children_white && pic->anchors && gcref(pic->anchors[i])) {
            sj_gcv_check_edge(g, mode, T, to->gch.gct, to->gch.marked,
                              "pic.anchors[]", gcref(pic->anchors[i]));
          }
          if (pic->entry_tr && pic->entry_tr[i]) {
            TraceNo tr = pic->entry_tr[i];
            GCtrace *et = (tr < J->sizetrace) ? traceref(J, tr) : NULL;
            if (!et) {
              sj_gcv_fail(mode, "DANGLING_PIC_ENTRY_TR", T, to->gch.gct, to->gch.marked,
                          "pic.entry_tr[]", (void *)(uintptr_t)tr, 0, 0);
            } else {
              if (check_tr_child) {
                sj_gcv_check_edge(g, mode, T, to->gch.gct, to->gch.marked,
                                  "pic.entry_tr[]", obj2gco(et));
              }
              if (pic->entries && pic->entries[i].target &&
                  pic->entries[i].target != et->mcode) {
                sj_gcv_fail(mode, "PIC_MCODE_MISMATCH", T, to->gch.gct, to->gch.marked,
                            "pic.entries[].target", et, obj2gco(et)->gch.gct,
                            obj2gco(et)->gch.marked);
              }
            }
          }
        }
      }
    }
  }
#endif
}
#endif

static void sj_gcv_check_object(global_State *g, int mode, GCobj *o,
                                int strict_all_nonwhite, int check_black)
{
  uint8_t gct = o->gch.gct;
  uint8_t mark = o->gch.marked;
  int check_edges;
  g_sj_gcv_stats.objs_walked++;
  if (!sj_gcv_valid_gct(gct)) {
    sj_gcv_fail(mode, "INVALID_OBJ_GCT", o, gct, mark, "self", o, gct, mark);
    return;
  }
  if (strict_all_nonwhite) {
    check_edges = !iswhite(o);
  } else {
    check_edges = check_black && isblack(o);
  }
  if (!check_edges) return;

  if (gct == (uint8_t)~LJ_TTAB) {
    GCtab *t = gco2tab(o);
    GCtab *mt = tabref(t->metatable);
#if LJ_HASFFI
    int is_ffi_fin = (gcref(g->gcroot[GCROOT_FFI_FIN]) == o);
#else
    int is_ffi_fin = 0;
#endif
    if (mt)
      sj_gcv_check_edge(g, mode, o, gct, mark, "tab.metatable", obj2gco(mt));
    /* Weak tables are kept gray (never black) during normal marking, and at
    ** post_atomic/post_minor gc_clearweak has already cleared dead entries
    ** (except GCROOT_FFI_FIN weak cdata keys whose values remain strong). */
#if defined(STARVEJIT) && LJ_GC64
    if (sj_tab_is_shaped(t)) {
      SJShape *sh = sj_tab_shape(t);
      TValue *slots = tvref(t->array);
      uint32_t i, nk = sh->nkeys;
      for (i = 0; i < nk; i++)
        sj_gcv_check_tv(g, mode, o, gct, mark, "tab.shaped_slot", &slots[i]);
      return;
    }
#endif
    {
      MSize i, asize = t->asize;
      for (i = 0; i < asize; i++)
        sj_gcv_check_tv(g, mode, o, gct, mark, "tab.array", arrayslot(t, i));
    }
    if (t->hmask > 0) {
      Node *node = noderef(t->node);
      MSize i, hmask = t->hmask;
      for (i = 0; i <= hmask; i++) {
        Node *n = &node[i];
        if (!tvisnil(&n->val)) {
          if (tvisnil(&n->key))
            sj_gcv_fail(mode, "NIL_KEY_NONNIL_VAL", o, gct, mark,
                        "tab.hash.key", NULL, 0, 0);
          if (!is_ffi_fin)
            sj_gcv_check_tv(g, mode, o, gct, mark, "tab.hash.key", &n->key);
          sj_gcv_check_tv(g, mode, o, gct, mark, "tab.hash.val", &n->val);
        } else if (strict_all_nonwhite && !(t->marked & LJ_GC_WEAK) &&
                   !is_ffi_fin && tvisgcv(&n->key)) {
          /* Any unretired collectable tombstone key in a surviving non-weak
          ** table MUST be marked non-white so sweep cannot recycle its slab
          ** slot while n->key still holds a live GCobj tag+pointer. */
          sj_gcv_check_tv(g, mode, o, gct, mark,
                          "tab.hash.unretired_deadkey", &n->key);
        }
      }
    }
  } else if (gct == (uint8_t)~LJ_TUPVAL) {
    GCupval *uv = gco2uv(o);
    if (uv->closed) {
      sj_gcv_check_tv(g, mode, o, gct, mark, "upval.closed_tv", &uv->tv);
    } else if (strict_all_nonwhite && isgray(o)) {
      sj_gcv_check_tv(g, mode, o, gct, mark, "upval.open_tv", uvval(uv));
    }
  } else if (gct == (uint8_t)~LJ_TFUNC) {
    GCfunc *fn = gco2func(o);
    if (tabref(fn->c.env))
      sj_gcv_check_edge(g, mode, o, gct, mark, "func.env", obj2gco(tabref(fn->c.env)));
    if (isluafunc(fn)) {
      GCproto *pt = funcproto(fn);
      uint32_t i;
      sj_gcv_check_edge(g, mode, o, gct, mark, "func.proto", obj2gco(pt));
      for (i = 0; i < fn->l.nupvalues; i++) {
        GCobj *uvo = gcref(fn->l.uvptr[i]);
        if (!uvo) {
          sj_gcv_fail(mode, "NULL_FUNC_UV", o, gct, mark, "func.l.uvptr[]", NULL, 0, 0);
        } else {
          sj_gcv_check_edge(g, mode, o, gct, mark, "func.l.uvptr[]", uvo);
        }
      }
    } else {
      uint32_t i;
      for (i = 0; i < fn->c.nupvalues; i++)
        sj_gcv_check_tv(g, mode, o, gct, mark, "func.c.upvalue[]", &fn->c.upvalue[i]);
    }
  } else if (gct == (uint8_t)~LJ_TPROTO) {
    GCproto *pt = gco2pt(o);
    ptrdiff_t i;
    sj_gcv_check_edge(g, mode, o, gct, mark, "proto.chunkname",
                      obj2gco(proto_chunkname(pt)));
    for (i = -(ptrdiff_t)pt->sizekgc; i < 0; i++)
      sj_gcv_check_edge(g, mode, o, gct, mark, "proto.kgc[]", proto_kgc(pt, i));
#ifdef STARVEJIT
    if (pt->kext) {
      MSize k;
      for (k = 0; k < pt->sizekext; k++)
        sj_gcv_check_tv(g, mode, o, gct, mark, "proto.kext[]", &pt->kext[k]);
    }
#endif
#if LJ_HASJIT
    if (pt->trace) {
      jit_State *J = G2J(g);
      GCtrace *T = (pt->trace < J->sizetrace) ? traceref(J, pt->trace) : NULL;
      if (!T) {
        sj_gcv_fail(mode, "DANGLING_PROTO_TRACE", o, gct, mark,
                    "proto.trace", (void *)(uintptr_t)pt->trace, 0, 0);
#ifdef STARVEJIT
      } else if (!(g->gc.genflags & LJ_GC_GEN_DEFERTRACE)) {
#else
      } else {
#endif
        sj_gcv_check_edge(g, mode, o, gct, mark, "proto.trace", obj2gco(T));
      }
    }
#endif
  } else if (gct == (uint8_t)~LJ_TUDATA) {
    GCudata *ud = gco2ud(o);
    if (tabref(ud->metatable))
      sj_gcv_check_edge(g, mode, o, gct, mark, "udata.metatable",
                        obj2gco(tabref(ud->metatable)));
    if (tabref(ud->env))
      sj_gcv_check_edge(g, mode, o, gct, mark, "udata.env",
                        obj2gco(tabref(ud->env)));
  } else if (gct == (uint8_t)~LJ_TTHREAD) {
    if (strict_all_nonwhite) {
      lua_State *th = gco2th(o);
      TValue *tv, *top = th->top;
      if (tabref(th->env))
        sj_gcv_check_edge(g, mode, o, gct, mark, "thread.env",
                          obj2gco(tabref(th->env)));
      for (tv = tvref(th->stack) + 1 + LJ_FR2; tv < top; tv++)
        sj_gcv_check_tv(g, mode, o, gct, mark, "thread.stack", tv);
    }
  } else if (gct == (uint8_t)~LJ_TTRACE) {
#if LJ_HASJIT
    sj_gcv_check_trace(g, mode, gco2trace(o), strict_all_nonwhite, 1);
#endif
  }
}

static void sj_gc_verify_graph(global_State *g, int mode)
{
  GCobj *o;
  int strict_all_nonwhite;
  int check_black;

  sj_gcv_init_once();
  if (!g_sj_gcv_enabled && !g_sj_gcv_nonfatal) return;

  g_sj_gcv_stats.checks++;
  strict_all_nonwhite = (mode == SJ_GCV_POST_ATOMIC || mode == SJ_GCV_POST_MINOR);
  check_black = strict_all_nonwhite ||
                (g->gc.state == GCSpropagate ||
#if defined(STARVEJIT) && LJ_HASJIT
                 g->gc.state == GCStrmark ||
#endif
                 g->gc.state == GCSseparate ||
                 (g->gc.state == GCSpause && (g->gc.genflags & LJ_GC_GEN_ACTIVE)));

  /* 1. Verify global roots at atomic/minor safepoints. */
  if (strict_all_nonwhite) {
    uint32_t i;
    sj_gcv_check_edge(g, mode, g, 0, 0, "mainthread", obj2gco(mainthread(g)));
    sj_gcv_check_edge(g, mode, g, 0, 0, "mainthread.env",
                      obj2gco(tabref(mainthread(g)->env)));
    sj_gcv_check_edge(g, mode, g, 0, 0, "vmthread", obj2gco(vmthread(g)));
    sj_gcv_check_tv(g, mode, g, 0, 0, "registrytv", &g->registrytv);
    for (i = 0; i < GCROOT_MAX; i++) {
      if (gcref(g->gcroot[i]))
        sj_gcv_check_edge(g, mode, g, 0, 0, "gcroot[]", gcref(g->gcroot[i]));
    }
#if LJ_HASFFI
    if (ctype_ctsG(g)) {
      if (ctype_ctsG(g)->L)
        sj_gcv_check_edge(g, mode, g, 0, 0, "cts.L", obj2gco(ctype_ctsG(g)->L));
      if (ctype_ctsG(g)->miscmap)
        sj_gcv_check_edge(g, mode, g, 0, 0, "cts.miscmap",
                          obj2gco(ctype_ctsG(g)->miscmap));
    }
#endif
#if defined(STARVEJIT) && LJ_GC64
    if (g->sj_tpl_active_probes && g->sj_tpl_probes) {
      for (i = 0; i < SJ_PROTO_TPL_MAX_PROBES; i++) {
        SJTplProbe *pr = &g->sj_tpl_probes[i];
        if (pr->tab) {
          uint32_t j;
          sj_gcv_check_edge(g, mode, g, 0, 0, "sj_tpl_probes.tab",
                            obj2gco(pr->tab));
          for (j = 0; j < pr->k1_cnt; j++)
            sj_gcv_check_edge(g, mode, g, 0, 0, "sj_tpl_probes.k1[]",
                              obj2gco(pr->k1[j]));
        }
      }
    }
    if (g->sj_tpl_pool) {
      for (i = 0; i < g->sj_tpl_count; i++) {
        if (g->sj_tpl_pool[i].gc_tpl)
          sj_gcv_check_edge(g, mode, g, 0, 0, "sj_tpl_pool.gc_tpl",
                            obj2gco(g->sj_tpl_pool[i].gc_tpl));
      }
    }
    {
      GG_State *GG = G2GG(g);
      if (GG->sj_shapes) {
        uint32_t j, n = GG->sj_shape_count;
        for (j = 1u; j <= n; j++) {
          SJShape *sh = GG->sj_shapes[j];
          uint32_t k;
          if (!sh) continue;
          for (k = 0; k < sh->nkeys; k++)
            sj_gcv_check_edge(g, mode, g, 0, 0, "sj_shape.keys[]",
                              obj2gco(sh->keys[k]));
          for (k = 0; k < sh->trans_cap; k++) {
            if (sh->trans[k].key)
              sj_gcv_check_edge(g, mode, g, 0, 0, "sj_shape.trans[].key",
                                obj2gco(sh->trans[k].key));
          }
        }
      }
    }
#endif
  }

  /* 2. Walk main GC object list (g->gc.root). */
  for (o = gcref(g->gc.root); o != NULL; o = gcnext(o))
    sj_gcv_check_object(g, mode, o, strict_all_nonwhite, check_black);

  /* 3. Walk userdata list (mainthread->nextgc). */
  for (o = gcref(mainthread(g)->nextgc); o != NULL; o = gcnext(o))
    sj_gcv_check_object(g, mode, o, strict_all_nonwhite, check_black);

  /* 4. Walk mmudata circular list (pending finalizers). */
  {
    GCobj *mmroot = gcref(g->gc.mmudata);
    if (mmroot) {
      GCobj *u = mmroot;
      do {
        u = gcnext(u);
        sj_gcv_check_object(g, mode, u, strict_all_nonwhite, check_black);
      } while (u != mmroot);
    }
  }

  /* 5. Walk open upvalue doubly-linked chain (g->uvhead). */
  {
    GCupval *uv;
    for (uv = uvnext(&g->uvhead); uv != &g->uvhead; uv = uvnext(uv)) {
      if (uvprev(uvnext(uv)) != uv || uvnext(uvprev(uv)) != uv) {
        sj_gcv_fail(mode, "BROKEN_UVHEAD_CHAIN", uv, (uint8_t)~LJ_TUPVAL,
                    uv->marked, "uvhead", uvnext(uv), 0, 0);
        break;
      }
      sj_gcv_check_object(g, mode, obj2gco(uv), strict_all_nonwhite, check_black);
    }
  }

  /* 6. Walk active trace array J->trace[1..sizetrace-1]. */
#if LJ_HASJIT
  {
    jit_State *J = G2J(g);
    TraceNo i, N = J->sizetrace;
    for (i = 1; i < N; i++) {
      GCtrace *T = traceref(J, i);
      if (T && T != &J->cur) {
        int check_ch = strict_all_nonwhite ||
                       (check_black && isblack(obj2gco(T)));
        sj_gcv_check_trace(g, mode, T, strict_all_nonwhite, check_ch);
      }
    }
  }
#endif

  /* 7. Slab allocator structural & live-object disjointness audit. */
#ifdef SJ_USE_SLAB
  {
    typedef struct SJGCVChunk {
      uintptr_t lo;
      uintptr_t hi;
      SJSlabChunk *ch;
      uint8_t *bmap;  /* 0=alloc_avail, 1=freelist, 2=unbumped, 3=claimed_live */
      uint32_t cls;
      uint32_t slot_sz;
    } SJGCVChunk;

    uint32_t cls, total_chunks = 0, ci = 0;
    SJGCVChunk *all = NULL;
    GG_State *GG = G2GG(g);

    for (cls = 0; cls < SJ_SLAB_NCLASSES; cls++) {
      SJSlabBin *bin = &g->sj_slab.bins[cls];
      SJSlabChunk *ch;
      uint32_t cnt = 0;
      for (ch = GG->sj_slab_chunks[cls]; ch != NULL; ch = ch->next)
        cnt++;
      if (cnt != bin->nchunks) {
        sj_gcv_fail(mode, "SLAB_NCHUNKS_MISMATCH", bin, 0, (uint8_t)cls,
                    "bin->nchunks", (void *)(uintptr_t)cnt, 0,
                    (uint8_t)bin->nchunks);
      }
      total_chunks += cnt;
    }

    if (total_chunks > 0) {
      all = (SJGCVChunk *)calloc(total_chunks, sizeof(SJGCVChunk));
    }
    if (all != NULL) {
      uint32_t a, b;
      for (cls = 0; cls < SJ_SLAB_NCLASSES; cls++) {
        uint32_t slot_sz = sj_slab_cls2sz[cls];
        SJSlabChunk *ch;
        for (ch = GG->sj_slab_chunks[cls]; ch != NULL; ch = ch->next) {
          uintptr_t lo = (uintptr_t)((char *)ch + sizeof(SJSlabChunk));
          uintptr_t hi = lo + (uintptr_t)ch->total_slots * slot_sz;
          if (ch->total_slots == 0 || !checkptrGC((void *)lo) ||
              !checkptrGC((void *)(hi - 1u))) {
            sj_gcv_fail(mode, "SLAB_BAD_CHUNK_BOUNDS", ch, 0, (uint8_t)cls,
                        "chunk", (void *)lo, 0, 0);
          }
          all[ci].lo = lo;
          all[ci].hi = hi;
          all[ci].ch = ch;
          all[ci].bmap = (uint8_t *)calloc(ch->total_slots, 1);
          all[ci].cls = cls;
          all[ci].slot_sz = slot_sz;
          ci++;
        }
      }
      /* Sort chunks by lo ascending and verify zero overlap across ALL classes. */
      for (a = 1; a < ci; a++) {
        SJGCVChunk tmp = all[a];
        b = a;
        while (b > 0 && all[b - 1].lo > tmp.lo) {
          all[b] = all[b - 1];
          b--;
        }
        all[b] = tmp;
      }
      for (a = 1; a < ci; a++) {
        if (all[a].lo < all[a - 1].hi) {
          sj_gcv_fail(mode, "SLAB_OVERLAPPING_CHUNKS", all[a - 1].ch, 0,
                      (uint8_t)all[a - 1].cls, "chunk_overlap",
                      all[a].ch, 0, (uint8_t)all[a].cls);
        }
      }
      /* Validate bump regions and freelists for every size class. */
      for (cls = 0; cls < SJ_SLAB_NCLASSES; cls++) {
        SJSlabBin *bin = &g->sj_slab.bins[cls];
        uint32_t slot_sz = sj_slab_cls2sz[cls];
        uint64_t max_slots = 0, seen_free = 0;
        void *p;
        for (a = 0; a < ci; a++) {
          if (all[a].cls == cls)
            max_slots += all[a].ch->total_slots;
        }
        if (bin->bump > bin->bump_end) {
          sj_gcv_fail(mode, "SLAB_BAD_BUMP_ORDER", bin, 0, (uint8_t)cls,
                      "bin->bump", bin->bump, 0, 0);
        } else if (bin->bump < bin->bump_end) {
          uintptr_t ba = (uintptr_t)bin->bump;
          int found_bump = 0;
          for (a = 0; a < ci; a++) {
            if (all[a].cls == cls && ba >= all[a].lo && ba < all[a].hi) {
              uint32_t sidx, k;
              if ((uintptr_t)bin->bump_end != all[a].hi ||
                  ((ba - all[a].lo) % slot_sz) != 0) {
                sj_gcv_fail(mode, "SLAB_MISALIGNED_BUMP", bin, 0, (uint8_t)cls,
                            "bin->bump", bin->bump, 0, 0);
              }
              sidx = (uint32_t)((ba - all[a].lo) / slot_sz);
              if (all[a].bmap) {
                for (k = sidx; k < all[a].ch->total_slots; k++)
                  all[a].bmap[k] = 2u;
              }
              found_bump = 1;
              break;
            }
          }
          if (!found_bump) {
            sj_gcv_fail(mode, "SLAB_ORPHAN_BUMP", bin, 0, (uint8_t)cls,
                        "bin->bump", bin->bump, 0, 0);
          }
        }
        for (p = bin->freelist; p != NULL; p = *(void **)p) {
          uintptr_t addr = (uintptr_t)p;
          uint32_t lo_i = 0, hi_i = ci;
          int32_t hit = -1;
          if (++seen_free > max_slots + 1u) {
            sj_gcv_fail(mode, "SLAB_FREELIST_CYCLE", bin, 0, (uint8_t)cls,
                        "bin->freelist", p, 0, 0);
            break;
          }
          while (lo_i < hi_i) {
            uint32_t mid = lo_i + ((hi_i - lo_i) >> 1);
            if (all[mid].lo <= addr) lo_i = mid + 1u;
            else hi_i = mid;
          }
          if (lo_i > 0 && addr < all[lo_i - 1u].hi)
            hit = (int32_t)(lo_i - 1u);
          if (hit < 0 || all[hit].cls != cls) {
            sj_gcv_fail(mode, "SLAB_FOREIGN_FREELIST_PTR", bin, 0, (uint8_t)cls,
                        "bin->freelist", p, 0,
                        (uint8_t)(hit >= 0 ? all[hit].cls : 0xffu));
            break;
          }
          if (((addr - all[hit].lo) % slot_sz) != 0) {
            sj_gcv_fail(mode, "SLAB_MISALIGNED_FREELIST_PTR", bin, 0,
                        (uint8_t)cls, "bin->freelist", p, 0, 0);
            break;
          }
          if (all[hit].bmap) {
            uint32_t sidx = (uint32_t)((addr - all[hit].lo) / slot_sz);
            if (all[hit].bmap[sidx] == 2u)
              sj_gcv_fail(mode, "SLAB_FREELIST_IN_BUMP", bin, 0, (uint8_t)cls,
                          "bin->freelist", p, 0, 0);
            else if (all[hit].bmap[sidx] == 1u)
              sj_gcv_fail(mode, "SLAB_DUPLICATE_FREE_SLOT", bin, 0,
                          (uint8_t)cls, "bin->freelist", p, 0, 0);
            all[hit].bmap[sidx] = 1u;
          }
        }
        if (seen_free != bin->free_cnt) {
          sj_gcv_fail(mode, "SLAB_FREECNT_MISMATCH", bin, 0, (uint8_t)cls,
                      "bin->free_cnt", (void *)(uintptr_t)seen_free, 0,
                      (uint8_t)bin->free_cnt);
        }
      }

      /* Cross-check every GC object & table/stack buffer against slab slots. */
      #define SJ_GCV_CLAIM_SLAB(ptr_, sz_, parent_, pgct_, pmark_, edge_, uniq_) \
        do { \
          const void *qp_ = (ptr_); \
          size_t qsz_ = (size_t)(sz_); \
          if (qp_ != NULL && qsz_ > 0) { \
            uintptr_t qa_ = (uintptr_t)qp_; \
            uint32_t lo_i = 0, hi_i = ci; \
            int32_t hit = -1; \
            while (lo_i < hi_i) { \
              uint32_t mid = lo_i + ((hi_i - lo_i) >> 1); \
              if (all[mid].lo <= qa_) lo_i = mid + 1u; \
              else hi_i = mid; \
            } \
            if (lo_i > 0 && qa_ < all[lo_i - 1u].hi) \
              hit = (int32_t)(lo_i - 1u); \
            if (qsz_ <= SJ_SLAB_MAX_SIZE) { \
              uint32_t ecls_ = sj_slab_sz2cls[sj_slab_size_idx(qsz_)]; \
              if (hit >= 0) { \
                if (all[hit].cls != ecls_ || \
                    ((qa_ - all[hit].lo) % all[hit].slot_sz) != 0) { \
                  sj_gcv_fail(mode, "SLAB_LIVE_OBJ_WRONG_CLASS", \
                              (parent_), (pgct_), (pmark_), (edge_), \
                              qp_, (uint8_t)all[hit].cls, (uint8_t)ecls_); \
                } else if (all[hit].bmap) { \
                  uint32_t sidx_ = (uint32_t)((qa_ - all[hit].lo) / all[hit].slot_sz); \
                  uint8_t st_ = all[hit].bmap[sidx_]; \
                  if (st_ == 1u || st_ == 2u) { \
                    sj_gcv_fail(mode, "SLAB_LIVE_OBJ_IS_FREE", \
                                (parent_), (pgct_), (pmark_), (edge_), \
                                qp_, st_, (uint8_t)ecls_); \
                  } else if ((uniq_) && st_ == 3u) { \
                    sj_gcv_fail(mode, "SLAB_ALIASING_LIVE_OBJS", \
                                (parent_), (pgct_), (pmark_), (edge_), \
                                qp_, st_, (uint8_t)ecls_); \
                  } \
                  all[hit].bmap[sidx_] = 3u; \
                } \
              } \
            } else if (hit >= 0) { \
              sj_gcv_fail(mode, "SLAB_LARGE_OBJ_IN_SLAB_CHUNK", \
                          (parent_), (pgct_), (pmark_), (edge_), \
                          qp_, (uint8_t)all[hit].cls, 0xffu); \
            } \
          } \
        } while (0)

      #if LJ_HASFFI
      static const int8_t sj_gcv_ctsz[] = {
        #define SJ_GCV_CTSZ(nm, sz, ct, inf) (int8_t)(sz),
        CTTYDEF(SJ_GCV_CTSZ)
        #undef SJ_GCV_CTSZ
        -1
      };
      #define SJ_GCV_CLAIM_CDATA(co_, cgct_, cmark_) \
        do { \
          GCcdata *ccd_ = gco2cd(co_); \
          if (cdataisv(ccd_)) { \
            SJ_GCV_CLAIM_SLAB(memcdatav(ccd_), sizecdatav(ccd_), \
                              (co_), (cgct_), (cmark_), "cdatav", 1); \
          } else { \
            CTState *ccts_ = ctype_ctsG(g); \
            if (ccts_ != NULL && ccts_->tab != NULL && \
                ccd_->ctypeid > 0 && ccd_->ctypeid < ccts_->sizetab) { \
              CType *cct_ = ctype_raw(ccts_, ccd_->ctypeid); \
              CTSize csz_ = ctype_hassize(cct_->info) ? cct_->size : CTSIZE_PTR; \
              SJ_GCV_CLAIM_SLAB(ccd_, sizeof(GCcdata) + csz_, \
                                (co_), (cgct_), (cmark_), "cdata", 1); \
            } else if (ccd_->ctypeid > CTID_NONE && \
                       ccd_->ctypeid < (CTypeID)(sizeof(sj_gcv_ctsz) - 1u) && \
                       sj_gcv_ctsz[ccd_->ctypeid] >= 0) { \
              SJ_GCV_CLAIM_SLAB(ccd_, \
                sizeof(GCcdata) + (size_t)(uint8_t)sj_gcv_ctsz[ccd_->ctypeid], \
                (co_), (cgct_), (cmark_), "cdata", 1); \
            } \
          } \
        } while (0)
      #else
      #define SJ_GCV_CLAIM_CDATA(co_, cgct_, cmark_) ((void)0)
      #endif

      #define SJ_GCV_CLAIM_GCOBJ(obj_) \
        do { \
          GCobj *co_ = (obj_); \
          uint8_t cgct_ = co_->gch.gct; \
          uint8_t cmark_ = co_->gch.marked; \
          if (co_ == obj2gco(&g->strempty)) break; \
          if (cgct_ == (uint8_t)~LJ_TTAB) { \
            GCtab *ct_ = gco2tab(co_); \
            if (ct_->colo & SJ_TAB_COLO_SHAPE) { \
              SJ_GCV_CLAIM_SLAB(ct_, sizetabcoloshape((uint32_t)ct_->colo & SJ_TAB_COLO_VAL_MASK), \
                                co_, cgct_, cmark_, "tab.coloshape", 1); \
              if (sj_tab_is_shaped(ct_)) { \
                if (ct_->colo < 0) \
                  SJ_GCV_CLAIM_SLAB(tvref(ct_->array), \
                    (size_t)sj_shape_caps[sj_tab_shape_capcls(ct_)] * sizeof(TValue), \
                    co_, cgct_, cmark_, "tab.shape_slots", 1); \
              } else { \
                if (ct_->hmask > 0) \
                  SJ_GCV_CLAIM_SLAB(noderef(ct_->node), \
                    (size_t)(ct_->hmask + 1u) * sizeof(Node), \
                    co_, cgct_, cmark_, "tab.node", 1); \
                if (ct_->asize > 0) \
                  SJ_GCV_CLAIM_SLAB(tvref(ct_->array), \
                    (size_t)ct_->asize * sizeof(TValue), \
                    co_, cgct_, cmark_, "tab.array", 1); \
              } \
            } else if (sj_tab_is_shaped(ct_)) { \
              SJ_GCV_CLAIM_SLAB(ct_, sizeof(GCtab), co_, cgct_, cmark_, "tab", 1); \
              if (tvref(ct_->array) != NULL) \
                SJ_GCV_CLAIM_SLAB(tvref(ct_->array), \
                  (size_t)sj_shape_caps[sj_tab_shape_capcls(ct_)] * sizeof(TValue), \
                  co_, cgct_, cmark_, "tab.shape_slots", 1); \
            } else if (ct_->colo & SJ_TAB_COLO_HASH) { \
              SJ_GCV_CLAIM_SLAB(ct_, sizetabcolohash((uint32_t)ct_->colo & SJ_TAB_COLO_VAL_MASK), \
                                co_, cgct_, cmark_, "tab.colohash", 1); \
              if (ct_->hmask > 0 && ct_->colo < 0) \
                SJ_GCV_CLAIM_SLAB(noderef(ct_->node), \
                  (size_t)(ct_->hmask + 1u) * sizeof(Node), \
                  co_, cgct_, cmark_, "tab.node", 1); \
              if (ct_->asize > 0) \
                SJ_GCV_CLAIM_SLAB(tvref(ct_->array), \
                  (size_t)ct_->asize * sizeof(TValue), \
                  co_, cgct_, cmark_, "tab.array", 1); \
            } else { \
              size_t tsz_ = (LJ_MAX_COLOSIZE != 0 && ct_->colo) \
                ? sizetabcolo((uint32_t)ct_->colo & SJ_TAB_COLO_VAL_MASK) : sizeof(GCtab); \
              SJ_GCV_CLAIM_SLAB(ct_, tsz_, co_, cgct_, cmark_, "tab", 1); \
              if (ct_->hmask > 0) \
                SJ_GCV_CLAIM_SLAB(noderef(ct_->node), \
                  (size_t)(ct_->hmask + 1u) * sizeof(Node), \
                  co_, cgct_, cmark_, "tab.node", 1); \
              if (ct_->asize > 0 && LJ_MAX_COLOSIZE != 0 && ct_->colo <= 0) \
                SJ_GCV_CLAIM_SLAB(tvref(ct_->array), \
                  (size_t)ct_->asize * sizeof(TValue), \
                  co_, cgct_, cmark_, "tab.array", 1); \
            } \
          } else if (cgct_ == (uint8_t)~LJ_TFUNC) { \
            GCfunc *cfn_ = gco2func(co_); \
            size_t fsz_ = isluafunc(cfn_) \
              ? sizeLfunc((MSize)funcproto(cfn_)->sizeuv) \
              : sizeCfunc((MSize)cfn_->c.nupvalues); \
            SJ_GCV_CLAIM_SLAB(cfn_, fsz_, co_, cgct_, cmark_, "func", 1); \
          } else if (cgct_ == (uint8_t)~LJ_TUPVAL) { \
            SJ_GCV_CLAIM_SLAB(co_, sizeof(GCupval), co_, cgct_, cmark_, "upval", 1); \
          } else if (cgct_ == (uint8_t)~LJ_TUDATA) { \
            SJ_GCV_CLAIM_SLAB(co_, sizeudata(gco2ud(co_)), co_, cgct_, cmark_, "udata", 1); \
          } else if (cgct_ == (uint8_t)~LJ_TTHREAD) { \
            lua_State *cth_ = gco2th(co_); \
            if (cth_ != mainthread(g)) \
              SJ_GCV_CLAIM_SLAB(cth_, sizeof(lua_State), co_, cgct_, cmark_, "thread", 1); \
            if (tvref(cth_->stack) != NULL && cth_->stacksize > 0) \
              SJ_GCV_CLAIM_SLAB(tvref(cth_->stack), \
                (size_t)cth_->stacksize * sizeof(TValue), \
                co_, cgct_, cmark_, "thread.stack", 1); \
            if (cth_->sj_tc != NULL && cth_->sj_tc_cap > 0) \
              SJ_GCV_CLAIM_SLAB(cth_->sj_tc, \
                (size_t)cth_->sj_tc_cap * sizeof(SJTailCall), \
                co_, cgct_, cmark_, "thread.sj_tc", 1); \
          } else if (cgct_ == (uint8_t)~LJ_TPROTO) { \
            GCproto *cpt_ = gco2pt(co_); \
            SJ_GCV_CLAIM_SLAB(cpt_, cpt_->sizept, co_, cgct_, cmark_, "proto", 1); \
            if (cpt_->kext != NULL && cpt_->sizekext > 0) \
              SJ_GCV_CLAIM_SLAB(cpt_->kext, \
                (size_t)cpt_->sizekext * sizeof(TValue), \
                co_, cgct_, cmark_, "proto.kext", 1); \
            if (cpt_->sj_luac51 != NULL && cpt_->sj_luac51->bytes > 0) \
              SJ_GCV_CLAIM_SLAB(cpt_->sj_luac51, cpt_->sj_luac51->bytes, \
                co_, cgct_, cmark_, "proto.sj_luac51", 0); \
          } else if (cgct_ == (uint8_t)~LJ_TSTR) { \
            SJ_GCV_CLAIM_SLAB(co_, lj_str_size(gco2str(co_)->len), \
                              co_, cgct_, cmark_, "str", 1); \
          } else if (LJ_HASFFI && cgct_ == (uint8_t)~LJ_TCDATA) { \
            SJ_GCV_CLAIM_CDATA(co_, cgct_, cmark_); \
          } \
        } while (0)

      /* Note: g->gc.root terminates through mainthread(g)->nextgc (userdata list). */
      for (o = gcref(g->gc.root); o != NULL; o = gcnext(o))
        SJ_GCV_CLAIM_GCOBJ(o);
      {
        GCobj *mmroot = gcref(g->gc.mmudata);
        if (mmroot) {
          GCobj *u = mmroot;
          do {
            u = gcnext(u);
            SJ_GCV_CLAIM_GCOBJ(u);
          } while (u != mmroot);
        }
      }
      {
        GCupval *uv;
        for (uv = uvnext(&g->uvhead); uv != &g->uvhead; uv = uvnext(uv))
          SJ_GCV_CLAIM_GCOBJ(obj2gco(uv));
      }
      if (g->gcgen.strdirty != NULL && g->gcgen.strdirty_words > 0) {
        SJ_GCV_CLAIM_SLAB(g->gcgen.strdirty,
                          (size_t)g->gcgen.strdirty_words * sizeof(uint32_t),
                          g, 0, 0, "g->gcgen.strdirty", 1);
      }
      if (g->sj_ccall_poly_ext != NULL && g->sj_ccall_poly_ext_cap > 0) {
        SJ_GCV_CLAIM_SLAB(g->sj_ccall_poly_ext,
                          (size_t)g->sj_ccall_poly_ext_cap * sizeof(TValue),
                          g, 0, 0, "g->sj_ccall_poly_ext", 1);
      }
      if (g->str.tab != NULL && g->str.mask != ~(MSize)0) {
        MSize si;
        SJ_GCV_CLAIM_SLAB(g->str.tab, (size_t)(g->str.mask + 1u) * sizeof(GCRef),
                          g, 0, 0, "g->str.tab", 1);
        for (si = 0; si <= g->str.mask; si++) {
          GCobj *so = (GCobj *)(gcrefu(g->str.tab[si]) & ~(uintptr_t)1);
          while (so != NULL) {
            SJ_GCV_CLAIM_GCOBJ(so);
            so = gcnext(so);
          }
        }
      }

      #undef SJ_GCV_CLAIM_GCOBJ
      #undef SJ_GCV_CLAIM_CDATA
      #undef SJ_GCV_CLAIM_SLAB

      for (a = 0; a < ci; a++)
        free(all[a].bmap);
      free(all);
    }
  }
#endif
}

void sj_gc_verify_close(global_State *g)
{
  sj_gc_verify_graph(g, SJ_GCV_CLOSE_STATE);
}

/* Verifier-only C API entrypoint for deterministic self-tests. */
int sj_gc_verify_run(lua_State *L, int nonfatal)
{
  global_State *g = G(L);
  int prev_nf = g_sj_gcv_nonfatal;
  uint64_t hits;
  g_sj_gcv_nonfatal = nonfatal ? 1 : 0;
  g_sj_gcv_nonfatal_hits = 0;
  sj_gc_verify_graph(g, SJ_GCV_MANUAL);
  hits = g_sj_gcv_nonfatal_hits;
  g_sj_gcv_nonfatal = prev_nf;
  return (int)hits;
}

#endif /* SJ_VERIFIER */
#endif /* SJ_GC_VERIFY_H */
