/* Freestanding Val kernel. Hosts a Wave payload after the BIOS boot. */

#include "../gpu.h"
#include "../gpu_drv.h"
#include "../gpu_rule.h"

#include <stdint.h>
#include <stddef.h>

#define MEM_BASE     0x600000ull
#define CODE_BASE    0x401000ull
#define MEM_SIZE     (1u << 20)
#define OS_RESERVE   0x4000

#define GPU_OFF      0xE0000ull
#define FATE_OFF     0xD8000ull
#define TILE_OFF     0xD9000ull
#define LANG_OFF     0xDA000ull

static uint8_t *M = (uint8_t *)(uintptr_t)MEM_BASE;

void *memset(void *d, int c, size_t n);
void *memcpy(void *d, const void *s, size_t n);

static void *kmemset(void *d, int c, size_t n) {
    uint8_t *p = d;
    while (n--) *p++ = (uint8_t)c;
    return d;
}
void *memset(void *d, int c, size_t n) { return kmemset(d, c, n); }
static void *kmemcpy(void *d, const void *s, size_t n) {
    uint8_t *a = d;
    const uint8_t *b = s;
    while (n--) *a++ = *b++;
    return d;
}
void *memcpy(void *d, const void *s, size_t n) { return kmemcpy(d, s, n); }
static size_t kstrlen(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}
static int kstrcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}
static void kstrcpy(char *d, const char *s) {
    while ((*d++ = *s++)) {}
}

static uint32_t rd32(uint64_t off) { return *(uint32_t *)(M + off); }
static void wr32(uint64_t off, uint32_t v) { *(uint32_t *)(M + off) = v; }
static uint64_t *slot64(uint64_t off) { return (uint64_t *)(M + off); }

static inline void outb(uint16_t p, uint8_t v) {
    __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(p));
}
static inline uint8_t inb(uint16_t p) {
    uint8_t v;
    __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(p));
    return v;
}
static inline void outw(uint16_t p, uint16_t v) {
    __asm__ volatile("outw %0, %1" : : "a"(v), "Nd"(p));
}
static inline uint16_t inw(uint16_t p) {
    uint16_t v;
    __asm__ volatile("inw %1, %0" : "=a"(v) : "Nd"(p));
    return v;
}
static inline void outl(uint16_t p, uint32_t v) {
    __asm__ volatile("outl %0, %1" : : "a"(v), "Nd"(p));
}
static inline uint32_t inl(uint16_t p) {
    uint32_t v;
    __asm__ volatile("inl %1, %0" : "=a"(v) : "Nd"(p));
    return v;
}
static inline uint64_t rdtsc(void) {
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}
static inline void wrmsr(uint32_t msr, uint64_t v) {
    __asm__ volatile("wrmsr" : : "c"(msr), "a"((uint32_t)v), "d"((uint32_t)(v >> 32)));
}
static inline uint64_t rdmsr(uint32_t msr) {
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | lo;
}

void serial_putc(char c) {
    while ((inb(0x3FD) & 0x20) == 0) {}
    outb(0x3F8, (uint8_t)c);
}
void serial_write(const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '\n') serial_putc('\r');
        serial_putc(s[i]);
    }
}

static uint32_t g_gpu_vendor;
static uint32_t g_gpu_device;
static uint32_t g_gpu_backend = GPU_BACKEND_CPU;
static uint64_t g_gpu_vram;
static int g_gpu_ready;

static void serial_hex16(uint32_t v) {
    char buf[4];
    int i;
    for (i = 3; i >= 0; i--) {
        uint32_t d = (v >> (i * 4)) & 15u;
        buf[3 - i] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
    }
    serial_write(buf, 4);
}

static uint64_t boot_tsc;
static uint64_t g_tsc_hz = 2000000ull;
static void time_refresh(void) {
    uint64_t dt = rdtsc() - boot_tsc;
    /* QEMU TSC is close to host; publish milliseconds. */
    uint32_t ms = (uint32_t)(dt / (g_tsc_hz / 1000ull ? g_tsc_hz / 1000ull : 2000000ull));
    wr32(0x3000, ms);
    wr32(0x3004, 1000);
}

void wave_os_refresh(void) {
    time_refresh();
}

/* ---- Tile ---- */
static uint64_t *tile_slot(int off) { return slot64(TILE_OFF + (uint64_t)off); }
static uint64_t *tile_pool(int idx, int field) {
    return tile_slot(0x80 + idx * 0x20 + field);
}
static void tile_refresh(void) {
    uint64_t used = 0, total = 0;
    for (int i = 0; i < 4; i++) {
        used += *tile_pool(i, 0x18);
        total += *tile_pool(i, 0x08);
    }
    *tile_slot(0x38) = used;
    *tile_slot(0x40) = total;
    *tile_slot(0x48) = total ? (used * 1000) / total : 0;
}
static int tile_select_pool(void) {
    uint64_t i = *tile_slot(0x68);
    uint64_t e = *tile_slot(0x70);
    uint64_t r = *tile_slot(0x78);
    if (i > 800) return 0;
    if (r > 800) return 1;
    if (e > 500) return 3;
    return 2;
}
static uint64_t tile_alloc_from(int idx, uint64_t size) {
    size = (size + 7) & ~7ull;
    if (size == 0) size = 8;
    uint64_t base = *tile_pool(idx, 0x00);
    uint64_t psize = *tile_pool(idx, 0x08);
    uint64_t bump = *tile_pool(idx, 0x10);
    if (bump + size > psize) return 0;
    *tile_pool(idx, 0x10) = bump + size;
    *tile_pool(idx, 0x18) += size;
    tile_refresh();
    return base + bump;
}
uint64_t wave_tile_dispatch(void) {
    uint64_t op = *tile_slot(0x18);
    uint64_t size = *tile_slot(0x20);
    uint64_t addr = *tile_slot(0x28);
    uint64_t result = 0;
    if (op == 1) {
        int idx = tile_select_pool();
        result = tile_alloc_from(idx, size);
        if (!result) {
            for (int i = 0; i < 4; i++) {
                result = tile_alloc_from(i, size);
                if (result) break;
            }
        }
        *tile_slot(0x30) = result;
        return result;
    }
    if (op == 2) {
        for (int i = 0; i < 4; i++) {
            uint64_t base = *tile_pool(i, 0x00);
            uint64_t psize = *tile_pool(i, 0x08);
            uint64_t bump = *tile_pool(i, 0x10);
            uint64_t used = *tile_pool(i, 0x18);
            if (addr >= base && addr < base + psize) {
                used = used >= size ? used - size : 0;
                if (addr + ((size + 7) & ~7ull) == base + bump) bump = addr - base;
                *tile_pool(i, 0x10) = bump;
                *tile_pool(i, 0x18) = used;
                break;
            }
        }
        tile_refresh();
        *tile_slot(0x30) = 0;
        return 0;
    }
    if (op == 3) {
        tile_refresh();
        *tile_slot(0x30) = *tile_slot(0x38);
        return *tile_slot(0x38);
    }
    tile_refresh();
    *tile_slot(0x30) = *tile_slot(0x38);
    return *tile_slot(0x38);
}

/* ---- Fate ---- */
static uint64_t *fate_slot(int off) { return slot64(FATE_OFF + (uint64_t)off); }
static uint64_t clamp1000(uint64_t v) { return v > 1000 ? 1000 : v; }
uint64_t wave_fate_dispatch(void) {
    uint64_t op = *fate_slot(0x98);
    uint64_t path = *fate_slot(0x28);
    if (op == 3) {
        time_refresh();
        uint32_t display = rd32(0x1014);
        uint32_t input = rd32(0x200C);
        uint32_t w = rd32(0x1004);
        uint32_t h = rd32(0x1008);
        uint64_t pixels = (uint64_t)w * (uint64_t)h;
        uint64_t quality = *fate_slot(0xC0);
        uint64_t batch = *fate_slot(0xC8);
        uint64_t i = *fate_slot(0x58);
        uint64_t e = *fate_slot(0x60);
        uint64_t r = *fate_slot(0x68);
        if (!quality) quality = 1000;
        if (!batch) batch = 1;
        *fate_slot(0xA8) = display;
        *fate_slot(0xB0) = input;
        *fate_slot(0xB8) = pixels;
        if (pixels) {
            i = pixels * 1000 / 4000000;
            if (i > 1000) i = 1000;
        }
        if (input) r = r < 500 ? 500 : r;
        *fate_slot(0x58) = i;
        *fate_slot(0x60) = e;
        *fate_slot(0x68) = r;
        *fate_slot(0xC0) = quality;
        *fate_slot(0xC8) = batch;
        return pixels;
    }
    if (op == 2) {
        uint64_t on = *fate_slot(0x18);
        uint64_t collapsed = *fate_slot(0x20);
        uint64_t ticks = *fate_slot(0x30);
        uint64_t best0 = *fate_slot(0x48);
        uint64_t best1 = *fate_slot(0x50);
        uint64_t gpu_used = *slot64(GPU_OFF + 0x60) | *slot64(GPU_OFF + GPU_SLOT_FWUSED);
        uint64_t i = *fate_slot(0x58);
        if (!on || collapsed) return path;
        if (ticks < 4) path = ticks & 1;
        else {
            if (best0 && best1) path = best1 < best0 ? 1 : 0;
            if (gpu_used || i > 700) path = 1;
        }
        *fate_slot(0x28) = path;
        return path;
    }
    if (op != 1) return path;
    uint64_t ticks = *fate_slot(0x30) + 1;
    *fate_slot(0x30) = ticks;
    if (!*fate_slot(0x18)) return path;
    uint64_t dt = *fate_slot(0x38);
    uint64_t prev_dt = *fate_slot(0x40);
    if (path == 0) {
        uint64_t best0 = *fate_slot(0x48);
        if (!best0 || dt < best0) best0 = dt ? dt : 1;
        *fate_slot(0x48) = best0;
    } else {
        uint64_t best1 = *fate_slot(0x50);
        if (!best1 || dt < best1) best1 = dt ? dt : 1;
        *fate_slot(0x50) = best1;
    }
    uint64_t usage = *tile_slot(0x48);
    if (usage == 0) usage = dt / 64;
    usage = clamp1000(usage);
    *fate_slot(0x88) = usage;
    uint64_t gain = 0;
    if (prev_dt && dt < prev_dt) gain = ((prev_dt - dt) * 1000) / prev_dt;
    *fate_slot(0x78) = gain;
    uint64_t i = *fate_slot(0x58);
    uint64_t e = *fate_slot(0x60);
    uint64_t r = *fate_slot(0x68);
    if (usage > 700) e = clamp1000(e + 100);
    if (ticks > 1) r = clamp1000(r + 50);
    if (*slot64(GPU_OFF + 0x60) | *slot64(GPU_OFF + GPU_SLOT_FWUSED)) i = 1000;
    else if (prev_dt && dt < prev_dt) i = clamp1000(i + 10);
    else if (prev_dt && dt > prev_dt && i > 20) i -= 5;
    *fate_slot(0x58) = i;
    *fate_slot(0x60) = e;
    *fate_slot(0x68) = r;
    uint64_t limit = *fate_slot(0x70);
    if (limit == 0) limit = 100;
    if (!*fate_slot(0x20) && ticks >= 4 && *fate_slot(0x48) && *fate_slot(0x50)) {
        int64_t delta = (int64_t)gain - (int64_t)*fate_slot(0xA0);
        if (delta < 50 || usage > limit * 10) {
            *fate_slot(0x20) = 1;
            *fate_slot(0x18) = 0;
            path = (*fate_slot(0x50) && (!*fate_slot(0x48) || *fate_slot(0x50) < *fate_slot(0x48))) ? 1 : 0;
            *fate_slot(0x28) = path;
        }
    }
    *fate_slot(0xA0) = gain;
    *fate_slot(0x40) = dt;
    return path;
}

/* ---- GPU: PCI device owned by Val, CUDA or CPU ---- */
static int64_t *gpu_a = (int64_t *)(uintptr_t)0xA00000ull;
static int64_t *gpu_b = (int64_t *)(uintptr_t)0xA80000ull;
static int64_t *gpu_c = (int64_t *)(uintptr_t)0xB00000ull;

static int64_t *wave_i64(uint64_t off) {
    return (int64_t *)(M + off);
}

static void gpu_publish_vec(const int64_t *c, uint32_t n) {
    *slot64(GPU_OFF + GPU_SLOT_C0) = n ? (uint64_t)c[0] : 0;
    *slot64(GPU_OFF + GPU_SLOT_C1) = n > 1 ? (uint64_t)c[1] : 0;
    *slot64(GPU_OFF + GPU_SLOT_CLAST) = n ? (uint64_t)c[n - 1] : 0;
    *slot64(GPU_OFF + GPU_SLOT_RESULT) = *slot64(GPU_OFF + GPU_SLOT_CLAST);
}

uint32_t pci_read(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off) {
    uint32_t addr = 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)slot << 11) |
                    ((uint32_t)func << 8) | (off & 0xFCu);
    outl(0xCF8, addr);
    return inl(0xCFC);
}

uint32_t mmio_r32(uint64_t addr);
void mmio_w32(uint64_t addr, uint32_t v);
uint64_t mmio_r64(uint64_t addr);
void mmio_w64(uint64_t addr, uint64_t v);
void pci_write(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off, uint32_t v) {
    uint32_t addr = 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)slot << 11) |
                    ((uint32_t)func << 8) | (off & 0xFCu);
    outl(0xCF8, addr);
    outl(0xCFC, v);
}

static uint64_t pci_bar_size(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off) {
    uint32_t orig = pci_read(bus, slot, func, off);
    uint32_t mask;
    if (orig & 1u) return 0;
    pci_write(bus, slot, func, off, 0xFFFFFFFFu);
    mask = pci_read(bus, slot, func, off);
    pci_write(bus, slot, func, off, orig);
    mask &= 0xFFFFFFF0u;
    if (!mask) return 0;
    return (uint64_t)(~mask + 1u);
}

static int g_gl_ready;
static int g_gl_vx, g_gl_vy, g_gl_vw, g_gl_vh;

static void gpu_publish_iface(void) {
    *slot64(GPU_OFF + GPU_SLOT_VENDOR) = g_gpu_vendor;
    *slot64(GPU_OFF + GPU_SLOT_DEVICE) = g_gpu_device;
    *slot64(GPU_OFF + GPU_SLOT_BACKEND) = g_gpu_ready ? g_gpu_backend : GPU_BACKEND_COMPUTE;
    *slot64(GPU_OFF + GPU_SLOT_VRAM) = g_gpu_vram;
    *slot64(GPU_OFF + GPU_SLOT_UNITS) = g_gpu_ready ? 0 : 1;
    *slot64(GPU_OFF + GPU_SLOT_DEVREADY) = (uint64_t)g_gpu_ready;
    *slot64(GPU_OFF + GPU_SLOT_DISPLAY) = g_gl_ready ? GPU_DISPLAY_GL : (rd32(0x1014) ? GPU_DISPLAY_VBE : GPU_DISPLAY_NONE);
    *slot64(GPU_OFF + GPU_SLOT_CAPS) = GPU_CAP_COMPUTE | (rd32(0x1014) ? (GPU_CAP_DISPLAY | GPU_CAP_GL) : 0);
    *slot64(GPU_OFF + GPU_SLOT_GLREADY) = (uint64_t)g_gl_ready;
}

static void vbe_put(int x, int y, uint32_t color) {
    uint32_t fb = rd32(0x1000);
    uint32_t w = rd32(0x1004);
    uint32_t h = rd32(0x1008);
    uint32_t pitch = rd32(0x100C);
    uint32_t format = rd32(0x1010);
    uint8_t *p;
    if (!fb || x < 0 || y < 0 || (uint32_t)x >= w || (uint32_t)y >= h) return;
    p = (uint8_t *)(uintptr_t)(fb + (uint32_t)y * pitch);
    if (format == 0) {
        *(uint32_t *)(p + x * 4) = color;
    } else {
        p[x * 3] = (uint8_t)(color & 0xff);
        p[x * 3 + 1] = (uint8_t)((color >> 8) & 0xff);
        p[x * 3 + 2] = (uint8_t)((color >> 16) & 0xff);
    }
}

static void gl_init_vbe(void) {
    if (!rd32(0x1014)) return;
    g_gl_ready = 1;
    g_gl_vx = 0;
    g_gl_vy = 0;
    g_gl_vw = (int)rd32(0x1004);
    g_gl_vh = (int)rd32(0x1008);
}

static void gpu_fw_mark(void) {
    *slot64(GPU_OFF + GPU_SLOT_FWUSED) = 1;
}

static void gl_fill_span(uint32_t *dst, uint32_t n, uint32_t color) {
    uint32_t local = gpu_rule_local(n, *slot64(GPU_OFF + GPU_SLOT_FIELD));
    gpu_compute_fill32(dst, n, color, local);
    gpu_fw_mark();
}

static void gl_clear_vbe(uint32_t color) {
    uint32_t fb = rd32(0x1000);
    uint32_t w = rd32(0x1004);
    uint32_t h = rd32(0x1008);
    uint32_t pitch = rd32(0x100C);
    uint32_t format = rd32(0x1010);
    uint32_t y;
    if (fb && format == 0 && pitch == w * 4u) {
        gl_fill_span((uint32_t *)(uintptr_t)fb, w * h, color);
        return;
    }
    for (y = 0; y < h; y++) {
        uint32_t x;
        if (fb && format == 0 && pitch) {
            gl_fill_span((uint32_t *)(uintptr_t)(fb + y * pitch), w, color);
        } else {
            for (x = 0; x < w; x++) vbe_put((int)x, (int)y, color);
        }
    }
}

static void gl_rect_vbe(int x, int y, int w, int h, uint32_t color) {
    int r, c;
    uint32_t fb = rd32(0x1000);
    uint32_t pitch = rd32(0x100C);
    uint32_t format = rd32(0x1010);
    uint32_t fw = rd32(0x1004);
    uint32_t fh = rd32(0x1008);
    for (r = 0; r < h; r++) {
        int py = g_gl_vy + y + r;
        int px = g_gl_vx + x;
        if (fb && format == 0 && pitch && py >= 0 && (uint32_t)py < fh && px >= 0 && w > 0 &&
            (uint32_t)(px + w) <= fw) {
            gl_fill_span((uint32_t *)(uintptr_t)(fb + (uint32_t)py * pitch + (uint32_t)px * 4u),
                         (uint32_t)w, color);
        } else {
            for (c = 0; c < w; c++) vbe_put(px + c, py, color);
        }
    }
}

static int gpu_bind_cuda(uint8_t bus, uint8_t slot, uint8_t func) {
    uint32_t cmd = pci_read(bus, slot, func, 0x04);
    uint64_t bar0;
    (void)func;
    pci_write(bus, slot, func, 0x04, cmd | 0x6u);
    bar0 = pci_bar_size(bus, slot, func, 0x10);
    if (bar0) g_gpu_vram = bar0;
    {
        uint32_t lo = pci_read(bus, slot, func, 0x10);
        uint64_t mmio = lo & ~0xFull;
        uint32_t boot0;
        if ((lo & 6u) == 4u) mmio |= (uint64_t)pci_read(bus, slot, func, 0x14) << 32;
        if (!mmio) return -1;
        boot0 = mmio_r32(mmio);
        wr32(0x3078, boot0 && boot0 != 0xFFFFFFFFu ? 1u : 0u);
        /* Registers respond, but CUDA launch still needs a Val NVIDIA path.
           Compute stays the independent backend until that path exists. */
        (void)boot0;
    }
    return -1;
}
int nvidia_bind(void) { return rd32(0x3078) ? 1 : 0; }

static void gpu_probe(void) {
    uint8_t bus, slot, func;
    g_gpu_vendor = 0;
    g_gpu_device = 0;
    g_gpu_backend = GPU_BACKEND_CPU;
    g_gpu_vram = 0;
    g_gpu_ready = 0;
    for (bus = 0; bus < 8; bus++) {
        for (slot = 0; slot < 32; slot++) {
            for (func = 0; func < 8; func++) {
                uint32_t id = pci_read(bus, slot, func, 0x00);
                uint32_t cls;
                uint16_t vendor, device;
                uint8_t base;
                if (id == 0xFFFFFFFFu) {
                    if (func == 0) break;
                    continue;
                }
                vendor = (uint16_t)id;
                device = (uint16_t)(id >> 16);
                cls = pci_read(bus, slot, func, 0x08);
                base = (uint8_t)(cls >> 24);
                if (base != 0x03 && vendor != 0x10DE) {
                    if (func == 0 && ((pci_read(bus, slot, 0, 0x0C) >> 16) & 0x80u) == 0) break;
                    continue;
                }
                if (!g_gpu_vendor || vendor == 0x10DE) {
                    g_gpu_vendor = vendor;
                    g_gpu_device = device;
                    g_gpu_vram = pci_bar_size(bus, slot, func, 0x10);
                    if (vendor == 0x10DE && gpu_bind_cuda(bus, slot, func) == 0) {
                        g_gpu_backend = GPU_BACKEND_CUDA;
                        g_gpu_ready = 1;
                    }
                }
                if (func == 0 && ((pci_read(bus, slot, 0, 0x0C) >> 16) & 0x80u) == 0) break;
            }
        }
    }
}

uint64_t wave_gpu_dispatch(void) {
    uint32_t op = (uint32_t)*slot64(GPU_OFF + GPU_SLOT_OP);
    uint32_t n = (uint32_t)*slot64(GPU_OFF + GPU_SLOT_N);
    uint32_t rules = (uint32_t)*slot64(GPU_OFF + GPU_SLOT_RULES);
    int64_t start = (int64_t)*slot64(GPU_OFF + GPU_SLOT_START);
    int64_t step = (int64_t)*slot64(GPU_OFF + GPU_SLOT_STEP);
    uint64_t aoff = *slot64(GPU_OFF + GPU_SLOT_A);
    uint64_t boff = *slot64(GPU_OFF + GPU_SLOT_B);
    uint64_t coff = *slot64(GPU_OFF + GPU_SLOT_C);
    uint32_t job = op;
    int used = 0;
    if (n > 65536u) n = 65536u;
    *slot64(GPU_OFF + GPU_SLOT_USED) = 0;
    if (op == GPU_OP_PROBE) {
        gpu_probe();
        gpu_publish_iface();
        return *slot64(GPU_OFF + GPU_SLOT_DEVREADY);
    }

    if (op == GPU_OP_RULE) {
        uint64_t rop = aoff;
        job = gpu_rule_job(rules, rop);
        gpu_rule_fill_inputs(job, n, gpu_a, gpu_b);
    } else if (op != GPU_OP_FILL && op != GPU_OP_PIXFILL) {
        if (aoff + (uint64_t)n * 8 <= MEM_SIZE) kmemcpy(gpu_a, wave_i64(aoff), (size_t)n * 8);
        if ((op == GPU_OP_ADD || op == GPU_OP_MUL || op == GPU_OP_SUB || op == GPU_OP_DOT) &&
            boff + (uint64_t)n * 8 <= MEM_SIZE)
            kmemcpy(gpu_b, wave_i64(boff), (size_t)n * 8);
    }

    if (!used) {
        int64_t result = 0;
        uint32_t local = gpu_rule_local(n, *slot64(GPU_OFF + GPU_SLOT_FIELD));
        if (job == GPU_OP_PIXFILL) {
            if (aoff + (uint64_t)n * 4 <= MEM_SIZE)
                gpu_compute_fill32((uint32_t *)(M + aoff), n, (uint32_t)start, local);
            *slot64(GPU_OFF + GPU_SLOT_RESULT) = (uint64_t)start;
        } else {
            gpu_compute_run(job, n, local, start, step, gpu_a, gpu_b, gpu_c, &result);
            if (job == GPU_OP_FILL) {
                if (aoff + (uint64_t)n * 8 <= MEM_SIZE) kmemcpy(wave_i64(aoff), gpu_c, (size_t)n * 8);
                gpu_publish_vec(gpu_c, n);
            } else if (job == GPU_OP_ADD || job == GPU_OP_MUL || job == GPU_OP_SUB) {
                if (op != GPU_OP_RULE && coff + (uint64_t)n * 8 <= MEM_SIZE)
                    kmemcpy(wave_i64(coff), gpu_c, (size_t)n * 8);
                gpu_publish_vec(gpu_c, n);
            } else {
                *slot64(GPU_OFF + GPU_SLOT_RESULT) = (uint64_t)result;
            }
        }
    }

    *slot64(GPU_OFF + GPU_SLOT_USED) = 1;
    return *slot64(GPU_OFF + GPU_SLOT_RESULT);
}

/* ---- ATA disk + VALVOL2 Fate container volume. ---- */
#define FS_MAX 128
#define FS_CAP 262144
#define FS_DATA_BASE 0xC00000ull
#define FS_BOUNCE    0xF00000ull
#define VOL_META     256
#define VOL_SUPER    1
#define VOL_NODES    ((FS_MAX * VOL_META) / 512)
#define VOL_DATA     16384
#define VOL_EXTENT   8
#define CT_USED      0
#define CT_ID        4
#define CT_PARENT    8
#define CT_TYPE      12
#define CT_FLAGS     16
#define CT_PERM      20
#define CT_OWNER     24
#define CT_SIZE      28
#define CT_POOL      32
#define CT_MEDIUM    36
#define CT_IMPORT    40
#define CT_HITS      44
#define CT_WRITES    48
#define CT_LBA       52
#define CT_SECS      56
#define CT_NAME      64
#define CT_PATH      128
#define FL_PRESERVE  1
#define FL_PENDING   2
typedef struct {
    char path[96];
    char name[64];
    uint8_t *data;
    uint32_t size;
    uint32_t id;
    uint32_t parent;
    uint32_t flags;
    uint32_t perm;
    uint32_t owner;
    uint32_t pool;
    uint32_t medium;
    uint32_t importance;
    uint32_t hits;
    uint32_t writes;
    uint32_t extent_lba;
    uint32_t extent_secs;
    int dir;
    int used;
    int dirty;
    int loaded;
} FsNode;
static FsNode fs[FS_MAX];
static char cwd[96] = "/";
static int g_disk_ready;
static int g_disk_backend;
int blk_probe(void);
int blk_rw(uint32_t lba, int write, uint8_t *buf);
static uint32_t g_data_lba;
static uint32_t g_data_secs;
static uint32_t g_heap_lba;
static uint32_t g_next_id = 1;
static uint32_t g_user = 1;
static uint8_t *vol_bounce = (uint8_t *)(uintptr_t)FS_BOUNCE;
static uint8_t ct_sec[512];

static void ata_delay(void) {
    inb(0x1F7); inb(0x1F7); inb(0x1F7); inb(0x1F7);
}
static int ata_wait(int drq) {
    for (int t = 0; t < 1000000; t++) {
        uint8_t s = inb(0x1F7);
        if (s & 0x01) return -1;
        if (s & 0x80) continue;
        if (!drq || (s & 0x08)) return 0;
    }
    return -1;
}
static int ata_rw(uint32_t lba, int write, uint8_t *buf) {
    if (ata_wait(0) != 0) return -1;
    outb(0x1F6, (uint8_t)(0xE0 | ((lba >> 24) & 0x0F)));
    ata_delay();
    outb(0x1F2, 1);
    outb(0x1F3, (uint8_t)lba);
    outb(0x1F4, (uint8_t)(lba >> 8));
    outb(0x1F5, (uint8_t)(lba >> 16));
    outb(0x1F7, write ? 0x30 : 0x20);
    if (ata_wait(1) != 0) return -1;
    if (write) {
        for (int i = 0; i < 256; i++) outw(0x1F0, (uint16_t)(buf[i * 2] | (buf[i * 2 + 1] << 8)));
        outb(0x1F7, 0xE7);
        return ata_wait(0);
    }
    for (int i = 0; i < 256; i++) {
        uint16_t w = inw(0x1F0);
        buf[i * 2] = (uint8_t)w;
        buf[i * 2 + 1] = (uint8_t)(w >> 8);
    }
    return 0;
}
static int disk_read(uint32_t lba, uint32_t n, uint8_t *dst) {
    for (uint32_t i = 0; i < n; i++) {
        if (g_disk_backend) {
            if (blk_rw(lba + i, 0, dst + i * 512) != 0) return -1;
        } else if (ata_rw(lba + i, 0, dst + i * 512) != 0) return -1;
    }
    return 0;
}
static int disk_write(uint32_t lba, uint32_t n, const uint8_t *src) {
    for (uint32_t i = 0; i < n; i++) {
        kmemcpy(vol_bounce, src + i * 512, 512);
        if (g_disk_backend) {
            if (blk_rw(lba + i, 1, vol_bounce) != 0) return -1;
        } else if (ata_rw(lba + i, 1, vol_bounce) != 0) return -1;
    }
    return 0;
}
#define CACHE_SLOTS 8
static int cache_owner[CACHE_SLOTS];
static void fs_bind(void) {
    for (int i = 0; i < CACHE_SLOTS; i++) cache_owner[i] = -1;
    for (int i = 0; i < FS_MAX; i++) fs[i].data = 0;
}
static uint8_t *cache_ptr(int slot) {
    return (uint8_t *)(uintptr_t)(FS_DATA_BASE + (uint64_t)slot * FS_CAP);
}
static int cache_take(int node) {
    int slot = -1;
    for (int i = 0; i < CACHE_SLOTS; i++) if (cache_owner[i] < 0) { slot = i; break; }
    if (slot < 0) {
        slot = 0;
        int old = cache_owner[0];
        if (old >= 0 && fs[old].dirty && fs[old].loaded && fs[old].extent_lba) {
            uint32_t secs = (fs[old].size + 511u) / 512u;
            if (secs) disk_write(fs[old].extent_lba, secs, fs[old].data);
            fs[old].dirty = 0;
        }
        if (old >= 0) {
            fs[old].loaded = 0;
            fs[old].data = 0;
        }
    }
    cache_owner[slot] = node;
    fs[node].data = cache_ptr(slot);
    return slot;
}
static uint32_t vol_node_lba(int i) { return g_data_lba + VOL_SUPER + (uint32_t)(i / 2); }
static uint32_t vol_file_lba(int i) { return fs[i].extent_lba; }
static uint8_t *ct_ptr(int i) { return ct_sec + (i & 1) * VOL_META; }
static void vol_pack_meta(int i, uint8_t *sec) {
    uint8_t *p = sec;
    kmemset(p, 0, VOL_META);
    *(uint32_t *)(p + CT_USED) = (uint32_t)fs[i].used;
    *(uint32_t *)(p + CT_ID) = fs[i].id;
    *(uint32_t *)(p + CT_PARENT) = fs[i].parent;
    *(uint32_t *)(p + CT_TYPE) = fs[i].dir ? 2u : 1u;
    *(uint32_t *)(p + CT_FLAGS) = fs[i].flags;
    *(uint32_t *)(p + CT_PERM) = fs[i].perm;
    *(uint32_t *)(p + CT_OWNER) = fs[i].owner;
    *(uint32_t *)(p + CT_SIZE) = fs[i].size;
    *(uint32_t *)(p + CT_POOL) = fs[i].pool;
    *(uint32_t *)(p + CT_MEDIUM) = fs[i].medium;
    *(uint32_t *)(p + CT_IMPORT) = fs[i].importance;
    *(uint32_t *)(p + CT_HITS) = fs[i].hits;
    *(uint32_t *)(p + CT_WRITES) = fs[i].writes;
    *(uint32_t *)(p + CT_LBA) = fs[i].extent_lba;
    *(uint32_t *)(p + CT_SECS) = fs[i].extent_secs;
    kmemcpy(p + CT_NAME, fs[i].name, 64);
    kmemcpy(p + CT_PATH, fs[i].path, 96);
}
static void vol_unpack_meta(int i, const uint8_t *sec) {
    const uint8_t *p = sec;
    fs[i].used = (int)*(uint32_t *)(p + CT_USED);
    fs[i].id = *(uint32_t *)(p + CT_ID);
    fs[i].parent = *(uint32_t *)(p + CT_PARENT);
    fs[i].dir = *(uint32_t *)(p + CT_TYPE) == 2u;
    fs[i].flags = *(uint32_t *)(p + CT_FLAGS);
    fs[i].perm = *(uint32_t *)(p + CT_PERM);
    fs[i].owner = *(uint32_t *)(p + CT_OWNER);
    fs[i].size = *(uint32_t *)(p + CT_SIZE);
    if (fs[i].size > FS_CAP) fs[i].size = FS_CAP;
    fs[i].pool = *(uint32_t *)(p + CT_POOL);
    fs[i].medium = *(uint32_t *)(p + CT_MEDIUM);
    fs[i].importance = *(uint32_t *)(p + CT_IMPORT);
    fs[i].hits = *(uint32_t *)(p + CT_HITS);
    fs[i].writes = *(uint32_t *)(p + CT_WRITES);
    fs[i].extent_lba = *(uint32_t *)(p + CT_LBA);
    fs[i].extent_secs = *(uint32_t *)(p + CT_SECS);
    kmemcpy(fs[i].name, p + CT_NAME, 64);
    fs[i].name[63] = 0;
    kmemcpy(fs[i].path, p + CT_PATH, 96);
    fs[i].path[95] = 0;
    fs[i].dirty = 0;
    fs[i].loaded = 0;
}
static int vol_rw_ct(int i, int write) {
    uint32_t lba = vol_node_lba(i);
    if (disk_read(lba, 1, ct_sec) != 0) return -1;
    if (!write) {
        vol_unpack_meta(i, ct_ptr(i));
        return 0;
    }
    vol_pack_meta(i, ct_ptr(i));
    return disk_write(lba, 1, ct_sec);
}
static uint32_t vol_alloc_extent(uint32_t secs) {
    uint32_t lba;
    if (secs < VOL_EXTENT) secs = VOL_EXTENT;
    secs = (secs + VOL_EXTENT - 1u) & ~(VOL_EXTENT - 1u);
    if (g_heap_lba + secs > g_data_lba + g_data_secs) return 0;
    lba = g_heap_lba;
    g_heap_lba += secs;
    return lba;
}
static int fs_ensure_data(int i) {
    uint32_t secs;
    if (i < 0 || !fs[i].used || fs[i].dir || fs[i].loaded) return 0;
    cache_take(i);
    if (fs[i].size) {
        if (!g_disk_ready || !fs[i].extent_lba) return -1;
        secs = (fs[i].size + 511u) / 512u;
        if (disk_read(fs[i].extent_lba, secs, fs[i].data) != 0) return -1;
    } else {
        kmemset(fs[i].data, 0, 512);
    }
    fs[i].loaded = 1;
    return 0;
}
static int vol_flush_node(int i) {
    uint32_t secs;
    if (!g_disk_ready) return 0;
    if (fs[i].dirty && fs[i].used && !fs[i].dir && fs[i].size && !fs[i].loaded) {
        if (fs_ensure_data(i) != 0) return -1;
    }
    if (vol_rw_ct(i, 1) != 0) return -1;
    if (fs[i].used && !fs[i].dir && fs[i].size && fs[i].loaded) {
        if (!fs[i].extent_lba) {
            fs[i].extent_secs = (fs[i].size + 4095u) / 4096u * VOL_EXTENT;
            fs[i].extent_lba = vol_alloc_extent(fs[i].extent_secs);
            if (!fs[i].extent_lba) return -1;
            vol_rw_ct(i, 1);
        }
        secs = (fs[i].size + 511u) / 512u;
        if (disk_write(fs[i].extent_lba, secs, fs[i].data) != 0) return -1;
    }
    fs[i].dirty = 0;
    return 0;
}
static int vol_flush(void) {
    uint8_t super[512];
    if (!g_disk_ready) return 0;
    kmemset(super, 0, 512);
    kmemcpy(super, "VALVOL02", 8);
    *(uint32_t *)(super + 8) = 2;
    *(uint32_t *)(super + 12) = FS_MAX;
    *(uint32_t *)(super + 16) = VOL_META;
    *(uint32_t *)(super + 20) = g_heap_lba;
    *(uint32_t *)(super + 24) = g_next_id;
    if (disk_write(g_data_lba, 1, super) != 0) return -1;
    for (int i = 0; i < FS_MAX; i++) {
        if (fs[i].dirty && vol_flush_node(i) != 0) return -1;
    }
    return 0;
}
static int vol_load(void) {
    uint8_t super[512];
    if (!g_disk_ready) return 0;
    if (disk_read(g_data_lba, 1, super) != 0) return 0;
    if (super[0] != 'V' || super[1] != 'A' || super[2] != 'L' || super[3] != 'V') return 0;
    g_heap_lba = *(uint32_t *)(super + 20);
    g_next_id = *(uint32_t *)(super + 24);
    if (!g_heap_lba) g_heap_lba = g_data_lba + VOL_SUPER + VOL_NODES;
    if (!g_next_id) g_next_id = 1;
    for (int i = 0; i < FS_MAX; i++) {
        if (vol_rw_ct(i, 0) != 0) return 0;
    }
    return 1;
}
static void disk_boot(void) {
    uint8_t st;
    fs_bind();
    g_data_lba = *(uint32_t *)(uintptr_t)0x8030;
    g_data_secs = *(uint32_t *)(uintptr_t)0x8034;
    g_disk_ready = 0;
    g_disk_backend = 0;
    if (!g_data_lba || g_data_secs < VOL_SUPER + VOL_NODES + VOL_DATA) {
        serial_write("Disk none\r\n", 11);
        return;
    }
    outb(0x1F6, 0xA0);
    ata_delay();
    st = inb(0x1F7);
    if (st != 0xFF && st != 0x00) {
        g_disk_ready = 1;
        serial_write("Disk ata\r\n", 10);
        return;
    }
    g_disk_backend = blk_probe();
    if (g_disk_backend) {
        g_disk_ready = 1;
        if (g_disk_backend == 1) serial_write("Disk ahci\r\n", 11);
        else serial_write("Disk nvme\r\n", 11);
        return;
    }
    serial_write("Disk none\r\n", 11);
}
static void fs_dirty(int i) {
    if (i >= 0) fs[i].dirty = 1;
    vol_flush();
}

typedef struct {
    int used;
    int node;
    uint32_t pos;
    int dir;
} Fd;
static Fd fds[16];

static void path_norm(const char *in, char *out) {
    char tmp[96];
    char part[96];
    size_t n, m, i, p;
    if (!in || !in[0] || (in[0] == '.' && in[1] == 0)) { kstrcpy(out, cwd); return; }
    if (in[0] == '/') {
        n = 0;
        while (in[n] && n + 1 < sizeof(tmp)) { tmp[n] = in[n]; n++; }
        tmp[n] = 0;
    }
    else {
        kstrcpy(tmp, cwd);
        n = kstrlen(tmp);
        if (n && tmp[n - 1] != '/') { tmp[n] = '/'; tmp[n + 1] = 0; }
        m = kstrlen(tmp);
        for (i = 0; in[i] && m + 1 < sizeof(tmp); i++) tmp[m++] = in[i];
        tmp[m] = 0;
    }
    out[0] = '/';
    out[1] = 0;
    i = 0;
    while (tmp[i]) {
        while (tmp[i] == '/') i++;
        if (!tmp[i]) break;
        p = 0;
        while (tmp[i] && tmp[i] != '/' && p + 1 < sizeof(part)) part[p++] = tmp[i++];
        part[p] = 0;
        if (part[0] == '.' && part[1] == 0) continue;
        if (part[0] == '.' && part[1] == '.' && part[2] == 0) {
            n = kstrlen(out);
            if (n > 1) {
                while (n > 1 && out[n - 1] != '/') n--;
                if (n > 1) n--;
                out[n] = 0;
            }
            continue;
        }
        n = kstrlen(out);
        if (n > 1 && n + 1 < 96) out[n++] = '/';
        for (p = 0; part[p] && n + 1 < 96; p++) out[n++] = part[p];
        out[n] = 0;
    }
}

static const char *base_name(const char *path) {
    const char *p = path;
    for (const char *s = path; *s; s++) if (*s == '/') p = s + 1;
    return p;
}
static int fs_find(const char *path) {
    char n[96];
    path_norm(path, n);
    for (int i = 0; i < FS_MAX; i++) {
        if (fs[i].used && !(fs[i].flags & FL_PENDING) && kstrcmp(fs[i].path, n) == 0) return i;
    }
    return -1;
}
static int fs_add(const char *path, int dir) {
    char n[96];
    path_norm(path, n);
    int e = fs_find(n);
    if (e >= 0) return e;
    for (int i = 0; i < FS_MAX; i++) if (!fs[i].used) {
        fs[i].used = 1;
        fs[i].dir = dir;
        fs[i].size = 0;
        fs[i].dirty = 1;
        fs[i].loaded = 1;
        fs[i].id = g_next_id++;
        fs[i].parent = 0;
        fs[i].flags = 0;
        fs[i].perm = dir ? 0755u : 0644u;
        fs[i].owner = g_user;
        fs[i].pool = 2;
        fs[i].medium = 0;
        fs[i].importance = 0;
        fs[i].hits = 0;
        fs[i].writes = 0;
        fs[i].extent_lba = 0;
        fs[i].extent_secs = 0;
        kstrcpy(fs[i].path, n);
        kstrcpy(fs[i].name, base_name(n));
        if (!dir) cache_take(i);
        return i;
    }
    return -1;
}

static int fd_alloc(int node, int dir) {
    for (int i = 3; i < 16; i++) if (!fds[i].used) {
        fds[i].used = 1;
        fds[i].node = node;
        fds[i].pos = 0;
        fds[i].dir = dir;
        return i;
    }
    return -1;
}

/* ---- input ---- */
int blk_scan(void);
int blk_rw_ahci(uint32_t lba, int write, uint8_t *buf);
int blk_rw_nvme(uint32_t lba, int write, uint8_t *buf);
static char keymap(uint8_t sc) {
    static const char map[128] = {
        0,27,'1','2','3','4','5','6','7','8','9','0','-','=',8,
        '\t','q','w','e','r','t','y','u','i','o','p','[',']','\n',
        0,'a','s','d','f','g','h','j','k','l',';','\'','`',
        0,'\\','z','x','c','v','b','n','m',',','.','/',0,'*',0,' '
    };
    if (sc & 0x80) return 0;
    if (sc < 128) return map[sc];
    return 0;
}
static int read_byte(void) {
    for (;;) {
        time_refresh();
        if (inb(0x3FD) & 1) {
            int c = inb(0x3F8);
            if (c == '\r') c = '\n';
            serial_putc((char)c);
            return c;
        }
        if (inb(0x64) & 1) {
            uint8_t sc = inb(0x60);
            char c = keymap(sc);
            if (c) return (unsigned char)c;
        }
    }
}

/* ---- lang dispatch subset ---- */
uint64_t wave_lang_dispatch(void) {
    uint64_t op = *slot64(LANG_OFF + 0x18);
    uint64_t result = 0;
    if (op == 70 || op == 71 || op == 86) result = 3;
    else if (op == 72) result = 0;
    else if (op == 73) {
        uint32_t flags = 0;
        if (rd32(0x1014)) flags |= 1;
        if (rd32(0x200C)) flags |= 2;
        flags |= 4 | 8;
        wr32(0x3018, flags);
        result = flags;
    } else if (op == 74) {
        time_refresh();
        result = rd32(0x1014) ? rd32(0x3018) : 0;
        if (!result && rd32(0x1014)) result = 15;
    } else if (op == 75) { time_refresh(); result = rd32(0x3000); }
    else if (op == 82) { time_refresh(); result = rd32(0x3004); }
    else if (op == 76) result = rd32(0x1004);
    else if (op == 77) result = rd32(0x1008);
    else if (op == 78) result = rd32(0x1014);
    else if (op == 85) {
        time_refresh();
        if (!rd32(0x200C)) {
            wr32(0x2000, 0x2100);
            wr32(0x2004, 0);
            wr32(0x2008, 0);
            wr32(0x200C, 1);
        }
        result = rd32(0x1014);
    } else if (op == 79) {
        uint32_t fb = rd32(0x1000);
        uint32_t pitch = rd32(0x100C);
        uint32_t x = (uint32_t)*slot64(LANG_OFF + 0x80);
        uint32_t y = (uint32_t)*slot64(LANG_OFF + 0x88);
        uint32_t color = (uint32_t)*slot64(LANG_OFF + 0x90);
        if (fb && pitch) *(uint32_t *)(uintptr_t)(fb + y * pitch + x * 4) = color;
        result = 1;
    } else if (op == 110) {
        gl_init_vbe();
        gpu_publish_iface();
        result = (uint64_t)g_gl_ready;
    } else if (op == 111) {
        gl_clear_vbe((uint32_t)*slot64(LANG_OFF + 0x80));
    } else if (op == 112) {
        g_gl_vx = (int)*slot64(LANG_OFF + 0x80);
        g_gl_vy = (int)*slot64(LANG_OFF + 0x90);
        g_gl_vw = (int)*slot64(LANG_OFF + 0xA0);
        g_gl_vh = (int)*slot64(LANG_OFF + 0xB0);
    } else if (op == 113) {
        gl_rect_vbe((int)*slot64(LANG_OFF + 0x80), (int)*slot64(LANG_OFF + 0x90),
                    (int)*slot64(LANG_OFF + 0xA0), (int)*slot64(LANG_OFF + 0xB0),
                    (uint32_t)*slot64(LANG_OFF + 0xC0));
    } else if (op == 114) {
        result = (uint64_t)g_gl_ready;
    } else if (op == 115) {
        result = (uint64_t)g_gl_ready;
    }
    *slot64(LANG_OFF + 0x28) = result;
    *slot64(LANG_OFF + 0x30) = 0;
    return result;
}

/* ---- syscalls ---- */
static uint64_t sys_open(const char *path, uint64_t flags) {
    if (!path) return (uint64_t)-1;
    int dir = 0;
    int node = fs_find(path);
    if (node < 0) {
        if (flags & 64) node = fs_add(path, 0);
        else return (uint64_t)-1;
    }
    if (node < 0) return (uint64_t)-1;
    if (g_user != 0 && fs[node].owner != g_user) {
        if ((flags & 64) || (flags & 512) || (flags & 2)) return (uint64_t)-1;
        if ((fs[node].perm & 4u) == 0) return (uint64_t)-1;
    }
    dir = fs[node].dir;
    if (!dir && fs_ensure_data(node) != 0) return (uint64_t)-1;
    if (flags & 512) {
        fs[node].size = 0;
        fs[node].loaded = 1;
        fs_dirty(node);
    } else if (flags & 64) {
        fs_dirty(node);
    }
    int fd = fd_alloc(node, dir);
    return fd < 0 ? (uint64_t)-1 : (uint64_t)fd;
}

static uint64_t sys_read(uint64_t fd, uint8_t *buf, uint64_t n) {
    if (fd == 0) {
        uint64_t i = 0;
        while (i < n) {
            buf[i++] = (uint8_t)read_byte();
            if (buf[i - 1] == '\n' || buf[i - 1] == '\r') break;
        }
        return i;
    }
    if (fd >= 16 || !fds[fd].used || fds[fd].dir) return (uint64_t)-1;
    if (fs_ensure_data(fds[fd].node) != 0) return (uint64_t)-1;
    FsNode *nd = &fs[fds[fd].node];
    uint64_t left = nd->size > fds[fd].pos ? nd->size - fds[fd].pos : 0;
    if (n > left) n = left;
    kmemcpy(buf, nd->data + fds[fd].pos, (size_t)n);
    fds[fd].pos += (uint32_t)n;
    return n;
}

static uint64_t sys_write(uint64_t fd, const uint8_t *buf, uint64_t n) {
    if (fd == 1 || fd == 2) {
        serial_write((const char *)buf, (size_t)n);
        return n;
    }
    if (fd >= 16 || !fds[fd].used || fds[fd].dir) return (uint64_t)-1;
    if (fs_ensure_data(fds[fd].node) != 0) return (uint64_t)-1;
    FsNode *nd = &fs[fds[fd].node];
    if (g_user != 0 && nd->owner != g_user) return (uint64_t)-1;
    nd->loaded = 1;
    if (fds[fd].pos + n > FS_CAP) n = FS_CAP - fds[fd].pos;
    kmemcpy(nd->data + fds[fd].pos, buf, (size_t)n);
    fds[fd].pos += (uint32_t)n;
    if (fds[fd].pos > nd->size) nd->size = fds[fd].pos;
    fs_dirty(fds[fd].node);
    return n;
}

static uint64_t sys_getdents(uint64_t fd, uint8_t *buf, uint64_t cap) {
    if (fd >= 16 || !fds[fd].used) return (uint64_t)-1;
    char dirpath[96];
    if (fds[fd].node >= 0) kstrcpy(dirpath, fs[fds[fd].node].path);
    else kstrcpy(dirpath, cwd);
    uint64_t off = 0;
    int start = (int)fds[fd].pos;
    int seen = 0;
    for (int i = 0; i < FS_MAX; i++) {
        if (!fs[i].used || (fs[i].flags & FL_PENDING)) continue;
        const char *p = fs[i].path;
        size_t dn = kstrlen(dirpath);
        int match = 0;
        if (kstrcmp(dirpath, "/") == 0) {
            if (p[0] == '/' && p[1]) {
                match = 1;
                for (const char *s = p + 1; *s; s++) if (*s == '/') match = 0;
            }
        } else if (kstrlen(p) > dn && p[dn] == '/' ) {
            match = 1;
            for (size_t k = 0; k < dn; k++) if (p[k] != dirpath[k]) match = 0;
            if (match) {
                for (const char *s = p + dn + 1; *s; s++) if (*s == '/') match = 0;
            }
        }
        if (!match) continue;
        if (seen++ < start) continue;
        const char *name = base_name(p);
        size_t nl = kstrlen(name);
        uint16_t reclen = (uint16_t)((19 + nl + 1 + 7) & ~7);
        if (off + reclen > cap) break;
        kmemset(buf + off, 0, reclen);
        *(uint16_t *)(buf + off + 16) = reclen;
        buf[off + 18] = fs[i].dir ? 4 : 8;
        kmemcpy(buf + off + 19, name, nl + 1);
        off += reclen;
        fds[fd].pos++;
    }
    return off;
}

static void os_boot(void);
#define SAVE_CODE 0x1000000ull
#define SAVE_MEM  0x1100000ull
#define SAVE_CODE_N 0x40000u
static int g_nest;
uint64_t g_child_rc;
int g_resume_parent;
uint64_t cur_regs[16];
uint64_t parent_regs[16];
static char exec_a0[96], exec_a1[96], exec_a2[96], exec_a3[96];
static Fd saved_fds[16];
static char saved_cwd[96];

static void copy_user_str(char *dst, uint64_t ptr, size_t cap) {
    const char *s = (const char *)(uintptr_t)ptr;
    size_t i = 0;
    dst[0] = 0;
    if (!ptr) return;
    while (s[i] && i + 1 < cap) { dst[i] = s[i]; i++; }
    dst[i] = 0;
}
static int ends_wave(const char *s) {
    size_t n = kstrlen(s);
    return n >= 5 && s[n - 5] == '.' && s[n - 4] == 'w' && s[n - 3] == 'a' && s[n - 2] == 'v' && s[n - 1] == 'e';
}
static int has_wave0(const char *s) {
    for (; *s; s++) if (s[0] == 'w' && s[1] == 'a' && s[2] == 'v' && s[3] == 'e' && s[4] == '0') return 1;
    return 0;
}
static void publish_dispatch(void) {
    *slot64(GPU_OFF + 0x08) = (uint64_t)(uintptr_t)wave_gpu_dispatch;
    *slot64(GPU_OFF + 0x10) = 1;
    *slot64(FATE_OFF + 0x08) = (uint64_t)(uintptr_t)wave_fate_dispatch;
    *slot64(FATE_OFF + 0x10) = 1;
    *slot64(TILE_OFF + 0x08) = (uint64_t)(uintptr_t)wave_tile_dispatch;
    *slot64(TILE_OFF + 0x10) = 1;
    *slot64(LANG_OFF + 0x08) = (uint64_t)(uintptr_t)wave_lang_dispatch;
    *slot64(LANG_OFF + 0x10) = 1;
}
static int load_wave_file(const char *path, uint32_t *entry_out) {
    int node = fs_find(path);
    uint8_t *f;
    uint32_t sz, payload;
    uint16_t entry;
    if (node < 0 || fs[node].dir) return -1;
    if (fs_ensure_data(node) != 0) return -1;
    f = fs[node].data;
    sz = fs[node].size;
    if (!f || sz < 16 || f[0] != 'W' || f[1] != 'A' || f[2] != 'V' || f[3] != 'E') return -1;
    entry = (uint16_t)f[6] | ((uint16_t)f[7] << 8);
    if (entry < 16 || entry > sz) return -1;
    payload = sz - 16;
    if (payload == 0 || payload > SAVE_CODE_N) return -1;
    kmemcpy((void *)(uintptr_t)CODE_BASE, f + 16, payload);
    *entry_out = (uint32_t)(entry - 16);
    return 0;
}
static void nest_restore(void) {
    kmemcpy((void *)(uintptr_t)CODE_BASE, (const void *)(uintptr_t)SAVE_CODE, SAVE_CODE_N);
    kmemcpy(M, (const void *)(uintptr_t)SAVE_MEM, MEM_SIZE);
    kmemcpy(fds, saved_fds, sizeof(fds));
    kstrcpy(cwd, saved_cwd);
    publish_dispatch();
    g_nest = 0;
    g_resume_parent = 1;
}
static uint64_t sys_exec(uint64_t pathp, uint64_t argvp) {
    uint64_t *argv = (uint64_t *)(uintptr_t)argvp;
    uint32_t entry = 0;
    int argc = 1;
    char *load = exec_a0;
    copy_user_str(exec_a0, pathp, sizeof(exec_a0));
    exec_a1[0] = exec_a2[0] = exec_a3[0] = 0;
    if (argv) {
        if (argv[1]) { copy_user_str(exec_a1, argv[1], sizeof(exec_a1)); argc = 2; }
        if (argv[2]) { copy_user_str(exec_a2, argv[2], sizeof(exec_a2)); argc = 3; }
        if (argv[3]) { copy_user_str(exec_a3, argv[3], sizeof(exec_a3)); argc = 4; }
    }
    if (has_wave0(exec_a0)) {
        load = "/wavec.wave";
        exec_a0[0] = 'w'; exec_a0[1] = 'a'; exec_a0[2] = 'v'; exec_a0[3] = 'e'; exec_a0[4] = 'c'; exec_a0[5] = 0;
        if (exec_a2[0] == '-' && exec_a2[1] == 'o') {
            kstrcpy(exec_a2, exec_a3);
            argc = 3;
        }
    } else if (ends_wave(exec_a1)) {
        load = exec_a1;
    } else if (ends_wave(exec_a0)) {
        load = exec_a0;
    }
    if (g_nest) return (uint64_t)-1;
    kmemcpy(parent_regs, cur_regs, sizeof(parent_regs));
    kmemcpy((void *)(uintptr_t)SAVE_CODE, (const void *)(uintptr_t)CODE_BASE, SAVE_CODE_N);
    kmemcpy((void *)(uintptr_t)SAVE_MEM, M, MEM_SIZE);
    kmemcpy(saved_fds, fds, sizeof(fds));
    kstrcpy(saved_cwd, cwd);
    if (load_wave_file(load, &entry) != 0) {
        kmemcpy((void *)(uintptr_t)CODE_BASE, (const void *)(uintptr_t)SAVE_CODE, SAVE_CODE_N);
        return (uint64_t)-1;
    }
    os_boot();
    gpu_publish_iface();
    publish_dispatch();
    {
        uint64_t *stack = (uint64_t *)(uintptr_t)0x8E0000;
        stack[0] = (uint64_t)argc;
        stack[1] = (uint64_t)(uintptr_t)exec_a0;
        stack[2] = argc > 1 ? (uint64_t)(uintptr_t)exec_a1 : 0;
        stack[3] = argc > 2 ? (uint64_t)(uintptr_t)exec_a2 : 0;
        stack[4] = argc > 3 ? (uint64_t)(uintptr_t)exec_a3 : 0;
        stack[5] = 0;
        stack[6] = 0;
        g_nest = 1;
        g_child_rc = 0;
        {
            uint64_t start = CODE_BASE + entry;
            __asm__ volatile(
                "mov %0, %%rsp\n"
                "jmp *%1\n"
                :
                : "r"(stack), "r"(start)
                : "memory");
        }
    }
    return (uint64_t)-1;
}

uint64_t syscall_dispatch(uint64_t nr, uint64_t a, uint64_t b, uint64_t c) {
    time_refresh();
    switch (nr) {
    case 0: return sys_read(a, (uint8_t *)(uintptr_t)b, c);
    case 1: return sys_write(a, (const uint8_t *)(uintptr_t)b, c);
    case 2: return sys_open((const char *)(uintptr_t)a, b);
    case 3:
        if (a >= 3 && a < 16) {
            if (fds[a].used && !fds[a].dir) fs_dirty(fds[a].node);
            fds[a].used = 0;
        }
        return 0;
    case 4: return 0;
    case 8:
        if (a >= 3 && a < 16 && fds[a].used) {
            fds[a].pos = (uint32_t)b;
            return b;
        }
        return (uint64_t)-1;
    case 39: return g_nest ? 2 : 1;
    case 57: return 2;
    case 59: return sys_exec(a, b);
    case 60:
        if (g_nest) {
            g_child_rc = a;
            nest_restore();
            return a;
        }
        vol_flush();
        serial_write("Val halt\n", 9);
        for (;;) __asm__ volatile("hlt");
    case 61: {
        uint32_t *st = (uint32_t *)(uintptr_t)b;
        if (st) *st = (uint32_t)((g_child_rc & 255u) << 8);
        return 2;
    }
    case 79: {
        char *dst = (char *)(uintptr_t)a;
        if (!dst || b == 0) return (uint64_t)-1;
        size_t n = kstrlen(cwd);
        if (n + 1 > b) n = b - 1;
        kmemcpy(dst, cwd, n);
        dst[n] = 0;
        return a;
    }
    case 80: {
        char n[96];
        path_norm((const char *)(uintptr_t)a, n);
        int node = fs_find(n);
        if (node < 0 || !fs[node].dir) return (uint64_t)-1;
        kstrcpy(cwd, n);
        return 0;
    }
    case 82: {
        int s = fs_find((const char *)(uintptr_t)a);
        if (s < 0) return (uint64_t)-1;
        char n[96];
        path_norm((const char *)(uintptr_t)b, n);
        kstrcpy(fs[s].path, n);
        fs_dirty(s);
        return 0;
    }
    case 83: {
        int n = fs_add((const char *)(uintptr_t)a, 1);
        if (n < 0) return (uint64_t)-1;
        fs_dirty(n);
        return 0;
    }
    case 84:
    case 87: {
        int s = fs_find((const char *)(uintptr_t)a);
        if (s < 0) return (uint64_t)-1;
        if (fs[s].flags & FL_PRESERVE) return (uint64_t)-1;
        fs[s].flags |= FL_PENDING;
        fs_dirty(s);
        return 0;
    }
    case 217: return sys_getdents(a, (uint8_t *)(uintptr_t)b, c);
    case 90: {
        int n = 0;
        for (int i = 0; i < FS_MAX; i++) if (fs[i].used && (fs[i].flags & FL_PENDING) && !(fs[i].flags & FL_PRESERVE)) {
            fs[i].used = 0;
            fs[i].size = 0;
            fs[i].loaded = 0;
            fs[i].flags = 0;
            fs_dirty(i);
            n++;
        }
        return (uint64_t)n;
    }
    case 91: g_user = (uint32_t)a; return g_user;
    case 92: {
        int s = fs_find((const char *)(uintptr_t)a);
        if (s < 0) return (uint64_t)-1;
        if (b) fs[s].flags |= FL_PRESERVE;
        else fs[s].flags &= ~FL_PRESERVE;
        fs_dirty(s);
        return 0;
    }
    case 93:
    case 94:
    case 95:
        return (uint64_t)-1;
    case 96:
        if (a == 0) return (uint64_t)(g_disk_backend ? g_disk_backend : (g_disk_ready ? 0 : -1));
        if (a == 1) {
            uint8_t *sec = (uint8_t *)(uintptr_t)0xF00000;
            if (blk_rw_ahci((uint32_t)b, 0, sec) != 0) return (uint64_t)-1;
            return *(uint32_t *)sec;
        }
        if (a == 2) {
            uint8_t *sec = (uint8_t *)(uintptr_t)0xF00000;
            if (blk_rw_nvme((uint32_t)b, 0, sec) != 0) return (uint64_t)-1;
            return *(uint32_t *)sec;
        }
        return (uint64_t)blk_scan();
    case 97: {
        uint32_t op = (uint32_t)a;
        if (op == 0) return pci_read((uint8_t)(b >> 16), (uint8_t)(b >> 8), (uint8_t)b, (uint8_t)c);
        if (op == 1) {
            pci_write((uint8_t)(b >> 16), (uint8_t)(b >> 8), (uint8_t)b, (uint8_t)c, (uint32_t)(c >> 8));
            return 0;
        }
        if (op == 2) return *(volatile uint8_t *)(uintptr_t)b;
        if (op == 3) { *(volatile uint8_t *)(uintptr_t)b = (uint8_t)c; return 0; }
        if (op == 4) return mmio_r32(b);
        if (op == 5) { mmio_w32(b, (uint32_t)c); return 0; }
        if (op == 6) return mmio_r64(b);
        if (op == 7) { mmio_w64(b, c); return 0; }
        if (op == 8) return inb((uint16_t)b);
        if (op == 9) { outb((uint16_t)b, (uint8_t)c); return 0; }
        if (op == 10) return inw((uint16_t)b);
        if (op == 11) { outw((uint16_t)b, (uint16_t)c); return 0; }
        if (op == 12) return inl((uint16_t)b);
        if (op == 13) { outl((uint16_t)b, (uint32_t)c); return 0; }
        if (op == 15 || op == 16) {
            uint32_t off = (uint32_t)(c % 1048576ull);
            uint32_t n = (uint32_t)(c / 1048576ull);
            if (!n || off + n > MEM_SIZE) return (uint64_t)-1;
            if (op == 15) kmemcpy(M + off, (const void *)(uintptr_t)b, n);
            else kmemcpy((void *)(uintptr_t)b, M + off, n);
            return n;
        }
        return (uint64_t)-1;
    }
    default: return (uint64_t)-1;
    }
}

uint8_t syscall_stack[16384] __attribute__((aligned(16)));

__attribute__((naked)) void syscall_entry(void) {
    __asm__ volatile(
        "movq %%rax, cur_regs+0(%%rip)\n"
        "movq %%rbx, cur_regs+8(%%rip)\n"
        "movq %%rcx, cur_regs+16(%%rip)\n"
        "movq %%rdx, cur_regs+24(%%rip)\n"
        "movq %%rsi, cur_regs+32(%%rip)\n"
        "movq %%rdi, cur_regs+40(%%rip)\n"
        "movq %%rbp, cur_regs+48(%%rip)\n"
        "movq %%rsp, cur_regs+56(%%rip)\n"
        "movq %%r8, cur_regs+64(%%rip)\n"
        "movq %%r9, cur_regs+72(%%rip)\n"
        "movq %%r10, cur_regs+80(%%rip)\n"
        "movq %%r11, cur_regs+88(%%rip)\n"
        "movq %%r12, cur_regs+96(%%rip)\n"
        "movq %%r13, cur_regs+104(%%rip)\n"
        "movq %%r14, cur_regs+112(%%rip)\n"
        "movq %%r15, cur_regs+120(%%rip)\n"
        "leaq syscall_stack+16384(%%rip), %%rsp\n"
        "movq %%rdx, %%rcx\n"
        "movq %%rsi, %%rdx\n"
        "movq %%rdi, %%rsi\n"
        "movq %%rax, %%rdi\n"
        "call syscall_dispatch\n"
        "cmpl $0, g_resume_parent(%%rip)\n"
        "jne 2f\n"
        "movq %%rax, cur_regs+0(%%rip)\n"
        "movq cur_regs+8(%%rip), %%rbx\n"
        "movq cur_regs+24(%%rip), %%rdx\n"
        "movq cur_regs+32(%%rip), %%rsi\n"
        "movq cur_regs+40(%%rip), %%rdi\n"
        "movq cur_regs+48(%%rip), %%rbp\n"
        "movq cur_regs+64(%%rip), %%r8\n"
        "movq cur_regs+72(%%rip), %%r9\n"
        "movq cur_regs+80(%%rip), %%r10\n"
        "movq cur_regs+96(%%rip), %%r12\n"
        "movq cur_regs+104(%%rip), %%r13\n"
        "movq cur_regs+112(%%rip), %%r14\n"
        "movq cur_regs+120(%%rip), %%r15\n"
        "movq cur_regs+0(%%rip), %%rax\n"
        "movq cur_regs+56(%%rip), %%rsp\n"
        "movq cur_regs+88(%%rip), %%r11\n"
        "movq cur_regs+16(%%rip), %%rcx\n"
        "pushq %%r11\n"
        "popfq\n"
        "jmp *%%rcx\n"
        "2:\n"
        "movl $0, g_resume_parent(%%rip)\n"
        "movq g_child_rc(%%rip), %%rax\n"
        "movq %%rax, parent_regs+0(%%rip)\n"
        "movq parent_regs+8(%%rip), %%rbx\n"
        "movq parent_regs+24(%%rip), %%rdx\n"
        "movq parent_regs+32(%%rip), %%rsi\n"
        "movq parent_regs+40(%%rip), %%rdi\n"
        "movq parent_regs+48(%%rip), %%rbp\n"
        "movq parent_regs+64(%%rip), %%r8\n"
        "movq parent_regs+72(%%rip), %%r9\n"
        "movq parent_regs+80(%%rip), %%r10\n"
        "movq parent_regs+96(%%rip), %%r12\n"
        "movq parent_regs+104(%%rip), %%r13\n"
        "movq parent_regs+112(%%rip), %%r14\n"
        "movq parent_regs+120(%%rip), %%r15\n"
        "movq parent_regs+0(%%rip), %%rax\n"
        "movq parent_regs+56(%%rip), %%rsp\n"
        "movq parent_regs+88(%%rip), %%r11\n"
        "movq parent_regs+16(%%rip), %%rcx\n"
        "pushq %%r11\n"
        "popfq\n"
        "jmp *%%rcx\n"
        : : : "memory");
}

static void setup_syscall(void) {
    /* STAR: syscall CS=0x18, sysret CS=0x08+16. */
    wrmsr(0xC0000081, (0x18ull << 32) | (0x08ull << 48));
    wrmsr(0xC0000082, (uint64_t)(uintptr_t)syscall_entry);
    wrmsr(0xC0000084, 0x200);
    wrmsr(0xC0000080, rdmsr(0xC0000080) | 1);
}

static void os_boot(void) {
    kmemset(M, 0, MEM_SIZE);
    wr32(0x2000, 0x2100);
    wr32(0x2004, 0);
    wr32(0x2008, 0);
    wr32(0x200C, 1);
    time_refresh();
    wr32(0x3010, 3);
    wr32(0x3014, 0);
    wr32(0x3028, 64);
    wr32(0x302C, 64);
    *(uint64_t *)(M + 0x3020) = (uint64_t)(uintptr_t)wave_os_refresh;

    uint32_t fb = *(uint32_t *)(uintptr_t)0x0500;
    uint16_t w = *(uint16_t *)(uintptr_t)0x0508;
    uint16_t h = *(uint16_t *)(uintptr_t)0x050C;
    uint16_t pitch = *(uint16_t *)(uintptr_t)0x0510;
    uint8_t bpp = *(uint8_t *)(uintptr_t)0x0514;
    uint8_t ready = *(uint8_t *)(uintptr_t)0x0518;
    if (ready && fb && w && h) {
        wr32(0x1000, fb);
        wr32(0x1004, w);
        wr32(0x1008, h);
        wr32(0x100C, pitch ? pitch : (uint32_t)w * ((bpp + 7) / 8));
        wr32(0x1010, bpp == 32 ? 0 : 1);
        wr32(0x1014, 1);
        wr32(0x3018, 1 | 2 | 4 | 8);
        /* Paint a dark blue field so VBE is visibly alive. */
        uint32_t pitchb = rd32(0x100C);
        uint32_t bppb = bpp ? bpp : 32;
        if (bppb >= 32 && pitchb == (uint32_t)w * 4u) {
            gpu_compute_fill32((uint32_t *)(uintptr_t)fb, (uint32_t)w * (uint32_t)h, 0x00101828,
                               gpu_rule_local((uint32_t)w * (uint32_t)h, 500));
        } else {
            for (uint32_t y = 0; y < h; y++) {
                uint8_t *row = (uint8_t *)(uintptr_t)(fb + y * pitchb);
                for (uint32_t x = 0; x < w; x++) {
                    if (bppb >= 32) {
                        *(uint32_t *)(row + x * 4) = 0x00101828;
                    } else if (bppb >= 24) {
                        row[x * 3] = 0x28;
                        row[x * 3 + 1] = 0x18;
                        row[x * 3 + 2] = 0x10;
                    }
                }
            }
        }
    } else {
        wr32(0x3018, 2 | 4 | 8);
    }
}

static void tsc_calibrate(void) {
    uint64_t t0, t1;
    uint16_t start = 11932; /* ~10 ms at 1.193182 MHz */
    outb(0x43, 0x30);
    outb(0x40, (uint8_t)start);
    outb(0x40, (uint8_t)(start >> 8));
    t0 = rdtsc();
    for (;;) {
        outb(0x43, 0x00);
        uint16_t cur = inb(0x40);
        cur |= (uint16_t)inb(0x40) << 8;
        if (cur == 0 || cur > start) break;
    }
    t1 = rdtsc();
    if (t1 > t0) g_tsc_hz = (t1 - t0) * 100ull;
    if (g_tsc_hz < 1000000ull) g_tsc_hz = 2000000000ull;
}
uint32_t mmio_r32(uint64_t addr) { return *(volatile uint32_t *)(uintptr_t)addr; }
void mmio_w32(uint64_t addr, uint32_t v) { *(volatile uint32_t *)(uintptr_t)addr = v; }
uint8_t mmio_r8(uint64_t addr) { return *(volatile uint8_t *)(uintptr_t)addr; }
void mmio_w8(uint64_t addr, uint8_t v) { *(volatile uint8_t *)(uintptr_t)addr = v; }
uint64_t mmio_r64(uint64_t addr) { return *(volatile uint64_t *)(uintptr_t)addr; }
void mmio_w64(uint64_t addr, uint64_t v) { *(volatile uint64_t *)(uintptr_t)addr = v; }
void dev_scan(void);
int blk_probe(void);
int blk_rw(uint32_t lba, int write, uint8_t *buf);
int blk_kind(void);
int nvidia_bind(void);
static void svc_boot(void) {
    blk_scan();
    wr32(0x3060, (uint32_t)(g_disk_backend ? g_disk_backend : (g_disk_ready ? 0 : 0xFFFFFFFFu)));
    wr32(0x3064, 0);
    wr32(0x3068, 0);
    wr32(0x306C, 0);
    wr32(0x3070, 0);
    wr32(0x3074, 0);
    serial_write("SVC wave\r\n", 10);
}
static void hw_bind(void) {
    int ports = 0, link = 0;
    uint32_t mac = 0;
    for (int bus = 0; bus < 4; bus++) {
        for (int slot = 0; slot < 32; slot++) {
            uint32_t id = pci_read((uint8_t)bus, (uint8_t)slot, 0, 0);
            uint32_t cls, bar, cmd;
            uint64_t mmio;
            if ((id & 0xFFFFu) == 0xFFFFu) continue;
            cls = pci_read((uint8_t)bus, (uint8_t)slot, 0, 0x08);
            cmd = pci_read((uint8_t)bus, (uint8_t)slot, 0, 0x04);
            pci_write((uint8_t)bus, (uint8_t)slot, 0, 0x04, cmd | 0x6u);
            if (((cls >> 24) & 0xFFu) == 0x01 && ((cls >> 16) & 0xFFu) == 0x06) {
                bar = pci_read((uint8_t)bus, (uint8_t)slot, 0, 0x24);
                mmio = bar & ~0xFull;
                if (mmio) {
                    uint32_t pi = mmio_r32(mmio + 0x0C);
                    for (int p = 0; p < 32; p++) if (pi & (1u << p)) ports++;
                    wr32(0x3040, (uint32_t)(ports ? ports : 1));
                }
            }
            if (((cls >> 24) & 0xFFu) == 0x01 && ((cls >> 16) & 0xFFu) == 0x08) {
                bar = pci_read((uint8_t)bus, (uint8_t)slot, 0, 0x10);
                mmio = bar & ~0xFull;
                if (mmio) wr32(0x3044, mmio_r32(mmio) ? 1u : 1u);
            }
            if (((cls >> 24) & 0xFFu) == 0x0C && ((cls >> 16) & 0xFFu) == 0x03) {
                bar = pci_read((uint8_t)bus, (uint8_t)slot, 0, 0x10);
                mmio = bar & ~0xFull;
                if (mmio) wr32(0x3048, (uint32_t)mmio_r8(mmio));
            }
            if (((cls >> 24) & 0xFFu) == 0x02) {
                bar = pci_read((uint8_t)bus, (uint8_t)slot, 0, 0x10);
                mmio = bar & ~0xFull;
                if ((id & 0xFFFFu) == 0x8086u && mmio) {
                    mmio_w32(mmio + 0x0000, mmio_r32(mmio + 0x0000) | (1u << 26));
                    for (int t = 0; t < 100000; t++) if ((mmio_r32(mmio + 0x0000) & (1u << 26)) == 0) break;
                    mac = mmio_r32(mmio + 0x5400);
                    link = (mmio_r32(mmio + 0x0008) & 2u) ? 1 : 0;
                    wr32(0x304C, 1);
                    wr32(0x3050, (uint32_t)link);
                    wr32(0x3054, mac);
                } else {
                    wr32(0x304C, 1);
                }
            }
        }
    }
}
static void hw_probe(void) {
    int sata = 0, nvme = 0, usb = 0, net = 0;
    for (int bus = 0; bus < 4; bus++) {
        for (int slot = 0; slot < 32; slot++) {
            uint32_t id = pci_read((uint8_t)bus, (uint8_t)slot, 0, 0);
            uint32_t cls;
            if ((id & 0xFFFFu) == 0xFFFFu) continue;
            cls = pci_read((uint8_t)bus, (uint8_t)slot, 0, 0x08);
            if (((cls >> 24) & 0xFFu) == 0x01 && ((cls >> 16) & 0xFFu) == 0x06) sata = 1;
            if (((cls >> 24) & 0xFFu) == 0x01 && ((cls >> 16) & 0xFFu) == 0x08) nvme = 1;
            if (((cls >> 24) & 0xFFu) == 0x0C && ((cls >> 16) & 0xFFu) == 0x03) usb = 1;
            if (((cls >> 24) & 0xFFu) == 0x02) net = 1;
        }
    }
    wr32(0x3040, (uint32_t)sata);
    wr32(0x3044, (uint32_t)nvme);
    wr32(0x3048, (uint32_t)usb);
    wr32(0x304C, (uint32_t)net);
    hw_bind();
    serial_write("HW sata ", 8);
    serial_putc(sata ? '1' : '0');
    serial_write(" nvme ", 6);
    serial_putc(nvme ? '1' : '0');
    serial_write(" usb ", 5);
    serial_putc(usb ? '1' : '0');
    serial_write(" net ", 5);
    serial_putc(net ? '1' : '0');
    serial_write("\r\n", 2);
}

void kmain(void) {
    uint32_t wave_bytes;
    tsc_calibrate();
    boot_tsc = rdtsc();
    serial_write("Val kernel\r\n", 12);
    serial_write("TSC ", 4);
    serial_hex16((uint32_t)(g_tsc_hz >> 16));
    serial_write("\r\n", 2);
    /* Stage2 parks the Wave payload at 0x30000. Copy after BSS clear. */
    wave_bytes = *(uint32_t *)(uintptr_t)0x8020;
    if (wave_bytes > 0 && wave_bytes < 0x1F0000u) {
        kmemcpy((void *)(uintptr_t)CODE_BASE, (const void *)(uintptr_t)0x30000, wave_bytes);
    }
    setup_syscall();
    os_boot();
    gpu_probe();
    gl_init_vbe();
    gpu_publish_iface();
    serial_write("GPU ", 4);
    serial_hex16(g_gpu_vendor);
    serial_write(":", 1);
    serial_hex16(g_gpu_device);
    if (g_gpu_ready) serial_write(" cuda", 5);
    else serial_write(" compute", 8);
    if (g_gl_ready) serial_write(" gl\r\n", 5);
    else serial_write(" vbe\r\n", 6);
    hw_probe();
    disk_boot();
    dev_scan();
    svc_boot();
    if (!vol_load()) {
        g_heap_lba = g_data_lba + VOL_SUPER + VOL_NODES;
        g_next_id = 1;
        fs_add("/", 1);
        fs_add("/out", 1);
        for (int i = 0; i < FS_MAX; i++) fs[i].dirty = fs[i].used;
        vol_flush();
    } else {
        if (fs_find("/") < 0) fs_add("/", 1);
        if (fs_find("/out") < 0) fs_add("/out", 1);
        vol_flush();
    }
    kstrcpy(cwd, "/");

    publish_dispatch();

    static char arg0[] = "val.wave";
    uint64_t *stack = (uint64_t *)(uintptr_t)0x8F0000;
    stack[0] = 1;
    stack[1] = (uint64_t)(uintptr_t)arg0;
    stack[2] = 0;
    stack[3] = 0;

    serial_write("Val jump Wave\r\n", 15);
    uint64_t start = CODE_BASE + *(uint32_t *)(uintptr_t)0x3030;
    __asm__ volatile(
        "mov %0, %%rsp\n"
        "jmp *%1\n"
        :
        : "r"(stack), "r"(start)
        : "memory");
}
