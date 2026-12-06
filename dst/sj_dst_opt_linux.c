/*
** StarveJIT Linux x86-64 DST Dedicated Server C++ Engine Optimizations
** (Build 765779 — PIE ELF64)
**
** Verified optimizations implemented here:
**   1. Dead headless server render-culling QuadTree bypass
**   2. Matrix4x4::Multiply unaligned SSE2 vectorization (aliasing-safe)
**   3. ContactProcessedCallback 2-instruction collision-flag fast path
**   4. PostUpdateComponents noop-first + O(1) filter hash-set lookup
**   5. Bullet btHashedOverlappingPairCache O(degree) per-proxy adjacency
**      index + btDbvtBroadphase::m_deferedcollide = 1
**   6. SpatialHash::UpdatePosition same-cell O(1) cache (with lifecycle
**      invalidation on FlushPendingEntities and ~cEntityManager)
**   7. GetEntityByGUID profiler-free safeguarded interpolation search
**   8. Server 64-slot UpdateReplicaVisibilityMask lazy connected-slots fix
**   9. Server ReplicaManager3 per-tick AutoConstructByQuery pacing
**
** Every hook verifies exact Build-765779 prologue bytes or vtable slots
** before patching. Zero network protocol changes. Zero Lua edits.
*/

#define _GNU_SOURCE
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xmmintrin.h>

#include "sj_dst_opt_linux.h"

#ifdef STARVEJIT_OPT_UNIT_TEST
#define SJ_OPT_API
#else
#define SJ_OPT_API static
#endif

/* =========================================================================
** Build 765779 PIE RVAs (verified against ELF64 Build-ID f8a0fb2c...78b76e)
** ========================================================================= */

/* Opt 1: Headless server render-culling QuadTree */
#define DST_OFF_QT_MARK_DIRTY       0x090810UL
#define DST_OFF_QT_QUERY            0x090990UL
#define DST_OFF_QT_GENERATE         0x0909e0UL
#define DST_OFF_QT_ADD_CHILD        0x090b50UL
#define DST_OFF_QT_REM_CHILD        0x090bb0UL
#define DST_OFF_SCENE_ADD_BASE      0x09a970UL
#define DST_OFF_SCENE_REM_BASE      0x09aaa0UL
#define DST_OFF_SCENE_ADD_COUNTER   0x57fe08UL

/* Opt 2: Matrix4x4::Multiply */
#define DST_OFF_MAT4_MUL            0x05a270UL

/* Opt 3: Bullet ContactProcessedCallback -> cSimulation::OnPhysicsCollision */
#define DST_OFF_CONTACT_CB          0x1bf080UL
#define DST_OFF_ON_PHYS_COLL        0x1a2790UL

/* Opt 4: cEntityManager::PostUpdateComponents & Component::PostUpdate noop */
#define DST_OFF_POSTUPDATE          0x1b5e10UL
#define DST_OFF_COMP_NOOP_PU        0x06e990UL

/* Opt 5: Bullet btHashedOverlappingPairCache & btDbvtBroadphase */
#define DST_OFF_BT_PAIRCACHE_VTBL   0x51c730UL
#define DST_OFF_BT_DTOR             0x396d90UL
#define DST_OFF_BT_DEL_DTOR         0x396e20UL
#define DST_OFF_BT_ADD_PAIR         0x397500UL
#define DST_OFF_BT_REM_PAIR         0x396a70UL
#define DST_OFF_BT_REM_PROXY        0x396970UL
#define DST_OFF_BT_CLEAN_PROXY      0x3968f0UL
#define DST_OFF_BT_FIND_PAIR        0x3969c0UL
#define DST_OFF_BT_CLEAN_PAIR       0x3968a0UL
#define DST_OFF_BT_G_OVERLAP_CNT    0x5e6978UL
#define DST_OFF_BT_DBVT_CTOR_IMM    0x39473dUL
#define DST_OFF_BT_DBVT_CTOR_MOV    0x394750UL
#define DST_OFF_BT_DBVT_RSET_IMM    0x3923d6UL
#define DST_OFF_BT_DBVT_RSET_MOV    0x3923e6UL

/* Opt 6: SpatialHash::UpdatePosition & entity lifecycle */
#define DST_OFF_SH_UPDATE_POS       0x1b9380UL
#define DST_OFF_EM_FLUSH_PENDING    0x1b9790UL
#define DST_OFF_EM_VTBL             0x51a070UL
#define DST_OFF_EM_DTOR             0x1b4450UL
#define DST_OFF_EM_DEL_DTOR         0x1b47d0UL

/* Opt 7: cEntityManager::GetEntityByGUID */
#define DST_OFF_GET_ENT_BY_GUID     0x1b2310UL

/* Opt 8: ReplicaManager 64-slot visibility & slot maps */
#define DST_OFF_RM_REM_ALL          0x27dc10UL
#define DST_OFF_RM_UPDATE_VIS       0x27dc80UL
#define DST_OFF_RM_RESET_SLOTS      0x27e680UL
#define DST_OFF_RM_VTBL             0x520568UL
#define DST_OFF_RM_DTOR             0x27e530UL
#define DST_OFF_RM_DEL_DTOR         0x27e5d0UL
#define DST_OFF_OL_INSERT           0x26f190UL
#define DST_OFF_OL_REMOVE_KEY       0x27db60UL
#define DST_OFF_OL_CLEAR            0x27e480UL
#define DST_OFF_OP_NEW_ARR          0x3240f0UL
#define DST_OFF_NM_GLOBAL_PTR       0x57dda8UL
#define DST_OFF_NM_FIND_CLIENT      0x202ea0UL

/* Opt 9: Server ReplicaManager3 AutoConstructByQuery pacing */
#define DST_OFF_QUERY_REP_LIST      0x26f4c0UL
#define DST_OFF_NETENT_QCONSTR      0x24b460UL

/* =========================================================================
** Shared state & detour / patch infrastructure
** ========================================================================= */

static uintptr_t g_opt_pie = 0;
static uint8_t *g_opt_tramp = NULL;
static size_t g_opt_tramp_used = 0;
static size_t g_opt_tramp_cap = 0;

static int env_enabled_default_on(const char *name)
{
  const char *v = getenv(name);
  if (!v || !v[0]) return 1;
  return strcmp(v, "0") != 0;
}

static int env_int_default(const char *name, int def_val)
{
  const char *v = getenv(name);
  char *endp = NULL;
  long parsed;
  if (!v || !v[0]) return def_val;
  parsed = strtol(v, &endp, 10);
  if (endp == v || parsed < 0) return def_val;
  if (parsed > 1000000L) parsed = 1000000L;
  return (int)parsed;
}

static uint8_t *opt_alloc_near_trampoline(uintptr_t near_addr, size_t sz)
{
  long pagesz = sysconf(_SC_PAGESIZE);
  uintptr_t step = 0x200000UL;
  uintptr_t max_off = 0x60000000UL;
  uintptr_t off;
  size_t map_sz = (sz + (size_t)pagesz - 1) & ~((size_t)pagesz - 1);

  for (off = step; off <= max_off; off += step) {
    uintptr_t candidates[2];
    int n = 0, k;
    candidates[n++] = (near_addr + off) & ~((uintptr_t)pagesz - 1);
    if (near_addr > off + 0x100000UL)
      candidates[n++] = (near_addr - off) & ~((uintptr_t)pagesz - 1);

    for (k = 0; k < n; k++) {
      void *mem = mmap((void *)candidates[k], map_sz,
                       PROT_READ | PROT_WRITE | PROT_EXEC,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
      if (mem == MAP_FAILED) continue;
      intptr_t diff = (intptr_t)((uintptr_t)mem - near_addr);
      if (diff >= -0x70000000L && diff <= 0x70000000L) {
        g_opt_tramp_cap = map_sz;
        g_opt_tramp_used = 0;
        return (uint8_t *)mem;
      }
      munmap(mem, map_sz);
    }
  }
  return NULL;
}

static uint8_t *opt_tramp_alloc(size_t n)
{
  size_t aligned = (n + 15u) & ~(size_t)15u;
  if (!g_opt_tramp || g_opt_tramp_used + aligned > g_opt_tramp_cap)
    return NULL;
  uint8_t *p = g_opt_tramp + g_opt_tramp_used;
  g_opt_tramp_used += aligned;
  return p;
}

static int opt_verify_bytes(uintptr_t rva, const uint8_t *expected, size_t len,
                            const char *name)
{
  const uint8_t *site = (const uint8_t *)(g_opt_pie + rva);
  if (memcmp(site, expected, len) != 0) {
    fprintf(stderr,
            "[StarveJIT] Engine opt skipped (%s @ 0x%lx): prologue mismatch\n",
            name, (unsigned long)rva);
    return 0;
  }
  return 1;
}

static int opt_install_dropin(uintptr_t rva, const uint8_t *expected,
                              size_t expected_len, void *hook_fn,
                              const char *name)
{
  long pagesz = sysconf(_SC_PAGESIZE);
  uint8_t *site = (uint8_t *)(g_opt_pie + rva);
  uintptr_t pstart, pend;
  uint8_t *stub;
  uintptr_t target = (uintptr_t)hook_fn;
  intptr_t rel;
  int32_t rel32;

  if (expected_len < 9 ||
      expected[0] != 0xf3 || expected[1] != 0x0f ||
      expected[2] != 0x1e || expected[3] != 0xfa)
    return 0;
  if (!opt_verify_bytes(rva, expected, expected_len, name))
    return 0;

  stub = opt_tramp_alloc(16);
  if (!stub) return 0;

  rel = (intptr_t)(stub - (site + 9));
  if (rel < INT32_MIN || rel > INT32_MAX) return 0;
  rel32 = (int32_t)rel;

  /* Trampoline stub: jmp qword ptr [rip+0]; <uint64_t target>; nop; nop */
  stub[0] = 0xff;
  stub[1] = 0x25;
  stub[2] = 0x00;
  stub[3] = 0x00;
  stub[4] = 0x00;
  stub[5] = 0x00;
  memcpy(stub + 6, &target, sizeof(target));
  stub[14] = 0x90;
  stub[15] = 0x90;

  pstart = ((uintptr_t)site) & ~((uintptr_t)pagesz - 1);
  pend = (((uintptr_t)site + 16) + (uintptr_t)pagesz - 1) & ~((uintptr_t)pagesz - 1);
  if (mprotect((void *)pstart, pend - pstart,
               PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
    return 0;

  /* Preserve endbr64 at site[0..3]; patch jmp rel32 at site[4..8]. */
  site[4] = 0xe9;
  memcpy(site + 5, &rel32, sizeof(rel32));

  __builtin___clear_cache((char *)site, (char *)(site + 16));
  mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_EXEC);
  return 1;
}

static int opt_install_callorig(uintptr_t rva, const uint8_t *expected,
                                size_t stolen_len, void *hook_fn,
                                void **out_orig_fn, const char *name)
{
  long pagesz = sysconf(_SC_PAGESIZE);
  uint8_t *site = (uint8_t *)(g_opt_pie + rva);
  uintptr_t pstart, pend;
  uint8_t *hook_stub, *orig_stub;
  uintptr_t target = (uintptr_t)hook_fn;
  intptr_t rel_hook, rel_back;
  int32_t rel32_hook, rel32_back;
  size_t k;

  if (stolen_len < 5 || stolen_len > 16) return 0;
  if (expected[0] != 0xf3 || expected[1] != 0x0f ||
      expected[2] != 0x1e || expected[3] != 0xfa)
    return 0;
  if (!opt_verify_bytes(rva, expected, 4 + stolen_len, name))
    return 0;

  hook_stub = opt_tramp_alloc(16);
  orig_stub = opt_tramp_alloc(32);
  if (!hook_stub || !orig_stub) return 0;

  rel_hook = (intptr_t)(hook_stub - (site + 9));
  /* orig_stub layout: [0..3] endbr64, [4..4+stolen_len-1] stolen bytes,
     [4+stolen_len..8+stolen_len] jmp rel32 back to site + 4 + stolen_len */
  rel_back = (intptr_t)((site + 4 + stolen_len) - (orig_stub + 4 + stolen_len + 5));
  if (rel_hook < INT32_MIN || rel_hook > INT32_MAX ||
      rel_back < INT32_MIN || rel_back > INT32_MAX)
    return 0;

  rel32_hook = (int32_t)rel_hook;
  rel32_back = (int32_t)rel_back;

  /* Indirect jump stub to C hook */
  hook_stub[0] = 0xff;
  hook_stub[1] = 0x25;
  hook_stub[2] = 0x00;
  hook_stub[3] = 0x00;
  hook_stub[4] = 0x00;
  hook_stub[5] = 0x00;
  memcpy(hook_stub + 6, &target, sizeof(target));
  hook_stub[14] = 0x90;
  hook_stub[15] = 0x90;

  /* Call-original stub (IBT-safe with leading endbr64) */
  memset(orig_stub, 0x90, 32);
  orig_stub[0] = 0xf3;
  orig_stub[1] = 0x0f;
  orig_stub[2] = 0x1e;
  orig_stub[3] = 0xfa;
  memcpy(orig_stub + 4, expected + 4, stolen_len);
  orig_stub[4 + stolen_len] = 0xe9;
  memcpy(orig_stub + 4 + stolen_len + 1, &rel32_back, sizeof(rel32_back));

  *out_orig_fn = (void *)orig_stub;

  pstart = ((uintptr_t)site) & ~((uintptr_t)pagesz - 1);
  pend = (((uintptr_t)site + 4 + stolen_len) + (uintptr_t)pagesz - 1) & ~((uintptr_t)pagesz - 1);
  if (mprotect((void *)pstart, pend - pstart,
               PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
    return 0;

  site[4] = 0xe9;
  memcpy(site + 5, &rel32_hook, sizeof(rel32_hook));
  for (k = 9; k < 4 + stolen_len; k++)
    site[k] = 0x90;

  __builtin___clear_cache((char *)site, (char *)(site + 4 + stolen_len));
  mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_EXEC);
  return 1;
}

static int opt_verify_vtable_slot(uintptr_t slot_rva, uintptr_t expected_fn_rva,
                                  const char *name)
{
  void *const *slot = (void *const *)(g_opt_pie + slot_rva);
  void *expected = (void *)(g_opt_pie + expected_fn_rva);
  if (*slot != expected) {
    fprintf(stderr,
            "[StarveJIT] Engine opt skipped (%s vtable @ 0x%lx): slot mismatch\n",
            name, (unsigned long)slot_rva);
    return 0;
  }
  return 1;
}

static int opt_patch_vtable_slot(uintptr_t slot_rva, uintptr_t expected_fn_rva,
                                 void *new_fn, void **out_old_fn,
                                 const char *name)
{
  long pagesz = sysconf(_SC_PAGESIZE);
  void **slot = (void **)(g_opt_pie + slot_rva);
  uintptr_t pstart, pend;

  if (!opt_verify_vtable_slot(slot_rva, expected_fn_rva, name))
    return 0;

  pstart = ((uintptr_t)slot) & ~((uintptr_t)pagesz - 1);
  pend = (((uintptr_t)slot + sizeof(void *)) + (uintptr_t)pagesz - 1) & ~((uintptr_t)pagesz - 1);
  if (mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_WRITE) != 0)
    return 0;

  if (out_old_fn) *out_old_fn = *slot;
  *slot = new_fn;

  mprotect((void *)pstart, pend - pstart, PROT_READ);
  return 1;
}

static int opt_patch_code_byte(uintptr_t rva, uint8_t expected_old,
                               uint8_t new_byte)
{
  long pagesz = sysconf(_SC_PAGESIZE);
  uint8_t *site = (uint8_t *)(g_opt_pie + rva);
  uintptr_t pstart, pend;

  if (*site != expected_old) return 0;

  pstart = ((uintptr_t)site) & ~((uintptr_t)pagesz - 1);
  pend = (((uintptr_t)site + 1) + (uintptr_t)pagesz - 1) & ~((uintptr_t)pagesz - 1);
  if (mprotect((void *)pstart, pend - pstart,
               PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
    return 0;

  *site = new_byte;
  __builtin___clear_cache((char *)site, (char *)(site + 1));
  mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_EXEC);
  return 1;
}

/* =========================================================================
** Opt 1: Dead Headless Server Render-Culling QuadTree Bypass
** ========================================================================= */

static void sj_qt_noop(void)
{
}

static uint8_t sj_qt_add_child(void *scene, void *child, uint8_t arg3)
{
  typedef uint8_t (*scene_add_base_fn)(void *, void *, uint8_t);
  uint8_t ok;
  *(uint32_t *)(g_opt_pie + DST_OFF_SCENE_ADD_COUNTER) += 1u;
  ok = ((scene_add_base_fn)(g_opt_pie + DST_OFF_SCENE_ADD_BASE))(scene, child, arg3);
  if (ok) {
    /* Preserve GetWorldMatrix (0x99bd0) fast-path invariant:
       child->qt_node (+0x90) != NULL and child->dirty (+0xc0) = 1. */
    *(void **)((uint8_t *)child + 0x90) = *(void **)((uint8_t *)scene + 0xc8);
    *((uint8_t *)child + 0xc0) = 1;
  }
  return ok;
}

static uint8_t sj_qt_remove_child(void *scene, void *child)
{
  typedef uint8_t (*scene_rem_base_fn)(void *, void *);
  uint8_t ok = ((scene_rem_base_fn)(g_opt_pie + DST_OFF_SCENE_REM_BASE))(scene, child);
  if (ok) {
    *(void **)((uint8_t *)child + 0x90) = NULL;
  }
  return ok;
}

static int install_opt_quadtree(void)
{
  static const uint8_t p_dirty[12]  = { 0xf3,0x0f,0x1e,0xfa, 0x48,0x83,0xec,0x18, 0x48,0x83,0xbe,0x90 };
  static const uint8_t p_query[12]  = { 0xf3,0x0f,0x1e,0xfa, 0x41,0x56,0x4d,0x89, 0xc6,0x41,0x55,0x49 };
  static const uint8_t p_gen[12]    = { 0xf3,0x0f,0x1e,0xfa, 0x41,0x56,0xb9,0x08, 0x00,0x00,0x00,0x41 };
  static const uint8_t p_add[12]    = { 0xf3,0x0f,0x1e,0xfa, 0x55,0x0f,0xb6,0xd2, 0x48,0x89,0xf5,0x53 };
  static const uint8_t p_rem[12]    = { 0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x55,0x48, 0x89,0xfd,0x53,0x48 };

  /* Atomic verification of all 5 entrypoints before patching any. */
  if (!opt_verify_bytes(DST_OFF_QT_MARK_DIRTY, p_dirty, sizeof(p_dirty), "qt_mark_dirty") ||
      !opt_verify_bytes(DST_OFF_QT_QUERY, p_query, sizeof(p_query), "qt_query") ||
      !opt_verify_bytes(DST_OFF_QT_GENERATE, p_gen, sizeof(p_gen), "qt_generate") ||
      !opt_verify_bytes(DST_OFF_QT_ADD_CHILD, p_add, sizeof(p_add), "qt_add_child") ||
      !opt_verify_bytes(DST_OFF_QT_REM_CHILD, p_rem, sizeof(p_rem), "qt_rem_child"))
    return 0;

  return opt_install_dropin(DST_OFF_QT_MARK_DIRTY, p_dirty, sizeof(p_dirty), (void *)sj_qt_noop, "qt_mark_dirty") &&
         opt_install_dropin(DST_OFF_QT_QUERY, p_query, sizeof(p_query), (void *)sj_qt_noop, "qt_query") &&
         opt_install_dropin(DST_OFF_QT_GENERATE, p_gen, sizeof(p_gen), (void *)sj_qt_noop, "qt_generate") &&
         opt_install_dropin(DST_OFF_QT_ADD_CHILD, p_add, sizeof(p_add), (void *)sj_qt_add_child, "qt_add_child") &&
         opt_install_dropin(DST_OFF_QT_REM_CHILD, p_rem, sizeof(p_rem), (void *)sj_qt_remove_child, "qt_rem_child");
}

/* =========================================================================
** Opt 2: Matrix4x4::Multiply Unaligned SSE2 Vectorization
** ========================================================================= */

SJ_OPT_API float *sj_mat4_mul(float *out, const float *a, const float *b)
{
  /* Row-major 4x4 multiply: out[i][j] = sum_k a[i][k] * b[k][j].
     All inputs are loaded with unaligned SSE2 loads and all 4 output rows
     are computed in registers before storing, guaranteeing 100% safety for
     out == a, out == b, out == a == b, and 4-byte-aligned callers. */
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

static int install_opt_mat4(void)
{
  static const uint8_t p_mat4[12] = { 0xf3,0x0f,0x1e,0xfa, 0xf3,0x0f,0x10,0x66, 0x30,0xf3,0x44,0x0f };
  return opt_install_dropin(DST_OFF_MAT4_MUL, p_mat4, sizeof(p_mat4),
                            (void *)sj_mat4_mul, "mat4_mul");
}

/* =========================================================================
** Opt 3: ContactProcessedCallback Bit-Flag Fast Path
** ========================================================================= */

static uint8_t sj_contact_processed_cb(uint8_t *cp, uint8_t *body0, uint8_t *body1)
{
  typedef void (*on_phys_coll_fn)(void *sim, void *e0, void *e1,
                                  const float *posB, const float *posA,
                                  const float *normB, int32_t lifeTime);
  uint8_t *e0 = *(uint8_t **)(body0 + 0x108);
  uint8_t *e1 = *(uint8_t **)(body1 + 0x108);
  uint32_t f0, f1;
  void *sim;
  float posB[3], posA[3], normB[3];
  int32_t lifeTime;

  if (!e0 || !e1) return 0;

  /* PhysicsComponent::SetCollisionCallback (0x128e70) keeps bit 0x8
     (CF_CUSTOM_MATERIAL_CALLBACK) at btCollisionObject+0xe0 in exact sync
     with PhysicsComponent::m_hasCollisionCallback (+0xb6). */
  f0 = *(const uint32_t *)(body0 + 0xe0);
  f1 = *(const uint32_t *)(body1 + 0xe0);
  if (!((f0 | f1) & 0x8u)) return 0;

  sim = (f0 & 0x8u) ? *(void **)(e0 + 0xc8) : *(void **)(e1 + 0xc8);
  if (!sim) return 0;

  memcpy(posB, cp + 0x30, sizeof(posB));
  memcpy(posA, cp + 0x20, sizeof(posA));
  memcpy(normB, cp + 0x40, sizeof(normB));
  lifeTime = *(const int32_t *)(cp + 0x98);

  ((on_phys_coll_fn)(g_opt_pie + DST_OFF_ON_PHYS_COLL))(
      sim, e0, e1, posB, posA, normB, lifeTime);
  return 0;
}

static int install_opt_contact(void)
{
  static const uint8_t p_cb[12] = { 0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56, 0x41,0x55,0x41,0x54 };
  return opt_install_dropin(DST_OFF_CONTACT_CB, p_cb, sizeof(p_cb),
                            (void *)sj_contact_processed_cb, "contact_cb");
}

/* =========================================================================
** Opt 4: PostUpdateComponents O(WorldComponents * NewlySpawned) -> O(Active)
** ========================================================================= */

typedef struct SjPtrVec {
  void **begin;
  void **end;
} SjPtrVec;

static inline size_t sj_ptr_hash_idx(uintptr_t ptr, size_t mask)
{
  uint64_t h = (uint64_t)ptr * 11400714819323198485ULL;
  h ^= h >> 32;
  return (size_t)h & mask;
}

static void sj_postupdate_build_filter(const SjPtrVec *filter,
                                       uintptr_t *stack_buf, size_t stack_cap,
                                       uintptr_t **out_ht, size_t *out_mask,
                                       int *out_heap, int *out_has_null,
                                       void ***out_fbegin, void ***out_fend,
                                       size_t *out_cnt)
{
  void **fb = filter->begin;
  void **fe = filter->end;
  size_t n = (fe > fb) ? (size_t)(fe - fb) : 0;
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

  size_t cap = 16;
  while (cap < n * 2) cap <<= 1;

  uintptr_t *ht;
  if (cap <= stack_cap) {
    if (*out_heap) {
      free(*out_ht);
      *out_heap = 0;
    }
    ht = stack_buf;
    memset(ht, 0, cap * sizeof(uintptr_t));
  } else {
    if (*out_heap) free(*out_ht);
    ht = (uintptr_t *)calloc(cap, sizeof(uintptr_t));
    if (!ht) {
      *out_ht = NULL;
      *out_mask = 0;
      *out_heap = 0;
      return;
    }
    *out_heap = 1;
  }

  size_t mask = cap - 1;
  size_t i;
  for (i = 0; i < n; i++) {
    uintptr_t k = (uintptr_t)fb[i];
    if (k == 0) {
      *out_has_null = 1;
      continue;
    }
    size_t idx = sj_ptr_hash_idx(k, mask);
    while (ht[idx] != 0 && ht[idx] != k)
      idx = (idx + 1) & mask;
    ht[idx] = k;
  }

  *out_ht = ht;
  *out_mask = mask;
}

static void sj_post_update_components(void *mgr, const SjPtrVec *filter)
{
  typedef void (*post_update_fn)(void *comp);
  uint8_t *m = (uint8_t *)mgr;
  void *noop_fn = (void *)(g_opt_pie + DST_OFF_COMP_NOOP_PU);
  void **pool_it;

  m[0x220] = 0;

  pool_it = *(void ***)(m + 0x78);
  if (pool_it == *(void ***)(m + 0x80)) {
    m[0x220] = 1;
    return;
  }

  uintptr_t stack_ht[4096];
  uintptr_t *ht = NULL;
  size_t ht_mask = 0;
  int ht_heap = 0;
  int has_null = 0;
  void **fbegin = NULL;
  void **fend = NULL;
  size_t fcnt = 0;

  if (filter) {
    sj_postupdate_build_filter(filter, stack_ht, 4096,
                               &ht, &ht_mask, &ht_heap, &has_null,
                               &fbegin, &fend, &fcnt);
    if (fcnt == 0) {
      m[0x220] = 1;
      return;
    }
  }

  for (; pool_it != *(void ***)(m + 0x80); pool_it++) {
    uint8_t *pool = (uint8_t *)(*pool_it);
    void **it, **end;
    if (pool[0x40] != 0) {
      it = *(void ***)(pool + 0x20);
      end = *(void ***)(pool + 0x28);
    } else {
      it = *(void ***)(pool + 0x08);
      end = *(void ***)(pool + 0x10);
    }

    for (; it != end; it++) {
      uint8_t *comp = (uint8_t *)(*it);
      void *const *vtbl = *(void *const *const *)comp;
      void *fn = vtbl[5]; /* +0x28: Component::PostUpdate */

      /* Check noop Component::PostUpdate FIRST: skips 80%+ of components
         without touching the filter hash table at all. */
      if (fn == noop_fn) continue;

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
            size_t idx = sj_ptr_hash_idx(ent, ht_mask);
            while (ht[idx] != 0) {
              if (ht[idx] == ent) {
                found = 1;
                break;
              }
              idx = (idx + 1) & ht_mask;
            }
          }
        } else {
          /* OOM fallback: linear scan */
          void **p;
          for (p = fbegin; p != fend; p++) {
            if ((uintptr_t)(*p) == ent) {
              found = 1;
              break;
            }
          }
        }
        if (!found) continue;
      }

      ((post_update_fn)fn)(comp);

      /* Guard against hypothetical filter vector mutation inside PostUpdate. */
      if (filter && (filter->begin != fbegin || filter->end != fend)) {
        sj_postupdate_build_filter(filter, stack_ht, 4096,
                                   &ht, &ht_mask, &ht_heap, &has_null,
                                   &fbegin, &fend, &fcnt);
        if (fcnt == 0) break;
      }
    }
  }

  if (ht_heap) free(ht);
  m[0x220] = 1;
}

static int install_opt_postupdate(void)
{
  static const uint8_t p_pu[12]   = { 0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56, 0x41,0x55,0x41,0x54 };
  static const uint8_t p_noop[5]  = { 0xf3,0x0f,0x1e,0xfa, 0xc3 };
  if (!opt_verify_bytes(DST_OFF_COMP_NOOP_PU, p_noop, sizeof(p_noop), "comp_noop_postupdate"))
    return 0;
  return opt_install_dropin(DST_OFF_POSTUPDATE, p_pu, sizeof(p_pu),
                            (void *)sj_post_update_components, "postupdate_components");
}

/* =========================================================================
** Opt 5: Bullet btHashedOverlappingPairCache O(degree) Adjacency Index
**        + btDbvtBroadphase::m_deferedcollide = 1
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef struct SjBtPairLinks {
  void *p0;
  void *p1;
  int32_t prev0;
  int32_t next0;
  int32_t prev1;
  int32_t next1;
} SjBtPairLinks;

typedef struct SjBtProxySlot {
  uintptr_t key;  /* 0 = empty, 1 = tombstone, else proxy pointer */
  int32_t head;
  int32_t pad;
} SjBtProxySlot;

typedef struct SjBtAdjIndex {
  void *cache;
  SjBtPairLinks *links;
  int32_t links_cap;
  int32_t tracked_count;
  SjBtProxySlot *pmap;
  uint32_t pmap_cap;
  uint32_t pmap_size;
  uint32_t pmap_used;
} SjBtAdjIndex;
#endif

typedef struct BtBroadphasePair {
  void *pProxy0;
  void *pProxy1;
  void *algorithm;
  void *internalInfo1;
} BtBroadphasePair;

static inline uint32_t sj_bt_pmap_hash(uintptr_t key, uint32_t mask)
{
  uint64_t h = (uint64_t)key * 11400714819323198485ULL;
  h ^= h >> 32;
  return (uint32_t)h & mask;
}

static void sj_bt_pmap_rehash(SjBtAdjIndex *adj, uint32_t min_cap)
{
  uint32_t cap = 64;
  while (cap < min_cap) cap <<= 1;

  SjBtProxySlot *n = (SjBtProxySlot *)calloc(cap, sizeof(SjBtProxySlot));
  if (!n) return;

  uint32_t mask = cap - 1;
  if (adj->pmap) {
    uint32_t i;
    for (i = 0; i < adj->pmap_cap; i++) {
      uintptr_t k = adj->pmap[i].key;
      if (k > 1u) {
        uint32_t idx = sj_bt_pmap_hash(k, mask);
        while (n[idx].key != 0) idx = (idx + 1) & mask;
        n[idx].key = k;
        n[idx].head = adj->pmap[i].head;
      }
    }
    free(adj->pmap);
  }
  adj->pmap = n;
  adj->pmap_cap = cap;
  adj->pmap_used = adj->pmap_size;
}

SJ_OPT_API int32_t sj_bt_adj_head(const SjBtAdjIndex *adj, void *proxy)
{
  uintptr_t k = (uintptr_t)proxy;
  uint32_t mask, idx;
  if (!adj->pmap || adj->pmap_size == 0 || k <= 1u) return -1;
  mask = adj->pmap_cap - 1;
  idx = sj_bt_pmap_hash(k, mask);
  for (;;) {
    uintptr_t slot_k = adj->pmap[idx].key;
    if (slot_k == k) return adj->pmap[idx].head;
    if (slot_k == 0) return -1;
    idx = (idx + 1) & mask;
  }
}

SJ_OPT_API int32_t sj_bt_adj_next(const SjBtAdjIndex *adj, int32_t idx,
                                  void *proxy)
{
  const SjBtPairLinks *ln = &adj->links[idx];
  return (ln->p0 == proxy) ? ln->next0 : ln->next1;
}

static void sj_bt_pmap_set(SjBtAdjIndex *adj, void *proxy, int32_t head)
{
  uintptr_t k = (uintptr_t)proxy;
  uint32_t mask, idx;
  SjBtProxySlot *first_tomb = NULL;

  if (k <= 1u) return;
  if (!adj->pmap || (adj->pmap_used + 1u) * 10u >= adj->pmap_cap * 7u) {
    uint32_t want = adj->pmap_size * 2u + 64u;
    sj_bt_pmap_rehash(adj, want);
    if (!adj->pmap) return;
  }

  mask = adj->pmap_cap - 1;
  idx = sj_bt_pmap_hash(k, mask);
  for (;;) {
    SjBtProxySlot *slot = &adj->pmap[idx];
    if (slot->key == k) {
      slot->head = head;
      return;
    }
    if (slot->key == 1u) {
      if (!first_tomb) first_tomb = slot;
    } else if (slot->key == 0) {
      if (first_tomb) {
        first_tomb->key = k;
        first_tomb->head = head;
        adj->pmap_size++;
      } else {
        slot->key = k;
        slot->head = head;
        adj->pmap_size++;
        adj->pmap_used++;
      }
      return;
    }
    idx = (idx + 1) & mask;
  }
}

static void sj_bt_pmap_del(SjBtAdjIndex *adj, void *proxy)
{
  uintptr_t k = (uintptr_t)proxy;
  uint32_t mask, idx;
  if (!adj->pmap || adj->pmap_size == 0 || k <= 1u) return;
  mask = adj->pmap_cap - 1;
  idx = sj_bt_pmap_hash(k, mask);
  for (;;) {
    SjBtProxySlot *slot = &adj->pmap[idx];
    if (slot->key == k) {
      slot->key = 1u;
      slot->head = -1;
      adj->pmap_size--;
      return;
    }
    if (slot->key == 0) return;
    idx = (idx + 1) & mask;
  }
}

SJ_OPT_API void sj_bt_adj_init(SjBtAdjIndex *adj, void *cache)
{
  memset(adj, 0, sizeof(*adj));
  adj->cache = cache;
}

SJ_OPT_API void sj_bt_adj_free(SjBtAdjIndex *adj)
{
  free(adj->links);
  free(adj->pmap);
  memset(adj, 0, sizeof(*adj));
}

static void sj_bt_adj_ensure_cap(SjBtAdjIndex *adj, int32_t need)
{
  if (need <= adj->links_cap) return;
  int32_t cap = adj->links_cap ? adj->links_cap : 256;
  while (cap < need) cap *= 2;
  SjBtPairLinks *nl = (SjBtPairLinks *)realloc(
      adj->links, (size_t)cap * sizeof(SjBtPairLinks));
  if (!nl) return;
  adj->links = nl;
  adj->links_cap = cap;
}

static inline void sj_bt_set_prev(SjBtAdjIndex *adj, int32_t node, void *p,
                                  int32_t val)
{
  if (adj->links[node].p0 == p) adj->links[node].prev0 = val;
  else adj->links[node].prev1 = val;
}

static inline void sj_bt_set_next(SjBtAdjIndex *adj, int32_t node, void *p,
                                  int32_t val)
{
  if (adj->links[node].p0 == p) adj->links[node].next0 = val;
  else adj->links[node].next1 = val;
}

static void sj_bt_link_side(SjBtAdjIndex *adj, int32_t idx, void *p, int side)
{
  int32_t old_head = sj_bt_adj_head(adj, p);
  if (side == 0) {
    adj->links[idx].prev0 = -1;
    adj->links[idx].next0 = old_head;
  } else {
    adj->links[idx].prev1 = -1;
    adj->links[idx].next1 = old_head;
  }
  if (old_head != -1)
    sj_bt_set_prev(adj, old_head, p, idx);
  sj_bt_pmap_set(adj, p, idx);
}

static void sj_bt_unlink_side(SjBtAdjIndex *adj, int32_t idx, void *p, int side)
{
  int32_t prev = (side == 0) ? adj->links[idx].prev0 : adj->links[idx].prev1;
  int32_t next = (side == 0) ? adj->links[idx].next0 : adj->links[idx].next1;
  if (prev != -1) {
    sj_bt_set_next(adj, prev, p, next);
  } else {
    if (next != -1) sj_bt_pmap_set(adj, p, next);
    else sj_bt_pmap_del(adj, p);
  }
  if (next != -1)
    sj_bt_set_prev(adj, next, p, prev);
}

SJ_OPT_API void sj_bt_adj_on_add(SjBtAdjIndex *adj, int32_t idx,
                                 void *p0, void *p1)
{
  sj_bt_adj_ensure_cap(adj, idx + 1);
  if (idx >= adj->links_cap) return;
  adj->links[idx].p0 = p0;
  adj->links[idx].p1 = p1;
  adj->links[idx].prev0 = -1;
  adj->links[idx].next0 = -1;
  adj->links[idx].prev1 = -1;
  adj->links[idx].next1 = -1;
  sj_bt_link_side(adj, idx, p0, 0);
  if (p1 != p0)
    sj_bt_link_side(adj, idx, p1, 1);
  adj->tracked_count = idx + 1;
}

SJ_OPT_API void sj_bt_adj_on_remove(SjBtAdjIndex *adj, int32_t idx,
                                    int32_t last_idx)
{
  void *p0 = adj->links[idx].p0;
  void *p1 = adj->links[idx].p1;

  /* Step 1: unlink removed slot idx from both proxies' lists. */
  sj_bt_unlink_side(adj, idx, p0, 0);
  if (p1 != p0)
    sj_bt_unlink_side(adj, idx, p1, 1);

  /* Step 2: Bullet swap-with-last relocated last_idx -> idx. */
  if (idx != last_idx) {
    SjBtPairLinks moved = adj->links[last_idx];
    adj->links[idx] = moved;

    if (moved.prev0 != -1) sj_bt_set_next(adj, moved.prev0, moved.p0, idx);
    else sj_bt_pmap_set(adj, moved.p0, idx);
    if (moved.next0 != -1) sj_bt_set_prev(adj, moved.next0, moved.p0, idx);

    if (moved.p1 != moved.p0) {
      if (moved.prev1 != -1) sj_bt_set_next(adj, moved.prev1, moved.p1, idx);
      else sj_bt_pmap_set(adj, moved.p1, idx);
      if (moved.next1 != -1) sj_bt_set_prev(adj, moved.next1, moved.p1, idx);
    }
  }

  adj->tracked_count = last_idx;
}

/* Registry of live btHashedOverlappingPairCache instances (DST typically has 1-2). */
#define SJ_BT_MAX_CACHES 8
static SjBtAdjIndex g_bt_adjs[SJ_BT_MAX_CACHES];

typedef void (*bt_dtor_fn)(void *self);
typedef BtBroadphasePair *(*bt_add_pair_fn)(void *self, void *p0, void *p1);
typedef void *(*bt_rem_pair_fn)(void *self, void *p0, void *p1, void *disp);
typedef void (*bt_rem_proxy_fn)(void *self, void *proxy, void *disp);
typedef void (*bt_clean_proxy_fn)(void *self, void *proxy, void *disp);
typedef BtBroadphasePair *(*bt_find_pair_fn)(void *self, void *p0, void *p1);
typedef void (*bt_clean_pair_fn)(void *self, BtBroadphasePair *pair, void *disp);

static bt_dtor_fn        g_orig_bt_dtor        = NULL;
static bt_dtor_fn        g_orig_bt_del_dtor    = NULL;
static bt_add_pair_fn    g_orig_bt_add_pair    = NULL;
static bt_rem_pair_fn    g_orig_bt_rem_pair    = NULL;
static bt_rem_proxy_fn   g_orig_bt_rem_proxy   = NULL;
static bt_clean_proxy_fn g_orig_bt_clean_proxy = NULL;

static void sj_bt_adj_rebuild(SjBtAdjIndex *adj, void *cache)
{
  int32_t sz = *(const int32_t *)((const uint8_t *)cache + 0x0c);
  const BtBroadphasePair *pairs = *(const BtBroadphasePair *const *)((const uint8_t *)cache + 0x18);
  int32_t i;

  if (adj->pmap) {
    memset(adj->pmap, 0, adj->pmap_cap * sizeof(SjBtProxySlot));
    adj->pmap_size = 0;
    adj->pmap_used = 0;
  }
  adj->tracked_count = 0;
  if (sz > 0) sj_bt_adj_ensure_cap(adj, sz);
  for (i = 0; i < sz; i++) {
    sj_bt_adj_on_add(adj, i, pairs[i].pProxy0, pairs[i].pProxy1);
  }
}

static SjBtAdjIndex *sj_bt_get_adj(void *cache, int create)
{
  int i, free_slot = -1;
  for (i = 0; i < SJ_BT_MAX_CACHES; i++) {
    if (g_bt_adjs[i].cache == cache) return &g_bt_adjs[i];
    if (g_bt_adjs[i].cache == NULL && free_slot < 0) free_slot = i;
  }
  if (!create || free_slot < 0) return NULL;
  sj_bt_adj_init(&g_bt_adjs[free_slot], cache);
  return &g_bt_adjs[free_slot];
}

static void sj_bt_destroy_adj(void *cache)
{
  SjBtAdjIndex *adj = sj_bt_get_adj(cache, 0);
  if (adj) sj_bt_adj_free(adj);
}

static void sj_bt_dtor_hook(void *cache)
{
  sj_bt_destroy_adj(cache);
  g_orig_bt_dtor(cache);
}

static void sj_bt_del_dtor_hook(void *cache)
{
  sj_bt_destroy_adj(cache);
  g_orig_bt_del_dtor(cache);
}

static BtBroadphasePair *sj_bt_add_pair_hook(void *cache, void *p0, void *p1)
{
  int32_t old_sz = *(const int32_t *)((const uint8_t *)cache + 0x0c);
  BtBroadphasePair *pair = g_orig_bt_add_pair(cache, p0, p1);
  int32_t new_sz = *(const int32_t *)((const uint8_t *)cache + 0x0c);

  if (new_sz != old_sz) {
    SjBtAdjIndex *adj = sj_bt_get_adj(cache, 1);
    if (adj) {
      if (adj->tracked_count == old_sz && new_sz == old_sz + 1 && pair) {
        sj_bt_adj_on_add(adj, old_sz, pair->pProxy0, pair->pProxy1);
      } else {
        sj_bt_adj_rebuild(adj, cache);
      }
    }
  }
  return pair;
}

static void *sj_bt_rem_pair_hook(void *cache, void *p0, void *p1, void *disp)
{
  int32_t old_sz = *(const int32_t *)((const uint8_t *)cache + 0x0c);
  SjBtAdjIndex *adj = sj_bt_get_adj(cache, 0);
  int32_t idx = -1;

  if (old_sz == 0)
    return g_orig_bt_rem_pair(cache, p0, p1, disp);

  if (adj && adj->tracked_count == old_sz) {
    bt_find_pair_fn find_fn = (bt_find_pair_fn)(g_opt_pie + DST_OFF_BT_FIND_PAIR);
    BtBroadphasePair *found = find_fn(cache, p0, p1);
    if (!found)
      return NULL;
    BtBroadphasePair *base = *(BtBroadphasePair **)((uint8_t *)cache + 0x18);
    idx = (int32_t)(found - base);
  }

  void *ret = g_orig_bt_rem_pair(cache, p0, p1, disp);
  int32_t new_sz = *(const int32_t *)((const uint8_t *)cache + 0x0c);

  if (adj && new_sz != old_sz) {
    if (idx >= 0 && adj->tracked_count == old_sz && new_sz == old_sz - 1) {
      sj_bt_adj_on_remove(adj, idx, old_sz - 1);
    } else {
      sj_bt_adj_rebuild(adj, cache);
    }
  }
  return ret;
}

static void sj_bt_rem_proxy_hook(void *cache, void *proxy, void *disp)
{
  int32_t sz = *(const int32_t *)((const uint8_t *)cache + 0x0c);
  if (sz <= 0) return;

  SjBtAdjIndex *adj = sj_bt_get_adj(cache, 1);
  if (!adj) {
    g_orig_bt_rem_proxy(cache, proxy, disp);
    return;
  }
  if (adj->tracked_count != sz)
    sj_bt_adj_rebuild(adj, cache);

  int32_t *g_overlap = (int32_t *)(g_opt_pie + DST_OFF_BT_G_OVERLAP_CNT);
  int32_t idx;
  while ((idx = sj_bt_adj_head(adj, proxy)) != -1) {
    BtBroadphasePair *pairs = *(BtBroadphasePair **)((uint8_t *)cache + 0x18);
    void *p0 = pairs[idx].pProxy0;
    void *p1 = pairs[idx].pProxy1;
    int32_t prev_sz = *(const int32_t *)((const uint8_t *)cache + 0x0c);

    sj_bt_rem_pair_hook(cache, p0, p1, disp);
    *g_overlap -= 1;

    if (*(const int32_t *)((const uint8_t *)cache + 0x0c) >= prev_sz) {
      /* Defensive fallback: never spin if pair cache was mutated unexpectedly. */
      sj_bt_adj_rebuild(adj, cache);
      g_orig_bt_rem_proxy(cache, proxy, disp);
      sj_bt_adj_rebuild(adj, cache);
      return;
    }
  }
}

static void sj_bt_clean_proxy_hook(void *cache, void *proxy, void *disp)
{
  int32_t sz = *(const int32_t *)((const uint8_t *)cache + 0x0c);
  if (sz <= 0) return;

  SjBtAdjIndex *adj = sj_bt_get_adj(cache, 1);
  if (!adj) {
    g_orig_bt_clean_proxy(cache, proxy, disp);
    return;
  }
  if (adj->tracked_count != sz)
    sj_bt_adj_rebuild(adj, cache);

  bt_clean_pair_fn clean_fn = (bt_clean_pair_fn)(g_opt_pie + DST_OFF_BT_CLEAN_PAIR);
  BtBroadphasePair *pairs = *(BtBroadphasePair **)((uint8_t *)cache + 0x18);
  int32_t idx = sj_bt_adj_head(adj, proxy);
  while (idx != -1) {
    int32_t next = sj_bt_adj_next(adj, idx, proxy);
    clean_fn(cache, &pairs[idx], disp);
    idx = next;
  }
}

static int install_opt_bullet(int *out_deferred_on)
{
  static const uint8_t p_ctor_imm[16] = {
    0xb8,0x00,0x01,0x00,0x00, 0x48,0x85,0xed, 0x48,0xc7,0x83,0xe8,0x00,0x00,0x00,0x00
  };
  static const uint8_t p_rset_imm[16] = {
    0xb8,0x00,0x01,0x00,0x00, 0x48,0xc7,0x83,0xfc,0x00,0x00,0x00, 0x01,0x00,0x00,0x00
  };
  static const uint8_t p_mov_11d[7] = {
    0x66,0x89,0x83,0x1d,0x01,0x00,0x00
  };

  *out_deferred_on = 0;

  /* Verify all 6 vtable slots atomically before patching any. */
  if (!opt_verify_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + 0x00, DST_OFF_BT_DTOR, "bt_dtor") ||
      !opt_verify_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + 0x08, DST_OFF_BT_DEL_DTOR, "bt_del_dtor") ||
      !opt_verify_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + 0x10, DST_OFF_BT_ADD_PAIR, "bt_add_pair") ||
      !opt_verify_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + 0x18, DST_OFF_BT_REM_PAIR, "bt_rem_pair") ||
      !opt_verify_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + 0x20, DST_OFF_BT_REM_PROXY, "bt_rem_proxy") ||
      !opt_verify_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + 0x50, DST_OFF_BT_CLEAN_PROXY, "bt_clean_proxy"))
    return 0;

  void *old0 = NULL, *old1 = NULL, *old2 = NULL, *old3 = NULL, *old4 = NULL, *old5 = NULL;
  if (!opt_patch_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + 0x00, DST_OFF_BT_DTOR, (void *)sj_bt_dtor_hook, &old0, "bt_dtor") ||
      !opt_patch_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + 0x08, DST_OFF_BT_DEL_DTOR, (void *)sj_bt_del_dtor_hook, &old1, "bt_del_dtor") ||
      !opt_patch_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + 0x10, DST_OFF_BT_ADD_PAIR, (void *)sj_bt_add_pair_hook, &old2, "bt_add_pair") ||
      !opt_patch_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + 0x18, DST_OFF_BT_REM_PAIR, (void *)sj_bt_rem_pair_hook, &old3, "bt_rem_pair") ||
      !opt_patch_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + 0x20, DST_OFF_BT_REM_PROXY, (void *)sj_bt_rem_proxy_hook, &old4, "bt_rem_proxy") ||
      !opt_patch_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + 0x50, DST_OFF_BT_CLEAN_PROXY, (void *)sj_bt_clean_proxy_hook, &old5, "bt_clean_proxy"))
    return 0;

  g_orig_bt_dtor        = (bt_dtor_fn)old0;
  g_orig_bt_del_dtor    = (bt_dtor_fn)old1;
  g_orig_bt_add_pair    = (bt_add_pair_fn)old2;
  g_orig_bt_rem_pair    = (bt_rem_pair_fn)old3;
  g_orig_bt_rem_proxy   = (bt_rem_proxy_fn)old4;
  g_orig_bt_clean_proxy = (bt_clean_proxy_fn)old5;

  /* Enable btDbvtBroadphase::m_deferedcollide = 1 (0x0100 -> 0x0101) in both
     ctor (0x39473d) and resetPool (0x3923d6). Safe because rayTest/aabbTest
     traverse btDbvt directly and never consult pairCache. */
  if (opt_verify_bytes(DST_OFF_BT_DBVT_CTOR_IMM, p_ctor_imm, sizeof(p_ctor_imm), "bt_dbvt_ctor") &&
      opt_verify_bytes(DST_OFF_BT_DBVT_CTOR_MOV, p_mov_11d, sizeof(p_mov_11d), "bt_dbvt_ctor_mov") &&
      opt_verify_bytes(DST_OFF_BT_DBVT_RSET_IMM, p_rset_imm, sizeof(p_rset_imm), "bt_dbvt_reset") &&
      opt_verify_bytes(DST_OFF_BT_DBVT_RSET_MOV, p_mov_11d, sizeof(p_mov_11d), "bt_dbvt_reset_mov")) {
    if (opt_patch_code_byte(DST_OFF_BT_DBVT_CTOR_IMM + 1, 0x00, 0x01) &&
        opt_patch_code_byte(DST_OFF_BT_DBVT_RSET_IMM + 1, 0x00, 0x01)) {
      *out_deferred_on = 1;
    }
  }
  return 1;
}

/* =========================================================================
** Opt 6: SpatialHash::UpdatePosition Same-Cell O(1) Cache
** ========================================================================= */

#define SJ_SH_CACHE_SIZE (1u << 18)  /* 262,144 direct-mapped slots (~6 MB bounded) */
#define SJ_SH_CACHE_MASK (SJ_SH_CACHE_SIZE - 1u)

typedef struct SjShCacheEntry {
  void *sh;
  void *ent;
  int32_t cx;
  int32_t cz;
} SjShCacheEntry;

typedef void (*sh_update_pos_fn)(void *sh, void *ent, const float *pos);
typedef void (*em_flush_fn)(void *mgr, void *out_spawned);
typedef void (*em_dtor_fn)(void *mgr);

static SjShCacheEntry *g_sh_cache = NULL;
static sh_update_pos_fn g_orig_sh_update_pos = NULL;
static em_flush_fn      g_orig_em_flush      = NULL;
static em_dtor_fn       g_orig_em_dtor       = NULL;
static em_dtor_fn       g_orig_em_del_dtor   = NULL;

static void sj_sh_update_pos_hook(void *sh, void *ent, const float *pos)
{
  uint32_t guid = *(const uint32_t *)((const uint8_t *)ent + 0x8);
  SjShCacheEntry *slot = &g_sh_cache[guid & SJ_SH_CACHE_MASK];
  float cell_sz = *(const float *)((const uint8_t *)sh + 0x48);
  float fx = pos[0] / cell_sz;
  float fz = pos[1] / cell_sz;

  /* Mirror original 0x1b939f..0x1b9445 exact 2^23 finite floor bounds;
     delegate NaN / Inf / huge floats directly to original & invalidate. */
  if (!(fx >= -8388608.0f && fx < 8388608.0f &&
        fz >= -8388608.0f && fz < 8388608.0f)) {
    g_orig_sh_update_pos(sh, ent, pos);
    if (slot->ent == ent) slot->ent = NULL;
    return;
  }

  int32_t cx = (int32_t)fx;
  if ((float)cx > fx) cx--;
  int32_t cz = (int32_t)fz;
  if ((float)cz > fz) cz--;

  if (slot->sh == sh && slot->ent == ent && slot->cx == cx && slot->cz == cz)
    return;

  g_orig_sh_update_pos(sh, ent, pos);
  slot->sh = sh;
  slot->ent = ent;
  slot->cx = cx;
  slot->cz = cz;
}

static void sj_em_flush_pending_hook(void *mgr, void *out_spawned)
{
  /* Invalidate cached cells for all pending-removal entities in [mgr+0xc0..0xc8]
     before FlushPendingEntities removes them from SpatialHash and deletes them. */
  if (g_sh_cache) {
    uint8_t *m = (uint8_t *)mgr;
    void *const *it  = *(void *const *const *)(m + 0xc0);
    void *const *end = *(void *const *const *)(m + 0xc8);
    for (; it < end; it++) {
      const uint8_t *ent = (const uint8_t *)(*it);
      if (!ent) continue;
      uint32_t guid = *(const uint32_t *)(ent + 0x8);
      SjShCacheEntry *slot = &g_sh_cache[guid & SJ_SH_CACHE_MASK];
      if (slot->ent == ent) slot->ent = NULL;
    }
  }
  g_orig_em_flush(mgr, out_spawned);
}

static void sj_em_dtor_hook(void *mgr)
{
  if (g_sh_cache)
    memset(g_sh_cache, 0, SJ_SH_CACHE_SIZE * sizeof(SjShCacheEntry));
  g_orig_em_dtor(mgr);
}

static void sj_em_del_dtor_hook(void *mgr)
{
  if (g_sh_cache)
    memset(g_sh_cache, 0, SJ_SH_CACHE_SIZE * sizeof(SjShCacheEntry));
  g_orig_em_del_dtor(mgr);
}

static int install_opt_spatialhash(void)
{
  /* 0x1b9380: endbr64; push r13; push r12; push rbp; push rbx (6B stolen) */
  static const uint8_t p_sh[10] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0x41,0x54,0x55,0x53
  };
  /* 0x1b9790: endbr64; push r15; push r14; mov r14, rdi (7B stolen) */
  static const uint8_t p_flush[11] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x49,0x89,0xfe
  };

  if (!opt_verify_bytes(DST_OFF_SH_UPDATE_POS, p_sh, sizeof(p_sh), "sh_update_pos") ||
      !opt_verify_bytes(DST_OFF_EM_FLUSH_PENDING, p_flush, sizeof(p_flush), "em_flush_pending") ||
      !opt_verify_vtable_slot(DST_OFF_EM_VTBL + 0x00, DST_OFF_EM_DTOR, "em_dtor") ||
      !opt_verify_vtable_slot(DST_OFF_EM_VTBL + 0x08, DST_OFF_EM_DEL_DTOR, "em_del_dtor"))
    return 0;

  g_sh_cache = (SjShCacheEntry *)calloc(SJ_SH_CACHE_SIZE, sizeof(SjShCacheEntry));
  if (!g_sh_cache) return 0;

  void *orig_sh = NULL, *orig_fl = NULL, *orig_d0 = NULL, *orig_d1 = NULL;
  if (!opt_install_callorig(DST_OFF_SH_UPDATE_POS, p_sh, 6, (void *)sj_sh_update_pos_hook, &orig_sh, "sh_update_pos") ||
      !opt_install_callorig(DST_OFF_EM_FLUSH_PENDING, p_flush, 7, (void *)sj_em_flush_pending_hook, &orig_fl, "em_flush_pending") ||
      !opt_patch_vtable_slot(DST_OFF_EM_VTBL + 0x00, DST_OFF_EM_DTOR, (void *)sj_em_dtor_hook, &orig_d0, "em_dtor") ||
      !opt_patch_vtable_slot(DST_OFF_EM_VTBL + 0x08, DST_OFF_EM_DEL_DTOR, (void *)sj_em_del_dtor_hook, &orig_d1, "em_del_dtor"))
    return 0;

  g_orig_sh_update_pos = (sh_update_pos_fn)orig_sh;
  g_orig_em_flush      = (em_flush_fn)orig_fl;
  g_orig_em_dtor       = (em_dtor_fn)orig_d0;
  g_orig_em_del_dtor   = (em_dtor_fn)orig_d1;
  return 1;
}

/* =========================================================================
** Opt 7: GetEntityByGUID Fast Profiler-Free Interpolation Search
** ========================================================================= */

SJ_OPT_API void *sj_search_entity_vec(uint8_t *const *begin,
                                      uint8_t *const *end, uint32_t guid)
{
  size_t lo, hi;
  uint32_t lo_g, hi_g;
  int interp_steps;

  if (begin >= end) return NULL;
  lo = 0;
  hi = (size_t)(end - begin) - 1;
  lo_g = *(const uint32_t *)(begin[lo] + 0x8);
  if (guid <= lo_g) return (guid == lo_g) ? (void *)begin[lo] : NULL;
  if (lo == hi) return NULL;
  hi_g = *(const uint32_t *)(begin[hi] + 0x8);
  if (guid >= hi_g) return (guid == hi_g) ? (void *)begin[hi] : NULL;

  /* Safeguarded interpolation search: 1-2 probes for dense/monotonic GUIDs,
     strictly O(log N) worst case via binary midpoint fallback. */
  interp_steps = 3;
  while (lo + 1 < hi) {
    size_t mid;
    if (interp_steps > 0 && hi_g > lo_g && (hi - lo) > 8) {
      uint64_t span = (uint64_t)(hi - lo);
      uint64_t off = ((uint64_t)(guid - lo_g) * span) / (uint64_t)(hi_g - lo_g);
      mid = lo + (size_t)off;
      if (mid <= lo) mid = lo + 1;
      else if (mid >= hi) mid = hi - 1;
      interp_steps--;
    } else {
      mid = lo + ((hi - lo) >> 1);
    }
    uint8_t *ent = begin[mid];
    uint32_t g = *(const uint32_t *)(ent + 0x8);
    if (g == guid) return (void *)ent;
    if (g < guid) {
      lo = mid;
      lo_g = g;
    } else {
      hi = mid;
      hi_g = g;
    }
  }
  return NULL;
}

static void *sj_get_entity_by_guid(void *mgr, uint32_t guid)
{
  const uint8_t *m = (const uint8_t *)mgr;
  uint8_t *const *b1 = *(uint8_t *const *const *)(m + 0xa8);
  uint8_t *const *e1 = *(uint8_t *const *const *)(m + 0xb0);
  void *res = sj_search_entity_vec(b1, e1, guid);
  if (res) return res;
  uint8_t *const *b2 = *(uint8_t *const *const *)(m + 0xd8);
  uint8_t *const *e2 = *(uint8_t *const *const *)(m + 0xe0);
  return sj_search_entity_vec(b2, e2, guid);
}

static int install_opt_guid(void)
{
  static const uint8_t p_guid[12] = { 0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0xb9,0xc4, 0x00,0x00,0x00,0x48 };
  return opt_install_dropin(DST_OFF_GET_ENT_BY_GUID, p_guid, sizeof(p_guid),
                            (void *)sj_get_entity_by_guid, "get_entity_by_guid");
}

/* =========================================================================
** Opt 8: Server 64-Slot UpdateReplicaVisibilityMask Lazy Connected Slots
** Opt 9: Server ReplicaManager3 Per-Tick AutoConstructByQuery Pacing
** ========================================================================= */

typedef struct SjOrderedPair {
  void *key;
  void *val;
} SjOrderedPair;

typedef struct SjRmSet {
  uintptr_t *slots; /* 0 = empty, 1 = tombstone, else Replica3* */
  size_t cap;
  size_t size;
  size_t used;
} SjRmSet;

typedef void (*ol_insert_fn)(void *list, void **key_ptr, void **val_ptr);
typedef uint8_t (*ol_remove_key_fn)(void *list, void **key_ptr);
typedef void (*ol_clear_fn)(void *list, uint8_t do_not_dealloc, const char *file, uint32_t line);
typedef void *(*op_new_arr_fn)(size_t bytes);
typedef void *(*nm_find_client_fn)(void *nm, void *sys_addr);
typedef void (*rm_dtor_fn)(void *rm);
typedef void (*query_rep_list_fn)(void *conn, void *out_construct, void *out_destroy);

static int g_opt_vismask_on = 0;
static int g_opt_replica_budget = 0;
static int g_in_query_replica_list = 0;
static int g_construct_budget = 0;

static void *g_rm_ptr = NULL;
static uint64_t g_rm_active_slots = 0;
static SjRmSet g_rm_set = { NULL, 0, 0, 0 };

static rm_dtor_fn        g_orig_rm_dtor         = NULL;
static rm_dtor_fn        g_orig_rm_del_dtor     = NULL;
static query_rep_list_fn g_orig_query_rep_list  = NULL;

static void sj_rm_set_rehash(SjRmSet *s, size_t min_cap)
{
  size_t cap = 256;
  while (cap < min_cap) cap <<= 1;
  uintptr_t *ns = (uintptr_t *)calloc(cap, sizeof(uintptr_t));
  if (!ns) return;

  size_t mask = cap - 1;
  if (s->slots) {
    size_t i;
    for (i = 0; i < s->cap; i++) {
      uintptr_t k = s->slots[i];
      if (k > 1u) {
        size_t idx = sj_ptr_hash_idx(k, mask);
        while (ns[idx] != 0) idx = (idx + 1) & mask;
        ns[idx] = k;
      }
    }
    free(s->slots);
  }
  s->slots = ns;
  s->cap = cap;
  s->used = s->size;
}

static void sj_rm_set_clear(SjRmSet *s)
{
  if (s->slots)
    memset(s->slots, 0, s->cap * sizeof(uintptr_t));
  s->size = 0;
  s->used = 0;
}

static void sj_rm_set_add(SjRmSet *s, void *replica)
{
  uintptr_t k = (uintptr_t)replica;
  size_t mask, idx;
  uintptr_t *first_tomb = NULL;

  if (k <= 1u) return;
  if (!s->slots || (s->used + 1u) * 10u >= s->cap * 7u) {
    sj_rm_set_rehash(s, s->size * 2u + 256u);
    if (!s->slots) return;
  }

  mask = s->cap - 1;
  idx = sj_ptr_hash_idx(k, mask);
  for (;;) {
    uintptr_t cur = s->slots[idx];
    if (cur == k) return;
    if (cur == 1u) {
      if (!first_tomb) first_tomb = &s->slots[idx];
    } else if (cur == 0) {
      if (first_tomb) {
        *first_tomb = k;
        s->size++;
      } else {
        s->slots[idx] = k;
        s->size++;
        s->used++;
      }
      return;
    }
    idx = (idx + 1) & mask;
  }
}

static void sj_rm_set_remove(SjRmSet *s, void *replica)
{
  uintptr_t k = (uintptr_t)replica;
  size_t mask, idx;
  if (!s->slots || s->size == 0 || k <= 1u) return;
  mask = s->cap - 1;
  idx = sj_ptr_hash_idx(k, mask);
  for (;;) {
    uintptr_t cur = s->slots[idx];
    if (cur == k) {
      s->slots[idx] = 1u;
      s->size--;
      return;
    }
    if (cur == 0) return;
    idx = (idx + 1) & mask;
  }
}

static int sj_ptr_cmp(const void *a, const void *b)
{
  uintptr_t pa = *(const uintptr_t *)a;
  uintptr_t pb = *(const uintptr_t *)b;
  if (pa < pb) return -1;
  if (pa > pb) return 1;
  return 0;
}

static void sj_rm_materialize_slot(void *rm, int slot)
{
  uint8_t *list = (uint8_t *)rm + 0x8a8 + (size_t)slot * 0x28;
  ol_clear_fn ol_clear = (ol_clear_fn)(g_opt_pie + DST_OFF_OL_CLEAR);
  uint64_t bit = 1ULL << slot;

  /* Reset slot's pending list cleanly before bulk population. */
  list[0x20] = 0;
  ol_clear(list, 0, NULL, 0);

  if (g_rm_set.size == 0 || !g_rm_set.slots) {
    g_rm_active_slots |= bit;
    return;
  }

  void **tmp = (void **)malloc(g_rm_set.size * sizeof(void *));
  if (!tmp) {
    /* OOM fallback: populate directly via Klei's OrderedList::Insert. */
    ol_insert_fn ol_ins = (ol_insert_fn)(g_opt_pie + DST_OFF_OL_INSERT);
    size_t i;
    for (i = 0; i < g_rm_set.cap; i++) {
      uintptr_t k = g_rm_set.slots[i];
      if (k > 1u) {
        void *r = (void *)k;
        if ((*(const uint64_t *)((const uint8_t *)r + 0x190) & bit) == 0)
          ol_ins(list, &r, &r);
      }
    }
    g_rm_active_slots |= bit;
    return;
  }

  size_t count = 0;
  size_t i;
  for (i = 0; i < g_rm_set.cap; i++) {
    uintptr_t k = g_rm_set.slots[i];
    if (k > 1u) {
      const uint8_t *r = (const uint8_t *)k;
      /* Bit == 0 in replica+0x190 means visible to this client slot. */
      if ((*(const uint64_t *)(r + 0x190) & bit) == 0)
        tmp[count++] = (void *)k;
    }
  }

  if (count > 1)
    qsort(tmp, count, sizeof(void *), sj_ptr_cmp);

  if (count > 0) {
    uint32_t cap = (count < 16) ? 16u : (uint32_t)count;
    op_new_arr_fn op_new_arr = (op_new_arr_fn)(g_opt_pie + DST_OFF_OP_NEW_ARR);
    SjOrderedPair *arr = (SjOrderedPair *)op_new_arr((size_t)cap * sizeof(SjOrderedPair));
    for (i = 0; i < count; i++) {
      arr[i].key = tmp[i];
      arr[i].val = tmp[i];
    }
    *(SjOrderedPair **)list = arr;
    *(uint32_t *)(list + 0x08) = (uint32_t)count;
    *(uint32_t *)(list + 0x0c) = cap;
  }

  free(tmp);
  g_rm_active_slots |= bit;
}

static void sj_rm_update_vis_mask(void *rm, void *replica,
                                  uint64_t hidden_mask, uint64_t changed_mask)
{
  ol_insert_fn ol_ins = (ol_insert_fn)(g_opt_pie + DST_OFF_OL_INSERT);
  ol_remove_key_fn ol_rem = (ol_remove_key_fn)(g_opt_pie + DST_OFF_OL_REMOVE_KEY);

  if (rm != g_rm_ptr) {
    g_rm_ptr = rm;
    g_rm_active_slots = 0;
    sj_rm_set_clear(&g_rm_set);
  }

  /* Always update the replica's authoritative hidden-from-clients bitmask. */
  *(uint64_t *)((uint8_t *)replica + 0x190) = hidden_mask;

  /* Track replica in O(1) flat set so future joining clients materialize it. */
  sj_rm_set_add(&g_rm_set, replica);

  /* Only update OrderedLists for currently connected/materialized slots. */
  uint64_t mask = changed_mask & g_rm_active_slots;
  while (mask != 0) {
    int slot = __builtin_ctzll(mask);
    mask &= mask - 1;
    void *pending_list = (uint8_t *)rm + 0x8a8 + (size_t)slot * 0x28;
    if ((hidden_mask >> slot) & 1ULL) {
      ol_rem(pending_list, &replica);
    } else {
      ol_ins(pending_list, &replica, &replica);
    }
  }
}

static void sj_rm_remove_from_all_maps(void *rm, void *replica)
{
  ol_remove_key_fn ol_rem = (ol_remove_key_fn)(g_opt_pie + DST_OFF_OL_REMOVE_KEY);

  if (rm == g_rm_ptr) {
    sj_rm_set_remove(&g_rm_set, replica);
    uint64_t mask = g_rm_active_slots;
    while (mask != 0) {
      int slot = __builtin_ctzll(mask);
      mask &= mask - 1;
      size_t off = (size_t)slot * 0x28;
      ol_rem((uint8_t *)rm + 0x12a8 + off, &replica);
      ol_rem((uint8_t *)rm + 0x08a8 + off, &replica);
      ol_rem((uint8_t *)rm + 0x1ca8 + off, &replica);
    }
    return;
  }

  /* Fallback for unexpected ReplicaManager instance: scan all 64 slots. */
  size_t slot;
  for (slot = 0; slot < 64; slot++) {
    size_t off = slot * 0x28;
    ol_rem((uint8_t *)rm + 0x12a8 + off, &replica);
    ol_rem((uint8_t *)rm + 0x08a8 + off, &replica);
    ol_rem((uint8_t *)rm + 0x1ca8 + off, &replica);
  }
}

static void sj_rm_reset_client_slots(void *rm, uint64_t slot_mask)
{
  ol_clear_fn ol_clear = (ol_clear_fn)(g_opt_pie + DST_OFF_OL_CLEAR);
  uint64_t mask = slot_mask;

  /* When a client disconnects from slot k, clear all 3 maps for slot k and
     mark slot k inactive (lazy). The next client to occupy slot k will
     bulk-materialize pending replicas in O(N log N) on its first query. */
  while (mask != 0) {
    int slot = __builtin_ctzll(mask);
    mask &= mask - 1;
    size_t off = (size_t)slot * 0x28;
    uint8_t *l_pend = (uint8_t *)rm + 0x08a8 + off;
    uint8_t *l_cons = (uint8_t *)rm + 0x12a8 + off;
    uint8_t *l_alr  = (uint8_t *)rm + 0x1ca8 + off;

    l_pend[0x20] = 0;
    ol_clear(l_pend, 0, NULL, 0);
    l_cons[0x20] = 0;
    ol_clear(l_cons, 0, NULL, 0);
    l_alr[0x20] = 0;
    ol_clear(l_alr, 0, NULL, 0);

    if (rm == g_rm_ptr)
      g_rm_active_slots &= ~(1ULL << slot);
  }
}

static void sj_rm_dtor_hook(void *rm)
{
  if (rm == g_rm_ptr) {
    g_rm_ptr = NULL;
    g_rm_active_slots = 0;
    sj_rm_set_clear(&g_rm_set);
  }
  g_orig_rm_dtor(rm);
}

static void sj_rm_del_dtor_hook(void *rm)
{
  if (rm == g_rm_ptr) {
    g_rm_ptr = NULL;
    g_rm_active_slots = 0;
    sj_rm_set_clear(&g_rm_set);
  }
  g_orig_rm_del_dtor(rm);
}

static void sj_query_replica_list_hook(void *conn, void *out_construct,
                                       void *out_destroy)
{
  if (g_opt_vismask_on) {
    uint8_t *nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
    if (nm) {
      void *rm = *(void **)(nm + 0x250);
      nm_find_client_fn find_cli = (nm_find_client_fn)(g_opt_pie + DST_OFF_NM_FIND_CLIENT);
      void *client = find_cli(nm, (uint8_t *)conn + 0x20);
      if (client && rm) {
        uint64_t cmask = *(const uint64_t *)((const uint8_t *)client + 0x1b0);
        if (cmask != 0) {
          int slot = __builtin_ctzll(cmask);
          if (rm != g_rm_ptr) {
            g_rm_ptr = rm;
            g_rm_active_slots = 0;
            sj_rm_set_clear(&g_rm_set);
          }
          if (!(g_rm_active_slots & (1ULL << slot))) {
            sj_rm_materialize_slot(rm, slot);
          }
        }
      }
    }
  }

  if (g_opt_replica_budget > 0) {
    g_in_query_replica_list = 1;
    g_construct_budget = g_opt_replica_budget;
  }

  g_orig_query_rep_list(conn, out_construct, out_destroy);

  g_in_query_replica_list = 0;
}

static int sj_net_entity_query_construction(void *self, void *dest_conn, void *rm3)
{
  typedef int (*qcs_fn)(void *self, void *dest_conn, int arg3);
  uint8_t *nm;
  void *const *vtbl;
  qcs_fn fn;
  int rc;
  (void)rm3;

  if (g_in_query_replica_list && g_construct_budget <= 0)
    return 4; /* RM3CS_NO_ACTION: defer remaining entities to next tick */

  nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
  if (!nm || !nm[0x2d1])
    return 3;
  if (((const uint8_t *)self)[0x32a] != 0)
    return 4;

  vtbl = *(void *const *const *)self;
  fn = (qcs_fn)vtbl[0xe0 / sizeof(void *)];
  rc = fn(self, dest_conn, 1);
  if (g_in_query_replica_list && rc == 0)
    g_construct_budget--;
  return rc;
}

static int install_opt_vismask_and_pacing(int want_vismask, int budget,
                                          int *out_vismask_ok,
                                          int *out_pacing_ok)
{
  /* 0x26f4c0: endbr64; push r15; mov ecx, 0xb4 (7B stolen) */
  static const uint8_t p_qrl[11] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0xb9,0xb4,0x00,0x00,0x00
  };
  static const uint8_t p_remall[12] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x4c,0x8d, 0xa7,0xa8,0x1c,0x00
  };
  static const uint8_t p_vis[12] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0xbf, 0x01,0x00,0x00,0x00
  };
  static const uint8_t p_reset[12] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x31,0xc9, 0xba,0x01,0x00,0x00
  };
  static const uint8_t p_qcon[12] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x8b,0x05,0x3d, 0x29,0x33,0x00,0x80
  };

  *out_vismask_ok = 0;
  *out_pacing_ok = 0;
  if (!want_vismask && budget <= 0) return 0;

  /* Both Opt 8 and Opt 9 require the shared QueryReplicaList detour. */
  if (!opt_verify_bytes(DST_OFF_QUERY_REP_LIST, p_qrl, sizeof(p_qrl), "query_replica_list"))
    return 0;

  int can_vismask = 0;
  if (want_vismask) {
    can_vismask =
        opt_verify_bytes(DST_OFF_RM_REM_ALL, p_remall, sizeof(p_remall), "rm_remove_all") &&
        opt_verify_bytes(DST_OFF_RM_UPDATE_VIS, p_vis, sizeof(p_vis), "rm_update_vis") &&
        opt_verify_bytes(DST_OFF_RM_RESET_SLOTS, p_reset, sizeof(p_reset), "rm_reset_slots") &&
        opt_verify_vtable_slot(DST_OFF_RM_VTBL + 0x00, DST_OFF_RM_DTOR, "rm_dtor") &&
        opt_verify_vtable_slot(DST_OFF_RM_VTBL + 0x08, DST_OFF_RM_DEL_DTOR, "rm_del_dtor");
  }

  int can_pacing = 0;
  if (budget > 0) {
    can_pacing = opt_verify_bytes(DST_OFF_NETENT_QCONSTR, p_qcon, sizeof(p_qcon), "netent_qconstr");
  }

  if (!can_vismask && !can_pacing) return 0;

  void *orig_qrl = NULL;
  if (!opt_install_callorig(DST_OFF_QUERY_REP_LIST, p_qrl, 7,
                            (void *)sj_query_replica_list_hook, &orig_qrl,
                            "query_replica_list"))
    return 0;
  g_orig_query_rep_list = (query_rep_list_fn)orig_qrl;

  if (can_vismask) {
    void *old_d0 = NULL, *old_d1 = NULL;
    if (opt_install_dropin(DST_OFF_RM_REM_ALL, p_remall, sizeof(p_remall),
                           (void *)sj_rm_remove_from_all_maps, "rm_remove_all") &&
        opt_install_dropin(DST_OFF_RM_UPDATE_VIS, p_vis, sizeof(p_vis),
                           (void *)sj_rm_update_vis_mask, "rm_update_vis") &&
        opt_install_dropin(DST_OFF_RM_RESET_SLOTS, p_reset, sizeof(p_reset),
                           (void *)sj_rm_reset_client_slots, "rm_reset_slots") &&
        opt_patch_vtable_slot(DST_OFF_RM_VTBL + 0x00, DST_OFF_RM_DTOR,
                              (void *)sj_rm_dtor_hook, &old_d0, "rm_dtor") &&
        opt_patch_vtable_slot(DST_OFF_RM_VTBL + 0x08, DST_OFF_RM_DEL_DTOR,
                              (void *)sj_rm_del_dtor_hook, &old_d1, "rm_del_dtor")) {
      g_orig_rm_dtor = (rm_dtor_fn)old_d0;
      g_orig_rm_del_dtor = (rm_dtor_fn)old_d1;
      g_opt_vismask_on = 1;
      *out_vismask_ok = 1;
    }
  }

  if (can_pacing) {
    if (opt_install_dropin(DST_OFF_NETENT_QCONSTR, p_qcon, sizeof(p_qcon),
                           (void *)sj_net_entity_query_construction,
                           "netent_qconstr")) {
      g_opt_replica_budget = budget;
      *out_pacing_ok = 1;
    }
  }

  return (*out_vismask_ok || *out_pacing_ok);
}

/* =========================================================================
** Entrypoint
** ========================================================================= */

void sj_dst_opt_linux_init(uintptr_t pie_base)
{
  int en_qt, en_mat4, en_contact, en_pu, en_bullet, en_sh, en_guid, en_vismask;
  int budget;
  int ok_qt = 0, ok_mat4 = 0, ok_contact = 0, ok_pu = 0;
  int ok_bullet = 0, ok_bullet_def = 0, ok_sh = 0, ok_guid = 0;
  int ok_vismask = 0, ok_pacing = 0;
  char summary[256];
  size_t pos = 0;

  if (!pie_base) return;
  if (!env_enabled_default_on("STARVEJIT_DST_ENGINE_OPT")) {
    fprintf(stderr, "[StarveJIT] Engine opts (Linux Server): disabled via STARVEJIT_DST_ENGINE_OPT=0\n");
    return;
  }

  g_opt_pie = pie_base;
  g_opt_tramp = opt_alloc_near_trampoline(pie_base + 0x200000UL, 4096);
  if (!g_opt_tramp) {
    fprintf(stderr, "[StarveJIT] Engine opts skipped: failed to mmap near trampoline\n");
    return;
  }

  en_qt      = env_enabled_default_on("STARVEJIT_DST_QUADTREE_OPT");
  en_mat4    = env_enabled_default_on("STARVEJIT_DST_MAT4_OPT");
  en_contact = env_enabled_default_on("STARVEJIT_DST_CONTACT_OPT");
  en_pu      = env_enabled_default_on("STARVEJIT_DST_POSTUPDATE_OPT");
  en_bullet  = env_enabled_default_on("STARVEJIT_DST_BULLET_OPT");
  en_sh      = env_enabled_default_on("STARVEJIT_DST_SPATIALHASH_OPT");
  en_guid    = env_enabled_default_on("STARVEJIT_DST_GUID_OPT");
  en_vismask = env_enabled_default_on("STARVEJIT_DST_VISMASK_OPT");
  budget     = env_int_default("STARVEJIT_DST_SERVER_REPLICA_BUDGET", 128);

  if (en_qt)      ok_qt      = install_opt_quadtree();
  if (en_mat4)    ok_mat4    = install_opt_mat4();
  if (en_contact) ok_contact = install_opt_contact();
  if (en_pu)      ok_pu      = install_opt_postupdate();
  if (en_bullet)  ok_bullet  = install_opt_bullet(&ok_bullet_def);
  if (en_sh)      ok_sh      = install_opt_spatialhash();
  if (en_guid)    ok_guid    = install_opt_guid();
  if (en_vismask || budget > 0)
    install_opt_vismask_and_pacing(en_vismask, budget, &ok_vismask, &ok_pacing);

  /* Seal trampoline island as strictly RX (W^X). */
  mprotect(g_opt_tramp, g_opt_tramp_cap, PROT_READ | PROT_EXEC);

  summary[0] = '\0';
#define APPEND_OPT(cond, label) do { \
    if ((cond) && pos + 32 < sizeof(summary)) { \
      pos += (size_t)snprintf(summary + pos, sizeof(summary) - pos, \
                              "%s%s", pos ? " " : "", (label)); \
    } \
  } while (0)

  APPEND_OPT(ok_qt, "quadtree");
  APPEND_OPT(ok_mat4, "mat4-sse2");
  APPEND_OPT(ok_contact, "contact-flag");
  APPEND_OPT(ok_pu, "postupdate");
  APPEND_OPT(ok_bullet && ok_bullet_def, "bullet+defer");
  APPEND_OPT(ok_bullet && !ok_bullet_def, "bullet");
  APPEND_OPT(ok_sh, "spatialhash");
  APPEND_OPT(ok_guid, "guid-interp");
  APPEND_OPT(ok_vismask, "vismask-lazy");
  if (ok_pacing && pos + 32 < sizeof(summary)) {
    pos += (size_t)snprintf(summary + pos, sizeof(summary) - pos,
                            "%sreplica-pace=%d", pos ? " " : "", budget);
  }
#undef APPEND_OPT

  fprintf(stderr, "[StarveJIT] Engine opts (Linux Server 765779): %s\n",
          pos ? summary : "none");
}
