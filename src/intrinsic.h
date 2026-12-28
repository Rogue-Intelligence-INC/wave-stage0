#ifndef WAVE_INTRINSIC_H
#define WAVE_INTRINSIC_H

typedef enum {
    EFF_PURE, EFF_MEM, EFF_IO, EFF_SYS, EFF_DEVICE, EFF_SERIAL
} EffectClass;

typedef enum {
    ORD_NONE, ORD_ACQ_REL, ORD_BARRIER
} Ordering;

enum {
    INTR_PREFIX = 1,
    INTR_CALL_EFFECT = 2,
    INTR_MCALL_EFFECT = 4,
    INTR_SYSCALL = 8
};

typedef struct {
    const char *name;
    int min_args;
    int max_args;
    EffectClass effect_class;
    Ordering ordering;
    unsigned flags;
    const char *alias;
} IntrinsicSpec;

const IntrinsicSpec *intrinsic_lookup(const char *name);
int intrinsic_is_effect_barrier(const char *name);
int intrinsic_call_is_effect(const char *name);
int intrinsic_mcall_is_effect(const char *ns, const char *method);
const char *intrinsic_alias(const char *name);
int intrinsic_count(void);
const IntrinsicSpec *intrinsic_at(int i);
const char *intrinsic_effect_name(EffectClass c);
const char *intrinsic_ordering_name(Ordering o);

#endif
