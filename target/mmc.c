/* SPDX-License-Identifier: MIT */
#include "board.h"
#define CTL IO(MMC_CTL)
#define CLK IO(MMC_CLK)
/* MMC_FCLK = 1. Preserve the normal identification timing, use
 * stock's 400 kHz in STAMINA and 24 MHz for data in either mode. */
#define DATA_DIV (stamina ? 0u : 1u)
#define ST0 IO(MMC_ST0)
#define RLO IO(MMC_RSP6)
#define RHI IO(MMC_RSP7)
#define ERROR_BITS 0xf8
#define RESPONSE_TIMEOUT 0x10
static Word rca, cid[8], status;
static U32 address(void)
{
    return (U32)rca << 16;
}
static Word wait_status(Word flag, Word ms)
{
    Word start = ticks, more = 0;
    U32 limit = 8000000UL;
    do {
        status |= ST0;
        if (status & ERROR_BITS)
            return 0;
        if (status & flag)
            return 1;
        /* One status and deadline check between ready Verify slices.
         * Otherwise retain the normal service interval of 64 polls. */
        if (more || !(limit & 63)) {
            if (flag == 1)
                more = sd_service();
            else
                service_audio();
        }
    } while (--limit && TICKS(start) <= ms);
    return 0;
}
static Word until(Word reg, Word mask, Word value)
{
    Word start = ticks;
    U32 n = 4000000UL;
    while ((IO(reg) & mask) != value) {
        if (!--n || TICKS(start) > 1000)
            return 0;
        if (!(n & 63))
            service_audio();
    }
    return 1;
}
static Word stop_clock(void)
{
    delay(32);
    CLK &= 255;
    return until(MMC_ST1, 2, 2);
}
static Word command(Word cmd, U32 arg)
{
    IO(MMC_ARGL) = (Word)arg;
    IO(MMC_ARGH) = (Word)(arg >> 16);
    (void)ST0;
    status = 0;
    IO(MMC_CMD) = cmd;
    if (cmd & 0x2000) {
        if (cmd & 0x800)
            IO(DMA_CCR(DMA_SD_TX)) = 0x10ca;
        else
            IO(DMA_CCR(DMA_SD_RX)) = 0x40c9;
    }
    if (!wait_status(4, 125))
        return 0;
    return !(cmd & 0x100) || wait_status(2, 1000);
}
static Word r1(Word cmd, U32 arg)
{
    return command(cmd, arg) && !RHI && !(RLO & 0xe008);
}
static Word ready(void)
{
    Word start = ticks, n = 16384;
    do {
        if (!r1(0x820d, address()))
            return 0;
        if ((RLO & 0x1f00) == 0x900)
            return 1;
        service_audio();
    } while (--n && TICKS(start) < 1000);
    return 0;
}
/* Keep the last identification transaction visible even when no sector
 * transfer was issued. Do not overwrite a data error during CMD13 cleanup. */
static Word init_command(Word cmd, U32 arg)
{
    Word ok = command(cmd, arg);
    sd_command = cmd;
    sd_status = status;
    sd_reply = RLO;
    return ok;
}
static void settle_card(Word slices)
{
    /* A slice is at least 65535 cycles. Independent of Timer 0. */
    while (slices--) {
        delay(65535u);
        service_audio();
    }
}
static Word identify(void)
{
    Word attempt;
    /* The loader leaves a selected card. Restore the 0.5 warm reset
     * sequence, including DCLR, command completion and the settling gaps. */
    settle_card(4);
    for (attempt = 0; attempt < 3; ++attempt) {
        if (!init_command(0xc000, 0))
            return 0;
        settle_card(32);
        if (init_command(0x8208, 0x1aa))
            return sd_reply == 0x1aa;
        if ((sd_status & ERROR_BITS) != RESPONSE_TIMEOUT)
            return 0;
    }
    return 0;
}
Word sd_init(void)
{
    Word i, start;
    U32 size;
    sd_lba = last_lba = 0;
    sd_command = sd_status = sd_reply = 0;
    IO(EBSR) = (IO(EBSR) & 0xffcf) | 16;
    IO(DMA_CCR(DMA_SD_TX)) = IO(DMA_CCR(DMA_SD_RX)) = 0;
    CTL = 3;
    IO(MMC_FCLK) = 1;
    if (!stop_clock())
        return 0;
    CLK = stamina ? 59 : 255;
    CLK |= 0x100;
    IO(MMC_IE) = 0;
    IO(MMC_TOR) = 255;
    /* SPRU593A section 3.5.2: even 0xffff is only ~2.7 ms at 24 MHz.
     * Disable the hardware data timer. wait_status bounds CMD17/18
     * in milliseconds and has a poll limit if ticks stop advancing. */
    IO(MMC_TOD) = 0;
    CTL = 0;
    if (!identify())
        return 0;
    start = ticks;
    for (i = 0; i < 2048 && TICKS(start) < 1100; i++) {
        if (!init_command(0x237, 0) || !init_command(0x629, 0x40ff8000UL))
            return 0;
        if (RHI & 0x8000)
            break;
    }
    if ((RHI & 0xc000) != 0xc000 || !init_command(0x402, 0))
        return 0;
    for (i = 0; i < 8; i++)
        cid[i] = IO(MMC_RSP0 + i);
    if (!init_command(0x203, 0))
        return 0;
    rca = RHI;
    if (!rca || !init_command(0x409, address()) || (RHI & 0xc000) != 0x4000)
        return 0;
    /* CSD v2 bits 69:48 encode (capacity in 512 KiB units) - 1. */
    size = ((U32)(IO(MMC_RSP0 + 4) & 63) << 16) | IO(MMC_RSP0 + 3);
    if (!init_command(0x307, address()) || !init_command(0x237, address()) ||
        RHI || (sd_reply & 0xe008) || !(sd_reply & 32) ||
        !init_command(0x206, 2) || RHI || (sd_reply & 0xe008))
        return 0;
    delay(8192);
    if (!stop_clock())
        return 0;
    CTL = 3;
    CTL = 7;
    CTL = 4;
    CLK = DATA_DIV;
    IO(MMC_BLEN) = 512;
    IO(MMC_NBLK) = 1;
    last_lba = (size << 10) | 1023;
    return 1;
}
Word sd_identity(void)
{
    Word old[8], i;
    U32 previous_last = last_lba;
    copy_words(old, cid, 8);
    if (!sd_init() || last_lba != previous_last)
        return 0;
    for (i = 0; i < 8; i++)
        if (cid[i] != old[i])
            return 0;
    return 1;
}
static Word attempt(U32 lba, Word *p, Word n, Word write, Word *retry)
{
    Word base = write ? DMA_SD_TX : DMA_SD_RX, ok, stopped = 1;
    Word ext = BYTE_ADDR(p) >= EXTERNAL_BASE;
    Word cmd = (write ? 0xaa18 : 0xa211) + (n > 1);
    IO(DMA_CCR(base)) = 0;
    IO(DMA_CSDP(base)) = write ? (ext ? 0x609 : 0x605) : (ext ? 0x40d : 0x20d);
    IO(DMA_CICR(base)) = 0x23;
    dma_addr(DMA_CSSA_L(base), write ? BYTE_ADDR(p) : PORT_BYTES(MMC_DRR));
    dma_addr(DMA_CDSA_L(base), write ? PORT_BYTES(MMC_DXR) : BYTE_ADDR(p));
    IO(DMA_CEN(base)) = 256;
    IO(DMA_CFN(base)) = n;
    IO(DMA_CFI(base)) = IO(DMA_CEI(base)) = IO(DMA_CDFI(base)) = IO(DMA_CDEI(base)) = 0;
    (void)IO(DMA_CSR(base));
    IO(DMA_CCR(base)) = write ? 0x104a : 0x4049;
    CLK = 0x100 | DATA_DIV;
    CTL = 7;
    CTL = 0x107;
    CTL = 0x104;
    IO(MMC_BLEN) = 512;
    IO(MMC_NBLK) = n;
    ok = r1(cmd, lba);
    if (ok)
        ok = wait_status(1, write || n > 1 ? 1000 : 126);
    /* The caller cannot consume this buffer before success. Restart the
     * entire read once on data timeout, only after STOP and ready below. */
    *retry = write || ((status & 4) && !(status & 0xf0) && !(status & 1));
    if (ok && write)
        ok = (IO(MMC_DRSP) & 31) == 5 && until(MMC_ST1, 1, 0);
    if (ok)
        ok = until(DMA_CCR(base), DMA_ENABLE, 0) && (IO(DMA_CSR(base)) & 0x23) == 32;
    sd_command = cmd;
    sd_status = status;
    sd_reply = RLO;
    IO(DMA_CCR(base)) = 0;
    if (n > 1)
        stopped = r1(0x30c, 0);
    delay(32);
    CTL = 0x107;
    CTL = 7;
    CTL = 4;
    if (!stop_clock()) {
        *retry = 0;
        return 0;
    }
    CLK = 0x100 | DATA_DIV;
    if (!stopped || !ready()) {
        *retry = 0;
        stop_clock();
        return 0;
    }
    if (!stop_clock()) {
        *retry = 0;
        return 0;
    }
    return ok;
}
Word sd_transfer(U32 lba, Word *p, Word n, Word write)
{
    Word retry;
    sd_lba = lba;
    if (n > sd_limit(write) || !card_range(lba, n))
        return 0;
    if (attempt(lba, p, n, write, &retry))
        return 1;
    if (!retry || !attempt(lba, p, n, write, &retry))
        return 0;
    ++sd_retries;
    return 1;
}
