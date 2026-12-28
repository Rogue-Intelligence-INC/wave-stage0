#include "intrinsic.h"

#include <string.h>

#define P INTR_PREFIX
#define C INTR_CALL_EFFECT
#define M INTR_MCALL_EFFECT
#define S INTR_SYSCALL

static const IntrinsicSpec k_intrinsics[] = {
    {"peek", 1, 1, EFF_MEM, ORD_NONE, 0, NULL},
    {"peek32", 1, 1, EFF_MEM, ORD_NONE, 0, NULL},
    {"peek64", 1, 1, EFF_MEM, ORD_NONE, 0, NULL},
    {"poke", 2, 2, EFF_MEM, ORD_NONE, 0, NULL},
    {"poke32", 2, 2, EFF_MEM, ORD_NONE, 0, NULL},
    {"poke64", 2, 2, EFF_MEM, ORD_NONE, 0, NULL},
    {"out", 1, 1, EFF_IO, ORD_NONE, 0, NULL},
    {"byte", 1, 1, EFF_IO, ORD_NONE, 0, NULL},
    {"len", 1, 1, EFF_PURE, ORD_NONE, 0, NULL},

    {"mem.r8", 1, 1, EFF_MEM, ORD_NONE, 0, "peek"},
    {"mem.peek", 1, 1, EFF_MEM, ORD_NONE, 0, "peek"},
    {"mem.w8", 2, 2, EFF_MEM, ORD_NONE, 0, "poke"},
    {"mem.poke", 2, 2, EFF_MEM, ORD_NONE, 0, "poke"},
    {"mem.r32", 1, 1, EFF_MEM, ORD_NONE, 0, "peek32"},
    {"mem.peek32", 1, 1, EFF_MEM, ORD_NONE, 0, "peek32"},
    {"mem.w32", 2, 2, EFF_MEM, ORD_NONE, 0, "poke32"},
    {"mem.poke32", 2, 2, EFF_MEM, ORD_NONE, 0, "poke32"},
    {"mem.r64", 1, 1, EFF_MEM, ORD_NONE, 0, "peek64"},
    {"mem.peek64", 1, 1, EFF_MEM, ORD_NONE, 0, "peek64"},
    {"mem.w64", 2, 2, EFF_MEM, ORD_NONE, 0, "poke64"},
    {"mem.poke64", 2, 2, EFF_MEM, ORD_NONE, 0, "poke64"},
    {"io.out", 1, 1, EFF_IO, ORD_NONE, 0, "out"},
    {"io.byte", 1, 1, EFF_IO, ORD_NONE, 0, "byte"},

    {"syscall.", 0, -1, EFF_SYS, ORD_NONE, P | S, NULL},
    {"bare.", 0, -1, EFF_DEVICE, ORD_NONE, P | C, NULL},
    {"gpu.", 0, -1, EFF_DEVICE, ORD_NONE, P | C, NULL},
    {"tile.", 0, -1, EFF_DEVICE, ORD_NONE, P | C, NULL},
    {"fate.", 0, -1, EFF_SYS, ORD_NONE, P | C, NULL},
    {"fs.", 0, -1, EFF_SYS, ORD_NONE, P | C | M, NULL},
    {"sys.", 0, -1, EFF_SYS, ORD_NONE, P | C | M, NULL},
    {"db.", 0, -1, EFF_MEM, ORD_NONE, P | C | M, NULL},
    {"draw.", 0, -1, EFF_IO, ORD_NONE, P | C | M, NULL},
    {"window.", 0, -1, EFF_IO, ORD_NONE, P | C | M, NULL},
    {"component.", 0, -1, EFF_IO, ORD_NONE, P | C | M, NULL},
    {"gui.", 0, -1, EFF_IO, ORD_NONE, P | C | M, NULL},
    {"keep.", 0, -1, EFF_MEM, ORD_NONE, P | C | M, NULL},
    {"event.", 0, -1, EFF_IO, ORD_NONE, P | C | M, NULL},
    {"shape.", 0, -1, EFF_IO, ORD_NONE, P | C | M, NULL},
    {"pixel.", 0, -1, EFF_IO, ORD_NONE, P | C | M, NULL},
    {"layout.", 0, -1, EFF_IO, ORD_NONE, P | C | M, NULL},
    {"gradient.", 0, -1, EFF_IO, ORD_NONE, P | C | M, NULL},
    {"ui.", 0, -1, EFF_IO, ORD_NONE, P | C | M, NULL},
    {"platform.", 0, -1, EFF_SYS, ORD_NONE, P | C | M, NULL},
    {"compat.", 0, -1, EFF_SYS, ORD_NONE, P | C | M, NULL},
    {"bridge.", 0, -1, EFF_SYS, ORD_NONE, P | C | M, NULL},
    {"gl.", 0, -1, EFF_DEVICE, ORD_NONE, P | C, NULL},
    {"graphics.", 0, -1, EFF_IO, ORD_NONE, P | M, NULL},
    {"render", 0, -1, EFF_IO, ORD_NONE, C, NULL},
    {"save", 0, -1, EFF_IO, ORD_NONE, C, NULL},
};

static int n_intrinsics(void) {
    return (int)(sizeof(k_intrinsics) / sizeof(k_intrinsics[0]));
}

const IntrinsicSpec *intrinsic_lookup(const char *name) {
    const IntrinsicSpec *best = NULL;
    size_t best_len = 0;
    int n = n_intrinsics();
    if (!name) return NULL;
    for (int i = 0; i < n; i++) {
        const IntrinsicSpec *s = &k_intrinsics[i];
        if (!(s->flags & P) && strcmp(s->name, name) == 0) return s;
    }
    for (int i = 0; i < n; i++) {
        const IntrinsicSpec *s = &k_intrinsics[i];
        if (s->flags & P) {
            size_t len = strlen(s->name);
            if (strncmp(name, s->name, len) == 0 && len > best_len) {
                best = s;
                best_len = len;
            }
        }
    }
    return best;
}

int intrinsic_is_effect_barrier(const char *name) {
    const IntrinsicSpec *s = intrinsic_lookup(name);
    if (!s) return 0;
    return s->ordering == ORD_BARRIER || s->ordering == ORD_ACQ_REL;
}

int intrinsic_call_is_effect(const char *name) {
    const IntrinsicSpec *s = intrinsic_lookup(name);
    return s && (s->flags & C) && !(s->flags & S);
}

int intrinsic_mcall_is_effect(const char *ns, const char *method) {
    char buf[128];
    const IntrinsicSpec *s;
    if (!ns || !method) return 0;
    if (strlen(ns) + strlen(method) + 2 > sizeof(buf)) return 0;
    buf[0] = 0;
    strcat(buf, ns);
    strcat(buf, ".");
    strcat(buf, method);
    s = intrinsic_lookup(buf);
    return s && (s->flags & M);
}

const char *intrinsic_alias(const char *name) {
    const IntrinsicSpec *s = intrinsic_lookup(name);
    if (!s || (s->flags & P)) return NULL;
    return s->alias;
}

int intrinsic_count(void) { return n_intrinsics(); }

const IntrinsicSpec *intrinsic_at(int i) {
    if (i < 0 || i >= n_intrinsics()) return NULL;
    return &k_intrinsics[i];
}

const char *intrinsic_effect_name(EffectClass c) {
    switch (c) {
    case EFF_PURE: return "pure";
    case EFF_MEM: return "mem";
    case EFF_IO: return "io";
    case EFF_SYS: return "sys";
    case EFF_DEVICE: return "device";
    case EFF_SERIAL: return "serial";
    }
    return "unknown";
}

const char *intrinsic_ordering_name(Ordering o) {
    switch (o) {
    case ORD_NONE: return "none";
    case ORD_ACQ_REL: return "acq_rel";
    case ORD_BARRIER: return "barrier";
    }
    return "unknown";
}
