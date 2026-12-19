#include "wave.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char g_names[WAVE_MAX_LOCALS][WAVE_MAX_NAME];
static int g_ngames;
static Stmt *g_ons[32];
static int g_nons;

static Op *new_op(OpKind k) {
    Op *o = xmalloc(sizeof(Op));
    o->kind = k;
    return o;
}

static int is_global(const char *name) {
    for (int i = 0; i < g_ngames; i++) {
        if (strcmp(g_names[i], name) == 0) return 1;
    }
    return 0;
}

static int has_local(Op *fr, const char *name) {
    for (int i = 0; i < fr->nlocals; i++) {
        if (strcmp(fr->locals[i], name) == 0) return 1;
    }
    return 0;
}

static void add_local(Op *fr, const char *name) {
    if (has_local(fr, name)) return;
    if (fr->frame == FR_BOUND && is_global(name)) return;
    if (fr->nlocals >= WAVE_MAX_LOCALS) die("too many locals");
    strncpy(fr->locals[fr->nlocals++], name, WAVE_MAX_NAME - 1);
}

static void add_param(Op *fr, const char *name) {
    if (has_local(fr, name)) return;
    if (fr->nlocals >= WAVE_MAX_LOCALS) die("too many locals");
    strncpy(fr->locals[fr->nlocals++], name, WAVE_MAX_NAME - 1);
}

static void add_global(const char *name) {
    if (is_global(name)) return;
    if (g_ngames >= WAVE_MAX_LOCALS) die("too many globals");
    strncpy(g_names[g_ngames++], name, WAVE_MAX_NAME - 1);
}

static void add_item(Op *seq, Op *item) {
    seq->list = realloc(seq->list, (size_t)(seq->nlist + 1) * sizeof(Op *));
    if (!seq->list) die("out of memory");
    seq->list[seq->nlist++] = item;
}

static Op *rw_expr(Expr *e, Op *fr);

static Op *rw_ref_var(const char *name) {
    Op *o = new_op(OP_REF);
    o->ref = REF_VAR;
    strncpy(o->name, name, WAVE_MAX_NAME - 1);
    return o;
}

static Op *rw_expr(Expr *e, Op *fr) {
    if (!e) return NULL;
    switch (e->kind) {
    case EX_INT: {
        Op *o = new_op(OP_LIT);
        o->ival = e->ival;
        o->ty = TY_INT;
        return o;
    }
    case EX_FLOAT: {
        Op *o = new_op(OP_LIT);
        o->fval = e->fval;
        o->ty = TY_FLOAT;
        return o;
    }
    case EX_STR: {
        Op *o = new_op(OP_LIT);
        o->str = e->str;
        o->ival = e->ival;
        o->ty = TY_STR;
        return o;
    }
    case EX_ARRAY: {
        Op *o = new_op(OP_MAKEARR);
        for (int i = 0; i < e->nitems; i++) add_item(o, rw_expr(e->items[i], fr));
        return o;
    }
    case EX_OBJECT: {
        Op *o = new_op(OP_MAKEOBJ);
        for (int i = 0; i < e->nitems; i++) {
            strncpy(o->keys[i], e->keys[i], WAVE_MAX_NAME - 1);
            add_item(o, rw_expr(e->items[i], fr));
        }
        return o;
    }
    case EX_DOT: {
        if (strcmp(e->name, "length") == 0) {
            Op *o = new_op(OP_LEN);
            o->a = rw_expr(e->a, fr);
            return o;
        }
        if (e->a && e->a->kind == EX_VAR && strcmp(e->a->name, "db") == 0 && strcmp(e->name, "all") == 0) {
            Op *o = new_op(OP_EFFECT);
            strcpy(o->sys, "db.all");
            return o;
        }
        Op *o = new_op(OP_INDEX);
        o->a = rw_expr(e->a, fr);
        Op *k = new_op(OP_LIT);
        k->ty = TY_STR;
        k->str = xstrdup(e->name);
        k->ival = (int64_t)strlen(e->name);
        o->b = k;
        return o;
    }
    case EX_VAR: {
        add_local(fr, e->name);
        Op *o = new_op(OP_LOAD);
        o->a = rw_ref_var(e->name);
        return o;
    }
    case EX_INDEX: {
        Op *o = new_op(OP_INDEX);
        o->a = rw_expr(e->a, fr);
        o->b = rw_expr(e->b, fr);
        return o;
    }
    case EX_PEEK: {
        Op *r = new_op(OP_REF);
        r->ref = REF_MEM;
        r->a = rw_expr(e->a, fr);
        Op *o = new_op(OP_LOAD8);
        o->a = r;
        return o;
    }
    case EX_PEEK32: {
        Op *o = new_op(OP_PEEK32);
        o->a = rw_expr(e->a, fr);
        return o;
    }
    case EX_PEEK64: {
        Op *o = new_op(OP_PEEK64);
        o->a = rw_expr(e->a, fr);
        return o;
    }
    case EX_CALL: {
        if (strncmp(e->name, "tile.", 5) == 0 || strncmp(e->name, "fate.", 5) == 0 || strncmp(e->name, "gpu.", 4) == 0 ||
            strncmp(e->name, "db.", 3) == 0 || strncmp(e->name, "draw.", 5) == 0 || strncmp(e->name, "window.", 7) == 0 ||
            strncmp(e->name, "component.", 10) == 0 || strncmp(e->name, "gui.", 4) == 0 || strncmp(e->name, "keep.", 5) == 0 ||
            strncmp(e->name, "event.", 6) == 0 || strncmp(e->name, "shape.", 6) == 0 || strncmp(e->name, "pixel.", 6) == 0 ||
            strncmp(e->name, "layout.", 7) == 0 || strncmp(e->name, "gradient.", 9) == 0 ||
            strncmp(e->name, "ui.", 3) == 0 || strcmp(e->name, "render") == 0 || strcmp(e->name, "save") == 0 ||
            strncmp(e->name, "platform.", 9) == 0 || strncmp(e->name, "compat.", 7) == 0 ||
            strncmp(e->name, "bridge.", 7) == 0 || strncmp(e->name, "bare.", 5) == 0 ||
            strncmp(e->name, "fs.", 3) == 0 || strncmp(e->name, "sys.", 4) == 0) {
            Op *o = new_op(OP_EFFECT);
            strncpy(o->sys, e->name, sizeof(o->sys) - 1);
            o->nargs = e->nargs;
            for (int i = 0; i < e->nargs; i++) o->args[i] = rw_expr(e->args[i], fr);
            return o;
        }
        if (strncmp(e->name, "syscall.", 8) == 0) {
            Op *o = new_op(OP_EFFECT);
            strncpy(o->sys, e->name + 8, sizeof(o->sys) - 1);
            o->nargs = e->nargs;
            for (int i = 0; i < e->nargs; i++) {
                o->args[i] = rw_expr(e->args[i], fr);
                if (e->args[i]->kind == EX_STR) strncpy(o->args[i]->name, "raw", WAVE_MAX_NAME - 1);
            }
            return o;
        }
        if (strcmp(e->name, "len") == 0) {
            if (e->nargs != 1) die("len needs 1 arg");
            Op *o = new_op(OP_LEN);
            o->a = rw_expr(e->args[0], fr);
            return o;
        }
        Op *o = new_op(OP_LINK);
        strncpy(o->name, e->name, WAVE_MAX_NAME - 1);
        o->nargs = e->nargs;
        for (int i = 0; i < e->nargs; i++) o->args[i] = rw_expr(e->args[i], fr);
        return o;
    }
    case EX_MCALL: {
        int ns = e->a && e->a->kind == EX_VAR &&
                 (strcmp(e->a->name, "window") == 0 || strcmp(e->a->name, "component") == 0 ||
                  strcmp(e->a->name, "gui") == 0 || strcmp(e->a->name, "draw") == 0 ||
                  strcmp(e->a->name, "db") == 0 || strcmp(e->a->name, "keep") == 0 ||
                  strcmp(e->a->name, "event") == 0 || strcmp(e->a->name, "shape") == 0 ||
                  strcmp(e->a->name, "layout") == 0 || strcmp(e->a->name, "pixel") == 0 ||
                  strcmp(e->a->name, "graphics") == 0 || strcmp(e->a->name, "gradient") == 0 ||
                  strcmp(e->a->name, "ui") == 0 || strcmp(e->a->name, "platform") == 0 ||
                  strcmp(e->a->name, "compat") == 0 || strcmp(e->a->name, "bridge") == 0 ||
                  strcmp(e->a->name, "fs") == 0 || strcmp(e->a->name, "sys") == 0);
        Op *o = new_op(OP_EFFECT);
        if (ns) {
            snprintf(o->sys, sizeof(o->sys), "%s.%s", e->a->name, e->name);
            o->nargs = e->nargs;
            for (int i = 0; i < e->nargs; i++) o->args[i] = rw_expr(e->args[i], fr);
            return o;
        }
        strcpy(o->sys, "lang.mcall");
        strncpy(o->name, e->name, WAVE_MAX_NAME - 1);
        if (e->nargs + 1 > WAVE_MAX_ARGS) die("too many method args");
        o->args[0] = rw_expr(e->a, fr);
        o->nargs = e->nargs + 1;
        for (int i = 0; i < e->nargs; i++) o->args[i + 1] = rw_expr(e->args[i], fr);
        return o;
    }
    case EX_UNARY: {
        Op *o = new_op(OP_ALU);
        strcpy(o->op, "-");
        o->a = new_op(OP_LIT);
        o->a->ival = 0;
        o->b = rw_expr(e->a, fr);
        return o;
    }
    case EX_BIN: {
        if (strcmp(e->op, "&&") == 0 || strcmp(e->op, "||") == 0) {
            Op *o = new_op(OP_LOGIC);
            strncpy(o->op, e->op, 3);
            o->a = rw_expr(e->a, fr);
            o->b = rw_expr(e->b, fr);
            return o;
        }
        int is_cmp = e->op[0] == '=' || e->op[0] == '!' || e->op[0] == '<' || e->op[0] == '>';
        Op *o = new_op(is_cmp ? OP_CMP : OP_ALU);
        strncpy(o->op, e->op, 3);
        o->a = rw_expr(e->a, fr);
        o->b = rw_expr(e->b, fr);
        return o;
    }
    }
    die("bad expr");
    return NULL;
}

static Op *rw_stmt(Stmt *s, Op *fr);

static Op *rw_block(Stmt **items, int n, Op *fr) {
    Op *seq = new_op(OP_SEQ);
    for (int i = 0; i < n; i++) add_item(seq, rw_stmt(items[i], fr));
    return seq;
}

static Op *rw_stmt(Stmt *s, Op *fr) {
    switch (s->kind) {
    case ST_ASSIGN: {
        add_local(fr, s->name);
        Op *o = new_op(OP_STORE);
        o->a = rw_ref_var(s->name);
        o->b = rw_expr(s->a, fr);
        return o;
    }
    case ST_SET: {
        Expr *lv = s->c;
        if (lv->kind == EX_VAR) {
            add_local(fr, lv->name);
            Op *o = new_op(OP_STORE);
            o->a = rw_ref_var(lv->name);
            o->b = rw_expr(s->a, fr);
            return o;
        }
        if (lv->kind == EX_INDEX) {
            Op *o = new_op(OP_INDEX_SET);
            o->a = rw_expr(lv->a, fr);
            o->b = rw_expr(lv->b, fr);
            o->c = rw_expr(s->a, fr);
            return o;
        }
        if (lv->kind == EX_DOT) {
            if (strcmp(lv->name, "length") == 0) die("line %d: cannot assign length", s->line);
            Op *o = new_op(OP_INDEX_SET);
            o->a = rw_expr(lv->a, fr);
            Op *k = new_op(OP_LIT);
            k->ty = TY_STR;
            k->str = xstrdup(lv->name);
            k->ival = (int64_t)strlen(lv->name);
            o->b = k;
            o->c = rw_expr(s->a, fr);
            return o;
        }
        die("line %d: invalid assignment target", s->line);
        return NULL;
    }
    case ST_INDEX_ASSIGN: {
        Op *o = new_op(OP_INDEX_SET);
        o->a = rw_expr(s->c, fr);
        o->b = rw_expr(s->a, fr);
        o->c = rw_expr(s->b, fr);
        return o;
    }
    case ST_FIELD_ASSIGN: {
        Op *o = new_op(OP_INDEX_SET);
        o->a = rw_expr(s->c, fr);
        Op *k = new_op(OP_LIT);
        k->ty = TY_STR;
        k->str = xstrdup(s->name);
        k->ival = (int64_t)strlen(s->name);
        o->b = k;
        o->c = rw_expr(s->b, fr);
        return o;
    }
    case ST_OUT_STR: {
        Op *o = new_op(OP_EFFECT);
        strcpy(o->sys, "outstr");
        o->str = s->a->str;
        o->ival = s->a->ival;
        o->ty = TY_STR;
        strncpy(o->name, "raw", WAVE_MAX_NAME - 1);
        return o;
    }
    case ST_OUT_EXPR: {
        Op *o = new_op(OP_EFFECT);
        strcpy(o->sys, "outnum");
        o->a = rw_expr(s->a, fr);
        return o;
    }
    case ST_EMIT: {
        Op *o = new_op(OP_EFFECT);
        strcpy(o->sys, "emit");
        o->a = rw_expr(s->a, fr);
        return o;
    }
    case ST_BYTE: {
        Op *o = new_op(OP_EFFECT);
        strcpy(o->sys, "byte");
        o->a = rw_expr(s->a, fr);
        return o;
    }
    case ST_BUF: {
        add_local(fr, s->name);
        Op *o = new_op(OP_REF);
        o->ref = REF_BUF;
        strncpy(o->name, s->name, WAVE_MAX_NAME - 1);
        o->bufsize = s->size;
        o->ival = 1; /* bind */
        Op *st = new_op(OP_STORE);
        st->a = rw_ref_var(s->name);
        st->b = o;
        return st;
    }
    case ST_POKE: {
        Op *r = new_op(OP_REF);
        r->ref = REF_MEM;
        r->a = rw_expr(s->a, fr);
        Op *o = new_op(OP_STORE8);
        o->a = r;
        o->b = rw_expr(s->b, fr);
        return o;
    }
    case ST_PEEK: {
        Op *r = new_op(OP_REF);
        r->ref = REF_MEM;
        r->a = rw_expr(s->a, fr);
        Op *o = new_op(OP_LOAD8);
        o->a = r;
        return o;
    }
    case ST_WHEN: {
        Op *o = new_op(OP_FRAME);
        o->frame = FR_DECIDE;
        o->a = rw_expr(s->a, fr);
        o->b = rw_block(s->body, s->nbody, fr);
        o->c = s->nother ? rw_block(s->other, s->nother, fr) : NULL;
        return o;
    }
    case ST_LOOP: {
        Op *o = new_op(OP_FRAME);
        o->frame = FR_LOOP;
        o->a = rw_block(s->body, s->nbody, fr);
        return o;
    }
    case ST_BREAK: {
        Op *o = new_op(OP_LEAVE);
        o->leave = LV_BREAK;
        return o;
    }
    case ST_RET: {
        Op *o = new_op(OP_LEAVE);
        o->leave = LV_RET;
        o->a = rw_expr(s->a, fr);
        return o;
    }
    case ST_CALL: {
        if (s->a) {
            Expr call = {0};
            call.kind = EX_MCALL;
            call.a = s->a;
            strncpy(call.name, s->name, WAVE_MAX_NAME - 1);
            call.nargs = s->nargs;
            for (int i = 0; i < s->nargs; i++) call.args[i] = s->args[i];
            return rw_expr(&call, fr);
        }
        if (strncmp(s->name, "tile.", 5) == 0 || strncmp(s->name, "gpu.", 4) == 0 ||
            strncmp(s->name, "db.", 3) == 0 || strncmp(s->name, "draw.", 5) == 0 ||
            strncmp(s->name, "window.", 7) == 0 || strncmp(s->name, "component.", 10) == 0 ||
            strncmp(s->name, "gui.", 4) == 0 || strncmp(s->name, "keep.", 5) == 0 ||
            strncmp(s->name, "event.", 6) == 0 || strncmp(s->name, "shape.", 6) == 0 ||
            strncmp(s->name, "pixel.", 6) == 0 || strncmp(s->name, "layout.", 7) == 0 ||
            strncmp(s->name, "gradient.", 9) == 0 ||
            strncmp(s->name, "ui.", 3) == 0 ||
            strcmp(s->name, "render") == 0 || strcmp(s->name, "save") == 0 ||
            strncmp(s->name, "platform.", 9) == 0 || strncmp(s->name, "compat.", 7) == 0 ||
            strncmp(s->name, "bridge.", 7) == 0 || strncmp(s->name, "bare.", 5) == 0 ||
            strncmp(s->name, "fs.", 3) == 0 || strncmp(s->name, "sys.", 4) == 0 ||
            strncmp(s->name, "fate.", 5) == 0) {
            Op *o = new_op(OP_EFFECT);
            strncpy(o->sys, s->name, sizeof(o->sys) - 1);
            o->nargs = s->nargs;
            for (int i = 0; i < s->nargs; i++) o->args[i] = rw_expr(s->args[i], fr);
            return o;
        }
        if (strcmp(s->name, "len") == 0) {
            if (s->nargs != 1) die("len needs 1 arg");
            Op *o = new_op(OP_LEN);
            o->a = rw_expr(s->args[0], fr);
            return o;
        }
        Op *o = new_op(OP_LINK);
        strncpy(o->name, s->name, WAVE_MAX_NAME - 1);
        o->nargs = s->nargs;
        for (int i = 0; i < s->nargs; i++) o->args[i] = rw_expr(s->args[i], fr);
        return o;
    }
    case ST_POKE32: {
        Op *o = new_op(OP_POKE32);
        o->a = rw_expr(s->a, fr);
        o->b = rw_expr(s->b, fr);
        return o;
    }
    case ST_POKE64: {
        Op *o = new_op(OP_POKE64);
        o->a = rw_expr(s->a, fr);
        o->b = rw_expr(s->b, fr);
        return o;
    }
    case ST_GPU: {
        Op *o = new_op(OP_EFFECT);
        strcpy(o->sys, s->fate_on ? "gpu_on" : "gpu_off");
        return o;
    }
    case ST_GPURULE: {
        Op *o = new_op(OP_EFFECT);
        strcpy(o->sys, "gpu_rule");
        strncpy(o->name, s->sys, WAVE_MAX_NAME - 1);
        o->ival = (int64_t)s->rules;
        o->bufsize = s->size;
        return o;
    }
    case ST_SYSCALL: {
        Op *o = new_op(OP_EFFECT);
        strncpy(o->sys, s->sys, sizeof(o->sys) - 1);
        o->nargs = s->nargs;
        for (int i = 0; i < s->nargs; i++) {
            o->args[i] = rw_expr(s->args[i], fr);
            if (s->args[i] && s->args[i]->kind == EX_STR) strncpy(o->args[i]->name, "raw", WAVE_MAX_NAME - 1);
        }
        return o;
    }
    case ST_UNIFIED:
        return new_op(OP_SEQ);
    case ST_FATE: {
        Op *o = new_op(OP_EFFECT);
        strcpy(o->sys, s->fate_on ? "fate_on" : "fate_off");
        return o;
    }
    case ST_LIMIT: {
        Op *o = new_op(OP_EFFECT);
        strcpy(o->sys, "fate_limit");
        o->ival = s->size;
        return o;
    }
    case ST_FN:
        return new_op(OP_SEQ);
    case ST_USE:
        return new_op(OP_SEQ);
    case ST_DB: {
        add_local(fr, s->name);
        Op *st = new_op(OP_STORE);
        st->a = rw_ref_var(s->name);
        Op *o = new_op(OP_EFFECT);
        strcpy(o->sys, "db.create");
        Op *nm = new_op(OP_LIT);
        nm->ty = TY_STR;
        nm->str = xstrdup(s->name);
        nm->ival = (int64_t)strlen(s->name);
        o->args[0] = nm;
        o->nargs = 1;
        if (s->nargs > 0) {
            o->args[1] = rw_expr(s->args[0], fr);
            o->nargs = 2;
        }
        st->b = o;
        return st;
    }
    case ST_DRAW: {
        Op *o = new_op(OP_EFFECT);
        strncpy(o->sys, s->sys, sizeof(o->sys) - 1);
        o->nargs = s->nargs;
        for (int i = 0; i < s->nargs; i++) o->args[i] = rw_expr(s->args[i], fr);
        return o;
    }
    case ST_PIPE: {
        Op *seq = new_op(OP_SEQ);
        add_local(fr, "__pipe");
        Op *st = new_op(OP_STORE);
        st->a = rw_ref_var("__pipe");
        st->b = rw_expr(s->a, fr);
        add_item(seq, st);
        for (int i = 0; i < s->nparams; i++) {
            Op *lk = new_op(OP_LINK);
            strncpy(lk->name, s->params[i], WAVE_MAX_NAME - 1);
            lk->nargs = 1;
            Op *ld = new_op(OP_LOAD);
            ld->a = rw_ref_var("__pipe");
            lk->args[0] = ld;
            Op *sv = new_op(OP_STORE);
            sv->a = rw_ref_var("__pipe");
            sv->b = lk;
            add_item(seq, sv);
        }
        if (s->name[0]) {
            add_local(fr, s->name);
            Op *back = new_op(OP_STORE);
            back->a = rw_ref_var(s->name);
            Op *ld = new_op(OP_LOAD);
            ld->a = rw_ref_var("__pipe");
            back->b = ld;
            add_item(seq, back);
        }
        return seq;
    }
    case ST_GUI:
        return new_op(OP_SEQ);
    case ST_KEEP: {
        Op *seq = new_op(OP_SEQ);
        Op *lp = new_op(OP_FRAME);
        lp->frame = FR_LOOP;
        Op *body = new_op(OP_SEQ);
        Op *tick = new_op(OP_EFFECT);
        strcpy(tick->sys, "keep.tick");
        Op *cmp = new_op(OP_CMP);
        strcpy(cmp->op, "==");
        cmp->a = tick;
        cmp->b = new_op(OP_LIT);
        cmp->b->ival = 0;
        cmp->b->ty = TY_INT;
        Op *wh = new_op(OP_FRAME);
        wh->frame = FR_DECIDE;
        wh->a = cmp;
        Op *brkseq = new_op(OP_SEQ);
        Op *brk = new_op(OP_LEAVE);
        brk->leave = LV_BREAK;
        add_item(brkseq, brk);
        wh->b = brkseq;
        add_item(body, wh);
        for (int i = 0; i < g_nons; i++) {
            Stmt *on = g_ons[i];
            Op *hit = new_op(OP_EFFECT);
            strcpy(hit->sys, "event.hit");
            Op *nm = new_op(OP_LIT);
            nm->ty = TY_STR;
            nm->str = xstrdup(on->name[0] ? on->name : "close");
            nm->ival = (int64_t)strlen(nm->str);
            hit->args[0] = nm;
            hit->nargs = 1;
            Op *hw = new_op(OP_FRAME);
            hw->frame = FR_DECIDE;
            hw->a = hit;
            hw->b = rw_block(on->body, on->nbody, fr);
            add_item(body, hw);
        }
        lp->a = body;
        add_item(seq, lp);
        return seq;
    }
    }
    die("bad stmt");
    return NULL;
}

static Op *rw_fn(Stmt *s) {
    Op *fr = new_op(OP_FRAME);
    fr->frame = FR_BOUND;
    strncpy(fr->name, s->name, WAVE_MAX_NAME - 1);
    fr->nparams = s->nparams;
    for (int i = 0; i < s->nparams; i++) {
        strncpy(fr->params[i], s->params[i], WAVE_MAX_NAME - 1);
        add_param(fr, s->params[i]);
    }
    Op *seq = new_op(OP_SEQ);
    for (int i = 0; i < s->nparams; i++) {
        Op *p = new_op(OP_PARAM);
        p->ival = i;
        strncpy(p->name, s->params[i], WAVE_MAX_NAME - 1);
        Op *st = new_op(OP_STORE);
        st->a = rw_ref_var(s->params[i]);
        st->b = p;
        add_item(seq, st);
    }
    for (int i = 0; i < s->nbody; i++) add_item(seq, rw_stmt(s->body[i], fr));
    Op *ret = new_op(OP_LEAVE);
    ret->leave = LV_RET;
    ret->a = new_op(OP_LIT);
    ret->a->ival = 0;
    add_item(seq, ret);
    fr->a = seq;
    return fr;
}

Op *rewrite_program(Program *P) {
    g_ngames = 0;
    g_nons = 0;
    for (int i = 0; i < P->n; i++) {
        if (P->items[i]->kind == ST_ASSIGN || P->items[i]->kind == ST_BUF || P->items[i]->kind == ST_DB) {
            add_global(P->items[i]->name);
        }
        if (P->items[i]->kind == ST_SET && P->items[i]->c && P->items[i]->c->kind == EX_VAR) {
            add_global(P->items[i]->c->name);
        }
        if (P->items[i]->kind == ST_PIPE && P->items[i]->name[0]) {
            add_global(P->items[i]->name);
        }
        if (P->items[i]->kind == ST_GUI && g_nons < 32) {
            g_ons[g_nons++] = P->items[i];
        }
    }

    Op *root = new_op(OP_SEQ);

    Op *fns = new_op(OP_SEQ);
    for (Stmt *f = P->fns; f; f = f->next_fn) add_item(fns, rw_fn(f));
    add_item(root, fns);

    Op *prog = new_op(OP_FRAME);
    prog->frame = FR_PROG;
    Op *body = new_op(OP_SEQ);
    for (int i = 0; i < P->n; i++) {
        if (P->items[i]->kind == ST_FN) continue;
        add_item(body, rw_stmt(P->items[i], prog));
    }
    prog->a = body;
    add_item(root, prog);
    return root;
}
