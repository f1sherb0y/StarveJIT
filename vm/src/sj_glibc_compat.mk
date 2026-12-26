# Shared Linux x86-64 glibc <= 2.29 compatibility flags (included by vm/src/Makefile and dst/Makefile).
# Always compile compat slices with -fno-lto so .symver bindings survive multi-partition LTO links.

SJ_GLIBC_COMPAT_PARTS := \
	START_MAIN SINGLE_THREADED ARC4RANDOM \
	STAT FSTATAT DL PTHREAD PTHREAD_NP \
	FMOD SQRTF MATH_EXTRA C23_STRTO C23_SCANF MEMCMPEQ

SJ_GLIBC_COMPAT_CFLAGS := -O2 -fPIC -fno-lto -fno-stack-protector -ffunction-sections -fdata-sections -U_FORTIFY_SOURCE

SJ_GLIBC_WRAP_LDFLAGS := \
	-Wl,--wrap=__libc_start_main,--wrap=arc4random,--wrap=arc4random_buf \
	-Wl,--wrap=stat,--wrap=stat64,--wrap=fstat,--wrap=fstat64,--wrap=lstat,--wrap=lstat64,--wrap=fstatat,--wrap=fstatat64 \
	-Wl,--wrap=dlopen,--wrap=dlsym,--wrap=dlclose,--wrap=dlerror,--wrap=dladdr \
	-Wl,--wrap=pthread_create,--wrap=pthread_join,--wrap=pthread_detach,--wrap=pthread_once \
	-Wl,--wrap=pthread_key_create,--wrap=pthread_key_delete,--wrap=pthread_getspecific,--wrap=pthread_setspecific \
	-Wl,--wrap=pthread_mutex_trylock,--wrap=pthread_mutex_timedlock,--wrap=pthread_mutexattr_init,--wrap=pthread_mutexattr_destroy,--wrap=pthread_mutexattr_settype \
	-Wl,--wrap=pthread_sigmask,--wrap=pthread_kill,--wrap=pthread_getname_np,--wrap=pthread_setname_np \
	-Wl,--wrap=fmod,--wrap=fmodf,--wrap=hypot,--wrap=hypotf,--wrap=acosf,--wrap=asinf,--wrap=atan2f,--wrap=coshf,--wrap=sinhf,--wrap=sqrtf,--wrap=log10f,--wrap=remainder,--wrap=remainderf \
	-Wl,--wrap=__isoc23_strtol,--wrap=__isoc23_strtoul,--wrap=__isoc23_strtoll,--wrap=__isoc23_strtoull,--wrap=__isoc23_strtoimax,--wrap=__isoc23_strtoumax \
	-Wl,--wrap=__isoc23_fscanf,--wrap=__isoc23_sscanf,--wrap=__isoc23_scanf,--wrap=__isoc23_vfscanf,--wrap=__isoc23_vsscanf,--wrap=__isoc23_vscanf \
	-Wl,--wrap=__memcmpeq

# Keep DT_NEEDED entries for libdl.so.2 and libpthread.so.0 even on glibc >= 2.34
# hosts (where -ldl / -lpthread resolve to empty static archives), so pre-2.34
# dynamic linkers (glibc 2.29..2.33) load libdl.so.2 and libpthread.so.0 into scope.
SJ_GLIBC_NEEDED_LIBS := -Wl,--no-as-needed -l:libdl.so.2 -l:libpthread.so.0 -Wl,--as-needed -ldl -lpthread
