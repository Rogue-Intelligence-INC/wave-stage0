/* AHCI and NVMe block I/O. VALVOL2 uses this when the boot disk is not ATA. */

#include <stdint.h>
#include <stddef.h>

uint32_t pci_read(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off);
void pci_write(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off, uint32_t v);
uint32_t mmio_r32(uint64_t addr);
void mmio_w32(uint64_t addr, uint32_t v);
uint64_t mmio_r64(uint64_t addr);
void mmio_w64(uint64_t addr, uint64_t v);

#define AHCI_CL   0x1200000ull
#define AHCI_FIS  0x1201000ull
#define AHCI_CT   0x1202000ull
#define AHCI_BUF  0x1203000ull
#define NVME_ASQ  0x1210000ull
#define NVME_ACQ  0x1211000ull
#define NVME_ISQ  0x1212000ull
#define NVME_ICQ  0x1213000ull
#define NVME_BUF  0x1214000ull

static int g_kind; /* 1 ahci, 2 nvme */
static uint64_t g_abar;
static uint32_t g_port;
static uint64_t g_nvme;
static uint32_t g_dstrd;
static uint16_t g_asq_tail, g_acq_head, g_iosq_tail, g_iocq_head;
static uint8_t g_acq_phase = 1, g_iocq_phase = 1;
static uint16_t g_cid = 1;

static void zero(void *p, uint32_t n) {
    uint8_t *b = p;
    while (n--) *b++ = 0;
}
static void copy(void *d, const void *s, uint32_t n) {
    uint8_t *a = d;
    const uint8_t *b = s;
    while (n--) *a++ = *b++;
}
static uint64_t pci_bar(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off) {
    uint32_t lo = pci_read(bus, slot, func, off);
    uint64_t addr;
    if (lo & 1u) return 0;
    addr = lo & ~0xFull;
    if ((lo & 6u) == 4u) addr |= (uint64_t)pci_read(bus, slot, func, (uint8_t)(off + 4)) << 32;
    return addr;
}
static void pci_enable(uint8_t bus, uint8_t slot, uint8_t func) {
    uint32_t cmd = pci_read(bus, slot, func, 0x04);
    pci_write(bus, slot, func, 0x04, cmd | 0x6u);
}
static int wait32(uint64_t addr, uint32_t mask, uint32_t want, int spins) {
    int i;
    for (i = 0; i < spins; i++) if ((mmio_r32(addr) & mask) == want) return 0;
    return -1;
}

static int ahci_find(void) {
    uint8_t bus, slot, func;
    for (bus = 0; bus < 8; bus++) {
        for (slot = 0; slot < 32; slot++) {
            for (func = 0; func < 8; func++) {
                uint32_t id = pci_read(bus, slot, func, 0);
                uint32_t cls;
                if (id == 0xFFFFFFFFu) {
                    if (func == 0) break;
                    continue;
                }
                cls = pci_read(bus, slot, func, 0x08);
                if (((cls >> 24) & 0xFFu) == 0x01 && ((cls >> 16) & 0xFFu) == 0x06) {
                    uint32_t pi, i;
                    pci_enable(bus, slot, func);
                    g_abar = pci_bar(bus, slot, func, 0x24);
                    if (!g_abar) continue;
                    mmio_w32(g_abar + 0x04, mmio_r32(g_abar + 0x04) | (1u << 31));
                    pi = mmio_r32(g_abar + 0x0C);
                    for (i = 0; i < 32; i++) {
                        uint64_t port;
                        uint32_t ssts;
                        if ((pi & (1u << i)) == 0) continue;
                        port = g_abar + 0x100 + i * 0x80;
                        ssts = mmio_r32(port + 0x28);
                        if ((ssts & 0x0Fu) != 3u) continue;
                        g_port = i;
                        mmio_w32(port + 0x18, mmio_r32(port + 0x18) & ~1u);
                        wait32(port + 0x18, 0x8000u, 0, 100000);
                        mmio_w32(port + 0x18, mmio_r32(port + 0x18) & ~0x10u);
                        wait32(port + 0x18, 0x4000u, 0, 100000);
                        mmio_w64(port + 0x00, AHCI_CL);
                        mmio_w64(port + 0x08, AHCI_FIS);
                        mmio_w32(port + 0x30, mmio_r32(port + 0x30) | 0x10u);
                        mmio_w32(port + 0x18, mmio_r32(port + 0x18) | 1u);
                        return 0;
                    }
                }
                if (func == 0 && ((pci_read(bus, slot, 0, 0x0C) >> 16) & 0x80u) == 0) break;
            }
        }
    }
    return -1;
}

static int ahci_rw(uint32_t lba, int write, uint8_t *buf) {
    uint64_t port = g_abar + 0x100 + g_port * 0x80;
    uint8_t *cl = (uint8_t *)(uintptr_t)AHCI_CL;
    uint8_t *ct = (uint8_t *)(uintptr_t)AHCI_CT;
    uint8_t *fis;
    uint32_t i;
    if (write) copy((void *)(uintptr_t)AHCI_BUF, buf, 512);
    zero(cl, 1024);
    zero(ct, 256);
    *(uint16_t *)(cl + 0) = 5;
    if (write) *(uint16_t *)(cl + 0) |= 0x40;
    *(uint16_t *)(cl + 2) = 1;
    *(uint32_t *)(cl + 8) = (uint32_t)AHCI_CT;
    *(uint32_t *)(cl + 12) = 0;
    fis = ct;
    fis[0] = 0x27;
    fis[1] = 0x80;
    fis[2] = write ? 0x35 : 0x25;
    fis[4] = (uint8_t)lba;
    fis[5] = (uint8_t)(lba >> 8);
    fis[6] = (uint8_t)(lba >> 16);
    fis[7] = 0x40;
    fis[8] = (uint8_t)(lba >> 24);
    fis[12] = 1;
    *(uint32_t *)(ct + 0x80) = (uint32_t)AHCI_BUF;
    *(uint32_t *)(ct + 0x84) = 0;
    *(uint32_t *)(ct + 0x8C) = 511;
    mmio_w32(port + 0x10, 0xFFFFFFFFu);
    __asm__ volatile("" ::: "memory");
    mmio_w32(port + 0x38, 1);
    for (i = 0; i < 1000000; i++) {
        if ((mmio_r32(port + 0x38) & 1u) == 0) {
            if (!write) copy(buf, (void *)(uintptr_t)AHCI_BUF, 512);
            return 0;
        }
        if (mmio_r32(port + 0x10) & (1u << 30)) return -1;
    }
    return -1;
}

static uint64_t nvme_db(uint32_t qid, int cq) {
    uint32_t stride = 4u << g_dstrd;
    return g_nvme + 0x1000 + (2u * qid + (cq ? 1u : 0u)) * stride;
}
static int nvme_wait(uint64_t cq, uint16_t *head, uint8_t *phase, uint16_t qsz) {
    int i;
    for (i = 0; i < 1000000; i++) {
        uint8_t *e = (uint8_t *)(uintptr_t)(cq + (uint64_t)(*head) * 16u);
        uint16_t st = *(uint16_t *)(e + 14);
        if ((st & 1u) == *phase) {
            *head = (uint16_t)((*head + 1u) % qsz);
            if (*head == 0) *phase ^= 1u;
            return ((st >> 1) & 0x7FFu) ? -1 : 0;
        }
    }
    return -1;
}
static int nvme_admin(uint8_t op, uint32_t nsid, uint64_t prp, uint32_t cdw10, uint32_t cdw11) {
    uint8_t *sq = (uint8_t *)(uintptr_t)(NVME_ASQ + (uint64_t)g_asq_tail * 64u);
    zero(sq, 64);
    sq[0] = op;
    *(uint16_t *)(sq + 2) = g_cid++;
    *(uint32_t *)(sq + 4) = nsid;
    *(uint64_t *)(sq + 24) = prp;
    *(uint32_t *)(sq + 40) = cdw10;
    *(uint32_t *)(sq + 44) = cdw11;
    g_asq_tail = (uint16_t)((g_asq_tail + 1u) % 16u);
    mmio_w32(nvme_db(0, 0), g_asq_tail);
    if (nvme_wait(NVME_ACQ, &g_acq_head, &g_acq_phase, 16) != 0) return -1;
    mmio_w32(nvme_db(0, 1), g_acq_head);
    return 0;
}
static int nvme_find(void) {
    uint8_t bus, slot, func;
    for (bus = 0; bus < 8; bus++) {
        for (slot = 0; slot < 32; slot++) {
            for (func = 0; func < 8; func++) {
                uint32_t id = pci_read(bus, slot, func, 0);
                uint32_t cls, cc;
                uint64_t cap;
                if (id == 0xFFFFFFFFu) {
                    if (func == 0) break;
                    continue;
                }
                cls = pci_read(bus, slot, func, 0x08);
                if (((cls >> 24) & 0xFFu) == 0x01 && ((cls >> 16) & 0xFFu) == 0x08) {
                    pci_enable(bus, slot, func);
                    g_nvme = pci_bar(bus, slot, func, 0x10);
                    if (!g_nvme) continue;
                    cap = mmio_r64(g_nvme);
                    g_dstrd = (uint32_t)((cap >> 32) & 0xFu);
                    cc = mmio_r32(g_nvme + 0x14);
                    mmio_w32(g_nvme + 0x14, cc & ~1u);
                    wait32(g_nvme + 0x1C, 1u, 0u, 1000000);
                    zero((void *)(uintptr_t)NVME_ASQ, 16 * 64);
                    zero((void *)(uintptr_t)NVME_ACQ, 16 * 16);
                    mmio_w32(g_nvme + 0x24, (15u << 16) | 15u);
                    mmio_w64(g_nvme + 0x28, NVME_ASQ);
                    mmio_w64(g_nvme + 0x30, NVME_ACQ);
                    mmio_w32(g_nvme + 0x14, 0x00460001u);
                    if (wait32(g_nvme + 0x1C, 1u, 1u, 1000000) != 0) continue;
                    g_asq_tail = 0;
                    g_acq_head = 0;
                    g_acq_phase = 1;
                    if (nvme_admin(0x06, 0, NVME_BUF, 1, 0) != 0) continue;
                    if (nvme_admin(0x06, 1, NVME_BUF, 0, 0) != 0) continue;
                    if (nvme_admin(0x05, 0, NVME_ICQ, 1u | (15u << 16), 1u) != 0) continue;
                    if (nvme_admin(0x01, 0, NVME_ISQ, 1u | (15u << 16), 1u | (1u << 16)) != 0) continue;
                    g_iosq_tail = 0;
                    g_iocq_head = 0;
                    g_iocq_phase = 1;
                    zero((void *)(uintptr_t)NVME_ISQ, 16 * 64);
                    zero((void *)(uintptr_t)NVME_ICQ, 16 * 16);
                    return 0;
                }
                if (func == 0 && ((pci_read(bus, slot, 0, 0x0C) >> 16) & 0x80u) == 0) break;
            }
        }
    }
    return -1;
}
static int nvme_rw(uint32_t lba, int write, uint8_t *buf) {
    uint8_t *sq = (uint8_t *)(uintptr_t)(NVME_ISQ + (uint64_t)g_iosq_tail * 64u);
    if (write) copy((void *)(uintptr_t)NVME_BUF, buf, 512);
    zero(sq, 64);
    sq[0] = write ? 0x01 : 0x02;
    *(uint16_t *)(sq + 2) = g_cid++;
    *(uint32_t *)(sq + 4) = 1;
    *(uint64_t *)(sq + 24) = NVME_BUF;
    *(uint32_t *)(sq + 40) = lba;
    *(uint32_t *)(sq + 48) = 0;
    g_iosq_tail = (uint16_t)((g_iosq_tail + 1u) % 16u);
    mmio_w32(nvme_db(1, 0), g_iosq_tail);
    if (nvme_wait(NVME_ICQ, &g_iocq_head, &g_iocq_phase, 16) != 0) return -1;
    mmio_w32(nvme_db(1, 1), g_iocq_head);
    if (!write) copy(buf, (void *)(uintptr_t)NVME_BUF, 512);
    return 0;
}

int blk_kind(void) { return g_kind; }
int blk_scan(void) {
    int n = 0;
    uint8_t sec[512];
    if (ahci_find() == 0 && ahci_rw(0, 0, sec) == 0) n |= 1;
    if (nvme_find() == 0 && nvme_rw(0, 0, sec) == 0) n |= 2;
    return n;
}
int blk_probe(void) {
    uint8_t sec[512];
    g_kind = 0;
    if (ahci_find() == 0 && ahci_rw(0, 0, sec) == 0) {
        g_kind = 1;
        return 1;
    }
    if (nvme_find() == 0 && nvme_rw(0, 0, sec) == 0) {
        g_kind = 2;
        return 2;
    }
    return 0;
}
int blk_rw(uint32_t lba, int write, uint8_t *buf) {
    if (g_kind == 1) return ahci_rw(lba, write, buf);
    if (g_kind == 2) return nvme_rw(lba, write, buf);
    return -1;
}
int blk_rw_ahci(uint32_t lba, int write, uint8_t *buf) {
    if (!g_abar && ahci_find() != 0) return -1;
    return ahci_rw(lba, write, buf);
}
int blk_rw_nvme(uint32_t lba, int write, uint8_t *buf) {
    if (!g_nvme && nvme_find() != 0) return -1;
    return nvme_rw(lba, write, buf);
}
