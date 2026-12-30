/* Wave frame operators: pure compute Vector -> Pixel, Wave3D tile raster,
   unified post-AA and dirty-tile detection. Compiled with nvcc -ptx and
   loaded through the CUDA driver API by gpu_frame.c.
   Integer semantics follow val/vec_raster.wave, disp_pipe.wave, wave3d.wave. */
typedef long long i64;
typedef unsigned int u32;
#define DEV static __device__ __forceinline__

DEV i64 mn(i64 a, i64 b) { return a < b ? a : b; }
DEV i64 mx(i64 a, i64 b) { return a > b ? a : b; }
DEV i64 cl(i64 v, i64 lo, i64 hi) { return v < lo ? lo : (v > hi ? hi : v); }
DEV i64 ab(i64 v) { return v < 0 ? -v : v; }
DEV i64 isq(i64 n) {
    if (n <= 0) return 0;
    i64 r = (i64)sqrt((double)n);
    while (r * r > n) r--;
    while ((r + 1) * (r + 1) <= n) r++;
    return r;
}
DEV i64 fl16(i64 v) { return v >= 0 ? v / 16 : -((15 - v) / 16); }
DEV i64 lerp(i64 a, i64 b, i64 t) { return a + (b - a) * t / 10000; }
DEV i64 quad(i64 a, i64 q, i64 b, i64 t) { return lerp(lerp(a, q, t), lerp(q, b, t), t); }
DEV i64 cubic(i64 a, i64 p, i64 q, i64 b, i64 t) { return lerp(quad(a, p, q, t), quad(p, q, b, t), t); }
DEV u32 over(u32 d, u32 s, int a) {
    if (a <= 0) return d;
    if (a >= 255) return 0xFF000000u | (s & 0xFFFFFF);
    int ia = 255 - a;
    int r = (((s >> 16) & 255) * a + ((d >> 16) & 255) * ia + 128) / 256;
    int g = (((s >> 8) & 255) * a + ((d >> 8) & 255) * ia + 128) / 256;
    int b = ((s & 255) * a + (d & 255) * ia + 128) / 256;
    if (r > 255) r = 255; if (g > 255) g = 255; if (b > 255) b = 255;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}
/* Layer compositing over an unknown backdrop: keeps straight color + alpha. */
DEV u32 layer(u32 d, u32 s, int a) {
    if (a <= 0) return d;
    int da = d >> 24;
    if (a >= 255 || da == 0) return ((u32)(a > 255 ? 255 : a) << 24) | (s & 0xFFFFFF);
    if (da == 255) return over(d, s, a);
    int oa = a + da * (255 - a) / 255;
    if (oa > 255) oa = 255;
    int w = a * 255 / oa;
    return ((u32)oa << 24) | (over(d, s, w) & 0xFFFFFF);
}
DEV int inset(int h, int r, int j) {
    if (r <= 0) return 0;
    int d = -1;
    if (j < r) d = r - j;
    if (j >= h - r) d = j - (h - r) + 1;
    if (d < 0) return 0;
    return (int)cl(r - (isq(4LL * r * r - (i64)(2 * d - 1) * (2 * d - 1)) + 1) / 2, 0, r);
}

DEV int inset_dt(int h, int r, int j) {
    if (r <= 0) return 0;
    int i;
    if (j < r) i = j; else if (j >= h - r) i = h - 1 - j; else return 0;
    int d = r - i, k = 0;
    while (k < r && (r - k) * (r - k) + d * d > r * r + r) k++;
    return k;
}
DEV int inset_s(int st, int h, int r, int j) { return st == 1 ? inset_dt(h, r, j) : inset(h, r, j); }

/* ---------------- Vector -> Pixel ----------------
   Curve (16 i32): x0 y0 ax ay bx by x1 y1 kind(0 line 1 quad 2 cubic) steps
                   stroke(0 fill, else thickness) first_edge prim
   Edge (8 i32): x0 y0 x1 y1 dir prim
   Prim (16 i32): kind(0 path 1 rrect 2 gradient rrect) color alpha e0 ne
                  x y w h r  bx0 by0 bx1 by1 color2 style
                  Prim is 24 i32. 3 texture 4 shadow ring 5 reflect.
                  path: 15 keep hairlines. texture: 16 ptr lo 17 hi 18 tw 19 th 20 mode
                  ring: 16 grow */
DEV void put_edge(int *e, i64 x0, i64 y0, i64 x1, i64 y1, int prim) {
    int d = 1;
    if (y0 > y1) { i64 t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; d = -1; }
    if (y0 == y1) d = 0;
    e[0] = (int)x0; e[1] = (int)y0; e[2] = (int)x1; e[3] = (int)y1; e[4] = d; e[5] = prim;
}
DEV void seg(int *e, i64 x0, i64 y0, i64 x1, i64 y1, i64 t, int prim) {
    if (t < 16) t = 16;
    i64 hw = t / 2, dx = x1 - x0, dy = y1 - y0, l = isq(dx * dx + dy * dy);
    if (l == 0) { dx = 1; l = 1; }
    i64 ex = dx * hw / l, ey = dy * hw / l;
    i64 ax = x0 - ex / 2, ay = y0 - ey / 2, bx = x1 + ex / 2, by = y1 + ey / 2;
    put_edge(e, ax + ey, ay - ex, bx + ey, by - ex, prim);
    put_edge(e + 8, bx + ey, by - ex, bx - ey, by + ex, prim);
    put_edge(e + 16, bx - ey, by + ex, ax - ey, ay + ex, prim);
    put_edge(e + 24, ax - ey, ay + ex, ax + ey, ay - ex, prim);
}
DEV void curve_at(const int *c, int k, i64 *x, i64 *y) {
    if (k == 0) { *x = c[0]; *y = c[1]; return; }
    i64 t = (i64)k * 10000 / c[9];
    if (c[8] == 0) { *x = c[6]; *y = c[7]; }
    else if (c[8] == 1) { *x = quad(c[0], c[2], c[6], t); *y = quad(c[1], c[3], c[7], t); }
    else { *x = cubic(c[0], c[2], c[4], c[6], t); *y = cubic(c[1], c[3], c[5], c[7], t); }
}
/* Stage: parallel curve flattening. map[i] = curve index, k. */
extern "C" __global__ void v_flatten(const int *cv, const int *map, int n, int *edges) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= n) return;
    const int *c = cv + map[2 * i] * 16;
    int k = map[2 * i + 1];
    i64 x0, y0, x1, y1;
    curve_at(c, k - 1, &x0, &y0);
    curve_at(c, k, &x1, &y1);
    if (c[10] > 0) seg(edges + (c[11] + (k - 1) * 4) * 8, x0, y0, x1, y1, c[10], c[12]);
    else put_edge(edges + (c[11] + k - 1) * 8, x0, y0, x1, y1, c[12]);
}
DEV i64 cross_x(const int *e, i64 sy) {
    i64 x0 = e[0], y0 = e[1], x1 = e[2], y1 = e[3];
    return x0 + (x1 - x0) * (sy - y0) / (y1 - y0);
}
DEV int cross_px(const int *e, i64 sy) { return (int)fl16(cross_x(e, sy) + 7); }
/* Stage: edge sparse strips. Each edge marks the tiles it crosses. */
extern "C" __global__ void v_strips(const int *edges, int n, int *strip, int tw, int th, int *count, int T) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= n) return;
    const int *e = edges + i * 8;
    if (!e[4]) return;
    int y = (int)mx(fl16(e[1]), 0), ye = (int)mn(fl16(e[3]) + 1, th * T);
    for (; y < ye; y++) {
        i64 sy = (i64)y * 16 + 8;
        if (sy < e[1] || sy >= e[3]) continue;
        int x = cross_px(e, sy);
        if (x < 0 || x >= tw * T) continue;
        if (atomicExch(strip + (y / T) * tw + (x / T), 1) == 0) atomicAdd(count, 1);
    }
}
DEV int prim_full(const int *p, int x0, int y0, int T) {
    /* Does an opaque box primitive cover the whole tile? */
    if ((p[0] != 1 && p[0] != 2) || p[2] < 255) return 0;
    if (p[10] > x0 || p[11] > y0 || p[12] < x0 + T || p[13] < y0 + T) return 0;
    int x = p[5], y = p[6], w = p[7], h = p[8], r = p[9];
    if (x0 < x || y0 < y || x0 + T > x + w || y0 + T > y + h) return 0;
    int k0 = inset_s(p[15], h, r, y0 - y), k1 = inset_s(p[15], h, r, y0 + T - 1 - y);
    int k = k0 > k1 ? k0 : k1;
    return x0 >= x + k && x0 + T <= x + w - k;
}
DEV int prim_hit(const int *p, int x0, int y0, int T) {
    return p[10] < x0 + T && p[12] > x0 && p[11] < y0 + T && p[13] > y0;
}
/* Stage: tile binning with front-to-back opaque occlusion culling.
   pass 0 counts, pass 1 writes. */
extern "C" __global__ void v_bin(const int *pr, int np, int tw, int th, int *cnt, const int *off, int *list, int *culled, int pass, int T) {
    int t = blockIdx.x * blockDim.x + threadIdx.x;
    if (t >= tw * th) return;
    int x0 = (t % tw) * T, y0 = (t / tw) * T, first = 0, n = 0;
    for (int i = np - 1; i >= 0; i--) if (prim_full(pr + i * 24, x0, y0, T)) { first = i; break; }
    if (!pass) {
        int c = 0;
        for (int i = 0; i < first; i++) if (prim_hit(pr + i * 24, x0, y0, T)) c++;
        if (c) atomicAdd(culled, c);
    }
    for (int i = first; i < np; i++) if (prim_hit(pr + i * 24, x0, y0, T)) {
        if (pass) list[off[t] + n] = i;
        n++;
    }
    if (!pass) cnt[t] = n;
}
/* Exact scanline coverage with hairline retention (glyph masks): walk the
   row's crossings in order, as vr_fill does with vr_keep. */
DEV int keep_cov(const int *E, int n, i64 sy, int x) {
    int wind = 0; i64 st = 0, lastx = -((i64)1 << 50); int lasti = -1;
    for (;;) {
        int bi = -1; i64 bx = 0;
        for (int i = 0; i < n; i++) {
            const int *e = E + i * 8;
            if (!e[4] || sy < e[1] || sy >= e[3]) continue;
            i64 cx = cross_x(e, sy);
            if (cx < lastx || (cx == lastx && i <= lasti)) continue;
            if (bi < 0 || cx < bx) { bi = i; bx = cx; }
        }
        if (bi < 0) return 0;
        lastx = bx; lasti = bi;
        if (wind == 0) { st = bx; if (fl16(st + 7) > x) return 0; }
        wind += E[bi * 8 + 4];
        if (wind == 0) {
            i64 a = fl16(st + 7), b = fl16(bx + 7);
            if (b <= a && bx - st >= 6) b = a + 1;
            if (x >= a && x < b) return 1;
        }
    }
}
DEV int in_round(int x, int y, int rx, int ry, int w, int h, int r) {
    if (x < rx || y < ry || x >= rx + w || y >= ry + h) return 0;
    int lx = x - rx, ly = y - ry, cx = -1, cy = -1;
    if (lx < r) cx = r;
    if (lx >= w - r) cx = w - 1 - r;
    if (ly < r) cy = r;
    if (ly >= h - r) cy = h - 1 - r;
    if (cx < 0 || cy < 0) return 1;
    int dx = lx - cx, dy = ly - cy;
    return dx * dx + dy * dy <= r * r + r;
}
/* Stage: fine raster, one TxT block per tile. Per row the winding
   deltas are prefix-summed; column -1 holds the backdrop winding. */
extern "C" __global__ void v_fine(const int *pr, const int *edges, const int *cnt, const int *off, const int *list,
                                  u32 *fb, int w, int h, int tw, int cl_, int ct, int cr, int cb, int lay) {
    __shared__ int wd[32][33];
    int T = blockDim.x;
    int lx = threadIdx.x, ly = threadIdx.y;
    int x0 = blockIdx.x * T, y0 = blockIdx.y * T, x = x0 + lx, y = y0 + ly;
    int t = blockIdx.y * tw + blockIdx.x;
    int in = x >= cl_ && x < cr && y >= ct && y < cb && x < w && y < h;
    u32 c = in ? fb[y * w + x] : 0;
    for (int q = 0; q < cnt[t]; q++) {
        const int *p = pr + list[off[t] + q] * 24;
        int cov = 0, al = p[2], raw = 0;
        u32 col = (u32)p[1];
        int inside = x >= p[10] && x < p[12] && y >= p[11] && y < p[13];
        if (p[0] != 0) {
            if (!inside) continue;
            int j = y - p[6], i = x - p[5];
            if (j >= 0 && j < p[8]) {
                if (p[0] == 5) {
                    int k = i - (p[7] / 5 + (p[8] - j));
                    if (j >= 2 && j < p[8] - 2 && k >= 0 && k < 6 && in_round(x, y, p[5], p[6], p[7], p[8], p[9])) { cov = 1; al = 70 - k * 10; }
                } else {
                    int k = inset_s(p[15], p[8], p[9], j);
                    cov = i >= k && i < p[7] - k;
                    if (p[0] == 2) col = over(col | 0xFF000000u, (u32)p[14], p[8] > 0 ? j * 255 / p[8] : 0);
                    if (p[0] == 4 && cov) {
                        int g = p[16], ih = p[8] - 2 * g, ij = j - g - p[17];
                        if (ij >= 0 && ij < ih) { int ik = inset(ih, p[9] - g, ij); if (i >= g + ik && i < p[7] - g - ik) cov = 0; }
                    }
                    if (p[0] == 3 && cov) {
                        const u32 *tx = (const u32 *)(((unsigned long long)(u32)p[17] << 32) | (u32)p[16]);
                        i64 tw_ = p[18], th_ = p[19], cw = tw_, ch = th_;
                        if (tw_ * p[8] > th_ * p[7]) cw = th_ * p[7] / p[8]; else ch = tw_ * p[8] / p[7];
                        cw = mx(cw, 1); ch = mx(ch, 1);
                        i64 ox = (tw_ - cw) / 2, oy = (th_ - ch) / 2, sy = oy + j * ch / p[8];
                        int m = p[20];
                        i64 sx = (m & 2) ? ox + (((i64)i * (cw * 65536 / p[7])) >> 16) : ox + i * cw / p[7];
                        col = tx[sy * tw_ + sx];
                        if (m & 4) { al = (int)(col >> 24) * al / 255; if (al <= 0) cov = 0; }
                        else if (m & 2) { if (col < 0xFF000000u) cov = 0; }
                        else if (al >= 255) raw = 1;
                    }
                }
            }
        } else if (p[15]) {
            if (inside) cov = keep_cov(edges + p[3] * 8, p[4], (i64)y * 16 + 8, x);
        } else {
            wd[ly][lx + 1] = 0;
            if (lx == 0) wd[ly][0] = 0;
            __syncthreads();
            i64 sy = (i64)y * 16 + 8;
            for (int i = lx; i < p[4]; i += T) {
                const int *e = edges + (p[3] + i) * 8;
                if (!e[4] || sy < e[1] || sy >= e[3]) continue;
                int px = cross_px(e, sy) - x0;
                if (px < T) atomicAdd(&wd[ly][px < 0 ? 0 : px + 1], e[4]);
            }
            __syncthreads();
            /* Hillis-Steele inclusive scan across the row. */
            for (int s = 1; s < T; s <<= 1) {
                int v = lx >= s ? wd[ly][lx + 1 - s] : 0;
                __syncthreads();
                wd[ly][lx + 1] += v;
                __syncthreads();
            }
            cov = inside && (wd[ly][0] + wd[ly][lx + 1]) != 0;
            __syncthreads();
        }
        if (cov) c = raw ? (col | 0xFF000000u) : (lay ? layer(c, col, al) : over(c, col, al));
    }
    if (in) fb[y * w + x] = c;
}
/* Frosted backdrop, matching vq_frost. */
DEV u32 avg2(u32 a, u32 b) { return 0xFF000000u | (((a & 0xFEFEFE) + (b & 0xFEFEFE)) >> 1); }
extern "C" __global__ void f_down(const u32 *fb, int w, int h, u32 *G, int x0, int y0, int gw, int gh) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= gw * gh) return;
    int x = x0 + (i % gw) * 8, y = y0 + (i / gw) * 8;
    G[i] = avg2(fb[y * w + x], fb[cl(y + 4, 0, h - 1) * w + cl(x + 4, 0, w - 1)]);
}
extern "C" __global__ void f_pass(const u32 *s, u32 *d, int gw, int gh, int vert) {
    int k = blockIdx.x * blockDim.x + threadIdx.x;
    if (k >= gw * gh) return;
    int i = k % gw, j = k / gw, a = k, b = k;
    if (!vert) { if (i > 0) a = k - 1; if (i < gw - 1) b = k + 1; }
    else { if (j > 0) a = k - gw; if (j < gh - 1) b = k + gw; }
    d[k] = avg2(s[k], avg2(s[a], s[b]));
}
extern "C" __global__ void f_up(const u32 *G, u32 *fb, int w, int x, int y, int rw, int rh, int r, int x0, int y0, int x1, int y1, int gw) {
    int px = x0 + blockIdx.x * 16 + threadIdx.x, py = y0 + blockIdx.y * 16 + threadIdx.y;
    if (px >= x1 || py >= y1) return;
    int k = inset(rh, r, py - y);
    if (px < x + k || px >= x + rw - k) return;
    fb[py * w + px] = G[((py - y0) / 8) * gw + (px - x0) / 8];
}

/* ---------------- Unified post-AA ---------------- */
DEV int lum(u32 c) { return (((c >> 16) & 255) * 2 + ((c >> 8) & 255) * 5 + (c & 255)) / 8; }
DEV int iab(int v) { return v < 0 ? -v : v; }
DEV int far_(u32 a, u32 b) {
    return iab(lum(a) - lum(b)) > 24 || iab((int)(a & 255) - (int)(b & 255)) > 48 || iab((int)((a >> 16) & 255) - (int)((b >> 16) & 255)) > 48;
}
DEV int lin(int v) { return v * v * 4095 / 65025; }
DEV u32 chn(u32 a, u32 b, int w, int sh) {
    int i = (lin((a >> sh) & 255) * (256 - w) + lin((b >> sh) & 255) * w) / 256;
    return (u32)cl(isq((i64)i * 65025 / 4095), 0, 255);
}
extern "C" __global__ void aa_tile(const u32 *s, u32 *o, int w, int h, int x0, int y0, int x1, int y1, int k, int lay, int tier) {
    int x = x0 + blockIdx.x * blockDim.x + threadIdx.x, y = y0 + blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= x1 || y >= y1 || x < 1 || y < 1 || x >= w - 1 || y >= h - 1) return;
    int p = y * w + x;
    u32 c = s[p], l = s[p - 1], r = s[p + 1], u = s[p - w], d = s[p + w];
    if (!((l != c || r != c) && (u != c || d != c))) return;
    int hx = 0, vy = 0; u32 hc = 0;
    if (r != c && l == c && far_(c, r)) { hx = 1; hc = r; }
    if (l != c && r == c && far_(c, l)) { hx = -1; hc = l; }
    if (!hx) return;
    if (d != c && u == c && far_(c, d)) vy = w;
    if (u != c && d == c && far_(c, u)) vy = -w;
    if (!vy) return;
    if (lay && ((c >> 24) != 255 || (hc >> 24) != 255)) return;
    int d0 = s[p + vy - hx] == c, d1 = s[p - vy + hx] == c;
    if (tier == 1 ? (d0 && d1) : (d0 || d1))
        o[p] = 0xFF000000u | (chn(c, hc, k, 16) << 16) | (chn(c, hc, k, 8) << 8) | chn(c, hc, k, 0);
}

/* ---------------- Dirty tiles ---------------- */
extern "C" __global__ void dirty_tile(const u32 *a, const u32 *b, int w, int h, int *flag) {
    __shared__ int any;
    if (!threadIdx.x && !threadIdx.y) any = 0;
    __syncthreads();
    int x = blockIdx.x * 16 + threadIdx.x, y = blockIdx.y * 16 + threadIdx.y;
    if (x < w && y < h && a[y * w + x] != b[y * w + x]) any = 1;
    __syncthreads();
    if (!threadIdx.x && !threadIdx.y) flag[blockIdx.y * gridDim.x + blockIdx.x] = any;
}

/* ---------------- Wave3D ----------------
   H (64 i32): 0 w 1 h 2 mask 3 amb 4 wire 5 taps 6 f 7 near 8..10 eye
     11 bg0 12 bg1 13 sres 14 shext 15 nlight 16 ndraw 17 npart 18 shon 19 csm
     24..35 view 40..51 light view
   Draw (32 i32): 0..11 model 12 off 13 color 14 metal 15 rough 16 emis
     17 bump 18 flags 19 cascade 20 visible 21 vbase 22 vfirst 23 nv 24 tfirst 25 nt 26 scale
   Light (8 i32): kind x y z color power range
   TV (12 i32): sx sy rz r g b lx ly ld ok */
DEV i64 vsin(i64 t) {
    t %= 10000; if (t < 0) t += 10000;
    i64 sg = 1; if (t >= 5000) { t -= 5000; sg = -1; }
    i64 m = t * (5000 - t);
    return sg * (16 * m * 10000 / (125000000 - 4 * m));
}
DEV i64 dot3(i64 ax, i64 ay, i64 az, i64 bx, i64 by, i64 bz) { return (ax * bx + ay * by + az * bz) / 4096; }
DEV i64 norm3(i64 x, i64 y, i64 z, i64 *o) {
    i64 l = isq(x * x + y * y + z * z);
    if (!l) { o[0] = 0; o[1] = 4096; o[2] = 0; return 0; }
    o[0] = x * 4096 / l; o[1] = y * 4096 / l; o[2] = z * 4096 / l;
    return l;
}
DEV void xf(const int *m, i64 x, i64 y, i64 z, i64 w, i64 *o) {
    for (int i = 0; i < 3; i++) o[i] = (m[i * 4] * x + m[i * 4 + 1] * y + m[i * 4 + 2] * z + m[i * 4 + 3] * w) / 4096;
}
DEV int tone(const int *H, i64 v) {
    if ((H[2] >> 6) & 1) {
        i64 x = cl(v, 0, 16384);
        return (int)cl(x * (251 * x + 3072) * 255 / (x * (243 * x + 60416) + 14680064), 0, 255);
    }
    return (int)cl(v / 4, 0, 255);
}
DEV void shade(const int *H, const int *D, const int *L, const i64 *P, const i64 *N, int *out) {
    u32 c = D[13];
    i64 A[3] = {(c >> 16) & 255, (c >> 8) & 255, c & 255};
    i64 metal = D[14], rough = D[15], emis = D[16];
    i64 amb = H[3] * (3072 + N[1] / 4) / 4096, kd = 4096 - metal * 3 / 4;
    i64 O[3], V[3], S[3];
    for (int i = 0; i < 3; i++) O[i] = A[i] * amb / 1024 * 3 / 4 + A[i] * emis / 1024;
    norm3(H[8] - P[0], H[9] - P[1], H[10] - P[2], V);
    i64 nv = mx(dot3(N[0], N[1], N[2], V[0], V[1], V[2]), 64);
    i64 a2 = rough * rough / 4096; a2 = mx(a2 * a2 / 4096, 16);
    i64 fr = 4096 - nv; fr = fr * fr / 4096; fr = fr * fr / 4096;
    i64 f0 = 160 + metal * 15 / 16;
    i64 fres = f0 + (4096 - f0) * fr / 4096 * (4096 - rough / 2) / 4096;
    i64 env = fres * (2048 + N[1] / 2) / 4096;
    for (int i = 0; i < 3; i++) { S[i] = 255 + (A[i] - 255) * metal / 4096; O[i] += S[i] * env / 2048; }
    for (int i = 0; i < H[15]; i++) {
        const int *l = L + i * 8;
        i64 d3[3] = {l[1], l[2], l[3]}, pw = l[5];
        if (l[0] == 1) {
            i64 d = norm3(l[1] - P[0], l[2] - P[1], l[3] - P[2], d3);
            i64 rg = mx(l[6], 1);
            pw = pw * cl(rg - d, 0, rg) / rg;
        }
        i64 nl = dot3(N[0], N[1], N[2], d3[0], d3[1], d3[2]);
        if (nl > 0 && pw > 0) {
            u32 lc = l[4];
            i64 LC[3] = {((lc >> 16) & 255) * pw / 4096, ((lc >> 8) & 255) * pw / 4096, (lc & 255) * pw / 4096};
            i64 df = nl * kd / 4096, sp = 0;
            if ((H[2] >> 2) & 1) {
                i64 hv[3];
                norm3(d3[0] + V[0], d3[1] + V[1], d3[2] + V[2], hv);
                i64 nh = cl(dot3(N[0], N[1], N[2], hv[0], hv[1], hv[2]), 0, 4096);
                i64 dd = mx(nh * nh / 4096 * (a2 - 4096) / 4096 + 4096, 8);
                i64 ggx = a2 * 4096 * 4096 / (dd * dd * 3);
                sp = mn(ggx * fres / 4096 * nl / (4 * mx(nl, nv)), 16384);
            }
            for (int k = 0; k < 3; k++) O[k] += (A[k] * df + S[k] * sp) / 1024 * LC[k] / 255;
        }
    }
    for (int i = 0; i < 3; i++) out[i] = tone(H, O[i]);
}
/* pass: 0 main, 1 cascade 0 depth, 2 cascade 1 depth. */
extern "C" __global__ void w_vert(const int *H, const int *Ds, const int *L, const int *V, const int *own, int n, int pass, int *T) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= n) return;
    const int *D = Ds + own[i] * 32;
    int li = i - D[22];
    const int *v = V + D[21] + li * 8;
    int *o = T + i * 12;
    i64 P[3], Q[3];
    o[9] = 0;
    xf(D, v[0], v[1], v[2], 4096, P);
    P[0] += D[12];
    i64 sres = H[13];
    if (pass) {
        if (D[18] & 2) return;
        i64 lsc = pass == 2 ? H[14] / 2 : H[14];
        xf(H + 40, P[0], P[1], P[2], 4096, Q);
        o[0] = (int)(sres / 2 + Q[0] * sres / 2 / lsc);
        o[1] = (int)(sres / 2 - Q[1] * sres / 2 / lsc);
        o[2] = (int)cl(8000 - Q[2] * 4000 / lsc, 1, 8000);
        o[9] = 1;
        return;
    }
    if (!D[20]) return;
    xf(H + 24, P[0], P[1], P[2], 4096, Q);
    if (Q[2] < H[7]) return;
    i64 fpx = (i64)H[6] * H[1] / 8192;
    o[9] = 1;
    o[0] = (int)cl(H[0] / 2 + Q[0] * fpx / Q[2], -8192, 8192);
    o[1] = (int)cl(H[1] / 2 - Q[1] * fpx / Q[2], -8192, 8192);
    i64 rz = mx((i64)H[7] * 4194304 / Q[2], 1);
    o[2] = (int)rz;
    if (H[4]) return;
    if (D[18] & 8) { u32 c = D[13]; o[3] = (c >> 16) & 255; o[4] = (c >> 8) & 255; o[5] = c & 255; }
    else {
        i64 N[3], M[3];
        xf(D, v[3], v[4], v[5], 0, N);
        if (D[17]) N[0] += (vsin((i64)li * 1371) * 4096 / 10000) * D[17] / 4096 * D[26] / 4096;
        norm3(N[0], N[1], N[2], M);
        shade(H, D, L, P, M, o + 3);
    }
    if (D[27] >= 0) { o[10] = (int)((i64)v[6] * rz / 4096); o[11] = (int)((i64)v[7] * rz / 4096); }
    if (H[18]) {
        i64 lsc = D[19] ? H[14] / 2 : H[14];
        xf(H + 40, P[0], P[1], P[2], 4096, Q);
        o[6] = (int)((sres * 8 + Q[0] * sres * 8 / lsc) * rz / 4096);
        o[7] = (int)((sres * 8 - Q[1] * sres * 8 / lsc) * rz / 4096);
        o[8] = (int)(cl(8000 - Q[2] * 4000 / lsc, 1, 8000) * rz / 4096);
    }
}
/* Tri (40 i64): ax ay bx by cx cy x0 y0 x1 y1 draw live, then 7 x (gx, gy, base) */
extern "C" __global__ void w_setup(const int *Ds, const int *T, const int *I, int n, int w, int h, int pass, i64 *R, int *stat, int wire) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= n) return;
    i64 *r = R + i * 40;
    const int *a = T + I[i * 4] * 12, *b = T + I[i * 4 + 1] * 12, *c = T + I[i * 4 + 2] * 12;
    r[11] = 0;
    if (a[9] + b[9] + c[9] != 3) return;
    if (wire) {
        r[0] = a[0]; r[1] = a[1]; r[2] = b[0]; r[3] = b[1]; r[4] = c[0]; r[5] = c[1];
        r[6] = mn(a[0], mn(b[0], c[0])); r[7] = mn(a[1], mn(b[1], c[1]));
        r[8] = mx(a[0], mx(b[0], c[0])); r[9] = mx(a[1], mx(b[1], c[1]));
        r[10] = I[i * 4 + 3]; r[11] = 1;
        atomicAdd(stat, 1);
        return;
    }
    i64 area = (i64)(b[0] - a[0]) * (c[1] - a[1]) - (i64)(b[1] - a[1]) * (c[0] - a[0]);
    if (!area) return;
    if (area < 0) {
        if (!((Ds[I[i * 4 + 3] * 32 + 18] >> 2) & 1)) return;
        const int *t = b; b = c; c = t; area = -area;
    }
    i64 ax = a[0], ay = a[1], bx = b[0], by = b[1], cx = c[0], cy = c[1];
    i64 x0 = mx(mn(ax, mn(bx, cx)), 0), x1 = mn(mx(ax, mx(bx, cx)), w - 1);
    i64 y0 = mx(mn(ay, mn(by, cy)), 0), y1 = mn(mx(ay, mx(by, cy)), h - 1);
    if (x0 > x1 || y0 > y1) return;
    r[0] = ax; r[1] = ay; r[2] = bx; r[3] = by; r[4] = cx; r[5] = cy;
    r[6] = x0; r[7] = y0; r[8] = x1; r[9] = y1; r[10] = I[i * 4 + 3]; r[11] = 1;
    atomicAdd(stat, 1);
    int nk = pass ? 1 : (Ds[I[i * 4 + 3] * 32 + 27] >= 0 ? 9 : 7);
    for (int k = 0; k < nk; k++) {
        int s = k < 7 ? 2 + k : 3 + k;
        i64 va = a[s], dvb = b[s] - va, dc = c[s] - va;
        i64 gx = (dvb * (cy - ay) - dc * (by - ay)) * 256 / area;
        i64 gy = (dc * (bx - ax) - dvb * (cx - ax)) * 256 / area;
        r[12 + k * 3] = gx; r[13 + k * 3] = gy;
        r[14 + k * 3] = va * 256 + gx * (x0 - ax) + gy * (y0 - ay);
    }
}
extern "C" __global__ void w_bin(const i64 *R, int n, int tw, int th, int *cnt, const int *off, int *list, int pass, int T) {
    int t = blockIdx.x * blockDim.x + threadIdx.x;
    if (t >= tw * th) return;
    int x0 = (t % tw) * T, y0 = (t / tw) * T, m = 0;
    for (int i = 0; i < n; i++) {
        const i64 *r = R + i * 40;
        if (r[11] && r[6] < x0 + T && r[8] >= x0 && r[7] < y0 + T && r[9] >= y0) {
            if (pass) list[off[t] + m] = i;
            m++;
        }
    }
    if (!pass) cnt[t] = m;
}
DEV i64 at(const i64 *r, int k, int x, int y) { return r[14 + k * 3] + r[12 + k * 3] * (x - r[6]) + r[13 + k * 3] * (y - r[7]); }
DEV int c8(i64 v) { return v < 0 ? 0 : (v > 65280 ? 255 : (int)(v >> 8)); }
DEV u32 scalec(u32 c, int k) { return 0xFF000000u | ((((c >> 16) & 255) * k / 256) << 16) | ((((c >> 8) & 255) * k / 256) << 8) | ((c & 255) * k / 256); }
DEV int shadow(const int *H, const int *S, i64 lx, i64 ly, i64 ld) {
    int n = H[13];
    if (lx < 1 || ly < 1 || lx >= n - 1 || ly >= n - 1) return 256;
    const int *o = S + ly * n + lx;
    int s = ld + 220 >= o[0] ? 256 : 0;
    if (H[5] < 2) return s;
    if (ld + 220 >= o[1]) s += 256;
    if (ld + 220 >= o[-1]) s += 256;
    if (ld + 220 >= o[n]) s += 256;
    return s / 4;
}
/* Does the DDA of w3_edge touch pixel (x, y)? */
DEV int on_edge(i64 ax, i64 ay, i64 bx, i64 by, int x, int y) {
    i64 dx = bx - ax, dy = by - ay, n = mx(mx(ab(dx), ab(dy)), 1);
    i64 i = ab(dx) >= ab(dy) ? (dx >= 0 ? x - ax : ax - x) : (dy >= 0 ? y - ay : ay - y);
    if (i < 0 || i > n) return 0;
    return ax + dx * i / n == x && ay + dy * i / n == y;
}
extern "C" __global__ void w_raster(const int *H, const int *Ds, const i64 *R, const int *cnt, const int *off, const int *list,
                                    int w, int h, int pass, int *Z, u32 *C, const int *S, const int *V) {
    int x = blockIdx.x * blockDim.x + threadIdx.x, y = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= w || y >= h) return;
    int t = blockIdx.y * gridDim.x + blockIdx.x;
    i64 z = 0;
    u32 col = 0;
    if (!pass && H[11]) col = over((u32)H[11] | 0xFF000000u, (u32)H[12] | 0xFF000000u, y * 255 / h);
    for (int q = 0; q < cnt[t]; q++) {
        const i64 *r = R + list[off[t] + q] * 40;
        if (x < r[6] || x > r[8] || y < r[7] || y > r[9]) continue;
        i64 ax = r[0], ay = r[1], bx = r[2], by = r[3], cx = r[4], cy = r[5];
        if (!pass && H[4]) {
            if (on_edge(ax, ay, bx, by, x, y) || on_edge(bx, by, cx, cy, x, y) || on_edge(cx, cy, ax, ay, x, y)) col = (u32)Ds[r[10] * 32 + 13];
            continue;
        }
        if ((by - cy) * (x - bx) + (cx - bx) * (y - by) < 0) continue;
        if ((cy - ay) * (x - cx) + (ax - cx) * (y - cy) < 0) continue;
        if ((ay - by) * (x - ax) + (bx - ax) * (y - ay) < 0) continue;
        i64 zz = at(r, 0, x, y) / 256;
        if (zz <= z) continue;
        z = zz;
        if (pass) continue;
        int r8 = c8(at(r, 1, x, y)), g8 = c8(at(r, 2, x, y)), b8 = c8(at(r, 3, x, y));
        int tb = Ds[r[10] * 32 + 27];
        if (tb >= 0) {
            i64 u = at(r, 7, x, y) * 16 / zz, v = at(r, 8, x, y) * 16 / zz;
            int tw_ = V[tb], th_ = V[tb + 1];
            u32 tc = (u32)V[tb + 2 + cl(v * th_ / 4096, 0, th_ - 1) * tw_ + cl(u * tw_ / 4096, 0, tw_ - 1)];
            r8 = (int)mn(((tc >> 16) & 255) * r8 / 160, 255); g8 = (int)mn(((tc >> 8) & 255) * g8 / 160, 255); b8 = (int)mn((tc & 255) * b8 / 160, 255);
        }
        col = 0xFF000000u | (r8 << 16) | (g8 << 8) | b8;
        if (H[18]) {
            const int *s = S + (Ds[r[10] * 32 + 19] ? H[13] * H[13] : 0);
            col = scalec(col, 140 + shadow(H, s, at(r, 4, x, y) * 16 / zz / 16, at(r, 5, x, y) * 16 / zz / 16, at(r, 6, x, y) * 16 / zz) * 116 / 256);
        }
    }
    Z[y * w + x] = (int)z;
    if (!pass) C[y * w + x] = col;
}
DEV int occ(int d, int th, int lim) { return d > th && d < lim; }
extern "C" __global__ void w_ssao(const int *Z, u32 *C, int w, int h) {
    int x = blockIdx.x * 16 + threadIdx.x, y = blockIdx.y * 16 + threadIdx.y;
    if (x < 2 || y < 2 || x >= w - 2 || y >= h - 2) return;
    int o = y * w + x, z = Z[o];
    if (z <= 0) return;
    int th = z / 40 + 1, lim = z / 4;
    int n = occ(Z[o + 2] - z, th, lim) + occ(Z[o - 2] - z, th, lim) + occ(Z[o + 2 * w] - z, th, lim) + occ(Z[o - 2 * w] - z, th, lim);
    if (n) C[o] = scalec(C[o], 256 - n * 28);
}
extern "C" __global__ void w_bright(const int *Z, const u32 *C, u32 *B, int w, int h) {
    int i = blockIdx.x * blockDim.x + threadIdx.x, bw = w / 4, bh = h / 4;
    if (i >= bw * bh) return;
    int o = ((i / bw) * 4 + 2) * w + (i % bw) * 4 + 2;
    B[i] = (Z[o] > 0 && lum(C[o]) > 235) ? C[o] : 0;
}
extern "C" __global__ void w_bloom(const u32 *B, u32 *C, int w, int h) {
    int x = blockIdx.x * 16 + threadIdx.x, y = blockIdx.y * 16 + threadIdx.y, bw = w / 4, bh = h / 4;
    if (x >= bw * 4 || y >= bh * 4) return;
    int j = (y / 4) * bw + x / 4;
    u32 b = B[j];
    if (!b && x / 4 + 1 < bw) b = B[j + 1];
    u32 a = C[y * w + x];
    if (!b || !a) return;
    int r = (int)mn(((a >> 16) & 255) + ((b >> 16) & 255) / 4, 255), g = (int)mn(((a >> 8) & 255) + ((b >> 8) & 255) / 4, 255);
    C[y * w + x] = 0xFF000000u | (r << 16) | (g << 8) | (int)mn((a & 255) + (b & 255) / 4, 255);
}
/* Particles (4 i32): x y z color, size in a fifth... stored as 8. */
extern "C" __global__ void w_parts(const int *H, const int *Pp, const int *Z, u32 *C) {
    int x = blockIdx.x * 16 + threadIdx.x, y = blockIdx.y * 16 + threadIdx.y, w = H[0], h = H[1];
    if (x >= w || y >= h) return;
    i64 fpx = (i64)H[6] * h / 8192;
    for (int i = 0; i < H[17]; i++) {
        const int *p = Pp + i * 8;
        i64 Q[3];
        xf(H + 24, p[0], p[1], p[2], 4096, Q);
        if (Q[2] < H[7]) continue;
        i64 sx = w / 2 + Q[0] * fpx / Q[2], sy = h / 2 - Q[1] * fpx / Q[2];
        i64 r = cl(p[4] * fpx / Q[2], 0, 6);
        if (ab(x - sx) <= r && ab(y - sy) <= r && (i64)H[7] * 4194304 / Q[2] > Z[y * w + x]) C[y * w + x] = p[3];
    }
}

/* ---------------- Wave 3: Device-side Parallel Prefix Scan ---------------- */
extern "C" __global__ void scan_excl(const int *cnt, int *off, int *total_out, int nt) {
    __shared__ int blk[256];
    int tid = threadIdx.x;
    int chunk = (nt + 255) / 256;
    if (chunk < 1) chunk = 1;
    int a = tid * chunk;
    int b = a + chunk;
    if (b > nt) b = nt;
    int sum = 0;
    for (int i = a; i < b; i++) sum += cnt[i];
    blk[tid] = sum;
    __syncthreads();
    /* Parallel Hillis-Steele inclusive scan across 256 threads */
    for (int d = 1; d < 256; d <<= 1) {
        int v = (tid >= d) ? blk[tid - d] : 0;
        __syncthreads();
        blk[tid] += v;
        __syncthreads();
    }
    int base = (tid > 0) ? blk[tid - 1] : 0;
    if (tid == 255) *total_out = blk[255];
    int cur = base;
    for (int i = a; i < b; i++) {
        off[i] = cur;
        cur += cnt[i];
    }
}

/* ---------------- Wave 3: GPU Dirty-Tile Stream Compaction ---------------- */
extern "C" __global__ void compact_dirty(const u32 *fb, u32 *prev, const int *flag, const int *off,
                                         int w, int h, int tw, u32 *out_tiles, int *out_ids) {
    int tx = blockIdx.x, ty = blockIdx.y;
    int t = ty * tw + tx;
    if (!flag[t]) return;
    int slot = off[t];
    if (threadIdx.x == 0 && threadIdx.y == 0) out_ids[slot] = t;
    int x = tx * 16 + threadIdx.x;
    int y = ty * 16 + threadIdx.y;
    u32 px = 0;
    if (x < w && y < h) {
        size_t idx = (size_t)y * (size_t)w + (size_t)x;
        px = fb[idx];
        prev[idx] = px;
    }
    out_tiles[(size_t)slot * 256 + threadIdx.y * 16 + threadIdx.x] = px;
}
