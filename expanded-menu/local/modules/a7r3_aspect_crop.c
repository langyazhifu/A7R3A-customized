/*
 * a7r3_aspect_crop.c — pure-RAM aspect-ratio JPEG output for A7R3A (fw 1.00).
 *
 * License: GPL-3.0-or-later. Part of A7R3A-customized RAM extension.
 *
 * Design summary:
 *   - Does NOT modify Sony native shooting / encoder / Backup tables or Flash.
 *   - Background worker decodes the newest SD JPEG with pure integer streaming
 *     codec, center-crops to selected ratio (4:3, 1:1, Hasselblad 65:24 XPan, etc.)
 *     and writes a NEW baseline JPEG with REAL cropped dimensions next to it.
 *   - Original DSC*.JPG / *.ARW are never touched. Output names use non-DSC
 *     "AR<x><num4><suf>" stems (8.3 compliant) and AR* files are never re-cropped.
 *   - All SD pointers come from R3A-verified modules (a7r3_config.c and
 *     a7r3_shutter_sfx.c). Device lock and set_ctx follow a7r3_config.c exactly.
 *   - Only removable /dev/mmc* drives are accepted; /dev/nflash is rejected.
 */
#include "a7r3_aspect_crop.h"
#include "a7r3_shoot_assist.h"
#include "a7r3_sys.h"

#include <stdint.h>
#include <stddef.h>

/* libInfraFsys.so — VERIFIED on A7R3A (a7r3_config.c / a7r3_shutter_sfx.c) */
#define FSYS_GET_DRV_FROM_PATH 0x00016AF1UL
#define FSYS_GET_DEV_MUTEX_ID  0x00016A11UL
#define FSYS_UNLOCK_DEVICE     0x00024F09UL
#define FSYS_GET_MOUNT_DRIVES  0x00017D71UL
#define FSYS_SET_CONTEXT       0x0002501DUL
#define FSYS_PRFILE_FSFIRST    0x0002033DUL
#define FSYS_PRFILE_FSNEXT     0x00020531UL
#define FSYS_PF2_FOPEN         0x0002CB85UL
#define FSYS_PF2_FREAD         0x0002CC31UL
#define FSYS_PF2_FCLOSE        0x0002C9F9UL
#define FSYS_PF2_FWRITE        0x0002CD75UL
#define FSYS_PF2_FSYNC         0x0002CD55UL

/* libInfraMediaCommon.so TNTFS — VERIFIED on A7R3A */
#define MC_TNTFS_OPENDIR       0x0001A2B1UL
#define MC_TNTFS_CLOSEDIR      0x0001A3B5UL
#define MC_TNTFS_READDIR       0x0001A471UL
#define MC_TNTFS_FOPEN         0x0001AA89UL
#define MC_TNTFS_FCLOSE        0x0001ABB1UL
#define MC_TNTFS_FREAD         0x0001AC6DUL
#define MC_TNTFS_FWRITE        0x0001AD51UL

typedef int      (*fsys_drv_fn)(const char *, void **);
typedef int      (*fsys_mutex_fn)(const void *);
typedef int      (*fsys_unlock_fn)(int);
typedef unsigned (*fsys_mounts_fn)(void);
typedef void     (*fsys_ctx_fn)(void *);
typedef int      (*prfile_fsfirst_fn)(void *, const char *, uint32_t, void *);
typedef int      (*prfile_fsnext_fn)(void *, void *);
typedef void    *(*pf2_open_fn)(const char *, const char *);
typedef uint32_t (*pf2_read_fn)(void *, uint32_t, uint32_t, void *);
typedef uint32_t (*pf2_write_fn)(const void *, uint32_t, uint32_t, void *);
typedef int      (*pf2_close_fn)(void *);
typedef int      (*pf2_fsync_fn)(void *);

typedef void    *(*tnt_opendir_fn)(const char *);
typedef const void *(*tnt_readdir_fn)(void *);
typedef int      (*tnt_closedir_fn)(void *);
typedef void    *(*tnt_open_fn)(const char *, const char *);
typedef int      (*tnt_read_fn)(void *, void *, int);
typedef int      (*tnt_write_fn)(void *, const void *, int);
typedef int      (*tnt_close_fn)(void *);

extern int pthread_create(unsigned long *, const void *,
                          void *(*)(void *), void *) __attribute__((weak));

static fsys_drv_fn     g_get_drv;
static fsys_mutex_fn   g_get_mutex;
static fsys_unlock_fn  g_unlock_dev;
static fsys_mounts_fn  g_mount_drives;
static fsys_ctx_fn     g_set_ctx;
static prfile_fsfirst_fn g_fsfirst;
static prfile_fsnext_fn  g_fsnext;
static pf2_open_fn     g_pf_open;
static pf2_read_fn     g_pf_read;
static pf2_write_fn    g_pf_write;
static pf2_close_fn    g_pf_close;
static pf2_fsync_fn    g_pf_fsync;

static tnt_opendir_fn  g_t_opendir;
static tnt_readdir_fn  g_t_readdir;
static tnt_closedir_fn g_t_closedir;
static tnt_open_fn     g_t_open;
static tnt_read_fn     g_t_read;
static tnt_write_fn    g_t_write;
static tnt_close_fn    g_t_close;

/* Static buffers (zero stack bloat, zero malloc) */
static uint8_t g_find1[2112] __attribute__((aligned(8)));
static uint8_t g_find2[2112] __attribute__((aligned(8)));
static struct ar_crop_ws g_ws;

static volatile int g_ready;
static volatile int g_quit;
static volatile int g_worker_running;
static volatile int g_job_busy;
static volatile int g_manual_req;

static int g_ratio;       /* 0..A7R3_AR_RATIO_COUNT-1 (default 0 = off) */
static int g_auto;        /* default 1 */
static int g_qual_idx;    /* 0=90, 1=95 (default), 2=98 */

static volatile unsigned g_st_lock;
static char g_status_buf[192];
static char g_sub_buf[160];

static uint32_t g_baseline_hash;
static int g_baseline_valid;
static uint32_t g_cand_hash;
static unsigned g_cand_first_ms;
static char g_retry_src[32];
static char g_retry_out[40];

static void st_lock(void)
{
    while (__sync_lock_test_and_set(&g_st_lock, 1u))
        a7r3_nanosleep_ms(1u);
}

static void st_unlock(void)
{
    __sync_lock_release(&g_st_lock);
}

/* ---------------- tiny string helpers (freestanding) ---------------- */

static unsigned str_len_s(const char *s)
{
    unsigned n = 0u;
    while (s && s[n]) n++;
    return n;
}

static void str_copy_s(char *dst, const char *src, unsigned cap)
{
    unsigned i = 0u;
    if (!dst || !cap) return;
    if (!src) { dst[0] = 0; return; }
    while (src[i] && i + 1u < cap) { dst[i] = src[i]; i++; }
    dst[i] = 0;
}

static unsigned buf_app_str(char *dst, unsigned pos, unsigned cap, const char *s)
{
    while (s && *s && pos + 1u < cap)
        dst[pos++] = *s++;
    if (cap) dst[pos] = 0;
    return pos;
}

static unsigned buf_app_u32(char *dst, unsigned pos, unsigned cap, unsigned v)
{
    char tmp[12];
    int n = 0, i;
    if (v == 0u) tmp[n++] = '0';
    while (v && n < 11) { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; }
    for (i = n - 1; i >= 0 && pos + 1u < cap; i--)
        dst[pos++] = tmp[i];
    if (cap) dst[pos] = 0;
    return pos;
}

static void ar_zmem(void *p, unsigned n)
{
    uint8_t *b = (uint8_t *)p;
    while (n--) *b++ = 0u;
}

static char c_tolower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static int str_cmp_ci(const char *a, const char *b)
{
    while (*a && c_tolower(*a) == c_tolower(*b)) { a++; b++; }
    return (int)(unsigned char)c_tolower(*a) - (int)(unsigned char)c_tolower(*b);
}

static int starts_with_ci(const char *s, const char *pfx)
{
    while (*pfx) {
        if (c_tolower(*s) != c_tolower(*pfx)) return 0;
        s++; pfx++;
    }
    return 1;
}

static int ends_jpg_ci(const char *name)
{
    unsigned n = str_len_s(name);
    if (n < 5u) return 0;
    return name[n - 4u] == '.' &&
           c_tolower(name[n - 3u]) == 'j' &&
           c_tolower(name[n - 2u]) == 'p' &&
           c_tolower(name[n - 1u]) == 'g';
}

static int extract_num4(const char *name)
{
    int last_dot = -1, i, val = 0, mul = 1;
    unsigned n = str_len_s(name);
    for (i = 0; i < (int)n; i++)
        if (name[i] == '.') { last_dot = i; break; }
    if (last_dot < 0) last_dot = (int)n;
    for (i = last_dot - 1; i >= 0 && name[i] >= '0' && name[i] <= '9'; i--) {
        val += (name[i] - '0') * mul;
        mul *= 10;
    }
    return val;
}

static void set_status_raw(const char *s)
{
    st_lock();
    str_copy_s(g_status_buf, s, sizeof(g_status_buf));
    st_unlock();
}

static void rd_le32_buf(const uint8_t *p, uint32_t *out)
{
    *out = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* ---------------- SD drive acquisition (R3A config.c verified) ---------- */

static int sd_acquire_drive(char dch, void **out_drv, int *out_mtx, uint8_t *out_tntfs,
                            char *out_pf, void **out_ctx)
{
    char root[4];
    void *drv = NULL;
    int rc, mid;
    uint8_t fst;
    const char *dn;
    const uint32_t *st;

    if (!g_get_drv || !g_get_mutex || !g_unlock_dev)
        return -1;
    root[0] = dch; root[1] = ':'; root[2] = '\\'; root[3] = '\0';
    rc = g_get_drv(root, &drv);
    if (rc != 0 || !drv || !a7r3_pm_readable(drv, 0x980u))
        return -1;

    mid = g_get_mutex((const uint8_t *)drv + 0x954);
    if (mid < 0)
        return -1;

    if (!a7r3_pm_readable((const uint8_t *)drv + 0x135c, 4u) ||
        !a7r3_pm_readable((const uint8_t *)drv + 0x954, 11u) ||
        !a7r3_pm_readable((const uint8_t *)drv + 0x920, 1u)) {
        g_unlock_dev(mid);
        return -1;
    }
    st = *(const uint32_t *const *)((const uint8_t *)drv + 0x135c);
    if (!st || !a7r3_pm_readable(st, 4u) || ((*st) & 0x140u) != 0u) {
        g_unlock_dev(mid);
        return -1;
    }
    dn = (const char *)((const uint8_t *)drv + 0x954);
    /* Hard rule: ONLY removable SD media (/dev/mmc*). Never nflash. */
    if (!a7r3_bytes_eq(dn, "/dev/mmc", 8u)) {
        g_unlock_dev(mid);
        return -1;
    }
    fst = *((const uint8_t *)drv + 0x920);
    if (fst != 0x10u) {
        char pf = *((const char *)drv + 0x0a);
        if (pf < 'A' || pf > 'Z') pf = dch;
        if (!g_pf_open || !g_pf_close) {
            g_unlock_dev(mid);
            return -1;
        }
        *out_pf = pf;
        *out_ctx = *(void *const *)((const uint8_t *)drv + 0x250);
    } else {
        if (!g_t_open || !g_t_close) {
            g_unlock_dev(mid);
            return -1;
        }
        *out_pf = dch;
        *out_ctx = 0;
    }
    *out_drv = drv;
    *out_mtx = mid;
    *out_tntfs = (fst == 0x10u) ? 1u : 0u;
    return 0;
}

/* ---------------- Latest non-AR JPEG directory scan ---------------------- */

struct ar_src_ref {
    char path[128];
    char dir[96];
    char name[32];
    char dch;
    char pf;
    uint8_t tntfs;
    uint32_t fsz;
};

static int is_skipped_jpg(const char *name, uint32_t fsz)
{
    if (!name || !name[0] || name[0] == '.') return 1;
    if (starts_with_ci(name, "AR")) return 1;   /* never crop our own output */
    if (starts_with_ci(name, "DXP")) return 1;  /* skip Kevin double-exposure */
    if (!ends_jpg_ci(name)) return 1;
    if (fsz && fsz < 4096u) return 1;           /* tiny thumbnail / junk */
    return 0;
}

static int cand_better(const char *dir, const char *name, int fnum,
                       const char *best_dir, const char *best_name, int best_num)
{
    if (!best_name[0]) return 1;
    if (str_cmp_ci(dir, best_dir) > 0) return 1;
    if (str_cmp_ci(dir, best_dir) < 0) return 0;
    if (fnum >= 0 && best_num >= 0 && fnum != best_num) return fnum > best_num;
    return str_cmp_ci(name, best_name) > 0;
}

static void make_joined(char *dst, const char *dir, const char *name, unsigned cap)
{
    unsigned p = 0u;
    while (dir[p] && p + 2u < cap) { dst[p] = dir[p]; p++; }
    if (p + 1u < cap) dst[p++] = '\\';
    while (*name && p + 1u < cap) dst[p++] = *name++;
    if (cap) dst[p] = 0;
}

/* Caller holds drive mutex. FAT branch. */
static void scan_fat_drive(void *drv, char dch, char pf_main, struct ar_src_ref *best,
                           char *best_dir, char *best_name, int *best_num)
{
    char top1[32], top2[32];
    unsigned si;

    char pf_used = pf_main;
    if (!g_fsfirst || !g_fsnext)
        return;
    top1[0] = 0; top2[0] = 0;

    {
        char pat[32];
        int rc;
        pat[0] = pf_used; pat[1] = ':'; pat[2] = '\\';
        pat[3] = 'D'; pat[4] = 'C'; pat[5] = 'I'; pat[6] = 'M';
        pat[7] = '\\'; pat[8] = '*'; pat[9] = 0;
        if (a7r3_pm_writable((uint8_t *)drv + 0x254, 1u))
            ((uint8_t *)drv)[0x254] = 0u;
        ar_zmem(g_find1, (unsigned)sizeof(g_find1));
        rc = g_fsfirst(drv, pat, 0x80u, g_find1);
        if (rc != 0 && (pf_used == 'A' || pf_used == 'C' || pf_used == 'E')) {
            pf_used = (char)(pf_used + 1);
            pat[0] = pf_used;
            if (a7r3_pm_writable((uint8_t *)drv + 0x254, 1u))
                ((uint8_t *)drv)[0x254] = 0u;
            ar_zmem(g_find1, (unsigned)sizeof(g_find1));
            rc = g_fsfirst(drv, pat, 0x80u, g_find1);
        }
        while (rc == 0) {
            const char *dname = *(const char *const *)g_find1;
            uint8_t attr = g_find1[0x26];
            if (dname && a7r3_pm_readable(dname, 1u) && (attr & 0x10u) && dname[0] != '.') {
                if (!top1[0] || str_cmp_ci(dname, top1) > 0) {
                    str_copy_s(top2, top1, sizeof(top2));
                    str_copy_s(top1, dname, sizeof(top1));
                } else if (!top2[0] || str_cmp_ci(dname, top2) > 0) {
                    str_copy_s(top2, dname, sizeof(top2));
                }
            }
            rc = g_fsnext(drv, g_find1);
        }
    }

    for (si = 0u; si < 2u; si++) {
        const char *sd = (si == 0u) ? top1 : top2;
        char dir[80], fpat[96];
        unsigned k = 0u;
        int rc;
        if (!sd[0]) continue;
        dir[k++] = pf_used; dir[k++] = ':'; dir[k++] = '\\';
        dir[k++] = 'D'; dir[k++] = 'C'; dir[k++] = 'I'; dir[k++] = 'M';
        dir[k++] = '\\';
        str_copy_s(dir + k, sd, sizeof(dir) - k);
        str_copy_s(fpat, dir, sizeof(fpat));
        k = str_len_s(fpat);
        fpat[k++] = '\\'; fpat[k++] = '*'; fpat[k] = 0;

        if (a7r3_pm_writable((uint8_t *)drv + 0x254, 1u))
            ((uint8_t *)drv)[0x254] = 0u;
        ar_zmem(g_find2, (unsigned)sizeof(g_find2));
        rc = g_fsfirst(drv, fpat, 0x80u, g_find2);
        while (rc == 0) {
            const char *fname = *(const char *const *)g_find2;
            uint8_t fattr = g_find2[0x26];
            uint32_t fsz = 0u;
            rd_le32_buf(g_find2 + 0x08, &fsz);
            if (fname && a7r3_pm_readable(fname, 1u) && !(fattr & 0x10u) &&
                !is_skipped_jpg(fname, fsz)) {
                int fnum = extract_num4(fname);
                if (cand_better(dir, fname, fnum, best_dir, best_name, *best_num)) {
                    make_joined(best->path, dir, fname, sizeof(best->path));
                    str_copy_s(best_dir, dir, 96u);
                    str_copy_s(best_name, fname, 32u);
                    *best_num = fnum;
                    str_copy_s(best->dir, dir, sizeof(best->dir));
                    str_copy_s(best->name, fname, sizeof(best->name));
                    best->dch = dch;
                    best->pf = pf_used;
                    best->tntfs = 0u;
                    best->fsz = fsz;
                }
            }
            rc = g_fsnext(drv, g_find2);
        }
    }
}

/* Caller holds drive mutex. TNTFS branch. */
static void scan_tntfs_drive(char dch, struct ar_src_ref *best,
                             char *best_dir, char *best_name, int *best_num)
{
    char dpath[40], top1[32], top2[32];
    void *dir;
    unsigned si;

    if (!g_t_opendir || !g_t_readdir || !g_t_closedir)
        return;
    top1[0] = 0; top2[0] = 0;
    dpath[0] = dch; dpath[1] = ':'; dpath[2] = '\\';
    dpath[3] = 'D'; dpath[4] = 'C'; dpath[5] = 'I'; dpath[6] = 'M'; dpath[7] = 0;

    dir = g_t_opendir(dpath);
    if (dir) {
        for (;;) {
            const uint8_t *ent = (const uint8_t *)g_t_readdir(dir);
            const char *dname;
            if (!ent || !a7r3_pm_readable(ent, 0x14u)) break;
            dname = (const char *)(ent + 0x13);
            if (ent[0x12] != 4u || dname[0] == '.' || !dname[0]) continue;
            if (!top1[0] || str_cmp_ci(dname, top1) > 0) {
                str_copy_s(top2, top1, sizeof(top2));
                str_copy_s(top1, dname, sizeof(top1));
            } else if (!top2[0] || str_cmp_ci(dname, top2) > 0) {
                str_copy_s(top2, dname, sizeof(top2));
            }
        }
        g_t_closedir(dir);
    }

    for (si = 0u; si < 2u; si++) {
        const char *sd = (si == 0u) ? top1 : top2;
        char sub[80];
        void *sdir;
        unsigned k = 0u;
        if (!sd[0]) continue;
        str_copy_s(sub, dpath, sizeof(sub));
        k = str_len_s(sub);
        sub[k++] = '\\';
        str_copy_s(sub + k, sd, sizeof(sub) - k);
        sdir = g_t_opendir(sub);
        if (sdir) {
            for (;;) {
                const uint8_t *fe = (const uint8_t *)g_t_readdir(sdir);
                const char *fname;
                if (!fe || !a7r3_pm_readable(fe, 0x14u)) break;
                fname = (const char *)(fe + 0x13);
                if (fe[0x12] == 4u || is_skipped_jpg(fname, 0u)) continue;
                {
                    int fnum = extract_num4(fname);
                    if (cand_better(sub, fname, fnum, best_dir, best_name, *best_num)) {
                        make_joined(best->path, sub, fname, sizeof(best->path));
                        str_copy_s(best_dir, sub, 96u);
                        str_copy_s(best_name, fname, 32u);
                        *best_num = fnum;
                        str_copy_s(best->dir, sub, sizeof(best->dir));
                        str_copy_s(best->name, fname, sizeof(best->name));
                        best->dch = dch;
                        best->pf = dch;
                        best->tntfs = 1u;
                        best->fsz = 0u;
                    }
                }
            }
            g_t_closedir(sdir);
        }
    }
}

static int find_latest_jpg(struct ar_src_ref *out)
{
    unsigned drives, di;
    char best_dir[96], best_name[32];
    int best_num = -1;

    if (!g_mount_drives || !g_get_drv)
        return -1;
    drives = g_mount_drives();
    if (!drives)
        return -1;

    best_dir[0] = 0; best_name[0] = 0;
    ar_zmem(out, (unsigned)sizeof(*out));

    for (di = 0u; di < 26u; di++) {
        void *drv = NULL, *ctx = NULL;
        int mtx = -1;
        char pf = 0;
        uint8_t tntfs = 0u;
        char dch = (char)('A' + di);
        if ((drives & (1u << di)) == 0u)
            continue;
        if (sd_acquire_drive(dch, &drv, &mtx, &tntfs, &pf, &ctx) != 0)
            continue;
        if (!tntfs)
            scan_fat_drive(drv, dch, pf, out, best_dir, best_name, &best_num);
        else
            scan_tntfs_drive(dch, out, best_dir, best_name, &best_num);
        g_unlock_dev(mtx);
    }
    return out->path[0] ? 0 : -1;
}

/* ---------------- File IO bridges for streaming codec --------------------- */

struct job_io {
    void *fp;
    int is_tntfs;
    const char *devname; /* drv + 0x954 ("/dev/mmc..."), device mutex name */
    void *fs_ctx;        /* drv + 0x250, passed to SET_CONTEXT before PF2 calls */
};

/* Lock/unlock helpers: the device mutex is held ONLY for brief single IO ops
 * (<= 64 KiB read/write bursts, open/close/fsync), NEVER across multi-second
 * CPU decode/encode so camera shooting/playback never stalls on the SD lock. */
static int job_io_lock(const struct job_io *io)
{
    if (!io || !io->devname || !g_get_mutex) return -1;
    return g_get_mutex(io->devname);
}

static void job_io_unlock(int m)
{
    if (m >= 0 && g_unlock_dev)
        g_unlock_dev(m);
}

static volatile uint32_t g_io_rbytes, g_io_wbytes, g_io_reopens;

static int job_read_cb(void *ctx, uint8_t *buf, uint32_t max_len)
{
    struct job_io *io = (struct job_io *)ctx;
    int m, n = -1;
    if (g_quit || !io || !io->fp || !max_len) return -1;
    m = job_io_lock(io);
    if (m < 0) return -1;
    if (!io->fp) {
        job_io_unlock(m);
        return -1;
    }
    if (io->is_tntfs) {
        n = g_t_read(io->fp, buf, (int)max_len);
    } else {
        uint32_t got;
        if (g_set_ctx && io->fs_ctx) g_set_ctx(io->fs_ctx);
        got = g_pf_read(buf, 1u, max_len, io->fp);
        n = (got > max_len) ? -1 : (int)got;
    }
    job_io_unlock(m);
    if (n < 0) return -1;
    g_io_rbytes += (uint32_t)n;
    return n;
}

static int job_write_cb(void *ctx, const uint8_t *buf, uint32_t len)
{
    struct job_io *io = (struct job_io *)ctx;
    uint32_t done = 0u;
    if (g_quit || !io || !io->fp) return -1;
    while (done < len) {
        uint32_t n = 0u;
        int m;
        if (g_quit) return -1;
        m = job_io_lock(io);
        if (m < 0) return -1;
        if (!io->fp) {
            job_io_unlock(m);
            return -1;
        }
        if (io->is_tntfs) {
            int w = g_t_write(io->fp, buf + done, (int)(len - done));
            if (w > 0) n = (uint32_t)w;
        } else {
            if (g_set_ctx && io->fs_ctx) g_set_ctx(io->fs_ctx);
            n = g_pf_write(buf + done, 1u, len - done, io->fp);
        }
        job_io_unlock(m);
        if (n == 0u || n > len - done) return -1;
        done += n;
        g_io_wbytes += n;
    }
    return (int)done;
}

struct reopen_ctx {
    struct job_io *io;
    char dch;
    char pf;
    int is_tntfs;
    void *ctx;
    char path[128];
};

static void close_raw_fp(void *fp, int is_tntfs)
{
    if (!fp) return;
    if (is_tntfs) g_t_close(fp);
    else g_pf_close(fp);
}

/* Unlocked close: caller already holds the device mutex. */
static void io_close_fp(struct job_io *io)
{
    if (!io) return;
    close_raw_fp(io->fp, io->is_tntfs);
    io->fp = 0;
}

/* Locked close: safe to call when caller does NOT hold the device mutex. */
static void io_close_fp_locked(struct job_io *io)
{
    int m;
    if (!io || !io->fp) return;
    m = job_io_lock(io);
    if (m < 0) {
        /* Device mutex unavailable (e.g. card removed): best-effort close. */
        io_close_fp(io);
        return;
    }
    io_close_fp(io);
    job_io_unlock(m);
}

/* Verified modes on A7R3A (a7r3_config.c):
 *   PF2   read "r",  write "w"
 *   TNTFS read "rb", write "w+"
 */
static void *io_open_path(const char *path, int for_write, int is_tntfs, void *ctx)
{
    if (is_tntfs)
        return g_t_open(path, for_write ? "w+" : "rb");
    if (g_set_ctx) g_set_ctx(ctx);
    return g_pf_open(path, for_write ? "w" : "r");
}

static int reopen_in_cb(void *ctx_v)
{
    struct reopen_ctx *rc = (struct reopen_ctx *)ctx_v;
    int m;
    if (g_quit || !rc || !rc->io) return -1;
    m = job_io_lock(rc->io);
    if (m < 0) return -1;
    io_close_fp(rc->io);
    rc->io->fp = io_open_path(rc->path, 0, rc->is_tntfs, rc->ctx);
    job_io_unlock(m);
    g_io_reopens++;
    return rc->io->fp ? 0 : -1;
}

/* ---------------- Output naming (8.3, non-DSC, no overwrite) ------------- */

static void extract_4digits(const char *name, char out4[5])
{
    int last_dot = -1, i, start, count;
    unsigned n = str_len_s(name);
    for (i = 0; i < (int)n; i++)
        if (name[i] == '.') { last_dot = i; break; }
    if (last_dot < 0) last_dot = (int)n;
    start = last_dot;
    while (start > 0 && name[start - 1] >= '0' && name[start - 1] <= '9') start--;
    count = last_dot - start;
    out4[0] = '0'; out4[1] = '0'; out4[2] = '0'; out4[3] = '0'; out4[4] = 0;
    if (count >= 4) {
        int s = last_dot - 4;
        out4[0] = name[s]; out4[1] = name[s + 1];
        out4[2] = name[s + 2]; out4[3] = name[s + 3];
    } else if (count > 0) {
        int off = 4 - count;
        for (i = 0; i < count; i++) out4[off + i] = name[start + i];
    }
}

static void make_candidate_name(int ratio_id, const char *src_name, int slot,
                                char out_name[16])
{
    char d4[5];
    char suf;
    extract_4digits(src_name, d4);
    if (slot < 10) suf = (char)('0' + slot);
    else suf = (char)('A' + (slot - 10));
    out_name[0] = 'A'; out_name[1] = 'R';
    out_name[2] = g_ar_ratios[ratio_id].code;
    out_name[3] = d4[0]; out_name[4] = d4[1]; out_name[5] = d4[2]; out_name[6] = d4[3];
    out_name[7] = suf;
    out_name[8] = '.'; out_name[9] = 'J'; out_name[10] = 'P'; out_name[11] = 'G';
    out_name[12] = 0;
}

/* ---------------- Single photo crop job ---------------------------------- */

static void format_status_ok(const char *out_name, uint32_t cw, uint32_t ch, unsigned ms)
{
    char buf[192];
    unsigned p = 0u;
    buf[0] = 0;
    p = buf_app_str(buf, p, sizeof(buf), "成功输出 ");
    p = buf_app_str(buf, p, sizeof(buf), out_name);
    p = buf_app_str(buf, p, sizeof(buf), " (");
    p = buf_app_u32(buf, p, sizeof(buf), cw);
    p = buf_app_str(buf, p, sizeof(buf), "x");
    p = buf_app_u32(buf, p, sizeof(buf), ch);
    p = buf_app_str(buf, p, sizeof(buf), ") ");
    p = buf_app_u32(buf, p, sizeof(buf), ms / 1000u);
    p = buf_app_str(buf, p, sizeof(buf), ".");
    p = buf_app_u32(buf, p, sizeof(buf), (ms % 1000u) / 100u);
    p = buf_app_str(buf, p, sizeof(buf), "s，原片已保留");
    set_status_raw(buf);
}

static void do_crop_job(const struct ar_src_ref *ref, int ratio_id, int qual_idx)
{
    struct job_io in_io, out_io;
    struct reopen_ctx rctx;
    void *drv = NULL, *ctx = NULL;
    int mtx = -1;
    char pf = 0;
    uint8_t tntfs = 0u;
    char out_name[16];
    char out_path[128];
    char err_note[192];
    uint32_t cw = 0u, ch = 0u;
    int rc = SWJ_OK, slot, found_slot = -1, reuse_retry = 0;
    unsigned t0;
    const int quals[3] = { 90, 95, 98 };
    int quality = quals[(qual_idx >= 0 && qual_idx < 3) ? qual_idx : 1];

    in_io.fp = 0; out_io.fp = 0;
    in_io.is_tntfs = out_io.is_tntfs = 0;
    in_io.devname = out_io.devname = 0;
    in_io.fs_ctx = out_io.fs_ctx = 0;
    err_note[0] = 0;

    if (ratio_id <= 0 || ratio_id >= A7R3_AR_RATIO_COUNT) {
        set_status_raw("未裁切：请先选择上方目标画幅比例");
        return;
    }
    if (starts_with_ci(ref->name, "AR")) {
        set_status_raw("未裁切：不会处理本功能输出的 AR 开头文件");
        return;
    }

    if (sd_acquire_drive(ref->dch, &drv, &mtx, &tntfs, &pf, &ctx) != 0) {
        set_status_raw("未裁切：SD 卡不可用或已拔出");
        return;
    }
    in_io.is_tntfs = out_io.is_tntfs = tntfs;
    in_io.devname = out_io.devname = (const char *)((const uint8_t *)drv + 0x954);
    in_io.fs_ctx = out_io.fs_ctx = ctx;

    /* Open input while holding initial mutex, then RELEASE it BEFORE any
     * streaming read (job_read_cb takes its own short per-call device lock;
     * holding mtx across it would risk non-recursive mutex deadlock). */
    g_io_rbytes = g_io_wbytes = g_io_reopens = 0u;
    in_io.fp = io_open_path(ref->path, 0, tntfs, ctx);
    if (!in_io.fp) {
        set_status_raw("未裁切：打不开源 JPEG 文件");
        goto cleanup;
    }
    if (mtx >= 0) { g_unlock_dev(mtx); mtx = -1; }

    /* Pre-probe header before creating any output file (no outer lock held). */
    {
        uint32_t w = 0u, h = 0u, exl = 0u, x0, y0, tcw, tch;
        int orient = 1;
        rc = ar_probe_jpeg(job_read_cb, &in_io, &g_ws, &w, &h, &orient, &exl);
        if (rc != SWJ_OK) {
            if (rc == SWJ_ERR_UNSUP)
                str_copy_s(err_note, "已跳过：渐进式/非基线 JPEG 不支持（原片未动）", sizeof(err_note));
            else
                str_copy_s(err_note, "已跳过：JPEG 头读取失败（可能仍在写入或格式特殊）", sizeof(err_note));
            goto cleanup;
        }
        if (ar_compute_crop(ratio_id, w, h, orient, &x0, &y0, &tcw, &tch) != 0) {
            str_copy_s(err_note, "已跳过：当前画幅与目标比例无法有效裁切", sizeof(err_note));
            goto cleanup;
        }
        if (tcw == w && tch == h) {
            str_copy_s(err_note, "无需裁切：最近 JPEG 已是目标尺寸（原片未动）", sizeof(err_note));
            rc = SWJ_OK;
            goto cleanup;
        }
    }

    /* Choose non-colliding output filename and create output under one short
     * device mutex hold (direct open/close only, no job_read_cb inside). */
    {
        int mslot = job_io_lock(&in_io);
        if (mslot < 0) {
            str_copy_s(err_note, "未裁切：获取 SD 设备锁失败", sizeof(err_note));
            goto cleanup;
        }
        if (g_retry_src[0] && str_cmp_ci(g_retry_src, ref->name) == 0) {
            str_copy_s(out_name, g_retry_out, sizeof(out_name));
            reuse_retry = 1;
        }
        if (!reuse_retry) {
            for (slot = 0; slot < 36; slot++) {
                void *test_fp;
                char cand_full[128];
                make_candidate_name(ratio_id, ref->name, slot, out_name);
                make_joined(cand_full, ref->dir, out_name, sizeof(cand_full));
                test_fp = io_open_path(cand_full, 0, tntfs, ctx);
                if (test_fp) {
                    close_raw_fp(test_fp, tntfs);
                    continue;
                }
                found_slot = slot;
                break;
            }
            if (found_slot < 0) {
                job_io_unlock(mslot);
                str_copy_s(err_note, "未输出：同名后缀已用尽，请清理 SD 卡上旧的 AR 开头文件", sizeof(err_note));
                goto cleanup;
            }
        } else {
            found_slot = 1;
        }

        make_joined(out_path, ref->dir, out_name, sizeof(out_path));
        out_io.fp = io_open_path(out_path, 1, tntfs, ctx);
        job_io_unlock(mslot);
        if (!out_io.fp) {
            str_copy_s(err_note, "输出失败：无法在 DCIM 目录创建新文件（检查卡空间/写保护）", sizeof(err_note));
            goto cleanup;
        }
    }

    rctx.io = &in_io; rctx.dch = ref->dch; rctx.pf = pf;
    rctx.is_tntfs = tntfs; rctx.ctx = ctx;
    str_copy_s(rctx.path, ref->path, sizeof(rctx.path));

    /* Release the initial device mutex BEFORE multi-second decode/encode.
     * From here on, read/write/reopen callbacks take short per-IO locks. */
    if (mtx >= 0) { g_unlock_dev(mtx); mtx = -1; }

    t0 = a7r3_now_ms();
    rc = ar_crop_jpeg_stream(ratio_id, quality,
                             job_read_cb, &in_io, reopen_in_cb, &rctx,
                             job_write_cb, &out_io, &g_ws, &cw, &ch);
    /* Close and fsync output under a short device lock. */
    if (out_io.fp) {
        int m = job_io_lock(&out_io);
        if (!tntfs && g_pf_fsync) (void)g_pf_fsync(out_io.fp);
        io_close_fp(&out_io);
        job_io_unlock(m);
    }
    io_close_fp_locked(&in_io);

    if (g_quit) {
        /* Extension is being removed: keep silent about partial file. */
        goto unlock_only;
    }

    if (rc == SWJ_OK) {
        unsigned dt = a7r3_now_ms() - t0;
        g_retry_src[0] = 0;
        g_retry_out[0] = 0;
        format_status_ok(out_name, cw, ch, dt);
        a7r3_log_str("SDK_AR_OK ");
        a7r3_log_str(out_name);
        a7r3_log_str("\n");
        a7r3_log_hex("SDK_AR_DIM=", ((unsigned long)(cw & 0xffffu) << 16) | (ch & 0xffffu));
    } else {
        str_copy_s(g_retry_src, ref->name, sizeof(g_retry_src));
        str_copy_s(g_retry_out, out_name, sizeof(g_retry_out));
        err_note[0] = 0;
        {
            char b[192];
            unsigned p = 0u;
            unsigned u_rc = (unsigned)(rc < 0 ? -rc : rc);
            b[0] = 0;
            p = buf_app_str(b, p, sizeof(b), "本次裁切未完成 rc=");
            if (rc < 0) p = buf_app_str(b, p, sizeof(b), "-");
            p = buf_app_u32(b, p, sizeof(b), u_rc);
            p = buf_app_str(b, p, sizeof(b), "（原片未动，下次重试覆盖同名半成品）");
            str_copy_s(err_note, b, sizeof(err_note));
        }
        a7r3_log_hex("SDK_AR_FAIL=", (unsigned long)(uint32_t)rc);
        a7r3_log_hex("SDK_AR_RB=", (unsigned long)g_io_rbytes);
        a7r3_log_hex("SDK_AR_WB=", (unsigned long)g_io_wbytes);
        a7r3_log_hex("SDK_AR_REOPEN=", (unsigned long)g_io_reopens);
        set_status_raw(err_note);
    }
    goto unlock_only;

cleanup:
    /* Reached only with initial device mutex still held (mtx >= 0) or none (-1)
     * with no streaming having started. Close safely in both cases. */
    if (mtx >= 0) {
        io_close_fp(&in_io);
        if (out_io.fp) {
            if (!tntfs && g_pf_fsync) (void)g_pf_fsync(out_io.fp);
            io_close_fp(&out_io);
        }
    } else {
        io_close_fp_locked(&in_io);
        if (out_io.fp) {
            int m = job_io_lock(&out_io);
            if (!tntfs && g_pf_fsync) (void)g_pf_fsync(out_io.fp);
            io_close_fp(&out_io);
            job_io_unlock(m);
        }
    }
    if (err_note[0])
        set_status_raw(err_note);
unlock_only:
    if (mtx >= 0)
        g_unlock_dev(mtx);
}

/* ---------------- Background worker & auto detector ----------------------- */

static uint32_t hash_ref(const struct ar_src_ref *r)
{
    uint32_t h = 2166136261u;
    const char *p;
    for (p = r->dir; *p; p++) { h ^= (uint8_t)*p; h *= 16777619u; }
    for (p = r->name; *p; p++) { h ^= (uint8_t)*p; h *= 16777619u; }
    h ^= r->fsz; h *= 16777619u;
    return h ? h : 1u;
}

static void invalidate_auto_baseline(void)
{
    g_baseline_valid = 0;
    g_cand_hash = 0u;
    a7r3_dsb();
}

static void *ar_worker_main(void *arg)
{
    struct ar_src_ref latest;
    unsigned last_scan_ms = 0u;
    (void)arg;
    g_worker_running = 1;
    a7r3_dsb();
    a7r3_nanosleep_ms(600u);

    while (!g_quit) {
        int want_manual;
        int run_job = 0, is_manual = 0;

        if (g_quit) break;
        want_manual = g_manual_req;
        if (want_manual) {
            g_manual_req = 0;
            run_job = 1;
            is_manual = 1;
        } else if (g_auto && g_ratio > 0) {
            unsigned now = a7r3_now_ms();
            if ((unsigned)(now - last_scan_ms) >= 1500u &&
                !a7r3_shoot_assist_is_busy()) {
                last_scan_ms = now;
                if (find_latest_jpg(&latest) == 0) {
                    uint32_t h = hash_ref(&latest);
                    if (!g_baseline_valid) {
                        g_baseline_hash = h;
                        g_baseline_valid = 1;
                    } else if (h != g_baseline_hash) {
                        if (g_cand_hash != h) {
                            g_cand_hash = h;
                            g_cand_first_ms = now;
                        } else if ((unsigned)(now - g_cand_first_ms) >= 2500u) {
                            /* Stable for 2.5 s -> schedule once and mark seen so
                             * a bad/unsupported file is never retried in a loop. */
                            g_baseline_hash = h;
                            g_cand_hash = 0u;
                            run_job = 1;
                            is_manual = 0;
                        }
                    } else {
                        g_cand_hash = 0u;
                    }
                }
            }
        }

        if (run_job && !g_quit) {
            int rid = g_ratio, qidx = g_qual_idx;
            struct ar_src_ref target;
            ar_zmem(&target, (unsigned)sizeof(target));
            g_job_busy = 1;
            a7r3_dsb();
            set_status_raw(is_manual ? "后台开始手动裁切最近一张 JPEG..." : "检测到新照片，后台裁切中（原片保留）...");
            if (is_manual) {
                if (find_latest_jpg(&target) != 0)
                    set_status_raw("未找到可裁切的 JPEG：纯 RAW 拍摄无全尺寸 JPEG（请用 RAW+JPEG 或 JPEG）");
                else
                    do_crop_job(&target, rid, qidx);
            } else {
                do_crop_job(&latest, rid, qidx);
            }
            g_job_busy = 0;
            a7r3_dsb();
        }

        /* Sleep in small slices for prompt quit / manual response */
        for (int i = 0; i < 4; i++) {
            if (g_quit || g_manual_req) break;
            a7r3_nanosleep_ms(150u);
        }
    }
    g_worker_running = 0;
    a7r3_dsb();
    return 0;
}

/* ---------------- Public API --------------------------------------------- */

int a7r3_aspect_crop_is_ready(void)
{
    return g_ready ? 1 : 0;
}

void a7r3_aspect_crop_service_tick(void)
{
    static int spawn_tries;
    unsigned long fsys_base, mc_base;
    if (g_quit || g_worker_running)
        return;
    if (spawn_tries >= 12)
        return;
    fsys_base = a7r3_mod_base("/libInfraFsys.so");
    if (!fsys_base) {
        a7r3_log_str("SDK_AR_NO_FSYS\n");
        return;
    }
    spawn_tries++;
    g_get_drv = (fsys_drv_fn)(uintptr_t)(fsys_base + FSYS_GET_DRV_FROM_PATH);
    g_get_mutex = (fsys_mutex_fn)(uintptr_t)(fsys_base + FSYS_GET_DEV_MUTEX_ID);
    g_unlock_dev = (fsys_unlock_fn)(uintptr_t)(fsys_base + FSYS_UNLOCK_DEVICE);
    g_mount_drives = (fsys_mounts_fn)(uintptr_t)(fsys_base + FSYS_GET_MOUNT_DRIVES);
    g_set_ctx = (fsys_ctx_fn)(uintptr_t)(fsys_base + FSYS_SET_CONTEXT);
    g_fsfirst = (prfile_fsfirst_fn)(uintptr_t)(fsys_base + FSYS_PRFILE_FSFIRST);
    g_fsnext = (prfile_fsnext_fn)(uintptr_t)(fsys_base + FSYS_PRFILE_FSNEXT);
    g_pf_open = (pf2_open_fn)(uintptr_t)(fsys_base + FSYS_PF2_FOPEN);
    g_pf_read = (pf2_read_fn)(uintptr_t)(fsys_base + FSYS_PF2_FREAD);
    g_pf_close = (pf2_close_fn)(uintptr_t)(fsys_base + FSYS_PF2_FCLOSE);
    g_pf_write = (pf2_write_fn)(uintptr_t)(fsys_base + FSYS_PF2_FWRITE);
    g_pf_fsync = (pf2_fsync_fn)(uintptr_t)(fsys_base + FSYS_PF2_FSYNC);

    mc_base = a7r3_mod_base("/libInfraMediaCommon.so");
    if (mc_base) {
        g_t_opendir = (tnt_opendir_fn)(uintptr_t)(mc_base + MC_TNTFS_OPENDIR);
        g_t_readdir = (tnt_readdir_fn)(uintptr_t)(mc_base + MC_TNTFS_READDIR);
        g_t_closedir = (tnt_closedir_fn)(uintptr_t)(mc_base + MC_TNTFS_CLOSEDIR);
        g_t_open = (tnt_open_fn)(uintptr_t)(mc_base + MC_TNTFS_FOPEN);
        g_t_close = (tnt_close_fn)(uintptr_t)(mc_base + MC_TNTFS_FCLOSE);
        g_t_read = (tnt_read_fn)(uintptr_t)(mc_base + MC_TNTFS_FREAD);
        g_t_write = (tnt_write_fn)(uintptr_t)(mc_base + MC_TNTFS_FWRITE);
    }

    g_ready = 1;
    a7r3_dsb();
    {
        unsigned long tid = 0;
        int (*volatile pc)(unsigned long *, const void *, void *(*)(void *), void *) = pthread_create;
        if (pc) {
            if (pc(&tid, 0, ar_worker_main, 0) == 0) {
                a7r3_log_hex("SDK_AR_THREAD=", (unsigned long)(tid != 0));
                return;
            }
        }
        spawn_tries = 12; /* cannot spawn threads -> stop hammering */
        g_ready = 0;
        set_status_raw("后台线程启动失败（pthread 不可用），功能不可用");
        a7r3_log_str("SDK_AR_NO_THREAD\n");
    }
}

void a7r3_aspect_crop_remove(void)
{
    int i;
    g_quit = 1;
    g_auto = 0;
    a7r3_dsb();
    for (i = 0; i < 30; i++) {
        if (!g_worker_running) break;
        a7r3_nanosleep_ms(50u);
    }
    g_ready = 0;
    a7r3_dsb();
}

void a7r3_aspect_crop_reset_defaults(void)
{
    g_ratio = 0;
    g_auto = 1;
    g_qual_idx = 1;
    invalidate_auto_baseline();
    a7r3_dsb();
}

int a7r3_aspect_crop_get_ratio(void) { return g_ratio; }

void a7r3_aspect_crop_set_ratio(int v)
{
    if (v < 0 || v >= A7R3_AR_RATIO_COUNT) v = 0;
    if (v != g_ratio) {
        g_ratio = v;
        invalidate_auto_baseline();
        if (v == 0)
            set_status_raw("裁切已关闭：拍摄将只保留机身原始照片");
        else
            set_status_raw("比例已设定：新拍照片将自动后台输出；旧片可按下方按钮立即裁切");
        a7r3_dsb();
    }
}

int a7r3_aspect_crop_get_auto(void) { return g_auto; }

void a7r3_aspect_crop_set_auto(int v)
{
    v = v ? 1 : 0;
    if (v != g_auto) {
        g_auto = v;
        invalidate_auto_baseline();
        a7r3_dsb();
    }
}

int a7r3_aspect_crop_get_qual_idx(void) { return g_qual_idx; }

void a7r3_aspect_crop_set_qual_idx(int v)
{
    if (v < 0 || v > 2) v = 1;
    g_qual_idx = v;
    a7r3_dsb();
}

void a7r3_aspect_crop_request_latest(void)
{
    if (!g_worker_running) {
        set_status_raw("后台线程尚未就绪（注入后稍候 3 秒再试）");
        return;
    }
    g_manual_req = 1;
    a7r3_dsb();
}

void a7r3_aspect_crop_status_line(char *dst, unsigned cap)
{
    if (!dst || !cap) return;
    st_lock();
    str_copy_s(dst, g_status_buf[0] ? g_status_buf : "就绪：选择比例后新拍照片将自动输出真实尺寸 JPEG（原片保留）", cap);
    st_unlock();
    if (g_job_busy) {
        /* Append busy hint safely */
        unsigned n = str_len_s(dst);
        const char *tag = " [处理中]";
        unsigned i = 0u;
        while (tag[i] && n + 1u < cap) dst[n++] = tag[i++];
        dst[n] = 0;
    }
}

void a7r3_aspect_crop_sub_guide(char *dst, unsigned cap)
{
    char tmp[192];
    unsigned p = 0u;
    if (!dst || !cap) return;
    a7r3_aspect_crop_status_line(tmp, sizeof(tmp));
    /* Submenu guide shows current ratio + auto state + short status */
    dst[0] = 0;
    p = buf_app_str(dst, p, cap, "当前：");
    if (g_ratio > 0 && g_ratio < A7R3_AR_RATIO_COUNT) {
        p = buf_app_str(dst, p, cap, g_ar_ratios[g_ratio].label);
        p = buf_app_str(dst, p, cap, g_auto ? " · 自动开" : " · 手动");
    } else {
        p = buf_app_str(dst, p, cap, "关闭裁切");
    }
    p = buf_app_str(dst, p, cap, " | ");
    p = buf_app_str(dst, p, cap, tmp);
}
