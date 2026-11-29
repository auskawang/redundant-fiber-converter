ENTRY(Reset_Handler)

MEMORY
{
    /* Secure AXISRAM2, above the Boot ROM image header area. */
    RAM (rwx) : ORIGIN = (DEFINED(__iperf_image) || DEFINED(__raven_dom_image)) ? 0x341A0000 : DEFINED(__app_image) ? (DEFINED(__sfp_live_image) ? 0x34183000 : 0x34184000) : 0x34180400,
                LENGTH = (DEFINED(__iperf_image) || DEFINED(__raven_dom_image)) ? 256K : DEFINED(__app_image) ? (DEFINED(__sfp_live_image) ? 20K : 16K) : 15K
}

__stack_top = ORIGIN(RAM) + LENGTH(RAM);

SECTIONS
{
    .vectors :
    {
        __vector_table = .;
        KEEP(*(.vectors))
    } > RAM

    .text : { *(.text*) *(.rodata*) } > RAM
    .data : { *(.data*) } > RAM
    .bss (NOLOAD) : { . = ALIGN(4); __bss_start = .; *(.bss*) *(COMMON) . = ALIGN(4); __bss_end = .; } > RAM

    ASSERT(DEFINED(__iperf_image) || SIZEOF(.bss) == 0, "Add BSS initialization to startup before using zero-initialized globals")
    ASSERT(!DEFINED(__iperf_image) || . <= __stack_top - 8192, "Reserve 8 KiB for the iperf stack")
    ASSERT(. <= __stack_top - 1024, "Reserve 1 KiB for the stack")
    ASSERT(!DEFINED(__bridge_image) || DEFINED(__raven_dom_image) || . <= 0x34187000, "RAVEN bridge image overlaps diagnostic SRAM")
    ASSERT(!DEFINED(__sfp_live_image) || . <= 0x34187000, "SFP live image overlaps ADC and Ethernet diagnostic SRAM")
}
