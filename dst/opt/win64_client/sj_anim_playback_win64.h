/* AnimState owns the playback controls. The render queue copies only the
   play mode and time, and can outlive the component. Publish just exceptional
   rates, indexed by the drawable identity already in the render packet.
   No component or drawable is dereferenced on the render thread. */
#ifndef SJ_ANIM_PLAYBACK_WIN64_H
#define SJ_ANIM_PLAYBACK_WIN64_H

typedef struct SjPlayback {
  struct SjPlayback *next;
  uintptr_t drawable;
  float rate;
  float hold_time;
  uint8_t while_paused;
} SjPlayback;

static SjPlayback *g_playback[SJ_TWEEN_CLOCK_SETS];
static SRWLOCK g_playback_lock = SRWLOCK_INIT;
static volatile LONG g_tween_world_paused;
static void (*g_orig_anim_pause)(void *, uint8_t);
static void (*g_orig_anim_speed)(void *, float);
static void (*g_orig_anim_while_paused)(void *, uint8_t);
static void (*g_orig_anim_read)(void *, void *);
static void *(*g_orig_anim_release)(void *, unsigned);

/* The simulation thread owns these three pause flags. Frame advance bypasses
   them for one update. Never follow the sim pointer from the renderer. */
static void sj_playback_on_sim(const uint8_t *sim)
{
  if (!g_tween_draw_hooked) return;
  LONG paused = sim &&
                (sim[SJ_SIM_WIN_OFF_PAUSED] ||
                 sim[SJ_WCLI_SIM_OFF_SERVER_PAUSED] ||
                 sim[SJ_WCLI_SIM_OFF_DEBUG_PAUSED]) &&
                !sim[SJ_WCLI_SIM_OFF_STEP_ONCE];
  __atomic_store_n(&g_tween_world_paused, paused, __ATOMIC_RELEASE);
}

static SjTweenPlayback sj_playback_sample(uintptr_t drawable, int while_paused, float raw_time)
{
  SjPlayback **bucket = &g_playback[sj_tween_key_set(drawable)];
  SjTweenPlayback playback = { 1.f, 0 };
  /* Empty buckets are the common path. Never follow a node without the lock. */
  if (__atomic_load_n(bucket, __ATOMIC_ACQUIRE)) {
    AcquireSRWLockShared(&g_playback_lock);
    for (SjPlayback *p = *bucket; p; p = p->next) {
      if (p->drawable == drawable) {
        playback.rate = p->rate;
        playback.pending_pose = p->rate == 0.f && p->hold_time != raw_time;
        while_paused = p->while_paused;
        break;
      }
    }
    ReleaseSRWLockShared(&g_playback_lock);
  }
  if (!while_paused && sj_load_control(&g_tween_world_paused))
    playback.rate = 0.f;
  return playback;
}

static void sj_playback_publish(const void *component, int retiring)
{
  const uint8_t *anim = (const uint8_t *)component;
  if (!g_tween_draw_hooked || (!retiring && sj_load_control(&g_tween_yielded))) return;
  uintptr_t drawable = *(const uintptr_t *)(anim + SJ_ANIM_WIN_OFF_DRAWABLE);
  if (!drawable) return;
  float rate = retiring ? 1.f : anim[SJ_ANIM_WIN_OFF_PAUSED] ? 0.f :
               *(const float *)(anim + SJ_ANIM_WIN_OFF_DT_MULTIPLIER);
  uint8_t allow = anim[SJ_ANIM_WIN_OFF_ANIMATE_WHILE_PAUSED];
  int remove = retiring || (rate == 1.f &&
      allow == ((const uint8_t *)drawable)[SJ_DRAWABLE_ANIM_WIN_OFF_UI]);
  SjPlayback **bucket = &g_playback[sj_tween_key_set(drawable)];
  if (remove && !__atomic_load_n(bucket, __ATOMIC_ACQUIRE)) return;

  AcquireSRWLockExclusive(&g_playback_lock);
  SjPlayback **link = bucket;
  while (*link && (*link)->drawable != drawable)
    link = &(*link)->next;
  SjPlayback *entry = *link;
  if (remove) {
    if (entry) {
      __atomic_store_n(link, entry->next, __ATOMIC_RELEASE);
      free(entry);
    }
    ReleaseSRWLockExclusive(&g_playback_lock);
    return;
  }
  if (!entry) {
    entry = (SjPlayback *)malloc(sizeof(*entry));
    if (!entry) {
      ReleaseSRWLockExclusive(&g_playback_lock);
      if (g_opt_log) g_opt_log("AnimTween: could not store playback controls");
      return;
    }
    entry->drawable = drawable;
    entry->next = *bucket;
    __atomic_store_n(bucket, entry, __ATOMIC_RELEASE);
  }
  entry->rate = rate;
  if (rate == 0.f)
    entry->hold_time = *(const float *)(anim + SJ_ANIM_WIN_OFF_TIME);
  entry->while_paused = allow;
  ReleaseSRWLockExclusive(&g_playback_lock);
}

static void sj_anim_pause_hook(void *component, uint8_t paused)
{
  g_orig_anim_pause(component, paused);
  sj_playback_publish(component, 0);
}

static void sj_anim_speed_hook(void *component, float rate)
{
  g_orig_anim_speed(component, rate);
  sj_playback_publish(component, 0);
}

static void sj_anim_while_paused_hook(void *component, uint8_t allowed)
{
  g_orig_anim_while_paused(component, allowed);
  sj_playback_publish(component, 0);
}

/* Replicated playback can change without a Lua setter. */
static void sj_anim_read_hook(void *component, void *stream)
{
  const uint8_t *anim = (const uint8_t *)component;
  g_orig_anim_read(component, stream);
  /* A time-only packet can skip the drawable refresh. Once paused, the
     next tick cannot repair it. Mirror the engine's normal time copy on
     the simulation thread, leaving simulation time and dirty bits alone. */
  if (anim[SJ_ANIM_WIN_OFF_PAUSED] && sj_tween_is_currently_enabled()) {
    uint8_t *drawable = *(uint8_t *const *)(anim + SJ_ANIM_WIN_OFF_DRAWABLE);
    if (drawable)
      memcpy(drawable + SJ_DRAWABLE_ANIM_WIN_OFF_TIME,
             anim + SJ_ANIM_WIN_OFF_TIME, sizeof(float));
  }
  sj_playback_publish(component, 0);
}

static void *sj_anim_release_hook(void *component, unsigned flags)
{
  sj_playback_publish(component, 1);
  return g_orig_anim_release(component, flags);
}

static int sj_install_anim_playback(void)
{
  const SjWin64ClientRvas *c = g_cli_rvas;
  const SjRenderCheck *pause = &sj_anim_tween_checks[SJ_CHECK_ANIM_TWEEN_FN_ANIM_SET_PAUSED];
  const SjRenderCheck *speed = &sj_anim_tween_checks[SJ_CHECK_ANIM_TWEEN_FN_ANIM_SET_DTMULT];
  const SjRenderCheck *allow = &sj_anim_tween_checks[SJ_CHECK_ANIM_TWEEN_ANIM_WHILE_PAUSED];
  uintptr_t orig;
  if (!sj_opt_verify_vtable_slot(c->vtbl_comp_animstate, 20, c->anim_read_playback, "AnimState::Deserialize") ||
      !sj_opt_patch_vtable_slot(c->vtbl_comp_animstate, 0, c->anim_release,
                                (uintptr_t)sj_anim_release_hook, &orig, "AnimState::~AnimState"))
    return 0;
  g_orig_anim_release = (void *(*)(void *, unsigned))orig;
  if (!sj_opt_patch_vtable_slot(c->vtbl_comp_animstate, 20, c->anim_read_playback,
                                (uintptr_t)sj_anim_read_hook, &orig, "AnimState::Deserialize"))
    return 0;
  g_orig_anim_read = (void (*)(void *, void *))orig;
  if (!sj_opt_install_detour(pause->rva, pause->sig, sizeof(pause->sig),
                             SJ_WCLI_STOLEN_FN_ANIM_SET_PAUSED,
                             (uintptr_t)sj_anim_pause_hook, &orig, pause->name))
    return 0;
  g_orig_anim_pause = (void (*)(void *, uint8_t))orig;
  if (!sj_opt_install_detour(speed->rva, speed->sig, sizeof(speed->sig),
                             SJ_WCLI_STOLEN_FN_ANIM_SET_DTMULT,
                             (uintptr_t)sj_anim_speed_hook, &orig, speed->name))
    return 0;
  g_orig_anim_speed = (void (*)(void *, float))orig;
  if (!sj_opt_install_detour(allow->rva, allow->sig, sizeof(allow->sig),
                             SJ_WCLI_STOLEN_ANIM_WHILE_PAUSED,
                             (uintptr_t)sj_anim_while_paused_hook, &orig, allow->name))
    return 0;
  g_orig_anim_while_paused = (void (*)(void *, uint8_t))orig;
  return 1;
}

#endif
