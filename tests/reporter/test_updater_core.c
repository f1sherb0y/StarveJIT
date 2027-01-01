/*
** Standalone Cross-Platform C11 Unit Test Suite for StarveJIT Auto-Updater Track 1:
**   - dst/updater/sj_minisign.c   (SHA-512, BLAKE2b-512, RFC 8032 Ed25519, minisign 0.12)
**   - dst/updater/sj_archive_min.c (RFC 1951 DEFLATE, CRC-32, ZIP & GZIP/USTAR/PAX TAR)
**   - dst/updater/sj_updater.c     (Manifest crypto-first parser, atomic state, 2-strike
**                                   live-PID-aware boot core, Workshop instant stage & dormancy)
*/

#ifndef __USE_MINGW_ANSI_STDIO
#define __USE_MINGW_ANSI_STDIO 1
#endif

#if !defined(_WIN32)
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include "sj_archive_min.h"
#include "sj_minisign.h"
#include "sj_updater.h"
#include "sj_updater_keys.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dirent.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#endif

static int g_checks = 0;

#define T_ASSERT(cond)                                                          \
  do {                                                                          \
    g_checks++;                                                                 \
    if (!(cond)) {                                                              \
      fprintf(stderr, "[FAIL] %s:%d: assertion failed: %s\n",                   \
              __FILE__, __LINE__, #cond);                                       \
      exit(1);                                                                  \
    }                                                                           \
  } while (0)

/* --- Cross-Platform Test Helpers ----------------------------------------- */

static char g_self_exe[2048];

#ifdef SJ_TEST_FIXTURES
static void t_setenv(const char *k, const char *v)
{
#if defined(_WIN32)
  _putenv_s(k, v ? v : "");
#else
  if (v && v[0]) setenv(k, v, 1);
  else unsetenv(k);
#endif
}

static uint32_t t_getpid(void)
{
#if defined(_WIN32)
  return (uint32_t)GetCurrentProcessId();
#else
  return (uint32_t)getpid();
#endif
}

static void t_mkdir_p(const char *path)
{
  char tmp[2048];
  size_t len = strlen(path), i;
  T_ASSERT(len < sizeof(tmp));
  memcpy(tmp, path, len + 1u);
  for (i = 1u; i <= len; i++) {
    if (tmp[i] == '/' || tmp[i] == '\\' || tmp[i] == '\0') {
      char saved = tmp[i];
#if defined(_WIN32)
      if (i == 2u && tmp[1] == ':') continue;
      tmp[i] = '\0';
      if (tmp[0]) (void)CreateDirectoryA(tmp, NULL);
#else
      tmp[i] = '\0';
      if (tmp[0]) (void)mkdir(tmp, 0755);
#endif
      tmp[i] = saved;
    }
  }
}

static void t_rm_rf(const char *dir_path)
{
#if defined(_WIN32)
  char pat[2048];
  WIN32_FIND_DATAA fd;
  HANDLE hf;
  int np = snprintf(pat, sizeof(pat), "%s\\*", dir_path);
  if (np <= 0 || (size_t)np >= sizeof(pat)) return;
  hf = FindFirstFileA(pat, &fd);
  if (hf != INVALID_HANDLE_VALUE) {
    do {
      char child[2048];
      int nc;
      if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) continue;
      nc = snprintf(child, sizeof(child), "%s\\%s", dir_path, fd.cFileName);
      if (nc <= 0 || (size_t)nc >= sizeof(child)) continue;
      if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) t_rm_rf(child);
      else {
        SetFileAttributesA(child, FILE_ATTRIBUTE_NORMAL);
        DeleteFileA(child);
      }
    } while (FindNextFileA(hf, &fd));
    FindClose(hf);
  }
  RemoveDirectoryA(dir_path);
#else
  DIR *dp = opendir(dir_path);
  if (dp) {
    struct dirent *de;
    while ((de = readdir(dp)) != NULL) {
      char child[2048];
      struct stat st;
      int nc;
      if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
      nc = snprintf(child, sizeof(child), "%s/%s", dir_path, de->d_name);
      if (nc <= 0 || (size_t)nc >= sizeof(child)) continue;
      if (lstat(child, &st) == 0 && S_ISDIR(st.st_mode)) t_rm_rf(child);
      else unlink(child);
    }
    closedir(dp);
  }
  rmdir(dir_path);
#endif
}

static void t_make_tempdir(char *out, size_t cap, const char *tag)
{
#if defined(_WIN32)
  char base[MAX_PATH];
  DWORD n = GetTempPathA(sizeof(base), base);
  T_ASSERT(n > 0 && n < sizeof(base));
  int written = snprintf(out, cap, "%scodex_a_%s_%u_%u",
                         base, tag, (unsigned)GetCurrentProcessId(), (unsigned)GetTickCount());
  T_ASSERT(written > 0 && (size_t)written < cap);
  T_ASSERT(CreateDirectoryA(out, NULL) != 0);
#else
  int n = snprintf(out, cap, "/tmp/codex_a_%s_XXXXXX", tag);
  T_ASSERT(n > 0 && (size_t)n < cap && mkdtemp(out) != NULL);
#endif
}

static void t_prepare_bin(const char *bin)
{
  t_mkdir_p(bin);
#if defined(_WIN32)
  char dir[1536], reporter[1792];
  snprintf(dir, sizeof(dir), "%s/StarveJIT", bin);
  t_mkdir_p(dir);
  snprintf(reporter, sizeof(reporter), "%s/StarveJITReporter.exe", dir);
  T_ASSERT(CopyFileA(g_self_exe, reporter, TRUE));
#endif
}

static void t_write_bytes(const char *path, const void *data, size_t len)
{
  char parent[2048];
  const char *last = NULL, *p;
  FILE *fp;
  for (p = path; *p; p++) {
    if (*p == '/' || *p == '\\') last = p;
  }
  if (last) {
    size_t n = (size_t)(last - path);
    T_ASSERT(n < sizeof(parent));
    memcpy(parent, path, n);
    parent[n] = '\0';
    t_mkdir_p(parent);
  }
  fp = fopen(path, "wb");
  T_ASSERT(fp != NULL);
  if (len > 0) {
    T_ASSERT(fwrite(data, 1u, len, fp) == len);
  }
  T_ASSERT(fclose(fp) == 0);
}

static void t_write_repeated(const char *path, const char *unit, size_t count)
{
  size_t ulen = strlen(unit);
  size_t total = ulen * count;
  char *buf = (char *)malloc(total > 0 ? total : 1u);
  size_t i;
  T_ASSERT(buf != NULL);
  for (i = 0; i < count; i++) {
    memcpy(buf + i * ulen, unit, ulen);
  }
  t_write_bytes(path, buf, total);
  free(buf);
}

#endif

static uint8_t *t_read_optional_file(const char *path, size_t *out_len)
{
  FILE *fp = fopen(path, "rb");
  long sz;
  uint8_t *buf;
  *out_len = 0;
  if (!fp) return NULL;
  if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return NULL; }
  sz = ftell(fp);
  if (sz < 0 || fseek(fp, 0, SEEK_SET) != 0) { fclose(fp); return NULL; }
  buf = (uint8_t *)malloc((size_t)sz + 1u);
  T_ASSERT(buf != NULL);
  if (sz > 0) T_ASSERT(fread(buf, 1u, (size_t)sz, fp) == (size_t)sz);
  fclose(fp);
  buf[(size_t)sz] = '\0';
  *out_len = (size_t)sz;
  return buf;
}

#ifdef SJ_TEST_FIXTURES
static int t_file_exists(const char *path)
{
  FILE *fp = fopen(path, "rb");
  if (!fp) return 0;
  fclose(fp);
  return 1;
}

static double t_now_ms(void)
{
#if defined(_WIN32)
  LARGE_INTEGER f, c;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&c);
  return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
#else
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
#endif
}

#endif

static void t_hex_to_bytes(const char *hex, uint8_t *out, size_t out_len)
{
  size_t i;
  for (i = 0; i < out_len; i++) {
    unsigned hi = 0, lo = 0;
    unsigned char c0 = (unsigned char)hex[i * 2u];
    unsigned char c1 = (unsigned char)hex[i * 2u + 1u];
    hi = (c0 >= 'a') ? (unsigned)(c0 - 'a' + 10) : (c0 >= 'A' ? (unsigned)(c0 - 'A' + 10) : (unsigned)(c0 - '0'));
    lo = (c1 >= 'a') ? (unsigned)(c1 - 'a' + 10) : (c1 >= 'A' ? (unsigned)(c1 - 'A' + 10) : (unsigned)(c1 - '0'));
    out[i] = (uint8_t)((hi << 4) | lo);
  }
}

/* Minisign wire fixtures signed with ephemeral in-memory Ed25519 keys.
   Only public data is retained. The Linux test checks minisign interoperability. */

static const char k_test_prim_pub_full[] =
  "untrusted comment: public key\n"
  "RWTwy49pqRbe1B43WaoQh6a+8O7TDEGzB3rpnfQV+/VMxVlWsewAmI4u\n";

static const char k_test_prim_pub_b64[] =
  "RWTwy49pqRbe1B43WaoQh6a+8O7TDEGzB3rpnfQV+/VMxVlWsewAmI4u";

static const char k_test_spare_pub_b64[] =
  "RWTY3hywZ4gLjzNXyytnhlVGQPvFmKTxE6rUwhtK38RKRMXsKAlLTkpt";

static const char k_test_wrong_pub_b64[] =
  "RWRPKUyYyX+N4yl4CEJcXPM8DbyKo0gW9kBma2fxqX66lpNAqWWdpYq5";

static const char k_m133_json[] =
  "{\"schema\":1,\"game\":\"dst\",\"version\":\"1.3.3\",\"supported_builds\":[\"770015\",\"768999\",\"768736\"],"
  "\"win64\":{\"archive\":\"StarveJIT-v1.3.3-win64-dst.zip\",\"archive_size\":1024,"
  "\"archive_sha512\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\","
  "\"files\":{\"dbghelp.dll\":{\"size\":656,\"sha512\":\"0b1a518d6491a9ec9f27a646e77d12ab8062ce134c3712223da6ec0242b07f75cdafd57a2ab8583dedddcc0dcee86ec14f44bb631a118b5783552152478cfa0c\"},"
  "\"StarveJIT/StarveJITReporter.exe\":{\"size\":432,\"sha512\":\"fd0308d9370f5f1abfc6b00d0d0636a7b624bbb2c6ad286154a20bd7743b583823f5658f1c777ba7347584e3261c68f562e89224e9a4bf6036349a983a93525e\"}}},"
  "\"linux64\":{\"archive\":\"StarveJIT-v1.3.3-linux-x64-dst-server.tar.gz\",\"archive_size\":2048,"
  "\"archive_sha512\":\"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\","
  "\"files\":{\"libstarvejit_dst.so\":{\"size\":672,\"sha512\":\"61ce821df5f21419641cdef8bd80c5e84948f61b414558c4ea75568c2c8890b3fbe8c8cbea3b85bdad8007311beee1f65daf86848071ba636145f7bff7288d96\"},"
  "\"StarveJIT/starvejit-reporter\":{\"size\":456,\"sha512\":\"d5db12bec84773d4dec942587d20ea17c122c912ff54f6cea9951034f978eaaa222bc0330e2966db2e5c9933653ad86e718b5609a6c602e7a021f34433d6cb77\"}}}}";

static const char k_m133_prim_ED_sig[] =
  "untrusted comment: updater fixture\n"
  "RUTwy49pqRbe1KqNHPxNKrtF21kdpflRm+p766gbNxXWYGo95JIdN8f9JZLAlkyHOIyxRrSXIlnqZ6b3QSCNkG4RujyLH3r9Cg0=\n"
  "trusted comment: starvejit:dst:x64:1.3.3\n"
  "emM7hzYNdEKW8GfAR8YE2m5NHHWxDYYfjxQEnJekAXKSxOxotRBkokKfwZo18lphFIcn3l0OUdbZMeS5iifpDg==\n";

static const char k_m133_prim_Ed_sig[] =
  "untrusted comment: updater fixture\n"
  "RWTwy49pqRbe1Nt5f26YgVu59UFazcjTaaagEuJlezpqw3g+5fEErmMuJ01hIqLF5fSJod2h2kame1lA5k+0xlpVnz9pcvZyzQE=\n"
  "trusted comment: starvejit:dst:x64:1.3.3\n"
  "AE11+0Q3KoJ10X67Ymmti9uofUwYWae/YLs/nETCdK/ZHAq+/E8F7K5pR/bZ1wmOxopzdoWBE0Bqy/yx7x6ZBA==\n";

static const char k_m133_wrong_sig[] =
  "untrusted comment: updater fixture\n"
  "RURPKUyYyX+N44U5xLRJGnsnVXg+VVQ5se1l6TZjuleqh4JarcaeLNZ+RmEgrvvGvhRCThzGyH5/V/8RexctWL8S1ZzyZNANvQo=\n"
  "trusted comment: starvejit:dst:x64:1.3.3\n"
  "2wqy7/Ex2ToTJQUf5J2avoH5c0z4l4M6Mwx82C+U3CxdE4S7L29vMMOtIiW7+/GjA3baN2ek5NDHdv44oJrTCg==\n";

#ifdef SJ_TEST_FIXTURES
static const char k_m134_json[] =
  "{\"schema\":1,\"game\":\"dst\",\"version\":\"1.3.4\",\"supported_builds\":[\"770015\",\"768999\"],"
  "\"win64\":{\"archive\":\"StarveJIT-v1.3.4-win64-dst.zip\",\"archive_size\":1024,"
  "\"archive_sha512\":\"cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc\","
  "\"files\":{\"dbghelp.dll\":{\"size\":656,\"sha512\":\"15a0a623f7752a887f5109a8e1f20964f4ab6fcc0a9aee79203382bdd3d08da9b342ad1b1dc4ae174c0133e43043dd2393de6e18b5cfb13c44203623f030e114\"},"
  "\"StarveJIT/StarveJITReporter.exe\":{\"size\":432,\"sha512\":\"096171ff5ab24599def3a175b930340c7aad6fa7f1a3e58562c77b373cb8a488f11dbcd7fb601b84384837766d2c2d857df2534f83fdfd80dba46937407072d1\"}}},"
  "\"linux64\":{\"archive\":\"StarveJIT-v1.3.4-linux-x64-dst-server.tar.gz\",\"archive_size\":2048,"
  "\"archive_sha512\":\"dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd\","
  "\"files\":{\"libstarvejit_dst.so\":{\"size\":672,\"sha512\":\"f6995553b59ad59364032699d88df078c4905708f9d43e378a56b484ddbe720196a2e6067955b51d1bfd5773524bf5d5fa1f5d352a6ce97f32c74a12f85ceed5\"},"
  "\"StarveJIT/starvejit-reporter\":{\"size\":456,\"sha512\":\"cdd4e971b015078a1e9735c8e3e25afc7b81106dab6d9b2d3794131bee66881d0d0a56848005dd402256a7f4f33ade17c08a21cea571b9f1612a83d9e8fe2b49\"}}}}";

static const char k_m134_prim_ED_sig[] =
  "untrusted comment: updater fixture\n"
  "RUTwy49pqRbe1JrY+j9eE24nLJNXkC1bfafBdhttGOyU5PT+va43suDNJgL0ox4FIlkMO6Cln85qf4PGu23GdUCy/kveOovgiQo=\n"
  "trusted comment: starvejit:dst:x64:1.3.4\n"
  "SJCe+QZEF5I4iLDQ28D2IDdOhZUGrSEl6qb7InK9qwR0OAcrVJnHQa0VJScG/Vw87orVcQt26R/3si4N4HYmDg==\n";

static const char k_m134_spare_ED_sig[] =
  "untrusted comment: updater fixture\n"
  "RUTY3hywZ4gLj7bKnPWxjhfUJF2fRfy9g46FO98TjY0Q+yHBzk2fx7+M7eJCdq/XVYrOKOXDCnIf3TfjyQ6lhMwEd/RiEaVJ4gQ=\n"
  "trusted comment: starvejit:dst:x64:1.3.4\n"
  "a5M5MRaMgLXDaAvm3+AtLiCBvB9l353sWx7eL4jW5hZi4nF7r43zrmjg+4wPAjVe+fWnjvK1Sj0tzO/ro2scCg==\n";

static const char k_mbad_json[] =
  "{\"schema\":1,\"game\":\"dst\",\"version\":\"1.3.5\",\"supported_builds\":[\"770015\"],"
  "\"win64\":{\"archive\":\"StarveJIT-v1.3.5-win64-dst.zip\",\"archive_size\":100,"
  "\"archive_sha512\":\"eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee\","
  "\"files\":{\"../evil.dll\":{\"size\":10,\"sha512\":\"ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff\"}}}}";

static const char k_mbad_prim_ED_sig[] =
  "untrusted comment: updater fixture\n"
  "RUTwy49pqRbe1KYR3hc/0mq+6T4RijuNSXKcpIsO+bDsXwyhI/n20nUxa0DOn5G2hJ9KPD6m49asHEHUR1uDTjnFU3R1MIZaXg8=\n"
  "trusted comment: starvejit:dst:x64:1.3.5\n"
  "es6IcqbF4OOKIR08cURYm8/iPZiz45DdWVv/R0Kr717fSVhDOSa+KM3SOkQgMSTUFNkBQ/d4vxJRoYabZx0jBw==\n";

static const char k_mismatch[] =
  "untrusted comment: updater fixture\n"
  "RUTwy49pqRbe1KqNHPxNKrtF21kdpflRm+p766gbNxXWYGo95JIdN8f9JZLAlkyHOIyxRrSXIlnqZ6b3QSCNkG4RujyLH3r9Cg0=\n"
  "trusted comment: starvejit:dst:x64:1.3.4\n"
  "/tLCi8IGxF1oOmfYuWOaKZlKN3aKWT5dzvak9nCZvx6YAubrWycUJ/beYWDMCru/UjvoSW/OGpAq1aUoFqQ7DA==\n";

static const char k_trailing[] =
  "untrusted comment: updater fixture\n"
  "RUTwy49pqRbe1KqNHPxNKrtF21kdpflRm+p766gbNxXWYGo95JIdN8f9JZLAlkyHOIyxRrSXIlnqZ6b3QSCNkG4RujyLH3r9Cg0=\n"
  "trusted comment: starvejit:dst:x64:1.3.3 extra\n"
  "4YWMMIPXavBX4ZkRZ+IkoGH+vajapeRHccA8fTx90dIKVT/YIMeS/CxZPM3A1MJpsnr4XBwLVIDJOOqEdbXADg==\n";

static const char k_nonjson_spare[] =
  "untrusted comment: updater fixture\n"
  "RUTY3hywZ4gLjzdm4ee6JA+tFHnggGjhJzhScYrbBerr7clMSgA40R3wGhh/ZVZxtRzdBRwuSRoqEffz0YsyeRyTeplxyYPU5Ak=\n"
  "trusted comment: starvejit:dst:x64:1.3.3\n"
  "FhPp4NzUCaJsfDUae0e3WgBsXfKOhO3rbB6wTH3sUEXT/bK6CeRJgsnQ8X3IjBzqvty1CHKqQ3vR9k5SKErwBQ==\n";

#endif

/* --- 1. Crypto & Minisign Tests ------------------------------------------ */

static void test_sha512_and_blake2b(void)
{
  uint8_t dig[64], dig_inc[64];
  char hex[129];
  uint8_t buf[256];
  SjSha512Ctx ctx;
  size_t i;

  /* FIPS 180-4 SHA-512("") */
  sj_sha512(NULL, 0, dig);
  sj_sha512_to_hex(dig, hex);
  T_ASSERT(strcmp(hex,
    "cf83e1357eefb8bdf1542850d66d8007d620e4050b5715dc83f4a921d36ce9ce"
    "47d0d13c5d85f2b0ff8318d2877eec2f63b931bd47417a81a538327af927da3e") == 0);
  T_ASSERT(sj_sha512_hex_eq(dig, hex) == 1);
  T_ASSERT(sj_sha512_hex_eq(dig,
    "CF83E1357EEFB8BDF1542850D66D8007D620E4050B5715DC83F4A921D36CE9CE"
    "47D0D13C5D85F2B0FF8318D2877EEC2F63B931BD47417A81A538327AF927DA3E") == 1);
  T_ASSERT(sj_sha512_hex_eq(dig, "cf83e135") == 0);

  /* FIPS 180-4 SHA-512("abc") */
  sj_sha512("abc", 3u, dig);
  T_ASSERT(sj_sha512_hex_eq(dig,
    "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
    "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f") == 1);

  memset(buf, 'A', sizeof(buf));
  sj_sha512(buf, 111, dig);
  T_ASSERT(sj_sha512_hex_eq(dig,
    "ec9c8ac688af410e33264ba659dbc7bb652971831680ea2062576d394d298f58"
    "b3ccd9a1f39a3b40bc6c73609c976f71524efcd45abbf1a98b3f15dccf0b0b9f"));
  for (i = 110; i <= 129; ++i) {
    size_t split;
    sj_sha512(buf, i, dig);
    for (split = 0; split <= i; ++split) {
      sj_sha512_init(&ctx);
      sj_sha512_update(&ctx, buf, split);
      sj_sha512_update(&ctx, NULL, 0);
      sj_sha512_update(&ctx, buf + split, i - split);
      sj_sha512_final(&ctx, dig_inc);
      T_ASSERT(!memcmp(dig, dig_inc, sizeof(dig)));
    }
  }
  sj_sha512_init(&ctx);
  ctx.total_lo = UINT64_MAX - 127u;
  sj_sha512_update(&ctx, buf, sizeof(buf));
  T_ASSERT(ctx.total_lo == 128 && ctx.total_hi == 1);

  /* Padding boundary 112B & 128B + chunked incremental update */
  memset(buf, 'A', 112u);
  sj_sha512(buf, 112u, dig);
  T_ASSERT(sj_sha512_hex_eq(dig,
    "1a008b0480a4eb64d292db671d4f43f46fc57e077b72ad3ec0a3b0b63b320357"
    "a11418ea916038e9b659ccf39ae574ef8a8f683f1eff954788591c13022fcd81") == 1);

  memset(buf, 'B', 128u);
  sj_sha512(buf, 128u, dig);
  sj_sha512_init(&ctx);
  for (i = 0; i < 128u; i += 7u) {
    size_t n = (128u - i < 7u) ? (128u - i) : 7u;
    sj_sha512_update(&ctx, buf + i, n);
  }
  sj_sha512_final(&ctx, dig_inc);
  T_ASSERT(memcmp(dig, dig_inc, 64u) == 0);
  T_ASSERT(sj_sha512_hex_eq(dig,
    "12e363f5996a10b81d848c437ddc08a6d9bde2ff4596341a694de21b9df14578"
    "ba07cb7cdfbab1fdc54617ecfc6fccaa0203352e0faa39b38cca6c710b4e6779") == 1);

  /* RFC 7693 BLAKE2b-512: empty, "abc", exact 128B block, 129B two-block */
  sj_blake2b_512(NULL, 0, dig);
  T_ASSERT(sj_sha512_hex_eq(dig,
    "786a02f742015903c6c6fd852552d272912f4740e15847618a86e217f71f5419"
    "d25e1031afee585313896444934eb04b903a685b1448b755d56f701afe9be2ce") == 1);

  sj_blake2b_512("abc", 3u, dig);
  T_ASSERT(sj_sha512_hex_eq(dig,
    "ba80a53f981c4d0d6a2797b69f12f6e94c212f14685ac4b74b12bb6fdbffa2d1"
    "7d87c5392aab792dc252d5de4533cc9518d38aa8dbf1925ab92386edd4009923") == 1);

  for (i = 0; i < 129u; i++) buf[i] = (uint8_t)i;
  sj_blake2b_512(buf, 128u, dig);
  T_ASSERT(sj_sha512_hex_eq(dig,
    "2319e3789c47e2daa5fe807f61bec2a1a6537fa03f19ff32e87eecbfd64b7e0e"
    "8ccff439ac333b040f19b0c4ddd11a61e24ac1fe0f10a039806c5dcc0da3d115") == 1);

  sj_blake2b_512(buf, 129u, dig);
  T_ASSERT(sj_sha512_hex_eq(dig,
    "f59711d44a031d5f97a9413c065d1e614c417ede998590325f49bad2fd444d3e"
    "4418be19aec4e11449ac1a57207898bc57d76a1bcf3566292c20c683a5c4648f") == 1);
}

static void test_ed25519_rfc8032(void)
{
  uint8_t pk[32], sig[64], msg[2];

  /* RFC 8032 §7.1 Test 1 (empty message) */
  t_hex_to_bytes("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", pk, 32u);
  t_hex_to_bytes(
    "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
    "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b", sig, 64u);
  T_ASSERT(sj_ed25519_verify(pk, sig, NULL, 0) == 1);
  sig[0] ^= 0x01u;
  T_ASSERT(sj_ed25519_verify(pk, sig, NULL, 0) == 0);
  sig[0] ^= 0x01u;

  /* The scalar boundary itself and both sign choices for y = 0. */
  {
    uint8_t bad[64];
    memcpy(bad, sig, sizeof(bad));
    t_hex_to_bytes("edd3f55c1a631258d69cf7a2def9de1400000000000000000000000000000010",
                   bad + 32, 32);
    T_ASSERT(!sj_ed25519_verify(pk, bad, NULL, 0));
    memcpy(bad + 32, sig + 32, 32);
    memset(bad, 0, 32);
    T_ASSERT(!sj_ed25519_verify(pk, bad, NULL, 0));
    T_ASSERT(!sj_ed25519_verify(bad, sig, NULL, 0));
    bad[31] = 0x80;
    T_ASSERT(!sj_ed25519_verify(pk, bad, NULL, 0));
    T_ASSERT(!sj_ed25519_verify(bad, sig, NULL, 0));
  }

  /* Malleability rejection: S >= L (set sig[63] = 0x10 -> S > L) */
  sig[63] = 0x10u;
  T_ASSERT(sj_ed25519_verify(pk, sig, NULL, 0) == 0);

  /* RFC 8032 §7.1 Test 2 (1-byte 0x72) */
  t_hex_to_bytes("3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", pk, 32u);
  t_hex_to_bytes(
    "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
    "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00", sig, 64u);
  msg[0] = 0x72u;
  T_ASSERT(sj_ed25519_verify(pk, sig, msg, 1u) == 1);

  /* RFC 8032 §7.1 Test 3 (2-byte af 82) */
  t_hex_to_bytes("fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", pk, 32u);
  t_hex_to_bytes(
    "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac"
    "18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a", sig, 64u);
  msg[0] = 0xafu;
  msg[1] = 0x82u;
  T_ASSERT(sj_ed25519_verify(pk, sig, msg, 2u) == 1);

  /* Reject low-order identity key (0, 1) and non-canonical (-0, 1) */
  memset(pk, 0, sizeof(pk));
  memset(sig, 0, sizeof(sig));
  pk[0] = 1u;
  sig[0] = 1u;
  T_ASSERT(sj_ed25519_verify(pk, sig, msg, 2u) == 0);
  pk[31] = 0x80u; /* x = -0 */
  T_ASSERT(sj_ed25519_verify(pk, sig, msg, 2u) == 0);

  /* Reject non-canonical y >= 2^255 - 19 (y = p = 0x7fff...ffed) */
  memset(pk, 0xff, sizeof(pk));
  pk[0] = 0xedu;
  pk[31] = 0x7fu;
  T_ASSERT(sj_ed25519_verify(pk, sig, msg, 2u) == 0);
}

static void test_minisign_and_revocation(void)
{
  uint8_t kid1[8], pk1[32], kid2[8], pk2[32];
  size_t m133_len = strlen(k_m133_json);
  char *mut_json, *mut_sig;
  char *pos;

  /* Parse production public keys + 2-line .pub vs single-line Base64 */
  T_ASSERT(sj_minisign_parse_pubkey(SJ_UPDATER_PRIMARY_PUBKEY_B64, kid1, pk1) == 1);
  T_ASSERT(sj_minisign_parse_pubkey(SJ_UPDATER_SPARE_PUBKEY_B64, kid2, pk2) == 1);
  T_ASSERT(memcmp(kid1, kid2, 8u) != 0);

  T_ASSERT(sj_minisign_parse_pubkey(k_test_prim_pub_full, kid1, pk1) == 1);
  T_ASSERT(sj_minisign_parse_pubkey(k_test_prim_pub_b64, kid2, pk2) == 1);
  T_ASSERT(memcmp(kid1, kid2, 8u) == 0 && memcmp(pk1, pk2, 32u) == 0);
  T_ASSERT(sj_minisign_parse_pubkey("invalid_base64!!!", kid1, pk1) == 0);

  /* Verify BOTH default prehashed "ED" and legacy pure "Ed" (-l) signatures */
  T_ASSERT(sj_minisign_verify_with_key((const uint8_t *)k_m133_json, m133_len,
                                       k_m133_prim_ED_sig, k_test_prim_pub_full) == 1);
  T_ASSERT(sj_minisign_verify_with_key((const uint8_t *)k_m133_json, m133_len,
                                       k_m133_prim_Ed_sig, k_test_prim_pub_b64) == 1);

  /* CRLF .minisig compatibility */
  {
    char crlf_sig[1024];
    size_t si = 0, di = 0;
    for (; k_m133_prim_ED_sig[si]; si++) {
      if (k_m133_prim_ED_sig[si] == '\n') crlf_sig[di++] = '\r';
      crlf_sig[di++] = k_m133_prim_ED_sig[si];
    }
    crlf_sig[di] = '\0';
    T_ASSERT(sj_minisign_verify_with_key((const uint8_t *)k_m133_json, m133_len,
                                         crlf_sig, k_test_prim_pub_b64) == 1);
  }

  /* 1-bit flip in JSON payload -> SJ_VERIFY_ERR_BAD_SIGNATURE */
  mut_json = (char *)malloc(m133_len + 1u);
  T_ASSERT(mut_json != NULL);
  memcpy(mut_json, k_m133_json, m133_len + 1u);
  mut_json[15] ^= 0x01;
  T_ASSERT(sj_minisign_verify_dual((const uint8_t *)mut_json, m133_len,
                                   k_m133_prim_ED_sig, k_test_prim_pub_b64,
                                   k_test_spare_pub_b64, 0) == SJ_VERIFY_ERR_BAD_SIGNATURE);
  T_ASSERT(sj_minisign_verify_dual((const uint8_t *)mut_json, m133_len,
                                   k_m133_prim_Ed_sig, k_test_prim_pub_b64,
                                   k_test_spare_pub_b64, 0) == SJ_VERIFY_ERR_BAD_SIGNATURE);
  free(mut_json);

  /* 1-bit flip in trusted comment -> SJ_VERIFY_ERR_BAD_GLOBAL_SIG */
  mut_sig = (char *)malloc(strlen(k_m133_prim_ED_sig) + 1u);
  T_ASSERT(mut_sig != NULL);
  strcpy(mut_sig, k_m133_prim_ED_sig);
  pos = strstr(mut_sig, "1.3.3");
  T_ASSERT(pos != NULL);
  pos[2] = '9';
  T_ASSERT(sj_minisign_verify_dual((const uint8_t *)k_m133_json, m133_len,
                                   mut_sig, k_test_prim_pub_b64,
                                   k_test_spare_pub_b64, 0) == SJ_VERIFY_ERR_BAD_GLOBAL_SIG);
  free(mut_sig);

  /* Wrong key -> SJ_VERIFY_ERR_KEYID_MISMATCH */
  T_ASSERT(sj_minisign_verify_dual((const uint8_t *)k_m133_json, m133_len,
                                   k_m133_wrong_sig, k_test_prim_pub_b64,
                                   k_test_spare_pub_b64, 0) == SJ_VERIFY_ERR_KEYID_MISMATCH);
  T_ASSERT(sj_minisign_verify_with_key((const uint8_t *)k_m133_json, m133_len,
                                       k_m133_prim_ED_sig, k_test_wrong_pub_b64) == 0);

  {
    char text[1024];
    const char *alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char *line, *pad;
    snprintf(text, sizeof(text), "%s\n", k_test_prim_pub_full);
    T_ASSERT(!sj_minisign_parse_pubkey(text, kid1, pk1));
    snprintf(text, sizeof(text), "%s\n", k_m133_prim_ED_sig);
    T_ASSERT(!sj_minisign_verify_with_key((const uint8_t *)k_m133_json, m133_len, text, k_test_prim_pub_b64));
    strcpy(text, k_m133_prim_ED_sig);
    line = strchr(text, '\n') + 1;
    pad = strchr(line, '=');
    T_ASSERT(pad && pad[1] == '\n');
    pad[-1] = strchr(alphabet, pad[-1])[1];
    T_ASSERT(sj_minisign_verify_dual((const uint8_t *)k_m133_json, m133_len, text,
             k_test_prim_pub_b64, k_test_spare_pub_b64, 0) == SJ_VERIFY_ERR_SIG_FMT);
    strcpy(text, k_m133_prim_ED_sig);
    pad = strstr(text, "==");
    T_ASSERT(pad != NULL);
    pad[-1] = strchr(alphabet, pad[-1])[1];
    T_ASSERT(!sj_minisign_verify_with_key((const uint8_t *)k_m133_json, m133_len, text, k_test_prim_pub_b64));
    strcpy(text, k_m133_prim_ED_sig);
    line[3] = '=';
    T_ASSERT(!sj_minisign_verify_with_key((const uint8_t *)k_m133_json, m133_len, text, k_test_prim_pub_b64));
    strcpy(text, k_m133_prim_ED_sig);
    pad[1] = '\0';
    T_ASSERT(!sj_minisign_verify_with_key((const uint8_t *)k_m133_json, m133_len, text, k_test_prim_pub_b64));
    strcpy(text, k_m133_prim_ED_sig);
    *strstr(text, "\ntrusted comment: ") = '\r';
    T_ASSERT(!sj_minisign_verify_with_key((const uint8_t *)k_m133_json, m133_len, text, k_test_prim_pub_b64));
  }

#ifdef SJ_TEST_FIXTURES
  size_t m134_len = strlen(k_m134_json);
  int revoked = 0;
  SjUpdaterManifest mf;
  /* Cold-spare key rotation permanently revokes primary key */
  t_setenv("SJ_TEST_PRIMARY_PUB", k_test_prim_pub_b64);
  t_setenv("SJ_TEST_SPARE_PUB", k_test_spare_pub_b64);

  revoked = 0;
  T_ASSERT(sj_updater_verify_and_parse_manifest((const uint8_t *)k_m133_json, m133_len,
                                                k_m133_prim_ED_sig, &revoked, &mf) == 1);
  T_ASSERT(revoked == 0);
  T_ASSERT(mf.schema == 1 && strcmp(mf.version, "1.3.3") == 0 && mf.build_count == 3u);
  T_ASSERT(mf.win64.present == 1 && mf.win64.file_count == 2u);
  T_ASSERT(mf.linux64.present == 1 && mf.linux64.file_count == 2u);

  /* Valid manifest signed by cold-spare sets primary_revoked = 1 */
  T_ASSERT(sj_updater_verify_and_parse_manifest((const uint8_t *)k_m134_json, m134_len,
                                                k_m134_spare_ED_sig, &revoked, &mf) == 1);
  T_ASSERT(revoked == 1);
  T_ASSERT(strcmp(mf.version, "1.3.4") == 0);

  /* Once primary_revoked == 1, valid primary-signed manifests MUST be rejected! */
  T_ASSERT(sj_minisign_verify_dual((const uint8_t *)k_m134_json, m134_len,
                                   k_m134_prim_ED_sig, k_test_prim_pub_b64,
                                   k_test_spare_pub_b64, revoked) == SJ_VERIFY_ERR_PRIMARY_REVOKED);
  T_ASSERT(sj_updater_verify_and_parse_manifest((const uint8_t *)k_m134_json, m134_len,
                                                k_m134_prim_ED_sig, &revoked, &mf) == 0);
  /* Cold-spare continues to succeed */
  T_ASSERT(sj_updater_verify_and_parse_manifest((const uint8_t *)k_m134_json, m134_len,
                                                k_m134_spare_ED_sig, &revoked, &mf) == 1);

  /* Validly signed manifest with unsafe "../evil.dll" file path MUST be rejected */
  revoked = 0;
  T_ASSERT(sj_updater_verify_and_parse_manifest((const uint8_t *)k_mbad_json, strlen(k_mbad_json),
                                                k_mbad_prim_ED_sig, &revoked, &mf) == 0);

  T_ASSERT(!sj_updater_verify_and_parse_manifest((const uint8_t *)k_m133_json, m133_len,
                                                k_mismatch, &revoked, &mf));
  T_ASSERT(!sj_updater_verify_and_parse_manifest((const uint8_t *)k_m133_json, m133_len,
                                                k_trailing, &revoked, &mf));
  T_ASSERT(!sj_updater_verify_and_parse_manifest((const uint8_t *)"{", 1,
                                                k_nonjson_spare, &revoked, &mf));
  T_ASSERT(revoked == 1);

#if !defined(_WIN32)
  if (access("/usr/bin/minisign", X_OK) == 0) {
    char dir[128], path[256], sig_path[256];
    int status;
    pid_t child;
    t_make_tempdir(dir, sizeof(dir), "interop");
    snprintf(path, sizeof(path), "%s/manifest.json", dir);
    snprintf(sig_path, sizeof(sig_path), "%s/manifest.json.minisig", dir);
    t_write_bytes(path, k_m133_json, m133_len);
    t_write_bytes(sig_path, k_m133_prim_ED_sig, strlen(k_m133_prim_ED_sig));
    child = fork();
    T_ASSERT(child >= 0);
    if (child == 0) {
      execl("/usr/bin/minisign", "minisign", "-Vm", path, "-P", k_test_prim_pub_b64, "-q", (char *)NULL);
      _exit(127);
    }
    T_ASSERT(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    t_rm_rf(dir);
  }
#endif
#endif
}

/* --- 2. Archive Extractor & Adversarial Security Tests ------------------- */

typedef struct TestArchStats {
  size_t  entry_count;
  size_t  total_bytes;
  int     saw_dbghelp;
  int     saw_linux_so;
  uint8_t key_sha512[64];
} TestArchStats;

static int test_arch_cb(const char *rel_path, const uint8_t *data, size_t size, void *ud)
{
  TestArchStats *st = (TestArchStats *)ud;
  const char *stripped;
  T_ASSERT(sj_archive_path_is_safe(rel_path) == 1);
  st->entry_count++;
  st->total_bytes += size;

  stripped = sj_archive_strip_top_dir(rel_path);
  if (stripped && strcmp(stripped, "dbghelp.dll") == 0) {
    T_ASSERT(size > 100000u && data[0] == 'M' && data[1] == 'Z');
    st->saw_dbghelp = 1;
    sj_sha512(data, size, st->key_sha512);
  } else if (stripped && strcmp(stripped, "libstarvejit_dst.so") == 0) {
    T_ASSERT(size > 100000u && data[0] == 0x7fu && data[1] == 'E' && data[2] == 'L' && data[3] == 'F');
    st->saw_linux_so = 1;
    sj_sha512(data, size, st->key_sha512);
  }
  return 0;
}

static int test_never_called_cb(const char *rel_path, const uint8_t *data, size_t size, void *ud)
{
  (void)rel_path;
  (void)data;
  (void)size;
  *(int *)ud = 1;
  return 0;
}

static void put_le16(uint8_t *p, uint16_t v)
{
  p[0] = (uint8_t)(v & 0xffu);
  p[1] = (uint8_t)(v >> 8);
}

static void put_le32(uint8_t *p, uint32_t v)
{
  p[0] = (uint8_t)(v & 0xffu);
  p[1] = (uint8_t)((v >> 8) & 0xffu);
  p[2] = (uint8_t)((v >> 16) & 0xffu);
  p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static uint32_t test_crc32_calc(const uint8_t *data, size_t len)
{
  uint32_t crc = 0xffffffffu;
  size_t i;
  int b;
  for (i = 0; i < len; i++) {
    crc ^= data[i];
    for (b = 0; b < 8; b++) {
      crc = (crc & 1u) ? ((crc >> 1) ^ 0xedb88320u) : (crc >> 1);
    }
  }
  return crc ^ 0xffffffffu;
}

/* Build a minimal single-entry Stored ZIP in `out` */
static size_t build_single_zip(uint8_t *out,
                               const char *name,
                               const uint8_t *payload,
                               size_t payload_len,
                               uint16_t ver_made,
                               uint32_t ext_attr)
{
  size_t nlen = strlen(name);
  uint32_t crc = test_crc32_calc(payload, payload_len);
  size_t pos = 0, cd_off;

  /* Local File Header */
  memset(out, 0, 512u + payload_len);
  put_le32(out + 0, 0x04034b50u);
  put_le16(out + 4, 20u);
  put_le16(out + 8, 0u); /* Store */
  put_le32(out + 14, crc);
  put_le32(out + 18, (uint32_t)payload_len);
  put_le32(out + 22, (uint32_t)payload_len);
  put_le16(out + 26, (uint16_t)nlen);
  memcpy(out + 30, name, nlen);
  pos = 30u + nlen;
  if (payload_len > 0) {
    memcpy(out + pos, payload, payload_len);
    pos += payload_len;
  }

  /* Central Directory Header */
  cd_off = pos;
  put_le32(out + pos + 0, 0x02014b50u);
  put_le16(out + pos + 4, ver_made);
  put_le16(out + pos + 6, 20u);
  put_le16(out + pos + 10, 0u);
  put_le32(out + pos + 16, crc);
  put_le32(out + pos + 20, (uint32_t)payload_len);
  put_le32(out + pos + 24, (uint32_t)payload_len);
  put_le16(out + pos + 28, (uint16_t)nlen);
  put_le32(out + pos + 38, ext_attr);
  put_le32(out + pos + 42, 0u);
  memcpy(out + pos + 46, name, nlen);
  pos += 46u + nlen;

  /* EOCD */
  put_le32(out + pos + 0, 0x06054b50u);
  put_le16(out + pos + 8, 1u);
  put_le16(out + pos + 10, 1u);
  put_le32(out + pos + 12, (uint32_t)(46u + nlen));
  put_le32(out + pos + 16, (uint32_t)cd_off);
  pos += 22u;
  return pos;
}

static void checksum_header(uint8_t *hdr)
{
  unsigned sum = 0;
  memset(hdr + 148, ' ', 8u);
  for (size_t i = 0; i < 512; ++i) sum += hdr[i];
  snprintf((char *)hdr + 148, 8, "%06o", sum);
}

static size_t put_tar_entry(uint8_t *tar, const char *name, char type,
                            const void *data, size_t len)
{
  size_t padded = 512u + ((len + 511u) & ~(size_t)511u);
  T_ASSERT(strlen(name) < 100 && len <= 512);
  memset(tar, 0, padded);
  strcpy((char *)tar, name);
  snprintf((char *)tar + 100, 8, "%07o", 0644u);
  snprintf((char *)tar + 124, 12, "%011o", (unsigned)len);
  tar[156] = (uint8_t)type;
  memcpy(tar + 257, "ustar", 6u);
  checksum_header(tar);
  if (len) memcpy(tar + 512u, data, len);
  return padded;
}

static size_t wrap_gzip(uint8_t *out, const uint8_t *tar, size_t len, int extra)
{
  size_t pos = 10;
  memset(out, 0, pos);
  out[0] = 0x1fu; out[1] = 0x8bu; out[2] = 8;
  if (extra) {
    out[3] = 30;
    put_le16(out + pos, 4);
    pos += 2;
    memcpy(out + pos, "ab\0\0name\0note\0", 14);
    pos += 14;
    put_le16(out + pos, (uint16_t)test_crc32_calc(out, pos));
    pos += 2;
  }
  out[pos++] = 1;
  put_le16(out + pos, (uint16_t)len);
  put_le16(out + pos + 2u, (uint16_t)(len ^ 0xffffu));
  pos += 4;
  memcpy(out + pos, tar, len);
  pos += len;
  put_le32(out + pos, test_crc32_calc(tar, len));
  put_le32(out + pos + 4u, (uint32_t)len);
  return pos + 8;
}

static size_t build_single_targz(uint8_t *out, const char *name, char type,
                                 const uint8_t *data, size_t len)
{
  uint8_t tar[2048] = {0};
  size_t used = put_tar_entry(tar, name, type, data, len);
  return wrap_gzip(out, tar, used + 1024u, 0);
}

static int stop_entry(const char *name, const uint8_t *bytes, size_t n, void *ud)
{
  (void)name; (void)bytes; (void)n; (void)ud;
  return -7;
}

static void test_zip_headers(void)
{
  uint8_t arch[1024];
  const uint8_t data[] = "hello";
  const size_t cd = 30 + 1 + 5;
  int called = 0;
  size_t len = build_single_zip(arch, "f", data, 5, 20, 0);
  const unsigned fields[] = {4, 6, 8, 14, 18, 22, 26, 28, 30, cd+34, cd+42, cd+46};
  for (size_t i = 0; i < sizeof(fields)/sizeof(*fields); ++i) {
    arch[fields[i]] ^= 1;
    T_ASSERT(sj_zip_iterate(arch, len, test_never_called_cb, &called) < 0 && !called);
    arch[fields[i]] ^= 1;
  }
  arch[len - 6]--;
  T_ASSERT(sj_zip_iterate(arch, len, test_never_called_cb, &called) < 0);
  arch[len - 6]++;
  for (unsigned flag = 1; flag <= 0x8000; flag <<= 1) {
    if (flag == 0x800) continue;
    put_le16(arch + 6, (uint16_t)flag);
    put_le16(arch + cd + 8, (uint16_t)flag);
    T_ASSERT(sj_zip_iterate(arch, len, test_never_called_cb, &called) < 0 && !called);
  }
  /* Data descriptor with signature, LFH placeholders and exact CD values. */
  memmove(arch + cd + 16, arch + cd, len - cd);
  len += 16;
  put_le32(arch + len - 6, (uint32_t)cd + 16);
  put_le16(arch + 6, 8);
  put_le16(arch + cd + 16 + 8, 8);
  put_le32(arch + cd, 0x08074b50);
  memcpy(arch + cd + 4, arch + 14, 12);
  memset(arch + 14, 0, 12);
  T_ASSERT(sj_zip_iterate(arch, len, stop_entry, NULL) == -7);
  arch[18] = 1;
  T_ASSERT(sj_zip_iterate(arch, len, test_never_called_cb, &called) < 0 && !called);
  arch[18] = 0;
  arch[cd + 4] ^= 1;
  T_ASSERT(sj_zip_iterate(arch, len, test_never_called_cb, &called) < 0 && !called);

  len = build_single_zip(arch, "f/", NULL, 0, 20, 0x10);
  T_ASSERT(!sj_zip_iterate(arch, len, test_never_called_cb, &called) && !called);
  arch[30] = 'x';
  T_ASSERT(sj_zip_iterate(arch, len, test_never_called_cb, &called) < 0 && !called);

  for (size_t compressed = 2; compressed <= 3; ++compressed) {
    len = build_single_zip(arch, "f", (const uint8_t *)"\003\000\000", compressed, 20, 0);
    size_t start = 31 + compressed;
    put_le16(arch + 8, 8);
    put_le16(arch + start + 10, 8);
    put_le32(arch + 14, 0);
    put_le32(arch + start + 16, 0);
    put_le32(arch + 22, 0);
    put_le32(arch + start + 24, 0);
    if (compressed == 2) T_ASSERT(sj_zip_iterate(arch, len, stop_entry, NULL) == -7);
    else T_ASSERT(sj_zip_iterate(arch, len, test_never_called_cb, &called) < 0 && !called);
  }
}

static int check_tar_path(const char *path, const uint8_t *bytes, size_t n, void *ud)
{
  unsigned *count = (unsigned *)ud;
  T_ASSERT(!strcmp(path, *count == 0 ? "dir/new" : "dir/next"));
  T_ASSERT(n == 1 && *bytes == 'X');
  ++*count;
  return 0;
}

static void test_tar_headers(void)
{
  uint8_t tar[4096] = {0}, gz[8500];
  int called = 0;
  const char pax[] = "16 path=dir/new\n9 size=1\n";
  const char gnu[] = "dir/new";
  for (int kind = 0; kind < 2; ++kind) {
    unsigned count = 0;
    size_t off = kind ? put_tar_entry(tar, "././@LongLink", 'L', gnu, sizeof(gnu)) :
                        put_tar_entry(tar, "pax", 'x', pax, sizeof(pax) - 1);
    off += put_tar_entry(tar + off, "old", '0', "X", 1);
    if (!kind) {
      tar[1024 + 124 + 10] = '0'; /* PAX size overrides the header. */
      checksum_header(tar + 1024);
    }
    off += put_tar_entry(tar + off, "dir/next", '0', "X", 1);
    size_t len = wrap_gzip(gz, tar, off + 1024, 1);
    T_ASSERT(!sj_targz_iterate(gz, len, check_tar_path, &count) && count == 2);
    T_ASSERT(sj_targz_iterate(gz, len, stop_entry, NULL) == -7);
    size_t offsets[] = {3, 10, 26, len - 8, len - 1};
    for (size_t i = 0; i < sizeof(offsets)/sizeof(*offsets); ++i) {
      gz[offsets[i]] ^= 0x80;
      T_ASSERT(sj_targz_iterate(gz, len, test_never_called_cb, &called) < 0 && !called);
      gz[offsets[i]] ^= 0x80;
    }
    memcpy(gz + len, gz, len);
    T_ASSERT(sj_targz_iterate(gz, len * 2, test_never_called_cb, &called) < 0 && !called);
    T_ASSERT(sj_targz_iterate(gz, len + 1, test_never_called_cb, &called) < 0 && !called);
  }
  const struct { char type; const char *text; } bad[] = {
    {'g', "16 path=dir/new\n"}, {'g', "9 size=1\n"}, {'g', "123 key=value\n"},
    {'x', "0 path=f\n"}, {'x', "9 size=a\n"}, {'x', "11 path=..\n"},
    {'x', "14 linkpath=a\n"}, {'x', "18446744073709551616 path=f\n"},
    {'x', "9 size=1 "}, {'x', "9 size=1\n9 size=1\n"}, {'x', "8 =test\n"},
    {'L', "missing terminator"}, {'K', "link"}, {'3', ""}, {'4', ""}
  };
  for (size_t i = 0; i < sizeof(bad)/sizeof(*bad); ++i) {
    memset(tar, 0, sizeof(tar));
    size_t off = put_tar_entry(tar, "metadata", bad[i].type, bad[i].text, strlen(bad[i].text));
    off += put_tar_entry(tar + off, "file", '0', "X", 1);
    size_t len = wrap_gzip(gz, tar, off + 1024, 0);
    T_ASSERT(sj_targz_iterate(gz, len, test_never_called_cb, &called) < 0 && !called);
  }

  memset(tar, 0, sizeof(tar));
  size_t len = build_single_targz(gz, "meta", 'x', (const uint8_t *)pax, sizeof(pax) - 1);
  T_ASSERT(sj_targz_iterate(gz, len, test_never_called_cb, &called) < 0);
  put_tar_entry(tar, "file", '0', "X", 1);
  tar[0] ^= 1;
  len = wrap_gzip(gz, tar, 2048, 0);
  T_ASSERT(sj_targz_iterate(gz, len, test_never_called_cb, &called) < 0 && !called);
  for (const char *p = "-89"; *p; ++p) {
    tar[124] = (uint8_t)*p;
    checksum_header(tar);
    len = wrap_gzip(gz, tar, 2048, 0);
    T_ASSERT(sj_targz_iterate(gz, len, test_never_called_cb, &called) < 0 && !called);
  }
}

static void test_raw_blocks(void)
{
  static const struct {
    const char *stream;
    size_t len;
    int expected;
  } cases[] = {
    /* stored, LEN and NLEN */
    { "\x01\x03\x00\xfc\xff\x61\x62\x63", 8, 3 },
    /* fixed tree and overlapping copies */
    { "\x73\x74\x1c\xe1\x00\x00", 6, 257 },
    /* dynamic Huffman codes */
    { "\xed\xc7\x27\x01\x00\x20\x00\x00\xb0\x4a\xfc\x23\x39\xfd\x33\xd1"
      "\x01\xbd\xb9\xad\x7d\x6e\x88\x29\x97\xda\xfa\x98\xcb\xcc\xcc\xcc"
      "\xcc\xcc\xcc\xcc\xec\x7b\x0f", 39, 4200 },
    /* no distances, EOB only */
    { "\x05\xc0\x81\x08\x00\x00\x00\x00\x20\x7f\xeb\x03", 12, 0 },
    /* single distance symbol */
    { "\x05\xc0\x81\x08\x00\x00\x00\x00\x20\x7f\xeb\x07", 12, 0 },
    /* 19 distance lengths, one symbol */
    { "\x05\xd2\x81\x08\x00\x00\x00\x00\x20\x7f\xeb\xaf\xaa\xaa\xaa\x2a", 16, 0 },
    /* incorrect NLEN */
    { "\x01\x01\x00\x00\x00\x41", 6, -1 },
    /* reserved block type */
    { "\x07", 1, -1 },
    /* over-subscribed code lengths */
    { "\x05\x00\x92\x00", 4, -1 },
    /* incomplete code lengths */
    { "\x05\x00\x02\x00", 4, -1 },
    /* first code length cannot repeat */
    { "\x05\x00\x02\x24", 4, -1 },
    /* zero repeat crosses HLIT + HDIST */
    { "\x05\xc0\x81\x08\x00\x00\x00\x00\x20\x7f\x7f", 11, -1 },
    /* over-subscribed distances */
    { "\x05\xc2\x81\x08\x00\x00\x00\x00\x20\x7f\xeb\x7f", 12, -1 },
    /* reserved length 286 */
    { "\x1b\x03\x00", 3, -1 },
    /* reserved length 287 */
    { "\x1b\x07\x00", 3, -1 },
    /* reserved distance 30 */
    { "\x03\x3e\x00", 3, -1 },
    /* reserved distance 31 */
    { "\x03\x7e\x00", 3, -1 },
    /* distance before first output */
    { "\x03\x02\x00", 3, -1 },
  };
  for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
    const uint8_t *src = (const uint8_t *)cases[i].stream;
    size_t len = cases[i].len, written;
    uint8_t *buf;
    if (cases[i].expected < 0) {
      T_ASSERT(sj_inflate_raw(src, len, 8192, &buf, &written) < 0 && !buf && !written);
    } else {
      size_t expected = (size_t)cases[i].expected;
      T_ASSERT(!sj_inflate_raw(src, len, expected, &buf, &written));
      T_ASSERT(written == expected);
      if (expected == 257) T_ASSERT(buf[256] == 'A');
      if (expected == 4200) T_ASSERT(!memcmp(buf + 4186, "ABCD0123456789", 14));
      free(buf);
      if (expected)
        T_ASSERT(sj_inflate_raw(src, len, expected - 1, &buf, &written) < 0 && !buf);
      for (size_t n = 0; n < len; ++n)
        T_ASSERT(sj_inflate_raw(src, n, expected, &buf, &written) < 0 && !buf);
    }
  }
}

static void test_archives(void)
{
  uint8_t arch[4096];
  size_t alen;
  int called = 0;
  size_t zlen = 0, tlen = 0;
  uint8_t *zbuf, *tbuf;

  /* Path safety checks */
  T_ASSERT(sj_archive_path_is_safe("dbghelp.dll") == 1);
  T_ASSERT(sj_archive_path_is_safe("StarveJIT/StarveJITReporter.exe") == 1);
  T_ASSERT(sj_archive_path_is_safe("") == 0);
  T_ASSERT(sj_archive_path_is_safe("/etc/passwd") == 0);
  T_ASSERT(sj_archive_path_is_safe("\\Windows\\System32") == 0);
  T_ASSERT(sj_archive_path_is_safe("../evil.dll") == 0);
  T_ASSERT(sj_archive_path_is_safe("top/../../evil.dll") == 0);
  T_ASSERT(sj_archive_path_is_safe("top/./file") == 0);
  T_ASSERT(sj_archive_path_is_safe("C:evil.dll") == 0);
  T_ASSERT(sj_archive_path_is_safe("dir\\file.dll") == 0);
  T_ASSERT(sj_archive_path_is_safe("dir//file.dll") == 0);
  T_ASSERT(sj_archive_path_is_safe("dir/") == 0);
  T_ASSERT(!sj_archive_path_is_safe("dir/.. /x"));
  T_ASSERT(!sj_archive_path_is_safe("dir/a\x7f"));
  T_ASSERT(!sj_archive_path_is_safe("dir/\tfile"));
  T_ASSERT(strcmp(sj_archive_strip_top_dir("StarveJIT-v1.3.2/dbghelp.dll"), "dbghelp.dll") == 0);
  T_ASSERT(sj_archive_strip_top_dir("dbghelp.dll") == NULL);
  T_ASSERT(sj_archive_strip_top_dir("StarveJIT-v1.3.2/") == NULL);

  /* Valid synthetic ZIP & TAR.GZ */
  {
    TestArchStats st;
    memset(&st, 0, sizeof(st));
    alen = build_single_zip(arch, "top/hello.txt", (const uint8_t *)"hello", 5u, 0x0314u, 0x81a40000u);
    T_ASSERT(sj_zip_iterate(arch, alen, test_arch_cb, &st) == 0);
    T_ASSERT(st.entry_count == 1u && st.total_bytes == 5u);

    /* Corrupt 1 payload byte -> CRC-32 failure */
    arch[30u + 13u] ^= 0xffu;
    called = 0;
    T_ASSERT(sj_zip_iterate(arch, alen, test_never_called_cb, &called) < 0);
    T_ASSERT(called == 0);
  }

  /* Adversarial ZIP-slip ("../evil.dll", "a/../../evil") and UNIX symlink (0xA000) */
  called = 0;
  alen = build_single_zip(arch, "../evil.dll", (const uint8_t *)"x", 1u, 20u, 0);
  T_ASSERT(sj_zip_iterate(arch, alen, test_never_called_cb, &called) < 0 && called == 0);

  alen = build_single_zip(arch, "a/../../evil.dll", (const uint8_t *)"x", 1u, 20u, 0);
  T_ASSERT(sj_zip_iterate(arch, alen, test_never_called_cb, &called) < 0 && called == 0);

  alen = build_single_zip(arch, "top/link", (const uint8_t *)"/etc/passwd", 11u, 0x0314u, 0xa1ff0000u);
  T_ASSERT(sj_zip_iterate(arch, alen, test_never_called_cb, &called) < 0 && called == 0);

  /* Valid & adversarial TAR.GZ: zip-slip + symlink ('2') + hardlink ('1') + FIFO ('6') */
  {
    TestArchStats st;
    uint8_t *inf_buf = NULL;
    size_t inf_len = 0;
    /* Fixed Huffman DEFLATE stream for "AAAA" (literal 'A' + len=3,dist=1 + EOB) */
    static const uint8_t k_deflate_fixed_empty[] = { 0x03u, 0x00u };
    T_ASSERT(sj_inflate_raw(k_deflate_fixed_empty, sizeof(k_deflate_fixed_empty),
                            16u, &inf_buf, &inf_len) == 0);
    T_ASSERT(inf_buf != NULL && inf_len == 0);
    free(inf_buf);

    memset(&st, 0, sizeof(st));
    alen = build_single_targz(arch, "top/readme.txt", '0', (const uint8_t *)"ok!", 3u);
    T_ASSERT(sj_targz_iterate(arch, alen, test_arch_cb, &st) == 0);
    T_ASSERT(st.entry_count == 1u && st.total_bytes == 3u);

    /* max_out_len cap enforcement on sj_inflate_raw */
    T_ASSERT(sj_inflate_raw(arch + 10u, alen - 18u, 100u, &inf_buf, &inf_len) < 0);
    T_ASSERT(inf_buf == NULL);
  }

  called = 0;
  alen = build_single_targz(arch, "../evil.so", '0', (const uint8_t *)"x", 1u);
  T_ASSERT(sj_targz_iterate(arch, alen, test_never_called_cb, &called) < 0 && called == 0);

  alen = build_single_targz(arch, "top/evil_symlink", '2', NULL, 0);
  T_ASSERT(sj_targz_iterate(arch, alen, test_never_called_cb, &called) < 0 && called == 0);

  alen = build_single_targz(arch, "top/evil_hardlink", '1', NULL, 0);
  T_ASSERT(sj_targz_iterate(arch, alen, test_never_called_cb, &called) < 0 && called == 0);

  alen = build_single_targz(arch, "top/evil_fifo", '6', NULL, 0);
  T_ASSERT(sj_targz_iterate(arch, alen, test_never_called_cb, &called) < 0 && called == 0);

  /* Real release archives in dist/release/v1.3.2/ */
  zbuf = t_read_optional_file("dist/release/v1.3.2/StarveJIT-v1.3.2-win64-dst.zip", &zlen);
  if (zbuf) {
    TestArchStats st;
    memset(&st, 0, sizeof(st));
    T_ASSERT(sj_zip_iterate(zbuf, zlen, test_arch_cb, &st) == 0);
    T_ASSERT(st.entry_count == 13u && st.saw_dbghelp == 1);
    if (st.total_bytes == 4717342u) {
      T_ASSERT(sj_sha512_hex_eq(st.key_sha512,
        "1bd7695382ac085a1124bbe7507b3d7d84c4a5a590fca283287bbb9ef785bee1"
        "28d9d00f073589c5291150f2910868d96acaf5d7b40b84e24eef465629dee99e") == 1);
    }
    free(zbuf);
  }

  tbuf = t_read_optional_file("dist/release/v1.3.2/StarveJIT-v1.3.2-linux-x64-dst-server.tar.gz", &tlen);
  if (tbuf) {
    TestArchStats st;
    memset(&st, 0, sizeof(st));
    T_ASSERT(sj_targz_iterate(tbuf, tlen, test_arch_cb, &st) == 0);
    T_ASSERT(st.entry_count == 9u && st.saw_linux_so == 1);
    if (st.total_bytes == 4415644u) {
      T_ASSERT(sj_sha512_hex_eq(st.key_sha512,
        "27a3f795bb0ad713d275bb4fe25cfa1651372509935a5c4908e5648b6b0835ee"
        "e571d9d6218b915bd66d97687b346b6317c1f314d5fdddefdfda6de0bedf5874") == 1);
    }
    free(tbuf);
  }
}

#ifdef SJ_TEST_FIXTURES
/* --- 3. Live Sleeper Child Helper (Concurrent Master + Caves PID Test) --- */

typedef struct LiveChild {
#if defined(_WIN32)
  HANDLE   hProc;
#endif
  uint32_t pid;
} LiveChild;

static LiveChild t_spawn_live_child(void)
{
  LiveChild lc;
  memset(&lc, 0, sizeof(lc));
#if defined(_WIN32)
  {
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    char cmd[2300];
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    snprintf(cmd, sizeof(cmd), "\"%s\" --sleep-child", g_self_exe);
    T_ASSERT(CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi) != 0);
    CloseHandle(pi.hThread);
    lc.hProc = pi.hProcess;
    lc.pid = (uint32_t)pi.dwProcessId;
  }
#else
  {
    pid_t pid = fork();
    T_ASSERT(pid >= 0);
    if (pid == 0) {
      sleep(30);
      _exit(0);
    }
    lc.pid = (uint32_t)pid;
  }
#endif
  T_ASSERT(lc.pid != 0 && lc.pid != t_getpid());
  return lc;
}

static void t_kill_and_reap_child(LiveChild *lc)
{
#if defined(_WIN32)
  if (lc->hProc) {
    TerminateProcess(lc->hProc, 0);
    WaitForSingleObject(lc->hProc, 5000);
    CloseHandle(lc->hProc);
    lc->hProc = NULL;
  }
#else
  if (lc->pid > 0) {
    int status = 0;
    kill((pid_t)lc->pid, SIGKILL);
    (void)waitpid((pid_t)lc->pid, &status, 0);
  }
#endif
}

/* --- 4. SemVer, State, Workshop Staging, 2-Strike & Dormancy Tests ------- */

static void populate_workshop_files(const char *ws_dir, const char *ver_tag, int corrupt)
{
  char p[2048];
  if (strcmp(ver_tag, "1.3.3") == 0) {
    snprintf(p, sizeof(p), "%s/manifest.json", ws_dir);
    t_write_bytes(p, k_m133_json, strlen(k_m133_json));
    snprintf(p, sizeof(p), "%s/manifest.json.minisig", ws_dir);
    t_write_bytes(p, k_m133_prim_ED_sig, strlen(k_m133_prim_ED_sig));

    snprintf(p, sizeof(p), "%s/bin64/dbghelp.dll", ws_dir);
    t_write_repeated(p, "MZ_FAKE_STARVEJIT_WIN64_1_3_3_DLL_PAYLOAD", 16u);
    snprintf(p, sizeof(p), "%s/bin64/StarveJIT/StarveJITReporter.exe", ws_dir);
    t_write_repeated(p, "MZ_FAKE_STARVEJIT_REPORTER_1_3_3_EXE", 12u);

    snprintf(p, sizeof(p), "%s/linux64/libstarvejit_dst.so", ws_dir);
    t_write_repeated(p, "\x7f" "ELF_FAKE_STARVEJIT_LINUX_1_3_3_SO_PAYLOAD", 16u);
    snprintf(p, sizeof(p), "%s/linux64/StarveJIT/starvejit-reporter", ws_dir);
    t_write_repeated(p, "\x7f" "ELF_FAKE_STARVEJIT_REPORTER_1_3_3_BIN", 12u);
  } else {
    snprintf(p, sizeof(p), "%s/manifest.json", ws_dir);
    t_write_bytes(p, k_m134_json, strlen(k_m134_json));
    snprintf(p, sizeof(p), "%s/manifest.json.minisig", ws_dir);
    t_write_bytes(p, k_m134_prim_ED_sig, strlen(k_m134_prim_ED_sig));

    snprintf(p, sizeof(p), "%s/bin64/dbghelp.dll", ws_dir);
    if (corrupt) t_write_bytes(p, "HALF_WRITTEN_STEAM_DOWNLOAD", 27u);
    else t_write_repeated(p, "MZ_FAKE_STARVEJIT_WIN64_1_3_4_DLL_PAYLOAD", 16u);
    snprintf(p, sizeof(p), "%s/bin64/StarveJIT/StarveJITReporter.exe", ws_dir);
    t_write_repeated(p, "MZ_FAKE_STARVEJIT_REPORTER_1_3_4_EXE", 12u);

    snprintf(p, sizeof(p), "%s/linux64/libstarvejit_dst.so", ws_dir);
    if (corrupt) t_write_bytes(p, "HALF_WRITTEN_STEAM_DOWNLOAD", 27u);
    else t_write_repeated(p, "\x7f" "ELF_FAKE_STARVEJIT_LINUX_1_3_4_SO_PAYLOAD", 16u);
    snprintf(p, sizeof(p), "%s/linux64/StarveJIT/starvejit-reporter", ws_dir);
    t_write_repeated(p, "\x7f" "ELF_FAKE_STARVEJIT_REPORTER_1_3_4_BIN", 12u);
  }
}

static void test_boot_rotation(void)
{
  char root[256], ws[512], bin[512], state[768], sig[768], path[1024], version[32];
  SjUpdaterState st;
  t_make_tempdir(root, sizeof(root), "rotate");
  snprintf(ws, sizeof(ws), "%s/3853257361", root);
  snprintf(bin, sizeof(bin), "%s/linux64", root);
  snprintf(state, sizeof(state), "%s/StarveJIT/updater.state", bin);
  snprintf(sig, sizeof(sig), "%s/manifest.json.minisig", ws);
  t_prepare_bin(bin);
  populate_workshop_files(ws, "1.3.3", 0);

  /* A busy staging lock prevents publication but never blocks boot state. */
  snprintf(path, sizeof(path), "%s/StarveJIT", bin);
  intptr_t lock = sj_updater_try_lock_utf8(path);
  T_ASSERT(lock != -1 && sj_updater_try_lock_utf8(path) == -1);
  T_ASSERT(sj_updater_boot_select_utf8(bin, "1.3.2", 0, t_getpid(), root, NULL, NULL,
                                      path, sizeof(path), version, sizeof(version)) == SJ_BOOT_USE_SELF);
  T_ASSERT(sj_updater_state_load_utf8(state, &st) && st.pending_server_pid == t_getpid());
  sj_updater_mark_clean_close_utf8(bin, version, 0, t_getpid());
  sj_updater_unlock(lock);
  T_ASSERT(sj_updater_state_load_utf8(state, &st) && !st.pending_server_pid);

  T_ASSERT(sj_updater_boot_select_utf8(bin, "1.3.2", 0, t_getpid(), root, NULL, NULL,
                                      path, sizeof(path), version, sizeof(version)) == SJ_BOOT_USE_CHAINED);
  sj_updater_mark_boot_healthy_utf8(bin, version, 0, t_getpid());
  populate_workshop_files(ws, "1.3.4", 1);
  /* A partial signature is never a rotation, even with a valid C-string prefix. */
  t_write_bytes(sig, k_m134_spare_ED_sig, sizeof(k_m134_spare_ED_sig));
  T_ASSERT(sj_updater_boot_select_utf8(bin, "1.3.2", 0, t_getpid(), root, NULL, NULL,
                                      path, sizeof(path), version, sizeof(version)) == SJ_BOOT_USE_CHAINED);
  T_ASSERT(!strcmp(version, "1.3.3"));
  T_ASSERT(sj_updater_state_load_utf8(state, &st) && !st.primary_revoked);
  sj_updater_mark_clean_close_utf8(bin, version, 0, t_getpid());

  t_write_bytes(sig, k_m134_spare_ED_sig, strlen(k_m134_spare_ED_sig));
  T_ASSERT(sj_updater_boot_select_utf8(bin, "1.3.2", 0, t_getpid(), root, NULL, NULL,
                                      path, sizeof(path), version, sizeof(version)) == SJ_BOOT_USE_SELF);
  T_ASSERT(sj_updater_state_load_utf8(state, &st) && st.primary_revoked);
  T_ASSERT(!st.strikes_server && !st.rejected_server[0]);
  st.primary_revoked = 0;
  T_ASSERT(sj_updater_state_save_utf8(state, &st));
  T_ASSERT(sj_updater_state_load_utf8(state, &st) && st.primary_revoked);
  populate_workshop_files(ws, "1.3.4", 0);
  T_ASSERT(sj_updater_boot_select_utf8(bin, "1.3.2", 0, t_getpid(), root, NULL, NULL,
                                      path, sizeof(path), version, sizeof(version)) == SJ_BOOT_USE_SELF);
  t_write_bytes(sig, k_m134_spare_ED_sig, strlen(k_m134_spare_ED_sig));
  T_ASSERT(sj_updater_boot_select_utf8(bin, "1.3.2", 0, t_getpid(), root, NULL, NULL,
                                      path, sizeof(path), version, sizeof(version)) == SJ_BOOT_USE_CHAINED);
  sj_updater_mark_boot_healthy_utf8(bin, version, 0, t_getpid());
  T_ASSERT(sj_updater_state_load_utf8(state, &st) && st.primary_revoked && !st.pending_server_pid);

  T_ASSERT(!sj_updater_commit_root_utf8(state, "1.3.4", 0, 0));
  T_ASSERT(sj_updater_state_load_utf8(state, &st) && st.primary_revoked && !st.active_version[0]);

  /* Preserve an unreadable/corrupt state instead of resetting it to defaults. */
  const char corrupt[] = "primary_revoked=1\ninvalid\n";
  t_write_bytes(state, corrupt, sizeof(corrupt) - 1);
  T_ASSERT(!sj_updater_state_load_utf8(state, &st));
  T_ASSERT(!sj_updater_state_save_utf8(state, &st));
  T_ASSERT(sj_updater_boot_select_utf8(bin, "1.3.2", 0, t_getpid(), root, NULL, NULL,
                                      path, sizeof(path), version, sizeof(version)) == SJ_BOOT_USE_SELF);
  size_t len;
  uint8_t *raw = t_read_optional_file(state, &len);
  T_ASSERT(raw && len == sizeof(corrupt) - 1 && !memcmp(raw, corrupt, len));
  free(raw);
  t_rm_rf(root);
}

#ifndef _WIN32
static void test_concurrent_state(void)
{
  char root[256], sj[512], state[768];
  int start[2], done[2], status;
  char signal_byte = 1;
  SjUpdaterState st = {0};
  t_make_tempdir(root, sizeof(root), "concurrent");
  snprintf(sj, sizeof(sj), "%s/StarveJIT", root);
  snprintf(state, sizeof(state), "%s/updater.state", sj);
  t_setenv("STARVEJIT_AUTO_UPDATE", "0");
  T_ASSERT(pipe(start) == 0 && pipe(done) == 0);
  pid_t child = fork();
  T_ASSERT(child >= 0);
  if (!child) {
    close(start[1]);
    close(done[0]);
    for (int i = 1; i <= 32; ++i) {
      if (read(start[0], &signal_byte, 1) != 1) _exit(2);
      if (sj_updater_boot_select_utf8(root, "1.3.2", 0, t_getpid(), NULL, NULL, NULL,
                                      NULL, 0, NULL, 0) != SJ_BOOT_USE_SELF) _exit(3);
      if (write(done[1], &signal_byte, 1) != 1 || read(start[0], &signal_byte, 1) != 1) _exit(4);
      sj_updater_mark_clean_close_utf8(root, "1.3.2", 0, t_getpid());
      if (write(done[1], &signal_byte, 1) != 1) _exit(5);
    }
    _exit(0);
  }
  close(start[0]);
  close(done[1]);
  for (int i = 1; i <= 32; ++i) {
    SjUpdaterState changes = {0};
    T_ASSERT(write(start[1], &signal_byte, 1) == 1);
    T_ASSERT(sj_updater_boot_select_utf8(root, "1.3.2", 1, t_getpid(), NULL, NULL, NULL,
                                        NULL, 0, NULL, 0) == SJ_BOOT_USE_SELF);
    T_ASSERT(read(done[0], &signal_byte, 1) == 1);
    T_ASSERT(sj_updater_state_load_utf8(state, &st));
    T_ASSERT(st.pending_client_pid == t_getpid() && st.pending_server_pid == (uint32_t)child);
    changes.last_remote_check_sec = (uint64_t)i;
    changes.primary_revoked = i == 1;
    strcpy(changes.active_version, "1.4.0");
    strcpy(changes.rejected_server, "1.2.0");
    T_ASSERT(write(start[1], &signal_byte, 1) == 1);
    T_ASSERT(sj_updater_worker_state_utf8(state, &st, &changes));
    sj_updater_mark_boot_healthy_utf8(root, "1.3.2", 1, t_getpid());
    T_ASSERT(read(done[0], &signal_byte, 1) == 1);
    T_ASSERT(sj_updater_state_load_utf8(state, &st));
    T_ASSERT(!st.pending_client_pid && !st.pending_server_pid && st.primary_revoked);
    T_ASSERT(st.last_remote_check_sec == (uint64_t)i && !strcmp(st.active_version, "1.4.0"));
    T_ASSERT(!strcmp(st.rejected_server, "1.2.0") && !st.rejected_client[0]);
  }
  close(start[1]);
  close(done[0]);
  T_ASSERT(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
  t_setenv("STARVEJIT_AUTO_UPDATE", NULL);
  t_rm_rf(root);
}
#endif

static void test_boot_staging_strikes_and_dormancy(void)
{
  char root[512], steamapps[640], bin_dir[768], sj_dir[896], state_path[1024], ws_dir[896];
  char eng_path[2048], sel_ver[64];
  SjUpdaterState st;
  SjBootAction act;
  LiveChild master_proc, dead_proc1, dead_proc2;
  double t0, elapsed_ms;

  /* SemVer strict validation & comparison */
  T_ASSERT(sj_semver_is_valid("1.3.2") == 1);
  T_ASSERT(sj_semver_is_valid("0.0.0") == 1);
  T_ASSERT(sj_semver_is_valid("v1.3.2") == 0);
  T_ASSERT(sj_semver_is_valid("01.3.2") == 0);
  T_ASSERT(sj_semver_is_valid("1.3") == 0);
  T_ASSERT(sj_semver_is_valid("1.3.2.0") == 0);
  T_ASSERT(sj_semver_is_valid("1.3.2-rc1") == 0);
  T_ASSERT(sj_semver_cmp("1.3.2", "1.3.3") < 0);
  T_ASSERT(sj_semver_cmp("1.3.10", "1.3.3") > 0);
  T_ASSERT(sj_semver_cmp("1.3.2", "1.3.2") == 0);

  t_make_tempdir(root, sizeof(root), "boot");
  snprintf(steamapps, sizeof(steamapps), "%s/steamapps", root);
  snprintf(bin_dir, sizeof(bin_dir), "%s/common/Don't Starve Together/bin64", steamapps);
  snprintf(sj_dir, sizeof(sj_dir), "%s/StarveJIT", bin_dir);
  snprintf(state_path, sizeof(state_path), "%s/updater.state", sj_dir);
  snprintf(ws_dir, sizeof(ws_dir), "%s/workshop/content/322330/3853257361", steamapps);
  t_prepare_bin(bin_dir);

  /* State file atomic round-trip */
  sj_updater_state_init(&st);
  st.primary_revoked = 1;
  strcpy(st.install_source, "standalone");
  strcpy(st.active_version, "1.3.2");
  strcpy(st.rejected_client, "1.3.0");
  strcpy(st.rejected_server, "1.3.1");
  st.pending_client_pid = 42u;
  strcpy(st.pending_client_ver, "1.3.2");
  st.strikes_client = 1;
  strcpy(st.strikes_client_ver, "1.3.2");
  st.pending_server_pid = 99u;
  strcpy(st.pending_server_ver, "1.3.2");
  st.strikes_server = 1;
  strcpy(st.strikes_server_ver, "1.3.2");
  st.last_remote_check_sec = 1798765432ULL;
#if defined(_WIN32)
  /* A reader with delete access needs full sharing from the updater, but
     can itself deny replacement. The failed save must leave state intact. */
  const char previous[] = "active_version=1.3.1\n";
  SjUpdaterState snapshot;
  t_write_bytes(state_path, previous, sizeof(previous) - 1);
  HANDLE reader = CreateFileA(state_path, GENERIC_READ | GENERIC_WRITE | DELETE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE,
                              NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
  T_ASSERT(reader != INVALID_HANDLE_VALUE);
  T_ASSERT(sj_updater_state_load_utf8(state_path, &snapshot));
  T_ASSERT(!sj_updater_state_save_utf8(state_path, &st));
  T_ASSERT(CloseHandle(reader));
  T_ASSERT(sj_updater_state_load_utf8(state_path, &snapshot));
  T_ASSERT(!snapshot.primary_revoked && !strcmp(snapshot.active_version, "1.3.1"));
#endif
  T_ASSERT(sj_updater_state_save_utf8(state_path, &st) == 1);
  memset(&st, 0, sizeof(st));
  T_ASSERT(sj_updater_state_load_utf8(state_path, &st) == 1);
  T_ASSERT(st.primary_revoked == 1 && strcmp(st.install_source, "standalone") == 0);
  T_ASSERT(st.pending_client_pid == 42u && st.last_remote_check_sec == 1798765432ULL);
  remove(state_path);

  /* Enable toggle: env & updates.disabled sentinel */
  t_setenv("STARVEJIT_AUTO_UPDATE", "OFF");
  T_ASSERT(sj_updater_is_enabled_utf8(sj_dir) == 0);
  t_setenv("STARVEJIT_AUTO_UPDATE", "false");
  T_ASSERT(sj_updater_is_enabled_utf8(sj_dir) == 0);
  t_setenv("STARVEJIT_AUTO_UPDATE", NULL);
  T_ASSERT(sj_updater_is_enabled_utf8(sj_dir) == 1);
  {
    char dis[1600];
    snprintf(dis, sizeof(dis), "%s/updates.disabled", sj_dir);
    t_write_bytes(dis, "", 0);
    T_ASSERT(sj_updater_is_enabled_utf8(sj_dir) == 0);
    remove(dis);
    T_ASSERT(sj_updater_is_enabled_utf8(sj_dir) == 1);
  }

  t_setenv("SJ_TEST_PRIMARY_PUB", k_test_prim_pub_b64);
  t_setenv("SJ_TEST_SPARE_PUB", k_test_spare_pub_b64);

  /* A. Local Workshop v1.3.3 instant staging -> SJ_BOOT_USE_CHAINED */
  populate_workshop_files(ws_dir, "1.3.3", 0);
  act = sj_updater_boot_select_utf8(bin_dir, "1.3.2", 1, t_getpid(),
                                    NULL, NULL, NULL,
                                    eng_path, sizeof(eng_path),
                                    sel_ver, sizeof(sel_ver));
  T_ASSERT(act == SJ_BOOT_USE_CHAINED);
  T_ASSERT(strcmp(sel_ver, "1.3.3") == 0);
  T_ASSERT(t_file_exists(eng_path) == 1);
#if defined(_WIN32)
  T_ASSERT(strstr(eng_path, "starvejit_engine.dll") != NULL);
  T_ASSERT(strchr(eng_path, '/') == NULL); /* LoadLibraryW requires backslashes */
#else
  T_ASSERT(strstr(eng_path, "libstarvejit_dst.so") != NULL);
#endif
  T_ASSERT(sj_updater_state_load_utf8(state_path, &st) == 1);
  T_ASSERT(strcmp(st.install_source, "workshop") == 0);
  T_ASSERT(st.pending_client_pid == t_getpid() && strcmp(st.pending_client_ver, "1.3.3") == 0);

  /* Measure outside the assertions. Sanitizers and Wine change wall-clock cost. */
  sj_updater_mark_boot_healthy_utf8(bin_dir, "1.3.3", 1, t_getpid());
  T_ASSERT(sj_updater_state_load_utf8(state_path, &st) && !st.pending_client_pid);
  t0 = t_now_ms();
  act = sj_updater_boot_select_utf8(bin_dir, "1.3.2", 1, t_getpid(),
                                    NULL, NULL, NULL,
                                    eng_path, sizeof(eng_path),
                                    sel_ver, sizeof(sel_ver));
  elapsed_ms = t_now_ms() - t0;
  T_ASSERT(act == SJ_BOOT_USE_CHAINED && strcmp(sel_ver, "1.3.3") == 0);
  T_ASSERT(sj_updater_state_load_utf8(state_path, &st) && st.pending_client_pid == t_getpid());
  T_ASSERT(!strcmp(st.pending_client_ver, sel_ver) && !strcmp(st.install_source, "workshop"));
  printf("  [perf] warm boot_select latency: %.3f ms\n", elapsed_ms);
  sj_updater_mark_boot_healthy_utf8(bin_dir, "1.3.3", 1, t_getpid());

  T_ASSERT(sj_updater_state_load_utf8(state_path, &st) && !st.pending_client_pid &&
           !st.pending_client_ver[0] && !st.strikes_client);
  /* B. Half-written Workshop v1.3.4 SHA-512 mismatch -> rejected cleanly, keeps v1.3.3 */
  populate_workshop_files(ws_dir, "1.3.4", 1);
  act = sj_updater_boot_select_utf8(bin_dir, "1.3.2", 1, t_getpid(),
                                    NULL, NULL, NULL,
                                    eng_path, sizeof(eng_path),
                                    sel_ver, sizeof(sel_ver));
  T_ASSERT(act == SJ_BOOT_USE_CHAINED && strcmp(sel_ver, "1.3.3") == 0);
  {
    char bad_dir[1700];
    snprintf(bad_dir, sizeof(bad_dir), "%s/engines/1.3.4", sj_dir);
    T_ASSERT(t_file_exists(bad_dir) == 0);
  }
  sj_updater_mark_clean_close_utf8(bin_dir, "1.3.3", 1, t_getpid());

  /* Once Steam finishes writing v1.3.4, next boot stages v1.3.4 immediately */
  populate_workshop_files(ws_dir, "1.3.4", 0);
  act = sj_updater_boot_select_utf8(bin_dir, "1.3.2", 1, t_getpid(),
                                    NULL, NULL, NULL,
                                    eng_path, sizeof(eng_path),
                                    sel_ver, sizeof(sel_ver));
  T_ASSERT(act == SJ_BOOT_USE_CHAINED && strcmp(sel_ver, "1.3.4") == 0);

  /* C. mark_clean_close_utf8 clears pending PID so exit before 60 ticks is NOT a strike */
  sj_updater_mark_clean_close_utf8(bin_dir, "1.3.4", 1, t_getpid());
  T_ASSERT(sj_updater_state_load_utf8(state_path, &st) == 1);
  T_ASSERT(st.pending_client_pid == 0 && st.strikes_client == 0);

  /* D. Concurrent Master + Caves live-PID non-strike (server role) */
  master_proc = t_spawn_live_child();
  act = sj_updater_boot_select_utf8(bin_dir, "1.3.2", 0, master_proc.pid,
                                    NULL, "Cluster_1", "Master",
                                    eng_path, sizeof(eng_path),
                                    sel_ver, sizeof(sel_ver));
  T_ASSERT(act == SJ_BOOT_USE_CHAINED && strcmp(sel_ver, "1.3.4") == 0);

  /* Caves boots while Master is still alive (< 60 ticks): MUST NOT count a strike! */
  act = sj_updater_boot_select_utf8(bin_dir, "1.3.2", 0, t_getpid(),
                                    NULL, "Cluster_1", "Caves",
                                    eng_path, sizeof(eng_path),
                                    sel_ver, sizeof(sel_ver));
  T_ASSERT(act == SJ_BOOT_USE_CHAINED && strcmp(sel_ver, "1.3.4") == 0);
  T_ASSERT(sj_updater_state_load_utf8(state_path, &st) == 1);
  T_ASSERT(st.strikes_server == 0 && st.rejected_server[0] == '\0');
  T_ASSERT(st.pending_server_pid == master_proc.pid);
  sj_updater_mark_boot_healthy_utf8(bin_dir, "1.3.4", 0, t_getpid());
  T_ASSERT(sj_updater_state_load_utf8(state_path, &st) && st.pending_server_pid == master_proc.pid);
  sj_updater_mark_clean_close_utf8(bin_dir, "1.3.4", 0, master_proc.pid);
  t_kill_and_reap_child(&master_proc);

  /* E. 2-strike dead-PID crash blacklisting & rollback (1.3.4 -> 1.3.3 -> 1.3.2) */
  /* Remove Workshop dir so 1.3.4 isn't re-staged, test rollback across engines */
  t_rm_rf(ws_dir);

  /* Crash #1 on 1.3.4 (spawn & kill real child so its PID is genuinely dead) */
  dead_proc1 = t_spawn_live_child();
  act = sj_updater_boot_select_utf8(bin_dir, "1.3.2", 1, dead_proc1.pid,
                                    NULL, NULL, NULL,
                                    eng_path, sizeof(eng_path),
                                    sel_ver, sizeof(sel_ver));
  T_ASSERT(act == SJ_BOOT_USE_CHAINED && strcmp(sel_ver, "1.3.4") == 0);
  t_kill_and_reap_child(&dead_proc1);

  /* Boot #2 sees dead_proc1 -> strikes_client = 1 (still gives 1.3.4 second chance) */
  dead_proc2 = t_spawn_live_child();
  act = sj_updater_boot_select_utf8(bin_dir, "1.3.2", 1, dead_proc2.pid,
                                    NULL, NULL, NULL,
                                    eng_path, sizeof(eng_path),
                                    sel_ver, sizeof(sel_ver));
  T_ASSERT(act == SJ_BOOT_USE_CHAINED && strcmp(sel_ver, "1.3.4") == 0);
  T_ASSERT(sj_updater_state_load_utf8(state_path, &st) == 1);
  T_ASSERT(st.strikes_client == 1 && strcmp(st.strikes_client_ver, "1.3.4") == 0);
  T_ASSERT(st.rejected_client[0] == '\0');
  t_kill_and_reap_child(&dead_proc2);

  /* Remove 1.3.3 so rollback goes straight to embedded self_version 1.3.2 */
  {
    char e133[1700];
    snprintf(e133, sizeof(e133), "%s/engines/1.3.3", sj_dir);
    t_rm_rf(e133);
  }

  /* Boot #3 sees dead_proc2 -> strikes_client = 2 -> rejected_client = "1.3.4" -> rolls back to 1.3.2! */
  act = sj_updater_boot_select_utf8(bin_dir, "1.3.2", 1, t_getpid(),
                                    NULL, NULL, NULL,
                                    eng_path, sizeof(eng_path),
                                    sel_ver, sizeof(sel_ver));
  T_ASSERT(act == SJ_BOOT_USE_SELF && strcmp(sel_ver, "1.3.2") == 0);
  T_ASSERT(eng_path[0] == '\0');
  T_ASSERT(sj_updater_state_load_utf8(state_path, &st) == 1);
  T_ASSERT(strcmp(st.rejected_client, "1.3.4") == 0);
  T_ASSERT(!sj_updater_commit_root_utf8(state_path, "1.3.4", 1, st.primary_revoked));
  /* Server role remains unaffected! */
  T_ASSERT(st.rejected_server[0] == '\0');
  sj_updater_mark_boot_healthy_utf8(bin_dir, "1.3.2", 1, t_getpid());

  /* If self_version itself is rejected and no newer engine is available -> SJ_BOOT_SKIP_HOOKS */
  T_ASSERT(sj_updater_state_load_utf8(state_path, &st) == 1);
  strcpy(st.rejected_server, "1.3.2");
  {
    char e134[1700];
    snprintf(e134, sizeof(e134), "%s/engines/1.3.4", sj_dir);
    t_rm_rf(e134);
  }
  T_ASSERT(sj_updater_state_save_utf8(state_path, &st) == 1);
  act = sj_updater_boot_select_utf8(bin_dir, "1.3.2", 0, t_getpid(),
                                    NULL, NULL, NULL,
                                    eng_path, sizeof(eng_path),
                                    sel_ver, sizeof(sel_ver));
  T_ASSERT(act == SJ_BOOT_SKIP_HOOKS);

  /* F. Confirmed Workshop Unsubscribe Dormancy */
  {
    char acf_path[896];
    const char *acf_subscribed =
      "\"AppWorkshop\"\n{\n\t\"appid\"\t\"322330\"\n\t\"WorkshopItemsInstalled\"\n\t{\n"
      "\t\t\"3853257361\"\t{ \"size\" \"1024\" }\n\t}\n}\n";
    const char *acf_unsubscribed =
      "\"AppWorkshop\"\n{\n\t\"appid\"\t\"322330\"\n\t\"WorkshopItemsInstalled\"\n\t{\n"
      "\t\t\"1909182187\"\t{ \"size\" \"2048\" }\n\t}\n}\n";

    snprintf(acf_path, sizeof(acf_path), "%s/appworkshop_322330.acf", steamapps);

    /* 1. Subscribed ACF (mentions 3853257361) -> NOT dormant */
    t_write_bytes(acf_path, acf_subscribed, strlen(acf_subscribed));
    act = sj_updater_boot_select_utf8(bin_dir, "1.3.2", 1, t_getpid(),
                                      NULL, NULL, NULL,
                                      eng_path, sizeof(eng_path),
                                      sel_ver, sizeof(sel_ver));
    T_ASSERT(act == SJ_BOOT_USE_SELF);

    /* 2. Truncated ACF (< 64 bytes) -> NOT dormant */
    t_write_bytes(acf_path, "\"AppWorkshop\"{\"WorkshopItemsInstalled\"{}}", 41u);
    act = sj_updater_boot_select_utf8(bin_dir, "1.3.2", 1, t_getpid(),
                                      NULL, NULL, NULL,
                                      eng_path, sizeof(eng_path),
                                      sel_ver, sizeof(sel_ver));
    T_ASSERT(act == SJ_BOOT_USE_SELF);

    /* Truncation after the installed-items block must also fail open. */
    t_write_bytes(acf_path, acf_unsubscribed, strlen(acf_unsubscribed) - 2);
    T_ASSERT(sj_updater_boot_select_utf8(bin_dir, "1.3.2", 1, t_getpid(), NULL, NULL, NULL,
                                        eng_path, sizeof(eng_path), sel_ver, sizeof(sel_ver)) == SJ_BOOT_USE_SELF);

    /* 3. Unsubscribed ACF, but 3853257361 dir still exists on disk -> NOT dormant */
    t_write_bytes(acf_path, acf_unsubscribed, strlen(acf_unsubscribed));
    t_mkdir_p(ws_dir);
    act = sj_updater_boot_select_utf8(bin_dir, "1.3.2", 1, t_getpid(),
                                      NULL, NULL, NULL,
                                      eng_path, sizeof(eng_path),
                                      sel_ver, sizeof(sel_ver));
    T_ASSERT(act == SJ_BOOT_USE_SELF);

    /* 4. Unsubscribed ACF AND 3853257361 dir absent, but install_source == "standalone" -> NOT dormant */
    t_rm_rf(ws_dir);
    T_ASSERT(sj_updater_state_load_utf8(state_path, &st) == 1);
    strcpy(st.install_source, "standalone");
    T_ASSERT(sj_updater_state_save_utf8(state_path, &st) == 1);
    act = sj_updater_boot_select_utf8(bin_dir, "1.3.2", 1, t_getpid(),
                                      NULL, NULL, NULL,
                                      eng_path, sizeof(eng_path),
                                      sel_ver, sizeof(sel_ver));
    T_ASSERT(act == SJ_BOOT_USE_SELF);

    /* 5. install_source == "workshop" + valid unsubscribed ACF + 3853257361 absent -> SJ_BOOT_DORMANT! */
    T_ASSERT(sj_updater_state_load_utf8(state_path, &st) == 1);
    strcpy(st.install_source, "workshop");
    T_ASSERT(sj_updater_state_save_utf8(state_path, &st) == 1);
    act = sj_updater_boot_select_utf8(bin_dir, "1.3.2", 1, t_getpid(),
                                      NULL, NULL, NULL,
                                      eng_path, sizeof(eng_path),
                                      sel_ver, sizeof(sel_ver));
    T_ASSERT(act == SJ_BOOT_DORMANT);
  }

  /* G. Explicit ugc_dir_arg, Dedicated Server ugc_mods, and Steam libraryfolders.vdf */
  {
    char ds_root[640], ds_bin[768], ugc_custom[640], ugc_ws[896], ds_ugc_ws[1024];

    snprintf(ds_root, sizeof(ds_root), "%s/dedi", root);
    snprintf(ds_bin, sizeof(ds_bin), "%s/bin64", ds_root);
    snprintf(ugc_custom, sizeof(ugc_custom), "%s/custom_ugc", root);
    snprintf(ugc_ws, sizeof(ugc_ws), "%s/content/322330/3853257361", ugc_custom);
    snprintf(ds_ugc_ws, sizeof(ds_ugc_ws),
             "%s/ugc_mods/MyCluster/Master/content/322330/3853257361", ds_root);
    t_prepare_bin(ds_bin);

    /* 1. Explicit -ugc_directory stages v1.3.3 */
    populate_workshop_files(ugc_ws, "1.3.3", 0);
    act = sj_updater_boot_select_utf8(ds_bin, "1.3.2", 0, t_getpid(),
                                      ugc_custom, NULL, NULL,
                                      eng_path, sizeof(eng_path),
                                      sel_ver, sizeof(sel_ver));
    T_ASSERT(act == SJ_BOOT_USE_CHAINED && strcmp(sel_ver, "1.3.3") == 0);
    sj_updater_mark_boot_healthy_utf8(ds_bin, "1.3.3", 0, t_getpid());
    t_rm_rf(ugc_custom);

    /* 2. <bin_dir>/../ugc_mods/<cluster>/<shard>/content/322330/3853257361 stages v1.3.4 */
    populate_workshop_files(ds_ugc_ws, "1.3.4", 0);
    act = sj_updater_boot_select_utf8(ds_bin, "1.3.2", 0, t_getpid(),
                                      NULL, "MyCluster", "Master",
                                      eng_path, sizeof(eng_path),
                                      sel_ver, sizeof(sel_ver));
    T_ASSERT(act == SJ_BOOT_USE_CHAINED && strcmp(sel_ver, "1.3.4") == 0);
    sj_updater_mark_boot_healthy_utf8(ds_bin, "1.3.4", 0, t_getpid());

#if !defined(_WIN32)
    /* 3. Steam libraryfolders.vdf App 322330 library discovery (skips non-322330 dead drives) */
    {
      const char *old_home_env = getenv("HOME");
      char saved_home[512];
      char fake_home[640], vdf_file[896], lib322330[640], lib_ws[1024], standalone_bin[768];
      char vdf_content[2048];

      saved_home[0] = '\0';
      if (old_home_env) snprintf(saved_home, sizeof(saved_home), "%s", old_home_env);

      snprintf(fake_home, sizeof(fake_home), "%s/home", root);
      snprintf(vdf_file, sizeof(vdf_file), "%s/.local/share/Steam/steamapps/libraryfolders.vdf", fake_home);
      snprintf(lib322330, sizeof(lib322330), "%s/dst_steam_lib", root);
      snprintf(lib_ws, sizeof(lib_ws), "%s/steamapps/workshop/content/322330/3853257361", lib322330);
      snprintf(standalone_bin, sizeof(standalone_bin), "%s/isolated_server/bin64", root);
      t_mkdir_p(standalone_bin);
      populate_workshop_files(lib_ws, "1.3.4", 0);

      snprintf(vdf_content, sizeof(vdf_content),
               "\"libraryfolders\"\n{\n"
               "\t\"0\"\n\t{\n\t\t\"path\"\t\"/nonexistent_dead_drive\"\n"
               "\t\t\"apps\"\n\t\t{\n\t\t\t\"570\"\t\"12345\"\n\t\t}\n\t}\n"
               "\t\"1\"\n\t{\n\t\t\"path\"\t\"%s\"\n"
               "\t\t\"apps\"\n\t\t{\n\t\t\t\"322330\"\t\"987654321\"\n\t\t}\n\t}\n"
               "}\n",
               lib322330);
      t_write_bytes(vdf_file, vdf_content, strlen(vdf_content));

      t_setenv("HOME", fake_home);
      act = sj_updater_boot_select_utf8(standalone_bin, "1.3.2", 0, t_getpid(),
                                        NULL, NULL, NULL,
                                        eng_path, sizeof(eng_path),
                                        sel_ver, sizeof(sel_ver));
      if (saved_home[0]) t_setenv("HOME", saved_home);
      else t_setenv("HOME", NULL);

      T_ASSERT(act == SJ_BOOT_USE_CHAINED && strcmp(sel_ver, "1.3.4") == 0);
    }
#endif
  }

  t_rm_rf(root);
}

#endif

int main(int argc, char **argv)
{
#if defined(_WIN32) && defined(SJ_TEST_FIXTURES)
  /* The fake Workshop DLLs are data. Check the Win32 reporter invocation
     and require the candidate to preserve the baseline match requirement. */
  if (argc > 1 && !strcmp(argv[1], "--self-test"))
    return argc == 5 && argv[3][0] && !strcmp(argv[4], "--require-match") &&
           (strstr(argv[2], "dbghelp.dll") || strstr(argv[2], "starvejit_engine.dll")) ? 0 : 1;
#endif
  if (argc > 1 && strcmp(argv[1], "--sleep-child") == 0) {
#if defined(_WIN32)
    Sleep(30000);
#else
    sleep(30);
#endif
    return 0;
  }

#if defined(_WIN32)
  {
    DWORD n = GetModuleFileNameA(NULL, g_self_exe, sizeof(g_self_exe));
    T_ASSERT(n > 0 && n < sizeof(g_self_exe));
  }
#else
  snprintf(g_self_exe, sizeof(g_self_exe), "%s", argv[0]);
#endif

  printf("[1/3] Testing SHA-512, BLAKE2b-512, RFC 8032 Ed25519 & minisign 0.12...\n");
  test_sha512_and_blake2b();
  test_ed25519_rfc8032();
  test_minisign_and_revocation();

  printf("[2/3] Testing DEFLATE, ZIP & GZIP/TAR extractors + adversarial payloads...\n");
  test_raw_blocks();
  test_zip_headers();
  test_tar_headers();
  test_archives();

#ifdef SJ_TEST_FIXTURES
  printf("[3/3] Testing Workshop instant staging, live-PID 2-strike & dormancy...\n");
  test_boot_staging_strikes_and_dormancy();
  test_boot_rotation();
#ifndef _WIN32
  test_concurrent_state();
#endif
#endif

  printf("[OK] All %d StarveJIT updater Track-1 assertions passed!\n", g_checks);
  return 0;
}
