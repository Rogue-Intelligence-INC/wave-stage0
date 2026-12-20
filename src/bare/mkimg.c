#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static uint8_t *read_all(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    long sz;
    uint8_t *b;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    sz = ftell(f);
    rewind(f);
    b = malloc((size_t)sz);
    if (!b || fread(b, 1, (size_t)sz, f) != (size_t)sz) {
        free(b);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *n = (size_t)sz;
    return b;
}

static size_t pad512(size_t n) { return (n + 511u) & ~511u; }

int main(int argc, char **argv) {
    const char *boot_path, *stage_path, *kern_path, *wave_path, *out_path;
    uint8_t *boot, *stage, *kern, *wave, *img;
    size_t bn, sn, kn, wn, img_n, off;
    uint32_t stage_secs, kern_lba, kern_secs, wave_lba, wave_secs, data_lba, data_secs;

    if (argc != 6) {
        fprintf(stderr, "usage: mkimg boot.bin stage2.bin kernel.bin val.wave out.img\n");
        return 1;
    }
    boot_path = argv[1];
    stage_path = argv[2];
    kern_path = argv[3];
    wave_path = argv[4];
    out_path = argv[5];

    boot = read_all(boot_path, &bn);
    stage = read_all(stage_path, &sn);
    kern = read_all(kern_path, &kn);
    wave = read_all(wave_path, &wn);
    if (!boot || !stage || !kern || !wave) {
        fprintf(stderr, "cannot read inputs\n");
        return 1;
    }
    if (bn != 512 || boot[510] != 0x55 || boot[511] != 0xAA) {
        fprintf(stderr, "bad boot sector size=%zu\n", bn);
        return 1;
    }
    if (sn < 64 || memcmp(stage, "VALBARE1", 8) != 0) {
        fprintf(stderr, "bad stage2\n");
        return 1;
    }
    if (wn < 16 || memcmp(wave, "WAVE", 4) != 0) {
        fprintf(stderr, "bad wave file\n");
        return 1;
    }

    stage_secs = (uint32_t)(pad512(sn) / 512);
    kern_lba = 1 + stage_secs;
    kern_secs = (uint32_t)(pad512(kn) / 512);
    wave_lba = kern_lba + kern_secs;
    wave_secs = (uint32_t)(pad512(wn - 16) / 512);
    img_n = 512 + pad512(sn) + pad512(kn) + pad512(wn - 16);
    if (img_n < 1474560) img_n = 1474560;
    data_lba = (uint32_t)(img_n / 512);
    /* VALVOL2: super + 128 containers * 256 bytes + 8 MiB extent heap. */
    data_secs = 1 + 64 + 16384;
    img_n = ((size_t)data_lba + data_secs) * 512;
    img = calloc(1, img_n);
    if (!img) return 1;

    memcpy(img, boot, 512);
    img[0x1F0] = (uint8_t)stage_secs;
    off = 512;
    memcpy(img + off, stage, sn);
    /* Patch stage2 header at image offset 512. */
    memcpy(img + off + 8, &stage_secs, 4);
    memcpy(img + off + 12, &kern_lba, 4);
    memcpy(img + off + 16, &kern_secs, 4);
    {
        uint32_t kb = (uint32_t)kn;
        memcpy(img + off + 20, &kb, 4);
    }
    memcpy(img + off + 24, &wave_lba, 4);
    memcpy(img + off + 28, &wave_secs, 4);
    {
        uint32_t wb = (uint32_t)(wn - 16);
        uint16_t entry = (uint16_t)wave[6] | ((uint16_t)wave[7] << 8);
        uint32_t wave_entry = entry >= 16 ? (uint32_t)(entry - 16) : 0;
        memcpy(img + off + 32, &wb, 4);
        memcpy(img + off + 44, &wave_entry, 4);
    }
    memcpy(img + off + 48, &data_lba, 4);
    memcpy(img + off + 52, &data_secs, 4);
    off += pad512(sn);
    memcpy(img + off, kern, kn);
    off += pad512(kn);
    memcpy(img + off, wave + 16, wn - 16);

    {
        uint8_t *vol = img + (size_t)data_lba * 512;
        uint32_t heap = data_lba + 1 + 64;
        uint32_t next_id = 1;
        int slot = 0;
        const char *seeds[][2] = {
            { "out/hello_run.wave", "/hello.wave" },
            { "out/wavec_bare.wave", "/wavec.wave" },
            { "gates/hello.wave", "/gates/hello.wave" },
            { NULL, NULL }
        };
        memcpy(vol, "VALVOL02", 8);
        *(uint32_t *)(vol + 8) = 2;
        *(uint32_t *)(vol + 12) = 128;
        *(uint32_t *)(vol + 16) = 256;
        for (int s = 0; s < 3; s++) {
            uint8_t *ct;
            const char *path;
            const char *name;
            size_t plen, nlen, i;
            if (s == 0) path = "/";
            else if (s == 1) path = "/out";
            else path = "/gates";
            ct = vol + 512 + slot * 256;
            memset(ct, 0, 256);
            *(uint32_t *)(ct + 0) = 1;
            *(uint32_t *)(ct + 4) = next_id++;
            *(uint32_t *)(ct + 8) = 1;
            *(uint32_t *)(ct + 12) = 2;
            *(uint32_t *)(ct + 20) = 0755;
            *(uint32_t *)(ct + 24) = 1;
            *(uint32_t *)(ct + 32) = 2;
            plen = strlen(path);
            memcpy(ct + 128, path, plen);
            name = path[1] ? path + 1 : path;
            if (path[0] == '/' && path[1] == 0) name = "/";
            nlen = strlen(name);
            memcpy(ct + 64, name, nlen);
            slot++;
        }
        for (int s = 0; seeds[s][0]; s++) {
            size_t fn = 0;
            uint8_t *fb = read_all(seeds[s][0], &fn);
            uint8_t *ct;
            uint32_t secs, lba;
            const char *path = seeds[s][1];
            const char *base = path;
            if (!fb) continue;
            if (fn > 262144) { free(fb); continue; }
            ct = vol + 512 + slot * 256;
            memset(ct, 0, 256);
            *(uint32_t *)(ct + 0) = 1;
            *(uint32_t *)(ct + 4) = next_id++;
            *(uint32_t *)(ct + 8) = 1;
            *(uint32_t *)(ct + 12) = 1;
            *(uint32_t *)(ct + 20) = 0644;
            *(uint32_t *)(ct + 24) = 1;
            *(uint32_t *)(ct + 28) = (uint32_t)fn;
            *(uint32_t *)(ct + 32) = 2;
            secs = (uint32_t)((fn + 4095u) / 4096u * 8u);
            if (secs < 8) secs = 8;
            lba = heap;
            heap += secs;
            *(uint32_t *)(ct + 52) = lba;
            *(uint32_t *)(ct + 56) = secs;
            memcpy(ct + 128, path, strlen(path));
            for (const char *p = path; *p; p++) if (*p == '/') base = p + 1;
            memcpy(ct + 64, base, strlen(base));
            memcpy(img + (size_t)lba * 512, fb, fn);
            free(fb);
            slot++;
        }
        *(uint32_t *)(vol + 20) = heap;
        *(uint32_t *)(vol + 24) = next_id;
    }

    FILE *f = fopen(out_path, "wb");
    if (!f || fwrite(img, 1, img_n, f) != img_n) {
        fprintf(stderr, "cannot write %s\n", out_path);
        return 1;
    }
    fclose(f);
    printf("wrote %s bytes=%zu stage2=%u kernel_lba=%u wave_lba=%u data_lba=%u data_secs=%u\n",
           out_path, img_n, stage_secs, kern_lba, wave_lba, data_lba, data_secs);
    free(img);
    free(boot);
    free(stage);
    free(kern);
    free(wave);
    return 0;
}
