/* Stage2 at 0x8000. Header 64 bytes, entry at 0x8040. */

    .code16
    .global stage2_start
stage2_start:
    .ascii "VALBARE1"
    .long 0
    .long 0
    .long 0
    .long 0
    .long 0
    .long 0
    .long 0
    .long 0x401000
    .long 0x200000
    .long 0
    .space 16

stage2_entry:
    cli
    xorw    %ax, %ax
    movw    %ax, %ds
    movw    %ax, %es
    movw    %ax, %ss
    movw    $0x7c00, %sp
    sti

    call    serial_init16
    movw    $msg16s, %si
    call    print_both
    movw    $msg_s2, %si
    call    print_both
    call    vbe_setup
    call    enable_a20

    movl    0x800C, %eax
    movl    %eax, tmp_lba
    movl    0x8010, %ecx
    movw    $0x2000, %ax
    movw    %ax, %es
    xorw    %bx, %bx
    call    read_lba_hi
    jc      disk_fail

    movl    0x8018, %eax
    movl    %eax, tmp_lba
    movl    0x801C, %ecx
    movw    $0x3000, %ax
    movw    %ax, %es
    xorw    %bx, %bx
    call    read_lba_hi
    jc      disk_fail

    xorw    %ax, %ax
    movw    %ax, %es
    cli
    lgdt    gdt_desc
    movl    %cr0, %eax
    orl     $1, %eax
    movl    %eax, %cr0
    ljmpl   $0x08, $pm_entry

disk_fail:
    movw    $msgdisk, %si
    call    print16
1:
    hlt
    jmp     1b

print16:
    lodsb
    testb   %al, %al
    jz      2f
    movb    $0x0e, %ah
    movw    $0x0007, %bx
    int     $0x10
    jmp     print16
2:
    ret

read_lba_hi:
    pushw   %cx
read_hi_loop:
    cmpw    $0, %cx
    je      read_hi_ok
    movw    %cx, %ax
    cmpw    $32, %ax
    jbe     3f
    movw    $32, %ax
3:
    movzwl  %ax, %esi
    movw    $dap, %di
    movb    $0x10, (%di)
    movb    $0x00, 1(%di)
    movw    %si, 2(%di)
    movw    %bx, 4(%di)
    movw    %es, 6(%di)
    movl    tmp_lba, %eax
    movl    %eax, 8(%di)
    movl    $0, 12(%di)
    movb    $0x42, %ah
    movb    0x7DEE, %dl
    pushw   %si
    pushw   %cx
    movw    $dap, %si
    int     $0x13
    popw    %cx
    popw    %si
    jc      read_hi_fail
    addl    %esi, tmp_lba
    movw    %si, %ax
    shlw    $5, %ax
    movw    %es, %dx
    addw    %ax, %dx
    movw    %dx, %es
    subw    %si, %cx
    jmp     read_hi_loop
read_hi_ok:
    clc
    popw    %cx
    ret
read_hi_fail:
    stc
    popw    %cx
    ret

enable_a20:
    inb     $0x92, %al
    orb     $0x02, %al
    outb    %al, $0x92
    ret

vbe_setup:
    movw    $0x4F01, %ax
    movw    $0x0118, %cx
    movw    $vbe_info, %di
    int     $0x10
    cmpw    $0x004F, %ax
    jne     vbe_fail
    movw    $0x4F02, %ax
    movw    $0x4118, %bx
    int     $0x10
    cmpw    $0x004F, %ax
    jne     vbe_fail
    movl    vbe_info + 0x28, %eax
    movl    %eax, 0x0500
    movw    vbe_info + 0x12, %ax
    movw    %ax, 0x0508
    movw    vbe_info + 0x14, %ax
    movw    %ax, 0x050C
    movw    vbe_info + 0x10, %ax
    movw    %ax, 0x0510
    movb    vbe_info + 0x19, %al
    movb    %al, 0x0514
    movb    $1, 0x0518
    movw    $msg_vbe, %si
    call    print_both
    ret
vbe_fail:
    movb    $0, 0x0518
    movw    $msg_vbe_fail, %si
    call    print_both
    ret

print_both:
    pushw   %si
    call    print16
    popw    %si
print_serial16:
    lodsb
    testb   %al, %al
    jz      8f
    call    serial_putc16
    jmp     print_serial16
8:
    ret

serial_init16:
    movw    $0x3F9, %dx
    xorb    %al, %al
    outb    %al, %dx
    movw    $0x3FB, %dx
    movb    $0x80, %al
    outb    %al, %dx
    movw    $0x3F8, %dx
    movb    $0x01, %al
    outb    %al, %dx
    movw    $0x3F9, %dx
    xorb    %al, %al
    outb    %al, %dx
    movw    $0x3FB, %dx
    movb    $0x03, %al
    outb    %al, %dx
    ret

serial_putc16:
    pushw   %ax
    pushw   %dx
    movb    %al, %ah
9:
    movw    $0x3FD, %dx
    inb     %dx, %al
    testb   $0x20, %al
    jz      9b
    movw    $0x3F8, %dx
    movb    %ah, %al
    outb    %al, %dx
    popw    %dx
    popw    %ax
    ret

drive_off = 0x1C0
drive_guess:.byte 0x80
tmp_lba:    .long 0
msg16s:     .asciz "Val boot 16\r\n"
msg_s2:     .asciz "Val stage2\r\n"
msg_vbe:    .asciz "VBE ready\r\n"
msg_vbe_fail:.asciz "VBE skip\r\n"
msgdisk:    .asciz "disk fail\r\n"
    .align 4
dap:        .space 16
    .align 16
vbe_info:   .space 256

    .align 8
gdt:
    .quad 0
    .quad 0x00CF9A000000FFFF
    .quad 0x00CF92000000FFFF
    .quad 0x00AF9A000000FFFF
    .quad 0x00AF92000000FFFF
gdt_desc:
    .word gdt_desc - gdt - 1
    .long gdt

    .code32
pm_entry:
    movw    $0x10, %ax
    movw    %ax, %ds
    movw    %ax, %es
    movw    %ax, %ss
    /* Wave payload is parked at 0x30000. Page tables and the 32-bit stack
       sit above the payload and below VGA memory at 0xA0000. */
    movl    $0x9F000, %esp

    movw    $0x3F9, %dx
    xorb    %al, %al
    outb    %al, %dx
    movw    $0x3FB, %dx
    movb    $0x80, %al
    outb    %al, %dx
    movw    $0x3F8, %dx
    movb    $0x01, %al
    outb    %al, %dx
    movw    $0x3F9, %dx
    xorb    %al, %al
    outb    %al, %dx
    movw    $0x3FB, %dx
    movb    $0x03, %al
    outb    %al, %dx
    movw    $0x3FA, %dx
    movb    $0xC7, %al
    outb    %al, %dx
    movw    $0x3FC, %dx
    movb    $0x0B, %al
    outb    %al, %dx

    movl    $msg32, %esi
    call    print32

    movl    $0x90000, %edi
    movl    $0x1800, %ecx
    xorl    %eax, %eax
    rep stosl

    movl    $0x91003, 0x90000
    movl    $0x92003, 0x91000
    movl    $0x93003, 0x91008
    movl    $0x94003, 0x91010
    movl    $0x95003, 0x91018

    movl    $0x92000, %edi
    movl    $0x000083, %eax
    movl    $2048, %ecx
fill_pd:
    movl    %eax, (%edi)
    movl    $0, 4(%edi)
    addl    $0x200000, %eax
    addl    $8, %edi
    loop    fill_pd

    movl    %cr4, %eax
    orl     $0x20, %eax
    movl    %eax, %cr4
    movl    $0x90000, %eax
    movl    %eax, %cr3
    movl    $0xC0000080, %ecx
    rdmsr
    orl     $0x100, %eax
    wrmsr
    movl    %cr0, %eax
    orl     $0x80000000, %eax
    movl    %eax, %cr0
    ljmpl   $0x18, $lm_entry

print32:
    movb    (%esi), %al
    testb   %al, %al
    jz      4f
    call    serial_putc32
    incl    %esi
    jmp     print32
4:
    ret

serial_putc32:
    pushl   %eax
    pushl   %edx
    movb    %al, %bl
5:
    movw    $0x3FD, %dx
    inb     %dx, %al
    testb   $0x20, %al
    jz      5b
    movw    $0x3F8, %dx
    movb    %bl, %al
    outb    %al, %dx
    popl    %edx
    popl    %eax
    ret

msg32:      .asciz "Val boot 32\r\n"

    .code64
lm_entry:
    movw    $0x20, %ax
    movw    %ax, %ds
    movw    %ax, %es
    movw    %ax, %ss
    movq    $0x900000, %rsp

    leaq    msg64(%rip), %rsi
    call    print64

    movl    0x8014, %ecx
    movq    $0x20000, %rsi
    movq    $0x200000, %rdi
    rep movsb

    movl    0x8020, %ecx
    movq    $0x30000, %rsi
    movq    $0x401000, %rdi
    rep movsb

    movl    0x802C, %eax
    movl    %eax, 0x3030
    movl    $16, 0x3028
    movl    $64, 0x302C

    leaq    msg_jump(%rip), %rsi
    call    print64
    movq    $0x200000, %rax
    jmp     *%rax

print64:
    movb    (%rsi), %al
    testb   %al, %al
    jz      6f
    call    serial_putc64
    incq    %rsi
    jmp     print64
6:
    ret

serial_putc64:
    pushq   %rax
    pushq   %rdx
    movb    %al, %bl
7:
    movw    $0x3FD, %dx
    inb     %dx, %al
    testb   $0x20, %al
    jz      7b
    movw    $0x3F8, %dx
    movb    %bl, %al
    outb    %al, %dx
    popq    %rdx
    popq    %rax
    ret

msg64:      .asciz "Val boot 64\r\n"
msg_jump:   .asciz "Val jump kernel\r\n"
