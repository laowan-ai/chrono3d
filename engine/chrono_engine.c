/* chrono_engine P0 implementation: ce_core / ce_event / ce_timeline /
   ce_log. No allocation in per-tick paths; all storage is fixed-size
   inside the caller's structs. */
#include "chrono_engine.h"
#include <string.h>

/* ---------------- ce_core ---------------- */
void ce_clock_init(CE_Clock *c, uint32_t tick_hz)
{
    memset(c, 0, sizeof *c);
    c->tick_hz = tick_hz ? tick_hz : 60;
    c->max_catchup_ticks = 5;
    c->running = 1;
}

void ce_clock_reset(CE_Clock *c)
{
    uint32_t hz = c->tick_hz, cap = c->max_catchup_ticks;
    ce_clock_init(c, hz);
    c->max_catchup_ticks = cap;
}

uint32_t ce_clock_advance(CE_Clock *c, uint64_t elapsed_ns, uint32_t max_ticks)
{
    uint64_t step_ns, want;
    if (!c->running)
        return 0;
    if (!max_ticks)
        max_ticks = c->max_catchup_ticks;
    step_ns = 1000000000ull / c->tick_hz;
    c->accumulator_ns += elapsed_ns;
    want = c->accumulator_ns / step_ns;
    c->accumulator_ns -= want * step_ns;
    if (want > max_ticks) {
        /* Record the loss; do not slow the simulation down quietly. */
        c->dropped_ticks += want - max_ticks;
        want = max_ticks;
    }
    c->tick += want;
    return (uint32_t)want;
}

uint64_t ce_clock_step(CE_Clock *c)
{
    if (c->running)
        c->tick++;
    return c->tick;
}

uint64_t ce_clock_tick(const CE_Clock *c) { return c->tick; }
void ce_clock_stop(CE_Clock *c) { c->running = 0; }

/* ---------------- ce_event ---------------- */
void ce_event_queue_init(CE_EventQueue *q) { memset(q, 0, sizeof *q); }
void ce_event_queue_reset(CE_EventQueue *q) { memset(q, 0, sizeof *q); }
uint32_t ce_event_depth(const CE_EventQueue *q) { return q->count; }

int ce_event_push(CE_EventQueue *q, const CE_Event *e)
{
    CE_Event ev = *e;
    ev.sequence = q->next_sequence++;
    q->pushed++;
    if (q->count < CE_EVENT_QUEUE_MAX) {
        q->items[q->count++] = ev;
        return 1;
    }
    /* Full: evict the lowest-priority (then oldest) event if the
       newcomer outranks it; otherwise drop the newcomer. */
    {
        uint32_t worst = 0, i;
        for (i = 1; i < q->count; i++)
            if (q->items[i].priority < q->items[worst].priority)
                worst = i;
        if (ev.priority <= q->items[worst].priority) {
            q->dropped++;
            return 0;
        }
        q->items[worst] = ev;
        q->dropped++;
        return 1;
    }
}

uint32_t ce_event_dispatch(CE_EventQueue *q, uint64_t tick,
                           CE_EventCallback cb, void *user)
{
    uint32_t done = 0;
    for (;;) {
        uint32_t best = UINT32_MAX, i;
        for (i = 0; i < q->count; i++) {
            if (q->items[i].tick > tick)
                continue;
            if (best == UINT32_MAX ||
                q->items[i].tick < q->items[best].tick ||
                (q->items[i].tick == q->items[best].tick &&
                 q->items[i].sequence < q->items[best].sequence))
                best = i;
        }
        if (best == UINT32_MAX)
            break;
        {
            CE_Event ev = q->items[best];
            q->items[best] = q->items[--q->count];
            q->dispatched++;
            done++;
            if (cb)
                cb(user, &ev);
        }
    }
    return done;
}

/* ---------------- ce_timeline ---------------- */
void ce_timeline_init(CE_Timeline *tl) { memset(tl, 0, sizeof *tl); }

void ce_timeline_reset(CE_Timeline *tl)
{
    uint32_t i;
    for (i = 0; i < tl->count; i++)
        tl->entries[i].fired = tl->entries[i].fired_end = 0;
    tl->last_tick = 0;
}

int ce_timeline_add(CE_Timeline *tl, const CE_TimelineEntry *e)
{
    if (tl->count >= CE_TIMELINE_MAX)
        return 0;
    tl->entries[tl->count] = *e;
    tl->entries[tl->count].fired = 0;
    tl->entries[tl->count].fired_end = 0;
    tl->count++;
    return 1;
}

void ce_timeline_update(CE_Timeline *tl, uint64_t tick,
                        CE_TimelineCallback cb, void *user)
{
    uint32_t i;
    for (i = 0; i < tl->count; i++) {
        CE_TimelineEntry *e = &tl->entries[i];
        if (e->flags & CE_TL_REPEAT) {
            uint64_t period = e->end_tick > e->start_tick
                                  ? e->end_tick - e->start_tick : 0;
            if (period && tick >= e->start_tick &&
                (tick - e->start_tick) % period == 0 &&
                tick != tl->last_tick && cb)
                cb(user, e->event_id, tick);
            continue;
        }
        if (!e->fired && tick >= e->start_tick) {
            e->fired = 1;
            if (cb)
                cb(user, e->event_id, tick);
        }
        if ((e->flags & CE_TL_INTERVAL) && !e->fired_end &&
            tick >= e->end_tick) {
            e->fired_end = 1;
            if (cb)
                cb(user, e->event_id, tick);
        }
    }
    tl->last_tick = tick;
}

/* ---------------- ce_log ---------------- */
int ce_log_open(CE_Log *log, const char *path, uint32_t flags)
{
    memset(log, 0, sizeof *log);
    log->flags = flags;
    if (!path || !flags)
        return 0;
    log->fp = fopen(path, "w");
    if (!log->fp)
        return 0;
    fprintf(log->fp,
            "# chrono_engine log v1\n"
            "# tick,tick,state,movement_tick,player_x,player_y,player_z,"
            "camera_x,camera_y,camera_z,player_speed,camera_speed,"
            "background_speed,visual_speed_px,entities,projectiles,"
            "particles,collisions,event_depth,score,frame_ms\n"
            "# ent,tick,id,type,team,active,health,x,y,z,vx,vy,vz\n"
            "# ev,tick,sequence,type,priority,source,value,seed\n");
    return 1;
}

void ce_log_tick(CE_Log *log, const CE_Diagnostics *d)
{
    if (!log->fp || !(log->flags & CE_LOG_TICKS))
        return;
    fprintf(log->fp,
            "tick,%llu,%u,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,"
            "%.4f,%.4f,%.4f,%.3f,%u,%u,%u,%u,%u,%d,%.3f\n",
            (unsigned long long)d->tick, d->state_id, d->movement_tick,
            d->player_pos[0], d->player_pos[1], d->player_pos[2],
            d->camera_pos[0], d->camera_pos[1], d->camera_pos[2],
            d->player_speed, d->camera_speed, d->background_speed,
            d->visual_speed_px, d->entity_count, d->projectile_count,
            d->particle_count, d->collision_tests, d->event_queue_depth,
            d->score, d->frame_ms);
    log->lines++;
}

void ce_log_entity(CE_Log *log, uint64_t tick, const CE_Entity *e)
{
    if (!log->fp || !(log->flags & CE_LOG_ENTITIES))
        return;
    fprintf(log->fp, "ent,%llu,%u,%u,%d,%u,%.2f,%.3f,%.3f,%.3f,"
                     "%.3f,%.3f,%.3f\n",
            (unsigned long long)tick, e->id, e->type, e->team, e->active,
            e->health, e->position[0], e->position[1], e->position[2],
            e->velocity[0], e->velocity[1], e->velocity[2]);
    log->lines++;
}

void ce_log_event(CE_Log *log, const CE_Event *e)
{
    if (!log->fp || !(log->flags & CE_LOG_EVENTS))
        return;
    fprintf(log->fp, "ev,%llu,%u,%u,%u,%u,%.3f,%u\n",
            (unsigned long long)e->tick, e->sequence, e->type, e->priority,
            e->source_id, e->value, e->seed);
    log->lines++;
}

void ce_log_close(CE_Log *log)
{
    if (log->fp)
        fclose(log->fp);
    log->fp = NULL;
}

/* ================= P1 ================= */
#include <stdlib.h>

/* ---------------- rng ---------------- */
uint32_t ce_rng_next(uint32_t *state)
{
    uint32_t x = *state ? *state : 0x9E3779B9u;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    *state = x;
    return x;
}
float ce_rng_float(uint32_t *state)
{
    return (ce_rng_next(state) >> 8) * (1.0f / 16777216.0f);
}
float ce_hash_frand(int i)
{
    unsigned x = (unsigned)i * 2654435761u;
    x ^= x >> 13; x *= 0x5bd1e995u; x ^= x >> 15;
    return (x & 0xffffff) / (float)0x1000000;
}

/* ---------------- ce_audio ---------------- */
uint64_t ce_tick_to_sample(uint64_t tick, uint32_t sample_rate,
                           uint32_t tick_rate)
{
    if (!tick_rate) tick_rate = 60;
    /* split to avoid overflow: whole seconds + remainder */
    return (tick / tick_rate) * sample_rate
         + (tick % tick_rate) * sample_rate / tick_rate;
}
void ce_audio_queue_init(CE_AudioQueue *q) { memset(q, 0, sizeof *q); }
void ce_audio_queue_reset(CE_AudioQueue *q) { memset(q, 0, sizeof *q); }
uint32_t ce_audio_depth(const CE_AudioQueue *q) { return q->count; }

int ce_audio_push(CE_AudioQueue *q, const CE_AudioCommand *cmd)
{
    CE_AudioCommand c = *cmd;
    c.sequence = q->next_sequence++;
    q->pushed++;
    if (q->count < CE_AUDIO_QUEUE_MAX) {
        q->items[q->count++] = c;
        return 1;
    }
    {
        uint32_t worst = 0, i;
        for (i = 1; i < q->count; i++)
            if (q->items[i].priority < q->items[worst].priority)
                worst = i;
        if (c.priority <= q->items[worst].priority) {
            q->dropped++;
            return 0;
        }
        q->items[worst] = c;
        q->dropped++;
        return 1;
    }
}

uint32_t ce_audio_consume_due(CE_AudioQueue *q, uint64_t sample_now,
                              CE_AudioCallback cb, void *user)
{
    uint32_t done = 0;
    for (;;) {
        uint32_t best = UINT32_MAX, i;
        for (i = 0; i < q->count; i++) {
            if (q->items[i].sample_position > sample_now) continue;
            if (best == UINT32_MAX ||
                q->items[i].sample_position < q->items[best].sample_position ||
                (q->items[i].sample_position == q->items[best].sample_position &&
                 q->items[i].sequence < q->items[best].sequence))
                best = i;
        }
        if (best == UINT32_MAX) break;
        {
            CE_AudioCommand c = q->items[best];
            q->items[best] = q->items[--q->count];
            q->consumed++; done++;
            if (cb) cb(user, &c);
        }
    }
    return done;
}

void ce_audio_mixer_init(CE_AudioMixer *m, uint32_t max_voices)
{
    memset(m, 0, sizeof *m);
    if (max_voices > CE_AUDIO_VOICES_MAX) max_voices = CE_AUDIO_VOICES_MAX;
    m->max_voices = max_voices;
}
void ce_audio_mixer_reset(CE_AudioMixer *m)
{
    uint32_t n = m->max_voices;
    ce_audio_mixer_init(m, n);
}
int ce_audio_mixer_play(CE_AudioMixer *m, const CE_AudioCommand *cmd,
                        uint64_t duration_samples)
{
    uint32_t i, best = 0;
    if (!m->max_voices) return -1;
    for (i = 0; i < m->max_voices; i++) {
        if (m->busy_until[i] <= cmd->sample_position) { best = i; goto assign; }
        if (m->busy_until[i] < m->busy_until[best]) best = i;
    }
    m->stolen++;
assign:
    m->busy_until[best] = cmd->sample_position + duration_samples;
    m->assigned++;
    return (int)best;
}

/* ---------------- ce_input ---------------- */
void ce_input_init(CE_InputSystem *in) { memset(in, 0, sizeof *in); }
void ce_input_map(CE_InputSystem *in, uint32_t raw_bit, uint32_t action_mask)
{
    if (raw_bit < 32) in->action_for_raw[raw_bit] |= action_mask;
}
static uint32_t ce_input_map_bits(const CE_InputSystem *in, uint32_t raw)
{
    uint32_t out = 0, i;
    for (i = 0; i < 32; i++)
        if (raw & (1u << i)) out |= in->action_for_raw[i];
    return out;
}
void ce_input_build_frame(CE_InputSystem *in, uint64_t tick,
                          uint32_t raw_held, CE_InputFrame *out)
{
    out->tick = tick;
    out->held = ce_input_map_bits(in, raw_held);
    out->pressed = out->held & ~in->prev_held;
    out->released = in->prev_held & ~out->held;
    in->prev_held = out->held;
}
void ce_input_build_frame_edges(CE_InputSystem *in, uint64_t tick,
                                uint32_t raw_held, uint32_t raw_pressed,
                                uint32_t raw_released, CE_InputFrame *out)
{
    out->tick = tick;
    out->held = ce_input_map_bits(in, raw_held);
    out->pressed = ce_input_map_bits(in, raw_pressed)
                 | (out->held & ~in->prev_held);
    out->released = ce_input_map_bits(in, raw_released)
                  | (in->prev_held & ~out->held);
    in->prev_held = out->held;
}
int ce_input_down(const CE_InputFrame *f, uint32_t a) { return (f->held & a) != 0; }
int ce_input_pressed(const CE_InputFrame *f, uint32_t a) { return (f->pressed & a) != 0; }
int ce_input_released(const CE_InputFrame *f, uint32_t a) { return (f->released & a) != 0; }

/* ---------------- ce_particle ---------------- */
void ce_particles_init(CE_ParticleSystem *ps, uint32_t seed)
{
    memset(ps, 0, sizeof *ps);
    ps->rng_state = seed ? seed : 0x9E3779B9u;
}
void ce_particles_reset(CE_ParticleSystem *ps)
{
    uint32_t seed = ps->rng_state;
    ce_particles_init(ps, seed);
}
int ce_particles_emit(CE_ParticleSystem *ps, const CE_ParticleDesc *d)
{
    int slot = -1, i;
    for (i = 0; i < CE_PARTICLE_MAX; i++)
        if (!ps->items[i].active) { slot = i; break; }
    if (slot < 0) {
        /* recycle oldest finite-lifetime particle */
        uint32_t oldest = 0;
        for (i = 0; i < CE_PARTICLE_MAX; i++) {
            CE_Particle *p = &ps->items[i];
            if (p->lifetime_ticks && p->age_ticks >= oldest) {
                oldest = p->age_ticks; slot = i;
            }
        }
        if (slot < 0) return -1;
        ps->recycled++;
    }
    {
        CE_Particle *p = &ps->items[slot];
        uint32_t local = ps->rng_state ^ (d->seed * 2654435761u + 1u);
        memset(p, 0, sizeof *p);
        for (i = 0; i < 3; i++) {
            p->position[i] = d->position[i];
            p->velocity[i] = d->velocity[i];
            if (d->spread > 0.0f)
                p->velocity[i] += (ce_rng_float(&local) - 0.5f) * 2.0f * d->spread;
        }
        /* advance the system rng once per emit so successive emits with
           the same desc seed still differ, deterministically */
        ce_rng_next(&ps->rng_state);
        p->lifetime_ticks = d->lifetime_ticks;
        p->size = d->size;
        p->seed = d->seed;
        p->type = d->type;
        p->color = d->color;
        p->active = 1;
        ps->emitted++;
    }
    return slot;
}
void ce_particles_update(CE_ParticleSystem *ps)
{
    int i, k;
    for (i = 0; i < CE_PARTICLE_MAX; i++) {
        CE_Particle *p = &ps->items[i];
        if (!p->active) continue;
        p->age_ticks++;
        for (k = 0; k < 3; k++) p->position[k] += p->velocity[k];
        if (p->lifetime_ticks && p->age_ticks >= p->lifetime_ticks)
            p->active = 0;
    }
}
uint32_t ce_particles_active_count(const CE_ParticleSystem *ps)
{
    uint32_t n = 0; int i;
    for (i = 0; i < CE_PARTICLE_MAX; i++) n += ps->items[i].active ? 1 : 0;
    return n;
}

/* ---------------- ce_overlay ---------------- */
void ce_overlay_configure(CE_Overlay *ov, const CE_OverlayConfig *cfg)
{
    ov->cfg = *cfg;
}
int ce_overlay_enabled(const CE_Overlay *ov)
{
    const CE_OverlayConfig *c = &ov->cfg;
    return c->show_frame || c->show_timecode || c->show_state
        || c->show_speed || c->show_counts;
}
int ce_overlay_format(const CE_Overlay *ov, const CE_Diagnostics *d,
                      const char *state_name, uint32_t tick_rate,
                      char *buf, uint32_t buf_size)
{
    int n = 0;
    if (!buf_size) return 0;
    buf[0] = 0;
    if (!tick_rate) tick_rate = 60;
#define CE_OV_ADD(...) do { \
        int w = snprintf(buf + n, buf_size - (uint32_t)n, __VA_ARGS__); \
        if (w > 0) n += w; \
        if (n >= (int)buf_size) { n = (int)buf_size - 1; buf[n] = 0; return n; } \
    } while (0)
    if (ov->cfg.show_frame)
        CE_OV_ADD("F%llu ", (unsigned long long)d->tick);
    if (ov->cfg.show_timecode) {
        uint64_t ms = (d->tick * 1000ull + tick_rate / 2) / tick_rate;
        CE_OV_ADD("%02llu:%02llu:%02llu.%03llu FF%02llu ",
                  (unsigned long long)(ms / 3600000),
                  (unsigned long long)(ms / 60000 % 60),
                  (unsigned long long)(ms / 1000 % 60),
                  (unsigned long long)(ms % 1000),
                  (unsigned long long)(d->tick % tick_rate));
    }
    if (ov->cfg.show_state && state_name)
        CE_OV_ADD("%s ", state_name);
    if (ov->cfg.show_speed)
        CE_OV_ADD("SPD %.3f ", (double)d->camera_speed);
    if (ov->cfg.show_counts)
        CE_OV_ADD("ENT %u PRT %u", d->entity_count, d->particle_count);
#undef CE_OV_ADD
    while (n > 0 && buf[n - 1] == ' ') buf[--n] = 0;
    return n;
}

/* 3x5 font, rows top..bottom, 3 bits each (bit2 = left pixel).
   Covers A-Z, 0-9 and space : . - / % ; lowercase folds to upper. */
static const char ce_ov_chars[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 :.-/%";
static const uint8_t ce_ov_glyphs[][5] = {
    {2,5,7,5,5},{6,5,6,5,6},{3,4,4,4,3},{6,5,5,5,6},{7,4,6,4,7},
    {7,4,6,4,4},{3,4,5,5,3},{5,5,7,5,5},{7,2,2,2,7},{1,1,1,5,2},
    {5,5,6,5,5},{4,4,4,4,7},{5,7,7,5,5},{5,7,7,7,5},{2,5,5,5,2},
    {6,5,6,4,4},{2,5,5,6,3},{6,5,6,5,5},{3,4,2,1,6},{7,2,2,2,2},
    {5,5,5,5,7},{5,5,5,5,2},{5,5,5,7,5},{5,5,2,5,5},{5,5,2,2,2},
    {7,1,2,4,7},
    {2,5,5,5,2},{2,6,2,2,7},{6,1,2,4,7},{6,1,2,1,6},{5,5,7,1,1},
    {7,4,6,1,6},{3,4,6,5,2},{7,1,1,2,2},{2,5,2,5,2},{2,5,3,1,6},
    {0,0,0,0,0},{0,2,0,2,0},{0,0,0,0,2},{0,0,7,0,0},{1,1,2,4,4},
    {5,1,2,4,5}
};
uint32_t ce_overlay_text_rects(const char *text, int x, int y, int scale,
                               uint32_t color, CE_OverlayRect *rects,
                               uint32_t max_rects)
{
    uint32_t n = 0;
    int cx = x;
    if (scale < 1) scale = 1;
    for (; *text; text++, cx += 4 * scale) {
        char ch = *text;
        const char *hit;
        int gi, r, c;
        if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
        hit = strchr(ce_ov_chars, ch);
        if (!hit) continue;
        gi = (int)(hit - ce_ov_chars);
        for (r = 0; r < 5; r++)
            for (c = 0; c < 3; c++) {
                if (!(ce_ov_glyphs[gi][r] & (1u << (2 - c)))) continue;
                if (n >= max_rects) return n;
                rects[n].x = (int16_t)(cx + c * scale);
                rects[n].y = (int16_t)(y + r * scale);
                rects[n].w = (int16_t)scale;
                rects[n].h = (int16_t)scale;
                rects[n].color = color;
                n++;
            }
    }
    return n;
}
void ce_overlay_draw_pixels(const CE_Overlay *ov, const CE_Diagnostics *d,
                            const char *state_name, uint32_t tick_rate,
                            uint32_t *pixels, int width, int height)
{
    char buf[96];
    static CE_OverlayRect rects[2048];
    uint32_t n, i;
    int bar_h = 9, x, y;
    if (!ce_overlay_enabled(ov) || !pixels) return;
    ce_overlay_format(ov, d, state_name, tick_rate, buf, sizeof buf);
    for (y = height - bar_h; y < height; y++) {
        if (y < 0) continue;
        for (x = 0; x < width; x++)
            pixels[y * width + x] = 0xFF000000u;
    }
    n = ce_overlay_text_rects(buf, 2, height - bar_h + 2, 1,
                              0xFFFFFFFFu, rects, 2048);
    for (i = 0; i < n; i++) {
        int rx, ry;
        for (ry = 0; ry < rects[i].h; ry++)
            for (rx = 0; rx < rects[i].w; rx++) {
                int px = rects[i].x + rx, py = rects[i].y + ry;
                if (px >= 0 && px < width && py >= 0 && py < height)
                    pixels[py * width + px] = rects[i].color;
            }
    }
}

/* ---------------- ce_keyframe ---------------- */
void ce_keyframe_init(CE_Keyframe *kf) { memset(kf, 0, sizeof *kf); }
int ce_keyframe_add(CE_Keyframe *kf, uint64_t tick, const char *label)
{
    CE_KeyframeMark *m;
    if (kf->count >= CE_KEYFRAME_MAX) return 0;
    m = &kf->marks[kf->count++];
    m->tick = tick;
    snprintf(m->label, sizeof m->label, "%s", label ? label : "mark");
    return 1;
}
void ce_keyframe_on_segment_boundary(CE_Keyframe *kf, int enable)
{ kf->on_segment_boundary = enable ? 1 : 0; }
void ce_keyframe_on_event(CE_Keyframe *kf, uint16_t event_type)
{ kf->on_event_type = event_type; }
void ce_keyframe_set_interval(CE_Keyframe *kf, uint64_t interval)
{ kf->interval = interval; }
int ce_keyframe_check(CE_Keyframe *kf, uint64_t tick, int is_boundary,
                      uint16_t event_type, char *label_out)
{
    const char *label = NULL;
    uint32_t i;
    if (kf->have_captured && tick == kf->last_capture_tick) return 0;
    for (i = 0; i < kf->count; i++)
        if (kf->marks[i].tick == tick) { label = kf->marks[i].label; break; }
    if (!label && is_boundary && kf->on_segment_boundary) label = "boundary";
    if (!label && kf->on_event_type && event_type == kf->on_event_type)
        label = "event";
    if (!label && kf->interval && tick % kf->interval == 0) label = "interval";
    if (!label) return 0;
    kf->captured++;
    kf->last_capture_tick = tick;
    kf->have_captured = 1;
    if (label_out) snprintf(label_out, 24, "%s", label);
    return 1;
}
void ce_keyframe_manifest_line(FILE *fp, uint64_t tick, const char *label)
{
    if (fp) fprintf(fp, "%llu,%s\n", (unsigned long long)tick,
                    label ? label : "mark");
}

/* ================= P2 ================= */

/* ---------------- ce_state ---------------- */
void ce_state_init(CE_StateMachine *sm) { memset(sm, 0, sizeof *sm); }

void ce_state_reset(CE_StateMachine *sm)
{
    sm->current = 0;
    sm->pending = 0;
    sm->entered_tick = 0;
    sm->transitions = 0;
    sm->rejected = 0;
}

static CE_StateSlot *ce_state_slot(CE_StateMachine *sm, CE_StateID id)
{
    uint32_t i;
    for (i = 0; i < CE_STATE_MAX; i++)
        if (sm->slots[i].registered && sm->slots[i].id == id)
            return &sm->slots[i];
    return NULL;
}

int ce_state_register(CE_StateMachine *sm, CE_StateID id,
                      const CE_StateOps *ops, void *user)
{
    CE_StateSlot *s;
    uint32_t i;
    if (!id)
        return 0;
    s = ce_state_slot(sm, id);
    if (!s) {
        for (i = 0; i < CE_STATE_MAX; i++)
            if (!sm->slots[i].registered) { s = &sm->slots[i]; break; }
        if (!s)
            return 0;
    }
    s->id = id;
    if (ops) s->ops = *ops; else memset(&s->ops, 0, sizeof s->ops);
    s->user = user;
    s->registered = 1;
    return 1;
}

int ce_state_is_registered(const CE_StateMachine *sm, CE_StateID id)
{
    uint32_t i;
    for (i = 0; i < CE_STATE_MAX; i++)
        if (sm->slots[i].registered && sm->slots[i].id == id)
            return 1;
    return 0;
}

void ce_state_request(CE_StateMachine *sm, CE_StateID next)
{
    /* Intent only; the switch itself happens in ce_state_commit() so a
       state can request its own replacement from inside update(). */
    sm->pending = next;
}

int ce_state_commit(CE_StateMachine *sm, uint64_t tick)
{
    CE_StateID next = sm->pending;
    CE_StateSlot *from, *to;
    if (!next)
        return 0;
    sm->pending = 0;
    if (next == sm->current)
        return 0;                /* same-state request: no exit/enter */
    to = ce_state_slot(sm, next);
    if (!to) {
        sm->rejected++;
        return 0;
    }
    from = sm->current ? ce_state_slot(sm, sm->current) : NULL;
    if (from && from->ops.exit)
        from->ops.exit(from->user, next, tick);
    {
        CE_StateID prev = sm->current;
        sm->current = next;
        sm->entered_tick = tick;
        sm->transitions++;
        if (to->ops.enter)
            to->ops.enter(to->user, prev, tick);
    }
    return 1;
}

CE_StateID ce_state_current(const CE_StateMachine *sm) { return sm->current; }
CE_StateID ce_state_pending(const CE_StateMachine *sm) { return sm->pending; }

uint64_t ce_state_ticks_in(const CE_StateMachine *sm, uint64_t tick)
{
    return tick >= sm->entered_tick ? tick - sm->entered_tick : 0;
}

void ce_state_update(CE_StateMachine *sm, uint64_t tick)
{
    CE_StateSlot *s = sm->current ? ce_state_slot(sm, sm->current) : NULL;
    if (s && s->ops.update)
        s->ops.update(s->user, tick);
}

void ce_state_render(CE_StateMachine *sm, float alpha)
{
    CE_StateSlot *s = sm->current ? ce_state_slot(sm, sm->current) : NULL;
    if (s && s->ops.render)
        s->ops.render(s->user, alpha);
}

/* ---------------- ce_entity ---------------- */
void ce_world_init(CE_World *w) { memset(w, 0, sizeof *w); }

void ce_world_reset(CE_World *w)
{
    uint32_t i;
    /* Bump every generation so ids from the previous loop stay stale
       even after their slots are reused. */
    for (i = 0; i < CE_ENTITY_MAX; i++)
        w->generation[i]++;
    memset(w->items, 0, sizeof w->items);
    w->active_count = 0;
    w->created = 0;
    w->destroyed = 0;
}

static uint32_t ce_entity_slot_of(CE_EntityID id)
{
    return (id & 0xFFu) - 1u;   /* caller checks id != 0 */
}

CE_EntityID ce_entity_create(CE_World *w, uint16_t type, int16_t team,
                             float health)
{
    uint32_t i;
    for (i = 0; i < CE_ENTITY_MAX; i++) {
        CE_Entity *e = &w->items[i];
        if (e->alive)
            continue;
        memset(e, 0, sizeof *e);
        e->id = ((uint32_t)w->generation[i] << 8) | (i + 1u);
        e->type = type;
        e->team = team;
        e->health = health;
        e->scale[0] = e->scale[1] = e->scale[2] = 1.0f;
        e->alive = 1;
        e->active = 1;
        w->active_count++;
        w->created++;
        return e->id;
    }
    return 0;
}

CE_Entity *ce_entity_get(CE_World *w, CE_EntityID id)
{
    CE_Entity *e;
    if (!id)
        return NULL;
    e = &w->items[ce_entity_slot_of(id)];
    return (e->alive && e->id == id) ? e : NULL;
}

const CE_Entity *ce_entity_get_const(const CE_World *w, CE_EntityID id)
{
    const CE_Entity *e;
    if (!id)
        return NULL;
    e = &w->items[ce_entity_slot_of(id)];
    return (e->alive && e->id == id) ? e : NULL;
}

int ce_entity_destroy(CE_World *w, CE_EntityID id)
{
    CE_Entity *e = ce_entity_get(w, id);
    if (!e)
        return 0;
    if (e->active)
        w->active_count--;
    e->active = 0;
    e->alive = 0;
    w->generation[ce_entity_slot_of(id)]++;
    w->destroyed++;
    return 1;
}

void ce_entity_set_active(CE_World *w, CE_EntityID id, int active)
{
    CE_Entity *e;
    if (!id)
        return;
    e = &w->items[ce_entity_slot_of(id)];
    if (!e->alive || e->id != id)
        return;                  /* stale id: never touch the new tenant */
    if (active && !e->active) {
        e->active = 1;
        w->active_count++;
    } else if (!active && e->active) {
        e->active = 0;
        w->active_count--;
    }
}

uint32_t ce_entity_active_count(const CE_World *w) { return w->active_count; }

void ce_world_update(CE_World *w)
{
    uint32_t i;
    int k;
    for (i = 0; i < CE_ENTITY_MAX; i++) {
        CE_Entity *e = &w->items[i];
        if (!e->active)
            continue;
        for (k = 0; k < 3; k++)
            e->position[k] += e->velocity[k];
    }
}

void ce_world_foreach(const CE_World *w, CE_EntityCallback cb, void *user)
{
    uint32_t i;
    if (!cb)
        return;
    for (i = 0; i < CE_ENTITY_MAX; i++)
        if (w->items[i].active)
            cb(user, &w->items[i]);
}

void ce_world_foreach_all(const CE_World *w, CE_EntityCallback cb, void *user)
{
    uint32_t i;
    if (!cb)
        return;
    for (i = 0; i < CE_ENTITY_MAX; i++)
        if (w->items[i].alive)
            cb(user, &w->items[i]);
}

/* ---------------- ce_score ---------------- */
void ce_score_reset(CE_ScoreBoard *s) { memset(s, 0, sizeof *s); }

void ce_score_add(CE_ScoreBoard *s, int32_t points, CE_ScoreReason r)
{
    s->score += points;
    if (s->score < 0)
        s->score = 0;            /* floor: no score debt */
    if (r < CE_SCORE_REASON_COUNT)
        s->by_reason[r] += points;
}

void ce_score_record_shot(CE_ScoreBoard *s) { s->shots++; }
void ce_score_record_hit(CE_ScoreBoard *s) { s->hits++; }

void ce_score_record_kill(CE_ScoreBoard *s, int32_t points)
{
    s->kills++;
    s->combo++;
    if (s->combo > s->max_combo)
        s->max_combo = s->combo;
    ce_score_add(s, points, CE_SCORE_KILL);
}

void ce_score_break_combo(CE_ScoreBoard *s) { s->combo = 0; }

float ce_score_accuracy(const CE_ScoreBoard *s)
{
    if (!s->shots)
        return 0.0f;
    return (float)s->hits / (float)s->shots;
}

float ce_score_kill_rate(const CE_ScoreBoard *s, uint32_t total_enemies)
{
    if (!total_enemies)
        return 0.0f;
    return (float)s->kills / (float)total_enemies;
}

/* ---------------- ce_level ---------------- */
void ce_level_init(CE_Level *lv)
{
    memset(lv, 0, sizeof *lv);
    lv->current_segment = -1;
}

void ce_level_reset(CE_Level *lv)
{
    memset(lv->wave_fired, 0, sizeof lv->wave_fired);
    memset(lv->checkpoint_fired, 0, sizeof lv->checkpoint_fired);
    lv->current_segment = -1;
    lv->waves_fired = 0;
    lv->waves_deferred = 0;
    lv->checkpoints_hit = 0;
}

int ce_level_add_segment(CE_Level *lv, const CE_LevelSegment *seg)
{
    if (lv->segment_count >= CE_LEVEL_SEGMENTS_MAX)
        return 0;
    if (seg->end_tick <= seg->start_tick)
        return 0;                /* empty segment */
    if (lv->segment_count) {
        const CE_LevelSegment *prev = &lv->segments[lv->segment_count - 1];
        if (seg->start_tick < prev->end_tick)
            return 0;            /* overlap or out of order */
    }
    lv->segments[lv->segment_count++] = *seg;
    return 1;
}

int ce_level_add_wave(CE_Level *lv, const CE_Wave *wave)
{
    if (lv->wave_count >= CE_LEVEL_WAVES_MAX)
        return 0;
    if (wave->count > 8)
        return 0;                /* spawn table holds 8 positions */
    lv->waves[lv->wave_count++] = *wave;
    return 1;
}

int ce_level_add_checkpoint(CE_Level *lv, uint64_t tick, uint32_t id)
{
    if (lv->checkpoint_count >= CE_LEVEL_CHECKPOINTS_MAX)
        return 0;
    lv->checkpoints[lv->checkpoint_count].tick = tick;
    lv->checkpoints[lv->checkpoint_count].checkpoint_id = id;
    lv->checkpoint_count++;
    return 1;
}

void ce_level_set_max_active(CE_Level *lv, uint32_t max_active)
{
    lv->max_active = max_active;
}

int32_t ce_level_segment_at(const CE_Level *lv, uint64_t tick)
{
    uint32_t i;
    for (i = 0; i < lv->segment_count; i++)
        if (tick >= lv->segments[i].start_tick &&
            tick < lv->segments[i].end_tick)
            return (int32_t)i;
    return -1;
}

int ce_level_is_boundary(const CE_Level *lv, uint64_t tick)
{
    uint32_t i;
    for (i = 0; i < lv->segment_count; i++)
        if (lv->segments[i].start_tick == tick)
            return 1;
    return 0;
}

float ce_level_progress(const CE_Level *lv, uint64_t tick)
{
    int32_t i = ce_level_segment_at(lv, tick);
    const CE_LevelSegment *s;
    if (i < 0)
        return 0.0f;
    s = &lv->segments[i];
    return (float)(tick - s->start_tick) /
           (float)(s->end_tick - s->start_tick);
}

uint64_t ce_level_duration(const CE_Level *lv)
{
    if (!lv->segment_count)
        return 0;
    return lv->segments[lv->segment_count - 1].end_tick;
}

void ce_level_update(CE_Level *lv, uint64_t tick, uint32_t active_enemies,
                     CE_LevelCallback cb, void *user)
{
    uint32_t i;
    /* Segments: entering a new segment fires once. A tick jump over a
       whole segment still reports each segment entered, in order, so
       state requests land on the final segment. */
    for (i = 0; i < lv->segment_count; i++) {
        if ((int32_t)i <= lv->current_segment)
            continue;
        if (tick < lv->segments[i].start_tick)
            break;
        lv->current_segment = (int32_t)i;
        if (cb) {
            CE_LevelEvent e = {CE_LEVEL_EVENT_SEGMENT, tick, i,
                               lv->segments[i].state_id};
            cb(user, &e);
        }
    }
    /* Waves: due waves fire unless the active-enemy cap is reached;
       deferred waves stay pending and retry on later ticks. */
    for (i = 0; i < lv->wave_count; i++) {
        if (lv->wave_fired[i] || tick < lv->waves[i].trigger_tick)
            continue;
        if (lv->max_active && active_enemies >= lv->max_active) {
            lv->waves_deferred++;
            continue;
        }
        lv->wave_fired[i] = 1;
        lv->waves_fired++;
        active_enemies += lv->waves[i].count;
        if (cb) {
            CE_LevelEvent e = {CE_LEVEL_EVENT_WAVE, tick, i,
                               lv->waves[i].enemy_type};
            cb(user, &e);
        }
    }
    /* Checkpoints: one-shot, missed ones fire on the next update. */
    for (i = 0; i < lv->checkpoint_count; i++) {
        if (lv->checkpoint_fired[i] || tick < lv->checkpoints[i].tick)
            continue;
        lv->checkpoint_fired[i] = 1;
        lv->checkpoints_hit++;
        if (cb) {
            CE_LevelEvent e = {CE_LEVEL_EVENT_CHECKPOINT, tick, i,
                               lv->checkpoints[i].checkpoint_id};
            cb(user, &e);
        }
    }
}
