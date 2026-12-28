#include "wave.h"
#include "intrinsic.h"
#include "gpu.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char (*g_names)[WAVE_MAX_NAME];
static int g_ngames;
static int g_names_cap;
static Stmt **g_ons;
static int g_nons;
static int g_ons_cap;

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

static void locals_grow(Op *fr) {
    if (fr->nlocals < fr->locals_cap) return;
    fr->locals_cap = fr->locals_cap ? fr->locals_cap * 2 : 16;
    fr->locals = realloc(fr->locals, (size_t)fr->locals_cap * sizeof(*fr->locals));
    if (!fr->locals) die("out of memory");
}

static void add_local(Op *fr, const char *name) {
    if (has_local(fr, name)) return;
    if (fr->frame == FR_BOUND && is_global(name)) return;
    locals_grow(fr);
    strncpy(fr->locals[fr->nlocals++], name, WAVE_MAX_NAME - 1);
}

static void add_param(Op *fr, const char *name) {
    if (has_local(fr, name)) return;
    locals_grow(fr);
    strncpy(fr->locals[fr->nlocals++], name, WAVE_MAX_NAME - 1);
}

static void add_global(const char *name) {
    if (is_global(name)) return;
    if (g_ngames >= g_names_cap) {
        g_names_cap = g_names_cap ? g_names_cap * 2 : 128;
        g_names = realloc(g_names, (size_t)g_names_cap * sizeof(*g_names));
        if (!g_names) die("out of memory");
    }
    strncpy(g_names[g_ngames++], name, WAVE_MAX_NAME - 1);
}

static void add_item(Op *seq, Op *item) {
    seq->list = realloc(seq->list, (size_t)(seq->nlist + 1) * sizeof(Op *));
    if (!seq->list) die("out of memory");
    seq->list[seq->nlist++] = item;
}



static int fate_effect_pins(Op *o) {
    if (!o) return 0;
    if (o->kind == OP_EFFECT) {
        const IntrinsicSpec *sp = intrinsic_lookup(o->sys);
        if (!sp && o->sys[0]) {
            char buf[80];
            snprintf(buf, sizeof(buf), "syscall.%s", o->sys);
            sp = intrinsic_lookup(buf);
        }
        if (sp && (sp->effect_class == EFF_DEVICE || sp->effect_class == EFF_SYS ||
                   sp->effect_class == EFF_IO || sp->effect_class == EFF_SERIAL))
            return 1;
        if (strcmp(o->sys, "outnum") == 0 || strcmp(o->sys, "outstr") == 0 || strcmp(o->sys, "byte") == 0 ||
            strcmp(o->sys, "emit") == 0)
            return 1;
        if (!sp) return 1;
    }
    if (fate_effect_pins(o->a) || fate_effect_pins(o->b) || fate_effect_pins(o->c)) return 1;
    for (int i = 0; i < o->nlist; i++) if (fate_effect_pins(o->list[i])) return 1;
    for (int i = 0; i < o->nargs; i++) if (fate_effect_pins(o->args[i])) return 1;
    return 0;
}

static Op *rw_expr(Expr *e, Op *fr);
static Op *rw_mem_read(const char *alias, Expr *addr, Op *fr) {
    if (strcmp(alias, "peek") == 0) {
        Op *r = new_op(OP_REF);
        r->ref = REF_MEM;
        r->a = rw_expr(addr, fr);
        Op *o = new_op(OP_LOAD8);
        o->a = r;
        return o;
    }
    if (strcmp(alias, "peek32") == 0) {
        Op *o = new_op(OP_PEEK32);
        o->a = rw_expr(addr, fr);
        return o;
    }
    Op *o = new_op(OP_PEEK64);
    o->a = rw_expr(addr, fr);
    return o;
}

static Op *rw_mem_write(const char *alias, Expr *addr, Expr *val, Op *fr) {
    if (strcmp(alias, "poke") == 0) {
        Op *r = new_op(OP_REF);
        r->ref = REF_MEM;
        r->a = rw_expr(addr, fr);
        Op *o = new_op(OP_STORE8);
        o->a = r;
        o->b = rw_expr(val, fr);
        return o;
    }
    Op *o = new_op(strcmp(alias, "poke32") == 0 ? OP_POKE32 : OP_POKE64);
    o->a = rw_expr(addr, fr);
    o->b = rw_expr(val, fr);
    return o;
}

static const char *intrinsic_method_alias(Expr *recv, const char *method) {
    char full[WAVE_MAX_NAME];
    if (!recv || recv->kind != EX_VAR || !method) return NULL;
    if (strlen(recv->name) + strlen(method) + 2 > sizeof(full)) return NULL;
    snprintf(full, sizeof(full), "%s.%s", recv->name, method);
    return intrinsic_alias(full);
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
        if (intrinsic_call_is_effect(e->name)) {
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
        const char *alias = intrinsic_method_alias(e->a, e->name);
        if (alias) {
            if (strcmp(alias, "peek") == 0 || strcmp(alias, "peek32") == 0 || strcmp(alias, "peek64") == 0) {
                if (e->nargs != 1) die("%s: %s.%s needs 1 arg", wave_where(e->line), e->a->name, e->name);
                return rw_mem_read(alias, e->args[0], fr);
            }
            if (strcmp(alias, "poke") == 0 || strcmp(alias, "poke32") == 0 || strcmp(alias, "poke64") == 0) {
                if (e->nargs != 2) die("%s: %s.%s needs 2 args", wave_where(e->line), e->a->name, e->name);
                return rw_mem_write(alias, e->args[0], e->args[1], fr);
            }
            die("%s: %s.%s is a statement intrinsic", wave_where(e->line), e->a->name, e->name);
        }
        int ns = e->a && e->a->kind == EX_VAR && intrinsic_mcall_is_effect(e->a->name, e->name);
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
        int is_cmp = strcmp(e->op, "==") == 0 || strcmp(e->op, "!=") == 0 || strcmp(e->op, "<") == 0 ||
                     strcmp(e->op, ">") == 0 || strcmp(e->op, "<=") == 0 || strcmp(e->op, ">=") == 0;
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
            const char *alias = intrinsic_method_alias(s->a, s->name);
            if (alias) {
                if (strcmp(alias, "peek") == 0 || strcmp(alias, "peek32") == 0 || strcmp(alias, "peek64") == 0) {
                    if (s->nargs != 1) die("%s: %s.%s needs 1 arg", wave_where(s->line), s->a->name, s->name);
                    return rw_mem_read(alias, s->args[0], fr);
                }
                if (strcmp(alias, "poke") == 0 || strcmp(alias, "poke32") == 0 || strcmp(alias, "poke64") == 0) {
                    if (s->nargs != 2) die("%s: %s.%s needs 2 args", wave_where(s->line), s->a->name, s->name);
                    return rw_mem_write(alias, s->args[0], s->args[1], fr);
                }
                if (strcmp(alias, "out") == 0 || strcmp(alias, "byte") == 0) {
                    if (s->nargs != 1) die("%s: %s.%s needs 1 arg", wave_where(s->line), s->a->name, s->name);
                    if (strcmp(alias, "out") == 0 && s->args[0]->kind == EX_STR) {
                        Op *o = new_op(OP_EFFECT);
                        strcpy(o->sys, "outstr");
                        o->str = s->args[0]->str;
                        o->ival = s->args[0]->ival;
                        o->ty = TY_STR;
                        strncpy(o->name, "raw", WAVE_MAX_NAME - 1);
                        return o;
                    }
                    Op *o = new_op(OP_EFFECT);
                    strcpy(o->sys, strcmp(alias, "out") == 0 ? "outnum" : "byte");
                    o->a = rw_expr(s->args[0], fr);
                    return o;
                }
            }
            Expr call = {0};
            call.kind = EX_MCALL;
            call.a = s->a;
            strncpy(call.name, s->name, WAVE_MAX_NAME - 1);
            call.nargs = s->nargs;
            for (int i = 0; i < s->nargs; i++) call.args[i] = s->args[i];
            return rw_expr(&call, fr);
        }
        if (intrinsic_call_is_effect(s->name)) {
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
    case ST_FATE_SCOPE: {
        Op *o = new_op(OP_FRAME);
        o->frame = FR_FATE;
        o->a = rw_block(s->body, s->nbody, fr);
        o->fate_prefer = s->fate_prefer;
        o->fate_flags = s->fate_flags;
        o->fate_limit = s->size;
        o->fate_observe = s->observe;
        o->fate_field = s->field;
        o->fate_pinned = fate_effect_pins(o->a);
        return o;
    }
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

static int op_is_load(Op *o, const char *name) {
    return o && o->kind == OP_LOAD && o->a && o->a->kind == OP_REF &&
           o->a->ref == REF_VAR && strcmp(o->a->name, name) == 0;
}

static int op_is_lit(Op *o, int64_t *v) {
    if (!o || o->kind != OP_LIT || o->ty != TY_INT) return 0;
    if (v) *v = o->ival;
    return 1;
}

static int op_is_alu(Op *o, const char *op) {
    return o && o->kind == OP_ALU && strcmp(o->op, op) == 0;
}

static int match_index_addr(Op *addr, const char *iname, Op **base) {
    Op *idx = NULL, *b = NULL;
    if (!op_is_alu(addr, "+")) return 0;
    if (op_is_alu(addr->b, "*")) {
        b = addr->a;
        idx = addr->b;
    } else if (op_is_alu(addr->a, "*")) {
        b = addr->b;
        idx = addr->a;
    } else {
        return 0;
    }
    if (op_is_load(idx->a, iname) && op_is_lit(idx->b, NULL) && idx->b->ival == 8) {
        *base = b;
        return 1;
    }
    if (op_is_load(idx->b, iname) && op_is_lit(idx->a, NULL) && idx->a->ival == 8) {
        *base = b;
        return 1;
    }
    return 0;
}

static int match_fill_val(Op *v, const char *iname, int64_t *start, int64_t *step) {
    int64_t k = 0;
    if (op_is_load(v, iname)) {
        *start = 0;
        *step = 1;
        return 1;
    }
    if (op_is_lit(v, &k)) {
        *start = k;
        *step = 0;
        return 1;
    }
    if (op_is_alu(v, "*")) {
        if (op_is_load(v->a, iname) && op_is_lit(v->b, &k)) {
            *start = 0;
            *step = k;
            return 1;
        }
        if (op_is_load(v->b, iname) && op_is_lit(v->a, &k)) {
            *start = 0;
            *step = k;
            return 1;
        }
    }
    return 0;
}

static Op *gpu_effect(const char *sys, int nargs) {
    Op *o = new_op(OP_EFFECT);
    strncpy(o->sys, sys, sizeof(o->sys) - 1);
    o->nargs = nargs;
    return o;
}

static Op *store_var(const char *name, Op *val) {
    Op *o = new_op(OP_STORE);
    o->a = rw_ref_var(name);
    o->b = val;
    return o;
}

static int match_break_limit(Op *wh, const char *iname, Op **nexpr) {
    Op *cmp, *body;
    if (!wh || wh->kind != OP_FRAME || wh->frame != FR_DECIDE || wh->c) return 0;
    cmp = wh->a;
    body = wh->b;
    if (!cmp || cmp->kind != OP_CMP || strcmp(cmp->op, ">=") != 0) return 0;
    if (!op_is_load(cmp->a, iname)) return 0;
    if (!body || body->kind != OP_SEQ || body->nlist != 1) return 0;
    if (!body->list[0] || body->list[0]->kind != OP_LEAVE || body->list[0]->leave != LV_BREAK) return 0;
    *nexpr = cmp->b;
    return 1;
}

static int match_inc(Op *st, const char *iname) {
    if (!st || st->kind != OP_STORE || !st->a || st->a->kind != OP_REF) return 0;
    if (strcmp(st->a->name, iname) != 0) return 0;
    return op_is_alu(st->b, "+") &&
           ((op_is_load(st->b->a, iname) && op_is_lit(st->b->b, NULL) && st->b->b->ival == 1) ||
            (op_is_load(st->b->b, iname) && op_is_lit(st->b->a, NULL) && st->b->a->ival == 1));
}

static Op *try_lower_loop(Op *seq, int at) {
    Op *lp, *body, *nexpr = NULL, *base = NULL, *base2 = NULL, *job, *seti, *out;
    const char *iname = NULL;
    int64_t start = 0, step = 1, nlit = 0;
    int i;
    if (!seq || seq->kind != OP_SEQ || at < 1) return NULL;
    lp = seq->list[at];
    if (!lp || lp->kind != OP_FRAME || lp->frame != FR_LOOP) return NULL;
    body = lp->a;
    if (!body || body->kind != OP_SEQ || body->nlist != 3) return NULL;
    if (seq->list[at - 1] && seq->list[at - 1]->kind == OP_STORE &&
        seq->list[at - 1]->a && seq->list[at - 1]->a->kind == OP_REF &&
        op_is_lit(seq->list[at - 1]->b, NULL) && seq->list[at - 1]->b->ival == 0) {
        iname = seq->list[at - 1]->a->name;
    }
    if (!iname) return NULL;
    if (!match_break_limit(body->list[0], iname, &nexpr)) return NULL;
    if (!match_inc(body->list[2], iname)) return NULL;
    if (op_is_lit(nexpr, &nlit) && nlit < GPU_LOOP_MIN) return NULL;

    if (body->list[1] && body->list[1]->kind == OP_POKE64 &&
        match_index_addr(body->list[1]->a, iname, &base) &&
        match_fill_val(body->list[1]->b, iname, &start, &step)) {
        job = gpu_effect("gpu.fill", 4);
        job->args[0] = base;
        job->args[1] = nexpr;
        job->args[2] = new_op(OP_LIT);
        job->args[2]->ival = start;
        job->args[2]->ty = TY_INT;
        job->args[3] = new_op(OP_LIT);
        job->args[3]->ival = step;
        job->args[3]->ty = TY_INT;
    } else if (body->list[1] && body->list[1]->kind == OP_POKE64 &&
               match_index_addr(body->list[1]->a, iname, &base) &&
               body->list[1]->b && body->list[1]->b->kind == OP_ALU &&
               (strcmp(body->list[1]->b->op, "+") == 0 || strcmp(body->list[1]->b->op, "-") == 0 ||
                strcmp(body->list[1]->b->op, "*") == 0) &&
               body->list[1]->b->a && body->list[1]->b->a->kind == OP_PEEK64 &&
               body->list[1]->b->b && body->list[1]->b->b->kind == OP_PEEK64 &&
               match_index_addr(body->list[1]->b->a->a, iname, &base2)) {
        Op *base3 = NULL;
        const char *sys = "gpu.add";
        if (!match_index_addr(body->list[1]->b->b->a, iname, &base3)) return NULL;
        if (strcmp(body->list[1]->b->op, "*") == 0) sys = "gpu.mul";
        if (strcmp(body->list[1]->b->op, "-") == 0) sys = "gpu.sub";
        job = gpu_effect(sys, 4);
        job->args[0] = base2;
        job->args[1] = base3;
        job->args[2] = base;
        job->args[3] = nexpr;
    } else if (body->list[1] && body->list[1]->kind == OP_STORE &&
               body->list[1]->a && body->list[1]->a->kind == OP_REF &&
               op_is_alu(body->list[1]->b, "+") &&
               op_is_load(body->list[1]->b->a, body->list[1]->a->name) &&
               body->list[1]->b->b && body->list[1]->b->b->kind == OP_PEEK64 &&
               match_index_addr(body->list[1]->b->b->a, iname, &base)) {
        int found0 = 0;
        for (i = at - 1; i >= 0 && i >= at - 3; i--) {
            if (seq->list[i] && seq->list[i]->kind == OP_STORE && seq->list[i]->a &&
                seq->list[i]->a->kind == OP_REF &&
                strcmp(seq->list[i]->a->name, body->list[1]->a->name) == 0 &&
                op_is_lit(seq->list[i]->b, NULL) && seq->list[i]->b->ival == 0) {
                found0 = 1;
                break;
            }
        }
        if (!found0) return NULL;
        job = gpu_effect("gpu.sum", 2);
        job->args[0] = base;
        job->args[1] = nexpr;
        seti = store_var(iname, nexpr);
        out = new_op(OP_SEQ);
        add_item(out, store_var(body->list[1]->a->name, job));
        add_item(out, seti);
        return out;
    } else {
        return NULL;
    }
    seti = store_var(iname, nexpr);
    out = new_op(OP_SEQ);
    add_item(out, job);
    add_item(out, seti);
    return out;
}

static void gpu_lower_op(Op *o);

static void gpu_lower_seq(Op *seq) {
    int i;
    if (!seq || seq->kind != OP_SEQ) return;
    for (i = 0; i < seq->nlist; i++) {
        Op *rep;
        gpu_lower_op(seq->list[i]);
        rep = try_lower_loop(seq, i);
        if (rep) seq->list[i] = rep;
    }
}

static void gpu_lower_op(Op *o) {
    int i;
    if (!o) return;
    if (o->kind == OP_SEQ) {
        gpu_lower_seq(o);
        return;
    }
    gpu_lower_op(o->a);
    gpu_lower_op(o->b);
    gpu_lower_op(o->c);
    for (i = 0; i < o->nlist; i++) gpu_lower_op(o->list[i]);
    for (i = 0; i < o->nargs; i++) gpu_lower_op(o->args[i]);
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
        if (P->items[i]->kind == ST_GUI) {
            if (g_nons >= g_ons_cap) {
                g_ons_cap = g_ons_cap ? g_ons_cap * 2 : 16;
                g_ons = realloc(g_ons, (size_t)g_ons_cap * sizeof(*g_ons));
                if (!g_ons) die("out of memory");
            }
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
    gpu_lower_op(root);
    return root;
}
