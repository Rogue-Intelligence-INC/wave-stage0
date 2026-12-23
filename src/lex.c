#include "wave.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

void die(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    exit(1);
}

void *xmalloc(size_t n) {
    void *p = calloc(1, n);
    if (!p) die("out of memory");
    return p;
}

char *xstrdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = xmalloc(n);
    memcpy(p, s, n);
    return p;
}

static int peekc(Lexer *L) {
    return L->pos < L->len ? (unsigned char)L->src[L->pos] : 0;
}

static int getc_(Lexer *L) {
    if (L->pos >= L->len) return 0;
    int c = (unsigned char)L->src[L->pos++];
    if (c == '\n') L->line++;
    return c;
}

static void skip_space(Lexer *L) {
    for (;;) {
        int c = peekc(L);
        if (c == ' ' || c == '\t' || c == '\r') {
            getc_(L);
            continue;
        }
        if (c == '#') {
            while (peekc(L) && peekc(L) != '\n') getc_(L);
            continue;
        }
        break;
    }
}

static void read_string(Lexer *L, Token *t) {
    getc_(L);
    char buf[4096];
    int n = 0;
    while (peekc(L) && peekc(L) != '"') {
        int c = getc_(L);
        if (c == '\\') {
            int e = getc_(L);
            if (e == 'n') c = '\n';
            else if (e == 't') c = '\t';
            else if (e == 'r') c = '\r';
            else if (e == '\\' || e == '"') c = e;
            else if (e == 'x') {
                int h1 = getc_(L), h2 = getc_(L);
                int v = 0;
                if (isxdigit(h1)) v = (isdigit(h1) ? h1 - '0' : (tolower(h1) - 'a' + 10)) << 4;
                if (isxdigit(h2)) v |= isdigit(h2) ? h2 - '0' : (tolower(h2) - 'a' + 10);
                c = v;
            } else {
                c = e;
            }
        }
        if (n < (int)sizeof(buf) - 1) buf[n++] = (char)c;
    }
    if (peekc(L) != '"') die("line %d: unterminated string", L->line);
    getc_(L);
    buf[n] = 0;
    t->kind = TK_STR;
    t->str = xmalloc((size_t)n + 1);
    memcpy(t->str, buf, (size_t)n + 1);
    t->ival = n;
}

void lex_init(Lexer *L, const char *src, size_t len) {
    memset(L, 0, sizeof(*L));
    L->src = src;
    L->len = len;
    L->line = 1;
    lex_next(L);
}

void lex_next(Lexer *L) {
    Token *t = &L->tok;
    memset(t, 0, sizeof(*t));
    skip_space(L);
    t->line = L->line;
    int c = peekc(L);
    if (!c) {
        t->kind = TK_EOF;
        return;
    }
    if (c == '\n') {
        getc_(L);
        t->kind = TK_NL;
        return;
    }
    if (isalpha(c) || c == '_') {
        int n = 0;
        while (isalnum(peekc(L)) || peekc(L) == '_') {
            if (n < WAVE_MAX_NAME - 1) t->text[n++] = (char)getc_(L);
            else getc_(L);
        }
        t->text[n] = 0;
        t->kind = TK_IDENT;
        return;
    }
    if (isdigit(c)) {
        int64_t v = 0;
        if (c == '0' && (L->pos + 1 < L->len) && (L->src[L->pos + 1] == 'x' || L->src[L->pos + 1] == 'X')) {
            getc_(L); getc_(L);
            if (!isxdigit(peekc(L))) die("line %d: bad hex", L->line);
            while (isxdigit(peekc(L))) {
                int h = getc_(L);
                v = v * 16 + (isdigit(h) ? h - '0' : (tolower(h) - 'a' + 10));
            }
        } else {
            while (isdigit(peekc(L))) v = v * 10 + (getc_(L) - '0');
            if (peekc(L) == '.') {
                getc_(L);
                double f = (double)v;
                double place = 0.1;
                while (isdigit(peekc(L))) {
                    f += (getc_(L) - '0') * place;
                    place *= 0.1;
                }
                t->kind = TK_FLOAT;
                t->fval = f;
                t->ival = (int64_t)f;
                return;
            }
        }
        t->kind = TK_INT;
        t->ival = v;
        return;
    }
    if (c == '"') {
        read_string(L, t);
        return;
    }
    getc_(L);
    switch (c) {
    case '+': t->kind = TK_PLUS; return;
    case '*': t->kind = TK_STAR; return;
    case '/': t->kind = TK_SLASH; return;
    case '%': t->kind = TK_PERCENT; return;
    case '(': t->kind = TK_LPAREN; return;
    case ')': t->kind = TK_RPAREN; return;
    case '[': t->kind = TK_LBRACK; return;
    case ']': t->kind = TK_RBRACK; return;
    case '{': t->kind = TK_LBRACE; return;
    case '}': t->kind = TK_RBRACE; return;
    case ',': t->kind = TK_COMMA; return;
    case ':': t->kind = TK_COLON; return;
    case '.': t->kind = TK_DOT; return;
    case '?': t->kind = TK_QUESTION; return;
    case '-':
        if (peekc(L) == '>') {
            getc_(L);
            t->kind = TK_ARROW;
        } else {
            t->kind = TK_MINUS;
        }
        return;
    case '=':
        if (peekc(L) == '=') {
            getc_(L);
            t->kind = TK_EQEQ;
        } else {
            t->kind = TK_EQ;
        }
        return;
    case '!':
        if (peekc(L) == '=') {
            getc_(L);
            t->kind = TK_NE;
            return;
        }
        die("line %d: expected !=", L->line);
    case '<':
        if (peekc(L) == '=') {
            getc_(L);
            t->kind = TK_LE;
        } else t->kind = TK_LT;
        return;
    case '>':
        if (peekc(L) == '=') {
            getc_(L);
            t->kind = TK_GE;
        } else t->kind = TK_GT;
        return;
    case '&':
        if (peekc(L) == '&') {
            getc_(L);
            t->kind = TK_AND;
            return;
        }
        die("line %d: expected &&", L->line);
    case '|':
        if (peekc(L) == '|') {
            getc_(L);
            t->kind = TK_OR;
            return;
        }
        die("line %d: expected ||", L->line);
    default:
        die("line %d: unexpected character '%c'", L->line, c);
    }
}
