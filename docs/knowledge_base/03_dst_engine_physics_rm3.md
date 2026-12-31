# 03 — DST C++ Engine Internals: Entity Lifecycle, `SpatialHash`/`cTagSet`, Bullet Physics, Direct-Bridge & RM3 Replication

> **Part of the [StarveJIT Engineering Knowledge Base](README.md).** Read this document before editing `dst/opt/linux/`, `dst/opt/win64_engine/`, `dst/opt/common/`, `dst/opt/sj_dst_abi.h`, `dst/opt/sj_dst_find_order.h`, or `tools/verify_bin_cfg.py`.

---

## Part A: Undocumented Klei DST C++ Engine Mechanisms

### A.1 Dual-ABI C++ Runtime & STL Memory Layouts (`dst/opt/sj_dst_abi.h`)

Klei ships Linux 64-bit (`dontstarve_dedicated_server_nullrenderer_x64`) built with **GCC / Itanium C++ ABI / `libstdc++` (SysV AMD64)** and Windows 64-bit (`dontstarve_dedicated_server_nullrenderer_x64.exe` & `dontstarve_steam_x64.exe`) built with **Visual Studio 2008 / MSVC 9.0 (`MSVCR90.dll`, Win64 ABI)** with VC9 `_Container_base` / Klei stateful allocator proxies enabled (`_HAS_ITERATOR_DEBUGGING=0`, `_SECURE_SCL` proxy pointer at `+0x00`).

| Construct | Linux x64 (`GCC / libstdc++ / Itanium`) | Win64 (`MSVC 9.0 / MSVCR90.dll`) | Critical Engine Invariant |
|---|---|---|---|
| `std::vector<T*>` | `SjGccVec` (**24B**): `[begin @ +0x00, end @ +0x08, cap @ +0x10]` | `SjMsvcProxyVec` (**32B**): `[alloc_proxy @ +0x00, begin @ +0x08, end @ +0x10, cap @ +0x18]` (raw 24B sub-slices `SjMsvcRawVec` exist inside some custom structs) | Never cast a Win64 `std::vector` base directly to `[begin, end, cap]`; `+0x00` is the VC9 `_Container_proxy*`. |
| `std::map` / `std::set` RB-Tree Header | `SjGccRbTreeHeader` (**40B**): embedded sentinel `SjGccRbNode` at `+0x08` (`color @ +0x08`, `parent/root @ +0x10`, `leftmost @ +0x18`, `rightmost @ +0x20`) + `node_count @ +0x28` (relative to tree base with 8B compare padding) | `SjMsvcProxyTree` (**24B**): `[alloc_proxy @ +0x00, _Myhead* @ +0x08, _Mysize @ +0x10]` (`_Myhead` is a heap-allocated nil sentinel node: `_Myhead->parent = root`, `_Myhead->left = leftmost`) | Linux empty tree has `root == NULL` and sentinel `&hdr->header`; Win64 empty tree has `_Myhead->parent->_Isnil != 0` (`_Mysize == 0`). |
| `std::map` RB-Tree Node (16B value, e.g. `mNetVars`) | `SjGccRbNode` (**32B** header + payload @ `+0x20`): `[u64 color @ +0x00, parent @ +0x08, left @ +0x10, right @ +0x18, key @ +0x20, val @ +0x28]` | `SjMsvcMapNode16` (**48B = `0x30`**): `[left @ +0x00, parent @ +0x08, right @ +0x10, key @ +0x18, val @ +0x20, u8 color @ +0x28, u8 is_nil @ +0x29]` | **VC9 `_Isnil` trap**: child links of leaves point back to `_Myhead`, **NOT `NULL`**! Traversal MUST terminate on `node->is_nil != 0` (`offset = 0x18 + sizeof(_Myval) + 1`: `+0x29` for 16B map pairs, `+0x41` for 40B `std::set<std::string>`). |
| `std::string` (SSO) | `SjGccSsoStr` (**32B**): `[data* @ +0x00, len @ +0x08, local_buf[16]/cap @ +0x10]`; `data` always points to active chars | `SjMsvcSsoStr` (**40B**): `[alloc_proxy @ +0x00, bx.buf[16]/bx.ptr @ +0x08, size @ +0x18, res @ +0x20]`; heap ptr iff `res >= 16` | Reading `bx.ptr` unconditionally on Win64 crashes on strings `< 16` bytes (`sj_msvc_sso_cstr`). |
| C++ Vtable Slots & `Luna<T>` Reg Entry | Itanium emits **2 destructor vtable slots** (`complete dtor`, `deleting dtor`). `SjLunaRegSysV` is **32B** (`name`, 16B PMF `{fn_or_voff_plus_1, this_adj}`, `sfunc`; odd bit 0 = virtual vtable byte offset + 1). | MSVC emits **1 scalar deleting destructor vtable slot**. `SjLunaRegMsvc` is **24B** (`name`, 8B thunk/fn `mfunc`, `sfunc`). | Every post-dtor `cEntityComponent` vtable index shifts by `-1` on Win64 (`SJ_ABI_PICK(sysv, msvc)`): `PostUpdate` = `5 / 4`, `GetTypeId` = `7 / 6`, `Serialize` = `9 / 8`, `PostSerialize` = `11 / 10`, `GetNetworkInterface` = `17 / 16`. |

---

### A.2 `Luna<T>`, `cEntityLuaProxy`, `cComponentLuaProxy<T>`, and `cEntityManager` Lifecycle

1. **`Luna<T>` Userdata Layout (`SjLunaUserdata`, 24B on both ABIs)**:
   - `[+0x00] void *obj` (pointer to `cEntityLuaProxy`, `cComponentLuaProxy<T>`, `cNetVar*`, `SimProxy`, etc.)
   - `[+0x08] const char *const *class_tag` (`&Luna<T>::className` in `.data`/`.rdata`, used for type verification against `LUA_REGISTRYINDEX[className]`)
   - `[+0x10] uint8_t gc_collect` (`1` = `__gc` deletes `obj`)
   - `[+0x14] uint32_t alloc_seq`
   - Stock `Luna<T>::thunk` reads `lua_touserdata(L, 1)`, checks its metatable against `luaL_getmetatable(L, className)`, reads the `SjLunaReg*` lightuserdata from `upvalue(1)`, shifts the Lua stack via `lua_remove(L, 1)` (O(Nargs) `TValue` move!), and invokes the C++ PMF (`obj->*mfunc(L)`).

2. **Generation-Stamped Safe Lua Proxies (`SjEntityProxy` vs `SjComponentProxy`)**:
   - `cEntityLuaProxy` (`SjEntityProxy`, **24B**, **no vtable**): `[cEntity *ent @ +0x00, cSimulation *sim @ +0x08, uint32_t guid @ +0x10, uint32_t sim_step @ +0x14]`.
   - `cComponentLuaProxy<T>` (`SjComponentProxy`, **32B**, **has vtable at `+0x00`**): `[vtbl @ +0x00, cEntityComponent *comp @ +0x08, cSimulation *sim @ +0x10, uint32_t guid @ +0x18, uint32_t sim_step @ +0x1c]`.
   - **Lazy Generation Validation**: `cSimulation::mSimStep` (`SJ_SIM_OFF_SIM_STEP`: `+0x104` Linux / `+0x120` Win64) increments only when entities are retired/flushed (`FlushPendingEntities`). When `sim->mSimStep == proxy->sim_step`, `proxy->ent` / `proxy->comp` is trusted in O(1). When `sim->mSimStep > proxy->sim_step`, stock re-checks `ent->mGUID == proxy->guid` (for components, `comp->mOwnerEnt->mGUID == proxy->guid`); on mismatch, stock `ComponentProxy::Validate` logs `"Stale Component Reference"` and zeroes `proxy->comp = NULL`.
   - **Same-Tick Retirement Subtlety (`Entity:IsValid` vs `Entity:Retire`)**:
     - Calling `inst:Remove()` -> `inst.entity:Retire()` sets `ent->mRetired = 1` (`SJ_ENT_OFF_RETIRED`: `+0x1f4` Linux / `+0x20c` Win64) immediately, removes components/children/followers/network, and queues `ent` into `cEntityManager::mRetiredEntities`, **WITHOUT changing `ent->mGUID` or `sim->mSimStep` until `FlushPendingEntities` at end of tick**!
     - Therefore, `Entity:IsValid()` MUST check **both** `sj_ent_resolve(proxy) != NULL` **AND** `ent->mRetired == 0`! Checking only GUID validity returns `true` for an entity retired earlier in the same tick, crashing mods/prefabs that access already-stripped components.
     - Conversely, vanilla Klei `cEntity::Retire` itself forgets to early-out if `mRetired` is already set or if a second stale proxy retires a recycled chunk in the same tick (`STARVEJIT-2R`).

3. **`cEntity::mComponents` Sorted TypeId Vector**:
   - `cEntity::mComponents` (`SJ_ENT_OFF_COMPS_BEGIN/END`) is a `std::vector<cEntityComponent*>` kept **strictly sorted ascending by 32-bit `vtable->GetTypeId()`** (compile-time SDBM/CRC hashes such as `PhysicsWaker = 0x248c82c7`, `Transform = 0x36e2166c`, `Network = 0x64d5c3ee`, `UITransform = 0xd74dae38`, `Physics = 0xea2ffc07`) and queried via `std::lower_bound`.
   - Across all C++ components on Dedicated Server, **only `cSoundEmitterComponent` and `cFollowerComponent` have non-noop `PostUpdate`** (all other pools point `vtbl[PostUpdate]` to `comp_postupdate_noop`). Similarly, `cTransformComponent::Update` / `WallUpdate` is a pure no-op whenever client interpolation queues (`+0x1a0`, `+0x1a8`) are `NULL`.

4. **`cEntityManager::FlushPendingEntities` 4-Phase Pipeline & Sleep Hysteresis**:
   - **Phase A (Spawn / Move / Sleep Evaluation)**: Evaluates `ServerSleepPred` against active player positions with hysteresis radii **`wake_r = 64.0f` (`r^2 = 4096`)** and **`sleep_r = 76.8f` (`r^2 = 5898.24`)**. Entities whose parent chain reaches a `player_ent` (inventory/equipped items) are forced awake regardless of world distance. Also computes the 64-bit per-client `cNetworkComponent::mVisibilityMask` (`+0x60` Linux / `+0x58` Win64). Transitioning `mSleeping` (`+0x1ac` Linux / `+0x1c4` Win64) invokes `_G.OnEntityWake(guid)` / `_G.OnEntitySleep(guid)` in Lua.
   - **Phase B**: Inserts newly woken entities into `mAwakeEntities`.
   - **Phase C**: Runs `cEntityComponent::OnPostFlush` across flushed entities.
   - **Phase D (Retirement Compaction)**: Sorts retired entities, bulk-removes them from `mEntities` (GUID-sorted vector), `mAwakeEntities`, per-type `mComponentLists` (split active/sleeping pools where `pool[is_split] != 0`), `SpatialHash`, and RM3 `OrderedList`s, marks `ent->mGUID = 0xffffffffu`, increments `sim->mSimStep`, and frees `cEntity`.

5. **Allocator Architecture (`STARVEJIT_DST_OWN_ALLOC`, `KleiMalloc`, `mallopt`, Custom C++ Slabs — No `mimalloc`)**:
   - **Verified git/codebase fact**: `mimalloc` is **never** used anywhere in StarveJIT's git history or source tree.
   - Instead, StarveJIT avoids allocator contention via four mechanisms:
     1. **`STARVEJIT_DST_OWN_ALLOC=1` (default on both Linux & Win64 injectors)**: Routes the LuaJIT VM through StarveJIT's internal 25-size-class (`16B..1536B`) 2 MB THP (`mmap` / `VirtualAlloc`) slab allocator instead of Klei's tracked `KleiLuaAlloc` (`realloc` wrapper at `0x1a4c60`).
     2. **Opt 75D-2 `KleiMalloc` Fast-Tail Bypass**: When Klei's engine `track_flag == 0`, bypasses Klei's tracking wrapper straight to `malloc`/`free`, plus Linux glibc `mallopt()` tuning (`M_TRIM_THRESHOLD = 128 MB`, `M_TOP_PAD = 32 MB`, `M_MMAP_THRESHOLD = 64 MB`, commit `a7e2444`) to stop `brk`/`madvise` page-fault thrashing.
     3. **Dedicated C++ Engine Slabs**: 64B-aligned `{64..512B}` contiguous `VirtualAlloc` Bullet arena + 32B-aligned `{64, 80, 128, 256, 672B}` `SjBtAlignedSlab` (`btAlignedAllocInternal` `.data` swap), `cNetVar` `{64B, 96B}` + 64B event-string + 48B RB-node slabs, and 32B `cComponentLuaProxy` / 24B `cEntityLuaProxy` pools.

---

### A.3 `cTagSet`, `HashedString`, `SpatialHash`, and `FindEntities` Tie-Breaking

1. **`HashedString` & Case-Folded SDBM Hash (`sj_common_klei_string_hash`)**:
   - `SjDstHashedString` (16B): `{ uint32_t hash; uint32_t pad; const char *str; }`.
   - Hash formula: `h = 0; for each char c: h = (uint32_t)(int32_t)fold(c) + (h << 6) + (h << 16) - h` (`h * 65599 + fold(c)`), folding ASCII `'A'..'Z'` to `'a'..'z'`.
   - **Cross-OS Non-ASCII Quirk**: For bytes `>= 0x80`, MSVC Win64 sign-extends `(int8_t)uc` directly (`c >= 'A' && c <= 'Z'` branch), whereas Linux calls `tolower((int)(signed char)uc)`.

2. **`cTagSet` Identical `0x50` (80B) SBO Layout on Both Linux GCC & Win64 MSVC (`SjDstTagSet`)**:
   - `[+0x00..+0x2f] uint32_t inline_tags[12]` (12-tag Small Buffer Optimization)
   - `[+0x30] uint32_t *data` (points to `inline_tags` when `cap <= 12`, else `heap_buf`)
   - `[+0x38] uint32_t *heap_buf`
   - `[+0x40] uint32_t count` (sorted strictly ascending `uint32_t` hashes; binary-searched via `std::lower_bound`)
   - `[+0x44] uint32_t cap`
   - `[+0x48] uint8_t dirty` (network tag-replication dirty byte; `SJ_ENT_LIN_OFF_TAGSET (0x120) + 0x48 == SJ_ENT_LIN_OFF_TAGS_DIRTY (0x168)`, `SJ_ENT_WIN_OFF_TAGSET (0x138) + 0x48 == 0x180`).

3. **`SpatialHash` & `Sim:FindEntities` Unstable `std::sort` Tie-Breaking (`dst/opt/sj_dst_find_order.h`)**:
   - `SpatialHash` maintains a sorted vector of non-empty `(int32_t cx, int32_t cz)` grid cells (`SjGccSpatialCell` 32B Linux / `SjMsvcSpatialCellAbi` 40B Win64, searched via `std::lower_bound` on `(cx, cz)`) plus an `ent_map` RB-tree mapping `cEntity* -> cell`.
   - Stock `SimProxy::FindEntities(x, y, z, radius, musttags, canttags, mustoneoftags)` parses tag tables **strictly via integer array keys `1..n` (`lua_rawgeti`, stopping at first nil and ignoring string/hash keys)**, scans candidate cells using cached world `ent->mWorldPos` (`+0x1ec` Linux / `+0x200` Win64), and sorts `(dist2, ent)` pairs with **platform C++ `std::sort`**.
   - **Undocumented Gameplay Dependency on Equal-`dist2` Tie-Breaking**: Multiple prefabs spawn items at **identical `(x, y, z)` coordinates** (equal `dist2`, e.g., `moondial` spawning stacked `moonglass` during moonstorms when the first stack hits max size). Because `std::sort` is **unstable**:
     - **Linux GCC `libstdc++` `std::__introsort_loop`**: For `n > 16`, computes median-of-3 over `(a[1], a[n/2], a[n-1])` into `a[0]` and runs Hoare bidirectional partition swapping equal keys (`!(x < pivot)` and `!(pivot < y)`), placing original index `9` first out of `17` equal-distance items!
     - **Win64 MSVC 9.0 `std::_Sort`**: For `n > 32` (`_ISORT_MAX = 32`), runs 3-way Dutch-flag partitioning around an equal-key pivot band (`[pfirst, plast)`), using pseudo-median-of-9 ("ninther") when `n > 40`, placing original index `16` first on 33 two-tier items!
   - Consequently, stable 8-bit LSD radix sort (Opt 73B) is **ONLY** legal when `sj_fe_strict_order()` proves `items[i - 1].dist2 < items[i].dist2` (zero ties); any tie MUST fall back to exact `sj_fe_gcc_sort` / `sj_fe_msvc_sort`!

---

### A.4 Bullet Physics Pipeline (`dst/opt/common/sj_opt_bullet_*.h`)

1. **Tick Rate vs Substep Cadence (`30 Hz` Sim vs `60 Hz` Bullet)**:
   - Unless `netbook_mode` (`SJ_GAME_LIN_OFF_NETBOOK_30HZ` `+0xd4`) is enabled (`30 Hz`, `fixedTimeStep = 1/30 s`, `stock maxSubSteps = 2`), DST runs `btDiscreteDynamicsWorld` at **`60 Hz` (`fixedTimeStep = 1/60 s`, `stock maxSubSteps = 4`, `m_numIterations = 4`)**.
   - On Dedicated Servers at `1x` speed (`dt = 1/60 s` per 60 Hz outer physics tick, or `1/30 s` per 30 Hz sim tick) and under `TheSim:SetTimeScale(2)` (`dt = 1/30 s` per 60 Hz tick), Bullet executes **2 substeps of `1/60 s`**. On Win64 Clients with **Lag Compensation (`PredictWalking`)** enabled, `ThePlayer`'s local `locomotor` is authoritatively stepped by client-side `60 Hz` Bullet physics (needing `2..4` substeps whenever FPS `< 60` or under frame jitter).

2. **Shape Hierarchy, `cTransformMotionState`, and Zero-Angular-Velocity Invariant**:
   - Klei wraps almost every entity collider in a **`btCompoundShape`** (`proxyType = 31`) containing 1 child `btCapsuleShape` (`proxyType = 10`, `72B`) or `btSphereShape` (`proxyType = 8`), colliding against other `btCompoundShape`s or the world ground `btStaticPlaneShape` (`proxyType = 28`). `btRigidBody` is `664B` (`0x298`).
   - Almost 100% of DST rigid bodies have `m_angularFactor == 0` / `m_angularVelocity == (0,0,0)` and an identity `3x3` basis matrix (entity facing/rotation is stored as a scalar angle in `cTransformComponent`, never integrated as 3D Bullet torque).
   - During `btDiscreteDynamicsWorld::synchronizeMotionStates`, Bullet interpolates `worldTransform` (using `m_localTime - m_fixedTimeStep` if `m_latencyMotionStateInterpolation` is set, else `m_localTime * m_hitFraction`) and calls `cTransformMotionState::setWorldTransform` (`bullet.phys_motion_vtbl`), which updates `cTransformComponent` and `SpatialHash::UpdateEntityPosition`. In parallel Bullet (`Opt 19` / `Opt 42`), `synchronizeSingleMotionState` MUST execute sequentially in `0..n-1` body order on the main thread so `SpatialHash` cell vectors remain 100% deterministic.

3. **Persistent Contact Manifolds & `CF_CUSTOM_MATERIAL_CALLBACK` (`0x08`)**:
   - When Lua registers `inst.Physics:SetCollisionCallback(fn)`, Klei sets `CF_CUSTOM_MATERIAL_CALLBACK` (`bit 3 = 0x08`) in `btCollisionObject::m_collisionFlags` (`body + 0xe0`) — **often mutating `body[0xe0]` live after a broadphase pair and `btCollisionAlgorithm` already exist**.
   - Stock Bullet invokes `gContactProcessedCallback` **on every substep** for every active contact point in `btPersistentManifold` (calling `refreshContactPoints` first). Thus, a sustained character-vs-obstacle collision produces ~2 callbacks per substep (~4 per 30 Hz sim tick). Any single-manifold narrowphase fast path (`Opt 21A`) MUST check `((bodyA[0xe0] | bodyB[0xe0]) & 0x08) == 0` live every substep, and if `0x08` turns on mid-contact while owning a manifold (`algo[0x40] != 0`), MUST run `btPersistentManifold::refreshContactPoints` before releasing its manifold to stock `btCompoundCompoundCollisionAlgorithm`.

4. **Broadphase & `PhysicsComponent::Deserialize` Quirks**:
   - Stock `btHashedOverlappingPairCache::cleanProxyFromPairs` / `removeOverlappingPairsContainingProxy` linearly scans **all `O(P)` overlapping pairs** in the world whenever one entity wakes, sleeps, teleports, or retires (`O(N * P)` catastrophic scaling at 1,500+ entities; fixed to `O(degree)` via per-proxy adjacency lists in Opt 1A / Opt 21B).
   - Stock Win64 `cPhysicsComponent::Deserialize` contains a copy-paste bug comparing the deserialized `cgroup` against `mCollisionMask` (`+0xac` / `SJ_PHYS_WIN_OFF_CMASK`) instead of `mCollisionGroup` (`+0xb0` / `SJ_PHYS_WIN_OFF_CGROUP`), redundantly dirtying physics state every packet (`Opt 1C`).

---

### A.5 RakNet `ReplicaManager3` (RM3) & `cNetVar` Wire Protocol (`dst/opt/common/sj_opt_caches_rm3.h`)

1. **11-Part Replica BitStream Architecture**:
   - Every networked entity (`cNetworkComponent`) serializes up to **11 sections** per target client connection in `cNetworkComponent::Serialize` (guarded by `ent` visibility mask & per-client initial `fullSync` vs incremental delta mode):
     1. **`cEntity` section**: `SerializeTags` (dirty tag delta or full tag set) + `cEntity::mNetVars` (`std::map<uint32_t hash, cNetVar*>`).
     2. **Up to 10 C++ `cEntityComponent` network interfaces** (queried via `vtbl[GetNetworkInterface]`): `Transform`, `AnimState`, `Physics`, `SoundEmitter`, `MiniMapEntity`, `Light`, `DynamicShadow`, `LightWatcher`, `MapExplorer`, `ShardClient`. Each component writes a 1-bit presence flag followed by a `uint16_t` (or `uint32_t` if `UsesU32Size` returns true, e.g. `MapExplorer`) bit-length header and payload into `RakNet::BitStream`.
   - When all 11 sections write 0 payload bits, `Connection_RM3::SendSerializeIfChanged` compares the output `BitStream` against the last sent snapshot and drops the replica update, then calls `PostSerialize()` on `cEntity` and every component to clear per-tick wire dirty flags.

2. **`cNetVar` Per-Variable Dirty Byte (`nv + 0x08`)**:
   - `0x01` (`EVENT_PENDING`): Queued in global `g_dirty_nv_vec` (`std::vector<cNetVar*>`) to fire `inst:PushEvent(event_name)` on the server/local sim during `cEntityManager::WallUpdate` / `Entity:FlushLocalDirtyNetVars`.
   - `0x02` (`WIRE_DIRTY`): Needs incremental RM3 wire serialization on the next network tick; cleared by `PostSerialize`.
   - `0x04` (`LOCAL_SET`): Set by `netvar:set_local(val)` (mutates value locally **without** setting `0x02`, so a subsequent `netvar:set(same_val)` sees `0x04` and **still** sets `0x02` wire-dirty!).
   - `0x08` (`NONDEFAULT`): Value differs from construction default; used during `fullSync` initial serialization to newly joined clients.

3. **The Undocumented `cEntity` `0x02` Dirty Re-Arm & `shard_network` (`mNetComp == NULL`) Mechanism**:
   - Unlike C++ components (which set explicit dirty bits on mutation and clear them to `0x00` in `PostSerialize`), **stock `cEntity::PostSerialize` writes `0x02` (`SJ_ENT_NV_REARM_CLEAN_VAL`) — NOT `0x00` — into `ent + SJ_ENT_OFF_NV_DIRTY_REARM` (`0x1a9` Linux / `0x1c1` Win64)**!
   - Why? Stock `cNetVar` only notifies an owner `cEntity` if `nv->mOwnerEnt` (`nv + 0x30` Linux / `nv + 0x38` Win64) is linked; keeping `0x02` armed forces stock `cEntity::Serialize` to inspect `mNetVars` on subsequent ticks.
   - **Lethal Cross-Shard Trap**: Prefab `shard_network` calls `inst.entity:AddShardNetwork()`, which attaches **`cShardNetworkComponent` instead of `cNetworkComponent`**! Therefore, `ent->mNetComp` (`+0x1b8` Linux / `+0x1d0` Win64) is **`NULL`**, and every `cNetVar` registered on `shard_network` has **`nv->mOwnerEnt == NULL`**! If an optimizer clears `ent[0x1a9/0x1c1]` to `0x00` (or skips `cEntity::PostSerialize` when `0x1a9/0x1c1 == 0x00`, or caches clean NetVar state assuming `nv->mOwnerEnt` dirty callbacks will fire when `mNetComp == NULL`), `shard_network` NetVars serialize once at world boot and **never replicate again**, freezing Caves seasons in perpetual Autumn while shard RPCs remain alive!

4. **RM3 Snapshot Atomicity Invariant (No Cross-Tick Parent/Child Splitting)**:
   - `ReplicaManager3` orders constructed/serialized replicas by allocation/pointer order, **not** dependency order (`player_classified` or `container_classified` frequently appears *before* its parent `player` or chest in the replica list, resolving its parent `net_entity` GUID only after all `CONSTRUCT` + initial `SERIALIZE` items in that packet complete).
   - **Server rule**: Never cap or time-slice `QueryReplicaList` mid-pass across network ticks (`adeb224`).
   - **Client rule**: Never split `CONSTRUCT -> POST_CONSTRUCT -> DESTRUCT -> SERIALIZE` across simulation ticks (`6f3672b`), because `StaticScheduler` runs tick-0 `DoTaskInTime(0, RegisterNetListeners)` tasks between frames before deferred `Deserialize` arrives! Only `OnPhysicsWake` callbacks (`SJ_PHASE_PHYSICS_WAKE`) and whole-packet boundaries may yield across frames.

---

### A.6 Direct-Bridge (`IR_CALLXS`), `NOFPRCLOBBER`, Multi-Build Contracts, & Static Binary CFG Verifier

1. **Direct-Bridge (`IR_CALLXS`) Execution Contract**:
   - Tier-2 JIT MCode (`jit_base != NULL`) and Tier-1 MJIT (`STUB_CALL_IC`) invoke verified C++ engine leaves directly via C ABI without constructing a Lua `CallInfo` stack frame. Returning `-1` cleanly exits/falls back to stock `BC_FUNCC` **iff zero C++ or proxy state was mutated prior to returning `-1`**.
   - **Rule 1 — Zero Transitive Lua Re-entry**: No Direct-Bridge execution path may reach `lua_pcall`, `lua_call`, `lua_error`, `luaD_throw`, or GC metamethods (`OnEntityWake`, `OnEntitySleep`, `OnPhysicsWake`, `OnPhysicsSleep`, `OnRemoveEntity`, `cLogger::Log` -> `luaL_where`). Backstopped by VM defense-in-depth (`g->sj_ccall_depth`, `luaSJ_in_jit(L)` returning true during `IR_CALLXS`, and deferred `lj_trace_flushall(L)` at `vm_exit_interp` via `sj_ccall_need_flush`).
   - **Rule 2 — `SJ_DCALL_NOFPRCLOBBER` XMM Register Preservation**: When a Direct-Bridge spec sets `SJ_DCALL_NOFPRCLOBBER`, Tier-2 `lj_asm` keeps live Lua `double` values in caller-saved XMM registers across the C call (`xmm0..xmm15` on Linux SysV; **`xmm0..xmm5` volatile on Win64**, and Check B forbids touching `xmm0..xmm15` anywhere in the leaf's transitive CFG). Therefore, Direct-Bridge tag leaves (`sj_srv_dir_ent_has_tag` -> `sj_srv_tagset_has_tag`, `sj_srv_resolve_tag_hs_nosse`) MUST be compiled with `SJ_OPT_NO_SSE` scalar binary search, whereas C++ detours (`cTagSet::HasTag` hook `sj_srv_ts_has_hook` and `FindEntities`) use SSE2 `sj_common_tagset_has_tag_sse2`.

2. **Multi-Build Klei Engine ABI Shifts (`dst/builds/<build>/meta.inc`, `765779` -> `770015`)**:
   - **Build `768513` / `768736` (Winter's Feast)**:
     - Added `cPhysicsComponent::mRelatedComponents` vector, shifting `mBody` from `+0x78` -> `+0xb0` (Linux) / `+0xb8` (Win64) (`>= 0x80`, widening x86 ModRM `disp8` instructions to `disp32` and expanding `SetShape`'s duplicate inertia block from 40B to 46B).
     - Shifted `cAnimStateComponent` hidden-symbol set & `sort_order`.
     - Added trailing `uint8_t log_on_miss` parameter to `cAnimManager::FindBuild` & `FindAnim` (`SJ_DST_CONTRACT_ANIM_FIND_HAS_LOG_FLAG`).
     - Changed Linux `cEntity::RegisterNetVar` from `void` to `bool` return + `luaL_where(L, 1)` + `cLogger::Log` duplicate-NetVar warning (`SJ_DST_CONTRACT_LINUX_REG_NV_RETURNS_BOOL`).
     - Added `ComponentProxy::Validate` on `Transform` methods (`SJ_DST_CONTRACT_TRANSFORM_VALIDATE_PROXY`).
   - **Build `768999` / `770015`**:
     - Added `cEntityManager::mMovedEntities`, shifting `mSpatialHash` & `mSleepEnabled` (`+0x220 -> +0x238` Linux, `+0x268 -> +0x288` Win64).
     - Added `dist_sq <= 1.6e10f` deferred sleep-queue check in `cEntityManager::UpdateEntityPosition` when `em_wake_enabled == 0` (`SJ_DST_CONTRACT_EM_DEFERRED_POS_SLEEP`).
     - Changed duplicate `Entity:Add*` component addition to look up and reuse the existing `Ents[guid][comp_cn]` Lua proxy (`SJ_DST_CONTRACT_ADDCOMP_REUSES_PROXY`).

3. **Static Binary CFG Verifier (`tools/verify_bin_cfg.py` / `tools/bin_cfg/`)**:
   - Disassembles actual compiled DST binaries + `libstarvejit_dst.so` / `dbghelp.dll` across all 5 builds (`770015`, `768999`, `768736`, `768513`, `765779`) and all 3 roles (`win64_srv`, `win64_cli`, `linux_srv`):
     - **Check A (`check_a_abi.py`)**: Backward CFG live-in register (`rcx/rdx/r8/r9`, `xmm0..3` Win64; `rdi/rsi/rdx/rcx/r8/r9`, `xmm0..7` SysV) and stack-argument (`[rsp+0x28]` / `[rsp+0x08]`) type/arity solver (`ABI_TYPE_MISMATCH`, `UNDER_SUPPLIED`).
     - **Check B (`check_b_nofpr.py`)**: Whole-CFG instruction scan rejecting any `XMM`/`YMM`/`ZMM` write or unverified indirect call on `SJ_DCALL_NOFPRCLOBBER` / `CCI_NOFPRCLOBBER` leaves (`XMM_VIOLATION`, `EXTERNAL_CALL_RISK`), with mandatory negative self-test on `Transform:SetPosition`.
     - **Check C (`check_c_reentry.py`)**: Reverse BFS from `TIER1_LUA_SINKS` (`lua_pcall`, `luaD_pcall`, `lua_error`, `luaD_throw`, etc.) with **whole-binary component-vtable devirtualization** and **slot-0 sleep-predicate vtable devirtualization** (`TrySleepEntity -> vcall[0] -> ServerSleepPred -> SetEntitySleeping -> OnEntityWake/Sleep`), verifying conjunctive/disjunctive C guard offsets and `+0x50` `mWorldPos` displacement checks (`UNGUARDED_REENTRY`, `PARTIAL_GUARD`).

---

## Part B: Complete Engine / Physics / RM3 / Gameplay Issue Postmortem Inventory

Every regression test path cited in field **5** below has been verified to exist on disk at `HEAD` (`v1.3.0`).

---

### PM-01: Ice Flingomatic (`firesuppressor`) Offset Watering Broken at `>= 2x` Game Speed
1. **ID / Commit SHA / Reporter or Mod context**: Wave 14 Gameplay Bug / Commit `78edbe4` (released in `v1.2.6` `4fb06e8`) / Community report (*"雪球机偏移浇灌在二倍速下失效"* — `TheSim:SetTimeScale(2+)` / fast-ticking speed mods).
2. **Exact Symptom**: At `2x` game speed (`TheSim:SetTimeScale(2)`), Ice Flingomatic (`firesuppressor`) snowballs (`complexprojectile`) consistently landed far short / drifted off-target, failing to extinguish smoldering plants or water offset farm plots.
3. **Root Cause (Game/Engine Mechanism)**: When `netbook_mode == false`, DST runs Bullet at `fixedTimeStep = 1/60 s` (`60 Hz`, `stock maxSubSteps = 4`). At `1x` speed on a 60 Hz outer physics loop (`dt = 1/60 s`), 1 Bullet substep usually suffices, so Win64 Dedicated Server Opt 1D (`g_srv_bt_max_substeps = 1`) unconditionally clamped `maxSubSteps = 1` and truncated `world->m_localTime` (`+0x170`) to `1 * (1/60 s)` without checking `fixedTimeStep < 0.02f` (and Linux Opt 48B only floored `eff_cap >= 2` when `dt > dt_60hz * 1.5f`, dropping `m_localTime` accumulator rollover substeps at `41..60 FPS`). Under `TheSim:SetTimeScale(2)`, each 60 Hz tick passes `dt = 2 * (1/60) = 1/30 s` (requiring **2 Bullet substeps** of `1/60 s`). Clamping `maxSubSteps = 1` integrated the snowball's `btRigidBody` ballistic velocity (`Physics:SetVel`) at **1x physical time while Lua `complexprojectile:OnUpdate` timers ran at 2x time**, halving horizontal travel distance before landing.
4. **Invariant / Fix (exact files)**: In any 60 Hz Bullet world (`fixedTimeStep < 0.02f` / `!is_30hz`), the effective substep cap MUST unconditionally floor at `eff_cap >= 2` (unless explicitly overridden via `STARVEJIT_DST_BT_MAX_SUBSTEPS`), and `m_localTime` truncation MUST scale to `eff_cap * fixedTimeStep`. Fixed in `sj_srv_bt_resolve_step_params` (`dst/opt/win64_engine/02_bullet_core_and_math.inc`), `sj_bt_compute_substep_params` (`dst/opt/linux/15b_spatial_broadphase.inc`), and `sj_common_bt_clamp_step_params` (`dst/opt/common/sj_opt_bullet_pipeline.h`).
5. **Verified existing regression test file path(s)**:
   - `tests/c_api/dst_win64/server/05_v117_waves12_15_and_r2.inc` (included by `tests/c_api/dst_win64/test_dst_opt_win64_server.c`)
   - `tests/c_api/dst_linux/test_dst_opt_linux_r36.c`

---

### PM-02: Wolfgang + Lag Compensation Heavy/Sluggish Movement Feel
1. **ID / Commit SHA / Reporter or Mod context**: Wave 14 Gameplay Bug / Commit `78edbe4` (released in `v1.2.6` `4fb06e8`) / Community report (*"同时开延迟补偿有种减速的感觉，中力士手感很重"* — Win64 Steam Client with Movement Prediction / Lag Compensation enabled, especially noticeable on Wolfgang speed transitions).
2. **Exact Symptom**: With Lag Compensation ("Movement Prediction") enabled on Win64 Client, walking felt sluggish/decelerated ("heavy"), accompanied by subtle rubber-banding against server position corrections whenever client FPS dipped below 60 or experienced 60 FPS frame-time jitter.
3. **Root Cause (Game/Engine Mechanism)**: Two interacting client engine bugs:
   - **(a) Client Bullet `maxSubSteps = 1` clamping**: Opt 9A (`dst/opt/win64_client/`) and Unified Win64 Engine Opt 1D (`dst/opt/win64_engine/02_bullet_core_and_math.inc`) previously treated pure remote clients (`net_mgr[0x309] == 0`) as running purely cosmetic physics and clamped `maxSubSteps = 1`. In reality, DST's Lag Compensation (`PredictWalking`) drives `ThePlayer`'s local `locomotor` through authoritative **60 Hz client-side Bullet `stepSimulation`**. Any frame taking `> 16.67 ms` (`< 60 FPS` or vsync jitter) needed 2 Bullet substeps; clamping to `1` deleted half of `ThePlayer`'s predicted movement for that frame!
   - **(b) `NetPace` (`Opt 3`) 1-frame artificial receive stall**: In `sj_rakpeer_receive_hook` (`dst/opt/win64_client/`), when draining a previous frame's deferred `SJ_PHASE_PHYSICS_WAKE` queue finished in `< 5.0 ms` (frame budget remaining), the hook returned `NULL` for the rest of the frame instead of falling through to `g_orig_rakpeer_receive(peer)` (and pumped `sj_rakpeer_run_plugin_updates` twice), delaying incoming server movement-prediction acknowledgements by an extra render frame.
4. **Invariant / Fix (exact files)**: (a) Never clamp `maxSubSteps` by default on Win64 Client (`is_client != 0` returns uncapped stock `maxSubSteps = 4` unless `STARVEJIT_DST_BT_MAX_SUBSTEPS` is explicitly set in env) in `sj_srv_bt_resolve_step_params` (`dst/opt/win64_engine/02_bullet_core_and_math.inc`) and `sj_bt_effective_substep_cap` (`dst/opt/win64_client/`). (b) In `sj_rakpeer_receive_hook`, charge `PHYSICS_WAKE` drain time to the current frame's QPC budget and immediately fall through to `g_orig_rakpeer_receive(peer)` in the same frame when budget remains, pumping RakNet plugins exactly once.
5. **Verified existing regression test file path(s)**:
   - `tests/c_api/dst_win64/test_dst_opt_win64_client.c`
   - `tests/c_api/dst_win64/server/05_v117_waves12_15_and_r2.inc`

---

### PM-03: Win64 RM3 `cEntity::PostSerialize` `0x1c1 = 0x02` Dirty Re-Arm Freeze
1. **ID / Commit SHA / Reporter or Mod context**: Win64 RM3 Opt 14 Bug / Commit `ed8aaa3` (released in `v1.1.0` `c19e109`) / Live multiplayer NetVar replication verification.
2. **Exact Symptom**: After an entity completed one clean 0-bit incremental RM3 replication pass on Win64 Server, subsequent `cNetVar` value mutations on that entity (when `nv->mOwnerEnt` did not re-dirty the entity header) silently stopped replicating over the wire to connected clients.
3. **Root Cause (Game/Engine Mechanism)**: Stock `cEntity::PostSerialize` does **not** clear `ent + 0x1c1` (`SJ_ENT_WIN_OFF_NV_DIRTY_REARM`) to `0x00`; it writes **`0x02` (`SJ_ENT_NV_REARM_CLEAN_VAL`)** to re-arm `cEntity::Serialize`'s NetVar scan on the next tick. Opt 14's `cNetworkComponent::PostSerialize` clean-entity fast path skipped calling `cEntity::PostSerialize` when `ent[0x1c1] == 0x00`, leaving `ent[0x1c1]` stuck at `0x00` forever instead of restoring `0x02`.
4. **Invariant / Fix (exact files)**: Any fast path replacing or eliding `cEntity::PostSerialize` MUST restore `ent[SJ_ENT_OFF_NV_DIRTY_REARM] = 0x02` (`0x1c1` Win64 / `0x1a9` Linux) whenever `mNetVars` is non-empty. Fixed in `dst/opt/win64_engine/09_rm3_and_netvars.inc` and `dst/opt/common/sj_opt_caches_rm3.h`.
5. **Verified existing regression test file path(s)**:
   - `tests/c_api/dst_win64/server/02_rm3_bullet_and_spatial.inc`

---

### PM-04: Master -> Caves Cross-Shard Season Sync Stuck in Perpetual Autumn (`shard_network`)
1. **ID / Commit SHA / Reporter or Mod context**: GitHub Issue #1 & PR #2 (`f4a6e39`) by **`bgColorGray`** / Fixed in Commit `3d8fc3a` (`v1.2.8`) / Dedicated Server Master + Caves multi-shard cluster.
2. **Exact Symptom**: When Master advanced seasons (`autumn -> winter -> spring -> summer`), Caves shard RPCs remained connected, but `shard_network` season/world-state NetVars never updated on the Caves shard — Caves stayed permanently stuck in Autumn.
3. **Root Cause (Game/Engine Mechanism)**: Prefab `shard_network` uses `Entity:AddShardNetwork()` (`cShardNetworkComponent`), **NOT** `Entity:AddNetwork()` (`cNetworkComponent`). Consequently, `ent->mNetComp` (`+0x1b8` Linux / `+0x1d0` Win64) is **`NULL`**, and every `cNetVar` registered on `shard_network` has **`nv->mOwnerEnt == NULL`** (`nv + 0x30` Linux / `+0x38` Win64). On Linux Server (`dst/opt/linux/07_netvar_dirty_bitset.inc`), `SjEntNetCache` / clean-entity RM3 short-circuiting cleared `ent[0x1a9]` to `0x00` after the initial boot sync and relied on `cNetVar::Set -> nv->mOwnerEnt` dirty callbacks to mark the cache dirty again. Because `nv->mOwnerEnt == NULL` on `shard_network`, `cNetVar::Set` never notified `ent`, so `shard_network` was treated as permanently clean after tick 0!
4. **Invariant / Fix (exact files)**: (1) Entities without a standard `cNetworkComponent` (`ent->mNetComp == NULL`, e.g. `shard_network`) MUST bypass `SjEntNetCache` clean short-circuiting and delegate directly to stock `cEntity::Serialize` / `PostSerialize`. (2) `cEntity::PostSerialize` fast paths on Linux (`0x1a9`) and Win64 (`0x1c1`) MUST preserve `SJ_ENT_NV_REARM_CLEAN_VAL` (`0x02`). Fixed in `dst/opt/linux/07_netvar_dirty_bitset.inc` and `dst/opt/common/sj_opt_caches_rm3.h`.
5. **Verified existing regression test file path(s)**:
   - `tests/dst_gameplay/parity/shards.lua`
   - `tests/dst_gameplay/parity/run.py`
   - `tests/c_api/dst_linux/test_dst_opt_linux_r16.c`

---

### PM-05: Linux Character Swap Broken HUD / Washed-Out Screen / Missing Inventory
1. **ID / Commit SHA / Reporter or Mod context**: RM3 `QueryReplicaList` Split Bug / Commit `adeb224` (`v1.1.1`) / Celestial Portal character swap (`despawn` -> select new character) on Linux Dedicated Server.
2. **Exact Symptom**: After swapping characters at the Celestial Portal, the client spawned with a washed-out desaturated screen, missing HUD widgets, and non-functional inventory slots.
3. **Root Cause (Game/Engine Mechanism)**: Linux Opt 9 (256-entity construction cap per `ReplicaManager3::Update`) and Opt 45C (1.8 ms time guard in `QueryReplicaList`) cut a single tick's RM3 replica scan mid-list. Because `ReplicaManager3` stores replicas in pointer order rather than dependency order, `player_classified` was serialized and transmitted in tick `T` while its parent `player` replica was deferred to tick `T+1`. On arrival in tick `T`, client `player_classified` failed to resolve its parent `player` `net_entity` GUID and permanently aborted HUD binding.
4. **Invariant / Fix (exact files)**: All pending replicas visible in a single `ReplicaManager3` tick MUST be queried and constructed atomically in the same network snapshot; `QueryReplicaList` count/time early-break cutoffs (`Opt 9` / `Opt 45C`) were disabled/removed in `dst/opt/linux/07_netvar_dirty_bitset.inc` (`dst/opt/sj_dst_opt_linux.c`).
5. **Verified existing regression test file path(s)**:
   - `tests/c_api/dst_linux/test_dst_opt_linux_r35.c`
   - `tests/dst_gameplay/scenes/05_rifts_characters_endgame.lua`

---

### PM-06: Client `NetPace` Join Crash, Bloom Corruption, `inventorybar.lua:435`, & `container_classified.lua:10` Assertion
1. **ID / Commit SHA / Reporter or Mod context**: Win64 Client `Opt 3` `NetPace` / Commits `b540314`, `a3a0bf8`, `bec0ce8` (`v1.1.3`, *Don't Starve Alone* `workshop-2657513551`), and `6f3672b` (`v1.1.4`) / Joining mega-base servers with chests/backpacks or toggling DSA solo worlds.
2. **Exact Symptom**: Joining a populated server crashed with `scripts/widgets/inventorybar.lua:435: attempt to index field 'classified'` or `scripts/prefabs/container_classified.lua:10: assertion failed! (assert(inst._slottasks == nil))`, or corrupted screen bloom / crashed during world teardown.
3. **Root Cause (Game/Engine Mechanism)**: Early `NetPace` split a single RM3 packet (`ID_REPLICA_MANAGER_SERIALIZE` / `CONSTRUCT`) across multiple client simulation frames. When `container_classified` was constructed in frame `F`, its constructor scheduled `inst:DoTaskInTime(0, RegisterNetListeners)` on Klei's Lua `StaticScheduler`, while its initial RM3 `Deserialize` was deferred to frame `F+1`. Between frame `F` and `F+1`, `StaticScheduler` ticked and ran `RegisterNetListeners` *before* initial `Deserialize`, populating `inst._slottasks`; when deferred `Deserialize` finally ran in frame `F+1`, `OnDeserialize` fired `assert(inst._slottasks == nil)`! Additionally, DSA (`workshop-2657513551`) starts a local server in-process without networked RM3 client sessions (`net_mgr[0x309] != 0`), where pacing hooks interfered with local loopback state.
4. **Invariant / Fix (exact files)**: Within any RM3 packet on Win64 Client (`dst/opt/win64_client/`), `CONSTRUCT -> POST_CONSTRUCT -> DESTRUCT -> SERIALIZE` MUST execute **atomically to completion in the same simulation frame** before `StaticScheduler` ticks; frame-time budgeting (`5.0 ms`) may ONLY defer `SJ_PHASE_PHYSICS_WAKE` callbacks and yield at whole-packet boundaries in `RakPeer::Receive`, and `NetPace` disables automatically when hosting locally (`net_mgr[0x309] != 0` / DSA).
5. **Verified existing regression test file path(s)**:
   - `tests/c_api/dst_win64/test_dst_opt_win64_client.c`

---

### PM-07: Sustained Bullet Collision Callback Loss (-52.4% Callbacks) & `SetShape` Deferred Body Replacement
1. **ID / Commit SHA / Reporter or Mod context**: PR #2 (`f4a6e39`) by **`bgColorGray`** / Fixed in Commit `3d8fc3a` (`v1.2.8`) / Character walking continuously into a tree/wall with `Physics:SetCollisionCallback` active, and prefabs calling `Physics:SetCapsule`/`SetSphere` while queued in `g_phys_defer`.
2. **Exact Symptom**: Over 11 ticks of sustained character-vs-obstacle contact, vanilla DST delivered `43` Lua collision callbacks (`~4` per 2-substep tick), whereas StarveJIT delivered only `20` (`-52.4%`), breaking sustained push/crush/aura collision mechanics; additionally, calling `Physics:SetShape` on an entity queued in deferred Bullet activation dropped its deferred world insertion.
3. **Root Cause (Game/Engine Mechanism)**:
   - **(a) Live `CF_CUSTOM_MATERIAL_CALLBACK` (`0x08`)**: Opt 21A's custom single-manifold capsule/sphere narrowphase (`sj_bt_cc_process_hook` / `sj_bt_comp_process_hook`) collapsed compound pairs into one synthetic manifold and did not check `btCollisionObject::m_collisionFlags & 0x08` (`body[0xe0] & 8u`) live on already-created collision algorithms, nor did it transfer `btPersistentManifold::refreshContactPoints` (`0x3c7ec7`) when handing an owned manifold back to stock Bullet after a live callback flag change.
   - **(b) `SetShape` inside `Opt 20` `g_phys_defer`**: `cPhysicsComponent::SetShape` calls `RemoveFromWorld` on the old `btRigidBody`, constructs a replacement `btRigidBody` in-place, and calls `UpdateActiveState`. `sj_phys_rem_from_world_hook` unconditionally deleted `comp` from `g_phys_defer`, and `sj_phys_update_active_hook` treated `in_defer == 1` as already activated without activating the newly allocated body.
4. **Invariant / Fix (exact files)**: (a) Added `sj_bt_custom_contact(w0, w1)` checking `((a[0xe0] | b[0xe0]) & 8u) != 0` live every substep in `sj_bt_cc_process_hook` and `sj_bt_comp_process_hook` (`dst/opt/linux/18_bullet_mt_narrowphase.inc` / `17b_bt_step_st.inc`), calling `sj_bt_refresh_owned` before releasing owned manifolds to stock Bullet when shape revisions match. (b) Detected `DST_OFF_SETSHAPE_REMOVE_CALL` / `DST_OFF_SETSHAPE_UPDATE_CALL` return addresses in `sj_phys_rem_from_world_hook` and `sj_phys_update_active_hook` (`dst/opt/linux/15b_spatial_broadphase.inc`) so `SetShape` preserves deferred registration and activates the replacement body with `notify_lua = 1`.
5. **Verified existing regression test file path(s)**:
   - `tests/dst_gameplay/parity/entities.lua`
   - `tests/dst_gameplay/parity/cases.lua`
   - `tests/c_api/dst_linux/test_dst_opt_linux_r20.c`

---

### PM-08: `moondial` Moonstorm `moonglass` Drops & Equal-Distance `FindEntities` `std::sort` Tie-Breaking
1. **ID / Commit SHA / Reporter or Mod context**: PR #2 (`f4a6e39`) by **`bgColorGray`** / Fixed in Commit `3d8fc3a` (`v1.2.8`) / `moondial` filling multiple `moonglass` stacks at identical coordinates during moonstorms.
2. **Exact Symptom**: When `moondial` spawned multiple `moonglass` entities at the exact same `(x, y, z)` coordinates and the first stack reached max stack size, `TheSim:FindEntities` returned the tied `moonglass` entities in a different order than vanilla DST (`index 0` under stable radix sort vs `index 9` on Linux GCC `std::sort` for 17 tied items, or `index 16` on Win64 MSVC `std::_Sort` for 33 two-tier items).
3. **Root Cause (Game/Engine Mechanism)**: Opt 73B replaced C++ `std::sort` in `FindEntities` with a **stable** 4-pass 8-bit LSD radix sort (and custom median-of-3 quicksort). However, vanilla DST uses **unstable** platform STL `std::sort` (`libstdc++` Hoare introsort with `(a[1], a[n/2], a[n-1])` pivot into `a[0]` on Linux; VC9 3-way Dutch-flag `_Sort` with ninther `> 40` on Win64), which deterministically permutes equal-`dist2` items!
4. **Invariant / Fix (exact files)**: Created `dst/opt/sj_dst_find_order.h` implementing exact `sj_fe_gcc_sort` (Linux) and `sj_fe_msvc_sort` (Win64), and gated Opt 73B radix sort behind `sj_fe_strict_order(items, n)` (O(N) check that sorted distances have **zero ties**); any query containing even a single equal-`dist2` tie runs the exact platform STL partition algorithm (`dst/opt/linux/15_spatial_findentities.inc`, `dst/opt/win64_engine/03_entity_and_spatial.inc`, `dst/opt/win64_engine/12_opts_33_75_port.inc`).
5. **Verified existing regression test file path(s)**:
   - `tests/dst_gameplay/parity/entities.lua`
   - `tests/c_api/dst_linux/test_dst_opt_linux_r30.c`
   - `tests/c_api/dst_win64/server/06_wave2_opts_33_75.inc`

---

### PM-09: `Entity:HasAnyTag` / `Entity:HasAllTags` Table Argument Rejection & Deferred `OnEntityWake` FIFO Retirement
1. **ID / Commit SHA / Reporter or Mod context**: PR #2 (`f4a6e39`) by **`bgColorGray`** / Fixed in Commit `3d8fc3a` (`v1.2.8`) / Vanilla & mod Lua code passing a tag table `inst.entity:HasAnyTag({"tag1", "tag2"})` instead of varargs, and entities waking near players.
2. **Exact Symptom**: (a) Passing a Lua table `{...}` to `Entity:HasAnyTag` or `Entity:HasAllTags` failed or mismatched stock `EntityProxy` behavior when fast C hooks assumed string-only varargs. (b) Deferring `OnEntityWake` across frames via the Opt 22 wake-pacing FIFO (`g_wake_fifo`) delayed `OnEntityWake` side effects (brain startup, physics activation, sleeper state) past the tick where `FlushPendingEntities` marked `entity:IsAwake() == true`.
3. **Root Cause (Game/Engine Mechanism)**: (a) Stock Klei `EntityProxy::HasAnyTag` and `HasAllTags` accept **both** variadic string arguments `("a", "b")` **and** a single 1-indexed array table `({"a", "b"})` (via `ParseTagTable`). (b) Once `FlushPendingEntities` transitions `ent->mSleeping = 0`, Lua scripts querying `inst.entity:IsAwake()` in the same tick expect `_G.OnEntityWake(guid)` to have already executed synchronously; only proven no-op `OnEntityWake`/`OnEntitySleep` callbacks (entities with no custom callbacks, brain, or listeners) may be elided.
4. **Invariant / Fix (exact files)**: (a) Updated fast `EntityProxy::HasAnyTag` / `HasAllTags` (`dst/opt/linux/10_db_core_leaves.inc`, `dst/opt/win64_engine/08_zip_anim_proxies.inc`) to accept table arguments identically to stock (falling back or iterating `1..n` array keys). (b) Retired the multi-tick deferred wake-pacing FIFO (`install_opt_wake_pace` / `wake_heavy_defer`) on Linux (`dst/opt/linux/17b_bt_step_st.inc`, `21_profiler_aba_init.inc`), retaining only synchronous proven-noop `OnEntityWake`/`OnEntitySleep` skip (`install_opt_wake_hooks`).
5. **Verified existing regression test file path(s)**:
   - `tests/dst_gameplay/parity/entities.lua`
   - `tests/dst_gameplay/parity/cases.lua`
   - `tests/c_api/dst_linux/test_dst_opt_linux_r22.c`

---

### PM-10: Worm Brain (`worm.lua`) Food-Choice Ordering Parity (`berries` vs `carrot`)
1. **ID / Commit SHA / Reporter or Mod context**: PR #2 (`f4a6e39`) by **`bgColorGray`** / Fixed in Commit `3d8fc3a` (`v1.2.8`) / Cave `worm` lure/eating AI (`brains/wormbrain.lua` / `eat` action).
2. **Exact Symptom**: Given nearby ground food items with sparse Lua tables, Cave worms chose a different food item (`berries` vs `carrot`) under StarveJIT than under vanilla DST PUC-Rio Lua 5.1.4.
3. **Root Cause (Game/Engine Mechanism)**: PUC-Rio Lua 5.1.4 `luaH_getn` (`#t`) on a table whose array part ends in `nil` or spills into the hash part performs an exact binary search `i = 0, j = asize` testing `array[m - 1] == nil` and falling through to `unbound_search` on the hash part when `asize == 0` or `array[asize - 1] != nil`. LuaJIT's `lj_tab_len` differed on `asize` power-of-2 vs exact `1..asize` boundaries when sparse gaps existed, changing `#t` / `table.insert` index selection in `worm` food candidate lists.
4. **Invariant / Fix (exact files)**: Aligned `lj_tab_len` (`vm/src/lj_tab.c` + JIT `#t` helpers) to PUC-Rio Lua 5.1.4's exact `luaH_getn` binary search boundary semantics.
5. **Verified existing regression test file path(s)**:
   - `tests/conformance/core/test_sparse_tables.lua`
   - `tests/dst_gameplay/parity/cases.lua`

---

### PM-11: `STARVEJIT-31` & `Opt 64A`: Direct-Bridge (`IR_CALLXS`) Transitive Lua Re-Entry & NaN/Inf Physics Crashes
1. **ID / Commit SHA / Reporter or Mod context**: Sentry `STARVEJIT-31` + Wave 10/11 Audits / Commits `6f3672b` (`v1.1.4`), `deedf2b` (`v1.1.6`), `be0d361` (`v1.1.7`) / Live modded servers invoking `Transform:SetPosition`, `Transform:SetRotation`, `Transform:Set*Faced`, `Physics:Teleport`, `Entity:Retire`, `Entity:SetParent`, or `Entity:FlushLocalDirtyNetVars` from hot Tier-2 traces.
2. **Exact Symptom**: Hard `SIGSEGV` / `EXCEPTION_ACCESS_VIOLATION` inside JIT trace execution or stack-frame unwinder when a C++ engine method called directly via `IR_CALLXS` re-entered Lua (`OnEntityWake`/`OnEntitySleep`, `OnPhysicsWake`/`OnPhysicsSleep`, `OnRemoveEntity`, or boat platform callbacks) or received `NaN`/`Inf` coordinates.
3. **Root Cause (Game/Engine Mechanism)**: `IR_CALLXS` calls C++ methods with `jit_base != NULL` and no Lua `CallInfo` frame on `L->stack`:
   - `Transform:SetPosition` / `Physics:Teleport` moving `> 1.0f` when `cEntityManager::mSleepEnabled != 0` triggers `UpdateEntityPosition -> TrySleepEntity -> SetEntitySleeping -> _G.OnEntityWake/Sleep`, OR iterates `ent->mPlatformChildren` (boats) and child subtrees.
   - `Transform:SetRotation` / `SetFourFaced` / `SetSixFaced` / `SetEightFaced` iterates `mPlatformChildren` and triggers enabled `cPhysicsWaker` (`OnPhysicsWake`).
   - `Entity:Retire` invokes Lua via `cNetworkComponent`, `mChildren`, `mFollowers`, or active `cPhysicsWaker::Disable -> OnPhysicsSleep`.
   - `Entity:SetParent` invokes `OnEntityParentChanged` across `mPlatform`, `mPlatformChildren`, retired entities, or same-tick unflushed spawns.
   - `Entity:FlushLocalDirtyNetVars` invokes Lua dirty-event listeners when `ent[0x1b3] != 0`.
   - Passing `NaN`/`Inf` to `SetPosition`/`Teleport`/`SetVel`/`SetMotorVel` corrupts Bullet DBVT AABB trees and `(int32_t)floorf(...)` `SpatialHash` cell indices.
4. **Invariant / Fix (exact files)**:
   - **Pre-call C++ Bailout Guards (`dst/opt/common/sj_opt_db_guards.h`, `dst/opt/linux/10_db_core_leaves.inc`, `dst/opt/win64_engine/05_db_core_leaves.inc`, `06_db_ext_leaves.inc`)**: Return `-1` (zero mutation -> stock `BC_FUNCC` fallback) whenever `!isfinite(...)` (NaN/Inf), `mPlatform != NULL`, `!vec_empty(mPlatformChildren)`, `!vec_empty(mChildren)` (subtree check), enabled `cPhysicsWaker` present, `ent[0x1b3] != 0` on `FlushLocalDirtyNetVars`, or sleep hysteresis threshold (`dist_sq > 1.0f` with `em_sleep_on != 0`) could fire.
   - **VM Defense-in-Depth (`vm/src/lj_api.c`, `vm/src/cvm/sj_cvm.c` (legacy `vm_x64.dasc`))**: Tracked `g->sj_ccall_depth`, made `luaSJ_in_jit(L)` detect frameless `IR_CALLXS`, suppressed Lua wake notifications if `luaSJ_in_jit(L)` is active, and armed `g->sj_ccall_need_flush = 1` for deferred `lj_trace_flushall(L)` at `vm_exit_interp`.
   - **Static Enforcement**: Added Check C (`tools/bin_cfg/check_c_reentry.py`).
5. **Verified existing regression test file path(s)**:
   - `tests/c_api/vm/test_vm_direct_reentry.c`
   - `tests/c_api/dst_win64/server/04_stream_b_sjshape_and_s31.inc`
   - `tests/c_api/dst_win64/server/05_v117_waves12_15_and_r2.inc`
   - `tests/c_api/dst_linux/test_dst_opt_linux_r31.c`
   - `tests/dst/test_verify_bin_cfg.py`

---

### PM-12: `STARVEJIT-63`: Win64 `sj_srv_setpos_safe` `mLocalPos` (`+0x38`) vs `mWorldPos` (`+0x50`) Re-Entry Crash
1. **ID / Commit SHA / Reporter or Mod context**: Sentry `STARVEJIT-63` / Commit `15d8bc2` (`v1.2.4` `d4b52c6`) / Win64 Client & Dedicated Server detaching an item from a parent (`inst.entity:SetParent(nil)`) and immediately calling `inst.Transform:SetPosition(x, y, z)` in a JIT-compiled trace.
2. **Exact Symptom**: Win64 `EXCEPTION_ACCESS_VIOLATION` crash inside `IR_CALLXS` `Transform:SetPosition` / `Physics:Teleport` right after `entity:SetParent(nil)` (e.g., dropping an inventory item near the player's local origin `(0,0,0)` when the player stood far from world `(0,0,0)`).
3. **Root Cause (Game/Engine Mechanism)**: In `cTransformComponent`, `mLocalPos` sits at `+0x38` while `mWorldPos` sits at `+0x50`. While parented to a player at `(500, 0, 500)`, an inventory item had `mLocalPos = (0, 0, 0)` and `mWorldPos = (500, 0, 500)`. After `SetParent(nil)` and setting position near `(0, 0, 0)` (or vice-versa before world matrix update), Win64 `sj_srv_setpos_safe` mistakenly compared `(x, y, z)` against **`tr + 0x38` (`mLocalPos`)** instead of **`tr + 0x50` (`mWorldPos`)**! `mLocalPos` delta was `< 1.0f` (passing the guard!), whereas Klei's `cEntityManager::UpdateEntityPosition` measured displacement against `mWorldPos` (`+0x50`), saw `dist_sq = 500,000 > 1.0f`, called `TrySleepEntity -> vcall[0] (SleepPredicate) -> SetEntitySleeping -> _G.OnEntitySleep`, and re-entered Lua inside `IR_CALLXS`!
4. **Invariant / Fix (exact files)**: `sj_srv_setpos_safe` (`dst/opt/win64_engine/06_db_ext_leaves.inc` / `dst/opt/common/sj_opt_db_guards.h`) MUST read `SJ_TR_WIN_OFF_WORLD_X/Y/Z` (`+0x50/+0x54/+0x58`), matching Klei's `UpdateEntityPosition`. Upgraded `tools/bin_cfg/check_c_reentry.py` to structurally devirtualize slot-0 sleep-predicate vtables (`0x1405faaf0` / `0x140564400` / `0x57dda8`) and statically verify the `+0x50` float-distance offset across all binaries.
5. **Verified existing regression test file path(s)**:
   - `tests/dst/test_verify_bin_cfg.py`
   - `tests/c_api/dst_win64/server/05_v117_waves12_15_and_r2.inc`
   - `tests/c_api/vm/test_vm_direct_reentry.c`

---

### PM-13: `STARVEJIT-AY`: `Transform` `ent->mFollowers` Direct-Bridge Re-Entry Crash
1. **ID / Commit SHA / Reporter or Mod context**: Sentry `STARVEJIT-AY` / Commit `88885cf` (`v1.2.7`) / Entities with attached `Follower` FX/auras/classified attachments calling `Transform:SetScale`, `Transform:UpdateTransform`, `Transform:SetPosition`, or `Transform:SetRotation` inside a Tier-2 trace.
2. **Exact Symptom**: Crash / Lua state corruption during `Transform:SetScale` or `Transform:UpdateTransform` when the target entity had attached `cFollowerComponent` entities in `ent->mFollowers`.
3. **Root Cause (Game/Engine Mechanism)**: `cTransformComponent::UpdateTransform` (invoked directly and by `SetScale` / `SetPosition` / `SetRotation`) iterates `ent->mFollowers` (`+0xb0..+0xb8` Linux `SjGccVec` / `+0xd8..+0xe0` Win64 `SjMsvcProxyVec`) and calls `cFollowerComponent::UpdatePosition` on each follower, which calls `cEntityManager::UpdateEntityPosition` on the *follower* entity — crossing the `1.0f` sleep threshold and re-entering Lua `OnEntityWake`/`OnEntitySleep` even when the *parent* entity's own position barely moved!
4. **Invariant / Fix (exact files)**: Added `ent->mFollowers` non-empty bailout guards (`return -1` when `followers.begin != followers.end`) across `Transform:SetScale`, `Transform:UpdateTransform`, `Transform:SetPosition`, and `Transform:SetRotation` on both Win64 (`dst/opt/win64_engine/05_db_core_leaves.inc`, `06_db_ext_leaves.inc`) and Linux (`dst/opt/linux/10_db_core_leaves.inc`, `dst/opt/common/sj_opt_db_guards.h`).
5. **Verified existing regression test file path(s)**:
   - `tests/c_api/dst_win64/server/05_v117_waves12_15_and_r2.inc`
   - `tests/c_api/dst_linux/test_dst_opt_linux_r36.c`

---

### PM-14: Win64 Direct-Bridge C++ ABI Mismatches (`Follower:SetOffset`, `STARVEJIT-N` `Follower:StopFollowing`, `AnimState:SetHaunted`)
1. **ID / Commit SHA / Reporter or Mod context**: Win64 Direct-Bridge ABI Bugs + Sentry `STARVEJIT-N` / Commits `6f3672b` (`v1.1.4`), `deedf2b` (`v1.1.6`), `be0d361` (`v1.1.7`) / Win64 mods & vanilla prefabs calling `Follower:SetOffset(x, y, z)`, `Follower:StopFollowing()`, or `AnimState:SetHaunted(bool)` in JIT traces.
2. **Exact Symptom**:
   - `Follower:SetOffset`: Immediate `EXCEPTION_ACCESS_VIOLATION` dereferencing float bit-pattern in `RDX` as a `const Vector3*` pointer.
   - `Follower:StopFollowing` (`STARVEJIT-N`): Stack/symbol corruption dereferencing uninitialized `Rdx`/`R8`/`R9`/stack args inside `cFollowerComponent::FollowSymbol`.
   - `AnimState:SetHaunted`: Visual haunt flicker ignored (`0.0f` read from `XMM1`) because boolean was passed in `EDX`.
3. **Root Cause (Game/Engine Mechanism)**:
   - `cFollowerComponent::SetOffset(this, const Vector3 &ofs)` takes a **pointer to `float[3]` in `RDX`** on Win64 MSVC (`const Vector3&`), NOT three scalar floats in `XMM1, XMM2, XMM3`!
   - Stock `FollowerProxy::StopFollowing` does NOT call a 1-arg `StopFollowing(this)` C++ method; it calls the **7-argument** `cFollowerComponent::FollowSymbol(comp, /*guid=*/0, /*symbol=*/&empty_hashed_string, /*ofs=*/&zero_vec3, 0, 0, 0)`!
   - Stock `cAnimStateComponent::SetHaunted(this, float amount)` takes **`float` (`1.0f` or `0.0f`) in `XMM1`** (converted from Lua `lua_toboolean` inside `AnimStateProxy::SetHaunted`), NOT `uint8_t` in `EDX`!
4. **Invariant / Fix (exact files)**: Fixed all three wrappers in `dst/opt/win64_engine/06_db_ext_leaves.inc` (passing `float ofs[3]` on stack in `RDX` for `SetOffset`, calling 7-arg `FollowSymbol(comp, 0, &empty_hs, zero_v3, 0, 0, 0)` for `StopFollowing`, and passing `val ? 1.0f : 0.0f` in `XMM1` for `SetHaunted`), and built **Check A (`tools/bin_cfg/check_a_abi.py`)** backward CFG register/stack live-in dataflow verification so ABI mismatches across all 252+ Direct-Bridge targets are impossible to ship.
5. **Verified existing regression test file path(s)**:
   - `tests/dst/test_verify_bin_cfg.py`
   - `tests/c_api/dst_win64/server/05_v117_waves12_15_and_r2.inc`

---

### PM-15: Same-Tick Retired `Entity:IsValid` (ActionQueue Neo `feedbeef`), Shutdown `Retire`, Coroutine `SpawnPrefab`, & `STARVEJIT-2R` Double-Free
1. **ID / Commit SHA / Reporter or Mod context**: Mod Compatibility (*ActionQueue Neo* `feedbeef` -> beefalo `Launch2`) + Sentry `STARVEJIT-2R` / Commits `bd403d6`, `15d8bc2` (`v1.2.4`), `78edbe4` (`v1.2.6`), `7461232` / Feeding beefalo with ActionQueue Neo, mod coroutines calling `SpawnPrefab`, world shutdown, and double `inst:Remove()` in one tick.
2. **Exact Symptom**:
   - *ActionQueue Neo* `feedbeef`: `Launch2` called `inst:IsValid()` on a food item consumed (`inst:Remove()`) earlier in the same tick, got `true`, and crashed accessing its stripped `Physics`/`Transform`.
   - `STARVEJIT-2R`: Vanilla Klei C++ double-free crash when two proxies or re-entrant callbacks called `Entity:Retire()` on a retired/recycled entity within the same tick, or when `Entity:Retire()` ran during `cSimulation` shutdown (`game_state == 2`), or when `PostUpdateComponents` Opt 30 iterated an entity with `mGUID == 0xffffffff`.
   - `Sim:SpawnPrefab` inside a mod coroutine or failing prefab constructor: Lua stack shift / unhandled C++ throw bypassing Klei's error handler on Win64.
3. **Root Cause (Game/Engine Mechanism)**:
   - `Entity:Retire` sets `ent->mRetired = 1` (`+0x1f4` Linux / `+0x20c` Win64) immediately while leaving `ent->mGUID` unchanged until Phase D of `FlushPendingEntities`. Fast `Entity:IsValid` initially checked only `sj_ent_resolve(proxy) != NULL` without checking `ent->mRetired == 0`.
   - Stock `EntityProxy::Retire` checks `sim->mGameState->state == 2` (`sim+0xe0 -> +0x38 == 2` on Linux) to no-op during shutdown, but fails to guard against stale `ent->mGUID != proxy->guid` when `sim_step` hasn't advanced yet (`STARVEJIT-2R`).
   - Fast `SimProxy::SpawnPrefab` LunaThunk previously called `lua_pcall` directly on error instead of delegating to `cSimulation::CallLuaFunction` (`direct.fn_sim_call_lua`), missing Klei's crash/log traceback hook, and assumed main-thread stack offsets before coroutine hardening.
4. **Invariant / Fix (exact files)**:
   - Checked `ent[SJ_ENT_OFF_RETIRED] == 0` in `Entity:IsValid` across LunaThunks and Direct-Bridge (`dst/opt/win64_engine/04_luna_thunks.inc`, `05_db_core_leaves.inc`, `dst/opt/linux/10_db_core_leaves.inc`).
   - Added `ent->mGUID != proxy->guid` and `game_state == 2` guards in `Entity:Retire` (`04_luna_thunks.inc`, `06_db_ext_leaves.inc`, `06_db_core_entity.inc`) plus `mGUID == 0xffffffffu` skip in `Opt 30` / `Opt 75B-2` `PostUpdateComponents` (`dst/opt/win64_engine/03_entity_and_spatial.inc`).
   - Routed Win64 `sj_srv_sim_spawn_prefab_luna` errors through `cSimulation::CallLuaFunction` (`dst/opt/win64_engine/04_luna_thunks.inc`).
5. **Verified existing regression test file path(s)**:
   - `tests/c_api/dst_win64/server/05_v117_waves12_15_and_r2.inc`
   - `tests/c_api/dst_linux/test_dst_opt_linux_r36.c`
   - `tests/c_api/vm/test_vm_r6_audit.c`

---

### PM-16: Build 29 `CORE_FAST` Lua Callback Bypass & `Ents` / Registry Rebinding Soundness
1. **ID / Commit SHA / Reporter or Mod context**: Build 29 Mod Compatibility Bug / Commit `28aba46` (`v1.1.0`) / Mods monkey-patching `EntityScript.AddComponent`, `EntityScript.PushEvent`, `Scheduler`, or rebinding `_G.Ents`.
2. **Exact Symptom**: Mod post-inits (`AddComponentPostInit`, hooked `EntityScript:PushEvent`, custom event wrappers) were silently skipped because C `CORE_FAST` hooks short-circuited the Lua functions directly in C; swapping/rebinding `_G.Ents` across world reloads risked stale table pointers.
3. **Root Cause (Game/Engine Mechanism)**: Replacing high-level DST Lua methods (`scripts/entityscript.lua` `AddComponent`, `PushEvent`, etc.) with C `lua_CFunction` fast paths violated Lua monkey-patching transparency whenever any Workshop mod wrapped those methods in Lua closures, and caching `_G.Ents` once at boot missed `_G.Ents = {}` world resets.
4. **Invariant / Fix (exact files)**: Permanently removed C replacements for the 12 game Lua methods (leaving pure Lua methods to Tier-1 MJIT / Tier-2 Trace JIT) and introduced `dst/inject/sj_dst_guid.h` (now `dst/inject/sj_dst_guid.h` + dynamic `_G.Ents` resolution in `FindEntities` / `OnEntityWake`) with single-dispatch queued removal safety.
5. **Verified existing regression test file path(s)**:
   - `tests/c_api/plugins/test_guid_lookup.c`

---

### PM-17: Win64 Client `SpatialHash::QueryCircle` Screen-Picking Prologue Collision & `libwinpthread-1.dll` Startup Failure
1. **ID / Commit SHA / Reporter or Mod context**: Win64 Client Engine Crash / Commit `6adf215` (`v1.1.3`) / Hovering mouse cursor over world entities on Windows 10/11 Steam Client (and clean Windows systems without MinGW in `PATH`).
2. **Exact Symptom**: (a) Immediate `EXCEPTION_ACCESS_VIOLATION` on the Win64 graphical Client as soon as the mouse cursor hovered over world entities (screen-picking). (b) `dbghelp.dll` failed to load on clean Windows machines due to missing `libwinpthread-1.dll`.
3. **Root Cause (Game/Engine Mechanism)**: (a) `dontstarve_steam_x64.exe` contains **two** templated instantiations of `SpatialHash::QueryCircle` with byte-identical 16-byte function prologues: `0x120330` (used by `SimProxy::FindEntities`, passing a `FindEntities` tag/vector visitor context) and `0x122040` (used by client mouse screen-picking, passing an incompatible raycast/render visitor struct!). Hooking `0x122040` as `FindEntities`'s `QueryCircle` reinterpret-cast the screen-picking context as a `FindEntities` struct! (b) Cross-compiled Win64 `dbghelp.dll` dynamically linked `libwinpthread-1.dll`.
4. **Invariant / Fix (exact files)**: (a) Corrected client `spatial_query` RVA to `0x120330` (`dst/builds/*/win64_rvas.inc`) AND added `sj_srv_query_visitor_matches` (`dst/opt/win64_engine/03_entity_and_spatial.inc`) verifying the interior `E8 rel32` visitor `CALL` target at `+0x239` before installing Opt 7. (b) Linked Win64 `dbghelp.dll` statically (`-static`) with zero external MinGW DLL imports.
5. **Verified existing regression test file path(s)**:
   - `tests/dst/test_win64_rvas.py`
   - `tests/dst/win64_engine_matrix.py`
   - `tests/c_api/dst_win64/server/02_rm3_bullet_and_spatial.inc`

---

### PM-18: `SJShape` Shaped-Table Field Misses in C++ Engine Read-Only Lua Probes
1. **ID / Commit SHA / Reporter or Mod context**: Stream B `SJShape` Integration Bug / Commit `df5e8bc` (`v1.1.5`) / Entities using shaped `EntityScript` / component tables (`SJShape` hidden classes introduced in R33/R34) during `OnPhysicsWake`, `Pathfinder:IsClear`, `OnEntitySleep`, and `OnEntityWake`.
2. **Exact Symptom**: Custom `OnPhysicsWake` / `OnEntityWake` / `OnEntitySleep` callbacks or `Pathfinder:IsClear` table options stored on shaped Lua tables were missed by C++ fast-skip probes, causing the engine to falsely classify entities with custom callbacks as no-ops!
3. **Root Cause (Game/Engine Mechanism)**: StarveJIT's `SJShape` optimization stores string-keyed object properties in a flat dense slot array (`tab->shape` + `tab->slots`) instead of the traditional Lua hash `Node` array (`tab->node` / `hmask`). The C++ engine's raw `GCtab` inspectors (`sj_lj_tab_getstr_fast` and `sj_lj_tab_is_empty_fast`) initially walked only `noderef(t->node)` and `t->asize`, returning `NULL` ("field absent" / "table empty") for properties stored in `SJShape` slots!
4. **Invariant / Fix (exact files)**: Any raw `GCtab` lookup or emptiness check in `dst/opt/` MUST consult `lj_shape` / shaped property slots alongside `array` and `node` hash chains (or delegate to shape-aware helpers). Fixed in `sj_lj_tab_getstr_fast` & `sj_lj_tab_is_empty_fast` (`dst/opt/linux/01_base_and_rvas.inc`, `dst/opt/win64_engine/01_layouts_and_patch.inc`).
5. **Verified existing regression test file path(s)**:
   - `tests/c_api/dst_win64/server/04_stream_b_sjshape_and_s31.inc`
   - `tests/c_api/dst_linux/test_dst_opt_linux_r34.c`

---

### PM-19: Multi-Round Audit Hardening: Hooked `_G.OnPhysicsWake`, `Class(props)` `__metatable`, UAF-Safe `Node*` Metatable Caches, & GC-Free Probes
1. **ID / Commit SHA / Reporter or Mod context**: Codex + Carbon Audit Rounds 3–6 / Commits `dbf7b13`, `5f385a6`, `18b2b2a`, `7461232`, `78edbe4` (`v1.2.6`) / Mods hooking `_G.OnPhysicsWake`, using `Class(props)` getter tables / `strict.lua` `__metatable`, or triggering GC steps during `WallUpdate` / `FlushPendingEntities`.
2. **Exact Symptom**:
   - Mods replacing `_G.OnPhysicsWake` or running from `@../mods/workshop-.../scripts/mainfunctions.lua` could bypass naive suffix checks on `ar.source`, skipping mod wake hooks.
   - `Class(props)` metatables with custom `__metatable` or getter tables could trigger metamethods or stale `Node*` dereferences (UAF) after table resize / GC sweep if raw `Node*` pointers were cached without `hmask` bounds and table-identity verification.
   - Interning strings via `lua_pushlstring` inside `EntityManager::WallUpdate` dirty-NetVar event probes or `OnPhysicsWake` probes could trigger an incremental GC step while raw `GCtab*`/`TValue*` pointers were live in C locals!
3. **Root Cause (Game/Engine Mechanism)**: C++ engine probes run inside Klei C++ loops (`FlushPendingEntities`, `cEntityManager::WallUpdate`) or frameless spans where triggering `lj_gc_step`, invoking `__index` Lua closures, or dereferencing a resized `GCtab->node` array causes immediate memory/GC corruption.
4. **Invariant / Fix (exact files)**:
   - **Exact Stock Script Path & Env Proof (`sj_source_is_stock_script`)**: Verifies `_G.OnPhysicsWake` closure identity, `_G` environment, and normalized stock prefix (`scripts/...`, `../data/scripts/...`, rejecting any `mods/` prefix) (`dst/opt/linux/01_base_and_rvas.inc`, `dst/opt/win64_engine/01_layouts_and_patch.inc`).
   - **256-Slot UAF-Safe Metatable & `Luna<T>` `Node*` Cache**: Stores `cached_node_idx` (verified `<= mt->hmask` and `gcref(mt->node)` non-null with matching `GCtab*` + generation epoch wrap-reset `sj_ro_mt_epoch_bump`) instead of unvalidated raw `Node*`, and checks raw `__metatable` absence before inspecting `Class` tables (`dst/opt/linux/14_entity_lifecycle_empu.inc`, `20_luna_thunk_and_tags.inc`, `dst/opt/win64_engine/04_luna_thunks.inc`).
   - **Zero-Allocation String Pinning (`starvejit_find_interned_str_pin`)**: Looks up interned `GCstr*` in the VM string table with **zero heap allocation and zero GC steps** (`vm/src/lj_api.c`, `dst/opt/linux/08_netvar_rbtree_and_events.inc`, `04_entity_manager_sleep.inc`).
5. **Verified existing regression test file path(s)**:
   - `tests/c_api/vm/test_vm_r6_audit.c`
   - `tests/c_api/dst_linux/test_dst_opt_linux_r36.c`
   - `tests/c_api/dst_win64/server/05_v117_waves12_15_and_r2.inc`

---

### PM-20: R26 `lua_close` Pointer-Reuse ABA Crash (Dengxian Live Server), R30 `net_*` `SJ_DCALL_NO_TAB_MUT` 820-Exit Storm, & R33B `cSimulation::Update` Return Clobber
1. **ID / Commit SHA / Reporter or Mod context**:
   - **R26 ABA**: Commit `3e74180` — caught live during world reset / `lua_close` -> `luaL_newstate` on Dengxian Dedicated Server.
   - **R30 820-Exit Storm**: Commit `186f48a` — trace-exit profiler diagnostic on modded prefab spawn loops.
   - **R33B `cSimulation::Update`**: Commit `adc97e6` — Linux simulation pause/step return parity.
2. **Exact Symptom**:
   - **R26 ABA**: Crash after `cSimulation` closed `lua_State *L` and `malloc`/slab allocated the *newly created* `lua_State *L_new` at the **exact same memory address `L`**, causing C++ engine caches (`g_es_stock_L`, `Luna<T>` registry refs, `Ents` refs) keyed only on `L == cached_L` to dereference dead `GCstr*`/`GCtab*` pointers from the destroyed VM!
   - **R30 820-Exit Storm**: `820` trace side-exits/aborts in prefab spawn traces calling `net_bool(guid, var, event)` / `net_*` constructors.
   - **R33B**: `cSimulation::Update` hook returned `void` / clobbered `AL` instead of forwarding Klei's `bool` (`uint8_t`) return value.
3. **Root Cause (Game/Engine Mechanism)**:
   - **R26**: Checking `if (L != g_cached_L)` is unsound across `lua_close` + `lua_open` due to allocator address reuse (ABA).
   - **R30**: `net_*` constructors call `cEntity::RegisterNetVar`, which does not mutate **Lua** tables, yet the Direct-Bridge spec omitted `SJ_DCALL_NO_TAB_MUT` (forcing `lj_opt_fwd` to flush all forwarded Lua table loads across every `net_*` constructor call in a prefab `fn()`!).
   - **R33B**: `cSimulation::Update` returns `bool` in `AL` consumed by `cGame::Update`.
4. **Invariant / Fix (exact files)**:
   - **R26**: Hooked `lua_close` / monotonic VM state generation ID (`sj_lua_state_epoch` / `sj_opt_notify_lua_close` in `dst/opt/linux/21_profiler_aba_init.inc` and `dst/opt/win64_engine/11_epochs_and_init.inc`) to purge all cached `GCtab*`, `GCstr*`, `LUA_REGISTRYINDEX` refs, and metatable caches immediately upon `lua_close`.
   - **R30**: Marked pure C++-side `net_*` constructors with `SJ_DCALL_NO_TAB_MUT` after verifying zero Lua table mutation.
   - **R33B**: Preserved and returned exact `uint8_t` (`bool`) result from `g_orig_sim_update` (`dst/opt/linux/14_entity_lifecycle_empu.inc`).
5. **Verified existing regression test file path(s)**:
   - `tests/c_api/dst_linux/test_dst_opt_linux_r26.c`
   - `tests/c_api/dst_linux/test_dst_opt_linux_r30.c`
   - `tests/c_api/dst_linux/test_dst_opt_linux_r33.c`
   - `tests/conformance/rounds/test_r30_vm_opt.lua`

---

### PM-21: DST Multi-Build (`768513`/`768736` & `768999`/`770015`) C++ Layout, Contract, `SjGccTagSet` `0x50B`, & VC9 `_Isnil` `+0x29` Fixes
1. **ID / Commit SHA / Reporter or Mod context**: Multi-Build Engine Ports & Shared ABI Migration / Commits `3d8fc3a` (`v1.2.8`), `b238f7c` (`v1.2.12`), `261626e`, `976d5c7` (`v1.3.0`) / Klei Winter's Feast (`768513`/`768736`) and March–April 2026 (`768999`/`770015`) updates + `tests/dst_gameplay/parity/probes_768513.lua`.
2. **Exact Symptom**: Across Klei's `768513`..`770015` engine updates (and shared header consolidation), unported builds or mismatched ABI structs risked:
   - Reading stale `+0x78` instead of `+0xb0`/`+0xb8` for `cPhysicsComponent::mBody` (after Klei inserted `mRelatedComponents`).
   - Mutating `proxy->comp = NULL` prematurely on Direct-Bridge `-1` bailout when `Transform` methods added `ComponentProxy::Validate` (suppressing Klei's `"Stale Component Reference"` log on fallback).
   - Missing `Physics:SetShape` synchronization when `mRelatedComponents` was non-empty.
   - Dropping Linux `cEntity::RegisterNetVar`'s new `bool` return and `luaL_where(L, 1)` + `cLogger::Log` duplicate NetVar warning.
   - Passing garbage in `CL`/`R8B` for `cAnimManager::FindBuild`/`FindAnim`'s new `uint8_t log_on_miss` trailing parameter.
   - Allocating duplicate `cComponentLuaProxy` userdata on repeated `Entity:Add*` calls in Build `768999+` instead of reusing `Ents[guid][comp_cn]`, or missing `dist_sq <= 1.6e10f` deferred sleep queueing in `UpdateEntityPosition`.
   - Miscomputing `sizeof(SjGccTagSet)` (`0x48` vs actual `0x50` with `dirty @ +0x48`) or Win64 VC9 `SjMsvcMapNode16.is_nil` offset (`+0x29`, after `color @ +0x28`) during shared header extraction (`261626e`, `976d5c7`).
3. **Root Cause (Game/Engine Mechanism)**: Klei periodically adds fields to core C++ classes (`cPhysicsComponent`, `cAnimStateComponent`, `cEntityManager`) and tightens proxy/NetVar validation contracts between Steam builds, while GCC vs VC9 STL node headers place RB-tree sentinel flags differently (`NULL` vs `_Isnil @ +0x29`).
4. **Invariant / Fix (exact files)**:
   - Parameterized all 19 C++ class layouts and 5 `SJ_DST_CONTRACT_*` flags per build in `dst/builds/<build>/meta.inc` + `dst/opt/sj_dst_abi.h` (enforced by `_Static_assert`s: `sizeof(SjDstTagSet) == 0x50`, `offsetof(SjMsvcMapNode16, is_nil) == 0x29`, `sizeof(SjMsvcMapNode16) == 0x30`).
   - Made `sj_srv_comp_resolve` (`dst/opt/win64_engine/05_db_core_leaves.inc`) and `SJ_COMMON_RESOLVE_COMP_PROXY` (`dst/opt/common/sj_opt_common_base.h`) **non-mutating on stale GUID** (`return NULL` -> Direct-Bridge returns `-1` -> stock `Resolve` logs `"Stale Component Reference"` and clears `proxy->comp`).
   - Guarded `Physics:SetShape` Direct-Bridge leaves with `!sj_phys_related_empty(comp)`, forwarded `log_on_miss` in `FindBuild`/`FindAnim`, implemented `bool` return + duplicate warning in Linux `RegisterNetVar`, enforced `dist_sq <= 1.6e10f` deferred sleep check, and reused `Ents[guid][comp_cn]` on duplicate `Entity:Add*`.
5. **Verified existing regression test file path(s)**:
   - `tests/dst_gameplay/parity/probes_768513.lua`
   - `tests/dst_gameplay/parity/run_768513_probes.py`
   - `tests/dst/win64_engine_matrix.py`
   - `tests/dst/test_verify_bin_cfg.py`

---

### PM-22: Win64 Wave-2 (`Opts 33–75D`) Pre-`v1.3.0` Verifier & Architecture Review Catches (`NOFPRCLOBBER` XMM0..5, Bullet 64B vs 32B Slab Precedence, Pure-Win32 Worker Pool, `SJShape` `FindEntities` Tag Table, & Top-K `out_k`)
1. **ID / Commit SHA / Reporter or Mod context**: Pre-`v1.3.0` Static CFG Verifier & Code Review Catches / Commits `82cd7b7`, `ffb5e06`, `1530006` (`v1.3.0`) / Win64 Wave-2 port of Linux server optimizations `Opts 33–75D`.
2. **Exact Symptom**: Four subtle bugs caught and fixed before `v1.3.0` release:
   - **(a) Win64 `NOFPRCLOBBER` XMM0..XMM5 corruption**: Upgrading `sj_srv_tagset_has_tag` to SSE2 (`_mm_loadu_si128` / `_mm_cmpeq_epi32`) caused `sj_srv_dir_ent_has_tag` (`Entity:HasTag` / `HasAnyTag` / `HasAllTags` Direct-Bridge leaves marked `SJ_DCALL_NOFPRCLOBBER`) to clobber `xmm0..xmm2`, caught immediately by `verify_bin_cfg.py` Check B (`XMM_VIOLATION`)!
   - **(b) Bullet 64B cache-line alignment regression & arena-free bypass**: Routing `btAlignedAllocInternal` through Opt 66A's 32B-aligned `{64, 80, 128, 256, 672B}` slab *before* Win64 Opt 1E's 64B-aligned `{64..512B}` contiguous `VirtualAlloc` arena gave `72B` `btCapsuleShape`s only `16B` alignment (`80B = 5 * 16B` class-1 stride) instead of 64B alignment and bypassed Opt 1E's 2-instruction range `free`.
   - **(c) Remote Client thread bloat / loader-lock & MT nondeterminism risk**: Spawning Bullet worker threads unconditionally or via `pthread` on Win64 would either pull in `libwinpthread-1.dll`, deadlock `DllMain` loader lock, spawn idle threads on pure remote clients (`is_client && net_mgr[0x309] == 0`), or randomize `SpatialHash` cell insertion order if `synchronizeMotionStates` ran concurrently.
   - **(d) `FindEntities` `SJShape` string-keyed tag table misparse & Top-K `out_k` truncation**: `sj_srv_fe_parse_tag_tv_v6` iterated `sh->nkeys` on `SJShape` tables (treating string-keyed dictionary tables `{foo = "bar"}` as valid tag lists instead of ignoring string keys like stock `lua_rawgeti(1..n)`!), and `sj_common_find_ent_topk_select` mutated `k` down to `1u` during heap extraction so `return i > 0u ? (k + 1u) : 0u` returned `2` instead of `k` whenever `k >= 3`!
3. **Root Cause (Game/Engine Mechanism)**:
   - **(a)** Win64 ABI makes `xmm0..xmm5` volatile, and `SJ_DCALL_NOFPRCLOBBER` forbids touching **any** XMM register so Tier-2 traces don't spill live `double`s around `Entity:HasTag`.
   - **(b)** `btRigidBody` is `664B` (`> 512B`), whereas shapes/manifolds are `<= 512B`.
   - **(c)** Pure remote clients only step `ThePlayer` locally (< 64 pairs), whereas dedicated/self-hosted servers step whole worlds; `SpatialHash` cell vectors depend on insertion order.
   - **(d)** `SJShape` slots hold string-keyed properties (not `1..n` integer array elements), and `k` in heap sort-down was clobbered in-place before the `return` statement.
4. **Invariant / Fix (exact files)**:
   - **(a)** Split `sj_srv_tagset_has_tag` (pure scalar `SJ_OPT_NO_SSE` `sj_common_tagset_bsearch_u32` for all `NOFPRCLOBBER` Direct-Bridge leaves) from `sj_srv_tagset_has_tag_sse2` (SSE2 `sj_common_tagset_has_tag_sse2` for non-`NOFPRCLOBBER` `cTagSet::HasTag` C++ detour `sj_srv_ts_has_hook` and `FindEntities`) in `dst/opt/win64_engine/03_entity_and_spatial.inc`, `12_opts_33_75_port.inc`, and `dst/opt/common/sj_opt_tagset_spatial.h`.
   - **(b)** Placed Opt 1E's 64B-aligned `{64..512B}` contiguous `VirtualAlloc` arena **first** in `sj_srv_bt_alloc_hook` / `sj_srv_bt_free_hook` (`dst/opt/win64_engine/02_bullet_core_and_math.inc`), falling through to Opt 66A's 32B-aligned (`21 * 32B = 672B`) class-4 slab only for `513..672B` (`664B` `btRigidBody`).
   - **(c)** Built the Win64 parallel Bullet pool (`dst/opt/win64_engine/12_opts_33_75_port.inc`) exclusively on native `kernel32.dll` `SRWLOCK` + `CONDITION_VARIABLE`, lazily initialized on first `>= 64`-pair physics tick outside `DllMain`, gated on `!sj_srv_is_pure_client()` (`0` threads on remote clients), with sequential `0..n-1` main-thread `synchronizeMotionStates` writeback.
   - **(d)** Made `sj_srv_fe_parse_tag_tv_v6` return `-1` (clean stock fallback) whenever `tab->shape != NULL` (`dst/opt/win64_engine/12_opts_33_75_port.inc`), and saved `const size_t out_k = k;` before heap extraction in `sj_common_find_ent_topk_select` (`dst/opt/common/sj_opt_tagset_spatial.h`).
5. **Verified existing regression test file path(s)**:
   - `tests/c_api/dst_win64/server/06_wave2_opts_33_75.inc`
   - `tests/dst/test_verify_bin_cfg.py`
   - `tests/dst/win64_engine_matrix.py`

---

### PM-23: RM3 `ShardClient+0x41` False Multi-Player Auto-Pause, BitStream Clean-Skip Cookie, & Win64 `Transform->mFollower` Parity
1. **ID / Reporter or Mod Context**: Steam Workshop Bug Report (`xiaoweigod`, Build `770015`: dedicated/hosted multiplayer server showed `#TheNet:GetClientTable() == 1` with 2 connected players and falsely entered *"Server Auto-Paused"* whenever the host pressed `Esc`).
2. **Exact Symptom**: On multi-shard (Master + Caves) servers once a second player joined, connected `ShardClient` replicas stopped replicating their active player/connection state across shards or clients, leaving `TheNet:GetClientTable()` missing players and allowing single-player auto-pause to freeze the live multiplayer server when one player opened the pause menu.
3. **Root Cause (Game/Engine Mechanism)**:
   - **(a) `ShardClient::Serialize` (`+0x41` dirty byte, zero NetVars)**: `ShardClient` is not an `Entity` (`ent == NULL`); its replica carries its own dirty flag at `[replica + 0x41]` with no `NetworkComponent` NetVars. Our RM3 clean-skip pre-check treated `ent == NULL` replicas with no dirty NetVars as `comp_is_clean = 1`, skipping `ShardClient::Serialize` indefinitely after initial spawn.
   - **(b) Stock `SendSerializeIfChanged` `dec == 1` with 0 Bits Written**: When `Replica::Serialize` returned `RM3SR_BROADCAST_IDENTICALLY (1)` while writing `0` payload bits, `bs->numberOfBitsUsed == 0` collided with our skipped-clean sentinel (`bits_used == 0`), causing `SendSerializeIfChanged` to skip comparing against `lastSentData` even when clearing a previously non-empty payload back to empty.
   - **(c) Win64 `Transform->mFollower` Offset**: On Win64, `[Transform + 0x30]` points to the owned `cTransformFollower` helper object (`!= NULL` whenever allocated), while the actual followed target entity pointer lives at `[mFollower + 0x50]`.
4. **Invariant / Fix (exact files)**:
   - `dst/opt/common/sj_opt_caches_rm3.h`, `dst/opt/linux/17a_wake_pacing.inc`, `dst/opt/linux/04_unit_kernels_r19_r21_r29.inc`, `dst/opt/win64_engine/09_rm3_and_netvars.inc`:
     - Audited all 11 RM3 replica vtables across all 5 builds (`765779..770015`): `ShardClient` (`ent == NULL`) now explicitly forces `comp_is_clean = 0` (`ShardClient+0x41` is always evaluated by stock `ShardClient::Serialize`).
     - Stamped `SJ_RM3_BS_CLEAN_SKIP_COOKIE` (`0x534a434cu`) into `bs->readOffset` **only** when `Serialize` is genuinely skipped via `dec == 2` (`RM3SR_DO_NOT_SERIALIZE`), distinguishing clean skips from legitimate `dec == 1` 0-bit serializations.
     - Fixed Win64 `Transform` clean check to dereference `mFollower (+0x30) -> mTarget (+0x50)` before declaring a follower inactive.
5. **Verified Existing Regression Test File Path(s)**:
   - `tests/c_api/dst_linux/test_dst_opt_linux_r20.c`
   - `tests/c_api/dst_linux/test_dst_opt_linux_r28.c`
   - `tests/c_api/dst_win64/server/02_rm3_bullet_and_spatial.inc`

---

### PM-24: Co-Located Loot-Burst / Chop-Fell-Mine Spikes (`O(P)` Bulk Pair Tombstones, Parallel Phase 3B `896 B` Manifold Slab, & Win64/DSA Parallel Bullet Parity)
1. **ID / Reporter or Mod Context**: Bilibili Community Report (`咕噜咕噜O_p`, Build `770015`: chopping/felling/mining 120+ stacked `"巨石枝"` = `tree_rock` boulders with *Don't Starve Alone* / self-hosted / dedicated server still caused a noticeable hitch on simultaneous impact).
2. **Exact Symptom**: Felling or mining 125 co-located `tree_rock` boulders (`~750` spawned loot spheres, `95,257` `ITEMS`-vs-`OBSTACLES` pairs / `191,616` manifolds across 2 substeps) caused:
   - `28.7 ms` in `ProcessDeletedEntities` (`~cPhysicsComponent` × 125 removing `29,500` pairs one-by-one) and `9.8 ms` in `btDbvtBroadphase::collide` separated-pair cleanup (`52,164` pairs).
   - `27.38 ms` in single-threaded Narrowphase Phase 3 (`43,000+` OS `posix_memalign`/`_aligned_malloc` calls after overflowing Bullet's 4,096-slot `btPoolAllocator`, plus serial `816 B`/`896 B` `btPersistentManifold` initialization on thread 0).
   - `201.6 ms` peak / `55–79 ms/tick` resting on Win64 & *Don't Starve Alone* (`DSA`), where Win64 lacked pre-masked parallel `btDbvt` broadphase (`Opt 55A`), live detours for parallel narrowphase/solver (`Opt 21A/B + 42C/D + 55D`), and `stepSimulation` substep clamping on `dontstarve_steam_x64.exe` (`maxSubSteps = 10` spiral).
3. **Invariant / Fix (exact files)**:
   - `dst/opt/common/sj_opt_bullet_pipeline.h`, `dst/opt/common/sj_opt_bullet_empu.h`, `dst/opt/linux/05_entity_postupdate_btadj.inc`, `dst/opt/linux/17b_bt_step_st.inc`, `dst/opt/linux/18_bullet_mt_narrowphase.inc`, `dst/opt/linux/19b_bullet_mt_broadphase.inc`, `dst/opt/win64_engine/02_bullet_core_and_math.inc`, `dst/opt/win64_engine/10_bullet_pipeline_and_vismask.inc`, `dst/opt/win64_engine/11_epochs_and_init.inc`, `dst/opt/win64_engine/12_opts_33_75_port.inc`:
     - **Single-Pass Bulk Pair Tombstone Compaction (`>= 64` pairs)**: Releases `m_algorithm` via stock `cleanOverlappingPair` (decrementing `gOverlappingPairs` **only** in `removeOverlappingPairsContainingProxy`, **never** in `dbvt` separated-pair cleanup), tombstones `p0 = p1 = NULL`, compacts `m_overlappingPairArray` in one `O(P)` pass preserving relative pair order, and rebuilds `m_hashTable`, `m_next`, and `SjBtAdjIndex`/`SjSrvBtAdj` in one `O(P_rem)` pass.
     - **6-Class `896 B` Manifold Slab + Deterministic Phase 3A / Parallel Phase 3B**: Expanded `SjBtAlignedSlab` (`Opt 66A`) to `{64, 80, 128, 256, 672, 896 B}`; Phase 3A pops raw manifold pointers on thread 0 in strictly ascending `pair_idx` order without touching cold cache lines, while Phase 3B initializes manifolds and emits contacts in parallel across workers whenever `((co0->m_collisionFlags | co1->m_collisionFlags) & 0x08) == 0` (`PM-07`) and `phys_threaded_flag == 0`.
     - **Win64 / DSA Parallel Pipeline & Dual-Profile Substep Gate**: Hooked `dbvt_bp_vtbl[7]` (`Opt 55A` leaf-level `(g0 & m1) && (g1 & m0)` filter + ascending `(uid0, uid1)` sort), lazy-bound Win64 parallel narrowphase and `ddw_vtable[25]` (`buildAndProcessIslands`) parallel island/128-color giant solver whenever `!sj_srv_is_pure_client()`, and resolved substeps via `sj_srv_bt_resolve_step_params_ex` (`PM-02` uncapped `maxSubSteps = 4` on pure remote clients; `PM-01` `maxSubSteps = 10 -> 2` floor on 60 Hz Dedicated/Self-Hosted/DSA worlds).
4. **Verified Existing Regression Test File Path(s)**:
   - `tests/c_api/dst_linux/test_dst_opt_linux_r36.c`
   - `tests/c_api/dst_win64/server/06_wave2_opts_33_75.inc`
