/* SPDX-License-Identifier: MIT */
#include "layout.h"
MEMORY {
  INDEX: origin=INDEX_BASE, length=INDEX_BYTES
  START: origin=BOOT_BASE, length=BOOT_SIZE
  INTS: origin=VECTOR_BASE, length=VECTOR_SIZE
  DATA: origin=DATA_BASE, length=DATA_SIZE
  /* Standalone boot has no resident launcher between audio DMA and code. */
  FAST: origin=RING_BASE+RING_SIZE, length=CODE_BASE-(RING_BASE+RING_SIZE)
  CODE: origin=CODE_BASE, length=CODE_SIZE
#ifdef WITH_SPEECH
  MODEL: origin=MODEL_BASE, length=MODEL_BYTES
#endif
}
SECTIONS {
  /* Keep entry at BOOT_BASE. Use the tail after its halt loop for two
   * small routines. The linker bounds START below the vectors. */
  .boot : {
    start.obj(.boot)
    player.obj(.text) leds.obj(.text)
  } > START
  vectors > INTS
  /* Mount initializes the indexes and card signature. Sector scratch is filled on demand. */
  .media_index : {} > INDEX, type = NOLOAD
  /* The lower boot segment holds executable code below the stack. */
  .verify_text : { verify.obj(.text) card.obj(.text) checksum.obj(.text) audio_io.obj(.text) system.obj(.text) wav.obj(.text) packed.obj(.text) } > DATA
  /* Keep the small, hot lookup tables on chip in one data page. */
#ifdef WITH_SPEECH
  .voice_tables > CODE
#endif
  .exfat_table > CODE
  .text > CODE
  .report_text : { record_stats.obj(.const) } > CODE
  .const > DATA
  .switch > DATA
  .bss > DATA
  .wv_lut : {} > FAST, type = NOLOAD
  /* Playback, Verify, take indexing, mic spelling and encoding share scratch.
   * Keep the live LCD frame and voice history outside this overlay. */
  UNION run > FAST {
    .play_fast : {} type = NOLOAD
    .verify_fast : {} type = NOLOAD
    .take_scratch : {} type = NOLOAD
    .wv_fast : {} type = NOLOAD
#ifdef WITH_SPEECH
    .acoustic_fast : {} type = NOLOAD
#endif
  }
  .voice_fast : {} > FAST, type = NOLOAD
#ifdef WITH_SPEECH
  .voice > MODEL
#endif
}
