/* Unit tests for chrono_engine P0: ce_core/event/timeline/log.
   Build: gcc -O2 -I../engine test_engine.c ../engine/chrono_engine.c -o test_engine */
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "chrono_engine.h"

static int fails;
#define CHECK(cond) do { if (!(cond)) { \
    printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); fails++; } } while (0)

static void test_clock(void)
{
    CE_Clock c; ce_clock_init(&c, 60);
    /* 1/60s in ns (truncated step 16666666) -> exactly 1 tick */
    CHECK(ce_clock_advance(&c, 16666666ull, 5) == 1);
    CHECK(ce_clock_tick(&c) == 1);
    /* half a step twice -> 1 tick total, remainder kept */
    CHECK(ce_clock_advance(&c, 8333333ull, 5) == 0);
    CHECK(ce_clock_advance(&c, 8333333ull, 5) == 1);
    /* huge lag: capped, excess recorded as dropped, not absorbed */
    CHECK(ce_clock_advance(&c, 1000000000ull, 5) == 5);
    CHECK(c.dropped_ticks == 55); /* 60 whole steps in 1s - 5 run */
    /* step + stop + reset */
    CHECK(ce_clock_step(&c) == 8);
    ce_clock_stop(&c);
    CHECK(ce_clock_step(&c) == 8);
    CHECK(ce_clock_advance(&c, 16666666ull, 5) == 0);
    ce_clock_reset(&c);
    CHECK(ce_clock_tick(&c) == 0 && c.dropped_ticks == 0 && c.running);
}

static uint16_t seen[512]; static int seen_n;
static void on_event(void *u, const CE_Event *e)
{ (void)u; seen[seen_n++] = e->type; }

static void test_event(void)
{
    CE_EventQueue q; ce_event_queue_init(&q);
    CE_Event e; memset(&e, 0, sizeof e);
    /* out-of-order ticks dispatch in (tick, sequence) order */
    e.tick = 10; e.type = 1; CHECK(ce_event_push(&q, &e));
    e.tick = 5;  e.type = 2; CHECK(ce_event_push(&q, &e));
    e.tick = 5;  e.type = 3; CHECK(ce_event_push(&q, &e));
    e.tick = 99; e.type = 4; CHECK(ce_event_push(&q, &e));
    seen_n = 0;
    CHECK(ce_event_dispatch(&q, 10, on_event, NULL) == 3);
    CHECK(seen_n == 3 && seen[0] == 2 && seen[1] == 3 && seen[2] == 1);
    CHECK(ce_event_depth(&q) == 1); /* future event stays */
    /* full queue: low priority dropped, high priority evicts lowest */
    ce_event_queue_reset(&q);
    e.tick = 0; e.priority = 1;
    for (int i = 0; i < CE_EVENT_QUEUE_MAX; i++) { e.type = 10; ce_event_push(&q, &e); }
    e.type = 11; e.priority = 1; CHECK(ce_event_push(&q, &e) == 0);
    e.type = 12; e.priority = 9; CHECK(ce_event_push(&q, &e) == 1);
    CHECK(q.dropped == 2);
    seen_n = 0;
    CHECK(ce_event_dispatch(&q, 0, on_event, NULL) == CE_EVENT_QUEUE_MAX);
    int hi = 0; for (int i = 0; i < seen_n; i++) if (seen[i] == 12) hi++;
    CHECK(hi == 1);
}

static uint32_t tl_seen[64]; static int tl_n;
static void on_tl(void *u, uint32_t id, uint64_t tick)
{ (void)u; (void)tick; tl_seen[tl_n++] = id; }

static void test_timeline(void)
{
    CE_Timeline tl; ce_timeline_init(&tl);
    CE_TimelineEntry a = {480, 480, 1, CE_TL_ONCE, 0, 0};
    CE_TimelineEntry b = {900, 1440, 2, CE_TL_INTERVAL, 0, 0};
    CE_TimelineEntry r = {100, 142, 3, CE_TL_REPEAT, 0, 0}; /* period 42 */
    CHECK(ce_timeline_add(&tl, &a) && ce_timeline_add(&tl, &b) &&
          ce_timeline_add(&tl, &r));
    tl_n = 0;
    for (uint64_t t = 0; t <= 1500; t++) ce_timeline_update(&tl, t, on_tl, NULL);
    int c1 = 0, c2 = 0, c3 = 0;
    for (int i = 0; i < tl_n; i++)
        if (tl_seen[i] == 1) c1++; else if (tl_seen[i] == 2) c2++; else c3++;
    CHECK(c1 == 1);                 /* once, exactly once */
    CHECK(c2 == 2);                 /* interval start + end */
    CHECK(c3 == 34);                /* 100,142,...,1486 */
    /* same-tick double call does not refire */
    tl_n = 0; ce_timeline_update(&tl, 1500, on_tl, NULL);
    ce_timeline_update(&tl, 1500, on_tl, NULL);
    CHECK(tl_n == 0);
    /* reset re-arms for the next loop */
    ce_timeline_reset(&tl); tl_n = 0;
    ce_timeline_update(&tl, 480, on_tl, NULL);
    CHECK(tl_n >= 1 && tl_seen[tl_n - 1] == 1);
    /* capacity */
    CE_Timeline big; ce_timeline_init(&big);
    int ok = 0; for (int i = 0; i < CE_TIMELINE_MAX + 5; i++) ok += ce_timeline_add(&big, &a);
    CHECK(ok == CE_TIMELINE_MAX);
}

static void test_log(void)
{
    CE_Log log;
    CHECK(ce_log_open(&log, NULL, CE_LOG_TICKS) == 0); /* disabled no-op */
    CE_Diagnostics d; memset(&d, 0, sizeof d);
    ce_log_tick(&log, &d); ce_log_close(&log);          /* must not crash */
    const char *p = "test_engine_log.csv";
    CHECK(ce_log_open(&log, p, CE_LOG_TICKS | CE_LOG_ENTITIES | CE_LOG_EVENTS) == 1);
    d.tick = 42; d.state_id = 3; d.movement_tick = 180.5f;
    d.player_pos[0] = 1; d.camera_pos[2] = 61.2f; d.camera_speed = 0.181f;
    ce_log_tick(&log, &d);
    CE_Entity en; memset(&en, 0, sizeof en);
    en.id = 7; en.type = 2; en.active = 1; en.health = 100;
    en.position[0] = -5; en.position[2] = 80;
    ce_log_entity(&log, 42, &en);
    CE_Event ev; memset(&ev, 0, sizeof ev);
    ev.tick = 42; ev.type = 9; ev.priority = 5;
    ce_log_event(&log, &ev);
    ce_log_close(&log);
    FILE *f = fopen(p, "r"); CHECK(f != NULL);
    char buf[4096]; size_t n = fread(buf, 1, sizeof buf - 1, f); buf[n] = 0;
    fclose(f); remove(p);
    CHECK(strstr(buf, "tick,42,3,180.500") != NULL);
    CHECK(strstr(buf, "ent,42,7,2,0,1,100.00,-5.000") != NULL);
    CHECK(strstr(buf, "ev,42,0,9,5") != NULL);
}

CE_AudioCommand *g_due; int *g_dn;
static void on_audio(void *u, const CE_AudioCommand *c)
{ (void)u; g_due[(*g_dn)++] = *c; }

static void test_audio(void)
{
    /* absolute tick->sample: 22050/60 alternates 367/368, no drift */
    CHECK(ce_tick_to_sample(0, 22050, 60) == 0);
    CHECK(ce_tick_to_sample(1, 22050, 60) == 367);
    CHECK(ce_tick_to_sample(2, 22050, 60) == 735);
    CHECK(ce_tick_to_sample(60, 22050, 60) == 22050);
    CHECK(ce_tick_to_sample(4500, 48000, 60) == 3600000);
    CE_AudioQueue q; ce_audio_queue_init(&q);
    CE_AudioCommand c; memset(&c, 0, sizeof c);
    c.sample_position = 800; c.sound_id = 1; c.priority = 1;
    CHECK(ce_audio_push(&q, &c));
    c.sample_position = 0; c.sound_id = 2; CHECK(ce_audio_push(&q, &c));
    c.sample_position = 800; c.sound_id = 3; CHECK(ce_audio_push(&q, &c));
    /* due order: (sample, sequence) */
    CE_AudioCommand due[4]; int dn = 0;
    /* consume via callback into due[] through a file-scope shim below */
    extern CE_AudioCommand *g_due; extern int *g_dn;
    g_due = due; g_dn = &dn;
    CHECK(ce_audio_consume_due(&q, 800, on_audio, NULL) == 3);
    CHECK(dn == 3 && due[0].sound_id == 2 && due[1].sound_id == 1
          && due[2].sound_id == 3);
    CHECK(ce_audio_depth(&q) == 0);
    /* full queue: low priority dropped, high evicts lowest */
    ce_audio_queue_reset(&q);
    c.sample_position = 0; c.priority = 1; c.sound_id = 10;
    for (int i = 0; i < CE_AUDIO_QUEUE_MAX; i++) ce_audio_push(&q, &c);
    c.sound_id = 11; CHECK(ce_audio_push(&q, &c) == 0);
    c.sound_id = 12; c.priority = 9; CHECK(ce_audio_push(&q, &c) == 1);
    CHECK(q.dropped == 2);
    /* mixer: free voice first, then steal earliest-ending */
    CE_AudioMixer m; ce_audio_mixer_init(&m, 2);
    CE_AudioCommand p; memset(&p, 0, sizeof p);
    p.sample_position = 0;
    CHECK(ce_audio_mixer_play(&m, &p, 1000) == 0);
    CHECK(ce_audio_mixer_play(&m, &p, 500) == 1);
    p.sample_position = 100;
    CHECK(ce_audio_mixer_play(&m, &p, 100) == 1); /* steals, ends sooner */
    CHECK(m.stolen == 1 && m.assigned == 3);
    p.sample_position = 5000;
    CHECK(ce_audio_mixer_play(&m, &p, 100) == 0); /* free again */
    CHECK(m.stolen == 1);
}

static void test_input(void)
{
    CE_InputSystem in; ce_input_init(&in);
    enum { ACT_LEFT = 1, ACT_FIRE = 2, ACT_BOOST = 4 };
    ce_input_map(&in, 15, ACT_LEFT);   /* raw bit 15 -> left */
    ce_input_map(&in, 0, ACT_FIRE);
    ce_input_map(&in, 1, ACT_FIRE);    /* two raw bits, one action */
    ce_input_map(&in, 5, ACT_BOOST);
    CE_InputFrame f;
    ce_input_build_frame(&in, 0, 0, &f);
    CHECK(f.held == 0 && f.pressed == 0);
    ce_input_build_frame(&in, 1, (1u << 15) | 1u, &f);
    CHECK(ce_input_down(&f, ACT_LEFT) && ce_input_pressed(&f, ACT_FIRE));
    ce_input_build_frame(&in, 2, (1u << 15) | 2u, &f); /* fire still held */
    CHECK(ce_input_down(&f, ACT_FIRE) && !ce_input_pressed(&f, ACT_FIRE));
    CHECK(!ce_input_released(&f, ACT_LEFT));
    ce_input_build_frame(&in, 3, 0, &f);
    CHECK(ce_input_released(&f, ACT_LEFT) && ce_input_released(&f, ACT_FIRE));
    /* tap between updates: pressed+released edges, never held */
    ce_input_build_frame_edges(&in, 4, 0, 1u << 5, 1u << 5, &f);
    CHECK(!ce_input_down(&f, ACT_BOOST) && ce_input_pressed(&f, ACT_BOOST)
          && ce_input_released(&f, ACT_BOOST));
}

static void test_particle(void)
{
    CE_ParticleSystem ps; ce_particles_init(&ps, 12345);
    CE_ParticleDesc d; memset(&d, 0, sizeof d);
    d.position[0] = 1; d.velocity[0] = 0.5f; d.lifetime_ticks = 10;
    d.size = 1; d.seed = 7; d.type = 1; d.color = 0xFFFFFFFF;
    int s0 = ce_particles_emit(&ps, &d);
    CHECK(s0 == 0 && ce_particles_active_count(&ps) == 1);
    for (int i = 0; i < 9; i++) ce_particles_update(&ps);
    CHECK(ps.items[0].active && ps.items[0].position[0] == 1 + 4.5f);
    ce_particles_update(&ps); /* age 10 = lifetime -> dies */
    CHECK(!ps.items[0].active && ce_particles_active_count(&ps) == 0);
    /* immortal ambient particle never dies */
    d.lifetime_ticks = 0; d.velocity[0] = 0;
    CHECK(ce_particles_emit(&ps, &d) == 0);
    for (int i = 0; i < 1000; i++) ce_particles_update(&ps);
    CHECK(ps.items[0].active);
    /* determinism: same system seed + desc -> same jittered velocity */
    CE_ParticleSystem a, b;
    ce_particles_init(&a, 999); ce_particles_init(&b, 999);
    d.lifetime_ticks = 100; d.spread = 2.0f; d.seed = 42;
    ce_particles_emit(&a, &d); ce_particles_emit(&b, &d);
    CHECK(a.items[0].velocity[0] == b.items[0].velocity[0]
          && a.items[0].velocity[1] == b.items[0].velocity[1]);
    CHECK(a.items[0].velocity[0] != 0.0f || a.items[0].velocity[1] != 0.0f);
    /* full of immortal -> emit fails; finite oldest recycled */
    CE_ParticleSystem full; ce_particles_init(&full, 1);
    d.spread = 0; d.lifetime_ticks = 0;
    for (int i = 0; i < CE_PARTICLE_MAX; i++) ce_particles_emit(&full, &d);
    CHECK(ce_particles_active_count(&full) == CE_PARTICLE_MAX);
    CHECK(ce_particles_emit(&full, &d) == -1);
    full.items[3].lifetime_ticks = 100; full.items[3].age_ticks = 50;
    CHECK(ce_particles_emit(&full, &d) == 3 && full.recycled == 1);
    /* rng determinism */
    uint32_t r1 = 77, r2 = 77;
    CHECK(ce_rng_next(&r1) == ce_rng_next(&r2) && r1 == r2);
    CHECK(ce_hash_frand(5) == ce_hash_frand(5));
}

static void test_overlay(void)
{
    CE_Overlay ov; CE_OverlayConfig cfg = {1, 1, 1, 1, 1};
    ce_overlay_configure(&ov, &cfg);
    CHECK(ce_overlay_enabled(&ov));
    CE_Diagnostics d; memset(&d, 0, sizeof d);
    d.tick = 1900; d.camera_speed = 0.181f;
    d.entity_count = 10; d.particle_count = 260;
    char buf[96];
    ce_overlay_format(&ov, &d, "LVL", 60, buf, sizeof buf);
    CHECK(strstr(buf, "F1900") != NULL);
    CHECK(strstr(buf, "00:00:31.667") != NULL); /* 1900/60 s */
    CHECK(strstr(buf, "FF40") != NULL);
    CHECK(strstr(buf, "LVL") != NULL && strstr(buf, "PRT 260") != NULL);
    d.tick = 4499;
    ce_overlay_format(&ov, &d, "END", 60, buf, sizeof buf);
    CHECK(strstr(buf, "F4499") != NULL && strstr(buf, "00:01:14.983") != NULL);
    CE_OverlayRect rects[2048];
    uint32_t n = ce_overlay_text_rects(buf, 2, 2, 1, 0xFFFFFFFF,
                                       rects, 2048);
    CHECK(n > 50);
    int inb = 1;
    for (uint32_t i = 0; i < n; i++)
        if (rects[i].x < 0 || rects[i].x >= 256 || rects[i].y < 0
            || rects[i].y >= 224) inb = 0;
    CHECK(inb);
    /* pixel draw: bar black, some white text pixels, rest untouched */
    static uint32_t px[256 * 224];
    for (int i = 0; i < 256 * 224; i++) px[i] = 0xFF112233;
    d.tick = 1900;
    ce_overlay_draw_pixels(&ov, &d, "LVL", 60, px, 256, 224);
    int white = 0, black = 0;
    for (int i = 0; i < 256 * 224; i++) {
        if (px[i] == 0xFFFFFFFF) white++;
        if (px[i] == 0xFF000000) black++;
    }
    CHECK(white > 20 && black > 1000);
    CHECK(px[0] == 0xFF112233);
    CE_OverlayConfig off = {0, 0, 0, 0, 0};
    ce_overlay_configure(&ov, &off);
    CHECK(!ce_overlay_enabled(&ov));
}

static void test_keyframe(void)
{
    CE_Keyframe kf; ce_keyframe_init(&kf);
    char label[24];
    CHECK(ce_keyframe_add(&kf, 240, "title"));
    CHECK(ce_keyframe_add(&kf, 1900, "level"));
    ce_keyframe_on_segment_boundary(&kf, 1);
    ce_keyframe_on_event(&kf, 111);
    CHECK(ce_keyframe_check(&kf, 240, 0, 0, label)
          && strcmp(label, "title") == 0);
    CHECK(!ce_keyframe_check(&kf, 240, 1, 111, label)); /* same tick dedup */
    CHECK(!ce_keyframe_check(&kf, 241, 0, 0, label));
    CHECK(ce_keyframe_check(&kf, 480, 1, 0, label)
          && strcmp(label, "boundary") == 0);
    CHECK(ce_keyframe_check(&kf, 3880, 0, 111, label)
          && strcmp(label, "event") == 0);
    ce_keyframe_set_interval(&kf, 900);
    CHECK(ce_keyframe_check(&kf, 900, 0, 0, label)
          && strcmp(label, "interval") == 0);
    CHECK(kf.captured == 4);
    /* capacity */
    CE_Keyframe big; ce_keyframe_init(&big);
    int ok = 0;
    for (int i = 0; i < CE_KEYFRAME_MAX + 3; i++)
        ok += ce_keyframe_add(&big, (uint64_t)i, "m");
    CHECK(ok == CE_KEYFRAME_MAX);
}

/* ---- P2: ce_state ---- */
static char st_trace[128];
static CE_StateMachine *st_sm;
static void st_enter(void *u, CE_StateID from, uint64_t tick)
{ char b[32]; snprintf(b, sizeof b, "enter%u<%u@%llu;", *(int *)u, from,
                       (unsigned long long)tick); strcat(st_trace, b); }
static void st_exit(void *u, CE_StateID to, uint64_t tick)
{ char b[32]; (void)tick; snprintf(b, sizeof b, "exit%u>%u;", *(int *)u, to);
  strcat(st_trace, b); }
static void st_update_req(void *u, uint64_t tick)
{ (void)u; (void)tick; ce_state_request(st_sm, 2); } /* self-replace */

static void test_state(void)
{
    CE_StateMachine sm; ce_state_init(&sm); st_sm = &sm;
    int a = 1, b = 2;
    CE_StateOps ops_a = {st_enter, st_update_req, NULL, st_exit};
    CE_StateOps ops_b = {st_enter, NULL, NULL, st_exit};
    CHECK(ce_state_register(&sm, 1, &ops_a, &a));
    CHECK(ce_state_register(&sm, 2, &ops_b, &b));
    CHECK(!ce_state_register(&sm, 0, &ops_a, &a));      /* id 0 reserved */
    CHECK(ce_state_current(&sm) == 0);
    st_trace[0] = 0;
    ce_state_request(&sm, 1);
    CHECK(ce_state_current(&sm) == 0);                  /* deferred */
    CHECK(ce_state_pending(&sm) == 1);
    CHECK(ce_state_commit(&sm, 0) == 1);
    CHECK(ce_state_current(&sm) == 1);
    CHECK(strcmp(st_trace, "enter1<0@0;") == 0);
    /* request from inside update applies only at commit (tick boundary) */
    ce_state_update(&sm, 10);
    CHECK(ce_state_current(&sm) == 1 && ce_state_pending(&sm) == 2);
    CHECK(ce_state_ticks_in(&sm, 10) == 10);
    CHECK(ce_state_commit(&sm, 11) == 1);
    CHECK(strcmp(st_trace, "enter1<0@0;exit1>2;enter2<1@11;") == 0);
    CHECK(sm.transitions == 2);
    /* same-state request is a no-op, unregistered is rejected */
    ce_state_request(&sm, 2);
    CHECK(ce_state_commit(&sm, 12) == 0 && sm.transitions == 2);
    ce_state_request(&sm, 99);
    CHECK(ce_state_commit(&sm, 13) == 0 && sm.rejected == 1);
    CHECK(ce_state_current(&sm) == 2);
    /* reset keeps registrations, clears current */
    ce_state_reset(&sm);
    CHECK(ce_state_current(&sm) == 0 && ce_state_is_registered(&sm, 1));
    ce_state_request(&sm, 1);
    CHECK(ce_state_commit(&sm, 0) == 1 && ce_state_current(&sm) == 1);
}

/* ---- P2: ce_entity ---- */
static int ent_seen;
static void on_ent(void *u, const CE_Entity *e)
{ (void)u; (void)e; ent_seen++; }

static void test_entity(void)
{
    CE_World w; ce_world_init(&w);
    CE_EntityID p = ce_entity_create(&w, 1, 1, 100);
    CE_EntityID e1 = ce_entity_create(&w, 3, -1, 50);
    CHECK(p != 0 && e1 != 0 && p != e1);
    CHECK(ce_entity_active_count(&w) == 2);
    CE_Entity *pe = ce_entity_get(&w, p);
    CHECK(pe && pe->type == 1 && pe->team == 1 && pe->scale[0] == 1.0f);
    pe->velocity[2] = 0.5f;
    ce_world_update(&w); ce_world_update(&w);
    CHECK(pe->position[2] == 1.0f);
    /* dormant entity: not counted/visited, slot not reused, id valid */
    ce_entity_set_active(&w, e1, 0);
    CHECK(ce_entity_active_count(&w) == 1);
    CHECK(ce_entity_get(&w, e1) != NULL);
    ent_seen = 0; ce_world_foreach(&w, on_ent, NULL);
    CHECK(ent_seen == 1);
    ent_seen = 0; ce_world_foreach_all(&w, on_ent, NULL);
    CHECK(ent_seen == 2);        /* dormant still visited for logging */
    CE_EntityID e2 = ce_entity_create(&w, 3, -1, 50);
    CHECK(e2 != e1 && ce_entity_get(&w, e1)->type == 3);
    ce_entity_set_active(&w, e1, 1);
    CHECK(ce_entity_active_count(&w) == 3);
    /* destroy + reuse: stale id must not resolve to the new tenant */
    CHECK(ce_entity_destroy(&w, e1) == 1);
    CHECK(ce_entity_destroy(&w, e1) == 0);              /* already gone */
    CHECK(ce_entity_get(&w, e1) == NULL);
    CE_EntityID e3 = ce_entity_create(&w, 4, -1, 1000);
    CHECK(e3 != 0 && e3 != e1);
    CHECK(ce_entity_get(&w, e1) == NULL);               /* generation guard */
    ce_entity_set_active(&w, e1, 0);                    /* stale: no-op */
    CHECK(ce_entity_get(&w, e3)->active == 1);
    CHECK(ce_entity_get(&w, 0) == NULL);
    /* capacity */
    CE_World big; ce_world_init(&big);
    int made = 0;
    while (ce_entity_create(&big, 1, 0, 1)) made++;
    CHECK(made == CE_ENTITY_MAX);
    CHECK(ce_entity_active_count(&big) == CE_ENTITY_MAX);
    /* reset invalidates every outstanding id */
    ce_world_reset(&big);
    CHECK(ce_entity_active_count(&big) == 0);
    CE_EntityID again = ce_entity_create(&big, 1, 0, 1);
    CHECK(again != 0);
    ce_world_reset(&w);
    CHECK(ce_entity_get(&w, p) == NULL && ce_entity_active_count(&w) == 0);
}

/* ---- P2: ce_score ---- */
static void test_score(void)
{
    CE_ScoreBoard s; ce_score_reset(&s);
    ce_score_record_shot(&s); ce_score_record_shot(&s);
    ce_score_record_shot(&s); ce_score_record_shot(&s);
    ce_score_record_hit(&s); ce_score_record_hit(&s);
    CHECK(ce_score_accuracy(&s) == 0.5f);
    ce_score_record_kill(&s, 1200);
    ce_score_record_kill(&s, 1200);
    ce_score_add(&s, 500, CE_SCORE_HIT);
    ce_score_add(&s, 100000, CE_SCORE_BONUS);
    CHECK(s.score == 102900 && s.kills == 2 && s.combo == 2
          && s.max_combo == 2);
    CHECK(s.by_reason[CE_SCORE_KILL] == 2400);
    CHECK(s.by_reason[CE_SCORE_BONUS] == 100000);
    ce_score_break_combo(&s);
    CHECK(s.combo == 0 && s.max_combo == 2);
    ce_score_record_kill(&s, 100);
    CHECK(s.combo == 1 && s.max_combo == 2);
    CHECK(ce_score_kill_rate(&s, 6) == 0.5f);
    CHECK(ce_score_kill_rate(&s, 0) == 0.0f);
    /* penalty floors at zero, ledger keeps the raw reason total */
    ce_score_add(&s, -999999, CE_SCORE_PENALTY);
    CHECK(s.score == 0 && s.by_reason[CE_SCORE_PENALTY] == -999999);
    ce_score_reset(&s);
    CHECK(s.score == 0 && s.kills == 0 && ce_score_accuracy(&s) == 0.0f);
}

/* ---- P2: ce_level ---- */
static CE_LevelEvent lv_seen[64]; static int lv_n;
static void on_level(void *u, const CE_LevelEvent *e)
{ (void)u; lv_seen[lv_n++] = *e; }

static void test_level(void)
{
    CE_Level lv; ce_level_init(&lv);
    CE_LevelSegment s0 = {"title", 0, 480, 1};
    CE_LevelSegment s1 = {"level", 480, 900, 2};
    CE_LevelSegment bad = {"bad", 800, 1000, 3};        /* overlaps s1 */
    CE_LevelSegment empty = {"empty", 900, 900, 3};
    CHECK(ce_level_add_segment(&lv, &s0));
    CHECK(ce_level_add_segment(&lv, &s1));
    CHECK(!ce_level_add_segment(&lv, &bad));
    CHECK(!ce_level_add_segment(&lv, &empty));
    CE_Wave wv; memset(&wv, 0, sizeof wv);
    wv.trigger_tick = 500; wv.enemy_type = 7; wv.count = 3;
    CHECK(ce_level_add_wave(&lv, &wv));
    wv.trigger_tick = 600; wv.enemy_type = 8; wv.count = 9; /* > spawn table */
    CHECK(!ce_level_add_wave(&lv, &wv));
    wv.count = 2;
    CHECK(ce_level_add_wave(&lv, &wv));
    CHECK(ce_level_add_checkpoint(&lv, 700, 42));
    CHECK(ce_level_duration(&lv) == 900);
    CHECK(ce_level_segment_at(&lv, 0) == 0);
    CHECK(ce_level_segment_at(&lv, 479) == 0);
    CHECK(ce_level_segment_at(&lv, 480) == 1);
    CHECK(ce_level_segment_at(&lv, 900) == -1);
    CHECK(ce_level_is_boundary(&lv, 480) && !ce_level_is_boundary(&lv, 481));
    CHECK(ce_level_progress(&lv, 480) == 0.0f);
    CHECK(ce_level_progress(&lv, 690) == 0.5f);
    /* full run: segment, wave, wave, checkpoint in tick order */
    lv_n = 0;
    for (uint64_t t = 0; t < 900; t++) ce_level_update(&lv, t, 0, on_level, NULL);
    CHECK(lv_n == 5);
    CHECK(lv_seen[0].kind == CE_LEVEL_EVENT_SEGMENT && lv_seen[0].id == 1);
    CHECK(lv_seen[1].kind == CE_LEVEL_EVENT_SEGMENT && lv_seen[1].tick == 480);
    CHECK(lv_seen[2].kind == CE_LEVEL_EVENT_WAVE && lv_seen[2].id == 7);
    CHECK(lv_seen[3].kind == CE_LEVEL_EVENT_WAVE && lv_seen[3].tick == 600);
    CHECK(lv_seen[4].kind == CE_LEVEL_EVENT_CHECKPOINT && lv_seen[4].id == 42);
    CHECK(lv.waves_fired == 2 && lv.checkpoints_hit == 1);
    /* no refire on later ticks; reset re-arms for the next loop */
    ce_level_update(&lv, 900, 0, on_level, NULL);
    CHECK(lv_n == 5);
    ce_level_reset(&lv); lv_n = 0;
    ce_level_update(&lv, 0, 0, on_level, NULL);
    CHECK(lv_n == 1 && lv_seen[0].kind == CE_LEVEL_EVENT_SEGMENT);
    /* tick jump fires everything missed, in table order */
    ce_level_reset(&lv); lv_n = 0;
    ce_level_update(&lv, 899, 0, on_level, NULL);
    CHECK(lv_n == 5 && lv.current_segment == 1);
    /* active cap defers waves instead of dropping them */
    ce_level_reset(&lv); lv_n = 0;
    ce_level_set_max_active(&lv, 3);
    ce_level_update(&lv, 500, 3, on_level, NULL);       /* at cap: defer */
    CHECK(lv.waves_fired == 0 && lv.waves_deferred == 1);
    ce_level_update(&lv, 501, 0, on_level, NULL);       /* capacity frees */
    CHECK(lv.waves_fired == 1);
    /* wave fired in the same update counts against the cap */
    ce_level_reset(&lv);
    ce_level_update(&lv, 600, 1, on_level, NULL);
    CHECK(lv.waves_fired == 1 && lv.waves_deferred >= 1);
}

int main(void)
{
    test_clock(); test_event(); test_timeline(); test_log();
    test_audio(); test_input(); test_particle(); test_overlay();
    test_keyframe();
    test_state(); test_entity(); test_score(); test_level();
    printf(fails ? "test_engine: %d FAIL\n" : "test_engine: ALL PASS\n", fails);
    return fails ? 1 : 0;
}
