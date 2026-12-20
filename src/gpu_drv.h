#ifndef WAVE_GPU_DRV_H
#define WAVE_GPU_DRV_H

#include "gpu.h"

typedef struct {
    uint32_t backend;
    uint32_t display;
    uint32_t caps;
    uint32_t vendor;
    uint32_t device;
    uint64_t vram;
    uint32_t units;
    uint32_t ready;
    uint32_t glready;
} GpuDrvCaps;

void gpu_compute_run(uint32_t op, uint32_t n, uint32_t local, int64_t start, int64_t step,
                     const int64_t *a, const int64_t *b, int64_t *c, int64_t *result);
void gpu_compute_fill32(uint32_t *dst, uint32_t n, uint32_t color, uint32_t local);

#endif
