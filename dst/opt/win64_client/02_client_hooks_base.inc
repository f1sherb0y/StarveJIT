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
#define SJ_WCLI_BT_BODY_OFF_WORLD_ORIGIN     0x040u /* btRigidBody::m_worldTransform.m_origin (0x10 + 0x30) */
#define SJ_WCLI_BT_MSTATE_OFF_WORLD_ORIGIN   0x040u /* cPhysicsMotionState::m_worldTransform.m_origin (0x1400a61b0) */
#define SJ_WCLI_PHYS_WORLD_OFF_BT_WORLD      0x030u /* cPhysicsWorld::m_btDynamicsWorld */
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

/* cSimulation client pause flags (cSimulation::Update, adjacent to SJ_SIM_WIN_OFF_PAUSED 0x48) */
#define SJ_WCLI_SIM_OFF_SERVER_PAUSED        0x049u
#define SJ_WCLI_SIM_OFF_DEBUG_PAUSED         0x04au
#define SJ_WCLI_SIM_OFF_STEP_ONCE            0x04eu

/* cRenderer & cRenderState (verified in DrawPrimitive 0x140379e10 & DrawAnimFrame 0x1400f4f6f) */
#define SJ_WCLI_RENDERER_OFF_CUR_VBO0        0x010u /* cached stream-0 VBO id */
#define SJ_WCLI_RENDERER_OFF_RENDER_STATE    0x010u /* embedded cRenderState subobject */
#define SJ_WCLI_RENDERER_OFF_CUR_VBO1        0x014u /* cached stream-1 VBO id */
#define SJ_WCLI_RENDERER_OFF_CUR_IBO         0x020u /* cached GL_ELEMENT_ARRAY_BUFFER id */
#define SJ_WCLI_RENDERER_OFF_CUR_SHADER_ID   0x02cu /* active shader resource handle */
#define SJ_WCLI_RENDERER_OFF_STENCIL_TEST    0x11cu /* uint8_t stencil test enabled */
#define SJ_WCLI_RENDERER_OFF_STENCIL_WRITE   0x11du /* uint8_t stencil write enabled */
#define SJ_WCLI_RENDERER_OFF_STENCIL_FUNC    0x120u /* uint32_t stencil func */
#define SJ_WCLI_RENDERER_OFF_DEPTH_WRITE     0x13du /* uint8_t depth write mask */
#define SJ_WCLI_RENDERER_OFF_BLEND_MODE      0x140u /* uint32_t blend preset */
#define SJ_WCLI_RENDERER_OFF_SCISSOR_W       0x16cu /* uint32_t scissor width */
#define SJ_WCLI_RENDERER_OFF_SCISSOR_H       0x170u /* uint32_t scissor height */
#define SJ_WCLI_RENDERER_OFF_CULL_MODE       0x174u /* uint32_t face cull mode */
#define SJ_WCLI_RENDERER_OFF_RES_MGR_UPLOAD  0x1a8u /* upload resource manager ptr */
#define SJ_WCLI_RENDERER_OFF_RES_MGR_DRAW    0x1b8u /* draw resource manager ptr */
#define SJ_WCLI_RSTATE_OFF_APPLIED_PROG      0x018u /* cRenderState::mAppliedProgram */
#define SJ_WCLI_RSTATE_OFF_DESIRED_PROG      0x01cu /* cRenderState::mDesiredProgram */

/* cRenderAnimData (verified in cRenderAnimData::Render) */
#define SJ_WCLI_RANIM_OFF_WORLD_MAT          0x018u /* Matrix4x4 mWorldMatrix */
#define SJ_WCLI_RANIM_OFF_BLOOM_INTENSITY    0x0a8u /* float mBloomIntensity */
#define SJ_WCLI_RANIM_OFF_ANIM_DEF           0x0b0u /* const cAnimDef *mAnimDef */
#define SJ_WCLI_RANIM_OFF_PLAY_MODE          0x0c0u /* uint32_t mPlayMode */
#define SJ_WCLI_RANIM_OFF_RAW_TIME           0x0c4u /* float mAnimTime */
#define SJ_WCLI_RANIM_OFF_WHILE_PAUSED       0x0c8u /* uint8_t mAnimateWhilePaused */
#define SJ_WCLI_RANIM_OFF_BLOOM_HANDLE       0x0d0u /* int32_t mBloomHandle (-1 if none) */
#define SJ_WCLI_RANIM_OFF_DRAWABLE_KEY       0x128u /* uintptr_t source cDrawableAnim* */
#define SJ_WCLI_RANIM_OFF_DEPTH_WRITE        0x131u /* uint8_t mDepthWrite */
#define SJ_WCLI_RANIM_OFF_HIDDEN_LAYERS      0x140u /* SjMsvcProxyVec mHiddenLayers (a5 in DrawAnimFrame) */
#define SJ_WCLI_RANIM_OFF_FLOAT_GUARD_REL    0x0b8u /* (a5 - 0xb8) == render_anim + 0x88 float-FX guard */
#define SJ_WCLI_RANIM_OFF_HAS_BLOOM_FLAG     0x1c3u /* uint8_t mHasBloom */
#define SJ_WCLI_RANIM_OFF_BLOOM_SYMS         0x1f8u /* bloom symbol mask / count */

/* cVFXEffect, cVFXEffectDef, cImageDrawable & cImageDef (verified at 0x1400b4a64) */
#define SJ_WCLI_VFX_OFF_WORLD_MAT            0x018u
#define SJ_WCLI_VFX_OFF_DEF_PTR              0x060u
#define SJ_WCLI_VFX_OFF_PARTICLE_COUNT       0x06cu
#define SJ_WCLI_VFX_OFF_POSITIONS_PTR        0x080u
#define SJ_WCLI_VFXDEF_OFF_LOCAL_SPACE       0x041u
#define SJ_WCLI_VFXDEF_OFF_BLOOM             0x042u
#define SJ_WCLI_IMGDRAW_OFF_DEF_PTR          0x018u
#define SJ_WCLI_IMGDEF_OFF_BLOOM             0x035u

/* cAnimDef, cAnimFrame, cChildAnimAttachment (0x120B), cAnimBuild & VC9 override/child maps */
#define SJ_WCLI_ADEF_OFF_FRAMES_BEGIN        0x008u /* cAnimFrame *frames_begin */
#define SJ_WCLI_ADEF_OFF_FPS                 0x010u /* float fps */
#define SJ_WCLI_ADEF_OFF_NUM_FRAMES          0x038u /* uint32_t num_frames */
#define SJ_WCLI_AFRAME_OFF_ELEMS_PTR         0x018u /* const cAnimElement *elements */
#define SJ_WCLI_AFRAME_OFF_ELEM_COUNT        0x020u /* uint32_t elem_count */
#define SJ_WCLI_CANIM_OFF_ANIM_DEF           0x000u /* const cAnimDef *anim_def */
#define SJ_WCLI_CANIM_OFF_BUILD              0x008u /* const cAnimBuild *build */
#define SJ_WCLI_CANIM_OFF_PLAY_MODE          0x010u /* uint32_t play_mode */
#define SJ_WCLI_CANIM_OFF_RAW_TIME           0x014u /* float raw_time */
#define SJ_WCLI_CANIM_OFF_COLOUR_XF          0x01cu /* 80B lazy colour transform */
#define SJ_WCLI_CANIM_OFF_HIDDEN_LAYERS      0x070u /* SjMsvcProxyVec hidden_layers (recursive a5) */
#define SJ_WCLI_CANIM_OFF_SUB_BEGIN          0x078u /* nested child vector begin */
#define SJ_WCLI_CANIM_OFF_SUB_END            0x080u /* nested child vector end */
#define SJ_WCLI_CANIM_OFF_OVR_MAP            0x0a0u /* override map ptr */
#define SJ_WCLI_CANIM_OFF_CUSTOM_PTR         0x0b8u /* custom effect ptr */
#define SJ_WCLI_CANIM_OFF_ORDER0             0x0c0u
#define SJ_WCLI_CANIM_OFF_ORDER1             0x0d0u
#define SJ_WCLI_CANIM_OFF_ORDER2             0x0e0u
#define SJ_WCLI_CANIM_OFF_ORDER3             0x0f0u
#define SJ_WCLI_CANIM_OFF_LOCAL_XY           0x100u /* float local_xy[2] */
#define SJ_WCLI_CANIM_OFF_TAIL_CMP           0x108u /* 18B render-flag tail */
#define SJ_WCLI_CANIM_OFF_SPEC_FLAG          0x114u
#define SJ_WCLI_CANIM_OFF_FRAME_RANGE        0x11au /* uint16_t frame_range */
#define SJ_WCLI_CANIM_OFF_NONPLAIN_FLAG      0x11bu
#define SJ_WCLI_BUILD_OFF_TEX_BEGIN          0x058u /* atlas texture handles begin */
#define SJ_WCLI_BUILD_OFF_TEX_END            0x060u /* atlas texture handles end */
#define SJ_WCLI_BUILD_OFF_VBO_ID             0x080u /* primary POS2D_UV VBO handle */
#define SJ_WCLI_BUILD_OFF_SEC_VBO_ID         0x084u /* secondary FastAnim VBO handle */
#define SJ_WCLI_BUILD_OFF_TEX_READY          0x0a8u /* uint8_t textures uploaded */
#define SJ_WCLI_ASSET_OFF_BUILD_PTR          0x050u /* cAnimAsset::mBuild */
#define SJ_WCLI_VBUF_OFF_VERT_COUNT          0x008u /* cVertexBuffer::mVertexCount */
#define SJ_WCLI_VBUF_OFF_VERT_STRIDE         0x00cu /* cVertexBuffer::mStride */
#define SJ_WCLI_VBUF_OFF_VERT_FORMAT         0x014u /* cVertexBuffer::mFormat */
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

/* Opt 8: cShaderStage, cUniformTable, cUniformStack, cUniformDef & cUniformBinding */
#define SJ_WCLI_STAGE_OFF_IDX_BEGIN          0x040u /* uint32_t *uniform_indices_begin */
#define SJ_WCLI_STAGE_OFF_IDX_END            0x048u /* uint32_t *uniform_indices_end */
#define SJ_WCLI_UTABLE_OFF_STACKS_END        0x8390u /* SJ_WCLI_WIN_OFF_UNIFORM_STACKS_BEGIN + 0x08 */
#define SJ_WCLI_USTACK_STRIDE                0x090u /* sizeof(cUniformStack) */
#define SJ_WCLI_USTACK_OFF_ENTRIES           0x008u /* 16B stack entries base */
#define SJ_WCLI_USTACK_OFF_DEPTH             0x088u /* uint32_t stack depth */
#define SJ_WCLI_UTOP_OFF_VER                 0x000u /* uint32_t value version */
#define SJ_WCLI_UTOP_OFF_DATA_PTR            0x008u /* const float *value_data */
#define SJ_WCLI_UDEF_STRIDE                  0x048u /* sizeof(cUniformDef) */
#define SJ_WCLI_UDEF_OFF_TYPE                0x000u /* int32_t uniform type */
#define SJ_WCLI_UDEF_OFF_ELEMS_BEGIN         0x010u /* element descriptors begin */
#define SJ_WCLI_UDEF_OFF_ELEMS_END           0x018u /* element descriptors end */
#define SJ_WCLI_UDEF_OFF_BINDS_BEGIN         0x030u /* cUniformBinding *begin */
#define SJ_WCLI_UDEF_OFF_BINDS_END           0x038u /* cUniformBinding *end */
#define SJ_WCLI_UBIND_STRIDE                 0x018u /* sizeof(cUniformBinding) */
#define SJ_WCLI_UBIND_OFF_HASH               0x000u /* uint32_t uniform_hash */
#define SJ_WCLI_UBIND_OFF_VER                0x010u /* uint32_t last_applied_ver */
#define SJ_WCLI_UBIND_OFF_GL_LOC             0x014u /* int32_t gl_location */
#define SJ_WCLI_UNODE_OFF_HASH               0x000u /* uint32_t hash */
#define SJ_WCLI_UNODE_OFF_SLOT_IDX           0x004u /* uint32_t slot_idx */
#define SJ_WCLI_UNODE_OFF_NEXT               0x008u /* const cUniformBucketNode *next */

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
