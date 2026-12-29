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
#define GPU_SLOT_VENDOR   0x90
#define GPU_SLOT_DEVICE   0x98
#define GPU_SLOT_BACKEND  0xA0
#define GPU_SLOT_VRAM     0xA8
#define GPU_SLOT_UNITS    0xB0
#define GPU_SLOT_DEVREADY 0xB8
#define GPU_SLOT_DISPLAY  0xC0
#define GPU_SLOT_CAPS     0xC8
#define GPU_SLOT_GLREADY  0xD0
#define GPU_SLOT_FWUSED   0xD8
#define GPU_SLOT_TIME_US  0xE0
#define GPU_SLOT_BRIDGE_US 0xE8

#define GPU_DISPATCH_SYSCALL 2
#define GPU_SYSCALL_NR 0x1000

#define GPU_OP_RULE 1
#define GPU_OP_ADD  2
#define GPU_OP_MUL  3
#define GPU_OP_SUB  4
#define GPU_OP_SUM  5
#define GPU_OP_DOT  6
#define GPU_OP_FILL 7
#define GPU_OP_PROBE 8
#define GPU_OP_PIXFILL 9
#define GPU_OP_FUSED_GRAPH 10
#define GPU_OP_VEIN_SUBGRAPH 11
/* Frame operators, carried by the chunked stream envelope (gpu_ipc.h). */
#define GPU_OP_SCENE_CACHE_PUT 12
#define GPU_OP_VEC_TILE_RASTER 13
#define GPU_OP_WAVE3D_TILE_RASTER 14
#define GPU_OP_UNIFIED_POST_AA 15
#define GPU_OP_DIRTY_TILE_FETCH 16
/* Stage 11A graph transport (fits the 512 B guest TCP mailbox):
   request  WAVEGPUJ(40) + packed inputs: per element t0 (5 bits) | t1 (5 bits) | t2 (4 bits), LSB first
   rules = chain_len (1..8), local = left tensor of step 0 (0..2), start byte s = op | rhs<<4
   (op 1 ADD 2 SUB 3 MUL; rhs 0..2 tensor, 3 previous value)
   reply    WAVEGPUR(48) + packed output: per element 10 bits; result = sum(out), c0 = dot(t0,t2),
   c1 = CUDA kernel launches, clast = engine tag (10 CUDA whole graph, 11 inf-vein subgraph) */

#define GPU_LOOP_MIN 64

#define GPU_BACKEND_NONE    0
#define GPU_BACKEND_CPU     1
#define GPU_BACKEND_CUDA    2
#define GPU_BACKEND_GL      3
#define GPU_BACKEND_COMPUTE 4

#define GPU_DISPLAY_NONE 0
#define GPU_DISPLAY_VBE  1
#define GPU_DISPLAY_GL   2
#define GPU_DISPLAY_FB   3

#define GPU_CAP_COMPUTE 1
#define GPU_CAP_DISPLAY 2
#define GPU_CAP_GL      4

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
