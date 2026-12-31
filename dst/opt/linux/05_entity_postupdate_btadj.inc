/* =========================================================================
** Opt 4: PostUpdateComponents O(WorldComponents * NewlySpawned) -> O(Active)
** ========================================================================= */

typedef struct SjPtrVec {
  void **begin;
  void **end;
} SjPtrVec;

static inline size_t sj_ptr_hash_idx(uintptr_t ptr, size_t mask)
{
  return sj_common_empu_ptr_hash_idx(ptr, mask);
}

static void sj_postupdate_build_filter(const SjPtrVec *filter,
                                       uintptr_t *stack_buf, size_t stack_cap,
                                       uintptr_t **out_ht, size_t *out_mask,
                                       int *out_heap, int *out_has_null,
                                       void ***out_fbegin, void ***out_fend,
                                       size_t *out_cnt)
{
  sj_common_postupdate_build_filter_vec(filter->begin, filter->end,
                                        stack_buf, stack_cap,
                                        out_ht, out_mask, out_heap,
                                        out_has_null, out_fbegin, out_fend,
                                        out_cnt);
}

/* Opt 38: Headless PostUpdateComponents O(1) noop-pool skip + empty SoundEmitter fast-path */
static int g_opt_empu_headless = 0;
typedef void (*sound_pu_fn_t)(void *comp);
static sound_pu_fn_t g_orig_sound_post_update = NULL;

SJ_OPT_API int sj_postupdate_pool_is_noop(void *const *begin, void *const *end,
                                          void *noop_fn)
{
  return sj_common_empu_postupdate_pool_is_noop(begin, end, noop_fn);
}

SJ_OPT_API int sj_sound_emitter_is_empty(const uint8_t *comp)
{
  if (!comp)
    return 1;
  if (SJ_ABI_RD(uintptr_t, comp, SJ_LA_SOUND_OFF_KILLQ_BEGIN) !=
      SJ_ABI_RD(uintptr_t, comp, SJ_LA_SOUND_OFF_KILLQ_END))
    return 0; /* mKillQueue non-empty */
  if (SJ_ABI_RD(uint8_t, comp, SJ_SOUND_OFF_ENABLED) == 0u)
    return 1; /* emitter disabled */
  if (SJ_ABI_RD(uintptr_t, comp, SJ_SOUND_OFF_EVENTS_BEGIN) !=
      SJ_ABI_RD(uintptr_t, comp, SJ_SOUND_OFF_EVENTS_END))
    return 0; /* mActiveEvents non-empty */
  if (SJ_ABI_CPTR(SjGccRbTreeHeader, comp, SJ_LA_SOUND_OFF_NAMED_TREE)->node_count != 0u)
    return 0; /* mNamedSounds non-empty */
  return 1;
}

static inline SjGccRbNode *sj_rb_base_next(SjGccRbNode *x)
{
  SjGccRbNode *r = x->right;
  if (r != NULL) {
    x = r;
    while (x->left != NULL)
      x = x->left;
    return x;
  }
  {
    SjGccRbNode *y = x->parent;
    while (x == y->right) {
      x = y;
      y = y->parent;
    }
    if (x->right != y)
      x = y;
    return x;
  }
}

static void sj_sound_post_update_headless(void *comp_ptr)
{
  typedef void (*op_del_fn)(void *p);
  typedef int (*fmod_getstate_fn)(void *ev, uint32_t *state);
  typedef int (*fmod_release_fn)(void *ev, uint8_t free_data, uint8_t wait);
  uint8_t *c = (uint8_t *)comp_ptr;
  SjGccSsoStr *kq_beg, *kq_end;
  void **it, **end;
  SjGccRbTreeHeader *ntree;

  if (sj_sound_emitter_is_empty(c))
    return;

  /* 1. Clear mKillQueue (std::vector<std::string> stride sizeof(SjGccSsoStr) == 0x20). */
  kq_beg = (*SJ_ABI_PTR(SjGccSsoStr *, c, SJ_LA_SOUND_OFF_KILLQ_BEGIN));
  kq_end = (*SJ_ABI_PTR(SjGccSsoStr *, c, SJ_LA_SOUND_OFF_KILLQ_END));
  if (kq_beg != kq_end) {
    op_del_fn op_del = (op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE);
    SjGccSsoStr *s;
    for (s = kq_beg; s != kq_end; s++) {
      if (s->data != s->u.local_buf)
        op_del(s->data);
    }
    SJ_ABI_WR(SjGccSsoStr *, c, SJ_LA_SOUND_OFF_KILLQ_END, kq_beg);
  }

  if (SJ_ABI_RD(uint8_t, c, SJ_SOUND_OFF_ENABLED) == 0u)
    return;

  /* 2. mActiveEvents: preserve getState + release + erase;
        skip headless FMOD::Event::set3DAttributes@plt (0x40140). */
  it = (*SJ_ABI_PTR(void **, c, SJ_SOUND_OFF_EVENTS_BEGIN));
  end = (*SJ_ABI_PTR(void **, c, SJ_SOUND_OFF_EVENTS_END));
  if (it != end) {
    fmod_getstate_fn get_state = (fmod_getstate_fn)(g_opt_pie + DST_OFF_FMOD_EV_GETSTATE_PLT);
    fmod_release_fn rel_ev = (fmod_release_fn)(g_opt_pie + DST_OFF_FMOD_EV_RELEASE_PLT);
    while (it != end) {
      uint32_t st = 0;
      int rc = get_state(*it, &st);
      if (rc != 0 || (st & 0x10u) == 0) {
        rel_ev(*it, 0, 1);
        end = (*SJ_ABI_PTR(void **, c, SJ_SOUND_OFF_EVENTS_END));
        if (it + 1 != end)
          memmove(it, it + 1, (size_t)((uint8_t *)end - (uint8_t *)(it + 1)));
        end--;
        SJ_ABI_WR(void **, c, SJ_SOUND_OFF_EVENTS_END, end);
      } else {
        it++;
        end = (*SJ_ABI_PTR(void **, c, SJ_SOUND_OFF_EVENTS_END));
      }
    }
  }

  /* 3. mNamedSounds RB-tree: if all playing (rc == 0 && (st & 0x08)), skip
        set3DAttributes; if any stopped, delegate cleanup to stock 0xeee60. */
  ntree = SJ_ABI_PTR(SjGccRbTreeHeader, c, SJ_LA_SOUND_OFF_NAMED_TREE);
  if (ntree->node_count != 0u) {
    fmod_getstate_fn get_state = (fmod_getstate_fn)(g_opt_pie + DST_OFF_FMOD_EV_GETSTATE_PLT);
    SjGccRbNode *hdr = &ntree->header;
    SjGccRbNode *node = ntree->header.left;
    size_t limit = ntree->node_count;
    size_t visited = 0;
    while (node && node != hdr && visited < limit) {
      uint32_t st = 0;
      void *ev = (*SJ_ABI_PTR(void *, node, SJ_LA_SOUND_NODE_OFF_EVENT));
      int rc = get_state(ev, &st);
      if (rc != 0 || (st & 0x08u) == 0) {
        if (g_orig_sound_post_update)
          g_orig_sound_post_update(comp_ptr);
        return;
      }
      node = sj_rb_base_next(node);
      visited++;
    }
  }
}

static inline int sj_postupdate_filter_match(uintptr_t ent,
                                             void *const *fbegin,
                                             void *const *fend,
                                             size_t fcnt,
                                             const uintptr_t *ht,
                                             size_t ht_mask,
                                             int has_null)
{
  return sj_common_empu_pu_filter_match(ent, fbegin, fend, fcnt, ht, ht_mask, has_null);
}

static void sj_post_update_components(void *mgr, const SjPtrVec *filter)
{
  typedef void (*post_update_fn)(void *comp);
  uint8_t *m = (uint8_t *)mgr;
  void *noop_fn = (void *)(g_opt_pie + DST_OFF_COMP_NOOP_PU);
  void *sound_pu_fn = (void *)(g_opt_pie + DST_OFF_SOUND_POSTUPDATE);
  void *follower_pu_fn = (void *)(g_opt_pie + DST_OFF_FOLLOWER_POSTUPDATE);
  void **pool_it;

  SJ_ABI_WR(uint8_t, m, SJ_EM_OFF_SLEEP_ON, 0u);

  pool_it = (*SJ_ABI_PTR(void **, m, SJ_EM_OFF_POST_UPDATE_LISTS_BEGIN));
  if (pool_it == (*SJ_ABI_PTR(void **, m, SJ_EM_OFF_POST_UPDATE_LISTS_END))) {
    SJ_ABI_WR(uint8_t, m, SJ_EM_OFF_SLEEP_ON, 1u);
    return;
  }

  uintptr_t stack_ht[4096];
  uintptr_t *ht = NULL;
  size_t ht_mask = 0;
  int ht_heap = 0;
  int has_null = 0;
  void **fbegin = NULL;
  void **fend = NULL;
  size_t fcnt = 0;

  if (filter) {
    fbegin = filter->begin;
    fend = filter->end;
    fcnt = (fbegin && fend > fbegin) ? (size_t)(fend - fbegin) : 0u;
    if (fcnt == 0u) {
      SJ_ABI_WR(uint8_t, m, SJ_EM_OFF_SLEEP_ON, 1u);
      return;
    }
    /* Opt 75B-2: O(K) entity-driven PostUpdateComponents when filter is small
       relative to world SoundEmitter/Follower pool counts (zero hash-table build,
       zero full-pool scans!). */
    if (g_opt_opt75b_r34 && g_opt_empu_headless) {
      void **p_it = (*SJ_ABI_PTR(void **, m, SJ_EM_OFF_POST_UPDATE_LISTS_BEGIN));
      void **p_end = (*SJ_ABI_PTR(void **, m, SJ_EM_OFF_POST_UPDATE_LISTS_END));
      int only_sf = 1;
      int n_active = 0;
      int sound_order = 0, follower_order = 0;
      int sound_awake_only = 0, follower_awake_only = 0;
      size_t total_pool_ents = 0u;
      for (; p_it != p_end; p_it++) {
        uint8_t *pool = (uint8_t *)(*p_it);
        uint8_t awake_only = SJ_ABI_RD(uint8_t, pool, SJ_LA_COMPLIST_OFF_AWAKE_ONLY);
        void **it = (awake_only != 0u)
            ? (*SJ_ABI_PTR(void **, pool, SJ_LA_COMPLIST_OFF_AWAKE_BEGIN))
            : (*SJ_ABI_PTR(void **, pool, SJ_LA_COMPLIST_OFF_ALL_BEGIN));
        void **end = (awake_only != 0u)
            ? (*SJ_ABI_PTR(void **, pool, SJ_LA_COMPLIST_OFF_AWAKE_END))
            : (*SJ_ABI_PTR(void **, pool, SJ_LA_COMPLIST_OFF_ALL_END));
        if (it == end)
          continue;
        if (sj_postupdate_pool_is_noop(it, end, noop_fn))
          continue;
        if (*it) {
          void *fn0 = (*(void *const *const *)(*it))[SJ_LA_COMP_VTBL_OFF_POST_UPDATE / sizeof(void *)];
          if (fn0 == sound_pu_fn && sound_order == 0) {
            sound_order = ++n_active;
            sound_awake_only = (awake_only != 0u) ? 1 : 0;
            total_pool_ents += (size_t)(end - it);
            continue;
          }
          if (fn0 == follower_pu_fn && follower_order == 0) {
            follower_order = ++n_active;
            follower_awake_only = (awake_only != 0u) ? 1 : 0;
            total_pool_ents += (size_t)(end - it);
            continue;
          }
        }
        only_sf = 0;
        break;
      }
      if (only_sf && n_active == 0) {
        if (g_opt_profile_cpp && g_prof_empu.active) {
          g_prof_empu.pu_calls++;
          g_prof_empu.pu_filter_cnt += (uint32_t)fcnt;
        }
        SJ_ABI_WR(uint8_t, m, SJ_EM_OFF_SLEEP_ON, 1u);
        return;
      }
      if (sj_postupdate_should_use_ent_driven_r34(fcnt, total_pool_ents,
                                                  only_sf, n_active)) {
        uint8_t *sound_buf[256];
        uint8_t *follower_buf[256];
        uint32_t n_sound = 0u, n_follower = 0u;
        int overflow = 0;
        size_t fi;
        for (fi = 0u; fi < fcnt; fi++) {
          uint8_t *ent = (uint8_t *)fbegin[fi];
          void **cb, **ce;
          if (!ent || SJ_ABI_RD(uint32_t, ent, SJ_ENT_OFF_GUID) == 0xffffffffu) continue;
          cb = (*SJ_ABI_PTR(void **, ent, SJ_ENT_OFF_COMPS_BEGIN));
          ce = (*SJ_ABI_PTR(void **, ent, SJ_ENT_OFF_COMPS_END));
          for (; cb < ce; cb++) {
            uint8_t *comp = (uint8_t *)(*cb);
            void *fn;
            if (!comp) continue;
            fn = (*(void *const *const *)comp)[SJ_LA_COMP_VTBL_OFF_POST_UPDATE / sizeof(void *)];
            if (fn == noop_fn)
              continue;
            if (fn == sound_pu_fn && sound_order != 0) {
              if ((!sound_awake_only || SJ_ABI_RD(uint8_t, comp, SJ_LA_COMP_OFF_AWAKE) != 0u) &&
                  !sj_sound_emitter_is_empty(comp)) {
                uint32_t j;
                int dup = 0;
                for (j = 0u; j < n_sound; j++) {
                  if (sound_buf[j] == comp) { dup = 1; break; }
                }
                if (!dup) {
                  if (n_sound >= 256u) { overflow = 1; break; }
                  sound_buf[n_sound++] = comp;
                }
              }
            } else if (fn == follower_pu_fn && follower_order != 0) {
              if ((!follower_awake_only || SJ_ABI_RD(uint8_t, comp, SJ_LA_COMP_OFF_AWAKE) != 0u) &&
                  (*SJ_ABI_PTR(void *, comp, SJ_FOLLOWER_OFF_OWNER_TRANSFORM)) != NULL) {
                uint32_t j;
                int dup = 0;
                for (j = 0u; j < n_follower; j++) {
                  if (follower_buf[j] == comp) { dup = 1; break; }
                }
                if (!dup) {
                  if (n_follower >= 256u) { overflow = 1; break; }
                  follower_buf[n_follower++] = comp;
                }
              }
            }
          }
          if (overflow) break;
        }
        if (!overflow) {
          uint64_t pu_t0 = __builtin_expect(g_opt_profile_cpp && g_prof_empu.active, 0)
              ? sj_prof_now_ns() : 0;
          int pass;
          if (g_opt_profile_cpp && g_prof_empu.active) {
            g_prof_empu.pu_calls++;
            g_prof_empu.pu_filter_cnt += (uint32_t)fcnt;
          }
          for (pass = 1; pass <= n_active; pass++) {
            uint32_t j;
            if (pass == sound_order) {
              for (j = 0u; j < n_sound; j++)
                sj_sound_post_update_headless(sound_buf[j]);
            } else if (pass == follower_order) {
              for (j = 0u; j < n_follower; j++)
                ((post_update_fn)follower_pu_fn)(follower_buf[j]);
            }
          }
          if (__builtin_expect(pu_t0 != 0, 0))
            g_prof_empu.ns_pu_comps += sj_prof_now_ns() - pu_t0;
          SJ_ABI_WR(uint8_t, m, SJ_EM_OFF_SLEEP_ON, 1u);
          return;
        }
      }
    }
    sj_postupdate_build_filter(filter, stack_ht, 4096,
                               &ht, &ht_mask, &ht_heap, &has_null,
                               &fbegin, &fend, &fcnt);
    if (fcnt == 0) {
      SJ_ABI_WR(uint8_t, m, SJ_EM_OFF_SLEEP_ON, 1u);
      return;
    }
  }

  if (g_opt_profile_cpp && g_prof_empu.active) {
    g_prof_empu.pu_calls++;
    g_prof_empu.pu_filter_cnt += (uint32_t)fcnt;
  }
  {
  uint64_t pu_t0 = __builtin_expect(g_opt_profile_cpp && g_prof_empu.active, 0) ? sj_prof_now_ns() : 0;
  for (; pool_it != (*SJ_ABI_PTR(void **, m, SJ_EM_OFF_POST_UPDATE_LISTS_END)); pool_it++) {
    uint8_t *pool = (uint8_t *)(*pool_it);
    void **it, **end;
    uint64_t pool_t0 = __builtin_expect(g_opt_profile_cpp && g_prof_empu.active, 0) ? sj_prof_now_ns() : 0;
    if (SJ_ABI_RD(uint8_t, pool, SJ_LA_COMPLIST_OFF_AWAKE_ONLY) != 0u) {
      it = (*SJ_ABI_PTR(void **, pool, SJ_LA_COMPLIST_OFF_AWAKE_BEGIN));
      end = (*SJ_ABI_PTR(void **, pool, SJ_LA_COMPLIST_OFF_AWAKE_END));
    } else {
      it = (*SJ_ABI_PTR(void **, pool, SJ_LA_COMPLIST_OFF_ALL_BEGIN));
      end = (*SJ_ABI_PTR(void **, pool, SJ_LA_COMPLIST_OFF_ALL_END));
    }
    if (it == end)
      continue;

    /* Opt 38A: Every cComponentList pool holds components of a single concrete
       component_type_id ([pool+0x00]). Skip entire noop pools in O(1). */
    if (g_opt_empu_headless && sj_postupdate_pool_is_noop(it, end, noop_fn))
      continue;

    /* Opt 38B: Fast tight-loop specializations for SoundEmitter & Follower pools:
       skip empty SoundEmitters and unattached Followers BEFORE filter lookup. */
    if (g_opt_empu_headless && *it) {
      void *fn0 = (*(void *const *const *)(*it))[SJ_LA_COMP_VTBL_OFF_POST_UPDATE / sizeof(void *)];
      if (fn0 == sound_pu_fn) {
        for (; it != end; it++) {
          uint8_t *comp = (uint8_t *)(*it);
          if (sj_sound_emitter_is_empty(comp))
            continue;
          if (filter && !sj_postupdate_filter_match(
                            SJ_ABI_RD(uintptr_t, comp, SJ_LA_COMP_OFF_OWNER_ENT),
                            fbegin, fend, fcnt, ht, ht_mask, has_null))
            continue;
          sj_sound_post_update_headless(comp);
          if (filter && (filter->begin != fbegin || filter->end != fend)) {
            sj_postupdate_build_filter(filter, stack_ht, 4096,
                                       &ht, &ht_mask, &ht_heap, &has_null,
                                       &fbegin, &fend, &fcnt);
            if (fcnt == 0) break;
          }
        }
        if (__builtin_expect(pool_t0 != 0, 0)) {
          uint64_t pd = sj_prof_now_ns() - pool_t0;
          uint32_t ptid = *(const uint32_t *)pool;
          if (pd > g_prof_empu.pu_top_ns[0]) {
            g_prof_empu.pu_top_ns[1] = g_prof_empu.pu_top_ns[0];
            g_prof_empu.pu_top_tid[1] = g_prof_empu.pu_top_tid[0];
            g_prof_empu.pu_top_ns[0] = pd;
            g_prof_empu.pu_top_tid[0] = ptid;
          } else if (pd > g_prof_empu.pu_top_ns[1]) {
            g_prof_empu.pu_top_ns[1] = pd;
            g_prof_empu.pu_top_tid[1] = ptid;
          }
        }
        continue;
      }
      if (fn0 == follower_pu_fn) {
        for (; it != end; it++) {
          uint8_t *comp = (uint8_t *)(*it);
          if ((*SJ_ABI_PTR(void *, comp, SJ_FOLLOWER_OFF_OWNER_TRANSFORM)) == NULL)
            continue;
          if (filter && !sj_postupdate_filter_match(
                            SJ_ABI_RD(uintptr_t, comp, SJ_LA_COMP_OFF_OWNER_ENT),
                            fbegin, fend, fcnt, ht, ht_mask, has_null))
            continue;
          ((post_update_fn)follower_pu_fn)(comp);
          if (filter && (filter->begin != fbegin || filter->end != fend)) {
            sj_postupdate_build_filter(filter, stack_ht, 4096,
                                       &ht, &ht_mask, &ht_heap, &has_null,
                                       &fbegin, &fend, &fcnt);
            if (fcnt == 0) break;
          }
        }
        if (__builtin_expect(pool_t0 != 0, 0)) {
          uint64_t pd = sj_prof_now_ns() - pool_t0;
          uint32_t ptid = *(const uint32_t *)pool;
          if (pd > g_prof_empu.pu_top_ns[0]) {
            g_prof_empu.pu_top_ns[1] = g_prof_empu.pu_top_ns[0];
            g_prof_empu.pu_top_tid[1] = g_prof_empu.pu_top_tid[0];
            g_prof_empu.pu_top_ns[0] = pd;
            g_prof_empu.pu_top_tid[0] = ptid;
          } else if (pd > g_prof_empu.pu_top_ns[1]) {
            g_prof_empu.pu_top_ns[1] = pd;
            g_prof_empu.pu_top_tid[1] = ptid;
          }
        }
        continue;
      }
    }

    for (; it != end; it++) {
      uint8_t *comp = (uint8_t *)(*it);
      void *const *vtbl = *(void *const *const *)comp;
      void *fn = vtbl[SJ_LA_COMP_VTBL_OFF_POST_UPDATE / sizeof(void *)];

      /* Check noop Component::PostUpdate FIRST: skips 80%+ of components
         without touching the filter hash table at all. */
      if (fn == noop_fn) continue;

      if (filter && !sj_postupdate_filter_match(
                        SJ_ABI_RD(uintptr_t, comp, SJ_LA_COMP_OFF_OWNER_ENT),
                        fbegin, fend, fcnt, ht, ht_mask, has_null))
        continue;

      ((post_update_fn)fn)(comp);

      /* Guard against hypothetical filter vector mutation inside PostUpdate. */
      if (filter && (filter->begin != fbegin || filter->end != fend)) {
        sj_postupdate_build_filter(filter, stack_ht, 4096,
                                   &ht, &ht_mask, &ht_heap, &has_null,
                                   &fbegin, &fend, &fcnt);
        if (fcnt == 0) break;
      }
    }
    if (__builtin_expect(pool_t0 != 0, 0)) {
      uint64_t pd = sj_prof_now_ns() - pool_t0;
      uint32_t ptid = *(const uint32_t *)pool;
      if (pd > g_prof_empu.pu_top_ns[0]) {
        g_prof_empu.pu_top_ns[1] = g_prof_empu.pu_top_ns[0];
        g_prof_empu.pu_top_tid[1] = g_prof_empu.pu_top_tid[0];
        g_prof_empu.pu_top_ns[0] = pd;
        g_prof_empu.pu_top_tid[0] = ptid;
      } else if (pd > g_prof_empu.pu_top_ns[1]) {
        g_prof_empu.pu_top_ns[1] = pd;
        g_prof_empu.pu_top_tid[1] = ptid;
      }
    }
  }
  if (__builtin_expect(pu_t0 != 0, 0))
    g_prof_empu.ns_pu_comps += sj_prof_now_ns() - pu_t0;
  }

  if (ht_heap) free(ht);
  SJ_ABI_WR(uint8_t, m, SJ_EM_OFF_SLEEP_ON, 1u);
}

static int install_opt_postupdate(void)
{
  static const uint8_t p_pu[] = { SJ_LIN_SIG_POSTUPDATE };
  static const uint8_t p_noop[] = { SJ_LIN_SIG_COMP_NOOP_PU };
  if (!opt_verify_bytes(DST_OFF_COMP_NOOP_PU, p_noop, sizeof(p_noop), "comp_noop_postupdate"))
    return 0;
  return opt_install_dropin(DST_OFF_POSTUPDATE, p_pu, sizeof(p_pu),
                            (void *)sj_post_update_components, "postupdate_components");
}

static int install_opt_empu_headless(int ok_pu)
{
  /* 0xeee60: endbr64; push r15 (2B); push r14 (2B); push r13 (2B) -> 6B stolen */
  static const uint8_t p_snd_pu[] = { SJ_LIN_SIG_SOUND_POSTUPDATE };
  static const uint8_t p_foll_pu[] = { SJ_LIN_SIG_FOLLOWER_POSTUPDATE };
  static const uint8_t p_getst[11] = { SJ_LIN_SIG_FMOD_GETSTATE_PLT };
  static const uint8_t p_rel[11] = { SJ_LIN_SIG_FMOD_RELEASE_PLT };
  void *o_snd = NULL;

  if (!opt_verify_bytes(DST_OFF_FOLLOWER_POSTUPDATE, p_foll_pu, sizeof(p_foll_pu), "follower_pu") ||
      !opt_verify_bytes(DST_OFF_FMOD_EV_GETSTATE_PLT, p_getst, sizeof(p_getst), "fmod_getstate") ||
      !opt_verify_bytes(DST_OFF_FMOD_EV_RELEASE_PLT, p_rel, sizeof(p_rel), "fmod_release"))
    return 0;

  if (opt_install_callorig(DST_OFF_SOUND_POSTUPDATE, p_snd_pu, SJ_LIN_STOLEN_SOUND_POSTUPDATE,
                           (void *)sj_sound_post_update_headless, &o_snd,
                           "sound_postupdate_headless")) {
    g_orig_sound_post_update = (sound_pu_fn_t)o_snd;
    g_opt_empu_headless = ok_pu ? 1 : 0;
    return 1;
  }
  return 0;
}

/* =========================================================================
** Opt 5: Bullet btHashedOverlappingPairCache O(degree) Adjacency Index
**        + btDbvtBroadphase::m_deferedcollide = 1
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef struct SjBtPairLinks {
  void *p0;
  void *p1;
  int32_t prev0;
  int32_t next0;
  int32_t prev1;
  int32_t next1;
} SjBtPairLinks;

typedef struct SjBtProxySlot {
  uintptr_t key;  /* 0 = empty, 1 = tombstone, else proxy pointer */
  int32_t head;
  int32_t pad;
} SjBtProxySlot;

typedef struct SjBtAdjIndex {
  void *cache;
  SjBtPairLinks *links;
  int32_t links_cap;
  int32_t tracked_count;
  SjBtProxySlot *pmap;
  uint32_t pmap_cap;
  uint32_t pmap_size;
  uint32_t pmap_used;
} SjBtAdjIndex;
#endif

typedef struct BtBroadphasePair {
  void *pProxy0;
  void *pProxy1;
  void *algorithm;
  void *internalInfo1;
} BtBroadphasePair;

static inline uint32_t sj_bt_pmap_hash(uintptr_t key, uint32_t mask)
{
  uint64_t h = (uint64_t)key * 11400714819323198485ULL;
  h ^= h >> 32;
  return (uint32_t)h & mask;
}

static void sj_bt_pmap_rehash(SjBtAdjIndex *adj, uint32_t min_cap)
{
  uint32_t cap = 64;
  while (cap < min_cap) cap <<= 1;

  SjBtProxySlot *n = (SjBtProxySlot *)calloc(cap, sizeof(SjBtProxySlot));
  if (!n) return;

  uint32_t mask = cap - 1;
  if (adj->pmap) {
    uint32_t i;
    for (i = 0; i < adj->pmap_cap; i++) {
      uintptr_t k = adj->pmap[i].key;
      if (k > 1u) {
        uint32_t idx = sj_bt_pmap_hash(k, mask);
        while (n[idx].key != 0) idx = (idx + 1) & mask;
        n[idx].key = k;
        n[idx].head = adj->pmap[i].head;
      }
    }
    free(adj->pmap);
  }
  adj->pmap = n;
  adj->pmap_cap = cap;
  adj->pmap_used = adj->pmap_size;
}

SJ_OPT_API int32_t sj_bt_adj_head(const SjBtAdjIndex *adj, void *proxy)
{
  uintptr_t k = (uintptr_t)proxy;
  uint32_t mask, idx;
  if (!adj->pmap || adj->pmap_size == 0 || k <= 1u) return -1;
  mask = adj->pmap_cap - 1;
  idx = sj_bt_pmap_hash(k, mask);
  for (;;) {
    uintptr_t slot_k = adj->pmap[idx].key;
    if (slot_k == k) return adj->pmap[idx].head;
    if (slot_k == 0) return -1;
    idx = (idx + 1) & mask;
  }
}

SJ_OPT_API int32_t sj_bt_adj_next(const SjBtAdjIndex *adj, int32_t idx,
                                  void *proxy)
{
  const SjBtPairLinks *ln = &adj->links[idx];
  return (ln->p0 == proxy) ? ln->next0 : ln->next1;
}

static void sj_bt_pmap_set(SjBtAdjIndex *adj, void *proxy, int32_t head)
{
  uintptr_t k = (uintptr_t)proxy;
  uint32_t mask, idx;
  SjBtProxySlot *first_tomb = NULL;

  if (k <= 1u) return;
  if (!adj->pmap || (adj->pmap_used + 1u) * 10u >= adj->pmap_cap * 7u) {
    uint32_t want = adj->pmap_size * 2u + 64u;
    sj_bt_pmap_rehash(adj, want);
    if (!adj->pmap) return;
  }

  mask = adj->pmap_cap - 1;
  idx = sj_bt_pmap_hash(k, mask);
  for (;;) {
    SjBtProxySlot *slot = &adj->pmap[idx];
    if (slot->key == k) {
      slot->head = head;
      return;
    }
    if (slot->key == 1u) {
      if (!first_tomb) first_tomb = slot;
    } else if (slot->key == 0) {
      if (first_tomb) {
        first_tomb->key = k;
        first_tomb->head = head;
        adj->pmap_size++;
      } else {
        slot->key = k;
        slot->head = head;
        adj->pmap_size++;
        adj->pmap_used++;
      }
      return;
    }
    idx = (idx + 1) & mask;
  }
}

static void sj_bt_pmap_del(SjBtAdjIndex *adj, void *proxy)
{
  uintptr_t k = (uintptr_t)proxy;
  uint32_t mask, idx;
  if (!adj->pmap || adj->pmap_size == 0 || k <= 1u) return;
  mask = adj->pmap_cap - 1;
  idx = sj_bt_pmap_hash(k, mask);
  for (;;) {
    SjBtProxySlot *slot = &adj->pmap[idx];
    if (slot->key == k) {
      slot->key = 1u;
      slot->head = -1;
      adj->pmap_size--;
      return;
    }
    if (slot->key == 0) return;
    idx = (idx + 1) & mask;
  }
}

SJ_OPT_API void sj_bt_adj_init(SjBtAdjIndex *adj, void *cache)
{
  memset(adj, 0, sizeof(*adj));
  adj->cache = cache;
}

SJ_OPT_API void sj_bt_adj_free(SjBtAdjIndex *adj)
{
  free(adj->links);
  free(adj->pmap);
  memset(adj, 0, sizeof(*adj));
}

static void sj_bt_adj_ensure_cap(SjBtAdjIndex *adj, int32_t need)
{
  if (need <= adj->links_cap) return;
  int32_t cap = adj->links_cap ? adj->links_cap : 256;
  while (cap < need) cap *= 2;
  SjBtPairLinks *nl = (SjBtPairLinks *)realloc(
      adj->links, (size_t)cap * sizeof(SjBtPairLinks));
  if (!nl) return;
  adj->links = nl;
  adj->links_cap = cap;
}

static inline void sj_bt_set_prev(SjBtAdjIndex *adj, int32_t node, void *p,
                                  int32_t val)
{
  if (adj->links[node].p0 == p) adj->links[node].prev0 = val;
  else adj->links[node].prev1 = val;
}

static inline void sj_bt_set_next(SjBtAdjIndex *adj, int32_t node, void *p,
                                  int32_t val)
{
  if (adj->links[node].p0 == p) adj->links[node].next0 = val;
  else adj->links[node].next1 = val;
}

static void sj_bt_link_side(SjBtAdjIndex *adj, int32_t idx, void *p, int side)
{
  int32_t old_head = sj_bt_adj_head(adj, p);
  if (side == 0) {
    adj->links[idx].prev0 = -1;
    adj->links[idx].next0 = old_head;
  } else {
    adj->links[idx].prev1 = -1;
    adj->links[idx].next1 = old_head;
  }
  if (old_head != -1)
    sj_bt_set_prev(adj, old_head, p, idx);
  sj_bt_pmap_set(adj, p, idx);
}

static void sj_bt_unlink_side(SjBtAdjIndex *adj, int32_t idx, void *p, int side)
{
  int32_t prev = (side == 0) ? adj->links[idx].prev0 : adj->links[idx].prev1;
  int32_t next = (side == 0) ? adj->links[idx].next0 : adj->links[idx].next1;
  if (prev != -1) {
    sj_bt_set_next(adj, prev, p, next);
  } else {
    if (next != -1) sj_bt_pmap_set(adj, p, next);
    else sj_bt_pmap_del(adj, p);
  }
  if (next != -1)
    sj_bt_set_prev(adj, next, p, prev);
}

SJ_OPT_API void sj_bt_adj_on_add(SjBtAdjIndex *adj, int32_t idx,
                                 void *p0, void *p1)
{
  sj_bt_adj_ensure_cap(adj, idx + 1);
  if (idx >= adj->links_cap) return;
  adj->links[idx].p0 = p0;
  adj->links[idx].p1 = p1;
  adj->links[idx].prev0 = -1;
  adj->links[idx].next0 = -1;
  adj->links[idx].prev1 = -1;
  adj->links[idx].next1 = -1;
  sj_bt_link_side(adj, idx, p0, 0);
  if (p1 != p0)
    sj_bt_link_side(adj, idx, p1, 1);
  adj->tracked_count = idx + 1;
}

SJ_OPT_API void sj_bt_adj_on_remove(SjBtAdjIndex *adj, int32_t idx,
                                    int32_t last_idx)
{
  void *p0 = adj->links[idx].p0;
  void *p1 = adj->links[idx].p1;

  /* Step 1: unlink removed slot idx from both proxies' lists. */
  sj_bt_unlink_side(adj, idx, p0, 0);
  if (p1 != p0)
    sj_bt_unlink_side(adj, idx, p1, 1);

  /* Step 2: Bullet swap-with-last relocated last_idx -> idx. */
  if (idx != last_idx) {
    SjBtPairLinks moved = adj->links[last_idx];
    adj->links[idx] = moved;

    if (moved.prev0 != -1) sj_bt_set_next(adj, moved.prev0, moved.p0, idx);
    else sj_bt_pmap_set(adj, moved.p0, idx);
    if (moved.next0 != -1) sj_bt_set_prev(adj, moved.next0, moved.p0, idx);

    if (moved.p1 != moved.p0) {
      if (moved.prev1 != -1) sj_bt_set_next(adj, moved.prev1, moved.p1, idx);
      else sj_bt_pmap_set(adj, moved.p1, idx);
      if (moved.next1 != -1) sj_bt_set_prev(adj, moved.next1, moved.p1, idx);
    }
  }

  adj->tracked_count = last_idx;
}

/* Registry of live btHashedOverlappingPairCache instances (DST typically has 1-2). */
#define SJ_BT_MAX_CACHES 8
static SjBtAdjIndex g_bt_adjs[SJ_BT_MAX_CACHES];
static int32_t      g_bt_adj_tombstones[SJ_BT_MAX_CACHES];
static int32_t      g_bt_adj_flush_rem[SJ_BT_MAX_CACHES];
static int          g_bt_any_tombstones = 0;

typedef void (*bt_dtor_fn)(void *self);
typedef BtBroadphasePair *(*bt_add_pair_fn)(void *self, void *p0, void *p1);
typedef void *(*bt_rem_pair_fn)(void *self, void *p0, void *p1, void *disp);
typedef void (*bt_rem_proxy_fn)(void *self, void *proxy, void *disp);
typedef void (*bt_clean_proxy_fn)(void *self, void *proxy, void *disp);
typedef BtBroadphasePair *(*bt_find_pair_fn)(void *self, void *p0, void *p1);
typedef void (*bt_clean_pair_fn)(void *self, BtBroadphasePair *pair, void *disp);

static bt_dtor_fn        g_orig_bt_dtor        = NULL;
static bt_dtor_fn        g_orig_bt_del_dtor    = NULL;
static bt_add_pair_fn    g_orig_bt_add_pair    = NULL;
static bt_rem_pair_fn    g_orig_bt_rem_pair    = NULL;
static bt_rem_proxy_fn   g_orig_bt_rem_proxy   = NULL;
static bt_clean_proxy_fn g_orig_bt_clean_proxy = NULL;

static void sj_bt_adj_rebuild(SjBtAdjIndex *adj, void *cache)
{
  int32_t sz = SJ_ABI_RD(int32_t, cache, SJ_LA_BT_PC_OFF_COUNT);
  const BtBroadphasePair *pairs = (*SJ_ABI_PTR(const BtBroadphasePair *, cache, SJ_LA_BT_PC_OFF_DATA));
  int32_t i;

  if (adj->pmap) {
    memset(adj->pmap, 0, adj->pmap_cap * sizeof(SjBtProxySlot));
    adj->pmap_size = 0;
    adj->pmap_used = 0;
  }
  adj->tracked_count = 0;
  if (sz > 0) sj_bt_adj_ensure_cap(adj, sz);
  for (i = 0; i < sz; i++) {
    sj_bt_adj_on_add(adj, i, pairs[i].pProxy0, pairs[i].pProxy1);
  }
}

static SjBtAdjIndex *sj_bt_get_adj_slot(void *cache, int create, int *out_slot)
{
  int i, free_slot = -1;
  for (i = 0; i < SJ_BT_MAX_CACHES; i++) {
    if (g_bt_adjs[i].cache == cache) {
      if (out_slot) *out_slot = i;
      return &g_bt_adjs[i];
    }
    if (g_bt_adjs[i].cache == NULL && free_slot < 0) free_slot = i;
  }
  if (!create || free_slot < 0) {
    if (out_slot) *out_slot = -1;
    return NULL;
  }
  sj_bt_adj_init(&g_bt_adjs[free_slot], cache);
  g_bt_adj_tombstones[free_slot] = 0;
  g_bt_adj_flush_rem[free_slot] = 0;
  if (out_slot) *out_slot = free_slot;
  return &g_bt_adjs[free_slot];
}

static SjBtAdjIndex *sj_bt_get_adj(void *cache, int create)
{
  return sj_bt_get_adj_slot(cache, create, NULL);
}

static inline int sj_bt_can_bulk_tombstone(const void *cache)
{
  if (!cache || !g_opt_pie)
    return 0;
  if (*(void *const *)cache != (void *)(g_opt_pie + DST_OFF_BT_PAIRCACHE_VTBL))
    return 0;
  return sj_common_bt_paircache_tables_ready(cache);
}

static void sj_bt_flush_slot_tombstones(int slot)
{
  void *cache;
  int i, any = 0;
  if (slot < 0 || slot >= SJ_BT_MAX_CACHES)
    return;
  cache = g_bt_adjs[slot].cache;
  if (cache && g_bt_adj_tombstones[slot] > 0) {
    g_bt_adj_tombstones[slot] = 0;
    (void)sj_common_bt_paircache_compact_and_rehash(cache);
    sj_bt_adj_rebuild(&g_bt_adjs[slot], cache);
  }
  for (i = 0; i < SJ_BT_MAX_CACHES; i++) {
    if (g_bt_adjs[i].cache != NULL && g_bt_adj_tombstones[i] > 0) {
      any = 1;
      break;
    }
  }
  g_bt_any_tombstones = any;
}

static void sj_bt_flush_all_tombstones(void)
{
  int i;
  if (!g_bt_any_tombstones)
    return;
  for (i = 0; i < SJ_BT_MAX_CACHES; i++) {
    void *cache = g_bt_adjs[i].cache;
    if (cache && g_bt_adj_tombstones[i] > 0) {
      g_bt_adj_tombstones[i] = 0;
      (void)sj_common_bt_paircache_compact_and_rehash(cache);
      sj_bt_adj_rebuild(&g_bt_adjs[i], cache);
    }
  }
  g_bt_any_tombstones = 0;
}

static void sj_bt_destroy_adj(void *cache)
{
  int slot = -1;
  SjBtAdjIndex *adj = sj_bt_get_adj_slot(cache, 0, &slot);
  if (adj) {
    if (slot >= 0) {
      g_bt_adj_tombstones[slot] = 0;
      g_bt_adj_flush_rem[slot] = 0;
    }
    sj_bt_adj_free(adj);
  }
}

static void sj_bt_dtor_hook(void *cache)
{
  int slot = -1;
  (void)sj_bt_get_adj_slot(cache, 0, &slot);
  if (slot >= 0 && g_bt_adj_tombstones[slot] > 0)
    sj_bt_flush_slot_tombstones(slot);
  sj_bt_destroy_adj(cache);
  g_orig_bt_dtor(cache);
}

static void sj_bt_del_dtor_hook(void *cache)
{
  int slot = -1;
  (void)sj_bt_get_adj_slot(cache, 0, &slot);
  if (slot >= 0 && g_bt_adj_tombstones[slot] > 0)
    sj_bt_flush_slot_tombstones(slot);
  sj_bt_destroy_adj(cache);
  g_orig_bt_del_dtor(cache);
}

static BtBroadphasePair *sj_bt_add_pair_hook(void *cache, void *p0, void *p1)
{
  if (__builtin_expect(g_bt_any_tombstones != 0, 0))
    sj_bt_flush_all_tombstones();

  int32_t old_sz = SJ_ABI_RD(int32_t, cache, SJ_LA_BT_PC_OFF_COUNT);
  BtBroadphasePair *pair = g_orig_bt_add_pair(cache, p0, p1);
  int32_t new_sz = SJ_ABI_RD(int32_t, cache, SJ_LA_BT_PC_OFF_COUNT);

  if (new_sz != old_sz) {
    SjBtAdjIndex *adj = sj_bt_get_adj(cache, 1);
    if (adj) {
      if (adj->tracked_count == old_sz && new_sz == old_sz + 1 && pair) {
        sj_bt_adj_on_add(adj, old_sz, pair->pProxy0, pair->pProxy1);
      } else {
        sj_bt_adj_rebuild(adj, cache);
      }
    }
  }
  return pair;
}

static void *sj_bt_rem_pair_hook(void *cache, void *p0, void *p1, void *disp)
{
  if (__builtin_expect(g_bt_any_tombstones != 0, 0))
    sj_bt_flush_all_tombstones();

  int32_t old_sz = SJ_ABI_RD(int32_t, cache, SJ_LA_BT_PC_OFF_COUNT);
  SjBtAdjIndex *adj = sj_bt_get_adj(cache, 0);
  int32_t idx = -1;

  if (old_sz == 0)
    return g_orig_bt_rem_pair(cache, p0, p1, disp);

  if (adj && adj->tracked_count == old_sz) {
    bt_find_pair_fn find_fn = (bt_find_pair_fn)(g_opt_pie + DST_OFF_BT_FIND_PAIR);
    BtBroadphasePair *found = find_fn(cache, p0, p1);
    if (!found)
      return NULL;
    BtBroadphasePair *base = (*SJ_ABI_PTR(BtBroadphasePair *, cache, SJ_LA_BT_PC_OFF_DATA));
    idx = (int32_t)(found - base);
  }

  void *ret = g_orig_bt_rem_pair(cache, p0, p1, disp);
  int32_t new_sz = SJ_ABI_RD(int32_t, cache, SJ_LA_BT_PC_OFF_COUNT);

  if (adj && new_sz != old_sz) {
    if (idx >= 0 && adj->tracked_count == old_sz && new_sz == old_sz - 1) {
      sj_bt_adj_on_remove(adj, idx, old_sz - 1);
    } else {
      sj_bt_adj_rebuild(adj, cache);
    }
  }
  return ret;
}

static void sj_bt_rem_proxy_hook(void *cache, void *proxy, void *disp)
{
  int slot = -1;
  int32_t sz = SJ_ABI_RD(int32_t, cache, SJ_LA_BT_PC_OFF_COUNT);
  if (sz <= 0) return;

  SjBtAdjIndex *adj = sj_bt_get_adj_slot(cache, 1, &slot);
  if (!adj) {
    g_orig_bt_rem_proxy(cache, proxy, disp);
    return;
  }
  if (adj->tracked_count != sz) {
    if (slot >= 0 && g_bt_adj_tombstones[slot] > 0)
      sj_bt_flush_slot_tombstones(slot);
    sz = SJ_ABI_RD(int32_t, cache, SJ_LA_BT_PC_OFF_COUNT);
    if (sz <= 0) return;
    if (adj->tracked_count != sz)
      sj_bt_adj_rebuild(adj, cache);
  }

  int32_t *g_overlap = (int32_t *)(g_opt_pie + DST_OFF_BT_G_OVERLAP_CNT);
  int32_t head = sj_bt_adj_head(adj, proxy);
  if (head == -1)
    return;

  /* Single-pass bulk pair tombstone fast path:
     When destroying a high-degree proxy (deg >= 64) or a ProcessDeletedEntities
     batch accumulating >= 64 removed pairs (e.g., 125 mined tree_rock boulders
     x 236 resting loot spheres = 29,500 pairs), avoid 29,500 swap-with-last
     hash chain lookups/rehashes + adjacency relinks. Tombstone doomed pairs
     in O(degree) (calling cleanOverlappingPair identically to stock) and
     compact + rehash + rebuild adjacency in ONE linear O(P) pass! */
  if (slot >= 0 && sj_bt_can_bulk_tombstone(cache)) {
    int use_bulk = (g_bt_adj_tombstones[slot] > 0) ? 1 : 0;
    if (!use_bulk) {
      int32_t deg = 0;
      int32_t cur = head;
      int32_t thresh = (g_in_flush_pending_r31 > 0)
          ? (SJ_COMMON_BT_BULK_PAIR_THRESH - g_bt_adj_flush_rem[slot])
          : SJ_COMMON_BT_BULK_PAIR_THRESH;
      if (thresh < 1) thresh = 1;
      while (cur != -1 && deg < thresh) {
        deg++;
        cur = sj_bt_adj_next(adj, cur, proxy);
      }
      if (deg >= thresh)
        use_bulk = 1;
      else if (g_in_flush_pending_r31 > 0)
        g_bt_adj_flush_rem[slot] += deg;
    }
    if (use_bulk) {
      bt_clean_pair_fn clean_fn = (bt_clean_pair_fn)(g_opt_pie + DST_OFF_BT_CLEAN_PAIR);
      BtBroadphasePair *pairs = (*SJ_ABI_PTR(BtBroadphasePair *, cache, SJ_LA_BT_PC_OFF_DATA));
      int32_t cur = head;
      int32_t newly_tombstoned = 0;
      while (cur != -1) {
        int32_t next = sj_bt_adj_next(adj, cur, proxy);
        BtBroadphasePair *pr = &pairs[cur];
        if (pr->pProxy0 != NULL) {
          if (pr->algorithm != NULL)
            clean_fn(cache, pr, disp);
          pr->pProxy0 = NULL;
          pr->pProxy1 = NULL;
          pr->algorithm = NULL;
          pr->internalInfo1 = NULL;
          *g_overlap -= 1;
          newly_tombstoned++;
        }
        cur = next;
      }
      sj_bt_pmap_del(adj, proxy);
      if (newly_tombstoned > 0) {
        g_bt_adj_tombstones[slot] += newly_tombstoned;
        g_bt_any_tombstones = 1;
      }
      if (g_in_flush_pending_r31 <= 0 && g_bt_adj_tombstones[slot] > 0)
        sj_bt_flush_slot_tombstones(slot);
      return;
    }
  }

  if (slot >= 0 && g_bt_adj_tombstones[slot] > 0)
    sj_bt_flush_slot_tombstones(slot);

  int32_t idx;
  while ((idx = sj_bt_adj_head(adj, proxy)) != -1) {
    BtBroadphasePair *pairs = (*SJ_ABI_PTR(BtBroadphasePair *, cache, SJ_LA_BT_PC_OFF_DATA));
    void *p0 = pairs[idx].pProxy0;
    void *p1 = pairs[idx].pProxy1;
    int32_t prev_sz = SJ_ABI_RD(int32_t, cache, SJ_LA_BT_PC_OFF_COUNT);

    sj_bt_rem_pair_hook(cache, p0, p1, disp);
    *g_overlap -= 1;

    if (SJ_ABI_RD(int32_t, cache, SJ_LA_BT_PC_OFF_COUNT) >= prev_sz) {
      /* Defensive fallback: never spin if pair cache was mutated unexpectedly. */
      sj_bt_adj_rebuild(adj, cache);
      g_orig_bt_rem_proxy(cache, proxy, disp);
      sj_bt_adj_rebuild(adj, cache);
      return;
    }
  }
}

static void sj_bt_clean_proxy_hook(void *cache, void *proxy, void *disp)
{
  int slot = -1;
  int32_t sz;
  SjBtAdjIndex *adj;

  if (!proxy)
    return;
  sz = SJ_ABI_RD(int32_t, cache, SJ_LA_BT_PC_OFF_COUNT);
  if (sz <= 0)
    return;

  adj = sj_bt_get_adj_slot(cache, 1, &slot);
  if (!adj) {
    if (__builtin_expect(g_bt_any_tombstones != 0, 0))
      sj_bt_flush_all_tombstones();
    g_orig_bt_clean_proxy(cache, proxy, disp);
    return;
  }
  if (adj->tracked_count != sz) {
    if (slot >= 0 && g_bt_adj_tombstones[slot] > 0)
      sj_bt_flush_slot_tombstones(slot);
    sz = SJ_ABI_RD(int32_t, cache, SJ_LA_BT_PC_OFF_COUNT);
    if (sz <= 0)
      return;
    if (adj->tracked_count != sz)
      sj_bt_adj_rebuild(adj, cache);
  }

  /* NOTE: Do NOT flush pending bulk tombstones here when adj->tracked_count == sz!
     btCollisionWorld::removeCollisionObject calls cleanProxyFromPairs(proxy)
     immediately before destroyProxy(proxy) -> removeOverlappingPairsContainingProxy(proxy)
     on every body in a ProcessDeletedEntities batch. Flushing here would force K
     full O(P) compactions/rehashes/rebuilds instead of 1! Tombstoned pairs already
     have pProxy0 == NULL, pProxy1 == NULL, algorithm == NULL, while adj->links[idx]
     retains ln->p0/next0/next1 intact across tombstoned slots. */
  bt_clean_pair_fn clean_fn = (bt_clean_pair_fn)(g_opt_pie + DST_OFF_BT_CLEAN_PAIR);
  BtBroadphasePair *pairs = (*SJ_ABI_PTR(BtBroadphasePair *, cache, SJ_LA_BT_PC_OFF_DATA));
  int32_t idx = sj_bt_adj_head(adj, proxy);
  while (idx != -1) {
    int32_t next = sj_bt_adj_next(adj, idx, proxy);
    BtBroadphasePair *pr = &pairs[idx];
    if ((pr->pProxy0 == proxy || pr->pProxy1 == proxy) && pr->algorithm != NULL)
      clean_fn(cache, pr, disp);
    idx = next;
  }
}

static int install_opt_bullet(int *out_deferred_on)
{
  static const uint8_t p_ctor_imm[] = { SJ_LIN_SIG_BT_DBVT_CTOR_IMM };
  static const uint8_t p_rset_imm[] = { SJ_LIN_SIG_BT_DBVT_RSET_IMM };
  static const uint8_t p_mov_11d[] = { SJ_LIN_SIG_BT_DBVT_CTOR_MOV };

  *out_deferred_on = 0;

  /* Verify all 6 vtable slots atomically before patching any. */
  if (!opt_verify_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + SJ_LA_VTBL_OFF_DTOR, DST_OFF_BT_DTOR, "bt_dtor") ||
      !opt_verify_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + SJ_LA_VTBL_OFF_DEL_DTOR, DST_OFF_BT_DEL_DTOR, "bt_del_dtor") ||
      !opt_verify_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + SJ_LA_BT_PC_VTBL_OFF_ADD_PAIR, DST_OFF_BT_ADD_PAIR, "bt_add_pair") ||
      !opt_verify_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + SJ_LA_BT_PC_VTBL_OFF_REM_PAIR, DST_OFF_BT_REM_PAIR, "bt_rem_pair") ||
      !opt_verify_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + SJ_LA_BT_PC_VTBL_OFF_REM_PROXY, DST_OFF_BT_REM_PROXY, "bt_rem_proxy") ||
      !opt_verify_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + SJ_LA_BT_PC_VTBL_OFF_CLEAN_PROXY, DST_OFF_BT_CLEAN_PROXY, "bt_clean_proxy"))
    return 0;

  void *old0 = NULL, *old1 = NULL, *old2 = NULL, *old3 = NULL, *old4 = NULL, *old5 = NULL;
  if (!opt_patch_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + SJ_LA_VTBL_OFF_DTOR, DST_OFF_BT_DTOR, (void *)sj_bt_dtor_hook, &old0, "bt_dtor") ||
      !opt_patch_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + SJ_LA_VTBL_OFF_DEL_DTOR, DST_OFF_BT_DEL_DTOR, (void *)sj_bt_del_dtor_hook, &old1, "bt_del_dtor") ||
      !opt_patch_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + SJ_LA_BT_PC_VTBL_OFF_ADD_PAIR, DST_OFF_BT_ADD_PAIR, (void *)sj_bt_add_pair_hook, &old2, "bt_add_pair") ||
      !opt_patch_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + SJ_LA_BT_PC_VTBL_OFF_REM_PAIR, DST_OFF_BT_REM_PAIR, (void *)sj_bt_rem_pair_hook, &old3, "bt_rem_pair") ||
      !opt_patch_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + SJ_LA_BT_PC_VTBL_OFF_REM_PROXY, DST_OFF_BT_REM_PROXY, (void *)sj_bt_rem_proxy_hook, &old4, "bt_rem_proxy") ||
      !opt_patch_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + SJ_LA_BT_PC_VTBL_OFF_CLEAN_PROXY, DST_OFF_BT_CLEAN_PROXY, (void *)sj_bt_clean_proxy_hook, &old5, "bt_clean_proxy"))
    return 0;

  g_orig_bt_dtor        = (bt_dtor_fn)old0;
  g_orig_bt_del_dtor    = (bt_dtor_fn)old1;
  g_orig_bt_add_pair    = (bt_add_pair_fn)old2;
  g_orig_bt_rem_pair    = (bt_rem_pair_fn)old3;
  g_orig_bt_rem_proxy   = (bt_rem_proxy_fn)old4;
  g_orig_bt_clean_proxy = (bt_clean_proxy_fn)old5;

  /* Enable btDbvtBroadphase::m_deferedcollide = 1 (0x0100 -> 0x0101) in both
     ctor (0x39473d) and resetPool (0x3923d6). Safe because rayTest/aabbTest
     traverse btDbvt directly and never consult pairCache. */
  if (opt_verify_bytes(DST_OFF_BT_DBVT_CTOR_IMM, p_ctor_imm, sizeof(p_ctor_imm), "bt_dbvt_ctor") &&
      opt_verify_bytes(DST_OFF_BT_DBVT_CTOR_MOV, p_mov_11d, sizeof(p_mov_11d), "bt_dbvt_ctor_mov") &&
      opt_verify_bytes(DST_OFF_BT_DBVT_RSET_IMM, p_rset_imm, sizeof(p_rset_imm), "bt_dbvt_reset") &&
      opt_verify_bytes(DST_OFF_BT_DBVT_RSET_MOV, p_mov_11d, sizeof(p_mov_11d), "bt_dbvt_reset_mov")) {
    if (opt_patch_code_byte(DST_OFF_BT_DBVT_CTOR_IMM + 1, 0x00, 0x01) &&
        opt_patch_code_byte(DST_OFF_BT_DBVT_RSET_IMM + 1, 0x00, 0x01)) {
      *out_deferred_on = 1;
    }
  }
  return 1;
}

/* =========================================================================
** Opt 6: SpatialHash::UpdatePosition Same-Cell O(1) Cache
** ========================================================================= */

#define SJ_SH_CACHE_SIZE (1u << 16)  /* 65,536 direct-mapped slots (~1.5 MB bounded) */
#define SJ_SH_CACHE_MASK (SJ_SH_CACHE_SIZE - 1u)

typedef struct SjShCacheEntry {
  void *sh;
  void *ent;
  int32_t cx;
  int32_t cz;
} SjShCacheEntry;

typedef void (*sh_update_pos_fn)(void *sh, void *ent, const float *pos);
typedef void (*em_flush_fn)(void *mgr, void *out_spawned);
typedef void (*em_dtor_fn)(void *mgr);
typedef void (*em_clear_fn)(void *mgr);

static SjShCacheEntry *g_sh_cache = NULL;
static sh_update_pos_fn g_orig_sh_update_pos = NULL;
static em_flush_fn      g_orig_em_flush      = NULL;
static em_dtor_fn       g_orig_em_dtor       = NULL;
static em_dtor_fn       g_orig_em_del_dtor   = NULL;
static em_clear_fn      g_orig_em_clear      = NULL;
static int              g_em_dtor_hooked     = 0;
static int              g_em_flush_hooked    = 0;
static int              g_em_clear_hooked    = 0;

static void sj_awake_on_em_destroy(void *mgr);
static void sj_awake_on_em_clear(void *mgr);

#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_SH_CELL_MRU_SIZE 4u

typedef struct SjShCellMruSlot {
  const void *sh;
  const void *cells_beg;
  int32_t     cx;
  int32_t     cz;
  size_t      cell_idx;
} SjShCellMruSlot;

typedef struct SjShCellMru {
  SjShCellMruSlot slots[SJ_SH_CELL_MRU_SIZE];
  uint32_t        next_evict;
} SjShCellMru;
#endif

SJ_OPT_API const SjSpatialCell *sj_spatial_lower_bound(const SjSpatialCell *begin,
                                                       const SjSpatialCell *end,
                                                       int32_t cx, int32_t cz);
SJ_OPT_API void sj_rbtree_insert_and_rebalance(int insert_left, void *x_ptr,
                                               void *p_ptr, void *header_ptr);

static SjShCellMru  g_sh_cell_mru;
static SjCommonShCellHt64 g_sh_cell_ht64;
static int g_sh_v5_ok = 0;

/* Opt 72B-1: 64-slot direct-mapped (cx, cz) cell hash cache over sorted
   SpatialHash cells. */
SJ_OPT_API const SjSpatialCell *sj_sh_cell_ht64_find_r29(SjCommonShCellHt64 *ht,
                                                         const void *sh,
                                                         const SjSpatialCell *beg,
                                                         const SjSpatialCell *end,
                                                         int32_t cx, int32_t cz)
{
  return sj_common_sh_cell_ht64_find(ht, sh, beg, end, cx, cz);
}

/* Opt 60C-1: 4-slot MRU (sh, cells_beg, cx, cz) -> cell_idx cache over sorted
   SpatialHash cells. Eliminates repeated binary searches on clustered spawns. */
SJ_OPT_API const SjSpatialCell *sj_sh_cell_mru_find(SjShCellMru *mru,
                                                    const void *sh,
                                                    const SjSpatialCell *beg,
                                                    const SjSpatialCell *end,
                                                    int32_t cx, int32_t cz)
{
  size_t n = (end > beg) ? (size_t)(end - beg) : 0;
  uint32_t i;
  const SjSpatialCell *c;

  if (n == 0)
    return NULL;
  if (mru) {
    for (i = 0; i < SJ_SH_CELL_MRU_SIZE; i++) {
      const SjShCellMruSlot *sl = &mru->slots[i];
      if (sl->sh == sh && sl->cells_beg == (const void *)beg &&
          sl->cx == cx && sl->cz == cz && sl->cell_idx < n) {
        c = &beg[sl->cell_idx];
        if (c->cx == cx && c->cz == cz)
          return c;
      }
    }
  }
  c = sj_spatial_lower_bound(beg, end, cx, cz);
  if (c < end && c->cx == cx && c->cz == cz) {
    if (mru) {
      uint32_t ev = mru->next_evict & (SJ_SH_CELL_MRU_SIZE - 1u);
      mru->next_evict = ev + 1u;
      mru->slots[ev].sh = sh;
      mru->slots[ev].cells_beg = (const void *)beg;
      mru->slots[ev].cx = cx;
      mru->slots[ev].cz = cz;
      mru->slots[ev].cell_idx = (size_t)(c - beg);
    }
    return c;
  }
  return NULL;
}

/* Concrete SpatialHash mEntityCellMap libstdc++ RB-tree node
   (std::pair<void *const, std::pair<int32_t, int32_t>>, 48 bytes; verified at 0x1b947c) */
typedef struct SjShRbNode {
  SjGccRbNode base; /* +0x00..+0x1f */
  void       *ent;  /* +0x20 */
  int32_t     cx;   /* +0x28 */
  int32_t     cz;   /* +0x2c */
} SjShRbNode;

_Static_assert(sizeof(SjShRbNode) == 0x30, "SjShRbNode must be 0x30 bytes");
_Static_assert(offsetof(SjShRbNode, ent) == 0x20, "SjShRbNode.ent offset");
_Static_assert(offsetof(SjShRbNode, cx) == 0x28, "SjShRbNode.cx offset");
_Static_assert(offsetof(SjShRbNode, cz) == 0x2c, "SjShRbNode.cz offset");
_Static_assert(sizeof(SjSpatialCell) == sizeof(SjDstSpatialCell),
               "SjSpatialCell must match SjDstSpatialCell");

/* Opt 60C-1: Single-pass RB-tree lookup for SpatialHash mEntityCellMap (void* key).
   Returns parent node (or header if empty) when *out_found == 0, or existing node
   when *out_found == 1. Exact unsigned uintptr_t ordering matching 0x1b947c. */
SJ_OPT_API void *sj_sh_rbtree_find_ptr(void *header, const void *key,
                                       int *out_insert_left, int *out_found)
{
  SjGccRbNode *hdr = (SjGccRbNode *)header;
  SjGccRbNode *x = hdr->parent;
  SjGccRbNode *p = hdr;
  uintptr_t kv = (uintptr_t)key;
  int comp_lt = 1;

  while (x != NULL) {
    uintptr_t xk = (uintptr_t)((const SjShRbNode *)x)->ent;
    if (kv == xk) {
      if (out_found) *out_found = 1;
      if (out_insert_left) *out_insert_left = 0;
      return x;
    }
    p = x;
    comp_lt = (kv < xk) ? 1 : 0;
    x = comp_lt ? x->left : x->right;
  }
  if (out_found) *out_found = 0;
  if (out_insert_left) *out_insert_left = (p == hdr || comp_lt) ? 1 : 0;
  return p;
}

/* Opt 61C-2: Preserve scan order for equal-distance FindEntities results. */
SJ_OPT_API int sj_sh_cell_erase(void **beg, void ***io_end, const void *target)
{
  void **e;
  void **p;
  if (!beg || !io_end)
    return 0;
  e = *io_end;
  if (!e || e <= beg)
    return 0;
  for (p = beg; p < e; p++) {
    if (*p == target) {
      e--;
      if (p != e)
        memmove(p, p + 1, (size_t)(e - p) * sizeof(*p));
      *io_end = e;
      return 1;
    }
  }
  return 0;
}

/* Opt 74F-1: O(1) hinted RB-tree lookup for SpatialHash mEntityCellMap (void* key).
   Fast-paths empty tree, ascending inserts > rightmost (hdr->right, always live in
   libstdc++), and in-order neighbor hints (left/right child of parent), falling
   back to exact sj_sh_rbtree_find_ptr on any miss. */
SJ_OPT_API void *sj_sh_rbtree_find_hinted_r31(void *header, const void *key,
                                              void *hint,
                                              int *out_insert_left, int *out_found)
{
  SjGccRbNode *hdr = (SjGccRbNode *)header;
  SjGccRbNode *root = hdr->parent;
  SjGccRbNode *rmost;
  uintptr_t kv = (uintptr_t)key;

  if (root == NULL) {
    if (out_found) *out_found = 0;
    if (out_insert_left) *out_insert_left = 1;
    return hdr;
  }

  rmost = hdr->right;
  if (rmost && rmost != hdr) {
    uintptr_t rk = (uintptr_t)((const SjShRbNode *)rmost)->ent;
    if (kv > rk) {
      if (out_found) *out_found = 0;
      if (out_insert_left) *out_insert_left = 0;
      return rmost;
    }
    if (kv == rk) {
      if (out_found) *out_found = 1;
      if (out_insert_left) *out_insert_left = 0;
      return rmost;
    }
  }

  if (hint && hint != (void *)hdr && hint != (void *)rmost) {
    SjShRbNode *h = (SjShRbNode *)hint;
    uintptr_t hk = (uintptr_t)h->ent;
    if (kv == hk) {
      if (out_found) *out_found = 1;
      if (out_insert_left) *out_insert_left = 0;
      return h;
    }
    if (kv > hk && h->base.right == NULL) {
      SjGccRbNode *par = h->base.parent;
      if (par && par != hdr && par->left == &h->base &&
          kv < (uintptr_t)((const SjShRbNode *)par)->ent) {
        if (out_found) *out_found = 0;
        if (out_insert_left) *out_insert_left = 0;
        return h;
      }
    } else if (kv < hk && h->base.left == NULL) {
      SjGccRbNode *par = h->base.parent;
      if (par && par != hdr && par->right == &h->base &&
          kv > (uintptr_t)((const SjShRbNode *)par)->ent) {
        if (out_found) *out_found = 0;
        if (out_insert_left) *out_insert_left = 1;
        return h;
      }
    }
  }

  return sj_sh_rbtree_find_ptr(header, key, out_insert_left, out_found);
}

static void *g_sh_rb_hint_sh_r31 = NULL;
static void *g_sh_rb_hint_node_r31 = NULL;

/* Opt 70B-2: Forward declarations for SpatialHash 48B RB-node slab (em+0x1b0). */
static int g_slab_sh_rbnode_active = 0;
static void *sj_sh_rbnode_alloc(void);
static void sj_sh_rbnode_free(void *p);
static void sj_preflush_buf_reset_global_r31(void);

static inline void sj_fe_global_inval_r34(void)
{
  g_fe_added_bloom_r34 = 0ULL;
  g_fe_cell_epoch++;
}

static inline void sj_fe_inval_cell_coord_r34(int32_t cx, int32_t cz)
{
  g_fe_pos_epochs_r34[sj_fe_pos_epoch_idx_r34(cx, cz)]++;
}

static inline void sj_fe_inval_pos_cells_r34(const uint8_t *ent,
                                             const uint8_t *sh,
                                             float old_x, float old_z,
                                             float new_x, float new_z)
{
  float cell_sz, fx0, fz0, fx1, fz1;
  int32_t cx0, cz0, cx1, cz1;
  if (!g_opt_opt75b_r34 || !sh) {
    sj_fe_global_inval_r34();
    return;
  }
  cell_sz = SJ_ABI_RD(float, sh, SJ_SH_OFF_CELL_SIZE);
  if (!(cell_sz > 0.0f)) {
    sj_fe_global_inval_r34();
    return;
  }
  fx0 = old_x / cell_sz;
  fz0 = old_z / cell_sz;
  fx1 = new_x / cell_sz;
  fz1 = new_z / cell_sz;
  if (!(fx0 >= -8388608.0f && fx0 < 8388608.0f &&
        fz0 >= -8388608.0f && fz0 < 8388608.0f &&
        fx1 >= -8388608.0f && fx1 < 8388608.0f &&
        fz1 >= -8388608.0f && fz1 < 8388608.0f)) {
    sj_fe_global_inval_r34();
    return;
  }
  cx0 = (int32_t)fx0; if ((float)cx0 > fx0) cx0--;
  cz0 = (int32_t)fz0; if ((float)cz0 > fz0) cz0--;
  cx1 = (int32_t)fx1; if ((float)cx1 > fx1) cx1--;
  cz1 = (int32_t)fz1; if ((float)cz1 > fz1) cz1--;
  sj_fe_inval_cell_coord_r34(cx0, cz0);
  if (cx1 != cx0 || cz1 != cz0)
    sj_fe_inval_cell_coord_r34(cx1, cz1);
  if (ent && g_sh_cache) {
    uint32_t guid = SJ_ABI_RD(uint32_t, ent, SJ_ENT_OFF_GUID);
    const SjShCacheEntry *slot = &g_sh_cache[guid & SJ_SH_CACHE_MASK];
    if (slot->sh == sh && slot->ent == ent &&
        (slot->cx != cx0 || slot->cz != cz0) &&
        (slot->cx != cx1 || slot->cz != cz1))
      sj_fe_inval_cell_coord_r34(slot->cx, slot->cz);
  }
}

static void sj_sh_update_pos_hook(void *sh, void *ent, const float *pos)
{
  uint32_t guid = SJ_ABI_RD(uint32_t, ent, SJ_ENT_OFF_GUID);
  SjShCacheEntry *slot = &g_sh_cache[guid & SJ_SH_CACHE_MASK];
  float cell_sz = SJ_ABI_RD(float, sh, SJ_SH_OFF_CELL_SIZE);
  float fx = pos[0] / cell_sz;
  float fz = pos[1] / cell_sz;

  /* Mirror original 0x1b939f..0x1b9445 exact 2^23 finite floor bounds;
     delegate NaN / Inf / huge floats directly to original & invalidate. */
  if (!(fx >= -8388608.0f && fx < 8388608.0f &&
        fz >= -8388608.0f && fz < 8388608.0f)) {
    g_orig_sh_update_pos(sh, ent, pos);
    if (slot->ent == ent) slot->ent = NULL;
    g_sh_rb_hint_node_r31 = NULL;
    sj_fe_global_inval_r34();
    return;
  }

  int32_t cx = (int32_t)fx;
  if ((float)cx > fx) cx--;
  int32_t cz = (int32_t)fz;
  if ((float)cz > fz) cz--;

  if (slot->sh == sh && slot->ent == ent && slot->cx == cx && slot->cz == cz)
    return;

  /* Opt 60C-1: Single-pass new-entity insert + 4-slot MRU cell lookup.
     Eliminates the 2nd RB-tree walk and repeated cell binary searches on
     1,800+ newly spawned entities during F#35 EMPU. */
  if (g_opt_empu_v5 && g_sh_v5_ok && g_opt_pie) {
    uint8_t *s = (uint8_t *)sh;
    SjGccRbTreeHeader *ent_map = SJ_ABI_PTR(SjGccRbTreeHeader, s, SJ_SH_OFF_ENT_MAP);
    SjGccRbNode *hdr = &ent_map->header;
    int ins_left = 0, found = 0;
    void *parent;
    if (g_opt_empu_rm3_r31) {
      void *hint = (g_sh_rb_hint_sh_r31 == sh) ? g_sh_rb_hint_node_r31 : NULL;
      parent = sj_sh_rbtree_find_hinted_r31(hdr, ent, hint, &ins_left, &found);
    } else {
      parent = sj_sh_rbtree_find_ptr(hdr, ent, &ins_left, &found);
    }
    if (!found) {
      SjSpatialCell *beg = (*SJ_ABI_PTR(SjSpatialCell *, s, SJ_SH_OFF_CELLS_BEGIN));
      SjSpatialCell *end = (*SJ_ABI_PTR(SjSpatialCell *, s, SJ_SH_OFF_CELLS_END));
      SjSpatialCell *cell = g_opt_empu_flush_r29
          ? (SjSpatialCell *)(uintptr_t)sj_sh_cell_ht64_find_r29(
                &g_sh_cell_ht64, sh, beg, end, cx, cz)
          : (SjSpatialCell *)(uintptr_t)sj_sh_cell_mru_find(
                &g_sh_cell_mru, sh, beg, end, cx, cz);
      if (cell) {
        typedef void *(*op_new_fn)(size_t sz);
        SjShRbNode *node = (g_opt_empu_v7 && g_slab_sh_rbnode_active)
            ? (SjShRbNode *)sj_sh_rbnode_alloc()
            : NULL;
        if (!node)
          node = (SjShRbNode *)((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(sizeof(SjShRbNode));
        if (node) {
          if (cell->end < cell->cap) {
            *cell->end++ = ent;
          } else {
            typedef void (*vec_realloc_ins_fn)(void *vec, void **pos, void **val_ptr);
            void *val = ent;
            ((vec_realloc_ins_fn)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_REALLOC))(
                &cell->begin, cell->end, &val);
          }
          node->ent = ent;
          node->cx  = cx;
          node->cz  = cz;
          sj_rbtree_insert_and_rebalance(ins_left, node, parent, hdr);
          ent_map->node_count += 1u;
          if (g_opt_empu_rm3_r31 && g_in_flush_pending_r31) {
            g_sh_rb_hint_sh_r31 = sh;
            g_sh_rb_hint_node_r31 = node;
          }
          if (g_opt_opt75b_r34)
            sj_fe_inval_cell_coord_r34(cx, cz);
          else
            sj_fe_global_inval_r34();
          slot->sh = sh;
          slot->ent = ent;
          slot->cx = cx;
          slot->cz = cz;
          return;
        }
      }
    } else if (g_opt_phys_empu_r18) {
      /* Opt 61C-2: Existing entity already found in RB-tree — avoid 2nd RB-tree walk! */
      SjShRbNode *node = (SjShRbNode *)parent;
      int32_t old_cx = node->cx;
      int32_t old_cz = node->cz;
      if (old_cx == cx && old_cz == cz) {
        slot->sh = sh;
        slot->ent = ent;
        slot->cx = cx;
        slot->cz = cz;
        return;
      }
      {
        SjSpatialCell *beg = (*SJ_ABI_PTR(SjSpatialCell *, s, SJ_SH_OFF_CELLS_BEGIN));
        SjSpatialCell *end = (*SJ_ABI_PTR(SjSpatialCell *, s, SJ_SH_OFF_CELLS_END));
        SjSpatialCell *old_cell = g_opt_empu_flush_r29
            ? (SjSpatialCell *)(uintptr_t)sj_sh_cell_ht64_find_r29(
                  &g_sh_cell_ht64, sh, beg, end, old_cx, old_cz)
            : (SjSpatialCell *)(uintptr_t)sj_sh_cell_mru_find(
                  &g_sh_cell_mru, sh, beg, end, old_cx, old_cz);
        SjSpatialCell *new_cell = g_opt_empu_flush_r29
            ? (SjSpatialCell *)(uintptr_t)sj_sh_cell_ht64_find_r29(
                  &g_sh_cell_ht64, sh, beg, end, cx, cz)
            : (SjSpatialCell *)(uintptr_t)sj_sh_cell_mru_find(
                  &g_sh_cell_mru, sh, beg, end, cx, cz);
        if (old_cell && new_cell) {
          (void)sj_sh_cell_erase(old_cell->begin, &old_cell->end, ent);
          if (new_cell->end < new_cell->cap) {
            *new_cell->end++ = ent;
          } else {
            typedef void (*vec_realloc_ins_fn)(void *vec, void **pos, void **val_ptr);
            void *val = ent;
            ((vec_realloc_ins_fn)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_REALLOC))(
                &new_cell->begin, new_cell->end, &val);
          }
          node->cx = cx;
          node->cz = cz;
          if (g_opt_opt75b_r34) {
            sj_fe_inval_cell_coord_r34(old_cx, old_cz);
            sj_fe_inval_cell_coord_r34(cx, cz);
          } else {
            sj_fe_global_inval_r34();
          }
          slot->sh = sh;
          slot->ent = ent;
          slot->cx = cx;
          slot->cz = cz;
          return;
        }
      }
    }
  }

  g_orig_sh_update_pos(sh, ent, pos);
  g_sh_rb_hint_node_r31 = NULL;
  sj_fe_global_inval_r34();
  slot->sh = sh;
  slot->ent = ent;
  slot->cx = cx;
  slot->cz = cz;
}

static void sj_addnet_on_em_reset(void *mgr);
static void sj_guid_mru_clear(void);
static void sj_comp_awake_clear_all(void);
static void sj_cli_cmask_cache_reset_global(void);

/* Round 11 feature flags (set in sj_dst_opt_linux_init; default 1 for unit tests). */
static int g_opt_flush_fast     = 1;
static int g_opt_addtag_fast    = 1;
static int g_opt_spawn_c_direct = 1;

/* Round 12 feature flags (set in sj_dst_opt_linux_init; default 1 for unit tests). */
static int g_opt_empu_v2         = 1;
static int g_opt_emwu_fast       = 1;
static int g_opt_nv_direct_v2    = 1;
static int g_opt_spawn_entity_v2 = 1;
static int g_opt_bullet_mt_v3    = 1;

/* Round 13 feature flags (set in sj_dst_opt_linux_init; default 1 for unit tests). */
static int g_opt_net_wall_fast   = 1;
static int g_opt_empu_v3         = 1;
static int g_opt_anim_rgba_dedup = 1;
static int g_opt_bullet_solver_mt = 1;

/* Opt 46A + Opt 51A: Per-FlushPendingEntities wake verification & Ents batch context. */
typedef struct SjFlushWakeBatch {
  void *L;
  int ew_verified;
  int pw_verified;
  int es_verified;
  int ents_verified;
  int ew_recheck;
  int pw_recheck;
  int es_recheck;
} SjFlushWakeBatch;

static SjFlushWakeBatch *g_flush_wake_batch = NULL;
static SjFlushClientSnap g_flush_client_snap;
static int g_flush_client_snap_overflow = 0;
#define SJ_PS_RO_MT_CACHE_SIZE 256u
#if defined(STARVEJIT_OPT_UNIT_TEST) || defined(STARVEJIT_HAS_DIRECT_CFUNC)
static const void *g_pw_ro_batch_mt_ptrs[SJ_PS_RO_MT_CACHE_SIZE];
static uint8_t     g_pw_ro_batch_mt_states[SJ_PS_RO_MT_CACHE_SIZE];
static uint32_t    g_pw_ro_batch_mt_gen[SJ_PS_RO_MT_CACHE_SIZE];
static uint32_t    g_pw_ro_batch_mt_epoch = 1u;
typedef char sj_pw_ro_cache_sz_chk[
    (sizeof(g_pw_ro_batch_mt_ptrs) / sizeof(g_pw_ro_batch_mt_ptrs[0]) == SJ_PS_RO_MT_CACHE_SIZE &&
     sizeof(g_pw_ro_batch_mt_states) / sizeof(g_pw_ro_batch_mt_states[0]) == SJ_PS_RO_MT_CACHE_SIZE &&
     sizeof(g_pw_ro_batch_mt_gen) / sizeof(g_pw_ro_batch_mt_gen[0]) == SJ_PS_RO_MT_CACHE_SIZE &&
     (SJ_PS_RO_MT_CACHE_SIZE & (SJ_PS_RO_MT_CACHE_SIZE - 1u)) == 0) ? 1 : -1];
#endif

static void sj_pw_mt_cache_invalidate_global(void);
static void sj_flush_batch_invalidate_lua(void);
static void sj_flush_snapshot_clients_r28(void);
static int g_phys_wake_skip_installed = 0;
static int g_wake_branch_hooked = 0;
static int g_sleep_branch_hooked = 0;
static uint32_t g_pw_lua_ran_seq = 0u;
static uint32_t g_ew_es_lua_ran_seq = 0u;

static void sj_em_flush_pending_hook(void *mgr, void *out_spawned)
{
  SjFlushWakeBatch batch;
  SjFlushWakeBatch *prev_batch = g_flush_wake_batch;
  int prev_snap_valid = g_flush_client_snap.valid;

  sj_guid_mru_clear();
  g_sh_rb_hint_sh_r31 = NULL;
  g_sh_rb_hint_node_r31 = NULL;
  sj_fe_global_inval_r34();
  /* Invalidate cached cells for all pending-removal entities in mPendingRemoveEntities
     before FlushPendingEntities removes them from SpatialHash and deletes them. */
  if (g_sh_cache) {
    uint8_t *m = (uint8_t *)mgr;
    void *const *it  = (*SJ_ABI_PTR(void *const *, m, SJ_LA_EM_OFF_REM_ENTS_BEGIN));
    void *const *end = (*SJ_ABI_PTR(void *const *, m, SJ_LA_EM_OFF_REM_ENTS_END));
    for (; it < end; it++) {
      const uint8_t *ent = (const uint8_t *)(*it);
      if (!ent) continue;
      uint32_t guid = SJ_ABI_RD(uint32_t, ent, SJ_ENT_OFF_GUID);
      SjShCacheEntry *slot = &g_sh_cache[guid & SJ_SH_CACHE_MASK];
      if (slot->ent == ent) slot->ent = NULL;
    }
  }

  if (g_opt_flush_fast) {
    memset(&batch, 0, sizeof(batch));
    g_flush_wake_batch = &batch;
    sj_pw_mt_cache_invalidate_global();
  }
  g_in_flush_pending_r31++;
  if (g_opt_empu_phase_a_r28)
    sj_flush_snapshot_clients_r28();
  {
    uint64_t fl_t0 = 0;
    if (__builtin_expect(g_opt_profile_cpp && g_prof_empu.active, 0)) {
      uint8_t *m = (uint8_t *)mgr;
      void **ab = (*SJ_ABI_PTR(void **, m, SJ_EM_OFF_NEW_ENTS_BEGIN));
      void **ae = (*SJ_ABI_PTR(void **, m, SJ_EM_OFF_NEW_ENTS_END));
      void **rb = (*SJ_ABI_PTR(void **, m, SJ_LA_EM_OFF_REM_ENTS_BEGIN));
      void **re = (*SJ_ABI_PTR(void **, m, SJ_LA_EM_OFF_REM_ENTS_END));
      g_prof_empu.flush_calls++;
      if (ae > ab) g_prof_empu.n_add += (uint32_t)(ae - ab);
      if (re > rb) g_prof_empu.n_rem += (uint32_t)(re - rb);
      fl_t0 = sj_prof_now_ns();
    }
    g_orig_em_flush(mgr, out_spawned);
    g_in_flush_pending_r31--;
    if (g_in_flush_pending_r31 <= 0) {
      int ci;
      if (__builtin_expect(g_bt_any_tombstones != 0, 0))
        sj_bt_flush_all_tombstones();
      for (ci = 0; ci < SJ_BT_MAX_CACHES; ci++)
        g_bt_adj_flush_rem[ci] = 0;
    }
    g_sh_rb_hint_sh_r31 = NULL;
    g_sh_rb_hint_node_r31 = NULL;
    sj_fe_global_inval_r34();
    if (__builtin_expect(fl_t0 != 0, 0))
      g_prof_empu.ns_flush += sj_prof_now_ns() - fl_t0;
  }
  if (g_opt_empu_phase_a_r28) {
    if (!prev_snap_valid)
      g_flush_client_snap.valid = 0;
  }
  if (g_opt_flush_fast) {
    g_flush_wake_batch = prev_batch;
    if (__builtin_expect(prev_batch != NULL, 0))
      sj_flush_batch_invalidate_lua();
  }
}

static void sj_addnet_on_em_reset(void *mgr);

static void sj_em_dtor_hook(void *mgr)
{
  sj_guid_mru_clear();
  g_sh_rb_hint_sh_r31 = NULL;
  g_sh_rb_hint_node_r31 = NULL;
  g_prefault_frame_ctr_r33 = 0u;
  g_prefault_init_done_r33 = 0;
  sj_fe_cell_snap_clear_r31(1);
  sj_preflush_buf_reset_global_r31();
  if (g_sh_cache)
    memset(g_sh_cache, 0, SJ_SH_CACHE_SIZE * sizeof(SjShCacheEntry));
  memset(&g_sh_cell_mru, 0, sizeof(g_sh_cell_mru));
  memset(&g_sh_cell_ht64, 0, sizeof(g_sh_cell_ht64));
  sj_awake_on_em_destroy(mgr);
  sj_comp_awake_clear_all();
  sj_addnet_on_em_reset(mgr);
  sj_cli_cmask_cache_reset_global();
  g_orig_em_dtor(mgr);
}

static void sj_em_del_dtor_hook(void *mgr)
{
  sj_guid_mru_clear();
  g_sh_rb_hint_sh_r31 = NULL;
  g_sh_rb_hint_node_r31 = NULL;
  g_prefault_frame_ctr_r33 = 0u;
  g_prefault_init_done_r33 = 0;
  sj_fe_cell_snap_clear_r31(1);
  sj_preflush_buf_reset_global_r31();
  if (g_sh_cache)
    memset(g_sh_cache, 0, SJ_SH_CACHE_SIZE * sizeof(SjShCacheEntry));
  memset(&g_sh_cell_mru, 0, sizeof(g_sh_cell_mru));
  memset(&g_sh_cell_ht64, 0, sizeof(g_sh_cell_ht64));
  sj_awake_on_em_destroy(mgr);
  sj_comp_awake_clear_all();
  sj_addnet_on_em_reset(mgr);
  sj_cli_cmask_cache_reset_global();
  g_orig_em_del_dtor(mgr);
}

static int ensure_em_dtor_hooked(void)
{
  void *orig_d0 = NULL, *orig_d1 = NULL;
  if (g_em_dtor_hooked) return 1;
  if (!opt_verify_vtable_slot(DST_OFF_EM_VTBL + SJ_LA_VTBL_OFF_DTOR, DST_OFF_EM_DTOR, "em_dtor") ||
      !opt_verify_vtable_slot(DST_OFF_EM_VTBL + SJ_LA_VTBL_OFF_DEL_DTOR, DST_OFF_EM_DEL_DTOR, "em_del_dtor"))
    return 0;
  if (!opt_patch_vtable_slot(DST_OFF_EM_VTBL + SJ_LA_VTBL_OFF_DTOR, DST_OFF_EM_DTOR, (void *)sj_em_dtor_hook, &orig_d0, "em_dtor") ||
      !opt_patch_vtable_slot(DST_OFF_EM_VTBL + SJ_LA_VTBL_OFF_DEL_DTOR, DST_OFF_EM_DEL_DTOR, (void *)sj_em_del_dtor_hook, &orig_d1, "em_del_dtor"))
    return 0;
  g_orig_em_dtor     = (em_dtor_fn)orig_d0;
  g_orig_em_del_dtor = (em_dtor_fn)orig_d1;
  g_em_dtor_hooked   = 1;
  return 1;
}

static int ensure_em_flush_hooked(void)
{
  /* 0x1b9790: endbr64; push r15; push r14; mov r14, rdi (7B stolen) */
  static const uint8_t p_flush[] = { SJ_LIN_SIG_EM_FLUSH_PENDING };
  void *orig_fl = NULL;
  if (g_em_flush_hooked) return 1;
  if (!opt_verify_bytes(DST_OFF_EM_FLUSH_PENDING, p_flush, sizeof(p_flush), "em_flush_pending"))
    return 0;
  if (!opt_install_callorig(DST_OFF_EM_FLUSH_PENDING, p_flush, SJ_LIN_STOLEN_EM_FLUSH_PENDING,
                            (void *)sj_em_flush_pending_hook, &orig_fl,
                            "em_flush_pending"))
    return 0;
  g_orig_em_flush   = (em_flush_fn)orig_fl;
  g_em_flush_hooked = 1;
  return 1;
}

static void sj_em_clear_hook(void *mgr)
{
  sj_guid_mru_clear();
  g_sh_rb_hint_sh_r31 = NULL;
  g_sh_rb_hint_node_r31 = NULL;
  g_prefault_frame_ctr_r33 = 0u;
  g_prefault_init_done_r33 = 0;
  sj_fe_cell_snap_clear_r31(1);
  sj_preflush_buf_reset_global_r31();
  memset(&g_sh_cell_mru, 0, sizeof(g_sh_cell_mru));
  memset(&g_sh_cell_ht64, 0, sizeof(g_sh_cell_ht64));
  sj_awake_on_em_clear(mgr);
  sj_comp_awake_clear_all();
  sj_addnet_on_em_reset(mgr);
  sj_cli_cmask_cache_reset_global();
  g_orig_em_clear(mgr);
}

static int ensure_em_clear_hooked(void)
{
  /* 0x1b1ee0: endbr64; push r15 (6B stolen) */
  static const uint8_t p_clear[] = { SJ_LIN_SIG_EM_CLEAR };
  void *orig_clr = NULL;
  if (g_em_clear_hooked) return 1;
  if (!opt_verify_bytes(DST_OFF_EM_CLEAR, p_clear, sizeof(p_clear), "em_clear"))
    return 0;
  if (!opt_install_callorig(DST_OFF_EM_CLEAR, p_clear, SJ_LIN_STOLEN_EM_CLEAR,
                            (void *)sj_em_clear_hook, &orig_clr, "em_clear"))
    return 0;
  g_orig_em_clear   = (em_clear_fn)orig_clr;
  g_em_clear_hooked = 1;
  return 1;
}

static int install_opt_spatialhash(void)
{
  /* 0x1b9380: endbr64; push r13; push r12; push rbp; push rbx (6B stolen) */
  static const uint8_t p_sh[] = { SJ_LIN_SIG_SH_UPDATE_POS };
  static const uint8_t p_flush[] = { SJ_LIN_SIG_EM_FLUSH_PENDING };

  if (!opt_verify_bytes(DST_OFF_SH_UPDATE_POS, p_sh, sizeof(p_sh), "sh_update_pos"))
    return 0;
  if (!g_em_flush_hooked &&
      !opt_verify_bytes(DST_OFF_EM_FLUSH_PENDING, p_flush, sizeof(p_flush), "em_flush_pending"))
    return 0;
  if (!g_em_dtor_hooked &&
      (!opt_verify_vtable_slot(DST_OFF_EM_VTBL + SJ_LA_VTBL_OFF_DTOR, DST_OFF_EM_DTOR, "em_dtor") ||
       !opt_verify_vtable_slot(DST_OFF_EM_VTBL + SJ_LA_VTBL_OFF_DEL_DTOR, DST_OFF_EM_DEL_DTOR, "em_del_dtor")))
    return 0;

  g_sh_cache = (SjShCacheEntry *)calloc(SJ_SH_CACHE_SIZE, sizeof(SjShCacheEntry));
  if (!g_sh_cache) return 0;

  void *orig_sh = NULL;
  if (!opt_install_callorig(DST_OFF_SH_UPDATE_POS, p_sh, SJ_LIN_STOLEN_SH_UPDATE_POS, (void *)sj_sh_update_pos_hook, &orig_sh, "sh_update_pos") ||
      !ensure_em_flush_hooked() ||
      !ensure_em_dtor_hooked())
    return 0;

  g_orig_sh_update_pos = (sh_update_pos_fn)orig_sh;
  {
    static const uint8_t endbr64[4] = { 0xf3, 0x0f, 0x1e, 0xfa };
    if (opt_verify_bytes(DST_OFF_OP_NEW, endbr64, 4, "op_new_sh_v5") &&
        opt_verify_bytes(DST_OFF_DIRTY_NV_VEC_REALLOC, endbr64, 4, "vec_realloc_sh_v5"))
      g_sh_v5_ok = 1;
  }
  return 1;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
int sj_opt_ut_bt_track3_chop_tests(void)
{
  uint8_t pc[0x80];
  uint8_t proxies[130][0x40];
  BtBroadphasePair pairs[128];
  int32_t htab[128], nxt[128];
  SjBtAdjIndex adj;
  uint8_t man[0x330];
  int i;

  /* 1. 6-class aligned Bullet slab classifier covers 816B (Linux) & 896B (Win64) manifolds */
  if (sj_common_bt_slab_class_manifold6(0x330u, 16u) != 5 ||
      sj_common_bt_slab_class_manifold6(0x380u, 16u) != 5 ||
      sj_common_bt_slab_class_manifold6(897u, 16u) != -1 ||
      sj_common_bt_slab_class_manifold6(0x330u, 64u) != -1)
    return 0;

  /* 2. Single-pass bulk pair tombstone compaction + hash rebuild + SjBtAdjIndex rebuild */
  memset(pc, 0, sizeof(pc));
  memset(proxies, 0, sizeof(proxies));
  memset(pairs, 0, sizeof(pairs));
  for (i = 0; i < 130; i++)
    SJ_ABI_WR(int32_t, proxies[i], SJ_COMMON_BT_PROXY_OFF_UID, i + 1);
  for (i = 0; i < 128; i++) {
    int a = 0, b = i + 1;
    void *pa = proxies[a], *pb = proxies[b];
    pairs[i].pProxy0 = (pa < pb) ? pa : pb;
    pairs[i].pProxy1 = (pa < pb) ? pb : pa;
    if ((i % 8) >= 3) {
      /* Tombstone 80 of 128 pairs (>= 64 bulk threshold), leaving 48 live pairs */
      pairs[i].pProxy0 = NULL;
      pairs[i].pProxy1 = NULL;
    }
    htab[i] = -2;
    nxt[i]  = -2;
  }
  SJ_ABI_WR(int32_t, pc, SJ_COMMON_BT_PC_OFF_PAIR_SIZE, 128);
  SJ_ABI_WR(int32_t, pc, SJ_COMMON_BT_PC_OFF_PAIR_CAP,  128);
  sj_abi_wr_ptr(pc, SJ_COMMON_BT_PC_OFF_PAIR_DATA, pairs);
  SJ_ABI_WR(int32_t, pc, SJ_COMMON_BT_PC_OFF_HT_SIZE,   128);
  sj_abi_wr_ptr(pc, SJ_COMMON_BT_PC_OFF_HT_DATA,   htab);
  SJ_ABI_WR(int32_t, pc, SJ_COMMON_BT_PC_OFF_NEXT_SIZE, 128);
  sj_abi_wr_ptr(pc, SJ_COMMON_BT_PC_OFF_NEXT_DATA, nxt);

  if (!sj_common_bt_paircache_tables_ready(pc))
    return 0;
  if (sj_common_bt_paircache_compact_and_rehash(pc) != 48 ||
      *(int32_t *)(pc + 0x0cu) != 48)
    return 0;

  for (i = 0; i < 128; i++) {
    int expect_live = ((i % 8) < 3) ? 1 : 0;
    if (sj_common_bt_paircache_contains(pc, proxies[0], proxies[i + 1]) != expect_live)
      return 0;
  }

  memset(&adj, 0, sizeof(adj));
  sj_bt_adj_rebuild(&adj, pc);
  if (adj.tracked_count != 48) {
    sj_bt_adj_free(&adj);
    return 0;
  }
  {
    int deg0 = 0;
    int32_t cur = sj_bt_adj_head(&adj, proxies[0]);
    while (cur != -1) {
      deg0++;
      cur = sj_bt_adj_next(&adj, cur, proxies[0]);
    }
    sj_bt_adj_free(&adj);
    if (deg0 != 48)
      return 0;
  }

  /* 3. Linux 816B (0x330) btPersistentManifold parallel-safe raw initializer */
  memset(man, 0xCC, sizeof(man));
  sj_common_bt_init_persistent_manifold(man, proxies[1], proxies[2],
                                        0.02f, 0.25f, 11, 0x08u, 0x308u);
  if (*(int32_t *)(man + 0x00u) != 0x401 ||
      *(void **)(man + 0x308u) != (void *)proxies[1] ||
      *(void **)(man + 0x310u) != (void *)proxies[2] ||
      *(int32_t *)(man + 0x318u) != 0 ||
      *(float *)(man + 0x31cu) != 0.02f ||
      *(float *)(man + 0x320u) != 0.25f ||
      *(int32_t *)(man + 0x324u) != 0 ||
      *(int32_t *)(man + 0x328u) != 0 ||
      *(int32_t *)(man + 0x32cu) != 11)
    return 0;

  return 1;
}
#endif /* STARVEJIT_OPT_UNIT_TEST */

