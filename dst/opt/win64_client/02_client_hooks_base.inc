#ifndef SJ_BULLET_ADJ_UNIT_TEST

/* =========================================================================
** Win64 DST Client Engine Hooks (dontstarve_steam_x64.exe)
** ========================================================================= */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <emmintrin.h>
#include <stdio.h>
#include "lua.h"
#include "luajit.h"
#include "../sj_dst_opt_win64.h"
#include "../sj_dst_opt_win64_engine.h"
#include "../sj_dst_opt_win64_server.h"
#include "../sj_dst_abi.h"
#include "../../builds/active_win64_client.inc"

/* =========================================================================
** Win64 Client Sub-Struct ABI Displacements (complementing meta.inc's 19
** core classes + SJ_WCLI_WIN_OFF_*; verified against dontstarve_steam_x64.exe
** disassembly across builds 768999 / 768736 / 768513 / 765779)
** ========================================================================= */

/* Opt 3: Bullet / PhysicsWorld / RakPeer / Connection_RM3 / Replica3 */
#define SJ_WCLI_BT_BODY_OFF_WORLD_ORIGIN     (SJ_BT_BODY_WIN_OFF_WORLD_TRANSFORM + 0x030u)
#define SJ_WCLI_BT_MSTATE_OFF_WORLD_ORIGIN   SJ_PHYS_MSTATE_WIN_OFF_WORLD_ORIGIN
#define SJ_WCLI_PHYS_WORLD_OFF_BT_WORLD      SJ_PHYS_WORLD_WIN_OFF_BT_WORLD
#define SJ_WCLI_RAKPEER_OFF_PLUGINS1_DATA    0x348u /* RakPeer::pluginListTS.list */
#define SJ_WCLI_RAKPEER_OFF_PLUGINS1_SIZE    0x350u /* RakPeer::pluginListTS.list_size */
#define SJ_WCLI_RAKPEER_OFF_PLUGINS2_DATA    0x358u /* RakPeer::pluginListNTS.list */
#define SJ_WCLI_RAKPEER_OFF_PLUGINS2_SIZE    0x360u /* RakPeer::pluginListNTS.list_size */
#define SJ_WCLI_CONN_RM3_OFF_GUID            0x020u /* Connection_RM3::rakNetGUID */
#define SJ_WCLI_CONN_RM3_OFF_QUERY_DATA      0x040u /* Connection_RM3::queryToConstructReplicaList.list */
#define SJ_WCLI_CONN_RM3_OFF_QUERY_SIZE      0x048u /* Connection_RM3::queryToConstructReplicaList.size */
#define SJ_WCLI_REP3_OFF_CREATING_GUID       0x028u /* Replica3::creatingSystemGUID.g */
#define SJ_WCLI_REP3_OFF_CREATING_SYSIDX     0x030u /* Replica3::creatingSystemGUID.systemIndex */
#define SJ_WCLI_REP3_OFF_DEALLOC_SYSIDX      0x038u /* Replica3::deallocatingSystemGUID */
#define SJ_WCLI_REP3_OFF_RM_PTR              0x048u /* Replica3::replicaManager */
#define SJ_WCLI_RM3_WORLDS_STRIDE            0x008u /* sizeof(RM3World *) in RM3::worlds[] */

/* cSimulation client pause flags (auto-extracted in meta.inc) */
#define SJ_WCLI_SIM_OFF_SERVER_PAUSED        SJ_SIM_WIN_OFF_SERVER_PAUSED
#define SJ_WCLI_SIM_OFF_DEBUG_PAUSED         SJ_SIM_WIN_OFF_DEBUG_PAUSED
#define SJ_WCLI_SIM_OFF_STEP_ONCE            SJ_SIM_WIN_OFF_STEP_ONCE

/* cRenderer & cRenderState (auto-extracted in meta.inc) */
#define SJ_WCLI_RENDERER_OFF_CUR_VBO0        SJ_WCREND_WIN_OFF_RENDERER_CUR_VBO0
#define SJ_WCLI_RENDERER_OFF_RENDER_STATE    SJ_WCREND_WIN_OFF_RENDERER_RENDER_STATE
#define SJ_WCLI_RENDERER_OFF_CUR_VBO1        SJ_WCREND_WIN_OFF_RENDERER_CUR_VBO1
#define SJ_WCLI_RENDERER_OFF_CUR_IBO         SJ_WCREND_WIN_OFF_RENDERER_CUR_IBO
#define SJ_WCLI_RENDERER_OFF_CUR_SHADER_ID   SJ_WCREND_WIN_OFF_RENDERER_CUR_SHADER_ID
#define SJ_WCLI_RENDERER_OFF_STENCIL_TEST    SJ_WCREND_WIN_OFF_RENDERER_STENCIL_TEST
#define SJ_WCLI_RENDERER_OFF_STENCIL_WRITE   SJ_WCREND_WIN_OFF_RENDERER_STENCIL_WRITE
#define SJ_WCLI_RENDERER_OFF_STENCIL_FUNC    SJ_WCREND_WIN_OFF_RENDERER_STENCIL_FUNC
#define SJ_WCLI_RENDERER_OFF_DEPTH_WRITE     SJ_WCREND_WIN_OFF_RENDERER_DEPTH_WRITE
#define SJ_WCLI_RENDERER_OFF_BLEND_MODE      SJ_WCREND_WIN_OFF_RENDERER_BLEND_MODE
#define SJ_WCLI_RENDERER_OFF_SCISSOR_W       SJ_WCREND_WIN_OFF_RENDERER_SCISSOR_W
#define SJ_WCLI_RENDERER_OFF_SCISSOR_H       SJ_WCREND_WIN_OFF_RENDERER_SCISSOR_H
#define SJ_WCLI_RENDERER_OFF_CULL_MODE       SJ_WCREND_WIN_OFF_RENDERER_CULL_MODE
#define SJ_WCLI_RENDERER_OFF_RES_MGR_UPLOAD  SJ_WCREND_WIN_OFF_RENDERER_RES_MGR_UPLOAD
#define SJ_WCLI_RENDERER_OFF_RES_MGR_DRAW    SJ_WCREND_WIN_OFF_RENDERER_RES_MGR_DRAW
#define SJ_WCLI_RSTATE_OFF_APPLIED_PROG      SJ_WCREND_WIN_OFF_RSTATE_APPLIED_PROG
#define SJ_WCLI_RSTATE_OFF_DESIRED_PROG      SJ_WCREND_WIN_OFF_RSTATE_DESIRED_PROG

/* cRenderAnimData (auto-extracted in meta.inc) */
#define SJ_WCLI_RANIM_OFF_WORLD_MAT          SJ_WCREND_WIN_OFF_RANIM_WORLD_MAT
#define SJ_WCLI_RANIM_OFF_BLOOM_INTENSITY    SJ_WCREND_WIN_OFF_RANIM_BLOOM_INTENSITY
#define SJ_WCLI_RANIM_OFF_ANIM_DEF           SJ_WCREND_WIN_OFF_RANIM_ANIM_DEF
#define SJ_WCLI_RANIM_OFF_PLAY_MODE          SJ_WCREND_WIN_OFF_RANIM_PLAY_MODE
#define SJ_WCLI_RANIM_OFF_RAW_TIME           SJ_WCREND_WIN_OFF_RANIM_RAW_TIME
#define SJ_WCLI_RANIM_OFF_WHILE_PAUSED       SJ_WCREND_WIN_OFF_RANIM_WHILE_PAUSED
#define SJ_WCLI_RANIM_OFF_BLOOM_HANDLE       SJ_WCREND_WIN_OFF_RANIM_BLOOM_HANDLE
#define SJ_WCLI_RANIM_OFF_DRAWABLE_KEY       SJ_WCREND_WIN_OFF_RANIM_DRAWABLE_KEY
#define SJ_WCLI_RANIM_OFF_DEPTH_WRITE        SJ_WCREND_WIN_OFF_RANIM_DEPTH_WRITE
#define SJ_WCLI_RANIM_OFF_HIDDEN_LAYERS      SJ_WCREND_WIN_OFF_RANIM_HIDDEN_LAYERS
#define SJ_WCLI_RANIM_OFF_FLOAT_GUARD_REL    SJ_WCREND_WIN_OFF_RANIM_FLOAT_GUARD_REL
#define SJ_WCLI_RANIM_OFF_HAS_BLOOM_FLAG     SJ_WCREND_WIN_OFF_RANIM_HAS_BLOOM_FLAG
#define SJ_WCLI_RANIM_OFF_BLOOM_SYMS         SJ_WCREND_WIN_OFF_RANIM_BLOOM_SYMS

/* cVFXEffect, cVFXEffectDef, cImageDrawable & cImageDef (auto-extracted in meta.inc) */
#define SJ_WCLI_VFX_OFF_WORLD_MAT            SJ_WCREND_WIN_OFF_VFX_WORLD_MAT
#define SJ_WCLI_VFX_OFF_DEF_PTR              SJ_WCREND_WIN_OFF_VFX_DEF_PTR
#define SJ_WCLI_VFX_OFF_PARTICLE_COUNT       SJ_WCREND_WIN_OFF_VFX_PARTICLE_COUNT
#define SJ_WCLI_VFX_OFF_POSITIONS_PTR        SJ_WCREND_WIN_OFF_VFX_POSITIONS_PTR
#define SJ_WCLI_VFXDEF_OFF_LOCAL_SPACE       SJ_WCREND_WIN_OFF_VFXDEF_LOCAL_SPACE
#define SJ_WCLI_VFXDEF_OFF_BLOOM             SJ_WCREND_WIN_OFF_VFXDEF_BLOOM
#define SJ_WCLI_IMGDRAW_OFF_DEF_PTR          SJ_WCREND_WIN_OFF_IMGDRAW_DEF_PTR
#define SJ_WCLI_IMGDEF_OFF_BLOOM             SJ_WCREND_WIN_OFF_IMGDEF_BLOOM

/* cAnimDef, cAnimFrame, cChildAnimAttachment, cAnimBuild & VC9 override/child maps (auto-extracted in meta.inc) */
#define SJ_WCLI_ADEF_OFF_FRAMES_BEGIN        SJ_WCREND_WIN_OFF_ADEF_FRAMES_BEGIN
#define SJ_WCLI_ADEF_OFF_FPS                 SJ_WCREND_WIN_OFF_ADEF_FPS
#define SJ_WCLI_ADEF_OFF_NUM_FRAMES          SJ_WCREND_WIN_OFF_ADEF_NUM_FRAMES
#define SJ_WCLI_AFRAME_OFF_ELEMS_PTR         SJ_WCREND_WIN_OFF_AFRAME_ELEMS_PTR
#define SJ_WCLI_AFRAME_OFF_ELEM_COUNT        SJ_WCREND_WIN_OFF_AFRAME_ELEM_COUNT
#define SJ_WCLI_CANIM_OFF_ANIM_DEF           SJ_WCREND_WIN_OFF_CANIM_ANIM_DEF
#define SJ_WCLI_CANIM_OFF_BUILD              SJ_WCREND_WIN_OFF_CANIM_BUILD
#define SJ_WCLI_CANIM_OFF_PLAY_MODE          SJ_WCREND_WIN_OFF_CANIM_PLAY_MODE
#define SJ_WCLI_CANIM_OFF_RAW_TIME           SJ_WCREND_WIN_OFF_CANIM_RAW_TIME
#define SJ_WCLI_CANIM_OFF_COLOUR_XF          SJ_WCREND_WIN_OFF_CANIM_COLOUR_XF
#define SJ_WCLI_CANIM_OFF_HIDDEN_LAYERS      SJ_WCREND_WIN_OFF_CANIM_HIDDEN_LAYERS
#define SJ_WCLI_CANIM_OFF_SUB_BEGIN          SJ_WCREND_WIN_OFF_CANIM_SUB_BEGIN
#define SJ_WCLI_CANIM_OFF_SUB_END            SJ_WCREND_WIN_OFF_CANIM_SUB_END
#define SJ_WCLI_CANIM_OFF_OVR_MAP            SJ_WCREND_WIN_OFF_CANIM_OVR_MAP
#define SJ_WCLI_CANIM_OFF_CUSTOM_PTR         SJ_WCREND_WIN_OFF_CANIM_CUSTOM_PTR
#define SJ_WCLI_CANIM_OFF_ORDER0             SJ_WCREND_WIN_OFF_CANIM_ORDER0
#define SJ_WCLI_CANIM_OFF_ORDER1             SJ_WCREND_WIN_OFF_CANIM_ORDER1
#define SJ_WCLI_CANIM_OFF_ORDER2             SJ_WCREND_WIN_OFF_CANIM_ORDER2
#define SJ_WCLI_CANIM_OFF_ORDER3             SJ_WCREND_WIN_OFF_CANIM_ORDER3
#define SJ_WCLI_CANIM_OFF_LOCAL_XY           SJ_WCREND_WIN_OFF_CANIM_LOCAL_XY
#define SJ_WCLI_CANIM_OFF_TAIL_CMP           (SJ_WCREND_WIN_OFF_CANIM_LOCAL_XY + 0x08u)
#define SJ_WCLI_CANIM_OFF_SPEC_FLAG          SJ_WCREND_WIN_OFF_CANIM_SPEC_FLAG
#define SJ_WCLI_CANIM_OFF_FRAME_RANGE        SJ_WCREND_WIN_OFF_CANIM_FRAME_RANGE
#define SJ_WCLI_CANIM_OFF_NONPLAIN_FLAG      SJ_WCREND_WIN_OFF_CANIM_NONPLAIN_FLAG
#define SJ_WCLI_BUILD_OFF_TEX_BEGIN          SJ_WCREND_WIN_OFF_BUILD_TEX_BEGIN
#define SJ_WCLI_BUILD_OFF_TEX_END            SJ_WCREND_WIN_OFF_BUILD_TEX_END
#define SJ_WCLI_BUILD_OFF_VBO_ID             SJ_WCREND_WIN_OFF_BUILD_VBO_ID
#define SJ_WCLI_BUILD_OFF_SEC_VBO_ID         SJ_WCREND_WIN_OFF_BUILD_SEC_VBO_ID
#define SJ_WCLI_BUILD_OFF_TEX_READY          SJ_WCREND_WIN_OFF_BUILD_TEX_READY
#define SJ_WCLI_ASSET_OFF_BUILD_PTR          SJ_WCREND_WIN_OFF_ASSET_BUILD_PTR
#define SJ_WCLI_VBUF_OFF_VERT_COUNT          SJ_WCREND_WIN_OFF_VBUF_VERT_COUNT
#define SJ_WCLI_VBUF_OFF_VERT_STRIDE         SJ_WCREND_WIN_OFF_VBUF_VERT_STRIDE
#define SJ_WCLI_VBUF_OFF_VERT_FORMAT         SJ_WCREND_WIN_OFF_VBUF_VERT_FORMAT
#define SJ_WCLI_OVRNODE_OFF_FROM_HASH        0x018u /* VC9 map node _Myval.first.hash */
#define SJ_WCLI_OVRNODE_OFF_FLAGS            0x028u /* OverrideSymbol flags byte */
#define SJ_WCLI_OVRNODE_OFF_LIGHT_U8         0x029u /* OverrideSymbol light floor u8 */
#define SJ_WCLI_OVRNODE_OFF_COLOUR           0x02cu /* OverrideSymbol lazy colour transform */
#define SJ_WCLI_OVRNODE_OFF_BUILD_PTR        0x080u /* OverrideSymbol replacement build */
#define SJ_WCLI_OVRNODE_OFF_TO_HASH          0x098u /* OverrideSymbol replacement symbol hash */
#define SJ_WCLI_CMAPNODE_OFF_SYM_HASH        0x018u /* ChildAttachmentMap _Myval.first.hash */
#define SJ_WCLI_CMAPNODE_OFF_VEC_BEGIN       0x030u /* _Myval.second (SjMsvcProxyVec).begin */
#define SJ_WCLI_CMAPNODE_OFF_VEC_END         0x038u /* _Myval.second (SjMsvcProxyVec).end */
#define SJ_WCLI_CMAPNODE_OFF_IS_NIL          0x049u /* VC9 _Isnil for 48B pair<cHashedString, SjMsvcProxyVec> */

_Static_assert(SJ_WCLI_CMAPNODE_OFF_IS_NIL ==
               SJ_MSVC_TREE_ISNIL_OFF(sizeof(SjDstHashedString) + sizeof(SjMsvcProxyVec)),
               "ChildAttachmentMap VC9 _Isnil offset must equal 0x18 + 48 + 1 (0x49)");

/* Opt 8: cShaderStage, cUniformTable, cUniformStack, cUniformDef & cUniformBinding (auto-extracted in meta.inc) */
#define SJ_WCLI_STAGE_OFF_IDX_BEGIN          SJ_WCREND_WIN_OFF_STAGE_IDX_BEGIN
#define SJ_WCLI_STAGE_OFF_IDX_END            SJ_WCREND_WIN_OFF_STAGE_IDX_END
#define SJ_WCLI_UTABLE_OFF_STACKS_END        (SJ_WCLI_WIN_OFF_UNIFORM_STACKS_BEGIN + 0x08u)
#define SJ_WCLI_USTACK_STRIDE                0x090u /* sizeof(cUniformStack) */
#define SJ_WCLI_USTACK_OFF_ENTRIES           SJ_WCREND_WIN_OFF_USTACK_ENTRIES
#define SJ_WCLI_USTACK_OFF_DEPTH             SJ_WCREND_WIN_OFF_USTACK_DEPTH
#define SJ_WCLI_UTOP_OFF_VER                 0x000u /* uint32_t value version */
#define SJ_WCLI_UTOP_OFF_DATA_PTR            0x008u /* const float *value_data */
#define SJ_WCLI_UDEF_STRIDE                  0x048u /* sizeof(cUniformDef) */
#define SJ_WCLI_UDEF_OFF_TYPE                SJ_WCREND_WIN_OFF_UDEF_TYPE
#define SJ_WCLI_UDEF_OFF_ELEMS_BEGIN         SJ_WCREND_WIN_OFF_UDEF_ELEMS_BEGIN
#define SJ_WCLI_UDEF_OFF_ELEMS_END           SJ_WCREND_WIN_OFF_UDEF_ELEMS_END
#define SJ_WCLI_UDEF_OFF_BINDS_BEGIN         SJ_WCREND_WIN_OFF_UDEF_BINDS_BEGIN
#define SJ_WCLI_UDEF_OFF_BINDS_END           SJ_WCREND_WIN_OFF_UDEF_BINDS_END
#define SJ_WCLI_UBIND_STRIDE                 0x018u /* sizeof(cUniformBinding) */
#define SJ_WCLI_UBIND_OFF_HASH               SJ_WCREND_WIN_OFF_UBIND_HASH
#define SJ_WCLI_UBIND_OFF_VER                SJ_WCREND_WIN_OFF_UBIND_VER
#define SJ_WCLI_UBIND_OFF_GL_LOC             SJ_WCREND_WIN_OFF_UBIND_GL_LOC
#define SJ_WCLI_UNODE_OFF_HASH               SJ_WCREND_WIN_OFF_UNODE_HASH
#define SJ_WCLI_UNODE_OFF_SLOT_IDX           SJ_WCREND_WIN_OFF_UNODE_SLOT_IDX
#define SJ_WCLI_UNODE_OFF_NEXT               SJ_WCREND_WIN_OFF_UNODE_NEXT

/* --- Shared state & env helpers ----------------------------------------- */

static const SjWin64ClientRvas *g_cli_rvas = &g_sj_win64_client_rvas_active;
static uintptr_t         g_opt_exe_base = 0;
static sj_dst_opt_log_fn g_opt_log = NULL;
static int64_t           g_qpc_freq = 0;

static int sj_opt_env_is_disabled(const char *name)
{
  const char *v = getenv(name);
  return (v && strcmp(v, "0") == 0);
}

static int sj_opt_env_is_enabled(const char *name)
{
  const char *v = getenv(name);
  return v && strcmp(v, "1") == 0;
}

static inline int sj_is_pure_client(void)
{
  const uint8_t *net_mgr = SJ_ABI_RD(const uint8_t *, g_opt_exe_base, g_cli_rvas->g_netmgr);
  return (net_mgr != NULL && SJ_ABI_RD(uint8_t, net_mgr, SJ_WCLI_WIN_OFF_NETMGR_IS_SERVER) == 0);
}

static inline int sj_client_done_loading_map(void)
{
  const uint8_t *net_mgr = SJ_ABI_RD(const uint8_t *, g_opt_exe_base, g_cli_rvas->g_netmgr);
  return (net_mgr != NULL && SJ_ABI_RD(uint8_t, net_mgr, SJ_WCLI_WIN_OFF_NETMGR_DONE_LOADING_MAP) != 0);
}

#ifdef STARVEJIT_WIN64_CLI_UNIT_TEST
static int     g_sj_test_qpc_override = 0;
static int64_t g_sj_test_qpc_now = 0;
#endif

static inline int64_t sj_qpc_now(void)
{
#ifdef STARVEJIT_WIN64_CLI_UNIT_TEST
  if (g_sj_test_qpc_override)
    return g_sj_test_qpc_now;
#endif
  LARGE_INTEGER li;
  QueryPerformanceCounter(&li);
  return (int64_t)li.QuadPart;
}

/* --- Near Trampoline Island + Safe Detour / Vtable / Byte Patchers ------ */

#define SJ_OPT_ISLAND_SIZE   65536U
#define SJ_OPT_DETOUR_SLOT   64U
#define SJ_OPT_ISLAND_MIN_VA 0x100000UL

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
    if (near_addr > off + SJ_OPT_ISLAND_MIN_VA)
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
    g_opt_island = sj_opt_alloc_near_island(g_opt_exe_base + g_cli_rvas->island_anchor,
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

/* Note: Bullet physics (Opt 1 / Opt 9A), RM3 visibility short-circuit (Opt 2 /
   Opt 23), Matrix4x4 SSE2 (Opt 4), PostUpdateComponents (Opt 5 / Opt 30), and
   cSimulation::UpdateGC JIT budget reset (Opt 6) are unified in
   sj_dst_opt_win64_server.c via sj_dst_opt_win64_engine_init().
   This file installs ONLY client-only optimizations (Opt 3 NetPace+PhysDefer,
   Opt 7 BloomCull, Opt 8 UniformCache+BoneTrim) with zero hook overlap. */

#endif /* !SJ_BULLET_ADJ_UNIT_TEST */
