#define _GNU_SOURCE
#include "wave.h"
#include "lang.h"
#include "tile.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern uint64_t wave_tile_dispatch(void);

static uint8_t *M;

static uint64_t *slot(int off) {
    return (uint64_t *)(M + WAVE_LANG_OFF + off);
}

static uint64_t *tile_slot(int off) {
    return (uint64_t *)(M + WAVE_TILE_OFF + off);
}

static uint64_t rd64(uint64_t off) {
    if (off + 8 > WAVE_MEM_SIZE) return 0;
    return *(uint64_t *)(M + off);
}

static void wr64(uint64_t off, uint64_t v) {
    if (off + 8 > WAVE_MEM_SIZE) return;
    *(uint64_t *)(M + off) = v;
}

static uint64_t tile_alloc(uint64_t size) {
    *tile_slot(TILE_SLOT_SIZE) = size;
    *tile_slot(TILE_SLOT_OP) = TILE_OP_ALLOC;
    return wave_tile_dispatch();
}

static uint64_t make_str_n(const char *s, uint64_t n) {
    uint64_t off = tile_alloc(8 + n + 1);
    if (!off) return 0;
    wr64(off, n);
    if (s && n) memcpy(M + off + 8, s, (size_t)n);
    M[off + 8 + n] = 0;
    return off;
}

static uint64_t make_str(const char *s) {
    return make_str_n(s, s ? strlen(s) : 0);
}

static uint64_t make_arr(void) {
    uint64_t off = tile_alloc(24);
    if (!off) return 0;
    wr64(off, 0);
    wr64(off + 8, 0);
    wr64(off + 16, 0);
    return off;
}

static uint64_t make_obj(void) {
    uint64_t off = tile_alloc(24);
    if (!off) return 0;
    wr64(off, 0);
    wr64(off + 8, 0);
    wr64(off + 16, 0);
    return off;
}

static int str_eq_off(uint64_t a, uint64_t b) {
    uint64_t na, nb, i;
    if (!a || !b) return 0;
    na = rd64(a);
    nb = rd64(b);
    if (na != nb) return 0;
    for (i = 0; i < na; i++) {
        if (M[a + 8 + i] != M[b + 8 + i]) return 0;
    }
    return 1;
}

static int str_eq_c(uint64_t a, const char *s) {
    uint64_t n, i;
    if (!a || !s) return 0;
    n = rd64(a);
    if (n != strlen(s)) return 0;
    for (i = 0; i < n; i++) {
        if (M[a + 8 + i] != (uint8_t)s[i]) return 0;
    }
    return 1;
}

static void copy_wave_str(uint64_t off, char *dst, int cap) {
    uint64_t n, i;
    dst[0] = 0;
    if (!off || cap <= 0) return;
    n = rd64(off);
    if ((int)n >= cap) n = (uint64_t)cap - 1;
    for (i = 0; i < n; i++) dst[i] = (char)M[off + 8 + i];
    dst[n] = 0;
}

static uint64_t as_str(uint64_t pay, uint64_t tag, char *tmp, int cap) {
    if (tag == TY_STR) return pay;
    if (tag == TY_INT) {
        snprintf(tmp, (size_t)cap, "%lld", (long long)(int64_t)pay);
        return make_str(tmp);
    }
    tmp[0] = 0;
    return make_str("");
}

static int obj_find(uint64_t obj, uint64_t key, uint64_t *idx) {
    uint64_t n, data, i, k;
    if (!obj) return 0;
    n = rd64(obj);
    data = rd64(obj + 16);
    for (i = 0; i < n; i++) {
        k = rd64(data + i * 24);
        if (str_eq_off(k, key)) {
            if (idx) *idx = i;
            return 1;
        }
    }
    return 0;
}

static void obj_set(uint64_t obj, uint64_t key, uint64_t pay, uint64_t tag) {
    uint64_t n, cap, data, i;
    if (!obj || !key) return;
    if (obj_find(obj, key, &i)) {
        data = rd64(obj + 16);
        wr64(data + i * 24 + 8, pay);
        wr64(data + i * 24 + 16, tag);
        return;
    }
    n = rd64(obj);
    cap = rd64(obj + 8);
    data = rd64(obj + 16);
    if (n >= cap) {
        uint64_t ncap = cap + 4;
        uint64_t nd = tile_alloc(ncap * 24);
        if (!nd) return;
        if (data && n) memcpy(M + nd, M + data, (size_t)n * 24);
        wr64(obj + 8, ncap);
        wr64(obj + 16, nd);
        data = nd;
    }
    wr64(data + n * 24, key);
    wr64(data + n * 24 + 8, pay);
    wr64(data + n * 24 + 16, tag);
    wr64(obj, n + 1);
}

static void obj_set_c(uint64_t obj, const char *key, uint64_t pay, uint64_t tag) {
    obj_set(obj, make_str(key), pay, tag);
}

static int obj_get(uint64_t obj, uint64_t key, uint64_t *pay, uint64_t *tag) {
    uint64_t i, data;
    if (!obj_find(obj, key, &i)) return 0;
    data = rd64(obj + 16);
    if (pay) *pay = rd64(data + i * 24 + 8);
    if (tag) *tag = rd64(data + i * 24 + 16);
    return 1;
}

static int obj_get_c(uint64_t obj, const char *key, uint64_t *pay, uint64_t *tag) {
    uint64_t n, data, i, k;
    if (!obj) return 0;
    n = rd64(obj);
    data = rd64(obj + 16);
    for (i = 0; i < n; i++) {
        k = rd64(data + i * 24);
        if (str_eq_c(k, key)) {
            if (pay) *pay = rd64(data + i * 24 + 8);
            if (tag) *tag = rd64(data + i * 24 + 16);
            return 1;
        }
    }
    return 0;
}

static void arr_push(uint64_t arr, uint64_t pay, uint64_t tag) {
    uint64_t n, cap, data;
    if (!arr) return;
    n = rd64(arr);
    cap = rd64(arr + 8);
    data = rd64(arr + 16);
    if (n >= cap) {
        uint64_t ncap = cap + 4;
        uint64_t nd = tile_alloc(ncap * 16);
        if (!nd) return;
        if (data && n) memcpy(M + nd, M + data, (size_t)n * 16);
        wr64(arr + 8, ncap);
        wr64(arr + 16, nd);
        data = nd;
    }
    wr64(data + n * 16, pay);
    wr64(data + n * 16 + 8, tag);
    wr64(arr, n + 1);
}

static uint64_t containers(void) {
    uint64_t p = *slot(LANG_SLOT_CONTAINERS);
    if (!p) {
        p = make_arr();
        *slot(LANG_SLOT_CONTAINERS) = p;
    }
    return p;
}

static void set_result(uint64_t pay, uint64_t tag) {
    *slot(LANG_SLOT_RESULT) = pay;
    *slot(LANG_SLOT_RTAG) = tag;
}

static uint64_t arg_pay(int i) {
    return *slot(LANG_ARG0 + i * 16);
}

static uint64_t arg_tag(int i) {
    return *slot(LANG_ARG0 + i * 16 + 8);
}

static int64_t arg_int(int i) {
    uint64_t tag = arg_tag(i);
    uint64_t pay = arg_pay(i);
    if (tag == TY_FLOAT) {
        double d;
        memcpy(&d, &pay, 8);
        return (int64_t)d;
    }
    return (int64_t)pay;
}

static double arg_num(int i) {
    uint64_t tag = arg_tag(i);
    uint64_t pay = arg_pay(i);
    if (tag == TY_FLOAT) {
        double d;
        memcpy(&d, &pay, 8);
        return d;
    }
    return (double)(int64_t)pay;
}

static void ensure_fb(int w, int h) {
    uint64_t base, bytes;
    if (w < 1) w = 64;
    if (h < 1) h = 64;
    if (w > 320) w = 320;
    if (h > 240) h = 240;
    if (*slot(LANG_SLOT_FB_BASE) && (int)*slot(LANG_SLOT_FB_W) == w && (int)*slot(LANG_SLOT_FB_H) == h)
        return;
    bytes = (uint64_t)w * (uint64_t)h * 4;
    base = tile_alloc(bytes);
    if (!base) return;
    memset(M + base, 0, (size_t)bytes);
    *slot(LANG_SLOT_FB_W) = (uint64_t)w;
    *slot(LANG_SLOT_FB_H) = (uint64_t)h;
    *slot(LANG_SLOT_FB_BASE) = base;
}

static void put_px(int x, int y, uint32_t color) {
    int w = (int)*slot(LANG_SLOT_FB_W);
    int h = (int)*slot(LANG_SLOT_FB_H);
    uint64_t base = *slot(LANG_SLOT_FB_BASE);
    uint32_t *px;
    if (!base || x < 0 || y < 0 || x >= w || y >= h) return;
    px = (uint32_t *)(M + base);
    px[y * w + x] = color;
}

static uint32_t get_px(int x, int y) {
    int w = (int)*slot(LANG_SLOT_FB_W);
    int h = (int)*slot(LANG_SLOT_FB_H);
    uint64_t base = *slot(LANG_SLOT_FB_BASE);
    uint32_t *px;
    if (!base || x < 0 || y < 0 || x >= w || y >= h) return 0;
    px = (uint32_t *)(M + base);
    return px[y * w + x];
}

static void raster_rect(int x, int y, int w, int h, uint32_t color) {
    int r, c;
    ensure_fb((int)*slot(LANG_SLOT_FB_W), (int)*slot(LANG_SLOT_FB_H));
    for (r = 0; r < h; r++) {
        for (c = 0; c < w; c++) put_px(x + c, y + r, color);
    }
}

static void raster_circle(int cx, int cy, int r, uint32_t color) {
    int x, y;
    ensure_fb((int)*slot(LANG_SLOT_FB_W), (int)*slot(LANG_SLOT_FB_H));
    for (y = -r; y <= r; y++) {
        for (x = -r; x <= r; x++) {
            if (x * x + y * y <= r * r) put_px(cx + x, cy + y, color);
        }
    }
}

static void raster_line(int x1, int y1, int x2, int y2, uint32_t color) {
    int dx = x2 - x1, dy = y2 - y1, steps, i;
    int ax = dx < 0 ? -dx : dx;
    int ay = dy < 0 ? -dy : dy;
    ensure_fb((int)*slot(LANG_SLOT_FB_W), (int)*slot(LANG_SLOT_FB_H));
    steps = ax > ay ? ax : ay;
    if (steps <= 0) {
        put_px(x1, y1, color);
        return;
    }
    for (i = 0; i <= steps; i++) {
        int x = x1 + dx * i / steps;
        int y = y1 + dy * i / steps;
        put_px(x, y, color);
    }
}

static const char *glyph(char ch) {
    switch (ch) {
    case 'A': return "01110100011000111111100011000110001";
    case 'B': return "11110100011000111110100011000111110";
    case 'C': return "01111100001000010000100001000001111";
    case 'D': return "11110100011000110001100011000111110";
    case 'E': return "11111100001000011110100001000011111";
    case 'F': return "11111100001000011110100001000010000";
    case 'G': return "01111100001000010111100011000101111";
    case 'H': return "10001100011000111111100011000110001";
    case 'I': return "01110001000010000100001000010001110";
    case 'K': return "10001100101010011000101001001010001";
    case 'L': return "10000100001000010000100001000011111";
    case 'O': return "01110100011000110001100011000101110";
    case 'R': return "11110100011000111110101001001010001";
    case 'T': return "11111001000010000100001000010000100";
    case 'V': return "10001100011000110001010100010000100";
    case 'W': return "10001100011000110101101011000110001";
    case 'X': return "10001100010101000100010101000110001";
    case '0': return "01110100011001110101110011000101110";
    case '1': return "00100011000010000100001000010001110";
    case '2': return "01110100010000100010001000100011111";
    case ' ': return "00000000000000000000000000000000000";
    default: return "11111100011000110001100011000111111";
    }
}

static void raster_text(int x, int y, const char *s, uint32_t color) {
    int i, r, c;
    ensure_fb((int)*slot(LANG_SLOT_FB_W), (int)*slot(LANG_SLOT_FB_H));
    for (i = 0; s && s[i]; i++) {
        const char *g = glyph(s[i] >= 'a' && s[i] <= 'z' ? (char)(s[i] - 32) : s[i]);
        for (r = 0; r < 7; r++) {
            for (c = 0; c < 5; c++) {
                if (g[r * 5 + c] == '1') put_px(x + i * 6 + c, y + r, color);
            }
        }
    }
}

static void db_sync_count(uint64_t c) {
    uint64_t data = 0, tag = 0, n = 0;
    if (obj_get_c(c, "data", &data, &tag) && tag == TY_ARR) n = rd64(data);
    obj_set_c(c, "count", n, TY_INT);
}

static uint64_t db_create(uint64_t name, uint64_t ntag, uint64_t hint, uint64_t htag) {
    uint64_t c = make_obj();
    uint64_t data = make_arr();
    char tmp[64];
    uint64_t nm = as_str(name, ntag, tmp, sizeof(tmp));
    obj_set_c(c, "name", nm, TY_STR);
    obj_set_c(c, "data", data, TY_ARR);
    obj_set_c(c, "count", 0, TY_INT);
    obj_set_c(c, "access_count", 0, TY_INT);
    if (hint) obj_set_c(c, "hint", as_str(hint, htag, tmp, sizeof(tmp)), TY_STR);
    arr_push(containers(), c, TY_OBJ);
    *slot(LANG_SLOT_ACCESS) += 1;
    return c;
}

static void db_put(uint64_t c, uint64_t key, uint64_t ktag, uint64_t val, uint64_t vtag) {
    uint64_t data = 0, tag = 0, rec, n, i, kpay, ktg;
    char tmp[64];
    uint64_t ks;
    if (!c) return;
    if (!obj_get_c(c, "data", &data, &tag) || tag != TY_ARR) return;
    ks = as_str(key, ktag, tmp, sizeof(tmp));
    n = rd64(data);
    for (i = 0; i < n; i++) {
        rec = rd64(rd64(data + 16) + i * 16);
        if (obj_get_c(rec, "key", &kpay, &ktg) && ktg == TY_STR && str_eq_off(kpay, ks)) {
            obj_set_c(rec, "value", val, vtag);
            db_sync_count(c);
            *slot(LANG_SLOT_ACCESS) += 1;
            return;
        }
    }
    rec = make_obj();
    obj_set_c(rec, "key", ks, TY_STR);
    obj_set_c(rec, "value", val, vtag);
    arr_push(data, rec, TY_OBJ);
    db_sync_count(c);
    *slot(LANG_SLOT_ACCESS) += 1;
}

static void db_get(uint64_t c, uint64_t key, uint64_t ktag) {
    uint64_t data = 0, tag = 0, rec, n, i, kpay, ktg, vpay = 0, vtag = TY_INT;
    char tmp[64];
    uint64_t ks;
    if (!c || !obj_get_c(c, "data", &data, &tag) || tag != TY_ARR) {
        set_result(0, TY_INT);
        return;
    }
    ks = as_str(key, ktag, tmp, sizeof(tmp));
    n = rd64(data);
    for (i = 0; i < n; i++) {
        rec = rd64(rd64(data + 16) + i * 16);
        if (obj_get_c(rec, "key", &kpay, &ktg) && ktg == TY_STR && str_eq_off(kpay, ks)) {
            obj_get_c(rec, "value", &vpay, &vtag);
            set_result(vpay, vtag);
            *slot(LANG_SLOT_ACCESS) += 1;
            return;
        }
    }
    set_result(0, TY_INT);
}

static void db_del(uint64_t c, uint64_t key, uint64_t ktag) {
    uint64_t data = 0, tag = 0, rec, n, i, kpay, ktg, nd;
    char tmp[64];
    uint64_t ks;
    if (!c || !obj_get_c(c, "data", &data, &tag) || tag != TY_ARR) return;
    ks = as_str(key, ktag, tmp, sizeof(tmp));
    nd = make_arr();
    n = rd64(data);
    for (i = 0; i < n; i++) {
        rec = rd64(rd64(data + 16) + i * 16);
        if (obj_get_c(rec, "key", &kpay, &ktg) && ktg == TY_STR && str_eq_off(kpay, ks)) continue;
        arr_push(nd, rec, TY_OBJ);
    }
    obj_set_c(c, "data", nd, TY_ARR);
    db_sync_count(c);
    *slot(LANG_SLOT_ACCESS) += 1;
}

static void save_ppm(const char *path) {
    FILE *f;
    int w = (int)*slot(LANG_SLOT_FB_W);
    int h = (int)*slot(LANG_SLOT_FB_H);
    int x, y;
    ensure_fb(w, h);
    w = (int)*slot(LANG_SLOT_FB_W);
    h = (int)*slot(LANG_SLOT_FB_H);
    f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            uint32_t c = get_px(x, y);
            unsigned char rgb[3];
            rgb[0] = (unsigned char)((c >> 16) & 0xff);
            rgb[1] = (unsigned char)((c >> 8) & 0xff);
            rgb[2] = (unsigned char)(c & 0xff);
            fwrite(rgb, 1, 3, f);
        }
    }
    fclose(f);
}

static void path_from_arg(int i, char *dst, int cap) {
    uint64_t pay = arg_pay(i);
    uint64_t tag = arg_tag(i);
    dst[0] = 0;
    if (tag == TY_STR) {
        copy_wave_str(pay, dst, cap);
        return;
    }
    if (pay >= WAVE_CODE_BASE) {
        strncpy(dst, (const char *)(uintptr_t)pay, (size_t)cap - 1);
        dst[cap - 1] = 0;
        return;
    }
    if (pay < WAVE_MEM_SIZE) copy_wave_str(pay, dst, cap);
}

static uint64_t components(void) {
    uint64_t p = *slot(LANG_SLOT_COMPONENTS);
    if (!p) {
        p = make_arr();
        *slot(LANG_SLOT_COMPONENTS) = p;
    }
    return p;
}

static void gui_render(void) {
    uint64_t arr = components();
    uint64_t n = rd64(arr), i, c, pay, tag;
    ensure_fb((int)*slot(LANG_SLOT_FB_W), (int)*slot(LANG_SLOT_FB_H));
    for (i = 0; i < n; i++) {
        char text[64];
        int x, y, w, h, type;
        c = rd64(rd64(arr + 16) + i * 16);
        type = obj_get_c(c, "type", &pay, &tag) ? (int)pay : 0;
        x = obj_get_c(c, "x", &pay, &tag) ? (int)pay : 0;
        y = obj_get_c(c, "y", &pay, &tag) ? (int)pay : 0;
        w = obj_get_c(c, "width", &pay, &tag) ? (int)pay : 0;
        h = obj_get_c(c, "height", &pay, &tag) ? (int)pay : 0;
        text[0] = 0;
        if (obj_get_c(c, "text", &pay, &tag) && tag == TY_STR) copy_wave_str(pay, text, sizeof(text));
        if (type == 1) {
            raster_rect(x, y, w, h, 0x3498DB);
            raster_text(x + 4, y + 4, text, 0xFFFFFF);
        } else if (type == 2) {
            raster_rect(x, y, w, h, 0xFFFFFF);
            raster_line(x, y, x + w, y, 0xBDC3C7);
            raster_line(x, y + h, x + w, y + h, 0xBDC3C7);
            raster_line(x, y, x, y + h, 0xBDC3C7);
            raster_line(x + w, y, x + w, y + h, 0xBDC3C7);
        }
    }
}

uint64_t wave_lang_dispatch(void) {
    uint64_t op = *slot(LANG_SLOT_OP);
    int nargs = (int)*slot(LANG_SLOT_NARGS);
    char name[64], path[256], text[128];
    M = (uint8_t *)(uintptr_t)WAVE_MEM_BASE;
    memcpy(name, M + WAVE_LANG_OFF + LANG_NAME, 63);
    name[63] = 0;
    set_result(0, TY_INT);

    if (op == LANG_OP_DB_CREATE) {
        uint64_t c = db_create(nargs > 0 ? arg_pay(0) : 0, nargs > 0 ? arg_tag(0) : TY_STR,
                               nargs > 1 ? arg_pay(1) : 0, nargs > 1 ? arg_tag(1) : TY_STR);
        set_result(c, TY_OBJ);
        return c;
    }
    if (op == LANG_OP_DB_PUT) {
        if (nargs >= 3) db_put(arg_pay(0), arg_pay(1), arg_tag(1), arg_pay(2), arg_tag(2));
        return 0;
    }
    if (op == LANG_OP_DB_GET) {
        if (nargs >= 2) db_get(arg_pay(0), arg_pay(1), arg_tag(1));
        return *slot(LANG_SLOT_RESULT);
    }
    if (op == LANG_OP_DB_DEL) {
        if (nargs >= 2) db_del(arg_pay(0), arg_pay(1), arg_tag(1));
        return 0;
    }
    if (op == LANG_OP_DB_COUNT) {
        uint64_t n = 0, tag = 0;
        if (nargs >= 1) obj_get_c(arg_pay(0), "count", &n, &tag);
        set_result(n, TY_INT);
        return n;
    }
    if (op == LANG_OP_DB_ALL) {
        uint64_t a = containers();
        set_result(a, TY_ARR);
        return a;
    }
    if (op == LANG_OP_DB_CLEAR) {
        if (nargs >= 1) {
            obj_set_c(arg_pay(0), "data", make_arr(), TY_ARR);
            db_sync_count(arg_pay(0));
        }
        return 0;
    }
    if (op == LANG_OP_DRAW_INIT) {
        int w = nargs > 0 ? (int)arg_int(0) : 64;
        int h = nargs > 1 ? (int)arg_int(1) : 64;
        ensure_fb(w, h);
        return 0;
    }
    if (op == LANG_OP_DRAW_RECT) {
        if (nargs >= 5) raster_rect((int)arg_int(0), (int)arg_int(1), (int)arg_int(2), (int)arg_int(3), (uint32_t)arg_int(4));
        return 0;
    }
    if (op == LANG_OP_DRAW_ARECT) {
        int w, h;
        ensure_fb((int)*slot(LANG_SLOT_FB_W), (int)*slot(LANG_SLOT_FB_H));
        w = (int)*slot(LANG_SLOT_FB_W);
        h = (int)*slot(LANG_SLOT_FB_H);
        if (nargs >= 5)
            raster_rect((int)(arg_num(0) * w), (int)(arg_num(1) * h), (int)(arg_num(2) * w), (int)(arg_num(3) * h), (uint32_t)arg_int(4));
        return 0;
    }
    if (op == LANG_OP_DRAW_ACIRCLE) {
        int w, h;
        ensure_fb((int)*slot(LANG_SLOT_FB_W), (int)*slot(LANG_SLOT_FB_H));
        w = (int)*slot(LANG_SLOT_FB_W);
        h = (int)*slot(LANG_SLOT_FB_H);
        if (nargs >= 4)
            raster_circle((int)(arg_num(0) * w), (int)(arg_num(1) * h), (int)(arg_num(2) * w), (uint32_t)arg_int(3));
        return 0;
    }
    if (op == LANG_OP_DRAW_ALINE) {
        int w, h;
        ensure_fb((int)*slot(LANG_SLOT_FB_W), (int)*slot(LANG_SLOT_FB_H));
        w = (int)*slot(LANG_SLOT_FB_W);
        h = (int)*slot(LANG_SLOT_FB_H);
        if (nargs >= 5)
            raster_line((int)(arg_num(0) * w), (int)(arg_num(1) * h), (int)(arg_num(2) * w), (int)(arg_num(3) * h), (uint32_t)arg_int(4));
        return 0;
    }
    if (op == LANG_OP_DRAW_ATEXT) {
        int w, h;
        text[0] = 0;
        ensure_fb((int)*slot(LANG_SLOT_FB_W), (int)*slot(LANG_SLOT_FB_H));
        w = (int)*slot(LANG_SLOT_FB_W);
        h = (int)*slot(LANG_SLOT_FB_H);
        if (nargs >= 3) path_from_arg(2, text, sizeof(text));
        if (nargs >= 4) raster_text((int)(arg_num(0) * w), (int)(arg_num(1) * h), text, (uint32_t)arg_int(3));
        return 0;
    }
    if (op == LANG_OP_DRAW_BORDER) {
        int x, y, w, h, t, i;
        uint32_t color;
        if (nargs < 5) return 0;
        x = (int)arg_int(0); y = (int)arg_int(1); w = (int)arg_int(2); h = (int)arg_int(3);
        color = (uint32_t)arg_int(4);
        t = nargs > 5 ? (int)arg_int(5) : 1;
        if (t < 1) t = 1;
        for (i = 0; i < t; i++) {
            raster_line(x, y + i, x + w, y + i, color);
            raster_line(x, y + h - i, x + w, y + h - i, color);
            raster_line(x + i, y, x + i, y + h, color);
            raster_line(x + w - i, y, x + w - i, y + h, color);
        }
        return 0;
    }
    if (op == LANG_OP_WIN_BG) {
        int w, h;
        ensure_fb((int)*slot(LANG_SLOT_FB_W), (int)*slot(LANG_SLOT_FB_H));
        w = (int)*slot(LANG_SLOT_FB_W);
        h = (int)*slot(LANG_SLOT_FB_H);
        if (nargs >= 1) raster_rect(0, 0, w, h, (uint32_t)arg_int(0));
        return 0;
    }
    if (op == LANG_OP_GRAD_RECT) {
        if (nargs >= 5) raster_rect((int)arg_int(0), (int)arg_int(1), (int)arg_int(2), (int)arg_int(3), (uint32_t)arg_int(4));
        return 0;
    }
    if (op == LANG_OP_UI_PROGRESS) {
        int x, y, w, h, pct, fill;
        uint32_t color;
        if (nargs < 6) return 0;
        x = (int)arg_int(0); y = (int)arg_int(1); w = (int)arg_int(2); h = (int)arg_int(3);
        pct = (int)arg_int(4); color = (uint32_t)arg_int(5);
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        fill = w * pct / 100;
        raster_rect(x, y, w, h, 0xDDDDDD);
        raster_rect(x, y, fill, h, color);
        return 0;
    }
    if (op == LANG_OP_DRAW_CIRCLE) {
        if (nargs >= 4) raster_circle((int)arg_int(0), (int)arg_int(1), (int)arg_int(2), (uint32_t)arg_int(3));
        return 0;
    }
    if (op == LANG_OP_DRAW_LINE) {
        if (nargs >= 5) raster_line((int)arg_int(0), (int)arg_int(1), (int)arg_int(2), (int)arg_int(3), (uint32_t)arg_int(4));
        return 0;
    }
    if (op == LANG_OP_DRAW_TEXT) {
        text[0] = 0;
        if (nargs >= 3) path_from_arg(2, text, sizeof(text));
        if (nargs >= 4) raster_text((int)arg_int(0), (int)arg_int(1), text, (uint32_t)arg_int(3));
        return 0;
    }
    if (op == LANG_OP_DRAW_RENDER) {
        ensure_fb((int)*slot(LANG_SLOT_FB_W), (int)*slot(LANG_SLOT_FB_H));
        gui_render();
        return 0;
    }
    if (op == LANG_OP_DRAW_SAVE) {
        path_from_arg(0, path, sizeof(path));
        if (path[0]) save_ppm(path);
        return 0;
    }
    if (op == LANG_OP_DRAW_GET || op == LANG_OP_DRAW_PIXEL) {
        uint32_t c = 0;
        ensure_fb((int)*slot(LANG_SLOT_FB_W), (int)*slot(LANG_SLOT_FB_H));
        if (nargs >= 2) c = get_px((int)arg_int(0), (int)arg_int(1));
        set_result(c, TY_INT);
        return c;
    }
    if (op == LANG_OP_DRAW_SET) {
        if (nargs >= 3) {
            ensure_fb((int)*slot(LANG_SLOT_FB_W), (int)*slot(LANG_SLOT_FB_H));
            put_px((int)arg_int(0), (int)arg_int(1), (uint32_t)arg_int(2));
        }
        return 0;
    }
    if (op == LANG_OP_WIN_CREATE) {
        int w = nargs > 1 ? (int)arg_int(1) : 64;
        int h = nargs > 2 ? (int)arg_int(2) : 64;
        uint64_t win = make_obj();
        ensure_fb(w, h);
        if (nargs > 0) obj_set_c(win, "title", as_str(arg_pay(0), arg_tag(0), text, sizeof(text)), TY_STR);
        obj_set_c(win, "width", (uint64_t)(int)*slot(LANG_SLOT_FB_W), TY_INT);
        obj_set_c(win, "height", (uint64_t)(int)*slot(LANG_SLOT_FB_H), TY_INT);
        obj_set_c(win, "visible", 1, TY_INT);
        *slot(LANG_SLOT_WIN) = win;
        set_result(win, TY_OBJ);
        return win;
    }
    if (op == LANG_OP_WIN_TITLE) {
        uint64_t win = *slot(LANG_SLOT_WIN);
        if (!win) win = make_obj();
        if (nargs > 0) obj_set_c(win, "title", as_str(arg_pay(0), arg_tag(0), text, sizeof(text)), TY_STR);
        *slot(LANG_SLOT_WIN) = win;
        return 0;
    }
    if (op == LANG_OP_WIN_SIZE) {
        int w = nargs > 0 ? (int)arg_int(0) : 64;
        int h = nargs > 1 ? (int)arg_int(1) : 64;
        ensure_fb(w, h);
        return 0;
    }
    if (op == LANG_OP_WIN_SHOW) {
        ensure_fb((int)*slot(LANG_SLOT_FB_W), (int)*slot(LANG_SLOT_FB_H));
        gui_render();
        *slot(LANG_SLOT_KEEP_RUN) = 1;
        return 0;
    }
    if (op == LANG_OP_WIN_CLOSE) {
        *slot(LANG_SLOT_KEEP_STOP) = 1;
        *slot(LANG_SLOT_KEEP_RUN) = 0;
        return 0;
    }
    if (op == LANG_OP_BTN || op == LANG_OP_INPUT) {
        uint64_t c = make_obj();
        int base = 0;
        if (nargs >= 6) {
            obj_set_c(c, "id", as_str(arg_pay(0), arg_tag(0), text, sizeof(text)), TY_STR);
            base = 1;
        }
        obj_set_c(c, "type", op == LANG_OP_BTN ? 1 : 2, TY_INT);
        obj_set_c(c, "x", nargs > base ? (uint64_t)arg_int(base) : 0, TY_INT);
        obj_set_c(c, "y", nargs > base + 1 ? (uint64_t)arg_int(base + 1) : 0, TY_INT);
        obj_set_c(c, "width", nargs > base + 2 ? (uint64_t)arg_int(base + 2) : 0, TY_INT);
        obj_set_c(c, "height", nargs > base + 3 ? (uint64_t)arg_int(base + 3) : 0, TY_INT);
        if (op == LANG_OP_BTN && nargs > base + 4)
            obj_set_c(c, "text", as_str(arg_pay(base + 4), arg_tag(base + 4), text, sizeof(text)), TY_STR);
        arr_push(components(), c, TY_OBJ);
        set_result(c, TY_OBJ);
        return c;
    }
    if (op == LANG_OP_GUI_RENDER) {
        gui_render();
        return 0;
    }
    if (op == LANG_OP_KEEP_STOP) {
        *slot(LANG_SLOT_KEEP_STOP) = 1;
        return 0;
    }
    if (op == LANG_OP_EVENT_POST) {
        if (nargs > 0) {
            path_from_arg(0, text, sizeof(text));
            memset(M + WAVE_LANG_OFF + LANG_HITNAME, 0, 64);
            strncpy((char *)(M + WAVE_LANG_OFF + LANG_HITNAME), text, 63);
            *slot(LANG_SLOT_EVENT) = 1;
        }
        return 0;
    }
    if (op == LANG_OP_EVENT_HIT) {
        int hit = 0;
        path_from_arg(0, text, sizeof(text));
        if (*slot(LANG_SLOT_EVENT) && strcmp(text, (char *)(M + WAVE_LANG_OFF + LANG_HITNAME)) == 0) {
            hit = 1;
            *slot(LANG_SLOT_EVENT) = 0;
        }
        set_result((uint64_t)hit, TY_INT);
        return (uint64_t)hit;
    }
    if (op == LANG_OP_EVENT_POLL) {
        uint64_t ev = *slot(LANG_SLOT_EVENT);
        set_result(ev, TY_INT);
        return ev;
    }
    if (op == LANG_OP_KEEP_TICK || op == LANG_OP_KEEP) {
        if (*slot(LANG_SLOT_KEEP_STOP)) {
            set_result(0, TY_INT);
            return 0;
        }
        if (*slot(LANG_SLOT_EVENT)) {
            set_result(1, TY_INT);
            return 1;
        }
        /* No OS display: empty poll ends the language event loop. */
        set_result(0, TY_INT);
        return 0;
    }
    if (op == LANG_OP_NOP) return 0;
    if (op == LANG_OP_MCALL) {
        if (strcmp(name, "put") == 0) {
            if (nargs >= 3) db_put(arg_pay(0), arg_pay(1), arg_tag(1), arg_pay(2), arg_tag(2));
            return 0;
        }
        if (strcmp(name, "get") == 0) {
            if (nargs >= 2) db_get(arg_pay(0), arg_pay(1), arg_tag(1));
            return *slot(LANG_SLOT_RESULT);
        }
        if (strcmp(name, "del") == 0 || strcmp(name, "delete") == 0) {
            if (nargs >= 2) db_del(arg_pay(0), arg_pay(1), arg_tag(1));
            return 0;
        }
        if (strcmp(name, "count") == 0) {
            uint64_t n = 0, tag = 0;
            if (nargs >= 1) obj_get_c(arg_pay(0), "count", &n, &tag);
            set_result(n, TY_INT);
            return n;
        }
        if (strcmp(name, "clear") == 0) {
            if (nargs >= 1) {
                obj_set_c(arg_pay(0), "data", make_arr(), TY_ARR);
                db_sync_count(arg_pay(0));
            }
            return 0;
        }
    }
    return 0;
}
