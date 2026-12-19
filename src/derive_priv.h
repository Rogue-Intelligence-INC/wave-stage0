#ifndef DERIVE_PRIV_H
#define DERIVE_PRIV_H

#include "wave.h"

typedef struct { size_t at; char name[WAVE_MAX_NAME]; } Fixup;
typedef struct { size_t at; size_t str_off; } StrFix;

typedef struct {
    Image *img;
    Op *frame;
    int loop_depth;
    size_t loop_fix[32][64];
    int nloop_fix[32];
    size_t ret_fix[64];
    int nret;
    size_t fn_off[512];
    char fn_name[512][WAVE_MAX_NAME];
    int nfns;
    Fixup calls[8192];
    int ncalls;
    StrFix strs[2048];
    int nstrs;
    size_t str_cursor;
    int64_t buf_bump;
    int64_t heap_base;
    size_t out_i64_off;
    size_t rt_fail, rt_alloc, rt_make_str, rt_unbox, rt_truth;
    size_t rt_alu, rt_cmp, rt_out, rt_index, rt_index_set;
    size_t rt_empty_arr, rt_empty_obj, rt_len;
    Op *prog;
} Ctx;

void grow(Image *m, size_t need);
void e8(Ctx *C, uint8_t b);
void e32(Ctx *C, uint32_t v);
void e64(Ctx *C, uint64_t v);
size_t here(Ctx *C);
void patch32(Ctx *C, size_t at, uint32_t v);
void emit_runtime(Ctx *C);
void emit_heap_init(Ctx *C);
typedef void (*GpuEvalFn)(Ctx *C, Op *o);
void emit_gpu_boot(Ctx *C, Field field);
int emit_gpu_eval(Ctx *C, Op *o, int dyn, GpuEvalFn eval);
int emit_gpu_effect(Ctx *C, Op *o, int dyn, GpuEvalFn eval);
int emit_gpu_node(Ctx *C, Op *o, int dyn, GpuEvalFn eval);
void emit_fate_boot(Ctx *C, Field field);
void emit_fate_choose(Ctx *C);
void emit_fate_measure_begin(Ctx *C);
void emit_fate_measure_end(Ctx *C);
int emit_fate_eval(Ctx *C, Op *o, int dyn, GpuEvalFn eval);
int emit_fate_effect(Ctx *C, Op *o, int dyn, GpuEvalFn eval);
void emit_tile_boot(Ctx *C, Field field);
void emit_tile_alloc_rdi(Ctx *C);
int emit_tile_eval(Ctx *C, Op *o, int dyn, GpuEvalFn eval);
int emit_tile_effect(Ctx *C, Op *o, int dyn, GpuEvalFn eval);
void emit_lang_boot(Ctx *C);
int emit_lang_effect(Ctx *C, Op *o, int dyn, GpuEvalFn eval);

#endif
