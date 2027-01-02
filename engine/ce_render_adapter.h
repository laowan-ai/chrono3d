/* ce_render_adapter: the only place the render backend is named.
   Game code builds geometry into a CPU dynamic-mesh buffer (backend
   instances carry no rotation, so animated geometry is rebuilt every
   frame) and submits through here; backend limits stay in this file.
   Include the backend header before this one. All static inline. */
#ifndef CE_RENDER_ADAPTER_H
#define CE_RENDER_ADAPTER_H

#include <stdint.h>
#include <string.h>
#include "chrono_engine.h"

/* ---- dynamic mesh builder ---- */
typedef struct {
    nshvc_mesh_vertex *v;
    int n, cap;
} CE_DynMesh;

static inline void ce_dyn_reset(CE_DynMesh *d) { d->n = 0; }
static inline void ce_dyn_vertex(CE_DynMesh *d, float x, float y, float z,
                                 uint32_t c)
{
    if (d->n >= d->cap) return;
    d->v[d->n++] = (nshvc_mesh_vertex){x, y, z, 0, 0, c};
}
static inline void ce_dyn_tri(CE_DynMesh *d, float a[3], float b[3],
                              float c_[3], uint32_t col)
{
    ce_dyn_vertex(d, a[0], a[1], a[2], col);
    ce_dyn_vertex(d, b[0], b[1], b[2], col);
    ce_dyn_vertex(d, c_[0], c_[1], c_[2], col);
}
static inline void ce_dyn_quad(CE_DynMesh *d, float a[3], float b[3],
                               float c_[3], float e[3], uint32_t col)
{
    ce_dyn_tri(d, a, b, c_, col);
    ce_dyn_tri(d, a, c_, e, col);
}
static inline uint32_t ce_shade(uint32_t c, float k)
{
    int r = (int)(((c >> 16) & 255) * k), g = (int)(((c >> 8) & 255) * k),
        b = (int)((c & 255) * k);
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}
/* Box from top face y0 extending down h; five faces (bottom omitted,
   the camera never sees it in this scene family). Face order and
   shading match the pre-adapter game code exactly. */
static inline void ce_dyn_box(CE_DynMesh *d, float cx, float y0, float cz,
                              float hw, float h, float hd, uint32_t col)
{
    float y1 = y0 - h;
    float p[8][3] = {{cx-hw,y0,cz-hd},{cx+hw,y0,cz-hd},{cx+hw,y0,cz+hd},
                     {cx-hw,y0,cz+hd},{cx-hw,y1,cz-hd},{cx+hw,y1,cz-hd},
                     {cx+hw,y1,cz+hd},{cx-hw,y1,cz+hd}};
    ce_dyn_quad(d, p[3], p[2], p[6], p[7], col);
    ce_dyn_quad(d, p[1], p[0], p[4], p[5], ce_shade(col, 0.45f));
    ce_dyn_quad(d, p[0], p[3], p[7], p[4], ce_shade(col, 0.65f));
    ce_dyn_quad(d, p[2], p[1], p[5], p[6], ce_shade(col, 0.8f));
    ce_dyn_quad(d, p[7], p[6], p[5], p[4], ce_shade(col, 1.25f));
}

/* ---- adapter state: two lists (background image + 3D), meshes ---- */
typedef struct {
    nshvc_draw_list list;      /* 3D / screen tris */
    nshvc_draw_list sky_list;  /* full-screen image layer */
    nshvc_mesh dyn;
    int width, height;
} CE_RenderAdapter;

static inline void ce_render_init(CE_RenderAdapter *ra, int width, int height,
                                  int dyn_max_vertices)
{
    ra->width = width;
    ra->height = height;
    ra->list = nshvc_draw_list_create();
    ra->sky_list = nshvc_draw_list_create();
    ra->dyn = nshvc_mesh_create((uint32_t)dyn_max_vertices);
}
static inline nshvc_image ce_render_image_create(int w, int h)
{
    return nshvc_image_create((uint32_t)w, (uint32_t)h, NSHVC_IMAGE_RGBA);
}
static inline void ce_render_image_write(nshvc_image img, const void *px)
{
    nshvc_image_write(img, px);
}
static inline nshvc_mesh ce_render_mesh_create(int max_vertices)
{
    return nshvc_mesh_create((uint32_t)max_vertices);
}
static inline void ce_render_mesh_write(nshvc_mesh m,
                                        const nshvc_mesh_vertex *v, int n)
{
    nshvc_mesh_write(m, v, (uint32_t)n);
}
/* Begin the 3D list: cleared, near-depth ordering, own depth buffer. */
static inline void ce_render_begin_3d(CE_RenderAdapter *ra)
{
    nshvc_draw_list_clear(ra->list, (uint32_t)ra->width,
                          (uint32_t)ra->height);
    nshvc_draw_depth_order(ra->list, NSHVC_DEPTH_NEAR_1);
    nshvc_draw_depth_own(ra->list, 1);
}
static inline void ce_render_begin_screen(CE_RenderAdapter *ra)
{
    nshvc_draw_list_clear(ra->list, (uint32_t)ra->width,
                          (uint32_t)ra->height);
}
/* Full-screen image into the background layer. */
static inline void ce_render_background_image(CE_RenderAdapter *ra,
                                              nshvc_image img)
{
    nshvc_draw_list_clear(ra->sky_list, (uint32_t)ra->width,
                          (uint32_t)ra->height);
    nshvc_material m = {img, {0}, {0}};
    nshvc_rect full = {0, 0, ra->width, ra->height};
    nshvc_draw_image(ra->sky_list, img, &full, &m);
}
static inline void ce_render_draw_mesh(CE_RenderAdapter *ra, nshvc_mesh mesh,
                                       const nshvc_view *view,
                                       const nshvc_instance *instances,
                                       int count, const nshvc_material *mat)
{
    nshvc_draw_mesh(ra->list, mesh, view, instances, (uint32_t)count, mat);
}
static inline void ce_render_draw_tris(CE_RenderAdapter *ra,
                                       const nshvc_vertex *v, int n)
{
    nshvc_material plain = {{0}, {0}, {0}};
    if (n) nshvc_draw_tris(ra->list, v, (uint32_t)n, &plain);
}
/* Overlay rects -> screen tris on the 3D list (topmost depth). */
static inline void ce_render_overlay_rects(CE_RenderAdapter *ra,
                                           const CE_OverlayRect *rects,
                                           uint32_t count)
{
    static nshvc_vertex pv[2048 * 6];
    int n = 0;
    uint32_t i;
    for (i = 0; i < count && n + 6 <= (int)(sizeof pv / sizeof pv[0]); i++) {
        float x = rects[i].x, y = rects[i].y;
        float w = rects[i].w, h = rects[i].h;
        uint32_t c = rects[i].color;
        pv[n++] = (nshvc_vertex){x, y, 0.99f, 1, 0, 0, c};
        pv[n++] = (nshvc_vertex){x + w, y, 0.99f, 1, 0, 0, c};
        pv[n++] = (nshvc_vertex){x + w, y + h, 0.99f, 1, 0, 0, c};
        pv[n++] = (nshvc_vertex){x, y, 0.99f, 1, 0, 0, c};
        pv[n++] = (nshvc_vertex){x + w, y + h, 0.99f, 1, 0, 0, c};
        pv[n++] = (nshvc_vertex){x, y + h, 0.99f, 1, 0, 0, c};
    }
    ce_render_draw_tris(ra, pv, n);
}
/* Submit background only, or background + 3D list. */
static inline void ce_render_submit(CE_RenderAdapter *ra, int with_3d)
{
    if (with_3d) {
        nshvc_draw_list lists[2] = {ra->sky_list, ra->list};
        nshvc_picture_lists(lists, 2, 0);
    } else {
        nshvc_draw_list lists[1] = {ra->sky_list};
        nshvc_picture_lists(lists, 1, 0);
    }
}

#endif /* CE_RENDER_ADAPTER_H */
