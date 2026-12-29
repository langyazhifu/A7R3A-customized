#ifndef A7R3_FRAME_MASK_GEOM_H
#define A7R3_FRAME_MASK_GEOM_H

/*
 * Pure integer geometry for live-view framing preview (no OS / no libc deps).
 * Screen space is the 640x480 top-down OSD plane (A7R3_FB_W x A7R3_FB_H).
 *
 * Display-box convention: target crop ratio rw:rh is fitted INSIDE the live view
 * image box in upright display orientation, matching ar_compute_crop()'s display
 * output (see a7r3_aspect_crop_core.h: a landscape preset displays as rw:rh even
 * when the camera is held vertically).
 */
#include "a7r3_fb.h"

#define FM_GEOM_MAX_RECTS 10

#define FM_STYLE_SEMI   0   /* semi-transparent bars + thin frame line */
#define FM_STYLE_SOLID  1   /* solid black bars */
#define FM_STYLE_LINE   2   /* thin frame line only */

/* Colors chosen to avoid native OSD's frequent pixel values (native black text is
 * 0x000f and native grey-white text is 0xdddf), so our "only clear pixels equal to
 * our color" cleanup never erases native text. */
#define FM_COL_BAR_SEMI   ((uint16_t)0x0008u)  /* RGBA4444 (0,0,0,8): ~53% black */
#define FM_COL_BAR_SOLID  ((uint16_t)0x000eu)  /* RGBA4444 (0,0,0,14): ~93% black */
#define FM_COL_LINE       ((uint16_t)0xffffu)  /* RGBA4444 (15,15,15,15): opaque white */

struct fm_box {
    int x, y, w, h;
};

static inline int fm_min_i(int a, int b) { return a < b ? a : b; }
static inline int fm_max_i(int a, int b) { return a > b ? a : b; }

/* Fit native live view image (nw_nat:nh_nat) into 640x480 OSD preserving aspect,
 * upright on screen. For 3:2 landscape: 640x426 at (0,27); 3:2 portrait: 320x480 at (160,0). */
static inline struct fm_box fm_live_box(int nw_nat, int nh_nat, int portrait)
{
    struct fm_box b;
    int rw = portrait ? nh_nat : nw_nat;
    int rh = portrait ? nw_nat : nh_nat;
    if (rw <= 0) rw = 3;
    if (rh <= 0) rh = 2;
    if ((uint32_t)rw * A7R3_FB_H >= (uint32_t)rh * A7R3_FB_W) {
        b.w = (int)A7R3_FB_W;
        b.h = (int)(((uint32_t)A7R3_FB_W * (uint32_t)rh) / (uint32_t)rw);
    } else {
        b.h = (int)A7R3_FB_H;
        b.w = (int)(((uint32_t)A7R3_FB_H * (uint32_t)rw) / (uint32_t)rh);
    }
    if (b.h > (int)A7R3_FB_H) b.h = (int)A7R3_FB_H;
    if (b.w > (int)A7R3_FB_W) b.w = (int)A7R3_FB_W;
    b.x = ((int)A7R3_FB_W - b.w) / 2;
    b.y = ((int)A7R3_FB_H - b.h) / 2;
    return b;
}

/* Maximum centered target crop of ratio rw:rh inside live box. */
static inline struct fm_box fm_target_crop_in_live(struct fm_box live, int rw, int rh)
{
    struct fm_box c;
    int cw, ch;
    if (rw <= 0 || rh <= 0 || live.w <= 0 || live.h <= 0) {
        c.x = live.x; c.y = live.y; c.w = 0; c.h = 0;
        return c;
    }
    if ((uint32_t)live.w * (uint32_t)rh >= (uint32_t)live.h * (uint32_t)rw) {
        ch = live.h;
        cw = (int)(((uint32_t)live.h * (uint32_t)rw) / (uint32_t)rh);
    } else {
        cw = live.w;
        ch = (int)(((uint32_t)live.w * (uint32_t)rh) / (uint32_t)rw);
    }
    c.x = live.x + (live.w - cw) / 2;
    c.y = live.y + (live.h - ch) / 2;
    c.w = cw;
    c.h = ch;
    return c;
}

static inline void fm_push_rect(struct a7r3_fb_mask_rect *out, int *n,
                                int x, int y, int w, int h, uint16_t color)
{
    int x1 = x + w, y1 = y + h;
    if (w <= 0 || h <= 0 || (color & 0xfu) == 0u)
        return;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > (int)A7R3_FB_W) x1 = (int)A7R3_FB_W;
    if (y1 > (int)A7R3_FB_H) y1 = (int)A7R3_FB_H;
    if (x1 <= x || y1 <= y || *n >= FM_GEOM_MAX_RECTS)
        return;
    out[*n].x = (int16_t)x;
    out[*n].y = (int16_t)y;
    out[*n].w = (int16_t)(x1 - x);
    out[*n].h = (int16_t)(y1 - y);
    out[*n].color = color;
    (*n)++;
}

/* Build disjoint bars + border lines for crop box. Returns rect count (0 if nothing). */
static inline int fm_build_mask_rects(struct fm_box crop, int style,
                                      struct a7r3_fb_mask_rect *out)
{
    int n = 0;
    int cx = crop.x, cy = crop.y, cw = crop.w, ch = crop.h;
    int cx1 = cx + cw, cy1 = cy + ch;
    uint16_t bar_col = (style == FM_STYLE_SOLID) ? FM_COL_BAR_SOLID : FM_COL_BAR_SEMI;

    if (!out || cw <= 0 || ch <= 0 || style < 0 || style > FM_STYLE_LINE)
        return 0;
    if (cx < 0) { cw += cx; cx = 0; }
    if (cy < 0) { ch += cy; cy = 0; }
    if (cx1 > (int)A7R3_FB_W) cx1 = (int)A7R3_FB_W;
    if (cy1 > (int)A7R3_FB_H) cy1 = (int)A7R3_FB_H;
    cw = cx1 - cx;
    ch = cy1 - cy;
    if (cw <= 0 || ch <= 0)
        return 0;

    if (style == FM_STYLE_SEMI || style == FM_STYLE_SOLID) {
        /* 4 side bars reaching screen edges; disjoint from each other and from crop interior. */
        fm_push_rect(out, &n, 0, 0, (int)A7R3_FB_W, cy, bar_col);
        fm_push_rect(out, &n, 0, cy1, (int)A7R3_FB_W, (int)A7R3_FB_H - cy1, bar_col);
        fm_push_rect(out, &n, 0, cy, cx, ch, bar_col);
        fm_push_rect(out, &n, cx1, cy, (int)A7R3_FB_W - cx1, ch, bar_col);
    }
    if (style == FM_STYLE_SEMI || style == FM_STYLE_LINE) {
        /* 2px frame line inside the crop boundary (never overlaps bars; all 4 lines disjoint). */
        int lt = fm_min_i(2, ch);
        int lw = (cw < 4) ? fm_max_i(1, cw / 2) : 2;
        fm_push_rect(out, &n, cx, cy, cw, lt, FM_COL_LINE);
        fm_push_rect(out, &n, cx, cy1 - lt, cw, lt, FM_COL_LINE);
        fm_push_rect(out, &n, cx, cy + lt, lw, ch - 2 * lt, FM_COL_LINE);
        fm_push_rect(out, &n, cx1 - lw, cy + lt, lw, ch - 2 * lt, FM_COL_LINE);
    }
    return n;
}

#endif /* A7R3_FRAME_MASK_GEOM_H */
