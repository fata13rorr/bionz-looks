/*
 * 2-segment ELF linker script for Sony CXD4132 `/lib/libsonyld.so`.
 *
 * Sony's dynamic linker strictly requires:
 *   - Exactly 2 PT_LOAD segments (PT_LOAD[0] RX starting at va=0, PT_LOAD[1] RW)
 *   - SysV DT_HASH (no GNU hash)
 *   - Lazy binding (no DT_BIND_NOW)
 */

PHDRS {
    text PT_LOAD FILEHDR PHDRS FLAGS(5); /* PF_R | PF_X */
    data PT_LOAD FLAGS(6);               /* PF_R | PF_W */
    dynamic PT_DYNAMIC FLAGS(6);
}

SECTIONS {
    . = 0x0 + SIZEOF_HEADERS;
    .hash           : { *(.hash) } :text
    .dynsym         : { *(.dynsym) } :text
    .dynstr         : { *(.dynstr) } :text
    .rel.dyn        : { *(.rel.dyn) } :text
    .rel.plt        : { *(.rel.plt) } :text
    .plt            : { *(.plt) } :text
    .text           : { *(.text .text.*) } :text
    .rodata         : { *(.rodata .rodata.*) } :text

    . = ALIGN(0x1000);
    .dynamic        : { *(.dynamic) } :data :dynamic
    .got            : { *(.got.plt) *(.got) } :data
    .data           : { *(.data .data.*) } :data
    .bss            : { *(.bss .bss.*) *(COMMON) } :data

    /DISCARD/       : { *(.ARM.exidx*) *(.ARM.extab*) *(.gnu.hash) *(.note*) *(.comment) }
}
