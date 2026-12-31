/* -- Selective cold-trace aging & eviction ------------------------------- */

typedef struct EvictRoot {
  TraceNo traceno;
  uint32_t slots;
#ifdef STARVEJIT
  size_t mcode_bytes;
#endif
  int64_t coldness;
} EvictRoot;

#ifndef STARVEJIT
typedef struct EvictArea {
  uintptr_t base;
  uintptr_t end;
  int64_t min_coldness;
  uint32_t ntraces;
} EvictArea;
#endif

static uint32_t evict_log2(uint32_t x)
{
  uint32_t r = 0;
  while (x >>= 1) r++;
  return r;
}

static int evict_cmp_root(const void *a, const void *b)
{
  int64_t ca = ((const EvictRoot *)a)->coldness;
  int64_t cb = ((const EvictRoot *)b)->coldness;
  if (ca > cb) return -1;  /* Coldest first. */
  if (ca < cb) return 1;
  return (((const EvictRoot *)a)->traceno < ((const EvictRoot *)b)->traceno) ? -1 : 1;
}

#ifdef STARVEJIT
static LJ_AINLINE uint64_t sj_mcode_used_bytes(jit_State *J)
{
  return (J->szallmcarea > J->sj_mcfree_bytes)
           ? (uint64_t)(J->szallmcarea - J->sj_mcfree_bytes) : 0;
}

static size_t sj_trace_mcode_bytes(const GCtrace *T)
{
  size_t sz = (size_t)T->sj_mcode_alloc_sz + (size_t)T->sj_mcode_kbot_sz;
  const SJPIC *pic;
  for (pic = T->sj_pic; pic; pic = pic->next)
    if (pic->stub) sz += (size_t)pic->stub_alloc_sz;
  return sz;
}
#else
static int evict_cmp_area(const void *a, const void *b)
{
  int64_t ca = ((const EvictArea *)a)->min_coldness;
  int64_t cb = ((const EvictArea *)b)->min_coldness;
  if (ca > cb) return -1;  /* Area with coldest warmest-trace first. */
  if (ca < cb) return 1;
  return 0;
}
#endif

/* Compute transitive closure of kept traces:
** - Every kept trace keeps its root (if side trace) and its linked trace.
** - Every kept root keeps all of its side traces.
** Returns number of evictable traces (!keep[i] && traceref(J, i) != NULL).
*/
static uint32_t evict_close_keep(jit_State *J, MSize N, uint8_t *keep,
                                 const uint8_t *pinned)
{
  TraceNo i;
  int changed;
  uint32_t nvictim = 0;

  /* Re-assert pinned traces and clear non-pinned sides of victim roots. */
  for (i = 1; i < N; i++) {
    GCtrace *T = traceref(J, i);
    if (!T) {
      keep[i] = 0;
    } else if (pinned[i]) {
      keep[i] = 1;
    } else if (T->root && T->root < N && !keep[T->root]) {
      keep[i] = 0;
    }
  }

  /* Fixed-point closure (monotonic 0 -> 1). */
  do {
    changed = 0;
    for (i = 1; i < N; i++) {
      GCtrace *T = traceref(J, i);
      if (!T) { keep[i] = 0; continue; }
      if (keep[i]) {
        if (T->root && T->root < N && traceref(J, T->root) && !keep[T->root]) {
          keep[T->root] = 1;
          changed = 1;
        }
        if (T->link && T->link < N &&
            T->linktype != LJ_TRLINK_STITCH &&
            traceref(J, T->link) && !keep[T->link]) {
          keep[T->link] = 1;
          changed = 1;
        }
      } else {
        if (T->root && T->root < N && keep[T->root]) {
          keep[i] = 1;
          changed = 1;
        }
      }
    }
  } while (changed);

  for (i = 1; i < N; i++) {
    GCtrace *T = traceref(J, i);
    if (T && T != &J->cur && !keep[i])
      nvictim++;
  }
  return nvictim;
}

/* Selectively evict a batch of the coldest root traces (and their side trees)
** instead of flushing the entire trace cache.
** If need_mcode != 0, prioritizes emptying the coldest reclaimable MCode area(s).
** Returns 1 if sufficient slots/mcode were reclaimed, 0 to fall back to flushall.
*/
int lj_trace_evict_cold(jit_State *J, int need_mcode)
{
  MSize N = J->sizetrace;
  uint8_t *keep = NULL, *pinned = NULL;
  uint32_t *tree_epoch = NULL, *tree_hits = NULL, *tree_slots = NULL;
#ifdef STARVEJIT
  size_t *tree_mcode = NULL;
  size_t total_live_mcode = 0, freed_mcode_bytes = 0;
#else
  EvictArea *areas = NULL;
#endif
  EvictRoot *roots = NULL;
  uint32_t live_count = 0, nroots = 0, nvictim = 0, evicted = 0;
  TraceNo i;
  int result = 0;
#ifdef STARVEJIT
  uint64_t sj_t0 = 0, sj_c0 = 0;
  SJProfEvictDiag sj_diag;
  if (LJ_UNLIKELY(sj_prof_vm_flag)) {
    memset(&sj_diag, 0, sizeof(sj_diag));
    sj_t0 = sj_prof_wall_ns();
    sj_c0 = sj_prof_fast_cpu_ns();
    sj_diag.need_mcode = need_mcode ? 1 : 0;
    sj_diag.mcode_before = sj_mcode_used_bytes(J);
  }
#endif

  if ((J2G(J)->hookmask & HOOK_GC) || N <= 2) {
#ifdef STARVEJIT
    if (LJ_UNLIKELY(sj_t0)) {
      sj_diag.fail_stage = SJ_PROF_EVICT_FAIL_GC_TINY;
      sj_diag.mcode_after = sj_mcode_used_bytes(J);
      sj_prof_trace_evict_diag(J, &sj_diag, sj_t0, sj_c0);
    }
#endif
    return 0;
  }
#ifdef STARVEJIT
  if (J2G(J)->sj_ccall_depth > 0 || tvref(J2G(J)->jit_base) != NULL) {
    if (LJ_UNLIKELY(sj_t0)) {
      sj_diag.fail_stage = SJ_PROF_EVICT_FAIL_CCALL;
      sj_diag.mcode_after = sj_mcode_used_bytes(J);
      sj_prof_trace_evict_diag(J, &sj_diag, sj_t0, sj_c0);
    }
    return 0;
  }
#endif

#ifdef SJ_VERIFIER
  lj_assertJ(J2G(J)->sj_ccall_depth == 0 && tvref(J2G(J)->jit_base) == NULL,
             "VERIFIER#2: lj_trace_evict_cold past guard while in JIT/Direct-Bridge");
#endif
  /* If mcode is needed and an area is already empty, reclaim without evicting. */
  if (need_mcode) {
#ifdef STARVEJIT
    uint32_t sj_sb = 0;
    if (LJ_UNLIKELY(sj_t0)) {
      MCode *mc;
      for (mc = J->mcarea; mc; mc = ((MCLink *)mc)->next) sj_sb++;
    }
#endif
    if (lj_mcode_reclaim(J)) {
#ifdef STARVEJIT
      if (LJ_UNLIKELY(sj_t0)) {
        uint32_t sj_sa = 0;
        MCode *mc;
        for (mc = J->mcarea; mc; mc = ((MCLink *)mc)->next) sj_sa++;
        sj_diag.succeeded = 1;
        sj_diag.fail_stage = SJ_PROF_EVICT_RECLAIM_ONLY;
        sj_diag.total_slabs = sj_sb;
        sj_diag.reclaimed_slabs = (sj_sb > sj_sa) ? (sj_sb - sj_sa) : 1u;
        sj_diag.mcode_after = sj_mcode_used_bytes(J);
        sj_prof_trace_evict_diag(J, &sj_diag, sj_t0, sj_c0);
      }
#endif
      return 1;
    }
  }

  keep = (uint8_t *)malloc(N * sizeof(uint8_t));
  pinned = (uint8_t *)calloc(N, sizeof(uint8_t));
  tree_epoch = (uint32_t *)calloc(N, sizeof(uint32_t));
  tree_hits = (uint32_t *)calloc(N, sizeof(uint32_t));
  tree_slots = (uint32_t *)calloc(N, sizeof(uint32_t));
#ifdef STARVEJIT
  tree_mcode = (size_t *)calloc(N, sizeof(size_t));
#endif
  roots = (EvictRoot *)malloc(N * sizeof(EvictRoot));
  if (!keep || !pinned || !tree_epoch || !tree_hits || !tree_slots ||
#ifdef STARVEJIT
      !tree_mcode ||
#endif
      !roots)
    goto cleanup;

  memset(keep, 0, N * sizeof(uint8_t));

  /* Pass 1: identify live traces and initialize root tree stats. */
  for (i = 1; i < N; i++) {
    GCtrace *T = traceref(J, i);
    if (!T) continue;
    keep[i] = 1;
    if (T == &J->cur) {
      pinned[i] = 1;
      continue;
    }
    live_count++;
    if (T->root == 0) {
      tree_epoch[i] = T->sj_epoch;
      tree_hits[i] = T->sj_hits;
      tree_slots[i] = 1;
#ifdef STARVEJIT
      {
        size_t msz = sj_trace_mcode_bytes(T);
        tree_mcode[i] = msz;
        total_live_mcode += msz;
      }
#endif
    }
  }
  if (live_count < 2) {
#ifdef STARVEJIT
    sj_diag.fail_stage = SJ_PROF_EVICT_FAIL_LIVE;
#endif
    goto cleanup;
  }

  /* Pass 2: fold side traces into their root tree stats; drop orphans. */
  for (i = 1; i < N; i++) {
    GCtrace *T = traceref(J, i);
    if (!T || T == &J->cur || T->root == 0) continue;
    if (T->root < N && traceref(J, T->root) && traceref(J, T->root) != &J->cur) {
      TraceNo r = T->root;
      if (T->sj_epoch > tree_epoch[r])
        tree_epoch[r] = T->sj_epoch;
      {
        uint32_t sum = tree_hits[r] + T->sj_hits;
        tree_hits[r] = (sum < tree_hits[r]) ? 0xffffffffu : sum;
      }
      tree_slots[r]++;
#ifdef STARVEJIT
      {
        size_t msz = sj_trace_mcode_bytes(T);
        tree_mcode[r] += msz;
        total_live_mcode += msz;
      }
#endif
    } else {
      keep[i] = 0;  /* Orphaned side trace whose root was already collected. */
    }
  }

  /* Pin currently active / referenced traces so we never evict them. */
  if (J->cur.traceno && J->cur.traceno < N) {
    pinned[J->cur.traceno] = 1;
    if (J->cur.link && J->cur.link < N && traceref(J, J->cur.link))
      pinned[J->cur.link] = 1;
    if (J->cur.root && J->cur.root < N && traceref(J, J->cur.root))
      pinned[J->cur.root] = 1;
  }
  if (J->parent && J->parent < N && traceref(J, J->parent))
    pinned[J->parent] = 1;
  if (J->parent == 0 && J->exitno && J->exitno < N && traceref(J, J->exitno))
    pinned[J->exitno] = 1;

  /* Propagate pins to roots (side trace pin -> root pin). */
  for (i = 1; i < N; i++) {
    if (pinned[i]) {
      GCtrace *T = traceref(J, i);
      if (T && T->root && T->root < N)
        pinned[T->root] = 1;
    }
  }

  /* Compute coldness score for each root trace. */
  for (i = 1; i < N; i++) {
    GCtrace *T = traceref(J, i);
    if (!T || T == &J->cur || T->root != 0 || pinned[i])
      continue;
    {
      uint32_t age = J->sj_epoch - tree_epoch[i];
      uint32_t logh = tree_hits[i] ? (evict_log2(tree_hits[i]) + 1u) : 0u;
      roots[nroots].traceno = i;
      roots[nroots].slots = tree_slots[i];
#ifdef STARVEJIT
      roots[nroots].mcode_bytes = tree_mcode[i];
#endif
      roots[nroots].coldness = (int64_t)age - (int64_t)(24u * logh);
      nroots++;
    }
  }
  if (nroots == 0) {
#ifdef STARVEJIT
    sj_diag.fail_stage = SJ_PROF_EVICT_FAIL_NROOTS;
#endif
    goto cleanup;
  }

#ifdef STARVEJIT
  if (need_mcode) {
    /* Sub-slab MCode reuse: evict the coldest ~25% (or ~50% on retry) of
    ** live MCode bytes directly into coalesced per-slab free blocks —
    ** completely bypassing the whole-slab pinned[r] / exitstub blockers!
    */
    size_t target_bytes, acc_bytes;
    uint32_t k;
    int attempt;
    if (LJ_UNLIKELY(sj_t0)) {
      MCode *mc;
      for (mc = J->mcarea; mc; mc = ((MCLink *)mc)->next) sj_diag.total_slabs++;
      sj_diag.reclaimable_slabs = sj_diag.total_slabs;
    }
    qsort(roots, nroots, sizeof(EvictRoot), evict_cmp_root);
    for (attempt = 0; attempt < 2; attempt++) {
      target_bytes = (attempt == 0) ? (total_live_mcode >> 2)
                                    : (total_live_mcode >> 1);
      if (target_bytes < 65536u && total_live_mcode >= 131072u)
        target_bytes = 65536u;
      else if (target_bytes < 4096u)
        target_bytes = 4096u;
      if (target_bytes > total_live_mcode)
        target_bytes = total_live_mcode;

      if (attempt > 0) {
        for (i = 1; i < N; i++)
          keep[i] = (traceref(J, i) != NULL) ? 1 : 0;
      }
      acc_bytes = 0;
      for (k = 0; k < nroots && acc_bytes < target_bytes; k++) {
        keep[roots[k].traceno] = 0;
        acc_bytes += roots[k].mcode_bytes;
      }
      nvictim = evict_close_keep(J, N, keep, pinned);
      if (nvictim > 0)
        break;
    }
  } else
#else
  if (need_mcode) {
    /* Area-aware eviction: empty the coldest reclaimable MCode area(s). */
    uint32_t nareas = 0, capareas = 0;
    MCode *mc;
    for (mc = J->mcarea; mc; mc = ((MCLink *)mc)->next)
      capareas++;
    if (capareas == 0)
      goto cleanup;
    areas = (EvictArea *)malloc(capareas * sizeof(EvictArea));
    if (!areas)
      goto cleanup;

    for (mc = J->mcarea; mc; mc = ((MCLink *)mc)->next) {
      int is_cur = (mc == J->mcarea);
      size_t sz = ((MCLink *)mc)->size;
      uintptr_t base = (uintptr_t)mc;
      uintptr_t end = base + sz;
      int blocked = 0;
      uint32_t g, cnt = 0;
      int64_t min_cold = ((int64_t)1 << 62);

      if (!is_cur) {
        for (g = 0; g < LJ_MAX_EXITSTUBGR; g++) {
          uintptr_t eg = (uintptr_t)J->exitstubgroup[g];
          if (eg >= base && eg < end) {
            blocked = 1;
            break;
          }
        }
      }
      if (blocked) continue;

      for (i = 1; i < N; i++) {
        GCtrace *T = traceref(J, i);
        if (!T || T == &J->cur || !T->mcode) continue;
        {
          uintptr_t addr = (uintptr_t)T->mcode;
          if (addr >= base && addr < end) {
            TraceNo r = T->root ? T->root : i;
            if (pinned[i] || (r < N && pinned[r])) {
              blocked = 1;
              break;
            }
            if (r < N) {
              uint32_t age = J->sj_epoch - tree_epoch[r];
              uint32_t logh = tree_hits[r] ? (evict_log2(tree_hits[r]) + 1u) : 0u;
              int64_t c = (int64_t)age - (int64_t)(24u * logh);
              if (c < min_cold) min_cold = c;
            }
            cnt++;
          }
        }
      }
      if (!blocked && cnt > 0) {
        areas[nareas].base = base;
        areas[nareas].end = end;
        areas[nareas].min_coldness = min_cold;
        areas[nareas].ntraces = cnt;
        nareas++;
      }
    }
    if (nareas == 0)
      goto cleanup;

    qsort(areas, nareas, sizeof(EvictArea), evict_cmp_area);
    {
      uint32_t pick = nareas >> 2;
      uint32_t a;
      if (pick < 1) pick = 1;
      for (a = 0; a < pick; a++) {
        for (i = 1; i < N; i++) {
          GCtrace *T = traceref(J, i);
          if (!T || T == &J->cur || !T->mcode) continue;
          if ((uintptr_t)T->mcode >= areas[a].base &&
              (uintptr_t)T->mcode < areas[a].end) {
            TraceNo r = T->root ? T->root : i;
            if (r < N && !pinned[r])
              keep[r] = 0;
          }
        }
      }
      nvictim = evict_close_keep(J, N, keep, pinned);
    }
  } else
#endif
  {
    /* Trace-slot pressure: evict the coldest ~25% of live trace slots. */
    uint32_t target, acc, k;
    int attempt;
    qsort(roots, nroots, sizeof(EvictRoot), evict_cmp_root);
    for (attempt = 0; attempt < 2; attempt++) {
      target = (attempt == 0) ? (live_count >> 2) : (live_count >> 1);
      if (target < 16 && live_count >= 32) target = 16;
      else if (target < 4) target = 4;
      if (target >= live_count) target = live_count - 1;

      if (attempt > 0) {
        for (i = 1; i < N; i++)
          keep[i] = (traceref(J, i) != NULL) ? 1 : 0;
      }
      acc = 0;
      for (k = 0; k < nroots && acc < target; k++) {
        keep[roots[k].traceno] = 0;
        acc += roots[k].slots;
      }
      nvictim = evict_close_keep(J, N, keep, pinned);
      if (nvictim > 0)
        break;
    }
  }

  if (nvictim == 0) {
#ifdef STARVEJIT
    if (LJ_UNLIKELY(sj_t0)) {
      if (sj_diag.total_slabs == 0) {
        MCode *mc;
        for (mc = J->mcarea; mc; mc = ((MCLink *)mc)->next) sj_diag.total_slabs++;
      }
      sj_diag.fail_stage = SJ_PROF_EVICT_FAIL_NVICTIM;
    }
#endif
    goto cleanup;
  }

  /* Phase A: Unlink and unpatch ALL victim root traces while J->trace[] is intact. */
  for (i = 1; i < N; i++) {
    if (!keep[i]) {
      GCtrace *T = traceref(J, i);
      if (T && T != &J->cur && T->root == 0 && gcref(T->startpt))
        trace_flushroot(J, T);
    }
  }

  /* Phase A2: Splice any remaining evicted nodes out of pt->trace (including
  ** prototypes where 0 traces survive) and surviving nextroot chains while
  ** J->trace[] is still intact.
  */
  for (i = 1; i < N; i++) {
    GCtrace *T = traceref(J, i);
    if (T && T != &J->cur) {
      if (T->root == 0 && gcref(T->startpt)) {
        GCproto *pt = &gcref(T->startpt)->pt;
        TraceNo nxt = pt->trace;
        MSize hops = N;
        while (nxt && nxt < N && hops-- > 0 &&
               (!keep[nxt] || !traceref(J, nxt) || traceref(J, nxt) == &J->cur)) {
          GCtrace *D = traceref(J, nxt);
          nxt = (D && D != &J->cur) ? D->nextroot : 0;
        }
        pt->trace = (nxt && nxt < N && keep[nxt] && traceref(J, nxt) &&
                     traceref(J, nxt) != &J->cur) ? (TraceNo1)nxt : 0;
      }
      if (keep[i] && T->nextroot) {
        TraceNo nxt = T->nextroot;
        MSize hops = N;
        while (nxt && nxt < N && hops-- > 0 &&
               (!keep[nxt] || !traceref(J, nxt) || traceref(J, nxt) == &J->cur)) {
          GCtrace *D = traceref(J, nxt);
          nxt = (D && D != &J->cur) ? D->nextroot : 0;
        }
        T->nextroot = (nxt && nxt < N && keep[nxt] && traceref(J, nxt) &&
                       traceref(J, nxt) != &J->cur) ? (TraceNo1)nxt : 0;
      }
    }
  }

  /* Phase B: Return exact MCode spans + PIC stubs to per-slab free lists,
  ** free C-heap SJPIC tables immediately, clear J->trace[] slots & freetrace.
  */
  for (i = 1; i < N; i++) {
    if (!keep[i]) {
      GCtrace *T = traceref(J, i);
      if (T && T != &J->cur) {
        lj_gdbjit_deltrace(J, T);
#ifdef STARVEJIT
        if (T->mcode && T->sj_mcode_alloc_sz) {
          freed_mcode_bytes += lj_mcode_free_block(J, T->mcode, T->sj_mcode_alloc_sz);
          T->mcode = NULL;
          T->szmcode = 0;
          T->sj_mcode_alloc_sz = 0;
        }
        if (T->sj_mcode_kbot && T->sj_mcode_kbot_sz) {
          freed_mcode_bytes += lj_mcode_free_block(J, T->sj_mcode_kbot, T->sj_mcode_kbot_sz);
          T->sj_mcode_kbot = NULL;
          T->sj_mcode_kbot_sz = 0;
        }
        {
          SJPIC *pic = T->sj_pic;
          T->sj_pic = NULL;
          while (pic) {
            SJPIC *next = pic->next;
            if (pic->stub && pic->stub_alloc_sz)
              freed_mcode_bytes += lj_mcode_free_block(J, pic->stub, pic->stub_alloc_sz);
            sj_pic_free_one(pic);
            pic = next;
          }
        }
#endif
        T->traceno = T->link = 0;  /* Blacklist link for cont_stitch & stop GC walk. */
        T->nextroot = T->nextside = 0;
#ifdef STARVEJIT
        if ((J2G(J)->gc.state == GCStrmark || J2G(J)->gc.state == GCSatomic) &&
            isblack(obj2gco(T)))
          makewhite(J2G(J), obj2gco(T));
#endif
        setgcrefnull(J->trace[i]);
        if (i < J->freetrace)
          J->freetrace = i;
        evicted++;
      }
    }
  }

  /* Phase C: Maintain incremental/generational GC invariant, unlink evicted
  ** stitch children, and age surviving hits.
  */
  {
    global_State *g = J2G(J);
    int need_barrier = (g->gc.state >= GCSpropagate && g->gc.state <= GCSatomic2) ||
                       (g->gc.genflags & (LJ_GC_GEN_ACTIVE | LJ_GC_GEN_SWEEP2GEN));
    for (i = 1; i < N; i++) {
      if (keep[i]) {
        GCtrace *T = traceref(J, i);
        if (T && T != &J->cur) {
          T->sj_hits >>= 1;  /* Exponential decay so dead hot traces cool down. */
#ifdef STARVEJIT
          T->sj_done_exits >>= 1;
#endif
          if (T->linktype == LJ_TRLINK_STITCH && T->link &&
              (T->link >= N || !keep[T->link]))
            T->link = 0;  /* Safe: cont_stitch re-stitches when link == 0. */
          if (T->nextroot && (T->nextroot >= N || !keep[T->nextroot]))
            T->nextroot = 0;
          if (need_barrier) {
            if (T->nextroot)
              lj_gc_barriertrace(g, T->nextroot);
            if (T->root == 0 && gcref(T->startpt)) {
              GCproto *pt = &gcref(T->startpt)->pt;
              if (pt->trace)
                lj_gc_barriertrace(g, pt->trace);
            }
          }
        }
      }
    }
  }

  /* Phase D: Reclaim any MCode areas that are now completely empty. */
  {
#ifdef STARVEJIT
    uint32_t slabs_before = 0, slabs_after = 0;
    if (LJ_UNLIKELY(sj_t0)) {
      MCode *mc;
      for (mc = J->mcarea; mc; mc = ((MCLink *)mc)->next) slabs_before++;
      if (sj_diag.total_slabs == 0) sj_diag.total_slabs = slabs_before;
    }
#endif
    int mc_reclaimed = lj_mcode_reclaim(J);
#ifdef STARVEJIT
    result = need_mcode ? (mc_reclaimed || freed_mcode_bytes > 0) : (evicted > 0);
    if (LJ_UNLIKELY(sj_t0)) {
      MCode *mc;
      for (mc = J->mcarea; mc; mc = ((MCLink *)mc)->next) slabs_after++;
      sj_diag.evicted_traces = evicted;
      sj_diag.reclaimed_slabs = (slabs_before > slabs_after)
                                  ? (slabs_before - slabs_after) : 0u;
      sj_diag.succeeded = result ? 1 : 0;
      sj_diag.fail_stage = result ? SJ_PROF_EVICT_OK : SJ_PROF_EVICT_FAIL_RECLAIM;
    }
#else
    result = need_mcode ? mc_reclaimed : (evicted > 0);
#endif
  }

cleanup:
#ifdef STARVEJIT
  if (LJ_UNLIKELY(sj_t0)) {
    sj_diag.live_traces = live_count;
    sj_diag.evicted_traces = evicted;
    sj_diag.mcode_after = sj_mcode_used_bytes(J);
    sj_prof_trace_evict_diag(J, &sj_diag, sj_t0, sj_c0);
  }
  free(tree_mcode);
#else
  free(areas);
#endif
  free(roots);
  free(tree_slots);
  free(tree_hits);
  free(tree_epoch);
  free(pinned);
  free(keep);
  return result;
}

#if LJ_TARGET_X64 && LJ_GC64
static LJ_AINLINE int32_t sj_pic_maxside(const jit_State *J)
{
  int32_t lim = J->param[JIT_P_maxside];
  if (lim >= 64)
    lim += SJPIC_MAX;
  return lim;
}
#endif

#if defined(STARVEJIT) || (LJ_TARGET_X64 && LJ_GC64)
/* Lookup PIC hub attached to trace P at exitno. */
static SJPIC *sj_pic_find(GCtrace *P, ExitNo exitno)
{
  SJPIC *pic;
  for (pic = P->sj_pic; pic; pic = pic->next)
    if (pic->exitno == exitno)
      return pic;
  return NULL;
}
#endif

#ifdef STARVEJIT
/* Check whether a GCobj is a dead (white) collectable reference that a trace
** or SJPIC entry should not keep alive: GCfunc, GCproto, GCtab, or GCudata.
*/
static LJ_AINLINE int sj_obj_is_dead_ref(const GCobj *o)
{
  if (o == NULL || !iswhite(o))
    return 0;
  {
    uint8_t gct = o->gch.gct;
    return (gct == ~LJ_TFUNC || gct == ~LJ_TPROTO ||
            gct == ~LJ_TTAB || gct == ~LJ_TUDATA);
  }
}

/* Check whether a trace's own startpt or IR_KGC pins any white (unreachable)
** GCfunc, GCproto, GCtab, or GCudata. Does NOT inspect T->sj_pic anchors so
** a live parent hub survives when individual SJPIC entries die.
*/
static int sj_trace_has_dead_ref(const GCtrace *T)
{
  IRRef ref;
  if (!gcref(T->startpt) || iswhite(gcref(T->startpt)))
    return 1;
  if (sj_obj_is_dead_ref(gcref(T->sj_pic_anchor)))
    return 1;
  for (ref = T->nk; ref < REF_TRUE; ref++) {
    const IRIns *ir = &T->ir[ref];
    if (ir->o == IR_KGC) {
      GCobj *o = ir_kgc(ir);
      if (sj_obj_is_dead_ref(o))
        return 1;
    }
    if (irt_is64(ir->t) && ir->o != IR_KNULL)
      ref++;
  }
  return 0;
}

/* Prune dead entries (white anchor or dead target trace) from an active
** (promoted) SJPIC hash table using exact pic->entry_tr[i] tracking and
** rehash surviving entries cleanly in-place with the exact same Fibonacci
** hash as sj_pic_insert / lj_asm_pic_emit.
*/
static uint32_t sj_pic_prune_active(SJPIC *pic, jit_State *J,
                                    const uint8_t *dead, MSize N)
{
  uint32_t sz, mask, i, removed = 0;
  uint8_t slot_dead[1u << SJPIC_MAX_BITS];
  SJPICEntry tmp_e[1u << SJPIC_MAX_BITS];
  GCRef tmp_a[1u << SJPIC_MAX_BITS];
  TraceNo1 tmp_t[1u << SJPIC_MAX_BITS];
  if (!pic->entries || !pic->anchors || !pic->entry_tr || !pic->bits ||
      pic->bits > SJPIC_MAX_BITS)
    return 0;
  sz = 1u << pic->bits;
  for (i = 0; i < sz; i++) {
    slot_dead[i] = 0;
    if (pic->entries[i].key != 0) {
      GCobj *a = gcref(pic->anchors[i]);
      TraceNo cno = pic->entry_tr[i];
      int is_dead = sj_obj_is_dead_ref(a) ||
                    (cno == 0 || cno >= N || dead[cno] || !traceref(J, cno));
      if (is_dead) {
        slot_dead[i] = 1;
        removed++;
      }
    }
  }
  if (removed == 0)
    return 0;
  memcpy(tmp_e, pic->entries, sz * sizeof(SJPICEntry));
  memcpy(tmp_a, pic->anchors, sz * sizeof(GCRef));
  memcpy(tmp_t, pic->entry_tr, sz * sizeof(TraceNo1));
  memset(pic->entries, 0, sz * sizeof(SJPICEntry));
  memset(pic->anchors, 0, sz * sizeof(GCRef));
  memset(pic->entry_tr, 0, sz * sizeof(TraceNo1));
  pic->count = 0;
  mask = sz - 1u;
  for (i = 0; i < sz; i++) {
    uintptr_t k = tmp_e[i].key;
    if (k != 0 && !slot_dead[i]) {
      uint32_t slot = (((uint32_t)k * 0x9e3779b1u) >> (32 - pic->bits)) & mask;
      uint32_t j;
      for (j = 0; j < sz; j++) {
        uint32_t idx = (slot + j) & mask;
        if (pic->entries[idx].key == 0) {
          pic->entries[idx] = tmp_e[i];
          pic->anchors[idx] = tmp_a[i];
          pic->entry_tr[idx] = tmp_t[i];
          pic->count++;
          break;
        }
      }
    }
  }
  return removed;
}

/* Check whether a trace is cleanly live during incremental GCStrmark (no white
** GCfunc/GCproto/GCtab/GCudata refs, no dead SJPIC anchors, not detached).
*/
int lj_trace_is_clean_live(global_State *g, const GCtrace *T)
{
  jit_State *J = G2J(g);
  const SJPIC *pic;
  if (!T || T == &J->cur || T->traceno == 0)
    return 1;
  if (sj_trace_has_dead_ref(T))
    return 0;
  for (pic = T->sj_pic; pic; pic = pic->next) {
    if (pic->stub == NULL) {
      TraceNo cno = pic->first_tr;
      if (sj_obj_is_dead_ref(gcref(pic->first_anchor)) ||
          cno == 0 || cno >= J->sizetrace || !traceref(J, cno))
        return 0;
    } else {
      if (sj_obj_is_dead_ref(gcref(pic->first_anchor)))
        return 0;
      if (pic->entries && pic->anchors && pic->entry_tr && pic->bits) {
        uint32_t j, sz = 1u << pic->bits;
        for (j = 0; j < sz; j++) {
          if (pic->entries[j].key != 0) {
            TraceNo cno = pic->entry_tr[j];
            if (sj_obj_is_dead_ref(gcref(pic->anchors[j])) ||
                cno == 0 || cno >= J->sizetrace || !traceref(J, cno))
              return 0;
          }
        }
      }
    }
  }
  if (T->root == 0) {
    BCOp op = bc_op(T->startins);
    if (op == BC_FORL || op == BC_LOOP || op == BC_ITERL ||
        op == BC_FUNCF || op == BC_ITERN || bc_isret(op)) {
      GCproto *pt;
      TraceNo r;
      MSize hops = J->sizetrace;
      if (!gcref(T->startpt))
        return 0;
      pt = &gcref(T->startpt)->pt;
      r = pt->trace;
      while (r && r < J->sizetrace && hops-- > 0) {
        GCtrace *R;
        if (r == T->traceno)
          return 1;
        R = traceref(J, r);
        if (!R || R == &J->cur) break;
        r = R->nextroot;
      }
      return 0;
    }
  } else {
    GCtrace *R = (T->root < J->sizetrace) ? traceref(J, T->root) : NULL;
    if (!R || R == &J->cur)
      return 0;
  }
  return 1;
}

/* Surgically evict traces pinning dead (white) closures, prototypes, tables,
** or userdata, as well as detached/flushed roots, during major GC atomic1
** without wiping out live parent/root trace trees or sibling SJPIC entries.
*/
void lj_trace_gc_evict_dead(global_State *g)
{
  jit_State *J = G2J(g);
  MSize N = J->sizetrace;
  uint8_t *dead, *reach;
  TraceNo i;
  int any = 0, changed;

  if (J->state != LJ_TRACE_IDLE || g->sj_ccall_depth > 0 ||
      tvref(g->jit_base) != NULL || N <= 2)
    return;

#ifdef SJ_VERIFIER
  lj_assertJ(g->sj_ccall_depth == 0 && tvref(g->jit_base) == NULL,
             "VERIFIER#2: lj_trace_gc_evict_dead past guard while in JIT/Direct-Bridge");
#endif
  dead = (uint8_t *)calloc(N, sizeof(uint8_t));
  if (!dead) return;

  /* Pass 1: seed dead set ONLY for traces whose own startpt or IR_KGC
  ** references a white GCfunc/GCproto/GCtab/GCudata, and for SJPIC target
  ** child traces whose anchor is white. NEVER mark dead[T->root] or dead[P] here!
  */
  for (i = 1; i < N; i++) {
    GCtrace *T = traceref(J, i);
    SJPIC *pic;
    if (!T || T == &J->cur) continue;
    if (sj_trace_has_dead_ref(T)) {
      dead[i] = 1;
      any = 1;
    }
    for (pic = T->sj_pic; pic; pic = pic->next) {
      if (pic->stub == NULL) {
        if (sj_obj_is_dead_ref(gcref(pic->first_anchor))) {
          TraceNo cno = pic->first_tr;
          if (cno && cno < N) dead[cno] = 1;
          any = 1;
        }
      } else {
        if (sj_obj_is_dead_ref(gcref(pic->first_anchor)))
          any = 1;
        if (pic->entries && pic->anchors && pic->entry_tr && pic->bits) {
          uint32_t j, sz = 1u << pic->bits;
          for (j = 0; j < sz; j++) {
            if (pic->entries[j].key != 0 &&
                sj_obj_is_dead_ref(gcref(pic->anchors[j]))) {
              TraceNo cno = pic->entry_tr[j];
              if (cno && cno < N) dead[cno] = 1;
              any = 1;
            }
          }
        }
      }
    }
  }

  /* Pass 2: downward-only transitive closure over dead roots, dead parents,
  ** and dead direct (non-stitch) link targets. Never propagate UP to T->root
  ** or T->parent on x86/x64 where surviving parents can unpatch dead exits.
  */
  if (any) {
    do {
      changed = 0;
      for (i = 1; i < N; i++) {
        GCtrace *T = traceref(J, i);
        TraceNo pno;
        if (!T || T == &J->cur) continue;
#if !LJ_TARGET_X86ORX64
        if (dead[i]) {
          if (T->root && T->root < N && !dead[T->root]) {
            dead[T->root] = 1;
            changed = 1;
          }
          continue;
        }
#else
        if (dead[i]) continue;
#endif
        pno = (T->root != 0) ? (TraceNo)T->ir[REF_BASE].op1 : 0;
        if ((T->root && T->root < N && dead[T->root]) ||
            (pno && pno < N && dead[pno]) ||
            (T->link && T->link < N && T->linktype != LJ_TRLINK_STITCH &&
             dead[T->link])) {
          dead[i] = 1;
          changed = 1;
        }
      }
    } while (changed);
  }

  /* Pass 2b: evict detached/flushed roots (T->root == 0 neither in any live
  ** pt->trace chain nor targeted by any reachable live trace's link) and
  ** their unreachable children/stitch descendants.
  */
  reach = (uint8_t *)calloc(N, sizeof(uint8_t));
  if (reach) {
    for (i = 1; i < N; i++) {
      GCtrace *T = traceref(J, i);
      if (!T || T == &J->cur || dead[i]) continue;
      if (T->root == 0 && gcref(T->startpt) && !iswhite(gcref(T->startpt))) {
        TraceNo r = (&gcref(T->startpt)->pt)->trace;
        while (r && r < N && !(reach[r] & 2)) {
          GCtrace *R = traceref(J, r);
          reach[r] |= 2;
          if (!R || R == &J->cur) break;
          if (!dead[r]) reach[r] |= 1;
          r = R->nextroot;
        }
      }
    }
    do {
      changed = 0;
      for (i = 1; i < N; i++) {
        GCtrace *T = traceref(J, i);
        if (!T || T == &J->cur || dead[i]) continue;
        if (reach[i] & 1) {
          if (T->link && T->link < N && !dead[T->link] &&
              !(reach[T->link] & 1)) {
            GCtrace *L = traceref(J, T->link);
            if (L && L != &J->cur) {
              reach[T->link] |= 1;
              changed = 1;
            }
          }
          if (T->root && T->root < N && !dead[T->root] &&
              !(reach[T->root] & 1)) {
            GCtrace *R = traceref(J, T->root);
            if (R && R != &J->cur) {
              reach[T->root] |= 1;
              changed = 1;
            }
          }
        } else if (T->root && T->root < N && (reach[T->root] & 1)) {
          reach[i] |= 1;
          changed = 1;
        }
      }
    } while (changed);
    for (i = 1; i < N; i++) {
      GCtrace *T = traceref(J, i);
      if (T && T != &J->cur && !dead[i] && !(reach[i] & 1)) {
        dead[i] = 1;
        any = 1;
      }
    }
    free(reach);
  }

  if (!any) {
    free(dead);
    return;
  }

  /* Phase A: unlink and unpatch victim root traces while J->trace[] is intact. */
  for (i = 1; i < N; i++) {
    if (dead[i]) {
      GCtrace *T = traceref(J, i);
      if (T && T != &J->cur && T->root == 0) {
        BCOp op = bc_op(T->startins);
        if (gcref(T->startpt))
          trace_flushroot(J, T);
        /* Idempotent belt-and-suspenders unpatch only for root-patchable ops
        ** (never stitched BC_CALL/BC_CALLM/BC_ITERC), guarded by traceno match.
        */
        if (mref(T->startpc, BCIns) &&
            (op == BC_FORL || op == BC_LOOP || op == BC_ITERL ||
             op == BC_FUNCF || op == BC_ITERN || bc_isret(op)))
          trace_unpatch(J, T);
      }
    }
  }

#if LJ_TARGET_X86ORX64
  /* Phase A2.1: prune SJPIC hubs on SURVIVING traces using exact TraceNo1
  ** tracking (pic->first_tr / pic->entry_tr[]) while J->trace[] is intact.
  */
  for (i = 1; i < N; i++) {
    GCtrace *P = (!dead[i]) ? traceref(J, i) : NULL;
    SJPIC **pp;
    if (!P || P == &J->cur || !P->sj_pic) continue;
    pp = &P->sj_pic;
    while (*pp) {
      SJPIC *pic = *pp;
      if (pic->stub == NULL) {
        TraceNo cno = pic->first_tr;
        int is_dead = sj_obj_is_dead_ref(gcref(pic->first_anchor)) ||
                      (cno == 0 || cno >= N || dead[cno] || !traceref(J, cno));
        if (is_dead) {
          /* Defensive unpatch if first_tr had no matching dead trace;
          ** otherwise Phase A2.2 unpatches P's exit cleanly in one place.
          */
          if (!(cno && cno < N && dead[cno] && traceref(J, cno)) &&
              P->mcode && pic->first_mcode && pic->exitno < P->nsnap) {
            lj_asm_repatchexit(J, P, pic->first_mcode,
                               exitstub_addr(J, pic->exitno));
            P->snap[pic->exitno].count = 0;
          }
          *pp = pic->next;
          sj_pic_free_one(pic);
          continue;
        }
      } else {
        /* Redundant once promoted; clear so first_anchor never pins dead objs. */
        setgcrefnull(pic->first_anchor);
        pic->first_mcode = NULL;
        pic->first_key = 0;
        pic->first_tr = 0;
        if (sj_pic_prune_active(pic, J, dead, N) > 0) {
          if (pic->count < SJPIC_MAX &&
              pic->exitno < P->nsnap &&
              P->snap[pic->exitno].count == SNAPCOUNT_DONE) {
            P->snap[pic->exitno].count = 0;
          }
        }
      }
      pp = &pic->next;
    }
  }

  /* Phase A2.2: unpatch dead direct (non-PIC) side exits on surviving parents. */
  for (i = 1; i < N; i++) {
    if (dead[i]) {
      GCtrace *C = traceref(J, i);
      if (C && C != &J->cur && C->root != 0) {
        TraceNo pno = (TraceNo)C->ir[REF_BASE].op1;
        ExitNo exitno = (ExitNo)C->ir[REF_BASE].op2;
        if (pno && pno < N && !dead[pno]) {
          GCtrace *P = traceref(J, pno);
          if (P && P != &J->cur && exitno < P->nsnap &&
              !sj_pic_find(P, exitno)) {
            if (P->mcode && C->mcode)
              lj_asm_repatchexit(J, P, C->mcode, exitstub_addr(J, exitno));
            P->snap[exitno].count = 0;
          }
        }
      }
    }
  }

  /* Phase A2.3: unlink dead side traces from surviving roots' nextside chains,
  ** decrement nchild, and reopen active PIC hubs if nchild drops below cap.
  */
  for (i = 1; i < N; i++) {
    if (!dead[i]) {
      GCtrace *R = traceref(J, i);
      if (R && R != &J->cur && R->root == 0 && R->nextside) {
        uint16_t old_nchild = R->nchild;
        TraceNo1 *linkp = &R->nextside;
        while (*linkp) {
          TraceNo sno = *linkp;
          GCtrace *S = (sno < N) ? traceref(J, sno) : NULL;
          if (!S || dead[sno]) {
            *linkp = S ? S->nextside : 0;
            if (R->nchild > 0) R->nchild--;
          } else {
            linkp = &S->nextside;
          }
        }
#if LJ_TARGET_X64 && LJ_GC64
        if (R->nchild < old_nchild &&
            (int32_t)(R->nchild + 1) < sj_pic_maxside(J)) {
          TraceNo tno = i;
          while (tno && tno < N) {
            GCtrace *P = traceref(J, tno);
            SJPIC *pic;
            if (!P || P == &J->cur) break;
            for (pic = P->sj_pic; pic; pic = pic->next) {
              if (pic->stub != NULL && pic->count < SJPIC_MAX &&
                  pic->exitno < P->nsnap &&
                  P->snap[pic->exitno].count == SNAPCOUNT_DONE) {
                P->snap[pic->exitno].count = 0;
              }
            }
            tno = P->nextside;
          }
        }
#else
        UNUSED(old_nchild);
#endif
      }
    }
  }
#endif

  /* Phase A2.4: splice dead nodes out of live pt->trace (including prototypes
  ** where 0 traces survive) & surviving nextroot chains while J->trace[] is intact.
  */
  for (i = 1; i < N; i++) {
    GCtrace *T = traceref(J, i);
    if (T && T != &J->cur) {
      if (T->root == 0 && gcref(T->startpt) && !iswhite(gcref(T->startpt))) {
        GCproto *pt = &gcref(T->startpt)->pt;
        TraceNo nxt = pt->trace;
        MSize hops = N;
        while (nxt && nxt < N && hops-- > 0 &&
               (dead[nxt] || !traceref(J, nxt) || traceref(J, nxt) == &J->cur)) {
          GCtrace *D = traceref(J, nxt);
          nxt = (D && D != &J->cur) ? D->nextroot : 0;
        }
        pt->trace = (nxt && nxt < N && !dead[nxt] && traceref(J, nxt) &&
                     traceref(J, nxt) != &J->cur) ? (TraceNo1)nxt : 0;
      }
      if (!dead[i] && T->nextroot) {
        TraceNo nxt = T->nextroot;
        MSize hops = N;
        while (nxt && nxt < N && hops-- > 0 &&
               (dead[nxt] || !traceref(J, nxt) || traceref(J, nxt) == &J->cur)) {
          GCtrace *D = traceref(J, nxt);
          nxt = (D && D != &J->cur) ? D->nextroot : 0;
        }
        T->nextroot = (nxt && nxt < N && !dead[nxt] && traceref(J, nxt) &&
                       traceref(J, nxt) != &J->cur) ? (TraceNo1)nxt : 0;
      }
    }
  }

  /* Phase B: free MCode spans & SJPIC tables, clear J->trace[] slots. */
  for (i = 1; i < N; i++) {
    if (dead[i]) {
      GCtrace *T = traceref(J, i);
      if (T && T != &J->cur) {
        lj_gdbjit_deltrace(J, T);
        if (T->mcode && T->sj_mcode_alloc_sz) {
#ifdef LUA_USE_ASSERT
          {
            uintptr_t lo = (uintptr_t)T->mcode;
            uintptr_t hi = lo + (uintptr_t)T->sj_mcode_alloc_sz;
            TraceNo k;
            for (k = 1; k < N; k++) {
              GCtrace *S = (!dead[k]) ? traceref(J, k) : NULL;
              SJPIC *sp;
              if (!S || S == &J->cur) continue;
              for (sp = S->sj_pic; sp; sp = sp->next) {
                uintptr_t fm = (uintptr_t)sp->first_mcode;
                lj_assertJ(!(fm >= lo && fm < hi),
                           "dangling SJPIC first_mcode into freed trace %u", i);
                if (sp->entries && sp->bits) {
                  uint32_t j, sz = 1u << sp->bits;
                  for (j = 0; j < sz; j++) {
                    uintptr_t tg = (uintptr_t)sp->entries[j].target;
                    lj_assertJ(sp->entries[j].key == 0 || !(tg >= lo && tg < hi),
                               "dangling SJPIC target into freed trace %u", i);
                  }
                }
              }
            }
          }
#endif
          lj_mcode_free_block(J, T->mcode, T->sj_mcode_alloc_sz);
          T->mcode = NULL;
          T->szmcode = 0;
          T->sj_mcode_alloc_sz = 0;
        }
        if (T->sj_mcode_kbot && T->sj_mcode_kbot_sz) {
          lj_mcode_free_block(J, T->sj_mcode_kbot, T->sj_mcode_kbot_sz);
          T->sj_mcode_kbot = NULL;
          T->sj_mcode_kbot_sz = 0;
        }
        {
          SJPIC *pic = T->sj_pic;
          T->sj_pic = NULL;
          while (pic) {
            SJPIC *next = pic->next;
            if (pic->stub && pic->stub_alloc_sz)
              lj_mcode_free_block(J, pic->stub, pic->stub_alloc_sz);
            sj_pic_free_one(pic);
            pic = next;
          }
        }
        T->traceno = T->link = 0;
        T->nextroot = T->nextside = 0;
        if (isblack(obj2gco(T)))
          makewhite(g, obj2gco(T));
        setgcrefnull(J->trace[i]);
        if (i < J->freetrace)
          J->freetrace = i;
      }
    }
  }

  /* Phase C: detach evicted stitch targets & nextroot chains on survivors. */
  for (i = 1; i < N; i++) {
    if (!dead[i]) {
      GCtrace *T = traceref(J, i);
      if (T && T != &J->cur) {
        if (T->linktype == LJ_TRLINK_STITCH && T->link &&
            (T->link >= N || dead[T->link]))
          T->link = 0;
        if (T->nextroot && (T->nextroot >= N || dead[T->nextroot]))
          T->nextroot = 0;
      }
    }
  }

  /* Phase D: reclaim completely empty MCode slabs. */
  lj_mcode_reclaim(J);
  free(dead);
}

/* Check whether trace T emits an IR_CALLS(IRCALL_sj_jit_ccall) targeting any
** C function in fns[0..nfns-1]. */
static int sj_trace_calls_cfuncs(const GCtrace *T, const lua_CFunction *fns,
                                 uint32_t nfns)
{
  IRRef ref;
  if (!T || !T->ir || T->traceno == 0 || nfns == 0)
    return 0;
  for (ref = REF_FIRST; ref < T->nins; ref++) {
    const IRIns *ir = &T->ir[ref];
    if (ir->o == IR_CALLS && ir->op2 == IRCALL_sj_jit_ccall) {
      const IRIns *c3 = &T->ir[ir->op1];
      if (c3->o == IR_CARG) {
        const IRIns *c2 = &T->ir[c3->op1];
        if (c2->o == IR_CARG) {
          const IRIns *c1 = &T->ir[c2->op1];
          if (c1->o == IR_CARG) {
            const IRIns *fn_ir = &T->ir[c1->op1];
            if (fn_ir->o == IR_KGC && irt_type(fn_ir->t) == IRT_FUNC) {
              GCfunc *kfn = ir_kfunc(fn_ir);
              if (iscfunc(kfn)) {
                lua_CFunction cf = kfn->c.f;
                uint32_t k;
                for (k = 0; k < nfns; k++) {
                  if (fns[k] == cf)
                    return 1;
                }
              }
            }
          }
        }
      }
    }
  }
  return 0;
}

/* Selectively flush only trace trees whose IR calls a newly blacklisted
** lua_CFunction queued in GG->sj_ccall_flush_fns[], preserving all unrelated
** compiled traces and MCode slabs across the VM. */
void lj_trace_flush_by_cfuncs(lua_State *L)
{
  global_State *g = G(L);
  GG_State *GG = G2GG(g);
  jit_State *J = &GG->J;
  lua_CFunction fns[SJ_CCALL_FLUSH_MAX];
  uint32_t nfns, k;
  MSize N = J->sizetrace;
  uint8_t *dead;
  TraceNo i;
  int any = 0, changed, need_barrier;

  if ((g->hookmask & HOOK_GC)) {
    if (GG->sj_ccall_flush_n > 0 && g->sj_ccall_need_flush == 0)
      g->sj_ccall_need_flush =
        (GG->sj_ccall_flush_n <= SJ_CCALL_FLUSH_MAX) ? 2u : 1u;
    return;
  }
  if (LJ_UNLIKELY(g->sj_ccall_depth > 0 || tvref(g->jit_base) != NULL)) {
    g->sj_ccall_force_exit = 1;
    if (g->sj_ccall_need_flush == 0)
      g->sj_ccall_need_flush =
        (GG->sj_ccall_flush_n <= SJ_CCALL_FLUSH_MAX) ? 2u : 1u;
    return;
  }
#ifdef SJ_VERIFIER
  lj_assertJ(g->sj_ccall_depth == 0 && tvref(g->jit_base) == NULL,
             "VERIFIER#2: lj_trace_flush_by_cfuncs past guard while in JIT/Direct-Bridge");
#endif
  if (GG->sj_ccall_flush_n > SJ_CCALL_FLUSH_MAX || J->state != LJ_TRACE_IDLE ||
      J->cur.traceno != 0) {
    GG->sj_ccall_flush_n = 0;
    if (LJ_UNLIKELY(sj_prof_vm_flag))
      sj_prof_set_flush_reason_default(J, SJ_PROF_FLUSH_CCALL_DEFER);
    lj_trace_flushall(L);
    return;
  }
  nfns = GG->sj_ccall_flush_n;
  GG->sj_ccall_flush_n = 0;
  if (nfns == 0 || N <= 1)
    return;
  for (k = 0; k < nfns; k++)
    fns[k] = GG->sj_ccall_flush_fns[k];

  dead = (uint8_t *)calloc(N, sizeof(uint8_t));
  if (LJ_UNLIKELY(!dead)) {
    if (LJ_UNLIKELY(sj_prof_vm_flag))
      sj_prof_set_flush_reason_default(J, SJ_PROF_FLUSH_CCALL_DEFER);
    lj_trace_flushall(L);
    return;
  }

  /* Pass 1: seed dead[i] (and dead[T->root]) for traces calling fns[]. */
  for (i = 1; i < N; i++) {
    GCtrace *T = traceref(J, i);
    if (!T || T == &J->cur) continue;
    if (sj_trace_calls_cfuncs(T, fns, nfns)) {
      dead[i] = 1;
      if (T->root && T->root < N)
        dead[T->root] = 1;
      any = 1;
    }
  }
  if (!any) {
    free(dead);
    return;
  }

  /* Pass 2: close dead[] over root trees, direct links, and SJPIC hubs. */
  do {
    changed = 0;
    for (i = 1; i < N; i++) {
      GCtrace *T = traceref(J, i);
      TraceNo pno;
      if (!T || T == &J->cur) continue;
      if (dead[i]) {
        if (T->root && T->root < N && !dead[T->root]) {
          dead[T->root] = 1;
          changed = 1;
        }
        continue;
      }
      pno = (T->root != 0) ? (TraceNo)T->ir[REF_BASE].op1 : 0;
      if ((T->root && T->root < N && dead[T->root]) ||
          (T->root != 0 && (pno == 0 || pno >= N || !traceref(J, pno) || dead[pno])) ||
          (T->link && T->link < N && T->linktype != LJ_TRLINK_STITCH && dead[T->link])) {
        dead[i] = 1;
        changed = 1;
        continue;
      }
      {
        const SJPIC *pic;
        for (pic = T->sj_pic; pic != NULL; pic = pic->next) {
          TraceNo cno = pic->first_tr;
          if (cno && cno < N && dead[cno]) {
            dead[i] = 1;
            changed = 1;
            break;
          }
          if (pic->entries && pic->entry_tr && pic->bits) {
            uint32_t j, sz = 1u << pic->bits;
            for (j = 0; j < sz; j++) {
              if (pic->entries[j].key != 0) {
                TraceNo etr = pic->entry_tr[j];
                if (etr && etr < N && dead[etr]) {
                  dead[i] = 1;
                  changed = 1;
                  break;
                }
              }
            }
            if (dead[i]) break;
          }
        }
      }
    }
  } while (changed);

  /* Phase A: unlink and unpatch victim root traces while J->trace[] is intact. */
  for (i = 1; i < N; i++) {
    if (dead[i]) {
      GCtrace *T = traceref(J, i);
      if (T && T != &J->cur && T->root == 0) {
        BCOp op = bc_op(T->startins);
        if (gcref(T->startpt))
          trace_flushroot(J, T);
        if (mref(T->startpc, BCIns) &&
            (op == BC_FORL || op == BC_LOOP || op == BC_ITERL ||
             op == BC_FUNCF || op == BC_ITERN || bc_isret(op)))
          trace_unpatch(J, T);
      }
    }
  }

  /* Phase A2: splice dead nodes out of all pt->trace & surviving nextroot chains. */
  for (i = 1; i < N; i++) {
    GCtrace *T = traceref(J, i);
    if (T && T != &J->cur) {
      if (T->root == 0 && gcref(T->startpt)) {
        GCproto *pt = &gcref(T->startpt)->pt;
        TraceNo nxt = pt->trace;
        MSize hops = N;
        while (nxt && nxt < N && hops-- > 0 &&
               (dead[nxt] || !traceref(J, nxt) || traceref(J, nxt) == &J->cur)) {
          GCtrace *D = traceref(J, nxt);
          nxt = (D && D != &J->cur) ? D->nextroot : 0;
        }
        pt->trace = (nxt && nxt < N && !dead[nxt] && traceref(J, nxt) &&
                     traceref(J, nxt) != &J->cur) ? (TraceNo1)nxt : 0;
      }
      if (!dead[i] && T->nextroot) {
        TraceNo nxt = T->nextroot;
        MSize hops = N;
        while (nxt && nxt < N && hops-- > 0 &&
               (dead[nxt] || !traceref(J, nxt) || traceref(J, nxt) == &J->cur)) {
          GCtrace *D = traceref(J, nxt);
          nxt = (D && D != &J->cur) ? D->nextroot : 0;
        }
        T->nextroot = (nxt && nxt < N && !dead[nxt] && traceref(J, nxt) &&
                       traceref(J, nxt) != &J->cur) ? (TraceNo1)nxt : 0;
      }
    }
  }

  /* Phase B: free MCode spans & SJPIC tables, clear J->trace[] slots. */
  for (i = 1; i < N; i++) {
    if (dead[i]) {
      GCtrace *T = traceref(J, i);
      if (T && T != &J->cur) {
        lj_gdbjit_deltrace(J, T);
        if (T->mcode && T->sj_mcode_alloc_sz) {
          lj_mcode_free_block(J, T->mcode, T->sj_mcode_alloc_sz);
          T->mcode = NULL;
          T->szmcode = 0;
          T->sj_mcode_alloc_sz = 0;
        }
        if (T->sj_mcode_kbot && T->sj_mcode_kbot_sz) {
          lj_mcode_free_block(J, T->sj_mcode_kbot, T->sj_mcode_kbot_sz);
          T->sj_mcode_kbot = NULL;
          T->sj_mcode_kbot_sz = 0;
        }
        {
          SJPIC *pic = T->sj_pic;
          T->sj_pic = NULL;
          while (pic) {
            SJPIC *next = pic->next;
            if (pic->stub && pic->stub_alloc_sz)
              lj_mcode_free_block(J, pic->stub, pic->stub_alloc_sz);
            sj_pic_free_one(pic);
            pic = next;
          }
        }
        T->traceno = T->link = 0;
        T->nextroot = T->nextside = 0;
        if ((g->gc.state == GCStrmark || g->gc.state == GCSatomic) &&
            isblack(obj2gco(T)))
          makewhite(g, obj2gco(T));
        setgcrefnull(J->trace[i]);
        if (i < J->freetrace)
          J->freetrace = i;
      }
    }
  }

  /* Phase C: detach evicted stitch targets & maintain GC trace barriers. */
  need_barrier = (g->gc.state >= GCSpropagate && g->gc.state <= GCSatomic2) ||
                 (g->gc.genflags & (LJ_GC_GEN_ACTIVE | LJ_GC_GEN_SWEEP2GEN));
  for (i = 1; i < N; i++) {
    if (!dead[i]) {
      GCtrace *T = traceref(J, i);
      if (T && T != &J->cur) {
        if (T->linktype == LJ_TRLINK_STITCH && T->link &&
            (T->link >= N || dead[T->link]))
          T->link = 0;
        if (T->nextroot && (T->nextroot >= N || dead[T->nextroot]))
          T->nextroot = 0;
        if (need_barrier) {
          if (T->nextroot)
            lj_gc_barriertrace(g, T->nextroot);
          if (T->root == 0 && gcref(T->startpt)) {
            GCproto *pt = &gcref(T->startpt)->pt;
            if (pt->trace)
              lj_gc_barriertrace(g, pt->trace);
          }
        }
      }
    }
  }

  g->gcgen.trmark_had_flush = 1;
  lj_mcode_reclaim(J);
  free(dead);
}
#endif
