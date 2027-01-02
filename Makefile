# StarveJIT top-level Makefile

ROOT := $(CURDIR)
VM_DIR := $(ROOT)/vm/src
VM_BUILD_ROOT := $(ROOT)/build/vm
VM_LINUX_DIR := $(VM_BUILD_ROOT)/linux
VM_WIN64_DIR := $(VM_BUILD_ROOT)/win64
BIN_DIR := $(ROOT)/bin
LIB_DIR := $(ROOT)/lib
DST_SRC_DIR := $(ROOT)/dst

STARVEJIT_BIN := $(BIN_DIR)/starvejit
STARVEJIT_A := $(LIB_DIR)/libstarvejit.a
STARVEJIT_SO := $(LIB_DIR)/libstarvejit.so
STARVEJIT_DST_SO := $(LIB_DIR)/libstarvejit_dst.so

STARVEJIT_WIN64_EXE := $(BIN_DIR)/starvejit.exe
STARVEJIT_WIN64_A := $(LIB_DIR)/libstarvejit_win64.a
STARVEJIT_WIN64_DLL := $(LIB_DIR)/win64/dbghelp.dll

VM_XCFLAGS ?= -DSTARVEJIT=1
VERIFIER_DIR := $(ROOT)/build/verifier
VERIFIER_BIN := $(VERIFIER_DIR)/starvejit
VERIFIER_A := $(VERIFIER_DIR)/libstarvejit.a
VERIFIER_XCFLAGS ?= -DLUAJIT_USE_SYSMALLOC -DSTARVEJIT=1 -DLUA_USE_ASSERT -DSJ_VERIFIER=1 -g
SAN_DIR := $(ROOT)/build/san
SAN_BIN := $(SAN_DIR)/starvejit
SAN_A := $(SAN_DIR)/libstarvejit.a
SAN_VM_XCFLAGS ?= -DLUAJIT_USE_SYSMALLOC -DSTARVEJIT=1 -DLUA_USE_ASSERT -g
SAN_VM_CFLAGS ?= -fsanitize=address,undefined -fno-sanitize=alignment,null,shift-base -fno-sanitize-recover=undefined -fno-omit-frame-pointer
SAN_C_CFLAGS ?= -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=undefined
SAN_LDFLAGS ?= -fsanitize=address,undefined
FUZZ_COUNT ?= 500
FUZZ_SEED ?= 1
WIN64_CROSS ?= x86_64-w64-mingw32-
MAKE_JOBS ?= $(shell nproc 2>/dev/null || echo 4)
SUBMAKE_JOBS = $(if $(filter -j% --jobserver%,$(MAKEFLAGS)),,-j$(MAKE_JOBS))

.PHONY: all vm dst vm-win64 dst-win64 dst-oracle dst-oracle-win64 dst-trace dst-trace-win64 clean test test-win64 diff-test test-upstream bench package-release package-workshop verify-rvas test-reporter test-invariants test-dst-tools test-dst-opt verify-vm-build verify-vm verify-san-build verify-san fuzz-diff verify-bin-cfg

define atomic_install
	@cp -f $(1) $(2).tmp.$$$$ && mv -f $(2).tmp.$$$$ $(2) || { rm -f $(2).tmp.$$$$; exit 1; }
endef

define atomic_install_exec
	@cp -f $(1) $(2).tmp.$$$$ && chmod +x $(2).tmp.$$$$ && mv -f $(2).tmp.$$$$ $(2) || { rm -f $(2).tmp.$$$$; exit 1; }
endef

define atomic_stage_if_changed
	@if ! cmp -s $(1) $(2) 2>/dev/null; then \
		cp -f $(1) $(1).stage.$$$$ && mv -f $(1).stage.$$$$ $(2) || { rm -f $(1).stage.$$$$; exit 1; }; \
	fi
endef

all: vm

.PHONY: reporter-linux reporter-win64
reporter-linux reporter-win64:
	$(MAKE) -C $(DST_SRC_DIR) $(SUBMAKE_JOBS) ROOT=$(ROOT) WIN64_CXX=$(WIN64_CROSS)g++ $@

vm:
	$(MAKE) -C $(VM_DIR) $(SUBMAKE_JOBS) \
		BUILD_DIR=$(VM_LINUX_DIR) STAGE_LUAJIT_H=1 \
		BUILDMODE=mixed TARGET_SONAME=libstarvejit.so XCFLAGS="$(VM_XCFLAGS)"
	$(call atomic_stage_if_changed,$(VM_LINUX_DIR)/luajit.h,$(VM_DIR)/luajit.h)
	@mkdir -p $(BIN_DIR) $(LIB_DIR)
	$(call atomic_install_exec,$(VM_LINUX_DIR)/luajit,$(STARVEJIT_BIN))
	$(call atomic_install,$(VM_LINUX_DIR)/libluajit.a,$(STARVEJIT_A))
	$(call atomic_install,$(VM_LINUX_DIR)/libluajit.so,$(STARVEJIT_SO))
	$(call atomic_install_exec,$(ROOT)/tools/starvejit-prof,$(BIN_DIR)/starvejit-prof)
	@echo "Built $(STARVEJIT_BIN), $(STARVEJIT_A), $(STARVEJIT_SO)"

dst: vm
	$(MAKE) -C $(DST_SRC_DIR) $(SUBMAKE_JOBS) ROOT=$(ROOT)
	@mkdir -p $(BIN_DIR) $(LIB_DIR)
	$(call atomic_install,$(ROOT)/build/dst/linux/libstarvejit_dst.so,$(STARVEJIT_DST_SO))
	$(call atomic_install,$(ROOT)/build/dst/linux/libstarvejit_dst_bindings.a,$(LIB_DIR)/libstarvejit_dst_bindings.a)
	$(call atomic_install_exec,$(ROOT)/tools/install.sh,$(BIN_DIR)/install_linux.sh)
	$(call atomic_install_exec,$(DST_SRC_DIR)/scripts/starvejit-dst-launch,$(BIN_DIR)/starvejit-dst-launch)
	@echo "Built $(STARVEJIT_DST_SO), $(LIB_DIR)/libstarvejit_dst_bindings.a, $(BIN_DIR)/starvejit-dst-launch"

vm-win64:
	$(MAKE) -C $(VM_DIR) $(SUBMAKE_JOBS) \
		BUILD_DIR=$(VM_WIN64_DIR) STAGE_LUAJIT_H=1 \
		TARGET_SYS=Windows CROSS=$(WIN64_CROSS) HOST_CC=gcc \
		BUILDMODE=static \
		XCFLAGS="$(VM_XCFLAGS)" \
		TARGET_LDFLAGS="-static -static-libgcc"
	$(call atomic_stage_if_changed,$(VM_WIN64_DIR)/luajit.h,$(VM_DIR)/luajit.h)
	@mkdir -p $(BIN_DIR) $(LIB_DIR)
	$(call atomic_install,$(VM_WIN64_DIR)/luajit.exe,$(STARVEJIT_WIN64_EXE))
	$(call atomic_install,$(VM_WIN64_DIR)/libluajit.a,$(STARVEJIT_WIN64_A))
	@WIN64_OBJDUMP="$(WIN64_CROSS)objdump" bash -c 'source "$(ROOT)/tools/release/stage_reporter.sh" && check_windows_imports "$(STARVEJIT_WIN64_EXE)"'
	@echo "Built $(STARVEJIT_WIN64_EXE), $(STARVEJIT_WIN64_A)"

dst-win64: vm-win64
	$(MAKE) -C $(DST_SRC_DIR) $(SUBMAKE_JOBS) ROOT=$(ROOT) WIN64_CC=$(WIN64_CROSS)gcc WIN64_CXX=$(WIN64_CROSS)g++ win64
	@mkdir -p $(BIN_DIR) $(LIB_DIR)/win64
	$(call atomic_install,$(ROOT)/build/dst/win64/dbghelp.dll,$(STARVEJIT_WIN64_DLL))
	$(call atomic_install_exec,$(ROOT)/tools/install.sh,$(BIN_DIR)/install_linux.sh)
	$(call atomic_install_exec,$(DST_SRC_DIR)/scripts/starvejit-dst-win64-install,$(BIN_DIR)/starvejit-dst-win64-install)
	$(call atomic_install_exec,$(DST_SRC_DIR)/scripts/starvejit-dst-win64-uninstall,$(BIN_DIR)/starvejit-dst-win64-uninstall)
	@WIN64_OBJDUMP="$(WIN64_CROSS)objdump" bash -c 'source "$(ROOT)/tools/release/stage_reporter.sh" && check_windows_imports "$(STARVEJIT_WIN64_DLL)" && check_windows_imports "$(LIB_DIR)/win64/StarveJIT/StarveJITReporter.exe"'
	@echo "Built $(STARVEJIT_WIN64_DLL), $(BIN_DIR)/starvejit-dst-win64-install, $(BIN_DIR)/starvejit-dst-win64-uninstall"

dst-oracle:
	$(MAKE) -C $(DST_SRC_DIR) $(SUBMAKE_JOBS) ROOT=$(ROOT) dst-oracle
	@echo "Built $(ROOT)/build/libdst_oracle.so"

dst-oracle-win64:
	$(MAKE) -C $(DST_SRC_DIR) $(SUBMAKE_JOBS) ROOT=$(ROOT) WIN64_CC=$(WIN64_CROSS)gcc dst-oracle-win64
	@WIN64_OBJDUMP="$(WIN64_CROSS)objdump" bash -c 'source "$(ROOT)/tools/release/stage_reporter.sh" && check_windows_imports "$(ROOT)/build/win64/dbghelp_oracle.dll"'
	@echo "Built $(ROOT)/build/win64/dbghelp_oracle.dll"

dst-trace: vm
	$(MAKE) -C $(DST_SRC_DIR) $(SUBMAKE_JOBS) ROOT=$(ROOT) dst-trace
	@echo "Built $(ROOT)/build/libstarvejit_dst_trace.so"

dst-trace-win64: vm-win64
	$(MAKE) -C $(DST_SRC_DIR) $(SUBMAKE_JOBS) ROOT=$(ROOT) WIN64_CC=$(WIN64_CROSS)gcc dst-trace-win64
	@WIN64_OBJDUMP="$(WIN64_CROSS)objdump" bash -c 'source "$(ROOT)/tools/release/stage_reporter.sh" && check_windows_imports "$(ROOT)/build/win64/dbghelp_trace.dll"'
	@echo "Built $(ROOT)/build/win64/dbghelp_trace.dll"

test-invariants:
	@python3 $(ROOT)/tools/check_repo_invariants.py

test-dst-tools:
	@python3 $(ROOT)/tests/dst/test_dst_build.py
	@python3 $(ROOT)/tests/dst/test_publish_workshop.py
	@python3 $(ROOT)/tests/dst/test_win64_rvas.py
	@python3 $(ROOT)/tests/dst/test_verify_bin_cfg.py
	@python3 $(ROOT)/tests/dst/test_check_release_packages.py
	@python3 $(ROOT)/tests/dst_gameplay/parity/test_parity_gates.py
	@python3 $(ROOT)/tests/dst_gameplay/stress/test_analysis.py
	@lua5.1 $(ROOT)/tests/dst_gameplay/stress/scripts/test_probe.lua
	@lua5.1 tests/dst/test_workshop_status.lua workshop/modmain.lua \
		$$(python3 -c 'from tools.dst_build import get_supported_build_ids; print(*get_supported_build_ids())')

verify-rvas:
	@python3 $(ROOT)/tools/verify_win64_rvas.py
	@python3 $(ROOT)/tests/dst/test_win64_rvas.py

verify-vm-build:
	$(MAKE) -C $(VM_DIR) $(SUBMAKE_JOBS) \
		BUILD_DIR=$(VERIFIER_DIR)/vm \
		HOST_CC=gcc BUILDMODE=static TARGET_STRIP="@:" \
		XCFLAGS="$(VERIFIER_XCFLAGS)"
	$(call atomic_install_exec,$(VERIFIER_DIR)/vm/luajit,$(VERIFIER_BIN))
	$(call atomic_install,$(VERIFIER_DIR)/vm/libluajit.a,$(VERIFIER_A))
	@echo "Built isolated verifier VM: $(VERIFIER_BIN), $(VERIFIER_A)"

verify-vm: verify-vm-build
	@bash -euo pipefail -c ' \
		export STARVEJIT_REPORTS=0 SJ_MCODE_VERIFY=1 SJ_GC_VERIFY=1 SJ_IR_VERIFY=1 SJ_BC_VERIFY=1 SJ_FORCE_HIGH_VA=1; \
		cnt1=0; \
		while IFS= read -r f; do \
			STARVEJIT_MJIT=1 "$(VERIFIER_BIN)" "$$f" >/dev/null; \
			cnt1=$$((cnt1+1)); \
		done < <(find "$(ROOT)/tests/conformance" -name 'test_*.lua' | sort); \
		cnt0=0; \
		while IFS= read -r f; do \
			case "$$(basename "$$f")" in test_mjit_rearm.lua) continue ;; esac; \
			STARVEJIT_MJIT=0 "$(VERIFIER_BIN)" "$$f" >/dev/null; \
			cnt0=$$((cnt0+1)); \
		done < <(find "$(ROOT)/tests/conformance" -name 'test_*.lua' | sort); \
		echo "[OK] verify-vm conformance: MJIT=1 ($$cnt1/$$cnt1) + MJIT=0 ($$cnt0/$$cnt0) passed (MCode+GC+IR+BC verifiers ON)"; \
		python3 "$(ROOT)/tests/fuzz/test_malformed_bc.py" --sj "$(VERIFIER_BIN)"; \
		td=$$(mktemp -d "$${TMPDIR:-/tmp}/sj_ver_capi_XXXXXX"); \
		trap "rm -rf \"$$td\"" EXIT; \
		gcc -O2 -g -Wall -Wextra -Werror -DSTARVEJIT=1 -DSJ_VERIFIER=1 -I"$(VERIFIER_DIR)/vm" -I"$(VM_DIR)" \
			"$(ROOT)/tests/c_api/vm/test_verifiers_c.c" "$(VERIFIER_A)" -lm -ldl -o "$$td/test_verifiers_c"; \
		"$$td/test_verifiers_c" >/dev/null; \
		echo "[OK] verify-vm test_verifiers_c (Verifiers #5/#6/#7 0%-FP + 100%-recall self-test) passed"; \
		gcc -O2 -g -I"$(VERIFIER_DIR)/vm" -I"$(VM_DIR)" "$(ROOT)/tests/c_api/vm/test_vm_direct_reentry.c" "$(VERIFIER_A)" -lm -ldl -o "$$td/test_vm_direct_reentry"; \
		STARVEJIT_MJIT=1 "$$td/test_vm_direct_reentry" >/dev/null; \
		STARVEJIT_MJIT=0 "$$td/test_vm_direct_reentry" >/dev/null; \
		echo "[OK] verify-vm test_vm_direct_reentry (MJIT=1,0) passed"; \
		gcc -O2 -g -Wall -Wextra -Werror -I"$(VERIFIER_DIR)/vm" -I"$(VM_DIR)" "$(ROOT)/tests/c_api/vm/test_vm_r6_audit.c" "$(VERIFIER_A)" -lm -ldl -o "$$td/test_vm_r6_audit"; \
		STARVEJIT_MJIT=1 "$$td/test_vm_r6_audit" >/dev/null; \
		STARVEJIT_MJIT=0 "$$td/test_vm_r6_audit" >/dev/null; \
		echo "[OK] verify-vm test_vm_r6_audit (MJIT=1,0) passed"; \
		gcc -O2 -g -Wall -Wextra -Werror -DSTARVEJIT=1 -I"$(VERIFIER_DIR)/vm" -I"$(VM_DIR)" "$(ROOT)/tests/c_api/vm/test_upvaluejoin_and_direct_grow.c" "$(VERIFIER_A)" -lm -ldl -o "$$td/test_upvaluejoin_and_direct_grow"; \
		STARVEJIT_MJIT=1 "$$td/test_upvaluejoin_and_direct_grow" >/dev/null; \
		STARVEJIT_MJIT=0 "$$td/test_upvaluejoin_and_direct_grow" >/dev/null; \
		echo "[OK] verify-vm test_upvaluejoin_and_direct_grow (MJIT=1,0) passed"; \
		for sctest in test_sentry_mjit_callm_c test_sentry_slab_alloc_c; do \
			gcc -O2 -g -Wall -Wextra -Werror -DSTARVEJIT=1 -DSJ_VERIFIER=1 -DLUA_USE_ASSERT -DLUAJIT_USE_SYSMALLOC \
				-I"$(VERIFIER_DIR)/vm" -I"$(VM_DIR)" \
				"$(ROOT)/tests/c_api/vm/$$sctest.c" "$(VERIFIER_A)" -lm -ldl -o "$$td/$$sctest"; \
			STARVEJIT_MJIT=1 "$$td/$$sctest" >/dev/null; \
			STARVEJIT_MJIT=0 "$$td/$$sctest" >/dev/null; \
			echo "[OK] verify-vm $$sctest (MJIT=1,0) passed"; \
		done; \
		gcc -O2 -g -DSTARVEJIT=1 -I"$(VERIFIER_DIR)/vm" -I"$(VM_DIR)" -I"$(DST_SRC_DIR)/plugins" \
			"$(DST_SRC_DIR)/plugins/sj_dst_plugins.c" "$(ROOT)/tests/c_api/plugins/test_dst_plugins.c" "$(VERIFIER_A)" -lm -ldl -o "$$td/test_dst_plugins"; \
		STARVEJIT_MJIT=1 "$$td/test_dst_plugins" >/dev/null; \
		STARVEJIT_MJIT=0 "$$td/test_dst_plugins" >/dev/null; \
		echo "[OK] verify-vm test_dst_plugins (MJIT=1,0) passed"; \
	'

verify-san-build:
	$(MAKE) -C $(VM_DIR) $(SUBMAKE_JOBS) \
		BUILD_DIR=$(SAN_DIR)/vm \
		HOST_CC=gcc BUILDMODE=static TARGET_STRIP="@:" \
		CCOPT="-O1 -fno-omit-frame-pointer" \
		XCFLAGS="$(SAN_VM_XCFLAGS)" \
		TARGET_CFLAGS="$(SAN_VM_CFLAGS)" \
		TARGET_LDFLAGS="$(SAN_LDFLAGS)"
	$(call atomic_install_exec,$(SAN_DIR)/vm/luajit,$(SAN_BIN))
	$(call atomic_install,$(SAN_DIR)/vm/libluajit.a,$(SAN_A))
	@echo "Built isolated ASan+UBSan VM: $(SAN_BIN), $(SAN_A)"

verify-san: verify-san-build
	@bash -euo pipefail -c ' \
		export STARVEJIT_REPORTS=0; \
		export ASAN_OPTIONS="$${ASAN_OPTIONS:-detect_leaks=1:abort_on_error=1:quarantine_size_mb=2}"; \
		export UBSAN_OPTIONS="$${UBSAN_OPTIONS:-print_stacktrace=1:halt_on_error=1}"; \
		cnt=0; \
		for f in core/test_edge_cases.lua core/test_encrypted_mod_quirks.lua core/test_lua51_core.lua \
		         core/test_dst_quirks.lua core/test_dst_engine_quirks.lua \
		         core/test_sentry_stdlib_parse_parity.lua mjit/test_sentry_callm_frame_links.lua \
		         gc/test_gc_track_a.lua gc/test_gc_generational.lua \
		         gc/test_tab_bitmasks_and_slab_invariants.lua gc/test_sentry_slab_48b_and_alloc.lua \
		         jit/test_closure_audit_bugs.lua jit/test_dce_gfail_and_prop_setfenv.lua \
		         jit/test_sentry_snap_and_chilla.lua rounds/test_r34_vm_opt.lua; do \
			"$(SAN_BIN)" -joff "$(ROOT)/tests/conformance/$$f" >/dev/null; \
			cnt=$$((cnt+1)); \
		done; \
		echo "[OK] verify-san -joff conformance ($$cnt/$$cnt) passed"; \
		python3 "$(ROOT)/tests/fuzz/test_malformed_bc.py" --sj "$(SAN_BIN)" --joff; \
		td=$$(mktemp -d "$${TMPDIR:-/tmp}/sj_san_capi_XXXXXX"); \
		trap "rm -rf \"$$td\"" EXIT; \
		gcc $(SAN_C_CFLAGS) -Wall -Wextra -DSTARVEJIT=1 -I"$(SAN_DIR)/vm" -I"$(VM_DIR)" -I"$(DST_SRC_DIR)/plugins" \
			"$(DST_SRC_DIR)/plugins/sj_dst_plugins.c" "$(ROOT)/tests/c_api/plugins/test_dst_plugins.c" "$(SAN_A)" -lm -ldl -o "$$td/test_dst_plugins"; \
		STARVEJIT_MJIT=1 "$$td/test_dst_plugins" >/dev/null; \
		STARVEJIT_MJIT=0 "$$td/test_dst_plugins" >/dev/null; \
		echo "[OK] verify-san test_dst_plugins (MJIT=1,0; strict ASan+UBSan+LSan) passed"; \
		printf "local s=0; for i=1,10 do s=s+i end; return s\n" > "$$td/sum10.lua"; \
		luac5.1 -o "$$td/sum10.luac" "$$td/sum10.lua"; \
		gcc $(SAN_C_CFLAGS) -I"$(SAN_DIR)/vm" -I"$(VM_DIR)" \
			"$(ROOT)/tests/c_api/vm/test_embed.c" "$(SAN_A)" -lm -ldl -o "$$td/test_embed"; \
		"$$td/test_embed" "$$td/sum10.luac" >/dev/null; \
		c_cnt=1; \
		for ctest in test_gc_track_a_c test_r1_vm_c test_r13_core_fast_c test_vm_direct_reentry test_vm_r6_audit test_r28_bridge_c test_r32_vm_c test_upvaluejoin_and_direct_grow test_sentry_mjit_callm_c test_sentry_slab_alloc_c; do \
			gcc $(SAN_C_CFLAGS) -DSTARVEJIT=1 -DLUA_USE_ASSERT -DLUAJIT_USE_SYSMALLOC -I"$(SAN_DIR)/vm" -I"$(VM_DIR)" \
				"$(ROOT)/tests/c_api/vm/$$ctest.c" "$(SAN_A)" -lm -ldl -o "$$td/$$ctest"; \
			"$$td/$$ctest" >/dev/null; \
			c_cnt=$$((c_cnt+1)); \
		done; \
		echo "[OK] verify-san C-API suites ($$c_cnt/$$c_cnt; strict ASan+UBSan+LSan) passed"; \
	'

fuzz-diff: verify-vm-build
	@STARVEJIT_REPORTS=0 python3 $(ROOT)/tests/fuzz/diff_fuzz.py \
		--sj "$(VERIFIER_BIN)" --count "$(FUZZ_COUNT)" --seed-start "$(FUZZ_SEED)"

verify-bin-cfg:
	@python3 $(ROOT)/tools/verify_bin_cfg.py --strict

test-reporter:
	cmake -S $(DST_SRC_DIR)/reporter -B $(ROOT)/build/reporter-tests -DSJ_REPORTER_TESTS=ON -DCMAKE_BUILD_TYPE=RelWithDebInfo
	cmake --build $(ROOT)/build/reporter-tests --parallel $(MAKE_JOBS)
	@bash -euo pipefail -c ' \
		td=$$(mktemp -d "$${TMPDIR:-/tmp}/sj_upd_core_XXXXXX"); \
		trap "rm -rf \"$$td\"" EXIT; \
		gcc -std=c11 -O2 -Wall -Wextra -Werror -DSJ_TEST_FIXTURES=1 -I"$(DST_SRC_DIR)/updater" \
			"$(ROOT)/tests/reporter/test_updater_core.c" \
			"$(DST_SRC_DIR)/updater/sj_minisign.c" \
			"$(DST_SRC_DIR)/updater/sj_archive_min.c" \
			"$(DST_SRC_DIR)/updater/sj_updater.c" \
			-o "$$td/test_updater_core"; \
		STARVEJIT_REPORTS=0 "$$td/test_updater_core"; \
	'
	@STARVEJIT_REPORTS=0 python3 $(ROOT)/tests/reporter/test_reporter.py
	@STARVEJIT_REPORTS=0 python3 $(ROOT)/tests/reporter/test_reporter_monitor_sentry.py
	@STARVEJIT_REPORTS=0 python3 $(ROOT)/tests/reporter/test_reporter_log_sentry.py

test-dst-opt: vm
	@bash -euo pipefail -c ' \
		td=$$(mktemp -d "$${TMPDIR:-/tmp}/sj_dst_opt_test_XXXXXX"); \
		trap "rm -rf \"$$td\"" EXIT; \
		gcc -O2 -fno-strict-aliasing -DSTARVEJIT=1 -DSTARVEJIT_OPT_UNIT_TEST=1 \
			-I"$(VM_LINUX_DIR)" -I"$(VM_DIR)" -I"$(DST_SRC_DIR)" -I"$(DST_SRC_DIR)/opt" -I"$(DST_SRC_DIR)/inject" -c "$(DST_SRC_DIR)/opt/sj_dst_opt_linux.c" -o "$$td/opt_linux.o"; \
		gcc -O2 -I"$(VM_LINUX_DIR)" -I"$(VM_DIR)" -I"$(DST_SRC_DIR)" -I"$(DST_SRC_DIR)/opt" -I"$(DST_SRC_DIR)/inject" "$(ROOT)/tests/c_api/dst_win64/test_dst_opt_win64_r12.c" -lm -o "$$td/test_win64_r12"; \
		STARVEJIT_REPORTS=0 "$$td/test_win64_r12"; \
		gcc -O2 -Wall -Wextra -Werror -I"$(VM_LINUX_DIR)" -I"$(VM_DIR)" -I"$(DST_SRC_DIR)" -I"$(DST_SRC_DIR)/opt" -I"$(DST_SRC_DIR)/inject" "$(ROOT)/tests/c_api/dst_win64/test_win64_lua_fps_bridge.c" "$(STARVEJIT_A)" -lm -ldl -o "$$td/test_win64_lua_fps_bridge"; \
		STARVEJIT_REPORTS=0 "$$td/test_win64_lua_fps_bridge"; \
		cnt=2; \
		for src in "$(ROOT)"/tests/c_api/dst_linux/test_dst_opt_linux_r*.c; do \
			base=$$(basename "$$src" .c); \
			gcc -O2 -fno-strict-aliasing -DSTARVEJIT=1 -DSTARVEJIT_OPT_UNIT_TEST=1 \
				-I"$(VM_LINUX_DIR)" -I"$(VM_DIR)" -I"$(DST_SRC_DIR)" -I"$(DST_SRC_DIR)/opt" -I"$(DST_SRC_DIR)/inject" "$$src" "$$td/opt_linux.o" "$(STARVEJIT_A)" -lm -ldl -o "$$td/$$base"; \
			STARVEJIT_REPORTS=0 "$$td/$$base" >/dev/null; \
			cnt=$$((cnt+1)); \
		done; \
		echo "[OK] Passed $$cnt dst-opt C unit suites"; \
	'

test: vm dst
	@python3 $(ROOT)/tools/check_repo_invariants.py
	@python3 $(ROOT)/tests/dst/test_linux_setup.py
	@STARVEJIT_REPORTS=0 python3 $(ROOT)/tests/run_tests.py

test-win64: dst-win64
	@STARVEJIT_REPORTS=0 python3 $(ROOT)/tests/run_tests_win64.py

diff-test: vm
	@python3 $(ROOT)/tests/run_diff.py

test-upstream: vm
	@python3 $(ROOT)/tests/run_upstream.py

bench: vm
	@python3 $(ROOT)/benchmarks/run_bench.py

package-release:
	@$(ROOT)/tools/release/package_release.sh $(VERSION)

package-workshop:
	@$(ROOT)/tools/release/package_workshop.sh

clean:
	$(MAKE) -C $(VM_DIR) clean
	@rm -f $(VM_DIR)/.target
	@rm -rf $(VM_BUILD_ROOT) $(VERIFIER_DIR) $(SAN_DIR) $(ROOT)/build/reporter-tests
	@if [ -f $(DST_SRC_DIR)/Makefile ]; then $(MAKE) -C $(DST_SRC_DIR) ROOT=$(ROOT) clean; fi
	@rm -f $(STARVEJIT_BIN) $(STARVEJIT_A) $(STARVEJIT_SO) $(STARVEJIT_DST_SO) \
		$(LIB_DIR)/libstarvejit_dst_bindings.a $(BIN_DIR)/starvejit-dst-launch \
		$(BIN_DIR)/starvejit-prof \
		$(STARVEJIT_WIN64_EXE) $(STARVEJIT_WIN64_A) $(STARVEJIT_WIN64_DLL) \
		$(BIN_DIR)/install_linux.sh $(BIN_DIR)/starvejit-dst-win64-install $(BIN_DIR)/starvejit-dst-win64-uninstall
	@rmdir $(LIB_DIR)/StarveJIT $(LIB_DIR)/win64/StarveJIT $(LIB_DIR)/win64 $(LIB_DIR) $(BIN_DIR) $(ROOT)/build 2>/dev/null || true
