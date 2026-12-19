/* SPDX-License-Identifier: MIT */
#include "board.h"
#include "audio.h"
#define TX DMA_AUDIO_TX
#define RX DMA_AUDIO_RX
#define AUX DMA_AUDIO_AUX
#define ring ((Word *)WORD_ADDRESS(RING_BASE))
static volatile Word tx_count, rx_count, aux_count, rx_fault, tx_fault;
static Word taken, sent;
/* The last 8 KiB of the TX ring is free during capture. */
#define scratch (ring + 3 * RX_WORDS)

ISR void tx_irq(void)
{
    Word status = IO(DMA_CSR(TX));
    if (status & DMA_ERRORS)
        tx_fault = 1;
    if (status & DMA_FRAME)
        ++tx_count;
}
ISR void rx_irq(void)
{
    Word status = IO(DMA_CSR(RX));
    if (status & DMA_ERRORS)
        rx_fault = 1;
    if (status & DMA_FRAME) {
        Word section = (IO(DMA_CDA(RX)) >> 11) & 3;
        Word delta = (section - rx_count) & 3;
        rx_count += delta ? delta : 4;
    }
}
ISR void rx1_irq(void)
{
    Word status = IO(DMA_CSR(AUX));
    if (!four_track)
        return;
    if (status & DMA_ERRORS)
        rx_fault = 1;
    if (status & DMA_FRAME) {
        Word section = (IO(DMA_CDA(AUX)) >> 11) & 3;
        Word delta = (section - aux_count) & 3;
        aux_count += delta ? delta : 4;
    }
}
void audio_stop(void)
{
    IRQ_TIMER_ONLY();
    IO(DMA_CCR(TX)) = IO(DMA_CCR(RX)) = IO(DMA_CCR(AUX)) = 0;
    IO(MC_SPCR2(MCBSP0)) = 0;
    IO(MC_SPCR1(MCBSP0)) = 0x4000;
    IO(MC_SPCR1(MCBSP1)) = 0x4000;
}
static void port_setup(Word base, Word pins)
{
    IO(MC_SPCR1(base)) = 0;
    IO(MC_SPCR2(base)) = 0;
    IO(MC_SPCR1(base)) = 0x4000;
    IO(MC_RCR1(base)) = 0x1a0;
    IO(MC_RCR2(base)) = 5;
    IO(MC_XCR1(base)) = 0x1a0;
    IO(MC_XCR2(base)) = 5;
    IO(MC_SRGR1(base)) = 0;
    IO(MC_SRGR2(base)) = 0;
    IO(MC_PCR(base)) = pins;
}
static void channel(Word base, Word from, Word to, Word frames, Word sections)
{
    (void)IO(DMA_CSR(base));
    IO(DMA_CSDP(base)) = base == TX ? 0x606 : 0x20e;
    IO(DMA_CICR(base)) = DMA_FRAME | DMA_ERRORS;
    dma_addr(DMA_CSSA_L(base), from);
    dma_addr(DMA_CDSA_L(base), to);
    IO(DMA_CEN(base)) = frames * 2;
    IO(DMA_CFN(base)) = sections;
    IO(DMA_CFI(base)) = IO(DMA_CEI(base)) = IO(DMA_CDEI(base)) = IO(DMA_CDFI(base)) = 0;
}
static void monitor_channels(void)
{
    channel(TX, SILENCE_BASE, PORT_BYTES(MC_DXR2(MCBSP0)), CHUNK, 4);
    channel(RX, PORT_BYTES(MC_DRR2(MCBSP0)), RING_BASE, CHUNK, 4);
    channel(AUX, PORT_BYTES(MC_DRR2(MCBSP1)), AUX_BASE, CHUNK, 4);
    IO(DMA_CCR(TX)) = 0x1342;
    IO(DMA_CCR(RX)) = 0x4341;
    IO(DMA_CCR(AUX)) = 0x4345;
}
void serial_init(void)
{
    port_setup(MCBSP0, 3);
    port_setup(MCBSP1, 0x2223);
    IO(DMA_CCR(TX)) = IO(DMA_CCR(RX)) = IO(DMA_CCR(AUX)) = 0;
    monitor_channels();
}
void audio_monitor(void)
{
    clear_words(ring + HALF * 4, RX_WORDS);
    monitor_channels();
    rx_count = aux_count = rx_fault = taken = 0;
    IRQ_MONITOR();
    IO(DMA_CCR(TX)) = 0x13c2;
    IO(DMA_CCR(RX)) = 0x43c1;
    IO(DMA_CCR(AUX)) = 0x43c5;
    IO(MC_SPCR1(MCBSP1)) = 0x4001;
    IO(MC_SPCR2(MCBSP0)) = 1;
    IO(MC_SPCR1(MCBSP0)) = 0x4001;
}
/* McBSP0 is the right-first codec stream. In 4-track mode it selects
 * the external pair. The second receiver is modeled left-first. Keep
 * channel normalization here so the encoder sees identical pair layouts. */
static void copy_rx(Word *dst, Word section, Word n)
{
    const Word *a = ring + (section << 10), *b = a + RX_WORDS;
    if (!four_track) {
        copy_words(dst, a, n * 4);
        return;
    }
    while (n--) {
        dst[0] = a[0];
        dst[1] = a[1];
        dst[2] = a[2];
        dst[3] = a[3];
        dst[4] = b[2];
        dst[5] = b[3];
        dst[6] = b[0];
        dst[7] = b[1];
        a += 4;
        b += 4;
        dst += 8;
    }
}
const Word *audio_rx(Word *lost)
{
    Word available = rx_count - taken;
    if (four_track) {
        Word other = aux_count - taken;
        /* Wait for both interrupts, independent of their arrival order.
         * Never splice the last good pair onto a newer one. */
        if (rx_fault || (available > other ? available - other : other - available) > 1) {
            if (mode == CAPTURE)
                fault = RX_FAIL;
            return 0;
        }
        if (other < available)
            available = other;
    }
    if (!available)
        return 0;
    if (available > 2 || rx_fault) {
        *lost = available - 1;
        taken += *lost;
        rx_fault = 0;
    }
    copy_rx(scratch, taken & 3, CHUNK);
    if ((Word)(rx_count - taken) > 3 || (four_track && (Word)(aux_count - taken) > 3))
        return 0;
    ++taken;
    return scratch;
}
/* CDA advances in bytes. Stop at the shorter complete frame count if
 * one port advanced across the section boundary before the other. */
static Word remaining_frames(Word addr)
{
    return ((addr >> 3) - (taken << 8)) & 1023;
}
Word audio_tail(Word *dst)
{
    Word n = remaining_frames(IO(DMA_CDA(RX)));
    if (four_track) {
        Word other = remaining_frames(IO(DMA_CDA(AUX)));
        if (other < n)
            n = other;
    }
    if (n > CHUNK)
        return 0;
    copy_rx(dst, taken & 3, n);
    return n;
}
Word *audio_half(Word index)
{
    return ring + (index << 13);
}
void audio_play(Word paused)
{
    channel(TX, RING_BASE, PORT_BYTES(MC_DXR2(MCBSP0)), HALF, 2);
    IO(DMA_CSA(TX)) = RING_BASE;
    tx_count = tx_fault = sent = 0;
    IRQ_PLAYBACK();
    IO(DMA_CCR(TX)) = 0x13c2;
    if (!paused)
        IO(MC_SPCR2(MCBSP0)) = 1;
}
Word audio_completed(void)
{
    Word n = tx_count - sent;
    sent += n;
    return tx_fault ? TX_DMA_ERROR : n;
}
static Word codec(Word reg, Word value)
{
    return pair(ADDR_CODEC, (reg << 9) | value);
}
static Word both(Word v)
{
    return codec(2, v) && codec(3, v);
}
static Word divider(Word fmt)
{
    return codec(8, fmt < 2 ? 0x60 : fmt < 4 ? 0x40 : 0x5c);
}
Word set_rate(Word fmt)
{
    static const Word pll[2][10] = {{0, 5, 147, 6, 98, 68, 147, 6, 98, 68},
                                    {0, 4, 64, 1, 130, 4, 64, 1, 130, 4}};
    Word i;
    for (i = 0; i < 10; i++)
        if (!pair(ADDR_CLOCK, ((0x96 + i) << 8) | pll[fmt >= 2][i]))
            return 0;
    for (i = 0; i < 4; i++)
        delay(65535u);
    return divider(fmt);
}
static void gain_shift(Word cmd)
{
    Word i, b;
    IO(GPIO_DATA) &= 0xffbf;
    delay(8);
    for (i = 0; i < 16; i++) {
        IO(MC_PCR(MCBSP1)) &= 0xfffd;
        b = cmd & 0x8000 ? 0x2221 : 0x2201;
        IO(MC_PCR(MCBSP1)) = b;
        delay(8);
        IO(MC_PCR(MCBSP1)) = b | 2;
        delay(8);
        cmd <<= 1;
    }
    IO(GPIO_DATA) |= 64;
    IO(MC_PCR(MCBSP1)) = 0x2223;
    delay(8);
}
Word set_input(void)
{
    static const Word wiper[] = {33, 70, 136, 185, 216, 233, 244, 250};
    Word route = four_track ? 3 : source;
    Word mic = four_track ? gains[0] : gain;
    Word input = four_track ? gains[3] : gain;
    Word sel = route ? 0x40 : 0, v = route ? 7 + input * 8 : 23;
    if (!source || (four_track && mode == SILENT)) {
        gain_shift(wiper[mic]);
        gain_shift(0x1000 | wiper[mic]);
        if (mode == CAPTURE)
            return 1;
    }
    return codec(32, sel) && codec(33, sel) && codec(24, 0x74) && codec(5, 8) &&
           codec(0, v | (route == 2 ? 128 : 0)) && codec(1, 256 | v | (route == 1 ? 128 : 0));
}
Word set_volume(void)
{
    Word v = volume ? 255 - 4 * (31 - volume) : 0;
    return codec(10, v) && codec(11, 256 | v);
}
Word set_output(Word on)
{
    Word v;
    output_on = on;
    if (on) {
        if (!codec(24, 0x70) || !both(0x12f) || !codec(40, 0x12f) || !codec(41, 0x12f) ||
            !codec(5, 8) || !codec(26, 0x78) || !codec(25, 0xf0) || !codec(25, 0xf1) ||
            !latch(0x23) || !divider(audio_format) || !codec(26, 0x1f8) || !codec(25, 0xfc) ||
            !set_volume() || !codec(5, 0) || !codec(25, 0xfc) || !latch(0xa3) || !codec(13, 79))
            return 0;
        for (v = 0x130; v <= 0x179; v++)
            if (!both(v))
                return 0;
        return codec(25, 0xfc);
    }
    codec(5, 8);
    for (v = 0x178; v >= 0x12f; v--)
        if (!both(v))
            break;
    return codec(5, 8) && codec(26, 0x78) && codec(25, 0xf0) && codec(25, 0xf1) && latch(0x23) &&
           codec(26, 0) && codec(24, 0x74) && codec(25, 0xfc) && both(0x100) && codec(40, 0x100) &&
           codec(41, 0x100) && latch(0xa3);
}
void init_wipers(void)
{
    gain_shift(0x41ff);
}

Word audio_gate(Word pause)
{
    if (pause)
        IO(MC_SPCR2(MCBSP0)) = 0;
    if (!codec(5, pause ? 8 : 0))
        return 0;
    if (!pause)
        IO(MC_SPCR2(MCBSP0)) = 1;
    return 1;
}
