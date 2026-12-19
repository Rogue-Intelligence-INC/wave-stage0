#ifndef WAVE_FATE_H
#define WAVE_FATE_H

#include <stdint.h>

#define WAVE_FATE_OFF       0xD8000ull
#define FATE_SLOT_DISPATCH  0x08
#define FATE_SLOT_READY     0x10
#define FATE_SLOT_ON        0x18
#define FATE_SLOT_COLLAPSED 0x20
#define FATE_SLOT_PATH      0x28
#define FATE_SLOT_TICKS     0x30
#define FATE_SLOT_DT        0x38
#define FATE_SLOT_PREV_DT   0x40
#define FATE_SLOT_BEST0     0x48
#define FATE_SLOT_BEST1     0x50
#define FATE_SLOT_I         0x58
#define FATE_SLOT_E         0x60
#define FATE_SLOT_R         0x68
#define FATE_SLOT_LIMIT     0x70
#define FATE_SLOT_GAIN      0x78
#define FATE_SLOT_GPU       0x80
#define FATE_SLOT_USAGE     0x88
#define FATE_SLOT_T0        0x90
#define FATE_SLOT_OP        0x98
#define FATE_SLOT_PREV_GAIN 0xA0
#define FATE_SLOT_DISPLAY   0xA8
#define FATE_SLOT_INPUT     0xB0
#define FATE_SLOT_PIXELS    0xB8
#define FATE_SLOT_QUALITY   0xC0
#define FATE_SLOT_BATCH     0xC8
#define FATE_SLOT_FRAME_DT  0xD0

#define FATE_OP_TICK    1
#define FATE_OP_CHOOSE  2
#define FATE_OP_OBSERVE 3

#endif
