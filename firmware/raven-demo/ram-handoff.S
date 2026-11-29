.syntax unified
.thumb
.section .text.main, "ax", %progbits
#if APP_LOADER
.global jump_application
#else
.global main
#endif
.thumb_func
#if APP_LOADER
jump_application:
#else
main:
#endif
#ifdef RAVEN_HANDOFF_LED
    bl raven_handoff_start
#endif
#ifndef RAM_APP_START
#define RAM_APP_START 0x34184000
#endif
    ldr r0, =RAM_APP_START
    ldr r1, [r0]
    ldr r2, [r0, #4]
#ifndef RAM_APP_STACK
#define RAM_APP_STACK 0x34188000
#endif
    ldr r3, =RAM_APP_STACK
    cmp r1, r3
    bne invalid
    tst r2, #1
    beq invalid
    ldr r3, =(RAM_APP_START + 0x40)
    cmp r2, r3
    blo invalid
    ldr r3, =(RAM_APP_STACK - 0x400)
    cmp r2, r3
    bhs invalid
    ldr r3, =0xE000ED08
    str r0, [r3]
    dsb
    isb
    msr msp, r1
    bx r2
invalid:
#ifdef RAVEN_HANDOFF_LED
    b raven_handoff_stalled
#else
    b invalid
#endif
