/* Link jell-o programs with: gcc -static -nostdlib -T jo.ld ...
 * Captures the section spellings ulibc objects actually emit (.ltext etc.)
 * plus init/fini arrays, so nothing executable lands outside
 * [__jo_start, __jo_mem_end) and gets truncated away by mkjo. */
ENTRY(_start)
SECTIONS {
    . = 0x400000;                       /* must match --load-vaddr */
    __jo_start = .;
    .text   : { *(.text._start) *(.text .text.*) *(.ltext .ltext.*) }
    .rodata : { *(.rodata .rodata.*) *(.lrodata .lrodata.*) }
    .data   : { *(.data .data.*) *(.ldata .ldata.*)
                *(.init_array .init_array.*) *(.fini_array .fini_array.*)
                *(.preinit_array .preinit_array.*) *(.ctors .dtors) *(.sdata .sdata.*) }
    __jo_image_end = .;                 /* end of file-backed bytes */
    .bss    : { *(.bss .bss.*) *(.lbss .lbss.*) *(.sbss .sbss.*) *(COMMON) }
    __jo_mem_end = ALIGN(4096);
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.llvm_addrsig) }
}
