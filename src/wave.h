#ifndef WAVE_H
#define WAVE_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define WAVE_MEM_SIZE   (1u << 20)
#define WAVE_CODE_BASE  0x401000ull
/* Keep a 10 MiB code window [0x401000,0xE00000) on a 2 MiB huge-page boundary before Wave linear memory. */
#define WAVE_MEM_BASE   0xE00000ull
#define WAVE_OS_RESERVE 0x4000
#define WAVE_FILE_HDR   16
#define WAVE_FILE_VER   4
#define WAVE_MAX_NAME   64
#define WAVE_MAX_ARGS   8
#define WAVE_MAX_ITEMS  64

#define TY_INT   0
#define TY_FLOAT 1
#define TY_STR   2
#define TY_ARR   3
#define TY_OBJ   4

typedef struct {
    double i, e, r;
} Field;

typedef enum {
    TK_EOF, TK_NL, TK_IDENT, TK_INT, TK_FLOAT, TK_STR,
    TK_PLUS, TK_MINUS, TK_STAR, TK_SLASH, TK_PERCENT,
    TK_EQ, TK_EQEQ, TK_NE, TK_LT, TK_GT, TK_LE, TK_GE,
    TK_AND, TK_OR, TK_AMP, TK_PIPE, TK_CARET, TK_SHL, TK_SHR,
    TK_LPAREN, TK_RPAREN, TK_LBRACK, TK_RBRACK,
    TK_LBRACE, TK_RBRACE, TK_COMMA, TK_COLON, TK_ARROW,
    TK_DOT, TK_QUESTION, TK_SEMI
} TokKind;

typedef struct {
    TokKind kind;
    char text[WAVE_MAX_NAME];
    int64_t ival;
    double fval;
    char *str;
    int line;
} Token;

typedef struct Lexer {
    const char *src;
    size_t len, pos;
    int line;
    Token tok;
} Lexer;

typedef enum {
    EX_INT, EX_FLOAT, EX_STR, EX_VAR, EX_INDEX, EX_DOT, EX_CALL, EX_MCALL, EX_PEEK, EX_PEEK32, EX_PEEK64,
    EX_UNARY, EX_BIN, EX_ARRAY, EX_OBJECT
} ExKind;

typedef struct Expr Expr;
struct Expr {
    ExKind kind;
    int line;
    int64_t ival;
    double fval;
    char name[WAVE_MAX_NAME];
    char *str;
    char op[4];
    Expr *a, *b;
    Expr *args[WAVE_MAX_ARGS];
    int nargs;
    Expr **items;
    int nitems;
    char keys[WAVE_MAX_ITEMS][WAVE_MAX_NAME];
};

typedef enum {
    ST_ASSIGN, ST_INDEX_ASSIGN, ST_FIELD_ASSIGN, ST_OUT_STR, ST_OUT_EXPR, ST_BYTE,
    ST_BUF, ST_POKE, ST_POKE32, ST_PEEK, ST_WHEN, ST_LOOP, ST_BREAK, ST_RET,
    ST_FN, ST_CALL, ST_UNIFIED, ST_FATE, ST_SYSCALL, ST_SET, ST_EMIT,
    ST_GPU, ST_GPURULE, ST_POKE64, ST_LIMIT, ST_FATE_SCOPE,
    ST_DB, ST_USE, ST_KEEP, ST_DRAW, ST_PIPE, ST_GUI
} StKind;

typedef struct Stmt Stmt;
struct Stmt {
    StKind kind;
    int line;
    char name[WAVE_MAX_NAME];
    char path[256];
    Expr *a, *b, *c;
    Stmt **body, **other;
    int nbody, nother;
    char params[WAVE_MAX_ARGS][WAVE_MAX_NAME];
    int nparams;
    int64_t size;
    Field field;
    int fate_on;
    uint32_t rules;
    char sys[32];
    Expr *args[WAVE_MAX_ARGS];
    int nargs;
    Stmt *next_fn;
    int64_t observe;
    int fate_flags;
    int fate_prefer;
};

typedef struct {
    Stmt **items;
    int n, cap;
    Stmt *fns;
    Field field;
    int fate_on;
} Program;

typedef enum {
    OP_LIT, OP_LOAD, OP_STORE, OP_ALU, OP_CMP, OP_REF, OP_LOAD8, OP_STORE8,
    OP_LINK, OP_EFFECT, OP_LEAVE, OP_SEQ, OP_FRAME, OP_PARAM,
    OP_INDEX, OP_INDEX_SET, OP_MAKEARR, OP_MAKEOBJ, OP_LEN, OP_LOGIC,
    OP_PEEK32, OP_POKE32, OP_PEEK64, OP_POKE64
} OpKind;

typedef enum { FR_PROG, FR_BOUND, FR_LOOP, FR_DECIDE, FR_FATE } FrameKind;
typedef enum { REF_VAR, REF_MEM, REF_BUF } RefKind;
typedef enum { LV_BREAK, LV_RET } LeaveKind;

typedef struct Op Op;
struct Op {
    OpKind kind;
    FrameKind frame;
    RefKind ref;
    LeaveKind leave;
    char name[WAVE_MAX_NAME];
    char op[4];
    char sys[32];
    int64_t ival;
    double fval;
    int ty;
    char *str;
    char keys[WAVE_MAX_ITEMS][WAVE_MAX_NAME];
    Op *a, *b, *c;
    Op **list;
    int nlist;
    Op *args[WAVE_MAX_ARGS];
    int nargs;
    char (*locals)[WAVE_MAX_NAME];
    int locals_cap;
    int nlocals;
    char params[WAVE_MAX_ARGS][WAVE_MAX_NAME];
    int nparams;
    int64_t bufsize;
    int fate_prefer;
    int fate_pinned;
    int fate_flags;
    int64_t fate_limit;
    int64_t fate_observe;
    Field fate_field;
};

typedef struct {
    uint8_t *code;
    size_t n, cap;
    uint8_t *ro;
    size_t nro, rocap;
    size_t entry_offset;
    Field field;
    int dense;
    int fate;
} Image;

void die(const char *fmt, ...);
void *xmalloc(size_t n);
char *xstrdup(const char *s);

void lex_init(Lexer *L, const char *src, size_t len);
void wave_note_line(const char *path, int local_line);
const char *wave_where(int line);
void lex_next(Lexer *L);

Program *parse_program(Lexer *L);
Op *rewrite_program(Program *P);
void derive_x86_64(Op *root, Field field, Image *img);
void derive_x86_64_static(Op *root, Field field, Image *img, const char *native_entry);

int emit_elf(const char *path, const Image *img);
int emit_pe(const char *path, const Image *img);
int emit_macho(const char *path, const Image *img);
int emit_wave(const char *path, const Image *img);

#endif
