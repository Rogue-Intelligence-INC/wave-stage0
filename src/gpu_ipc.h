#ifndef WAVE_GPU_IPC_H
#define WAVE_GPU_IPC_H

#include "gpu.h"

#include <stddef.h>

#define GPU_IPC_MAGIC "WAVEGPUI"
#define GPU_IPC_PATH "out/gpu_ipc.bin"
/* Stride of the legacy file mailbox only. The stream transport has no
   element or byte ceiling: buffers grow with total_bytes. */
#define GPU_IPC_MAX_N 65536u
#define GPU_IPC_PORT 5577

/* Uncapped chunked frame stream, identical over TCP and Virtio-Serial.
   A message is one or more envelopes with consecutive chunk_idx; the last
   carries GPU_SF_LAST. Ops 1..11 inside a stream carry a legacy GpuJobHdr
   followed by its payload and answer with a legacy reply.
   GPU_SF_QUIET: execute without replying (a failure taints the next reply).
   GPU_SF_PACED: the reply is released in windows of 'aux' bytes; each
   further window waits for one GPU_SF_CREDIT envelope.
   GPU_SF_AGAIN: resend the previous reply (the receiver grew its buffer). */
#define GPU_STREAM_MAGIC "WAVEGPUS"
#define GPU_SF_LAST   1u
#define GPU_SF_REPLY  2u
#define GPU_SF_ERR    4u
#define GPU_SF_QUIET  8u
#define GPU_SF_PACED  16u
#define GPU_SF_CREDIT 32u
#define GPU_SF_RESET  64u
#define GPU_SF_AGAIN  128u
/* GPU_SF_WINDOW: reply chunks are 'aux' bytes; no credit is awaited.
   With GPU_SF_PACED a credit envelope's aux > 1 releases that many windows. */
#define GPU_SF_WINDOW 256u

typedef struct {
    char magic[8];
    uint32_t frame_id;
    uint32_t op;
    uint64_t total_bytes;
    uint32_t chunk_idx;
    uint32_t chunk_bytes;
    uint32_t flags;
    uint32_t aux;
} GpuStreamHdr;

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
