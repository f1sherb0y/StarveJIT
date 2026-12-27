# StarveJIT DST C++ Engine Optimizer Slices (`dst/opt/`)

Each `dst/opt/sj_dst_opt_*.c` is a thin **single-TU unity driver** that `#include`s ordered `.inc` slices below. Keeping all slices in one translation unit guarantees bit-identical `.text` machine code (preserving `static` globals, `static inline`/`always_inline`, `-fPIC` RIP-relative addressing, and `target("no-sse")` XMM purity).

## Unified Cross-Platform ABI Layer & 19-Class `meta.inc` Offset Pipeline

All Linux and Win64 engine optimizer slices share two authoritative ABI headers:

- **`dst/opt/sj_dst_abi.h`** — Unified Klei C++ ABI, STL container & typed byte-offset accessor layer (`SJ_ABI_RD`, `SJ_ABI_WR`, `SJ_ABI_PTR`, `SJ_ABI_CPTR`, `sj_abi_rd_*`/`sj_abi_wr_*`), compile-time `_Static_assert`-verified GCC `libstdc++` vs MSVC 9.0 (VC9 x64) container layouts (`SjGccVec`/`SjMsvcProxyVec`, `SjGccRbTreeHeader`/`SjMsvcTreeHeader` + `SjMsvcMapNode16` `is_nil @ +0x29` + `sj_msvc_map16_{first,next}`, `SjGccSsoStr`/`SjMsvcSsoStr`), and shared Klei runtime headers (`SjLunaUserdata`, `SjLunaRegSysV`/`SjLunaRegMsvc`, `SjEntityProxy`, `SjComponentProxy`, `SjDstHashedString`, `SjDstTagSet`, `SjDstSpatialCell`).
- **`dst/builds/<build>/meta.inc` (via `dst/builds/active_meta.inc`)** — Auto-generated, disassembler-verified field offsets across all supported DST builds (`768999`, `768736`, `768513`, `765779`) for the 19 core C++ classes (`cEntity`, `cTransformComponent`, `cPhysicsComponent`, `cAnimStateComponent`, `cDrawableAnim`, `cEntityManager`, `cNetworkComponent`, `cNetVar`, `cSoundEmitterComponent`, `cLightComponent`, `cFollowerComponent`, `cMiniMapEntityComponent`, `cUITransformComponent`, `SpatialHash`, `cSimulation`, `btRigidBody`, `btDiscreteDynamicsWorld`, `btBroadphaseProxy`, and `cWin64Client`), exposed as `SJ_<CLASS>_{LIN,WIN,}_OFF_<FIELD>`.
- **`dst/opt/sj_dst_opt_win64_engine.h`** — Canonical public header for the **Unified Dual-Profile Win64 Engine** (`dst/opt/sj_dst_opt_win64_server.c` -> `dst/opt/win64_engine/`), which runs on **both** `dontstarve_steam_x64.exe` (Client / Self-Hosted / DSA) and `dontstarve_dedicated_server_nullrenderer_x64.exe` (Dedicated Server). `dst/opt/sj_dst_opt_win64_server.h` forwards cleanly to `sj_dst_opt_win64_engine.h` for 100% backward compatibility with existing callers and unit tests.

## Linux Dedicated Server (`dst/opt/sj_dst_opt_linux.c` -> `dst/opt/linux/`, 26 slices)

| Slice | Lines | Opts / Subsystems |
|---|---:|---|
| `01_base_and_rvas.inc` | 387 | `sj_dst_abi.h` + `active_{meta,linux_rvas}.inc`, `SJ_LA_*` sub-struct layouts, base includes & helpers |
| `02_patch_infra.inc` | 759 | Shared state, trampoline/detour/vtable patcher, Opt 1–3 |
| `03_unit_kernels_r22_r34.inc` | 2,292 | Unit-testable kernels: Rounds 22–28, 33B, 34B (Opts 64A–75D) |
| `04_unit_kernels_r19_r21_r29.inc` | 1,389 | Unit-testable kernels: Rounds 19–21, 29 (Opts 62A–72D) |
| `05_entity_postupdate_btadj.inc` | 1,886 | Opt 4 (`PostUpdateComponents`), Opt 5 (Bullet adj), Opt 6 (`SpatialHash::UpdatePosition`) |
| `06_guid_rm3_vismask.inc` | 1,807 | Opt 7 (`GetEntityByGUID`), Opt 8 (64-slot `UpdateReplicaVisibilityMask` + RM3) |
| `07_netvar_dirty_bitset.inc` | 1,105 | Opt 10 (`cEntity` NetVar dirty bitset + `0x1a9=0x02` re-arm) |
| `08_netvar_rbtree_and_events.inc` | 2,698 | Opt 74A side-buffer, Opt 53D `net_ushortarray`, RB-tree slabs, dirty-event filters |
| `09_netvar_dispatch_tiles.inc` | 1,846 | Opt 52/56 event dispatch, Opt 11 (`cNetworkTileChunk`), Opt 12 (headless AnimState) |
| `10_db_core_leaves.inc` | 2,105 | Opt 13/27/35 Direct-Bridge core kernels & core leaf wrappers |
| `11_db_specs_and_index_cache.inc` | 1,261 | `g_dst_direct_specs[]`, Opt 41 `PostSpawn`, Opt 35 `AnimState`, Opt 62A/64A `__index` cache |
| `12_db_ext_leaves.inc` | 1,705 | Extended Direct-Bridge leaves & specs (Rounds 17–34, Opts 60D–75) |
| `13_db_register_and_tvalue.inc` | 1,406 | Opt 73E zero-Lua-API TValue hooks + `sj_dst_opt_linux_register_direct()` |
| `14_entity_lifecycle_empu.inc` | 2,198 | Opt 14 (`FixedUpdate`), Opt 15/16 (`RM3`/`mAwakeEntities`), Opt 46B/C, Opt 69C (`EMPU v6`) |
| `15_spatial_findentities.inc` | 1,585 | Opt 17/60A/B/61C–D/73B/74D-2 (`SpatialHash`/`FindEntities` scan, tag cache, sort & Ents gather) |
| `15b_spatial_broadphase.inc` | 1,183 | Opt 44/48B (`QueryTwoCircles` & `CheckSleepers`), Opt 18 (`cPhysicsComponent` deferred broadphase), Opt 20B |
| `16_luna_proxies_sleep.inc` | 1,626 | Opt 23/64B/65A–D/66C-1 C++ proxies (`HasTag`, `FindBuild`/`FindAnim`, `SetCollisionMask`, `IsClear`, `SetParent`), Opt 66B/67C 33 Luna thunks |
| `16b_sleep_and_bullet_slab.inc` | 1,260 | Opt 66A 16B-aligned Bullet size-class slab allocator, Opt 20A/46A/54A/70D `OnPhysicsWake` fast-skip, Opt 71B `ServerSleepPred` & `SetSleeping` |
| `17a_wake_pacing.inc` | 1,799 | Opt 20C (synchronous wake and sleep no-op checks), Opt 67A/71E/75C RM3 serialize & `0x1a9=0x02` re-arm |
| `17b_bt_step_st.inc` | 2,050 | Bullet single-thread step/narrowphase/AABB (Opts 67B/68C/69B/70A/74B-1/21) |
| `18_bullet_mt_narrowphase.inc` | 1,764 | Opt 42 worker pool, stackless `btQuantizedBvh`, fused narrowphase, Opt 42C parallel pairs |
| `19a_bullet_mt_solver.inc` | 1,721 | Opt 42D/55D/71C-2/72A-5/73D-4 128-color giant-island solver |
| `19b_bullet_mt_broadphase.inc` | 1,354 | Opt 59D-1 motion sync, parallel `btDbvt`, `phys-mask-inplace`, `updateAabbs` |
| `20a_transform_netvar_nodes.inc` | 2,546 | Opt 22 (`Transform`), Opt 24/25/39 (`cNetVar`), Opt 26–33 (`cNode`/`NetworkIDManager`) |
| `20b_entity_add_spawn_io.inc` | 2,585 | Opt 34B (`Entity:Add*`), Opt 36 (`SpawnPrefab`/`CreateEntity`), `mmap` ZIP/DiskFS |
| `21_profiler_aba_init.inc` | 1,854 | Track 16B C++ sub-zone profiler, Round 34B installers, `lua_close` ABA hook, `sj_dst_opt_linux_init()` |

## Win64 Unified Dual-Profile Engine (`dst/opt/sj_dst_opt_win64_server.c` / `sj_dst_opt_win64_engine.h` -> `dst/opt/win64_engine/`)

| Slice | Lines | Opts / Subsystems |
|---|---:|---|
| `01_layouts_and_patch.inc` | 788 | `sj_dst_abi.h` + `meta.inc` MSVC x64 ABI proofs, `SJ_WIN_*_OFF_*` sub-struct layouts, `g_srv_rvas`, safe Win64 detour/vtable infra |
| `02_bullet_core_and_math.inc` | 1,099 | Opt 1A/D/E (Bullet adj/substep/slab), Opt 2/28 (JIT budget), Opt 3 (Mat4), Opt 4/32 (`StringHash`) |
| `03_entity_and_spatial.inc` | 1,909 | Opt 5 (`PostUpdateComponents`), Opt 6 (`GetEntityByGUID`), Opt 7/8/26 (`SpatialHash`/`FindEntities` v5) |
| `04_luna_thunks.inc` | 790 | Opt 9 v3 (Zero-Lua-API 33 `Luna<T>::thunk` cached-MT dispatch + Opt 27) |
| `05_db_core_leaves.inc` | 1,699 | Opt 10 core Win64 Direct-Bridge leaves + Opt 64A/62A kernels |
| `06_db_ext_leaves.inc` | 1,995 | Guarded Physics/Entity/Wave 3–12 Direct-Bridge leaves + STARVEJIT-31 guards |
| `07_db_register.inc` | 903 | `sj_dst_opt_win64_server_register_direct()` spec tables & registration |
| `08_zip_anim_proxies.inc` | 1,400 | Opt 11 (Win32 mmap ZIP), Opt 12 (`FindBuild`/`FindAnim`), Opt 13 (9 fast C++ proxies) |
| `09_rm3_and_netvars.inc` | 1,450 | Opt 14 (RM3 v4 11-class clean-entity skip + `0x1c1=0x02` re-arm), Opt 15 (`Update`/`WallUpdate`), Opt 16 (`nv-lua-set-fast`) |
| `10_bullet_pipeline_and_vismask.inc` | 2,046 | Opt 17–22 (Bullet pipeline), Opt 23 (`RM3::SetVisibilityMask`) |
| `11_epochs_and_init.inc` | 735 | Opt 26 mutation-safe epoch hooks, client coordination, unified `sj_dst_opt_win64_engine_init()` |

## Win64 Client-Only (`dst/opt/sj_dst_opt_win64.c` -> `dst/opt/win64_client/`)

| Slice | Lines | Opts / Subsystems |
|---|---:|---|
| `01_host_kernels.inc`, `sj_fps_tween_kernels.h` | 1,669 | Host-runnable pure-C unit kernels (Bullet adj, Opt 7 BloomCull, Opt 8 UniformCache, Opt 9A, Opt 9/10 FPS & polar-affine tweening) |
| `02_client_hooks_base.inc` | 425 | `sj_dst_abi.h` + `SJ_WCLI_*` client sub-struct layouts, per-build client RVAs, detour/trampoline patcher, shared hook state |
| `03_opt3_netpace.inc` | 1,525 | Opt 3 (`OnFramePacket` strictly-FIFO NetPace + `PhysDefer` frame-budgeted Bullet wake) |
| `04_opt7_8_bloom_gles2_init.inc`, `sj_fps_tween_win64.h` | 2,184 | Opt 7 (Bloom occluder culling), Opt 8 (GLES2 uniform cache + bone trim), Opt 9 (FPS unlock + EGL VSync + adaptive budgets), Opt 10 (C++ sub-frame animation tweening), `sj_dst_opt_win64_install()` |
| `sj_anim_playback_win64.h` | 177 | Opt 10 playback controls and pause handling |
| `sj_anim_mesh_win64.h` | 1,548 | Opt-in mesh cache, symbol effects and child draws |
| `sj_anim_mesh_gl_win64.h` | 325 | GL buffers, shaders and saved rendering state |
| `sj_anim_stencil_win64.h` | 899 | Stencil and optional whole-object opacity passes |

Each supported build has its own client bindings in `dst/builds/<build>/win64_client.inc`. The shared Windows entry selects one matching role and build. The cache and renderbuffer cleanup are independently opt-in. See [client options](../../docs/env-vars.md).
