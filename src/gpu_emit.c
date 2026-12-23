#include "derive_priv.h"
#include "gpu.h"

#include <string.h>

static void mov_rbx_slot(Ctx *C, int slot) {
    e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE + WAVE_GPU_OFF + (uint64_t)slot);
}

static void store_slot_imm(Ctx *C, int slot, uint64_t v) {
    mov_rbx_slot(C, slot);
    e8(C, 0x48); e8(C, 0xb8); e64(C, v);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0x03);
}

static void store_slot_rax(Ctx *C, int slot) {
    mov_rbx_slot(C, slot);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0x03);
}

static void load_slot_rax(Ctx *C, int slot) {
    mov_rbx_slot(C, slot);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x03);
}

static void unbox_if(Ctx *C, int dyn) {
    if (!dyn) return;
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_INT);
    e8(C, 0x0f); e8(C, 0x84); size_t ok = here(C); e32(C, 0);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc7); e32(C, 1);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc0); e32(C, 60);
    e8(C, 0x0f); e8(C, 0x05);
    patch32(C, ok, (uint32_t)(here(C) - (ok + 4)));
}

static void eval_arg(Ctx *C, Op *o, int i, int dyn, GpuEvalFn eval) {
    eval(C, o->args[i]);
    unbox_if(C, dyn);
}

static void call_dispatch(Ctx *C, int required) {
    load_slot_rax(C, GPU_SLOT_DISPATCH);
    e8(C, 0x48); e8(C, 0x85); e8(C, 0xc0);
    e8(C, 0x0f); e8(C, 0x84); size_t miss = here(C); e32(C, 0);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xe3); /* mov rbx, rsp */
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xe4); e8(C, 0xf0); /* and rsp, -16 */
    e8(C, 0x53); /* push rbx */
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xec); e8(C, 0x08); /* keep 16-byte align */
    e8(C, 0xff); e8(C, 0xd0); /* call rax */
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x08);
    e8(C, 0x5c); /* pop rsp */
    e8(C, 0xe9); size_t done = here(C); e32(C, 0);
    patch32(C, miss, (uint32_t)(here(C) - (miss + 4)));
    load_slot_rax(C, GPU_SLOT_READY);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xf8); e8(C, GPU_DISPATCH_SYSCALL);
    e8(C, 0x0f); e8(C, 0x85); size_t unavailable = here(C); e32(C, 0);
    e8(C, 0xb8); e32(C, GPU_SYSCALL_NR);
    e8(C, 0x0f); e8(C, 0x05);
    if (required) {
        e8(C, 0xe9); size_t dispatched = here(C); e32(C, 0);
        patch32(C, unavailable, (uint32_t)(here(C) - (unavailable + 4)));
        e8(C, 0xbf); e32(C, 1);
        e8(C, 0xb8); e32(C, 60);
        e8(C, 0x0f); e8(C, 0x05);
        patch32(C, dispatched, (uint32_t)(here(C) - (dispatched + 4)));
    } else {
        patch32(C, unavailable, (uint32_t)(here(C) - (unavailable + 4)));
    }
    patch32(C, done, (uint32_t)(here(C) - (done + 4)));
}

static void tag_int(Ctx *C, int dyn) {
    if (dyn) {
        e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
    }
}

void emit_gpu_boot(Ctx *C, Field field) {
    int milles = (int)(field.i * 1000.0 + 0.5);
    store_slot_imm(C, GPU_SLOT_FIELD, (uint64_t)milles);
    load_slot_rax(C, GPU_SLOT_READY);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xf8); e8(C, GPU_DISPATCH_SYSCALL);
    e8(C, 0x0f); e8(C, 0x95); e8(C, 0xc0); /* setne al */
    e8(C, 0x48); e8(C, 0x0f); e8(C, 0xb6); e8(C, 0xc0);
    store_slot_rax(C, GPU_SLOT_ON);
    store_slot_imm(C, GPU_SLOT_USED, 0);
    store_slot_imm(C, GPU_SLOT_FWUSED, 0);
    store_slot_imm(C, GPU_SLOT_OP, GPU_OP_PROBE);
    call_dispatch(C, 0);
}

int emit_gpu_eval(Ctx *C, Op *o, int dyn, GpuEvalFn eval) {
    if (!o) return 0;
    if (o->kind == OP_PEEK64) {
        eval(C, o->a);
        unbox_if(C, dyn);
        e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE);
        e8(C, 0x48); e8(C, 0x01); e8(C, 0xd8);
        e8(C, 0x48); e8(C, 0x8b); e8(C, 0x00);
        tag_int(C, dyn);
        return 1;
    }
    if (o->kind != OP_EFFECT) return 0;
    if (strcmp(o->sys, "gpu.sum") == 0) {
        if (o->nargs < 2) die("gpu.sum needs buf and size");
        store_slot_imm(C, GPU_SLOT_OP, GPU_OP_SUM);
        eval_arg(C, o, 0, dyn, eval); store_slot_rax(C, GPU_SLOT_A);
        eval_arg(C, o, 1, dyn, eval); store_slot_rax(C, GPU_SLOT_N);
        call_dispatch(C, 1);
        load_slot_rax(C, GPU_SLOT_RESULT);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "gpu.dot") == 0) {
        if (o->nargs < 3) die("gpu.dot needs two bufs and size");
        store_slot_imm(C, GPU_SLOT_OP, GPU_OP_DOT);
        eval_arg(C, o, 0, dyn, eval); store_slot_rax(C, GPU_SLOT_A);
        eval_arg(C, o, 1, dyn, eval); store_slot_rax(C, GPU_SLOT_B);
        eval_arg(C, o, 2, dyn, eval); store_slot_rax(C, GPU_SLOT_N);
        call_dispatch(C, 1);
        load_slot_rax(C, GPU_SLOT_RESULT);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "gpu.last") == 0) {
        load_slot_rax(C, GPU_SLOT_RESULT);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "gpu.used") == 0) {
        load_slot_rax(C, GPU_SLOT_USED);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "gpu.c0") == 0) {
        load_slot_rax(C, GPU_SLOT_C0);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "gpu.c1") == 0) {
        load_slot_rax(C, GPU_SLOT_C1);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "gpu.clast") == 0) {
        load_slot_rax(C, GPU_SLOT_CLAST);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "gpu.ready") == 0) {
        load_slot_rax(C, GPU_SLOT_DEVREADY);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "gpu.backend") == 0) {
        load_slot_rax(C, GPU_SLOT_BACKEND);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "gpu.vendor") == 0) {
        load_slot_rax(C, GPU_SLOT_VENDOR);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "gpu.device") == 0) {
        load_slot_rax(C, GPU_SLOT_DEVICE);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "gpu.vram") == 0) {
        load_slot_rax(C, GPU_SLOT_VRAM);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "gpu.units") == 0) {
        load_slot_rax(C, GPU_SLOT_UNITS);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "gpu.display") == 0) {
        load_slot_rax(C, GPU_SLOT_DISPLAY);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "gpu.caps") == 0) {
        load_slot_rax(C, GPU_SLOT_CAPS);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "gpu.gl") == 0) {
        load_slot_rax(C, GPU_SLOT_GLREADY);
        tag_int(C, dyn);
        return 1;
    }
    return 0;
}

int emit_gpu_effect(Ctx *C, Op *o, int dyn, GpuEvalFn eval) {
    if (!o || o->kind != OP_EFFECT) return 0;
    if (emit_gpu_eval(C, o, dyn, eval)) return 1;
    if (strcmp(o->sys, "gpu.probe") == 0) {
        store_slot_imm(C, GPU_SLOT_OP, GPU_OP_PROBE);
        call_dispatch(C, 1);
        load_slot_rax(C, GPU_SLOT_DEVREADY);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "gpu_on") == 0) {
        store_slot_imm(C, GPU_SLOT_ON, 1);
        return 1;
    }
    if (strcmp(o->sys, "gpu_off") == 0) {
        store_slot_imm(C, GPU_SLOT_ON, 0);
        return 1;
    }
    if (strcmp(o->sys, "gpu_rule") == 0) {
        store_slot_imm(C, GPU_SLOT_OP, GPU_OP_RULE);
        store_slot_imm(C, GPU_SLOT_RULES, (uint64_t)o->ival);
        store_slot_imm(C, GPU_SLOT_N, (uint64_t)o->bufsize);
        uint64_t op = 0;
        if (strcmp(o->name, "mul") == 0) op = 1;
        else if (strcmp(o->name, "sub") == 0) op = 2;
        else if (strcmp(o->name, "sum") == 0) op = 3;
        else if (strcmp(o->name, "dot") == 0) op = 4;
        else if (strcmp(o->name, "max") == 0) op = 5;
        store_slot_imm(C, GPU_SLOT_A, op);
        call_dispatch(C, 1);
        return 1;
    }
    if (strcmp(o->sys, "gpu.fill") == 0) {
        if (o->nargs < 2) die("gpu.fill needs buf and size");
        store_slot_imm(C, GPU_SLOT_OP, GPU_OP_FILL);
        eval_arg(C, o, 0, dyn, eval); store_slot_rax(C, GPU_SLOT_A);
        eval_arg(C, o, 1, dyn, eval); store_slot_rax(C, GPU_SLOT_N);
        if (o->nargs >= 3) { eval_arg(C, o, 2, dyn, eval); store_slot_rax(C, GPU_SLOT_START); }
        else store_slot_imm(C, GPU_SLOT_START, 0);
        if (o->nargs >= 4) { eval_arg(C, o, 3, dyn, eval); store_slot_rax(C, GPU_SLOT_STEP); }
        else store_slot_imm(C, GPU_SLOT_STEP, 1);
        call_dispatch(C, 1);
        return 1;
    }
    if (strcmp(o->sys, "gpu.add") == 0 || strcmp(o->sys, "gpu.mul") == 0 || strcmp(o->sys, "gpu.sub") == 0) {
        if (o->nargs < 4) die("%s needs a b c n", o->sys);
        uint64_t op = GPU_OP_ADD;
        if (strcmp(o->sys, "gpu.mul") == 0) op = GPU_OP_MUL;
        if (strcmp(o->sys, "gpu.sub") == 0) op = GPU_OP_SUB;
        store_slot_imm(C, GPU_SLOT_OP, op);
        eval_arg(C, o, 0, dyn, eval); store_slot_rax(C, GPU_SLOT_A);
        eval_arg(C, o, 1, dyn, eval); store_slot_rax(C, GPU_SLOT_B);
        eval_arg(C, o, 2, dyn, eval); store_slot_rax(C, GPU_SLOT_C);
        eval_arg(C, o, 3, dyn, eval); store_slot_rax(C, GPU_SLOT_N);
        call_dispatch(C, 1);
        return 1;
    }
    return 0;
}

int emit_gpu_node(Ctx *C, Op *o, int dyn, GpuEvalFn eval) {
    if (!o) return 0;
    if (o->kind == OP_POKE64) {
        eval(C, o->b);
        unbox_if(C, dyn);
        e8(C, 0x50);
        eval(C, o->a);
        unbox_if(C, dyn);
        e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE);
        e8(C, 0x48); e8(C, 0x01); e8(C, 0xd8);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0xc3);
        e8(C, 0x58);
        e8(C, 0x48); e8(C, 0x89); e8(C, 0x03);
        return 1;
    }
    if (o->kind == OP_EFFECT) return emit_gpu_effect(C, o, dyn, eval);
    return 0;
}
