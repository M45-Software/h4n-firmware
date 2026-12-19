/* SPDX-License-Identifier: MIT */
#include "layout.h"
MEMORY {
  INDEX: origin=INDEX_BASE, length=INDEX_BYTES
  START: origin=BOOT_BASE, length=BOOT_SIZE
  INTS: origin=VECTOR_BASE, length=VECTOR_SIZE
  DATA: origin=DATA_BASE, length=DATA_SIZE
  /* Standalone boot has no resident launcher between audio DMA and code. */
  FAST: origin=RING_BASE+RING_SIZE, length=CODE_BASE-(RING_BASE+RING_SIZE)
#ifdef WITH_SPEECH
  CODE: origin=CODE_BASE, length=0x2bea0-CODE_BASE
  MODEL: origin=0x2bea0, length=0x40000-0x2bea0
#else
  CODE: origin=CODE_BASE, length=CODE_SIZE
#endif
}
SECTIONS {
  .boot > START
  vectors > INTS
  /* The indexes and card signature are initialized on mount. */
  .media_index : {} > INDEX, type = NOLOAD
  /* The lower boot segment is executable. Keep the V27 model in place
   * and put verification, checksums and card code below the stack. */
  .verify_text : { verify.obj(.text) checksum.obj(.text) audio_io.obj(.text) format.obj(.text) system.obj(.text) wav.obj(.text) } > DATA
  .text > CODE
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
  .voice_tables > MODEL
#endif
}
