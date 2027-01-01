/*
** StarveJIT Cross-Platform Native Auto-Updater Manifest, State & Fast Boot Core
*/

#if !defined(_WIN32)
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include "sj_updater.h"
#include "sj_archive_min.h"
#include "sj_minisign.h"
#include "sj_updater_keys.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wchar.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#define SJ_UPD_PATH_MAX        4096u
#define SJ_MANIFEST_MAX_BYTES  65536u
#define SJ_MINISIG_MAX_BYTES   16384u
#define SJ_VDF_MAX_BYTES       (4u * 1024u * 1024u)
#define SJ_JSON_MAX_DEPTH      32

typedef enum SjWriteMode {
  SJ_PENDING_ONLY, SJ_DURABLE, SJ_ROOT_COMMIT
} SjWriteMode;

#if defined(_WIN32)
#define SJ_ENGINE_BIN_NAME     "starvejit_engine.dll"
#define SJ_WS_PLAT_SUBDIR      "bin64"
#else
#define SJ_ENGINE_BIN_NAME     "libstarvejit_dst.so"
#define SJ_WS_PLAT_SUBDIR      "linux64"
#endif

/* --- String, Number & SemVer Utilities ----------------------------------- */

static int sj_ascii_strcasecmp(const char *a, const char *b)
{
  while (*a && *b) {
    unsigned char ca = (unsigned char)*a++;
    unsigned char cb = (unsigned char)*b++;
    if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + ('a' - 'A'));
    if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + ('a' - 'A'));
    if (ca != cb) return (int)ca - (int)cb;
  }
  return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

static void sj_u64_to_str(uint64_t v, char out[32])
{
  char rev[32];
  size_t n = 0, i;
  if (v == 0) {
    out[0] = '0';
    out[1] = '\0';
    return;
  }
  while (v > 0) {
    rev[n++] = (char)('0' + (v % 10u));
    v /= 10u;
  }
  for (i = 0; i < n; i++) {
    out[i] = rev[n - 1u - i];
  }
  out[n] = '\0';
}

static int sj_parse_u64_strict(const char *s, uint64_t *out)
{
  uint64_t v = 0;
  size_t i = 0;
  if (!s || !s[0]) return 0;
  for (; s[i]; i++) {
    unsigned char c = (unsigned char)s[i];
    uint64_t d;
    if (c < '0' || c > '9') return 0;
    d = (uint64_t)(c - '0');
    if (v > (UINT64_MAX - d) / 10u) return 0;
    v = v * 10u + d;
  }
  *out = v;
  return 1;
}

static int sj_is_hex128(const char *s)
{
  size_t i;
  if (!s) return 0;
  for (i = 0; i < 128u; i++) {
    unsigned char c = (unsigned char)s[i];
    if (!((c >= '0' && c <= '9') ||
          (c >= 'a' && c <= 'f') ||
          (c >= 'A' && c <= 'F'))) {
      return 0;
    }
  }
  return s[128] == '\0' ? 1 : 0;
}

static int sj_semver_parse(const char *ver, uint32_t parts[3])
{
  const char *p = ver;
  int seg;

  if (!ver || !ver[0]) return 0;
  for (seg = 0; seg < 3; seg++) {
    const char *start = p;
    uint64_t val = 0;
    size_t digits = 0;
    while (*p >= '0' && *p <= '9') {
      if (digits >= 9u) return 0;
      val = val * 10u + (uint64_t)(*p - '0');
      p++;
      digits++;
    }
    if (digits == 0) return 0;
    if (digits > 1u && *start == '0') return 0; /* no leading zeros */
    parts[seg] = (uint32_t)val;
    if (seg < 2) {
      if (*p != '.') return 0;
      p++;
    } else {
      if (*p != '\0') return 0;
    }
  }
  return 1;
}

int sj_semver_is_valid(const char *ver)
{
  uint32_t parts[3];
  return sj_semver_parse(ver, parts);
}

int sj_semver_cmp(const char *a, const char *b)
{
  uint32_t pa[3], pb[3];
  int i;
  if (!sj_semver_parse(a, pa) || !sj_semver_parse(b, pb)) return 0;
  for (i = 0; i < 3; i++) {
    if (pa[i] < pb[i]) return -1;
    if (pa[i] > pb[i]) return  1;
  }
  return 0;
}

/* --- Minimal Recursive-Descent Manifest JSON Parser ---------------------- */

typedef struct SjJsonParser {
  const uint8_t *cur;
  const uint8_t *end;
} SjJsonParser;

static void sj_json_skip_ws(SjJsonParser *p)
{
  while (p->cur < p->end) {
    uint8_t c = *p->cur;
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
      p->cur++;
    } else {
      break;
    }
  }
}

static int sj_json_consume_char(SjJsonParser *p, uint8_t ch)
{
  sj_json_skip_ws(p);
  if (p->cur < p->end && *p->cur == ch) {
    p->cur++;
    return 1;
  }
  return 0;
}

static int sj_json_hex4(const uint8_t *s, uint32_t *out)
{
  uint32_t v = 0;
  int i;
  for (i = 0; i < 4; i++) {
    uint8_t c = s[i];
    uint32_t d;
    if (c >= '0' && c <= '9') d = (uint32_t)(c - '0');
    else if (c >= 'a' && c <= 'f') d = (uint32_t)(c - 'a' + 10);
    else if (c >= 'A' && c <= 'F') d = (uint32_t)(c - 'A' + 10);
    else return 0;
    v = (v << 4) | d;
  }
  *out = v;
  return 1;
}

static int sj_json_parse_string(SjJsonParser *p, char *out, size_t out_cap)
{
  size_t len = 0;

  sj_json_skip_ws(p);
  if (p->cur >= p->end || *p->cur != '"') return 0;
  p->cur++;

  while (p->cur < p->end) {
    uint8_t c = *p->cur++;
    if (c == '"') {
      if (out && out_cap > 0) out[len] = '\0';
      return 1;
    }
    if (c < 0x20u) return 0;
    if (c == '\\') {
      if (p->cur >= p->end) return 0;
      c = *p->cur++;
      switch (c) {
        case '"': case '\\': case '/': break;
        case 'b': c = '\b'; break;
        case 'f': c = '\f'; break;
        case 'n': c = '\n'; break;
        case 'r': c = '\r'; break;
        case 't': c = '\t'; break;
        case 'u': {
          uint32_t cp = 0;
          if (p->end - p->cur < 4 || !sj_json_hex4(p->cur, &cp)) return 0;
          p->cur += 4;
          if (cp == 0) return 0; /* forbid embedded NUL */
          if (cp >= 0xd800u && cp <= 0xdbffu) {
            uint32_t lo = 0;
            if (p->end - p->cur < 6 || p->cur[0] != '\\' || p->cur[1] != 'u' ||
                !sj_json_hex4(p->cur + 2, &lo) || lo < 0xdc00u || lo > 0xdfffu) {
              return 0;
            }
            p->cur += 6;
            cp = 0x10000u + (((cp - 0xd800u) << 10) | (lo - 0xdc00u));
          } else if (cp >= 0xdc00u && cp <= 0xdfffu) {
            return 0;
          }
          if (out) {
            if (cp < 0x80u) {
              if (len + 1u >= out_cap) return 0;
              out[len++] = (char)cp;
            } else if (cp < 0x800u) {
              if (len + 2u >= out_cap) return 0;
              out[len++] = (char)(0xc0u | (cp >> 6));
              out[len++] = (char)(0x80u | (cp & 0x3fu));
            } else if (cp < 0x10000u) {
              if (len + 3u >= out_cap) return 0;
              out[len++] = (char)(0xe0u | (cp >> 12));
              out[len++] = (char)(0x80u | ((cp >> 6) & 0x3fu));
              out[len++] = (char)(0x80u | (cp & 0x3fu));
            } else {
              if (len + 4u >= out_cap) return 0;
              out[len++] = (char)(0xf0u | (cp >> 18));
              out[len++] = (char)(0x80u | ((cp >> 12) & 0x3fu));
              out[len++] = (char)(0x80u | ((cp >> 6) & 0x3fu));
              out[len++] = (char)(0x80u | (cp & 0x3fu));
            }
          }
          continue;
        }
        default:
          return 0;
      }
    }
    if (out) {
      if (len + 1u >= out_cap) return 0;
      out[len++] = (char)c;
    }
  }
  return 0;
}

static int sj_json_parse_u64(SjJsonParser *p, uint64_t *out)
{
  uint64_t v = 0;
  size_t digits = 0;
  const uint8_t *start;

  sj_json_skip_ws(p);
  start = p->cur;
  while (p->cur < p->end && *p->cur >= '0' && *p->cur <= '9') {
    uint64_t d = (uint64_t)(*p->cur - '0');
    if (v > (UINT64_MAX - d) / 10u) return 0;
    v = v * 10u + d;
    p->cur++;
    digits++;
  }
  if (digits == 0) return 0;
  if (digits > 1u && *start == '0') return 0;
  /* Reject fractional or exponent suffixes for integer fields */
  if (p->cur < p->end && (*p->cur == '.' || *p->cur == 'e' || *p->cur == 'E')) {
    return 0;
  }
  *out = v;
  return 1;
}

static int sj_json_skip_value(SjJsonParser *p, int depth)
{
  uint8_t c;
  if (depth > SJ_JSON_MAX_DEPTH) return 0;
  sj_json_skip_ws(p);
  if (p->cur >= p->end) return 0;
  c = *p->cur;

  if (c == '"') {
    return sj_json_parse_string(p, NULL, 0);
  }
  if (c == '{') {
    p->cur++;
    if (sj_json_consume_char(p, '}')) return 1;
    for (;;) {
      if (!sj_json_parse_string(p, NULL, 0)) return 0;
      if (!sj_json_consume_char(p, ':')) return 0;
      if (!sj_json_skip_value(p, depth + 1)) return 0;
      if (sj_json_consume_char(p, '}')) return 1;
      if (!sj_json_consume_char(p, ',')) return 0;
    }
  }
  if (c == '[') {
    p->cur++;
    if (sj_json_consume_char(p, ']')) return 1;
    for (;;) {
      if (!sj_json_skip_value(p, depth + 1)) return 0;
      if (sj_json_consume_char(p, ']')) return 1;
      if (!sj_json_consume_char(p, ',')) return 0;
    }
  }
  if (c == 't') {
    if (p->end - p->cur >= 4 && memcmp(p->cur, "true", 4u) == 0) {
      p->cur += 4;
      return 1;
    }
    return 0;
  }
  if (c == 'f') {
    if (p->end - p->cur >= 5 && memcmp(p->cur, "false", 5u) == 0) {
      p->cur += 5;
      return 1;
    }
    return 0;
  }
  if (c == 'n') {
    if (p->end - p->cur >= 4 && memcmp(p->cur, "null", 4u) == 0) {
      p->cur += 4;
      return 1;
    }
    return 0;
  }
  if (c == '-' || (c >= '0' && c <= '9')) {
    if (c == '-') p->cur++;
    if (p->cur >= p->end || *p->cur < '0' || *p->cur > '9') return 0;
    if (*p->cur == '0') {
      p->cur++;
      if (p->cur < p->end && *p->cur >= '0' && *p->cur <= '9') return 0;
    } else {
      while (p->cur < p->end && *p->cur >= '0' && *p->cur <= '9') p->cur++;
    }
    if (p->cur < p->end && *p->cur == '.') {
      p->cur++;
      if (p->cur >= p->end || *p->cur < '0' || *p->cur > '9') return 0;
      while (p->cur < p->end && *p->cur >= '0' && *p->cur <= '9') p->cur++;
    }
    if (p->cur < p->end && (*p->cur == 'e' || *p->cur == 'E')) {
      p->cur++;
      if (p->cur < p->end && (*p->cur == '+' || *p->cur == '-')) p->cur++;
      if (p->cur >= p->end || *p->cur < '0' || *p->cur > '9') return 0;
      while (p->cur < p->end && *p->cur >= '0' && *p->cur <= '9') p->cur++;
    }
    return 1;
  }
  return 0;
}

static int sj_json_parse_file_entry(SjJsonParser *p, SjManifestFile *out_f)
{
  int has_size = 0, has_sha = 0;

  if (!sj_json_consume_char(p, '{')) return 0;
  if (sj_json_consume_char(p, '}')) return 0;

  for (;;) {
    char key[64];
    if (!sj_json_parse_string(p, key, sizeof(key))) return 0;
    if (!sj_json_consume_char(p, ':')) return 0;

    if (strcmp(key, "size") == 0) {
      if (has_size || !sj_json_parse_u64(p, &out_f->size)) return 0;
      has_size = 1;
    } else if (strcmp(key, "sha512") == 0) {
      if (has_sha || !sj_json_parse_string(p, out_f->sha512, sizeof(out_f->sha512))) {
        return 0;
      }
      if (!sj_is_hex128(out_f->sha512)) return 0;
      has_sha = 1;
    } else {
      if (!sj_json_skip_value(p, 4)) return 0;
    }

    if (sj_json_consume_char(p, '}')) break;
    if (!sj_json_consume_char(p, ',')) return 0;
  }

  return (has_size && has_sha) ? 1 : 0;
}

/* Release data may not replace updater bookkeeping or the signed sidecars. */
static int sj_manifest_path_ok(const char *path)
{
  static const char *const reserved[] = {
    "manifest.json", "manifest.json.minisig", "starvejit_engine.dll", "StarveJIT/updater.state",
    "StarveJIT/updater.state.lock", "StarveJIT/updater_status.txt", "StarveJIT/.update.lock", "StarveJIT/updates.disabled",
    "StarveJIT/engines", "StarveJIT/.staging", "StarveJIT/.trash", "StarveJIT/previous"
  };
  char tmp[128];
  if (!sj_archive_path_is_safe(path)) return 0;
  strcpy(tmp, path); /* parsed into the same fixed-size manifest field */
  for (char *slash = tmp;;) {
    slash = strchr(slash, '/');
    if (slash) *slash = 0;
    for (size_t i = 0; i < sizeof(reserved)/sizeof(*reserved); ++i)
      if (!sj_ascii_strcasecmp(tmp, reserved[i])) return 0;
    if (!slash) return 1;
    *slash++ = '/';
  }
}

static int sj_json_parse_platform(SjJsonParser *p, SjManifestPlatform *plat)
{
  uint64_t total_bytes = 0;
  int has_arch = 0, has_arch_size = 0, has_arch_sha = 0, has_files = 0;

  sj_json_skip_ws(p);
  if (p->end - p->cur >= 4 && memcmp(p->cur, "null", 4u) == 0) {
    p->cur += 4;
    memset(plat, 0, sizeof(*plat));
    return 1;
  }

  if (!sj_json_consume_char(p, '{')) return 0;
  if (sj_json_consume_char(p, '}')) return 0;

  for (;;) {
    char key[64];
    if (!sj_json_parse_string(p, key, sizeof(key))) return 0;
    if (!sj_json_consume_char(p, ':')) return 0;

    if (strcmp(key, "archive") == 0) {
      if (has_arch || !sj_json_parse_string(p, plat->archive, sizeof(plat->archive))) {
        return 0;
      }
      if (!sj_archive_path_is_safe(plat->archive)) return 0;
      has_arch = 1;
    } else if (strcmp(key, "archive_size") == 0) {
      if (has_arch_size || !sj_json_parse_u64(p, &plat->archive_size)) return 0;
      has_arch_size = 1;
    } else if (strcmp(key, "archive_sha512") == 0) {
      if (has_arch_sha ||
          !sj_json_parse_string(p, plat->archive_sha512, sizeof(plat->archive_sha512)) ||
          !sj_is_hex128(plat->archive_sha512)) {
        return 0;
      }
      has_arch_sha = 1;
    } else if (strcmp(key, "files") == 0) {
      if (has_files || !sj_json_consume_char(p, '{')) return 0;
      if (sj_json_consume_char(p, '}')) return 0; /* files must not be empty */
      for (;;) {
        SjManifestFile *fe;
        char rel[128];
        size_t j;
        if (plat->file_count >= SJ_UPDATER_MAX_FILES) return 0;
        if (!sj_json_parse_string(p, rel, sizeof(rel))) return 0;
        if (!sj_manifest_path_ok(rel)) return 0;
        for (j = 0; j < plat->file_count; j++) {
          if (sj_ascii_strcasecmp(plat->files[j].rel_path, rel) == 0) return 0;
        }
        if (!sj_json_consume_char(p, ':')) return 0;
        fe = &plat->files[plat->file_count];
        memcpy(fe->rel_path, rel, strlen(rel) + 1u);
        if (!sj_json_parse_file_entry(p, fe)) return 0;
        if (fe->size > SJ_ARCHIVE_MAX_ENTRY_BYTES) return 0;
        total_bytes += fe->size;
        if (total_bytes > SJ_ARCHIVE_MAX_TOTAL_BYTES) return 0;
        plat->file_count++;

        if (sj_json_consume_char(p, '}')) break;
        if (!sj_json_consume_char(p, ',')) return 0;
      }
      has_files = 1;
    } else {
      if (!sj_json_skip_value(p, 3)) return 0;
    }

    if (sj_json_consume_char(p, '}')) break;
    if (!sj_json_consume_char(p, ',')) return 0;
  }

  if (!has_files || plat->file_count == 0) return 0;
  if ((has_arch || has_arch_size || has_arch_sha) &&
      !(has_arch && has_arch_size && has_arch_sha)) {
    return 0;
  }
  plat->present = 1;
  return 1;
}

int sj_updater_verify_and_parse_manifest(const uint8_t *json_bytes,
                                         size_t json_len,
                                         const char *minisig_text,
                                         int *io_primary_revoked,
                                         SjUpdaterManifest *out_manifest)
{
  const char *primary_pub = SJ_UPDATER_PRIMARY_PUBKEY_B64;
  const char *spare_pub   = SJ_UPDATER_SPARE_PUBKEY_B64;
  static const char prefix[] = "starvejit:dst:x64:";
  const char *comment = NULL;
  size_t comment_len = 0;
  int seen_win = 0, seen_linux = 0;
  SjVerifyResult vr;
  SjJsonParser p;
  int has_schema = 0, has_game = 0, has_version = 0, has_builds = 0;

  if (!json_bytes || json_len == 0 || json_len > SJ_MANIFEST_MAX_BYTES ||
      !minisig_text || !io_primary_revoked || !out_manifest) {
    return 0;
  }
  memset(out_manifest, 0, sizeof(*out_manifest));

#ifdef SJ_TEST_FIXTURES
  {
    const char *tp = getenv("SJ_TEST_PRIMARY_PUB");
    const char *ts = getenv("SJ_TEST_SPARE_PUB");
    if (tp && tp[0]) primary_pub = tp;
    if (ts && ts[0]) spare_pub   = ts;
  }
#endif

  /* MANDATORY: verify Ed25519/minisign signature over raw json_bytes BEFORE parsing */
  vr = sj_minisign_verify_dual_comment(json_bytes, json_len, minisig_text,
                                        primary_pub, spare_pub, *io_primary_revoked,
                                        &comment, &comment_len);
  if (vr == SJ_VERIFY_OK_SPARE) {
    *io_primary_revoked = 1;
  } else if (vr != SJ_VERIFY_OK_PRIMARY) {
    return 0;
  }

  /* Reject raw embedded NUL bytes inside verified JSON buffer */
  if (memchr(json_bytes, '\0', json_len) != NULL) {
    memset(out_manifest, 0, sizeof(*out_manifest));
    return 0;
  }

  p.cur = json_bytes;
  p.end = json_bytes + json_len;

  if (!sj_json_consume_char(&p, '{')) goto fail;
  if (sj_json_consume_char(&p, '}')) goto fail;

  for (;;) {
    char key[64];
    if (!sj_json_parse_string(&p, key, sizeof(key))) goto fail;
    if (!sj_json_consume_char(&p, ':')) goto fail;

    if (strcmp(key, "schema") == 0) {
      uint64_t sv = 0;
      if (has_schema || !sj_json_parse_u64(&p, &sv) || sv != 1u) goto fail;
      out_manifest->schema = 1;
      has_schema = 1;
    } else if (strcmp(key, "game") == 0) {
      if (has_game ||
          !sj_json_parse_string(&p, out_manifest->game, sizeof(out_manifest->game)) ||
          strcmp(out_manifest->game, "dst") != 0) {
        goto fail;
      }
      has_game = 1;
    } else if (strcmp(key, "version") == 0) {
      if (has_version ||
          !sj_json_parse_string(&p, out_manifest->version, sizeof(out_manifest->version)) ||
          !sj_semver_is_valid(out_manifest->version)) {
        goto fail;
      }
      has_version = 1;
    } else if (strcmp(key, "supported_builds") == 0) {
      if (has_builds || !sj_json_consume_char(&p, '[')) goto fail;
      if (!sj_json_consume_char(&p, ']')) {
        for (;;) {
          char *slot;
          if (out_manifest->build_count >= SJ_UPDATER_MAX_BUILDS) goto fail;
          slot = out_manifest->supported_builds[out_manifest->build_count];
          sj_json_skip_ws(&p);
          if (p.cur < p.end && *p.cur == '"') {
            if (!sj_json_parse_string(&p, slot, 16u) || slot[0] == '\0') goto fail;
          } else {
            uint64_t bv = 0;
            char tmp[32];
            if (!sj_json_parse_u64(&p, &bv)) goto fail;
            sj_u64_to_str(bv, tmp);
            if (strlen(tmp) >= 16u) goto fail;
            memcpy(slot, tmp, strlen(tmp) + 1u);
          }
          out_manifest->build_count++;
          if (sj_json_consume_char(&p, ']')) break;
          if (!sj_json_consume_char(&p, ',')) goto fail;
        }
      }
      has_builds = 1;
    } else if (strcmp(key, "win64") == 0) {
      if (seen_win++ ||
          !sj_json_parse_platform(&p, &out_manifest->win64)) {
        goto fail;
      }
    } else if (strcmp(key, "linux64") == 0) {
      if (seen_linux++ ||
          !sj_json_parse_platform(&p, &out_manifest->linux64)) {
        goto fail;
      }
    } else {
      if (!sj_json_skip_value(&p, 2)) goto fail;
    }

    if (sj_json_consume_char(&p, '}')) break;
    if (!sj_json_consume_char(&p, ',')) goto fail;
  }

  sj_json_skip_ws(&p);
  if (p.cur != p.end) goto fail;
  if (!has_schema || !has_game || !has_version) goto fail;
  if (comment_len != sizeof(prefix) - 1u + strlen(out_manifest->version) ||
      memcmp(comment, prefix, sizeof(prefix) - 1u) != 0 ||
      memcmp(comment + sizeof(prefix) - 1u, out_manifest->version,
             strlen(out_manifest->version)) != 0) goto fail;
  if (!out_manifest->win64.present && !out_manifest->linux64.present) goto fail;

  return 1;

fail:
  memset(out_manifest, 0, sizeof(*out_manifest));
  return 0;
}

/* --- Cross-Platform UTF-8 Filesystem & Process Helpers ------------------- */

static void sj_trim_slashes(char *path)
{
  size_t len = strlen(path);
  while (len > 1u) {
    char c = path[len - 1u];
    if (c != '/' && c != '\\') break;
#if defined(_WIN32)
    if (len == 3u && path[1] == ':') break;
#endif
    path[--len] = '\0';
  }
}

static int sj_path_join(char *out, size_t cap, const char *a, const char *b)
{
  size_t la, lb;
  int has_sep, n;
  if (!out || cap == 0 || !a || !b) return 0;
  la = strlen(a);
  lb = strlen(b);
  has_sep = (la > 0 && (a[la - 1u] == '/' || a[la - 1u] == '\\'));
  n = has_sep ? snprintf(out, cap, "%s%s", a, b)
              : snprintf(out, cap, "%s/%s", a, b);
  return (n > 0 && (size_t)n < cap && (size_t)n >= la + lb) ? 1 : 0;
}

static void sj_path_dirname(const char *path, char *out, size_t cap)
{
  const char *last = NULL;
  const char *p;
  size_t n;
  if (!path || !out || cap == 0) return;
  for (p = path; *p; p++) {
    if (*p == '/' || *p == '\\') last = p;
  }
  if (!last) {
    out[0] = '\0';
    return;
  }
  n = (size_t)(last - path);
  if (n == 0) {
    snprintf(out, cap, "/");
    return;
  }
#if defined(_WIN32)
  if (n == 2u && path[1] == ':') n = 3u;
#endif
  if (n >= cap) n = cap - 1u;
  memcpy(out, path, n);
  out[n] = '\0';
  sj_trim_slashes(out);
}

/* Lexical unresolved parent-directory step (preserves Win32 junctions & symlinks) */
static int sj_path_up_unresolved(const char *base, unsigned levels, char *out, size_t cap)
{
  char cur[SJ_UPD_PATH_MAX];
  unsigned i;

  if (!base || !base[0] || strlen(base) >= sizeof(cur)) return 0;
  snprintf(cur, sizeof(cur), "%s", base);
  sj_trim_slashes(cur);

  for (i = 0; i < levels; i++) {
    char parent[SJ_UPD_PATH_MAX];
    const char *base_seg = cur;
    const char *p;
    for (p = cur; *p; p++) {
      if (*p == '/' || *p == '\\') base_seg = p + 1;
    }
    if (strcmp(base_seg, ".") == 0 || strcmp(base_seg, "..") == 0 || base_seg == cur) {
      if (!sj_path_join(parent, sizeof(parent), cur, "..")) return 0;
    } else {
      sj_path_dirname(cur, parent, sizeof(parent));
      if (!parent[0]) return 0;
    }
    snprintf(cur, sizeof(cur), "%s", parent);
  }

  if (strlen(cur) >= cap) return 0;
  memcpy(out, cur, strlen(cur) + 1u);
  return 1;
}

#if defined(_WIN32)

static void sj_win_backslashes(char *path)
{
  for (; *path; path++) {
    if (*path == '/') *path = '\\';
  }
}

static int sj_utf8_to_wide(const char *s, wchar_t *out, size_t cap)
{
  int n;
  if (!s || !out || cap == 0) return 0;
  n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, out, (int)cap);
  if (n <= 0 && GetLastError() == ERROR_NO_UNICODE_TRANSLATION) {
    n = MultiByteToWideChar(CP_ACP, 0, s, -1, out, (int)cap);
  }
  return n > 0 ? 1 : 0;
}

static int sj_wide_to_utf8(const wchar_t *w, char *out, size_t cap)
{
  int n;
  if (!w || !out || cap == 0) return 0;
  n = WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL);
  return n > 0 ? 1 : 0;
}

static uint32_t sj_os_getpid(void)
{
  return (uint32_t)GetCurrentProcessId();
}

static int sj_pid_is_alive(uint32_t pid)
{
  HANDLE h;
  DWORD code = 0;
  BOOL ok;
  if (pid == 0) return 0;
  h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
  if (!h) {
    return GetLastError() == ERROR_ACCESS_DENIED ? 1 : 0;
  }
  ok = GetExitCodeProcess(h, &code);
  CloseHandle(h);
  return (ok && code == STILL_ACTIVE) ? 1 : 0;
}

static int sj_path_exists_any(const char *path)
{
  wchar_t w[SJ_UPD_PATH_MAX];
  if (!sj_utf8_to_wide(path, w, SJ_UPD_PATH_MAX)) return 0;
  return GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES ? 1 : 0;
}

static int sj_file_exists(const char *path)
{
  wchar_t w[SJ_UPD_PATH_MAX];
  DWORD attr;
  if (!sj_utf8_to_wide(path, w, SJ_UPD_PATH_MAX)) return 0;
  attr = GetFileAttributesW(w);
  return (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0) ? 1 : 0;
}

static int sj_dir_exists(const char *path)
{
  wchar_t w[SJ_UPD_PATH_MAX];
  DWORD attr;
  if (!sj_utf8_to_wide(path, w, SJ_UPD_PATH_MAX)) return 0;
  attr = GetFileAttributesW(w);
  return (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0) ? 1 : 0;
}

static int sj_mkdir_single(const char *path)
{
  wchar_t w[SJ_UPD_PATH_MAX];
  if (sj_dir_exists(path)) return 1;
  if (!sj_utf8_to_wide(path, w, SJ_UPD_PATH_MAX)) return 0;
  if (CreateDirectoryW(w, NULL)) return 1;
  return GetLastError() == ERROR_ALREADY_EXISTS && sj_dir_exists(path);
}

#define SJ_FILE_SHARE (FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)

static int sj_transient_error(DWORD error)
{
  return error == ERROR_ACCESS_DENIED || error == ERROR_SHARING_VIOLATION ||
         error == ERROR_LOCK_VIOLATION;
}

static HANDLE sj_open_shared(const wchar_t *path, DWORD access, DWORD mode)
{
  int attempt;
  for (attempt = 0;; ++attempt) {
    HANDLE h = CreateFileW(path, access, SJ_FILE_SHARE, NULL, mode, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE || attempt == 5 || !sj_transient_error(GetLastError())) return h;
    Sleep(2u << attempt);
  }
}

static uint8_t *sj_read_file_bounded(const char *path, size_t max_bytes, size_t *out_len)
{
  wchar_t w[SJ_UPD_PATH_MAX];
  HANDLE h;
  LARGE_INTEGER sz;
  uint8_t *buf;
  DWORD got = 0;

  if (out_len) *out_len = 0;
  if (!sj_utf8_to_wide(path, w, SJ_UPD_PATH_MAX)) return NULL;
  h = sj_open_shared(w, GENERIC_READ, OPEN_EXISTING);
  if (h == INVALID_HANDLE_VALUE) return NULL;
  if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 0 || (uint64_t)sz.QuadPart > (uint64_t)max_bytes) {
    CloseHandle(h);
    return NULL;
  }
  buf = (uint8_t *)malloc((size_t)sz.QuadPart + 1u);
  if (!buf) {
    CloseHandle(h);
    return NULL;
  }
  if (sz.QuadPart > 0 &&
      (!ReadFile(h, buf, (DWORD)sz.QuadPart, &got, NULL) || got != (DWORD)sz.QuadPart)) {
    free(buf);
    CloseHandle(h);
    return NULL;
  }
  if (!ReadFile(h, buf + sz.QuadPart, 1, &got, NULL) || got != 0) {
    free(buf);
    CloseHandle(h);
    return NULL;
  }
  CloseHandle(h);
  buf[(size_t)sz.QuadPart] = '\0';
  if (out_len) *out_len = (size_t)sz.QuadPart;
  return buf;
}

static int sj_write_atomic_file(const char *target_path, const uint8_t *data, size_t len,
                                SjWriteMode mode)
{
  char tmp_path[SJ_UPD_PATH_MAX];
  wchar_t wtmp[SJ_UPD_PATH_MAX], wtgt[SJ_UPD_PATH_MAX];
  HANDLE h;
  DWORD wr = 0;
  int attempt;

  int n = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%u",
                   target_path, (unsigned)sj_os_getpid());
  if (n <= 0 || (size_t)n >= sizeof(tmp_path)) return 0;
  if (!sj_utf8_to_wide(tmp_path, wtmp, SJ_UPD_PATH_MAX) ||
      !sj_utf8_to_wide(target_path, wtgt, SJ_UPD_PATH_MAX)) {
    return 0;
  }

  h = sj_open_shared(wtmp, GENERIC_WRITE, CREATE_ALWAYS);
  if (h == INVALID_HANDLE_VALUE) return 0;
  if ((len && (!WriteFile(h, data, (DWORD)len, &wr, NULL) || wr != len)) ||
      (mode != SJ_PENDING_ONLY && !FlushFileBuffers(h))) {
    CloseHandle(h);
    DeleteFileW(wtmp);
    return 0;
  }
  CloseHandle(h);

  for (attempt = 0; ; ++attempt) {
    if (MoveFileExW(wtmp, wtgt, MOVEFILE_REPLACE_EXISTING |
                    (mode == SJ_PENDING_ONLY ? 0 : MOVEFILE_WRITE_THROUGH))) return 1;
    if (attempt == 5 || !sj_transient_error(GetLastError())) break;
    Sleep(2u << attempt);
  }
  DeleteFileW(wtmp);
  return 0;
}

static int sj_copy_file_raw(const char *src_path, const char *dst_path, uint64_t remaining)
{
  wchar_t wsrc[SJ_UPD_PATH_MAX], wdst[SJ_UPD_PATH_MAX];
  HANDLE hs, hd;
  uint8_t buf[65536];
  int ok = 1;

  if (!sj_utf8_to_wide(src_path, wsrc, SJ_UPD_PATH_MAX) ||
      !sj_utf8_to_wide(dst_path, wdst, SJ_UPD_PATH_MAX)) {
    return 0;
  }
  hs = sj_open_shared(wsrc, GENERIC_READ, OPEN_EXISTING);
  if (hs == INVALID_HANDLE_VALUE) return 0;
  hd = sj_open_shared(wdst, GENERIC_WRITE, CREATE_NEW);
  if (hd == INVALID_HANDLE_VALUE) {
    CloseHandle(hs);
    return 0;
  }
  for (;;) {
    DWORD got = 0, put = 0;
    if (!ReadFile(hs, buf, sizeof(buf), &got, NULL)) { ok = 0; break; }
    if (got == 0) break;
    if (got > remaining) { ok = 0; break; }
    remaining -= got;
    if (!WriteFile(hd, buf, got, &put, NULL) || put != got) { ok = 0; break; }
  }
  if (ok && (remaining || !FlushFileBuffers(hd))) ok = 0;
  CloseHandle(hd);
  CloseHandle(hs);
  if (!ok) DeleteFileW(wdst);
  return ok;
}

static int sj_rename_dir_atomic(const char *src_dir, const char *dst_dir)
{
  wchar_t wsrc[SJ_UPD_PATH_MAX], wdst[SJ_UPD_PATH_MAX];
  if (!sj_utf8_to_wide(src_dir, wsrc, SJ_UPD_PATH_MAX) ||
      !sj_utf8_to_wide(dst_dir, wdst, SJ_UPD_PATH_MAX)) {
    return 0;
  }
  for (int attempt = 0; ; ++attempt) {
    if (MoveFileExW(wsrc, wdst, MOVEFILE_WRITE_THROUGH)) return 1;
    if (attempt == 5 || !sj_transient_error(GetLastError())) return 0;
    Sleep(2u << attempt);
  }
}

static void sj_rm_rf_utf8(const char *dir_path)
{
  char pat[SJ_UPD_PATH_MAX];
  wchar_t wpat[SJ_UPD_PATH_MAX], wdir[SJ_UPD_PATH_MAX];
  WIN32_FIND_DATAW fd;
  HANDLE hf;

  if (!dir_path || !dir_path[0]) return;
  if (!sj_path_join(pat, sizeof(pat), dir_path, "*")) return;
  sj_win_backslashes(pat);
  if (!sj_utf8_to_wide(pat, wpat, SJ_UPD_PATH_MAX)) return;

  hf = FindFirstFileW(wpat, &fd);
  if (hf != INVALID_HANDLE_VALUE) {
    do {
      char name[260], child[SJ_UPD_PATH_MAX];
      if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
      if (!sj_wide_to_utf8(fd.cFileName, name, sizeof(name))) continue;
      if (!sj_path_join(child, sizeof(child), dir_path, name)) continue;
      if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
        sj_rm_rf_utf8(child);
      } else {
        wchar_t wc[SJ_UPD_PATH_MAX];
        if (sj_utf8_to_wide(child, wc, SJ_UPD_PATH_MAX)) {
          SetFileAttributesW(wc, FILE_ATTRIBUTE_NORMAL);
          DeleteFileW(wc);
        }
      }
    } while (FindNextFileW(hf, &fd));
    FindClose(hf);
  }
  if (sj_utf8_to_wide(dir_path, wdir, SJ_UPD_PATH_MAX)) {
    RemoveDirectoryW(wdir);
  }
}

typedef int (*SjDirIterFn)(const char *entry_name, int is_dir, void *ud);

static void sj_list_dir_utf8(const char *dir_path, SjDirIterFn cb, void *ud)
{
  char pat[SJ_UPD_PATH_MAX];
  wchar_t wpat[SJ_UPD_PATH_MAX];
  WIN32_FIND_DATAW fd;
  HANDLE hf;

  if (!sj_path_join(pat, sizeof(pat), dir_path, "*")) return;
  sj_win_backslashes(pat);
  if (!sj_utf8_to_wide(pat, wpat, SJ_UPD_PATH_MAX)) return;
  hf = FindFirstFileW(wpat, &fd);
  if (hf == INVALID_HANDLE_VALUE) return;
  do {
    char name[260];
    int is_dir;
    if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
    if (!sj_wide_to_utf8(fd.cFileName, name, sizeof(name))) continue;
    is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ? 1 : 0;
    if (cb(name, is_dir, ud) != 0) break;
  } while (FindNextFileW(hf, &fd));
  FindClose(hf);
}

static size_t sj_get_steam_roots(char roots[2][SJ_UPD_PATH_MAX])
{
  HKEY hk = NULL;
  wchar_t wval[SJ_UPD_PATH_MAX];
  DWORD type = 0, cb = sizeof(wval) - sizeof(wchar_t);

  if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", 0, KEY_READ, &hk) == ERROR_SUCCESS) {
    memset(wval, 0, sizeof(wval));
    if (RegQueryValueExW(hk, L"SteamPath", NULL, &type, (LPBYTE)wval, &cb) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ) && wval[0] != L'\0') {
      RegCloseKey(hk);
      if (sj_wide_to_utf8(wval, roots[0], SJ_UPD_PATH_MAX) && roots[0][0]) {
        sj_trim_slashes(roots[0]);
        return 1u;
      }
      return 0;
    }
    RegCloseKey(hk);
  }
  return 0;
}

#else /* POSIX / Linux */

static uint32_t sj_os_getpid(void)
{
  return (uint32_t)getpid();
}

static int sj_pid_is_alive(uint32_t pid)
{
  if (pid == 0 || pid > (uint32_t)INT_MAX) return 0;
  if (kill((pid_t)pid, 0) == 0) {
    /* Treat unreaped Linux zombie ('Z') as dead */
    char spath[64], sbuf[256];
    FILE *fp;
    snprintf(spath, sizeof(spath), "/proc/%u/stat", (unsigned)pid);
    fp = fopen(spath, "rb");
    if (fp) {
      size_t n = fread(sbuf, 1u, sizeof(sbuf) - 1u, fp);
      const char *rp;
      fclose(fp);
      sbuf[n] = '\0';
      rp = strrchr(sbuf, ')');
      if (rp && rp[1] == ' ' && rp[2] == 'Z') return 0;
    }
    return 1;
  }
  return errno == EPERM ? 1 : 0;
}

static int sj_path_exists_any(const char *path)
{
  struct stat st;
  return (path && lstat(path, &st) == 0) ? 1 : 0;
}

static int sj_file_exists(const char *path)
{
  struct stat st;
  return (path && stat(path, &st) == 0 && S_ISREG(st.st_mode)) ? 1 : 0;
}

static int sj_dir_exists(const char *path)
{
  struct stat st;
  return (path && stat(path, &st) == 0 && S_ISDIR(st.st_mode)) ? 1 : 0;
}

static int sj_mkdir_single(const char *path)
{
  if (sj_dir_exists(path)) return 1;
  if (mkdir(path, 0755) == 0) return 1;
  return errno == EEXIST && sj_dir_exists(path);
}

static uint8_t *sj_read_file_bounded(const char *path, size_t max_bytes, size_t *out_len)
{
  struct stat st;
  FILE *fp;
  uint8_t *buf;
  size_t sz;

  if (out_len) *out_len = 0;
  fp = fopen(path, "rb");
  if (!fp) return NULL;
  if (fstat(fileno(fp), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 ||
      (uint64_t)st.st_size > max_bytes) {
    fclose(fp);
    return NULL;
  }
  sz = (size_t)st.st_size;
  buf = (uint8_t *)malloc(sz + 1u);
  if (!buf) {
    fclose(fp);
    return NULL;
  }
  if ((sz && fread(buf, 1u, sz, fp) != sz) || fgetc(fp) != EOF || ferror(fp)) {
    free(buf);
    fclose(fp);
    return NULL;
  }
  fclose(fp);
  buf[sz] = '\0';
  if (out_len) *out_len = sz;
  return buf;
}

static int sj_write_atomic_file(const char *target_path, const uint8_t *data, size_t len,
                                SjWriteMode mode)
{
  char tmp_path[SJ_UPD_PATH_MAX];
  FILE *fp;

  int n = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%u",
                   target_path, (unsigned)sj_os_getpid());
  if (n <= 0 || (size_t)n >= sizeof(tmp_path)) return 0;
  fp = fopen(tmp_path, "wb");
  if (!fp) return 0;
  if (len > 0 && fwrite(data, 1u, len, fp) != len) {
    fclose(fp);
    unlink(tmp_path);
    return 0;
  }
  if (mode != SJ_PENDING_ONLY && (fflush(fp) != 0 || fsync(fileno(fp)) != 0)) {
    fclose(fp);
    unlink(tmp_path);
    return 0;
  }
  if (fclose(fp) != 0) {
    unlink(tmp_path);
    return 0;
  }

  if (rename(tmp_path, target_path) != 0) {
    unlink(tmp_path);
    return 0;
  }
  if (mode == SJ_PENDING_ONLY) return 1;
  /* Make the directory entry durable too, especially for key rotation. */
  sj_path_dirname(target_path, tmp_path, sizeof(tmp_path));
  int dir = open(tmp_path[0] ? tmp_path : ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  int synced = dir >= 0 && fsync(dir) == 0;
  if (dir >= 0) close(dir);
  if (!synced && mode == SJ_ROOT_COMMIT) {
    /* rename already published active_version. Rolling the files back now
       would contradict the visible state, even though durability is uncertain. */
    fprintf(stderr, "StarveJIT root committed but updater.state directory sync failed\n");
    return 1;
  }
  return synced;
}

static int sj_copy_file_raw(const char *src_path, const char *dst_path, uint64_t remaining)
{
  struct stat st;
  FILE *fs, *fd;
  uint8_t buf[65536];
  int ok = 1;

  if (stat(src_path, &st) != 0 || !S_ISREG(st.st_mode)) return 0;
  fs = fopen(src_path, "rb");
  if (!fs) return 0;
  fd = fopen(dst_path, "wb");
  if (!fd) {
    fclose(fs);
    return 0;
  }
  for (;;) {
    size_t got = fread(buf, 1u, sizeof(buf), fs);
    if (got > 0) {
      if (got > remaining) { ok = 0; break; }
      remaining -= got;
      if (fwrite(buf, 1u, got, fd) != got) { ok = 0; break; }
    }
    if (got < sizeof(buf)) {
      if (ferror(fs)) ok = 0;
      break;
    }
  }
  if (remaining || (ok && fflush(fd) != 0)) ok = 0;
  if (fclose(fd) != 0) ok = 0;
  fclose(fs);
  if (!ok) {
    unlink(dst_path);
    return 0;
  }
  /* Ensure shared objects and helper executables remain runnable */
  int executable = (st.st_mode & 0111) || strstr(dst_path, ".so") || strstr(dst_path, "starvejit-");
  return chmod(dst_path, executable ? 0755 : 0644) == 0;
}

static int sj_rename_dir_atomic(const char *src_dir, const char *dst_dir)
{
  return rename(src_dir, dst_dir) == 0 ? 1 : 0;
}

static void sj_rm_rf_utf8(const char *dir_path)
{
  DIR *dp;
  struct dirent *de;

  if (!dir_path || !dir_path[0]) return;
  dp = opendir(dir_path);
  if (dp) {
    while ((de = readdir(dp)) != NULL) {
      char child[SJ_UPD_PATH_MAX];
      struct stat st;
      if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
      if (!sj_path_join(child, sizeof(child), dir_path, de->d_name)) continue;
      if (lstat(child, &st) == 0 && S_ISDIR(st.st_mode)) {
        sj_rm_rf_utf8(child);
      } else {
        unlink(child);
      }
    }
    closedir(dp);
  }
  rmdir(dir_path);
}

typedef int (*SjDirIterFn)(const char *entry_name, int is_dir, void *ud);

static void sj_list_dir_utf8(const char *dir_path, SjDirIterFn cb, void *ud)
{
  DIR *dp = opendir(dir_path);
  struct dirent *de;
  if (!dp) return;
  while ((de = readdir(dp)) != NULL) {
    char child[SJ_UPD_PATH_MAX];
    struct stat st;
    int is_dir;
    if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
    if (!sj_path_join(child, sizeof(child), dir_path, de->d_name)) continue;
    is_dir = (stat(child, &st) == 0 && S_ISDIR(st.st_mode)) ? 1 : 0;
    if (cb(de->d_name, is_dir, ud) != 0) break;
  }
  closedir(dp);
}

static size_t sj_get_steam_roots(char roots[2][SJ_UPD_PATH_MAX])
{
  const char *home = getenv("HOME");
  size_t count = 0;
  if (!home || !home[0]) return 0;
  if (sj_path_join(roots[count], SJ_UPD_PATH_MAX, home, ".local/share/Steam")) count++;
  if (sj_path_join(roots[count], SJ_UPD_PATH_MAX, home, ".steam/steam")) count++;
  return count;
}

#endif /* _WIN32 */

static int sj_mkdir_p_utf8(const char *dir_path)
{
  char tmp[SJ_UPD_PATH_MAX];
  size_t len, i;

  if (!dir_path || !dir_path[0]) return 0;
  if (sj_dir_exists(dir_path)) return 1;
  len = strlen(dir_path);
  if (len >= sizeof(tmp)) return 0;
  memcpy(tmp, dir_path, len + 1u);
  sj_trim_slashes(tmp);
  len = strlen(tmp);

  for (i = 1u; i < len; i++) {
    if (tmp[i] == '/' || tmp[i] == '\\') {
      char saved = tmp[i];
#if defined(_WIN32)
      if (i == 2u && tmp[1] == ':') continue;
#endif
      tmp[i] = '\0';
      if (tmp[0] && !sj_mkdir_single(tmp)) return 0;
      tmp[i] = saved;
    }
  }
  return sj_mkdir_single(tmp);
}

static int sj_verify_file_size_and_sha512(const char *file_path,
                                          uint64_t expected_size,
                                          const char *expected_hex)
{
  SjSha512Ctx ctx;
  uint8_t digest[64];
  uint64_t total = 0;

#if defined(_WIN32)
  wchar_t w[SJ_UPD_PATH_MAX];
  HANDLE h;
  uint8_t buf[65536];
  if (!sj_utf8_to_wide(file_path, w, SJ_UPD_PATH_MAX)) return 0;
  h = sj_open_shared(w, GENERIC_READ, OPEN_EXISTING);
  if (h == INVALID_HANDLE_VALUE) return 0;
  sj_sha512_init(&ctx);
  for (;;) {
    DWORD got = 0;
    if (!ReadFile(h, buf, sizeof(buf), &got, NULL)) {
      CloseHandle(h);
      return 0;
    }
    if (got == 0) break;
    total += (uint64_t)got;
    if (total > expected_size) {
      CloseHandle(h);
      return 0;
    }
    sj_sha512_update(&ctx, buf, (size_t)got);
  }
  CloseHandle(h);
#else
  FILE *fp = fopen(file_path, "rb");
  uint8_t buf[65536];
  if (!fp) return 0;
  sj_sha512_init(&ctx);
  for (;;) {
    size_t got = fread(buf, 1u, sizeof(buf), fp);
    if (got > 0) {
      total += (uint64_t)got;
      if (total > expected_size) {
        fclose(fp);
        return 0;
      }
      sj_sha512_update(&ctx, buf, got);
    }
    if (got < sizeof(buf)) {
      if (ferror(fp)) {
        fclose(fp);
        return 0;
      }
      break;
    }
  }
  fclose(fp);
#endif

  if (total != expected_size) return 0;
  sj_sha512_final(&ctx, digest);
  return sj_sha512_hex_eq(digest, expected_hex);
}

/* --- Persistent State File (`key=value\n`) ------------------------------- */

/* Lock a stable sibling, never the state inode that rename replaces.
   Staging takes .update.lock non-blocking, then the independent state lock.
   Health/close callbacks never wait for a download or a child self-test. */
static intptr_t sj_lock_file(const char *path, int wait)
{
#if defined(_WIN32)
  wchar_t wide[SJ_UPD_PATH_MAX];
  OVERLAPPED ov = {0};
  HANDLE h;
  if (!sj_utf8_to_wide(path, wide, SJ_UPD_PATH_MAX)) return -1;
  h = sj_open_shared(wide, GENERIC_READ | GENERIC_WRITE, OPEN_ALWAYS);
  if (h == INVALID_HANDLE_VALUE) return -1;
  if (LockFileEx(h, LOCKFILE_EXCLUSIVE_LOCK | (wait ? 0 : LOCKFILE_FAIL_IMMEDIATELY),
                 0, 1, 0, &ov)) return (intptr_t)h;
  CloseHandle(h);
#else
  int fd = open(path, O_RDWR | O_CLOEXEC | O_CREAT | O_NOFOLLOW, 0600);
  if (fd < 0) return -1;
  do {
    if (!flock(fd, LOCK_EX | (wait ? 0 : LOCK_NB))) return fd;
  } while (errno == EINTR);
  close(fd);
#endif
  return -1;
}

void sj_updater_unlock(intptr_t lock)
{
  if (lock == -1) return;
#if defined(_WIN32)
  OVERLAPPED ov = {0};
  UnlockFileEx((HANDLE)lock, 0, 1, 0, &ov);
  CloseHandle((HANDLE)lock);
#else
  close((int)lock);
#endif
}

intptr_t sj_updater_try_lock_utf8(const char *dir)
{
  char path[SJ_UPD_PATH_MAX];
  if (!sj_mkdir_p_utf8(dir) || !sj_path_join(path, sizeof(path), dir, ".update.lock")) return -1;
  return sj_lock_file(path, 0);
}

void sj_updater_state_init(SjUpdaterState *st)
{
  if (st) memset(st, 0, sizeof(*st));
}

int sj_updater_state_load_utf8(const char *state_file_path, SjUpdaterState *out_st)
{
  uint8_t *raw;
  size_t len = 0, pos = 0;

  if (!out_st) return 0;
  sj_updater_state_init(out_st);
  if (!state_file_path || !state_file_path[0]) return 0;

  raw = sj_read_file_bounded(state_file_path, 65536u, &len);
  if (!raw) return 0;
  if (!len || memchr(raw, 0, len)) goto invalid;

  while (pos < len) {
    size_t line_start = pos;
    size_t line_end, eq;
    char key[64], val[128];
    size_t klen, vlen;

    while (pos < len && raw[pos] != '\n') pos++;
    line_end = pos;
    if (pos < len && raw[pos] == '\n') pos++;
    if (line_end > line_start && raw[line_end - 1u] == '\r') line_end--;

    while (line_start < line_end && (raw[line_start] == ' ' || raw[line_start] == '\t')) {
      line_start++;
    }
    if (line_start >= line_end || raw[line_start] == '#') continue;

    eq = line_start;
    while (eq < line_end && raw[eq] != '=') eq++;
    if (eq >= line_end) goto invalid;

    klen = eq - line_start;
    vlen = line_end - (eq + 1u);
    if (klen == 0 || klen >= sizeof(key) || vlen >= sizeof(val) ||
        memchr(raw + line_start, '\r', line_end - line_start)) goto invalid;

    memcpy(key, raw + line_start, klen);
    key[klen] = '\0';
    memcpy(val, raw + eq + 1u, vlen);
    val[vlen] = '\0';

    if (strcmp(key, "primary_revoked") == 0) {
      if (strcmp(val, "0") && strcmp(val, "1")) goto invalid;
      out_st->primary_revoked |= val[0] == '1';
    } else if (strcmp(key, "install_source") == 0) {
      if (vlen >= sizeof(out_st->install_source)) goto invalid;
      memcpy(out_st->install_source, val, vlen + 1u);
    } else if (strcmp(key, "active_version") == 0) {
      if (vlen && !sj_semver_is_valid(val)) goto invalid;
      memcpy(out_st->active_version, val, vlen + 1u);
    } else if (strcmp(key, "rejected_client") == 0) {
      if (vlen && !sj_semver_is_valid(val)) goto invalid;
      memcpy(out_st->rejected_client, val, vlen + 1u);
    } else if (strcmp(key, "rejected_server") == 0) {
      if (vlen && !sj_semver_is_valid(val)) goto invalid;
      memcpy(out_st->rejected_server, val, vlen + 1u);
    } else if (strcmp(key, "pending_client_pid") == 0) {
      uint64_t u = 0;
      if (!sj_parse_u64_strict(val, &u) || u > UINT32_MAX) goto invalid;
      out_st->pending_client_pid = (uint32_t)u;
    } else if (strcmp(key, "pending_client_ver") == 0) {
      if (vlen && !sj_semver_is_valid(val)) goto invalid;
      memcpy(out_st->pending_client_ver, val, vlen + 1u);
    } else if (strcmp(key, "strikes_client") == 0) {
      uint64_t u = 0;
      if (!sj_parse_u64_strict(val, &u) || u > 1000u) goto invalid;
      out_st->strikes_client = (int)u;
    } else if (strcmp(key, "strikes_client_ver") == 0) {
      if (vlen && !sj_semver_is_valid(val)) goto invalid;
      memcpy(out_st->strikes_client_ver, val, vlen + 1u);
    } else if (strcmp(key, "pending_server_pid") == 0) {
      uint64_t u = 0;
      if (!sj_parse_u64_strict(val, &u) || u > UINT32_MAX) goto invalid;
      out_st->pending_server_pid = (uint32_t)u;
    } else if (strcmp(key, "pending_server_ver") == 0) {
      if (vlen && !sj_semver_is_valid(val)) goto invalid;
      memcpy(out_st->pending_server_ver, val, vlen + 1u);
    } else if (strcmp(key, "strikes_server") == 0) {
      uint64_t u = 0;
      if (!sj_parse_u64_strict(val, &u) || u > 1000u) goto invalid;
      out_st->strikes_server = (int)u;
    } else if (strcmp(key, "strikes_server_ver") == 0) {
      if (vlen && !sj_semver_is_valid(val)) goto invalid;
      memcpy(out_st->strikes_server_ver, val, vlen + 1u);
    } else if (strcmp(key, "last_remote_check_sec") == 0) {
      uint64_t u = 0;
      if (!sj_parse_u64_strict(val, &u)) goto invalid;
      out_st->last_remote_check_sec = u;
    }
  }

  free(raw);
  return 1;

invalid:
  free(raw);
  sj_updater_state_init(out_st);
  return 0;
}

static int sj_state_missing(const char *path)
{
#if defined(_WIN32)
  wchar_t wide[SJ_UPD_PATH_MAX];
  return sj_utf8_to_wide(path, wide, SJ_UPD_PATH_MAX) &&
         GetFileAttributesW(wide) == INVALID_FILE_ATTRIBUTES &&
         GetLastError() == ERROR_FILE_NOT_FOUND;
#else
  struct stat st;
  return lstat(path, &st) != 0 && errno == ENOENT;
#endif
}

static intptr_t sj_state_begin(const char *path, SjUpdaterState *st)
{
  char parent[SJ_UPD_PATH_MAX], lock_path[SJ_UPD_PATH_MAX];
  intptr_t lock;
  int n;
  if (!path || !*path) return -1;
  n = snprintf(lock_path, sizeof(lock_path), "%s.lock", path);
  if (n <= 0 || (size_t)n >= sizeof(lock_path)) return -1;
  sj_path_dirname(path, parent, sizeof(parent));
  if (parent[0] && !sj_mkdir_p_utf8(parent)) return -1;
  lock = sj_lock_file(lock_path, 1);
  if (lock != -1 && !sj_updater_state_load_utf8(path, st) && !sj_state_missing(path)) {
    sj_updater_unlock(lock);
    return -1;
  }
  return lock;
}

static int sj_state_write_locked(const char *state_file_path, const SjUpdaterState *st,
                                 SjWriteMode mode)
{
  char buf[2048];
  char last_sec_str[32];
  int n;
  const char *versions[] = { st->active_version, st->rejected_client, st->rejected_server,
                             st->pending_client_ver, st->pending_server_ver,
                             st->strikes_client_ver, st->strikes_server_ver };
  for (size_t i = 0; i < sizeof(versions)/sizeof(*versions); ++i) {
    if (versions[i][0] && !sj_semver_is_valid(versions[i])) return 0;
  }
  if (!memchr(st->install_source, 0, sizeof(st->install_source)) ||
      strpbrk(st->install_source, "\r\n") || st->strikes_client < 0 || st->strikes_server < 0 ||
      st->strikes_client > 1000 || st->strikes_server > 1000) return 0;
  sj_u64_to_str(st->last_remote_check_sec, last_sec_str);

  n = snprintf(buf, sizeof(buf),
               "primary_revoked=%d\n"
               "install_source=%s\n"
               "active_version=%s\n"
               "rejected_client=%s\n"
               "rejected_server=%s\n"
               "pending_client_pid=%u\n"
               "pending_client_ver=%s\n"
               "strikes_client=%d\n"
               "strikes_client_ver=%s\n"
               "pending_server_pid=%u\n"
               "pending_server_ver=%s\n"
               "strikes_server=%d\n"
               "strikes_server_ver=%s\n"
               "last_remote_check_sec=%s\n",
               st->primary_revoked ? 1 : 0,
               st->install_source, st->active_version, st->rejected_client, st->rejected_server,
               (unsigned)st->pending_client_pid, st->pending_client_ver,
               st->strikes_client, st->strikes_client_ver,
               (unsigned)st->pending_server_pid, st->pending_server_ver,
               st->strikes_server, st->strikes_server_ver,
               last_sec_str);
  if (n <= 0 || (size_t)n >= sizeof(buf)) return 0;

#ifdef SJ_TEST_FIXTURES
  if (mode == SJ_ROOT_COMMIT) {
    const char *fail = getenv("SJ_TEST_FAIL_PROMOTION_AT");
    if (fail && !strcmp(fail, "StarveJIT/updater.state")) return 0;
  }
#endif
  /* A pending-only rewrite must not replace a durable policy record with
     an unsynced inode. Strike resets are explicitly durable at the caller. */
  if (mode == SJ_PENDING_ONLY && (st->primary_revoked || st->rejected_client[0] ||
      st->rejected_server[0] || st->strikes_client || st->strikes_server))
    mode = SJ_DURABLE;
  return sj_write_atomic_file(state_file_path, (const uint8_t *)buf, (size_t)n, mode);
}

int sj_updater_state_save_utf8(const char *path, const SjUpdaterState *st)
{
  SjUpdaterState disk, saved;
  intptr_t lock;
  int ok;
  if (!st) return 0;
  lock = sj_state_begin(path, &disk);
  if (lock == -1) return 0;
  saved = *st;
  saved.primary_revoked |= disk.primary_revoked;
  ok = sj_state_write_locked(path, &saved, SJ_DURABLE);
  sj_updater_unlock(lock);
  return ok;
}

int sj_updater_worker_state_utf8(const char *path, SjUpdaterState *out,
                                  const SjUpdaterState *changes)
{
  SjUpdaterState st;
  int ok = 1;
  intptr_t lock;
  if (!out) return 0;
  lock = sj_state_begin(path, &st);
  if (lock == -1) return 0;
  if (changes) {
    st.primary_revoked |= changes->primary_revoked;
    if (changes->last_remote_check_sec > st.last_remote_check_sec)
      st.last_remote_check_sec = changes->last_remote_check_sec;
    if (changes->active_version[0] &&
        (!st.active_version[0] || sj_semver_cmp(changes->active_version, st.active_version) > 0))
      memcpy(st.active_version, changes->active_version, sizeof(st.active_version));
    if (changes->rejected_client[0])
      memcpy(st.rejected_client, changes->rejected_client, sizeof(st.rejected_client));
    if (changes->rejected_server[0])
      memcpy(st.rejected_server, changes->rejected_server, sizeof(st.rejected_server));
    ok = sj_state_write_locked(path, &st, SJ_DURABLE);
  }
  if (ok) *out = st;
  sj_updater_unlock(lock);
  return ok;
}

int sj_updater_commit_root_utf8(const char *path, const char *version,
                                int is_client, int verified_revoked)
{
  SjUpdaterState st;
  intptr_t lock;
  int ok = 0;
  if (!version || !sj_semver_is_valid(version)) return 0;
  lock = sj_state_begin(path, &st);
  if (lock == -1) return 0;
  /* A concurrent boot can reject this version or rotate trust while the
     reporter prepares the snapshot. Check and commit under the same lock. */
  if (st.primary_revoked == verified_revoked &&
      strcmp(is_client ? st.rejected_client : st.rejected_server, version) &&
      (!st.active_version[0] || sj_semver_cmp(st.active_version, version) <= 0)) {
    strcpy(st.active_version, version);
    ok = sj_state_write_locked(path, &st, SJ_ROOT_COMMIT);
  }
  sj_updater_unlock(lock);
  return ok;
}

int sj_updater_is_enabled_utf8(const char *starvejit_dir)
{
  const char *env = getenv("STARVEJIT_AUTO_UPDATE");
  if (env && env[0]) {
    if (strcmp(env, "0") == 0 ||
        sj_ascii_strcasecmp(env, "false") == 0 ||
        sj_ascii_strcasecmp(env, "off") == 0 ||
        sj_ascii_strcasecmp(env, "no") == 0) {
      return 0;
    }
  }
  if (starvejit_dir && starvejit_dir[0]) {
    char sentinel[SJ_UPD_PATH_MAX];
    if (sj_path_join(sentinel, sizeof(sentinel), starvejit_dir, "updates.disabled") &&
        sj_path_exists_any(sentinel)) {
      return 0;
    }
  }
  return 1;
}

/* --- Steam `libraryfolders.vdf` App 322330 Discovery (Zero Dead-Drive Wake) */

typedef struct SjVdfCur {
  const char *cur;
  const char *end;
} SjVdfCur;

static int sj_vdf_next_token(SjVdfCur *v, char *tok, size_t cap, int *is_quoted)
{
  *is_quoted = 0;
  for (;;) {
    while (v->cur < v->end) {
      unsigned char c = (unsigned char)*v->cur;
      if (c == ' ' || c == '\t' || c == '\r' || c == '\n') v->cur++;
      else break;
    }
    if (v->cur >= v->end) return 0;
    if (v->end - v->cur >= 2 && v->cur[0] == '/' && v->cur[1] == '/') {
      while (v->cur < v->end && *v->cur != '\n') v->cur++;
      continue;
    }
    break;
  }

  if (*v->cur == '{' || *v->cur == '}') {
    if (cap < 2u) return 0;
    tok[0] = *v->cur++;
    tok[1] = '\0';
    return 1;
  }
  if (*v->cur == '"') {
    size_t n = 0;
    *is_quoted = 1;
    v->cur++;
    while (v->cur < v->end) {
      char c = *v->cur++;
      if (c == '"') {
        tok[n] = '\0';
        return 1;
      }
      if (c == '\\' && v->cur < v->end) {
        char esc = *v->cur++;
        if (esc == '\\' || esc == '"') c = esc;
        else if (esc == 'n') c = '\n';
        else if (esc == 't') c = '\t';
        else c = esc;
      }
      if (n + 1u >= cap) return 0;
      tok[n++] = c;
    }
    return 0;
  }
  return 0;
}

static int sj_vdf_skip_block(SjVdfCur *v)
{
  int depth = 1;
  char tok[256];
  int quoted = 0;
  while (depth > 0 && sj_vdf_next_token(v, tok, sizeof(tok), &quoted)) {
    if (!quoted) {
      if (tok[0] == '{') depth++;
      else if (tok[0] == '}') depth--;
    }
  }
  return depth == 0 ? 1 : 0;
}

/* Parse libraryfolders.vdf and return ONLY the library path whose "apps" mentions "322330" */
static int sj_vdf_find_app_library(const char *vdf_path,
                                   const char *app_id,
                                   char *out_lib_path,
                                   size_t out_cap)
{
  size_t len = 0;
  uint8_t *raw = sj_read_file_bounded(vdf_path, SJ_VDF_MAX_BYTES, &len);
  SjVdfCur v;
  char tok[SJ_UPD_PATH_MAX];
  int quoted = 0;

  if (!raw) return 0;
  v.cur = (const char *)raw;
  v.end = (const char *)raw + len;

  /* Root key ("libraryfolders" or "LibraryFolders") + '{' */
  if (!sj_vdf_next_token(&v, tok, sizeof(tok), &quoted) || !quoted ||
      sj_ascii_strcasecmp(tok, "libraryfolders") != 0 ||
      !sj_vdf_next_token(&v, tok, sizeof(tok), &quoted) || quoted || tok[0] != '{') {
    free(raw);
    return 0;
  }

  while (sj_vdf_next_token(&v, tok, sizeof(tok), &quoted)) {
    char val[SJ_UPD_PATH_MAX];
    int vq = 0;
    if (!quoted && tok[0] == '}') break;
    if (!quoted) continue;

    if (!sj_vdf_next_token(&v, val, sizeof(val), &vq)) break;
    if (vq) continue; /* simple key-value inside root */
    if (val[0] != '{') continue;

    /* Inside a numbered library entry block: scan "path" and "apps" */
    {
      char lib_path[SJ_UPD_PATH_MAX];
      int has_app = 0;
      lib_path[0] = '\0';

      while (sj_vdf_next_token(&v, tok, sizeof(tok), &quoted)) {
        if (!quoted && tok[0] == '}') break;
        if (!quoted) continue;

        if (sj_ascii_strcasecmp(tok, "path") == 0) {
          if (!sj_vdf_next_token(&v, lib_path, sizeof(lib_path), &vq) || !vq) break;
        } else if (sj_ascii_strcasecmp(tok, "apps") == 0) {
          if (!sj_vdf_next_token(&v, val, sizeof(val), &vq) || vq || val[0] != '{') break;
          while (sj_vdf_next_token(&v, tok, sizeof(tok), &quoted)) {
            if (!quoted && tok[0] == '}') break;
            if (!quoted) continue;
            if (!sj_vdf_next_token(&v, val, sizeof(val), &vq)) break;
            if (vq) {
              if (strcmp(tok, app_id) == 0) has_app = 1;
            } else if (val[0] == '{') {
              sj_vdf_skip_block(&v);
            }
          }
        } else {
          if (!sj_vdf_next_token(&v, val, sizeof(val), &vq)) break;
          if (!vq && val[0] == '{') sj_vdf_skip_block(&v);
        }
      }

      if (has_app && lib_path[0] != '\0' && strlen(lib_path) < out_cap) {
        sj_trim_slashes(lib_path);
        memcpy(out_lib_path, lib_path, strlen(lib_path) + 1u);
        free(raw);
        return 1;
      }
    }
  }

  free(raw);
  return 0;
}

static int sj_find_steamapps_via_vdf(char *out_steamapps, size_t out_cap)
{
  char roots[2][SJ_UPD_PATH_MAX];
  size_t n = sj_get_steam_roots(roots);
  size_t i;

  for (i = 0; i < n; i++) {
    char vdf[SJ_UPD_PATH_MAX];
    char lib[SJ_UPD_PATH_MAX];
    if (sj_path_join(vdf, sizeof(vdf), roots[i], "steamapps/libraryfolders.vdf") &&
        sj_vdf_find_app_library(vdf, SJ_UPDATER_STEAM_APP_ID, lib, sizeof(lib))) {
      if (sj_path_join(out_steamapps, out_cap, lib, "steamapps")) return 1;
    }
    if (sj_path_join(vdf, sizeof(vdf), roots[i], "config/libraryfolders.vdf") &&
        sj_vdf_find_app_library(vdf, SJ_UPDATER_STEAM_APP_ID, lib, sizeof(lib))) {
      if (sj_path_join(out_steamapps, out_cap, lib, "steamapps")) return 1;
    }
  }
  return 0;
}

/* --- Confirmed Workshop Unsubscribe Dormancy ----------------------------- */

/* Steam replaces the ACF while the game starts. A partial root object is
   never evidence of unsubscription, even if it already contains the app ID. */
int sj_updater_acf_unsubscribed(const uint8_t *data, size_t size)
{
  SjVdfCur v;
  char tok[SJ_UPD_PATH_MAX];
  int quoted, saw_app = 0, saw_installed = 0;
  if (!data || size < 64u || size > SJ_VDF_MAX_BYTES || memchr(data, 0, size)) return 0;
  v.cur = (const char *)data;
  v.end = v.cur + size;
  if (!sj_vdf_next_token(&v, tok, sizeof(tok), &quoted) || !quoted ||
      sj_ascii_strcasecmp(tok, "AppWorkshop") ||
      !sj_vdf_next_token(&v, tok, sizeof(tok), &quoted) || quoted || tok[0] != '{') return 0;
  for (;;) {
    if (!sj_vdf_next_token(&v, tok, sizeof(tok), &quoted)) return 0;
    if (!quoted) {
      if (tok[0] != '}') return 0;
      break;
    }
    int app = !sj_ascii_strcasecmp(tok, "appid");
    int installed = !sj_ascii_strcasecmp(tok, "WorkshopItemsInstalled");
    if (!sj_vdf_next_token(&v, tok, sizeof(tok), &quoted)) return 0;
    if (app) {
      if (!quoted || strcmp(tok, SJ_UPDATER_STEAM_APP_ID)) return 0;
      saw_app = 1;
    } else if (!quoted) {
      if (tok[0] != '{' || !sj_vdf_skip_block(&v)) return 0;
      if (installed) saw_installed = 1;
    } else if (installed) return 0;
  }
  while (v.cur != v.end && strchr(" \t\r\n", *v.cur)) ++v.cur;
  if (v.cur != v.end || !saw_app || !saw_installed) return 0;
  for (size_t i = 0; i + sizeof(SJ_UPDATER_WORKSHOP_ITEM_ID) - 1u <= size; ++i)
    if (!memcmp(data + i, SJ_UPDATER_WORKSHOP_ITEM_ID, sizeof(SJ_UPDATER_WORKSHOP_ITEM_ID) - 1u))
      return 0;
  return 1;
}

static int sj_is_confirmed_workshop_unsubscribed(const char *bin_dir)
{
  char steamapps[SJ_UPD_PATH_MAX];
  char acf_path[SJ_UPD_PATH_MAX];
  char ws_dir[SJ_UPD_PATH_MAX];
  int found_acf = 0;
  size_t acf_len = 0;
  uint8_t *acf_raw;
  int dormant = 0;

  /* Check <bin_dir>/../../appworkshop_322330.acf and <bin_dir>/../../../appworkshop_322330.acf */
  if (sj_path_up_unresolved(bin_dir, 2u, steamapps, sizeof(steamapps)) &&
      sj_path_join(acf_path, sizeof(acf_path), steamapps, "appworkshop_322330.acf") &&
      sj_file_exists(acf_path)) {
    found_acf = 1;
  } else if (sj_path_up_unresolved(bin_dir, 3u, steamapps, sizeof(steamapps)) &&
             sj_path_join(acf_path, sizeof(acf_path), steamapps, "appworkshop_322330.acf") &&
             sj_file_exists(acf_path)) {
    found_acf = 1;
  } else if (sj_find_steamapps_via_vdf(steamapps, sizeof(steamapps)) &&
             sj_path_join(acf_path, sizeof(acf_path), steamapps, "appworkshop_322330.acf") &&
             sj_file_exists(acf_path)) {
    found_acf = 1;
  }

  if (!found_acf) return 0;

  acf_raw = sj_read_file_bounded(acf_path, SJ_VDF_MAX_BYTES, &acf_len);
  if (!acf_raw) return 0;
  if (sj_updater_acf_unsubscribed(acf_raw, acf_len)) {
    if (sj_path_join(ws_dir, sizeof(ws_dir), steamapps,
                     "workshop/content/" SJ_UPDATER_STEAM_APP_ID "/" SJ_UPDATER_WORKSHOP_ITEM_ID) &&
        !sj_path_exists_any(ws_dir)) {
      dormant = 1;
    }
  }

  free(acf_raw);
  return dormant;
}

/* --- Local Workshop 3853257361 Discovery & Instant Staging --------------- */

static int sj_is_safe_single_name(const char *s)
{
  size_t i;
  if (!s || !s[0]) return 0;
  if (strcmp(s, ".") == 0 || strcmp(s, "..") == 0) return 0;
  for (i = 0; s[i]; i++) {
    unsigned char c = (unsigned char)s[i];
    if (c < 0x20u || c == '/' || c == '\\' || c == ':') return 0;
  }
  return 1;
}

typedef struct SjUgcScanCtx {
  const char *ugc_mods_root;
  const char *cluster_name;
  char        found[SJ_UPD_PATH_MAX];
  unsigned    scanned;
} SjUgcScanCtx;

static int sj_ugc_shard_cb(const char *shard_name, int is_dir, void *ud)
{
  SjUgcScanCtx *ctx = (SjUgcScanCtx *)ud;
  char cand[SJ_UPD_PATH_MAX];
  int n;
  if (!is_dir || !sj_is_safe_single_name(shard_name)) return 0;
  if (++ctx->scanned > 32u) return 1;
  n = snprintf(cand, sizeof(cand), "%s/%s/%s/content/" SJ_UPDATER_STEAM_APP_ID "/" SJ_UPDATER_WORKSHOP_ITEM_ID,
               ctx->ugc_mods_root, ctx->cluster_name, shard_name);
  if (n > 0 && (size_t)n < sizeof(cand) && sj_dir_exists(cand)) {
    memcpy(ctx->found, cand, (size_t)n + 1u);
    return 1;
  }
  return 0;
}

static int sj_ugc_cluster_cb(const char *cluster_name, int is_dir, void *ud)
{
  SjUgcScanCtx *ctx = (SjUgcScanCtx *)ud;
  char cluster_dir[SJ_UPD_PATH_MAX];
  if (!is_dir || !sj_is_safe_single_name(cluster_name)) return 0;
  if (ctx->scanned > 32u) return 1;
  if (!sj_path_join(cluster_dir, sizeof(cluster_dir), ctx->ugc_mods_root, cluster_name)) return 0;
  ctx->cluster_name = cluster_name;
  sj_list_dir_utf8(cluster_dir, sj_ugc_shard_cb, ctx);
  return ctx->found[0] != '\0' ? 1 : 0;
}

static int sj_discover_local_workshop(const char *bin_dir,
                                      const char *ugc_dir_arg,
                                      const char *cluster_arg,
                                      const char *shard_arg,
                                      char *out_ws_dir,
                                      size_t out_cap)
{
  char cand[SJ_UPD_PATH_MAX];
  char up_dir[SJ_UPD_PATH_MAX];

  /* 1. Explicit ugc_dir_arg */
  if (ugc_dir_arg && ugc_dir_arg[0]) {
    if (sj_path_join(cand, sizeof(cand), ugc_dir_arg,
                     "content/" SJ_UPDATER_STEAM_APP_ID "/" SJ_UPDATER_WORKSHOP_ITEM_ID) &&
        sj_dir_exists(cand)) {
      if (strlen(cand) < out_cap) {
        memcpy(out_ws_dir, cand, strlen(cand) + 1u);
        return 1;
      }
    }
    if (sj_path_join(cand, sizeof(cand), ugc_dir_arg, SJ_UPDATER_WORKSHOP_ITEM_ID) &&
        sj_dir_exists(cand)) {
      if (strlen(cand) < out_cap) {
        memcpy(out_ws_dir, cand, strlen(cand) + 1u);
        return 1;
      }
    }
  }

  /* 2. <bin_dir>/../../../workshop/content/322330/3853257361 (unresolved so junctions work) */
  if (sj_path_up_unresolved(bin_dir, 3u, up_dir, sizeof(up_dir)) &&
      sj_path_join(cand, sizeof(cand), up_dir,
                   "workshop/content/" SJ_UPDATER_STEAM_APP_ID "/" SJ_UPDATER_WORKSHOP_ITEM_ID) &&
      sj_dir_exists(cand)) {
    if (strlen(cand) < out_cap) {
      memcpy(out_ws_dir, cand, strlen(cand) + 1u);
      return 1;
    }
  }
  if (sj_path_up_unresolved(bin_dir, 2u, up_dir, sizeof(up_dir)) &&
      sj_path_join(cand, sizeof(cand), up_dir,
                   "workshop/content/" SJ_UPDATER_STEAM_APP_ID "/" SJ_UPDATER_WORKSHOP_ITEM_ID) &&
      sj_dir_exists(cand)) {
    if (strlen(cand) < out_cap) {
      memcpy(out_ws_dir, cand, strlen(cand) + 1u);
      return 1;
    }
  }

  /* 3. <bin_dir>/../ugc_mods/<cluster>/<shard>/content/322330/3853257361 */
  if (sj_path_up_unresolved(bin_dir, 1u, up_dir, sizeof(up_dir))) {
    char ugc_mods[SJ_UPD_PATH_MAX];
    if (sj_path_join(ugc_mods, sizeof(ugc_mods), up_dir, "ugc_mods")) {
      if (cluster_arg && cluster_arg[0] && shard_arg && shard_arg[0] &&
          sj_is_safe_single_name(cluster_arg) && sj_is_safe_single_name(shard_arg)) {
        int n = snprintf(cand, sizeof(cand),
                         "%s/%s/%s/content/" SJ_UPDATER_STEAM_APP_ID "/" SJ_UPDATER_WORKSHOP_ITEM_ID,
                         ugc_mods, cluster_arg, shard_arg);
        if (n > 0 && (size_t)n < sizeof(cand) && sj_dir_exists(cand) && (size_t)n < out_cap) {
          memcpy(out_ws_dir, cand, (size_t)n + 1u);
          return 1;
        }
      } else if (sj_dir_exists(ugc_mods)) {
        SjUgcScanCtx uctx;
        memset(&uctx, 0, sizeof(uctx));
        uctx.ugc_mods_root = ugc_mods;
        if (cluster_arg && cluster_arg[0] && sj_is_safe_single_name(cluster_arg)) {
          sj_ugc_cluster_cb(cluster_arg, 1, &uctx);
        } else {
          sj_list_dir_utf8(ugc_mods, sj_ugc_cluster_cb, &uctx);
        }
        if (uctx.found[0] && strlen(uctx.found) < out_cap) {
          memcpy(out_ws_dir, uctx.found, strlen(uctx.found) + 1u);
          return 1;
        }
      }
    }
  }

  /* 4. Steam root -> steamapps/libraryfolders.vdf -> ONLY App 322330 library */
  if (sj_find_steamapps_via_vdf(up_dir, sizeof(up_dir)) &&
      sj_path_join(cand, sizeof(cand), up_dir,
                   "workshop/content/" SJ_UPDATER_STEAM_APP_ID "/" SJ_UPDATER_WORKSHOP_ITEM_ID) &&
      sj_dir_exists(cand)) {
    if (strlen(cand) < out_cap) {
      memcpy(out_ws_dir, cand, strlen(cand) + 1u);
      return 1;
    }
  }

  return 0;
}

/* A warm boot commonly sees the identical Workshop and staged pairs.
   Remember only the authenticated bytes for this invocation. */
typedef struct SjBootPair {
  uint8_t *json;
  uint8_t *sig;
  size_t json_len, sig_len;
  int revoked;
  char version[32];
} SjBootPair;

static void sj_pair_free(SjBootPair *pair)
{
  free(pair->json);
  free(pair->sig);
}

static int sj_pair_read(SjBootPair *pair, const char *dir)
{
  char path[SJ_UPD_PATH_MAX];
  if (!sj_path_join(path, sizeof(path), dir, "manifest.json")) return 0;
  pair->json = sj_read_file_bounded(path, SJ_MANIFEST_MAX_BYTES, &pair->json_len);
  if (!pair->json || !pair->json_len ||
      !sj_path_join(path, sizeof(path), dir, "manifest.json.minisig")) return 0;
  pair->sig = sj_read_file_bounded(path, SJ_MINISIG_MAX_BYTES, &pair->sig_len);
  return pair->sig && pair->sig_len && !memchr(pair->sig, 0, pair->sig_len);
}

typedef struct SjEngineScanCtx {
  const SjBootPair *workshop;
  const char *state_path;
  SjUpdaterState *state;
  int state_error;
  const char *engines_root;
  const char *self_version;
  const char *rejected_ver;
  int         ignore_rejected;
  int         has_best;
  int         best_is_chained;
  char        best_ver[32];
  char        best_path[SJ_UPD_PATH_MAX];
} SjEngineScanCtx;

/* Called under the state lock for selection. Version directories are
   published atomically after file verification. Never select unsigned
   leftovers or a primary-signed stage after a rotation. */
static int sj_staged_manifest_matches(SjEngineScanCtx *ctx, const char *dir, const char *ver)
{
  SjBootPair pair = {0};
  const SjBootPair *ws = ctx->workshop;
  SjUpdaterManifest manifest;
  int revoked = ctx->state->primary_revoked;
  int ok = 0;
  if (!sj_pair_read(&pair, dir)) goto done;
  if (ws && !strcmp(ws->version, ver) && ws->revoked == revoked &&
      ws->json_len == pair.json_len && ws->sig_len == pair.sig_len &&
      !memcmp(ws->json, pair.json, pair.json_len) && !memcmp(ws->sig, pair.sig, pair.sig_len)) {
    ok = 1;
    goto done;
  }
  ok = sj_updater_verify_and_parse_manifest(pair.json, pair.json_len,
                                            (const char *)pair.sig, &revoked, &manifest);
  if (revoked && !ctx->state->primary_revoked) {
    ctx->state->primary_revoked = 1;
    if (!sj_state_write_locked(ctx->state_path, ctx->state, SJ_DURABLE)) ctx->state_error = 1;
    /* Earlier choices may have been signed by the primary. */
    ctx->best_is_chained = 0;
    ctx->has_best = strcmp(ctx->rejected_ver, ctx->self_version) != 0;
    strcpy(ctx->best_ver, ctx->self_version);
  }
  if (!ok || strcmp(manifest.version, ver)) ok = 0;
#if defined(_WIN32)
  else ok = manifest.win64.present;
#else
  else ok = manifest.linux64.present;
#endif
done:
  sj_pair_free(&pair);
  return ok;
}

static int sj_engine_scan_cb(const char *entry_name, int is_dir, void *ud)
{
  SjEngineScanCtx *ctx = (SjEngineScanCtx *)ud;
  char ver_dir[SJ_UPD_PATH_MAX];
  char eng_bin[SJ_UPD_PATH_MAX];

  if (!is_dir || !sj_semver_is_valid(entry_name)) return 0;
  if (!ctx->ignore_rejected && ctx->rejected_ver && ctx->rejected_ver[0] &&
      strcmp(entry_name, ctx->rejected_ver) == 0) {
    return 0;
  }
  if (!sj_path_join(ver_dir, sizeof(ver_dir), ctx->engines_root, entry_name) ||
      !sj_path_join(eng_bin, sizeof(eng_bin), ver_dir, SJ_ENGINE_BIN_NAME) ||
      !sj_file_exists(eng_bin)) {
    return 0;
  }

  if (ctx->ignore_rejected) {
    if (ctx->state->primary_revoked && !sj_staged_manifest_matches(ctx, ver_dir, entry_name))
      return 0;
    if (!ctx->has_best || sj_semver_cmp(entry_name, ctx->best_ver) > 0) {
      ctx->has_best = 1;
      snprintf(ctx->best_ver, sizeof(ctx->best_ver), "%s", entry_name);
    }
    return 0;
  }

  /* Prefer embedded self_version on equal semver; pick staged engine if strictly newer */
  if (strcmp(entry_name, ctx->self_version) == 0) return 0;
  if (sj_semver_cmp(entry_name, ctx->self_version) <= 0) return 0;
  if (!sj_staged_manifest_matches(ctx, ver_dir, entry_name) || ctx->state_error)
    return ctx->state_error;

  if (!ctx->has_best || sj_semver_cmp(entry_name, ctx->best_ver) > 0) {
    ctx->has_best = 1;
    ctx->best_is_chained = 1;
    snprintf(ctx->best_ver, sizeof(ctx->best_ver), "%s", entry_name);
    snprintf(ctx->best_path, sizeof(ctx->best_path), "%s", eng_bin);
#if defined(_WIN32)
    sj_win_backslashes(ctx->best_path);
#endif
  }
  return 0;
}

#if defined(_WIN32)
/* The Windows injector can chain-load a new Workshop DLL on the very
   first boot. Use the installed reporter, never the downloaded executable.
   Linux root replacement is gated by the worker before the next exec. */
static DWORD sj_boot_self_test(const wchar_t *reporter, const char *engine,
                               const wchar_t *target, int require_match)
{
  wchar_t dll[SJ_UPD_PATH_MAX], cmd[3u * SJ_UPD_PATH_MAX + 64u];
  STARTUPINFOW si = {0};
  PROCESS_INFORMATION pi;
  DWORD code = 1;
  int n;
  if (!sj_utf8_to_wide(engine, dll, SJ_UPD_PATH_MAX)) return 1;
  n = swprintf(cmd, sizeof(cmd)/sizeof(*cmd), L"\"%ls\" --self-test \"%ls\" \"%ls\"%ls",
               reporter, dll, target, require_match ? L" --require-match" : L"");
  if (n <= 0 || (size_t)n >= sizeof(cmd)/sizeof(*cmd)) return 1;
  si.cb = sizeof(si);
  if (!CreateProcessW(reporter, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
    return 1;
  if (WaitForSingleObject(pi.hProcess, 5000) == WAIT_OBJECT_0) {
    if (!GetExitCodeProcess(pi.hProcess, &code)) code = 1;
  } else {
    TerminateProcess(pi.hProcess, 99);
    WaitForSingleObject(pi.hProcess, 1000);
  }
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return code;
}

static int sj_boot_candidate_ok(const char *dir, const char *candidate)
{
  char path[SJ_UPD_PATH_MAX];
  wchar_t reporter[SJ_UPD_PATH_MAX], target[SJ_UPD_PATH_MAX];
  DWORD current, n = GetModuleFileNameW(NULL, target, SJ_UPD_PATH_MAX);
  if (!n || n >= SJ_UPD_PATH_MAX ||
      !sj_path_join(path, sizeof(path), dir, "StarveJITReporter.exe") ||
      !sj_utf8_to_wide(path, reporter, SJ_UPD_PATH_MAX) ||
      !sj_path_join(path, sizeof(path), dir, "../dbghelp.dll")) return 0;
  current = sj_boot_self_test(reporter, path, target, 1);
  if (current != 0 && current != SJ_UPDATER_SELF_TEST_NO_MATCH) return 0;
  return sj_boot_self_test(reporter, candidate, target, current == 0) == 0;
}
#endif

static int sj_try_stage_from_workshop(const char *starvejit_dir,
                                       const char *engines_dir,
                                       const char *self_version,
                                       const char *rejected_ver,
                                       const char *ws_dir,
                                       SjUpdaterState *st,
                                       const char *state_path,
                                       SjBootPair *pair)
{
  char mjson_path[SJ_UPD_PATH_MAX], msig_path[SJ_UPD_PATH_MAX];
  SjUpdaterManifest manifest;
  const SjManifestPlatform *plat;
  SjEngineScanCtx max_ctx;
  char staging_root[SJ_UPD_PATH_MAX], staging_ver[SJ_UPD_PATH_MAX];
  char final_ver_dir[SJ_UPD_PATH_MAX], ws_plat_dir[SJ_UPD_PATH_MAX];
  int prev_revoked, parse_ok, staged = 0;
#if defined(_WIN32)
  uint64_t dbg_size = 0;
#endif
  size_t i;

  if (!sj_pair_read(pair, ws_dir)) return 0;
  prev_revoked = st->primary_revoked;
  parse_ok = sj_updater_verify_and_parse_manifest(pair->json, pair->json_len,
                                                  (const char *)pair->sig,
                                                  &st->primary_revoked, &manifest);
  if (st->primary_revoked != prev_revoked) {
    SjUpdaterState change = {0};
    change.primary_revoked = 1;
    if (!sj_updater_worker_state_utf8(state_path, st, &change)) {
      staged = -1;
      goto done;
    }
  }
  if (!parse_ok) goto done;

#if defined(_WIN32)
  plat = &manifest.win64;
#else
  plat = &manifest.linux64;
#endif
  if (!plat->present || !plat->file_count) goto done;
  pair->revoked = st->primary_revoked;
  strcpy(pair->version, manifest.version);

  if (rejected_ver && rejected_ver[0] && strcmp(manifest.version, rejected_ver) == 0) {
    goto done;
  }

  /* Compute max(self_version, existing staged engines) */
  memset(&max_ctx, 0, sizeof(max_ctx));
  max_ctx.state = st;
  max_ctx.workshop = pair;
  max_ctx.engines_root = engines_dir;
  max_ctx.self_version = self_version;
  max_ctx.ignore_rejected = 1;
  max_ctx.has_best = 1;
  snprintf(max_ctx.best_ver, sizeof(max_ctx.best_ver), "%s", self_version);
  if (sj_dir_exists(engines_dir)) {
    sj_list_dir_utf8(engines_dir, sj_engine_scan_cb, &max_ctx);
  }
  if (sj_semver_cmp(manifest.version, max_ctx.best_ver) <= 0) {
    goto done;
  }

  if (!sj_path_join(ws_plat_dir, sizeof(ws_plat_dir), ws_dir, SJ_WS_PLAT_SUBDIR) ||
      !sj_path_join(staging_root, sizeof(staging_root), starvejit_dir, ".staging") ||
      !sj_path_join(final_ver_dir, sizeof(final_ver_dir), engines_dir, manifest.version)) {
    goto done;
  }
  {
    int n = snprintf(staging_ver, sizeof(staging_ver), "%s/%s.%u",
                     staging_root, manifest.version, (unsigned)sj_os_getpid());
    if (n <= 0 || (size_t)n >= sizeof(staging_ver)) goto done;
  }
  if (!sj_mkdir_p_utf8(staging_root) || sj_path_exists_any(staging_ver) ||
      !sj_mkdir_single(staging_ver)) goto done;

  /* Keep the authenticated pair with the immutable version for root sync. */
  if (!sj_path_join(mjson_path, sizeof(mjson_path), staging_ver, "manifest.json") ||
      !sj_path_join(msig_path, sizeof(msig_path), staging_ver, "manifest.json.minisig") ||
      !sj_write_atomic_file(mjson_path, pair->json, pair->json_len, SJ_DURABLE) ||
      !sj_write_atomic_file(msig_path, pair->sig, pair->sig_len, SJ_DURABLE)) goto discard;

  /* Copy every platform file into .staging/<ver>.<pid>/ and verify SHA-512 on staged copy */
  for (i = 0; i < plat->file_count; i++) {
    const SjManifestFile *mf = &plat->files[i];
    char src_file[SJ_UPD_PATH_MAX], dst_file[SJ_UPD_PATH_MAX], dst_parent[SJ_UPD_PATH_MAX];

    if (!sj_archive_path_is_safe(mf->rel_path) ||
        !sj_path_join(src_file, sizeof(src_file), ws_plat_dir, mf->rel_path) ||
        !sj_path_join(dst_file, sizeof(dst_file), staging_ver, mf->rel_path)) {
      goto discard;
    }
    sj_path_dirname(dst_file, dst_parent, sizeof(dst_parent));
    if (dst_parent[0] && !sj_mkdir_p_utf8(dst_parent)) {
      goto discard;
    }
#if defined(_WIN32)
    if (!strcmp(mf->rel_path, "dbghelp.dll")) dbg_size = mf->size;
#endif
    if (!sj_copy_file_raw(src_file, dst_file, mf->size) ||
        !sj_verify_file_size_and_sha512(dst_file, mf->size, mf->sha512)) {
      goto discard;
    }
  }

#if defined(_WIN32)
  /* Create starvejit_engine.dll copy from staged dbghelp.dll for Win32 LoadLibraryW chaining */
  {
    char staged_dbg[SJ_UPD_PATH_MAX], staged_eng[SJ_UPD_PATH_MAX];
    if (!sj_path_join(staged_dbg, sizeof(staged_dbg), staging_ver, "dbghelp.dll") ||
        !sj_path_join(staged_eng, sizeof(staged_eng), staging_ver, SJ_ENGINE_BIN_NAME)) {
      goto discard;
    }
    if (!dbg_size || !sj_copy_file_raw(staged_dbg, staged_eng, dbg_size) ||
        !sj_boot_candidate_ok(starvejit_dir, staged_eng)) goto discard;
  }
#else
  {
    char staged_eng[SJ_UPD_PATH_MAX];
    if (!sj_path_join(staged_eng, sizeof(staged_eng), staging_ver, SJ_ENGINE_BIN_NAME) ||
        !sj_file_exists(staged_eng)) {
      goto discard;
    }
  }
#endif

  if (!sj_mkdir_p_utf8(engines_dir) || sj_path_exists_any(final_ver_dir) ||
      !sj_rename_dir_atomic(staging_ver, final_ver_dir)) goto discard;
  staged = 1;
  goto done;

discard:
  sj_rm_rf_utf8(staging_ver);
done:
  return staged;
}

/* --- Fast (<2 ms, Zero-Network) Startup Selection & Health Hooks --------- */

SjBootAction sj_updater_boot_select_utf8(const char *bin_dir,
                                         const char *self_version,
                                         int is_client,
                                         uint32_t current_pid,
                                         const char *ugc_dir_arg,
                                         const char *cluster_arg,
                                         const char *shard_arg,
                                         char *out_engine_path,
                                         size_t out_engine_cap,
                                         char *out_selected_ver,
                                         size_t out_ver_cap)
{
  char starvejit_dir[SJ_UPD_PATH_MAX];
  char state_path[SJ_UPD_PATH_MAX];
  char engines_dir[SJ_UPD_PATH_MAX];
  SjUpdaterState st;
  int staged = 0, state_dirty = 0;
  SjWriteMode mode = SJ_DURABLE;
  intptr_t state_lock, update_lock = -1;
  SjBootAction action = SJ_BOOT_SKIP_HOOKS;
  uint32_t *pending_pid;
  char (*pending_ver)[32];
  int *strikes;
  char (*strikes_ver)[32];
  char (*rejected_ver)[32];
  SjEngineScanCtx scan;
  SjBootPair pair = {0};

  if (out_engine_path && out_engine_cap > 0) out_engine_path[0] = '\0';
  if (out_selected_ver && out_ver_cap > 0) out_selected_ver[0] = '\0';

  if (!bin_dir || !bin_dir[0] || !self_version || !sj_semver_is_valid(self_version)) {
    if (self_version && out_selected_ver && out_ver_cap > 0) {
      snprintf(out_selected_ver, out_ver_cap, "%s", self_version);
    }
    return SJ_BOOT_USE_SELF;
  }
  if (current_pid == 0) current_pid = sj_os_getpid();

  if (!sj_path_join(starvejit_dir, sizeof(starvejit_dir), bin_dir, "StarveJIT") ||
      !sj_path_join(state_path, sizeof(state_path), starvejit_dir, "updater.state") ||
      !sj_path_join(engines_dir, sizeof(engines_dir), starvejit_dir, "engines")) {
    if (out_selected_ver && out_ver_cap > 0) {
      snprintf(out_selected_ver, out_ver_cap, "%s", self_version);
    }
    return SJ_BOOT_USE_SELF;
  }

  if (sj_updater_is_enabled_utf8(starvejit_dir))
    update_lock = sj_updater_try_lock_utf8(starvejit_dir);
  if (!sj_updater_worker_state_utf8(state_path, &st, NULL)) goto unavailable;
  if (strcmp(st.install_source, "workshop") == 0 &&
      sj_is_confirmed_workshop_unsubscribed(bin_dir)) {
    sj_updater_unlock(update_lock);
    return SJ_BOOT_DORMANT;
  }

  /* Never hold the state lock across Workshop I/O. A worker holding the
     staging lock owns publication and cleanup for this boot. */
  if (update_lock != -1) {
    char ws_dir[SJ_UPD_PATH_MAX];
    if (sj_discover_local_workshop(bin_dir, ugc_dir_arg, cluster_arg, shard_arg,
                                   ws_dir, sizeof(ws_dir))) {
      staged = sj_try_stage_from_workshop(starvejit_dir, engines_dir, self_version,
                                          is_client ? st.rejected_client : st.rejected_server,
                                          ws_dir, &st, state_path, &pair);
      if (staged < 0) goto unavailable;
    }
  }

  state_lock = sj_state_begin(state_path, &st);
  if (state_lock == -1) goto unavailable;
  if (staged && !st.install_source[0]) {
    strcpy(st.install_source, "workshop");
    state_dirty = 1;
  }

  pending_pid  = is_client ? &st.pending_client_pid : &st.pending_server_pid;
  pending_ver  = is_client ? &st.pending_client_ver : &st.pending_server_ver;
  strikes      = is_client ? &st.strikes_client     : &st.strikes_server;
  strikes_ver  = is_client ? &st.strikes_client_ver : &st.strikes_server_ver;
  rejected_ver = is_client ? &st.rejected_client    : &st.rejected_server;

  /* 1. 2-strike pending-boot evaluation (ignore still-running sibling PIDs) */
  if (*pending_pid != 0 && *pending_pid != current_pid) {
    if (!sj_pid_is_alive(*pending_pid)) {
      if ((*pending_ver)[0] != '\0') {
        if (strcmp(*strikes_ver, *pending_ver) == 0) {
          if (*strikes < 2) (*strikes)++;
        } else {
          snprintf(*strikes_ver, sizeof(*strikes_ver), "%s", *pending_ver);
          *strikes = 1;
        }
        if (*strikes >= 2) {
          snprintf(*rejected_ver, sizeof(*rejected_ver), "%s", *strikes_ver);
        }
      }
      *pending_pid = 0;
      (*pending_ver)[0] = '\0';
      state_dirty = 1;
    }
  }

  /* 4. Engine selection: highest semver in {self_version} U engines/<ver>/ != rejected */
  memset(&scan, 0, sizeof(scan));
  scan.workshop = &pair;
  scan.state = &st;
  scan.state_path = state_path;
  scan.engines_root = engines_dir;
  scan.self_version = self_version;
  scan.rejected_ver = *rejected_ver;
  if ((*rejected_ver)[0] == '\0' || strcmp(self_version, *rejected_ver) != 0) {
    scan.has_best = 1;
    scan.best_is_chained = 0;
    snprintf(scan.best_ver, sizeof(scan.best_ver), "%s", self_version);
  }
  if (sj_dir_exists(engines_dir)) {
    sj_list_dir_utf8(engines_dir, sj_engine_scan_cb, &scan);
  }

  if (scan.state_error) {
    sj_updater_unlock(state_lock);
    goto unavailable;
  }
  if (!scan.has_best) goto finish;

  if (scan.best_is_chained) {
    if (!out_engine_path || strlen(scan.best_path) >= out_engine_cap) {
      /* Buffer too small for chained path: fall back to self if non-rejected */
      if ((*rejected_ver)[0] != '\0' && strcmp(self_version, *rejected_ver) == 0) {
        goto finish;
      }
      scan.best_is_chained = 0;
      snprintf(scan.best_ver, sizeof(scan.best_ver), "%s", self_version);
    } else {
      memcpy(out_engine_path, scan.best_path, strlen(scan.best_path) + 1u);
    }
  }

  if (out_selected_ver && out_ver_cap > 0) {
    snprintf(out_selected_ver, out_ver_cap, "%s", scan.best_ver);
  }

  /* Each role has one outstanding slot. Do not evict a live sibling. */
  if (*pending_pid == 0 || (*pending_pid == current_pid && strcmp(*pending_ver, scan.best_ver))) {
    if (!state_dirty) mode = SJ_PENDING_ONLY;
    *pending_pid = current_pid;
    strcpy(*pending_ver, scan.best_ver);
    state_dirty = 1;
  }
  action = scan.best_is_chained ? SJ_BOOT_USE_CHAINED : SJ_BOOT_USE_SELF;

finish:
  if (state_dirty && !sj_state_write_locked(state_path, &st, mode)) {
    sj_updater_unlock(state_lock);
    goto unavailable;
  }
  sj_updater_unlock(state_lock);
  sj_pair_free(&pair);
  sj_updater_unlock(update_lock);
  return action;

unavailable:
  sj_pair_free(&pair);
  sj_updater_unlock(update_lock);
  if (out_engine_path && out_engine_cap) out_engine_path[0] = '\0';
  if (out_selected_ver && out_ver_cap) snprintf(out_selected_ver, out_ver_cap, "%s", self_version);
  return SJ_BOOT_USE_SELF;
}

static void sj_finish_boot(const char *bin_dir, const char *version,
                           int is_client, uint32_t pid, int healthy)
{
  char state_path[SJ_UPD_PATH_MAX];
  SjUpdaterState st;
  intptr_t lock;
  uint32_t *pending;
  char *pending_ver, *strikes_ver;
  int *strikes;
  if (!bin_dir || !*bin_dir ||
      !sj_path_join(state_path, sizeof(state_path), bin_dir, "StarveJIT/updater.state")) return;
  if (!pid) pid = sj_os_getpid();
  lock = sj_state_begin(state_path, &st);
  if (lock == -1) return;
  pending = is_client ? &st.pending_client_pid : &st.pending_server_pid;
  pending_ver = is_client ? st.pending_client_ver : st.pending_server_ver;
  strikes = is_client ? &st.strikes_client : &st.strikes_server;
  strikes_ver = is_client ? st.strikes_client_ver : st.strikes_server_ver;
  if (*pending == pid && (!version || !*version || !strcmp(version, pending_ver))) {
    int reset = healthy && !strcmp(strikes_ver, pending_ver);
    if (reset) {
      *strikes = 0;
      strikes_ver[0] = '\0';
    }
    *pending = 0;
    pending_ver[0] = '\0';
    if (!sj_state_write_locked(state_path, &st, reset ? SJ_DURABLE : SJ_PENDING_ONLY))
      fprintf(stderr, "StarveJIT updater could not save boot completion\n");
  }
  sj_updater_unlock(lock);
}

void sj_updater_mark_boot_healthy_utf8(const char *bin_dir,
                                       const char *active_version,
                                       int is_client,
                                       uint32_t current_pid)
{
  sj_finish_boot(bin_dir, active_version, is_client, current_pid, 1);
}

void sj_updater_mark_clean_close_utf8(const char *bin_dir,
                                      const char *active_version,
                                      int is_client,
                                      uint32_t current_pid)
{
  sj_finish_boot(bin_dir, active_version, is_client, current_pid, 0);
}
