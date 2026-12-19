/* SPDX-License-Identifier: MIT */
#include "board.h"

void dma_addr(Word port, U32 address)
{
    IO(port) = (Word)address;
    IO(port + 1) = (Word)(address >> 16);
}
void delay(Word loops)
{
    while (loops--) {
        CPU_NOP();
    }
}
Word *slot(Word i)
{
    return (Word *)WORD_ADDRESS(slot_address(i));
}
ISR void tick_irq(void)
{
    ++ticks;
}
ISR void unused_irq(void) {}
static void release_latch(Word audio_ready)
{
    volatile Word pins;
    Word i;
    MASK_IRQ();
    IRQ_DISABLE_ALL();
    IRQ_CLEAR_ALL();
    /* Keep the separate port read and write used by stock at 0xd7fd55. */
    pins = IO(GPIO_DATA);
    IO(GPIO_DATA) = pins & 0xff7f;
    /* Stock continues with four silent words and IDLE if power persists. */
    if (audio_ready) {
        for (i = 0; i < 4; ++i) {
            IO(MC_DXR2(MCBSP0)) = 0;
            IO(MC_DXR1(MCBSP0)) = 0;
        }
    }
    IO(IDLE_CONTROL) = 5;
    for (;;) {
        CPU_INSN(" IDLE");
    }
}
void power_down(void)
{
    bus_shutdown();
    release_latch(1);
}
static Word pll(Word locked)
{
    Word n = 65535u;
    do {
        if ((IO(CLKMD) & 1) == locked)
            return 1;
    } while (--n);
    return 0;
}
void start_timers(void)
{
    Word period = stamina ? 31999 : 63999u;
    IO(ADC_CLKCTL) = stamina ? 0x17 : 0x2f;
    IO(ADC_CLKDIV) = 0x4f00;
    IO(TCR1) = 0x430;
    IO(PRD1) = period;
    IO(PRSC1) = 11;
    IO(TCR1) = 0x430;
    IO(TCR1) = 0x20;
    IO(TCR0) = 0x30;
    IO(PRD0) = period;
    IO(PRSC0) = 2;
    IO(TCR0) = 0x30;
    IO(TCR0) = 0x430;
    IO(TCR0) = 0x30;
    IRQ_CLEAR_ALL();
    IRQ_TIMER_ONLY();
    IRQ_BUS_ENABLE();
    IO(TCR0) = 0x20;
    UNMASK_IRQ();
}
Word board_init(void)
{
    Word clock;
    MASK_IRQ();
    IO(EBSR) = 0x1011;
    IO(GPIO_DATA) = 0xdc;
    IO(GPIO_DIR) = 0xdf;
    IO(SDPER) = 0x40;
    IO(CLKMD) &= 0xffef;
    if (!pll(0))
        return 0;
    IO(CLKMD) = 0x2802;
    if (!bus_init())
        return 0;
    /* The expander and switch are sampled while still in bypass. */
    clock = stamina ? 0x2402 : 0x2802;
    IO(CLKMD) = clock;
    IO(CLKMD) = clock | 0x10;
    if (!pll(1))
        return 0;
    IO(EBSR) = 0x1011;
    IO(CE0_1) = 0x122a;
    IO(CE0_2) = 0x522a;
    IO(CE1_1) = 0x122a;
    IO(CE1_2) = 0x522a;
    IO(CE2_1) = 0x3000;
    IO(CE3_1) = 0x3000;
    IO(SDC1) = 0x5958;
    IO(SDC2) = 0x38f;
    IO(SDC3) = 0;
    IO(SDPER) = stamina ? 0x200 : 0x400;
    IO(EGCR) = 0x2a1;
    IO(SDRAM_INIT) = 0;
    IO(DMA_GCR) = 12;
    IO(DMA_GSCR) = 1;
    serial_init();
    return bus_online();
}
void begin(void)
{
    Word tries;
    for (tries = 0; tries < 3; tries++) {
        if (board_init()) {
            app_init();
            for (;;)
                step();
        }
        delay(65535u);
    }
    release_latch(0); /* Hardware init failed. The bus may be unavailable. */
}
