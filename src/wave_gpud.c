#include "gpu_cuda.h"
#include "gpu_ipc.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static HANDLE g_ipc = INVALID_HANDLE_VALUE;

static int ipc_read(void *buf, DWORD n, LONGLONG off) {
    LARGE_INTEGER pos;
    DWORD got = 0;
    pos.QuadPart = off;
    if (!SetFilePointerEx(g_ipc, pos, NULL, FILE_BEGIN)) return -1;
    if (!ReadFile(g_ipc, buf, n, &got, NULL) || got != n) return -1;
    return 0;
}

static int ipc_write(const void *buf, DWORD n, LONGLONG off) {
    LARGE_INTEGER pos;
    DWORD put = 0;
    pos.QuadPart = off;
    if (!SetFilePointerEx(g_ipc, pos, NULL, FILE_BEGIN)) return -1;
    if (!WriteFile(g_ipc, buf, n, &put, NULL) || put != n) return -1;
    return 0;
}

static int ipc_open(void) {
    LARGE_INTEGER sz;
    GpuIpcHdr hdr;
    CreateDirectoryA("out", NULL);
    g_ipc = CreateFileA(GPU_IPC_PATH, GENERIC_READ | GENERIC_WRITE,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL, NULL);
    if (g_ipc == INVALID_HANDLE_VALUE) return -1;
    sz.QuadPart = (LONGLONG)gpu_ipc_bytes();
    if (!SetFilePointerEx(g_ipc, sz, NULL, FILE_BEGIN) || !SetEndOfFile(g_ipc)) return -1;
    memset(&hdr, 0, sizeof(hdr));
    if (ipc_read(&hdr, (DWORD)sizeof(hdr), 0) != 0 || memcmp(hdr.magic, GPU_IPC_MAGIC, 8) != 0) {
        memset(&hdr, 0, sizeof(hdr));
        memcpy(hdr.magic, GPU_IPC_MAGIC, 8);
        if (ipc_write(&hdr, (DWORD)sizeof(hdr), 0) != 0) return -1;
    }
    return 0;
}

static void serve_ipc(void) {
    GpuIpcHdr hdr;
    GpuRspHdr rsp;
    int64_t *a, *b, *c;
    uint32_t n;
    if (g_ipc == INVALID_HANDLE_VALUE) return;
    if (ipc_read(&hdr, (DWORD)sizeof(hdr), 0) != 0) return;
    if (memcmp(hdr.magic, GPU_IPC_MAGIC, 8) != 0) return;
    if (hdr.seq_req == hdr.seq_rsp) return;
    n = hdr.job.n;
    memset(&rsp, 0, sizeof(rsp));
    memcpy(rsp.magic, GPU_RSP_MAGIC, 8);
    a = calloc(GPU_IPC_MAX_N, 8);
    b = calloc(GPU_IPC_MAX_N, 8);
    c = calloc(GPU_IPC_MAX_N, 8);
    if (!a || !b || !c) {
        free(a); free(b); free(c);
        return;
    }
    if (memcmp(hdr.job.magic, GPU_JOB_MAGIC, 8) == 0 && n <= GPU_IPC_MAX_N) {
        if (gpu_job_needs_a(hdr.job.op) && n)
            ipc_read(a, n * gpu_job_esz(hdr.job.op), (LONGLONG)sizeof(GpuIpcHdr));
        if (gpu_job_needs_b(hdr.job.op) && n)
            ipc_read(b, n * 8, (LONGLONG)sizeof(GpuIpcHdr) + (LONGLONG)GPU_IPC_MAX_N * 8);
        if (wave_cuda_run(&hdr.job, a, b, c, &rsp) != 0) {
            rsp.ok = 0;
            rsp.used = 0;
        } else if (gpu_job_needs_c(hdr.job.op) && n) {
            ipc_write(c, n * gpu_job_esz(hdr.job.op), (LONGLONG)sizeof(GpuIpcHdr) + (LONGLONG)GPU_IPC_MAX_N * 16);
        }
    }
    ipc_write(&rsp, (DWORD)sizeof(rsp), (LONGLONG)offsetof(GpuIpcHdr, rsp));
    {
        uint32_t done = hdr.seq_req;
        ipc_write(&done, 4, (LONGLONG)offsetof(GpuIpcHdr, seq_rsp));
    }
    FlushFileBuffers(g_ipc);
    free(a);
    free(b);
    free(c);
}

static int read_full(SOCKET s, void *buf, int n) {
    char *p = buf;
    int got = 0;
    while (got < n) {
        int r = recv(s, p + got, n - got, 0);
        if (r <= 0) return -1;
        got += r;
    }
    return 0;
}

static int write_full(SOCKET s, const void *buf, int n) {
    const char *p = buf;
    int sent = 0;
    while (sent < n) {
        int r = send(s, p + sent, n - sent, 0);
        if (r <= 0) return -1;
        sent += r;
    }
    return 0;
}


/* ---- Stage 11A: whole-graph fused CUDA batch (op 10) / inf-vein subgraph (op 11) ----
   One request -> one response. Payload packing keeps both directions inside the
   guest 512-byte TCP mailbox: inputs 14 bits/element (t0:5, t1:5, t2:4),
   output 10 bits/element. Returns 0 on success, -1 on transport error. */
static uint32_t graph_get_bits(const unsigned char *p, uint32_t bit, uint32_t width) {
    uint32_t v = 0, i;
    for (i = 0; i < width; i++) {
        uint32_t b = bit + i;
        v |= (uint32_t)((p[b / 8] >> (b % 8)) & 1u) << i;
    }
    return v;
}
static void graph_put_bits(unsigned char *p, uint32_t bit, uint32_t width, uint32_t v) {
    uint32_t i;
    for (i = 0; i < width; i++) {
        uint32_t b = bit + i;
        if ((v >> i) & 1u) p[b / 8] |= (unsigned char)(1u << (b % 8));
    }
}
static int graph_is_op(uint32_t op) {
    return op == GPU_OP_FUSED_GRAPH || op == GPU_OP_VEIN_SUBGRAPH;
}
static uint32_t graph_in_bytes(uint32_t n) { return (n * 14u + 7u) / 8u; }
static uint32_t graph_out_bytes(uint32_t n) { return (n * 10u + 7u) / 8u; }

static int serve_graph(SOCKET c, const GpuJobHdr *job) {
    GpuRspHdr rsp;
    unsigned char pk[1024];
    int64_t *t0, *t1, *t2, *out;
    uint32_t n = job->n, i, inb, outb;
    int ok = 0;
    memset(&rsp, 0, sizeof(rsp));
    memcpy(rsp.magic, GPU_RSP_MAGIC, 8);
    if (n < 1 || n > 256) {
        return write_full(c, &rsp, (int)sizeof(rsp));
    }
    inb = graph_in_bytes(n);
    outb = graph_out_bytes(n);
    if (read_full(c, pk, (int)inb) != 0) return -1;
    t0 = calloc(n, 8); t1 = calloc(n, 8); t2 = calloc(n, 8); out = calloc(n, 8);
    if (t0 && t1 && t2 && out) {
        int range_ok = 1;
        for (i = 0; i < n; i++) {
            t0[i] = graph_get_bits(pk, i * 14u, 5);
            t1[i] = graph_get_bits(pk, i * 14u + 5u, 5);
            t2[i] = graph_get_bits(pk, i * 14u + 10u, 4);
        }
        if (wave_cuda_run_graph(job, t0, t1, t2, out, &rsp) == 0 && rsp.ok) {
            for (i = 0; i < n; i++) {
                if (out[i] < 0 || out[i] > 1023) range_ok = 0;
            }
            if (range_ok) ok = 1;
        }
        if (ok) {
            memset(pk, 0, outb);
            for (i = 0; i < n; i++) graph_put_bits(pk, i * 10u, 10, (uint32_t)out[i]);
        }
    }
    free(t0); free(t1); free(t2); free(out);
    if (!ok) {
        memset(&rsp, 0, sizeof(rsp));
        memcpy(rsp.magic, GPU_RSP_MAGIC, 8);
        return write_full(c, &rsp, (int)sizeof(rsp));
    }
    if (write_full(c, &rsp, (int)sizeof(rsp)) != 0) return -1;
    return write_full(c, pk, (int)outb);
}

static void serve_client(SOCKET c) {
    GpuJobHdr job;
    GpuRspHdr rsp;
    int64_t *a = NULL, *b = NULL, *out = NULL;
    uint32_t n;
    a = calloc(GPU_IPC_MAX_N, 8);
    b = calloc(GPU_IPC_MAX_N, 8);
    out = calloc(GPU_IPC_MAX_N, 8);
    if (!a || !b || !out) goto done;
    for (;;) {
        if (read_full(c, &job, (int)sizeof(job)) != 0) break;
        if (memcmp(job.magic, GPU_JOB_MAGIC, 8) != 0) break;
        if (graph_is_op(job.op)) {
            if (serve_graph(c, &job) != 0) break;
            continue;
        }
        if (job.n > GPU_IPC_MAX_N) break;
        n = job.n;
        if (gpu_job_needs_a(job.op) && n && read_full(c, a, (int)(n * gpu_job_esz(job.op))) != 0) break;
        if (gpu_job_needs_b(job.op) && n && read_full(c, b, (int)(n * 8)) != 0) break;
        memset(&rsp, 0, sizeof(rsp));
        memcpy(rsp.magic, GPU_RSP_MAGIC, 8);
        if (wave_cuda_run(&job, a, b, out, &rsp) != 0) {
            rsp.ok = 0;
            rsp.used = 0;
        }
        if (write_full(c, &rsp, (int)sizeof(rsp)) != 0) break;
        if (rsp.ok && gpu_job_needs_c(job.op) && n && write_full(c, out, (int)(n * gpu_job_esz(job.op))) != 0) break;
    }
done:
    free(a);
    free(b);
    free(out);
    closesocket(c);
}

static void chdir_exe(void) {
    char path[MAX_PATH];
    char *slash;
    DWORD n = GetModuleFileNameA(NULL, path, MAX_PATH);
    if (!n || n >= MAX_PATH) return;
    slash = strrchr(path, '\\');
    if (!slash) return;
    *slash = 0;
    SetCurrentDirectoryA(path);
}

int main(void) {
    WSADATA wsa;
    SOCKET listen_s = INVALID_SOCKET;
    HANDLE lock;
    struct sockaddr_in addr;
    uint32_t beat = 0;
    uint32_t ready = 1;

    chdir_exe();
    CreateDirectoryA("out", NULL);
    lock = CreateFileA("out/gpu_gpud.lock", GENERIC_READ | GENERIC_WRITE, 0, NULL,
                       OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (lock == INVALID_HANDLE_VALUE) return 0;

    if (wave_cuda_init() != 0) {
        fprintf(stderr, "wave_gpud: CUDA unavailable\n");
        return 1;
    }
    if (ipc_open() != 0) return 1;

    WSAStartup(MAKEWORD(2, 2), &wsa);
    listen_s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listen_s != INVALID_SOCKET) {
        BOOL yes = 1;
        setsockopt(listen_s, SOL_SOCKET, SO_REUSEADDR, (const char *)&yes, sizeof(yes));
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons(GPU_IPC_PORT);
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (bind(listen_s, (struct sockaddr *)&addr, sizeof(addr)) == 0) listen(listen_s, 1);
        else {
            closesocket(listen_s);
            listen_s = INVALID_SOCKET;
        }
    }

    ipc_write(&ready, 4, (LONGLONG)offsetof(GpuIpcHdr, ready));
    FlushFileBuffers(g_ipc);
    for (;;) {
        beat++;
        ipc_write(&beat, 4, (LONGLONG)offsetof(GpuIpcHdr, beat));
        FlushFileBuffers(g_ipc);
        serve_ipc();
        if (listen_s != INVALID_SOCKET) {
            fd_set fds;
            struct timeval tv;
            FD_ZERO(&fds);
            FD_SET(listen_s, &fds);
            tv.tv_sec = 0;
            tv.tv_usec = 1000;
            if (select(0, &fds, NULL, NULL, &tv) > 0) {
                SOCKET c = accept(listen_s, NULL, NULL);
                if (c != INVALID_SOCKET) serve_client(c);
            }
        } else {
            Sleep(1);
        }
    }
}
