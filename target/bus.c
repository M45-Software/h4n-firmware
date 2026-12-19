/* SPDX-License-Identifier: MIT */
#include "board.h"
#define STATUS IO(I2C_STR)
#define MODE IO(I2C_MDR)
#define CCR IO(DMA_CCR(DMA_PANEL))
enum { FREE, GPIO, REPORT, CONTROL, LCD, RTC };
static Word owner, fast, online, b_latch, draining;
enum { ATTEMPT_MS = 30 };
static Word pio_left[RTC + 1], after_lcd, started, wait_ms;
static U32 budget;
static volatile Word done;
static Word temp[15];
#define stage ((Word *)WORD_ADDRESS(LCD_STAGE_BASE))
ISR void bus_irq(void)
{
    done = 1;
}

static void reset_bus(void)
{
    Word n;
    draining = 0;
    CCR = 0;
    MODE = 0;
    STATUS = I2C_ERRORS;
    IO(I2C_PSC) = fast ? (stamina ? 7 : 15) : 0;
    IO(I2C_CLKL) = IO(I2C_CLKH) = fast ? 10 : 8;
    IO(I2C_OAR) = 127;
    MODE = fast ? (I2C_MASTER | I2C_ENABLE) : (I2C_MASTER | I2C_ENABLE | I2C_TX);
    /* TI I2C_6: BB can retain its pre-reset state. Allow more than a
     * 132-byte page on the fast bus, then check idle before START. */
    /* Keep the same total settle time, with shorter repeat blocks
     * while the timer and DMA interrupts are live. */
    n = online ? 48 : fast ? 16 : 1;
    while (n--) {
        delay(online ? 21845u : 65535u);
        service_audio();
    }
}
static void recover_bus(void)
{
    /* A NACK can precede STOP. Keep ownership until the tail drains.
     * Never force BB clear or send STOP after losing arbitration. */
    Word start = ticks;
    Word n = 32768u;
    CCR = 0;
    while ((STATUS & I2C_BUSY) && --n && TICKS(start) < 5) {
        Word m = MODE;
        if ((m & (I2C_MASTER | I2C_START)) == I2C_MASTER && !(STATUS & I2C_AL)) {
            if (!(m & I2C_TX) && (STATUS & I2C_RRDY))
                (void)IO(I2C_DRR);
            if (!(m & I2C_STOP) && (STATUS & (I2C_ARDY | I2C_NACK)))
                MODE = m | I2C_STOP;
        }
        if (!(n & 31))
            service_audio();
    }
    /* A NACK may also leave a valid STOP in progress past the
     * recovery window. Do not cancel it by resetting the controller. */
    if ((STATUS & (I2C_BUSY | I2C_ERRORS)) == (I2C_BUSY | I2C_NACK) &&
        (MODE & I2C_PENDING) == I2C_STOP) {
        draining = 1;
        return;
    }
    reset_bus();
}
/* One budget per attempt, shared by both GPIO phases and every PIO byte. */
static Word can_wait(void)
{
    if (!budget || TICKS(started) >= wait_ms)
        return 0;
    if (!(--budget & 31))
        service_audio();
    return 1;
}
static Word wait_for(Word reg, Word mask, Word value)
{
    do {
        if (STATUS & I2C_ERRORS)
            return 0;
        if ((IO(reg) & mask) == value)
            return 1;
    } while (can_wait());
    return 0;
}
static Word transfer(Word addr, Word n, Word *p, Word receive, Word select, Word use_dma)
{
    Word i, command = select ? I2C_SELECT : receive ? I2C_READ : I2C_WRITE;
    Word restart = owner == GPIO && receive;
    if (CCR & DMA_ENABLE)
        return 0;
    if (restart) {
        if (IO(I2C_SAR) != ADDR_GPIO ||
            !wait_for(I2C_STR, I2C_BUSY | I2C_ARDY | I2C_ERRORS, I2C_BUSY | I2C_ARDY) ||
            (MODE & (I2C_PENDING | I2C_MASTER)) != I2C_MASTER)
            return 0;
        STATUS = I2C_ARDY;
    } else if (!wait_for(I2C_STR, I2C_BUSY, 0) || !wait_for(I2C_MDR, I2C_PENDING, 0))
        return 0;
    if (use_dma) {
        if (!receive && owner != LCD)
            copy_words(stage, p, n);
        (void)IO(DMA_CSR(DMA_PANEL));
        CCR &= (Word)~DMA_ENABLE;
        IO(DMA_CSDP(DMA_PANEL)) = receive ? 0x000d : 0x601;
        IO(DMA_CSDP(DMA_PANEL)) = receive ? 0x20d : 0x609;
        CCR = receive ? 0x4013 : 0x1014;
        IO(DMA_CICR(DMA_PANEL)) = 0x20;
        dma_addr(DMA_CDSA_L(DMA_PANEL), receive ? BYTE_ADDR(p) : PORT_BYTES(I2C_DXR));
        dma_addr(DMA_CSSA_L(DMA_PANEL), receive ? PORT_BYTES(I2C_DRR) : BYTE_ADDR(stage));
        IO(DMA_CEN(DMA_PANEL)) = n;
        IO(DMA_CFN(DMA_PANEL)) = 1;
        IO(DMA_CFI(DMA_PANEL)) = IO(DMA_CEI(DMA_PANEL)) =
            IO(DMA_CDEI(DMA_PANEL)) = IO(DMA_CDFI(DMA_PANEL)) = 0;
        /* Only the panel flag is ours. Audio and timer IRQs can stay live. */
        IRQ_BUS_ACK();
        done = 0;
        CCR = receive ? 0x4093 : 0x1094;
    }
    if ((STATUS & (restart ? I2C_ERRORS : (I2C_BUSY | I2C_ERRORS))) || (MODE & I2C_PENDING))
        return 0;
    IO(I2C_CNT) = n;
    IO(I2C_SAR) = addr;
    MODE &= (Word)~I2C_TX;
    MODE |= command & (Word)~I2C_ENABLE;
    if (!wait_for(I2C_MDR, I2C_START, 0))
        return 0;
    if (use_dma) {
        /* An IRQ is a hint, not proof that this block finished. Clear the
         * hint before reading CSR so a concurrent completion is retained.
         * Still require the I2C tail below, even on a lost interrupt. */
        do {
            /* Normally check on DMA2 IRQ. Sample the ports less often for
             * NACK, arbitration loss or completion without an IRQ. */
            if (done || !(budget & 31)) {
                if (STATUS & I2C_ERRORS)
                    return 0;
                if (done || !(CCR & DMA_ENABLE)) {
                    Word csr;
                    done = 0;
                    csr = IO(DMA_CSR(DMA_PANEL));
                    if (csr & DMA_ERRORS)
                        return 0;
                    if (csr & DMA_BLOCK)
                        break;
                }
            }
            if (!can_wait()) {
                /* Stock keeps DMA armed through a stalled page. Allow
                 * one more interval only for an active transfer we own.
                 * Both GPIO phases share the same absolute deadline. */
                if (wait_ms != ATTEMPT_MS || !(CCR & DMA_ENABLE) ||
                    (STATUS & (I2C_BUSY | I2C_ERRORS)) != I2C_BUSY ||
                    (MODE & (I2C_MASTER | I2C_START)) != I2C_MASTER)
                    return 0;
                wait_ms = 2 * ATTEMPT_MS;
                budget = 300000UL;
            }
        } while (1);
        CCR &= (Word)~DMA_ENABLE;
    } else {
        for (i = 0; i < n; i++) {
            if (!wait_for(I2C_STR, receive ? I2C_RRDY : I2C_XRDY, receive ? I2C_RRDY : I2C_XRDY))
                return 0;
            if (receive)
                p[i] = IO(I2C_DRR) & 255;
            else
                IO(I2C_DXR) = p[i];
        }
    }
    if (select)
        return wait_for(I2C_STR, I2C_ARDY, I2C_ARDY);
    if (!wait_for(I2C_MDR, I2C_PENDING, 0) || !wait_for(I2C_STR, I2C_BUSY, 0)) {
        /* All data has moved. Resetting IRS during a late STOP can
         * strand BB. Let the hardware finish without replaying the data. */
        if (!(STATUS & I2C_ERRORS))
            draining = 1;
        return 0;
    }
    return !(CCR & DMA_ENABLE);
}
/* A selector and its repeated START form one indivisible request.
 * No callback from a wait loop can enqueue another bus transaction. */
static Word transact(Word op, Word addr, Word *p, Word n, const Word *pixels, Word row)
{
    Word attempt, ok = 0, pointer = 18;
    Word rx = op == REPORT || op == GPIO || op == RTC;
    if (owner != FREE)
        return 0;
    switch (op) {
    case GPIO:
        if (addr != ADDR_GPIO || n != 2)
            return 0;
        break;
    case LCD:
        if (addr != ADDR_PANEL || n != LCD_PACKET_WORDS || p != stage || !pixels || row >= 8)
            return 0;
        break;
    case CONTROL:
        if (addr == ADDR_PANEL) {
            if (!((n == 3 && p[0] == 2 && (p[1] == 5 || p[1] == 6)) ||
                  (n == 5 && p[0] == 4 && (p[1] == 3 || p[1] == 4))))
                return 0;
        } else if ((addr != ADDR_GPIO && addr != ADDR_CLOCK && addr != ADDR_CODEC) || n != 2)
            return 0;
        break;
    case REPORT:
        if (addr != ADDR_PANEL || n != 15)
            return 0;
        break;
    case RTC:
        if ((addr != ADDR_RTC0 && addr != ADDR_RTC1) || n != 1)
            return 0;
        break;
    default:
        return 0;
    }
    /* A timed-out STOP still owns the wire across callers. DMA is
     * disarmed, so no caller buffer is retained while it drains. */
    if (draining && (STATUS & I2C_BUSY))
        return 0;
    /* Once BB clears, the usual bounded START/STOP checks still apply.
     * A stale command bit or late error can now be reset safely. */
    draining = 0;
    owner = op;
    if (op == REPORT && after_lcd) {
        delay(10240); /* LCD-to-report turnaround seen in trace 06. */
        after_lcd = 0;
    }
    if (op == LCD)
        after_lcd = 1;
    for (attempt = 0; attempt < 2 && !draining; attempt++) {
        Word dma = online && !attempt && !pio_left[op];
        /* Only the owner may touch the shared DMA source. Build once,
         * after any stale DMA has stopped. PIO retries reuse this page. */
        if (pixels) {
            if (CCR & DMA_ENABLE) {
                recover_bus();
                continue;
            }
            stage[0] = 131;
            stage[1] = stage[3] = 0;
            stage[2] = row;
            copy_words(stage + 4, pixels, 128);
            pixels = 0;
        }
        started = ticks;
        wait_ms = ATTEMPT_MS;
        budget = 300000UL;
        if ((op != GPIO || transfer(ADDR_GPIO, 1, &pointer, 0, 1, dma)) &&
            transfer(addr, n, p, rx, 0, dma)) {
            if (!attempt && pio_left[op])
                --pio_left[op];
            ok = 1;
            break;
        }
        if (draining)
            break;
        /* A failed DMA path gets a short run of successful polled
         * transactions before probing DMA again. Other clients continue. */
        if (dma)
            pio_left[op] = 8;
        recover_bus();
    }
    owner = FREE;
    return ok;
}
static Word request(Word op, Word addr, Word *p, Word n)
{
    return transact(op, addr, p, n, 0, 0);
}
Word pair(Word addr, Word value)
{
    Word p[2];
    p[0] = value >> 8;
    p[1] = value & 255;
    return request(CONTROL, addr, p, 2);
}
Word latch(Word a)
{
    /* System 1.90 keeps the boot-selected GPA6 state through every
     * audio and shutdown latch update. GPB6 is a different output. */
    a = (a & ~0x40u) | (stamina ? 0x40 : 0);
    return pair(ADDR_GPIO, 0x1200 | a) && pair(ADDR_GPIO, 0x1300 | b_latch);
}
static Word panel_control(Word command, Word value)
{
    Word p[3];
    p[0] = 2;
    p[1] = command;
    p[2] = value;
    return request(CONTROL, ADDR_PANEL, p, 3);
}
Word light(Word on)
{
    return panel_control(5, on);
}
Word panel_contrast(Word level)
{
    /* System 1.90, D7CDCD and D69D58, table at word 6D8E10. */
    static const Word codes[CONTRAST_MAX] = {9, 11, 13, 15, 17, 18, 19, 20};
    return level && level <= CONTRAST_MAX && panel_control(6, codes[level - 1]);
}
Word panel_led_packet(Word *packet)
{
    return request(CONTROL, ADDR_PANEL, packet, 5);
}
Word panel_page(Word page, const Word *data)
{
    return transact(LCD, ADDR_PANEL, stage, LCD_PACKET_WORDS, data, page);
}
Word panel_read(Word *report, Word *gpio)
{
    if (!request(REPORT, ADDR_PANEL, report, 15))
        return PANEL_MISSED;
    if (!request(GPIO, ADDR_GPIO, gpio, 2))
        return PANEL_KEYS_ONLY;
    return PANEL_OK;
}
/* One foreground owner for the battery and both unbalanced jack
 * sensors. SPRU586B: wait for completion, then check the channel tag. */
Word read_adc(Word channel)
{
    Word tag = channel << 12, n = 4096;
    if (channel > 3 || (IO(ADC_DATA) & 0x8000))
        return ADC_INVALID;
    IO(ADC_CTL) = 0x8000 | tag;
    delay(8);
    while (--n) {
        Word data = IO(ADC_DATA);
        if ((data & 0xf000) == tag)
            return data & 1023;
    }
    return ADC_INVALID;
}
/* GPB4 follows the boot power source. GPB5 high selects 48 V, low
 * selects 24 V. Check the output pins, not the shadow, after writes.
 * Never leave an unconfirmed enable bit for a later audio latch(). */
static Word phantom_write(Word value)
{
    Word gpio[2];
    return pair(ADDR_GPIO, 0x1300 | value) && request(GPIO, ADDR_GPIO, gpio, 2) &&
           (gpio[1] & 0x70) == value;
}
Word set_phantom(Word level)
{
    if (level == PH_OFF) {
        b_latch &= ~0x40u;
        return phantom_write(b_latch);
    }
    if ((level != PH_24 && level != PH_48) || (b_latch & 0x40))
        return 0;
    /* Caller has already disabled the supply and waited 100 ms. */
    b_latch = (b_latch & 0x10) | (level == PH_48 ? 0x20 : 0);
    if (!phantom_write(b_latch) || !phantom_write(b_latch | 0x40))
        return 0;
    b_latch |= 0x40;
    return 1;
}
static Word pairs(Word slave, const Word *list, Word n)
{
    while (n--)
        if (!pair(slave, *list++))
            return 0;
    return 1;
}
Word read_stamina_switch(void)
{
    return !!(IO(GPIO_DATA) & 0x20); /* DSP GPIO5, separate from the GPA6 output. */
}
Word bus_init(void)
{
    static const Word gpio[] = {0xa00, 0x1227, 0x1330, 0x18, 0x19f};
    online = fast = owner = after_lcd = 0;
    clear_words(pio_left, LEN(pio_left));
    reset_bus();
    if (!pair(ADDR_CLOCK, 0x8550) || !pairs(ADDR_GPIO, gpio, LEN(gpio)))
        return 0;
    delay(3000);
    if (!request(GPIO, ADDR_GPIO, temp, 2))
        return 0;
    b_latch = temp[1] & 2 ? 32 : 48;
    if (b_latch == 32 && !pair(ADDR_GPIO, 0x1320))
        return 0;
    if (!pair(ADDR_GPIO, 0x18f) || !request(GPIO, ADDR_GPIO, temp, 2) ||
        !request(GPIO, ADDR_GPIO, temp, 2))
        return 0;
    /* D5EF7B: only assert GPA6 on battery, still in PLL bypass.
     * A failed latch must abort this boot attempt before PLL lock. */
    stamina_position = read_stamina_switch();
    stamina = b_latch == 48 && !(temp[1] & 3) && stamina_position;
    if (stamina) {
        volatile Word i;
        if ((IO(CLKMD) & 0x11) || !latch(0x27))
            return 0;
        for (i = 0; i < 1660; ++i) {
            CPU_NOP();
            CPU_NOP();
            CPU_NOP();
        }
    }
    return 1;
}
static void poll_delay(void)
{
    Word start = ticks, n = 1024;
    /* Keep the boot and shutdown handshakes independent of button polling. */
    while (TICKS(start) < 16 && --n)
        delay(1024);
}
static Word boot_sample(void)
{
    Word g[2];
    poll_delay();
    return panel_read(temp, g) == PANEL_OK;
}
void bus_shutdown(void)
{
    Word i;
    /* Stock 1.90 raises GPA2 twice, with seven GPIO reads between
     * writes and one after. Preserve the boot-selected port B outputs.
     * Never gate GPIO7 on switch release or a successful bus transfer. */
    b_latch &= ~0x40u;
    latch(0xa7);
    for (i = 0; i < 7; ++i) {
        poll_delay();
        if (!request(GPIO, ADDR_GPIO, temp, 2))
            break;
    }
    latch(0xa7);
    poll_delay();
    request(GPIO, ADDR_GPIO, temp, 2);
}
Word bus_online(void)
{
    static const Word clock[] = {0x8402, 0x8640, 0x9000, 0x9100, 0x9200, 0x9300, 0x9502,
                                 0x8101, 0x8224, 0x942d, 0x9600, 0x9705, 0x9893, 0x9906,
                                 0x9a62, 0x9b44, 0x9c93, 0x9d06, 0x9e62, 0x9f44};
    static const Word codec[] = {0x1e00, 0x2ec0, 0xe4e, 0x4000, 0x4200, 0x4550,
                                 0x4b50, 0x3070, 0x500, 0x700,  0x5100, 0x5300};
    /* 0.5 recorder routing at the initial 44.1 kHz clock. */
    static const Word record[] = {0x1060, 0x3074, 0x0a08, 0x0117, 0x0317};
    fast = 1;
    reset_bus();
    if (!pairs(ADDR_CLOCK, clock, LEN(clock)) || !pairs(ADDR_CODEC, codec, LEN(codec)) || !latch(0x27))
        return 0;
    start_timers();
    online = 1;
    if (!request(GPIO, ADDR_GPIO, temp, 2) || !request(GPIO, ADDR_GPIO, temp, 2) || !request(RTC, ADDR_RTC0, temp, 1) ||
        !request(RTC, ADDR_RTC1, temp, 1))
        return 0;
    if (!boot_sample() || !boot_sample())
        return 0;
    if (!panel_contrast(CONTRAST_DEFAULT) || !pair(ADDR_CODEC, 0x32fc))
        return 0;
    init_wipers();
    /* Both the bootloader and the 0.5 recorder clear GPA2 before CMD0.
     * Keep it clear when GPA7 comes up after the codec is configured. */
    return latch(0x27) && boot_sample() && latch(0x23) &&
           pairs(ADDR_CODEC, record, LEN(record)) && latch(0xa3);
}
