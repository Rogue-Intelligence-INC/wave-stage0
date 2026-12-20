/* Val device inventory and generic class drivers.
   Interfaces follow public AHCI, NVMe, xHCI, e1000, and virtio register maps. */

#include <stdint.h>
#include <stddef.h>

#define MEM_BASE 0x600000ull
#define DEV_TAB  0x3200u
#define DEV_MAX  32
#define DEV_REC  32

uint32_t pci_read(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off);
void pci_write(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off, uint32_t v);
uint32_t mmio_r32(uint64_t addr);
void mmio_w32(uint64_t addr, uint32_t v);
uint8_t mmio_r8(uint64_t addr);
void mmio_w8(uint64_t addr, uint8_t v);
uint64_t mmio_r64(uint64_t addr);
void serial_putc(char c);
void serial_write(const char *s, size_t n);

static uint8_t *M = (uint8_t *)(uintptr_t)MEM_BASE;
static uint32_t g_n;
static uint32_t g_bound;
static uint32_t g_fp;

static void wr32(uint32_t off, uint32_t v) { *(uint32_t *)(M + off) = v; }
static uint32_t rd32(uint32_t off) { return *(uint32_t *)(M + off); }

static void serial_hex8(uint32_t v) {
    static const char *h = "0123456789abcdef";
    char b[2];
    b[0] = h[(v >> 4) & 15u];
    b[1] = h[v & 15u];
    serial_write(b, 2);
}
static void serial_hex16(uint32_t v) {
    serial_hex8(v >> 8);
    serial_hex8(v);
}
static void serial_dec(uint32_t v) {
    char b[10];
    int n = 0;
    if (!v) { serial_write("0", 1); return; }
    while (v && n < 10) { b[n++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (n--) serial_write(&b[n], 1);
}

static inline void outb(uint16_t p, uint8_t v) {
    __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(p));
}
static inline uint8_t inb(uint16_t p) {
    uint8_t v;
    __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(p));
    return v;
}

static int wait_ms_flag32(uint64_t addr, uint32_t mask, uint32_t want, int spins) {
    int i;
    for (i = 0; i < spins; i++) {
        if ((mmio_r32(addr) & mask) == want) return 0;
    }
    return -1;
}

static uint64_t pci_bar(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off) {
    uint32_t lo = pci_read(bus, slot, func, off);
    uint64_t addr;
    if (lo & 1u) return lo & ~3ull;
    addr = lo & ~0xFull;
    if ((lo & 6u) == 4u) addr |= (uint64_t)pci_read(bus, slot, func, (uint8_t)(off + 4)) << 32;
    return addr;
}

static void pci_enable(uint8_t bus, uint8_t slot, uint8_t func) {
    uint32_t cmd = pci_read(bus, slot, func, 0x04);
    pci_write(bus, slot, func, 0x04, cmd | 0x6u);
}

static int bind_ahci(uint8_t bus, uint8_t slot, uint8_t func, uint32_t *ports_out) {
    uint64_t abar;
    uint32_t pi, ports = 0, i;
    pci_enable(bus, slot, func);
    abar = pci_bar(bus, slot, func, 0x24);
    if (!abar) return 0;
    mmio_w32(abar + 0x04, mmio_r32(abar + 0x04) | (1u << 31));
    pi = mmio_r32(abar + 0x0C);
    for (i = 0; i < 32; i++) {
        if (pi & (1u << i)) {
            uint32_t ssts = mmio_r32(abar + 0x100 + i * 0x80 + 0x28);
            ports++;
            if ((ssts & 0x0Fu) == 3u) ports |= 0x100u;
        }
    }
    *ports_out = ports;
    return 1;
}

static int bind_nvme(uint8_t bus, uint8_t slot, uint8_t func, uint32_t *ver_out) {
    uint64_t bar;
    uint32_t cc;
    pci_enable(bus, slot, func);
    bar = pci_bar(bus, slot, func, 0x10);
    if (!bar) return 0;
    *ver_out = mmio_r32(bar + 0x08);
    if (!mmio_r64(bar + 0x00)) return 0;
    cc = mmio_r32(bar + 0x14);
    mmio_w32(bar + 0x14, cc | 1u);
    if (wait_ms_flag32(bar + 0x1C, 1u, 1u, 1000000) != 0) return 1;
    return 2;
}

static int bind_xhci(uint8_t bus, uint8_t slot, uint8_t func, uint32_t *ports_out) {
    uint64_t bar;
    uint8_t cap;
    uint32_t hcs1, op, i, ports, live = 0;
    pci_enable(bus, slot, func);
    bar = pci_bar(bus, slot, func, 0x10);
    if (!bar) return 0;
    cap = mmio_r8(bar);
    hcs1 = mmio_r32(bar + 4);
    ports = (hcs1 >> 24) & 0xFFu;
    op = (uint32_t)cap;
    mmio_w32(bar + op, mmio_r32(bar + op) & ~1u);
    wait_ms_flag32(bar + op + 4, 1u, 1u, 100000);
    mmio_w32(bar + op, mmio_r32(bar + op) | 2u);
    if (wait_ms_flag32(bar + op, 2u, 0u, 1000000) != 0) {
        *ports_out = ports;
        return 1;
    }
    for (i = 0; i < ports && i < 16; i++) {
        uint32_t portsc = mmio_r32(bar + op + 0x400 + i * 0x10);
        if (portsc & 1u) live++;
    }
    *ports_out = ports | (live << 8);
    return 2;
}

static int bind_e1000(uint8_t bus, uint8_t slot, uint8_t func, uint32_t *mac_out) {
    uint64_t bar;
    uint32_t ctrl, mac, link;
    pci_enable(bus, slot, func);
    bar = pci_bar(bus, slot, func, 0x10);
    if (!bar) return 0;
    ctrl = mmio_r32(bar + 0x0000);
    mmio_w32(bar + 0x0000, ctrl | (1u << 26));
    wait_ms_flag32(bar + 0x0000, 1u << 26, 0u, 100000);
    mac = mmio_r32(bar + 0x5400);
    link = (mmio_r32(bar + 0x0008) & 2u) ? 1u : 0u;
    *mac_out = mac;
    wr32(0x3050, link);
    wr32(0x3054, mac);
    return mac ? 2 : 1;
}

static int bind_virtio(uint8_t bus, uint8_t slot, uint8_t func) {
    pci_enable(bus, slot, func);
    return pci_bar(bus, slot, func, 0x10) ? 1 : 0;
}

static int bind_display(uint8_t bus, uint8_t slot, uint8_t func) {
    pci_enable(bus, slot, func);
    return rd32(0x1014) ? 2 : 1;
}

static int ps2_wait_in(void) {
    int i;
    for (i = 0; i < 100000; i++) if (inb(0x64) & 1u) return 0;
    return -1;
}
static int ps2_wait_out(void) {
    int i;
    for (i = 0; i < 100000; i++) if ((inb(0x64) & 2u) == 0) return 0;
    return -1;
}
static int bind_mouse(void) {
    uint8_t ack;
    if (ps2_wait_out() != 0) return 0;
    outb(0x64, 0xA8);
    if (ps2_wait_out() != 0) return 0;
    outb(0x64, 0xD4);
    if (ps2_wait_out() != 0) return 0;
    outb(0x60, 0xF4);
    if (ps2_wait_in() != 0) return 1;
    ack = inb(0x60);
    return ack == 0xFA ? 2 : 1;
}

static void add_dev(uint32_t loc, uint32_t ids, uint32_t cls, uint32_t bar,
                    uint32_t driver, uint32_t bind, uint32_t score) {
    uint32_t rec;
    if (g_n >= DEV_MAX) return;
    rec = DEV_TAB + 32u + g_n * DEV_REC;
    wr32(rec + 0, loc);
    wr32(rec + 4, ids);
    wr32(rec + 8, cls);
    wr32(rec + 12, bar);
    wr32(rec + 16, driver);
    wr32(rec + 20, bind);
    wr32(rec + 24, score);
    wr32(rec + 28, 0);
    g_fp = g_fp * 33u + ids + cls + loc;
    if (bind >= 2) g_bound++;
    g_n++;
}

static uint32_t class_driver(uint8_t base, uint8_t sub, uint8_t prog, uint16_t vendor) {
    if (vendor == 0x1AF4) return 9;
    if (base == 0x01 && sub == 0x01) return 1;
    if (base == 0x01 && sub == 0x06) return 2;
    if (base == 0x01 && sub == 0x08) return 3;
    if (base == 0x0C && sub == 0x03) return 4;
    if (base == 0x02) return 5;
    if (base == 0x03) return 6;
    if (base == 0x04) return 12;
    if (base == 0x06) return 11;
    if (base == 0x0C && sub == 0x05) return 7;
    (void)prog;
    return 0;
}

void dev_scan(void) {
    uint8_t bus, slot, func;
    uint32_t extra = 0;
    g_n = 0;
    g_bound = 0;
    g_fp = 5381;
    wr32(DEV_TAB + 0, 0x56414C44u);
    for (bus = 0; bus < 8; bus++) {
        for (slot = 0; slot < 32; slot++) {
            for (func = 0; func < 8; func++) {
                uint32_t id = pci_read(bus, slot, func, 0);
                uint32_t cls, bar, driver, bind = 0, score = 0;
                uint16_t vendor, device;
                uint8_t base, sub, prog;
                if (id == 0xFFFFFFFFu) {
                    if (func == 0) break;
                    continue;
                }
                vendor = (uint16_t)id;
                device = (uint16_t)(id >> 16);
                cls = pci_read(bus, slot, func, 0x08);
                base = (uint8_t)(cls >> 24);
                sub = (uint8_t)(cls >> 16);
                prog = (uint8_t)(cls >> 8);
                bar = (uint32_t)pci_bar(bus, slot, func, 0x10);
                driver = class_driver(base, sub, prog, vendor);
                if (driver == 1) bind = 2;
                else if (driver == 2) bind = bind_ahci(bus, slot, func, &extra) ? 2 : 1;
                else if (driver == 3) bind = (uint32_t)bind_nvme(bus, slot, func, &extra);
                else if (driver == 4) bind = (uint32_t)bind_xhci(bus, slot, func, &extra);
                else if (driver == 5 && vendor == 0x8086) bind = (uint32_t)bind_e1000(bus, slot, func, &extra);
                else if (driver == 5) { pci_enable(bus, slot, func); bind = 1; }
                else if (driver == 6) bind = (uint32_t)bind_display(bus, slot, func);
                else if (driver == 9) bind = (uint32_t)bind_virtio(bus, slot, func);
                else if (driver == 11 || driver == 12) { pci_enable(bus, slot, func); bind = 1; }
                else if (vendor == 0x10DE) { driver = 10; pci_enable(bus, slot, func); bind = 1; }
                else bind = 0;
                score = bind * 100u + (driver ? 20u : 0u);
                add_dev(((uint32_t)bus << 16) | ((uint32_t)slot << 8) | func,
                        (uint32_t)vendor | ((uint32_t)device << 16),
                        cls, bar, driver, bind, score);
                if (func == 0 && ((pci_read(bus, slot, 0, 0x0C) >> 16) & 0x80u) == 0) break;
            }
        }
    }
    add_dev(0x10000u, 0, 0x07000000u, 0x3F8, 8, 2, 220);
    add_dev(0x10001u, 0, 0x09000000u, 0x60, 7, 2, 220);
    add_dev(0x10002u, 0, 0x09010000u, 0x60, 7, (uint32_t)bind_mouse(), 120);
    add_dev(0x10003u, 0, 0x08000000u, 0x40, 13, 2, 220);
    if (rd32(0x1014)) add_dev(0x10004u, 0, 0x03000000u, rd32(0x1000), 6, 2, 220);
    wr32(DEV_TAB + 4, g_n);
    wr32(DEV_TAB + 8, g_bound);
    wr32(DEV_TAB + 12, g_fp);
    serial_write("DEV ", 4);
    serial_dec(g_n);
    serial_write(" bound ", 7);
    serial_dec(g_bound);
    serial_write("\r\n", 2);
    {
        uint32_t i;
        for (i = 0; i < g_n; i++) {
            uint32_t rec = DEV_TAB + 32u + i * DEV_REC;
            uint32_t loc = rd32(rec + 0);
            uint32_t ids = rd32(rec + 4);
            uint32_t cls = rd32(rec + 8);
            serial_hex8(loc >> 16);
            serial_write(":", 1);
            serial_hex8(loc >> 8);
            serial_write(".", 1);
            serial_hex8(loc);
            serial_write(" ", 1);
            serial_hex16(ids);
            serial_write(":", 1);
            serial_hex16(ids >> 16);
            serial_write(" ", 1);
            serial_hex8(cls >> 24);
            serial_hex8(cls >> 16);
            serial_write(" drv ", 5);
            serial_dec(rd32(rec + 16));
            serial_write(" bind ", 6);
            serial_dec(rd32(rec + 20));
            serial_write("\r\n", 2);
        }
    }
}
