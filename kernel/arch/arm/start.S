/*
 * SurfaceRT_OS - ARMv7-A kernel entry (Cortex-A15 on T114, Cortex-A9 on T30)
 *
 * Entered from the UEFI loader with:
 *   r0 = physical address of struct srt_bootinfo
 *   r1 = SRT_BOOT_MAGIC
 *   MMU on, identity mapped, at the load address chosen by the loader.
 *   Tegra 4 firmware may hand over at EL2 (HYP), so normalize to EL1 (SVC),
 *   clean & invalidate all D-cache levels while caches are still coherent,
 *   drop firmware MMU/cache state, clear .bss, and enter C.
 */

    .syntax unified
    .arch_extension virt
    .arm
    .section .text.start, "ax"
    .global _start
    .type _start, %function
_start:
    /* Preserve r0=bootinfo, r1=magic in r11/r10 across early init. */
    mov     r11, r0
    mov     r10, r1

    /* Mask all interrupts and aborts. */
    cpsid   aif

    /*
     * Tegra 4 (Cortex-A15) firmware may hand over at EL2 (HYP mode).
     * Turn the hypervisor into a clean pass-through and drop to EL1 (SVC).
     */
    mrs     r0, cpsr
    and     r0, r0, #0x1f
    cmp     r0, #0x1a                /* HYP mode? */
    bne     1f

    mrc     p15, 4, r0, c1, c1, 0    /* HCR */
    bic     r0, r0, #(1 << 0)        /* VM  */
    bic     r0, r0, #(1 << 3)        /* IMO */
    bic     r0, r0, #(1 << 4)        /* FMO */
    bic     r0, r0, #(1 << 5)        /* AMO */
    mcr     p15, 4, r0, c1, c1, 0
    mov     r0, #0
    mcr     p15, 4, r0, c1, c1, 2    /* HCPTR: no coprocessor traps */
    mcr     p15, 4, r0, c1, c1, 3    /* HSTR:  no CP15 traps */
    mov     r0, #3                   /* CNTHCTL: EL1PCTEN | EL1PCEN */
    mcr     p15, 4, r0, c14, c1, 0
    mov     r0, #0
    mov     r1, #0
    mcrr    p15, 4, r0, r1, c14      /* CNTVOFF = 0 */
    isb

    adr     r0, 1f
    msr     elr_hyp, r0
    mrs     r0, cpsr
    bic     r0, r0, #0x1f
    orr     r0, r0, #0xd3            /* SVC (0x13) + IRQ/FIQ masked (0xC0) */
    msr     spsr_hyp, r0
    eret

1:
    /* Ensure SVC mode with IRQ/FIQ masked. */
    mrs     r0, cpsr
    bic     r0, r0, #0x1f
    orr     r0, r0, #0x13
    orr     r0, r0, #0xc0
    msr     cpsr_c, r0

    /*
     * Follow ARMv7 ARM B2.2.7: disable MMU, D-cache, I-cache, branch prediction,
     * and High Vectors (V) first so no new cache lines are allocated while
     * cleaning & invalidating every D-cache level to PoC.
     */
    mrc     p15, 0, r0, c1, c0, 0
    bic     r0, r0, #(1 << 0)        /* M: MMU          */
    bic     r0, r0, #(1 << 2)        /* C: D-cache      */
    bic     r0, r0, #(1 << 11)       /* Z: branch pred  */
    bic     r0, r0, #(1 << 12)       /* I: I-cache      */
    bic     r0, r0, #(1 << 13)       /* V: low vectors (use VBAR) */
    mcr     p15, 0, r0, c1, c0, 0
    dsb
    isb

    /* Clean & invalidate every level of D-cache up to PoC using registers only
     * (no literal-pool memory reads inside the loop). Never touches r10/r11. */
    mrc     p15, 1, r0, c0, c0, 1    /* CLIDR */
    ands    r3, r0, #0x07000000      /* LoC bits 26:24 */
    mov     r3, r3, lsr #23          /* LoC * 2 */
    beq     5f
    mov     r9, #0                   /* level * 2 */
2:
    add     r2, r9, r9, lsr #1       /* level * 3 */
    mov     r1, r0, lsr r2
    and     r1, r1, #7
    cmp     r1, #2
    blt     4f                       /* no data or unified cache at this level */
    mcr     p15, 2, r9, c0, c0, 0    /* CSSELR = level << 1 */
    isb
    mrc     p15, 1, r1, c0, c0, 0    /* CCSIDR */
    and     r2, r1, #7
    add     r2, r2, #4               /* r2 = log2(line_size) */
    movw    r4, #0x3ff
    ands    r4, r4, r1, lsr #3       /* r4 = max way index */
    clz     r5, r4                   /* r5 = bit position of way in DCCISW */
    movw    r7, #0x7fff
    ands    r7, r7, r1, lsr #13      /* r7 = max set index */
3:
    mov     r6, r7                   /* r6 = set counter */
31:
    orr     r8, r9, r4, lsl r5
    orr     r8, r8, r6, lsl r2
    mcr     p15, 0, r8, c7, c14, 2   /* DCCISW */
    subs    r6, r6, #1
    bge     31b
    subs    r4, r4, #1
    bge     3b
4:
    add     r9, r9, #2
    cmp     r3, r9
    bgt     2b
5:
    mov     r0, #0
    mcr     p15, 2, r0, c0, c0, 0    /* reset CSSELR */
    dsb
    isb

    /* Invalidate I-cache, branch predictor, and TLBs. */
    mov     r0, #0
    mcr     p15, 0, r0, c7, c5, 0    /* ICIALLU */
    mcr     p15, 0, r0, c7, c5, 6    /* BPIALL  */
    mcr     p15, 0, r0, c8, c7, 0    /* TLBIALL */
    dsb
    isb

    /* Set up the SVC boot stack. */
    ldr     sp, =__stack_top

    /* Clear .bss. */
    ldr     r0, =__bss_start
    ldr     r1, =__bss_end
    mov     r2, #0
6:  cmp     r0, r1
    strlo   r2, [r0], #4
    blo     6b

    /* Hand boot arguments to C. */
    mov     r0, r11
    mov     r1, r10
    bl      arm_early_init

7:  wfi
    b       7b
    .size _start, . - _start

/* 16 KiB boot stack */
    .section .bss
    .balign 16
    .global __stack_bottom
__stack_bottom:
    .space 16384
    .global __stack_top
__stack_top:

    .section .text
    .global arm_cpu_id
    .type arm_cpu_id, %function
arm_cpu_id:
    mrc     p15, 0, r0, c0, c0, 5    /* MPIDR */
    and     r0, r0, #0xff
    bx      lr
    .size arm_cpu_id, . - arm_cpu_id
