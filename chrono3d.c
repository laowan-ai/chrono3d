/* CHRONO CORE: retro-API 3D tech demo on nativeshvc.
   Real mesh API (nshvc_draw_mesh) + lavapipe Vulkan. Instances have no
   rotation, so rotating geometry is rebuilt on CPU every frame into one
   dynamic mesh: spinning textured-look cubes, a giant crystal tower with
   counter-rotating energy rings, neon buildings with lit windows.
   Ground is a subdivided checker-textured plane; sky image carries the
   starfield, nebula and moon; particles are projected screen-space tris. */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>
#include "nshvc/nshvc.h"

#define W 256
#define H 224
#define DYN_MAX 90000

static int ticks;
static nshvc_draw_list list, sky_list;
static nshvc_mesh dyn, ground;
static nshvc_image checker, sky;
static nshvc_mesh_vertex dyn_v[DYN_MAX];
static int dyn_n;

static float frand(int i){ /* deterministic hash -> 0..1 */
  unsigned x=(unsigned)i*2654435761u; x^=x>>13; x*=0x5bd1e995u; x^=x>>15;
  return (x&0xffffff)/(float)0x1000000;
}
static uint32_t shade(uint32_t c,float k){
  int r=(int)(((c>>16)&255)*k), g=(int)(((c>>8)&255)*k), b=(int)((c&255)*k);
  if(r>255)r=255; if(g>255)g=255; if(b>255)b=255;
  return 0xFF000000u|(r<<16)|(g<<8)|b;
}

/* ---- dynamic mesh builders (world space, plain vertex colour) ---- */
static void dv(float x,float y,float z,uint32_t c){
  if(dyn_n>=DYN_MAX) return;
  dyn_v[dyn_n++]=(nshvc_mesh_vertex){x,y,z,0,0,c};
}
static void dtri(float a[3],float b[3],float c_[3],uint32_t col){
  dv(a[0],a[1],a[2],col); dv(b[0],b[1],b[2],col); dv(c_[0],c_[1],c_[2],col);
}
static void dquad(float a[3],float b[3],float c_[3],float d[3],uint32_t col){
  dtri(a,b,c_,col); dtri(a,c_,d,col);
}
/* axis-aligned box: centre cx, base y0 (ground=2, up is -y), half w/depth, height h */
static void dbox(float cx,float y0,float cz,float hw,float h,float hd,uint32_t col){
  float y1=y0-h;
  float p[8][3]={
    {cx-hw,y0,cz-hd},{cx+hw,y0,cz-hd},{cx+hw,y0,cz+hd},{cx-hw,y0,cz+hd},
    {cx-hw,y1,cz-hd},{cx+hw,y1,cz-hd},{cx+hw,y1,cz+hd},{cx-hw,y1,cz+hd}};
  dquad(p[3],p[2],p[6],p[7],col);                    /* front (+z, facing camera) */
  dquad(p[1],p[0],p[4],p[5],shade(col,0.45f));       /* back */
  dquad(p[0],p[3],p[7],p[4],shade(col,0.65f));       /* left */
  dquad(p[2],p[1],p[5],p[6],shade(col,0.8f));        /* right */
  dquad(p[7],p[6],p[5],p[4],shade(col,1.25f));       /* roof */
}
/* rotating cube: own axis speeds, faces shaded, bright edge frame */
static void dcube(float cx,float cy,float cz,float s,float ax,float ay,uint32_t col){
  static const float corner[8][3]={
    {-1,-1,-1},{1,-1,-1},{1,-1,1},{-1,-1,1},
    {-1,1,-1},{1,1,-1},{1,1,1},{-1,1,1}};
  static const int face[6][4]={{3,2,6,7},{1,0,4,5},{0,3,7,4},{2,1,5,6},{7,6,5,4},{0,1,2,3}};
  static const float fk[6]={1.0f,0.4f,0.6f,0.8f,1.3f,0.5f};
  float p[8][3];
  float sx=sinf(ax),cxr=cosf(ax),sy=sinf(ay),cyr=cosf(ay);
  for(int i=0;i<8;i++){
    float x=corner[i][0]*s, y=corner[i][1]*s, z=corner[i][2]*s;
    float y2=y*cxr-z*sx, z2=y*sx+z*cxr;          /* rot X */
    float x3=x*cyr+z2*sy, z3=-x*sy+z2*cyr;       /* rot Y */
    p[i][0]=cx+x3; p[i][1]=cy+y2; p[i][2]=cz+z3;
  }
  for(int f=0;f<6;f++)
    dquad(p[face[f][0]],p[face[f][1]],p[face[f][2]],p[face[f][3]],shade(col,fk[f]));
}
/* crystal shard: elongated octahedron, rotY */
static void dcrystal(float cx,float cy,float cz,float r,float hup,float hdn,float ay,uint32_t col){
  float top[3]={cx,cy-hup,cz}, bot[3]={cx,cy+hdn,cz};
  float ring[6][3];
  for(int i=0;i<6;i++){
    float a=ay+i*1.0472f;
    ring[i][0]=cx+r*cosf(a); ring[i][1]=cy; ring[i][2]=cz+r*sinf(a);
  }
  for(int i=0;i<6;i++){
    int j=(i+1)%6;
    float k=0.55f+0.45f*fabsf(sinf(ay+i*1.0472f));
    dtri(ring[i],ring[j],top,shade(col,k+0.35f));
    dtri(ring[j],ring[i],bot,shade(col,k*0.6f));
  }
}
/* energy ring: flat annulus, tilted, spinning phase */
static void dring(float cx,float cy,float cz,float r0,float r1,float tilt,float phase,uint32_t col){
  int seg=56;
  for(int i=0;i<seg;i++){
    float a0=phase+i*6.2832f/seg, a1=phase+(i+1)*6.2832f/seg;
    float p[4][3];
    float rr[2]={r0,r1}; float aa[2]={a0,a1};
    int n=0;
    for(int u=0;u<2;u++)for(int v=0;v<2;v++){
      float x=rr[v]*cosf(aa[u]), z=rr[v]*sinf(aa[u]);
      float y=-z*sinf(tilt); z=z*cosf(tilt);
      p[n][0]=cx+x; p[n][1]=cy+y; p[n][2]=cz+z; n++;
    }
    float k=0.6f+0.4f*sinf(a0*3.0f);
    dquad(p[0],p[2],p[3],p[1],shade(col,k));
    dquad(p[2],p[0],p[1],p[3],shade(col,k*0.7f)); /* underside */
  }
}

/* ---- textures ---- */
static void make_textures(void){
  checker=nshvc_image_create(128,128,NSHVC_IMAGE_RGBA);
  static uint32_t px[128*128];
  for(int y=0;y<128;y++)for(int x=0;x<128;x++){
    int cell=((x/32)+(y/32))&1;
    uint32_t c=cell?0xFF3A14C8:0xFF14062E;
    if(x%32<2||y%32<2) c=0xFF00E5FF;                 /* cyan grid */
    if((x%32>=14&&x%32<18)&&(y%32>=14&&y%32<18)) c=0xFFFF2FB3;
    px[y*128+x]=c;
  }
  nshvc_image_write(checker,px);

  sky=nshvc_image_create(W,H,NSHVC_IMAGE_RGBA);
  static uint32_t sp[W*H];
  for(int y=0;y<H;y++)for(int x=0;x<W;x++){
    float t=y/(float)H;
    int r=(int)(8+38*t), g=(int)(2+6*t), b=(int)(34+70*t);
    sp[y*W+x]=0xFF000000u|(r<<16)|(g<<8)|b;
  }
  /* nebula blobs (magenta / cyan), soft additive */
  for(int i=0;i<7;i++){
    int bx=(int)(frand(i*3+1)*W), by=(int)(frand(i*3+2)*110);
    int br=26+(int)(frand(i*3+3)*44);
    int cr=i&1?120:20, cg=i&1?20:110, cb=140;
    for(int y=0;y<H;y++)for(int x=0;x<W;x++){
      int dx=x-bx, dy=(y-by)*2, d2=dx*dx+dy*dy;
      if(d2<br*br){
        float k=(1.0f-d2/(float)(br*br))*0.35f;
        uint32_t c=sp[y*W+x];
        int r=((c>>16)&255)+(int)(cr*k), g=((c>>8)&255)+(int)(cg*k), b=(c&255)+(int)(cb*k);
        if(r>255)r=255; if(g>255)g=255; if(b>255)b=255;
        sp[y*W+x]=0xFF000000u|(r<<16)|(g<<8)|b;
      }
    }
  }
  /* stars */
  for(int i=0;i<420;i++){
    int x=(int)(frand(i*7+11)*W), y=(int)(frand(i*7+12)*150);
    int br=120+(int)(frand(i*7+13)*135);
    sp[y*W+x]=0xFF000000u|(br<<16)|(br<<8)|255;
    if(i%9==0&&x+1<W) sp[y*W+x+1]=sp[y*W+x];
    if(i%13==0&&y+1<H) sp[(y+1)*W+x]=sp[y*W+x];
  }
  /* moon with glow + craters */
  int mx=196,my=44,mr=27;
  for(int y=0;y<H;y++)for(int x=0;x<W;x++){
    int dx=x-mx, dy=y-my, d2=dx*dx+dy*dy;
    if(d2<(mr+14)*(mr+14)&&d2>=mr*mr){
      float k=1.0f-(sqrtf((float)d2)-mr)/14.0f;
      uint32_t c=sp[y*W+x];
      int r=((c>>16)&255)+(int)(90*k), g=((c>>8)&255)+(int)(90*k), b=(c&255)+(int)(120*k);
      if(r>255)r=255; if(g>255)g=255; if(b>255)b=255;
      sp[y*W+x]=0xFF000000u|(r<<16)|(g<<8)|b;
    }else if(d2<mr*mr){
      int v=225-(int)(55*sqrtf((float)d2)/mr);
      sp[y*W+x]=0xFF000000u|(v<<16)|(v<<8)|255;
    }
  }
  for(int i=0;i<9;i++){
    int cx=mx-16+(int)(frand(i*5+21)*32), cy=my-16+(int)(frand(i*5+22)*32);
    int cr=2+(int)(frand(i*5+23)*5);
    for(int y=cy-cr;y<cy+cr;y++)for(int x=cx-cr;x<cx+cr;x++){
      int dx=x-cx,dy=y-cy;
      if(dx*dx+dy*dy<cr*cr&&x>=0&&x<W&&y>=0&&y<H&&(x-mx)*(x-mx)+(y-my)*(y-my)<mr*mr)
        sp[y*W+x]=0xFFB9BEE8;
    }
  }
  /* distant mountain / city silhouette at horizon */
  for(int x=0;x<W;x++){
    int top=104-(int)(14*frand(x/9+77))-(x>110&&x<146?10:0);
    for(int y=top;y<118;y++) sp[y*W+x]=0xFF1A0533;
  }
  nshvc_image_write(sky,sp);
}

/* subdivided checker ground: 28 x 64 quads, uv 0..128 per quad */
static void make_ground(void){
  int nx=28, nz=64;
  ground=nshvc_mesh_create(nx*nz*6);
  static nshvc_mesh_vertex g[28*64*6];
  int n=0;
  for(int j=0;j<nz;j++)for(int i=0;i<nx;i++){
    float x0=-56.0f+i*4.0f, x1=x0+4.0f;
    float z0=j*4.0f, z1=z0+4.0f;
    float p[4][3]={{x0,2,z0},{x1,2,z0},{x1,2,z1},{x0,2,z1}};
    float uv[4][2]={{0,0},{128,0},{128,128},{0,128}};
    int idx[6]={0,1,2,0,2,3};
    for(int k=0;k<6;k++){
      int q=idx[k];
      g[n++]=(nshvc_mesh_vertex){p[q][0],p[q][1],p[q][2],uv[q][0],uv[q][1],0xFFFFFFFF};
    }
  }
  nshvc_mesh_write(ground,g,n);
}

static void init(void){
  list=nshvc_draw_list_create(); sky_list=nshvc_draw_list_create();
  dyn=nshvc_mesh_create(DYN_MAX);
  make_textures();
  make_ground();
}
static void update(const nshvc_input*in){(void)in;ticks++;}

static void build_scene(float cam_z){
  dyn_n=0;
  float t=ticks/60.0f;

  /* runway glow strips: dashed cyan / orange, scrolling past */
  for(int i=0;i<40;i++){
    float z=cam_z+2+i*4.0f-((int)(cam_z*10)%40)/10.0f;
    float a[3]={-7.4f,1.92f,z}, b[3]={-6.8f,1.92f,z}, c[3]={-6.8f,1.92f,z+2.2f}, d[3]={-7.4f,1.92f,z+2.2f};
    dquad(a,b,c,d,0xFF00E5FF);
    a[0]=6.8f;b[0]=7.4f;c[0]=7.4f;d[0]=6.8f;
    dquad(a,b,c,d,0xFF00E5FF);
    a[0]=-14.6f;b[0]=-14.0f;c[0]=-14.0f;d[0]=-14.6f;
    dquad(a,b,c,d,0xFFFF8000);
    a[0]=14.0f;b[0]=14.6f;c[0]=14.6f;d[0]=14.0f;
    dquad(a,b,c,d,0xFFFF8000);
  }

  /* neon buildings both sides, recycled, lit windows */
  static const uint32_t bcol[5]={0xFF2A0A5E,0xFF3D0F7A,0xFF1C2A8A,0xFF4A0E5E,0xFF240A44};
  static const uint32_t wcol[4]={0xFFFFD24A,0xFF00E5FF,0xFFFF2FB3,0xFFB6FF4A};
  for(int side=-1;side<=1;side+=2){
    for(int i=0;i<16;i++){
      int id=i*2+(side>0);
      float spacing=11.0f;
      float rel=fmodf(i*spacing-cam_z,16*spacing);
      if(rel<0)rel+=16*spacing;
      float z=cam_z+4+rel;
      float h=7+frand(id*3+1)*17;
      float hw=2.2f+frand(id*3+2)*1.8f;
      float cx=side*(17+frand(id*3+3)*9);
      dbox(cx,2,z,hw,h,3.0f,bcol[id%5]);
      /* roof beacon */
      dbox(cx,2-h,z,0.22f,1.4f,0.22f,(ticks/20+id)%2?0xFFFF2040:0xFF701020);
      /* windows on camera-facing side */
      int rows=(int)(h/2.2f), cols=3;
      for(int r=0;r<rows;r++)for(int cix=0;cix<cols;cix++){
        if(frand(id*101+r*7+cix*13)<0.45f) continue;
        float wx=cx-hw+0.6f+cix*(2*hw-1.2f)/(cols-1);
        float wy=2-1.6f-r*2.2f;
        float a[3]={wx-0.45f,wy,z+3.03f}, b[3]={wx+0.45f,wy,z+3.03f};
        float c[3]={wx+0.45f,wy+1.15f,z+3.03f}, d[3]={wx-0.45f,wy+1.15f,z+3.03f};
        dquad(a,b,c,d,wcol[(id+r+cix)%4]);
      }
    }
  }

  /* giant crystal tower dead ahead + orbiting shards + energy rings */
  float tz=cam_z+58;
  float pulse=1.0f+0.05f*sinf(t*3.0f);
  dbox(0,2,tz,9,1.6f,9,0xFF2A0A5E);                       /* platform */
  dbox(0,0.4f,tz,6.5f,1.2f,6.5f,0xFF3D0F7A);
  dcrystal(0,-9,tz,5.2f*pulse,21,11,t*0.35f,0xFF7A2BFF);  /* main crystal */
  dcrystal(0,-9,tz,2.6f,24,8,-t*0.55f,0xFF00C8FF);        /* inner core */
  for(int i=0;i<6;i++){
    float a=t*0.8f+i*1.0472f;
    float sx=10.5f*cosf(a), sz=tz+10.5f*sinf(a);
    float sy=-6+2.5f*sinf(t*1.7f+i*2.1f);
    dcrystal(sx,sy,sz,1.1f,4.5f,2.5f,t*1.4f+i, i&1?0xFFFF2FB3:0xFF00E5FF);
  }
  dring(0,-10,tz,11*pulse,12.4f*pulse,1.15f,t*1.9f,0xFF00E5FF);
  dring(0,-10,tz,14.5f,15.4f,-0.85f,-t*1.3f,0xFFFF2FB3);
  dring(0,-19,tz,5.5f,6.3f,1.35f,t*2.6f,0xFFFFD24A);

  /* spinning cubes streaming past both sides */
  static const uint32_t ccol[6]={0xFFFF2FB3,0xFF00E5FF,0xFFFF8000,0xFF7A2BFF,0xFFB6FF4A,0xFFFFD24A};
  for(int i=0;i<30;i++){
    float spacing=6.5f, total=30*spacing;
    float rel=fmodf(i*spacing-cam_z*1.0f,total);
    if(rel<0)rel+=total;
    float z=cam_z+5+rel*0.55f;
    float side=(i&1)?1:-1;
    float x=side*(10.0f+frand(i*3+31)*7.0f);
    float y=-3.5f-frand(i*3+32)*7.0f+sinf(t*2.0f+i*1.7f)*1.1f;
    float s=0.7f+frand(i*3+33)*0.9f;
    dcube(x,y,z,s,t*(1.2f+frand(i+41)*1.6f)+i,t*(1.6f+frand(i+51)*1.8f)+i*2,ccol[i%6]);
  }
  /* a few hero cubes overhead centre */
  for(int i=0;i<5;i++){
    float z=cam_z+16+i*14-fmodf(cam_z,14.0f);
    dcube(sinf(t*0.7f+i*2.4f)*5,-13-frand(i+61)*4,z,1.6f,t*2.2f+i*3,t*2.8f+i,ccol[(i+2)%6]);
  }
  nshvc_mesh_write(dyn,dyn_v,dyn_n);
}

static void draw_particles(float cam_z,float eye_x,float eye_y){
  static nshvc_vertex pv[220*3];
  int n=0;
  static const uint32_t pcol[5]={0xFF00E5FF,0xFFFF2FB3,0xFFFFD24A,0xFFFFFFFF,0xFFB6FF4A};
  for(int i=0;i<220;i++){
    float rel=fmodf(frand(i*3+71)*70.0f-cam_z,70.0f);
    if(rel<0)rel+=70.0f;
    float z=2.5f+rel;
    float x=(frand(i*3+72)-0.5f)*46.0f;
    float y=-16.0f+frand(i*3+73)*19.0f;
    float sx=128+200*(x-eye_x)/z, sy=112+200*(y-eye_y)/z;
    if(sx<-4||sx>W+4||sy<-4||sy>H+4) continue;
    float s=26.0f/z; if(s>3.2f)s=3.2f; if(s<0.5f)s=0.5f;
    float zz=0.5f/z;
    pv[n++]=(nshvc_vertex){sx,sy-s,zz,z,0,0,pcol[i%5]};
    pv[n++]=(nshvc_vertex){sx+s,sy+s,zz,z,0,0,pcol[i%5]};
    pv[n++]=(nshvc_vertex){sx-s,sy+s,zz,z,0,0,pcol[i%5]};
  }
  nshvc_material plain={{0},{0},{0}};
  if(n) nshvc_draw_tris(list,pv,n,&plain);
}

static void draw(float b){(void)b;
  float t=ticks/60.0f;
  float cam_z=ticks*0.22f;
  float eye_x=sinf(t*0.55f)*3.2f;
  float eye_y=-2.6f+sinf(t*1.3f)*0.55f;

  nshvc_draw_list_clear(list,W,H);
  nshvc_draw_depth_order(list,NSHVC_DEPTH_NEAR_1);
  nshvc_draw_depth_own(list,1);

  nshvc_draw_list_clear(sky_list,W,H);
  nshvc_material sky_mat={sky,{0},{0}};
  nshvc_rect full={0,0,W,H};
  nshvc_draw_image(sky_list,sky,&full,&sky_mat);

  nshvc_view view; memset(&view,0,sizeof view);
  view.eye[0]=eye_x; view.eye[1]=eye_y; view.eye[2]=cam_z;
  float roll=sinf(t*0.55f)*0.045f, pitch=0.035f*sinf(t*0.9f);
  float cr=cosf(roll),sr=sinf(roll),cp=cosf(pitch),sp=sinf(pitch);
  /* rot = Rx(pitch) * Rz(roll), row major */
  view.rot[0]=cr;      view.rot[1]=-sr;     view.rot[2]=0;
  view.rot[3]=cp*sr;   view.rot[4]=cp*cr;   view.rot[5]=-sp;
  view.rot[6]=sp*sr;   view.rot[7]=sp*cr;   view.rot[8]=cp;
  view.f=200; view.cx=128; view.cy=112; view.near=0.5f;
  view.depth_a=0; view.depth_b=-0.5f; view.depth_max=1;

  nshvc_material mat={checker,{0},{0}};
  nshvc_material plain={{0},{0},{0}};
  float gz=floorf(cam_z/8.0f)*8.0f-8.0f;   /* snap to checker period */
  nshvc_instance gi={0,0,gz,1};
  nshvc_draw_mesh(list,ground,&view,&gi,1,&mat);

  build_scene(cam_z);
  nshvc_instance di={0,0,0,1};
  nshvc_draw_mesh(list,dyn,&view,&di,1,&plain);

  draw_particles(cam_z,eye_x,eye_y);
  nshvc_draw_list lists[2]={sky_list,list}; nshvc_picture_lists(lists,2,0);
}
static void shutdown(void){printf("chrono3d ticks %d dyn_verts %d\n",ticks,dyn_n);}
int main(int argc,char**argv){
  static nshvc_game g; g.title="Chrono Core 3D";g.id="chrono3d";g.update_hz=60;
  g.init=init;g.update=update;g.draw=draw;g.shutdown=shutdown;
  return nshvc_run(&g,argc,argv);
}
