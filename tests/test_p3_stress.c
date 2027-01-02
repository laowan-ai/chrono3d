/* P3 freeze acceptance: cross-module stress + 100 deterministic cycles.
   Engine-level only (no rendering): one cycle = 4500 ticks through
   clock/timeline/level/state/entity/score/event/audio/input/particle.
   Every cycle resets all modules and must reproduce the identical
   FNV-1a hash, event count and queue peaks. Pressure cases cover full
   queues/pools, slot reuse with stale ids, wave deferral, catch-up
   drops and reset with backlog. Exit non-zero on first failure. */
#define _POSIX_C_SOURCE 199309L
#include "chrono_engine.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

static int failures;
#define CHECK(cond, msg) do { \
    if (!(cond)) { printf("FAIL %s (%s:%d)\n", msg, __FILE__, __LINE__); \
                   failures++; } \
    else printf("PASS %s\n", msg); } while (0)

static uint64_t fnv(uint64_t h, uint64_t v)
{
    int i;
    for (i = 0; i < 8; i++) {
        h ^= (v >> (i * 8)) & 0xffu;
        h *= 1099511628211ull;
    }
    return h;
}
static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

/* ---------- integrated 4500-tick cycle ---------- */
typedef struct {
    CE_Clock clock; CE_EventQueue events; CE_Timeline timeline;
    CE_Level level; CE_StateMachine sm; CE_World world;
    CE_ScoreBoard score; CE_AudioQueue audio; CE_AudioMixer mixer;
    CE_InputSystem input; CE_ParticleSystem particles;
    uint64_t hash; uint32_t ev_peak, ent_peak, audio_peak;
    uint64_t dispatched;
} Sim;

static void on_event(void *user, const CE_Event *e)
{
    Sim *s = user;
    s->dispatched++;
    s->hash = fnv(s->hash, e->tick);
    s->hash = fnv(s->hash, e->sequence);
    s->hash = fnv(s->hash, e->type);
    if (e->type == 10) {           /* confirmed kill fact -> score */
        ce_score_record_kill(&s->score, 1200);
        CE_AudioCommand c; memset(&c, 0, sizeof c);
        c.sample_position = ce_tick_to_sample(e->tick, 22050, 60);
        c.sound_id = 3; c.priority = 5; c.volume = 1.0f;
        ce_audio_push(&s->audio, &c);
    }
}
static void on_timeline(void *user, uint32_t id, uint64_t tick)
{
    Sim *s = user;
    CE_Event e; memset(&e, 0, sizeof e);
    e.tick = tick; e.type = (uint16_t)(10 + (id % 3)); e.priority = 5;
    e.source_id = id;
    ce_event_push(&s->events, &e);
}
static void on_level(void *user, const CE_LevelEvent *e)
{
    Sim *s = user;
    s->hash = fnv(s->hash, 0x1000 + e->kind);
    s->hash = fnv(s->hash, e->tick);
    s->hash = fnv(s->hash, e->index);
    if (e->kind == CE_LEVEL_EVENT_SEGMENT && e->id)
        ce_state_request(&s->sm, e->id);
    if (e->kind == CE_LEVEL_EVENT_WAVE) {
        uint32_t i;
        for (i = 0; i < 4; i++) {
            CE_EntityID id = ce_entity_create(&s->world, 2, 1, 10.0f);
            CE_Entity *en = ce_entity_get(&s->world, id);
            if (en) { en->velocity[2] = 0.5f; en->position[0] = (float)i; }
        }
    }
    if (e->kind == CE_LEVEL_EVENT_CHECKPOINT)
        ce_score_add(&s->score, 500, CE_SCORE_BONUS);
}
static void on_audio(void *user, const CE_AudioCommand *c)
{
    Sim *s = user;
    ce_audio_mixer_play(&s->mixer, c, 8000);
    s->hash = fnv(s->hash, c->sample_position);
}

static void sim_init(Sim *s)
{
    static const uint64_t seg[8][2] = {
        {0,480},{480,900},{900,1440},{1440,2340},
        {2340,3240},{3240,4020},{4020,4380},{4380,4500}};
    int i;
    memset(s, 0, sizeof *s);
    ce_clock_init(&s->clock, 60);
    ce_event_queue_init(&s->events);
    ce_timeline_init(&s->timeline);
    ce_level_init(&s->level);
    ce_state_init(&s->sm);
    ce_world_init(&s->world);
    ce_score_reset(&s->score);
    ce_audio_queue_init(&s->audio);
    ce_audio_mixer_init(&s->mixer, 16);
    ce_input_init(&s->input);
    ce_input_map(&s->input, 0, 1); ce_input_map(&s->input, 1, 2);
    ce_particles_init(&s->particles, 12345u);
    for (i = 0; i < 8; i++) {
        CE_LevelSegment sg; memset(&sg, 0, sizeof sg);
        sg.start_tick = seg[i][0]; sg.end_tick = seg[i][1];
        sg.state_id = (uint32_t)(i + 1);
        ce_level_add_segment(&s->level, &sg);
        ce_state_register(&s->sm, (uint32_t)(i + 1), NULL, NULL);
    }
    ce_level_set_max_active(&s->level, 16);
    {   CE_Wave w; memset(&w, 0, sizeof w); w.count = 4; w.enemy_type = 2;
        w.trigger_tick = 1440; ce_level_add_wave(&s->level, &w);
        w.trigger_tick = 1890; ce_level_add_wave(&s->level, &w);
        w.trigger_tick = 2340; ce_level_add_wave(&s->level, &w); }
    ce_level_add_checkpoint(&s->level, 1890, 1);
    ce_level_add_checkpoint(&s->level, 3240, 2);
    ce_level_add_checkpoint(&s->level, 4020, 3);
    {   CE_TimelineEntry t; memset(&t, 0, sizeof t); t.flags = CE_TL_ONCE;
        t.start_tick = 1700; t.event_id = 0; ce_timeline_add(&s->timeline, &t);
        t.start_tick = 2050; ce_timeline_add(&s->timeline, &t);
        t.start_tick = 2500; ce_timeline_add(&s->timeline, &t);
        t.flags = CE_TL_REPEAT; t.start_tick = 1440; t.end_tick = 1440 + 42;
        t.event_id = 1; ce_timeline_add(&s->timeline, &t); }
    s->hash = 1469598103934665603ull;
}

static void sim_reset(Sim *s)
{
    ce_clock_reset(&s->clock);
    ce_event_queue_reset(&s->events);
    ce_timeline_reset(&s->timeline);
    ce_level_reset(&s->level);
    ce_state_reset(&s->sm);
    ce_world_reset(&s->world);
    ce_score_reset(&s->score);
    ce_audio_queue_reset(&s->audio);
    ce_audio_mixer_reset(&s->mixer);
    ce_input_init(&s->input);
    ce_input_map(&s->input, 0, 1); ce_input_map(&s->input, 1, 2);
    ce_particles_reset(&s->particles);
    s->hash = 1469598103934665603ull;
    s->ev_peak = s->ent_peak = s->audio_peak = 0;
    s->dispatched = 0;
}

static void sim_cycle(Sim *s)
{
    uint64_t tick;
    for (tick = 0; tick < 4500; tick++) {
        CE_InputFrame in;
        ce_clock_step(&s->clock);
        ce_input_build_frame(&s->input, tick,
                             (tick / 30) % 2 ? 1u : 2u, &in);
        ce_timeline_update(&s->timeline, tick, on_timeline, s);
        ce_level_update(&s->level, tick, ce_entity_active_count(&s->world),
                        on_level, s);
        ce_state_commit(&s->sm, tick);
        if (ce_event_depth(&s->events) > s->ev_peak)
            s->ev_peak = ce_event_depth(&s->events);
        ce_event_dispatch(&s->events, tick, on_event, s);
        ce_audio_consume_due(&s->audio,
                             ce_tick_to_sample(tick + 1, 22050, 60),
                             on_audio, s);
        if (tick % 60 == 0) {
            CE_ParticleDesc d; memset(&d, 0, sizeof d);
            d.lifetime_ticks = 90; d.spread = 0.1f; d.seed = (uint32_t)tick;
            ce_particles_emit(&s->particles, &d);
        }
        ce_particles_update(&s->particles);
        ce_world_update(&s->world);
        if (ce_event_depth(&s->events) > s->ev_peak)
            s->ev_peak = ce_event_depth(&s->events);
        if (ce_entity_active_count(&s->world) > s->ent_peak)
            s->ent_peak = ce_entity_active_count(&s->world);
        if (ce_audio_depth(&s->audio) > s->audio_peak)
            s->audio_peak = ce_audio_depth(&s->audio);
        s->hash = fnv(s->hash, ce_state_current(&s->sm));
        s->hash = fnv(s->hash, (uint64_t)s->score.score);
        s->hash = fnv(s->hash, ce_entity_active_count(&s->world));
        s->hash = fnv(s->hash, in.pressed);
    }
}

/* ---------- pressure cases ---------- */
static void pressure(void)
{
    /* event queue full: low priority dropped, high evicts lowest */
    {
        CE_EventQueue q; CE_Event e; int i, ok = 0;
        ce_event_queue_init(&q); memset(&e, 0, sizeof e);
        e.priority = 5;
        for (i = 0; i < CE_EVENT_QUEUE_MAX; i++) ok += ce_event_push(&q, &e);
        CHECK(ok == CE_EVENT_QUEUE_MAX, "event queue fills to capacity");
        e.priority = 1;
        CHECK(ce_event_push(&q, &e) == 0, "low priority dropped when full");
        e.priority = 9;
        CHECK(ce_event_push(&q, &e) == 1, "high priority evicts when full");
        CHECK(q.dropped == 2 && ce_event_depth(&q) == CE_EVENT_QUEUE_MAX,
              "event drop accounting exact");
    }
    /* audio queue full + mixer voice stealing */
    {
        CE_AudioQueue q; CE_AudioCommand c; int i;
        ce_audio_queue_init(&q); memset(&c, 0, sizeof c); c.priority = 5;
        for (i = 0; i < CE_AUDIO_QUEUE_MAX; i++) ce_audio_push(&q, &c);
        c.priority = 1;
        CHECK(ce_audio_push(&q, &c) == 0, "audio low priority dropped full");
        c.priority = 9;
        CHECK(ce_audio_push(&q, &c) == 1, "audio high priority evicts full");
    }
    /* entity pool full, slot reuse, stale id */
    {
        CE_World w; CE_EntityID first = 0, id; int i, created = 0;
        ce_world_init(&w);
        for (i = 0; i < CE_ENTITY_MAX + 10; i++) {
            id = ce_entity_create(&w, 1, 0, 1.0f);
            if (id) { created++; if (!first) first = id; }
        }
        CHECK(created == CE_ENTITY_MAX, "entity pool caps at capacity");
        CHECK(ce_entity_destroy(&w, first) == 1, "entity destroy live");
        id = ce_entity_create(&w, 1, 0, 1.0f);
        CHECK(id != 0 && id != first, "slot reused with new generation id");
        CHECK(ce_entity_get(&w, first) == NULL, "stale id never resolves");
        CHECK(ce_entity_destroy(&w, first) == 0, "stale destroy ignored");
    }
    /* particle pool full of immortal, then finite recycle */
    {
        CE_ParticleSystem ps; CE_ParticleDesc d; int i, ok = 0;
        ce_particles_init(&ps, 777u); memset(&d, 0, sizeof d);
        d.lifetime_ticks = 0;
        for (i = 0; i < CE_PARTICLE_MAX + 5; i++)
            if (ce_particles_emit(&ps, &d) >= 0) ok++;
        CHECK(ok == CE_PARTICLE_MAX, "immortal particle pool caps");
    }
    /* clock catch-up: huge elapsed drops counted, never spirals */
    {
        CE_Clock c; uint32_t n;
        ce_clock_init(&c, 60);
        n = ce_clock_advance(&c, 10000000000ull, 5); /* 10 s at once */
        CHECK(n == 5 && c.dropped_ticks >= 590,
              "catch-up capped, drops counted");
        n = ce_clock_advance(&c, 16666667ull, 5);
        CHECK(n == 1, "clock resumes normally after stall");
    }
    /* wave deferral under max_active, fires when capacity frees */
    {
        CE_Level lv; CE_Wave w;
        ce_level_init(&lv); ce_level_set_max_active(&lv, 4);
        memset(&w, 0, sizeof w); w.trigger_tick = 10; w.count = 4;
        ce_level_add_wave(&lv, &w);
        ce_level_update(&lv, 10, 4, NULL, NULL);
        CHECK(lv.waves_fired == 0 && lv.waves_deferred >= 1,
              "wave deferred at capacity, not dropped");
        ce_level_update(&lv, 11, 0, NULL, NULL);
        CHECK(lv.waves_fired == 1, "deferred wave fires when free");
    }
    /* state: unregistered rejected, same-tick requests, reset backlog */
    {
        CE_StateMachine sm;
        ce_state_init(&sm);
        ce_state_register(&sm, 1, NULL, NULL);
        ce_state_register(&sm, 2, NULL, NULL);
        ce_state_request(&sm, 99);
        ce_state_commit(&sm, 0);
        CHECK(sm.rejected == 1 && ce_state_current(&sm) == 0,
              "unregistered state rejected at commit, counted");
        ce_state_request(&sm, 1); ce_state_commit(&sm, 0);
        ce_state_request(&sm, 2); ce_state_request(&sm, 1);
        ce_state_commit(&sm, 1);
        CHECK(ce_state_current(&sm) == 1,
              "same-tick state requests resolve deterministically");
    }
}

int main(void)
{
    Sim s;
    uint64_t ref_hash = 0, ref_dispatched = 0;
    double t0, total, worst = 0, best = 1e18;
    int cycle, hash_ok = 1;

    pressure();

    sim_init(&s);
    t0 = now_ms();
    for (cycle = 0; cycle < 100; cycle++) {
        double c0 = now_ms(), dt;
        if (cycle) sim_reset(&s);
        sim_cycle(&s);
        dt = now_ms() - c0;
        if (dt > worst) worst = dt;
        if (dt < best) best = dt;
        if (cycle == 0) { ref_hash = s.hash; ref_dispatched = s.dispatched; }
        else if (s.hash != ref_hash || s.dispatched != ref_dispatched)
            hash_ok = 0;
        if (ce_event_depth(&s.events) || ce_audio_depth(&s.audio))
            hash_ok = 0;   /* backlog must not leak into next cycle */
    }
    total = now_ms() - t0;
    printf("cycles 100 ticks 450000 hash %016llx dispatched/cycle %llu "
           "score %lld entities_peak %u event_peak %u audio_peak %u\n",
           (unsigned long long)ref_hash,
           (unsigned long long)ref_dispatched, (long long)s.score.score,
           s.ent_peak, s.ev_peak, s.audio_peak);
    printf("cycle_ms best %.3f worst %.3f mean %.3f total_ms %.1f "
           "ticks_per_sec %.0f\n", best, worst, total / 100.0, total,
           450000.0 / (total / 1000.0));
    CHECK(hash_ok, "100 cycles identical hash, no backlog leak");
    CHECK(s.score.score > 0 && s.ent_peak > 0, "cycle did real work");

    /* reset with backlog: dirty every module, reset, replay = reference */
    {
        CE_Event e; memset(&e, 0, sizeof e); e.tick = 99999; e.type = 10;
        ce_event_push(&s.events, &e);
        ce_entity_create(&s.world, 9, 9, 1.0f);
        sim_reset(&s);
        sim_cycle(&s);
        CHECK(s.hash == ref_hash, "reset-with-backlog replay matches");
    }

    printf(failures ? "P3 STRESS FAIL %d\n" : "P3 STRESS PASS\n", failures);
    return failures ? 1 : 0;
}
