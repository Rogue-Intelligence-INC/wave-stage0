#ifndef WAVE_GPU_IPC_H
#define WAVE_GPU_IPC_H

#include "gpu.h"

#include <stddef.h>

#define GPU_IPC_MAGIC "WAVEGPUI"
#define GPU_IPC_PATH "out/gpu_ipc.bin"
#define GPU_IPC_MAX_N 65536u
#define GPU_IPC_PORT 5577

typedef struct {
    char magic[8];
    volatile uint32_t ready;
    volatile uint32_t beat;
    volatile uint32_t seq_req;
    volatile uint32_t seq_rsp;
    uint32_t reserved;
    GpuJobHdr job;
    GpuRspHdr rsp;
} GpuIpcHdr;

static inline size_t gpu_ipc_bytes(void) {
    return sizeof(GpuIpcHdr) + (size_t)GPU_IPC_MAX_N * 8u * 3u;
}

static inline int64_t *gpu_ipc_a(GpuIpcHdr *h) {
    return (int64_t *)(h + 1);
}

static inline int64_t *gpu_ipc_b(GpuIpcHdr *h) {
    return gpu_ipc_a(h) + GPU_IPC_MAX_N;
}

static inline int64_t *gpu_ipc_c(GpuIpcHdr *h) {
    return gpu_ipc_b(h) + GPU_IPC_MAX_N;
}

static inline int gpu_job_needs_a(uint32_t op) {
    return op != GPU_OP_FILL && op != GPU_OP_PIXFILL;
}

static inline int gpu_job_needs_b(uint32_t op) {
    return op == GPU_OP_ADD || op == GPU_OP_MUL || op == GPU_OP_SUB || op == GPU_OP_DOT;
}

static inline int gpu_job_needs_c(uint32_t op) {
    return op == GPU_OP_FILL || op == GPU_OP_ADD || op == GPU_OP_MUL || op == GPU_OP_SUB || op == GPU_OP_PIXFILL;
}

static inline uint32_t gpu_job_esz(uint32_t op) {
    return op == GPU_OP_PIXFILL ? 4u : 8u;
}

#endif
