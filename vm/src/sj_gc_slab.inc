#ifdef SJ_USE_SLAB
#include <stdio.h>

/* 25-class segregated slab allocator with intrusive freelists (<= 1600B).
** Includes exact 448B (hbits=4), 832B (hbits=5), and 1600B (hbits=6) colocated bins. */
enum {
  SJ_SLAB_SZ_CLS0  = 16,   SJ_SLAB_SZ_CLS1  = 24,   SJ_SLAB_SZ_CLS2  = 32,
  SJ_SLAB_SZ_CLS3  = 40,   SJ_SLAB_SZ_CLS4  = 48,   SJ_SLAB_SZ_CLS5  = 56,
  SJ_SLAB_SZ_CLS6  = 64,   SJ_SLAB_SZ_CLS7  = 72,   SJ_SLAB_SZ_CLS8  = 80,
  SJ_SLAB_SZ_CLS9  = 88,   SJ_SLAB_SZ_CLS10 = 96,   SJ_SLAB_SZ_CLS11 = 112,
  SJ_SLAB_SZ_CLS12 = 128,  SJ_SLAB_SZ_CLS13 = 160,  SJ_SLAB_SZ_CLS14 = 192,
  SJ_SLAB_SZ_CLS15 = 256,  SJ_SLAB_SZ_CLS16 = 320,  SJ_SLAB_SZ_CLS17 = 384,
  SJ_SLAB_SZ_CLS18 = 448,  SJ_SLAB_SZ_CLS19 = 512,  SJ_SLAB_SZ_CLS20 = 768,
  SJ_SLAB_SZ_CLS21 = 832,  SJ_SLAB_SZ_CLS22 = 1024, SJ_SLAB_SZ_CLS23 = 1536,
  SJ_SLAB_SZ_CLS24 = 1600
};

LJ_DATADEF const uint16_t sj_slab_cls2sz[SJ_SLAB_NCLASSES] = {
  SJ_SLAB_SZ_CLS0,  SJ_SLAB_SZ_CLS1,  SJ_SLAB_SZ_CLS2,  SJ_SLAB_SZ_CLS3,
  SJ_SLAB_SZ_CLS4,  SJ_SLAB_SZ_CLS5,  SJ_SLAB_SZ_CLS6,  SJ_SLAB_SZ_CLS7,
  SJ_SLAB_SZ_CLS8,  SJ_SLAB_SZ_CLS9,  SJ_SLAB_SZ_CLS10,
  SJ_SLAB_SZ_CLS11, SJ_SLAB_SZ_CLS12, SJ_SLAB_SZ_CLS13, SJ_SLAB_SZ_CLS14,
  SJ_SLAB_SZ_CLS15, SJ_SLAB_SZ_CLS16, SJ_SLAB_SZ_CLS17, SJ_SLAB_SZ_CLS18,
  SJ_SLAB_SZ_CLS19, SJ_SLAB_SZ_CLS20, SJ_SLAB_SZ_CLS21, SJ_SLAB_SZ_CLS22,
  SJ_SLAB_SZ_CLS23, SJ_SLAB_SZ_CLS24
};

LJ_DATADEF const uint8_t sj_slab_sz2cls[(SJ_SLAB_MAX_SIZE >> SJ_SLAB_QUANTUM_SHIFT) + 1] = {
  /* 0..12 (0..96B) */
  0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10,
  /* 13..14 (97..112B) */
  11, 11,
  /* 15..16 (113..128B) */
  12, 12,
  /* 17..20 (129..160B) */
  13, 13, 13, 13,
  /* 21..24 (161..192B) */
  14, 14, 14, 14,
  /* 25..32 (193..256B) */
  15, 15, 15, 15, 15, 15, 15, 15,
  /* 33..40 (257..320B) */
  16, 16, 16, 16, 16, 16, 16, 16,
  /* 41..48 (321..384B) */
  17, 17, 17, 17, 17, 17, 17, 17,
  /* 49..56 (385..448B) */
  18, 18, 18, 18, 18, 18, 18, 18,
  /* 57..64 (449..512B) */
  19, 19, 19, 19, 19, 19, 19, 19,
  /* 65..96 (513..768B) */
  20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20,
  20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20,
  /* 97..104 (769..832B) */
  21, 21, 21, 21, 21, 21, 21, 21,
  /* 105..128 (833..1024B) */
  22, 22, 22, 22, 22, 22, 22, 22, 22, 22, 22, 22, 22, 22, 22, 22,
  22, 22, 22, 22, 22, 22, 22, 22,
  /* 129..192 (1025..1536B) */
  23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,
  23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,
  23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,
  23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,
  /* 193..200 (1537..1600B) */
  24, 24, 24, 24, 24, 24, 24, 24
};

#if LJ_GC64
LJ_STATIC_ASSERT(SJ_SLAB_MAX_SIZE == SJ_SLAB_SZ_CLS24);
LJ_STATIC_ASSERT(SJ_SLAB_MAX_SIZE ==
                 sizeof(GCtab) + (1u << SJ_SLAB_MAX_HBITS) * sizeof(Node));
LJ_STATIC_ASSERT(SJ_SLAB_CLS_LFUNC0 == 3u &&
                 SJ_SLAB_SZ_CLS2 < sizeLfunc(0) &&
                 sizeLfunc(0) <= SJ_SLAB_SZ_CLS3);
LJ_STATIC_ASSERT(SJ_SLAB_SZ_CLS3 < sizeLfunc(1) &&
                 sizeLfunc(1) <= SJ_SLAB_SZ_CLS4);
LJ_STATIC_ASSERT(SJ_SLAB_SZ_CLS4 < sizeLfunc(2) &&
                 sizeLfunc(2) <= SJ_SLAB_SZ_CLS5);
LJ_STATIC_ASSERT(SJ_SLAB_CLS_UPVAL == 4u &&
                 SJ_SLAB_SZ_CLS3 < sizeof(GCupval) &&
                 sizeof(GCupval) <= SJ_SLAB_SZ_CLS4);
LJ_STATIC_ASSERT(SJ_SLAB_CLS_TAB == 6u &&
                 SJ_SLAB_SZ_CLS5 < sizeof(GCtab) &&
                 sizeof(GCtab) <= SJ_SLAB_SZ_CLS6);
LJ_STATIC_ASSERT(SJ_SLAB_CLS_SHAPE0 == 8u && SJ_SLAB_CLS_SHAPE_BASE == 9u &&
                 SJ_SLAB_SZ_CLS8 == sizeof(GCtab) + 2u * sizeof(TValue) &&
                 SJ_SLAB_SZ_CLS10 == sizeof(GCtab) + 4u * sizeof(TValue));
#endif

#if LJ_TARGET_LINUX || LJ_TARGET_WINDOWS
void sj_slab_enable_reserve(global_State *g)
{
  GG_State *GG = G2GG(g);
  const char *env = getenv("STARVEJIT_SLAB_RESERVE_MB");
#if LJ_TARGET_LINUX
  uint32_t mb = SJ_SLAB_RESERVE_SUPER / (1024u * 1024u);
#else
  uint32_t mb = 0u;
#endif
  if (env && env[0] != '\0') {
    char *endp = NULL;
    unsigned long v = strtoul(env, &endp, 10);
    if (endp && endp != env) {
      if (v > 128ul) v = 128ul;
      mb = (uint32_t)v;
    }
  }
  GG->sj_slab_res_target_blks = mb * 16u; /* 16 x 64 KB = 1 MB */
  GG->sj_slab_res_enabled = (mb > 0u) ? 1u : 0u;
}

#if LJ_TARGET_LINUX
static uint32_t sj_slab_reserve_grow(global_State *g, size_t nbytes, int allow_thp)
{
  GG_State *GG = G2GG(g);
  size_t sz;
  uint32_t nblks, i;
  void *p = MAP_FAILED;
  SJSlabSuper *sb;
  if (nbytes < SJ_SLAB_RESERVE_REFILL)
    nbytes = SJ_SLAB_RESERVE_REFILL;
  if (nbytes > SJ_SLAB_RESERVE_MAXREQ)
    nbytes = SJ_SLAB_RESERVE_MAXREQ;
  sz = (nbytes + (SJ_SLAB_RESERVE_BLK - 1u)) & ~(size_t)(SJ_SLAB_RESERVE_BLK - 1u);
  /* R34A: Boot-only 2 MB THP superblock backing for the initial slab reserve
  ** (eliminates millions of dTLB misses on Lua tables; NEVER used mid-run!). */
  if (allow_thp && sj_eager_thp() && sz >= SJ_SLAB_HUGE_ALIGN && (sz & (SJ_SLAB_HUGE_ALIGN - 1u)) == 0) {
    size_t extra = sz + SJ_SLAB_HUGE_ALIGN;
    char *raw = (char *)mmap(NULL, extra, PROT_READ | PROT_WRITE,
                             MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (raw != MAP_FAILED) {
      uintptr_t raddr = (uintptr_t)raw;
      uintptr_t aaddr = (raddr + (SJ_SLAB_HUGE_ALIGN - 1u)) &
                        ~(uintptr_t)(SJ_SLAB_HUGE_ALIGN - 1u);
      size_t head = (size_t)(aaddr - raddr);
      size_t tail = extra - head - sz;
      char *aligned = (char *)aaddr;
      if (head) munmap(raw, head);
      if (tail) munmap(aligned + sz, tail);
      if (LJ_LIKELY(checkptrGC(aligned) && checkptrGC(aligned + sz - 1u))) {
        (void)madvise(aligned, sz, MADV_HUGEPAGE);
        p = (void *)aligned;
      } else {
        munmap(aligned, sz);
      }
    }
  }
  if (p == MAP_FAILED) {
    p = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (LJ_UNLIKELY(p == MAP_FAILED))
      return 0;
    if (LJ_UNLIKELY(!checkptrGC(p) || !checkptrGC((char *)p + sz - 1u))) {
      munmap(p, sz);
      return 0;
    }
    sj_base_pages(p, sz);
  }
  if (madvise(p, sz, MADV_POPULATE_WRITE) != 0) {
    volatile char *vp = (volatile char *)p;
    size_t o;
    for (o = 0; o < sz; o += 4096u)
      vp[o] = 0;
  }
  sb = (SJSlabSuper *)g->allocf(g->allocd, NULL, 0, sizeof(SJSlabSuper));
  if (LJ_UNLIKELY(sb == NULL)) {
    munmap(p, sz);
    return 0;
  }
  sb->base = p;
  sb->size = sz;
  sb->next = GG->sj_slab_res_supers;
  GG->sj_slab_res_supers = sb;
  nblks = (uint32_t)(sz / SJ_SLAB_RESERVE_BLK);
  for (i = nblks; i > 0; i--) {
    void *blk = (char *)p + (size_t)(i - 1u) * SJ_SLAB_RESERVE_BLK;
    *(void **)blk = GG->sj_slab_res_free;
    GG->sj_slab_res_free = blk;
  }
  GG->sj_slab_res_avail += nblks;
  GG->sj_slab_res_total += nblks;
  return nblks;
}
#elif LJ_TARGET_WINDOWS
static uint32_t sj_slab_reserve_grow(global_State *g, size_t nbytes, int allow_thp)
{
  GG_State *GG = G2GG(g);
  size_t sz, o;
  uint32_t nblks, i;
  DWORD olderr;
  void *p;
  volatile char *vp;
  SJSlabSuper *sb;
  UNUSED(allow_thp);
  if (nbytes < SJ_SLAB_RESERVE_REFILL)
    nbytes = SJ_SLAB_RESERVE_REFILL;
  if (nbytes > SJ_SLAB_RESERVE_MAXREQ)
    nbytes = SJ_SLAB_RESERVE_MAXREQ;
  sz = (nbytes + (SJ_SLAB_RESERVE_BLK - 1u)) & ~(size_t)(SJ_SLAB_RESERVE_BLK - 1u);
  olderr = GetLastError();
  /* VirtualAlloc with NULL address returns 64 KB-aligned regions on Windows.
  ** Commit and pre-touch every 4 KB page so gameplay bursts take 0 page faults. */
  p = LJ_WIN_VALLOC(NULL, sz, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
  if (LJ_UNLIKELY(p == NULL)) {
    SetLastError(olderr);
    return 0;
  }
  if (LJ_UNLIKELY(!checkptrGC(p) || !checkptrGC((char *)p + sz - 1u) ||
                  (((uintptr_t)p & (SJ_SLAB_RESERVE_BLK - 1u)) != 0))) {
    VirtualFree(p, 0, MEM_RELEASE);
    SetLastError(olderr);
    return 0;
  }
  SetLastError(olderr);
  vp = (volatile char *)p;
  for (o = 0; o < sz; o += 4096u)
    vp[o] = 0;
  sb = (SJSlabSuper *)g->allocf(g->allocd, NULL, 0, sizeof(SJSlabSuper));
  if (LJ_UNLIKELY(sb == NULL)) {
    olderr = GetLastError();
    VirtualFree(p, 0, MEM_RELEASE);
    SetLastError(olderr);
    return 0;
  }
  sb->base = p;
  sb->size = sz;
  sb->next = GG->sj_slab_res_supers;
  GG->sj_slab_res_supers = sb;
  nblks = (uint32_t)(sz / SJ_SLAB_RESERVE_BLK);
  for (i = nblks; i > 0; i--) {
    void *blk = (char *)p + (size_t)(i - 1u) * SJ_SLAB_RESERVE_BLK;
    *(void **)blk = GG->sj_slab_res_free;
    GG->sj_slab_res_free = blk;
  }
  GG->sj_slab_res_avail += nblks;
  GG->sj_slab_res_total += nblks;
  return nblks;
}
#endif
#endif

LJ_NOINLINE void *sj_slab_refill(global_State *g, uint32_t cls)
{
  SJSlabBin *bin = &g->sj_slab.bins[cls];
  uint32_t slot_sz = sj_slab_cls2sz[cls];
  uint32_t csz, min_csz, nslots;
  uint32_t chunk_flags = 0;
  SJSlabChunk *chunk = NULL;
  char *slots;
  lj_assertG(bin->freelist == NULL && bin->bump == bin->bump_end,
             "slab refill on non-empty bin");
  if (bin->nchunks == 0)
    csz = 4064u;
  else if (bin->nchunks == 1)
    csz = 16352u;
  else
    csz = 65504u;
  min_csz = (uint32_t)sizeof(SJSlabChunk) + 4u * slot_sz;
  if (csz < min_csz) csz = min_csz;
  nslots = (csz - (uint32_t)sizeof(SJSlabChunk)) / slot_sz;
  csz = (uint32_t)sizeof(SJSlabChunk) + nslots * slot_sz;
#if LJ_TARGET_LINUX || LJ_TARGET_WINDOWS
  if (bin->nchunks >= 2u && csz <= SJ_SLAB_RESERVE_BLK &&
      G2GG(g)->sj_slab_res_enabled) {
    GG_State *GG = G2GG(g);
    if (LJ_UNLIKELY(GG->sj_slab_res_free == NULL)) {
      int boot_thp = (GG->sj_slab_res_total == 0);
      size_t grow = (boot_thp && GG->sj_slab_res_target_blks > 0)
                      ? (size_t)GG->sj_slab_res_target_blks * SJ_SLAB_RESERVE_BLK
                      : SJ_SLAB_RESERVE_REFILL;
      sj_slab_reserve_grow(g, grow, boot_thp);
    }
    if (LJ_LIKELY(GG->sj_slab_res_free != NULL)) {
      chunk = (SJSlabChunk *)GG->sj_slab_res_free;
      GG->sj_slab_res_free = *(void **)chunk;
      GG->sj_slab_res_avail--;
      chunk_flags = SJ_SLAB_CHUNK_RESERVE;
    }
  }
#endif
  if (chunk == NULL) {
    chunk = (SJSlabChunk *)g->allocf(g->allocd, NULL, 0, csz);
    if (LJ_UNLIKELY(chunk == NULL)) {
      /* OOM fallback: try minimal 1-slot chunk. */
      nslots = 1u;
      csz = (uint32_t)sizeof(SJSlabChunk) + slot_sz;
      chunk = (SJSlabChunk *)g->allocf(g->allocd, NULL, 0, csz);
      if (chunk == NULL)
        return NULL;
    }
    if (LJ_UNLIKELY(!checkptrGC(chunk) || !checkptrGC((char *)chunk + csz - 1))) {
      g->allocf(g->allocd, chunk, csz, 0);
      return NULL;
    }
  }
  chunk->next = G2GG(g)->sj_slab_chunks[cls];
  chunk->chunk_size = csz | chunk_flags;
  chunk->total_slots = nslots;
  G2GG(g)->sj_slab_chunks[cls] = chunk;
  bin->nchunks++;
  slots = (char *)chunk + sizeof(SJSlabChunk);
  bin->bump = slots + slot_sz;
  bin->bump_end = slots + (size_t)nslots * slot_sz;
  return (void *)slots;
}

#if LJ_GC64 && LJ_TARGET_X64 && LJ_HASJIT
void *sj_slab_alloc_nothrow(global_State *g, GCSize sz)
{
  return sj_slab_alloc_fast(g, sz);
}
#endif

#define SJ_SLAB_TRIM_STACK 512u

typedef struct SJSlabTrimEnt {
  uintptr_t lo;
  uintptr_t hi;
  SJSlabChunk *chunk;
  uint32_t free_seen;
  uint8_t is_bump;
  uint8_t empty;
} SJSlabTrimEnt;

static int32_t sj_slab_trim_find(const SJSlabTrimEnt *ents, uint32_t n,
                                 uintptr_t addr)
{
  uint32_t lo = 0, hi = n;
  while (lo < hi) {
    uint32_t mid = lo + ((hi - lo) >> 1);
    if (ents[mid].lo <= addr)
      lo = mid + 1u;
    else
      hi = mid;
  }
  if (lo > 0) {
    uint32_t idx = lo - 1u;
    if (addr < ents[idx].hi)
      return (int32_t)idx;
  }
  return -1;
}

/* In-place bottom-up merge sort of a singly-linked freelist by ascending address.
** O(N log N) worst-case, zero heap allocation; keeps consecutive slab allocations
** streaming linearly forward for hardware prefetchers and dTLB locality. */
static void *sj_slab_sort_list(void *head)
{
  void *bins[32];
  uint32_t maxb = 0, i;
  void *p = head;
  void *slow = head, *fast = head;
  /* A repeated slot in an intrusive list is a cycle. Detect it before
  ** rewriting any links, or two merge runs can share the same nodes. */
  while (fast) {
    void *next = *(void **)fast;
    if (!next) break;
    slow = *(void **)slow;
    fast = *(void **)next;
    if (LJ_UNLIKELY(fast == slow)) {
      fputs("StarveJIT: cyclic slab freelist during trim\n", stderr);
      fflush(stderr);
      abort();
    }
  }
  while (p != NULL) {
    void *next = *(void **)p;
    void *cur = p;
    *(void **)cur = NULL;
    for (i = 0; i < maxb && bins[i] != NULL; i++) {
      void *a = bins[i], *b = cur;
      void *mhead = NULL, **tail = &mhead;
      bins[i] = NULL;
      while (a && b) {
        if ((uintptr_t)a < (uintptr_t)b) {
          *tail = a; tail = (void **)a; a = *(void **)a;
        } else {
          *tail = b; tail = (void **)b; b = *(void **)b;
        }
      }
      *tail = a ? a : b;
      cur = mhead;
    }
    if (i < 32u) {
      bins[i] = cur;
      if (i == maxb) maxb++;
    } else {
      void *a = bins[31], *b = cur;
      void *mhead = NULL, **tail = &mhead;
      while (a && b) {
        if ((uintptr_t)a < (uintptr_t)b) {
          *tail = a; tail = (void **)a; a = *(void **)a;
        } else {
          *tail = b; tail = (void **)b; b = *(void **)b;
        }
      }
      *tail = a ? a : b;
      bins[31] = mhead;
    }
    p = next;
  }
  {
    void *res = NULL;
    for (i = 0; i < maxb; i++) {
      void *a = bins[i], *b = res;
      void *mhead = NULL, **tail = &mhead;
      if (!a) continue;
      while (a && b) {
        if ((uintptr_t)a < (uintptr_t)b) {
          *tail = a; tail = (void **)a; a = *(void **)a;
        } else {
          *tail = b; tail = (void **)b; b = *(void **)b;
        }
      }
      *tail = a ? a : b;
      res = mhead;
    }
    return res;
  }
}

#ifdef SJ_VERIFIER
#define SJ_SLAB_FREE_CANARY_MAGIC U64x(534a534c, 41424652)
LJ_STATIC_ASSERT(SJ_SLAB_SZ_CLS0 >= 2u * sizeof(uint64_t));

static void sj_slab_verify_abort(const char *kind, const void *p,
                                 uint32_t cls, uint32_t other_cls,
                                 size_t osize)
{
  g_sj_gcv_stats.failures++;
  fprintf(stderr,
          "[SJ-SLAB-VERIFY FAIL] kind=%s ptr=%p cls=%u other_cls=%u osize=%llu\n",
          kind, p, (unsigned)cls, (unsigned)other_cls,
          (unsigned long long)osize);
  fflush(stderr);
  abort();
}

void sj_slab_verify_free_ptr(global_State *g, void *p, uint32_t cls)
{
  GG_State *GG;
  SJSlabBin *bin;
  uint32_t slot_sz;
  uintptr_t addr = (uintptr_t)p;
  SJSlabChunk *ch;
  uint64_t max_slots = 0;
  int found = 0;
  uint64_t canary;

  sj_gcv_init_once();
  if (!g_sj_gcv_enabled)
    return;
  if (LJ_UNLIKELY(p == NULL || cls >= SJ_SLAB_NCLASSES || !checkptrGC(p))) {
    sj_slab_verify_abort("SLAB_FREE_BAD_ARG", p, cls, 0xffu, 0);
    return;
  }
  GG = G2GG(g);
  bin = &g->sj_slab.bins[cls];
  slot_sz = sj_slab_cls2sz[cls];
  /* Word zero belongs to the intrusive list, word one to the canary.
  ** Even requests of 1..8 bytes must use a full two-word slot. */
  if (LJ_UNLIKELY(slot_sz < 2u * sizeof(uint64_t)))
    sj_slab_verify_abort("SLAB_SLOT_TOO_SMALL", p, cls, cls, slot_sz);
  for (ch = GG->sj_slab_chunks[cls]; ch != NULL; ch = ch->next) {
    uintptr_t lo = (uintptr_t)((char *)ch + sizeof(SJSlabChunk));
    uintptr_t hi = lo + (uintptr_t)ch->total_slots * slot_sz;
    max_slots += ch->total_slots;
    if (addr >= lo && addr < hi) {
      if (LJ_UNLIKELY(((addr - lo) % slot_sz) != 0)) {
        sj_slab_verify_abort("SLAB_FREE_MISALIGNED_PTR", p, cls, cls, slot_sz);
        return;
      }
      if (bin->bump != bin->bump_end) {
        uintptr_t ba = (uintptr_t)bin->bump;
        if (ba >= lo && ba < hi && LJ_UNLIKELY(addr >= ba)) {
          sj_slab_verify_abort("SLAB_FREE_UNBUMPED_SLOT", p, cls, cls, slot_sz);
          return;
        }
      }
      found = 1;
    }
  }
  if (LJ_UNLIKELY(!found)) {
    uint32_t ocls;
    for (ocls = 0; ocls < SJ_SLAB_NCLASSES; ocls++) {
      uint32_t osz;
      if (ocls == cls) continue;
      osz = sj_slab_cls2sz[ocls];
      for (ch = GG->sj_slab_chunks[ocls]; ch != NULL; ch = ch->next) {
        uintptr_t lo = (uintptr_t)((char *)ch + sizeof(SJSlabChunk));
        uintptr_t hi = lo + (uintptr_t)ch->total_slots * osz;
        if (addr >= (uintptr_t)ch && addr < hi) {
          sj_slab_verify_abort("SLAB_FREE_WRONG_CLASS", p, cls, ocls, slot_sz);
          return;
        }
      }
    }
    sj_slab_verify_abort("SLAB_FREE_FOREIGN_NON_SLAB_PTR", p, cls, 0xffu, slot_sz);
    return;
  }
  canary = ((uint64_t)addr ^ SJ_SLAB_FREE_CANARY_MAGIC ^ ((uint64_t)cls << 56));
  if (((uint64_t *)p)[1] == canary) {
    void *q;
    uint64_t seen = 0;
    for (q = bin->freelist; q != NULL; q = *(void **)q) {
      if (LJ_UNLIKELY(q == p)) {
        sj_slab_verify_abort("SLAB_DOUBLE_FREE", p, cls, cls, slot_sz);
        return;
      }
      if (LJ_UNLIKELY(++seen > max_slots + 1u)) {
        sj_slab_verify_abort("SLAB_FREELIST_CYCLE", q, cls, cls, slot_sz);
        return;
      }
    }
  }
  ((uint64_t *)p)[1] = canary;
  if (slot_sz > 16u)
    memset((char *)p + 16, 0xdd, slot_sz - 16u);
}

void sj_slab_verify_non_slab_ptr(global_State *g, void *p, size_t osize)
{
  GG_State *GG;
  uintptr_t addr;
  uint32_t cls;

  if (p == NULL)
    return;
  sj_gcv_init_once();
  if (!g_sj_gcv_enabled)
    return;
  if (LJ_UNLIKELY(osize <= SJ_SLAB_MAX_SIZE)) {
    sj_slab_verify_abort("NON_SLAB_FREE_SMALL_OSIZE", p, 0xffu, 0xffu, osize);
    return;
  }
  GG = G2GG(g);
  addr = (uintptr_t)p;
  for (cls = 0; cls < SJ_SLAB_NCLASSES; cls++) {
    SJSlabChunk *ch;
    for (ch = GG->sj_slab_chunks[cls]; ch != NULL; ch = ch->next) {
      uintptr_t lo = (uintptr_t)ch;
      uintptr_t hi = lo + (uintptr_t)(ch->chunk_size & ~SJ_SLAB_CHUNK_RESERVE);
      if (LJ_UNLIKELY(addr >= lo && addr < hi)) {
        sj_slab_verify_abort("DLMALLOC_FREE_OF_SLAB_PTR", p, 0xffu, cls, osize);
        return;
      }
    }
  }
#if LJ_TARGET_LINUX || LJ_TARGET_WINDOWS
  {
    SJSlabSuper *sb;
    for (sb = GG->sj_slab_res_supers; sb != NULL; sb = sb->next) {
      uintptr_t lo = (uintptr_t)sb->base;
      uintptr_t hi = lo + sb->size;
      if (LJ_UNLIKELY(addr >= lo && addr < hi)) {
        sj_slab_verify_abort("DLMALLOC_FREE_OF_SLAB_RESERVE_PTR",
                             p, 0xffu, 0xffu, osize);
        return;
      }
    }
  }
#endif
}
#endif

/* Cold slab trim: return 100%-empty chunks back to g->allocf, keeping >= 1 warm chunk,
** and sort surviving freelists in ascending address order. */
void sj_slab_trim(global_State *g)
{
  SJSlabTrimEnt stack_ents[SJ_SLAB_TRIM_STACK];
  SJSlabTrimEnt *heap_ents = NULL;
  uint32_t heap_cap = 0;
  uint32_t cls;
  for (cls = 0; cls < SJ_SLAB_NCLASSES; cls++) {
    SJSlabBin *bin = &g->sj_slab.bins[cls];
    uint32_t slot_sz = sj_slab_cls2sz[cls];
    uint32_t trig = (65504u / slot_sz) * 2u;
    SJSlabTrimEnt *ents;
    uint32_t cap;
    SJSlabChunk *ch;
    uint32_t n = 0, i, j, gap, n_empty = 0;
    uintptr_t bump_addr;
    void *p, *new_head = NULL, **new_tail = &new_head;
    uint32_t new_free = 0;
    SJSlabChunk **pp;
#ifdef LUA_USE_ASSERT
    uint32_t expected_dropped = 0;
#endif
    /* Clear exhausted bump cursors so they never dangle into trimmed chunks. */
    if (bin->bump == bin->bump_end) {
      bin->bump = NULL;
      bin->bump_end = NULL;
    }
    bump_addr = (uintptr_t)bin->bump;
    if (bin->nchunks <= 1u || bin->free_cnt < trig) {
      if (bin->free_cnt >= 32u)
        bin->freelist = sj_slab_sort_list(bin->freelist);
      continue;
    }
    /* Sort once and preserve address order when unlinking empty chunks. */
    bin->freelist = sj_slab_sort_list(bin->freelist);
    if (bin->nchunks <= SJ_SLAB_TRIM_STACK) {
      ents = stack_ents;
      cap = SJ_SLAB_TRIM_STACK;
    } else {
      if (bin->nchunks > heap_cap) {
        size_t old_bytes = (size_t)heap_cap * sizeof(SJSlabTrimEnt);
        size_t new_bytes = (size_t)bin->nchunks * sizeof(SJSlabTrimEnt);
        SJSlabTrimEnt *nb = (SJSlabTrimEnt *)g->allocf(g->allocd, heap_ents,
                                                       old_bytes, new_bytes);
        if (nb) {
          heap_ents = nb;
          heap_cap = bin->nchunks;
        }
      }
      if (heap_ents && heap_cap >= bin->nchunks) {
        ents = heap_ents;
        cap = heap_cap;
      } else {
        ents = stack_ents;
        cap = SJ_SLAB_TRIM_STACK;
      }
    }
    for (ch = G2GG(g)->sj_slab_chunks[cls]; ch != NULL && n < cap; ch = ch->next) {
      uintptr_t lo = (uintptr_t)((char *)ch + sizeof(SJSlabChunk));
      uintptr_t hi = lo + (uintptr_t)ch->total_slots * slot_sz;
      ents[n].lo = lo;
      ents[n].hi = hi;
      ents[n].chunk = ch;
      ents[n].free_seen = 0;
      ents[n].is_bump = (bump_addr >= lo && bump_addr < hi) ? 1u : 0u;
      ents[n].empty = 0;
      n++;
    }
    if (n <= 1u)
      continue;
    /* Shell sort (Knuth 3h+1 gaps) by lo address ascending. */
    gap = 1u;
    while (gap < n / 3u)
      gap = gap * 3u + 1u;
    for (; gap > 0; gap /= 3u) {
      for (i = gap; i < n; i++) {
        SJSlabTrimEnt tmp = ents[i];
        for (j = i; j >= gap && ents[j - gap].lo > tmp.lo; j -= gap)
          ents[j] = ents[j - gap];
        ents[j] = tmp;
      }
    }
    /* Pass 1: count distinct aligned free slots per chunk. */
    for (p = bin->freelist; p != NULL; p = *(void **)p) {
      uintptr_t addr = (uintptr_t)p;
      int32_t idx = sj_slab_trim_find(ents, n, addr);
      if (LJ_LIKELY(idx >= 0 && ((addr - ents[idx].lo) % slot_sz) == 0 &&
                    (!ents[idx].is_bump || addr < bump_addr))) {
        ents[idx].free_seen++;
        lj_assertG(ents[idx].free_seen <= ents[idx].chunk->total_slots,
                   "slab class %u chunk free_seen overflow", cls);
      }
    }
    for (i = 0; i < n; i++) {
      if (!ents[i].is_bump && ents[i].free_seen == ents[i].chunk->total_slots) {
        ents[i].empty = 1;
        n_empty++;
      }
    }
    if (n_empty == 0)
      continue;
    /* Always keep at least 1 warm chunk in this size class. */
    if (n_empty >= bin->nchunks) {
      uint32_t keep = 0;
      uint32_t best_sz = 0;
      for (i = 0; i < n; i++) {
        uint32_t rsz = ents[i].chunk->chunk_size & ~SJ_SLAB_CHUNK_RESERVE;
        if (ents[i].empty && rsz >= best_sz) {
          best_sz = rsz;
          keep = i;
        }
      }
      ents[keep].empty = 0;
      n_empty--;
      if (n_empty == 0)
        continue;
    }
#ifdef LUA_USE_ASSERT
    for (i = 0; i < n; i++) {
      if (ents[i].empty)
        expected_dropped += ents[i].chunk->total_slots;
    }
#endif
    /* Pass 2: rebuild sorted freelist in-order, dropping slots in empty chunks. */
    p = bin->freelist;
    while (p != NULL) {
      void *next = *(void **)p;
      int32_t idx = sj_slab_trim_find(ents, n, (uintptr_t)p);
      if (idx < 0 || !ents[idx].empty) {
        *new_tail = p;
        new_tail = (void **)p;
        new_free++;
      }
      p = next;
    }
    *new_tail = NULL;
    lj_assertG(bin->free_cnt - new_free == expected_dropped,
               "slab trim slot count mismatch");
    bin->freelist = new_head;
    bin->free_cnt = new_free;
    /* Mark empty chunks with total_slots = 0 for O(N) unlink & free. */
    for (i = 0; i < n; i++) {
      if (ents[i].empty)
        ents[i].chunk->total_slots = 0;
    }
    pp = &G2GG(g)->sj_slab_chunks[cls];
    while ((ch = *pp) != NULL) {
      if (ch->total_slots == 0) {
        *pp = ch->next;
        bin->nchunks--;
#if LJ_TARGET_LINUX || LJ_TARGET_WINDOWS
        if (ch->chunk_size & SJ_SLAB_CHUNK_RESERVE) {
          GG_State *GG = G2GG(g);
          *(void **)ch = GG->sj_slab_res_free;
          GG->sj_slab_res_free = (void *)ch;
          GG->sj_slab_res_avail++;
        } else
#endif
        {
          g->allocf(g->allocd, ch, ch->chunk_size & ~SJ_SLAB_CHUNK_RESERVE, 0);
        }
      } else {
        pp = &ch->next;
      }
    }
  }
#if LJ_TARGET_LINUX || LJ_TARGET_WINDOWS
  {
    GG_State *GG = G2GG(g);
    uint32_t target = GG->sj_slab_res_target_blks ? GG->sj_slab_res_target_blks : 64u;
    if (GG->sj_slab_res_total > 0 && GG->sj_slab_res_avail < target)
      sj_slab_reserve_grow(g, (size_t)(target - GG->sj_slab_res_avail) * SJ_SLAB_RESERVE_BLK, 0);
    if (GG->sj_slab_res_avail >= 4u)
      GG->sj_slab_res_free = sj_slab_sort_list(GG->sj_slab_res_free);
  }
#endif
  if (heap_ents)
    g->allocf(g->allocd, heap_ents, (size_t)heap_cap * sizeof(SJSlabTrimEnt), 0);
}

/* Free all slab chunks on state close; verify exact slot accounting under assert. */
void sj_slab_destroy(global_State *g)
{
  uint32_t cls;
  for (cls = 0; cls < SJ_SLAB_NCLASSES; cls++) {
    SJSlabBin *bin = &g->sj_slab.bins[cls];
    SJSlabChunk *ch = G2GG(g)->sj_slab_chunks[cls];
#ifdef LUA_USE_ASSERT
    {
      uint32_t slot_sz = sj_slab_cls2sz[cls];
      uint64_t total_slots = 0;
      uint64_t unbumped = (bin->bump_end > bin->bump)
                            ? (uint64_t)(bin->bump_end - bin->bump) / slot_sz
                            : 0;
      uint32_t counted_chunks = 0;
      SJSlabChunk *c;
      for (c = ch; c != NULL; c = c->next) {
        total_slots += c->total_slots;
        counted_chunks++;
      }
      lj_assertG(counted_chunks == bin->nchunks,
                 "slab class %u chunk count mismatch: %u vs %u",
                 cls, counted_chunks, bin->nchunks);
      lj_assertG((uint64_t)bin->free_cnt + unbumped == total_slots,
                 "slab class %u slot leak: free=%u unbumped=%llu total=%llu",
                 cls, bin->free_cnt, (unsigned long long)unbumped,
                 (unsigned long long)total_slots);
    }
#endif
    while (ch != NULL) {
      SJSlabChunk *next = ch->next;
      if (!(ch->chunk_size & SJ_SLAB_CHUNK_RESERVE))
        g->allocf(g->allocd, ch, ch->chunk_size & ~SJ_SLAB_CHUNK_RESERVE, 0);
      ch = next;
    }
    G2GG(g)->sj_slab_chunks[cls] = NULL;
    bin->freelist = NULL;
    bin->bump = NULL;
    bin->bump_end = NULL;
    bin->free_cnt = 0;
    bin->nchunks = 0;
  }
#if LJ_TARGET_LINUX || LJ_TARGET_WINDOWS
  {
    GG_State *GG = G2GG(g);
    SJSlabSuper *sb = GG->sj_slab_res_supers;
#if LJ_TARGET_WINDOWS
    DWORD olderr = GetLastError();
#endif
    GG->sj_slab_res_supers = NULL;
    GG->sj_slab_res_free = NULL;
    GG->sj_slab_res_avail = 0;
    GG->sj_slab_res_total = 0;
    GG->sj_slab_res_enabled = 0;
    while (sb != NULL) {
      SJSlabSuper *next = sb->next;
#if LJ_TARGET_LINUX
      munmap(sb->base, sb->size);
#else
      VirtualFree(sb->base, 0, MEM_RELEASE);
#endif
      g->allocf(g->allocd, sb, sizeof(SJSlabSuper), 0);
      sb = next;
    }
#if LJ_TARGET_WINDOWS
    SetLastError(olderr);
#endif
  }
#endif
}
#endif

#ifdef STARVEJIT
LUA_API size_t starvejit_prefault_reserve(lua_State *L, size_t target_bytes)
{
#if defined(SJ_USE_SLAB) && (LJ_TARGET_LINUX || LJ_TARGET_WINDOWS)
  global_State *g;
  GG_State *GG;
  size_t avail_bytes;
  if (LJ_UNLIKELY(!L))
    return 0;
  g = G(L);
  GG = G2GG(g);
  GG->sj_slab_res_enabled = 1u;
  if (target_bytes > 0) {
    size_t capped = (target_bytes > SJ_SLAB_RESERVE_MAXREQ)
                      ? SJ_SLAB_RESERVE_MAXREQ : target_bytes;
    uint32_t want_blks = (uint32_t)((capped + SJ_SLAB_RESERVE_BLK - 1u) /
                                    SJ_SLAB_RESERVE_BLK);
    if (want_blks > GG->sj_slab_res_target_blks)
      GG->sj_slab_res_target_blks = want_blks;
  }
  avail_bytes = (size_t)GG->sj_slab_res_avail * SJ_SLAB_RESERVE_BLK;
  if (target_bytes > avail_bytes) {
    size_t need = target_bytes - avail_bytes;
    while (need > 0) {
      size_t step = (need > SJ_SLAB_RESERVE_MAXREQ) ? SJ_SLAB_RESERVE_MAXREQ : need;
      uint32_t added = sj_slab_reserve_grow(g, step, (GG->sj_slab_res_total == 0));
      if (added == 0)
        break;
      {
        size_t got = (size_t)added * SJ_SLAB_RESERVE_BLK;
        need = (got >= need) ? 0 : (need - got);
      }
    }
  }
  return (size_t)GG->sj_slab_res_avail * SJ_SLAB_RESERVE_BLK;
#else
  UNUSED(L); UNUSED(target_bytes);
  return 0;
#endif
}
#endif
