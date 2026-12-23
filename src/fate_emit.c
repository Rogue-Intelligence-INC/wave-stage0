#include "derive_priv.h"
#include "fate.h"
#include "tile.h"

#include <string.h>

static void mov_rbx_slot(Ctx *C, int slot) {
    e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE + WAVE_FATE_OFF + (uint64_t)slot);
}

static void store_slot_imm(Ctx *C, int slot, uint64_t v) {
    mov_rbx_slot(C, slot);
    e8(C, 0x48); e8(C, 0xb8); e64(C, v);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0x03);
}

static void load_slot_rax(Ctx *C, int slot) {
    mov_rbx_slot(C, slot);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x03);
}

static void store_slot_rax(Ctx *C, int slot) {
    mov_rbx_slot(C, slot);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0x03);
}

static void emit_rdtsc_rax(Ctx *C) {
    e8(C, 0x0f); e8(C, 0x31);
    e8(C, 0x48); e8(C, 0xc1); e8(C, 0xe2); e8(C, 0x20);
    e8(C, 0x48); e8(C, 0x09); e8(C, 0xd0);
}

static void call_fate(Ctx *C) {
    load_slot_rax(C, FATE_SLOT_DISPATCH);
    e8(C, 0x48); e8(C, 0x85); e8(C, 0xc0);
    e8(C, 0x0f); e8(C, 0x84); size_t miss = here(C); e32(C, 0);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xe3);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xe4); e8(C, 0xf0);
    e8(C, 0x53);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xec); e8(C, 0x08);
    e8(C, 0xff); e8(C, 0xd0);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x08);
    e8(C, 0x5c);
    e8(C, 0xe9); size_t done = here(C); e32(C, 0);
    patch32(C, miss, (uint32_t)(here(C) - (miss + 4)));
    e8(C, 0x48); e8(C, 0x31); e8(C, 0xc0);
    patch32(C, done, (uint32_t)(here(C) - (done + 4)));
}

static void tag_int(Ctx *C, int dyn) {
    if (dyn) {
        e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
    }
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

static void store_tile_rax(Ctx *C, int slot) {
    e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE + WAVE_TILE_OFF + (uint64_t)slot);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0x03);
}

void emit_fate_boot(Ctx *C, Field field) {
    store_slot_imm(C, FATE_SLOT_ON, C->img->fate ? 1 : 0);
    store_slot_imm(C, FATE_SLOT_COLLAPSED, 0);
    store_slot_imm(C, FATE_SLOT_PATH, field.i > FATE_DENSE_I ? 1 : 0);
    store_slot_imm(C, FATE_SLOT_TICKS, 0);
    store_slot_imm(C, FATE_SLOT_BEST0, 0);
    store_slot_imm(C, FATE_SLOT_BEST1, 0);
    store_slot_imm(C, FATE_SLOT_I, (uint64_t)(field.i * 1000.0 + 0.5));
    store_slot_imm(C, FATE_SLOT_E, (uint64_t)(field.e * 1000.0 + 0.5));
    store_slot_imm(C, FATE_SLOT_R, (uint64_t)(field.r * 1000.0 + 0.5));
    store_slot_imm(C, FATE_SLOT_LIMIT, 100);
    store_slot_imm(C, FATE_SLOT_GAIN, 0);
    store_slot_imm(C, FATE_SLOT_USAGE, 0);
    store_slot_imm(C, FATE_SLOT_PREV_GAIN, 0);
    store_slot_imm(C, FATE_SLOT_GPU, 0);
    store_slot_imm(C, FATE_SLOT_DISPLAY, 0);
    store_slot_imm(C, FATE_SLOT_INPUT, 0);
    store_slot_imm(C, FATE_SLOT_PIXELS, 0);
    store_slot_imm(C, FATE_SLOT_QUALITY, 1000);
    store_slot_imm(C, FATE_SLOT_BATCH, 1);
    store_slot_imm(C, FATE_SLOT_FRAME_DT, 0);
}

void emit_fate_choose(Ctx *C) {
    if (!C->img->fate) return;
    store_slot_imm(C, FATE_SLOT_OP, FATE_OP_CHOOSE);
    call_fate(C);
}

void emit_fate_measure_begin(Ctx *C) {
    if (!C->img->fate) return;
    emit_rdtsc_rax(C);
    store_slot_rax(C, FATE_SLOT_T0);
}

void emit_fate_measure_end(Ctx *C) {
    if (!C->img->fate) return;
    emit_rdtsc_rax(C);
    mov_rbx_slot(C, FATE_SLOT_T0);
    e8(C, 0x48); e8(C, 0x2b); e8(C, 0x03); /* sub rax, [t0] */
    store_slot_rax(C, FATE_SLOT_DT);
    store_slot_imm(C, FATE_SLOT_OP, FATE_OP_TICK);
    call_fate(C);
}

int emit_fate_eval(Ctx *C, Op *o, int dyn, GpuEvalFn eval) {
    if (!o || o->kind != OP_EFFECT) return 0;
    if (strcmp(o->sys, "fate.on") == 0) {
        load_slot_rax(C, FATE_SLOT_ON);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "fate.path") == 0) {
        load_slot_rax(C, FATE_SLOT_PATH);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "fate.collapsed") == 0) {
        load_slot_rax(C, FATE_SLOT_COLLAPSED);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "fate.gain") == 0) {
        load_slot_rax(C, FATE_SLOT_GAIN);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "fate.i") == 0) {
        load_slot_rax(C, FATE_SLOT_I);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "fate.e") == 0) {
        load_slot_rax(C, FATE_SLOT_E);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "fate.r") == 0) {
        load_slot_rax(C, FATE_SLOT_R);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "fate.limit") == 0) {
        if (o->nargs >= 1 && eval) {
            eval(C, o->args[0]);
            unbox_if(C, dyn);
            store_slot_rax(C, FATE_SLOT_LIMIT);
            tag_int(C, dyn);
            return 1;
        }
        load_slot_rax(C, FATE_SLOT_LIMIT);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "fate.field") == 0) {
        if (o->nargs < 3 || !eval) die("fate.field needs i e r");
        eval(C, o->args[0]);
        unbox_if(C, dyn);
        store_slot_rax(C, FATE_SLOT_I);
        store_tile_rax(C, TILE_SLOT_I);
        eval(C, o->args[1]);
        unbox_if(C, dyn);
        store_slot_rax(C, FATE_SLOT_E);
        store_tile_rax(C, TILE_SLOT_E);
        eval(C, o->args[2]);
        unbox_if(C, dyn);
        store_slot_rax(C, FATE_SLOT_R);
        store_tile_rax(C, TILE_SLOT_R);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "fate.ticks") == 0) {
        load_slot_rax(C, FATE_SLOT_TICKS);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "fate.has_display") == 0) {
        load_slot_rax(C, FATE_SLOT_DISPLAY);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "fate.has_input") == 0) {
        load_slot_rax(C, FATE_SLOT_INPUT);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "fate.pixels") == 0) {
        load_slot_rax(C, FATE_SLOT_PIXELS);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "fate.quality") == 0) {
        load_slot_rax(C, FATE_SLOT_QUALITY);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "fate.batch") == 0) {
        load_slot_rax(C, FATE_SLOT_BATCH);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "fate.observe") == 0) {
        store_slot_imm(C, FATE_SLOT_OP, FATE_OP_OBSERVE);
        call_fate(C);
        tag_int(C, dyn);
        return 1;
    }
    return 0;
}

int emit_fate_effect(Ctx *C, Op *o, int dyn, GpuEvalFn eval) {
    if (!o || o->kind != OP_EFFECT) return 0;
    if (emit_fate_eval(C, o, dyn, eval)) return 1;
    if (strcmp(o->sys, "fate_on") == 0) {
        if (C->img->fate) store_slot_imm(C, FATE_SLOT_ON, 1);
        return 1;
    }
    if (strcmp(o->sys, "fate_off") == 0) {
        if (C->img->fate) store_slot_imm(C, FATE_SLOT_ON, 0);
        return 1;
    }
    if (strcmp(o->sys, "fate_limit") == 0) {
        if (C->img->fate) store_slot_imm(C, FATE_SLOT_LIMIT, (uint64_t)o->ival);
        return 1;
    }
    if (strcmp(o->sys, "fate.observe") == 0) {
        store_slot_imm(C, FATE_SLOT_OP, FATE_OP_OBSERVE);
        call_fate(C);
        tag_int(C, dyn);
        return 1;
    }
    return 0;
}
