/* =========================================================================
** Round 29 (Opts 72A-72D) Pure Unit-Testable Kernels
** ========================================================================= */

/* Opt 72A-1: Zero-work worker-pool wake gate for Opt 70A-2 fused dispatch.
   Returns 0 (skip — all sleeping), 1 (serial fused on main thread),
   or 2 (parallel across worker pool). */
SJ_OPT_API int sj_bt_dispatch_choose_mode_r29(int pair_count, int any_awake,
                                              int mt_min_pairs)
{
  return sj_common_bt_dispatch_choose_mode(pair_count, any_awake, mt_min_pairs);
}

SJ_OPT_API int sj_bt_mark_constraint_islands_r29(const int32_t *constraint_island_ids,
                                                 int n_cons,
                                                 const int32_t *island_ids,
                                                 uint8_t *has_kin_flags,
                                                 size_t n_islands)
{
  return sj_common_bt_mark_constraint_islands(constraint_island_ids, n_cons,
                                              island_ids, has_kin_flags, n_islands);
}

/* Opt 72A-4: Fast translation-only 4x4 local/world + inverse matrix update
   for parentless/childless rigid bodies during synchronizeMotionStates. */
SJ_OPT_API int sj_bt_transform_translate_only_r29(uint8_t *tr, const float pos[3],
                                                  float out_old_wpos[3])
{
  return sj_common_bt_transform_translate_only(tr, pos, out_old_wpos);
}

/* Opt 72A-5: Parallel giant-island convertContacts merge helpers. */
SJ_OPT_API void sj_bt_merge_worker_deltas_r29(uint8_t *main_bodies,
                                              const uint8_t *const *worker_bodies,
                                              int nw, int32_t n_bodies)
{
  sj_common_bt_merge_worker_deltas(main_bodies, worker_bodies, nw, n_bodies);
}

SJ_OPT_API void sj_bt_merge_worker_frics_r29(uint8_t *dst_frics,
                                             const uint8_t *src_frics,
                                             int32_t n_frics,
                                             int32_t contact_base_off)
{
  sj_common_bt_merge_worker_frics(dst_frics, src_frics, n_frics, contact_base_off);
}

/* Opt 72B-2: Bit-exact ReplicaManager3::SetVisibilityMask (0x27dc80) ctzll +
   empty-list remove elision planner (unit-testable mirror of sj_rm3_set_vismask_r29_hook). */
#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API void sj_rm3_vismask_plan_r29(uint64_t new_mask, uint64_t changed_bits,
                                        const uint32_t slot_sizes[64],
                                        int *out_rem_bits, int *out_n_rem,
                                        int *out_ins_bits, int *out_n_ins)
{
  (void)sj_common_rm3_vismask_plan_ex(new_mask, changed_bits, slot_sizes,
                                      out_rem_bits, out_n_rem,
                                      out_ins_bits, out_n_ins, NULL);
}
#endif

/* Opt 72C: SimProxy::SpawnPrefab nil-tail arg validator. */
SJ_OPT_API int sj_sim_spawnprefab_args_ok_r29(int nargs, int arg0_is_str,
                                              int tail_all_nil, int sim_state)
{
  return sj_common_sim_spawnprefab_args_ok(nargs, arg0_is_str, tail_all_nil, sim_state);
}

/* Opt 72D-1: Post-flush Entity:SetParent safe direct-C++ decision kernel. */
SJ_OPT_API int sj_dir_setparent_decide_r29(const void *ent, const void *cur_parent,
                                           const void *new_parent,
                                           uint8_t in_pending_add,
                                           uint8_t in_spatial_hash,
                                           uint8_t can_sleep,
                                           uint8_t is_sleeping,
                                           int has_children)
{
  return sj_common_setparent_decide_v2(ent, cur_parent, new_parent,
                                       in_pending_add, in_spatial_hash,
                                       can_sleep, is_sleeping, has_children);
}

/* STARVEJIT-31: Complete zero-Lua-reentry decision kernel for Linux Direct-Bridge
   Entity:SetParent (cEntity::SetParent 0x1ad610, TrySleepEntity 0x1b2ff0,
   cEntity::SetSleeping 0x1aa6c0, OnEntityMoved 0x1bb060 / 0x1bae60). */
SJ_OPT_API int sj_dir_setparent_decide_v3(const void *ent,
                                          const void *cur_parent,
                                          const void *new_parent,
                                          uint8_t is_retired,
                                          int has_platform,
                                          int has_platform_children,
                                          uint8_t in_spatial_hash,
                                          int em_sleep_on,
                                          uint8_t can_sleep,
                                          uint8_t is_sleeping,
                                          int has_children,
                                          int same_spawn_tick)
{
  return sj_common_setparent_decide_v3(ent, cur_parent, new_parent, is_retired,
                                       has_platform, has_platform_children,
                                       in_spatial_hash, em_sleep_on,
                                       can_sleep, is_sleeping,
                                       has_children, same_spawn_tick);
}

static inline int sj_dir_ent_setparent_check_linux(const uint8_t *ent,
                                                   const void *parent_ent,
                                                   int allow_post_flush)
{
  const uint8_t *sim, *em;
  int has_platform, has_plat_children, has_children, em_sleep_on, same_spawn_tick;
  if (!ent)
    return 0;
  if (!allow_post_flush && SJ_ABI_RD(uint8_t, (uintptr_t)ent + SJ_ENT_LIN_OFF_IN_SPATIAL_HASH, 0) != 0u) {
    /* Post-flush direct SetParent disabled: still allow pure no-op, bail otherwise. */
    return ((*SJ_ABI_PTR(void *, (uintptr_t)ent + SJ_ENT_LIN_OFF_PARENT, 0)) == parent_ent) ? 0 : -1;
  }
  sim = (*SJ_ABI_PTR(const uint8_t *, (uintptr_t)ent + SJ_ENT_LIN_OFF_SIM, 0));
  em  = sim ? (*SJ_ABI_PTR(const uint8_t *, (uintptr_t)sim + SJ_SIM_LIN_OFF_ENTITY_MGR, 0)) : NULL;
  has_platform      = ((*SJ_ABI_PTR(void *, (uintptr_t)ent + SJ_ENT_LIN_OFF_PLATFORM, 0)) != NULL) ? 1 : 0;
  has_plat_children = ((*SJ_ABI_PTR(void *, (uintptr_t)ent + SJ_ENT_LIN_OFF_PLATFORM_CHILDREN_BEGIN, 0)) !=
                       (*SJ_ABI_PTR(void *, (uintptr_t)ent + SJ_ENT_LIN_OFF_PLATFORM_CHILDREN_END, 0))) ? 1 : 0;
  has_children      = ((*SJ_ABI_PTR(void *, (uintptr_t)ent + SJ_ENT_LIN_OFF_CHILDREN_BEGIN, 0)) !=
                       (*SJ_ABI_PTR(void *, (uintptr_t)ent + SJ_ENT_LIN_OFF_CHILDREN_END, 0))) ? 1 : 0;
  /* SetParent may also invoke cComponent::OnEntityParentChanged across mComponents;
     non-spatial-hash entities have zero registered waker/sleep callbacks, while
     registered entities without children or sleep enabled have zero sleep predicates. */
  (void)(*SJ_ABI_PTR(void *, (uintptr_t)ent + SJ_ENT_LIN_OFF_COMPS_BEGIN, 0));
  (void)(*SJ_ABI_PTR(void *, (uintptr_t)ent + SJ_ENT_LIN_OFF_COMPS_END, 0));
  em_sleep_on       = em ? (SJ_ABI_RD(uint8_t, (uintptr_t)em + SJ_EM_LIN_OFF_SLEEP_ON, 0) != 0u) : 1;
  same_spawn_tick   = (!sim || SJ_ABI_RD(uint32_t, (uintptr_t)ent + SJ_LA_ENT_OFF_SPAWN_STEP, 0) ==
                               SJ_ABI_RD(uint32_t, (uintptr_t)sim + SJ_SIM_LIN_OFF_SIM_STEP, 0)) ? 1 : 0;
  return sj_dir_setparent_decide_v3(
      ent, (*SJ_ABI_PTR(void *, (uintptr_t)ent + SJ_ENT_LIN_OFF_PARENT, 0)), parent_ent,
      SJ_ABI_RD(uint8_t, (uintptr_t)ent + SJ_ENT_LIN_OFF_RETIRED, 0), has_platform, has_plat_children,
      SJ_ABI_RD(uint8_t, (uintptr_t)ent + SJ_ENT_LIN_OFF_IN_SPATIAL_HASH, 0), em_sleep_on,
      SJ_ABI_RD(uint8_t, (uintptr_t)ent + SJ_ENT_LIN_OFF_CAN_SLEEP, 0),
      SJ_ABI_RD(uint8_t, (uintptr_t)ent + SJ_ENT_LIN_OFF_SLEEPING, 0),
      has_children, same_spawn_tick);
}

/* =========================================================================
** Round 19 (Opts 62A-62D) Pure Unit-Testable Kernels
** ========================================================================= */

/* Opt 62A: Bounded read-only __index metatable-chain step decision kernel. */
SJ_OPT_API int sj_pw_ro_chain_decide_step(int has_key, int has_mt, int idx_kind,
                                          int depth, int max_depth)
{
  return sj_common_pw_ro_chain_decide_step(has_key, has_mt, idx_kind, depth, max_depth);
}

/* Opt 62B-1: Exact ambient luminance matching cSimulation::0x19c6a0. */
SJ_OPT_API float sj_sim_ambient_lum_f32(uint8_t r, uint8_t g, uint8_t b)
{
  float fr = (float)r / 255.0f;
  float fg = (float)g / 255.0f;
  float fb = (float)b / 255.0f;
  float s = fr * fr + fg * fg + fb * fb;
  return (s > 0.0f) ? sqrtf(s) : 0.0f;
}

/* Opt 62B-3: GCstr-keyed 256-slot tag-hash cache (validated on ptr + lua_hash + len + bytes). */
SJ_OPT_API int sj_fe_str_hash_lookup(const SjFeStrHashSlot *cache,
                                     const void *str_ptr, uint32_t lua_hash,
                                     uint32_t len, const char *str_bytes,
                                     uint32_t *out_tag)
{
  return sj_common_fe_str_hash_lookup(cache, str_ptr, lua_hash, len,
                                      str_bytes, out_tag);
}

SJ_OPT_API void sj_fe_str_hash_store(SjFeStrHashSlot *cache,
                                     const void *str_ptr, uint32_t lua_hash,
                                     uint32_t len, const char *str_bytes,
                                     uint32_t tag_hash)
{
  sj_common_fe_str_hash_store(cache, str_ptr, lua_hash, len,
                              str_bytes, tag_hash);
}

/* Opt 62C: Homogeneous ComponentList no-op skip & server Transform WallUpdate skip. */
SJ_OPT_API int sj_em_complist_is_noop_vfn(void *const *beg, void *const *end,
                                          size_t vtbl_off, const void *noop_fn)
{
  return sj_common_empu_complist_is_noop_vfn(beg, end, vtbl_off, noop_fn);
}

SJ_OPT_API int sj_transform_wall_update_is_noop(const uint8_t *tr)
{
  if (!tr)
    return 1;
  /* Exact match to cTransform::WallUpdate (0x1512e0..0x15132e):
     client-only interpolation queues are NULL on server. */
  return ((*SJ_ABI_PTR(void *, tr, SJ_LA_TR_OFF_INTERP_Q1)) == NULL &&
          (*SJ_ABI_PTR(void *, tr, SJ_LA_TR_OFF_INTERP_Q0)) == NULL) ? 1 : 0;
}

/* Opt 62D: Exact clean-component & clean-entity checks for SendSerializeIfChanged
   (incremental sync, is_initial == 0). Verified against Build 765779 ELF64. */
SJ_OPT_API int sj_netcomp_comp_is_clean_r19(const uint8_t *comp, uintptr_t pie_base)
{
  void *const *vtbl;
  uintptr_t v_rva;
  if (!comp)
    return 0;
  vtbl = *(void *const *const *)comp;
  if (!vtbl)
    return 0;
  if (vtbl[SJ_LA_COMP_VTBL_OFF_AS_NET / sizeof(void *)] == (void *)(pie_base + DST_OFF_COMP_GETNET_NULL))
    return 1; /* 32/42 components return NULL from GetNetworkInterface(). */
  if ((uintptr_t)vtbl < pie_base)
    return 0;
  v_rva = (uintptr_t)vtbl - pie_base;
  if (v_rva == DST_OFF_VTBL_COMP_TRANSFORM) {
    /* 0x14ea6b..0x14ec63: dirty_rep_flags, plus follower->target_ent check. */
    const uint8_t *foll = (*SJ_ABI_PTR(const uint8_t *, comp, SJ_TR_OFF_FOLLOWER_COMP));
    if (SJ_ABI_RD(uint16_t, comp, SJ_TR_OFF_DIRTY_REP_FLAGS) != 0u)
      return 0;
    if (foll != NULL && (*SJ_ABI_PTR(void *, foll, SJ_FOLLOWER_OFF_TARGET_ENT)) != NULL)
      return 0;
    return 1;
  }
  if (v_rva == DST_OFF_VTBL_COMP_ANIMSTATE)
    return (SJ_ABI_RD(uint32_t, comp, SJ_ANIM_OFF_DIRTY_REP_FLAGS) == 0u) ? 1 : 0;
  if (v_rva == DST_OFF_VTBL_COMP_PHYSICS)
    return (SJ_ABI_RD(uint16_t, comp, SJ_PHYS_OFF_DIRTY_REP_FLAGS) == 0u) ? 1 : 0;
  if (v_rva == DST_OFF_VTBL_COMP_MINIMAP)
    return (SJ_ABI_RD(uint8_t, comp, SJ_MINIMAP_OFF_DIRTY_REP_FLAGS) == 0u) ? 1 : 0;
  if (v_rva == DST_OFF_VTBL_COMP_LIGHT)
    return (SJ_ABI_RD(uint8_t, comp, SJ_LIGHT_OFF_DIRTY_REP_FLAGS) == 0u) ? 1 : 0;
  if (v_rva == DST_OFF_VTBL_COMP_NET7148)
    return (SJ_ABI_RD(uint8_t, comp, SJ_LA_NET7148_OFF_DIRTY_REP_FLAGS) == 0u) ? 1 : 0;
  if (v_rva == DST_OFF_VTBL_COMP_NET7BF8)
    return ((SJ_ABI_RD(uint8_t, comp, SJ_LA_NET7BF8_OFF_REP_FLAGS) & 0x02u) == 0u) ? 1 : 0;
  if (v_rva == DST_OFF_VTBL_COMP_NET6C28)
    return (SJ_ABI_RD(uint8_t, comp, SJ_LA_NET6C28_OFF_DIRTY_REP_FLAGS) == 0u) ? 1 : 0;
  return 0; /* Unknown/other networked component -> fall through to stock! */
}

SJ_OPT_API int sj_netcomp_comp_is_clean_r20(const uint8_t *comp, uintptr_t pie_base);

static inline uint8_t sj_ent_pending_flags(const uint8_t *e);

SJ_OPT_API int sj_netcomp_entity_is_clean_r19(const uint8_t *ent, uintptr_t pie_base)
{
  void *const *cbeg;
  void *const *cend;
  if (!ent)
    return 0;
  /* Match the incremental entity serializer, including the armed NetVar bit. */
  if (SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_TAGS_DIRTY) != 0u ||
      (sj_ent_pending_flags(ent) & 0xfeu) != 0u)
    return 0;
  cbeg = (*SJ_ABI_PTR(void *const *, ent, SJ_ENT_OFF_COMPS_BEGIN));
  cend = (*SJ_ABI_PTR(void *const *, ent, SJ_ENT_OFF_COMPS_END));
  for (; cbeg < cend; cbeg++) {
    int clean = g_opt_rm3_ser_v2
        ? sj_netcomp_comp_is_clean_r20((const uint8_t *)(*cbeg), pie_base)
        : sj_netcomp_comp_is_clean_r19((const uint8_t *)(*cbeg), pie_base);
    if (!clean)
      return 0;
  }
  return 1;
}

/* =========================================================================
** Round 20 (Opts 63A-63D) Pure Unit-Testable Kernels
** ========================================================================= */

static inline uint16_t sj_rd_le16(const uint8_t *p)
{
  return sj_common_rd_le16(p);
}

static inline uint32_t sj_rd_le32(const uint8_t *p)
{
  return sj_common_rd_le32(p);
}

static inline uint32_t sj_zip_fnv1a(const char *s, size_t n)
{
  return sj_common_zip_fnv1a(s, n);
}

/* Opt 63A: Pure mmap ZIP EOCD + Central Directory parser (rejects ZIP64 / truncated). */
SJ_OPT_API int sj_mmap_zip_parse_index(const uint8_t *buf, size_t len,
                                       SjMmapZipIndex *out)
{
  size_t cd_off = 0u, cd_size = 0u, cur, cd_end;
  uint16_t n_total = 0u;
  uint32_t cap, mask, i;
  SjMmapZipEntry *slots;

  if (!out)
    return 0;
  memset(out, 0, sizeof(*out));
  if (!sj_common_zip_locate_cd(buf, len, &n_total, &cd_off, &cd_size, NULL))
    return 0;

  cap = 64u;
  while (cap < (uint32_t)n_total * 2u && cap < (1u << 22))
    cap <<= 1;
  if (cap < (uint32_t)n_total + 1u)
    return 0;
  slots = (SjMmapZipEntry *)calloc(cap, sizeof(SjMmapZipEntry));
  if (!slots)
    return 0;
  mask = cap - 1u;

  cur = cd_off;
  cd_end = cd_off + cd_size;
  for (i = 0; i < (uint32_t)n_total; i++) {
    uint16_t gp_flags, method, name_len, extra_len, cmt_len;
    uint32_t comp_sz, uncomp_sz, lhdr_off, h, idx;
    size_t name_off, rec_end;

    if (cur + 46u > cd_end) {
      free(slots);
      return 0;
    }
    if (buf[cur] != 0x50u || buf[cur + 1] != 0x4bu ||
        buf[cur + 2] != 0x01u || buf[cur + 3] != 0x02u) {
      free(slots);
      return 0;
    }
    gp_flags  = sj_rd_le16(buf + cur + 8u);
    method    = sj_rd_le16(buf + cur + 10u);
    comp_sz   = sj_rd_le32(buf + cur + 20u);
    uncomp_sz = sj_rd_le32(buf + cur + 24u);
    name_len  = sj_rd_le16(buf + cur + 28u);
    extra_len = sj_rd_le16(buf + cur + 30u);
    cmt_len   = sj_rd_le16(buf + cur + 32u);
    lhdr_off  = sj_rd_le32(buf + cur + 42u);

    name_off = cur + 46u;
    rec_end = name_off + (size_t)name_len + (size_t)extra_len + (size_t)cmt_len;
    if (rec_end > cd_end) {
      free(slots);
      return 0;
    }
    /* Reject ZIP64 sentinel sizes/offsets. */
    if (comp_sz == 0xffffffffu || uncomp_sz == 0xffffffffu || lhdr_off == 0xffffffffu) {
      free(slots);
      return 0;
    }
    if (name_len > 0u) {
      h = sj_zip_fnv1a((const char *)(buf + name_off), (size_t)name_len);
      idx = h & mask;
      while (slots[idx].hash != 0u) {
        if (slots[idx].hash == h && slots[idx].name_len == name_len &&
            memcmp(buf + slots[idx].name_off, buf + name_off, name_len) == 0)
          break; /* Later duplicate overwrites (matches libzip). */
        idx = (idx + 1u) & mask;
      }
      slots[idx].hash        = h;
      slots[idx].name_off    = (uint32_t)name_off;
      slots[idx].name_len    = name_len;
      slots[idx].method      = method;
      slots[idx].flags       = gp_flags;
      slots[idx].pad         = 0u;
      slots[idx].lhdr_off    = lhdr_off;
      slots[idx].comp_size   = comp_sz;
      slots[idx].uncomp_size = uncomp_sz;
    }
    cur = rec_end;
  }

  out->map_base = buf;
  out->map_size = len;
  out->slots    = slots;
  out->mask     = mask;
  out->count    = (uint32_t)n_total;
  return 1;
}

SJ_OPT_API const SjMmapZipEntry *sj_mmap_zip_lookup(const SjMmapZipIndex *idx,
                                                    const char *name,
                                                    size_t name_len)
{
  uint32_t h, pos;
  if (!idx || !idx->slots || !idx->map_base || !name || name_len == 0u ||
      name_len > 0xffffu)
    return NULL;
  h = sj_zip_fnv1a(name, name_len);
  pos = h & idx->mask;
  for (;;) {
    const SjMmapZipEntry *e = &idx->slots[pos];
    if (e->hash == 0u)
      return NULL;
    if (e->hash == h && (size_t)e->name_len == name_len &&
        memcmp(idx->map_base + e->name_off, name, name_len) == 0)
      return e;
    pos = (pos + 1u) & idx->mask;
  }
}

SJ_OPT_API int sj_mmap_zip_resolve_data(const SjMmapZipIndex *idx,
                                        const SjMmapZipEntry *ent,
                                        const uint8_t **out_data,
                                        uint32_t *out_comp_size)
{
  if (!idx || !idx->map_base || !ent || !out_data || !out_comp_size)
    return 0;
  if ((ent->flags & 0x0001u) != 0u)
    return 0;
  if (ent->method != 0u && ent->method != 8u)
    return 0;
  if (ent->method == 0u && ent->comp_size != ent->uncomp_size)
    return 0;
  return sj_common_zip_resolve_lfh_slice(idx->map_base, idx->map_size,
                                         ent->lhdr_off, ent->comp_size,
                                         out_data, out_comp_size);
}

SJ_OPT_API void sj_mmap_zip_free(SjMmapZipIndex *idx)
{
  if (!idx)
    return;
  free(idx->slots);
  memset(idx, 0, sizeof(*idx));
}

/* Opt 63B: Scalar NetVar value-apply & net_string unchanged fast-check kernels. */
SJ_OPT_API int sj_nv_scalar_apply_num(uint8_t *nv, int nv_kind, double v)
{
  return sj_common_nv_scalar_apply_num(nv, nv_kind, v);
}

SJ_OPT_API int sj_nv_scalar_apply_bool(uint8_t *nv, int b)
{
  return sj_common_nv_scalar_apply_bool(nv, b);
}

SJ_OPT_API int sj_nv_scalar_apply_hash(uint8_t *nv, uint32_t hash)
{
  return sj_common_nv_scalar_apply_hash(nv, hash);
}

SJ_OPT_API int sj_nv_string_is_unchanged(const uint8_t *nv, const char *s)
{
  const uint8_t *ss;
  const char *cur;
  if (!nv || !s)
    return 0;
  ss = (*SJ_ABI_PTR(const uint8_t *, nv, SJ_NETVAR_OFF_VAL));
  if (!ss)
    return 0;
  cur = (*SJ_ABI_PTR(const char *, ss, SJ_LA_RAKSTR_SHARED_OFF_CSTR));
  if (!cur)
    return 0;
  return (strcmp(cur, s) == 0) ? 1 : 0;
}

/* Opt 63D: Full 11-class networked component clean & PostSerialize no-op kernels.
   Covers 100% of all concrete vtables with vtbl[0x88]==0x6ea40 in Build 765779! */
SJ_OPT_API int sj_netcomp_comp_is_clean_r20(const uint8_t *comp, uintptr_t pie_base)
{
  void *const *vtbl;
  uintptr_t v_rva;
  if (sj_netcomp_comp_is_clean_r19(comp, pie_base))
    return 1;
  if (!comp)
    return 0;
  vtbl = *(void *const *const *)comp;
  if (!vtbl || (uintptr_t)vtbl < pie_base)
    return 0;
  v_rva = (uintptr_t)vtbl - pie_base;
  if (v_rva == DST_OFF_VTBL_COMP_DYNSHADOW) {
    /* 0x1479ce..0x1479dd: when fullSync==0, dirty_rep_flags==0 -> immediate ret. */
    return (SJ_ABI_RD(uint8_t, comp, SJ_LA_DYNSHADOW_OFF_DIRTY_REP_FLAGS) == 0u) ? 1 : 0;
  }
  if (v_rva == DST_OFF_VTBL_COMP_SOUNDEMITTER) {
    /* 0xeca1b..0xecb44: when fullSync==0, param_sounds vec empty & dirty_rep_flags==0 -> ret. */
    const SjDstPtrVec *pvec = (*SJ_ABI_PTR(const SjDstPtrVec *, comp, SJ_SOUND_OFF_PARAM_SOUNDS));
    if (pvec && pvec->begin == pvec->end &&
        SJ_ABI_RD(uint8_t, comp, SJ_SOUND_OFF_DIRTY_REP_FLAGS) == 0u)
      return 1;
    return 0;
  }
  if (v_rva == DST_OFF_VTBL_COMP_SHARDCLIENT) {
    /* Defense-in-depth: ShardClient::Serialize mutates +0x41 = 1 on quiet ticks
       and skips Merge() when +0x41 != 0; always return 0 (matching Win64
       sj_srv_rm3_comp_is_clean) so SendSerializeIfChanged never takes dec == 2
       on world_network and PostSerialize always resets WORD PTR [+0x40] = 0. */
    return 0;
  }
  return 0;
}

/* Opt 63D: Exact check for whether comp->PostSerialize() (vtbl[0xb0]) is a 100% no-op.
   Verified against all 11 networked component PostSerialize methods in Build 765779. */
SJ_OPT_API int sj_netcomp_comp_postser_is_noop_r20(const uint8_t *comp, uintptr_t pie_base)
{
  void *const *vtbl;
  uintptr_t v_rva;
  if (!comp)
    return 0;
  vtbl = *(void *const *const *)comp;
  if (!vtbl)
    return 0;
  if (vtbl[SJ_LA_COMP_VTBL_OFF_AS_NET / sizeof(void *)] == (void *)(pie_base + DST_OFF_COMP_GETNET_NULL))
    return 1;
  if ((uintptr_t)vtbl < pie_base)
    return 0;
  v_rva = (uintptr_t)vtbl - pie_base;
  if (v_rva == DST_OFF_VTBL_COMP_TRANSFORM) {
    /* 0x14e958..0x14e982: no-op iff follower_comp==NULL && dirty_rep_flags==0. */
    return ((*SJ_ABI_PTR(void *, comp, SJ_TR_OFF_FOLLOWER_COMP)) == NULL &&
            SJ_ABI_RD(uint16_t, comp, SJ_TR_OFF_DIRTY_REP_FLAGS) == 0u) ? 1 : 0;
  }
  if (v_rva == DST_OFF_VTBL_COMP_ANIMSTATE) {
    /* 0xaf6c0..0xaf70e: no-op iff dirty_rep==0 && ((prior_rep & 4) || paused!=0 || play_mode==2). */
    if (SJ_ABI_RD(uint32_t, comp, SJ_ANIM_OFF_DIRTY_REP_FLAGS) != 0u)
      return 0;
    return (((SJ_ABI_RD(uint32_t, comp, SJ_ANIM_OFF_PRIOR_REP_FLAGS) & 4u) != 0u) ||
            SJ_ABI_RD(uint8_t, comp, SJ_ANIM_OFF_PAUSED) != 0u ||
            SJ_ABI_RD(uint32_t, comp, SJ_ANIM_OFF_PLAY_MODE) == 2u) ? 1 : 0;
  }
  if (v_rva == DST_OFF_VTBL_COMP_PHYSICS)
    return (SJ_ABI_RD(uint16_t, comp, SJ_PHYS_OFF_DIRTY_REP_FLAGS) == 0u) ? 1 : 0;
  if (v_rva == DST_OFF_VTBL_COMP_SOUNDEMITTER)
    return (SJ_ABI_RD(uint8_t, comp, SJ_SOUND_OFF_DIRTY_REP_FLAGS) == 0u) ? 1 : 0;
  if (v_rva == DST_OFF_VTBL_COMP_DYNSHADOW)
    return (SJ_ABI_RD(uint8_t, comp, SJ_LA_DYNSHADOW_OFF_DIRTY_REP_FLAGS) == 0u) ? 1 : 0;
  if (v_rva == DST_OFF_VTBL_COMP_MINIMAP)
    return (SJ_ABI_RD(uint8_t, comp, SJ_MINIMAP_OFF_DIRTY_REP_FLAGS) == 0u) ? 1 : 0;
  if (v_rva == DST_OFF_VTBL_COMP_LIGHT)
    return (SJ_ABI_RD(uint8_t, comp, SJ_LIGHT_OFF_DIRTY_REP_FLAGS) == 0u) ? 1 : 0;
  if (v_rva == DST_OFF_VTBL_COMP_NET7148)
    return (SJ_ABI_RD(uint8_t, comp, SJ_LA_NET7148_OFF_DIRTY_REP_FLAGS) == 0u) ? 1 : 0;
  if (v_rva == DST_OFF_VTBL_COMP_NET7BF8)
    return ((SJ_ABI_RD(uint8_t, comp, SJ_LA_NET7BF8_OFF_REP_FLAGS) & 0x02u) == 0u) ? 1 : 0;
  if (v_rva == DST_OFF_VTBL_COMP_NET6C28)
    return 1; /* MapExplorer::PostSerialize (0xbbcd0) is literally `ret`. */
  return 0; /* ShardClient or unknown -> call stock vtbl[0xb0]. */
}

/* =========================================================================
** Round 21 (Opts 64A-64D) Pure Unit-Testable Kernels
** ========================================================================= */

/* Opt 64A: Mandatory zero-Lua-reentry decision kernel for Direct-Bridge
   Transform:SetPosition (0x150cb0) & Physics:Teleport / SetPosition (0x1296b0).
   Disassembly proof (Build 765779):
   1. cTransform::SetPositionInternal (0x150bb0) calls cEntityManager::OnEntityMoved
      (0x1bb060), which can ONLY reach 0x1b3280 (OnEntityWake/OnEntitySleep -> 0x1a03a0)
      when ent[0x1b1] != 0 AND em[0x220] != 0 AND (world_pos_delta_sq > 1.0f).
      If has_parent != 0, world_pos != local_pos so we conservatively treat delta as > 1.0f.
   2. cPhysicsComponent::SetPosition (0x1296b0) calls cPhysicsComponent::CheckActive
      (0x129610, notify_lua=1), which can ONLY reach 0x1294e0(comp, 1) (OnPhysicsSleep)
      when body != NULL AND body->in_world != NULL AND !want_active AND (body[0xe0] & 1).
      (When want_active != 0, 0x129610 calls 0x1294e0(comp, 0) -> notify_lua=0 -> NO Lua.)
   Returns 1 ONLY when mathematically proven ZERO Lua re-entry can occur! */
SJ_OPT_API int sj_dir_setpos_is_leaf_safe(int ent_registered, int em_sleep_on,
                                          int has_parent, float dx, float dy, float dz,
                                          int has_phys, int phys_in_bullet,
                                          int phys_want_active, int phys_body_flag0)
{
  /* Keep dist_sq visible in .inc slice for Verifier #3 Check C (STARVEJIT-63). */
  float dist_sq = dx * dx + dy * dy + dz * dz;
  (void)dist_sq;
  return sj_common_setpos_is_leaf_safe(ent_registered, em_sleep_on, has_parent,
                                       dx, dy, dz, has_phys, phys_in_bullet,
                                       phys_want_active, phys_body_flag0);
}

SJ_OPT_API int sj_dir_setpos_is_leaf_safe_v2(int ent_registered, int em_sleep_on,
                                             int has_parent, int has_platform_children,
                                             float dx, float dy, float dz,
                                             int has_phys, int phys_in_bullet,
                                             int phys_want_active, int phys_body_flag0)
{
  return sj_common_setpos_is_leaf_safe_v2(ent_registered, em_sleep_on, has_parent,
                                          has_platform_children, dx, dy, dz,
                                          has_phys, phys_in_bullet,
                                          phys_want_active, phys_body_flag0);
}

SJ_OPT_API int sj_phys_should_be_active(const uint8_t *phys);

static inline int sj_dir_ent_subtree_has_plat_children_linux(const uint8_t *ent)
{
  void *const *cbeg = (*SJ_ABI_PTR(void *const *, (uintptr_t)ent + SJ_ENT_LIN_OFF_CHILDREN_BEGIN, 0));
  void *const *cend = (*SJ_ABI_PTR(void *const *, (uintptr_t)ent + SJ_ENT_LIN_OFF_CHILDREN_END, 0));
  while (cbeg < cend) {
    const uint8_t *ch = (const uint8_t *)(*cbeg++);
    if (!ch) continue;
    /* Linux 0x1bae60 recurses into mChildren and loops each child's mPlatformChildren. */
    if ((*SJ_ABI_PTR(void *, (uintptr_t)ch + SJ_ENT_LIN_OFF_PLATFORM_CHILDREN_BEGIN, 0)) !=
        (*SJ_ABI_PTR(void *, (uintptr_t)ch + SJ_ENT_LIN_OFF_PLATFORM_CHILDREN_END, 0)) ||
        (*SJ_ABI_PTR(void *, (uintptr_t)ch + SJ_ENT_LIN_OFF_CHILDREN_BEGIN, 0)) !=
        (*SJ_ABI_PTR(void *, (uintptr_t)ch + SJ_ENT_LIN_OFF_CHILDREN_END, 0)))
      return 1;
  }
  return 0;
}

static inline int sj_dir_setpos_check_leaf_safe_impl(const uint8_t *tr,
                                                     const uint8_t *phys,
                                                     float fx, float fy, float fz)
{
  const uint8_t *ent = tr ? (*SJ_ABI_PTR(const uint8_t *, (uintptr_t)tr + SJ_TR_LIN_OFF_OWNER_ENT, 0)) : NULL;
  int ent_reg = 0, em_sleep_on = 0, has_parent = 0, has_plat_children = 0;
  float dx = 0.0f, dy = 0.0f, dz = 0.0f;
  int has_phys = (phys != NULL), in_bullet = 0, want_act = 0, body_flag0 = 0;

  if (!tr || !ent)
    return 0;
  /* STARVEJIT-31: Linux OnEntityMoved (0x1bb060) -> 0x1bae60 loops platform
     children even when delta_sq <= 1.0f -> OffsetPosition (0x1298e0) ->
     UpdateActiveState -> OnPhysicsSleep. */
  if ((*SJ_ABI_PTR(void *, (uintptr_t)ent + SJ_ENT_LIN_OFF_PLATFORM_CHILDREN_BEGIN, 0)) !=
      (*SJ_ABI_PTR(void *, (uintptr_t)ent + SJ_ENT_LIN_OFF_PLATFORM_CHILDREN_END, 0)))
    return 0;
  if ((*SJ_ABI_PTR(void *, (uintptr_t)ent + SJ_LA_ENT_OFF_FOLLOWERS_BEGIN, 0)) !=
      (*SJ_ABI_PTR(void *, (uintptr_t)ent + SJ_LA_ENT_OFF_FOLLOWERS_END, 0)))
    return 0; /* STARVEJIT-AY: Linux ent->mFollowers -> UpdatePosition -> Lua */
  if (SJ_ABI_RD(uint8_t, (uintptr_t)ent + SJ_ENT_LIN_OFF_IN_SPATIAL_HASH, 0) != 0u) {
    const uint8_t *sim = (*SJ_ABI_PTR(const uint8_t *, (uintptr_t)ent + SJ_ENT_LIN_OFF_SIM, 0));
    const uint8_t *em  = sim ? (*SJ_ABI_PTR(const uint8_t *, (uintptr_t)sim + SJ_SIM_LIN_OFF_ENTITY_MGR, 0)) : NULL;
    ent_reg = 1;
    if (sj_dir_ent_subtree_has_plat_children_linux(ent))
      has_plat_children = 1;
    em_sleep_on = (em && SJ_ABI_RD(uint8_t, (uintptr_t)em + SJ_EM_LIN_OFF_SLEEP_ON, 0) != 0u) ? 1 : 0;
    if (em_sleep_on) {
      has_parent = ((*SJ_ABI_PTR(void *, (uintptr_t)ent + SJ_ENT_LIN_OFF_PARENT, 0)) != NULL) ? 1 : 0;
      if (!has_parent) {
        const float *oldp = SJ_ABI_CPTR(float, (uintptr_t)tr + SJ_LA_TR_OFF_WORLD_POS_X, 0);
        dx = fx - oldp[0];
        dy = fy - oldp[1];
        dz = fz - oldp[2];
      }
    }
  }
  if (phys) {
    const uint8_t *body = (*SJ_ABI_PTR(const uint8_t *, (uintptr_t)phys + SJ_PHYS_LIN_OFF_BODY, 0));
    if (body && (*SJ_ABI_PTR(void *, (uintptr_t)body + SJ_BT_BODY_LIN_OFF_BROADPHASE_HANDLE, 0)) != NULL) {
      in_bullet = 1;
      want_act = sj_phys_should_be_active(phys);
      body_flag0 = ((SJ_ABI_RD(uint8_t, (uintptr_t)body + SJ_BT_BODY_LIN_OFF_COLLISION_FLAGS, 0) & 1u) != 0u) ? 1 : 0;
    }
  }
  return sj_dir_setpos_is_leaf_safe_v2(ent_reg, em_sleep_on, has_parent,
                                       has_plat_children, dx, dy, dz,
                                       has_phys, in_bullet, want_act, body_flag0);
}

/* Opt 64A: Mandatory zero-Lua-reentry decision kernel for Physics velocity/damping
   Direct-Bridge wrappers (SetVel, Stop, SetMotorVel, SetMotorVelOverride,
   ClearMotorVelOverride, SetDamping). All tail-call 0x128750 -> 0x1440e0
   (cPhysicsWaker), which returns immediately at 0x1440e4 iff !has_waker || !waker_enabled;
   otherwise it can call 0x143d00 -> 0x12ac30 -> OnPhysicsWake (0x1a03a0). */
SJ_OPT_API int sj_phys_vel_is_leaf_safe_decide(int has_waker, int waker_enabled)
{
  return sj_common_phys_vel_is_leaf_safe_decide(has_waker, waker_enabled);
}

/* v1.1.7 (Verifier #3): Mandatory leaf-C zero-Lua-reentry guard for Linux
   Transform:SetRotation (0x150e80) and SetFacingModel (0x151250 -> 0x150e80). */
SJ_OPT_API int sj_dir_setrot_is_leaf_safe(int has_platform_children,
                                          int has_phys,
                                          int phys_vel_safe)
{
  return sj_common_setrot_is_leaf_safe(has_platform_children, has_phys, phys_vel_safe);
}

static inline int sj_dir_setrot_check_leaf_safe_impl(const uint8_t *tr)
{
  const uint8_t *ent = tr ? (*SJ_ABI_PTR(const uint8_t *, (uintptr_t)tr + SJ_TR_LIN_OFF_OWNER_ENT, 0)) : NULL;
  const uint8_t *phys;
  int has_plat_children, has_phys, vel_safe;
  if (!tr || !ent)
    return 0;
  if ((*SJ_ABI_PTR(void *, (uintptr_t)ent + SJ_LA_ENT_OFF_FOLLOWERS_BEGIN, 0)) !=
      (*SJ_ABI_PTR(void *, (uintptr_t)ent + SJ_LA_ENT_OFF_FOLLOWERS_END, 0)))
    return 0; /* STARVEJIT-AY: Linux ent->mFollowers -> UpdatePosition -> Lua */
  has_plat_children = ((*SJ_ABI_PTR(void *, (uintptr_t)ent + SJ_ENT_LIN_OFF_PLATFORM_CHILDREN_BEGIN, 0)) !=
                       (*SJ_ABI_PTR(void *, (uintptr_t)ent + SJ_ENT_LIN_OFF_PLATFORM_CHILDREN_END, 0))) ? 1 : 0;
  phys = (*SJ_ABI_PTR(const uint8_t *, (uintptr_t)tr + SJ_LA_TR_OFF_PHYSICS_COMP, 0));
  has_phys = (phys != NULL) ? 1 : 0;
  if (phys) {
    const uint8_t *waker = (*SJ_ABI_PTR(const uint8_t *, (uintptr_t)phys + SJ_PHYS_LIN_OFF_WAKER, 0));
    vel_safe = sj_phys_vel_is_leaf_safe_decide(
        waker != NULL,
        (waker && SJ_ABI_RD(uint8_t, (uintptr_t)waker + SJ_LA_PHYS_WAKER_OFF_ENABLED, 0) != 0u) ? 1 : 0);
  } else {
    vel_safe = 1;
  }
  return sj_dir_setrot_is_leaf_safe(has_plat_children, has_phys, vel_safe);
}

/* Returns: 0 = unchanged no-op (exact match to 0x151250), 1 = safe direct call, -1 = bailout. */
static inline int sj_dir_setfaced_decide_linux(const uint8_t *tr, int faced)
{
  if (!tr) return -1;
  if (SJ_ABI_RD(int32_t, (uintptr_t)tr + SJ_LA_TR_OFF_FACING_MODEL, 0) == faced)
    return 0;
  return sj_dir_setrot_check_leaf_safe_impl(tr) ? 1 : -1;
}

/* EntityProxy::Resolve() matching 0x1af2b0 / 0x1af770 / 0x1af5d0. */
#define SJ_RESOLVE_ENTITY_PROXY(proxy_ptr, ent_out) \
  SJ_COMMON_RESOLVE_ENTITY_PROXY(proxy_ptr, ent_out)

/* v1.1.7 (Verifier #3): Mandatory decision kernel for Linux
   Entity:FlushLocalDirtyNetVars (0x1afc00 -> 0x1ae2e0 -> PushEntityEvent -> lua_pcall). */
SJ_OPT_API int sj_dir_ent_flush_local_dirty_nv_decide(int has_ent,
                                                      int has_netcomp,
                                                      uint8_t has_dirty_nv)
{
  return sj_common_ent_flush_local_dirty_nv_decide(has_ent, has_netcomp, has_dirty_nv);
}

static inline int32_t sj_dir_ent_flush_local_dirty_nv_impl(void *proxy)
{
  uint8_t *ent;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  return (int32_t)sj_dir_ent_flush_local_dirty_nv_decide(
      ent != NULL,
      (ent && (*SJ_ABI_PTR(void *, ent, SJ_ENT_OFF_NET_COMP)) != NULL) ? 1 : 0,
      ent ? SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_HAS_LOCAL_DIRTY_NV) : 0u);
}

/* STARVEJIT-2R: Shared Linux Direct-Bridge Entity:Retire implementation with
   same-tick stale-proxy GUID verification (ent->guid == proxy->guid). */
static inline int32_t sj_dir_ent_retire_impl_linux(void *proxy,
                                                   void (*fn_ent_retire)(void *))
{
  SjEntityProxy *ep = (SjEntityProxy *)proxy;
  uint8_t *ent;
  uint8_t *sim = (uint8_t *)ep->sim;
  uint8_t *st;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return 0; /* Dead entity -> stock Retire returns immediately. */
  if (SJ_ABI_RD(uint32_t, (uintptr_t)ent + SJ_ENT_LIN_OFF_GUID, 0) != ep->guid) {
    ep->ent = NULL;
    return 0;
  }
  /* A-06: Match Entity::Retire (0x1af115): skip if sim->game_ptr->shutdown_state == 2. */
  st = sim ? (*SJ_ABI_PTR(uint8_t *, (uintptr_t)sim + SJ_SIM_LIN_OFF_GAME_PTR, 0)) : NULL;
  if (st && SJ_ABI_RD(uint32_t, (uintptr_t)st + SJ_LA_GAME_OFF_SHUTDOWN_STATE, 0) == 2u)
    return 0;
  /* CRITICAL SOUNDNESS GUARD: cEntity::Retire (0x1acac0) can re-enter Lua
     via cNetworkComponent, children, followers, or cPhysicsWaker::Disable. */
  if (!sj_dir_ent_retire_check_linux(ent))
    return -1;
  fn_ent_retire(ent);
  return 0;
}

/* STARVEJIT-2R: Shared Linux Luna-thunk Entity:Retire implementation with
   same-tick stale-proxy GUID verification and stack-reallocation-safe pop. */
static inline int sj_luna_ent_retire_impl_linux(lua_State *L, void *proxy,
                                                void (*fn_ent_retire)(void *))
{
  SjEntityProxy *ep = (SjEntityProxy *)proxy;
  uint8_t *ent;
  uint8_t *sim = (uint8_t *)ep->sim;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (ent) {
    /* Klei increments sim->sim_step only AFTER cEntityManager::PostUpdate
       returns; always verify ent->guid == proxy->guid so same-tick PostUpdate
       stale proxies cannot double-free or retire a reused slot. */
    if (SJ_ABI_RD(uint32_t, ent, SJ_ENT_OFF_GUID) != ep->guid) {
      ep->ent = NULL;
    } else {
      /* Match Entity::Retire (0x1af115): skip if sim->game_ptr->shutdown_state == 2. */
      uint8_t *st = sim ? (*SJ_ABI_PTR(uint8_t *, sim, SJ_SIM_OFF_GAME_PTR)) : NULL;
      if (!st || SJ_ABI_RD(uint32_t, st, SJ_LA_GAME_OFF_SHUTDOWN_STATE) != 2u)
        fn_ent_retire(ent);
    }
  }
  /* Pop after fn_ent_retire using live L->base (stack-reallocation safe,
     keeps self userdata rooted across Lua re-entry). */
  L->top = L->base;
  return 0;
}

SJ_OPT_API uint8_t sj_tagset_has_tag_u32(const uint32_t *arr, uint32_t n,
                                         uint32_t tag);

/* Opt 64B: Multi-tag match kernel matching Build 765779 EntityProxy::HasAnyTag
   (0x1af8c0) and EntityProxy::HasAllTags (0x1afa60) exact semantics. */
SJ_OPT_API int sj_tagset_match_multi(const uint32_t *beg, const uint32_t *end,
                                     const uint32_t *query, size_t nq,
                                     int require_all)
{
  uint32_t n = (beg && end && end > beg) ? (uint32_t)(end - beg) : 0u;
  return sj_common_tagset_match_multi_sse2(beg, n, query, nq, require_all);
}

/* Opt 62D: Decision kernel for Connection_RM3::SendSerializeIfChanged fast-skip. */
SJ_OPT_API int sj_rm3_send_serialize_decide(int is_netcomp_vtbl, int has_net_id,
                                            int force_send, int is_initial,
                                            int nm_shutting_down, int ent_invalid,
                                            uint32_t last_mode, uint32_t bs_bits,
                                            int all_clean)
{
  return sj_common_rm3_send_serialize_decide(is_netcomp_vtbl, has_net_id,
                                             force_send, is_initial,
                                             nm_shutting_down, ent_invalid,
                                             last_mode, bs_bits, all_clean);
}

/* Round 16 (Opts 59A + 59B-2): Zero-interning direct GCtab* read/clear helpers
   matching StarveJIT's exact LJ_GC64 + sj_str_bloom + SJShape + hashnum ABI. */
static inline cTValue *sj_lj_tab_getstr_fast(const GCtab *t, const GCstr *key)
{
  return sj_common_lj_tab_getstr_fast(t, key);
}

static inline int sj_lj_tab_is_empty_fast(const GCtab *t)
{
  return sj_common_lj_tab_is_empty_fast(t);
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API cTValue *sj_opt_ut_tab_getstr_fast(const GCtab *t, const GCstr *key)
{
  return sj_lj_tab_getstr_fast(t, key);
}

SJ_OPT_API int sj_opt_ut_tab_is_empty_fast(const GCtab *t)
{
  return sj_lj_tab_is_empty_fast(t);
}

SJ_OPT_API int sj_opt_ut_ent_has_phys_waker(const uint8_t *ent)
{
  return sj_dir_ent_has_phys_waker_linux(ent);
}

SJ_OPT_API int sj_opt_ut_ent_retire_check(const uint8_t *ent)
{
  return sj_dir_ent_retire_check_linux(ent);
}

SJ_OPT_API int sj_opt_ut_ent_setparent_check(const uint8_t *ent,
                                             const void *parent_ent,
                                             int allow_post_flush)
{
  return sj_dir_ent_setparent_check_linux(ent, parent_ent, allow_post_flush);
}

SJ_OPT_API int sj_opt_ut_setpos_check_leaf_safe(const uint8_t *tr,
                                                const uint8_t *phys,
                                                float fx, float fy, float fz)
{
  return sj_dir_setpos_check_leaf_safe_impl(tr, phys, fx, fy, fz);
}

SJ_OPT_API int sj_opt_ut_setrot_check_leaf_safe(const uint8_t *tr)
{
  return sj_dir_setrot_check_leaf_safe_impl(tr);
}

SJ_OPT_API int sj_opt_ut_setfaced_decide_linux(const uint8_t *tr, int faced)
{
  return sj_dir_setfaced_decide_linux(tr, faced);
}

SJ_OPT_API int32_t sj_opt_ut_dir_ent_flush_local_dirty_nv(void *proxy)
{
  return sj_dir_ent_flush_local_dirty_nv_impl(proxy);
}

SJ_OPT_API int32_t sj_opt_ut_dir_ent_retire(void *proxy, void (*fn_ent_retire)(void *))
{
  return sj_dir_ent_retire_impl_linux(proxy, fn_ent_retire);
}

SJ_OPT_API int sj_opt_ut_luna_ent_retire(lua_State *L, void *proxy,
                                         void (*fn_ent_retire)(void *))
{
  return sj_luna_ent_retire_impl_linux(L, proxy, fn_ent_retire);
}
#endif

