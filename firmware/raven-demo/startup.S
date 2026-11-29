.syntax unified
.thumb

.section .vectors, "a", %progbits
.word __stack_top
.word Reset_Handler
.rept 14
.word Fault_Handler
.endr

.section .text.Reset_Handler, "ax", %progbits
.global Reset_Handler
.thumb_func
Reset_Handler:
    cpsid i
    movs r0, #0
    msr control, r0
    isb
    msr msplim, r0
    ldr r1, =__stack_top
    msr msp, r1

    ldr r1, =0xE000ED08
    ldr r2, =__vector_table
    str r2, [r1]
    dsb
    isb
#ifdef ETH_RGMII_IPERF
    ldr r0, =__bss_start
    ldr r1, =__bss_end
    movs r2, #0
clear_bss:
    cmp r0, r1
    bhs bss_ready
    str r2, [r0], #4
    b clear_bss
bss_ready:
#endif
    bl main

.thumb_func
Fault_Handler:
    b Fault_Handler
