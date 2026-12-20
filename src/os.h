#ifndef WAVE_OS_H
#define WAVE_OS_H

#include <stdint.h>

#define OS_DISPLAY_FB      0x1000
#define OS_DISPLAY_WIDTH   0x1004
#define OS_DISPLAY_HEIGHT  0x1008
#define OS_DISPLAY_PITCH   0x100C
#define OS_DISPLAY_FORMAT  0x1010
#define OS_DISPLAY_READY   0x1014

#define OS_INPUT_BUFFER    0x2000
#define OS_INPUT_HEAD      0x2004
#define OS_INPUT_TAIL      0x2008
#define OS_INPUT_READY     0x200C
#define OS_INPUT_QUEUE     0x2100
#define OS_INPUT_CAP       256

#define OS_TIME_TICKS      0x3000
#define OS_TIME_FREQ       0x3004
#define OS_PLATFORM_ID     0x3010
#define OS_SYSCALL_BASE    0x3014
#define OS_COMPAT_FLAGS    0x3018
#define OS_HELPER_ALIVE    0x301C
#define OS_REFRESH_FN      0x3020
#define OS_CPU_BITS        0x3028
#define OS_BOOT_STAGE      0x302C

#define OS_PLATFORM_LINUX  1
#define OS_COMPAT_DISPLAY  1
#define OS_COMPAT_INPUT    2
#define OS_COMPAT_TIME     4
#define OS_COMPAT_STORAGE  8
#define OS_COMPAT_NETWORK  16
#define OS_COMPAT_AUDIO    32
#define OS_PLATFORM_MACOS  2
#define OS_PLATFORM_WAVE   3

#define OS_EV_KEY    1
#define OS_EV_MOUSE  2
#define OS_EV_CLOSE  3

#define OS_SHARE_PATH "out/wave_os.bin"
#define OS_SHARE_MAGIC "WAVEOS01"
#define OS_FB_MAX_W 320
#define OS_FB_MAX_H 240

typedef struct {
    char magic[8];
    uint32_t width;
    uint32_t height;
    uint32_t flags;
    uint32_t fb_bytes;
    uint32_t in_head;
    uint32_t in_tail;
    uint32_t heartbeat;
    uint32_t stop;
    uint32_t reserved[6];
    uint32_t pixels[OS_FB_MAX_W * OS_FB_MAX_H];
    uint64_t events[OS_INPUT_CAP];
} OsShare;

#endif
