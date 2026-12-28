#include "wave.h"

#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <limits.h>

static void skip_nl(Lexer *L) {
    while (L->tok.kind == TK_NL) lex_next(L);
}

static int is_kw(Lexer *L, const char *s) {
    return L->tok.kind == TK_IDENT && strcmp(L->tok.text, s) == 0;
}

static void expect(Lexer *L, TokKind k, const char *what) {
    if (L->tok.kind != k) die("line %d: expected %s", L->tok.line, what);
    lex_next(L);
}

static void end_stmt(Lexer *L) {
    if (L->tok.kind == TK_NL || L->tok.kind == TK_EOF || L->tok.kind == TK_RBRACE) return;
    die("line %d: expected end of statement", L->tok.line);
}

typedef struct StructDef StructDef;
typedef struct OpGroup OpGroup;
static OpGroup *opgroup_find(const char *name);
static int opgroup_count(const char *name);

static StructDef *struct_find(const char *name);
static int struct_member(const char *sname, const char *field, int64_t *out, int line);
static Expr *parse_expr(Lexer *L);
static void skip_nl(Lexer *L);

static Expr *new_ex(ExKind k, int line) {
    Expr *e = xmalloc(sizeof(Expr));
    e->kind = k;
    e->line = line;
    return e;
}

static void add_item(Expr *e, Expr *item) {
    if (e->nitems >= WAVE_MAX_ITEMS) die("line %d: too many items", e->line);
    e->items = realloc(e->items, (size_t)(e->nitems + 1) * sizeof(Expr *));
    if (!e->items) die("out of memory");
    e->items[e->nitems++] = item;
}

static Expr *parse_postfix(Lexer *L, Expr *e) {
    for (;;) {
        if (L->tok.kind == TK_LBRACK) {
            int line = L->tok.line;
            lex_next(L);
            Expr *n = new_ex(EX_INDEX, line);
            n->a = e;
            n->b = parse_expr(L);
            expect(L, TK_RBRACK, "]");
            e = n;
            continue;
        }
        if (L->tok.kind == TK_DOT) {
            int line = L->tok.line;
            lex_next(L);
            if (L->tok.kind != TK_IDENT) die("line %d: expected field name", line);
            char field[WAVE_MAX_NAME];
            strncpy(field, L->tok.text, WAVE_MAX_NAME - 1);
            field[WAVE_MAX_NAME - 1] = 0;
            lex_next(L);
            if (L->tok.kind == TK_LPAREN) {
                Expr *n = new_ex(EX_MCALL, line);
                n->a = e;
                strncpy(n->name, field, WAVE_MAX_NAME - 1);
                lex_next(L);
                if (L->tok.kind != TK_RPAREN) {
                    for (;;) {
                        if (n->nargs >= WAVE_MAX_ARGS) die("line %d: too many args", line);
                        n->args[n->nargs++] = parse_expr(L);
                        if (L->tok.kind == TK_COMMA) {
                            lex_next(L);
                            continue;
                        }
                        break;
                    }
                }
                expect(L, TK_RPAREN, ")");
                e = n;
                continue;
            }
            if (e->kind == EX_VAR && opgroup_find(e->name) && strcmp(field, "count") == 0) {
                Expr *n = new_ex(EX_INT, line);
                n->ival = opgroup_count(e->name);
                e = n;
                continue;
            }
            if (e->kind == EX_VAR && struct_find(e->name)) {
                int64_t mv;
                struct_member(e->name, field, &mv, line);
                Expr *n = new_ex(EX_INT, line);
                n->ival = mv;
                e = n;
                continue;
            }
            Expr *n = new_ex(EX_DOT, line);
            n->a = e;
            strncpy(n->name, field, WAVE_MAX_NAME - 1);
            e = n;
            continue;
        }
        break;
    }
    return e;
}

static int is_os_ns(const char *name) {
    return strcmp(name, "platform") == 0 || strcmp(name, "compat") == 0 ||
           strcmp(name, "bridge") == 0 || strcmp(name, "bare") == 0 ||
           strcmp(name, "fs") == 0 || strcmp(name, "sys") == 0 ||
           strcmp(name, "gl") == 0;
}


/* ---- Wave v2 Phase 1: compile-time const table ---- */
static char (*g_consts)[WAVE_MAX_NAME];
static int64_t *g_const_vals;
static int *g_const_lines;
static int g_nconsts, g_consts_cap;
static Program *g_root;

static int const_find(const char *name, int64_t *out) {
    for (int i = 0; i < g_nconsts; i++) {
        if (strcmp(g_consts[i], name) == 0) {
            if (out) *out = g_const_vals[i];
            return 1;
        }
    }
    return 0;
}

static void const_add(const char *name, int64_t v, int line) {
    if (g_nconsts >= g_consts_cap) {
        g_consts_cap = g_consts_cap ? g_consts_cap * 2 : 32;
        g_consts = realloc(g_consts, (size_t)g_consts_cap * sizeof(*g_consts));
        g_const_vals = realloc(g_const_vals, (size_t)g_consts_cap * sizeof(*g_const_vals));
        g_const_lines = realloc(g_const_lines, (size_t)g_consts_cap * sizeof(*g_const_lines));
        if (!g_consts || !g_const_vals || !g_const_lines) die("out of memory");
    }
    strncpy(g_consts[g_nconsts], name, WAVE_MAX_NAME - 1);
    g_consts[g_nconsts][WAVE_MAX_NAME - 1] = 0;
    g_const_vals[g_nconsts] = v;
    g_const_lines[g_nconsts] = line;
    g_nconsts++;
}

static Expr *parse_primary(Lexer *L) {
    Token t = L->tok;
    if (t.kind == TK_INT) {
        Expr *e = new_ex(EX_INT, t.line);
        e->ival = t.ival;
        lex_next(L);
        return e;
    }
    if (t.kind == TK_FLOAT) {
        Expr *e = new_ex(EX_FLOAT, t.line);
        e->fval = t.fval;
        lex_next(L);
        return e;
    }
    if (t.kind == TK_STR) {
        Expr *e = new_ex(EX_STR, t.line);
        e->str = t.str;
        e->ival = t.ival;
        lex_next(L);
        return e;
    }
    if (t.kind == TK_LBRACK) {
        Expr *e = new_ex(EX_ARRAY, t.line);
        lex_next(L);
        skip_nl(L);
        if (L->tok.kind != TK_RBRACK) {
            for (;;) {
                add_item(e, parse_expr(L));
                skip_nl(L);
                if (L->tok.kind == TK_COMMA) {
                    lex_next(L);
                    skip_nl(L);
                    continue;
                }
                break;
            }
        }
        expect(L, TK_RBRACK, "]");
        return e;
    }
    if (t.kind == TK_LBRACE) {
        Expr *e = new_ex(EX_OBJECT, t.line);
        lex_next(L);
        skip_nl(L);
        if (L->tok.kind != TK_RBRACE) {
            for (;;) {
                if (L->tok.kind != TK_IDENT) die("line %d: expected object key", L->tok.line);
                if (e->nitems >= WAVE_MAX_ITEMS) die("line %d: too many fields", e->line);
                strncpy(e->keys[e->nitems], L->tok.text, WAVE_MAX_NAME - 1);
                lex_next(L);
                if (L->tok.kind == TK_COLON) lex_next(L);
                add_item(e, parse_expr(L));
                skip_nl(L);
                if (L->tok.kind == TK_COMMA) {
                    lex_next(L);
                    skip_nl(L);
                    continue;
                }
                break;
            }
        }
        expect(L, TK_RBRACE, "}");
        return e;
    }
    if (t.kind == TK_LPAREN) {
        lex_next(L);
        Expr *e = parse_expr(L);
        expect(L, TK_RPAREN, ")");
        return e;
    }
    if (t.kind == TK_IDENT) {
        char name[WAVE_MAX_NAME];
        strncpy(name, t.text, WAVE_MAX_NAME - 1);
        int line = t.line;
        lex_next(L);
        if (strcmp(name, "syscall") == 0 && L->tok.kind == TK_DOT) {
            lex_next(L);
            if (L->tok.kind != TK_IDENT) die("line %d: expected syscall name", line);
            Expr *e = new_ex(EX_CALL, line);
            snprintf(e->name, WAVE_MAX_NAME, "syscall.%s", L->tok.text);
            lex_next(L);
            expect(L, TK_LPAREN, "(");
            if (L->tok.kind != TK_RPAREN) {
                for (;;) {
                    if (e->nargs >= WAVE_MAX_ARGS) die("line %d: too many args", line);
                    if (L->tok.kind == TK_STR) {
                        Expr *s = new_ex(EX_STR, L->tok.line);
                        s->str = L->tok.str;
                        s->ival = L->tok.ival;
                        e->args[e->nargs++] = s;
                        lex_next(L);
                    } else {
                        e->args[e->nargs++] = parse_expr(L);
                    }
                    if (L->tok.kind == TK_COMMA) {
                        lex_next(L);
                        continue;
                    }
                    break;
                }
            }
            expect(L, TK_RPAREN, ")");
            return e;
        }
        if (strcmp(name, "peek") == 0 && L->tok.kind == TK_LPAREN) {
            lex_next(L);
            Expr *e = new_ex(EX_PEEK, line);
            e->a = parse_expr(L);
            expect(L, TK_RPAREN, ")");
            return e;
        }
        if (strcmp(name, "peek32") == 0 && L->tok.kind == TK_LPAREN) {
            lex_next(L);
            Expr *e = new_ex(EX_PEEK32, line);
            e->a = parse_expr(L);
            expect(L, TK_RPAREN, ")");
            return e;
        }
        if (strcmp(name, "peek64") == 0 && L->tok.kind == TK_LPAREN) {
            lex_next(L);
            Expr *e = new_ex(EX_PEEK64, line);
            e->a = parse_expr(L);
            expect(L, TK_RPAREN, ")");
            return e;
        }
        if (strcmp(name, "tile") == 0 && L->tok.kind == TK_DOT) {
            lex_next(L);
            if (L->tok.kind != TK_IDENT) die("line %d: expected tile name", line);
            Expr *e = new_ex(EX_CALL, line);
            snprintf(e->name, WAVE_MAX_NAME, "tile.%s", L->tok.text);
            lex_next(L);
            expect(L, TK_LPAREN, "(");
            if (L->tok.kind != TK_RPAREN) {
                for (;;) {
                    if (e->nargs >= WAVE_MAX_ARGS) die("line %d: too many args", line);
                    e->args[e->nargs++] = parse_expr(L);
                    if (L->tok.kind == TK_COMMA) {
                        lex_next(L);
                        continue;
                    }
                    break;
                }
            }
            expect(L, TK_RPAREN, ")");
            return e;
        }
        if (strcmp(name, "fate") == 0 && L->tok.kind == TK_DOT) {
            lex_next(L);
            if (L->tok.kind != TK_IDENT) die("line %d: expected fate name", line);
            Expr *e = new_ex(EX_CALL, line);
            snprintf(e->name, WAVE_MAX_NAME, "fate.%s", L->tok.text);
            lex_next(L);
            if (L->tok.kind == TK_LPAREN) {
                lex_next(L);
                if (L->tok.kind != TK_RPAREN) {
                    for (;;) {
                        if (e->nargs >= WAVE_MAX_ARGS) die("line %d: too many args", line);
                        e->args[e->nargs++] = parse_expr(L);
                        if (L->tok.kind == TK_COMMA) {
                            lex_next(L);
                            continue;
                        }
                        break;
                    }
                }
                expect(L, TK_RPAREN, ")");
            }
            return e;
        }
        if (strcmp(name, "db") == 0 && L->tok.kind == TK_DOT) {
            lex_next(L);
            if (L->tok.kind != TK_IDENT) die("line %d: expected db name", line);
            Expr *e = new_ex(EX_CALL, line);
            snprintf(e->name, WAVE_MAX_NAME, "db.%s", L->tok.text);
            lex_next(L);
            if (L->tok.kind == TK_LPAREN) {
                lex_next(L);
                if (L->tok.kind != TK_RPAREN) {
                    for (;;) {
                        if (e->nargs >= WAVE_MAX_ARGS) die("line %d: too many args", line);
                        e->args[e->nargs++] = parse_expr(L);
                        if (L->tok.kind == TK_COMMA) {
                            lex_next(L);
                            continue;
                        }
                        break;
                    }
                }
                expect(L, TK_RPAREN, ")");
            }
            return e;
        }
        if (strcmp(name, "db") == 0 && L->tok.kind == TK_LPAREN) {
            lex_next(L);
            Expr *e = new_ex(EX_CALL, line);
            strcpy(e->name, "db.create");
            if (L->tok.kind != TK_RPAREN) {
                for (;;) {
                    if (e->nargs >= WAVE_MAX_ARGS) die("line %d: too many args", line);
                    e->args[e->nargs++] = parse_expr(L);
                    if (L->tok.kind == TK_COMMA) {
                        lex_next(L);
                        continue;
                    }
                    break;
                }
            }
            expect(L, TK_RPAREN, ")");
            return e;
        }
        if (is_os_ns(name) && L->tok.kind == TK_DOT) {
            lex_next(L);
            if (L->tok.kind != TK_IDENT) die("line %d: expected os name", line);
            Expr *e = new_ex(EX_CALL, line);
            snprintf(e->name, WAVE_MAX_NAME, "%s.%s", name, L->tok.text);
            lex_next(L);
            if (L->tok.kind == TK_LPAREN) {
                lex_next(L);
                if (L->tok.kind != TK_RPAREN) {
                    for (;;) {
                        if (e->nargs >= WAVE_MAX_ARGS) die("line %d: too many args", line);
                        e->args[e->nargs++] = parse_expr(L);
                        if (L->tok.kind == TK_COMMA) {
                            lex_next(L);
                            continue;
                        }
                        break;
                    }
                }
                expect(L, TK_RPAREN, ")");
            }
            return e;
        }
        if (strcmp(name, "gpu") == 0 && L->tok.kind == TK_DOT) {
            lex_next(L);
            if (L->tok.kind != TK_IDENT) die("line %d: expected gpu name", line);
            Expr *e = new_ex(EX_CALL, line);
            snprintf(e->name, WAVE_MAX_NAME, "gpu.%s", L->tok.text);
            lex_next(L);
            expect(L, TK_LPAREN, "(");
            if (L->tok.kind != TK_RPAREN) {
                for (;;) {
                    if (e->nargs >= WAVE_MAX_ARGS) die("line %d: too many args", line);
                    e->args[e->nargs++] = parse_expr(L);
                    if (L->tok.kind == TK_COMMA) {
                        lex_next(L);
                        continue;
                    }
                    break;
                }
            }
            expect(L, TK_RPAREN, ")");
            return e;
        }
        if (L->tok.kind == TK_LPAREN) {
            lex_next(L);
            Expr *e = new_ex(EX_CALL, line);
            strncpy(e->name, name, WAVE_MAX_NAME - 1);
            if (L->tok.kind != TK_RPAREN) {
                for (;;) {
                    if (e->nargs >= WAVE_MAX_ARGS) die("line %d: too many args", line);
                    e->args[e->nargs++] = parse_expr(L);
                    if (L->tok.kind == TK_COMMA) {
                        lex_next(L);
                        continue;
                    }
                    break;
                }
            }
            expect(L, TK_RPAREN, ")");
            return e;
        }
        int64_t cv;
        if (const_find(name, &cv)) {
            Expr *e = new_ex(EX_INT, line);
            e->ival = cv;
            return e;
        }
        Expr *e = new_ex(EX_VAR, line);
        strncpy(e->name, name, WAVE_MAX_NAME - 1);
        return e;
    }
    die("line %d: expected expression", t.line);
    return NULL;
}

static Expr *parse_unary(Lexer *L) {
    if (L->tok.kind == TK_MINUS) {
        int line = L->tok.line;
        lex_next(L);
        Expr *e = new_ex(EX_UNARY, line);
        strcpy(e->op, "-");
        e->a = parse_unary(L);
        return e;
    }
    return parse_postfix(L, parse_primary(L));
}

static Expr *parse_mul(Lexer *L) {
    Expr *e = parse_unary(L);
    while (L->tok.kind == TK_STAR || L->tok.kind == TK_SLASH || L->tok.kind == TK_PERCENT) {
        Expr *n = new_ex(EX_BIN, L->tok.line);
        n->op[0] = L->tok.kind == TK_STAR ? '*' : (L->tok.kind == TK_SLASH ? '/' : '%');
        lex_next(L);
        n->a = e;
        n->b = parse_unary(L);
        e = n;
    }
    return e;
}

static Expr *parse_add(Lexer *L) {
    Expr *e = parse_mul(L);
    while (L->tok.kind == TK_PLUS || L->tok.kind == TK_MINUS) {
        Expr *n = new_ex(EX_BIN, L->tok.line);
        n->op[0] = L->tok.kind == TK_PLUS ? '+' : '-';
        lex_next(L);
        n->a = e;
        n->b = parse_mul(L);
        e = n;
    }
    return e;
}

static Expr *parse_shift(Lexer *L) {
    Expr *e = parse_add(L);
    while (L->tok.kind == TK_SHL || L->tok.kind == TK_SHR) {
        Expr *n = new_ex(EX_BIN, L->tok.line);
        strcpy(n->op, L->tok.kind == TK_SHL ? "<<" : ">>");
        lex_next(L);
        n->a = e;
        n->b = parse_add(L);
        e = n;
    }
    return e;
}

static Expr *parse_cmp(Lexer *L) {
    Expr *e = parse_shift(L);
    while (L->tok.kind == TK_EQEQ || L->tok.kind == TK_NE || L->tok.kind == TK_LT ||
           L->tok.kind == TK_GT || L->tok.kind == TK_LE || L->tok.kind == TK_GE) {
        Expr *n = new_ex(EX_BIN, L->tok.line);
        if (L->tok.kind == TK_EQEQ) strcpy(n->op, "==");
        else if (L->tok.kind == TK_NE) strcpy(n->op, "!=");
        else if (L->tok.kind == TK_LT) strcpy(n->op, "<");
        else if (L->tok.kind == TK_GT) strcpy(n->op, ">");
        else if (L->tok.kind == TK_LE) strcpy(n->op, "<=");
        else strcpy(n->op, ">=");
        lex_next(L);
        n->a = e;
        n->b = parse_shift(L);
        e = n;
    }
    return e;
}

static Expr *parse_bitand(Lexer *L) {
    Expr *e = parse_cmp(L);
    while (L->tok.kind == TK_AMP) {
        Expr *n = new_ex(EX_BIN, L->tok.line);
        strcpy(n->op, "&");
        lex_next(L);
        n->a = e;
        n->b = parse_cmp(L);
        e = n;
    }
    return e;
}

static Expr *parse_bitxor(Lexer *L) {
    Expr *e = parse_bitand(L);
    while (L->tok.kind == TK_CARET) {
        Expr *n = new_ex(EX_BIN, L->tok.line);
        strcpy(n->op, "^");
        lex_next(L);
        n->a = e;
        n->b = parse_bitand(L);
        e = n;
    }
    return e;
}

static Expr *parse_bitor(Lexer *L) {
    Expr *e = parse_bitxor(L);
    while (L->tok.kind == TK_PIPE) {
        Expr *n = new_ex(EX_BIN, L->tok.line);
        strcpy(n->op, "|");
        lex_next(L);
        n->a = e;
        n->b = parse_bitxor(L);
        e = n;
    }
    return e;
}

static Expr *parse_and(Lexer *L) {
    Expr *e = parse_bitor(L);
    while (L->tok.kind == TK_AND) {
        Expr *n = new_ex(EX_BIN, L->tok.line);
        strcpy(n->op, "&&");
        lex_next(L);
        n->a = e;
        n->b = parse_bitor(L);
        e = n;
    }
    return e;
}

static Expr *parse_expr(Lexer *L) {
    Expr *e = parse_and(L);
    while (L->tok.kind == TK_OR) {
        Expr *n = new_ex(EX_BIN, L->tok.line);
        strcpy(n->op, "||");
        lex_next(L);
        n->a = e;
        n->b = parse_and(L);
        e = n;
    }
    return e;
}

static int is_reject(Lexer *L) {
    return is_kw(L, "blackhole") ||
           is_kw(L, "MeshBrain") || is_kw(L, "MultiNova") ||
           is_kw(L, "BaseForce") || is_kw(L, "TileQuattro");
}

static int is_lang_head(Lexer *L) {
    return is_kw(L, "db") || is_kw(L, "use") || is_kw(L, "keep") ||
           is_kw(L, "draw") || is_kw(L, "gui") || is_kw(L, "graphics") ||
           is_kw(L, "window") || is_kw(L, "component") || is_kw(L, "button") ||
           is_kw(L, "on") || is_kw(L, "layout") || is_kw(L, "shape") ||
           is_kw(L, "render") || is_kw(L, "save") || is_kw(L, "pixel") ||
           is_kw(L, "event") || is_kw(L, "gradient") || is_kw(L, "ui") ||
           is_kw(L, "platform") || is_kw(L, "compat") || is_kw(L, "bridge") ||
           is_kw(L, "bare") || is_kw(L, "fs") || is_kw(L, "sys") ||
           is_kw(L, "gl");
}

static void parse_call_args(Lexer *L, Stmt *s, int line, int names_as_str) {
    if (L->tok.kind == TK_LPAREN) {
        lex_next(L);
        if (L->tok.kind != TK_RPAREN) {
            for (;;) {
                if (s->nargs >= WAVE_MAX_ARGS) die("line %d: too many args", line);
                s->args[s->nargs++] = parse_expr(L);
                if (L->tok.kind == TK_COMMA) {
                    lex_next(L);
                    continue;
                }
                break;
            }
        }
        expect(L, TK_RPAREN, ")");
        return;
    }
    while (L->tok.kind != TK_NL && L->tok.kind != TK_EOF && L->tok.kind != TK_RBRACE) {
        if (s->nargs >= WAVE_MAX_ARGS) die("line %d: too many args", line);
        if (names_as_str && L->tok.kind == TK_IDENT) {
            Expr *e = new_ex(EX_STR, L->tok.line);
            e->str = xstrdup(L->tok.text);
            e->ival = (int64_t)strlen(L->tok.text);
            s->args[s->nargs++] = e;
            lex_next(L);
            continue;
        }
        s->args[s->nargs++] = parse_expr(L);
    }
}

static void parse_use_path(Lexer *L, Stmt *s) {
    int n = 0;
    s->path[0] = 0;
    if (L->tok.kind == TK_STR) {
        strncpy(s->path, L->tok.str, sizeof(s->path) - 1);
        lex_next(L);
        return;
    }
    if (L->tok.kind != TK_IDENT) die("line %d: expected use path", L->tok.line);
    while (L->tok.kind == TK_IDENT || L->tok.kind == TK_SLASH || L->tok.kind == TK_DOT) {
        const char *piece = L->tok.kind == TK_SLASH ? "/" : (L->tok.kind == TK_DOT ? "." : L->tok.text);
        int m = (int)strlen(piece);
        if (n + m >= (int)sizeof(s->path) - 1) die("line %d: use path too long", L->tok.line);
        memcpy(s->path + n, piece, (size_t)m);
        n += m;
        s->path[n] = 0;
        lex_next(L);
    }
}

static int is_lvalue(Expr *e) {
    return e && (e->kind == EX_VAR || e->kind == EX_INDEX || e->kind == EX_DOT);
}

static Stmt *new_st(StKind k, int line) {
    Stmt *s = xmalloc(sizeof(Stmt));
    s->kind = k;
    s->line = line;
    return s;
}

static void add_stmt(Program *P, Stmt *s) {
    if (P->n >= P->cap) {
        P->cap = P->cap ? P->cap * 2 : 16;
        P->items = realloc(P->items, (size_t)P->cap * sizeof(Stmt *));
        if (!P->items) die("out of memory");
    }
    P->items[P->n++] = s;
}

static Stmt **parse_block(Lexer *L, int *n) {
    expect(L, TK_LBRACE, "{");
    skip_nl(L);
    Stmt **items = NULL;
    int cap = 0;
    *n = 0;
    while (L->tok.kind != TK_RBRACE && L->tok.kind != TK_EOF) {
        Stmt *s = NULL;
        /* filled by parse_stmt via temporary program */
        Program tmp = {0};
        extern Stmt *parse_stmt(Lexer *L, Program *P);
        s = parse_stmt(L, &tmp);
        if (tmp.n) {
            if (*n >= cap) {
                cap = cap ? cap * 2 : 8;
                items = realloc(items, (size_t)cap * sizeof(Stmt *));
                if (!items) die("out of memory");
            }
            items[(*n)++] = tmp.items[0];
            free(tmp.items);
        }
        skip_nl(L);
    }
    expect(L, TK_RBRACE, "}");
    return items;
}

static double parse_field_val(Lexer *L) {
    double v;
    if (L->tok.kind == TK_FLOAT) v = L->tok.fval;
    else if (L->tok.kind == TK_INT) {
        if (L->tok.ival > 1 && L->tok.ival <= 1000) v = L->tok.ival / 1000.0;
        else v = (double)L->tok.ival;
    } else die("line %d: expected field value", L->tok.line);
    lex_next(L);
    if (v < 0) v = 0;
    if (v > 1) v = 1;
    return v;
}

Stmt *parse_stmt(Lexer *L, Program *P);

static void parse_fn_params(Lexer *L, Stmt *s) {
    if (L->tok.kind == TK_LPAREN) {
        lex_next(L);
        if (L->tok.kind != TK_RPAREN) {
            for (;;) {
                if (L->tok.kind != TK_IDENT) die("line %d: expected parameter", L->tok.line);
                if (s->nparams >= WAVE_MAX_ARGS) die("line %d: too many params", L->tok.line);
                strncpy(s->params[s->nparams++], L->tok.text, WAVE_MAX_NAME - 1);
                lex_next(L);
                if (L->tok.kind == TK_COMMA) {
                    lex_next(L);
                    continue;
                }
                break;
            }
        }
        expect(L, TK_RPAREN, ")");
        return;
    }
    while (L->tok.kind == TK_IDENT) {
        if (s->nparams >= WAVE_MAX_ARGS) die("line %d: too many params", L->tok.line);
        strncpy(s->params[s->nparams++], L->tok.text, WAVE_MAX_NAME - 1);
        lex_next(L);
    }
}

static Stmt *fn_find(Program *P, const char *name) {
    for (Stmt *f = P->fns; f; f = f->next_fn) {
        if (strcmp(f->name, name) == 0) return f;
    }
    return NULL;
}

static int same_params(Stmt *a, Stmt *b) {
    if (a->nparams != b->nparams) return 0;
    for (int i = 0; i < a->nparams; i++) {
        if (strcmp(a->params[i], b->params[i]) != 0) return 0;
    }
    return 1;
}

static void fn_add(Stmt *fn, Stmt *s) {
    fn->body = realloc(fn->body, (size_t)(fn->nbody + 1) * sizeof(Stmt *));
    if (!fn->body) die("out of memory");
    fn->body[fn->nbody++] = s;
}

static Stmt *parse_rule_clause(Lexer *L, int line) {
    if (L->tok.kind == TK_QUESTION) {
        lex_next(L);
        Stmt *w = new_st(ST_WHEN, line);
        w->a = parse_expr(L);
        if (L->tok.kind != TK_ARROW) die("line %d: expected ->", L->tok.line);
        lex_next(L);
        Stmt *r = new_st(ST_RET, line);
        r->a = parse_expr(L);
        w->body = xmalloc(sizeof(Stmt *));
        w->body[0] = r;
        w->nbody = 1;
        return w;
    }
    if (L->tok.kind == TK_ARROW) {
        lex_next(L);
        Stmt *r = new_st(ST_RET, line);
        r->a = parse_expr(L);
        return r;
    }
    die("line %d: expected rule", line);
    return NULL;
}

static void parse_unified(Lexer *L, Program *P, Stmt *s) {
    lex_next(L);
    skip_nl(L);
    expect(L, TK_LBRACE, "{");
    skip_nl(L);
    s->field = P->field;
    while (L->tok.kind != TK_RBRACE && L->tok.kind != TK_EOF) {
        if (L->tok.kind != TK_IDENT) die("line %d: expected i/e/r", L->tok.line);
        char key[WAVE_MAX_NAME];
        strncpy(key, L->tok.text, WAVE_MAX_NAME - 1);
        lex_next(L);
        if (L->tok.kind == TK_COLON) lex_next(L);
        double v = parse_field_val(L);
        if (strcmp(key, "i") == 0 || strcmp(key, "information_density") == 0) s->field.i = v;
        else if (strcmp(key, "e") == 0 || strcmp(key, "entropy_gradient") == 0) s->field.e = v;
        else if (strcmp(key, "r") == 0 || strcmp(key, "relation_strength") == 0) s->field.r = v;
        else die("line %d: unknown unified key %s", L->tok.line, key);
        skip_nl(L);
    }
    expect(L, TK_RBRACE, "}");
    P->field = s->field;
}



/* ---- Wave v2 Phase 2: compile-time struct layouts ---- */
typedef struct {
    char name[WAVE_MAX_NAME];
    int64_t offset;
} StructField;

typedef struct StructDef {
    char name[WAVE_MAX_NAME];
    int line;
    int64_t size;
    StructField *fields;
    int nfields, fields_cap;
} StructDef;

static StructDef *g_structs;
static int g_nstructs, g_structs_cap;

static StructDef *struct_find(const char *name) {
    for (int i = 0; i < g_nstructs; i++) {
        if (strcmp(g_structs[i].name, name) == 0) return &g_structs[i];
    }
    return NULL;
}

static int struct_member(const char *sname, const char *field, int64_t *out, int line) {
    StructDef *st = struct_find(sname);
    if (!st) return 0;
    if (strcmp(field, "size") == 0) {
        if (out) *out = st->size;
        return 1;
    }
    for (int i = 0; i < st->nfields; i++) {
        if (strcmp(st->fields[i].name, field) == 0) {
            if (out) *out = st->fields[i].offset;
            return 1;
        }
    }
    die("%s: unknown field '%s' of struct '%s'", wave_where(line), field, sname);
    return 0;
}

static int scalar_size(const char *t) {
    if (strcmp(t, "u8") == 0 || strcmp(t, "i8") == 0 || strcmp(t, "byte") == 0) return 1;
    if (strcmp(t, "u16") == 0 || strcmp(t, "i16") == 0) return 2;
    if (strcmp(t, "u32") == 0 || strcmp(t, "i32") == 0) return 4;
    if (strcmp(t, "u64") == 0 || strcmp(t, "i64") == 0 || strcmp(t, "int") == 0) return 8;
    return 0;
}

static void struct_add_field(StructDef *st, const char *name, int64_t offset, int line) {
    for (int i = 0; i < st->nfields; i++) {
        if (strcmp(st->fields[i].name, name) == 0)
            die("%s: duplicate field '%s' in struct '%s'", wave_where(line), name, st->name);
    }
    if (strcmp(name, "size") == 0)
        die("%s: field 'size' is reserved in struct '%s'", wave_where(line), st->name);
    if (st->nfields >= st->fields_cap) {
        st->fields_cap = st->fields_cap ? st->fields_cap * 2 : 8;
        st->fields = realloc(st->fields, (size_t)st->fields_cap * sizeof(StructField));
        if (!st->fields) die("out of memory");
    }
    strncpy(st->fields[st->nfields].name, name, WAVE_MAX_NAME - 1);
    st->fields[st->nfields].name[WAVE_MAX_NAME - 1] = 0;
    st->fields[st->nfields].offset = offset;
    st->nfields++;
}

/* ---- Wave v2 Phase 1: compile-time const expressions ---- */
static int64_t ce_or(Lexer *L);

static int64_t ce_primary(Lexer *L) {
    Token t = L->tok;
    if (t.kind == TK_INT) {
        lex_next(L);
        return t.ival;
    }
    if (t.kind == TK_LPAREN) {
        lex_next(L);
        int64_t v = ce_or(L);
        expect(L, TK_RPAREN, ") in const expression");
        return v;
    }
    if (t.kind == TK_IDENT) {
        int64_t v;
        char name[WAVE_MAX_NAME];
        strncpy(name, t.text, WAVE_MAX_NAME - 1);
        name[WAVE_MAX_NAME - 1] = 0;
        lex_next(L);
        if (L->tok.kind == TK_DOT && opgroup_find(name)) {
            lex_next(L);
            if (L->tok.kind != TK_IDENT || strcmp(L->tok.text, "count") != 0)
                die("%s: unknown opgroup symbol '%s.%s'", wave_where(t.line), name, L->tok.kind == TK_IDENT ? L->tok.text : "?");
            v = opgroup_count(name);
            lex_next(L);
            return v;
        }
        if (L->tok.kind == TK_DOT && struct_find(name)) {
            lex_next(L);
            if (L->tok.kind != TK_IDENT) die("%s: expected field name of struct '%s'", wave_where(t.line), name);
            struct_member(name, L->tok.text, &v, L->tok.line);
            lex_next(L);
            return v;
        }
        if (!const_find(name, &v))
            die("%s: const expression uses '%s', which is not an integer literal or a previously defined const", wave_where(t.line), name);
        return v;
    }
    die("%s: expected integer constant expression", wave_where(t.line));
    return 0;
}

static int64_t ce_unary(Lexer *L) {
    if (L->tok.kind == TK_MINUS) {
        lex_next(L);
        uint64_t v = (uint64_t)ce_unary(L);
        return (int64_t)(0u - v);
    }
    if (L->tok.kind == TK_PLUS) {
        lex_next(L);
        return ce_unary(L);
    }
    return ce_primary(L);
}

static int64_t ce_mul(Lexer *L) {
    int64_t v = ce_unary(L);
    while (L->tok.kind == TK_STAR || L->tok.kind == TK_SLASH || L->tok.kind == TK_PERCENT) {
        TokKind k = L->tok.kind;
        int line = L->tok.line;
        lex_next(L);
        int64_t r = ce_unary(L);
        if (k == TK_STAR) {
            v = (int64_t)((uint64_t)v * (uint64_t)r);
        } else {
            if (r == 0) die("%s: division by zero in const expression", wave_where(line));
            if (v == (-9223372036854775807LL - 1) && r == -1) v = (k == TK_SLASH) ? (-9223372036854775807LL - 1) : 0;
            else v = (k == TK_SLASH) ? v / r : v % r;
        }
    }
    return v;
}

static int64_t ce_add(Lexer *L) {
    int64_t v = ce_mul(L);
    while (L->tok.kind == TK_PLUS || L->tok.kind == TK_MINUS) {
        int sub = L->tok.kind == TK_MINUS;
        lex_next(L);
        int64_t r = ce_mul(L);
        v = sub ? (int64_t)((uint64_t)v - (uint64_t)r) : (int64_t)((uint64_t)v + (uint64_t)r);
    }
    return v;
}

static int64_t ce_shift(Lexer *L) {
    int64_t v = ce_add(L);
    while (L->tok.kind == TK_SHL || L->tok.kind == TK_SHR) {
        int left = L->tok.kind == TK_SHL;
        lex_next(L);
        int64_t r = ce_add(L);
        unsigned sh = (unsigned)((uint64_t)r & 63u);
        v = left ? (int64_t)((uint64_t)v << sh) : (int64_t)((uint64_t)v >> sh);
    }
    return v;
}

static int64_t ce_cmp(Lexer *L) {
    int64_t v = ce_shift(L);
    while (L->tok.kind == TK_EQEQ || L->tok.kind == TK_NE || L->tok.kind == TK_LT ||
           L->tok.kind == TK_GT || L->tok.kind == TK_LE || L->tok.kind == TK_GE) {
        TokKind k = L->tok.kind;
        lex_next(L);
        int64_t r = ce_shift(L);
        if (k == TK_EQEQ) v = v == r;
        else if (k == TK_NE) v = v != r;
        else if (k == TK_LT) v = v < r;
        else if (k == TK_GT) v = v > r;
        else if (k == TK_LE) v = v <= r;
        else v = v >= r;
    }
    return v;
}

static int64_t ce_and(Lexer *L) {
    int64_t v = ce_cmp(L);
    while (L->tok.kind == TK_AMP) {
        lex_next(L);
        v = v & ce_cmp(L);
    }
    return v;
}

static int64_t ce_xor(Lexer *L) {
    int64_t v = ce_and(L);
    while (L->tok.kind == TK_CARET) {
        lex_next(L);
        v = v ^ ce_and(L);
    }
    return v;
}

static int64_t ce_or(Lexer *L) {
    int64_t v = ce_xor(L);
    while (L->tok.kind == TK_PIPE) {
        lex_next(L);
        v = v | ce_xor(L);
    }
    return v;
}

/* ---- Wave v2 Phase 1: compile-time safety diagnostics ---- */
typedef struct { const char *name; int line; const char *kind; } TopName;
static TopName *g_tops;
static int g_ntops, g_tops_cap;

static void top_add(const char *name, int line, const char *kind) {
    if (!name || !name[0]) return;
    if (g_ntops >= g_tops_cap) {
        g_tops_cap = g_tops_cap ? g_tops_cap * 2 : 256;
        g_tops = realloc(g_tops, (size_t)g_tops_cap * sizeof(*g_tops));
        if (!g_tops) die("out of memory");
    }
    g_tops[g_ntops].name = name;
    g_tops[g_ntops].line = line;
    g_tops[g_ntops].kind = kind;
    g_ntops++;
}

static void collect_tops(Stmt **items, int n) {
    for (int i = 0; i < n; i++) {
        Stmt *s = items[i];
        if (!s) continue;
        switch (s->kind) {
        case ST_FN:
            break;
        case ST_BUF:
            top_add(s->name, s->line, "buf");
            break;
        case ST_DB:
            top_add(s->name, s->line, "db");
            break;
        case ST_SET:
            if (s->c && s->c->kind == EX_VAR) top_add(s->c->name, s->line, "global variable");
            break;
        case ST_ASSIGN:
            top_add(s->name, s->line, "global variable");
            break;
        case ST_PIPE:
            if (s->name[0]) top_add(s->name, s->line, "global variable");
            break;
        default:
            break;
        }
        if (s->kind != ST_FN) {
            collect_tops(s->body, s->nbody);
            collect_tops(s->other, s->nother);
        }
    }
}

static const TopName *top_find(const char *name) {
    for (int i = 0; i < g_ntops; i++) {
        if (strcmp(g_tops[i].name, name) == 0) return &g_tops[i];
    }
    return NULL;
}

static void check_symbols(Program *P) {
    g_ntops = 0;
    collect_tops(P->items, P->n);
    for (int i = 0; i < g_nconsts; i++) {
        const TopName *t = top_find(g_consts[i]);
        if (t) {
            die("%s: const '%s' collides with %s '%s' declared at %s",
                wave_where(g_const_lines[i]), g_consts[i], t->kind, t->name, wave_where(t->line));
        }
    }
    for (int i = 0; i < g_nstructs; i++) {
        const TopName *t = top_find(g_structs[i].name);
        if (t) {
            die("%s: struct '%s' collides with %s '%s' declared at %s",
                wave_where(g_structs[i].line), g_structs[i].name, t->kind, t->name, wave_where(t->line));
        }
    }
    for (Stmt *f = P->fns; f; f = f->next_fn) {
        for (int i = 0; i < f->nparams; i++) {
            if (const_find(f->params[i], NULL)) {
                die("%s: parameter '%s' of function '%s' collides with const '%s'",
                    wave_where(f->line), f->params[i], f->name, f->params[i]);
            }
        }
        const TopName *t = top_find(f->name);
        if (t) {
            die("%s: function '%s' collides with %s '%s' declared at %s",
                wave_where(f->line), f->name, t->kind, t->name, wave_where(t->line));
        }
        if (struct_find(f->name)) {
            die("%s: function '%s' collides with struct '%s'",
                wave_where(f->line), f->name, f->name);
        }
        for (int i = 0; i < g_nconsts; i++) {
            if (strcmp(g_consts[i], f->name) == 0) {
                die("%s: function '%s' collides with const '%s' declared at %s",
                    wave_where(f->line), f->name, f->name, wave_where(g_const_lines[i]));
            }
        }
    }
}

static void parse_const_decl(Lexer *L, Program *P) {
    int line = L->tok.line;
    lex_next(L);
    if (L->tok.kind != TK_IDENT) die("%s: expected const name", wave_where(line));
    char name[WAVE_MAX_NAME];
    strncpy(name, L->tok.text, WAVE_MAX_NAME - 1);
    name[WAVE_MAX_NAME - 1] = 0;
    int nline = L->tok.line;
    lex_next(L);
    if (L->tok.kind != TK_EQ) die("%s: expected = in const declaration of '%s'", wave_where(L->tok.line), name);
    lex_next(L);
    if (const_find(name, NULL)) die("%s: const '%s' is already defined", wave_where(nline), name);
    if (struct_find(name)) die("%s: const '%s' collides with struct '%s'", wave_where(nline), name, name);
    if (fn_find(P, name)) die("%s: const '%s' collides with function '%s'", wave_where(nline), name, name);
    if (g_root) {
        g_ntops = 0;
        collect_tops(g_root->items, g_root->n);
        const TopName *t = top_find(name);
        if (t) die("%s: const '%s' collides with %s '%s' declared at %s", wave_where(nline), name, t->kind, t->name, wave_where(t->line));
    }
    int64_t v = ce_or(L);
    const_add(name, v, nline);
    end_stmt(L);
}


static void parse_struct_decl(Lexer *L, Program *P) {
    int line = L->tok.line;
    lex_next(L);
    if (L->tok.kind != TK_IDENT) die("%s: expected struct name", wave_where(line));
    char name[WAVE_MAX_NAME];
    strncpy(name, L->tok.text, WAVE_MAX_NAME - 1);
    name[WAVE_MAX_NAME - 1] = 0;
    int nline = L->tok.line;
    lex_next(L);
    if (struct_find(name)) die("%s: duplicate struct '%s'", wave_where(nline), name);
    if (const_find(name, NULL)) die("%s: struct '%s' collides with const '%s'", wave_where(nline), name, name);
    if (fn_find(P, name)) die("%s: struct '%s' collides with function '%s'", wave_where(nline), name, name);
    if (g_root) {
        g_ntops = 0;
        collect_tops(g_root->items, g_root->n);
        const TopName *t = top_find(name);
        if (t) die("%s: struct '%s' collides with %s '%s' declared at %s", wave_where(nline), name, t->kind, t->name, wave_where(t->line));
    }
    if (L->tok.kind != TK_LBRACE) die("%s: expected { in struct '%s'", wave_where(L->tok.line), name);
    lex_next(L);

    if (g_nstructs >= g_structs_cap) {
        g_structs_cap = g_structs_cap ? g_structs_cap * 2 : 16;
        g_structs = realloc(g_structs, (size_t)g_structs_cap * sizeof(StructDef));
        if (!g_structs) die("out of memory");
    }
    StructDef *st = &g_structs[g_nstructs++];
    memset(st, 0, sizeof(*st));
    strncpy(st->name, name, WAVE_MAX_NAME - 1);
    st->line = nline;

    for (;;) {
        while (L->tok.kind == TK_NL || L->tok.kind == TK_COMMA || L->tok.kind == TK_SEMI) lex_next(L);
        if (L->tok.kind == TK_RBRACE) break;
        if (L->tok.kind != TK_IDENT) die("%s: expected field name in struct '%s'", wave_where(L->tok.line), name);
        char fname[WAVE_MAX_NAME];
        strncpy(fname, L->tok.text, WAVE_MAX_NAME - 1);
        fname[WAVE_MAX_NAME - 1] = 0;
        int fline = L->tok.line;
        lex_next(L);
        if (L->tok.kind != TK_COLON) die("%s: expected : after field '%s'", wave_where(L->tok.line), fname);
        lex_next(L);
        if (L->tok.kind != TK_IDENT) die("%s: expected field type for '%s'", wave_where(L->tok.line), fname);
        char tname[WAVE_MAX_NAME];
        strncpy(tname, L->tok.text, WAVE_MAX_NAME - 1);
        tname[WAVE_MAX_NAME - 1] = 0;
        int tline = L->tok.line;
        lex_next(L);
        int64_t elem = scalar_size(tname);
        if (!elem) {
            StructDef *nested = struct_find(tname);
            if (!nested) die("%s: unknown field type '%s'", wave_where(tline), tname);
            elem = nested->size;
        }
        int64_t count = 1;
        if (L->tok.kind == TK_LBRACK) {
            lex_next(L);
            count = ce_or(L);
            if (count <= 0) die("%s: non-positive array length for field '%s'", wave_where(fline), fname);
            expect(L, TK_RBRACK, "]");
        }
        if (elem > 0 && count > (INT64_MAX / elem)) die("%s: struct field '%s' is too large", wave_where(fline), fname);
        struct_add_field(st, fname, st->size, fline);
        st->size += elem * count;
    }
    expect(L, TK_RBRACE, "}");
    end_stmt(L);
}


/* ---- Wave v2 Phase 3: opgroup table ---- */
typedef struct OpGroup {
    char name[WAVE_MAX_NAME];
    int line;
    char variants[WAVE_MAX_ITEMS][WAVE_MAX_NAME];
    int nvariants;
    char params[WAVE_MAX_ARGS][WAVE_MAX_NAME];
    int nparams;
} OpGroup;

static OpGroup *g_groups;
static int g_ngroups, g_groups_cap;


static int opgroup_count(const char *name) {
    OpGroup *g = opgroup_find(name);
    return g ? g->nvariants : 0;
}
static OpGroup *opgroup_find(const char *name) {
    for (int i = 0; i < g_ngroups; i++) {
        if (strcmp(g_groups[i].name, name) == 0) return &g_groups[i];
    }
    return NULL;
}

static Stmt *make_var(const char *name, int line) {
    Expr *e = new_ex(EX_VAR, line);
    strncpy(e->name, name, WAVE_MAX_NAME - 1);
    return NULL;
}

static Expr *ex_var(const char *name, int line) {
    Expr *e = new_ex(EX_VAR, line);
    strncpy(e->name, name, WAVE_MAX_NAME - 1);
    return e;
}

static Expr *ex_call(const char *name, int line, const char **args, int nargs) {
    Expr *e = new_ex(EX_CALL, line);
    strncpy(e->name, name, WAVE_MAX_NAME - 1);
    for (int i = 0; i < nargs; i++) e->args[e->nargs++] = ex_var(args[i], line);
    return e;
}

static void add_body(Stmt *fn, Stmt *s) {
    fn->body = realloc(fn->body, (size_t)(fn->nbody + 1) * sizeof(Stmt *));
    if (!fn->body) die("out of memory");
    fn->body[fn->nbody++] = s;
}

static Stmt *make_fn(const char *name, int line) {
    Stmt *fn = new_st(ST_FN, line);
    strncpy(fn->name, name, WAVE_MAX_NAME - 1);
    return fn;
}

static void register_fn(Program *P, Stmt *fn) {
    fn->next_fn = P->fns;
    P->fns = fn;
    add_stmt(P, fn);
}

Stmt *parse_stmt(Lexer *L, Program *P) {
    skip_nl(L);
    int line = L->tok.line;
    if (is_kw(L, "const")) {
        parse_const_decl(L, P);
        return NULL;
    }
    if (is_kw(L, "struct")) {
        parse_struct_decl(L, P);
        return NULL;
    }
    if (is_kw(L, "opgroup")) {
        int gline = L->tok.line;
        lex_next(L);
        if (L->tok.kind != TK_IDENT) die("%s: expected opgroup name", wave_where(gline));
        char name[WAVE_MAX_NAME];
        strncpy(name, L->tok.text, WAVE_MAX_NAME - 1);
        name[WAVE_MAX_NAME - 1] = 0;
        int nline = L->tok.line;
        lex_next(L);
        if (opgroup_find(name)) die("%s: duplicate opgroup '%s'", wave_where(nline), name);
        if (struct_find(name)) die("%s: opgroup '%s' collides with struct '%s'", wave_where(nline), name, name);
        if (const_find(name, NULL)) die("%s: opgroup '%s' collides with const '%s'", wave_where(nline), name, name);
        if (fn_find(P, name)) die("%s: opgroup '%s' collides with function '%s'", wave_where(nline), name, name);
        if (g_ngroups >= g_groups_cap) {
            g_groups_cap = g_groups_cap ? g_groups_cap * 2 : 8;
            g_groups = realloc(g_groups, (size_t)g_groups_cap * sizeof(OpGroup));
            if (!g_groups) die("out of memory");
        }
        OpGroup *g = &g_groups[g_ngroups++];
        memset(g, 0, sizeof(*g));
        strncpy(g->name, name, WAVE_MAX_NAME - 1);
        g->line = nline;
        if (L->tok.kind == TK_LPAREN) {
            lex_next(L);
            if (L->tok.kind != TK_RPAREN) {
                for (;;) {
                    if (L->tok.kind != TK_IDENT) die("%s: expected opgroup parameter", wave_where(L->tok.line));
                    if (g->nparams >= WAVE_MAX_ARGS - 1) die("%s: too many opgroup parameters", wave_where(L->tok.line));
                    strncpy(g->params[g->nparams++], L->tok.text, WAVE_MAX_NAME - 1);
                    lex_next(L);
                    if (L->tok.kind == TK_COMMA) { lex_next(L); continue; }
                    break;
                }
            }
            expect(L, TK_RPAREN, ")");
        }
        expect(L, TK_LBRACE, "{");
        for (;;) {
            while (L->tok.kind == TK_NL || L->tok.kind == TK_COMMA || L->tok.kind == TK_SEMI) lex_next(L);
            if (L->tok.kind == TK_RBRACE) break;
            if (L->tok.kind != TK_IDENT) die("%s: expected variant name in opgroup '%s'", wave_where(L->tok.line), name);
            if (g->nvariants >= WAVE_MAX_ITEMS) die("%s: too many opgroup variants", wave_where(L->tok.line));
            strncpy(g->variants[g->nvariants++], L->tok.text, WAVE_MAX_NAME - 1);
            lex_next(L);
        }
        expect(L, TK_RBRACE, "}");
        if (g->nvariants < 1) die("%s: empty opgroup '%s'", wave_where(nline), name);
        end_stmt(L);
        return NULL;
    }

    if (is_kw(L, "unified")) {
        Stmt *s = new_st(ST_UNIFIED, line);
        parse_unified(L, P, s);
        add_stmt(P, s);
        end_stmt(L);
        return s;
    }
    if (is_kw(L, "gpu")) {
        lex_next(L);
        if (is_kw(L, "on") || is_kw(L, "off")) {
            Stmt *s = new_st(ST_GPU, line);
            s->fate_on = is_kw(L, "on");
            lex_next(L);
            add_stmt(P, s);
            end_stmt(L);
            return s;
        }
        expect(L, TK_DOT, ".");
        if (L->tok.kind != TK_IDENT) die("line %d: expected gpu name", line);
        if (strcmp(L->tok.text, "rule") == 0) {
            lex_next(L);
            Stmt *s = new_st(ST_GPURULE, line);
            strncpy(s->sys, "add", sizeof(s->sys) - 1);
            s->size = 256;
            while (L->tok.kind == TK_IDENT || L->tok.kind == TK_INT) {
                if (L->tok.kind == TK_IDENT && strcmp(L->tok.text, "op") == 0) {
                    lex_next(L);
                    if (L->tok.kind != TK_IDENT) die("line %d: expected gpu op", line);
                    strncpy(s->sys, L->tok.text, sizeof(s->sys) - 1);
                    lex_next(L);
                    continue;
                }
                if (L->tok.kind == TK_IDENT && strcmp(L->tok.text, "size") == 0) {
                    lex_next(L);
                    if (L->tok.kind != TK_INT) die("line %d: expected gpu size", line);
                    s->size = L->tok.ival;
                    lex_next(L);
                    continue;
                }
                if (L->tok.kind == TK_IDENT) {
                    if (strcmp(L->tok.text, "orbital") == 0) s->rules |= 1u << 0;
                    else if (strcmp(L->tok.text, "entropy") == 0) s->rules |= 1u << 1;
                    else if (strcmp(L->tok.text, "tension") == 0) s->rules |= 1u << 2;
                    else if (strcmp(L->tok.text, "connection") == 0) s->rules |= 1u << 3;
                    else if (strcmp(L->tok.text, "boundary") == 0) s->rules |= 1u << 4;
                    else if (strcmp(L->tok.text, "memory") == 0) s->rules |= 1u << 5;
                    else if (strcmp(L->tok.text, "evolution") == 0) s->rules |= 1u << 6;
                    else if (strcmp(L->tok.text, "gravitational") == 0) s->rules |= 1u << 7;
                    else die("line %d: unknown gpu rule %s", line, L->tok.text);
                    lex_next(L);
                    continue;
                }
                break;
            }
            if (s->rules == 0) die("line %d: gpu.rule needs a rule name", line);
            add_stmt(P, s);
            end_stmt(L);
            return s;
        }
        Stmt *s = new_st(ST_CALL, line);
        snprintf(s->name, WAVE_MAX_NAME, "gpu.%s", L->tok.text);
        lex_next(L);
        if (L->tok.kind == TK_LPAREN) {
            lex_next(L);
            if (L->tok.kind != TK_RPAREN) {
                for (;;) {
                    if (s->nargs >= WAVE_MAX_ARGS) die("line %d: too many gpu args", line);
                    s->args[s->nargs++] = parse_expr(L);
                    if (L->tok.kind == TK_COMMA) {
                        lex_next(L);
                        continue;
                    }
                    break;
                }
            }
            expect(L, TK_RPAREN, ")");
        } else {
            while (L->tok.kind != TK_NL && L->tok.kind != TK_EOF && L->tok.kind != TK_RBRACE) {
                if (s->nargs >= WAVE_MAX_ARGS) die("line %d: too many gpu args", line);
                s->args[s->nargs++] = parse_expr(L);
            }
        }
        add_stmt(P, s);
        end_stmt(L);
        return s;
    }
    if (is_kw(L, "poke32")) {
        lex_next(L);
        expect(L, TK_LPAREN, "(");
        Stmt *s = new_st(ST_POKE32, line);
        s->a = parse_expr(L);
        expect(L, TK_COMMA, ",");
        s->b = parse_expr(L);
        expect(L, TK_RPAREN, ")");
        add_stmt(P, s);
        end_stmt(L);
        return s;
    }
    if (is_kw(L, "poke64")) {
        lex_next(L);
        expect(L, TK_LPAREN, "(");
        Stmt *s = new_st(ST_POKE64, line);
        s->a = parse_expr(L);
        expect(L, TK_COMMA, ",");
        s->b = parse_expr(L);
        expect(L, TK_RPAREN, ")");
        add_stmt(P, s);
        end_stmt(L);
        return s;
    }
    if (is_kw(L, "limit")) {
        lex_next(L);
        Stmt *s = new_st(ST_LIMIT, line);
        if (L->tok.kind != TK_INT) die("line %d: expected limit value", line);
        s->size = L->tok.ival;
        lex_next(L);
        add_stmt(P, s);
        end_stmt(L);
        return s;
    }

    if (is_kw(L, "fate")) {
        Lexer look = *L;
        lex_next(&look);
        if (look.tok.kind == TK_LBRACE) {
            lex_next(L);
            lex_next(L);
            Stmt *s = new_st(ST_FATE_SCOPE, line);
            s->fate_prefer = -1;
            skip_nl(L);
            for (;;) {
                if (!(is_kw(L, "prefer") || is_kw(L, "limit") || is_kw(L, "observe") || is_kw(L, "field"))) break;
                Lexer d = *L;
                lex_next(&d);
                if (d.tok.kind != TK_LPAREN) break;
                char dir[WAVE_MAX_NAME];
                strncpy(dir, L->tok.text, WAVE_MAX_NAME - 1);
                dir[WAVE_MAX_NAME - 1] = 0;
                int dline = L->tok.line;
                lex_next(L);
                lex_next(L);
                if (strcmp(dir, "prefer") == 0) {
                    if (L->tok.kind != TK_IDENT) die("%s: expected prefer argument", wave_where(dline));
                    if (strcmp(L->tok.text, "speed") == 0) s->fate_prefer = 0;
                    else if (strcmp(L->tok.text, "quality") == 0) s->fate_prefer = 1;
                    else if (strcmp(L->tok.text, "size") == 0) s->fate_prefer = 2;
                    else if (strcmp(L->tok.text, "balanced") == 0) s->fate_prefer = 3;
                    else die("%s: bad prefer argument '%s'", wave_where(L->tok.line), L->tok.text);
                    lex_next(L);
                    s->fate_flags |= 1;
                } else if (strcmp(dir, "limit") == 0) {
                    s->size = ce_or(L);
                    s->fate_flags |= 2;
                } else if (strcmp(dir, "observe") == 0) {
                    s->observe = ce_or(L);
                    s->fate_flags |= 4;
                } else {
                    s->field.i = (double)ce_or(L);
                    expect(L, TK_COMMA, ",");
                    s->field.e = (double)ce_or(L);
                    expect(L, TK_COMMA, ",");
                    s->field.r = (double)ce_or(L);
                    s->fate_flags |= 8;
                }
                expect(L, TK_RPAREN, ")");
                end_stmt(L);
                skip_nl(L);
            }
            while (L->tok.kind != TK_RBRACE && L->tok.kind != TK_EOF) {
                Program tmp = {0};
                Stmt *st = parse_stmt(L, &tmp);
                (void)st;
                if (tmp.n) {
                    s->body = realloc(s->body, (size_t)(s->nbody + 1) * sizeof(Stmt *));
                    if (!s->body) die("out of memory");
                    s->body[s->nbody++] = tmp.items[0];
                    free(tmp.items);
                }
                skip_nl(L);
            }
            expect(L, TK_RBRACE, "}");
            add_stmt(P, s);
            return s;
        }
    }
    if (is_kw(L, "fate")) {
        Lexer look = *L;
        lex_next(&look);
        if (look.tok.kind != TK_DOT) {
            lex_next(L);
            Stmt *s = new_st(ST_FATE, line);
            if (is_kw(L, "on")) s->fate_on = 1;
            else if (is_kw(L, "off")) s->fate_on = 0;
            else die("line %d: expected fate on/off", line);
            lex_next(L);
            P->fate_on = s->fate_on;
            add_stmt(P, s);
            end_stmt(L);
            return s;
        }
    }
    if (is_kw(L, "fn")) {
        lex_next(L);
        if (L->tok.kind != TK_IDENT) die("line %d: expected function name", line);
        Stmt *s = new_st(ST_FN, line);
        strncpy(s->name, L->tok.text, WAVE_MAX_NAME - 1);
        lex_next(L);
        parse_fn_params(L, s);
        if (L->tok.kind == TK_QUESTION || L->tok.kind == TK_ARROW) {
            Stmt *clause = parse_rule_clause(L, line);
            Stmt *old = fn_find(P, s->name);
            if (old) {
                if (old->size != 1) die("line %d: function already defined", line);
                if (!same_params(old, s)) die("line %d: rule parameters differ", line);
                if (old->nbody && old->body[old->nbody - 1]->kind == ST_RET) {
                    die("line %d: rule after default result", line);
                }
                fn_add(old, clause);
                free(s);
                end_stmt(L);
                return old;
            }
            s->size = 1;
            fn_add(s, clause);
            s->next_fn = P->fns;
            P->fns = s;
            add_stmt(P, s);
            end_stmt(L);
            return s;
        }
        s->body = parse_block(L, &s->nbody);
        {
            Stmt *dup = fn_find(P, s->name);
            if (dup) {
                die("%s: duplicate function '%s' (already defined at %s)", wave_where(line), s->name, wave_where(dup->line));
            }
        }
        s->next_fn = P->fns;
        P->fns = s;
        add_stmt(P, s);
        return s;
    }
    if (L->tok.kind == TK_QUESTION) {
        Stmt *s = parse_rule_clause(L, line);
        if (s->kind != ST_WHEN) die("line %d: expected ? condition -> result", line);
        add_stmt(P, s);
        end_stmt(L);
        return s;
    }
    if (is_kw(L, "when")) {
        lex_next(L);
        Stmt *s = new_st(ST_WHEN, line);
        s->a = parse_expr(L);
        s->body = parse_block(L, &s->nbody);
        skip_nl(L);
        if (is_kw(L, "otherwise")) {
            lex_next(L);
            s->other = parse_block(L, &s->nother);
        }
        add_stmt(P, s);
        return s;
    }
    if (is_kw(L, "loop")) {
        lex_next(L);
        Stmt *s = new_st(ST_LOOP, line);
        s->body = parse_block(L, &s->nbody);
        add_stmt(P, s);
        return s;
    }
    if (is_kw(L, "break")) {
        lex_next(L);
        Stmt *s = new_st(ST_BREAK, line);
        add_stmt(P, s);
        end_stmt(L);
        return s;
    }
    if (L->tok.kind == TK_ARROW || is_kw(L, "return")) {
        lex_next(L);
        Stmt *s = new_st(ST_RET, line);
        s->a = parse_expr(L);
        add_stmt(P, s);
        end_stmt(L);
        return s;
    }
    if (is_kw(L, "out")) {
        lex_next(L);
        Expr *e = parse_expr(L);
        Stmt *s;
        if (e->kind == EX_STR) {
            s = new_st(ST_OUT_STR, line);
            strncpy(s->path, e->str, sizeof(s->path) - 1);
            s->a = e;
        } else {
            s = new_st(ST_OUT_EXPR, line);
            s->a = e;
        }
        add_stmt(P, s);
        end_stmt(L);
        return s;
    }
    if (is_kw(L, "emit")) {
        lex_next(L);
        Stmt *s = new_st(ST_EMIT, line);
        s->a = parse_expr(L);
        add_stmt(P, s);
        end_stmt(L);
        return s;
    }
    if (is_kw(L, "byte")) {
        lex_next(L);
        expect(L, TK_LPAREN, "(");
        Stmt *s = new_st(ST_BYTE, line);
        s->a = parse_expr(L);
        expect(L, TK_RPAREN, ")");
        add_stmt(P, s);
        end_stmt(L);
        return s;
    }
    if (is_kw(L, "buf")) {
        lex_next(L);
        if (L->tok.kind != TK_IDENT) die("line %d: expected buf name", line);
        Stmt *s = new_st(ST_BUF, line);
        strncpy(s->name, L->tok.text, WAVE_MAX_NAME - 1);
        lex_next(L);
        if (L->tok.kind == TK_INT || L->tok.kind == TK_IDENT || L->tok.kind == TK_LPAREN || L->tok.kind == TK_MINUS) {
            s->size = ce_or(L);
        } else {
            die("line %d: expected buf size", line);
        }
        if (const_find(s->name, NULL)) die("%s: buf '%s' collides with const '%s'", wave_where(line), s->name, s->name);
        if (struct_find(s->name)) die("%s: buf '%s' collides with struct '%s'", wave_where(line), s->name, s->name);
        add_stmt(P, s);
        end_stmt(L);
        return s;
    }
    if (is_kw(L, "peek")) {
        lex_next(L);
        expect(L, TK_LPAREN, "(");
        Stmt *s = new_st(ST_PEEK, line);
        s->a = parse_expr(L);
        expect(L, TK_RPAREN, ")");
        add_stmt(P, s);
        end_stmt(L);
        return s;
    }
    if (is_kw(L, "poke")) {
        lex_next(L);
        expect(L, TK_LPAREN, "(");
        Stmt *s = new_st(ST_POKE, line);
        s->a = parse_expr(L);
        expect(L, TK_COMMA, ",");
        s->b = parse_expr(L);
        expect(L, TK_RPAREN, ")");
        add_stmt(P, s);
        end_stmt(L);
        return s;
    }
    if (is_kw(L, "syscall")) {
        lex_next(L);
        expect(L, TK_DOT, ".");
        if (L->tok.kind != TK_IDENT) die("line %d: expected syscall name", line);
        Stmt *s = new_st(ST_SYSCALL, line);
        strncpy(s->sys, L->tok.text, sizeof(s->sys) - 1);
        lex_next(L);
        expect(L, TK_LPAREN, "(");
        if (L->tok.kind == TK_STR) {
            s->a = new_ex(EX_STR, line);
            s->a->str = L->tok.str;
            s->a->ival = L->tok.ival;
            lex_next(L);
            s->args[s->nargs++] = s->a;
        }
        while (L->tok.kind != TK_RPAREN && L->tok.kind != TK_EOF) {
            if (s->nargs && L->tok.kind == TK_COMMA) lex_next(L);
            if (L->tok.kind == TK_RPAREN) break;
            if (s->nargs >= WAVE_MAX_ARGS) die("line %d: too many syscall args", line);
            s->args[s->nargs++] = parse_expr(L);
        }
        expect(L, TK_RPAREN, ")");
        add_stmt(P, s);
        end_stmt(L);
        return s;
    }
    if (is_kw(L, "use")) {
        Stmt *s = new_st(ST_USE, line);
        lex_next(L);
        parse_use_path(L, s);
        add_stmt(P, s);
        end_stmt(L);
        return s;
    }
    if (is_kw(L, "db")) {
        lex_next(L);
        if (L->tok.kind == TK_DOT || L->tok.kind == TK_LPAREN) {
            Stmt *s = new_st(ST_CALL, line);
            if (L->tok.kind == TK_DOT) {
                lex_next(L);
                if (L->tok.kind != TK_IDENT) die("line %d: expected db name", line);
                snprintf(s->name, WAVE_MAX_NAME, "db.%s", L->tok.text);
                lex_next(L);
            } else {
                strcpy(s->name, "db.create");
            }
            parse_call_args(L, s, line, 0);
            add_stmt(P, s);
            end_stmt(L);
            return s;
        }
        if (L->tok.kind != TK_IDENT) die("line %d: expected container name", line);
        Stmt *s = new_st(ST_DB, line);
        strncpy(s->name, L->tok.text, WAVE_MAX_NAME - 1);
        lex_next(L);
        if (is_kw(L, "hint")) {
            lex_next(L);
            if (L->tok.kind == TK_EQ) lex_next(L);
            if (s->nargs >= WAVE_MAX_ARGS) die("line %d: too many args", line);
            s->args[s->nargs++] = parse_expr(L);
        }
        add_stmt(P, s);
        end_stmt(L);
        return s;
    }
    if (is_kw(L, "keep")) {
        lex_next(L);
        if (L->tok.kind == TK_DOT) {
            Stmt *s = new_st(ST_CALL, line);
            lex_next(L);
            if (L->tok.kind != TK_IDENT) die("line %d: expected keep name", line);
            snprintf(s->name, WAVE_MAX_NAME, "keep.%s", L->tok.text);
            lex_next(L);
            parse_call_args(L, s, line, 0);
            add_stmt(P, s);
            end_stmt(L);
            return s;
        }
        Stmt *s = new_st(ST_KEEP, line);
        add_stmt(P, s);
        end_stmt(L);
        return s;
    }
    if (is_kw(L, "on")) {
        Stmt *s = new_st(ST_GUI, line);
        lex_next(L);
        expect(L, TK_DOT, ".");
        if (L->tok.kind != TK_IDENT) die("line %d: expected event name", line);
        snprintf(s->sys, sizeof(s->sys), "on.%s", L->tok.text);
        lex_next(L);
        if (L->tok.kind == TK_IDENT) {
            strncpy(s->name, L->tok.text, WAVE_MAX_NAME - 1);
            lex_next(L);
        } else if (L->tok.kind == TK_STR) {
            strncpy(s->name, L->tok.str, WAVE_MAX_NAME - 1);
            lex_next(L);
        }
        s->body = parse_block(L, &s->nbody);
        add_stmt(P, s);
        return s;
    }
    if (is_lang_head(L)) {
        Lexer look = *L;
        lex_next(&look);
        if (look.tok.kind == TK_EQ) {
            /* identifier assignment, not a language statement */
        } else {
        Stmt *s = new_st(ST_DRAW, line);
        strncpy(s->sys, L->tok.text, sizeof(s->sys) - 1);
        lex_next(L);
        if (L->tok.kind == TK_DOT) {
            lex_next(L);
            if (L->tok.kind != TK_IDENT) die("line %d: expected language name", line);
            snprintf(s->sys, sizeof(s->sys), "%s.%s", s->sys, L->tok.text);
            lex_next(L);
        }
        parse_call_args(L, s, line, strstr(s->sys, "button") != NULL || strcmp(s->sys, "button") == 0);
        add_stmt(P, s);
        end_stmt(L);
        return s;
        }
    }
    if (is_reject(L)) {
        die("line %d: %s is not in Stage 0", line, L->tok.text);
    }
    if (L->tok.kind == TK_IDENT) {
        Expr *left = parse_expr(L);
        if (L->tok.kind == TK_EQ) {
            if (!is_lvalue(left)) die("line %d: invalid assignment target", line);
            lex_next(L);
            Stmt *s = new_st(ST_SET, line);
            s->c = left;
            s->a = parse_expr(L);
            if (left->kind == EX_VAR) strncpy(s->name, left->name, WAVE_MAX_NAME - 1);
            add_stmt(P, s);
            end_stmt(L);
            return s;
        }
        if (L->tok.kind == TK_ARROW) {
            Stmt *s = new_st(ST_PIPE, line);
            s->a = left;
            if (left->kind == EX_VAR) strncpy(s->name, left->name, WAVE_MAX_NAME - 1);
            while (L->tok.kind == TK_ARROW) {
                lex_next(L);
                if (L->tok.kind != TK_IDENT) die("line %d: expected pipeline stage", line);
                if (s->nparams >= WAVE_MAX_ARGS) die("line %d: too many pipeline stages", line);
                strncpy(s->params[s->nparams++], L->tok.text, WAVE_MAX_NAME - 1);
                lex_next(L);
                if (L->tok.kind == TK_LPAREN) {
                    lex_next(L);
                    expect(L, TK_RPAREN, ")");
                }
            }
            add_stmt(P, s);
            end_stmt(L);
            return s;
        }
        if (left->kind == EX_CALL) {
            Stmt *s = new_st(ST_CALL, line);
            strncpy(s->name, left->name, WAVE_MAX_NAME - 1);
            s->nargs = left->nargs;
            for (int i = 0; i < left->nargs; i++) s->args[i] = left->args[i];
            add_stmt(P, s);
            end_stmt(L);
            return s;
        }
        if (left->kind == EX_MCALL) {
            Stmt *s = new_st(ST_CALL, line);
            s->a = left->a;
            strncpy(s->name, left->name, WAVE_MAX_NAME - 1);
            s->nargs = left->nargs;
            for (int i = 0; i < left->nargs; i++) s->args[i] = left->args[i];
            add_stmt(P, s);
            end_stmt(L);
            return s;
        }
        if (left->kind == EX_PEEK) {
            Stmt *s = new_st(ST_PEEK, line);
            s->a = left->a;
            add_stmt(P, s);
            end_stmt(L);
            return s;
        }
        die("line %d: unexpected identifier %s", line, left->name);
    }
    die("line %d: unexpected statement", line);
    return NULL;
}


static void finish_opgroups(Program *P) {
    for (int gi = 0; gi < g_ngroups; gi++) {
        OpGroup *g = &g_groups[gi];
        for (int v = 0; v < g->nvariants; v++) {
            if (!fn_find(P, g->variants[v]))
                die("%s: opgroup '%s' variant '%s' is not a defined function", wave_where(g->line), g->name, g->variants[v]);
        }
        char sel[WAVE_MAX_NAME];
        snprintf(sel, sizeof(sel), "%s_select", g->name);
        if (fn_find(P, g->name)) die("%s: opgroup '%s' collides with function '%s'", wave_where(g->line), g->name, g->name);
        if (fn_find(P, sel)) die("%s: generated function '%s' collides with an existing function", wave_where(g->line), sel);
        if (const_find(g->name, NULL) || struct_find(g->name))
            die("%s: opgroup '%s' collides with an existing symbol", wave_where(g->line), g->name);

        Stmt *fs = make_fn(sel, g->line);
        strncpy(fs->params[fs->nparams++], "idx", WAVE_MAX_NAME - 1);
        for (int i = 0; i < g->nparams; i++) strncpy(fs->params[fs->nparams++], g->params[i], WAVE_MAX_NAME - 1);
        const char *args[WAVE_MAX_ARGS];
        for (int i = 0; i < g->nparams; i++) args[i] = g->params[i];
        for (int v = 0; v < g->nvariants; v++) {
            Stmt *w = new_st(ST_WHEN, g->line);
            Expr *cmp = new_ex(EX_BIN, g->line);
            strcpy(cmp->op, "==");
            cmp->a = ex_var("idx", g->line);
            cmp->b = new_ex(EX_INT, g->line);
            cmp->b->ival = v;
            w->a = cmp;
            Stmt *ret = new_st(ST_RET, g->line);
            ret->a = ex_call(g->variants[v], g->line, args, g->nparams);
            w->body = xmalloc(sizeof(Stmt *));
            w->body[0] = ret;
            w->nbody = 1;
            add_body(fs, w);
        }
        Stmt *def = new_st(ST_RET, g->line);
        def->a = ex_call(g->variants[0], g->line, args, g->nparams);
        add_body(fs, def);
        register_fn(P, fs);

        Stmt *fn = make_fn(g->name, g->line);
        for (int i = 0; i < g->nparams; i++) strncpy(fn->params[fn->nparams++], g->params[i], WAVE_MAX_NAME - 1);
        Stmt *ret = new_st(ST_RET, g->line);
        Expr *call = new_ex(EX_CALL, g->line);
        strncpy(call->name, sel, WAVE_MAX_NAME - 1);
        call->args[call->nargs++] = new_ex(EX_INT, g->line);
        call->args[0]->ival = 0;
        for (int i = 0; i < g->nparams; i++) call->args[call->nargs++] = ex_var(g->params[i], g->line);
        ret->a = call;
        add_body(fn, ret);
        register_fn(P, fn);
    }
}

Program *parse_program(Lexer *L) {
    Program *P = xmalloc(sizeof(Program));
    g_root = P;
    g_nconsts = 0;
    g_nstructs = 0;
    g_ngroups = 0;
    P->field.i = P->field.e = P->field.r = 0.5;
    P->fate_on = 1;
    skip_nl(L);
    while (L->tok.kind != TK_EOF) {
        parse_stmt(L, P);
        skip_nl(L);
    }
    check_symbols(P);
    finish_opgroups(P);
    return P;
}
