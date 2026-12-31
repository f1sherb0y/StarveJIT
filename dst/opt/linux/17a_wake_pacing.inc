/* Opt 20C/26C. The sleeping bit is already observable here. Run the Lua
   transition synchronously unless the live entity proves it to be a no-op.
   Even a one-frame delay can lose a wake if the entity sleeps or despawns. */
typedef void (*em_wall_update_fn)(void *mgr, float dt);
static em_wall_update_fn g_orig_em_wall_update = NULL;
static int g_sim_update_clock_hooked = 0;

/* cGame, cEntityManager update-list, RakNet Replica3/SerializeParameters & network vtable ABI */
#define SJ_GAME_LIN_OFF_RUN_STATE               0x038u /* uint32_t cGame run state (0x1b2608) */
#define SJ_EM_LIN_OFF_PAUSE_UPDATE_LISTS_BEGIN  0x090u /* cEntityManager::mPauseUpdateLists.begin */
#define SJ_EM_LIN_OFF_PAUSE_UPDATE_LISTS_END    0x098u /* cEntityManager::mPauseUpdateLists.end */
#define SJ_COMP_UPD_LIST_LIN_OFF_AWAKE_VEC      0x020u /* SjGccVec mAwakeComps (0x1b2614) */
#define SJ_COMP_UPD_LIST_LIN_OFF_BATCH_FN       0x038u /* void (*)(float dt) batch wall update */
#define SJ_COMP_UPD_LIST_LIN_OFF_USE_AWAKE      0x040u /* uint8_t mUseAwakeOnly */
#define SJ_COMP_LIN_VOFF_WALL_UPDATE            0x010u /* vtbl byte off: WallUpdate */
#define SJ_COMP_LIN_VOFF_UPDATE                 0x018u /* vtbl byte off: Update */
#define SJ_COMP_LIN_VOFF_PAUSE_UPDATE           0x030u /* vtbl byte off: PauseUpdate */
#define SJ_COMP_LIN_VSLOT_GET_NET_IF            17u    /* vtbl[0x88 / 8]: GetNetworkInterface */
#define SJ_NETIF_LIN_VSLOT_USES_U32_SIZE        19u    /* vtbl[0x98 / 8]: Uses32BitSize */
#define SJ_NETIF_LIN_VSLOT_SERIALIZE            20u    /* vtbl[0xa0 / 8]: Serialize */
#define SJ_NETIF_LIN_VSLOT_POST_SERIALIZE       22u    /* vtbl[0xb0 / 8]: PostSerialize */
#define SJ_NM_LIN_OFF_SHUTTING_DOWN             0x2d0u /* uint8_t NetworkManager::mShuttingDown */
#define SJ_RAK_BS_LIN_OFF_READ_OFF              0x008u /* uint32_t BitStream::readOffset (0x2ecde0) */
#define SJ_RAK_REPLICA3_LIN_OFF_NETID           0x008u /* uint64_t NetworkIDObject::networkID */
#define SJ_RAK_REPLICA3_LIN_OFF_FORCE_SEND      0x178u /* uint8_t Replica3::forceSendUntilNextUpdate */
#define SJ_RAK_SERPARAM_LIN_OFF_RELIABILITY     0x134u /* uint32_t SerializeParameters::pro[0].reliability */
#define SJ_RAK_SERPARAM_LIN_OFF_ORDER_CHAN      0x13cu /* uint32_t SerializeParameters::pro[0].orderingChannel */
#define SJ_RAK_SERPARAM_LIN_OFF_WHEN_LAST_SER   0x150u /* uint64_t SerializeParameters::whenLastSerialized */
#define SJ_ENT_LIN_OFF_PREV_SER_TAGS_VEC        0x170u /* const SjGccVec* mPrevSerializedTags (0x1aa7e0) */
#define SJ_NETCOMP_LIN_VTBL_OFF_REPLICA3        0x150UL /* Replica3 secondary vtable inside cNetworkComponent */
#define SJ_REPLICA3_LIN_VOFF_GET_NETID          0x020UL
#define SJ_REPLICA3_LIN_VOFF_QUERY_SER          0x0a0UL
#define SJ_REPLICA3_LIN_VOFF_POST_SER           0x0a8UL
#define SJ_REPLICA3_LIN_VOFF_SERIALIZE          0x0b0UL

#if defined(STARVEJIT_OPT_UNIT_TEST) || defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
SJ_OPT_API int sj_entity_sleep_skip_decide(int stock_ok, int has_any_field,
                                           int has_sleep_listener,
                                           int comps_no_sleep)
{
  return sj_common_entity_sleep_skip_decide(stock_ok, has_any_field,
                                            has_sleep_listener, comps_no_sleep);
}
#endif

SJ_OPT_API int sj_wake_skip_clear_pending_decide(int stock_ok, int mt_no_newindex,
                                                 int has_any_field, int has_ev,
                                                 int comps_no_wake)
{
  return sj_common_wake_skip_clear_pending_decide(stock_ok, mt_no_newindex,
                                                  has_any_field, has_ev, comps_no_wake);
}

#if defined(STARVEJIT_OPT_UNIT_TEST) || defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
enum {
  SJ_WKK_SG = 0,
  SJ_WKK_BRAIN,
  SJ_WKK_BRAINFN,
  SJ_WKK_BRAIN_DIS,
  SJ_WKK_EMITTER,
  SJ_WKK_ON_WAKE,
  SJ_WKK_ON_SLEEP,
  SJ_WKK_SLEEP_PEND,
  SJ_WKK_PUSH_EV,
  SJ_WKK_PUSH_EV_INT,
  SJ_WKK_EN_BRAIN,
  SJ_WKK_DIS_BRAIN,
  SJ_WKK_IN_LIMBO,
  SJ_WKK_EV_LISTENERS,
  SJ_WKK_ENTITYWAKE,
  SJ_WKK_ENTITYSLEEP,
  SJ_WKK_COMPONENTS,
  SJ_WKK_INDEX,
  SJ_WKK_UNDER,
  SJ_WKK_ENTITYSCRIPT,
  SJ_WKK_NEWINDEX,
  SJ_WKK_METATABLE,
  SJ_WKK_ENTS,
  SJ_WKK_COUNT
};

static lua_State    *g_wk_keys_L = NULL;
static global_State *g_wk_keys_g = NULL;
static int           g_wk_key_refs[SJ_WKK_COUNT];
static const GCstr  *g_wk_key_gstrs[SJ_WKK_COUNT];
static int           g_wk_keys_ready = 0;

static void sj_wk_keys_ensure(lua_State *L)
{
  static const char *const k_names[SJ_WKK_COUNT] = {
    "sg", "brain", "brainfn", "_braindisabled", "emitter",
    "OnEntityWake", "OnEntitySleep", "sleepstatepending",
    "PushEvent", "PushEvent_Internal",
    "_EnableBrain_Internal", "_DisableBrain_Internal", "IsInLimbo",
    "event_listeners", "entitywake", "entitysleep",
    "components", "__index", "_", "EntityScript", "__newindex", "__metatable",
    "Ents"
  };
  int i;
  if (L != g_wk_keys_L || G(L) != g_wk_keys_g) {
    g_wk_keys_L = L;
    g_wk_keys_g = G(L);
    g_wk_keys_ready = 0;
    for (i = 0; i < SJ_WKK_COUNT; i++) {
      g_wk_key_refs[i] = LUA_NOREF;
      g_wk_key_gstrs[i] = NULL;
    }
  }
  if (g_wk_keys_ready || !lua_checkstack(L, 4))
    return;
  {
    SjFlushWakeBatch *saved_b = g_flush_wake_batch;
    g_flush_wake_batch = NULL;
    for (i = 0; i < SJ_WKK_COUNT; i++) {
      lua_pushstring(L, k_names[i]);
      g_wk_key_gstrs[i] = tvisstr(L->top - 1) ? strV(L->top - 1) : NULL;
      g_wk_key_refs[i] = luaL_ref(L, LUA_REGISTRYINDEX);
    }
    g_flush_wake_batch = saved_b;
    if (saved_b)
      sj_flush_batch_invalidate_lua();
  }
  g_wk_keys_ready = 1;
}

static int sj_wk_check_comp_no_method_gctab(const GCtab *comp,
                                            const GCstr *s_method,
                                            const void *class_idx_ptr,
                                            const void **mt_ptrs,
                                            uint8_t *mt_states,
                                            uint32_t *mt_gen,
                                            uint32_t epoch)
{
  const GCstr *s_idx   = g_wk_key_gstrs[SJ_WKK_INDEX];
  const GCstr *s_under = g_wk_key_gstrs[SJ_WKK_UNDER];
  const GCtab *mt;
  cTValue *v;
  uint32_t slot = 0u;
  uint8_t st;
  int use_cache = (mt_ptrs != NULL && mt_states != NULL && mt_gen != NULL);

  /* 1. Direct raw field on component instance. */
  v = sj_lj_tab_getstr_fast(comp, s_method);
  if (v && !tvisnil(v))
    return 0;

  /* 2. Check metatable (with 256-slot epoch-tagged per-flush MT cache). */
  mt = tabref(comp->metatable);
  if (!mt)
    return 1;

  if (use_cache) {
    slot = (uint32_t)((((uintptr_t)mt >> 4) ^ ((uintptr_t)mt >> 12)) &
                      (SJ_PW_MT_CACHE_SIZE - 1u));
    if (mt_gen[slot] == epoch && mt_ptrs[slot] == (const void *)mt && mt_states[slot] != 0u) {
      st = mt_states[slot];
      if (st == SJ_COMP_MT_SAFE) return 1;
      if (st == SJ_COMP_MT_UNSAFE) return 0;
      /* st == SJ_COMP_MT_PROP: property class (__index == class_idx_ptr);
         verify comp._ is a table (A-16) and lacks s_method. */
      if (!s_under) return 0;
      v = sj_lj_tab_getstr_fast(comp, s_under);
      if (!v || !tvistab(v)) return 0;
      {
        const GCtab *u = tabV(v);
        if (tabref(u->metatable) != NULL) return 0;
        v = sj_lj_tab_getstr_fast(u, s_method);
        if (v && !tvisnil(v)) return 0;
      }
      return 1;
    }
  }

  /* Slow MT inspection (once per component class per FlushPendingEntities epoch). */
  if (!s_idx)
    return 0;
  {
    const GCtab *cur_mt = mt;
    int depth;
    for (depth = 0; depth < 8 && cur_mt != NULL; depth++) {
      cTValue *idx_tv = sj_lj_tab_getstr_fast(cur_mt, s_idx);
      if (!idx_tv || tvisnil(idx_tv)) {
        if (use_cache) {
          mt_ptrs[slot] = (const void *)mt;
          mt_states[slot] = SJ_COMP_MT_SAFE;
          mt_gen[slot] = epoch;
        }
        return 1;
      }
      if (tvistab(idx_tv)) {
        const GCtab *it = tabV(idx_tv);
        cTValue *mv = sj_lj_tab_getstr_fast(it, s_method);
        if (mv && !tvisnil(mv)) {
          if (use_cache) {
            mt_ptrs[slot] = (const void *)mt;
            mt_states[slot] = SJ_COMP_MT_UNSAFE;
            mt_gen[slot] = epoch;
          }
          return 0;
        }
        if (it == cur_mt) {
          /* 2A-04: Self-indexing mt (mt.__index == mt) can still inherit via
             getmetatable(mt).__index (mirroring vm/src/lj_api.c:2381-2386,
             cold cache-miss path only; zero cache-hit cost!). */
          const GCtab *mtmt = tabref(cur_mt->metatable);
          if (mtmt) {
            cTValue *midx = sj_lj_tab_getstr_fast(mtmt, s_idx);
            if (midx && !tvisnil(midx)) {
              if (use_cache) {
                mt_ptrs[slot] = (const void *)mt;
                mt_states[slot] = SJ_COMP_MT_UNSAFE;
                mt_gen[slot] = epoch;
              }
              return 0;
            }
          }
          if (use_cache) {
            mt_ptrs[slot] = (const void *)mt;
            mt_states[slot] = SJ_COMP_MT_SAFE;
            mt_gen[slot] = epoch;
          }
          return 1;
        }
        cur_mt = tabref(it->metatable);
        continue;
      }
      if (depth == 0 && tvisfunc(idx_tv) && class_idx_ptr != NULL &&
          (const void *)funcV(idx_tv) == class_idx_ptr) {
        const GCstr *s_mtbl = g_wk_key_gstrs[SJ_WKK_METATABLE];
        cTValue *mv;
        if (!s_mtbl) {
          if (use_cache) {
            mt_ptrs[slot] = (const void *)mt;
            mt_states[slot] = SJ_COMP_MT_UNSAFE;
            mt_gen[slot] = epoch;
          }
          return 0;
        }
        mv = sj_lj_tab_getstr_fast(cur_mt, s_mtbl);
        if (mv && !tvisnil(mv)) {
          if (use_cache) {
            mt_ptrs[slot] = (const void *)mt;
            mt_states[slot] = SJ_COMP_MT_UNSAFE;
            mt_gen[slot] = epoch;
          }
          return 0;
        }
        mv = sj_lj_tab_getstr_fast(cur_mt, s_method);
        if (mv && !tvisnil(mv)) {
          if (use_cache) {
            mt_ptrs[slot] = (const void *)mt;
            mt_states[slot] = SJ_COMP_MT_UNSAFE;
            mt_gen[slot] = epoch;
          }
          return 0;
        }
        {
          const GCtab *mtmt = tabref(cur_mt->metatable);
          if (mtmt) {
            cTValue *midx = sj_lj_tab_getstr_fast(mtmt, s_idx);
            if (midx && !tvisnil(midx)) {
              if (use_cache) {
                mt_ptrs[slot] = (const void *)mt;
                mt_states[slot] = SJ_COMP_MT_UNSAFE;
                mt_gen[slot] = epoch;
              }
              return 0;
            }
          }
        }
        if (use_cache) {
          mt_ptrs[slot] = (const void *)mt;
          mt_states[slot] = SJ_COMP_MT_PROP;
          mt_gen[slot] = epoch;
        }
        if (!s_under) return 0;
        v = sj_lj_tab_getstr_fast(comp, s_under);
        if (!v || !tvistab(v)) return 0;
        {
          const GCtab *u = tabV(v);
          if (tabref(u->metatable) != NULL) return 0;
          v = sj_lj_tab_getstr_fast(u, s_method);
          if (v && !tvisnil(v)) return 0;
        }
        return 1;
      }
      /* Unknown __index function/type -> indeterminate (run Lua). */
      if (use_cache) {
        mt_ptrs[slot] = (const void *)mt;
        mt_states[slot] = SJ_COMP_MT_UNSAFE;
        mt_gen[slot] = epoch;
      }
      return 0;
    }
  }
  if (use_cache) {
    mt_ptrs[slot] = (const void *)mt;
    mt_states[slot] = SJ_COMP_MT_UNSAFE;
    mt_gen[slot] = epoch;
  }
  return 0;
}

static int sj_wk_check_components_table_gctab(const GCtab *comps,
                                              const GCstr *s_method,
                                              const void *class_idx_ptr,
                                              const void **mt_ptrs,
                                              uint8_t *mt_states,
                                              uint32_t *mt_gen,
                                              uint32_t epoch)
{
  uint32_t i, asz, hm;
  if (!comps)
    return 1;
  if (tabref(comps->metatable) != NULL)
    return 0;
#if defined(STARVEJIT) && LJ_GC64
  if (sj_tab_is_shaped(comps)) {
    const SJShape *sh = sj_tab_shape(comps);
    const TValue *slots = tvref(comps->array);
    uint32_t nk = (uint32_t)sh->nkeys;
    for (i = 0; i < nk; i++) {
      if (tvisnil(&slots[i])) continue;
      if (!tvistab(&slots[i])) return 0;
      if (!sj_wk_check_comp_no_method_gctab(tabV(&slots[i]), s_method,
                                            class_idx_ptr, mt_ptrs, mt_states,
                                            mt_gen, epoch))
        return 0;
    }
    return 1;
  }
#endif
  asz = comps->asize;
  if (asz > 0) {
    const TValue *arr = tvref(comps->array);
    for (i = 0; i < asz; i++) {
      if (tvisnil(&arr[i])) continue;
      if (!tvistab(&arr[i])) return 0;
      if (!sj_wk_check_comp_no_method_gctab(tabV(&arr[i]), s_method,
                                            class_idx_ptr, mt_ptrs, mt_states,
                                            mt_gen, epoch))
        return 0;
    }
  }
  hm = comps->hmask;
  {
    const Node *nd = noderef(comps->node);
    for (i = 0; i <= hm; i++) {
      if (tvisnil(&nd[i].val)) continue;
      if (!tvistab(&nd[i].val)) return 0;
      if (!sj_wk_check_comp_no_method_gctab(tabV(&nd[i].val), s_method,
                                            class_idx_ptr, mt_ptrs, mt_states,
                                            mt_gen, epoch))
        return 0;
    }
  }
  return 1;
}
#endif /* STARVEJIT_OPT_UNIT_TEST || STARVEJIT_HAS_ENTITY_SKIP_PROBES */

#if defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
static const GCtab *sj_flush_get_ents_gctab(lua_State *L)
{
  SjFlushWakeBatch *b = g_flush_wake_batch;
  if (b && b->L == (void *)L && b->ents_verified != 0) {
    if (b->ents_verified < 0)
      return NULL;
    if (g_flush_ents_L == L && g_flush_ents_ptr != NULL)
      return (const GCtab *)g_flush_ents_ptr;
  }
  if (!b && g_wk_keys_ready && g_wk_keys_L == L &&
      g_wk_key_gstrs[SJ_WKK_ENTS] != NULL) {
    const GCtab *env = tabref(L->env);
    cTValue *etv = env ? sj_lj_tab_getstr_fast(env, g_wk_key_gstrs[SJ_WKK_ENTS]) : NULL;
    return (etv && tvistab(etv)) ? tabV(etv) : NULL;
  }
  if (!sj_flush_push_ents(L))
    return NULL;
  {
    const GCtab *t = (const GCtab *)lua_topointer(L, -1);
    lua_pop(L, 1);
    return t;
  }
}
#endif

#if defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES) && defined(STARVEJIT_HAS_R12_TABLE_HELPERS)
static lua_State    *g_es_stock_L = NULL;
static global_State *g_es_stock_g = NULL;
static const void   *g_es_stock_sleep_fn = NULL;
static const void   *g_es_stock_push_ev_fn = NULL;
static const void   *g_es_stock_push_ev_int_fn = NULL;
static const void   *g_es_stock_disable_brain_fn = NULL;
static const void   *g_es_stock_es_mt = NULL;
static const GCtab  *g_es_g_tab = NULL;
static const GCstr  *g_es_on_sleep_str = NULL;
static int           g_es_on_sleep_ref = LUA_NOREF;

static int sj_es_class_fields_nil_lua(lua_State *L, int es_idx)
{
  static const int k_cls_nil_ids[6] = {
    SJ_WKK_EV_LISTENERS, SJ_WKK_SG, SJ_WKK_BRAIN,
    SJ_WKK_BRAINFN, SJ_WKK_BRAIN_DIS, SJ_WKK_EMITTER
  };
  int i;
  for (i = 0; i < 6; i++) {
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_wk_key_refs[k_cls_nil_ids[i]]);
    lua_rawget(L, es_idx);
    if (!lua_isnil(L, -1)) {
      lua_pop(L, 1);
      return 0;
    }
    lua_pop(L, 1);
  }
  return 1;
}

static inline int sj_es_class_fields_nil_gctab(const GCtab *es)
{
  static const int k_cls_nil_ids[6] = {
    SJ_WKK_EV_LISTENERS, SJ_WKK_SG, SJ_WKK_BRAIN,
    SJ_WKK_BRAINFN, SJ_WKK_BRAIN_DIS, SJ_WKK_EMITTER
  };
  int i;
  for (i = 0; i < 6; i++) {
    cTValue *v = sj_lj_tab_getstr_fast(es, g_wk_key_gstrs[k_cls_nil_ids[i]]);
    if (v && !tvisnil(v))
      return 0;
  }
  return 1;
}

static int sj_verify_stock_entity_sleep(lua_State *L)
{
  int top = lua_gettop(L);
  int es_idx;
  int ok = 0;

  if (G(L) != g_es_stock_g || L != g_es_stock_L) {
    g_es_stock_L = L;
    g_es_stock_g = G(L);
    g_es_stock_sleep_fn = NULL;
    g_es_stock_push_ev_fn = NULL;
    g_es_stock_push_ev_int_fn = NULL;
    g_es_stock_disable_brain_fn = NULL;
    g_es_stock_es_mt = NULL;
    g_es_verified_ok = 0;
    g_es_g_tab = NULL;
    g_es_on_sleep_str = NULL;
    g_es_on_sleep_ref = LUA_NOREF;
  }

  /* R4 P0-1: Pre-intern all verification keys FIRST (with g_flush_wake_batch
     suspended) so all subsequent lookups use registry refs with 0 lj_gc_check. */
  sj_wk_keys_ensure(L);
  if (!g_wk_keys_ready || !lua_checkstack(L, 6))
    goto done;

  /* R3 P1-6 / P2-13 + R4 P1-3: Rawget + verify closure env == thread env. */
  lua_rawgeti(L, LUA_REGISTRYINDEX, g_wk_key_refs[SJ_WKK_ON_SLEEP]);
  lua_rawget(L, LUA_GLOBALSINDEX);
  if (!lua_isfunction(L, -1) ||
      tabref(funcV(L->top - 1)->c.env) != tabref(L->env) ||
      !sj_verify_fn_source(L, -1, "scripts/mainfunctions.lua", &g_es_stock_sleep_fn))
    goto done;

  lua_rawgeti(L, LUA_REGISTRYINDEX, g_wk_key_refs[SJ_WKK_ENTITYSCRIPT]);
  lua_rawget(L, LUA_GLOBALSINDEX);
  if (!lua_istable(L, -1))
    goto done;
  es_idx = lua_gettop(L);

  /* R3 P1-7: Verify rawget(EntityScript, "__index") == EntityScript and no
     parent metatable __index so raw inst-field probes cannot miss overrides. */
  lua_rawgeti(L, LUA_REGISTRYINDEX, g_wk_key_refs[SJ_WKK_INDEX]);
  lua_rawget(L, es_idx);
  if (!lua_rawequal(L, -1, es_idx))
    goto done;
  lua_pop(L, 1);

  if (lua_getmetatable(L, es_idx)) {
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_wk_key_refs[SJ_WKK_INDEX]);
    lua_rawget(L, -2);
    if (!lua_isnil(L, -1))
      goto done;
    lua_pop(L, 2);
  }

  /* R4 P1-1: Reject non-nil EntityScript.__newindex completely (even when raw
     inst.sleepstatepending is nil, Lua 5.1 invokes __newindex on `t.k = nil`). */
  lua_rawgeti(L, LUA_REGISTRYINDEX, g_wk_key_refs[SJ_WKK_NEWINDEX]);
  lua_rawget(L, es_idx);
  if (!lua_isnil(L, -1))
    goto done;
  g_es_stock_es_mt = lua_topointer(L, es_idx);
  lua_pop(L, 1);

  lua_rawgeti(L, LUA_REGISTRYINDEX, g_wk_key_refs[SJ_WKK_ON_SLEEP]);
  lua_rawget(L, es_idx);
  if (!lua_isnil(L, -1))
    goto done;
  lua_pop(L, 1);

  if (!sj_es_class_fields_nil_lua(L, es_idx))
    goto done;

  lua_rawgeti(L, LUA_REGISTRYINDEX, g_wk_key_refs[SJ_WKK_PUSH_EV]);
  lua_rawget(L, es_idx);
  if (!sj_verify_fn_source(L, -1, "scripts/entityscript.lua", &g_es_stock_push_ev_fn))
    goto done;
  lua_pop(L, 1);

  lua_rawgeti(L, LUA_REGISTRYINDEX, g_wk_key_refs[SJ_WKK_PUSH_EV_INT]);
  lua_rawget(L, es_idx);
  if (!sj_verify_fn_source(L, -1, "scripts/entityscript.lua", &g_es_stock_push_ev_int_fn))
    goto done;
  lua_pop(L, 1);

  lua_rawgeti(L, LUA_REGISTRYINDEX, g_wk_key_refs[SJ_WKK_DIS_BRAIN]);
  lua_rawget(L, es_idx);
  if (!sj_verify_fn_source(L, -1, "scripts/entityscript.lua", &g_es_stock_disable_brain_fn))
    goto done;

  g_es_on_sleep_str = g_wk_key_gstrs[SJ_WKK_ON_SLEEP];
  g_es_on_sleep_ref = g_wk_key_refs[SJ_WKK_ON_SLEEP];
  g_es_g_tab = tabref(L->env);
  g_es_verified_ok = 1;
  ok = 1;
done:
  if (!ok) {
    g_es_stock_es_mt = NULL;
    g_es_g_tab = NULL;
    g_es_verified_ok = -1;
  }
  lua_settop(L, top);
  return ok;
}

/* Opt 54A + Opt 59B-2: C-level no-op OnEntitySleep fast-skip at 0x1aa750
   (handles sleepstatepending=true by clearing it directly on GCtab*!). */
static int sj_try_skip_on_entity_sleep(const uint8_t *sim, uint32_t guid)
{
  static const char *const k_sleep_fields[10] = {
    "sg", "brain", "brainfn", "_braindisabled",
    "emitter", "OnEntitySleep", "sleepstatepending",
    "PushEvent", "PushEvent_Internal", "_DisableBrain_Internal"
  };
  lua_State *L = (lua_State *)sj_abi_rd_ptr(sim, SJ_SIM_OFF_LUA_STATE);
  SjFlushWakeBatch *b = g_flush_wake_batch;
  int top, skip = 0;
  if (!L) return 0;

  if (b && b->L == (void *)L && b->es_verified != 0) {
    if (b->es_verified < 0)
      return 0;
    if (b->es_recheck) {
      /* 2A-05: Re-verify EntityScript methods as well as _G.OnEntitySleep. */
      if (!sj_verify_stock_entity_sleep(L)) {
        b->es_verified = -1;
        b->ents_verified = 0;
        sj_pw_mt_cache_invalidate_global();
        return 0;
      }
      b->es_recheck = 0;
    }
  } else if (g_opt_sleep_findents_r26 && !b && G(L) == g_es_stock_g &&
             g_es_verified_ok != 0) {
    /* Opt 69D-1 + 2A-05: O(1) GCtab verification cache for out-of-batch sleeps
       (e.g. SetParent(nil)) checking BOTH _G.OnEntitySleep AND EntityScript methods
       with zero Lua C-API calls or lua_getinfo. */
    if (g_es_verified_ok < 0)
      return 0;
    if (g_es_g_tab && g_es_g_tab == tabref(L->env) &&
        g_es_on_sleep_str && g_es_stock_sleep_fn &&
        g_es_stock_es_mt && g_wk_keys_ready && g_wk_keys_L == L) {
      int fast_ok = 0;
      cTValue *fv = sj_lj_tab_getstr_fast(g_es_g_tab, g_es_on_sleep_str);
      if (fv && tvisfunc(fv) && (const void *)funcV(fv) == g_es_stock_sleep_fn &&
          tabref(funcV(fv)->c.env) == g_es_g_tab) {
        cTValue *esv = sj_lj_tab_getstr_fast(g_es_g_tab, g_wk_key_gstrs[SJ_WKK_ENTITYSCRIPT]);
        if (esv && tvistab(esv) && (const void *)tabV(esv) == g_es_stock_es_mt) {
          const GCtab *es = tabV(esv);
          const GCtab *es_mt = tabref(es->metatable);
          cTValue *es_midx = es_mt ? sj_lj_tab_getstr_fast(es_mt, g_wk_key_gstrs[SJ_WKK_INDEX]) : NULL;
          if (!es_midx || tvisnil(es_midx)) {
            cTValue *v_idx = sj_lj_tab_getstr_fast(es, g_wk_key_gstrs[SJ_WKK_INDEX]);
            cTValue *v_ni = sj_lj_tab_getstr_fast(es, g_wk_key_gstrs[SJ_WKK_NEWINDEX]);
            cTValue *v_os = sj_lj_tab_getstr_fast(es, g_wk_key_gstrs[SJ_WKK_ON_SLEEP]);
            cTValue *v_pe = sj_lj_tab_getstr_fast(es, g_wk_key_gstrs[SJ_WKK_PUSH_EV]);
            cTValue *v_pi = sj_lj_tab_getstr_fast(es, g_wk_key_gstrs[SJ_WKK_PUSH_EV_INT]);
            cTValue *v_db = sj_lj_tab_getstr_fast(es, g_wk_key_gstrs[SJ_WKK_DIS_BRAIN]);
            if (v_idx && tvistab(v_idx) && tabV(v_idx) == es &&
                (!v_ni || tvisnil(v_ni)) &&
                (!v_os || tvisnil(v_os)) &&
                sj_es_class_fields_nil_gctab(es) &&
                v_pe && tvisfunc(v_pe) && (const void *)funcV(v_pe) == g_es_stock_push_ev_fn &&
                v_pi && tvisfunc(v_pi) && (const void *)funcV(v_pi) == g_es_stock_push_ev_int_fn &&
                v_db && tvisfunc(v_db) && (const void *)funcV(v_db) == g_es_stock_disable_brain_fn) {
              fast_ok = 1;
            }
          }
        }
      }
      if (!fast_ok && !sj_verify_stock_entity_sleep(L)) {
        sj_pw_mt_cache_invalidate_global();
        return 0;
      }
    } else if (!sj_verify_stock_entity_sleep(L)) {
      return 0;
    }
  } else {
    int ok = sj_verify_stock_entity_sleep(L);
    if (b) {
      b->L = (void *)L;
      b->es_verified = ok ? 1 : -1;
      b->es_recheck = 0;
    }
    if (!ok)
      return 0;
  }

  /* Opt 59B-2: Zero-interning direct GCtab* check + sleepstatepending clear. */
  if (g_opt_empu_v4 && g_es_stock_es_mt != NULL && g_wk_keys_ready &&
      g_wk_keys_L == L) {
    const GCtab *ents_tab = sj_flush_get_ents_gctab(L);
    if (ents_tab) {
      cTValue *inst_tv = sj_lj_tab_getu32_fast(ents_tab, guid);
      if (inst_tv && tvistab(inst_tv)) {
        GCtab *inst = tabV(inst_tv);
        if ((const void *)tabref(inst->metatable) == g_es_stock_es_mt) {
          static const int k_es_ids[9] = {
            SJ_WKK_SG, SJ_WKK_BRAIN, SJ_WKK_BRAINFN, SJ_WKK_BRAIN_DIS,
            SJ_WKK_EMITTER, SJ_WKK_ON_SLEEP, SJ_WKK_PUSH_EV,
            SJ_WKK_PUSH_EV_INT, SJ_WKK_DIS_BRAIN
          };
          int i, has_any = 0, has_ev = 0, no_sleep = 0;
          cTValue *tv;
          for (i = 0; i < 9; i++) {
            tv = sj_lj_tab_getstr_fast(inst, g_wk_key_gstrs[k_es_ids[i]]);
            if (tv && !tvisnil(tv)) { has_any = 1; break; }
          }
          if (!has_any) {
            tv = sj_lj_tab_getstr_fast(inst, g_wk_key_gstrs[SJ_WKK_EV_LISTENERS]);
            if (tv && tvistruecond(tv)) {
              if (!tvistab(tv) || tabref(tabV(tv)->metatable) != NULL) {
                has_ev = 1;
              } else {
                cTValue *ev = sj_lj_tab_getstr_fast(tabV(tv), g_wk_key_gstrs[SJ_WKK_ENTITYSLEEP]);
                if (ev && tvistruecond(ev)) has_ev = 1;
              }
            }
          }
          if (!has_any && !has_ev) {
            tv = sj_lj_tab_getstr_fast(inst, g_wk_key_gstrs[SJ_WKK_COMPONENTS]);
            if (!tv || tvisnil(tv)) {
              /* 2A-03: Cold missing raw inst.components — bail if inst has metatable. */
              if (tabref(inst->metatable) == NULL)
                no_sleep = 1;
            } else if (tvistab(tv)) {
              const GCtab *comps = tabV(tv);
              if (tabref(comps->metatable) != NULL) {
                no_sleep = 0;
              } else if (sj_lj_tab_is_empty_fast(comps)) {
                no_sleep = 1;
              } else {
                sj_pw_ensure_state(L);
                if (!g_pw_class_idx_found)
                  sj_pw_discover_class_index_gctab(L, comps);
                no_sleep = sj_wk_check_components_table_gctab(
                    comps, g_wk_key_gstrs[SJ_WKK_ON_SLEEP], g_pw_class_idx_ptr,
                    b ? g_es_r12_mt_ptrs : NULL,
                    b ? g_es_r12_mt_states : NULL,
                    b ? g_es_r12_mt_gen : NULL,
                    g_es_r12_mt_epoch);
              }
            }
          }
          if (sj_wake_skip_clear_pending_decide(1, 1, has_any, has_ev, no_sleep)) {
            TValue *sp = (TValue *)sj_lj_tab_getstr_fast(inst, g_wk_key_gstrs[SJ_WKK_SLEEP_PEND]);
            if (sp && !tvisnil(sp))
              setnilV(sp);
            return 1;
          }
          return 0;
        }
        return 0;
      } else {
        return 0;
      }
    }
    return 0;
  }

  if (!g_es_stock_es_mt)
    return 0;
  top = lua_gettop(L);
  if (sj_flush_push_ents(L)) {
    int ents_idx = lua_gettop(L);
    const GCtab *ents_t = (const GCtab *)lua_topointer(L, ents_idx);
    cTValue *itv = sj_lj_tab_getu32_fast(ents_t, guid);
    if (itv && tvistab(itv) &&
        (const void *)tabref(tabV(itv)->metatable) == g_es_stock_es_mt) {
      int has_any = starvejit_table_has_any_nonzero_field(
          L, ents_idx, guid, k_sleep_fields, 10);
      if (has_any == 0) {
        int has_ev = starvejit_table_nested_has_key(
            L, ents_idx, guid, "event_listeners", "entitysleep");
        if (has_ev == 0) {
          int no_sleep;
          sj_pw_ensure_state(L);
          if (!g_pw_class_idx_found)
            sj_pw_discover_class_index(L, ents_idx, guid);
          if (b)
            sj_r12_api_mt_sync_epoch(g_es_r12_mt_states, sizeof(g_es_r12_mt_states),
                                     &g_es_r12_api_last_epoch);
          no_sleep = starvejit_check_components_no_field(
              L, ents_idx, guid, "OnEntitySleep", 13u,
              g_pw_class_idx_ptr,
              b ? g_es_r12_mt_ptrs : NULL,
              b ? g_es_r12_mt_states : NULL,
              SJ_PW_MT_CACHE_SIZE - 1u);
          skip = sj_entity_sleep_skip_decide(1, has_any, has_ev,
                                             (no_sleep == 1) ? 1 : 0);
        }
      }
    }
  }
  lua_settop(L, top);
  return skip;
}
#endif

static int sj_on_entity_sleep_intercept(void *ent)
{
  uint32_t guid;
  if (!ent)
    return 0;
  guid = SJ_ABI_RD(uint32_t, ent, SJ_ENT_OFF_GUID);

#if defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES) && defined(STARVEJIT_HAS_R12_TABLE_HELPERS)
  if (g_opt_spawn_entity_v2 && g_opt_event_wake_skip) {
    const uint8_t *sim = (const uint8_t *)sj_abi_rd_ptr(ent, SJ_ENT_OFF_SIM);
    if (sim && sj_try_skip_on_entity_sleep(sim, guid))
      return 1;
  }
#endif
#if defined(STARVEJIT_HAS_TABLE_HELPERS)
  g_ew_es_lua_ran_seq++;
  sj_flush_batch_invalidate_lua();
  g_flush_wake_batch = NULL;
#endif
  return 0;
}

#if defined(STARVEJIT_OPT_UNIT_TEST) || defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
SJ_OPT_API int sj_entity_wake_skip_decide(int stock_ok, int has_any_field,
                                          int has_wake_listener, int comps_empty)
{
  return sj_common_entity_wake_skip_decide(stock_ok, has_any_field,
                                           has_wake_listener, comps_empty);
}
#endif

#if defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
static lua_State    *g_ew_stock_L = NULL;
static global_State *g_ew_stock_g = NULL;
static const void   *g_ew_stock_wake_fn = NULL;
static const void   *g_ew_stock_push_ev_fn = NULL;
static const void   *g_ew_stock_push_ev_int_fn = NULL;
static const void   *g_ew_stock_enable_brain_fn = NULL;
static const void   *g_ew_stock_is_in_limbo_fn = NULL;
static const void   *g_ew_stock_es_mt = NULL;

static int sj_verify_stock_entity_wake(lua_State *L)
{
  int top = lua_gettop(L);
  int es_idx;
  int ok = 0;

  if (G(L) != g_ew_stock_g || L != g_ew_stock_L) {
    g_ew_stock_L = L;
    g_ew_stock_g = G(L);
    g_ew_stock_wake_fn = NULL;
    g_ew_stock_push_ev_fn = NULL;
    g_ew_stock_push_ev_int_fn = NULL;
    g_ew_stock_enable_brain_fn = NULL;
    g_ew_stock_is_in_limbo_fn = NULL;
    g_ew_stock_es_mt = NULL;
  }

  /* R4 P0-1: Pre-intern all verification keys FIRST (with g_flush_wake_batch
     suspended) so all subsequent lookups use registry refs with 0 lj_gc_check. */
  sj_wk_keys_ensure(L);
  if (!g_wk_keys_ready || !lua_checkstack(L, 6))
    goto done;

  /* R3 P1-6 / P2-13 + R4 P1-3: Rawget + verify closure env == thread env. */
  lua_rawgeti(L, LUA_REGISTRYINDEX, g_wk_key_refs[SJ_WKK_ON_WAKE]);
  lua_rawget(L, LUA_GLOBALSINDEX);
  if (!lua_isfunction(L, -1) ||
      tabref(funcV(L->top - 1)->c.env) != tabref(L->env) ||
      !sj_verify_fn_source(L, -1, "scripts/mainfunctions.lua", &g_ew_stock_wake_fn))
    goto done;

  lua_rawgeti(L, LUA_REGISTRYINDEX, g_wk_key_refs[SJ_WKK_ENTITYSCRIPT]);
  lua_rawget(L, LUA_GLOBALSINDEX);
  if (!lua_istable(L, -1))
    goto done;
  es_idx = lua_gettop(L);

  /* R3 P1-7: Verify rawget(EntityScript, "__index") == EntityScript and no
     parent metatable __index so raw inst-field probes cannot miss overrides. */
  lua_rawgeti(L, LUA_REGISTRYINDEX, g_wk_key_refs[SJ_WKK_INDEX]);
  lua_rawget(L, es_idx);
  if (!lua_rawequal(L, -1, es_idx))
    goto done;
  lua_pop(L, 1);

  if (lua_getmetatable(L, es_idx)) {
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_wk_key_refs[SJ_WKK_INDEX]);
    lua_rawget(L, -2);
    if (!lua_isnil(L, -1))
      goto done;
    lua_pop(L, 2);
  }

  /* R4 P1-1: Reject non-nil EntityScript.__newindex completely. */
  lua_rawgeti(L, LUA_REGISTRYINDEX, g_wk_key_refs[SJ_WKK_NEWINDEX]);
  lua_rawget(L, es_idx);
  if (!lua_isnil(L, -1))
    goto done;
  g_ew_stock_es_mt = lua_topointer(L, es_idx);
  lua_pop(L, 1);

  /* Verify EntityScript itself does not define a class-level OnEntityWake or data fields. */
  lua_rawgeti(L, LUA_REGISTRYINDEX, g_wk_key_refs[SJ_WKK_ON_WAKE]);
  lua_rawget(L, es_idx);
  if (!lua_isnil(L, -1))
    goto done;
  lua_pop(L, 1);

  if (!sj_es_class_fields_nil_lua(L, es_idx))
    goto done;

  lua_rawgeti(L, LUA_REGISTRYINDEX, g_wk_key_refs[SJ_WKK_PUSH_EV]);
  lua_rawget(L, es_idx);
  if (!sj_verify_fn_source(L, -1, "scripts/entityscript.lua", &g_ew_stock_push_ev_fn))
    goto done;
  lua_pop(L, 1);

  lua_rawgeti(L, LUA_REGISTRYINDEX, g_wk_key_refs[SJ_WKK_PUSH_EV_INT]);
  lua_rawget(L, es_idx);
  if (!sj_verify_fn_source(L, -1, "scripts/entityscript.lua", &g_ew_stock_push_ev_int_fn))
    goto done;
  lua_pop(L, 1);

  lua_rawgeti(L, LUA_REGISTRYINDEX, g_wk_key_refs[SJ_WKK_EN_BRAIN]);
  lua_rawget(L, es_idx);
  if (!sj_verify_fn_source(L, -1, "scripts/entityscript.lua", &g_ew_stock_enable_brain_fn))
    goto done;
  lua_pop(L, 1);

  lua_rawgeti(L, LUA_REGISTRYINDEX, g_wk_key_refs[SJ_WKK_IN_LIMBO]);
  lua_rawget(L, es_idx);
  if (!sj_verify_fn_source(L, -1, "scripts/entityscript.lua", &g_ew_stock_is_in_limbo_fn))
    goto done;

  g_ew_verified_ok = 1;
  ok = 1;
done:
  if (!ok) {
    g_ew_stock_es_mt = NULL;
    g_ew_verified_ok = -1;
  }
  lua_settop(L, top);
  return ok;
}

static int sj_try_skip_on_entity_wake(const uint8_t *sim, uint32_t guid)
{
  static const char *const k_wake_fields[11] = {
    "sg", "brain", "brainfn", "_braindisabled",
    "emitter", "OnEntityWake", "sleepstatepending",
    "PushEvent", "PushEvent_Internal", "_EnableBrain_Internal", "IsInLimbo"
  };
  lua_State *L = (lua_State *)sj_abi_rd_ptr(sim, SJ_SIM_OFF_LUA_STATE);
  SjFlushWakeBatch *b = g_flush_wake_batch;
  int top, skip = 0;
  if (!L) return 0;

  /* Opt 46A + Opt 51A: Verify stock OnEntityWake + EntityScript ONCE per
     FlushPendingEntities call; after Lua runs, cheaply re-check _G.OnEntityWake
     pointer before doing full re-verification. */
  if (b && b->L == (void *)L && b->ew_verified != 0) {
    if (b->ew_verified < 0)
      return 0;
    if (b->ew_recheck) {
      /* 2A-05: Re-verify EntityScript methods as well as _G.OnEntityWake. */
      if (!sj_verify_stock_entity_wake(L)) {
        b->ew_verified = -1;
        b->ents_verified = 0;
        sj_pw_mt_cache_invalidate_global();
        return 0;
      }
      b->ew_recheck = 0;
    }
  } else {
    int ok = sj_verify_stock_entity_wake(L);
    if (b) {
      b->L = (void *)L;
      b->ew_verified = ok ? 1 : -1;
      b->ew_recheck = 0;
    }
    if (!ok)
      return 0;
  }

  /* Opt 59B-2: Zero-interning direct GCtab* check + sleepstatepending clear!
     Skips all newly spawned classified/FX/stateless entities (where the ONLY
     effect of stock OnEntityWake is `inst.sleepstatepending = nil`). */
  if (g_opt_empu_v4 && g_ew_stock_es_mt != NULL && g_wk_keys_ready &&
      g_wk_keys_L == L) {
    const GCtab *ents_tab = (g_opt_empu_v7 && b && b->L == (void *)L &&
                             b->ents_verified == 1 && g_flush_ents_L == L &&
                             g_flush_ents_ptr != NULL)
        ? (const GCtab *)g_flush_ents_ptr
        : sj_flush_get_ents_gctab(L);
    if (ents_tab) {
      cTValue *inst_tv = sj_lj_tab_getu32_fast(ents_tab, guid);
      if (inst_tv && tvistab(inst_tv)) {
        GCtab *inst = tabV(inst_tv);
        if ((const void *)tabref(inst->metatable) == g_ew_stock_es_mt) {
          static const int k_ew_ids[10] = {
            SJ_WKK_SG, SJ_WKK_BRAIN, SJ_WKK_BRAINFN, SJ_WKK_BRAIN_DIS,
            SJ_WKK_EMITTER, SJ_WKK_ON_WAKE, SJ_WKK_PUSH_EV,
            SJ_WKK_PUSH_EV_INT, SJ_WKK_EN_BRAIN, SJ_WKK_IN_LIMBO
          };
          int i, has_any = 0, has_ev = 0, no_wake = 0;
          cTValue *tv;
          for (i = 0; i < 10; i++) {
            tv = sj_lj_tab_getstr_fast(inst, g_wk_key_gstrs[k_ew_ids[i]]);
            if (tv && !tvisnil(tv)) { has_any = 1; break; }
          }
          if (!has_any) {
            tv = sj_lj_tab_getstr_fast(inst, g_wk_key_gstrs[SJ_WKK_EV_LISTENERS]);
            if (tv && tvistruecond(tv)) {
              if (!tvistab(tv) || tabref(tabV(tv)->metatable) != NULL) {
                has_ev = 1;
              } else {
                cTValue *ev = sj_lj_tab_getstr_fast(tabV(tv), g_wk_key_gstrs[SJ_WKK_ENTITYWAKE]);
                if (ev && tvistruecond(ev)) has_ev = 1;
              }
            }
          }
          if (!has_any && !has_ev) {
            tv = sj_lj_tab_getstr_fast(inst, g_wk_key_gstrs[SJ_WKK_COMPONENTS]);
            if (!tv || tvisnil(tv)) {
              /* 2A-03: Cold missing raw inst.components — bail if inst has metatable. */
              if (tabref(inst->metatable) == NULL)
                no_wake = 1;
            } else if (tvistab(tv)) {
              const GCtab *comps = tabV(tv);
              if (tabref(comps->metatable) != NULL) {
                no_wake = 0;
              } else if (sj_lj_tab_is_empty_fast(comps)) {
                no_wake = 1;
              } else {
#ifdef STARVEJIT_HAS_R12_TABLE_HELPERS
                sj_pw_ensure_state(L);
                if (!g_pw_class_idx_found)
                  sj_pw_discover_class_index_gctab(L, comps);
                no_wake = sj_wk_check_components_table_gctab(
                    comps, g_wk_key_gstrs[SJ_WKK_ON_WAKE], g_pw_class_idx_ptr,
                    b ? g_ew_r12_mt_ptrs : NULL,
                    b ? g_ew_r12_mt_states : NULL,
                    b ? g_ew_r12_mt_gen : NULL,
                    g_ew_r12_mt_epoch);
#endif
              }
            }
          }
          if (sj_wake_skip_clear_pending_decide(1, 1, has_any, has_ev, no_wake)) {
            TValue *sp = (TValue *)sj_lj_tab_getstr_fast(inst, g_wk_key_gstrs[SJ_WKK_SLEEP_PEND]);
            if (sp && !tvisnil(sp))
              setnilV(sp);
            return 1;
          }
          return 0;
        }
        return 0;
      } else {
        return 0;
      }
    }
    return 0;
  }

  if (!g_ew_stock_es_mt)
    return 0;
  top = lua_gettop(L);
  if (sj_flush_push_ents(L)) {
    int ents_idx = lua_gettop(L);
    const GCtab *ents_t = (const GCtab *)lua_topointer(L, ents_idx);
    cTValue *itv = sj_lj_tab_getu32_fast(ents_t, guid);
    if (itv && tvistab(itv) &&
        (const void *)tabref(tabV(itv)->metatable) == g_ew_stock_es_mt) {
      int has_any = starvejit_table_has_any_nonzero_field(
          L, ents_idx, guid, k_wake_fields, 11);
      if (has_any == 0) {
        int has_ev = starvejit_table_nested_has_key(
            L, ents_idx, guid, "event_listeners", "entitywake");
        if (has_ev == 0) {
#ifdef STARVEJIT_HAS_R12_TABLE_HELPERS
          if (g_opt_empu_v2) {
            int no_wake;
            sj_pw_ensure_state(L);
            if (!g_pw_class_idx_found)
              sj_pw_discover_class_index(L, ents_idx, guid);
            if (b)
              sj_r12_api_mt_sync_epoch(g_ew_r12_mt_states, sizeof(g_ew_r12_mt_states),
                                       &g_ew_r12_api_last_epoch);
            no_wake = starvejit_check_components_no_field(
                L, ents_idx, guid, "OnEntityWake", 12u,
                g_pw_class_idx_ptr,
                b ? g_ew_r12_mt_ptrs : NULL,
                b ? g_ew_r12_mt_states : NULL,
                SJ_PW_MT_CACHE_SIZE - 1u);
            skip = sj_entity_wake_skip_decide(1, has_any, has_ev,
                                              (no_wake == 1) ? 1 : 0);
          } else
#endif
          {
            cTValue *ctv = (g_wk_keys_ready && g_wk_keys_L == L)
                ? sj_lj_tab_getstr_fast(tabV(itv), g_wk_key_gstrs[SJ_WKK_COMPONENTS])
                : NULL;
            if (ctv && tvistab(ctv) && tabref(tabV(ctv)->metatable) == NULL) {
              int comps_empty = starvejit_table_subtable_empty(
                  L, ents_idx, guid, "components");
              skip = sj_entity_wake_skip_decide(1, has_any, has_ev, comps_empty);
            }
          }
        }
      }
    }
  }
  lua_settop(L, top);
  return skip;
}

#if defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_R12_TABLE_HELPERS)
SJ_OPT_API int sj_opt_ut_try_skip_on_entity_mode(const uint8_t *sim, uint32_t guid,
                                                 int is_sleep, int in_batch,
                                                 int empu_v4, int empu_v2,
                                                 int reset_pw_class_idx,
                                                 int reset_wk_keys,
                                                 int *out_pw_class_found)
{
  lua_State *L = sim ? (lua_State *)sj_abi_rd_ptr(sim, SJ_SIM_OFF_LUA_STATE) : NULL;
  SjFlushWakeBatch batch;
  SjFlushWakeBatch *saved_b = g_flush_wake_batch;
  int saved_v4 = g_opt_empu_v4;
  int saved_v2 = g_opt_empu_v2;
  int rc;
  if (reset_pw_class_idx) {
    if (L && L == g_pw_L && g_pw_class_idx_ref != LUA_NOREF)
      luaL_unref(L, LUA_REGISTRYINDEX, g_pw_class_idx_ref);
    g_pw_class_idx_ref = LUA_NOREF;
    g_pw_class_idx_ptr = NULL;
    g_pw_class_idx_found = 0;
  }
  if (reset_wk_keys) {
    g_wk_keys_L = NULL;
    g_wk_keys_g = NULL;
    g_wk_keys_ready = 0;
    g_es_verified_ok = 0;
    g_ew_verified_ok = 0;
  }
  memset(&batch, 0, sizeof(batch));
  batch.L = (void *)L;
  g_flush_wake_batch = in_batch ? &batch : NULL;
  g_opt_empu_v4 = empu_v4;
  g_opt_empu_v2 = empu_v2;
  rc = is_sleep ? sj_try_skip_on_entity_sleep(sim, guid)
                : sj_try_skip_on_entity_wake(sim, guid);
  g_flush_wake_batch = saved_b;
  g_opt_empu_v4 = saved_v4;
  g_opt_empu_v2 = saved_v2;
  if (out_pw_class_found)
    *out_pw_class_found = g_pw_class_idx_found;
  return rc;
}
#endif
#endif

static int sj_on_entity_wake_intercept(void *ent)
{
  uint64_t t0 = __builtin_expect(g_opt_profile_cpp && g_prof_empu.active, 0)
                  ? sj_prof_now_ns() : 0;
  int skip = 0;
#if defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
  if (g_opt_event_wake_skip && ent) {
    const uint8_t *sim = (const uint8_t *)sj_abi_rd_ptr(ent, SJ_ENT_OFF_SIM);
    if (sim)
      skip = sj_try_skip_on_entity_wake(sim, SJ_ABI_RD(uint32_t, ent, SJ_ENT_OFF_GUID));
  }
#else
  (void)ent;
#endif
#if defined(STARVEJIT_HAS_TABLE_HELPERS)
  if (!skip) {
    g_ew_es_lua_ran_seq++;
    sj_flush_batch_invalidate_lua();
    g_flush_wake_batch = NULL;
  }
#endif
  if (__builtin_expect(t0 != 0, 0)) {
    g_prof_empu.ew_calls++;
    g_prof_empu.ns_ew_skip += sj_prof_now_ns() - t0;
    if (skip) g_prof_empu.ew_skip++; else g_prof_empu.ew_lua++;
  }
  return skip;
}

/* Opt 62C: Fast cEntityManager::Update (0x1b25b0) & WallUpdate (0x1b7300)
   skipping 30-40/42 no-op ComponentLists in O(1) + server Transform NULL-queue skip. */
typedef void (*em_update_fn)(void *mgr, float dt);
static em_update_fn g_orig_em_update = NULL;
static int g_em_wall_fast_ok = 0;

static void sj_em_update_hook(void *mgr, float dt)
{
  typedef void (*comp_upd_fn)(void *comp, float dt);
  uint8_t *m, *sim, *sim_state;
  uint32_t st;
  void **cl_it, **cl_end;
  void *noop_fn;
  size_t voff;

  if (!g_opt_em_update_r19 || !mgr) {
    g_orig_em_update(mgr, dt);
    return;
  }
  m = (uint8_t *)mgr;
  sim = (uint8_t *)sj_abi_rd_ptr(m, SJ_EM_OFF_SIM);
  sim_state = sim ? (uint8_t *)sj_abi_rd_ptr(sim, SJ_SIM_OFF_GAME_PTR) : NULL;
  if (!sim_state) {
    g_orig_em_update(mgr, dt);
    return;
  }
  st = SJ_ABI_RD(uint32_t, sim_state, SJ_GAME_LIN_OFF_RUN_STATE);
  if (st == 1u || st == 2u) {
    SJ_ABI_WR(uint8_t, m, SJ_EM_OFF_SLEEP_ON, 0u);
    cl_it  = sj_abi_vec_begin(m, SJ_EM_LIN_OFF_PAUSE_UPDATE_LISTS_BEGIN);
    cl_end = sj_abi_vec_end(m, SJ_EM_LIN_OFF_PAUSE_UPDATE_LISTS_END);
    noop_fn = (void *)(g_opt_pie + DST_OFF_COMP_UPD2_NOOP);
    voff = SJ_COMP_LIN_VOFF_PAUSE_UPDATE;
  } else {
    cl_it  = sj_abi_vec_begin(m, SJ_EM_OFF_UPDATE_LISTS_BEGIN);
    cl_end = sj_abi_vec_end(m, SJ_EM_OFF_UPDATE_LISTS_END);
    noop_fn = (void *)(g_opt_pie + DST_OFF_COMP_UPD_NOOP);
    voff = SJ_COMP_LIN_VOFF_UPDATE;
  }
  for (; cl_it < cl_end; cl_it++) {
    uint8_t *cl = (uint8_t *)(*cl_it);
    const SjGccVec *v = SJ_ABI_CPTR(
        SjGccVec, cl,
        (SJ_ABI_RD(uint8_t, cl, SJ_COMP_UPD_LIST_LIN_OFF_USE_AWAKE) != 0u)
            ? SJ_COMP_UPD_LIST_LIN_OFF_AWAKE_VEC
            : SJ_COMP_POOL_LIN_OFF_VEC);
    void **beg = v->begin, **end = v->end;
    if (sj_em_complist_is_noop_vfn(beg, end, voff, noop_fn))
      continue;
    for (; beg < end; beg++) {
      void *c = *beg;
      void *fn = (*(void *const *const *)c)[voff / sizeof(void *)];
      if (fn != noop_fn)
        ((comp_upd_fn)fn)(c, dt);
    }
  }
  if (st == 1u || st == 2u)
    SJ_ABI_WR(uint8_t, m, SJ_EM_OFF_SLEEP_ON, 1u);
}

static void sj_em_wall_update_hook(void *mgr, float dt)
{
  if (g_opt_em_update_r19 && g_em_wall_fast_ok && mgr) {
    typedef void (*comp_wupd_fn)(void *comp, float dt);
    typedef void (*batch_wupd_fn)(float dt);
    typedef void (*check_slp_fn)(void *em);
    uint8_t *m = (uint8_t *)mgr;
    uint8_t *sim = (uint8_t *)sj_abi_rd_ptr(m, SJ_EM_OFF_SIM);
    uint8_t *sim_state = sim ? (uint8_t *)sj_abi_rd_ptr(sim, SJ_SIM_OFF_GAME_PTR) : NULL;
    if (sim_state) {
      uint32_t st = SJ_ABI_RD(uint32_t, sim_state, SJ_GAME_LIN_OFF_RUN_STATE);
      if (st != 1u && st != 2u) {
        void **cl_it  = sj_abi_vec_begin(m, SJ_EM_OFF_WALL_UPDATE_LISTS_BEGIN);
        void **cl_end = sj_abi_vec_end(m, SJ_EM_OFF_WALL_UPDATE_LISTS_END);
        void *noop_w = (void *)(g_opt_pie + DST_OFF_COMP_WALLUPD_NOOP);
        void *tr_w   = (void *)(g_opt_pie + DST_OFF_TRANSFORM_WALLUPD_FN);
        SJ_ABI_WR(uint8_t, m, SJ_EM_OFF_SLEEP_ON, 0u);
        for (; cl_it < cl_end; cl_it++) {
          uint8_t *cl = (uint8_t *)(*cl_it);
          const SjGccVec *v;
          void **beg, **end;
          if (SJ_ABI_RD(uint8_t, cl, SJ_COMP_UPD_LIST_LIN_OFF_USE_AWAKE) != 0u) {
            void *batch_fn = sj_abi_rd_ptr(cl, SJ_COMP_UPD_LIST_LIN_OFF_BATCH_FN);
            if (batch_fn) {
              ((batch_wupd_fn)batch_fn)(dt);
              continue;
            }
            v = SJ_ABI_CPTR(SjGccVec, cl, SJ_COMP_UPD_LIST_LIN_OFF_AWAKE_VEC);
          } else {
            v = SJ_ABI_CPTR(SjGccVec, cl, SJ_COMP_POOL_LIN_OFF_VEC);
          }
          beg = v->begin;
          end = v->end;
          if (sj_em_complist_is_noop_vfn(beg, end, SJ_COMP_LIN_VOFF_WALL_UPDATE, noop_w))
            continue;
          for (; beg < end; beg++) {
            uint8_t *c = (uint8_t *)(*beg);
            void *fn = (*(void *const *const *)c)[SJ_COMP_LIN_VOFF_WALL_UPDATE / sizeof(void *)];
            if (fn == noop_w)
              continue;
            if (fn == tr_w && sj_transform_wall_update_is_noop(c))
              continue;
            ((comp_wupd_fn)fn)(c, dt);
          }
        }
        SJ_ABI_WR(uint8_t, m, SJ_EM_OFF_SLEEP_ON, 1u);
      }
      ((check_slp_fn)(g_opt_pie + DST_OFF_EM_CHECK_SLEEPERS))(mgr);
      return;
    }
  }
  g_orig_em_wall_update(mgr, dt);
}

static int install_opt_em_update_r19(void)
{
  static const uint8_t p_emu[16] = { SJ_LIN_SIG_EM_UPDATE };
  static const uint8_t p_wall[16] = { SJ_LIN_SIG_EM_WALL_UPDATE };
  static const uint8_t p_noop[5] = { 0xf3,0x0f,0x1e,0xfa, 0xc3 };
  static const uint8_t endbr64[4] = { 0xf3,0x0f,0x1e,0xfa };
  void *o_emu = NULL;
  int ok = 0;

  if (opt_verify_bytes(DST_OFF_COMP_UPD_NOOP, p_noop, sizeof(p_noop), "comp_upd_noop") &&
      opt_verify_bytes(DST_OFF_COMP_UPD2_NOOP, p_noop, sizeof(p_noop), "comp_upd2_noop") &&
      opt_install_callorig(DST_OFF_EM_UPDATE, p_emu, SJ_LIN_STOLEN_EM_UPDATE,
                           (void *)sj_em_update_hook, &o_emu, "em_update_r19")) {
    g_orig_em_update = (em_update_fn)o_emu;
    ok |= 1;
  }
  if (opt_verify_bytes(DST_OFF_COMP_WALLUPD_NOOP, p_noop, sizeof(p_noop), "comp_wallupd_noop") &&
      opt_verify_bytes(DST_OFF_TRANSFORM_WALLUPD_FN, endbr64, 4, "tr_wallupd_fn") &&
      opt_verify_bytes(DST_OFF_EM_CHECK_SLEEPERS, endbr64, 4, "em_check_slp_r19")) {
    if (!g_orig_em_wall_update) {
      void *o_wall = NULL;
      if (opt_install_callorig(DST_OFF_EM_WALL_UPDATE, p_wall, SJ_LIN_STOLEN_EM_WALL_UPDATE,
                               (void *)sj_em_wall_update_hook, &o_wall, "em_wall_upd_r19")) {
        g_orig_em_wall_update = (em_wall_update_fn)o_wall;
      }
    }
    if (g_orig_em_wall_update) {
      g_em_wall_fast_ok = 1;
      ok |= 2;
    }
  }
  return ok;
}

/* Opt 62D: Connection_RM3::SendSerializeIfChanged (0x30bb70) clean-entity fast-skip.
   Eliminates 90%+ of virtual calls & BitStream resets/writes on unchanged entities
   in ReplicaManager3::Update::SendSerializeIfChanged Loop (172.55 ms #2 C++ zone!). */
/* Opt 75C: Dirty-only ReplicaManager3::Update::OnUserReplicaPreSerializeTick
   (0x27e05a..0x27e08a) reset. Only SendSerializeIfChanged (0x30bb70) sets
   Replica3+0x178=1; Dereference (0x30c7f0) removes freed replicas before drain. */
#define SJ_RM3_PRESER_DIRTY_CAP_R34 4096u
static void *g_rm3_preser_buf_r34[SJ_RM3_PRESER_DIRTY_CAP_R34];
static SjRm3PreSerDirtyR34 g_rm3_preser_state_r34 = {
  g_rm3_preser_buf_r34, 0u, SJ_RM3_PRESER_DIRTY_CAP_R34, 0, 0
};
static void *g_rm3_preser_last_world_r34 = NULL;

static void sj_rm3_preser_on_rm_reset_r34(void)
{
  g_rm3_preser_state_r34.cnt = 0u;
  g_rm3_preser_state_r34.any_set = 1;
  g_rm3_preser_state_r34.overflow = 1;
  g_rm3_preser_last_world_r34 = NULL;
}

static void sj_rm3_preser_on_deref_r34(void *rep)
{
  if (g_opt_opt75c_r34 && g_rm3_preser_state_r34.cnt > 0u && rep &&
      SJ_ABI_RD(uint8_t, rep, SJ_RAK_REPLICA3_LIN_OFF_FORCE_SEND) != 0u) {
    sj_rm3_preser_remove_r34(&g_rm3_preser_state_r34, rep);
  }
}

/* Non-static + hidden + used + noinline for 100% LTO safety (called from 0x27e05a). */
__attribute__((visibility("hidden"), used, noinline))
void sj_rm3_clear_preser_r34(void *world_ptr)
{
  if (!world_ptr) return;
  if (__builtin_expect(!g_opt_opt75c_r34, 0)) {
    uint32_t n = SJ_ABI_RD(uint32_t, world_ptr, SJ_RM3_WORLD_LIN_OFF_REPS_CNT);
    void *const *arr = (void *const *)sj_abi_rd_ptr(world_ptr, SJ_RM3_WORLD_LIN_OFF_REPS_ARR);
    uint32_t i;
    for (i = 0u; i < n; i++) {
      if (arr[i])
        SJ_ABI_WR(uint8_t, arr[i], SJ_RAK_REPLICA3_LIN_OFF_FORCE_SEND, 0u);
    }
    g_rm3_preser_state_r34.cnt = 0u;
    g_rm3_preser_state_r34.any_set = 0;
    g_rm3_preser_state_r34.overflow = 0;
    return;
  }
  if (__builtin_expect(g_rm3_preser_last_world_r34 != NULL &&
                       g_rm3_preser_last_world_r34 != world_ptr, 0)) {
    g_rm3_preser_state_r34.any_set = 1;
    g_rm3_preser_state_r34.overflow = 1;
  }
  g_rm3_preser_last_world_r34 = world_ptr;
  if (!g_rm3_preser_state_r34.any_set)
    return;
  {
    uint32_t n = SJ_ABI_RD(uint32_t, world_ptr, SJ_RM3_WORLD_LIN_OFF_REPS_CNT);
    void *const *arr = (void *const *)sj_abi_rd_ptr(world_ptr, SJ_RM3_WORLD_LIN_OFF_REPS_ARR);
    (void)sj_rm3_preser_drain_r34(&g_rm3_preser_state_r34, arr, n);
  }
}

typedef int (*rm3_send_serialize_fn)(void *conn, void *lsr, void *sp,
                                     uint64_t a4, int a5, void *rm3, uint64_t a7);
static rm3_send_serialize_fn g_orig_rm3_send_serialize = NULL;

static int sj_rm3_send_serialize_hook(void *conn, void *lsr, void *sp,
                                      uint64_t a4, int a5, void *rm3, uint64_t a7)
{
  uint8_t *rep_raw = lsr ? *(uint8_t *const *)lsr : NULL;
  int was_preser, rc;
  if (g_opt_rm3_serialize_fast && lsr && sp) {
    uint8_t *rep = rep_raw;
    if (rep && *(void *const *)rep ==
            (void *)(g_opt_pie + DST_OFF_NETCOMP_VTBL + SJ_NETCOMP_LIN_VTBL_OFF_REPLICA3)) {
      uint8_t *net = rep - SJ_NETCOMP_OFF_REPLICA_SUBOBJ;
      const uint8_t *nm = *(const uint8_t *const *)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
      const uint8_t *ent = (const uint8_t *)sj_abi_rd_ptr(net, SJ_NETCOMP_OFF_OWNER_ENT);
      int has_nid = (SJ_ABI_RD(uint64_t, rep, SJ_RAK_REPLICA3_LIN_OFF_NETID) != UINT64_MAX);
      int force_send = (SJ_ABI_RD(uint8_t, rep, SJ_RAK_REPLICA3_LIN_OFF_FORCE_SEND) != 0u);
      int is_initial = (SJ_ABI_RD(uint64_t, sp, SJ_RAK_SERPARAM_LIN_OFF_WHEN_LAST_SER) == 0ULL);
      int nm_sd = (!nm || SJ_ABI_RD(uint8_t, nm, SJ_NM_LIN_OFF_SHUTTING_DOWN) != 0u);
      int ent_inv = (!ent || SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_RETIRED) != 0u);
      uint32_t last_mode = SJ_ABI_RD(uint32_t, net, SJ_NETCOMP_OFF_LAST_SER_MODE);
      uint32_t bs_bits = SJ_ABI_RD(uint32_t, net, SJ_NETCOMP_OFF_BITSTREAM + SJ_RAK_BS_LIN_OFF_BITS_USED);
      int all_clean = 0;
      if (last_mode == 0u && bs_bits == 0u && has_nid && !force_send &&
          !is_initial && !nm_sd && !ent_inv) {
        all_clean = sj_netcomp_entity_is_clean_r19(ent, g_opt_pie);
      }
      {
        int dec = sj_rm3_send_serialize_decide(1, has_nid, force_send, is_initial,
                                               nm_sd, ent_inv, last_mode, bs_bits,
                                               all_clean);
        if (dec == 1)
          return 1;
        if (dec == 2) {
          SJ_ABI_WR(uint32_t, net, SJ_NETCOMP_OFF_LAST_SER_MODE, 2u);
          SJ_ABI_WR(uint32_t, net,
                    SJ_NETCOMP_OFF_BITSTREAM + SJ_RAK_BS_LIN_OFF_READ_OFF,
                    SJ_RM3_BS_CLEAN_SKIP_COOKIE);
          return 1;
        }
        if (last_mode == 0u) {
          SJ_ABI_WR(uint32_t, net,
                    SJ_NETCOMP_OFF_BITSTREAM + SJ_RAK_BS_LIN_OFF_READ_OFF, 0u);
        }
      }
    }
  }
  was_preser = (rep_raw && SJ_ABI_RD(uint8_t, rep_raw, SJ_RAK_REPLICA3_LIN_OFF_FORCE_SEND) != 0u) ? 1 : 0;
  rc = g_orig_rm3_send_serialize(conn, lsr, sp, a4, a5, rm3, a7);
  if (g_opt_opt75c_r34 && rep_raw && !was_preser &&
      SJ_ABI_RD(uint8_t, rep_raw, SJ_RAK_REPLICA3_LIN_OFF_FORCE_SEND) != 0u)
    sj_rm3_preser_record_r34(&g_rm3_preser_state_r34, rep_raw);
  return rc;
}

/* Opt 63D: Fast cNetworkComponent::PostSerialize (vtbl[0xa8] = 0xe3910 -> 0xe3830). */
typedef void (*netcomp_postser_fn)(void *rep);
static netcomp_postser_fn g_orig_netcomp_postser = NULL;

static void sj_netcomp_post_serialize_hook(void *rep)
{
  typedef void *(*comp_getnet_fn)(void *comp);
  typedef void (*comp_postser_fn)(void *net_if);
  typedef void (*ent_postser_fn)(void *ent);

  if (!g_opt_rm3_ser_v2 || !rep) {
    if (g_orig_netcomp_postser)
      g_orig_netcomp_postser(rep);
    return;
  }
  {
    uint8_t *net = (uint8_t *)rep - SJ_NETCOMP_OFF_REPLICA_SUBOBJ;
    const uint8_t *nm = *(const uint8_t *const *)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
    uint8_t *ent;
    uint8_t *bs;
    if (!nm || SJ_ABI_RD(uint8_t, nm, SJ_NM_LIN_OFF_SHUTTING_DOWN) != 0u)
      return;
    ent = (uint8_t *)sj_abi_rd_ptr(net, SJ_NETCOMP_OFF_OWNER_ENT);
    if (!ent || SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_RETIRED) != 0u)
      return;
    bs = SJ_ABI_PTR(uint8_t, net, SJ_NETCOMP_OFF_BITSTREAM);
    /* Opt 71E-1: O(1) clean PostSerialize skip preserving RM3 0x1a9 = 0x02 re-arm!
       Requires SJ_RM3_BS_CLEAN_SKIP_COOKIE in bs->readOffset so 0-bit Serialize
       runs (ShardClient +0x41=1, muted SoundEmitter, Transform+Follower rollback)
       always execute the full component PostSerialize loop. */
    if (g_opt_rm3_full_r28 &&
        sj_common_rm3_postser_can_skip_clean_cookie(
            SJ_ABI_RD(uint32_t, net, SJ_NETCOMP_OFF_LAST_SER_MODE),
            SJ_ABI_RD(uint32_t, bs, SJ_RAK_BS_LIN_OFF_BITS_USED),
            SJ_ABI_RD(uint32_t, bs, SJ_RAK_BS_LIN_OFF_READ_OFF),
            SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_TAGS_DIRTY),
            sj_ent_pending_flags(ent))) {
      sj_common_rm3_postser_finish_clean(ent, net, bs);
      return;
    }
    {
      void **cbeg = sj_abi_vec_begin(ent, SJ_ENT_OFF_COMPS_BEGIN);
      void **cend = sj_abi_vec_end(ent, SJ_ENT_OFF_COMPS_END);
      for (; cbeg < cend; cbeg++) {
        uint8_t *comp = (uint8_t *)(*cbeg);
        if (g_opt_rm3_ser_v3) {
          if (sj_netcomp_comp_postser_inline_r24(comp, g_opt_pie))
            continue;
        } else if (sj_netcomp_comp_postser_is_noop_r20(comp, g_opt_pie)) {
          continue;
        }
        {
          void *const *vtbl = *(void *const *const *)comp;
          void *net_if = ((comp_getnet_fn)vtbl[SJ_COMP_LIN_VSLOT_GET_NET_IF])(comp);
          if (net_if) {
            void *const *nvtbl = *(void *const *const *)net_if;
            ((comp_postser_fn)nvtbl[SJ_NETIF_LIN_VSLOT_POST_SERIALIZE])(net_if);
          }
        }
      }
    }
    if (SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_TAGS_DIRTY) != 0u || sj_ent_pending_flags(ent) != 0u)
      ((ent_postser_fn)(g_opt_pie + DST_OFF_ENT_POST_SERIALIZE))(ent);
    else
      sj_common_rm3_rearm_entity_clean(ent);
    if (SJ_ABI_RD(uint32_t, net, SJ_NETCOMP_OFF_LAST_SER_MODE) != 0u) {
      SJ_ABI_WR(uint32_t, net, SJ_NETCOMP_OFF_LAST_SER_MODE, 0u);
      SJ_ABI_WR(uint32_t, bs, SJ_RAK_BS_LIN_OFF_BITS_USED, 0u);
      SJ_ABI_WR(uint32_t, bs, SJ_RAK_BS_LIN_OFF_READ_OFF, 0u);
    } else if (SJ_ABI_RD(uint32_t, bs, SJ_RAK_BS_LIN_OFF_READ_OFF) ==
               SJ_RM3_BS_CLEAN_SKIP_COOKIE) {
      SJ_ABI_WR(uint32_t, bs, SJ_RAK_BS_LIN_OFF_READ_OFF, 0u);
    }
  }
}

/* Opt 67A: Fast cNetworkComponent::Serialize (0xe3a50) for incremental & full sync. */
typedef int (*netcomp_ser_impl_fn)(void *net, void *sp);
static netcomp_ser_impl_fn g_orig_netcomp_serialize = NULL;

static inline void sj_bs_write_aligned_zeros(uint8_t *bs, uint32_t nbytes)
{
  typedef void (*bs_write_bits_fn)(void *bs, const uint8_t *in, uint32_t bits, uint8_t right_align);
  (void)sj_common_bs_write_aligned_zeros(
      bs, nbytes, (bs_write_bits_fn)(g_opt_pie + DST_OFF_BS_WRITE_BITS));
}

static int sj_netcomp_serialize_hook(void *net_ptr, void *sp_ptr)
{
  typedef void (*ent_ser_fn)(void *ent, void *bs, uint8_t full_sync);
  typedef void *(*comp_getnet_fn)(void *comp);
  typedef uint8_t (*comp_uses32_fn)(void *net_if);
  typedef void (*comp_ser_fn)(void *net_if, void *bs, uint8_t full_sync);
  typedef void (*bs_write_bits_fn)(void *bs, const uint8_t *in, uint32_t bits, uint8_t right_align);
  uint8_t *net = (uint8_t *)net_ptr;
  uint8_t *sp = (uint8_t *)sp_ptr;
  const uint8_t *nm;
  uint8_t *ent, *bs;
  int is_net_order;
  uint32_t last_nonzero_bits = 0u;
  uint8_t pending_hdrs[32];
  uint32_t n_pending = 0u;
  void **cbeg, **cend;
  int is_initial;

  if (!g_opt_rm3_ser_v3 || !net || !sp) {
    if (net && SJ_ABI_RD(uint32_t, net, SJ_NETCOMP_OFF_LAST_SER_MODE) == 0u) {
      SJ_ABI_WR(uint32_t, net,
                SJ_NETCOMP_OFF_BITSTREAM + SJ_RAK_BS_LIN_OFF_READ_OFF, 0u);
    }
    return g_orig_netcomp_serialize(net_ptr, sp_ptr);
  }

  bs = SJ_ABI_PTR(uint8_t, net, SJ_NETCOMP_OFF_BITSTREAM);
  if (SJ_ABI_RD(uint32_t, net, SJ_NETCOMP_OFF_LAST_SER_MODE) == 0u)
    SJ_ABI_WR(uint32_t, bs, SJ_RAK_BS_LIN_OFF_READ_OFF, 0u);
  is_initial = (SJ_ABI_RD(uint64_t, sp, SJ_RAK_SERPARAM_LIN_OFF_WHEN_LAST_SER) == 0ULL) ? 1 : 0;
  if ((is_initial && !g_opt_rm3_full_r28) ||
      SJ_ABI_RD(uint32_t, net, SJ_NETCOMP_OFF_LAST_SER_MODE) != 0u ||
      SJ_ABI_RD(uint32_t, bs, SJ_RAK_BS_LIN_OFF_BITS_USED) != 0u ||
      *(const uint8_t *)(g_opt_pie + DST_OFF_BS_NETORDER_GUARD) == 0u) {
    return g_orig_netcomp_serialize(net_ptr, sp_ptr);
  }

  nm = *(const uint8_t *const *)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
  if (!nm || SJ_ABI_RD(uint8_t, nm, SJ_NM_LIN_OFF_SHUTTING_DOWN) != 0u)
    return 5; /* RM3SR_DO_NOT_SERIALIZE */

  ent = (uint8_t *)sj_abi_rd_ptr(net, SJ_NETCOMP_OFF_OWNER_ENT);
  if (!ent)
    return g_orig_netcomp_serialize(net_ptr, sp_ptr);

  is_net_order = (*(const uint8_t *)(g_opt_pie + DST_OFF_BS_NETORDER_FLAG) != 0u) ? 1 : 0;
  SJ_ABI_WR(uint32_t, net, SJ_NETCOMP_OFF_LAST_SER_MODE, is_initial ? 1u : 2u);
  SJ_ABI_WR(uint32_t, bs, SJ_RAK_BS_LIN_OFF_READ_OFF, 0u);

  /* 1. Entity tags & NetVars section (16-bit header). */
  if (!is_initial && SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_TAGS_DIRTY) == 0u &&
      (sj_ent_pending_flags(ent) & 0xfeu) == 0u) {
    pending_hdrs[n_pending++] = 0u;
  } else {
    uint32_t hdr_pos = 0u, bits_before, bits_after;
    sj_bs_write_aligned_zeros(bs, 2u);
    bits_before = SJ_ABI_RD(uint32_t, bs, SJ_RAK_BS_LIN_OFF_BITS_USED);
    ((ent_ser_fn)(g_opt_pie + DST_OFF_ENT_SERIALIZE_FN))(ent, bs, (uint8_t)is_initial);
    bits_after = SJ_ABI_RD(uint32_t, bs, SJ_RAK_BS_LIN_OFF_BITS_USED);
    if (bits_after != bits_before) {
      uint32_t delta = bits_after - bits_before;
      if (delta <= 0xffffu) {
        sj_rm3_bitstream_write_len_hdr((uint8_t *)sj_abi_rd_ptr(bs, SJ_RAK_BS_LIN_OFF_DATA),
                                       hdr_pos, delta, 0, is_net_order);
        last_nonzero_bits = bits_after;
      } else {
        SJ_ABI_WR(uint32_t, bs, SJ_RAK_BS_LIN_OFF_BITS_USED, bits_before);
      }
    }
  }

  /* 2. Component loop */
  cbeg = sj_abi_vec_begin(ent, SJ_ENT_OFF_COMPS_BEGIN);
  cend = sj_abi_vec_end(ent, SJ_ENT_OFF_COMPS_END);
  for (; cbeg < cend; cbeg++) {
    uint8_t *comp = (uint8_t *)(*cbeg);
    void *const *vtbl = *(void *const *const *)comp;
    void *getnet = vtbl[SJ_COMP_LIN_VSLOT_GET_NET_IF];
    if (getnet == (void *)(g_opt_pie + DST_OFF_COMP_GETNET_NULL))
      continue;
    if (!is_initial && sj_netcomp_comp_is_clean_r20(comp, g_opt_pie)) {
      int u32 = sj_netcomp_comp_uses_u32_size_r24(comp, g_opt_pie);
      if (u32 >= 0) {
        if (n_pending == sizeof(pending_hdrs)) {
          uint32_t k;
          for (k = 0u; k < n_pending; k++)
            sj_bs_write_aligned_zeros(bs, pending_hdrs[k] ? 4u : 2u);
          n_pending = 0u;
        }
        pending_hdrs[n_pending++] = (uint8_t)u32;
        continue;
      }
    }
    {
      uint8_t *net_if = (getnet == (void *)(g_opt_pie + DST_OFF_COMP_GETNET_SELF))
          ? comp
          : (uint8_t *)((comp_getnet_fn)getnet)(comp);
      if (!net_if)
        continue;
      {
        uint32_t k;
        for (k = 0u; k < n_pending; k++)
          sj_bs_write_aligned_zeros(bs, pending_hdrs[k] ? 4u : 2u);
        n_pending = 0u;
      }
      {
        void *const *nvtbl = *(void *const *const *)net_if;
        void *u32_fn = nvtbl[SJ_NETIF_LIN_VSLOT_USES_U32_SIZE];
        int is32 = (u32_fn == (void *)(g_opt_pie + DST_OFF_COMP_USES32_FALSE)) ? 0
                 : (u32_fn == (void *)(g_opt_pie + DST_OFF_COMP_USES32_TRUE))  ? 1
                 : ((((comp_uses32_fn)u32_fn)(net_if) != 0u) ? 1 : 0);
        uint32_t hdr_pos = (SJ_ABI_RD(uint32_t, bs, SJ_RAK_BS_LIN_OFF_BITS_USED) + 7u) & ~7u;
        uint32_t bits_before, bits_after;
        sj_bs_write_aligned_zeros(bs, is32 ? 4u : 2u);
        bits_before = SJ_ABI_RD(uint32_t, bs, SJ_RAK_BS_LIN_OFF_BITS_USED);
        ((comp_ser_fn)nvtbl[SJ_NETIF_LIN_VSLOT_SERIALIZE])(net_if, bs, (uint8_t)is_initial);
        bits_after = SJ_ABI_RD(uint32_t, bs, SJ_RAK_BS_LIN_OFF_BITS_USED);
        if (bits_after != bits_before) {
          uint32_t delta = bits_after - bits_before;
          if (!is32 && delta > 0xffffu) {
            SJ_ABI_WR(uint32_t, bs, SJ_RAK_BS_LIN_OFF_BITS_USED, bits_before);
          } else {
            sj_rm3_bitstream_write_len_hdr((uint8_t *)sj_abi_rd_ptr(bs, SJ_RAK_BS_LIN_OFF_DATA),
                                           hdr_pos, delta, is32, is_net_order);
            last_nonzero_bits = bits_after;
          }
        }
      }
    }
  }

  /* 3. Trim all trailing zero-length headers. */
  SJ_ABI_WR(uint32_t, bs, SJ_RAK_BS_LIN_OFF_BITS_USED, last_nonzero_bits);
  if (last_nonzero_bits == 0u)
    return 5; /* RM3SR_DO_NOT_SERIALIZE */

  ((bs_write_bits_fn)(g_opt_pie + DST_OFF_BS_WRITE_BITS))(
      sp, (const uint8_t *)sj_abi_rd_ptr(bs, SJ_RAK_BS_LIN_OFF_DATA), last_nonzero_bits, 0u);
  SJ_ABI_WR(uint32_t, sp, SJ_RAK_SERPARAM_LIN_OFF_RELIABILITY, 3u);
  SJ_ABI_WR(uint32_t, sp, SJ_RAK_SERPARAM_LIN_OFF_ORDER_CHAN, 0u);
  return 1;
}

/* Opt 71E-3: Zero-alloc cEntity::SerializeTags (0x1aa7e0) hook. */
typedef uint8_t (*ent_serialize_tags_fn)(void *ent, void *bs, uint8_t full_sync);
static ent_serialize_tags_fn g_orig_ent_serialize_tags = NULL;

static uint8_t sj_ent_serialize_tags_hook(void *ent_ptr, void *bs_ptr, uint8_t full_sync)
{
  typedef void (*bs_add_bits_realloc_fn)(void *bs, uint32_t bits_to_write);
  uint8_t *ent = (uint8_t *)ent_ptr;
  uint8_t *bs = (uint8_t *)bs_ptr;
  const SjDstTagSet *ts;
  uint32_t n_cur, n_prev = 0u, bits_used, alloc_bits, need_bits;
  const uint32_t *cur, *prev_beg = NULL;
  const SjGccVec *prev_vec;
  int has_prev_vec = 0, is_net_order, res;

  if (!g_opt_rm3_full_r28 || !ent || !bs ||
      *(const uint8_t *)(g_opt_pie + DST_OFF_BS_NETORDER_GUARD) == 0u)
    return g_orig_ent_serialize_tags(ent_ptr, bs_ptr, full_sync);

  ts = SJ_ABI_CPTR(SjDstTagSet, ent, SJ_ENT_OFF_TAGSET);
  cur = ts->data;
  n_cur = ts->count;
  if (n_cur > 63u)
    return g_orig_ent_serialize_tags(ent_ptr, bs_ptr, full_sync);

  prev_vec = (const SjGccVec *)sj_abi_rd_ptr(ent, SJ_ENT_LIN_OFF_PREV_SER_TAGS_VEC);
  if (prev_vec != NULL) {
    const uint32_t *pb = (const uint32_t *)prev_vec->begin;
    const uint32_t *pe = (const uint32_t *)prev_vec->end;
    has_prev_vec = 1;
    if (pb && pe >= pb) {
      size_t diff = (size_t)(pe - pb);
      if (diff > 63u)
        return g_orig_ent_serialize_tags(ent_ptr, bs_ptr, full_sync);
      prev_beg = pb;
      n_prev = (uint32_t)diff;
    }
  }

  bits_used = SJ_ABI_RD(uint32_t, bs, SJ_RAK_BS_LIN_OFF_BITS_USED);
  alloc_bits = SJ_ABI_RD(uint32_t, bs, SJ_RAK_BS_LIN_OFF_BITS_ALLOC);
  need_bits = 8u + n_cur * 32u;
  if (bits_used + need_bits > alloc_bits) {
    ((bs_add_bits_realloc_fn)(g_opt_pie + DST_OFF_BS_ADD_BITS_REALLOC_FN))(bs, need_bits);
    alloc_bits = SJ_ABI_RD(uint32_t, bs, SJ_RAK_BS_LIN_OFF_BITS_ALLOC);
  }
  is_net_order = (*(const uint8_t *)(g_opt_pie + DST_OFF_BS_NETORDER_FLAG) != 0u) ? 1 : 0;
  res = sj_ent_serialize_tags_encode_r28(
      cur, n_cur, prev_beg, n_prev, has_prev_vec,
      SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_TAGS_DIRTY),
      (uint8_t)(SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_NV_EVER_DIRTY) & 1u),
      full_sync, is_net_order,
      (uint8_t *)sj_abi_rd_ptr(bs, SJ_RAK_BS_LIN_OFF_DATA), alloc_bits, &bits_used);
  if (res < 0)
    return g_orig_ent_serialize_tags(ent_ptr, bs_ptr, full_sync);
  SJ_ABI_WR(uint32_t, bs, SJ_RAK_BS_LIN_OFF_BITS_USED, bits_used);
  return (uint8_t)res;
}

/* Opt 71E-4: Fast BitStream::Write(BitStream*) wrapper for SendSerializeIfChanged */
static void sj_bs_write_bs_fast_r28(void *dst_ptr, void *src_ptr)
{
  typedef void (*bs_write_bs_fn)(void *dst, void *src);
  if (g_opt_rm3_full_r28 && dst_ptr && src_ptr) {
    if (sj_bs_fast_copy_reset_r28(
            (uint8_t *)sj_abi_rd_ptr(dst_ptr, SJ_RAK_BS_LIN_OFF_DATA),
            SJ_ABI_RD(uint32_t, dst_ptr, SJ_RAK_BS_LIN_OFF_BITS_ALLOC),
            SJ_ABI_PTR(uint32_t, dst_ptr, SJ_RAK_BS_LIN_OFF_BITS_USED),
            SJ_ABI_PTR(uint32_t, dst_ptr, SJ_RAK_BS_LIN_OFF_READ_OFF),
            (const uint8_t *)sj_abi_rd_ptr(src_ptr, SJ_RAK_BS_LIN_OFF_DATA),
            SJ_ABI_RD(uint32_t, src_ptr, SJ_RAK_BS_LIN_OFF_BITS_USED),
            SJ_ABI_PTR(uint32_t, src_ptr, SJ_RAK_BS_LIN_OFF_READ_OFF))) {
      return;
    }
  }
  ((bs_write_bs_fn)(g_opt_pie + DST_OFF_BS_WRITE_BS_FN))(dst_ptr, src_ptr);
}

static int install_opt_rm3_serialize_fast(void)
{
  /* 0x30bb70: endbr64; push r15 (2B); push r14 (2B); mov r14, rdx (3B) -> 7B stolen */
  static const uint8_t p_ssic[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x49,0x89,0xd6, 0x41,0x55,0x4d,0x89,0xcd
  };
  static const uint8_t p_getnet_null[7] = {
    0xf3,0x0f,0x1e,0xfa, 0x31,0xc0,0xc3
  };
  static const uint8_t p_getnet_self[8] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x89,0xf8,0xc3
  };
  static const uint8_t p_nc_postser[13] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x83,0xef,0x20, 0xe9,0x13,0xff,0xff,0xff
  };
  /* 0x0e3a50: endbr64; push r15 (2B); push r14 (2B); push r13 (2B) -> 6B stolen */
  static const uint8_t p_nc_ser[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x55,0x53,0x48,0x83
  };
  static const uint8_t p_u32_false[7] = {
    0xf3,0x0f,0x1e,0xfa, 0x31,0xc0,0xc3
  };
  static const uint8_t p_u32_true[10] = {
    0xf3,0x0f,0x1e,0xfa, 0xb8,0x01,0x00,0x00,0x00,0xc3
  };
  const uintptr_t rep3_vtbl = DST_OFF_NETCOMP_VTBL + SJ_NETCOMP_LIN_VTBL_OFF_REPLICA3;
  void *o_ssic = NULL;
  int ok = 0;
  if (!opt_verify_vtable_slot(rep3_vtbl + SJ_REPLICA3_LIN_VOFF_GET_NETID,
                              DST_OFF_RM3_NETCOMP_GETNID, "rm3_nc_getnid") ||
      !opt_verify_vtable_slot(rep3_vtbl + SJ_REPLICA3_LIN_VOFF_QUERY_SER,
                              DST_OFF_RM3_NETCOMP_QSER, "rm3_nc_qser") ||
      !opt_verify_vtable_slot(rep3_vtbl + SJ_REPLICA3_LIN_VOFF_SERIALIZE,
                              DST_OFF_RM3_NETCOMP_SER, "rm3_nc_ser") ||
      !opt_verify_vtable_slot(DST_OFF_VTBL_COMP_TRANSFORM + 0x88UL,
                              DST_OFF_COMP_GETNET_SELF, "rm3_tr_getnet") ||
      !opt_verify_vtable_slot(DST_OFF_VTBL_COMP_ANIMSTATE + 0x88UL,
                              DST_OFF_COMP_GETNET_SELF, "rm3_anim_getnet") ||
      !opt_verify_vtable_slot(DST_OFF_VTBL_COMP_PHYSICS + 0x88UL,
                              DST_OFF_COMP_GETNET_SELF, "rm3_phys_getnet") ||
      !opt_verify_vtable_slot(DST_OFF_VTBL_COMP_SOUNDEMITTER + 0x88UL,
                              DST_OFF_COMP_GETNET_SELF, "rm3_snd_getnet") ||
      !opt_verify_vtable_slot(DST_OFF_VTBL_COMP_MINIMAP + 0x88UL,
                              DST_OFF_COMP_GETNET_SELF, "rm3_mm_getnet") ||
      !opt_verify_vtable_slot(DST_OFF_VTBL_COMP_LIGHT + 0x88UL,
                              DST_OFF_COMP_GETNET_SELF, "rm3_lgt_getnet") ||
      !opt_verify_vtable_slot(DST_OFF_VTBL_COMP_DYNSHADOW + 0x88UL,
                              DST_OFF_COMP_GETNET_SELF, "rm3_dsh_getnet") ||
      !opt_verify_vtable_slot(DST_OFF_VTBL_COMP_NET7148 + 0x88UL,
                              DST_OFF_COMP_GETNET_SELF, "rm3_lw_getnet") ||
      !opt_verify_vtable_slot(DST_OFF_VTBL_COMP_NET7BF8 + 0x88UL,
                              DST_OFF_COMP_GETNET_SELF, "rm3_gc_getnet") ||
      !opt_verify_vtable_slot(DST_OFF_VTBL_COMP_NET6C28 + 0x88UL,
                              DST_OFF_COMP_GETNET_SELF, "rm3_me_getnet") ||
      !opt_verify_vtable_slot(DST_OFF_VTBL_COMP_SHARDCLIENT + 0x88UL,
                              DST_OFF_COMP_GETNET_SELF, "rm3_shardcli_getnet") ||
      !opt_verify_bytes(DST_OFF_COMP_GETNET_NULL, p_getnet_null, sizeof(p_getnet_null), "comp_getnet_null") ||
      !opt_verify_bytes(DST_OFF_COMP_GETNET_SELF, p_getnet_self, sizeof(p_getnet_self), "comp_getnet_self"))
    return 0;
  if (opt_install_callorig(DST_OFF_RM3_SEND_SERIALIZE, p_ssic, 7,
                           (void *)sj_rm3_send_serialize_hook, &o_ssic,
                           "rm3_send_serialize")) {
    g_orig_rm3_send_serialize = (rm3_send_serialize_fn)o_ssic;
    g_rm3_send_ser_hooked_r34 = 1;
    ok |= 1;
  }
  /* Opt 63D: Patch cNetworkComponent::Replica3 PostSerialize vtable slot [0xa8]. */
  if (g_opt_rm3_ser_v2 &&
      opt_verify_vtable_slot(rep3_vtbl + SJ_REPLICA3_LIN_VOFF_POST_SER,
                             DST_OFF_RM3_NETCOMP_POSTSER, "rm3_nc_postser") &&
      opt_verify_bytes(DST_OFF_RM3_NETCOMP_POSTSER, p_nc_postser,
                       sizeof(p_nc_postser), "rm3_nc_postser_thunk")) {
    void *o_postser = NULL;
    if (opt_patch_vtable_slot(rep3_vtbl + SJ_REPLICA3_LIN_VOFF_POST_SER,
                              DST_OFF_RM3_NETCOMP_POSTSER,
                              (void *)sj_netcomp_post_serialize_hook,
                              &o_postser, "rm3_nc_postser_r20")) {
      g_orig_netcomp_postser = (netcomp_postser_fn)o_postser;
      ok |= 2;
    }
  }
  /* Opt 67A: Hook cNetworkComponent::Serialize (0xe3a50) for incremental sync. */
  if (g_opt_rm3_ser_v3 &&
      opt_verify_bytes(DST_OFF_COMP_USES32_FALSE, p_u32_false, sizeof(p_u32_false), "comp_u32_false") &&
      opt_verify_bytes(DST_OFF_COMP_USES32_TRUE, p_u32_true, sizeof(p_u32_true), "comp_u32_true")) {
    void *o_ser = NULL;
    if (opt_install_callorig(DST_OFF_NETCOMP_SERIALIZE_IMPL, p_nc_ser, 6,
                             (void *)sj_netcomp_serialize_hook, &o_ser,
                             "rm3_nc_ser_r24")) {
      g_orig_netcomp_serialize = (netcomp_ser_impl_fn)o_ser;
      ok |= 4;
    }
  }
  /* Opt 71E-3 & 71E-4: Hook cEntity::SerializeTags (0x1aa7e0) + patch 4
     SendSerializeIfChanged BitStream::Write(BitStream*) call sites. */
  if (g_opt_rm3_full_r28) {
    static const uint8_t p_ser_tags[16] = {
      0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x55,0x48,0x89,0xf5
    };
    static const uint8_t endbr64_4[4] = { 0xf3,0x0f,0x1e,0xfa };
    static const uint8_t p_bsw1[5] = {
      0xe8, SJ_REL32_BYTES(DST_OFF_BS_WRITE_BS_FN, DST_OFF_RM3_SSIC_BSWRITE_1 + 5UL)
    };
    static const uint8_t p_bsw2[5] = {
      0xe8, SJ_REL32_BYTES(DST_OFF_BS_WRITE_BS_FN, DST_OFF_RM3_SSIC_BSWRITE_2 + 5UL)
    };
    static const uint8_t p_bsw3[5] = {
      0xe8, SJ_REL32_BYTES(DST_OFF_BS_WRITE_BS_FN, DST_OFF_RM3_SSIC_BSWRITE_3 + 5UL)
    };
    static const uint8_t p_bsw4[5] = {
      0xe8, SJ_REL32_BYTES(DST_OFF_BS_WRITE_BS_FN, DST_OFF_RM3_SSIC_BSWRITE_4 + 5UL)
    };
    void *o_tags = NULL;
    if (opt_verify_bytes(DST_OFF_BS_ADD_BITS_REALLOC_FN, endbr64_4, 4, "bs_realloc_r28") &&
        opt_install_callorig(DST_OFF_ENT_SERIALIZE_TAGS_FN, p_ser_tags, 8,
                             (void *)sj_ent_serialize_tags_hook, &o_tags,
                             "ent_ser_tags_r28")) {
      g_orig_ent_serialize_tags = (ent_serialize_tags_fn)o_tags;
      ok |= 8;
    }
    if (opt_verify_bytes(DST_OFF_BS_WRITE_BS_FN, endbr64_4, 4, "bs_write_bs_r28") &&
        opt_verify_bytes(DST_OFF_RM3_SSIC_BSWRITE_1, p_bsw1, 5, "ssic_bsw1") &&
        opt_verify_bytes(DST_OFF_RM3_SSIC_BSWRITE_2, p_bsw2, 5, "ssic_bsw2") &&
        opt_verify_bytes(DST_OFF_RM3_SSIC_BSWRITE_3, p_bsw3, 5, "ssic_bsw3") &&
        opt_verify_bytes(DST_OFF_RM3_SSIC_BSWRITE_4, p_bsw4, 5, "ssic_bsw4") &&
        opt_patch_call_rel32(DST_OFF_RM3_SSIC_BSWRITE_1, p_bsw1, (void *)sj_bs_write_bs_fast_r28, "ssic_bsw1") &&
        opt_patch_call_rel32(DST_OFF_RM3_SSIC_BSWRITE_2, p_bsw2, (void *)sj_bs_write_bs_fast_r28, "ssic_bsw2") &&
        opt_patch_call_rel32(DST_OFF_RM3_SSIC_BSWRITE_3, p_bsw3, (void *)sj_bs_write_bs_fast_r28, "ssic_bsw3") &&
        opt_patch_call_rel32(DST_OFF_RM3_SSIC_BSWRITE_4, p_bsw4, (void *)sj_bs_write_bs_fast_r28, "ssic_bsw4")) {
      ok |= 16;
    }
  }
  return ok;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
typedef struct SjLinUtRm3Env {
  uintptr_t pie_base;
  int (*orig_send_ser)(void *conn, void *lsr, void *sp,
                       uint64_t a4, int a5, void *rm3, uint64_t a7);
  int (*orig_nc_ser)(void *net, void *sp);
  void (*orig_nc_postser)(void *rep);
} SjLinUtRm3Env;

SJ_OPT_API int sj_opt_ut_rm3_send_serialize(const SjLinUtRm3Env *env,
                                            void *conn, void *lsr, void *sp,
                                            uint64_t a4, int a5, void *rm3,
                                            uint64_t a7)
{
  uintptr_t saved_pie = g_opt_pie;
  rm3_send_serialize_fn saved_orig_ss = g_orig_rm3_send_serialize;
  netcomp_ser_impl_fn saved_orig_ser = g_orig_netcomp_serialize;
  int s_fast = g_opt_rm3_serialize_fast;
  int s_v2 = g_opt_rm3_ser_v2;
  int s_v3 = g_opt_rm3_ser_v3;
  int s_full = g_opt_rm3_full_r28;
  int s_75c = g_opt_opt75c_r34;
  int s_nv = g_opt_netvar_on;
  int rc;

  g_opt_pie = env->pie_base;
  g_orig_rm3_send_serialize = env->orig_send_ser;
  g_orig_netcomp_serialize = env->orig_nc_ser;
  g_opt_rm3_serialize_fast = 1;
  g_opt_rm3_ser_v2 = 1;
  g_opt_rm3_ser_v3 = 1;
  g_opt_rm3_full_r28 = 1;
  g_opt_opt75c_r34 = 0;
  g_opt_netvar_on = 1;
  rc = sj_rm3_send_serialize_hook(conn, lsr, sp, a4, a5, rm3, a7);
  g_opt_pie = saved_pie;
  g_orig_rm3_send_serialize = saved_orig_ss;
  g_orig_netcomp_serialize = saved_orig_ser;
  g_opt_rm3_serialize_fast = s_fast;
  g_opt_rm3_ser_v2 = s_v2;
  g_opt_rm3_ser_v3 = s_v3;
  g_opt_rm3_full_r28 = s_full;
  g_opt_opt75c_r34 = s_75c;
  g_opt_netvar_on = s_nv;
  return rc;
}

SJ_OPT_API int sj_opt_ut_rm3_netcomp_serialize(const SjLinUtRm3Env *env,
                                               void *net_ptr, void *sp_ptr)
{
  uintptr_t saved_pie = g_opt_pie;
  netcomp_ser_impl_fn saved_orig_ser = g_orig_netcomp_serialize;
  int s_v2 = g_opt_rm3_ser_v2;
  int s_v3 = g_opt_rm3_ser_v3;
  int s_full = g_opt_rm3_full_r28;
  int s_nv = g_opt_netvar_on;
  int rc;

  g_opt_pie = env->pie_base;
  g_orig_netcomp_serialize = env->orig_nc_ser;
  g_opt_rm3_ser_v2 = 1;
  g_opt_rm3_ser_v3 = 1;
  g_opt_rm3_full_r28 = 1;
  g_opt_netvar_on = 1;
  rc = sj_netcomp_serialize_hook(net_ptr, sp_ptr);
  g_opt_pie = saved_pie;
  g_orig_netcomp_serialize = saved_orig_ser;
  g_opt_rm3_ser_v2 = s_v2;
  g_opt_rm3_ser_v3 = s_v3;
  g_opt_rm3_full_r28 = s_full;
  g_opt_netvar_on = s_nv;
  return rc;
}

SJ_OPT_API void sj_opt_ut_rm3_netcomp_postser(const SjLinUtRm3Env *env,
                                              void *rep_ptr)
{
  uintptr_t saved_pie = g_opt_pie;
  netcomp_postser_fn saved_orig_post = g_orig_netcomp_postser;
  int s_v2 = g_opt_rm3_ser_v2;
  int s_v3 = g_opt_rm3_ser_v3;
  int s_full = g_opt_rm3_full_r28;
  int s_nv = g_opt_netvar_on;

  g_opt_pie = env->pie_base;
  g_orig_netcomp_postser = env->orig_nc_postser;
  g_opt_rm3_ser_v2 = 1;
  g_opt_rm3_ser_v3 = 1;
  g_opt_rm3_full_r28 = 1;
  g_opt_netvar_on = 1;
  sj_netcomp_post_serialize_hook(rep_ptr);
  g_opt_pie = saved_pie;
  g_orig_netcomp_postser = saved_orig_post;
  g_opt_rm3_ser_v2 = s_v2;
  g_opt_rm3_ser_v3 = s_v3;
  g_opt_rm3_full_r28 = s_full;
  g_opt_netvar_on = s_nv;
}
#endif

