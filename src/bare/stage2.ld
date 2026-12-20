ENTRY(stage2_entry)
SECTIONS {
    . = 0x8000;
    .text : { *(.text*) *(.rodata*) *(.data*) }
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame) }
}
