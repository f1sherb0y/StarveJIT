ROOT ?= $(abspath ..)
VM_INC := $(ROOT)/vm/src
LIB_DIR := $(ROOT)/lib

CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -fPIC -DSTARVEJIT=1 -I$(VM_INC) -I.
LDFLAGS := -shared -L$(LIB_DIR) -lstarvejit -ldl -Wl,-rpath,'$$ORIGIN'

.PHONY: all clean

all: libstarvejit_dst_bindings.a libstarvejit_dst.so

sj_dst_bindings.o: sj_dst_bindings.c sj_dst_bindings.h
	$(CC) $(CFLAGS) -c -o $@ $<

sj_dst_inject.o: sj_dst_inject.c sj_dst_bindings.h
	$(CC) $(CFLAGS) -c -o $@ $<

libstarvejit_dst_bindings.a: sj_dst_bindings.o
	ar rcs $@ $^

libstarvejit_dst.so: sj_dst_inject.o sj_dst_bindings.o
	$(CC) -o $@ $^ $(LDFLAGS)

clean:
	rm -f sj_dst_bindings.o sj_dst_inject.o libstarvejit_dst_bindings.a libstarvejit_dst.so
