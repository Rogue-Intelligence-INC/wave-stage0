#ifndef WAVE_GPU_CUDA_H
#define WAVE_GPU_CUDA_H

#include "gpu.h"

int wave_cuda_init(void);
int wave_cuda_run(const GpuJobHdr *h, const int64_t *a, const int64_t *b, int64_t *c, GpuRspHdr *rsp);

#endif
