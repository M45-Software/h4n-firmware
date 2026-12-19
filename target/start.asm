/* SPDX-License-Identifier: MIT */
#include "layout.h"
; Establish the C55x large-model ABI before the first C call.
    .mmregs
    .def entry
    .ref _begin, _tick_irq, _tx_irq, _rx_irq, _rx1_irq, _bus_irq, _unused_irq
    .sect ".boot"
entry:
    BSET INTM
    BCLR C54CM
    BSET CPL
    BSET ARMS
    BSET SXMD
    BCLR M40
    BCLR SATD
    BCLR FRCT
    BCLR SATA
    BCLR SMUL
    BCLR RDM
    MOV #0, mmap(@DP)
    MOV #0, mmap(@DPH)
    MOV #0, mmap(@CDP)
    MOV #0, mmap(@CDPH)
    MOV #0, mmap(@ST2_55)
    BSET ARMS
    MOV #0, mmap(@IER0)
    MOV #0, mmap(@IER1)
    MOV #0, mmap(@SPH)
    MOV #SP_WORD, mmap(@SP)
    MOV #SSP_WORD, mmap(@SSP)
    MOV #(VECTOR_BASE >> 8), mmap(@IVPD)
    MOV #(VECTOR_BASE >> 8), mmap(@IVPH)
    CALL #_begin
halt: B #halt
    .sect "vectors"
    .ivec entry, USE_RETA
    .ivec _unused_irq    ; 1
    .ivec _unused_irq    ; 2
    .ivec _unused_irq    ; 3
    .ivec _tick_irq    ; 4
    .ivec _unused_irq    ; 5
    .ivec _unused_irq    ; 6
    .ivec _unused_irq    ; 7
    .ivec _unused_irq    ; 8
    .ivec _tx_irq    ; 9
    .ivec _unused_irq    ; 10
    .ivec _unused_irq    ; 11
    .ivec _unused_irq    ; 12
    .ivec _unused_irq    ; 13
    .ivec _rx_irq    ; 14
    .ivec _rx1_irq    ; 15
    .ivec _unused_irq    ; 16
    .ivec _unused_irq    ; 17
    .ivec _unused_irq    ; 18
    .ivec _unused_irq    ; 19
    .ivec _bus_irq    ; 20
    .ivec _unused_irq    ; 21
    .ivec _unused_irq    ; 22
    .ivec _unused_irq    ; 23
    .ivec _unused_irq    ; 24
    .ivec _unused_irq    ; 25
    .ivec _unused_irq    ; 26
    .ivec _unused_irq    ; 27
    .ivec _unused_irq    ; 28
    .ivec _unused_irq    ; 29
    .ivec _unused_irq    ; 30
    .ivec _unused_irq    ; 31
