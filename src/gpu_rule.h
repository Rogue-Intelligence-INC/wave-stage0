#ifndef WAVE_GPU_RULE_H
#define WAVE_GPU_RULE_H

#include "gpu.h"

static inline uint32_t gpu_rule_job(uint32_t rules, uint64_t rop) {
    if ((rules & RULE_ORBITAL) && (rules & RULE_ENTROPY) && !(rules & RULE_GRAVITATIONAL)) {
        if (rop == 1) return GPU_OP_MUL;
        if (rop == 2) return GPU_OP_SUB;
        return GPU_OP_ADD;
    }
    if ((rules & RULE_ENTROPY) && (rules & RULE_GRAVITATIONAL)) return GPU_OP_DOT;
    return GPU_OP_SUM;
}

static inline uint32_t gpu_rule_local(uint32_t n, uint64_t milles) {
    uint32_t base = 256;
    if (milles > 700) base = 512;
    if (milles < 300) base = 64;
    if (n && n < base) return n;
    return base;
}

static inline void gpu_rule_fill_inputs(uint32_t job, uint32_t n, int64_t *a, int64_t *b) {
    uint32_t i;
    if (job == GPU_OP_DOT) {
        for (i = 0; i < n; i++) {
            a[i] = (int64_t)i + 1;
            b[i] = (int64_t)i + 1;
        }
        return;
    }
    if (job == GPU_OP_SUM) {
        for (i = 0; i < n; i++) a[i] = i;
        return;
    }
    for (i = 0; i < n; i++) {
        a[i] = i;
        b[i] = (int64_t)i * 2;
    }
}

#endif
