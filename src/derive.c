#include "derive_priv.h"
#include "os.h"
#include "fate.h"
#include "tile.h"
#include "lang.h"
#include "gpu.h"

#include <stdlib.h>
#include <string.h>

void grow(Image *m, size_t need) {
    if (m->n + need <= m->cap) return;
    m->cap = m->cap ? m->cap * 2 : 4096;
    while (m->n + need > m->cap) m->cap *= 2;
    m->code = realloc(m->code, m->cap);
    if (!m->code) die("out of memory");
}

void e8(Ctx *C, uint8_t b) {
    grow(C->img, 1);
    C->img->code[C->img->n++] = b;
}
void e32(Ctx *C, uint32_t v) {
    e8(C, (uint8_t)v); e8(C, (uint8_t)(v >> 8));
    e8(C, (uint8_t)(v >> 16)); e8(C, (uint8_t)(v >> 24));
}
void e64(Ctx *C, uint64_t v) {
    for (int i = 0; i < 8; i++) e8(C, (uint8_t)(v >> (8 * i)));
}
size_t here(Ctx *C) { return C->img->n; }
void patch32(Ctx *C, size_t at, uint32_t v) {
    C->img->code[at] = (uint8_t)v;
    C->img->code[at + 1] = (uint8_t)(v >> 8);
    C->img->code[at + 2] = (uint8_t)(v >> 16);
    C->img->code[at + 3] = (uint8_t)(v >> 24);
}

typedef struct { const char *name; int64_t lo, hi; } MemSpan;

/* Linear memory layout of a compiled module:
 *   [0, WAVE_OS_RESERVE)              OS bridge
 *   [WAVE_OS_RESERVE, data_end)       static bufs + string pool
 *   [glob_base, glob_base + n*stride) global table, sized per module
 *   [heap_base, WAVE_TILE_ARENA_END)  Tile heap
 *   fixed runtime slot blocks above WAVE_TILE_ARENA_END. */
void layout_globals(Ctx *C, int count, int64_t stride, int64_t data_end) {
    if (count < 0 || stride <= 0 || data_end < WAVE_OS_RESERVE)
        die("invalid global table layout (count %d, stride %lld, data end 0x%llx)",
            count, (long long)stride, (unsigned long long)data_end);
    int64_t base = (data_end + 15) & ~(int64_t)15;
    int64_t end = base + (int64_t)count * stride;
    int64_t heap = (end + 15) & ~(int64_t)15;
    int64_t limit = (int64_t)WAVE_TILE_ARENA_END;
    if (heap >= limit)
        die("linear memory overflow: %d globals (%lld bytes at 0x%llx..0x%llx) collide with the runtime heap cell at 0x%llx",
            count, (long long)(end - base), (unsigned long long)base,
            (unsigned long long)end, (unsigned long long)limit);
    MemSpan spans[] = {
        {"os bridge", 0, WAVE_OS_RESERVE},
        {"static data", WAVE_OS_RESERVE, data_end},
        {"global table", base, end},
        {"tile heap", heap, limit},
        {"heap cell", limit, limit + 0x18},
        {"fate slots", (int64_t)WAVE_FATE_OFF, (int64_t)WAVE_FATE_OFF + FATE_SLOT_FRAME_DT + 8},
        {"tile slots", (int64_t)WAVE_TILE_OFF, (int64_t)WAVE_TILE_OFF + TILE_POOL_BASE + TILE_POOL_COUNT * TILE_POOL_STRIDE},
        {"lang slots", (int64_t)WAVE_LANG_OFF, (int64_t)WAVE_LANG_OFF + 8},
        {"gpu slots", (int64_t)WAVE_GPU_OFF, (int64_t)WAVE_GPU_OFF + 8},
        {"argv page", 0xF0000, (int64_t)WAVE_MEM_SIZE},
    };
    int n = (int)(sizeof(spans) / sizeof(spans[0]));
    for (int i = 0; i < n; i++) {
        if (spans[i].lo < 0 || spans[i].hi < spans[i].lo || spans[i].hi > (int64_t)WAVE_MEM_SIZE)
            die("linear memory span %s out of bounds", spans[i].name);
        for (int j = i + 1; j < n; j++) {
            if (spans[i].lo == spans[i].hi || spans[j].lo == spans[j].hi) continue;
            if (spans[i].lo < spans[j].hi && spans[j].lo < spans[i].hi)
                die("linear memory overlap: %s [0x%llx,0x%llx) and %s [0x%llx,0x%llx)",
                    spans[i].name, (unsigned long long)spans[i].lo, (unsigned long long)spans[i].hi,
                    spans[j].name, (unsigned long long)spans[j].lo, (unsigned long long)spans[j].hi);
        }
    }
    C->glob_base = base;
    C->glob_stride = stride;
    C->nglob = count;
    C->heap_base = heap;
}

uint64_t global_addr(Ctx *C, int idx) {
    if (idx < 0 || idx >= C->nglob) die("global index %d outside table of %d", idx, C->nglob);
    return WAVE_MEM_BASE + (uint64_t)(C->glob_base + (int64_t)idx * C->glob_stride);
}

static void add_ro(Image *m, const void *p, size_t n) {
    if (m->nro + n > m->rocap) {
        m->rocap = m->rocap ? m->rocap * 2 : 1024;
        while (m->nro + n > m->rocap) m->rocap *= 2;
        m->ro = realloc(m->ro, m->rocap);
        if (!m->ro) die("out of memory");
    }
    memcpy(m->ro + m->nro, p, n);
    m->nro += n;
}

typedef struct {
    const char *str;
    size_t len;
    uint64_t mem_off;
} StrPoolEnt;

static StrPoolEnt *g_spool;
static int g_spool_cap;
static int g_nspool;
static uint64_t g_spool_base;
static uint64_t g_spool_cur;

static uint64_t spool_intern(const char *s, size_t len) {
    for (int i = 0; i < g_nspool; i++) {
        if (g_spool[i].len == len && memcmp(g_spool[i].str, s, len) == 0)
            return g_spool[i].mem_off;
    }
    if (g_nspool >= g_spool_cap) {
        g_spool_cap = g_spool_cap ? g_spool_cap * 2 : 1024;
        g_spool = realloc(g_spool, (size_t)g_spool_cap * sizeof(*g_spool));
        if (!g_spool) die("out of memory");
    }
    uint64_t off = g_spool_cur;
    uint64_t sz = (8 + len + 1 + 7) & ~7ull;
    if (off + sz >= 0xCF000ull) die("linear memory overflow");
    g_spool[g_nspool].str = s;
    g_spool[g_nspool].len = len;
    g_spool[g_nspool].mem_off = off;
    g_nspool++;
    g_spool_cur += sz;
    return off;
}

static int spool_find(const char *s, size_t len, uint64_t *out_off) {
    for (int i = 0; i < g_nspool; i++) {
        if (g_spool[i].len == len && memcmp(g_spool[i].str, s, len) == 0) {
            *out_off = g_spool[i].mem_off;
            return 1;
        }
    }
    return 0;
}

static void scan_strs(Op *o) {
    if (!o) return;
    if (o->kind == OP_LIT && o->str && strcmp(o->name, "raw") != 0) {
        spool_intern(o->str, (size_t)o->ival);
    }
    if (o->kind == OP_MAKEOBJ) {
        for (int i = 0; i < o->nlist; i++) {
            spool_intern(o->keys[i], strlen(o->keys[i]));
        }
    }
    scan_strs(o->a);
    scan_strs(o->b);
    scan_strs(o->c);
    for (int i = 0; i < o->nlist; i++) scan_strs(o->list[i]);
    for (int i = 0; i < o->nargs; i++) scan_strs(o->args[i]);
}

static int local_index(Op *fr, const char *name) {
    for (int i = 0; i < fr->nlocals; i++)
        if (strcmp(fr->locals[i], name) == 0) return i;
    return -1;
}

static int global_index(Ctx *C, const char *name) {
    if (!C->prog) return -1;
    for (int i = 0; i < C->prog->nlocals; i++)
        if (strcmp(C->prog->locals[i], name) == 0) return i;
    return -1;
}

static void load_global(Ctx *C, int idx) {
    e8(C, 0x48); e8(C, 0xbb); e64(C, global_addr(C, idx));
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x03);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x53); e8(C, 0x08);
}

static void store_global(Ctx *C, int idx) {
    e8(C, 0x48); e8(C, 0xbb); e64(C, global_addr(C, idx));
    e8(C, 0x48); e8(C, 0x89); e8(C, 0x03);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0x53); e8(C, 0x08);
}

static void load_local(Ctx *C, int idx);
static void store_local(Ctx *C, int idx);

static void load_name(Ctx *C, const char *name) {
    int idx = local_index(C->frame, name);
    if (idx >= 0 && C->frame->frame != FR_PROG) {
        load_local(C, idx);
        return;
    }
    idx = global_index(C, name);
    if (idx >= 0) {
        load_global(C, idx);
        return;
    }
    die("unknown name %s", name);
}

static void store_name(Ctx *C, const char *name) {
    int idx = local_index(C->frame, name);
    if (idx >= 0 && C->frame->frame != FR_PROG) {
        store_local(C, idx);
        return;
    }
    idx = global_index(C, name);
    if (idx >= 0) {
        store_global(C, idx);
        return;
    }
    die("unknown name %s", name);
}

static int stack_slots(Ctx *C) {
    /* Program-frame names live in the global table, never on the stack. */
    if (C->frame->frame == FR_PROG) return 0;
    int n = C->frame->nlocals;
    if (C->img->dense) n = n > 2 ? n - 2 : 0;
    return n;
}

static int32_t slot_off(Ctx *C, int idx) {
    int slot = C->img->dense ? idx - 2 : idx;
    int base = C->img->dense ? 32 : 0;
    return -(base + (slot + 1) * 16);
}

static void load_local(Ctx *C, int idx) {
    if (C->img->dense && idx < 2) {
        if (idx == 0) {
            e8(C, 0x4c); e8(C, 0x89); e8(C, 0xe0); /* rax = r12 */
            e8(C, 0x4c); e8(C, 0x89); e8(C, 0xea); /* rdx = r13 */
        } else {
            e8(C, 0x4c); e8(C, 0x89); e8(C, 0xf0); /* rax = r14 */
            e8(C, 0x4c); e8(C, 0x89); e8(C, 0xfa); /* rdx = r15 */
        }
        return;
    }
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x85); e32(C, (uint32_t)slot_off(C, idx));
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x95); e32(C, (uint32_t)(slot_off(C, idx) + 8));
}

static void store_local(Ctx *C, int idx) {
    if (C->img->dense && idx < 2) {
        if (idx == 0) {
            e8(C, 0x49); e8(C, 0x89); e8(C, 0xc4);
            e8(C, 0x49); e8(C, 0x89); e8(C, 0xd5);
        } else {
            e8(C, 0x49); e8(C, 0x89); e8(C, 0xc6);
            e8(C, 0x49); e8(C, 0x89); e8(C, 0xd7);
        }
        return;
    }
    e8(C, 0x48); e8(C, 0x89); e8(C, 0x85); e32(C, (uint32_t)slot_off(C, idx));
    e8(C, 0x48); e8(C, 0x89); e8(C, 0x95); e32(C, (uint32_t)(slot_off(C, idx) + 8));
}

static void mov_rax_imm(Ctx *C, int64_t v) { e8(C, 0x48); e8(C, 0xb8); e64(C, (uint64_t)v); }
static void push_rax(Ctx *C) { e8(C, 0x50); }
static void push_val(Ctx *C) { e8(C, 0x52); e8(C, 0x50); }
static void pop_val_rbx(Ctx *C) {
    e8(C, 0x5b); /* payload */
    e8(C, 0x59); /* tag into rcx */
}
static void call_rt(Ctx *C, size_t target) {
    e8(C, 0xe8);
    e32(C, (uint32_t)(target - (here(C) + 4)));
}
static void unbox_rax(Ctx *C) { call_rt(C, C->rt_unbox); }
static int alu_code(const char *op) {
    if (op[0] == '+') return 0;
    if (op[0] == '-') return 1;
    if (op[0] == '*') return 2;
    if (op[0] == '/') return 3;
    if (op[0] == '%') return 4;
    if (strcmp(op, "&") == 0) return 5;
    if (strcmp(op, "|") == 0) return 6;
    if (strcmp(op, "^") == 0) return 7;
    if (strcmp(op, "<<") == 0) return 8;
    if (strcmp(op, ">>") == 0) return 9;
    return 4;
}
static int cmp_code(const char *op) {
    if (strcmp(op, "==") == 0) return 0;
    if (strcmp(op, "!=") == 0) return 1;
    if (strcmp(op, "<") == 0) return 2;
    if (strcmp(op, ">") == 0) return 3;
    if (strcmp(op, "<=") == 0) return 4;
    return 5;
}
static int64_t fbits(double f) {
    int64_t v;
    memcpy(&v, &f, 8);
    return v;
}

static void emit_eval(Ctx *C, Op *o);
static void emit_node(Ctx *C, Op *o);
static void emit_path_rdi(Ctx *C, Op *arg);
static void emit_syscall3(Ctx *C, int nr);
static int op_has_loop(Op *o) {
    int i;
    if (!o) return 0;
    if (o->kind == OP_FRAME && o->frame == FR_LOOP) return 1;
    if (op_has_loop(o->a) || op_has_loop(o->b) || op_has_loop(o->c)) return 1;
    for (i = 0; i < o->nlist; i++) if (op_has_loop(o->list[i])) return 1;
    for (i = 0; i < o->nargs; i++) if (op_has_loop(o->args[i])) return 1;
    return 0;
}
static void emit_effect(Ctx *C, Op *o);

static void emit_ref_off(Ctx *C, Op *r) {
    if (r->ref == REF_MEM) {
        emit_eval(C, r->a);
        unbox_rax(C);
        return;
    }
    if (r->ref == REF_BUF) {
        load_name(C, r->name);
        unbox_rax(C);
        if (r->a) {
            push_rax(C);
            emit_eval(C, r->a);
            unbox_rax(C);
            e8(C, 0x48); e8(C, 0x89); e8(C, 0xc3);
            e8(C, 0x58);
            e8(C, 0x48); e8(C, 0x01); e8(C, 0xd8);
        }
        return;
    }
    die("bad ref");
}

static void emit_mem_addr(Ctx *C) {
    /* rax = offset; rax = MEM_BASE + offset */
    e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE); /* mov rbx, MEM_BASE */
    e8(C, 0x48); e8(C, 0x01); e8(C, 0xd8);           /* add rax, rbx */
}

static void emit_os_touch(Ctx *C) {
    e8(C, 0x48); e8(C, 0x3d); e32(C, WAVE_OS_RESERVE);
    e8(C, 0x0f); e8(C, 0x83); size_t skip = here(C); e32(C, 0);
    e8(C, 0x50);
    e8(C, 0x48); e8(C, 0xa1); e64(C, WAVE_MEM_BASE + OS_REFRESH_FN);
    e8(C, 0x48); e8(C, 0x85); e8(C, 0xc0);
    e8(C, 0x0f); e8(C, 0x84); size_t miss = here(C); e32(C, 0);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xe3);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xe4); e8(C, 0xf0);
    e8(C, 0x53);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xec); e8(C, 0x08);
    e8(C, 0xff); e8(C, 0xd0);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x08);
    e8(C, 0x5c);
    patch32(C, miss, (uint32_t)(here(C) - (miss + 4)));
    e8(C, 0x58);
    patch32(C, skip, (uint32_t)(here(C) - (skip + 4)));
}

static void emit_execve(Ctx *C, Op *o, int n) {
    int i, bytes;
    if (o->nargs < n) die("syscall.exec needs %d paths", n);
    for (i = 0; i < n; i++) {
        emit_path_rdi(C, o->args[i]);
        e8(C, 0x57);
    }
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xe3);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xe4); e8(C, 0xf0);
    bytes = (n + 2) * 8;
    if (bytes & 15) bytes += 8;
    e8(C, 0x48); e8(C, 0x81); e8(C, 0xec); e32(C, (uint32_t)bytes);
    for (i = 0; i < n; i++) {
        e8(C, 0x48); e8(C, 0x8b); e8(C, 0x83); e32(C, (uint32_t)((n - 1 - i) * 8));
        e8(C, 0x48); e8(C, 0x89); e8(C, 0x84); e8(C, 0x24); e32(C, (uint32_t)(i * 8));
    }
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0x84); e8(C, 0x24); e32(C, (uint32_t)(n * 8)); e32(C, 0);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0x84); e8(C, 0x24); e32(C, (uint32_t)((n + 1) * 8)); e32(C, 0);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x3c); e8(C, 0x24);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xe6);
    e8(C, 0x48); e8(C, 0x8d); e8(C, 0x94); e8(C, 0x24); e32(C, (uint32_t)((n + 1) * 8));
    emit_syscall3(C, 59);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xdc);
    e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
}

static void emit_path_rdi(Ctx *C, Op *arg) {
    if (arg && arg->kind == OP_LIT && arg->str) {
        emit_eval(C, arg);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc7);
        return;
    }
    emit_eval(C, arg);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_STR);
    e8(C, 0x0f); e8(C, 0x85); size_t notstr = here(C); e32(C, 0);
    e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE);
    e8(C, 0x48); e8(C, 0x01); e8(C, 0xd8);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc0); e8(C, 0x08);
    e8(C, 0xe9); size_t done = here(C); e32(C, 0);
    patch32(C, notstr, (uint32_t)(here(C) - (notstr + 4)));
    unbox_rax(C);
    e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE);
    e8(C, 0x48); e8(C, 0x01); e8(C, 0xd8);
    patch32(C, done, (uint32_t)(here(C) - (done + 4)));
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xc7);
}

static void emit_eval(Ctx *C, Op *o) {
    if (!o) { mov_rax_imm(C, 0); return; }
    switch (o->kind) {
    case OP_LIT:
        if (o->ty == TY_FLOAT) {
            mov_rax_imm(C, fbits(o->fval));
            e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc2); e32(C, TY_FLOAT);
            return;
        }
        if (o->str) {
            uint64_t mem_off = 0;
            if (strcmp(o->name, "raw") != 0 && spool_find(o->str, (size_t)o->ival, &mem_off)) {
                mov_rax_imm(C, (int64_t)mem_off);
                e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc2); e32(C, TY_STR);
                return;
            }
            size_t off = C->str_cursor;
            add_ro(C->img, o->str, (size_t)o->ival + 1);
            C->str_cursor += (size_t)o->ival + 1;
            e8(C, 0x48); e8(C, 0xbe); /* mov rsi, imm */
            ctx_need_strs(C);
            C->strs[C->nstrs].at = here(C);
            C->strs[C->nstrs].str_off = off;
            C->nstrs++;
            e64(C, 0);
            if (strcmp(o->name, "raw") == 0) {
                e8(C, 0x48); e8(C, 0x89); e8(C, 0xf0);
                e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
                return;
            }
            e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc1); e32(C, (uint32_t)o->ival);
            call_rt(C, C->rt_make_str);
            return;
        }
        mov_rax_imm(C, o->ival);
        e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
        return;
    case OP_LOAD:
        load_name(C, o->a->name);
        return;
    case OP_PARAM: {
        int i = (int)o->ival;
        int off = 16 + i * 16;
        e8(C, 0x48); e8(C, 0x8b); e8(C, 0x85); e32(C, (uint32_t)off);
        e8(C, 0x48); e8(C, 0x8b); e8(C, 0x95); e32(C, (uint32_t)(off + 8));
        return;
    }
    case OP_LOAD8:
        emit_ref_off(C, o->a);
        emit_os_touch(C);
        emit_mem_addr(C);
        e8(C, 0x48); e8(C, 0x0f); e8(C, 0xb6); e8(C, 0x00);
        e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
        return;
    case OP_PEEK32:
        emit_eval(C, o->a);
        unbox_rax(C);
        emit_os_touch(C);
        emit_mem_addr(C);
        e8(C, 0x8b); e8(C, 0x00);
        e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
        return;
    case OP_PEEK64:
        if (emit_gpu_eval(C, o, 1, emit_eval)) return;
        die("peek64 emit failed");
        return;
    case OP_LEN:
        emit_eval(C, o->a);
        call_rt(C, C->rt_len);
        return;
    case OP_LOGIC: {
        emit_eval(C, o->a);
        call_rt(C, C->rt_truth);
        e8(C, 0x48); e8(C, 0x85); e8(C, 0xc0);
        if (strcmp(o->op, "&&") == 0) {
            e8(C, 0x0f); e8(C, 0x84); size_t jz = here(C); e32(C, 0);
            emit_eval(C, o->b);
            call_rt(C, C->rt_truth);
            e8(C, 0xe9); size_t done = here(C); e32(C, 0);
            patch32(C, jz, (uint32_t)(here(C) - (jz + 4)));
            e8(C, 0x48); e8(C, 0x31); e8(C, 0xc0);
            e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
            patch32(C, done, (uint32_t)(here(C) - (done + 4)));
        } else {
            e8(C, 0x0f); e8(C, 0x85); size_t jnz = here(C); e32(C, 0);
            emit_eval(C, o->b);
            call_rt(C, C->rt_truth);
            e8(C, 0xe9); size_t done = here(C); e32(C, 0);
            patch32(C, jnz, (uint32_t)(here(C) - (jnz + 4)));
            e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc0); e32(C, 1);
            e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
            patch32(C, done, (uint32_t)(here(C) - (done + 4)));
        }
        return;
    }
    case OP_ALU:
    case OP_CMP: {
        emit_eval(C, o->a);
        push_val(C);
        emit_eval(C, o->b);
        e8(C, 0x49); e8(C, 0x89); e8(C, 0xc0); /* r8 = right payload */
        e8(C, 0x49); e8(C, 0x89); e8(C, 0xd1); /* r9 = right tag */
        e8(C, 0x58);
        e8(C, 0x5a);
        e8(C, 0x49); e8(C, 0xc7); e8(C, 0xc2); e32(C, (uint32_t)(o->kind == OP_ALU ? alu_code(o->op) : cmp_code(o->op)));
        call_rt(C, o->kind == OP_ALU ? C->rt_alu : C->rt_cmp);
        return;
    }
    case OP_INDEX: {
        emit_eval(C, o->a);
        push_val(C);
        emit_eval(C, o->b);
        e8(C, 0x49); e8(C, 0x89); e8(C, 0xc0);
        e8(C, 0x49); e8(C, 0x89); e8(C, 0xd1);
        e8(C, 0x58);
        e8(C, 0x5a);
        call_rt(C, C->rt_index);
        return;
    }
    case OP_MAKEARR: {
        call_rt(C, C->rt_empty_arr);
        push_val(C);
        for (int i = 0; i < o->nlist; i++) {
            emit_eval(C, o->list[i]);
            e8(C, 0x49); e8(C, 0x89); e8(C, 0xc2);
            e8(C, 0x49); e8(C, 0x89); e8(C, 0xd3);
            e8(C, 0x49); e8(C, 0xc7); e8(C, 0xc0); e32(C, (uint32_t)i);
            e8(C, 0x4d); e8(C, 0x31); e8(C, 0xc9);
            e8(C, 0x48); e8(C, 0x8b); e8(C, 0x04); e8(C, 0x24);
            e8(C, 0x48); e8(C, 0x8b); e8(C, 0x54); e8(C, 0x24); e8(C, 0x08);
            call_rt(C, C->rt_index_set);
        }
        e8(C, 0x58);
        e8(C, 0x5a);
        return;
    }
    case OP_MAKEOBJ: {
        call_rt(C, C->rt_empty_obj);
        push_val(C);
        for (int i = 0; i < o->nlist; i++) {
            Op key = {0};
            key.kind = OP_LIT;
            key.ty = TY_STR;
            key.str = o->keys[i];
            key.ival = (int64_t)strlen(o->keys[i]);
            emit_eval(C, &key);
            e8(C, 0x49); e8(C, 0x89); e8(C, 0xc0);
            e8(C, 0x49); e8(C, 0x89); e8(C, 0xd1);
            e8(C, 0x41); e8(C, 0x50);
            e8(C, 0x41); e8(C, 0x51);
            emit_eval(C, o->list[i]);
            e8(C, 0x49); e8(C, 0x89); e8(C, 0xc2);
            e8(C, 0x49); e8(C, 0x89); e8(C, 0xd3);
            e8(C, 0x41); e8(C, 0x59);
            e8(C, 0x41); e8(C, 0x58);
            e8(C, 0x48); e8(C, 0x8b); e8(C, 0x04); e8(C, 0x24);
            e8(C, 0x48); e8(C, 0x8b); e8(C, 0x54); e8(C, 0x24); e8(C, 0x08);
            call_rt(C, C->rt_index_set);
        }
        e8(C, 0x58);
        e8(C, 0x5a);
        return;
    }
    case OP_EFFECT:
        emit_effect(C, o);
        return;
    case OP_LINK: {
        if (strcmp(o->name, "getchar") == 0) {
            if (o->nargs != 0) die("getchar needs 0 args");
            e8(C, 0x48); e8(C, 0x83); e8(C, 0xec); e8(C, 0x08);
            e8(C, 0x48); e8(C, 0x89); e8(C, 0xe6);
            e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc2); e32(C, 1);
            e8(C, 0x48); e8(C, 0x31); e8(C, 0xff);
            e8(C, 0x48); e8(C, 0x31); e8(C, 0xc0);
            e8(C, 0x0f); e8(C, 0x05);
            e8(C, 0x48); e8(C, 0x83); e8(C, 0xf8); e8(C, 0x01);
            e8(C, 0x0f); e8(C, 0x85); size_t eof = here(C); e32(C, 0);
            e8(C, 0x48); e8(C, 0x0f); e8(C, 0xb6); e8(C, 0x04); e8(C, 0x24);
            e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
            e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x08);
            e8(C, 0xe9); size_t gdone = here(C); e32(C, 0);
            patch32(C, eof, (uint32_t)(here(C) - (eof + 4)));
            e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc0); e32(C, 0xffffffffu);
            e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
            e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x08);
            patch32(C, gdone, (uint32_t)(here(C) - (gdone + 4)));
            return;
        }
        if (strcmp(o->name, "putchar") == 0) {
            if (o->nargs != 1) die("putchar needs 1 arg");
            emit_eval(C, o->args[0]);
            unbox_rax(C);
            e8(C, 0x50);
            e8(C, 0x48); e8(C, 0x89); e8(C, 0xe6);
            e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc2); e32(C, 1);
            e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc7); e32(C, 1);
            e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc0); e32(C, 1);
            e8(C, 0x0f); e8(C, 0x05);
            e8(C, 0x58);
            e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
            return;
        }
        if (strcmp(o->name, "argc") == 0) {
            e8(C, 0x48); e8(C, 0xb8); e64(C, WAVE_MEM_BASE + 0xF0000ull);
            e8(C, 0x48); e8(C, 0x0f); e8(C, 0xb6); e8(C, 0x00);
            e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
            return;
        }
        if (strcmp(o->name, "arglen") == 0 || strcmp(o->name, "argbyte") == 0) {
            emit_eval(C, o->args[0]);
            unbox_rax(C);
            push_rax(C);
            if (o->name[3] == 'b') {
                emit_eval(C, o->args[1]);
                unbox_rax(C);
                push_rax(C);
            }
            e8(C, 0xe8);
            ctx_need_calls(C);
            C->calls[C->ncalls].at = here(C);
            strcpy(C->calls[C->ncalls].name, o->name[3] == 'b' ? ".argbyte" : ".arglen");
            C->ncalls++;
            e32(C, 0);
            e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, o->name[3] == 'b' ? 16 : 8);
            e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
            return;
        }
        for (int i = o->nargs - 1; i >= 0; i--) {
            emit_eval(C, o->args[i]);
            push_val(C);
        }
        e8(C, 0xe8);
        ctx_need_calls(C);
        C->calls[C->ncalls].at = here(C);
        strncpy(C->calls[C->ncalls].name, o->name, WAVE_MAX_NAME - 1);
        C->ncalls++;
        e32(C, 0);
        if (o->nargs) {
            e8(C, 0x48); e8(C, 0x81); e8(C, 0xc4); e32(C, (uint32_t)(o->nargs * 16));
        }
        return;
    }
    case OP_REF:
        if (o->ival == 1 && o->ref == REF_BUF) {
            int64_t off = C->buf_bump;
            C->buf_bump += o->bufsize;
            if (C->buf_bump > C->buf_end) die("static bufs overlap the global table");
            mov_rax_imm(C, off);
            e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
            return;
        }
        emit_ref_off(C, o);
        return;
    default:
        die("cannot eval op %d", o->kind);
    }
}

static void emit_syscall3(Ctx *C, int nr) {
    mov_rax_imm(C, nr);
    e8(C, 0x0f); e8(C, 0x05);
}

static void emit_write_rsi_rdx(Ctx *C) {
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc7); e32(C, 1); /* mov rdi, 1 */
    emit_syscall3(C, 1);
}

static void emit_effect(Ctx *C, Op *o) {
    if (emit_gpu_effect(C, o, 1, emit_eval)) return;
    if (emit_fate_effect(C, o, 1, emit_eval)) return;
    if (emit_tile_effect(C, o, 1, emit_eval)) return;
    if (emit_lang_effect(C, o, 1, emit_eval)) return;
    if (strcmp(o->sys, "outstr") == 0) {
        Op lit = {0};
        lit.kind = OP_LIT;
        lit.str = o->str;
        lit.ival = o->ival;
        lit.ty = TY_STR;
        strcpy(lit.name, "raw");
        emit_eval(C, &lit);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc6); /* mov rsi, rax */
        e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc2); e32(C, (uint32_t)o->ival); /* mov rdx, len */
        emit_write_rsi_rdx(C);
        return;
    }
    if (strcmp(o->sys, "emit") == 0) {
        emit_eval(C, o->a);
        e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_STR);
        e8(C, 0x0f); e8(C, 0x85); size_t bad = here(C); e32(C, 0);
        e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE);
        e8(C, 0x48); e8(C, 0x01); e8(C, 0xd8);
        e8(C, 0x48); e8(C, 0x8b); e8(C, 0x10);
        e8(C, 0x48); e8(C, 0x8d); e8(C, 0x70); e8(C, 0x08);
        emit_write_rsi_rdx(C);
        e8(C, 0xe9); size_t ok = here(C); e32(C, 0);
        patch32(C, bad, (uint32_t)(here(C) - (bad + 4)));
        e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc7); e32(C, 1);
        e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc0); e32(C, 60);
        e8(C, 0x0f); e8(C, 0x05);
        patch32(C, ok, (uint32_t)(here(C) - (ok + 4)));
        return;
    }
    if (strcmp(o->sys, "outnum") == 0) {
        emit_eval(C, o->a);
        call_rt(C, C->rt_out);
        /* newline */
        e8(C, 0x6a); e8(C, 0x0a);             /* push 10 */
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xe6); /* mov rsi, rsp */
        e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc2); e32(C, 1);
        emit_write_rsi_rdx(C);
        e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x08); /* add rsp, 8 */
        return;
    }
    if (strcmp(o->sys, "byte") == 0) {
        emit_eval(C, o->a);
        unbox_rax(C);
        e8(C, 0x50);                           /* push rax */
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xe6); /* mov rsi, rsp */
        e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc2); e32(C, 1);
        emit_write_rsi_rdx(C);
        e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x08);
        return;
    }
    if (strcmp(o->sys, "exit") == 0) {
        if (o->nargs < 1) die("syscall.exit needs 1 arg");
        emit_eval(C, o->args[0]);
        unbox_rax(C);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc7);
        emit_syscall3(C, 60);
        return;
    }
    if (strcmp(o->sys, "write") == 0 || strcmp(o->sys, "read") == 0) {
        if (o->nargs < 3) die("syscall.%s needs 3 args", o->sys);
        emit_eval(C, o->args[0]); unbox_rax(C); push_rax(C);
        emit_eval(C, o->args[1]);
        e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_STR);
        e8(C, 0x0f); e8(C, 0x85); size_t notstr = here(C); e32(C, 0);
        e8(C, 0x48); e8(C, 0x83); e8(C, 0xc0); e8(C, 0x08); /* string bytes follow the length */
        e8(C, 0xe9); size_t bufdone = here(C); e32(C, 0);
        patch32(C, notstr, (uint32_t)(here(C) - (notstr + 4)));
        unbox_rax(C);
        patch32(C, bufdone, (uint32_t)(here(C) - (bufdone + 4)));
        push_rax(C);
        emit_eval(C, o->args[2]); unbox_rax(C);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc2); /* mov rdx, rax count */
        e8(C, 0x5e);                           /* pop rsi offset */
        e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE);
        e8(C, 0x48); e8(C, 0x01); e8(C, 0xde); /* add rsi, rbx */
        e8(C, 0x5f);                           /* pop rdi fd */
        emit_syscall3(C, strcmp(o->sys, "write") == 0 ? 1 : 0);
        e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
        return;
    }
    if (strcmp(o->sys, "open") == 0) {
        if (o->nargs < 3) die("syscall.open needs 3 args");
        if (o->args[0] && o->args[0]->kind == OP_LIT && o->args[0]->str) {
            emit_eval(C, o->args[0]);
        } else {
            emit_eval(C, o->args[0]);
            e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_STR);
            e8(C, 0x0f); e8(C, 0x85); size_t notstr = here(C); e32(C, 0);
            e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE);
            e8(C, 0x48); e8(C, 0x01); e8(C, 0xd8);
            e8(C, 0x48); e8(C, 0x83); e8(C, 0xc0); e8(C, 0x08);
            e8(C, 0xe9); size_t pathdone = here(C); e32(C, 0);
            patch32(C, notstr, (uint32_t)(here(C) - (notstr + 4)));
            unbox_rax(C);
            e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE);
            e8(C, 0x48); e8(C, 0x01); e8(C, 0xd8);
            patch32(C, pathdone, (uint32_t)(here(C) - (pathdone + 4)));
        }
        push_rax(C);
        emit_eval(C, o->args[1]); unbox_rax(C); push_rax(C);
        emit_eval(C, o->args[2]); unbox_rax(C);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc2);
        e8(C, 0x5e);
        e8(C, 0x5f);
        emit_syscall3(C, 2);
        e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
        return;
    }
    if (strcmp(o->sys, "lseek") == 0) {
        if (o->nargs < 3) die("syscall.lseek needs 3 args");
        emit_eval(C, o->args[0]); unbox_rax(C);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc7);
        emit_eval(C, o->args[1]); unbox_rax(C);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc6);
        emit_eval(C, o->args[2]); unbox_rax(C);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc2);
        emit_syscall3(C, 8);
        e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
        return;
    }
    if (strcmp(o->sys, "close") == 0) {
        emit_eval(C, o->args[0]);
        unbox_rax(C);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc7);
        emit_syscall3(C, 3);
        e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
        return;
    }
    if (strcmp(o->sys, "mkdir") == 0) {
        if (o->nargs < 1) die("syscall.mkdir needs a path");
        emit_path_rdi(C, o->args[0]);
        if (o->nargs > 1) {
            emit_eval(C, o->args[1]);
            unbox_rax(C);
            e8(C, 0x48); e8(C, 0x89); e8(C, 0xc6);
        } else {
            e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc6); e32(C, 0755);
        }
        emit_syscall3(C, 83);
        e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
        return;
    }
    if (strcmp(o->sys, "rmdir") == 0 || strcmp(o->sys, "unlink") == 0 || strcmp(o->sys, "chdir") == 0) {
        if (o->nargs < 1) die("syscall.%s needs a path", o->sys);
        emit_path_rdi(C, o->args[0]);
        emit_syscall3(C, strcmp(o->sys, "rmdir") == 0 ? 84 : strcmp(o->sys, "unlink") == 0 ? 87 : 80);
        e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
        return;
    }
    if (strcmp(o->sys, "rename") == 0) {
        if (o->nargs < 2) die("syscall.rename needs 2 paths");
        emit_path_rdi(C, o->args[0]);
        e8(C, 0x57);
        emit_path_rdi(C, o->args[1]);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc6);
        e8(C, 0x5f);
        emit_syscall3(C, 82);
        e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
        return;
    }
    if (strcmp(o->sys, "getcwd") == 0) {
        if (o->nargs < 2) die("syscall.getcwd needs addr and len");
        emit_eval(C, o->args[0]); unbox_rax(C); emit_mem_addr(C);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc7);
        emit_eval(C, o->args[1]); unbox_rax(C);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc6);
        emit_syscall3(C, 79);
        e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
        return;
    }
    if (strcmp(o->sys, "getdents") == 0) {
        if (o->nargs < 3) die("syscall.getdents needs 3 args");
        emit_eval(C, o->args[0]); unbox_rax(C);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc7);
        emit_eval(C, o->args[1]); unbox_rax(C); emit_mem_addr(C);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc6);
        emit_eval(C, o->args[2]); unbox_rax(C);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc2);
        emit_syscall3(C, 217);
        e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
        return;
    }
    if (strcmp(o->sys, "stat") == 0) {
        if (o->nargs < 2) die("syscall.stat needs path and addr");
        emit_path_rdi(C, o->args[0]);
        emit_eval(C, o->args[1]); unbox_rax(C); emit_mem_addr(C);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc6);
        emit_syscall3(C, 4);
        e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
        return;
    }
    if (strcmp(o->sys, "getpid") == 0) {
        emit_syscall3(C, 39);
        e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
        return;
    }
    if (strcmp(o->sys, "fork") == 0) {
        emit_syscall3(C, 57);
        e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
        return;
    }
    if (strcmp(o->sys, "wait") == 0) {
        if (o->nargs < 1) die("syscall.wait needs a pid");
        emit_eval(C, o->args[0]);
        unbox_rax(C);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc7);
        e8(C, 0x48); e8(C, 0x83); e8(C, 0xec); e8(C, 0x10);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xe6);
        e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
        e8(C, 0x4d); e8(C, 0x31); e8(C, 0xd2);
        e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc0); e32(C, 61);
        e8(C, 0x0f); e8(C, 0x05);
        e8(C, 0x48); e8(C, 0x83); e8(C, 0xf8); e8(C, 0x00);
        e8(C, 0x0f); e8(C, 0x8c); size_t wfail = here(C); e32(C, 0);
        e8(C, 0x8b); e8(C, 0x04); e8(C, 0x24);
        e8(C, 0x48); e8(C, 0xc1); e8(C, 0xe8); e8(C, 0x08);
        e8(C, 0x48); e8(C, 0x25); e32(C, 255);
        e8(C, 0xe9); size_t wdone = here(C); e32(C, 0);
        patch32(C, wfail, (uint32_t)(here(C) - (wfail + 4)));
        e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc0); e32(C, 0xffffffffu);
        patch32(C, wdone, (uint32_t)(here(C) - (wdone + 4)));
        e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x10);
        e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
        return;
    }
    if (strcmp(o->sys, "exec") == 0) {
        emit_execve(C, o, 1);
        return;
    }
    if (strcmp(o->sys, "exec2") == 0) {
        emit_execve(C, o, 2);
        return;
    }
    if (strcmp(o->sys, "exec4") == 0) {
        emit_execve(C, o, 4);
        return;
    }
    if (strcmp(o->sys, "gc") == 0) {
        emit_syscall3(C, 90);
        e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
        return;
    }
    if (strcmp(o->sys, "setuser") == 0) {
        if (o->nargs < 1) die("syscall.setuser needs a uid");
        emit_eval(C, o->args[0]); unbox_rax(C);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc7);
        emit_syscall3(C, 91);
        e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
        return;
    }
    if (strcmp(o->sys, "preserve") == 0) {
        if (o->nargs < 2) die("syscall.preserve needs path and flag");
        emit_path_rdi(C, o->args[0]);
        e8(C, 0x57);
        emit_eval(C, o->args[1]); unbox_rax(C);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc6);
        e8(C, 0x5f);
        emit_syscall3(C, 92);
        e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
        return;
    }
    if (strcmp(o->sys, "net") == 0 || strcmp(o->sys, "usb") == 0 || strcmp(o->sys, "disk") == 0) {
        int nr = o->sys[0] == 'n' ? 93 : (o->sys[0] == 'u' ? 95 : 96);
        if (o->nargs < 2) die("syscall.%s needs 2 args", o->sys);
        emit_eval(C, o->args[0]); unbox_rax(C);
        e8(C, 0x50);
        emit_eval(C, o->args[1]); unbox_rax(C);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc6);
        e8(C, 0x5f);
        emit_syscall3(C, nr);
        e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
        return;
    }
    if (strcmp(o->sys, "audio") == 0) {
        if (o->nargs < 1) die("syscall.audio needs 1 arg");
        emit_eval(C, o->args[0]); unbox_rax(C);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc7);
        emit_syscall3(C, 94);
        e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
        return;
    }
    if (strcmp(o->sys, "hw") == 0) {
        if (o->nargs < 3) die("syscall.hw needs 3 args");
        emit_eval(C, o->args[0]); unbox_rax(C);
        e8(C, 0x50);
        emit_eval(C, o->args[1]); unbox_rax(C);
        e8(C, 0x50);
        emit_eval(C, o->args[2]); unbox_rax(C);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc2);
        e8(C, 0x5e);
        e8(C, 0x5f);
        emit_syscall3(C, 97);
        e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
        return;
    }
    die("unknown effect %s", o->sys);
}

static void emit_prologue(Ctx *C) {
    e8(C, 0x55);                               /* push rbp */
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xe5);     /* mov rbp, rsp */
    if (C->img->dense) {
        e8(C, 0x41); e8(C, 0x54); /* push r12 */
        e8(C, 0x41); e8(C, 0x55);
        e8(C, 0x41); e8(C, 0x56);
        e8(C, 0x41); e8(C, 0x57);
        e8(C, 0x4d); e8(C, 0x31); e8(C, 0xe4); /* xor r12,r12 */
        e8(C, 0x4d); e8(C, 0x31); e8(C, 0xed);
        e8(C, 0x4d); e8(C, 0x31); e8(C, 0xf6);
        e8(C, 0x4d); e8(C, 0x31); e8(C, 0xff);
    }
    int slots = stack_slots(C);
    if (slots > 0) {
        e8(C, 0x48); e8(C, 0x81); e8(C, 0xec); e32(C, (uint32_t)(slots * 16));
    }
}

static void emit_epilogue(Ctx *C) {
    if (C->img->dense) {
        e8(C, 0x4c); e8(C, 0x8b); e8(C, 0x65); e8(C, 0xf8); /* mov r12, [rbp-8] */
        e8(C, 0x4c); e8(C, 0x8b); e8(C, 0x6d); e8(C, 0xf0); /* mov r13, [rbp-16] */
        e8(C, 0x4c); e8(C, 0x8b); e8(C, 0x75); e8(C, 0xe8); /* mov r14, [rbp-24] */
        e8(C, 0x4c); e8(C, 0x8b); e8(C, 0x7d); e8(C, 0xe0); /* mov r15, [rbp-32] */
    }
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xec); /* mov rsp, rbp */
    e8(C, 0x5d);                           /* pop rbp */
    e8(C, 0xc3);
}

static void emit_node(Ctx *C, Op *o) {
    if (!o) return;
    switch (o->kind) {
    case OP_SEQ:
        for (int i = 0; i < o->nlist; i++) emit_node(C, o->list[i]);
        return;
    case OP_STORE: {
        emit_eval(C, o->b);
        store_name(C, o->a->name);
        return;
    }
    case OP_INDEX_SET: {
        emit_eval(C, o->a);
        push_val(C);
        emit_eval(C, o->b);
        push_val(C);
        emit_eval(C, o->c);
        e8(C, 0x49); e8(C, 0x89); e8(C, 0xc2);
        e8(C, 0x49); e8(C, 0x89); e8(C, 0xd3);
        e8(C, 0x58);
        e8(C, 0x5a);
        e8(C, 0x49); e8(C, 0x89); e8(C, 0xc0);
        e8(C, 0x49); e8(C, 0x89); e8(C, 0xd1);
        e8(C, 0x58);
        e8(C, 0x5a);
        call_rt(C, C->rt_index_set);
        return;
    }
    case OP_POKE64:
        emit_gpu_node(C, o, 1, emit_eval);
        return;
    case OP_POKE32:
        emit_eval(C, o->b);
        unbox_rax(C);
        push_rax(C);
        emit_eval(C, o->a);
        unbox_rax(C);
        emit_mem_addr(C);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc3);
        e8(C, 0x58);
        e8(C, 0x89); e8(C, 0x03);
        return;
    case OP_STORE8: {
        emit_eval(C, o->b);
        unbox_rax(C);
        push_rax(C);
        emit_ref_off(C, o->a);
        emit_mem_addr(C);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc3); /* mov rbx, rax addr */
        e8(C, 0x58);                           /* pop rax value */
        e8(C, 0x88); e8(C, 0x03);             /* mov [rbx], al */
        return;
    }
    case OP_EFFECT:
        emit_effect(C, o);
        return;
    case OP_LINK:
        emit_eval(C, o);
        return;
    case OP_LOAD8:
        emit_eval(C, o);
        return;
    case OP_LEAVE:
        if (o->leave == LV_RET) {
            emit_eval(C, o->a);
            e8(C, 0xe9);
            ctx_need_ret(C);
            C->ret_fix[C->nret++] = here(C);
            e32(C, 0);
        } else {
            if (C->loop_depth <= 0) die("break outside loop");
            e8(C, 0xe9);
            int d = C->loop_depth - 1;
            ctx_loop_break(C, d);
            C->loop_fix[d][C->nloop_fix[d]++] = here(C);
            e32(C, 0);
        }
        return;
    case OP_FRAME:
        if (o->frame == FR_DECIDE) {
            emit_eval(C, o->a);
            call_rt(C, C->rt_truth);
            e8(C, 0x48); e8(C, 0x85); e8(C, 0xc0); /* test rax, rax */
            e8(C, 0x0f); e8(C, 0x84);             /* jz else/end */
            size_t jz = here(C);
            e32(C, 0);
            emit_node(C, o->b);
            if (o->c) {
                e8(C, 0xe9);
                size_t jmp = here(C);
                e32(C, 0);
                patch32(C, jz, (uint32_t)(here(C) - (jz + 4)));
                emit_node(C, o->c);
                patch32(C, jmp, (uint32_t)(here(C) - (jmp + 4)));
            } else {
                patch32(C, jz, (uint32_t)(here(C) - (jz + 4)));
            }
            return;
        }
        if (o->frame == FR_LOOP) {
            ctx_loop_enter(C);
            int d = C->loop_depth++;
            size_t start = here(C);
            if (C->img->fate) {
                int leaf = !op_has_loop(o->a);
                if (leaf) {
                    emit_fate_choose(C);
                    e8(C, 0x48); e8(C, 0x85); e8(C, 0xc0);
                    e8(C, 0x0f); e8(C, 0x84); size_t jz = here(C); e32(C, 0);
                    while (here(C) % 16) e8(C, 0x90);
                    emit_fate_measure_begin(C);
                    emit_node(C, o->a);
                    emit_fate_measure_end(C);
                    e8(C, 0xe9); size_t back = here(C); e32(C, 0);
                    patch32(C, jz, (uint32_t)(here(C) - (jz + 4)));
                    emit_fate_measure_begin(C);
                    emit_node(C, o->a);
                    emit_fate_measure_end(C);
                    patch32(C, back, (uint32_t)(start - (back + 4)));
                    e8(C, 0xe9);
                    e32(C, (uint32_t)(start - (here(C) + 4)));
                } else {
                    emit_fate_measure_begin(C);
                    emit_node(C, o->a);
                    emit_fate_measure_end(C);
                    e8(C, 0xe9);
                    e32(C, (uint32_t)(start - (here(C) + 4)));
                }
            } else {
                if (C->img->dense) {
                    while (here(C) % 16) e8(C, 0x90);
                }
                emit_node(C, o->a);
                e8(C, 0xe9);
                e32(C, (uint32_t)(start - (here(C) + 4)));
            }
            size_t end = here(C);
            for (int i = 0; i < C->nloop_fix[d]; i++) {
                size_t at = C->loop_fix[d][i];
                patch32(C, at, (uint32_t)(end - (at + 4)));
            }
            C->loop_depth--;
            return;
        }
        if (o->frame == FR_FATE) {
            emit_node(C, o->a);
            return;
        }
        die("unexpected frame in node");
        return;
    default:
        /* expression statement */
        emit_eval(C, o);
        return;
    }
}

static void emit_out_i64(Ctx *C) {
    /* rax = value; prints decimal without newline */
    C->out_i64_off = here(C);
    e8(C, 0x55);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xe5);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xec); e8(C, 0x40); /* sub rsp, 64 */
    e8(C, 0x48); e8(C, 0x85); e8(C, 0xc0);             /* test rax,rax */
    e8(C, 0x0f); e8(C, 0x89); size_t jns = here(C); e32(C, 0);
    /* negative */
    e8(C, 0x50);
    e8(C, 0x6a); e8(C, 0x2d); /* push '-' */
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xe6);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc2); e32(C, 1);
    emit_write_rsi_rdx(C);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x08);
    e8(C, 0x58);
    e8(C, 0x48); e8(C, 0xf7); e8(C, 0xd8); /* neg rax */
    patch32(C, jns, (uint32_t)(here(C) - (jns + 4)));
    /* if zero */
    e8(C, 0x48); e8(C, 0x85); e8(C, 0xc0);
    e8(C, 0x0f); e8(C, 0x85); size_t jnz = here(C); e32(C, 0);
    e8(C, 0x6a); e8(C, 0x30);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xe6);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc2); e32(C, 1);
    emit_write_rsi_rdx(C);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x08);
    e8(C, 0xe9); size_t done = here(C); e32(C, 0);
    patch32(C, jnz, (uint32_t)(here(C) - (jnz + 4)));
    /* convert */
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xe6); /* mov rsi, rsp  temp end */
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc6); e8(C, 0x30); /* add rsi, 48 */
    e8(C, 0x48); e8(C, 0x31); e8(C, 0xc9); /* xor rcx, rcx count */
    size_t loop = here(C);
    e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2); /* xor rdx, rdx */
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc3); e32(C, 10); /* mov rbx, 10 */
    e8(C, 0x48); e8(C, 0xf7); e8(C, 0xf3); /* div rbx */
    e8(C, 0x80); e8(C, 0xc2); e8(C, 0x30); /* add dl, '0' */
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xce); /* dec rsi */
    e8(C, 0x88); e8(C, 0x16);             /* mov [rsi], dl */
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc1); /* inc rcx */
    e8(C, 0x48); e8(C, 0x85); e8(C, 0xc0);
    e8(C, 0x0f); e8(C, 0x85);
    e32(C, (uint32_t)(loop - (here(C) + 4)));
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xca); /* mov rdx, rcx */
    emit_write_rsi_rdx(C);
    patch32(C, done, (uint32_t)(here(C) - (done + 4)));
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xec);
    e8(C, 0x5d);
    e8(C, 0xc3);
}

static void emit_pack_argv(Ctx *C) {
    /* Pack argc/argv into linear memory at 0xF0000. */
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x04); e8(C, 0x24);             /* mov rax, [rsp] */
    e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE + 0xF0000ull); /* mov rbx, base */
    e8(C, 0x88); e8(C, 0x03);                                     /* mov [rbx], al */
    e8(C, 0x48); e8(C, 0x8d); e8(C, 0x74); e8(C, 0x24); e8(C, 0x08); /* lea rsi, [rsp+8] */
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xdf);                         /* mov rdi, rbx */
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc7); e8(C, 0x08);             /* add rdi, 8 */
    e8(C, 0x48); e8(C, 0x31); e8(C, 0xc9);                         /* xor rcx, rcx */
    size_t loop = here(C);
    e8(C, 0x48); e8(C, 0x39); e8(C, 0xc1);                         /* cmp rcx, rax */
    e8(C, 0x0f); e8(C, 0x8d); size_t done = here(C); e32(C, 0);   /* jge done */
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x14); e8(C, 0xce);             /* mov rdx, [rsi+rcx*8] */
    e8(C, 0x49); e8(C, 0x89); e8(C, 0xf8);                         /* mov r8, rdi */
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc7); e8(C, 0x02);             /* add rdi, 2 */
    e8(C, 0x4d); e8(C, 0x31); e8(C, 0xc9);                         /* xor r9, r9 */
    size_t copy = here(C);
    e8(C, 0x44); e8(C, 0x8a); e8(C, 0x12);                         /* mov r10b, [rdx] */
    e8(C, 0x44); e8(C, 0x88); e8(C, 0x17);                         /* mov [rdi], r10b */
    e8(C, 0x45); e8(C, 0x84); e8(C, 0xd2);                         /* test r10b, r10b */
    e8(C, 0x0f); e8(C, 0x84); size_t endstr = here(C); e32(C, 0); /* jz endstr */
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc2);                         /* inc rdx */
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc7);                         /* inc rdi */
    e8(C, 0x49); e8(C, 0xff); e8(C, 0xc1);                         /* inc r9 */
    e8(C, 0x49); e8(C, 0x81); e8(C, 0xf9); e32(C, 255);            /* cmp r9, 255 */
    e8(C, 0x0f); e8(C, 0x8c); e32(C, (uint32_t)(copy - (here(C) + 4)));
    patch32(C, endstr, (uint32_t)(here(C) - (endstr + 4)));
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc7);                         /* inc rdi skip NUL */
    e8(C, 0x66); e8(C, 0x45); e8(C, 0x89); e8(C, 0x08);             /* mov [r8], r9w */
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc1);                         /* inc rcx */
    e8(C, 0xe9); e32(C, (uint32_t)(loop - (here(C) + 4)));
    patch32(C, done, (uint32_t)(here(C) - (done + 4)));
}

static void emit_arg_walk_setup(Ctx *C) {
    /* returns with rsi = packed cursor at first arg, rcx = target index in rax already consumed? */
}

static void emit_arglen(Ctx *C) {
    C->out_i64_off = C->out_i64_off; /* keep */
    /* helper offset stored separately */
}

/* We'll store helper offsets on Ctx via unused fields: reuse calls patch names. */
static size_t g_arglen_off, g_argbyte_off;

static void emit_arg_helpers(Ctx *C) {
    g_arglen_off = here(C);
    /* arg index at [rsp+8] */
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x44); e8(C, 0x24); e8(C, 0x08); /* mov rax, [rsp+8] */
    e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE + 0xF0008ull);
    e8(C, 0x48); e8(C, 0x31); e8(C, 0xc9);
    size_t w1 = here(C);
    e8(C, 0x48); e8(C, 0x39); e8(C, 0xc1);
    e8(C, 0x0f); e8(C, 0x8d); size_t d1 = here(C); e32(C, 0);
    e8(C, 0x0f); e8(C, 0xb7); e8(C, 0x13);                         /* movzx edx, word [rbx] */
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc3); e8(C, 0x02);
    e8(C, 0x48); e8(C, 0x01); e8(C, 0xd3);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc3);                         /* skip NUL */
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc1);
    e8(C, 0xe9); e32(C, (uint32_t)(w1 - (here(C) + 4)));
    patch32(C, d1, (uint32_t)(here(C) - (d1 + 4)));
    e8(C, 0x0f); e8(C, 0xb7); e8(C, 0x03);                         /* movzx eax, word [rbx] */
    e8(C, 0xc3);

    g_argbyte_off = here(C);
    /* i at [rsp+16], j at [rsp+8] */
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x44); e8(C, 0x24); e8(C, 0x10);
    e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE + 0xF0008ull);
    e8(C, 0x48); e8(C, 0x31); e8(C, 0xc9);
    size_t w2 = here(C);
    e8(C, 0x48); e8(C, 0x39); e8(C, 0xc1);
    e8(C, 0x0f); e8(C, 0x8d); size_t d2 = here(C); e32(C, 0);
    e8(C, 0x0f); e8(C, 0xb7); e8(C, 0x13);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc3); e8(C, 0x02);
    e8(C, 0x48); e8(C, 0x01); e8(C, 0xd3);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc3);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc1);
    e8(C, 0xe9); e32(C, (uint32_t)(w2 - (here(C) + 4)));
    patch32(C, d2, (uint32_t)(here(C) - (d2 + 4)));
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x4c); e8(C, 0x24); e8(C, 0x08); /* mov rcx, j */
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc3); e8(C, 0x02);
    e8(C, 0x48); e8(C, 0x01); e8(C, 0xcb);                         /* add rbx, j */
    e8(C, 0x48); e8(C, 0x0f); e8(C, 0xb6); e8(C, 0x03);             /* movzx rax, byte [rbx] */
    e8(C, 0xc3);
}

static int64_t scan_bufs(Op *o) {
    if (!o) return 0;
    int64_t n = 0;
    if (o->kind == OP_REF && o->ref == REF_BUF && o->ival == 1) n += o->bufsize;
    n += scan_bufs(o->a) + scan_bufs(o->b) + scan_bufs(o->c);
    for (int i = 0; i < o->nlist; i++) n += scan_bufs(o->list[i]);
    for (int i = 0; i < o->nargs; i++) n += scan_bufs(o->args[i]);
    return n;
}

void derive_x86_64(Op *root, Field field, Image *img) {
    memset(img, 0, sizeof(*img));
    img->field = field;
    img->dense = field.i > FATE_DENSE_I;
    img->fate = 1;

    Ctx C;
    memset(&C, 0, sizeof(C));
    C.img = img;
    C.buf_bump = WAVE_OS_RESERVE + scan_bufs(root);
    if (C.buf_bump > (int64_t)WAVE_MEM_SIZE) die("linear memory overflow");
    C.buf_end = C.buf_bump;
    g_nspool = 0;
    g_spool_base = (uint64_t)((C.buf_bump + 7) & ~7);
    if (g_spool_base < WAVE_OS_RESERVE) g_spool_base = WAVE_OS_RESERVE;
    g_spool_cur = g_spool_base;
    scan_strs(root);
    uint64_t spool_bytes = g_spool_cur - g_spool_base;
    size_t spool_ro_off = C.str_cursor;
    if (spool_bytes > 0) {
        uint8_t zeros[8] = {0};
        for (int i = 0; i < g_nspool; i++) {
            uint64_t len = (uint64_t)g_spool[i].len;
            uint8_t hdr[8];
            for (int b = 0; b < 8; b++) hdr[b] = (uint8_t)(len >> (8 * b));
            add_ro(img, hdr, 8);
            if (len) add_ro(img, g_spool[i].str, len);
            add_ro(img, zeros, 1);
            size_t pad = ((8 + len + 1 + 7) & ~7ull) - (8 + len + 1);
            if (pad) add_ro(img, zeros, pad);
        }
        C.str_cursor += (size_t)spool_bytes;
    }
    layout_globals(&C, root->list[1]->nlocals, 16, (int64_t)g_spool_cur);
    C.buf_bump = WAVE_OS_RESERVE;

    /* _start: pack argv, copy string pool, init heap, then jmp prog */
    emit_pack_argv(&C);
    if (spool_bytes > 0) {
        e8(&C, 0x48); e8(&C, 0xbe); /* mov rsi, imm64 */
        ctx_need_strs(&C);
        C.strs[C.nstrs].at = here(&C);
        C.strs[C.nstrs].str_off = spool_ro_off;
        C.nstrs++;
        e64(&C, 0);
        e8(&C, 0x48); e8(&C, 0xbf); e64(&C, WAVE_MEM_BASE + g_spool_base); /* mov rdi, dst */
        e8(&C, 0x48); e8(&C, 0xb9); e64(&C, spool_bytes);                  /* mov rcx, len */
        e8(&C, 0xfc);                                                      /* cld */
        e8(&C, 0xf3); e8(&C, 0xa4);                                        /* rep movsb */
    }
    emit_heap_init(&C);
    emit_gpu_boot(&C, field);
    emit_fate_boot(&C, field);
    emit_tile_boot(&C, field);
    emit_lang_boot(&C);
    e8(&C, 0xe9);
    size_t jmp_prog = here(&C);
    e32(&C, 0);

    emit_out_i64(&C);
    emit_runtime(&C);
    emit_arg_helpers(&C);

    /* functions: root->list[0] */
    Op *fns = root->list[0];
    Op *mainfr = root->list[1];
    C.prog = mainfr;
    for (int i = 0; i < fns->nlist; i++) {
        Op *fn = fns->list[i];
        ctx_need_fns(&C);
        C.fn_off[C.nfns] = here(&C);
        strncpy(C.fn_name[C.nfns], fn->name, WAVE_MAX_NAME - 1);
        C.nfns++;
        C.frame = fn;
        C.nret = 0;
        emit_prologue(&C);
        emit_node(&C, fn->a);
        size_t epi = here(&C);
        for (int r = 0; r < C.nret; r++) {
            patch32(&C, C.ret_fix[r], (uint32_t)(epi - (C.ret_fix[r] + 4)));
        }
        emit_epilogue(&C);
    }

    size_t prog = here(&C);
    patch32(&C, jmp_prog, (uint32_t)(prog - (jmp_prog + 4)));
    C.frame = mainfr;
    C.nret = 0;
    emit_prologue(&C);
    emit_node(&C, mainfr->a);
    /* implicit exit 0 */
    size_t prog_exit = here(&C);
    for (int r = 0; r < C.nret; r++) {
        patch32(&C, C.ret_fix[r], (uint32_t)(prog_exit - (C.ret_fix[r] + 4)));
    }
    e8(&C, 0x48); e8(&C, 0x31); e8(&C, 0xff);
    mov_rax_imm(&C, 60);
    e8(&C, 0x0f); e8(&C, 0x05);

    /* patch calls */
    for (int i = 0; i < C.ncalls; i++) {
        size_t target = 0;
        int found = 0;
        if (strcmp(C.calls[i].name, ".out_i64") == 0) {
            target = C.out_i64_off;
            found = 1;
        } else if (strcmp(C.calls[i].name, ".arglen") == 0) {
            target = g_arglen_off;
            found = 1;
        } else if (strcmp(C.calls[i].name, ".argbyte") == 0) {
            target = g_argbyte_off;
            found = 1;
        } else {
            for (int f = 0; f < C.nfns; f++) {
                if (strcmp(C.fn_name[f], C.calls[i].name) == 0) {
                    target = C.fn_off[f];
                    found = 1;
                    break;
                }
            }
        }
        if (!found) die("unknown function %s", C.calls[i].name);
        size_t at = C.calls[i].at;
        patch32(&C, at, (uint32_t)(target - (at + 4)));
    }

    /* patch strings: image layout is code then rodata, base CODE_BASE */
    for (int i = 0; i < C.nstrs; i++) {
        uint64_t addr = WAVE_CODE_BASE + img->n + C.strs[i].str_off;
        size_t at = C.strs[i].at;
        for (int b = 0; b < 8; b++) img->code[at + b] = (uint8_t)(addr >> (8 * b));
    }
}
