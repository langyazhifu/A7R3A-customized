/*
 * a7r3_aspect_crop_core.c — pure-RAM aspect-ratio JPEG crop engine (A7R3A).
 *
 * License: GPL-3.0-or-later.
 * Original crop pipeline for A7R3A-customized; JPEG codec via a7r3_sw_jpeg.c
 * (ported from Kevin2651486613/a7r3-ram-extension-menu, GPL-3.0-or-later).
 */
#include "a7r3_aspect_crop_core.h"

const struct ar_ratio_info g_ar_ratios[A7R3_AR_RATIO_COUNT] = {
    {  3,   2, '0', "原尺寸（关闭裁切）" },  /* 0: OFF */
    {  4,   3, '4', "4:3 中画幅 (7072x5304)" },  /* 1: Hasselblad 4:3 native */
    {  1,   1, '1', "1:1 方幅 (6x6)" },          /* 2: 5296x5296 on 3:2 */
    { 65,  24, 'X', "65:24 哈苏 XPan 宽幅" },     /* 3: XPan */
    {  5,   4, '5', "5:4 大画幅比例" },           /* 4 */
    {  7,   6, '7', "7:6 哈苏中画幅裁切" },       /* 5 */
    {  2,   1, '2', "2:1 宽幅" },                 /* 6 */
    { 16,   9, 'W', "16:9 宽银幕" },              /* 7 */
    {235, 100, 'C', "2.35:1 电影宽幅" },          /* 8 */
    {181, 128, 'A', "A4 纸张比例 (√2:1)" },       /* 9: 181/128 ~= sqrt(2) */
};

static void copy_bytes(uint8_t *dst, const uint8_t *src, uint32_t n)
{
    while (n--) *dst++ = *src++;
}

/* ---------------- EXIF / TIFF helpers (endian-safe, bounds-checked) ------- */

static uint16_t rd16(const uint8_t *p, int le)
{
    if (le) return (uint16_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8));
    return (uint16_t)(((uint32_t)p[0] << 8) | (uint32_t)p[1]);
}

static uint32_t rd32(const uint8_t *p, int le)
{
    if (le) return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                   ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void wr16(uint8_t *p, uint16_t v, int le)
{
    if (le) { p[0] = (uint8_t)(v & 0xffu); p[1] = (uint8_t)(v >> 8); }
    else    { p[0] = (uint8_t)(v >> 8);    p[1] = (uint8_t)(v & 0xffu); }
}

static void wr32(uint8_t *p, uint32_t v, int le)
{
    if (le) {
        p[0] = (uint8_t)(v & 0xffu); p[1] = (uint8_t)((v >> 8) & 0xffu);
        p[2] = (uint8_t)((v >> 16) & 0xffu); p[3] = (uint8_t)((v >> 24) & 0xffu);
    } else {
        p[0] = (uint8_t)((v >> 24) & 0xffu); p[1] = (uint8_t)((v >> 16) & 0xffu);
        p[2] = (uint8_t)((v >> 8) & 0xffu); p[3] = (uint8_t)(v & 0xffu);
    }
}

/* Validate TIFF header; returns TIFF base pointer or NULL. */
static const uint8_t *tiff_base(const uint8_t *app1, uint32_t len,
                                uint32_t *out_tlen, int *out_le, uint32_t *out_ifd0)
{
    uint32_t tlen, ifd0;
    int le;
    if (!app1 || len < 16u)
        return NULL;
    if (!(app1[0] == 'E' && app1[1] == 'x' && app1[2] == 'i' &&
          app1[3] == 'f' && app1[4] == 0u && app1[5] == 0u))
        return NULL;
    tlen = len - 6u;
    if (app1[6] == 'I' && app1[7] == 'I') le = 1;
    else if (app1[6] == 'M' && app1[7] == 'M') le = 0;
    else return NULL;
    if (rd16(app1 + 8, le) != 42u)
        return NULL;
    ifd0 = rd32(app1 + 10, le);
    if (ifd0 > tlen || tlen - ifd0 < 2u)
        return NULL;
    *out_tlen = tlen;
    *out_le = le;
    *out_ifd0 = ifd0;
    return app1 + 6;
}

static int exif_ifd_suboffset(const uint8_t *t, uint32_t tlen, uint32_t ifd_off,
                              int le, uint32_t *out_sub)
{
    uint32_t n, i;
    if (ifd_off > tlen || tlen - ifd_off < 2u)
        return 0;
    n = rd16(t + ifd_off, le);
    if (n > (tlen - ifd_off - 2u) / 12u)
        return 0;
    for (i = 0u; i < n; i++) {
        const uint8_t *e = t + ifd_off + 2u + i * 12u;
        uint16_t tag = rd16(e, le);
        if (tag == 0x8769u && rd16(e + 2, le) == 4u && rd32(e + 4, le) >= 1u) {
            uint32_t off = rd32(e + 8, le);
            if (off < tlen) {
                *out_sub = off;
                return 1;
            }
        }
    }
    return 0;
}

int ar_exif_orientation(const uint8_t *app1, uint32_t len)
{
    uint32_t tlen, ifd0, n, i;
    int le;
    const uint8_t *t = tiff_base(app1, len, &tlen, &le, &ifd0);
    if (!t)
        return 1;
    n = rd16(t + ifd0, le);
    if (n > (tlen - ifd0 - 2u) / 12u)
        return 1;
    for (i = 0u; i < n; i++) {
        const uint8_t *e = t + ifd0 + 2u + i * 12u;
        if (rd16(e, le) == 0x0112u && rd16(e + 2, le) == 3u) {
            uint16_t v = rd16(e + 8, le);
            if (v >= 1u && v <= 8u)
                return (int)v;
        }
    }
    return 1;
}

static int ifd_patch_tag(uint8_t *t, uint32_t tlen, uint32_t ifd_off,
                         int le, uint16_t tag, uint32_t val)
{
    uint32_t n, i;
    if (ifd_off > tlen || tlen - ifd_off < 2u)
        return 0;
    n = rd16(t + ifd_off, le);
    if (n > (tlen - ifd_off - 2u) / 12u)
        return 0;
    for (i = 0u; i < n; i++) {
        uint8_t *e = t + ifd_off + 2u + i * 12u;
        uint16_t typ;
        if (rd16(e, le) != tag)
            continue;
        typ = rd16(e + 2, le);
        if (rd32(e + 4, le) < 1u)
            continue;
        if (typ == 4u) {
            wr32(e + 8, val, le);
            return 1;
        }
        if (typ == 3u && val <= 65535u) {
            wr16(e + 8, (uint16_t)val, le);
            return 1;
        }
        return 0;
    }
    return 0;
}

int ar_patch_exif_dimensions(uint8_t *app1, uint32_t len,
                             uint32_t cw, uint32_t ch)
{
    uint32_t tlen, ifd0, sub;
    int le, patched = 0;
    uint8_t *t;
    const uint8_t *ct = tiff_base(app1, len, &tlen, &le, &ifd0);
    if (!ct)
        return 0;
    t = (uint8_t *)(uintptr_t)ct;
    patched += ifd_patch_tag(t, tlen, ifd0, le, 0x0100u, cw);
    patched += ifd_patch_tag(t, tlen, ifd0, le, 0x0101u, ch);
    if (exif_ifd_suboffset(t, tlen, ifd0, le, &sub)) {
        patched += ifd_patch_tag(t, tlen, sub, le, 0xA002u, cw);
        patched += ifd_patch_tag(t, tlen, sub, le, 0xA003u, ch);
    }
    return patched;
}

/* ---------------- Crop box geometry -------------------------------------- */

static uint32_t abs_diff_u32(uint32_t a, uint32_t b)
{
    return a >= b ? (a - b) : (b - a);
}

int ar_compute_crop(int ratio_id, uint32_t width, uint32_t height, int orient,
                    uint32_t *out_x0, uint32_t *out_y0,
                    uint32_t *out_cw, uint32_t *out_ch)
{
    uint32_t rw, rh, disp_w, disp_h, cw_max, ch_max, base_cw, base_ch;
    uint32_t best_cw = 0u, best_ch = 0u, best_err = 0xffffffffu, best_area = 0u;
    int transposed, ci, ki;

    if (!out_x0 || !out_y0 || !out_cw || !out_ch)
        return -1;
    if (ratio_id <= 0 || ratio_id >= A7R3_AR_RATIO_COUNT)
        return -1;
    if (width < 32u || height < 32u || width > SWJ_MAX_WIDTH || height > SWJ_MAX_HEIGHT)
        return -1;

    rw = g_ar_ratios[ratio_id].rw;
    rh = g_ar_ratios[ratio_id].rh;
    transposed = (orient >= 5 && orient <= 8);
    disp_w = transposed ? height : width;
    disp_h = transposed ? width : height;

    if ((uint32_t)disp_w * rh >= (uint32_t)disp_h * rw) {
        ch_max = disp_h;
        cw_max = (disp_h * rw) / rh;
    } else {
        cw_max = disp_w;
        ch_max = (disp_w * rh) / rw;
    }

    if (transposed) {
        uint32_t tmp = cw_max;
        cw_max = ch_max;
        ch_max = tmp;
    }
    if (cw_max > width) cw_max = width;
    if (ch_max > height) ch_max = height;

    {
        /* Raw-pixel-space ratio (inverted on 90/270-degree EXIF rotations) */
        uint32_t prw = transposed ? rh : rw;
        uint32_t prh = transposed ? rw : rh;

        base_cw = (cw_max / 16u) * 16u;  /* aligned anchor <= cw_max */
        base_ch = (ch_max / 8u) * 8u;

        /* Small neighborhood search (integer cross-products, zero float) to hit
         * exact ratios like 4:3 = 7072x5304 and 1:1 = 5296x5296 cleanly. */
        for (ci = -2; ci <= 1; ci++) {
            int cb = (int)(base_ch / 8u) + ci;
            uint32_t ch;
            if (cb < 2)
                continue;
            ch = (uint32_t)cb * 8u;
            if (ch > height || ch > ch_max + 8u)
                continue;
            for (ki = -2; ki <= 1; ki++) {
                int kb = (int)(base_cw / 16u) + ki;
                uint32_t cw, err, area;
                if (kb < 2)
                    continue;
                cw = (uint32_t)kb * 16u;
                if (cw > width || cw > cw_max + 16u)
                    continue;
                err = abs_diff_u32(cw * prh, ch * prw);
                area = cw * ch;
                if (err < best_err || (err == best_err && area > best_area)) {
                    best_err = err;
                    best_area = area;
                    best_cw = cw;
                    best_ch = ch;
                }
            }
        }
    }

    if (best_cw == 0u || best_ch == 0u) {
        best_cw = (cw_max / 16u) * 16u;
        best_ch = (ch_max / 8u) * 8u;
        if (best_cw < 32u || best_ch < 16u)
            return -1;
    }

    *out_cw = best_cw;
    *out_ch = best_ch;
    *out_x0 = ((width - best_cw) / 2u) & ~15u;
    *out_y0 = ((height - best_ch) / 2u) & ~15u;
    if (*out_x0 + best_cw > width) *out_x0 = (width - best_cw) & ~15u;
    if (*out_y0 + best_ch > height) *out_y0 = (height - best_ch) & ~7u;
    return 0;
}

/* ---------------- Buffered header probe (no fseek needed) ---------------- */

struct probe_r {
    swj_read_fn fn;
    void *ctx;
    struct ar_crop_ws *ws;
    uint32_t pos, len;
};

static int pr_byte(struct probe_r *r)
{
    if (r->pos >= r->len) {
        int n = r->fn(r->ctx, r->ws->pbuf, 8192u);
        if (n <= 0)
            return -1;
        r->len = (uint32_t)n;
        r->pos = 0u;
    }
    return (int)r->ws->pbuf[r->pos++];
}

static int pr_be16(struct probe_r *r)
{
    int a = pr_byte(r), b = pr_byte(r);
    if (a < 0 || b < 0) return -1;
    return (a << 8) | b;
}

static int pr_read(struct probe_r *r, uint8_t *dst, uint32_t n)
{
    while (n > 0u) {
        uint32_t avail;
        if (r->pos >= r->len) {
            int got = r->fn(r->ctx, r->ws->pbuf, 8192u);
            if (got <= 0) return -1;
            r->len = (uint32_t)got;
            r->pos = 0u;
        }
        avail = r->len - r->pos;
        if (avail > n) avail = n;
        if (dst) {
            copy_bytes(dst, r->ws->pbuf + r->pos, avail);
            dst += avail;
        }
        r->pos += avail;
        n -= avail;
    }
    return 0;
}

int ar_probe_jpeg(swj_read_fn read_fn, void *read_ctx,
                  struct ar_crop_ws *ws,
                  uint32_t *out_w, uint32_t *out_h,
                  int *out_orient, uint32_t *out_exif_len)
{
    struct probe_r r;
    uint32_t w = 0u, h = 0u, exif_len = 0u;
    int got_sof = 0, got_exif = 0, got_sos = 0;

    if (!read_fn || !ws)
        return SWJ_ERR_FORMAT;
    r.fn = read_fn; r.ctx = read_ctx; r.ws = ws; r.pos = 0u; r.len = 0u;

    if (pr_byte(&r) != 0xff || pr_byte(&r) != 0xd8)
        return SWJ_ERR_FORMAT;

    while (!got_sos) {
        int m, len;
        uint32_t plen;
        do {
            m = pr_byte(&r);
            if (m < 0) return SWJ_ERR_FORMAT;
        } while (m != 0xff);
        do {
            m = pr_byte(&r);
            if (m < 0) return SWJ_ERR_FORMAT;
        } while (m == 0xff);

        if (m == 0x00u || m == 0x01u || (m >= 0xd0 && m <= 0xd7))
            continue;
        if (m == 0xd9u)
            return SWJ_ERR_FORMAT; /* EOI before SOS */
        if (m == 0xc2u)
            return SWJ_ERR_UNSUP;  /* progressive JPEG unsupported */

        len = pr_be16(&r);
        if (len < 2)
            return SWJ_ERR_FORMAT;
        plen = (uint32_t)(len - 2);

        if (m == 0xc0 || m == 0xc1) {
            uint8_t hdr[6];
            if (plen < 6u || pr_read(&r, hdr, 6u) != 0)
                return SWJ_ERR_FORMAT;
            if (hdr[0] != 8u)
                return SWJ_ERR_UNSUP;
            h = ((uint32_t)hdr[1] << 8) | hdr[2];
            w = ((uint32_t)hdr[3] << 8) | hdr[4];
            got_sof = 1;
            if (plen > 6u && pr_read(&r, NULL, plen - 6u) != 0)
                return SWJ_ERR_FORMAT;
        } else if (m == 0xe1u && !got_exif && exif_len == 0u) {
            if (plen >= 6u && plen <= 65533u) {
                if (pr_read(&r, ws->exif, (uint32_t)plen) != 0)
                    return SWJ_ERR_IO;
                if (ws->exif[0] == 'E' && ws->exif[1] == 'x' && ws->exif[2] == 'i' &&
                    ws->exif[3] == 'f' && ws->exif[4] == 0u && ws->exif[5] == 0u) {
                    exif_len = (uint32_t)plen;
                    got_exif = 1;
                }
            } else if (pr_read(&r, NULL, (uint32_t)plen) != 0) {
                return SWJ_ERR_FORMAT;
            }
        } else {
            if (pr_read(&r, NULL, (uint32_t)plen) != 0)
                return SWJ_ERR_FORMAT;
        }
        if (m == 0xdau)
            got_sos = 1;
    }

    if (!got_sof || w < 32u || h < 32u || w > SWJ_MAX_WIDTH || h > SWJ_MAX_HEIGHT)
        return SWJ_ERR_DIM;
    *out_w = w;
    *out_h = h;
    *out_orient = exif_len ? ar_exif_orientation(ws->exif, exif_len) : 1;
    if (out_exif_len)
        *out_exif_len = exif_len;
    return SWJ_OK;
}

/* ---------------- Streaming decode -> crop -> continuous encode ---------- */

#define STAGE_Y_STRIDE   8192u
#define STAGE_C_STRIDE   4096u

struct crop_cb_ctx {
    uint32_t x0, y0, cw, ch;
    uint32_t in_cstride;
    uint32_t my_next;
    uint32_t rows_in_batch;
    int done_all;
    int enc_err;
    struct ar_crop_ws *ws;
};

static int crop_row_cb(void *ctx_v, uint32_t y_top, uint32_t rows, uint32_t width,
                       const uint8_t *yp, const uint8_t *cbp, const uint8_t *crp)
{
    struct crop_cb_ctx *c = (struct crop_cb_ctx *)ctx_v;
    uint32_t r;
    (void)width;
    if (c->enc_err)
        return 1;

    for (r = 0u; r < rows; r++) {
        uint32_t gr = y_top + r;
        const uint8_t *sy, *scb, *scr;
        uint8_t *dy, *dcb, *dcr;
        uint32_t k;

        if (gr < c->y0)
            continue;
        if (gr >= c->y0 + c->ch) {
            /* Past bottom of crop: nothing else needed, abort decode early. */
            return 1;
        }
        sy = yp + (uint32_t)r * (uint32_t)width + c->x0;
        scb = cbp + (uint32_t)r * c->in_cstride + (c->x0 >> 1);
        scr = crp + (uint32_t)r * c->in_cstride + (c->x0 >> 1);
        dy = c->ws->stage_y + c->rows_in_batch * STAGE_Y_STRIDE;
        dcb = c->ws->stage_cb + c->rows_in_batch * STAGE_C_STRIDE;
        dcr = c->ws->stage_cr + c->rows_in_batch * STAGE_C_STRIDE;

        copy_bytes(dy, sy, c->cw);
        for (k = c->cw >> 1; k > 0u; k--) {
            *dcb++ = *scb++;
            *dcr++ = *scr++;
        }
        c->rows_in_batch++;

        if (c->rows_in_batch == 8u) {
            int rc = swj_enc_stream_feed8(c->cw, c->ch, c->my_next,
                                          c->ws->stage_y, STAGE_Y_STRIDE,
                                          c->ws->stage_cb, c->ws->stage_cr,
                                          STAGE_C_STRIDE);
            if (rc != SWJ_OK) {
                c->enc_err = rc;
                return 1;
            }
            c->my_next++;
            c->rows_in_batch = 0u;
            if (c->my_next * 8u >= c->ch) {
                c->done_all = 1;
                return 1; /* all target rows encoded: stop remaining decode */
            }
        }
    }
    return 0;
}

int ar_crop_jpeg_stream(int ratio_id, int quality,
                        swj_read_fn read_fn, void *read_ctx,
                        int (*rewind_fn)(void *rewind_ctx), void *rewind_ctx,
                        swj_write_fn write_fn, void *write_ctx,
                        struct ar_crop_ws *ws,
                        uint32_t *out_cw, uint32_t *out_ch)
{
    uint32_t w, h, cw, ch, x0, y0, exif_len = 0u;
    int orient, rc;
    struct crop_cb_ctx cb;

    if (!ws || !rewind_fn)
        return SWJ_ERR_FORMAT;

    /* Caller (e.g. SD glue pre-probe) may already have advanced the input file
     * position past SOI. Always rewind to byte 0 BEFORE our own header probe. */
    if (rewind_fn(rewind_ctx) != 0)
        return SWJ_ERR_IO;

    rc = ar_probe_jpeg(read_fn, read_ctx, ws, &w, &h, &orient, &exif_len);
    if (rc != SWJ_OK)
        return rc;

    if (ar_compute_crop(ratio_id, w, h, orient, &x0, &y0, &cw, &ch) != 0)
        return SWJ_ERR_DIM;

    if (exif_len >= 6u) {
        ar_patch_exif_dimensions(ws->exif, exif_len, cw, ch);
        /* Keep EXIF APP1 size <= 65533 for SOF segment length field */
        if (exif_len > 65533u)
            exif_len = 0u;
    } else {
        exif_len = 0u;
    }

    if (rewind_fn(rewind_ctx) != 0)
        return SWJ_ERR_IO;

    if (quality < 50) quality = 50;
    if (quality > 100) quality = 100;

    rc = swj_enc_stream_begin(cw, ch, quality,
                              exif_len ? ws->exif : NULL, exif_len,
                              write_fn, write_ctx);
    if (rc != SWJ_OK)
        return rc;

    cb.x0 = x0; cb.y0 = y0; cb.cw = cw; cb.ch = ch;
    cb.in_cstride = (w + 1u) >> 1;
    cb.my_next = 0u;
    cb.rows_in_batch = 0u;
    cb.done_all = 0;
    cb.enc_err = 0;
    cb.ws = ws;

    rc = swj_decode_stream(read_fn, read_ctx, crop_row_cb, &cb, NULL, 0u, NULL);
    if (cb.enc_err)
        return cb.enc_err;
    if (!cb.done_all)
        return (rc == SWJ_OK) ? SWJ_ERR_FORMAT : rc;

    rc = swj_enc_stream_finish();
    if (rc != SWJ_OK)
        return rc;

    if (out_cw) *out_cw = cw;
    if (out_ch) *out_ch = ch;
    return SWJ_OK;
}
