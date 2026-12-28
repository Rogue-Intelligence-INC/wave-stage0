#include "gpu_cuda.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

typedef int CUresult;
typedef int CUdevice;
typedef void *CUcontext;
typedef void *CUmodule;
typedef void *CUfunction;
typedef void *CUstream;
typedef unsigned long long CUdeviceptr;

#ifdef _WIN32
static HMODULE g_cuda;
#else
static void *g_cuda;
#endif
static CUcontext g_ctx;
static CUmodule g_mod;
static CUfunction g_fill, g_add, g_mul, g_sub, g_sum, g_dot, g_pixfill, g_fused;
static CUdeviceptr g_da, g_db, g_dc, g_ds;
static size_t g_cap;
static int g_failed;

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
    "DOT_DONE: ret; }\n"
    ".visible .entry fill_u32(.param .u64 dst,.param .u32 n,.param .u32 color){\n"
    ".reg .u32 %r<6>; .reg .u64 %rd<6>; .reg .pred %p;\n"
    "ld.param.u64 %rd1,[dst]; ld.param.u32 %r1,[n]; ld.param.u32 %r5,[color];\n"
    "mov.u32 %r2,%tid.x; mov.u32 %r3,%ctaid.x; mov.u32 %r4,%ntid.x; mad.lo.u32 %r2,%r3,%r4,%r2;\n"
    "setp.ge.u32 %p,%r2,%r1; @%p bra PIX_DONE;\n"
    "cvt.u64.u32 %rd4,%r2; mul.lo.u64 %rd5,%rd4,4; add.u64 %rd5,%rd1,%rd5; st.global.u32 [%rd5],%r5;\n"
    "PIX_DONE: ret; }\n";


/* Stage 11A: one CUDA launch evaluates the fused elementwise chain for every element
   and accumulates sum(out) and dot(t0,t2) with 64-bit atomics. Chain step byte:
   low nibble op (1 ADD, 2 SUB, 3 MUL), high nibble rhs (0..2 tensor, 3 previous). */
static const char *k_ptx_fused =
    ".visible .entry fused_graph_i64(.param .u64 t0,.param .u64 t1,.param .u64 t2,.param .u64 out,.param .u64 chain,.param .u64 sums,.param .u32 n,.param .u32 clen,.param .u32 left0){\n"
    ".reg .u32 %r<12>; .reg .u64 %rd<24>; .reg .pred %p<8>;\n"
    "ld.param.u64 %rd1,[t0]; ld.param.u64 %rd2,[t1]; ld.param.u64 %rd3,[t2]; ld.param.u64 %rd4,[out];\n"
    "ld.param.u64 %rd5,[chain]; ld.param.u64 %rd6,[sums]; ld.param.u32 %r1,[n]; ld.param.u32 %r2,[clen]; ld.param.u32 %r3,[left0];\n"
    "mov.u32 %r4,%tid.x; mov.u32 %r5,%ctaid.x; mov.u32 %r6,%ntid.x; mad.lo.u32 %r4,%r5,%r6,%r4;\n"
    "setp.ge.u32 %p0,%r4,%r1; @%p0 bra FG_DONE;\n"
    "cvt.u64.u32 %rd7,%r4; mul.lo.u64 %rd7,%rd7,8;\n"
    "add.u64 %rd8,%rd1,%rd7; ld.global.u64 %rd9,[%rd8];\n"
    "add.u64 %rd10,%rd2,%rd7; ld.global.u64 %rd11,[%rd10];\n"
    "add.u64 %rd12,%rd3,%rd7; ld.global.u64 %rd13,[%rd12];\n"
    "mov.u64 %rd14,0;\n"
    "mov.u32 %r7,0;\n"
    "FG_LOOP:\n"
    "setp.ge.u32 %p1,%r7,%r2; @%p1 bra FG_END;\n"
    "cvt.u64.u32 %rd15,%r7; add.u64 %rd16,%rd5,%rd15; ld.global.u8 %rd17,[%rd16];\n"
    "and.b64 %rd18,%rd17,15; shr.u64 %rd19,%rd17,4; and.b64 %rd19,%rd19,15;\n"
    "mov.u64 %rd20,%rd14;\n"
    "setp.eq.u64 %p2,%rd19,0; @%p2 mov.u64 %rd20,%rd9;\n"
    "setp.eq.u64 %p2,%rd19,1; @%p2 mov.u64 %rd20,%rd11;\n"
    "setp.eq.u64 %p2,%rd19,2; @%p2 mov.u64 %rd20,%rd13;\n"
    "mov.u64 %rd21,%rd14;\n"
    "setp.ne.u32 %p3,%r7,0; @%p3 bra FG_LEFT_DONE;\n"
    "mov.u64 %rd21,%rd9;\n"
    "setp.eq.u32 %p4,%r3,1; @%p4 mov.u64 %rd21,%rd11;\n"
    "setp.eq.u32 %p4,%r3,2; @%p4 mov.u64 %rd21,%rd13;\n"
    "FG_LEFT_DONE:\n"
    "setp.eq.u64 %p5,%rd18,3; @%p5 mul.lo.u64 %rd14,%rd21,%rd20;\n"
    "setp.eq.u64 %p5,%rd18,2; @%p5 sub.u64 %rd14,%rd21,%rd20;\n"
    "setp.eq.u64 %p5,%rd18,1; @%p5 add.u64 %rd14,%rd21,%rd20;\n"
    "add.u32 %r7,%r7,1;\n"
    "bra FG_LOOP;\n"
    "FG_END:\n"
    "add.u64 %rd22,%rd4,%rd7; st.global.u64 [%rd22],%rd14;\n"
    "atom.global.add.u64 %rd23,[%rd6],%rd14;\n"
    "mul.lo.u64 %rd23,%rd9,%rd13; add.u64 %rd22,%rd6,8;\n"
    "atom.global.add.u64 %rd21,[%rd22],%rd23;\n"
    "FG_DONE: ret; }\n";
static CUmodule g_mod_fused;
static CUdeviceptr g_dt0, g_dt1, g_dt2, g_dout, g_dchain, g_dsums;
static size_t g_gcap;

static int load_sym(void **dst, const char *name) {
#ifdef _WIN32
    *dst = (void *)GetProcAddress(g_cuda, name);
#else
    *dst = dlsym(g_cuda, name);
#endif
    return *dst ? 0 : -1;
}

static int open_driver(void) {
#ifdef _WIN32
    g_cuda = LoadLibraryA("nvcuda.dll");
    return g_cuda ? 0 : -1;
#else
    g_cuda = dlopen("libcuda.so.1", RTLD_NOW);
    if (!g_cuda) g_cuda = dlopen("/usr/lib/wsl/lib/libcuda.so.1", RTLD_NOW);
    return g_cuda ? 0 : -1;
#endif
}

int wave_cuda_init(void) {
    CUresult r;
    CUdevice dev = 0;
    if (g_mod) return 0;
    if (g_failed) return -1;
    if (open_driver() != 0) { g_failed = 1; return -1; }
    if (load_sym((void **)&cuInit, "cuInit") ||
        load_sym((void **)&cuDeviceGet, "cuDeviceGet") ||
        load_sym((void **)&cuModuleLoadData, "cuModuleLoadData") ||
        load_sym((void **)&cuModuleGetFunction, "cuModuleGetFunction") ||
        load_sym((void **)&cuLaunchKernel, "cuLaunchKernel") ||
        load_sym((void **)&cuCtxSynchronize, "cuCtxSynchronize")) {
        g_failed = 1;
        return -1;
    }
    if (load_sym((void **)&cuMemAlloc, "cuMemAlloc_v2")) load_sym((void **)&cuMemAlloc, "cuMemAlloc");
    if (load_sym((void **)&cuMemFree, "cuMemFree_v2")) load_sym((void **)&cuMemFree, "cuMemFree");
    if (load_sym((void **)&cuMemcpyHtoD, "cuMemcpyHtoD_v2")) load_sym((void **)&cuMemcpyHtoD, "cuMemcpyHtoD");
    if (load_sym((void **)&cuMemcpyDtoH, "cuMemcpyDtoH_v2")) load_sym((void **)&cuMemcpyDtoH, "cuMemcpyDtoH");
    if (load_sym((void **)&cuCtxCreate, "cuCtxCreate_v2")) load_sym((void **)&cuCtxCreate, "cuCtxCreate");
    if (load_sym((void **)&cuMemsetD8, "cuMemsetD8_v2")) load_sym((void **)&cuMemsetD8, "cuMemsetD8");
    if (load_sym((void **)&cuModuleLoadDataEx, "cuModuleLoadDataEx")) cuModuleLoadDataEx = NULL;
    if (!cuMemAlloc || !cuMemFree || !cuMemcpyHtoD || !cuMemcpyDtoH || !cuCtxCreate || !cuMemsetD8) {
        g_failed = 1;
        return -1;
    }
    r = cuInit(0);
    if (r) { g_failed = 1; return -1; }
    r = cuDeviceGet(&dev, 0);
    if (r) { g_failed = 1; return -1; }
    r = cuCtxCreate(&g_ctx, 0, dev);
    if (r) { g_failed = 1; return -1; }
    {
        char log[4096];
        int opts[2] = {5, 6};
        void *vals[2] = {log, (void *)(uintptr_t)sizeof(log)};
        memset(log, 0, sizeof(log));
        if (cuModuleLoadDataEx) r = cuModuleLoadDataEx(&g_mod, k_ptx, 2, opts, vals);
        else r = cuModuleLoadData(&g_mod, k_ptx);
        if (r) { g_failed = 1; return -1; }
    }
    if (cuModuleGetFunction(&g_fill, g_mod, "fill_i64") ||
        cuModuleGetFunction(&g_add, g_mod, "add_i64") ||
        cuModuleGetFunction(&g_mul, g_mod, "mul_i64") ||
        cuModuleGetFunction(&g_sub, g_mod, "sub_i64") ||
        cuModuleGetFunction(&g_sum, g_mod, "sum_i64") ||
        cuModuleGetFunction(&g_dot, g_mod, "dot_i64") ||
        cuModuleGetFunction(&g_pixfill, g_mod, "fill_u32")) {
        g_failed = 1;
        return -1;
    }
    /* Stage 11A fused-graph kernel lives in its own module (header + body). */
    {
        char log2[4096];
        int opts2[2] = {5, 6};
        void *vals2[2] = {log2, (void *)(uintptr_t)sizeof(log2)};
        const char *tend = strstr(k_ptx, ".address_size 64\n");
        char *src;
        g_fused = NULL;
        if (tend) {
            size_t hl = (size_t)(tend - k_ptx) + strlen(".address_size 64\n");
            src = (char *)malloc(hl + strlen(k_ptx_fused) + 1);
            if (src) {
                memcpy(src, k_ptx, hl);
                strcpy(src + hl, k_ptx_fused);
                memset(log2, 0, sizeof(log2));
                if (cuModuleLoadDataEx) r = cuModuleLoadDataEx(&g_mod_fused, src, 2, opts2, vals2);
                else r = cuModuleLoadData(&g_mod_fused, src);
                free(src);
                if (r == 0) cuModuleGetFunction(&g_fused, g_mod_fused, "fused_graph_i64");
            }
        }
    }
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
    unsigned grid;
    if (n == 0) return 0;
    if (local == 0) local = 1;
    if (local > n) local = n;
    grid = (n + local - 1) / local;
    if (cuLaunchKernel(fn, grid, 1, 1, local, 1, 1, 0, NULL, args, NULL)) return -1;
    return cuCtxSynchronize() ? -1 : 0;
}

int wave_cuda_run(const GpuJobHdr *h, const int64_t *a, const int64_t *b, int64_t *c, GpuRspHdr *rsp) {
    uint32_t n = h->n;
    uint32_t local = h->local ? h->local : 256;
    if (n > 65536u) return -1;
    if (wave_cuda_init() != 0) return -1;
    if (ensure_cap(n ? n : 1) != 0) return -1;
    memset(rsp, 0, sizeof(*rsp));
    memcpy(rsp->magic, GPU_RSP_MAGIC, 8);
    rsp->used = 1;

    if (h->op == GPU_OP_PIXFILL) {
        CUdeviceptr dst = g_da;
        uint32_t nn = n;
        uint32_t color = (uint32_t)h->start;
        void *args[] = {&dst, &nn, &color};
        if (launch(g_pixfill, n, local, args) != 0) return -1;
        if (n && cuMemcpyDtoH(c, g_da, (size_t)n * 4) != 0) return -1;
        rsp->ok = 1;
        rsp->result = (int64_t)color;
        return 0;
    }
    if (h->op == GPU_OP_FILL) {
        CUdeviceptr dst = g_da;
        uint32_t nn = n;
        int64_t start = h->start, step = h->step;
        void *args[] = {&dst, &nn, &start, &step};
        if (launch(g_fill, n, local, args) != 0) return -1;
        if (n && cuMemcpyDtoH(c, g_da, (size_t)n * 8) != 0) return -1;
        rsp->ok = 1;
        rsp->c0 = n ? c[0] : 0;
        rsp->c1 = n > 1 ? c[1] : 0;
        rsp->clast = n ? c[n - 1] : 0;
        rsp->result = rsp->clast;
        return 0;
    }
    if (h->op == GPU_OP_ADD || h->op == GPU_OP_MUL || h->op == GPU_OP_SUB) {
        CUdeviceptr da = g_da, db = g_db, dc = g_dc;
        uint32_t nn = n;
        void *args[] = {&da, &db, &dc, &nn};
        CUfunction fn = h->op == GPU_OP_MUL ? g_mul : (h->op == GPU_OP_SUB ? g_sub : g_add);
        if (n && (cuMemcpyHtoD(g_da, a, (size_t)n * 8) || cuMemcpyHtoD(g_db, b, (size_t)n * 8))) return -1;
        if (launch(fn, n, local, args) != 0) return -1;
        if (n && cuMemcpyDtoH(c, g_dc, (size_t)n * 8) != 0) return -1;
        rsp->ok = 1;
        rsp->c0 = n ? c[0] : 0;
        rsp->c1 = n > 1 ? c[1] : 0;
        rsp->clast = n ? c[n - 1] : 0;
        rsp->result = rsp->clast;
        return 0;
    }
    if (h->op == GPU_OP_SUM) {
        CUdeviceptr da = g_da, ds = g_ds;
        uint32_t nn = n;
        void *args[] = {&da, &ds, &nn};
        if (n && cuMemcpyHtoD(g_da, a, (size_t)n * 8)) return -1;
        if (cuMemsetD8(g_ds, 0, 8)) return -1;
        if (launch(g_sum, n, local, args) != 0) return -1;
        if (cuMemcpyDtoH(&rsp->result, g_ds, 8) != 0) return -1;
        rsp->ok = 1;
        return 0;
    }
    if (h->op == GPU_OP_DOT) {
        CUdeviceptr da = g_da, db = g_db, ds = g_ds;
        uint32_t nn = n;
        void *args[] = {&da, &db, &ds, &nn};
        if (n && (cuMemcpyHtoD(g_da, a, (size_t)n * 8) || cuMemcpyHtoD(g_db, b, (size_t)n * 8))) return -1;
        if (cuMemsetD8(g_ds, 0, 8)) return -1;
        if (launch(g_dot, n, local, args) != 0) return -1;
        if (cuMemcpyDtoH(&rsp->result, g_ds, 8) != 0) return -1;
        rsp->ok = 1;
        return 0;
    }
    return -1;
}

static int ensure_gcap(size_t n) {
    size_t bytes = n * 8;
    if (bytes < 8) bytes = 8;
    if (g_gcap >= bytes) return 0;
    if (g_dt0) cuMemFree(g_dt0);
    if (g_dt1) cuMemFree(g_dt1);
    if (g_dt2) cuMemFree(g_dt2);
    if (g_dout) cuMemFree(g_dout);
    if (g_dchain) cuMemFree(g_dchain);
    if (g_dsums) cuMemFree(g_dsums);
    g_dt0 = g_dt1 = g_dt2 = g_dout = g_dchain = g_dsums = 0;
    g_gcap = 0;
    if (cuMemAlloc(&g_dt0, bytes) || cuMemAlloc(&g_dt1, bytes) || cuMemAlloc(&g_dt2, bytes) ||
        cuMemAlloc(&g_dout, bytes) || cuMemAlloc(&g_dchain, 16) || cuMemAlloc(&g_dsums, 16))
        return -1;
    g_gcap = bytes;
    return 0;
}

/* Host-side integer interpreter of the same chain: the inf-vein subgraph engine. */
static int graph_chain_cpu(const GpuJobHdr *h, const int64_t *t0, const int64_t *t1, const int64_t *t2,
                           int64_t *out, int64_t *sum, int64_t *dot) {
    uint32_t n = h->n, clen = h->rules, left0 = h->local, i, s;
    unsigned char chain[8];
    uint64_t desc = (uint64_t)h->start;
    for (s = 0; s < 8; s++) chain[s] = (unsigned char)((desc / ((uint64_t)1 << (8 * s))) % 256);
    *sum = 0;
    *dot = 0;
    for (i = 0; i < n; i++) {
        int64_t v = 0;
        for (s = 0; s < clen; s++) {
            int op = chain[s] % 16;
            int rhs = (chain[s] / 16) % 16;
            int64_t b = v, a;
            if (rhs == 0) b = t0[i];
            else if (rhs == 1) b = t1[i];
            else if (rhs == 2) b = t2[i];
            if (s == 0) a = left0 == 1 ? t1[i] : (left0 == 2 ? t2[i] : t0[i]);
            else a = v;
            if (op == 1) v = a + b;
            else if (op == 2) v = a - b;
            else if (op == 3) v = a * b;
            else return -1;
        }
        out[i] = v;
        *sum += v;
        *dot += t0[i] * t2[i];
    }
    return 0;
}

int wave_cuda_run_graph(const GpuJobHdr *h, const int64_t *t0, const int64_t *t1, const int64_t *t2,
                        int64_t *out, GpuRspHdr *rsp) {
    uint32_t n = h->n, clen = h->rules, left0 = h->local, s;
    unsigned char chain[8];
    uint64_t desc = (uint64_t)h->start;
    int64_t sums[2] = {0, 0};
    memset(rsp, 0, sizeof(*rsp));
    memcpy(rsp->magic, GPU_RSP_MAGIC, 8);
    if (n < 1 || n > 4096 || clen < 1 || clen > 8 || left0 > 2) return -1;
    for (s = 0; s < 8; s++) chain[s] = (unsigned char)((desc / ((uint64_t)1 << (8 * s))) % 256);
    for (s = 0; s < clen; s++) {
        int op = chain[s] % 16, rhs = (chain[s] / 16) % 16;
        if (op < 1 || op > 3 || rhs > 3) return -1;
    }
    if (h->op == GPU_OP_VEIN_SUBGRAPH) {
        /* inf-vein subgraph engine on the host: computes the subgraph output tensor itself. */
        if (graph_chain_cpu(h, t0, t1, t2, out, &sums[0], &sums[1]) != 0) return -1;
        rsp->ok = 1;
        rsp->used = 1;
        rsp->result = sums[0];
        rsp->c0 = sums[1];
        rsp->c1 = 0;
        rsp->clast = GPU_OP_VEIN_SUBGRAPH;
        return 0;
    }
    if (h->op != GPU_OP_FUSED_GRAPH) return -1;
    if (wave_cuda_init() != 0 || !g_fused) return -1;
    if (ensure_gcap(n) != 0) return -1;
    {
        CUdeviceptr d0 = g_dt0, d1 = g_dt1, d2 = g_dt2, dout = g_dout, dch = g_dchain, dsu = g_dsums;
        uint32_t nn = n, cc = clen, lf = left0, local = 256;
        void *args[] = {&d0, &d1, &d2, &dout, &dch, &dsu, &nn, &cc, &lf};
        if (cuMemcpyHtoD(g_dt0, t0, (size_t)n * 8) || cuMemcpyHtoD(g_dt1, t1, (size_t)n * 8) ||
            cuMemcpyHtoD(g_dt2, t2, (size_t)n * 8) || cuMemcpyHtoD(g_dchain, chain, 8))
            return -1;
        if (cuMemsetD8(g_dsums, 0, 16)) return -1;
        if (launch(g_fused, n, local, args) != 0) return -1;
        if (cuMemcpyDtoH(out, g_dout, (size_t)n * 8) || cuMemcpyDtoH(sums, g_dsums, 16)) return -1;
    }
    rsp->ok = 1;
    rsp->used = 1;
    rsp->result = sums[0];
    rsp->c0 = sums[1];
    rsp->c1 = 1;
    rsp->clast = GPU_OP_FUSED_GRAPH;
    return 0;
}
