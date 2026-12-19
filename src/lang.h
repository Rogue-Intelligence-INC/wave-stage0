#ifndef WAVE_LANG_H
#define WAVE_LANG_H

#include <stdint.h>

#define WAVE_LANG_OFF        0xDA000ull

#define LANG_SLOT_DISPATCH   0x08
#define LANG_SLOT_READY      0x10
#define LANG_SLOT_OP         0x18
#define LANG_SLOT_NARGS      0x20
#define LANG_SLOT_RESULT     0x28
#define LANG_SLOT_RTAG       0x30
#define LANG_SLOT_FB_W       0x38
#define LANG_SLOT_FB_H       0x40
#define LANG_SLOT_FB_BASE    0x48
#define LANG_SLOT_KEEP_RUN   0x50
#define LANG_SLOT_KEEP_STOP  0x58
#define LANG_SLOT_EVENT      0x60
#define LANG_SLOT_HIT        0x68
#define LANG_SLOT_ACCESS     0x70
#define LANG_SLOT_WIN        0x78
#define LANG_ARG0            0x80
#define LANG_SLOT_CONTAINERS 0x300
#define LANG_SLOT_COMPONENTS 0x308
#define LANG_NAME            0x100
#define LANG_PATH            0x120
#define LANG_HITNAME         0x220

#define LANG_OP_DB_CREATE    1
#define LANG_OP_DB_PUT       2
#define LANG_OP_DB_GET       3
#define LANG_OP_DB_DEL       4
#define LANG_OP_DB_COUNT     5
#define LANG_OP_DB_ALL       6
#define LANG_OP_DB_CLEAR     7
#define LANG_OP_DRAW_RECT    10
#define LANG_OP_DRAW_CIRCLE  11
#define LANG_OP_DRAW_LINE    12
#define LANG_OP_DRAW_TEXT    13
#define LANG_OP_DRAW_RENDER  14
#define LANG_OP_DRAW_SAVE    15
#define LANG_OP_DRAW_GET     16
#define LANG_OP_DRAW_PIXEL   17
#define LANG_OP_DRAW_INIT    18
#define LANG_OP_DRAW_SET     19
#define LANG_OP_WIN_CREATE   20
#define LANG_OP_WIN_SHOW     21
#define LANG_OP_WIN_CLOSE    22
#define LANG_OP_WIN_TITLE    23
#define LANG_OP_WIN_SIZE     24
#define LANG_OP_BTN          30
#define LANG_OP_INPUT        31
#define LANG_OP_GUI_RENDER   32
#define LANG_OP_KEEP         40
#define LANG_OP_KEEP_STOP    41
#define LANG_OP_KEEP_TICK    42
#define LANG_OP_EVENT_POST   43
#define LANG_OP_EVENT_HIT    44
#define LANG_OP_EVENT_POLL   45
#define LANG_OP_MCALL        50
#define LANG_OP_NOP          60
#define LANG_OP_DRAW_ARECT   61
#define LANG_OP_DRAW_ACIRCLE 62
#define LANG_OP_DRAW_ALINE   63
#define LANG_OP_DRAW_ATEXT   64
#define LANG_OP_DRAW_BORDER  65
#define LANG_OP_WIN_BG       66
#define LANG_OP_GRAD_RECT    67
#define LANG_OP_UI_PROGRESS  68
#define LANG_OP_PLATFORM_PROBE 70
#define LANG_OP_PLATFORM_ID    71
#define LANG_OP_PLATFORM_BASE  72
#define LANG_OP_COMPAT_PROBE   73
#define LANG_OP_BRIDGE_READ    74
#define LANG_OP_BRIDGE_TICKS   75
#define LANG_OP_BRIDGE_WIDTH   76
#define LANG_OP_BRIDGE_HEIGHT  77
#define LANG_OP_BRIDGE_READY   78
#define LANG_OP_BRIDGE_PIXEL   79
#define LANG_OP_BRIDGE_HAS     80
#define LANG_OP_BRIDGE_INPUT   81
#define LANG_OP_BRIDGE_FREQ    82
#define LANG_OP_OS_PUMP        83

#endif
