#ifndef WAVE_GPU_FRAME_H
#define WAVE_GPU_FRAME_H
#include <stddef.h>
#include <stdint.h>
typedef struct { unsigned char *p; size_t n, cap; } GfBuf;
int gf_reserve(GfBuf *b, size_t n);
int gf_push(GfBuf *b, const void *s, size_t n);
void gf_reset(void);
/* Executes one frame operator; appends the reply body to out. 0 = ok. */
int gf_exec(uint32_t op, const unsigned char *in, size_t n, GfBuf *out);
#endif
