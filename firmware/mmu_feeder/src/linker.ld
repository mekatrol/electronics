/* The linker script gives code and data their addresses. Flash retains the
 * firmware while RAM holds mutable data and the stack. Startup assembly uses
 * the symbols below to prepare C variables.
 */

/* Mark the reset routine as the entry point in the executable file.
 */
ENTRY(Reset_Handler)

MEMORY
{
  /* BTT's LPC1769 bootloader occupies the first 16 KiB of internal flash. */
  FLASH (rx) : ORIGIN = 0x00004000, LENGTH = 496K

  /*
   * LPC1769 has additional AHB SRAM banks. The firmware uses only the contiguous
   * 32 KiB local SRAM region; later drivers may declare explicit AHB sections.
   */
  RAM (rwx) : ORIGIN = 0x10000000, LENGTH = 32K
}

/* The ARM stack grows downward, so the initial stack pointer is one byte
 * past the top of the RAM range.
 */
_estack = ORIGIN(RAM) + LENGTH(RAM);

SECTIONS
{
  /* Write vectors first at the application base and keep them even though
   * hardware, rather than a C reference, uses them.
   */
  .isr_vector : {
    . = ALIGN(4);
    KEEP(*(.isr_vector))
  } > FLASH

  /* Place instructions and read-only constants in flash.
   */
  .text : {
    . = ALIGN(4);
    *(.text*)
    *(.rodata*)
    . = ALIGN(4);
    _etext = .;
  } > FLASH

  /* Reserve RAM for initialized variables and space in flash for their
   * initial bytes. The startup copy uses both sets of addresses.
   */
  .data : {
    . = ALIGN(4);
    _sdata = .;
    _sidata = LOADADDR(.data);
    *(.data*)
    . = ALIGN(4);
    _edata = .;
  } > RAM AT > FLASH

  /* Reserve RAM for zero-initialized static variables without storing a run
   * of zero bytes in the flash image.
   */
  .bss (NOLOAD) : {
    . = ALIGN(4);
    _sbss = .;
    *(.bss*)
    *(COMMON)
    . = ALIGN(4);
    _ebss = .;
  } > RAM
}
