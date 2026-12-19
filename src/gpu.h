#ifndef WAVE_GPU_H
#define WAVE_GPU_H

#include <stdint.h>

#define WAVE_GPU_OFF      0xE0000ull
#define GPU_SLOT_DISPATCH 0x08
#define GPU_SLOT_READY    0x10
#define GPU_SLOT_OP       0x18
#define GPU_SLOT_A        0x20
#define GPU_SLOT_B        0x28
#define GPU_SLOT_C        0x30
#define GPU_SLOT_N        0x38
#define GPU_SLOT_RULES    0x40
#define GPU_SLOT_ON       0x48
#define GPU_SLOT_FIELD    0x50
#define GPU_SLOT_RESULT   0x58
#define GPU_SLOT_USED     0x60
#define GPU_SLOT_C0       0x68
#define GPU_SLOT_C1       0x70
#define GPU_SLOT_CLAST    0x78
#define GPU_SLOT_START    0x80
#define GPU_SLOT_STEP     0x88

#define GPU_OP_RULE 1
#define GPU_OP_ADD  2
#define GPU_OP_MUL  3
#define GPU_OP_SUB  4
#define GPU_OP_SUM  5
#define GPU_OP_DOT  6
#define GPU_OP_FILL 7

#define RULE_ORBITAL       (1u << 0)
#define RULE_ENTROPY       (1u << 1)
#define RULE_TENSION       (1u << 2)
#define RULE_CONNECTION    (1u << 3)
#define RULE_BOUNDARY      (1u << 4)
#define RULE_MEMORY        (1u << 5)
#define RULE_EVOLUTION     (1u << 6)
#define RULE_GRAVITATIONAL (1u << 7)

#define GPU_JOB_MAGIC "WAVEGPUJ"
#define GPU_RSP_MAGIC "WAVEGPUR"

typedef struct {
    char magic[8];
    uint32_t op;
    uint32_t n;
    uint32_t local;
    uint32_t rules;
    int64_t start;
    int64_t step;
} GpuJobHdr;

typedef struct {
    char magic[8];
    uint32_t ok;
    uint32_t used;
    int64_t result;
    int64_t c0;
    int64_t c1;
    int64_t clast;
} GpuRspHdr;

#endif
