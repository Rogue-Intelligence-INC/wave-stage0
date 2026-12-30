/* Host side of the Wave frame operators (op 12..16). Scene setup runs
   here; flattening, binning, rasterization, AA and tile diff run on CUDA. */
#include "gpu.h"
#include "gpu_frame.h"
#include "gpu_frame_ptx.h"
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

typedef unsigned long long DP;
typedef long long i64;
typedef unsigned int u32;

int gf_reserve(GfBuf *b, size_t n) {
    if (n <= b->cap) return 0;
    size_t c = b->cap ? b->cap * 2 : 4096;
    if (c < n) c = n;
    unsigned char *p = realloc(b->p, c);
    if (!p) return -1;
    b->p = p; b->cap = c;
    return 0;
}
int gf_push(GfBuf *b, const void *s, size_t n) {
    if (gf_reserve(b, b->n + n)) return -1;
    if (n) memcpy(b->p + b->n, s, n);
    b->n += n;
    return 0;
}
static void w32(GfBuf *b, u32 v) { gf_push(b, &v, 4); }

static int (*pInit)(unsigned);
static int (*pDev)(int *, int);
static int (*pCtx)(void **, unsigned, int);
static int (*pCur)(void **);
static int (*pLoad)(void **, const void *);
static int (*pFn)(void **, void *, const char *);
static int (*pAlloc)(DP *, size_t);
static int (*pFree)(DP);
static int (*pUp)(DP, const void *, size_t);
static int (*pDown)(void *, DP, size_t);
static int (*pDD)(DP, DP, size_t);
static int (*pSet)(DP, unsigned char, size_t);
static int (*pGo)(void *, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, void *, void **, void **);
static int (*pSync)(void);

enum { K_FLAT, K_STRIP, K_VBIN, K_FINE, K_AA, K_DIRTY, K_VERT, K_SETUP, K_WBIN, K_RAST, K_SSAO, K_BRIGHT, K_BLOOM, K_PARTS, K_FDOWN, K_FPASS, K_FUP, K_SCAN, K_COMPACT, K_N };
static const char *kn[K_N] = {"v_flatten", "v_strips", "v_bin", "v_fine", "aa_tile", "dirty_tile", "w_vert", "w_setup", "w_bin", "w_raster", "w_ssao", "w_bright", "w_bloom", "w_parts", "f_down", "f_pass", "f_up", "scan_excl", "compact_dirty"};
static char g_name[96];
static void *kf[K_N];
static int g_init, g_err;

static int init(void) {
    if (g_init) return g_init > 0 ? 0 : -1;
    g_init = -1;
    HMODULE m = LoadLibraryA("nvcuda.dll");
    if (!m) return -1;
#define L(v, s) if (!(*(FARPROC *)&v = GetProcAddress(m, s))) return -1
    L(pInit, "cuInit"); L(pDev, "cuDeviceGet"); L(pCtx, "cuCtxCreate_v2"); L(pCur, "cuCtxGetCurrent");
    L(pLoad, "cuModuleLoadData"); L(pFn, "cuModuleGetFunction"); L(pAlloc, "cuMemAlloc_v2"); L(pFree, "cuMemFree_v2");
    L(pUp, "cuMemcpyHtoD_v2"); L(pDown, "cuMemcpyDtoH_v2"); L(pDD, "cuMemcpyDtoD_v2"); L(pSet, "cuMemsetD8_v2");
    L(pGo, "cuLaunchKernel"); L(pSync, "cuCtxSynchronize");
    void *ctx = 0, *mod = 0; int dev = 0;
    if (pInit(0)) return -1;
    pCur(&ctx);
    if (!ctx && (pDev(&dev, 0) || pCtx(&ctx, 0, dev))) return -1;
    int r = pLoad(&mod, gf_ptx);
    if (r) { fprintf(stderr, "gpu_frame: module load failed %d\n", r); return -1; }
    for (int i = 0; i < K_N; i++) if (pFn(&kf[i], mod, kn[i])) return -1;
    int (*pName)(char *, int, int) = (int (*)(char *, int, int))(void *)GetProcAddress(m, "cuDeviceGetName");
    if (pName) pName(g_name, sizeof g_name - 1, dev);
    g_init = 1;
    return 0;
}
#define CK(x) do { int r_ = (x); if (r_) { if (!g_err) fprintf(stderr, "gpu_frame: cuda error %d line %d\n", r_, __LINE__); g_err = 1; } } while (0)

typedef struct { DP d; size_t cap; } DB;
static DP db(DB *b, size_t n) {
    if (n < 16) n = 16;
    if (b->cap < n) {
        if (b->d) pFree(b->d);
        b->d = 0; b->cap = 0;
        size_t c = n + n / 2;
        CK(pAlloc(&b->d, c));
        if (!g_err) b->cap = c;
    }
    return b->d;
}
static DP up(DB *b, const void *s, size_t n) { DP d = db(b, n); if (n) CK(pUp(d, s, n)); return d; }
static DP zero(DB *b, size_t n) { DP d = db(b, n); if (n) CK(pSet(d, 0, n)); return d; }
static void dfree(DB *b) { if (b->d) pFree(b->d); b->d = 0; b->cap = 0; }
static void go1(int k, int n, void **a) { if (n > 0 && !g_err) CK(pGo(kf[k], (n + 127) / 128, 1, 1, 128, 1, 1, 0, 0, a, 0)); }
static void go2(int k, int w, int h, void **a) { if (w > 0 && h > 0 && !g_err) CK(pGo(kf[k], (w + 15) / 16, (h + 15) / 16, 1, 16, 16, 1, 0, 0, a, 0)); }

static void got(int k, int w, int h, int T, void **a) { if (w > 0 && h > 0 && !g_err) CK(pGo(kf[k], (w + T - 1) / T, (h + T - 1) / T, 1, T, T, 1, 0, 0, a, 0)); }
/* Fate-supplied tile edge; 0 keeps the default. */
static int tile_of(int v) { return v == 8 || v == 16 || v == 32 ? v : 16; }
static DB s0, s1, s2, s3, s4, s5, s6, s7, s8, s9, s10, s11, s12;

/* ---- object cache ---- */
typedef struct { u32 id, kind; unsigned char *p; size_t n, vat; int bb[4]; } Obj;
static Obj *objs; static int nobj, cobj;
/* Every cached object also lives in one growable VRAM arena; meshes are
   transformed straight out of it. */
static DB arena; static size_t aused;
static void arena_put(Obj *o) {
    size_t n = (o->n + 15) & ~(size_t)15;
    if (aused + n > arena.cap) {
        DB nb = {0};
        db(&nb, (aused + n) * 2);
        if (aused) CK(pDD(nb.d, arena.d, aused));
        dfree(&arena); arena = nb;
    }
    o->vat = aused; aused += n;
    if (o->n) CK(pUp(arena.d + o->vat, o->p, o->n));
}
static Obj *find(u32 id) { for (int i = 0; i < nobj; i++) if (objs[i].id == id) return &objs[i]; return 0; }

/* ---- resident surfaces ---- */
typedef struct { u32 id; int w, h, lay, valid; DB fb, prev; u32 *host, *base; int st[3]; double us; } Surf;
static Surf *surfs; static int nsurf, csurf;
static void sfree(Surf *s) { dfree(&s->fb); dfree(&s->prev); free(s->host); free(s->base); s->host = s->base = 0; s->valid = 0; }
static Surf *sfind(u32 id) { for (int i = 0; i < nsurf; i++) if (surfs[i].id == id) return &surfs[i]; return 0; }
static Surf *sget(u32 id, int w, int h) {
    if (w <= 0 || h <= 0 || (i64)w * h > 0x0FFFFFFF) return 0;
    Surf *s = sfind(id);
    if (!s) {
        if (nsurf == csurf) { csurf = csurf ? csurf * 2 : 8; surfs = realloc(surfs, csurf * sizeof(Surf)); }
        s = &surfs[nsurf++]; memset(s, 0, sizeof *s); s->id = id;
    }
    if (s->w != w || s->h != h || !s->host) {
        sfree(s);
        size_t n = (size_t)w * h * 4;
        s->w = w; s->h = h;
        s->host = calloc(1, n); s->base = calloc(1, n);
        if (!s->host || !s->base) { sfree(s); return 0; }
        zero(&s->fb, n); zero(&s->prev, n);
    }
    return g_err ? 0 : s;
}
void gf_reset(void) {
    for (int i = 0; i < nobj; i++) free(objs[i].p);
    for (int i = 0; i < nsurf; i++) sfree(&surfs[i]);
    nobj = nsurf = 0; aused = 0;
}
static double now_us(void) { LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c); return (double)c.QuadPart * 1e6 / (double)f.QuadPart; }

/* ---- pixel command stream ---- */
static void encode(GfBuf *o, const u32 *px, const unsigned char *keep, int w, int h, int flat) {
    int n = w * h, i = 0;
#define SK(j) (keep && !keep[j])
    while (i < n) {
        int j = i;
        if (SK(i)) { while (j < n && SK(j)) j++; w32(o, j - i); i = j; continue; }
        if (i >= w && !flat) {
            while (j < n && !SK(j) && px[j] == px[j - w]) j++;
            if (j - i >= 3) { w32(o, (3u << 28) | (j - i)); i = j; continue; }
        }
        j = i + 1;
        while (j < n && !SK(j) && px[j] == px[i]) j++;
        if (j - i >= 3) { w32(o, (1u << 28) | (j - i)); w32(o, px[i]); i = j; continue; }
        /* literal or 16-bit delta run */
        for (int pass = 0; pass < 2; pass++) {
            j = i;
            size_t at = o->n; w32(o, 0);
            while (j < n && !SK(j)) {
                if (j > i) {
                    if (j + 2 < n && !SK(j + 1) && !SK(j + 2) && px[j] == px[j + 1] && px[j] == px[j + 2]) break;
                    if (!flat && j >= w && j + 2 < n && !SK(j + 1) && !SK(j + 2) && px[j] == px[j - w] && px[j + 1] == px[j + 1 - w] && px[j + 2] == px[j + 2 - w]) break;
                }
                int fits = 0; unsigned short d = 0;
                /* The guest delta decoder tracks the previous emitted pixel
                   only; never encode a delta against a skipped predecessor. */
                if (j > 0 && !SK(j - 1) && (px[j] >> 24) == 255 && (px[j - 1] >> 24) == 255) {
                    int dr = (int)((px[j] >> 16) & 255) - (int)((px[j - 1] >> 16) & 255);
                    int dg = (int)((px[j] >> 8) & 255) - (int)((px[j - 1] >> 8) & 255);
                    int dbb = (int)(px[j] & 255) - (int)(px[j - 1] & 255);
                    if (dr >= -16 && dr < 16 && dg >= -32 && dg < 32 && dbb >= -16 && dbb < 16) { fits = 1; d = (unsigned short)(((dr + 16) << 11) | ((dg + 32) << 5) | (dbb + 16)); }
                }
                if (pass == 0) { if (!fits) break; gf_push(o, &d, 2); }
                else { if (fits && j > i) break; w32(o, px[j]); }
                j++;
            }
            if (j == i) { o->n = at; continue; }
            if (pass == 0 && ((j - i) & 1)) { unsigned short z = 0; gf_push(o, &z, 2); }
            u32 c = ((pass == 0 ? 4u : 2u) << 28) | (u32)(j - i);
            memcpy(o->p + at, &c, 4);
            i = j;
            break;
        }
    }
}
static int decode(const u32 *c, size_t nw, u32 *px, int w, int h) {
    size_t k = 0; int i = 0, n = w * h;
    while (k < nw && i < n) {
        u32 t = c[k] >> 28; int m = c[k] & 0x0FFFFFFF; k++;
        if (m > n - i) return -1;
        if (t == 0) { /* skip: retain the receiver's existing pixels */ }
        else if (t == 1) { if (k >= nw) return -1; for (int q = 0; q < m; q++) px[i + q] = c[k]; k++; }
        else if (t == 2) { if (k + m > nw) return -1; memcpy(px + i, c + k, (size_t)m * 4); k += m; }
        else if (t == 3) { if (i < w) return -1; for (int q = 0; q < m; q++) px[i + q] = px[i + q - w]; }
        else if (t == 4) {
            size_t words = ((size_t)m + 1) / 2;
            if (m > 0 && (i == 0 || k + words > nw)) return -1;
            u32 prev = i > 0 ? px[i - 1] : 0;
            const unsigned char *p = (const unsigned char *)(c + k);
            for (int q = 0; q < m; q++) {
                unsigned short d = (unsigned short)(p[q * 2] | (p[q * 2 + 1] << 8));
                int dr = (int)(d >> 11) - 16;
                int dg = (int)((d >> 5) & 63) - 32;
                int db = (int)(d & 31) - 16;
                prev += (u32)(dr * 65536 + dg * 256 + db);
                px[i + q] = prev;
            }
            k += words;
        }
        else return -1;
        i += m;
    }
    return 0;
}

static i64 mn(i64 a, i64 b) { return a < b ? a : b; }
static i64 mx(i64 a, i64 b) { return a > b ? a : b; }
static i64 cl(i64 v, i64 lo, i64 hi) { return v < lo ? lo : (v > hi ? hi : v); }
static i64 ab(i64 v) { return v < 0 ? -v : v; }
static i64 fl16(i64 v) { return v >= 0 ? v / 16 : -((15 - v) / 16); }
static i64 vsin(i64 t) {
    t %= 10000; if (t < 0) t += 10000;
    i64 sg = 1; if (t >= 5000) { t -= 5000; sg = -1; }
    i64 m = t * (5000 - t);
    return sg * (16 * m * 10000 / (125000000 - 4 * m));
}
static i64 vcos(i64 t) { return vsin(t + 2500); }

/* Wave 3: Device-side parallel exclusive scan of per-tile counts (zero host scan stall). */
static int scan_dev(int nt, DP cnt_d, DP off_d, int *out_total) {
    DP tot_d = db(&s12, 16);
    void *a[] = {&cnt_d, &off_d, &tot_d, &nt};
    if (!g_err) CK(pGo(kf[K_SCAN], 1, 1, 1, 256, 1, 1, 0, 0, a, 0));
    int s = 0;
    CK(pDown(&s, tot_d, 4));
    if (out_total) *out_total = s;
    return g_err ? -1 : 0;
}

static int scan(int nt, DB *cnt, DB *off, DB *list) {
    DP off_d = db(off, (size_t)nt * 4 + 4);
    int s = 0;
    if (scan_dev(nt, cnt->d, off_d, &s) != 0) return -1;
    if (s < 0 || s > 0x3FFFFFFF) return -1;
    db(list, (size_t)s * 4);
    return g_err ? -1 : 0;
}

/* ---- vector scene setup ---- */
typedef struct { GfBuf cv, map, pr; int ne, e0, ncv, nmap, npr; i64 bx0, by0, bx1, by1; u32 col; int al, keep, tol; int clip[4]; Surf *dst; } VB;
#define LIM (1 << 26)
typedef struct { i64 x, y, w, h, fx, fy, fw, fh; } Fr;
static void fr_set(Fr *f, i64 x, i64 y, i64 w, i64 h) {
    f->x = x; f->y = y; f->w = w; f->h = h;
    f->fx = fl16(x + 8); f->fy = fl16(y + 8); f->fw = fl16(w + 8); f->fh = fl16(h + 8);
}
static void vb_reset(VB *b) { b->e0 = b->ne; b->bx0 = b->by0 = (i64)1 << 40; b->bx1 = b->by1 = -((i64)1 << 40); }
static void vb_pt(VB *b, i64 x, i64 y, i64 m) { b->bx0 = mn(b->bx0, x - m); b->by0 = mn(b->by0, y - m); b->bx1 = mx(b->bx1, x + m); b->by1 = mx(b->by1, y + m); }
static void vb_curve(VB *b, int kind, int steps, i64 stroke, i64 x0, i64 y0, i64 ax, i64 ay, i64 bx, i64 by, i64 x1, i64 y1) {
    if (kind == 0) { steps = 1; ax = bx = x0; ay = by = y0; if (!stroke && y0 == y1) return; }
    if (stroke && stroke < 16) stroke = 16;
    /* Keep far off-screen geometry representable; the raster clips it. */
    x0 = cl(x0, -LIM, LIM); y0 = cl(y0, -LIM, LIM); ax = cl(ax, -LIM, LIM); ay = cl(ay, -LIM, LIM);
    bx = cl(bx, -LIM, LIM); by = cl(by, -LIM, LIM); x1 = cl(x1, -LIM, LIM); y1 = cl(y1, -LIM, LIM);
    if (kind && b->tol > 0) {
        /* Steps needed to stay within tol/64 px of the true curve. */
        double dx = (double)(x0 - 2 * ax + (kind == 1 ? x1 : bx)), dy = (double)(y0 - 2 * ay + (kind == 1 ? y1 : by));
        double dd = sqrt(dx * dx + dy * dy);
        if (kind == 2) { double ex = (double)(ax - 2 * bx + x1), ey = (double)(ay - 2 * by + y1), e2 = sqrt(ex * ex + ey * ey); if (e2 > dd) dd = e2; dd *= 3; }
        steps = (int)cl((i64)ceil(sqrt(dd * 16.0 / b->tol)), 2, 48);
    }
    i64 m = stroke + 32;
    vb_pt(b, x0, y0, m); vb_pt(b, ax, ay, m); vb_pt(b, bx, by, m); vb_pt(b, x1, y1, m);
    int c[16] = {(int)x0, (int)y0, (int)ax, (int)ay, (int)bx, (int)by, (int)x1, (int)y1, kind, steps, (int)stroke, b->ne, b->npr};
    gf_push(&b->cv, c, 64);
    for (int k = 1; k <= steps; k++) { w32(&b->map, b->ncv); w32(&b->map, k); }
    b->ncv++; b->nmap += steps; b->ne += steps * (stroke ? 4 : 1);
}
static void vb_prim(VB *b, int *p) {
    p[10] = (int)mx(p[10], b->clip[0]); p[11] = (int)mx(p[11], b->clip[1]);
    p[12] = (int)mn(p[12], b->clip[2]); p[13] = (int)mn(p[13], b->clip[3]);
    if (p[12] <= p[10] || p[13] <= p[11]) { p[12] = p[10]; p[13] = p[11]; if (p[0]) return; }
    gf_push(&b->pr, p, 96); b->npr++;
}
static void vb_fill(VB *b) {
    if (b->ne > b->e0) {
        int p[24] = {0, (int)b->col, b->al, b->e0, b->ne - b->e0, 0, 0, 0, 0, 0, (int)fl16(b->bx0), (int)fl16(b->by0), (int)fl16(b->bx1) + 2, (int)fl16(b->by1) + 1, 0, b->keep};
        vb_prim(b, p);
    }
    vb_reset(b);
}
static int *vb_mk(int *p, VB *b, int kind, i64 x, i64 y, i64 w, i64 h, i64 r) {
    memset(p, 0, 96);
    x = cl(x, -LIM / 16, LIM / 16); y = cl(y, -LIM / 16, LIM / 16); w = mn(w, LIM / 16); h = mn(h, LIM / 16);
    p[0] = kind; p[1] = (int)b->col; p[2] = b->al; p[5] = (int)x; p[6] = (int)y; p[7] = (int)w; p[8] = (int)h; p[9] = (int)r;
    p[10] = (int)x; p[11] = (int)y; p[12] = (int)(x + w); p[13] = (int)(y + h);
    return p;
}
static void vb_box(VB *b, int kind, i64 x, i64 y, i64 w, i64 h, i64 r, u32 c2) {
    if (w <= 0 || h <= 0) return;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    int p[24]; vb_mk(p, b, kind, x, y, w, h, r); p[14] = (int)c2;
    vb_prim(b, p);
}
/* Texture draw, or composition of another resident surface. */
static int vb_tex(VB *b, const int *q, i64 x, i64 y, i64 w, i64 h, i64 r) {
    DP d; int tw, th, fl = q[11];
    if (fl & 1) {
        Surf *s = sfind(q[10]);
        if (!s || !s->host || s == b->dst) return -1;
        d = s->fb.d; tw = s->w; th = s->h;
    } else {
        Obj *o = find(q[10]);
        if (!o || o->kind != 4) return -1;
        d = arena.d + o->vat + 8; tw = ((int *)o->p)[0]; th = ((int *)o->p)[1];
    }
    if (w <= 0 || h <= 0) return 0;
    int p[24]; vb_mk(p, b, 3, x, y, w, h, r);
    p[16] = (int)(u32)d; p[17] = (int)(u32)(d >> 32); p[18] = tw; p[19] = th; p[20] = fl;
    vb_prim(b, p);
    return 0;
}
static int steps_of(i64 sx, i64 sy) { return (int)cl(mx(ab(sx) / 16, ab(sy) / 16) / 6, 3, 24); }
static int s16(const unsigned char *p) { return (short)(p[0] | (p[1] << 8)); }
static void vb_path(VB *b, const Obj *o, i64 ox, i64 oy, i64 sx, i64 sy) {
    static const int argc[6] = {0, 2, 2, 4, 6, 0};
    size_t i = 0; i64 cx = 0, cy = 0, mx0 = 0, my0 = 0; int st = steps_of(sx, sy);
    while (i + 2 <= o->n) {
        int op = s16(o->p + i);
        if (op < 1 || op > 5) break;
        i += 2;
        if (i + argc[op] * 2 > o->n) break;
        i64 v[6] = {0};
        for (int k = 0; k < argc[op]; k++) v[k] = (k & 1) ? oy + s16(o->p + i + k * 2) * sy / 10000 : ox + s16(o->p + i + k * 2) * sx / 10000;
        i += argc[op] * 2;
        if (op == 1) { cx = mx0 = v[0]; cy = my0 = v[1]; }
        else if (op == 2) { vb_curve(b, 0, 1, 0, cx, cy, 0, 0, 0, 0, v[0], v[1]); cx = v[0]; cy = v[1]; }
        else if (op == 3) { vb_curve(b, 1, st, 0, cx, cy, v[0], v[1], v[0], v[1], v[2], v[3]); cx = v[2]; cy = v[3]; }
        else if (op == 4) { vb_curve(b, 2, st, 0, cx, cy, v[0], v[1], v[2], v[3], v[4], v[5]); cx = v[4]; cy = v[5]; }
        else { vb_curve(b, 0, 1, 0, cx, cy, 0, 0, 0, 0, mx0, my0); cx = mx0; cy = my0; }
    }
}
/* One glyph instance from a resident outline, with the same origin and
   hairline rule as fv_mask. */
static void vb_glyph1(VB *b, const Obj *o, i64 em, i64 wt, i64 ox, i64 oy, u32 col, int al) {
    b->col = col; b->al = al; b->keep = 1;
    vb_reset(b);
    vb_path(b, o, ox * 16, oy * 16, em * 16, em * 16);
    if (wt > 0) vb_path(b, o, ox * 16 + wt * 12, oy * 16, em * 16, em * 16);
    vb_fill(b);
    b->keep = 0;
}
static void vb_glyph(VB *b, const Obj *o, i64 x, i64 base, i64 em, int fx, i64 wt, u32 col, u32 fxc, int al) {
    if (!o->n || em <= 0) return;
    i64 x0 = fl16(o->bb[0] * em * 16 / 10000) - 1, y0 = fl16(o->bb[1] * em * 16 / 10000) - 1;
    i64 w = fl16(o->bb[2] * em * 16 / 10000) - x0 + 2 + wt, h = fl16(o->bb[3] * em * 16 / 10000) - y0 + 2;
    if (w <= 0 || h <= 0 || w * h > 262144) return;
    i64 d = cl(em / 16, 1, 8);
    int sv[4]; memcpy(sv, b->clip, 16);
#define G(dx, dy, c, a) do { i64 gx_ = x + x0 + (dx), gy_ = base + y0 + (dy); \
    b->clip[0] = (int)mx(sv[0], gx_); b->clip[1] = (int)mx(sv[1], gy_); b->clip[2] = (int)mn(sv[2], gx_ + w); b->clip[3] = (int)mn(sv[3], gy_ + h); \
    if (b->clip[2] > b->clip[0] && b->clip[3] > b->clip[1]) vb_glyph1(b, o, em, wt, x + (dx), base + (dy), c, a); } while (0)
    if (fx & 1) { G(d, d, fxc, 90); G(d + 1, d, fxc, 40); G(d, d + 1, fxc, 40); }
    if (fx & 10) { int a = (fx & 8) ? 70 : 255; G(-d, 0, fxc, a); G(d, 0, fxc, a); G(0, -d, fxc, a); G(0, d, fxc, a); }
    if (fx & 32) G(0, d, fxc, 56);
    G(0, 0, col, al);
#undef G
    memcpy(b->clip, sv, 16);
}
static i64 fpx(i64 v, i64 em) { return (v * em + 5000) / 10000; }
static int vb_text(VB *b, const int *q, i64 x, i64 y, i64 em, i64 aln) {
    const int *g = q + 2;
    Obj *o = find(q[10]);
    if (!o) return -1;
    u32 col = q[1], fxc = g[6] ? (u32)g[6] : 0xFF000000u;
    int fx = g[4] & 255, al = b->al;
    i64 base = y + (em * 90 + 50) / 100;
    if (o->kind == 1) { vb_glyph(b, o, x, base, em, fx, g[5], col, fxc, al); return 0; }
    if (o->kind != 5) return -1;
    const int *r = (const int *)o->p;
    x -= fpx(r[0], em) * aln / 2;
    for (int i = 0; i < r[1]; i++) {
        Obj *gl = find(r[2 + i * 2]);
        if (!gl || gl->kind != 1) return -1;
        vb_glyph(b, gl, x + fpx(r[3 + i * 2], em), base, em, fx, g[5], col, fxc, al);
    }
    return 0;
}
#define NX(k) (f.x + (i64)g[k] * f.w / 10000)
#define NY(k) (f.y + (i64)g[k] * f.h / 10000)
static int vb_scene(VB *b, const int *nd, int n, Fr f, int depth) {
    if (depth > 16) return -1;
    GfBuf stk = {0};
    i64 cx = 0, cy = 0, sx = 0, sy = 0; int fill = 0, rc = 0;
    for (int i = 0; i < n && !rc; i++) {
        const int *q = nd + i * 12, *g = q + 2;
        int op = q[0];
        i64 px = f.fx + g[0] * f.fw / 10000, py = f.fy + g[1] * f.fh / 10000, sh = mn(f.fw, f.fh);
        i64 pw = f.fx + ((i64)g[0] + g[2]) * f.fw / 10000 - px, ph = f.fy + ((i64)g[1] + g[3]) * f.fh / 10000 - py, pr = 0;
        if (op < 6 || op > 10) { b->col = q[1]; b->al = 255 - (int)cl(g[7], 0, 255); }
        i64 stroke = fill > 0 ? 0 : 16;
        switch (op) {
        case 1: vb_box(b, 1, px, py, pw, ph, 0, 0); break;
        case 2: vb_box(b, 1, px, py, pw, ph, g[4] * mn(pw, ph) / 10000, 0); break;
        case 17: vb_box(b, 2, px, py, pw, ph, g[4] * mn(pw, ph) / 10000, q[10]); break;
        case 3: pr = g[2] * sh / 10000; if (pr > 0) vb_box(b, 1, px - pr, py - pr, pr * 2, pr * 2, pr, 0); break;
        case 4: {
            pr = g[2] * sh / 10000;
            i64 th = mx(1, g[5] * sh / 10000 * 16), a0 = g[3];
            i64 lx = px * 16 + pr * 16 * vcos(a0) / 10000, ly = py * 16 + pr * 16 * vsin(a0) / 10000;
            for (int k = 1; k <= 32; k++) {
                i64 an = a0 + (i64)g[4] * k / 32;
                i64 qx = px * 16 + pr * 16 * vcos(an) / 10000, qy = py * 16 + pr * 16 * vsin(an) / 10000;
                vb_curve(b, 0, 1, th, lx, ly, 0, 0, 0, 0, qx, qy); lx = qx; ly = qy;
            }
            vb_fill(b); break; }
        case 5: vb_curve(b, 0, 1, mx(1, g[4] * sh / 10000 * 16), NX(0), NY(1), 0, 0, 0, 0, NX(2), NY(3)); vb_fill(b); break;
        case 6:
            b->col = q[1]; b->al = 255 - (int)cl(g[7], 0, 255); fill = 0;
            for (int k = i; k < n; k++) if (nd[k * 12] == 10) { fill = nd[k * 12 + 8]; break; }
            cx = sx = NX(0); cy = sy = NY(1); break;
        case 7: vb_curve(b, 0, 1, stroke, cx, cy, 0, 0, 0, 0, NX(0), NY(1)); cx = NX(0); cy = NY(1); break;
        case 8: vb_curve(b, 1, steps_of(f.w, f.h), stroke, cx, cy, NX(0), NY(1), NX(0), NY(1), NX(2), NY(3)); cx = NX(2); cy = NY(3); break;
        case 9: vb_curve(b, 2, steps_of(f.w, f.h), stroke, cx, cy, NX(0), NY(1), NX(2), NY(3), NX(4), NY(5)); cx = NX(4); cy = NY(5); break;
        case 10: vb_curve(b, 0, 1, stroke, cx, cy, 0, 0, 0, 0, sx, sy); if (fill != 2) vb_fill(b); cx = sx; cy = sy; break;
        case 11: rc = vb_text(b, q, px, py, cl(g[2] * f.fh / 10000, 8, 400), g[3]); break;
        case 12: rc = vb_tex(b, q, px, py, pw, ph, g[4] * mn(pw, ph) / 10000); break;
        /* Absolute-pixel nodes of a recorded frame. */
        case 18: b->clip[0] = (int)cl(g[0], 0, b->dst->w); b->clip[1] = (int)cl(g[1], 0, b->dst->h); b->clip[2] = (int)cl(g[2], 0, b->dst->w); b->clip[3] = (int)cl(g[3], 0, b->dst->h); break;
        case 19: {
            if (g[2] <= 0 || g[3] <= 0) break;
            int p[24]; vb_mk(p, b, g[5] == 2 ? 4 : g[5] == 3 ? 5 : 1, g[0], g[1], g[2], g[3], g[4]);
            p[15] = g[5] == 1; p[16] = g[6]; p[17] = q[10];
            vb_prim(b, p); break; }
        case 20: rc = vb_tex(b, q, g[0], g[1], g[2], g[3], g[4]); break;
        case 21: { int p[24]; vb_mk(p, b, 6, g[0], g[1], g[2], g[3], g[4]); p[16] = g[5]; gf_push(&b->pr, p, 96); b->npr++; break; }
        case 22: rc = vb_text(b, q, g[0], g[1], g[2], g[3]); break;
        case 24: break;
        case 23: fr_set(&f, (i64)g[0] * 16, (i64)g[1] * 16, (i64)g[2] * 16, (i64)g[3] * 16); break;
        case 13: gf_push(&stk, &f, sizeof f); fr_set(&f, NX(0), NY(1), g[2] * f.w / 10000, g[3] * f.h / 10000); break;
        case 14: if (stk.n) { stk.n -= sizeof f; memcpy(&f, stk.p + stk.n, sizeof f); } break;
        case 15: {
            Obj *o = find(q[10]);
            if (!o || o->kind != 1) { rc = -1; break; }
            vb_reset(b); vb_path(b, o, NX(0), NY(1), g[2] * f.w / 10000, g[3] * f.h / 10000); vb_fill(b); break; }
        case 16: {
            Obj *o = find(q[10]); Fr c;
            if (!o || o->kind != 2) { rc = -1; break; }
            fr_set(&c, NX(0), NY(1), g[2] * f.w / 10000, g[3] * f.h / 10000);
            rc = vb_scene(b, (const int *)o->p, (int)(o->n / 48), c, depth + 1);
            vb_reset(b); break; }
        default: rc = -1;
        }
    }
    free(stk.p);
    return rc;
}

static void head(GfBuf *o, int status, Surf *s, int tiles) {
    u32 h[8] = {status};
    if (s) { h[1] = s->w; h[2] = s->h; h[3] = tiles; h[4] = s->st[0]; h[5] = (u32)s->us; h[6] = s->st[1]; h[7] = s->st[2]; }
    gf_push(o, h, 32);
}

static int op_put(const u32 *in, size_t nw, GfBuf *o) {
    size_t k = 0;
    while (k + 4 <= nw) {
        u32 id = in[k], kind = in[k + 1], n = in[k + 2];
        size_t words = ((size_t)n + 3) / 4;
        k += 4;
        if (words > nw - k) return -1;
        Obj *ob = find(id);
        if (ob) { free(ob->p); *ob = objs[--nobj]; }
        if (kind) {
            if (kind == 3) {
                if (n < 8) return -1;
                const int *m = (const int *)in + k;
                if (m[0] < 0 || m[1] < 0 || 8 + (i64)m[0] * 32 + (i64)m[1] * 4 != n) return -1;
                for (int i = 0; i < m[1]; i++) { int x = m[2 + m[0] * 8 + i]; if (x < 0 || x >= m[0]) return -1; }
            }
            const int *m4 = (const int *)in + k;
            if (kind == 4 && (n < 8 || m4[0] <= 0 || m4[1] <= 0 || 8 + (i64)m4[0] * m4[1] * 4 != n)) return -1;
            if (kind == 5 && (n < 8 || m4[1] < 0 || 8 + (i64)m4[1] * 8 != n)) return -1;
            if (nobj == cobj) { cobj = cobj ? cobj * 2 : 64; objs = realloc(objs, cobj * sizeof(Obj)); }
            ob = &objs[nobj++];
            ob->id = id; ob->kind = kind; ob->n = n; ob->p = malloc(n + 4);
            memcpy(ob->p, in + k, n);
            if (kind == 1) {
                static const int argc[6] = {0, 2, 2, 4, 6, 0};
                ob->bb[0] = ob->bb[1] = 40000; ob->bb[2] = ob->bb[3] = -40000;
                for (size_t i = 0; i + 2 <= n;) {
                    int op = s16(ob->p + i);
                    if (op < 1 || op > 5 || i + 2 + argc[op] * 2 > n) break;
                    i += 2;
                    for (int c = 0; c < argc[op]; c += 2, i += 4) {
                        int x = s16(ob->p + i), y = s16(ob->p + i + 2);
                        ob->bb[0] = (int)mn(ob->bb[0], x); ob->bb[1] = (int)mn(ob->bb[1], y);
                        ob->bb[2] = (int)mx(ob->bb[2], x); ob->bb[3] = (int)mx(ob->bb[3], y);
                    }
                }
            }
            arena_put(ob);
        }
        k += words;
    }
    if (g_err) return -1;
    if (!nw) {
        /* Capability announcement: operator mask and device name. */
        u32 h[8] = {0, 0, 0, 0, GPU_CAP_ALL};
        const char *nm = g_name;
        if (!strncmp(nm, "NVIDIA ", 7)) nm += 7;
        if (!strncmp(nm, "GeForce ", 8)) nm += 8;
        strncpy((char *)(h + 5), nm, 12);
        gf_push(o, h, 32);
        return 0;
    }
    head(o, 0, 0, 0);
    return 0;
}

static DB fA, fB;
static void frost(Surf *s, const int *p) {
    int x = p[5], y = p[6], w = p[7], h = p[8], r = p[9];
    int x0 = (int)cl(x, 0, s->w), y0 = (int)cl(y, 0, s->h), x1 = (int)cl(x + w, 0, s->w), y1 = (int)cl(y + h, 0, s->h);
    int gw = (x1 - x0 + 7) / 8, gh = (y1 - y0 + 7) / 8;
    if (gw < 2 || gh < 2) return;
    DP A = db(&fA, (size_t)gw * gh * 4), B = db(&fB, (size_t)gw * gh * 4);
    void *a[] = {&s->fb.d, &s->w, &s->h, &A, &x0, &y0, &gw, &gh}; go1(K_FDOWN, gw * gh, a);
    for (int k = 0; k < p[16] * 2; k++) {
        int v = k & 1; DP src = v ? B : A, dst = v ? A : B;
        void *c[] = {&src, &dst, &gw, &gh, &v}; go1(K_FPASS, gw * gh, c);
    }
    void *u[] = {&A, &s->fb.d, &s->w, &x, &y, &w, &h, &r, &x0, &y0, &x1, &y1, &gw}; go2(K_FUP, x1 - x0, y1 - y0, u);
}
static int op_vec(const int *in, size_t nw, GfBuf *o) {
    if (nw < 16 || in[11] < 0 || 16 + (size_t)in[11] * 12 > nw) return -1;
    Surf *s = sget(in[0], in[1], in[2]);
    if (!s) return -1;
    int w = s->w, h = s->h, mode = in[12], T = tile_of(in[13]);
    size_t bytes = (size_t)w * h * 4, used = 16 + (size_t)in[11] * 12;
    VB b; memset(&b, 0, sizeof b); vb_reset(&b);
    b.dst = s; b.tol = in[14]; b.clip[2] = w; b.clip[3] = h;
    Fr f; fr_set(&f, (i64)in[7] * 16, (i64)in[8] * 16, (i64)in[9] * 16, (i64)in[10] * 16);
    int rc = vb_scene(&b, in + 16, in[11], f, 0);
    if (!rc && mode == 1) {
        memset(s->base, 0, bytes);
        rc = decode((const u32 *)in + used, nw - used, s->base, w, h);
        if (!rc) CK(pUp(s->fb.d, s->base, bytes));
    } else if (!rc && mode == 0) CK(pSet(s->fb.d, 0, bytes));
    else if (!rc && mode == 3) {
        /* Patch guest-produced pixels into the resident surface. */
        CK(pDown(s->host, s->fb.d, bytes));
        rc = decode((const u32 *)in + used, nw - used, s->host, w, h);
        if (!rc) CK(pUp(s->fb.d, s->host, bytes));
    }
    if (!rc) {
        if (mode >= 2) s->lay = 0; else { s->lay = mode != 1; s->valid = 0; }
        int tw = (w + T - 1) / T, th = (h + T - 1) / T, nt = tw * th;
        int c0 = (int)cl(in[3], 0, w), c1 = (int)cl(in[4], 0, h), c2 = (int)cl(in[5], 0, w), c3 = (int)cl(in[6], 0, h);
        DP cv = up(&s0, b.cv.p, b.cv.n), mp = up(&s1, b.map.p, b.map.n), all = up(&s2, b.pr.p, b.pr.n);
        DP ed = db(&s3, (size_t)b.ne * 32), strip = zero(&s4, nt * 4), stat = zero(&s5, 8), stat2 = stat + 4;
        DP cnt = db(&s6, nt * 4), off = 0, list = 0;
        void *a1[] = {&cv, &mp, &b.nmap, &ed}; go1(K_FLAT, b.nmap, a1);
        void *a2[] = {&ed, &b.ne, &strip, &tw, &th, &stat, &T}; go1(K_STRIP, b.ne, a2);
        const int *P = (const int *)b.pr.p;
        for (int i = 0; i < b.npr && !rc;) {
            if (P[i * 24] == 6) { frost(s, P + i * 24); i++; continue; }
            int j = i;
            while (j < b.npr && P[j * 24] != 6) j++;
            DP pr = all + (DP)i * 96; int np = j - i, pass = 0;
            void *a3[] = {&pr, &np, &tw, &th, &cnt, &off, &list, &stat2, &pass, &T};
            go1(K_VBIN, nt, a3);
            rc = scan(nt, &s6, &s7, &s8);
            off = s7.d; list = s8.d; pass = 1;
            if (rc) break;
            go1(K_VBIN, nt, a3);
            void *a4[] = {&pr, &ed, &cnt, &off, &list, &s->fb.d, &w, &h, &tw, &c0, &c1, &c2, &c3, &s->lay};
            got(K_FINE, w, h, T, a4);
            i = j;
        }
        int st[2] = {0}; CK(pDown(st, stat, 8));
        s->st[0] = b.npr; s->st[1] = st[1]; s->st[2] = st[0];
    }
    free(b.cv.p); free(b.map.p); free(b.pr.p);
    if (rc || g_err) return -1;
    head(o, 0, s, 0);
    return 0;
}

static int wpass(int *H, DP dH, DP dD, DP dL, DP dV, DP dO, DP dI, int nv, int ntri, int pass, DP Z, DP C, DP S) {
    int w = pass ? H[13] : H[0], h = pass ? H[13] : H[1], TS = tile_of(H[21]), tw = (w + TS - 1) / TS, th = (h + TS - 1) / TS, nt = tw * th, bp = 0, wire = !pass && H[4];
    DP T = zero(&s5, (size_t)nv * 48), R = db(&s6, (size_t)ntri * 320), stat = zero(&s7, 4), cnt = db(&s8, nt * 4), off = 0, list = 0;
    void *a1[] = {&dH, &dD, &dL, &dV, &dO, &nv, &pass, &T}; go1(K_VERT, nv, a1);
    void *a2[] = {&dD, &T, &dI, &ntri, &w, &h, &pass, &R, &stat, &wire}; go1(K_SETUP, ntri, a2);
    void *a3[] = {&R, &ntri, &tw, &th, &cnt, &off, &list, &bp, &TS}; go1(K_WBIN, nt, a3);
    if (scan(nt, &s8, &s9, &s10)) return -1;
    off = s9.d; list = s10.d; bp = 1; go1(K_WBIN, nt, a3);
    void *a4[] = {&dH, &dD, &R, &cnt, &off, &list, &w, &h, &pass, &Z, &C, &S, &dV}; got(K_RAST, w, h, TS, a4);
    int n = 0; CK(pDown(&n, stat, 4));
    return g_err ? -1 : n;
}
static DB gZ, gS;
static int op_3d(const int *in, size_t nw, GfBuf *o) {
    if (nw < 64) return -1;
    int H[64]; memcpy(H, in, 256);
    int nl = H[15], nd = H[16], np = H[17];
    /* Fate strategy: H[22] shadow resolution, H[23] resolution scale /10000. */
    if (H[22] >= 4 && H[22] <= 8192) H[13] = H[22];
    if (H[23] > 0 && H[23] < 10000) { H[0] = (int)mx((i64)H[0] * H[23] / 10000, 8); H[1] = (int)mx((i64)H[1] * H[23] / 10000, 8); }
    if (H[4]) H[18] = 0;
    if (nl < 0 || nd < 0 || np < 0 || 64 + (size_t)nl * 8 + (size_t)nd * 32 + (size_t)np * 8 > nw) return -1;
    if (H[7] <= 0 || (H[18] && (H[13] < 4 || H[13] > 8192 || H[14] < 2))) return -1;
    Surf *s = sget(in[20], H[0], H[1]);
    if (!s) return -1;
    const int *L = in + 64, *P = L + nl * 8 + nd * 32;
    GfBuf D = {0}, O = {0}, I = {0};
    gf_push(&D, L + nl * 8, (size_t)nd * 128);
    int nv = 0, ntri = 0, culled = 0, rc = 0;
    for (int i = 0; i < nd; i++) {
        int *d = (int *)D.p + i * 32;
        Obj *ob = find(d[21]);
        if (!ob || ob->kind != 3) { rc = -1; break; }
        const int *m = (const int *)ob->p, *ix = m + 2 + m[0] * 8;
        d[21] = (int)(ob->vat / 4) + 2; d[22] = nv;
        if (d[27]) { Obj *tx = find(d[27]); if (!tx || tx->kind != 4) { rc = -1; break; } d[27] = (int)(tx->vat / 4); }
        else d[27] = -1;
        for (int k = 0; k < m[0]; k++) w32(&O, i);
        for (int k = 0; k + 2 < m[1]; k += 3) { w32(&I, nv + ix[k]); w32(&I, nv + ix[k + 1]); w32(&I, nv + ix[k + 2]); w32(&I, i); ntri++; }
        nv += m[0];
        if (!d[20]) culled++;
    }
    if (!rc) {
        int w = H[0], h = H[1];
        DP dH = up(&s0, H, 256), dD = up(&s1, D.p, D.n), dL = up(&s2, L, nl * 32), dV = db(&arena, 16), dO = up(&s4, O.p, O.n), dI = up(&s11, I.p, I.n);
        DP Z = db(&gZ, (size_t)w * h * 4), S = db(&gS, H[18] ? (size_t)H[13] * H[13] * 8 : 16);
        if (H[18]) {
            if (wpass(H, dH, dD, dL, dV, dO, dI, nv, ntri, 1, S, 0, 0) < 0) rc = -1;
            if (H[19] && wpass(H, dH, dD, dL, dV, dO, dI, nv, ntri, 2, S + (DP)H[13] * H[13] * 4, 0, 0) < 0) rc = -1;
        }
        int t = rc ? -1 : wpass(H, dH, dD, dL, dV, dO, dI, nv, ntri, 0, Z, s->fb.d, S);
        if (t < 0) rc = -1;
        if (!rc) {
            if (!H[4] && (H[2] >> 5) & 1) { void *a[] = {&Z, &s->fb.d, &w, &h}; go2(K_SSAO, w, h, a); }
            if (!H[4] && ((H[2] >> 7) & 1) && w / 4 >= 2 && h / 4 >= 2) {
                DP B = db(&s5, (size_t)(w / 4) * (h / 4) * 4);
                void *a[] = {&Z, &s->fb.d, &B, &w, &h}; go1(K_BRIGHT, (w / 4) * (h / 4), a);
                void *a2[] = {&B, &s->fb.d, &w, &h}; go2(K_BLOOM, w, h, a2);
            }
            if (np) { DP dP = up(&s5, P, np * 32); void *a[] = {&dH, &dP, &Z, &s->fb.d}; go2(K_PARTS, w, h, a); }
            s->lay = H[11] == 0; s->st[0] = t; s->st[1] = culled; s->st[2] = 0;
        }
    }
    free(D.p); free(O.p); free(I.p);
    if (rc || g_err) return -1;
    head(o, 0, s, 0);
    return 0;
}

static int op_aa(const int *in, size_t nw, GfBuf *o) {
    if (nw < 12) return -1;
    Surf *s;
    if (in[8] == 1) {
        s = sget(in[0], in[1], in[2]);
        if (!s) return -1;
        size_t bytes = (size_t)s->w * s->h * 4;
        memset(s->base, 0, bytes);
        if (decode((const u32 *)in + 12, nw - 12, s->base, s->w, s->h)) return -1;
        CK(pUp(s->fb.d, s->base, bytes)); CK(pUp(s->prev.d, s->base, bytes));
        s->valid = 1; s->lay = 0; s->st[0] = s->st[1] = s->st[2] = 0;
    } else if (!(s = sfind(in[0])) || !s->host) return -1;
    int x0 = (int)cl(in[3], 1, s->w), y0 = (int)cl(in[4], 1, s->h), x1 = (int)cl(in[5], 0, s->w), y1 = (int)cl(in[6], 0, s->h), k = (int)cl(in[7], 0, 256);
    int tier = in[9], T = tile_of(in[10]);
    /* Fate AA tier: 1 conservative, 2 standard, 3 stronger. */
    if (tier == 3) k = (int)mn(k * 5 / 4, 256);
    if (tier > 0 && !in[7]) k = 20 + (int)cl(tier, 1, 3) * 14;
    size_t bytes = (size_t)s->w * s->h * 4;
    DP src = db(&s0, bytes);
    CK(pDD(src, s->fb.d, bytes));
    void *a[] = {&src, &s->fb.d, &s->w, &s->h, &x0, &y0, &x1, &y1, &k, &s->lay, &tier};
    got(K_AA, x1 - x0, y1 - y0, T, a);
    if (g_err) return -1;
    head(o, 0, s, 0);
    return 0;
}

static size_t g_fetch_bytes_saved = 0;
static size_t g_fetch_sparse_calls = 0;

static int op_fetch(const int *in, size_t nw, GfBuf *o) {
    if (nw < 2) return -1;
    Surf *s = sfind(in[0]);
    if (!s || !s->host) return -1;
    int w = s->w, h = s->h, tw = (w + 15) / 16, th = (h + 15) / 16, nt = tw * th, dirty = nt;
    size_t bytes = (size_t)w * h * 4;
    int full = (in[1] & 1) != 0;
    int lay_mask = (in[1] & 2) != 0;

    /* Wave 3: GPU dirty-tile detection + device-side scan + sparse stream compaction */
    if (s->valid && !full) {
        DP F = db(&s0, (size_t)nt * 4);
        DP O = db(&s1, (size_t)nt * 4);
        void *a[] = {&s->fb.d, &s->prev.d, &w, &h, &F};
        go2(K_DIRTY, w, h, a);
        if (scan_dev(nt, F, O, &dirty) != 0) return -1;

        if (dirty == 0) {
            /* Zero dirty tiles: 0 bytes PCIe readback, 0 CPU pixel scan */
            g_fetch_bytes_saved += bytes;
            g_fetch_sparse_calls++;
            head(o, 0, s, 0);
            if (in[1] & 4) s->us = 0;
            return g_err ? -1 : 0;
        }

        if (dirty * 2 < nt) {
            /* Sparse incremental path: compact dirty tiles on GPU & pDown only dirty bytes */
            size_t pack_bytes = (size_t)dirty * 256 * 4;
            size_t id_bytes = (size_t)dirty * 4;
            DP Tbuf = db(&s2, pack_bytes);
            DP Ibuf = db(&s3, id_bytes);
            void *ca[] = {&s->fb.d, &s->prev.d, &F, &O, &w, &h, &tw, &Tbuf, &Ibuf};
            go2(K_COMPACT, w, h, ca);
            u32 *tiles = malloc(pack_bytes);
            int *tids = malloc(id_bytes);
            unsigned char *keep = calloc((size_t)w * h, 1);
            CK(pDown(tiles, Tbuf, pack_bytes));
            CK(pDown(tids, Ibuf, id_bytes));
            if (!g_err) {
                g_fetch_bytes_saved += (bytes > pack_bytes + id_bytes) ? (bytes - pack_bytes - id_bytes) : 0;
                g_fetch_sparse_calls++;
                for (int k = 0; k < dirty; k++) {
                    int t = tids[k];
                    int tx = (t % tw) * 16, ty = (t / tw) * 16;
                    const u32 *src_t = tiles + (size_t)k * 256;
                    for (int dy = 0; dy < 16 && ty + dy < h; dy++) {
                        size_t row = (size_t)(ty + dy) * (size_t)w + (size_t)tx;
                        const u32 *sr = src_t + dy * 16;
                        for (int dx = 0; dx < 16 && tx + dx < w; dx++) {
                            u32 px = sr[dx];
                            s->host[row + dx] = px;
                            if (px != s->base[row + dx]) {
                                s->base[row + dx] = px;
                                if (!(lay_mask && !(px >> 24))) keep[row + dx] = 1;
                            }
                        }
                    }
                }
                head(o, 0, s, dirty);
                if (in[1] & 4) s->us = 0;
                encode(o, s->host, keep, w, h, lay_mask);
            }
            free(tiles); free(tids); free(keep);
            return g_err ? -1 : 0;
        }
    }

    /* Dense/full path (>= 50% dirty or explicit full fetch): contiguous readback */
    unsigned char *keep = malloc((size_t)w * h);
    CK(pDown(s->host, s->fb.d, bytes));
    CK(pDD(s->prev.d, s->fb.d, bytes));
    s->valid = 1;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        size_t i = (size_t)y * w + x;
        keep[i] = (full || s->host[i] != s->base[i]) && !(lay_mask && !(s->host[i] >> 24));
    }
    memcpy(s->base, s->host, bytes);
    head(o, 0, s, dirty);
    if (in[1] & 4) s->us = 0;
    encode(o, s->host, keep, w, h, lay_mask);
    free(keep);
    return g_err ? -1 : 0;
}

int gf_exec(uint32_t op, const unsigned char *in, size_t n, GfBuf *out) {
    int rc = -1;
    size_t start = out->n;
    g_err = 0;
    if (init() == 0 && n % 4 == 0) {
        const int *w = (const int *)in;
        double t0 = now_us();
        switch (op) {
        case GPU_OP_SCENE_CACHE_PUT: rc = op_put((const u32 *)in, n / 4, out); break;
        case GPU_OP_VEC_TILE_RASTER: rc = op_vec(w, n / 4, out); break;
        case GPU_OP_WAVE3D_TILE_RASTER: rc = op_3d(w, n / 4, out); break;
        case GPU_OP_UNIFIED_POST_AA: rc = op_aa(w, n / 4, out); break;
        case GPU_OP_DIRTY_TILE_FETCH: rc = op_fetch(w, n / 4, out); break;
        }
        if (!rc && (op == GPU_OP_VEC_TILE_RASTER || op == GPU_OP_WAVE3D_TILE_RASTER || op == GPU_OP_UNIFIED_POST_AA)) {
            Surf *s = sfind(op == GPU_OP_WAVE3D_TILE_RASTER ? w[20] : w[0]);
            if (s) {
                pSync();
                double d = now_us() - t0;
                if (op == GPU_OP_UNIFIED_POST_AA && w[8] == 0 && w[11]) s->st[2] = (int)d;
            s->us = (op == GPU_OP_UNIFIED_POST_AA && w[8] == 0) || (op == GPU_OP_VEC_TILE_RASTER && w[12] >= 2) ? s->us + d : d;
                u32 u = (u32)s->us; memcpy(out->p + start + 20, &u, 4);
                u = (u32)s->st[2]; memcpy(out->p + start + 28, &u, 4);
            }
        }
    }
    if (rc) { out->n = start; head(out, 1, 0, 0); }
    return rc;
}
