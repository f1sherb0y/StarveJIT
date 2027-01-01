ROOT ?= $(abspath ..)
VM_INC := $(ROOT)/vm/src
VM_LINUX_INC := $(ROOT)/build/vm/linux
VM_WIN64_INC := $(ROOT)/build/vm/win64
LIB_DIR := $(ROOT)/lib
BUILD_DIR := $(ROOT)/build/dst
LINUX_DIR := $(BUILD_DIR)/linux
WIN64_DIR := $(BUILD_DIR)/win64
DST_INC := -I. -Iopt -Iinject -Iplugins -Itelemetry -Ioracle -Iupdater
DST_LINUX_INC := -I$(VM_LINUX_INC) -I$(VM_INC) $(DST_INC)
DST_WIN64_INC := -I$(VM_WIN64_INC) -I$(VM_INC) $(DST_INC)
SJ_VERSION := $(shell awk -F'"' '/^version = / {print $$2; exit}' $(ROOT)/workshop/modinfo.lua)

VERSION_FLAGS := -DSJ_ENGINE_VERSION=\"$(SJ_VERSION)\"
CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -fPIC -DSTARVEJIT=1 -I$(VM_INC)
DEPFLAGS := -MMD -MP
LDFLAGS := -shared -L$(LIB_DIR) -lstarvejit -ldl -Wl,-rpath,'$$ORIGIN'

HOST_OS := $(shell uname -s 2>/dev/null)
HOST_ARCH := $(shell uname -m 2>/dev/null)
ifeq (Linux_x86_64,$(HOST_OS)_$(HOST_ARCH))
include $(VM_INC)/sj_glibc_compat.mk
LINUX_COMPAT_DIR := $(LINUX_DIR)/compat
LINUX_COMPAT_OBJS := $(patsubst %,$(LINUX_COMPAT_DIR)/sj_glibc_compat_%.o,$(SJ_GLIBC_COMPAT_PARTS))
LINUX_COMPAT_A := $(LINUX_DIR)/libsj_glibc_compat.a
LINUX_COMPAT_SO_LINK := $(LINUX_COMPAT_A) $(SJ_GLIBC_WRAP_LDFLAGS) $(SJ_GLIBC_NEEDED_LIBS) -Wl,--as-needed -lm
LINUX_COMPAT_REPORT_LINK := -Wl,--whole-archive $(LINUX_COMPAT_A) -Wl,--no-whole-archive $(SJ_GLIBC_WRAP_LDFLAGS) -static-libstdc++ $(SJ_GLIBC_NEEDED_LIBS)
else
LINUX_COMPAT_A :=
LINUX_COMPAT_SO_LINK :=
LINUX_COMPAT_REPORT_LINK := -static-libstdc++ -ldl -lpthread
endif

WIN64_CC ?= x86_64-w64-mingw32-gcc
WIN64_CFLAGS ?= -O2 -Wall -Wextra -DSTARVEJIT=1 -I$(VM_INC)
WIN64_LIB_A := $(LIB_DIR)/libstarvejit_win64.a
LINUX_BINDINGS_A := $(LINUX_DIR)/libstarvejit_dst_bindings.a
LINUX_SO := $(LINUX_DIR)/libstarvejit_dst.so
WIN64_DLL := $(WIN64_DIR)/dbghelp.dll

# Only profile-dependent translation units are specialized. The generated
# compatibility list is also the Win64 entry point's dispatch order.
COMPAT_BUILDS := $(shell awk -F'[()]' '$$1 == "SJ_DST_BUILD" {print $$2}' builds/compat.inc)
profile_objects = $(1)/$(2).o $(foreach id,$(COMPAT_BUILDS),$(1)/$(id)/$(2).o)
profile_flags = $(if $(filter $(COMPAT_BUILDS),$(notdir $(@D))),-DSJ_DST_VARIANT=$(notdir $(@D)) -include builds/variant.h)
LINUX_ENGINE := $(call profile_objects,$(LINUX_DIR),sj_dst_opt_linux)
LINUX_ENTRY := $(call profile_objects,$(LINUX_DIR),sj_dst_inject)
LINUX_SHARED := $(LINUX_DIR)/sj_dst_bindings.o $(LINUX_DIR)/sj_dst_plugins.o $(LINUX_DIR)/sj_minisign.o $(LINUX_DIR)/sj_archive_min.o $(LINUX_DIR)/sj_updater.o
WIN64_CLIENT := $(call profile_objects,$(WIN64_DIR),sj_dst_opt_win64)
WIN64_ENGINE := $(call profile_objects,$(WIN64_DIR),sj_dst_opt_win64_server)
WIN64_ENTRY := $(call profile_objects,$(WIN64_DIR),sj_dst_inject_win64)
WIN64_SHARED := $(WIN64_DIR)/sj_dst_bindings_win64.o $(WIN64_DIR)/sj_dst_plugins_win64.o $(WIN64_DIR)/sj_minisign_win64.o $(WIN64_DIR)/sj_archive_min_win64.o $(WIN64_DIR)/sj_updater_win64.o
WIN64_LINK := $(WIN64_CLIENT) $(WIN64_ENGINE) $(WIN64_SHARED) $(WIN64_DIR)/dbghelp_proxy_win64.o inject/dbghelp.def $(WIN64_LIB_A)
WIN64_LDFLAGS := -static -static-libgcc -Wl,--enable-stdcall-fixup,--build-id -luser32 -lshell32 -ladvapi32 -lm
DEPS := $(patsubst %.o,%.d,$(LINUX_ENGINE) $(LINUX_ENTRY) $(LINUX_SHARED) $(WIN64_CLIENT) $(WIN64_ENGINE) $(WIN64_ENTRY) $(WIN64_SHARED))

.PHONY: all win64 clean dst-oracle dst-oracle-win64 dst-trace dst-trace-win64

all: $(LINUX_BINDINGS_A) $(LINUX_SO) reporter-linux

$(LINUX_DIR) $(WIN64_DIR):
	@mkdir -p $@

$(LINUX_DIR)/sj_dst_bindings.o: inject/sj_dst_bindings.c inject/sj_dst_bindings.h | $(LINUX_DIR)
	$(CC) $(CFLAGS) $(DST_LINUX_INC) $(DEPFLAGS) -c -o $@ $<

$(LINUX_DIR)/sj_dst_plugins.o: plugins/sj_dst_plugins.c plugins/sj_dst_plugins.h $(ROOT)/workshop/modinfo.lua | $(LINUX_DIR)
	$(CC) $(CFLAGS) $(DST_LINUX_INC) $(DEPFLAGS) $(VERSION_FLAGS) -c -o $@ $<

$(LINUX_DIR)/sj_minisign.o: updater/sj_minisign.c updater/sj_minisign.h | $(LINUX_DIR)
	$(CC) $(CFLAGS) $(DST_LINUX_INC) $(DEPFLAGS) $(VERSION_FLAGS) -c -o $@ $<

$(LINUX_DIR)/sj_archive_min.o: updater/sj_archive_min.c updater/sj_archive_min.h | $(LINUX_DIR)
	$(CC) $(CFLAGS) $(DST_LINUX_INC) $(DEPFLAGS) $(VERSION_FLAGS) -c -o $@ $<

$(LINUX_DIR)/sj_updater.o: updater/sj_updater.c updater/sj_updater.h updater/sj_updater_keys.h updater/sj_minisign.h updater/sj_archive_min.h $(ROOT)/workshop/modinfo.lua | $(LINUX_DIR)
	$(CC) $(CFLAGS) $(DST_LINUX_INC) $(DEPFLAGS) $(VERSION_FLAGS) -c -o $@ $<

$(LINUX_ENGINE): opt/sj_dst_opt_linux.c builds/variant.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(DST_LINUX_INC) $(DEPFLAGS) $(profile_flags) -c -o $@ $<

$(LINUX_ENTRY): inject/sj_dst_inject.c builds/variant.h $(ROOT)/workshop/modinfo.lua
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(DST_LINUX_INC) $(DEPFLAGS) $(VERSION_FLAGS) $(profile_flags) -c -o $@ $<

$(LINUX_BINDINGS_A): $(LINUX_DIR)/sj_dst_bindings.o
	ar rcs $@ $^

ifneq (,$(LINUX_COMPAT_A))
$(LINUX_COMPAT_OBJS): $(LINUX_COMPAT_DIR)/sj_glibc_compat_%.o: $(VM_INC)/sj_glibc_compat.c $(VM_INC)/sj_glibc_compat.mk
	@mkdir -p $(@D)
	$(CC) $(SJ_GLIBC_COMPAT_CFLAGS) -DSJ_PART_$* -c -o $@ $<

$(LINUX_COMPAT_A): $(LINUX_COMPAT_OBJS)
	rm -f $@
	ar rcs $@ $^
endif

$(LINUX_SO): $(LINUX_ENTRY) $(LINUX_SHARED) $(LINUX_ENGINE) $(LINUX_COMPAT_A) builds/compat.inc Makefile
	$(CC) -o $@ $(filter %.o,$^) $(LDFLAGS) $(LINUX_COMPAT_SO_LINK)

win64: $(WIN64_DLL) reporter-win64

$(WIN64_DIR)/sj_dst_bindings_win64.o: inject/sj_dst_bindings.c inject/sj_dst_bindings.h | $(WIN64_DIR)
	$(WIN64_CC) $(WIN64_CFLAGS) $(DST_WIN64_INC) $(DEPFLAGS) -c -o $@ $<

$(WIN64_DIR)/sj_dst_plugins_win64.o: plugins/sj_dst_plugins.c plugins/sj_dst_plugins.h $(ROOT)/workshop/modinfo.lua | $(WIN64_DIR)
	$(WIN64_CC) $(WIN64_CFLAGS) $(DST_WIN64_INC) $(DEPFLAGS) $(VERSION_FLAGS) -c -o $@ $<

$(WIN64_DIR)/sj_minisign_win64.o: updater/sj_minisign.c updater/sj_minisign.h | $(WIN64_DIR)
	$(WIN64_CC) $(WIN64_CFLAGS) $(DST_WIN64_INC) $(DEPFLAGS) $(VERSION_FLAGS) -c -o $@ $<

$(WIN64_DIR)/sj_archive_min_win64.o: updater/sj_archive_min.c updater/sj_archive_min.h | $(WIN64_DIR)
	$(WIN64_CC) $(WIN64_CFLAGS) $(DST_WIN64_INC) $(DEPFLAGS) $(VERSION_FLAGS) -c -o $@ $<

$(WIN64_DIR)/sj_updater_win64.o: updater/sj_updater.c updater/sj_updater.h updater/sj_updater_keys.h updater/sj_minisign.h updater/sj_archive_min.h $(ROOT)/workshop/modinfo.lua | $(WIN64_DIR)
	$(WIN64_CC) $(WIN64_CFLAGS) $(DST_WIN64_INC) $(DEPFLAGS) $(VERSION_FLAGS) -c -o $@ $<

$(WIN64_ENTRY): inject/sj_dst_inject_win64.c builds/variant.h $(ROOT)/workshop/modinfo.lua
	@mkdir -p $(@D)
	$(WIN64_CC) $(WIN64_CFLAGS) $(DST_WIN64_INC) $(DEPFLAGS) $(VERSION_FLAGS) $(profile_flags) -c -o $@ $<

$(WIN64_CLIENT): opt/sj_dst_opt_win64.c builds/variant.h
	@mkdir -p $(@D)
	$(WIN64_CC) $(WIN64_CFLAGS) $(DST_WIN64_INC) $(DEPFLAGS) $(profile_flags) -c -o $@ $<

$(WIN64_ENGINE): opt/sj_dst_opt_win64_server.c builds/variant.h
	@mkdir -p $(@D)
	$(WIN64_CC) $(WIN64_CFLAGS) $(DST_WIN64_INC) $(DEPFLAGS) $(profile_flags) -c -o $@ $<

WIN64_PROXY_CFLAGS := -O2 -Wall -Wextra -Werror -mcmodel=small -foptimize-sibling-calls -funwind-tables -fno-ident

$(WIN64_DIR)/dbghelp_proxy_win64.o: inject/dbghelp_proxy.c inject/dbghelp_proxy.h | $(WIN64_DIR)
	$(WIN64_CC) $(WIN64_PROXY_CFLAGS) -Iinject -c -o $@ $<

$(WIN64_DLL): $(WIN64_ENTRY) $(WIN64_LINK) builds/compat.inc Makefile
	$(WIN64_CC) -shared -o $@ $(filter %.o %.def %.a,$^) $(WIN64_LDFLAGS)

clean:
	rm -rf $(REPORT_DIR)
	rm -f $(addprefix $(LIB_DIR)/StarveJIT/,starvejit-reporter dsn.txt reporter.version)
	rm -f $(addprefix $(LIB_DIR)/win64/StarveJIT/,StarveJITReporter.exe dsn.txt reporter.version)
	rm -f $(addprefix $(ROOT)/bin/,starvejit-reporter dsn.txt reporter.version)
	rm -rf $(BUILD_DIR) win64_out
	rm -rf $(ROOT)/build/oracle $(ROOT)/build/trace $(ROOT)/build/trace_win64 $(ROOT)/build/win64
	rm -f $(ROOT)/build/libdst_oracle.so $(ROOT)/build/libstarvejit_dst_trace.so

# --- Isolated Real-DST Oracle & Trace Builds (zero production impact) -----

ORACLE_DIR := $(ROOT)/build/oracle
TRACE_DIR := $(ROOT)/build/trace
TRACE_WIN64_DIR := $(ROOT)/build/trace_win64
WIN64_BUILD_DIR := $(ROOT)/build/win64

ORACLE_STRICT_CFLAGS := -O2 -Wall -Wextra -Werror -fPIC $(DST_INC)
ORACLE_WIN64_STRICT_CFLAGS := -O2 -Wall -Wextra -Werror $(DST_INC)

ORACLE_LINUX := $(call profile_objects,$(ORACLE_DIR),sj_dst_oracle_linux)
ORACLE_WIN64 := $(call profile_objects,$(ORACLE_DIR),sj_dst_oracle_win64)
TRACE_LINUX := $(call profile_objects,$(TRACE_DIR),sj_dst_inject_trace)
TRACE_WIN64 := $(call profile_objects,$(TRACE_WIN64_DIR),sj_dst_inject_win64_trace)
DEPS += $(patsubst %.o,%.d,$(ORACLE_LINUX) $(ORACLE_WIN64) $(TRACE_LINUX) $(TRACE_WIN64))

dst-oracle: $(ROOT)/build/libdst_oracle.so

$(ORACLE_LINUX): oracle/sj_dst_oracle_linux.c builds/variant.h
	@mkdir -p $(@D)
	$(CC) $(ORACLE_STRICT_CFLAGS) $(DEPFLAGS) $(profile_flags) -c -o $@ $<

$(ROOT)/build/libdst_oracle.so: $(ORACLE_LINUX) $(LINUX_COMPAT_A) builds/compat.inc Makefile
	$(CC) -shared -o $@ $(ORACLE_LINUX) -ldl -lpthread -lm $(LINUX_COMPAT_SO_LINK)

dst-oracle-win64: $(WIN64_BUILD_DIR)/dbghelp_oracle.dll

$(ORACLE_WIN64): oracle/sj_dst_oracle_win64.c builds/variant.h
	@mkdir -p $(@D)
	$(WIN64_CC) $(ORACLE_WIN64_STRICT_CFLAGS) $(DEPFLAGS) $(profile_flags) -c -o $@ $<

$(WIN64_BUILD_DIR)/dbghelp_oracle.dll: $(ORACLE_WIN64) $(WIN64_DIR)/dbghelp_proxy_win64.o inject/dbghelp.def builds/compat.inc Makefile
	@mkdir -p $(@D)
	$(WIN64_CC) -shared -o $@ $(filter %.o %.def,$^) -static -static-libgcc -Wl,--enable-stdcall-fixup,--build-id -lm

dst-trace: $(ROOT)/build/libstarvejit_dst_trace.so

$(TRACE_LINUX): inject/sj_dst_inject.c builds/variant.h $(ROOT)/workshop/modinfo.lua
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(DST_LINUX_INC) $(DEPFLAGS) -Werror -DSTARVEJIT_ORACLE_TRACE=1 $(VERSION_FLAGS) $(profile_flags) -c -o $@ $<

$(ROOT)/build/libstarvejit_dst_trace.so: $(TRACE_LINUX) $(LINUX_SHARED) $(LINUX_ENGINE) $(LINUX_COMPAT_A) builds/compat.inc Makefile
	$(CC) -shared -o $@ $(filter %.o,$^) \
		-L$(LIB_DIR) -lstarvejit -ldl -lpthread -lm -Wl,-rpath,'$$ORIGIN/../lib' -Wl,-rpath,'$(LIB_DIR)' $(LINUX_COMPAT_SO_LINK)

dst-trace-win64: $(WIN64_BUILD_DIR)/dbghelp_trace.dll

$(TRACE_WIN64): inject/sj_dst_inject_win64.c builds/variant.h $(ROOT)/workshop/modinfo.lua
	@mkdir -p $(@D)
	$(WIN64_CC) $(WIN64_CFLAGS) $(DST_WIN64_INC) $(DEPFLAGS) -Werror -DSTARVEJIT_ORACLE_TRACE=1 $(VERSION_FLAGS) $(profile_flags) -c -o $@ $<

$(WIN64_BUILD_DIR)/dbghelp_trace.dll: $(TRACE_WIN64) $(WIN64_LINK) builds/compat.inc Makefile
	@mkdir -p $(@D)
	$(WIN64_CC) -shared -o $@ $(filter %.o %.def %.a,$^) $(WIN64_LDFLAGS)

CXX ?= g++
WIN64_CXX ?= x86_64-w64-mingw32-g++
REPORT_DIR := $(ROOT)/build/reporter
REPORT_COMMON := reporter/monitor.cpp reporter/report.cpp reporter/log.cpp reporter/transport.cpp updater/sj_updater_worker.cpp
REPORT_UPDATER_HDRS := updater/sj_updater.h updater/sj_updater_keys.h updater/sj_minisign.h updater/sj_archive_min.h updater/sj_updater_worker.hpp
REPORT_DEPS := Makefile reporter/report.hpp reporter/monitor.hpp reporter/transport.hpp telemetry/sj_telemetry.h $(REPORT_UPDATER_HDRS) $(ROOT)/workshop/modinfo.lua
REPORT_C_COMMON_FLAGS := -Os -ffunction-sections -fdata-sections -Wall -Wextra -Iupdater -DSJ_RELEASE=\"$(SJ_VERSION)\" -DSJ_ENGINE_VERSION=\"$(SJ_VERSION)\"
REPORT_FLAGS := -std=c++17 -Os -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Iupdater -DSJ_RELEASE=\"$(SJ_VERSION)\" -DSJ_ENGINE_VERSION=\"$(SJ_VERSION)\"
REPORT_WIN_DEFS := -DUNICODE -D_UNICODE -DNOMINMAX -DWIN32_LEAN_AND_MEAN
REPORT_WIN_FLAGS := $(REPORT_WIN_DEFS) -static -static-libgcc -static-libstdc++
REPORT_WIN_LIBS := -lwinhttp -lole32 -lpsapi -luser32 -ladvapi32
REPORT_LINUX_C_OBJS := $(REPORT_DIR)/linux/sj_minisign.o $(REPORT_DIR)/linux/sj_archive_min.o $(REPORT_DIR)/linux/sj_updater.o
REPORT_WIN64_C_OBJS := $(REPORT_DIR)/win64/sj_minisign.o $(REPORT_DIR)/win64/sj_archive_min.o $(REPORT_DIR)/win64/sj_updater.o

$(REPORT_DIR)/linux/sj_%.o: updater/sj_%.c $(REPORT_UPDATER_HDRS) $(ROOT)/workshop/modinfo.lua
	@mkdir -p $(@D)
	$(CC) $(REPORT_C_COMMON_FLAGS) -c -o $@.tmp.$$$$ $< && mv -f $@.tmp.$$$$ $@

$(REPORT_DIR)/win64/sj_%.o: updater/sj_%.c $(REPORT_UPDATER_HDRS) $(ROOT)/workshop/modinfo.lua
	@mkdir -p $(@D)
	$(WIN64_CC) $(REPORT_C_COMMON_FLAGS) $(REPORT_WIN_DEFS) -c -o $@.tmp.$$$$ $< && mv -f $@.tmp.$$$$ $@

.PHONY: reporter-linux reporter-win64
$(REPORT_DIR)/starvejit-reporter: $(REPORT_COMMON) reporter/monitor_linux.cpp $(REPORT_LINUX_C_OBJS) $(LINUX_COMPAT_A) $(REPORT_DEPS)
	@mkdir -p $(@D)
	$(CXX) $(REPORT_FLAGS) $(filter %.cpp %.o,$^) -o $@.tmp.$$$$ $(LINUX_COMPAT_REPORT_LINK) && mv -f $@.tmp.$$$$ $@

$(REPORT_DIR)/StarveJITReporter.exe: $(REPORT_COMMON) reporter/monitor_win.cpp $(REPORT_WIN64_C_OBJS) $(REPORT_DEPS)
	@mkdir -p $(@D)
	$(WIN64_CXX) $(REPORT_FLAGS) $(REPORT_WIN_FLAGS) -municode $(filter %.cpp %.o,$^) -o $@.tmp.$$$$ $(REPORT_WIN_LIBS) && mv -f $@.tmp.$$$$ $@

define stage_helper
	@mkdir -p $(1)
	@cp -f $< $(1)/$$(basename $<).tmp.$$$$ && chmod 755 $(1)/$$(basename $<).tmp.$$$$ && mv -f $(1)/$$(basename $<).tmp.$$$$ $(1)/$$(basename $<)
	@cp -f reporter/dsn.txt $(1)/dsn.txt.tmp.$$$$ && chmod 644 $(1)/dsn.txt.tmp.$$$$ && mv -f $(1)/dsn.txt.tmp.$$$$ $(1)/dsn.txt
	@printf '%s\n' "$(SJ_VERSION)" > $(1)/reporter.version.tmp.$$$$ && chmod 644 $(1)/reporter.version.tmp.$$$$ && mv -f $(1)/reporter.version.tmp.$$$$ $(1)/reporter.version
endef

reporter-linux: $(REPORT_DIR)/starvejit-reporter
	$(call stage_helper,$(LIB_DIR)/StarveJIT)
	$(call stage_helper,$(ROOT)/bin)

reporter-win64: $(REPORT_DIR)/StarveJITReporter.exe
	$(call stage_helper,$(LIB_DIR)/win64/StarveJIT)

-include $(DEPS)
