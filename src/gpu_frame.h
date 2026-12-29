#ifndef WAVE_GPU_FRAME_H
#define WAVE_GPU_FRAME_H
#include <stddef.h>
#include <stdint.h>
typedef struct { unsigned char *p; size_t n, cap; } GfBuf;
int gf_reserve(GfBuf *b, size_t n);
int gf_push(GfBuf *b, const void *s, size_t n);
/* Operator capabilities announced by an empty cache update (reply word 4). */
#define GPU_CAP_PATH    0x01u
#define GPU_CAP_GLYPH   0x02u
#define GPU_CAP_TEX     0x04u
#define GPU_CAP_MESH    0x08u
#define GPU_CAP_WIRE    0x10u
#define GPU_CAP_UV      0x20u
#define GPU_CAP_AA      0x40u
#define GPU_CAP_COMPOSE 0x80u
#define GPU_CAP_ALL     0xFFu
/* Object kinds: 1 path, 2 scene, 3 mesh, 4 ARGB texture {w,h,px},
   5 glyph run {advance, n, (path id, pen)...}. */
void gf_reset(void);
/* Executes one frame operator; appends the reply body to out. 0 = ok. */
int gf_exec(uint32_t op, const unsigned char *in, size_t n, GfBuf *out);
#endif
