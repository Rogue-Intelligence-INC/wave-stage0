#ifndef DERIVE_PRIV_H
#define DERIVE_PRIV_H

#include "wave.h"

#include <stdlib.h>

#define FATE_DENSE_I 0.7

typedef struct { size_t at; char name[WAVE_MAX_NAME]; } Fixup;
typedef struct { size_t at; size_t str_off; } StrFix;

typedef struct {
    Image *img;
    int native_entry;
    Op *frame;
    int loop_depth;
    size_t **loop_fix;
    int *loop_fix_cap;
    int *nloop_fix;
    int loop_rows;
    int loop_rows_cap;
    size_t *ret_fix;
    int ret_cap;
    int nret;
    size_t *fn_off;
    char (*fn_name)[WAVE_MAX_NAME];
    int fn_cap;
    int nfns;
    Fixup *calls;
    int calls_cap;
    int ncalls;
    StrFix *strs;
    int strs_cap;
    int nstrs;
    size_t str_cursor;
    int64_t buf_bump;
    int64_t heap_base;
    int64_t buf_end;
    int64_t glob_base;
    int64_t glob_stride;
    int nglob;
    size_t out_i64_off;
    size_t rt_fail, rt_alloc, rt_make_str, rt_unbox, rt_truth;
    size_t rt_alu, rt_cmp, rt_out, rt_index, rt_index_set;
    size_t rt_empty_arr, rt_empty_obj, rt_len;
    Op *prog;
} Ctx;

static inline void ctx_need_fns(Ctx *C) {
    if (C->nfns < C->fn_cap) return;
    C->fn_cap = C->fn_cap ? C->fn_cap * 2 : 256;
    C->fn_off = realloc(C->fn_off, (size_t)C->fn_cap * sizeof(*C->fn_off));
    C->fn_name = realloc(C->fn_name, (size_t)C->fn_cap * sizeof(*C->fn_name));
    if (!C->fn_off || !C->fn_name) die("out of memory");
}
static inline void ctx_need_calls(Ctx *C) {
    if (C->ncalls < C->calls_cap) return;
    C->calls_cap = C->calls_cap ? C->calls_cap * 2 : 1024;
    C->calls = realloc(C->calls, (size_t)C->calls_cap * sizeof(*C->calls));
    if (!C->calls) die("out of memory");
}
static inline void ctx_need_strs(Ctx *C) {
    if (C->nstrs < C->strs_cap) return;
    C->strs_cap = C->strs_cap ? C->strs_cap * 2 : 512;
    C->strs = realloc(C->strs, (size_t)C->strs_cap * sizeof(*C->strs));
    if (!C->strs) die("out of memory");
}
static inline void ctx_need_ret(Ctx *C) {
    if (C->nret < C->ret_cap) return;
    C->ret_cap = C->ret_cap ? C->ret_cap * 2 : 64;
    C->ret_fix = realloc(C->ret_fix, (size_t)C->ret_cap * sizeof(*C->ret_fix));
    if (!C->ret_fix) die("out of memory");
}
static inline void ctx_loop_enter(Ctx *C) {
    int d = C->loop_depth;
    if (d >= C->loop_rows_cap) {
        int nc = C->loop_rows_cap ? C->loop_rows_cap * 2 : 8;
        while (d >= nc) nc *= 2;
        C->loop_fix = realloc(C->loop_fix, (size_t)nc * sizeof(*C->loop_fix));
        C->loop_fix_cap = realloc(C->loop_fix_cap, (size_t)nc * sizeof(*C->loop_fix_cap));
        C->nloop_fix = realloc(C->nloop_fix, (size_t)nc * sizeof(*C->nloop_fix));
        if (!C->loop_fix || !C->loop_fix_cap || !C->nloop_fix) die("out of memory");
        for (int i = C->loop_rows_cap; i < nc; i++) {
            C->loop_fix[i] = NULL;
            C->loop_fix_cap[i] = 0;
            C->nloop_fix[i] = 0;
        }
        C->loop_rows_cap = nc;
    }
    if (d >= C->loop_rows) C->loop_rows = d + 1;
    C->nloop_fix[d] = 0;
}
static inline void ctx_loop_break(Ctx *C, int d) {
    if (C->nloop_fix[d] >= C->loop_fix_cap[d]) {
        C->loop_fix_cap[d] = C->loop_fix_cap[d] ? C->loop_fix_cap[d] * 2 : 32;
        C->loop_fix[d] = realloc(C->loop_fix[d], (size_t)C->loop_fix_cap[d] * sizeof(*C->loop_fix[d]));
        if (!C->loop_fix[d]) die("out of memory");
    }
}

/* Lay out the module's global table right after its static data
 * (bufs + string pool), sized from the actual global count, and set
 * C->heap_base to the end of that table. Dies on any overlap. */
void layout_globals(Ctx *C, int count, int64_t stride, int64_t data_end);
uint64_t global_addr(Ctx *C, int idx);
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
