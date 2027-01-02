/* chrono_engine P0+P1+P2: ce_core / ce_event / ce_timeline / ce_log /
   ce_audio / ce_input / ce_particle / ce_overlay / ce_keyframe /
   ce_state / ce_entity / ce_score / ce_level.
   Generic layer only: time, event facts, frame scheduling, observation,
   state/entity/score/level containers. Game rules (point values, enemy
   behaviour, scene content, level data) stay in the game.
   Render backend binding lives in ce_render_adapter.h.
   See ../ENGINE-DESIGN.md sections 2.1-2.13. */
#ifndef CHRONO_ENGINE_H
#define CHRONO_ENGINE_H

#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ================= ce_core: the one simulation clock =================
   Logic reads integer ticks only. There is exactly one way time moves:
   ce_clock_advance() for real-time hosts, ce_clock_step() for fixed
   headless runs. Never advance both in one loop. Movement speed must
   derive from this clock at a constant rate; scene/phase selection is
   a separate frame-segment decision (ce_timeline), so compressing a
   segment can never silently change world speed. */
typedef struct {
    uint64_t tick;
    uint64_t accumulator_ns;
    uint32_t tick_hz;            /* e.g. 60 */
    uint32_t max_catchup_ticks;
    uint64_t dropped_ticks;      /* recorded, never silently absorbed */
    uint8_t  running;
} CE_Clock;

typedef struct {
    double   frame_ms, update_ms, render_ms;
    uint32_t ticks_this_frame, dropped_ticks;
} CE_PerfStats;

void     ce_clock_init(CE_Clock *c, uint32_t tick_hz);
void     ce_clock_reset(CE_Clock *c);
/* Feed elapsed real time; returns how many fixed ticks to simulate now
   (<= max_ticks). Excess beyond the cap is counted in dropped_ticks. */
uint32_t ce_clock_advance(CE_Clock *c, uint64_t elapsed_ns, uint32_t max_ticks);
/* Headless/deterministic: advance exactly one tick, return new tick. */
uint64_t ce_clock_step(CE_Clock *c);
uint64_t ce_clock_tick(const CE_Clock *c);
void     ce_clock_stop(CE_Clock *c);

/* ================= ce_event: facts that already happened =================
   The queue transports facts ("enemy destroyed"); it does not decide
   score, music or explosion colour. Higher priority survives a full
   queue: a low-priority newcomer is dropped, a high-priority one
   evicts the lowest-priority queued event. */
#define CE_EVENT_QUEUE_MAX 256
typedef struct {
    uint64_t tick;
    uint32_t sequence;           /* stable order within one tick */
    uint16_t type;
    uint16_t priority;           /* higher = more important */
    uint32_t source_id;
    float    value;
    uint32_t seed;
} CE_Event;

typedef struct {
    CE_Event items[CE_EVENT_QUEUE_MAX];
    uint32_t count;
    uint32_t next_sequence;
    uint64_t pushed, dispatched, dropped;
} CE_EventQueue;

typedef void (*CE_EventCallback)(void *user, const CE_Event *e);

void     ce_event_queue_init(CE_EventQueue *q);
void     ce_event_queue_reset(CE_EventQueue *q);
/* Returns 1 if queued, 0 if dropped (queue full of >= priority). */
int      ce_event_push(CE_EventQueue *q, const CE_Event *e);
/* Dispatch every event with tick <= now, in (tick, sequence) order.
   Events pushed by the callback for <= now dispatch in the same call. */
uint32_t ce_event_dispatch(CE_EventQueue *q, uint64_t tick,
                           CE_EventCallback cb, void *user);
uint32_t ce_event_depth(const CE_EventQueue *q);

/* ================= ce_timeline: frame scheduler =================
   Engine owns "which tick fires"; the game owns "what it means".
   Entries are a plain table: no script language, no expressions. */
#define CE_TIMELINE_MAX 128
enum {
    CE_TL_ONCE     = 1,  /* fire once at start_tick (first update >= it) */
    CE_TL_INTERVAL = 2,  /* fire at start_tick and again at end_tick     */
    CE_TL_REPEAT   = 4   /* fire every (end_tick-start_tick) from start  */
};
typedef struct {
    uint64_t start_tick, end_tick;
    uint32_t event_id;
    uint32_t flags;
    uint8_t  fired;      /* internal: ONCE/INTERVAL bookkeeping */
    uint8_t  fired_end;  /* internal */
} CE_TimelineEntry;

typedef struct {
    CE_TimelineEntry entries[CE_TIMELINE_MAX];
    uint32_t count;
    uint64_t last_tick;
} CE_Timeline;

typedef void (*CE_TimelineCallback)(void *user, uint32_t event_id,
                                    uint64_t tick);

void ce_timeline_init(CE_Timeline *tl);
void ce_timeline_reset(CE_Timeline *tl);   /* re-arm all entries (loop) */
int  ce_timeline_add(CE_Timeline *tl, const CE_TimelineEntry *e);
/* Fire due entries for this tick. Safe to call twice with same tick:
   ONCE entries never refire until ce_timeline_reset(). */
void ce_timeline_update(CE_Timeline *tl, uint64_t tick,
                        CE_TimelineCallback cb, void *user);

/* ================= ce_log: per-tick observation =================
   Read-only: disabling the log must not change game behaviour.
   One CSV line per tick plus entity/event lines, grep- and diff-able
   across runs. Physical speed and visual speed are separate fields:
   physical steady + visual falling => camera/FOV/reference density;
   physical falling => dt/tick bug. */
typedef struct {
    uint64_t tick;
    uint32_t state_id;
    float    frame_ms, update_ms, render_ms;
    uint32_t entity_count, projectile_count, particle_count;
    uint32_t collision_tests, event_queue_depth;
    float    player_speed, camera_speed, background_speed;
    float    visual_speed_px;
    float    player_pos[3];
    float    camera_pos[3];
    float    movement_tick;      /* game movement clock, for slope QA */
    int32_t  score;
} CE_Diagnostics;

/* Entity record: pool storage (ce_entity, P2) and log snapshot share
   this struct. position/rotation/scale are the transform; behaviour
   (skills, animation, AI) stays in the game layer. */
typedef struct {
    float position[3], rotation[3], scale[3];
} CE_Transform;

typedef struct {
    uint32_t id;                 /* generation-tagged, see ce_entity */
    uint32_t flags;
    uint16_t type;
    int16_t  team;
    float    health;
    float    position[3];
    float    rotation[3];
    float    scale[3];
    float    velocity[3];
    uint8_t  active;             /* enabled: updated, counted, visited */
    uint8_t  alive;              /* pool-internal: slot occupied */
} CE_Entity;

enum {
    CE_LOG_TICKS    = 1,
    CE_LOG_ENTITIES = 2,
    CE_LOG_EVENTS   = 4
};
typedef struct {
    FILE    *fp;
    uint32_t flags;
    uint64_t lines;
} CE_Log;

/* path NULL or flags 0 => disabled no-op log. Returns 1 if open. */
int  ce_log_open(CE_Log *log, const char *path, uint32_t flags);
void ce_log_tick(CE_Log *log, const CE_Diagnostics *d);
void ce_log_entity(CE_Log *log, uint64_t tick, const CE_Entity *e);
void ce_log_event(CE_Log *log, const CE_Event *e);
void ce_log_close(CE_Log *log);

/* ================= P1 ================= */

/* ---- deterministic rng (shared: particles, procedural placement) ---- */
uint32_t ce_rng_next(uint32_t *state);          /* xorshift32, state != 0 */
float    ce_rng_float(uint32_t *state);         /* [0,1) */
float    ce_hash_frand(int i);                  /* stateless hash -> [0,1) */

/* ================= ce_audio: commands + sample clock =================
   Game thread turns events into commands; the audio side only consumes
   commands. Sample positions come from the absolute tick, never from
   accumulating a rounded per-frame sample count (22050/60 = 367.5, so
   frames alternate 367/368 samples with zero long-term drift). */
typedef struct {
    uint64_t sample_position;
    uint32_t sequence;
    uint16_t sound_id;
    uint16_t priority;           /* higher survives a full queue */
    float    volume, pan;
} CE_AudioCommand;

#define CE_AUDIO_QUEUE_MAX 256
typedef struct {
    CE_AudioCommand items[CE_AUDIO_QUEUE_MAX];
    uint32_t count, next_sequence;
    uint64_t pushed, consumed, dropped;
} CE_AudioQueue;

typedef void (*CE_AudioCallback)(void *user, const CE_AudioCommand *cmd);

uint64_t ce_tick_to_sample(uint64_t tick, uint32_t sample_rate,
                           uint32_t tick_rate);
void     ce_audio_queue_init(CE_AudioQueue *q);
void     ce_audio_queue_reset(CE_AudioQueue *q);
int      ce_audio_push(CE_AudioQueue *q, const CE_AudioCommand *cmd);
/* Consume every command due at sample_now, in (sample, sequence) order. */
uint32_t ce_audio_consume_due(CE_AudioQueue *q, uint64_t sample_now,
                              CE_AudioCallback cb, void *user);
uint32_t ce_audio_depth(const CE_AudioQueue *q);

/* Voice pool bookkeeping: assign a free voice, else steal the one
   ending soonest. Rendering PCM stays with the audio backend. */
#define CE_AUDIO_VOICES_MAX 16
typedef struct {
    uint64_t busy_until[CE_AUDIO_VOICES_MAX];
    uint32_t max_voices;
    uint64_t assigned, stolen;
} CE_AudioMixer;

void     ce_audio_mixer_init(CE_AudioMixer *m, uint32_t max_voices);
void     ce_audio_mixer_reset(CE_AudioMixer *m);
/* Returns voice index, or -1 if max_voices is 0. */
int      ce_audio_mixer_play(CE_AudioMixer *m, const CE_AudioCommand *cmd,
                             uint64_t duration_samples);

/* ================= ce_input: sampling + action mapping =================
   Raw device bits are mapped to game action bits; pressed/held/released
   are distinct. An autopilot is just another raw-bit source in the
   game layer, so attract mode and a human share the control logic. */
typedef struct {
    uint64_t tick;
    uint32_t held, pressed, released;
} CE_InputFrame;

typedef struct {
    uint32_t action_for_raw[32]; /* raw bit i -> action mask */
    uint32_t prev_held;
} CE_InputSystem;

void ce_input_init(CE_InputSystem *in);
void ce_input_map(CE_InputSystem *in, uint32_t raw_bit, uint32_t action_mask);
void ce_input_build_frame(CE_InputSystem *in, uint64_t tick,
                          uint32_t raw_held, CE_InputFrame *out);
/* Hosts that report edges directly (a tap between updates shows in
   pressed+released but not held) feed them through here. */
void ce_input_build_frame_edges(CE_InputSystem *in, uint64_t tick,
                                uint32_t raw_held, uint32_t raw_pressed,
                                uint32_t raw_released, CE_InputFrame *out);
int  ce_input_down(const CE_InputFrame *f, uint32_t action_mask);
int  ce_input_pressed(const CE_InputFrame *f, uint32_t action_mask);
int  ce_input_released(const CE_InputFrame *f, uint32_t action_mask);

/* ================= ce_particle: fixed pool =================
   Pool, lifecycle and deterministic random live here; shapes, colours
   and spawn choreography stay in the game. Lifetime 0 = immortal
   (ambient fields). Update is per fixed tick, never per render. */
#define CE_PARTICLE_MAX 512
typedef struct {
    float    position[3], velocity[3];
    uint32_t age_ticks, lifetime_ticks;
    float    size;
    uint32_t seed;
    uint16_t type;
    uint32_t color;
    uint8_t  active;
} CE_Particle;

typedef struct {
    float    position[3], velocity[3];
    float    spread;             /* velocity jitter amplitude, 0 = exact */
    uint32_t lifetime_ticks;
    float    size;
    uint32_t seed;
    uint16_t type;
    uint32_t color;
} CE_ParticleDesc;

typedef struct {
    CE_Particle items[CE_PARTICLE_MAX];
    uint32_t rng_state;
    uint64_t emitted, recycled;
} CE_ParticleSystem;

void     ce_particles_init(CE_ParticleSystem *ps, uint32_t seed);
void     ce_particles_reset(CE_ParticleSystem *ps);
/* Returns slot index, or -1 if full of immortal particles. A full pool
   recycles the oldest finite-lifetime particle. */
int      ce_particles_emit(CE_ParticleSystem *ps, const CE_ParticleDesc *d);
void     ce_particles_update(CE_ParticleSystem *ps);
uint32_t ce_particles_active_count(const CE_ParticleSystem *ps);

/* ================= ce_overlay: burned-in QA readout =================
   Read-only observation: frame/timecode/state/speed/counts as text and
   as screen-space rects the render adapter can draw. Default off in
   release builds; never feeds back into game logic. */
typedef struct {
    uint8_t show_frame, show_timecode, show_state, show_speed, show_counts;
} CE_OverlayConfig;

typedef struct { CE_OverlayConfig cfg; } CE_Overlay;
typedef struct { int16_t x, y, w, h; uint32_t color; } CE_OverlayRect;

void ce_overlay_configure(CE_Overlay *ov, const CE_OverlayConfig *cfg);
int  ce_overlay_enabled(const CE_Overlay *ov);
/* "F1900 00:00:31.667 FF40 LVL SPD 0.181 ENT 10 PRT 260" (fields per cfg;
   tick_rate converts tick to timecode). Returns chars written. */
int  ce_overlay_format(const CE_Overlay *ov, const CE_Diagnostics *d,
                       const char *state_name, uint32_t tick_rate,
                       char *buf, uint32_t buf_size);
/* Expand text into filled rects (3x5 font, scale = pixel size).
   Returns rect count, capped at max_rects. */
uint32_t ce_overlay_text_rects(const char *text, int x, int y, int scale,
                               uint32_t color, CE_OverlayRect *rects,
                               uint32_t max_rects);
/* Draw background bar + text into an ARGB pixel buffer. */
void ce_overlay_draw_pixels(const CE_Overlay *ov, const CE_Diagnostics *d,
                            const char *state_name, uint32_t tick_rate,
                            uint32_t *pixels, int width, int height);

/* ================= ce_keyframe: automatic capture marks =================
   Decides WHEN to capture (mark table / segment boundary / event /
   interval) and records a manifest; grabbing pixels is the host's job.
   Same tick never captures twice. */
#define CE_KEYFRAME_MAX 64
typedef struct {
    uint64_t tick;
    char     label[24];
} CE_KeyframeMark;

typedef struct {
    CE_KeyframeMark marks[CE_KEYFRAME_MAX];
    uint32_t count;
    uint8_t  on_segment_boundary;
    uint16_t on_event_type;      /* 0 = off */
    uint64_t interval;           /* 0 = off */
    uint64_t captured, last_capture_tick;
    uint8_t  have_captured;
} CE_Keyframe;

void ce_keyframe_init(CE_Keyframe *kf);
int  ce_keyframe_add(CE_Keyframe *kf, uint64_t tick, const char *label);
void ce_keyframe_on_segment_boundary(CE_Keyframe *kf, int enable);
void ce_keyframe_on_event(CE_Keyframe *kf, uint16_t event_type);
void ce_keyframe_set_interval(CE_Keyframe *kf, uint64_t interval);
/* 1 if a capture is due this tick; label_out (24 bytes) gets the mark
   label or a generated one ("boundary"/"event"/"interval"). */
int  ce_keyframe_check(CE_Keyframe *kf, uint64_t tick, int is_boundary,
                       uint16_t event_type, char *label_out);
void ce_keyframe_manifest_line(FILE *fp, uint64_t tick, const char *label);

/* ================= P2 ================= */

/* ================= ce_state: state container =================
   Engine owns registration and switching mechanics; the game owns what
   each state does. A state never destroys itself inside update():
   ce_state_request() only records intent, ce_state_commit() applies it
   at a tick boundary (exit old -> enter new). Requesting the current
   state is a no-op; requesting an unregistered id is counted and
   ignored. State id 0 is reserved for "no state". */
#define CE_STATE_MAX 32
typedef uint32_t CE_StateID;
typedef struct {
    void (*enter)(void *user, CE_StateID from, uint64_t tick);
    void (*update)(void *user, uint64_t tick);
    void (*render)(void *user, float alpha);
    void (*exit)(void *user, CE_StateID to, uint64_t tick);
} CE_StateOps;

typedef struct {
    CE_StateID id;
    CE_StateOps ops;
    void *user;
    uint8_t registered;
} CE_StateSlot;

typedef struct {
    CE_StateSlot slots[CE_STATE_MAX];
    CE_StateID current;          /* 0 = none yet */
    CE_StateID pending;          /* 0 = no switch requested */
    uint64_t entered_tick;
    uint64_t transitions, rejected;
} CE_StateMachine;

void       ce_state_init(CE_StateMachine *sm);
void       ce_state_reset(CE_StateMachine *sm); /* keep registrations */
/* Returns 1 if registered (re-registering an id replaces its ops). */
int        ce_state_register(CE_StateMachine *sm, CE_StateID id,
                             const CE_StateOps *ops, void *user);
int        ce_state_is_registered(const CE_StateMachine *sm, CE_StateID id);
void       ce_state_request(CE_StateMachine *sm, CE_StateID next);
/* Apply a pending switch at this tick boundary. Returns 1 if switched. */
int        ce_state_commit(CE_StateMachine *sm, uint64_t tick);
CE_StateID ce_state_current(const CE_StateMachine *sm);
CE_StateID ce_state_pending(const CE_StateMachine *sm);
uint64_t   ce_state_ticks_in(const CE_StateMachine *sm, uint64_t tick);
/* Forward to the current state's callbacks (no-ops if unset). */
void       ce_state_update(CE_StateMachine *sm, uint64_t tick);
void       ce_state_render(CE_StateMachine *sm, float alpha);

/* ================= ce_entity: fixed pool + generation ids =================
   Common lifecycle only: id, type, team, health, transform, velocity.
   No catch-all actor with forty optional fields and no ECS; behaviour
   components are game-side. Ids pack (generation << 8) | (slot + 1),
   so an id captured before destroy never resolves to the entity that
   later reuses the slot. Id 0 is never valid. */
#define CE_ENTITY_MAX 256
typedef uint32_t CE_EntityID;

typedef struct {
    CE_Entity items[CE_ENTITY_MAX];
    uint16_t generation[CE_ENTITY_MAX];
    uint32_t active_count;
    uint64_t created, destroyed;
} CE_World;

void        ce_world_init(CE_World *w);
void        ce_world_reset(CE_World *w);   /* empty pool, ids invalidated */
/* Returns the new id, or 0 if the pool is full. Scale defaults to 1. */
CE_EntityID ce_entity_create(CE_World *w, uint16_t type, int16_t team,
                             float health);
CE_Entity  *ce_entity_get(CE_World *w, CE_EntityID id);
const CE_Entity *ce_entity_get_const(const CE_World *w, CE_EntityID id);
/* Returns 1 if a live entity was destroyed (stale ids are ignored). */
int         ce_entity_destroy(CE_World *w, CE_EntityID id);
void        ce_entity_set_active(CE_World *w, CE_EntityID id, int active);
uint32_t    ce_entity_active_count(const CE_World *w);
/* Integrate velocity into position for active entities, one tick. */
void        ce_world_update(CE_World *w);
/* Visit active entities in slot order (stable, deterministic). */
typedef void (*CE_EntityCallback)(void *user, const CE_Entity *e);
void        ce_world_foreach(const CE_World *w, CE_EntityCallback cb,
                             void *user);
/* Visit every live entity including dormant ones (logging/QA). */
void        ce_world_foreach_all(const CE_World *w, CE_EntityCallback cb,
                                 void *user);

/* ================= ce_score: ledger, not rating rules =================
   Engine keeps the books (points by reason, kills/hits/shots, combo);
   the game owns the point table and the grade thresholds. The total
   floors at 0: penalties can erase points, never create debt. */
enum {
    CE_SCORE_KILL = 0,
    CE_SCORE_HIT,
    CE_SCORE_BONUS,
    CE_SCORE_PENALTY,
    CE_SCORE_REASON_COUNT
};
typedef uint32_t CE_ScoreReason;

typedef struct {
    int64_t  score;
    int64_t  by_reason[CE_SCORE_REASON_COUNT];
    uint32_t kills, hits, shots;
    uint32_t combo, max_combo;
} CE_ScoreBoard;

void    ce_score_reset(CE_ScoreBoard *s);
void    ce_score_add(CE_ScoreBoard *s, int32_t points, CE_ScoreReason r);
void    ce_score_record_shot(CE_ScoreBoard *s);
void    ce_score_record_hit(CE_ScoreBoard *s);
/* Kill: kills++, combo++ (max tracked). Points are the game's table. */
void    ce_score_record_kill(CE_ScoreBoard *s, int32_t points);
void    ce_score_break_combo(CE_ScoreBoard *s);
float   ce_score_accuracy(const CE_ScoreBoard *s);      /* hits/shots, 0..1 */
float   ce_score_kill_rate(const CE_ScoreBoard *s,
                           uint32_t total_enemies);     /* kills/total, 0..1 */

/* ================= ce_level: segment/wave/checkpoint framework =================
   Data-driven tables the game fills; the engine advances them by tick.
   Segments are [start_tick, end_tick) and must be added in order
   without overlap. Waves fire at their trigger tick, but if the game
   reports max_active live enemies the wave stays pending (deferred,
   never dropped) until capacity frees. Checkpoints are one-shot marks
   (supply ring, branch point, boss phase). No script language. */
#define CE_LEVEL_SEGMENTS_MAX 32
#define CE_LEVEL_WAVES_MAX    64
#define CE_LEVEL_CHECKPOINTS_MAX 32

typedef struct {
    const char *name;            /* game-owned string, may be NULL */
    uint64_t start_tick, end_tick;
    uint32_t state_id;           /* ce_state id for this segment, 0 = none */
} CE_LevelSegment;

typedef struct {
    uint64_t trigger_tick;
    uint16_t enemy_type;
    uint8_t  count;
    float spawn_x[8], spawn_y[8], spawn_z[8];
} CE_Wave;

typedef struct {
    uint64_t tick;
    uint32_t checkpoint_id;
} CE_Checkpoint;

enum {
    CE_LEVEL_EVENT_SEGMENT = 1,
    CE_LEVEL_EVENT_WAVE,
    CE_LEVEL_EVENT_CHECKPOINT
};
typedef struct {
    uint32_t kind;               /* CE_LEVEL_EVENT_* */
    uint64_t tick;
    uint32_t index;              /* segment/wave/checkpoint table index */
    uint32_t id;                 /* state_id / enemy_type / checkpoint_id */
} CE_LevelEvent;
typedef void (*CE_LevelCallback)(void *user, const CE_LevelEvent *e);

typedef struct {
    CE_LevelSegment segments[CE_LEVEL_SEGMENTS_MAX];
    uint32_t segment_count;
    CE_Wave waves[CE_LEVEL_WAVES_MAX];
    uint8_t wave_fired[CE_LEVEL_WAVES_MAX];
    uint32_t wave_count;
    CE_Checkpoint checkpoints[CE_LEVEL_CHECKPOINTS_MAX];
    uint8_t checkpoint_fired[CE_LEVEL_CHECKPOINTS_MAX];
    uint32_t checkpoint_count;
    uint32_t max_active;         /* 0 = waves never defer */
    int32_t  current_segment;    /* -1 before the first segment */
    uint64_t waves_fired, waves_deferred, checkpoints_hit;
} CE_Level;

/* Settlement output: filled by the game, formatted by the game. */
typedef struct {
    int64_t  route_score;
    uint32_t kills, hits, shots, max_combo;
    uint32_t damage_taken;
    uint8_t  boss_result;        /* game-defined: destroyed/escaped/failed */
    uint8_t  wingman_alive;
    uint32_t secret_flags;
    uint64_t duration_ticks;
} CE_LevelResult;

void ce_level_init(CE_Level *lv);
void ce_level_reset(CE_Level *lv);  /* re-arm tables for the next loop */
/* Adders return 1 on success, 0 on capacity/invalid (empty or
   overlapping/out-of-order segment, wave count over spawn table). */
int  ce_level_add_segment(CE_Level *lv, const CE_LevelSegment *seg);
int  ce_level_add_wave(CE_Level *lv, const CE_Wave *wave);
int  ce_level_add_checkpoint(CE_Level *lv, uint64_t tick, uint32_t id);
void ce_level_set_max_active(CE_Level *lv, uint32_t max_active);
/* Advance to tick: fire segment entries, due waves (subject to the
   active-enemy capacity) and checkpoints, in that order. Segment and
   checkpoint events fire exactly once per loop; call every tick (a
   jump fires everything missed, in table order). */
void ce_level_update(CE_Level *lv, uint64_t tick, uint32_t active_enemies,
                     CE_LevelCallback cb, void *user);
/* Segment index containing tick, or -1. Pure lookup, no side effects. */
int32_t ce_level_segment_at(const CE_Level *lv, uint64_t tick);
int     ce_level_is_boundary(const CE_Level *lv, uint64_t tick);
/* 0..1 progress through the current segment at tick. */
float   ce_level_progress(const CE_Level *lv, uint64_t tick);
uint64_t ce_level_duration(const CE_Level *lv); /* last segment end, 0 if none */

#ifdef __cplusplus
}
#endif
#endif /* CHRONO_ENGINE_H */
