#ifndef WAVE_TILE_H
#define WAVE_TILE_H

#include <stdint.h>

#define WAVE_TILE_OFF        0xD9000ull
#define WAVE_TILE_ARENA_END  0xCF000ull

#define TILE_SLOT_DISPATCH   0x08
#define TILE_SLOT_READY      0x10
#define TILE_SLOT_OP         0x18
#define TILE_SLOT_SIZE       0x20
#define TILE_SLOT_ADDR       0x28
#define TILE_SLOT_RESULT     0x30
#define TILE_SLOT_USED       0x38
#define TILE_SLOT_TOTAL      0x40
#define TILE_SLOT_RATIO      0x48
#define TILE_SLOT_POOLS      0x50
#define TILE_SLOT_ARENA      0x58
#define TILE_SLOT_END        0x60
#define TILE_SLOT_I          0x68
#define TILE_SLOT_E          0x70
#define TILE_SLOT_R          0x78
#define TILE_POOL_BASE       0x80
#define TILE_POOL_STRIDE     0x20

#define TILE_POOL_BLACKHOLE  0
#define TILE_POOL_MESHBRAIN  1
#define TILE_POOL_MULTINOVA  2
#define TILE_POOL_BASEFORCE  3
#define TILE_POOL_COUNT      4

#define TILE_OP_ALLOC    1
#define TILE_OP_FREE     2
#define TILE_OP_COMPACT  3
#define TILE_OP_ADAPT    4

#endif
