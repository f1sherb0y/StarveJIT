/*
** Table handling.
** Copyright (C) 2005-2026 Mike Pall. See Copyright Notice in luajit.h
**
** Major portions taken verbatim or adapted from the Lua interpreter.
** Copyright (C) 1994-2008 Lua.org, PUC-Rio. See Copyright Notice in lua.h
*/

#define lj_tab_c
#define LUA_CORE

#include "lj_obj.h"
#include "lj_gc.h"
#include "lj_err.h"
#include "lj_tab.h"
#ifdef STARVEJIT
#include "lj_alloc.h"
#include "lj_dispatch.h"
#if LJ_TARGET_X64
#include <emmintrin.h>
#endif
#include "lj_frame.h"
#include "lj_meta.h"
#include "lj_state.h"
#include "lj_str.h"
#include "lj_trace.h"
#include "sj_profiler.h"
#endif

/* -- Object hashing ------------------------------------------------------ */

/* Hash an arbitrary key and return its anchor position in the hash table. */
static LJ_AINLINE Node *hashkey(const GCtab *t, cTValue *key)
{
  lj_assertX(!tvisint(key), "attempt to hash integer");
  if (tvisstr(key))
    return hashstr(t, strV(key));
  else if (tvisnum(key))
    return hashnum(t, key);
  else if (tvisbool(key))
    return hashmask(t, boolV(key));
  else
    return hashgcref(t, key->gcr);
  /* Only hash 32 bits of lightuserdata on a 64 bit CPU. Good enough? */
}

/* -- Table creation and destruction -------------------------------------- */

/* Create new hash part for table. */
static LJ_AINLINE void newhpart(lua_State *L, GCtab *t, uint32_t hbits)
{
  uint32_t hsize;
  Node *node;
  lj_assertL(hbits != 0, "zero hash size");
  if (hbits > LJ_MAX_HBITS)
    lj_err_msg(L, LJ_ERR_TABOV);
  hsize = 1u << hbits;
  node = lj_mem_newvec_t(L, hsize, Node, SJ_PROF_ALLOC_TAB_DATA);
  setmref(t->node, node);
  setfreetop(t, node, &node[hsize]);
#if defined(STARVEJIT) && LJ_GC64
  t->sj_str_bloom = 0;
#endif
  t->hmask = hsize-1;
}

/*
** Q: Why all of these copies of t->hmask, t->node etc. to local variables?
** A: Because alias analysis for C is _really_ tough.
**    Even state-of-the-art C compilers won't produce good code without this.
*/

/* Clear hash part of table. */
static LJ_AINLINE void clearhpart(GCtab *t)
{
  uint32_t i, hmask = t->hmask;
  Node *node = noderef(t->node);
  lj_assertX(t->hmask != 0, "empty hash part");
  for (i = 0; i <= hmask; i++) {
    Node *n = &node[i];
    setmref(n->next, NULL);
    setnilV(&n->key);
    setnilV(&n->val);
  }
}

/* Clear array part of table. */
static LJ_AINLINE void clearapart(GCtab *t)
{
  uint32_t asize = t->asize;
  TValue *array = tvref(t->array);
#if defined(STARVEJIT) && LJ_GC64
  /* GC64 LJ_TNIL is all-ones (~0ULL), so memset vectorizes array nil-fill. */
  if (asize > 0)
    memset(array, 0xff, (size_t)asize * sizeof(TValue));
#else
  uint32_t i;
  for (i = 0; i < asize; i++)
    setnilV(&array[i]);
#endif
}

/* Create a new table. Note: the slots are not initialized (yet). */
static GCtab *newtab(lua_State *L, uint32_t asize, uint32_t hbits)
{
  GCtab *t;
#if defined(STARVEJIT) && defined(SJ_USE_SLAB) && LJ_GC64
  global_State *g = G(L);
  if (LJ_LIKELY(!g->sj_prof_alloc_on && asize <= LJ_MAX_COLOSIZE &&
                hbits <= SJ_SLAB_MAX_HBITS)) {
    if (asize == 0 && hbits >= 1u && hbits <= SJ_TAB_COLO_HASH_MAX) {
      uint32_t hsize = 1u << hbits;
      GCSize totalsz = (GCSize)sizetabcolohash(hbits);
      Node *node;
      t = (GCtab *)sj_slab_alloc_fast(g, totalsz);
      if (LJ_UNLIKELY(t == NULL))
        lj_err_mem(L);
      lj_assertG(checkptrGC(t),
                 "allocated memory address %p outside required range", t);
      g->gc.total += totalsz;
      setgcrefr(t->nextgc, g->gc.root);
      setgcref(g->gc.root, obj2gco(t));
      g->gcgen.young_objs++;
      newwhite(g, t);
      t->gct = ~LJ_TTAB;
      t->nomm = SJ_TAB_NOMM_INIT;
      t->colo = (int8_t)(SJ_TAB_COLO_HASH | hbits);
      t->sj_fb_slot = 0;
      t->sj_fb_gen = 0;
      t->sj_fb_voted = 0;
      setmref(t->array, NULL);
      setgcrefnull(t->metatable);
      t->asize = 0;
      t->hmask = hsize - 1u;
      node = (Node *)((char *)t + sizeof(GCtab));
      setmref(t->node, node);
      setfreetop(t, node, &node[hsize]);
      t->sj_str_bloom = 0;
      return t;
    }
    GCSize tsz = (LJ_MAX_COLOSIZE != 0 && asize > 0)
                   ? sizetabcolo(asize)
                   : (GCSize)sizeof(GCtab);
    t = (GCtab *)sj_slab_alloc_fast(g, tsz);
    if (LJ_UNLIKELY(t == NULL))
      lj_err_mem(L);
    lj_assertG(checkptrGC(t),
               "allocated memory address %p outside required range", t);
    if (hbits > 0) {
      uint32_t hsize = 1u << hbits;
      GCSize nsz = (GCSize)hsize * (GCSize)sizeof(Node);
      Node *node = (Node *)sj_slab_alloc_fast(g, nsz);
      if (LJ_UNLIKELY(node == NULL)) {
        sj_slab_free_raw(g, t, tsz);
        lj_err_mem(L);
      }
      g->gc.total += tsz + nsz;
      setgcrefr(t->nextgc, g->gc.root);
      setgcref(g->gc.root, obj2gco(t));
      g->gcgen.young_objs++;
      newwhite(g, t);
      t->gct = ~LJ_TTAB;
      t->nomm = SJ_TAB_NOMM_INIT;
      t->colo = (int8_t)asize;
      t->sj_fb_slot = 0;
      t->sj_fb_gen = 0;
      t->sj_fb_voted = 0;
      setmref(t->array, asize > 0 ? (TValue *)((char *)t + sizeof(GCtab)) : NULL);
      setgcrefnull(t->metatable);
      t->asize = asize;
      t->hmask = hsize - 1u;
      setmref(t->node, node);
      setfreetop(t, node, &node[hsize]);
      t->sj_str_bloom = 0;
      return t;
    } else {
      Node *nilnode = &g->nilnode;
      g->gc.total += tsz;
      setgcrefr(t->nextgc, g->gc.root);
      setgcref(g->gc.root, obj2gco(t));
      g->gcgen.young_objs++;
      newwhite(g, t);
      t->gct = ~LJ_TTAB;
      t->nomm = SJ_TAB_NOMM_INIT;
      t->colo = (int8_t)asize;
      t->sj_fb_slot = 0;
      t->sj_fb_gen = 0;
      t->sj_fb_voted = 0;
      setmref(t->array, asize > 0 ? (TValue *)((char *)t + sizeof(GCtab)) : NULL);
      setgcrefnull(t->metatable);
      t->asize = asize;
      t->hmask = 0;
      setmref(t->node, nilnode);
      t->sj_freetop_ofs = 0;
      t->sj_str_bloom = 0;
      return t;
    }
  }
#endif
  /* First try to colocate small hash-only tables (hbits 1..3 -> 112/160/256B). */
#if defined(STARVEJIT) && LJ_GC64
  if (asize == 0 && hbits >= 1u && hbits <= SJ_TAB_COLO_HASH_MAX) {
    uint32_t hsize = 1u << hbits;
    Node *node;
    lj_assertL((sizeof(GCtab) & 7) == 0, "bad GCtab size");
    t = (GCtab *)lj_mem_newgco_t(L, (GCSize)sizetabcolohash(hbits), SJ_PROF_ALLOC_TAB);
    t->gct = ~LJ_TTAB;
    t->nomm = SJ_TAB_NOMM_INIT;
    t->colo = (int8_t)(SJ_TAB_COLO_HASH | hbits);
    t->sj_fb_slot = 0;
    t->sj_fb_gen = 0;
    t->sj_fb_voted = 0;
    setmref(t->array, NULL);
    setgcrefnull(t->metatable);
    t->asize = 0;
    t->hmask = hsize - 1u;
    node = (Node *)((char *)t + sizeof(GCtab));
    setmref(t->node, node);
    setfreetop(t, node, &node[hsize]);
    t->sj_str_bloom = 0;
    return t;
  }
#endif
  /* First try to colocate the array part. */
  if (LJ_MAX_COLOSIZE != 0 && asize > 0 && asize <= LJ_MAX_COLOSIZE) {
    Node *nilnode;
    lj_assertL((sizeof(GCtab) & 7) == 0, "bad GCtab size");
    t = (GCtab *)lj_mem_newgco_t(L, sizetabcolo(asize), SJ_PROF_ALLOC_TAB);
    t->gct = ~LJ_TTAB;
    t->nomm = SJ_TAB_NOMM_INIT;
    t->colo = (int8_t)asize;
#if defined(STARVEJIT) && LJ_GC64
    t->sj_fb_slot = 0;
    t->sj_fb_gen = 0;
    t->sj_fb_voted = 0;
#endif
    setmref(t->array, (TValue *)((char *)t + sizeof(GCtab)));
    setgcrefnull(t->metatable);
    t->asize = asize;
    t->hmask = 0;
    nilnode = &G(L)->nilnode;
    setmref(t->node, nilnode);
#if defined(STARVEJIT) && LJ_GC64
    t->sj_freetop_ofs = 0;
    t->sj_str_bloom = 0;
#elif LJ_GC64
    setmref(t->freetop, nilnode);
#endif
  } else {  /* Otherwise separately allocate the array part. */
    Node *nilnode;
    t = lj_mem_newobj_t(L, GCtab, SJ_PROF_ALLOC_TAB);
    t->gct = ~LJ_TTAB;
    t->nomm = SJ_TAB_NOMM_INIT;
    t->colo = 0;
#if defined(STARVEJIT) && LJ_GC64
    t->sj_fb_slot = 0;
    t->sj_fb_gen = 0;
    t->sj_fb_voted = 0;
#endif
    setmref(t->array, NULL);
    setgcrefnull(t->metatable);
    t->asize = 0;  /* In case the array allocation fails. */
    t->hmask = 0;
    nilnode = &G(L)->nilnode;
    setmref(t->node, nilnode);
#if defined(STARVEJIT) && LJ_GC64
    t->sj_freetop_ofs = 0;
    t->sj_str_bloom = 0;
#elif LJ_GC64
    setmref(t->freetop, nilnode);
#endif
    if (asize > 0) {
      if (asize > LJ_MAX_ASIZE)
	lj_err_msg(L, LJ_ERR_TABOV);
      setmref(t->array, lj_mem_newvec_t(L, asize, TValue, SJ_PROF_ALLOC_TAB_DATA));
      t->asize = asize;
    }
  }
  if (hbits)
    newhpart(L, t, hbits);
  return t;
}

/* Create a new table.
**
** IMPORTANT NOTE: The API differs from lua_createtable()!
**
** The array size is non-inclusive. E.g. asize=128 creates array slots
** for 0..127, but not for 128. If you need slots 1..128, pass asize=129
** (slot 0 is wasted in this case).
**
** The hash size is given in hash bits. hbits=0 means no hash part.
** hbits=1 creates 2 hash slots, hbits=2 creates 4 hash slots and so on.
*/
GCtab *lj_tab_new(lua_State *L, uint32_t asize, uint32_t hbits)
{
  GCtab *t = newtab(L, asize, hbits);
  clearapart(t);
  if (t->hmask > 0) clearhpart(t);
  return t;
}

#ifdef STARVEJIT
GCtab *lj_tab_new_ctor(lua_State *L, uint32_t asize, uint32_t hbits)
{
  GCtab *t = lj_tab_new(L, asize, sj_tnew_hbits(hbits));
#if LJ_GC64
  if (hbits == SJ_TNEW_SINGLE) t->sj_freetop_ofs = 0;
#endif
  return t;
}

/* An empty constructor starts at the nil node regardless of the backing
** storage. tab_grow_reserved initializes slots upon their first logical use. */
GCtab *lj_tab_new_reserved(lua_State *L, uint32_t hbits)
{
#if LJ_GC64
  if (hbits != 0 && hbits <= SJ_TAB_COLO_HASH_MAX) {
    GCtab *t = newtab(L, 0, hbits);
    t->hmask = 0;
    setmref(t->node, &G(L)->nilnode);
    t->sj_freetop_ofs = 0;
    return t;
  }
#else
  UNUSED(hbits);
#endif
  return lj_tab_new(L, 0, 0);
}
#endif

#if defined(STARVEJIT) && LJ_GC64
/* R33A-SJShape: 11 capacity classes mapping 1-to-1 onto existing sj_slab_cls2sz bins:
** capacities {2,4,6,8,12,16,24,32,40,48,56} -> colocated {80,96,112,128,160,192,256,320,384,448,512}B. */
LJ_DATADEF const uint8_t sj_shape_caps[SJ_SHAPE_NCAPCLS] = {
  2, 4, 6, 8, 12, 16, 24, 32, 40, 48, 56
};

static LJ_AINLINE uint32_t sj_shape_cap_to_cls(uint32_t n)
{
  uint32_t i;
  for (i = 0; i < SJ_SHAPE_NCAPCLS - 1u; i++) {
    if (n <= sj_shape_caps[i])
      return i;
  }
  return SJ_SHAPE_NCAPCLS - 1u;
}

static LJ_AINLINE int sj_str_is_fast_mm(global_State *g, const GCstr *s)
{
  uint32_t mm;
  for (mm = 0; mm <= MM_FAST; mm++) {
    if (mmname_str(g, mm) == s)
      return 1;
  }
  return 0;
}

/* Direct rehash insertion for guaranteed-unique string keys into a fresh hash part. */
static LJ_AINLINE int tab_rehash_insert_str(GCtab *t, cTValue *key, cTValue *val)
{
  uint32_t hmask = t->hmask;
  Node *nodebase, *n;
  if (LJ_UNLIKELY(hmask == 0))
    return 0;
  nodebase = noderef(t->node);
  n = &nodebase[strV(key)->sid & hmask];
  if (LJ_LIKELY(tvisnil(&n->val))) {
    n->key.u64 = key->u64;
    n->val.u64 = val->u64;
#if LJ_GC64
    sj_tab_bloom_add(t, strV(key));
#endif
    return 1;
  } else {
    Node *collide, *freenode = getfreetop(t, nodebase);
    do {
      if (LJ_UNLIKELY(freenode == nodebase))
        return 0;
    } while (!tvisnil(&(--freenode)->key));
    setfreetop(t, nodebase, freenode);
    collide = hashkey(t, &n->key);
    if (collide != n) {
      while (noderef(collide->next) != n)
        collide = nextnode(collide);
      setmref(collide->next, freenode);
      freenode->val = n->val;
      freenode->key = n->key;
      freenode->next = n->next;
      setmref(n->next, NULL);
      n->key.u64 = key->u64;
      n->val.u64 = val->u64;
    } else {
      setmrefr(freenode->next, n->next);
      setmref(n->next, freenode);
      freenode->key.u64 = key->u64;
      freenode->val.u64 = val->u64;
    }
#if LJ_GC64
    sj_tab_bloom_add(t, strV(key));
#endif
    return 1;
  }
}

static uint32_t sj_shape_hbits(const SJShape *sh)
{
  uint32_t hb = hsize2hbits(sh->nkeys);
  return hb > sh->initial_hbits ? hb : sh->initial_hbits;
}

/* Shape slots are stable across field additions, while Lua 5.1 walks
** physical hash positions. Recreate only the final growth step: reinsert
** the last full ancestor in reverse hash order, then add the new fields.
** During construction the values are just slot indices. */
static void sj_shape_layout(global_State *g, const SJShape *sh, GCtab *t, Node *node)
{
  const SJShape *prev = sh;
  uint32_t i, n = sh->nkeys, size = 1u << sj_shape_hbits(sh);
  uint32_t split = n > 2 && n > (1u << sh->initial_hbits) ? size/2 : 0;
  while (prev->nkeys > split && split)
    prev = G2GG(g)->sj_shapes[prev->parent_id];
  setmref(t->node, node);
  t->hmask = size - 1;
  setfreetop(t, node, node+size);
  t->sj_str_bloom = 0;
  clearhpart(t);
  for (i = 0; i < n; i++) {
    uint32_t slot = i < split ? prev->order[split-i-1] : i;
    TValue key, val;
    int ok;
    key.u64 = ((uint64_t)LJ_TSTR << 47) | (uintptr_t)sh->keys[slot];
    val.u64 = slot;
    ok = tab_rehash_insert_str(t, &key, &val);
    lj_assertG(ok, "shape layout overflow");
    UNUSED(ok);
  }
  if (n == 1 && !sh->initial_hbits) t->sj_freetop_ofs = 0;
}

static void sj_shape_order(global_State *g, SJShape *sh)
{
  GCtab layout;
  Node node[64];
  uint32_t i;
  LJ_STATIC_ASSERT(SJ_SHAPE_MAX_KEYS <= 64);
  sj_shape_layout(g, sh, &layout, node);
  /* Keep the cursor a physical node index even across unshaping in GC. */
  memset(sh->order, 0xff, sizeof(sh->order));
  for (i = 0; i <= layout.hmask; i++) {
    if (!tvisnil(&node[i].val)) {
      uint8_t slot = (uint8_t)node[i].val.u64;
      sh->rank[slot] = (uint8_t)i;
      sh->order[i] = slot;
      sh->span = (uint8_t)(i+1);
    }
  }
}

static SJShape *sj_shape_alloc_node(global_State *g, uint16_t parent_id,
                                    uint8_t nkeys, GCstr *const *keys,
                                    uint32_t bloom, uint8_t flags)
{
  GG_State *GG = G2GG(g);
  SJShape *sh;
  uint16_t id;
  if (GG->sj_shape_count + 1u >= SJ_SHAPE_MAX_SHAPES)
    return NULL;
  if (GG->sj_shape_count + 1u >= GG->sj_shape_cap) {
    uint32_t old_cap = GG->sj_shape_cap;
    uint32_t new_cap = old_cap ? (old_cap << 1) : 64u;
    SJShape **np;
    if (new_cap > SJ_SHAPE_MAX_SHAPES) new_cap = SJ_SHAPE_MAX_SHAPES;
    np = (SJShape **)g->allocf(g->allocd, GG->sj_shapes,
                               (size_t)old_cap * sizeof(SJShape *),
                               (size_t)new_cap * sizeof(SJShape *));
    if (!np) return NULL;
    memset(np + old_cap, 0, (size_t)(new_cap - old_cap) * sizeof(SJShape *));
    GG->sj_shapes = np;
    GG->sj_shape_cap = (uint16_t)new_cap;
  }
  sh = (SJShape *)g->allocf(g->allocd, NULL, 0, sizeof(SJShape));
  if (!sh) return NULL;
  memset(sh, 0, sizeof(SJShape));
  setnilV(&sh->nilnode.val);
  setnilV(&sh->nilnode.key);
  setmref(sh->nilnode.next, NULL);
  if (nkeys > 0) {
    uint32_t hsz = 2u, i;
    while (hsz < (uint32_t)nkeys * 2u) hsz <<= 1;
    if (hsz > 128u) hsz = 128u;
    sh->keys = (GCstr **)g->allocf(g->allocd, NULL, 0, (size_t)nkeys * sizeof(GCstr *));
    sh->slot_hash = (uint8_t *)g->allocf(g->allocd, NULL, 0, hsz);
    if (!sh->keys || !sh->slot_hash) {
      if (sh->keys) g->allocf(g->allocd, sh->keys, (size_t)nkeys * sizeof(GCstr *), 0);
      if (sh->slot_hash) g->allocf(g->allocd, sh->slot_hash, hsz, 0);
      g->allocf(g->allocd, sh, sizeof(SJShape), 0);
      return NULL;
    }
    memcpy(sh->keys, keys, (size_t)nkeys * sizeof(GCstr *));
    for (i = 0; i < nkeys && i < 8u; i++)
      sh->inline_keys[i] = keys[i];
    memset(sh->slot_hash, 0, hsz);
    sh->hash_mask = (uint8_t)(hsz - 1u);
    for (i = 0; i < nkeys; i++) {
      uint32_t idx = keys[i]->sid & sh->hash_mask;
      while (sh->slot_hash[idx] != 0)
        idx = (idx + 1u) & sh->hash_mask;
      sh->slot_hash[idx] = (uint8_t)(i + 1u);
    }
  }
  id = ++GG->sj_shape_count;
  sh->id = id;
  sh->parent_id = parent_id;
  sh->nkeys = nkeys;
  sh->initial_hbits = parent_id ? GG->sj_shapes[parent_id]->initial_hbits : (uint8_t)(id-1);
  if (nkeys) sj_shape_order(g, sh);
  sh->str_bloom = bloom;
  sh->flags = flags;
  GG->sj_shapes[id] = sh;
  return sh;
}

static SJShape *sj_shape_get_root(global_State *g)
{
  GG_State *GG = G2GG(g);
  /* An empty {} and a record literal can acquire identical keys yet
  ** traverse in different orders. Reserve root IDs 1..5 by initial hbits. */
  while (GG->sj_shape_count <= SJ_SHAPE_MAX_HBITS)
    if (!sj_shape_alloc_node(g, 0, 0, NULL, 0, 0)) return NULL;
  return GG->sj_shapes[1];
}

void sj_shape_freeall(global_State *g)
{
  GG_State *GG = G2GG(g);
  uint32_t i;
  if (!GG->sj_shapes) return;
  for (i = 1u; i <= GG->sj_shape_count; i++) {
    SJShape *sh = GG->sj_shapes[i];
    if (!sh) continue;
    if (sh->keys)
      g->allocf(g->allocd, sh->keys, (size_t)sh->nkeys * sizeof(GCstr *), 0);
    if (sh->slot_hash)
      g->allocf(g->allocd, sh->slot_hash, (size_t)sh->hash_mask + 1u, 0);
    if (sh->trans)
      g->allocf(g->allocd, sh->trans, (size_t)sh->trans_cap * sizeof(SJShapeTrans), 0);
    g->allocf(g->allocd, sh, sizeof(SJShape), 0);
  }
  g->allocf(g->allocd, GG->sj_shapes, (size_t)GG->sj_shape_cap * sizeof(SJShape *), 0);
  GG->sj_shapes = NULL;
  GG->sj_shape_count = 0;
  GG->sj_shape_cap = 0;
}

int32_t sj_shape_find_slot(const SJShape *sh, const GCstr *key)
{
  uint32_t mask, idx;
  uint8_t ent;
  if (LJ_UNLIKELY(sh->nkeys == 0))
    return -1;
  mask = (uint32_t)sh->hash_mask;
  idx = key->sid & mask;
  while ((ent = sh->slot_hash[idx]) != 0) {
    uint32_t slot = (uint32_t)ent - 1u;
    if (LJ_LIKELY(sh->keys[slot] == key))
      return (int32_t)slot;
    idx = (idx + 1u) & mask;
  }
  return -1;
}

TValue * LJ_FASTCALL sj_tab_shape_getstr_asm(GCtab *t, const GCstr *key)
{
  SJShape *sh = sj_tab_shape(t);
  int32_t slot = sj_shape_find_slot(sh, key);
  if (LJ_LIKELY(slot >= 0))
    return &tvref(t->array)[slot];
  return NULL;
}

static LJ_AINLINE uint32_t sj_shape_max_trans(uint8_t nkeys)
{
  if (nkeys == 0) return 2048u;
  if (nkeys == 1) return 512u;
  if (nkeys == 2) return 128u;
  return SJ_SHAPE_MAX_TRANS;
}

SJShape *sj_shape_find_transition(global_State *g, const SJShape *sh, const GCstr *key)
{
  GG_State *GG = G2GG(g);
  if (sh->trans_cap > 0) {
    uint32_t mask = (uint32_t)sh->trans_cap - 1u;
    uint32_t idx = key->sid & mask;
    while (sh->trans[idx].key != NULL) {
      if (sh->trans[idx].key == key)
        return GG->sj_shapes[sh->trans[idx].next_id];
      idx = (idx + 1u) & mask;
    }
  }
  return NULL;
}

static SJShape *sj_shape_transition(global_State *g, SJShape *sh, GCstr *key)
{
  SJShape *known;
  uint32_t max_tr;
  if (LJ_UNLIKELY(sh->dict_only || sh->nkeys >= SJ_SHAPE_MAX_KEYS))
    return NULL;
  known = sj_shape_find_transition(g, sh, key);
  if (known) return known;
  max_tr = sj_shape_max_trans(sh->nkeys);
  if (sh->ntrans >= max_tr) {
    sh->dict_only = 1u;
    return NULL;
  }
  if ((uint32_t)(sh->ntrans + 1u) * 4u > (uint32_t)sh->trans_cap * 3u) {
    uint32_t old_c = sh->trans_cap;
    uint32_t new_c = old_c ? (old_c << 1) : 4u;
    SJShapeTrans *nt = (SJShapeTrans *)g->allocf(g->allocd, NULL, 0,
                                                 (size_t)new_c * sizeof(SJShapeTrans));
    if (!nt) return NULL;
    memset(nt, 0, (size_t)new_c * sizeof(SJShapeTrans));
    if (old_c > 0) {
      uint32_t i, nmask = new_c - 1u;
      for (i = 0; i < old_c; i++) {
        GCstr *ek = sh->trans[i].key;
        if (ek != NULL) {
          uint32_t idx = ek->sid & nmask;
          while (nt[idx].key != NULL) idx = (idx + 1u) & nmask;
          nt[idx] = sh->trans[i];
        }
      }
      g->allocf(g->allocd, sh->trans, (size_t)old_c * sizeof(SJShapeTrans), 0);
    }
    sh->trans = nt;
    sh->trans_cap = (uint16_t)new_c;
  }
  {
    GCstr *kbuf[SJ_SHAPE_MAX_KEYS];
    uint8_t nk = sh->nkeys;
    uint32_t bloom = sh->str_bloom | (1u << (key->sid & 31u));
    uint8_t flags = (uint8_t)((sh->flags & SJ_SHAPE_F_HAS_MM) |
                              (sj_str_is_fast_mm(g, key) ? SJ_SHAPE_F_HAS_MM : 0u));
    SJShape *next;
    uint32_t mask, idx;
    if (nk > 0) memcpy(kbuf, sh->keys, (size_t)nk * sizeof(GCstr *));
    kbuf[nk] = key;
    next = sj_shape_alloc_node(g, sh->id, (uint8_t)(nk + 1u), kbuf, bloom, flags);
    if (!next) return NULL;
    mask = (uint32_t)sh->trans_cap - 1u;
    idx = key->sid & mask;
    while (sh->trans[idx].key != NULL) idx = (idx + 1u) & mask;
    sh->trans[idx].key = key;
    sh->trans[idx].next_id = next->id;
    sh->ntrans++;
    return next;
  }
}

static GCtab *sj_tab_new_shaped(lua_State *L, uint32_t cap_cls, uint32_t initial_hbits)
{
  global_State *g = G(L);
  GG_State *GG = G2GG(g);
  SJShape *sh;
  uint32_t cap, i;
  GCSize totalsz;
  GCtab *t;
  TValue *slots;
  if (cap_cls >= SJ_SHAPE_NCAPCLS)
    cap_cls = SJ_SHAPE_NCAPCLS - 1u;
  if (LJ_UNLIKELY(!sj_shape_get_root(g)))
    return lj_tab_new(L, 0, initial_hbits);
  sh = GG->sj_shapes[initial_hbits + 1];
  cap = sj_shape_caps[cap_cls];
  totalsz = (GCSize)sizetabcoloshape(cap_cls);
#ifdef SJ_USE_SLAB
  if (LJ_LIKELY(!g->sj_prof_alloc_on)) {
    t = (GCtab *)sj_slab_alloc_fast(g, totalsz);
    if (LJ_UNLIKELY(!t))
      lj_err_mem(L);
    lj_assertG(checkptrGC(t), "allocated memory address %p outside required range", t);
    g->gc.total += totalsz;
    setgcrefr(t->nextgc, g->gc.root);
    setgcref(g->gc.root, obj2gco(t));
    g->gcgen.young_objs++;
    newwhite(g, t);
  } else
#endif
  {
    t = (GCtab *)lj_mem_newgco_t(L, totalsz, SJ_PROF_ALLOC_TAB);
  }
  t->gct = ~LJ_TTAB;
  t->nomm = SJ_TAB_NOMM_INIT;
  t->colo = (int8_t)(SJ_TAB_COLO_SHAPE | cap_cls);
  t->sj_fb_slot = SJ_TAB_UNMARKED_OOP;  /* Includes inlined shape transitions. */
  t->sj_fb_gen = 0;
  t->sj_fb_voted = 0;
  slots = (TValue *)((char *)t + sizeof(GCtab));
  setmref(t->array, slots);
  setgcrefnull(t->metatable);
  setmref(t->node, &sh->nilnode);
  t->asize = 0;
  t->hmask = 0;
  t->sj_freetop_ofs = sj_shape_make_tag(sh->id, cap_cls, 1);
  t->sj_str_bloom = sh->str_bloom;
  for (i = 0; i < cap; i++)
    setnilV(&slots[i]);
  return t;
}

static LJ_AINLINE void sj_tab_ever_mt_on_str(global_State *g, GCtab *t, const GCstr *key)
{
  if (LJ_UNLIKELY(t->sj_fb_voted & SJ_TAB_EVER_MT)) {
    ((GCstr *)key)->hashalg |= (uint8_t)SJ_STR_IN_MT;
    if (LJ_UNLIKELY(key == mmname_str(g, MM_mode)))
      t->sj_fb_voted &= (uint8_t)~SJ_TAB_NO_WEAK_MT;
  }
}

/* Feedback predicts storage only. A missing field is observable through
** next(), even when every recorded instance so far has had the field. */
static void sj_tab_shape_vote_fb(global_State *g, GCtab *t, const SJShape *next)
{
  uint32_t slot = t->sj_fb_slot & SJ_TAB_FB_SLOT_MASK, need;
  uint8_t vote = t->sj_fb_voted & 7u;
  SJTNewFB *fb;
  if (!slot || !g->sj_tnew_fb) return;
  fb = &g->sj_tnew_fb[slot-1];
  if (fb->gen != t->sj_fb_gen || fb->shape_diverge >= 2u) return;
  if (!next) {
    if (vote < 4u) {
      t->sj_fb_voted = (uint8_t)((t->sj_fb_voted & ~7u) | 4u);
      if (++fb->shape_diverge >= 2u) {
        fb->shape_votes = 0;
        if (fb->tpl_state == 0) fb->tpl_state = 4u;
      }
    }
    return;
  }
  if (!vote) {
    vote = 1;
    if (fb->shape_votes < 255u) fb->shape_votes++;
  }
  need = sj_shape_cap_to_cls(next->nkeys);
  if (need > fb->shape_cap_cls) {
    if (fb->shape_votes <= 4u) {
      fb->shape_cap_cls = (uint8_t)need;
    } else if (vote < 2u) {
      vote = 2;
      if (++fb->shape_cap_votes >= 4u) {
        fb->shape_cap_cls = (uint8_t)need;
        fb->shape_cap_votes = 0;
      }
    }
  }
  t->sj_fb_voted = (uint8_t)((t->sj_fb_voted & ~7u) | vote);
}

static LJ_AINLINE void sj_check_invalidate_udmt(global_State *g, const GCtab *t);
static LJ_AINLINE void sj_check_invalidate_prop_env(global_State *g, const GCtab *t, const GCstr *s);

static LJ_AINLINE void tab_install_hash(global_State *g, GCtab *t,
                                        Node *node, uint32_t hsize)
{
  setmref(t->node, node ? node : &g->nilnode);
  t->sj_str_bloom = 0;
  t->hmask = hsize ? hsize - 1u : 0;
  if (node) {
    setfreetop(t, node, &node[hsize]);
    clearhpart(t);
  } else {
    t->sj_freetop_ofs = 0;
  }
}

/* Plain unshaping preserves positions and tombstones. A resize instead
** reinserts live fields in reverse physical order into the final hash. */
static void sj_shape_restore(lua_State *L, GCtab *t, Node *node,
                             uint32_t resize_hsize)
{
  global_State *g = G(L);
  SJShape *sh = sj_tab_shape(t);
  TValue *slots = tvref(t->array);
  uint32_t cap = sj_shape_caps[sj_tab_shape_capcls(t)];
  int colocated = sj_tab_shape_is_colo(t);
  if (resize_hsize) {
    uint32_t i;
    tab_install_hash(g, t, node, resize_hsize);
    for (i = sh->span; i-- > 0; ) {
      uint32_t slot = sh->order[i];
      if (slot != 0xff && !tvisnil(&slots[slot])) {
        TValue key;
        int ok;
        setstrV(L, &key, sh->keys[slot]);
        ok = tab_rehash_insert_str(t, &key, &slots[slot]);
        lj_assertL(ok, "shape rehash overflow");
        UNUSED(ok);
      }
    }
  } else if (node) {
    uint32_t i;
    sj_shape_layout(g, sh, t, node);
    for (i = 0; i <= t->hmask; i++)
      if (!tvisnil(&node[i].val))
        node[i].val = slots[node[i].val.u64];
  } else {
    tab_install_hash(g, t, NULL, 0);
  }
  setmref(t->array, NULL);
  t->nomm = 0;
  if (colocated)
    t->colo = (int8_t)((uint8_t)t->colo | SJ_TAB_COLO_SEP);
  else if (slots)
    lj_mem_freevec(g, slots, cap, TValue);
  sj_check_invalidate_udmt(g, t);
  sj_tab_check_mt2_write(g, t);
}

void sj_tab_unshape(lua_State *L, GCtab *t)
{
  if (sj_tab_is_shaped(t)) {
    uint32_t hbits = sj_shape_hbits(sj_tab_shape(t));
    Node *node = hbits ? lj_mem_newvec_t(L, 1u << hbits, Node,
                                     SJ_PROF_ALLOC_TAB_DATA) : NULL;
    sj_shape_restore(L, t, node, 0);
  }
}

/* Adding a new key after a deletion can recycle a tombstone. Such a
** transition depends on values, so it cannot use the shared shape alone. */
static int sj_shape_has_hole(GCtab *t, uint32_t n)
{
  uint32_t i;
  for (i = 0; i < n; i++)
    if (tvisnil(arrayslot(t, i))) return 1;
  return 0;
}

static int sj_tab_try_promote_empty_to_shape(lua_State *L, GCtab *t, const GCstr *key)
{
  global_State *g = G(L);
  SJShape *root, *next;
  GCtab *mt;
  TValue *slots;
  uint32_t cap = sj_shape_caps[0];
  if (!g->sj_tnew_presize || g->sj_no_shape)
    return 0;
  if (t->hmask != 0 || t->asize != 0 || t->colo != 0 || sj_tab_is_shaped(t))
    return 0;
  if ((t->sj_fb_voted & SJ_TAB_EVER_MT) ||
      (t->sj_fb_slot & SJ_TAB_IS_TPL) ||
      t == tabref(mainthread(g)->env) ||
      (tvistab(&g->registrytv) && t == tabV(&g->registrytv)))
    return 0;
  /* Only promote tracked Lua `{}` sites (raw_slot != 0) that have not disabled shaping. */
  {
    uint32_t raw_slot = t->sj_fb_slot & SJ_TAB_FB_SLOT_MASK;
    if (raw_slot == 0 || g->sj_tnew_fb == NULL)
      return 0;
    {
      SJTNewFB *fb = &g->sj_tnew_fb[raw_slot - 1u];
      if (fb->gen != t->sj_fb_gen || fb->shape_diverge >= 2u || fb->asize_idx != 0)
        return 0;
    }
  }
  mt = tabref(t->metatable);
  if (mt && lj_meta_fastg(g, mt, MM_mode) != NULL)
    return 0;
  root = sj_shape_get_root(g);
  if (!root) return 0;
  next = sj_shape_transition(g, root, (GCstr *)key);
  if (!next) return 0;
  slots = lj_mem_newvec_t(L, cap, TValue, SJ_PROF_ALLOC_TAB_DATA);
  {
    uint32_t i;
    for (i = 0; i < cap; i++) setnilV(&slots[i]);
  }
  setmref(t->array, slots);
  setmref(t->node, &next->nilnode);
  t->sj_freetop_ofs = sj_shape_make_tag(next->id, 0, 0);
  t->sj_str_bloom = next->str_bloom;
  t->nomm = 0;
  lj_gc_objbarriert(L, t, (GCstr *)key);
  sj_tab_shape_vote_fb(g, t, next);
  return 1;
}

TValue *sj_tab_shape_setstr(lua_State *L, GCtab *t, const GCstr *key)
{
  global_State *g = G(L);
  SJShape *sh = sj_tab_shape(t);
  int32_t slot;
  sj_check_invalidate_udmt(g, t);
  sj_check_invalidate_prop_env(g, t, key);
  sj_tab_check_mt2_write(g, t);
  sj_tab_ever_mt_on_str(g, t, key);
  sj_tab_on_str_insert(t, (GCstr *)key);
  slot = sj_shape_find_slot(sh, key);
  if (slot >= 0) {
    t->nomm = 0;
    return &tvref(t->array)[slot];
  }
  if (LJ_UNLIKELY(sh->dict_only || sh->nkeys >= SJ_SHAPE_MAX_KEYS ||
                  sj_shape_has_hole(t, sh->nkeys))) {
    sj_tab_shape_vote_fb(g, t, NULL);
    sj_tab_unshape(L, t);
    return lj_tab_setstr(L, t, key);
  }
  {
    SJShape *next = sj_shape_transition(g, sh, (GCstr *)key);
    uint32_t cur_cls, cur_cap;
    if (LJ_UNLIKELY(!next)) {
      sj_tab_shape_vote_fb(g, t, NULL);
      sj_tab_unshape(L, t);
      return lj_tab_setstr(L, t, key);
    }
    cur_cls = sj_tab_shape_capcls(t);
    cur_cap = sj_shape_caps[cur_cls];
    if (next->nkeys > cur_cap) {
      uint32_t new_cls = sj_shape_cap_to_cls(next->nkeys);
      uint32_t new_cap = sj_shape_caps[new_cls];
      TValue *old_slots = tvref(t->array);
      int was_colo = sj_tab_shape_is_colo(t);
      TValue *new_slots = lj_mem_newvec_t(L, new_cap, TValue, SJ_PROF_ALLOC_TAB_DATA);
      uint32_t i;
      for (i = 0; i < sh->nkeys; i++)
        new_slots[i] = old_slots[i];
      for (; i < new_cap; i++)
        setnilV(&new_slots[i]);
      if (was_colo)
        t->colo = (int8_t)((uint8_t)t->colo | SJ_TAB_COLO_SEP);
      else if (old_slots)
        lj_mem_freevec(g, old_slots, cur_cap, TValue);
      setmref(t->array, new_slots);
      t->sj_freetop_ofs = sj_shape_make_tag(next->id, new_cls, 0);
    } else {
      t->sj_freetop_ofs = (t->sj_freetop_ofs & ~SJ_SHAPE_ID_MASK) | next->id;
    }
    setmref(t->node, &next->nilnode);
    t->sj_str_bloom = next->str_bloom;
    t->nomm = 0;
    lj_gc_objbarriert(L, t, (GCstr *)key);
    sj_tab_shape_vote_fb(g, t, next);
    {
      uint32_t ns = (uint32_t)next->nkeys - 1u;
      TValue *tv = &tvref(t->array)[ns];
      setnilV(tv);
      return tv;
    }
  }
}

/* Non-throwing slab/allocf helpers with mandatory 47-bit GC64 range validation. */
static LJ_AINLINE void *sj_tab_mem_alloc_nothrow(global_State *g, GCSize sz)
{
  void *p;
#ifdef SJ_USE_SLAB
  if (LJ_LIKELY((GCSize)(sz - 1u) < (GCSize)SJ_SLAB_MAX_SIZE))
    return sj_slab_alloc_fast(g, sz);
#endif
  p = g->allocf(g->allocd, NULL, 0, sz);
  if (LJ_UNLIKELY(p != NULL &&
                  (!checkptrGC(p) || !checkptrGC((char *)p + sz - 1u)))) {
    g->allocf(g->allocd, p, sz, 0);
    return NULL;
  }
  return p;
}

static LJ_AINLINE void sj_tab_mem_free_raw_nothrow(global_State *g, void *p,
                                                   GCSize sz)
{
#ifdef SJ_USE_SLAB
  if (LJ_LIKELY((GCSize)(sz - 1u) < (GCSize)SJ_SLAB_MAX_SIZE)) {
    sj_slab_free_raw(g, p, sz);
    return;
  }
#ifdef SJ_VERIFIER
  sj_slab_verify_non_slab_ptr(g, p, (size_t)sz);
#endif
#endif
  g->allocf(g->allocd, p, sz, 0);
}

/* Non-throwing helpers for Tier-2 JIT IR_NEWREF (return NULL ONLY on OOM!). */
int sj_tab_unshape_nothrow(lua_State *L, GCtab *t)
{
  global_State *g = G(L);
  Node *node = NULL;
  uint32_t hbits;
  if (!sj_tab_is_shaped(t)) return 1;
  hbits = sj_shape_hbits(sj_tab_shape(t));
  if (hbits) {
    GCSize nsz = (GCSize)(1u << hbits) * (GCSize)sizeof(Node);
    node = (Node *)sj_tab_mem_alloc_nothrow(g, nsz);
    if (LJ_UNLIKELY(!node)) return 0;
    g->gc.total += nsz;
    sj_prof_on_alloc(L, (size_t)nsz, SJ_PROF_ALLOC_TAB_DATA);
  }
  sj_shape_restore(L, t, node, 0);
  return 1;
}

#if LJ_HASJIT && defined(SJ_USE_SLAB) && LJ_TARGET_X64
static int sj_tab_try_promote_empty_to_shape_nothrow(lua_State *L, GCtab *t, const GCstr *key)
{
  global_State *g = G(L);
  SJShape *root, *next;
  GCtab *mt;
  TValue *slots;
  uint32_t cap = sj_shape_caps[0];
  GCSize ssz = (GCSize)cap * (GCSize)sizeof(TValue);
  if (!g->sj_tnew_presize || g->sj_no_shape)
    return 0;
  if (t->hmask != 0 || t->asize != 0 || t->colo != 0 || sj_tab_is_shaped(t))
    return 0;
  if ((t->sj_fb_voted & SJ_TAB_EVER_MT) ||
      (t->sj_fb_slot & SJ_TAB_IS_TPL) ||
      t == tabref(mainthread(g)->env) ||
      (tvistab(&g->registrytv) && t == tabV(&g->registrytv)))
    return 0;
  {
    uint32_t raw_slot = t->sj_fb_slot & SJ_TAB_FB_SLOT_MASK;
    if (raw_slot == 0 || g->sj_tnew_fb == NULL)
      return 0;
    {
      SJTNewFB *fb = &g->sj_tnew_fb[raw_slot - 1u];
      if (fb->gen != t->sj_fb_gen || fb->shape_diverge >= 2u || fb->asize_idx != 0)
        return 0;
    }
  }
  mt = tabref(t->metatable);
  if (mt && lj_meta_fastg(g, mt, MM_mode) != NULL)
    return 0;
  root = sj_shape_get_root(g);
  if (!root) return 0;
  next = sj_shape_transition(g, root, (GCstr *)key);
  if (!next) return 0;
  slots = (TValue *)sj_tab_mem_alloc_nothrow(g, ssz);
  if (LJ_UNLIKELY(!slots)) return 0;
  g->gc.total += ssz;
  sj_prof_on_alloc(L, (size_t)ssz, SJ_PROF_ALLOC_TAB_DATA);
  {
    uint32_t i;
    for (i = 0; i < cap; i++) setnilV(&slots[i]);
  }
  setmref(t->array, slots);
  setmref(t->node, &next->nilnode);
  t->sj_freetop_ofs = sj_shape_make_tag(next->id, 0, 0);
  t->sj_str_bloom = next->str_bloom;
  t->nomm = 0;
  lj_gc_objbarriert(L, t, (GCstr *)key);
  sj_tab_shape_vote_fb(g, t, next);
  return 1;
}

static TValue *sj_tab_shape_setstr_nothrow(lua_State *L, GCtab *t, const GCstr *key)
{
  global_State *g = G(L);
  SJShape *sh = sj_tab_shape(t);
  int32_t slot;
  sj_check_invalidate_udmt(g, t);
  sj_check_invalidate_prop_env(g, t, key);
  sj_tab_check_mt2_write(g, t);
  sj_tab_ever_mt_on_str(g, t, key);
  sj_tab_on_str_insert(t, (GCstr *)key);
  slot = sj_shape_find_slot(sh, key);
  if (slot >= 0) {
    t->nomm = 0;
    return &tvref(t->array)[slot];
  }
  if (LJ_UNLIKELY(sh->dict_only || sh->nkeys >= SJ_SHAPE_MAX_KEYS ||
                  sj_shape_has_hole(t, sh->nkeys))) {
    sj_tab_shape_vote_fb(g, t, NULL);
    if (!sj_tab_unshape_nothrow(L, t)) return NULL;
    return lj_tab_newkey_str_slow(L, t, (GCstr *)key);
  }
  {
    SJShape *next = sj_shape_transition(g, sh, (GCstr *)key);
    uint32_t cur_cls, cur_cap;
    if (LJ_UNLIKELY(!next)) {
      sj_tab_shape_vote_fb(g, t, NULL);
      if (!sj_tab_unshape_nothrow(L, t)) return NULL;
      return lj_tab_newkey_str_slow(L, t, (GCstr *)key);
    }
    cur_cls = sj_tab_shape_capcls(t);
    cur_cap = sj_shape_caps[cur_cls];
    if (next->nkeys > cur_cap) {
      uint32_t new_cls = sj_shape_cap_to_cls(next->nkeys);
      uint32_t new_cap = sj_shape_caps[new_cls];
      GCSize newsz = (GCSize)new_cap * (GCSize)sizeof(TValue);
      TValue *old_slots = tvref(t->array);
      int was_colo = sj_tab_shape_is_colo(t);
      TValue *new_slots;
      uint32_t i;
      new_slots = (TValue *)sj_tab_mem_alloc_nothrow(g, newsz);
      if (LJ_UNLIKELY(!new_slots)) return NULL;
      g->gc.total += newsz;
      sj_prof_on_alloc(L, (size_t)newsz, SJ_PROF_ALLOC_TAB_DATA);
      for (i = 0; i < sh->nkeys; i++)
        new_slots[i] = old_slots[i];
      for (; i < new_cap; i++)
        setnilV(&new_slots[i]);
      if (was_colo)
        t->colo = (int8_t)((uint8_t)t->colo | SJ_TAB_COLO_SEP);
      else if (old_slots)
        lj_mem_freevec(g, old_slots, cur_cap, TValue);
      setmref(t->array, new_slots);
      t->sj_freetop_ofs = sj_shape_make_tag(next->id, new_cls, 0);
    } else {
      t->sj_freetop_ofs = (t->sj_freetop_ofs & ~SJ_SHAPE_ID_MASK) | next->id;
    }
    setmref(t->node, &next->nilnode);
    t->sj_str_bloom = next->str_bloom;
    t->nomm = 0;
    lj_gc_objbarriert(L, t, (GCstr *)key);
    sj_tab_shape_vote_fb(g, t, next);
    {
      uint32_t ns = (uint32_t)next->nkeys - 1u;
      TValue *tv = &tvref(t->array)[ns];
      setnilV(tv);
      return tv;
    }
  }
}
#endif

/* Adaptive TNEW(0,0) array pre-sizing levels (all colocated <= LJ_MAX_COLOSIZE). */
static const uint8_t sj_tnew_asizes[SJ_TNEW_FB_MAX_AIDX + 1] = {
  0, 2, 4, 8, 16
};

static LJ_AINLINE uint64_t sj_tnew_fb_key(const GCfunc *fn, const BCIns *pc)
{
  return (uint64_t)(uintptr_t)fn * U64x(9e3779b9,7f4a7c15) ^
         (uint64_t)(uintptr_t)pc * U64x(bf58476d,1ce4e5b9);
}

GCtab * LJ_FASTCALL lj_tab_dup_skel(lua_State *L, const SJProtoTpl *ptpl)
{
  global_State *g = G(L);
  GCtab *t;
  Node *node;
  uint32_t i, nchains;
  size_t node_sz;
  int colo_hash;
  if (LJ_UNLIKELY(ptpl->retired)) {
    while (ptpl->retired && ptpl->upgrade_id >= 1u &&
           ptpl->upgrade_id <= g->sj_tpl_count && g->sj_tpl_pool != NULL) {
      ptpl = &g->sj_tpl_pool[ptpl->upgrade_id - 1u];
    }
    if (ptpl->retired && ptpl->upgrade_hbits >= 1u &&
        ptpl->upgrade_hbits <= SJ_SLAB_MAX_HBITS) {
      t = lj_tab_new(L, 0, ptpl->upgrade_hbits);
      if (ptpl->upgrade_hbits < SJ_TNEW_FB_MAX_HBITS) {
        t->sj_fb_slot = (uint16_t)(ptpl->fb_slot & SJ_TAB_FB_SLOT_MASK);
        t->sj_fb_gen = ptpl->fb_gen;
        t->sj_fb_voted = 0;
      }
      return t;
    }
  }
  node_sz = (size_t)ptpl->hsize * sizeof(Node);
  colo_hash = (ptpl->hbits >= 1u && ptpl->hbits <= SJ_TAB_COLO_HASH_MAX);
#ifdef SJ_USE_SLAB
  if (LJ_LIKELY(!g->sj_prof_alloc_on)) {
    if (colo_hash) {
      GCSize totalsz = (GCSize)(sizeof(GCtab) + node_sz);
      t = (GCtab *)sj_slab_alloc_fast(g, totalsz);
      if (LJ_UNLIKELY(t == NULL))
        lj_err_mem(L);
      lj_assertG(checkptrGC(t),
                 "allocated memory address %p outside required range", t);
      node = (Node *)((char *)t + sizeof(GCtab));
      g->gc.total += totalsz;
    } else {
      t = (GCtab *)sj_slab_alloc_fast(g, (GCSize)sizeof(GCtab));
      if (LJ_UNLIKELY(t == NULL))
        lj_err_mem(L);
      lj_assertG(checkptrGC(t),
                 "allocated memory address %p outside required range", t);
      node = (Node *)sj_slab_alloc_fast(g, (GCSize)node_sz);
      if (LJ_UNLIKELY(node == NULL)) {
        sj_slab_free_raw(g, t, (GCSize)sizeof(GCtab));
        lj_err_mem(L);
      }
      g->gc.total += (GCSize)sizeof(GCtab) + (GCSize)node_sz;
    }
    setgcrefr(t->nextgc, g->gc.root);
    setgcref(g->gc.root, obj2gco(t));
    g->gcgen.young_objs++;
    newwhite(g, t);
    t->gct = ~LJ_TTAB;
    t->nomm = ptpl->nomm_safe ? SJ_TAB_NOMM_INIT : 0;
    t->colo = colo_hash ? (int8_t)(SJ_TAB_COLO_HASH | ptpl->hbits) : 0;
    t->sj_fb_slot = ptpl->fb_slot;
    t->sj_fb_gen = ptpl->fb_gen;
    t->sj_fb_voted = 0;
    setmref(t->array, NULL);
    setgcrefnull(t->metatable);
    t->asize = 0;
    setmref(t->node, node);
    t->hmask = (uint32_t)ptpl->hsize - 1u;
    setfreetop(t, node, &node[ptpl->freetop_i]);
    t->sj_str_bloom = ptpl->str_bloom;
  } else
#endif
  {
    if (colo_hash) {
      t = (GCtab *)lj_mem_newgco_t(L, (GCSize)(sizeof(GCtab) + node_sz), SJ_PROF_ALLOC_TAB);
      node = (Node *)((char *)t + sizeof(GCtab));
      t->gct = ~LJ_TTAB;
      t->nomm = ptpl->nomm_safe ? SJ_TAB_NOMM_INIT : 0;
      t->colo = (int8_t)(SJ_TAB_COLO_HASH | ptpl->hbits);
      t->sj_fb_slot = ptpl->fb_slot;
      t->sj_fb_gen = ptpl->fb_gen;
      t->sj_fb_voted = 0;
      setmref(t->array, NULL);
      setgcrefnull(t->metatable);
      t->asize = 0;
      setmref(t->node, node);
      t->hmask = (uint32_t)ptpl->hsize - 1u;
      setfreetop(t, node, &node[ptpl->freetop_i]);
      t->sj_str_bloom = ptpl->str_bloom;
    } else {
      Node *nilnode = &g->nilnode;
      t = lj_mem_newobj_t(L, GCtab, SJ_PROF_ALLOC_TAB);
      t->gct = ~LJ_TTAB;
      t->nomm = ptpl->nomm_safe ? SJ_TAB_NOMM_INIT : 0;
      t->colo = 0;
      t->sj_fb_slot = ptpl->fb_slot;
      t->sj_fb_gen = ptpl->fb_gen;
      t->sj_fb_voted = 0;
      setmref(t->array, NULL);
      setgcrefnull(t->metatable);
      t->asize = 0;
      t->hmask = 0;
      setmref(t->node, nilnode);
      t->sj_freetop_ofs = 0;
      t->sj_str_bloom = 0;
      node = lj_mem_newvec_t(L, ptpl->hsize, Node, SJ_PROF_ALLOC_TAB_DATA);
      setmref(t->node, node);
      t->hmask = (uint32_t)ptpl->hsize - 1u;
      setfreetop(t, node, &node[ptpl->freetop_i]);
      t->sj_str_bloom = ptpl->str_bloom;
    }
  }
  memcpy(node, ptpl->raw_nodes, node_sz);
  nchains = ptpl->nchains;
  for (i = 0; i < nchains; i++)
    setmref(node[ptpl->chain_src[i]].next, &node[ptpl->chain_dst[i]]);
  return t;
}

static LJ_AINLINE void sj_tpl_release_probe(global_State *g, uint32_t pidx)
{
  if (g->sj_tpl_probes != NULL && pidx < SJ_PROTO_TPL_MAX_PROBES) {
    SJTplProbe *pr = &g->sj_tpl_probes[pidx];
    if (pr->tab != NULL) {
      pr->tab = NULL;
      pr->k1_cnt = 0;
      if (g->sj_tpl_active_probes > 0)
        g->sj_tpl_active_probes--;
    }
  }
}

static int sj_tpl_alloc_probe(global_State *g)
{
  uint32_t i;
  uint32_t now = g->sj_tpl_clock;
  if (LJ_UNLIKELY(g->sj_tpl_probes == NULL)) {
    g->sj_tpl_probes = (SJTplProbe *)g->allocf(g->allocd, NULL, 0,
                                               SJ_PROTO_TPL_MAX_PROBES * sizeof(SJTplProbe));
    if (LJ_UNLIKELY(g->sj_tpl_probes == NULL))
      return -1;
    memset(g->sj_tpl_probes, 0, SJ_PROTO_TPL_MAX_PROBES * sizeof(SJTplProbe));
  }
  for (i = 0; i < SJ_PROTO_TPL_MAX_PROBES; i++) {
    SJTplProbe *pr = &g->sj_tpl_probes[i];
    if (pr->tab == NULL)
      return (int)i;
    if ((uint32_t)(now - pr->start_tick) >= SJ_PROTO_TPL_PROBE_TIMEOUT) {
      SJTNewFB *pfb = &g->sj_tnew_fb[pr->slot];
      if (pfb->gen == pr->gen && pfb->probe_idx == (uint8_t)(i + 1u)) {
        if (pfb->tpl_state == 1u || pfb->tpl_state == 2u)
          pfb->tpl_state = 0;
        pfb->probe_idx = 0;
      }
      sj_tpl_release_probe(g, i);
      return (int)i;
    }
  }
  return -1;
}

static void sj_tpl_build(lua_State *L, global_State *g, SJTNewFB *fb,
                         uint32_t fb_slot_idx, GCstr **keys, uint32_t nkeys)
{
  uint32_t hbits = fb->hbits;
  uint32_t hsize = 1u << hbits;
  GCtab *gc_tpl;
  Node *gnode, *raw_nodes;
  uint8_t csrc[SJ_PROTO_TPL_MAX_CHAINS];
  uint8_t cdst[SJ_PROTO_TPL_MAX_CHAINS];
  uint8_t nchains = 0, nomm_safe = 1;
  uint32_t i, idx;
  uint16_t tpl_idx;
  SJProtoTpl *ptpl;
  if (g->sj_tpl_count >= SJ_PROTO_TPL_MAX) {
    fb->tpl_state = 4;
    fb->tpl_id = 0xffffu;
    return;
  }
  if (g->sj_tpl_count >= g->sj_tpl_cap) {
    uint32_t old_cap = g->sj_tpl_cap;
    uint32_t new_cap = old_cap ? (old_cap << 1) : SJ_PROTO_TPL_INIT_CAP;
    SJProtoTpl *new_pool;
    if (new_cap > SJ_PROTO_TPL_MAX)
      new_cap = SJ_PROTO_TPL_MAX;
    new_pool = (SJProtoTpl *)g->allocf(g->allocd, g->sj_tpl_pool,
                                       old_cap * sizeof(SJProtoTpl),
                                       new_cap * sizeof(SJProtoTpl));
    if (new_pool == NULL) {
      fb->tpl_state = 0;
      return;
    }
    memset(new_pool + old_cap, 0, (new_cap - old_cap) * sizeof(SJProtoTpl));
    g->sj_tpl_pool = new_pool;
    g->sj_tpl_cap = (uint16_t)new_cap;
  }
  gc_tpl = lj_tab_new(L, 0, hbits);
  for (i = 0; i < nkeys; i++) {
    GCstr *s = keys[i];
    TValue *tv = lj_tab_setstr(L, gc_tpl, s);
    settabV(L, tv, gc_tpl);
    if (nomm_safe) {
      uint32_t mm;
      for (mm = 0; mm <= MM_FAST; mm++) {
        if (mmname_str(g, mm) == s) {
          nomm_safe = 0;
          break;
        }
      }
    }
  }
  if (gc_tpl->asize != 0 || gc_tpl->hmask != hsize - 1u) {
    fb->tpl_state = 4;
    fb->tpl_id = 0xffffu;
    return;
  }
  gnode = noderef(gc_tpl->node);
  for (i = 0; i < hsize; i++) {
    Node *nx = nextnode(&gnode[i]);
    if (nx != NULL) {
      if (nchains >= SJ_PROTO_TPL_MAX_CHAINS) {
        fb->tpl_state = 4;
        fb->tpl_id = 0xffffu;
        return;
      }
      csrc[nchains] = (uint8_t)i;
      cdst[nchains] = (uint8_t)(nx - gnode);
      nchains++;
    }
  }
  raw_nodes = (Node *)g->allocf(g->allocd, NULL, 0, (size_t)hsize * sizeof(Node));
  if (raw_nodes == NULL) {
    fb->tpl_state = 0;
    return;
  }
  memcpy(raw_nodes, gnode, (size_t)hsize * sizeof(Node));
  for (i = 0; i < hsize; i++) {
    setnilV(&raw_nodes[i].val);
    setmref(raw_nodes[i].next, NULL);
  }
  idx = g->sj_tpl_count;
  tpl_idx = (uint16_t)(idx + 1u);
  ptpl = &g->sj_tpl_pool[idx];
  ptpl->gc_tpl = gc_tpl;
  ptpl->raw_nodes = raw_nodes;
  ptpl->hsize = (uint16_t)hsize;
  ptpl->freetop_i = (uint16_t)(getfreetop(gc_tpl, gnode) - gnode);
  ptpl->str_bloom = gc_tpl->sj_str_bloom;
  ptpl->hbits = (uint8_t)hbits;
#ifdef SJ_USE_SLAB
  {
    size_t bsz = (size_t)hsize * sizeof(Node);
    if (hbits <= SJ_TAB_COLO_HASH_MAX) bsz += sizeof(GCtab);
    ptpl->slab_cls = sj_slab_sz2cls[sj_slab_size_idx(bsz)];
  }
#else
  ptpl->slab_cls = 0;
#endif
  ptpl->nchains = nchains;
  ptpl->nomm_safe = nomm_safe;
  ptpl->fb_gen = fb->gen;
  ptpl->retired = 0;
  ptpl->upgrade_id = 0;
  ptpl->upgrade_hbits = 0;
  ptpl->pad_ = 0;
  {
    uint16_t fbs = (uint16_t)(fb_slot_idx + 1u);
    for (i = 0; i < hsize; i++) {
      if (tvisstr(&raw_nodes[i].key) &&
          !(strV(&raw_nodes[i].key)->hashalg & SJ_STR_IN_OOP_INST)) {
        fbs |= (uint16_t)SJ_TAB_UNMARKED_OOP;
        break;
      }
    }
    ptpl->fb_slot = fbs;
  }
  if (nchains > 0) {
    memcpy(ptpl->chain_src, csrc, nchains);
    memcpy(ptpl->chain_dst, cdst, nchains);
  }
  gc_tpl->sj_fb_slot = (uint16_t)(SJ_TAB_IS_TPL | tpl_idx);
  g->sj_tpl_count = (uint16_t)(idx + 1u);
  /* R31A-P2: Link retired predecessor skeleton to this upgraded replacement. */
  if (fb->tpl_id >= 1u && fb->tpl_id <= idx && g->sj_tpl_pool != NULL) {
    SJProtoTpl *old_tpl = &g->sj_tpl_pool[fb->tpl_id - 1u];
    old_tpl->upgrade_id = tpl_idx;
    old_tpl->upgrade_hbits = (uint8_t)hbits;
  }
  fb->tpl_id = tpl_idx;
  fb->tpl_state = 3;
}

GCtab *lj_tab_new_fb_jit(lua_State *L, GCfunc *fn, const BCIns *pc)
{
  global_State *g = G(L);
  SJTNewFB *fb;
  uint64_t key, tag;
  uint32_t slot, hbits, pcoffs = 0u;
  uint32_t initial_hbits = pc ? bc_d(pc[-1]) >> 11 : 0;
  GCtab *t;
  if (!g->sj_tnew_presize || initial_hbits > SJ_SHAPE_MAX_HBITS)
    return lj_tab_new_ctor(L, 0, initial_hbits);
  if (LJ_LIKELY(fn != NULL && isluafunc(fn)))
    pcoffs = (uint32_t)(pc - proto_bc(funcproto(fn)));
  if (LJ_LIKELY(fn != NULL && fn->l.sj_tnew_slot != 0 &&
                pcoffs > 0u && pcoffs <= 0xffffu &&
                fn->l.sj_tnew_pcoffs == (uint16_t)pcoffs)) {
    if (fn->l.sj_tnew_slot & SJ_FUNC_TNEW_SHAPE_BIT) {
      uint32_t fbs = (uint32_t)(fn->l.sj_tnew_slot & SJ_FUNC_TNEW_SLOT_MASK) - 1u;
      if (!g->sj_no_shape && g->sj_tnew_fb != NULL && fbs < SJ_TNEW_FB_SLOTS) {
        SJTNewFB *sfb = &g->sj_tnew_fb[fbs];
        if (sfb->asize_idx == 0 && sfb->shape_votes >= 4u) {
          t = sj_tab_new_shaped(L, sfb->shape_cap_cls, initial_hbits);
          t->sj_fb_slot = (uint16_t)((t->sj_fb_slot & ~SJ_TAB_FB_SLOT_MASK) |
                                     ((fbs + 1u) & SJ_TAB_FB_SLOT_MASK));
          t->sj_fb_gen = sfb->gen;
          return t;
        }
      }
      fn->l.sj_tnew_slot = 0;
    } else if (!g->sj_tnew_tpl_disabled && g->sj_tpl_pool != NULL) {
      SJProtoTpl *ptpl = &g->sj_tpl_pool[fn->l.sj_tnew_slot - 1u];
      if (LJ_LIKELY(!ptpl->retired)) {
        g->sj_tpl_clock++;
        return lj_tab_dup_skel(L, ptpl);
      }
      fn->l.sj_tnew_slot = 0;
    }
  }
  if (LJ_UNLIKELY(g->sj_tnew_fb == NULL)) {
    g->sj_tnew_fb = (SJTNewFB *)g->allocf(g->allocd, NULL, 0,
                                          SJ_TNEW_FB_SLOTS * sizeof(SJTNewFB));
    if (LJ_UNLIKELY(g->sj_tnew_fb == NULL))
      return lj_tab_new(L, 0, initial_hbits);
    memset(g->sj_tnew_fb, 0, SJ_TNEW_FB_SLOTS * sizeof(SJTNewFB));
  }
  g->sj_tpl_clock++;
  key = sj_tnew_fb_key(fn, pc);
  tag = key ? key : 1ULL;
  slot = (uint32_t)((key ^ (key >> 32)) & SJ_TNEW_FB_MASK);
  fb = &g->sj_tnew_fb[slot];
  if (LJ_UNLIKELY(fb->tag != tag)) {
    uint32_t base = slot & ~3u, w, best_slot = slot, best_score = ~0u;
    for (w = 0; w < 4u; w++) {
      uint32_t cand = base + w;
      SJTNewFB *cfb = &g->sj_tnew_fb[cand];
      uint32_t score;
      if (cfb->tag == tag) {
        slot = cand;
        fb = cfb;
        break;
      }
      score = (cfb->tag == 0) ? 0u :
              ((cfb->shape_votes >= 4u || cfb->tpl_state == 3u) ? 0x10000u : 0x100u) +
              (uint32_t)cfb->shape_votes + (uint32_t)cfb->alloc_cnt;
      if (score < best_score) {
        best_score = score;
        best_slot = cand;
      }
    }
    if (fb->tag != tag) {
      slot = best_slot;
      fb = &g->sj_tnew_fb[slot];
    }
  }
  if (LJ_UNLIKELY(fb->tag != tag)) {
    if (fb->probe_idx != 0 && g->sj_tpl_probes != NULL) {
      uint32_t pidx = (uint32_t)fb->probe_idx - 1u;
      if (pidx < SJ_PROTO_TPL_MAX_PROBES) {
        SJTplProbe *pr = &g->sj_tpl_probes[pidx];
        if (pr->tab != NULL && pr->slot == slot && pr->gen == fb->gen)
          sj_tpl_release_probe(g, pidx);
      }
    }
    fb->tag = tag;
    fb->tpl_id = 0;
    fb->hbits = 0;
    fb->asize_idx = 0;
    fb->probe_idx = 0;
    fb->a_votes = 0;
    fb->gen++;
    fb->decay_cnt = 0;
    fb->tpl_state = 0;
    fb->alloc_cnt = 0;
    memset(fb->h_lvl_votes, 0, sizeof(fb->h_lvl_votes));
    fb->shape_cap_cls = 0;
    fb->shape_votes = 0;
    fb->shape_diverge = 0;
    fb->shape_cap_votes = 0;
    if (initial_hbits) {
      fb->hbits = (uint8_t)initial_hbits;
      fb->shape_cap_cls = (uint8_t)sj_shape_cap_to_cls(1u << initial_hbits);
    }
  } else {
    if (!g->sj_no_shape && fb->asize_idx == 0 && fb->shape_votes >= 4u) {
      if (fn != NULL && pcoffs > 0u && pcoffs <= 0xffffu && fn->l.sj_tnew_slot == 0) {
        fn->l.sj_tnew_slot = (uint16_t)(SJ_FUNC_TNEW_SHAPE_BIT | (slot + 1u));
        fn->l.sj_tnew_pcoffs = (uint16_t)pcoffs;
      }
      t = sj_tab_new_shaped(L, fb->shape_cap_cls, initial_hbits);
      t->sj_fb_slot = (uint16_t)((t->sj_fb_slot & ~SJ_TAB_FB_SLOT_MASK) |
                                 ((slot + 1u) & SJ_TAB_FB_SLOT_MASK));
      t->sj_fb_gen = fb->gen;
      return t;
    }
    if (LJ_LIKELY(fb->tpl_state == 3u) && !g->sj_tnew_tpl_disabled && fb->tpl_id >= 1u) {
      if (fn != NULL && pcoffs > 0u && pcoffs <= 0xffffu && fn->l.sj_tnew_slot == 0) {
        fn->l.sj_tnew_slot = fb->tpl_id;
        fn->l.sj_tnew_pcoffs = (uint16_t)pcoffs;
      }
      return lj_tab_dup_skel(L, &g->sj_tpl_pool[fb->tpl_id - 1u]);
    }
    if (LJ_UNLIKELY(++fb->decay_cnt >= 32u)) {
      uint32_t lv;
      fb->decay_cnt = 0;
      for (lv = fb->hbits; lv < SJ_TNEW_FB_MAX_HBITS; lv++) {
        fb->h_lvl_votes[lv] >>= 1;
      }
      fb->a_votes >>= 1;
      if (fb->shape_votes < 4u)
        fb->shape_votes >>= 1;
    }
    if (fb->alloc_cnt < 255u)
      fb->alloc_cnt++;
    if (!g->sj_tnew_tpl_disabled) {
      if (LJ_UNLIKELY(fb->tpl_state == 1u)) {
        uint32_t pidx = (uint32_t)fb->probe_idx - 1u;
        if (fb->probe_idx >= 1u && pidx < SJ_PROTO_TPL_MAX_PROBES &&
            g->sj_tpl_probes != NULL &&
            g->sj_tpl_probes[pidx].tab != NULL &&
            g->sj_tpl_probes[pidx].slot == slot &&
            g->sj_tpl_probes[pidx].gen == fb->gen) {
          SJTplProbe *pr = &g->sj_tpl_probes[pidx];
          GCtab *t1 = pr->tab;
          if (fb->asize_idx != 0 || t1->asize != 0 ||
              t1->hmask > (1u << SJ_SLAB_MAX_HBITS) - 1u) {
            fb->tpl_state = 4;
            fb->tpl_id = 0xffffu;
            fb->probe_idx = 0;
            sj_tpl_release_probe(g, pidx);
          } else if (fb->hbits < 1u || fb->hbits > SJ_SLAB_MAX_HBITS ||
                     t1->hmask != (1u << fb->hbits) - 1u) {
            fb->tpl_state = 0;
            fb->probe_idx = 0;
            sj_tpl_release_probe(g, pidx);
          } else {
            Node *node = noderef(t1->node);
            uint32_t i, hmask = t1->hmask, cnt = 0;
            int bad = 0;
            for (i = 0; i <= hmask; i++) {
              if (!tvisnil(&node[i].val)) {
                if (!tvisstr(&node[i].key) || cnt >= SJ_PROTO_TPL_MAX_KEYS) {
                  bad = 1;
                  break;
                }
                pr->k1[cnt++] = strV(&node[i].key);
              }
            }
            if (bad || cnt < 1u) {
              fb->tpl_state = 4;
              fb->tpl_id = 0xffffu;
              fb->probe_idx = 0;
              sj_tpl_release_probe(g, pidx);
            } else {
              pr->k1_cnt = (uint8_t)cnt;
              t = lj_tab_new_reserved(L, fb->hbits);
              if (fb->hbits < SJ_TNEW_FB_MAX_HBITS || fb->asize_idx < SJ_TNEW_FB_MAX_AIDX) {
                t->sj_fb_slot = (uint16_t)(slot + 1u);
                t->sj_fb_gen = fb->gen;
                t->sj_fb_voted = 0;
              }
              pr->tab = t;
              pr->start_tick = g->sj_tpl_clock;
              fb->tpl_state = 2;
              return t;
            }
          }
        } else {
          fb->tpl_state = 0;
          fb->probe_idx = 0;
        }
      } else if (LJ_UNLIKELY(fb->tpl_state == 2u)) {
        uint32_t pidx = (uint32_t)fb->probe_idx - 1u;
        if (fb->probe_idx >= 1u && pidx < SJ_PROTO_TPL_MAX_PROBES &&
            g->sj_tpl_probes != NULL &&
            g->sj_tpl_probes[pidx].tab != NULL &&
            g->sj_tpl_probes[pidx].slot == slot &&
            g->sj_tpl_probes[pidx].gen == fb->gen) {
          SJTplProbe *pr = &g->sj_tpl_probes[pidx];
          GCtab *t2 = pr->tab;
          if (fb->asize_idx != 0 || t2->asize != 0 ||
              t2->hmask > (1u << SJ_SLAB_MAX_HBITS) - 1u) {
            fb->tpl_state = 4;
            fb->tpl_id = 0xffffu;
            fb->probe_idx = 0;
            sj_tpl_release_probe(g, pidx);
          } else if (fb->hbits < 1u || fb->hbits > SJ_SLAB_MAX_HBITS ||
                     t2->hmask != (1u << fb->hbits) - 1u) {
            fb->tpl_state = 0;
            fb->probe_idx = 0;
            sj_tpl_release_probe(g, pidx);
          } else {
            Node *node = noderef(t2->node);
            uint32_t i, hmask = t2->hmask, ncommon = 0;
            int bad = 0;
            GCstr *k_common[SJ_PROTO_TPL_MAX_KEYS];
            for (i = 0; i <= hmask; i++) {
              if (!tvisnil(&node[i].val) && !tvisstr(&node[i].key)) {
                bad = 1;
                break;
              }
            }
            if (!bad) {
              for (i = 0; i < pr->k1_cnt; i++) {
                cTValue *tv = lj_tab_getstr(t2, pr->k1[i]);
                if (tv != NULL && !tvisnil(tv))
                  k_common[ncommon++] = pr->k1[i];
              }
            }
            if (!bad && ncommon >= 1u && ncommon <= (1u << fb->hbits)) {
              sj_tpl_build(L, g, fb, slot, k_common, ncommon);
              fb->probe_idx = 0;
              sj_tpl_release_probe(g, pidx);
              if (fb->tpl_state == 3u && fb->tpl_id >= 1u) {
                if (fn != NULL && pcoffs > 0u && pcoffs <= 0xffffu && fn->l.sj_tnew_slot == 0) {
                  fn->l.sj_tnew_slot = fb->tpl_id;
                  fn->l.sj_tnew_pcoffs = (uint16_t)pcoffs;
                }
                return lj_tab_dup_skel(L, &g->sj_tpl_pool[fb->tpl_id - 1u]);
              }
            } else {
              fb->tpl_state = 4;
              fb->tpl_id = 0xffffu;
              fb->probe_idx = 0;
              sj_tpl_release_probe(g, pidx);
            }
          }
        } else {
          fb->tpl_state = 0;
          fb->probe_idx = 0;
        }
      } else if (fb->tpl_state == 0u && fb->asize_idx == 0u &&
                 fb->shape_diverge < 2u && !initial_hbits &&
                 fb->hbits >= 1u && fb->hbits <= SJ_SLAB_MAX_HBITS &&
                 fb->alloc_cnt >= 4u &&
                 g->sj_tpl_count < SJ_PROTO_TPL_MAX) {
        int pidx = sj_tpl_alloc_probe(g);
        if (pidx >= 0) {
          SJTplProbe *pr = &g->sj_tpl_probes[pidx];
          t = lj_tab_new_reserved(L, fb->hbits);
          if (fb->hbits < SJ_TNEW_FB_MAX_HBITS || fb->asize_idx < SJ_TNEW_FB_MAX_AIDX) {
            t->sj_fb_slot = (uint16_t)(slot + 1u);
            t->sj_fb_gen = fb->gen;
            t->sj_fb_voted = 0;
          }
          pr->tab = t;
          pr->start_tick = g->sj_tpl_clock;
          pr->slot = (uint16_t)slot;
          pr->gen = fb->gen;
          pr->k1_cnt = 0;
          g->sj_tpl_active_probes++;
          fb->probe_idx = (uint8_t)(pidx + 1u);
          fb->tpl_state = 1;
          return t;
        }
      }
    }
  }
  if (!g->sj_no_shape && fb->asize_idx == 0 && fb->shape_diverge < 2u && initial_hbits) {
    /* R34A: Seeded record literal BC_TNEW(0, hbits=1..4) learning as shaped table. */
    t = sj_tab_new_shaped(L, fb->shape_cap_cls, initial_hbits);
    t->sj_fb_slot = (uint16_t)((t->sj_fb_slot & ~SJ_TAB_FB_SLOT_MASK) |
                               ((slot + 1u) & SJ_TAB_FB_SLOT_MASK));
    t->sj_fb_gen = fb->gen;
    return t;
  }
  if (initial_hbits) return lj_tab_new_ctor(L, 0, initial_hbits);
  hbits = fb->hbits;
  t = lj_tab_new_reserved(L, hbits);
  if (hbits < SJ_TNEW_FB_MAX_HBITS || fb->asize_idx < SJ_TNEW_FB_MAX_AIDX) {
    t->sj_fb_slot = (uint16_t)(slot + 1u);
    t->sj_fb_gen = fb->gen;
    t->sj_fb_voted = 0;
  }
  return t;
}

GCtab *lj_tab_new_fb(lua_State *L, const BCIns *pc)
{
  return lj_tab_new_fb_jit(L, curr_func(L), pc);
}

#if LJ_HASJIT
GCtab *lj_tab_tnew_fb_hint(global_State *g, GCfunc *fn, const BCIns *pc,
                           uint32_t *asize, uint32_t *hbits)
{
  uint64_t key = sj_tnew_fb_key(fn, pc);
  uint64_t tag = key ? key : 1ULL;
  uint32_t slot = (uint32_t)((key ^ (key >> 32)) & SJ_TNEW_FB_MASK);
  const SJTNewFB *fb = &g->sj_tnew_fb[slot];
  if (LJ_UNLIKELY(fb->tag != tag)) {
    uint32_t base = slot & ~3u, w;
    for (w = 0; w < 4u; w++) {
      if (g->sj_tnew_fb[base + w].tag == tag) {
        slot = base + w;
        fb = &g->sj_tnew_fb[slot];
        break;
      }
    }
  }
  if (fb->tag == tag) {
    if (!g->sj_no_shape && fb->asize_idx == 0 && fb->shape_votes >= 4u) {
      *asize = 0;
      *hbits = 0x80000000u | (uint32_t)fb->shape_cap_cls;
      return NULL;
    }
    if (fb->tpl_state == 3u && !g->sj_tnew_tpl_disabled &&
        fb->tpl_id >= 1u && g->sj_tpl_pool != NULL)
      return g->sj_tpl_pool[fb->tpl_id - 1u].gc_tpl;
    *asize = sj_tnew_asizes[fb->asize_idx];
    *hbits = fb->hbits;
  }
  return NULL;
}
#endif
#elif defined(STARVEJIT)
GCtab *lj_tab_new_fb_jit(lua_State *L, GCfunc *fn, const BCIns *pc)
{
  UNUSED(fn); UNUSED(pc);
  return lj_tab_new(L, 0, 0);
}
#endif

/* The API of this function conforms to lua_createtable(). */
GCtab *lj_tab_new_ah(lua_State *L, uint32_t a, uint32_t h)
{
  GCtab *t = lj_tab_new(L, a ? a+1 : 0, hsize2hbits(h));
#if defined(STARVEJIT) && LJ_GC64
  if (h == 1) t->sj_freetop_ofs = 0;
#endif
  return t;
}

#ifdef STARVEJIT
/* Build Lua 5.1 implicit 'arg' table ({ [1..n], n = n }) into BASE[numparams]. */
void LJ_FASTCALL lj_tab_new_arg(lua_State *L)
{
  TValue *base = L->base;
  TValue *frame = base - 1;
  GCfunc *fn = frame_func(frame);
  GCproto *pt = funcproto(fn);
  ptrdiff_t ftsz = frame_ftsz(frame);
  TValue *vframe = (TValue *)((char *)base - (ftsz & ~(ptrdiff_t)FRAME_TYPEP));
  TValue *vstart = vframe + pt->numparams;
  TValue *vend = base - (1 + LJ_FR2);
  int32_t nvararg = (vend > vstart) ? (int32_t)(vend - vstart) : 0;
  ptrdiff_t base_off = savestack(L, base);
  ptrdiff_t vstart_off = savestack(L, vstart);
  GCtab *t;
  GCstr *nkey;
  int32_t i;

  /* Ensure GC sees only initialized fixed params in current frame. */
  L->top = base + pt->numparams;
  lj_gc_check(L);
  t = lj_tab_new(L, nvararg > 0 ? (uint32_t)(nvararg + 1) : 0u, 1);
  /* Anchor table on stack during population. */
  base = restorestack(L, base_off);
  L->top = base + pt->numparams;
  settabV(L, L->top++, t);

  for (i = 0; i < nvararg; i++) {
    TValue *src = restorestack(L, vstart_off) + i;
    if (!tvisnil(src)) {
      TValue *dst = lj_tab_setint(L, t, i + 1);
      copyTV(L, dst, src);
      lj_gc_barriert(L, t, dst);
    }
  }
  nkey = lj_str_newlit(L, "n");
  {
    TValue *dst = lj_tab_setstr(L, t, nkey);
    setnumV(dst, (lua_Number)nvararg);
    lj_gc_objbarriert(L, t, nkey);
  }
  base = restorestack(L, base_off);
  settabV(L, base + pt->numparams, t);
  L->base = base;
  L->top = base + pt->framesize;
}
#endif

#if LJ_HASJIT
GCtab * LJ_FASTCALL lj_tab_new1(lua_State *L, uint32_t ahsize)
{
#ifdef STARVEJIT
  return lj_tab_new_ctor(L, ahsize & 0xffffff, ahsize >> 24);
#else
  return lj_tab_new(L, ahsize & 0xffffff, ahsize >> 24);
#endif
}

#if defined(SJ_USE_SLAB) && LJ_GC64 && LJ_TARGET_X64
/* Non-throwing slow path for JIT slab IR_TNEW (hbits == 0 && asize <= 16,
** OR asize == 0 && hbits in 1..SJ_TNEW_FB_MAX_HBITS).
** Returns NULL on OOM so JIT mcode exits cleanly to the interpreter.
*/
GCtab * LJ_FASTCALL lj_tab_new1_slab_slow(lua_State *L, uint32_t ahsize)
{
  global_State *g = G(L);
  uint32_t asize = ahsize & 0xffffffu;
  uint32_t hbits = ahsize >> 24;
  if (asize == 0 && hbits >= 1u && hbits <= SJ_TAB_COLO_HASH_MAX) {
    uint32_t hsize = 1u << hbits;
    GCSize totalsz = (GCSize)sizetabcolohash(hbits);
    GCtab *t = (GCtab *)sj_slab_alloc_nothrow(g, totalsz);
    Node *node;
    if (LJ_UNLIKELY(t == NULL))
      return NULL;
    lj_assertG(checkptrGC(t),
               "allocated memory address %p outside required range", t);
    g->gc.total += totalsz;
    setgcrefr(t->nextgc, g->gc.root);
    setgcref(g->gc.root, obj2gco(t));
    g->gcgen.young_objs++;
    newwhite(g, t);
    t->gct = ~LJ_TTAB;
    t->nomm = SJ_TAB_NOMM_INIT;
    t->colo = (int8_t)(SJ_TAB_COLO_HASH | hbits);
    t->sj_fb_slot = 0;
    t->sj_fb_gen = 0;
    t->sj_fb_voted = 0;
    setmref(t->array, NULL);
    setgcrefnull(t->metatable);
    t->asize = 0;
    t->hmask = hsize - 1u;
    node = (Node *)((char *)t + sizeof(GCtab));
    setmref(t->node, node);
    setfreetop(t, node, &node[hsize]);
    t->sj_str_bloom = 0;
    clearhpart(t);
    sj_prof_on_alloc(L, (size_t)totalsz, SJ_PROF_ALLOC_TAB);
    return t;
  }
  {
  GCSize tsz = asize > 0 ? sizetabcolo(asize) : (GCSize)sizeof(GCtab);
  GCtab *t = (GCtab *)sj_slab_alloc_nothrow(g, tsz);
  Node *nilnode;
  if (LJ_UNLIKELY(t == NULL))
    return NULL;
  lj_assertG(checkptrGC(t),
             "allocated memory address %p outside required range", t);
  if (hbits > 0) {
    uint32_t hsize = 1u << hbits;
    GCSize nsz = (GCSize)hsize * (GCSize)sizeof(Node);
    Node *node = (Node *)sj_slab_alloc_nothrow(g, nsz);
    if (LJ_UNLIKELY(node == NULL)) {
      sj_slab_free_raw(g, t, tsz);
      return NULL;
    }
    g->gc.total += tsz + nsz;
    setgcrefr(t->nextgc, g->gc.root);
    setgcref(g->gc.root, obj2gco(t));
    g->gcgen.young_objs++;
    newwhite(g, t);
    t->gct = ~LJ_TTAB;
    t->nomm = SJ_TAB_NOMM_INIT;
    t->colo = (int8_t)asize;
    t->sj_fb_slot = 0;
    t->sj_fb_gen = 0;
    t->sj_fb_voted = 0;
    setmref(t->array, asize > 0 ? (TValue *)((char *)t + sizeof(GCtab)) : NULL);
    setgcrefnull(t->metatable);
    t->asize = asize;
    t->hmask = hsize - 1u;
    setmref(t->node, node);
    setfreetop(t, node, &node[hsize]);
    t->sj_str_bloom = 0;
    if (asize > 0) clearapart(t);
    clearhpart(t);
    sj_prof_on_alloc(L, (size_t)(tsz + nsz), SJ_PROF_ALLOC_TAB);
    return t;
  }
  g->gc.total += tsz;
  setgcrefr(t->nextgc, g->gc.root);
  setgcref(g->gc.root, obj2gco(t));
  g->gcgen.young_objs++;
  newwhite(g, t);
  t->gct = ~LJ_TTAB;
  t->nomm = SJ_TAB_NOMM_INIT;
  t->colo = (int8_t)asize;
  t->sj_fb_slot = 0;
  t->sj_fb_gen = 0;
  t->sj_fb_voted = 0;
  setmref(t->array, asize > 0 ? (TValue *)((char *)t + sizeof(GCtab)) : NULL);
  setgcrefnull(t->metatable);
  t->asize = asize;
  t->hmask = 0;
  nilnode = &g->nilnode;
  setmref(t->node, nilnode);
  t->sj_freetop_ofs = 0;
  t->sj_str_bloom = 0;
  if (asize > 0)
    clearapart(t);
  sj_prof_on_alloc(L, (size_t)tsz, SJ_PROF_ALLOC_TAB);
  return t;
  }
}

/* Non-throwing slow path for JIT slab IR_TDUP (small array-only or hash-only
** templates fitting in slab classes). Returns NULL on OOM for clean side exit.
*/
GCtab * LJ_FASTCALL lj_tab_dup_slab_slow(lua_State *L, const GCtab *kt)
{
  global_State *g = G(L);
  uint32_t asize = kt->asize;
  uint32_t hmask = kt->hmask;
  GCSize tsz = asize > 0 ? sizetabcolo(asize) : (GCSize)sizeof(GCtab);
  GCtab *t;
  lj_assertL((asize <= LJ_MAX_COLOSIZE && hmask == 0) ||
             (asize == 0 && hmask > 0 && hmask <= ((1u << SJ_SLAB_MAX_HBITS) - 1u)),
             "bad lj_tab_dup_slab_slow template");
  if (hmask > 0) {
    uint32_t hsize = hmask + 1u;
    uint32_t hbits = lj_fls(hmask) + 1u;
    GCSize nsz = (GCSize)hsize * (GCSize)sizeof(Node);
    int colo_hash = (hbits <= SJ_TAB_COLO_HASH_MAX);
    Node *node, *knode;
    ptrdiff_t d;
    uint32_t i;
    if (colo_hash) {
      GCSize totalsz = (GCSize)sizeof(GCtab) + nsz;
      t = (GCtab *)sj_slab_alloc_nothrow(g, totalsz);
      if (LJ_UNLIKELY(t == NULL))
        return NULL;
      lj_assertG(checkptrGC(t),
                 "allocated memory address %p outside required range", t);
      node = (Node *)((char *)t + sizeof(GCtab));
      g->gc.total += totalsz;
    } else {
      t = (GCtab *)sj_slab_alloc_nothrow(g, tsz);
      if (LJ_UNLIKELY(t == NULL))
        return NULL;
      lj_assertG(checkptrGC(t),
                 "allocated memory address %p outside required range", t);
      node = (Node *)sj_slab_alloc_nothrow(g, nsz);
      if (LJ_UNLIKELY(node == NULL)) {
        sj_slab_free_raw(g, t, tsz);
        return NULL;
      }
      g->gc.total += tsz + nsz;
    }
    setgcrefr(t->nextgc, g->gc.root);
    setgcref(g->gc.root, obj2gco(t));
    g->gcgen.young_objs++;
    newwhite(g, t);
    t->gct = ~LJ_TTAB;
    t->nomm = 0;
    t->colo = colo_hash ? (int8_t)(SJ_TAB_COLO_HASH | hbits) : 0;
    t->sj_fb_slot = kt->sj_fb_slot;
    t->sj_fb_gen = 0;
    t->sj_fb_voted = 0;
    setmref(t->array, NULL);
    setgcrefnull(t->metatable);
    t->asize = 0;
    t->hmask = hmask;
    setmref(t->node, node);
    knode = noderef(kt->node);
    d = (char *)node - (char *)knode;
    t->sj_freetop_ofs = kt->sj_freetop_ofs;
    t->sj_str_bloom = kt->sj_str_bloom;
    if (kt->sj_fb_slot & SJ_TAB_UNMARKED_OOP)
      t->sj_fb_slot |= (uint16_t)SJ_TAB_UNMARKED_OOP;
    for (i = 0; i <= hmask; i++) {
      Node *kn = &knode[i];
      Node *n = &node[i];
      Node *next = nextnode(kn);
      n->val = kn->val;
      n->key = kn->key;
      if (tvistab(&n->val)) setnilV(&n->val);
      setmref(n->next, next == NULL ? next : (Node *)((char *)next + d));
    }
    sj_prof_on_alloc(L, (size_t)(sizeof(GCtab) + nsz), SJ_PROF_ALLOC_TAB);
    return t;
  } else {
    Node *nilnode = &g->nilnode;
    t = (GCtab *)sj_slab_alloc_nothrow(g, tsz);
    if (LJ_UNLIKELY(t == NULL))
      return NULL;
    lj_assertG(checkptrGC(t),
               "allocated memory address %p outside required range", t);
    g->gc.total += tsz;
    setgcrefr(t->nextgc, g->gc.root);
    setgcref(g->gc.root, obj2gco(t));
    g->gcgen.young_objs++;
    newwhite(g, t);
    t->gct = ~LJ_TTAB;
    t->nomm = SJ_TAB_NOMM_INIT;
    t->colo = (int8_t)asize;
    t->sj_fb_slot = 0;
    t->sj_fb_gen = 0;
    t->sj_fb_voted = 0;
    setmref(t->array, asize > 0 ? (TValue *)((char *)t + sizeof(GCtab)) : NULL);
    setgcrefnull(t->metatable);
    t->asize = asize;
    t->hmask = 0;
    setmref(t->node, nilnode);
    t->sj_freetop_ofs = 0;
    t->sj_str_bloom = 0;
    if (asize > 0) {
      TValue *array = tvref(t->array);
      TValue *karray = tvref(kt->array);
      uint32_t i;
      for (i = 0; i < asize; i++)
        copyTV(L, &array[i], &karray[i]);
    }
    sj_prof_on_alloc(L, (size_t)tsz, SJ_PROF_ALLOC_TAB);
    return t;
  }
}
#endif
#endif

/* Duplicate a table. */
GCtab * LJ_FASTCALL lj_tab_dup(lua_State *L, const GCtab *kt)
{
  GCtab *t;
  uint32_t asize, hmask;
#if defined(STARVEJIT) && LJ_GC64
  if (LJ_UNLIKELY(kt->sj_fb_slot & SJ_TAB_IS_TPL)) {
    global_State *g = G(L);
    uint32_t tidx = (uint32_t)(kt->sj_fb_slot & SJ_TAB_FB_SLOT_MASK);
    lj_assertL(tidx >= 1u && tidx <= g->sj_tpl_count && g->sj_tpl_pool != NULL,
               "bad proto-table template index %u", tidx);
    return lj_tab_dup_skel(L, &g->sj_tpl_pool[tidx - 1u]);
  }
#endif
  t = newtab(L, kt->asize, kt->hmask > 0 ? lj_fls(kt->hmask)+1 : 0);
  lj_assertL(kt->asize == t->asize && kt->hmask == t->hmask,
	     "mismatched size of table and template");
  t->nomm = 0;  /* Keys with metamethod names may be present. */
  asize = kt->asize;
  if (asize > 0) {
    TValue *array = tvref(t->array);
    TValue *karray = tvref(kt->array);
    if (asize < 64) {  /* An inlined loop beats memcpy for < 512 bytes. */
      uint32_t i;
      for (i = 0; i < asize; i++)
	copyTV(L, &array[i], &karray[i]);
    } else {
      memcpy(array, karray, asize*sizeof(TValue));
    }
  }
  hmask = kt->hmask;
  if (hmask > 0) {
    uint32_t i;
    Node *node = noderef(t->node);
    Node *knode = noderef(kt->node);
    ptrdiff_t d = (char *)node - (char *)knode;
#if defined(STARVEJIT) && LJ_GC64
    t->sj_freetop_ofs = kt->sj_freetop_ofs;
    t->sj_str_bloom = kt->sj_str_bloom;
    if (kt->sj_fb_slot & SJ_TAB_UNMARKED_OOP)
      t->sj_fb_slot |= (uint16_t)SJ_TAB_UNMARKED_OOP;
#else
    setfreetop(t, node, (Node *)((char *)getfreetop(kt, knode) + d));
#endif
    for (i = 0; i <= hmask; i++) {
      Node *kn = &knode[i];
      Node *n = &node[i];
      Node *next = nextnode(kn);
      /* Don't use copyTV here, since it asserts on a copy of a dead key. */
      n->val = kn->val; n->key = kn->key;
      if (tvistab(&n->val)) setnilV(&n->val); /* Replace nil value marker. */
      setmref(n->next, next == NULL? next : (Node *)((char *)next + d));
    }
  }
  return t;
}

/* Clear a table. */
void LJ_FASTCALL lj_tab_clear(GCtab *t)
{
#if defined(STARVEJIT) && LJ_GC64
  if (sj_tab_is_shaped(t)) {
    SJShape *sh = sj_tab_shape(t);
    TValue *slots = tvref(t->array);
    uint32_t i, nk = sh->nkeys;
    for (i = 0; i < nk; i++)
      setnilV(&slots[i]);
    t->nomm = (sh->flags & SJ_SHAPE_F_HAS_MM) ? 0 : SJ_TAB_NOMM_INIT;
    if ((sh->flags & SJ_SHAPE_F_OOP_MARKED) || nk == 0)
      t->sj_fb_slot &= (uint16_t)~SJ_TAB_UNMARKED_OOP;
    return;
  }
#endif
  clearapart(t);
  if (t->hmask > 0) {
    Node *node = noderef(t->node);
    setfreetop(t, node, &node[t->hmask+1]);
    clearhpart(t);
  }
#ifdef STARVEJIT
  t->nomm = SJ_TAB_NOMM_INIT;
#if LJ_GC64
  t->sj_str_bloom = 0;
  t->sj_fb_slot &= (uint16_t)~SJ_TAB_UNMARKED_OOP;
#endif
#endif
}

/* Free a table. */
void LJ_FASTCALL lj_tab_free(global_State *g, GCtab *t)
{
#ifdef STARVEJIT
  g->sj_mjit_gc_epoch++;
#endif
#if defined(STARVEJIT) && LJ_GC64
  if (t->colo & SJ_TAB_COLO_SHAPE) {
    if (sj_tab_is_shaped(t)) {
      if (t->colo < 0)
        lj_mem_freevec(g, tvref(t->array), sj_shape_caps[sj_tab_shape_capcls(t)], TValue);
    } else {
      if (t->hmask > 0)
        lj_mem_freevec(g, noderef(t->node), t->hmask+1, Node);
      if (t->asize > 0)
        lj_mem_freevec(g, tvref(t->array), t->asize, TValue);
    }
    lj_mem_free(g, t, sizetabcoloshape((uint32_t)t->colo & SJ_TAB_COLO_VAL_MASK));
    return;
  }
  if (sj_tab_is_shaped(t)) {
    if (tvref(t->array) != NULL)
      lj_mem_freevec(g, tvref(t->array), sj_shape_caps[sj_tab_shape_capcls(t)], TValue);
    lj_mem_freet(g, t);
    return;
  }
  if (t->colo & SJ_TAB_COLO_HASH) {
    if (t->hmask > 0 && t->colo < 0)
      lj_mem_freevec(g, noderef(t->node), t->hmask+1, Node);
    if (t->asize > 0)
      lj_mem_freevec(g, tvref(t->array), t->asize, TValue);
    lj_mem_free(g, t, sizetabcolohash((uint32_t)t->colo & SJ_TAB_COLO_VAL_MASK));
    return;
  }
#endif
  if (t->hmask > 0)
    lj_mem_freevec(g, noderef(t->node), t->hmask+1, Node);
  if (t->asize > 0 && LJ_MAX_COLOSIZE != 0 && t->colo <= 0)
    lj_mem_freevec(g, tvref(t->array), t->asize, TValue);
  if (LJ_MAX_COLOSIZE != 0 && t->colo)
    lj_mem_free(g, t, sizetabcolo((uint32_t)t->colo & SJ_TAB_COLO_VAL_MASK));
  else
    lj_mem_freet(g, t);
}

/* -- Table resizing ------------------------------------------------------ */

#ifdef STARVEJIT
static LJ_AINLINE void sj_check_invalidate_udmt(global_State *g, const GCtab *t)
{
#if LJ_GC64
  if (LJ_UNLIKELY(g->registrytv.u64 == ((((uint64_t)LJ_TTAB) << 47) | (uint64_t)(uintptr_t)t)))
    memset(g->sj_udmt_cache, 0, sizeof(g->sj_udmt_cache));
#else
  if (LJ_UNLIKELY(tvistab(&g->registrytv) && t == tabV(&g->registrytv)))
    memset(g->sj_udmt_cache, 0, sizeof(g->sj_udmt_cache));
#endif
}

static LJ_AINLINE void sj_check_invalidate_prop_env(global_State *g, const GCtab *t, const GCstr *s)
{
  if (LJ_UNLIKELY(t == g->sj_prop_env &&
                  (s == g->sj_prop_s_rg || s == g->sj_prop_s_rs || s == g->sj_prop_s_gm)))
    g->sj_prop_builtins_ok = 0;
  if (LJ_UNLIKELY(t == g->sj_g_std_env && (s->hashalg & SJ_STR_STD_GKEY)))
    g->sj_g_std_epoch = 1;
}

#endif

#if defined(STARVEJIT) && LJ_GC64
/* Grow a string-only table inside its reserved hash storage. No allocation,
   callbacks or GC while old keys are temporarily held on the C stack. */
static LJ_NOINLINE int tab_grow_reserved(GCtab *t, uint32_t hbits)
{
  struct { TValue key, val; } old[1u << SJ_TAB_COLO_HASH_MAX];
  Node *node = (Node *)((char *)t + sizeof(GCtab));
  uint32_t i, live = 0, n = t->hmask ? t->hmask + 1u : 0;
  /* Deletions can trigger a rehash at the same size or smaller. Only
  ** preserve live pairs, in slot order, just like the allocating path. */
  for (i = 0; i < n; i++) {
    if (tvisnil(&node[i].val)) continue;
    if (!tvisstr(&node[i].key) || live == (1u << hbits)) return 0;
    old[live].key = node[i].key;
    old[live++].val = node[i].val;
  }
  setmref(t->node, node);
  t->hmask = (1u << hbits) - 1u;
  setfreetop(t, node, &node[1u << hbits]);
  t->sj_str_bloom = 0;
  clearhpart(t);
  for (i = live; i-- > 0; ) {
    int inserted = tab_rehash_insert_str(t, &old[i].key, &old[i].val);
    lj_assertX(inserted, "reserved hash overflow");
    UNUSED(inserted);
  }
  return 1;
}
#endif

/* Resize preflight and lj_tab_set must agree on exact integer conversion. */
static LJ_AINLINE int tab_integer_key(cTValue *key, int32_t *k)
{
  int64_t i64;
  if (tvisint(key)) {
    *k = intV(key);
    return 1;
  }
  return tvisnum(key) && lj_num2int_check(numV(key), i64, *k);
}

/* Resize a table to fit the new array/hash part sizes. */
void lj_tab_resize(lua_State *L, GCtab *t, uint32_t asize, uint32_t hbits)
{
  if (asize > LJ_MAX_ASIZE || hbits > LJ_MAX_HBITS)
    lj_err_msg(L, LJ_ERR_TABOV);
#if defined(STARVEJIT) && LJ_GC64
  {
    global_State *g = G(L);
    Node *oldnode = noderef(t->node), *newnode = NULL;
    TValue *oldarray = tvref(t->array), *newarray = oldarray;
    uint32_t oldasize = t->asize, oldhmask = t->hmask;
    SJShape *sh = sj_tab_is_shaped(t) ? sj_tab_shape(t) : NULL;
    int old_colo_hash = t->colo > 0 && (t->colo & SJ_TAB_COLO_HASH);
    int old_colo_arr = LJ_MAX_COLOSIZE != 0 && t->colo > 0 &&
                       !(t->colo & (SJ_TAB_COLO_HASH | SJ_TAB_COLO_SHAPE));
    int free_oldarr = 0;
    uint32_t i, need_hash = 0, hsize = hbits ? 1u << hbits : 0;
    GCSize nsz, charge, prof_bytes;
    GCSize oldasz = (GCSize)oldasize * sizeof(TValue);
    GCSize newasz = (GCSize)asize * sizeof(TValue);

    /* Only count when the requested hash could be too small. Every live
    ** evicted array slot needs one node. Zero is always a hash key. */
    if (asize < oldasize &&
        oldasize - asize + (oldhmask ? oldhmask + 1u : 0u) > hsize) {
      for (i = asize ? asize : 1u; i < oldasize; i++)
        need_hash += !tvisnil(&oldarray[i]);
    }
    if (sh && sh->nkeys > hsize) {
      for (i = 0; i < sh->nkeys; i++)
        need_hash += !tvisnil(&oldarray[i]);
    } else if (oldhmask && need_hash + oldhmask + 1u > hsize) {
      for (i = 0; i <= oldhmask; i++) {
        Node *n = &oldnode[i];
        int32_t k;
        if (!tvisnil(&n->val) &&
            !(asize && tab_integer_key(&n->key, &k) && inarray_size(asize, k)))
          need_hash++;
      }
    }
    if (need_hash > hsize) {
      hbits = hsize2hbits(need_hash);
      if (hbits > LJ_MAX_HBITS)
        lj_err_msg(L, LJ_ERR_TABOV);
      hsize = 1u << hbits;
    }

    if (old_colo_hash && oldasize == asize && hbits &&
        hbits <= ((uint32_t)t->colo & SJ_TAB_COLO_VAL_MASK) &&
        tab_grow_reserved(t, hbits)) {
      sj_check_invalidate_udmt(g, t);
      return;
    }

    /* Reserve the hash first. Until both allocations succeed, neither
    ** the table (including shape slots) nor the GC owns any new bytes. */
    nsz = (GCSize)hsize * sizeof(Node);
    charge = nsz;
    if (hsize) {
      newnode = (Node *)sj_tab_mem_alloc_nothrow(g, nsz);
      if (LJ_UNLIKELY(!newnode))
        lj_err_mem(L);
    }
    if (asize > oldasize || (asize < oldasize && !old_colo_arr)) {
      /* Only the bundled allocator guarantees range-safe realloc. A
      ** foreign realloc could consume oldarray before we can check it. */
#ifndef LUAJIT_USE_SYSMALLOC
      if (asize > oldasize && oldasize && !old_colo_arr &&
#ifdef SJ_USE_SLAB
          oldasz > SJ_SLAB_MAX_SIZE &&
#endif
          g->allocf == lj_alloc_f) {
#if defined(SJ_VERIFIER) && defined(SJ_USE_SLAB)
        sj_slab_verify_non_slab_ptr(g, oldarray, (size_t)oldasz);
#endif
        newarray = (TValue *)g->allocf(g->allocd, oldarray, oldasz, newasz);
        charge += newasz - oldasz;
      } else
#endif
      {
        newarray = asize ? (TValue *)sj_tab_mem_alloc_nothrow(g, newasz) : NULL;
        charge += newasz;
        free_oldarr = oldasize && !old_colo_arr;
        if (newarray && oldasize)
          memcpy(newarray, oldarray, (size_t)(newasz < oldasz ? newasz : oldasz));
      }
      if (LJ_UNLIKELY(asize && !newarray)) {
        if (newnode)
          sj_tab_mem_free_raw_nothrow(g, newnode, nsz);
        lj_err_mem(L);
      }
    }

    /* Commit. Detached old buffers are debited exactly once by lj_mem_freevec.
    ** In-place growth above already accounts for the old allocation. */
    g->gc.total += charge;
    if (sh) {
      sj_tab_shape_vote_fb(g, t, NULL);
      sj_shape_restore(L, t, newnode, hsize);
    } else {
      sj_check_invalidate_udmt(g, t);
      tab_install_hash(g, t, newnode, hsize);
    }
    if (old_colo_hash || (old_colo_arr && asize > oldasize))
      t->colo = (int8_t)((uint8_t)t->colo | SJ_TAB_COLO_SEP);
    if (asize != oldasize) {
      setmref(t->array, newarray);
      t->asize = asize;
      for (i = oldasize; i < asize; i++)
        setnilV(&newarray[i]);
    }

    /* No new GC edges: the same table already owns every live key/value.
    ** Keep its mark and gclist intact, including any pending grayagain link. */
    if (asize < oldasize) {
      for (i = asize ? asize : 1u; i < oldasize; i++)
        if (!tvisnil(&oldarray[i]))
          copyTV(L, lj_tab_setinth(L, t, (int32_t)i), &oldarray[i]);
    }
    if (free_oldarr)
      lj_mem_freevec(g, oldarray, oldasize, TValue);
    if (oldhmask) {
      /* PUC-Rio Lua 5.1 reinserts old hash nodes in reverse order. */
      for (i = oldhmask + 1u; i-- > 0; ) {
        Node *n = &oldnode[i];
        if (!tvisnil(&n->val)) {
          if (LJ_LIKELY(tvisstr(&n->key)) &&
              tab_rehash_insert_str(t, &n->key, &n->val))
            continue;
          copyTV(L, lj_tab_set(L, t, &n->key), &n->val);
        }
      }
      if (!old_colo_hash)
        lj_mem_freevec(g, oldnode, oldhmask + 1u, Node);
    }
    prof_bytes = nsz;
    if (asize > oldasize)
      prof_bytes += old_colo_arr ? newasz : newasz - oldasz;
    if (prof_bytes)
      sj_prof_on_alloc(L, (size_t)prof_bytes, SJ_PROF_ALLOC_TAB_DATA);
  }
#else
  {
  Node *oldnode = noderef(t->node);
  uint32_t oldasize = t->asize;
  uint32_t oldhmask = t->hmask;
  if (asize > oldasize) {  /* Array part grows? */
    TValue *array;
    uint32_t i;
    if (LJ_MAX_COLOSIZE != 0 && t->colo > 0) {
      /* A colocated array must be separated and copied. */
      TValue *oarray = tvref(t->array);
      array = lj_mem_newvec_t(L, asize, TValue, SJ_PROF_ALLOC_TAB_DATA);
      t->colo = (int8_t)((uint8_t)t->colo | SJ_TAB_COLO_SEP);
      for (i = 0; i < oldasize; i++)
	copyTV(L, &array[i], &oarray[i]);
    } else {
      array = (TValue *)lj_mem_realloc_t(L, tvref(t->array),
			  oldasize*sizeof(TValue), asize*sizeof(TValue),
			  SJ_PROF_ALLOC_TAB_DATA);
    }
    setmref(t->array, array);
    t->asize = asize;
    for (i = oldasize; i < asize; i++)  /* Clear newly allocated slots. */
      setnilV(&array[i]);
    if (hbits) {
      newhpart(L, t, hbits);
      clearhpart(t);
    } else {
      global_State *g = G(L);
      setmref(t->node, &g->nilnode);
#if LJ_GC64
      setmref(t->freetop, &g->nilnode);
#endif
      t->hmask = 0;
    }
  } else {
    global_State *g = G(L);
    TValue *oldarray = tvref(t->array);
    int sep_shrink = (asize < oldasize) && (LJ_MAX_COLOSIZE == 0 || t->colo <= 0);
    if (sep_shrink) {
      uint32_t hsize = hbits ? (1u << hbits) : 0u;
      TValue *newarray = NULL;
      Node *newnode = NULL;
      uint32_t i;
      if (asize > 0)
        newarray = lj_mem_newvec_t(L, asize, TValue, SJ_PROF_ALLOC_TAB_DATA);
      if (hbits > 0)
        newnode = lj_mem_newvec_t(L, hsize, Node, SJ_PROF_ALLOC_TAB_DATA);
      if (asize > 0)
        memcpy(newarray, oldarray, (size_t)asize * sizeof(TValue));
      setmref(t->array, newarray);
      t->asize = asize;
      if (hbits > 0) {
        setmref(t->node, newnode);
        setfreetop(t, newnode, &newnode[hsize]);
        t->hmask = hsize - 1u;
        clearhpart(t);
      } else {
        setmref(t->node, &g->nilnode);
#if LJ_GC64
        setmref(t->freetop, &g->nilnode);
#endif
        t->hmask = 0;
      }
      for (i = asize; i < oldasize; i++)
        if (!tvisnil(&oldarray[i]))
          copyTV(L, lj_tab_setinth(L, t, (int32_t)i), &oldarray[i]);
      lj_mem_freevec(G(L), oldarray, oldasize, TValue);
    } else {
      if (hbits) {
        newhpart(L, t, hbits);
        clearhpart(t);
      } else {
        setmref(t->node, &g->nilnode);
#if LJ_GC64
        setmref(t->freetop, &g->nilnode);
#endif
        t->hmask = 0;
      }
      if (asize < oldasize) {
        uint32_t i;
        t->asize = asize;
        for (i = asize; i < oldasize; i++)
          if (!tvisnil(&oldarray[i]))
            copyTV(L, lj_tab_setinth(L, t, (int32_t)i), &oldarray[i]);
      }
    }
  }
  if (oldhmask > 0) {
    uint32_t i;
    for (i = 0; i <= oldhmask; i++) {
      Node *n = &oldnode[i];
      if (!tvisnil(&n->val))
	copyTV(L, lj_tab_set(L, t, &n->key), &n->val);
    }
    lj_mem_freevec(G(L), oldnode, oldhmask+1, Node);
  }
  }
#endif
}

static uint32_t countint(cTValue *key, uint32_t *bins)
{
  lj_assertX(!tvisint(key), "bad integer key");
  if (tvisnum(key)) {
    int64_t i64;
    int32_t k;
#ifdef STARVEJIT
    if (lj_num2int_cond(numV(key), i64, k, (uint32_t)(i64 - 1) < LJ_MAX_ASIZE - 1)) {
      bins[(k == 1 ? 0 : 1 + lj_fls((uint32_t)(k - 1)))]++;
      return 1;
    }
#else
    if (lj_num2int_cond(numV(key), i64, k, (uint32_t)i64 < LJ_MAX_ASIZE)) {
      bins[(k > 2 ? lj_fls((uint32_t)(k-1)) : 0)]++;
      return 1;
    }
#endif
  }
  return 0;
}

static uint32_t countarray(const GCtab *t, uint32_t *bins)
{
  uint32_t na, b, i;
  if (t->asize == 0) return 0;
#ifdef STARVEJIT
  for (na = 0, i = 1, b = 0; b < LJ_MAX_ABITS; b++) {
    uint32_t n, top = 1u << b;
    TValue *array;
    if (top >= t->asize) {
      top = t->asize - 1;
      if (i > top)
	break;
    }
    array = tvref(t->array);
    for (n = 0; i <= top; i++)
      if (!tvisnil(&array[i]))
	n++;
    bins[b] += n;
    na += n;
  }
#else
  for (na = i = b = 0; b < LJ_MAX_ABITS; b++) {
    uint32_t n, top = 2u << b;
    TValue *array;
    if (top >= t->asize) {
      top = t->asize-1;
      if (i > top)
	break;
    }
    array = tvref(t->array);
    for (n = 0; i <= top; i++)
      if (!tvisnil(&array[i]))
	n++;
    bins[b] += n;
    na += n;
  }
#endif
  return na;
}

static uint32_t counthash(const GCtab *t, uint32_t *bins, uint32_t *narray)
{
  uint32_t total, na, i, hmask = t->hmask;
  Node *node = noderef(t->node);
  for (total = na = 0, i = 0; i <= hmask; i++) {
    Node *n = &node[i];
    if (!tvisnil(&n->val)) {
      na += countint(&n->key, bins);
      total++;
    }
  }
  *narray += na;
  return total;
}

static uint32_t bestasize(uint32_t bins[], uint32_t *narray)
{
  uint32_t b, sum, na = 0, sz = 0, nn = *narray;
#ifdef STARVEJIT
  for (b = 0, sum = 0; 2*nn > (1u<<b) && sum != nn; b++)
    if (bins[b] > 0 && 2*(sum += bins[b]) > (1u<<b)) {
      sz = (1u<<b) + 1;
      na = sum;
    }
#else
  for (b = 0, sum = 0; 2*nn > (1u<<b) && sum != nn; b++)
    if (bins[b] > 0 && 2*(sum += bins[b]) > (1u<<b)) {
      sz = (2u<<b)+1;
      na = sum;
    }
#endif
  *narray = sz;
  return na;
}

#if defined(STARVEJIT) && LJ_GC64
static void sj_tab_rehash_vote(lua_State *L, GCtab *t, uint32_t asize, uint32_t hbits)
{
  uint16_t hi_flags = (uint16_t)(t->sj_fb_slot & ~SJ_TAB_FB_SLOT_MASK);
  uint32_t fb_slot = (uint32_t)(t->sj_fb_slot & SJ_TAB_FB_SLOT_MASK);
  if (fb_slot != 0 || (hi_flags & SJ_TAB_IS_TPL)) {
    global_State *g = G(L);
    if (g->sj_tnew_presize && g->sj_tnew_fb) {
      uint8_t fb_gen = t->sj_fb_gen;
      SJTNewFB *fb;
      if (LJ_UNLIKELY(hi_flags & SJ_TAB_IS_TPL)) {
        uint32_t tidx = (uint32_t)(t->sj_fb_slot & SJ_TAB_FB_SLOT_MASK);
        if (tidx >= 1u && tidx <= g->sj_tpl_count && g->sj_tpl_pool != NULL) {
          SJProtoTpl *ptpl = &g->sj_tpl_pool[tidx - 1u];
          uint32_t pslot = (uint32_t)(ptpl->fb_slot & SJ_TAB_FB_SLOT_MASK);
          if (pslot >= 1u && pslot <= SJ_TNEW_FB_SLOTS) {
            fb_slot = pslot;
            fb_gen = ptpl->fb_gen;
            t->sj_fb_slot = (uint16_t)((hi_flags & (uint16_t)~SJ_TAB_IS_TPL) | fb_slot);
            t->sj_fb_gen = fb_gen;
          } else {
            t->sj_fb_slot = (uint16_t)(hi_flags & (uint16_t)~SJ_TAB_IS_TPL);
            return;
          }
        } else {
          t->sj_fb_slot = (uint16_t)(hi_flags & (uint16_t)~SJ_TAB_IS_TPL);
          return;
        }
      }
      if (fb_slot == 0 || fb_slot > SJ_TNEW_FB_SLOTS)
        return;
      fb = &g->sj_tnew_fb[fb_slot - 1u];
      if (fb_gen == fb->gen) {
	uint8_t flags = t->sj_fb_voted & (uint8_t)SJ_TAB_FB_VOTED_FLAGS;
	uint8_t voted_h = t->sj_fb_voted & 0x07u;
	uint8_t voted_a = (t->sj_fb_voted >> 4) & 0x03u;
	uint8_t a_thresh = (fb->tpl_state == 3u) ? 10u : (fb->asize_idx == 0u ? 1u : 5u);
	if (fb->tpl_state == 3u && fb->hbits >= SJ_TNEW_FB_MAX_HBITS)
	  return;  /* Max-size skeleton never retires on occasional array/rehash writes. */
	if (fb->hbits < SJ_TNEW_FB_MAX_HBITS && hbits > fb->hbits &&
	    hbits > voted_h) {
	  uint32_t top = hbits > SJ_TNEW_FB_MAX_HBITS ? SJ_TNEW_FB_MAX_HBITS : hbits;
	  uint32_t lvl = voted_h > fb->hbits ? (uint32_t)voted_h + 1u : (uint32_t)fb->hbits + 1u;
	  for (; lvl <= top; lvl++) {
	    uint8_t l_thresh = (fb->tpl_state == 3u) ? 8u : (lvl == 1u ? 1u : 3u);
	    if (++fb->h_lvl_votes[lvl - 1u] >= l_thresh) {
	      fb->hbits = (uint8_t)lvl;
	      fb->h_lvl_votes[lvl - 1u] = 0;
	      if (fb->tpl_state == 3u) {
	        /* Upgrade proto-template to larger hbits: re-probe once at new size
	        ** (or disable template if hbits > SJ_SLAB_MAX_HBITS). Keep fb->tpl_id
	        ** pointing at the retired skeleton so sj_tpl_build links upgrade_id! */
	        if (fb->tpl_id >= 1u && fb->tpl_id <= g->sj_tpl_count && g->sj_tpl_pool != NULL) {
	          SJProtoTpl *old_tpl = &g->sj_tpl_pool[fb->tpl_id - 1u];
	          old_tpl->retired = 1;
	          old_tpl->upgrade_hbits = fb->hbits;
	        }
	        fb->tpl_state = (fb->hbits <= SJ_SLAB_MAX_HBITS) ? 0u : 4u;
	        if (fb->hbits > SJ_SLAB_MAX_HBITS)
	          fb->tpl_id = 0xffffu;
	        fb->probe_idx = 0;
	      } else if (fb->tpl_state < 3u && fb->tpl_id >= 1u &&
	                 fb->tpl_id <= g->sj_tpl_count && g->sj_tpl_pool != NULL) {
	        g->sj_tpl_pool[fb->tpl_id - 1u].upgrade_hbits = fb->hbits;
	      }
	    }
	  }
	  voted_h = (uint8_t)top;
	}
	if (fb->asize_idx < SJ_TNEW_FB_MAX_AIDX &&
	    asize > sj_tnew_asizes[fb->asize_idx] &&
	    (fb->asize_idx < 3u ? (voted_a <= fb->asize_idx) : (t->asize <= 8u))) {
	  if (fb->asize_idx < 3u)
	    voted_a = (uint8_t)(fb->asize_idx + 1u);
	  if (++fb->a_votes >= a_thresh) {
	    fb->asize_idx++;
	    fb->a_votes = 0;
	    if (fb->tpl_state == 3u) {
	      if (fb->tpl_id >= 1u && fb->tpl_id <= g->sj_tpl_count && g->sj_tpl_pool != NULL) {
	        g->sj_tpl_pool[fb->tpl_id - 1u].retired = 1;
	        g->sj_tpl_pool[fb->tpl_id - 1u].upgrade_hbits = 0;
	      }
	      fb->tpl_state = 4;
	      fb->tpl_id = 0xffffu;
	      fb->probe_idx = 0;
	    }
	  }
	}
	t->sj_fb_voted = (uint8_t)(flags | ((voted_a & 0x03u) << 4) | (voted_h & 0x07u));
      } else {
	t->sj_fb_slot &= (uint16_t)~SJ_TAB_FB_SLOT_MASK;
      }
    }
  }
}
#endif

#if defined(STARVEJIT) && LJ_GC64
static SJProtoTpl *sj_tab_match_skel(global_State *g, GCtab *t)
{
  uint32_t fb_slot = (uint32_t)(t->sj_fb_slot & SJ_TAB_FB_SLOT_MASK);
  if (fb_slot >= 1u && fb_slot <= SJ_TNEW_FB_SLOTS &&
      g->sj_tnew_fb != NULL && g->sj_tpl_pool != NULL) {
    SJTNewFB *fb = &g->sj_tnew_fb[fb_slot - 1u];
    if (fb->gen == t->sj_fb_gen && fb->tpl_state == 3u &&
        fb->tpl_id >= 1u && fb->tpl_id <= g->sj_tpl_count) {
      SJProtoTpl *ptpl = &g->sj_tpl_pool[fb->tpl_id - 1u];
      if ((uint32_t)ptpl->hsize - 1u == t->hmask && ptpl->raw_nodes != NULL)
        return ptpl;
    }
  }
  return NULL;
}

void LJ_FASTCALL sj_tab_mark_ever_mt(global_State *g, GCtab *t)
{
  int has_str_tombstone = 0;
  int has_mode_key = 0;
  int is_oop_mt = 0;
  const SJProtoTpl *ptpl;
  if (t == NULL || (t->sj_fb_voted & SJ_TAB_EVER_MT))
    return;
  if (sj_tab_is_shaped(t)) {
    lua_State *L = gcref(g->cur_L) ? gco2th(gcref(g->cur_L)) : mainthread(g);
    sj_tab_unshape(L, t);
  }
  ptpl = sj_tab_match_skel(g, t);
  t->sj_fb_slot &= (uint16_t)~SJ_TAB_FB_SLOT_MASK;  /* Metatables do not participate in TNEW(0,0) presize voting. */
  t->sj_fb_voted = (uint8_t)((t->sj_fb_voted & SJ_TAB_FB_VOTED_FLAGS) | SJ_TAB_EVER_MT);
  if (t->hmask > 0) {
    Node *node = noderef(t->node);
    uint32_t i, hmask = t->hmask;
    GCstr *idx_str = mmname_str(g, MM_index);
    GCstr *mode_str = mmname_str(g, MM_mode);
    for (i = 0; i <= hmask; i++) {
      if (tvisstr(&node[i].key)) {
        if (!tvisnil(&node[i].val)) {
          GCstr *ks = strV(&node[i].key);
          ks->hashalg |= (uint8_t)SJ_STR_IN_MT;
          if (ks == mode_str)
            has_mode_key = 1;
          if (ks == idx_str) {
            if (tvistab(&node[i].val)) {
              GCtab *it = tabV(&node[i].val);
              if (it == t) {
                is_oop_mt = 1;
                t->nomm |= (uint8_t)SJ_TAB_SELFIDX_BIT;
              } else {
                sj_tab_mark_ever_mt(g, it);
              }
            } else if (tvisfunc(&node[i].val) && isluafunc(funcV(&node[i].val))) {
              if (sj_meta_is_prop_proto(funcproto(funcV(&node[i].val)), 0, NULL, NULL, NULL))
                is_oop_mt = 1;
            }
          }
        } else if (ptpl != NULL && node[i].key.u64 == ptpl->raw_nodes[i].key.u64) {
          GCstr *ks = strV(&ptpl->raw_nodes[i].key);
          ks->hashalg |= (uint8_t)SJ_STR_IN_MT;
          if (ks == mode_str)
            has_mode_key = 1;
        } else {
          has_str_tombstone = 1;
        }
      }
    }
  }
  if (tabref(t->metatable) != NULL)
    sj_tab_mark_ever_mt(g, tabref(t->metatable));
  if (has_str_tombstone) {
    t->sj_fb_voted &= (uint8_t)~(SJ_TAB_EVER_MT | SJ_TAB_OOP_MT | SJ_TAB_NO_WEAK_MT);
    t->nomm &= (uint8_t)~(SJ_TAB_SELFIDX_BIT | SJ_TAB_PROP_PROXY_BIT);
  } else {
    if (is_oop_mt)
      t->sj_fb_voted |= (uint8_t)SJ_TAB_OOP_MT;
    if (!has_mode_key)
      t->sj_fb_voted |= (uint8_t)SJ_TAB_NO_WEAK_MT;
  }
}

void LJ_FASTCALL sj_tab_mark_oop_inst(global_State *g, GCtab *t, GCtab *mt)
{
  SJProtoTpl *ptpl;
  if (LJ_LIKELY(!t || !mt || !(t->sj_fb_slot & SJ_TAB_UNMARKED_OOP)))
    return;
  if ((mt->sj_fb_voted & (SJ_TAB_EVER_MT | SJ_TAB_OOP_MT)) !=
      (SJ_TAB_EVER_MT | SJ_TAB_OOP_MT))
    return;
  if (sj_tab_is_shaped(t)) {
    SJShape *sh = sj_tab_shape(t);
    if (!(sh->flags & SJ_SHAPE_F_OOP_MARKED)) {
      uint32_t i, nk = sh->nkeys;
      for (i = 0; i < nk; i++)
        sh->keys[i]->hashalg |= (uint8_t)SJ_STR_IN_OOP_INST;
      sh->flags |= (uint8_t)SJ_SHAPE_F_OOP_MARKED;
    }
  } else if (t->hmask > 0) {
    Node *node = noderef(t->node);
    uint32_t i, hmask = t->hmask;
    ptpl = sj_tab_match_skel(g, t);
    for (i = 0; i <= hmask; i++) {
      if (tvisstr(&node[i].key)) {
        if (!tvisnil(&node[i].val)) {
          strV(&node[i].key)->hashalg |= (uint8_t)SJ_STR_IN_OOP_INST;
        } else if (ptpl != NULL && node[i].key.u64 == ptpl->raw_nodes[i].key.u64) {
          /* Live GC-rooted skeleton key (never a dead tombstone). */
          strV(&ptpl->raw_nodes[i].key)->hashalg |= (uint8_t)SJ_STR_IN_OOP_INST;
        } else {
          /* Dead tombstone: leave SJ_TAB_UNMARKED_OOP set on this table so it
          ** always takes normal own-table lookup without disabling OOP globally! */
          return;
        }
      }
    }
    if (ptpl != NULL && (ptpl->fb_slot & SJ_TAB_UNMARKED_OOP)) {
      uint32_t j, hsize = ptpl->hsize;
      for (j = 0; j < hsize; j++) {
        if (tvisstr(&ptpl->raw_nodes[j].key))
          strV(&ptpl->raw_nodes[j].key)->hashalg |= (uint8_t)SJ_STR_IN_OOP_INST;
      }
      ptpl->fb_slot &= (uint16_t)~SJ_TAB_UNMARKED_OOP;
    }
  }
  t->sj_fb_slot &= (uint16_t)~SJ_TAB_UNMARKED_OOP;
}

void LJ_FASTCALL sj_tab_mark_oop_inst_jit(lua_State *L, GCtab *t)
{
  if (t != NULL)
    sj_tab_mark_oop_inst(G(L), t, tabref(t->metatable));
}
#endif

#if defined(STARVEJIT) && LJ_TARGET_X64 && LJ_GC64
/* A pure array grows to the next power of two on an adjacent append
** exactly when every current slot is occupied. Check eight slots at once,
** falling back to the normal histogram immediately on a hole. */
static LJ_AINLINE int tab_full_array(const TValue *v, uint32_t n)
{
  const __m128i nil = _mm_set1_epi32(-1);
  while (n >= 8) {
    __m128i a = _mm_loadu_si128((const __m128i *)(v+0));
    __m128i b = _mm_loadu_si128((const __m128i *)(v+2));
    __m128i c = _mm_loadu_si128((const __m128i *)(v+4));
    __m128i d = _mm_loadu_si128((const __m128i *)(v+6));
    /* A nil must have an all-ones high word. Any candidate can
    ** safely go through the full histogram, including a NaN payload. */
    __m128i ab = _mm_or_si128(_mm_cmpeq_epi32(a, nil), _mm_cmpeq_epi32(b, nil));
    __m128i cd = _mm_or_si128(_mm_cmpeq_epi32(c, nil), _mm_cmpeq_epi32(d, nil));
    if (_mm_movemask_ps(_mm_castsi128_ps(_mm_or_si128(ab, cd))) & 10)
      return 0;
    v += 8;
    n -= 8;
  }
  while (n--) if (tvisnil(v++)) return 0;
  return 1;
}
#endif

/* Component and prefab constructors grow many small hash-only tables.
** Without numeric keys no entry can migrate into the array. Count only
** live keys (not deleted ones), preserving Lua's normal size boundaries. */
static LJ_AINLINE uint32_t tab_rehash_count(GCtab *t, cTValue *ek, uint32_t *asize)
{
  uint32_t bins[LJ_MAX_ABITS];
  uint32_t total, na, i;
#if defined(STARVEJIT) && LJ_GC64
#if LJ_TARGET_X64
  if (!t->hmask && t->asize > 1 && t->asize <= LJ_MAX_ASIZE/2 &&
      !((t->asize-1) & (t->asize-2)) && tvisnum(ek) &&
      numV(ek) == (lua_Number)t->asize &&
      tab_full_array(tvref(t->array)+1, t->asize-1)) {
    *asize = t->asize * 2 - 1;
    return 0;
  }
#endif
  if (t->asize == 0 && t->hmask < 64 && !tvisnum(ek)) {
    Node *node = noderef(t->node);
    total = 1;
    *asize = 0;
    if (!t->hmask) return 1;
    for (i = 0; i <= t->hmask; i++) {
      if (tvisnum(&node[i].key)) goto generic;
      total += !tvisnil(&node[i].val);
    }
    return total;
  }
generic:
#endif
  for (i = 0; i < LJ_MAX_ABITS; i++) bins[i] = 0;
  *asize = countarray(t, bins);
  total = 1 + *asize;
  total += counthash(t, bins, asize);
  *asize += countint(ek, bins);
  na = bestasize(bins, asize);
  total -= na;
  return total;
}

static void rehashtab(lua_State *L, GCtab *t, cTValue *ek)
{
  uint32_t asize, count = tab_rehash_count(t, ek, &asize);
  uint32_t hbits = hsize2hbits(count);
#if defined(STARVEJIT) && LJ_GC64
  sj_tab_rehash_vote(L, t, asize, hbits);
#endif
  lj_tab_resize(L, t, asize, hbits);
#if defined(STARVEJIT) && LJ_GC64
  if (count == 1) t->sj_freetop_ofs = 0;
#endif
}

void lj_tab_reasize(lua_State *L, GCtab *t, uint32_t nasize)
{
  uint32_t hbits = t->hmask ? lj_fls(t->hmask) + 1u : 0;
#ifdef STARVEJIT
  if (nasize < t->asize) return;
#if LJ_GC64
  if (LJ_UNLIKELY(sj_tab_is_shaped(t)))
    hbits = sj_shape_hbits(sj_tab_shape(t));
#endif
#endif
  if (LJ_UNLIKELY(nasize >= LJ_MAX_ASIZE))
    lj_err_msg(L, LJ_ERR_TABOV);
  lj_tab_resize(L, t, nasize + 1u, hbits);
}

/* -- Table getters ------------------------------------------------------- */

cTValue * LJ_FASTCALL lj_tab_getinth(GCtab *t, int32_t key)
{
  TValue k;
  Node *n;
  k.n = (lua_Number)key;
  n = hashnum(t, &k);
  do {
    if (tvisnum(&n->key) && n->key.n == k.n)
      return &n->val;
  } while ((n = nextnode(n)));
  return NULL;
}

cTValue *lj_tab_getstr(GCtab *t, const GCstr *key)
{
#if defined(STARVEJIT) && LJ_GC64
  if (!(t->sj_str_bloom & (1u << (key->sid & 31u)))) {
#ifdef LUA_USE_ASSERT
    if (sj_tab_is_shaped(t)) {
      lj_assertX(sj_shape_find_slot(sj_tab_shape(t), key) < 0,
                 "sj_str_bloom false negative on shaped table");
    } else {
      Node *an = hashstr(t, key);
      uint64_t aktv = ((uint64_t)LJ_TSTR << 47) | (uint64_t)(uintptr_t)key;
      do {
        lj_assertX(an->key.u64 != aktv, "sj_str_bloom false negative");
      } while ((an = nextnode(an)));
    }
#endif
    return NULL;
  }
  if (sj_tab_is_shaped(t)) {
    int32_t slot = sj_shape_find_slot(sj_tab_shape(t), key);
    return (slot >= 0) ? &tvref(t->array)[slot] : NULL;
  }
#endif
  Node *n = hashstr(t, key);
#if LJ_GC64
  uint64_t ktv = ((uint64_t)LJ_TSTR << 47) | (uint64_t)(uintptr_t)key;
  do {
    if (n->key.u64 == ktv)
      return &n->val;
  } while ((n = nextnode(n)));
#else
  do {
    if (tvisstr(&n->key) && strV(&n->key) == key)
      return &n->val;
  } while ((n = nextnode(n)));
#endif
  return NULL;
}

cTValue *lj_tab_get(lua_State *L, GCtab *t, cTValue *key)
{
  if (tvisstr(key)) {
    cTValue *tv = lj_tab_getstr(t, strV(key));
    if (tv)
      return tv;
  } else if (tvisint(key)) {
    cTValue *tv = lj_tab_getint(t, intV(key));
    if (tv)
      return tv;
  } else if (tvisnum(key)) {
    int64_t i64;
    int32_t k;
    if (lj_num2int_check(numV(key), i64, k)) {
      cTValue *tv = lj_tab_getint(t, k);
      if (tv)
	return tv;
    } else {
      goto genlookup;  /* Else use the generic lookup. */
    }
  } else if (!tvisnil(key)) {
    Node *n;
  genlookup:
    n = hashkey(t, key);
    do {
      if (lj_obj_equal(&n->key, key))
	return &n->val;
    } while ((n = nextnode(n)));
  }
  return niltv(L);
}

/* -- Table setters ------------------------------------------------------- */

#if defined(STARVEJIT) && LJ_GC64
/* Lua 5.1 can have just one hash slot. hmask=0 is reserved for the nil
** node, so keep two physical slots but no free nodes for that first slot.
** A real two-slot hash only reaches freetop=0 after BOTH keys were used.
** Respect this limit even when the new key maps to the other main position. */
static LJ_AINLINE int tab_single(const GCtab *t)
{
  const Node *n = noderef(t->node);
  return t->hmask == 1 && t->sj_freetop_ofs == 0 &&
         (tvisnil(&n[0].key) || tvisnil(&n[1].key));
}

/* Return true when the new entry requires repartitioning. If the array
** cannot change, the old key is already at its two-slot main position. */
static int tab_expand_single(GCtab *t, cTValue *ek)
{
  Node *n = noderef(t->node);
  Node *old = tvisnil(&n->key) ? n+1 : n;
  if (tvisnil(&old->val)) {
    setnilV(&old->key);  /* Reuse a tombstone even across physical slots. */
    return 0;
  }
  if (t->asize || tvisnum(ek) || tvisnum(&old->key)) {
    uint32_t asize;
    if (tab_rehash_count(t, ek, &asize) != 2 || asize != t->asize)
      return 1;
  }
  setfreetop(t, n, n+2);
  return 0;
}
#endif

/* Insert new key. Use Brent's variation to optimize the chain length. */
TValue *lj_tab_newkey(lua_State *L, GCtab *t, cTValue *key)
{
  Node *n;
#ifdef STARVEJIT
#if LJ_GC64
  if (sj_tab_is_shaped(t)) {
    if (LJ_LIKELY(tvisstr(key)))
      return sj_tab_shape_setstr(L, t, strV(key));
    sj_tab_shape_vote_fb(G(L), t, NULL);
    sj_tab_unshape(L, t);
  }
  if (LJ_UNLIKELY(tab_single(t)) && tab_expand_single(t, key)) {
    rehashtab(L, t, key);
    return lj_tab_set(L, t, key);
  }
#endif
  sj_check_invalidate_udmt(G(L), t);
  if (LJ_LIKELY(tvisstr(key))) {
    GCstr *s = strV(key);
    uint32_t hmask = t->hmask;
    sj_check_invalidate_prop_env(G(L), t, s);
    sj_tab_check_mt2_write(G(L), t);
#if LJ_GC64
    sj_tab_ever_mt_on_str(G(L), t, s);
    sj_tab_on_str_insert(t, s);
#endif
    if (LJ_LIKELY(hmask != 0)) {
      Node *nodebase = noderef(t->node);
      n = &nodebase[s->sid & hmask];
      if (LJ_LIKELY(tvisnil(&n->val))) {
        n->key.u64 = key->u64;
#if LJ_GC64
        sj_tab_bloom_add(t, s);
#endif
        lj_gc_objbarriert(L, t, s);
        lj_assertL(tvisnil(&n->val), "new hash slot is not empty");
        return &n->val;
      }
      goto collide_path;
    } else {
#if LJ_GC64
      if (sj_tab_try_promote_empty_to_shape(L, t, s))
        return &tvref(t->array)[0];
#endif
      rehashtab(L, t, key);
      t->nomm = 0;
      return lj_tab_setstr(L, t, s);
    }
  }
#if LJ_GC64
  else if (t->sj_fb_slot & SJ_TAB_FB_SLOT_MASK) {
    sj_tab_shape_vote_fb(G(L), t, NULL);
  }
#endif
#endif
  n = hashkey(t, key);
  if (!tvisnil(&n->val) || t->hmask == 0) {
#ifdef STARVEJIT
  collide_path:
#endif
    Node *nodebase = noderef(t->node);
    Node *collide, *freenode = getfreetop(t, nodebase);
    lj_assertL(freenode >= nodebase && freenode <= nodebase+t->hmask+1,
	       "bad freenode");
    do {
      if (freenode == nodebase) {  /* No free node found? */
	rehashtab(L, t, key);  /* Rehash table. */
	return lj_tab_set(L, t, key);  /* Retry key insertion. */
      }
    } while (!tvisnil(&(--freenode)->key));
    setfreetop(t, nodebase, freenode);
    lj_assertL(freenode != &G(L)->nilnode, "store to fallback hash");
    collide = hashkey(t, &n->key);
    if (collide != n) {  /* Colliding node not the main node? */
      while (noderef(collide->next) != n)  /* Find predecessor. */
	collide = nextnode(collide);
      setmref(collide->next, freenode);  /* Relink chain. */
      /* Copy colliding node into free node and free main node. */
      freenode->val = n->val;
      freenode->key = n->key;
      freenode->next = n->next;
      setmref(n->next, NULL);
      setnilV(&n->val);
      /* Rechain pseudo-resurrected string keys with colliding hashes. */
      while (nextnode(freenode)) {
	Node *nn = nextnode(freenode);
	if (!tvisnil(&nn->val) && hashkey(t, &nn->key) == n) {
	  freenode->next = nn->next;
	  nn->next = n->next;
	  setmref(n->next, nn);
	  /*
	  ** Rechaining a resurrected string key creates a new dilemma:
	  ** Another string key may have originally been resurrected via
	  ** _any_ of the previous nodes as a chain anchor. Including
	  ** a node that had to be moved, which makes them unreachable.
	  ** It's not feasible to check for all previous nodes, so rechain
	  ** any string key that's currently in a non-main positions.
	  */
	  while ((nn = nextnode(freenode))) {
	    if (!tvisnil(&nn->val)) {
	      Node *mn = hashkey(t, &nn->key);
	      if (mn != freenode && mn != nn) {
		freenode->next = nn->next;
		nn->next = mn->next;
		setmref(mn->next, nn);
	      } else {
		freenode = nn;
	      }
	    } else {
	      freenode = nn;
	    }
	  }
	  break;
	} else {
	  freenode = nn;
	}
      }
    } else {  /* Otherwise use free node. */
      setmrefr(freenode->next, n->next);  /* Insert into chain. */
      setmref(n->next, freenode);
      n = freenode;
    }
  }
  n->key.u64 = key->u64;
  if (LJ_UNLIKELY(tvismzero(&n->key)))
    n->key.u64 = 0;
#if defined(STARVEJIT) && LJ_GC64
  if (tvisstr(key))
    sj_tab_bloom_add(t, strV(key));
#endif
  lj_gc_barriert(L, t, key);
  lj_assertL(tvisnil(&n->val), "new hash slot is not empty");
  return &n->val;
}

#if LJ_HASJIT && defined(SJ_USE_SLAB) && LJ_GC64 && LJ_TARGET_X64
static LJ_AINLINE int tab_rehash_insert_any(GCtab *t, cTValue *key, cTValue *val)
{
  Node *nodebase = noderef(t->node);
  Node *n = hashkey(t, key);
  if (LJ_LIKELY(tvisnil(&n->val))) {
    n->key.u64 = key->u64;
    n->val.u64 = val->u64;
    if (tvisstr(key))
      sj_tab_bloom_add(t, strV(key));
    return 1;
  } else {
    Node *collide, *freenode = getfreetop(t, nodebase);
    do {
      if (LJ_UNLIKELY(freenode == nodebase))
        return 0;
    } while (!tvisnil(&(--freenode)->key));
    setfreetop(t, nodebase, freenode);
    collide = hashkey(t, &n->key);
    if (collide != n) {
      while (noderef(collide->next) != n)
        collide = nextnode(collide);
      setmref(collide->next, freenode);
      freenode->val = n->val;
      freenode->key = n->key;
      freenode->next = n->next;
      setmref(n->next, NULL);
      n->key.u64 = key->u64;
      n->val.u64 = val->u64;
    } else {
      setmrefr(freenode->next, n->next);
      setmref(n->next, freenode);
      freenode->key.u64 = key->u64;
      freenode->val.u64 = val->u64;
    }
    if (tvisstr(key))
      sj_tab_bloom_add(t, strV(key));
    return 1;
  }
}

/* Non-throwing slow path for JIT IR_NEWREF with constant string key.
** Handles black tables, collisions, registry invalidation, and slab-sized
** hash-only growth without throwing. Returns NULL if array resize, >64-node
** hash growth, or OOM occurs (caller exits cleanly to interpreter).
*/
TValue * LJ_FASTCALL lj_tab_newkey_str_slow(lua_State *L, GCtab *t, GCstr *key)
{
  global_State *g = G(L);
  uint32_t hmask = t->hmask;
  TValue ktv;
  if (sj_tab_is_shaped(t))
    return sj_tab_shape_setstr_nothrow(L, t, key);
  setstrV(L, &ktv, key);
  sj_check_invalidate_udmt(g, t);
  sj_check_invalidate_prop_env(g, t, key);
  sj_tab_check_mt2_write(g, t);
  sj_tab_ever_mt_on_str(g, t, key);
  sj_tab_on_str_insert(t, key);
  if (LJ_UNLIKELY(tab_single(t)) && tab_expand_single(t, &ktv))
    return NULL;
  if (LJ_LIKELY(hmask != 0)) {
    Node *nodebase = noderef(t->node);
    Node *n = &nodebase[key->sid & hmask];
    if (tvisnil(&n->val)) {
      n->key.u64 = ktv.u64;
      sj_tab_bloom_add(t, key);
      lj_gc_objbarriert(L, t, key);
      lj_assertL(tvisnil(&n->val), "new hash slot is not empty");
      return &n->val;
    } else {
      Node *collide, *freenode = getfreetop(t, nodebase);
      lj_assertL(freenode >= nodebase && freenode <= nodebase + hmask + 1,
                 "bad freenode");
      for (;;) {
        if (freenode == nodebase)
          goto need_rehash;
        if (tvisnil(&(--freenode)->key))
          break;
      }
      setfreetop(t, nodebase, freenode);
      lj_assertL(freenode != &g->nilnode, "store to fallback hash");
      collide = hashkey(t, &n->key);
      if (collide != n) {
        while (noderef(collide->next) != n)
          collide = nextnode(collide);
        setmref(collide->next, freenode);
        freenode->val = n->val;
        freenode->key = n->key;
        freenode->next = n->next;
        setmref(n->next, NULL);
        setnilV(&n->val);
        while (nextnode(freenode)) {
          Node *nn = nextnode(freenode);
          if (!tvisnil(&nn->val) && hashkey(t, &nn->key) == n) {
            freenode->next = nn->next;
            nn->next = n->next;
            setmref(n->next, nn);
            while ((nn = nextnode(freenode))) {
              if (!tvisnil(&nn->val)) {
                Node *mn = hashkey(t, &nn->key);
                if (mn != freenode && mn != nn) {
                  freenode->next = nn->next;
                  nn->next = mn->next;
                  setmref(mn->next, nn);
                } else {
                  freenode = nn;
                }
              } else {
                freenode = nn;
              }
            }
            break;
          } else {
            freenode = nn;
          }
        }
      } else {
        setmrefr(freenode->next, n->next);
        setmref(n->next, freenode);
        n = freenode;
      }
      n->key.u64 = ktv.u64;
      sj_tab_bloom_add(t, key);
      lj_gc_objbarriert(L, t, key);
      lj_assertL(tvisnil(&n->val), "new hash slot is not empty");
      return &n->val;
    }
  } else if (t->asize == 0 && t->colo == 0 &&
             sj_tab_try_promote_empty_to_shape_nothrow(L, t, key)) {
    return &tvref(t->array)[0];
  }
need_rehash:
  {
    uint32_t asize, i, hbits, hsize;
    GCSize nsz;
    Node *newnode, *oldnode;
    uint32_t oldhmask;
    uint32_t count = tab_rehash_count(t, &ktv, &asize);
    hbits = hsize2hbits(count);
    if (asize != t->asize || hbits == 0 || hbits > SJ_SLAB_MAX_HBITS)
      return NULL;
    /* A traced insertion must use the same reserved storage as the
    ** interpreter. Otherwise the first write abandons the reservation. */
    if (t->colo > 0 && (t->colo & SJ_TAB_COLO_HASH) &&
        hbits <= ((uint32_t)t->colo & SJ_TAB_COLO_VAL_MASK) && tab_grow_reserved(t, hbits)) {
      sj_tab_rehash_vote(L, t, asize, hbits);
      t->nomm = 0;
      newnode = noderef(t->node);
      goto insert;
    }
    hsize = 1u << hbits;
    nsz = (GCSize)hsize * (GCSize)sizeof(Node);
    newnode = (Node *)sj_slab_alloc_nothrow(g, nsz);
    if (LJ_UNLIKELY(newnode == NULL))
      return NULL;
    sj_tab_rehash_vote(L, t, asize, hbits);
    oldnode = noderef(t->node);
    oldhmask = t->hmask;
    {
      int old_colo_hash = (t->colo > 0 && (t->colo & SJ_TAB_COLO_HASH));
      g->gc.total += nsz;
      setmref(t->node, newnode);
      t->hmask = hsize - 1u;
      setfreetop(t, newnode, &newnode[hsize]);
      t->sj_str_bloom = 0;
      if (old_colo_hash)
        t->colo = (int8_t)((uint8_t)t->colo | SJ_TAB_COLO_SEP);
      clearhpart(t);
      t->nomm = 0;
      if (oldhmask > 0) {
        for (i = oldhmask + 1u; i-- > 0; ) {
          Node *on = &oldnode[i];
          if (!tvisnil(&on->val)) {
            int ok = tab_rehash_insert_any(t, &on->key, &on->val);
            lj_assertL(ok, "slab rehash insert failed");
            UNUSED(ok);
          }
        }
        if (!old_colo_hash)
          lj_mem_freevec(g, oldnode, oldhmask + 1u, Node);
      }
    }
    sj_prof_on_alloc(L, (size_t)nsz, SJ_PROF_ALLOC_TAB_DATA);
insert:
    if (count == 1) t->sj_freetop_ofs = 0;
    /* Insert the new string key into the freshly grown hash part. */
    {
      Node *n = &newnode[key->sid & t->hmask];
      if (!tvisnil(&n->val)) {
        Node *collide, *freenode = getfreetop(t, newnode);
        do {
          lj_assertL(freenode != newnode, "freshly rehashed table full");
        } while (!tvisnil(&(--freenode)->key));
        setfreetop(t, newnode, freenode);
        collide = hashkey(t, &n->key);
        if (collide != n) {
          while (noderef(collide->next) != n)
            collide = nextnode(collide);
          setmref(collide->next, freenode);
          freenode->val = n->val;
          freenode->key = n->key;
          freenode->next = n->next;
          setmref(n->next, NULL);
          setnilV(&n->val);
        } else {
          setmrefr(freenode->next, n->next);
          setmref(n->next, freenode);
          n = freenode;
        }
      }
      n->key.u64 = ktv.u64;
      sj_tab_bloom_add(t, key);
      lj_gc_objbarriert(L, t, key);
      lj_assertL(tvisnil(&n->val), "new hash slot is not empty");
      return &n->val;
    }
  }
}

/* Non-throwing slow path for JIT IR_NEWREF with GCtab/GCudata/GCfunc key.
** Returns &slot->val on success, or NULL so JIT side-exits cleanly to interpreter.
*/
TValue * LJ_FASTCALL lj_tab_newkey_gc_slow(lua_State *L, GCtab *t, GCobj *key)
{
  LJ_STATIC_ASSERT(HASH_ROT1 == 14 && HASH_ROT2 == 5 && HASH_ROT3 == 13);
  LJ_STATIC_ASSERT(sizeof(GCtab) == 64 && sizeof(Node) == 24);
  global_State *g = G(L);
  uint32_t hmask = t->hmask;
  TValue ktv;
  if (sj_tab_is_shaped(t)) {
    sj_tab_shape_vote_fb(g, t, NULL);
    if (!sj_tab_unshape_nothrow(L, t))
      return NULL;
    hmask = t->hmask;
  }
  setgcV(L, &ktv, key, (uint32_t)~key->gch.gct);
  sj_check_invalidate_udmt(g, t);
  if (LJ_UNLIKELY(tab_single(t)) && tab_expand_single(t, &ktv))
    return NULL;
  if (LJ_LIKELY(hmask != 0)) {
    Node *nodebase = noderef(t->node);
    Node *n = hashgcref(t, ktv.gcr);
    if (tvisnil(&n->val)) {
      n->key.u64 = ktv.u64;
      lj_gc_objbarriert(L, t, key);
      lj_assertL(tvisnil(&n->val), "new hash slot is not empty");
      return &n->val;
    } else {
      Node *collide, *freenode = getfreetop(t, nodebase);
      lj_assertL(freenode >= nodebase && freenode <= nodebase + hmask + 1,
                 "bad freenode");
      for (;;) {
        if (freenode == nodebase)
          goto need_rehash;
        if (tvisnil(&(--freenode)->key))
          break;
      }
      setfreetop(t, nodebase, freenode);
      lj_assertL(freenode != &g->nilnode, "store to fallback hash");
      collide = hashkey(t, &n->key);
      if (collide != n) {
        while (noderef(collide->next) != n)
          collide = nextnode(collide);
        setmref(collide->next, freenode);
        freenode->val = n->val;
        freenode->key = n->key;
        freenode->next = n->next;
        setmref(n->next, NULL);
        setnilV(&n->val);
        while (nextnode(freenode)) {
          Node *nn = nextnode(freenode);
          if (!tvisnil(&nn->val) && hashkey(t, &nn->key) == n) {
            freenode->next = nn->next;
            nn->next = n->next;
            setmref(n->next, nn);
            while ((nn = nextnode(freenode))) {
              if (!tvisnil(&nn->val)) {
                Node *mn = hashkey(t, &nn->key);
                if (mn != freenode && mn != nn) {
                  freenode->next = nn->next;
                  nn->next = mn->next;
                  setmref(mn->next, nn);
                } else {
                  freenode = nn;
                }
              } else {
                freenode = nn;
              }
            }
            break;
          } else {
            freenode = nn;
          }
        }
      } else {
        setmrefr(freenode->next, n->next);
        setmref(n->next, freenode);
        n = freenode;
      }
      n->key.u64 = ktv.u64;
      lj_gc_objbarriert(L, t, key);
      lj_assertL(tvisnil(&n->val), "new hash slot is not empty");
      return &n->val;
    }
  }
need_rehash:
  {
    uint32_t asize, i, hbits, hsize;
    GCSize nsz;
    Node *newnode, *oldnode;
    uint32_t oldhmask;
    uint32_t count = tab_rehash_count(t, &ktv, &asize);
    hbits = hsize2hbits(count);
    if (asize != t->asize || hbits == 0 || hbits > SJ_SLAB_MAX_HBITS)
      return NULL;
    /* A traced insertion must use the same reserved storage as the
    ** interpreter. Otherwise the first write abandons the reservation. */
    if (t->colo > 0 && (t->colo & SJ_TAB_COLO_HASH) &&
        hbits <= ((uint32_t)t->colo & SJ_TAB_COLO_VAL_MASK) && tab_grow_reserved(t, hbits)) {
      sj_tab_rehash_vote(L, t, asize, hbits);
      t->nomm = 0;
      newnode = noderef(t->node);
      goto insert;
    }
    hsize = 1u << hbits;
    nsz = (GCSize)hsize * (GCSize)sizeof(Node);
    newnode = (Node *)sj_slab_alloc_nothrow(g, nsz);
    if (LJ_UNLIKELY(newnode == NULL))
      return NULL;
    sj_tab_rehash_vote(L, t, asize, hbits);
    oldnode = noderef(t->node);
    oldhmask = t->hmask;
    {
      int old_colo_hash = (t->colo > 0 && (t->colo & SJ_TAB_COLO_HASH));
      g->gc.total += nsz;
      setmref(t->node, newnode);
      t->hmask = hsize - 1u;
      setfreetop(t, newnode, &newnode[hsize]);
      t->sj_str_bloom = 0;
      if (old_colo_hash)
        t->colo = (int8_t)((uint8_t)t->colo | SJ_TAB_COLO_SEP);
      clearhpart(t);
      t->nomm = 0;
      if (oldhmask > 0) {
        for (i = oldhmask + 1u; i-- > 0; ) {
          Node *on = &oldnode[i];
          if (!tvisnil(&on->val)) {
            int ok = tab_rehash_insert_any(t, &on->key, &on->val);
            lj_assertL(ok, "slab rehash insert failed");
            UNUSED(ok);
          }
        }
        if (!old_colo_hash)
          lj_mem_freevec(g, oldnode, oldhmask + 1u, Node);
      }
    }
    sj_prof_on_alloc(L, (size_t)nsz, SJ_PROF_ALLOC_TAB_DATA);
insert:
    if (count == 1) t->sj_freetop_ofs = 0;
    {
      Node *n = hashgcref(t, ktv.gcr);
      if (!tvisnil(&n->val)) {
        Node *collide, *freenode = getfreetop(t, newnode);
        do {
          lj_assertL(freenode != newnode, "freshly rehashed table full");
        } while (!tvisnil(&(--freenode)->key));
        setfreetop(t, newnode, freenode);
        collide = hashkey(t, &n->key);
        if (collide != n) {
          while (noderef(collide->next) != n)
            collide = nextnode(collide);
          setmref(collide->next, freenode);
          freenode->val = n->val;
          freenode->key = n->key;
          freenode->next = n->next;
          setmref(n->next, NULL);
          setnilV(&n->val);
          while (nextnode(freenode)) {
            Node *nn = nextnode(freenode);
            if (!tvisnil(&nn->val) && hashkey(t, &nn->key) == n) {
              freenode->next = nn->next;
              nn->next = n->next;
              setmref(n->next, nn);
              while ((nn = nextnode(freenode))) {
                if (!tvisnil(&nn->val)) {
                  Node *mn = hashkey(t, &nn->key);
                  if (mn != freenode && mn != nn) {
                    freenode->next = nn->next;
                    nn->next = mn->next;
                    setmref(mn->next, nn);
                  } else {
                    freenode = nn;
                  }
                } else {
                  freenode = nn;
                }
              }
              break;
            } else {
              freenode = nn;
            }
          }
        } else {
          setmrefr(freenode->next, n->next);
          setmref(n->next, freenode);
          n = freenode;
        }
      }
      n->key.u64 = ktv.u64;
      lj_gc_objbarriert(L, t, key);
      lj_assertL(tvisnil(&n->val), "new hash slot is not empty");
      return &n->val;
    }
  }
}
#endif

TValue *lj_tab_setinth(lua_State *L, GCtab *t, int32_t key)
{
  TValue k;
  Node *n;
  k.n = (lua_Number)key;
  n = hashnum(t, &k);
  do {
    if (tvisnum(&n->key) && n->key.n == k.n)
      return &n->val;
  } while ((n = nextnode(n)));
  return lj_tab_newkey(L, t, &k);
}

TValue *lj_tab_setstr(lua_State *L, GCtab *t, const GCstr *key)
{
  TValue k;
#if defined(STARVEJIT) && LJ_GC64
  if (sj_tab_is_shaped(t))
    return sj_tab_shape_setstr(L, t, key);
#endif
#ifdef STARVEJIT
  t->nomm = 0;  /* Invalidate negative metamethod & self-index cache. */
  sj_check_invalidate_prop_env(G(L), t, key);
  sj_tab_check_mt2_write(G(L), t);
#if LJ_GC64
  if ((t->sj_str_bloom & (1u << (key->sid & 31u))))
#endif
#endif
  {
    Node *n = hashstr(t, key);
#if LJ_GC64
    uint64_t ktv = ((uint64_t)LJ_TSTR << 47) | (uint64_t)(uintptr_t)key;
    do {
      if (n->key.u64 == ktv)
        return &n->val;
    } while ((n = nextnode(n)));
#else
    do {
      if (tvisstr(&n->key) && strV(&n->key) == key)
        return &n->val;
    } while ((n = nextnode(n)));
#endif
  }
  setstrV(L, &k, key);
  return lj_tab_newkey(L, t, &k);
}

TValue *lj_tab_set(lua_State *L, GCtab *t, cTValue *key)
{
  Node *n;
  int32_t k;
  t->nomm = 0;  /* Invalidate negative metamethod cache. */
  sj_tab_check_mt2_write(G(L), t);
  if (tvisstr(key))
    return lj_tab_setstr(L, t, strV(key));
  if (tab_integer_key(key, &k))
    return lj_tab_setint(L, t, k);
  if (tvisnum(key) && tvisnan(key))
    lj_err_msg(L, LJ_ERR_NANIDX);
  if (tvisnil(key))
    lj_err_msg(L, LJ_ERR_NILIDX);
  n = hashkey(t, key);
  do {
    if (lj_obj_equal(&n->key, key))
      return &n->val;
  } while ((n = nextnode(n)));
  return lj_tab_newkey(L, t, key);
}

/* -- Table traversal ----------------------------------------------------- */

/* Table traversal indexes:
**
** Array key index: [0 .. t->asize-1]
** Hash key index:  [t->asize .. t->asize+t->hmask]
** Invalid key:     ~0
*/

/* Get the successor traversal index of a key. */
uint32_t LJ_FASTCALL lj_tab_keyindex(GCtab *t, cTValue *key)
{
  TValue tmp;
#if defined(STARVEJIT) && LJ_GC64
  if (sj_tab_is_shaped(t)) {
    if (tvisnil(key)) return 0;
    if (tvisstr(key)) {
      int32_t slot = sj_shape_find_slot(sj_tab_shape(t), strV(key));
      return (slot >= 0) ? (uint32_t)sj_tab_shape(t)->rank[slot] + 1u : ~0u;
    }
    if (key->u32.hi == LJ_KEYINDEX)
      return key->u32.lo;
    return ~0u;
  }
#endif
  if (tvisint(key)) {
    int32_t k = intV(key);
    if (inarray(t, k))
      return (uint32_t)k + 1;
    setnumV(&tmp, (lua_Number)k);
    key = &tmp;
  } else if (tvisnum(key)) {
    int64_t i64;
    int32_t k;
#ifdef STARVEJIT
    if (lj_num2int_cond(numV(key), i64, k, i64 > 0 && (uint32_t)i64 < t->asize))
#else
    if (lj_num2int_cond(numV(key), i64, k, (uint32_t)i64 < t->asize))
#endif
      return (uint32_t)k + 1;
  }
  if (!tvisnil(key)) {
    Node *n = hashkey(t, key);
    do {
      if (lj_obj_equal(&n->key, key)
#if defined(STARVEJIT) && LJ_GC64
          || (tvisgcv(key) && n->key.u64 == (key->u64 | ~LJ_GCVMASK))
#endif
         )
	return t->asize + (uint32_t)((n+1) - noderef(t->node));
    } while ((n = nextnode(n)));
    if (key->u32.hi == LJ_KEYINDEX)  /* Despecialized ITERN while running. */
      return key->u32.lo;
    return ~0u;  /* Invalid key to next. */
  }
  return 0;  /* A nil key starts the traversal. */
}

/* Get the next key/value pair of a table traversal. */
int lj_tab_next(GCtab *t, cTValue *key, TValue *o)
{
  uint32_t idx = lj_tab_keyindex(t, key);  /* Find successor index of key. */
#if defined(STARVEJIT) && LJ_GC64
  if (sj_tab_is_shaped(t)) {
    SJShape *sh;
    TValue *slots;
    if ((int32_t)idx < 0)
      return -1;
    sh = sj_tab_shape(t);
    slots = tvref(t->array);
    for (; idx < sh->span; idx++) {
      uint32_t slot = sh->order[idx];
      if (slot != 0xff && !tvisnil(&slots[slot])) {
        o[0].u64 = ((uint64_t)LJ_TSTR << 47) | (uint64_t)(uintptr_t)sh->keys[slot];
        o[1] = slots[slot];
        return 1;
      }
    }
    return 0;
  }
#endif
  /* First traverse the array part. */
  for (; idx < t->asize; idx++) {
    cTValue *a = arrayslot(t, idx);
    if (LJ_LIKELY(!tvisnil(a))) {
      setintV(o, idx);
      o[1] = *a;
      return 1;
    }
  }
  idx -= t->asize;
  /* Then traverse the hash part. */
  for (; idx <= t->hmask; idx++) {
    Node *n = &noderef(t->node)[idx];
    if (!tvisnil(&n->val)) {
      o[0] = n->key;
      o[1] = n->val;
      return 1;
    }
  }
  return (int32_t)idx < 0 ? -1 : 0;  /* Invalid key or end of traversal. */
}

#ifdef STARVEJIT
/* Fast emptiness check for next(t) == nil / next(t) ~= nil.
** Returns 1 if table has zero non-nil entries, 0 otherwise.
*/
int32_t LJ_FASTCALL lj_tab_isempty(GCtab *t)
{
  uint32_t i, asize = t->asize;
#if LJ_GC64
  if (sj_tab_is_shaped(t)) {
    SJShape *sh = sj_tab_shape(t);
    cTValue *slots = tvref(t->array);
    uint32_t nk = sh->nkeys;
    for (i = 0; i < nk; i++)
      if (!tvisnil(&slots[i]))
        return 0;
    return 1;
  }
#endif
  if (asize > 0) {
    cTValue *array = tvref(t->array);
    if (asize > 1u && !tvisnil(&array[1])) return 0;
    if (!tvisnil(&array[asize - 1u])) return 0;
    for (i = 0; i < asize; i++)
      if (!tvisnil(&array[i]))
        return 0;
  }
  if (t->hmask > 0) {
    uint32_t hmask = t->hmask;
    Node *node = noderef(t->node);
    /* O(1) strided quick-probes eliminate O(N^2) front-tombstone scanning
    ** when draining large hash tables (e.g., RemoveListener)! */
    if (!tvisnil(&node[hmask].val)) return 0;
    if (!tvisnil(&node[hmask >> 1].val)) return 0;
    if (hmask >= 7u) {
      uint32_t q = (hmask + 1u) >> 2;
      if (!tvisnil(&node[q].val) || !tvisnil(&node[q * 3u].val)) return 0;
      if (hmask >= 31u) {
        uint32_t e = q >> 1;
        if (!tvisnil(&node[e].val) || !tvisnil(&node[e * 3u].val) ||
            !tvisnil(&node[e * 5u].val) || !tvisnil(&node[e * 7u].val))
          return 0;
      }
    }
    for (i = 0; i + 3u <= hmask; i += 4u) {
      if ((!tvisnil(&node[i].val)) | (!tvisnil(&node[i + 1u].val)) |
          (!tvisnil(&node[i + 2u].val)) | (!tvisnil(&node[i + 3u].val)))
        return 0;
    }
    for (; i <= hmask; i++)
      if (!tvisnil(&node[i].val))
        return 0;
  }
  return 1;
}
#endif

/* -- Table length calculation -------------------------------------------- */

/* Compute table length. Slow path with mixed array/hash lookups. */
LJ_NOINLINE static MSize tab_len_slow(GCtab *t, size_t hi)
{
  cTValue *tv;
  size_t lo = hi;
  hi++;
  /* Widening search for an upper bound. */
  while ((tv = lj_tab_getint(t, (int32_t)hi)) && !tvisnil(tv)) {
    lo = hi;
    hi += hi;
    if (hi > (size_t)(0x7fffffff - 2)) {  /* Punt and do a linear search. */
      lo = 1;
      while ((tv = lj_tab_getint(t, (int32_t)lo)) && !tvisnil(tv)) lo++;
      return (MSize)(lo - 1);
    }
  }
  /* Binary search to find a non-nil to nil transition. */
  while (hi - lo > 1) {
    size_t mid = (lo+hi) >> 1;
    cTValue *tvb = lj_tab_getint(t, (int32_t)mid);
    if (tvb && !tvisnil(tvb)) lo = mid; else hi = mid;
  }
  return (MSize)lo;
}

/* Compute table length. Fast path. */
MSize LJ_FASTCALL lj_tab_len(GCtab *t)
{
  size_t hi = (size_t)t->asize;
  if (hi) hi--;
  /* In a growing array the last array element is very likely nil. */
  if (hi > 0 && LJ_LIKELY(tvisnil(arrayslot(t, hi)))) {
    /* Binary search to find a non-nil to nil transition in the array. */
    size_t lo = 0;
    while (hi - lo > 1) {
      size_t mid = (lo+hi) >> 1;
      if (tvisnil(arrayslot(t, mid))) hi = mid; else lo = mid;
    }
    return (MSize)lo;
  }
  /* Without a hash part, there's an implicit nil after the last element. */
  return t->hmask ? tab_len_slow(t, hi) : (MSize)hi;
}

#if LJ_HASJIT
/* IR_ALEN forwards k only for a single non-nil store at old_length+1.
** The previous search ended with hi=k. All probes before it reached k
** are unchanged. In a power-of-two array its previous upper bound was
** k+lowbit(k), so search just that right subtree (one probe on average).
** Testing only k+1 misses later islands of values, e.g. {1,2,3,nil,nil,6}.
** Keep asm_alen_hint in sync. */
MSize LJ_FASTCALL lj_tab_len_hint(GCtab *t, size_t k)
{
  size_t hi = (size_t)t->asize - 1;
  if (k < hi && !(hi & (hi - 1))) {
    size_t step = k & (0 - k);
    while ((step >>= 1) != 0)
      if (!tvisnil(arrayslot(t, k+step))) k += step;
    return (MSize)k;
  }
  return lj_tab_len(t);
}
#endif

#ifdef STARVEJIT
/* Fast array-part shift for table.remove(t, pos) when 1 <= pos < len < t->asize.
** NOBARRIER: only shifts existing references already inside t->array and clears
** the trailing slot to nil.
*/
void lj_tab_remove_shift(GCtab *t, int32_t pos, int32_t len)
{
  TValue *array = tvref(t->array);
  lj_assertX(pos >= 1 && pos < len && (uint32_t)len < t->asize,
             "bad lj_tab_remove_shift bounds");
  memmove(&array[pos], &array[pos + 1],
          (size_t)(len - pos) * sizeof(TValue));
  setnilV(&array[len]);
}

/* -- Zero-throw, no-rehash table primitives for Direct-Bridge (R28) ------ */

static LJ_AINLINE int sj_tab_has_free_node_peek(const GCtab *t)
{
  Node *nodebase = noderef(t->node);
  Node *fn = getfreetop(t, nodebase);
  while (fn > nodebase) {
    if (tvisnil(&(--fn)->key))
      return 1;
  }
  return 0;
}

/* Brent relocation without rehash/throw. Returns target Node* (val==nil) or NULL. */
static Node *sj_tab_brent_alloc_norehash(GCtab *t, Node *n)
{
  Node *nodebase = noderef(t->node);
  Node *collide, *freenode = getfreetop(t, nodebase);
  for (;;) {
    if (freenode == nodebase)
      return NULL;
    if (tvisnil(&(--freenode)->key))
      break;
  }
  setfreetop(t, nodebase, freenode);
  collide = hashkey(t, &n->key);
  if (collide != n) {
    while (noderef(collide->next) != n)
      collide = nextnode(collide);
    setmref(collide->next, freenode);
    freenode->val = n->val;
    freenode->key = n->key;
    freenode->next = n->next;
    setmref(n->next, NULL);
    setnilV(&n->val);
    while (nextnode(freenode)) {
      Node *nn = nextnode(freenode);
      if (!tvisnil(&nn->val) && hashkey(t, &nn->key) == n) {
        freenode->next = nn->next;
        nn->next = n->next;
        setmref(n->next, nn);
        while ((nn = nextnode(freenode))) {
          if (!tvisnil(&nn->val)) {
            Node *mn = hashkey(t, &nn->key);
            if (mn != freenode && mn != nn) {
              freenode->next = nn->next;
              nn->next = mn->next;
              setmref(mn->next, nn);
            } else {
              freenode = nn;
            }
          } else {
            freenode = nn;
          }
        }
        break;
      } else {
        freenode = nn;
      }
    }
    return n;
  } else {
    setmrefr(freenode->next, n->next);
    setmref(n->next, freenode);
    return freenode;
  }
}

LUA_API int starvejit_tab_can_setstr_norehash(void *tab_ptr, void *str_ptr)
{
  GCtab *t = (GCtab *)tab_ptr;
  GCstr *s = (GCstr *)str_ptr;
  Node *n;
  if (LJ_UNLIKELY(!t || !s))
    return 0;
#if LJ_GC64
  if (sj_tab_is_shaped(t))
    return lj_tab_getstr(t, s) != NULL ? 1 : 0;
#endif
  if (LJ_UNLIKELY(t->hmask == 0))
    return 0;
  if (lj_tab_getstr(t, s) != NULL)
    return 1;
  n = hashstr(t, s);
#if LJ_GC64
  if (LJ_UNLIKELY(tab_single(t))) return 0;
#endif
  if (tvisnil(&n->val))
    return 1;
  return sj_tab_has_free_node_peek(t);
}

LUA_API int starvejit_tab_setstr_udata_norehash(lua_State *L, void *tab_ptr,
                                                void *str_ptr, void *ud_ptr)
{
  GCtab *t = (GCtab *)tab_ptr;
  GCstr *s = (GCstr *)str_ptr;
  GCudata *ud = (GCudata *)ud_ptr;
  global_State *g;
  TValue *tv;
  Node *n;
  if (LJ_UNLIKELY(!L || !t || !s || !ud))
    return 0;
  g = G(L);
  tv = (TValue *)lj_tab_getstr(t, s);
  if (tv != NULL) {
    t->nomm = 0;
    sj_check_invalidate_udmt(g, t);
    sj_check_invalidate_prop_env(g, t, s);
    sj_tab_check_mt2_write(g, t);
#if LJ_GC64
    sj_tab_ever_mt_on_str(g, t, s);
    sj_tab_on_str_insert(t, s);
#endif
    setudataV(L, tv, ud);
    lj_gc_anybarriert(L, t);
    return 1;
  }
  if (LJ_UNLIKELY(t->hmask == 0))
    return 0;
  n = hashstr(t, s);
#if LJ_GC64
  if (LJ_UNLIKELY(tab_single(t))) return 0;
#endif
  if (!tvisnil(&n->val)) {
    n = sj_tab_brent_alloc_norehash(t, n);
    if (LJ_UNLIKELY(!n))
      return 0;
  }
  t->nomm = 0;
  sj_check_invalidate_udmt(g, t);
  sj_check_invalidate_prop_env(g, t, s);
  sj_tab_check_mt2_write(g, t);
#if LJ_GC64
  sj_tab_ever_mt_on_str(g, t, s);
  sj_tab_on_str_insert(t, s);
#endif
  setstrV(L, &n->key, s);
  setudataV(L, &n->val, ud);
#if LJ_GC64
  sj_tab_bloom_add(t, s);
#endif
  lj_gc_anybarriert(L, t);
  return 1;
}

LUA_API int starvejit_tab_setstr_udata_nothrow(lua_State *L, void *tab_ptr,
                                               void *str_ptr, void *ud_ptr)
{
  GCtab *t = (GCtab *)tab_ptr;
  GCstr *s = (GCstr *)str_ptr;
  GCudata *ud = (GCudata *)ud_ptr;
  global_State *g;
  Node *oldnode, *newnode;
  uint32_t oldhmask, live = 1u, hbits = 1u, hsize, i;
  GCSize nodesz;
#if LJ_GC64
  int old_colo_hash;
#endif
  if (LJ_UNLIKELY(!L || !t || !s || !ud))
    return 0;
  if (LJ_LIKELY(starvejit_tab_setstr_udata_norehash(L, tab_ptr, str_ptr, ud_ptr)))
    return 1;
  g = G(L);
#if LJ_GC64
  if (sj_tab_is_shaped(t)) {
    SJShape *sh = sj_tab_shape(t);
    SJShape *next = NULL;
    if (LJ_LIKELY(!sh->dict_only && sh->nkeys < SJ_SHAPE_MAX_KEYS &&
                  !sj_shape_has_hole(t, sh->nkeys)))
      next = sj_shape_transition(g, sh, s);
    if (next) {
      uint32_t cur_cls = sj_tab_shape_capcls(t);
      uint32_t cur_cap = sj_shape_caps[cur_cls];
      if (next->nkeys > cur_cap) {
        uint32_t new_cls = sj_shape_cap_to_cls(next->nkeys);
        uint32_t new_cap = sj_shape_caps[new_cls];
        GCSize ssz = (GCSize)new_cap * (GCSize)sizeof(TValue);
        TValue *new_slots = (TValue *)sj_tab_mem_alloc_nothrow(g, ssz);
        if (LJ_UNLIKELY(!new_slots))
          return 0;
        g->gc.total += ssz;
        sj_prof_on_alloc(L, (size_t)ssz, SJ_PROF_ALLOC_TAB_DATA);
        {
          TValue *old_slots = tvref(t->array);
          int was_colo = sj_tab_shape_is_colo(t);
          for (i = 0; i < sh->nkeys; i++) new_slots[i] = old_slots[i];
          for (; i < new_cap; i++) setnilV(&new_slots[i]);
          if (was_colo)
            t->colo = (int8_t)((uint8_t)t->colo | SJ_TAB_COLO_SEP);
          else if (old_slots)
            lj_mem_freevec(g, old_slots, cur_cap, TValue);
          setmref(t->array, new_slots);
          t->sj_freetop_ofs = sj_shape_make_tag(next->id, new_cls, 0);
        }
      } else {
        t->sj_freetop_ofs = (t->sj_freetop_ofs & ~SJ_SHAPE_ID_MASK) | next->id;
      }
      setmref(t->node, &next->nilnode);
      t->sj_str_bloom = next->str_bloom;
      t->nomm = 0;
      sj_check_invalidate_udmt(g, t);
      sj_check_invalidate_prop_env(g, t, s);
      sj_tab_check_mt2_write(g, t);
      sj_tab_ever_mt_on_str(g, t, s);
      sj_tab_on_str_insert(t, s);
      setudataV(L, &tvref(t->array)[next->nkeys - 1u], ud);
      lj_gc_anybarriert(L, t);
      sj_tab_shape_vote_fb(g, t, next);
      return 1;
    }
    sj_tab_shape_vote_fb(g, t, NULL);
    if (!sj_tab_unshape_nothrow(L, t))
      return 0;
    if (starvejit_tab_setstr_udata_norehash(L, tab_ptr, str_ptr, ud_ptr))
      return 1;
  }
#endif
  oldnode = noderef(t->node);
  oldhmask = t->hmask;
#if LJ_GC64
  old_colo_hash = (t->colo > 0 && (t->colo & SJ_TAB_COLO_HASH));
#endif
  if (oldhmask > 0) {
    for (i = 0; i <= oldhmask; i++) {
      if (!tvisnil(&oldnode[i].val))
        live++;
    }
  }
  while ((1u << hbits) < live) {
    hbits++;
    if (LJ_UNLIKELY(hbits > LJ_MAX_HBITS))
      return 0;
  }
#if LJ_GC64
  if (old_colo_hash && t->asize == 0 &&
      hbits <= ((uint32_t)t->colo & SJ_TAB_COLO_VAL_MASK) &&
      tab_grow_reserved(t, hbits)) {
    sj_check_invalidate_udmt(g, t);
    sj_tab_check_mt2_write(g, t);
    return starvejit_tab_setstr_udata_norehash(L, tab_ptr, str_ptr, ud_ptr);
  }
#endif
  hsize = 1u << hbits;
  nodesz = (GCSize)hsize * (GCSize)sizeof(Node);
  newnode = (Node *)sj_tab_mem_alloc_nothrow(g, nodesz);
  if (LJ_UNLIKELY(!newnode))
    return 0;
  g->gc.total += nodesz;
  sj_prof_on_alloc(L, (size_t)nodesz, SJ_PROF_ALLOC_TAB_DATA);
  setmref(t->node, newnode);
  t->hmask = hsize - 1u;
  setfreetop(t, newnode, &newnode[hsize]);
#if LJ_GC64
  t->sj_str_bloom = 0;
#endif
  clearhpart(t);
#if LJ_GC64
  if (old_colo_hash)
    t->colo = (int8_t)((uint8_t)t->colo | SJ_TAB_COLO_SEP);
#endif
  if (oldhmask > 0) {
    /* Reinsert surviving entries in PUC-Rio Lua 5.1 reverse order. */
    for (i = oldhmask + 1u; i-- > 0; ) {
      Node *on = &oldnode[i];
      if (!tvisnil(&on->val)) {
        Node *dn = hashkey(t, &on->key);
        if (!tvisnil(&dn->val)) {
          dn = sj_tab_brent_alloc_norehash(t, dn);
          lj_assertG(dn != NULL, "nothrow rehash overflow");
        }
        dn->key = on->key;
        dn->val = on->val;
#if LJ_GC64
        if (tvisstr(&on->key))
          sj_tab_bloom_add(t, strV(&on->key));
#endif
      }
    }
#if LJ_GC64
    if (!old_colo_hash)
#endif
      lj_mem_freevec(g, oldnode, oldhmask + 1u, Node);
  }
  sj_check_invalidate_udmt(g, t);
  sj_tab_check_mt2_write(g, t);
  return starvejit_tab_setstr_udata_norehash(L, tab_ptr, str_ptr, ud_ptr);
}

LUA_API void *starvejit_tab_new_1kv_nothrow(lua_State *L, void *str_ptr,
                                            void *ud_ptr)
{
  global_State *g;
  GCstr *s = (GCstr *)str_ptr;
  GCudata *ud = (GCudata *)ud_ptr;
  GCtab *t;
  Node *node, *n;
  GCSize totalsz;
  if (LJ_UNLIKELY(!L || !s || !ud))
    return NULL;
  g = G(L);
#if LJ_GC64
  totalsz = (GCSize)sizetabcolohash(1u);
  t = (GCtab *)sj_tab_mem_alloc_nothrow(g, totalsz);
  if (LJ_UNLIKELY(!t))
    return NULL;
  lj_assertG(checkptrGC(t),
             "allocated memory address %p outside required range", t);
  g->gc.total += totalsz;
  setgcrefr(t->nextgc, g->gc.root);
  setgcref(g->gc.root, obj2gco(t));
  g->gcgen.young_objs++;
  newwhite(g, t);
  t->gct = ~LJ_TTAB;
  t->nomm = 0;
  t->colo = (int8_t)(SJ_TAB_COLO_HASH | 1u);
  t->sj_fb_slot = (s->hashalg & SJ_STR_IN_OOP_INST) ? 0 : (uint16_t)SJ_TAB_UNMARKED_OOP;
  t->sj_fb_gen = 0;
  t->sj_fb_voted = 0;
  setmref(t->array, NULL);
  setgcrefnull(t->metatable);
  t->asize = 0;
  t->hmask = 1u;
  node = (Node *)((char *)t + sizeof(GCtab));
  setmref(t->node, node);
  setfreetop(t, node, &node[2]);
  t->sj_str_bloom = 0;
  setmref(node[0].next, NULL);
  setnilV(&node[0].key);
  setnilV(&node[0].val);
  setmref(node[1].next, NULL);
  setnilV(&node[1].key);
  setnilV(&node[1].val);
  n = &node[s->sid & 1u];
  setstrV(L, &n->key, s);
  setudataV(L, &n->val, ud);
  sj_tab_bloom_add(t, s);
  sj_prof_on_alloc(L, (size_t)totalsz, SJ_PROF_ALLOC_TAB);
  return (void *)t;
#else
  UNUSED(totalsz); UNUSED(node); UNUSED(n); UNUSED(t); UNUSED(g);
  return NULL;
#endif
}

/* Non-throwing array-table constructor for IR_CALLXS (SJ_DRET_TAB).
** Allocates a fresh white hashless GCtab sized for 1..narray (asize=narray+1
** when narray>0, or asize=0 when narray==0) without running GC or throwing.
** Returns NULL on OOM or overflow so the JIT deopts cleanly pre-call. */
LUA_API void *starvejit_tab_new_array_nothrow(lua_State *L, uint32_t narray)
{
  global_State *g;
  GCtab *t;
  uint32_t asize;
  if (LJ_UNLIKELY(!L || narray >= LJ_MAX_ASIZE))
    return NULL;
  g = G(L);
  asize = (narray > 0u) ? (narray + 1u) : 0u;
  if (asize == 0u || (LJ_MAX_COLOSIZE != 0 && asize <= LJ_MAX_COLOSIZE)) {
    GCSize tsz = (asize > 0u) ? sizetabcolo(asize) : (GCSize)sizeof(GCtab);
    t = (GCtab *)sj_tab_mem_alloc_nothrow(g, tsz);
    if (LJ_UNLIKELY(!t))
      return NULL;
    lj_assertG(checkptrGC(t),
               "allocated memory address %p outside required range", t);
    g->gc.total += tsz;
    setgcrefr(t->nextgc, g->gc.root);
    setgcref(g->gc.root, obj2gco(t));
    g->gcgen.young_objs++;
    newwhite(g, t);
    t->gct = ~LJ_TTAB;
    t->nomm = SJ_TAB_NOMM_INIT;
    t->colo = (int8_t)asize;
#if LJ_GC64
    t->sj_fb_slot = 0;
    t->sj_fb_gen = 0;
    t->sj_fb_voted = 0;
    t->sj_freetop_ofs = 0;
    t->sj_str_bloom = 0;
#endif
    setmref(t->array, asize > 0u ? (TValue *)((char *)t + sizeof(GCtab)) : NULL);
    setgcrefnull(t->metatable);
    t->asize = asize;
    t->hmask = 0;
    setmref(t->node, &g->nilnode);
    if (asize > 0u)
      clearapart(t);
    sj_prof_on_alloc(L, (size_t)tsz, SJ_PROF_ALLOC_TAB);
    return (void *)t;
  } else {
    GCSize tsz = (GCSize)sizeof(GCtab);
    GCSize asz = (GCSize)asize * (GCSize)sizeof(TValue);
    TValue *arr;
    t = (GCtab *)sj_tab_mem_alloc_nothrow(g, tsz);
    if (LJ_UNLIKELY(!t))
      return NULL;
    lj_assertG(checkptrGC(t),
               "allocated memory address %p outside required range", t);
    arr = (TValue *)sj_tab_mem_alloc_nothrow(g, asz);
    if (LJ_UNLIKELY(!arr)) {
      sj_tab_mem_free_raw_nothrow(g, t, tsz);
      return NULL;
    }
    g->gc.total += tsz + asz;
    setgcrefr(t->nextgc, g->gc.root);
    setgcref(g->gc.root, obj2gco(t));
    g->gcgen.young_objs++;
    newwhite(g, t);
    t->gct = ~LJ_TTAB;
    t->nomm = SJ_TAB_NOMM_INIT;
    t->colo = 0;
#if LJ_GC64
    t->sj_fb_slot = 0;
    t->sj_fb_gen = 0;
    t->sj_fb_voted = 0;
    t->sj_freetop_ofs = 0;
    t->sj_str_bloom = 0;
#endif
    setmref(t->array, arr);
    setgcrefnull(t->metatable);
    t->asize = asize;
    t->hmask = 0;
    setmref(t->node, &g->nilnode);
    clearapart(t);
    sj_prof_on_alloc(L, (size_t)(tsz + asz), SJ_PROF_ALLOC_TAB);
    return (void *)t;
  }
}

LUA_API int starvejit_tab_can_setint_norehash(void *tab_ptr, int32_t k)
{
  GCtab *t = (GCtab *)tab_ptr;
  TValue kv;
  Node *n;
  if (LJ_UNLIKELY(!t))
    return 0;
#if LJ_GC64
  if (LJ_UNLIKELY(sj_tab_is_shaped(t)))
    return 0;
#endif
  if (inarray(t, k))
    return 1;
  if (t->hmask == 0)
    return 0;
  if (lj_tab_getinth(t, k) != NULL)
    return 1;
  kv.n = (lua_Number)k;
  n = hashnum(t, &kv);
#if LJ_GC64
  if (LJ_UNLIKELY(tab_single(t))) return 0;
#endif
  if (tvisnil(&n->val))
    return 1;
  return sj_tab_has_free_node_peek(t);
}

LUA_API int starvejit_tab_setint_tab_norehash(lua_State *L, void *tab_ptr,
                                              int32_t k, void *val_tab_ptr)
{
  GCtab *t = (GCtab *)tab_ptr;
  GCtab *vt = (GCtab *)val_tab_ptr;
  global_State *g;
  TValue *tv, kv;
  Node *n;
  if (LJ_UNLIKELY(!L || !t || !vt))
    return 0;
#if LJ_GC64
  if (LJ_UNLIKELY(sj_tab_is_shaped(t)))
    return 0;
#endif
  g = G(L);
  if (inarray(t, k)) {
    sj_check_invalidate_udmt(g, t);
    sj_tab_check_mt2_write(g, t);
    settabV(L, arrayslot(t, (uint32_t)k), vt);
    lj_gc_anybarriert(L, t);
    return 1;
  }
  tv = (TValue *)lj_tab_getinth(t, k);
  if (tv != NULL) {
    sj_check_invalidate_udmt(g, t);
    sj_tab_check_mt2_write(g, t);
    settabV(L, tv, vt);
    lj_gc_anybarriert(L, t);
    return 1;
  }
  if (LJ_UNLIKELY(t->hmask == 0))
    return 0;
  kv.n = (lua_Number)k;
  n = hashnum(t, &kv);
#if LJ_GC64
  if (LJ_UNLIKELY(tab_single(t))) return 0;
#endif
  if (!tvisnil(&n->val)) {
    n = sj_tab_brent_alloc_norehash(t, n);
    if (LJ_UNLIKELY(!n))
      return 0;
  }
  sj_check_invalidate_udmt(g, t);
  sj_tab_check_mt2_write(g, t);
  n->key.u64 = kv.u64;
  settabV(L, &n->val, vt);
  lj_gc_anybarriert(L, t);
  return 1;
}
#endif

