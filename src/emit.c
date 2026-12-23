#include "wave.h"

#include <stdlib.h>
#include <string.h>

static void put16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
}
static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static void put64(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static uint8_t *build_elf(const Image *img, size_t *out_n) {
    const size_t ehdr = 64, phdr = 56, phnum = 2;
    const size_t hdr = ehdr + phdr * phnum;
    const size_t rx_off = 0x1000;
    size_t rx_filesz = img->n + img->nro;
    size_t rx_memsz = rx_filesz;
    size_t rw_off = rx_off + ((rx_filesz + 0xfff) & ~0xfffu);
    size_t file_n = rw_off; /* RW is BSS only */
    uint8_t *f = calloc(1, file_n);
    if (!f) die("out of memory");

    f[0] = 0x7f; f[1] = 'E'; f[2] = 'L'; f[3] = 'F';
    f[4] = 2; f[5] = 1; f[6] = 1;
    put16(f + 16, 2);          /* ET_EXEC */
    put16(f + 18, 62);         /* EM_X86_64 */
    put32(f + 20, 1);
    put64(f + 24, WAVE_CODE_BASE);
    put64(f + 32, ehdr);
    put16(f + 52, 64);
    put16(f + 54, 56);
    put16(f + 56, 2);

    uint8_t *p0 = f + ehdr;
    put32(p0 + 0, 1);          /* PT_LOAD */
    put32(p0 + 4, 5);          /* R+X */
    put64(p0 + 8, rx_off);
    put64(p0 + 16, WAVE_CODE_BASE);
    put64(p0 + 24, WAVE_CODE_BASE);
    put64(p0 + 32, rx_filesz);
    put64(p0 + 40, rx_memsz);
    put64(p0 + 48, 0x1000);

    uint8_t *p1 = f + ehdr + phdr;
    put32(p1 + 0, 1);
    put32(p1 + 4, 6);          /* R+W */
    put64(p1 + 8, rw_off);
    put64(p1 + 16, WAVE_MEM_BASE);
    put64(p1 + 24, WAVE_MEM_BASE);
    put64(p1 + 32, 0);
    put64(p1 + 40, WAVE_MEM_SIZE);
    put64(p1 + 48, 0x1000);

    memcpy(f + rx_off, img->code, img->n);
    memcpy(f + rx_off + img->n, img->ro, img->nro);
    *out_n = file_n;
    (void)hdr;
    return f;
}

int emit_elf(const char *path, const Image *img) {
    size_t n = 0;
    uint8_t *f = build_elf(img, &n);
    FILE *fp = fopen(path, "wb");
    if (!fp) { free(f); return -1; }
    fwrite(f, 1, n, fp);
    fclose(fp);
    free(f);
    return 0;
}

int emit_wave(const char *path, const Image *img) {
    size_t payload = img->n + img->nro;
    size_t n = WAVE_FILE_HDR + payload;
    uint8_t *f = calloc(1, n);
    if (!f) die("out of memory");
    f[0] = 'W'; f[1] = 'A'; f[2] = 'V'; f[3] = 'E';
    f[4] = WAVE_FILE_VER;
    f[5] = 0;
    if (img->entry_offset > UINT16_MAX - WAVE_FILE_HDR) die("native entry outside Wave header range");
    put16(f + 6, (uint16_t)(WAVE_FILE_HDR + img->entry_offset));
    memcpy(f + WAVE_FILE_HDR, img->code, img->n);
    memcpy(f + WAVE_FILE_HDR + img->n, img->ro, img->nro);
    FILE *fp = fopen(path, "wb");
    if (!fp) { free(f); return -1; }
    fwrite(f, 1, n, fp);
    fclose(fp);
    free(f);
    return 0;
}

static int write_file(const char *path, uint8_t *f, size_t n) {
    FILE *fp = fopen(path, "wb");
    if (!fp) { free(f); return -1; }
    fwrite(f, 1, n, fp);
    fclose(fp);
    free(f);
    return 0;
}

static uint8_t *build_pe(const Image *img, size_t *out_n) {
    const size_t file_align = 0x200, sect_align = 0x1000;
    const size_t hdr_raw = 0x200;
    size_t rx_filesz = img->n + img->nro;
    size_t rx_raw = (rx_filesz + file_align - 1) & ~(file_align - 1);
    size_t mem_virt = (WAVE_MEM_SIZE + sect_align - 1) & ~(sect_align - 1);
    size_t file_n = hdr_raw + rx_raw;
    uint8_t *f = calloc(1, file_n);
    uint8_t *opt, *sec;
    if (!f) die("out of memory");

    f[0] = 'M'; f[1] = 'Z';
    put32(f + 0x3c, 0x40);
    f[0x40] = 'P'; f[0x41] = 'E';
    put16(f + 0x44, 0x8664);
    put16(f + 0x46, 2);
    put16(f + 0x54, 240);
    put16(f + 0x56, 0x0022);

    opt = f + 0x58;
    put16(opt + 0, 0x20b);
    opt[2] = 1;
    put32(opt + 16, 0x1000);
    put32(opt + 20, 0x1000);
    put64(opt + 24, 0x400000);
    put32(opt + 32, (uint32_t)sect_align);
    put32(opt + 36, (uint32_t)file_align);
    put16(opt + 40, 6);
    put16(opt + 48, 6);
    put32(opt + 56, (uint32_t)(0x200000 + mem_virt));
    put32(opt + 60, (uint32_t)hdr_raw);
    put16(opt + 68, 3);
    put64(opt + 72, 0x100000);
    put64(opt + 80, 0x1000);
    put64(opt + 88, 0x100000);
    put64(opt + 96, 0x1000);
    put32(opt + 108, 16);

    sec = f + 0x58 + 240;
    memcpy(sec, ".text", 5);
    put32(sec + 8, (uint32_t)rx_filesz);
    put32(sec + 12, 0x1000);
    put32(sec + 16, (uint32_t)rx_raw);
    put32(sec + 20, (uint32_t)hdr_raw);
    put32(sec + 36, 0x60000020);

    sec += 40;
    memcpy(sec, ".bss", 4);
    put32(sec + 8, WAVE_MEM_SIZE);
    put32(sec + 12, 0x200000);
    put32(sec + 36, 0xC0000080);

    memcpy(f + hdr_raw, img->code, img->n);
    memcpy(f + hdr_raw + img->n, img->ro, img->nro);
    *out_n = file_n;
    return f;
}

int emit_pe(const char *path, const Image *img) {
    size_t n = 0;
    return write_file(path, build_pe(img, &n), n);
}

static uint8_t *build_macho(const Image *img, size_t *out_n) {
    const size_t hdr = 32, seg = 72, sect = 80;
    const size_t ncmds = 2;
    const size_t sizeofcmds = (seg + sect) + seg;
    const size_t rx_off = 0x1000;
    size_t rx_filesz = img->n + img->nro;
    size_t rx_memsz = (rx_filesz + 0xfff) & ~0xfffu;
    size_t file_n = rx_off + rx_filesz;
    uint8_t *f = calloc(1, file_n);
    uint8_t *p;
    if (!f) die("out of memory");

    put32(f + 0, 0xfeedfacf);
    put32(f + 4, 0x01000007);
    put32(f + 8, 3);
    put32(f + 12, 2);
    put32(f + 16, (uint32_t)ncmds);
    put32(f + 20, (uint32_t)sizeofcmds);
    put32(f + 24, 1);

    p = f + hdr;
    put32(p + 0, 0x19);
    put32(p + 4, (uint32_t)(seg + sect));
    memcpy(p + 8, "__TEXT", 6);
    put64(p + 24, WAVE_CODE_BASE);
    put64(p + 32, rx_memsz);
    put64(p + 40, rx_off);
    put64(p + 48, rx_filesz);
    put32(p + 56, 5);
    put32(p + 60, 5);
    put32(p + 64, 1);

    p += seg;
    memcpy(p + 0, "__text", 6);
    memcpy(p + 16, "__TEXT", 6);
    put64(p + 32, WAVE_CODE_BASE);
    put64(p + 40, rx_filesz);
    put32(p + 48, (uint32_t)rx_off);
    put32(p + 52, 4);
    put32(p + 64, 0x80000400);

    p = f + hdr + seg + sect;
    put32(p + 0, 0x19);
    put32(p + 4, (uint32_t)seg);
    memcpy(p + 8, "__DATA", 6);
    put64(p + 24, WAVE_MEM_BASE);
    put64(p + 32, WAVE_MEM_SIZE);
    put32(p + 56, 3);
    put32(p + 60, 3);

    memcpy(f + rx_off, img->code, img->n);
    memcpy(f + rx_off + img->n, img->ro, img->nro);
    *out_n = file_n;
    return f;
}

int emit_macho(const char *path, const Image *img) {
    size_t n = 0;
    return write_file(path, build_macho(img, &n), n);
}
