/* SPDX-License-Identifier: MIT */
#include "board.h"
#include "audio.h"
#define TX DMA_AUDIO_TX
#define RX DMA_AUDIO_RX
#define AUX DMA_AUDIO_AUX
#define ring ((Word *)WORD_ADDRESS(RING_BASE))
static volatile Word tx_count, rx_count, aux_count, rx_fault, aux_fault, tx_fault;
static Word taken, sent;
/* R25 in the stock STAMINA MIC path may also affect frame clocks on
 * some boards. Prove fresh data with the input amps off before capture. */
enum { ADC_ON, ADC_TEST, ADC_OFF, ADC_UNKNOWN };
static Word adc_state, probe_start, keep_adc;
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
    if (status & DMA_ERRORS)
        aux_fault = 1;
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
    Word both = !stamina || four_track;
    Word mic = both || source == SOURCE_MIC;
    Word jacks = both || source != SOURCE_MIC;
    clear_words(ring + HALF * 4, RX_WORDS);
    monitor_channels();
    rx_count = aux_count = rx_fault = aux_fault = taken = 0;
    if (both)
        IRQ_MONITOR(0xc210);
    else if (mic)
        IRQ_MONITOR(0x4210);
    else
        IRQ_MONITOR(0x8210);
    /* Keep the silent transmit path on McBSP0 for both sources. */
    IO(DMA_CCR(TX)) = 0x13c2;
    if (mic)
        IO(DMA_CCR(RX)) = 0x43c1;
    if (jacks) {
        IO(DMA_CCR(AUX)) = 0x43c5;
        IO(MC_SPCR1(MCBSP1)) = 0x4001;
    }
    IO(MC_SPCR2(MCBSP0)) = 1;
    if (mic)
        IO(MC_SPCR1(MCBSP0)) = 0x4001;
}
/* Foreground monitor and capture only. ICR.CPUI leaves the peripheral, clock, DMA
 * and memory domains running. An enabled interrupt wakes IDLE even
 * with INTM set (SPRU317K, table 13). Defer vectoring across the final
 * check so a completed section cannot be consumed as a wakeup early. */
void audio_idle(void)
{
    static Word last;
    Word now = ticks;
    if (now == last || (IO(TCR0) & 0x410))
        return;
    MASK_IRQ();
    if (ticks == now && (source == SOURCE_MIC ? rx_count : aux_count) == taken) {
        last = now;
        IO(IDLE_CONTROL) = 1;
        /* Allow six cycles for the ICR write to take effect (SPRA078D). */
        CPU_NOP();
        CPU_NOP();
        CPU_NOP();
        CPU_NOP();
        CPU_NOP();
        CPU_NOP();
        CPU_INSN(" IDLE");
    }
    UNMASK_IRQ();
}
/* Stock 1.90 routes the built-in
 * microphones from McBSP0 and the jacks from McBSP1. Both DMA rings
 * are right-first. Four-track files keep the jacks on tracks 1/2. */
static void copy_rx(Word *dst, Word section, Word n)
{
    const Word *mic = ring + (section << 10), *jacks = mic + RX_WORDS;
    if (!four_track) {
        copy_words(dst, source == SOURCE_MIC ? mic : jacks, n * 4);
        return;
    }
    while (n--) {
        dst[0] = jacks[0];
        dst[1] = jacks[1];
        dst[2] = jacks[2];
        dst[3] = jacks[3];
        dst[4] = mic[0];
        dst[5] = mic[1];
        dst[6] = mic[2];
        dst[7] = mic[3];
        mic += 4;
        jacks += 4;
        dst += 8;
    }
}
const Word *audio_rx(Word *lost)
{
    Word external = !four_track && source != SOURCE_MIC;
    Word available = (external ? aux_count : rx_count) - taken;
    if (four_track) {
        Word other = aux_count - taken;
        /* Wait for both interrupts, independent of their arrival order.
         * Never splice the last good pair onto a newer one. */
        if (rx_fault || aux_fault || (available > other ? available - other : other - available) > 1) {
            if (mode == CAPTURE)
                fault = RX_FAIL;
            return 0;
        }
        if (other < available)
            available = other;
    }
    /* On a live switch the new receiver's IRQ can lag the old one.
     * Never interpret that as 65535 queued sections. */
    if (!available || (available & 0x8000))
        return 0;
    if (available > 2 || (external ? aux_fault : rx_fault)) {
        *lost = available - 1;
        taken += *lost;
        if (external)
            aux_fault = 0;
        else
            rx_fault = 0;
    }
    copy_rx(scratch, taken & 3, CHUNK);
    if ((!external && (Word)(rx_count - taken) > 3) ||
        ((external || four_track) && (Word)(aux_count - taken) > 3))
        return 0;
    ++taken;
    /* Discard the initial settling interval as evidence. Only consider
     * completed sections from the new MIC receiver, never stale peaks. */
    if (adc_state == ADC_TEST && mode == MONITOR && source == SOURCE_MIC &&
        taken >= 4 && TICKS(probe_start) >= 32) {
        Word i, left = 0, right = 0;
        for (i = 4; i < CHUNK * 4; i += 4) {
            right |= scratch[i] ^ scratch[0];
            left |= scratch[i + 2] ^ scratch[2];
            if (left && right) {
                adc_state = ADC_OFF;
                break;
            }
        }
    }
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
    if (four_track || source != SOURCE_MIC) {
        Word other = remaining_frames(IO(DMA_CDA(AUX)));
        if (!four_track || other < n)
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
/* Match the R25 base written by bus_online(). Preserve the last
 * acknowledged power state when changing only the rear mic bias. */
static Word power_base, mic_bias;
static Word codec(Word reg, Word value)
{
    Word data = value;
    if (reg == 25 && (value == 0xfc || value == 0xc0))
        data |= mic_bias;
    if (!pair(ADDR_CODEC, (reg << 9) | data))
        return 0;
    if (reg == 25)
        power_base = value;
    return 1;
}
Word set_mic_bias(Word on)
{
    /* Never replay a failed enable on a later route or playback change. */
    mic_bias = 0;
    if (on && power_base != 0xfc && power_base != 0xc0)
        return 0;
    mic_bias = on ? 2 : 0;
    if (codec(25, power_base))
        return 1;
    mic_bias = 0;
    return 0;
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
/* Stock D5DFD0 selects one dual analog gain control at a time. */
enum { MIC_SELECT = 0x40, JACK_SELECT = 0x04 };
static void gain_shift(Word select, Word cmd)
{
    Word i, b;
    IO(GPIO_DATA) &= ~select;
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
    IO(GPIO_DATA) |= select;
    IO(MC_PCR(MCBSP1)) = 0x2223;
    delay(8);
}
/* D6397A, table 6D7642, columns 1 and 2 at levels 5, 10, 20 ... 70.
 * Linking shares a level index. Each wiper still follows its own route. */
static void jack_gains(Word pins, Word channels)
{
    static const Word xlr[] = {22, 46, 96, 141, 176, 202, 220, 232};
    static const Word phone[] = {28, 57, 115, 163, 197, 220, 234, 243};
    if (channels & 1)
        gain_shift(JACK_SELECT, (pins & 1 ? xlr : phone)[gains[SOURCE_IN1]]);
    if (channels & 2)
        gain_shift(JACK_SELECT, 0x1000 | (pins & 2 ? xlr : phone)[gains[SOURCE_IN2]]);
}

/* D5E81D/D5E846: high selects XLR. Preserve the power latch and chip
 * selects. No codec, clock, or DMA reconfiguration during a live take. */
void route_jacks(Word mask)
{
    Word pins, changed;
    if (mask > 3)
        return;
    pins = IO(GPIO_DATA);
    changed = (pins ^ ~mask) & 3;
    if (changed) {
        pins ^= changed;
        IO(GPIO_DATA) = pins;
        jack_gains(pins, changed);
    }
}

static Word input_power(Word state)
{
    adc_state = ADC_UNKNOWN;
    if (!codec(25, state == ADC_ON ? 0xfc : 0xc0))
        return 0;
    probe_start = ticks;
    adc_state = state;
    return 1;
}
/* Foreground only. Keep full power for the rest of this boot if the
 * probe lost clocks or produced digital silence. Early REC also needs
 * a known working configuration, without waiting for the test. */
Word input_ready(Word force)
{
    if (adc_state == ADC_UNKNOWN)
        return input_power(ADC_ON);
    if (adc_state != ADC_TEST || (!force && TICKS(probe_start) < 96))
        return 1;
    if (TICKS(probe_start) >= 96)
        keep_adc = 1;
    return input_power(ADC_ON);
}
Word set_input(Word routing)
{
    static const Word mic[] = {33, 70, 136, 185, 216, 233, 244, 250};
    /* Stock D7AD82 selects C0 for input 0 in STAMINA, FC for the
     * jacks. Keep full power for speech, four-track and normal use. */
    if (routing && mode != CAPTURE) {
        Word probe = stamina && !keep_adc && !profile && !four_track && source == SOURCE_MIC;
        if (probe) {
            if (!input_power(ADC_TEST))
                return 0;
        } else if (adc_state != ADC_ON && !input_power(ADC_ON))
            return 0;
    }
    if (source == SOURCE_MIC || (four_track && routing)) {
        Word code = mic[gains[SOURCE_MIC]];
        gain_shift(MIC_SELECT, code);
        gain_shift(MIC_SELECT, 0x1000 | code);
    }
    if (source != SOURCE_MIC || (four_track && routing))
        jack_gains(IO(GPIO_DATA), 3);
    return 1;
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
        adc_state = ADC_UNKNOWN;
        if (!codec(24, 0x70) || !both(0x12f) || !codec(40, 0x12f) || !codec(41, 0x12f) ||
            !codec(5, 8) || !codec(26, 0x78) || !codec(25, 0xf0) || !codec(25, 0xf1) ||
            !latch(0x23) || !divider(audio_format) || !codec(26, 0x1f8) || !codec(25, 0xfc) ||
            !set_volume() || !codec(5, 0) || !codec(25, 0xfc) || !latch(0xa3) || !codec(13, 79))
            return 0;
        for (v = 0x130; v <= 0x179; v++)
            if (!both(v))
                return 0;
        /* Keep VMID and VREF on. Playback needs neither input PGA nor ADC. */
        return codec(25, stamina ? 0xc0 : 0xfc);
    }
    codec(5, 8);
    for (v = 0x178; v >= 0x12f; v--)
        if (!both(v))
            break;
    if (!codec(5, 8) || !codec(26, 0x78) || !codec(25, 0xf0) || !codec(25, 0xf1) ||
        !latch(0x23) || !codec(26, 0) || !codec(24, 0x74) || !codec(25, 0xfc))
        return 0;
    adc_state = ADC_ON;
    return both(0x100) && codec(40, 0x100) && codec(41, 0x100) && latch(0xa3);
}
void init_wipers(void)
{
    power_base = 0xfc;
    mic_bias = 0;
    gain_shift(MIC_SELECT, 0x41ff);
    gain_shift(JACK_SELECT, 0x41ff);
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
