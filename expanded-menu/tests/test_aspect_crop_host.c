/*
 * Freestanding Win32 host test for a7r3_aspect_crop_core.c (no libc).
 * Linked only against kernel32.dll, mirrors tools/run_sa_host_tests.py.
 *
 * Modes:
 *   test_aspect_crop_host.exe unit
 *       Run internal geometry + EXIF endian/patch assertions; print UNIT_SUM.
 *   test_aspect_crop_host.exe batch <manifest_path>
 *       Each manifest line: <ratio_id> <quality> <in_path> <out_path>
 *       Print one line per job: RESULT <idx> <rc> <cw> <ch>
 *       and write output JPEG file (discarded content if rc != 0).
 *
 * Lives under tests/ and is NEVER compiled into the camera .so.
 * License: GPL-3.0-or-later.
 */
#include "../local/modules/a7r3_aspect_crop_core.h"

typedef unsigned long DWORD;
typedef unsigned long long ULONGLONG;
typedef void *HANDLE;
typedef int BOOL;

#define GENERIC_READ  0x80000000u
#define GENERIC_WRITE 0x40000000u
#define OPEN_EXISTING 3u
#define CREATE_ALWAYS 2u
#define FILE_ATTRIBUTE_NORMAL 0x80u
#define INVALID_HANDLE_VALUE ((HANDLE)(long long)-1)
#define FILE_BEGIN 0u

extern __attribute__((dllimport)) HANDLE CreateFileA(const char *, DWORD, DWORD, void *, DWORD, DWORD, HANDLE);
extern __attribute__((dllimport)) BOOL ReadFile(HANDLE, void *, DWORD, DWORD *, void *);
extern __attribute__((dllimport)) BOOL WriteFile(HANDLE, const void *, DWORD, DWORD *, void *);
extern __attribute__((dllimport)) DWORD GetFileSize(HANDLE, DWORD *);
extern __attribute__((dllimport)) DWORD SetFilePointer(HANDLE, long, long *, DWORD);
extern __attribute__((dllimport)) BOOL CloseHandle(HANDLE);
extern __attribute__((dllimport)) HANDLE GetStdHandle(DWORD);
extern __attribute__((dllimport)) void ExitProcess(DWORD);

void *memset(void *dst, int c, unsigned long n)
{
    unsigned char *p = (unsigned char *)dst;
    while (n--) *p++ = (unsigned char)c;
    return dst;
}

void *memcpy(void *dst, const void *src, unsigned long n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    while (n--) *d++ = *s++;
    return dst;
}

void __main(void) {}

/* ---------------- tiny stdout formatting ---------------- */
static void out_str(const char *s)
{
    HANDLE h = GetStdHandle((DWORD)-11);
    DWORD w = 0;
    DWORD n = 0;
    while (s[n]) n++;
    WriteFile(h, s, n, &w, 0);
}

static void out_int(long v)
{
    char buf[20];
    int i = 0;
    unsigned long u;
    if (v < 0) { out_str("-"); u = (unsigned long)(-v); }
    else u = (unsigned long)v;
    do { buf[i++] = (char)('0' + (u % 10u)); u /= 10u; } while (u);
    while (i > 0) { char c[2]; c[0] = buf[--i]; c[1] = 0; out_str(c); }
}

/* ---------------- buffered file streams over Win32 ---------------- */
struct host_file {
    HANDLE h;
    uint8_t buf[65536];
    uint32_t pos, len;
    int write_err;
};

static int hf_open_rd(struct host_file *f, const char *path)
{
    DWORD hi = 0;
    f->h = CreateFileA(path, GENERIC_READ, 1u, 0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (f->h == INVALID_HANDLE_VALUE) return -1;
    f->pos = 0u; f->len = 0u; f->write_err = 0;
    if (GetFileSize(f->h, &hi) == 0xffffffffu && hi == 0u) { CloseHandle(f->h); return -1; }
    return 0;
}

static int hf_open_wr(struct host_file *f, const char *path)
{
    f->h = CreateFileA(path, GENERIC_WRITE, 0u, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (f->h == INVALID_HANDLE_VALUE) return -1;
    f->pos = 0u; f->len = 0u; f->write_err = 0;
    return 0;
}

static void hf_close(struct host_file *f)
{
    if (f->h != INVALID_HANDLE_VALUE) CloseHandle(f->h);
    f->h = INVALID_HANDLE_VALUE;
}

static int hf_read(void *ctx, uint8_t *buf, uint32_t max_len)
{
    struct host_file *f = (struct host_file *)ctx;
    DWORD got = 0;
    if (!ReadFile(f->h, buf, (DWORD)max_len, &got, 0))
        return -1;
    (void)buf;
    /* unbuffered direct read for simplicity (64 KB calls from swj) */
    (void)f->buf; (void)f->pos; (void)f->len;
    return (int)got;
}

static int hf_write(void *ctx, const uint8_t *buf, uint32_t len)
{
    struct host_file *f = (struct host_file *)ctx;
    DWORD wr = 0;
    if (f->write_err) return -1;
    if (!WriteFile(f->h, buf, (DWORD)len, &wr, 0) || wr != len) {
        f->write_err = 1;
        return -1;
    }
    return (int)wr;
}

static int hf_rewind(void *ctx)
{
    struct host_file *f = (struct host_file *)ctx;
    return (SetFilePointer(f->h, 0, 0, FILE_BEGIN) == 0xffffffffu) ? -1 : 0;
}

static uint16_t u_be16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
static uint32_t u_be32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static void put_be16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put_be32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static void put_le16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put_le32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

static int run_units(void)
{
    int fails = 0, total = 0;
#define UCHK(cond) do { total++; if (!(cond)) { fails++; out_str("UFAIL line "); out_int(__LINE__); out_str("\n"); } } while (0)
    uint32_t x0, y0, cw, ch;
    UCHK(ar_compute_crop(1, 7952, 5304, 1, &x0, &y0, &cw, &ch) == 0 && cw == 7072 && ch == 5304);
    UCHK(ar_compute_crop(2, 7952, 5304, 1, &x0, &y0, &cw, &ch) == 0 && cw == 5296 && ch == 5296);
    UCHK(ar_compute_crop(3, 7952, 5304, 1, &x0, &y0, &cw, &ch) == 0 && cw == 7952 && ch >= 2928 && ch <= 2944);
    UCHK(ar_compute_crop(3, 7952, 5304, 6, &x0, &y0, &cw, &ch) == 0 && ch >= 5272 && ch <= 5304 && cw < 2000);
    UCHK(ar_compute_crop(3, 7952, 5304, 8, &x0, &y0, &cw, &ch) == 0 && ch >= 5272 && ch <= 5304 && cw < 2000);
    UCHK(ar_compute_crop(0, 7952, 5304, 1, &x0, &y0, &cw, &ch) != 0);

    {
        uint8_t b[512];
        int i;
        for (i = 0; i < 512; i++) b[i] = 0;
        b[0]='E'; b[1]='x'; b[2]='i'; b[3]='f'; b[4]=0; b[5]=0;
        b[6]='M'; b[7]='M'; put_be16(b + 8, 42u); put_be32(b + 10, 8u);
        put_be16(b + 14, 4u);
        put_be16(b + 16, 0x0100u); put_be16(b + 18, 4u); put_be32(b + 20, 1u); put_be32(b + 24, 7952u);
        put_be16(b + 28, 0x0101u); put_be16(b + 30, 4u); put_be32(b + 32, 1u); put_be32(b + 36, 5304u);
        put_be16(b + 40, 0x0112u); put_be16(b + 42, 3u); put_be32(b + 44, 1u); put_be16(b + 48, 6u);
        put_be16(b + 52, 0x8769u); put_be16(b + 54, 4u); put_be32(b + 56, 1u); put_be32(b + 60, 66u);
        put_be32(b + 64, 0u);
        put_be16(b + 72, 2u);
        put_be16(b + 74, 0xA002u); put_be16(b + 76, 4u); put_be32(b + 78, 1u); put_be32(b + 82, 7952u);
        put_be16(b + 86, 0xA003u); put_be16(b + 88, 4u); put_be32(b + 90, 1u); put_be32(b + 94, 5304u);
        put_be32(b + 98, 0u);
        UCHK(ar_exif_orientation(b, 112u) == 6);
        UCHK(ar_patch_exif_dimensions(b, 112u, 7072u, 5304u) == 4);
        UCHK(u_be32(b + 24) == 7072u);
        UCHK(u_be32(b + 36) == 5304u);
        UCHK(u_be16(b + 48) == 6u);
        UCHK(u_be32(b + 82) == 7072u);
        UCHK(u_be32(b + 94) == 5304u);
    }

    {
        uint8_t b[128];
        int i;
        for (i = 0; i < 128; i++) b[i] = 0;
        b[0]='E'; b[1]='x'; b[2]='i'; b[3]='f';
        b[6]='I'; b[7]='I'; put_le16(b + 8, 42u); put_le32(b + 10, 8u);
        /* TIFF starts at b+6. IFD0 TIFF offset 8 -> b+14 */
        put_le16(b + 14, 3u);
        /* e0: Orientation SHORT = 8 (value field at entry+8 = b+24) */
        put_le16(b + 16, 0x0112u); put_le16(b + 18, 3u); put_le32(b + 20, 1u); put_le16(b + 24, 8u);
        /* e1: ExifIFD LONG offset = 50 (TIFF offset) -> b+56 */
        put_le16(b + 28, 0x8769u); put_le16(b + 30, 4u); put_le32(b + 32, 1u); put_le32(b + 36, 50u);
        put_le32(b + 52, 0u); /* IFD0 next-IFD at b+52 */
        /* Exif IFD at b+56: count=2, A002 (SHORT) value at b+66, A003 at b+78 */
        put_le16(b + 56, 2u);
        put_le16(b + 58, 0xA002u); put_le16(b + 60, 3u); put_le32(b + 62, 1u); put_le16(b + 66, 7952u);
        put_le16(b + 70, 0xA003u); put_le16(b + 72, 3u); put_le32(b + 74, 1u); put_le16(b + 78, 5304u);
        UCHK(ar_exif_orientation(b, 90u) == 8);
        UCHK(ar_patch_exif_dimensions(b, 90u, 5296u, 5296u) == 2);
        UCHK(b[66] == (5296u & 0xffu) && b[67] == (5296u >> 8));
        UCHK(b[78] == (5296u & 0xffu) && b[79] == (5296u >> 8));
        UCHK(ar_exif_orientation(b, 90u) == 8);
    }

    out_str("UNIT_SUM checks="); out_int(total); out_str(" fails="); out_int(fails); out_str("\n");
    return fails ? 1 : 0;
}

static char *get_token(char **p)
{
    char *s = *p;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    if (!*s) { *p = s; return 0; }
    *p = s;
    while (**p && **p != ' ' && **p != '\t' && **p != '\r' && **p != '\n') (*p)++;
    if (**p) { **p = 0; (*p)++; }
    return s;
}

static int parse_int(const char *s)
{
    int v = 0, neg = 0;
    if (!s) return -1;
    if (*s == '-') { neg = 1; s++; }
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; }
    return neg ? -v : v;
}


static struct ar_crop_ws g_ws;
static struct host_file g_fin, g_fout;

static int run_batch(const char *manifest)
{
    static uint8_t mtext[32768];
    uint32_t got = 0u;
    int idx = 0;
    char *p;

    if (hf_open_rd(&g_fin, manifest) != 0) {
        out_str("MANIFEST_OPEN_FAIL\n");
        return 2;
    }
    while (got + 1u < (uint32_t)sizeof(mtext)) {
        int n = hf_read(&g_fin, mtext + got, (uint32_t)sizeof(mtext) - got - 1u);
        if (n <= 0) break;
        got += (uint32_t)n;
    }
    mtext[got] = 0;
    hf_close(&g_fin);

    p = (char *)mtext;
    while (*p) {
        char *line = p;
        char *tok_ratio, *tok_q, *in_path, *out_path;
        uint32_t cw = 0u, ch = 0u, x0_dbg = 0u, y0_dbg = 0u, cw_dbg = 0u, ch_dbg = 0u;
        int rc;
        while (*p && *p != '\n') p++;
        if (*p) { *p = 0; p++; }
        tok_ratio = get_token(&line);
        if (!tok_ratio) continue;
        tok_q = get_token(&line);
        in_path = get_token(&line);
        out_path = get_token(&line);
        if (!tok_q || !in_path || !out_path) continue;

        cw = 0u; ch = 0u;
        if (hf_open_rd(&g_fin, in_path) != 0) {
            out_str("RESULT "); out_int(idx); out_str(" -910 0 0 0 0\n");
            idx++;
            continue;
        }
        if (hf_open_wr(&g_fout, out_path) != 0) {
            hf_close(&g_fin);
            out_str("RESULT "); out_int(idx); out_str(" -911 0 0 0 0\n");
            idx++;
            continue;
        }
        /* Regression: simulate glue pre-probe leaving file pointer past SOI. */
        {
            uint32_t pw = 0u, ph = 0u, pex = 0u;
            int po = 1;
            (void)ar_probe_jpeg(hf_read, &g_fin, &g_ws, &pw, &ph, &po, &pex);
        }
        rc = ar_crop_jpeg_stream(parse_int(tok_ratio), parse_int(tok_q),
                                 hf_read, &g_fin, hf_rewind, &g_fin,
                                 hf_write, &g_fout, &g_ws, &cw, &ch);
        hf_close(&g_fin);
        hf_close(&g_fout);
        {
            uint32_t w0 = 0u, h0 = 0u, ex0 = 0u;
            int o0 = 1;
            if (hf_open_rd(&g_fin, in_path) == 0) {
                ar_probe_jpeg(hf_read, &g_fin, &g_ws, &w0, &h0, &o0, &ex0);
                hf_close(&g_fin);
            }
            if (ar_compute_crop(parse_int(tok_ratio), w0, h0, o0, &x0_dbg, &y0_dbg, &cw_dbg, &ch_dbg) != 0) {
                x0_dbg = 0u; y0_dbg = 0u;
            }
        }

        out_str("RESULT ");
        out_int(idx);
        out_str(" ");
        out_int(rc);
        out_str(" ");
        out_int((long)cw);
        out_str(" ");
        out_int((long)ch);
        out_str(" ");
        out_int((long)x0_dbg);
        out_str(" ");
        out_int((long)y0_dbg);
        out_str("\n");
        idx++;
    }
    out_str("BATCH_DONE count=");
    out_int(idx);
    out_str("\n");
    return 0;
}

int main(int argc, char **argv)
{
    if (argc >= 2 && argv[1][0] == 'u')
        return run_units();
    if (argc >= 3)
        return run_batch(argv[2]);
    out_str("USAGE: unit | batch <manifest>\n");
    return 2;
}

extern __attribute__((dllimport)) char *GetCommandLineA(void);

static char *g_cmdline_argv[8];
static int g_cmdline_argc;

static void split_cmdline(char *s)
{
    int in_q = 0;
    char *w = s;
    while (*s) {
        while (*s == ' ' || *s == '\t') s++;
        if (!*s) break;
        if (g_cmdline_argc < 8) g_cmdline_argv[g_cmdline_argc++] = w;
        while (*s) {
            if (*s == '"') { in_q = !in_q; s++; continue; }
            if (*s == ' ' && !in_q) { s++; break; }
            *w++ = *s++;
        }
        *w++ = 0;
    }
}

__attribute__((used)) void mainCRTStartup(void)
{
    split_cmdline(GetCommandLineA());
    ExitProcess((DWORD)(main(g_cmdline_argc, g_cmdline_argv) != 0));
}
