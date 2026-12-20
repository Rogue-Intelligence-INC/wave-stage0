#include "gpu.h"
#include "gpu_cuda.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    FILE *jf, *rf;
    GpuJobHdr h;
    GpuRspHdr rsp;
    uint32_t n;
    int64_t *a, *b, *c;
    int rc;

    if (argc < 3) {
        fprintf(stderr, "usage: wave_gpu job.bin rsp.bin\n");
        return 1;
    }
    jf = fopen(argv[1], "rb");
    if (!jf) return 1;
    if (fread(&h, 1, sizeof(h), jf) != sizeof(h) || memcmp(h.magic, GPU_JOB_MAGIC, 8) != 0) {
        fclose(jf);
        return 1;
    }
    n = h.n;
    a = calloc(n ? n : 1, 8);
    b = calloc(n ? n : 1, 8);
    c = calloc(n ? n : 1, 8);
    if (!a || !b || !c) return 1;
    if (h.op != GPU_OP_FILL) {
        if (fread(a, 8, n, jf) != n) { fclose(jf); return 1; }
        if (h.op == GPU_OP_ADD || h.op == GPU_OP_MUL || h.op == GPU_OP_SUB || h.op == GPU_OP_DOT) {
            if (fread(b, 8, n, jf) != n) { fclose(jf); return 1; }
        }
    }
    fclose(jf);

    memset(&rsp, 0, sizeof(rsp));
    memcpy(rsp.magic, GPU_RSP_MAGIC, 8);
    rc = wave_cuda_run(&h, a, b, c, &rsp);
    rf = fopen(argv[2], "wb");
    if (!rf) return 1;
    fwrite(&rsp, 1, sizeof(rsp), rf);
    if (rc == 0 && (h.op == GPU_OP_FILL || h.op == GPU_OP_ADD || h.op == GPU_OP_MUL || h.op == GPU_OP_SUB))
        fwrite(c, 8, n, rf);
    fclose(rf);
    free(a);
    free(b);
    free(c);
    return rc == 0 && rsp.ok ? 0 : 1;
}
