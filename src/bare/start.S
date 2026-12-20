    .section .text.boot
    .code64
    .global _start
    .extern kmain
    .extern __bss_start
    .extern __bss_end
_start:
    lea     __bss_start(%rip), %rdi
    lea     __bss_end(%rip), %rcx
    sub     %rdi, %rcx
    xor     %eax, %eax
    rep     stosb
    call    kmain
1:
    hlt
    jmp     1b
