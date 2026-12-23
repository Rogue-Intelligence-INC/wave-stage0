#include "derive_priv.h"
#include "lang.h"

#include <string.h>

static void mov_rbx_slot(Ctx *C, int slot) {
    e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE + WAVE_LANG_OFF + (uint64_t)slot);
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

static void store_slot_rdx(Ctx *C, int slot) {
    mov_rbx_slot(C, slot);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0x13);
}

static void load_slot_rax(Ctx *C, int slot) {
    mov_rbx_slot(C, slot);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x03);
}

static void load_slot_rdx(Ctx *C, int slot) {
    mov_rbx_slot(C, slot);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x13);
}

static void call_lang(Ctx *C) {
    load_slot_rax(C, LANG_SLOT_DISPATCH);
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

static void emit_name(Ctx *C, const char *name) {
    int i;
    char buf[32];
    memset(buf, 0, sizeof(buf));
    if (name) strncpy(buf, name, 31);
    for (i = 0; i < 32; i += 8) {
        uint64_t v = 0;
        memcpy(&v, buf + i, 8);
        store_slot_imm(C, LANG_NAME + i, v);
    }
}

static int lang_op(const char *sys) {
    if (strcmp(sys, "db.create") == 0) return LANG_OP_DB_CREATE;
    if (strcmp(sys, "db.put") == 0) return LANG_OP_DB_PUT;
    if (strcmp(sys, "db.get") == 0) return LANG_OP_DB_GET;
    if (strcmp(sys, "db.del") == 0) return LANG_OP_DB_DEL;
    if (strcmp(sys, "db.count") == 0) return LANG_OP_DB_COUNT;
    if (strcmp(sys, "db.all") == 0) return LANG_OP_DB_ALL;
    if (strcmp(sys, "db.clear") == 0) return LANG_OP_DB_CLEAR;
    if (strcmp(sys, "draw.rect") == 0 || strcmp(sys, "shape.add_rect") == 0) return LANG_OP_DRAW_RECT;
    if (strcmp(sys, "draw.a_rect") == 0) return LANG_OP_DRAW_ARECT;
    if (strcmp(sys, "draw.a_circle") == 0) return LANG_OP_DRAW_ACIRCLE;
    if (strcmp(sys, "draw.a_line") == 0) return LANG_OP_DRAW_ALINE;
    if (strcmp(sys, "draw.a_text") == 0) return LANG_OP_DRAW_ATEXT;
    if (strcmp(sys, "draw.border") == 0) return LANG_OP_DRAW_BORDER;
    if (strcmp(sys, "window.background") == 0) return LANG_OP_WIN_BG;
    if (strcmp(sys, "gradient.rect") == 0) return LANG_OP_GRAD_RECT;
    if (strcmp(sys, "ui.progress") == 0) return LANG_OP_UI_PROGRESS;
    if (strcmp(sys, "draw.circle") == 0 || strcmp(sys, "shape.add_circle") == 0) return LANG_OP_DRAW_CIRCLE;
    if (strcmp(sys, "draw.line") == 0 || strcmp(sys, "shape.add_line") == 0) return LANG_OP_DRAW_LINE;
    if (strcmp(sys, "draw.text") == 0 || strcmp(sys, "shape.add_text") == 0) return LANG_OP_DRAW_TEXT;
    if (strcmp(sys, "draw.render") == 0 || strcmp(sys, "render") == 0) return LANG_OP_DRAW_RENDER;
    if (strcmp(sys, "draw.save") == 0 || strcmp(sys, "save") == 0) return LANG_OP_DRAW_SAVE;
    if (strcmp(sys, "draw.get") == 0 || strcmp(sys, "pixel.get") == 0) return LANG_OP_DRAW_GET;
    if (strcmp(sys, "draw.pixel") == 0) return LANG_OP_DRAW_PIXEL;
    if (strcmp(sys, "pixel.set") == 0) return LANG_OP_DRAW_SET;
    if (strcmp(sys, "draw.init") == 0 || strcmp(sys, "graphics") == 0) return LANG_OP_DRAW_INIT;
    if (strcmp(sys, "window.create") == 0) return LANG_OP_WIN_CREATE;
    if (strcmp(sys, "window.show") == 0) return LANG_OP_WIN_SHOW;
    if (strcmp(sys, "window.close") == 0) return LANG_OP_WIN_CLOSE;
    if (strcmp(sys, "window.title") == 0) return LANG_OP_WIN_TITLE;
    if (strcmp(sys, "window.size") == 0) return LANG_OP_WIN_SIZE;
    if (strcmp(sys, "component.button") == 0 || strcmp(sys, "button") == 0) return LANG_OP_BTN;
    if (strcmp(sys, "component.input") == 0) return LANG_OP_INPUT;
    if (strcmp(sys, "gui.render_all") == 0 || strcmp(sys, "gui") == 0) return LANG_OP_GUI_RENDER;
    if (strcmp(sys, "keep") == 0) return LANG_OP_KEEP;
    if (strcmp(sys, "keep.stop") == 0) return LANG_OP_KEEP_STOP;
    if (strcmp(sys, "keep.tick") == 0) return LANG_OP_KEEP_TICK;
    if (strcmp(sys, "event.post") == 0) return LANG_OP_EVENT_POST;
    if (strcmp(sys, "event.hit") == 0) return LANG_OP_EVENT_HIT;
    if (strcmp(sys, "event.poll") == 0) return LANG_OP_EVENT_POLL;
    if (strcmp(sys, "lang.mcall") == 0) return LANG_OP_MCALL;
    if (strncmp(sys, "layout.", 7) == 0 || strcmp(sys, "layout") == 0) return LANG_OP_NOP;
    if (strcmp(sys, "platform.probe") == 0 || strcmp(sys, "platform") == 0) return LANG_OP_PLATFORM_PROBE;
    if (strcmp(sys, "platform.id") == 0) return LANG_OP_PLATFORM_ID;
    if (strcmp(sys, "platform.syscall_base") == 0) return LANG_OP_PLATFORM_BASE;
    if (strcmp(sys, "compat.probe") == 0 || strcmp(sys, "compat") == 0) return LANG_OP_COMPAT_PROBE;
    if (strcmp(sys, "bridge.read") == 0 || strcmp(sys, "bridge.read_env") == 0 || strcmp(sys, "bridge") == 0)
        return LANG_OP_BRIDGE_READ;
    if (strcmp(sys, "bridge.ticks") == 0) return LANG_OP_BRIDGE_TICKS;
    if (strcmp(sys, "bridge.width") == 0) return LANG_OP_BRIDGE_WIDTH;
    if (strcmp(sys, "bridge.height") == 0) return LANG_OP_BRIDGE_HEIGHT;
    if (strcmp(sys, "bridge.ready") == 0) return LANG_OP_BRIDGE_READY;
    if (strcmp(sys, "bridge.pixel") == 0) return LANG_OP_BRIDGE_PIXEL;
    if (strcmp(sys, "bridge.has_input") == 0) return LANG_OP_BRIDGE_HAS;
    if (strcmp(sys, "bridge.read_input") == 0) return LANG_OP_BRIDGE_INPUT;
    if (strcmp(sys, "bridge.freq") == 0) return LANG_OP_BRIDGE_FREQ;
    if (strcmp(sys, "bridge.wait_frame") == 0) return LANG_OP_BRIDGE_WAIT;
    if (strcmp(sys, "bare.full_init") == 0 || strcmp(sys, "bare.init") == 0) return LANG_OP_BARE_INIT;
    if (strcmp(sys, "platform.emit_header") == 0) return LANG_OP_PLATFORM_HEADER;
    if (strcmp(sys, "os.pump") == 0) return LANG_OP_OS_PUMP;
    if (strcmp(sys, "fs.list") == 0) return LANG_OP_FS_LIST;
    if (strcmp(sys, "fs.cwd") == 0) return LANG_OP_FS_CWD;
    if (strcmp(sys, "fs.read") == 0) return LANG_OP_FS_READ;
    if (strcmp(sys, "fs.write") == 0) return LANG_OP_FS_WRITE;
    if (strcmp(sys, "fs.mkdir") == 0) return LANG_OP_FS_MKDIR;
    if (strcmp(sys, "fs.remove") == 0) return LANG_OP_FS_REMOVE;
    if (strcmp(sys, "fs.chdir") == 0) return LANG_OP_FS_CHDIR;
    if (strcmp(sys, "fs.copy") == 0) return LANG_OP_FS_COPY;
    if (strcmp(sys, "sys.run") == 0) return LANG_OP_SYS_RUN;
    if (strcmp(sys, "sys.pid") == 0) return LANG_OP_SYS_PID;
    if (strcmp(sys, "sys.compile") == 0) return LANG_OP_SYS_COMPILE;
    if (strcmp(sys, "gl.init") == 0) return LANG_OP_GL_INIT;
    if (strcmp(sys, "gl.clear") == 0) return LANG_OP_GL_CLEAR;
    if (strcmp(sys, "gl.viewport") == 0) return LANG_OP_GL_VIEWPORT;
    if (strcmp(sys, "gl.rect") == 0) return LANG_OP_GL_RECT;
    if (strcmp(sys, "gl.present") == 0) return LANG_OP_GL_PRESENT;
    if (strcmp(sys, "gl.ready") == 0) return LANG_OP_GL_READY;
    return 0;
}

static int is_dyn_only(int op) {
    return op == LANG_OP_DB_CREATE || op == LANG_OP_DB_PUT || op == LANG_OP_DB_GET ||
           op == LANG_OP_DB_DEL || op == LANG_OP_DB_COUNT || op == LANG_OP_DB_ALL ||
           op == LANG_OP_DB_CLEAR || op == LANG_OP_WIN_CREATE || op == LANG_OP_BTN ||
           op == LANG_OP_INPUT || op == LANG_OP_MCALL || op == LANG_OP_DRAW_TEXT ||
           op == LANG_OP_DRAW_ATEXT || op == LANG_OP_WIN_TITLE ||
           op == LANG_OP_FS_LIST || op == LANG_OP_FS_CWD || op == LANG_OP_FS_READ ||
           op == LANG_OP_FS_WRITE;
}

void emit_lang_boot(Ctx *C) {
    store_slot_imm(C, LANG_SLOT_FB_W, 64);
    store_slot_imm(C, LANG_SLOT_FB_H, 64);
    store_slot_imm(C, LANG_SLOT_FB_BASE, 0);
    store_slot_imm(C, LANG_SLOT_KEEP_RUN, 0);
    store_slot_imm(C, LANG_SLOT_KEEP_STOP, 0);
    store_slot_imm(C, LANG_SLOT_EVENT, 0);
}

int emit_lang_effect(Ctx *C, Op *o, int dyn, GpuEvalFn eval) {
    int op, i;
    if (!o || o->kind != OP_EFFECT) return 0;
    op = lang_op(o->sys);
    if (!op) return 0;
    if (!dyn && is_dyn_only(op)) die("static version rejects %s", o->sys);
    emit_name(C, o->name[0] ? o->name : o->sys);
    store_slot_imm(C, LANG_SLOT_OP, (uint64_t)op);
    store_slot_imm(C, LANG_SLOT_NARGS, (uint64_t)o->nargs);
    for (i = 0; i < o->nargs; i++) {
        if (!dyn && o->args[i] && o->args[i]->kind == OP_LIT && o->args[i]->str)
            strncpy(o->args[i]->name, "raw", WAVE_MAX_NAME - 1);
        eval(C, o->args[i]);
        store_slot_rax(C, LANG_ARG0 + i * 16);
        if (dyn) store_slot_rdx(C, LANG_ARG0 + i * 16 + 8);
        else store_slot_imm(C, LANG_ARG0 + i * 16 + 8, 0);
    }
    call_lang(C);
    /* Ring 3 cannot call a kernel lang helper. Ticks still live in the time slot. */
    if (op == LANG_OP_BRIDGE_TICKS) {
        load_slot_rax(C, LANG_SLOT_DISPATCH);
        e8(C, 0x48); e8(C, 0x85); e8(C, 0xc0);
        e8(C, 0x0f); e8(C, 0x85); size_t have = here(C); e32(C, 0);
        e8(C, 0x8b); e8(C, 0x04); e8(C, 0x25); e32(C, 0x603000);
        store_slot_rax(C, LANG_SLOT_RESULT);
        store_slot_imm(C, LANG_SLOT_RTAG, 0);
        patch32(C, have, (uint32_t)(here(C) - (have + 4)));
    }
    load_slot_rax(C, LANG_SLOT_RESULT);
    if (dyn) load_slot_rdx(C, LANG_SLOT_RTAG);
    return 1;
}
