#ifndef A7R3_ASPECT_CROP_H
#define A7R3_ASPECT_CROP_H

#include "a7r3_aspect_crop_core.h"

/*
 * Pure-RAM aspect-ratio JPEG output module for Sony ILCE-7RM3A (fw 1.00).
 * Produces real-dimension cropped JPEG files on SD card in a background thread
 * while preserving the original camera JPEG/RAW untouched.
 *
 * HARD RED LINES:
 *   - Pure RAM only: zero Flash write, zero Backup_Write, zero /dev/nflash access.
 *   - SD access strictly limited to removable /dev/mmc* media.
 */

int  a7r3_aspect_crop_is_ready(void);
void a7r3_aspect_crop_service_tick(void);   /* called from SA background tick */
void a7r3_aspect_crop_remove(void);
void a7r3_aspect_crop_reset_defaults(void);

int  a7r3_aspect_crop_get_ratio(void);
void a7r3_aspect_crop_set_ratio(int v);
int  a7r3_aspect_crop_get_auto(void);
void a7r3_aspect_crop_set_auto(int v);
int  a7r3_aspect_crop_get_qual_idx(void);
void a7r3_aspect_crop_set_qual_idx(int v);

/* Queue background job to crop the newest non-AR JPEG on SD right now.
 * Non-blocking: returns immediately. */
void a7r3_aspect_crop_request_latest(void);

void a7r3_aspect_crop_status_line(char *dst, unsigned cap);
void a7r3_aspect_crop_sub_guide(char *dst, unsigned cap);

#endif /* A7R3_ASPECT_CROP_H */
