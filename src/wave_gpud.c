#include "gpu_cuda.h"
#include "gpu_ipc.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* Included so the documented one-line build keeps working. */
#include "gpu_frame.c"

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

static int read_full(SOCKET s, void *buf, size_t n) {
    char *p = buf;
    size_t got = 0;
    while (got < n) {
        int want = n - got > (1u << 30) ? (1 << 30) : (int)(n - got);
        int r = recv(s, p + got, want, 0);
        if (r <= 0) return -1;
        got += r;
    }
    return 0;
}

static int write_full(SOCKET s, const void *buf, size_t n) {
    const char *p = buf;
    size_t sent = 0;
    while (sent < n) {
        int want = n - sent > (1u << 30) ? (1 << 30) : (int)(n - sent);
        int r = send(s, p + sent, want, 0);
        if (r <= 0) return -1;
        sent += r;
    }
    return 0;
}

/* Grow a buffer only as bytes actually arrive. */
static int read_grow(SOCKET s, GfBuf *b, size_t n) {
    while (n) {
        size_t k = n > (1u << 20) ? (1u << 20) : n;
        if (gf_reserve(b, b->n + k + 8) || read_full(s, b->p + b->n, k)) return -1;
        b->n += k; n -= k;
    }
    return 0;
}

/* ---- Stage 11A: whole-graph fused CUDA batch (op 10) / inf-vein subgraph (op 11) ----
   One request -> one response. Payload packing keeps both directions inside the
   guest 512-byte TCP mailbox: inputs 14 bits/element (t0:5, t1:5, t2:4),
   output 10 bits/element. Returns 0 on success, -1 on transport error. */
static uint32_t graph_get_bits(const unsigned char *p, uint64_t bit, uint32_t width) {
    uint32_t v = 0, i;
    for (i = 0; i < width; i++) {
        uint64_t b = bit + i;
        v |= (uint32_t)((p[b / 8] >> (b % 8)) & 1u) << i;
    }
    return v;
}
static void graph_put_bits(unsigned char *p, uint64_t bit, uint32_t width, uint32_t v) {
    uint32_t i;
    for (i = 0; i < width; i++) {
        uint64_t b = bit + i;
        if ((v >> i) & 1u) p[b / 8] |= (unsigned char)(1u << (b % 8));
    }
}
static int graph_is_op(uint32_t op) {
    return op == GPU_OP_FUSED_GRAPH || op == GPU_OP_VEIN_SUBGRAPH;
}
static size_t graph_in_bytes(uint32_t n) { return ((uint64_t)n * 14u + 7u) / 8u; }
static size_t graph_out_bytes(uint32_t n) { return ((uint64_t)n * 10u + 7u) / 8u; }

/* Runs a graph job whose packed input is in pk; on success pk holds the output. */
static int run_graph(const GpuJobHdr *job, unsigned char *pk, GpuRspHdr *out_rsp) {
    GpuRspHdr rsp;
    int64_t *t0, *t1, *t2, *out;
    uint32_t n = job->n, i;
    size_t outb = graph_out_bytes(n);
    int ok = 0;
    memset(&rsp, 0, sizeof(rsp));
    memcpy(rsp.magic, GPU_RSP_MAGIC, 8);
    t0 = calloc(n, 8); t1 = calloc(n, 8); t2 = calloc(n, 8); out = calloc(n, 8);
    if (t0 && t1 && t2 && out) {
        int range_ok = 1;
        for (i = 0; i < n; i++) {
            t0[i] = graph_get_bits(pk, (uint64_t)i * 14u, 5);
            t1[i] = graph_get_bits(pk, (uint64_t)i * 14u + 5u, 5);
            t2[i] = graph_get_bits(pk, (uint64_t)i * 14u + 10u, 4);
        }
        if (wave_cuda_run_graph(job, t0, t1, t2, out, &rsp) == 0 && rsp.ok) {
            for (i = 0; i < n; i++) {
                if (out[i] < 0 || out[i] > 1023) range_ok = 0;
            }
            if (range_ok) ok = 1;
        }
        if (ok) {
            memset(pk, 0, outb);
            for (i = 0; i < n; i++) graph_put_bits(pk, (uint64_t)i * 10u, 10, (uint32_t)out[i]);
        }
    }
    free(t0); free(t1); free(t2); free(out);
    if (!ok) {
        memset(&rsp, 0, sizeof(rsp));
        memcpy(rsp.magic, GPU_RSP_MAGIC, 8);
    }
    *out_rsp = rsp;
    return ok;
}

static int serve_graph(SOCKET c, const GpuJobHdr *job) {
    GpuRspHdr rsp;
    GfBuf b = {0};
    int rc;
    memset(&rsp, 0, sizeof(rsp));
    memcpy(rsp.magic, GPU_RSP_MAGIC, 8);
    if (job->n < 1) return write_full(c, &rsp, sizeof(rsp));
    if (read_grow(c, &b, graph_in_bytes(job->n))) { free(b.p); return -1; }
    run_graph(job, b.p, &rsp);
    rc = write_full(c, &rsp, sizeof(rsp));
    if (!rc && rsp.ok) rc = write_full(c, b.p, graph_out_bytes(job->n));
    free(b.p);
    return rc;
}

static size_t job_in(const GpuJobHdr *j) {
    if (graph_is_op(j->op)) return graph_in_bytes(j->n);
    return (gpu_job_needs_a(j->op) ? (size_t)j->n * gpu_job_esz(j->op) : 0) + (gpu_job_needs_b(j->op) ? (size_t)j->n * 8 : 0);
}

/* Legacy operators 1..11 with buffers sized from the job itself. */
static int run_legacy(const GpuJobHdr *j, unsigned char *in, GfBuf *out) {
    GpuRspHdr rsp;
    size_t n = j->n, at = out->n;
    memset(&rsp, 0, sizeof(rsp));
    memcpy(rsp.magic, GPU_RSP_MAGIC, 8);
    if (gf_push(out, &rsp, sizeof(rsp))) return -1;
    if (graph_is_op(j->op)) {
        if (n && run_graph(j, in, &rsp)) gf_push(out, in, graph_out_bytes(j->n));
    } else {
        int64_t *a = calloc(n + 1, 8), *b = calloc(n + 1, 8), *c = calloc(n + 1, 8);
        if (a && b && c) {
            size_t na = gpu_job_needs_a(j->op) ? n * gpu_job_esz(j->op) : 0;
            if (na) memcpy(a, in, na);
            if (n && gpu_job_needs_b(j->op)) memcpy(b, in + na, n * 8);
            if (wave_cuda_run(j, a, b, c, &rsp) != 0) { rsp.ok = 0; rsp.used = 0; }
            else if (rsp.ok && n && gpu_job_needs_c(j->op)) gf_push(out, c, n * gpu_job_esz(j->op));
        }
        free(a); free(b); free(c);
    }
    memcpy(out->p + at, &rsp, sizeof(rsp));
    return rsp.ok ? 0 : 1;
}

typedef struct { GfBuf in, out; int tainted, last_rc; } Stream;
static unsigned long long g_ops[32];

static void stream_log(uint32_t op, int rc, size_t in, const GfBuf *out) {
    uint32_t h[8] = {0};
    if (out->n >= 32) memcpy(h, out->p, 32);
    if (op < 32) g_ops[op]++;
    fprintf(stderr, "stream op=%u rc=%d in=%llu out=%llu size=%ux%u tiles=%u a=%u gpu_us=%u b=%u c=%u count=%llu\n",
            op, rc, (unsigned long long)in, (unsigned long long)out->n, h[1], h[2], h[3], h[4], h[5], h[6], h[7], op < 32 ? g_ops[op] : 0);
    fflush(stderr);
}

static int serve_stream(SOCKET c, Stream *st, GpuStreamHdr *h) {
    uint32_t idx = 0;
    GpuStreamHdr first = *h;
    st->in.n = 0;
    if (gf_reserve(&st->in, 64)) return -1;
    for (;;) {
        if (h->chunk_idx != idx || h->frame_id != first.frame_id || h->op != first.op || h->total_bytes != first.total_bytes) return -1;
        if (h->chunk_bytes > first.total_bytes - st->in.n) return -1;
        if (read_grow(c, &st->in, h->chunk_bytes)) return -1;
        if (h->flags & GPU_SF_LAST) break;
        idx++;
        if (read_full(c, h, sizeof(*h)) || memcmp(h->magic, GPU_STREAM_MAGIC, 8)) return -1;
    }
    if (st->in.n != first.total_bytes) return -1;
    int rc = 1;
    if (h->flags & GPU_SF_AGAIN) rc = st->last_rc;
    else {
    st->out.n = 0;
    if (h->flags & GPU_SF_RESET) { gf_reset(); st->tainted = 0; }
    if (first.op >= GPU_OP_SCENE_CACHE_PUT) {
        if (!st->tainted) rc = gf_exec(first.op, st->in.p, st->in.n, &st->out);
        else { uint32_t e[8] = {1}; gf_push(&st->out, e, 32); }
        stream_log(first.op, rc, st->in.n, &st->out);
    } else if (st->in.n >= sizeof(GpuJobHdr)) {
        GpuJobHdr j;
        memcpy(&j, st->in.p, sizeof(j));
        if (j.op == first.op && job_in(&j) == st->in.n - sizeof(j)) rc = run_legacy(&j, st->in.p + sizeof(j), &st->out);
    }
    if (h->flags & GPU_SF_QUIET) { if (rc) st->tainted = 1; return 0; }
    if (st->tainted) rc = 1;
    st->tainted = 0;
    st->last_rc = rc;
    }
    GpuStreamHdr r = first;
    r.total_bytes = st->out.n;
    r.flags = GPU_SF_REPLY | (rc ? GPU_SF_ERR : 0);
    r.aux = 0;
    size_t win = (h->flags & GPU_SF_PACED) && h->aux > sizeof(r) ? h->aux - sizeof(r) : (size_t)262144;
    if ((h->flags & GPU_SF_WINDOW) && h->aux >= 1024) win = h->aux;
    uint32_t credit = 0;
    size_t off = 0;
    GfBuf msg = {0};
    int err = 0;
    r.chunk_idx = 0;
    for (;;) {
        size_t k = st->out.n - off;
        if (k > win) k = win;
        r.chunk_bytes = (uint32_t)k;
        if (off + k == st->out.n) r.flags |= GPU_SF_LAST;
        msg.n = 0;
        gf_push(&msg, &r, sizeof(r));
        gf_push(&msg, st->out.p ? st->out.p + off : (unsigned char *)&r, k);
        /* Let the guest's stop-and-wait sender see a bare ACK first. */
        if (h->flags & GPU_SF_PACED) Sleep(15);
        if (write_full(c, msg.p, msg.n)) { err = -1; break; }
        off += k;
        if (off == st->out.n) break;
        r.chunk_idx++;
        if (h->flags & GPU_SF_PACED) {
            if (credit) { credit--; continue; }
            GpuStreamHdr cr;
            if (read_full(c, &cr, sizeof(cr)) || !(cr.flags & GPU_SF_CREDIT)) { err = -1; break; }
            if (cr.aux > 1) credit = cr.aux - 1;
        }
    }
    free(msg.p);
    return err;
}

static void serve_client(SOCKET c) {
    GpuJobHdr job;
    GfBuf in = {0}, out = {0};
    Stream st;
    BOOL yes = 1;
    memset(&st, 0, sizeof(st));
    setsockopt(c, IPPROTO_TCP, TCP_NODELAY, (const char *)&yes, sizeof(yes));
    for (;;) {
        if (read_full(c, &job, sizeof(job)) != 0) break;
        if (memcmp(job.magic, GPU_STREAM_MAGIC, 8) == 0) {
            GpuStreamHdr h;
            memcpy(&h, &job, sizeof(h));
            if (serve_stream(c, &st, &h)) break;
            continue;
        }
        if (memcmp(job.magic, GPU_JOB_MAGIC, 8) != 0) break;
        if (graph_is_op(job.op)) {
            if (serve_graph(c, &job) != 0) break;
            continue;
        }
        in.n = out.n = 0;
        if (read_grow(c, &in, job_in(&job))) break;
        if (run_legacy(&job, in.p, &out) < 0) break;
        if (write_full(c, out.p, out.n)) break;
    }
    free(in.p); free(out.p); free(st.in.p); free(st.out.p);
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
