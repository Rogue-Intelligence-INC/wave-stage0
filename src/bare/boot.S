/* 16-bit BIOS boot sector. Loads stage2 from LBA 1 to 0x8000. */

    .code16
    .global _start
_start:
    cli
    xorw    %ax, %ax
    movw    %ax, %ds
    movw    %ax, %es
    movw    %ax, %ss
    movw    $0x7c00, %sp
    movb    %dl, drive
    movb    %dl, 0x7DEE
    sti

    movw    $msg16, %si
    call    print16

    movw    $0x8000, %bx
    movw    $1, %si
    movzbw  stage2_secs, %cx
    call    read_lba
    jc      disk_fail
    ljmp    $0x0000, $0x8040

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

/* SI = LBA, CX = count, BX = dest, ES = 0 */
read_lba:
    movw    $dap, %di
    movb    $0x10, (%di)
    movb    $0x00, 1(%di)
    movw    %cx, 2(%di)
    movw    %bx, 4(%di)
    movw    $0x0000, 6(%di)
    movw    %si, 8(%di)
    movw    $0, 10(%di)
    movl    $0, 12(%di)
    movb    $0x42, %ah
    movb    drive, %dl
    movw    $dap, %si
    int     $0x13
    ret

drive:       .byte 0
msg16:       .asciz "Val boot 16\r\n"
msgdisk:     .asciz "disk fail\r\n"
    .align 4
dap:         .space 16

    .org 0x1F0
stage2_secs: .byte 8
    .org 0x1FE
    .word 0xAA55
