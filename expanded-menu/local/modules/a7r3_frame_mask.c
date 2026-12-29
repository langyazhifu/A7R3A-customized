/*
 * Live-view framing preview (pure RAM, OSD geometric mask layer).
 *
 * See a7r3_frame_mask.h. Hard rules honored here:
 *   - Never touch Flash / Backup_* / /etc / /dev/nflash.
 *   - Never call Sprite / initSprite / setLineNum or hook view vtables.
 *   - Only draw through a7r3_fb_mask_set / hide / pump, which never overwrite
 *     non-zero native OSD pixels and only clear pixels holding our own colors.
 *   - Hide synchronously whenever native UI that must stay unobstructed is up
 *     (menu open, playback, LUT sidebar, display calibration window).
 */
#include "a7r3_frame_mask.h"
#include "a7r3_frame_mask_geom.h"
#include "a7r3_aspect_crop.h"
#include "a7r3_fb.h"
#include "a7r3_sys.h"
#include "a7r3_menu_touch.h"
#include "a7r3_lut_view.h"
#include "a7r3_display_cal.h"
#include "a7r3_pb_focus.h"

/* Physical camera orientation from stock model group "@M00B" (cmd 0xdb, param 0x611).
 * Verified on ILCE-7RM3A fw1.00 (build 37161_01.2021032401):
 *   - getModelInfo static wrapper at vu2+0x2ce61e (Thumb), sig 0x41f0e92d:
 *       int getModelInfo(const char *model, int cmd, ParamList *pl, const ParamList *extra)
 *   - ParamList ctor (ARM PLT) vu2+0x158534, dtor (ARM PLT) vu2+0x157e40
 *   - ParamList::get(id,1) Thumb wrapper vu2+0x15ca7c -> param object (+0x10 = int value)
 *   - param 0x611: 1 = horizontal, 2 = portrait top-right, 3 = portrait top-left.
 * Read-only model query at ~5 Hz (same stock API the view layer calls continuously);
 * ParamList lives on the stack and is destructed on every call. */
#define VU2_GET_MODEL_INFO_THUMB 0x002ce61fUL
#define VU2_GMI_SIG_ADDR        0x002ce61eUL
#define VU2_GMI_SIG_WORD        0x41f0e92dUL
#define VU2_PL_CTOR_ARM         0x00158534UL
#define VU2_PL_DTOR_ARM         0x00157e40UL
#define VU2_PL_GET1_THUMB       0x0015ca7dUL
#define M00B_CMD_ORI            0xdb
#define M00B_ID_CAM_ORI         0x611

static volatile int g_installed;
static volatile int g_prev_on = 1;     /* default ON: preview follows AR ratio */
static volatile int g_style   = FM_STYLE_SEMI;

static unsigned long g_vu2_base;

static unsigned long g_stat_ticks;
static unsigned long g_stat_shows;
static unsigned long g_stat_hides;

volatile int a7r3_fm_ev_val;           /* last raw 0x611 value (diagnostics only) */
static volatile int a7r3_fm_port_cached;
static unsigned g_vp_poll_ms;
static int g_ori611_last_logged = -1;

static int read_orientation_611(void)
{
    typedef void (*pl_ctor_t)(void *, unsigned);
    typedef void (*pl_dtor_t)(void *);
    typedef void *(*pl_get_t)(void *, int);
    typedef int (*gmi_t)(const char *, int, void *, const void *);

    unsigned long buf[8];   /* ParamList is 20 bytes; 32-byte aligned stack space */
    void *p;
    int val = -1;

    if (!g_vu2_base)
        g_vu2_base = a7r3_mod_base("/viewUnified2.so");
    if (!g_vu2_base ||
        !a7r3_pm_readable((const void *)(g_vu2_base + VU2_GMI_SIG_ADDR), 4u) ||
        *(volatile const unsigned *)(g_vu2_base + VU2_GMI_SIG_ADDR) != VU2_GMI_SIG_WORD)
        return -1;

    ((pl_ctor_t)(g_vu2_base + VU2_PL_CTOR_ARM))(buf, 0u);
    if (((gmi_t)(g_vu2_base + VU2_GET_MODEL_INFO_THUMB))("@M00B", M00B_CMD_ORI, (void *)buf, (const void *)0)) {
        p = ((pl_get_t)(g_vu2_base + VU2_PL_GET1_THUMB))((void *)buf, M00B_ID_CAM_ORI);
        if (p && a7r3_pm_readable(p, 20u))
            val = *(volatile const int *)((const char *)p + 0x10);
    }
    ((pl_dtor_t)(g_vu2_base + VU2_PL_DTOR_ARM))((void *)buf);
    return val;
}

static void poll_portrait_auto(void)
{
    int v = read_orientation_611();
    if (v > 0) {
        a7r3_fm_ev_val = v;
        if (v != g_ori611_last_logged) {
            g_ori611_last_logged = v;
            a7r3_log_hex("SDK_MSK_O611=", (unsigned long)(v & 0xffff));
        }
    }
    if (v == 2 || v == 3)
        a7r3_fm_port_cached = 1;
    else if (v == 1)
        a7r3_fm_port_cached = 0;
    /* Other/transient values: keep previous stable portrait state. */
}

static int should_hide_now(int ratio_id)
{
    if (!g_prev_on || ratio_id <= 0 || ratio_id >= A7R3_AR_RATIO_COUNT)
        return 1;
    if (a7r3_menu_touch_menu_open())
        return 1;
    if (a7r3_pb_focus_in_any_playback())
        return 1;
    if (a7r3_lut_view_is_open() || a7r3_display_cal_is_view_open())
        return 1;
    return 0;
}

static void do_hide(void)
{
    a7r3_fb_mask_hide();
    a7r3_fb_mask_pump();
    g_stat_hides++;
}

void a7r3_frame_mask_tick(void)
{
    struct a7r3_fb_mask_rect rects[FM_GEOM_MAX_RECTS];
    struct fm_box live, crop;
    int ratio_id, rw, rh, portrait, n;
    unsigned now;

    if (!g_installed)
        return;
    g_stat_ticks++;

    ratio_id = a7r3_aspect_crop_get_ratio();
    now = a7r3_now_ms();
    if (should_hide_now(ratio_id)) {
        /* Keep orientation cache warm so closing menu restores correct frame at once. */
        if ((unsigned)(now - g_vp_poll_ms) >= 250u) {
            g_vp_poll_ms = now;
            poll_portrait_auto();
        }
        if (a7r3_fb_mask_is_active())
            do_hide();
        return;
    }

    if ((unsigned)(now - g_vp_poll_ms) >= 200u) {
        g_vp_poll_ms = now;
        poll_portrait_auto();
    }
    portrait = a7r3_fm_port_cached;

    rw = (int)g_ar_ratios[ratio_id].rw;
    rh = (int)g_ar_ratios[ratio_id].rh;
    live = fm_live_box(3, 2, portrait);
    crop = fm_target_crop_in_live(live, rw, rh);
    n = fm_build_mask_rects(crop, g_style, rects);
    if (n <= 0) {
        do_hide();
        return;
    }
    a7r3_fb_mask_set(rects, n);
    a7r3_fb_mask_pump();
    g_stat_shows++;
}

int a7r3_frame_mask_is_ready(void)
{
    return a7r3_fb_is_open();
}

int a7r3_frame_mask_install(void)
{
    /* Do NOT reset g_prev_on / g_style here: config may be (re)loaded around us. */
    g_installed = 1;
    if (!g_vu2_base)
        g_vu2_base = a7r3_mod_base("/viewUnified2.so");
    a7r3_log_hex("SDK_MSK_READY=", (unsigned long)g_installed);
    return 0;
}

void a7r3_frame_mask_remove(void)
{
    int i;
    g_installed = 0;
    a7r3_dsb();
    for (i = 0; i < 5; i++) {
        a7r3_fb_mask_hide();
        a7r3_fb_mask_pump();
        if (!a7r3_fb_mask_is_active())
            break;
        a7r3_nanosleep_ms(5);
    }
}

void a7r3_frame_mask_set_enabled(int on)
{
    g_prev_on = on ? 1 : 0;
    a7r3_dsb();
    if (!g_prev_on)
        do_hide();
}

int a7r3_frame_mask_get_enabled(void)
{
    return g_prev_on;
}

void a7r3_frame_mask_set_style(int style)
{
    if (style < 0 || style > FM_STYLE_LINE)
        style = FM_STYLE_SEMI;
    g_style = style;
    a7r3_dsb();
}

int a7r3_frame_mask_get_style(void)
{
    return g_style;
}

void a7r3_frame_mask_reset_defaults(void)
{
    g_prev_on = 1;
    g_style = FM_STYLE_SEMI;
    a7r3_dsb();
}

/* Legacy compat. */
void a7r3_frame_mask_set_ratio(int ratio)
{
    a7r3_frame_mask_set_enabled(ratio > 0 ? 1 : 0);
}

int a7r3_frame_mask_get_ratio(void)
{
    return g_prev_on ? a7r3_aspect_crop_get_ratio() : 0;
}

unsigned long a7r3_frame_mask_stat(int idx)
{
    switch (idx) {
    case 0: return g_stat_ticks;
    case 1: return g_stat_shows;
    case 2: return g_stat_hides;
    default: return 0;
    }
}
