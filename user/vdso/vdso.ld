/* One read-only, executable segment, as Linux's vDSO has. */
SECTIONS
{
    . = SIZEOF_HEADERS;
    .hash : { *(.hash) } :text
    .gnu.hash : { *(.gnu.hash) }
    .dynsym : { *(.dynsym) }
    .dynstr : { *(.dynstr) }
    .gnu.version : { *(.gnu.version) }
    .gnu.version_d : { *(.gnu.version_d) }
    .gnu.version_r : { *(.gnu.version_r) }
    .dynamic : { *(.dynamic) } :text :dynamic
    .rodata : { *(.rodata*) *(.got*) *(.plt*) *(.rela*) } :text     /* the last three are empty, but ld wants them */
    .note : { *(.note.*) } :text :note
    .eh_frame_hdr : { *(.eh_frame_hdr) } :text :eh_frame_hdr
    .eh_frame : { KEEP(*(.eh_frame)) } :text
    . = 0x1000;
    .text : { *(.text*) } :text
    /DISCARD/ : { *(.data*) *(.bss*) *(.comment) }
}
PHDRS
{
    text PT_LOAD FLAGS(5) FILEHDR PHDRS;
    dynamic PT_DYNAMIC FLAGS(4);
    note PT_NOTE FLAGS(4);
    eh_frame_hdr 0x6474e550;
}
VERSION
{
    LINUX_2.6 {
    global:
        clock_gettime; __vdso_clock_gettime;
        gettimeofday; __vdso_gettimeofday;
        clock_getres; __vdso_clock_getres;
        time; __vdso_time;
        getcpu; __vdso_getcpu;
    local: *;
    };
}
