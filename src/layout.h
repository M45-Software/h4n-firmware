/* SPDX-License-Identifier: MIT */
#ifndef H4N_LAYOUT_H
#define H4N_LAYOUT_H
/* Shared by the linker script, startup assembly, packager and both HALs.
 * All addresses and sizes are bytes unless the name specifies words. */
#define BOOT_BASE 0x200
#define BOOT_SIZE 0x100
#define VECTOR_BASE 0x300
#define VECTOR_SIZE 0x100
#define DATA_BASE 0x400
#define DATA_SIZE 0x6000
#define BOOT_CLEAR_END 0x77f0
#define SP_WORD 0x3c00
#define SSP_WORD 0x4000
#define RING_BASE 0x8000
#define RING_SIZE 0x8000
#define CODE_BASE 0x14600
#define CODE_SIZE 0x2ba00
#define EXTERNAL_BASE 0x800000UL
#define PCM_BASE 0xa00000UL
#define SLOT_BYTES 0x10000UL
#define SLOTS 69
/* First free CE3 page after the relocated LCD slot. Keep every model
 * pointer within one 64K-word data page, below the ROM overlay. */
#define MODEL_BASE 0xe60000
#define MODEL_BYTES 0x20000
#if PCM_BASE + (SLOTS + 1UL) * SLOT_BYTES > MODEL_BASE || \
    (MODEL_BASE & 0x1ffffUL) || MODEL_BYTES > 0x20000UL || MODEL_BASE + MODEL_BYTES > 0xff0000UL
#error Invalid voice model reservation
#endif
/* Slot 2 holds metadata, 3..6 hold the live scan bitmap and candidates.
 * Audio keeps 0..1 for file operations and skips straight to slot 7. */
/* The last 8 KiB of the metadata bank are outside the FAT cache. */
#define INDEX_BASE 0xa2e000
#define INDEX_BYTES 0x2000
#define INDEX_WORD ((INDEX_BASE - PCM_BASE - 2 * SLOT_BYTES) / 2UL)
#if INDEX_BASE + INDEX_BYTES != PCM_BASE + 3 * SLOT_BYTES
#error Invalid metadata index reservation
#endif
#define SCAN_SLOTS 5
#define SCAN_CLUSTERS ((SCAN_SLOTS - 1UL) << 18)
#define LCD_STAGE_BASE 0xd33508UL
#define LCD_STAGE_SLOT ((LCD_STAGE_BASE - PCM_BASE) / SLOT_BYTES)
#define LCD_PACKET_WORDS 132
#define WORD_ADDRESS(bytes) ((bytes) / 2UL)

/* Only Verify borrows two consecutive PCM slots per read. Leave
 * 32 KiB at the end of slot 1 for one result per take. */
#define VERIFY_SECTORS 192
#define VERIFY_SECOND (SLOTS - 2)
#define BURST 120       /* sectors per SD transfer */
#define SECTOR 256      /* words per sector */
#define CHUNK 256       /* stereo frames per RX section */
#define RX_WORDS 4096   /* four sections */
#define HALF 2048       /* stereo frames per TX half */
#define AUX_BASE (RING_BASE + RX_WORDS * 2u)
#define SILENCE_BASE (AUX_BASE + RX_WORDS * 2u)

#if VERIFY_SECTORS > 192 || VERIFY_SECTORS < 128 || SLOT_BYTES != 0x10000UL || \
    LCD_STAGE_SLOT < 2 || LCD_STAGE_SLOT >= VERIFY_SECOND || VERIFY_SECOND < 67
#error Invalid verification buffers
#endif
#if BOOT_BASE + BOOT_SIZE != VECTOR_BASE || VECTOR_BASE + VECTOR_SIZE != DATA_BASE || \
    DATA_BASE + DATA_SIZE > BOOT_CLEAR_END || BOOT_CLEAR_END > SP_WORD * 2UL || \
    SP_WORD >= SSP_WORD || SSP_WORD * 2UL > RING_BASE || RING_BASE + RING_SIZE > CODE_BASE || \
    CODE_BASE + CODE_SIZE > 0x40000UL
#error Invalid internal memory layout
#endif
#if 3UL * RX_WORDS + CHUNK * 8UL > RING_SIZE / 2UL || RX_WORDS != CHUNK * 4 * 4 || SILENCE_BASE + RX_WORDS * 2UL > RING_BASE + RING_SIZE || \
    HALF * 4UL * 2 * 2 > RING_SIZE || BURST * SECTOR * 2UL > SLOT_BYTES || \
    LCD_STAGE_BASE < PCM_BASE || LCD_STAGE_SLOT >= SLOTS || (LCD_STAGE_BASE & 1UL) || \
    LCD_STAGE_BASE % SLOT_BYTES + LCD_PACKET_WORDS * 2UL > SLOT_BYTES || \
    PCM_BASE + (SLOTS + 1UL) * SLOT_BYTES > 0x1000000UL
#error DMA buffers exceed their reserved memory
#endif
#endif
