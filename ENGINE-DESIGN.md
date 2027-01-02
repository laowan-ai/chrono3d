# chrono_engine 游戏引擎设计

> 来源：2027-01-02 模块化方案 + 补充需求（关卡系统、overlay/timecode、排错日志、自动关键帧截图）。
> 基线：attract demo 75 秒 / 4500 帧 / 60Hz，标题→选角→过场→第一关城市峡谷→宇宙陨石→Boss 攻击母舰→结算→回片头无缝循环。
> 原则：**通用引擎管时间、状态、对象生命周期、事件传递和资源调度；游戏管演出、敌人行为、镜头脚本、关卡节奏和具体规则。**
> 状态：P0（core/event/timeline/log）与 P1（audio/input/particle/overlay/keyframe/render_adapter）已实现并接入 attract，单元测试 + frame oracle + 日志回归全过（`tests/run.sh`）；P2（state/entity/score/level）已实现并接入 attract（状态机接管段切换、关卡表驱动段/波次/检查点、实体池接管日志实体、分数账本接事件计分且结算总分不变），单元测试 + frame oracle + 日志回归全过。overlay/keyframe-manifest 为 opt-in，默认关时画面与拆分前逐关键帧一致。

## 1. 模块总表

| 模块 | 复用价值 | 抽取建议 | 边界 |
|---|---|---|---|
| ce_core 游戏 Loop | 极高 | P0 抽取 | 固定 60Hz tick、渲染解耦、退出、时间累计、追帧策略；不含场景规则 |
| ce_event 事件系统 | 极高 | P0 抽取 | 传递已发生的事实（敌机被击毁）；不决定加分/音乐/爆炸颜色 |
| ce_timeline 关卡时间轴 | 中高 | P0 抽调度器 | 帧号事件、分段、一次性触发、确定性重放；具体剧本留游戏 |
| ce_level 关卡系统 | 高 | P0/P1 抽框架 | 段落表、波次表、检查点、路线分支接口、结算输出；具体关卡数据留游戏 |
| ce_audio 音频事件 | 极高 | P1 抽取 | 事件时间戳、tick→sample 绝对映射、SPSC 队列、优先级、线程隔离 |
| ce_input 输入 | 高 | P1 抽采样层 | 键盘/手柄、pressed/held/released、动作映射、输入快照；自动驾驶是游戏层输入源 |
| ce_particle 粒子 | 高 | P1 抽池与模拟器 | 固定池、确定性随机、生命周期、批量输出；爆炸形状/颜色留游戏 |
| ce_state 状态机 | 高 | P2 已抽容器 | 注册、切换请求、tick 边界 commit、enter/exit 回调；具体状态留游戏 |
| ce_entity 角色/实体 | 高易过度抽象 | P2 已抽基础层 | ID、变换、速度、生命、阵营、生命周期；Fighter/Boss 技能留游戏。不上复杂 ECS |
| ce_score 分数 | 中高 | P2 已抽账本 | 加分、连击、击毁/命中统计；分数表与评级规则留游戏 |
| ce_overlay 叠加渲染 | 高 | P1 抽取 | frame/timecode 烧录、HUD 调试层、诊断面板；开关与内容由游戏配置 |
| ce_log 排错日志 | 高 | P0 抽取 | 逐 tick 记录状态、角色、精灵位置、速度、对象数；可回放对比 |
| ce_keyframe 自动关键帧截图 | 高 | P1 抽取 | 按帧号/段边界/事件自动截图、哈希、QA 清单生成 |
| ce_render_adapter 渲染适配 | 高 | P1 抽取 | 连接 nativeshvc，不拥有游戏规则；后端限制不泄漏到规则层 |

## 2. 各模块接口

### 2.1 ce_core：唯一模拟时钟
```c
typedef struct {
    uint64_t tick;
    uint64_t accumulator_ns;
    uint32_t tick_hz;            /* 60 */
    uint32_t max_catchup_ticks;
    uint8_t  running;
} CE_Clock;

typedef struct {
    double frame_ms, update_ms, render_ms;
    uint32_t ticks_this_frame, dropped_ticks;
} CE_PerfStats;

void     ce_clock_init(CE_Clock *c, uint32_t tick_hz);
uint32_t ce_clock_advance(CE_Clock *c, uint64_t elapsed_ns, uint32_t max_ticks);
uint64_t ce_clock_tick(const CE_Clock *c);
void     ce_clock_stop(CE_Clock *c);
void     ce_game_update_tick(CE_Game *g);
void     ce_game_render(CE_Game *g, float alpha);
```
约束：逻辑只读整数 tick，不自累计浮点秒；渲染插值不反写模拟；超追帧上限必须记录 dropped，不能悄悄减速；只暴露一种时间推进入口（禁止 AM_Update 与 AM_UpdateElapsed 并行推进）。
教训锚点：attract 后半段减速根因是运动时钟与阶段时钟共用 fticks 且各段斜率不同（宇宙段 0.25×）。引擎层时钟必须单调恒定，阶段由帧段决定，运动与阶段解耦。

### 2.2 ce_event：事件队列
```c
typedef struct {
    uint64_t tick;
    uint32_t sequence;      /* 同 tick 内确定顺序 */
    uint16_t type;
    uint16_t priority;
    uint32_t source_id;     /* 空间音频/归属 */
    float    value;
    uint32_t seed;
} CE_Event;

int  ce_event_push(CE_EventQueue *q, const CE_Event *e);
void ce_event_dispatch(CE_EventQueue *q, uint64_t tick, CE_EventCallback cb, void *user);
void ce_event_queue_reset(CE_EventQueue *q);
```
队列满丢低优先级（子弹音效），不丢 Boss 爆炸/玩家受击。

### 2.3 ce_timeline + ce_level：关卡系统
```c
typedef struct {
    uint64_t start_tick, end_tick;
    uint32_t event_id;
    uint32_t flags;         /* 一次性/区间/重复 */
} CE_TimelineEntry;

void ce_timeline_reset(CE_Timeline *tl);
int  ce_timeline_add(CE_Timeline *tl, const CE_TimelineEntry *e);
void ce_timeline_update(CE_Timeline *tl, uint64_t tick, CE_TimelineCallback cb, void *user);

/* 关卡框架：数据驱动，游戏填表 */
typedef struct {
    const char *name;
    uint64_t start_tick, end_tick;
    uint32_t state_id;
} CE_LevelSegment;

typedef struct {
    uint64_t trigger_tick;
    uint16_t enemy_type;
    uint8_t  count;
    float spawn_x[8], spawn_y[8], spawn_z[8];
} CE_Wave;

typedef struct {
    int64_t  route_score;
    uint32_t damage_taken;
    uint8_t  boss_result;      /* 击毁/逃逸/失败 */
    uint8_t  wingman_alive;
    uint32_t secret_flags;
} CE_LevelResult;              /* 结算输出，不写死在画面里 */
```
关卡系统职责：段落表推进、波次按帧生成（清怪快不提前、同时活动上限、延迟低优先级）、检查点/补给环、路线分支选择接口、Boss 阶段状态机容器、结算数据输出。第一关规格：150 秒/9000 帧七段、8 波敌机、武器三段、护盾断翼、僚机 4200 帧登场、Boss 六部位三阶段——这些是游戏数据，不是引擎默认。
不做：脚本解释器、条件表达式语言、可视化编辑器。数组够用。

### 2.4 ce_audio：音频事件与采样时钟
```c
typedef struct {
    uint64_t sample_position;
    uint16_t sound_id;
    uint16_t priority;
    float volume, pan;
} CE_AudioCommand;

uint64_t ce_tick_to_sample(uint64_t tick, uint32_t sample_rate, uint32_t tick_rate);
void ce_audio_consume_commands(CE_AudioMixer *m, const CE_AudioCommand *cmds, uint32_t n);
```
22050/60=367.5，每帧样本数 367/368 交替，必须按绝对 tick 算采样位置，禁止每帧固定 367 累积漂移。线程边界：游戏线程产事件→路由层生成音频命令→音频线程只消费 PCM；音频回调不改实体/粒子/分数。音乐状态机（CITY/GATE/COMBAT/BOSS/ESCAPE/VICTORY/DEFEAT）属游戏层，引擎只管命令队列与混音 voice 上限（音乐 16、音效独立池）。

### 2.5 ce_input：采样与动作映射
```c
typedef struct {
    uint64_t tick;
    uint32_t held, pressed, released;
} CE_InputFrame;

void ce_input_poll(CE_InputSystem *in);
void ce_input_build_frame(CE_InputSystem *in, uint64_t tick, CE_InputFrame *out);
int  ce_input_down(const CE_InputFrame *f, uint32_t action);
int  ce_input_pressed(const CE_InputFrame *f, uint32_t action);
```
吸引模式自动驾驶实现为游戏层输入源 `chrono_wing_attract_build_input(g, tick, out)`，同一飞船逻辑可接真人或脚本。

### 2.6 ce_particle：固定池
```c
typedef struct {
    float position[3], velocity[3];
    float age, lifetime, size;
    uint32_t seed;
    uint16_t type;
    uint8_t  active;
} CE_Particle;

void     ce_particles_reset(CE_ParticleSystem *ps);
int      ce_particles_emit(CE_ParticleSystem *ps, const CE_ParticleDesc *d, uint64_t tick);
void     ce_particles_update(CE_ParticleSystem *ps, uint64_t tick);
uint32_t ce_particles_active_count(const CE_ParticleSystem *ps);
```
随机数由系统种子+事件种子控制，禁用全局 rand()；更新用固定 tick。上限 512。

### 2.7 ce_state：状态容器
```c
typedef uint32_t CE_StateID;
typedef struct {
    void (*enter)(void *user);
    void (*update)(void *user, uint64_t tick);
    void (*render)(void *user, float alpha);
    void (*exit)(void *user);
} CE_StateOps;

int  ce_state_register(CE_StateMachine *sm, CE_StateID id, const CE_StateOps *ops, void *user);
void ce_state_request(CE_StateMachine *sm, CE_StateID next);
void ce_state_commit(CE_StateMachine *sm);   /* tick 边界统一 exit→enter */
CE_StateID ce_state_current(const CE_StateMachine *sm);
```
状态不在自己 update 里销毁自己。

### 2.8 ce_entity：实体基础层
```c
typedef uint32_t CE_EntityID;   /* 固定池 + generation，防旧 ID 指向复用槽 */
typedef struct { float position[3], rotation[3], scale[3]; } CE_Transform;
typedef struct {
    CE_EntityID id;
    uint32_t flags;
    uint16_t type;
    int16_t  team;
    float health;
    CE_Transform transform;
    float velocity[3];
    uint8_t active;
} CE_Entity;

CE_EntityID ce_entity_create(CE_World *w, uint16_t type);
CE_Entity  *ce_entity_get(CE_World *w, CE_EntityID id);
void ce_entity_destroy(CE_World *w, CE_EntityID id);
void ce_entity_pool_reset(CE_World *w);
```
禁止万能 CE_Actor 四十可选字段；公共部分统一，行为按需加。

### 2.9 ce_score：账本
```c
typedef struct {
    int64_t score;
    uint32_t kills, hits, shots, combo, max_combo;
} CE_ScoreBoard;

void  ce_score_reset(CE_ScoreBoard *s);
void  ce_score_add(CE_ScoreBoard *s, int32_t points, CE_ScoreReason reason);
void  ce_score_record_shot(CE_ScoreBoard *s);
void  ce_score_record_hit(CE_ScoreBoard *s);
float ce_score_accuracy(const CE_ScoreBoard *s);
```

### 2.10 ce_overlay：叠加渲染（补充需求）
职责：在画面上烧录调试信息，QA 定位问题帧。已验证形式：ffmpeg drawtext 版 `attract-demo-tc.mp4` 左下角 `F帧号 时:分:秒.毫秒 ff秒内帧` 白字黑底；引擎内应原生支持，避免事后转码。
```c
typedef struct {
    uint8_t show_frame;       /* F2326 */
    uint8_t show_timecode;    /* 00:00:38.767 ff46 */
    uint8_t show_state;       /* 当前状态/段名 */
    uint8_t show_speed;       /* 物理速度/视觉速度 */
    uint8_t show_counts;      /* 实体/粒子/子弹数 */
    uint8_t show_fps;
} CE_OverlayConfig;

void ce_overlay_configure(CE_Overlay *ov, const CE_OverlayConfig *cfg);
void ce_overlay_draw(CE_Overlay *ov, const CE_Diagnostics *d);  /* 渲染后、截图前 */
```
规则：overlay 不参与游戏逻辑；正式版默认关、QA 版开；字体用内嵌 5×7 像素字体；位置避开 HUD 主信息区（左下角）；截图系统截到的关键帧带 overlay 与否可配置（QA 对比设计用带帧号版）。

### 2.11 ce_log：排错日志（补充需求）
职责：逐 tick 记录可回放的状态快照，出问题时定位到帧、对比修复前后。
```c
typedef struct {
    uint64_t tick;
    uint32_t state_id;
    float frame_ms, update_ms, render_ms;
    uint32_t entity_count, projectile_count, particle_count;
    uint32_t collision_tests, event_queue_depth;
    float player_speed, camera_speed, background_speed;  /* 物理速度 */
    float visual_speed_px;                               /* 视觉速度 px/s */
} CE_Diagnostics;

void ce_log_open(CE_Log *log, const char *path, uint32_t flags);
void ce_log_tick(CE_Log *log, const CE_Diagnostics *d);
void ce_log_entity(CE_Log *log, uint64_t tick, const CE_Entity *e);   /* 角色/精灵位置 */
void ce_log_event(CE_Log *log, const CE_Event *e);
void ce_log_close(CE_Log *log);
```
记录内容：每 tick 状态 ID、段名、玩家/僚机/Boss/敌机位置与速度、精灵位置、护盾/武器等级、分数、对象计数、事件序列。格式：一行一 tick 的文本/CSV，可 grep、可 diff 两轮运行。物理速度与视觉速度分开记：物理稳而视觉降→查相机/FOV/参照物密度；物理也降→查 dt/tick（本次减速即物理层斜率问题，日志可直接暴露）。
确定性校验：同种子同输入，三轮关键状态哈希一致；日志哈希纳入验收。

### 2.12 ce_keyframe：自动关键帧截图（补充需求）
职责：按规则自动截图，供关键帧对比游戏设计、人工 QA、回归对比。
```c
typedef struct {
    uint64_t tick;
    const char *label;        /* title/select/level/space/boss/settlement */
} CE_KeyframeMark;

void ce_keyframe_add(CE_Keyframe *kf, uint64_t tick, const char *label);
void ce_keyframe_on_segment_boundary(CE_Keyframe *kf, int enable);
void ce_keyframe_on_event(CE_Keyframe *kf, uint16_t event_type);
int  ce_keyframe_maybe_capture(CE_Keyframe *kf, uint64_t tick, const char *out_dir);
```
触发源：指定帧号表、段边界前后帧（如 f2339/f2340 对比转场）、关键事件（爆炸、过门、Boss 阶段切换）、固定间隔抽帧。输出：PNG + 帧号命名 + 哈希清单（unique 帧数、相邻重复检测、段边界 diff），自动生成 QA 清单 markdown。已验证流程：attract 九张关键帧（title/select/briefing/level/space/boss/bossboom/settlement/looptitle）逐张目检 + 帧哈希 4497/4500 unique + 7 段边界全 diff——引擎化后一键复现。

### 2.13 ce_render_adapter
```c
void ce_render_adapter_begin(void);
void ce_render_adapter_draw_mesh(uint32_t mesh_id, const CE_Transform *t, uint32_t color);
void ce_render_adapter_end(void);
```
nativeshvc 只出现在适配层（nshvc_draw_mesh 六参数、实例不带旋转等后端限制由适配器消化，不泄漏到规则层）。

## 3. 依赖关系

| 模块 | 可依赖 | 不应依赖 |
|---|---|---|
| ce_core | 平台时钟 | 场景、Boss、渲染 |
| ce_log / ce_overlay / ce_keyframe | ce_core、诊断快照 | 游戏规则（只读观测） |
| ce_state | ce_core | 具体状态 |
| ce_input | 平台输入适配器 | 自动驾驶 AI |
| ce_entity | ce_core、基础数学 | 模型 ID、敌机行为 |
| ce_score | 基础类型 | UI、评级动画 |
| ce_particle | ce_core、随机数 | nativeshvc、Boss 脚本 |
| ce_event | 基础类型 | 音频设备、游戏规则 |
| ce_audio | ce_event、音频后端 | 粒子、实体、分数 |
| ce_timeline / ce_level | ce_core、ce_event | 具体关卡剧本 |
| 游戏层 chrono_wing_attract | 全部通用模块 | 其他游戏规则 |

观测三件套（log/overlay/keyframe）只读不写：关掉它们游戏行为不变，验收含"关闭日志/粒子仍可完整运行"。

## 4. 迁移顺序

初期单头文件分区 `chrono_engine.h` + `chrono_engine.c`，接口稳定再拆文件。每阶段保留可运行版，迁移前后同输入同种子对照（帧号、对象数、事件顺序、分数、关键坐标），不许同时改速度/渲染/音频/粒子。

| 阶段 | 内容 | 完成标志 |
|---|---|---|
| 0 | 基线冻结：demo、帧日志、事件日志、关键帧 | 可复现原版 75 秒 |
| 1 | ce_core 固定时钟 + ce_log 诊断 | 4500 tick 精确，速度斜率可测 |
| 2 | ce_timeline + ce_event + ce_level 段落表 | 事件序列一致 |
| 3 | ce_audio 命令与采样映射 | 同 tick 音频触发位置一致 |
| 4 | ce_particle 池与生命周期 | 粒子数/寿命/随机一致 |
| 5 | ce_input + ce_state + ce_overlay | 按键退出、自动演示、烧录帧号正常 |
| 6 | ce_score + ce_entity + ce_keyframe 全自动 | 结算一致、无残留、QA 清单一键生成 |

兼容桥：现有 attract 先包装（AM_UpdateClock 调 ce_clock_step、AM_PlayEvent 转 CE_Event），迁移完删旧接口。循环复位单入口：
```c
void ce_game_reset_cycle(CE_Game *g);  /* timeline/event/particle/entity/score/audio/clock 全清 */
```
音频复位区分清待播命令与停当前 voice。抽取期间冻结 demo 移动速度与镜头参数，保证迁移前后可比。

## 5. 验收标准

| 项 | 标准 |
|---|---|
| 固定 tick | 60Hz，4500 次模拟，75.00 秒 |
| 确定性 | 同种子同输入三轮关键状态/日志哈希一致 |
| 时间轴/关卡 | 事件只触发规定次数；8 段边界无空档无重复 tick；波次按帧生成 |
| 速度 | 城市/宇宙/Boss 基准巡航一致，非特效区间误差 ≤5%（修复后实测帧差分 5.67/6.37/6.33） |
| 音频 | tick→sample 绝对映射无累积误差；音画偏移 <100ms |
| 粒子 | 固定种子发射/寿命/回收一致；上限 512 |
| 输入 | pressed/held/released 语义正确；吸引模式不依赖真人输入 |
| 分数 | 同击毁/命中事件得相同结算 |
| 性能 | 平均帧 ≤12ms，P95 ≤16.67ms，记录 P99/最大；普通场景动态三角 ≤2500，Boss ≤4000；活动敌机 ≤16，玩家子弹 ≤64，敌弹 ≤128；每帧不 malloc/free |
| overlay | 帧号/timecode 与实际帧一致（抽检 F1900=00:00:31.667、末帧 F4499） |
| 日志 | 逐 tick 状态/角色/精灵位置齐全，两轮可 diff |
| 关键帧 | 指定帧/段边界/事件自动出图，哈希清单生成，段边界全 diff |
| 循环 | 4499→0 无残留，三轮事件序列一致；对象数回初始 ±2 |
| 退出 | 任意状态可退出，不被切场景/复位吞掉 |
| 可关闭性 | 关音频/粒子/日志/overlay 仍可完整运行 |

## 6. 交付物划分

- **chrono_engine（通用）**：core、event、timeline、level 框架、audio、input、particle、state、entity、score、overlay、log、keyframe、render_adapter、诊断。
- **chrono_wing_attract（游戏）**：75 秒剧本、标题/选角/过场/结算、首都星路线、陨石行为、母舰 Boss、自动驾驶、模型、音效选择、HUD、音乐编排。
- 参考素材在 `~/workspace/assets-ref/` 登记，只作仿照分析，不进引擎与公开 repo。
