/*
 * Hand-written ARM self checks for the qrxarmcore test: flags, shifter carry, conditional
 * execution, addressing modes, block transfers, PC as an operand, exclusive and swap, CP15 and VFP
 * transfers. asm_selftest returns 0, or the number of the first failed check (r11).
 * The driver sets tpidruro = 0x12345678 before the call.
 */
    .syntax unified
    .arm
    .text

#define CHECK add r11, r11, #1
#define EXPECT(reg, val) CHECK; ldr r12, =val; cmp reg, r12; bne fail

    .global asm_selftest
    .type asm_selftest, %function
asm_selftest:
    push {r4-r11, lr}
    mov r10, sp
    mov r11, #0

    /* ADDS carry and zero */
    mvn r0, #0
    adds r1, r0, #1
    CHECK; bne fail
    CHECK; bcc fail
    CHECK; bvs fail
    CHECK; bmi fail
    /* signed overflow */
    mvn r0, #0x80000000
    adds r1, r0, #1
    CHECK; bvc fail
    CHECK; bpl fail
    CHECK; bcs fail
    /* SUBS borrow, CMP equal */
    mov r0, #0
    subs r1, r0, #1
    CHECK; bcs fail
    CHECK; bpl fail
    mov r0, #5
    cmp r0, #5
    CHECK; bne fail
    CHECK; bcc fail            /* 11 */
    /* 64-bit add with ADC, subtract with SBC */
    mvn r0, #0
    mov r1, #1
    adds r0, r0, #1
    adc r1, r1, #0
    EXPECT(r0, 0)
    EXPECT(r1, 2)
    mov r0, #0
    mov r1, #5
    subs r0, r0, #1
    sbc r1, r1, #0
    EXPECT(r0, 0xFFFFFFFF)     /* 14 */
    EXPECT(r1, 4)              /* 15 */
    /* RSB, RSC */
    mov r1, #30
    rsb r0, r1, #100
    EXPECT(r0, 70)
    cmp r0, r0                 /* C = 1 */
    rsc r0, r1, #100
    EXPECT(r0, 70)
    /* RRX */
    cmp r0, r0
    mov r2, #2
    movs r3, r2, rrx
    CHECK; bcs fail
    EXPECT(r3, 0x80000001)
    /* register shifts by 32 and more */
    mov r2, #1
    mov r3, #32
    movs r4, r2, lsl r3
    CHECK; bcc fail            /* C = bit 0 */
    EXPECT(r4, 0)
    mvn r2, #0
    mov r3, #33
    movs r4, r2, lsr r3
    CHECK; bcs fail            /* 23 */
    EXPECT(r4, 0)
    mov r2, #0x80000000
    mov r3, #40
    movs r4, r2, asr r3
    CHECK; bcc fail            /* 25 */
    EXPECT(r4, 0xFFFFFFFF)
    ldr r2, =0x80000001
    mov r3, #32
    movs r4, r2, ror r3
    CHECK; bcc fail            /* 27 */
    EXPECT(r4, 0x80000001)
    mov r3, #0x104             /* only the low byte counts: 4 */
    mov r4, r2, ror r3
    EXPECT(r4, 0x18000000)
    /* immediate with rotation sets C from bit 31 */
    movs r0, #0x80000000
    CHECK; bcc fail
    CHECK; bpl fail
    /* TST, TEQ, logical carry from shifter */
    mov r0, #0xF0
    tst r0, #0x0F
    CHECK; bne fail
    teq r0, #0xF0
    CHECK; bne fail
    mov r1, #3
    movs r2, r1, lsr #1        /* C = 1 */
    CHECK; bcc fail
    /* conditional execution */
    mov r0, #10
    mov r1, #3
    cmp r0, r1
    movgt r2, #1
    movle r2, #2
    addge r2, r2, #4
    sublt r2, r2, #100
    EXPECT(r2, 5)
    cmp r1, r0
    movhi r3, #7
    movls r3, #9
    EXPECT(r3, 9)

    /* block transfers in all four modes */
    sub sp, sp, #64
    mov r4, sp
    mov r0, #1
    mov r1, #2
    mov r2, #3
    add r5, r4, #32
    stmdb r5!, {r0-r2}         /* r5 = r4+20 */
    sub r6, r5, r4
    EXPECT(r6, 20)
    ldr r6, [r4, #24]
    EXPECT(r6, 2)
    ldmia r5!, {r7-r9}
    EXPECT(r9, 3)
    sub r6, r5, r4
    EXPECT(r6, 32)             /* 39 */
    stmib r4, {r0, r2}         /* [r4+4] = 1, [r4+8] = 3 */
    ldr r6, [r4, #8]
    EXPECT(r6, 3)
    add r5, r4, #8
    ldmda r5, {r7, r8}         /* r7 = [r4+4], r8 = [r4+8] */
    EXPECT(r7, 1)
    add r5, r4, #16
    stmda r5!, {r1, r2}        /* [r4+12] = 2, [r4+16] = 3, r5 = r4+8 */
    ldmib r5!, {r7, r8}        /* r7 = [r4+12], r8 = [r4+16], r5 = r4+16 */
    EXPECT(r7, 2)
    sub r6, r5, r4
    EXPECT(r6, 16)             /* 43 */

    /* load/store addressing */
    mov r0, #0x11
    str r0, [r4]
    mov r0, #0x22
    str r0, [r4, #4]
    mov r0, #0x33
    str r0, [r4, #8]
    mov r1, r4
    mov r2, #1
    ldr r0, [r1, r2, lsl #2]!
    EXPECT(r0, 0x22)
    sub r6, r1, r4
    EXPECT(r6, 4)
    ldr r0, [r1], #4
    EXPECT(r0, 0x22)
    sub r6, r1, r4
    EXPECT(r6, 8)              /* 47 */
    mvn r2, #3                 /* -4 */
    ldrb r0, [r1], -r2, asr #32 /* -1, so -(-1) */
    EXPECT(r0, 0x33)
    sub r6, r1, r4
    EXPECT(r6, 9)              /* 49 */

    /* halfword and doubleword with writeback */
    ldr r0, =0x8899AABB
    str r0, [r4]
    mov r1, r4
    ldrsh r2, [r1, #2]!
    EXPECT(r2, 0xFFFF8899)
    ldrh r2, [r1], #-2
    EXPECT(r2, 0x8899)
    sub r6, r1, r4
    EXPECT(r6, 0)              /* 52 */
    mov r2, #0x55
    mov r3, #0x66
    strd r2, r3, [r1, #8]!
    ldrd r6, r7, [r4, #8]
    EXPECT(r7, 0x66)           /* 53 */
    sub r6, r1, r4
    EXPECT(r6, 8)              /* 54 */
    ldrsb r2, [r4, #3]
    EXPECT(r2, 0xFFFFFF88)     /* 55 */

    /* SWP, LDREX/STREX */
    mov r0, #0x77
    str r0, [r4]
    mov r1, #0x99
    swp r2, r1, [r4]
    EXPECT(r2, 0x77)
    ldr r2, [r4]
    EXPECT(r2, 0x99)
    ldrex r2, [r4]
    add r2, r2, #1
    strex r3, r2, [r4]
    EXPECT(r3, 0)              /* 58 */
    strex r3, r2, [r4]         /* the monitor is open now: fails */
    EXPECT(r3, 1)              /* 59 */
    ldr r2, [r4]
    EXPECT(r2, 0x9A)           /* 60 */

    /* PC as an operand, STR pc, MOV pc */
    adr r0, 1f
    add r1, pc, #0             /* reads as this instruction + 8 */
1:  sub r1, r1, r0
    EXPECT(r1, 4)
    str pc, [r4]
2:  ldr r0, [r4]
    adr r1, 2b
    sub r0, r0, r1
    EXPECT(r0, 4)              /* STR pc stores the instruction + 8 */
    adr r0, 3f
    mov pc, r0
    b fail
3:  CHECK                      /* 63 */

    /* BLX register, ldr pc, pop {pc} */
    adr r0, sub_ret7
    blx r0
    EXPECT(r0, 7)
    adr r0, 4f
    push {r0}
    ldr pc, [sp], #4
    b fail
4:  CHECK                      /* 65 */
    bl sub_pop
    EXPECT(r0, 9)              /* 66 */

    /* multiplies */
    mov r0, #0
    mov r1, #5
    muls r2, r0, r1
    CHECK; bne fail
    ldr r0, =0x80000000
    mov r1, #4
    umull r2, r3, r0, r1
    EXPECT(r3, 2)              /* 68 */
    mov r2, #1
    mov r3, #0
    mvn r1, #0                 /* -1 */
    smlal r2, r3, r0, r1       /* 1 + 2^31 */
    EXPECT(r2, 0x80000001)
    EXPECT(r3, 0)              /* 70 */
    smulls r2, r3, r0, r0      /* 2^62 */
    CHECK; bmi fail            /* 72 */
    EXPECT(r3, 0x40000000)

    /* MSR/MRS */
    msr APSR_nzcvq, #0xF0000000
    CHECK; bpl fail
    CHECK; bne fail
    CHECK; bcc fail
    CHECK; bvc fail            /* 76 */
    mrs r0, apsr
    and r0, r0, #0xF8000000
    EXPECT(r0, 0xF0000000)     /* 77 */
    msr APSR_nzcvq, #0

    /* CP15 TPIDRURO */
    mrc p15, 0, r0, c13, c0, 3
    EXPECT(r0, 0x12345678)

    /* VFP transfers */
    vpush {d8-d9}
    ldr r0, =0x3FF00000
    mov r1, #0
    vmov d8, r1, r0            /* 1.0 */
    vmov r2, r3, d8
    EXPECT(r3, 0x3FF00000)
    vmov.32 r2, d8[1]
    EXPECT(r2, 0x3FF00000)     /* 80 */
    vmov s18, s19, r0, r1
    vmov r2, s18
    EXPECT(r2, 0x3FF00000)     /* 81 */
    vmov r2, s17               /* high half of d8 */
    EXPECT(r2, 0x3FF00000)     /* 82 */
    add r5, r4, #16
    vstmdb r5!, {d8-d9}
    sub r6, r5, r4
    EXPECT(r6, 0)              /* 83 */
    vldmia r5!, {s0-s3}
    vmov r2, s1
    EXPECT(r2, 0x3FF00000)     /* 84 */
    ldr r0, =0x7FF80000        /* NaN */
    vmov d9, r1, r0
    vcmp.f64 d8, d9
    vmrs APSR_nzcv, fpscr
    CHECK; bvc fail            /* unordered */
    vcmp.f64 d8, d8
    vmrs APSR_nzcv, fpscr
    CHECK; bne fail            /* 86 */
    vpop {d8-d9}

    add sp, sp, #64
    mov r0, #0
    pop {r4-r11, pc}
fail:
    mov sp, r10
    mov r0, r11
    pop {r4-r11, pc}
    .ltorg

sub_ret7:
    mov r0, #7
    bx lr
sub_pop:
    push {r4, lr}
    mov r0, #9
    pop {r4, pc}
