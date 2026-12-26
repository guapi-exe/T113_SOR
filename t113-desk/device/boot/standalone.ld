ENTRY(boot_logo)
SECTIONS {
    . = 0x42000000;
    .text : { KEEP(*(.entry)) *(.text .text.*) }
    .rodata : { *(.rodata .rodata.*) }
    .data : { *(.data .data.*) }
    .bss (NOLOAD) : { *(.bss .bss.* COMMON) }
    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.note*) }
    ASSERT(boot_logo == 0x42000000, "wrong U-Boot entry")
    ASSERT(SIZEOF(.bss) == 0, "no implicit runtime initialization")
    ASSERT(. < 0x42020000, "stage too large")
}
