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
    put16(f + 6, WAVE_FILE_HDR);
    memcpy(f + WAVE_FILE_HDR, img->code, img->n);
    memcpy(f + WAVE_FILE_HDR + img->n, img->ro, img->nro);
    FILE *fp = fopen(path, "wb");
    if (!fp) { free(f); return -1; }
    fwrite(f, 1, n, fp);
    fclose(fp);
    free(f);
    return 0;
}
