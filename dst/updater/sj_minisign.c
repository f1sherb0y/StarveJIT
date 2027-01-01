/*
** Self-contained zero-dependency pure-C FIPS 180-4 SHA-512, RFC 7693 BLAKE2b-512,
** RFC 8032 Pure Ed25519, and minisign 0.12 (.pub / .minisig) signature verifier.
*/

#include "sj_minisign.h"

#include <string.h>

/* --- Portable Endian & Bit Helpers --------------------------------------- */

static inline uint64_t sj_rotr64(uint64_t x, unsigned n)
{
  return (x >> n) | (x << (64u - n));
}

static inline uint64_t sj_load_be64(const uint8_t p[8])
{
  return ((uint64_t)p[0] << 56) |
         ((uint64_t)p[1] << 48) |
         ((uint64_t)p[2] << 40) |
         ((uint64_t)p[3] << 32) |
         ((uint64_t)p[4] << 24) |
         ((uint64_t)p[5] << 16) |
         ((uint64_t)p[6] <<  8) |
         ((uint64_t)p[7]);
}

static inline void sj_store_be64(uint8_t p[8], uint64_t x)
{
  p[0] = (uint8_t)(x >> 56);
  p[1] = (uint8_t)(x >> 48);
  p[2] = (uint8_t)(x >> 40);
  p[3] = (uint8_t)(x >> 32);
  p[4] = (uint8_t)(x >> 24);
  p[5] = (uint8_t)(x >> 16);
  p[6] = (uint8_t)(x >>  8);
  p[7] = (uint8_t)(x);
}

static inline uint64_t sj_load_le64(const uint8_t p[8])
{
  return ((uint64_t)p[0])       |
         ((uint64_t)p[1] <<  8) |
         ((uint64_t)p[2] << 16) |
         ((uint64_t)p[3] << 24) |
         ((uint64_t)p[4] << 32) |
         ((uint64_t)p[5] << 40) |
         ((uint64_t)p[6] << 48) |
         ((uint64_t)p[7] << 56);
}

static inline void sj_store_le64(uint8_t p[8], uint64_t x)
{
  p[0] = (uint8_t)(x);
  p[1] = (uint8_t)(x >>  8);
  p[2] = (uint8_t)(x >> 16);
  p[3] = (uint8_t)(x >> 24);
  p[4] = (uint8_t)(x >> 32);
  p[5] = (uint8_t)(x >> 40);
  p[6] = (uint8_t)(x >> 48);
  p[7] = (uint8_t)(x >> 56);
}

static void sj_secure_zero(void *ptr, size_t len)
{
  volatile uint8_t *p = (volatile uint8_t *)ptr;
  while (len--) {
    *p++ = 0;
  }
}

static int sj_ct_memeq(const uint8_t *a, const uint8_t *b, size_t len)
{
  uint8_t diff = 0;
  size_t i;
  for (i = 0; i < len; i++) {
    diff |= (uint8_t)(a[i] ^ b[i]);
  }
  return ((unsigned)diff - 1u) >> 8 & 1u;
}

/* --- FIPS 180-4 SHA-512 -------------------------------------------------- */

static const uint64_t k_sha512_iv[8] = {
  0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL,
  0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
  0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL,
  0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL
};

static const uint64_t k_sha512_rc[80] = {
  0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL,
  0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
  0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL,
  0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
  0xd807aa98a3030242ULL, 0x12835b0145706fbeULL,
  0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
  0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL,
  0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
  0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL,
  0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
  0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL,
  0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
  0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL,
  0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
  0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL,
  0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
  0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL,
  0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
  0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL,
  0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
  0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL,
  0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
  0xd192e819d6ef5218ULL, 0xd69906245565a910ULL,
  0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
  0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL,
  0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
  0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL,
  0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
  0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL,
  0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
  0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL,
  0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
  0xca273eceea26619cULL, 0xd186b8c721c0c207ULL,
  0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
  0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL,
  0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
  0x28db77f523047d84ULL, 0x32caab7b40c72493ULL,
  0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
  0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL,
  0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL
};

static void sj_sha512_compress(uint64_t state[8], const uint8_t block[128])
{
  uint64_t w[80];
  uint64_t a, b, c, d, e, f, g, h;
  int i;

  for (i = 0; i < 16; i++) {
    w[i] = sj_load_be64(block + (size_t)i * 8u);
  }
  for (i = 16; i < 80; i++) {
    uint64_t s0 = sj_rotr64(w[i - 15], 1) ^ sj_rotr64(w[i - 15], 8) ^ (w[i - 15] >> 7);
    uint64_t s1 = sj_rotr64(w[i - 2], 19) ^ sj_rotr64(w[i - 2], 61) ^ (w[i - 2] >> 6);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }

  a = state[0];
  b = state[1];
  c = state[2];
  d = state[3];
  e = state[4];
  f = state[5];
  g = state[6];
  h = state[7];

  for (i = 0; i < 80; i++) {
    uint64_t S1 = sj_rotr64(e, 14) ^ sj_rotr64(e, 18) ^ sj_rotr64(e, 41);
    uint64_t ch = (e & f) ^ (~e & g);
    uint64_t t1 = h + S1 + ch + k_sha512_rc[i] + w[i];
    uint64_t S0 = sj_rotr64(a, 28) ^ sj_rotr64(a, 34) ^ sj_rotr64(a, 39);
    uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
    uint64_t t2 = S0 + maj;

    h = g;
    g = f;
    f = e;
    e = d + t1;
    d = c;
    c = b;
    b = a;
    a = t1 + t2;
  }

  state[0] += a;
  state[1] += b;
  state[2] += c;
  state[3] += d;
  state[4] += e;
  state[5] += f;
  state[6] += g;
  state[7] += h;

  sj_secure_zero(w, sizeof(w));
}

void sj_sha512_init(SjSha512Ctx *ctx)
{
  int i;
  if (!ctx) return;
  for (i = 0; i < 8; i++) {
    ctx->h[i] = k_sha512_iv[i];
  }
  ctx->total_lo = 0;
  ctx->total_hi = 0;
  ctx->buf_len = 0;
}

void sj_sha512_update(SjSha512Ctx *ctx, const void *data, size_t len)
{
  const uint8_t *p = (const uint8_t *)data;
  uint64_t prev_lo;

  if (!ctx || len == 0 || !p) return;

  prev_lo = ctx->total_lo;
  ctx->total_lo += (uint64_t)len;
  if (ctx->total_lo < prev_lo) {
    ctx->total_hi++;
  }

  if (ctx->buf_len > 0) {
    size_t take = 128u - ctx->buf_len;
    if (take > len) take = len;
    memcpy(ctx->buf + ctx->buf_len, p, take);
    ctx->buf_len += take;
    p += take;
    len -= take;
    if (ctx->buf_len == 128u) {
      sj_sha512_compress(ctx->h, ctx->buf);
      ctx->buf_len = 0;
    }
  }

  while (len >= 128u) {
    sj_sha512_compress(ctx->h, p);
    p += 128u;
    len -= 128u;
  }

  if (len > 0) {
    memcpy(ctx->buf, p, len);
    ctx->buf_len = len;
  }
}

void sj_sha512_final(SjSha512Ctx *ctx, uint8_t out_digest[64])
{
  uint64_t bits_hi, bits_lo;
  int i;

  if (!ctx || !out_digest) return;

  bits_hi = (ctx->total_hi << 3) | (ctx->total_lo >> 61);
  bits_lo = (ctx->total_lo << 3);

  ctx->buf[ctx->buf_len++] = 0x80u;
  if (ctx->buf_len > 112u) {
    memset(ctx->buf + ctx->buf_len, 0, 128u - ctx->buf_len);
    sj_sha512_compress(ctx->h, ctx->buf);
    ctx->buf_len = 0;
  }
  memset(ctx->buf + ctx->buf_len, 0, 112u - ctx->buf_len);
  sj_store_be64(ctx->buf + 112u, bits_hi);
  sj_store_be64(ctx->buf + 120u, bits_lo);
  sj_sha512_compress(ctx->h, ctx->buf);

  for (i = 0; i < 8; i++) {
    sj_store_be64(out_digest + (size_t)i * 8u, ctx->h[i]);
  }
  sj_secure_zero(ctx, sizeof(*ctx));
}

void sj_sha512(const void *data, size_t len, uint8_t out_digest[64])
{
  SjSha512Ctx ctx;
  sj_sha512_init(&ctx);
  sj_sha512_update(&ctx, data, len);
  sj_sha512_final(&ctx, out_digest);
}

void sj_sha512_to_hex(const uint8_t digest[64], char out_hex[129])
{
  static const char k_hex[] = "0123456789abcdef";
  size_t i;
  if (!digest || !out_hex) return;
  for (i = 0; i < 64u; i++) {
    out_hex[i * 2u]      = k_hex[(digest[i] >> 4) & 0x0fu];
    out_hex[i * 2u + 1u] = k_hex[digest[i] & 0x0fu];
  }
  out_hex[128] = '\0';
}

static int sj_hex_nibble(unsigned char c)
{
  if (c >= '0' && c <= '9') return (int)(c - '0');
  if (c >= 'a' && c <= 'f') return (int)(c - 'a' + 10);
  if (c >= 'A' && c <= 'F') return (int)(c - 'A' + 10);
  return -1;
}

int sj_sha512_hex_eq(const uint8_t digest[64], const char *expected_hex)
{
  uint8_t diff = 0;
  int bad = 0;
  size_t i;

  if (!digest || !expected_hex) return 0;
  for (i = 0; i < 64u; i++) {
    unsigned char c0 = (unsigned char)expected_hex[i * 2u];
    unsigned char c1;
    int hi, lo;
    if (c0 == '\0') return 0;
    c1 = (unsigned char)expected_hex[i * 2u + 1u];
    if (c1 == '\0') return 0;
    hi = sj_hex_nibble(c0);
    lo = sj_hex_nibble(c1);
    if (hi < 0 || lo < 0) {
      bad = 1;
      hi = 0;
      lo = 0;
    }
    diff |= (uint8_t)(digest[i] ^ (uint8_t)((hi << 4) | lo));
  }
  if (expected_hex[128] != '\0') return 0;
  return (!bad && diff == 0) ? 1 : 0;
}

/* --- RFC 7693 BLAKE2b-512 (Unkeyed) -------------------------------------- */

static const uint8_t k_blake2b_sigma[12][16] = {
  {  0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15 },
  { 14, 10,  4,  8,  9, 15, 13,  6,  1, 12,  0,  2, 11,  7,  5,  3 },
  { 11,  8, 12,  0,  5,  2, 15, 13, 10, 14,  3,  6,  7,  1,  9,  4 },
  {  7,  9,  3,  1, 13, 12, 11, 14,  2,  6,  5, 10,  4,  0, 15,  8 },
  {  9,  0,  5,  7,  2,  4, 10, 15, 14,  1, 11, 12,  6,  8,  3, 13 },
  {  2, 12,  6, 10,  0, 11,  8,  3,  4, 13,  7,  5, 15, 14,  1,  9 },
  { 12,  5,  1, 15, 14, 13,  4, 10,  0,  7,  6,  3,  9,  2,  8, 11 },
  { 13, 11,  7, 14, 12,  1,  3,  9,  5,  0, 15,  4,  8,  6,  2, 10 },
  {  6, 15, 14,  9, 11,  3,  0,  8, 12,  2, 13,  7,  1,  4, 10,  5 },
  { 10,  2,  8,  4,  7,  6,  1,  5, 15, 11,  9, 14,  3, 12, 13,  0 },
  {  0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15 },
  { 14, 10,  4,  8,  9, 15, 13,  6,  1, 12,  0,  2, 11,  7,  5,  3 }
};

#define SJ_B2B_G(v, a, b, c, d, x, y)          \
  do {                                         \
    v[a] = v[a] + v[b] + (x);                  \
    v[d] = sj_rotr64(v[d] ^ v[a], 32);         \
    v[c] = v[c] + v[d];                        \
    v[b] = sj_rotr64(v[b] ^ v[c], 24);         \
    v[a] = v[a] + v[b] + (y);                  \
    v[d] = sj_rotr64(v[d] ^ v[a], 16);         \
    v[c] = v[c] + v[d];                        \
    v[b] = sj_rotr64(v[b] ^ v[c], 63);         \
  } while (0)

static void sj_blake2b_compress(uint64_t h[8],
                                const uint8_t block[128],
                                uint64_t t0,
                                uint64_t t1,
                                int is_last)
{
  uint64_t v[16];
  uint64_t m[16];
  int i, r;

  for (i = 0; i < 8; i++) {
    v[i] = h[i];
    v[i + 8] = k_sha512_iv[i];
  }
  v[12] ^= t0;
  v[13] ^= t1;
  if (is_last) {
    v[14] ^= ~0ULL;
  }

  for (i = 0; i < 16; i++) {
    m[i] = sj_load_le64(block + (size_t)i * 8u);
  }

  for (r = 0; r < 12; r++) {
    const uint8_t *s = k_blake2b_sigma[r];
    SJ_B2B_G(v, 0, 4,  8, 12, m[s[ 0]], m[s[ 1]]);
    SJ_B2B_G(v, 1, 5,  9, 13, m[s[ 2]], m[s[ 3]]);
    SJ_B2B_G(v, 2, 6, 10, 14, m[s[ 4]], m[s[ 5]]);
    SJ_B2B_G(v, 3, 7, 11, 15, m[s[ 6]], m[s[ 7]]);
    SJ_B2B_G(v, 0, 5, 10, 15, m[s[ 8]], m[s[ 9]]);
    SJ_B2B_G(v, 1, 6, 11, 12, m[s[10]], m[s[11]]);
    SJ_B2B_G(v, 2, 7,  8, 13, m[s[12]], m[s[13]]);
    SJ_B2B_G(v, 3, 4,  9, 14, m[s[14]], m[s[15]]);
  }

  for (i = 0; i < 8; i++) {
    h[i] ^= v[i] ^ v[i + 8];
  }

  sj_secure_zero(v, sizeof(v));
  sj_secure_zero(m, sizeof(m));
}

void sj_blake2b_512(const void *data, size_t len, uint8_t out_digest[64])
{
  const uint8_t *p = (const uint8_t *)data;
  uint64_t h[8];
  uint8_t pad[128];
  uint64_t t0 = 0, t1 = 0;
  int i;

  if (!out_digest) return;
  if (!p && len > 0) {
    memset(out_digest, 0, 64);
    return;
  }

  for (i = 0; i < 8; i++) {
    h[i] = k_sha512_iv[i];
  }
  h[0] ^= 0x01010040ULL; /* fanout=1, depth=1, key_len=0, digest_len=64 */

  while (len > 128u) {
    t0 += 128u;
    if (t0 < 128u) t1++;
    sj_blake2b_compress(h, p, t0, t1, 0);
    p += 128u;
    len -= 128u;
  }

  memset(pad, 0, sizeof(pad));
  if (len > 0) {
    memcpy(pad, p, len);
  }
  t0 += (uint64_t)len;
  if (t0 < (uint64_t)len) t1++;
  sj_blake2b_compress(h, pad, t0, t1, 1);

  for (i = 0; i < 8; i++) {
    sj_store_le64(out_digest + (size_t)i * 8u, h[i]);
  }
  sj_secure_zero(h, sizeof(h));
  sj_secure_zero(pad, sizeof(pad));
}

/* --- RFC 8032 Pure Ed25519 Verification ---------------------------------- */

typedef int64_t SjGf[16];

typedef struct SjEdPoint {
  SjGf X;
  SjGf Y;
  SjGf Z;
  SjGf T;
} SjEdPoint;

static const SjGf k_gf_0 = { 0 };
static const SjGf k_gf_1 = { 1 };

static const SjGf k_ed_D = {
  0x78a3, 0x1359, 0x4dca, 0x75eb, 0xd8ab, 0x4141, 0x0a4d, 0x0070,
  0xe898, 0x7779, 0x4079, 0x8cc7, 0xfe73, 0x2b6f, 0x6cee, 0x5203
};
static const SjGf k_ed_D2 = {
  0xf159, 0x26b2, 0x9b94, 0xebd6, 0xb156, 0x8283, 0x149a, 0x00e0,
  0xd130, 0xeef3, 0x80f2, 0x198e, 0xfce7, 0x56df, 0xd9dc, 0x2406
};
static const SjGf k_ed_SQRTM1 = {
  0xa0b0, 0x4a0e, 0x1b27, 0xc4ee, 0xe478, 0xad2f, 0x1806, 0x2f43,
  0xd7a7, 0x3dfb, 0x0099, 0x2b4d, 0xdf0b, 0x4fc1, 0x2480, 0x2b83
};
static const SjGf k_ed_BX = {
  0xd51a, 0x8f25, 0x2d60, 0xc956, 0xa7b2, 0x9525, 0xc760, 0x692c,
  0xdc5c, 0xfdd6, 0xe231, 0xc0a4, 0x53fe, 0xcd6e, 0x36d3, 0x2169
};
static const SjGf k_ed_BY = {
  0x6658, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666,
  0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666
};

/* Group order L = 2^252 + 27742317777372353535851937790883648493 (little-endian) */
static const uint8_t k_ed_L[32] = {
  0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58,
  0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10
};

/* UBSan-clean floor(x / 2^shift) for signed int64_t with |x| < 2^46 */
static inline int64_t sj_sdiv_pow2(int64_t x, unsigned shift)
{
  const int64_t bias = 1LL << 47;
  uint64_t u = (uint64_t)(x + bias);
  return (int64_t)(u >> shift) - (int64_t)((uint64_t)bias >> shift);
}

static void sj_gf_copy(SjGf out, const SjGf a)
{
  memcpy(out, a, sizeof(SjGf));
}

static void sj_gf_car(SjGf o)
{
  int i;
  for (i = 0; i < 16; i++) {
    int64_t c = sj_sdiv_pow2(o[i], 16u);
    o[i] -= c * 65536LL;
    if (i < 15) {
      o[i + 1] += c;
    } else {
      o[0] += 38LL * c;
    }
  }
}

static void sj_gf_add(SjGf o, const SjGf a, const SjGf b)
{
  int i;
  for (i = 0; i < 16; i++) o[i] = a[i] + b[i];
}

static void sj_gf_sub(SjGf o, const SjGf a, const SjGf b)
{
  int i;
  for (i = 0; i < 16; i++) o[i] = a[i] - b[i];
}

static void sj_gf_mul(SjGf o, const SjGf a, const SjGf b)
{
  int64_t t[31];
  int i, j;

  memset(t, 0, sizeof(t));
  for (i = 0; i < 16; i++) {
    for (j = 0; j < 16; j++) {
      t[i + j] += a[i] * b[j];
    }
  }
  for (i = 0; i < 15; i++) {
    t[i] += 38LL * t[i + 16];
  }
  for (i = 0; i < 16; i++) {
    o[i] = t[i];
  }
  sj_gf_car(o);
  sj_gf_car(o);
}

static void sj_gf_sqr(SjGf o, const SjGf a)
{
  sj_gf_mul(o, a, a);
}

/* Constant-time conditional swap of two field elements when swap == 1 */
static void sj_gf_cswap(SjGf a, SjGf b, int64_t swap)
{
  int64_t mask = -swap;
  int i;
  for (i = 0; i < 16; i++) {
    int64_t t = mask & (a[i] ^ b[i]);
    a[i] ^= t;
    b[i] ^= t;
  }
}

static void sj_gf_inv(SjGf o, const SjGf z)
{
  SjGf c;
  int i;
  sj_gf_copy(c, z);
  for (i = 253; i >= 0; i--) {
    sj_gf_sqr(c, c);
    if (i != 2 && i != 4) {
      sj_gf_mul(c, c, z);
    }
  }
  sj_gf_copy(o, c);
}

/* o = b^((p + 3) / 8) = b^(2^252 - 2) mod p */
static void sj_gf_pow2523(SjGf o, const SjGf b)
{
  SjGf c;
  int i;
  sj_gf_copy(c, b);
  for (i = 250; i >= 0; i--) {
    sj_gf_sqr(c, c);
    if (i != 0) {
      sj_gf_mul(c, c, b);
    }
  }
  sj_gf_copy(o, c);
}

/* Canonical pack mod p = 2^255 - 19 into 32 little-endian bytes */
static void sj_gf_pack(uint8_t o[32], const SjGf n)
{
  SjGf m, t;
  int i, j;

  sj_gf_copy(t, n);
  sj_gf_car(t);
  sj_gf_car(t);
  sj_gf_car(t);

  for (j = 0; j < 2; j++) {
    int64_t borrow;
    m[0] = t[0] - 0xffedLL;
    for (i = 1; i < 15; i++) {
      borrow = (int64_t)((uint64_t)m[i - 1] >> 63);
      m[i] = t[i] - 0xffffLL - borrow;
      m[i - 1] &= 0xffffLL;
    }
    borrow = (int64_t)((uint64_t)m[14] >> 63);
    m[15] = t[15] - 0x7fffLL - borrow;
    m[14] &= 0xffffLL;
    borrow = (int64_t)((uint64_t)m[15] >> 63);
    sj_gf_cswap(t, m, 1 - borrow);
  }

  for (i = 0; i < 16; i++) {
    o[2 * i]     = (uint8_t)(t[i] & 0xff);
    o[2 * i + 1] = (uint8_t)((t[i] >> 8) & 0xff);
  }
}

static int sj_gf_eq(const SjGf a, const SjGf b)
{
  uint8_t pa[32], pb[32];
  sj_gf_pack(pa, a);
  sj_gf_pack(pb, b);
  return sj_ct_memeq(pa, pb, 32);
}

/* Strict canonical y < 2^255 - 19 check on 32-byte encoded point */
static int sj_ed_y_is_canonical(const uint8_t s[32])
{
  /* p = 0x7fff...ffff_ffed: y >= p iff bits 254..16 are all 1 and low16 >= 0xffed */
  uint16_t top = (uint16_t)(((uint16_t)(s[31] & 0x7fu) << 8) | s[30]);
  uint16_t low;
  int i;

  if (top < 0x7fffu) return 1;
  for (i = 29; i >= 2; i--) {
    if (s[i] != 0xffu) return 1;
  }
  low = (uint16_t)(((uint16_t)s[1] << 8) | s[0]);
  return low < 0xffedu ? 1 : 0;
}

static void sj_gf_unpack_y(SjGf o, const uint8_t s[32])
{
  int i;
  for (i = 0; i < 16; i++) {
    o[i] = (int64_t)s[2 * i] + ((int64_t)s[2 * i + 1] << 8);
  }
  o[15] &= 0x7fffLL;
}

/* Unified 8M extended twisted Edwards addition on -x^2 + y^2 = 1 + d*x^2*y^2 */
static void sj_ed_add(SjEdPoint *r, const SjEdPoint *p, const SjEdPoint *q)
{
  SjGf a, b, c, d, e, f, g, h, t;

  sj_gf_sub(a, p->Y, p->X);
  sj_gf_sub(t, q->Y, q->X);
  sj_gf_mul(a, a, t);

  sj_gf_add(b, p->Y, p->X);
  sj_gf_add(t, q->Y, q->X);
  sj_gf_mul(b, b, t);

  sj_gf_mul(c, p->T, q->T);
  sj_gf_mul(c, c, k_ed_D2);

  sj_gf_mul(d, p->Z, q->Z);
  sj_gf_add(d, d, d);

  sj_gf_sub(e, b, a);
  sj_gf_sub(f, d, c);
  sj_gf_add(g, d, c);
  sj_gf_add(h, b, a);

  sj_gf_mul(r->X, e, f);
  sj_gf_mul(r->Y, g, h);
  sj_gf_mul(r->Z, f, g);
  sj_gf_mul(r->T, e, h);
}

/* Decode RFC 8032 canonical public key and reject low-order torsion keys ([8]A == O) */
static int sj_ed_unpack_pubkey(SjEdPoint *out, const uint8_t s[32])
{
  SjGf y, y2, u, v, v_inv, beta, x, check;
  uint8_t x_bytes[32];
  uint8_t x_sign = (uint8_t)((s[31] >> 7) & 1u);

  if (!sj_ed_y_is_canonical(s)) return 0;

  sj_gf_unpack_y(y, s);
  sj_gf_sqr(y2, y);
  sj_gf_sub(u, y2, k_gf_1);      /* u = y^2 - 1 */
  sj_gf_mul(v, y2, k_ed_D);
  sj_gf_add(v, v, k_gf_1);       /* v = d*y^2 + 1 */

  sj_gf_inv(v_inv, v);
  sj_gf_mul(beta, u, v_inv);
  sj_gf_pow2523(x, beta);

  sj_gf_sqr(check, x);
  sj_gf_mul(check, check, v);
  if (!sj_gf_eq(check, u)) {
    sj_gf_mul(x, x, k_ed_SQRTM1);
    sj_gf_sqr(check, x);
    sj_gf_mul(check, check, v);
    if (!sj_gf_eq(check, u)) {
      return 0; /* not on curve */
    }
  }

  sj_gf_pack(x_bytes, x);
  /* RFC 8032 §5.1.3: x == 0 with sign bit 1 (-0) is invalid */
  if (x_sign == 1u) {
    uint8_t zero[32] = { 0 };
    if (sj_ct_memeq(x_bytes, zero, 32)) return 0;
  }
  if ((x_bytes[0] & 1u) != x_sign) {
    sj_gf_sub(x, k_gf_0, x);
  }

  sj_gf_copy(out->X, x);
  sj_gf_copy(out->Y, y);
  sj_gf_copy(out->Z, k_gf_1);
  sj_gf_mul(out->T, x, y);

  return 1;
}

/* The cofactor is 8. Apply the same small-order policy to both A and R. */
static int sj_ed_small_order(const SjEdPoint *p)
{
  SjEdPoint t;
  sj_ed_add(&t, p, p);
  sj_ed_add(&t, &t, &t);
  sj_ed_add(&t, &t, &t);
  return sj_gf_eq(t.X, k_gf_0) && sj_gf_eq(t.Y, t.Z);
}

static void sj_ed_pack_point(uint8_t out[32], const SjEdPoint *p)
{
  SjGf zi, tx, ty;
  uint8_t x_bytes[32];

  sj_gf_inv(zi, p->Z);
  sj_gf_mul(tx, p->X, zi);
  sj_gf_mul(ty, p->Y, zi);
  sj_gf_pack(out, ty);
  sj_gf_pack(x_bytes, tx);
  out[31] ^= (uint8_t)((x_bytes[0] & 1u) << 7);
}

/* Strict canonical S < L check (little-endian 256-bit unsigned compare) */
static int sj_ed_scalar_lt_L(const uint8_t s[32])
{
  uint64_t borrow = 0;
  int i;
  for (i = 0; i < 32; i++) {
    uint64_t diff = (uint64_t)s[i] - (uint64_t)k_ed_L[i] - borrow;
    borrow = (diff >> 63) & 1u;
  }
  return (int)borrow; /* borrow == 1 iff s < L */
}

/* Reduce 64-byte little-endian SHA-512 output modulo L into out_k[32] */
static void sj_ed_reduce_mod_L(uint8_t out_k[32], const uint8_t h[64])
{
  int64_t x[64];
  int64_t carry;
  int i, j, pass;

  for (i = 0; i < 64; i++) {
    x[i] = (int64_t)h[i];
  }

  /* Eliminate bytes 63..32 using 2^(8*i) == -16 * L_low * 2^(8*(i-32)) (mod L) */
  for (i = 63; i >= 32; i--) {
    carry = 0;
    for (j = i - 32; j < i - 12; j++) {
      x[j] += carry - 16LL * x[i] * (int64_t)k_ed_L[j - (i - 32)];
      carry = sj_sdiv_pow2(x[j] + 128LL, 8u);
      x[j] -= carry * 256LL;
    }
    x[j] += carry;
    x[i] = 0;
  }

  /* Eliminate remaining high multiples of 2^252 in x[31] */
  for (pass = 0; pass < 2; pass++) {
    int64_t q;
    carry = 0;
    for (j = 0; j < 31; j++) {
      x[j] += carry;
      carry = sj_sdiv_pow2(x[j], 8u);
      x[j] -= carry * 256LL;
    }
    x[31] += carry;
    q = sj_sdiv_pow2(x[31], 4u);
    x[31] -= q * 16LL;
    for (j = 0; j < 16; j++) {
      x[j] -= q * (int64_t)k_ed_L[j];
    }
  }

  carry = 0;
  for (j = 0; j < 32; j++) {
    x[j] += carry;
    carry = sj_sdiv_pow2(x[j], 8u);
    x[j] -= carry * 256LL;
  }

  /* If X < 0 (carry < 0), add L once */
  if (carry < 0) {
    int64_t c2 = 0;
    for (j = 0; j < 32; j++) {
      x[j] += (int64_t)k_ed_L[j] + c2;
      c2 = x[j] >> 8;
      x[j] &= 0xffLL;
    }
  }

  /* If X >= L, subtract L once */
  {
    int64_t m[32];
    uint64_t borrow = 0;
    for (j = 0; j < 32; j++) {
      uint64_t diff = (uint64_t)x[j] - (uint64_t)k_ed_L[j] - borrow;
      m[j] = (int64_t)(diff & 0xffu);
      borrow = (diff >> 63) & 1u;
    }
    for (j = 0; j < 32; j++) {
      int64_t keep_x = -(int64_t)borrow;
      out_k[j] = (uint8_t)((x[j] & keep_x) | (m[j] & ~keep_x));
    }
  }
}

int sj_ed25519_verify(const uint8_t pubkey[32],
                      const uint8_t sig[64],
                      const uint8_t *msg,
                      size_t msg_len)
{
  SjEdPoint A, negA, B, B_negA, Q;
  SjSha512Ctx hctx;
  uint8_t h[64];
  uint8_t k[32];
  uint8_t r_check[32];
  int i;

  if (!pubkey || !sig || (!msg && msg_len > 0)) return 0;
  if (!sj_ed_scalar_lt_L(sig + 32)) return 0;
  if (!sj_ed_unpack_pubkey(&A, pubkey) || sj_ed_small_order(&A)) return 0;

  sj_sha512_init(&hctx);
  sj_sha512_update(&hctx, sig, 32u);
  sj_sha512_update(&hctx, pubkey, 32u);
  if (msg_len > 0) {
    sj_sha512_update(&hctx, msg, msg_len);
  }
  sj_sha512_final(&hctx, h);
  sj_ed_reduce_mod_L(k, h);

  /* Prepare basepoint B, -A, and B + (-A) for Shamir double-scalar multiplication */
  sj_gf_copy(B.X, k_ed_BX);
  sj_gf_copy(B.Y, k_ed_BY);
  sj_gf_copy(B.Z, k_gf_1);
  sj_gf_mul(B.T, k_ed_BX, k_ed_BY);

  sj_gf_sub(negA.X, k_gf_0, A.X);
  sj_gf_copy(negA.Y, A.Y);
  sj_gf_copy(negA.Z, A.Z);
  sj_gf_sub(negA.T, k_gf_0, A.T);

  sj_ed_add(&B_negA, &B, &negA);

  /* Compute R' = [S]B + [k](-A) */
  sj_gf_copy(Q.X, k_gf_0);
  sj_gf_copy(Q.Y, k_gf_1);
  sj_gf_copy(Q.Z, k_gf_1);
  sj_gf_copy(Q.T, k_gf_0);

  for (i = 255; i >= 0; i--) {
    unsigned bs = (unsigned)((sig[32 + (i >> 3)] >> (i & 7)) & 1u);
    unsigned bk = (unsigned)((k[i >> 3] >> (i & 7)) & 1u);
    unsigned idx = bs | (bk << 1);
    sj_ed_add(&Q, &Q, &Q);
    if (idx == 1u) {
      sj_ed_add(&Q, &Q, &B);
    } else if (idx == 2u) {
      sj_ed_add(&Q, &Q, &negA);
    } else if (idx == 3u) {
      sj_ed_add(&Q, &Q, &B_negA);
    }
  }

  /* RFC 8032's strict equation. Matching the canonical encoding of this
     on-curve result also validates R, without a second square root. */
  sj_ed_pack_point(r_check, &Q);
  return sj_ct_memeq(r_check, sig, 32u) && !sj_ed_small_order(&Q);
}

/* --- Minisign 0.12 Base64, .pub & .minisig Parser / Verifier ------------- */

static int sj_b64_val(unsigned char c)
{
  if (c >= 'A' && c <= 'Z') return (int)(c - 'A');
  if (c >= 'a' && c <= 'z') return (int)(c - 'a' + 26);
  if (c >= '0' && c <= '9') return (int)(c - '0' + 52);
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

/* Strict RFC 4648 Base64 decoder (rejects invalid chars, bad padding, non-zero pad bits) */
static int sj_b64_decode_exact(const char *b64,
                               size_t b64_len,
                               uint8_t *out,
                               size_t expected_out_len)
{
  size_t out_pos = 0;
  size_t i;

  if (!b64 || !out || b64_len == 0 || (b64_len & 3u) != 0) return 0;

  for (i = 0; i < b64_len; i += 4u) {
    unsigned char c0 = (unsigned char)b64[i];
    unsigned char c1 = (unsigned char)b64[i + 1u];
    unsigned char c2 = (unsigned char)b64[i + 2u];
    unsigned char c3 = (unsigned char)b64[i + 3u];
    int v0 = sj_b64_val(c0);
    int v1 = sj_b64_val(c1);
    int v2, v3;
    int is_last = (i + 4u == b64_len);

    if (v0 < 0 || v1 < 0) return 0;

    if (c2 == '=') {
      if (!is_last || c3 != '=') return 0;
      if ((v1 & 0x0f) != 0) return 0; /* non-canonical padding bits */
      if (out_pos + 1u > expected_out_len) return 0;
      out[out_pos++] = (uint8_t)((v0 << 2) | (v1 >> 4));
    } else if (c3 == '=') {
      if (!is_last) return 0;
      v2 = sj_b64_val(c2);
      if (v2 < 0 || (v2 & 0x03) != 0) return 0;
      if (out_pos + 2u > expected_out_len) return 0;
      out[out_pos++] = (uint8_t)((v0 << 2) | (v1 >> 4));
      out[out_pos++] = (uint8_t)(((v1 & 0x0f) << 4) | (v2 >> 2));
    } else {
      v2 = sj_b64_val(c2);
      v3 = sj_b64_val(c3);
      if (v2 < 0 || v3 < 0) return 0;
      if (out_pos + 3u > expected_out_len) return 0;
      out[out_pos++] = (uint8_t)((v0 << 2) | (v1 >> 4));
      out[out_pos++] = (uint8_t)(((v1 & 0x0f) << 4) | (v2 >> 2));
      out[out_pos++] = (uint8_t)(((v2 & 0x03) << 6) | v3);
    }
  }

  return out_pos == expected_out_len ? 1 : 0;
}

/* Extract next line from text (`\n` or `\r\n` delimited), advancing `*cursor`.
   Returns 1 if a line was read, 0 if at end of string. */
static int sj_next_line(const char **cursor, const char **out_start, size_t *out_len)
{
  const char *p = *cursor;
  const char *nl;
  size_t len;

  if (!p || *p == '\0') return 0;
  nl = strchr(p, '\n');
  if (nl) {
    len = (size_t)(nl - p);
    *cursor = nl + 1;
  } else {
    len = strlen(p);
    *cursor = p + len;
  }
  if (nl && len > 0 && p[len - 1] == '\r') {
    len--;
  }
  if (memchr(p, '\r', len)) return 0;
  *out_start = p;
  *out_len = len;
  return 1;
}

int sj_minisign_parse_pubkey(const char *pubkey_text,
                             uint8_t out_keyid[8],
                             uint8_t out_pk[32])
{
  const char *cur = pubkey_text;
  const char *line = NULL;
  size_t line_len = 0;
  uint8_t raw[42];

  if (!pubkey_text || !pubkey_text[0]) return 0;
  if (!sj_next_line(&cur, &line, &line_len)) return 0;

  if (line_len >= 19u && memcmp(line, "untrusted comment: ", 19u) == 0) {
    if (!sj_next_line(&cur, &line, &line_len)) return 0;
  }
  if (*cur) return 0;
  if (!sj_b64_decode_exact(line, line_len, raw, 42u)) return 0;
  if (raw[0] != 'E' || raw[1] != 'd') return 0;

  if (out_keyid) memcpy(out_keyid, raw + 2u, 8u);
  if (out_pk)    memcpy(out_pk, raw + 10u, 32u);
  return 1;
}

#define SJ_MINISIGN_MAX_TRUSTED_COMMENT 8192u

typedef struct SjParsedMinisig {
  int         prehashed; /* 1 = "ED" (BLAKE2b-512), 0 = "Ed" (legacy pure Ed25519) */
  uint8_t     keyid[8];
  uint8_t     sig[64];
  const char *tc_body;
  size_t      tc_len;
  uint8_t     global_sig[64];
} SjParsedMinisig;

static int sj_minisign_parse_sig(const char *minisig_text, SjParsedMinisig *out)
{
  static const char k_untrusted_prefix[] = "untrusted comment: ";
  static const char k_trusted_prefix[]   = "trusted comment: ";
  const char *cur = minisig_text;
  const char *l1, *l2, *l3, *l4;
  size_t n1, n2, n3, n4;
  uint8_t sig1[74];

  if (!minisig_text || !out) return 0;
  if (!sj_next_line(&cur, &l1, &n1)) return 0;
  if (!sj_next_line(&cur, &l2, &n2)) return 0;
  if (!sj_next_line(&cur, &l3, &n3)) return 0;
  if (!sj_next_line(&cur, &l4, &n4)) return 0;
  if (*cur) return 0;

  if (n1 < sizeof(k_untrusted_prefix) - 1u ||
      strncmp(l1, k_untrusted_prefix, sizeof(k_untrusted_prefix) - 1u) != 0) {
    return 0;
  }
  if (!sj_b64_decode_exact(l2, n2, sig1, 74u)) return 0;

  if (sig1[0] == 'E' && sig1[1] == 'D') {
    out->prehashed = 1;
  } else if (sig1[0] == 'E' && sig1[1] == 'd') {
    out->prehashed = 0;
  } else {
    return 0;
  }

  if (n3 < sizeof(k_trusted_prefix) - 1u ||
      strncmp(l3, k_trusted_prefix, sizeof(k_trusted_prefix) - 1u) != 0) {
    return 0;
  }
  out->tc_body = l3 + (sizeof(k_trusted_prefix) - 1u);
  out->tc_len  = n3 - (sizeof(k_trusted_prefix) - 1u);
  if (out->tc_len > SJ_MINISIGN_MAX_TRUSTED_COMMENT) return 0;

  if (!sj_b64_decode_exact(l4, n4, out->global_sig, 64u)) return 0;

  memcpy(out->keyid, sig1 + 2u, 8u);
  memcpy(out->sig, sig1 + 10u, 64u);
  return 1;
}

static SjVerifyResult sj_minisign_verify_parsed(const uint8_t *msg,
                                                size_t msg_len,
                                                const SjParsedMinisig *ms,
                                                const uint8_t keyid[8],
                                                const uint8_t pk[32])
{
  uint8_t global_msg[64u + SJ_MINISIGN_MAX_TRUSTED_COMMENT];

  if (!sj_ct_memeq(ms->keyid, keyid, 8u)) {
    return SJ_VERIFY_ERR_KEYID_MISMATCH;
  }

  if (ms->prehashed) {
    uint8_t b2_digest[64];
    sj_blake2b_512(msg, msg_len, b2_digest);
    if (!sj_ed25519_verify(pk, ms->sig, b2_digest, 64u)) {
      return SJ_VERIFY_ERR_BAD_SIGNATURE;
    }
  } else {
    if (!sj_ed25519_verify(pk, ms->sig, msg, msg_len)) {
      return SJ_VERIFY_ERR_BAD_SIGNATURE;
    }
  }

  memcpy(global_msg, ms->sig, 64u);
  if (ms->tc_len > 0) {
    memcpy(global_msg + 64u, ms->tc_body, ms->tc_len);
  }
  if (!sj_ed25519_verify(pk, ms->global_sig, global_msg, 64u + ms->tc_len)) {
    return SJ_VERIFY_ERR_BAD_GLOBAL_SIG;
  }

  return SJ_VERIFY_OK_PRIMARY;
}

int sj_minisign_verify_with_key(const uint8_t *msg,
                                size_t msg_len,
                                const char *minisig_text,
                                const char *pubkey_text)
{
  uint8_t keyid[8], pk[32];
  SjParsedMinisig ms;

  if ((!msg && msg_len > 0) || !minisig_text || !pubkey_text) return 0;
  if (!sj_minisign_parse_pubkey(pubkey_text, keyid, pk)) return 0;
  if (!sj_minisign_parse_sig(minisig_text, &ms)) return 0;
  return sj_minisign_verify_parsed(msg, msg_len, &ms, keyid, pk) > 0 ? 1 : 0;
}

SjVerifyResult sj_minisign_verify_dual(const uint8_t *msg,
                                       size_t msg_len,
                                       const char *minisig_text,
                                       const char *primary_pubkey_b64,
                                       const char *spare_pubkey_b64,
                                       int primary_revoked)
{
  return sj_minisign_verify_dual_comment(msg, msg_len, minisig_text, primary_pubkey_b64,
                                         spare_pubkey_b64, primary_revoked, NULL, NULL);
}

SjVerifyResult sj_minisign_verify_dual_comment(
    const uint8_t *msg, size_t msg_len, const char *minisig_text,
    const char *primary_pubkey_b64, const char *spare_pubkey_b64,
    int primary_revoked, const char **comment, size_t *comment_len)
{
  uint8_t prim_id[8], prim_pk[32];
  uint8_t spare_id[8], spare_pk[32];
  SjParsedMinisig ms;
  SjVerifyResult r_spare, r_prim;

  if ((!msg && msg_len > 0) || !minisig_text || !primary_pubkey_b64 || !spare_pubkey_b64) {
    return SJ_VERIFY_ERR_ARGS;
  }
  if (!sj_minisign_parse_pubkey(primary_pubkey_b64, prim_id, prim_pk) ||
      !sj_minisign_parse_pubkey(spare_pubkey_b64, spare_id, spare_pk)) {
    return SJ_VERIFY_ERR_PUBKEY_FMT;
  }
  if (!sj_minisign_parse_sig(minisig_text, &ms)) {
    return SJ_VERIFY_ERR_SIG_FMT;
  }

  if (comment) *comment = ms.tc_body;
  if (comment_len) *comment_len = ms.tc_len;

  /* 1. Check cold-spare public key first */
  r_spare = sj_minisign_verify_parsed(msg, msg_len, &ms, spare_id, spare_pk);
  if (r_spare > 0) {
    return SJ_VERIFY_OK_SPARE;
  }

  /* 2. If primary key has been revoked, reject all non-spare signatures */
  if (primary_revoked != 0) {
    return SJ_VERIFY_ERR_PRIMARY_REVOKED;
  }

  /* 3. Otherwise verify against primary public key */
  r_prim = sj_minisign_verify_parsed(msg, msg_len, &ms, prim_id, prim_pk);
  if (r_prim > 0) {
    return SJ_VERIFY_OK_PRIMARY;
  }

  if (r_spare != SJ_VERIFY_ERR_KEYID_MISMATCH && r_prim == SJ_VERIFY_ERR_KEYID_MISMATCH) {
    return r_spare;
  }
  return r_prim;
}
