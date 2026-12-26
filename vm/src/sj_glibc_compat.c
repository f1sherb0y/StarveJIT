/*
** Linux x86-64 glibc <= 2.29 ABI compatibility wrappers.
**
** Keeps host builds on modern toolchains (GCC 13..15+, glibc 2.32..2.43+,
** LTO + PGO, and -static-libstdc++) runnable on glibc >= 2.29 distributions
** (including Debian 10/11/12 and Ubuntu 20.04/22.04) without containers:
**   - GLIBC_2.38 C23 strto* / *scanf redirects & fmod/fmodf errno bump
**   - GLIBC_2.35..2.43 libm float/hypot bumps & __memcmpeq builtin
**   - GLIBC_2.36 arc4random / arc4random_buf (referenced by libstdc++.a)
**   - GLIBC_2.34 merged libdl/libpthread symbols & Scrt1.o __libc_start_main
**   - GLIBC_2.33 direct stat/fstat/lstat/fstatat symbols -> __*xstat(1, ...)
**   - GLIBC_2.32 __libc_single_threaded copy relocation in libstdc++.a
**
** Always compile WITHOUT -flto (-fno-lto) so .symver directives stay bound in
** native ELF object files across multi-partition LTO links. Every wrapper has
** hidden visibility so LD_PRELOAD=libstarvejit_dst.so never leaks symbols.
*/

#if defined(__linux__) && defined(__x86_64__) && !defined(__ILP32__)

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/syscall.h>
#include <unistd.h>

#define SJ_HIDDEN __attribute__((visibility("hidden")))

#if defined(SJ_COMPAT_ALL_NOMATH)
#define SJ_PART_START_MAIN 1
#define SJ_PART_SINGLE_THREADED 1
#define SJ_PART_ARC4RANDOM 1
#define SJ_PART_STAT 1
#define SJ_PART_FSTATAT 1
#define SJ_PART_DL 1
#define SJ_PART_PTHREAD 1
#define SJ_PART_PTHREAD_NP 1
#define SJ_PART_C23_STRTO 1
#define SJ_PART_C23_SCANF 1
#define SJ_PART_MEMCMPEQ 1
#endif

/*
** glibc 2.34+ Scrt1.o passes init == NULL (%rcx = 0) to __libc_start_main
** because __libc_start_main@@GLIBC_2.34 walks DT_INIT / DT_INIT_ARRAY itself
** when init == NULL. On glibc <= 2.33, __libc_start_main@@GLIBC_2.2.5 skips
** executable constructors if init == NULL! Supplying sj_csu_init when
** init == NULL executes _init and __init_array exactly once on BOTH
** glibc <= 2.33 and glibc >= 2.34 (which skips its internal walk when
** init != NULL).
*/
#if defined(SJ_PART_START_MAIN)
extern void _init(void) __attribute__((weak));
typedef void (*sj_init_fn)(int, char **, char **);
extern sj_init_fn __preinit_array_start[] __attribute__((weak, visibility("hidden")));
extern sj_init_fn __preinit_array_end[] __attribute__((weak, visibility("hidden")));
extern sj_init_fn __init_array_start[] __attribute__((weak, visibility("hidden")));
extern sj_init_fn __init_array_end[] __attribute__((weak, visibility("hidden")));

static void sj_csu_init(int argc, char **argv, char **envp)
{
  size_t n = (size_t)(__preinit_array_end - __preinit_array_start);
  size_t i;
  for (i = 0; i < n; i++)
    __preinit_array_start[i](argc, argv, envp);
  if (_init)
    _init();
  n = (size_t)(__init_array_end - __init_array_start);
  for (i = 0; i < n; i++)
    __init_array_start[i](argc, argv, envp);
}

extern int sj_glibc_libc_start_main(
    int (*main_fn)(int, char **, char **), int argc, char **ubp_av,
    void (*init)(void), void (*fini)(void), void (*rtld_fini)(void),
    void *stack_end);
__asm__(".symver sj_glibc_libc_start_main,__libc_start_main@GLIBC_2.2.5");

SJ_HIDDEN int __wrap___libc_start_main(
    int (*main_fn)(int, char **, char **), int argc, char **ubp_av,
    void (*init)(void), void (*fini)(void), void (*rtld_fini)(void),
    void *stack_end)
{
  if (!init)
    init = (void (*)(void))sj_csu_init;
  return sj_glibc_libc_start_main(
      main_fn, argc, ubp_av, init, fini, rtld_fini, stack_end);
}
#endif

/*
** Satisfy libstdc++ <ext/atomicity.h> locally with 0 (always use atomic
** refcount ops, identical to glibc <= 2.31) so static libstdc++.a never emits
** an R_X86_64_COPY relocation against __libc_single_threaded@GLIBC_2.32.
*/
#if defined(SJ_PART_SINGLE_THREADED)
SJ_HIDDEN char __libc_single_threaded = 0;
#endif

#if defined(SJ_PART_ARC4RANDOM)
SJ_HIDDEN void __wrap_arc4random_buf(void *buf, size_t n)
{
  unsigned char *p = (unsigned char *)buf;
  while (n > 0) {
    long r = syscall(SYS_getrandom, p, n, 0);
    if (r > 0) {
      p += (size_t)r;
      n -= (size_t)r;
      continue;
    }
    if (r < 0 && errno == EINTR)
      continue;
    break;
  }
  if (n > 0) {
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
      while (n > 0) {
        ssize_t r = read(fd, p, n);
        if (r > 0) {
          p += (size_t)r;
          n -= (size_t)r;
        } else if (r == 0 || errno != EINTR) {
          break;
        }
      }
      close(fd);
    }
  }
}

SJ_HIDDEN uint32_t __wrap_arc4random(void)
{
  uint32_t v = 0;
  __wrap_arc4random_buf(&v, sizeof(v));
  return v;
}
#endif

/* x86-64 LP64 _STAT_VER_LINUX == 1; struct stat == struct stat64 (144 bytes). */
#if defined(SJ_PART_STAT)
struct stat;
struct stat64;
extern int sj_glibc_xstat(int ver, const char *path, struct stat *buf);
extern int sj_glibc_fxstat(int ver, int fd, struct stat *buf);
extern int sj_glibc_lxstat(int ver, const char *path, struct stat *buf);
__asm__(".symver sj_glibc_xstat,__xstat@GLIBC_2.2.5");
__asm__(".symver sj_glibc_fxstat,__fxstat@GLIBC_2.2.5");
__asm__(".symver sj_glibc_lxstat,__lxstat@GLIBC_2.2.5");

SJ_HIDDEN int __wrap_stat(const char *path, struct stat *buf)
{
  return sj_glibc_xstat(1, path, buf);
}
SJ_HIDDEN int __wrap_stat64(const char *path, struct stat64 *buf)
{
  return sj_glibc_xstat(1, path, (struct stat *)buf);
}
SJ_HIDDEN int __wrap_fstat(int fd, struct stat *buf)
{
  return sj_glibc_fxstat(1, fd, buf);
}
SJ_HIDDEN int __wrap_fstat64(int fd, struct stat64 *buf)
{
  return sj_glibc_fxstat(1, fd, (struct stat *)buf);
}
SJ_HIDDEN int __wrap_lstat(const char *path, struct stat *buf)
{
  return sj_glibc_lxstat(1, path, buf);
}
SJ_HIDDEN int __wrap_lstat64(const char *path, struct stat64 *buf)
{
  return sj_glibc_lxstat(1, path, (struct stat *)buf);
}
#endif

#if defined(SJ_PART_FSTATAT)
struct stat;
struct stat64;
extern int sj_glibc_fxstatat(int ver, int dirfd, const char *path,
                             struct stat *buf, int flags);
__asm__(".symver sj_glibc_fxstatat,__fxstatat@GLIBC_2.4");

SJ_HIDDEN int __wrap_fstatat(int dirfd, const char *path, struct stat *buf,
                             int flags)
{
  return sj_glibc_fxstatat(1, dirfd, path, buf, flags);
}
SJ_HIDDEN int __wrap_fstatat64(int dirfd, const char *path, struct stat64 *buf,
                               int flags)
{
  return sj_glibc_fxstatat(1, dirfd, path, (struct stat *)buf, flags);
}
#endif

#if defined(SJ_PART_DL)
extern void *sj_glibc_dlopen(const char *file, int mode);
extern void *sj_glibc_dlsym(void *handle, const char *name);
extern int sj_glibc_dlclose(void *handle);
extern char *sj_glibc_dlerror(void);
extern int sj_glibc_dladdr(const void *addr, void *info);
__asm__(".symver sj_glibc_dlopen,dlopen@GLIBC_2.2.5");
__asm__(".symver sj_glibc_dlsym,dlsym@GLIBC_2.2.5");
__asm__(".symver sj_glibc_dlclose,dlclose@GLIBC_2.2.5");
__asm__(".symver sj_glibc_dlerror,dlerror@GLIBC_2.2.5");
__asm__(".symver sj_glibc_dladdr,dladdr@GLIBC_2.2.5");

SJ_HIDDEN void *__wrap_dlopen(const char *file, int mode)
{
  return sj_glibc_dlopen(file, mode);
}
SJ_HIDDEN void *__wrap_dlsym(void *handle, const char *name)
{
  return sj_glibc_dlsym(handle, name);
}
SJ_HIDDEN int __wrap_dlclose(void *handle)
{
  return sj_glibc_dlclose(handle);
}
SJ_HIDDEN char *__wrap_dlerror(void)
{
  return sj_glibc_dlerror();
}
SJ_HIDDEN int __wrap_dladdr(const void *addr, void *info)
{
  return sj_glibc_dladdr(addr, info);
}
#endif

#if defined(SJ_PART_PTHREAD)
extern int sj_glibc_pthread_create(pthread_t *t, const pthread_attr_t *a,
                                   void *(*fn)(void *), void *arg);
extern int sj_glibc_pthread_join(pthread_t t, void **res);
extern int sj_glibc_pthread_detach(pthread_t t);
extern int sj_glibc_pthread_once(pthread_once_t *o, void (*fn)(void));
extern int sj_glibc_pthread_key_create(pthread_key_t *k, void (*dtor)(void *));
extern int sj_glibc_pthread_key_delete(pthread_key_t k);
extern void *sj_glibc_pthread_getspecific(pthread_key_t k);
extern int sj_glibc_pthread_setspecific(pthread_key_t k, const void *v);
extern int sj_glibc_pthread_mutex_trylock(pthread_mutex_t *m);
extern int sj_glibc_pthread_mutex_timedlock(pthread_mutex_t *m,
                                            const struct timespec *ts);
extern int sj_glibc_pthread_mutexattr_init(pthread_mutexattr_t *a);
extern int sj_glibc_pthread_mutexattr_destroy(pthread_mutexattr_t *a);
extern int sj_glibc_pthread_mutexattr_settype(pthread_mutexattr_t *a, int kind);
extern int sj_glibc_pthread_sigmask(int how, const sigset_t *set,
                                    sigset_t *oldset);
extern int sj_glibc_pthread_kill(pthread_t t, int sig);

__asm__(".symver sj_glibc_pthread_create,pthread_create@GLIBC_2.2.5");
__asm__(".symver sj_glibc_pthread_join,pthread_join@GLIBC_2.2.5");
__asm__(".symver sj_glibc_pthread_detach,pthread_detach@GLIBC_2.2.5");
__asm__(".symver sj_glibc_pthread_once,pthread_once@GLIBC_2.2.5");
__asm__(".symver sj_glibc_pthread_key_create,pthread_key_create@GLIBC_2.2.5");
__asm__(".symver sj_glibc_pthread_key_delete,pthread_key_delete@GLIBC_2.2.5");
__asm__(".symver sj_glibc_pthread_getspecific,pthread_getspecific@GLIBC_2.2.5");
__asm__(".symver sj_glibc_pthread_setspecific,pthread_setspecific@GLIBC_2.2.5");
__asm__(".symver sj_glibc_pthread_mutex_trylock,pthread_mutex_trylock@GLIBC_2.2.5");
__asm__(".symver sj_glibc_pthread_mutex_timedlock,pthread_mutex_timedlock@GLIBC_2.2.5");
__asm__(".symver sj_glibc_pthread_mutexattr_init,pthread_mutexattr_init@GLIBC_2.2.5");
__asm__(".symver sj_glibc_pthread_mutexattr_destroy,pthread_mutexattr_destroy@GLIBC_2.2.5");
__asm__(".symver sj_glibc_pthread_mutexattr_settype,pthread_mutexattr_settype@GLIBC_2.2.5");
__asm__(".symver sj_glibc_pthread_sigmask,pthread_sigmask@GLIBC_2.2.5");
__asm__(".symver sj_glibc_pthread_kill,pthread_kill@GLIBC_2.2.5");

SJ_HIDDEN int __wrap_pthread_create(pthread_t *t, const pthread_attr_t *a,
                                    void *(*fn)(void *), void *arg)
{
  return sj_glibc_pthread_create(t, a, fn, arg);
}
SJ_HIDDEN int __wrap_pthread_join(pthread_t t, void **res)
{
  return sj_glibc_pthread_join(t, res);
}
SJ_HIDDEN int __wrap_pthread_detach(pthread_t t)
{
  return sj_glibc_pthread_detach(t);
}
SJ_HIDDEN int __wrap_pthread_once(pthread_once_t *o, void (*fn)(void))
{
  return sj_glibc_pthread_once(o, fn);
}
SJ_HIDDEN int __wrap_pthread_key_create(pthread_key_t *k, void (*dtor)(void *))
{
  return sj_glibc_pthread_key_create(k, dtor);
}
SJ_HIDDEN int __wrap_pthread_key_delete(pthread_key_t k)
{
  return sj_glibc_pthread_key_delete(k);
}
SJ_HIDDEN void *__wrap_pthread_getspecific(pthread_key_t k)
{
  return sj_glibc_pthread_getspecific(k);
}
SJ_HIDDEN int __wrap_pthread_setspecific(pthread_key_t k, const void *v)
{
  return sj_glibc_pthread_setspecific(k, v);
}
SJ_HIDDEN int __wrap_pthread_mutex_trylock(pthread_mutex_t *m)
{
  return sj_glibc_pthread_mutex_trylock(m);
}
SJ_HIDDEN int __wrap_pthread_mutex_timedlock(pthread_mutex_t *m,
                                             const struct timespec *ts)
{
  return sj_glibc_pthread_mutex_timedlock(m, ts);
}
SJ_HIDDEN int __wrap_pthread_mutexattr_init(pthread_mutexattr_t *a)
{
  return sj_glibc_pthread_mutexattr_init(a);
}
SJ_HIDDEN int __wrap_pthread_mutexattr_destroy(pthread_mutexattr_t *a)
{
  return sj_glibc_pthread_mutexattr_destroy(a);
}
SJ_HIDDEN int __wrap_pthread_mutexattr_settype(pthread_mutexattr_t *a, int kind)
{
  return sj_glibc_pthread_mutexattr_settype(a, kind);
}
SJ_HIDDEN int __wrap_pthread_sigmask(int how, const sigset_t *set,
                                     sigset_t *oldset)
{
  return sj_glibc_pthread_sigmask(how, set, oldset);
}
SJ_HIDDEN int __wrap_pthread_kill(pthread_t t, int sig)
{
  return sj_glibc_pthread_kill(t, sig);
}
#endif

#if defined(SJ_PART_PTHREAD_NP)
extern int sj_glibc_pthread_getname_np(pthread_t t, char *buf, size_t len);
extern int sj_glibc_pthread_setname_np(pthread_t t, const char *name);
__asm__(".symver sj_glibc_pthread_getname_np,pthread_getname_np@GLIBC_2.12");
__asm__(".symver sj_glibc_pthread_setname_np,pthread_setname_np@GLIBC_2.12");

SJ_HIDDEN int __wrap_pthread_getname_np(pthread_t t, char *buf, size_t len)
{
  return sj_glibc_pthread_getname_np(t, buf, len);
}
SJ_HIDDEN int __wrap_pthread_setname_np(pthread_t t, const char *name)
{
  return sj_glibc_pthread_setname_np(t, name);
}
#endif

#if defined(SJ_PART_FMOD)
extern double sj_glibc_fmod(double x, double y);
extern float sj_glibc_fmodf(float x, float y);
__asm__(".symver sj_glibc_fmod,fmod@GLIBC_2.2.5");
__asm__(".symver sj_glibc_fmodf,fmodf@GLIBC_2.2.5");

SJ_HIDDEN double __wrap_fmod(double x, double y) { return sj_glibc_fmod(x, y); }
SJ_HIDDEN float __wrap_fmodf(float x, float y) { return sj_glibc_fmodf(x, y); }
#endif

#if defined(SJ_PART_SQRTF)
extern float sj_glibc_sqrtf(float x);
__asm__(".symver sj_glibc_sqrtf,sqrtf@GLIBC_2.2.5");

SJ_HIDDEN float __wrap_sqrtf(float x) { return sj_glibc_sqrtf(x); }
#endif

#if defined(SJ_PART_MATH_EXTRA)
extern double sj_glibc_hypot(double x, double y);
extern float sj_glibc_hypotf(float x, float y);
extern float sj_glibc_acosf(float x);
extern float sj_glibc_asinf(float x);
extern float sj_glibc_atan2f(float y, float x);
extern float sj_glibc_coshf(float x);
extern float sj_glibc_sinhf(float x);
extern float sj_glibc_log10f(float x);
extern double sj_glibc_remainder(double x, double y);
extern float sj_glibc_remainderf(float x, float y);
__asm__(".symver sj_glibc_hypot,hypot@GLIBC_2.2.5");
__asm__(".symver sj_glibc_hypotf,hypotf@GLIBC_2.2.5");
__asm__(".symver sj_glibc_acosf,acosf@GLIBC_2.2.5");
__asm__(".symver sj_glibc_asinf,asinf@GLIBC_2.2.5");
__asm__(".symver sj_glibc_atan2f,atan2f@GLIBC_2.2.5");
__asm__(".symver sj_glibc_coshf,coshf@GLIBC_2.2.5");
__asm__(".symver sj_glibc_sinhf,sinhf@GLIBC_2.2.5");
__asm__(".symver sj_glibc_log10f,log10f@GLIBC_2.2.5");
__asm__(".symver sj_glibc_remainder,remainder@GLIBC_2.2.5");
__asm__(".symver sj_glibc_remainderf,remainderf@GLIBC_2.2.5");

SJ_HIDDEN double __wrap_hypot(double x, double y) { return sj_glibc_hypot(x, y); }
SJ_HIDDEN float __wrap_hypotf(float x, float y) { return sj_glibc_hypotf(x, y); }
SJ_HIDDEN float __wrap_acosf(float x) { return sj_glibc_acosf(x); }
SJ_HIDDEN float __wrap_asinf(float x) { return sj_glibc_asinf(x); }
SJ_HIDDEN float __wrap_atan2f(float y, float x) { return sj_glibc_atan2f(y, x); }
SJ_HIDDEN float __wrap_coshf(float x) { return sj_glibc_coshf(x); }
SJ_HIDDEN float __wrap_sinhf(float x) { return sj_glibc_sinhf(x); }
SJ_HIDDEN float __wrap_log10f(float x) { return sj_glibc_log10f(x); }
SJ_HIDDEN double __wrap_remainder(double x, double y) { return sj_glibc_remainder(x, y); }
SJ_HIDDEN float __wrap_remainderf(float x, float y) { return sj_glibc_remainderf(x, y); }
#endif

#if defined(SJ_PART_C23_STRTO)
extern long sj_glibc_strtol(const char *s, char **e, int b);
extern unsigned long sj_glibc_strtoul(const char *s, char **e, int b);
extern long long sj_glibc_strtoll(const char *s, char **e, int b);
extern unsigned long long sj_glibc_strtoull(const char *s, char **e, int b);
extern intmax_t sj_glibc_strtoimax(const char *s, char **e, int b);
extern uintmax_t sj_glibc_strtoumax(const char *s, char **e, int b);
__asm__(".symver sj_glibc_strtol,strtol@GLIBC_2.2.5");
__asm__(".symver sj_glibc_strtoul,strtoul@GLIBC_2.2.5");
__asm__(".symver sj_glibc_strtoll,strtoll@GLIBC_2.2.5");
__asm__(".symver sj_glibc_strtoull,strtoull@GLIBC_2.2.5");
__asm__(".symver sj_glibc_strtoimax,strtoimax@GLIBC_2.2.5");
__asm__(".symver sj_glibc_strtoumax,strtoumax@GLIBC_2.2.5");

SJ_HIDDEN long __wrap___isoc23_strtol(const char *s, char **e, int b)
{
  return sj_glibc_strtol(s, e, b);
}
SJ_HIDDEN unsigned long __wrap___isoc23_strtoul(const char *s, char **e, int b)
{
  return sj_glibc_strtoul(s, e, b);
}
SJ_HIDDEN long long __wrap___isoc23_strtoll(const char *s, char **e, int b)
{
  return sj_glibc_strtoll(s, e, b);
}
SJ_HIDDEN unsigned long long __wrap___isoc23_strtoull(const char *s, char **e,
                                                      int b)
{
  return sj_glibc_strtoull(s, e, b);
}
SJ_HIDDEN intmax_t __wrap___isoc23_strtoimax(const char *s, char **e, int b)
{
  return sj_glibc_strtoimax(s, e, b);
}
SJ_HIDDEN uintmax_t __wrap___isoc23_strtoumax(const char *s, char **e, int b)
{
  return sj_glibc_strtoumax(s, e, b);
}
#endif

#if defined(SJ_PART_C23_SCANF)
extern int sj_glibc_vfscanf(FILE *f, const char *fmt, va_list ap);
extern int sj_glibc_vsscanf(const char *s, const char *fmt, va_list ap);
extern int sj_glibc_vscanf(const char *fmt, va_list ap);
__asm__(".symver sj_glibc_vfscanf,__isoc99_vfscanf@GLIBC_2.7");
__asm__(".symver sj_glibc_vsscanf,__isoc99_vsscanf@GLIBC_2.7");
__asm__(".symver sj_glibc_vscanf,__isoc99_vscanf@GLIBC_2.7");

SJ_HIDDEN int __wrap___isoc23_vfscanf(FILE *f, const char *fmt, va_list ap)
{
  return sj_glibc_vfscanf(f, fmt, ap);
}
SJ_HIDDEN int __wrap___isoc23_vsscanf(const char *s, const char *fmt,
                                      va_list ap)
{
  return sj_glibc_vsscanf(s, fmt, ap);
}
SJ_HIDDEN int __wrap___isoc23_vscanf(const char *fmt, va_list ap)
{
  return sj_glibc_vscanf(fmt, ap);
}
SJ_HIDDEN int __wrap___isoc23_fscanf(FILE *f, const char *fmt, ...)
{
  va_list ap;
  int r;
  va_start(ap, fmt);
  r = sj_glibc_vfscanf(f, fmt, ap);
  va_end(ap);
  return r;
}
SJ_HIDDEN int __wrap___isoc23_sscanf(const char *s, const char *fmt, ...)
{
  va_list ap;
  int r;
  va_start(ap, fmt);
  r = sj_glibc_vsscanf(s, fmt, ap);
  va_end(ap);
  return r;
}
SJ_HIDDEN int __wrap___isoc23_scanf(const char *fmt, ...)
{
  va_list ap;
  int r;
  va_start(ap, fmt);
  r = sj_glibc_vscanf(fmt, ap);
  va_end(ap);
  return r;
}
#endif

#if defined(SJ_PART_MEMCMPEQ)
extern int sj_glibc_memcmp(const void *s1, const void *s2, size_t n);
__asm__(".symver sj_glibc_memcmp,memcmp@GLIBC_2.2.5");

SJ_HIDDEN int __wrap___memcmpeq(const void *s1, const void *s2, size_t n)
{
  return sj_glibc_memcmp(s1, s2, n);
}
#endif

#else
typedef int sj_glibc_compat_unused_t;
#endif
