# StarveJIT top-level Makefile

ROOT := $(CURDIR)
VM_DIR := $(ROOT)/vm/src
BIN_DIR := $(ROOT)/bin
LIB_DIR := $(ROOT)/lib
DST_DIR := $(ROOT)/dst

STARVEJIT_BIN := $(BIN_DIR)/starvejit
STARVEJIT_A := $(LIB_DIR)/libstarvejit.a
STARVEJIT_SO := $(LIB_DIR)/libstarvejit.so
STARVEJIT_DST_SO := $(LIB_DIR)/libstarvejit_dst.so

STARVEJIT_WIN64_EXE := $(BIN_DIR)/starvejit.exe
STARVEJIT_WIN64_A := $(LIB_DIR)/libstarvejit_win64.a
STARVEJIT_WIN64_DLL := $(LIB_DIR)/win64/dbghelp.dll

VM_XCFLAGS ?= -DLUAJIT_DISABLE_FFI -DSTARVEJIT=1
WIN64_CROSS ?= x86_64-w64-mingw32-
MAKE_JOBS ?= $(shell nproc 2>/dev/null || echo 4)

.PHONY: all vm dst vm-win64 dst-win64 clean test test-win64 diff-test test-upstream bench

all: vm

vm:
	@if [ -f $(VM_DIR)/.target ] && [ "$$(cat $(VM_DIR)/.target)" != "linux" ]; then \
		$(MAKE) -C $(VM_DIR) clean; \
	fi
	@echo linux > $(VM_DIR)/.target
	$(MAKE) -C $(VM_DIR) -j$(MAKE_JOBS) BUILDMODE=mixed TARGET_SONAME=libstarvejit.so XCFLAGS="$(VM_XCFLAGS)"
	@mkdir -p $(BIN_DIR) $(LIB_DIR)
	@cp -f $(VM_DIR)/luajit $(STARVEJIT_BIN)
	@cp -f $(VM_DIR)/libluajit.a $(STARVEJIT_A)
	@cp -f $(VM_DIR)/libluajit.so $(STARVEJIT_SO)
	@echo "Built $(STARVEJIT_BIN), $(STARVEJIT_A), $(STARVEJIT_SO)"

dst: vm
	$(MAKE) -C $(DST_DIR) ROOT=$(ROOT)
	@mkdir -p $(BIN_DIR) $(LIB_DIR)
	@cp -f $(DST_DIR)/libstarvejit_dst.so $(STARVEJIT_DST_SO)
	@cp -f $(DST_DIR)/libstarvejit_dst_bindings.a $(LIB_DIR)/libstarvejit_dst_bindings.a
	@cp -f $(DST_DIR)/starvejit-dst-launch $(BIN_DIR)/starvejit-dst-launch
	@chmod +x $(BIN_DIR)/starvejit-dst-launch
	@echo "Built $(STARVEJIT_DST_SO), $(LIB_DIR)/libstarvejit_dst_bindings.a, $(BIN_DIR)/starvejit-dst-launch"

vm-win64:
	@if [ ! -f $(VM_DIR)/.target ] || [ "$$(cat $(VM_DIR)/.target)" != "win64" ]; then \
		$(MAKE) -C $(VM_DIR) clean; \
	fi
	@echo win64 > $(VM_DIR)/.target
	$(MAKE) -C $(VM_DIR) -j$(MAKE_JOBS) \
		TARGET_SYS=Windows CROSS=$(WIN64_CROSS) HOST_CC=gcc \
		BUILDMODE=static \
		XCFLAGS="$(VM_XCFLAGS)" \
		TARGET_LDFLAGS="-static-libgcc"
	@mkdir -p $(BIN_DIR) $(LIB_DIR)
	@cp -f $(VM_DIR)/luajit.exe $(STARVEJIT_WIN64_EXE)
	@cp -f $(VM_DIR)/libluajit.a $(STARVEJIT_WIN64_A)
	@echo "Built $(STARVEJIT_WIN64_EXE), $(STARVEJIT_WIN64_A)"

dst-win64: vm-win64
	$(MAKE) -C $(DST_DIR) ROOT=$(ROOT) WIN64_CC=$(WIN64_CROSS)gcc win64
	@mkdir -p $(BIN_DIR) $(LIB_DIR)/win64
	@cp -f $(DST_DIR)/win64_out/dbghelp.dll $(STARVEJIT_WIN64_DLL)
	@cp -f $(DST_DIR)/starvejit-dst-win64-install $(BIN_DIR)/starvejit-dst-win64-install
	@cp -f $(DST_DIR)/starvejit-dst-win64-uninstall $(BIN_DIR)/starvejit-dst-win64-uninstall
	@chmod +x $(BIN_DIR)/starvejit-dst-win64-install $(BIN_DIR)/starvejit-dst-win64-uninstall
	@echo "Built $(STARVEJIT_WIN64_DLL), $(BIN_DIR)/starvejit-dst-win64-install, $(BIN_DIR)/starvejit-dst-win64-uninstall"

test: vm dst
	@python3 $(ROOT)/tests/run_tests.py

test-win64: dst-win64
	@python3 $(ROOT)/tests/run_tests_win64.py

diff-test: vm
	@python3 $(ROOT)/tests/run_diff.py

test-upstream: vm
	@python3 $(ROOT)/tests/run_upstream.py

bench: vm
	@python3 $(ROOT)/benchmarks/run_bench.py

clean:
	$(MAKE) -C $(VM_DIR) clean
	@rm -f $(VM_DIR)/.target
	@if [ -f $(DST_DIR)/Makefile ]; then $(MAKE) -C $(DST_DIR) clean; fi
	@rm -f $(STARVEJIT_BIN) $(STARVEJIT_A) $(STARVEJIT_SO) $(STARVEJIT_DST_SO) \
		$(LIB_DIR)/libstarvejit_dst_bindings.a $(BIN_DIR)/starvejit-dst-launch \
		$(STARVEJIT_WIN64_EXE) $(STARVEJIT_WIN64_A) $(STARVEJIT_WIN64_DLL) \
		$(BIN_DIR)/starvejit-dst-win64-install $(BIN_DIR)/starvejit-dst-win64-uninstall
	@rmdir $(LIB_DIR)/win64 2>/dev/null || true
