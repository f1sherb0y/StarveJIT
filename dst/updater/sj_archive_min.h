/*
** Zero-dependency pure-C DEFLATE (RFC 1951), ZIP, and GZIP + POSIX TAR extractor
** for StarveJIT release archives (.zip on Windows/Proton, .tar.gz on Linux).
**
** Hardened against untrusted archive inputs before per-file SHA-512 verification:
**   - Rejects path traversal ("..", leading '/' or '\\', ':' drive letters, NULs)
**   - Rejects symlinks, hardlinks, device nodes, and FIFOs in TAR headers
**   - Enforces strict per-entry and total uncompressed byte caps (<= 64 MiB)
**   - Verifies CRC-32 on ZIP and GZIP streams
*/
#ifndef SJ_ARCHIVE_MIN_H
#define SJ_ARCHIVE_MIN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SJ_ARCHIVE_MAX_ENTRY_BYTES (32u * 1024u * 1024u)
#define SJ_ARCHIVE_MAX_TOTAL_BYTES (64u * 1024u * 1024u)

/* Callback invoked for each regular file entry inside a .zip or .tar.gz archive.
   `rel_path` uses forward slashes ('/') with any single top-level directory prefix
   preserved as stored in the archive. Return 0 to continue, non-zero to abort. */
typedef int (*SjArchiveEntryFn)(const char *rel_path,
                                const uint8_t *data,
                                size_t size,
                                void *ud);

/* Raw RFC 1951 DEFLATE decompression into a caller-capped heap buffer.
   `*out_buf` is malloc'd on success (caller frees with `free()`); returns 0 on success. */
int sj_inflate_raw(const uint8_t *src,
                   size_t src_len,
                   size_t max_out_len,
                   uint8_t **out_buf,
                   size_t *out_len);

/* Iterate all regular-file entries in an in-memory .zip archive (Store + Deflate).
   Verifies per-entry CRC-32 and uncompressed sizes. Returns 0 on success, < 0 on error. */
int sj_zip_iterate(const uint8_t *zip_data,
                   size_t zip_len,
                   SjArchiveEntryFn cb,
                   void *ud);

/* Iterate all regular-file entries in an in-memory .tar.gz archive (one GZIP member + USTAR/PAX/GNU long names).
   Verifies GZIP CRC-32/ISIZE and TAR header checksums. Returns 0 on success, < 0 on error. */
int sj_targz_iterate(const uint8_t *tgz_data,
                     size_t tgz_len,
                     SjArchiveEntryFn cb,
                     void *ud);

/* Validate that a relative archive/manifest path is safe (no "..", no leading slash,
   no drive letter, no backslashes or control characters). Returns 1 if safe, 0 if not. */
int sj_archive_path_is_safe(const char *rel_path);

/* Strip the first "<top_dir>/" component from `archive_path` if present.
   Returns pointer into `archive_path` after the first '/', or NULL if none. */
const char *sj_archive_strip_top_dir(const char *archive_path);

#ifdef __cplusplus
}
#endif

#endif /* SJ_ARCHIVE_MIN_H */
