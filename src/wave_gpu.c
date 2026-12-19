#include "gpu.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

typedef int CUresult;
typedef int CUdevice;
typedef void *CUcontext;
typedef void *CUmodule;
typedef void *CUfunction;
typedef void *CUstream;
typedef unsigned long long CUdeviceptr;

static HMODULE g_cuda;
static CUcontext g_ctx;
static CUmodule g_mod;
static CUfunction g_fill, g_add, g_mul, g_sub, g_sum, g_dot;
static CUdeviceptr g_da, g_db, g_dc, g_ds;
static size_t g_cap;

static CUresult (*cuInit)(unsigned);
static CUresult (*cuDeviceGet)(CUdevice *, int);
static CUresult (*cuCtxCreate)(CUcontext *, unsigned, CUdevice);
static CUresult (*cuModuleLoadData)(CUmodule *, const void *);
static CUresult (*cuModuleLoadDataEx)(CUmodule *, const void *, unsigned, int *, void **);
static CUresult (*cuModuleGetFunction)(CUfunction *, CUmodule, const char *);
static CUresult (*cuMemAlloc)(CUdeviceptr *, size_t);
static CUresult (*cuMemFree)(CUdeviceptr);
static CUresult (*cuMemcpyHtoD)(CUdeviceptr, const void *, size_t);
static CUresult (*cuMemcpyDtoH)(void *, CUdeviceptr, size_t);
static CUresult (*cuMemsetD8)(CUdeviceptr, unsigned char, size_t);
static CUresult (*cuLaunchKernel)(CUfunction, unsigned, unsigned, unsigned,
                                  unsigned, unsigned, unsigned, unsigned,
                                  CUstream, void **, void **);
static CUresult (*cuCtxSynchronize)(void);

static const char *k_ptx =
    ".version 6.5\n"
    ".target sm_50\n"
    ".address_size 64\n"
    ".visible .entry fill_i64(.param .u64 dst,.param .u32 n,.param .u64 start,.param .u64 step){\n"
    ".reg .u32 %r<5>; .reg .u64 %rd<8>; .reg .pred %p;\n"
    "ld.param.u64 %rd1,[dst]; ld.param.u32 %r1,[n]; ld.param.u64 %rd2,[start]; ld.param.u64 %rd3,[step];\n"
    "mov.u32 %r2,%tid.x; mov.u32 %r3,%ctaid.x; mov.u32 %r4,%ntid.x; mad.lo.u32 %r2,%r3,%r4,%r2;\n"
    "setp.ge.u32 %p,%r2,%r1; @%p bra FILL_DONE;\n"
    "cvt.u64.u32 %rd4,%r2; mul.lo.u64 %rd5,%rd4,%rd3; add.u64 %rd6,%rd2,%rd5;\n"
    "mul.lo.u64 %rd7,%rd4,8; add.u64 %rd7,%rd1,%rd7; st.global.u64 [%rd7],%rd6;\n"
    "FILL_DONE: ret; }\n"
    ".visible .entry add_i64(.param .u64 a,.param .u64 b,.param .u64 c,.param .u32 n){\n"
    ".reg .u32 %r<5>; .reg .u64 %rd<10>; .reg .pred %p;\n"
    "ld.param.u64 %rd1,[a]; ld.param.u64 %rd2,[b]; ld.param.u64 %rd3,[c]; ld.param.u32 %r1,[n];\n"
    "mov.u32 %r2,%tid.x; mov.u32 %r3,%ctaid.x; mov.u32 %r4,%ntid.x; mad.lo.u32 %r2,%r3,%r4,%r2;\n"
    "setp.ge.u32 %p,%r2,%r1; @%p bra ADD_DONE;\n"
    "cvt.u64.u32 %rd4,%r2; mul.lo.u64 %rd5,%rd4,8;\n"
    "add.u64 %rd6,%rd1,%rd5; add.u64 %rd7,%rd2,%rd5; add.u64 %rd8,%rd3,%rd5;\n"
    "ld.global.u64 %rd9,[%rd6]; ld.global.u64 %rd4,[%rd7]; add.u64 %rd9,%rd9,%rd4; st.global.u64 [%rd8],%rd9;\n"
    "ADD_DONE: ret; }\n"
    ".visible .entry mul_i64(.param .u64 a,.param .u64 b,.param .u64 c,.param .u32 n){\n"
    ".reg .u32 %r<5>; .reg .u64 %rd<10>; .reg .pred %p;\n"
    "ld.param.u64 %rd1,[a]; ld.param.u64 %rd2,[b]; ld.param.u64 %rd3,[c]; ld.param.u32 %r1,[n];\n"
    "mov.u32 %r2,%tid.x; mov.u32 %r3,%ctaid.x; mov.u32 %r4,%ntid.x; mad.lo.u32 %r2,%r3,%r4,%r2;\n"
    "setp.ge.u32 %p,%r2,%r1; @%p bra MUL_DONE;\n"
    "cvt.u64.u32 %rd4,%r2; mul.lo.u64 %rd5,%rd4,8;\n"
    "add.u64 %rd6,%rd1,%rd5; add.u64 %rd7,%rd2,%rd5; add.u64 %rd8,%rd3,%rd5;\n"
    "ld.global.u64 %rd9,[%rd6]; ld.global.u64 %rd4,[%rd7]; mul.lo.u64 %rd9,%rd9,%rd4; st.global.u64 [%rd8],%rd9;\n"
    "MUL_DONE: ret; }\n"
    ".visible .entry sub_i64(.param .u64 a,.param .u64 b,.param .u64 c,.param .u32 n){\n"
    ".reg .u32 %r<5>; .reg .u64 %rd<10>; .reg .pred %p;\n"
    "ld.param.u64 %rd1,[a]; ld.param.u64 %rd2,[b]; ld.param.u64 %rd3,[c]; ld.param.u32 %r1,[n];\n"
    "mov.u32 %r2,%tid.x; mov.u32 %r3,%ctaid.x; mov.u32 %r4,%ntid.x; mad.lo.u32 %r2,%r3,%r4,%r2;\n"
    "setp.ge.u32 %p,%r2,%r1; @%p bra SUB_DONE;\n"
    "cvt.u64.u32 %rd4,%r2; mul.lo.u64 %rd5,%rd4,8;\n"
    "add.u64 %rd6,%rd1,%rd5; add.u64 %rd7,%rd2,%rd5; add.u64 %rd8,%rd3,%rd5;\n"
    "ld.global.u64 %rd9,[%rd6]; ld.global.u64 %rd4,[%rd7]; sub.u64 %rd9,%rd9,%rd4; st.global.u64 [%rd8],%rd9;\n"
    "SUB_DONE: ret; }\n"
    ".visible .entry sum_i64(.param .u64 a,.param .u64 dst,.param .u32 n){\n"
    ".reg .u32 %r<5>; .reg .u64 %rd<8>; .reg .pred %p;\n"
    "ld.param.u64 %rd1,[a]; ld.param.u64 %rd2,[dst]; ld.param.u32 %r1,[n];\n"
    "mov.u32 %r2,%tid.x; mov.u32 %r3,%ctaid.x; mov.u32 %r4,%ntid.x; mad.lo.u32 %r2,%r3,%r4,%r2;\n"
    "setp.ge.u32 %p,%r2,%r1; @%p bra SUM_DONE;\n"
    "cvt.u64.u32 %rd4,%r2; mul.lo.u64 %rd5,%rd4,8; add.u64 %rd6,%rd1,%rd5; ld.global.u64 %rd7,[%rd6];\n"
    "atom.global.add.u64 %rd4,[%rd2],%rd7;\n"
    "SUM_DONE: ret; }\n"
    ".visible .entry dot_i64(.param .u64 a,.param .u64 b,.param .u64 dst,.param .u32 n){\n"
    ".reg .u32 %r<5>; .reg .u64 %rd<10>; .reg .pred %p;\n"
    "ld.param.u64 %rd1,[a]; ld.param.u64 %rd2,[b]; ld.param.u64 %rd3,[dst]; ld.param.u32 %r1,[n];\n"
    "mov.u32 %r2,%tid.x; mov.u32 %r3,%ctaid.x; mov.u32 %r4,%ntid.x; mad.lo.u32 %r2,%r3,%r4,%r2;\n"
    "setp.ge.u32 %p,%r2,%r1; @%p bra DOT_DONE;\n"
    "cvt.u64.u32 %rd4,%r2; mul.lo.u64 %rd5,%rd4,8;\n"
    "add.u64 %rd6,%rd1,%rd5; add.u64 %rd7,%rd2,%rd5;\n"
    "ld.global.u64 %rd8,[%rd6]; ld.global.u64 %rd9,[%rd7]; mul.lo.u64 %rd8,%rd8,%rd9;\n"
    "atom.global.add.u64 %rd4,[%rd3],%rd8;\n"
    "DOT_DONE: ret; }\n";

static int load_sym(void **dst, const char *name) {
    *dst = (void *)GetProcAddress(g_cuda, name);
    return *dst ? 0 : -1;
}

static int cuda_fail(const char *what, CUresult r) {
    fprintf(stderr, "wave_gpu: %s failed rc=%d\n", what, r);
    return -1;
}

static int cuda_init(void) {
    if (g_mod) return 0;
    g_cuda = LoadLibraryA("nvcuda.dll");
    if (!g_cuda) return cuda_fail("LoadLibrary nvcuda", 0);
    if (load_sym((void **)&cuInit, "cuInit") ||
        load_sym((void **)&cuDeviceGet, "cuDeviceGet") ||
        load_sym((void **)&cuModuleLoadData, "cuModuleLoadData") ||
        load_sym((void **)&cuModuleGetFunction, "cuModuleGetFunction") ||
        load_sym((void **)&cuMemAlloc, "cuMemAlloc_v2") ||
        load_sym((void **)&cuMemFree, "cuMemFree_v2") ||
        load_sym((void **)&cuMemcpyHtoD, "cuMemcpyHtoD_v2") ||
        load_sym((void **)&cuMemcpyDtoH, "cuMemcpyDtoH_v2") ||
        load_sym((void **)&cuLaunchKernel, "cuLaunchKernel") ||
        load_sym((void **)&cuCtxSynchronize, "cuCtxSynchronize"))
        return cuda_fail("GetProcAddress", 0);
    cuCtxCreate = (CUresult (*)(CUcontext *, unsigned, CUdevice))GetProcAddress(g_cuda, "cuCtxCreate_v2");
    if (!cuCtxCreate) cuCtxCreate = (CUresult (*)(CUcontext *, unsigned, CUdevice))GetProcAddress(g_cuda, "cuCtxCreate");
    cuMemsetD8 = (CUresult (*)(CUdeviceptr, unsigned char, size_t))GetProcAddress(g_cuda, "cuMemsetD8_v2");
    if (!cuMemsetD8) cuMemsetD8 = (CUresult (*)(CUdeviceptr, unsigned char, size_t))GetProcAddress(g_cuda, "cuMemsetD8");
    if (!cuCtxCreate || !cuMemsetD8) return cuda_fail("GetProcAddress ctx", 0);
    CUresult r = cuInit(0);
    if (r) return cuda_fail("cuInit", r);
    CUdevice dev = 0;
    r = cuDeviceGet(&dev, 0);
    if (r) return cuda_fail("cuDeviceGet", r);
    r = cuCtxCreate(&g_ctx, 0, dev);
    if (r) return cuda_fail("cuCtxCreate", r);
    {
        char log[4096];
        int opts[2] = {5, 6}; /* CU_JIT_ERROR_LOG_BUFFER, SIZE */
        void *vals[2] = {log, (void *)(uintptr_t)sizeof(log)};
        memset(log, 0, sizeof(log));
        cuModuleLoadDataEx = (CUresult (*)(CUmodule *, const void *, unsigned, int *, void **))GetProcAddress(g_cuda, "cuModuleLoadDataEx");
        if (cuModuleLoadDataEx) r = cuModuleLoadDataEx(&g_mod, k_ptx, 2, opts, vals);
        else r = cuModuleLoadData(&g_mod, k_ptx);
        if (r) {
            fprintf(stderr, "ptx log:\n%s\n", log);
            return cuda_fail("cuModuleLoadData", r);
        }
    }
    if ((r = cuModuleGetFunction(&g_fill, g_mod, "fill_i64")) ||
        (r = cuModuleGetFunction(&g_add, g_mod, "add_i64")) ||
        (r = cuModuleGetFunction(&g_mul, g_mod, "mul_i64")) ||
        (r = cuModuleGetFunction(&g_sub, g_mod, "sub_i64")) ||
        (r = cuModuleGetFunction(&g_sum, g_mod, "sum_i64")) ||
        (r = cuModuleGetFunction(&g_dot, g_mod, "dot_i64")))
        return cuda_fail("cuModuleGetFunction", r);
    return 0;
}

static int ensure_cap(size_t n) {
    size_t bytes = n * 8;
    if (bytes < 8) bytes = 8;
    if (g_cap >= bytes) return 0;
    if (g_da) cuMemFree(g_da);
    if (g_db) cuMemFree(g_db);
    if (g_dc) cuMemFree(g_dc);
    if (g_ds) cuMemFree(g_ds);
    g_da = g_db = g_dc = g_ds = 0;
    if (cuMemAlloc(&g_da, bytes) || cuMemAlloc(&g_db, bytes) ||
        cuMemAlloc(&g_dc, bytes) || cuMemAlloc(&g_ds, 8))
        return -1;
    g_cap = bytes;
    return 0;
}

static int launch(CUfunction fn, uint32_t n, uint32_t local, void **args) {
    if (n == 0) return 0;
    if (local == 0) local = 1;
    if (local > n) local = n;
    unsigned grid = (n + local - 1) / local;
    CUresult r = cuLaunchKernel(fn, grid, 1, 1, local, 1, 1, 0, NULL, args, NULL);
    if (r) return cuda_fail("cuLaunchKernel", r);
    r = cuCtxSynchronize();
    return r ? cuda_fail("cuCtxSynchronize", r) : 0;
}

static int run_job(const GpuJobHdr *h, const int64_t *a, const int64_t *b, int64_t *c, GpuRspHdr *rsp) {
    uint32_t n = h->n;
    uint32_t local = h->local ? h->local : 256;
    if (cuda_init() != 0) return -1;
    if (ensure_cap(n ? n : 1) != 0) return -1;
    memset(rsp, 0, sizeof(*rsp));
    memcpy(rsp->magic, GPU_RSP_MAGIC, 8);
    rsp->used = 1;

    if (h->op == GPU_OP_FILL) {
        CUdeviceptr dst = g_da;
        uint32_t nn = n;
        int64_t start = h->start, step = h->step;
        void *args[] = {&dst, &nn, &start, &step};
        if (launch(g_fill, n, local, args) != 0) return -1;
        if (cuMemcpyDtoH(c, g_da, (size_t)n * 8) != 0) return -1;
        rsp->ok = 1;
        rsp->c0 = n ? c[0] : 0;
        rsp->c1 = n > 1 ? c[1] : 0;
        rsp->clast = n ? c[n - 1] : 0;
        rsp->result = rsp->clast;
        return 0;
    }

    if (h->op == GPU_OP_ADD || h->op == GPU_OP_MUL || h->op == GPU_OP_SUB) {
        if (cuMemcpyHtoD(g_da, a, (size_t)n * 8) || cuMemcpyHtoD(g_db, b, (size_t)n * 8)) return -1;
        CUdeviceptr da = g_da, db = g_db, dc = g_dc;
        uint32_t nn = n;
        void *args[] = {&da, &db, &dc, &nn};
        CUfunction fn = h->op == GPU_OP_MUL ? g_mul : (h->op == GPU_OP_SUB ? g_sub : g_add);
        if (launch(fn, n, local, args) != 0) return -1;
        if (cuMemcpyDtoH(c, g_dc, (size_t)n * 8) != 0) return -1;
        rsp->ok = 1;
        rsp->c0 = n ? c[0] : 0;
        rsp->c1 = n > 1 ? c[1] : 0;
        rsp->clast = n ? c[n - 1] : 0;
        rsp->result = rsp->clast;
        return 0;
    }

    if (h->op == GPU_OP_SUM) {
        if (cuMemcpyHtoD(g_da, a, (size_t)n * 8) || cuMemsetD8(g_ds, 0, 8)) return -1;
        CUdeviceptr da = g_da, ds = g_ds;
        uint32_t nn = n;
        void *args[] = {&da, &ds, &nn};
        if (launch(g_sum, n, local, args) != 0) return -1;
        if (cuMemcpyDtoH(&rsp->result, g_ds, 8) != 0) return -1;
        rsp->ok = 1;
        return 0;
    }

    if (h->op == GPU_OP_DOT) {
        if (cuMemcpyHtoD(g_da, a, (size_t)n * 8) || cuMemcpyHtoD(g_db, b, (size_t)n * 8) ||
            cuMemsetD8(g_ds, 0, 8))
            return -1;
        CUdeviceptr da = g_da, db = g_db, ds = g_ds;
        uint32_t nn = n;
        void *args[] = {&da, &db, &ds, &nn};
        if (launch(g_dot, n, local, args) != 0) return -1;
        if (cuMemcpyDtoH(&rsp->result, g_ds, 8) != 0) return -1;
        rsp->ok = 1;
        return 0;
    }
    return -1;
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: wave_gpu job.bin rsp.bin\n");
        return 1;
    }
    FILE *jf = fopen(argv[1], "rb");
    if (!jf) return 1;
    GpuJobHdr h;
    if (fread(&h, 1, sizeof(h), jf) != sizeof(h) || memcmp(h.magic, GPU_JOB_MAGIC, 8) != 0) {
        fclose(jf);
        return 1;
    }
    uint32_t n = h.n;
    int64_t *a = calloc(n ? n : 1, 8);
    int64_t *b = calloc(n ? n : 1, 8);
    int64_t *c = calloc(n ? n : 1, 8);
    if (!a || !b || !c) return 1;
    if (h.op != GPU_OP_FILL) {
        if (fread(a, 8, n, jf) != n) {
            fclose(jf);
            return 1;
        }
        if (h.op == GPU_OP_ADD || h.op == GPU_OP_MUL || h.op == GPU_OP_SUB || h.op == GPU_OP_DOT) {
            if (fread(b, 8, n, jf) != n) {
                fclose(jf);
                return 1;
            }
        }
    }
    fclose(jf);

    GpuRspHdr rsp;
    memset(&rsp, 0, sizeof(rsp));
    memcpy(rsp.magic, GPU_RSP_MAGIC, 8);
    int rc = run_job(&h, a, b, c, &rsp);
    FILE *rf = fopen(argv[2], "wb");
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
