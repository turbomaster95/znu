ENTRY(_start)

PHDRS
{
    text PT_LOAD FLAGS(5); /* R | X */
    data PT_LOAD FLAGS(6); /* R | W */
}

SECTIONS
{
    . = 0x400000;

    .text : ALIGN(0x1000) {
        *(.text .text.* .ltext .ltext.*)
    } :text

    .rodata : ALIGN(0x1000) {
        *(.rodata .rodata.* .rodata1 .lrodata .lrodata.*)
    } :text

    .data : ALIGN(0x1000) {
        *(.data .data.* .data1 .ldata .ldata.*)
    } :data

    .bss : ALIGN(0x1000) {
        *(.bss .bss.* .lbss .lbss.* COMMON)
    } :data

    /DISCARD/ : {
        *(.note.GNU-stack .note.gnu.build-id .comment .eh_frame*)
    }
}
