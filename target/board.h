/* SPDX-License-Identifier: MIT */
#ifndef BOARD_H
#define BOARD_H
#include "system.h"
#include "cpu.h"
#include "registers.h"
#define IO(n) (*(ioport volatile unsigned int *)(n))
#define BYTE_ADDR(ptr) ((U32)(ptr) << 1)
void dma_addr(Word port, U32 address);
void delay(Word loops);
void start_timers(void);
void serial_init(void);
void init_wipers(void);
Word bus_init(void);
Word bus_online(void);
void bus_shutdown(void);
Word pair(Word address, Word value);
Word latch(Word a);
#endif
