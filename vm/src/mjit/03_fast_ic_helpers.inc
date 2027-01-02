/* ======================================================================== */
/* == Section 3: Pure-C Inline-Cache, Table, Call, Loop & UV Fast Paths  == */
/* ======================================================================== */

/* Maintain global epoch & OOP/metatable flags on any Tier-1 string-key write
** (pure-C replacement of `e_check_prop_env_inval`). */
static LJ_AINLINE void sj_mjit_tab_str_write_inval(global_State *g, GCtab *t, GCstr *key)
{
  sj_tab_check_mt2_write(g, t);
  if (LJ_UNLIKELY(t->sj_fb_voted & SJ_TAB_EVER_MT)) {
    key->hashalg |= (uint8_t)SJ_STR_IN_MT;
    if (LJ_UNLIKELY(key == mmname_str(g, MM_mode)))
      t->sj_fb_voted &= (uint8_t)~SJ_TAB_NO_WEAK_MT;
  }
  sj_tab_on_str_insert(t, key);
  if (LJ_UNLIKELY(t == g->sj_prop_env)) {
    if (key == g->sj_prop_s_rg || key == g->sj_prop_s_rs || key == g->sj_prop_s_gm)
      g->sj_prop_builtins_ok = 0;
  }
  if (LJ_UNLIKELY(t == g->sj_g_std_env && (key->hashalg & SJ_STR_STD_GKEY))) {
    g->sj_g_std_epoch = 1;
  }
}

/* Probe a shaped table (`sj_tab_is_shaped(t)`) for `key`, returning slot index >= 0 or -1. */
static LJ_AINLINE int sj_mjit_probe_shape_slot(const GCtab *t, const GCstr *key)
{
  return (int)sj_shape_find_slot(sj_tab_shape(t), key);
}

/* Probe a standard hash table (`!sj_tab_is_shaped(t)`) for `key`. */
static LJ_AINLINE Node *sj_mjit_probe_hash_str(GCtab *t, const GCstr *key)
{
  uint64_t tagged_ks = ((uint64_t)LJ_TSTR << 47) | (uintptr_t)key;
  Node *n = &noderef(t->node)[key->sid & t->hmask];
  do {
    if (n->key.u64 == tagged_ks)
      return n;
    n = nextnode(n);
  } while (n != NULL);
  return NULL;
}

/* Pack `mjit_h_equal` / `mjit_h_equal_cd` / `mjit_h_comp` result as:
**   0 = fall through, 1 = take branch, >1 = exact `const BCIns *` OSR PC. */
static LJ_AINLINE uintptr_t sj_mjit_pack_cmp_rc(int rc, const BCIns *pc_next)
{
  if (rc == 0) return 0u;
  if (rc == 1) return 1u;
  if (rc == 2) return (uintptr_t)(pc_next - 1);
  if (rc == 3) return (uintptr_t)(pc_next + 1);
  return (uintptr_t)((pc_next + 1) + bc_j(*pc_next));
}

static uintptr_t mjit_h_equal_fast(lua_State *L, TValue *base, uint32_t ra,
                                   uint32_t rd, uint32_t ne, const BCIns *pc_next)
{
  return sj_mjit_pack_cmp_rc(mjit_h_equal(L, base, ra, rd, ne, pc_next), pc_next);
}

#if LJ_HASFFI
static uintptr_t mjit_h_equal_cd_fast(lua_State *L, TValue *base, uint32_t ins,
                                      const BCIns *pc_next)
{
  return sj_mjit_pack_cmp_rc(mjit_h_equal_cd(L, base, ins, pc_next), pc_next);
}
#endif

static uintptr_t mjit_h_comp_fast(lua_State *L, TValue *base, uint32_t ra,
                                  uint32_t rd, uint32_t op, const BCIns *pc_next)
{
  return sj_mjit_pack_cmp_rc(mjit_h_comp(L, base, ra, rd, op, pc_next), pc_next);
}

/* `BC_GGET` IC miss handler: probes `env`, populates `SJMjitGGetIC` on non-nil hit! */
static const BCIns *mjit_h_gget_ic(lua_State *L, TValue *base, uint32_t ra,
                                   GCstr *key, const BCIns *pc_next, SJMjitGGetIC *ic)
{
  GCfuncL *fn = &frame_func(base - 1)->l;
  GCtab *env = tabref(fn->env);
  if ((env->sj_str_bloom & (1u << (key->sid & 31u))) != 0u &&
      !sj_tab_is_shaped(env)) {
    Node *n = sj_mjit_probe_hash_str(env, key);
    if (n != NULL && !tvisnil(&n->val)) {
      if (ic != NULL) {
        Node *nbase = noderef(env->node);
        size_t ofs = (size_t)((const char *)n - (const char *)nbase);
        if (ofs <= UINT32_MAX) {
          ic->env = env;
          ic->node_base = nbase;
          ic->hmask = env->hmask;
          ic->node_ofs = (uint32_t)ofs;
        }
      }
      base[ra].u64 = n->val.u64;
      return NULL;
    }
  }
  {
    GCtab *mt = tabref(env->metatable);
    if (mt == NULL || (mt->nomm & (1u << MM_index))) {
      setnilV(&base[ra]);
      return NULL;
    }
  }
  return mjit_h_tgets(L, base, ra | (1u << 16), key, pc_next);
}

/* Verify that a `SJ_TAB_PROP_PROXY_BIT` metatable's live metamethod (`MM_index`
** or `MM_newindex`) is still a Lua closure whose environment matches
** `g->sj_prop_env` (with `g->sj_prop_builtins_ok` intact). Clear the cached bit
** if `setfenv` / `debug.setfenv` or table mutation changed it.
*/
static LJ_AINLINE int sj_mjit_verify_prop_mm(global_State *g, GCtab *mt, MMS mm)
{
  cTValue *mo;
  if (!g->sj_prop_builtins_ok || g->sj_prop_env == NULL)
    return 0;
  mo = lj_tab_getstr(mt, mmname_str(g, mm));
  if (LJ_LIKELY(mo != NULL && tvisfunc(mo) && isluafunc(funcV(mo)) &&
                tabref(funcV(mo)->l.env) == g->sj_prop_env))
    return 1;
  mt->nomm &= (uint8_t)~SJ_TAB_PROP_PROXY_BIT;
  return 0;
}

/* `BC_TGETS` IC miss / shaped / 1-2-hop OOP method IC / prop-proxy fast path! */
static const BCIns *mjit_h_tgets_ic(lua_State *L, TValue *base, uint32_t ra_rb,
                                    GCstr *key, const BCIns *pc_next, SJMjitIC *ic)
{
  uint32_t ra = ra_rb & 0xffu;
  uint32_t rb = (ra_rb >> 8) & 0xffu;
  global_State *g = G(L);
  GCtab *t, *mt;
  uint32_t bloom_bit;

  if (LJ_UNLIKELY(!tvistab(&base[rb])))
    return mjit_h_tgets(L, base, ra_rb, key, pc_next);
  t = tabV(&base[rb]);

  /* 1. Shaped own-field IC hit (`ic->hmask < 0`). */
  if (ic != NULL && (int32_t)ic->hmask < 0) {
    if (((uint32_t)t->sj_freetop_ofs & 0x8000ffffu) == ic->hmask) {
      uint64_t v = ((const TValue *)((const char *)tvref(t->array) + ic->node_ofs))->u64;
      if (LJ_LIKELY(v != (uint64_t)-1)) {
        base[ra].u64 = v;
        return NULL;
      }
    }
  }

  /* 2. Own-table bloom + shaped/hash probe + IC population. */
  bloom_bit = 1u << (key->sid & 31u);
  if ((t->sj_str_bloom & bloom_bit) != 0u) {
    if (sj_tab_is_shaped(t)) {
      int slot = sj_mjit_probe_shape_slot(t, key);
      if (slot >= 0) {
        uint64_t v = tvref(t->array)[slot].u64;
        if (v != (uint64_t)-1) {
          if (ic != NULL) {
            ic->node_ofs = (uint32_t)slot * (uint32_t)sizeof(TValue);
            ic->hmask = (uint32_t)t->sj_freetop_ofs & 0x8000ffffu;
          }
          base[ra].u64 = v;
          return NULL;
        }
      }
    } else {
      Node *n = sj_mjit_probe_hash_str(t, key);
      if (n != NULL && !tvisnil(&n->val)) {
        if (ic != NULL) {
          size_t ofs = (size_t)((const char *)n - (const char *)noderef(t->node));
          if (ofs <= UINT32_MAX) {
            ic->node_ofs = (uint32_t)ofs;
            ic->hmask = t->hmask;
          }
        }
        base[ra].u64 = n->val.u64;
        return NULL;
      }
    }
  }

  /* 3. Absent from own table: check metatable == NULL or cached 1/2-hop OOP IC! */
  mt = tabref(t->metatable);
  if (mt == NULL || (mt->nomm & (1u << MM_index))) {
    setnilV(&base[ra]);
    return NULL;
  }

  if (ic != NULL && ic->mt == mt && (mt->nomm & SJ_TAB_SELFIDX_BIT)) {
    uint64_t tagged_ks = ((uint64_t)LJ_TSTR << 47) | (uintptr_t)key;
    if (!(ic->mt_node_ofs & 1u)) {
      if (ic->mt_hmask != 0u && ic->mt_hmask == mt->hmask) {
        Node *n = (Node *)((char *)noderef(mt->node) + ic->mt_node_ofs);
        if (LJ_LIKELY(n->key.u64 == tagged_ks && !tvisnil(&n->val))) {
          base[ra].u64 = n->val.u64;
          return NULL;
        }
      }
    } else if (!(mt->sj_str_bloom & bloom_bit)) {
      GCtab *mt2 = tabref(mt->metatable);
      if (mt2 != NULL && (mt2->nomm & SJ_TAB_SELFIDX_BIT) &&
          ic->mt_hmask != 0u && ic->mt_hmask == mt2->hmask) {
        Node *n = (Node *)((char *)noderef(mt2->node) + (ic->mt_node_ofs & ~1u));
        if (LJ_LIKELY(n->key.u64 == tagged_ks && !tvisnil(&n->val))) {
          base[ra].u64 = n->val.u64;
          return NULL;
        }
      }
    }
  }

  /* 4. Polymorphic self-indexing OOP absent fast nil! */
  if ((mt->nomm & SJ_TAB_SELFIDX_BIT) &&
      (mt->sj_fb_voted & SJ_TAB_NOMETA_INDEX) &&
      g->sj_mt2_index_epoch == 0 &&
      ((!(key->hashalg & SJ_STR_IN_MT) && (mt->sj_fb_voted & SJ_TAB_EVER_MT)) ||
       !(mt->sj_str_bloom & bloom_bit))) {
    setnilV(&base[ra]);
    return NULL;
  }

  /* 5. Prop-proxy negative bloom guard (`SJ_TAB_PROP_PROXY_BIT`) -> falls into mt walk! */
  if (!(mt->nomm & SJ_TAB_SELFIDX_BIT)) {
    int prop_verified_absent = 0;
    if ((mt->nomm & SJ_TAB_PROP_PROXY_BIT) &&
        !(g->hookmask & (LUA_MASKCALL | LUA_MASKRET | LUA_MASKLINE | LUA_MASKCOUNT)) &&
        sj_mjit_verify_prop_mm(g, mt, MM_index) &&
        g->sj_prop_pkey != NULL && !sj_tab_is_shaped(t)) {
      Node *pn = sj_mjit_probe_hash_str(t, g->sj_prop_pkey);
      if (pn != NULL && tvistab(&pn->val)) {
        GCtab *ptab = tabV(&pn->val);
        GCstr *mm_mt = mmname_str(g, MM_metatable);
        if (tabref(ptab->metatable) == NULL &&
            !(ptab->sj_str_bloom & bloom_bit) &&
            !(mt->sj_str_bloom & (1u << (mm_mt->sid & 31u)))) {
          prop_verified_absent = 1;
        }
      }
    }
    if (!prop_verified_absent)
      return mjit_h_tgets(L, base, ra_rb, key, pc_next);
  }

  /* 6. Multi-hop self-indexing OOP chain walk (up to 8 hops) + 1/2-hop IC fill! */
  {
    GCtab *cur = mt;
    int hop;
    for (hop = 0; hop < 8; hop++) {
      if ((cur->sj_str_bloom & bloom_bit) != 0u && !sj_tab_is_shaped(cur)) {
        Node *n = sj_mjit_probe_hash_str(cur, key);
        if (n != NULL && !tvisnil(&n->val)) {
          if (ic != NULL && (mt->nomm & SJ_TAB_SELFIDX_BIT) && (hop == 0 || hop == 1)) {
            size_t ofs = (size_t)((const char *)n - (const char *)noderef(cur->node));
            if (ofs <= UINT32_MAX) {
              ic->mt = mt;
              ic->mt_node_ofs = (uint32_t)ofs | (hop == 1 ? 1u : 0u);
              ic->mt_hmask = cur->hmask;
            }
          }
          base[ra].u64 = n->val.u64;
          return NULL;
        }
      }
      {
        GCtab *next_mt = tabref(cur->metatable);
        if (next_mt == NULL) {
          setnilV(&base[ra]);
          return NULL;
        }
        if (next_mt->nomm & (1u << MM_index)) {
          if (!(cur->sj_fb_voted & SJ_TAB_NOMETA_INDEX) && g->sj_mt2_index_epoch == 0) {
            next_mt->sj_fb_voted |= (uint8_t)SJ_TAB_IS_MT2;
            cur->sj_fb_voted |= (uint8_t)SJ_TAB_NOMETA_INDEX;
          }
          setnilV(&base[ra]);
          return NULL;
        }
        if (!(next_mt->nomm & SJ_TAB_SELFIDX_BIT))
          break;
        cur = next_mt;
      }
    }
  }
  return mjit_h_tgets(L, base, ra_rb, key, pc_next);
}

/* `BC_TSETS` IC miss / shaped / tombstone / empty-mainpos / prop-proxy fast path! */
static const BCIns *mjit_h_tsets_ic(lua_State *L, TValue *base, uint32_t ra_rb,
                                    GCstr *key, const BCIns *pc_next, SJMjitIC *ic)
{
  uint32_t ra = ra_rb & 0xffu;
  uint32_t rb = (ra_rb >> 8) & 0xffu;
  global_State *g = G(L);
  GCtab *t, *mt, *target_t;
  uint64_t val_u64;
  uint32_t bloom_bit;

  if (LJ_UNLIKELY(!tvistab(&base[rb])))
    return mjit_h_tsets(L, base, ra_rb, key, pc_next);
  t = tabV(&base[rb]);
  sj_mjit_tab_str_write_inval(g, t, key);
  val_u64 = base[ra].u64;

  /* 1. Shaped table IC hit (`ic->hmask < 0`). */
  if (ic != NULL && (int32_t)ic->hmask < 0 &&
      ((uint32_t)t->sj_freetop_ofs & 0x8000ffffu) == ic->hmask) {
    TValue *slot = (TValue *)((char *)tvref(t->array) + ic->node_ofs);
    mt = tabref(t->metatable);
    if (LJ_LIKELY(!tvisnil(slot) || mt == NULL || (mt->nomm & (1u << MM_newindex)))) {
      slot->u64 = val_u64;
      t->nomm = 0;
      if (LJ_UNLIKELY(isblack(obj2gco(t)) && val_u64 != (uint64_t)-1))
        mjit_h_anybarriert(L, t);
      return NULL;
    }
  }

  /* 2. Shaped table slot lookup + IC population. */
  if (sj_tab_is_shaped(t)) {
    int slot_idx = sj_mjit_probe_shape_slot(t, key);
    if (slot_idx >= 0) {
      TValue *slot = &tvref(t->array)[slot_idx];
      mt = tabref(t->metatable);
      if (!tvisnil(slot) || mt == NULL || (mt->nomm & (1u << MM_newindex))) {
        if (ic != NULL) {
          ic->node_ofs = (uint32_t)slot_idx * (uint32_t)sizeof(TValue);
          ic->hmask = (uint32_t)t->sj_freetop_ofs & 0x8000ffffu;
        }
        slot->u64 = val_u64;
        t->nomm = 0;
        if (LJ_UNLIKELY(isblack(obj2gco(t)) && val_u64 != (uint64_t)-1))
          mjit_h_anybarriert(L, t);
        return NULL;
      }
    }
    return mjit_h_tsets(L, base, ra_rb, key, pc_next);
  }

  /* 3. Hash table existing non-nil key overwrite + IC population! */
  bloom_bit = 1u << (key->sid & 31u);
  Node *tomb_node = NULL;
  if ((t->sj_str_bloom & bloom_bit) != 0u) {
    Node *n = sj_mjit_probe_hash_str(t, key);
    if (n != NULL) {
      if (!tvisnil(&n->val)) {
        if (ic != NULL) {
          size_t ofs = (size_t)((const char *)n - (const char *)noderef(t->node));
          if (ofs <= UINT32_MAX) {
            ic->node_ofs = (uint32_t)ofs;
            ic->hmask = t->hmask;
          }
        }
        n->val.u64 = val_u64;
        t->nomm = 0;
        if (LJ_UNLIKELY(isblack(obj2gco(t)) && val_u64 != (uint64_t)-1))
          mjit_h_anybarriert(L, t);
        return NULL;
      }
      tomb_node = n;
    }
  }

  /* 4. Key is absent or nil in `t`: check metatable / prop-proxy! */
  target_t = t;
  mt = tabref(t->metatable);
  if (mt != NULL && !(mt->nomm & (1u << MM_newindex))) {
    int prop_ok = 0;
    if ((mt->nomm & SJ_TAB_PROP_PROXY_BIT) &&
        !(g->hookmask & (LUA_MASKCALL | LUA_MASKRET | LUA_MASKLINE | LUA_MASKCOUNT)) &&
        sj_mjit_verify_prop_mm(g, mt, MM_newindex) &&
        g->sj_prop_pkey != NULL && !sj_tab_is_shaped(t)) {
      Node *pn = sj_mjit_probe_hash_str(t, g->sj_prop_pkey);
      if (pn != NULL && tvistab(&pn->val)) {
        GCtab *ptab = tabV(&pn->val);
        if (tabref(ptab->metatable) == NULL &&
            !(ptab->sj_str_bloom & bloom_bit) &&
            !sj_tab_is_shaped(ptab)) {
          prop_ok = 1;
        }
      }
    }
    if (!prop_ok)
      return mjit_h_tsets(L, base, ra_rb, key, pc_next);
  }

  /* Authorized raw write into `target_t` (`t` has no `__newindex` or verified prop-proxy!). */
  if (tomb_node != NULL) {
    if (ic != NULL && target_t == t) {
      size_t ofs = (size_t)((const char *)tomb_node - (const char *)noderef(t->node));
      if (ofs <= UINT32_MAX) {
        ic->node_ofs = (uint32_t)ofs;
        ic->hmask = t->hmask;
      }
    }
    tomb_node->val.u64 = val_u64;
    target_t->nomm = 0;
    if (LJ_UNLIKELY(isblack(obj2gco(target_t)) && val_u64 != (uint64_t)-1))
      mjit_h_anybarriert(L, target_t);
    return NULL;
  }

  /* Nil assignment to absent key: no-op! */
  if (val_u64 == (uint64_t)-1)
    return NULL;

  /* Empty main-position fast insert on non-black, non-single, non-registry, hmask > 0 table! */
  if (!isblack(obj2gco(target_t)) && target_t->hmask != 0u &&
      target_t->sj_freetop_ofs != 0u &&
      target_t != tabV(&g->registrytv)) {
    Node *mp = &noderef(target_t->node)[key->sid & target_t->hmask];
    if (tvisnil(&mp->val) && tvisnil(&mp->key)) {
      mp->key.u64 = ((uint64_t)LJ_TSTR << 47) | (uintptr_t)key;
      mp->val.u64 = val_u64;
      target_t->sj_str_bloom |= bloom_bit;
      target_t->nomm = 0;
      if (ic != NULL && target_t == t) {
        size_t ofs = (size_t)((const char *)mp - (const char *)noderef(t->node));
        if (ofs <= UINT32_MAX) {
          ic->node_ofs = (uint32_t)ofs;
          ic->hmask = t->hmask;
        }
      }
      return NULL;
    }
  }

  /* Collision / rehash authorized raw insert with full VM sync (`fb2b578`!). */
  {
    const BCIns *bc0 = proto_bc(funcproto(frame_func(base - 1)));
    mjit_h_tsets_raw(L, base, key, target_t, val_u64, (uint32_t)(pc_next - bc0));
    return NULL;
  }
}

/* `BC_TGETV` non-array fast path (string key lookup + `mjit_h_tget` fallback). */
static const BCIns *mjit_h_tgetv_fast(lua_State *L, TValue *base, uint32_t ins,
                                      const BCIns *pc_next)
{
  uint32_t ra = bc_a(ins);
  uint32_t rb = bc_b(ins);
  uint32_t rc = bc_c(ins);
  if (LJ_LIKELY(tvistab(&base[rb])) && tvisstr(&base[rc])) {
    GCtab *t = tabV(&base[rb]);
    GCstr *key = strV(&base[rc]);
    if ((t->sj_str_bloom & (1u << (key->sid & 31u))) != 0u) {
      if (sj_tab_is_shaped(t)) {
        int slot = sj_mjit_probe_shape_slot(t, key);
        if (slot >= 0 && !tvisnil(&tvref(t->array)[slot])) {
          base[ra].u64 = tvref(t->array)[slot].u64;
          return NULL;
        }
      } else {
        Node *n = sj_mjit_probe_hash_str(t, key);
        if (n != NULL && !tvisnil(&n->val)) {
          base[ra].u64 = n->val.u64;
          return NULL;
        }
      }
    }
    {
      GCtab *mt = tabref(t->metatable);
      if (mt == NULL || (mt->nomm & (1u << MM_index))) {
        setnilV(&base[ra]);
        return NULL;
      }
    }
  }
  return mjit_h_tget(L, base, ins, pc_next);
}

/* `BC_TSETV` non-array fast path (string key overwrite + `mjit_h_tset` fallback). */
static const BCIns *mjit_h_tsetv_fast(lua_State *L, TValue *base, uint32_t ins,
                                      const BCIns *pc_next)
{
  uint32_t ra = bc_a(ins);
  uint32_t rb = bc_b(ins);
  uint32_t rc = bc_c(ins);
  if (LJ_LIKELY(tvistab(&base[rb])) && tvisstr(&base[rc])) {
    GCtab *t = tabV(&base[rb]);
    GCstr *key = strV(&base[rc]);
    sj_mjit_tab_str_write_inval(G(L), t, key);
    if ((t->sj_str_bloom & (1u << (key->sid & 31u))) != 0u && !sj_tab_is_shaped(t)) {
      Node *n = sj_mjit_probe_hash_str(t, key);
      if (n != NULL && !tvisnil(&n->val)) {
        uint64_t val = base[ra].u64;
        n->val.u64 = val;
        t->nomm = 0;
        if (LJ_UNLIKELY(isblack(obj2gco(t)) && val != (uint64_t)-1))
          mjit_h_anybarriert(L, t);
        return NULL;
      }
    }
  }
  return mjit_h_tset(L, base, ins, pc_next);
}

/* `BC_CALL` cold IC/vararg/`__call`/C dispatcher (`mjit_h_call_fast`). */
static const BCIns *mjit_h_call_fast(lua_State *L, TValue *base, uint32_t ra_nres1,
                                     uint32_t nargs1, const BCIns *pc_next,
                                     SJMjitCallIC *ic)
{
  uint32_t ra = ra_nres1 & 0xffu;
  uint32_t nres1 = (ra_nres1 >> 8) & 0xffu;
  global_State *g = G(L);

  if (LJ_UNLIKELY((L->stacksize & ~0x7fffu) != 0u))
    L->sj_call_budget--;

  /* Direct Tier-1 dispatch for compiled `PROTO_VARARG` Lua callees & `__call` tables! */
  if (!cframe_canyield(L->cframe) && g->sj_mjit_active && L->sj_call_budget >= 0) {
    TValue *ra_slot = base + ra;
    if (tvisfunc(ra_slot)) {
      GCfunc *fn = funcV(ra_slot);
      if (isluafunc(fn)) {
        GCproto *cpt = funcproto(fn);
        const BCIns *fpc = proto_bc(cpt);
        if ((cpt->flags & PROTO_VARARG) &&
            !(cpt->sj_flags & SJ_PROTO_NEEDSARG) &&
            cpt->sj_mjit_entry != NULL &&
            ((bc_op(*fpc) != BC_JFUNCF && bc_op(*fpc) != BC_JFUNCV) ||
             (cpt->sj_mjit_flags & SJ_MJIT_F_BRIDGE_ME))) {
          uint32_t nargs = nargs1 > 0u ? nargs1 - 1u : 0u;
          uint32_t nfix = cpt->numparams;
          uint32_t frame_slots = 2u + nargs + 2u + ((cpt->sj_flags & SJ_PROTO_HASARG) ? 1u : 0u);
          ptrdiff_t base_ofs = (char *)base - (char *)tvref(L->stack);
          TValue *orig_base, *varg_base, *c_base;
          uint64_t packed;
          uint32_t i;
          setframe_pc(ra_slot + 1, pc_next);
          if (LJ_UNLIKELY(ra_slot + frame_slots + cpt->framesize > tvref(L->maxstack))) {
            L->base = base;
            L->top = ra_slot + 2u + nargs;
            setcframe_pc(cframe_raw(L->cframe), pc_next);
            lj_state_growstack(L, (int)(frame_slots + cpt->framesize));
            base = (TValue *)((char *)tvref(L->stack) + base_ofs);
            ra_slot = base + ra;
            fn = funcV(ra_slot);
            cpt = funcproto(fn);
          }
          orig_base = ra_slot + 2;
          varg_base = orig_base + nargs + 2;
          setframe_gc(varg_base - 2, obj2gco(fn), LJ_TFUNC);
          setframe_ftsz(varg_base - 1, ((char *)varg_base - (char *)orig_base) + FRAME_VARG);
          for (i = 0; i < nfix; i++) {
            if (i < nargs) {
              varg_base[i].u64 = orig_base[i].u64;
              setnilV(&orig_base[i]);
            } else {
              setnilV(&varg_base[i]);
            }
          }
          if (cpt->sj_flags & SJ_PROTO_HASARG)
            setnilV(&varg_base[nfix]);
          L->base = varg_base;
          packed = ((sj_mjit_int_fn)((uint8_t *)cpt->sj_mjit_entry + 16u))(
              L, mref(cpt->k, const TValue), G2GG(g)->dispatch, varg_base,
              nfix + 1u);
          c_base = L->base;	/* `stencil_ret_varg` stripped `FRAME_VARG` -> `orig_base`! */
          base = c_base - (ra + 2);
          L->base = base;
          {
            uint32_t multres = (uint32_t)packed;
            uint32_t nret = multres > 0u ? multres - 1u : 0u;
            const TValue *src = (const TValue *)((const char *)c_base + (uint32_t)(packed >> 32));
            mjit_store_res(L, base, base + ra, nres1, src, nret);
            if (nres1 != 0u) L->top = curr_topL(L);
          }
          return g->sj_mjit_active ? NULL : pc_next;
        }
      }
    } else if (tvistab(ra_slot)) {
      /* Fast `LJ_TTAB.__call` metamethod to compiled fixed-arg Tier-1 Lua function! */
      GCtab *mt = tabref(tabV(ra_slot)->metatable);
      if (mt != NULL && !(mt->nomm & (1u << MM_call)) && !sj_tab_is_shaped(mt)) {
        Node *mn = sj_mjit_probe_hash_str(mt, mmname_str(g, MM_call));
        if (mn != NULL && tvisfunc(&mn->val)) {
          GCfunc *mfn = funcV(&mn->val);
          if (isluafunc(mfn)) {
            GCproto *cpt = funcproto(mfn);
            const BCIns *fpc = proto_bc(cpt);
            if (!(cpt->flags & PROTO_VARARG) && cpt->sj_mjit_entry != NULL &&
                (bc_op(*fpc) != BC_JFUNCF || (cpt->sj_mjit_flags & SJ_MJIT_F_BRIDGE_ME))) {
              uint32_t nargs = nargs1 > 0u ? nargs1 - 1u : 0u;
              if (ra_slot + 3u + nargs + cpt->framesize <= tvref(L->maxstack)) {
                TValue *new_base = ra_slot + 2;
                TValue *c_base;
                uint64_t packed;
                uint32_t k;
                for (k = nargs; k > 0u; k--)
                  new_base[k].u64 = new_base[k - 1u].u64;
                new_base[0].u64 = ra_slot[0].u64;
                ra_slot[0].u64 = mn->val.u64;
                setframe_pc(ra_slot + 1, pc_next);
                L->base = new_base;
                packed = ((sj_mjit_int_fn)((uint8_t *)cpt->sj_mjit_entry + 16u))(
                    L, mref(cpt->k, const TValue), G2GG(g)->dispatch, new_base,
                    nargs + 2u);
                c_base = L->base;
                base = c_base - (ra + 2);
                L->base = base;
                {
                  uint32_t multres = (uint32_t)packed;
                  uint32_t nret = multres > 0u ? multres - 1u : 0u;
                  const TValue *src = (const TValue *)((const char *)c_base + (uint32_t)(packed >> 32));
                  mjit_store_res(L, base, base + ra, nres1, src, nret);
                  if (nres1 != 0u) L->top = curr_topL(L);
                }
                return g->sj_mjit_active ? NULL : pc_next;
              }
            }
          }
        }
      }
    }
  }
  return mjit_h_call(L, base, ra_nres1, nargs1, pc_next, ic);
}

static const BCIns *mjit_h_callm_fast(lua_State *L, TValue *base, uint32_t ra_nres1,
                                      uint32_t extra_nargs, const BCIns *pc_next)
{
  uint32_t mr = cframe_multres_n(cframe_raw(L->cframe));
  uint32_t nargs1 = extra_nargs + (mr > 0u ? mr : 1u);
  return mjit_h_call_fast(L, base, ra_nres1, nargs1, pc_next, NULL);
}

static const BCIns *mjit_h_iterc_fast(lua_State *L, TValue *base, uint32_t ra_nres1,
                                      const BCIns *pc_next)
{
  return mjit_h_iterc(L, base, ra_nres1, pc_next);
}

/* `BC_ITERN` fast array / shaped / hash table iterator + custom `ITERC` fallback. */
static int mjit_h_itern_fast(lua_State *L, TValue *base, uint32_t ra_nres1,
                             const BCIns *pc_next, const BCIns **osr_out)
{
  uint32_t ra = ra_nres1 & 0xffu;
  TValue *ra_slot = base + ra;
  *osr_out = NULL;

  if (LJ_LIKELY((uint32_t)(ra_slot[-1].u64 >> 32) == LJ_KEYINDEX)) {
    GCtab *t = tabV(&ra_slot[-2]);
    uint32_t idx = ra_slot[-1].u32.lo;
    uint32_t asize = t->asize;
    const TValue *arr = tvref(t->array);

    for (; idx < asize; idx++) {
      uint64_t v = arr[idx].u64;
      if (v != (uint64_t)-1) {
        setnumV(&ra_slot[0], (lua_Number)idx);
        ra_slot[1].u64 = v;
        ra_slot[-1].u32.lo = idx + 1u;
        return 1;
      }
    }
    idx -= asize;
    if (sj_tab_is_shaped(t)) {
      const SJShape *sh = (const SJShape *)noderef(t->node);
      uint32_t span = sh->span;
      for (; idx < span; idx++) {
        uint8_t slot = sh->order[idx];
        if (slot != 0xffu) {
          uint64_t v = arr[slot].u64;
          if (v != (uint64_t)-1) {
            ra_slot[0].u64 = ((uint64_t)LJ_TSTR << 47) | (uintptr_t)sh->keys[slot];
            ra_slot[1].u64 = v;
            ra_slot[-1].u32.lo = asize + idx + 1u;
            return 1;
          }
        }
      }
    } else {
      uint32_t hmask = t->hmask;
      const Node *node = noderef(t->node);
      for (; idx <= hmask; idx++) {
        uint64_t v = node[idx].val.u64;
        if (v != (uint64_t)-1) {
          ra_slot[0].u64 = node[idx].key.u64;
          ra_slot[1].u64 = v;
          ra_slot[-1].u32.lo = asize + idx + 1u;
          return 1;
        }
      }
    }
    return 0;
  }

  *osr_out = mjit_h_iterc(L, base, ra_nres1, pc_next);
  return 2;
}

/* Tier-2 loop hotcount borrow / compiled `BC_J*` entry handler. */
static const BCIns *mjit_h_loop_t2(lua_State *L, TValue *base,
                                   const BCIns *pc_ptr, uint32_t orig_interp_ops)
{
  global_State *g = G(L);
  GG_State *GG = G2GG(g);
  uint32_t orig_op = orig_interp_ops & 0xffu;
  uint32_t interp_op = (orig_interp_ops >> 8) & 0xffu;
  uint32_t hot_idx = (((uintptr_t)(pc_ptr + 1)) >> 2) & (HOTCOUNT_SIZE - 1u);
  GCproto *pt;
  L->base = base;

  if (LJ_UNLIKELY(!g->sj_mjit_active)) {
    GG->hotcount[hot_idx] = (HotCount)(56u * HOTCOUNT_LOOP);
    return pc_ptr;
  }
  pt = funcproto(frame_func(base - 1));
  if ((pt->sj_mjit_flags & SJ_MJIT_F_BRIDGE_ME) || (pt->flags & PROTO_NOJIT)) {
    GG->hotcount[hot_idx] = (HotCount)(56u * HOTCOUNT_LOOP);
    return NULL;
  }
  {
    BCOp cur_op = bc_op(*pc_ptr);
    if ((uint32_t)cur_op == orig_op) {
      if (cur_op == BC_ITERN) {
        uint32_t ira = bc_a(*pc_ptr);
        if (ira >= 2u && base[ira - 1].u32.hi == LJ_KEYINDEX &&
            base[ira - 1].u32.lo == 0 && tvistab(&base[ira - 2])) {
          const GCtab *t = tabV(&base[ira - 2]);
          int is_empty = (t->asize == 0) &&
            (sj_tab_is_shaped(t)
               ? (sj_tab_shape(t)->nkeys == 0)
               : (t->hmask == 0 && tvisnil(&noderef(t->node)[0].val)));
          if (is_empty) {
            GG->hotcount[hot_idx] = (HotCount)(56u * HOTCOUNT_LOOP);
            return NULL;
          }
        }
      }
      GG->hotcount[hot_idx] = 0;
      return pc_ptr;
    }
    if ((uint32_t)cur_op == interp_op)
      return NULL;
    return pc_ptr;
  }
}

/* Leaf Direct-Bridge predicate fold on `BC_CALLT + BC_RETM`! */
static const BCIns *mjit_h_predicate(lua_State *L, TValue *base, const BCIns *pc)
{
  uint32_t ra = bc_a(*pc);
  global_State *g = G(L);
  GCfunc *fn = funcV(&base[ra]);
  const SJDirectEntry *de;
  cTValue *mt;
  GCudata *ud;
  GCstr *key;
  const char *pay;
  void *tp;
  int32_t rc;
  if (!g->sj_mjit_active || g->hookmask || !L->cframe ||
      cframe_canyield(L->cframe) || gcref(L->openupval) ||
      mref(fn->c.pc, const BCIns) != &g->bc_cfunc_ext ||
      bc_op(g->bc_cfunc_ext) != BC_FUNCC || !tvisudata(&base[ra + 2]))
    return pc;
  de = sj_direct_lookup(g, fn);
  if (!de || de->ret_kind != SJ_DRET_BOOL || !(de->flags & SJ_DCALL_PURE_READ) ||
      de->nlua_args != 1 || de->nnative_args != 1 ||
      de->arg_kinds[0] != SJ_DARG_SELF_THIS)
    return pc;
  mjit_sync(L, base, pc + 1);
  ud = udataV(&base[ra + 2]);
  key = lj_str_new(L, de->ud_mt_name, de->ud_mt_len);
  mt = lj_tab_getstr(tabV(&g->registrytv), key);
  if (!mt || !tvistab(mt) || tabref(ud->metatable) != tabV(mt) ||
      ud->len < de->min_ud_len)
    return pc;
  pay = (const char *)uddata(ud);
  if (de->expected_tag &&
      memcmp(pay + de->tag_ofs, &de->expected_tag, sizeof(void *)) != 0)
    return pc;
  memcpy(&tp, pay + de->this_ofs, sizeof(tp));
  if (!tp) return pc;
  rc = ((int32_t (*)(void *))de->native_fn)(tp);
  if (rc < 0) return pc;
  setboolV(base, rc != 0);
  return NULL;
}

/* Fast in-place close for current-white open upvalues; C fallback during GC. */
static void mjit_h_closeuv_fast(lua_State *L, TValue *level)
{
  global_State *g = G(L);
  uint8_t cur_white = g->gc.currentwhite & LJ_GC_WHITES;
  GCobj *o;
  while ((o = gcref(L->openupval)) != NULL) {
    GCupval *uv = gco2uv(o);
    if (uvval(uv) < level)
      return;
    if (LJ_UNLIKELY((uv->marked & (LJ_GC_WHITES | LJ_GC_BLACK)) != cur_white)) {
      lj_func_closeuv(L, level);
      return;
    }
    setgcrefr(L->openupval, uv->nextgc);
    {
      GCupval *prev = uvprev(uv);
      GCupval *next = uvnext(uv);
      setgcrefp(next->prev, prev);
      setgcrefp(prev->next, next);
    }
    uv->tv.u64 = uvval(uv)->u64;
    setmref(uv->v, &uv->tv);
    uv->closed = 1;
    setgcrefr(uv->nextgc, g->gc.root);
    setgcref(g->gc.root, obj2gco(uv));
    g->gcgen.young_objs++;
  }
}

static void mjit_h_tailcall_rec(lua_State *L, TValue *base)
{
  L->base = base;
  sj_tailcall_record(L, base);
}

static void mjit_h_fnew_fast(lua_State *L, TValue *base, uint32_t ra,
                             uint32_t rd, const BCIns *pc_next)
{
  mjit_h_fnew(L, base, ra, rd, pc_next);
}

static void mjit_h_tnew_fast(lua_State *L, TValue *base, uint32_t ra,
                             uint32_t rd, const BCIns *pc_next)
{
  mjit_h_tnew(L, base, ra, rd, pc_next);
}

static void mjit_h_tdup_fast(lua_State *L, TValue *base, uint32_t ra,
                             uint32_t rd, const BCIns *pc_next)
{
  mjit_h_tdup(L, base, ra, rd, pc_next);
}
