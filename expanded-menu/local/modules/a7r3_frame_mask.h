#ifndef A7R3_FRAME_MASK_H
#define A7R3_FRAME_MASK_H

/*
 * Live-view framing preview for "Aspect Ratio & JPEG Size" (AR crop).
 *
 * Draws geometric rectangles directly onto the 640x480 RGBA4444 OSD
 * framebuffers via the independent a7r3_fb_mask_* layer (pure RAM, no Flash,
 * no vtable hooks, no Sprite/initSprite/setLineNum calls).
 *
 * It follows a7r3_aspect_crop_get_ratio() (the AR menu ratio 1..9) so what you
 * see in live view is what AR*.JPG will crop to.
 */

/* Legacy ratio constants kept for source compatibility only. */
#define A7R3_FRAME_MASK_OFF    0
#define A7R3_FRAME_MASK_4_3    1
#define A7R3_FRAME_MASK_1_1    2
#define A7R3_FRAME_MASK_235_1  3

/* Display styles for the framing preview. */
#define A7R3_FRAME_MASK_STYLE_SEMI  0   /* semi-transparent bars + thin frame line */
#define A7R3_FRAME_MASK_STYLE_SOLID 1   /* solid bars */
#define A7R3_FRAME_MASK_STYLE_LINE  2   /* thin frame line only */

int  a7r3_frame_mask_is_ready(void);
int  a7r3_frame_mask_install(void);
void a7r3_frame_mask_remove(void);
void a7r3_frame_mask_tick(void);

/* New preview controls (CONFIG.CFG keys ar.prev / ar.mstyle). */
void a7r3_frame_mask_set_enabled(int on);
int  a7r3_frame_mask_get_enabled(void);
void a7r3_frame_mask_set_style(int style);
int  a7r3_frame_mask_get_style(void);
void a7r3_frame_mask_reset_defaults(void);

/* Legacy compat shims (kept for stubs / old callers). */
void a7r3_frame_mask_set_ratio(int ratio);
int  a7r3_frame_mask_get_ratio(void);
unsigned long a7r3_frame_mask_stat(int idx);

#endif /* A7R3_FRAME_MASK_H */
