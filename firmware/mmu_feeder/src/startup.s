/* Cortex-M3 startup code. The bootloader transfers control to this image.
 * The vector table provides the initial stack address plus the addresses the
 * CPU uses for reset, faults and interrupts. The reset handler prepares RAM
 * before entering C.
 */

/* Use the Cortex-M3 Thumb instruction set and GNU assembler's unified
 * syntax.
 */
.syntax unified
.cpu cortex-m3
.thumb

.global g_pfnVectors
.global Reset_Handler
.global Default_Handler

/* The linker places this table at the start of the application flash region.
 */
.section .isr_vector, "a", %progbits
.align 2
.type g_pfnVectors, %object

g_pfnVectors:
  /* The first word is the initial stack pointer. Subsequent words are
   * handlers or reserved slots in the order required by the processor.
   */
  .word _estack
  .word Reset_Handler
  .word NMI_Handler
  .word HardFault_Handler
  .word MemManage_Handler
  .word BusFault_Handler
  .word UsageFault_Handler
  .word 0
  .word 0
  .word 0
  .word 0
  .word SVC_Handler
  .word DebugMon_Handler
  .word 0
  .word PendSV_Handler
  .word SysTick_Handler
  /* External IRQ 0 is the watchdog. Timer 0 (IRQ 1) generates stepper
   * edges and Timer 1 (IRQ 2) clocks the driver UART. Native USB device
   * events use IRQ 24. Unused slots go to the fault handler.
   */
  .word Default_Handler
  .word TIMER0_IRQHandler
  .word TIMER1_IRQHandler
  .rept 21
  .word Default_Handler
  .endr
  .word USB_IRQHandler
  .rept 10
  .word Default_Handler
  .endr

.size g_pfnVectors, . - g_pfnVectors

.section .text.Reset_Handler, "ax", %progbits
.type Reset_Handler, %function
Reset_Handler:
  /* Mask ordinary interrupts while the runtime and vector base are being set
   * up.
   */
  cpsid i

  /* The BTT bootloader launches this image above address zero. Point VTOR at
     the application's vector table before interrupts are ever enabled. */
  ldr r0, =0xE000ED08
  ldr r1, =g_pfnVectors
  str r1, [r0]

  /* The linker marks the start and end of BSS, the RAM for static variables
   * with zero initial values. Clear it one aligned word at a time.
   */
  ldr r0, =_sbss
  ldr r1, =_ebss
  movs r2, #0

zero_bss:
  cmp r0, r1
  bcc zero_bss_word
  b copy_data_start

zero_bss_word:
  str r2, [r0]
  adds r0, r0, #4
  b zero_bss

copy_data_start:
  /* The initialized data section lives in RAM during execution, but the
   * linker stores its initial values in flash. Copy from the flash load
   * address to the RAM bounds.
   */
  ldr r0, =_sdata
  ldr r1, =_edata
  ldr r2, =_sidata

copy_data:
  cmp r0, r1
  bcc copy_data_word
  b call_main

copy_data_word:
  ldr r3, [r2]
  str r3, [r0]
  adds r0, r0, #4
  adds r2, r2, #4
  b copy_data

call_main:
  /* Enter C after RAM is ready. If main ever returns, park here because
   * there is no operating system to return to.
   */
  bl main
  b .

.size Reset_Handler, . - Reset_Handler

.section .text.Default_Handler, "ax", %progbits
.type Default_Handler, %function
Default_Handler:
  /* Apply the firmware fault response and park. An already running watchdog
   * can reset the board when refreshes stop.
   */
  bl hal_fault
  b .

.size Default_Handler, . - Default_Handler

/* Weak aliases supply defaults for core exceptions. A strong definition such
 * as the C SysTick handler overrides its alias.
 */
.weak NMI_Handler
.thumb_set NMI_Handler, Default_Handler
.weak HardFault_Handler
.thumb_set HardFault_Handler, Default_Handler
.weak MemManage_Handler
.thumb_set MemManage_Handler, Default_Handler
.weak BusFault_Handler
.thumb_set BusFault_Handler, Default_Handler
.weak UsageFault_Handler
.thumb_set UsageFault_Handler, Default_Handler
.weak SVC_Handler
.thumb_set SVC_Handler, Default_Handler
.weak DebugMon_Handler
.thumb_set DebugMon_Handler, Default_Handler
.weak PendSV_Handler
.thumb_set PendSV_Handler, Default_Handler
.weak SysTick_Handler
.thumb_set SysTick_Handler, Default_Handler
