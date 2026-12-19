#define _GNU_SOURCE
#include "wave.h"
#include "gpu.h"
#include "fate.h"
#include "tile.h"
#include "lang.h"
#include "os.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>

static uint8_t *g_mem;

static uint32_t rd32(int off) {
    return *(uint32_t *)(g_mem + off);
}

static void wr32(int off, uint32_t v) {
    *(uint32_t *)(g_mem + off) = v;
}

static void os_refresh_time(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    wr32(OS_TIME_TICKS, (uint32_t)((uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec));
    if (rd32(OS_TIME_FREQ) == 0) wr32(OS_TIME_FREQ, 1000000000u);
}

static void die_load(const char *msg) {
    fprintf(stderr, "%s\n", msg);
    exit(1);
}

static uint64_t *gpu_slot(int off) {
    return (uint64_t *)(g_mem + WAVE_GPU_OFF + off);
}

static uint64_t *fate_slot(int off) {
    return (uint64_t *)(g_mem + WAVE_FATE_OFF + off);
}

static uint64_t *tile_slot(int off) {
    return (uint64_t *)(g_mem + WAVE_TILE_OFF + off);
}

static uint64_t *lang_slot(int off) {
    return (uint64_t *)(g_mem + WAVE_LANG_OFF + off);
}

static uint64_t *tile_pool(int idx, int field) {
    return tile_slot(TILE_POOL_BASE + idx * TILE_POOL_STRIDE + field);
}

static void tile_refresh(void) {
    uint64_t used = 0, total = 0;
    int i;
    for (i = 0; i < TILE_POOL_COUNT; i++) {
        used += *tile_pool(i, 0x18);
        total += *tile_pool(i, 0x08);
    }
    *tile_slot(TILE_SLOT_USED) = used;
    *tile_slot(TILE_SLOT_TOTAL) = total;
    *tile_slot(TILE_SLOT_RATIO) = total ? (used * 1000) / total : 0;
}

static int tile_select_pool(void) {
    uint64_t i = *tile_slot(TILE_SLOT_I);
    uint64_t e = *tile_slot(TILE_SLOT_E);
    uint64_t r = *tile_slot(TILE_SLOT_R);
    if (i > 800) return TILE_POOL_BLACKHOLE;
    if (r > 800) return TILE_POOL_MESHBRAIN;
    if (e > 500) return TILE_POOL_BASEFORCE;
    return TILE_POOL_MULTINOVA;
}

static uint64_t tile_alloc_from(int idx, uint64_t size) {
    uint64_t base, psize, bump;
    if (idx < 0 || idx >= TILE_POOL_COUNT) return 0;
    size = (size + 7) & ~7ull;
    if (size == 0) size = 8;
    base = *tile_pool(idx, 0x00);
    psize = *tile_pool(idx, 0x08);
    bump = *tile_pool(idx, 0x10);
    if (bump + size > psize) return 0;
    *tile_pool(idx, 0x10) = bump + size;
    *tile_pool(idx, 0x18) += size;
    tile_refresh();
    return base + bump;
}

uint64_t wave_tile_dispatch(void) {
    uint64_t op = *tile_slot(TILE_SLOT_OP);
    uint64_t size = *tile_slot(TILE_SLOT_SIZE);
    uint64_t addr = *tile_slot(TILE_SLOT_ADDR);
    uint64_t result = 0;
    int i, idx;

    if (op == TILE_OP_ALLOC) {
        idx = tile_select_pool();
        result = tile_alloc_from(idx, size);
        if (!result) {
            for (i = 0; i < TILE_POOL_COUNT; i++) {
                result = tile_alloc_from(i, size);
                if (result) break;
            }
        }
        *tile_slot(TILE_SLOT_RESULT) = result;
        return result;
    }

    if (op == TILE_OP_FREE) {
        for (i = 0; i < TILE_POOL_COUNT; i++) {
            uint64_t base = *tile_pool(i, 0x00);
            uint64_t psize = *tile_pool(i, 0x08);
            uint64_t bump = *tile_pool(i, 0x10);
            uint64_t used = *tile_pool(i, 0x18);
            if (addr >= base && addr < base + psize) {
                if (used >= size) used -= size;
                else used = 0;
                if (addr + ((size + 7) & ~7ull) == base + bump)
                    bump = addr - base;
                *tile_pool(i, 0x10) = bump;
                *tile_pool(i, 0x18) = used;
                break;
            }
        }
        tile_refresh();
        *tile_slot(TILE_SLOT_RESULT) = 0;
        return 0;
    }

    if (op == TILE_OP_COMPACT) {
        for (i = 0; i < TILE_POOL_COUNT; i++) {
            uint64_t bump = *tile_pool(i, 0x10);
            uint64_t used = *tile_pool(i, 0x18);
            if (used < bump) {
                /* LIFO tail only: keep bump, used already tracks live bytes */
            }
        }
        tile_refresh();
        result = *tile_slot(TILE_SLOT_USED);
        *tile_slot(TILE_SLOT_RESULT) = result;
        return result;
    }

    if (op == TILE_OP_ADAPT) {
        tile_refresh();
        return *tile_slot(TILE_SLOT_RATIO);
    }

    return 0;
}

static uint64_t clamp1000(uint64_t v) {
    return v > 1000 ? 1000 : v;
}

uint64_t wave_fate_dispatch(void) {
    uint64_t op = *fate_slot(FATE_SLOT_OP);
    uint64_t on = *fate_slot(FATE_SLOT_ON);
    uint64_t collapsed = *fate_slot(FATE_SLOT_COLLAPSED);
    uint64_t path = *fate_slot(FATE_SLOT_PATH);
    uint64_t ticks = *fate_slot(FATE_SLOT_TICKS);
    uint64_t dt = *fate_slot(FATE_SLOT_DT);
    uint64_t prev_dt = *fate_slot(FATE_SLOT_PREV_DT);
    uint64_t best0 = *fate_slot(FATE_SLOT_BEST0);
    uint64_t best1 = *fate_slot(FATE_SLOT_BEST1);
    uint64_t limit = *fate_slot(FATE_SLOT_LIMIT);
    uint64_t gpu_used = *gpu_slot(GPU_SLOT_USED);
    uint64_t i = *fate_slot(FATE_SLOT_I);
    uint64_t e = *fate_slot(FATE_SLOT_E);
    uint64_t r = *fate_slot(FATE_SLOT_R);
    uint64_t gain = *fate_slot(FATE_SLOT_GAIN);
    uint64_t prev_gain = *fate_slot(FATE_SLOT_PREV_GAIN);
    uint64_t usage;

    if (limit == 0) limit = 100;

    if (op == FATE_OP_OBSERVE) {
        uint32_t display;
        uint32_t input;
        uint32_t w;
        uint32_t h;
        os_refresh_time();
        display = rd32(OS_DISPLAY_READY);
        input = rd32(OS_INPUT_READY);
        w = rd32(OS_DISPLAY_WIDTH);
        h = rd32(OS_DISPLAY_HEIGHT);
        uint64_t pixels = (uint64_t)w * (uint64_t)h;
        uint64_t quality = *fate_slot(FATE_SLOT_QUALITY);
        uint64_t batch = *fate_slot(FATE_SLOT_BATCH);
        uint64_t frame_dt = *fate_slot(FATE_SLOT_DT);
        if (!quality) quality = 1000;
        if (!batch) batch = 1;
        *fate_slot(FATE_SLOT_DISPLAY) = display;
        *fate_slot(FATE_SLOT_INPUT) = input;
        *fate_slot(FATE_SLOT_PIXELS) = pixels;
        *fate_slot(FATE_SLOT_FRAME_DT) = frame_dt;
        if (pixels) {
            i = pixels * 1000 / 4000000;
            if (i > 1000) i = 1000;
        }
        if (input) r = r < 500 ? 500 : r;
        if (frame_dt) {
            uint32_t freq = rd32(OS_TIME_FREQ);
            uint64_t target = freq ? freq / 60 : 1;
            if (frame_dt > target && batch < 64) batch *= 2;
            if (frame_dt * 2 < target && batch > 1) batch /= 2;
            if (frame_dt > target) quality = quality > 100 ? quality - 50 : 50;
            else if (quality < 1000) quality += 20;
        }
        *fate_slot(FATE_SLOT_I) = i;
        *fate_slot(FATE_SLOT_E) = e;
        *fate_slot(FATE_SLOT_R) = r;
        *fate_slot(FATE_SLOT_QUALITY) = quality;
        *fate_slot(FATE_SLOT_BATCH) = batch;
        return pixels;
    }

    if (op == FATE_OP_CHOOSE) {
        if (!on || collapsed) return path;
        if (ticks < 4) path = ticks & 1;
        else {
            if (best0 && best1) path = best1 < best0 ? 1 : 0;
            if (gpu_used || i > 700) path = 1;
        }
        *fate_slot(FATE_SLOT_PATH) = path;
        return path;
    }

    if (op != FATE_OP_TICK) return path;

    ticks++;
    *fate_slot(FATE_SLOT_TICKS) = ticks;
    if (!on) return path;

    if (path == 0) {
        if (!best0 || dt < best0) best0 = dt ? dt : 1;
        *fate_slot(FATE_SLOT_BEST0) = best0;
    } else {
        if (!best1 || dt < best1) best1 = dt ? dt : 1;
        *fate_slot(FATE_SLOT_BEST1) = best1;
    }

    usage = *tile_slot(TILE_SLOT_RATIO);
    if (usage == 0) usage = dt / 64;
    if (gpu_used && usage < 700) usage = 700;
    usage = clamp1000(usage);
    if (usage > 800) {
        *tile_slot(TILE_SLOT_OP) = TILE_OP_ADAPT;
        wave_tile_dispatch();
    }
    *fate_slot(FATE_SLOT_USAGE) = usage;
    *fate_slot(FATE_SLOT_GPU) = gpu_used;

    if (prev_dt && dt < prev_dt) gain = ((prev_dt - dt) * 1000) / prev_dt;
    else gain = 0;
    *fate_slot(FATE_SLOT_GAIN) = gain;

    if (usage > 700) e = clamp1000(e + 100);
    if (ticks > 1) r = clamp1000(r + 50);
    if (gpu_used) i = 1000;
    else if (prev_dt && dt < prev_dt) i = clamp1000(i + 10);
    else if (prev_dt && dt > prev_dt && i > 20) i -= 5;
    *fate_slot(FATE_SLOT_I) = i;
    *fate_slot(FATE_SLOT_E) = e;
    *fate_slot(FATE_SLOT_R) = r;

    if (!collapsed && ticks >= 4 && best0 && best1) {
        int64_t delta = (int64_t)gain - (int64_t)prev_gain;
        if (delta < 50 || usage > limit * 10) {
            collapsed = 1;
            on = 0;
            path = (best1 && (!best0 || best1 < best0)) ? 1 : 0;
            if (gpu_used || i > 700) path = 1;
            *fate_slot(FATE_SLOT_COLLAPSED) = 1;
            *fate_slot(FATE_SLOT_ON) = 0;
            *fate_slot(FATE_SLOT_PATH) = path;
        }
    }

    *fate_slot(FATE_SLOT_PREV_GAIN) = gain;
    *fate_slot(FATE_SLOT_PREV_DT) = dt;
    return path;
}

static int64_t *buf_i64(uint64_t off) {
    return (int64_t *)(g_mem + off);
}

static uint32_t local_from_field(void) {
    uint64_t milles = *gpu_slot(GPU_SLOT_FIELD);
    if (milles > 700) return 512;
    if (milles < 300) return 64;
    return 256;
}

static void cpu_fill(int64_t *a, uint32_t n, int64_t start, int64_t step) {
    for (uint32_t i = 0; i < n; i++) a[i] = start + (int64_t)i * step;
}

static void cpu_binop(uint32_t op, const int64_t *a, const int64_t *b, int64_t *c, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) {
        if (op == GPU_OP_MUL) c[i] = a[i] * b[i];
        else if (op == GPU_OP_SUB) c[i] = a[i] - b[i];
        else c[i] = a[i] + b[i];
    }
}

static int64_t cpu_sum(const int64_t *a, uint32_t n) {
    int64_t s = 0;
    for (uint32_t i = 0; i < n; i++) s += a[i];
    return s;
}

static int64_t cpu_dot(const int64_t *a, const int64_t *b, uint32_t n) {
    int64_t s = 0;
    for (uint32_t i = 0; i < n; i++) s += a[i] * b[i];
    return s;
}

static int write_job(uint32_t op, uint32_t n, uint32_t rules, int64_t start, int64_t step,
                     const int64_t *a, const int64_t *b) {
    mkdir("out", 0755);
    FILE *f = fopen("out/gpu_job.bin", "wb");
    if (!f) return -1;
    GpuJobHdr h;
    memset(&h, 0, sizeof(h));
    memcpy(h.magic, GPU_JOB_MAGIC, 8);
    h.op = op;
    h.n = n;
    h.local = local_from_field();
    h.rules = rules;
    h.start = start;
    h.step = step;
    fwrite(&h, 1, sizeof(h), f);
    if (op != GPU_OP_FILL && a) fwrite(a, 8, n, f);
    if ((op == GPU_OP_ADD || op == GPU_OP_MUL || op == GPU_OP_SUB || op == GPU_OP_DOT) && b)
        fwrite(b, 8, n, f);
    fclose(f);
    return 0;
}

static int read_rsp(GpuRspHdr *rsp, int64_t *c, uint32_t n, int need_vec) {
    FILE *f = fopen("out/gpu_rsp.bin", "rb");
    if (!f) return -1;
    if (fread(rsp, 1, sizeof(*rsp), f) != sizeof(*rsp) || memcmp(rsp->magic, GPU_RSP_MAGIC, 8) != 0) {
        fclose(f);
        return -1;
    }
    if (need_vec && c && n && fread(c, 8, n, f) != n) {
        fclose(f);
        return -1;
    }
    fclose(f);
    return rsp->ok ? 0 : -1;
}

static int run_helper(void) {
    int rc = system("./wave_gpu.exe out/gpu_job.bin out/gpu_rsp.bin </dev/null");
    return rc == 0 ? 0 : -1;
}

static void publish_vec(const int64_t *c, uint32_t n) {
    *gpu_slot(GPU_SLOT_C0) = n ? (uint64_t)c[0] : 0;
    *gpu_slot(GPU_SLOT_C1) = n > 1 ? (uint64_t)c[1] : 0;
    *gpu_slot(GPU_SLOT_CLAST) = n ? (uint64_t)c[n - 1] : 0;
    *gpu_slot(GPU_SLOT_RESULT) = *gpu_slot(GPU_SLOT_CLAST);
}

void wave_gpu_dispatch(void) {
    uint32_t op = (uint32_t)*gpu_slot(GPU_SLOT_OP);
    uint32_t n = (uint32_t)*gpu_slot(GPU_SLOT_N);
    uint32_t rules = (uint32_t)*gpu_slot(GPU_SLOT_RULES);
    uint64_t on = *gpu_slot(GPU_SLOT_ON);
    int64_t start = (int64_t)*gpu_slot(GPU_SLOT_START);
    int64_t step = (int64_t)*gpu_slot(GPU_SLOT_STEP);
    uint64_t aoff = *gpu_slot(GPU_SLOT_A);
    uint64_t boff = *gpu_slot(GPU_SLOT_B);
    uint64_t coff = *gpu_slot(GPU_SLOT_C);
    *gpu_slot(GPU_SLOT_USED) = 0;

    if (n > 65536) n = 65536;

    int64_t *tmp_a = calloc(n ? n : 1, 8);
    int64_t *tmp_b = calloc(n ? n : 1, 8);
    int64_t *tmp_c = calloc(n ? n : 1, 8);
    if (!tmp_a || !tmp_b || !tmp_c) die_load("gpu oom");

    uint32_t job_op = op;
    if (op == GPU_OP_RULE) {
        uint64_t rop = aoff;
        if ((rules & RULE_ORBITAL) && (rules & RULE_ENTROPY) && !(rules & RULE_GRAVITATIONAL)) {
            job_op = rop == 1 ? GPU_OP_MUL : (rop == 2 ? GPU_OP_SUB : GPU_OP_ADD);
            cpu_fill(tmp_a, n, 0, 1);
            cpu_fill(tmp_b, n, 0, 2);
        } else if ((rules & RULE_ENTROPY) && (rules & RULE_GRAVITATIONAL)) {
            job_op = GPU_OP_DOT;
            cpu_fill(tmp_a, n, 1, 1);
            cpu_fill(tmp_b, n, 1, 1);
        } else {
            job_op = GPU_OP_SUM;
            cpu_fill(tmp_a, n, 0, 1);
        }
    } else if (op == GPU_OP_FILL) {
        /* start/step already set */
    } else {
        if (aoff + (uint64_t)n * 8 > WAVE_MEM_SIZE) die_load("gpu buf a");
        memcpy(tmp_a, buf_i64(aoff), (size_t)n * 8);
        if (op == GPU_OP_ADD || op == GPU_OP_MUL || op == GPU_OP_SUB || op == GPU_OP_DOT) {
            if (boff + (uint64_t)n * 8 > WAVE_MEM_SIZE) die_load("gpu buf b");
            memcpy(tmp_b, buf_i64(boff), (size_t)n * 8);
        }
    }

    int used = 0;
    GpuRspHdr rsp;
    memset(&rsp, 0, sizeof(rsp));
    if (on && write_job(job_op, n, rules, start, step, tmp_a, tmp_b) == 0 &&
        run_helper() == 0 &&
        read_rsp(&rsp, tmp_c, n, job_op == GPU_OP_FILL || job_op == GPU_OP_ADD ||
                                   job_op == GPU_OP_MUL || job_op == GPU_OP_SUB) == 0) {
        used = 1;
        if (job_op == GPU_OP_SUM || job_op == GPU_OP_DOT) {
            *gpu_slot(GPU_SLOT_RESULT) = (uint64_t)rsp.result;
        } else {
            if (op != GPU_OP_RULE) {
                if (coff + (uint64_t)n * 8 > WAVE_MEM_SIZE && op != GPU_OP_FILL) die_load("gpu buf c");
                uint64_t dst = op == GPU_OP_FILL ? aoff : coff;
                if (dst + (uint64_t)n * 8 > WAVE_MEM_SIZE) die_load("gpu buf dst");
                memcpy(buf_i64(dst), tmp_c, (size_t)n * 8);
            }
            publish_vec(tmp_c, n);
            if (job_op == GPU_OP_SUM || job_op == GPU_OP_DOT) *gpu_slot(GPU_SLOT_RESULT) = (uint64_t)rsp.result;
        }
    }

    if (!used) {
        if (job_op == GPU_OP_FILL) {
            cpu_fill(tmp_c, n, start, step);
            if (aoff + (uint64_t)n * 8 > WAVE_MEM_SIZE) die_load("gpu buf fill");
            memcpy(buf_i64(aoff), tmp_c, (size_t)n * 8);
            publish_vec(tmp_c, n);
        } else if (job_op == GPU_OP_ADD || job_op == GPU_OP_MUL || job_op == GPU_OP_SUB) {
            cpu_binop(job_op, tmp_a, tmp_b, tmp_c, n);
            if (op != GPU_OP_RULE) {
                if (coff + (uint64_t)n * 8 > WAVE_MEM_SIZE) die_load("gpu buf c");
                memcpy(buf_i64(coff), tmp_c, (size_t)n * 8);
            }
            publish_vec(tmp_c, n);
        } else if (job_op == GPU_OP_DOT) {
            *gpu_slot(GPU_SLOT_RESULT) = (uint64_t)cpu_dot(tmp_a, tmp_b, n);
        } else {
            *gpu_slot(GPU_SLOT_RESULT) = (uint64_t)cpu_sum(tmp_a, n);
        }
    }

    *gpu_slot(GPU_SLOT_USED) = (uint64_t)used;
    free(tmp_a);
    free(tmp_b);
    free(tmp_c);
}

void wave_os_refresh(void) {
    os_refresh_time();
}

static void os_boot(void) {
    memset(g_mem, 0, WAVE_OS_RESERVE);
    wr32(OS_INPUT_BUFFER, OS_INPUT_QUEUE);
    wr32(OS_INPUT_HEAD, 0);
    wr32(OS_INPUT_TAIL, 0);
    wr32(OS_INPUT_READY, 1);
    os_refresh_time();
    wr32(OS_TIME_FREQ, 1000000000u);
    wr32(OS_PLATFORM_ID, OS_PLATFORM_LINUX);
    wr32(OS_SYSCALL_BASE, 0);
    wr32(OS_COMPAT_FLAGS, OS_COMPAT_INPUT | OS_COMPAT_TIME | OS_COMPAT_STORAGE);
    *(uint64_t *)(g_mem + OS_REFRESH_FN) = (uint64_t)(uintptr_t)wave_os_refresh;
}

extern uint64_t wave_lang_dispatch(void);

int main(int argc, char **argv) {
    if (argc < 2) die_load("usage: wave program.wave [args...]");

    FILE *fp = fopen(argv[1], "rb");
    if (!fp) die_load("cannot open wave file");
    if (fseek(fp, 0, SEEK_END) != 0) die_load("cannot size wave file");
    long sz = ftell(fp);
    if (sz < WAVE_FILE_HDR) die_load("truncated wave file");
    rewind(fp);
    uint8_t *file = malloc((size_t)sz);
    if (!file) die_load("out of memory");
    if (fread(file, 1, (size_t)sz, fp) != (size_t)sz) die_load("cannot read wave file");
    fclose(fp);

    if (memcmp(file, "WAVE", 4) != 0) die_load("not a wave file");
    if (file[4] != WAVE_FILE_VER) die_load("unsupported wave version");
    uint16_t entry = (uint16_t)file[6] | ((uint16_t)file[7] << 8);
    if (entry < WAVE_FILE_HDR || entry > (uint16_t)sz) die_load("bad wave entry");

    size_t payload = (size_t)sz - WAVE_FILE_HDR;
    size_t map_len = (payload + 0xfffu) & ~0xfffu;
    if (map_len == 0) map_len = 0x1000;
    void *code = mmap((void *)(uintptr_t)WAVE_CODE_BASE, map_len,
                      PROT_READ | PROT_WRITE | PROT_EXEC,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (code == MAP_FAILED) die_load("cannot map wave code");
    memcpy(code, file + WAVE_FILE_HDR, payload);

    void *mem = mmap((void *)(uintptr_t)WAVE_MEM_BASE, WAVE_MEM_SIZE,
                     PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (mem == MAP_FAILED) die_load("cannot map wave memory");
    g_mem = (uint8_t *)mem;
    os_boot();
    *gpu_slot(GPU_SLOT_DISPATCH) = (uint64_t)(uintptr_t)wave_gpu_dispatch;
    *gpu_slot(GPU_SLOT_READY) = 1;
    *fate_slot(FATE_SLOT_DISPATCH) = (uint64_t)(uintptr_t)wave_fate_dispatch;
    *fate_slot(FATE_SLOT_READY) = 1;
    *tile_slot(TILE_SLOT_DISPATCH) = (uint64_t)(uintptr_t)wave_tile_dispatch;
    *tile_slot(TILE_SLOT_READY) = 1;
    *lang_slot(LANG_SLOT_DISPATCH) = (uint64_t)(uintptr_t)wave_lang_dispatch;
    *lang_slot(LANG_SLOT_READY) = 1;

    int wargc = argc - 1;
    char **wargv = argv + 1;
    size_t slots = (size_t)wargc + 3;
    size_t frame = ((slots * 8 + 15) & ~15u);
    size_t stack_sz = 1u << 20;
    uint8_t *stack_mem = mmap(NULL, stack_sz, PROT_READ | PROT_WRITE,
                              MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (stack_mem == MAP_FAILED) die_load("cannot map wave stack");
    uint64_t *stack = (uint64_t *)(stack_mem + stack_sz - frame);
    stack[0] = (uint64_t)wargc;
    for (int i = 0; i < wargc; i++) stack[1 + i] = (uint64_t)(uintptr_t)wargv[i];
    stack[1 + wargc] = 0;
    stack[2 + wargc] = 0;

    uintptr_t start = WAVE_CODE_BASE + (uintptr_t)(entry - WAVE_FILE_HDR);
    __asm__ volatile(
        "mov %0, %%rsp\n"
        "jmp *%1\n"
        :
        : "r"(stack), "r"(start)
        : "memory");
    return 0;
}
