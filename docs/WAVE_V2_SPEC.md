# Wave v2 specification

This document describes the Wave v2 language additions implemented in the stage-0 compiler.

## Bitwise operators

Wave v2 adds the native operators `&`, `|`, `^`, `<<`, and `>>`.

Precedence, from tighter to looser, keeping the existing arithmetic and comparison levels:

1. unary `-` and `+`
2. `*`, `/`, `%`
3. `+`, `-`
4. `<<`, `>>`
5. comparisons `==`, `!=`, `<`, `<=`, `>`, `>=` (these stay at one level, as before)
6. `&`
7. `^`
8. `|`
9. `&&`
10. `||`

`>>` is a logical right shift, matching `bare.shr`. The shift count is taken modulo 64. `&&`, `||`, and the comparison operators are unchanged.

## Compile-time `const`

```wave
const PAGE_SIZE = 4096
const MASK = (1 << 12) - 1
```

A const expression may use integer literals, unary `-` and `+`, `+ - * / % & | ^ << >>`, comparisons, parentheses, previously defined const names, and the compile-time symbols `Name.size`, `Name.field`, and `Name.count` described below.

A const name may be used in any expression and as a `buf` size. Redefining a const, or colliding with a function, `buf`, global, struct, or opgroup, is a hard error.

## Packed `struct`

```wave
struct FateSlot {
    gen: u32
    flags: u32
    score: u64
    tag: u8
    pad: u8[7]
}
```

Fields may be separated by newlines, commas, or semicolons.

Scalar types:

| Type | Bytes |
| --- | --- |
| `u8`, `i8`, `byte` | 1 |
| `u16`, `i16` | 2 |
| `u32`, `i32` | 4 |
| `u64`, `i64`, `int` | 8 |

A field type may also be a previously defined struct, or a fixed array `T[N]` where `N` is a positive compile-time integer expression.

Layout is packed and sequential from byte offset 0. There is no implicit padding. Write an explicit `pad: u8[N]` when padding is required.

Generated compile-time constants:

- `Name.size` is the total byte size.
- `Name.field` is the byte offset of `field`.

Both are usable in expressions, const expressions, and `buf` sizes.

Hard errors, reported as `file:line`:

- duplicate struct name, or a struct name that collides with a const, function, buf, or global
- duplicate field name inside a struct
- unknown field type, or a non-positive array length
- unknown `Name.field` on a declared struct
- a field named `size`, which is reserved for `Name.size`

## Intrinsic registry

`src/intrinsic.h` and `src/intrinsic.c` are the single registry of intrinsic names and namespace prefixes. Each entry records the name, minimum and maximum argument counts (`-1` means variadic), an effect class, and an ordering.

Effect classes: `EFF_PURE`, `EFF_MEM`, `EFF_IO`, `EFF_SYS`, `EFF_DEVICE`, `EFF_SERIAL`.

Orderings: `ORD_NONE`, `ORD_ACQ_REL`, `ORD_BARRIER`.

`intrinsic_lookup(name)` finds an exact name or the longest matching prefix. `intrinsic_is_effect_barrier(name)` is true when the ordering is acquire/release or a barrier.

Tier 1.5 aliases lower to the existing operations in both the dynamic and static backends:

| Alias | Existing operation |
| --- | --- |
| `mem.r8(a)`, `mem.peek(a)` | `peek(a)` |
| `mem.w8(a, v)`, `mem.poke(a, v)` | `poke(a, v)` |
| `mem.r32(a)`, `mem.peek32(a)` | `peek32(a)` |
| `mem.w32(a, v)`, `mem.poke32(a, v)` | `poke32(a, v)` |
| `mem.r64(a)`, `mem.peek64(a)` | `peek64(a)` |
| `mem.w64(a, v)`, `mem.poke64(a, v)` | `poke64(a, v)` |
| `io.out(v)` | `out(v)` |
| `io.byte(v)` | `byte(v)` |

Legacy keywords and namespaces remain valid. `wave0 --list-intrinsics` prints the registry.

## Scoped `fate { ... }`

```wave
fate {
    prefer(speed)
    limit(1000)
    observe(1)
    field(2, 1, 2)
    out 1
}
```

`fate on` and `fate off` are unchanged.

A scoped block may begin with optional directives:

- `prefer(speed|quality|size|balanced)`, recorded as an integer code
- `limit(<int_expr>)`
- `observe(<int_expr>)`
- `field(<i_expr>, <e_expr>, <r_expr>)`

The scope lowers to `OP_FRAME` with frame kind `FR_FATE`. The body runs in order in the dynamic backend and in the static / native-entry backend. Nested scopes are nested frames; an inner scope keeps its own directive metadata and does not replace the outer scope's metadata.

The frame is marked effect-pinned when its body contains an effect whose class is `EFF_DEVICE`, `EFF_SYS`, `EFF_IO`, or `EFF_SERIAL`, including `io.out`, `io.byte`, and syscall effects. Pinning records that Fate must not reorder or drop those effects. The body itself is still emitted in source order.

A `prefer` argument other than `speed`, `quality`, `size`, or `balanced` is a hard error.

## `opgroup`

```wave
opgroup BitMix(a, b) {
    mix_fast
    mix_safe
}
```

Variant names may be separated by newlines, commas, or semicolons. At least one variant is required.

After all top-level definitions are parsed, every variant must name a defined function. A duplicate opgroup name, or a collision with a function, const, struct, buf, or global, is a hard error. An empty opgroup is a hard error.

Generated symbols:

- `Name.count` is the number of variants and is a compile-time constant.
- `Name_select(idx, params...)` dispatches `idx == 0` to the first variant, `idx == 1` to the second, and so on. Any other index calls the first variant.
- `Name(params...)` calls `Name_select(0, params...)`.

## Symbol diagnostics

These remain hard errors, with `file:line` and the symbol name:

- a block-form `fn` that redefines an already defined function
- a function name that collides with a top-level global, `buf`, or `const`

Multi-clause rule functions (`fn name(...) ? cond -> expr` and `fn name(...) -> expr`) still append clauses in order.
