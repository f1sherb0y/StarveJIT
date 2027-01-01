/*
** Self-contained zero-dependency pure-C SHA-512, BLAKE2b-512, Ed25519 (RFC 8032),
** and minisign 0.12 (.pub / .minisig) signature verification.
**
** Verifies BOTH:
**   1. Payload signature:
**      - "ED" (prehashed minisign default): Ed25519(pubkey, sig, BLAKE2b-512(msg))
**      - "Ed" (legacy pure minisign -l):    Ed25519(pubkey, sig, msg)
**   2. Global trusted-comment signature:
**      - Pure Ed25519(pubkey, global_sig, sig || trusted_comment_body)
*/
#ifndef SJ_MINISIGN_H
#define SJ_MINISIGN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum SjVerifyResult {
  SJ_VERIFY_OK_PRIMARY        =  1,
  SJ_VERIFY_OK_SPARE          =  2,
  SJ_VERIFY_ERR_ARGS          = -1,
  SJ_VERIFY_ERR_PUBKEY_FMT    = -2,
  SJ_VERIFY_ERR_SIG_FMT       = -3,
  SJ_VERIFY_ERR_KEYID_MISMATCH= -4,
  SJ_VERIFY_ERR_PRIMARY_REVOKED = -5,
  SJ_VERIFY_ERR_BAD_SIGNATURE = -6,
  SJ_VERIFY_ERR_BAD_GLOBAL_SIG= -7
} SjVerifyResult;

/* FIPS 180-4 SHA-512 */
typedef struct SjSha512Ctx {
  uint64_t h[8];
  uint64_t total_lo;
  uint64_t total_hi;
  uint8_t  buf[128];
  size_t   buf_len;
} SjSha512Ctx;

void sj_sha512_init(SjSha512Ctx *ctx);
void sj_sha512_update(SjSha512Ctx *ctx, const void *data, size_t len);
void sj_sha512_final(SjSha512Ctx *ctx, uint8_t out_digest[64]);
void sj_sha512(const void *data, size_t len, uint8_t out_digest[64]);
void sj_sha512_to_hex(const uint8_t digest[64], char out_hex[129]);
int  sj_sha512_hex_eq(const uint8_t digest[64], const char *expected_hex);

/* RFC 7693 BLAKE2b-512 (unkeyed 64-byte digest) */
void sj_blake2b_512(const void *data, size_t len, uint8_t out_digest[64]);

/* RFC 8032 Pure Ed25519 signature check (returns 1 if valid, 0 if invalid) */
int sj_ed25519_verify(const uint8_t pubkey[32],
                      const uint8_t sig[64],
                      const uint8_t *msg,
                      size_t msg_len);

/* Parse a minisign Base64 public key line ("RW...") into 8B keyid + 32B Ed25519 key.
   Also accepts a full two-line .pub file text. Returns 1 on success, 0 on error. */
int sj_minisign_parse_pubkey(const char *pubkey_text,
                             uint8_t out_keyid[8],
                             uint8_t out_pk[32]);

/* Verify raw message bytes against a .minisig file text using a single Base64/text pubkey.
   Returns 1 if valid (both payload & trusted-comment global sig match), 0 otherwise. */
int sj_minisign_verify_with_key(const uint8_t *msg,
                                size_t msg_len,
                                const char *minisig_text,
                                const char *pubkey_text);

/* Dual-key verification with permanent primary-key revocation support:
   - Checks spare_pubkey_b64 first: if valid, returns SJ_VERIFY_OK_SPARE (caller
     MUST persist primary_revoked = 1 permanently!).
   - Otherwise, if primary_revoked != 0, rejects with SJ_VERIFY_ERR_PRIMARY_REVOKED.
   - Otherwise checks primary_pubkey_b64: if valid, returns SJ_VERIFY_OK_PRIMARY. */
SjVerifyResult sj_minisign_verify_dual(const uint8_t *msg,
                                       size_t msg_len,
                                       const char *minisig_text,
                                       const char *primary_pubkey_b64,
                                       const char *spare_pubkey_b64,
                                       int primary_revoked);

/* As above. Only on success may callers use the returned comment slice,
   which borrows exactly the globally signed bytes from minisig_text. */
SjVerifyResult sj_minisign_verify_dual_comment(
    const uint8_t *msg, size_t msg_len, const char *minisig_text,
    const char *primary_pubkey_b64, const char *spare_pubkey_b64,
    int primary_revoked, const char **comment, size_t *comment_len);

#ifdef __cplusplus
}
#endif

#endif /* SJ_MINISIGN_H */
