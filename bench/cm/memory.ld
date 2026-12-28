ENTRY(_start)
MEMORY {
    ram (rwx) : ORIGIN = 0, LENGTH = 64K
}
SECTIONS {
    .text : { *(.text.entry) *(.text .text.*) } > ram
    .rodata : { *(.rodata*) *(.srodata*) } > ram
    .data : { *(.data*) *(.sdata*) } > ram
    .bss (NOLOAD) : { *(.bss*) *(.sbss*) *(COMMON) } > ram
    ASSERT(. <= 60K, "Less than 4 KiB for the RV32 stack")
}
