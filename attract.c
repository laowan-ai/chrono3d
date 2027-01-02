/* Attract mode: title->select->briefing->level->space->boss->settlement->title, 4500f@60. Level/boss = true-3D nativeshvc scene; menu screens drawn into nativeshvc image with embedded 5x7 font. */
/* CHRONO WING canyon demo on nativeshvc: real 3D Fighter with banking,
   canyon walls streaming past, energy gates, enemy formation, twin
   lasers, speed particles, HUD crosshair. CPU rebuilds dynamic mesh
   every frame (instances have no rotation). Sky + 3D in two lists. */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>
#include "nshvc/nshvc.h"
#include "engine/nshvc_engine.h"
#include "engine/chrono_engine.h"
#include "engine/ce_render_adapter.h"
#define WIDTH 256
#define HEIGHT 224
#define DYN_MAX 90000
static int ticks; static int frame; static float fticks;
/* chrono_engine P0: ce_core clock drives frame, ce_timeline owns segment
   boundaries + scheduled events, ce_event carries them, ce_log observes.
   Segment/phase selection stays frame-driven and decoupled from the
   movement clock below (constant 0.533 tick/frame in draw()). */
static CE_Clock eng_clock; static CE_EventQueue eng_events;
static CE_Timeline eng_timeline; static CE_Log eng_log;
/* P1: audio commands, input snapshot, particle pool, overlay, keyframes */
static CE_AudioQueue eng_audio; static CE_AudioMixer eng_mixer;
static CE_InputSystem eng_input; static CE_InputFrame eng_frame_in;
static CE_ParticleSystem eng_particles;
static CE_Overlay eng_overlay; static int eng_overlay_on;
static CE_Keyframe eng_keyframes; static const char *eng_kf_manifest;
/* P2: state container owns segment switching, level table owns segment/
   wave/checkpoint schedule, entity pool owns log entities, score ledger
   owns points (game point table in on_eng_event). */
static CE_StateMachine eng_state; static CE_Level eng_level;
static CE_World eng_world; static CE_ScoreBoard eng_score;
static CE_LevelResult eng_result;
static CE_EntityID ent_player,ent_wing[2],ent_enemy[7],ent_boss;
enum { ACT_LEFT=1, ACT_RIGHT=2, ACT_UP=4, ACT_DOWN=8, ACT_FIRE=16,
       ACT_BOOST=32, ACT_BRAKE=64 };
static const char *eng_log_path; static int eng_log_entities;
enum { SEG_TITLE=1, SEG_SELECT, SEG_BRIEFING, SEG_LEVEL, SEG_SPACE,
       SEG_BOSS, SEG_SETTLEMENT, SEG_LOOPTITLE };
enum { EV_SEGMENT=1, EV_BOOM=100, EV_BOSS_TURRET=110, EV_BOSS_CORE=111,
       EV_LASER=120 };
static int cur_segment=SEG_TITLE; static uint64_t eng_events_seen;
static float log_px,log_py,log_pz,log_en[7][3]; static int log_en_on[7];
static void on_audio_cmd(void*u,const CE_AudioCommand*c){
  (void)u; ce_audio_mixer_play(&eng_mixer,c,8000); /* ~167ms at 48kHz */
}
static void on_eng_event(void*u,const CE_Event*e){
  (void)u; eng_events_seen++; ce_log_event(&eng_log,e);
  /* score ledger: engine keeps books, point values are game rules.
     3 kills x1200 + turret 4800 + core 20000 + clear bonus 100000
     = 128400 settlement total. */
  if(e->type>=EV_BOOM&&e->type<EV_BOOM+3){
    ce_score_record_hit(&eng_score); ce_score_record_kill(&eng_score,1200);
  }else if(e->type==EV_BOSS_TURRET){
    ce_score_record_hit(&eng_score); ce_score_add(&eng_score,4800,CE_SCORE_HIT);
  }else if(e->type==EV_BOSS_CORE){
    ce_score_record_hit(&eng_score); ce_score_record_kill(&eng_score,20000);
  }else if(e->type==EV_LASER){
    ce_score_record_shot(&eng_score); ce_score_record_shot(&eng_score);
  }else if(e->type==EV_SEGMENT&&e->source_id==SEG_SETTLEMENT){
    ce_score_add(&eng_score,100000,CE_SCORE_BONUS);
    memset(&eng_result,0,sizeof eng_result);
    eng_result.route_score=eng_score.score;
    eng_result.kills=eng_score.kills; eng_result.hits=eng_score.hits;
    eng_result.shots=eng_score.shots; eng_result.max_combo=eng_score.max_combo;
    eng_result.boss_result=1; eng_result.wingman_alive=2;
    eng_result.duration_ticks=ce_level_duration(&eng_level);
  }
  /* route fact -> audio command (game decides sound, engine queues) */
  CE_AudioCommand c; memset(&c,0,sizeof c);
  c.sample_position=ce_tick_to_sample(e->tick,48000,60);
  c.sound_id=e->type; c.priority=e->priority;
  c.volume=e->type==EV_LASER?0.5f:1.0f; c.pan=0;
  ce_audio_push(&eng_audio,&c);
  char lab[24];
  if(ce_keyframe_check(&eng_keyframes,e->tick,0,e->type,lab)
     &&eng_kf_manifest){
    FILE*fp=fopen(eng_kf_manifest,"a");
    if(fp){ce_keyframe_manifest_line(fp,e->tick,lab);fclose(fp);}
  }
}
static void on_timeline(void*u,uint32_t id,uint64_t tick){
  (void)u; CE_Event e; memset(&e,0,sizeof e); e.tick=tick;
  e.type=(uint16_t)id; e.priority=id==EV_LASER?1:9; e.source_id=id;
  ce_event_push(&eng_events,&e);
}
static void on_state_enter(void*u,CE_StateID from,uint64_t tick){
  (void)from; (void)tick; cur_segment=*(int*)u;
}
static void on_level(void*u,const CE_LevelEvent*e){
  (void)u;
  if(e->kind!=CE_LEVEL_EVENT_SEGMENT)return; /* waves/checkpoints: stats */
  ce_state_request(&eng_state,e->id);
  ce_state_commit(&eng_state,e->tick); /* tick boundary switch */
  CE_Event ev; memset(&ev,0,sizeof ev); ev.tick=e->tick;
  ev.type=EV_SEGMENT; ev.priority=5; ev.source_id=e->id;
  ce_event_push(&eng_events,&ev);
}
static void eng_setup(void){
  static const struct{const char*n;int f0,f1,id;} segs[]={
    {"title",0,480,SEG_TITLE},{"select",480,900,SEG_SELECT},
    {"briefing",900,1440,SEG_BRIEFING},{"level",1440,2340,SEG_LEVEL},
    {"space",2340,3240,SEG_SPACE},{"boss",3240,4020,SEG_BOSS},
    {"settlement",4020,4380,SEG_SETTLEMENT},
    {"looptitle",4380,4500,SEG_LOOPTITLE}};
  static int seg_ids[8];
  static const int booms[3]={1700,2050,2500};
  ce_clock_init(&eng_clock,60);
  ce_event_queue_init(&eng_events);
  ce_timeline_init(&eng_timeline);
  ce_state_init(&eng_state); ce_level_init(&eng_level);
  ce_world_init(&eng_world); ce_score_reset(&eng_score);
  memset(&eng_result,0,sizeof eng_result);
  for(unsigned i=0;i<sizeof segs/sizeof segs[0];i++){
    CE_LevelSegment ls={segs[i].n,(uint64_t)segs[i].f0,
                        (uint64_t)segs[i].f1,(uint32_t)segs[i].id};
    ce_level_add_segment(&eng_level,&ls);
    seg_ids[i]=segs[i].id;
    CE_StateOps ops={on_state_enter,NULL,NULL,NULL};
    ce_state_register(&eng_state,(CE_StateID)segs[i].id,&ops,&seg_ids[i]);
  }
  ce_level_set_max_active(&eng_level,16);
  { static const struct{int f,c;} waves[]={{1440,3},{1890,3},{2340,4}};
    for(unsigned i=0;i<sizeof waves/sizeof waves[0];i++){
      CE_Wave w; memset(&w,0,sizeof w);
      w.trigger_tick=(uint64_t)waves[i].f; w.enemy_type=3;
      w.count=(uint8_t)waves[i].c; ce_level_add_wave(&eng_level,&w);
    } }
  ce_level_add_checkpoint(&eng_level,1890,1);
  ce_level_add_checkpoint(&eng_level,3240,2);
  ce_level_add_checkpoint(&eng_level,4020,3);
  ce_state_request(&eng_state,SEG_TITLE);
  ce_state_commit(&eng_state,0);
  ent_player=ce_entity_create(&eng_world,1,1,100);
  ent_wing[0]=ce_entity_create(&eng_world,2,1,100);
  ent_wing[1]=ce_entity_create(&eng_world,2,1,100);
  for(int i=0;i<7;i++)ent_enemy[i]=ce_entity_create(&eng_world,3,-1,100);
  ent_boss=ce_entity_create(&eng_world,4,-1,1000);
  ce_entity_set_active(&eng_world,ent_boss,0); /* dormant until boss */
  for(int i=0;i<3;i++){
    CE_TimelineEntry e={(uint64_t)booms[i],(uint64_t)booms[i],
                       (uint32_t)(EV_BOOM+i),CE_TL_ONCE,0,0};
    ce_timeline_add(&eng_timeline,&e);
  }
  { CE_TimelineEntry e={3600,3600,EV_BOSS_TURRET,CE_TL_ONCE,0,0};
    ce_timeline_add(&eng_timeline,&e); }
  { CE_TimelineEntry e={3880,3880,EV_BOSS_CORE,CE_TL_ONCE,0,0};
    ce_timeline_add(&eng_timeline,&e); }
  { CE_TimelineEntry e={1440,1482,EV_LASER,CE_TL_REPEAT,0,0};
    ce_timeline_add(&eng_timeline,&e); }
  ce_audio_queue_init(&eng_audio); ce_audio_mixer_init(&eng_mixer,16);
  ce_input_init(&eng_input);
  /* raw bits = controller button positions; keyboard folds onto them */
  ce_input_map(&eng_input,15,ACT_LEFT); ce_input_map(&eng_input,13,ACT_RIGHT);
  ce_input_map(&eng_input,12,ACT_UP);   ce_input_map(&eng_input,14,ACT_DOWN);
  ce_input_map(&eng_input,0,ACT_FIRE);  ce_input_map(&eng_input,2,ACT_FIRE);
  ce_input_map(&eng_input,5,ACT_BOOST); ce_input_map(&eng_input,4,ACT_BRAKE);
  ce_particles_init(&eng_particles,20270102u);
  { /* ambient speed-particle field: pool owns storage/lifecycle,
       placement formula stays game-side in draw_particles */
    static const uint32_t pcol[4]={0xFFFFFFFF,0xFFFFE8B0,0xFFB0E8FF,0xFFFFD24A};
    for(int i=0;i<260;i++){
      CE_ParticleDesc d; memset(&d,0,sizeof d);
      d.position[0]=(ce_hash_frand(i*3+72)-0.5f)*52.0f;
      d.position[1]=-18.0f+ce_hash_frand(i*3+73)*24.0f;
      d.lifetime_ticks=0; d.size=1; d.seed=(uint32_t)i; d.type=1;
      d.color=pcol[i%4];
      ce_particles_emit(&eng_particles,&d);
    }
  }
  { CE_OverlayConfig oc={1,1,1,1,1};
    ce_overlay_configure(&eng_overlay,eng_overlay_on?&oc:
      &(CE_OverlayConfig){0,0,0,0,0}); }
  ce_keyframe_init(&eng_keyframes);
  ce_keyframe_on_segment_boundary(&eng_keyframes,1);
  ce_keyframe_on_event(&eng_keyframes,EV_BOSS_CORE);
  { static const struct{int f;const char*l;} marks[]={
      {240,"title"},{700,"select"},{1200,"briefing"},{1900,"level"},
      {2800,"space"},{3700,"boss"},{3900,"bossboom"},{4200,"settlement"},
      {4450,"looptitle"}};
    for(unsigned i=0;i<sizeof marks/sizeof marks[0];i++)
      ce_keyframe_add(&eng_keyframes,(uint64_t)marks[i].f,marks[i].l);
  }
  ce_log_open(&eng_log,eng_log_path,
              CE_LOG_TICKS|CE_LOG_EVENTS|
              (eng_log_entities?CE_LOG_ENTITIES:0));
}
static CE_RenderAdapter ra;
static nshvc_mesh ground;
static nshvc_image checker, sky;
static nshvc_mesh_vertex dyn_v[DYN_MAX];
static CE_DynMesh dynb={dyn_v,0,DYN_MAX};
#define dyn_n dynb.n
static float frand(int i){return ce_hash_frand(i);}
static uint32_t shade(uint32_t c,float k){return ce_shade(c,k);}
static void dtri(float a[3],float b[3],float c_[3],uint32_t col){ce_dyn_tri(&dynb,a,b,c_,col);}
static void dquad(float a[3],float b[3],float c_[3],float d[3],uint32_t col){ce_dyn_quad(&dynb,a,b,c_,d,col);}
static void dbox(float cx,float y0,float cz,float hw,float h,float hd,uint32_t col){
  ce_dyn_box(&dynb,cx,y0,cz,hw,h,hd,col);
}
/* transform local point by roll(z)+pitch(x) around centre */
static void xf(float out[3],float cx,float cy,float cz,float x,float y,float z,float roll,float pitch){
  float cr=cosf(roll),sr=sinf(roll),cp=cosf(pitch),sp=sinf(pitch);
  float x1=x*cr-y*sr, y1=x*sr+y*cr;
  float y2=y1*cp-z*sp, z2=y1*sp+z*cp;
  out[0]=cx+x1;out[1]=cy+y2;out[2]=cz+z2;
}
static void ttri(float cx,float cy,float cz,float roll,float pitch,float a[3],float b[3],float c[3],uint32_t col){
  float A[3],B[3],C[3];xf(A,cx,cy,cz,a[0],a[1],a[2],roll,pitch);xf(B,cx,cy,cz,b[0],b[1],b[2],roll,pitch);xf(C,cx,cy,cz,c[0],c[1],c[2],roll,pitch);dtri(A,B,C,col);
}
static void tquad(float cx,float cy,float cz,float roll,float pitch,float a[3],float b[3],float c[3],float d[3],uint32_t col){
  ttri(cx,cy,cz,roll,pitch,a,b,c,col);ttri(cx,cy,cz,roll,pitch,a,c,d,col);
}
/* Fighter: nose +z, wings swept, blue/white/grey, canopy, twin engines */
static void dfighter(float cx,float cy,float cz,float s,float roll,float pitch){
  float nose[3]={0,0,4.6f*s}, tail[3]={0,0.2f*s,-2.8f*s};
  float wl[3]={-4.0f*s,0.5f*s,-2.2f*s}, wr[3]={4.0f*s,0.5f*s,-2.2f*s};
  float bl[3]={-0.9f*s,0.7f*s,-1.2f*s}, br[3]={0.9f*s,0.7f*s,-1.2f*s};
  float tl[3]={-0.9f*s,-0.7f*s,-1.2f*s}, tr[3]={0.9f*s,-0.7f*s,-1.2f*s};
  /* fuselage */
  tquad(cx,cy,cz,roll,pitch,nose,br,bl,(float[]){0,-0.8f*s,0.6f*s},0xFFD8DEE8);
  tquad(cx,cy,cz,roll,pitch,nose,(float[]){0,-0.8f*s,0.6f*s},tl,tr,0xFF8A94A8);
  tquad(cx,cy,cz,roll,pitch,br,tail,bl,bl,0xFFB8C0D0);
  /* wings blue with white tips */
  ttri(cx,cy,cz,roll,pitch,(float[]){-0.7f*s,0.3f*s,0.8f*s},wl,bl,0xFF2450C8);
  ttri(cx,cy,cz,roll,pitch,(float[]){0.7f*s,0.3f*s,0.8f*s},br,wr,0xFF2E62E0);
  ttri(cx,cy,cz,roll,pitch,wl,(float[]){-3.4f*s,0.45f*s,-0.6f*s},bl,0xFFFFFFFF);
  ttri(cx,cy,cz,roll,pitch,wr,br,(float[]){3.4f*s,0.45f*s,-0.6f*s},0xFFFFFFFF);
  /* G-diffusers */
  tquad(cx,cy,cz,roll,pitch,(float[]){-2.2f*s,0.1f*s,-0.4f*s},(float[]){-1.4f*s,0.1f*s,-0.4f*s},(float[]){-1.4f*s,-0.9f*s,-1.4f*s},(float[]){-2.2f*s,-0.9f*s,-1.4f*s},0xFF30C8FF);
  tquad(cx,cy,cz,roll,pitch,(float[]){1.4f*s,0.1f*s,-0.4f*s},(float[]){2.2f*s,0.1f*s,-0.4f*s},(float[]){2.2f*s,-0.9f*s,-1.4f*s},(float[]){1.4f*s,-0.9f*s,-1.4f*s},0xFF30C8FF);
  /* canopy */
  ttri(cx,cy,cz,roll,pitch,(float[]){0,-1.0f*s,0.9f*s},(float[]){-0.55f*s,-0.3f*s,-0.6f*s},(float[]){0.55f*s,-0.3f*s,-0.6f*s},0xFF18E0FF);
  /* tail fin + engine glow */
  ttri(cx,cy,cz,roll,pitch,(float[]){0,-0.4f*s,-1.0f*s},(float[]){0,-1.8f*s,-2.0f*s},tail,0xFF2450C8);
  tquad(cx,cy,cz,roll,pitch,(float[]){-0.7f*s,-0.5f*s,-2.25f*s},(float[]){0.7f*s,-0.5f*s,-2.25f*s},(float[]){0.7f*s,0.6f*s,-2.25f*s},(float[]){-0.7f*s,0.6f*s,-2.25f*s},0xFF66F6FF);
}
/* enemy fighter: dark angular, red eye */
static void denemy(float cx,float cy,float cz,float s,float roll){
  float nose[3]={0,0,-2.6f*s}, wl[3]={-3.2f*s,0.4f*s,1.6f*s}, wr[3]={3.2f*s,0.4f*s,1.6f*s};
  float bl[3]={-0.8f*s,0.6f*s,1.4f*s}, br[3]={0.8f*s,0.6f*s,1.4f*s};
  ttri(cx,cy,cz,roll,0,nose,wl,bl,0xFF3A3F4A);
  ttri(cx,cy,cz,roll,0,nose,br,wr,0xFF4A505E);
  ttri(cx,cy,cz,roll,0,nose,(float[]){0,-0.9f*s,0.4f*s},bl,0xFF5A6272);
  ttri(cx,cy,cz,roll,0,nose,br,(float[]){0,-0.9f*s,0.4f*s},0xFF6A7282);
  tquad(cx,cy,cz,roll,0,(float[]){-0.4f*s,-0.3f*s,-1.2f*s},(float[]){0.4f*s,-0.3f*s,-1.2f*s},(float[]){0.4f*s,0.3f*s,-1.2f*s},(float[]){-0.4f*s,0.3f*s,-1.2f*s},0xFFFF2040);
}
/* energy gate: vertical ring facing camera */
static void dgate(float cx,float cy,float cz,float r,float phase,uint32_t col){
  int seg=40;
  for(int i=0;i<seg;i++){
    float a0=phase+i*6.2832f/seg,a1=phase+(i+1)*6.2832f/seg;
    float p[4][3]={{cx+r*cosf(a0),cy+r*sinf(a0),cz},{cx+(r+0.7f)*cosf(a0),cy+(r+0.7f)*sinf(a0),cz},{cx+(r+0.7f)*cosf(a1),cy+(r+0.7f)*sinf(a1),cz},{cx+r*cosf(a1),cy+r*sinf(a1),cz}};
    float k=0.65f+0.35f*sinf(a0*4.0f);
    dquad(p[0],p[1],p[2],p[3],shade(col,k));
  }
}

/* dynamic space sky base: gradient + twinkling stars + drifting nebula glow.
   Real 3D background (planet/fleet/asteroids) is geometry in build_background. */
static void update_sky(void){
  static uint32_t sp[WIDTH*HEIGHT];
  float t=fticks/60.0f;
  for(int y=0;y<HEIGHT;y++){
    float f=y/(float)HEIGHT;
    int r=(int)(4+26*f),g=(int)(6+18*f),b=(int)(22+52*f);
    if(y>150){r=34;g=20;b=44;} /* horizon nebula band */
    uint32_t c=0xFF000000u|(r<<16)|(g<<8)|b;
    for(int x=0;x<WIDTH;x++)sp[y*WIDTH+x]=c;
  }
  /* nebula glow blobs drifting slowly */
  static const uint32_t neb[4]={0xFF3A1E5E,0xFF123A5E,0xFF5E1E3A,0xFF1E4A4A};
  for(int i=0;i<14;i++){
    int bx=(int)fmodf(frand(i*7+31)*320.0f - t*(2.0f+i%3),320.0f)-32;
    int by=8+(int)(frand(i*7+32)*110), br=18+(int)(frand(i*7+33)*34);
    for(int y=by-br;y<by+br;y++){if(y<0||y>=HEIGHT)continue;
      for(int x=bx-br;x<bx+br;x++){if(x<0||x>=WIDTH)continue;
        int dx=x-bx,dy=(y-by)*2; if(dx*dx+dy*dy<br*br && ((x+y+i)&1)) sp[y*WIDTH+x]=neb[i%4];}}
  }
  /* twinkling stars, parallax drift */
  for(int i=0;i<220;i++){
    int layer=i%3;
    int sx=(int)fmodf(frand(i*3+41)*WIDTH - t*(1.5f+layer*2.5f),WIDTH); if(sx<0)sx+=WIDTH;
    int sy=(int)(frand(i*3+42)*150);
    float tw=0.45f+0.55f*sinf(t*(2.0f+layer)+i*1.7f);
    int v=(int)(120+135*tw); if(v>255)v=255;
    sp[sy*WIDTH+sx]=0xFF000000u|(v<<16)|(v<<8)|255;
    if(layer==2&&sx+1<WIDTH)sp[sy*WIDTH+sx+1]=0xFFB0C8FF;
  }
  ce_render_image_write(sky,sp);
}
static void make_textures(void){
  checker=ce_render_image_create(128,128);
  static uint32_t px[128*128];
  for(int y=0;y<128;y++)for(int x=0;x<128;x++){
    int cell=((x/32)+(y/32))&1;
    uint32_t c=cell?0xFF2E4E5E:0xFF1E3644;
    if(x%32<2||y%32<2)c=0xFF4E8A9A;
    px[y*128+x]=c;
  }
  ce_render_image_write(checker,px);
  sky=ce_render_image_create(WIDTH,HEIGHT);
  update_sky();
}
static void make_ground(void){
  int nx=28,nz=64;ground=ce_render_mesh_create(nx*nz*6);
  static nshvc_mesh_vertex g[28*64*6];int n=0;
  for(int j=0;j<nz;j++)for(int i=0;i<nx;i++){
    float x0=-56.0f+i*4.0f,x1=x0+4.0f,z0=j*4.0f,z1=z0+4.0f;
    float p[4][3]={{x0,6,z0},{x1,6,z0},{x1,6,z1},{x0,6,z1}};
    float uv[4][2]={{0,0},{128,0},{128,128},{0,128}};int idx[6]={0,1,2,0,2,3};
    for(int k=0;k<6;k++){int q=idx[k];g[n++]=(nshvc_mesh_vertex){p[q][0],p[q][1],p[q][2],uv[q][0],uv[q][1],0xFFFFFFFF};}
  }
  ce_render_mesh_write(ground,g,n);
}
static void init(void){eng_setup();ce_render_init(&ra,WIDTH,HEIGHT,DYN_MAX);make_textures();make_ground();}
static void update(const nshvc_input*in){
  uint32_t raw=0,raw_p=0,raw_r=0;
  if(in){
    raw=in->controller[0].buttons;
    raw_p=in->controller[0].pressed; raw_r=in->controller[0].released;
    if(NSHVC_KEY_HELD(in,0x25))raw|=1u<<15; /* left arrow */
    if(NSHVC_KEY_HELD(in,0x27))raw|=1u<<13; /* right */
    if(NSHVC_KEY_HELD(in,0x26))raw|=1u<<12; /* up */
    if(NSHVC_KEY_HELD(in,0x28))raw|=1u<<14; /* down */
    if(NSHVC_KEY_HELD(in,0x20))raw|=1u<<0;  /* space = fire */
  }
  if(!raw){ /* autopilot input source: weave + laser bursts */
    if(frame>=1440&&frame<4020){
      raw|=(sinf(frame*0.014f)>0?1u<<13:1u<<15);
      if((frame/14)%3!=2)raw|=1u<<0;
    }
  }
  ce_input_build_frame_edges(&eng_input,(uint64_t)frame,raw,raw_p,raw_r,
                             &eng_frame_in);
  frame=(int)ce_clock_step(&eng_clock);
}

/* ===== true 3D cosmic background layer (geometry, parallax depth) ===== */
static void dplanet(float cx,float cy,float cz,float r,float rot){
  int lat=12,lon=18;
  static const uint32_t pc[4]={0xFF2E7AC8,0xFF3AA86E,0xFF2A5EA8,0xFF7AC8A8};
  for(int i=0;i<lat;i++){
    float th0=-1.5708f+3.1416f*i/lat, th1=-1.5708f+3.1416f*(i+1)/lat;
    for(int j=0;j<lon;j++){
      float ph0=rot+6.2832f*j/lon, ph1=rot+6.2832f*(j+1)/lon;
      float p[4][3];
      float th[2]={th0,th1},ph[2]={ph0,ph1};
      for(int k=0;k<4;k++){
        float T=th[k/2],P=ph[k%2];
        p[k][0]=cx+r*cosf(T)*sinf(P);p[k][1]=cy+r*sinf(T);p[k][2]=cz+r*cosf(T)*cosf(P);
      }
      if(p[0][2]<cz-r*0.15f)continue; /* back face cull approx */
      uint32_t c=pc[(i*7+j*3)%4];
      if(i<2||i>lat-3)c=0xFFE8F4FF; /* polar caps */
      float shade_k=0.55f+0.45f*cosf(ph0-rot);
      dquad(p[0],p[1],p[3],p[2],shade(c,shade_k));
    }
  }
  /* ring */
  for(int j=0;j<36;j++){
    float a0=j*6.2832f/36,a1=(j+1)*6.2832f/36;
    float p[4][3]={{cx+r*1.35f*cosf(a0),cy+r*0.34f*sinf(a0),cz+r*0.5f*sinf(a0)},
                   {cx+r*1.85f*cosf(a0),cy+r*0.46f*sinf(a0),cz+r*0.68f*sinf(a0)},
                   {cx+r*1.85f*cosf(a1),cy+r*0.46f*sinf(a1),cz+r*0.68f*sinf(a1)},
                   {cx+r*1.35f*cosf(a1),cy+r*0.34f*sinf(a1),cz+r*0.5f*sinf(a1)}};
    dquad(p[0],p[1],p[2],p[3],j&1?0xFFC8B088:0xFF9A8468);
  }
}
static void build_background(float cam_z){
  float t=fticks/60.0f;
  /* planet upper right, slow rotation, slight parallax sway */
  dplanet(42.0f+sinf(t*0.05f)*3.0f,-64.0f,cam_z+215.0f,27.0f,t*0.03f);
  /* small moon upper left */
  dplanet(-58.0f,-56.0f,cam_z+245.0f,10.0f,-t*0.02f);
  /* nebula 3D clusters: faceted low-contrast blocks far away */
  static const uint32_t neb3[4]={0xFF4A2A7A,0xFF1E4A7A,0xFF7A2A4A,0xFF1E6A6A};
  for(int i=0;i<26;i++){
    float rel=fmodf(frand(i*5+61)*320.0f-cam_z*0.25f,320.0f);if(rel<0)rel+=320.0f;
    float x=(frand(i*5+62)-0.5f)*260.0f, y=-70.0f+frand(i*5+63)*90.0f, z=cam_z+150.0f+rel*0.5f;
    float s2=6.0f+frand(i*5+64)*16.0f;
    dbox(x,y,z,s2,s2*0.45f,s2*0.6f,neb3[i%4]);
  }
  /* distant fleet: capital ships silhouettes crossing slowly */
  for(int i=0;i<5;i++){
    float fx=-140.0f+fmodf(t*(2.2f+i*0.7f)+i*67.0f,300.0f);
    float fy=-52.0f-i*6.0f+sinf(t*0.4f+i)*1.5f, fz=cam_z+190.0f+i*16.0f;
    dbox(fx,fy,fz,14.0f,2.2f,3.0f,0xFF2A3448);
    dbox(fx-8.0f,fy-3.0f,fz,3.0f,3.0f,2.4f,0xFF38445C);
    dbox(fx+13.0f,fy+0.6f,fz,3.5f,1.2f,2.0f,0xFF202A3C);
    for(int w=0;w<6;w++)dbox(fx-10.0f+w*4.0f,fy+0.4f,fz-3.1f,0.5f,0.5f,0.2f,(ticks/20+w+i)%3?0xFFFFD24A:0xFF66F6FF);
  }
  /* space station: hub + ring segments + spokes, rotating, left distance */
  {
    float sx=-48.0f,sy=-34.0f,sz=cam_z+185.0f;
    dbox(sx,sy,sz,3.0f,10.0f,3.0f,0xFF5A6A84);
    dbox(sx,sy-11.0f,sz,4.5f,2.0f,4.5f,0xFF7A8AA4);
    for(int j=0;j<16;j++){
      float a=t*0.12f+j*6.2832f/16;
      float px=sx+17.0f*cosf(a),py=sy+17.0f*sinf(a)*0.55f;
      dbox(px,py,sz+4.0f*sinf(a),2.6f,1.6f,1.6f,j&1?0xFF46566E:0xFF64748E);
      if(j%4==0)dbox((sx+px)/2,(sy+py)/2,sz,0.7f,0.7f,0.7f,0xFF38445C);
    }
    dbox(sx,sy+12.0f,sz,0.4f,3.0f,0.4f,(ticks/30)%2?0xFFFF4040:0xFF801818);
  }
  /* asteroid belt: tumbling rocks streaming past both sides (near parallax) */
  for(int i=0;i<44;i++){
    float rel=fmodf(frand(i*7+81)*190.0f-cam_z*1.15f,190.0f);if(rel<0)rel+=190.0f;
    float side=(i&1)?1.0f:-1.0f;
    float x=side*(26.0f+frand(i*7+82)*34.0f);
    float y=-26.0f+frand(i*7+83)*38.0f, z=cam_z+6.0f+rel;
    float s2=0.8f+frand(i*7+84)*2.6f;
    float a=t*(0.4f+frand(i*7+85))+i;
    uint32_t rc=i%3?0xFF6A5A4A:0xFF8A7A66;
    /* faceted rock: two pyramids */
    float top[3]={x+cosf(a)*s2*0.4f,y-s2,z},bot[3]={x-cosf(a)*s2*0.4f,y+s2,z};
    float q[4][3]={{x-s2,y,z-s2*0.6f},{x+s2,y,z-s2*0.6f},{x+s2*0.7f,y,z+s2},{x-s2*0.7f,y,z+s2}};
    for(int k=0;k<4;k++){int k2=(k+1)%4;dtri(top,q[k],q[k2],shade(rc,0.8f+0.15f*k));dtri(bot,q[k2],q[k],shade(rc,0.55f+0.1f*k));}
  }
  /* distant city towers on horizon centre-left (Capital skyline, parallax) */
  for(int i=0;i<16;i++){
    float rel=fmodf(i*23.0f-cam_z*0.12f,368.0f);if(rel<0)rel+=368.0f;
    float x=-120.0f+rel*0.65f, h=16.0f+frand(i*3+91)*30.0f;
    dbox(x,8.0f,cam_z+240.0f,4.5f,h,4.5f,0xFF26324A);
    dbox(x,8.0f-h-1.0f,cam_z+240.0f,0.6f,1.2f,0.6f,(ticks/24+i)%2?0xFFFFD24A:0xFF66F6FF);
  }
  /* canyon waterfalls + mist bands (foreground atmosphere) */
  for(int i=0;i<6;i++){
    float rel=fmodf(i*34.0f-cam_z,204.0f);if(rel<0)rel+=204.0f;
    float z=cam_z+8.0f+rel, side=(i&1)?1.0f:-1.0f;
    for(int s2=0;s2<7;s2++){
      float yy=-12.0f+s2*2.6f;
      uint32_t c=((s2+ticks/3)&1)?0xFF38C8F0:0xFFB0F0FF;
      float a[3]={side*16.5f,yy,z},b[3]={side*16.5f,yy,z+2.2f},cc[3]={side*16.5f,yy+2.6f,z+2.2f},d[3]={side*16.5f,yy+2.6f,z};
      dquad(a,b,cc,d,c);
    }
    /* mist band across canyon */
    float mz=z+12.0f;
    float a[3]={-17.0f,4.6f,mz},b[3]={17.0f,4.6f,mz},cc[3]={17.0f,5.8f,mz},d[3]={-17.0f,5.8f,mz};
    dquad(a,b,cc,d,0xFF8AA8C8);
  }
}

/* ===== level structure (original-game flow) =====
   0-180 takeoff | 180-420 Capital canyon buildings | 420-660 arches/towers
   660-900 enemy waves | 900-1080 boss capital ship | 1080-1200 space: asteroids+fleet */
static int level_phase(void){
  /* phase from frame segment, NOT movement clock (decoupled: see draw) */
  if(frame<1890)return 1; if(frame<2340)return 2;
  if(frame<3240)return 5; return 4;
}
static void build_level(float cam_z){
  float t=fticks/60.0f; int ph=level_phase();
  if(ph==0){ /* takeoff runway + launch towers receding */
    for(int i=0;i<14;i++){
      float z=cam_z+6.0f+i*9.0f;
      dbox(-9.0f,6.0f,z,0.5f,3.0f,0.5f,(ticks/12+i)%2?0xFF2BFF88:0xFF14663C);
      dbox( 9.0f,6.0f,z,0.5f,3.0f,0.5f,(ticks/12+i)%2?0xFF14663C:0xFF2BFF88);
      float a[3]={-1.2f,5.85f,z},b[3]={1.2f,5.85f,z},c[3]={1.2f,5.85f,z+4.5f},d[3]={-1.2f,5.85f,z+4.5f};
      dquad(a,b,c,d,0xFFE8F4FF);
    }
    dbox(-16.0f,6.0f,cam_z+26.0f,3.0f,22.0f,3.0f,0xFF46566E);
    dbox( 16.0f,6.0f,cam_z+26.0f,3.0f,22.0f,3.0f,0xFF46566E);
  }
  if(ph==1||ph==2){ /* Capital building clusters on canyon rims */
    for(int side=-1;side<=1;side+=2)for(int i=0;i<12;i++){
      int id=i*2+(side>0);
      float rel=fmodf(i*16.0f-cam_z,192.0f);if(rel<0)rel+=192.0f;
      float z=cam_z+10.0f+rel, h=10.0f+frand(id*3+101)*20.0f;
      float cx=side*(30.0f+frand(id*3+102)*10.0f);
      dbox(cx,6.0f,z,4.0f,h,4.0f,id%2?0xFF54687E:0xFF42586C);
      dbox(cx,6.0f-h,z,2.4f,2.0f,2.4f,0xFF6E8AA0);
      for(int w=0;w<4;w++)dbox(cx-side*4.05f,2.0f-w*3.4f,z-2.0f+w*1.3f,0.15f,0.7f,0.5f,(ticks/18+w+id)%3?0xFFFFD24A:0xFF66F6FF);
    }
  }
  if(ph==2){ /* arch gates + twin towers to thread */
    for(int i=0;i<4;i++){
      float rel=fmodf(i*48.0f-cam_z,192.0f);if(rel<0)rel+=192.0f;
      float z=cam_z+22.0f+rel;
      dbox(-13.0f,6.0f,z,1.8f,26.0f,1.8f,0xFF5E7A8E);
      dbox( 13.0f,6.0f,z,1.8f,26.0f,1.8f,0xFF5E7A8E);
      dbox(0.0f,-19.0f,z,14.8f,2.2f,1.8f,0xFF4E6A7E);
      dbox(0.0f,-21.5f,z,1.0f,1.4f,1.0f,(ticks/15+i)%2?0xFFFF4040:0xFF801818);
    }
  }
  if(ph==3){ /* extra enemy waves sweeping in from sides */
    for(int i=0;i<10;i++){
      float rel=fmodf(i*19.0f-cam_z*1.3f,190.0f);if(rel<0)rel+=190.0f;
      float side=(i&1)?1.0f:-1.0f;
      float ex=side*(16.0f-rel*0.14f)+sinf(t*2.0f+i)*1.5f;
      float ey=-7.0f+(i%3)*2.4f+sinf(t*2.6f+i*1.4f);
      denemy(ex,ey,cam_z+24.0f+rel*0.45f,0.8f,side*0.5f+sinf(t*2.0f+i)*0.3f);
    }
  }
  if(ph>=4){ /* BOSS capital ship ahead, looming, turrets + core */
    float bz=cam_z+(ph==4?58.0f:105.0f), by=-13.0f+sinf(t*0.5f)*1.2f;
    dbox(0.0f,by,bz,26.0f,7.0f,10.0f,0xFF647A94);
    dbox(0.0f,by-7.0f,bz,12.0f,6.0f,7.0f,0xFF7E96B0);
    dbox(-30.0f,by+1.0f,bz+4.0f,7.0f,4.0f,8.0f,0xFF2A3A50);
    dbox( 30.0f,by+1.0f,bz+4.0f,7.0f,4.0f,8.0f,0xFF2A3A50);
    dbox(0.0f,by-13.5f,bz,3.0f,3.0f,3.0f,(ticks/10)%2?0xFFFF2040:0xFFFF8060); /* core */
    for(int i=-2;i<=2;i++){
      dbox(i*11.0f,by-6.5f,bz-8.0f,1.8f,2.6f,1.8f,0xFF5E748E);
      if((ticks/16+i+5)%3==0)dbox(i*11.0f,by-3.0f,bz-16.0f,0.22f,0.22f,7.0f,0xFFFF4040);
    }
    for(int w=0;w<12;w++)dbox(-22.0f+w*4.0f,by+2.5f,bz-10.1f,0.6f,0.6f,0.2f,w%2?0xFFFFD24A:0xFF66F6FF);
  }
  if(ph==5){ /* space segment: dense asteroid field + fleet close */
    for(int i=0;i<36;i++){
      float rel=fmodf(frand(i*7+201)*160.0f-cam_z*1.4f,160.0f);if(rel<0)rel+=160.0f;
      float x=(frand(i*7+202)-0.5f)*76.0f,y=-24.0f+frand(i*7+203)*36.0f,z=cam_z+8.0f+rel;
      float s2=1.0f+frand(i*7+204)*3.2f,a=t*0.7f+i;
      float top[3]={x,y-s2,z},bot[3]={x,y+s2,z};
      float q[4][3]={{x-s2,y,z},{x+cosf(a)*s2,y,z-s2},{x+s2,y,z},{x-cosf(a)*s2,y,z+s2}};
      for(int k=0;k<4;k++){int k2=(k+1)%4;dtri(top,q[k],q[k2],0xFF7A8A96);dtri(bot,q[k2],q[k],0xFF4E5E6A);}
    }
  }
}
static void build_scene(float cam_z){
  ce_dyn_reset(&dynb);float t=fticks/60.0f;
  build_background(cam_z);
  build_level(cam_z);
  /* canyon walls: stacked rock boxes both sides, recycled */
  static const uint32_t rock[4]={0xFF3E5A6E,0xFF2E4A5E,0xFF4E6E72,0xFF35586A};
  for(int side=-1;side<=1;side+=2)for(int i=0;i<22;i++){if(frame>=2340)break;
    int id=i*2+(side>0);float spacing=9.0f,total=22*spacing;
    float rel=fmodf(i*spacing-cam_z,total);if(rel<0)rel+=total;
    float z=cam_z+2+rel;
    float h=14+frand(id*3+1)*20;
    float cx=side*(21+frand(id*3+2)*7);
    dbox(cx,6,z,6.5f,h,4.6f,rock[id%4]);
    dbox(cx-side*3.5f,6,z+2,3.5f,h*0.55f,3.5f,rock[(id+1)%4]);
    /* strata lines */
    for(int s2=0;s2<3;s2++){
      float yy=6-h*(0.3f+s2*0.25f);
      float a[3]={cx-side*6.55f,yy,z-4.6f},b[3]={cx-side*6.55f,yy,z+4.6f},c[3]={cx-side*6.55f,yy+0.8f,z+4.6f},d[3]={cx-side*6.55f,yy+0.8f,z-4.6f};
      dquad(a,b,c,d,0xFF7AB8A8);
    }
    /* arch pillars occasionally */
    if(i%7==3)dbox(side*13.5f,6,z,1.6f,20,1.6f,rock[(id+2)%4]);
  }
  /* river strip centre floor */
  for(int i=0;i<30;i++){
    float z=cam_z+2+i*5.0f-fmodf(cam_z,5.0f);
    float a[3]={-3.2f,5.9f,z},b[3]={3.2f,5.9f,z},c[3]={3.2f,5.9f,z+3.4f},d[3]={-3.2f,5.9f,z+3.4f};
    dquad(a,b,c,d,i&1?0xFF18A8D8:0xFF28C8F0);
  }
  /* energy gates ahead */
  for(int i=0;i<4;i++){
    float spacing=55.0f,total=4*spacing;
    float rel=fmodf(i*spacing-cam_z,total);if(rel<0)rel+=total;
    dgate(sinf(i*2.1f)*4,-4,cam_z+18+rel,7.5f,t*2.2f+i,i&1?0xFFFFD24A:0xFF2BFF88);
  }
  /* enemy formation ahead, weaving */
  static const int kill_idx[3]={3,2,4};
  static const int boom_frames[3]={1700,2050,2500}; /* = attract.wav boom events */
  for(int i=0;i<7;i++){
    int dead=0;
    for(int b=0;b<3;b++)if(i==kill_idx[b]&&frame>=boom_frames[b]&&frame<boom_frames[b]+110)dead=1;
    log_en_on[i]=!dead;
    if(dead)continue;
    float spacing=70.0f;
    float rel=fmodf(30.0f-cam_z,spacing);if(rel<0)rel+=spacing;
    float ez=cam_z+16+rel;
    float ex=(i-3)*5.5f+sinf(t*1.6f+i)*1.6f;
    float ey=-5.5f+fabsf(i-3)*1.1f+sinf(t*2.2f+i*1.3f)*0.7f;
    log_en[i][0]=ex;log_en[i][1]=ey;log_en[i][2]=ez;
    denemy(ex,ey,ez,0.85f,sinf(t*1.6f+i)*0.35f);
  }
  /* explosions: enemy kills, synced to BOOM sfx events in engine header */
  for(int b=0;b<3;b++){
    int age=frame-boom_frames[b];
    if(age<0||age>50)continue;
    int i=kill_idx[b]; float bft=180+(boom_frames[b]-1440)*(480.0f/900);
    float bt=bft/60.0f, bcam=bft*0.34f;
    float rel=fmodf(30.0f-bcam,70.0f);if(rel<0)rel+=70.0f;
    float ez=bcam+42.0f; (void)rel;
    float ex=(i-3)*5.5f+sinf(bt*1.6f+i)*1.6f;
    float ey=-5.5f+fabsf(i-3)*1.1f+sinf(bt*2.2f+i*1.3f)*0.7f;
    eng_dyn ed={dyn_v,dyn_n,DYN_MAX};
    eng_explosion(&ed,ex,ey,ez,age,b*10000+77);
    dyn_n=ed.n;
  }
  if(frame>=3880&&frame<3960){eng_dyn ed={dyn_v,dyn_n,DYN_MAX};eng_explosion(&ed,0,-18.0f,cam_z+64.0f,frame-3880,424242);dyn_n=ed.n;}
  if(frame>=3600&&frame<3650){eng_dyn ed={dyn_v,dyn_n,DYN_MAX};eng_explosion(&ed,-20,-24.0f,cam_z+58.0f,frame-3600,777);dyn_n=ed.n;}
  /* Fighter hero, banking weave */
  float ax=sinf(t*0.85f)*4.2f, ay=-2.2f+sinf(t*1.7f)*0.9f;
  if(ticks<180){float k=ticks/180.0f; ay=4.2f-k*k*6.4f+sinf(t*1.7f)*0.3f; ax*=k;}
  float roll=-cosf(t*0.85f)*0.55f, pitch=sinf(t*1.7f)*0.10f+(ticks<180?-0.22f*(1.0f-ticks/180.0f):0.0f);
  log_px=ax;log_py=ay;log_pz=cam_z+18;
  dfighter(ax,ay,cam_z+18,0.95f,roll,pitch);
  /* twin lasers firing forward in bursts */
  if((frame/14)%3!=2)for(int s2=-1;s2<=1;s2+=2){ /* 42f cycle = audio laser bursts */
    float lx=ax+s2*3.6f*cosf(roll),ly=ay+s2*3.6f*sinf(roll)+0.2f;
    float len=26+10*sinf(t*9.0f);
    dbox(lx,ly+0.14f,cam_z+18+len/2,0.13f,0.28f,len/2,0xFF66FF66);
    dbox(lx,ly+0.07f,cam_z+18+len/2,0.06f,0.14f,len/2,0xFFFFFFFF);
  }
  /* wingmen */
  dfighter(ax-10.5f,ay+1.6f,cam_z+19,0.8f,roll*0.8f,pitch);
  dfighter(ax+10.5f,ay+1.6f,cam_z+19,0.8f,roll*0.8f,pitch);
  ce_render_mesh_write(ra.dyn,dyn_v,dyn_n);
}
static void draw_particles(float cam_z,float eye_x,float eye_y){
  static nshvc_vertex pv[260*3+48];int n=0;
  ce_particles_update(&eng_particles);
  for(int i=0;i<260;i++){
    const CE_Particle *pp=&eng_particles.items[i];
    if(!pp->active)continue;
    float rel=fmodf(frand((int)pp->seed*3+71)*70.0f-cam_z*1.6f,70.0f);if(rel<0)rel+=70.0f;
    float z=2.5f+rel,x=pp->position[0],y=pp->position[1];
    float sx=128+200*(x-eye_x)/z,sy=112+200*(y-eye_y)/z;
    if(sx<-4||sx>WIDTH+4||sy<-4||sy>HEIGHT+4)continue;
    float s=30.0f/z;if(s>3.4f)s=3.4f;if(s<0.5f)s=0.5f;
    float zz=0.5f/z;
    pv[n++]=(nshvc_vertex){sx,sy-s,zz,z,0,0,pp->color};
    pv[n++]=(nshvc_vertex){sx+s,sy+s,zz,z,0,0,pp->color};
    pv[n++]=(nshvc_vertex){sx-s,sy+s,zz,z,0,0,pp->color};
  }
  /* HUD crosshair + shield/boost bars (screen tris) */
  float cx=128+sinf(ticks/60.0f*0.85f)*26,cy=104;
  uint32_t hc=0xFF2BFF88;
  float bars[8][4]={{cx-16,cy-1,12,2},{cx+4,cy-1,12,2},{cx-1,cy-16,2,12},{cx-1,cy+4,2,12},{14,204,86,7},{14,214,58,5},{156,204,86,7},{156,214,72,5}};
  uint32_t bc[8]={hc,hc,hc,hc,0xFF2BFF88,0xFF18A8D8,0xFFFFD24A,0xFFFF8040};
  for(int i=0;i<8;i++){
    float x=bars[i][0],y=bars[i][1],w=bars[i][2],h=bars[i][3];
    pv[n++]=(nshvc_vertex){x,y,0.99f,1,0,0,bc[i]};
    pv[n++]=(nshvc_vertex){x+w,y,0.99f,1,0,0,bc[i]};
    pv[n++]=(nshvc_vertex){x+w,y+h,0.99f,1,0,0,bc[i]};
    pv[n++]=(nshvc_vertex){x,y,0.99f,1,0,0,bc[i]};
    pv[n++]=(nshvc_vertex){x+w,y+h,0.99f,1,0,0,bc[i]};
    pv[n++]=(nshvc_vertex){x,y+h,0.99f,1,0,0,bc[i]};
  }
  ce_render_draw_tris(&ra,pv,n);
}

/* ===== menu screens (pixel buffer -> nativeshvc image) ===== */
static const char FONT_CH[]="ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 %:.-!'/()>";
static const unsigned char FONT_G[][7]={{14,14,14,27,27,31,17},{30,27,27,31,27,27,31},{15,25,16,16,16,25,15},{30,27,25,25,25,27,30},{30,24,24,30,24,24,31},{30,24,24,30,24,24,24},{15,24,16,19,17,25,15},{25,25,25,31,25,25,25},{24,24,24,24,24,24,24},{24,24,24,24,24,24,24},{27,31,30,28,30,27,25},{24,24,24,24,24,24,31},{17,27,21,21,17,17,17},{25,29,29,31,27,27,27},{15,25,17,17,17,25,15},{31,27,27,31,24,24,24},{15,25,17,17,17,25,15},{30,27,27,30,27,27,25},{30,16,24,30,3,19,30},{31,12,12,12,12,12,12},{25,25,25,25,25,27,15},{17,17,27,27,14,14,14},{17,17,21,21,21,10,10},{17,27,14,14,14,27,17},{19,27,30,14,12,12,12},{31,7,6,12,28,24,31},{14,26,19,19,19,26,14},{28,12,12,12,12,12,31},{30,6,6,6,12,24,31},{30,6,6,14,3,3,30},{6,14,30,22,22,31,6},{30,16,16,30,3,3,30},{14,24,16,30,27,27,14},{31,6,6,6,12,12,24},{14,17,17,14,17,17,14},{30,18,19,31,3,6,28},{0,0,0,0,0,0,0},{24,29,29,26,5,5,8},{0,0,24,24,0,24,24},{0,0,0,0,0,24,24},{0,0,0,0,24,0,0},{24,24,24,24,0,24,24},{16,16,0,0,0,0,0},{8,8,24,16,16,16,0},{24,24,16,16,24,24,8},{24,8,8,8,8,24,16},{0,0,24,14,3,14,24}};

static uint32_t scr[WIDTH*HEIGHT];
static void spx(int x,int y,uint32_t c){if(x>=0&&x<WIDTH&&y>=0&&y<HEIGHT)scr[y*WIDTH+x]=c;}
static void srect(int x,int y,int w,int h,uint32_t c){for(int j=0;j<h;j++)for(int i=0;i<w;i++)spx(x+i,y+j,c);}
static void sframe(int x,int y,int w,int h,uint32_t c){srect(x,y,w,2,c);srect(x,y+h-2,w,2,c);srect(x,y,2,h,c);srect(x+w-2,y,2,h,c);}
static void scirc(int cx,int cy,int r,uint32_t c){for(int y=-r;y<=r;y++)for(int x=-r;x<=r;x++)if(x*x+y*y<=r*r)spx(cx+x,cy+y,c);}
static void sline(int x0,int y0,int x1,int y1,uint32_t c){int n=abs(x1-x0)>abs(y1-y0)?abs(x1-x0):abs(y1-y0);if(!n)n=1;for(int i=0;i<=n;i++){int x=x0+(x1-x0)*i/n,y=y0+(y1-y0)*i/n;srect(x,y,2,2,c);}}
static int stext_w(const char*s,int sc){return (int)strlen(s)*6*sc-sc;}
static void stext(int x,int y,const char*s,int sc,uint32_t c){
  for(int i=0;s[i];i++){const char*p=strchr(FONT_CH,s[i]);if(!p)continue;int gi=p-FONT_CH;
    for(int ry=0;ry<7;ry++)for(int rx=0;rx<5;rx++)if(FONT_G[gi][ry]>>(4-rx)&1)
      srect(x+i*6*sc+rx*sc,y+ry*sc,sc,sc,c);}}
static void stextc(int y,const char*s,int sc,uint32_t c){stext((WIDTH-stext_w(s,sc))/2,y,s,sc,c);}
static void sbg(int f){
  for(int y=0;y<HEIGHT;y++){float k=y/(float)HEIGHT;int r=4+16*k,g=8+22*k,b=28+52*k;
    uint32_t c=0xFF000000u|(r<<16)|(g<<8)|b;for(int x=0;x<WIDTH;x++)scr[y*WIDTH+x]=c;}
  for(int i=0;i<180;i++){int layer=i%3;int x=(int)(frand(i*3+41)*WIDTH-f*(0.4f+layer*0.7f))%WIDTH;if(x<0)x+=WIDTH;
    int y=(int)(frand(i*3+42)*HEIGHT);int v=120+((f*3+i*37)%120);spx(x,y,0xFF000000u|(v<<16)|(v<<8)|255);if(layer==2)spx(x+1,y,0xFFB0C8FF);}
  scirc(214,44,24,0xFF2E7AC8);scirc(206,38,18,0xFF3AA86E);scirc(222,52,12,0xFF2A5EA8);
  for(int i=0;i<40;i++){float a=i*6.2832f/40;spx(214+(int)(40*cosf(a)),44+(int)(11*sinf(a)),0xFFC8B088);spx(214+(int)(44*cosf(a)),44+(int)(12*sinf(a)),0xFF9A8468);}
}
static void fade_scr(float k){if(k>=1)return;if(k<0)k=0;for(int i=0;i<WIDTH*HEIGHT;i++){uint32_t c=scr[i];
  int r=((c>>16)&255)*k,g=((c>>8)&255)*k,b=(c&255)*k;scr[i]=0xFF000000u|(r<<16)|(g<<8)|b;}}
static const char *seg_name(void){
  static const char *names[]={"?","TITLE","SELECT","BRIEF","LEVEL",
    "SPACE","BOSS","CLEAR","TITLE"};
  return names[cur_segment>=1&&cur_segment<=8?cur_segment:0];
}
static void draw_overlay(int in_3d,float cam_z){
  if(!ce_overlay_enabled(&eng_overlay))return;
  CE_Diagnostics d; memset(&d,0,sizeof d);
  d.tick=(uint64_t)frame;
  d.camera_speed=in_3d?0.34f*(480.0f/900):0;
  d.entity_count=in_3d?ce_entity_active_count(&eng_world):10;
  d.particle_count=ce_particles_active_count(&eng_particles);
  (void)cam_z;
  char buf[96];
  ce_overlay_format(&eng_overlay,&d,seg_name(),60,buf,sizeof buf);
  static CE_OverlayRect rects[2048];
  uint32_t n=ce_overlay_text_rects(buf,2,HEIGHT-8,1,0xFFFFFFFF,rects,2048);
  /* black bar behind text */
  CE_OverlayRect bar={0,HEIGHT-10,WIDTH,10,0xFF000000};
  ce_render_overlay_rects(&ra,&bar,1);
  ce_render_overlay_rects(&ra,rects,n);
}
static void draw_screen(int f){
  /* segment from ce_timeline state (boundaries in eng_setup) */
  int seg=cur_segment==SEG_TITLE?0:cur_segment==SEG_SELECT?1:
          cur_segment==SEG_BRIEFING?2:cur_segment==SEG_LOOPTITLE?4:3;
  int lf=seg==0?f:seg==1?f-480:seg==2?f-900:seg==3?f-4020:f-4380;
  sbg(seg==4?lf:f);
  if(seg==0||seg==4){
    int drop=seg==4?70:(lf<45?lf*70/45:70);
    stextc(drop-30,"CHRONO",5,0xFF78DCFF);stextc(drop+8,"WING",5,0xFFFFD24A);
    stextc(drop+48,"- CANYON RUN -",1,0xFFB4FFC8);
    int ax=128+(int)(sinf(f*0.023f)*18),ay=150+(int)(sinf(f*0.037f)*4);
    sline(ax,ay-14,ax-26,ay+10,0xFF2450C8);sline(ax,ay-14,ax+26,ay+10,0xFF2E62E0);
    sline(ax-26,ay+10,ax,ay+4,0xFFD8DEE8);sline(ax+26,ay+10,ax,ay+4,0xFFD8DEE8);scirc(ax,ay-4,5,0xFF18E0FF);
    if((f%60)<40)stextc(186,"PRESS START",2,0xFFFFFFFF);
    stextc(208,"(C) 2027 CHRONO WORKS",1,0xFF96AAC8);
  }else if(seg==1){
    stextc(14,"SELECT PILOT",3,0xFF78DCFF);
    static const char*names[4]={"ACE","WING","HOP","BOLT"};
    static const char*roles[4]={"LEADER","VETERAN","ROOKIE","ENGINEER"};
    static const uint32_t cols[4]={0xFFFF963C,0xFF78C8FF,0xFF78FFA0,0xFFFFDC5A};
    int sel=lf<320?(lf/80)%4:0;
    for(int i=0;i<4;i++){int x=14+i*60,y=52+(i==sel?0:5);
      if(i==sel)sframe(x-3,y-3,54,96,0xFFFFFF78);
      sframe(x,y,48,58,cols[i]);scirc(x+24,y+28,15,cols[i]);
      sline(x+12,y+16,x+18,y+4,cols[i]);sline(x+36,y+16,x+30,y+4,cols[i]);
      scirc(x+18,y+26,2,0xFF0A0A14);scirc(x+30,y+26,2,0xFF0A0A14);srect(x+9,y+12,30,6,0xFF283C5A);
      stext(x+(48-stext_w(names[i],1))/2,y+64,names[i],1,cols[i]);
      stext(x+(48-stext_w(roles[i],1))/2,y+74,roles[i],1,0xFFBECDE1);
      for(int j=0;j<3;j++){srect(x+4,y+84+j*0,40,0,0xFF28324A);} }
    char buf[32];snprintf(buf,sizeof buf,"%s READY!",names[sel]);stextc(164,buf,2,cols[sel]);
    stextc(190,"ALL WINGMEN REPORT IN",1,0xFFC8DCF0);
    if((f%60)<40)stextc(206,"MISSION START >>",1,0xFFFFFFFF);
  }else if(seg==2){
    stextc(10,"MISSION BRIEFING",2,0xFF78DCFF);
    sframe(16,34,150,158,0xFF50A0C8);
    for(int gx=16;gx<166;gx+=21)sline(gx,34,gx,192,0xFF183048);
    for(int gy=34;gy<193;gy+=21)sline(16,gy,166,gy,0xFF183048);
    scirc(58,152,26,0xFF1E5A50);scirc(128,74,20,0xFF28466E);
    static const int rx[6]={46,72,90,112,128,144},ry[6]={166,136,150,108,80,58};
    float prog=lf/420.0f;if(prog>1)prog=1;
    for(int i=0;i<5;i++)if(prog*5>=i)sline(rx[i],ry[i],rx[i+1],ry[i+1],0xFFFFD24A);
    for(int i=0;i<6;i++)scirc(rx[i],ry[i],i==5?((f/15)%2?5:3):3,i==5?0xFFFF5050:0xFF78FFA8);
    static const char*lines[8]={"AREA 1:","CAPITAL","","ENEMY FLEET","APPROACHING","","DEFEND CITY","GOOD LUCK!"};
    int shown=lf/45;if(shown>8)shown=8;
    for(int i=0;i<shown;i++)stext(176,48+i*16,lines[i],1,i==0?0xFFFFD24A:0xFFD2E6F5);
    if(lf>430&&(f%40)<26)stextc(202,"LAUNCH!",2,0xFFFF785A);
  }else{
    stextc(16,"STAGE CLEAR",3,0xFF78FFA8);
    int pct=lf<180?lf*87/180:87;char buf[40];
    snprintf(buf,sizeof buf,"HIT RATE %d%%",pct);stextc(64,buf,2,0xFFFFD24A);
    static const char*rows[3]={"ENEMIES DOWN 42","GATES CLEARED 12","HULL 87%"};
    for(int i=0;i<3;i++)if(lf>40+i*50)stextc(98+i*20,rows[i],1,0xFFC8DCF0);
    if(lf>190){char sb[40];snprintf(sb,sizeof sb,"SCORE %lld",
      (long long)eng_score.score);stextc(158,sb,1,0xFFC8DCF0);}
    if(lf>260)stextc(184,"RANK S",3,0xFFFFD24A);
  }
  float fk=1.0f;
  if(seg==0&&lf<30)fk=lf/30.0f;
  if(seg==3&&lf>330)fk=(360-lf)/30.0f;
  if(seg==4)fk=lf/30.0f>1?1:lf/30.0f;
  fade_scr(fk);
  ce_render_image_write(sky,scr);
  ce_render_background_image(&ra,sky);
  if(ce_overlay_enabled(&eng_overlay)){
    ce_render_begin_screen(&ra);
    draw_overlay(0,0);
    ce_render_submit(&ra,1);
  }else ce_render_submit(&ra,0);
}
static void log_ent_cb(void*u,const CE_Entity*e){
  (void)u;
  if(e->type==4&&!e->active)return; /* boss logged only in boss segment */
  ce_log_entity(&eng_log,(uint64_t)frame,e);
}
static void eng_sync_entities(float cam_z){
  CE_Entity*e;
  e=ce_entity_get(&eng_world,ent_player);
  if(e){e->position[0]=log_px;e->position[1]=log_py;e->position[2]=log_pz;}
  for(int s2=-1;s2<=1;s2+=2){
    e=ce_entity_get(&eng_world,ent_wing[s2<0?0:1]);
    if(e){e->position[0]=log_px+s2*10.5f;e->position[1]=log_py+1.6f;
          e->position[2]=log_pz+1;}
  }
  for(int i=0;i<7;i++){
    ce_entity_set_active(&eng_world,ent_enemy[i],log_en_on[i]);
    e=ce_entity_get(&eng_world,ent_enemy[i]);
    if(e){e->position[0]=log_en[i][0];e->position[1]=log_en[i][1];
          e->position[2]=log_en[i][2];}
  }
  ce_entity_set_active(&eng_world,ent_boss,cur_segment==SEG_BOSS);
  e=ce_entity_get(&eng_world,ent_boss);
  if(e){e->position[0]=0;e->position[1]=-13;e->position[2]=cam_z+58;}
}
static void eng_log_frame(int in_3d,float cam_z){
  if(in_3d)eng_sync_entities(cam_z);
  if(!eng_log.fp)return;
  CE_Diagnostics d; memset(&d,0,sizeof d);
  d.tick=(uint64_t)frame; d.state_id=(uint32_t)cur_segment;
  d.movement_tick=in_3d?fticks:0.0f;
  d.player_pos[0]=log_px;d.player_pos[1]=log_py;d.player_pos[2]=log_pz;
  d.camera_pos[2]=cam_z;
  if(in_3d){ /* constant movement slope: 0.34 * 480/900 units/frame */
    d.camera_speed=d.player_speed=d.background_speed=0.34f*(480.0f/900);
    d.visual_speed_px=d.camera_speed*200.0f/18.0f; /* px/frame at hero depth */
    d.entity_count=ce_entity_active_count(&eng_world);
    d.projectile_count=(frame/14)%3!=2?2:0;
    d.particle_count=ce_particles_active_count(&eng_particles);
  }
  d.event_queue_depth=ce_event_depth(&eng_events);
  d.score=(int32_t)eng_score.score;
  ce_log_tick(&eng_log,&d);
  if(in_3d&&eng_log_entities)
    ce_world_foreach_all(&eng_world,log_ent_cb,NULL);
}
static void draw(float b){(void)b;
  { int on=0; for(int i=0;i<7;i++)on+=log_en_on[i];
    ce_level_update(&eng_level,(uint64_t)frame,(uint32_t)on,on_level,NULL); }
  ce_timeline_update(&eng_timeline,(uint64_t)frame,on_timeline,NULL);
  ce_event_dispatch(&eng_events,(uint64_t)frame,on_eng_event,NULL);
  ce_audio_consume_due(&eng_audio,ce_tick_to_sample((uint64_t)frame,48000,60),
                       on_audio_cmd,NULL);
  { int is_b=frame>0&&ce_level_is_boundary(&eng_level,(uint64_t)frame);
    char lab[24];
    if(ce_keyframe_check(&eng_keyframes,(uint64_t)frame,is_b,0,lab)
       &&eng_kf_manifest){
      FILE*fp=fopen(eng_kf_manifest,"a");
      if(fp){ce_keyframe_manifest_line(fp,(uint64_t)frame,lab);fclose(fp);}
    }
  }
  if(frame<1440||frame>=4020){draw_screen(frame);eng_log_frame(0,0);return;}
  /* movement clock: monotonic, constant rate across level/space/boss
     (0.533 tick/frame = original level speed). Phase is frame-driven
     in level_phase(); compressing each segment into its source tick
     range made space 4x and boss 2.3x slower (QA-attract-speed.md). */
  fticks=180+(frame-1440)*(480.0f/900);ticks=(int)fticks;
  float t=fticks/60.0f,cam_z=fticks*0.34f;
  float eye_x=sinf(t*0.85f)*2.4f,eye_y=-0.6f+sinf(t*1.7f)*0.5f; /* camera down */
  ce_render_begin_3d(&ra);
  update_sky();
  ce_render_background_image(&ra,sky);
  nshvc_view view;memset(&view,0,sizeof view);
  view.eye[0]=eye_x;view.eye[1]=eye_y;view.eye[2]=cam_z;
  float roll=sinf(t*0.85f)*0.06f,pitch=0.02f*sinf(t*1.1f);
  float cr=cosf(roll),sr=sinf(roll),cp=cosf(pitch),sp=sinf(pitch);
  view.rot[0]=cr;view.rot[1]=-sr;view.rot[2]=0;
  view.rot[3]=cp*sr;view.rot[4]=cp*cr;view.rot[5]=-sp;
  view.rot[6]=sp*sr;view.rot[7]=sp*cr;view.rot[8]=cp;
  view.f=200;view.cx=128;view.cy=96;view.near=0.5f;view.depth_a=0;view.depth_b=-0.5f;view.depth_max=1;
  nshvc_material mat={checker,{0},{0}};nshvc_material plain={{0},{0},{0}};
  float gz=floorf(cam_z/8.0f)*8.0f-8.0f;
  nshvc_instance gi={0,0,gz,1};ce_render_draw_mesh(&ra,ground,&view,&gi,1,&mat);
  build_scene(cam_z);
  nshvc_instance di={0,0,0,1};ce_render_draw_mesh(&ra,ra.dyn,&view,&di,1,&plain);
  draw_particles(cam_z,eye_x,eye_y);
  draw_overlay(1,cam_z);
  ce_render_submit(&ra,1);
  eng_log_frame(1,cam_z);
}
static void shutdown(void){
  printf("attract frames %d ticks %d dyn_verts %d\n",frame,ticks,dyn_n);
  printf("engine clock %llu events %llu dropped %llu log_lines %llu\n",
         (unsigned long long)ce_clock_tick(&eng_clock),
         (unsigned long long)eng_events_seen,
         (unsigned long long)eng_events.dropped,
         (unsigned long long)eng_log.lines);
  printf("engine audio pushed %llu consumed %llu dropped %llu "
         "voices %llu stolen %llu particles %u keyframes %llu\n",
         (unsigned long long)eng_audio.pushed,
         (unsigned long long)eng_audio.consumed,
         (unsigned long long)eng_audio.dropped,
         (unsigned long long)eng_mixer.assigned,
         (unsigned long long)eng_mixer.stolen,
         ce_particles_active_count(&eng_particles),
         (unsigned long long)eng_keyframes.captured);
  printf("engine state %u transitions %llu entities %u score %lld "
         "kills %u shots %u hits %u combo_max %u level_seg %d "
         "waves %llu checkpoints %llu result_score %lld\n",
         ce_state_current(&eng_state),
         (unsigned long long)eng_state.transitions,
         ce_entity_active_count(&eng_world),
         (long long)eng_score.score,eng_score.kills,eng_score.shots,
         eng_score.hits,eng_score.max_combo,eng_level.current_segment,
         (unsigned long long)eng_level.waves_fired,
         (unsigned long long)eng_level.checkpoints_hit,
         (long long)eng_result.route_score);
  ce_log_close(&eng_log);
}
int main(int argc,char**argv){
  for(int i=1;i<argc;i++){
    if(!strcmp(argv[i],"--ce-log")&&i+1<argc)eng_log_path=argv[++i];
    else if(!strcmp(argv[i],"--ce-log-entities"))eng_log_entities=1;
    else if(!strcmp(argv[i],"--ce-overlay"))eng_overlay_on=1;
    else if(!strcmp(argv[i],"--ce-keyframe-manifest")&&i+1<argc)
      eng_kf_manifest=argv[++i];
  }
  static nshvc_game g;g.title="Chrono Wing Attract";g.id="attract";g.update_hz=60;
  g.init=init;g.update=update;g.draw=draw;g.shutdown=shutdown;
  return nshvc_run(&g,argc,argv);
}
