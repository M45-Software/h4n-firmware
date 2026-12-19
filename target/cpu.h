/* SPDX-License-Identifier: MIT */
#ifndef H4N_CPU_H
#define H4N_CPU_H
/* Keep the exact immediate stores. IER0 is replaced as a unit on mode
 * changes. Timer 0 stays enabled and the I2C channel lives in IER1. */
#define ISR interrupt
#define CPU_INSN(instruction) asm(instruction)
#define CPU_NOP() CPU_INSN(" NOP")
#define MASK_IRQ() CPU_INSN(" BSET INTM")
#define UNMASK_IRQ() CPU_INSN(" BCLR INTM")
#define IRQ_DISABLE_ALL() do { \
    CPU_INSN(" MOV #0, mmap(@IER0)"); \
    CPU_INSN(" MOV #0, mmap(@IER1)"); \
} while (0)
#define IRQ_CLEAR_ALL() do { \
    CPU_INSN(" MOV #0xffff, mmap(@IFR0)"); \
    CPU_INSN(" MOV #0xffff, mmap(@IFR1)"); \
} while (0)
#define IRQ_TIMER_ONLY() CPU_INSN(" MOV #0x10, mmap(@IER0)")
#define IRQ_BUS_ENABLE() CPU_INSN(" MOV #0x10, mmap(@IER1)")
#define IRQ_BUS_ACK() CPU_INSN(" MOV #0x10, mmap(@IFR1)")
#define IRQ_MONITOR(mask) do { \
    CPU_INSN(" MOV #0xc200, mmap(@IFR0)"); \
    CPU_INSN(" MOV #" #mask ", mmap(@IER0)"); \
} while (0)
#define IRQ_PLAYBACK() do { \
    CPU_INSN(" MOV #0x200, mmap(@IFR0)"); \
    CPU_INSN(" MOV #0x210, mmap(@IER0)"); \
} while (0)
#endif
