/*
 * Return-stub variant of the GameCube crt0 by Costis (costis@gbaemu.com),
 * adapted from the libogc/dolxz startup code in ../stub/source/start.S.
 * The STUBHAXX header and reset sequence replace the DOL loader's argv and
 * payload handling.
 */
#include "asm.h"

    .section .init,"ax",@progbits
    .globl _start
_start:
    b       startup
    .ascii  "STUBHAXX"
    .long   0

startup:
    bl      __InitBATS
    bl      __InitGPRS
    bl      __InitHardware
    bl      __InitSystem

    lis     r3,__bss_start@h
    ori     r3,r3,__bss_start@l
    li      r4,0
    lis     r5,__bss_end@h
    ori     r5,r5,__bss_end@l
    sub     r5,r5,r3
    bl      _memset
    bl      _main

    /* Visit all four cache lines before running the reset sequence. */
    b       .Lprime_delay
.Lreset:
    mfspr   r8,HID0
    ori     r8,r8,8
    mtspr   HID0,r8
    isync
    sync
    nop
    b       .Ldelay

.Lprime_delay:
    b       .Lprime_pi
.Ldelay:
    mftb    r5
.Lwait:
    mftb    r6
    sub     r7,r6,r5
    cmplwi  r7,0x1124
    blt     .Lwait
    nop
    b       .Lpi

.Lprime_pi:
    b       .Lprime_spin
.Lpi:
    /* As in the release, the second PI reset write uses r3 unchanged
     * since the end of _memset. The compiled _main does not touch r3. */
    lis     r8,0xcc00
    ori     r8,r8,0x3000
    li      r4,3
    stw     r4,0x24(r8)
    stw     r3,0x24(r8)
    nop
    b       .Lspin

.Lprime_spin:
    b       .Lprimed
.Lspin:
    nop
    b       .Lspin
.Lprimed:
    b       .Lreset

__InitGPRS:
    /* Leave the ABI's r2 and r13 alone. Set up r1 separately. */
    .irp    reg,0,3,4,5,6,7,8,9,10,11,12,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    li      \reg,0
    .endr
    lis     sp,__crt0stack@h
    ori     sp,sp,__crt0stack@l
    addi    sp,sp,-4
    stw     r0,0(sp)
    stwu    sp,-56(sp)
    blr

__InitHardware:
    mfmsr   r3
    ori     r3,r3,MSR_FP
    mtmsr   r3
    mflr    r31
    bl      __InitPS
    bl      __InitFPRS
    bl      __InitCache
    mtlr    r31
    blr

/* r3 = address, r4 = fill word, r5 = byte count.
 * Keep crt0's original three-bit tail mask and post-loop pointer. */
_memset:
    clrlwi. r6,r5,29
    srwi    r5,r5,2
    subi    r3,r3,4
    mtctr   r5
1:  stwu    r4,4(r3)
    bdnz    1b
    cmplwi  r6,0
    beq     3f
2:  stbu    r4,1(r3)
    addic.  r6,r6,-1
    bne+    2b
3:  blr
