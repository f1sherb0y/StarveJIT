# 04 — DST Win64/Proton Client Internals: FE/BE Dual-VM Lifecycle, `NetPace`, ANGLE/GLES2, `FPSUnlock`, `AnimTween` & Third-Party Client Mods

> **Part of the [StarveJIT Engineering Knowledge Base](README.md).** Read this document before editing `dst/opt/win64_client/`, `workshop/`, `dst/inject/sj_win64_lua_fps_bridge.inc`, `tests/dst_gameplay/frame_pacing/`, or `tests/dst_gameplay/win64_gui/`.

---

## Part A: Undocumented DST Client Mechanisms

### A.1 Frontend / Backend Dual-VM Lifecycle (`Load FE` vs `Unload FE -> LOAD BE`), Background `WorldGen` Thread, and Dual-Profile Hook Architecture

1. **Three Distinct `lua_State` Contexts Inside `dontstarve_steam_x64.exe`:**
   - **Frontend VM (`Load FE`):** Created at client boot via `luaL_newstate()` to drive `TitleScreen`, `NetworkLoginPopup`, `MultiplayerMainScreen`, `ServerCreationScreen`, and `ModsScreen`. Crucially, Klei's VFS only mounts frontend assets and `client_only_mod = true` mods during `Load FE`; **server/all-clients mod `PrefabFiles` and backend asset archives are NOT mounted in `Load FE`**.
   - **Backend / In-World VM (`Unload FE -> LOAD BE`):** Triggered whenever the client enters a session — including `TheNet:StartClient("127.0.0.1", 10999)` (joining remote or locally launched dedicated Master+Caves shards) and `StartNextInstance(...)` (shard migration / world reset / disconnect back to menu). The engine executes `Unload FE` — calling **`lua_close(L_fe)`** to destroy the entire Frontend `lua_State` — mounts session mod archives, and executes `LOAD BE` by calling **`luaL_newstate()`** to create a brand-new Backend `lua_State` that re-evaluates `modmain.lua` from scratch for `LobbyScreen` -> `ThePlayer` + `HUD`.
   - **Asynchronous Background `WorldGen` Thread:** During world generation, DST spawns a separate OS thread running `scripts/worldgen_main.lua` (`ModManager:LoadMods(true)` where `is_worldgen == true`, `ModManager.worldgen == true`, or `_G.WORLDGEN_MAIN ~= nil`) concurrently with the main/render threads.

2. **Undocumented Lifecycle & UI Screen Traps:**
   - **Trap 1 — `ForceEnableMod` on Server Mods Triggers Native `asyncfilesexist.cpp(61)` Assertion:** Putting `ForceEnableMod("workshop-1909182187")` (*Functional Medal*), `ForceEnableMod("workshop-3014076942")` (*Xuan'er*), or any `all_clients_require_mod = true` server mod in client `mods/modsettings.lua` forces `ModManager` to load that server mod during `Load FE`. Because backend `PrefabFiles` and asset bundles only mount during `LOAD BE`, Klei's background `FilesExistAsyncThread` fatally asserts at `asyncfilesexist.cpp(61)` before reaching `TitleScreen`. Server mods must **only** be enabled via cluster `Master/modoverrides.lua` + `Caves/modoverrides.lua` (which the client auto-loads during `StartClient -> LOAD BE`); `modsettings.lua` may only `ForceEnableMod` `client_only_mod = true` mods (e.g., `workshop-3853257361`, `workshop-3479690934`).
   - **Trap 2 — `Unload FE -> LOAD BE` Wipes Module-Local Lua State Machines:** Because `StartClient` closes `L_fe` and re-runs `modmain.lua` in a fresh `L_be`, any `local state = "INIT"` in a client mod or E2E driver resets back to `"INIT"` upon entering `LobbyScreen`. Menu-driving hooks must check `active.name == "LobbyScreen"` and `ThePlayer ~= nil and ThePlayer.HUD ~= nil` **unconditionally** before any `state == "INIT"` Main Menu branch.
   - **Trap 3 — `LaunchingServerPopup` Masquerades as `"PopupDialogScreen"`:** `screens/redux/launchingserverpopup.lua` subclasses `PopupDialogScreen` without overriding `self.name`, so `TheFrontEnd:GetActiveScreen().name == "PopupDialogScreen"` while self-hosted `StartDedicatedServers` shards are booting. Blindly auto-dismissing `"PopupDialogScreen"` pops `LaunchingServerPopup`'s Cancel callback and aborts shard startup; code must test `not active.serverinfo and active.buttons and #active.buttons == 1`.
   - **Trap 4 — `lua_close` ABA Pointer Reuse Across `Unload FE -> LOAD BE`:** Windows heap allocators frequently assign the newly created `L_be` (or new `GCtab*`s) the **exact same pointer address** just freed by `lua_close(L_fe)`. `sj_dst_lua_close` (`dst/inject/sj_dst_inject_win64.c`) must invoke both `sj_dst_opt_win64_on_lua_close(L)` and `sj_dst_opt_win64_server_on_lua_close(L)` to purge cached `lua_State*` / `cSimulation*` / `GCtab*` pointers, drop any queued/mid-wake `NetPace` state, and reset playback/epoch caches.
   - **Trap 5 — Client vs Dedicated Server `SteamGameServer_Shutdown` Exit Hook Exclusion:** `sj_win64_register_steam_cleanup()` (registering `SteamGameServer_Shutdown` on `msvcr90.dll!_onexit` so Windows dedicated shards release UDP query sockets cleanly) MUST be gated on `!g_profile->is_client` (`dontstarve_dedicated_server_nullrenderer_x64.exe` only); invoking `SteamGameServer_Shutdown` inside the Steam GUI client corrupts client Steamworks state.
   - **Trap 6 — Klei Client VFS Traps (Steam UGC Precedence, `io.open("unsafedata/...")` `PersistUserStorage` Redirect, and `<DST>/data/unsafedata/fileforpackaging` Hash Check):**
     1. *Steam UGC overrides `<DST>/mods/workshop-<id>`:* Whenever `steam.exe` is running, Klei's VFS mounts subscribed V2 UGC mods (`workshop-3853257361`) from `steamapps/workshop/content/322330/3853257361`, ignoring edits in `<DST>/mods/workshop-3853257361` unless staged under a non-UGC local mod folder or updated in the UGC directory.
     2. *`io.open("unsafedata/...")` maps to `PersistUserStorage`, NEVER `<DST>/data/unsafedata/`:* Klei's `KleiFile::SetPathRedirect("unsafedata/", ...)` maps `"unsafedata/..."` for both reads and writes to `Documents/Klei/<conf_dir>/[<userid>/]client_save/unsafedata/` (`-persistent_storage_root` / `-conf_dir`). Because all mods share `unsafedata/` write access, native-to-companion-mod status (`workshop/modmain.lua`) MUST use read-only C getters on `_G.starvejit` (`starvejit.updater_ready_version()` in `dst/inject/sj_dst_inject_win64.c`) whenever StarveJIT is active, falling back to `PersistUserStorage` `client_save/unsafedata/starvejit_updater_status.txt` strictly as a display-only hint on unported DST builds (`_G.starvejit == nil`).
     3. *Keep `<DST>/data/unsafedata/fileforpackaging` intact:* Never write into `<DST>/data/unsafedata/`, and when staging isolated GUI E2E scratch directories (`tests/dst_gameplay/win64_gui/selfhost_master_caves.ps1`, `tests/dst_gameplay/win64_gui/dedi_heavy_mods_1504.ps1`, `tests/dst_gameplay/frame_pacing/run.ps1`), preserve `fileforpackaging` so DST does not raise its `"Game File Hash Mismatch"` (`"游戏文件哈希值不匹配"`) startup popup.

3. **Dual-Profile Win64 Binary Architecture (`dontstarve_steam_x64.exe`):**
   - When `bin64/dbghelp.dll` injects into `dontstarve_steam_x64.exe` (and no conflicting third-party proxy DLL is present in `<exe_dir>\`), StarveJIT installs **two** orthogonal C++ optimization layers:
     1. **Unified Dual-Profile Simulation Engine** (`dst/opt/sj_dst_opt_win64_server.c` -> `dst/opt/win64_engine/01..12_*.inc`): **Opts 1–75D** (252 Direct-Bridge C++ leaves, 33 `Luna<T>` thunks, `SpatialHash` / `FindEntities v6`, `EMPU v6`, Opt 66A 5-class `{64..672 B}` aligned Bullet slab, and Opt 42 pure-Win32 `SRWLOCK` + `CONDITION_VARIABLE` parallel Bullet narrowphase worker pool — active in Self-Hosted / DontStarveAlone caves-less worlds where `cNetworkManager[+0x15c] m_isServer != 0`, and automatically idle on pure remote clients).
     2. **Client-Exclusive Render & Network Pacing Layer** (`dst/opt/sj_dst_opt_win64.c` -> `dst/opt/win64_client/`): **Opt 3** (`NetPace` + `PhysDefer`), **Opt 7** (`BloomCull`), **Opt 8/8B** (`UniformCache` + `BoneTrim`), **Opt 9** (`FPSUnlock`), **Opt 10** (`AnimTween`), plus opt-in **`AnimMeshCache` / `StencilTexture`** (`STARVEJIT_DST_OPT_ANIM_MESH_CACHE=1`) and **`RenderbufferRelease`** (`STARVEJIT_DST_OPT_RENDERBUFFER_RELEASE=1`).

---

### A.2 ANGLE (`1.0.0.2249`) / EGL / GLES2 Rendering Pipeline, Threading & Software QPC Frame Limiter

1. **Dedicated Render Thread vs 30 Hz Simulation Thread:**
   - DST Win64/Proton renders via Klei's bundled **ANGLE `1.0.0.2249`** (`libEGL.dll` + `libGLESv2.dll` translating OpenGL ES 2.0 to D3D9/D3D11).
   - Simulation logic runs on the main/sim thread at a fixed **30 Hz** (`1/30 s = 33.333 ms` world tick), serializing snapshot render packets (`cRenderAnimData`, `cVFXEffect`, `cImageDrawable`) into `cRenderer`'s command list. A separate **render thread** consumes those packets, issues GLES2 calls, and calls `libEGL.dll!eglSwapBuffers(EGLDisplay, EGLSurface)`.
   - **Cross-Thread Invariant:** Render-thread hooks (`DrawAnimFrame`, `mesh_matrix`, `ApplyUniforms`, `SetRenderTarget`, `eglSwapBuffers`) must **NEVER** dereference `cSimulation*`, `lua_State*`, or live `cAnimStateComponent*` (entities and components can be destroyed on the sim thread while their `cRenderAnimData` packet is still queued for the current render frame!).

2. **Dual Frame Limiters (`cGame` QPC Limiter + `libEGL` Swap Interval):**
   - `[cSimulation + 0xb8]` (`SJ_SIM_WIN_OFF_GAME_PTR`) points to `cGame*`:
     - `float mTargetFrameInterval` at `[cGame + 0x1d0]` (`SJ_WCLI_WIN_OFF_GAME_FRAME_INTERVAL`): stock `1.0f / 60.0f` (`0.016666668f`), enforced by a QPC busy/sleep pacing loop on the main loop.
     - `uint8_t mNetbookMode` at `[cGame + 0x1d4]` (`SJ_WCLI_WIN_OFF_GAME_NETBOOK_MODE`): when non-zero, locks software pacing to `1/30f` (`30 FPS`) with `Sleep(1)`.
   - Unlocking client FPS above 60 Hz requires **both** lowering `[cGame + 0x1d0]` AND controlling VSync via `libEGL.dll!eglSwapInterval(dpy, interval)` on the render thread. Setting `[cGame + 0x1d0] = 1/hz` while `eglSwapInterval == 1` creates a **two-limiter phase-beat stutter** between QPC software sleeps and hardware VBlank (`Opt 9` sets software interval to `1.0f / (hz + 6)` in `auto` VSync mode so VBlank is the sole pacer).
   - **ANGLE Iconic/Minimized Surface Trap:** Calling `eglSwapInterval` while the Win32 window is minimized (`IsIconic(hwnd) != 0`) on bundled ANGLE `1.0.0.2249` can stall subsequent presents or provoke D3D swap-chain resets. Furthermore, toggling windowed/fullscreen recreates the `EGLSurface` (resetting the driver's swap interval back to default behind the engine's back).

3. **Multi-Pass `cRenderer` (`render_pass`, Stencil/Fade Passes) & `cShader::ApplyUniforms` Stack Churn:**
   - `[cRenderer + SJ_WCLI_WIN_OFF_RENDERER_RENDER_PASS]` equals **`1`** during the offscreen **Bloom** pass (`SetRenderTarget`) and **`2`** during the main **World/Scene** pass.
   - Translucent / fading animations execute **two draws per render frame** inside the World pass: a **Stencil write pass** (`a21 == 7`, `ALWAYS/REPLACE`, colour mask `0,0,0,0`) followed by a **Colour pass** (`a21 == 6`, stencil test keeping overlapping limbs from double-blending alpha); normal opaque/alpha draws have `a22 == 1`.
   - `C->mesh_tick` (`g_exe_base + C->mesh_tick`) increments once per presented frame right after `SwapBuffers`.
   - **`cShader::ApplyUniforms` (`04_opt7_8_bloom_gles2_init.inc`):** Each `cShader` holds VS and PS `cShaderStage`s (`idx_begin..idx_end` at `+0x40..0x48`), `cUniformDef` vector (`stride 0x48`), and `cUniformBinding` entries (`stride 0x18`: `hash @ +0x00`, `last_applied_ver @ +0x10`, `gl_loc @ +0x14`) resolved via `cUniformTable` hash buckets into `cUniformStack`s (`stride 0x90`, `depth @ +0x88`, 16B stack entries `{uint32_t ver @ +0x00, void *data_ptr @ +0x08}`). Every push/pop on a uniform stack increments `ver` monotonically even when the float payload bytes (`MatrixP`, `MatrixV`, `TIMEPARAMS`, colour multipliers, etc.) are bit-identical to the last upload on `(gl_prog, gl_loc)`.
   - **ANGLE Sampler-Array Quirks & `cRenderBufferManager` Handle Reuse:**
     - Bundled ANGLE `1.0.0.2249` misassigns texture units when a GLSL `uniform sampler2D ARR[N]` has unused trailing array slots; multi-page custom shaders must keep stock `uniform sampler2D SAMPLER[2]` (units `0, 1`) and declare extra pages as scalar `uniform sampler2D sjPage2, sjPage3, sjPage4` on high texture units (`5, 6, 7`).
     - ANGLE `GetVertexAttribiv(attr, GL_VERTEX_ATTRIB_ARRAY_SIZE)` returns `0` (not `4`) for a never-bound disabled attribute array; passing `size=0` back to `glVertexAttribPointer` raises `GL_INVALID_VALUE`.
     - OpenGL immediately recycles deleted VBO/renderbuffer integer IDs on the next `glGenBuffers`/`glGenRenderbuffers`; if `cRenderer::mCurVBO0` (`+0x60`) caches the old ID, DST skips `glBindBuffer` for the new buffer unless `mCurVBO0` is invalidated to `UINT32_MAX`.

---

### A.3 Animation Clock & Dual-Path `DrawAnimFrame` Submission Pipeline

1. **DST's 30 Hz Animation Clock & Two-Cycle Loop-Wrap Quirk:**
   - Discrete animation frame selection uses `(uint32_t)((raw_time + 0.001f) * anim_fps) % num_frames` (`+0.001f` bias absorbs float32 `1/30` accumulation drift).
   - **Undocumented Loop-Wrap Quirk:** For looping clips (`play_mode == 1`), DST does **not** immediately wrap `raw_time` at `1 * duration` (`num_frames / anim_fps`). Instead, it allows `raw_time` to advance into a **second cycle** and subtracts one `duration` cycle when wrapping **`2 * duration -> 1 * duration`** (e.g., on a 16-frame 30 FPS clip, `raw_time` steps `31/30 -> 32/30` and wraps to `17/30`, in addition to `duration -> 0` wraps). Any sub-frame interpolator that only recognizes wraps near `raw_time < dt` misclassifies `32/30 -> 17/30` as a backward seek!
   - **Sim-to-Render State Split & Paused `Deserialize` Bug:** `cAnimStateComponent` owns `dt_multiplier`, local/replicated `paused`, and `AnimateWhilePaused`, whereas `cRenderAnimData` (`drawable @ +0xb0`) only copies `play_mode`, `raw_time`, and `while_paused`. Worse, in `AnimState::Deserialize`, when a remote server sends a **time-only update packet while the animation is paused**, stock DST updates the component's network time field (`+0x294`) without refreshing `cDrawableAnim::mTime` (`+0x74`), leaving the render packet's `raw_time` stale unless mirrored on the sim thread.

2. **26-Argument `DrawAnimFrame` Dual Submission Paths (`sj_fps_tween_win64.h`, `sj_anim_mesh_win64.h`):**
   - Each `AnimFrame` stores `uint32_t elem_count` at `[frame + 0x10]` and a contiguous array of **48-byte (`0x30`) `cAnimElement`s** starting at `[frame + 0x18]`:
     - `+0x00`: `uint32_t layer_hash`
     - `+0x10`: `uint32_t symbol_hash`
     - `+0x20`: `uint32_t frame_num` (atlas sprite frame index)
     - `+0x24..+0x2e`: **6 IEEE-754 FP16 half-floats** (`m00, m10, m01, m11, tx, ty`) representing a 2D affine matrix `[[m00, m01, tx], [m10, m11, ty]]`. Because FP16 has only a 10-bit mantissa, coordinates around `|tx|, |ty| ~ 170` (typical HUD/character offsets) have **`0.125`-unit quantization steps**, making raw FP16 interpolation visibly jittery at 120–240 FPS.
   - **Path 1 — GPU `FastAnim` Skinned Uniform Path (`a24 != 0`):**
     - Uploads `fastanim_bones` (`hash = 0x16b27f9d`, uniform type `4` `vec4[]`, up to 32 elements = 64 `vec4`s: `{m00, m01, tx, m10}`, `{m11, ty, 1.0f, 0.0f}`).
     - **Reverse Packing Invariant:** `DrawAnimFrame` iterates `edi = 0 .. elem_count - 1`, computes **`idx = elem_count - 1 - edi`** (back-to-front draw order!), looks up the symbol's vertex range, **skips packing any bone where `range == NULL || range[3] == 0`** (leaving no slot/gap for empty symbols or checking slot alignment), and uploads `64` `vec4`s via `glUniform4fv` (trimmed by **Opt 8B `BoneTrim`** via TLS `g_tls_fastanim_active_vec4s` to `clamp(elem_count * 2, 2, 64)`).
   - **Path 2 — CPU Per-Element `mesh_matrix` Path (`a24 == 0`):**
     - Used whenever an entity has equipment/skin `OverrideSymbol`s, multi-atlas pages (`>2` samplers), stencil fades, UI animations (`UIAnim`), or **recursive child attachments** (`0x120`-byte `cChildAnimAttachment` records iterated by `mesh_child_loop`, identifiable inside `DrawAnimFrame` because `a26 == 0` and `(uint32_t)a25 == UINT32_MAX`).
     - Calls `mesh_matrix(Matrix4x4 *out, const cAnimElement *elem, float float_off2)` to unpack the 6 FP16 values into a 4×4 matrix, adding `float_off2` to `ty` (`out[7]`) **if and only if `elem->symbol_hash == 0x64c0fbaf`** (Klei's water/float bobbing FX symbol).

---

### A.4 RakNet `ReplicaManager3::OnFramePacket` Client Packet Phases

On pure remote clients (`cNetworkManager::m_isServer == 0` at `+0x15c`; `ReplicaManager3*` at `+0x150`), `cNetworkManager::Update` drains all incoming RakNet packets (`while ((pkt = peer->Receive()) != NULL)`) **before** `StaticScheduler` tick-0 tasks and component updates run for that frame.

For packet ID `0x8c` (`ID_REPLICA_MANAGER_STATE_PACKET`), stock `ReplicaManager3::OnFramePacket` executes **four coupled phases inside a single C++ function call**:

1. **`CONSTRUCT` (`DeserializeConstruction`):**
   - Reads `[has_entry bit] -> [24-bit NetworkID] -> [is_new bit] -> [bit-length] -> [temp_bs]`.
   - Calls `conn->AllocReplica`, assigns `NetworkID` in `NetworkIDManager`, and runs `Entity` + Lua prefab construction (`SpawnPrefab`).
   - **Two critical side effects during `CONSTRUCT`:**
     1. Newly spawned physics prefabs immediately call `PhysicsComponent::AddRigidBody` at the default origin **`(0, 0, 0)`** because their real `(x, y, z)` coordinates have not been deserialized yet (those arrive in Phase 4 `SERIALIZE`!).
     2. Prefab constructors schedule tick-0 static tasks (`inst:DoStaticTaskInTime(0, RegisterNetListeners)` in `container_classified.lua`, `inventory_classified.lua`, `player_classified.lua`) that **assume Phase 4 `SERIALIZE` (`OnReplicateEntity` / `Deserialize`) will have populated `inst._slottasks = {}` and `_parent` links before the end of the current frame!**
2. **`POST_CONSTRUCT` (`PostDeserializeConstruction`):**
   - Commits newly constructed replicas into `conn->constructedReplicaList` and cross-connection query lists.
3. **`DESTRUCT` (`PreDestruction` / `BroadcastDestructionList` / `DeallocReplica`):**
   - Tears down retired replicas, dereferences `NetworkID`s, and frees replica wrappers before state updates run (preventing `NetworkID` reuse/dangling reference collisions within the same snapshot).
4. **`SERIALIZE` (`OnSerialize` / `Deserialize`):**
   - Reads `[has_entry bit] -> [24-bit NetworkID] -> [bit-length] -> [temp_bs]`.
   - Deserializes `Transform` (moving newly constructed entities from `(0, 0, 0)` to their real world `(x, y, z)`!), `NetworkComponent`, `NetVars`, `AnimState`, classified parent links, and fires `OnReplicateEntity`.

**Fundamental Client Invariant:** `CONSTRUCT -> POST_CONSTRUCT -> DESTRUCT -> SERIALIZE` for a single RM3 packet form an **indivisible single-frame transaction**. Yielding mid-packet between `CONSTRUCT` and `SERIALIZE` lets `StaticScheduler` tick-0 tasks and HUD scripts observe half-constructed classified entities before `SERIALIZE` runs, causing fatal assertions and broken parent links! Only **deferred Bullet `btDynamicsWorld::addRigidBody` insertion (`SJ_PHASE_PHYSICS_WAKE` / `PhysDefer`)** — after `SERIALIZE` has already moved rigid bodies to their true `(x, y, z)` — and **inter-packet boundaries** may safely yield across render frames.

---

### A.5 World startup and the two 30 Hz schedulers

On Win64 build `770015`, `cSimulation::Update` drains the static scheduler before the simulation scheduler. A zero-delay task runs at the next tick of its own clock. The world network prefab schedules session resume on the static clock. Each `worldmigrator` schedules portal registration on the simulation clock. A multi-tick startup update can therefore resume a player at static tick 1 while `GetTick() == 0`. Limiting that update to one tick moves resume to the next frame, after the simulation clock has advanced but before its tick-1 tasks run.

---

## Part B: Complete Issue Postmortem Entries

Every regression test path cited in Field 5 below has been verified to exist on disk (`test -f`) at `HEAD` (`v1.3.0`).

---

### CLI-01: `NetPace` Mid-Packet Yielding (`container_classified._slottasks` Assertion, Initial-Join / Character-Swap Broken HUD, PostProcessor Bloom Corruption & Lag-Comp Input Delay)
1. **ID / Commit SHA / User or Mod Report:**
   - Commits: `594a0b7` (initial FIFO `NetPace`), `93f9ca0` (`PhysDefer`), `b540314` (3s join exemption), `a3a0bf8` (`m_doneLoadingMap` + quiet window), `2c515db` (`_G.ThePlayer == nil` character-swap guard), `bec0ce8` (decoupled `UpdateGC` + live-sim validation), **`6f3672b` (`STARVEJIT-10` / `STARVEJIT-14`, `v1.1.4`)**, and **`78edbe4` (`A-10` + non-construction packet zero-delay + `Opt 9A` client lag-comp `maxSubSteps`, `v1.2.6`)**.
   - Reports: Sentry `STARVEJIT-10` (`scripts/prefabs/container_classified.lua:10: assertion failed!`), `STARVEJIT-14` (`Stale Component Reference`), `scripts/widgets/inventorybar.lua:435` crash on server join, initial-join Bloom/PostProcessor visual corruption, mid-session Celestial Portal / `c_despawn()` character-swap missing HUD/washed-out camera, and movement prediction rubber-banding with lag compensation ON.
2. **Exact Symptom:**
   - Joining a heavily populated server, teleporting into a 1,500-entity base, or swapping characters mid-session crashed with `container_classified.lua:10: assertion failed!` (`assert(inst._slottasks == nil)`), `inventorybar.lua:435`, or `Stale Component Reference`, or left the player with a washed-out screen, corrupted Bloom shader state, missing inventory bar, or delayed movement prediction (`locomotor`) when "Movement Prediction" (Lag Compensation) was enabled.
3. **Root Cause (Client Mechanism):**
   - Early `Opt 3 NetPace` yielded across render frames *between* `SJ_PHASE_CONSTRUCT` and `SJ_PHASE_SERIALIZE` when the 5 ms frame budget expired. `container_classified` spawned during `CONSTRUCT` and scheduled `DoStaticTaskInTime(0, RegisterNetListeners)`, which fired at the end of Frame $N$ before `SERIALIZE` (`OnReplicateEntity`, which initializes `inst._slottasks = {}` and links `player_classified` / `inventory_classified`) ran in Frame $N+1$ — tripping `assert(inst._slottasks == nil)` or exposing unlinked `ThePlayer` replicas!
   - During initial map load (`m_doneLoadingMap == 0` at `cNetworkManager + 0x168`) and mid-session character swaps (`_G.ThePlayer == nil`), pacing construction packets delayed initial player/classified/postprocessor setup past DST's loading barrier.
   - Without `PhysDefer`, `CONSTRUCT` inserted hundreds of `btRigidBody` instances at `(0, 0, 0)` into Bullet's Dbvt broadphase before `SERIALIZE` moved them to `(x, y, z)`, causing massive $O(N^2)$ origin overlap spikes.
   - Queueing pure `SERIALIZE`-only packets behind packet-boundary budgets delayed `locomotor` lag-compensation position acknowledgements by 1+ frame, while client Bullet physics capped at `maxSubSteps = 2` under-stepped 60 Hz client lag-comp prediction ticks.
4. **Invariant / Fix (exact files):**
   - `dst/opt/win64_client/03_opt3_netpace.inc` (`sj_advance_active_pkt`, `sj_hook_rm3_on_frame_packet`, `sj_hook_phys_add_body`, `sj_netpace_drain_cb`, `sj_is_initial_join_phase`):
     - **Atomic Single-Frame Packet Rule:** `SJ_PHASE_CONSTRUCT -> SJ_PHASE_POST_CONSTRUCT -> SJ_PHASE_DESTRUCT -> SJ_PHASE_SERIALIZE` **MUST execute 100% atomically to completion within the same frame** for any started RM3 packet (`6f3672b`).
     - **Only Two Legal Yield Points:** (a) **`SJ_PHASE_PHYSICS_WAKE` (`PhysDefer`)**, which intercepts `PhysicsComponent::AddRigidBody` during `CONSTRUCT`, lets `SERIALIZE` set final `(x, y, z)` transforms, and inserts bodies into `btDynamicsWorld` in 16-body budget-checked slices (draining stale bodies immediately before any subsequent packet's `DESTRUCT`/`SERIALIZE`); and (b) **FIFO packet boundaries**, bounded by a `10.0 ms` max queue staleness cap (`SJ_NETPACE_MAX_STALE_TICKS`) and `256`-packet / `4 MiB` safety drain thresholds.
     - **Non-Construction Zero-Delay Fast-Path (`78edbe4`):** When `g_np.q_count == 0 && !g_np.active.in_progress` and a packet's first bit (`has_construct`) is `0`, `sj_pkt_has_construction` passes it straight to `g_orig_rm3_on_frame_packet` with **0 queuing delay**, keeping lag-compensation acks instant.
     - **Join & Character-Swap Bypass + Single Plugin Pump (`A-10`):** Bypasses pacing while `m_doneLoadingMap == 0`, `_G.ThePlayer == nil`, or within the 2 s post-burst / 5 s post-load quiet window (`a3a0bf8`, `2c515db`), validates live `cSimulation*` + `RakPeerInterface*` before draining via decoupled `UpdateGC` hook (`bec0ce8`), and fires `conn_vtable[11]` plugin update pump **at most once** when `SERIALIZE` falls through into `PHYSICS_WAKE` on the same frame (`78edbe4`).
   - `dst/opt/win64_engine/02_bullet_core_and_math.inc`: **Opt 9A (`78edbe4`)** keeps client Bullet `stepSimulation` at stock `maxSubSteps = 4` (`is_client_profile` default) so 60 Hz lag-compensation prediction never loses substeps.
5. **Verified Existing Regression Test File Path(s):**
   - `tests/c_api/dst_win64/test_dst_opt_win64_client.c`
   - `tests/c_api/dst_win64/test_dst_opt_win64_r12.c`
   - `tests/dst_gameplay/check_character_swap.py`
   - `tests/dst_gameplay/win64_gui/dedi_heavy_mods_1504.ps1`

---

### CLI-02: Server RM3 `QueryReplicaList` Cutoff Splitting Client Player & Classified Replicas on Character Swap
1. **ID / Commit SHA / User or Mod Report:**
   - Commit: **`adeb224` (`v1.1.1`)** — user report of broken client screen & missing HUD after Celestial Portal character swap when connected to a StarveJIT Linux server.
2. **Exact Symptom:**
   - After swapping characters in multiplayer, the client screen turned washed-out (uninitialized vision/colour-cube post-processing) and the bottom inventory bar / status HUD failed to appear.
3. **Root Cause (Client Mechanism):**
   - An early server-side `ReplicaManager3` 256-entity / 1.8 ms construction cutoff split `ThePlayer` prefab construction from its companion `player_classified` and `inventory_classified` replicas across separate network snapshots. On the client, `ThePlayer`'s tick-0 HUD/PostProcessor initialization expects its classified child replicas to arrive in the **same** RM3 snapshot burst.
4. **Invariant / Fix (exact files):**
   - `dst/opt/linux/06_guid_rm3_vismask.inc` (originally `dst/opt/sj_dst_opt_linux.c`) & `dst/opt/win64_engine/02_bullet_core_and_math.inc`: Removed the 256-entity and 1.8 ms construction cutoffs in `QueryReplicaList` (`STARVEJIT_DST_SERVER_REPLICA_BUDGET` is now a deprecated no-op), preserving atomic full-burst replica construction per connection while keeping flat vector scan optimizations.
5. **Verified Existing Regression Test File Path(s):**
   - `tests/dst_gameplay/check_character_swap.py`
   - `tests/c_api/dst_linux/test_dst_opt_linux_r10.c`

---

### CLI-03: Inventory Mouse-Hover Severe Lag (`"鼠标指针一移动到物品栏就会异常的卡 移出去又恢复"`)
1. **ID / Commit SHA / User or Mod Report:**
   - Commits: **`a01f814` (`STARVEJIT-KY` / `STARVEJIT-KS` / `STARVEJIT-PW` / `STARVEJIT-PM` / `STARVEJIT-QA`, Cluster 6, `v1.2.13`)**, building on **`da8ab95` (`v1.1.8`)** (`HOOK_EVENTMASK` hotcall/JIT suppression, *信息卡片 / Info Card* `workshop-3783735406`) and paired in `v1.2.13` with **`19e36c5`** (4-way `SJTNewFB` ASLR collision thrash fix).
   - User Report (Bilibili / Steam Workshop): *"鼠标指针一移动到物品栏就会异常的卡 移出去又恢复"* (moving the mouse cursor onto the inventory bar causes severe frame drops/stutter; moving the cursor back out immediately restores smooth FPS).
2. **Exact Symptom:**
   - Normal in-world gameplay ran smoothly at 60–240 FPS, but the moment the mouse pointer hovered over any `InvSlot` / `ItemTile` in the bottom inventory bar (or container slots), FPS cratered with continuous multi-millisecond frame spikes; moving the pointer off the inventory bar immediately restored full frame rate.
3. **Root Cause (Client Mechanism):**
   - When the cursor hovers over an inventory item (`InvSlot:OnGainFocus` + per-frame `Hoverer:OnUpdate` / tooltip refresh), encrypted item-card / tooltip mods (such as *信息卡片 / Info Card* `workshop-3783735406` Chilla-VM and anti-tamper wrappers) invoke **`debug.sethook(fn, "c")` -> `debug.sethook()`** on every hovered frame while building item stats/descriptions.
   - In `vm/src/lj_dispatch.c` (`lua_sethook`), every `0 -> LUA_MASKCALL` transition (`(mask & ~oldmask) != 0`) calls **`lj_trace_flushall(L)`** (`vm/src/lj_trace.c`).
   - Because in-world gameplay had a **non-empty** Tier-2 trace cache (`flushed_live > 0`), **every single hovered frame** wiped 100% of compiled Tier-2 traces and called `lj_mcode_free(J)` (`VirtualFree` on the MCode arena), after which DST's hot simulation/UI loops immediately hit `hotloop` again in the same frame, synchronously `VirtualAlloc`ing, recording IR, and assembling dozens of traces — only to be flushed and `VirtualFree`d again 16 ms later on the next hovered frame (**60–240 full trace-cache wipe + recompile cycles per second**!). Once the mouse cursor moved off the inventory (`OnLoseFocus`), `debug.sethook` stopped firing, traces stayed resident, and FPS instantly recovered.
   - Compounding UI table-allocation churn on Win64 ASLR (`19e36c5`), two hot `BC_TNEW` closures (such as per-frame widget `Vector3`/`RGBA`/tooltip line tables) colliding in the 1-way `SJTNewFB` feedback table perpetually overwrote each other's feedback tag (`(pc ^ cl)`) on every allocation.
4. **Invariant / Fix (exact files):**
   - `vm/src/lj_jit.h`, `vm/src/lj_trace.c` (`lj_trace_flushall`, `lj_trace_hot`, `lj_trace_stitch`):
     - **Progressive Low-Yield Flush-Thrash Cooldown Backoff (`a01f814`):** Added `sj_compiles_since_flush`, `sj_flush_thrash_streak`, and `sj_hot_cooldown`. Whenever `lj_trace_flushall` flushes a non-empty cache (`flushed_live > 0`) with `< 16` traces compiled since the prior flush, `sj_flush_thrash_streak` increments; once `streak >= 32`, `sj_hot_cooldown = 64u << min(streak - 32u, 10u)` (up to `65,536` hotloop/stitch skips), suppressing pointless Tier-2 re-recording during continuous hover-hook storms while Tier-1 MJIT + CVM continue executing at native speed (unaffected by `lj_trace_flushall`!). Once hovering ends and `>= 64` traces compile cleanly without flushing, `sj_flush_thrash_streak` and `sj_hot_cooldown` reset to `0`.
     - **O(1) Empty-Cache Short-Circuit (`a01f814`):** When `!was_recording && J->freetrace == 0 && J->mcarea == NULL && J->sj_mcslabs == NULL && J->szallmcarea == 0`, `lj_trace_flushall` returns in $O(1)$ without scanning `J->trace[]` or touching OS memory.
   - `vm/src/lj_dispatch.c` (`lj_dispatch_call`) & `vm/src/lj_trace.c` (`da8ab95`): Suppresses hotcall/Trace-JIT triggers whenever `(g->hookmask & HOOK_EVENTMASK) != 0`.
   - `vm/src/lj_tab.c` & `vm/src/cvm/sj_cvm.c` (legacy `vm_x64.dasc`) (`19e36c5`): Upgraded `SJTNewFB` from 1-way direct-mapped to a **4-way associative bucket** with lowest-score replacement, eliminating ASLR `BC_TNEW` thrashing.
5. **Verified Existing Regression Test File Path(s):**
   - `tests/conformance/jit/test_sentry_trace_parse.lua`
   - `tests/c_api/vm/test_r28_bridge_c.c`
   - `tests/conformance/core/test_encrypted_mod_quirks.lua`
   - `tests/c_api/dst_win64/test_dst_opt_win64_server.c` (`tests/c_api/dst_win64/server/04_stream_b_sjshape_and_s31.inc`)

---

### CLI-04: *ActionQueue RB3* (`workshop-3479690934`) + *Functional Medal* (`workshop-1909182187`) Coroutine `BC_CAT` Conflict Crash (`"一直显示和action queue rb3冲突怎么办呀"`)
1. **ID / Commit SHA / User or Mod Report:**
   - Commit: **`56c6c35` (`STARVEJIT-A8`, `v1.2.13`)** (`fix(mjit): OSR-exit BC_CAT before lj_meta_cat mutates stack in yieldable coroutines (STARVEJIT-A8)`).
   - User Report (Bilibili / Steam Workshop): *"一直显示和action queue rb3冲突怎么办呀"* — players running *Functional Medal / 能力勋章* (`workshop-1909182187`) + *ActionQueue RB3 / RB3动作预览* (`workshop-3479690934`) repeatedly hit DST's mod-crash warning dialog blaming **`ActionQueue RB3` (`workshop-3479690934`)** during box-select planting / queued actions.
2. **Exact Symptom:**
   - Shift-dragging to box-select plant seeds/crops or run queued actions with *ActionQueue RB3* (`workshop-3479690934`) while *Functional Medal* (`workshop-1909182187`) was enabled threw a Lua type/call error mid-action. Because the Lua stack trace originated inside `../mods/workshop-3479690934/...`'s action-queue coroutine, DST's error screen (and *Insight* / *Functional Medal*'s suspect-mod detector) repeatedly flagged **`ActionQueue RB3` (`workshop-3479690934`)** as a conflicting mod.
3. **Root Cause (Client Mechanism):**
   - *ActionQueue RB3* (`workshop-3479690934`) executes queued player actions inside a **yieldable Lua coroutine** (`cframe_canyield(L->cframe) != 0`).
   - *Functional Medal* (`workshop-1909182187`, `medal_mysterious.lua`) is obfuscated with **Prometheus**, which boxes local variables inside tables carrying a **`__concat` metamethod** (`(Y_ .. "ZM")(idx)` and multi-operand `a .. b .. c` `BC_CAT` chains).
   - In Tier-1 Method JIT's `BC_CAT` helper `mjit_h_cat` (`vm/src/mjit/02_runtime_helpers.inc`), when `BC_CAT` encountered a `__concat` metamethod, `mjit_h_cat` called `lj_meta_cat(L, top)` **before** checking `cframe_canyield(L->cframe)`! `lj_meta_cat` partially concatenated any trailing string/number operands **in place** on `L->base[rb..rc]` and wrote continuation metadata (`lj_cont_cat` / `nil`) into `top - 1` / `top`, and *then* `mjit_h_cat` saw `cframe_canyield` and returned `pc_next - 1` to OSR-exit and re-execute the **same** `BC_CAT` instruction in the interpreter on already-clobbered coroutine stack slots!
4. **Invariant / Fix (exact files):**
   - `vm/src/mjit/02_runtime_helpers.inc` (`mjit_h_cat`, carried forward into CVM/stencil MJIT): Whenever `cframe_canyield(L->cframe)` is true, scan `L->base[rb..rc]` **before** invoking `lj_meta_cat`; if any operand is neither `LJ_TSTR` nor `LJ_TNUM` (i.e. `__concat` metamethod will be invoked), immediately OSR-exit (`return pc_next - 1`) with `L->base[rb..rc]` 100% untouched so the interpreter executes `BC_CAT` cleanly across yields.
5. **Verified Existing Regression Test File Path(s):**
   - `tests/conformance/mjit/test_mjit_core_osr.lua` (Section 41)
   - `tests/dst_gameplay/win64_gui/dedi_heavy_mods_1504.ps1`

---

### CLI-05: Residual 240FPS / HyperSmooth / DontStarveLuaJIT2 Proxy DLLs in `bin64/` (`dinput8.dll`, `winmm.dll`, `Injector.dll`, `frida-gum.dll`, `iphlpapi.dll`, `version.dll`) Crashing After Seconds–Minutes + Main Menu Conflict Dialog
1. **ID / Commit SHA / User or Mod Report:**
   - Commits: **`09b3db9` (`v1.2.2`)** (cold-path `GetModuleHandleA` co-load detection), **`deedf2b` (`v1.1.6`)** (loaded-module telemetry fix), and **`88885cf` (`v1.2.7`)** (local `bin64/` proxy DLL auto-detection, C++ hook bypass & Main Menu conflict warning popup).
   - User Reports: Players who previously installed old 240FPS unlockers, *HyperSmooth* (`Pure` / `Pro`), *HyperCore*, or *DontStarveLuaJIT2* had leftover `bin64\dinput8.dll`, `winmm.dll`, `iphlpapi.dll`, `version.dll`, `Injector.dll`, or `frida-gum.dll` in DST's `bin64/` directory and experienced native crashes seconds to minutes after entering a world.
2. **Exact Symptom:**
   - Client booted past the splash screen, then crashed with `EXCEPTION_ACCESS_VIOLATION` / corrupted stack frames seconds to minutes later when C++ engine detours collided or when both injectors executed `plugin_main.lua` FFI hooks twice in the same process.
3. **Root Cause (Client Mechanism):**
   - Windows loads multiple DLL proxies (`dbghelp.dll` + `dinput8.dll` / `winmm.dll` / `version.dll` / `iphlpapi.dll`) into the same `dontstarve_steam_x64.exe` process.
   - Late-attaching injectors (*HyperSmooth* via Frida-Gum, *DontStarveLuaJIT2* via `Injector.dll` / `winmm.dll`, or standalone 240FPS `dinput8.dll` mods) patch overlapping Win64 engine prologues (`cGame::Update`, `DrawAnimFrame`, `eglSwapBuffers`, `ReplicaManager3`, `lua51.dll` exports) **after** `dbghelp.dll` initializes, corrupting trampoline return targets or double-dispatching `DontStarveLuaJIT2` native FFI plugins (`plugin_main.lua`).
   - Note: Checking `GetModuleHandleA("version.dll")` or `winmm.dll` / `iphlpapi.dll` in memory would false-positive on standard `C:\Windows\System32\` OS DLLs loaded by Windows/Steam!
4. **Invariant / Fix (exact files):**
   - `dst/inject/sj_dst_inject_win64.c` (`sj_detect_local_bin64_conflicts`, `sj_publish_globals`, `sj_try_hook`):
     - Probes **`GetFileAttributesW(L"<exe_dir>\\<dll_name>")`** strictly inside the game's `bin64/` directory on disk (never `System32`!) for `dinput8.dll`, `winmm.dll`, `Injector.dll`, `frida-gum.dll`, `iphlpapi.dll`, and `version.dll`.
     - If any conflicting local DLL is present, records a comma-separated list in `g_conflict_dlls`, **completely skips installing StarveJIT's Win64 C++ engine & client render detours** to prevent prologue collisions, and exports `starvejit.conflict_dlls` to Lua.
   - `dst/plugins/05_loader.inc` (`sj_coload_luajit2_detected`, `09b3db9`): Cold-path `GetModuleHandleA("Injector.dll")` / `"lua51DS.dll"` check skips StarveJIT's plugin host when `DontStarveLuaJIT2` is co-loaded in memory, preventing double `plugin_main.lua` FFI execution.
   - `workshop/modmain.lua` (`88885cf`): When `starvejit.conflict_dlls` is non-empty, changes the Main Menu badge to orange `"StarveJIT ... (DLL Conflict!)"` / `"（DLL 冲突！）"` and pushes an automatic localized `PopupDialogScreen` naming the exact `bin64/` file(s) to delete.
   - `dst/reporter/monitor_win.cpp` (`deedf2b`): Inspects actual loaded process modules via `CreateToolhelp32Snapshot` / `EnumProcessModulesEx` so dedicated servers sharing a folder are never false-tagged with client `dinput8.dll`.
5. **Verified Existing Regression Test File Path(s):**
   - `tests/c_api/plugins/test_dst_plugins.c` (`test_coload_luajit2_skip`)
   - `tests/reporter/test_reporter.py`
   - `tests/dst/test_workshop_status.lua`

---

### CLI-06: *《DST动画补帧》* (`workshop-3844633071` / `dst_animation_tween`) 3-Site Atomic Prologue Handoff, Install-Order Fix & Scoped Plugin Name Matching
1. **ID / Commit SHA / User or Mod Report:**
   - Commits: **`88885cf` (`v1.2.7`)** (initial `DrawAnimFrame` prologue yield), **`3b758f1` / `3d8fc3a` (`v1.2.8`)** (2-site `DrawAnimFrame` + `mesh_child_loop` yield), and **`735a30b` (`v1.2.9`)** (scoped `sj_plugin_needs_anim_handoff` + 3-site atomic rollback handoff + `AnimMeshCache`-before-`AnimTween` install order).
   - Mod / User Reports: *《DST动画补帧》* (`workshop-3844633071`, plugin ID `dst_animation_tween`) failing its startup 10-byte prologue check when `Opt 8B BoneTrim` / `Opt 10 AnimTween` / `AnimMeshCache` hooked `DrawAnimFrame`; AND in `v1.2.7`–`v1.2.8`, loading *any* unrelated client FFI plugin (*Fast Loading* `3833494568`, *IME Compat* `3809326873`, *FmodLimit* `3850992122`, or mods containing `"animation"` in their name) unnecessarily disabled StarveJIT's own renderer hooks!
2. **Exact Symptom:**
   - Without prologue handoff, `workshop-3844633071` refused to initialize because `DrawAnimFrame`'s first 5 bytes were `E9 <rel32>` instead of Klei's stock 10-byte prologue.
   - With `v1.2.7`–`v1.2.8`'s unscoped preload callback, enabling *Fast Loading* (`bbgoat.dst_fastloading`) silently disabled `BoneTrim`, `AnimTween`, and `AnimMeshCache`.
   - When both `STARVEJIT_DST_OPT_ANIM_MESH_CACHE=1` and `Opt 10 AnimTween` were enabled, whichever installed second saw a detoured `mesh_matrix` prologue unless ordered and wired explicitly.
3. **Root Cause (Client Mechanism):**
   - Up to **three** renderer prologues are owned by StarveJIT's animation subsystem: `DrawAnimFrame`, `mesh_child_loop` (`AnimMeshCache`), and `mesh_matrix` (`AnimTween`). `dst_animation_tween` (`workshop-3844633071`) byte-verifies untouched stock instructions at initialization.
   - Restoring prologues piecemeal is unsafe if another tool subsequently overwrote one site or if `VirtualProtect` fails mid-way across page boundaries (`mesh_matrix` / `DrawAnimFrame` can straddle two 4 KiB pages).
4. **Invariant / Fix (exact files):**
   - `dst/opt/win64_client/sj_fps_tween_kernels.h` (`sj_plugin_needs_anim_handoff`) & `dst/inject/sj_dst_inject_win64.c` (`sj_win64_plugin_preload_cb`):
     - **Exact Scoped Matching (`735a30b`):** Triggers handoff **if and only if** `sj_ascii_strieq(plugin_id, "dst_animation_tween") || sj_ascii_strieq(modname, "workshop-3844633071")`. Unrelated FFI plugins (*Fast Loading* `3833494568`, *IME Compat* `3809326873`, *FmodLimit* `3850992122`) and plugins/mods merely containing `"animation"` (e.g., `"inventory.animation_labels"`, `"animation-icons"`, `"dst_animation_tween.debug"`) **never** disable `BoneTrim`, `AnimTween`, or `AnimMeshCache`.
   - `dst/opt/win64_client/04_opt7_8_bloom_gles2_init.inc` (`sj_dst_opt_win64_yield_draw_anim_frame`, `sj_dst_opt_win64_install_pe`):
     - **3-Site, 3-Phase All-or-Nothing Atomic Handoff:** Collects active sites among `{DrawAnimFrame, ChildAnimLoop, MeshMatrix}`, verifies all still carry StarveJIT's exact 5-byte `E9 <rel32>` jmp (refusing handoff if any foreign detour overwrote a site), `VirtualProtect`s every unique page (`PAGE_EXECUTE_READWRITE`) with reverse-order rollback on failure, restores all original 5-byte prologues + `FlushInstructionCache`, and sets `g_tween_yielded = 1` / `g_anim_mesh_installed = 0` / `g_opt8b_installed = 0`.
     - **Install-Order Invariant:** Installs `AnimMeshCache` **before** `Opt 10 AnimTween` so `sj_mesh_checks[]` verifies the pristine `mesh_matrix` prologue first; `AnimTween` then detours `mesh_matrix` and wires `g_mesh_api.matrix = g_orig_mesh_matrix`.
5. **Verified Existing Regression Test File Path(s):**
   - `tests/c_api/dst_win64/test_dst_opt_win64_r12.c`
   - `tests/c_api/dst_win64/test_dst_opt_win64_client.c` (`tests/c_api/dst_win64/fps_tween_tests.inc`, `tests/c_api/dst_win64/anim_mesh_tests.inc`)

---

### CLI-07: `FPSUnlock` (`Opt 9`) — Minimized/Iconic ANGLE SwapChain Stall, `EGLBoolean` Verification & Bounded Retry, Windowed/Fullscreen Surface Recreation, >60 FPS Budget Scaling & Strict Lua Validation
1. **ID / Commit SHA / User or Mod Report:**
   - Commit: **`735a30b` (`v1.2.9`)** (`Add high-refresh rendering and animation tweening for StarveJIT 1.2.9`).
2. **Exact Symptom:**
   - Unlocking DST client FPS to 75–240 Hz / Monitor VSync / Uncapped exposed five engine/driver hazards:
     1. QPC-vs-VBlank beat micro-stutter when `mTargetFrameInterval == 1/hz` with `eglSwapInterval == 1`;
     2. ANGLE swap-chain stalls or resets when minimizing (`Alt+Tab` / Win+D) if `eglSwapInterval` was mutated on an iconic window, plus high background GPU/CPU drain when minimized even at stock 60 FPS;
     3. VSync silently reverting to driver defaults after toggling Windowed <-> Fullscreen (which recreates the `EGLSurface`), or infinite per-frame driver calls if `eglSwapInterval` returned `EGL_FALSE`;
     4. `NetPace` (`5.0 ms`) and Lua incremental GC slices consuming >70% of a `4.16 ms` (240 FPS) frame budget, or float32 `dt` underflowing toward `0.0f` when uncapped at >1,000 FPS;
     5. Lua float-to-`int32` narrowing bugs where passing `4294967296` (`2^32`) or `"auto\0junk"` to `starvejit.set_target_fps` could wrap `(int)d` to `0` (Uncapped!) or mutate previous settings on invalid input.
3. **Root Cause (Client Mechanism):**
   - See Part A.2 (`[cGame + 0x1d0]` QPC limiter, `[cGame + 0x1d4]` Netbook Mode, `libEGL.dll!eglSwapBuffers` / `eglSwapInterval` render-thread ownership, and ANGLE `1.0.0.2249` iconic surface behavior).
4. **Invariant / Fix (exact files):**
   - `dst/opt/win64_client/sj_fps_tween_kernels.h` & `dst/opt/win64_client/sj_fps_tween_win64.h`:
     - **Target Modes & `1/1000f` Uncapped Floor:** `60` (stock `1/60f`, `swap_iv=1`); `auto`/`-1` (queries monitor refresh via `MonitorFromWindow` + `GetMonitorInfoW` + `EnumDisplaySettingsW`, sets software `[cGame + 0x1d0] = 1.0f / (hz + 6)` with `swap_iv=1`); explicit `30..1000` (`1.0f / mode`, `swap_iv=0`); `uncapped`/`0` (`1.0f / 1000.0f` ceiling with `swap_iv=0` so float32 `dt` never underflows in camera/physics integration).
     - **Software-Only Minimize Throttle (`SJ_EGL_MINIMIZED`) & Netbook Yield:** When `IsIconic(hwnd)` is true (even in stock 60 FPS mode!), `sj_fps_compute_plan` sets software `[cGame + 0x1d0] = 1/30f` (30 FPS background throttle) and sets `SJ_EGL_MINIMIZED` in the atomic request word `(generation << 3) | (minimized << 2) | (want & 3)` so `sj_egl_swap_buffers_hook` **never calls `eglSwapInterval` on an iconic surface**. Restoring the window bumps `generation`, clearing stale failure flags and applying any deferred VSync change with a fresh retry budget. Netbook Mode (`[cGame + 0x1d4] != 0`) yields cleanly to stock 30 FPS (`swap_iv=1`).
     - **`EGLBoolean` Verification, Bounded 3-Retry Cap & Surface-Recreation Re-Apply:** `sj_egl_swap_buffers_hook` records `g_egl_applied_swap_iv = want` **only** when `g_egl_swap_interval(dpy, want) != 0` (`EGL_TRUE`), stops retrying after `SJ_EGL_SWAP_IV_MAX_RETRIES = 3` failures for the same generation (exposing `swap_interval_failed = 1`), and tracks `(g_egl_last_dpy, g_egl_last_surface)` so `EGLSurface` recreation on fullscreen/windowed toggle immediately resets `g_egl_applied_swap_iv = -1` and re-applies `want` with a fresh retry budget.
     - **Proportional >60 FPS Budget Scaling:** Scales `Opt 3 NetPace` budget by `base_ms * (60.0f / eff_fps)` (floored at `SJ_FPS_MIN_NET_BUDGET_MS = 1.5f` ms) and scales per-frame Lua GC budget via `sj_dst_set_gc_time_budget` by `clamp(60.0f / eff_fps, 0.25f, 1.0f)` (`0.25 ms` floor at 240+ FPS).
   - `dst/inject/sj_win64_lua_fps_bridge.inc` (`sj_lua_set_target_fps`, `sj_lua_set_anim_tween`):
     - Rejects non-finite, fractional, out-of-range (`2^32`, `2^32 + 144`, `NaN`, `Inf`, `< -1`), and embedded-NUL (`strlen(s) != len`) inputs via `sj_fps_parse_number` / `sj_tween_parse_number`, clamps integers `> 1000` to `1000`, respects `STARVEJIT_DST_CLIENT_FPS` / `STARVEJIT_DST_ANIM_TWEEN` env locks (`from_lua = 1`), and returns `false` without mutating state when `fps_installed == 0`.
5. **Verified Existing Regression Test File Path(s):**
   - `tests/c_api/dst_win64/test_dst_opt_win64_r12.c`
   - `tests/c_api/dst_win64/test_win64_lua_fps_bridge.c`
   - `tests/c_api/dst_win64/test_dst_opt_win64_client.c` (`tests/c_api/dst_win64/fps_tween_tests.inc`)
   - `tests/dst_gameplay/frame_pacing/run.ps1`
   - `tests/dst_gameplay/frame_pacing/scene.lua`

---

### CLI-08: `AnimTween` (`Opt 10`) — FP16 Quantization Jitter, Weapon-Swing Chord Shrinkage, Mirrored/Baked-Angle Snaps, `UniformCache=0` Fallback, Child Sibling FX & Multi-Pass Desync
1. **ID / Commit SHA / User or Mod Report:**
   - Commit: **`735a30b` (`v1.2.9`)**.
2. **Exact Symptom:**
   - At 120–240 FPS, stock 30 Hz stepped character/mob animations looked visibly juddery relative to smooth high-refresh camera scrolling, while naive linear matrix interpolation caused:
     1. Weapon/arm shrinkage during wide swings (linearly blending rotated 2×2 matrix entries shrinks basis lengths along the chord);
     2. Inside-out squash artifacts across horizontal character facing flips (`det < 0 <-> det > 0`) or rotated sprite-atlas frame swaps (e.g. horizontal vs vertical spear sprite in the same symbol);
     3. `0.125`-unit stepping shimmer if written back as FP16 instead of FP32;
     4. Child attachment pops when conditional sibling FX (e.g. dynamic shadow/glow attachment) toggled on/off, or 1-tick backward pose rewinds when `raw_time` first stepped, or stencil-halo tear between Bloom / Stencil / Colour passes within the same render frame.
3. **Root Cause (Client Mechanism):**
   - See Part A.3 (`DrawAnimFrame` GPU `FastAnim` vs CPU `mesh_matrix` FP16 elements, `0x120`-byte recursive child attachments, `AnimState` sim-vs-render split, and multi-pass `cRenderer`).
4. **Invariant / Fix (exact files):**
   - `dst/opt/win64_client/sj_fps_tween_kernels.h`, `dst/opt/win64_client/sj_fps_tween_win64.h`, `dst/opt/win64_client/sj_anim_playback_win64.h`, `dst/opt/win64_client/04_opt7_8_bloom_gles2_init.inc`:
     - **FP32 Polar-Basis 2D Affine Interpolation (`sj_tween_matrix`):** Decodes all 6 FP16 element fields to FP32; checks determinant sign (`det0 * det1 <= 0` mirror flip -> snap cleanly to `M0`), basis lengths, translation jump (`> 180` units -> cut/snap), and angular delta (`> 75°` 1-frame snap -> hold `M0`); otherwise blends X and Y basis vectors independently along the chord and rescales back to exact linearly-interpolated basis lengths `lerp(len0, len1, alpha)` (zero weapon-swing shrinkage, full mirrored `det < 0` support!).
     - **Joint-Socket Rule on Atlas Frame Swaps (`same_sym_frame == 0`):** When a limb swaps sprite index (`frame_num`), always interpolates joint-socket translation `(tx, ty)`, and interpolates 2×2 basis rotation/scale only when baked rotation delta `<= 30°` (holding `M0`'s 2×2 basis above `30°` so re-oriented atlas art never windmills).
     - **All 3 Submission Paths Covered:**
       1. GPU `FastAnim` (`a24 != 0` with `Opt 8 UniformCache=1`): Intercepts `SJ_FASTANIM_BONES_HASH` (`0x16b27f9d`) in `ApplyUniformList` via TLS `g_tls_tween_fastanim_ptr`, uploading full FP32 `vec4` pairs packed in exact reverse non-empty symbol order.
       2. CPU `mesh_matrix` (`a24 == 0`): Detours `mesh_matrix` via TLS `g_tls_tween_cpu_elems`, building full FP32 4×4 matrices (including `symbol_hash == 0x64c0fbaf` `float_off2`).
       3. `STARVEJIT_DST_OPT_UNIFORM_CACHE=0` Fallback: Synthesizes a TLS scratch `AnimFrame` with FP16-encoded tweened elements at the **exact `frame - a26` byte offset** expected by stock `DrawAnimFrame`.
     - **Child Attachment Clock Key Stability:** Keys recursive `0x120`-byte child draws (`a26 == 0, (uint32_t)a25 == UINT32_MAX`) by `(parent_drawable, anim_root, build_ptr, quantized_0.25_grid_local_xy, per_signature_ordinal)` (up to 32 tracked children/frame) so sub-pixel drift never misses the clock cache and toggling a different sibling FX attachment never shifts remaining children's clock keys.
     - **Thread-Safe `AnimState` Playback Sync & `pending_pose` + Multi-Pass Lock:** `sj_anim_playback_win64.h` hooks `~AnimState`, `Deserialize`, `Pause`/`Resume`, `SetDeltaTimeMultiplier`, and `AnimateWhilePaused` on the sim thread to maintain an SRWLock/spinlock-guarded exceptional-rate table keyed by `drawable` (and mirrors paused time-only `Deserialize` updates into `cDrawableAnim::mTime`). `sj_tween_clock_step` uses `pending_pose = 1` so `alpha` stays `0` until the first real clock step arrives (zero backward rewind) and caches `cached_alpha` per `render_frame_id` (falling back to `C->mesh_tick` when `FPS_UNLOCK=0`) so Bloom, Stencil, and Colour passes use bit-identical `alpha`.
5. **Verified Existing Regression Test File Path(s):**
   - `tests/c_api/dst_win64/test_dst_opt_win64_r12.c`
   - `tests/c_api/dst_win64/test_dst_opt_win64_client.c` (`tests/c_api/dst_win64/fps_tween_tests.inc`)

---

### CLI-09: `AnimTween` Multi-Element Cross-Matching Visual Glitches on Fireflies, Pond Ripples (`marsh_tile`), and Character Burning Overlay (`fire_over`)
1. **ID / Commit SHA / User or Mod Report:**
   - Commit: **`d9b09f5` (`v1.2.13`)** (`Fix AnimTween cross-matching on multi-element animations (fireflies, pond ripples, fire_over)`).
   - User Reports: Visual stretching / teleporting sprite streaks on **fireflies** (`fireflies`), **pond / marsh water ripples** (`marsh_tile` / pond FX), and the **character burning HUD/body flame overlay** (`fire_over`) when `AnimTween` was active above 60 FPS.
2. **Exact Symptom:**
   - Individual ripples on ponds, flame tongues on `fire_over`, and firefly particles streaked or warped diagonally across distant coordinates between 30 Hz animation frames instead of staying anchored in place.
3. **Root Cause (Client Mechanism):**
   - Multi-particle/multi- tongue FX animations emit **multiple `cAnimElement`s sharing the exact same `(symbol_hash, layer_hash)`** at widely separated `(tx, ty)` positions, with staggered sprite frame numbers that advance by `+1` each tick — e.g., Element A at `(-5.5, 27.9)` advancing `frm: 8 -> 9`, and Element B at `(-113.8, -112.5)` advancing `frm: 7 -> 8` (or `fireflies` spawning/despawning one particle so `cnt0 != cnt1`).
   - Previously, `sj_tween_interpolate_elements` ran a global **Pass 1** matching exact `(symbol_hash, layer_hash, frame_num)` across the entire frame before falling back to **Pass 2** `(symbol_hash, layer_hash)` FIFO order. Pass 1 saw Element A's frame-$N$ `(sym, lay, frm=8)` and falsely matched it to Element B's frame-$(N+1)$ `(sym, lay, frm=8)` 150+ units away, interpolating Element A across the screen into Element B's position!
4. **Invariant / Fix (exact files):**
   - `dst/opt/win64_client/sj_fps_tween_kernels.h` (`sj_tween_interpolate_elements`):
     - Partitions elements strictly into **per-`(symbol_hash, layer_hash)` groups** before matching:
       1. **Singleton group (`cnt0 == 1 && cnt1 == 1`):** Unique match with `same_sym_frame = (e0->frame_num == e1->frame_num)`.
       2. **Unequal cardinality (`cnt0 != cnt1`, e.g. firefly particle spawn/despawn):** Holds the entire `(sym, lay)` group static at `e0` (`sj_tween_decode_elem`) for that tick — never guessing partial correspondence across shifted emitter lists.
       3. **Equal multi-element group (`cnt0 == cnt1 > 1`):** Uses exact `frame_num` FIFO pairing **if and only if** the `frame_num` multisets of `grp0` and `grp1` match **1-to-1** (`exact_all == 1`, e.g. reordered static pieces); if *any* element's `frame_num` stepped (as in `marsh_tile` ripples and `fire_over` flames), rejects partial `frame_num` matches and pairs the **entire** group 1-to-1 in FIFO draw order (`grp0[t] -> grp1[t]`) with `same_sym_frame = (e0->frame_num == e1->frame_num)`.
5. **Verified Existing Regression Test File Path(s):**
   - `tests/c_api/dst_win64/test_dst_opt_win64_r12.c` (`test_multi_elem_same_sym_layer_no_cross_match`)

---

### CLI-10: `AnimTween` Repeated 1-Tick Frame Hold When DST Removes a Cycle from Looping Animation Clocks
1. **ID / Commit SHA / User or Mod Report:**
   - Commit: **`735a30b` (`v1.2.9`)**.
2. **Exact Symptom:**
   - Looping walk/idle animations (`play_mode == 1`) suffered a periodic 1-tick micro-hitch (`alpha` pinned to `0.0f` for 33 ms) once per animation loop cycle.
3. **Root Cause (Client Mechanism):**
   - As detailed in Part A.3, DST's looping animation clock retains an extra cycle and wraps **`2 * duration -> 1 * duration`** (e.g., `32/30 -> 17/30` on a 16-frame 30 FPS loop) rather than only wrapping `duration -> 0`. A naive wrap detector checking `raw_time < dt` saw `delta = 17/30 - 32/30 = -0.5s < 0` with `raw_time = 0.567s >> dt`, misclassified the normal loop wrap as a discontinuous backward `SetPercent`/`SetTime` seek, reset `since_step = 0`, set `pending_pose = 1`, and held the pose static for one full 30 Hz tick.
4. **Invariant / Fix (exact files):**
   - `dst/opt/win64_client/sj_fps_tween_kernels.h` (`sj_tween_clock_step`):
     - Whenever `delta < 0.0f && play_mode == 1U && anim_fps > 0.0f && num_frames > 0U`, adds one clip period `duration = (float)num_frames / anim_fps` to `delta` (`delta += duration`), and validates continuity by comparing `delta` against total wall time elapsed since the last clock step (`elapsed = clk->since_step + gap * dt`, within `[0.25 * step_ref .. max(elapsed * 1.75 + step_ref, step_ref * 2.5)]`). Genuine arbitrary seeks outside that window still cleanly reset `pending_pose = 1` without smearing.
5. **Verified Existing Regression Test File Path(s):**
   - `tests/c_api/dst_win64/test_dst_opt_win64_client.c` (`tests/c_api/dst_win64/fps_tween_tests.inc`: `test_tween_clock_loop_wrap_from_second_cycle`)

---

### CLI-11: Direct Sandstorm-to-Lunar-Storm (`sandover` <-> `moonstormover`) Stuck HUD Overlay Transition
1. **ID / Commit SHA / User or Mod Report:**
   - Commit: **`735a30b` (`v1.2.9`)**.
2. **Exact Symptom:**
   - Walking directly from an active summer Oasis Sandstorm into an adjacent active Lunar Storm (or vice versa) while both storms were at equal numeric intensity (e.g., max `7/7`) left the old sandstorm (or moonstorm) full-screen blinding HUD overlay stuck active on screen instead of cross-fading to the new storm overlay.
3. **Root Cause (Client Mechanism):**
   - DST's `player_classified` replicates storm type and storm level via separate NetVars, but fires the `"stormlevel"` event consumed by `widgets/sandover.lua` and `widgets/moonstormover.lua` **only** when the numeric `stormlevel` value changes. Crossing directly between `SANDSTORM` level 7 and `MOONSTORM` level 7 changes `stormtype` with `0` delta in numeric `stormlevel`, so neither HUD overlay widget receives `"stormlevel"` to fade out the old overlay and fade in the new one.
4. **Invariant / Fix (exact files):**
   - `workshop/modmain.lua` (`AddClassPostConstruct("widgets/moonstormover", ...)`):
     - Listens to `"stormlevel"` on `owner` to start a lightweight `0.5 s` periodic watcher **only while `owner:GetStormLevel() > 0`** (cancelling immediately in clear weather so idle cost is zero).
     - Whenever `(sand.fadeto > 0 and moonlevel > 0) or (moon.fadeto > 0 and sandlevel > 0)` (and `HUD.sandover` is initialized), calls `sand:FadeTo(...)` and `moon:FadeTo(...)` once to resynchronize both HUD overlays without restarting already-stable fades, even when `show_menu_badge = false`.
5. **Verified Existing Regression Test File Path(s):**
   - `tests/dst/test_workshop_status.lua`

---

### CLI-12: `Opt 7 BloomCull` Row-Major Non-Uniform Scale AABB Under-Sizing (`A-17`) & Empty-Matrix-Stack Assert Guard
1. **ID / Commit SHA / User or Mod Report:**
   - Commits: **`b4c956a` (`v1.0.0`)** (initial Opt 7 `BloomCull`) and **`78edbe4` (`A-17`, `v1.2.6`)** (row-major L1 scale bound fix).
2. **Exact Symptom:**
   - Non-blooming sprites overlapping rotated, non-uniformly scaled blooming entities (e.g., stretched X-axis / squashed Y-axis world transforms rotated by 45°–90°) risked missing occluder cut-out in the off-screen Bloom pass (`render_pass == 1`) because the bloomer's world-space radius bound was computed from matrix columns instead of rows; additionally, calling `cRenderer::GetMatrix` when `matrix_depth == 0` triggers a native engine assertion.
3. **Root Cause (Client Mechanism):**
   - In `cRenderer`'s Bloom pass (`render_pass == 1`), non-blooming opaque objects **must** still be drawn if they overlap a blooming entity in screen space (and write depth, `mDepthWrite != 0`) so they properly occlude bloom bleed behind them; only non-blooming `mDepthWrite == 0` `cRenderAnimData` disjoint from all bloomer NDC rects may be culled.
   - `cRenderAnimData::mWorldMatrix` (`+0x28`) is stored **row-major with column-vector convention** (`translation` at indices `[3, 7, 11]`: `x' = m[0]x + m[1]y + m[2]z + m[3]`). Under rotation + non-uniform scale (e.g. `Rx(90°) * Scale(10, 1, 1)`), column L1 norms can underestimate an axis's world excursion by 10×, whereas the max **row** L1 norm (`max(|m0|+|m1|+|m2|, |m4|+|m5|+|m6|, |m8|+|m9|+|m10|)`) is the tight rotation-invariant $\ell_\infty$ operator norm upper bound!
4. **Invariant / Fix (exact files):**
   - `dst/opt/win64_client/01_host_kernels.inc` (`sj_wcli_anim_bloom_radius`, `sj_wcli_project_sphere_ndc`) & `dst/opt/win64_client/04_opt7_8_bloom_gles2_init.inc` (`sj_bloom_ensure_pv`, `sj_hook_anim_render`, `sj_hook_vfx_render`, `sj_hook_img_render`):
     - **`A-17` Row-L1 Scale Bound (`78edbe4`):** Computes `row0 = |m[0]|+|m[1]|+|m[2]|`, `row1 = |m[4]|+|m[5]|+|m[6]|`, `row2 = |m[8]|+|m[9]|+|m[10]|` (`max_s = max(1.0f, row0, row1, row2)`), scaling conservative base sphere radius `8.5f * max_s` (`1.5x` safety margin over max giant boss extent).
     - **100%-Bit-Identical Conservative Culling Rules:** Validates `matrix_depth in [1..32]` before calling `GetMatrix` (never asserting on empty stack); promotes `w <= 0.1f` (near-plane crossing), `> 64` bloomers, any `cImageDrawable` bloomer, or invalid VFX bounds to `fullscreen = 1` (disabling culling for that frame); handles emitter-local (`vfx_def[0x41] != 0`) vs world-space `cVFXEffect` particle AABBs; and culls **only** when `render_pass == 1 && !has_bloom && mDepthWrite == 0 && !intersects_any_bloom_rect`.
5. **Verified Existing Regression Test File Path(s):**
   - `tests/c_api/dst_win64/test_dst_opt_win64_client.c`

---

### CLI-13: `Opt 8/8B UniformCache + BoneTrim` Shader Relink / `-0.0f` / `UniformTable` Rehash Soundness Invariants
1. **ID / Commit SHA / User or Mod Report:**
   - Commit: **`b4c956a` (`v1.0.0`)**, extended for `Opt 10 AnimTween` fast-path integration in **`735a30b` (`v1.2.9`)**.
2. **Exact Symptom:**
   - Stock `cShader::ApplyUniforms` uploaded hundreds of redundant `glUniform*` vectors per frame due to `cUniformStack` push/pop version increments; naive caching without GL program/shader-tag validation or `prev_ver` guards risks stale uniforms after GL program relinks, context resets, or `cUniformTable` rehashes.
3. **Root Cause (Client Mechanism):**
   - See Part A.2 (`cShader::ApplyUniforms` / `cUniformBinding` / `cUniformStack` layout and `fastanim_bones` 64-`vec4` fixed upload).
4. **Invariant / Fix (exact files):**
   - `dst/opt/win64_client/01_host_kernels.inc` & `dst/opt/win64_client/04_opt7_8_bloom_gles2_init.inc` (`sj_apply_uniform_list_opt8`, `sj_hook_draw_anim_frame`):
     - **2048-Set × 2-Way Associative Uniform Value Cache:** Indexed by `(gl_prog, gl_loc)` (`<= 64 B` payloads; larger arrays like `fastanim_bones` bypass value caching); validates full tag `(gl_prog, gl_loc, shader_ptr, defs_base, type, byte_size)`; forces upload whenever `binding->last_applied_ver` was `0` or `0xffffffff` (freshly created/reset shader); and uses bit-exact `memcmp` so IEEE-754 `-0.0f` vs `+0.0f` or `NaN` bit patterns are never conflated.
     - **512-Entry 4-Probe `UniformSlotCache`:** Caches `hash -> slot_idx` in `cUniformTable`, automatically invalidating whenever `utable` pointer changes or `num_slots` shrinks.
     - **Opt 8B TLS `BoneTrim`:** `sj_hook_draw_anim_frame` sets `g_tls_fastanim_active_vec4s = clamp(elem_count * 2, 2, 64)` around `orig(DrawAnimFrame)` and resets it to `0` immediately upon return so `fastanim_bones` (`hash == 0x16b27f9d`) uploads only active bone `vec4`s.
5. **Verified Existing Regression Test File Path(s):**
   - `tests/c_api/dst_win64/test_dst_opt_win64_client.c`

---

### CLI-14: Opt-In `AnimMeshCache`, `StencilTexture` & `RenderbufferRelease` GL Handle-Reuse, Trimmed-Strip Seam Bleed & Resize Double-Delete Bugs
1. **ID / Commit SHA / User or Mod Report:**
   - Commits: **`5f9e951`, `db85a3b`, `dd208d2`, `3b758f1`, `3d8fc3a` (PR #3 by Noctice / 亚丹, `v1.2.8`)**.
2. **Exact Symptom:**
   - Developing opt-in GPU-resident static animation mesh caching (`STARVEJIT_DST_OPT_ANIM_MESH_CACHE=1`, default `0`) and renderbuffer leak patching (`STARVEJIT_DST_OPT_RENDERBUFFER_RELEASE=1`, default `0`) uncovered five subtle ANGLE/DST rendering bugs:
     1. Merging adjacent `GL_TRIANGLES` strips across trimmed symbol pieces bled atlas texels along interior seams;
     2. ANGLE recycled deleted VBO integer IDs on the next `glGenBuffers`, causing `cRenderer` (whose `+0x60` cached VBO matched the recycled handle!) to skip `glBindBuffer` and draw stale/wrong geometry;
     3. Recursive child attachments inside `DrawAnimFrame` could evict the parent's `SjMeshEntry` mid-draw under small cache caps;
     4. Whole-object offscreen opacity compositing (`STARVEJIT_DST_ANIM_COMPOSITE`) altered visual alpha where translucent layers intentionally overlap on one character;
     5. Stock `cRenderTarget` release directly deleted raw GL depth/stencil renderbuffer IDs *in addition* to releasing manager indices, which after a window resize could delete a **newly reallocated** renderbuffer reusing the same GL ID!
3. **Root Cause (Client Mechanism):**
   - See Part A.2 (`cRenderer::mCurVBO0` handle caching, ANGLE sampler-array bug, and multi-pass stencil fades).
4. **Invariant / Fix (exact files):**
   - `dst/opt/win64_client/sj_anim_mesh_win64.h`, `dst/opt/win64_client/sj_anim_mesh_gl_win64.h`, `dst/opt/win64_client/sj_anim_stencil_win64.h`:
     - **Disabled by Default & Deferred When `AnimTween` Is Active:** Gated behind `STARVEJIT_DST_OPT_ANIM_MESH_CACHE=1` (and skips caching whenever `tw_active != 0` so sub-frame bone tweening remains exact); `STARVEJIT_DST_ANIM_COMPOSITE` defaults to `0` to preserve stock per-layer translucency.
     - **Exact Stock Shader Hash & Unmerged Quad Geometry:** Links its 5-page (`SAMPLER[0..1]` + `sjPage2..4` on units `0, 1, 5, 6, 7`) fragment variant **only** when the active GLES2 fragment shader matches stock `anim.ksh` FNV-1a (`len == 7686, hash == 0x53b15095d35774d3`, and vertex shader `len == 4035, hash == 0x0b88c4ef030ccfdd` for `StencilTexture`), baking each 6-vertex quad at its exact transformed boundary without merging strips across seams.
     - **VBO Handle Cache Invalidation & Entry Pinning:** Sets `cRenderer[+0x60] = UINT32_MAX` after every VBO upload/discard so recycled GL buffer names always rebind, and increments `entry->pins` across draw + child recursion so active entries cannot be evicted mid-tree.
     - **`RenderbufferRelease` Patch (`sj_renderbuffer_release_install`):** Verifies the exact 23-byte instruction sequence at `C->renderbuffer_release` and NOPs only the two direct GL deletes on manager-owned depth/stencil indices (`STARVEJIT_DST_OPT_RENDERBUFFER_RELEASE=1`, default `0`).
5. **Verified Existing Regression Test File Path(s):**
   - `tests/c_api/dst_win64/test_dst_opt_win64_client.c` (`tests/c_api/dst_win64/anim_mesh_tests.inc`)

---

### CLI-15: Client Frontend/Backend Dual-VM Lifecycle Traps (`ForceEnableMod` `asyncfilesexist.cpp(61)` Crash, `Unload FE -> LOAD BE` Reset, `LaunchingServerPopup` Collision, `WorldGen` Thread Guard & Client Steam Cleanup Exclusion)
1. **ID / Commit SHA / User or Mod Report:**
   - Commits: **`cdc8711` (`v1.2.0`)** & **`78edbe4` (`v1.2.6`)** (`WorldGen` background thread plugin guard), **`bec0ce8` (`v1.1.3`)** (`lua_close` ABA state purge), **`3b0132a` (`STARVEJIT-2N`, `v1.2.11`)** (dedicated-server-only `SteamGameServer_Shutdown` guard), and **`93092b3` (`v1.3.0`)** (Win64 GUI Client E2E FE/BE lifecycle & `asyncfilesexist.cpp(61)` architecture).
2. **Exact Symptom:**
   - (a) Force-enabling server mods (*Functional Medal* `1909182187`, *Xuan'er* `3014076942`) in client `modsettings.lua` crashed `dontstarve_steam_x64.exe` during `Load FE` with a native assertion in `FilesExistAsyncThread` at `asyncfilesexist.cpp(61)`;
   - (b) Client menu/lobby scripts stalled in `LobbyScreen` after `StartClient` because `Unload FE -> LOAD BE` destroyed the Frontend `lua_State` and recreated a fresh Backend `lua_State` with reset module locals;
   - (c) Auto-closing `"PopupDialogScreen"` on Main Menu aborted local self-hosted server startup because `LaunchingServerPopup` reports `screen.name == "PopupDialogScreen"`;
   - (d) FFI client plugins (`DontStarveLuaJIT2` ecosystem) crashed if dispatched on DST's concurrent background `WorldGen` `lua_State` thread;
   - (e) Calling `SteamGameServer_Shutdown` at exit is safe/necessary only on Windows Dedicated Server processes (`!is_client`), never on the Steam GUI client.
3. **Root Cause (Client Mechanism):**
   - Detailed in Part A.1 (Traps 1–5).
4. **Invariant / Fix (exact files):**
   - `dst/plugins/05_loader.inc` (`sj_dispatch_from_modmanager`): Triple-guards `WorldGen` VMs (`is_worldgen_arg != 0 || ModManager.worldgen == true || _G.WORLDGEN_MAIN ~= nil`) for 0 off-thread FFI plugin dispatch.
   - `dst/inject/sj_dst_inject_win64.c` (`sj_dst_lua_close`, `sj_try_hook`): Purges all client (`sj_dst_opt_win64_on_lua_close`) and dual-profile engine (`sj_dst_opt_win64_server_on_lua_close`) `lua_State*` / `cSimulation*` / `GCtab*` caches on every `Unload FE` / world reset; gates `sj_win64_register_steam_cleanup()` strictly on `!g_profile->is_client`.
   - `tests/dst_gameplay/win64_gui/dedi_heavy_mods_1504.ps1` & `tests/dst_gameplay/win64_gui/selfhost_master_caves.ps1`: Enforces `modoverrides.lua`-only staging for server mods vs `modsettings.lua` `ForceEnableMod` for `client_only_mod`s, unconditional `LobbyScreen`/`ThePlayer.HUD` checks across `Unload FE -> LOAD BE`, and `not active.serverinfo` guard for `LaunchingServerPopup`.
5. **Verified Existing Regression Test File Path(s):**
   - `tests/dst_gameplay/win64_gui/selfhost_master_caves.ps1`
   - `tests/dst_gameplay/win64_gui/dedi_heavy_mods_1504.ps1`
   - `tests/c_api/plugins/test_dst_plugins.c`
   - `tests/c_api/dst_win64/test_dst_opt_win64_client.c`

---

### CLI-16: Win64 Client/Engine Direct-Bridge `Transform` & `Follower` ABI / Re-Entrancy Crashes (`STARVEJIT-63`, `STARVEJIT-AY`, `STARVEJIT-N`)
1. **ID / Commit SHA / User or Mod Report:**
   - Commits: **`6f3672b` (`v1.1.4`)** (`AnimState:SetHaunted` byte-arg & `Transform` child guard), **`deedf2b` (`STARVEJIT-N`, `v1.1.6`)** (`Follower:StopFollowing` ABI + `SetPosition` Lua trigger re-entry), **`be0d361` (`v1.1.7`)** (`Follower:SetOffset` Win64 struct-by-ref ABI), **`15d8bc2` (`STARVEJIT-63`, `v1.2.4`)** (`Transform:SetPosition` / `Physics:Teleport` local-vs-world child displacement & re-entrancy), and **`88885cf` (`STARVEJIT-AY`, `v1.2.7`)** (`mFollowers` iterator invalidation guard).
2. **Exact Symptom:**
   - Client/Self-Hosted `EXCEPTION_ACCESS_VIOLATION` crashes or teleported child/follower widgets/FX flying off-screen when UI followers, equipment FX, or boats called `Follower:StopFollowing()`, `Follower:SetOffset(x, y, z)`, `AnimState:SetHaunted(bool)`, or mutated hierarchy / triggered Lua callbacks inside `Transform:SetPosition` / `Physics:Teleport`.
3. **Root Cause (Client Mechanism):**
   - On Windows x64 ABI (unlike SysV x86_64!), a 12-byte `Vector3` (`struct { float x, y, z; }`) is **not** passed in `XMM1..XMM3`; MSVC passes >8-byte non-power-of-2 aggregates **by hidden pointer in `RDX`**, and `FollowerComponent::StopFollowing` takes a `bool` second argument (`RDX = 0/1`) while `AnimState::SetHaunted` reads only `DL` (low byte of `RDX`).
   - In `TransformComponent`, child transforms store **local** coordinates relative to their parent while `mFollowers` (`FollowerComponent`) can re-enter `Transform:SetPosition`, `StopFollowing`, or `Entity:Retire` via spatial/physics triggers during follower propagation, invalidating the `std::vector` iterator mid-loop!
4. **Invariant / Fix (exact files):**
   - `dst/opt/win64_engine/05_db_core_leaves.inc` & `dst/opt/win64_engine/06_db_ext_leaves.inc`:
     - Guarded `Transform:SetPosition` and `Physics:Teleport` with `sj_win64_xform_propagate_depth` / `mFollowers` mutation guards (`15d8bc2`, `88885cf`), computing exact world-space displacement properly for parented entities and delegating re-entrant / hierarchy-mutating calls safely to Klei's native C++ method.
     - Fixed Win64 x64 ABI signatures for `Follower:StopFollowing(this, bool)` (`deedf2b`), `Follower:SetOffset(this, const Vector3&)` (`be0d361`), and zero-extended `bool` in `AnimState:SetHaunted` (`6f3672b`).
5. **Verified Existing Regression Test File Path(s):**
   - `tests/c_api/dst_win64/test_dst_opt_win64_server.c` (`tests/c_api/dst_win64/server/03_waves6_8_direct_and_spatial.inc`, `tests/c_api/dst_win64/server/05_v117_waves12_15_and_r2.inc`)
   - `tests/c_api/vm/test_vm_direct_reentry.c`

---

### CLI-17: *Colorful Helper / 五彩助手* (`workshop-2845329337`) Win64 `MSVCR90.dll!strtod` 16+ Digit Tie-Breaking Desync (`STARVEJIT-62`)
1. **ID / Commit SHA / User or Mod Report:**
   - Commits: **`15d8bc2` (`STARVEJIT-62`, `v1.2.4`)** (initial `MSVCR90.dll!strtod` delegation) and **`d1ea75d` (`v1.2.5`)** (standalone pure-C clean-room `vm/src/sj_msvcr90_strtod.h` enabled across all DST states).
   - Mod Report: *Colorful Helper / 五彩助手* (`workshop-2845329337`) failing anti-tamper / constant decryption checks on client load.
2. **Exact Symptom:**
   - Loading *Colorful Helper* (`workshop-2845329337`) threw obfuscator state-machine errors or corrupted decrypted strings/constants on StarveJIT while working in stock Win64 DST.
3. **Root Cause (Client Mechanism):**
   - Klei's official Win64 `dontstarve_steam_x64.exe` links against **Visual C++ 2008 `MSVCR90.dll`**, whose `strtod()` uses legacy 12-digit base-$10^9$ `ManVec[3]` integer accumulation instead of arbitrary-precision David Gay / Eisel-Lemire IEEE-754 half-to-even rounding! On 16–17+ significant-digit decimal literals emitted by Prometheus obfuscators (e.g., `1.3663645140947707e16`), `MSVCR90.dll!strtod` produces `13663645140947706.0` (1 ULP different from IEEE-754 `13663645140947708.0`), shifting control-flow dispatch keys!
4. **Invariant / Fix (exact files):**
   - `vm/src/sj_msvcr90_strtod.h`, `vm/src/lj_lex.c` (`starvejit_set_msvcr90_strtod`), `dst/inject/sj_dst_inject_win64.c`, `dst/inject/sj_dst_inject.c`:
     - Clean-room pure-C implementation reproducing `MSVCR90.dll!strtod` 1-for-1 on parse-time non-hex decimal float literals `>= 16` chars (`G(L)->sj_msvcr90_strtod = 1` automatically in all DST Win64 & Linux injected states; 0% runtime hot-path cost).
5. **Verified Existing Regression Test File Path(s):**
   - `tests/c_api/vm/test_embed.c`
   - `tests/conformance/core/test_dst_quirks.lua`

---

### CLI-18: *Island Adventures* (`workshop-3435352667` / `1467214795`) Klei VFS `dofile` / `loadfile` / `package.loaders` Failure (`STARVEJIT-3D` / `STARVEJIT-3F`)
1. **ID / Commit SHA / User or Mod Report:**
   - Commit: **`1b8847b` (`STARVEJIT-3D` / `STARVEJIT-3F`, `v1.2.3`)**.
   - Mod Reports: *Island Adventures* (`workshop-3435352667` / `1467214795`), *主线引导手册* (`workshop-3825818675`), and mods calling `dofile` / `loadfile` / `package.loaders[2]` on files mounted inside Klei's `databundles/scripts.zip` or Workshop VFS archives.
2. **Exact Symptom:**
   - `cannot open ../mods/workshop-3435352667/main/ia_preparedfoods.lua: No such file or directory` or `module '...' not found` when files existed inside Klei's virtual ZIP filesystem (`databundles/*.zip` or mounted mod bundles) rather than loose OS disk paths.
3. **Root Cause (Client Mechanism):**
   - Standard LuaJIT `lj_loadfile` / `lib_base.c` / `lib_package.c` opened files directly with OS `fopen()`. Klei's `lua51.dll` patches `luaL_loadfile` inside the executable (`SJ_WIN64_KLEI_LUAL_LOADFILE_RVA`) to resolve paths through Klei's in-memory VFS (`cDontStarveFileSystem` / `databundles/scripts.zip`) before falling back to loose files.
4. **Invariant / Fix (exact files):**
   - `dst/inject/sj_dst_bindings.c` (`sj_dst_install_vfs_loaders`), `dst/inject/sj_dst_inject_win64.c`, `dst/inject/sj_dst_inject.c`:
     - Routes `loadfile`, `dofile`, and `package.loaders[2]` (`luaopen_package`) through Klei's native VFS `luaL_loadfile` bridge (preserving exact Lua 5.1 multi-return `dofile`, `@filename` chunk sources, `#!` shebang stripping, and `\x1bLuaQ` `.luac` transpilation).
5. **Verified Existing Regression Test File Path(s):**
   - `tests/dst/test_dst_bindings.c`

---

### CLI-19: Client UI/Range Mods Tier-1/Tier-2 JIT Bugs — *True Range+* Polymorphic Loop Hang & `dychealthbar` Side-Trace Nil Crash (`STARVEJIT-3C`)
1. **ID / Commit SHA / User or Mod Report:**
   - Commits: **`be0d361` (`STARVEJIT-3C`, `v1.1.7`)** (`dychealthbar` side-trace unloaded-slot bug) and **`78edbe4` (`v1.2.6`)** (*True Range+* polymorphic closure/upvalue Tier-2 <-> Tier-1 bridge hang).
2. **Exact Symptom:**
   - With `dychealthbar` (client floating HP bar mod), combat triggered spurious `Transform expected, got nil` errors after side-trace compilation; with *True Range+* (client attack/turret range indicator mod), hovering/rendering range rings froze the client in an infinite loop.
3. **Root Cause (Client Mechanism):**
   - **`STARVEJIT-3C` (`dychealthbar`):** When a side trace entered from a parent trace exit where a live Lua stack slot had not been loaded into IR by the parent, `SJPIC` / side-trace slot specialization failed to materialize/guard the parent slot type cleanly before Direct-Bridge `Transform` method dispatch.
   - ***True Range+* Hang:** Polymorphic helper closures sharing a prototype with differing closed upvalues/call targets repeatedly bounced across the Tier-2 trace exit -> Tier-1 MJIT loop OSR/bridge boundary without advancing PC or blacklisting cleanly.
4. **Invariant / Fix (exact files):**
   - `vm/src/lj_record.c` / `vm/src/lj_snap.c` (`be0d361`): Materializes and type-guards unloaded parent-trace slots on side-trace entry (`STARVEJIT-3C`).
   - `vm/src/mjit/` (`78edbe4`): Fixed polymorphic closure/call dispatch and Tier-2 -> Tier-1 loop re-entry termination across all 7 *True Range+* reproduction patterns under both `MJIT=1` and `MJIT=0`.
5. **Verified Existing Regression Test File Path(s):**
   - `tests/conformance/jit/test_polymorphic_pic.lua`
   - `tests/conformance/mjit/test_mjit_t2_bridge.lua`
   - `tests/conformance/mjit/test_mjit_core_osr.lua`

---

### CLI-20: Encrypted & Client UI Mods Lua 5.1 VM Parity (*Xuan'er* `3014076942` `load(reader)` OOM, *Info Card* `3783735406` Tail-Call Depth, *Status Announcements* `343753877` `\c` Escape, `replica_mt.__index` `slotname` `STARVEJIT-H8`, and Minor-GC Callback String-Address Reuse)
1. **ID / Commit SHA / User or Mod Report:**
   - Commits:
     - **`6f3672b` (`v1.1.4`)**: *Status Announcements* (`workshop-343753877`) & *Too Many Items* Lua 5.1 `\c` string escape parity;
     - **`deedf2b` (`v1.1.6`)**: *信息卡片 / Info Card* (`workshop-3783735406`) `LUAI_MAXCALLS` tail-call depth parity (`cx:s0101`);
     - **`da8ab95` (`STARVEJIT-3J`, `v1.1.8`)**: *【璇儿】Xuan'er* (`workshop-3014076942`) empty-stream `load(reader)` 2× reader call-count parity;
     - **`88885cf` (`v1.2.7`)**: 20–100+ MB Cave save `map_fn` array-literal streaming + `2,097,152` constant pool + 17-parameter DST Lua 5.1.4 (`765779`) limits parity;
     - **`3d8fc3a` (`v1.2.8`)**: Generational Minor-GC dead-key `GCstr*` address reuse breaking mod callback registries & Win64 SEH C++ callback unwind;
     - **`fb2b578` (`STARVEJIT-H8` / `STARVEJIT-VW`, `v1.2.13`)**: DST client `entityscript.lua:211` `replica_mt.__index` `(rawget(t, "inst") or t)(k)` `lj_debug_slotname` forward-`symbexec` parity & Win64 SEH `sj_unwind_win_valid_L` EstablisherFrame validation.
2. **Exact Symptom:**
   - *Status Announcements* (`343753877`) failed to parse `invalid escape sequence` on non-5.2 `\c` escapes; *Info Card* (`3783735406`) failed its Chilla-VM `cx:s0101` tail-recursion probe; *Xuan'er* (`3014076942`) hung the client for 150 s -> 5.8 GiB OOM at load; client mods hooking `replica` method errors or weak/keyed event tables saw mismatched error messages (`STARVEJIT-H8`) or lost event callbacks after minor GC cycles (`v1.2.8`).
3. **Root Cause (Client Mechanism):**
   - Encrypted DST client/character mods actively fingerprint PUC-Rio Lua 5.1.4 quirks (`f_parser` `luaZ_lookahead` + `luaX_setinput` calling an empty `load(reader)` function **twice** instead of once; `LUAI_MAXCALLS = 20000` tail-call counter; lenient `\c -> c` string escapes; and PUC-Rio `ldebug.c:symbexec` forward jump-following when naming nil-call expressions like `(rawget(t, "inst") or t)(k)` on client entity replicas).
   - In Generational GC (`3d8fc3a`), sweeping dead `GCstr` objects in minor GC allowed a newly allocated `GCstr*` at the exact same address to match an uncleared dead hash-node key in old tables.
4. **Invariant / Fix (exact files):**
   - `vm/src/lj_lex.c` (`6f3672b`, `da8ab95`), `vm/src/cvm/sj_cvm.c` (legacy `vm_x64.dasc`) / `vm/src/lj_record.c` (`deedf2b`), `vm/src/lj_parse.c` (`88885cf`), `vm/src/lj_gc.c` (`3d8fc3a`), `vm/src/lj_debug.c` & `vm/src/lj_err.c` (`fb2b578`): Matched PUC-Rio Lua 5.1.4 semantics 1-for-1 across lexer, parser, `symbexec` slot-naming, tail-call depth, limits, generational dead-key clearing, and Win64 SEH unwind validation.
5. **Verified Existing Regression Test File Path(s):**
   - `tests/conformance/core/test_encrypted_mod_quirks.lua`
   - `tests/conformance/core/test_dst_quirks.lua`
   - `tests/conformance/core/test_dst_limits_parity.lua`
   - `tests/conformance/core/test_giant_save_constants.lua`
   - `tests/conformance/core/test_win64_callback_error.lua`
   - `tests/conformance/gc/test_gc_generational.lua`
   - `tests/conformance/mjit/test_sentry_mjit_err.lua`
   - `tests/c_api/dst_win64/test_win64_seh_av.c`
   - `tests/c_api/vm/test_r32_vm_c.c`

---

### CLI-21: Companion Mod (`workshop-3853257361`) UX Traps — Third-Party Chinese/Korean Language Packs & Silent High-Refresh Capability Mismatch on Outdated `bin64/dbghelp.dll`
1. **ID / Commit SHA / User or Mod Report:**
   - Commits: **`735a30b` (`v1.2.9`)** and **`3b0132a` (`v1.2.11`)**.
2. **Exact Symptom:**
   - (a) Players using community Chinese/Korean Workshop language pack mods saw StarveJIT's Main Menu badge, popups, and `modinfo.lua` options in English instead of Chinese/Korean;
   - (b) Players whose Steam Workshop auto-updated the companion mod (`v1.2.9+`, exposing `Frame Rate Limit = 144 FPS` & `Animation Interpolation`) without re-running `install_windows.bat` to update `bin64/dbghelp.dll` (`<= v1.2.8`) remained silently locked at 60 FPS without knowing why; conversely, dev/newer `dbghelp.dll` builds (`1.3.0` vs `1.2.11` companion) must never be prompted to downgrade.
3. **Root Cause (Client Mechanism):**
   - Third-party Workshop translation mods leave Klei's official `LOC.GetLocaleCode()` returning `"en"` and instead set `GLOBAL.LanguageTranslator.defaultlang` to `"chs"`, `"zhs"`, `"schinese"`, `"cht"`, `"tchinese"`, `"ko"`, or `"korean"` (and supply `modinfo_chs.lua` / `modinfo_cht.lua` overrides).
   - Steam Workshop updates `workshop\content\322330\3853257361\` automatically, whereas `bin64\dbghelp.dll` inside the game binary directory is only updated when the user runs `install_windows.bat` / `install.ps1` / `install_proton.sh`.
4. **Invariant / Fix (exact files):**
   - `workshop/modinfo.lua`, `workshop/modinfo_chs.lua`, `workshop/modinfo_cht.lua`, `workshop/modmain.lua`:
     - Inspects both `LOC.GetLocaleCode()` and `LanguageTranslator.defaultlang` across all official and community codes (`zh`, `chs`, `zhs`, `schinese`, `zht`, `cht`, `tchinese`, `ko`, `kor`, `korean`), keeping `modinfo_chs.lua` and `modinfo_cht.lua` 100% synchronized with `modinfo.lua`.
     - Checks both semantic version ordering (`installed_semver < expected_semver`, never prompting downgrades when `installed_semver > expected_semver`) **and** live C-bridge capability (`type(sj.set_target_fps) == "function"` / `type(sj.set_anim_tween) == "function"`), automatically displaying an actionable `"Update"` prompt when high-refresh/tween mod settings are enabled against an older `dbghelp.dll`, and directing uninstall instructions strictly to `uninstall_windows.bat` / `uninstall_proton.sh` (never blanket directory deletion).
5. **Verified Existing Regression Test File Path(s):**
   - `tests/dst/test_workshop_status.lua`

---

### CLI-22: Unlocked-FPS 1%-Low Frame-Spike Eliminations — Adaptive Client JIT Budget, Async Auto-Hz `EnumDisplaySettingsW` Worker, `cSimulation::Update` Catch-Up Pacer, Telemetry `500 ms` Rate-Limit, & Co-Located FMOD One-Shot Coalescer
1. **ID / User or Mod Report:**
   - Community unlocked-FPS (`120 / 144 / 240 FPS` & `Auto` Hz) 1%-low frame-spike reports on Build `770015`.
2. **Exact Symptom:**
   - Periodic `15–95 ms` 1%-low frame drops every `1.5 s` on high-refresh clients, `50–133 ms` multi-tick cascade hitches after any momentary stall, cold UI/prefab JIT compilation spikes, `MapViewOfFile` page-dirtying spikes during mod `lua_gc(LUA_GCCOUNT)`, and `20–45 ms` audio stalls when 100+ co-located entities emitted identical one-shot FMOD sounds in one frame.
3. **Root Cause (Client Mechanism):**
   - **(a)** `J->sj_frame_budget_ns` defaulted to `0` (unlimited per-frame trace compilation budget) during active client gameplay.
   - **(b)** `sj_fps_poll_window_state` synchronously invoked `GetMonitorInfoW` + `EnumDisplaySettingsW` on the simulation thread every `1.5 s` even in fixed FPS modes (`60/120/144/240/0`), acquiring the Win32 kernel display driver lock.
   - **(c)** After any single `>33 ms` stall, Klei's `cSimulation::Update` ran up to `4` back-to-back `30 Hz` simulation ticks in the very next render frame (`dt` clamped to `4/30 s`), multiplying a 1-frame hiccup into a 4× cascade stall.
   - **(d)** `hook_lua_gc` ran `sj_telemetry_on_gc_tick` on every `LUA_GCCOUNT` query and dirtied the file-backed `4 KB` telemetry page without `FILE_ATTRIBUTE_TEMPORARY` or wall-clock rate limiting.
   - **(e)** Simultaneous unnamed one-shot sounds (e.g., 125 stacked `tree_rock` chop/collapse sounds at the same tile) synchronously created 125 redundant FMOD voices on the main thread.
4. **Invariant / Fix (exact files):**
   - `dst/opt/win64_client/sj_fps_tween_kernels.h`, `dst/opt/win64_client/sj_fps_tween_win64.h`, `dst/inject/sj_dst_inject_win64.c`, `dst/telemetry/sj_telemetry_vm.h`, `dst/telemetry/sj_reporter_win64.h`:
     - **Adaptive Client JIT Frame Budget & Gameplay Soft-Collect**: Sets `J->sj_frame_budget_ns` to `0` (unlimited) during loading/worldgen (`done_loading_map == 0`) and adapts to `750 µs` (`>= 180 FPS`), `1200 µs` (`100–179 FPS`), or `2000 µs` (`< 100 FPS`) in active gameplay alongside `starvejit_gc_set_soft_collect(L, in_gameplay)`.
     - **Fixed-Mode Skip + Off-Thread Async `Auto`-Hz Worker**: Fixed/uncapped FPS modes skip `MonitorFromWindow`/`GetMonitorInfoW`/`EnumDisplaySettingsW` completely (`0` calls); `SJ_FPS_MODE_AUTO` (`-1`) delegates all post-bootstrap `GetMonitorInfoW` + `EnumDisplaySettingsW` queries to a sleeping `THREAD_PRIORITY_BELOW_NORMAL` Win32 worker thread (`INFINITE` sleep outside `AUTO` or when minimized; woken immediately on monitor/popup/surface changes and polling every `2.0 s` off-thread to catch live AC/battery in-place Hz transitions with `0.00 ms` main-thread stall).
     - **Retired `cSimulation::Update` catch-up pacing**. With a target of at least `59.5` FPS and normal game speed, v1.3.1 spread multi-tick updates across render frames. This changed callback order and lost time under sustained load (CLI-23 and CLI-24).
     - **Telemetry `500 ms` Rate-Limit & `FILE_ATTRIBUTE_TEMPORARY`**: Restricts `hook_lua_gc` telemetry ticks to `LUA_GCSTEP`/`LUA_GCCOLLECT`, rate-limits `sj_telemetry_sync_vm` to once per `500 ms` (panics bypass with `force = 1`), and opens the Win64 `4 KB` telemetry backing file with `FILE_ATTRIBUTE_TEMPORARY`.
     - **Unnamed One-Shot FMOD Coalescer (`K = 4`/cell/frame)**: Detours `cSoundEmitterComponent::PlaySoundLocal1` and `PlaySoundLocal2` (after server network sound replication), capping identical unnamed one-shot sound paths within the same `1 m × 1 m` `(qx, qz)` cell and frame epoch to `K = 4` voices while **never** coalescing named sounds (`KillSound`/`PlayingSound`/`SetParameter` 100% preserved).
5. **Verified Existing Regression Test File Path(s):**
   - `tests/c_api/dst_win64/test_dst_opt_win64_client.c`
   - `tests/c_api/dst_win64/test_dst_opt_win64_r12.c`

---

### CLI-23: Don't Starve Alone cave trips returned players to the default spawn

1. **Report.** StarveJIT `1.3.1`, Win64 DST `770015`, 独行长路 (`workshop-2657513551`, `1.2.44`) in single-player mode.
2. **Symptom.** Entering or leaving the caves selected the default spawn even with the correct source world and portal IDs.
3. **Cause.** A zero-duration update with the map marked ready consumed the first-frame exemption. Catch-up pacing split the first real update (A.5). At simulation tick 1 the mod skipped its tick-zero registration in `SpawnAtLocation`. The lookup saw 0 of 11 portals, so DST used `GetAnySpawnPoint()`.
4. **Fix.** Leave the entire native update intact, including the first nonzero delta after a world switch. A tick-zero exception alone misses the same ordering problem during gameplay (CLI-24).
5. **Regression.** `tests/c_api/dst_win64/fps_tween_tests.inc` (`test_opt9_fps_unlock_and_egl_hooks`) verifies that FPS installation leaves the simulation update entry untouched.


---

### CLI-24: Sustained slow frames delayed gameplay even without Don't Starve Alone

1. **Context.** Win64 DST `770015`, v1.3.1, offline single-player, 60 FPS target, normal game speed.
2. **Symptom.** After adding 65 ms of work to each of 20 wall updates and allowing about a second of recovery, the simulation advanced 46 ticks in 2.516 s. Stock advanced 77 in 2.555 s. Disabling only the pacer restored 75 in 2.498 s. Static and simulation tasks could also run in a different order (A.5).
3. **Cause.** The pacer uses the target FPS even when real throughput falls below 30 FPS. At one tick per frame the backlog grows. Combining previous carry with the next delta before applying the 4/30 s ceiling discards time even when every input fits the native ceiling. With 10 ms initially accumulated, twenty 65 ms frames and sixty 1/60 s frames give 53 ticks instead of 69 with zero carry remaining.
4. **Fix.** Remove the update detour and time accounting from `dst/opt/win64_client/sj_fps_tween_win64.h` and `sj_fps_tween_kernels.h`. Klei alone decides which static and simulation ticks belong to each update. FPS unlock, tweening and JIT budgets remain independent.
5. **Regression.** `tests/c_api/dst_win64/fps_tween_tests.inc` supplies valid simulation anchors and the old opt-in value. The EGL hook must install while the original simulation entry bytes stay intact.
