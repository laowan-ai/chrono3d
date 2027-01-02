/* Reusable single-header helpers for nativeshvc demos.
   Dynamic CPU-rebuilt mesh builder and explosion particles.
   Usage: #define NSHVC_ENGINE_IMPLEMENTATION in one .c before include,
   or just include (all static inline). Requires nshvc/nshvc.h first. */
#ifndef NSHVC_ENGINE_H
#define NSHVC_ENGINE_H
#include <math.h>
#include <stdint.h>
#include <string.h>

/* ---- deterministic hash random ---- */
static inline float eng_frand(int i){unsigned x=(unsigned)i*2654435761u;x^=x>>13;x*=0x5bd1e995u;x^=x>>15;return (x&0xffffff)/(float)0x1000000;}
static inline uint32_t eng_shade(uint32_t c,float k){int r=(int)(((c>>16)&255)*k),g=(int)(((c>>8)&255)*k),b=(int)((c&255)*k);if(r>255)r=255;if(g>255)g=255;if(b>255)b=255;return 0xFF000000u|(r<<16)|(g<<8)|b;}

/* ---- dynamic mesh builder (instances have no rotation: rebuild/frame) ---- */
typedef struct{ nshvc_mesh_vertex *v; int n, cap; } eng_dyn;
static inline void eng_dv(eng_dyn*d,float x,float y,float z,uint32_t c){
  if(d->n>=d->cap)return; d->v[d->n++]=(nshvc_mesh_vertex){x,y,z,0,0,c};}
static inline void eng_dtri(eng_dyn*d,float a[3],float b[3],float c_[3],uint32_t col){
  eng_dv(d,a[0],a[1],a[2],col);eng_dv(d,b[0],b[1],b[2],col);eng_dv(d,c_[0],c_[1],c_[2],col);}
static inline void eng_dquad(eng_dyn*d,float a[3],float b[3],float c_[3],float e[3],uint32_t col){
  eng_dtri(d,a,b,c_,col);eng_dtri(d,a,c_,e,col);}
static inline void eng_dbox(eng_dyn*d,float cx,float cy,float cz,float hw,float hh,float hd,uint32_t col){
  float p[8][3]={{cx-hw,cy-hh,cz-hd},{cx+hw,cy-hh,cz-hd},{cx+hw,cy-hh,cz+hd},{cx-hw,cy-hh,cz+hd},
                 {cx-hw,cy+hh,cz-hd},{cx+hw,cy+hh,cz-hd},{cx+hw,cy+hh,cz+hd},{cx-hw,cy+hh,cz+hd}};
  eng_dquad(d,p[3],p[2],p[6],p[7],col);eng_dquad(d,p[1],p[0],p[4],p[5],eng_shade(col,0.45f));
  eng_dquad(d,p[0],p[3],p[7],p[4],eng_shade(col,0.65f));eng_dquad(d,p[2],p[1],p[5],p[6],eng_shade(col,0.8f));
  eng_dquad(d,p[7],p[6],p[5],p[4],eng_shade(col,1.25f));eng_dquad(d,p[0],p[1],p[5],p[4],eng_shade(col,0.55f));}

/* ---- explosion: fireball particles + flash + debris, age in frames ---- */
static inline void eng_explosion(eng_dyn*d,float cx,float cy,float cz,int age,int seed){
  if(age<0||age>50)return;
  float t=age/50.0f;
  /* flash core, shrinks fast */
  if(age<10){float r=6.5f*(1.0f-age/10.0f)+1.0f;
    eng_dbox(d,cx,cy,cz,r,r,r*0.6f,age<4?0xFFFFFFFF:0xFFFFE860);}
  /* fireball shell of boxes expanding, cooling white->yellow->orange->dark */
  static const uint32_t fire[5]={0xFFFFFFFF,0xFFFFD400,0xFFFF6A00,0xFFE83200,0xFF401808};
  for(int i=0;i<70;i++){
    float th=eng_frand(seed+i*3+1)*6.2832f, ph=(eng_frand(seed+i*3+2)-0.5f)*3.1416f;
    float sp=0.28f+eng_frand(seed+i*3+3)*0.75f;
    float dist=sp*age;
    float x=cx+cosf(th)*cosf(ph)*dist, y=cy+sinf(ph)*dist+age*age*0.0012f, z=cz+sinf(th)*cosf(ph)*dist*0.7f;
    float s=(0.7f+eng_frand(seed+i*7)*0.9f)*(1.0f-t*0.55f);
    int ci=(int)(t*5.0f+eng_frand(seed+i)*1.5f); if(ci>4)ci=4;
    eng_dbox(d,x,y,z,s,s,s,fire[ci]);
  }
  /* debris shards flying out, gravity droop */
  for(int i=0;i<26;i++){
    float th=eng_frand(seed+500+i*3+1)*6.2832f, ph=(eng_frand(seed+500+i*3+2)-0.5f)*2.4f;
    float sp=0.5f+eng_frand(seed+500+i*3+3)*0.8f;
    float x=cx+cosf(th)*cosf(ph)*sp*age;
    float y=cy+sinf(ph)*sp*age+age*age*0.004f;
    float z=cz+sinf(th)*cosf(ph)*sp*age*0.7f;
    float s=0.16f+eng_frand(seed+900+i)*0.22f;
    eng_dbox(d,x,y,z,s*2.2f,s,s,i%3?0xFF3A3F4A:0xFFFFC040);
  }
  /* smoke puffs rising late */
  if(age>14)for(int i=0;i<22;i++){
    float x=cx+(eng_frand(seed+1200+i*3)-0.5f)*7.0f*(0.4f+t);
    float y=cy-1.5f-(age-14)*0.09f-eng_frand(seed+1200+i*3+1)*2.0f;
    float z=cz+(eng_frand(seed+1200+i*3+2)-0.5f)*4.0f;
    float s=0.7f+t*1.6f;
    eng_dbox(d,x,y,z,s,s*0.8f,s,eng_shade(0xFF6A6A72,1.0f-t*0.4f));
  }
}

#endif
