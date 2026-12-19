/* SPDX-License-Identifier: MIT */
#ifndef H4N_REGISTERS_H
#define H4N_REGISTERS_H
/* TMS320VC5509A peripheral register tables, TI SPRS205.
 * IO() takes a word port. DMA sees a byte address, including for I/O. */
#define PORT_BYTES(port) ((port) * 2u)
#define IDLE_CONTROL 0x0001

#define EGCR 0x0800
#define EMI_RST 0x0801
#define CE0_1 0x0803
#define CE0_2 0x0804
#define CE1_1 0x0806
#define CE1_2 0x0807
#define CE2_1 0x0809
#define CE3_1 0x080c
#define SDC1 0x080f
#define SDPER 0x0810
#define SDRAM_INIT 0x0812
#define SDC2 0x0813
#define SDC3 0x0814

#define DMA_GCR 0x0e00
#define DMA_GSCR 0x0e02

#define PRD0 0x1001
#define TCR0 0x1002
#define PRSC0 0x1003

#define CLKMD 0x1c00

#define PRD1 0x2401
#define TCR1 0x2402
#define PRSC1 0x2403

#define GPIO_DIR 0x3400
#define GPIO_DATA 0x3401

#define I2C_OAR 0x3c00
#define I2C_STR 0x3c02
#define I2C_CLKL 0x3c03
#define I2C_CLKH 0x3c04
#define I2C_CNT 0x3c05
#define I2C_DRR 0x3c06
#define I2C_SAR 0x3c07
#define I2C_DXR 0x3c08
#define I2C_MDR 0x3c09
#define I2C_PSC 0x3c0c

#define MMC_FCLK 0x4c00
#define MMC_CTL 0x4c01
#define MMC_CLK 0x4c02
#define MMC_ST0 0x4c03
#define MMC_ST1 0x4c04
#define MMC_IE 0x4c05
#define MMC_TOR 0x4c06
#define MMC_TOD 0x4c07
#define MMC_BLEN 0x4c08
#define MMC_NBLK 0x4c09
#define MMC_DRR 0x4c0b
#define MMC_DXR 0x4c0c
#define MMC_CMD 0x4c0d
#define MMC_ARGL 0x4c0e
#define MMC_ARGH 0x4c0f
#define MMC_RSP0 0x4c10

#define MMC_RSP6 0x4c16
#define MMC_RSP7 0x4c17
#define MMC_DRSP 0x4c18

#define ADC_CTL 0x6800
#define ADC_DATA 0x6801
#define ADC_CLKDIV 0x6802
#define ADC_CLKCTL 0x6803

#define EBSR 0x6c00

#define DMA_SD_TX 0x0c00
#define DMA_AUDIO_TX 0x0c20
#define DMA_PANEL 0x0c40
#define DMA_SD_RX 0x0c60
#define DMA_AUDIO_RX 0x0c80
#define DMA_AUDIO_AUX 0x0ca0
#define MCBSP0 0x2800
#define MCBSP1 0x2c00

#define DMA_CSDP(base) ((base) + 0)
#define DMA_CCR(base) ((base) + 1)
#define DMA_CICR(base) ((base) + 2)
#define DMA_CSR(base) ((base) + 3)
#define DMA_CSSA_L(base) ((base) + 4)
#define DMA_CSSA_U(base) ((base) + 5)
#define DMA_CDSA_L(base) ((base) + 6)
#define DMA_CDSA_U(base) ((base) + 7)
#define DMA_CEN(base) ((base) + 8)
#define DMA_CFN(base) ((base) + 9)
#define DMA_CFI(base) ((base) + 10)
#define DMA_CEI(base) ((base) + 11)
#define DMA_CSA(base) ((base) + 12)
#define DMA_CDA(base) ((base) + 13)
#define DMA_CDFI(base) ((base) + 14)
#define DMA_CDEI(base) ((base) + 15)

#define MC_DRR2(base) ((base) + 0)
#define MC_DRR1(base) ((base) + 1)
#define MC_DXR2(base) ((base) + 2)
#define MC_DXR1(base) ((base) + 3)
#define MC_SPCR2(base) ((base) + 4)
#define MC_SPCR1(base) ((base) + 5)
#define MC_RCR2(base) ((base) + 6)
#define MC_RCR1(base) ((base) + 7)
#define MC_XCR2(base) ((base) + 8)
#define MC_XCR1(base) ((base) + 9)
#define MC_SRGR2(base) ((base) + 10)
#define MC_SRGR1(base) ((base) + 11)
#define MC_PCR(base) ((base) + 18)

#define DMA_ENABLE 0x0080u
#define DMA_ERRORS 0x0003
#define DMA_FRAME 0x0008
#define DMA_BLOCK 0x0020

#define I2C_AL 0x0001
#define I2C_NACK 0x0002
#define I2C_ERRORS (I2C_AL | I2C_NACK)
#define I2C_ARDY 0x0004
#define I2C_RRDY 0x0008
#define I2C_XRDY 0x0010
#define I2C_BUSY 0x1000
#define I2C_ENABLE 0x0020
#define I2C_TX 0x0200u
#define I2C_MASTER 0x0400
#define I2C_STOP 0x0800
#define I2C_START 0x2000
#define I2C_PENDING (I2C_START | I2C_STOP)
#define I2C_SELECT (I2C_START | I2C_MASTER | I2C_TX | I2C_ENABLE)
#define I2C_READ (I2C_START | I2C_STOP | I2C_MASTER | I2C_ENABLE)
#define I2C_WRITE (I2C_READ | I2C_TX)

#define ADDR_GPIO 0x20
#define ADDR_PANEL 0x40
#define ADDR_CODEC 0x1a
#define ADDR_CLOCK 0x65
#define ADDR_RTC0 0x30
#define ADDR_RTC1 0x31
#endif
