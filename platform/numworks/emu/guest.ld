/*
 * guest.ld - memory map of the emulated calculator (see nwemu.h, change both
 * together). QEMU machine: mps2-an500 (Cortex-M7).
 *
 * The app's .data + .bss must fit NW_RAM_LENGTH, passed by the build
 * (E_NUMWORKS_RAM_LENGTH): the real external-app RAM of the calculator. A
 * bigger app fails to link, as it fails to install on the device.
 */
ENTRY(nw_reset)

MEMORY
{
    VECTORS (rx)  : ORIGIN = 0x00000000, LENGTH = 0x400
    FLASH   (rx)  : ORIGIN = 0x00000400, LENGTH = 0x00300000 - 0x400
    OS      (rx)  : ORIGIN = 0x00300000, LENGTH = 0x00100000
    RAM     (rwx) : ORIGIN = 0x20000000, LENGTH = NW_RAM_LENGTH
}

SECTIONS
{
    .vectors : { KEEP(*(.vectors)) } > VECTORS

    /* The emulator's own code first, so that .text below does not take it. The
     * pattern names the object of guest.c as CMake does (guest.c.obj). */
    .os : {
        */guest.c.o*(.text .text.* .rodata .rodata.*)
        . = ALIGN(4);
    } > OS

    .text : {
        *(.text .text.*)
        *(.glue_7 .glue_7t .vfp11_veneer .v4_bx)
    } > FLASH

    .rodata : {
        KEEP(*(.rodata.eadk_app_name))
        KEEP(*(.rodata.eadk_api_level))
        *(.rodata .rodata.*)
        . = ALIGN(4);
    } > FLASH

    .ARM.extab : { *(.ARM.extab*) } > FLASH
    .ARM.exidx : {
        __exidx_start = .;
        *(.ARM.exidx*)
        __exidx_end = .;
    } > FLASH

    .data : ALIGN(8) {
        _data_start = .;
        *(.data .data.*)
        . = ALIGN(4);
        _data_end = .;
    } > RAM AT > FLASH
    _data_load = LOADADDR(.data);

    .bss (NOLOAD) : ALIGN(8) {
        _bss_start = .;
        *(.bss .bss.* COMMON)
        . = ALIGN(4);
        _bss_end = .;
        end = .;
    } > RAM
}

/* The names nwlink's linker script gives to the app's whole RAM, which
 * main_numworks.c clears before leaving. */
_data_section_start_ram = ORIGIN(RAM);
_heap_end = ORIGIN(RAM) + LENGTH(RAM);

/* A pattern that stops matching would put the startup code in the timed flash,
 * and the run would hang. */
ASSERT(nw_reset >= ORIGIN(OS), "guest.c is not in the OS region: check the pattern of .os")
