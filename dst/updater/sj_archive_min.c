/*
** Self-contained zero-dependency pure-C RFC 1951 DEFLATE, IEEE 802.3 CRC-32,
** ZIP (Store + Deflate), and GZIP + POSIX USTAR/PAX/GNU TAR archive reader.
*/

#include "sj_archive_min.h"

#include <stdlib.h>
#include <string.h>

/* --- Endian Helpers ------------------------------------------------------ */

static inline uint16_t sj_le16(const uint8_t *p)
{
  return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t sj_le32(const uint8_t *p)
{
  return ((uint32_t)p[0])       |
         ((uint32_t)p[1] <<  8) |
         ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

/* --- Path Safety & Top-Directory Helper ---------------------------------- */

int sj_archive_path_is_safe(const char *rel_path)
{
  size_t len, i, seg_start;

  if (!rel_path || !rel_path[0]) return 0;
  len = strlen(rel_path);
  if (len == 0 || len > 1024u) return 0;
  if (rel_path[0] == '/' || rel_path[0] == '\\') return 0;

  seg_start = 0;
  for (i = 0; i <= len; i++) {
    unsigned char c = (unsigned char)rel_path[i];
    if (i < len) {
      if (c < 0x20u || c == 0x7fu || c == '\\' || c == ':') return 0;
    }
    if (i == len || c == '/') {
      size_t seg_len = i - seg_start;
      if (seg_len == 0) return 0;
      /* Win32 strips trailing periods/spaces from path components. */
      if (rel_path[i - 1u] == '.' || rel_path[i - 1u] == ' ') return 0;
      seg_start = i + 1u;
    }
  }
  return 1;
}

const char *sj_archive_strip_top_dir(const char *archive_path)
{
  const char *slash;
  if (!archive_path || !archive_path[0] || archive_path[0] == '/') return NULL;
  slash = strchr(archive_path, '/');
  if (!slash || slash[1] == '\0') return NULL;
  return slash + 1;
}

static int sj_dir_entry_path_is_safe(const char *dir_path, size_t len)
{
  char trimmed[1025];
  if (len > 0 && dir_path[len - 1u] == '/') {
    len--;
  }
  if (len == 0) return 0;
  if (len > 1024u) return 0;
  memcpy(trimmed, dir_path, len);
  trimmed[len] = '\0';
  return sj_archive_path_is_safe(trimmed);
}

/* --- IEEE 802.3 CRC-32 (0xEDB88320) -------------------------------------- */

static const uint32_t k_crc32_tab[256] = {
  0x00000000u, 0x77073096u, 0xee0e612cu, 0x990951bau, 0x076dc419u, 0x706af48fu, 0xe963a535u, 0x9e6495a3u,
  0x0edb8832u, 0x79dcb8a4u, 0xe0d5e91eu, 0x97d2d988u, 0x09b64c2bu, 0x7eb17cbdu, 0xe7b82d07u, 0x90bf1d91u,
  0x1db71064u, 0x6ab020f2u, 0xf3b97148u, 0x84be41deu, 0x1adad47du, 0x6ddde4ebu, 0xf4d4b551u, 0x83d385c7u,
  0x136c9856u, 0x646ba8c0u, 0xfd62f97au, 0x8a65c9ecu, 0x14015c4fu, 0x63066cd9u, 0xfa0f3d63u, 0x8d080df5u,
  0x3b6e20c8u, 0x4c69105eu, 0xd56041e4u, 0xa2677172u, 0x3c03e4d1u, 0x4b04d447u, 0xd20d85fdu, 0xa50ab56bu,
  0x35b5a8fau, 0x42b2986cu, 0xdbbbc9d6u, 0xacbcf940u, 0x32d86ce3u, 0x45df5c75u, 0xdcd60dcfu, 0xabd13d59u,
  0x26d930acu, 0x51de003au, 0xc8d75180u, 0xbfd06116u, 0x21b4f4b5u, 0x56b3c423u, 0xcfba9599u, 0xb8bda50fu,
  0x2802b89eu, 0x5f058808u, 0xc60cd9b2u, 0xb10be924u, 0x2f6f7c87u, 0x58684c11u, 0xc1611dabu, 0xb6662d3du,
  0x76dc4190u, 0x01db7106u, 0x98d220bcu, 0xefd5102au, 0x71b18589u, 0x06b6b51fu, 0x9fbfe4a5u, 0xe8b8d433u,
  0x7807c9a2u, 0x0f00f934u, 0x9609a88eu, 0xe10e9818u, 0x7f6a0dbbu, 0x086d3d2du, 0x91646c97u, 0xe6635c01u,
  0x6b6b51f4u, 0x1c6c6162u, 0x856530d8u, 0xf262004eu, 0x6c0695edu, 0x1b01a57bu, 0x8208f4c1u, 0xf50fc457u,
  0x65b0d9c6u, 0x12b7e950u, 0x8bbeb8eau, 0xfcb9887cu, 0x62dd1ddfu, 0x15da2d49u, 0x8cd37cf3u, 0xfbd44c65u,
  0x4db26158u, 0x3ab551ceu, 0xa3bc0074u, 0xd4bb30e2u, 0x4adfa541u, 0x3dd895d7u, 0xa4d1c46du, 0xd3d6f4fbu,
  0x4369e96au, 0x346ed9fcu, 0xad678846u, 0xda60b8d0u, 0x44042d73u, 0x33031de5u, 0xaa0a4c5fu, 0xdd0d7cc9u,
  0x5005713cu, 0x270241aau, 0xbe0b1010u, 0xc90c2086u, 0x5768b525u, 0x206f85b3u, 0xb966d409u, 0xce61e49fu,
  0x5edef90eu, 0x29d9c998u, 0xb0d09822u, 0xc7d7a8b4u, 0x59b33d17u, 0x2eb40d81u, 0xb7bd5c3bu, 0xc0ba6cadu,
  0xedb88320u, 0x9abfb3b6u, 0x03b6e20cu, 0x74b1d29au, 0xead54739u, 0x9dd277afu, 0x04db2615u, 0x73dc1683u,
  0xe3630b12u, 0x94643b84u, 0x0d6d6a3eu, 0x7a6a5aa8u, 0xe40ecf0bu, 0x9309ff9du, 0x0a00ae27u, 0x7d079eb1u,
  0xf00f9344u, 0x8708a3d2u, 0x1e01f268u, 0x6906c2feu, 0xf762575du, 0x806567cbu, 0x196c3671u, 0x6e6b06e7u,
  0xfed41b76u, 0x89d32be0u, 0x10da7a5au, 0x67dd4accu, 0xf9b9df6fu, 0x8ebeeff9u, 0x17b7be43u, 0x60b08ed5u,
  0xd6d6a3e8u, 0xa1d1937eu, 0x38d8c2c4u, 0x4fdff252u, 0xd1bb67f1u, 0xa6bc5767u, 0x3fb506ddu, 0x48b2364bu,
  0xd80d2bdau, 0xaf0a1b4cu, 0x36034af6u, 0x41047a60u, 0xdf60efc3u, 0xa867df55u, 0x316e8eefu, 0x4669be79u,
  0xcb61b38cu, 0xbc66831au, 0x256fd2a0u, 0x5268e236u, 0xcc0c7795u, 0xbb0b4703u, 0x220216b9u, 0x5505262fu,
  0xc5ba3bbeu, 0xb2bd0b28u, 0x2bb45a92u, 0x5cb36a04u, 0xc2d7ffa7u, 0xb5d0cf31u, 0x2cd99e8bu, 0x5bdeae1du,
  0x9b64c2b0u, 0xec63f226u, 0x756aa39cu, 0x026d930au, 0x9c0906a9u, 0xeb0e363fu, 0x72076785u, 0x05005713u,
  0x95bf4a82u, 0xe2b87a14u, 0x7bb12baeu, 0x0cb61b38u, 0x92d28e9bu, 0xe5d5be0du, 0x7cdcefb7u, 0x0bdbdf21u,
  0x86d3d2d4u, 0xf1d4e242u, 0x68ddb3f8u, 0x1fda836eu, 0x81be16cdu, 0xf6b9265bu, 0x6fb077e1u, 0x18b74777u,
  0x88085ae6u, 0xff0f6a70u, 0x66063bcau, 0x11010b5cu, 0x8f659effu, 0xf862ae69u, 0x616bffd3u, 0x166ccf45u,
  0xa00ae278u, 0xd70dd2eeu, 0x4e048354u, 0x3903b3c2u, 0xa7672661u, 0xd06016f7u, 0x4969474du, 0x3e6e77dbu,
  0xaed16a4au, 0xd9d65adcu, 0x40df0b66u, 0x37d83bf0u, 0xa9bcae53u, 0xdebb9ec5u, 0x47b2cf7fu, 0x30b5ffe9u,
  0xbdbdf21cu, 0xcabac28au, 0x53b39330u, 0x24b4a3a6u, 0xbad03605u, 0xcdd70693u, 0x54de5729u, 0x23d967bfu,
  0xb3667a2eu, 0xc4614ab8u, 0x5d681b02u, 0x2a6f2b94u, 0xb40bbe37u, 0xc30c8ea1u, 0x5a05df1bu, 0x2d02ef8du
};

static uint32_t sj_crc32_update(uint32_t crc, const uint8_t *data, size_t len)
{
  size_t i;
  for (i = 0; i < len; i++) {
    crc = (crc >> 8) ^ k_crc32_tab[(crc ^ data[i]) & 0xffu];
  }
  return crc;
}

static uint32_t sj_crc32(const uint8_t *data, size_t len)
{
  return sj_crc32_update(0xffffffffu, data, len) ^ 0xffffffffu;
}

/* --- RFC 1951 DEFLATE Decompressor --------------------------------------- */

#define SJ_HUFF_MAX_BITS 15u
#define SJ_HUFF_TAB_SIZE (1u << SJ_HUFF_MAX_BITS)

typedef struct SjHuffTable {
  unsigned max_bits;
  uint16_t entries[SJ_HUFF_TAB_SIZE]; /* (code_len << 9) | sym */
} SjHuffTable;

typedef struct SjInflateState {
  const uint8_t *src;
  size_t         src_len;
  size_t         src_pos;
  uint64_t       bitbuf;
  unsigned       bitcnt;

  uint8_t       *out;
  size_t         out_len;
  size_t         out_cap;
  size_t         max_out;

  SjHuffTable    lit_tab;
  SjHuffTable    dist_tab;
} SjInflateState;

static inline unsigned sj_rev16(unsigned x)
{
  x = ((x & 0x5555u) << 1) | ((x >> 1) & 0x5555u);
  x = ((x & 0x3333u) << 2) | ((x >> 2) & 0x3333u);
  x = ((x & 0x0f0fu) << 4) | ((x >> 4) & 0x0f0fu);
  return ((x & 0x00ffu) << 8) | ((x >> 8) & 0x00ffu);
}

typedef enum SjHuffKind { SJ_CODE_LENGTHS, SJ_LITERALS, SJ_DISTANCES } SjHuffKind;

static int sj_huff_build(SjHuffTable *tab,
                         const uint8_t *lengths,
                         unsigned num_syms,
                         SjHuffKind kind)
{
  unsigned count[SJ_HUFF_MAX_BITS + 1u];
  unsigned next_code[SJ_HUFF_MAX_BITS + 1u];
  unsigned i, max_bits = 0, total_nonzero = 0;
  int left = 1;
  unsigned code = 0;
  size_t fill_cap;

  memset(count, 0, sizeof(count));
  for (i = 0; i < num_syms; i++) {
    unsigned len = lengths[i];
    if (len > SJ_HUFF_MAX_BITS) return -1;
    if (len > 0) {
      count[len]++;
      total_nonzero++;
      if (len > max_bits) max_bits = len;
    }
  }

  if (total_nonzero == 0) {
    if (kind != SJ_DISTANCES) return -1;
    tab->max_bits = 1u;
    tab->entries[0] = 0;
    tab->entries[1] = 0;
    return 0;
  }

  for (i = 1u; i <= SJ_HUFF_MAX_BITS; i++) {
    left <<= 1;
    left -= (int)count[i];
    if (left < 0) return -1; /* oversubscribed */
  }
  /* Code-length trees must be complete. Literal/distance trees also
     allow a single one-bit symbol with the other code left unused. */
  if (left > 0 && (kind == SJ_CODE_LENGTHS || max_bits != 1u)) return -1;

  for (i = 1u; i <= SJ_HUFF_MAX_BITS; i++) {
    code = (code + count[i - 1u]) << 1;
    next_code[i] = code;
  }

  tab->max_bits = max_bits;
  fill_cap = (size_t)1u << max_bits;
  memset(tab->entries, 0, fill_cap * sizeof(uint16_t));

  for (i = 0; i < num_syms; i++) {
    unsigned len = lengths[i];
    if (len > 0) {
      unsigned c = next_code[len]++;
      unsigned rev = sj_rev16(c) >> (16u - len);
      uint16_t entry = (uint16_t)((len << 9) | i);
      size_t step = (size_t)1u << len;
      size_t idx;
      for (idx = rev; idx < fill_cap; idx += step) {
        tab->entries[idx] = entry;
      }
    }
  }
  return 0;
}

static inline void sj_inf_fill(SjInflateState *s, unsigned need)
{
  while (s->bitcnt < need && s->src_pos < s->src_len) {
    s->bitbuf |= (uint64_t)s->src[s->src_pos++] << s->bitcnt;
    s->bitcnt += 8u;
  }
}

static inline int sj_inf_read_bits(SjInflateState *s, unsigned n, unsigned *out)
{
  if (n == 0) {
    *out = 0;
    return 0;
  }
  sj_inf_fill(s, n);
  if (s->bitcnt < n) return -1;
  *out = (unsigned)(s->bitbuf & (((uint64_t)1u << n) - 1u));
  s->bitbuf >>= n;
  s->bitcnt -= n;
  return 0;
}

static inline int sj_inf_decode_sym(SjInflateState *s, const SjHuffTable *tab, unsigned *out_sym)
{
  unsigned mask, entry, len;
  sj_inf_fill(s, tab->max_bits);
  mask = (1u << tab->max_bits) - 1u;
  entry = tab->entries[(unsigned)s->bitbuf & mask];
  len = entry >> 9;
  if (len == 0 || s->bitcnt < len) return -1;
  s->bitbuf >>= len;
  s->bitcnt -= len;
  *out_sym = entry & 0x1ffu;
  return 0;
}

static int sj_inf_reserve(SjInflateState *s, size_t add_len)
{
  size_t need;
  size_t new_cap;
  uint8_t *nbuf;

  if (add_len > s->max_out || s->out_len > s->max_out - add_len) {
    return -1;
  }
  need = s->out_len + add_len;
  if (need <= s->out_cap) return 0;

  new_cap = s->out_cap ? s->out_cap : 256u;
  while (new_cap < need) {
    if (new_cap > s->max_out / 2u) {
      new_cap = s->max_out;
      break;
    }
    new_cap *= 2u;
  }
  if (new_cap < need) new_cap = need;

  nbuf = (uint8_t *)realloc(s->out, new_cap > 0 ? new_cap : 1u);
  if (!nbuf) return -1;
  s->out = nbuf;
  s->out_cap = new_cap;
  return 0;
}

static int sj_inf_stored_block(SjInflateState *s)
{
  unsigned drop = s->bitcnt & 7u;
  uint16_t len, nlen;

  s->bitbuf >>= drop;
  s->bitcnt -= drop;
  /* Rewind unread whole bytes back into src stream */
  s->src_pos -= (size_t)(s->bitcnt >> 3);
  s->bitbuf = 0;
  s->bitcnt = 0;

  if (s->src_len - s->src_pos < 4u) return -1;
  len  = sj_le16(s->src + s->src_pos);
  nlen = sj_le16(s->src + s->src_pos + 2u);
  s->src_pos += 4u;

  if ((unsigned)len + (unsigned)nlen != 0xffffu) return -1;
  if (s->src_len - s->src_pos < (size_t)len) return -1;
  if (sj_inf_reserve(s, (size_t)len) != 0) return -1;

  if (len > 0) {
    memcpy(s->out + s->out_len, s->src + s->src_pos, (size_t)len);
    s->src_pos += (size_t)len;
    s->out_len += (size_t)len;
  }
  return 0;
}

static int sj_inf_build_fixed(SjInflateState *s)
{
  uint8_t lit_lens[288];
  uint8_t dist_lens[32];
  unsigned i;

  for (i = 0;   i < 144u; i++) lit_lens[i] = 8u;
  for (i = 144; i < 256u; i++) lit_lens[i] = 9u;
  for (i = 256; i < 280u; i++) lit_lens[i] = 7u;
  for (i = 280; i < 288u; i++) lit_lens[i] = 8u;
  for (i = 0;   i < 32u;  i++) dist_lens[i] = 5u;

  if (sj_huff_build(&s->lit_tab, lit_lens, 288u, SJ_LITERALS) != 0) return -1;
  if (sj_huff_build(&s->dist_tab, dist_lens, 32u, SJ_DISTANCES) != 0) return -1;
  return 0;
}

static int sj_inf_build_dynamic(SjInflateState *s)
{
  static const uint8_t k_cl_order[19] = {
    16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
  };
  unsigned hlit, hdist, hclen, total, i;
  uint8_t cl_lens[19];
  uint8_t lens[286 + 32];
  SjHuffTable cl_tab;

  if (sj_inf_read_bits(s, 5u, &hlit) != 0) return -1;
  if (sj_inf_read_bits(s, 5u, &hdist) != 0) return -1;
  if (sj_inf_read_bits(s, 4u, &hclen) != 0) return -1;

  hlit  += 257u;
  hdist += 1u;
  hclen += 4u;
  if (hlit > 286u || hdist > 32u) return -1;

  memset(cl_lens, 0, sizeof(cl_lens));
  for (i = 0; i < hclen; i++) {
    unsigned v;
    if (sj_inf_read_bits(s, 3u, &v) != 0) return -1;
    cl_lens[k_cl_order[i]] = (uint8_t)v;
  }
  if (sj_huff_build(&cl_tab, cl_lens, 19u, SJ_CODE_LENGTHS) != 0) return -1;

  total = hlit + hdist;
  i = 0;
  while (i < total) {
    unsigned sym;
    if (sj_inf_decode_sym(s, &cl_tab, &sym) != 0) return -1;
    if (sym < 16u) {
      lens[i++] = (uint8_t)sym;
    } else if (sym == 16u) {
      unsigned rep, k;
      uint8_t prev;
      if (i == 0) return -1;
      if (sj_inf_read_bits(s, 2u, &rep) != 0) return -1;
      rep += 3u;
      if (i + rep > total) return -1;
      prev = lens[i - 1u];
      for (k = 0; k < rep; k++) lens[i++] = prev;
    } else if (sym == 17u) {
      unsigned rep, k;
      if (sj_inf_read_bits(s, 3u, &rep) != 0) return -1;
      rep += 3u;
      if (i + rep > total) return -1;
      for (k = 0; k < rep; k++) lens[i++] = 0;
    } else if (sym == 18u) {
      unsigned rep, k;
      if (sj_inf_read_bits(s, 7u, &rep) != 0) return -1;
      rep += 11u;
      if (i + rep > total) return -1;
      for (k = 0; k < rep; k++) lens[i++] = 0;
    } else {
      return -1;
    }
  }

  /* RFC 1951: End-of-block symbol 256 must be present */
  if (lens[256] == 0) return -1;

  if (sj_huff_build(&s->lit_tab, lens, hlit, SJ_LITERALS) != 0) return -1;
  if (sj_huff_build(&s->dist_tab, lens + hlit, hdist, SJ_DISTANCES) != 0) return -1;
  return 0;
}

static int sj_inf_huff_block(SjInflateState *s)
{
  static const uint16_t k_len_base[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
  };
  static const uint8_t k_len_extra[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
    3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
  };
  static const uint16_t k_dist_base[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
  };
  static const uint8_t k_dist_extra[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
    7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
  };

  for (;;) {
    unsigned sym;
    if (sj_inf_decode_sym(s, &s->lit_tab, &sym) != 0) return -1;
    if (sym < 256u) {
      if (s->out_len >= s->out_cap) {
        if (sj_inf_reserve(s, 1u) != 0) return -1;
      }
      s->out[s->out_len++] = (uint8_t)sym;
    } else if (sym == 256u) {
      return 0;
    } else if (sym <= 285u) {
      unsigned lidx = sym - 257u;
      unsigned extra = 0, dsym = 0, dextra = 0;
      size_t mlen, dist;

      if (sj_inf_read_bits(s, k_len_extra[lidx], &extra) != 0) return -1;
      mlen = (size_t)k_len_base[lidx] + (size_t)extra;

      if (sj_inf_decode_sym(s, &s->dist_tab, &dsym) != 0) return -1;
      if (dsym >= 30u) return -1;
      if (sj_inf_read_bits(s, k_dist_extra[dsym], &dextra) != 0) return -1;
      dist = (size_t)k_dist_base[dsym] + (size_t)dextra;

      if (dist == 0 || dist > s->out_len) return -1;
      if (sj_inf_reserve(s, mlen) != 0) return -1;

      if (dist >= mlen) {
        memcpy(s->out + s->out_len, s->out + s->out_len - dist, mlen);
        s->out_len += mlen;
      } else {
        uint8_t *dst = s->out + s->out_len;
        const uint8_t *ref = dst - dist;
        size_t k;
        for (k = 0; k < mlen; k++) {
          dst[k] = ref[k];
        }
        s->out_len += mlen;
      }
    } else {
      return -1;
    }
  }
}

static int sj_inflate_stream(const uint8_t *src,
                             size_t src_len,
                             size_t max_out_len,
                             uint8_t **out_buf,
                             size_t *out_len,
                             size_t *out_src_consumed)
{
  SjInflateState *s;
  size_t init_cap;
  unsigned bfinal = 0;

  if (!out_buf || !out_len) return -1;
  *out_buf = NULL;
  *out_len = 0;
  if (out_src_consumed) *out_src_consumed = 0;
  if (!src && src_len > 0) return -1;
  if (src_len == 0) return -1;

  s = (SjInflateState *)calloc(1u, sizeof(*s));
  if (!s) return -1;

  s->src = src;
  s->src_len = src_len;
  s->max_out = max_out_len;

  init_cap = src_len > 131072u ? 262144u : src_len * 2u;
  if (init_cap < 64u) init_cap = 64u;
  if (init_cap > max_out_len) init_cap = max_out_len;

  s->out = (uint8_t *)malloc(init_cap > 0 ? init_cap : 1u);
  if (!s->out) {
    free(s);
    return -1;
  }
  s->out_cap = init_cap;

  do {
    unsigned btype = 0;
    if (sj_inf_read_bits(s, 1u, &bfinal) != 0 ||
        sj_inf_read_bits(s, 2u, &btype) != 0) {
      free(s->out);
      free(s);
      return -1;
    }
    if (btype == 0u) {
      if (sj_inf_stored_block(s) != 0) {
        free(s->out);
        free(s);
        return -1;
      }
    } else if (btype == 1u) {
      if (sj_inf_build_fixed(s) != 0 || sj_inf_huff_block(s) != 0) {
        free(s->out);
        free(s);
        return -1;
      }
    } else if (btype == 2u) {
      if (sj_inf_build_dynamic(s) != 0 || sj_inf_huff_block(s) != 0) {
        free(s->out);
        free(s);
        return -1;
      }
    } else {
      free(s->out);
      free(s);
      return -1;
    }
  } while (!bfinal);

  /* Byte-align consumed source offset */
  {
    unsigned drop = s->bitcnt & 7u;
    s->bitcnt -= drop;
    if (out_src_consumed) {
      *out_src_consumed = s->src_pos - (size_t)(s->bitcnt >> 3);
    }
  }

  *out_buf = s->out;
  *out_len = s->out_len;
  free(s);
  return 0;
}

int sj_inflate_raw(const uint8_t *src,
                   size_t src_len,
                   size_t max_out_len,
                   uint8_t **out_buf,
                   size_t *out_len)
{
  return sj_inflate_stream(src, src_len, max_out_len, out_buf, out_len, NULL);
}

/* --- ZIP Archive Iterator (Store + Deflate) ------------------------------ */

/* Extra fields are length-delimited. ZIP64 sizes and encryption are
   outside the release archive format, even when no sentinel is present. */
static int sj_zip_extra_ok(const uint8_t *p, size_t len)
{
  while (len) {
    size_t size;
    if (len < 4u || sj_le16(p) == 1u || sj_le16(p) == 0x9901u) return 0;
    size = 4u + sj_le16(p + 2u);
    if (size > len) return 0;
    p += size;
    len -= size;
  }
  return 1;
}

int sj_zip_iterate(const uint8_t *zip_data,
                   size_t zip_len,
                   SjArchiveEntryFn cb,
                   void *ud)
{
  size_t eocd_off = 0;
  int found_eocd = 0;
  size_t min_search, pos;
  uint16_t total_entries, i;
  uint32_t cd_size, cd_offset;
  size_t cd_pos, cd_end;
  uint64_t total_uncomp = 0;

  if (!zip_data || zip_len < 22u || !cb) return -1;

  min_search = (zip_len > 22u + 65535u) ? (zip_len - 22u - 65535u) : 0u;
  pos = zip_len - 22u;
  for (;;) {
    if (sj_le32(zip_data + pos) == 0x06054b50u) {
      uint16_t comment_len = sj_le16(zip_data + pos + 20u);
      if (zip_len - pos - 22u == comment_len) {
        eocd_off = pos;
        found_eocd = 1;
        break;
      }
    }
    if (pos == min_search) break;
    pos--;
  }
  if (!found_eocd) return -1;

  /* Reject multi-disk or ZIP64 sentinel archives */
  if (sj_le16(zip_data + eocd_off + 4u) != 0 ||
      sj_le16(zip_data + eocd_off + 6u) != 0) {
    return -1;
  }
  total_entries = sj_le16(zip_data + eocd_off + 10u);
  if (sj_le16(zip_data + eocd_off + 8u) != total_entries || total_entries == 0xffffu) {
    return -1;
  }
  cd_size   = sj_le32(zip_data + eocd_off + 12u);
  cd_offset = sj_le32(zip_data + eocd_off + 16u);
  if (cd_size == 0xffffffffu || cd_offset == 0xffffffffu) return -1;
  if (cd_offset > eocd_off || cd_size != eocd_off - cd_offset) return -1;
  cd_pos = cd_offset;
  cd_end = eocd_off;

  for (i = 0; i < total_entries; i++) {
    const uint8_t *cd;
    int directory;
    uint16_t flags, method, name_len, extra_len, comment_len;
    uint32_t crc32, comp_size, uncomp_size, ext_attr, lfh_off;
    size_t entry_cd_len, lfh_name_len, lfh_extra_len, data_off;
    const uint8_t *lfh;
    char name[1025];

    if (cd_end - cd_pos < 46u) return -1;
    cd = zip_data + cd_pos;
    if (sj_le32(cd) != 0x02014b50u) return -1;

    flags       = sj_le16(cd + 8u);
    method      = sj_le16(cd + 10u);
    crc32       = sj_le32(cd + 16u);
    comp_size   = sj_le32(cd + 20u);
    uncomp_size = sj_le32(cd + 24u);
    name_len    = sj_le16(cd + 28u);
    extra_len   = sj_le16(cd + 30u);
    comment_len = sj_le16(cd + 32u);
    ext_attr    = sj_le32(cd + 38u);
    lfh_off     = sj_le32(cd + 42u);

    /* UTF-8, data descriptor, and DEFLATE compression level only. */
    if ((method != 0 && method != 8) || (flags & ~(method == 8 ? 0x080eu : 0x0808u)) ||
        sj_le16(cd + 34u) != 0 || sj_le16(cd + 6u) >= 45u) return -1;
    if (comp_size == 0xffffffffu || uncomp_size == 0xffffffffu || lfh_off == 0xffffffffu) {
      return -1;
    }

    entry_cd_len = 46u + (size_t)name_len + (size_t)extra_len + (size_t)comment_len;
    if (cd_end - cd_pos < entry_cd_len) return -1;
    if (name_len == 0 || name_len > 1024u) return -1;
    if (memchr(cd + 46u, '\0', name_len) != NULL) return -1;

    memcpy(name, cd + 46u, name_len);
    name[name_len] = '\0';
    cd_pos += entry_cd_len;

    if (!sj_zip_extra_ok(cd + 46u + name_len, extra_len)) return -1;
    directory = name[name_len - 1u] == '/';
    {
      uint32_t ftype = (ext_attr >> 16) & 0xf000u;
      if (ftype && ftype != (directory ? 0x4000u : 0x8000u)) return -1;
      if (!directory && (ext_attr & 0x10u)) return -1;
    }
    if (directory) {
      if (!sj_dir_entry_path_is_safe(name, name_len) || uncomp_size != 0) return -1;
    } else if (!sj_archive_path_is_safe(name)) return -1;
    if (uncomp_size > SJ_ARCHIVE_MAX_ENTRY_BYTES) return -1;
    if (total_uncomp + (uint64_t)uncomp_size > (uint64_t)SJ_ARCHIVE_MAX_TOTAL_BYTES) {
      return -1;
    }
    total_uncomp += (uint64_t)uncomp_size;

    /* Local header, payload and any descriptor must precede the CD. */
    if (lfh_off > cd_offset || cd_offset - lfh_off < 30u) return -1;
    lfh = zip_data + lfh_off;
    if (sj_le32(lfh) != 0x04034b50u ||
        sj_le16(lfh + 4u) != sj_le16(cd + 6u) ||
        sj_le16(lfh + 6u) != flags || sj_le16(lfh + 8u) != method) return -1;
    if (memcmp(lfh + 14u, cd + 16u, 12u) != 0 &&
        (!(flags & 8u) || sj_le32(lfh + 14u) || sj_le32(lfh + 18u) ||
         sj_le32(lfh + 22u))) return -1;
    lfh_name_len = sj_le16(lfh + 26u);
    lfh_extra_len = sj_le16(lfh + 28u);
    if (lfh_name_len != name_len || lfh_name_len + lfh_extra_len > cd_offset - lfh_off - 30u ||
        memcmp(lfh + 30u, name, name_len) != 0 ||
        !sj_zip_extra_ok(lfh + 30u + name_len, lfh_extra_len)) return -1;

    data_off = (size_t)lfh_off + 30u + lfh_name_len + lfh_extra_len;
    if (comp_size > cd_offset - data_off) return -1;
    if (flags & 8u) {
      const uint8_t *desc = zip_data + data_off + comp_size;
      size_t remaining = cd_offset - data_off - comp_size;
      if (remaining < 12u) return -1;
      if (memcmp(desc, cd + 16u, 12u) != 0 &&
          (remaining < 16u || sj_le32(desc) != 0x08074b50u ||
           memcmp(desc + 4u, cd + 16u, 12u) != 0)) return -1;
    }

    if (method == 0u) {
      int rc;
      if (comp_size != uncomp_size) return -1;
      if (sj_crc32(zip_data + data_off, (size_t)uncomp_size) != crc32) return -1;
      rc = directory ? 0 : cb(name, zip_data + data_off, (size_t)uncomp_size, ud);
      if (rc != 0) return rc < 0 ? rc : -1;
    } else if (method == 8u) {
      uint8_t *buf = NULL;
      size_t out_len = 0, consumed = 0;
      int rc;
      if (sj_inflate_stream(zip_data + data_off, (size_t)comp_size,
                            (size_t)uncomp_size, &buf, &out_len, &consumed) != 0) {
        return -1;
      }
      if (out_len != (size_t)uncomp_size || consumed != (size_t)comp_size ||
          sj_crc32(buf, out_len) != crc32) {
        free(buf);
        return -1;
      }
      rc = directory ? 0 : cb(name, buf, out_len, ud);
      free(buf);
      if (rc != 0) return rc < 0 ? rc : -1;
    } else {
      return -1;
    }
  }

  if (cd_pos != cd_end) return -1;
  return 0;
}

/* --- GZIP + POSIX USTAR/PAX/GNU TAR Iterator ----------------------------- */

static int sj_tar_block_is_zero(const uint8_t blk[512])
{
  size_t i;
  uint8_t acc = 0;
  for (i = 0; i < 512u; i++) acc |= blk[i];
  return acc == 0 ? 1 : 0;
}

static int sj_tar_parse_octal(const uint8_t *field, size_t len, uint64_t *out_val)
{
  size_t i = 0;
  uint64_t v = 0;
  int digits = 0;

  while (i < len && field[i] == ' ') i++;
  for (; i < len; i++) {
    uint8_t c = field[i];
    if (c == ' ' || c == '\0') break;
    if (c < '0' || c > '7') return -1;
    if (v > (UINT64_MAX >> 3)) return -1;
    v = (v << 3) | (uint64_t)(c - '0');
    digits++;
  }
  for (; i < len; i++) {
    if (field[i] != ' ' && field[i] != '\0') return -1;
  }
  if (digits == 0) return -1;
  *out_val = v;
  return 0;
}

static int sj_tar_verify_checksum(const uint8_t hdr[512])
{
  uint64_t expected = 0;
  uint32_t u_sum = 0;
  int32_t  s_sum = 0;
  size_t i;

  if (sj_tar_parse_octal(hdr + 148u, 8u, &expected) != 0) return 0;
  for (i = 0; i < 512u; i++) {
    uint8_t b = (i >= 148u && i < 156u) ? (uint8_t)' ' : hdr[i];
    u_sum += (uint32_t)b;
    s_sum += (int32_t)(int8_t)b;
  }
  return ((uint64_t)u_sum == expected || (uint64_t)(uint32_t)s_sum == expected) ? 1 : 0;
}

typedef struct SjTarOverride {
  char path[1025];
  size_t size;
  int has_size;
  int pending;
} SjTarOverride;

static int sj_decimal_size(const uint8_t *p, size_t n, size_t *out)
{
  size_t i, v = 0;
  if (!n) return -1;
  for (i = 0; i < n; ++i) {
    unsigned d = (unsigned)p[i] - '0';
    if (d > 9 || v > (SIZE_MAX - d) / 10u) return -1;
    v = v * 10u + d;
  }
  *out = v;
  return 0;
}

/* Global records may carry metadata, never per-file names or sizes. */
static int sj_tar_parse_pax(const uint8_t *data, size_t len, int global, SjTarOverride *next)
{
  if (!len || memchr(data, 0, len)) return -1;
  while (len) {
    const uint8_t *space = (const uint8_t *)memchr(data, ' ', len);
    const uint8_t *key, *eq, *val;
    size_t n, key_len, val_len;
    if (!space || sj_decimal_size(data, (size_t)(space - data), &n) ||
        n > len || n < (size_t)(space - data) + 4u || data[n - 1u] != '\n') return -1;
    key = space + 1;
    eq = (const uint8_t *)memchr(key, '=', (size_t)(data + n - 1u - key));
    if (!eq || eq == key) return -1;
    key_len = (size_t)(eq - key);
    if (memchr(key, '\n', key_len) || memchr(key, ' ', key_len)) return -1;
    val = eq + 1;
    val_len = (size_t)(data + n - 1u - val);
    if (key_len == 4u && !memcmp(key, "path", 4u)) {
      if (global || next->path[0] || !val_len || val_len >= sizeof(next->path)) return -1;
      memcpy(next->path, val, val_len);
      next->path[val_len] = '\0';
    } else if (key_len == 4u && !memcmp(key, "size", 4u)) {
      if (global || next->has_size || sj_decimal_size(val, val_len, &next->size) ||
          next->size > SJ_ARCHIVE_MAX_ENTRY_BYTES) return -1;
      next->has_size = 1;
    } else if ((key_len == 8u && !memcmp(key, "linkpath", 8u)) ||
               (key_len >= 10u && !memcmp(key, "GNU.sparse", 10u))) {
      return -1;
    }
    data += n;
    len -= n;
  }
  return 0;
}

/* Release tarballs have exactly one member. Bound optional fields to the
   header/payload region and require the DEFLATE stream to end at its trailer. */
static int sj_gzip_decompress(const uint8_t *src, size_t len, uint8_t **tar, size_t *tar_len)
{
  const size_t max_tar = SJ_ARCHIVE_MAX_TOTAL_BYTES + 2u * 1024u * 1024u;
  size_t pos = 10, end, consumed;
  unsigned flags, bit;
  if (!src || len < 18u || src[0] != 0x1fu || src[1] != 0x8bu || src[2] != 8) return -1;
  end = len - 8u;
  flags = src[3];
  if (flags & 0xe0u) return -1;
  if (flags & 4u) {
    size_t extra;
    if (end - pos < 2u) return -1;
    extra = sj_le16(src + pos);
    pos += 2u;
    if (extra > end - pos) return -1;
    pos += extra;
  }
  for (bit = 8u; bit <= 16u; bit <<= 1) {
    if (flags & bit) {
      const uint8_t *nul = (const uint8_t *)memchr(src + pos, 0, end - pos);
      if (!nul) return -1;
      pos = (size_t)(nul - src) + 1u;
    }
  }
  if (flags & 2u) {
    if (end - pos < 2u || sj_le16(src + pos) != (uint16_t)sj_crc32(src, pos)) return -1;
    pos += 2u;
  }
  if (sj_inflate_stream(src + pos, end - pos, max_tar, tar, tar_len, &consumed)) return -1;
  if (consumed != end - pos || *tar_len != sj_le32(src + end + 4u) ||
      sj_crc32(*tar, *tar_len) != sj_le32(src + end)) {
    free(*tar);
    return -1;
  }
  return 0;
}

static int sj_tar_iterate(const uint8_t *tar, size_t len, SjArchiveEntryFn cb, void *ud)
{
  SjTarOverride next = {0};
  size_t off = 0, total = 0;
  if (len % 512u) return -1;
  while (off < len) {
    const uint8_t *hdr = tar + off;
    uint8_t type = hdr[156];
    uint64_t raw_size;
    size_t size, padded;
    char path[1025];
    int metadata = type == 'x' || type == 'g' || type == 'L';
    if (sj_tar_block_is_zero(hdr)) {
      if (next.pending || len - off < 1024u) return -1;
      for (off += 512u; off < len; off += 512u)
        if (!sj_tar_block_is_zero(tar + off)) return -1;
      return 0;
    }
    if (!sj_tar_verify_checksum(hdr) || sj_tar_parse_octal(hdr + 124u, 12u, &raw_size))
      return -1;
    off += 512u;
    if (!metadata && next.has_size) raw_size = next.size;
    if (raw_size > len - off) return -1;
    size = (size_t)raw_size;
    padded = (size + 511u) & ~(size_t)511u;

    if (metadata) {
      if (next.pending || size > 65536u) return -1;
      if (type == 'L') {
        if (size < 2u || size > sizeof(next.path) || tar[off + size - 1u] ||
            memchr(tar + off, 0, size - 1u)) return -1;
        memcpy(next.path, tar + off, size);
      } else if (sj_tar_parse_pax(tar + off, size, type == 'g', &next)) return -1;
      next.pending = type != 'g';
      off += padded;
      continue;
    }

    /* Only regular files and directories. This also excludes GNU long links. */
    if (type != '0' && type != 0 && type != '5') return -1;
    if (next.path[0]) {
      memcpy(path, next.path, strlen(next.path) + 1u);
    } else {
      size_t n = 0, prefix = 0;
      while (n < 100u && hdr[n]) ++n;
      if (!n) return -1;
      /* Old GNU headers reuse the POSIX prefix area for other fields. */
      if (!memcmp(hdr + 257u, "ustar\0", 6u))
        while (prefix < 155u && hdr[345u + prefix]) ++prefix;
      if (prefix) {
        memcpy(path, hdr + 345u, prefix);
        path[prefix++] = '/';
      }
      memcpy(path + prefix, hdr, n);
      path[prefix + n] = '\0';
    }
    memset(&next, 0, sizeof(next));
    if (type == '5' || (type == 0 && path[strlen(path) - 1u] == '/')) {
      if (size || !sj_dir_entry_path_is_safe(path, strlen(path))) return -1;
    } else {
      int rc;
      if (!sj_archive_path_is_safe(path) || size > SJ_ARCHIVE_MAX_ENTRY_BYTES ||
          size > SJ_ARCHIVE_MAX_TOTAL_BYTES - total) return -1;
      total += size;
      rc = cb(path, tar + off, size, ud);
      if (rc) return rc < 0 ? rc : -1;
    }
    off += padded;
  }
  return -1; /* missing end-of-archive blocks */
}

int sj_targz_iterate(const uint8_t *tgz_data,
                     size_t tgz_len,
                     SjArchiveEntryFn cb,
                     void *ud)
{
  uint8_t *tar;
  size_t len;
  int rc;
  if (!cb || sj_gzip_decompress(tgz_data, tgz_len, &tar, &len)) return -1;
  rc = sj_tar_iterate(tar, len, cb, ud);
  free(tar);
  return rc;
}
