#define _GNU_SOURCE
#include "wave.h"
#include "lang.h"
#include "tile.h"
#include "os.h"
#include "gpu.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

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

static uint32_t rd32(uint64_t off) {
    if (off + 4 > WAVE_MEM_SIZE) return 0;
    return *(uint32_t *)(M + off);
}

static void wr32(uint64_t off, uint32_t v) {
    if (off + 4 > WAVE_MEM_SIZE) return;
    *(uint32_t *)(M + off) = v;
}

static int g_helper_started;

static uint64_t components(void);
static uint32_t get_px(int x, int y);
static int obj_get_c(uint64_t obj, const char *key, uint64_t *pay, uint64_t *tag);
static void copy_wave_str(uint64_t off, char *dst, int cap);

static uint64_t os_now_ticks(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)ts.tv_nsec / 1000000ull;
}

static void os_refresh_time(void) {
    wr32(OS_TIME_TICKS, (uint32_t)os_now_ticks());
    if (rd32(OS_TIME_FREQ) == 0) wr32(OS_TIME_FREQ, 1000u);
}

static void os_publish_fb(void) {
    int w = (int)*slot(LANG_SLOT_FB_W);
    int h = (int)*slot(LANG_SLOT_FB_H);
    uint64_t base = *slot(LANG_SLOT_FB_BASE);
    if (!base || w < 1 || h < 1) return;
    wr32(OS_DISPLAY_FB, (uint32_t)base);
    wr32(OS_DISPLAY_WIDTH, (uint32_t)w);
    wr32(OS_DISPLAY_HEIGHT, (uint32_t)h);
    wr32(OS_DISPLAY_PITCH, (uint32_t)(w * 4));
    wr32(OS_DISPLAY_FORMAT, 0);
    wr32(OS_DISPLAY_READY, 1);
    wr32(OS_COMPAT_FLAGS, rd32(OS_COMPAT_FLAGS) | OS_COMPAT_DISPLAY | OS_COMPAT_INPUT | OS_COMPAT_TIME);
}

static void os_push_event(uint64_t ev) {
    uint32_t buf = rd32(OS_INPUT_BUFFER);
    uint32_t head = rd32(OS_INPUT_HEAD);
    uint32_t tail = rd32(OS_INPUT_TAIL);
    uint32_t next;
    if (!buf) buf = OS_INPUT_QUEUE;
    next = (tail + 1) & (OS_INPUT_CAP - 1);
    if (next == head) return;
    wr64(buf + (uint64_t)tail * 8, ev);
    wr32(OS_INPUT_TAIL, next);
    wr32(OS_INPUT_READY, 1);
}

static int os_has_input(void) {
    return rd32(OS_INPUT_READY) && rd32(OS_INPUT_HEAD) != rd32(OS_INPUT_TAIL);
}

static uint64_t os_pop_event(void) {
    uint32_t buf = rd32(OS_INPUT_BUFFER);
    uint32_t head = rd32(OS_INPUT_HEAD);
    uint64_t ev;
    if (!os_has_input()) return 0;
    if (!buf) buf = OS_INPUT_QUEUE;
    ev = rd64(buf + (uint64_t)head * 8);
    wr32(OS_INPUT_HEAD, (head + 1) & (OS_INPUT_CAP - 1));
    return ev;
}

static void os_hit_xy(int x, int y) {
    uint64_t arr = components();
    uint64_t n = rd64(arr), i, c, pay, tag;
    for (i = 0; i < n; i++) {
        int cx, cy, cw, ch;
        char id[64];
        c = rd64(rd64(arr + 16) + i * 16);
        cx = obj_get_c(c, "x", &pay, &tag) ? (int)pay : 0;
        cy = obj_get_c(c, "y", &pay, &tag) ? (int)pay : 0;
        cw = obj_get_c(c, "width", &pay, &tag) ? (int)pay : 0;
        ch = obj_get_c(c, "height", &pay, &tag) ? (int)pay : 0;
        if (x < cx || y < cy || x >= cx + cw || y >= cy + ch) continue;
        id[0] = 0;
        if (obj_get_c(c, "id", &pay, &tag) && tag == TY_STR) copy_wave_str(pay, id, sizeof(id));
        if (!id[0]) continue;
        memset(M + WAVE_LANG_OFF + LANG_HITNAME, 0, 64);
        strncpy((char *)(M + WAVE_LANG_OFF + LANG_HITNAME), id, 63);
        *slot(LANG_SLOT_EVENT) = 1;
        return;
    }
}

static int os_read_share(OsShare *sh) {
    FILE *f = fopen(OS_SHARE_PATH, "rb");
    if (!f) return -1;
    if (fread(sh, 1, sizeof(*sh), f) != sizeof(*sh) || memcmp(sh->magic, OS_SHARE_MAGIC, 8) != 0) {
        fclose(f);
        return -1;
    }
    fclose(f);
    return 0;
}

static int os_write_share(const OsShare *sh) {
    FILE *f;
    mkdir("out", 0755);
    f = fopen(OS_SHARE_PATH, "wb");
    if (!f) return -1;
    if (fwrite(sh, 1, sizeof(*sh), f) != sizeof(*sh)) {
        fclose(f);
        return -1;
    }
    fclose(f);
    return 0;
}

static void os_fill_share(OsShare *sh) {
    int w = (int)*slot(LANG_SLOT_FB_W);
    int h = (int)*slot(LANG_SLOT_FB_H);
    int x, y;
    memset(sh, 0, sizeof(*sh));
    memcpy(sh->magic, OS_SHARE_MAGIC, 8);
    if (w < 1) w = 64;
    if (h < 1) h = 64;
    if (w > OS_FB_MAX_W) w = OS_FB_MAX_W;
    if (h > OS_FB_MAX_H) h = OS_FB_MAX_H;
    sh->width = (uint32_t)w;
    sh->height = (uint32_t)h;
    sh->flags = 1;
    sh->fb_bytes = (uint32_t)(w * h * 4);
    sh->heartbeat = 1;
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) sh->pixels[y * w + x] = get_px(x, y);
    }
}

static void os_start_helper(void) {
    OsShare sh;
    if (g_helper_started) return;
    os_fill_share(&sh);
    if (os_write_share(&sh) != 0) return;
    if (system("./wave_os.exe out/wave_os.bin &") == 0) {
        g_helper_started = 1;
        wr32(OS_HELPER_ALIVE, 1);
        usleep(80000);
    }
}

static void os_pump(void) {
    OsShare sh, cur;
    uint32_t i;
    os_refresh_time();
    os_publish_fb();
    if (!g_helper_started) return;
    if (os_read_share(&cur) != 0) return;
    if (cur.stop) {
        *slot(LANG_SLOT_KEEP_STOP) = 1;
        *slot(LANG_SLOT_KEEP_RUN) = 0;
        wr32(OS_HELPER_ALIVE, 0);
        g_helper_started = 0;
        return;
    }
    for (i = cur.in_tail; i != cur.in_head; i = (i + 1) & (OS_INPUT_CAP - 1)) {
        os_push_event(cur.events[i]);
    }
    os_fill_share(&sh);
    sh.in_head = cur.in_head;
    sh.in_tail = cur.in_head;
    sh.stop = cur.stop;
    sh.heartbeat = cur.heartbeat + 1;
    os_write_share(&sh);
}

static uint32_t os_compat(void) {
    uint32_t flags = 0;
    os_refresh_time();
    if (rd32(OS_TIME_FREQ)) flags |= OS_COMPAT_TIME;
    if (rd32(OS_INPUT_READY)) flags |= OS_COMPAT_INPUT;
    if (rd32(OS_DISPLAY_READY)) flags |= OS_COMPAT_DISPLAY;
    if (access(".", R_OK) == 0) flags |= OS_COMPAT_STORAGE;
    wr32(OS_COMPAT_FLAGS, flags);
    return flags;
}

static int os_try_linux(void) {
    long pid = syscall(SYS_getpid);
    return pid > 0;
}

static int os_try_macos(void) {
    long pid = syscall(0x2000014);
    return pid > 0;
}

static uint32_t os_platform_probe(void) {
    if (os_try_linux()) {
        wr32(OS_PLATFORM_ID, OS_PLATFORM_LINUX);
        wr32(OS_SYSCALL_BASE, 0);
        return OS_PLATFORM_LINUX;
    }
    if (os_try_macos()) {
        wr32(OS_PLATFORM_ID, OS_PLATFORM_MACOS);
        wr32(OS_SYSCALL_BASE, 0x2000000);
        return OS_PLATFORM_MACOS;
    }
    wr32(OS_PLATFORM_ID, OS_PLATFORM_WAVE);
    wr32(OS_SYSCALL_BASE, 0);
    return OS_PLATFORM_WAVE;
}

static uint64_t fb_base(void) {
    if (rd32(OS_DISPLAY_READY) && rd32(OS_DISPLAY_FB)) return rd32(OS_DISPLAY_FB);
    return *slot(LANG_SLOT_FB_BASE);
}

static int fb_w(void) {
    if (rd32(OS_DISPLAY_READY) && rd32(OS_DISPLAY_WIDTH)) return (int)rd32(OS_DISPLAY_WIDTH);
    return (int)*slot(LANG_SLOT_FB_W);
}

static int fb_h(void) {
    if (rd32(OS_DISPLAY_READY) && rd32(OS_DISPLAY_HEIGHT)) return (int)rd32(OS_DISPLAY_HEIGHT);
    return (int)*slot(LANG_SLOT_FB_H);
}

static uint32_t fb_pitch(void) {
    if (rd32(OS_DISPLAY_READY) && rd32(OS_DISPLAY_PITCH)) return rd32(OS_DISPLAY_PITCH);
    return (uint32_t)fb_w() * 4;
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

static int gpu_fw_pixfill(uint64_t off, uint32_t n, uint32_t color);
static void gl_fill_rect(int x, int y, int w, int h, uint32_t color);
static void gl_fill_fb(uint32_t color);

static void ensure_fb(int w, int h) {
    uint64_t base, bytes;
    if (rd32(OS_DISPLAY_READY) && rd32(OS_DISPLAY_FB) && w < 1 && h < 1) {
        w = (int)rd32(OS_DISPLAY_WIDTH);
        h = (int)rd32(OS_DISPLAY_HEIGHT);
    }
    if (w < 1) w = 64;
    if (h < 1) h = 64;
    if (w > 320) w = 320;
    if (h > 240) h = 240;
    if (fb_base() && fb_w() == w && fb_h() == h) {
        *slot(LANG_SLOT_FB_W) = (uint64_t)w;
        *slot(LANG_SLOT_FB_H) = (uint64_t)h;
        *slot(LANG_SLOT_FB_BASE) = fb_base();
        return;
    }
    bytes = (uint64_t)w * (uint64_t)h * 4;
    base = tile_alloc(bytes);
    if (!base) return;
    *slot(LANG_SLOT_FB_W) = (uint64_t)w;
    *slot(LANG_SLOT_FB_H) = (uint64_t)h;
    *slot(LANG_SLOT_FB_BASE) = base;
    if (!gpu_fw_pixfill(base, (uint32_t)w * (uint32_t)h, 0))
        memset(M + base, 0, (size_t)bytes);
    os_publish_fb();
}

static void put_px(int x, int y, uint32_t color) {
    int w = fb_w();
    int h = fb_h();
    uint64_t base = fb_base();
    uint32_t pitch = fb_pitch();
    uint32_t format = rd32(OS_DISPLAY_FORMAT);
    uint32_t *px;
    if (!base) {
        ensure_fb(w, h);
        base = fb_base();
        w = fb_w();
        h = fb_h();
        pitch = fb_pitch();
    }
    if (!base || x < 0 || y < 0 || x >= w || y >= h) return;
    if (format == 1) {
        uint32_t r = (color >> 16) & 0xff, g = (color >> 8) & 0xff, b = color & 0xff, a = (color >> 24) & 0xff;
        color = (a << 24) | (r << 0) | (g << 8) | (b << 16);
    }
    px = (uint32_t *)(M + base + (uint64_t)y * pitch + (uint64_t)x * 4);
    *px = color;
}

static uint32_t get_px(int x, int y) {
    int w = fb_w();
    int h = fb_h();
    uint64_t base = fb_base();
    uint32_t pitch = fb_pitch();
    uint32_t color;
    uint32_t format = rd32(OS_DISPLAY_FORMAT);
    if (!base || x < 0 || y < 0 || x >= w || y >= h) return 0;
    color = *(uint32_t *)(M + base + (uint64_t)y * pitch + (uint64_t)x * 4);
    if (format == 1) {
        uint32_t r = color & 0xff, g = (color >> 8) & 0xff, b = (color >> 16) & 0xff, a = (color >> 24) & 0xff;
        color = (a << 24) | (r << 16) | (g << 8) | b;
    }
    return color;
}

static void raster_rect(int x, int y, int w, int h, uint32_t color) {
    int r, c;
    ensure_fb((int)*slot(LANG_SLOT_FB_W), (int)*slot(LANG_SLOT_FB_H));
    if (fb_base() && fb_pitch() == (uint32_t)fb_w() * 4u && w > 0 && h > 0 &&
        x >= 0 && y >= 0 && x + w <= fb_w() && y + h <= fb_h()) {
        gl_fill_rect(x, y, w, h, color);
        return;
    }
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
    if (pay < WAVE_MEM_SIZE) {
        strncpy(dst, (const char *)(M + pay), (size_t)cap - 1);
        dst[cap - 1] = 0;
    }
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

static int g_gl_ready;
static int g_gl_vx, g_gl_vy, g_gl_vw, g_gl_vh;

static uint64_t *gpu_slot_lang(int off) {
    return (uint64_t *)(M + WAVE_GPU_OFF + off);
}

static void gl_publish(void) {
    *gpu_slot_lang(GPU_SLOT_GLREADY) = (uint64_t)g_gl_ready;
    if (g_gl_ready) {
        *gpu_slot_lang(GPU_SLOT_DISPLAY) = GPU_DISPLAY_GL;
        *gpu_slot_lang(GPU_SLOT_CAPS) = *gpu_slot_lang(GPU_SLOT_CAPS) | GPU_CAP_DISPLAY | GPU_CAP_GL;
    }
}

static void gl_present_fb(void) {
    ensure_fb((int)*slot(LANG_SLOT_FB_W), (int)*slot(LANG_SLOT_FB_H));
    os_publish_fb();
}

static void gpu_fw_call(void) {
    uint64_t fn = *gpu_slot_lang(GPU_SLOT_DISPATCH);
    if (fn) ((void (*)(void))(uintptr_t)fn)();
}

static int gpu_fw_pixfill(uint64_t off, uint32_t n, uint32_t color) {
    uint64_t used, result, on, fw;
    uint32_t done = 0;
    if (!n || !*gpu_slot_lang(GPU_SLOT_DISPATCH)) return 0;
    used = *gpu_slot_lang(GPU_SLOT_USED);
    result = *gpu_slot_lang(GPU_SLOT_RESULT);
    on = *gpu_slot_lang(GPU_SLOT_ON);
    fw = *gpu_slot_lang(GPU_SLOT_FWUSED);
    *gpu_slot_lang(GPU_SLOT_ON) = 1;
    while (done < n) {
        uint32_t chunk = n - done;
        if (chunk > 65536u) chunk = 65536u;
        *gpu_slot_lang(GPU_SLOT_OP) = GPU_OP_PIXFILL;
        *gpu_slot_lang(GPU_SLOT_A) = off + (uint64_t)done * 4u;
        *gpu_slot_lang(GPU_SLOT_N) = chunk;
        *gpu_slot_lang(GPU_SLOT_START) = color;
        gpu_fw_call();
        if (*gpu_slot_lang(GPU_SLOT_USED)) fw = 1;
        done += chunk;
    }
    *gpu_slot_lang(GPU_SLOT_USED) = used;
    *gpu_slot_lang(GPU_SLOT_RESULT) = result;
    *gpu_slot_lang(GPU_SLOT_ON) = on;
    *gpu_slot_lang(GPU_SLOT_FWUSED) = fw;
    return 1;
}

static void gl_fill_fb(uint32_t color) {
    uint64_t base = fb_base();
    uint32_t n = (uint32_t)fb_w() * (uint32_t)fb_h();
    if (base && n && gpu_fw_pixfill(base, n, color)) return;
    {
        int x, y;
        for (y = 0; y < fb_h(); y++) {
            for (x = 0; x < fb_w(); x++) put_px(x, y, color);
        }
    }
}

static void gl_fill_rect(int x, int y, int w, int h, uint32_t color) {
    int r;
    uint64_t base = fb_base();
    uint32_t pitch = fb_pitch();
    if (base && pitch == (uint32_t)fb_w() * 4u && w > 0 && h > 0) {
        for (r = 0; r < h; r++) {
            int py = y + r;
            int c;
            if (py < 0 || py >= fb_h() || x < 0 || x + w > fb_w()) {
                for (c = 0; c < w; c++) put_px(x + c, py, color);
            } else {
                gpu_fw_pixfill(base + (uint64_t)py * pitch + (uint64_t)x * 4u, (uint32_t)w, color);
            }
        }
        return;
    }
    for (r = 0; r < h; r++) {
        int c;
        for (c = 0; c < w; c++) put_px(x + c, y + r, color);
    }
}

uint64_t wave_lang_dispatch(void) {
    uint64_t op = *slot(LANG_SLOT_OP);
    int nargs = (int)*slot(LANG_SLOT_NARGS);
    char name[64], path[256], text[128];
    M = (uint8_t *)(uintptr_t)WAVE_MEM_BASE;
    os_refresh_time();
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
        if (g_gl_ready) gl_present_fb();
        return 0;
    }
    if (op == LANG_OP_GL_INIT) {
        int w = nargs > 0 ? (int)arg_int(0) : 64;
        int h = nargs > 1 ? (int)arg_int(1) : 64;
        ensure_fb(w, h);
        g_gl_ready = 1;
        g_gl_vx = 0;
        g_gl_vy = 0;
        g_gl_vw = fb_w();
        g_gl_vh = fb_h();
        gl_publish();
        gl_present_fb();
        set_result(1, TY_INT);
        return 1;
    }
    if (op == LANG_OP_GL_CLEAR) {
        uint32_t color = nargs > 0 ? (uint32_t)arg_int(0) : 0;
        ensure_fb((int)*slot(LANG_SLOT_FB_W), (int)*slot(LANG_SLOT_FB_H));
        gl_fill_fb(color);
        return 0;
    }
    if (op == LANG_OP_GL_VIEWPORT) {
        g_gl_vx = nargs > 0 ? (int)arg_int(0) : 0;
        g_gl_vy = nargs > 1 ? (int)arg_int(1) : 0;
        g_gl_vw = nargs > 2 ? (int)arg_int(2) : fb_w();
        g_gl_vh = nargs > 3 ? (int)arg_int(3) : fb_h();
        return 0;
    }
    if (op == LANG_OP_GL_RECT) {
        int x = nargs > 0 ? (int)arg_int(0) : 0;
        int y = nargs > 1 ? (int)arg_int(1) : 0;
        int w = nargs > 2 ? (int)arg_int(2) : 0;
        int h = nargs > 3 ? (int)arg_int(3) : 0;
        uint32_t color = nargs > 4 ? (uint32_t)arg_int(4) : 255;
        raster_rect(g_gl_vx + x, g_gl_vy + y, w, h, color);
        return 0;
    }
    if (op == LANG_OP_GL_PRESENT) {
        gl_present_fb();
        return 0;
    }
    if (op == LANG_OP_GL_READY) {
        set_result((uint64_t)g_gl_ready, TY_INT);
        return (uint64_t)g_gl_ready;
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
        os_publish_fb();
        os_start_helper();
        *slot(LANG_SLOT_KEEP_RUN) = g_helper_started ? 1 : 0;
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
            os_push_event(4);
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
        uint64_t ev;
        os_pump();
        if (os_has_input()) ev = os_pop_event();
        else ev = *slot(LANG_SLOT_EVENT);
        set_result(ev, TY_INT);
        return ev;
    }
    if (op == LANG_OP_KEEP_TICK || op == LANG_OP_KEEP) {
        os_pump();
        if (*slot(LANG_SLOT_KEEP_STOP)) {
            set_result(0, TY_INT);
            return 0;
        }
        while (os_has_input()) {
            uint64_t ev = os_pop_event();
            uint32_t kind = (uint32_t)(ev & 0xff);
            if (kind == OS_EV_CLOSE) {
                *slot(LANG_SLOT_KEEP_STOP) = 1;
                set_result(0, TY_INT);
                return 0;
            }
            if (kind == OS_EV_MOUSE) {
                int x = (int)((ev >> 8) & 0xffff);
                int y = (int)((ev >> 24) & 0xffff);
                int down = (int)((ev >> 40) & 1);
                if (down) os_hit_xy(x, y);
            }
            if (kind == OS_EV_KEY) {
                uint32_t scan = (uint32_t)((ev >> 8) & 0xff);
                if (scan == 0x01) {
                    *slot(LANG_SLOT_KEEP_STOP) = 1;
                    set_result(0, TY_INT);
                    return 0;
                }
                *slot(LANG_SLOT_EVENT) = 1;
            }
        }
        if (*slot(LANG_SLOT_EVENT)) {
            set_result(1, TY_INT);
            return 1;
        }
        if (*slot(LANG_SLOT_KEEP_RUN) && g_helper_started) {
            usleep(16000);
            set_result(1, TY_INT);
            return 1;
        }
        set_result(0, TY_INT);
        return 0;
    }
    if (op == LANG_OP_PLATFORM_PROBE || op == LANG_OP_PLATFORM_ID) {
        uint32_t id = os_platform_probe();
        set_result(id, TY_INT);
        return id;
    }
    if (op == LANG_OP_PLATFORM_BASE) {
        set_result(rd32(OS_SYSCALL_BASE), TY_INT);
        return rd32(OS_SYSCALL_BASE);
    }
    if (op == LANG_OP_COMPAT_PROBE) {
        uint32_t flags = os_compat();
        set_result(flags, TY_INT);
        return flags;
    }
    if (op == LANG_OP_BRIDGE_READ) {
        uint32_t flags;
        os_pump();
        if (!rd32(OS_DISPLAY_READY)) {
            set_result(0, TY_INT);
            return 0;
        }
        if (rd32(OS_DISPLAY_FB)) {
            *slot(LANG_SLOT_FB_BASE) = rd32(OS_DISPLAY_FB);
            *slot(LANG_SLOT_FB_W) = rd32(OS_DISPLAY_WIDTH);
            *slot(LANG_SLOT_FB_H) = rd32(OS_DISPLAY_HEIGHT);
        }
        flags = os_compat();
        set_result(flags, TY_INT);
        return flags;
    }
    if (op == LANG_OP_BRIDGE_WAIT) {
        uint64_t start, target, freq;
        start = os_now_ticks();
        freq = rd32(OS_TIME_FREQ);
        if (freq < 60) freq = 1000ull;
        target = start + freq / 60;
        while (os_now_ticks() < target) os_refresh_time();
        return 0;
    }
    if (op == LANG_OP_BARE_INIT) {
        os_refresh_time();
        if (!rd32(OS_INPUT_READY)) {
            wr32(OS_INPUT_BUFFER, OS_INPUT_QUEUE);
            wr32(OS_INPUT_HEAD, 0);
            wr32(OS_INPUT_TAIL, 0);
            wr32(OS_INPUT_READY, 1);
        }
        if (!rd32(OS_DISPLAY_READY)) ensure_fb(64, 64);
        os_compat();
        return 0;
    }
    if (op == LANG_OP_PLATFORM_HEADER) {
        uint32_t id = rd32(OS_PLATFORM_ID);
        if (!id) id = os_platform_probe();
        set_result(id, TY_INT);
        return id;
    }
    if (op == LANG_OP_BRIDGE_TICKS) {
        os_refresh_time();
        set_result(rd32(OS_TIME_TICKS), TY_INT);
        return rd32(OS_TIME_TICKS);
    }
    if (op == LANG_OP_BRIDGE_FREQ) {
        os_refresh_time();
        set_result(rd32(OS_TIME_FREQ), TY_INT);
        return rd32(OS_TIME_FREQ);
    }
    if (op == LANG_OP_BRIDGE_WIDTH) {
        set_result(rd32(OS_DISPLAY_WIDTH), TY_INT);
        return rd32(OS_DISPLAY_WIDTH);
    }
    if (op == LANG_OP_BRIDGE_HEIGHT) {
        set_result(rd32(OS_DISPLAY_HEIGHT), TY_INT);
        return rd32(OS_DISPLAY_HEIGHT);
    }
    if (op == LANG_OP_BRIDGE_READY) {
        set_result(rd32(OS_DISPLAY_READY), TY_INT);
        return rd32(OS_DISPLAY_READY);
    }
    if (op == LANG_OP_BRIDGE_PIXEL) {
        uint32_t fb, pitch, format, color;
        int x, y;
        uint32_t *px;
        if (nargs < 3) return 0;
        x = (int)arg_int(0);
        y = (int)arg_int(1);
        color = (uint32_t)arg_int(2);
        fb = rd32(OS_DISPLAY_FB);
        pitch = rd32(OS_DISPLAY_PITCH);
        format = rd32(OS_DISPLAY_FORMAT);
        if (!rd32(OS_DISPLAY_READY) || !fb) return 0;
        if (format == 1) {
            uint32_t r = (color >> 16) & 0xff, g = (color >> 8) & 0xff, b = color & 0xff, a = (color >> 24) & 0xff;
            color = (a << 24) | (r << 0) | (g << 8) | (b << 16);
        }
        px = (uint32_t *)(M + fb + (uint64_t)y * pitch + (uint64_t)x * 4);
        if (fb + (uint64_t)y * pitch + (uint64_t)x * 4 + 4 <= WAVE_MEM_SIZE) *px = color;
        return 0;
    }
    if (op == LANG_OP_BRIDGE_HAS) {
        uint64_t v = os_has_input() ? 1 : 0;
        set_result(v, TY_INT);
        return v;
    }
    if (op == LANG_OP_BRIDGE_INPUT) {
        uint64_t ev = os_pop_event();
        set_result(ev, TY_INT);
        return ev;
    }
    if (op == LANG_OP_OS_PUMP) {
        os_pump();
        return 0;
    }
    if (op == LANG_OP_FS_LIST) {
        DIR *dir;
        struct dirent *ent;
        uint64_t arr = make_arr();
        path_from_arg(0, path, sizeof(path));
        if (!path[0]) strcpy(path, ".");
        dir = opendir(path);
        if (dir) {
            while ((ent = readdir(dir)) != NULL) {
                if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
                arr_push(arr, make_str(ent->d_name), TY_STR);
            }
            closedir(dir);
        }
        set_result(arr, TY_ARR);
        return arr;
    }
    if (op == LANG_OP_FS_CWD) {
        char cwd[256];
        uint64_t s;
        if (!getcwd(cwd, sizeof(cwd))) cwd[0] = 0;
        s = make_str(cwd);
        set_result(s, TY_STR);
        return s;
    }
    if (op == LANG_OP_FS_READ) {
        FILE *f;
        char *buf;
        long sz;
        uint64_t s;
        path_from_arg(0, path, sizeof(path));
        f = fopen(path, "rb");
        if (!f) {
            s = make_str("");
            set_result(s, TY_STR);
            return s;
        }
        fseek(f, 0, SEEK_END);
        sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz < 0) sz = 0;
        if (sz > 65535) sz = 65535;
        buf = (char *)malloc((size_t)sz + 1);
        if (!buf) {
            fclose(f);
            s = make_str("");
            set_result(s, TY_STR);
            return s;
        }
        if (sz) fread(buf, 1, (size_t)sz, f);
        buf[sz] = 0;
        fclose(f);
        s = make_str_n(buf, (uint64_t)sz);
        free(buf);
        set_result(s, TY_STR);
        return s;
    }
    if (op == LANG_OP_FS_WRITE) {
        FILE *f;
        char body[65536];
        path_from_arg(0, path, sizeof(path));
        body[0] = 0;
        if (nargs > 1) {
            if (arg_tag(1) == TY_STR) copy_wave_str(arg_pay(1), body, sizeof(body));
            else snprintf(body, sizeof(body), "%lld", (long long)arg_int(1));
        }
        f = fopen(path, "wb");
        if (!f) {
            set_result((uint64_t)-1, TY_INT);
            return (uint64_t)-1;
        }
        fwrite(body, 1, strlen(body), f);
        fclose(f);
        set_result(0, TY_INT);
        return 0;
    }
    if (op == LANG_OP_FS_MKDIR) {
        int rc;
        path_from_arg(0, path, sizeof(path));
        rc = mkdir(path, 0755);
        set_result(rc == 0 ? 0 : (uint64_t)-1, TY_INT);
        return rc == 0 ? 0 : (uint64_t)-1;
    }
    if (op == LANG_OP_FS_REMOVE) {
        int rc;
        path_from_arg(0, path, sizeof(path));
        rc = unlink(path);
        if (rc != 0) rc = rmdir(path);
        set_result(rc == 0 ? 0 : (uint64_t)-1, TY_INT);
        return rc == 0 ? 0 : (uint64_t)-1;
    }
    if (op == LANG_OP_FS_CHDIR) {
        int rc;
        path_from_arg(0, path, sizeof(path));
        rc = chdir(path);
        set_result(rc == 0 ? 0 : (uint64_t)-1, TY_INT);
        return rc == 0 ? 0 : (uint64_t)-1;
    }
    if (op == LANG_OP_FS_COPY) {
        FILE *in, *out;
        char dst[256], buf[4096];
        size_t n;
        path_from_arg(0, path, sizeof(path));
        dst[0] = 0;
        if (nargs > 1) {
            uint64_t save_pay = arg_pay(0), save_tag = arg_tag(0);
            *slot(LANG_ARG0) = arg_pay(1);
            *slot(LANG_ARG0 + 8) = arg_tag(1);
            path_from_arg(0, dst, sizeof(dst));
            *slot(LANG_ARG0) = save_pay;
            *slot(LANG_ARG0 + 8) = save_tag;
        }
        in = fopen(path, "rb");
        out = fopen(dst, "wb");
        if (!in || !out) {
            if (in) fclose(in);
            if (out) fclose(out);
            set_result((uint64_t)-1, TY_INT);
            return (uint64_t)-1;
        }
        while ((n = fread(buf, 1, sizeof(buf), in)) > 0) fwrite(buf, 1, n, out);
        fclose(in);
        fclose(out);
        set_result(0, TY_INT);
        return 0;
    }
    if (op == LANG_OP_SYS_PID) {
        uint64_t pid = (uint64_t)getpid();
        set_result(pid, TY_INT);
        return pid;
    }
    if (op == LANG_OP_SYS_RUN) {
        char cmd[512];
        int rc;
        path_from_arg(0, path, sizeof(path));
        snprintf(cmd, sizeof(cmd), "./wave %s", path);
        rc = system(cmd);
        if (rc == -1) rc = 1;
        else rc = WEXITSTATUS(rc);
        set_result((uint64_t)rc, TY_INT);
        return (uint64_t)rc;
    }
    if (op == LANG_OP_SYS_COMPILE) {
        char dst[256], cmd[768];
        int rc;
        path_from_arg(0, path, sizeof(path));
        dst[0] = 0;
        if (nargs > 1) {
            uint64_t save_pay = arg_pay(0), save_tag = arg_tag(0);
            *slot(LANG_ARG0) = arg_pay(1);
            *slot(LANG_ARG0 + 8) = arg_tag(1);
            path_from_arg(0, dst, sizeof(dst));
            *slot(LANG_ARG0) = save_pay;
            *slot(LANG_ARG0 + 8) = save_tag;
        }
        if (!dst[0]) strcpy(dst, "out/a.wave");
        snprintf(cmd, sizeof(cmd), "./wave0 %s -o %s", path, dst);
        rc = system(cmd);
        if (rc != 0) {
            snprintf(cmd, sizeof(cmd), "wave0 %s -o %s", path, dst);
            rc = system(cmd);
        }
        if (rc != 0) {
            snprintf(cmd, sizeof(cmd), "./wave0.exe %s -o %s", path, dst);
            rc = system(cmd);
        }
        if (rc != 0) {
            snprintf(cmd, sizeof(cmd), "wave0.exe %s -o %s", path, dst);
            rc = system(cmd);
        }
        if (rc == -1) rc = 1;
        else rc = WEXITSTATUS(rc);
        set_result((uint64_t)rc, TY_INT);
        return (uint64_t)rc;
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
