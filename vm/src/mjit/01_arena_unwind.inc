/* ======================================================================== */
/* == Section 1: Arena Allocator, Unwind Registration & Root Entry State == */
/* ======================================================================== */

#define MJIT_ARENA_SIZE		(2u * 1024u * 1024u)	/* 2 MB RWX arena. */
#define MJIT_CODE_ALIGN		16u
#define MJIT_EH_HEADER_SIZE	160u			/* 16B-aligned CIE+3 FDEs or 3 RUNTIME_FUNCTIONs+UNWIND_INFOs. */

/* Diagnostic `SJCODE` stub IDs parsed by `tools/sjcode.py` (`stub_names()`). */
enum {
  STUB_TGETS = 0,
  STUB_EXT_BRIDGE,
  STUB_OSR_EXIT,
  STUB__MAX
};

#if LJ_ABI_WIN
#define MJIT_WIN64_UW_EXT_OFS	48u
#define MJIT_WIN64_UW_OSR_OFS	80u
#define MJIT_WIN64_UW_SHL_OFS	112u
#else
#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS		MAP_ANON
#endif

#if LJ_UNWIND_EXT
extern void __register_frame(const void *);
extern void __deregister_frame(const void *);
#ifdef LUA_USE_ASSERT
#ifndef lj_err_c
struct dwarf_eh_bases { void *tbase, *dbase, *func; };
extern const void *_Unwind_Find_FDE(void *pc, struct dwarf_eh_bases *bases);
#endif
#endif
#endif
#endif

/* Direct-Bridge fast cache (256 slots, keyed by (lua_CFunction, uv0_key) so
** all DST Luna thunks with match_uv0_lud == 1 hit in O(1)!). */
#define MJIT_DCACHE_SIZE	256u
#define MJIT_DCACHE_MASK	(MJIT_DCACHE_SIZE - 1u)
#define MJIT_INIT_ROOTS		256u

typedef struct SJMjitDirectCache {
  lua_CFunction cfunc;
  uint64_t uv0_key;		/* 0 if no lightud uv0, else fn->c.upvalue[0].u64. */
  const SJDirectEntry *de;	/* NULL = negative cache (known non-direct). */
} SJMjitDirectCache;

typedef struct SJMjitRootSlot {
  lua_State *L;
  uintptr_t cf;			/* Enclosing interpreter cframe_raw(L->cframe). */
  uint64_t r12;			/* Saved host r12 across Tier-1 execution & OSR. */
  uint64_t r13;			/* Saved host r13 across Tier-1 execution & OSR. */
} SJMjitRootSlot;

typedef struct SJMjitArena {
  struct SJMjitArena *next;
  uint8_t *base;
  size_t size;
  size_t used;
  int eh_registered;
  uint32_t ext_bridge_ofs;
  uint32_t osr_exit_ofs;
  uint32_t methods_ofs;
} SJMjitArena;

typedef struct SJMjitMeta {
  struct SJMjitMeta *next;
  struct SJMjitMeta *prev;
  GCproto *pt;
  void *entry;
  uint32_t code_size;
  SJMjitGGetIC *gget_ics;
  uint32_t ngget_ics;
  SJMjitCallIC *call_ics;
  uint32_t ncall_ics;
  SJMjitIC *tab_ics;
  uint32_t ntab_ics;
} SJMjitMeta;

typedef struct SJMjitState {
  SJMjitArena *arenas;
  SJMjitMeta *metas;
  SJMjitStats stats;
  size_t arena_bytes, arena_limit;
  uint32_t dcache_direct_count;
  uint32_t nroots;
  uint32_t caproots;
  SJMjitRootSlot *roots;
#if LJ_TARGET_LINUX
  uint8_t *thp_pool[6];
  uint32_t thp_avail;
  int boot_thp_done;
#endif
  SJMjitDirectCache dcache[MJIT_DCACHE_SIZE];
  /* Reusable Copy-and-Patch compiler scratch (hot/cold buffers, fixups, per-PC
  ** maps), kept across `mjit_compile_impl` calls to avoid ~7 malloc/realloc/free
  ** round-trips per compiled function. Owned by `04_copy_and_patch.inc`. */
  uint8_t *scr_hot, *scr_cold;
  uint32_t scr_hot_cap, scr_cold_cap;
  void *scr_fixups;
  uint32_t scr_fixups_cap;
  uint32_t scr_bc_cap;
  int32_t *scr_bc_off;
  uint8_t *scr_is_target;
} SJMjitState;

/* Unified internal compiled MJIT method calling convention (`sysv_abi` on BOTH
** Linux and Win64 so rbx/rbp/r12..r15 are preserved and XMM0..15 stay volatile!). */
typedef uint64_t (__attribute__((sysv_abi)) *sj_mjit_int_fn)(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint32_t nargs1);

/* Record host r12/r13 at the VM -> MJIT root boundary (`sj_arena_ext_bridge`).
** Automatically prunes any deeper slots whose CFrames unwound via `lj_err_throw`. */
static void mjit_c_save_host_regs(lua_State *L, uint64_t host_r12, uint64_t host_r13)
{
  SJMjitState *ms = (SJMjitState *)G(L)->sj_mjit_state;
  uintptr_t cf = (uintptr_t)cframe_raw(L->cframe);
  uintptr_t cur_sp = (uintptr_t)&cf;
  if (LJ_UNLIKELY(!ms)) return;
  while (ms->nroots > 0 && ms->roots[ms->nroots - 1u].cf <= cur_sp)
    ms->nroots--;
  if (LJ_UNLIKELY(ms->nroots >= ms->caproots)) {
    uint32_t ncap = ms->caproots ? ms->caproots * 2u : MJIT_INIT_ROOTS;
    SJMjitRootSlot *nr = (SJMjitRootSlot *)realloc(ms->roots, ncap * sizeof(SJMjitRootSlot));
    if (!nr) return;
    ms->roots = nr;
    ms->caproots = ncap;
  }
  {
    SJMjitRootSlot *s = &ms->roots[ms->nroots++];
    s->L = L;
    s->cf = cf;
    s->r12 = host_r12;
    s->r13 = host_r13;
  }
}

/* Restore host r12/r13 right before `sj_arena_osr_exit` jumps to `lj_vm_mjit_osr_exit`. */
static void mjit_c_pop_osr_regs(lua_State *L, uint64_t *out_r12_r13)
{
  SJMjitState *ms = (SJMjitState *)G(L)->sj_mjit_state;
  uintptr_t cf = (uintptr_t)cframe_raw(L->cframe);
  uintptr_t cur_sp = (uintptr_t)&cf;
  uint32_t i;
#ifdef SJ_VERIFIER
  lj_assertL(L->base >= tvref(L->stack) + 1 + LJ_FR2 &&
             L->base <= tvref(L->maxstack) + LJ_STACK_EXTRA &&
             tvisfunc(L->base - 2) && isluafunc(funcV(L->base - 2)),
             "MJIT OSR exit frame [base - 2] is not GCfuncL");
  lj_assertL(((uint64_t)(L->base - 1)->u64 & ~LJ_GCVMASK) == 0,
             "MJIT OSR exit frame [base - 1] holds unexpected tagged TValue");
#endif
  out_r12_r13[0] = 0;
  out_r12_r13[1] = 0;
  if (LJ_UNLIKELY(!ms)) return;
  while (ms->nroots > 0 && ms->roots[ms->nroots - 1u].cf <= cur_sp)
    ms->nroots--;
  for (i = 0; i < ms->nroots; i++) {
    if (ms->roots[i].L == L && ms->roots[i].cf == cf) {
      out_r12_r13[0] = ms->roots[i].r12;
      out_r12_r13[1] = ms->roots[i].r13;
      ms->nroots = i;
      return;
    }
  }
  lj_assertG_(G(L), 0, "missing MJIT OSR root slot for cframe");
}

/* Standard C root entry wrapper called by `sj_arena_ext_bridge`:
** GCC / MinGW-GCC emits full platform `.eh_frame` / `.pdata` unwind saves for
** all host callee-saved GPRs and Win64 `XMM6..XMM15`, records host `r12`/`r13`,
** and dispatches into the unified internal `sysv_abi` method shell at `entry + 16`! */
static uint64_t mjit_c_enter_root(lua_State *L, void *disp, uint32_t nargs1,
                                  GCproto *pt, uint64_t host_r12, uint64_t host_r13)
{
  SJMjitState *ms = (SJMjitState *)G(L)->sj_mjit_state;
  uintptr_t cf = (uintptr_t)cframe_raw(L->cframe);
  void *ext_entry = pt->sj_mjit_entry;
  sj_mjit_int_fn fn;
  uint64_t packed;
  mjit_c_save_host_regs(L, host_r12, host_r13);
  if (LJ_UNLIKELY(!ext_entry && pt->sj_mjit_meta))
    ext_entry = ((SJMjitMeta *)pt->sj_mjit_meta)->entry;
  fn = (sj_mjit_int_fn)((uint8_t *)ext_entry + 16u);
  packed = fn(L, mref(pt->k, const TValue), disp, L->base, nargs1);
  if (LJ_LIKELY(ms != NULL)) {
    uintptr_t cur_sp = (uintptr_t)&cf;
    while (ms->nroots > 0 && ms->roots[ms->nroots - 1u].cf <= cur_sp)
      ms->nroots--;
    if (ms->nroots > 0 &&
        ms->roots[ms->nroots - 1u].L == L &&
        ms->roots[ms->nroots - 1u].cf == cf) {
      ms->nroots--;
    }
  }
  return packed;
}

#if LJ_TARGET_WINDOWS
static uint64_t mjit_now_ns(void)
{
  static LARGE_INTEGER freq;
  LARGE_INTEGER cnt;
  if (LJ_UNLIKELY(freq.QuadPart == 0))
    QueryPerformanceFrequency(&freq);
  QueryPerformanceCounter(&cnt);
  if (freq.QuadPart == 0) return 0;
  {
    uint64_t q = (uint64_t)cnt.QuadPart;
    uint64_t f = (uint64_t)freq.QuadPart;
    return (q / f) * 1000000000ULL + ((q % f) * 1000000000ULL) / f;
  }
}

static void mjit_arena_free_mem(void *mem, size_t sz)
{
  UNUSED(sz);
  VirtualFree(mem, 0, MEM_RELEASE);
}
#else
static uint64_t mjit_now_ns(void)
{
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void mjit_arena_free_mem(void *mem, size_t sz)
{
  munmap(mem, sz);
}
#endif

/* Defined in `04_copy_and_patch.inc` after stencil tables are included. */
static int mjit_arena_init_bridges_and_eh(SJMjitArena *a);

#if LJ_TARGET_LINUX
#ifndef MADV_HUGEPAGE
#define MADV_HUGEPAGE 14
#endif
#ifndef MADV_POPULATE_WRITE
#define MADV_POPULATE_WRITE 23
#endif
#define SJ_MJIT_HUGE_ALIGN (2u * 1024u * 1024u)

static uint8_t *mjit_mmap_arena(size_t sz, int allow_thp)
{
  if (allow_thp && sz >= SJ_MJIT_HUGE_ALIGN && (sz & (SJ_MJIT_HUGE_ALIGN - 1u)) == 0) {
    size_t extra = sz + SJ_MJIT_HUGE_ALIGN;
    uint8_t *raw = (uint8_t *)mmap(NULL, extra, PROT_READ | PROT_WRITE | PROT_EXEC,
                                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (raw != MAP_FAILED) {
      uintptr_t raddr = (uintptr_t)raw;
      uintptr_t aaddr = (raddr + (SJ_MJIT_HUGE_ALIGN - 1u)) &
                        ~(uintptr_t)(SJ_MJIT_HUGE_ALIGN - 1u);
      size_t head = (size_t)(aaddr - raddr);
      size_t tail = extra - head - sz;
      uint8_t *aligned = (uint8_t *)aaddr;
      if (head) munmap(raw, head);
      if (tail) munmap(aligned + sz, tail);
      (void)madvise(aligned, sz, MADV_HUGEPAGE);
      (void)madvise(aligned, sz, MADV_POPULATE_WRITE);
      return aligned;
    }
  }
  {
    uint8_t *p = (uint8_t *)mmap(NULL, sz, PROT_READ | PROT_WRITE | PROT_EXEC,
                                 MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return NULL;
    sj_base_pages(p, sz);
    return p;
  }
}
#endif

static SJMjitArena *mjit_arena_new(SJMjitState *ms, size_t min_code_sz)
{
  size_t sz = MJIT_ARENA_SIZE;
  uint8_t *mem;
  SJMjitArena *a;
  if (min_code_sz + MJIT_EH_HEADER_SIZE + 4096u > sz) {
    sz = (min_code_sz + MJIT_EH_HEADER_SIZE + 4096u + 4095u) & ~(size_t)4095u;
  }
  if (sz > ms->arena_limit - ms->arena_bytes) return NULL;
#if LJ_TARGET_LINUX
  if (sz == MJIT_ARENA_SIZE && sj_eager_thp()) {
    if (ms->thp_avail > 0) {
      mem = ms->thp_pool[--ms->thp_avail];
    } else if (ms->stats.arenas_alloc == 0) {
      mem = mjit_mmap_arena(sz, 1);
    } else if (!ms->boot_thp_done) {
      uint32_t k;
      ms->boot_thp_done = 1;
      mem = mjit_mmap_arena(sz, 1);
      for (k = 0; k < 5u && (k + 2u) * sz <= ms->arena_limit - ms->arena_bytes; k++) {
        uint8_t *p = mjit_mmap_arena(sz, 1);
        if (!p) break;
        ms->thp_pool[ms->thp_avail++] = p;
      }
    } else {
      mem = mjit_mmap_arena(sz, 0);
    }
  } else {
    mem = mjit_mmap_arena(sz, 0);
  }
  if (!mem) return NULL;
#elif LJ_TARGET_WINDOWS
  mem = (uint8_t *)VirtualAlloc(NULL, sz, MEM_COMMIT | MEM_RESERVE,
                                PAGE_EXECUTE_READWRITE);
  if (!mem) return NULL;
#else
  mem = (uint8_t *)mmap(NULL, sz, PROT_READ | PROT_WRITE | PROT_EXEC,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (mem == MAP_FAILED) return NULL;
#endif
  a = (SJMjitArena *)calloc(1, sizeof(SJMjitArena));
  if (!a) {
    mjit_arena_free_mem(mem, sz);
    return NULL;
  }
  a->eh_registered = 0;
  a->base = mem;
  a->size = sz;
  a->used = MJIT_EH_HEADER_SIZE;
  if (!mjit_arena_init_bridges_and_eh(a)) {
    mjit_arena_free_mem(mem, sz);
    free(a);
    return NULL;
  }
  a->next = ms->arenas;
  ms->arenas = a;
  ms->arena_bytes += sz;
  ms->stats.arenas_alloc++;
  lj_mcode_notify_range((uint64_t)(uintptr_t)mem, (uint64_t)sz, 2u);
  return a;
}

static void *mjit_arena_alloc(SJMjitState *ms, size_t code_sz, SJMjitArena **out_arena)
{
  size_t aligned = (code_sz + MJIT_CODE_ALIGN - 1u) & ~(size_t)(MJIT_CODE_ALIGN - 1u);
  SJMjitArena *a = ms->arenas;
  if (!a || a->used + aligned > a->size) {
    a = mjit_arena_new(ms, aligned);
    if (!a) return NULL;
  }
  *out_arena = a;
  {
    void *p = a->base + a->used;
    a->used += aligned;
    return p;
  }
}

/* `STARVEJIT_TRACE=0`: Tier-1.5-only diagnostics/benchmark mode. MJIT methods
** never emit Tier-2 loop hotcount/promotion stencils and never count towards
** `BC_JFUNCF` promotion (process-wide, like every other `STARVEJIT_*` knob). */
static int sj_mjit_no_t2 = 0;

void lj_mjit_initstate(global_State *g)
{
  const char *env = getenv("STARVEJIT_MJIT");
  const char *henv = getenv("STARVEJIT_MJIT_HOTFUNC");
  const char *t2env = getenv("STARVEJIT_MJIT_T2_HOTFUNC");
  const char *trenv = getenv("STARVEJIT_TRACE");
  g->sj_mjit_enabled = 1;
  g->sj_mjit_active = 0;
  g->sj_mjit_hotfunc = 4;
  g->sj_mjit_t2_hotfunc = 48;
  g->sj_mjit_gc_epoch = 1;
  g->sj_mjit_state = NULL;
  if (env && env[0] == '0' && env[1] == '\0')
    g->sj_mjit_enabled = 0;
  if (henv && henv[0] != '\0') {
    char *endp = NULL;
    unsigned long v = strtoul(henv, &endp, 10);
    if (endp && endp != henv) {
      if (v < 1) v = 1;
      if (v > 65535) v = 65535;
      g->sj_mjit_hotfunc = (uint16_t)v;
    }
  }
  if (t2env && t2env[0] != '\0') {
    char *endp = NULL;
    unsigned long v = strtoul(t2env, &endp, 10);
    if (endp && endp != t2env) {
      if (v > 65535) v = 65535;
      g->sj_mjit_t2_hotfunc = (uint16_t)v;
    }
  }
  sj_mjit_no_t2 = (trenv && trenv[0] == '0' && trenv[1] == '\0');
  if (sj_mjit_no_t2) {
    g->sj_mjit_t2_hotfunc = 0;
    if (!henv || henv[0] == '\0')
      g->sj_mjit_hotfunc = 1;
  }
}

void lj_mjit_freestate(global_State *g)
{
  SJMjitState *ms = (SJMjitState *)g->sj_mjit_state;
  if (!ms) return;
  {
    const char *senv = getenv("STARVEJIT_MJIT_STATS");
    if (senv && senv[0] == '1') {
      double us_per = ms->stats.compiled_funcs
        ? ((double)ms->stats.compile_ns / 1000.0) / (double)ms->stats.compiled_funcs
        : 0.0;
      fprintf(stderr,
        "[StarveJIT MJIT] compiled=%llu failed=%llu mcode=%.1fKB compile=%.2fms (%.2fus/func) arenas=%llu\n",
        (unsigned long long)ms->stats.compiled_funcs,
        (unsigned long long)ms->stats.failed_funcs,
        (double)ms->stats.mcode_bytes / 1024.0,
        (double)ms->stats.compile_ns / 1e6,
        us_per,
        (unsigned long long)ms->stats.arenas_alloc);
    }
  }
  free(ms->scr_hot);
  free(ms->scr_cold);
  free(ms->scr_fixups);
  free(ms->scr_bc_off);
  free(ms->scr_is_target);
  while (ms->metas) {
    SJMjitMeta *m = ms->metas;
    ms->metas = m->next;
    free(m->gget_ics);
    free(m->call_ics);
    free(m->tab_ics);
    free(m);
  }
  while (ms->arenas) {
    SJMjitArena *a = ms->arenas;
    ms->arenas = a->next;
#if LJ_ABI_WIN
    if (a->eh_registered)
      RtlDeleteFunctionTable((PRUNTIME_FUNCTION)a->base);
#elif LJ_UNWIND_EXT
    if (a->eh_registered)
      __deregister_frame(a->base);
#endif
    lj_mcode_notify_range((uintptr_t)a->base, 0, 2u);
    mjit_arena_free_mem(a->base, a->size);
    free(a);
  }
#if LJ_TARGET_LINUX
  while (ms->thp_avail > 0) {
    munmap(ms->thp_pool[--ms->thp_avail], MJIT_ARENA_SIZE);
  }
#endif
  free(ms->roots);
  free(ms);
  g->sj_mjit_state = NULL;
}

void lj_mjit_freeproto(global_State *g, GCproto *pt)
{
  SJMjitMeta *m = (SJMjitMeta *)pt->sj_mjit_meta;
  if (m) {
    SJMjitState *ms = (SJMjitState *)g->sj_mjit_state;
    if (ms) {
      if (m->prev) m->prev->next = m->next;
      else if (ms->metas == m) ms->metas = m->next;
      if (m->next) m->next->prev = m->prev;
    }
    free(m->gget_ics);
    free(m->call_ics);
    free(m->tab_ics);
    free(m);
    pt->sj_mjit_meta = NULL;
  }
  pt->sj_mjit_entry = NULL;
  pt->sj_mjit_calls = 0;
  pt->sj_mjit_t2_cnt = 0;
  pt->sj_mjit_t2_tries = 0;
}

void lj_mjit_flushproto(global_State *g, GCproto *pt, int disable)
{
  UNUSED(g);
  pt->sj_mjit_entry = NULL;
  pt->sj_mjit_calls = 0;
  pt->sj_mjit_t2_cnt = 0;
  pt->sj_mjit_t2_tries = 0;
  pt->sj_mjit_flags &= ~(uint16_t)(SJ_MJIT_F_COMPILED | SJ_MJIT_F_FAILED | SJ_MJIT_F_NO_T2_FUNC);
  if (disable)
    pt->sj_mjit_flags |= (uint16_t)SJ_MJIT_F_DISABLED;
}

void lj_mjit_flushall(global_State *g)
{
  SJMjitState *ms = (SJMjitState *)g->sj_mjit_state;
  SJMjitMeta *m;
  if (!ms) return;
  for (m = ms->metas; m; m = m->next) {
    if (m->pt) {
      m->pt->sj_mjit_entry = NULL;
      m->pt->sj_mjit_calls = 0;
      m->pt->sj_mjit_t2_cnt = 0;
      m->pt->sj_mjit_t2_tries = 0;
      m->pt->sj_mjit_flags &= ~(uint16_t)(SJ_MJIT_F_COMPILED | SJ_MJIT_F_FAILED | SJ_MJIT_F_NO_T2_FUNC);
    }
  }
}

void lj_mjit_getstats(global_State *g, SJMjitStats *out)
{
  SJMjitState *ms = (SJMjitState *)g->sj_mjit_state;
  if (!ms) {
    memset(out, 0, sizeof(*out));
    return;
  }
  *out = ms->stats;
}

uint32_t lj_mjit_get_ranges(global_State *g, struct SJCodeRange *out, uint32_t max_ranges)
{
  SJMjitState *ms = g ? (SJMjitState *)g->sj_mjit_state : NULL;
  SJMjitArena *a;
  uint32_t n = 0;
  if (!ms || !out || max_ranges == 0) return 0;
  for (a = ms->arenas; a && n < max_ranges; a = a->next) {
    if (a->base && a->size) {
      out[n].base = (uint64_t)(uintptr_t)a->base;
      out[n].size = (uint64_t)a->size;
      out[n].kind = 2u;
      out[n].pad = 0;
      n++;
    }
  }
  return n;
}
