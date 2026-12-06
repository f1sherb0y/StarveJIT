/*
** StarveJIT Win64 DST Client C++ Engine Optimizations (build 765779)
**
** Verified against dontstarve_steam_x64.exe (PE TimeDateStamp 0x6b0f537a,
** SizeOfImage 0x00773000, EntryPoint 0x004acb7c, ImageBase 0x140000000).
**
** Every target prologue, vtable slot, helper entrypoint, and byte-patch site
** is verified byte-for-byte before modifying a single byte. Any mismatch
** logs a warning and cleanly skips that optimization without crashing.
*/

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* =========================================================================
** Pure-C Bullet Per-Proxy O(degree) Adjacency Index (unit-testable on host)
** ========================================================================= */

typedef struct SjAdjLink {
  int32_t prev;
  int32_t next;
} SjAdjLink;

typedef struct SjUidSlot {
  int32_t uid;
  int32_t head;
  uint8_t used;
} SjUidSlot;

typedef struct SjBulletAdj {
  SjAdjLink *links;       /* length = 2 * links_cap; node = (pairIdx << 1) | endBit */
  int32_t    links_cap;   /* pair capacity */
  SjUidSlot *map;         /* power-of-2 open-addressing hash map: uid -> head node */
  uint32_t   map_cap;
  uint32_t   map_mask;
  uint32_t   map_count;
  int32_t    tracked_size;
  int        valid;
} SjBulletAdj;

static inline uint32_t sj_uid_hash(int32_t uid)
{
  uint32_t x = (uint32_t)uid;
  x ^= x >> 16;
  x *= 0x7feb352dU;
  x ^= x >> 15;
  x *= 0x846ca68bU;
  x ^= x >> 16;
  return x;
}

static void sj_adj_init(SjBulletAdj *adj)
{
  memset(adj, 0, sizeof(*adj));
  adj->valid = 1;
}

static void sj_adj_free(SjBulletAdj *adj)
{
  free(adj->links);
  free(adj->map);
  memset(adj, 0, sizeof(*adj));
}

static void sj_adj_clear(SjBulletAdj *adj)
{
  if (adj->map && adj->map_cap > 0)
    memset(adj->map, 0, (size_t)adj->map_cap * sizeof(SjUidSlot));
  adj->map_count = 0;
  adj->tracked_size = 0;
  adj->valid = 1;
}

static int sj_adj_ensure_links(SjBulletAdj *adj, int32_t min_pair_cap)
{
  int32_t new_cap;
  SjAdjLink *new_links;

  if (min_pair_cap <= adj->links_cap)
    return 1;
  new_cap = adj->links_cap ? adj->links_cap : 256;
  while (new_cap < min_pair_cap) {
    if (new_cap > (INT32_MAX / 4))
      return 0;
    new_cap *= 2;
  }
  new_links = (SjAdjLink *)realloc(adj->links, (size_t)new_cap * 2 * sizeof(SjAdjLink));
  if (!new_links)
    return 0;
  adj->links = new_links;
  adj->links_cap = new_cap;
  return 1;
}

static int sj_adj_grow_map(SjBulletAdj *adj, uint32_t min_cap)
{
  uint32_t new_cap = adj->map_cap ? (adj->map_cap * 2) : 256U;
  uint32_t new_mask;
  SjUidSlot *new_map;
  uint32_t i;

  while (new_cap < min_cap) {
    if (new_cap > 0x40000000U)
      return 0;
    new_cap *= 2;
  }
  new_map = (SjUidSlot *)calloc(new_cap, sizeof(SjUidSlot));
  if (!new_map)
    return 0;
  new_mask = new_cap - 1;
  if (adj->map) {
    for (i = 0; i < adj->map_cap; i++) {
      if (adj->map[i].used) {
        uint32_t pos = sj_uid_hash(adj->map[i].uid) & new_mask;
        while (new_map[pos].used)
          pos = (pos + 1) & new_mask;
        new_map[pos] = adj->map[i];
      }
    }
    free(adj->map);
  }
  adj->map = new_map;
  adj->map_cap = new_cap;
  adj->map_mask = new_mask;
  return 1;
}

static SjUidSlot *sj_adj_map_find(const SjBulletAdj *adj, int32_t uid, uint32_t *out_pos)
{
  uint32_t mask, pos;

  if (!adj->map || adj->map_cap == 0)
    return NULL;
  mask = adj->map_mask;
  pos = sj_uid_hash(uid) & mask;
  while (adj->map[pos].used) {
    if (adj->map[pos].uid == uid) {
      if (out_pos) *out_pos = pos;
      return &adj->map[pos];
    }
    pos = (pos + 1) & mask;
  }
  return NULL;
}

static SjUidSlot *sj_adj_map_get_or_insert(SjBulletAdj *adj, int32_t uid)
{
  uint32_t mask, pos;

  if (!adj->map || (uint64_t)(adj->map_count + 1) * 4ULL >= (uint64_t)adj->map_cap * 3ULL) {
    if (!sj_adj_grow_map(adj, adj->map_cap ? adj->map_cap * 2 : 256U))
      return NULL;
  }
  mask = adj->map_mask;
  pos = sj_uid_hash(uid) & mask;
  while (adj->map[pos].used) {
    if (adj->map[pos].uid == uid)
      return &adj->map[pos];
    pos = (pos + 1) & mask;
  }
  adj->map[pos].uid = uid;
  adj->map[pos].head = -1;
  adj->map[pos].used = 1;
  adj->map_count++;
  return &adj->map[pos];
}

/* Linear-probing backward-shift deletion (Knuth Algorithm R, zero tombstones). */
static void sj_adj_map_erase_pos(SjBulletAdj *adj, uint32_t pos)
{
  uint32_t mask = adj->map_mask;
  uint32_t hole = pos;
  uint32_t cur = (hole + 1) & mask;

  while (adj->map[cur].used) {
    uint32_t home = sj_uid_hash(adj->map[cur].uid) & mask;
    if (((cur - home) & mask) >= ((cur - hole) & mask)) {
      adj->map[hole] = adj->map[cur];
      hole = cur;
    }
    cur = (cur + 1) & mask;
  }
  adj->map[hole].used = 0;
  adj->map[hole].head = -1;
  adj->map_count--;
}

static inline int32_t sj_adj_head(const SjBulletAdj *adj, int32_t uid)
{
  SjUidSlot *slot = sj_adj_map_find(adj, uid, NULL);
  return slot ? slot->head : -1;
}

static int sj_adj_link_insert(SjBulletAdj *adj, int32_t uid, int32_t node)
{
  SjUidSlot *slot = sj_adj_map_get_or_insert(adj, uid);
  int32_t old_head;

  if (!slot)
    return 0;
  old_head = slot->head;
  adj->links[node].prev = -1;
  adj->links[node].next = old_head;
  if (old_head != -1)
    adj->links[old_head].prev = node;
  slot->head = node;
  return 1;
}

static void sj_adj_link_unlink(SjBulletAdj *adj, int32_t uid, int32_t node)
{
  int32_t p = adj->links[node].prev;
  int32_t n = adj->links[node].next;

  if (p != -1) {
    adj->links[p].next = n;
  } else {
    uint32_t pos = 0;
    SjUidSlot *slot = sj_adj_map_find(adj, uid, &pos);
    if (slot) {
      if (n == -1)
        sj_adj_map_erase_pos(adj, pos);
      else
        slot->head = n;
    }
  }
  if (n != -1)
    adj->links[n].prev = p;
  adj->links[node].prev = -1;
  adj->links[node].next = -1;
}

static void sj_adj_link_relocate(SjBulletAdj *adj, int32_t uid,
                                 int32_t old_node, int32_t new_node)
{
  int32_t p = adj->links[old_node].prev;
  int32_t n = adj->links[old_node].next;

  adj->links[new_node].prev = p;
  adj->links[new_node].next = n;
  if (p != -1) {
    adj->links[p].next = new_node;
  } else {
    SjUidSlot *slot = sj_adj_map_find(adj, uid, NULL);
    if (slot)
      slot->head = new_node;
  }
  if (n != -1)
    adj->links[n].prev = new_node;
  adj->links[old_node].prev = -1;
  adj->links[old_node].next = -1;
}

static int sj_adj_insert_pair(SjBulletAdj *adj, int32_t pair_idx,
                              int32_t uid0, int32_t uid1)
{
  int32_t node0 = (pair_idx << 1) | 0;
  int32_t node1 = (pair_idx << 1) | 1;

  if (!sj_adj_ensure_links(adj, pair_idx + 1))
    return 0;
  if (!sj_adj_link_insert(adj, uid0, node0))
    return 0;
  if (!sj_adj_link_insert(adj, uid1, node1)) {
    sj_adj_link_unlink(adj, uid0, node0);
    return 0;
  }
  adj->tracked_size = pair_idx + 1;
  return 1;
}

/* Remove pair at `idx`, swapping `last` into `idx` when `idx != last`.
   Unlinks BOTH endpoints of `idx` first before relocating `last` so shared
   proxies between `idx` and `last` (and even degenerate self-pairs) stay
   100% consistent. */
static void sj_adj_remove_swap(SjBulletAdj *adj, int32_t idx, int32_t last,
                               int32_t rem_u0, int32_t rem_u1,
                               int32_t last_u0, int32_t last_u1)
{
  sj_adj_link_unlink(adj, rem_u0, (idx << 1) | 0);
  sj_adj_link_unlink(adj, rem_u1, (idx << 1) | 1);
  if (idx != last) {
    sj_adj_link_relocate(adj, last_u0, (last << 1) | 0, (idx << 1) | 0);
    sj_adj_link_relocate(adj, last_u1, (last << 1) | 1, (idx << 1) | 1);
  }
  adj->tracked_size = last;
}

#ifndef SJ_BULLET_ADJ_UNIT_TEST

/* =========================================================================
** Win64 DST Client Engine Hooks (dontstarve_steam_x64.exe build 765779)
** ========================================================================= */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <emmintrin.h>
#include <stdio.h>
#include "lua.h"
#include "luajit.h"
#include "sj_dst_opt_win64.h"

/* --- Shared state & env helpers ----------------------------------------- */

static uintptr_t         g_opt_exe_base = 0;
static sj_dst_opt_log_fn g_opt_log = NULL;
static int64_t           g_qpc_freq = 0;

static int sj_opt_env_is_disabled(const char *name)
{
  const char *v = getenv(name);
  return (v && strcmp(v, "0") == 0);
}

static inline int sj_is_pure_client(void)
{
  /* cNetworkManager *g_net_mgr = *(uint8_t**)(exe + 0x5faaf0); isServer = [0x309] */
  uint8_t *net_mgr = *(uint8_t *const *)(g_opt_exe_base + 0x5faaf0UL);
  return (net_mgr != NULL && net_mgr[0x309] == 0);
}

static inline int sj_client_done_loading_map(void)
{
  /* cNetworkManager::m_doneLoadingMap = [0x500] (set by TheNet:DoneLoadingMap
     at 0x1401c8605; cleared on ctor/reset/disconnect at 0x1401c7cc8 & 0x1401c9758). */
  uint8_t *net_mgr = *(uint8_t *const *)(g_opt_exe_base + 0x5faaf0UL);
  return (net_mgr != NULL && net_mgr[0x500] != 0);
}

static inline int64_t sj_qpc_now(void)
{
  LARGE_INTEGER li;
  QueryPerformanceCounter(&li);
  return (int64_t)li.QuadPart;
}

/* --- Near Trampoline Island + Safe Detour / Vtable / Byte Patchers ------ */

#define SJ_OPT_ISLAND_SIZE  65536U
#define SJ_OPT_DETOUR_SLOT  64U

static uint8_t *g_opt_island = NULL;
static size_t   g_opt_island_used = 0;
static size_t   g_opt_island_cap = 0;

static uint8_t *sj_opt_alloc_near_island(uintptr_t near_addr, size_t sz)
{
  SYSTEM_INFO si;
  uintptr_t gran, map_sz, off;
  const uintptr_t max_off = 0x60000000UL; /* +/- 1.5 GB */

  GetSystemInfo(&si);
  gran = (uintptr_t)(si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000U);
  map_sz = (sz + gran - 1) & ~(gran - 1);

  for (off = gran; off <= max_off; off += gran) {
    uintptr_t candidates[2];
    int n = 0, k;
    candidates[n++] = (near_addr + off) & ~(gran - 1);
    if (near_addr > off + 0x100000UL)
      candidates[n++] = (near_addr - off) & ~(gran - 1);

    for (k = 0; k < n; k++) {
      MEMORY_BASIC_INFORMATION mbi;
      uintptr_t cand = candidates[k];
      void *mem;
      intptr_t diff;

      if (VirtualQuery((LPCVOID)cand, &mbi, sizeof(mbi)) == 0)
        continue;
      if (mbi.State != MEM_FREE || mbi.RegionSize < map_sz)
        continue;
      mem = VirtualAlloc((LPVOID)cand, map_sz,
                         MEM_RESERVE | MEM_COMMIT,
                         PAGE_EXECUTE_READWRITE);
      if (!mem)
        continue;
      diff = (intptr_t)((uintptr_t)mem - near_addr);
      if (diff >= -0x70000000LL && diff <= 0x70000000LL) {
        g_opt_island_cap = (size_t)map_sz;
        return (uint8_t *)mem;
      }
      VirtualFree(mem, 0, MEM_RELEASE);
    }
  }
  return NULL;
}

static int sj_opt_verify_bytes(uintptr_t rva, const uint8_t *expected,
                               size_t len, const char *name)
{
  const uint8_t *p = (const uint8_t *)(g_opt_exe_base + rva);
  if (memcmp(p, expected, len) != 0) {
    if (g_opt_log) {
      g_opt_log("EngineOpt skip %s: signature mismatch at rva=0x%llx "
                "(got %02x %02x %02x %02x %02x %02x %02x %02x)",
                name, (unsigned long long)rva,
                p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7]);
    }
    return 0;
  }
  return 1;
}

static int sj_opt_verify_vtable_slot(uintptr_t vtable_rva, size_t slot_idx,
                                     uintptr_t expected_fn_rva, const char *name)
{
  uintptr_t *slot = (uintptr_t *)(g_opt_exe_base + vtable_rva) + slot_idx;
  uintptr_t expected = g_opt_exe_base + expected_fn_rva;
  if (*slot != expected) {
    if (g_opt_log) {
      g_opt_log("EngineOpt skip %s: vtable[0x%llx][%zu] mismatch "
                "(expected 0x%llx got 0x%llx)",
                name, (unsigned long long)vtable_rva, slot_idx,
                (unsigned long long)expected, (unsigned long long)*slot);
    }
    return 0;
  }
  return 1;
}

static int sj_opt_patch_vtable_slot(uintptr_t vtable_rva, size_t slot_idx,
                                    uintptr_t expected_fn_rva, uintptr_t new_fn,
                                    uintptr_t *out_orig, const char *name)
{
  uintptr_t *slot = (uintptr_t *)(g_opt_exe_base + vtable_rva) + slot_idx;
  uintptr_t expected = g_opt_exe_base + expected_fn_rva;
  DWORD old_prot = 0;

  if (!sj_opt_verify_vtable_slot(vtable_rva, slot_idx, expected_fn_rva, name))
    return 0;
  if (!VirtualProtect(slot, sizeof(uintptr_t), PAGE_READWRITE, &old_prot)) {
    if (g_opt_log)
      g_opt_log("EngineOpt skip %s: VirtualProtect vtable failed (err=%lu)",
                name, (unsigned long)GetLastError());
    return 0;
  }
  *slot = new_fn;
  VirtualProtect(slot, sizeof(uintptr_t), old_prot, &old_prot);
  if (out_orig)
    *out_orig = expected;
  return 1;
}

static int sj_opt_patch_bytes(uintptr_t rva, const uint8_t *expected,
                              size_t verify_len, size_t patch_off,
                              const uint8_t *patch_data, size_t patch_len,
                              const char *name)
{
  uint8_t *site = (uint8_t *)(g_opt_exe_base + rva);
  DWORD old_prot = 0;

  if (!sj_opt_verify_bytes(rva, expected, verify_len, name))
    return 0;
  if (!VirtualProtect(site + patch_off, patch_len, PAGE_EXECUTE_READWRITE, &old_prot)) {
    if (g_opt_log)
      g_opt_log("EngineOpt skip %s: VirtualProtect RWX failed (err=%lu)",
                name, (unsigned long)GetLastError());
    return 0;
  }
  memcpy(site + patch_off, patch_data, patch_len);
  FlushInstructionCache(GetCurrentProcess(), site + patch_off, patch_len);
  VirtualProtect(site + patch_off, patch_len, old_prot, &old_prot);
  return 1;
}

/* Install a call-original detour for a Win64 function whose first `stolen_len`
   bytes are complete, RIP-free instructions (5 <= stolen_len <= 16). */
static int sj_opt_install_detour(uintptr_t rva, const uint8_t *expected,
                                 size_t verify_len, size_t stolen_len,
                                 uintptr_t hook_fn, uintptr_t *out_orig,
                                 const char *name)
{
  uint8_t *site = (uint8_t *)(g_opt_exe_base + rva);
  uint8_t *entry_stub;
  uint8_t *orig_stub;
  uintptr_t resume_addr;
  intptr_t rel;
  int32_t rel32;
  DWORD old_prot = 0;

  if (stolen_len < 5 || stolen_len > 16 || verify_len < stolen_len)
    return 0;
  if (!sj_opt_verify_bytes(rva, expected, verify_len, name))
    return 0;

  if (!g_opt_island) {
    g_opt_island = sj_opt_alloc_near_island(g_opt_exe_base + 0x280000UL,
                                            SJ_OPT_ISLAND_SIZE);
    if (!g_opt_island) {
      if (g_opt_log)
        g_opt_log("EngineOpt skip %s: VirtualAlloc near island failed", name);
      return 0;
    }
  }
  if (g_opt_island_used + SJ_OPT_DETOUR_SLOT > g_opt_island_cap) {
    if (g_opt_log)
      g_opt_log("EngineOpt skip %s: trampoline island exhausted", name);
    return 0;
  }

  entry_stub = g_opt_island + g_opt_island_used;
  orig_stub  = entry_stub + 16; /* 16..47: up to 16B stolen + 14B abs jmp */
  rel = (intptr_t)(entry_stub - (site + 5));
  if (rel < INT32_MIN || rel > INT32_MAX) {
    if (g_opt_log)
      g_opt_log("EngineOpt skip %s: rel32 out of range", name);
    return 0;
  }
  rel32 = (int32_t)rel;

  /* Entry redirect stub: jmp qword ptr [rip+0]; <hook_fn> */
  entry_stub[0] = 0xff;
  entry_stub[1] = 0x25;
  entry_stub[2] = 0x00;
  entry_stub[3] = 0x00;
  entry_stub[4] = 0x00;
  entry_stub[5] = 0x00;
  memcpy(entry_stub + 6, &hook_fn, sizeof(hook_fn));
  entry_stub[14] = 0x90;
  entry_stub[15] = 0x90;

  /* Call-original trampoline: <stolen prologue> + jmp qword ptr [rip+0]; <site+stolen_len> */
  memcpy(orig_stub, site, stolen_len);
  orig_stub[stolen_len + 0] = 0xff;
  orig_stub[stolen_len + 1] = 0x25;
  orig_stub[stolen_len + 2] = 0x00;
  orig_stub[stolen_len + 3] = 0x00;
  orig_stub[stolen_len + 4] = 0x00;
  orig_stub[stolen_len + 5] = 0x00;
  resume_addr = (uintptr_t)(site + stolen_len);
  memcpy(orig_stub + stolen_len + 6, &resume_addr, sizeof(resume_addr));

  /* Publish orig trampoline BEFORE patching target entry. */
  FlushInstructionCache(GetCurrentProcess(), entry_stub, SJ_OPT_DETOUR_SLOT);
  *out_orig = (uintptr_t)orig_stub;

  if (!VirtualProtect(site, stolen_len, PAGE_EXECUTE_READWRITE, &old_prot)) {
    if (g_opt_log)
      g_opt_log("EngineOpt skip %s: VirtualProtect RWX failed (err=%lu)",
                name, (unsigned long)GetLastError());
    *out_orig = 0;
    return 0;
  }

  site[0] = 0xe9;
  memcpy(site + 1, &rel32, sizeof(rel32));
  if (stolen_len > 5)
    memset(site + 5, 0x90, stolen_len - 5);

  FlushInstructionCache(GetCurrentProcess(), site, stolen_len);
  VirtualProtect(site, stolen_len, old_prot, &old_prot);
  g_opt_island_used += SJ_OPT_DETOUR_SLOT;
  return 1;
}

static void sj_opt_seal_island(void)
{
  DWORD old_prot = 0;
  if (g_opt_island && g_opt_island_used > 0) {
    VirtualProtect(g_opt_island, g_opt_island_cap, PAGE_EXECUTE_READ, &old_prot);
    FlushInstructionCache(GetCurrentProcess(), g_opt_island, g_opt_island_used);
  }
}

/* =========================================================================
** Opt 1: Bullet Physics 3-Layer Fix (450-550ms -> <2ms)
** ========================================================================= */

typedef struct SjBtPair {
  void *p0;
  void *p1;
  void *algorithm;
  void *internal_info1;
} SjBtPair; /* 32 bytes */

typedef struct SjBtHashedCache {
  void     **vtable;      /* +0x00 */
  int32_t    pad08;       /* +0x08 */
  int32_t    m_size;      /* +0x0c */
  int32_t    m_capacity;  /* +0x10 */
  int32_t    pad14;       /* +0x14 */
  SjBtPair  *m_data;      /* +0x18 */
} SjBtHashedCache;

static inline int32_t sj_bt_proxy_uid(const void *proxy)
{
  return *(const int32_t *)((const uint8_t *)proxy + 0x18);
}

typedef void     *(*bt_dtor_fn)(void *self, uint32_t flags);
typedef SjBtPair *(*bt_add_pair_fn)(void *self, void *p0, void *p1);
typedef void     *(*bt_remove_pair_fn)(void *self, void *p0, void *p1, void *disp);
typedef void      (*bt_remove_containing_fn)(void *self, void *proxy, void *disp);
typedef void      (*bt_clean_proxy_fn)(void *self, void *proxy, void *disp);
typedef SjBtPair *(*bt_find_pair_fn)(void *self, void *p0, void *p1);
typedef void      (*bt_clean_pair_fn)(void *self, SjBtPair *pair, void *disp);

static bt_dtor_fn              g_orig_bt_dtor = NULL;
static bt_add_pair_fn          g_orig_bt_add = NULL;
static bt_remove_pair_fn       g_orig_bt_remove = NULL;
static bt_remove_containing_fn g_orig_bt_remove_containing = NULL;
static bt_clean_proxy_fn       g_orig_bt_clean_proxy = NULL;
static bt_find_pair_fn         g_bt_find_pair = NULL;
static bt_clean_pair_fn        g_bt_clean_pair = NULL;
static int32_t                *g_bt_overlapping_pairs = NULL;

#define SJ_BT_MAX_CACHES 16

typedef struct SjBtSidecarSlot {
  void       *cache_ptr;
  SjBulletAdj adj;
} SjBtSidecarSlot;

static SjBtSidecarSlot g_bt_caches[SJ_BT_MAX_CACHES];

static SjBulletAdj *sj_bt_get_sidecar(void *cache_ptr, int create)
{
  int i, free_idx = -1;
  for (i = 0; i < SJ_BT_MAX_CACHES; i++) {
    if (g_bt_caches[i].cache_ptr == cache_ptr)
      return &g_bt_caches[i].adj;
    if (free_idx < 0 && g_bt_caches[i].cache_ptr == NULL)
      free_idx = i;
  }
  if (!create || free_idx < 0)
    return NULL;
  g_bt_caches[free_idx].cache_ptr = cache_ptr;
  sj_adj_init(&g_bt_caches[free_idx].adj);
  return &g_bt_caches[free_idx].adj;
}

static void sj_bt_free_sidecar(void *cache_ptr)
{
  int i;
  for (i = 0; i < SJ_BT_MAX_CACHES; i++) {
    if (g_bt_caches[i].cache_ptr == cache_ptr) {
      sj_adj_free(&g_bt_caches[i].adj);
      g_bt_caches[i].cache_ptr = NULL;
      return;
    }
  }
}

static int sj_bt_rebuild_sidecar(SjBulletAdj *adj, const SjBtHashedCache *cache)
{
  int32_t i;
  sj_adj_clear(adj);
  if (cache->m_capacity > 0 && !sj_adj_ensure_links(adj, cache->m_capacity)) {
    adj->valid = 0;
    return 0;
  }
  for (i = 0; i < cache->m_size; i++) {
    const SjBtPair *p = &cache->m_data[i];
    if (!p->p0 || !p->p1 ||
        !sj_adj_insert_pair(adj, i, sj_bt_proxy_uid(p->p0), sj_bt_proxy_uid(p->p1))) {
      adj->valid = 0;
      return 0;
    }
  }
  adj->tracked_size = cache->m_size;
  adj->valid = 1;
  return 1;
}

static void *sj_bt_dtor_hook(void *self, uint32_t flags)
{
  sj_bt_free_sidecar(self);
  return g_orig_bt_dtor(self, flags);
}

static SjBtPair *sj_bt_add_pair_hook(void *self, void *p0, void *p1)
{
  SjBtHashedCache *cache = (SjBtHashedCache *)self;
  SjBulletAdj *adj = sj_bt_get_sidecar(self, 1);
  int32_t old_size;
  SjBtPair *ret;

  if (adj && (!adj->valid || adj->tracked_size != cache->m_size))
    sj_bt_rebuild_sidecar(adj, cache);

  old_size = cache->m_size;
  ret = g_orig_bt_add(self, p0, p1);

  if (adj && adj->valid) {
    if (ret && cache->m_size == old_size + 1) {
      if ((cache->m_capacity > adj->links_cap && !sj_adj_ensure_links(adj, cache->m_capacity)) ||
          !sj_adj_insert_pair(adj, old_size,
                              sj_bt_proxy_uid(ret->p0), sj_bt_proxy_uid(ret->p1))) {
        adj->valid = 0;
      }
    } else if (cache->m_size != old_size) {
      sj_bt_rebuild_sidecar(adj, cache);
    }
  }
  return ret;
}

static void *sj_bt_remove_pair_hook(void *self, void *p0, void *p1, void *disp)
{
  SjBtHashedCache *cache = (SjBtHashedCache *)self;
  SjBulletAdj *adj = sj_bt_get_sidecar(self, 0);
  SjBtPair *found;
  int32_t size, idx, last;
  int32_t rem_u0, rem_u1, last_u0, last_u1;
  void *ret;

  if (!adj || !adj->valid)
    return g_orig_bt_remove(self, p0, p1, disp);
  if (adj->tracked_size != cache->m_size) {
    if (!sj_bt_rebuild_sidecar(adj, cache))
      return g_orig_bt_remove(self, p0, p1, disp);
  }

  found = g_bt_find_pair(self, p0, p1);
  if (!found)
    return g_orig_bt_remove(self, p0, p1, disp);

  size = cache->m_size;
  idx = (int32_t)(found - cache->m_data);
  last = size - 1;
  if (idx < 0 || idx >= size) {
    adj->valid = 0;
    return g_orig_bt_remove(self, p0, p1, disp);
  }

  rem_u0  = sj_bt_proxy_uid(cache->m_data[idx].p0);
  rem_u1  = sj_bt_proxy_uid(cache->m_data[idx].p1);
  last_u0 = sj_bt_proxy_uid(cache->m_data[last].p0);
  last_u1 = sj_bt_proxy_uid(cache->m_data[last].p1);

  ret = g_orig_bt_remove(self, p0, p1, disp);

  if (cache->m_size == last) {
    sj_adj_remove_swap(adj, idx, last, rem_u0, rem_u1, last_u0, last_u1);
  } else if (cache->m_size != size) {
    sj_bt_rebuild_sidecar(adj, cache);
  }
  return ret;
}

static void sj_bt_clean_proxy_hook(void *self, void *proxy, void *disp)
{
  SjBtHashedCache *cache = (SjBtHashedCache *)self;
  SjBulletAdj *adj;
  int32_t uid, node;

  if (!proxy || cache->m_size <= 0)
    return;
  adj = sj_bt_get_sidecar(self, 0);
  if (!adj || !adj->valid) {
    g_orig_bt_clean_proxy(self, proxy, disp);
    return;
  }
  if (adj->tracked_size != cache->m_size) {
    if (!sj_bt_rebuild_sidecar(adj, cache)) {
      g_orig_bt_clean_proxy(self, proxy, disp);
      return;
    }
  }

  uid = sj_bt_proxy_uid(proxy);
  node = sj_adj_head(adj, uid);
  while (node != -1) {
    int32_t next = adj->links[node].next;
    int32_t idx = node >> 1;
    if (idx < 0 || idx >= cache->m_size) {
      adj->valid = 0;
      g_orig_bt_clean_proxy(self, proxy, disp);
      return;
    }
    SjBtPair *pair = &cache->m_data[idx];
    if (pair->p0 == proxy || pair->p1 == proxy)
      g_bt_clean_pair(self, pair, disp);
    node = next;
  }
}

static void sj_bt_remove_containing_hook(void *self, void *proxy, void *disp)
{
  SjBtHashedCache *cache = (SjBtHashedCache *)self;
  SjBulletAdj *adj;
  int32_t uid;

  if (!proxy || cache->m_size <= 0)
    return;
  adj = sj_bt_get_sidecar(self, 0);
  if (!adj || !adj->valid) {
    g_orig_bt_remove_containing(self, proxy, disp);
    return;
  }
  if (adj->tracked_size != cache->m_size) {
    if (!sj_bt_rebuild_sidecar(adj, cache)) {
      g_orig_bt_remove_containing(self, proxy, disp);
      return;
    }
  }

  uid = sj_bt_proxy_uid(proxy);
  for (;;) {
    int32_t node = sj_adj_head(adj, uid);
    int32_t idx, before;
    SjBtPair *p;

    if (node == -1)
      break;
    idx = node >> 1;
    if (idx < 0 || idx >= cache->m_size) {
      adj->valid = 0;
      g_orig_bt_remove_containing(self, proxy, disp);
      return;
    }
    p = &cache->m_data[idx];
    before = cache->m_size;
    sj_bt_remove_pair_hook(self, p->p0, p->p1, disp);
    if (cache->m_size < before) {
      (*g_bt_overlapping_pairs)--;
    } else {
      /* Guard against infinite loop if removal failed unexpectedly. */
      adj->valid = 0;
      g_orig_bt_remove_containing(self, proxy, disp);
      return;
    }
  }
}

static int sj_install_opt1_bullet(int *out_adj, int *out_defer, int *out_physfix)
{
  static const uint8_t sig_find_pair[8]   = {0x48, 0x89, 0x5c, 0x24, 0x08, 0xff, 0x05, 0x61};
  static const uint8_t sig_clean_pair[8]  = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83};
  static const uint8_t sig_defer[7]       = {0xc6, 0x83, 0x1d, 0x01, 0x00, 0x00, 0x00};
  static const uint8_t sig_phys_deser[16] = {
    0x66, 0x39, 0x83, 0xac, 0x00, 0x00, 0x00, 0x74,
    0x0b, 0x66, 0x89, 0x83, 0xb0, 0x00, 0x00, 0x00
  };
  static const uint8_t byte_01[1] = {0x01};
  static const uint8_t byte_b0[1] = {0xb0};

  const uintptr_t vt_rva = 0x546ac0UL;
  uintptr_t o0 = 0, o1 = 0, o2 = 0, o3 = 0, o9 = 0;
  int adj_ok = 0, defer_ok = 0, phys_ok = 0;

  /* Layer A: verify ALL 5 vtable slots + 2 helpers before patching anything. */
  if (sj_opt_verify_vtable_slot(vt_rva, 0, 0x3fea40UL, "btCache::dtor") &&
      sj_opt_verify_vtable_slot(vt_rva, 1, 0x3fe8c0UL, "btCache::addPair") &&
      sj_opt_verify_vtable_slot(vt_rva, 2, 0x3fdd00UL, "btCache::removePair") &&
      sj_opt_verify_vtable_slot(vt_rva, 3, 0x3fdc00UL, "btCache::removeContaining") &&
      sj_opt_verify_vtable_slot(vt_rva, 9, 0x3fe010UL, "btCache::cleanProxy") &&
      sj_opt_verify_bytes(0x3fdc30UL, sig_find_pair, sizeof(sig_find_pair), "btCache::findPair") &&
      sj_opt_verify_bytes(0x3fdb60UL, sig_clean_pair, sizeof(sig_clean_pair), "btCache::cleanPair")) {
    g_bt_find_pair         = (bt_find_pair_fn)(g_opt_exe_base + 0x3fdc30UL);
    g_bt_clean_pair        = (bt_clean_pair_fn)(g_opt_exe_base + 0x3fdb60UL);
    g_bt_overlapping_pairs = (int32_t *)(g_opt_exe_base + 0x68c990UL);

    g_orig_bt_dtor              = (bt_dtor_fn)(g_opt_exe_base + 0x3fea40UL);
    g_orig_bt_add               = (bt_add_pair_fn)(g_opt_exe_base + 0x3fe8c0UL);
    g_orig_bt_remove            = (bt_remove_pair_fn)(g_opt_exe_base + 0x3fdd00UL);
    g_orig_bt_remove_containing = (bt_remove_containing_fn)(g_opt_exe_base + 0x3fdc00UL);
    g_orig_bt_clean_proxy       = (bt_clean_proxy_fn)(g_opt_exe_base + 0x3fe010UL);

    if (sj_opt_patch_vtable_slot(vt_rva, 0, 0x3fea40UL, (uintptr_t)sj_bt_dtor_hook, &o0, "btCache[0]") &&
        sj_opt_patch_vtable_slot(vt_rva, 1, 0x3fe8c0UL, (uintptr_t)sj_bt_add_pair_hook, &o1, "btCache[1]") &&
        sj_opt_patch_vtable_slot(vt_rva, 2, 0x3fdd00UL, (uintptr_t)sj_bt_remove_pair_hook, &o2, "btCache[2]") &&
        sj_opt_patch_vtable_slot(vt_rva, 3, 0x3fdc00UL, (uintptr_t)sj_bt_remove_containing_hook, &o3, "btCache[3]") &&
        sj_opt_patch_vtable_slot(vt_rva, 9, 0x3fe010UL, (uintptr_t)sj_bt_clean_proxy_hook, &o9, "btCache[9]")) {
      adj_ok = 1;
    } else {
      /* Roll back any partially patched slots. */
      uintptr_t *vt = (uintptr_t *)(g_opt_exe_base + vt_rva);
      DWORD old_prot = 0;
      if (VirtualProtect(vt, 10 * sizeof(uintptr_t), PAGE_READWRITE, &old_prot)) {
        if (o0) vt[0] = o0;
        if (o1) vt[1] = o1;
        if (o2) vt[2] = o2;
        if (o3) vt[3] = o3;
        if (o9) vt[9] = o9;
        VirtualProtect(vt, 10 * sizeof(uintptr_t), old_prot, &old_prot);
      }
    }
  }

  /* Layer B: Enable btDbvtBroadphase::m_deferedcollide = 1 (ctor + resetPool). */
  if (sj_opt_verify_bytes(0x3f7af4UL, sig_defer, sizeof(sig_defer), "btDbvt::ctor_defer") &&
      sj_opt_verify_bytes(0x3f7a29UL, sig_defer, sizeof(sig_defer), "btDbvt::reset_defer")) {
    int b1 = sj_opt_patch_bytes(0x3f7af4UL, sig_defer, sizeof(sig_defer), 6, byte_01, 1, "btDbvt::ctor_defer");
    int b2 = sj_opt_patch_bytes(0x3f7a29UL, sig_defer, sizeof(sig_defer), 6, byte_01, 1, "btDbvt::reset_defer");
    defer_ok = (b1 && b2);
  }

  /* Layer C: 1-byte fix for Klei's PhysicsComponent::Deserialize 0xac -> 0xb0 typo. */
  phys_ok = sj_opt_patch_bytes(0x0a7e6bUL, sig_phys_deser, sizeof(sig_phys_deser),
                               3, byte_b0, 1, "PhysicsComponent::Deserialize");

  *out_adj = adj_ok;
  *out_defer = defer_ok;
  *out_physfix = phys_ok;
  return (adj_ok || defer_ok || phys_ok);
}

/* =========================================================================
** Opt 2: Client Dead OrderedList::Insert Short-Circuit (~15ms -> 0.00ms)
** ========================================================================= */

typedef void (*rm_update_vis_mask_fn)(void *self, void *replica,
                                      uint64_t new_mask, uint64_t diff_mask);
typedef void (*rm_remove_all_maps_fn)(void *self, void *replica);

static rm_update_vis_mask_fn g_orig_update_vis_mask = NULL;
static rm_remove_all_maps_fn g_orig_remove_all_maps = NULL;

static void sj_update_vis_mask_hook(void *self, void *replica,
                                    uint64_t new_mask, uint64_t diff_mask)
{
  if (sj_is_pure_client()) {
    *(uint64_t *)((uint8_t *)replica + 0x190) = new_mask;
    return;
  }
  g_orig_update_vis_mask(self, replica, new_mask, diff_mask);
}

static void sj_remove_all_maps_hook(void *self, void *replica)
{
  if (sj_is_pure_client())
    return;
  g_orig_remove_all_maps(self, replica);
}

static int sj_install_opt2_client_vis(void)
{
  static const uint8_t sig_vis_mask[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c,
    0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x57
  };
  static const uint8_t sig_rm_maps[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x54,
    0x24, 0x10, 0x57, 0x48, 0x83, 0xec, 0x20, 0x48
  };
  uintptr_t orig1 = 0, orig2 = 0;

  if (!sj_opt_verify_bytes(0x240b70UL, sig_vis_mask, sizeof(sig_vis_mask), "UpdateReplicaVisibilityMask") ||
      !sj_opt_verify_bytes(0x240810UL, sig_rm_maps, sizeof(sig_rm_maps), "RemoveReplicaFromAllMaps")) {
    return 0;
  }

  if (!sj_opt_install_detour(0x240b70UL, sig_vis_mask, sizeof(sig_vis_mask), 10,
                             (uintptr_t)sj_update_vis_mask_hook, &orig1,
                             "UpdateReplicaVisibilityMask")) {
    return 0;
  }
  g_orig_update_vis_mask = (rm_update_vis_mask_fn)orig1;

  if (!sj_opt_install_detour(0x240810UL, sig_rm_maps, sizeof(sig_rm_maps), 10,
                             (uintptr_t)sj_remove_all_maps_hook, &orig2,
                             "RemoveReplicaFromAllMaps")) {
    return 0;
  }
  g_orig_remove_all_maps = (rm_remove_all_maps_fn)orig2;
  return 1;
}

/* =========================================================================
** Opt 3: Client Strictly-FIFO Frame-Budgeted OnFramePacket Pacing
** ========================================================================= */

typedef struct SjRakNetGUID {
  uint64_t g;
  uint16_t system_index;
  uint8_t  pad[6];
} SjRakNetGUID; /* 16 bytes */

typedef struct SjRakBitStream {
  uint32_t number_of_bits_used;      /* +0x00 */
  uint32_t number_of_bits_allocated; /* +0x04 */
  uint32_t read_offset;              /* +0x08 */
  uint32_t pad0c;                    /* +0x0c */
  uint8_t *data;                     /* +0x10 */
  uint8_t  copy_data;                /* +0x18 */
  uint8_t  stack_data[256];          /* +0x19 .. +0x118 */
  uint8_t  pad[7];                   /* total 0x120 bytes */
} SjRakBitStream;

typedef struct SjRM3World {
  void   **conn_items;    /* +0x00 */
  uint32_t conn_size;     /* +0x08 */
  uint32_t conn_cap;      /* +0x0c */
  void   **replica_items; /* +0x10 */
  uint32_t replica_size;  /* +0x18 */
  uint32_t replica_cap;   /* +0x1c */
  uint8_t  world_id;      /* +0x20 */
  uint8_t  pad21[7];      /* +0x21 */
  void    *net_id_mgr;    /* +0x28 */
} SjRM3World;

typedef struct SjPtrList1 {
  void   **items;
  uint32_t size;
  uint32_t cap;
} SjPtrList1;

/* Hooked original function types */
typedef int   (*rm3_on_frame_packet_fn)(void *rm, void *pkt, uint8_t *data,
                                        uint32_t length, const SjRakNetGUID *guid,
                                        uint8_t ignore_bytes, uint8_t world_id,
                                        uint64_t timestamp, uint8_t has_construction);
typedef void *(*rakpeer_receive_fn)(void *peer);
typedef void  (*rm3_on_closed_conn_fn)(void *rm, const void *sys_addr,
                                       const SjRakNetGUID *guid, int reason);
typedef void  (*rm3_dtor_fn)(void *rm);

/* Direct DST binary helper function types (verified RVAs) */
typedef uint8_t (*rm3_check_flow_fn)(void *rm, uint8_t arg1);
typedef void    (*raknet_guid_init_fn)(SjRakNetGUID *out);
typedef void    (*bs_init_default_fn)(SjRakBitStream *bs);
typedef void    (*bs_init_buf_fn)(SjRakBitStream *bs, uint8_t *data,
                                  uint32_t len_bytes, uint8_t copy_data);
typedef void    (*bs_dtor_fn)(SjRakBitStream *bs);
typedef void    (*bs_reset_fn)(SjRakBitStream *bs);
typedef uint8_t (*bs_read_bit_fn)(SjRakBitStream *bs);
typedef uint8_t (*bs_read_bits_fn)(SjRakBitStream *bs, uint8_t *out,
                                   uint32_t num_bits, uint8_t align_right);
typedef void    (*bs_ignore_bits_fn)(SjRakBitStream *bs, uint32_t num_bits);
typedef void    (*bs_ignore_bytes_fn)(SjRakBitStream *bs, uint32_t num_bytes);
typedef uint8_t (*bs_read_bs_fn)(SjRakBitStream *src, SjRakBitStream *dst,
                                 uint32_t num_bits);
typedef uint32_t (*bs_unread_bits_fn)(const SjRakBitStream *bs);
typedef uint8_t (*bs_read_u32_fn)(SjRakBitStream *bs, uint32_t *out);
typedef uint8_t (*bs_read_u64_fn)(SjRakBitStream *bs, uint64_t *out);
typedef void   *(*netid_get_obj_fn)(void *net_id_mgr, uint64_t id);
typedef void    (*conn_set_constr_fn)(void *conn, void *replica, void *rm);
typedef int32_t (*rm3_ref_internal_fn)(void *rm, void *replica, uint8_t world_id);
typedef void    (*conn_add_constr_fn)(void *conn, void *replica, void *rm);
typedef void    (*conn_add_query_fn)(void *conn, void *replica, void *rm);
typedef void    (*rm3_bcast_destr_fn)(void *rm, SjPtrList1 *list,
                                      const SjRakNetGUID *excl_guid, uint8_t world_id);
typedef void    (*rm3_deref_fn)(void *rm, void *replica, uint8_t world_id);
typedef void    (*rm3_on_serialize_fn)(void *rm, SjRakBitStream *bs, void *conn,
                                       SjRM3World *world, uint64_t timestamp);

static rm3_on_frame_packet_fn g_orig_on_frame_packet = NULL;
static rakpeer_receive_fn     g_orig_rakpeer_receive = NULL;
static rm3_on_closed_conn_fn  g_orig_on_closed_conn = NULL;
static rm3_dtor_fn            g_orig_rm3_dtor = NULL;

static rm3_check_flow_fn      g_rm3_check_flow = NULL;
static raknet_guid_init_fn    g_raknet_guid_init = NULL;
static bs_init_default_fn     g_bs_init_default = NULL;
static bs_init_buf_fn         g_bs_init_buf = NULL;
static bs_dtor_fn             g_bs_dtor = NULL;
static bs_reset_fn            g_bs_reset = NULL;
static bs_read_bit_fn         g_bs_read_bit = NULL;
static bs_read_bits_fn        g_bs_read_bits = NULL;
static bs_ignore_bits_fn      g_bs_ignore_bits = NULL;
static bs_ignore_bytes_fn     g_bs_ignore_bytes = NULL;
static bs_read_bs_fn          g_bs_read_bs = NULL;
static bs_unread_bits_fn      g_bs_unread_bits = NULL;
static bs_read_u32_fn         g_bs_read_u32 = NULL;
static bs_read_u64_fn         g_bs_read_u64 = NULL;
static netid_get_obj_fn       g_netid_get_obj = NULL;
static conn_set_constr_fn     g_conn_set_constr = NULL;
static rm3_ref_internal_fn    g_rm3_ref_internal = NULL;
static conn_add_constr_fn     g_conn_add_constr = NULL;
static conn_add_query_fn      g_conn_add_query = NULL;
static rm3_bcast_destr_fn     g_rm3_bcast_destr = NULL;
static rm3_deref_fn           g_rm3_deref = NULL;
static rm3_on_serialize_fn    g_rm3_on_serialize = NULL;
static uint32_t              *g_destruct_min_bits_ptr = NULL;

typedef void (*phys_rigid_body_fn)(void *phys);
typedef void (*phys_dtor_fn)(void *phys);
typedef void (*bt_set_com_xform_fn)(void *body, const float *xform16);

static phys_rigid_body_fn  g_orig_phys_add_body = NULL;
static phys_rigid_body_fn  g_orig_phys_remove_body = NULL;
static phys_dtor_fn        g_orig_phys_dtor = NULL;
static bt_set_com_xform_fn g_bt_set_com_xform = NULL;

static int    g_opt3_ready = 0;
static int    g_opt3_phys_defer = 0;
static int    g_in_paced_construct = 0;
static int    g_in_paced_serialize = 0;
static double g_client_net_budget_ms = 5.0;

enum {
  SJ_PHASE_CONSTRUCT = 0,
  SJ_PHASE_POST_CONSTRUCT = 1,
  SJ_PHASE_DESTRUCT = 2,
  SJ_PHASE_SERIALIZE = 3,
  SJ_PHASE_PHYSICS_WAKE = 4,
  SJ_PHASE_DONE = 5
};

typedef struct SjPhysMapSlot {
  void    *ptr;
  uint32_t idx;
  uint32_t pad;
} SjPhysMapSlot;

typedef struct SjPendingFrame {
  int            active;
  int            phase;
  void          *rm;
  void          *peer;
  void          *pkt;
  SjRM3World    *world;
  void          *conn;
  SjRakNetGUID   conn_guid;
  SjRakNetGUID   creating_guid;
  uint8_t        world_id;
  uint64_t       timestamp;
  SjRakBitStream bs;
  SjRakBitStream temp_bs;
  uint32_t       construct_count;
  uint32_t       destruct_count;
  uint32_t       idx;
  uint64_t       last_net_id;
  void         **replicas;
  uint64_t      *net_ids;
  uint8_t       *is_new;
  void         **deferred_phys;
  uint32_t       deferred_cnt;
  uint32_t       deferred_cap;
  SjPhysMapSlot *deferred_map;
  uint32_t       deferred_map_cap;
  uint32_t       deferred_map_mask;
} SjPendingFrame;

static SjPendingFrame g_pending;

static inline uint32_t sj_ptr_hash(const void *p)
{
  uint64_t x = (uint64_t)(uintptr_t)p;
  x >>= 4;
  x ^= x >> 33;
  x *= 0xff51afd7ed558ccdULL;
  x ^= x >> 33;
  x *= 0xc4ceb9fe1a85ec53ULL;
  x ^= x >> 33;
  return (uint32_t)x;
}

static int sj_deferred_phys_grow_map(uint32_t min_cap)
{
  uint32_t new_cap = g_pending.deferred_map_cap ? (g_pending.deferred_map_cap * 2U) : 256U;
  uint32_t new_mask, i;
  SjPhysMapSlot *new_map;

  while (new_cap < min_cap) {
    if (new_cap > 0x40000000U)
      return 0;
    new_cap *= 2U;
  }
  new_map = (SjPhysMapSlot *)calloc(new_cap, sizeof(SjPhysMapSlot));
  if (!new_map)
    return 0;
  new_mask = new_cap - 1U;
  if (g_pending.deferred_map) {
    for (i = 0; i < g_pending.deferred_map_cap; i++) {
      if (g_pending.deferred_map[i].ptr != NULL) {
        uint32_t pos = sj_ptr_hash(g_pending.deferred_map[i].ptr) & new_mask;
        while (new_map[pos].ptr != NULL)
          pos = (pos + 1U) & new_mask;
        new_map[pos] = g_pending.deferred_map[i];
      }
    }
    free(g_pending.deferred_map);
  }
  g_pending.deferred_map = new_map;
  g_pending.deferred_map_cap = new_cap;
  g_pending.deferred_map_mask = new_mask;
  return 1;
}

static int sj_deferred_phys_contains(const void *phys)
{
  uint32_t mask, pos;

  if (!phys || !g_pending.deferred_map || g_pending.deferred_cnt == 0)
    return 0;
  mask = g_pending.deferred_map_mask;
  pos = sj_ptr_hash(phys) & mask;
  while (g_pending.deferred_map[pos].ptr != NULL) {
    if (g_pending.deferred_map[pos].ptr == phys)
      return 1;
    pos = (pos + 1U) & mask;
  }
  return 0;
}

static int sj_deferred_phys_add(void *phys)
{
  uint32_t mask, pos, idx;

  if (!phys)
    return 0;
  if (g_pending.deferred_map && g_pending.deferred_cnt > 0) {
    mask = g_pending.deferred_map_mask;
    pos = sj_ptr_hash(phys) & mask;
    while (g_pending.deferred_map[pos].ptr != NULL) {
      if (g_pending.deferred_map[pos].ptr == phys)
        return 1; /* already deferred (deduplicated) */
      pos = (pos + 1U) & mask;
    }
  }
  if (g_pending.deferred_cnt >= g_pending.deferred_cap) {
    uint32_t new_cap = g_pending.deferred_cap ? (g_pending.deferred_cap * 2U) : 128U;
    void **new_arr;
    if (new_cap < g_pending.deferred_cap)
      return 0;
    new_arr = (void **)realloc(g_pending.deferred_phys, (size_t)new_cap * sizeof(void *));
    if (!new_arr)
      return 0;
    g_pending.deferred_phys = new_arr;
    g_pending.deferred_cap = new_cap;
  }
  if (!g_pending.deferred_map ||
      (uint64_t)(g_pending.deferred_cnt + 1U) * 4ULL >=
      (uint64_t)g_pending.deferred_map_cap * 3ULL) {
    if (!sj_deferred_phys_grow_map(g_pending.deferred_map_cap
                                   ? (g_pending.deferred_map_cap * 2U) : 256U))
      return 0;
  }
  mask = g_pending.deferred_map_mask;
  pos = sj_ptr_hash(phys) & mask;
  while (g_pending.deferred_map[pos].ptr != NULL)
    pos = (pos + 1U) & mask;
  idx = g_pending.deferred_cnt++;
  g_pending.deferred_phys[idx] = phys;
  g_pending.deferred_map[pos].ptr = phys;
  g_pending.deferred_map[pos].idx = idx;
  return 1;
}

/* Linear-probing backward-shift erase (Knuth Algorithm R, zero tombstones). */
static void sj_deferred_phys_map_erase_pos(uint32_t pos)
{
  uint32_t mask = g_pending.deferred_map_mask;
  uint32_t hole = pos;
  uint32_t cur = (hole + 1U) & mask;

  while (g_pending.deferred_map[cur].ptr != NULL) {
    uint32_t home = sj_ptr_hash(g_pending.deferred_map[cur].ptr) & mask;
    if (((cur - home) & mask) >= ((cur - hole) & mask)) {
      g_pending.deferred_map[hole] = g_pending.deferred_map[cur];
      hole = cur;
    }
    cur = (cur + 1U) & mask;
  }
  g_pending.deferred_map[hole].ptr = NULL;
  g_pending.deferred_map[hole].idx = 0;
}

static int sj_deferred_phys_remove(const void *phys)
{
  uint32_t mask, pos, idx, last_idx;

  if (!phys || !g_pending.deferred_map || g_pending.deferred_cnt == 0)
    return 0;
  mask = g_pending.deferred_map_mask;
  pos = sj_ptr_hash(phys) & mask;
  while (g_pending.deferred_map[pos].ptr != NULL) {
    if (g_pending.deferred_map[pos].ptr == phys) {
      idx = g_pending.deferred_map[pos].idx;
      last_idx = --g_pending.deferred_cnt;
      sj_deferred_phys_map_erase_pos(pos);
      if (idx != last_idx) {
        void *moved = g_pending.deferred_phys[last_idx];
        uint32_t mpos = sj_ptr_hash(moved) & mask;
        g_pending.deferred_phys[idx] = moved;
        while (g_pending.deferred_map[mpos].ptr != NULL) {
          if (g_pending.deferred_map[mpos].ptr == moved) {
            g_pending.deferred_map[mpos].idx = idx;
            break;
          }
          mpos = (mpos + 1U) & mask;
        }
      }
      return 1;
    }
    pos = (pos + 1U) & mask;
  }
  return 0;
}

static void *sj_deferred_phys_pop(void)
{
  void *phys;
  uint32_t mask, pos;

  if (g_pending.deferred_cnt == 0)
    return NULL;
  phys = g_pending.deferred_phys[--g_pending.deferred_cnt];
  if (g_pending.deferred_map) {
    mask = g_pending.deferred_map_mask;
    pos = sj_ptr_hash(phys) & mask;
    while (g_pending.deferred_map[pos].ptr != NULL) {
      if (g_pending.deferred_map[pos].ptr == phys) {
        sj_deferred_phys_map_erase_pos(pos);
        break;
      }
      pos = (pos + 1U) & mask;
    }
  }
  return phys;
}

/* Exact mirror of PhysicsComponent::UpdateWorldMembership (0x1400a5850..0x1400a58a4). */
static int sj_phys_should_be_in_world(const uint8_t *phys)
{
  const uint8_t *body = *(const uint8_t *const *)(phys + 0x78);
  const uint8_t *ent;

  if (!body)
    return 0;
  if (*(void *const *)(body + 0xc8) != NULL)
    return 0; /* already has m_broadphaseHandle */
  if (phys[0xa4] == 0)
    return 0; /* m_active == false */
  ent = *(const uint8_t *const *)(phys + 0x18);
  if (!ent)
    return 0;
  if (*(const uint16_t *)(phys + 0xa6) == 0 &&
      ent[0x1c4] != 0 &&
      phys[0xa5] == 0)
    return 0; /* entity sleeping and not force-active / dontRemoveOnSleep */
  if (*(void *const *)(ent + 0xa0) != NULL)
    return 0; /* entity attached to parent (e.g. inventory/container) */
  return 1;
}

/* Ensure btRigidBody::m_worldTransform matches TransformComponent local pos
   (ITransform::vt[0x30] = trans+0x38) before adding to Bullet. In practice
   TransformComponent::Deserialize already calls PhysicsComponent::Teleport
   (0x1400a61b0), which updates m_motionState + m_worldTransform even when
   m_broadphaseHandle == NULL; this guards any direct Transform::SetPosition. */
static void sj_phys_sync_transform_if_needed(uint8_t *phys, uint8_t *body)
{
  const uint8_t *trans = *(const uint8_t *const *)(phys + 0x28);
  const float *tpos;
  const float *bpos;

  if (!trans || !g_bt_set_com_xform)
    return;
  tpos = (const float *)(trans + 0x38);
  bpos = (const float *)(body + 0x40);
  if (bpos[0] != tpos[0] || bpos[1] != tpos[1] || bpos[2] != tpos[2]) {
    uint8_t *motion = *(uint8_t *const *)(phys + 0x98);
#ifdef _MSC_VER
    __declspec(align(16)) float xform[16];
#else
    __attribute__((aligned(16))) float xform[16];
#endif
    if (motion) {
      float *morg = (float *)(motion + 0x40);
      morg[0] = tpos[0];
      morg[1] = tpos[1];
      morg[2] = tpos[2];
      morg[3] = 0.0f;
    }
    memcpy(xform, body + 0x10, 12 * sizeof(float));
    xform[12] = tpos[0];
    xform[13] = tpos[1];
    xform[14] = tpos[2];
    xform[15] = 0.0f;
    g_bt_set_com_xform(body, xform);
  }
}

static void sj_phys_add_rigid_body_hook(void *phys)
{
  if (g_opt3_phys_defer && g_pending.active && phys != NULL &&
      g_pending.phase != SJ_PHASE_PHYSICS_WAKE) {
    if (g_in_paced_construct) {
      const uint8_t *body = *(const uint8_t *const *)((const uint8_t *)phys + 0x78);
      if (body != NULL && *(void *const *)(body + 0xc8) == NULL) {
        if (sj_deferred_phys_add(phys))
          return;
      }
    } else if (g_in_paced_serialize) {
      /* NetworkComponent::Deserialize (0x1400a9270) runs Transform::Deserialize
         before PhysicsComponent::Deserialize, so entity is already at real (x,y,z). */
      if (g_pending.deferred_cnt > 0)
        sj_deferred_phys_remove(phys);
    } else {
      /* Between paced frames: keep already-deferred unpositioned entities out
         of Bullet until PHASE_SERIALIZE / PHASE_PHYSICS_WAKE, while pre-existing
         live entities add immediately. */
      if (g_pending.deferred_cnt > 0 && sj_deferred_phys_contains(phys))
        return;
    }
  }
  g_orig_phys_add_body(phys);
}

static void sj_phys_remove_rigid_body_hook(void *phys)
{
  if (g_pending.deferred_cnt > 0 && phys != NULL)
    sj_deferred_phys_remove(phys);
  g_orig_phys_remove_body(phys);
}

static void sj_phys_dtor_hook(void *phys)
{
  if (g_pending.deferred_cnt > 0 && phys != NULL)
    sj_deferred_phys_remove(phys);
  g_orig_phys_dtor(phys);
}

static inline uint8_t sj_rakpeer_is_active(void *peer)
{
  uint8_t (**vt)(void *) = *(uint8_t (***)(void *))peer;
  return vt[0x78 / 8](peer);
}

static inline void sj_rakpeer_dealloc_packet(void *peer, void *pkt)
{
  void (**vt)(void *, void *) = *(void (***)(void *, void *))peer;
  vt[0xc0 / 8](peer, pkt);
}

static inline void sj_rakpeer_push_back_packet(void *peer, void *pkt, uint8_t push_at_head)
{
  void (**vt)(void *, void *, uint8_t) = *(void (***)(void *, void *, uint8_t))peer;
  vt[0x240 / 8](peer, pkt, push_at_head);
}

static void sj_rakpeer_run_plugin_updates(void *peer)
{
  uint8_t *p = (uint8_t *)peer;
  uint32_t i;

  for (i = 0; i < *(uint32_t *)(p + 0x350); i++) {
    void **list = *(void ***)(p + 0x348);
    void *plug = list[i];
    if (plug) {
      void (**vt)(void *) = *(void (***)(void *))plug;
      vt[0x18 / 8](plug);
    }
  }
  for (i = 0; i < *(uint32_t *)(p + 0x360); i++) {
    void **list = *(void ***)(p + 0x358);
    void *plug = list[i];
    if (plug) {
      void (**vt)(void *) = *(void (***)(void *))plug;
      vt[0x18 / 8](plug);
    }
  }
}

static void *sj_world_find_conn_by_guid(const SjRM3World *world, uint64_t guid_g)
{
  uint32_t i;
  if (!world)
    return NULL;
  for (i = 0; i < world->conn_size; i++) {
    void *c = world->conn_items[i];
    if (c && *(const uint64_t *)((const uint8_t *)c + 0x20) == guid_g)
      return c;
  }
  return NULL;
}

static int sj_world_has_conn(const SjRM3World *world, const void *conn)
{
  uint32_t i;
  if (!world || !conn)
    return 0;
  for (i = 0; i < world->conn_size; i++) {
    if (world->conn_items[i] == conn)
      return 1;
  }
  return 0;
}

static void *sj_resolve_replica_by_netid(void *net_id_mgr, uint64_t nid)
{
  void *obj = g_netid_get_obj(net_id_mgr, nid);
  if (obj) {
    void *(**vt)(void *) = *(void *(***)(void *))obj;
    void *parent = vt[0x30 / 8](obj);
    if (parent)
      obj = parent;
  }
  return obj;
}

/* Exact mirror of OnConstruction's 1-bit + (32-bit BE OR 10-bit LE) reader
   at 0x140392bcc..0x140392c8e and 0x140392f61..0x14039304b (x86-64 LE). */
static int sj_bs_read_range_u32(SjRakBitStream *bs, uint32_t *out)
{
  if (g_bs_unread_bits(bs) == 0)
    return 0;
  if (g_bs_read_bit(bs)) {
    return g_bs_read_u32(bs, out) != 0;
  } else {
    uint32_t tmp = 0;
    if (!g_bs_read_bits(bs, (uint8_t *)&tmp, 10, 1))
      return 0;
    *out = tmp;
    return 1;
  }
}

static void sj_pending_release(int dealloc_pkt)
{
  if (!g_pending.active)
    return;
  g_pending.active = 0;
  g_in_paced_construct = 0;
  g_in_paced_serialize = 0;
  g_bs_dtor(&g_pending.temp_bs);
  g_bs_dtor(&g_pending.bs);
  free(g_pending.replicas);
  free(g_pending.net_ids);
  free(g_pending.is_new);
  free(g_pending.deferred_phys);
  free(g_pending.deferred_map);
  g_pending.replicas          = NULL;
  g_pending.net_ids           = NULL;
  g_pending.is_new            = NULL;
  g_pending.deferred_phys     = NULL;
  g_pending.deferred_cnt      = 0;
  g_pending.deferred_cap      = 0;
  g_pending.deferred_map      = NULL;
  g_pending.deferred_map_cap  = 0;
  g_pending.deferred_map_mask = 0;
  if (dealloc_pkt && g_pending.peer && g_pending.pkt)
    sj_rakpeer_dealloc_packet(g_pending.peer, g_pending.pkt);
  g_pending.peer = NULL;
  g_pending.pkt  = NULL;
  g_pending.rm   = NULL;
  g_pending.world = NULL;
  g_pending.conn = NULL;
}

/* Drain one QPC-budgeted slice across all 5 phases.
   Guarantees >= 1 record of forward progress per call.
   Returns 1 when all phases are complete, 0 when paused mid-packet. */
static int sj_pending_drain(void)
{
  int64_t start_ticks = sj_qpc_now();
  int64_t budget_ticks = (int64_t)(g_client_net_budget_ms * (double)g_qpc_freq / 1000.0);
  uint32_t work_done = 0;
  SjRM3World *world = g_pending.world;
  void *rm   = g_pending.rm;
  void *conn = g_pending.conn;

  if (budget_ticks < 1)
    budget_ticks = 1;

  while (g_pending.phase != SJ_PHASE_DONE) {
    if (work_done > 0 && (sj_qpc_now() - start_ticks) >= budget_ticks)
      return 0;

    if (g_pending.phase == SJ_PHASE_CONSTRUCT) {
      if (g_pending.idx >= g_pending.construct_count) {
        g_pending.phase = SJ_PHASE_POST_CONSTRUCT;
        g_pending.idx = 0;
        continue;
      }

      uint32_t i = g_pending.idx;
      uint64_t nid = 0;
      void *existing;
      uint8_t is_new;
      uint32_t payload_bits = 0;

      if (!g_bs_read_bits(&g_pending.bs, (uint8_t *)&nid, 24, 1)) {
        /* Truncated construction record: drop remainder of frame cleanly. */
        uint32_t rem = g_bs_unread_bits(&g_pending.bs);
        g_pending.construct_count = i;
        g_pending.destruct_count = 0;
        if (rem > 0)
          g_bs_ignore_bits(&g_pending.bs, rem);
        g_pending.phase = SJ_PHASE_POST_CONSTRUCT;
        g_pending.idx = 0;
        continue;
      }

      g_pending.last_net_id = nid;
      existing = sj_resolve_replica_by_netid(world->net_id_mgr, nid);
      is_new = g_bs_read_bit(&g_pending.bs);
      g_pending.is_new[i] = is_new;

      if (!sj_bs_read_range_u32(&g_pending.bs, &payload_bits) ||
          payload_bits > g_bs_unread_bits(&g_pending.bs)) {
        uint32_t rem = g_bs_unread_bits(&g_pending.bs);
        g_pending.construct_count = i;
        g_pending.destruct_count = 0;
        if (rem > 0)
          g_bs_ignore_bits(&g_pending.bs, rem);
        g_pending.phase = SJ_PHASE_POST_CONSTRUCT;
        g_pending.idx = 0;
        continue;
      }

      if (is_new) {
        if (existing) {
          *(void **)((uint8_t *)existing + 0x48) = rm;
          g_conn_set_constr(conn, existing, rm);
          g_bs_ignore_bits(&g_pending.bs, payload_bits);
          g_pending.replicas[i] = NULL;
          g_pending.net_ids[i] = 0;
        } else {
          void *(*alloc_rep)(void *, SjRakBitStream *, void *);
          void *rep;

          g_bs_read_bs(&g_pending.bs, &g_pending.temp_bs, payload_bits);
          g_bs_read_u64(&g_pending.temp_bs, &g_pending.creating_guid.g);

          alloc_rep = ((void *(**)(void *, SjRakBitStream *, void *))(*(void ***)conn))[0x08 / 8];
          g_in_paced_construct = 1;
          rep = alloc_rep(conn, &g_pending.temp_bs, rm);
          if (!rep) {
            g_in_paced_construct = 0;
            g_bs_reset(&g_pending.temp_bs);
            g_pending.replicas[i] = NULL;
            g_pending.net_ids[i] = 0;
          } else {
            void **rvt = *(void ***)rep;
            uint8_t ok_q, ok_d;

            ((void (*)(void *, void *))rvt[0x08 / 8])(rep, world->net_id_mgr);
            ((void (*)(void *, uint64_t))rvt[0x20 / 8])(rep, nid);
            *(void **)((uint8_t *)rep + 0x48) = rm;
            *(uint64_t *)((uint8_t *)rep + 0x28) = g_pending.creating_guid.g;
            *(uint16_t *)((uint8_t *)rep + 0x30) = g_pending.creating_guid.system_index;

            ok_q = ((uint8_t (*)(void *, void *))rvt[0x50 / 8])(rep, conn);
            ok_d = ok_q
              ? ((uint8_t (*)(void *, SjRakBitStream *, void *))rvt[0x68 / 8])(rep, &g_pending.temp_bs, conn)
              : 0;
            g_in_paced_construct = 0;
            if (ok_q && ok_d) {
              g_bs_reset(&g_pending.temp_bs);
              g_pending.replicas[i] = rep;
              g_pending.net_ids[i] = nid;
              g_rm3_ref_internal(rm, rep, world->world_id);
            } else {
              *(void **)((uint8_t *)rm + 0x78) = rep;
              ((void (*)(void *, void *))(*(void ***)rep)[0x90 / 8])(rep, conn);
              *(void **)((uint8_t *)rm + 0x78) = NULL;
              g_bs_reset(&g_pending.temp_bs);
              g_pending.replicas[i] = NULL;
              g_pending.net_ids[i] = 0;
            }
          }
        }
      } else {
        if (existing) {
          void **evt = *(void ***)existing;
          g_bs_read_bs(&g_pending.bs, &g_pending.temp_bs, payload_bits);
          ((void (*)(void *, SjRakBitStream *, void *))evt[0x78 / 8])(existing, &g_pending.temp_bs, conn);
          g_bs_reset(&g_pending.temp_bs);
          g_pending.replicas[i] = existing;
          g_pending.net_ids[i] = nid;
        } else {
          g_bs_ignore_bits(&g_pending.bs, payload_bits);
          g_pending.replicas[i] = NULL;
          g_pending.net_ids[i] = 0;
        }
      }

      g_pending.idx++;
      work_done++;
      continue;
    }

    if (g_pending.phase == SJ_PHASE_POST_CONSTRUCT) {
      /* Batch up to 16 lightweight post-construct records per QPC check. */
      uint32_t batch = 0;
      while (g_pending.idx < g_pending.construct_count && batch < 16) {
        uint32_t i = g_pending.idx++;
        void *rep = g_pending.replicas[i];
        if (rep && g_pending.is_new[i]) {
          /* Verify rep is still live in NetworkIDManager across frame yield. */
          if (sj_resolve_replica_by_netid(world->net_id_mgr, g_pending.net_ids[i]) == rep) {
            uint32_t j;
            g_conn_add_constr(conn, rep, rm);
            for (j = 0; j < world->conn_size; j++) {
              void *other = world->conn_items[j];
              int qcm;
              if (!other || other == conn)
                continue;
              qcm = ((int (*)(void *))(*(void ***)other)[0x48 / 8])(other);
              if (qcm == 0 || qcm == 1) {
                uint32_t qsz = *(uint32_t *)((uint8_t *)other + 0x48);
                void **qitems = *(void ***)((uint8_t *)other + 0x40);
                uint32_t k;
                int found = 0;
                for (k = 0; k < qsz; k++) {
                  if (*(void **)qitems[k] == rep) {
                    found = 1;
                    break;
                  }
                }
                if (!found)
                  g_conn_add_query(other, rep, rm);
              }
            }
          }
          batch++;
        }
      }
      if (g_pending.idx >= g_pending.construct_count) {
        g_pending.phase = SJ_PHASE_DESTRUCT;
        g_pending.idx = 0;
      }
      work_done++;
      continue;
    }

    if (g_pending.phase == SJ_PHASE_DESTRUCT) {
      uint32_t min_bits;
      uint64_t nid = 0;
      void *rep;

      if (g_pending.idx >= g_pending.destruct_count) {
        g_pending.phase = SJ_PHASE_SERIALIZE;
        g_pending.idx = 0;
        continue;
      }

      min_bits = *g_destruct_min_bits_ptr;
      if (g_bs_unread_bits(&g_pending.bs) < min_bits) {
        uint32_t rem = g_bs_unread_bits(&g_pending.bs);
        if (rem > 0)
          g_bs_ignore_bits(&g_pending.bs, rem);
        g_pending.phase = SJ_PHASE_SERIALIZE;
        g_pending.idx = 0;
        continue;
      }

      if (g_bs_read_bits(&g_pending.bs, (uint8_t *)&nid, 24, 1))
        g_pending.last_net_id = nid;
      nid = g_pending.last_net_id;

      rep = sj_resolve_replica_by_netid(world->net_id_mgr, nid);
      if (!rep) {
        g_bs_ignore_bytes(&g_pending.bs, 8);
      } else {
        void **rvt;
        uint8_t relay;

        g_bs_read_u64(&g_pending.bs, (uint64_t *)((uint8_t *)rep + 0x38));
        rvt = *(void ***)rep;
        ((void (*)(void *, void *))rvt[0xc0 / 8])(rep, conn);
        rvt = *(void ***)rep;
        relay = ((uint8_t (*)(void *, void *))rvt[0x58 / 8])(rep, conn);
        if (relay) {
          SjRakNetGUID excl;
          void *item = rep;
          SjPtrList1 list1;
          memcpy(&excl, (const uint8_t *)conn + 0x20, sizeof(excl));
          list1.items = &item;
          list1.size = 1;
          list1.cap = 1;
          g_rm3_bcast_destr(rm, &list1, &excl, 0);
        }
        g_rm3_deref(rm, rep, 0);
        *(void **)((uint8_t *)rm + 0x78) = rep;
        ((void (*)(void *, void *))(*(void ***)rep)[0x90 / 8])(rep, conn);
        *(void **)((uint8_t *)rm + 0x78) = NULL;
      }

      g_pending.idx++;
      work_done++;
      continue;
    }

    if (g_pending.phase == SJ_PHASE_SERIALIZE) {
      uint32_t unread = g_bs_unread_bits(&g_pending.bs);
      uint32_t before_off;

      if (unread < 0x28U) {
        g_pending.phase = SJ_PHASE_PHYSICS_WAKE;
        g_pending.idx = 0;
        continue;
      }

      before_off = g_pending.bs.read_offset;
      g_in_paced_serialize = 1;
      g_rm3_on_serialize(rm, &g_pending.bs, conn, world, g_pending.timestamp);
      g_in_paced_serialize = 0;
      if (g_pending.bs.read_offset <= before_off) {
        /* Serialize record consumed no input; stop to mirror 0x140393c42. */
        g_pending.phase = SJ_PHASE_PHYSICS_WAKE;
        g_pending.idx = 0;
        continue;
      }
      work_done++;
      continue;
    }

    if (g_pending.phase == SJ_PHASE_PHYSICS_WAKE) {
      uint32_t batch = 0;
      while (g_pending.deferred_cnt > 0 && batch < 16) {
        uint8_t *phys = (uint8_t *)sj_deferred_phys_pop();
        if (phys && sj_phys_should_be_in_world(phys)) {
          uint8_t *body = *(uint8_t *const *)(phys + 0x78);
          uint8_t *pw   = *(uint8_t *const *)(phys + 0x40);
          if (body && pw && *(void *const *)(pw + 0x30) != NULL) {
            sj_phys_sync_transform_if_needed(phys, body);
            g_orig_phys_add_body(phys);
            batch++;
          }
        }
      }
      if (g_pending.deferred_cnt == 0) {
        g_pending.phase = SJ_PHASE_DONE;
        break;
      }
      work_done++;
      continue;
    }
  }

  return 1;
}

static void   *g_pace_conn_seen = NULL;
static int     g_pace_join_complete = 0;
static int     g_pace_saw_join_burst = 0;
static int64_t g_pace_map_done_qpc = 0;
static int64_t g_pace_last_join_burst_qpc = 0;

static void sj_pace_reset_join_state(void)
{
  g_pace_conn_seen = NULL;
  g_pace_join_complete = 0;
  g_pace_saw_join_burst = 0;
  g_pace_map_done_qpc = 0;
  g_pace_last_join_burst_qpc = 0;
}

static int sj_on_frame_packet_hook(void *rm, void *pkt, uint8_t *data,
                                   uint32_t length, const SjRakNetGUID *guid,
                                   uint8_t ignore_bytes, uint8_t world_id,
                                   uint64_t timestamp, uint8_t has_construction)
{
  SjRM3World *world;
  void *peer;
  void *conn;
  SjRakBitStream peek_bs;
  uint32_t construct_count = 0;
  uint32_t destruct_count = 0;
  uint64_t needed_bits;
  int64_t now_qpc;
  void **replicas = NULL;
  uint64_t *net_ids = NULL;
  uint8_t *is_new = NULL;

  if (!g_opt3_ready || g_pending.active || !sj_is_pure_client() ||
      g_client_net_budget_ms <= 0.0) {
    return g_orig_on_frame_packet(rm, pkt, data, length, guid,
                                  ignore_bytes, world_id, timestamp, has_construction);
  }

  /* While map loading / shard migration / world reset is in progress
     (cNetworkManager::m_doneLoadingMap == 0), reset join-completion tracking
     and always run OnFramePacket atomically. */
  if (!sj_client_done_loading_map()) {
    if (g_pace_conn_seen != NULL || g_pace_join_complete ||
        g_pace_saw_join_burst || g_pace_map_done_qpc != 0) {
      sj_pace_reset_join_state();
    }
    return g_orig_on_frame_packet(rm, pkt, data, length, guid,
                                  ignore_bytes, world_id, timestamp, has_construction);
  }

  if (!has_construction) {
    return g_orig_on_frame_packet(rm, pkt, data, length, guid,
                                  ignore_bytes, world_id, timestamp, has_construction);
  }

  peer  = *(void **)((uint8_t *)rm + 0x08);
  world = *(SjRM3World **)((uint8_t *)rm + 0x88 + (size_t)world_id * 8);
  if (!peer || !world || !guid) {
    return g_orig_on_frame_packet(rm, pkt, data, length, guid,
                                  ignore_bytes, world_id, timestamp, has_construction);
  }
  conn = sj_world_find_conn_by_guid(world, guid->g);
  if (!conn) {
    return g_orig_on_frame_packet(rm, pkt, data, length, guid,
                                  ignore_bytes, world_id, timestamp, has_construction);
  }

  if (conn != g_pace_conn_seen) {
    sj_pace_reset_join_state();
    g_pace_conn_seen = conn;
  }

  now_qpc = sj_qpc_now();
  if (g_pace_map_done_qpc == 0)
    g_pace_map_done_qpc = now_qpc;

  if (!g_pace_join_complete && g_qpc_freq > 0) {
    if (g_pace_saw_join_burst) {
      if ((now_qpc - g_pace_last_join_burst_qpc) >= g_qpc_freq * 2LL)
        g_pace_join_complete = 1;
    } else if ((now_qpc - g_pace_map_done_qpc) >= g_qpc_freq * 5LL) {
      g_pace_join_complete = 1;
    }
  }

  /* Peek construction + destruction counts without mutating RM3 state. */
  g_bs_init_buf(&peek_bs, data, length, 0);
  g_bs_ignore_bytes(&peek_bs, ignore_bytes);
  if (g_bs_read_bit(&peek_bs))
    sj_bs_read_range_u32(&peek_bs, &construct_count);
  if (g_bs_read_bit(&peek_bs))
    sj_bs_read_range_u32(&peek_bs, &destruct_count);

  /* Exempt small ticks and the entire initial world-join snapshot burst until
     2.0s after the final initial-join burst packet (or 5.0s after DoneLoadingMap
     if no >16 burst occurred). Splitting the initial join snapshot breaks
     player_classified._parent / inventorybar / PostProcessor bloom init. */
  if (construct_count <= 16) {
    g_bs_dtor(&peek_bs);
    return g_orig_on_frame_packet(rm, pkt, data, length, guid,
                                  ignore_bytes, world_id, timestamp, has_construction);
  }
  if (!g_pace_join_complete) {
    g_pace_saw_join_burst = 1;
    g_pace_last_join_burst_qpc = now_qpc;
    g_bs_dtor(&peek_bs);
    return g_orig_on_frame_packet(rm, pkt, data, length, guid,
                                  ignore_bytes, world_id, timestamp, has_construction);
  }

  /* Verify header minimum bit budget (mirrors 0x140392d6e..0x140392d9d);
     if malformed, delegate to original so native error logging runs. */
  needed_bits = (uint64_t)destruct_count * (uint64_t)(*g_destruct_min_bits_ptr) +
                (uint64_t)construct_count * 36ULL;
  if (needed_bits > (uint64_t)g_bs_unread_bits(&peek_bs)) {
    g_bs_dtor(&peek_bs);
    return g_orig_on_frame_packet(rm, pkt, data, length, guid,
                                  ignore_bytes, world_id, timestamp, has_construction);
  }

  replicas = (void **)calloc(construct_count, sizeof(void *));
  net_ids  = (uint64_t *)calloc(construct_count, sizeof(uint64_t));
  is_new   = (uint8_t *)calloc(construct_count, sizeof(uint8_t));
  if (!replicas || !net_ids || !is_new) {
    free(replicas);
    free(net_ids);
    free(is_new);
    g_bs_dtor(&peek_bs);
    return g_orig_on_frame_packet(rm, pkt, data, length, guid,
                                  ignore_bytes, world_id, timestamp, has_construction);
  }

  /* Exact mirror of 0x140393b92 flow-control gate. */
  if (!g_rm3_check_flow(rm, 1)) {
    free(replicas);
    free(net_ids);
    free(is_new);
    g_bs_dtor(&peek_bs);
    sj_rakpeer_push_back_packet(peer, pkt, 1);
    return 3;
  }

  /* Take ownership of `pkt` for strictly-FIFO frame-budgeted draining. */
  memset(&g_pending, 0, sizeof(g_pending));
  g_pending.active          = 1;
  g_pending.phase           = SJ_PHASE_CONSTRUCT;
  g_pending.rm              = rm;
  g_pending.peer            = peer;
  g_pending.pkt             = pkt;
  g_pending.world           = world;
  g_pending.conn            = conn;
  g_pending.conn_guid       = *guid;
  g_pending.world_id        = world_id;
  g_pending.timestamp       = timestamp;
  g_pending.construct_count = construct_count;
  g_pending.destruct_count  = destruct_count;
  g_pending.replicas        = replicas;
  g_pending.net_ids         = net_ids;
  g_pending.is_new          = is_new;

  g_bs_init_buf(&g_pending.bs, data, length, 0);
  g_pending.bs.read_offset = peek_bs.read_offset;
  g_bs_dtor(&peek_bs);

  g_bs_init_default(&g_pending.temp_bs);
  g_raknet_guid_init(&g_pending.creating_guid);

  if (sj_pending_drain()) {
    /* Completed within this frame's budget: let caller deallocate `pkt`. */
    sj_pending_release(0);
    return 1;
  }

  /* Return 3 (RR_STOP_PROCESSING): RakPeer::Receive keeps `pkt` alive and
     returns NULL immediately to yield the rest of this frame. */
  return 3;
}

static void *sj_rakpeer_receive_hook(void *peer)
{
  if (!g_opt3_ready || !g_pending.active || g_pending.peer != peer)
    return g_orig_rakpeer_receive(peer);

  if (!sj_rakpeer_is_active(peer)) {
    sj_pending_release(0);
    return NULL;
  }

  /* Keep RakNet plugins / heartbeats / client outgoing updates alive. */
  sj_rakpeer_run_plugin_updates(peer);

  if (!g_pending.active)
    return NULL;

  /* Validate world & connection are still live before resuming drain. */
  {
    SjRM3World *cur_world =
      *(SjRM3World **)((uint8_t *)g_pending.rm + 0x88 + (size_t)g_pending.world_id * 8);
    if (cur_world != g_pending.world || !sj_world_has_conn(cur_world, g_pending.conn)) {
      sj_pending_release(1);
      return NULL;
    }
  }

  if (sj_pending_drain())
    sj_pending_release(1);

  return NULL;
}

static void sj_on_closed_conn_hook(void *rm, const void *sys_addr,
                                   const SjRakNetGUID *guid, int reason)
{
  sj_pace_reset_join_state();
  if (g_opt3_ready && g_pending.active && g_pending.rm == rm) {
    if (!guid || guid->g == g_pending.conn_guid.g) {
      int can_dealloc = (g_pending.peer != NULL && sj_rakpeer_is_active(g_pending.peer));
      sj_pending_release(can_dealloc);
    }
  }
  g_orig_on_closed_conn(rm, sys_addr, guid, reason);
}

static void sj_rm3_dtor_hook(void *rm)
{
  sj_pace_reset_join_state();
  if (g_opt3_ready && g_pending.active && g_pending.rm == rm) {
    /* Never call peer->DeallocatePacket during ~ReplicaManager3 teardown. */
    sj_pending_release(0);
  }
  g_orig_rm3_dtor(rm);
}

static int sj_install_opt3_net_pacing(int *out_phys_defer)
{
  static const uint8_t sig_on_frame[16] = {
    0x40, 0x53, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41,
    0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xec
  };
  static const uint8_t sig_rm3_dtor[16] = {
    0x40, 0x57, 0x48, 0x83, 0xec, 0x20, 0x48, 0x89,
    0x74, 0x24, 0x40, 0x48, 0x8d, 0x05, 0x6e, 0xdb
  };
  static const uint8_t sig_phys_add[16] = {
    0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b,
    0x51, 0x78, 0x48, 0x8b, 0xd9, 0x48, 0x85, 0xd2
  };
  static const uint8_t sig_phys_remove[16] = {
    0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b,
    0x41, 0x78, 0x48, 0x8b, 0xd9, 0x48, 0x85, 0xc0
  };
  static const uint8_t sig_phys_dtor[16] = {
    0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b,
    0x91, 0x90, 0x00, 0x00, 0x00, 0x48, 0x8d, 0x05
  };
  static const uint8_t sig_bt_set_com[8] = {
    0x8b, 0x81, 0xe8, 0x00, 0x00, 0x00, 0xd1, 0xe8
  };

  /* Direct helper 8-byte (4-byte for bs_ignore_bits) signature table */
  static const struct {
    uintptr_t rva;
    uint8_t   sig[8];
    size_t    len;
    const char *name;
  } helpers[] = {
    { 0x38d990UL, {0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x83}, 8, "rm3_check_flow" },
    { 0x38acb0UL, {0xb8, 0xff, 0xff, 0x00, 0x00, 0x66, 0x89, 0x41}, 8, "raknet_guid_init" },
    { 0x38c3b0UL, {0x33, 0xc0, 0xc7, 0x41, 0x04, 0x00, 0x08, 0x00}, 8, "bs_init_default" },
    { 0x38c450UL, {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74}, 8, "bs_init_buf" },
    { 0x38c510UL, {0x48, 0x83, 0xec, 0x28, 0x80, 0x79, 0x18, 0x00}, 8, "bs_dtor" },
    { 0x38c540UL, {0x33, 0xc0, 0x89, 0x01, 0x89, 0x41, 0x08, 0xc3}, 8, "bs_reset" },
    { 0x38c570UL, {0x44, 0x8b, 0x49, 0x08, 0x8b, 0x01, 0x4c, 0x8b}, 8, "bs_read_bit" },
    { 0x38c630UL, {0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74}, 8, "bs_read_bits" },
    { 0x38ccc0UL, {0x01, 0x51, 0x08, 0xc3, 0x00, 0x00, 0x00, 0x00}, 4, "bs_ignore_bits" },
    { 0x38ccd0UL, {0x8d, 0x04, 0xd5, 0x00, 0x00, 0x00, 0x00, 0x01}, 8, "bs_ignore_bytes" },
    { 0x38cfa0UL, {0x48, 0x83, 0xec, 0x28, 0x44, 0x8b, 0x49, 0x08}, 8, "bs_read_bs" },
    { 0x03e100UL, {0x8b, 0x51, 0x08, 0x8b, 0x01, 0x3b, 0xd0, 0x76}, 8, "bs_unread_bits" },
    { 0x03e5f0UL, {0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83}, 8, "bs_read_u32" },
    { 0x09e670UL, {0x48, 0x89, 0x5c, 0x24, 0x18, 0x57, 0x48, 0x83}, 8, "bs_read_u64" },
    { 0x3a6a80UL, {0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83}, 8, "netid_get_obj" },
    { 0x3903f0UL, {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74}, 8, "conn_set_constr" },
    { 0x38e760UL, {0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x54}, 8, "rm3_ref_internal" },
    { 0x38fa70UL, {0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x74}, 8, "conn_add_constr" },
    { 0x38f980UL, {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c}, 8, "conn_add_query" },
    { 0x38ed40UL, {0x4c, 0x8b, 0xdc, 0x56, 0x41, 0x54, 0x41, 0x55}, 8, "rm3_bcast_destr" },
    { 0x392330UL, {0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c}, 8, "rm3_deref" },
    { 0x38e9d0UL, {0x48, 0x89, 0x5c, 0x24, 0x08, 0x55, 0x56, 0x57}, 8, "rm3_on_serialize" }
  };

  size_t i;
  uintptr_t o_frame = 0, o_dtor = 0, o_recv = 0, o_closed = 0;
  uintptr_t o_phys_add = 0, o_phys_rem = 0, o_phys_dtor = 0;

  *out_phys_defer = 0;

  /* Verify all 4 hook sites and all 22 helper RVAs BEFORE patching anything. */
  if (!sj_opt_verify_bytes(0x393ad0UL, sig_on_frame, sizeof(sig_on_frame), "RM3::OnFramePacket") ||
      !sj_opt_verify_bytes(0x392220UL, sig_rm3_dtor, sizeof(sig_rm3_dtor), "RM3::dtor") ||
      !sj_opt_verify_vtable_slot(0x540680UL, 0xb8 / 8, 0x39cbd0UL, "RakPeer::Receive") ||
      !sj_opt_verify_vtable_slot(0x4f4ad0UL, 0x38 / 8, 0x240350UL, "cNetworkRM::OnClosedConn")) {
    return 0;
  }
  for (i = 0; i < sizeof(helpers) / sizeof(helpers[0]); i++) {
    if (!sj_opt_verify_bytes(helpers[i].rva, helpers[i].sig, helpers[i].len, helpers[i].name))
      return 0;
  }

  g_rm3_check_flow        = (rm3_check_flow_fn)(g_opt_exe_base + 0x38d990UL);
  g_raknet_guid_init      = (raknet_guid_init_fn)(g_opt_exe_base + 0x38acb0UL);
  g_bs_init_default       = (bs_init_default_fn)(g_opt_exe_base + 0x38c3b0UL);
  g_bs_init_buf           = (bs_init_buf_fn)(g_opt_exe_base + 0x38c450UL);
  g_bs_dtor               = (bs_dtor_fn)(g_opt_exe_base + 0x38c510UL);
  g_bs_reset              = (bs_reset_fn)(g_opt_exe_base + 0x38c540UL);
  g_bs_read_bit           = (bs_read_bit_fn)(g_opt_exe_base + 0x38c570UL);
  g_bs_read_bits          = (bs_read_bits_fn)(g_opt_exe_base + 0x38c630UL);
  g_bs_ignore_bits        = (bs_ignore_bits_fn)(g_opt_exe_base + 0x38ccc0UL);
  g_bs_ignore_bytes       = (bs_ignore_bytes_fn)(g_opt_exe_base + 0x38ccd0UL);
  g_bs_read_bs            = (bs_read_bs_fn)(g_opt_exe_base + 0x38cfa0UL);
  g_bs_unread_bits        = (bs_unread_bits_fn)(g_opt_exe_base + 0x03e100UL);
  g_bs_read_u32           = (bs_read_u32_fn)(g_opt_exe_base + 0x03e5f0UL);
  g_bs_read_u64           = (bs_read_u64_fn)(g_opt_exe_base + 0x09e670UL);
  g_netid_get_obj         = (netid_get_obj_fn)(g_opt_exe_base + 0x3a6a80UL);
  g_conn_set_constr       = (conn_set_constr_fn)(g_opt_exe_base + 0x3903f0UL);
  g_rm3_ref_internal      = (rm3_ref_internal_fn)(g_opt_exe_base + 0x38e760UL);
  g_conn_add_constr       = (conn_add_constr_fn)(g_opt_exe_base + 0x38fa70UL);
  g_conn_add_query        = (conn_add_query_fn)(g_opt_exe_base + 0x38f980UL);
  g_rm3_bcast_destr       = (rm3_bcast_destr_fn)(g_opt_exe_base + 0x38ed40UL);
  g_rm3_deref             = (rm3_deref_fn)(g_opt_exe_base + 0x392330UL);
  g_rm3_on_serialize      = (rm3_on_serialize_fn)(g_opt_exe_base + 0x38e9d0UL);
  g_destruct_min_bits_ptr = (uint32_t *)(g_opt_exe_base + 0x5f8f30UL);

  if (!sj_opt_install_detour(0x393ad0UL, sig_on_frame, sizeof(sig_on_frame), 5,
                             (uintptr_t)sj_on_frame_packet_hook, &o_frame,
                             "RM3::OnFramePacket")) {
    return 0;
  }
  g_orig_on_frame_packet = (rm3_on_frame_packet_fn)o_frame;

  if (!sj_opt_install_detour(0x392220UL, sig_rm3_dtor, sizeof(sig_rm3_dtor), 6,
                             (uintptr_t)sj_rm3_dtor_hook, &o_dtor,
                             "RM3::dtor")) {
    return 0;
  }
  g_orig_rm3_dtor = (rm3_dtor_fn)o_dtor;

  if (!sj_opt_patch_vtable_slot(0x540680UL, 0xb8 / 8, 0x39cbd0UL,
                                (uintptr_t)sj_rakpeer_receive_hook, &o_recv,
                                "RakPeer::Receive")) {
    return 0;
  }
  g_orig_rakpeer_receive = (rakpeer_receive_fn)o_recv;

  if (!sj_opt_patch_vtable_slot(0x4f4ad0UL, 0x38 / 8, 0x240350UL,
                                (uintptr_t)sj_on_closed_conn_hook, &o_closed,
                                "cNetworkRM::OnClosedConn")) {
    return 0;
  }
  g_orig_on_closed_conn = (rm3_on_closed_conn_fn)o_closed;

  g_opt3_ready = 1;

  /* Verify & install PhysicsComponent deferral hooks so bodies constructed at
     (0,0,0) during multi-frame PHASE_CONSTRUCT don't stack in Bullet before
     PHASE_SERIALIZE positions them. Cleanup hooks (~PhysicsComponent inlines
     RemoveRigidBody!) are installed BEFORE AddRigidBody. */
  if (sj_opt_verify_bytes(0x0a4e90UL, sig_phys_add, sizeof(sig_phys_add), "Physics::AddRigidBody") &&
      sj_opt_verify_bytes(0x0a4f00UL, sig_phys_remove, sizeof(sig_phys_remove), "Physics::RemoveRigidBody") &&
      sj_opt_verify_bytes(0x0a53a0UL, sig_phys_dtor, sizeof(sig_phys_dtor), "Physics::~PhysicsComponent") &&
      sj_opt_verify_bytes(0x3dcb40UL, sig_bt_set_com, sizeof(sig_bt_set_com), "btRigidBody::setComXform")) {
    g_bt_set_com_xform = (bt_set_com_xform_fn)(g_opt_exe_base + 0x3dcb40UL);
    if (sj_opt_install_detour(0x0a4f00UL, sig_phys_remove, sizeof(sig_phys_remove), 6,
                              (uintptr_t)sj_phys_remove_rigid_body_hook, &o_phys_rem,
                              "Physics::RemoveRigidBody")) {
      g_orig_phys_remove_body = (phys_rigid_body_fn)o_phys_rem;
      if (sj_opt_install_detour(0x0a53a0UL, sig_phys_dtor, sizeof(sig_phys_dtor), 6,
                                (uintptr_t)sj_phys_dtor_hook, &o_phys_dtor,
                                "Physics::~PhysicsComponent")) {
        g_orig_phys_dtor = (phys_dtor_fn)o_phys_dtor;
        if (sj_opt_install_detour(0x0a4e90UL, sig_phys_add, sizeof(sig_phys_add), 6,
                                  (uintptr_t)sj_phys_add_rigid_body_hook, &o_phys_add,
                                  "Physics::AddRigidBody")) {
          g_orig_phys_add_body = (phys_rigid_body_fn)o_phys_add;
          g_opt3_phys_defer = 1;
          *out_phys_defer = 1;
        }
      }
    }
  }

  return 1;
}

/* =========================================================================
** Opt 4: SSE2 Matrix4x4::Multiply (0x00bda0) & Matrix4x4::Transpose (0x37c900)
** ========================================================================= */

static float *sj_mat4_mul_win64(float *out, const float *a, const float *b)
{
  /* Row-major 4x4 multiply: out[i][j] = sum_k a[i][k] * b[k][j].
     Unaligned SSE2 loads/stores with all 4 output rows computed before
     writing so out == a, out == b, and out == a == b are 100% safe. */
  __m128 b0 = _mm_loadu_ps(b + 0);
  __m128 b1 = _mm_loadu_ps(b + 4);
  __m128 b2 = _mm_loadu_ps(b + 8);
  __m128 b3 = _mm_loadu_ps(b + 12);

  __m128 a0 = _mm_loadu_ps(a + 0);
  __m128 a1 = _mm_loadu_ps(a + 4);
  __m128 a2 = _mm_loadu_ps(a + 8);
  __m128 a3 = _mm_loadu_ps(a + 12);

  __m128 r0 = _mm_add_ps(
      _mm_add_ps(
          _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a0, a0, _MM_SHUFFLE(0,0,0,0)), b0),
                     _mm_mul_ps(_mm_shuffle_ps(a0, a0, _MM_SHUFFLE(1,1,1,1)), b1)),
          _mm_mul_ps(_mm_shuffle_ps(a0, a0, _MM_SHUFFLE(2,2,2,2)), b2)),
      _mm_mul_ps(_mm_shuffle_ps(a0, a0, _MM_SHUFFLE(3,3,3,3)), b3));

  __m128 r1 = _mm_add_ps(
      _mm_add_ps(
          _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a1, a1, _MM_SHUFFLE(0,0,0,0)), b0),
                     _mm_mul_ps(_mm_shuffle_ps(a1, a1, _MM_SHUFFLE(1,1,1,1)), b1)),
          _mm_mul_ps(_mm_shuffle_ps(a1, a1, _MM_SHUFFLE(2,2,2,2)), b2)),
      _mm_mul_ps(_mm_shuffle_ps(a1, a1, _MM_SHUFFLE(3,3,3,3)), b3));

  __m128 r2 = _mm_add_ps(
      _mm_add_ps(
          _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a2, a2, _MM_SHUFFLE(0,0,0,0)), b0),
                     _mm_mul_ps(_mm_shuffle_ps(a2, a2, _MM_SHUFFLE(1,1,1,1)), b1)),
          _mm_mul_ps(_mm_shuffle_ps(a2, a2, _MM_SHUFFLE(2,2,2,2)), b2)),
      _mm_mul_ps(_mm_shuffle_ps(a2, a2, _MM_SHUFFLE(3,3,3,3)), b3));

  __m128 r3 = _mm_add_ps(
      _mm_add_ps(
          _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a3, a3, _MM_SHUFFLE(0,0,0,0)), b0),
                     _mm_mul_ps(_mm_shuffle_ps(a3, a3, _MM_SHUFFLE(1,1,1,1)), b1)),
          _mm_mul_ps(_mm_shuffle_ps(a3, a3, _MM_SHUFFLE(2,2,2,2)), b2)),
      _mm_mul_ps(_mm_shuffle_ps(a3, a3, _MM_SHUFFLE(3,3,3,3)), b3));

  _mm_storeu_ps(out + 0, r0);
  _mm_storeu_ps(out + 4, r1);
  _mm_storeu_ps(out + 8, r2);
  _mm_storeu_ps(out + 12, r3);
  return out;
}

static float *sj_mat4_transpose_win64(float *out, const float *in)
{
  /* Alias-safe unaligned SSE2 4x4 transpose (replaces MSVC 9-XMM-spill scalar). */
  __m128 r0 = _mm_loadu_ps(in + 0);
  __m128 r1 = _mm_loadu_ps(in + 4);
  __m128 r2 = _mm_loadu_ps(in + 8);
  __m128 r3 = _mm_loadu_ps(in + 12);

  _MM_TRANSPOSE4_PS(r0, r1, r2, r3);

  _mm_storeu_ps(out + 0, r0);
  _mm_storeu_ps(out + 4, r1);
  _mm_storeu_ps(out + 8, r2);
  _mm_storeu_ps(out + 12, r3);
  return out;
}

static int sj_install_opt4_mat4(int *out_mul, int *out_tr)
{
  static const uint8_t sig_mul[16] = {
    0x4c, 0x8b, 0xdc, 0x48, 0x81, 0xec, 0xb8, 0x00,
    0x00, 0x00, 0xf3, 0x0f, 0x10, 0x5a, 0x34, 0xf3
  };
  static const uint8_t sig_tr[16] = {
    0x4c, 0x8b, 0xdc, 0x48, 0x81, 0xec, 0x98, 0x00,
    0x00, 0x00, 0x8b, 0x02, 0xf3, 0x0f, 0x10, 0x6a
  };
  uintptr_t orig_mul = 0, orig_tr = 0;

  *out_mul = sj_opt_install_detour(0x00bda0UL, sig_mul, sizeof(sig_mul), 10,
                                   (uintptr_t)sj_mat4_mul_win64, &orig_mul,
                                   "Matrix4x4::Multiply");
  *out_tr  = sj_opt_install_detour(0x37c900UL, sig_tr, sizeof(sig_tr), 10,
                                   (uintptr_t)sj_mat4_transpose_win64, &orig_tr,
                                   "Matrix4x4::Transpose");
  return (*out_mul || *out_tr);
}

/* =========================================================================
** Opt 5: cEntityManager::PostUpdateComponents O(1) Filter + Noop Skip
** ========================================================================= */

/* MSVC std::vector<cEntity*> layout verified at 0x14011af48..0x14011af50. */
typedef struct SjMsvcPtrVec {
  void  *alloc_proxy; /* +0x00 */
  void **begin;       /* +0x08 */
  void **end;         /* +0x10 */
} SjMsvcPtrVec;

static inline size_t sj_pu_hash_idx(uintptr_t ptr, size_t mask)
{
  uint64_t h = (uint64_t)ptr * 11400714819323198485ULL;
  h ^= h >> 32;
  return (size_t)h & mask;
}

static void sj_pu_build_filter(const SjMsvcPtrVec *filter,
                               uintptr_t *stack_buf, size_t stack_cap,
                               uintptr_t **out_ht, size_t *out_mask,
                               int *out_heap, int *out_has_null,
                               void ***out_fbegin, void ***out_fend,
                               size_t *out_cnt)
{
  void **fb = filter->begin;
  void **fe = filter->end;
  size_t n = (fe > fb) ? (size_t)(fe - fb) : 0;
  size_t cap, mask, i;
  uintptr_t *ht;

  *out_fbegin = fb;
  *out_fend = fe;
  *out_cnt = n;
  *out_has_null = 0;

  if (n <= 4) {
    if (*out_heap) {
      free(*out_ht);
      *out_heap = 0;
    }
    *out_ht = NULL;
    *out_mask = 0;
    return;
  }

  cap = 16;
  while (cap < n * 2)
    cap <<= 1;

  if (cap <= stack_cap) {
    if (*out_heap) {
      free(*out_ht);
      *out_heap = 0;
    }
    ht = stack_buf;
    memset(ht, 0, cap * sizeof(uintptr_t));
  } else {
    if (*out_heap)
      free(*out_ht);
    ht = (uintptr_t *)calloc(cap, sizeof(uintptr_t));
    if (!ht) {
      *out_ht = NULL;
      *out_mask = 0;
      *out_heap = 0;
      return;
    }
    *out_heap = 1;
  }

  mask = cap - 1;
  for (i = 0; i < n; i++) {
    uintptr_t k = (uintptr_t)fb[i];
    size_t idx;
    if (k == 0) {
      *out_has_null = 1;
      continue;
    }
    idx = sj_pu_hash_idx(k, mask);
    while (ht[idx] != 0 && ht[idx] != k)
      idx = (idx + 1) & mask;
    ht[idx] = k;
  }

  *out_ht = ht;
  *out_mask = mask;
}

static void sj_post_update_components_win64(void *mgr, const SjMsvcPtrVec *filter)
{
  typedef void (*post_update_fn)(void *comp);
  uint8_t *m = (uint8_t *)mgr;
  void *noop_fn = (void *)(g_opt_exe_base + 0x3d8900UL);
  void **pool_it;
  uintptr_t stack_ht[256];
  uintptr_t *ht = NULL;
  size_t ht_mask = 0;
  int ht_heap = 0;
  int has_null = 0;
  void **fbegin = NULL;
  void **fend = NULL;
  size_t fcnt = 0;

  m[0x268] = 0;

  pool_it = *(void ***)(m + 0xa0);
  if (pool_it == *(void ***)(m + 0xa8)) {
    m[0x268] = 1;
    return;
  }

  if (filter) {
    sj_pu_build_filter(filter, stack_ht, 256,
                       &ht, &ht_mask, &ht_heap, &has_null,
                       &fbegin, &fend, &fcnt);
    if (fcnt == 0) {
      m[0x268] = 1;
      return;
    }
  }

  for (; pool_it != *(void ***)(m + 0xa8); pool_it++) {
    uint8_t *pool = (uint8_t *)(*pool_it);
    void **it, **end;

    if (pool[0x50] != 0) {
      it  = *(void ***)(pool + 0x30);
      end = *(void ***)(pool + 0x38);
    } else {
      it  = *(void ***)(pool + 0x10);
      end = *(void ***)(pool + 0x18);
    }

    for (; it != end; it++) {
      uint8_t *comp = (uint8_t *)(*it);
      void *const *vtbl = *(void *const *const *)comp;
      void *fn = vtbl[4]; /* +0x20: MSVC Component::PostUpdate */

      if (fn == noop_fn)
        continue;

      if (filter) {
        uintptr_t ent = *(const uintptr_t *)(comp + 0x18);
        int found = 0;
        if (fcnt <= 4) {
          size_t k;
          for (k = 0; k < fcnt; k++) {
            if ((uintptr_t)fbegin[k] == ent) {
              found = 1;
              break;
            }
          }
        } else if (ht) {
          if (ent == 0) {
            found = has_null;
          } else {
            size_t idx = sj_pu_hash_idx(ent, ht_mask);
            while (ht[idx] != 0) {
              if (ht[idx] == ent) {
                found = 1;
                break;
              }
              idx = (idx + 1) & ht_mask;
            }
          }
        } else {
          void **p;
          for (p = fbegin; p != fend; p++) {
            if ((uintptr_t)(*p) == ent) {
              found = 1;
              break;
            }
          }
        }
        if (!found)
          continue;
      }

      ((post_update_fn)fn)(comp);

      if (filter && (filter->begin != fbegin || filter->end != fend)) {
        sj_pu_build_filter(filter, stack_ht, 256,
                           &ht, &ht_mask, &ht_heap, &has_null,
                           &fbegin, &fend, &fcnt);
        if (fcnt == 0)
          break;
      }
    }
    if (filter && fcnt == 0)
      break;
  }

  if (ht_heap)
    free(ht);
  m[0x268] = 1;
}

static int sj_install_opt5_postupdate(void)
{
  static const uint8_t sig_pu[16] = {
    0x48, 0x89, 0x6c, 0x24, 0x18, 0x48, 0x89, 0x74,
    0x24, 0x20, 0x41, 0x54, 0x48, 0x83, 0xec, 0x20
  };
  static const uint8_t sig_noop[8] = {
    0xc2, 0x00, 0x00, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc
  };
  uintptr_t orig_pu = 0;

  if (!sj_opt_verify_bytes(0x3d8900UL, sig_noop, sizeof(sig_noop), "Component::PostUpdate_noop"))
    return 0;
  return sj_opt_install_detour(0x11aee0UL, sig_pu, sizeof(sig_pu), 10,
                               (uintptr_t)sj_post_update_components_win64, &orig_pu,
                               "EntityManager::PostUpdateComponents");
}

#ifdef STARVEJIT_HAS_JIT_FRAME_BUDGET
/* =========================================================================
** Opt 6: Per-Frame JIT Compile Budget Reset at cSimulation::UpdateGC
** ========================================================================= */

typedef void (*sim_update_gc_fn)(void *sim);
static sim_update_gc_fn g_orig_sim_update_gc = NULL;

static void sj_sim_update_gc_hook(void *sim)
{
  if (sim) {
    lua_State *L = *(lua_State *const *)((const uint8_t *)sim + 0xb0);
    if (L)
      starvejit_jit_frame_reset(L);
  }
  g_orig_sim_update_gc(sim);
}

static int sj_install_opt6_jit_frame_reset(void)
{
  static const uint8_t sig_upd_gc[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x10, 0x57, 0x48, 0x83,
    0xec, 0x20, 0x45, 0x33, 0xc0, 0x48, 0x8b, 0xf9
  };
  uintptr_t orig_gc = 0;

  if (!sj_opt_install_detour(0x1017e0UL, sig_upd_gc, sizeof(sig_upd_gc), 10,
                             (uintptr_t)sj_sim_update_gc_hook, &orig_gc,
                             "cSimulation::UpdateGC")) {
    return 0;
  }
  g_orig_sim_update_gc = (sim_update_gc_fn)orig_gc;
  return 1;
}
#endif /* STARVEJIT_HAS_JIT_FRAME_BUDGET */

/* =========================================================================
** Public Entrypoint
** ========================================================================= */

void sj_dst_opt_win64_install(uintptr_t exe_base, int is_client,
                              sj_dst_opt_log_fn log_fn)
{
  LARGE_INTEGER freq;
  int opt1_adj = 0, opt1_defer = 0, opt1_phys = 0;
  int opt2_vis = 0;
  int opt3_pace = 0, opt3_phys_defer = 0;
  int opt4_mul = 0, opt4_tr = 0;
  int opt5_postupd = 0;
  int opt6_jit_reset = 0;
  int want_opt1, want_opt2, want_opt3, want_opt4, want_opt5, want_opt6;
  const char *budget_env;

  if (!exe_base || !is_client)
    return;

  g_opt_exe_base = exe_base;
  g_opt_log = log_fn;

  if (sj_opt_env_is_disabled("STARVEJIT_DST_ENGINE_OPT")) {
    if (g_opt_log)
      g_opt_log("Client engine opts: disabled (STARVEJIT_DST_ENGINE_OPT=0)");
    return;
  }

  QueryPerformanceFrequency(&freq);
  g_qpc_freq = (freq.QuadPart > 0) ? (int64_t)freq.QuadPart : 10000000LL;

  want_opt1 = !sj_opt_env_is_disabled("STARVEJIT_DST_BULLET_OPT");
  want_opt2 = !sj_opt_env_is_disabled("STARVEJIT_DST_CLIENT_VIS_OPT");
  want_opt4 = !sj_opt_env_is_disabled("STARVEJIT_DST_MAT4_OPT");
  want_opt5 = !sj_opt_env_is_disabled("STARVEJIT_DST_POSTUPDATE_OPT");
#ifdef STARVEJIT_HAS_JIT_FRAME_BUDGET
  want_opt6 = !sj_opt_env_is_disabled("STARVEJIT_DST_JIT_FRAME_BUDGET");
#else
  want_opt6 = 0;
#endif

  g_client_net_budget_ms = 5.0;
  budget_env = getenv("STARVEJIT_DST_CLIENT_NET_BUDGET_MS");
  if (budget_env && budget_env[0] != '\0') {
    char *endp = NULL;
    double val = strtod(budget_env, &endp);
    if (endp != budget_env && val > 0.0 && val < 10000.0)
      g_client_net_budget_ms = val;
    else
      g_client_net_budget_ms = 0.0;
  }
  want_opt3 = (g_client_net_budget_ms > 0.0);

  if (want_opt1)
    sj_install_opt1_bullet(&opt1_adj, &opt1_defer, &opt1_phys);
  if (want_opt2)
    opt2_vis = sj_install_opt2_client_vis();
  if (want_opt3)
    opt3_pace = sj_install_opt3_net_pacing(&opt3_phys_defer);
  if (want_opt4)
    sj_install_opt4_mat4(&opt4_mul, &opt4_tr);
  if (want_opt5)
    opt5_postupd = sj_install_opt5_postupdate();
#ifdef STARVEJIT_HAS_JIT_FRAME_BUDGET
  if (want_opt6)
    opt6_jit_reset = sj_install_opt6_jit_frame_reset();
#else
  (void)opt6_jit_reset;
#endif

  sj_opt_seal_island();

  if (g_opt_log) {
    char pace_buf[48];
    if (!want_opt3)
      snprintf(pace_buf, sizeof(pace_buf), "OFF");
    else if (opt3_pace)
      snprintf(pace_buf, sizeof(pace_buf), "%.1fms%s",
               g_client_net_budget_ms, opt3_phys_defer ? "+PhysDefer" : "");
    else
      snprintf(pace_buf, sizeof(pace_buf), "SKIP");

    g_opt_log("Client engine opts: Bullet(adj=%s,defer=%s,phys=%s) VisOpt=%s "
              "NetPace=%s Mat4(mul=%s,tr=%s) PostUpd=%s JitReset=%s",
              !want_opt1 ? "OFF" : (opt1_adj     ? "ON" : "SKIP"),
              !want_opt1 ? "OFF" : (opt1_defer   ? "ON" : "SKIP"),
              !want_opt1 ? "OFF" : (opt1_phys    ? "ON" : "SKIP"),
              !want_opt2 ? "OFF" : (opt2_vis     ? "ON" : "SKIP"),
              pace_buf,
              !want_opt4 ? "OFF" : (opt4_mul     ? "ON" : "SKIP"),
              !want_opt4 ? "OFF" : (opt4_tr      ? "ON" : "SKIP"),
              !want_opt5 ? "OFF" : (opt5_postupd ? "ON" : "SKIP"),
              !want_opt6 ? "OFF" : (opt6_jit_reset ? "ON" : "SKIP"));
  }
}

#endif /* !SJ_BULLET_ADJ_UNIT_TEST */
