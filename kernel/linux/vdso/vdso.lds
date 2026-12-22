/* One readable, executable piece; the clock's page (lx_vdso.h) lies right before it. */
SECTIONS {
    vvar = . - 4096;
    . = SIZEOF_HEADERS;
    .hash : { *(.hash) } :text
    .gnu.hash : { *(.gnu.hash) }
    .dynsym : { *(.dynsym) }
    .dynstr : { *(.dynstr) }
    .gnu.version : { *(.gnu.version) }
    .gnu.version_d : { *(.gnu.version_d) }
    .note : { *(.note.*) } :text :note
    .dynamic : { *(.dynamic) } :text :dynamic
    .rodata : { *(.rodata*) } :text
    .eh_frame_hdr : { *(.eh_frame_hdr) } :text :eh
    .eh_frame : { KEEP(*(.eh_frame)) } :text
    .text : { *(.text*) } :text
    /DISCARD/ : { *(.data*) *(.bss*) *(.got*) *(.plt*) *(.comment) *(.rela*) }
}
PHDRS { text PT_LOAD FLAGS(5) FILEHDR PHDRS; dynamic PT_DYNAMIC FLAGS(4); note PT_NOTE FLAGS(4); eh PT_GNU_EH_FRAME; }
VERSION { LINUX_2.6 { global: __vdso_*; clock_gettime; gettimeofday; time; clock_getres; local: *; }; }
