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

VM_XCFLAGS ?= -DLUAJIT_DISABLE_FFI -DSTARVEJIT=1
MAKE_JOBS ?= $(shell nproc 2>/dev/null || echo 4)

.PHONY: all vm dst clean test diff-test bench

all: vm

vm:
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

test: vm dst
	@python3 $(ROOT)/tests/run_tests.py

diff-test: vm
	@python3 $(ROOT)/tests/run_diff.py

bench: vm
	@python3 $(ROOT)/benchmarks/run_bench.py

clean:
	$(MAKE) -C $(VM_DIR) clean
	@if [ -f $(DST_DIR)/Makefile ]; then $(MAKE) -C $(DST_DIR) clean; fi
	@rm -f $(STARVEJIT_BIN) $(STARVEJIT_A) $(STARVEJIT_SO) $(STARVEJIT_DST_SO) $(LIB_DIR)/libstarvejit_dst_bindings.a $(BIN_DIR)/starvejit-dst-launch
