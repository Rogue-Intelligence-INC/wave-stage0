#include "derive_priv.h"
#include "tile.h"

#define HEAP_CELL 0xCF000ull
#define HEAP_LIMIT 0xCF000ull

static void mov_rbx_mem(Ctx *C, uint64_t off) {
    e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE + off);
}
static void abs_rax(Ctx *C) {
    e8(C, 0x53); /* push rbx */
    e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE);
    e8(C, 0x48); e8(C, 0x01); e8(C, 0xd8);
    e8(C, 0x5b); /* pop rbx */
}
static void call_rt(Ctx *C, size_t target) {
    e8(C, 0xe8);
    e32(C, (uint32_t)(target - (here(C) + 4)));
}
typedef struct { size_t *at; int cap; int n; } Lab;
static void lab_need(Lab *L) {
    if (L->n < L->cap) return;
    L->cap = L->cap ? L->cap * 2 : 16;
    L->at = realloc(L->at, (size_t)L->cap * sizeof(*L->at));
    if (!L->at) die("out of memory");
}
static void jcc(Ctx *C, uint8_t cc, Lab *L) {
    e8(C, 0x0f); e8(C, cc);
    lab_need(L);
    L->at[L->n++] = here(C);
    e32(C, 0);
}
static void jmp(Ctx *C, Lab *L) {
    e8(C, 0xe9);
    lab_need(L);
    L->at[L->n++] = here(C);
    e32(C, 0);
}
static void patch_to(Ctx *C, Lab *L, size_t target) {
    for (int i = 0; i < L->n; i++)
        patch32(C, L->at[i], (uint32_t)(target - (L->at[i] + 4)));
}
static void ret(Ctx *C) { e8(C, 0xc3); }
static void push_rax(Ctx *C) { e8(C, 0x50); }
static void push_rdx(Ctx *C) { e8(C, 0x52); }
static void pop_rax(Ctx *C) { e8(C, 0x58); }
static void pop_rdx(Ctx *C) { e8(C, 0x5a); }

void emit_heap_init(Ctx *C) {
    e8(C, 0x48); e8(C, 0xb8); e64(C, (uint64_t)C->heap_base);
    mov_rbx_mem(C, HEAP_CELL);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0x03);
}

static void emit_fail(Ctx *C) {
    C->rt_fail = here(C);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc7); e32(C, 1);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc0); e32(C, 60);
    e8(C, 0x0f); e8(C, 0x05);
}

static void emit_alloc(Ctx *C) {
    C->rt_alloc = here(C);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc7); e8(C, 0x07);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xe7); e8(C, 0xf8);
    e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE + WAVE_TILE_OFF + TILE_SLOT_DISPATCH);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x03);
    e8(C, 0x48); e8(C, 0x85); e8(C, 0xc0);
    e8(C, 0x0f); e8(C, 0x84); size_t bump = here(C); e32(C, 0);
    emit_tile_alloc_rdi(C);
    e8(C, 0x48); e8(C, 0x85); e8(C, 0xc0);
    e8(C, 0x0f); e8(C, 0x84); size_t bad = here(C); e32(C, 0);
    ret(C);
    patch32(C, bump, (uint32_t)(here(C) - (bump + 4)));
    mov_rbx_mem(C, HEAP_CELL);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x03);
    e8(C, 0x48); e8(C, 0x8d); e8(C, 0x0c); e8(C, 0x38);
    e8(C, 0x48); e8(C, 0xba); e64(C, HEAP_LIMIT);
    e8(C, 0x48); e8(C, 0x39); e8(C, 0xd1);
    e8(C, 0x0f); e8(C, 0x87); size_t oom = here(C); e32(C, 0);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0x0b);
    ret(C);
    patch32(C, bad, (uint32_t)(C->rt_fail - (bad + 4)));
    patch32(C, oom, (uint32_t)(C->rt_fail - (oom + 4)));
}

static void emit_make_str(Ctx *C) {
    C->rt_make_str = here(C);
    e8(C, 0x56); e8(C, 0x51);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xcf);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc7); e8(C, 0x09);
    call_rt(C, C->rt_alloc);
    e8(C, 0x59); e8(C, 0x5e);
    push_rax(C);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0x8d); e8(C, 0x78); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0x85); e8(C, 0xc9);
    Lab done = {0};
    jcc(C, 0x84, &done);
    size_t loop = here(C);
    e8(C, 0x8a); e8(C, 0x06);
    e8(C, 0x88); e8(C, 0x07);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc6);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc7);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc9);
    e8(C, 0x0f); e8(C, 0x85);
    e32(C, (uint32_t)(loop - (here(C) + 4)));
    patch_to(C, &done, here(C));
    e8(C, 0xc6); e8(C, 0x07); e8(C, 0x00);
    pop_rax(C);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc2); e32(C, TY_STR);
    ret(C);
}

static void emit_unbox(Ctx *C) {
    C->rt_unbox = here(C);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_INT);
    Lab ok = {0}; Lab isf = {0};
    jcc(C, 0x84, &ok);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_FLOAT);
    jcc(C, 0x84, &isf);
    call_rt(C, C->rt_fail);
    patch_to(C, &isf, here(C));
    e8(C, 0x66); e8(C, 0x48); e8(C, 0x0f); e8(C, 0x6e); e8(C, 0xc0);
    e8(C, 0xf2); e8(C, 0x48); e8(C, 0x0f); e8(C, 0x2c); e8(C, 0xc0);
    patch_to(C, &ok, here(C));
    e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
    ret(C);
}

static void emit_truth(Ctx *C) {
    C->rt_truth = here(C);
    Lab as_int = {0}; Lab as_float = {0}; Lab as_len = {0}; Lab yes = {0}; Lab no = {0}; Lab end = {0};
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_INT);
    jcc(C, 0x84, &as_int);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_FLOAT);
    jcc(C, 0x84, &as_float);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_STR);
    jcc(C, 0x84, &as_len);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_ARR);
    jcc(C, 0x84, &as_len);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_OBJ);
    jcc(C, 0x84, &as_len);
    jmp(C, &no);
    patch_to(C, &as_int, here(C));
    e8(C, 0x48); e8(C, 0x85); e8(C, 0xc0);
    jcc(C, 0x85, &yes);
    jmp(C, &no);
    patch_to(C, &as_float, here(C));
    e8(C, 0x66); e8(C, 0x48); e8(C, 0x0f); e8(C, 0x6e); e8(C, 0xc0);
    e8(C, 0x66); e8(C, 0x0f); e8(C, 0x57); e8(C, 0xc9);
    e8(C, 0x66); e8(C, 0x0f); e8(C, 0x2e); e8(C, 0xc1);
    jcc(C, 0x85, &yes);
    jmp(C, &no);
    patch_to(C, &as_len, here(C));
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x00);
    e8(C, 0x48); e8(C, 0x85); e8(C, 0xc0);
    jcc(C, 0x85, &yes);
    jmp(C, &no);
    patch_to(C, &yes, here(C));
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc0); e32(C, 1);
    jmp(C, &end);
    patch_to(C, &no, here(C));
    e8(C, 0x48); e8(C, 0x31); e8(C, 0xc0);
    patch_to(C, &end, here(C));
    e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
    ret(C);
}

static void emit_empty_arr(Ctx *C) {
    C->rt_empty_arr = here(C);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc7); e32(C, 24);
    call_rt(C, C->rt_alloc);
    push_rax(C);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0x00); e32(C, 0);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0x40); e8(C, 0x08); e32(C, 0);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0x40); e8(C, 0x10); e32(C, 0);
    pop_rax(C);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc2); e32(C, TY_ARR);
    ret(C);
}

static void emit_empty_obj(Ctx *C) {
    C->rt_empty_obj = here(C);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc7); e32(C, 24);
    call_rt(C, C->rt_alloc);
    push_rax(C);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0x00); e32(C, 0);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0x40); e8(C, 0x08); e32(C, 0);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0x40); e8(C, 0x10); e32(C, 0);
    pop_rax(C);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc2); e32(C, TY_OBJ);
    ret(C);
}

static void emit_len(Ctx *C) {
    C->rt_len = here(C);
    Lab ok = {0};
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_STR); jcc(C, 0x84, &ok);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_ARR); jcc(C, 0x84, &ok);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_OBJ); jcc(C, 0x84, &ok);
    call_rt(C, C->rt_fail);
    patch_to(C, &ok, here(C));
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x00);
    e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
    ret(C);
}

static void emit_putc(Ctx *C, uint8_t ch) {
    e8(C, 0x6a); e8(C, ch);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xe6);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc2); e32(C, 1);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc7); e32(C, 1);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc0); e32(C, 1);
    e8(C, 0x0f); e8(C, 0x05);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x08);
}

static void emit_puts2(Ctx *C, uint8_t a, uint8_t b) {
    emit_putc(C, a);
    emit_putc(C, b);
}

static void to_xmm0(Ctx *C) {
    Lab isf = {0}; Lab done = {0}; Lab bad = {0};
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_FLOAT);
    jcc(C, 0x84, &isf);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_INT);
    jcc(C, 0x85, &bad);
    e8(C, 0xf2); e8(C, 0x48); e8(C, 0x0f); e8(C, 0x2a); e8(C, 0xc0);
    jmp(C, &done);
    patch_to(C, &isf, here(C));
    e8(C, 0x66); e8(C, 0x48); e8(C, 0x0f); e8(C, 0x6e); e8(C, 0xc0);
    jmp(C, &done);
    patch_to(C, &bad, C->rt_fail);
    patch_to(C, &done, here(C));
}

static void emit_alu(Ctx *C) {
    C->rt_alu = here(C);
    Lab left_int = {0}; Lab not_ints = {0}; Lab str_add = {0}; Lab as_float = {0};
    Lab iadd = {0}; Lab isub = {0}; Lab imul = {0}; Lab idiv = {0}; Lab imod = {0}; Lab idone = {0};
    Lab iand = {0}; Lab ior = {0}; Lab ixor = {0}; Lab ishl = {0}; Lab ishr = {0};
    Lab fadd = {0}; Lab fsub = {0}; Lab fmul = {0}; Lab fdiv = {0}; Lab fdone = {0};

    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_INT);
    jcc(C, 0x84, &left_int);
    jmp(C, &not_ints);
    patch_to(C, &left_int, here(C));
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xf9); e8(C, TY_INT);
    jcc(C, 0x85, &not_ints);

    e8(C, 0x4c); e8(C, 0x89); e8(C, 0xc3);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 0); jcc(C, 0x84, &iadd);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 1); jcc(C, 0x84, &isub);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 2); jcc(C, 0x84, &imul);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 3); jcc(C, 0x84, &idiv);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 5); jcc(C, 0x84, &iand);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 6); jcc(C, 0x84, &ior);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 7); jcc(C, 0x84, &ixor);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 8); jcc(C, 0x84, &ishl);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 9); jcc(C, 0x84, &ishr);
    jmp(C, &imod);
    /* bitwise ops: left in rax, right in rbx (both ints) */
    patch_to(C, &iand, here(C)); e8(C, 0x48); e8(C, 0x21); e8(C, 0xd8); jmp(C, &idone); /* and rax, rbx */
    patch_to(C, &ior, here(C));  e8(C, 0x48); e8(C, 0x09); e8(C, 0xd8); jmp(C, &idone); /* or rax, rbx */
    patch_to(C, &ixor, here(C)); e8(C, 0x48); e8(C, 0x31); e8(C, 0xd8); jmp(C, &idone); /* xor rax, rbx */
    patch_to(C, &ishl, here(C));
    e8(C, 0x51);                                                          /* push rcx */
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xd9);                                 /* mov rcx, rbx */
    e8(C, 0x48); e8(C, 0xd3); e8(C, 0xe0);                                 /* shl rax, cl */
    e8(C, 0x59);                                                          /* pop rcx */
    jmp(C, &idone);
    patch_to(C, &ishr, here(C));
    e8(C, 0x51);                                                          /* push rcx */
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xd9);                                 /* mov rcx, rbx */
    e8(C, 0x48); e8(C, 0xd3); e8(C, 0xe8);                                 /* shr rax, cl (logical) */
    e8(C, 0x59);                                                          /* pop rcx */
    jmp(C, &idone);
    patch_to(C, &iadd, here(C)); e8(C, 0x48); e8(C, 0x01); e8(C, 0xd8); jmp(C, &idone);
    patch_to(C, &isub, here(C)); e8(C, 0x48); e8(C, 0x29); e8(C, 0xd8); jmp(C, &idone);
    patch_to(C, &imul, here(C)); e8(C, 0x48); e8(C, 0x0f); e8(C, 0xaf); e8(C, 0xc3); jmp(C, &idone);
    patch_to(C, &idiv, here(C));
    {
        Lab dok = {0};
        e8(C, 0x48); e8(C, 0x85); e8(C, 0xdb);
        e8(C, 0x0f); e8(C, 0x84); e32(C, (uint32_t)(C->rt_fail - (here(C) + 4)));
        e8(C, 0x48); e8(C, 0x83); e8(C, 0xfb); e8(C, 0xff);
        jcc(C, 0x85, &dok);
        e8(C, 0x48); e8(C, 0xb9); e64(C, 0x8000000000000000ull);
        e8(C, 0x48); e8(C, 0x39); e8(C, 0xc8);
        e8(C, 0x0f); e8(C, 0x84); e32(C, (uint32_t)(C->rt_fail - (here(C) + 4)));
        patch_to(C, &dok, here(C));
    }
    e8(C, 0x48); e8(C, 0x99); e8(C, 0x48); e8(C, 0xf7); e8(C, 0xfb); jmp(C, &idone);
    patch_to(C, &imod, here(C));
    {
        Lab mok = {0};
        e8(C, 0x48); e8(C, 0x85); e8(C, 0xdb);
        e8(C, 0x0f); e8(C, 0x84); e32(C, (uint32_t)(C->rt_fail - (here(C) + 4)));
        e8(C, 0x48); e8(C, 0x83); e8(C, 0xfb); e8(C, 0xff);
        jcc(C, 0x85, &mok);
        e8(C, 0x48); e8(C, 0xb9); e64(C, 0x8000000000000000ull);
        e8(C, 0x48); e8(C, 0x39); e8(C, 0xc8);
        e8(C, 0x0f); e8(C, 0x84); e32(C, (uint32_t)(C->rt_fail - (here(C) + 4)));
        patch_to(C, &mok, here(C));
    }
    e8(C, 0x48); e8(C, 0x99); e8(C, 0x48); e8(C, 0xf7); e8(C, 0xfb); e8(C, 0x48); e8(C, 0x89); e8(C, 0xd0);
    patch_to(C, &idone, here(C));
    e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
    ret(C);

    patch_to(C, &not_ints, here(C));
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_STR); jcc(C, 0x85, &as_float);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xf9); e8(C, TY_STR); jcc(C, 0x85, &as_float);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 0); jcc(C, 0x84, &str_add);
    call_rt(C, C->rt_fail);

    patch_to(C, &str_add, here(C));
    push_rax(C);
    e8(C, 0x41); e8(C, 0x50);
    abs_rax(C);
    e8(C, 0x4c); e8(C, 0x8b); e8(C, 0x18); /* r11 = len1 */
    e8(C, 0x4c); e8(C, 0x89); e8(C, 0xc0);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x18); /* rbx = len2 */
    e8(C, 0x4c); e8(C, 0x89); e8(C, 0xdf);
    e8(C, 0x48); e8(C, 0x01); e8(C, 0xdf);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc7); e8(C, 0x09);
    e8(C, 0x41); e8(C, 0x53); e8(C, 0x53);
    call_rt(C, C->rt_alloc);
    e8(C, 0x5b); e8(C, 0x41); e8(C, 0x5b);
    push_rax(C);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xc7);
    e8(C, 0x4c); e8(C, 0x89); e8(C, 0xd8);
    e8(C, 0x48); e8(C, 0x01); e8(C, 0xd8);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0x07);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc7); e8(C, 0x08);
    /* stack: dest, right, left */
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x44); e8(C, 0x24); e8(C, 0x10);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x8d); e8(C, 0x70); e8(C, 0x08);
    e8(C, 0x4c); e8(C, 0x89); e8(C, 0xd9);
    e8(C, 0x48); e8(C, 0x85); e8(C, 0xc9);
    Lab c1d = {0}; jcc(C, 0x84, &c1d);
    size_t c1 = here(C);
    e8(C, 0x8a); e8(C, 0x06); e8(C, 0x88); e8(C, 0x07);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc6); e8(C, 0x48); e8(C, 0xff); e8(C, 0xc7); e8(C, 0x48); e8(C, 0xff); e8(C, 0xc9);
    e8(C, 0x0f); e8(C, 0x85); e32(C, (uint32_t)(c1 - (here(C) + 4)));
    patch_to(C, &c1d, here(C));
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x44); e8(C, 0x24); e8(C, 0x08);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x8d); e8(C, 0x70); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xd9);
    e8(C, 0x48); e8(C, 0x85); e8(C, 0xc9);
    Lab c2d = {0}; jcc(C, 0x84, &c2d);
    size_t c2 = here(C);
    e8(C, 0x8a); e8(C, 0x06); e8(C, 0x88); e8(C, 0x07);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc6); e8(C, 0x48); e8(C, 0xff); e8(C, 0xc7); e8(C, 0x48); e8(C, 0xff); e8(C, 0xc9);
    e8(C, 0x0f); e8(C, 0x85); e32(C, (uint32_t)(c2 - (here(C) + 4)));
    patch_to(C, &c2d, here(C));
    e8(C, 0xc6); e8(C, 0x07); e8(C, 0x00);
    pop_rax(C);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x10);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc2); e32(C, TY_STR);
    ret(C);

    patch_to(C, &as_float, here(C));
    e8(C, 0x41); e8(C, 0x52); /* push op */
    push_rax(C); push_rdx(C);
    e8(C, 0x4c); e8(C, 0x89); e8(C, 0xc0);
    e8(C, 0x4c); e8(C, 0x89); e8(C, 0xca);
    to_xmm0(C);
    e8(C, 0x66); e8(C, 0x48); e8(C, 0x0f); e8(C, 0x7e); e8(C, 0xc3); /* movq rbx, xmm0 right bits */
    pop_rdx(C); pop_rax(C);
    to_xmm0(C);
    e8(C, 0x66); e8(C, 0x48); e8(C, 0x0f); e8(C, 0x6e); e8(C, 0xcb); /* movq xmm1, rbx */
    e8(C, 0x41); e8(C, 0x5a); /* pop r10 op */
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 0); jcc(C, 0x84, &fadd);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 1); jcc(C, 0x84, &fsub);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 2); jcc(C, 0x84, &fmul);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 3); jcc(C, 0x84, &fdiv);
    call_rt(C, C->rt_fail);
    patch_to(C, &fadd, here(C)); e8(C, 0xf2); e8(C, 0x0f); e8(C, 0x58); e8(C, 0xc1); jmp(C, &fdone);
    patch_to(C, &fsub, here(C)); e8(C, 0xf2); e8(C, 0x0f); e8(C, 0x5c); e8(C, 0xc1); jmp(C, &fdone);
    patch_to(C, &fmul, here(C)); e8(C, 0xf2); e8(C, 0x0f); e8(C, 0x59); e8(C, 0xc1); jmp(C, &fdone);
    patch_to(C, &fdiv, here(C)); e8(C, 0xf2); e8(C, 0x0f); e8(C, 0x5e); e8(C, 0xc1);
    patch_to(C, &fdone, here(C));
    e8(C, 0x66); e8(C, 0x48); e8(C, 0x0f); e8(C, 0x7e); e8(C, 0xc0);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc2); e32(C, TY_FLOAT);
    ret(C);
}

static void emit_cmp(Ctx *C) {
    C->rt_cmp = here(C);
    /* rax/rdx left, r8/r9 right, r10: 0== 1!= 2< 3> 4<= 5>= */
    Lab both_int = {0}; Lab numeric = {0}; Lab strs = {0}; Lab eq_only = {0};
    Lab set = {0}; Lab yes = {0}; Lab no = {0}; Lab end = {0};
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_INT);
    jcc(C, 0x85, &numeric);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xf9); e8(C, TY_INT);
    jcc(C, 0x84, &both_int);
    jmp(C, &numeric);

    patch_to(C, &both_int, here(C));
    Lab ieq = {0}; Lab ine = {0}; Lab ilt = {0}; Lab igt = {0}; Lab ile = {0}; Lab ige = {0};
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 0); jcc(C, 0x84, &ieq);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 1); jcc(C, 0x84, &ine);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 2); jcc(C, 0x84, &ilt);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 3); jcc(C, 0x84, &igt);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 4); jcc(C, 0x84, &ile);
    jmp(C, &ige);
    patch_to(C, &ieq, here(C)); e8(C, 0x4c); e8(C, 0x39); e8(C, 0xc0); jcc(C, 0x84, &yes); jmp(C, &no);
    patch_to(C, &ine, here(C)); e8(C, 0x4c); e8(C, 0x39); e8(C, 0xc0); jcc(C, 0x85, &yes); jmp(C, &no);
    patch_to(C, &ilt, here(C)); e8(C, 0x4c); e8(C, 0x39); e8(C, 0xc0); jcc(C, 0x8c, &yes); jmp(C, &no);
    patch_to(C, &igt, here(C)); e8(C, 0x4c); e8(C, 0x39); e8(C, 0xc0); jcc(C, 0x8f, &yes); jmp(C, &no);
    patch_to(C, &ile, here(C)); e8(C, 0x4c); e8(C, 0x39); e8(C, 0xc0); jcc(C, 0x8e, &yes); jmp(C, &no);
    patch_to(C, &ige, here(C)); e8(C, 0x4c); e8(C, 0x39); e8(C, 0xc0); jcc(C, 0x8d, &yes); jmp(C, &no);

    patch_to(C, &numeric, here(C));
    /* int/float mix or both float */
    Lab left_num = {0}; Lab right_num = {0};
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_INT); jcc(C, 0x84, &left_num);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_FLOAT); jcc(C, 0x84, &left_num);
    jmp(C, &strs);
    patch_to(C, &left_num, here(C));
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xf9); e8(C, TY_INT); jcc(C, 0x84, &right_num);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xf9); e8(C, TY_FLOAT); jcc(C, 0x84, &right_num);
    jmp(C, &eq_only);
    patch_to(C, &right_num, here(C));
    push_rax(C); push_rdx(C);
    e8(C, 0x41); e8(C, 0x52);
    e8(C, 0x4c); e8(C, 0x89); e8(C, 0xc0);
    e8(C, 0x4c); e8(C, 0x89); e8(C, 0xca);
    to_xmm0(C);
    e8(C, 0x66); e8(C, 0x0f); e8(C, 0x28); e8(C, 0xc8); /* movapd xmm1, xmm0 */
    e8(C, 0x41); e8(C, 0x5a);
    pop_rdx(C); pop_rax(C);
    e8(C, 0x41); e8(C, 0x52);
    to_xmm0(C);
    e8(C, 0x41); e8(C, 0x5a);
    e8(C, 0x66); e8(C, 0x0f); e8(C, 0x2e); e8(C, 0xc1); /* ucomisd xmm0, xmm1 */
    Lab feq = {0}; Lab fne = {0}; Lab flt = {0}; Lab fgt = {0}; Lab fle = {0}; Lab fge = {0};
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 0); jcc(C, 0x84, &feq);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 1); jcc(C, 0x84, &fne);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 2); jcc(C, 0x84, &flt);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 3); jcc(C, 0x84, &fgt);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 4); jcc(C, 0x84, &fle);
    jmp(C, &fge);
    patch_to(C, &feq, here(C)); jcc(C, 0x84, &yes); jmp(C, &no);
    patch_to(C, &fne, here(C)); jcc(C, 0x85, &yes); jmp(C, &no);
    patch_to(C, &flt, here(C)); jcc(C, 0x82, &yes); jmp(C, &no); /* jb */
    patch_to(C, &fgt, here(C)); jcc(C, 0x87, &yes); jmp(C, &no); /* ja */
    patch_to(C, &fle, here(C)); jcc(C, 0x86, &yes); jmp(C, &no); /* jbe */
    patch_to(C, &fge, here(C)); jcc(C, 0x83, &yes); jmp(C, &no); /* jae */

    patch_to(C, &strs, here(C));
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_STR); jcc(C, 0x85, &eq_only);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xf9); e8(C, TY_STR); jcc(C, 0x85, &eq_only);
    /* lexicographic unsigned-byte compare; result in rbx: -1 / 0 / 1 */
    push_rax(C);
    e8(C, 0x41); e8(C, 0x50);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x08); /* rcx = len1 */
    e8(C, 0x48); e8(C, 0x8d); e8(C, 0x70); e8(C, 0x08); /* rsi = bytes1 */
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x04); e8(C, 0x24);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x18); /* rbx = len2 */
    e8(C, 0x48); e8(C, 0x8d); e8(C, 0x78); e8(C, 0x08); /* rdi = bytes2 */
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xc8); /* rax = len1 */
    e8(C, 0x48); e8(C, 0x39); e8(C, 0xd8);
    Lab min2 = {0}; Lab scmp = {0}; Lab slt = {0}; Lab sgt = {0}; Lab seq = {0}; Lab srel = {0};
    jcc(C, 0x8e, &min2); /* jle: len1 <= len2, min = len1 */
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xd8); /* min = len2 */
    patch_to(C, &min2, here(C));
    e8(C, 0x48); e8(C, 0x85); e8(C, 0xc0);
    jcc(C, 0x84, &srel);
    size_t sloop = here(C);
    e8(C, 0x8a); e8(C, 0x16); /* dl = [rsi] */
    e8(C, 0x3a); e8(C, 0x17); /* cmp dl, [rdi] */
    jcc(C, 0x82, &slt); /* jb */
    jcc(C, 0x87, &sgt); /* ja */
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc6);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc7);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc8);
    e8(C, 0x0f); e8(C, 0x85);
    e32(C, (uint32_t)(sloop - (here(C) + 4)));
    patch_to(C, &srel, here(C));
    e8(C, 0x48); e8(C, 0x39); e8(C, 0xd9); /* cmp rcx, rbx  len1 ? len2 */
    jcc(C, 0x8c, &slt);
    jcc(C, 0x8f, &sgt);
    jmp(C, &seq);
    patch_to(C, &slt, here(C));
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc3); e32(C, 0xffffffffu); /* rbx = -1 */
    jmp(C, &scmp);
    patch_to(C, &sgt, here(C));
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc3); e32(C, 1);
    jmp(C, &scmp);
    patch_to(C, &seq, here(C));
    e8(C, 0x48); e8(C, 0x31); e8(C, 0xdb);
    patch_to(C, &scmp, here(C));
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x10);
    Lab seqop = {0}; Lab sne = {0}; Lab sslt = {0}; Lab ssgt = {0}; Lab ssle = {0}; Lab ssge = {0};
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 0); jcc(C, 0x84, &seqop);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 1); jcc(C, 0x84, &sne);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 2); jcc(C, 0x84, &sslt);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 3); jcc(C, 0x84, &ssgt);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 4); jcc(C, 0x84, &ssle);
    jmp(C, &ssge);
    patch_to(C, &seqop, here(C)); e8(C, 0x48); e8(C, 0x85); e8(C, 0xdb); jcc(C, 0x84, &yes); jmp(C, &no);
    patch_to(C, &sne, here(C)); e8(C, 0x48); e8(C, 0x85); e8(C, 0xdb); jcc(C, 0x85, &yes); jmp(C, &no);
    patch_to(C, &sslt, here(C)); e8(C, 0x48); e8(C, 0x83); e8(C, 0xfb); e8(C, 0); jcc(C, 0x8c, &yes); jmp(C, &no);
    patch_to(C, &ssgt, here(C)); e8(C, 0x48); e8(C, 0x83); e8(C, 0xfb); e8(C, 0); jcc(C, 0x8f, &yes); jmp(C, &no);
    patch_to(C, &ssle, here(C)); e8(C, 0x48); e8(C, 0x83); e8(C, 0xfb); e8(C, 0); jcc(C, 0x8e, &yes); jmp(C, &no);
    patch_to(C, &ssge, here(C)); e8(C, 0x48); e8(C, 0x83); e8(C, 0xfb); e8(C, 0); jcc(C, 0x8d, &yes); jmp(C, &no);
    (void)set;

    patch_to(C, &eq_only, here(C));
    /* different types or unsupported: == false, != true, others fail */
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 0); jcc(C, 0x84, &no);
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xfa); e8(C, 1); jcc(C, 0x84, &yes);
    call_rt(C, C->rt_fail);

    patch_to(C, &yes, here(C));
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc0); e32(C, 1);
    jmp(C, &end);
    patch_to(C, &no, here(C));
    e8(C, 0x48); e8(C, 0x31); e8(C, 0xc0);
    patch_to(C, &end, here(C));
    e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
    ret(C);
}

static void emit_out(Ctx *C) {
    C->rt_out = here(C);
    Lab o_int = {0}; Lab o_float = {0}; Lab o_str = {0}; Lab o_arr = {0}; Lab o_obj = {0}; Lab done = {0};
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_INT); jcc(C, 0x84, &o_int);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_FLOAT); jcc(C, 0x84, &o_float);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_STR); jcc(C, 0x84, &o_str);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_ARR); jcc(C, 0x84, &o_arr);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_OBJ); jcc(C, 0x84, &o_obj);
    call_rt(C, C->rt_fail);

    patch_to(C, &o_int, here(C));
    call_rt(C, C->out_i64_off);
    jmp(C, &done);

    patch_to(C, &o_str, here(C));
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x10); /* rdx = len */
    e8(C, 0x48); e8(C, 0x8d); e8(C, 0x70); e8(C, 0x08); /* rsi = bytes */
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc7); e32(C, 1);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc0); e32(C, 1);
    e8(C, 0x0f); e8(C, 0x05);
    jmp(C, &done);

    patch_to(C, &o_float, here(C));
    {
        Lab f_nonneg = {0};
        e8(C, 0x48); e8(C, 0x85); e8(C, 0xc0);
        jcc(C, 0x89, &f_nonneg);
        e8(C, 0x48); e8(C, 0xbb); e64(C, 0x7fffffffffffffffull);
        e8(C, 0x48); e8(C, 0x21); e8(C, 0xd8);
        e8(C, 0x48); e8(C, 0x85); e8(C, 0xc0);
        jcc(C, 0x84, &f_nonneg);
        push_rax(C);
        emit_putc(C, '-');
        pop_rax(C);
        patch_to(C, &f_nonneg, here(C));
    }
    e8(C, 0x66); e8(C, 0x48); e8(C, 0x0f); e8(C, 0x6e); e8(C, 0xc0);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xec); e8(C, 0x10);
    e8(C, 0xf2); e8(C, 0x0f); e8(C, 0x11); e8(C, 0x04); e8(C, 0x24);
    e8(C, 0xf2); e8(C, 0x48); e8(C, 0x0f); e8(C, 0x2c); e8(C, 0xd8);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0x5c); e8(C, 0x24); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xd8);
    call_rt(C, C->out_i64_off);
    e8(C, 0xf2); e8(C, 0x0f); e8(C, 0x10); e8(C, 0x04); e8(C, 0x24);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x5c); e8(C, 0x24); e8(C, 0x08);
    e8(C, 0xf2); e8(C, 0x48); e8(C, 0x0f); e8(C, 0x2a); e8(C, 0xcb);
    e8(C, 0xf2); e8(C, 0x0f); e8(C, 0x5c); e8(C, 0xc1);
    e8(C, 0x66); e8(C, 0x0f); e8(C, 0x57); e8(C, 0xc9);
    e8(C, 0x66); e8(C, 0x0f); e8(C, 0x2e); e8(C, 0xc1);
    Lab nofrac = {0}; Lab fracpos = {0};
    jcc(C, 0x84, &nofrac);
    jcc(C, 0x83, &fracpos);
    e8(C, 0x48); e8(C, 0xb8); e64(C, 0x8000000000000000ull);
    e8(C, 0x66); e8(C, 0x48); e8(C, 0x0f); e8(C, 0x6e); e8(C, 0xc8);
    e8(C, 0x66); e8(C, 0x0f); e8(C, 0x57); e8(C, 0xc1);
    patch_to(C, &fracpos, here(C));
    e8(C, 0x6a); e8(C, 0x2e);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xe6);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc2); e32(C, 1);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc7); e32(C, 1);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc0); e32(C, 1);
    e8(C, 0x0f); e8(C, 0x05);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x08);
    e8(C, 0xf2); e8(C, 0x0f); e8(C, 0x11); e8(C, 0x04); e8(C, 0x24);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0x44); e8(C, 0x24); e8(C, 0x08); e32(C, 6);
    size_t floop = here(C);
    e8(C, 0xf2); e8(C, 0x0f); e8(C, 0x10); e8(C, 0x04); e8(C, 0x24);
    e8(C, 0x48); e8(C, 0xb8); e64(C, 0x4024000000000000ull);
    e8(C, 0x66); e8(C, 0x48); e8(C, 0x0f); e8(C, 0x6e); e8(C, 0xc8);
    e8(C, 0xf2); e8(C, 0x0f); e8(C, 0x59); e8(C, 0xc1);
    e8(C, 0xf2); e8(C, 0x0f); e8(C, 0x11); e8(C, 0x04); e8(C, 0x24);
    e8(C, 0xf2); e8(C, 0x48); e8(C, 0x0f); e8(C, 0x2c); e8(C, 0xd8);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xd8);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc0); e8(C, 0x30);
    e8(C, 0x50);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xe6);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc2); e32(C, 1);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc7); e32(C, 1);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc0); e32(C, 1);
    e8(C, 0x0f); e8(C, 0x05);
    e8(C, 0x58);
    e8(C, 0xf2); e8(C, 0x0f); e8(C, 0x10); e8(C, 0x04); e8(C, 0x24);
    e8(C, 0xf2); e8(C, 0x48); e8(C, 0x0f); e8(C, 0x2a); e8(C, 0xcb);
    e8(C, 0xf2); e8(C, 0x0f); e8(C, 0x5c); e8(C, 0xc1);
    e8(C, 0xf2); e8(C, 0x0f); e8(C, 0x11); e8(C, 0x04); e8(C, 0x24);
    e8(C, 0x66); e8(C, 0x0f); e8(C, 0x57); e8(C, 0xc9);
    e8(C, 0x66); e8(C, 0x0f); e8(C, 0x2e); e8(C, 0xc1);
    jcc(C, 0x84, &nofrac);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0x4c); e8(C, 0x24); e8(C, 0x08);
    e8(C, 0x0f); e8(C, 0x85);
    e32(C, (uint32_t)(floop - (here(C) + 4)));
    patch_to(C, &nofrac, here(C));
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x10);
    jmp(C, &done);

    patch_to(C, &o_arr, here(C));
    push_rax(C);
    emit_putc(C, '[');
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x04); e8(C, 0x24);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x08); /* len */
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x58); e8(C, 0x10); /* data */
    e8(C, 0x51);
    e8(C, 0x53);
    e8(C, 0x6a); e8(C, 0x00); /* i */
    /* stack: i, data, len, arr */
    size_t aloop = here(C);
    Lab aend = {0}; Lab anosep = {0};
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x04); e8(C, 0x24);
    e8(C, 0x48); e8(C, 0x3b); e8(C, 0x44); e8(C, 0x24); e8(C, 0x10);
    jcc(C, 0x8d, &aend);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0x3c); e8(C, 0x24); e8(C, 0x00);
    jcc(C, 0x84, &anosep);
    emit_puts2(C, ',', ' ');
    patch_to(C, &anosep, here(C));
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x44); e8(C, 0x24); e8(C, 0x08);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x0c); e8(C, 0x24);
    e8(C, 0x48); e8(C, 0xc1); e8(C, 0xe1); e8(C, 0x04);
    e8(C, 0x48); e8(C, 0x01); e8(C, 0xc8);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x50); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x00);
    call_rt(C, C->rt_out);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0x04); e8(C, 0x24);
    e8(C, 0xe9); e32(C, (uint32_t)(aloop - (here(C) + 4)));
    patch_to(C, &aend, here(C));
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x18);
    emit_putc(C, ']');
    e8(C, 0x58);
    jmp(C, &done);

    patch_to(C, &o_obj, here(C));
    push_rax(C);
    emit_putc(C, '{');
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x04); e8(C, 0x24);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x58); e8(C, 0x10);
    e8(C, 0x51);
    e8(C, 0x53);
    e8(C, 0x6a); e8(C, 0x00);
    size_t oploop = here(C);
    Lab oend = {0}; Lab onosep = {0};
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x04); e8(C, 0x24);
    e8(C, 0x48); e8(C, 0x3b); e8(C, 0x44); e8(C, 0x24); e8(C, 0x10);
    jcc(C, 0x8d, &oend);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0x3c); e8(C, 0x24); e8(C, 0x00);
    jcc(C, 0x84, &onosep);
    emit_puts2(C, ',', ' ');
    patch_to(C, &onosep, here(C));
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x44); e8(C, 0x24); e8(C, 0x08);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x6b); e8(C, 0x0c); e8(C, 0x24); e8(C, 0x18);
    e8(C, 0x48); e8(C, 0x01); e8(C, 0xc8);
    e8(C, 0x50); /* entry addr */
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x00); /* key off */
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc2); e32(C, TY_STR);
    call_rt(C, C->rt_out);
    emit_puts2(C, ':', ' ');
    e8(C, 0x58);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x50); e8(C, 0x10);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x40); e8(C, 0x08);
    call_rt(C, C->rt_out);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0x04); e8(C, 0x24);
    e8(C, 0xe9); e32(C, (uint32_t)(oploop - (here(C) + 4)));
    patch_to(C, &oend, here(C));
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x18);
    emit_putc(C, '}');
    e8(C, 0x58);
    jmp(C, &done);

    patch_to(C, &done, here(C));
    ret(C);
}

static void emit_index(Ctx *C) {
    C->rt_index = here(C);
    Lab as_int = {0}; Lab as_str = {0}; Lab as_arr = {0}; Lab as_obj = {0};
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_INT); jcc(C, 0x84, &as_int);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_STR); jcc(C, 0x84, &as_str);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_ARR); jcc(C, 0x84, &as_arr);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_OBJ); jcc(C, 0x84, &as_obj);
    call_rt(C, C->rt_fail);

    patch_to(C, &as_int, here(C));
    push_rax(C);
    e8(C, 0x4c); e8(C, 0x89); e8(C, 0xc0);
    e8(C, 0x4c); e8(C, 0x89); e8(C, 0xca);
    call_rt(C, C->rt_unbox);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xc3);
    pop_rax(C);
    e8(C, 0x48); e8(C, 0x01); e8(C, 0xd8);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x0f); e8(C, 0xb6); e8(C, 0x00);
    e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
    ret(C);

    patch_to(C, &as_str, here(C));
    push_rax(C);
    e8(C, 0x4c); e8(C, 0x89); e8(C, 0xc0);
    e8(C, 0x4c); e8(C, 0x89); e8(C, 0xca);
    call_rt(C, C->rt_unbox);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xc3);
    pop_rax(C);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x3b); e8(C, 0x18);
    Lab sbad = {0};
    jcc(C, 0x83, &sbad); /* jae */
    e8(C, 0x48); e8(C, 0x0f); e8(C, 0xb6); e8(C, 0x44); e8(C, 0x18); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0x31); e8(C, 0xd2);
    ret(C);
    patch_to(C, &sbad, C->rt_fail);

    patch_to(C, &as_arr, here(C));
    push_rax(C);
    e8(C, 0x4c); e8(C, 0x89); e8(C, 0xc0);
    e8(C, 0x4c); e8(C, 0x89); e8(C, 0xca);
    call_rt(C, C->rt_unbox);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xc3);
    pop_rax(C);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x3b); e8(C, 0x18);
    Lab abad = {0};
    jcc(C, 0x83, &abad);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x48); e8(C, 0x10); /* data off */
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xc8);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0xc1); e8(C, 0xe3); e8(C, 0x04); /* index*16 */
    e8(C, 0x48); e8(C, 0x01); e8(C, 0xd8);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x50); e8(C, 0x08); /* tag */
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x00);
    ret(C);
    patch_to(C, &abad, C->rt_fail);

    patch_to(C, &as_obj, here(C));
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xf9); e8(C, TY_STR);
    Lab objbad = {0};
    jcc(C, 0x85, &objbad);
    push_rax(C);
    e8(C, 0x41); e8(C, 0x50); /* key off */
    e8(C, 0x6a); e8(C, 0x00); /* i = 0 */
    size_t oloop = here(C);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x44); e8(C, 0x24); e8(C, 0x10); /* base */
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x08); /* count */
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x58); e8(C, 0x10); /* data */
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x34); e8(C, 0x24); /* rsi = i */
    e8(C, 0x48); e8(C, 0x39); e8(C, 0xce);
    Lab omiss = {0}; Lab ofound = {0};
    jcc(C, 0x8d, &omiss);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xd8);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x6b); e8(C, 0x34); e8(C, 0x24); e8(C, 0x18); /* i*24 */
    e8(C, 0x48); e8(C, 0x01); e8(C, 0xf0);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x00);
    push_rax(C);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x04); e8(C, 0x24);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xc6);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x44); e8(C, 0x24); e8(C, 0x10);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xc7);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x0e);
    e8(C, 0x48); e8(C, 0x3b); e8(C, 0x0f);
    Lab next = {0}; Lab kdone = {0};
    jcc(C, 0x85, &next);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc6); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc7); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0x85); e8(C, 0xc9);
    jcc(C, 0x84, &kdone);
    size_t kloop = here(C);
    e8(C, 0x8a); e8(C, 0x06);
    e8(C, 0x3a); e8(C, 0x07);
    jcc(C, 0x85, &next);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc6);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc7);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc9);
    e8(C, 0x0f); e8(C, 0x85);
    e32(C, (uint32_t)(kloop - (here(C) + 4)));
    patch_to(C, &kdone, here(C));
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x08);
    jmp(C, &ofound);
    patch_to(C, &next, here(C));
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0x04); e8(C, 0x24); /* i++ */
    e8(C, 0xe9); e32(C, (uint32_t)(oloop - (here(C) + 4)));
    patch_to(C, &ofound, here(C));
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x44); e8(C, 0x24); e8(C, 0x10);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x58); e8(C, 0x10);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xd8);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x6b); e8(C, 0x34); e8(C, 0x24); e8(C, 0x18);
    e8(C, 0x48); e8(C, 0x01); e8(C, 0xf0);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x50); e8(C, 0x10); /* tag, set stores tag at +16 */
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x40); e8(C, 0x08); /* payload at +8 */
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x18);
    ret(C);
    patch_to(C, &omiss, here(C));
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x18);
    call_rt(C, C->rt_fail);
    patch_to(C, &objbad, C->rt_fail);
}

static void save_r12(Ctx *C) {
    e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE + 0xCF010ull);
    e8(C, 0x4c); e8(C, 0x89); e8(C, 0x23);
}
static void restore_r12(Ctx *C) {
    e8(C, 0x48); e8(C, 0xbb); e64(C, WAVE_MEM_BASE + 0xCF010ull);
    e8(C, 0x4c); e8(C, 0x8b); e8(C, 0x23);
}

static void emit_index_set(Ctx *C) {
    C->rt_index_set = here(C);
    save_r12(C);
    /* rax/rdx base, r8/r9 index, r10/r11 value */
    Lab as_int = {0}; Lab as_arr = {0}; Lab as_obj = {0};
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_INT); jcc(C, 0x84, &as_int);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_ARR); jcc(C, 0x84, &as_arr);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xfa); e8(C, TY_OBJ); jcc(C, 0x84, &as_obj);
    call_rt(C, C->rt_fail);

    patch_to(C, &as_int, here(C));
    push_rax(C);
    e8(C, 0x41); e8(C, 0x52); e8(C, 0x41); e8(C, 0x53);
    e8(C, 0x4c); e8(C, 0x89); e8(C, 0xc0);
    e8(C, 0x4c); e8(C, 0x89); e8(C, 0xca);
    call_rt(C, C->rt_unbox);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xc3);
    e8(C, 0x41); e8(C, 0x5b); e8(C, 0x41); e8(C, 0x5a);
    e8(C, 0x4c); e8(C, 0x89); e8(C, 0xd0);
    e8(C, 0x4c); e8(C, 0x89); e8(C, 0xda);
    call_rt(C, C->rt_unbox);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xc1);
    pop_rax(C);
    e8(C, 0x48); e8(C, 0x01); e8(C, 0xd8);
    abs_rax(C);
    e8(C, 0x88); e8(C, 0x08);
    restore_r12(C);
    ret(C);

    patch_to(C, &as_arr, here(C));
    push_rax(C);
    e8(C, 0x41); e8(C, 0x52); e8(C, 0x41); e8(C, 0x53);
    e8(C, 0x4c); e8(C, 0x89); e8(C, 0xc0);
    e8(C, 0x4c); e8(C, 0x89); e8(C, 0xca);
    call_rt(C, C->rt_unbox);
    push_rax(C);
    /* stack: index, vtag, vpay, base */
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x44); e8(C, 0x24); e8(C, 0x18);
    abs_rax(C);
    e8(C, 0x49); e8(C, 0x89); e8(C, 0xc4);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x1c); e8(C, 0x24);
    e8(C, 0x49); e8(C, 0x3b); e8(C, 0x1c); e8(C, 0x24);
    Lab append = {0}; Lab store = {0}; Lab bad = {0}; Lab ready = {0};
    jcc(C, 0x8c, &store);
    jcc(C, 0x84, &append);
    jmp(C, &bad);

    patch_to(C, &append, here(C));
    e8(C, 0x49); e8(C, 0x8b); e8(C, 0x04); e8(C, 0x24); /* len */
    e8(C, 0x49); e8(C, 0x8b); e8(C, 0x4c); e8(C, 0x24); e8(C, 0x08); /* cap */
    e8(C, 0x48); e8(C, 0x39); e8(C, 0xc8);
    jcc(C, 0x8c, &ready); /* len < cap */
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xcf);
    e8(C, 0x48); e8(C, 0x85); e8(C, 0xff);
    Lab capok = {0};
    jcc(C, 0x85, &capok);
    e8(C, 0x48); e8(C, 0xc7); e8(C, 0xc7); e32(C, 4);
    jmp(C, &capok);
    /* capok expects rdi=newcap; if cap!=0 double */
    patch_to(C, &capok, here(C));
    /* if original cap was nonzero, rdi currently = cap; double it when we came from nonzero. Simpler: newcap = cap+4 */
    e8(C, 0x49); e8(C, 0x8b); e8(C, 0x4c); e8(C, 0x24); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xcf);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc7); e8(C, 0x04);
    e8(C, 0x48); e8(C, 0xc1); e8(C, 0xe7); e8(C, 0x04);
    e8(C, 0x57); /* newcap */
    call_rt(C, C->rt_alloc);
    e8(C, 0x5f);
    e8(C, 0x50); /* new data off */
    /* copy old */
    e8(C, 0x49); e8(C, 0x8b); e8(C, 0x4c); e8(C, 0x24); /* len */
    e8(C, 0x49); e8(C, 0x8b); e8(C, 0x74); e8(C, 0x24); e8(C, 0x10);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xf0);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xc6);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x04); e8(C, 0x24);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xc7);
    e8(C, 0x48); e8(C, 0xc1); e8(C, 0xe1); e8(C, 0x04);
    e8(C, 0x48); e8(C, 0x85); e8(C, 0xc9);
    Lab cpd = {0};
    jcc(C, 0x84, &cpd);
    size_t cp = here(C);
    e8(C, 0x8a); e8(C, 0x06); e8(C, 0x88); e8(C, 0x07);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc6); e8(C, 0x48); e8(C, 0xff); e8(C, 0xc7); e8(C, 0x48); e8(C, 0xff); e8(C, 0xc9);
    e8(C, 0x0f); e8(C, 0x85); e32(C, (uint32_t)(cp - (here(C) + 4)));
    patch_to(C, &cpd, here(C));
    e8(C, 0x58);
    e8(C, 0x49); e8(C, 0x89); e8(C, 0x44); e8(C, 0x24); e8(C, 0x10);
    e8(C, 0x49); e8(C, 0x8b); e8(C, 0x4c); e8(C, 0x24); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc1); e8(C, 0x04);
    e8(C, 0x49); e8(C, 0x89); e8(C, 0x4c); e8(C, 0x24); e8(C, 0x08);
    patch_to(C, &ready, here(C));
    e8(C, 0x49); e8(C, 0x8b); e8(C, 0x04); e8(C, 0x24);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc0);
    e8(C, 0x49); e8(C, 0x89); e8(C, 0x04); e8(C, 0x24);

    patch_to(C, &store, here(C));
    e8(C, 0x49); e8(C, 0x8b); e8(C, 0x44); e8(C, 0x24); e8(C, 0x10);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x1c); e8(C, 0x24);
    e8(C, 0x48); e8(C, 0xc1); e8(C, 0xe3); e8(C, 0x04);
    e8(C, 0x48); e8(C, 0x01); e8(C, 0xd8);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x4c); e8(C, 0x24); e8(C, 0x10);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x4c); e8(C, 0x24); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0x48); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x20);
    restore_r12(C);
    ret(C);
    patch_to(C, &bad, C->rt_fail);

    patch_to(C, &as_obj, here(C));
    e8(C, 0x49); e8(C, 0x83); e8(C, 0xf9); e8(C, TY_STR);
    Lab obad = {0};
    jcc(C, 0x85, &obad);
    push_rax(C);
    e8(C, 0x41); e8(C, 0x50);
    e8(C, 0x41); e8(C, 0x52);
    e8(C, 0x41); e8(C, 0x53);
    /* stack: vtag, vpay, key, base */
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x44); e8(C, 0x24); e8(C, 0x18);
    abs_rax(C);
    e8(C, 0x49); e8(C, 0x89); e8(C, 0xc4);
    e8(C, 0x48); e8(C, 0x31); e8(C, 0xf6);
    e8(C, 0x56); /* i */
    size_t oloop = here(C); Lab ofound = {0}, oadd = {0}, oready = {0}, onext = {0}, okdone = {0};
    e8(C, 0x49); e8(C, 0x8b); e8(C, 0x0c); e8(C, 0x24);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x34); e8(C, 0x24);
    e8(C, 0x48); e8(C, 0x39); e8(C, 0xce);
    jcc(C, 0x8d, &oadd);
    e8(C, 0x49); e8(C, 0x8b); e8(C, 0x44); e8(C, 0x24); e8(C, 0x10);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x6b); e8(C, 0x34); e8(C, 0x24); e8(C, 0x18);
    e8(C, 0x48); e8(C, 0x01); e8(C, 0xf0);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x00);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xc6);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x44); e8(C, 0x24); e8(C, 0x18);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xc7);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x0e);
    e8(C, 0x48); e8(C, 0x3b); e8(C, 0x0f);
    jcc(C, 0x85, &onext);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc6); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc7); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0x85); e8(C, 0xc9);
    jcc(C, 0x84, &okdone);
    size_t okloop = here(C);
    e8(C, 0x8a); e8(C, 0x06);
    e8(C, 0x3a); e8(C, 0x07);
    jcc(C, 0x85, &onext);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc6);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc7);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc9);
    e8(C, 0x0f); e8(C, 0x85);
    e32(C, (uint32_t)(okloop - (here(C) + 4)));
    patch_to(C, &okdone, here(C));
    jmp(C, &ofound);
    patch_to(C, &onext, here(C));
    e8(C, 0x48); e8(C, 0xff); e8(C, 0x04); e8(C, 0x24);
    e8(C, 0xe9); e32(C, (uint32_t)(oloop - (here(C) + 4)));
    patch_to(C, &ofound, here(C));
    e8(C, 0x49); e8(C, 0x8b); e8(C, 0x44); e8(C, 0x24); e8(C, 0x10);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x6b); e8(C, 0x34); e8(C, 0x24); e8(C, 0x18);
    e8(C, 0x48); e8(C, 0x01); e8(C, 0xf0);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x4c); e8(C, 0x24); e8(C, 0x10);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0x48); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x4c); e8(C, 0x24); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0x48); e8(C, 0x10);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x28);
    restore_r12(C);
    ret(C);

    patch_to(C, &oadd, here(C));
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x08); /* drop i */
    e8(C, 0x49); e8(C, 0x8b); e8(C, 0x04); e8(C, 0x24);
    e8(C, 0x49); e8(C, 0x8b); e8(C, 0x4c); e8(C, 0x24); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0x39); e8(C, 0xc8);
    jcc(C, 0x8c, &oready);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xcf);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc7); e8(C, 0x04);
    e8(C, 0x48); e8(C, 0x6b); e8(C, 0xff); e8(C, 0x18);
    e8(C, 0x57);
    call_rt(C, C->rt_alloc);
    e8(C, 0x5f);
    e8(C, 0x50);
    e8(C, 0x49); e8(C, 0x8b); e8(C, 0x0c); e8(C, 0x24);
    e8(C, 0x49); e8(C, 0x8b); e8(C, 0x74); e8(C, 0x24); e8(C, 0x10);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xf0);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xc6);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x04); e8(C, 0x24);
    abs_rax(C);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xc7);
    e8(C, 0x48); e8(C, 0x6b); e8(C, 0xc9); e8(C, 0x18);
    e8(C, 0x48); e8(C, 0x85); e8(C, 0xc9);
    Lab ocpd = {0};
    jcc(C, 0x84, &ocpd);
    size_t ocp = here(C);
    e8(C, 0x8a); e8(C, 0x06); e8(C, 0x88); e8(C, 0x07);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc6); e8(C, 0x48); e8(C, 0xff); e8(C, 0xc7); e8(C, 0x48); e8(C, 0xff); e8(C, 0xc9);
    e8(C, 0x0f); e8(C, 0x85); e32(C, (uint32_t)(ocp - (here(C) + 4)));
    patch_to(C, &ocpd, here(C));
    e8(C, 0x58);
    e8(C, 0x49); e8(C, 0x89); e8(C, 0x44); e8(C, 0x24); e8(C, 0x10);
    e8(C, 0x49); e8(C, 0x8b); e8(C, 0x4c); e8(C, 0x24); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc1); e8(C, 0x04);
    e8(C, 0x49); e8(C, 0x89); e8(C, 0x4c); e8(C, 0x24); e8(C, 0x08);
    patch_to(C, &oready, here(C));
    e8(C, 0x49); e8(C, 0x8b); e8(C, 0x04); e8(C, 0x24);
    e8(C, 0x49); e8(C, 0x8b); e8(C, 0x5c); e8(C, 0x24); e8(C, 0x10);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0xd8);
    abs_rax(C);
    e8(C, 0x49); e8(C, 0x8b); e8(C, 0x0c); e8(C, 0x24);
    e8(C, 0x48); e8(C, 0x6b); e8(C, 0xc9); e8(C, 0x18);
    e8(C, 0x48); e8(C, 0x01); e8(C, 0xc8);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x4c); e8(C, 0x24); e8(C, 0x10);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x4c); e8(C, 0x24); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0x48); e8(C, 0x08);
    e8(C, 0x48); e8(C, 0x8b); e8(C, 0x0c); e8(C, 0x24);
    e8(C, 0x48); e8(C, 0x89); e8(C, 0x48); e8(C, 0x10);
    e8(C, 0x49); e8(C, 0x8b); e8(C, 0x04); e8(C, 0x24);
    e8(C, 0x48); e8(C, 0xff); e8(C, 0xc0);
    e8(C, 0x49); e8(C, 0x89); e8(C, 0x04); e8(C, 0x24);
    e8(C, 0x48); e8(C, 0x83); e8(C, 0xc4); e8(C, 0x20);
    restore_r12(C);
    ret(C);
    patch_to(C, &obad, C->rt_fail);
}

void emit_runtime(Ctx *C) {
    emit_fail(C);
    emit_alloc(C);
    emit_make_str(C);
    emit_unbox(C);
    emit_truth(C);
    emit_empty_arr(C);
    emit_empty_obj(C);
    emit_len(C);
    emit_alu(C);
    emit_cmp(C);
    emit_out(C);
    emit_index(C);
    emit_index_set(C);
}
