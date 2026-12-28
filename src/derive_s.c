#include "derive_priv.h"
#include "os.h"

#include <stdlib.h>
#include <string.h>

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
    e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE + 0xD0000ull + (uint64_t)idx * 8);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x03);
}

static void store_global(Ctx *C, int idx) {
    e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE + 0xD0000ull + (uint64_t)idx * 8);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0x03);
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
    int n = C->frame->nlocals;
    if (C->img->dense) n = n > 4 ? n - 4 : 0;
    return n;
}

static int32_t slot_off(Ctx *C, int idx) {
    int slot = C->img->dense ? idx - 4 : idx;
    int base = C->img->dense ? 32 : 0;
    return -(base + (slot + 1) * 8);
}

static void load_local(Ctx *C, int idx) {
    if (C->img->dense && idx < 4) {
        e8(C, 0x4c); e8(C, 0x89); e8(C, (uint8_t)(0xe0 + idx * 8));
        return;
    }
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x85); e32(C, (uint32_t)slot_off(C, idx));
}

static void store_local(Ctx *C, int idx) {
    if (C->img->dense && idx < 4) {
        e8(C, 0x49); e8(C, 0x89); e8(C, (uint8_t)(0xc4 + idx));
        return;
    }
    e8(C, 0x48); e8(C, 0x89); e8(C, 0x85); e32(C, (uint32_t)slot_off(C, idx));
}

static void mov_rax_imm(Ctx *C, int64_t v) { e8(C, 0x48); e8(C, 0xb8); e64(C, (uint64_t)v); }
static void push_rax(Ctx *C) { e8(C, 0x50); }

static void emit_eval(Ctx *C, Op *o);
static void emit_node(Ctx *C, Op *o);
static void emit_effect(Ctx *C, Op *o);
static void emit_path_rdi(Ctx *C, Op *arg);
static void emit_syscall3(Ctx *C, int nr);

static void check_static(Op *o) {
    if (!o) return;
    if (o->kind == OP_LIT && o->ty == TY_FLOAT) die("static version rejects float");
    if (o->kind == OP_MAKEARR || o->kind == OP_MAKEOBJ || o->kind == OP_LEN)
        die("static version rejects dynamic values");
    if (o->kind == OP_PEEK32 || o->kind == OP_POKE32 || o->kind == OP_PEEK64 || o->kind == OP_POKE64) {
        check_static(o->a);
        check_static(o->b);
        return;
    }
    check_static(o->a);
    check_static(o->b);
    check_static(o->c);
    for (int i = 0; i < o->nlist; i++) check_static(o->list[i]);
    for (int i = 0; i < o->nargs; i++) check_static(o->args[i]);
}

static void emit_ref_off(Ctx *C, Op *r) {
    if (r->ref == REF_MEM) {
        emit_eval(C, r->a);
        return;
    }
    if (r->ref == REF_BUF) {
        load_name(C, r->name);
        if (r->a) {
            push_rax(C);
            emit_eval(C, r->a);
            e8(C, 0x48); e8(C, 0x89); e8(C, 0xc3);
            e8(C, 0x58);
            e8(C, 0x48); e8(C, 0x01); e8(C, 0xd8);
        }
        return;
    }
    die("bad ref");
}

static void emit_mem_addr(Ctx *C) {
    e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE);
    e8(C, 0x48); e8(C, 0x01); e8(C, 0xd8);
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
}

static void emit_path_rdi(Ctx *C, Op *arg) {
    if (arg && arg->kind == OP_LIT && arg->str) {
        emit_eval(C, arg);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc7);
        return;
    }
    emit_eval(C, arg);
    emit_mem_addr(C);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xc7);
}

static void emit_raw_str(Ctx *C, const char *s, int64_t n) {
    size_t off = C->str_cursor;
    add_ro(C->img, s, (size_t)n + 1);
    C->str_cursor += (size_t)n + 1;
    e8(C, 0x48); e8(C, 0xbe);
    ctx_need_strs(C);
    C->strs[C->nstrs].at = here(C);
    C->strs[C->nstrs].str_off = off;
    C->nstrs++;
    e64(C, 0);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xf0);
}

static void emit_eval(Ctx *C, Op *o) {
    if (!o) { mov_rax_imm(C, 0); return; }
    switch (o->kind) {
    case OP_LIT:
        if (o->str) {
            if (strcmp(o->name, "raw") != 0) die("static version rejects string values");
            emit_raw_str(C, o->str, o->ival);
            return;
        }
        mov_rax_imm(C, o->ival);
        return;
    case OP_LOAD:
        load_name(C, o->a->name);
        return;
    case OP_PARAM: {
        int i = (int)o->ival;
        int off = 16 + i * 8;
        e8(C, 0x48); e8(C, 0x8b); e8(C, 0x85); e32(C, (uint32_t)off);
        return;
    }
    case OP_LOAD8:
        emit_ref_off(C, o->a);
        emit_os_touch(C);
        emit_mem_addr(C);
        e8(C, 0x48); e8(C, 0x0f); e8(C, 0xb6); e8(C, 0x00);
        return;
    case OP_PEEK32:
        emit_eval(C, o->a);
        emit_os_touch(C);
        emit_mem_addr(C);
        e8(C, 0x8b); e8(C, 0x00);
        return;
    case OP_PEEK64:
        if (emit_gpu_eval(C, o, 0, emit_eval)) return;
        die("peek64 emit failed");
        return;
    case OP_LOGIC: {
        emit_eval(C, o->a);
        e8(C, 0x48); e8(C, 0x85); e8(C, 0xc0);
        if (strcmp(o->op, "&&") == 0) {
            e8(C, 0x0f); e8(C, 0x84); size_t jz = here(C); e32(C, 0);
            emit_eval(C, o->b);
            e8(C, 0x48); e8(C, 0x85); e8(C, 0xc0);
            e8(C, 0x0f); e8(C, 0x95); e8(C, 0xc0); /* setne al */
            e8(C, 0x48); e8(C, 0x0f); e8(C, 0xb6); e8(C, 0xc0);
            e8(C, 0xe9); size_t done = here(C); e32(C, 0);
            patch32(C, jz, (uint32_t)(here(C) - (jz + 4)));
            e8(C, 0x48); e8(C, 0x31); e8(C, 0xc0);
            patch32(C, done, (uint32_t)(here(C) - (done + 4)));
        } else {
            e8(C, 0x0f); e8(C, 0x85); size_t jnz = here(C); e32(C, 0);
            emit_eval(C, o->b);
            e8(C, 0x48); e8(C, 0x85); e8(C, 0xc0);
            e8(C, 0x0f); e8(C, 0x95); e8(C, 0xc0);
            e8(C, 0x48); e8(C, 0x0f); e8(C, 0xb6); e8(C, 0xc0);
            e8(C, 0xe9); size_t done = here(C); e32(C, 0);
            patch32(C, jnz, (uint32_t)(here(C) - (jnz + 4)));
            e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc0); e32(C, 1);
            patch32(C, done, (uint32_t)(here(C) - (done + 4)));
        }
        return;
    }
    case OP_ALU: {
        emit_eval(C, o->a);
        push_rax(C);
        emit_eval(C, o->b);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc3);
        e8(C, 0x58);
        if (o->op[0] == '+') { e8(C, 0x48); e8(C, 0x01); e8(C, 0xd8); }
        else if (o->op[0] == '-') { e8(C, 0x48); e8(C, 0x29); e8(C, 0xd8); }
        else if (o->op[0] == '*') { e8(C, 0x48); e8(C, 0x0f); e8(C, 0xaf); e8(C, 0xc3); }
        else if (strcmp(o->op, "&") == 0) { e8(C, 0x48); e8(C, 0x21); e8(C, 0xd8); } /* and rax, rbx */
        else if (strcmp(o->op, "|") == 0) { e8(C, 0x48); e8(C, 0x09); e8(C, 0xd8); } /* or rax, rbx */
        else if (strcmp(o->op, "^") == 0) { e8(C, 0x48); e8(C, 0x31); e8(C, 0xd8); } /* xor rax, rbx */
        else if (strcmp(o->op, "<<") == 0 || strcmp(o->op, ">>") == 0) {
            /* shift count goes in cl; save/restore rcx so a live rcx is untouched */
            e8(C, 0x51);                                     /* push rcx */
            e8(C, 0x48); e8(C, 0x89); e8(C, 0xd9);            /* mov rcx, rbx */
            if (strcmp(o->op, "<<") == 0) { e8(C, 0x48); e8(C, 0xd3); e8(C, 0xe0); } /* shl rax, cl */
            else { e8(C, 0x48); e8(C, 0xd3); e8(C, 0xe8); }  /* shr rax, cl (logical, as bare.shr) */
            e8(C, 0x59);                                     /* pop rcx */
        }
        else {
            e8(C, 0x48); e8(C, 0x85); e8(C, 0xdb);
            e8(C, 0x0f); e8(C, 0x84); e32(C, (uint32_t)(C->rt_fail - (here(C) + 4)));
            e8(C, 0x48); e8(C, 0x83); e8(C, 0xfb); e8(C, 0xff);
            e8(C, 0x0f); e8(C, 0x85); size_t dok = here(C); e32(C, 0);
            e8(C, 0x48); e8(C, 0xb9); e64(C, 0x8000000000000000ull);
            e8(C, 0x48); e8(C, 0x39); e8(C, 0xc8);
            e8(C, 0x0f); e8(C, 0x84); e32(C, (uint32_t)(C->rt_fail - (here(C) + 4)));
            patch32(C, dok, (uint32_t)(here(C) - (dok + 4)));
            e8(C, 0x48); e8(C, 0x99); e8(C, 0x48); e8(C, 0xf7); e8(C, 0xfb);
            if (o->op[0] != '/') { e8(C, 0x48); e8(C, 0x89); e8(C, 0xd0); }
        }
        return;
    }
    case OP_CMP: {
        emit_eval(C, o->a);
        push_rax(C);
        emit_eval(C, o->b);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc3);
        e8(C, 0x58);
        e8(C, 0x48); e8(C, 0x39); e8(C, 0xd8);
        uint8_t cc = 0x94;
        if (strcmp(o->op, "==") == 0) cc = 0x94;
        else if (strcmp(o->op, "!=") == 0) cc = 0x95;
        else if (strcmp(o->op, "<") == 0) cc = 0x9c;
        else if (strcmp(o->op, ">") == 0) cc = 0x9f;
        else if (strcmp(o->op, "<=") == 0) cc = 0x9e;
        else cc = 0x9d;
        e8(C, 0x0f); e8(C, cc); e8(C, 0xc0);
        e8(C, 0x48); e8(C, 0x0f); e8(C, 0xb6); e8(C, 0xc0);
        return;
    }
    case OP_INDEX: {
        emit_eval(C, o->a);
        push_rax(C);
        emit_eval(C, o->b);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc3);
        e8(C, 0x58);
        e8(C, 0x48); e8(C, 0x01); e8(C, 0xd8);
        emit_mem_addr(C);
        e8(C, 0x48); e8(C, 0x0f); e8(C, 0xb6); e8(C, 0x00);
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
            e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x08);
            e8(C, 0xe9); size_t gdone = here(C); e32(C, 0);
            patch32(C, eof, (uint32_t)(here(C) - (eof + 4)));
            e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc0); e32(C, 0xffffffffu);
            e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x08);
            patch32(C, gdone, (uint32_t)(here(C) - (gdone + 4)));
            return;
        }
        if (strcmp(o->name, "putchar") == 0) {
            if (o->nargs != 1) die("putchar needs 1 arg");
            emit_eval(C, o->args[0]);
            e8(C, 0x50);
            e8(C, 0x48); e8(C, 0x89); e8(C, 0xe6);
            e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc2); e32(C, 1);
            e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc7); e32(C, 1);
            e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc0); e32(C, 1);
            e8(C, 0x0f); e8(C, 0x05);
            e8(C, 0x58);
            return;
        }
        if (strcmp(o->name, "argc") == 0) {
            e8(C, 0x48); e8(C, 0xb8); e64(C, WAVE_MEM_BASE + 0xF0000ull);
            e8(C, 0x48); e8(C, 0x0f); e8(C, 0xb6); e8(C, 0x00);
            return;
        }
        if (strcmp(o->name, "arglen") == 0 || strcmp(o->name, "argbyte") == 0) {
            emit_eval(C, o->args[0]);
            push_rax(C);
            if (o->name[3] == 'b') {
                emit_eval(C, o->args[1]);
                push_rax(C);
            }
            e8(C, 0xe8);
            ctx_need_calls(C);
            C->calls[C->ncalls].at = here(C);
            strcpy(C->calls[C->ncalls].name, o->name[3] == 'b' ? ".argbyte" : ".arglen");
            C->ncalls++;
            e32(C, 0);
            e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, o->name[3] == 'b' ? 16 : 8);
            return;
        }
        for (int i = o->nargs - 1; i >= 0; i--) {
            emit_eval(C, o->args[i]);
            push_rax(C);
        }
        e8(C, 0xe8);
        ctx_need_calls(C);
        C->calls[C->ncalls].at = here(C);
        strncpy(C->calls[C->ncalls].name, o->name, WAVE_MAX_NAME - 1);
        C->ncalls++;
        e32(C, 0);
        if (o->nargs) {
            e8(C, 0x48); e8(C, 0x81); e8(C, 0xc4); e32(C, (uint32_t)(o->nargs * 8));
        }
        return;
    }
    case OP_REF:
        if (o->ival == 1 && o->ref == REF_BUF) {
            int64_t off = C->buf_bump;
            C->buf_bump += o->bufsize;
            if (C->buf_bump > (int64_t)WAVE_MEM_SIZE) die("linear memory overflow");
            mov_rax_imm(C, off);
            return;
        }
        emit_ref_off(C, o);
        return;
    default:
        die("static version cannot eval op %d", o->kind);
    }
}

static void emit_syscall3(Ctx *C, int nr) {
    mov_rax_imm(C, nr);
    e8(C, 0x0f); e8(C, 0x05);
}

static void emit_write_rsi_rdx(Ctx *C) {
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc7); e32(C, 1);
    emit_syscall3(C, 1);
}

static void emit_effect(Ctx *C, Op *o) {
    const int read_cr0 = strcmp(o->sys, "bare.cr0") == 0;
    const int read_cr2 = strcmp(o->sys, "bare.cr2") == 0;
    const int read_cr3 = strcmp(o->sys, "bare.cr3") == 0;
    const int read_cr4 = strcmp(o->sys, "bare.cr4") == 0;
    if (read_cr0 || read_cr2 || read_cr3 || read_cr4) {
        if (!C->native_entry || o->nargs) die("%s requires a static native entry and no arguments", o->sys);
        e8(C, 0x0f); e8(C, 0x20);
        e8(C, read_cr0 ? 0xc0 : read_cr2 ? 0xd0 : read_cr3 ? 0xd8 : 0xe0);
        return;
    }
    const int load_cr0 = strcmp(o->sys, "bare.load_cr0") == 0;
    const int load_cr3 = strcmp(o->sys, "bare.load_cr3") == 0;
    const int load_cr4 = strcmp(o->sys, "bare.load_cr4") == 0;
    const int invlpg = strcmp(o->sys, "bare.invlpg") == 0;
    const int load_idt = strcmp(o->sys, "bare.load_idt") == 0;
    const int load_gdt = strcmp(o->sys, "bare.load_gdt") == 0;
    const int load_tr = strcmp(o->sys, "bare.load_tr") == 0;
    if (load_cr0 || load_cr3 || load_cr4 || invlpg || load_idt || load_gdt || load_tr) {
        if (!C->native_entry || o->nargs != 1)
            die("%s requires a static native entry and one argument", o->sys);
        emit_eval(C, o->args[0]);
        e8(C, 0x0f);
        if (load_cr0 || load_cr3 || load_cr4) {
            e8(C, 0x22); e8(C, load_cr0 ? 0xc0 : load_cr3 ? 0xd8 : 0xe0);
        } else if (load_tr) {
            e8(C, 0x00); e8(C, 0xd8);
        } else {
            e8(C, 0x01); e8(C, invlpg ? 0x38 : load_gdt ? 0x10 : 0x18);
        }
        return;
    }
    const int enable_irqs = strcmp(o->sys, "bare.sti") == 0;
    const int disable_irqs = strcmp(o->sys, "bare.cli") == 0;
    const int halt = strcmp(o->sys, "bare.hlt") == 0;
    const int wait_irq = strcmp(o->sys, "bare.wait_irq") == 0;
    const int pause = strcmp(o->sys, "bare.pause") == 0;
    if (enable_irqs || disable_irqs || halt || wait_irq || pause) {
        if (!C->native_entry || o->nargs) die("%s requires a static native entry and no arguments", o->sys);
        if (enable_irqs || wait_irq) e8(C, 0xfb);
        if (disable_irqs) e8(C, 0xfa);
        if (halt || wait_irq) e8(C, 0xf4);
        if (pause) { e8(C, 0xf3); e8(C, 0x90); }
        return;
    }
    if (strcmp(o->sys, "bare.segments") == 0) {
        if (!C->native_entry || o->nargs != 2) die("bare.segments needs static native data and code selectors");
        emit_eval(C, o->args[0]); push_rax(C);
        emit_eval(C, o->args[1]); e8(C, 0x59);
        e8(C, 0x8e); e8(C, 0xd9); /* mov ds, cx */
        e8(C, 0x8e); e8(C, 0xc1); /* mov es, cx */
        e8(C, 0x8e); e8(C, 0xd1); /* mov ss, cx */
        push_rax(C);
        e8(C, 0x48); e8(C, 0x8d); e8(C, 0x05); e32(C, 3);
        push_rax(C);
        e8(C, 0x48); e8(C, 0xcb);
        return;
    }
    if (strcmp(o->sys, "bare.shr") == 0) {
        if (!C->native_entry || o->nargs != 2) die("bare.shr needs static native value and shift");
        emit_eval(C, o->args[0]); push_rax(C);
        emit_eval(C, o->args[1]); e8(C, 0x89); e8(C, 0xc1); e8(C, 0x58);
        e8(C, 0x48); e8(C, 0xd3); e8(C, 0xe8);
        return;
    }
    if (strcmp(o->sys, "bare.cas32") == 0) {
        if (!C->native_entry || o->nargs != 3) die("bare.cas32 needs static native address, expected and desired values");
        emit_eval(C, o->args[0]); push_rax(C);
        emit_eval(C, o->args[1]); push_rax(C);
        emit_eval(C, o->args[2]);
        e8(C, 0x89); e8(C, 0xc1); e8(C, 0x58); e8(C, 0x5a);
        e8(C, 0xf0); e8(C, 0x0f); e8(C, 0xb1); e8(C, 0x0a);
        e8(C, 0x0f); e8(C, 0x94); e8(C, 0xc0);
        e8(C, 0x0f); e8(C, 0xb6); e8(C, 0xc0);
        return;
    }
    if (strcmp(o->sys, "bare.wrmsr") == 0) {
        if (!C->native_entry || o->nargs != 2)
            die("bare.wrmsr requires a static native entry, a register and a value");
        emit_eval(C, o->args[0]);
        push_rax(C);
        emit_eval(C, o->args[1]);
        e8(C, 0x59); /* pop rcx */
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc2);
        e8(C, 0x48); e8(C, 0xc1); e8(C, 0xea); e8(C, 32);
        e8(C, 0x0f); e8(C, 0x30);
        return;
    }
    if (strcmp(o->sys, "bare.rdmsr") == 0) {
        if (!C->native_entry || o->nargs != 1)
            die("bare.rdmsr requires a static native entry and a register");
        emit_eval(C, o->args[0]);
        e8(C, 0x89); e8(C, 0xc1);
        e8(C, 0x0f); e8(C, 0x32);
        e8(C, 0x48); e8(C, 0xc1); e8(C, 0xe2); e8(C, 32);
        e8(C, 0x48); e8(C, 0x09); e8(C, 0xd0);
        return;
    }
    if (strcmp(o->sys, "bare.call") == 0) {
        if (!C->native_entry || o->nargs < 1 || o->nargs > 5)
            die("bare.call requires a static native entry, a target and at most four arguments");
        for (int i = 0; i < o->nargs; i++) {
            emit_eval(C, o->args[i]);
            push_rax(C);
        }
        if (o->nargs > 4) e8(C, 0x59);
        if (o->nargs > 3) e8(C, 0x5a);
        if (o->nargs > 2) e8(C, 0x5e);
        if (o->nargs > 1) e8(C, 0x5f);
        e8(C, 0x41); e8(C, 0x5b); /* pop r11 */
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xe3);
        e8(C, 0x48); e8(C, 0x83); e8(C, 0xe4); e8(C, 0xf0);
        e8(C, 0x48); e8(C, 0x83); e8(C, 0xec); e8(C, 0x10);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0x1c); e8(C, 0x24);
        e8(C, 0x41); e8(C, 0xff); e8(C, 0xd3);
        e8(C, 0x48); e8(C, 0x8b); e8(C, 0x24); e8(C, 0x24);
        return;
    }
    if (strcmp(o->sys, "bare.tsc") == 0) {
        if (!C->native_entry || o->nargs) die("bare.tsc requires a static native entry and no arguments");
        e8(C, 0x0f); e8(C, 0x31); /* rdtsc */
        e8(C, 0x48); e8(C, 0xc1); e8(C, 0xe2); e8(C, 32);
        e8(C, 0x48); e8(C, 0x09); e8(C, 0xd0);
        return;
    }
    const int read8 = strcmp(o->sys, "bare.in8") == 0;
    const int read16 = strcmp(o->sys, "bare.in16") == 0;
    const int read32 = strcmp(o->sys, "bare.in32") == 0;
    const int write8 = strcmp(o->sys, "bare.out8") == 0;
    const int write16 = strcmp(o->sys, "bare.out16") == 0;
    const int write32 = strcmp(o->sys, "bare.out32") == 0;
    if (read8 || read16 || read32 || write8 || write16 || write32) {
        const int port_read = read8 || read16 || read32;
        if (!C->native_entry || o->nargs != (port_read ? 1 : 2))
            die("%s requires a static native entry and a port%s", o->sys, port_read ? "" : " and value");
        emit_eval(C, o->args[0]);
        if (port_read) {
            e8(C, 0x89); e8(C, 0xc2); /* mov edx, eax */
            if (read16) e8(C, 0x66);
            e8(C, read8 ? 0xec : 0xed);
            if (!read32) { e8(C, 0x0f); e8(C, read16 ? 0xb7 : 0xb6); e8(C, 0xc0); }
        } else {
            push_rax(C);
            emit_eval(C, o->args[1]);
            e8(C, 0x5a); /* pop rdx */
            if (write16) e8(C, 0x66);
            e8(C, write8 ? 0xee : 0xef);
            e8(C, 0x31); e8(C, 0xc0);
        }
        return;
    }
    if (emit_gpu_effect(C, o, 0, emit_eval)) return;
    if (emit_fate_effect(C, o, 0, emit_eval)) return;
    if (emit_tile_effect(C, o, 0, emit_eval)) return;
    if (emit_lang_effect(C, o, 0, emit_eval)) return;
    if (strcmp(o->sys, "outstr") == 0) {
        emit_raw_str(C, o->str, o->ival);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc6);
        e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc2); e32(C, (uint32_t)o->ival);
        emit_write_rsi_rdx(C);
        return;
    }
    if (strcmp(o->sys, "emit") == 0) {
        if (!o->a || o->a->kind != OP_LIT || !o->a->str) die("static emit needs a string literal");
        emit_raw_str(C, o->a->str, o->a->ival);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc6);
        e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc2); e32(C, (uint32_t)o->a->ival);
        emit_write_rsi_rdx(C);
        return;
    }
    if (strcmp(o->sys, "outnum") == 0) {
        emit_eval(C, o->a);
        e8(C, 0xe8);
        ctx_need_calls(C);
        C->calls[C->ncalls].at = here(C);
        strcpy(C->calls[C->ncalls].name, ".out_i64");
        C->ncalls++;
        e32(C, 0);
        e8(C, 0x6a); e8(C, 0x0a);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xe6);
        e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc2); e32(C, 1);
        emit_write_rsi_rdx(C);
        e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x08);
        return;
    }
    if (strcmp(o->sys, "byte") == 0) {
        emit_eval(C, o->a);
        e8(C, 0x50);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xe6);
        e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc2); e32(C, 1);
        emit_write_rsi_rdx(C);
        e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x08);
        return;
    }
    if (strcmp(o->sys, "exit") == 0) {
        if (o->nargs < 1) die("syscall.exit needs 1 arg");
        emit_eval(C, o->args[0]);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc7);
        emit_syscall3(C, 60);
        return;
    }
    if (strcmp(o->sys, "write") == 0 || strcmp(o->sys, "read") == 0) {
        if (o->nargs < 3) die("syscall.%s needs 3 args", o->sys);
        emit_eval(C, o->args[0]); push_rax(C);
        emit_eval(C, o->args[1]); push_rax(C);
        emit_eval(C, o->args[2]);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc2);
        e8(C, 0x5e);
        e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE);
        e8(C, 0x48); e8(C, 0x01); e8(C, 0xde);
        e8(C, 0x5f);
        emit_syscall3(C, strcmp(o->sys, "write") == 0 ? 1 : 0);
        return;
    }
    if (strcmp(o->sys, "open") == 0) {
        if (o->nargs < 3) die("syscall.open needs 3 args");
        if (o->args[0] && o->args[0]->kind == OP_LIT && o->args[0]->str) {
            emit_eval(C, o->args[0]);
        } else {
            emit_eval(C, o->args[0]);
            emit_mem_addr(C);
        }
        push_rax(C);
        emit_eval(C, o->args[1]); push_rax(C);
        emit_eval(C, o->args[2]);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc2);
        e8(C, 0x5e);
        e8(C, 0x5f);
        emit_syscall3(C, 2);
        return;
    }
    if (strcmp(o->sys, "lseek") == 0) {
        if (o->nargs < 3) die("syscall.lseek needs 3 args");
        emit_eval(C, o->args[0]);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc7);
        emit_eval(C, o->args[1]);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc6);
        emit_eval(C, o->args[2]);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc2);
        emit_syscall3(C, 8);
        return;
    }
    if (strcmp(o->sys, "close") == 0) {
        emit_eval(C, o->args[0]);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc7);
        emit_syscall3(C, 3);
        return;
    }
    if (strcmp(o->sys, "mkdir") == 0) {
        if (o->nargs < 1) die("syscall.mkdir needs a path");
        emit_path_rdi(C, o->args[0]);
        if (o->nargs > 1) {
            emit_eval(C, o->args[1]);
            e8(C, 0x48); e8(C, 0x89); e8(C, 0xc6);
        } else {
            e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc6); e32(C, 0755);
        }
        emit_syscall3(C, 83);
        return;
    }
    if (strcmp(o->sys, "rmdir") == 0 || strcmp(o->sys, "unlink") == 0 || strcmp(o->sys, "chdir") == 0) {
        if (o->nargs < 1) die("syscall.%s needs a path", o->sys);
        emit_path_rdi(C, o->args[0]);
        emit_syscall3(C, strcmp(o->sys, "rmdir") == 0 ? 84 : strcmp(o->sys, "unlink") == 0 ? 87 : 80);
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
        return;
    }
    if (strcmp(o->sys, "getcwd") == 0) {
        if (o->nargs < 2) die("syscall.getcwd needs addr and len");
        emit_eval(C, o->args[0]); emit_mem_addr(C);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc7);
        emit_eval(C, o->args[1]);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc6);
        emit_syscall3(C, 79);
        return;
    }
    if (strcmp(o->sys, "getdents") == 0) {
        if (o->nargs < 3) die("syscall.getdents needs 3 args");
        emit_eval(C, o->args[0]);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc7);
        emit_eval(C, o->args[1]); emit_mem_addr(C);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc6);
        emit_eval(C, o->args[2]);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc2);
        emit_syscall3(C, 217);
        return;
    }
    if (strcmp(o->sys, "stat") == 0) {
        if (o->nargs < 2) die("syscall.stat needs path and addr");
        emit_path_rdi(C, o->args[0]);
        emit_eval(C, o->args[1]); emit_mem_addr(C);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc6);
        emit_syscall3(C, 4);
        return;
    }
    if (strcmp(o->sys, "getpid") == 0) {
        emit_syscall3(C, 39);
        return;
    }
    if (strcmp(o->sys, "fork") == 0) {
        emit_syscall3(C, 57);
        return;
    }
    if (strcmp(o->sys, "wait") == 0) {
        if (o->nargs < 1) die("syscall.wait needs a pid");
        emit_eval(C, o->args[0]);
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
        return;
    }
    if (strcmp(o->sys, "setuser") == 0) {
        if (o->nargs < 1) die("syscall.setuser needs a uid");
        emit_eval(C, o->args[0]);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc7);
        emit_syscall3(C, 91);
        return;
    }
    if (strcmp(o->sys, "preserve") == 0) {
        if (o->nargs < 2) die("syscall.preserve needs path and flag");
        emit_path_rdi(C, o->args[0]);
        e8(C, 0x57);
        emit_eval(C, o->args[1]);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc6);
        e8(C, 0x5f);
        emit_syscall3(C, 92);
        return;
    }
    if (strcmp(o->sys, "net") == 0 || strcmp(o->sys, "usb") == 0 || strcmp(o->sys, "disk") == 0) {
        int nr = o->sys[0] == 'n' ? 93 : (o->sys[0] == 'u' ? 95 : 96);
        if (o->nargs < 2) die("syscall.%s needs 2 args", o->sys);
        emit_eval(C, o->args[0]);
        e8(C, 0x50);
        emit_eval(C, o->args[1]);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc6);
        e8(C, 0x5f);
        emit_syscall3(C, nr);
        return;
    }
    if (strcmp(o->sys, "audio") == 0) {
        if (o->nargs < 1) die("syscall.audio needs 1 arg");
        emit_eval(C, o->args[0]);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc7);
        emit_syscall3(C, 94);
        return;
    }
    if (strcmp(o->sys, "hw") == 0) {
        if (o->nargs < 3) die("syscall.hw needs 3 args");
        emit_eval(C, o->args[0]);
        e8(C, 0x50);
        emit_eval(C, o->args[1]);
        e8(C, 0x50);
        emit_eval(C, o->args[2]);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc2);
        e8(C, 0x5e);
        e8(C, 0x5f);
        emit_syscall3(C, 97);
        return;
    }
    die("unknown effect %s", o->sys);
}

static void emit_prologue(Ctx *C) {
    e8(C, 0x55);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xe5);
    if (C->img->dense) {
        e8(C, 0x41); e8(C, 0x54);
        e8(C, 0x41); e8(C, 0x55);
        e8(C, 0x41); e8(C, 0x56);
        e8(C, 0x41); e8(C, 0x57);
        e8(C, 0x4d); e8(C, 0x31); e8(C, 0xe4);
        e8(C, 0x4d); e8(C, 0x31); e8(C, 0xed);
        e8(C, 0x4d); e8(C, 0x31); e8(C, 0xf6);
        e8(C, 0x4d); e8(C, 0x31); e8(C, 0xff);
    }
    int slots = stack_slots(C);
    if (slots > 0) {
        e8(C, 0x48); e8(C, 0x81); e8(C, 0xec); e32(C, (uint32_t)(slots * 8));
    }
}

static void emit_epilogue(Ctx *C) {
    if (C->img->dense) {
        e8(C, 0x4c); e8(C, 0x8b); e8(C, 0x65); e8(C, 0xf8);
        e8(C, 0x4c); e8(C, 0x8b); e8(C, 0x6d); e8(C, 0xf0);
        e8(C, 0x4c); e8(C, 0x8b); e8(C, 0x75); e8(C, 0xe8);
        e8(C, 0x4c); e8(C, 0x8b); e8(C, 0x7d); e8(C, 0xe0);
    }
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xec);
    e8(C, 0x5d);
    e8(C, 0xc3);
}

static void emit_node(Ctx *C, Op *o) {
    if (!o) return;
    switch (o->kind) {
    case OP_SEQ:
        for (int i = 0; i < o->nlist; i++) emit_node(C, o->list[i]);
        return;
    case OP_STORE:
        emit_eval(C, o->b);
        store_name(C, o->a->name);
        return;
    case OP_INDEX_SET: {
        emit_eval(C, o->a);
        push_rax(C);
        emit_eval(C, o->b);
        push_rax(C);
        emit_eval(C, o->c);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc1);
        e8(C, 0x5b);
        e8(C, 0x58);
        e8(C, 0x48); e8(C, 0x01); e8(C, 0xd8);
        emit_mem_addr(C);
        e8(C, 0x88); e8(C, 0x08);
        return;
    }
    case OP_POKE64:
        emit_gpu_node(C, o, 0, emit_eval);
        return;
    case OP_POKE32:
        emit_eval(C, o->b);
        push_rax(C);
        emit_eval(C, o->a);
        emit_mem_addr(C);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc3);
        e8(C, 0x58);
        e8(C, 0x89); e8(C, 0x03);
        return;
    case OP_STORE8:
        emit_eval(C, o->b);
        push_rax(C);
        emit_ref_off(C, o->a);
        emit_mem_addr(C);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc3);
        e8(C, 0x58);
        e8(C, 0x88); e8(C, 0x03);
        return;
    case OP_EFFECT:
        emit_effect(C, o);
        return;
    case OP_LINK:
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
            e8(C, 0x48); e8(C, 0x85); e8(C, 0xc0);
            e8(C, 0x0f); e8(C, 0x84);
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
            if (C->img->dense) {
                while (here(C) % 16) e8(C, 0x90);
            }
            ctx_loop_enter(C);
            int d = C->loop_depth++;
            size_t start = here(C);
            emit_node(C, o->a);
            e8(C, 0xe9);
            e32(C, (uint32_t)(start - (here(C) + 4)));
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
        emit_eval(C, o);
        return;
    }
}

static void emit_out_i64(Ctx *C) {
    C->out_i64_off = here(C);
    e8(C, 0x55);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xe5);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xec); e8(C, 0x40);
    e8(C, 0x48); e8(C, 0x85); e8(C, 0xc0);
    e8(C, 0x0f); e8(C, 0x89); size_t jns = here(C); e32(C, 0);
    e8(C, 0x50);
    e8(C, 0x6a); e8(C, 0x2d);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xe6);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc2); e32(C, 1);
    emit_write_rsi_rdx(C);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x08);
    e8(C, 0x58);
    e8(C, 0x48); e8(C, 0xf7); e8(C, 0xd8);
    patch32(C, jns, (uint32_t)(here(C) - (jns + 4)));
    e8(C, 0x48); e8(C, 0x85); e8(C, 0xc0);
    e8(C, 0x0f); e8(C, 0x85); size_t jnz = here(C); e32(C, 0);
    e8(C, 0x6a); e8(C, 0x30);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xe6);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc2); e32(C, 1);
    emit_write_rsi_rdx(C);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x08);
    e8(C, 0xe9); size_t done = here(C); e32(C, 0);
    patch32(C, jnz, (uint32_t)(here(C) - (jnz + 4)));
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xe6);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc6); e8(C, 0x30);
    e8(C, 0x48); e8(C, 0x31); e8(C, 0xc9);
    size_t loop = here(C);
    e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc3); e32(C, 10);
    e8(C, 0x48); e8(C, 0xf7); e8(C, 0xf3);
    e8(C, 0x80); e8(C, 0xc2); e8(C, 0x30);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xce);
    e8(C, 0x88); e8(C, 0x16);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc1);
    e8(C, 0x48); e8(C, 0x85); e8(C, 0xc0);
    e8(C, 0x0f); e8(C, 0x85);
    e32(C, (uint32_t)(loop - (here(C) + 4)));
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xca);
    emit_write_rsi_rdx(C);
    patch32(C, done, (uint32_t)(here(C) - (done + 4)));
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xec);
    e8(C, 0x5d);
    e8(C, 0xc3);
}

static void emit_pack_argv(Ctx *C) {
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x04); e8(C, 0x24);
    e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE + 0xF0000ull);
    e8(C, 0x88); e8(C, 0x03);
    e8(C, 0x48); e8(C, 0x8d); e8(C, 0x74); e8(C, 0x24); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xdf);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc7); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0x31); e8(C, 0xc9);
    size_t loop = here(C);
    e8(C, 0x48); e8(C, 0x39); e8(C, 0xc1);
    e8(C, 0x0f); e8(C, 0x8d); size_t done = here(C); e32(C, 0);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x14); e8(C, 0xce);
    e8(C, 0x49); e8(C, 0x89); e8(C, 0xf8);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc7); e8(C, 0x02);
    e8(C, 0x4d); e8(C, 0x31); e8(C, 0xc9);
    size_t copy = here(C);
    e8(C, 0x44); e8(C, 0x8a); e8(C, 0x12);
    e8(C, 0x44); e8(C, 0x88); e8(C, 0x17);
    e8(C, 0x45); e8(C, 0x84); e8(C, 0xd2);
    e8(C, 0x0f); e8(C, 0x84); size_t endstr = here(C); e32(C, 0);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc2);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc7);
    e8(C, 0x49); e8(C, 0xff); e8(C, 0xc1);
    e8(C, 0x49); e8(C, 0x81); e8(C, 0xf9); e32(C, 255);
    e8(C, 0x0f); e8(C, 0x8c); e32(C, (uint32_t)(copy - (here(C) + 4)));
    patch32(C, endstr, (uint32_t)(here(C) - (endstr + 4)));
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc7);
    e8(C, 0x66); e8(C, 0x45); e8(C, 0x89); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc1);
    e8(C, 0xe9); e32(C, (uint32_t)(loop - (here(C) + 4)));
    patch32(C, done, (uint32_t)(here(C) - (done + 4)));
}

static size_t g_arglen_off, g_argbyte_off;

static void emit_arg_helpers(Ctx *C) {
    g_arglen_off = here(C);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x44); e8(C, 0x24); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE + 0xF0008ull);
    e8(C, 0x48); e8(C, 0x31); e8(C, 0xc9);
    size_t w1 = here(C);
    e8(C, 0x48); e8(C, 0x39); e8(C, 0xc1);
    e8(C, 0x0f); e8(C, 0x8d); size_t d1 = here(C); e32(C, 0);
    e8(C, 0x0f); e8(C, 0xb7); e8(C, 0x13);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc3); e8(C, 0x02);
    e8(C, 0x48); e8(C, 0x01); e8(C, 0xd3);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc3);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc1);
    e8(C, 0xe9); e32(C, (uint32_t)(w1 - (here(C) + 4)));
    patch32(C, d1, (uint32_t)(here(C) - (d1 + 4)));
    e8(C, 0x0f); e8(C, 0xb7); e8(C, 0x03);
    e8(C, 0xc3);

    g_argbyte_off = here(C);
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
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x4c); e8(C, 0x24); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc3); e8(C, 0x02);
    e8(C, 0x48); e8(C, 0x01); e8(C, 0xcb);
    e8(C, 0x48); e8(C, 0x0f); e8(C, 0xb6); e8(C, 0x03);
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

void derive_x86_64_static(Op *root, Field field, Image *img, const char *native_entry) {
    check_static(root);
    memset(img, 0, sizeof(*img));
    img->field = field;
    img->dense = field.i > FATE_DENSE_I;
    img->fate = 0;

    Ctx C;
    memset(&C, 0, sizeof(C));
    C.img = img;
    C.native_entry = native_entry != NULL;
    C.buf_bump = WAVE_OS_RESERVE + scan_bufs(root);
    if (C.buf_bump > (int64_t)WAVE_MEM_SIZE) die("linear memory overflow");
    C.heap_base = (C.buf_bump + 15) & ~15;
    if (C.heap_base < WAVE_OS_RESERVE) C.heap_base = WAVE_OS_RESERVE;
    if (C.heap_base >= 0xCF000) die("linear memory overflow");
    C.buf_bump = WAVE_OS_RESERVE;

    if (!native_entry) {
        emit_pack_argv(&C);
        emit_gpu_boot(&C, field);
        emit_fate_boot(&C, field);
        emit_tile_boot(&C, field);
        emit_lang_boot(&C);
    }
    e8(&C, 0xe9);
    size_t jmp_prog = here(&C);
    e32(&C, 0);

    C.rt_fail = here(&C);
    e8(&C, 0x48); e8(&C, 0xc7); e8(&C, 0xc7); e32(&C, 1);
    e8(&C, 0x48); e8(&C, 0xc7); e8(&C, 0xc0); e32(&C, 60);
    e8(&C, 0x0f); e8(&C, 0x05);
    emit_out_i64(&C);
    emit_arg_helpers(&C);

    Op *fns = root->list[0];
    Op *mainfr = root->list[1];
    C.prog = mainfr;
    for (int i = 0; i < fns->nlist; i++) {
        Op *fn = fns->list[i];
        ctx_need_fns(&C);
        C.fn_off[C.nfns] = here(&C);
        if (native_entry && strcmp(native_entry, fn->name) == 0) img->entry_offset = here(&C);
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
    if (native_entry && !img->entry_offset) die("unknown native entry %s", native_entry);

    size_t prog = here(&C);
    patch32(&C, jmp_prog, (uint32_t)(prog - (jmp_prog + 4)));
    C.frame = mainfr;
    C.nret = 0;
    emit_prologue(&C);
    emit_node(&C, mainfr->a);
    size_t prog_exit = here(&C);
    for (int r = 0; r < C.nret; r++) {
        patch32(&C, C.ret_fix[r], (uint32_t)(prog_exit - (C.ret_fix[r] + 4)));
    }
    e8(&C, 0x48); e8(&C, 0x31); e8(&C, 0xff);
    mov_rax_imm(&C, 60);
    e8(&C, 0x0f); e8(&C, 0x05);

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

    for (int i = 0; i < C.nstrs; i++) {
        if (native_entry) die("--native-entry cannot relocate string literals");
        uint64_t addr = WAVE_CODE_BASE + img->n + C.strs[i].str_off;
        size_t at = C.strs[i].at;
        for (int b = 0; b < 8; b++) img->code[at + b] = (uint8_t)(addr >> (8 * b));
    }
}
