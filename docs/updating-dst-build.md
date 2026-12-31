# Updating StarveJIT for a New DST Build

StarveJIT never patches game executables on disk. Instead, each injector verifies the exact host binary identity before activating any detour — so an unsupported DST patch automatically and safely falls back to Vanilla until the tables below are updated.

This playbook lists every binary identity, centralized build profile (`dst/builds/<build>/`), static verifier, and test gate required to port StarveJIT to a new 64-bit DST build. The release set in `dst/builds/active_build.json` selects the default and all additional builds. Adding an unfinished directory does not enable it.

---

## Step 1: Collect & Hash-Verify Matching Role Binaries

Obtain the three official 64-bit executables from the **exact same DST build** (never mix a newer Windows pair with an older Linux binary):
1. **Linux Dedicated Server:** `dontstarve_dedicated_server_nullrenderer_x64` (20-byte GNU Build-ID via `readelf -n ... | grep "Build ID"`)
2. **Win64 Dedicated Server:** `dontstarve_dedicated_server_nullrenderer_x64.exe` (PE64 `TimeDateStamp`, `SizeOfImage`, `AddressOfEntryPoint`)
3. **Win64 Client / Self-Hosted:** `dontstarve_steam_x64.exe` (PE64 `TimeDateStamp`, `SizeOfImage`, `AddressOfEntryPoint`)

---

## Step 2: Auto-Port & Audit Candidate Profile (`cli.py port`)

All per-build binary identities, 45-class disassembler-verified C++ ABI struct layouts (`tools/dst_build/layouts.py` + `tools/dst_build/layout_specs_ext.py` — covering all 42 Klei engine/component/simulation/network/filesystem/Win64-renderer classes plus 3 Bullet classes, consumed via `meta.inc` and unified cross-platform `dst/opt/sj_dst_abi.h`), `simluaproxy.cpp` profiler `__LINE__` (`SJ_DST_SIMLUA_PROF_LINE`), calling/callback contracts (`SJ_DST_CONTRACT_*`), 416 disassembler-verified hook prologues, masks, instruction-offset sites & `callorig`/`detour` stolen lengths (`tools/dst_build/prologues.py` + `tools/dst_build/prologue_specs.py` -> `prologues.inc`, `#include`d by `meta.inc`), Lua 5.1 C-API / oracle hook tables, 33 `Luna<T>` registration tables, Linux PIE RVAs, Dual-Profile Win64 RVAs, and Win64 Client-exclusive RVAs are centralized under `dst/builds/` using a lossless shared-schema + per-build delta layout (`tools/dst_build/store.py`):
- `dst/builds/luna_schema.json` — shared `luna_class_order` and ordered `Luna<T>` method tables once (`"*"` default list per class plus role-specific overrides such as `windows_client` `Sim`; `"Name"` denotes `member` and `"Name:virtual_member"` denotes `virtual_member`).
- `dst/builds/common.json` — containers identical across every checked-in build (C-API hook tables, `win64_engine_schema`, client IAT/vtable/render checks, invariant struct layouts), referenced from per-build manifests via `"@common"`.
- `dst/builds/<build>/build.json` & `dst/builds/<build>/bindings.json` — compact (`<= 120` cols) per-build identities, contracts, RVAs, prologues, and layout deltas. In `luna_tables`, `"0x000000"` `thunk_rva`/`vtbl_rva` defaults and schema-matching `methods` are omitted on disk; `linux_engine_rvas` is stored as an ordered `{macro: rva}` map (`MACRO#2` preserves duplicate `#define` positions). Whenever a future DST build adds, removes, or reorders a `Luna<T>` method (or diverges from any `@common` table), `save_build()` automatically writes that class's `methods` array (or table) inline as a per-build override, and `load_build()` expands every build back to the full in-memory dictionary (`load_build()` also reads legacy uncompacted manifests unchanged).

1. Place the previous release triple under `$BINARIES/<OLD>/` and the new release triple under `$BINARIES/$NEW/`, then run the multi-anchor 3-role porter (`tools/dst_build/port.py` via `cli.py port`):

   ```bash
   python3 tools/dst_build/cli.py port \
     --from 768999 \
     --to "$NEW" \
     --dst-dir "$BINARIES/$NEW" \
     --from-dst-dir "$BINARIES/768999" \
     --json /tmp/dst-port-report.json
   ```

   *(If Steam App `322330` and `343050` ship identical `windows_server` PE images with different Authenticode signatures, pass `--alt-win-srv <path>` so both SHA-256 digests are recorded in `alt_sha256`. Pass `--out-dir /tmp/draft-$NEW` to stage outside `dst/builds/` first.)*

   `cli.py port` automatically:
   - Aligns `.eh_frame`/`.pdata` FDEs, all 33 `Luna<T>` method tables, ELF PLT / PE IAT imports, contiguous `.data.rel.ro`/`.rdata` vtables, normalized call/RIP-displacement graphs, and mid-function basic-block patch sites across all 3 roles.
   - Derives vtable-slot targets (`dtor0`/`vtbl[1] dtor1`, `NetVar` slots, Bullet slots, `cUITransform::OnAddedToEntity` Check C allowlist) and Win64 client IAT / RIP-relative `.data` globals structurally.
   - Extracts and fail-closed verifies all 45 C++ struct field layouts (`tools/dst_build/layouts.py` + `tools/dst_build/layout_specs_ext.py`, emitting 799 `SJ_<CLASS>_LIN_OFF_*` and `SJ_<CLASS>_WIN_OFF_*` macros into `meta.inc` for `dst/opt/sj_dst_abi.h`), extracts `SJ_DST_SIMLUA_PROF_LINE` generically across all 3 roles, detects C++ behavioral contracts (`SJ_DST_CONTRACT_*`), and computes 416 disassembler-verified hook prologues (`SJ_{LIN,WIN,WCLI}_SIG_*`), PC-relative masks (`SJ_{LIN,WIN}_MASK_*`), and relocation-safe `callorig`/`detour` stolen lengths (`SJ_{LIN,WIN,WCLI}_STOLEN_*` in `prologues.inc` / `active_prologues.inc`, verified by `tests/dst/test_auto_port_generator.py`).
   - Runs `run_full_build_verification` + Win64 C-signature checks + a **normalized semantic disassembly diff** across every hooked/Direct-Bridge function (masking out pure address shifts, profiler `__LINE__` constants, and migrated struct offsets).

2. **Fail-closed semantic review:**
   - If `cli.py port` reports any `[UNRESOLVED]`, `[VERIFY FAIL]`, or `[SEMANTIC] CRITICAL` C++ body changes (for example, a new threshold or return contract inside a replaced or Direct-Bridge C++ method), audit `/tmp/dst-port-report.json` (`critical_semantic_changes` includes unified assembly diffs and `scripts_diff` lists modified Klei Lua scripts), add or update the corresponding `SJ_DST_CONTRACT_*` / `SJ_*_OFF_*` macro in `tools/dst_build/` and `dst/opt/`, and re-run `cli.py port --allow-semantic-diffs`.
   - You can also inspect full cross-build metadata deltas at any time with:

   ```bash
   python3 tools/dst_build/cli.py compare --old-build 768999 --new-build "$NEW" --json /tmp/dst-diff.json
   python3 tools/dst_build/cli.py verify --build "$NEW" --dst-dir "$BINARIES/$NEW" --check-sha256
   ```

3. After review, promote the candidate with `python3 tools/dst_build/cli.py generate --build "$NEW" --set-active` (or pass `--set-active` directly to `cli.py port` / `cli.py upgrade` when 0 unresolved/verification/unacknowledged-semantic issues remain). This keeps the previously enabled builds. When adding or retiring a build under `dst/builds/`, run `python3 tools/dst_build/cli.py compact` (`--check` verifies canonical formatting) to refresh `luna_schema.json` and `common.json`, followed by `python3 tools/dst_build/cli.py codegen` (or `generate --all`) to regenerate all `.inc` slices.

## Step 3. Check the release matrix

Put each matching triple under `$BINARIES/<build>/` or `$BINARIES/<build>/bin64/`. Rebuild the two targets sequentially. The matrix requires all three executables for every enabled build, checks hashes and layouts, and runs the Windows and strict control-flow verifiers using each profile. An explicit directory takes precedence over installed games. When used on its own, `tools/verify_win64_rvas.py` detects the Windows client build and requires its server to match. An explicit `--build` pins the version. The Linux oracle prefers installed versions in release order unless you specify a directory.

```bash
export STARVEJIT_REPORTS=0
python3 tools/dst_build/cli.py compact --check
python3 tools/dst_build/cli.py codegen
make dst && make dst-win64
python3 tools/dst_build/cli.py verify-all --dst-dir "$BINARIES"
python3 tools/dst_build/cli.py matrix --dst-dir "$BINARIES" --json /tmp/dst-matrix.json
```

For release builds, pass the symbolized inputs to the matrix with `--so /path/to/libstarvejit_dst.so --dll /path/to/dbghelp.dll`. The control-flow verifier needs their local symbols. Both packagers run `check-runtime` on the stripped copies to compare the embedded startup labels against the release list. This catches a stale `pgo_out` even if its StarveJIT version is current. Rebuild it before packaging. A successful static report still requires a gameplay run.

The Win64 dedicated server must keep the proxy, Steam SDK and executable's exit list alive through normal shutdown. The matrix checks the corresponding load-time imports. If the server changes CRT or Steam SDK, revisit the exit callback in `dst/inject/sj_dst_inject_win64.c` and verify that the bundled `steam_api64.dll` exports `SteamGameServer_GetHSteamPipe` and `SteamGameServer_Shutdown`.

## Step 4. Exercise every server profile

Prepare a separate directory `$SERVERS/<build>/` per complete game installation, including its original `version.txt`, `bin64/` and `data/databundles/scripts.zip`. Use a fresh output directory. Run the following on each supported OS.

```bash
python3 tests/dst_gameplay/parity/run.py --dst-dir "$SERVERS" --matrix /tmp/dst-parity-results
```

The [parity checks](../tests/dst_gameplay/README.md) compare each build with its own stock server and reload both worlds from disposable saves. Pass `--libs /path/to/pgo_out` on Linux to check a staged PGO build. For training, repeat `--dst-bin "$SERVERS/<build>/bin64"` for each enabled version when invoking `tools/release/build_pgo.sh`. Each run uses an isolated world. Use `--storage` to opt into a copy of a custom training cluster.

## Step 5. Review release metadata

Generation updates C selectors, the Windows diagnostic, the Workshop companion and supported-version headings in every translation. Release packaging reads the enabled list directly. Update the release notes, user documentation, issue template and any version-specific behavior manually. `workshop/modinfo.lua` owns the StarveJIT version.

Run `python3 tools/check_repo_invariants.py` to check for version and encoding mismatches.

---

## Step 6: Verification Gate (Always Set `STARVEJIT_REPORTS=0`!)

Run builds **sequentially** (never run `make dst` and `make dst-win64` concurrently):

1. **Automated suites:**
   ```bash
   make test-invariants test-dst-tools
   make dst && make test && make diff-test && make test-upstream && make test-dst-opt
   make dst-win64 && make verify-rvas
   python3 tests/dst/win64_engine_matrix.py build
   make test-reporter
   ```
2. **Native Win11 Pro VM checks**
   - Transfer the `build/ci-win64` test binaries to the same checkout on Windows. Run `python tests/dst/win64_engine_matrix.py run` to exercise both roles of every supported build.
   - Run `tests/c_api/dst_win64/test_win64_seh_av.c`, `tests/c_api/dst_win64/test_dst_opt_win64_client.c`, `tests/c_api/dst_win64/test_dst_opt_win64_server.c`, `tests/dst/test_win64_setup.ps1`, and `tests/reporter/test_reporter.py` (loopback `127.0.0.1` only).
3. **Live DST E2E (`STARVEJIT_REPORTS=0`):**
   - Confirm **0 skipped hooks** in both `starvejit_dst.log` (Client & Win64 Server) and Linux `server_log.txt`.
   - Run `tests/dst_gameplay/run_gameplay_suite.py` and `tests/dst_gameplay/check_character_swap.py`.
   - On live Win64 Client + Server, spawn a `>16`-entity `treasurechest`/`backpack` burst after join completion to verify `NetPace` atomic `CONSTRUCT..SERIALIZE` produces zero `container_classified.lua:10: assertion failed!` or `LUA ERROR`.
4. **Release builds & packaging:**
   - Install the LLVM command-line tools. Run `tools/release/build_pgo.sh` (Linux PGO+LTO) and `make dst-win64`, then `make package-release` and `make package-workshop`. The packagers strip staged copies before generating checksums.
   - Run `python3 tests/dst/check_release_packages.py dist/release/v<ver> dist/workshop/v<ver>/StarveJIT --linux-dir pgo_out`. Omit `--linux-dir pgo_out` for a standard build. Keep the original binaries and [export crash symbols using the packaged images](windows-crash-reporting.md#build-and-verify).

---

## Step 7: Publish to Steam Workshop & Verify Live `version:<ver>` Tag

**Never** upload via raw `steamcmd +login ... +workshop_build_item <vdf>`: VDF uploads cannot set Workshop tags (leaving a stale `version:<old>` tag that causes DST's infinite "Mod Out of Date" loop) and `steamcmd +login` kicks the running Steam desktop client offline (breaking Steam Cloud Sync).

With the Steam desktop client running and logged into the Workshop owner account:

1. **Dry-run preflight** (verifies staged bundle, `libsteam_api.so` symbols, and current live tags with zero mutations):
   ```bash
   python3 tools/release/publish_workshop.py --dry-run
   ```
2. **Publish update** (atomically updates content, title, `workshop/description_zh.txt`, `workshop/icon.png`, and exact tags `["client_only_mod", "tweak", "utility", "version:<ver>"]` via `ISteamUGC_v016`, then automatically queries `https://api.steampowered.com/ISteamRemoteStorage/GetPublishedFileDetails/v1/` and asserts `version:<ver>` is live):
   ```bash
   python3 tools/release/publish_workshop.py --changenote "StarveJIT v<ver>"
   ```
   *(If only repairing stale Workshop tags without re-uploading content, pass `--tags-only`.)*
3. **Local sanity:** Ensure no duplicate `<DST>/mods/StarveJIT` dev copy exists alongside `workshop-3853257361`.
