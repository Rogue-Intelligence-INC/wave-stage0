#include "derive_priv.h"
#include "tile.h"

#include <string.h>

static void mov_rbx_slot(Ctx *C, int slot) {
    e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE + WAVE_TILE_OFF + (uint64_t)slot);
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

static void tag_int(Ctx *C, int dyn) {
    if (dyn) {
        e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
    }
}

static void call_tile(Ctx *C) {
    load_slot_rax(C, TILE_SLOT_DISPATCH);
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

void emit_tile_boot(Ctx *C, Field field) {
    uint64_t start = (uint64_t)C->heap_base;
    uint64_t end = WAVE_TILE_ARENA_END;
    uint64_t span, each;
    int i;

    if (start < WAVE_OS_RESERVE) start = WAVE_OS_RESERVE;
    if (start > end) start = end;
    span = end - start;
    each = (span / TILE_POOL_COUNT) & ~15ull;

    store_slot_imm(C, TILE_SLOT_ARENA, start);
    store_slot_imm(C, TILE_SLOT_END, end);
    store_slot_imm(C, TILE_SLOT_POOLS, TILE_POOL_COUNT);
    store_slot_imm(C, TILE_SLOT_USED, 0);
    store_slot_imm(C, TILE_SLOT_TOTAL, span);
    store_slot_imm(C, TILE_SLOT_RATIO, 0);
    store_slot_imm(C, TILE_SLOT_I, (uint64_t)(field.i * 1000.0 + 0.5));
    store_slot_imm(C, TILE_SLOT_E, (uint64_t)(field.e * 1000.0 + 0.5));
    store_slot_imm(C, TILE_SLOT_R, (uint64_t)(field.r * 1000.0 + 0.5));

    for (i = 0; i < TILE_POOL_COUNT; i++) {
        uint64_t base = start + (uint64_t)i * each;
        uint64_t size = (i == TILE_POOL_COUNT - 1) ? (end - base) : each;
        int slot = TILE_POOL_BASE + i * TILE_POOL_STRIDE;
        store_slot_imm(C, slot + 0x00, base);
        store_slot_imm(C, slot + 0x08, size);
        store_slot_imm(C, slot + 0x10, 0);
        store_slot_imm(C, slot + 0x18, 0);
    }
}

void emit_tile_alloc_rdi(Ctx *C) {
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xf8);
    store_slot_rax(C, TILE_SLOT_SIZE);
    store_slot_imm(C, TILE_SLOT_OP, TILE_OP_ALLOC);
    call_tile(C);
}

int emit_tile_eval(Ctx *C, Op *o, int dyn, GpuEvalFn eval) {
    if (!o || o->kind != OP_EFFECT) return 0;
    if (strcmp(o->sys, "tile.alloc") == 0) {
        if (o->nargs != 1) die("tile.alloc needs 1 arg");
        eval(C, o->args[0]);
        unbox_if(C, dyn);
        store_slot_rax(C, TILE_SLOT_SIZE);
        store_slot_imm(C, TILE_SLOT_OP, TILE_OP_ALLOC);
        call_tile(C);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "tile.free") == 0) {
        if (o->nargs != 2) die("tile.free needs 2 args");
        eval(C, o->args[0]);
        unbox_if(C, dyn);
        store_slot_rax(C, TILE_SLOT_ADDR);
        eval(C, o->args[1]);
        unbox_if(C, dyn);
        store_slot_rax(C, TILE_SLOT_SIZE);
        store_slot_imm(C, TILE_SLOT_OP, TILE_OP_FREE);
        call_tile(C);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "tile.compact") == 0) {
        store_slot_imm(C, TILE_SLOT_OP, TILE_OP_COMPACT);
        call_tile(C);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "tile.ratio") == 0) {
        load_slot_rax(C, TILE_SLOT_RATIO);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "tile.used") == 0) {
        load_slot_rax(C, TILE_SLOT_USED);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "tile.size") == 0) {
        load_slot_rax(C, TILE_SLOT_TOTAL);
        tag_int(C, dyn);
        return 1;
    }
    if (strcmp(o->sys, "tile.pools") == 0) {
        load_slot_rax(C, TILE_SLOT_POOLS);
        tag_int(C, dyn);
        return 1;
    }
    return 0;
}

int emit_tile_effect(Ctx *C, Op *o, int dyn, GpuEvalFn eval) {
    return emit_tile_eval(C, o, dyn, eval);
}
