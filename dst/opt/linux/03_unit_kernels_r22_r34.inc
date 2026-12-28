/* =========================================================================
** Round 33B (Opt 74E + Idle-Frame Pre-Fault Reserve) Pure Unit-Testable Helpers
** ========================================================================= */
SJ_OPT_API void sj_map_tile_coords_pack_r33(float rx, float rz, double out[2])
{
  sj_common_map_tile_coords_pack(rx, rz, out);
}

SJ_OPT_API void sj_map_tile_xy_pack_r33(int32_t tx, int32_t ty, double out[2])
{
  sj_common_map_tile_xy_pack(tx, ty, out);
}

SJ_OPT_API int sj_dir_addcomp_precheck_r28(int has_ents_tab, int ents_has_mt,
                                           int has_inst_tab, int can_set_norehash,
                                           int has_mt_ref, int has_mgr_cache);

SJ_OPT_API int sj_dir_addcomp_precheck_r33(int ents_tab_ok, int ents_has_mt,
                                           int inst_tab_ok, int can_norehash,
                                           int allow_nothrow_rehash, int mt_ref_ok,
                                           int mgr_cache_ok, int *out_need_rehash)
{
  return sj_common_addcomp_precheck_v2(ents_tab_ok, ents_has_mt, inst_tab_ok,
                                       can_norehash, allow_nothrow_rehash,
                                       mt_ref_ok, mgr_cache_ok, out_need_rehash);
}

SJ_OPT_API int sj_idle_prefault_should_run_r33(int enabled,
                                               uint64_t frame_elapsed_ns,
                                               uint32_t frames_since_refill,
                                               int init_done,
                                               uint64_t max_frame_ns,
                                               uint32_t cadence_frames)
{
  return sj_common_idle_prefault_should_run(enabled, frame_elapsed_ns,
                                            frames_since_refill, init_done,
                                            max_frame_ns, cadence_frames);
}

/* =========================================================================
** Round 34B (Opts 75A..D) Pure Unit-Testable Helpers
** ========================================================================= */
SJ_OPT_API uint32_t sj_string_hash_fast_len(const char *s, size_t len);
SJ_OPT_API uint64_t sj_fe_tag_bloom_hash_r31(uint32_t tag);

SJ_OPT_API void *sj_ent_dense_pad_get_r34(const uint8_t *ent,
                                          void *const *dense,
                                          uint32_t dense_used)
{
  uint32_t idx;
  if (!ent || !dense)
    return NULL;
  idx = SJ_ABI_RD(uint32_t, ent, SJ_LA_ENT_OFF_SJ_PAD_IDX);
  if (idx == 0u || idx > dense_used)
    return NULL;
  {
    void *c = dense[idx - 1u];
    if (c && *(const void *const *)c == (const void *)ent)
      return c;
  }
  return NULL;
}

SJ_OPT_API int sj_set_pristine_can_skip_nv_r34(uint64_t node_count,
                                               uint8_t ever_dirty,
                                               uint8_t cur_dirty)
{
  return sj_common_set_pristine_can_skip_nv(node_count, ever_dirty, cur_dirty);
}

SJ_OPT_API int sj_rm_gen_stamp_is_present_r34(const uint8_t *replica,
                                              uint32_t cur_gen)
{
  if (!replica || cur_gen == 0u)
    return 0;
  return (SJ_ABI_RD(uint32_t, replica, SJ_LA_REPLICA3_OFF_SJ_PAD_GEN) == cur_gen) ? 1 : 0;
}

SJ_OPT_API uint32_t sj_gcstr_hash_cache_lookup_r34(SjGcstrHashSlotR34 *cache,
                                                   const void *gs_ptr,
                                                   uint32_t lj_hash,
                                                   uint32_t len,
                                                   const char *s)
{
  return sj_common_gcstr_hash_cache_lookup(cache, gs_ptr, lj_hash, len, s);
}

SJ_OPT_API uint32_t sj_fe_pos_epoch_idx_r34(int32_t cx, int32_t cz)
{
  return sj_common_fe_pos_epoch_idx(cx, cz);
}

SJ_OPT_API int sj_fe_bloom_add_tag_r34(uint64_t *added_bloom,
                                       uint64_t *global_epoch,
                                       uint32_t tag_hash)
{
  return sj_common_fe_bloom_add_tag(added_bloom, global_epoch, tag_hash);
}

SJ_OPT_API uint64_t sj_fe_bloom_eff_r34(uint64_t ent_bloom, uint64_t added_bloom)
{
  return sj_common_fe_bloom_eff(ent_bloom, added_bloom);
}

SJ_OPT_API int sj_postupdate_should_use_ent_driven_r34(size_t fcnt,
                                                       size_t total_pool_ents,
                                                       int only_sound_follower,
                                                       int n_active_pools)
{
  return sj_common_postupdate_should_use_ent_driven(fcnt, total_pool_ents,
                                                    only_sound_follower,
                                                    n_active_pools);
}

SJ_OPT_API void sj_rm3_preser_record_r34(SjRm3PreSerDirtyR34 *st, void *rep)
{
  sj_common_rm3_preser_record(st, rep);
}

SJ_OPT_API void sj_rm3_preser_remove_r34(SjRm3PreSerDirtyR34 *st, void *rep)
{
  sj_common_rm3_preser_remove(st, rep);
}

SJ_OPT_API uint32_t sj_rm3_preser_drain_r34(SjRm3PreSerDirtyR34 *st,
                                            void *const *all_reps,
                                            uint32_t all_cnt)
{
  return sj_common_rm3_preser_drain(st, all_reps, all_cnt,
                                    SJ_LA_REPLICA3_OFF_PRESER_DIRTY);
}

SJ_OPT_API double sj_sim_realtime_ms_r34(int64_t ticks)
{
  return sj_common_sim_realtime_ms(ticks);
}

SJ_OPT_API void sj_pf_tile_index_pack_r34(int32_t tx, int32_t tz, double out[2])
{
  sj_common_pf_tile_index_pack(tx, tz, out);
}

SJ_OPT_API int sj_klei_malloc_can_fast_r34(uint8_t track_flag)
{
  return sj_common_klei_malloc_can_fast(track_flag);
}

/* =========================================================================
** Round 22 (Opt 64A-Fix + Opts 65A-65D) Pure Unit-Testable Kernels
** ========================================================================= */

SJ_OPT_API int sj_phys_sleep_skip_mode_decide(int in_bullet, int in_defer,
                                              int in_flush_batch,
                                              int comps_empty)
{
  return sj_common_phys_sleep_skip_mode_decide(in_bullet, in_defer,
                                               in_flush_batch, comps_empty);
}

SJ_OPT_API void *sj_anim_find_build_lookup(const uint8_t *beg, const uint8_t *end,
                                           uint32_t hash, SjBuildIdxCache *cache,
                                           int *out_found)
{
  return sj_common_anim_find_build_lookup(beg, end, hash, cache, out_found);
}

SJ_OPT_API void *sj_anim_find_anim_lookup(const uint8_t *banks_beg,
                                          const uint8_t *banks_end,
                                          uint32_t bank_hash, uint32_t anim_hash,
                                          uint32_t facing, SjAnimIdxCache *cache,
                                          int *out_found)
{
  return sj_common_anim_find_anim_lookup_facing(banks_beg, banks_end,
                                                bank_hash, anim_hash,
                                                facing, cache, out_found);
}

SJ_OPT_API uint16_t sj_find_ent_reg_id_from_double(double d)
{
  return sj_common_find_ent_reg_id_from_double(d);
}

SJ_OPT_API int sj_pathfinder_opt_hash_to_slot(uint32_t h)
{
  return sj_common_pathfinder_opt_hash_to_slot(h);
}

/* =========================================================================
** Round 23 (Opts 66A-66C) Pure Unit-Testable Kernels
** ========================================================================= */

SJ_OPT_API int sj_bt_slab_class_for_size(size_t size, int alignment)
{
  return sj_common_bt_slab_class_opt66a(size, alignment);
}

SJ_OPT_API void sj_bt_slab_init(SjBtAlignedSlab *s)
{
  sj_common_bt_slab_init(s);
}

static _Atomic int g_bt_workers_active_r31 = 0;

SJ_OPT_API void sj_bt_slab_set_workers_active_r31(int active)
{
  atomic_store_explicit(&g_bt_workers_active_r31, active ? 1 : 0, memory_order_release);
}

static void *sj_linux_bt_slab_alloc_chunk(size_t align_bytes, size_t total_bytes)
{
  void *mem = NULL;
  if (posix_memalign(&mem, align_bytes, total_bytes) != 0)
    return NULL;
  return mem;
}

SJ_OPT_API void *sj_bt_slab_alloc(SjBtAlignedSlab *s, size_t size, int alignment)
{
  return sj_common_bt_slab_alloc_ex(s, size, alignment, sj_linux_bt_slab_alloc_chunk);
}

SJ_OPT_API int sj_bt_slab_free(SjBtAlignedSlab *s, void *ptr)
{
  return sj_common_bt_slab_free(s, ptr);
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API void sj_bt_slab_destroy(SjBtAlignedSlab *s)
{
  sj_common_bt_slab_destroy_ex(s, free);
}
#endif

SJ_OPT_API int sj_luna_resolve_mfunc(uintptr_t mfunc_raw, intptr_t adj,
                                     void *proxy, uintptr_t *out_fn,
                                     void **out_this)
{
  return sj_common_luna_resolve_mfunc(mfunc_raw, adj, proxy, out_fn, out_this);
}

/* Opt 66C: Inline libstdc++ SSO fast path for cEntity::SetPrefabName (0x1a9c30).
   ent+0x30: std::string (SSO when ptr == ent+0x40, len at +0x38, buf[16] at +0x40).
   ent+0x50: HashedString { uint32_t hash; uint32_t pad; const char *str=NULL; }.
   Returns 1 if handled inline, 0 to fall back to stock 0x1a9c30. */
SJ_OPT_API int sj_ent_set_prefab_sso_fast(uint8_t *ent, const char *name,
                                          uint32_t hash)
{
  SjGccSsoStr *prefab_str;
  SjDstHashedString *prefab_hs;
  size_t len;
  if (!ent || !name)
    return 0;
  prefab_str = SJ_ABI_PTR(SjGccSsoStr, ent, SJ_ENT_OFF_PREFAB_STR);
  if (prefab_str->data != prefab_str->u.local_buf)
    return 0; /* Already heap-allocated std::string -> let stock handle it */
  len = 0u;
  while (len <= 15u && name[len] != '\0')
    len++;
  if (len > 15u)
    return 0; /* Exceeds 15-byte SSO capacity -> let stock allocate */
  memcpy(prefab_str->u.local_buf, name, len + 1u);
  prefab_str->len = len;
  prefab_hs = SJ_ABI_PTR(SjDstHashedString, ent, SJ_ENT_OFF_PREFAB_HASH);
  prefab_hs->hash = hash;
  prefab_hs->str = NULL;
  return 1;
}

/* =========================================================================
** Round 24 (Opts 67A-67D) Pure Unit-Testable Kernels
** ========================================================================= */

/* Opt 67A: Zero-virtual-call inlined PostSerialize for 10/11 networked component
   classes (exact disassembly match against Build 765779). Returns 1 if handled
   inline, 0 to fall back to stock vtbl[0x88]/vtbl[0xb0]. */
SJ_OPT_API int sj_netcomp_comp_postser_inline_r24(uint8_t *comp,
                                                  uintptr_t pie_base)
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
    /* 0x14e950: inline when follower_comp == NULL; otherwise stock calls 0xc8a40(follower). */
    uint16_t d;
    if ((*SJ_ABI_PTR(void *, comp, SJ_TR_OFF_FOLLOWER_COMP)) != NULL)
      return 0;
    d = SJ_ABI_RD(uint16_t, comp, SJ_TR_OFF_DIRTY_REP_FLAGS);
    if (d != 0u) {
      SJ_ABI_WR(uint16_t, comp, SJ_TR_OFF_PRIOR_REP_FLAGS,
                (uint16_t)(SJ_ABI_RD(uint16_t, comp, SJ_TR_OFF_PRIOR_REP_FLAGS) | (uint16_t)(d & 0xef9fu)));
      SJ_ABI_WR(uint16_t, comp, SJ_TR_OFF_DIRTY_REP_FLAGS, 0u);
    }
    return 1;
  }
  if (v_rva == DST_OFF_VTBL_COMP_ANIMSTATE) {
    /* 0x0af6c0: exact bitwise update of prior_rep_flags and clear of dirty_rep_flags. */
    uint32_t d = SJ_ABI_RD(uint32_t, comp, SJ_ANIM_OFF_DIRTY_REP_FLAGS);
    uint32_t s = SJ_ABI_RD(uint32_t, comp, SJ_ANIM_OFF_PRIOR_REP_FLAGS);
    uint32_t r = ((d & 0x9efeffdfu) | s) ^ (d & 0x61010020u);
    if ((r & 4u) == 0u &&
        SJ_ABI_RD(uint8_t, comp, SJ_ANIM_OFF_PAUSED) == 0u &&
        SJ_ABI_RD(uint32_t, comp, SJ_ANIM_OFF_PLAY_MODE) != 2u)
      r |= 4u;
    SJ_ABI_WR(uint32_t, comp, SJ_ANIM_OFF_PRIOR_REP_FLAGS, r);
    SJ_ABI_WR(uint32_t, comp, SJ_ANIM_OFF_DIRTY_REP_FLAGS, 0u);
    return 1;
  }
  if (v_rva == DST_OFF_VTBL_COMP_PHYSICS) {
    /* 0x1281f0 */
    uint16_t d = SJ_ABI_RD(uint16_t, comp, SJ_PHYS_OFF_DIRTY_REP_FLAGS);
    if (d != 0u) {
      uint16_t s = SJ_ABI_RD(uint16_t, comp, SJ_PHYS_OFF_PRIOR_REP_FLAGS);
      SJ_ABI_WR(uint16_t, comp, SJ_PHYS_OFF_PRIOR_REP_FLAGS,
                (uint16_t)(((d & 0xfbfcu) | s) ^ (d & 0x0403u)));
      SJ_ABI_WR(uint16_t, comp, SJ_PHYS_OFF_DIRTY_REP_FLAGS, 0u);
    }
    return 1;
  }
  if (v_rva == DST_OFF_VTBL_COMP_SOUNDEMITTER) {
    /* 0x0ec040 */
    uint8_t d = SJ_ABI_RD(uint8_t, comp, SJ_SOUND_OFF_DIRTY_REP_FLAGS);
    if (d != 0u) {
      SJ_ABI_WR(uint8_t, comp, SJ_SOUND_OFF_DIRTY_REP_FLAGS, 0u);
      SJ_ABI_WR(uint8_t, comp, SJ_SOUND_OFF_PRIOR_REP_FLAGS,
                (uint8_t)(SJ_ABI_RD(uint8_t, comp, SJ_SOUND_OFF_PRIOR_REP_FLAGS) ^ (uint8_t)(d & 0x02u)));
    }
    return 1;
  }
  if (v_rva == DST_OFF_VTBL_COMP_DYNSHADOW) {
    /* 0x147970 */
    uint8_t d = SJ_ABI_RD(uint8_t, comp, SJ_LA_DYNSHADOW_OFF_DIRTY_REP_FLAGS);
    if (d != 0u) {
      uint8_t s = SJ_ABI_RD(uint8_t, comp, SJ_LA_DYNSHADOW_OFF_PRIOR_REP_FLAGS);
      SJ_ABI_WR(uint8_t, comp, SJ_LA_DYNSHADOW_OFF_DIRTY_REP_FLAGS, 0u);
      SJ_ABI_WR(uint8_t, comp, SJ_LA_DYNSHADOW_OFF_PRIOR_REP_FLAGS,
                (uint8_t)(((d & 0xfeu) | s) ^ (d & 0x01u)));
    }
    return 1;
  }
  if (v_rva == DST_OFF_VTBL_COMP_MINIMAP) {
    /* 0x0dc870 */
    uint8_t d = SJ_ABI_RD(uint8_t, comp, SJ_MINIMAP_OFF_DIRTY_REP_FLAGS);
    if (d != 0u) {
      uint8_t s = SJ_ABI_RD(uint8_t, comp, SJ_MINIMAP_OFF_PRIOR_REP_FLAGS);
      SJ_ABI_WR(uint8_t, comp, SJ_MINIMAP_OFF_DIRTY_REP_FLAGS, 0u);
      SJ_ABI_WR(uint8_t, comp, SJ_MINIMAP_OFF_PRIOR_REP_FLAGS,
                (uint8_t)(((d & 0xfcu) | s) ^ (d & 0x03u)));
    }
    return 1;
  }
  if (v_rva == DST_OFF_VTBL_COMP_LIGHT) {
    /* 0x13f710 */
    uint8_t d = SJ_ABI_RD(uint8_t, comp, SJ_LIGHT_OFF_DIRTY_REP_FLAGS);
    if (d != 0u) {
      uint8_t s = SJ_ABI_RD(uint8_t, comp, SJ_LIGHT_OFF_PRIOR_REP_FLAGS);
      SJ_ABI_WR(uint8_t, comp, SJ_LIGHT_OFF_DIRTY_REP_FLAGS, 0u);
      SJ_ABI_WR(uint8_t, comp, SJ_LIGHT_OFF_PRIOR_REP_FLAGS,
                (uint8_t)(((d & 0xbcu) | s) ^ (d & 0x43u)));
    }
    return 1;
  }
  if (v_rva == DST_OFF_VTBL_COMP_NET7148) {
    /* 0x0cb4f0 */
    uint8_t d = SJ_ABI_RD(uint8_t, comp, SJ_LA_NET7148_OFF_DIRTY_REP_FLAGS);
    if (d != 0u) {
      SJ_ABI_WR(uint8_t, comp, SJ_LA_NET7148_OFF_DIRTY_REP_FLAGS, 0u);
      SJ_ABI_WR(uint8_t, comp, SJ_LA_NET7148_OFF_PRIOR_REP_FLAGS,
                (uint8_t)(SJ_ABI_RD(uint8_t, comp, SJ_LA_NET7148_OFF_PRIOR_REP_FLAGS) | d));
    }
    return 1;
  }
  if (v_rva == DST_OFF_VTBL_COMP_NET7BF8) {
    /* 0x1015e0 */
    SJ_ABI_WR(uint8_t, comp, SJ_LA_NET7BF8_OFF_REP_FLAGS,
              (uint8_t)(SJ_ABI_RD(uint8_t, comp, SJ_LA_NET7BF8_OFF_REP_FLAGS) & 0xfdu));
    return 1;
  }
  if (v_rva == DST_OFF_VTBL_COMP_NET6C28)
    return 1; /* 0x0bbcd0: literal ret */
  return 0; /* ShardClient or unknown -> call stock */
}

/* Opt 67A: Exact Uses32BitSize check for known networked components.
   Returns 1 for Net6C28 (0x0bbcc0), 0 for the other 10 classes (0x06ea50),
   or -1 if unknown. */
SJ_OPT_API int sj_netcomp_comp_uses_u32_size_r24(const uint8_t *comp,
                                                 uintptr_t pie_base)
{
  void *const *vtbl;
  void *fn;
  if (!comp)
    return -1;
  vtbl = *(void *const *const *)comp;
  if (!vtbl)
    return -1;
  fn = vtbl[SJ_LA_COMP_VTBL_OFF_USES_U32_SIZE / sizeof(void *)];
  if (fn == (void *)(pie_base + DST_OFF_COMP_USES32_FALSE))
    return 0;
  if (fn == (void *)(pie_base + DST_OFF_COMP_USES32_TRUE))
    return 1;
  return -1;
}

SJ_OPT_API void sj_rm3_bitstream_write_len_hdr(uint8_t *buf, uint32_t bit_ofs,
                                               uint32_t len_bits, int is32,
                                               int is_net_order)
{
  sj_common_rm3_bs_write_len_hdr(buf, bit_ofs, len_bits, is32, is_net_order);
}

SJ_OPT_API float sj_bt_damping_factor_cached(SjBtDampCache *c, float damp,
                                             float dt)
{
  return sj_common_bt_damping_factor_cached(c, damp, dt);
}

SJ_OPT_API int sj_bt_predict_integrated_zero_angvel(const uint8_t *body,
                                                    float dt, uint8_t *out_tr)
{
  return sj_common_bt_predict_integrated_zero_angvel(body, dt, out_tr);
}

SJ_OPT_API int sj_bt_uf_sort_islands_kernel(SjBtUfElem *elems, int n,
                                            int32_t *counts, SjBtUfElem *tmp)
{
  return sj_common_bt_uf_sort_islands_kernel(elems, n, counts, tmp);
}

/* =========================================================================
** Round 25 (Opts 68A-68D) Pure Unit-Testable Kernels
** ========================================================================= */

/* Opt 68A: Map known component vtable address to verified Build 765779 TypeID
   (eliminates virtual vtbl[0x38]() calls in Entity:Add* duplicate check and
   inlined AttachComponent). Returns 0 for unknown/subclass vtables. */
SJ_OPT_API uint32_t sj_ent_comp_vtable_to_tid_r25(uintptr_t comp_vtbl,
                                                  uintptr_t pie_base)
{
  uintptr_t rva;
  if (comp_vtbl < pie_base)
    return 0u;
  rva = comp_vtbl - pie_base;
  if (rva == DST_OFF_VTBL_COMP_TRANSFORM)    return DST_COMP_TYPEID_TRANSFORM;
  if (rva == DST_OFF_VTBL_COMP_ANIMSTATE)    return DST_COMP_TYPEID_ANIMSTATE;
  if (rva == DST_OFF_NETCOMP_VTBL)           return DST_COMP_TYPEID_NETWORK;
  if (rva == DST_OFF_VTBL_COMP_PHYSICS)      return DST_COMP_TYPEID_PHYSICS;
  if (rva == DST_OFF_VTBL_COMP_SOUNDEMITTER) return DST_COMP_TYPEID_SOUND;
  if (rva == DST_OFF_VTBL_COMP_FOLLOWER)     return DST_COMP_TYPEID_FOLLOWER;
  if (rva == DST_OFF_VTBL_COMP_MINIMAP)      return DST_COMP_TYPEID_MINIMAP;
  if (rva == DST_OFF_VTBL_COMP_LIGHT)        return DST_COMP_TYPEID_LIGHT;
  if (rva == DST_OFF_VTBL_COMP_DYNSHADOW)    return DST_COMP_TYPEID_DYNSHADOW;
  if (rva == DST_OFF_VTBL_COMP_NET7148)      return DST_COMP_TYPEID_NET7148;
  if (rva == DST_OFF_VTBL_COMP_NET7BF8)      return DST_COMP_TYPEID_NET7BF8;
  if (rva == DST_OFF_VTBL_COMP_NET6C28)      return DST_COMP_TYPEID_NET6C28;
  return 0u;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API size_t sj_ent_attach_sorted_pos_u32(const uint32_t *tids, size_t n,
                                               uint32_t new_tid,
                                               int *out_exists)
{
  return sj_common_ent_attach_sorted_pos_u32(tids, n, new_tid, out_exists);
}
#endif

SJ_OPT_API int sj_tag_add_cache_lookup_r25(const SjTagAddSlot *cache,
                                           const char *s,
                                           uint32_t *out_hash,
                                           const char **out_interned)
{
  return sj_common_tag_add_cache_lookup(cache, s, out_hash, out_interned);
}

SJ_OPT_API void sj_tag_add_cache_store_r25(SjTagAddSlot *cache, const char *s,
                                           size_t len, uint32_t hash,
                                           const char *interned)
{
  sj_common_tag_add_cache_store(cache, s, len, hash, interned);
}

SJ_OPT_API int sj_tagset_add_merged_u32(uint8_t *tagset, uint32_t hash)
{
  return sj_common_tagset_add_merged_u32(tagset, hash);
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API uint32_t sj_phys_setshape_fix_flags_r25(uint32_t cur_flags,
                                                   float mass)
{
  return sj_common_phys_setshape_fix_flags(cur_flags, mass);
}
#endif

SJ_OPT_API void sj_bt_compound_calc_inertia_r25(const float local_aabb_min[3],
                                                const float local_aabb_max[3],
                                                float margin, float mass,
                                                float out_inertia[3])
{
  sj_common_bt_compound_calc_inertia(local_aabb_min, local_aabb_max,
                                     margin, mass, out_inertia);
}

/* =========================================================================
** Round 26 (Opts 69A-69E) Pure Unit-Testable Kernels
** ========================================================================= */

SJ_OPT_API int sj_bt_integrate_body_zero_angvel_r26(uint8_t *body, float dt,
                                                    int use_ccd)
{
  return sj_common_bt_integrate_body_zero_angvel(body, dt, use_ccd);
}

SJ_OPT_API int sj_bt_update_inertia_tensor_fast_r26(uint8_t *body)
{
  return sj_common_bt_update_inertia_tensor_fast(body);
}

static inline void sj_bt_set_act_state_inline(uint8_t *body, int32_t new_state)
{
  sj_common_bt_set_act_state_inline(body, new_state);
}

SJ_OPT_API void sj_bt_update_activation_body_r26(uint8_t *body, float dt,
                                                 uint8_t disable_deact,
                                                 float deact_time)
{
  sj_common_bt_update_activation_body(body, dt, disable_deact, deact_time);
}

SJ_OPT_API int sj_find_ent_match_tags_sse2_r26(const uint32_t *etags, uint32_t ecnt,
                                               const uint32_t *must, uint32_t n_must,
                                               const uint32_t *cant, uint32_t n_cant,
                                               const uint32_t *oneof, uint32_t n_oneof)
{
  return sj_common_tagset_matches_filter_sse2(etags, ecnt,
                                              must, n_must,
                                              cant, n_cant,
                                              oneof, n_oneof);
}

/* =========================================================================
** Round 27 (Opts 70A-70E) Pure Unit-Testable Kernels
** ========================================================================= */

SJ_OPT_API int sj_bt_predict_unconstrained_body_r27(uint8_t *body, float dt,
                                                    SjBtDampCache *dc)
{
  return sj_common_bt_predict_unconstrained_body(body, dt, dc);
}

SJ_OPT_API int sj_ent_children_all_classified_r31(const uint8_t *ent)
{
  return sj_common_ent_children_all_classified(ent);
}

SJ_OPT_API int sj_em_update_pos_can_fast_r27(const uint8_t *ent,
                                             uint8_t em_wake_enabled,
                                             float dx, float dy, float dz)
{
  return sj_common_em_update_pos_can_fast(ent, em_wake_enabled, dx, dy, dz, 0);
}

SJ_OPT_API int sj_bt_dbvt_aabb_overlap_sse2_r27(const float a_min[4],
                                                const float a_max[4],
                                                const float b_min[4],
                                                const float b_max[4])
{
  return sj_common_bt_dbvt_aabb_overlap_sse2(a_min, a_max, b_min, b_max);
}

SJ_OPT_API int32_t sj_bt_dbvt_next_idx_r27(int32_t idx, int32_t cnt)
{
  return sj_common_bt_dbvt_next_idx(idx, cnt);
}

SJ_OPT_API int sj_nv_preflush_should_skip_cache_r27(uint8_t post_flushed,
                                                    int has_existing_cache)
{
  return sj_common_nv_preflush_should_skip_cache(post_flushed, has_existing_cache);
}

SJ_OPT_API int sj_nv_pristine_tail_pop_r27(void **q_beg, void ***q_end_ptr,
                                           const void *ent)
{
  return sj_common_nv_pristine_tail_pop(q_beg, q_end_ptr, ent);
}

SJ_OPT_API int sj_luna_cached_mt_valid_r27(const void *reg_tab,
                                           const void *cached_reg_tab,
                                           uint32_t reg_hmask,
                                           uint32_t cached_reg_hmask,
                                           const void *cached_node,
                                           const void *node_key_str,
                                           const void *cn_str,
                                           int node_val_istab,
                                           const void *node_val_tab,
                                           const void *mt)
{
  return sj_common_luna_cached_mt_valid(reg_tab, cached_reg_tab,
                                        reg_hmask, cached_reg_hmask,
                                        cached_node, node_key_str, cn_str,
                                        node_val_istab, node_val_tab, mt);
}

SJ_OPT_API int sj_dir_ent_retire_is_nonreentrant_r27(const void *netcomp,
                                                     const void *ch_beg,
                                                     const void *ch_end,
                                                     const void *fl_beg,
                                                     const void *fl_end)
{
  return sj_common_ent_retire_is_nonreentrant(netcomp, ch_beg, ch_end, fl_beg, fl_end);
}

#define SJ_LIN_COMP_TYPEID_PHYSICS_WAKER 0x248c82c7u

/* Verified on Build 765779 Linux Server (cEntity::Retire 0x1acac0 ->
   0x1acb50..0x1acb99, cPhysicsWaker::StaticTypeId 0x1438f0):
   mComponents is [ent+0xd0..ent+0xd8), sorted ascending by Itanium ABI
   vtable[+0x38] (slot 7) GetTypeId() vs 0x248c82c7u. */
static inline int sj_dir_ent_has_phys_waker_linux(const uint8_t *ent)
{
  typedef uint32_t (*get_tid_fn)(void *);
  void *const *beg = (*SJ_ABI_PTR(void *const *, (uintptr_t)ent + SJ_ENT_LIN_OFF_COMPS_BEGIN, 0));
  void *const *end = (*SJ_ABI_PTR(void *const *, (uintptr_t)ent + SJ_ENT_LIN_OFF_COMPS_END, 0));
  size_t lo = 0, hi;
  if (!beg || !end || end <= beg)
    return 0;
  hi = (size_t)(end - beg);
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    void *c = beg[mid];
    uint32_t tid;
    if (!c) return 1;
    tid = ((get_tid_fn)(*(void *const *const *)c)[SJ_LA_COMP_VTBL_OFF_GET_TYPEID / sizeof(void *)])(c);
    if (tid < SJ_LIN_COMP_TYPEID_PHYSICS_WAKER)
      lo = mid + 1;
    else
      hi = mid;
  }
  if (lo < (size_t)(end - beg)) {
    void *c = beg[lo];
    if (!c) return 1;
    if (((get_tid_fn)(*(void *const *const *)c)[SJ_LA_COMP_VTBL_OFF_GET_TYPEID / sizeof(void *)])(c) ==
        SJ_LIN_COMP_TYPEID_PHYSICS_WAKER)
      return 1;
  }
  return 0;
}

SJ_OPT_API int sj_dir_ent_retire_is_nonreentrant_v2(const void *netcomp,
                                                    const void *ch_beg,
                                                    const void *ch_end,
                                                    const void *fl_beg,
                                                    const void *fl_end,
                                                    int has_phys_waker)
{
  return sj_common_ent_retire_is_nonreentrant_v2(netcomp, ch_beg, ch_end,
                                                 fl_beg, fl_end, has_phys_waker);
}

static inline int sj_dir_ent_retire_check_linux(const uint8_t *ent)
{
  if (!ent)
    return 1;
  if (!sj_dir_ent_retire_is_nonreentrant_r27(
          (*SJ_ABI_PTR(void *, (uintptr_t)ent + SJ_ENT_LIN_OFF_NET_COMP, 0)),
          (*SJ_ABI_PTR(void *, (uintptr_t)ent + SJ_ENT_LIN_OFF_CHILDREN_BEGIN, 0)),
          (*SJ_ABI_PTR(void *, (uintptr_t)ent + SJ_ENT_LIN_OFF_CHILDREN_END, 0)),
          (*SJ_ABI_PTR(void *, (uintptr_t)ent + SJ_LA_ENT_OFF_FOLLOWERS_BEGIN, 0)),
          (*SJ_ABI_PTR(void *, (uintptr_t)ent + SJ_LA_ENT_OFF_FOLLOWERS_END, 0))))
    return 0;
  if (sj_dir_ent_has_phys_waker_linux(ent))
    return 0;
  return 1;
}

/* =========================================================================
** Round 28 (Opts 71B-71F + 71A-Part1) Pure Unit-Testable Kernels
** ========================================================================= */

SJ_OPT_API int sj_server_sleep_pred_eval_r28(const SjFlushClientSnap *snap,
                                             const void *ent,
                                             const void *root_ent,
                                             float root_x, float root_z,
                                             int has_net,
                                             uint64_t cur_vismask,
                                             uint8_t cur_sleeping,
                                             int (*is_descendant_of)(const void *ent, const void *anc),
                                             uint64_t *out_awake_mask,
                                             uint8_t *out_should_sleep)
{
  return sj_common_server_sleep_pred_eval(snap, ent, root_ent, root_x, root_z,
                                          has_net, cur_vismask, cur_sleeping,
                                          is_descendant_of, out_awake_mask,
                                          out_should_sleep);
}

SJ_OPT_API int sj_bt_dbvt_collide_tv_sse2_r28(const uint8_t *root,
                                              const uint8_t *self_proxy,
                                              const uint8_t *self_leaf,
                                              const float q_min[4],
                                              const float q_max[4],
                                              int32_t prev_gid,
                                              int check_filter,
                                              void **out_other_proxies,
                                              int max_out)
{
  return sj_common_bt_dbvt_collide_tv_sse2(root, self_proxy, self_leaf,
                                           q_min, q_max, prev_gid,
                                           check_filter, out_other_proxies,
                                           max_out);
}

SJ_OPT_API int sj_netcomp_postser_can_skip_clean_r28(uint32_t last_mode,
                                                     uint32_t bs_bits,
                                                     uint8_t tag_dirty,
                                                     uint8_t nv_ever_dirty)
{
  return sj_common_rm3_postser_can_skip_clean(last_mode, bs_bits,
                                              tag_dirty, nv_ever_dirty);
}

SJ_OPT_API int sj_ent_serialize_tags_encode_r28(const uint32_t *cur, uint32_t n_cur,
                                                const uint32_t *prev, uint32_t n_prev,
                                                int has_prev_vec,
                                                uint8_t dirty_flag, uint8_t ever_tags_bit,
                                                uint8_t full_sync, int is_net_order,
                                                uint8_t *out_buf, uint32_t out_cap_bits,
                                                uint32_t *io_bit_pos)
{
  return sj_common_ent_serialize_tags_encode(cur, n_cur, prev, n_prev,
                                             has_prev_vec, dirty_flag,
                                             ever_tags_bit, full_sync,
                                             is_net_order, out_buf,
                                             out_cap_bits, io_bit_pos);
}

SJ_OPT_API int sj_bs_fast_copy_reset_r28(uint8_t *dst_data, uint32_t dst_alloc_bits,
                                         uint32_t *dst_bits_used, uint32_t *dst_read_off,
                                         const uint8_t *src_data, uint32_t src_bits_used,
                                         uint32_t *src_read_off)
{
  return sj_common_bs_fast_copy_reset(dst_data, dst_alloc_bits,
                                      dst_bits_used, dst_read_off,
                                      src_data, src_bits_used, src_read_off);
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API int16_t sj_phys_pack_coll_mask_r28(const uint32_t *masks, int count)
{
  return sj_common_phys_pack_coll_mask(masks, count);
}
#endif

SJ_OPT_API int sj_dir_addcomp_precheck_r28(int has_ents_tab, int ents_has_mt,
                                           int has_inst_tab, int can_setstr,
                                           int has_mt_ref, int has_factory_clist)
{
  return sj_common_addcomp_precheck_v1(has_ents_tab, ents_has_mt, has_inst_tab,
                                       can_setstr, has_mt_ref, has_factory_clist);
}

SJ_OPT_API int sj_dir_createent_precheck_r28(int has_ents_tab, int ents_has_mt,
                                             uint32_t next_guid, int can_setint,
                                             int has_mt_ref, int has_str_entity)
{
  return sj_common_createent_precheck(has_ents_tab, ents_has_mt, next_guid,
                                      can_setint, has_mt_ref, has_str_entity);
}

SJ_OPT_API int sj_dir_setparent_decide_r28(const void *ent, const void *cur_parent,
                                           const void *new_parent, uint8_t pre_flush_flag)
{
  return sj_common_setparent_decide_v1(ent, cur_parent, new_parent, pre_flush_flag);
}

SJ_OPT_API uint64_t sj_nv_entity_extract_netid_r28(const uint8_t *ent)
{
  const uint8_t *net;
  if (!ent)
    return UINT64_MAX;
  net = (*SJ_ABI_PTR(const uint8_t *, ent, SJ_ENT_OFF_NET_COMP));
  if (!net)
    return UINT64_MAX;
  return SJ_ABI_RD(uint64_t, net, SJ_LA_NETCOMP_OFF_NETWORK_ID);
}

