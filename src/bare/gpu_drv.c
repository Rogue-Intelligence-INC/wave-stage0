#include "../gpu_drv.h"
#include "../gpu_rule.h"

#include <stdint.h>
#include <stddef.h>

void gpu_compute_run(uint32_t op, uint32_t n, uint32_t local, int64_t start, int64_t step,
                     const int64_t *a, const int64_t *b, int64_t *c, int64_t *result) {
    uint32_t base, i, m;
    int64_t sum = 0;
    if (local == 0) local = gpu_rule_local(n, 500);
    if (op == GPU_OP_FILL) {
        for (base = 0; base < n; base += local) {
            m = n - base;
            if (m > local) m = local;
            for (i = 0; i < m; i++) c[base + i] = start + (int64_t)(base + i) * step;
        }
        if (result) *result = n ? c[n - 1] : 0;
        return;
    }
    if (op == GPU_OP_ADD || op == GPU_OP_MUL || op == GPU_OP_SUB) {
        for (base = 0; base < n; base += local) {
            m = n - base;
            if (m > local) m = local;
            for (i = 0; i < m; i++) {
                uint32_t k = base + i;
                if (op == GPU_OP_MUL) c[k] = a[k] * b[k];
                else if (op == GPU_OP_SUB) c[k] = a[k] - b[k];
                else c[k] = a[k] + b[k];
            }
        }
        if (result) *result = n ? c[n - 1] : 0;
        return;
    }
    for (base = 0; base < n; base += local) {
        m = n - base;
        if (m > local) m = local;
        for (i = 0; i < m; i++) {
            uint32_t k = base + i;
            if (op == GPU_OP_DOT) sum += a[k] * b[k];
            else sum += a[k];
        }
    }
    if (result) *result = sum;
}

void gpu_compute_fill32(uint32_t *dst, uint32_t n, uint32_t color, uint32_t local) {
    uint32_t base, i, m;
    if (!dst) return;
    if (local == 0) local = gpu_rule_local(n, 500);
    for (base = 0; base < n; base += local) {
        m = n - base;
        if (m > local) m = local;
        for (i = 0; i < m; i++) dst[base + i] = color;
    }
}
