/*
** StarveJIT Unified Cross-Platform Klei C++ ABI, STL Container & Field Layout Header
**
** Usable across Linux x86-64 SysV GCC (`dst/opt/linux/`) and Win64 MSVC-target
** MinGW (`dst/opt/win64_engine/`, `dst/opt/win64_client/`), including standalone
** unit tests (`-DSTARVEJIT_OPT_UNIT_TEST`, `-DSTARVEJIT_WIN64_SRV_UNIT_TEST`,
** `-DSTARVEJIT_WIN64_CLI_UNIT_TEST`).
**
** All per-build C++ class field displacements (`SJ_<CLASS>_LIN_OFF_<FIELD>` and
** `SJ_<CLASS>_WIN_OFF_<FIELD>`) come from disassembler-verified `meta.inc`.
*/

#ifndef SJ_DST_ABI_H
#define SJ_DST_ABI_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifndef SJ_DST_BUILD_META_INC
#include "../builds/active_meta.inc"
#endif

struct lua_State;

/* =========================================================================
** 1. Typed Zero-Overhead Field Accessors (`uintptr_t` Byte-Offset Arithmetic)
** ========================================================================= */

#define SJ_ABI_PTR(T, base, off) \
  ((T *)((uintptr_t)(base) + (uintptr_t)(off)))

#define SJ_ABI_CPTR(T, base, off) \
  ((const T *)((uintptr_t)(base) + (uintptr_t)(off)))

#define SJ_ABI_RD(T, base, off) \
  (*SJ_ABI_CPTR(T, (base), (off)))

#define SJ_ABI_WR(T, base, off, val) \
  (*SJ_ABI_PTR(T, (base), (off)) = (val))

/* Strict-aliasing & unaligned-safe single-instruction `memcpy` readers/writers */
static inline uint8_t sj_abi_rd_u8(const void *base, size_t off)
{
  return *SJ_ABI_CPTR(uint8_t, base, off);
}

static inline uint16_t sj_abi_rd_u16(const void *base, size_t off)
{
  uint16_t v;
  memcpy(&v, SJ_ABI_CPTR(uint8_t, base, off), sizeof(v));
  return v;
}

static inline uint32_t sj_abi_rd_u32(const void *base, size_t off)
{
  uint32_t v;
  memcpy(&v, SJ_ABI_CPTR(uint8_t, base, off), sizeof(v));
  return v;
}

static inline int32_t sj_abi_rd_i32(const void *base, size_t off)
{
  int32_t v;
  memcpy(&v, SJ_ABI_CPTR(uint8_t, base, off), sizeof(v));
  return v;
}

static inline uint64_t sj_abi_rd_u64(const void *base, size_t off)
{
  uint64_t v;
  memcpy(&v, SJ_ABI_CPTR(uint8_t, base, off), sizeof(v));
  return v;
}

static inline void *sj_abi_rd_ptr(const void *base, size_t off)
{
  void *v;
  memcpy(&v, SJ_ABI_CPTR(uint8_t, base, off), sizeof(v));
  return v;
}

static inline float sj_abi_rd_f32(const void *base, size_t off)
{
  float v;
  memcpy(&v, SJ_ABI_CPTR(uint8_t, base, off), sizeof(v));
  return v;
}

static inline double sj_abi_rd_f64(const void *base, size_t off)
{
  double v;
  memcpy(&v, SJ_ABI_CPTR(uint8_t, base, off), sizeof(v));
  return v;
}

static inline void sj_abi_wr_u8(void *base, size_t off, uint8_t v)
{
  *SJ_ABI_PTR(uint8_t, base, off) = v;
}

static inline void sj_abi_wr_u16(void *base, size_t off, uint16_t v)
{
  memcpy(SJ_ABI_PTR(uint8_t, base, off), &v, sizeof(v));
}

static inline void sj_abi_wr_u32(void *base, size_t off, uint32_t v)
{
  memcpy(SJ_ABI_PTR(uint8_t, base, off), &v, sizeof(v));
}

static inline void sj_abi_wr_i32(void *base, size_t off, int32_t v)
{
  memcpy(SJ_ABI_PTR(uint8_t, base, off), &v, sizeof(v));
}

static inline void sj_abi_wr_u64(void *base, size_t off, uint64_t v)
{
  memcpy(SJ_ABI_PTR(uint8_t, base, off), &v, sizeof(v));
}

static inline void sj_abi_wr_ptr(void *base, size_t off, void *v)
{
  memcpy(SJ_ABI_PTR(uint8_t, base, off), &v, sizeof(v));
}

static inline void sj_abi_wr_f32(void *base, size_t off, float v)
{
  memcpy(SJ_ABI_PTR(uint8_t, base, off), &v, sizeof(v));
}

static inline void sj_abi_wr_f64(void *base, size_t off, double v)
{
  memcpy(SJ_ABI_PTR(uint8_t, base, off), &v, sizeof(v));
}

/* =========================================================================
** 2. GCC `libstdc++` (Linux x86-64 SysV) vs MSVC 9.0 x64 (Win64) STL ABI
** ========================================================================= */

/* GCC libstdc++ std::vector<T*> (24 bytes: [begin, end, cap]) */
typedef struct SjGccVec {
  void **begin; /* +0x00 */
  void **end;   /* +0x08 */
  void **cap;   /* +0x10 */
} SjGccVec;

_Static_assert(sizeof(SjGccVec) == 24, "SjGccVec must be 24 bytes");
_Static_assert(offsetof(SjGccVec, begin) == 0x00, "SjGccVec.begin offset");
_Static_assert(offsetof(SjGccVec, end) == 0x08, "SjGccVec.end offset");
_Static_assert(offsetof(SjGccVec, cap) == 0x10, "SjGccVec.cap offset");

/* MSVC x64 Klei allocator/proxy std::vector<T*> (32 bytes: [alloc_proxy, begin, end, cap]) */
typedef struct SjMsvcProxyVec {
  void  *alloc_proxy; /* +0x00 (Klei stateful allocator / _Container_base) */
  void **begin;       /* +0x08 */
  void **end;         /* +0x10 */
  void **cap;         /* +0x18 */
} SjMsvcProxyVec;

_Static_assert(sizeof(SjMsvcProxyVec) == 32, "SjMsvcProxyVec must be 32 bytes");
_Static_assert(offsetof(SjMsvcProxyVec, alloc_proxy) == 0x00, "SjMsvcProxyVec.alloc_proxy offset");
_Static_assert(offsetof(SjMsvcProxyVec, begin) == 0x08, "SjMsvcProxyVec.begin offset");
_Static_assert(offsetof(SjMsvcProxyVec, end) == 0x10, "SjMsvcProxyVec.end offset");
_Static_assert(offsetof(SjMsvcProxyVec, cap) == 0x18, "SjMsvcProxyVec.cap offset");

/* MSVC x64 proxy-less 3-pointer vector slice (24 bytes: [begin, end, cap]) */
typedef struct SjMsvcRawVec {
  void **begin; /* +0x00 */
  void **end;   /* +0x08 */
  void **cap;   /* +0x10 */
} SjMsvcRawVec;

_Static_assert(sizeof(SjMsvcRawVec) == 24, "SjMsvcRawVec must be 24 bytes");

#ifdef _WIN32
typedef SjMsvcProxyVec SjDstPtrVec;
#else
typedef SjGccVec SjDstPtrVec;
#endif

static inline void **sj_dst_vec_begin(const SjDstPtrVec *v)
{
  return v ? v->begin : NULL;
}

static inline void **sj_dst_vec_end(const SjDstPtrVec *v)
{
  return v ? v->end : NULL;
}

static inline void **sj_dst_vec_cap(const SjDstPtrVec *v)
{
  return v ? v->cap : NULL;
}

static inline size_t sj_dst_vec_count(const SjDstPtrVec *v)
{
  return (v && v->end >= v->begin) ? (size_t)(v->end - v->begin) : 0u;
}

static inline int sj_dst_vec_empty(const SjDstPtrVec *v)
{
  return !v || v->begin == v->end;
}

static inline void **sj_abi_vec_begin(const void *base, size_t begin_off)
{
  return (void **)sj_abi_rd_ptr(base, begin_off);
}

static inline void **sj_abi_vec_end(const void *base, size_t end_off)
{
  return (void **)sj_abi_rd_ptr(base, end_off);
}

static inline size_t sj_abi_vec_count(const void *base, size_t begin_off, size_t end_off)
{
  void **b = sj_abi_vec_begin(base, begin_off);
  void **e = sj_abi_vec_end(base, end_off);
  return (e >= b) ? (size_t)(e - b) : 0u;
}

/* GCC libstdc++ std::_Rb_tree_node_base (32 bytes: [color, parent, left, right]) */
typedef struct SjGccRbNode {
  uint64_t            color;  /* +0x00 (_S_red = 0, _S_black = 1; 8B-padded) */
  struct SjGccRbNode *parent; /* +0x08 */
  struct SjGccRbNode *left;   /* +0x10 */
  struct SjGccRbNode *right;  /* +0x18 */
} SjGccRbNode;

_Static_assert(sizeof(SjGccRbNode) == 32, "SjGccRbNode must be 32 bytes");
_Static_assert(offsetof(SjGccRbNode, color) == 0x00, "SjGccRbNode.color offset");
_Static_assert(offsetof(SjGccRbNode, parent) == 0x08, "SjGccRbNode.parent offset");
_Static_assert(offsetof(SjGccRbNode, left) == 0x10, "SjGccRbNode.left offset");
_Static_assert(offsetof(SjGccRbNode, right) == 0x18, "SjGccRbNode.right offset");

/* GCC libstdc++ _Rb_tree_header (40 bytes at SJ_ENT_LIN_OFF_NETVARS_TREE:
   header.parent = root, header.left = leftmost, header.right = rightmost) */
typedef struct SjGccRbTreeHeader {
  SjGccRbNode header;     /* +0x00..+0x1f */
  size_t      node_count; /* +0x20 */
} SjGccRbTreeHeader;

_Static_assert(sizeof(SjGccRbTreeHeader) == 40, "SjGccRbTreeHeader must be 40 bytes");
_Static_assert(offsetof(SjGccRbTreeHeader, node_count) == 0x20, "SjGccRbTreeHeader.node_count offset");

static inline const SjGccRbNode *sj_gcc_rbtree_first(const SjGccRbTreeHeader *hdr)
{
  const SjGccRbNode *sen = &hdr->header;
  return (hdr->node_count == 0u || sen->left == sen) ? NULL : sen->left;
}

static inline const SjGccRbNode *sj_gcc_rbtree_next(const SjGccRbTreeHeader *hdr,
                                                    const SjGccRbNode *x)
{
  const SjGccRbNode *sen = &hdr->header;
  if (!x)
    return NULL;
  if (x->right) {
    x = x->right;
    while (x->left)
      x = x->left;
    return (x == sen) ? NULL : x;
  }
  {
    const SjGccRbNode *y = x->parent;
    while (y != sen && x == y->right) {
      x = y;
      y = y->parent;
    }
    return (y == sen) ? NULL : y;
  }
}

/* MSVC 9.0 (VC9 / MSVCR90 x64) std::_Tree_nod::_Node link header (24 bytes:
   [left @ +0x00, parent @ +0x08, right @ +0x10], followed immediately at +0x18 by
   value_type _Myval, then uint8_t _Color at 0x18 + sizeof(_Myval), and
   uint8_t _Isnil at 0x18 + sizeof(_Myval) + 1) */
typedef struct SjMsvcTreeLinks {
  struct SjMsvcTreeLinks *left;   /* +0x00 */
  struct SjMsvcTreeLinks *parent; /* +0x08 */
  struct SjMsvcTreeLinks *right;  /* +0x10 */
} SjMsvcTreeLinks;

_Static_assert(sizeof(SjMsvcTreeLinks) == 24, "SjMsvcTreeLinks must be 24 bytes");
_Static_assert(offsetof(SjMsvcTreeLinks, left) == 0x00, "SjMsvcTreeLinks.left offset");
_Static_assert(offsetof(SjMsvcTreeLinks, parent) == 0x08, "SjMsvcTreeLinks.parent offset");
_Static_assert(offsetof(SjMsvcTreeLinks, right) == 0x10, "SjMsvcTreeLinks.right offset");

#define SJ_MSVC_TREE_ISNIL_OFF(val_size) (0x18u + (size_t)(val_size) + 1u)
#define SJ_MSVC_MAP16_ISNIL_OFF          SJ_MSVC_TREE_ISNIL_OFF(16u) /* 0x29 */
#define SJ_MSVC_SET_STR_ISNIL_OFF        SJ_MSVC_TREE_ISNIL_OFF(40u) /* 0x41 */

/* Concrete VC9 x64 node for 16-byte std::pair<const K, V> maps (48 bytes = 0x30:
   cEntity::netvars_tree, SpatialHash::ent_map) */
typedef struct SjMsvcMapNode16 {
  SjMsvcTreeLinks links;   /* +0x00..+0x17 */
  uint8_t         val[16]; /* +0x18..+0x27 (_Myval: e.g. {key_u32, pad, ptr}) */
  uint8_t         color;   /* +0x28 (_Color) */
  uint8_t         is_nil;  /* +0x29 (_Isnil: 1 on _Myhead sentinel, 0 on live nodes) */
  uint8_t         pad[6];  /* +0x2a..+0x2f */
} SjMsvcMapNode16;

_Static_assert(sizeof(SjMsvcMapNode16) == 0x30, "SjMsvcMapNode16 must be 0x30 bytes");
_Static_assert(offsetof(SjMsvcMapNode16, links) == 0x00, "SjMsvcMapNode16.links offset");
_Static_assert(offsetof(SjMsvcMapNode16, val) == 0x18, "SjMsvcMapNode16.val offset");
_Static_assert(offsetof(SjMsvcMapNode16, color) == 0x28, "SjMsvcMapNode16.color offset");
_Static_assert(offsetof(SjMsvcMapNode16, is_nil) == 0x29, "SjMsvcMapNode16.is_nil offset");

/* MSVC x64 _Tree head/size pair at SJ_ENT_WIN_OFF_NETVARS_TREE (16 bytes;
   preceded by 8-byte allocator proxy in SjMsvcProxyTree = 24 bytes total) */
typedef struct SjMsvcTreeHeader {
  SjMsvcTreeLinks *head; /* +0x00 (_Myhead sentinel: head->left = leftmost, head->parent = root) */
  size_t           size; /* +0x08 (_Mysize) */
} SjMsvcTreeHeader;

typedef struct SjMsvcProxyTree {
  void            *alloc_proxy; /* +0x00 */
  SjMsvcTreeLinks *head;        /* +0x08 */
  size_t           size;        /* +0x10 */
} SjMsvcProxyTree;

_Static_assert(sizeof(SjMsvcTreeHeader) == 16, "SjMsvcTreeHeader must be 16 bytes");
_Static_assert(sizeof(SjMsvcProxyTree) == 24, "SjMsvcProxyTree must be 24 bytes");
_Static_assert(offsetof(SjMsvcProxyTree, head) == 0x08, "SjMsvcProxyTree.head offset");
_Static_assert(offsetof(SjMsvcProxyTree, size) == 0x10, "SjMsvcProxyTree.size offset");

static inline int sj_msvc_tree_is_nil(const SjMsvcTreeLinks *n, size_t isnil_off)
{
  return !n || (sj_abi_rd_u8(n, isnil_off) != 0u);
}

static inline const SjMsvcTreeLinks *sj_msvc_tree_first_at(const SjMsvcTreeHeader *hdr,
                                                           size_t isnil_off)
{
  const SjMsvcTreeLinks *head = hdr ? hdr->head : NULL;
  if (!head || hdr->size == 0u || !head->left || head->left == head ||
      sj_msvc_tree_is_nil(head->left, isnil_off))
    return NULL;
  return head->left;
}

static inline const SjMsvcTreeLinks *sj_msvc_tree_next_at(const SjMsvcTreeHeader *hdr,
                                                          const SjMsvcTreeLinks *x,
                                                          size_t isnil_off)
{
  const SjMsvcTreeLinks *head = hdr ? hdr->head : NULL;
  if (!head || sj_msvc_tree_is_nil(x, isnil_off))
    return NULL;
  if (!sj_msvc_tree_is_nil(x->right, isnil_off)) {
    x = x->right;
    while (!sj_msvc_tree_is_nil(x->left, isnil_off))
      x = x->left;
    return sj_msvc_tree_is_nil(x, isnil_off) ? NULL : x;
  }
  {
    const SjMsvcTreeLinks *y = x->parent;
    while (!sj_msvc_tree_is_nil(y, isnil_off) && x == y->right) {
      x = y;
      y = y->parent;
    }
    return sj_msvc_tree_is_nil(y, isnil_off) ? NULL : y;
  }
}

static inline const SjMsvcMapNode16 *sj_msvc_map16_first(const SjMsvcTreeHeader *hdr)
{
  return (const SjMsvcMapNode16 *)sj_msvc_tree_first_at(hdr, SJ_MSVC_MAP16_ISNIL_OFF);
}

static inline const SjMsvcMapNode16 *sj_msvc_map16_next(const SjMsvcTreeHeader *hdr,
                                                        const SjMsvcMapNode16 *x)
{
  return (const SjMsvcMapNode16 *)sj_msvc_tree_next_at(
      hdr, x ? &x->links : NULL, SJ_MSVC_MAP16_ISNIL_OFF);
}

/* GCC libstdc++ std::__cxx11::basic_string<char> (32 bytes SSO) */
typedef struct SjGccSsoStr {
  char  *data; /* +0x00 (points to u.local_buf when SSO, else heap buffer) */
  size_t len;  /* +0x08 */
  union {
    char   local_buf[16];
    size_t allocated_cap;
  } u;         /* +0x10..+0x1f */
} SjGccSsoStr;

_Static_assert(sizeof(SjGccSsoStr) == 32, "SjGccSsoStr must be 32 bytes");
_Static_assert(offsetof(SjGccSsoStr, data) == 0x00, "SjGccSsoStr.data offset");
_Static_assert(offsetof(SjGccSsoStr, len) == 0x08, "SjGccSsoStr.len offset");
_Static_assert(offsetof(SjGccSsoStr, u) == 0x10, "SjGccSsoStr.u offset");

static inline const char *sj_gcc_sso_cstr(const SjGccSsoStr *s)
{
  return s ? s->data : NULL;
}

/* MSVC 9.0 (VC9 x64) Klei std::basic_string<char> (40 bytes with 8B allocator/proxy prefix,
   plus 32-byte raw SSO layout without prefix) */
typedef struct SjMsvcRawSsoStr {
  union {
    char  buf[16];
    char *ptr;
  } bx;        /* +0x00..+0x0f */
  size_t len;  /* +0x10 (_Mysize) */
  size_t res;  /* +0x18 (_Myres; heap when res >= 16) */
} SjMsvcRawSsoStr;

typedef struct SjMsvcSsoStr {
  void           *alloc_proxy; /* +0x00 (VC9 _String_val / Klei allocator base) */
  SjMsvcRawSsoStr raw;         /* +0x08..+0x27 (len @ +0x18, res @ +0x20) */
} SjMsvcSsoStr;

_Static_assert(sizeof(SjMsvcRawSsoStr) == 32, "SjMsvcRawSsoStr must be 32 bytes");
_Static_assert(sizeof(SjMsvcSsoStr) == 40, "SjMsvcSsoStr must be 40 bytes");
_Static_assert(offsetof(SjMsvcSsoStr, raw) + offsetof(SjMsvcRawSsoStr, len) == 0x18,
               "SjMsvcSsoStr._Mysize must sit at +0x18");
_Static_assert(offsetof(SjMsvcSsoStr, raw) + offsetof(SjMsvcRawSsoStr, res) == 0x20,
               "SjMsvcSsoStr._Myres must sit at +0x20");

static inline const char *sj_msvc_raw_sso_cstr(const SjMsvcRawSsoStr *s)
{
  if (!s)
    return NULL;
  return (s->res >= 16u) ? s->bx.ptr : s->bx.buf;
}

static inline const char *sj_msvc_sso_cstr(const SjMsvcSsoStr *s)
{
  return s ? sj_msvc_raw_sso_cstr(&s->raw) : NULL;
}

#ifdef _WIN32
typedef SjMsvcSsoStr SjDstSsoStr;
static inline const char *sj_dst_sso_cstr(const SjDstSsoStr *s) { return sj_msvc_sso_cstr(s); }
static inline size_t sj_dst_sso_len(const SjDstSsoStr *s) { return s ? s->raw.len : 0u; }
#else
typedef SjGccSsoStr SjDstSsoStr;
static inline const char *sj_dst_sso_cstr(const SjDstSsoStr *s) { return sj_gcc_sso_cstr(s); }
static inline size_t sj_dst_sso_len(const SjDstSsoStr *s) { return s ? s->len : 0u; }
#endif

/* =========================================================================
** 3. Klei `Luna<T>` Userdata, Proxy Headers, `HashedString`, `TagSet` & SpatialCell
** ========================================================================= */

/* Klei Luna<T> Lua full-userdata payload (24 bytes on both Linux x64 and Win64) */
typedef struct SjLunaUserdata {
  void              *obj;        /* +0x00 (target C++ object or SjEntityProxy / SjComponentProxy) */
  const char *const *class_tag;  /* +0x08 (&Luna<T>::className) */
  uint8_t            gc_collect; /* +0x10 */
  uint8_t            pad11[3];   /* +0x11..+0x13 */
  uint32_t           alloc_seq;  /* +0x14 */
} SjLunaUserdata;

_Static_assert(sizeof(SjLunaUserdata) == 24, "SjLunaUserdata must be 24 bytes");
_Static_assert(offsetof(SjLunaUserdata, class_tag) == 0x08, "SjLunaUserdata.class_tag offset");
_Static_assert(offsetof(SjLunaUserdata, gc_collect) == 0x10, "SjLunaUserdata.gc_collect offset");
_Static_assert(offsetof(SjLunaUserdata, alloc_seq) == 0x14, "SjLunaUserdata.alloc_seq offset");

/* Itanium C++ ABI Luna<T>::RegType (32 bytes: 16-byte PMF + name + static fn) */
typedef int (*sj_abi_lua_cfunc)(struct lua_State *L);
typedef int (*sj_abi_luna_mfunc_fn)(void *obj, struct lua_State *L);

typedef struct SjLunaRegSysV {
  const char       *name;              /* +0x00 */
  uintptr_t         mfunc_ptr_or_voff; /* +0x08 (even = fn ptr; odd = vtable byte off + 1) */
  intptr_t          mfunc_this_adj;    /* +0x10 */
  sj_abi_lua_cfunc  sfunc;             /* +0x18 */
} SjLunaRegSysV;

/* MSVC x64 single-inheritance Luna<T>::RegType (24 bytes: 8-byte PMF + name + static fn) */
typedef struct SjLunaRegMsvc {
  const char           *name;  /* +0x00 */
  sj_abi_luna_mfunc_fn  mfunc; /* +0x08 */
  sj_abi_lua_cfunc      sfunc; /* +0x10 */
} SjLunaRegMsvc;

_Static_assert(sizeof(SjLunaRegSysV) == 32, "SjLunaRegSysV must be 32 bytes");
_Static_assert(sizeof(SjLunaRegMsvc) == 24, "SjLunaRegMsvc must be 24 bytes");

#ifdef _WIN32
typedef SjLunaRegMsvc SjDstLunaReg;
#else
typedef SjLunaRegSysV SjDstLunaReg;
#endif

static inline int sj_luna_sysv_is_virtual(const SjLunaRegSysV *reg)
{
  return reg && ((reg->mfunc_ptr_or_voff & 1u) != 0u);
}

/* Klei cEntityLuaProxy (24 bytes: no vtable; validates sim_step & guid before deref) */
typedef struct SjEntityProxy {
  void    *ent;      /* +0x00 (cached cEntity*) */
  void    *sim;      /* +0x08 (cSimulation* -> entity_mgr) */
  uint32_t guid;     /* +0x10 */
  uint32_t sim_step; /* +0x14 (last validated cSimulation::sim_step) */
} SjEntityProxy;

_Static_assert(sizeof(SjEntityProxy) == 24, "SjEntityProxy must be 24 bytes");
_Static_assert(offsetof(SjEntityProxy, sim) == 0x08, "SjEntityProxy.sim offset");
_Static_assert(offsetof(SjEntityProxy, guid) == 0x10, "SjEntityProxy.guid offset");
_Static_assert(offsetof(SjEntityProxy, sim_step) == 0x14, "SjEntityProxy.sim_step offset");

/* Klei cComponentLuaProxy<T> (32 bytes: vtable at +0x00, cached T* at +0x08) */
typedef struct SjComponentProxy {
  void    *vtbl;     /* +0x00 */
  void    *comp;     /* +0x08 (cached cComponent*) */
  void    *sim;      /* +0x10 (cSimulation*) */
  uint32_t guid;     /* +0x18 (owner entity GUID) */
  uint32_t sim_step; /* +0x1c (last validated cSimulation::sim_step) */
} SjComponentProxy;

_Static_assert(sizeof(SjComponentProxy) == 32, "SjComponentProxy must be 32 bytes");
_Static_assert(offsetof(SjComponentProxy, comp) == 0x08, "SjComponentProxy.comp offset");
_Static_assert(offsetof(SjComponentProxy, sim) == 0x10, "SjComponentProxy.sim offset");
_Static_assert(offsetof(SjComponentProxy, guid) == 0x18, "SjComponentProxy.guid offset");
_Static_assert(offsetof(SjComponentProxy, sim_step) == 0x1c, "SjComponentProxy.sim_step offset");

/* Klei cHashedString (16 bytes on both Linux x64 and Win64) */
typedef struct SjDstHashedString {
  uint32_t    hash;  /* +0x00 (case-folded SDBM/Klei hash) */
  uint32_t    pad04; /* +0x04 */
  const char *str;   /* +0x08 */
} SjDstHashedString;

_Static_assert(sizeof(SjDstHashedString) == 16, "SjDstHashedString must be 16 bytes");
_Static_assert(offsetof(SjDstHashedString, str) == 0x08, "SjDstHashedString.str offset");

/* Klei cTagSet storage (0x50 bytes = 80B on BOTH Linux x86-64 GCC and Win64 MSVC:
   verified in Linux cTagSet::AddTag/HasTag & cEntity::PostSerialize where
   SJ_ENT_LIN_OFF_TAGSET (0x120) + 0x48 == SJ_ENT_LIN_OFF_TAGS_DIRTY (0x168)) */
typedef struct SjGccTagSet {
  uint32_t  inline_tags[12]; /* +0x00..+0x2f (48B inline buffer) */
  uint32_t *data;            /* +0x30 (active pointer: inline_tags or heap_buf) */
  void     *heap_buf;        /* +0x38 (Klei heap buffer pointer when spilled) */
  uint32_t  count;           /* +0x40 */
  uint32_t  cap;             /* +0x44 */
  uint8_t   dirty;           /* +0x48 */
  uint8_t   pad49[7];        /* +0x49..+0x4f */
} SjGccTagSet;

typedef struct SjMsvcTagSetAbi {
  uint32_t  inline_tags[12]; /* +0x00..+0x2f */
  uint32_t *data;            /* +0x30 */
  void     *heap_or_alloc;   /* +0x38 */
  uint32_t  count;           /* +0x40 */
  uint32_t  cap;             /* +0x44 */
  uint8_t   dirty;           /* +0x48 */
  uint8_t   pad49[7];        /* +0x49..+0x4f */
} SjMsvcTagSetAbi;

_Static_assert(sizeof(SjGccTagSet) == 0x50, "SjGccTagSet must be 0x50 bytes");
_Static_assert(offsetof(SjGccTagSet, data) == 0x30, "SjGccTagSet.data offset");
_Static_assert(offsetof(SjGccTagSet, heap_buf) == 0x38, "SjGccTagSet.heap_buf offset");
_Static_assert(offsetof(SjGccTagSet, count) == 0x40, "SjGccTagSet.count offset");
_Static_assert(offsetof(SjGccTagSet, cap) == 0x44, "SjGccTagSet.cap offset");
_Static_assert(offsetof(SjGccTagSet, dirty) == 0x48, "SjGccTagSet.dirty offset");
_Static_assert(sizeof(SjMsvcTagSetAbi) == 0x50, "SjMsvcTagSetAbi must be 0x50 bytes");
_Static_assert(offsetof(SjMsvcTagSetAbi, data) == 0x30, "SjMsvcTagSetAbi.data offset");
_Static_assert(offsetof(SjMsvcTagSetAbi, heap_or_alloc) == 0x38, "SjMsvcTagSetAbi.heap_or_alloc offset");
_Static_assert(offsetof(SjMsvcTagSetAbi, count) == 0x40, "SjMsvcTagSetAbi.count offset");
_Static_assert(offsetof(SjMsvcTagSetAbi, cap) == 0x44, "SjMsvcTagSetAbi.cap offset");
_Static_assert(offsetof(SjMsvcTagSetAbi, dirty) == 0x48, "SjMsvcTagSetAbi.dirty offset");

/* SpatialHash cell layout (32 bytes on Linux GCC, 40 bytes on Win64 MSVC) */
typedef struct SjGccSpatialCell {
  int32_t  cx;   /* +0x00 */
  int32_t  cz;   /* +0x04 */
  SjGccVec ents; /* +0x08..+0x1f */
} SjGccSpatialCell;

typedef struct SjMsvcSpatialCellAbi {
  int32_t        cx;   /* +0x00 */
  int32_t        cz;   /* +0x04 */
  SjMsvcProxyVec ents; /* +0x08..+0x27 */
} SjMsvcSpatialCellAbi;

_Static_assert(sizeof(SjGccSpatialCell) == 32, "SjGccSpatialCell must be 32 bytes");
_Static_assert(sizeof(SjMsvcSpatialCellAbi) == 40, "SjMsvcSpatialCellAbi must be 40 bytes");

#ifdef _WIN32
typedef SjMsvcTagSetAbi      SjDstTagSet;
typedef SjMsvcSpatialCellAbi SjDstSpatialCell;
#else
typedef SjGccTagSet          SjDstTagSet;
typedef SjGccSpatialCell     SjDstSpatialCell;
#endif

/* =========================================================================
** 4. Platform-Unified `SJ_<CLASS>_OFF_<FIELD>` Aliases (Linux SysV vs Win64)
** ========================================================================= */

#ifdef _WIN32
#define SJ_ABI_PICK(lin_sym, win_sym) (win_sym)
#else
#define SJ_ABI_PICK(lin_sym, win_sym) (lin_sym)
#endif

/* cEntity (`SJ_ENT_OFF_*`) */
#define SJ_ENT_OFF_GUID                    SJ_ABI_PICK(SJ_ENT_LIN_OFF_GUID, SJ_ENT_WIN_OFF_GUID)
#define SJ_ENT_OFF_NAME_STR                SJ_ABI_PICK(SJ_ENT_LIN_OFF_NAME_STR, SJ_ENT_WIN_OFF_NAME_STR)
#define SJ_ENT_OFF_PREFAB_STR              SJ_ABI_PICK(SJ_ENT_LIN_OFF_PREFAB_STR, SJ_ENT_WIN_OFF_PREFAB_STR)
#define SJ_ENT_OFF_PREFAB_HASH             SJ_ABI_PICK(SJ_ENT_LIN_OFF_PREFAB_HASH, SJ_ENT_WIN_OFF_PREFAB_HASH)
#define SJ_ENT_OFF_CHILDREN_BEGIN          SJ_ABI_PICK(SJ_ENT_LIN_OFF_CHILDREN_BEGIN, SJ_ENT_WIN_OFF_CHILDREN_BEGIN)
#define SJ_ENT_OFF_CHILDREN_END            SJ_ABI_PICK(SJ_ENT_LIN_OFF_CHILDREN_END, SJ_ENT_WIN_OFF_CHILDREN_END)
#define SJ_ENT_OFF_PARENT                  SJ_ABI_PICK(SJ_ENT_LIN_OFF_PARENT, SJ_ENT_WIN_OFF_PARENT)
#define SJ_ENT_OFF_PLATFORM_CHILDREN_BEGIN SJ_ABI_PICK(SJ_ENT_LIN_OFF_PLATFORM_CHILDREN_BEGIN, SJ_ENT_WIN_OFF_PLATFORM_CHILDREN_BEGIN)
#define SJ_ENT_OFF_PLATFORM_CHILDREN_END   SJ_ABI_PICK(SJ_ENT_LIN_OFF_PLATFORM_CHILDREN_END, SJ_ENT_WIN_OFF_PLATFORM_CHILDREN_END)
#define SJ_ENT_OFF_PLATFORM                SJ_ABI_PICK(SJ_ENT_LIN_OFF_PLATFORM, SJ_ENT_WIN_OFF_PLATFORM)
#define SJ_ENT_OFF_SIM                     SJ_ABI_PICK(SJ_ENT_LIN_OFF_SIM, SJ_ENT_WIN_OFF_SIM)
#define SJ_ENT_OFF_COMPS_BEGIN             SJ_ABI_PICK(SJ_ENT_LIN_OFF_COMPS_BEGIN, SJ_ENT_WIN_OFF_COMPS_BEGIN)
#define SJ_ENT_OFF_COMPS_END               SJ_ABI_PICK(SJ_ENT_LIN_OFF_COMPS_END, SJ_ENT_WIN_OFF_COMPS_END)
#define SJ_ENT_OFF_SCENE_NODE              SJ_ABI_PICK(SJ_ENT_LIN_OFF_SCENE_NODE, SJ_ENT_WIN_OFF_SCENE_NODE)
#define SJ_ENT_OFF_UI_NODE                 SJ_ABI_PICK(SJ_ENT_LIN_OFF_UI_NODE, SJ_ENT_WIN_OFF_UI_NODE)
#define SJ_ENT_OFF_VISIBLE                 SJ_ABI_PICK(SJ_ENT_LIN_OFF_VISIBLE, SJ_ENT_WIN_OFF_VISIBLE)
#define SJ_ENT_OFF_SELECTED                SJ_ABI_PICK(SJ_ENT_LIN_OFF_SELECTED, SJ_ENT_WIN_OFF_SELECTED)
#define SJ_ENT_OFF_TAGSET                  SJ_ABI_PICK(SJ_ENT_LIN_OFF_TAGSET, SJ_ENT_WIN_OFF_TAGSET)
#define SJ_ENT_OFF_TAGS_DIRTY              SJ_ABI_PICK(SJ_ENT_LIN_OFF_TAGS_DIRTY, SJ_ENT_WIN_OFF_TAGS_DIRTY)
#define SJ_ENT_OFF_NETVARS_TREE            SJ_ABI_PICK(SJ_ENT_LIN_OFF_NETVARS_TREE, SJ_ENT_WIN_OFF_NETVARS_TREE)
#define SJ_ENT_OFF_NV_EVER_DIRTY           SJ_ABI_PICK(SJ_ENT_LIN_OFF_NV_EVER_DIRTY, SJ_ENT_WIN_OFF_NV_EVER_DIRTY)
#define SJ_ENT_OFF_NV_DIRTY_REARM          SJ_ABI_PICK(SJ_ENT_LIN_OFF_NV_DIRTY_REARM, SJ_ENT_WIN_OFF_NV_DIRTY_REARM)
#define SJ_ENT_OFF_SLEEPING                SJ_ABI_PICK(SJ_ENT_LIN_OFF_SLEEPING, SJ_ENT_WIN_OFF_SLEEPING)
#define SJ_ENT_OFF_CAN_SLEEP               SJ_ABI_PICK(SJ_ENT_LIN_OFF_CAN_SLEEP, SJ_ENT_WIN_OFF_CAN_SLEEP)
#define SJ_ENT_OFF_IN_LIMBO                SJ_ABI_PICK(SJ_ENT_LIN_OFF_IN_LIMBO, SJ_ENT_WIN_OFF_IN_LIMBO)
#define SJ_ENT_OFF_IN_SPATIAL_HASH         SJ_ABI_PICK(SJ_ENT_LIN_OFF_IN_SPATIAL_HASH, SJ_ENT_WIN_OFF_IN_SPATIAL_HASH)
#define SJ_ENT_OFF_HAS_LOCAL_DIRTY_NV      SJ_ABI_PICK(SJ_ENT_LIN_OFF_HAS_LOCAL_DIRTY_NV, SJ_ENT_WIN_OFF_HAS_LOCAL_DIRTY_NV)
#define SJ_ENT_OFF_NET_COMP                SJ_ABI_PICK(SJ_ENT_LIN_OFF_NET_COMP, SJ_ENT_WIN_OFF_NET_COMP)
#define SJ_ENT_OFF_TRANSFORM_COMP          SJ_ABI_PICK(SJ_ENT_LIN_OFF_TRANSFORM_COMP, SJ_ENT_WIN_OFF_TRANSFORM_COMP)
#define SJ_ENT_OFF_ANIMSTATE_COMP          SJ_ABI_PICK(SJ_ENT_LIN_OFF_ANIMSTATE_COMP, SJ_ENT_WIN_OFF_ANIMSTATE_COMP)
#define SJ_ENT_OFF_POS_SOURCE_COMP         SJ_ABI_PICK(SJ_ENT_LIN_OFF_POS_SOURCE_COMP, SJ_ENT_WIN_OFF_POS_SOURCE_COMP)
#define SJ_ENT_OFF_CACHED_POS_X            SJ_ABI_PICK(SJ_ENT_LIN_OFF_CACHED_POS_X, SJ_ENT_WIN_OFF_CACHED_POS_X)
#define SJ_ENT_OFF_CACHED_POS_Y            SJ_ABI_PICK(SJ_ENT_LIN_OFF_CACHED_POS_Y, SJ_ENT_WIN_OFF_CACHED_POS_Y)
#define SJ_ENT_OFF_CACHED_POS_Z            SJ_ABI_PICK(SJ_ENT_LIN_OFF_CACHED_POS_Z, SJ_ENT_WIN_OFF_CACHED_POS_Z)
#define SJ_ENT_OFF_RETIRED                 SJ_ABI_PICK(SJ_ENT_LIN_OFF_RETIRED, SJ_ENT_WIN_OFF_RETIRED)
#define SJ_ENT_OFF_FOLLOWERS_BEGIN         SJ_ABI_PICK(SJ_ENT_LIN_OFF_FOLLOWERS_BEGIN, SJ_ENT_WIN_OFF_FOLLOWERS_BEGIN)
#define SJ_ENT_OFF_FOLLOWERS_END           SJ_ABI_PICK(SJ_ENT_LIN_OFF_FOLLOWERS_END, SJ_ENT_WIN_OFF_FOLLOWERS_END)
#define SJ_ENT_OFF_SPAWN_STEP              SJ_ABI_PICK(SJ_ENT_LIN_OFF_SPAWN_STEP, SJ_ENT_WIN_OFF_SPAWN_STEP)
#define SJ_ENT_OFF_PREV_SER_TAGS           SJ_ABI_PICK(SJ_ENT_LIN_OFF_PREV_SER_TAGS, SJ_ENT_WIN_OFF_PREV_SER_TAGS)
#define SJ_ENT_OFF_CLICKABLE               SJ_ABI_PICK(SJ_ENT_LIN_OFF_CLICKABLE, SJ_ENT_WIN_OFF_CLICKABLE)
#define SJ_ENT_OFF_SPATIAL_NODE            SJ_ABI_PICK(SJ_ENT_LIN_OFF_SPATIAL_NODE, SJ_ENT_WIN_OFF_SPATIAL_NODE)

/* RM3 NetVar clean-entity re-arm constant (stock 0x02 preserved at SJ_ENT_OFF_NV_DIRTY_REARM) */
#define SJ_ENT_NV_REARM_CLEAN_VAL          0x02u

/* cTransformComponent (`SJ_TR_OFF_*`) */
#define SJ_TR_OFF_OWNER_ENT                SJ_ABI_PICK(SJ_TR_LIN_OFF_OWNER_ENT, SJ_TR_WIN_OFF_OWNER_ENT)
#define SJ_TR_OFF_FOLLOWER_COMP            SJ_ABI_PICK(SJ_TR_LIN_OFF_FOLLOWER_COMP, SJ_TR_WIN_OFF_FOLLOWER_COMP)
#define SJ_TR_OFF_LOCAL_POS_X              SJ_ABI_PICK(SJ_TR_LIN_OFF_LOCAL_POS_X, SJ_TR_WIN_OFF_LOCAL_POS_X)
#define SJ_TR_OFF_LOCAL_POS_Y              SJ_ABI_PICK(SJ_TR_LIN_OFF_LOCAL_POS_Y, SJ_TR_WIN_OFF_LOCAL_POS_Y)
#define SJ_TR_OFF_LOCAL_POS_Z              SJ_ABI_PICK(SJ_TR_LIN_OFF_LOCAL_POS_Z, SJ_TR_WIN_OFF_LOCAL_POS_Z)
#define SJ_TR_OFF_SCALE_X                  SJ_ABI_PICK(SJ_TR_LIN_OFF_SCALE_X, SJ_TR_WIN_OFF_SCALE_X)
#define SJ_TR_OFF_SCALE_Y                  SJ_ABI_PICK(SJ_TR_LIN_OFF_SCALE_Y, SJ_TR_WIN_OFF_SCALE_Y)
#define SJ_TR_OFF_SCALE_Z                  SJ_ABI_PICK(SJ_TR_LIN_OFF_SCALE_Z, SJ_TR_WIN_OFF_SCALE_Z)
#define SJ_TR_OFF_ROTATION                 SJ_ABI_PICK(SJ_TR_LIN_OFF_ROTATION, SJ_TR_WIN_OFF_ROTATION)
#define SJ_TR_OFF_LOCAL_MAT                SJ_ABI_PICK(SJ_TR_LIN_OFF_LOCAL_MAT, SJ_TR_WIN_OFF_LOCAL_MAT)
#define SJ_TR_OFF_LOCAL_INV_MAT            SJ_ABI_PICK(SJ_TR_LIN_OFF_LOCAL_INV_MAT, SJ_TR_WIN_OFF_LOCAL_INV_MAT)
#define SJ_TR_OFF_WORLD_MAT                SJ_ABI_PICK(SJ_TR_LIN_OFF_WORLD_MAT, SJ_TR_WIN_OFF_WORLD_MAT)
#define SJ_TR_OFF_WORLD_INV_MAT            SJ_ABI_PICK(SJ_TR_LIN_OFF_WORLD_INV_MAT, SJ_TR_WIN_OFF_WORLD_INV_MAT)
#define SJ_TR_OFF_FACING                   SJ_ABI_PICK(SJ_TR_LIN_OFF_FACING, SJ_TR_WIN_OFF_FACING)
#define SJ_TR_OFF_ON_PLATFORM              SJ_ABI_PICK(SJ_TR_LIN_OFF_ON_PLATFORM, SJ_TR_WIN_OFF_ON_PLATFORM)
#define SJ_TR_OFF_PRIOR_REP_FLAGS          SJ_ABI_PICK(SJ_TR_LIN_OFF_PRIOR_REP_FLAGS, SJ_TR_WIN_OFF_PRIOR_REP_FLAGS)
#define SJ_TR_OFF_DIRTY_REP_FLAGS          SJ_ABI_PICK(SJ_TR_LIN_OFF_DIRTY_REP_FLAGS, SJ_TR_WIN_OFF_DIRTY_REP_FLAGS)
#define SJ_TR_OFF_PHYSICS_COMP             SJ_ABI_PICK(SJ_TR_LIN_OFF_PHYSICS_COMP, SJ_TR_WIN_OFF_PHYSICS_COMP)
#define SJ_TR_OFF_WORLD_POS_X              SJ_ABI_PICK(SJ_TR_LIN_OFF_WORLD_POS_X, SJ_TR_WIN_OFF_WORLD_POS_X)
#define SJ_TR_OFF_WORLD_POS_Y              SJ_ABI_PICK(SJ_TR_LIN_OFF_WORLD_POS_Y, SJ_TR_WIN_OFF_WORLD_POS_Y)
#define SJ_TR_OFF_WORLD_POS_Z              SJ_ABI_PICK(SJ_TR_LIN_OFF_WORLD_POS_Z, SJ_TR_WIN_OFF_WORLD_POS_Z)
#define SJ_TR_OFF_FACING_MODEL             SJ_ABI_PICK(SJ_TR_LIN_OFF_FACING_MODEL, SJ_TR_WIN_OFF_FACING_MODEL)
#define SJ_TR_OFF_INTERP_Q0                SJ_ABI_PICK(SJ_TR_LIN_OFF_INTERP_Q0, SJ_TR_WIN_OFF_INTERP_Q0)
#define SJ_TR_OFF_INTERP_Q1                SJ_ABI_PICK(SJ_TR_LIN_OFF_INTERP_Q1, SJ_TR_WIN_OFF_INTERP_Q1)

/* cPhysicsComponent (`SJ_PHYS_OFF_*`) */
#define SJ_PHYS_OFF_OWNER_ENT              SJ_ABI_PICK(SJ_PHYS_LIN_OFF_OWNER_ENT, SJ_PHYS_WIN_OFF_OWNER_ENT)
#define SJ_PHYS_OFF_WAKER                  SJ_ABI_PICK(SJ_PHYS_LIN_OFF_WAKER, SJ_PHYS_WIN_OFF_WAKER)
#define SJ_PHYS_OFF_RELATED_BEGIN          SJ_ABI_PICK(SJ_PHYS_LIN_OFF_RELATED_BEGIN, SJ_PHYS_WIN_OFF_RELATED_BEGIN)
#define SJ_PHYS_OFF_RELATED_END            SJ_ABI_PICK(SJ_PHYS_LIN_OFF_RELATED_END, SJ_PHYS_WIN_OFF_RELATED_END)
#define SJ_PHYS_OFF_TRANSFORM              SJ_ABI_PICK(SJ_PHYS_LIN_OFF_TRANSFORM, SJ_PHYS_WIN_OFF_TRANSFORM)
#define SJ_PHYS_OFF_RADIUS                 SJ_ABI_PICK(SJ_PHYS_LIN_OFF_RADIUS, SJ_PHYS_WIN_OFF_RADIUS)
#define SJ_PHYS_OFF_MASS                   SJ_ABI_PICK(SJ_PHYS_LIN_OFF_MASS, SJ_PHYS_WIN_OFF_MASS)
#define SJ_PHYS_OFF_HEIGHT                 SJ_ABI_PICK(SJ_PHYS_LIN_OFF_HEIGHT, SJ_PHYS_WIN_OFF_HEIGHT)
#define SJ_PHYS_OFF_DAMPING                SJ_ABI_PICK(SJ_PHYS_LIN_OFF_DAMPING, SJ_PHYS_WIN_OFF_DAMPING)
#define SJ_PHYS_OFF_WORLD                  SJ_ABI_PICK(SJ_PHYS_LIN_OFF_WORLD, SJ_PHYS_WIN_OFF_WORLD)
#define SJ_PHYS_OFF_FRICTION               SJ_ABI_PICK(SJ_PHYS_LIN_OFF_FRICTION, SJ_PHYS_WIN_OFF_FRICTION)
#define SJ_PHYS_OFF_MOTOR_X                SJ_ABI_PICK(SJ_PHYS_LIN_OFF_MOTOR_X, SJ_PHYS_WIN_OFF_MOTOR_X)
#define SJ_PHYS_OFF_MOTOR_Y                SJ_ABI_PICK(SJ_PHYS_LIN_OFF_MOTOR_Y, SJ_PHYS_WIN_OFF_MOTOR_Y)
#define SJ_PHYS_OFF_MOTOR_Z                SJ_ABI_PICK(SJ_PHYS_LIN_OFF_MOTOR_Z, SJ_PHYS_WIN_OFF_MOTOR_Z)
#define SJ_PHYS_OFF_SAVED_MOTOR_X          SJ_ABI_PICK(SJ_PHYS_LIN_OFF_SAVED_MOTOR_X, SJ_PHYS_WIN_OFF_SAVED_MOTOR_X)
#define SJ_PHYS_OFF_SAVED_MOTOR_Y          SJ_ABI_PICK(SJ_PHYS_LIN_OFF_SAVED_MOTOR_Y, SJ_PHYS_WIN_OFF_SAVED_MOTOR_Y)
#define SJ_PHYS_OFF_SAVED_MOTOR_Z          SJ_ABI_PICK(SJ_PHYS_LIN_OFF_SAVED_MOTOR_Z, SJ_PHYS_WIN_OFF_SAVED_MOTOR_Z)
#define SJ_PHYS_OFF_BODY                   SJ_ABI_PICK(SJ_PHYS_LIN_OFF_BODY, SJ_PHYS_WIN_OFF_BODY)
#define SJ_PHYS_OFF_SHAPE                  SJ_ABI_PICK(SJ_PHYS_LIN_OFF_SHAPE, SJ_PHYS_WIN_OFF_SHAPE)
#define SJ_PHYS_OFF_SEC_WORLD_OBJ          SJ_ABI_PICK(SJ_PHYS_LIN_OFF_SEC_WORLD_OBJ, SJ_PHYS_WIN_OFF_SEC_WORLD_OBJ)
#define SJ_PHYS_OFF_MOTION_STATE           SJ_ABI_PICK(SJ_PHYS_LIN_OFF_MOTION_STATE, SJ_PHYS_WIN_OFF_MOTION_STATE)
#define SJ_PHYS_OFF_RESTITUTION            SJ_ABI_PICK(SJ_PHYS_LIN_OFF_RESTITUTION, SJ_PHYS_WIN_OFF_RESTITUTION)
#define SJ_PHYS_OFF_ACTIVE                 SJ_ABI_PICK(SJ_PHYS_LIN_OFF_ACTIVE, SJ_PHYS_WIN_OFF_ACTIVE)
#define SJ_PHYS_OFF_KEEP_ON_SLEEP          SJ_ABI_PICK(SJ_PHYS_LIN_OFF_KEEP_ON_SLEEP, SJ_PHYS_WIN_OFF_KEEP_ON_SLEEP)
#define SJ_PHYS_OFF_WAKE_CNT               SJ_ABI_PICK(SJ_PHYS_LIN_OFF_WAKE_CNT, SJ_PHYS_WIN_OFF_WAKE_CNT)
#define SJ_PHYS_OFF_CMASK                  SJ_ABI_PICK(SJ_PHYS_LIN_OFF_CMASK, SJ_PHYS_WIN_OFF_CMASK)
#define SJ_PHYS_OFF_LOCAL_CMASK            SJ_ABI_PICK(SJ_PHYS_LIN_OFF_LOCAL_CMASK, SJ_PHYS_WIN_OFF_LOCAL_CMASK)
#define SJ_PHYS_OFF_CGROUP                 SJ_ABI_PICK(SJ_PHYS_LIN_OFF_CGROUP, SJ_PHYS_WIN_OFF_CGROUP)
#define SJ_PHYS_OFF_PRIOR_REP_FLAGS        SJ_ABI_PICK(SJ_PHYS_LIN_OFF_PRIOR_REP_FLAGS, SJ_PHYS_WIN_OFF_PRIOR_REP_FLAGS)
#define SJ_PHYS_OFF_DIRTY_REP_FLAGS        SJ_ABI_PICK(SJ_PHYS_LIN_OFF_DIRTY_REP_FLAGS, SJ_PHYS_WIN_OFF_DIRTY_REP_FLAGS)

static inline int sj_phys_related_empty(const uint8_t *comp)
{
#ifdef _WIN32
  return sj_phys_win_related_empty(comp);
#else
  return sj_phys_lin_related_empty(comp);
#endif
}

/* cAnimStateComponent (`SJ_ANIM_OFF_*`) */
#define SJ_ANIM_OFF_OWNER_ENT              SJ_ABI_PICK(SJ_ANIM_LIN_OFF_OWNER_ENT, SJ_ANIM_WIN_OFF_OWNER_ENT)
#define SJ_ANIM_OFF_TIME                   SJ_ABI_PICK(SJ_ANIM_LIN_OFF_TIME, SJ_ANIM_WIN_OFF_TIME)
#define SJ_ANIM_OFF_DT_MULTIPLIER          SJ_ABI_PICK(SJ_ANIM_LIN_OFF_DT_MULTIPLIER, SJ_ANIM_WIN_OFF_DT_MULTIPLIER)
#define SJ_ANIM_OFF_CUR_ANIM_HASH          SJ_ABI_PICK(SJ_ANIM_LIN_OFF_CUR_ANIM_HASH, SJ_ANIM_WIN_OFF_CUR_ANIM_HASH)
#define SJ_ANIM_OFF_BANK_HASH              SJ_ABI_PICK(SJ_ANIM_LIN_OFF_BANK_HASH, SJ_ANIM_WIN_OFF_BANK_HASH)
#define SJ_ANIM_OFF_BUILD_HASH             SJ_ABI_PICK(SJ_ANIM_LIN_OFF_BUILD_HASH, SJ_ANIM_WIN_OFF_BUILD_HASH)
#define SJ_ANIM_OFF_SKIN_BUILD_HASH        SJ_ABI_PICK(SJ_ANIM_LIN_OFF_SKIN_BUILD_HASH, SJ_ANIM_WIN_OFF_SKIN_BUILD_HASH)
#define SJ_ANIM_OFF_PLAY_MODE              SJ_ABI_PICK(SJ_ANIM_LIN_OFF_PLAY_MODE, SJ_ANIM_WIN_OFF_PLAY_MODE)
#define SJ_ANIM_OFF_RAY_TEST_ON_BB         SJ_ABI_PICK(SJ_ANIM_LIN_OFF_RAY_TEST_ON_BB, SJ_ANIM_WIN_OFF_RAY_TEST_ON_BB)
#define SJ_ANIM_OFF_PAUSED                 SJ_ABI_PICK(SJ_ANIM_LIN_OFF_PAUSED, SJ_ANIM_WIN_OFF_PAUSED)
#define SJ_ANIM_OFF_PRIOR_REP_FLAGS        SJ_ABI_PICK(SJ_ANIM_LIN_OFF_PRIOR_REP_FLAGS, SJ_ANIM_WIN_OFF_PRIOR_REP_FLAGS)
#define SJ_ANIM_OFF_DIRTY_REP_FLAGS        SJ_ABI_PICK(SJ_ANIM_LIN_OFF_DIRTY_REP_FLAGS, SJ_ANIM_WIN_OFF_DIRTY_REP_FLAGS)
#define SJ_ANIM_OFF_REP_TIME               SJ_ABI_PICK(SJ_ANIM_LIN_OFF_REP_TIME, SJ_ANIM_WIN_OFF_REP_TIME)
#define SJ_ANIM_OFF_ADD_COLOUR             SJ_ABI_PICK(SJ_ANIM_LIN_OFF_ADD_COLOUR, SJ_ANIM_WIN_OFF_ADD_COLOUR)
#define SJ_ANIM_OFF_MULT_COLOUR            SJ_ABI_PICK(SJ_ANIM_LIN_OFF_MULT_COLOUR, SJ_ANIM_WIN_OFF_MULT_COLOUR)
#define SJ_ANIM_OFF_HUE                    SJ_ABI_PICK(SJ_ANIM_LIN_OFF_HUE, SJ_ANIM_WIN_OFF_HUE)
#define SJ_ANIM_OFF_SATURATION             SJ_ABI_PICK(SJ_ANIM_LIN_OFF_SATURATION, SJ_ANIM_WIN_OFF_SATURATION)
#define SJ_ANIM_OFF_BRIGHTNESS             SJ_ABI_PICK(SJ_ANIM_LIN_OFF_BRIGHTNESS, SJ_ANIM_WIN_OFF_BRIGHTNESS)
#define SJ_ANIM_OFF_OVERRIDE_FLAGS         SJ_ABI_PICK(SJ_ANIM_LIN_OFF_OVERRIDE_FLAGS, SJ_ANIM_WIN_OFF_OVERRIDE_FLAGS)
#define SJ_ANIM_OFF_DRAWABLE               SJ_ABI_PICK(SJ_ANIM_LIN_OFF_DRAWABLE, SJ_ANIM_WIN_OFF_DRAWABLE)
#define SJ_ANIM_OFF_FACING                 SJ_ABI_PICK(SJ_ANIM_LIN_OFF_FACING, SJ_ANIM_WIN_OFF_FACING)
#define SJ_ANIM_OFF_ANIMATE_WHILE_PAUSED   SJ_ABI_PICK(SJ_ANIM_LIN_OFF_ANIMATE_WHILE_PAUSED, SJ_ANIM_WIN_OFF_ANIMATE_WHILE_PAUSED)
#define SJ_ANIM_OFF_HIDDEN_BEGIN           SJ_ABI_PICK(SJ_ANIM_LIN_OFF_HIDDEN_BEGIN, SJ_ANIM_WIN_OFF_HIDDEN_BEGIN)
#define SJ_ANIM_OFF_HIDDEN_END             SJ_ABI_PICK(SJ_ANIM_LIN_OFF_HIDDEN_END, SJ_ANIM_WIN_OFF_HIDDEN_END)
#define SJ_ANIM_OFF_HIDDEN_CAP             SJ_ABI_PICK(SJ_ANIM_LIN_OFF_HIDDEN_CAP, SJ_ANIM_WIN_OFF_HIDDEN_CAP)
#define SJ_ANIM_OFF_SORT_ORDER             SJ_ABI_PICK(SJ_ANIM_LIN_OFF_SORT_ORDER, SJ_ANIM_WIN_OFF_SORT_ORDER)
#define SJ_ANIM_OFF_OVR_MULT_COLOUR        SJ_ABI_PICK(SJ_ANIM_LIN_OFF_OVR_MULT_COLOUR, SJ_ANIM_WIN_OFF_OVR_MULT_COLOUR)

/* cDrawableAnim (`SJ_DRAWABLE_ANIM_OFF_*`) */
#define SJ_DRAWABLE_ANIM_OFF_INHERIT_SORT  SJ_ABI_PICK(SJ_DRAWABLE_ANIM_LIN_OFF_INHERIT_SORT, SJ_DRAWABLE_ANIM_WIN_OFF_INHERIT_SORT)
#define SJ_DRAWABLE_ANIM_OFF_LAYER         SJ_ABI_PICK(SJ_DRAWABLE_ANIM_LIN_OFF_LAYER, SJ_DRAWABLE_ANIM_WIN_OFF_LAYER)
#define SJ_DRAWABLE_ANIM_OFF_CUR_ANIM_DEF  SJ_ABI_PICK(SJ_DRAWABLE_ANIM_LIN_OFF_CUR_ANIM_DEF, SJ_DRAWABLE_ANIM_WIN_OFF_CUR_ANIM_DEF)

/* cNetworkComponent (`SJ_NETCOMP_OFF_*`) */
#define SJ_NETCOMP_OFF_OWNER_ENT           SJ_ABI_PICK(SJ_NETCOMP_LIN_OFF_OWNER_ENT, SJ_NETCOMP_WIN_OFF_OWNER_ENT)
#define SJ_NETCOMP_OFF_REPLICA_SUBOBJ      SJ_ABI_PICK(SJ_NETCOMP_LIN_OFF_REPLICA_SUBOBJ, SJ_NETCOMP_WIN_OFF_REPLICA_SUBOBJ)
#define SJ_NETCOMP_OFF_VIS_MASK            SJ_ABI_PICK(SJ_NETCOMP_LIN_OFF_VIS_MASK, SJ_NETCOMP_WIN_OFF_VIS_MASK)
#define SJ_NETCOMP_OFF_BITSTREAM           SJ_ABI_PICK(SJ_NETCOMP_LIN_OFF_BITSTREAM, SJ_NETCOMP_WIN_OFF_BITSTREAM)
#define SJ_NETCOMP_OFF_LAST_SER_MODE       SJ_ABI_PICK(SJ_NETCOMP_LIN_OFF_LAST_SER_MODE, SJ_NETCOMP_WIN_OFF_LAST_SER_MODE)

/* cNetVar (`SJ_NETVAR_OFF_*`) */
#define SJ_NETVAR_OFF_DIRTY_FLAGS          SJ_ABI_PICK(SJ_NETVAR_LIN_OFF_DIRTY_FLAGS, SJ_NETVAR_WIN_OFF_DIRTY_FLAGS)
#define SJ_NETVAR_OFF_EVENT_STR            SJ_ABI_PICK(SJ_NETVAR_LIN_OFF_EVENT_STR, SJ_NETVAR_WIN_OFF_EVENT_STR)
#define SJ_NETVAR_OFF_EVENT_LEN            SJ_ABI_PICK(SJ_NETVAR_LIN_OFF_EVENT_LEN, SJ_NETVAR_WIN_OFF_EVENT_LEN)
#define SJ_NETVAR_OFF_OWNER_ENT            SJ_ABI_PICK(SJ_NETVAR_LIN_OFF_OWNER_ENT, SJ_NETVAR_WIN_OFF_OWNER_ENT)
#define SJ_NETVAR_OFF_VAL                  SJ_ABI_PICK(SJ_NETVAR_LIN_OFF_VAL, SJ_NETVAR_WIN_OFF_VAL)
#define SJ_NETVAR_OFF_USHORTARRAY_BEGIN    SJ_ABI_PICK(SJ_NETVAR_LIN_OFF_USHORTARRAY_BEGIN, SJ_NETVAR_WIN_OFF_USHORTARRAY_BEGIN)
#define SJ_NETVAR_OFF_USHORTARRAY_END      SJ_ABI_PICK(SJ_NETVAR_LIN_OFF_USHORTARRAY_END, SJ_NETVAR_WIN_OFF_USHORTARRAY_END)
#define SJ_NETVAR_OFF_USHORTARRAY_CAP      SJ_ABI_PICK(SJ_NETVAR_LIN_OFF_USHORTARRAY_CAP, SJ_NETVAR_WIN_OFF_USHORTARRAY_CAP)

/* cSoundEmitterComponent (`SJ_SOUND_OFF_*`) */
#define SJ_SOUND_OFF_OWNER_ENT             SJ_ABI_PICK(SJ_SOUND_LIN_OFF_OWNER_ENT, SJ_SOUND_WIN_OFF_OWNER_ENT)
#define SJ_SOUND_OFF_EVENTS_BEGIN          SJ_ABI_PICK(SJ_SOUND_LIN_OFF_EVENTS_BEGIN, SJ_SOUND_WIN_OFF_EVENTS_BEGIN)
#define SJ_SOUND_OFF_EVENTS_END            SJ_ABI_PICK(SJ_SOUND_LIN_OFF_EVENTS_END, SJ_SOUND_WIN_OFF_EVENTS_END)
#define SJ_SOUND_OFF_ENABLED               SJ_ABI_PICK(SJ_SOUND_LIN_OFF_ENABLED, SJ_SOUND_WIN_OFF_ENABLED)
#define SJ_SOUND_OFF_MUTED                 SJ_ABI_PICK(SJ_SOUND_LIN_OFF_MUTED, SJ_SOUND_WIN_OFF_MUTED)
#define SJ_SOUND_OFF_PRIOR_REP_FLAGS       SJ_ABI_PICK(SJ_SOUND_LIN_OFF_PRIOR_REP_FLAGS, SJ_SOUND_WIN_OFF_PRIOR_REP_FLAGS)
#define SJ_SOUND_OFF_DIRTY_REP_FLAGS       SJ_ABI_PICK(SJ_SOUND_LIN_OFF_DIRTY_REP_FLAGS, SJ_SOUND_WIN_OFF_DIRTY_REP_FLAGS)
#define SJ_SOUND_OFF_PARAM_SOUNDS          SJ_ABI_PICK(SJ_SOUND_LIN_OFF_PARAM_SOUNDS, SJ_SOUND_WIN_OFF_PARAM_SOUNDS)
#define SJ_SOUND_OFF_ACTIVE_SOUNDS         SJ_ABI_PICK(SJ_SOUND_LIN_OFF_ACTIVE_SOUNDS, SJ_SOUND_WIN_OFF_ACTIVE_SOUNDS)
#define SJ_SOUND_OFF_VOLUME_MULT           SJ_ABI_PICK(SJ_SOUND_LIN_OFF_VOLUME_MULT, SJ_SOUND_WIN_OFF_VOLUME_MULT)

/* cLightComponent (`SJ_LIGHT_OFF_*`) */
#define SJ_LIGHT_OFF_OWNER_ENT             SJ_ABI_PICK(SJ_LIGHT_LIN_OFF_OWNER_ENT, SJ_LIGHT_WIN_OFF_OWNER_ENT)
#define SJ_LIGHT_OFF_CALC_RADIUS           SJ_ABI_PICK(SJ_LIGHT_LIN_OFF_CALC_RADIUS, SJ_LIGHT_WIN_OFF_CALC_RADIUS)
#define SJ_LIGHT_OFF_FALLOFF               SJ_ABI_PICK(SJ_LIGHT_LIN_OFF_FALLOFF, SJ_LIGHT_WIN_OFF_FALLOFF)
#define SJ_LIGHT_OFF_INTENSITY             SJ_ABI_PICK(SJ_LIGHT_LIN_OFF_INTENSITY, SJ_LIGHT_WIN_OFF_INTENSITY)
#define SJ_LIGHT_OFF_RADIUS                SJ_ABI_PICK(SJ_LIGHT_LIN_OFF_RADIUS, SJ_LIGHT_WIN_OFF_RADIUS)
#define SJ_LIGHT_OFF_COLOUR_RGB            SJ_ABI_PICK(SJ_LIGHT_LIN_OFF_COLOUR_RGB, SJ_LIGHT_WIN_OFF_COLOUR_RGB)
#define SJ_LIGHT_OFF_ENABLED               SJ_ABI_PICK(SJ_LIGHT_LIN_OFF_ENABLED, SJ_LIGHT_WIN_OFF_ENABLED)
#define SJ_LIGHT_OFF_DISABLE_ON_REMOVE     SJ_ABI_PICK(SJ_LIGHT_LIN_OFF_DISABLE_ON_REMOVE, SJ_LIGHT_WIN_OFF_DISABLE_ON_REMOVE)
#define SJ_LIGHT_OFF_CLIENT_MODULATED      SJ_ABI_PICK(SJ_LIGHT_LIN_OFF_CLIENT_MODULATED, SJ_LIGHT_WIN_OFF_CLIENT_MODULATED)
#define SJ_LIGHT_OFF_PRIOR_REP_FLAGS       SJ_ABI_PICK(SJ_LIGHT_LIN_OFF_PRIOR_REP_FLAGS, SJ_LIGHT_WIN_OFF_PRIOR_REP_FLAGS)
#define SJ_LIGHT_OFF_DIRTY_REP_FLAGS       SJ_ABI_PICK(SJ_LIGHT_LIN_OFF_DIRTY_REP_FLAGS, SJ_LIGHT_WIN_OFF_DIRTY_REP_FLAGS)

/* cFollowerComponent (`SJ_FOLLOWER_OFF_*`) */
#define SJ_FOLLOWER_OFF_OWNER_ENT          SJ_ABI_PICK(SJ_FOLLOWER_LIN_OFF_OWNER_ENT, SJ_FOLLOWER_WIN_OFF_OWNER_ENT)
#define SJ_FOLLOWER_OFF_SYMBOL_HASH        SJ_ABI_PICK(SJ_FOLLOWER_LIN_OFF_SYMBOL_HASH, SJ_FOLLOWER_WIN_OFF_SYMBOL_HASH)
#define SJ_FOLLOWER_OFF_OFFSET_X           SJ_ABI_PICK(SJ_FOLLOWER_LIN_OFF_OFFSET_X, SJ_FOLLOWER_WIN_OFF_OFFSET_X)
#define SJ_FOLLOWER_OFF_OFFSET_Y           SJ_ABI_PICK(SJ_FOLLOWER_LIN_OFF_OFFSET_Y, SJ_FOLLOWER_WIN_OFF_OFFSET_Y)
#define SJ_FOLLOWER_OFF_OFFSET_Z           SJ_ABI_PICK(SJ_FOLLOWER_LIN_OFF_OFFSET_Z, SJ_FOLLOWER_WIN_OFF_OFFSET_Z)
#define SJ_FOLLOWER_OFF_TARGET_GUID        SJ_ABI_PICK(SJ_FOLLOWER_LIN_OFF_TARGET_GUID, SJ_FOLLOWER_WIN_OFF_TARGET_GUID)
#define SJ_FOLLOWER_OFF_TARGET_ENT         SJ_ABI_PICK(SJ_FOLLOWER_LIN_OFF_TARGET_ENT, SJ_FOLLOWER_WIN_OFF_TARGET_ENT)
#define SJ_FOLLOWER_OFF_OFFSET_DIRTY       SJ_ABI_PICK(SJ_FOLLOWER_LIN_OFF_OFFSET_DIRTY, SJ_FOLLOWER_WIN_OFF_OFFSET_DIRTY)
#define SJ_FOLLOWER_OFF_OWNER_TRANSFORM    SJ_ABI_PICK(SJ_FOLLOWER_LIN_OFF_OWNER_TRANSFORM, SJ_FOLLOWER_WIN_OFF_OWNER_TRANSFORM)
#define SJ_FOLLOWER_OFF_PRIOR_REP_FLAGS    SJ_ABI_PICK(SJ_FOLLOWER_LIN_OFF_PRIOR_REP_FLAGS, SJ_FOLLOWER_WIN_OFF_PRIOR_REP_FLAGS)
#define SJ_FOLLOWER_OFF_DIRTY_REP_FLAGS    SJ_ABI_PICK(SJ_FOLLOWER_LIN_OFF_DIRTY_REP_FLAGS, SJ_FOLLOWER_WIN_OFF_DIRTY_REP_FLAGS)

/* cMiniMapEntityComponent (`SJ_MINIMAP_OFF_*`) */
#define SJ_MINIMAP_OFF_PRIORITY            SJ_ABI_PICK(SJ_MINIMAP_LIN_OFF_PRIORITY, SJ_MINIMAP_WIN_OFF_PRIORITY)
#define SJ_MINIMAP_OFF_ICON_HASH           SJ_ABI_PICK(SJ_MINIMAP_LIN_OFF_ICON_HASH, SJ_MINIMAP_WIN_OFF_ICON_HASH)
#define SJ_MINIMAP_OFF_ENABLED             SJ_ABI_PICK(SJ_MINIMAP_LIN_OFF_ENABLED, SJ_MINIMAP_WIN_OFF_ENABLED)
#define SJ_MINIMAP_OFF_PRIOR_REP_FLAGS     SJ_ABI_PICK(SJ_MINIMAP_LIN_OFF_PRIOR_REP_FLAGS, SJ_MINIMAP_WIN_OFF_PRIOR_REP_FLAGS)
#define SJ_MINIMAP_OFF_DIRTY_REP_FLAGS     SJ_ABI_PICK(SJ_MINIMAP_LIN_OFF_DIRTY_REP_FLAGS, SJ_MINIMAP_WIN_OFF_DIRTY_REP_FLAGS)
#define SJ_MINIMAP_OFF_CAN_USE_CACHE       SJ_ABI_PICK(SJ_MINIMAP_LIN_OFF_CAN_USE_CACHE, SJ_MINIMAP_WIN_OFF_CAN_USE_CACHE)
#define SJ_MINIMAP_OFF_IS_PROXY            SJ_ABI_PICK(SJ_MINIMAP_LIN_OFF_IS_PROXY, SJ_MINIMAP_WIN_OFF_IS_PROXY)
#define SJ_MINIMAP_OFF_ALWAYS_OUTSIDE_VRS  SJ_ABI_PICK(SJ_MINIMAP_LIN_OFF_ALWAYS_OUTSIDE_VRS, SJ_MINIMAP_WIN_OFF_ALWAYS_OUTSIDE_VRS)

/* cUITransformComponent (`SJ_UITR_OFF_*`) */
#define SJ_UITR_OFF_OWNER_ENT              SJ_ABI_PICK(SJ_UITR_LIN_OFF_OWNER_ENT, SJ_UITR_WIN_OFF_OWNER_ENT)
#define SJ_UITR_OFF_H_ANCHOR               SJ_ABI_PICK(SJ_UITR_LIN_OFF_H_ANCHOR, SJ_UITR_WIN_OFF_H_ANCHOR)
#define SJ_UITR_OFF_V_ANCHOR               SJ_ABI_PICK(SJ_UITR_LIN_OFF_V_ANCHOR, SJ_UITR_WIN_OFF_V_ANCHOR)
#define SJ_UITR_OFF_SCALE_MODE             SJ_ABI_PICK(SJ_UITR_LIN_OFF_SCALE_MODE, SJ_UITR_WIN_OFF_SCALE_MODE)
#define SJ_UITR_OFF_LOCAL_POS_X            SJ_ABI_PICK(SJ_UITR_LIN_OFF_LOCAL_POS_X, SJ_UITR_WIN_OFF_LOCAL_POS_X)
#define SJ_UITR_OFF_LOCAL_POS_Y            SJ_ABI_PICK(SJ_UITR_LIN_OFF_LOCAL_POS_Y, SJ_UITR_WIN_OFF_LOCAL_POS_Y)
#define SJ_UITR_OFF_LOCAL_POS_Z            SJ_ABI_PICK(SJ_UITR_LIN_OFF_LOCAL_POS_Z, SJ_UITR_WIN_OFF_LOCAL_POS_Z)
#define SJ_UITR_OFF_SCALE_X                SJ_ABI_PICK(SJ_UITR_LIN_OFF_SCALE_X, SJ_UITR_WIN_OFF_SCALE_X)
#define SJ_UITR_OFF_SCALE_Y                SJ_ABI_PICK(SJ_UITR_LIN_OFF_SCALE_Y, SJ_UITR_WIN_OFF_SCALE_Y)
#define SJ_UITR_OFF_SCALE_Z                SJ_ABI_PICK(SJ_UITR_LIN_OFF_SCALE_Z, SJ_UITR_WIN_OFF_SCALE_Z)
#define SJ_UITR_OFF_ROTATION               SJ_ABI_PICK(SJ_UITR_LIN_OFF_ROTATION, SJ_UITR_WIN_OFF_ROTATION)
#define SJ_UITR_OFF_FACING                 SJ_ABI_PICK(SJ_UITR_LIN_OFF_FACING, SJ_UITR_WIN_OFF_FACING)
#define SJ_UITR_OFF_MAX_PROP_UPSCALE       SJ_ABI_PICK(SJ_UITR_LIN_OFF_MAX_PROP_UPSCALE, SJ_UITR_WIN_OFF_MAX_PROP_UPSCALE)
#define SJ_UITR_OFF_SCISSOR_PTR            SJ_ABI_PICK(SJ_UITR_LIN_OFF_SCISSOR_PTR, SJ_UITR_WIN_OFF_SCISSOR_PTR)
#define SJ_UITR_OFF_DIRTY_FLAGS            SJ_ABI_PICK(SJ_UITR_LIN_OFF_DIRTY_FLAGS, SJ_UITR_WIN_OFF_DIRTY_FLAGS)

/* cEntityManager (`SJ_EM_OFF_*`) */
#define SJ_EM_OFF_NEXT_GUID                SJ_ABI_PICK(SJ_EM_LIN_OFF_NEXT_GUID, SJ_EM_WIN_OFF_NEXT_GUID)
#define SJ_EM_OFF_NEXT_LOCAL_GUID          SJ_ABI_PICK(SJ_EM_LIN_OFF_NEXT_LOCAL_GUID, SJ_EM_WIN_OFF_NEXT_LOCAL_GUID)
#define SJ_EM_OFF_SIM                      SJ_ABI_PICK(SJ_EM_LIN_OFF_SIM, SJ_EM_WIN_OFF_SIM)
#define SJ_EM_OFF_UPDATE_LISTS_BEGIN       SJ_ABI_PICK(SJ_EM_LIN_OFF_UPDATE_LISTS_BEGIN, SJ_EM_WIN_OFF_UPDATE_LISTS_BEGIN)
#define SJ_EM_OFF_UPDATE_LISTS_END         SJ_ABI_PICK(SJ_EM_LIN_OFF_UPDATE_LISTS_END, SJ_EM_WIN_OFF_UPDATE_LISTS_END)
#define SJ_EM_OFF_WALL_UPDATE_LISTS_BEGIN  SJ_ABI_PICK(SJ_EM_LIN_OFF_WALL_UPDATE_LISTS_BEGIN, SJ_EM_WIN_OFF_WALL_UPDATE_LISTS_BEGIN)
#define SJ_EM_OFF_WALL_UPDATE_LISTS_END    SJ_ABI_PICK(SJ_EM_LIN_OFF_WALL_UPDATE_LISTS_END, SJ_EM_WIN_OFF_WALL_UPDATE_LISTS_END)
#define SJ_EM_OFF_POST_UPDATE_LISTS_BEGIN  SJ_ABI_PICK(SJ_EM_LIN_OFF_POST_UPDATE_LISTS_BEGIN, SJ_EM_WIN_OFF_POST_UPDATE_LISTS_BEGIN)
#define SJ_EM_OFF_POST_UPDATE_LISTS_END    SJ_ABI_PICK(SJ_EM_LIN_OFF_POST_UPDATE_LISTS_END, SJ_EM_WIN_OFF_POST_UPDATE_LISTS_END)
#define SJ_EM_OFF_ENTS_BEGIN               SJ_ABI_PICK(SJ_EM_LIN_OFF_ENTS_BEGIN, SJ_EM_WIN_OFF_ENTS_BEGIN)
#define SJ_EM_OFF_ENTS_END                 SJ_ABI_PICK(SJ_EM_LIN_OFF_ENTS_END, SJ_EM_WIN_OFF_ENTS_END)
#define SJ_EM_OFF_NEW_ENTS_BEGIN           SJ_ABI_PICK(SJ_EM_LIN_OFF_NEW_ENTS_BEGIN, SJ_EM_WIN_OFF_NEW_ENTS_BEGIN)
#define SJ_EM_OFF_NEW_ENTS_END             SJ_ABI_PICK(SJ_EM_LIN_OFF_NEW_ENTS_END, SJ_EM_WIN_OFF_NEW_ENTS_END)
#define SJ_EM_OFF_SPATIAL_HASH             SJ_ABI_PICK(SJ_EM_LIN_OFF_SPATIAL_HASH, SJ_EM_WIN_OFF_SPATIAL_HASH)
#define SJ_EM_OFF_SLEEP_ON                 SJ_ABI_PICK(SJ_EM_LIN_OFF_SLEEP_ON, SJ_EM_WIN_OFF_SLEEP_ON)
#define SJ_EM_OFF_SLEEP_DIRTY              SJ_ABI_PICK(SJ_EM_LIN_OFF_SLEEP_DIRTY, SJ_EM_WIN_OFF_SLEEP_DIRTY)
#define SJ_EM_OFF_PAUSE_UPDATE_LISTS_BEGIN SJ_ABI_PICK(SJ_EM_LIN_OFF_PAUSE_UPDATE_LISTS_BEGIN, SJ_EM_WIN_OFF_PAUSE_UPDATE_LISTS_BEGIN)
#define SJ_EM_OFF_PAUSE_UPDATE_LISTS_END   SJ_ABI_PICK(SJ_EM_LIN_OFF_PAUSE_UPDATE_LISTS_END, SJ_EM_WIN_OFF_PAUSE_UPDATE_LISTS_END)

/* SpatialHash (`SJ_SH_OFF_*`) */
#define SJ_SH_OFF_CELLS_BEGIN              SJ_ABI_PICK(SJ_SH_LIN_OFF_CELLS_BEGIN, SJ_SH_WIN_OFF_CELLS_BEGIN)
#define SJ_SH_OFF_CELLS_END                SJ_ABI_PICK(SJ_SH_LIN_OFF_CELLS_END, SJ_SH_WIN_OFF_CELLS_END)
#define SJ_SH_OFF_ENT_MAP                  SJ_ABI_PICK(SJ_SH_LIN_OFF_ENT_MAP, SJ_SH_WIN_OFF_ENT_MAP)
#define SJ_SH_OFF_CELL_SIZE                SJ_ABI_PICK(SJ_SH_LIN_OFF_CELL_SIZE, SJ_SH_WIN_OFF_CELL_SIZE)

/* cSimulation (`SJ_SIM_OFF_*`) */
#define SJ_SIM_OFF_TIME_SCALE              SJ_ABI_PICK(SJ_SIM_LIN_OFF_TIME_SCALE, SJ_SIM_WIN_OFF_TIME_SCALE)
#define SJ_SIM_OFF_PAUSED                  SJ_ABI_PICK(SJ_SIM_LIN_OFF_PAUSED, SJ_SIM_WIN_OFF_PAUSED)
#define SJ_SIM_OFF_ENTITY_MGR              SJ_ABI_PICK(SJ_SIM_LIN_OFF_ENTITY_MGR, SJ_SIM_WIN_OFF_ENTITY_MGR)
#define SJ_SIM_OFF_SIM_STEP                SJ_ABI_PICK(SJ_SIM_LIN_OFF_SIM_STEP, SJ_SIM_WIN_OFF_SIM_STEP)
#define SJ_SIM_OFF_SIM_TICK                SJ_ABI_PICK(SJ_SIM_LIN_OFF_SIM_TICK, SJ_SIM_WIN_OFF_SIM_TICK)
#define SJ_SIM_OFF_STATIC_TICK             SJ_ABI_PICK(SJ_SIM_LIN_OFF_STATIC_TICK, SJ_SIM_WIN_OFF_STATIC_TICK)
#define SJ_SIM_OFF_LUA_STATE               SJ_ABI_PICK(SJ_SIM_LIN_OFF_LUA_STATE, SJ_SIM_WIN_OFF_LUA_STATE)
#define SJ_SIM_OFF_GAME_PTR                SJ_ABI_PICK(SJ_SIM_LIN_OFF_GAME_PTR, SJ_SIM_WIN_OFF_GAME_PTR)
#define SJ_SIM_OFF_FIXED_SIM_ACC           SJ_ABI_PICK(SJ_SIM_LIN_OFF_FIXED_SIM_ACC, SJ_SIM_WIN_OFF_FIXED_SIM_ACC)
#define SJ_SIM_OFF_STEP_ONCE               SJ_ABI_PICK(SJ_SIM_LIN_OFF_STEP_ONCE, SJ_SIM_WIN_OFF_STEP_ONCE)
#define SJ_SIM_OFF_PENDING_STEP_ONCE       SJ_ABI_PICK(SJ_SIM_LIN_OFF_PENDING_STEP_ONCE, SJ_SIM_WIN_OFF_PENDING_STEP_ONCE)
#define SJ_SIM_OFF_ERR_HANDLER_REF         SJ_ABI_PICK(SJ_SIM_LIN_OFF_ERR_HANDLER_REF, SJ_SIM_WIN_OFF_ERR_HANDLER_REF)
#define SJ_SIM_OFF_AMBIENT_RGBA            SJ_ABI_PICK(SJ_SIM_LIN_OFF_AMBIENT_RGBA, SJ_SIM_WIN_OFF_AMBIENT_RGBA)
#define SJ_SIM_OFF_STATIC_SIM_ACC          SJ_ABI_PICK(SJ_SIM_LIN_OFF_STATIC_SIM_ACC, SJ_SIM_WIN_OFF_STATIC_SIM_ACC)
#define SJ_SIM_OFF_SHUTTING_DOWN           SJ_ABI_PICK(SJ_SIM_LIN_OFF_SHUTTING_DOWN, SJ_SIM_WIN_OFF_SHUTTING_DOWN)

/* Bullet btRigidBody / btCollisionObject (`SJ_BT_BODY_OFF_*`) */
#define SJ_BT_BODY_OFF_WORLD_TRANSFORM        SJ_ABI_PICK(SJ_BT_BODY_LIN_OFF_WORLD_TRANSFORM, SJ_BT_BODY_WIN_OFF_WORLD_TRANSFORM)
#define SJ_BT_BODY_OFF_INTERP_WORLD_TRANSFORM SJ_ABI_PICK(SJ_BT_BODY_LIN_OFF_INTERP_WORLD_TRANSFORM, SJ_BT_BODY_WIN_OFF_INTERP_WORLD_TRANSFORM)
#define SJ_BT_BODY_OFF_INTERP_LIN_VEL         SJ_ABI_PICK(SJ_BT_BODY_LIN_OFF_INTERP_LIN_VEL, SJ_BT_BODY_WIN_OFF_INTERP_LIN_VEL)
#define SJ_BT_BODY_OFF_INTERP_ANG_VEL         SJ_ABI_PICK(SJ_BT_BODY_LIN_OFF_INTERP_ANG_VEL, SJ_BT_BODY_WIN_OFF_INTERP_ANG_VEL)
#define SJ_BT_BODY_OFF_BROADPHASE_HANDLE      SJ_ABI_PICK(SJ_BT_BODY_LIN_OFF_BROADPHASE_HANDLE, SJ_BT_BODY_WIN_OFF_BROADPHASE_HANDLE)
#define SJ_BT_BODY_OFF_COLLISION_SHAPE        SJ_ABI_PICK(SJ_BT_BODY_LIN_OFF_COLLISION_SHAPE, SJ_BT_BODY_WIN_OFF_COLLISION_SHAPE)
#define SJ_BT_BODY_OFF_COLLISION_FLAGS        SJ_ABI_PICK(SJ_BT_BODY_LIN_OFF_COLLISION_FLAGS, SJ_BT_BODY_WIN_OFF_COLLISION_FLAGS)
#define SJ_BT_BODY_OFF_ISLAND_TAG             SJ_ABI_PICK(SJ_BT_BODY_LIN_OFF_ISLAND_TAG, SJ_BT_BODY_WIN_OFF_ISLAND_TAG)
#define SJ_BT_BODY_OFF_ACTIVATION_STATE       SJ_ABI_PICK(SJ_BT_BODY_LIN_OFF_ACTIVATION_STATE, SJ_BT_BODY_WIN_OFF_ACTIVATION_STATE)
#define SJ_BT_BODY_OFF_DEACTIVATION_TIME      SJ_ABI_PICK(SJ_BT_BODY_LIN_OFF_DEACTIVATION_TIME, SJ_BT_BODY_WIN_OFF_DEACTIVATION_TIME)
#define SJ_BT_BODY_OFF_FRICTION               SJ_ABI_PICK(SJ_BT_BODY_LIN_OFF_FRICTION, SJ_BT_BODY_WIN_OFF_FRICTION)
#define SJ_BT_BODY_OFF_RESTITUTION            SJ_ABI_PICK(SJ_BT_BODY_LIN_OFF_RESTITUTION, SJ_BT_BODY_WIN_OFF_RESTITUTION)
#define SJ_BT_BODY_OFF_INTERNAL_TYPE          SJ_ABI_PICK(SJ_BT_BODY_LIN_OFF_INTERNAL_TYPE, SJ_BT_BODY_WIN_OFF_INTERNAL_TYPE)
#define SJ_BT_BODY_OFF_HIT_FRACTION           SJ_ABI_PICK(SJ_BT_BODY_LIN_OFF_HIT_FRACTION, SJ_BT_BODY_WIN_OFF_HIT_FRACTION)
#define SJ_BT_BODY_OFF_CCD_MOTION_THRESHOLD   SJ_ABI_PICK(SJ_BT_BODY_LIN_OFF_CCD_MOTION_THRESHOLD, SJ_BT_BODY_WIN_OFF_CCD_MOTION_THRESHOLD)
#define SJ_BT_BODY_OFF_LINEAR_VELOCITY        SJ_ABI_PICK(SJ_BT_BODY_LIN_OFF_LINEAR_VELOCITY, SJ_BT_BODY_WIN_OFF_LINEAR_VELOCITY)
#define SJ_BT_BODY_OFF_ANGULAR_VELOCITY       SJ_ABI_PICK(SJ_BT_BODY_LIN_OFF_ANGULAR_VELOCITY, SJ_BT_BODY_WIN_OFF_ANGULAR_VELOCITY)
#define SJ_BT_BODY_OFF_LINEAR_DAMPING         SJ_ABI_PICK(SJ_BT_BODY_LIN_OFF_LINEAR_DAMPING, SJ_BT_BODY_WIN_OFF_LINEAR_DAMPING)
#define SJ_BT_BODY_OFF_ANGULAR_DAMPING        SJ_ABI_PICK(SJ_BT_BODY_LIN_OFF_ANGULAR_DAMPING, SJ_BT_BODY_WIN_OFF_ANGULAR_DAMPING)
#define SJ_BT_BODY_OFF_ADDITIONAL_DAMPING     SJ_ABI_PICK(SJ_BT_BODY_LIN_OFF_ADDITIONAL_DAMPING, SJ_BT_BODY_WIN_OFF_ADDITIONAL_DAMPING)
#define SJ_BT_BODY_OFF_LIN_SLEEP_THRESH       SJ_ABI_PICK(SJ_BT_BODY_LIN_OFF_LIN_SLEEP_THRESH, SJ_BT_BODY_WIN_OFF_LIN_SLEEP_THRESH)
#define SJ_BT_BODY_OFF_ANG_SLEEP_THRESH       SJ_ABI_PICK(SJ_BT_BODY_LIN_OFF_ANG_SLEEP_THRESH, SJ_BT_BODY_WIN_OFF_ANG_SLEEP_THRESH)
#define SJ_BT_BODY_OFF_MOTION_STATE           SJ_ABI_PICK(SJ_BT_BODY_LIN_OFF_MOTION_STATE, SJ_BT_BODY_WIN_OFF_MOTION_STATE)

/* Bullet btDiscreteDynamicsWorld / btCollisionWorld (`SJ_BT_WORLD_OFF_*`) */
#define SJ_BT_WORLD_OFF_COL_OBJS_COUNT         SJ_ABI_PICK(SJ_BT_WORLD_LIN_OFF_COL_OBJS_COUNT, SJ_BT_WORLD_WIN_OFF_COL_OBJS_COUNT)
#define SJ_BT_WORLD_OFF_COL_OBJS_DATA          SJ_ABI_PICK(SJ_BT_WORLD_LIN_OFF_COL_OBJS_DATA, SJ_BT_WORLD_WIN_OFF_COL_OBJS_DATA)
#define SJ_BT_WORLD_OFF_DISPATCH_INFO_CCD      SJ_ABI_PICK(SJ_BT_WORLD_LIN_OFF_DISPATCH_INFO_CCD, SJ_BT_WORLD_WIN_OFF_DISPATCH_INFO_CCD)
#define SJ_BT_WORLD_OFF_BROADPHASE             SJ_ABI_PICK(SJ_BT_WORLD_LIN_OFF_BROADPHASE, SJ_BT_WORLD_WIN_OFF_BROADPHASE)
#define SJ_BT_WORLD_OFF_NON_STATIC_BODIES_COUNT SJ_ABI_PICK(SJ_BT_WORLD_LIN_OFF_NON_STATIC_BODIES_COUNT, SJ_BT_WORLD_WIN_OFF_NON_STATIC_BODIES_COUNT)
#define SJ_BT_WORLD_OFF_NON_STATIC_BODIES_DATA SJ_ABI_PICK(SJ_BT_WORLD_LIN_OFF_NON_STATIC_BODIES_DATA, SJ_BT_WORLD_WIN_OFF_NON_STATIC_BODIES_DATA)
#define SJ_BT_WORLD_OFF_LOCAL_TIME             SJ_ABI_PICK(SJ_BT_WORLD_LIN_OFF_LOCAL_TIME, SJ_BT_WORLD_WIN_OFF_LOCAL_TIME)
#define SJ_BT_WORLD_OFF_SYNC_ALL_MOTION_STATES SJ_ABI_PICK(SJ_BT_WORLD_LIN_OFF_SYNC_ALL_MOTION_STATES, SJ_BT_WORLD_WIN_OFF_SYNC_ALL_MOTION_STATES)
#define SJ_BT_WORLD_OFF_LATENCY_MOTION_STATE   SJ_ABI_PICK(SJ_BT_WORLD_LIN_OFF_LATENCY_MOTION_STATE, SJ_BT_WORLD_WIN_OFF_LATENCY_MOTION_STATE)

/* Bullet btBroadphaseProxy (`SJ_BT_PROXY_OFF_*`) */
#define SJ_BT_PROXY_OFF_CLIENT_OBJECT          SJ_ABI_PICK(SJ_BT_PROXY_LIN_OFF_CLIENT_OBJECT, SJ_BT_PROXY_WIN_OFF_CLIENT_OBJECT)
#define SJ_BT_PROXY_OFF_COLLISION_FILTER_GROUP SJ_ABI_PICK(SJ_BT_PROXY_LIN_OFF_COLLISION_FILTER_GROUP, SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_GROUP)
#define SJ_BT_PROXY_OFF_COLLISION_FILTER_MASK  SJ_ABI_PICK(SJ_BT_PROXY_LIN_OFF_COLLISION_FILTER_MASK, SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_MASK)

/* cComponent (`SJ_COMP_OFF_*`) */
#define SJ_COMP_OFF_OWNER_ENT              SJ_ABI_PICK(SJ_COMP_LIN_OFF_OWNER_ENT, SJ_COMP_WIN_OFF_OWNER_ENT)

/* cComponentPool (`SJ_CPOOL_OFF_*`) */
#define SJ_CPOOL_OFF_ALL_BEGIN             SJ_ABI_PICK(SJ_CPOOL_LIN_OFF_ALL_BEGIN, SJ_CPOOL_WIN_OFF_ALL_BEGIN)
#define SJ_CPOOL_OFF_ALL_END               SJ_ABI_PICK(SJ_CPOOL_LIN_OFF_ALL_END, SJ_CPOOL_WIN_OFF_ALL_END)
#define SJ_CPOOL_OFF_AWAKE_BEGIN           SJ_ABI_PICK(SJ_CPOOL_LIN_OFF_AWAKE_BEGIN, SJ_CPOOL_WIN_OFF_AWAKE_BEGIN)
#define SJ_CPOOL_OFF_AWAKE_END             SJ_ABI_PICK(SJ_CPOOL_LIN_OFF_AWAKE_END, SJ_CPOOL_WIN_OFF_AWAKE_END)
#define SJ_CPOOL_OFF_BATCH_FN              SJ_ABI_PICK(SJ_CPOOL_LIN_OFF_BATCH_FN, SJ_CPOOL_WIN_OFF_BATCH_FN)
#define SJ_CPOOL_OFF_IS_SPLIT              SJ_ABI_PICK(SJ_CPOOL_LIN_OFF_IS_SPLIT, SJ_CPOOL_WIN_OFF_IS_SPLIT)

/* cAnimManager (`SJ_ANIMMGR_OFF_*`) */
#define SJ_ANIMMGR_OFF_BANKS_BEGIN         SJ_ABI_PICK(SJ_ANIMMGR_LIN_OFF_BANKS_BEGIN, SJ_ANIMMGR_WIN_OFF_BANKS_BEGIN)
#define SJ_ANIMMGR_OFF_BANKS_END           SJ_ABI_PICK(SJ_ANIMMGR_LIN_OFF_BANKS_END, SJ_ANIMMGR_WIN_OFF_BANKS_END)
#define SJ_ANIMMGR_OFF_BUILDS_BEGIN        SJ_ABI_PICK(SJ_ANIMMGR_LIN_OFF_BUILDS_BEGIN, SJ_ANIMMGR_WIN_OFF_BUILDS_BEGIN)
#define SJ_ANIMMGR_OFF_BUILDS_END          SJ_ABI_PICK(SJ_ANIMMGR_LIN_OFF_BUILDS_END, SJ_ANIMMGR_WIN_OFF_BUILDS_END)
#define SJ_ANIMMGR_OFF_BUILD_PTR           SJ_ABI_PICK(SJ_ANIMMGR_LIN_OFF_BUILD_PTR, SJ_ANIMMGR_WIN_OFF_BUILD_PTR)
#define SJ_ANIMMGR_OFF_BANK_ANIMS_BEGIN    SJ_ABI_PICK(SJ_ANIMMGR_LIN_OFF_BANK_ANIMS_BEGIN, SJ_ANIMMGR_WIN_OFF_BANK_ANIMS_BEGIN)
#define SJ_ANIMMGR_OFF_BANK_ANIMS_END      SJ_ABI_PICK(SJ_ANIMMGR_LIN_OFF_BANK_ANIMS_END, SJ_ANIMMGR_WIN_OFF_BANK_ANIMS_END)
#define SJ_ANIMMGR_OFF_ANIM_DEF_DATA       SJ_ABI_PICK(SJ_ANIMMGR_LIN_OFF_ANIM_DEF_DATA, SJ_ANIMMGR_WIN_OFF_ANIM_DEF_DATA)

/* cPhysicsWaker, cPhysicsWorld & cPhysicsMotionState */
#define SJ_PHYS_WAKER_OFF_ENABLED          SJ_ABI_PICK(SJ_PHYS_WAKER_LIN_OFF_ENABLED, SJ_PHYS_WAKER_WIN_OFF_ENABLED)
#define SJ_PHYS_WORLD_OFF_BT_WORLD         SJ_ABI_PICK(SJ_PHYS_WORLD_LIN_OFF_BT_WORLD, SJ_PHYS_WORLD_WIN_OFF_BT_WORLD)
#define SJ_PHYS_MSTATE_OFF_TRANSFORM       SJ_ABI_PICK(SJ_PHYS_MSTATE_LIN_OFF_TRANSFORM, SJ_PHYS_MSTATE_WIN_OFF_TRANSFORM)

/* Secondary Networked Components (`SJ_DYNSHADOW_*`, `SJ_LIGHTWATCH_*`, `SJ_MAPEXPL_*`, `SJ_SHARDCLI_*`) */
#define SJ_DYNSHADOW_OFF_PRIOR_REP_FLAGS   SJ_ABI_PICK(SJ_DYNSHADOW_LIN_OFF_PRIOR_REP_FLAGS, SJ_DYNSHADOW_WIN_OFF_PRIOR_REP_FLAGS)
#define SJ_DYNSHADOW_OFF_DIRTY_REP_FLAGS   SJ_ABI_PICK(SJ_DYNSHADOW_LIN_OFF_DIRTY_REP_FLAGS, SJ_DYNSHADOW_WIN_OFF_DIRTY_REP_FLAGS)
#define SJ_LIGHTWATCH_OFF_IN_LIGHT         SJ_ABI_PICK(SJ_LIGHTWATCH_LIN_OFF_IN_LIGHT, SJ_LIGHTWATCH_WIN_OFF_IN_LIGHT)
#define SJ_LIGHTWATCH_OFF_PRIOR_REP_FLAGS  SJ_ABI_PICK(SJ_LIGHTWATCH_LIN_OFF_PRIOR_REP_FLAGS, SJ_LIGHTWATCH_WIN_OFF_PRIOR_REP_FLAGS)
#define SJ_LIGHTWATCH_OFF_DIRTY_REP_FLAGS  SJ_ABI_PICK(SJ_LIGHTWATCH_LIN_OFF_DIRTY_REP_FLAGS, SJ_LIGHTWATCH_WIN_OFF_DIRTY_REP_FLAGS)
#define SJ_MAPEXPL_OFF_DIRTY_REP_FLAGS     SJ_ABI_PICK(SJ_MAPEXPL_LIN_OFF_DIRTY_REP_FLAGS, SJ_MAPEXPL_WIN_OFF_DIRTY_REP_FLAGS)
#define SJ_SHARDCLI_OFF_DIRTY              SJ_ABI_PICK(SJ_SHARDCLI_LIN_OFF_DIRTY, SJ_SHARDCLI_WIN_OFF_DIRTY)
#define SJ_SHARDCLI_OFF_READY              SJ_ABI_PICK(SJ_SHARDCLI_LIN_OFF_READY, SJ_SHARDCLI_WIN_OFF_READY)

/* cMap, cMapGrid, cPathfinder & cGame */
#define SJ_MAP_OFF_GRID_PTR                SJ_ABI_PICK(SJ_MAP_LIN_OFF_GRID_PTR, SJ_MAP_WIN_OFF_GRID_PTR)
#define SJ_MAPGRID_OFF_WIDTH               SJ_ABI_PICK(SJ_MAPGRID_LIN_OFF_WIDTH, SJ_MAPGRID_WIN_OFF_WIDTH)
#define SJ_MAPGRID_OFF_HEIGHT              SJ_ABI_PICK(SJ_MAPGRID_LIN_OFF_HEIGHT, SJ_MAPGRID_WIN_OFF_HEIGHT)
#define SJ_PF_OFF_WORLD_GRID               SJ_ABI_PICK(SJ_PF_LIN_OFF_WORLD_GRID, SJ_PF_WIN_OFF_WORLD_GRID)
#define SJ_GAME_OFF_SIM_STATE              SJ_ABI_PICK(SJ_GAME_LIN_OFF_SIM_STATE, SJ_GAME_WIN_OFF_SIM_STATE)

/* cNetworkManager, NetSession & NetClient */
#define SJ_NETMGR_OFF_IS_CLIENT            SJ_ABI_PICK(SJ_NETMGR_LIN_OFF_IS_CLIENT, SJ_NETMGR_WIN_OFF_IS_CLIENT)
#define SJ_NETMGR_OFF_IS_SERVER            SJ_ABI_PICK(SJ_NETMGR_LIN_OFF_IS_SERVER, SJ_NETMGR_WIN_OFF_IS_SERVER)
#define SJ_NETMGR_OFF_SESSION              SJ_ABI_PICK(SJ_NETMGR_LIN_OFF_SESSION, SJ_NETMGR_WIN_OFF_SESSION)
#define SJ_NETSESS_OFF_MAX_PLAYERS         SJ_ABI_PICK(SJ_NETSESS_LIN_OFF_MAX_PLAYERS, SJ_NETSESS_WIN_OFF_MAX_PLAYERS)
#define SJ_NETSESS_OFF_IS_DEDICATED        SJ_ABI_PICK(SJ_NETSESS_LIN_OFF_IS_DEDICATED, SJ_NETSESS_WIN_OFF_IS_DEDICATED)
#define SJ_NETSESS_OFF_IS_CLIENT_HOSTED    SJ_ABI_PICK(SJ_NETSESS_LIN_OFF_IS_CLIENT_HOSTED, SJ_NETSESS_WIN_OFF_IS_CLIENT_HOSTED)
#define SJ_NETSESS_OFF_PVP_ENABLED         SJ_ABI_PICK(SJ_NETSESS_LIN_OFF_PVP_ENABLED, SJ_NETSESS_WIN_OFF_PVP_ENABLED)
#define SJ_NETCLI_OFF_USER_FLAGS           SJ_ABI_PICK(SJ_NETCLI_LIN_OFF_USER_FLAGS, SJ_NETCLI_WIN_OFF_USER_FLAGS)
#define SJ_NETCLI_OFF_PLAYER_AGE           SJ_ABI_PICK(SJ_NETCLI_LIN_OFF_PLAYER_AGE, SJ_NETCLI_WIN_OFF_PLAYER_AGE)
#define SJ_NETCLI_OFF_IS_ADMIN             SJ_ABI_PICK(SJ_NETCLI_LIN_OFF_IS_ADMIN, SJ_NETCLI_WIN_OFF_IS_ADMIN)
#define SJ_NETCLI_OFF_IS_CONSEC_MATCH      SJ_ABI_PICK(SJ_NETCLI_LIN_OFF_IS_CONSEC_MATCH, SJ_NETCLI_WIN_OFF_IS_CONSEC_MATCH)
#define SJ_NETCLI_OFF_IS_FRIENDS           SJ_ABI_PICK(SJ_NETCLI_LIN_OFF_IS_FRIENDS, SJ_NETCLI_WIN_OFF_IS_FRIENDS)

#endif /* SJ_DST_ABI_H */
