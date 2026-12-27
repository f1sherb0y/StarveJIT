/* =========================================================================
** Opt 14: Connection_RM3::SendSerializeIfChanged 11-Class Clean-Entity Skip
** ========================================================================= */

SJ_SRV_API int sj_srv_rm3_comp_is_clean(const uint8_t *comp, uintptr_t exe_base)
{
  void *const *vtbl;
  uintptr_t v_rva;
  if (!comp)
    return 1;
  vtbl = *(void *const *const *)comp;
  if (!vtbl)
    return 0;
  /* Non-networked component: vtbl[+0x80] != GetNetworkInterface_This (0x22b070) */
  if (vtbl[0x80 / sizeof(void *)] != (void *)(exe_base + g_srv_rvas->rm3.comp_getnet_this))
    return 1;
  if ((uintptr_t)vtbl < exe_base)
    return 0;
  v_rva = (uintptr_t)vtbl - exe_base;

  {
    const SjWin64Rvas_Rm3 *rm3 = &g_srv_rvas->rm3;
    if (v_rva == rm3->vtbl_comp_transform)
      return (SJ_ABI_RD(uint16_t, comp, SJ_TR_WIN_OFF_DIRTY_REP_FLAGS) == 0u) ? 1 : 0;
    if (v_rva == rm3->vtbl_comp_animstate)
      return (SJ_ABI_RD(uint32_t, comp, SJ_ANIM_WIN_OFF_DIRTY_REP_FLAGS) == 0u) ? 1 : 0;
    if (v_rva == rm3->vtbl_comp_physics)
      return (SJ_ABI_RD(uint16_t, comp, SJ_PHYS_WIN_OFF_DIRTY_REP_FLAGS) == 0u) ? 1 : 0;
    if (v_rva == rm3->vtbl_comp_light)
      return (comp[SJ_LIGHT_WIN_OFF_DIRTY_REP_FLAGS] == 0u) ? 1 : 0;
    if (v_rva == rm3->vtbl_comp_minimap)
      return (comp[SJ_MINIMAP_WIN_OFF_DIRTY_REP_FLAGS] == 0u) ? 1 : 0;
    if (v_rva == rm3->vtbl_comp_dynshadow || v_rva == rm3->vtbl_comp_dynshadow2)
      return (comp[SJ_WIN_DYNSHADOW_OFF_DIRTY_REP_FLAGS] == 0u) ? 1 : 0;
    if (v_rva == rm3->vtbl_comp_follower)
      return ((comp[SJ_WIN_FOLLOWER_NET_OFF_REP_FLAGS] & 0x02u) == 0u) ? 1 : 0;
    if (v_rva == rm3->vtbl_comp_soundemit) {
      const SjMsvcProxyVec *psnd = SJ_ABI_RD(const SjMsvcProxyVec *, comp, SJ_SOUND_WIN_OFF_PARAM_SOUNDS);
      if (psnd && psnd->begin == psnd->end &&
          comp[SJ_SOUND_WIN_OFF_DIRTY_REP_FLAGS] == 0u)
        return 1;
      return 0;
    }
    if (v_rva == rm3->vtbl_comp_lightwatch)
      return (comp[SJ_WIN_LIGHTWATCH_OFF_DIRTY_REP_FLAGS] == 0u) ? 1 : 0;
    if (v_rva == rm3->vtbl_comp_mapexpl)
      return (comp[SJ_WIN_MAPEXPL_OFF_DIRTY_REP_FLAGS] == 0u) ? 1 : 0;
    if (v_rva == rm3->vtbl_comp_shardcli)
      return 0;
    return 0;
  }
}

SJ_SRV_API int sj_srv_rm3_send_serialize_decide(int is_netcomp_vtbl, int has_net_id,
                                                int force_send, int is_initial,
                                                int nm_is_client, int ent_invalid,
                                                uint32_t last_mode, uint32_t bs_bits,
                                                int all_clean)
{
  if (!is_netcomp_vtbl || !has_net_id || force_send || is_initial ||
      nm_is_client || ent_invalid)
    return 0;
  if (last_mode == 2u && bs_bits == 0u)
    return 1;
  if (last_mode == 0u && bs_bits == 0u && all_clean)
    return 2;
  return 0;
}

/* Opt 14 v3: Zero-virtual-call inlined PostSerialize for 10/11 networked
   component classes (exact Win64 MSVC disassembly match across all builds).
   Returns 1 if handled inline, 0 to call stock vtbl[0x80]/vtbl[0xa8]. */
SJ_SRV_API int sj_srv_rm3_comp_postser_inline(uint8_t *comp, uintptr_t exe_base)
{
  void *const *vtbl;
  uintptr_t v_rva;
  if (!comp)
    return 0;
  vtbl = *(void *const *const *)comp;
  if (!vtbl)
    return 0;
  if (vtbl[0x80 / sizeof(void *)] == (void *)(exe_base + g_srv_rvas->rm3.comp_getnet_null))
    return 1;
  if ((uintptr_t)vtbl < exe_base)
    return 0;
  v_rva = (uintptr_t)vtbl - exe_base;

  {
    const SjWin64Rvas_Rm3 *rm3 = &g_srv_rvas->rm3;
    if (v_rva == rm3->vtbl_comp_transform) {
      uint16_t d;
      if (*SJ_ABI_PTR(void *const, comp, SJ_TR_WIN_OFF_FOLLOWER_COMP) != NULL)
        return 0;
      d = SJ_ABI_RD(uint16_t, comp, SJ_TR_WIN_OFF_DIRTY_REP_FLAGS);
      if (d != 0u) {
        *SJ_ABI_PTR(uint16_t, comp, SJ_TR_WIN_OFF_PRIOR_REP_FLAGS) |= (uint16_t)(d & 0xef9fu);
        SJ_ABI_WR(uint16_t, comp, SJ_TR_WIN_OFF_DIRTY_REP_FLAGS, 0u);
      }
      return 1;
    }
    if (v_rva == rm3->vtbl_comp_animstate) {
      uint32_t d = SJ_ABI_RD(uint32_t, comp, SJ_ANIM_WIN_OFF_DIRTY_REP_FLAGS);
      uint32_t s = SJ_ABI_RD(uint32_t, comp, SJ_ANIM_WIN_OFF_PRIOR_REP_FLAGS);
      uint32_t r = ((d & 0x9efeffdfu) | s) ^ (d & 0x61010020u);
      if ((r & 4u) == 0u && comp[SJ_ANIM_WIN_OFF_PAUSED] == 0u &&
          SJ_ABI_RD(uint32_t, comp, SJ_ANIM_WIN_OFF_PLAY_MODE) != 2u)
        r |= 4u;
      SJ_ABI_WR(uint32_t, comp, SJ_ANIM_WIN_OFF_PRIOR_REP_FLAGS, r);
      SJ_ABI_WR(uint32_t, comp, SJ_ANIM_WIN_OFF_DIRTY_REP_FLAGS, 0u);
      return 1;
    }
    if (v_rva == rm3->vtbl_comp_physics) {
      uint16_t d = SJ_ABI_RD(uint16_t, comp, SJ_PHYS_WIN_OFF_DIRTY_REP_FLAGS);
      if (d != 0u) {
        uint16_t s = SJ_ABI_RD(uint16_t, comp, SJ_PHYS_WIN_OFF_PRIOR_REP_FLAGS);
        SJ_ABI_WR(uint16_t, comp, SJ_PHYS_WIN_OFF_PRIOR_REP_FLAGS,
                  (uint16_t)(((d & 0xfbfcu) | s) ^ (d & 0x0403u)));
        SJ_ABI_WR(uint16_t, comp, SJ_PHYS_WIN_OFF_DIRTY_REP_FLAGS, 0u);
      }
      return 1;
    }
    if (v_rva == rm3->vtbl_comp_soundemit) {
      uint8_t d = comp[SJ_SOUND_WIN_OFF_DIRTY_REP_FLAGS];
      if (d != 0u) {
        comp[SJ_SOUND_WIN_OFF_DIRTY_REP_FLAGS] = 0u;
        comp[SJ_SOUND_WIN_OFF_PRIOR_REP_FLAGS] ^= (uint8_t)(d & 0x02u);
      }
      return 1;
    }
    if (v_rva == rm3->vtbl_comp_dynshadow || v_rva == rm3->vtbl_comp_dynshadow2) {
      uint8_t d = comp[SJ_WIN_DYNSHADOW_OFF_DIRTY_REP_FLAGS];
      if (d != 0u) {
        comp[SJ_WIN_DYNSHADOW_OFF_DIRTY_REP_FLAGS] = 0u;
        comp[SJ_WIN_DYNSHADOW_OFF_PRIOR_REP_FLAGS] =
            (uint8_t)(((d & 0xfeu) | comp[SJ_WIN_DYNSHADOW_OFF_PRIOR_REP_FLAGS]) ^ (d & 0x01u));
      }
      return 1;
    }
    if (v_rva == rm3->vtbl_comp_minimap) {
      uint8_t d = comp[SJ_MINIMAP_WIN_OFF_DIRTY_REP_FLAGS];
      if (d != 0u) {
        comp[SJ_MINIMAP_WIN_OFF_DIRTY_REP_FLAGS] = 0u;
        comp[SJ_MINIMAP_WIN_OFF_PRIOR_REP_FLAGS] =
            (uint8_t)(((d & 0xfcu) | comp[SJ_MINIMAP_WIN_OFF_PRIOR_REP_FLAGS]) ^ (d & 0x03u));
      }
      return 1;
    }
    if (v_rva == rm3->vtbl_comp_light) {
      uint8_t d = comp[SJ_LIGHT_WIN_OFF_DIRTY_REP_FLAGS];
      if (d != 0u) {
        comp[SJ_LIGHT_WIN_OFF_DIRTY_REP_FLAGS] = 0u;
        comp[SJ_LIGHT_WIN_OFF_PRIOR_REP_FLAGS] =
            (uint8_t)(((d & 0xbcu) | comp[SJ_LIGHT_WIN_OFF_PRIOR_REP_FLAGS]) ^ (d & 0x43u));
      }
      return 1;
    }
    if (v_rva == rm3->vtbl_comp_lightwatch) {
      uint8_t d = comp[SJ_WIN_LIGHTWATCH_OFF_DIRTY_REP_FLAGS];
      if (d != 0u) {
        comp[SJ_WIN_LIGHTWATCH_OFF_DIRTY_REP_FLAGS] = 0u;
        comp[SJ_WIN_LIGHTWATCH_OFF_PRIOR_REP_FLAGS] |= d;
      }
      return 1;
    }
    if (v_rva == rm3->vtbl_comp_follower) {
      comp[SJ_WIN_FOLLOWER_NET_OFF_REP_FLAGS] &= 0xfdu;
      return 1;
    }
    if (v_rva == rm3->vtbl_comp_mapexpl)
      return 1;
    return 0;
  }
}

/* Opt 14 v3: Exact Uses32BitSize check (vtbl[+0x90] on MSVC).
   Returns 1 for MapExplorer (0x37b600), 0 for the other 10 classes (0x033b90),
   or -1 if unknown. */
SJ_SRV_API int sj_srv_rm3_comp_uses_u32_size(const uint8_t *comp, uintptr_t exe_base)
{
  void *const *vtbl;
  void *fn;
  if (!comp)
    return -1;
  vtbl = *(void *const *const *)comp;
  if (!vtbl)
    return -1;
  fn = vtbl[0x90 / sizeof(void *)];
  if (fn == (void *)(exe_base + g_srv_rvas->rm3.comp_uses32_false))
    return 0;
  if (fn == (void *)(exe_base + g_srv_rvas->rm3.comp_uses32_true))
    return 1;
  return -1;
}

/* Opt 14 v3: Write 16-bit or 32-bit length header at byte-aligned bit_ofs
   matching RakNet BitStream endianness (is_net_order==0 => big-endian). */
SJ_SRV_API void sj_srv_rm3_bs_write_len_hdr(uint8_t *buf, uint32_t bit_ofs,
                                            uint32_t len_bits, int is32,
                                            int is_net_order)
{
  uint8_t *p = buf + (bit_ofs >> 3);
  if (is32) {
    if (is_net_order) {
      p[0] = (uint8_t)(len_bits & 0xffu);
      p[1] = (uint8_t)((len_bits >> 8) & 0xffu);
      p[2] = (uint8_t)((len_bits >> 16) & 0xffu);
      p[3] = (uint8_t)((len_bits >> 24) & 0xffu);
    } else {
      p[0] = (uint8_t)((len_bits >> 24) & 0xffu);
      p[1] = (uint8_t)((len_bits >> 16) & 0xffu);
      p[2] = (uint8_t)((len_bits >> 8) & 0xffu);
      p[3] = (uint8_t)(len_bits & 0xffu);
    }
  } else {
    if (is_net_order) {
      p[0] = (uint8_t)(len_bits & 0xffu);
      p[1] = (uint8_t)((len_bits >> 8) & 0xffu);
    } else {
      p[0] = (uint8_t)((len_bits >> 8) & 0xffu);
      p[1] = (uint8_t)(len_bits & 0xffu);
    }
  }
}

typedef int (*srv_rm3_sendser_fn)(void *conn, void *lsr, void *sp, uint64_t cur_time,
                                  uint8_t force_send, void *world, uint64_t cur_tick);
typedef int (*srv_netcomp_ser_fn)(void *rep, void *sp);
typedef void (*srv_netcomp_postser_fn)(void *rep);
static srv_rm3_sendser_fn     g_srv_orig_rm3_sendser  = NULL;
static srv_netcomp_ser_fn     g_srv_orig_nc_serialize = NULL;
static srv_netcomp_postser_fn g_srv_orig_nc_postser   = NULL;

static inline void sj_srv_bs_write_aligned_zeros(uint8_t *bs, uint32_t nbytes)
{
  typedef void (*bs_write_bits_fn)(void *bs, const uint8_t *in, uint32_t bits, uint8_t right_align);
  static const uint8_t k_zeros[4] = { 0u, 0u, 0u, 0u };
  uint32_t bits = (SJ_ABI_RD(uint32_t, bs, SJ_WIN_BS_OFF_BITS_USED) + 7u) & ~7u;
  uint32_t alloc = SJ_ABI_RD(uint32_t, bs, SJ_WIN_BS_OFF_BITS_ALLOC);
  uint8_t *data = *SJ_ABI_PTR(uint8_t *const, bs, SJ_WIN_BS_OFF_DATA);
  uint32_t nbits = nbytes << 3;
  SJ_ABI_WR(uint32_t, bs, SJ_WIN_BS_OFF_BITS_USED, bits);
  if (data && bits + nbits <= alloc) {
    uint8_t *dst = data + (bits >> 3);
    dst[0] = 0u;
    dst[1] = 0u;
    if (nbytes == 4u) {
      dst[2] = 0u;
      dst[3] = 0u;
    }
    SJ_ABI_WR(uint32_t, bs, SJ_WIN_BS_OFF_BITS_USED, bits + nbits);
  } else {
    ((bs_write_bits_fn)(g_srv_base + g_srv_rvas->rm3.bs_write_bits))(bs, k_zeros, nbits, 1u);
  }
}

/* Opt 14 v4: RM3 Full Pipeline pure kernels */
static int g_srv_rm3_full_enabled = 0;

/* Stock Win64 cEntity (without Linux Opt 10 MarkDirty hook) relies on
   ent[0x1c1] bit 1 (0x02) staying armed across ticks so cEntity::SerializeNetVars
   scans mNetVars (size at ent+0x1b8). An entity's header/NetVars section is
   guaranteed to emit 0 bits on incremental sync iff tags are clean, non-NetVar
   dirty bits (0xfc) are 0, and either bit 1 (0x02) is 0 or nv_count == 0. */
SJ_SRV_API int sj_srv_rm3_ent_header_is_clean(uint8_t tag_dirty,
                                              uint8_t ent_flags,
                                              uint64_t nv_count)
{
  if (tag_dirty != 0u) return 0;
  if ((ent_flags & 0xfcu) != 0u) return 0;
  if ((ent_flags & 0x02u) != 0u && nv_count != 0ULL) return 0;
  return 1;
}

/* Stock Win64 cEntity::PostSerialize (0x1025f0) reduces strictly to
   `ent[0x1c1] = 0x02u` (leaving ent[0x1c0] unchanged and skipping the mNetVars
   RB-tree walk) iff tags are clean, all non-bit-1 flags (0xfd, including bit 0)
   are 0, and either bit 1 (0x02) is 0 or nv_count == 0.
   CRITICAL: Any caller skipping stock cEntity::PostSerialize MUST still write
   `ent[0x1c1] = 0x02u` (matching 0x1027d6) so future NetVar updates replicate! */
SJ_SRV_API int sj_srv_rm3_ent_postser_rearm_only(uint8_t tag_dirty,
                                                 uint8_t ent_flags,
                                                 uint64_t nv_count)
{
  if (tag_dirty != 0u) return 0;
  if ((ent_flags & 0xfdu) != 0u) return 0;
  if ((ent_flags & 0x02u) != 0u && nv_count != 0ULL) return 0;
  return 1;
}

SJ_SRV_API int sj_srv_rm3_postser_can_skip_clean(uint32_t last_mode,
                                                 uint32_t bs_bits,
                                                 uint8_t tag_dirty,
                                                 uint8_t nv_ever_dirty)
{
  return (last_mode == 2u && bs_bits == 0u &&
          tag_dirty == 0u && nv_ever_dirty == 0u) ? 1 : 0;
}

static inline void sj_srv_bs_buf_write_bit(uint8_t *buf, uint32_t *bit_pos, int bit)
{
  uint32_t bp = *bit_pos;
  uint32_t byte_i = bp >> 3;
  uint32_t bit_mod = bp & 7u;
  if (bit_mod == 0u)
    buf[byte_i] = 0u;
  if (bit)
    buf[byte_i] |= (uint8_t)(0x80u >> bit_mod);
  *bit_pos = bp + 1u;
}

static inline void sj_srv_bs_buf_write_bits_u8_ra(uint8_t *buf, uint32_t *bit_pos,
                                                  uint8_t val, uint32_t nbits)
{
  uint32_t k;
  for (k = 0u; k < nbits; k++) {
    uint32_t shift = (nbits - 1u) - k;
    sj_srv_bs_buf_write_bit(buf, bit_pos, (int)((val >> shift) & 1u));
  }
}

static inline void sj_srv_bs_buf_write_u32_wire(uint8_t *buf, uint32_t *bit_pos,
                                                uint32_t val, int is_net_order)
{
  uint32_t w = is_net_order ? val : __builtin_bswap32(val);
  uint32_t bp = *bit_pos;
  uint32_t byte_i = bp >> 3;
  uint32_t bit_mod = bp & 7u;
  if (bit_mod == 0u) {
    memcpy(buf + byte_i, &w, 4u);
    *bit_pos = bp + 32u;
  } else {
    const uint8_t *sb = (const uint8_t *)&w;
    uint32_t rshift = bit_mod;
    uint32_t lshift = 8u - bit_mod;
    buf[byte_i + 0u] |= (uint8_t)(sb[0] >> rshift);
    buf[byte_i + 1u]  = (uint8_t)((sb[0] << lshift) | (sb[1] >> rshift));
    buf[byte_i + 2u]  = (uint8_t)((sb[1] << lshift) | (sb[2] >> rshift));
    buf[byte_i + 3u]  = (uint8_t)((sb[2] << lshift) | (sb[3] >> rshift));
    buf[byte_i + 4u]  = (uint8_t)(sb[3] << lshift);
    *bit_pos = bp + 32u;
  }
}

SJ_SRV_API int sj_srv_ent_serialize_tags_encode(const uint32_t *cur, uint32_t n_cur,
                                                const uint32_t *prev, uint32_t n_prev,
                                                int has_prev_vec, uint8_t dirty_flag,
                                                uint8_t ever_tags_bit, uint8_t full_sync,
                                                int is_net_order, uint8_t *out_buf,
                                                uint32_t out_cap_bits, uint32_t *io_bit_pos)
{
  uint32_t bp;
  if (!out_buf || !io_bit_pos)
    return -1;
  bp = *io_bit_pos;

  if ((ever_tags_bit == 0u || full_sync == 0u) && dirty_flag == 0u) {
    if (bp + 3u > out_cap_bits) return -1;
    sj_srv_bs_buf_write_bit(out_buf, &bp, 0);
    sj_srv_bs_buf_write_bit(out_buf, &bp, 0);
    sj_srv_bs_buf_write_bit(out_buf, &bp, 0);
    *io_bit_pos = bp;
    return 0;
  }
  if (n_cur > 63u || n_prev > 63u)
    return -1;

  if (!has_prev_vec || n_prev == 0u) {
    if (n_cur == 0u) {
      if (full_sync) {
        if (bp + 2u > out_cap_bits) return -1;
        sj_srv_bs_buf_write_bit(out_buf, &bp, 0);
        sj_srv_bs_buf_write_bit(out_buf, &bp, 1);
        *io_bit_pos = bp;
        return 1;
      } else {
        if (bp + 3u > out_cap_bits) return -1;
        sj_srv_bs_buf_write_bit(out_buf, &bp, 0);
        sj_srv_bs_buf_write_bit(out_buf, &bp, 0);
        sj_srv_bs_buf_write_bit(out_buf, &bp, 0);
        *io_bit_pos = bp;
        return 0;
      }
    }
    {
      uint32_t i;
      if (bp + 8u + n_cur * 32u > out_cap_bits) return -1;
      sj_srv_bs_buf_write_bit(out_buf, &bp, 1);
      sj_srv_bs_buf_write_bit(out_buf, &bp, 1);
      sj_srv_bs_buf_write_bits_u8_ra(out_buf, &bp, (uint8_t)n_cur, 6u);
      for (i = 0u; i < n_cur; i++)
        sj_srv_bs_buf_write_u32_wire(out_buf, &bp, cur[i], is_net_order);
      *io_bit_pos = bp;
      return 1;
    }
  }

  if (n_cur == 0u) {
    if (bp + 2u > out_cap_bits) return -1;
    sj_srv_bs_buf_write_bit(out_buf, &bp, 0);
    sj_srv_bs_buf_write_bit(out_buf, &bp, 1);
    *io_bit_pos = bp;
    return 1;
  }

  if (full_sync) {
    uint32_t i;
    if (bp + 8u + n_cur * 32u > out_cap_bits) return -1;
    sj_srv_bs_buf_write_bit(out_buf, &bp, 1);
    sj_srv_bs_buf_write_bit(out_buf, &bp, 1);
    sj_srv_bs_buf_write_bits_u8_ra(out_buf, &bp, (uint8_t)n_cur, 6u);
    for (i = 0u; i < n_cur; i++)
      sj_srv_bs_buf_write_u32_wire(out_buf, &bp, cur[i], is_net_order);
    *io_bit_pos = bp;
    return 1;
  }

  {
    uint32_t out_tags[64];
    uint32_t n_out = 0u, ic = 0u, ip = 0u, k;
    while (ic < n_cur) {
      if (ip < n_prev && cur[ic] >= prev[ip]) {
        if (cur[ic] == prev[ip]) ic++;
        ip++;
      } else {
        out_tags[n_out++] = cur[ic++];
      }
    }
    if (n_out < n_cur) {
      ic = 0u; ip = 0u;
      while (ic < n_cur && ip < n_prev) {
        if (cur[ic] < prev[ip]) ic++;
        else if (cur[ic] > prev[ip]) ip++;
        else { out_tags[n_out++] = cur[ic++]; ip++; }
      }
    }
    if (bp + 8u + n_out * 32u > out_cap_bits) return -1;
    sj_srv_bs_buf_write_bit(out_buf, &bp, 1);
    sj_srv_bs_buf_write_bit(out_buf, &bp, 1);
    sj_srv_bs_buf_write_bits_u8_ra(out_buf, &bp, (uint8_t)n_out, 6u);
    for (k = 0u; k < n_out; k++)
      sj_srv_bs_buf_write_u32_wire(out_buf, &bp, out_tags[k], is_net_order);
    *io_bit_pos = bp;
    return 1;
  }
}

SJ_SRV_API int sj_srv_bs_fast_copy_reset(uint8_t *dst_data, uint32_t dst_alloc_bits,
                                         uint32_t *dst_bits_used, uint32_t *dst_read_off,
                                         const uint8_t *src_data, uint32_t src_bits_used,
                                         uint32_t *src_read_off)
{
  uint32_t nbytes;
  if (!dst_data || !dst_bits_used || !dst_read_off || !src_read_off)
    return 0;
  if (*dst_bits_used != 0u || *src_read_off != 0u)
    return 0;
  if (src_bits_used == 0u)
    return 1;
  if (!src_data || src_bits_used > dst_alloc_bits)
    return 0;
  nbytes = (src_bits_used + 7u) >> 3;
  memcpy(dst_data, src_data, nbytes);
  if ((src_bits_used & 7u) != 0u) {
    uint8_t mask = (uint8_t)(0xffu << (8u - (src_bits_used & 7u)));
    dst_data[nbytes - 1u] &= mask;
  }
  *dst_bits_used = src_bits_used;
  *src_read_off = src_bits_used;
  return 1;
}

typedef uint8_t (*srv_ent_ser_tags_fn)(void *ent, void *bs, uint8_t full_sync);
static srv_ent_ser_tags_fn g_srv_orig_ent_ser_tags = NULL;

static uint8_t sj_srv_ent_serialize_tags_hook(void *ent_ptr, void *bs_ptr, uint8_t full_sync)
{
  typedef void (*bs_realloc_fn)(void *bs, uint32_t bits_to_write);
  uint8_t *ent = (uint8_t *)ent_ptr;
  uint8_t *bs = (uint8_t *)bs_ptr;
  const SjMsvcTagSet *ts;
  const SjMsvcProxyVec *prev_vec;
  const uint32_t *prev_beg = NULL;
  uint32_t n_cur, n_prev = 0u, bits_used, alloc_bits, need_bits;
  int has_prev_vec = 0, is_net_order, res;

  if (sj_srv_is_pure_client() || !ent || !bs ||
      (*(const uint32_t *)(g_srv_base + g_srv_rvas->rm3.bs_netorder_guard) & 1u) == 0u)
    return g_srv_orig_ent_ser_tags(ent_ptr, bs_ptr, full_sync);

  ts = SJ_ABI_CPTR(SjMsvcTagSet, ent, SJ_ENT_WIN_OFF_TAGSET);
  n_cur = ts->count;
  if (n_cur > 63u)
    return g_srv_orig_ent_ser_tags(ent_ptr, bs_ptr, full_sync);

  prev_vec = SJ_ABI_RD(const SjMsvcProxyVec *, ent, SJ_WIN_ENT_OFF_PREV_SER_TAGS_PTR);
  if (prev_vec != NULL) {
    const uint32_t *pb = (const uint32_t *)prev_vec->begin;
    const uint32_t *pe = (const uint32_t *)prev_vec->end;
    has_prev_vec = 1;
    if (pb && pe >= pb) {
      size_t diff = (size_t)(pe - pb);
      if (diff > 63u)
        return g_srv_orig_ent_ser_tags(ent_ptr, bs_ptr, full_sync);
      prev_beg = pb;
      n_prev = (uint32_t)diff;
    }
  }

  bits_used = SJ_ABI_RD(uint32_t, bs, SJ_WIN_BS_OFF_BITS_USED);
  alloc_bits = SJ_ABI_RD(uint32_t, bs, SJ_WIN_BS_OFF_BITS_ALLOC);
  need_bits = 8u + n_cur * 32u;
  if (bits_used + need_bits > alloc_bits) {
    ((bs_realloc_fn)(g_srv_base + g_srv_rvas->rm3.bs_add_bits_realloc))(bs, need_bits);
    alloc_bits = SJ_ABI_RD(uint32_t, bs, SJ_WIN_BS_OFF_BITS_ALLOC);
  }
  is_net_order = (*(const uint8_t *)(g_srv_base + g_srv_rvas->rm3.bs_netorder_flag) != 0u) ? 1 : 0;
  res = sj_srv_ent_serialize_tags_encode(
      ts->data, n_cur, prev_beg, n_prev, has_prev_vec,
      ent[SJ_ENT_WIN_OFF_TAGS_DIRTY], (uint8_t)(ent[SJ_ENT_WIN_OFF_NV_EVER_DIRTY] & 1u),
      full_sync, is_net_order,
      *SJ_ABI_PTR(uint8_t *const, bs, SJ_WIN_BS_OFF_DATA), alloc_bits, &bits_used);
  if (res < 0)
    return g_srv_orig_ent_ser_tags(ent_ptr, bs_ptr, full_sync);
  /* Match stock cEntity::SerializeTags: clear dirty flag when both cur and prev are empty. */
  if (n_cur == 0u && (!has_prev_vec || n_prev == 0u) &&
      !(((ent[SJ_ENT_WIN_OFF_NV_EVER_DIRTY] & 1u) == 0u || full_sync == 0u) &&
        ent[SJ_ENT_WIN_OFF_TAGS_DIRTY] == 0u)) {
    ent[SJ_ENT_WIN_OFF_TAGS_DIRTY] = 0u;
  }
  SJ_ABI_WR(uint32_t, bs, SJ_WIN_BS_OFF_BITS_USED, bits_used);
  return (uint8_t)res;
}

static void sj_srv_bs_write_bs_fast(void *dst_ptr, void *src_ptr)
{
  typedef void (*bs_write_bs_fn)(void *dst, void *src);
  if (dst_ptr && src_ptr) {
    uint8_t *dst = (uint8_t *)dst_ptr;
    uint8_t *src = (uint8_t *)src_ptr;
    if (sj_srv_bs_fast_copy_reset(*SJ_ABI_PTR(uint8_t *const, dst, SJ_WIN_BS_OFF_DATA),
                                  SJ_ABI_RD(uint32_t, dst, SJ_WIN_BS_OFF_BITS_ALLOC),
                                  SJ_ABI_PTR(uint32_t, dst, SJ_WIN_BS_OFF_BITS_USED),
                                  SJ_ABI_PTR(uint32_t, dst, SJ_WIN_BS_OFF_READ_OFFSET),
                                  SJ_ABI_RD(const uint8_t *, src, SJ_WIN_BS_OFF_DATA),
                                  SJ_ABI_RD(uint32_t, src, SJ_WIN_BS_OFF_BITS_USED),
                                  SJ_ABI_PTR(uint32_t, src, SJ_WIN_BS_OFF_READ_OFFSET))) {
      return;
    }
  }
  ((bs_write_bs_fn)(g_srv_base + g_srv_rvas->rm3.bs_write_bs))(dst_ptr, src_ptr);
}

static int sj_srv_netcomp_serialize_hook(void *rep_ptr, void *sp_ptr)
{
  typedef void (*ent_ser_fn)(void *ent, void *bs, uint8_t full_sync);
  typedef void *(*comp_getnet_fn)(void *comp);
  typedef uint8_t (*comp_uses32_fn)(void *net_if);
  typedef void (*comp_ser_fn)(void *net_if, void *bs, uint8_t full_sync);
  typedef void (*bs_write_bits_fn)(void *bs, const uint8_t *in, uint32_t bits, uint8_t right_align);
  uint8_t *rep = (uint8_t *)rep_ptr;
  uint8_t *sp = (uint8_t *)sp_ptr;
  uint8_t *nc;
  const uint8_t *nm;
  uint8_t *ent, *bs;
  int is_net_order, is_initial;
  uint32_t last_nonzero_bits = 0u;
  uint8_t pending_hdrs[32];
  uint32_t n_pending = 0u;
  void **cbeg, **cend;

  if (sj_srv_is_pure_client() || !rep || !sp)
    return g_srv_orig_nc_serialize(rep_ptr, sp_ptr);

  nc = rep - SJ_NETCOMP_WIN_OFF_REPLICA_SUBOBJ;
  bs = SJ_ABI_PTR(uint8_t, nc, SJ_NETCOMP_WIN_OFF_BITSTREAM);

  /* Opt 14 v4: Accelerate BOTH incremental sync AND initial full-sync (whenLastSerialized == 0). */
  is_initial = (SJ_ABI_RD(uint64_t, sp, SJ_WIN_RM3_SP_OFF_WHEN_LAST_SER) == 0ULL) ? 1 : 0;
  if ((is_initial && !g_srv_rm3_full_enabled) ||
      SJ_ABI_RD(uint32_t, nc, SJ_NETCOMP_WIN_OFF_LAST_SER_MODE) != 0u ||
      SJ_ABI_RD(uint32_t, bs, SJ_WIN_BS_OFF_BITS_USED) != 0u ||
      (*(const uint32_t *)(g_srv_base + g_srv_rvas->rm3.bs_netorder_guard) & 1u) == 0u) {
    return g_srv_orig_nc_serialize(rep_ptr, sp_ptr);
  }

  nm = *(const uint8_t *const *)(g_srv_base + g_srv_rvas->g_netmgr);
  if (!nm || nm[SJ_WCLI_WIN_OFF_NETMGR_IS_CLIENT] != 0u)
    return 5; /* RM3SR_DO_NOT_SERIALIZE */

  ent = *SJ_ABI_PTR(uint8_t *const, nc, SJ_NETCOMP_WIN_OFF_OWNER_ENT);
  if (!ent)
    return g_srv_orig_nc_serialize(rep_ptr, sp_ptr);

  is_net_order = (*(const uint8_t *)(g_srv_base + g_srv_rvas->rm3.bs_netorder_flag) != 0u) ? 1 : 0;
  SJ_ABI_WR(uint32_t, nc, SJ_NETCOMP_WIN_OFF_LAST_SER_MODE, is_initial ? 1u : 2u);

  /* 1. Entity tags & NetVars section (16-bit header). */
  if (!is_initial &&
      sj_srv_rm3_ent_header_is_clean(ent[SJ_ENT_WIN_OFF_TAGS_DIRTY],
                                     ent[SJ_ENT_WIN_OFF_NV_DIRTY_REARM],
                                     SJ_ABI_RD(uint64_t, ent, SJ_WIN_ENT_OFF_NETVARS_COUNT))) {
    pending_hdrs[n_pending++] = 0u;
  } else {
    uint32_t hdr_pos = 0u, bits_before, bits_after;
    sj_srv_bs_write_aligned_zeros(bs, 2u);
    bits_before = SJ_ABI_RD(uint32_t, bs, SJ_WIN_BS_OFF_BITS_USED);
    ((ent_ser_fn)(g_srv_base + g_srv_rvas->rm3.ent_serialize_fn))(ent, bs, (uint8_t)is_initial);
    bits_after = SJ_ABI_RD(uint32_t, bs, SJ_WIN_BS_OFF_BITS_USED);
    if (bits_after != bits_before) {
      uint32_t delta = bits_after - bits_before;
      if (delta <= 0xffffu) {
        sj_srv_rm3_bs_write_len_hdr(*SJ_ABI_PTR(uint8_t *const, bs, SJ_WIN_BS_OFF_DATA),
                                    hdr_pos, delta, 0, is_net_order);
        last_nonzero_bits = bits_after;
      } else {
        SJ_ABI_WR(uint32_t, bs, SJ_WIN_BS_OFF_BITS_USED, bits_before);
      }
    }
  }

  /* 2. Component loop: skip non-networked, defer clean networked headers (incremental only),
        serialize dirty/initial networked components with inline length backpatch. */
  cbeg = *SJ_ABI_PTR(void **const, ent, SJ_ENT_WIN_OFF_COMPS_BEGIN);
  cend = *SJ_ABI_PTR(void **const, ent, SJ_ENT_WIN_OFF_COMPS_END);
  for (; cbeg < cend; cbeg++) {
    uint8_t *comp = (uint8_t *)(*cbeg);
    void *const *vtbl = *(void *const *const *)comp;
    void *getnet = vtbl[0x80 / sizeof(void *)];
    if (getnet == (void *)(g_srv_base + g_srv_rvas->rm3.comp_getnet_null))
      continue;
    if (!is_initial && sj_srv_rm3_comp_is_clean(comp, g_srv_base)) {
      int u32 = sj_srv_rm3_comp_uses_u32_size(comp, g_srv_base);
      if (u32 >= 0) {
        if (n_pending == sizeof(pending_hdrs)) {
          uint32_t k;
          for (k = 0u; k < n_pending; k++)
            sj_srv_bs_write_aligned_zeros(bs, pending_hdrs[k] ? 4u : 2u);
          n_pending = 0u;
        }
        pending_hdrs[n_pending++] = (uint8_t)u32;
        continue;
      }
    }
    {
      uint8_t *net_if = (getnet == (void *)(g_srv_base + g_srv_rvas->rm3.comp_getnet_this))
          ? comp
          : (uint8_t *)((comp_getnet_fn)getnet)(comp);
      if (!net_if)
        continue;
      {
        uint32_t k;
        for (k = 0u; k < n_pending; k++)
          sj_srv_bs_write_aligned_zeros(bs, pending_hdrs[k] ? 4u : 2u);
        n_pending = 0u;
      }
      {
        void *const *nvtbl = *(void *const *const *)net_if;
        void *u32_fn = nvtbl[0x90 / sizeof(void *)];
        int is32;
        uint32_t hdr_pos, bits_before, bits_after;
        if (u32_fn == (void *)(g_srv_base + g_srv_rvas->rm3.comp_uses32_false))
          is32 = 0;
        else if (u32_fn == (void *)(g_srv_base + g_srv_rvas->rm3.comp_uses32_true))
          is32 = 1;
        else
          is32 = (((comp_uses32_fn)u32_fn)(net_if) != 0u) ? 1 : 0;
        hdr_pos = (SJ_ABI_RD(uint32_t, bs, SJ_WIN_BS_OFF_BITS_USED) + 7u) & ~7u;
        sj_srv_bs_write_aligned_zeros(bs, is32 ? 4u : 2u);
        bits_before = SJ_ABI_RD(uint32_t, bs, SJ_WIN_BS_OFF_BITS_USED);
        ((comp_ser_fn)nvtbl[0x98 / sizeof(void *)])(net_if, bs, (uint8_t)is_initial);
        bits_after = SJ_ABI_RD(uint32_t, bs, SJ_WIN_BS_OFF_BITS_USED);
        if (bits_after != bits_before) {
          uint32_t delta = bits_after - bits_before;
          if (!is32 && delta > 0xffffu) {
            SJ_ABI_WR(uint32_t, bs, SJ_WIN_BS_OFF_BITS_USED, bits_before);
          } else {
            sj_srv_rm3_bs_write_len_hdr(*SJ_ABI_PTR(uint8_t *const, bs, SJ_WIN_BS_OFF_DATA),
                                        hdr_pos, delta, is32, is_net_order);
            last_nonzero_bits = bits_after;
          }
        }
      }
    }
  }

  /* 3. Trim all trailing zero-length headers (pending_hdrs never written!). */
  SJ_ABI_WR(uint32_t, bs, SJ_WIN_BS_OFF_BITS_USED, last_nonzero_bits);
  if (last_nonzero_bits == 0u)
    return 5; /* RM3SR_DO_NOT_SERIALIZE */

  /* Copy cached BitStream into sp->outputBitstream[0]. */
  ((bs_write_bits_fn)(g_srv_base + g_srv_rvas->rm3.bs_write_bits))(
      sp, SJ_ABI_RD(const uint8_t *, bs, SJ_WIN_BS_OFF_DATA), last_nonzero_bits, 0u);
  SJ_ABI_WR(uint32_t, sp, SJ_WIN_RM3_SP_OFF_PRO_PRIORITY, 3u);
  SJ_ABI_WR(uint32_t, sp, SJ_WIN_RM3_SP_OFF_PRO_RECEIPT, 0u);
  return 1;
}

static void sj_srv_netcomp_postser_hook(void *rep_ptr)
{
  typedef void *(*comp_getnet_fn)(void *comp);
  typedef void (*comp_postser_fn)(void *net_if);
  typedef void (*ent_postser_fn)(void *ent);
  uint8_t *rep = (uint8_t *)rep_ptr;
  uint8_t *nc, *bs;
  const uint8_t *nm;
  uint8_t *ent;

  if (sj_srv_is_pure_client() || !rep) {
    g_srv_orig_nc_postser(rep_ptr);
    return;
  }
  nm = *(const uint8_t *const *)(g_srv_base + g_srv_rvas->g_netmgr);
  if (!nm || nm[SJ_WCLI_WIN_OFF_NETMGR_IS_CLIENT] != 0u)
    return;
  nc = rep - SJ_NETCOMP_WIN_OFF_REPLICA_SUBOBJ;
  bs = SJ_ABI_PTR(uint8_t, nc, SJ_NETCOMP_WIN_OFF_BITSTREAM);
  ent = *SJ_ABI_PTR(uint8_t *const, nc, SJ_NETCOMP_WIN_OFF_OWNER_ENT);
  if (!ent || ent[SJ_ENT_WIN_OFF_RETIRED] != 0u)
    return;
  /* Opt 14 v4: O(1) clean PostSerialize skip when incremental sync wrote 0 bits
     and entity tags/NetVars only need the stock 0x1c1 = 0x02 re-arm. */
  {
    int ent_rearm_only = sj_srv_rm3_ent_postser_rearm_only(
        ent[SJ_ENT_WIN_OFF_TAGS_DIRTY], ent[SJ_ENT_WIN_OFF_NV_DIRTY_REARM],
        SJ_ABI_RD(uint64_t, ent, SJ_WIN_ENT_OFF_NETVARS_COUNT));
    if (g_srv_rm3_full_enabled &&
        sj_srv_rm3_postser_can_skip_clean(SJ_ABI_RD(uint32_t, nc, SJ_NETCOMP_WIN_OFF_LAST_SER_MODE),
                                          SJ_ABI_RD(uint32_t, bs, SJ_WIN_BS_OFF_BITS_USED),
                                          ent[SJ_ENT_WIN_OFF_TAGS_DIRTY],
                                          ent_rearm_only ? 0u : 1u)) {
      ent[SJ_ENT_WIN_OFF_NV_DIRTY_REARM] = SJ_ENT_NV_REARM_CLEAN_VAL; /* Match stock cEntity::PostSerialize re-arm! */
      SJ_ABI_WR(uint32_t, nc, SJ_NETCOMP_WIN_OFF_LAST_SER_MODE, 0u);
      SJ_ABI_WR(uint32_t, bs, SJ_WIN_BS_OFF_BITS_USED, 0u);
      SJ_ABI_WR(uint32_t, bs, SJ_WIN_BS_OFF_READ_OFFSET, 0u);
      return;
    }
    {
      void **cbeg = *SJ_ABI_PTR(void **const, ent, SJ_ENT_WIN_OFF_COMPS_BEGIN);
      void **cend = *SJ_ABI_PTR(void **const, ent, SJ_ENT_WIN_OFF_COMPS_END);
      for (; cbeg < cend; cbeg++) {
        uint8_t *comp = (uint8_t *)(*cbeg);
        if (sj_srv_rm3_comp_postser_inline(comp, g_srv_base))
          continue;
        {
          void *const *vtbl = *(void *const *const *)comp;
          void *net_if = ((comp_getnet_fn)vtbl[0x80 / sizeof(void *)])(comp);
          if (net_if) {
            void *const *nvtbl = *(void *const *const *)net_if;
            ((comp_postser_fn)nvtbl[0xa8 / sizeof(void *)])(net_if);
          }
        }
      }
    }
    if (!g_srv_rm3_full_enabled || !ent_rearm_only) {
      ((ent_postser_fn)(g_srv_base + g_srv_rvas->rm3.ent_postser_fn))(ent);
    } else {
      ent[SJ_ENT_WIN_OFF_NV_DIRTY_REARM] = SJ_ENT_NV_REARM_CLEAN_VAL; /* Match stock cEntity::PostSerialize re-arm! */
    }
  }
  if (SJ_ABI_RD(uint32_t, nc, SJ_NETCOMP_WIN_OFF_LAST_SER_MODE) != 0u) {
    SJ_ABI_WR(uint32_t, nc, SJ_NETCOMP_WIN_OFF_LAST_SER_MODE, 0u);
    /* Inline BitStream::Reset: numberOfBitsUsed=0, readOffset=0 */
    SJ_ABI_WR(uint32_t, bs, SJ_WIN_BS_OFF_BITS_USED, 0u);
    SJ_ABI_WR(uint32_t, bs, SJ_WIN_BS_OFF_READ_OFFSET, 0u);
  }
}

/* Opt 31 (Opt 75C): RM3::Update dirty-only alreadyPreSerialized reset state */
#ifndef STARVEJIT_WIN64_SRV_UNIT_TEST
#define SJ_SRV_RM3_PRESER_MAX 4096u
typedef struct SjSrvRm3PreSerState {
  uint8_t *dirty[SJ_SRV_RM3_PRESER_MAX];
  uint32_t count;
  uint8_t  any_serialized;
  uint8_t  overflow;
} SjSrvRm3PreSerState;
#endif

static SjSrvRm3PreSerState g_srv_rm3_preser;
static void *g_srv_rm3_preser_last_world = NULL;

static void sj_srv_rm3_preser_on_reset(void)
{
  g_srv_rm3_preser.count = 0u;
  g_srv_rm3_preser.any_serialized = 1u;
  g_srv_rm3_preser.overflow = 1u;
  g_srv_rm3_preser_last_world = NULL;
}

SJ_SRV_API void sj_srv_rm3_preser_mark_dirty(SjSrvRm3PreSerState *st, uint8_t *replica)
{
  if (!st || !replica) return;
  st->any_serialized = 1u;
  if (st->overflow) return;
  if (st->count < SJ_SRV_RM3_PRESER_MAX)
    st->dirty[st->count++] = replica;
  else
    st->overflow = 1u;
}

SJ_SRV_API void sj_srv_rm3_preser_on_deref(SjSrvRm3PreSerState *st, const void *replica)
{
  uint32_t i;
  if (!st || !replica || !st->any_serialized || st->count == 0u)
    return;
  for (i = 0u; i < st->count; i++) {
    if ((const void *)st->dirty[i] == replica)
      st->dirty[i] = NULL;
  }
}

SJ_SRV_API int sj_srv_rm3_preser_reset_tick(SjSrvRm3PreSerState *st,
                                            void *const *all_replicas,
                                            uint32_t all_count)
{
  uint32_t i;
  if (!st || !st->any_serialized)
    return 0; /* O(1) instant skip: nothing serialized last tick! */
  if (!st->overflow) {
    for (i = 0u; i < st->count; i++) {
      uint8_t *r = st->dirty[i];
      if (r) r[SJ_WIN_REP3_OFF_ALREADY_PRESER] = 0u;
    }
    st->count = 0u;
    st->any_serialized = 0u;
    return 1; /* Dirty-only O(D) clear! */
  }
  if (all_replicas) {
    for (i = 0u; i < all_count; i++) {
      uint8_t *r = (uint8_t *)all_replicas[i];
      if (r) r[SJ_WIN_REP3_OFF_ALREADY_PRESER] = 0u;
    }
  }
  st->count = 0u;
  st->any_serialized = 0u;
  st->overflow = 0u;
  return 2; /* Stock fallback clear on >4096 overflow */
}

static void sj_srv_rm3_preser_entry(void *world)
{
  if (sj_srv_is_pure_client()) {
    /* On pure client, perform the stock clear loop and reset host tracking. */
    if (world) {
      void *const *arr = *SJ_ABI_PTR(void *const *const, world, SJ_WIN_RM3_WORLD_OFF_REPLICAS_DATA);
      uint32_t cnt     = SJ_ABI_RD(uint32_t, world, SJ_WIN_RM3_WORLD_OFF_REPLICAS_SIZE);
      if (arr) {
        uint32_t i;
        for (i = 0u; i < cnt; i++) {
          uint8_t *r = (uint8_t *)arr[i];
          if (r) r[SJ_WIN_REP3_OFF_ALREADY_PRESER] = 0u;
        }
      }
    }
    g_srv_rm3_preser.count = 0u;
    g_srv_rm3_preser.any_serialized = 0u;
    g_srv_rm3_preser.overflow = 0u;
    g_srv_rm3_preser_last_world = NULL;
    return;
  }
  if (__builtin_expect(g_srv_rm3_preser_last_world != NULL &&
                       g_srv_rm3_preser_last_world != world, 0)) {
    g_srv_rm3_preser.count = 0u;
    g_srv_rm3_preser.any_serialized = 1u;
    g_srv_rm3_preser.overflow = 1u;
  }
  g_srv_rm3_preser_last_world = world;
  if (!g_srv_rm3_preser.any_serialized)
    return;
  if (world) {
    void *const *arr = *SJ_ABI_PTR(void *const *const, world, SJ_WIN_RM3_WORLD_OFF_REPLICAS_DATA);
    uint32_t cnt     = SJ_ABI_RD(uint32_t, world, SJ_WIN_RM3_WORLD_OFF_REPLICAS_SIZE);
    (void)sj_srv_rm3_preser_reset_tick(&g_srv_rm3_preser, arr, cnt);
  } else {
    (void)sj_srv_rm3_preser_reset_tick(&g_srv_rm3_preser, NULL, 0u);
  }
}

typedef void (*srv_rm3_deref_fn)(void *rm3, void *replica, uint8_t world_id);
typedef void (*srv_rm3_dereflist_fn)(void *rm3, void *list_ptr, void *out_list, uint8_t world_id);
static srv_rm3_deref_fn     g_srv_orig_rm3_deref = NULL;
static srv_rm3_dereflist_fn g_srv_orig_rm3_dereflist = NULL;

static void sj_srv_rm3_deref_hook(void *rm3, void *replica, uint8_t world_id)
{
  if (!sj_srv_is_pure_client() && g_srv_rm3_preser.any_serialized && replica)
    sj_srv_rm3_preser_on_deref(&g_srv_rm3_preser, replica);
  g_srv_orig_rm3_deref(rm3, replica, world_id);
}

static void sj_srv_rm3_dereflist_hook(void *rm3, void *list_ptr, void *out_list, uint8_t world_id)
{
  if (!sj_srv_is_pure_client() && g_srv_rm3_preser.any_serialized && list_ptr) {
    void *const *arr = *(void *const *const *)list_ptr;
    uint32_t cnt     = SJ_ABI_RD(uint32_t, list_ptr, SJ_WIN_RM3_OLIST_OFF_SIZE);
    if (arr && cnt > 0u) {
      if (cnt > 64u) {
        /* Large batch deref: trigger safe stock fallback on next Update tick! */
        g_srv_rm3_preser.overflow = 1u;
      } else {
        uint32_t i;
        for (i = 0u; i < cnt; i++)
          sj_srv_rm3_preser_on_deref(&g_srv_rm3_preser, arr[i]);
      }
    }
  }
  g_srv_orig_rm3_dereflist(rm3, list_ptr, out_list, world_id);
}

static int sj_srv_install_opt31_rm3_preser(int opt14_clean_ok)
{
  static const uint8_t sig_deref[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c,
    0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x41
  };
  static const uint8_t sig_dereflist[16] = {
    0x4c, 0x8b, 0xdc, 0x56, 0x41, 0x54, 0x41, 0x55,
    0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xec, 0xa0
  };
  static const uint8_t sig_preser_loop[45] = {
    0x45, 0x8b, 0xdd, 0x45, 0x39, 0x6e, 0x18, 0x76, 0x24,
    0x49, 0x8b, 0xd5, 0x0f, 0x1f, 0x40, 0x00, 0x49, 0x8b,
    0x46, 0x10, 0x41, 0xff, 0xc3, 0x48, 0x83, 0xc2, 0x08,
    0x48, 0x8b, 0x4c, 0x02, 0xf8, 0x44, 0x88, 0xa9, 0x78,
    0x01, 0x00, 0x00, 0x45, 0x3b, 0x5e, 0x18, 0x72, 0xe3
  };
  uintptr_t o_d = 0, o_dl = 0;
  uint8_t *stub;
  uint8_t *target;
  intptr_t rel;
  DWORD old_prot = 0;

  if (!opt14_clean_ok)
    return 0;
  if (!sj_srv_verify_bytes(g_srv_rvas->rm3.update_preser, sig_preser_loop,
                           sizeof(sig_preser_loop), "RM3::Update_PreSerLoop"))
    return 0;
  if (!sj_srv_install_detour(g_srv_rvas->rm3.dereference, sig_deref, sizeof(sig_deref), 10,
                             (uintptr_t)sj_srv_rm3_deref_hook, &o_d,
                             "RM3::Dereference"))
    return 0;
  g_srv_orig_rm3_deref = (srv_rm3_deref_fn)o_d;
  if (!sj_srv_install_detour(g_srv_rvas->rm3.dereference_list, sig_dereflist, sizeof(sig_dereflist), 12,
                             (uintptr_t)sj_srv_rm3_dereflist_hook, &o_dl,
                             "RM3::DereferenceList"))
    return 0;
  g_srv_orig_rm3_dereflist = (srv_rm3_dereflist_fn)o_dl;
  g_srv_opt31_deref_hooked = 1;

  stub = sj_srv_alloc_island_bytes(32);
  if (!stub)
    return 0;
  {
    uintptr_t fn_addr = (uintptr_t)sj_srv_rm3_preser_entry;
    /* mov rcx, r14; sub rsp, 0x28; mov rax, fn; call rax; add rsp, 0x28; ret */
    stub[0]  = 0x4c; stub[1]  = 0x89; stub[2]  = 0xf1;
    stub[3]  = 0x48; stub[4]  = 0x83; stub[5]  = 0xec; stub[6]  = 0x28;
    stub[7]  = 0x48; stub[8]  = 0xb8;
    memcpy(stub + 9, &fn_addr, sizeof(fn_addr));
    stub[17] = 0xff; stub[18] = 0xd0;
    stub[19] = 0x48; stub[20] = 0x83; stub[21] = 0xc4; stub[22] = 0x28;
    stub[23] = 0xc3;
    memset(stub + 24, 0x90, 8);
    FlushInstructionCache(GetCurrentProcess(), stub, 32);
  }
  target = (uint8_t *)(g_srv_base + g_srv_rvas->rm3.update_preser);
  rel = (intptr_t)stub - (intptr_t)(target + 5);
  if (rel < INT32_MIN || rel > INT32_MAX)
    return 0;
  if (!VirtualProtect(target, sizeof(sig_preser_loop), PAGE_EXECUTE_READWRITE, &old_prot))
    return 0;
  {
    int32_t rel32 = (int32_t)rel;
    target[0] = 0xe8;
    memcpy(target + 1, &rel32, 4);
    target[5] = 0xeb;
    target[6] = 0x26; /* jmp +0x26: 0x1f0e17 + 0x26 == 0x1f0e3d */
    memset(target + 7, 0x90, sizeof(sig_preser_loop) - 7);
  }
  VirtualProtect(target, sizeof(sig_preser_loop), old_prot, &old_prot);
  FlushInstructionCache(GetCurrentProcess(), target, sizeof(sig_preser_loop));
  return 1;
}

static int sj_srv_rm3_sendser_hook(void *conn, void *lsr, void *sp, uint64_t cur_time,
                                   uint8_t force_send, void *world, uint64_t cur_tick)
{
  uint8_t *replica;
  if (sj_srv_is_pure_client())
    return g_srv_orig_rm3_sendser(conn, lsr, sp, cur_time, force_send, world, cur_tick);
  replica = lsr ? *(uint8_t **)lsr : NULL;
  if (replica && replica[SJ_WIN_REP3_OFF_ALREADY_PRESER] == 0u) {
    int is_nc = (*(void *const *)replica == (const void *)(g_srv_base + g_srv_rvas->rm3.vtbl_netcomp_rm3));
    if (is_nc) {
      uint8_t *nc = replica - SJ_NETCOMP_WIN_OFF_REPLICA_SUBOBJ;
      const uint8_t *bs = SJ_ABI_CPTR(uint8_t, nc, SJ_NETCOMP_WIN_OFF_BITSTREAM);
      uint64_t net_id = SJ_ABI_RD(uint64_t, nc, SJ_WIN_NETCOMP_OFF_NET_ID);
      int has_nid = (net_id != UINT64_MAX);
      int is_init = (*SJ_ABI_PTR(void *const, lsr, SJ_WIN_RM3_LSR_OFF_LAST_BS) == NULL);
      const uint8_t *nm = *(const uint8_t *const *)(g_srv_base + g_srv_rvas->g_netmgr);
      int nm_cli = (!nm || nm[SJ_WCLI_WIN_OFF_NETMGR_IS_CLIENT] != 0u);
      const uint8_t *ent = SJ_ABI_RD(const uint8_t *, nc, SJ_NETCOMP_WIN_OFF_OWNER_ENT);
      int ent_inv = (!ent || ent[SJ_ENT_WIN_OFF_RETIRED] != 0u);
      uint32_t last_mode = SJ_ABI_RD(uint32_t, nc, SJ_NETCOMP_WIN_OFF_LAST_SER_MODE);
      uint32_t bs_bits   = SJ_ABI_RD(uint32_t, bs, SJ_WIN_BS_OFF_BITS_USED);
      int all_clean = 0;
      int dec;

      if (has_nid && !force_send && !is_init && !nm_cli && !ent_inv &&
          last_mode == 0u && bs_bits == 0u) {
        if (sj_srv_rm3_ent_header_is_clean(ent[SJ_ENT_WIN_OFF_TAGS_DIRTY],
                                           ent[SJ_ENT_WIN_OFF_NV_DIRTY_REARM],
                                           SJ_ABI_RD(uint64_t, ent, SJ_WIN_ENT_OFF_NETVARS_COUNT))) {
          uint8_t *const *cb = *SJ_ABI_PTR(uint8_t *const *const, ent, SJ_ENT_WIN_OFF_COMPS_BEGIN);
          uint8_t *const *ce = *SJ_ABI_PTR(uint8_t *const *const, ent, SJ_ENT_WIN_OFF_COMPS_END);
          all_clean = 1;
          for (; cb < ce; cb++) {
            if (!sj_srv_rm3_comp_is_clean(*cb, g_srv_base)) {
              all_clean = 0;
              break;
            }
          }
        }
      }

      dec = sj_srv_rm3_send_serialize_decide(is_nc, has_nid, force_send != 0,
                                             is_init, nm_cli, ent_inv,
                                             last_mode, bs_bits, all_clean);
      if (dec == 1)
        return 1;
      if (dec == 2) {
        SJ_ABI_WR(uint32_t, nc, SJ_NETCOMP_WIN_OFF_LAST_SER_MODE, 2u);
        return 1;
      }
    }
  }
  {
    uint8_t was_set = replica ? replica[SJ_WIN_REP3_OFF_ALREADY_PRESER] : 1u;
    int rc = g_srv_orig_rm3_sendser(conn, lsr, sp, cur_time, force_send, world, cur_tick);
    if (replica && !was_set && replica[SJ_WIN_REP3_OFF_ALREADY_PRESER] != 0u)
      sj_srv_rm3_preser_mark_dirty(&g_srv_rm3_preser, replica);
    return rc;
  }
}

static int sj_srv_install_opt14_rm3(int want_v3, int want_full,
                                    int *out_clean, int *out_ser, int *out_post,
                                    int *out_tags, int *out_bsw)
{
  static const uint8_t sig_ss[16] = {
    0x40, 0x53, 0x56, 0x57, 0x41, 0x55, 0x41, 0x56,
    0x48, 0x83, 0xec, 0x60, 0x48, 0x8b, 0x32, 0x4c
  };
  static const uint8_t sig_ser[16] = {
    0x48, 0x89, 0x54, 0x24, 0x10, 0x48, 0x89, 0x4c,
    0x24, 0x08, 0x56, 0x57, 0x48, 0x81, 0xec, 0xa8
  };
  static const uint8_t sig_post[16] = {
    0x40, 0x55, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b,
    0x05, 0x00, 0x00, 0x00, 0x00, 0x48, 0x8b, 0xe9
  };
  static const uint8_t mask_post[16] = {
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff
  };
  static const uint8_t sig_ent_ser[8]  = {0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x6c};
  static const uint8_t sig_ent_post[8] = {0x40, 0x53, 0x48, 0x83, 0xec, 0x40, 0x80, 0xb9};
  static const uint8_t sig_bs_wb[8]    = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c};
  static const uint8_t sig_bs_rst[8]   = {0x33, 0xc0, 0x89, 0x01, 0x89, 0x41, 0x08, 0xc3};
  static const uint8_t sig_gn_null[3]  = {0x33, 0xc0, 0xc3};
  static const uint8_t sig_u32_f[3]    = {0x32, 0xc0, 0xc3};
  static const uint8_t sig_u32_t[3]    = {0xb0, 0x01, 0xc3};
  static const uint8_t sig_ser_tags[16] = {
    0x40, 0x57, 0x41, 0x54, 0x41, 0x55, 0x48, 0x81,
    0xec, 0xb0, 0x01, 0x00, 0x00, 0x48, 0x8b, 0x05
  };
  static const uint8_t sig_bs_reall[8] = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x57, 0x48, 0x83};
  static const uint8_t sig_bs_wbs[8]   = {0x48, 0x83, 0xec, 0x28, 0x44, 0x8b, 0x02, 0x8b};
  uintptr_t bsw_rvas[4] = {
    g_srv_rvas->rm3.ssic_bsw_1, g_srv_rvas->rm3.ssic_bsw_2,
    g_srv_rvas->rm3.ssic_bsw_3, g_srv_rvas->rm3.ssic_bsw_4
  };
  uint8_t sig_bsw[4][5];
  uintptr_t nc_getnetid_rva = g_srv_rvas->rm3.nc_getnetid;
  uintptr_t nc_queryser_rva = g_srv_rvas->rm3.nc_queryser;
  uintptr_t orig = 0;
  int ok_c = 0, ok_s = 0, ok_p = 0, ok_t = 0, ok_b = 0;
  int bi;

  for (bi = 0; bi < 4; bi++) {
    int32_t rel = (int32_t)((intptr_t)g_srv_rvas->rm3.bs_write_bs -
                            (intptr_t)(bsw_rvas[bi] + 5));
    sig_bsw[bi][0] = 0xe8;
    memcpy(&sig_bsw[bi][1], &rel, 4);
  }

  g_srv_rm3_full_enabled = (want_v3 && want_full) ? 1 : 0;

  if (!sj_srv_verify_vtable_slot(g_srv_rvas->rm3.vtbl_netcomp_rm3, 3, nc_getnetid_rva, "NetComp::GetNetID") ||
      !sj_srv_verify_vtable_slot(g_srv_rvas->rm3.vtbl_netcomp_rm3, 0x98 / 8, nc_queryser_rva, "NetComp::QuerySer") ||
      !sj_srv_verify_vtable_slot(g_srv_rvas->rm3.vtbl_netcomp_rm3, 0xa0 / 8, g_srv_rvas->rm3.netcomp_postser, "NetComp::PostSer") ||
      !sj_srv_verify_vtable_slot(g_srv_rvas->rm3.vtbl_netcomp_rm3, 0xa8 / 8, g_srv_rvas->rm3.netcomp_serialize, "NetComp::Serialize")) {
    *out_clean = 0; *out_ser = 0; *out_post = 0; *out_tags = 0; *out_bsw = 0;
    return 0;
  }
  if (sj_srv_install_detour(g_srv_rvas->rm3.send_ser_if_chg, sig_ss, sizeof(sig_ss), 12,
                            (uintptr_t)sj_srv_rm3_sendser_hook, &orig,
                            "Connection_RM3::SendSerializeIfChanged")) {
    g_srv_orig_rm3_sendser = (srv_rm3_sendser_fn)orig;
    ok_c = 1;
  }
  if (want_v3 &&
      sj_srv_verify_bytes(g_srv_rvas->rm3.comp_getnet_null, sig_gn_null, 3, "cComp::GetNet_Null") &&
      sj_srv_verify_bytes(g_srv_rvas->rm3.comp_uses32_false, sig_u32_f, 3, "cComp::Uses32_False") &&
      sj_srv_verify_bytes(g_srv_rvas->rm3.comp_uses32_true, sig_u32_t, 3, "cComp::Uses32_True") &&
      sj_srv_verify_bytes(g_srv_rvas->rm3.ent_serialize_fn, sig_ent_ser, 8, "cEntity::Serialize") &&
      sj_srv_verify_bytes(g_srv_rvas->rm3.ent_postser_fn, sig_ent_post, 8, "cEntity::PostSerialize") &&
      sj_srv_verify_bytes(g_srv_rvas->rm3.bs_write_bits, sig_bs_wb, 8, "BitStream::WriteBits") &&
      sj_srv_verify_bytes(g_srv_rvas->rm3.bs_reset, sig_bs_rst, 8, "BitStream::Reset")) {
    orig = 0;
    if (sj_srv_install_detour(g_srv_rvas->rm3.netcomp_serialize, sig_ser, sizeof(sig_ser), 10,
                              (uintptr_t)sj_srv_netcomp_serialize_hook, &orig,
                              "cNetworkComponent::Serialize")) {
      g_srv_orig_nc_serialize = (srv_netcomp_ser_fn)orig;
      ok_s = 1;
    }
    orig = 0;
    {
      int32_t nm_disp = 0;
      uintptr_t nm_tgt;
      memcpy(&nm_disp, (const uint8_t *)(g_srv_base + g_srv_rvas->rm3.netcomp_postser) + 9, 4);
      nm_tgt = (uintptr_t)((intptr_t)(g_srv_rvas->rm3.netcomp_postser + 13) + (intptr_t)nm_disp);
      if (nm_tgt == g_srv_rvas->g_netmgr &&
          sj_srv_install_detour_masked(g_srv_rvas->rm3.netcomp_postser, sig_post, mask_post,
                                       sizeof(sig_post), 6,
                                       (uintptr_t)sj_srv_netcomp_postser_hook, &orig,
                                       "cNetworkComponent::PostSerialize")) {
        g_srv_orig_nc_postser = (srv_netcomp_postser_fn)orig;
        ok_p = 1;
      } else if (nm_tgt != g_srv_rvas->g_netmgr && g_srv_log) {
        g_srv_log("SrvOpt skip cNetworkComponent::PostSerialize: g_netmgr disp mismatch (got 0x%llx exp 0x%llx)",
                  (unsigned long long)nm_tgt, (unsigned long long)g_srv_rvas->g_netmgr);
      }
    }
  }
  /* Opt 14 v4: Zero-alloc cEntity::SerializeTags + 4x fast BitStream::Write(BitStream*). */
  if (want_full) {
    orig = 0;
    if (sj_srv_verify_bytes(g_srv_rvas->rm3.bs_add_bits_realloc, sig_bs_reall, 8, "BitStream::AddBitsRealloc") &&
        sj_srv_install_detour(g_srv_rvas->rm3.ent_serialize_tags, sig_ser_tags, sizeof(sig_ser_tags), 13,
                              (uintptr_t)sj_srv_ent_serialize_tags_hook, &orig,
                              "cEntity::SerializeTags")) {
      g_srv_orig_ent_ser_tags = (srv_ent_ser_tags_fn)orig;
      ok_t = 1;
    }
    if (sj_srv_verify_bytes(g_srv_rvas->rm3.bs_write_bs, sig_bs_wbs, 8, "BitStream::WriteBS") &&
        sj_srv_verify_bytes(bsw_rvas[0], sig_bsw[0], 5, "SSIC::BSWrite1") &&
        sj_srv_verify_bytes(bsw_rvas[1], sig_bsw[1], 5, "SSIC::BSWrite2") &&
        sj_srv_verify_bytes(bsw_rvas[2], sig_bsw[2], 5, "SSIC::BSWrite3") &&
        sj_srv_verify_bytes(bsw_rvas[3], sig_bsw[3], 5, "SSIC::BSWrite4")) {
      uint8_t *stub = sj_srv_alloc_island_bytes(16);
      if (stub) {
        uintptr_t target = (uintptr_t)sj_srv_bs_write_bs_fast;
        stub[0] = 0xff; stub[1] = 0x25;
        stub[2] = 0x00; stub[3] = 0x00; stub[4] = 0x00; stub[5] = 0x00;
        memcpy(stub + 6, &target, sizeof(target));
        stub[14] = 0x90; stub[15] = 0x90;
        FlushInstructionCache(GetCurrentProcess(), stub, 16);
        if (sj_srv_patch_call_rel32_to_stub(bsw_rvas[0], sig_bsw[0], stub, "SSIC::BSWrite1")) ok_b++;
        if (sj_srv_patch_call_rel32_to_stub(bsw_rvas[1], sig_bsw[1], stub, "SSIC::BSWrite2")) ok_b++;
        if (sj_srv_patch_call_rel32_to_stub(bsw_rvas[2], sig_bsw[2], stub, "SSIC::BSWrite3")) ok_b++;
        if (sj_srv_patch_call_rel32_to_stub(bsw_rvas[3], sig_bsw[3], stub, "SSIC::BSWrite4")) ok_b++;
      }
    }
  }
  *out_clean = ok_c;
  *out_ser   = ok_s;
  *out_post  = ok_p;
  *out_tags  = ok_t;
  *out_bsw   = ok_b;
  return (ok_c || ok_s || ok_p || ok_t || ok_b);
}

/* =========================================================================
** Opt 15: cEntityManager::Update & WallUpdate O(1) Noop Pool Skip
** ========================================================================= */

static void sj_srv_em_update_fast(void *em_ptr, float dt)
{
  typedef void (*batch_fn_t)(float);
  typedef void (*comp_upd_fn_t)(void *, float);
  typedef void (*flush_fn_t)(void *);
  uint8_t *em = (uint8_t *)em_ptr;
  const uint8_t *sim = SJ_ABI_RD(const uint8_t *, em, SJ_EM_WIN_OFF_SIM);
  const uint8_t *st = sim ? SJ_ABI_RD(const uint8_t *, sim, SJ_SIM_WIN_OFF_GAME_PTR) : NULL;
  uint32_t mode = st ? SJ_ABI_RD(uint32_t, st, SJ_WIN_GAME_OFF_SIM_STATE) : 0u;
  void *noop_fn = (void *)(g_srv_base + g_srv_rvas->core.comp_postupdate_noop);

  if (mode != 1u && mode != 2u) {
    uint8_t **lb = *SJ_ABI_PTR(uint8_t **const, em, SJ_EM_WIN_OFF_UPDATE_LISTS_BEGIN);
    uint8_t **le = *SJ_ABI_PTR(uint8_t **const, em, SJ_EM_WIN_OFF_UPDATE_LISTS_END);
    em[SJ_EM_WIN_OFF_SLEEP_ON] = 0;
    for (; lb < le; lb++) {
      uint8_t *list = *lb;
      if (list[SJ_WIN_CPOOL_OFF_IS_SPLIT] != 0u) {
        batch_fn_t bfn = SJ_ABI_RD(batch_fn_t, list, SJ_WIN_CPOOL_OFF_BATCH_FN);
        if (bfn) {
          bfn(dt);
        } else {
          void **cb = *SJ_ABI_PTR(void **const, list, SJ_WIN_CPOOL_OFF_ACTIVE_BEGIN);
          void **ce = *SJ_ABI_PTR(void **const, list, SJ_WIN_CPOOL_OFF_ACTIVE_END);
          if (cb < ce) {
            void *fn = (*(void *const *const *)(*cb))[1]; /* +0x08 */
            if (fn != noop_fn) {
              for (; cb < ce; cb++) {
                void *c = *cb;
                ((comp_upd_fn_t)((*(void *const *const *)c)[1]))(c, dt);
              }
            }
          }
        }
      } else {
        void **cb = *SJ_ABI_PTR(void **const, list, SJ_WIN_CPOOL_OFF_ALL_BEGIN);
        void **ce = *SJ_ABI_PTR(void **const, list, SJ_WIN_CPOOL_OFF_ALL_END);
        if (cb < ce) {
          void *fn = (*(void *const *const *)(*cb))[1];
          if (fn != noop_fn) {
            for (; cb < ce; cb++) {
              void *c = *cb;
              ((comp_upd_fn_t)((*(void *const *const *)c)[1]))(c, dt);
            }
          }
        }
      }
    }
    em[SJ_EM_WIN_OFF_SLEEP_ON] = 1;
  }
  ((flush_fn_t)(g_srv_base + g_srv_rvas->core.em_flush_pending))(em);
}

static void sj_srv_em_wallupdate_fast(void *em_ptr, float dt)
{
  typedef void (*comp_wupd_fn_t)(void *, float);
  uint8_t *em = (uint8_t *)em_ptr;
  const uint8_t *sim = SJ_ABI_RD(const uint8_t *, em, SJ_EM_WIN_OFF_SIM);
  const uint8_t *st = sim ? SJ_ABI_RD(const uint8_t *, sim, SJ_SIM_WIN_OFF_GAME_PTR) : NULL;
  uint32_t mode = st ? SJ_ABI_RD(uint32_t, st, SJ_WIN_GAME_OFF_SIM_STATE) : 0u;
  void *noop_fn = (void *)(g_srv_base + g_srv_rvas->core.comp_postupdate_noop);

  if (mode != 1u && mode != 2u) {
    uint8_t **lb = *SJ_ABI_PTR(uint8_t **const, em, SJ_EM_WIN_OFF_WALL_UPDATE_LISTS_BEGIN);
    uint8_t **le = *SJ_ABI_PTR(uint8_t **const, em, SJ_EM_WIN_OFF_WALL_UPDATE_LISTS_END);
    for (; lb < le; lb++) {
      uint8_t *list = *lb;
      void **cb = list[SJ_WIN_CPOOL_OFF_IS_SPLIT]
          ? *SJ_ABI_PTR(void **const, list, SJ_WIN_CPOOL_OFF_ACTIVE_BEGIN)
          : *SJ_ABI_PTR(void **const, list, SJ_WIN_CPOOL_OFF_ALL_BEGIN);
      void **ce = list[SJ_WIN_CPOOL_OFF_IS_SPLIT]
          ? *SJ_ABI_PTR(void **const, list, SJ_WIN_CPOOL_OFF_ACTIVE_END)
          : *SJ_ABI_PTR(void **const, list, SJ_WIN_CPOOL_OFF_ALL_END);
      if (cb < ce) {
        void *fn = (*(void *const *const *)(*cb))[2]; /* +0x10 */
        if (fn != noop_fn) {
          for (; cb < ce; cb++) {
            void *c = *cb;
            ((comp_wupd_fn_t)((*(void *const *const *)c)[2]))(c, dt);
          }
        }
      }
    }
  } else {
    uint8_t **lb = *SJ_ABI_PTR(uint8_t **const, em, SJ_WIN_EM_OFF_PAUSED_WUPD_BEGIN);
    uint8_t **le = *SJ_ABI_PTR(uint8_t **const, em, SJ_WIN_EM_OFF_PAUSED_WUPD_END);
    em[SJ_EM_WIN_OFF_SLEEP_ON] = 0;
    for (; lb < le; lb++) {
      uint8_t *list = *lb;
      void **cb = list[SJ_WIN_CPOOL_OFF_IS_SPLIT]
          ? *SJ_ABI_PTR(void **const, list, SJ_WIN_CPOOL_OFF_ACTIVE_BEGIN)
          : *SJ_ABI_PTR(void **const, list, SJ_WIN_CPOOL_OFF_ALL_BEGIN);
      void **ce = list[SJ_WIN_CPOOL_OFF_IS_SPLIT]
          ? *SJ_ABI_PTR(void **const, list, SJ_WIN_CPOOL_OFF_ACTIVE_END)
          : *SJ_ABI_PTR(void **const, list, SJ_WIN_CPOOL_OFF_ALL_END);
      if (cb < ce) {
        void *fn = (*(void *const *const *)(*cb))[5]; /* +0x28 */
        if (fn != noop_fn) {
          for (; cb < ce; cb++) {
            void *c = *cb;
            ((comp_wupd_fn_t)((*(void *const *const *)c)[5]))(c, dt);
          }
        }
      }
    }
    em[SJ_EM_WIN_OFF_SLEEP_ON] = 1;
  }
}

static int sj_srv_install_opt15_em_updates(int *out_upd, int *out_wupd)
{
  static const uint8_t sig_upd[16] = {
    0x40, 0x55, 0x48, 0x83, 0xec, 0x50, 0x48, 0x8b,
    0xe9, 0x4c, 0x8d, 0x05, 0x00, 0x00, 0x00, 0x00
  };
  static const uint8_t mask_upd[16] = {
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00
  };
  static const uint8_t sig_wupd[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c,
    0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x57
  };
  static const uint8_t sig_flush[8] = {
    0x40, 0x56, 0x48, 0x83, 0xec, 0x50, 0x48, 0x8b
  };
  int ok_u = 0, ok_w = 0;

  if (sj_srv_verify_bytes(g_srv_rvas->core.em_flush_pending, sig_flush, 8, "cEM::FlushPending") &&
      sj_srv_install_detour_masked(g_srv_rvas->core.em_update, sig_upd, mask_upd,
                                   sizeof(sig_upd), 9,
                                   (uintptr_t)sj_srv_em_update_fast, NULL,
                                   "cEntityManager::Update")) {
    ok_u = 1;
  }
  if (sj_srv_install_detour(g_srv_rvas->core.em_wallupdate, sig_wupd, sizeof(sig_wupd), 10,
                            (uintptr_t)sj_srv_em_wallupdate_fast, NULL,
                            "cEntityManager::WallUpdate")) {
    ok_w = 1;
  }
  *out_upd = ok_u;
  *out_wupd = ok_w;
  return (ok_u || ok_w);
}

/* =========================================================================
** Opt 16: Fast Scalar & net_string Lua set/set_local (nv-lua-set-fast)
** ========================================================================= */

static int sj_srv_nv_set_dispatch(void *nv_ptr, lua_State *L, int is_local)
{
  typedef int (*nv_vfn_t)(void *, lua_State *);
  uint8_t *nv = (uint8_t *)nv_ptr;
  uintptr_t vtbl_addr = *(const uintptr_t *)nv;
  uintptr_t v_rva = (vtbl_addr >= g_srv_base) ? (vtbl_addr - g_srv_base) : 0;

  if (L->top > L->base) {
    const TValue *tv = L->base;
    if (v_rva == g_srv_rvas->luna[SJ_WIN64_LUNA_NV_FLOAT].vtbl_rva && tvisnum(tv)) {
      if (sj_srv_nv_apply_f32(nv, (float)numV(tv), is_local))
        sj_srv_nv_mark_dirty(nv);
      return 0;
    }
    if ((v_rva == g_srv_rvas->luna[SJ_WIN64_LUNA_NV_BYTE].vtbl_rva || v_rva == g_srv_rvas->luna[SJ_WIN64_LUNA_NV_TINYBYTE].vtbl_rva ||
         v_rva == g_srv_rvas->luna[SJ_WIN64_LUNA_NV_SMALLBYTE].vtbl_rva) && tvisnum(tv)) {
      if (sj_srv_nv_apply_u8(nv, (uint8_t)(int64_t)numV(tv), is_local))
        sj_srv_nv_mark_dirty(nv);
      return 0;
    }
    if (v_rva == g_srv_rvas->luna[SJ_WIN64_LUNA_NV_SHORTINT].vtbl_rva && tvisnum(tv)) {
      if (sj_srv_nv_apply_u16(nv, (uint16_t)(int16_t)(int32_t)numV(tv), is_local))
        sj_srv_nv_mark_dirty(nv);
      return 0;
    }
    if (v_rva == g_srv_rvas->luna[SJ_WIN64_LUNA_NV_USHORTINT].vtbl_rva && tvisnum(tv)) {
      if (sj_srv_nv_apply_u16(nv, (uint16_t)(int64_t)numV(tv), is_local))
        sj_srv_nv_mark_dirty(nv);
      return 0;
    }
    if (v_rva == g_srv_rvas->luna[SJ_WIN64_LUNA_NV_INT].vtbl_rva && tvisnum(tv)) {
      if (sj_srv_nv_apply_u32(nv, (uint32_t)(int32_t)numV(tv), is_local))
        sj_srv_nv_mark_dirty(nv);
      return 0;
    }
    if (v_rva == g_srv_rvas->luna[SJ_WIN64_LUNA_NV_UINT].vtbl_rva && tvisnum(tv)) {
      if (sj_srv_nv_apply_u32(nv, (uint32_t)(int64_t)numV(tv), is_local))
        sj_srv_nv_mark_dirty(nv);
      return 0;
    }
    if (v_rva == g_srv_rvas->luna[SJ_WIN64_LUNA_NV_BOOL].vtbl_rva && tvisbool(tv)) {
      if (sj_srv_nv_apply_u8(nv, tvistrue(tv) ? 1 : 0, is_local))
        sj_srv_nv_mark_dirty(nv);
      return 0;
    }
    if (v_rva == g_srv_rvas->luna[SJ_WIN64_LUNA_NV_HASH].vtbl_rva && (tvisstr(tv) || tvisnum(tv))) {
      uint32_t h;
      if (tvisstr(tv)) {
        const GCstr *s = strV(tv);
        h = sj_srv_string_hash_len(strdata(s), s->len);
      } else {
        h = (uint32_t)(int64_t)numV(tv);
      }
      if (is_local) {
        uint8_t fl = nv[SJ_NETVAR_WIN_OFF_DIRTY_FLAGS];
        SJ_ABI_WR(uint32_t, nv, SJ_NETVAR_WIN_OFF_VAL, h);
        SJ_ABI_WR(void *, nv, SJ_WIN_NETVAR_OFF_HASH_DEBUG_STR, NULL);
        if (fl != 0x0bu)
          nv[SJ_NETVAR_WIN_OFF_DIRTY_FLAGS] = (uint8_t)(fl | 0x0cu);
      } else if (SJ_ABI_RD(uint32_t, nv, SJ_NETVAR_WIN_OFF_VAL) != h) {
        SJ_ABI_WR(uint32_t, nv, SJ_NETVAR_WIN_OFF_VAL, h);
        SJ_ABI_WR(void *, nv, SJ_WIN_NETVAR_OFF_HASH_DEBUG_STR, NULL);
        sj_srv_nv_mark_dirty(nv);
      } else if (nv[SJ_NETVAR_WIN_OFF_DIRTY_FLAGS] & 0x04u) {
        sj_srv_nv_mark_dirty(nv);
      }
      return 0;
    }
    if (v_rva == g_srv_rvas->luna[SJ_WIN64_LUNA_NV_STRING].vtbl_rva && !is_local && tvisstr(tv)) {
      /* Unchanged net_string fast-skip (zero temporary RakString alloc!) */
      const uint8_t *ss = SJ_ABI_RD(const uint8_t *, nv, SJ_NETVAR_WIN_OFF_VAL);
      if (ss && (nv[SJ_NETVAR_WIN_OFF_DIRTY_FLAGS] & 0x04u) == 0u) {
        const char *cur = SJ_ABI_RD(const char *, ss, SJ_WIN_RAKSTR_SHARED_OFF_CSTR);
        const GCstr *s = strV(tv);
        if (cur && strcmp(cur, strdata(s)) == 0)
          return 0;
      }
    }
  }
  /* Fallback to concrete vtable slot (+0x30 set_local, +0x38 set) */
  return ((nv_vfn_t)((*(void *const *const *)nv)[is_local ? 6 : 7]))(nv, L);
}

static int sj_srv_nv_set_local_hook(void *nv, lua_State *L)
{
  return sj_srv_nv_set_dispatch(nv, L, 1);
}

static int sj_srv_nv_set_hook(void *nv, lua_State *L)
{
  return sj_srv_nv_set_dispatch(nv, L, 0);
}

static int sj_srv_install_opt16_nv_fast(void)
{
  static const uint8_t sig_sl[8] = {0x48, 0x8b, 0x01, 0xff, 0x60, 0x30, 0xcc, 0xcc};
  static const uint8_t sig_st[8] = {0x48, 0x8b, 0x01, 0xff, 0x60, 0x38, 0xcc, 0xcc};
  static const uint8_t sig_md[7] = {0xc6, 0x41, 0x08, 0x0b, 0x48, 0x8b, 0x15};
  int ok = 0;

  if (!sj_srv_verify_bytes(g_srv_rvas->nv.mark_dirty, sig_md, sizeof(sig_md), "cNetVar::MarkDirty"))
    return 0;
  if (sj_srv_install_detour(g_srv_rvas->nv.set_local_thunk, sig_sl, sizeof(sig_sl), 6,
                            (uintptr_t)sj_srv_nv_set_local_hook, NULL,
                            "cNetVar::set_local"))
    ok++;
  if (sj_srv_install_detour(g_srv_rvas->nv.set_thunk, sig_st, sizeof(sig_st), 6,
                            (uintptr_t)sj_srv_nv_set_hook, NULL,
                            "cNetVar::set"))
    ok++;
  return (ok == 2);
}

