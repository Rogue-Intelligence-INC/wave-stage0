# Wave v0.1.0-alpha.1 specification

This document describes the Wave v0.1.0-alpha.1 language additions implemented in the stage-0 compiler.

## Bitwise operators

Wave v0.1.0-alpha.1 adds the native operators `&`, `|`, `^`, `<<`, and `>>`.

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

## Self-hosting compiler `wavec.wave`

Phase 4 (`ad5a072`) and the Wave v0.1.0-alpha.1 full self-hosting upgrade update the Wave-written compiler `wavec.wave` to cover the entire Wave v0.1.0-alpha.1 syntax:

- The linear-memory base is `0xE00000` (14,680,064), matching the expanded Wave v4 ABI code window.
- It lexes and compiles the native bitwise operators `&`, `|`, `^`, `<<`, and `>>` (including single `&` and `|` alongside `&&` and `||`) and `;` separators.
- It supports compile-time `const` declarations (including unary `+`/`-`, bitwise ops, comparisons, and `Name.size` / `Name.field` / `Name.count`) and `buf` sizes via constant expressions.
- It supports packed compile-time `struct` declarations (scalar types, nested structs, and fixed arrays `T[N]`) generating `Name.size` and `Name.field`.
- It supports the `mem.*` read/write aliases (including 32-bit and 64-bit loads and stores), bare `peek32/64` and `poke32/64`, and the `io.out` / `io.byte` aliases.
- It supports scoped `fate { ... }` blocks with optional `prefer(speed|quality|size|balanced)`, `limit(...)`, `observe(...)`, and `field(i, e, r)` directives, including nested scopes.
- It supports first-class `opgroup Name(params...) { variants... }` generating `Name.count`, `Name_select(idx, params...)` (with variant-0 fallback), and `Name(params...)`.
- Capacities: 256 functions, 131,072 bytes of source, 32,768 tokens (identifier text indexed directly into `src`, removing the old 384 KiB `tname` buffer), 131,072 bytes of machine code, and 2,048 call sites.

Fixed point, verified on 2026-12-29:

`B1` and `B2` are byte-identical: 90,442 bytes, SHA256 `833b365e0aab5e49e6762f2137d7a57686ca43b18b624f660f0faaff50cbc68e`. `B2` compiled and ran `reg_wave2_p1_const`, `reg_wave2_p2_struct`, `reg_wave2_p2_intrinsics`, `reg_wave2_p3_fate`, `reg_wave2_p3_opgroup`, and the combined `tests/reg_wave2_selfhost.wave` program with output identical to `wave0`.

## In-OS compilation in Val-OS

Valhalla `val-os` ships the same `wavec.wave` (with `use bare/layout` and `syscall.hw`) and runs `ALGBENCH` benchmark `[31] fate_wavec_selfhost` in `val/app_runtime.wave`:

1. Write a 302-byte Wave v0.1.0-alpha.1 source file—exercising `struct S { a: u32; b: u8[4] }`, `const A = 12`, `const B = 10`, `opgroup G(x, y) { f0; f1 }`, scoped `fate { prefer(speed); limit(64); ... }`, native bitwise operators, and `io.out`—to `/tmp/sh_src.wave` in the VFS.
2. Run `/wavec.wave /tmp/sh_src.wave /tmp/sh_out.wave` inside Val-OS.
3. Check that the 1,410-byte output starts with the `WAVE` magic and version 4.
4. Run the output with `wave`; the program prints `8 4 2 8 14 6 8 8`.
5. Remove the temporary source, output, and directory.

Recorded result:

    8 4 2 8 14 6 8 8   [31] fate_wavec_selfhost src= 302  wr= 0  cc= 0  out= 1410  magic= 1  run= 0  mkdir= 0  inv= 0  ro= 1  used= 0  clean= 1  PASS

The full Val-OS `build.ps1` and the five QEMU benchmarks (`RENDBENCH`, `APPBENCH`, `IMEBENCH`, `MODBENCH`, `ALGBENCH [1]`–`[32]`) passed with `EXCEPTIONS=0` and `LEFTOVER_PROCS=0`. Before that, the Val-OS hot paths in `val/hw.wave`, `val/sha256.wave`, `val/crypto_std.wave`, and `val/gpu_rtx.wave` were moved to the native bitwise operators (Valhalla `986785c`).

## Regression programs

Positive and negative programs for each phase live under `tests/`:

- Phase 1: `tests/reg_wave2_p1_bitwise.wave`, `tests/reg_wave2_p1_const.wave`, `tests/reg_wave2_p1_negative/`
- Phase 2: `tests/reg_wave2_p2_struct.wave`, `tests/reg_wave2_p2_intrinsics.wave`, `tests/reg_wave2_p2_negative/`
- Phase 3: `tests/reg_wave2_p3_fate.wave`, `tests/reg_wave2_p3_opgroup.wave`, `tests/reg_wave2_p3_negative/`
- Self-hosting combined: `tests/reg_wave2_selfhost.wave`
