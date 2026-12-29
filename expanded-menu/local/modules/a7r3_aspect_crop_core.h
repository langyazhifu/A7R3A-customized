#ifndef A7R3_ASPECT_CROP_CORE_H
#define A7R3_ASPECT_CROP_CORE_H

#include <stddef.h>
#include <stdint.h>
#include "a7r3_sw_jpeg.h"

/*
 * Pure-RAM aspect-ratio JPEG crop core (A7R3A).
 *
 * License: GPL-3.0-or-later. Part of the A7R3A-customized RAM extension.
 *
 * Zero camera syscalls, zero float, zero libc/malloc, zero Flash/Backup access.
 * Produces a brand-new baseline 4:2:2 JPEG with REAL cropped pixel dimensions
 * through streaming row callbacks. Original source JPEG is never modified here.
 */

#define A7R3_AR_RATIO_COUNT 10  /* index 0 = OFF, 1..9 = crop presets */

struct ar_ratio_info {
    uint16_t rw;     /* display-space width part */
    uint16_t rh;     /* display-space height part */
    char code;       /* 1-char filename code */
    const char *label;
};

extern const struct ar_ratio_info g_ar_ratios[A7R3_AR_RATIO_COUNT];

/* All scratch memory lives in caller-provided .bss workspace (~206 KB). */
struct ar_crop_ws {
    uint8_t exif[65536u];          /* APP1 EXIF payload incl. "Exif\0\0" */
    uint8_t pbuf[8192u];           /* header probe read buffer */
    uint8_t stage_y[8192u * 8u];   /* 8 output Y rows, stride 8192 */
    uint8_t stage_cb[4096u * 8u];  /* 8 output Cb rows, stride 4096 */
    uint8_t stage_cr[4096u * 8u];  /* 8 output Cr rows, stride 4096 */
};

/* Compute centered MCU-aligned crop box for ratio_id (1..9).
 * orient: EXIF Orientation 1..8 (6/8 swap display axes so a landscape preset
 * still displays as landscape when the camera was held vertically).
 * cw is a multiple of 16, ch a multiple of 8, x0 a multiple of 16, y0 of 16.
 * Returns 0 on success, -1 if ratio_id is OFF or image is too small. */
int ar_compute_crop(int ratio_id, uint32_t width, uint32_t height, int orient,
                    uint32_t *out_x0, uint32_t *out_y0,
                    uint32_t *out_cw, uint32_t *out_ch);

/* Extract EXIF Orientation from APP1 payload (starts with "Exif\0\0").
 * Returns 1..8 (default 1 if absent or malformed). */
int ar_exif_orientation(const uint8_t *app1, uint32_t len);

/* Patch existing IFD0 width/height (0x0100/0x0101) and Exif SubIFD
 * (0xA002/0xA003) pixel dimension tags in place. No structural offsets change.
 * Returns number of tags updated (0..6). */
int ar_patch_exif_dimensions(uint8_t *app1, uint32_t len,
                             uint32_t cw, uint32_t ch);

/* Probe JPEG header from current input position: SOF0/SOF1 width/height,
 * optional APP1 EXIF into exif_buf, and orientation. Stops at SOS without
 * reading entropy data. Returns SWJ_OK or SWJ_ERR_*. */
int ar_probe_jpeg(swj_read_fn read_fn, void *read_ctx,
                  struct ar_crop_ws *ws,
                  uint32_t *out_w, uint32_t *out_h,
                  int *out_orient, uint32_t *out_exif_len);

/* Full streaming crop: probe header -> compute box -> patch EXIF -> rewind
 * input -> decode -> center crop -> continuous 4:2:2 encode -> EOI.
 * rewind_fn(rewind_ctx) must reposition input stream to byte 0 (close+reopen
 * on camera SD where fseek is avoided). Returns SWJ_OK or SWJ_ERR_*.
 * On failure the partially written output stream should be discarded by caller. */
int ar_crop_jpeg_stream(int ratio_id, int quality,
                        swj_read_fn read_fn, void *read_ctx,
                        int (*rewind_fn)(void *rewind_ctx), void *rewind_ctx,
                        swj_write_fn write_fn, void *write_ctx,
                        struct ar_crop_ws *ws,
                        uint32_t *out_cw, uint32_t *out_ch);

#endif /* A7R3_ASPECT_CROP_CORE_H */
